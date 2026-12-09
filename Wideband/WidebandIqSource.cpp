#include "WidebandIqSource.hpp"

#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QMutexLocker>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>
#include <QtWebSockets/QWebSocket>

#include <cmath>
#include <cstring>

#include "Network/LinradPacket.hpp"
#include "Transceiver/TCIStream.hpp"
#include "WidebandSegments.hpp"
#include "Demo/DemoIqSynth.hpp"

#ifdef DUBX_WIDEBAND_PORTAUDIO
#include <portaudio.h>
#endif

namespace
{
  qint64 nowMs () { return QDateTime::currentMSecsSinceEpoch (); }

  // HHMMSS of the UTC time ms
  int hhmmss (qint64 ms)
  {
    qint64 const s = (ms / 1000) % 86400;
    return int (s / 3600 * 10000 + s / 60 % 60 * 100 + s % 60);
  }
}

WidebandIqSource::WidebandIqSource (WidebandSegments * segments, QObject * parent)
  : QThread {parent}
  , segments_ {segments}
  , demo_ {std::make_shared<Demo::IqSynth> ()}
  , assembler_ {[this] (qint64 p) -> float * {
                   periodBegins (p);
                   qint64 const ms = p * qint64 (cfg_.period) * 1000;
                   return segments_->begin (p, centre_.load (), hhmmss (ms), ms);
                 },
                [this] (qint64 p, qint64 received) {
                   quint64 serial = 0;
                   int const seg = segments_->finish (p, received, &serial);
                   if (seg >= 0) Q_EMIT periodReady (seg, serial, p, received);
                 }}
{
}

WidebandIqSource::~WidebandIqSource ()
{
  stop ();
}

void WidebandIqSource::setConfig (WidebandIqConfig const& c)
{
  if (isRunning ()) return;
  QMutexLocker lock {&mutex_};
  cfg_ = c;
}

WidebandIqConfig WidebandIqSource::config () const
{
  QMutexLocker lock {&mutex_};
  return cfg_;
}

void WidebandIqSource::stop ()
{
  quit_ = true;
  wait ();
  quit_ = false;
}

QString WidebandIqSource::statusText () const
{
  QMutexLocker lock {&mutex_};
  return status_;
}

void WidebandIqSource::setStatus (QString const& text)
{
  {
    QMutexLocker lock {&mutex_};
    if (text == status_) return;
    status_ = text;
  }
  Q_EMIT status (text);
}

void WidebandIqSource::setCentre (double hz)
{
  hz += cfg_.fAddHz;
  if (hz == centre_.load ()) return;
  centre_ = hz;
  if (curPeriod_ >= 0) segments_->setCentre (curPeriod_, hz);
  Q_EMIT centreChanged (hz);
}

void WidebandIqSource::periodBegins (qint64 p)
{
  curPeriod_ = p;
}

void WidebandIqSource::run ()
{
  QString why;
  if (!supportedRate (cfg_.rateHz))
    {
      setStatus (tr ("Wideband: I/Q rate %1 Hz is not supported").arg (cfg_.rateHz));
      while (!quit_) msleep (100);
      return;
    }
  if (!segments_->configure (cfg_.period, cfg_.rateHz, &why))
    {
      setStatus (why);
      while (!quit_) msleep (100);
      return;
    }
  assembler_.configure (cfg_.rateHz, cfg_.period, cfg_.latencyMs);
  curPeriod_ = -1;
  // waterfall: bins of about 4 Hz, 4 rows a second
  fft_.resize (wideband::Fft::powerOf2AtLeast (cfg_.rateHz / 4));
  ring_.assign (fft_.size (), {});
  head_ = 0;
  sinceRow_ = 0;
  rowEvery_ = cfg_.rateHz / 4;
  rateLast_ = -100000;
  rateWrong_ = false;
  centre_ = 0.0;
  setStatus ({});

  switch (cfg_.source)
    {
    case WidebandIqConfig::Tci: inputTci (); break;
    case WidebandIqConfig::SoundCard: inputSoundCard (); break;
    case WidebandIqConfig::Linrad: inputLinrad (); break;
    case WidebandIqConfig::Demo: inputDemo (); break;
    }
  assembler_.tick (nowMs () + 3600 * 1000);   // give away the period begun, as it is
  assembler_.reset ();
}

