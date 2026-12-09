#include "Demo/DemoController.hpp"

#include <algorithm>
#include <cmath>

#include <QDateTime>

#include "Audio/DemoAudioInput.hpp"

#include "moc_DemoController.cpp"

DemoController::DemoController (StateProvider provider, QObject * parent)
  : QObject {parent}
  , m_provider {std::move (provider)}
  , m_traffic {new Demo::Traffic}
  , m_generator {new Demo::SignalGenerator}
{
  m_timer.setInterval (200);
  connect (&m_timer, &QTimer::timeout, this, &DemoController::tick);
}

DemoController::~DemoController () = default;

void DemoController::setWide (std::shared_ptr<Demo::IqSynth> synth, WideProvider provider)
{
  m_wideSynth = std::move (synth);
  m_wideProvider = std::move (provider);
  m_wideTraffic.reset (new Demo::Traffic);
  m_wideRunning = false;
}

void DemoController::wideTick (Demo::ModeSpec const& spec, qint64 now)
{
  if (!m_wideSynth || !m_wideProvider) return;
  auto const wide = m_wideProvider ();
  bool const on = wide.active && spec.mode == "DUB";
  qint64 const periodMs = qint64 (std::llround (spec.trPeriod * 1000.0));
  if (!on)
    {
      m_wideRunning = false;
      return;
    }
  auto const t = Demo::modeTraits (spec);
  if (!m_wideRunning || wide.rateHz != m_wideRate)
    {
      m_wideRunning = true;
      m_wideRate = wide.rateHz;
      m_wideSynth->clear ();
      // the whole I/Q band but its edges, one signal for every 3 kHz or so
      double const half = 0.45 * wide.rateHz;
      int const stations = std::max (4, std::min (18, int (2.0 * half / (t.bandwidth + 2500.0))));
      m_wideTraffic->setBand (-half, half - t.bandwidth, stations);
      m_wideTraffic->reset ();
      m_wideUntilMs = (now / periodMs) * periodMs;
    }
  if (m_wideUntilMs < (now / periodMs) * periodMs) m_wideUntilMs = (now / periodMs) * periodMs;
  qint64 const lead = std::min<qint64> (2000, periodMs / 2);
  while (m_wideUntilMs <= now + lead)
    {
      // no operator here: the wide band's stations work each other
      auto const txs = m_wideTraffic->next (spec, m_wideUntilMs / periodMs, 0.0, Demo::OperatorTx {});
      for (auto const& tx : txs)
        {
          auto const wave = Demo::renderTransmission (spec, tx.text,
                                                      Demo::IqSynth::audioCentre () - t.bandwidth / 2.0);
          if (wave.empty ()) continue;
          Demo::IqSynth::Signal sig;
          sig.audio.resize (wave.size ());
          for (std::size_t i = 0; i < wave.size (); ++i)
            sig.audio[i] = std::int16_t (std::lround (32767.0f * wave[i]));
          sig.offsetHz = tx.frequency + t.bandwidth / 2.0;
          sig.snr = tx.snr;
          sig.startMs = m_wideUntilMs + qint64 (std::llround ((t.startDelay + tx.dt) * 1000.0));
          m_wideSynth->add (sig);
        }
      m_wideUntilMs += periodMs;
    }
}

Demo::ModeSpec DemoController::specFor (State const& s)
{
  Demo::ModeSpec spec;
  spec.mode = s.mode.toStdString ();
  spec.submode = s.submode;
  spec.trPeriod = s.trPeriod;
  // JTTY has no periods: 15 s blocks; Echo's 3 s cycle is too short for a carrier
  if (s.mode == "JTTY") spec.trPeriod = 15.0;
  if (s.mode == "Echo" || s.mode == "FreqCal") spec.trPeriod = std::max (6.0, s.trPeriod);
  if (spec.trPeriod <= 0.0) spec.trPeriod = 15.0;
  return spec;
}

