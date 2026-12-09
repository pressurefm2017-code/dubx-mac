#include "WidebandDecoder.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "DubProfile.hpp"
#include "WidebandSegments.hpp"
#include "WidebandShared.hpp"

namespace
{
  QString blankDash (QString const& s)
  {
    auto const t = s.trimmed ();
    return t.isEmpty () ? QStringLiteral ("-") : t.left (12).replace (' ', '-');
  }
}

WidebandDecoder::WidebandDecoder (WidebandSegments * segments, QObject * parent)
  : QObject {parent}
  , segments_ {segments}
{
  static int const registered = qRegisterMetaType<WidebandDecode> ("WidebandDecode");
  (void) registered;
  clock_.start ();
}

WidebandDecoder::~WidebandDecoder ()
{
  stop ();
}

double WidebandDecoder::frameWidth (int period, int submode)
{
  auto const p = dubProfile (period, submode);
  return p.ntones * p.toneSpacing;
}

void WidebandDecoder::setParams (WidebandDecodeParams const& p)
{
  params_ = p;
}

int WidebandDecoder::defaultWorkers ()
{
  return qBound (1, QThread::idealThreadCount () / 2, 8);
}

bool WidebandDecoder::start (int workers)
{
  stop ();
  if (workers <= 0) workers = defaultWorkers ();
  workers = qBound (1, workers, 64);
  auto const dir = QCoreApplication::applicationDirPath ();
  program_ = QStandardPaths::findExecutable ("dubwide", {dir});
  if (program_.isEmpty ())
    {
      Q_EMIT status (tr ("Wideband: the decoder program dubwide is missing from %1")
                     .arg (QDir::toNativeSeparators (dir)));
      return false;
    }
  firstPeriod_ = true;
  for (int i = 0; i < workers; ++i)
    {
      workers_.push_back (std::make_unique<Worker> ());
      launch (*workers_.back ());
    }
  return true;
}

// Start the process of a worker (again, if it ended by itself)
void WidebandDecoder::launch (Worker& w)
{
  w.proc.reset (new QProcess);
  w.pending.clear ();
  w.ready = w.busy = false;
  auto * worker = &w;
  auto * proc = w.proc.get ();
  connect (proc, &QProcess::readyReadStandardOutput, this, [this, worker] {
    worker->pending += worker->proc->readAllStandardOutput ();
    int nl;
    while ((nl = worker->pending.indexOf ('\n')) >= 0)
      {
        auto const text = worker->pending.left (nl).trimmed ();
        worker->pending.remove (0, nl + 1);
        if (!text.isEmpty ()) line (*worker, text);
      }
  });
  connect (proc, QOverload<int, QProcess::ExitStatus>::of (&QProcess::finished), this,
           [this, worker] (int code, QProcess::ExitStatus) {
             if (worker->busy)
               {
                 auto it = ctx_.find (worker->job.serial);
                 if (it != ctx_.end ()) --it->second.outstanding;
                 forget (worker->job.serial);
               }
             worker->busy = false;
             worker->ready = false;
             // It is started again, a few times: a decoder that ends on every start is left alone
             if (worker->restarts < 5)
               {
                 ++worker->restarts;
                 Q_EMIT status (tr ("Wideband: a decoder process ended (code %1), started again").arg (code));
                 QTimer::singleShot (1000, this, [this, worker] {
                   for (auto& w : workers_) if (w.get () == worker) launch (*worker);
                 });
               }
             else
               {
                 int alive = 0;
                 for (auto& w : workers_)
                   if (w->proc && w->proc->state () != QProcess::NotRunning) ++alive;
                 Q_EMIT status (alive ? tr ("Wideband: a decoder process ended (code %1), %2 left").arg (code).arg (alive)
                                      : tr ("Wideband: all decoder processes have ended, nothing is decoded"));
               }
           });
  connect (proc, &QProcess::errorOccurred, this, [this, worker] (QProcess::ProcessError e) {
    if (e == QProcess::FailedToStart)
      {
        worker->restarts = 99;
        Q_EMIT status (tr ("Wideband: %1 cannot be started").arg (QDir::toNativeSeparators (program_)));
      }
  });
  proc->setProcessChannelMode (QProcess::SeparateChannels);
  // what the decoders write to stderr is not read: it must not pile up here
  if (qEnvironmentVariableIsSet ("DUBWIDE_TRACE")) proc->setProcessChannelMode (QProcess::ForwardedErrorChannel);
  else proc->setStandardErrorFile (QProcess::nullDevice ());
#ifdef Q_OS_WIN
  // below the rest of the program: the sound, the ordinary decoder and the window come first
  proc->setCreateProcessArgumentsModifier ([] (QProcess::CreateProcessArguments * args) {
    args->flags |= 0x00004000;         // BELOW_NORMAL_PRIORITY_CLASS
  });
#endif
  proc->setWorkingDirectory (QDir::tempPath ());
  proc->start (program_, {}, QIODevice::ReadWrite);
}

