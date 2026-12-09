// -*- Mode: C++ -*-
// DUBX demo mode: the main window's receive audio source. It passes every
// call on to the real source (the sound card), or, while the demo is on, to
// the demo source (DemoAudioInput); switching restarts the stream the
// detector had with the same parameters, so the demo goes on and off live.
#ifndef DEMO_SWITCH_AUDIO_INPUT_HPP__
#define DEMO_SWITCH_AUDIO_INPUT_HPP__

#include "Audio/AudioInputSource.hpp"

#include <QAudioDeviceInfo>
#include <QPointer>

class DemoAudioInput;

class DemoSwitchAudioInput final
  : public AudioInputSource
{
  Q_OBJECT

public:
  // Takes ownership of real (no parent).
  explicit DemoSwitchAudioInput (AudioInputSource * real, QObject * parent = nullptr);

  DemoAudioInput * demo () const {return m_demo;}
  AudioInputSource * real () const {return m_real;}

  Q_SLOT void start (QAudioDeviceInfo const&, int framesPerBuffer,
                     AudioDevice * sink, unsigned downSampleFactor,
                     AudioDevice::Channel channel = AudioDevice::Mono) override;
  Q_SLOT void suspend () override;
  Q_SLOT void resume () override;
  Q_SLOT void stop () override;
  Q_SLOT void reset (bool reportDroppedFrames) override;

  // Demo on or off (queued from the GUI thread)
  Q_SLOT void setDemo (bool on);

private:
  AudioInputSource * active () const;
  void forward (AudioInputSource *);

  AudioInputSource * m_real;
  DemoAudioInput * m_demo;
  bool m_demoOn {false};
  bool m_started {false};
  bool m_suspended {true};
  QAudioDeviceInfo m_device;
  int m_framesPerBuffer {0};
  QPointer<AudioDevice> m_sink;
  unsigned m_downSampleFactor {1};
  AudioDevice::Channel m_channel {AudioDevice::Mono};
};

#endif
