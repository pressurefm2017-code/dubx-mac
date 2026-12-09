// -*- Mode: C++ -*-
// DUBX demo mode: the receive audio of a synthetic band. The GUI thread
// (Demo/DemoController) hands over blocks of 12 kHz audio, each tied to the
// UTC time of its first sample; this source plays them into the detector in
// real time, at the detector's input rate, anchored to the system clock, and
// fills any gap with noise.
#ifndef DEMO_AUDIO_INPUT_HPP__
#define DEMO_AUDIO_INPUT_HPP__

#include "Audio/AudioInputSource.hpp"

#include <QMap>
#include <QPointer>
#include <QVector>

#include <random>

class QTimer;

class DemoAudioInput final
  : public AudioInputSource
{
  Q_OBJECT

public:
  explicit DemoAudioInput (QObject * parent = nullptr);

  Q_SLOT void start (QAudioDeviceInfo const&, int framesPerBuffer,
                     AudioDevice * sink, unsigned downSampleFactor,
                     AudioDevice::Channel channel = AudioDevice::Mono) override;
  Q_SLOT void suspend () override;
  Q_SLOT void resume () override;
  Q_SLOT void stop () override;
  Q_SLOT void reset (bool reportDroppedFrames) override;

  // A block of audio at 12000 Hz whose first sample is at UTC utcStartMs
  Q_SLOT void addBlock (qint64 utcStartMs, QVector<qint16> samples);
  Q_SLOT void clearBlocks ();

  static constexpr double noiseRms () {return 32.0;}   // about 30 dB on the level meter

private:
  Q_SLOT void tick ();
  void anchor ();
  float sample12k (qint64 index);

  QPointer<AudioDevice> m_sink;
  QTimer * m_timer;
  unsigned m_downSampleFactor {1};
  qint64 m_anchorMs {0};        // UTC of the first frame since start or resume
  qint64 m_framesEmitted {0};   // since then, at the detector's rate
  bool m_started {false};
  bool m_suspended {true};
  QMap<qint64, QVector<qint16>> m_blocks;   // by the 12 kHz index (UTC ms * 12) of their first sample
  std::mt19937 m_rng;
  std::normal_distribution<float> m_gauss;
  QVector<qint16> m_out;
};

#endif