// DUBX demo mode: the synthetic band DemoController puts in demo_, in real time
void WidebandIqSource::inputDemo ()
{
  demo_->setRate (cfg_.rateHz);
  setCentre (cfg_.soundCentreHz > 0.0 ? cfg_.soundCentreHz : 144125000.0);
  std::vector<float> buf;
  qint64 next = demo_->sampleAt (nowMs ());
  while (!quit_)
    {
      msleep (10);
      qint64 const due = demo_->sampleAt (nowMs ());
      if (due - next > 2 * qint64 (cfg_.rateHz)) next = due - cfg_.rateHz / 10;   // the computer slept
      while (next < due && !quit_)
        {
          int const n = int (std::min<qint64> (due - next, 8192));
          buf.resize (2 * std::size_t (n));
          demo_->render (next, n, buf.data ());
          deliver (buf.data (), n);
          next += n;
        }
    }
}

void WidebandIqSource::deliver (float * iq, int n)
{
  if (n <= 0) return;
  float const gain = float (std::pow (10.0, 0.05 * cfg_.gainDb));
  for (int i = 0; i < n; ++i)
    {
      float I = iq[2 * i] * gain, Q = iq[2 * i + 1] * gain;
      if (cfg_.swapIQ) std::swap (I, Q);
      iq[2 * i] = I;
      iq[2 * i + 1] = Q;
      ring_[head_] = {I, Q};
      head_ = (head_ + 1) % ring_.size ();
    }
  qint64 const now = nowMs ();
  assembler_.push (iq, n, now);
  assembler_.tick (now);
  lost_ = assembler_.realignments ();
  slews_ = assembler_.slews ();

  sinceRow_ += n;
  if (sinceRow_ >= rowEvery_)
    {
      sinceRow_ = 0;
      int group = 1;
      auto const row = wideband::waterfallRow (fft_, ring_, head_, 8192, &group);
      double const binHz = double (cfg_.rateHz) * group / fft_.size ();
      Q_EMIT spectrumRow (QVector<float> (row.begin (), row.end ()),
                          centre_.load () - cfg_.rateHz / 2.0, binHz);
    }
}

// Compare the rate at which samples arrive, over 10 s, with the rate set.  A Linrad datagram
// does not say its rate, and a sound card or VAC may run at another one than asked for.
void WidebandIqSource::checkRate (int n, char const * source)
{
  static thread_local QElapsedTimer clock;
  if (!clock.isValid ()) clock.start ();
  qint64 const now = clock.elapsed ();
  if (now - rateLast_ > 1000)
    {
      // after a pause what was held up on the way may come all at once: count from a second later
      rateStart_ = now + 1000;
      rateCount_ = 0;
    }
  else if (now >= rateStart_)
    {
      rateCount_ += n;
    }
  rateLast_ = now;
  if (now - rateStart_ < 10000) return;
  double const measured = 1000.0 * rateCount_ / (now - rateStart_);
  // (the rates to tell apart differ by a factor of two; a second of samples lost is not a wrong rate)
  bool const wrong = std::abs (measured - cfg_.rateHz) > 0.2 * cfg_.rateHz;
  if (wrong)
    setStatus (tr ("Wideband: %1 delivers %2 kHz, the I/Q rate is set to %3 kHz")
               .arg (tr (source)).arg (measured / 1000.0, 0, 'f', 0).arg (cfg_.rateHz / 1000));
  else if (rateWrong_)
    setStatus ({});
  rateWrong_ = wrong;
  rateStart_ = now;
  rateCount_ = 0;
}

