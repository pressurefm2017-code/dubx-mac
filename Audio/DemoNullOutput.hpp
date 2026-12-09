// -*- Mode: C++ -*-
#ifndef DEMO_NULL_OUTPUT_HPP__
#define DEMO_NULL_OUTPUT_HPP__

#include "Audio/AudioOutputSink.hpp"

#include <QElapsedTimer>
#include <QPointer>

class QIODevice;
class QTimer;

//
// DUBX demo mode: the audio output of a transmission that goes nowhere.
//
// It reads  the transmit source  (the modulator or the  JTTY stream)
// at the  pace of  a sound card  and throws the  samples away,  so a
// transmission in  the demo runs  its course  - and ends  - with no
// sound card  at all, and nothing  can reach a radio  through one. It
// lives in the audio thread, like the sound card output it stands in
// for.
//
class DemoNullOutput final
  : public AudioOutputSink
{
  Q_OBJECT

public:
  explicit DemoNullOutput (QObject * parent = nullptr);

  int bufferSize () const override {return leadFrames * 2;}
  int unplayedBufferBytes () const override {return 0;}

public Q_SLOTS:
  void setFormat (QAudioDeviceInfo const&, unsigned, int = 0) override {}
  void restart (QIODevice * source, TxEvidence::TxPlaybackContext,
                qint64 periodOffsetMs = -1) override;
  void suspend () override;
  void resume () override;
  void reset () override;
  void stop () override;
  void setAttenuation (qreal) override {}
  void resetAttenuation () override {}

private:
  Q_SLOT void pull ();
  void finish ();

  static constexpr int sampleRate = 48000;
  static constexpr int leadFrames = 4800;   // what a sound card buffers ahead: 0.1 s
  static constexpr int tickMs = 20;

  QPointer<QIODevice> m_source;
  QTimer * m_timer;
  QElapsedTimer m_clock;
  qint64 m_framesPulled {0};
  int m_bytesPerFrame {2};
  bool m_active {false};
  bool m_suspended {false};
};

#endif
