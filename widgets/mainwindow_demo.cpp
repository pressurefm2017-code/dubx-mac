// DUBX demo mode in the main window: the menu item Mode > Demo mode, the
// DEMO label in the status bar, and the wiring of the synthetic band
// (Demo/DemoController) to the receive audio (Audio/DemoSwitchAudioInput).
//
// While the demo is on nothing leaves the program:
//  - no command goes to the radio and it counts as offline (the gate is in
//    Configuration: set_demo_mode), PTT is not raised;
//  - a transmission runs its course, so that the sequencing and the demo
//    stations' answers can be tried out, but its audio is silence played
//    into nothing (Audio/DemoNullOutput): no sound card is needed for it;
//  - what is decoded is not spotted, not sent to other programs, not written
//    to ALL.TXT, and a completed QSO is not logged (demoQuiet, demoDeclineLog;
//    the other guards are where the outputs are, marked "demo").

#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <algorithm>
#include <cmath>

#include <QAction>
#include <QDir>
#include <QLabel>
#include <QMenu>
#include <QMetaObject>
#include <QMutexLocker>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QThread>
#include <QTimer>

#include "commons.h"
#include "DecDataMutex.hpp"
#include "Audio/DemoAudioInput.hpp"
#include "Audio/DemoNullOutput.hpp"
#include "Audio/DemoSwitchAudioInput.hpp"
#include "Demo/DemoController.hpp"
#include "Detector/Detector.hpp"
#include "Modulator/Modulator.hpp"
#include "widgets/DubxTheme.hpp"
#include "widgets/widegraph.h"

#if __has_include("Wideband/WidebandMode.hpp")
#include "Wideband/WidebandMode.hpp"
#define DUBX_DEMO_WIDEBAND 1
#endif

extern qint32 g_iptt;
extern dec_data_t& dec_data;

void MainWindow::demoSetup ()
{
  m_demoInput = qobject_cast<DemoSwitchAudioInput *> (m_soundInput);

  m_demo = new DemoController {[this] {return demoState ();}, this};
  if (m_demoInput)
    {
      // the demo source lives in the audio thread: queued
      connect (m_demo, &DemoController::audioBlock, m_demoInput->demo (),
               &DemoAudioInput::addBlock, Qt::QueuedConnection);
      connect (m_demo, &DemoController::clearAudio, m_demoInput->demo (),
               &DemoAudioInput::clearBlocks, Qt::QueuedConnection);
    }

  // where a transmission of the demo plays: nowhere (in the audio thread, like the sound card)
  m_demoOutput = new DemoNullOutput;
  m_demoOutput->moveToThread (&m_audioThread);
  connect (&m_audioThread, &QThread::finished, m_demoOutput, &QObject::deleteLater);

  m_demoAction = new QAction {tr ("Demo mode"), this};
  m_demoAction->setObjectName ("actionDemoMode");
  m_demoAction->setCheckable (true);
  m_demoAction->setToolTip (tr ("Receive a synthetic band in the current mode, with no radio:"
                                " stations calling CQ, making QSOs and answering you."
                                " Nothing is transmitted while it is on."));
  m_demoAction->setEnabled (m_demoInput != nullptr);
  ui->menuMode->addSeparator ();
  ui->menuMode->addAction (m_demoAction);
  connect (m_demoAction, &QAction::toggled, this, &MainWindow::setDemoMode);

  m_demoLabel = new QLabel {tr ("DEMO"), this};
  m_demoLabel->setObjectName ("labDemoMode");
  m_demoLabel->setAlignment (Qt::AlignHCenter);
  m_demoLabel->setMinimumSize (QSize {60, 18});
  m_demoLabel->setToolTip (tr ("Demo mode: the receive audio is synthetic, not from the radio."
                               "\nNothing goes on the air: PTT is not raised and the transmit audio is silent."));
  DubxTheme::setSheet (m_demoLabel, "QLabel{color: #000000; background-color: #f5a524; font-weight: bold}");
  statusBar ()->insertWidget (0, m_demoLabel);
  m_demoLabel->setVisible (false);
}