//------------------------------------------------------------------------------ TCI
// The TCI server's WebSocket: text commands "name:arg,arg;" and binary frames, a
// 64-byte header and float32 I,Q pairs (TCIStream.hpp).  Our own connection: the
// I/Q stream does not disturb the one DUBX uses for CAT and audio.
void WidebandIqSource::inputTci ()
{
  int const rate = cfg_.rateHz;
  quint32 const rx = quint32 (cfg_.tciReceiver);
  QUrl const url {"ws://" + cfg_.tciServer};

  QWebSocket ws;
  QEventLoop loop;
  QTimer tick;
  bool connected = false;
  bool ready = false;
  bool channelsField = false;
  bool haveCentre = false;
  int retry = 0;
  int idle = 0;
  int closing = 0;
  std::vector<float> buf;

  auto startStream = [&] {
    ws.sendTextMessage (QString {"iq_samplerate:%1;"}.arg (rate));
    ws.sendTextMessage (QString {"dds:%1;"}.arg (rx));
    ws.sendTextMessage (QString {"iq_start:%1;"}.arg (rx));
  };
  auto wrongRate = [&] (quint32 serverRate) {
    setStatus (tr ("TCI: the server sends I/Q at %1 kHz, the wideband mode is set to %2 kHz")
               .arg (serverRate / 1000.0).arg (rate / 1000));
  };

  connect (&ws, &QWebSocket::connected, [&] {
    connected = true;
    setStatus (tr ("TCI: connected, waiting for the server to be ready"));
  });
  connect (&ws, QOverload<QAbstractSocket::SocketError>::of (&QWebSocket::error), [&] (QAbstractSocket::SocketError) {
    if (!connected) setStatus (tr ("TCI: no connection to %1 (%2)").arg (cfg_.tciServer, ws.errorString ()));
  });
  connect (&ws, &QWebSocket::disconnected, [&] {
    if (connected && !quit_) setStatus (tr ("TCI: connection to %1 lost").arg (cfg_.tciServer));
    connected = false;
    ready = false;
    haveCentre = false;
    retry = 20;
    if (quit_) loop.quit ();
  });
  connect (&ws, &QWebSocket::textMessageReceived, [&] (QString const& text) {
    for (auto const& cmd : text.split (';', Qt::SkipEmptyParts))
      {
        QString const name = cmd.section (':', 0, 0).trimmed ().toLower ();
        QStringList const args = cmd.section (':', 1).split (',');
        if (name == "protocol")
          {
            channelsField = args.size () > 1 && TciStream::protocol_has_channels (args.at (1).trimmed ());
          }
        else if (name == "dds" && args.size () > 1 && args.at (0).toUInt () == rx)
          {
            bool ok;
            double const hz = args.at (1).toDouble (&ok);
            if (ok && hz > 0.0)
              {
                setCentre (hz);
                haveCentre = true;
              }
          }
        else if (name == "ready")
          {
            ready = true;
            idle = 0;
            startStream ();
            setStatus (tr ("TCI: waiting for I/Q data of receiver %1").arg (rx));
          }
        else if (name == "iq_samplerate" && ready)
          {
            // the answer to our request; a server that cannot do the rate answers with its own
            if (args.at (0).toInt () != rate) wrongRate (args.at (0).toUInt ());
          }
      }
  });
  connect (&ws, &QWebSocket::binaryMessageReceived, [&] (QByteArray const& frame) {
    auto const * h = TciStream::header (frame);
    if (!ready || !h || h->type != TciStream::IqStream || h->receiver != rx) return;
    if (h->sampleRate != quint32 (rate))
      {
        wrongRate (h->sampleRate);
        return;
      }
    if (h->format != TciStream::Float32Format || h->codec != TciStream::UncompressedCodec
        || TciStream::channel_count (*h, channelsField) != 2u || h->length == 0u || h->length % 2u
        || quint64 (frame.size ()) < TciStream::HeaderSize + quint64 (h->length) * sizeof (float))
      {
        setStatus (tr ("TCI: unusable I/Q frame (format %1, codec %2, %3 channels, %4 values in %5 bytes)")
                   .arg (h->format).arg (h->codec).arg (h->channels).arg (h->length).arg (frame.size ()));
        return;
      }
    if (!haveCentre)
      {
        setStatus (tr ("TCI: waiting for the centre frequency (dds) of receiver %1").arg (rx));
        return;
      }
    idle = 0;
    if (!rateWrong_) setStatus ({});
    int const n = int (h->length / 2);
    checkRate (n, "TCI");
    buf.assign (TciStream::float_payload (frame), TciStream::float_payload (frame) + 2 * n);
    deliver (buf.data (), n);           // TCI: ordinary baseband, full scale 1.0
  });
  connect (&tick, &QTimer::timeout, [&] {
    auto const state = ws.state ();
    if (quit_)
      {
        // Ask for the stream to stop first and close a moment later: closing while frames
        // are still coming in makes the system reset the connection, and the server gets
        // an error where it should have got our iq_stop.
        if (state == QAbstractSocket::ConnectedState && closing == 0 && ready)
          {
            ws.sendTextMessage (QString {"iq_stop:%1;"}.arg (rx));
            tick.setInterval (50);
          }
        else if (state == QAbstractSocket::ConnectedState && closing <= 1)
          {
            ws.close ();
            closing = 1;
          }
        else
          {
            loop.quit ();           // closed, never open, or the closing takes too long
          }
        ++closing;
        return;
      }
    assembler_.tick (nowMs ());
    if (state == QAbstractSocket::UnconnectedState)
      {
        if (!url.isValid () || url.host ().isEmpty () || url.port () <= 0)
          setStatus (tr ("TCI: the server must be given as host:port, not '%1'").arg (cfg_.tciServer));
        else if (--retry <= 0)
          {
            if (statusText ().isEmpty ()) setStatus (tr ("TCI: connecting to %1").arg (cfg_.tciServer));
            retry = 20;
            ws.open (url);
          }
      }
    else if (ready && ++idle >= 30)
      {
        idle = 0;
        if (statusText ().isEmpty ()) setStatus (tr ("TCI: waiting for I/Q data of receiver %1").arg (rx));
        startStream ();
      }
  });
  tick.start (100);
  loop.exec ();
  ws.abort ();
}

