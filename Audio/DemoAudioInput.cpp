#include "Audio/DemoAudioInput.hpp"

#include <algorithm>
#include <cmath>

#include <QDateTime>
#include <QTimer>

#include "moc_DemoAudioInput.cpp"

namespace
{
  constexpr int rate12k = 12000;
  constexpr int tickMs = 20;
}

DemoAudioInput::DemoAudioInput (QObject * parent)
  : AudioInputSource {parent}
  , m_timer {new QTimer {this}}
  , m_rng {std::random_device {} ()}
  , m_gauss {0.0f, 1.0f}
{
  m_timer->setTimerType (Qt::PreciseTimer);
  connect (m_timer, &QTimer::timeout, this, &DemoAudioInput::tick);
}

void DemoAudioInput::start (QAudioDeviceInfo const&, int, AudioDevice * sink,
                            unsigned downSampleFactor, AudioDevice::Channel)
{
  stop ();
  if (!sink)
    {
      Q_EMIT error (tr ("Demo audio input has no detector sink."));
      return;
    }
  // Mono whatever channel the sound card uses: the demo makes one channel.
  if (!sink->initialize (QIODevice::WriteOnly, AudioDevice::Mono))
    {
      Q_EMIT error (tr ("Unable to initialize the detector for demo audio input."));
      return;
    }
  m_sink = sink;
  m_downSampleFactor = std::max (1u, downSampleFactor);
  m_started = true;
  m_suspended = false;
  anchor ();
  m_timer->start (tickMs);
  Q_EMIT status (tr ("Demo audio input receiving"));
}

void DemoAudioInput::anchor ()
{
  m_anchorMs = QDateTime::currentMSecsSinceEpoch ();
  m_framesEmitted = 0;
  AudioStreamDescriptor descriptor;
  descriptor.sample_rate_hz = int (rate12k * m_downSampleFactor);
  descriptor.sample_encoding = AudioStreamDescriptor::SampleEncoding::SignedInteger;
  descriptor.sample_size_bits = 16;
  descriptor.byte_order = AudioStreamDescriptor::ByteOrder::LittleEndian;
  descriptor.channel_count = 1;
  descriptor.channel_layout = AudioStreamDescriptor::ChannelLayout::Mono;
  descriptor.clock_domain = AudioStreamDescriptor::ClockDomain::SystemClock;
  descriptor.timing_evidence = AudioStreamDescriptor::TimingEvidence::CaptureTimeAnchored;
  descriptor.capture_anchor_utc_ms = m_anchorMs;
  descriptor.can_report_discontinuities = false;
  setStreamDescriptor (descriptor);
}

void DemoAudioInput::suspend ()
{
  m_suspended = true;
  m_timer->stop ();
  if (m_sink) m_sink->finishInput ();
}

void DemoAudioInput::resume ()
{
  if (!m_started || !m_sink) return;
  m_sink->reset ();
  m_suspended = false;
  anchor ();
  m_timer->start (tickMs);
}

void DemoAudioInput::stop ()
{
  m_timer->stop ();
  if (m_sink) m_sink->finishInput ();
  m_sink.clear ();
  m_started = false;
  m_suspended = true;
  m_framesEmitted = 0;
  clearStreamDescriptor ();
}

void DemoAudioInput::reset (bool)
{
}

void DemoAudioInput::addBlock (qint64 utcStartMs, QVector<qint16> samples)
{
  if (samples.isEmpty ()) return;
  m_blocks.insert (utcStartMs * (rate12k / 1000), std::move (samples));
}

void DemoAudioInput::clearBlocks ()
{
  m_blocks.clear ();
}

float DemoAudioInput::sample12k (qint64 index)
{
  // the last block that begins at or before index
  auto it = m_blocks.upperBound (index);
  if (it != m_blocks.begin ())
    {
      --it;
      qint64 const offset = index - it.key ();
      if (offset < it.value ().size ()) return it.value ().at (int (offset));
    }
  return float (noiseRms ()) * m_gauss (m_rng);
}

void DemoAudioInput::tick ()
{
  if (!m_started || m_suspended || !m_sink) return;
  qint64 const now = QDateTime::currentMSecsSinceEpoch ();
  qint64 const rate = qint64 (rate12k) * m_downSampleFactor;
  qint64 target = (now - m_anchorMs) * rate / 1000;
  if (target - m_framesEmitted > 5 * rate)
    {
      // Starved for more than 5 s (the computer slept): start again from now
      m_sink->reset ();
      anchor ();
      return;
    }
  qint64 const n = target - m_framesEmitted;
  if (n <= 0) return;
  m_out.resize (int (n));
  // frame k is at 12 kHz index anchor*12 + k/dsf: interpolate between 12 kHz samples
  qint64 const base = m_anchorMs * (rate12k / 1000);
  qint64 prevIndex = -1;
  float a = 0.0f, b = 0.0f;
  for (qint64 k = 0; k < n; ++k)
    {
      qint64 const frame = m_framesEmitted + k;
      qint64 const index = base + frame / m_downSampleFactor;
      if (index != prevIndex)
        {
          a = prevIndex == index - 1 ? b : sample12k (index);
          b = sample12k (index + 1);
          prevIndex = index;
        }
      float const frac = float (frame % m_downSampleFactor) / m_downSampleFactor;
      float const v = a + frac * (b - a);
      m_out[int (k)] = qint16 (std::max (-32767.0f, std::min (32767.0f, std::round (v))));
    }
  m_sink->write (reinterpret_cast<char const *> (m_out.constData ()), n * qint64 (sizeof (qint16)));
  m_framesEmitted = target;

  // forget blocks that have been played
  qint64 const played = base + m_framesEmitted / m_downSampleFactor;
  while (!m_blocks.isEmpty ())
    {
      auto it = m_blocks.begin ();
      if (it.key () + it.value ().size () < played - rate12k) m_blocks.erase (it);
      else break;
    }
}