DemoController::State MainWindow::demoState () const
{
  DemoController::State s;
  s.mode = m_mode;
  s.submode = m_nSubMode;
  s.trPeriod = m_TRperiod;
  s.rxFrequency = ui->RxFreqSpinBox->value ();
  s.myCall = m_config.my_callsign ();
  s.myGrid = m_config.my_grid ();

  // What the decoder covers, as MainWindow::decode sets it up: a station
  // outside of it is on the waterfall and never in the decode windows.
  s.fTol = ui->sbFtol->value ();
  s.emeDelay = m_config.decode_at_52s ();
  s.singleSignal = "JT4" == m_mode || ("JT65" == m_mode && m_config.enable_VHF_features ());
  double low = m_wideGraph->nStartFreq ();
  double high = m_wideGraph->Fmax ();
  if ("DUB" == m_mode)
    {
      low = std::min (low, 200.0);
      high = std::max (high, 3000.0);
    }
  else if ("FST4" == m_mode)
    {
      if (m_config.single_decode ())
        {
          low = s.rxFrequency - s.fTol;
          high = s.rxFrequency + s.fTol;
        }
      else
        {
          low = ui->sbF_Low->value ();
          high = ui->sbF_High->value ();
        }
    }
  else if ("FST4W" == m_mode)
    {
      s.rxFrequency = ui->sbFST4W_RxFreq->value ();
      s.fTol = ui->sbFST4W_FTol->value ();
      low = std::max (low, s.rxFrequency - s.fTol);
      high = std::min (high, s.rxFrequency + s.fTol);
    }
  else if ("WSPR" == m_mode || "JTTY" == m_mode || "Echo" == m_mode || "FreqCal" == m_mode)
    {
      low = high = 0.0;         // the mode's own band
    }
  // (in round figures: the waterfall's upper limit moves with every pixel of its width)
  s.decodeLow = 50.0 * std::ceil (low / 50.0);
  s.decodeHigh = 50.0 * std::floor (high / 50.0);
  return s;
}

bool MainWindow::demoQuiet () const
{
  // ... and for a few seconds after it: what is decoded then was still received in the demo
  return m_demoMode || (m_demoLeft.isValid () && m_demoLeft.elapsed () < 5000);
}

AudioOutputSink * MainWindow::txOutputSink () const
{
  return m_demoMode && m_demoOutput ? static_cast<AudioOutputSink *> (m_demoOutput) : m_soundOutput;
}

QDir MainWindow::demoSaveDir () const
{
  // recordings of the demo band, should the operator save them, apart from the real ones
  QDir dir {m_config.save_directory ().absoluteFilePath ("demo")};
  dir.mkpath (".");
  return dir;
}

QString MainWindow::demoDataPath () const
{
  QDir dir {m_config.writeable_data_dir ().absoluteFilePath ("demo")};
  dir.mkpath (".");
  return dir.absolutePath ();
}

// Nothing received or armed on one side of the demo switch has an effect on
// the other: decodes in flight are dropped (their context changes with
// m_demoMode), the audio of the period under way and the averages are
// forgotten, and so are the stations in the windows and the DX call.
void MainWindow::demoBoundary ()
{
  cancelPendingFt8Decode ("demo mode switched");
  {
    QMutexLocker lock {&dec_data_mutex ()};
    std::fill_n (dec_data.d2, sizeof (dec_data.d2) / sizeof (dec_data.d2[0]), qint16 {0});
    dec_data.params.kin = 0;
  }
  m_dataAvailable = false;
  m_nclearave = 1;
  m_q65ClearAveragesPending = true;
  m_jt65ClearAveragesPending = true;
  ui->decodedTextBrowser->erase ();
  ui->decodedTextBrowser2->erase ();
  clearDX ();
  m_qsoHistory.clear ();
  m_EMECall.clear ();
  m_recentCall.clear ();
  m_decodedGridHistory = DecodedGridHistory {};
  m_dubAutoCallTried.clear ();
}