// All the processes are told to end at once and get half a second together; one in the
// middle of a slice does not listen and is ended.  The window must not wait for them.
void WidebandDecoder::stop ()
{
  for (auto& w : workers_)
    {
      if (!w->proc) continue;
      w->proc->disconnect (this);
      if (w->proc->state () == QProcess::Running) w->proc->write ("quit\n");
    }
  QElapsedTimer wait;
  wait.start ();
  for (auto& w : workers_)
    {
      if (!w->proc || w->proc->state () == QProcess::NotRunning) continue;
      int const left = std::max (5, int (500 - wait.elapsed ()));
      if (!w->proc->waitForFinished (left)) w->proc->kill ();
    }
  workers_.clear ();
  queue_.clear ();
  ctx_.clear ();
  current_ = 0;
}

void WidebandDecoder::periodReady (int segment, quint64 serial, qint64 periodIndex, qint64 received)
{
  if (workers_.empty ()) return;
  // the period before: no more slices handed out (those in the decoders finish)
  if (current_) closePeriod (current_);
  current_ = 0;
  wideband::SharedHeader h;
  if (!segments_->header (segment, &h) || h.serial != serial) return;
  bool const first = firstPeriod_;
  firstPeriod_ = false;
  if (received < h.nsamples / 2)
    {
      if (!first) Q_EMIT status (tr ("Wideband: only %1 s of the %2 s period received, not decoded")
                     .arg (double (received) / h.rateHz, 0, 'f', 1).arg (h.period));
      return;
    }
  auto& c = ctx_[serial];
  c = PeriodCtx {};
  c.period = periodIndex;
  c.segment = segment;
  c.utc = h.utc;
  c.centreHz = h.centreHz;
  double rate = 0.0, accel = 0.0;
  if (params_.dopplerCurve && params_.dopplerCurve (h.periodStartMs, rate, accel))
    {
      c.dop1 = rate;
      c.dop2 = accel;
    }
  c.clock.start ();
  current_ = serial;
  // slices may be handed out until the next period is complete, less a margin
  deadlineMs_ = clock_.elapsed () + qint64 (h.period) * 1000 - 700;
  queue_.push_front (Job {Job::Fft, segment, serial, -1});
  dispatch ();
}

// -1: the decoder's own budget (lib/dub/dub_time.f90) for the first, busiest slices,
// so their decodes come as early as in the standard mode
double WidebandDecoder::sliceBudget () const
{
  double const left = (deadlineMs_ - clock_.elapsed ()) / 1000.0;
  if (left >= 0.3 * params_.period) return -1.0;
  return std::max (0.5, left);
}

void WidebandDecoder::dispatch ()
{
  for (auto& w : workers_)
    {
      if (queue_.empty ()) return;
      if (!w->ready || w->busy) continue;
      Job job = queue_.front ();
      queue_.pop_front ();
      if (job.kind == Job::Slice && clock_.elapsed () > deadlineMs_)
        {
          queue_.clear ();
          closePeriod (job.serial);
          return;
        }
      send (*w, job);
    }
}