//------------------------------------------------------------------------------ sound card
#ifdef DUBX_WIDEBAND_PORTAUDIO
namespace
{
  QString sndLabel (int id)
  {
    PaDeviceInfo const * d = Pa_GetDeviceInfo (id);
    if (!d || d->maxInputChannels < 2) return {};
    PaHostApiInfo const * a = Pa_GetHostApiInfo (d->hostApi);
    QString api = a ? QString::fromUtf8 (a->name) : QString {"?"};
    api.remove ("Windows ");
    return api + ": " + QString::fromUtf8 (d->name).trimmed ();
  }

  struct SndFifo
  {
    QMutex mutex;
    std::vector<qint16> data;      // I,Q,I,Q...
    bool overflow {false};
    std::size_t limit {0};
  };

  int sndCallback (void const * in, void *, unsigned long frames, PaStreamCallbackTimeInfo const *,
                   PaStreamCallbackFlags, void * user)
  {
    auto * f = static_cast<SndFifo *> (user);
    if (!in) return paContinue;
    auto const * p = static_cast<qint16 const *> (in);
    QMutexLocker lock {&f->mutex};
    if (f->data.size () > f->limit)
      {
        f->data.clear ();
        f->overflow = true;
      }
    f->data.insert (f->data.end (), p, p + 2 * frames);
    return paContinue;
  }
}
#endif

QStringList WidebandIqSource::inputDevices ()
{
  QStringList list;
#ifdef DUBX_WIDEBAND_PORTAUDIO
  if (Pa_Initialize () != paNoError) return list;
  for (int id = 0; id < Pa_GetDeviceCount (); ++id)
    {
      QString const label = sndLabel (id);
      if (!label.isEmpty () && !list.contains (label)) list << label;
    }
  Pa_Terminate ();
#endif
  return list;
}