// Back to the frequency the radio is on: in the demo the dial moves in the
// program only (the radio is not told). And back to the operator's settings
// for the air that a QSO of the demo has moved: the audio frequencies and the
// Tx period. Called while the radio is still out of reach, so that none of it
// is a command to the radio; setDemoMode tells the radio where things are.
void MainWindow::demoRestoreDial ()
{
  auto& saved = m_demo->operatorSettings;
  if (saved.valid)
    {
      saved.valid = false;
      ui->txFirstCheckBox->setChecked (saved.txFirst);
      if (saved.mode == m_mode)   // (another mode has set its own)
        {
          ui->RxFreqSpinBox->setValue (saved.rxFrequency);
          ui->TxFreqSpinBox->setValue (saved.txFrequency);
        }
    }
  auto frequency = m_demoEntryFrequency;
  if (m_rigState.online () && m_rigState.frequency ()
      && m_rigState.frequency () != m_demoEntryRigFrequency)
    {
      frequency = m_rigState.frequency ();      // the radio was tuned meanwhile
    }
  if (frequency && frequency != m_operatingFrequency.rx ())
    {
      requestNominalFrequencyChange (frequency, FrequencyRequestOrigin::Automatic);
      // A band's DUB profile (period and letter) comes with the band, from the
      // event loop (displayDialFrequency), and reaches the settings from timers
      // of the two spin boxes. When the program is closing there is no later:
      // the settings would keep the demo band's profile.
      if (m_closing)
        {
          dubApplyBandDefault (frequency);
          if ("DUB" == m_mode)
            {
              m_settings->setValue ("TRPeriod_DUB", ui->sbTR->value ());
              m_settings->setValue ("SubMode_DUB", ui->sbSubmode->value ());
            }
        }
    }
}