void WidebandDecoder::send (Worker& w, Job const& job)
{
  auto it = ctx_.find (job.serial);
  if (it == ctx_.end ()) return;
  auto& c = it->second;
  auto const key = segments_->key (job.segment);
  QString cmd;
  if (job.kind == Job::Fft)
    {
      cmd = QString {"fft %1 %2 %3\n"}.arg (key).arg (job.serial)
        .arg (std::max (1, QThread::idealThreadCount () / 2));
      w.jobId = QStringLiteral ("fft");
    }
  else
    {
      auto const& s = c.plan[job.slice];
      w.jobId = QString::number (++jobCounter_);
      // A slice gets no DX call and no DX grid ("-").  With a DX call the decoder tries the
      // ~200 messages that station may send us, each as a whole, at every time of the QSO
      // window (receive frequency +/- tolerance), with a threshold made for that one window.
      // A slice has no such window: its receive frequency is the lowest it searches (nfa),
      // with no tolerance.  So the list was tried at the low edge of every slice, 34 to 45 a
      // period, where the DX station is not, and noise there passed for "MyCall DXCall R+09"
      // and the like, dozens of rows a period (dub39 final check).  The DX station, once taken
      // over, is decoded in the audio passband by the standard decoder, with its own window.
      cmd = QString {"slice %1 %2 %3 %4 %5 %6 %7 %8 %9 %10 %11 %12 "}
        .arg (w.jobId).arg (key).arg (job.serial).arg (s.kLo).arg (s.nfa).arg (s.nfb)
        .arg (params_.submode).arg (c.utc).arg (params_.effort).arg (params_.maxDrift)
        .arg (params_.eme ? 1 : 0).arg (sliceBudget (), 0, 'f', 2)
        + QString {"%1 %2 %3 - -\n"}
        .arg (c.dop1, 0, 'g', 10).arg (c.dop2, 0, 'g', 10)
        .arg (blankDash (params_.mycall));
      ++c.searched;
      if (c.inTurn[job.slice]) c.lastInTurn = job.slice;
    }
  w.busy = true;
  w.job = job;
  ++c.outstanding;
  if (qEnvironmentVariableIsSet ("DUBWIDE_TRACE")) std::fprintf (stderr, "> %s", cmd.toLatin1 ().constData ());
  w.proc->write (cmd.toLatin1 ());
}

void WidebandDecoder::line (Worker& w, QByteArray const& text)
{
  if (qEnvironmentVariableIsSet ("DUBWIDE_TRACE")) std::fprintf (stderr, "< %s\n", text.constData ());
  auto const parts = text.split (' ');
  auto const& what = parts[0];
  if (what == "ready")
    {
      w.ready = true;
      dispatch ();
      return;
    }
  auto it = ctx_.find (w.job.serial);
  PeriodCtx * c = it != ctx_.end () ? &it->second : nullptr;
  if (what == "dec" && parts.size () >= 6 && c && parts[1] == w.jobId.toLatin1 ())
    {
      auto const& s = c->plan[w.job.slice];
      int pos = -1;                      // the message: everything after the fifth blank
      for (int k = 0; k < 5 && (pos = text.indexOf (' ', pos + 1)) >= 0; ++k) {}
      QString const msg = pos < 0 ? QString {} : QString::fromLatin1 (text.mid (pos + 1)).trimmed ();
      if (msg.isEmpty () || c->seen.count (msg)) return;   // found again in the overlap of two slices
      c->seen.insert (msg);
      ++c->ndecodes;
      WidebandDecode d;
      d.periodIndex = c->period;
      d.utc = c->utc;
      d.period = params_.period;
      d.submode = params_.submode;
      d.centreHz = c->centreHz;
      d.snr = parts[2].toFloat ();
      d.dt = parts[3].toFloat ();
      d.rfHz = wideband::sliceRfHz (s, c->centreHz, params_.period, parts[4].toDouble ());
      d.message = msg;
      Q_EMIT decoded (d);
      return;
    }
  if (what == "done" || what == "skip" || what == "fftdone" || what == "fftfail" || what == "resetdone")
    {
      bool const wasBusy = w.busy;
      w.busy = false;
      if (c && wasBusy) --c->outstanding;
      if (what == "fftdone" && c) planPeriod (w.job.segment, w.job.serial);
      else if (what == "fftfail" && c)
        {
          Q_EMIT status (tr ("Wideband: the spectrum of the period could not be made (%1)")
                         .arg (QString::fromLatin1 (parts.value (3))));
          closePeriod (w.job.serial);
        }
      if (c) forget (w.job.serial);
      dispatch ();
    }
}

