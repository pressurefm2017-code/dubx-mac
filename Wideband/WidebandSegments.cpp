#include "WidebandSegments.hpp"

#include <QCoreApplication>
#include <QMutexLocker>
#include <cstring>

using wideband::SharedHeader;

WidebandSegments::WidebandSegments () = default;

WidebandSegments::~WidebandSegments ()
{
  release ();
}

void WidebandSegments::release ()
{
  QMutexLocker lock {&mutex_};
  for (int i = 0; i < wideband::SegmentCount; ++i)
    {
      if (mem_[i] && mem_[i]->isAttached ()) mem_[i]->detach ();
      mem_[i].reset ();
      keys_[i].clear ();
      begun_[i] = -1;
    }
  period_ = rate_ = 0;
}

bool WidebandSegments::configure (int period, int rateHz, QString * why)
{
  if (period == period_ && rateHz == rate_ && mem_[0] && mem_[1]) return true;
  release ();
  qint64 const n = qint64 (period) * rateHz;
  if (period <= 0 || rateHz <= 0) return false;
  if (n > wideband::MaxSamples)
    {
      if (why) *why = QCoreApplication::translate ("WidebandSegments",
                        "%1 s of I/Q at %2 kHz is more than the wideband mode keeps: use a lower I/Q rate")
                        .arg (period).arg (rateHz / 1000);
      return false;
    }
  QMutexLocker lock {&mutex_};
  ++generation_;
  auto const bytes = wideband::segmentBytes (n);
  for (int i = 0; i < wideband::SegmentCount; ++i)
    {
      keys_[i] = QString {"dubx_wideband_%1_%2_%3"}
        .arg (QCoreApplication::applicationPid ()).arg (generation_).arg (i);
      mem_[i].reset (new QSharedMemory);
      mem_[i]->setKey (keys_[i]);
      if (!mem_[i]->create (int (bytes)))
        {
          if (why) *why = QCoreApplication::translate ("WidebandSegments",
                            "Wideband mode: no memory for the I/Q (%1 MB): %2")
                            .arg (bytes >> 20).arg (mem_[i]->errorString ());
          for (int j = 0; j <= i; ++j) mem_[j].reset ();
          return false;
        }
      auto * h = hdr (i);
      std::memset (h, 0, wideband::HeaderBytes);
      h->magic = wideband::SharedMagic;
      h->version = wideband::SharedVersion;
      h->state = wideband::Failed;     // nothing in it yet
      h->period = period;
      h->rateHz = rateHz;
      h->nsamples = n;
      begun_[i] = -1;
    }
  period_ = period;
  rate_ = rateHz;
  return true;
}

SharedHeader * WidebandSegments::hdr (int i) const
{
  return mem_[i] ? static_cast<SharedHeader *> (mem_[i]->data ()) : nullptr;
}

std::complex<float> const * WidebandSegments::data (int i) const
{
  return mem_[i] ? reinterpret_cast<std::complex<float> const *> (
    static_cast<char const *> (mem_[i]->constData ()) + wideband::HeaderBytes) : nullptr;
}

QString WidebandSegments::key (int i) const
{
  QMutexLocker lock {&mutex_};
  return keys_[i];
}

float * WidebandSegments::begin (qint64 p, double centreHz, int utc, qint64 periodStartMs)
{
  QMutexLocker lock {&mutex_};
  int const i = int (p % wideband::SegmentCount);
  if (!mem_[i] || !mem_[i]->lock ()) return nullptr;
  auto * h = hdr (i);
  h->serial = ++serial_;
  h->state = wideband::Filling;
  h->received = 0;
  h->centreHz = centreHz;
  h->utc = utc;
  h->periodStartMs = periodStartMs;
  mem_[i]->unlock ();
  // zeroed outside the lock: a decoder that looks now sees state Filling and leaves it
  auto * d = reinterpret_cast<float *> (static_cast<char *> (mem_[i]->data ()) + wideband::HeaderBytes);
  std::memset (d, 0, std::size_t (h->nsamples) * 2 * sizeof (float));
  begun_[i] = p;
  return d;
}

void WidebandSegments::setCentre (qint64 p, double centreHz)
{
  QMutexLocker lock {&mutex_};
  int const i = int (p % wideband::SegmentCount);
  if (begun_[i] != p || !mem_[i]) return;
  hdr (i)->centreHz = centreHz;
}

int WidebandSegments::finish (qint64 p, qint64 received, quint64 * serial)
{
  QMutexLocker lock {&mutex_};
  int const i = int (p % wideband::SegmentCount);
  if (begun_[i] != p || !mem_[i] || !mem_[i]->lock ()) return -1;
  auto * h = hdr (i);
  h->received = received;
  h->state = wideband::IqComplete;
  if (serial) *serial = h->serial;
  mem_[i]->unlock ();
  begun_[i] = -1;
  return i;
}

bool WidebandSegments::header (int i, SharedHeader * h)
{
  QMutexLocker lock {&mutex_};
  if (!mem_[i] || !mem_[i]->lock ()) return false;
  *h = *hdr (i);
  mem_[i]->unlock ();
  return true;
}

bool WidebandSegments::lock (int i)
{
  return mem_[i] && mem_[i]->lock ();
}

void WidebandSegments::unlock (int i)
{
  if (mem_[i]) mem_[i]->unlock ();
}