void MainWindow::setDemoMode (bool on)
{
  if (!m_demoInput || on == m_demoMode) return;
  if (m_transmitting || m_tune || 1 == g_iptt || ptt1Timer.isActive () || m_tx_when_ready
      || m_jttyTxLifecycle.active () || !m_jttyTransmitQueue.empty ())
    {
      // Not in the middle of a transmission: one on the air is stopped by the
      // operator, not by a menu item, and one of the demo must not go on as a real one
      QSignalBlocker blocker {m_demoAction};
      m_demoAction->setChecked (m_demoMode);
      showStatusMessage (tr ("Stop transmitting before switching the demo mode on or off."));
      return;
    }

  // Whatever is armed is disarmed: Enable Tx, Auto CQ, Auto Call, the beacon,
  // a tune in waiting. Nothing armed for the air starts in the demo, and -
  // more to the point - nothing armed in the demo starts on the air.
  on_stopTxButton_clicked ();
  demoBoundary ();

  bool const tciAudio = m_config.tci_audio () && m_config.is_tci ();
  if (on)
    {
      m_demoEntryFrequency = m_operatingFrequency.rx ();
      m_demoEntryRigFrequency = m_rigState.frequency ();
      auto& saved = m_demo->operatorSettings;
      saved.valid = true;
      saved.mode = m_mode;
      saved.rxFrequency = ui->RxFreqSpinBox->value ();
      saved.txFrequency = ui->TxFreqSpinBox->value ();
      saved.txFirst = ui->txFirstCheckBox->isChecked ();
      statusUpdate ();          // the last other programs hear until the demo ends: idle, no DX call
    }
  else
    {
      m_demo->setEnabled (false);
      demoRestoreDial ();
    }

  m_demoMode = on;
  m_demoAction->setChecked (on);
  m_demoLabel->setVisible (on);
  m_receiveConsumer.invalidate ();
  m_receiveQueue.clear ();
  // TCI audio: stop the demo stream first, so that the sound card is not opened in between
  if (!on && tciAudio) Q_EMIT stopAudioInputStream ();
  QMetaObject::invokeMethod (m_demoInput, "setDemo", Qt::QueuedConnection, Q_ARG (bool, on));
  if (on)
    {
      if (tciAudio)
        {
          // the demo, not the radio, feeds the detector
          Q_EMIT m_config.transceiver_audio (false);
          m_tci_audio = false;
          startSoundcardInputStream ();
          // What the program's own streams were not told while the radio's did
          // the work (a mode's setup tells one side only): without the period
          // and the block size the detector never has a period to decode.
          m_modulator->setTRPeriod (m_TRperiod);
          m_detector->setTRPeriod (m_TRperiod);
          Q_EMIT FFTSize (m_FFTSize);
          Q_EMIT transmitFrequency (ui->TxFreqSpinBox->value () - m_operatingFrequency.audioOffset ());
          if (!m_monitoring) Q_EMIT suspendAudioInputStream ();
        }
      m_config.set_demo_mode (true);             // from here on no command reaches the radio
      Q_EMIT outAttenuationChanged (999.0);      // (and the sound card output, unused, is silent)
#ifdef DUBX_DEMO_WIDEBAND
      // the wideband DUB receiver (made after demoSetup) takes its I/Q from the demo band too
      if (m_wideband)
        m_demo->setWide (m_wideband->demoSynth (), [this] {
            DemoController::WideState w;
            w.active = m_wideband && m_wideband->active () && m_wideband->demo ();
            w.rateHz = m_wideband ? m_wideband->settings ().iq.rateHz : 192000;
            return w;
          });
      if (m_wideband)
        m_wideband->setDemo (true, double (m_demoEntryFrequency ? m_demoEntryFrequency
                                           : m_rigState.frequency ()));
#endif
      m_demo->setEnabled (true);
      if (!m_monitoring) on_monitorButton_clicked (true);
    }
  else
    {
#ifdef DUBX_DEMO_WIDEBAND
      if (m_wideband) m_wideband->setDemo (false, 0.0);
#endif
      m_config.set_demo_mode (false);
      m_operatingFrequency.setConnectionGeneration (m_config.frequency_generation (),
                                                    m_config.is_transceiver_online ());
      m_demoLeft.start ();
      if (tciAudio)
        {
          m_tci_audio = true;
          // what the radio's audio streams were not told meanwhile
          Q_EMIT m_config.transceiver_period (m_TRperiod);
          Q_EMIT m_config.transceiver_blocksize (m_FFTSize);
          if (m_monitoring) Q_EMIT m_config.transceiver_audio (true);
        }
      on_outAttenuation_valueChanged (ui->outAttenuation->value ());   // the drive the slider sets
      setXIT (ui->TxFreqSpinBox->value ());      // the transmit frequency as the radio has it (split)
      if (m_demoRigFailed)
        {
          // the radio's connection failed while the demo was on: now it matters
          m_demoRigFailed = false;
          QTimer::singleShot (0, this, SLOT (rigOpen ()));
        }
    }
  if ("JTTY" == m_mode) updateJttyReceiveContext ();   // its decoder starts afresh on the new source
  statusUpdate ();
}

void MainWindow::demoOperatorTransmitted ()
{
  // (JTTY tells the demo from execute_jtty_tones, where its text is queued)
  if (!m_demoMode || !m_demo || m_tune || m_mode == "JTTY") return;
  m_demo->operatorTransmitted (m_currentMessage, ui->TxFreqSpinBox->value ());
}

// A QSO completed in the demo: as far as the sequencing goes it is logged
// (the DX call is cleared, Enable Tx goes off, as the settings say), but the
// log window is not shown and nothing is written or sent: see acceptQSO.
bool MainWindow::demoDeclineLog ()
{
  if (!m_openLogQso || !m_openLogQso->demo) return false;
  auto const data = m_openLogQso->data;
  acceptQSO (data.dateTimeOff, data.call, data.grid, data.dialFreq, data.mode,
             data.rptSent, data.rptRcvd, QString {}, QString {}, QString {}, data.dateTimeOn,
             data.operatorCall, data.myCall, data.myGrid, data.xSent, data.xRcvd,
             QString {}, QString {}, QString {}, QString {}, QByteArray {});
  showStatusMessage (tr ("Demo mode: the QSO with %1 is complete; nothing is logged.").arg (data.call));
  m_openLogQso.reset ();
  logQSOTimer.start (0);
  return true;
}
