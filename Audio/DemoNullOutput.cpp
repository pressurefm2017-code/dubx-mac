#include "Audio/DemoNullOutput.hpp"

#include "Audio/AudioDevice.hpp"

#include <algorithm>

#include <QIODevice>
#include <QTimer>

#include "moc_DemoNullOutput.cpp"

DemoNullOutput::DemoNullOutput (QObject * parent)
  : AudioOutputSink {parent}
  , m_timer {new QTimer {this}}
{
  m_timer->setTimerType (Qt::PreciseTimer);
  m_timer->setInterval (tickMs);
  connect (m_timer, &QTimer::timeout, this, &DemoNullOutput::pull);
}

void DemoNullOutput::restart (QIODevice * source, TxEvidence::TxPlaybackContext, qint64)
{
  finish ();
  if (!source || !source->isReadable ()) return;
  m_source = source;
  m_bytesPerFrame = 2;
  if (auto const device = dynamic_cast<AudioDevice *> (source))
    {
      m_bytesPerFrame = std::max (2, static_cast<int> (device->bytesPerFrame ()));
    }
  m_framesPulled = 0;
  m_active = true;
  m_suspended = false;
  m_clock.start ();
  Q_EMIT audioOutputActive ();
  m_timer->start ();
  pull ();                      // a sound card fills its buffer at once
}

void DemoNullOutput::suspend ()
{
  if (!m_active || m_suspended) return;
  m_suspended = true;
  m_timer->stop ();
}

void DemoNullOutput::resume ()
{
  if (!m_active || !m_suspended) return;
  m_suspended = false;
  // the time spent suspended is not played
  m_framesPulled = 0;
  m_clock.start ();
  m_timer->start ();
}

void DemoNullOutput::reset ()
{
  finish ();
}

void DemoNullOutput::stop ()
{
  finish ();
}

void DemoNullOutput::finish ()
{
  m_timer->stop ();
  m_source.clear ();
  m_suspended = false;
  if (!m_active) return;
  m_active = false;
  Q_EMIT audioOutputIdle ();
}

void DemoNullOutput::pull ()
{
  if (!m_active || m_suspended) return;
  if (!m_source || !m_source->isOpen ())
    {
      finish ();
      return;
    }
  auto const due = m_clock.elapsed () * sampleRate / 1000 + leadFrames;
  char discard[8192];
  auto const chunkFrames = static_cast<qint64> (sizeof discard) / m_bytesPerFrame;
  while (m_active && m_source && m_framesPulled < due)
    {
      auto const frames = std::min<qint64> (chunkFrames, due - m_framesPulled);
      // (reading can stop this output: the source closes it when the message ends)
      auto const source = m_source;
      auto const got = source->read (discard, frames * m_bytesPerFrame);
      m_framesPulled += frames;   // time passes whether the source had the samples or not
      if (got < 0) break;
    }
}