// I/Q from a sound card or a virtual audio cable through PortAudio: left channel I,
// right channel Q, 16 bits, at the I/Q rate.  Ordinary baseband, centre at 0 Hz; the
// centre frequency is typed in (soundCentreHz).
void WidebandIqSource::inputSoundCard ()
{
#ifdef DUBX_WIDEBAND_PORTAUDIO
  int const rate = cfg_.rateHz;
  auto idle = [this] { while (!quit_) msleep (100); };
  if (Pa_Initialize () != paNoError)
    {
      setStatus (tr ("Sound card: PortAudio did not start"));
      idle ();
      return;
    }
  int dev = -1;
  for (int id = 0; id < Pa_GetDeviceCount (); ++id)
    if (sndLabel (id) == cfg_.soundDevice) { dev = id; break; }
  SndFifo fifo;
  fifo.limit = std::size_t (4) * rate;        // two seconds not taken: dropped
  PaStream * stream = nullptr;
  if (dev < 0)
    {
      setStatus (tr ("Sound card: device '%1' not found").arg (cfg_.soundDevice));
    }
  else
    {
      PaStreamParameters p {};
      p.device = dev;
      p.channelCount = 2;
      p.sampleFormat = paInt16;
      p.suggestedLatency = Pa_GetDeviceInfo (dev)->defaultHighInputLatency;
      PaError e = Pa_OpenStream (&stream, &p, nullptr, double (rate), paFramesPerBufferUnspecified,
                                 paClipOff, sndCallback, &fifo);
      if (e == paNoError) e = Pa_StartStream (stream);
      if (e != paNoError)
        {
          setStatus (tr ("Sound card: %1 cannot be opened at %2 kHz (%3); for VAC set the same rate in its control panel")
                     .arg (cfg_.soundDevice).arg (rate / 1000).arg (Pa_GetErrorText (e)));
          if (stream) Pa_CloseStream (stream);
          stream = nullptr;
        }
    }
  if (!stream)
    {
      idle ();
      Pa_Terminate ();
      return;
    }
  setCentre (cfg_.soundCentreHz);
  std::vector<qint16> buf;
  std::vector<float> iq;
  while (!quit_)
    {
      {
        QMutexLocker lock {&fifo.mutex};
        buf.swap (fifo.data);
        fifo.data.clear ();
        if (fifo.overflow)
          {
            fifo.overflow = false;
            setStatus (tr ("Sound card: samples were lost (the computer is too busy)"));
          }
      }
      int const n = int (buf.size () / 2);
      if (!n)
        {
          assembler_.tick (nowMs ());
          msleep (10);
          continue;
        }
      checkRate (n, "Sound card");
      iq.resize (2 * n);
      for (int i = 0; i < 2 * n; ++i) iq[i] = buf[i] * (1.0f / 32768.0f);
      deliver (iq.data (), n);
      buf.clear ();
    }
  Pa_StopStream (stream);
  Pa_CloseStream (stream);
  Pa_Terminate ();
#else
  setStatus (tr ("Sound card I/Q input is not built into this program"));
  while (!quit_) msleep (100);
#endif
}

//------------------------------------------------------------------------------ Linrad
// Linrad's timf2 output over the network (as QMAP takes it): one RF channel, 16-bit
// (nrx 1) or float (nrx -1) I/Q pairs, the centre frequency (MHz) in each datagram.
// Linrad's layout has the centre at half the sample rate and the opposite sense of
// rotation: every second sample changes sign and Q is negated to make it ordinary
// baseband.
void WidebandIqSource::inputLinrad ()
{
  QUdpSocket socket;
  if (!socket.bind (quint16 (cfg_.udpPort), QUdpSocket::ShareAddress))
    {
      setStatus (tr ("Linrad: UDP port %1 cannot be opened").arg (cfg_.udpPort));
      while (!quit_) msleep (100);
      return;
    }
  socket.setSocketOption (QAbstractSocket::ReceiveBufferSizeSocketOption,
                          int (141600 * (cfg_.rateHz / 96000.0)) * 4);
  LinradPacketBuffer<8192> b;
  std::vector<float> iq;
  qint64 parity = 0;
  bool warned = false;
  while (!quit_)
    {
      if (!socket.hasPendingDatagrams () && !socket.waitForReadyRead (100))
        {
          assembler_.tick (nowMs ());
          continue;
        }
      int const n = b.receive (socket, false);
      if (!n) continue;
      if (b.nrx != 1 && b.nrx != -1)
        {
          if (!warned) setStatus (tr ("Linrad: select single-channel output (format %1 is not taken)").arg (int (b.nrx)));
          warned = true;
          continue;
        }
      checkRate (n, "Linrad");
      setCentre (b.cfreq * 1.0e6);
      iq.resize (2 * n);
      if (b.nrx == -1)
        {
          auto const * f = reinterpret_cast<float const *> (b.d8);
          for (int i = 0; i < 2 * n; ++i) iq[i] = f[i] * (1.0f / 32768.0f);
        }
      else
        {
          auto const * s = reinterpret_cast<qint16 const *> (b.d8);
          for (int i = 0; i < 2 * n; ++i) iq[i] = s[i] * (1.0f / 32768.0f);
        }
      for (int i = 0; i < n; ++i, ++parity)
        {
          float const s = (parity & 1) ? -1.f : 1.f;
          iq[2 * i] *= s;
          iq[2 * i + 1] *= -s;
        }
      if (!warned && statusText ().startsWith ("Linrad")) setStatus ({});
      deliver (iq.data (), n);
    }
}