void DemoController::setEnabled (bool on)
{
  if (on == m_enabled) return;
  m_enabled = on;
  m_haveSpec = false;
  m_haveReception = false;
  m_receptionTicks = 0;
  m_traffic->reset ();
  m_generator->reset ();
  m_operator = {};
  m_wideRunning = false;
  if (m_wideSynth) m_wideSynth->clear ();
  Q_EMIT clearAudio ();
  if (on)
    {
      tick ();
      m_timer.start ();
    }
  else
    {
      m_timer.stop ();
    }
}

void DemoController::operatorTransmitted (QString const& text, double frequency)
{
  if (!m_enabled || !m_haveSpec) return;
  qint64 const periodMs = qint64 (std::llround (m_spec.trPeriod * 1000.0));
  m_operator.text = text.simplified ().toStdString ();
  m_operator.frequency = frequency;
  m_operator.period = QDateTime::currentMSecsSinceEpoch () / periodMs;
}

void DemoController::tick ()
{
  if (!m_enabled) return;
  auto const state = m_provider ();
  auto const spec = specFor (state);
  qint64 const now = QDateTime::currentMSecsSinceEpoch ();
  qint64 const periodMs = qint64 (std::llround (spec.trPeriod * 1000.0));
  if (periodMs <= 0) return;
  bool const fresh = !m_haveSpec || spec.mode != m_spec.mode || spec.submode != m_spec.submode
    || spec.trPeriod != m_spec.trPeriod;
  if (fresh)
    {
      // A new mode: a new band, starting with the period now running
      m_spec = spec;
      m_haveSpec = true;
      m_traffic->reset ();
      m_operator = {};
      m_wideRunning = false;
      Q_EMIT clearAudio ();
      m_generatedUntilMs = (now / periodMs) * periodMs;
    }
  m_traffic->setOperator (state.myCall.toStdString (), state.myGrid.toStdString ());
  // where the decoder looks, and when: stations it cannot decode show nothing
  // (the wideband receiver's band, m_wideTraffic, is not the audio decoder's)
  Demo::Reception reception;
  reception.low = state.decodeLow;
  reception.high = state.decodeHigh;
  reception.fTol = state.fTol;
  reception.singleSignal = state.singleSignal;
  reception.emeDelay = state.emeDelay;
  // A waterfall being resized moves the limits at every tick, and new limits
  // can mean a new band: they are taken when they have rested for a second.
  bool const limitsMoved = reception.low != m_reception.low || reception.high != m_reception.high;
  if (limitsMoved && m_haveReception && !fresh)
    {
      if (reception.low == m_receptionSeen.low && reception.high == m_receptionSeen.high) ++m_receptionTicks;
      else m_receptionTicks = 0;
      m_receptionSeen = reception;
      if (m_receptionTicks < 5)
        {
          reception.low = m_reception.low;
          reception.high = m_reception.high;
        }
    }
  m_reception = reception;
  m_haveReception = true;
  m_traffic->setReception (reception);
  qint64 const lead = std::min<qint64> (2000, periodMs / 2);
  // After a stall (the computer slept) do not catch up period by period
  if (m_generatedUntilMs < (now / periodMs) * periodMs)
    m_generatedUntilMs = (now / periodMs) * periodMs;
  while (m_generatedUntilMs <= now + lead)
    {
      generate (m_generatedUntilMs, spec, state);
      m_generatedUntilMs += periodMs;
    }
  wideTick (spec, now);
}

void DemoController::generate (qint64 startMs, Demo::ModeSpec const& spec, State const& state)
{
  qint64 const periodMs = qint64 (std::llround (spec.trPeriod * 1000.0));
  auto const txs = m_traffic->next (spec, startMs / periodMs, state.rxFrequency, m_operator);
  auto const pcm = m_generator->period (spec, txs, DemoAudioInput::noiseRms ());
  QVector<qint16> samples (int (pcm.size ()));
  std::copy (pcm.begin (), pcm.end (), samples.begin ());
  Q_EMIT audioBlock (startMs, samples);
}