// The spectrum is there: cut the band into slices and put them in order.
void WidebandDecoder::planPeriod (int segment, quint64 serial)
{
  auto it = ctx_.find (serial);
  if (it == ctx_.end () || serial != current_) return;
  auto& c = it->second;
  wideband::SharedHeader h;
  if (!segments_->header (segment, &h) || h.serial != serial || h.state != wideband::SpectrumReady) return;

  double const bw = frameWidth (params_.period, params_.submode);
  double const half = h.rateHz / 2.0;
  double fa = params_.fromHz, fb = params_.toHz;
  if (fa == 0.0 && fb == 0.0)
    {
      fa = -half * 0.98;
      fb = half * 0.98;
    }
  fa = std::max (fa, -half * 0.99);
  fb = std::min (fb, half * 0.99);
  c.plan = wideband::planSlices (fa, fb, bw, h.period);
  int const n = int (c.plan.size ());
  if (!n)
    {
      closePeriod (serial);
      return;
    }

  // average power in bins a quarter of a frame wide over the searched range
  double const df = 1.0 / h.period;
  int const group = std::max (1, int (std::lround (bw / 4.0 / df)));
  double const binHz = group * df;
  int const nbins = std::max (0, int ((fb - fa) / binHz));
  std::vector<float> power (nbins, 0.f);
  if (segments_->lock (segment))
    {
      auto const * X = segments_->data (segment);
      qint64 const N = h.nsamples;
      qint64 const k0 = qint64 (std::floor (fa / df));
      for (int b = 0; b < nbins; ++b)
        {
          double sum = 0.0;
          for (int g = 0; g < group; ++g)
            {
              qint64 k = (k0 + qint64 (b) * group + g) % N;
              if (k < 0) k += N;
              sum += std::norm (X[k]);
            }
          power[b] = float (sum / group);
        }
      segments_->unlock (segment);
    }
  int const parity = int (c.period & 1);
  auto const order = wideband::orderSlices (c.plan, power, fa, binHz, bw, next_[parity], &c.inTurn);
  for (int idx : order) queue_.push_back (Job {Job::Slice, segment, serial, idx});
  dispatch ();
}

void WidebandDecoder::closePeriod (quint64 serial)
{
  auto it = ctx_.find (serial);
  if (it == ctx_.end () || !it->second.open) return;
  auto& c = it->second;
  c.open = false;
  queue_.erase (std::remove_if (queue_.begin (), queue_.end (),
                                [serial] (Job const& j) { return j.serial == serial; }), queue_.end ());
  int const n = int (c.plan.size ());
  if (n > 1 && c.lastInTurn >= 0)
    next_[int (c.period & 1)] = (c.lastInTurn + 1) % n;
  if (serial == current_) current_ = 0;
  forget (serial);
}

// Report and drop a period once it is closed and nothing of it is in the decoders
void WidebandDecoder::forget (quint64 serial)
{
  auto it = ctx_.find (serial);
  if (it == ctx_.end ()) return;
  auto& c = it->second;
  bool const queued = std::any_of (queue_.begin (), queue_.end (),
                                   [serial] (Job const& j) { return j.serial == serial; });
  if (c.open && (queued || c.outstanding > 0 || c.plan.empty ())) return;
  if (c.open)                       // every slice searched
    {
      c.open = false;
      int const n = int (c.plan.size ());
      if (n > 1 && c.lastInTurn >= 0) next_[int (c.period & 1)] = (c.lastInTurn + 1) % n;
      if (serial == current_) current_ = 0;
    }
  if (c.outstanding > 0) return;
  Q_EMIT periodDone (c.period, c.searched, int (c.plan.size ()), c.ndecodes, c.clock.elapsed ());
  ctx_.erase (it);
}
