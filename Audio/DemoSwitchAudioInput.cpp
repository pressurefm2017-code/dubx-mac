#include "Audio/DemoSwitchAudioInput.hpp"

#include "Audio/DemoAudioInput.hpp"

#include "moc_DemoSwitchAudioInput.cpp"

DemoSwitchAudioInput::DemoSwitchAudioInput (AudioInputSource * real, QObject * parent)
  : AudioInputSource {parent}
  , m_real {real}
  , m_demo {new DemoAudioInput {this}}
{
  m_real->setParent (this);   // moves to the audio thread with this
  forward (m_real);
  forward (m_demo);
}

void DemoSwitchAudioInput::forward (AudioInputSource * source)
{
  // only the active source speaks for the stream
  connect (source, &AudioInputSource::error, this, [this, source] (QString message) {
      if (source == active ()) Q_EMIT error (message);
    });
  connect (source, &AudioInputSource::status, this, [this, source] (QString message) {
      if (source == active ()) Q_EMIT status (message);
    });
  connect (source, &AudioInputSource::streamDescriptorChanged, this,
           [this, source] (AudioStreamDescriptor descriptor) {
      if (source == active ()) setStreamDescriptor (descriptor);
    });
}

AudioInputSource * DemoSwitchAudioInput::active () const
{
  return m_demoOn ? static_cast<AudioInputSource *> (m_demo) : m_real;
}

void DemoSwitchAudioInput::start (QAudioDeviceInfo const& device, int framesPerBuffer,
                                  AudioDevice * sink, unsigned downSampleFactor,
                                  AudioDevice::Channel channel)
{
  m_device = device;
  m_framesPerBuffer = framesPerBuffer;
  m_sink = sink;
  m_downSampleFactor = downSampleFactor;
  m_channel = channel;
  m_started = true;
  m_suspended = false;
  active ()->start (device, framesPerBuffer, sink, downSampleFactor, channel);
  setStreamDescriptor (active ()->streamDescriptor ());
}

void DemoSwitchAudioInput::suspend ()
{
  m_suspended = true;
  active ()->suspend ();
}

void DemoSwitchAudioInput::resume ()
{
  m_suspended = false;
  active ()->resume ();
}

void DemoSwitchAudioInput::stop ()
{
  m_started = false;
  m_suspended = true;
  m_real->stop ();
  m_demo->stop ();
  clearStreamDescriptor ();
}

void DemoSwitchAudioInput::reset (bool reportDroppedFrames)
{
  active ()->reset (reportDroppedFrames);
}

void DemoSwitchAudioInput::setDemo (bool on)
{
  if (on == m_demoOn) return;
  auto * const previous = active ();
  m_demoOn = on;
  if (!m_started)
    {
      // not streaming yet: the next start goes to the new source; a demo
      // needs no device, so start it now if the detector is known
      if (on && m_sink)
        {
          previous->stop ();
          m_started = true;
          m_suspended = false;
          m_demo->start (m_device, m_framesPerBuffer, m_sink, m_downSampleFactor, m_channel);
          setStreamDescriptor (m_demo->streamDescriptor ());
        }
      return;
    }
  bool const suspended = m_suspended;
  previous->stop ();
  if (m_sink)
    {
      active ()->start (m_device, m_framesPerBuffer, m_sink, m_downSampleFactor, m_channel);
      setStreamDescriptor (active ()->streamDescriptor ());
      if (suspended) active ()->suspend ();
    }
}
