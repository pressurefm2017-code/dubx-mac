// -*- Mode: C++ -*-
// DUBX demo mode: runs the synthetic band in the GUI thread. A little ahead
// of each T/R period it asks the main window what it is doing (mode, Rx and
// Tx frequencies, call, grid), lets the traffic decide who sends what, makes
// the audio (the encoders and lib/streaming_encode.f90 run in this thread, as
// the GUI's own transmitter does) and hands it to the demo audio source.
#ifndef DEMO_CONTROLLER_HPP__
#define DEMO_CONTROLLER_HPP__

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>

#include "Demo/DemoSignalGenerator.hpp"
#include "Demo/DemoTraffic.hpp"
#include "Demo/DemoIqSynth.hpp"

class DemoController final
  : public QObject
{
  Q_OBJECT

public:
  struct State
  {
    QString mode;              // MainWindow::m_mode
    int submode {0};           // m_nSubMode
    double trPeriod {15.0};    // m_TRperiod
    double rxFrequency {1500.0};   // where the decoder listens (FST4W: its own Rx frequency)
    QString myCall;
    QString myGrid;
    // what the decoder covers, so that the stations are put where it can decode them
    double decodeLow {0.0};        // Hz; 0 with decodeHigh 0: the mode's own band
    double decodeHigh {0.0};
    double fTol {0.0};             // +- Hz around rxFrequency for a decoder that takes one signal
    bool singleSignal {false};     // JT4; JT65 with VHF features
    bool emeDelay {false};         // Settings: "Decode after EME delay"
  };
  using StateProvider = std::function<State ()>;

  // Wideband DUB (WidebandMode): whether its receiver runs, and how
  struct WideState
  {
    bool active {false};
    int rateHz {192000};
  };
  using WideProvider = std::function<WideState ()>;

  explicit DemoController (StateProvider provider, QObject * parent = nullptr);
  ~DemoController () override;

  bool enabled () const {return m_enabled;}
  void setEnabled (bool on);

  // Also feed the wideband receiver's demo source
  void setWide (std::shared_ptr<Demo::IqSynth> synth, WideProvider provider);

  // The operator transmitted text at frequency Hz, starting now
  void operatorTransmitted (QString const& text, double frequency);

  // The spec the demo uses for a state (JTTY in 15 s blocks)
  static Demo::ModeSpec specFor (State const&);

  // What the operator had set for the air when the demo was switched on. A QSO
  // of the demo moves the audio frequencies and the Tx period as any QSO does;
  // the main window puts them back when the demo ends (demoRestoreDial).
  struct OperatorSettings
  {
    bool valid {false};
    QString mode;              // the audio frequencies belong to this mode
    int rxFrequency {0};
    int txFrequency {0};
    bool txFirst {false};
  };
  OperatorSettings operatorSettings;

  Q_SIGNAL void audioBlock (qint64 utcStartMs, QVector<qint16> samples) const;
  Q_SIGNAL void clearAudio () const;

private:
  Q_SLOT void tick ();
  void generate (qint64 startMs, Demo::ModeSpec const&, State const&);
  void wideTick (Demo::ModeSpec const&, qint64 now);

  StateProvider m_provider;
  QTimer m_timer;
  bool m_enabled {false};
  std::unique_ptr<Demo::Traffic> m_traffic;
  std::unique_ptr<Demo::SignalGenerator> m_generator;
  Demo::ModeSpec m_spec;
  bool m_haveSpec {false};
  qint64 m_generatedUntilMs {0};
  Demo::OperatorTx m_operator;
  Demo::Reception m_reception;        // the decoder's window the band was planned for
  Demo::Reception m_receptionSeen;    // the window last asked for
  int m_receptionTicks {0};           // for how many ticks it has been the same
  bool m_haveReception {false};

  std::shared_ptr<Demo::IqSynth> m_wideSynth;
  WideProvider m_wideProvider;
  std::unique_ptr<Demo::Traffic> m_wideTraffic;
  bool m_wideRunning {false};
  int m_wideRate {0};
  qint64 m_wideUntilMs {0};
};

#endif
