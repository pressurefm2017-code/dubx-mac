// DUB wide mode in the main window (dub39).  The receiver, the shared memory and
// the decoder processes are WidebandMode (Wideband/WidebandMode.hpp); this file
// only connects it to the switch "Wideband", the wide waterfall, the decode window,
// Active Stations and the QSO controls.  The standard DUB decoder is not touched.

#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <cmath>
#include <limits>

#include <QAction>
#include <QDateTime>
#include <QHash>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QStringList>
#include <QTextBlock>
#include <QTextDocument>
#include <QTimer>
#include <QVector>

#include "DecodeClassification.hpp"
#include "DecodeOutputPlan.hpp"
#include "Decoder/decodedtext.h"
#include "DubProfile.hpp"
#include "Wideband/WidebandMode.hpp"
#include "Wideband/WidebandPanel.hpp"
#include "validators/LiveCQCallsign.hpp"
#include "widegraph.h"

extern bool m_muted;          // widgets/mainwindow.cpp: no sound alert for the row being shown
extern bool m_displayBand;    // ... the separator of a period names the band

namespace
{
  // Width of a DUB frame (all tones), Hz: the label of a station covers rf .. rf + width
  double frameWidthHz (int period, int submode)
  {
    return WidebandDecoder::frameWidth (period, submode);
  }

  QString gridOf (QString const& message)
  {
    static QRegularExpression const grid {R"(^[A-R]{2}[0-9]{2}$)"};
    QStringList words;
    for (auto const& w : message.split (' ')) if (!w.isEmpty ()) words << w;
    if (words.size () < 3) return {};
    auto const& last = words.last ();
    if (last == "RR73" || !grid.match (last).hasMatch ()) return {};
    return last;
  }

  //------------------------------------------------------------------ rows of the decode window
  // What the wide mode decodes is also shown in the decode window (the left pane), in rows laid
  // out as the standard decoder's are:
  //
  //   193000 -18  0.3  -80 %  CQ RD4D KO85
  //
  // with one difference.  The frequency column of such a row is not an audio frequency but the
  // offset from the centre of the I/Q band in kHz, always with its sign, as on the ruler of the
  // wide waterfall.  (A whole number without a point: the decodes are replayed to UDP clients
  // from the text of the window, and a point there means a WSPR spot.)  A double click on the
  // row takes the station over as a click on its label on the waterfall does.
  struct WideRows
  {
    struct Waiting
    {
      WidebandDecode decode;
      qint64 since = 0;                       // when it was decoded, ms since the epoch
    };
    QVector<Waiting> waiting;                 // decoded, not yet in the window
    QHash<QString, WidebandDecode> shown;     // the rows in the window, by their text
    QStringList order;                        // ... oldest first, to forget them in turn
    bool selectable = false;                  // a double click on a row comes here (widebandSetup)
    bool picked = false;                      // a double click fell on a row: widebandClicked ()
    WidebandDecode pickedRow;                 // ... takes the station of this one over
  };
  WideRows wideRows;                          // (a program has one main window)

  constexpr int RowHoldMs = 8000;             // a row waits this long at most for the standard decoder
  constexpr int RowsKept = 4000;              // rows whose station a double click still finds
  constexpr int RowsLookedAt = 600;           // rows of the window searched for the same message

  // "193000" (periods of less than a minute) or "1930": the start of the period
  QString rowTime (WidebandDecode const& d)
  {
    return d.period < 60 ? QString {"%1"}.arg (d.utc, 6, 10, QChar {'0'})
                         : QString {"%1"}.arg (d.utc / 100, 4, 10, QChar {'0'});
  }

  // The row with the given text in its frequency column (five characters, as the decoder's "i5")
  QString rowText (WidebandDecode const& d, QString const& frequency)
  {
    return rowTime (d)
      + QString {"%1"}.arg (qBound (-99, qRound (d.snr), 99), 4)
      + QString {"%1"}.arg (qBound (-9.9, double (d.dt), 99.9), 5, 'f', 1)
      + frequency.rightJustified (5) + QStringLiteral (" %  ") + d.message;
  }

  // Is this the text of a row of the wide mode?  Only such a row has a sign in its frequency
  // column.  It must never go the way of the standard decoder's rows, which would read "+62"
  // as an audio frequency of 62 Hz.
  bool rowOfWideMode (QString const& line)
  {
    static QRegularExpression const wide {R"(^(?:\d{4}|\d{6})[ \d.+-]{9} {1,3}[+-]\d{1,3} \S)"};
    return wide.match (line).hasMatch ();
  }

  // A row as the window holds it, less what was appended to it (country, distance)
  QString rowKey (QString line)
  {
    int const appended = line.indexOf (QChar::Nbsp);
    if (appended >= 0) line.truncate (appended);
    return line.trimmed ();
  }

  // Is this message of this period in the window already?
  bool rowPresent (QTextDocument const * document, QString const& time, QString const& payload)
  {
    int looked = 0;
    for (auto block = document->lastBlock (); block.isValid () && looked < RowsLookedAt;
         block = block.previous (), ++looked)
      {
        auto const text = block.text ();
        if (text.size () <= time.size () || !text.startsWith (time)
            || text.at (time.size ()) != QLatin1Char {' '}) continue;
        if (DecodedText {text}.payload () == payload) return true;
      }
    return false;
  }

  // Is the time of a row ("hhmm" or "hhmmss") later than that of the last separator?  Midnight
  // is no obstacle.  True also when there is no separator yet.
  bool laterTime (QString const& time, QString const& than)
  {
    auto const seconds = [] (QString const& t) {
      bool ok = false;
      int const v = t.toInt (&ok);
      if (!ok || v < 0) return -1;
      if (4 == t.size ()) return (v / 100) * 3600 + (v % 100) * 60;
      if (6 == t.size ()) return (v / 10000) * 3600 + (v / 100 % 100) * 60 + v % 100;
      return -1;
    };
    int const t1 = seconds (time), t0 = seconds (than);
    if (t1 < 0) return false;
    if (t0 < 0) return true;
    int const ahead = ((t1 - t0) % 86400 + 86400) % 86400;
    return ahead > 0 && ahead < 43200;
  }
}

void MainWindow::widebandSetup ()
{
  m_wideband = new WidebandMode {this};
  m_wideband->readSettings (*m_settings);
  m_wideband->setStore (m_settings);      // the panel (Wideband/WidebandPanel.hpp) saves on Apply

  connect (m_wideband, &WidebandMode::spectrumRow, this,
           [this] (QVector<float> bins, double fStartHz, double binHz) {
             m_wideGraph->setWidebandRow (bins, fStartHz, binHz);
           });
  connect (m_wideband, &WidebandMode::labelsChanged, this,
           [this] (QVector<WidebandLabel> const& labels) {
             m_wideGraph->setWidebandLabels (labels);
           });
  connect (m_wideband, &WidebandMode::centreChanged, this,
           [this] (double hz) {
             m_wideGraph->setWidebandMode (m_wideband->active (), hz);
           });
  connect (m_wideband, &WidebandMode::status, this,
           [this] (QString const& text) {
             if (!text.isEmpty ()) showStatusMessage (text);
           });
  // Why the wide waterfall is empty (no I/Q stream), drawn in it
  connect (m_wideband, &WidebandMode::hintChanged, this,
           [this] (QString const& text) { m_wideGraph->setWidebandStatus (text); });
  connect (m_wideband, &WidebandMode::decoded, this,
           [this] (WidebandDecode const& d) { widebandDecoded (d); });
  connect (m_wideGraph.data (), &WideGraph::widebandFrequencyClicked, this,
           [this] (double rfHz) { widebandClicked (rfHz); });
  connect (m_dubWideSwitch, &QPushButton::toggled, this, [this] (bool) {
      widebandSync ();
      if ("DUB" == m_mode)        // the heading follows the switch (the leading blanks stay as they are)
        {
          auto * label = ui->lh_decodes_headings_label;
          label->setText ((label->text ().startsWith ("  ") ? "  " : "") + dubDecodeHeading ());
        }
    });

  // The I/Q source and the decoder processes: Decode menu, and the switch's context menu
  auto * settings = new QAction {tr ("Wideband I/Q input..."), this};
  settings->setObjectName ("actionWideband_IQ_input");
  settings->setToolTip (tr ("DUB wide mode: I/Q source (TCI, sound card / VAC, Linrad), sample rate,"
                            " centre frequency and decoder processes"));
  connect (settings, &QAction::triggered, this, [this] {
    // In the window: the panel above the wide waterfall, if it is there and shown;
    // otherwise (wide mode off, or a layout without the panel) the dialog
    auto * panel = findChild<WidebandPanel *> ("widebandPanel");
    if (!panel) panel = m_wideGraph->findChild<WidebandPanel *> ("widebandPanel");
    if (panel && panel->isVisible ())
      {
        panel->setSetupShown (true);
        panel->window ()->raise ();
        panel->setFocus ();
        return;
      }
    if (m_wideband->editSettings (this)) m_wideband->saveSettings ();
    widebandSync ();
  });
  ui->menuDecode->addSeparator ();
  ui->menuDecode->addAction (settings);
  m_dubWideSwitch->setContextMenuPolicy (Qt::ActionsContextMenu);

  // The state line and the I/Q settings above the waterfall, in the main window and in
  // the separate waterfall window alike; shown only while the wide mode is on (DUB and
  // the switch).  No fixed height: the panel answers heightForWidth.
  auto * panel = new WidebandPanel {m_wideband, this};
  m_wideGraph->setHeaderWidget (panel);
  panel->setVisible (m_wideband->active ());
  connect (m_wideband, &WidebandMode::activeChanged, panel, &QWidget::setVisible);
  connect (panel, &WidebandPanel::applied, this, [this] { widebandSync (); });
  m_dubWideSwitch->addAction (settings);

  // The period, the letter, the calls and the Doppler follow the main window.  (A change
  // of mode calls widebandSync() itself; the timer is for everything else.)
  auto * timer = new QTimer {this};
  connect (timer, &QTimer::timeout, this, [this] { widebandSync (); });
  timer->start (250);
  QTimer::singleShot (0, this, [this] { widebandSync (); });

  // A double click on a row of the wide mode in the decode window takes its station over as a
  // click on its label on the waterfall does; the rows of the standard decoder go their usual
  // way.  (Without this connection no row of the wide mode is shown: the usual way would read
  // its frequency column as an audio frequency.)
  if (disconnect (ui->decodedTextBrowser, &DisplayText::selectCallsign, this, &MainWindow::doubleClickOnCall2))
    {
      wideRows.selectable = true;
      connect (ui->decodedTextBrowser, &DisplayText::selectCallsign, this,
               [this] (QString const& line, QString const& word, Qt::KeyboardModifiers modifiers,
                       QString const& token) {
                 auto const row = wideRows.shown.constFind (rowKey (line));
                 if (row == wideRows.shown.constEnd ())
                   {
                     if (rowOfWideMode (line))
                       {
                         // (a row older than the RowsKept last ones)
                         showStatusMessage (tr ("Wideband: this row is too old, click the station on the wide waterfall"));
                         return;
                       }
                     doubleClickOnCall2 (line, word, modifiers, token);
                     return;
                   }
                 if ("DUB" != m_mode)
                   {
                     showStatusMessage (tr ("Wideband: switch to DUB to take this station"));
                     return;
                   }
                 wideRows.pickedRow = row.value ();    // (a copy: rows may come and go meanwhile)
                 QScopedValueRollback<bool> picked {wideRows.picked, true};
                 widebandClicked (wideRows.pickedRow.rfHz);
               });
    }
  else
    {
      qWarning ("DUB wide mode: the double click of the decode window is not connected as expected;"
                " the decodes of the wide mode are not shown as rows");
    }

  // One decode of the wide mode into the decode window, by the way of the standard decoder's
  // rows (displayDecodedTextLine): the same filters, colours, country and sound alerts
  auto const showRow = [this] (WidebandDecode const& d) {
    auto const time = rowTime (d);
    // Read as a row of the standard decoder (the audio frequency the station gets when it is
    // taken over), shown with the offset from the centre of the band in kHz
    DecodedText const parsed {rowText (d, QString::number (ui->TxFreqSpinBox->value ()))};
    auto const line = rowText (d, QString::asprintf ("%+d", qRound ((d.rfHz - d.centreHz) / 1000.0)));
    // The standard decoder reads the receiver's audio passband, which lies inside the I/Q
    // band: a station there is decoded twice.  Its row - with the audio frequency, and the
    // QSO logic behind it - is the one to keep.
    if (rowPresent (ui->decodedTextBrowser->document (), time, parsed.payload ())) return;

    auto const band = nominalRxBand ();
    auto const facts = classifyDecode (parsed, m_mode, band, m_logBook, &m_config.lotw_users ());
    auto const filter = decodeFilterDecision (parsed, false, &facts);
    if (!filter.continueProcessing) return;
    bool const filtersForPounceOnly = m_config.filters_for_Wait_and_Pounce_only ();

    // The first row of a period: what the first row of the standard decoder does
    if ((m_config.insert_blank () || m_config.alert_Enabled ()) && laterTime (time, m_tBlankLine) && !m_diskData)
      {
        ui->decodedTextBrowser->new_period ();
        if (m_config.insert_blank () && SpecOp::FOX != m_specOp && (!filter.filtered || filtersForPounceOnly))
          {
            QString text;
            if (m_config.detailed_blank ())
              {
                auto const start = QDateTime::fromMSecsSinceEpoch (d.periodIndex * qint64 (d.period) * 1000, Qt::UTC);
                text = "------ " + start.toString ("yyyy-MM-dd - hh:mm:ss' UTC - '") + band + " - " + m_mode;
                if (m_config.DXCC ()) text += " ------";
              }
            else
              {
                bool const named = QDateTime::currentMSecsSinceEpoch () / 1000 - m_secBandChanged > 4 * int (m_TRperiod) / 4
                  || m_displayBand;
                text = (named ? ' ' + band : QString {}).rightJustified (40, '-');
              }
            if (ui->actionUse_Dark_Style->isChecked ())
              ui->decodedTextBrowser->insertText (text, QColor {"#a2a2a2"}, QColor {"#000000"});
            else
              ui->decodedTextBrowser->insertLineSpacer (text);
            m_tBlankLine = time;
          }
      }

    if (!DecodeOutputPlan::shouldDisplayLeft (false, m_mode, m_specOp, filter.filtered, filtersForPounceOnly)) return;
    QString call, grid;
    parsed.deCallAndGrid (call, grid);
    QScopedValueRollback<bool> quiet {m_muted, autoSelectIgnored (call, grid)};   // an ignored station: no sound
    displayDecodedTextLine (parsed.withDisplayString (line), line.toLatin1 (), calculateDistanceAndBearing (parsed),
                            false, 0.f, false, facts);
    if (m_position != 0) ui->decodedTextBrowser->horizontalScrollBar ()->setValue (m_position);
    applyHighlighting (parsed, ui->decodedTextBrowser, true, play_Wanted, play_DXcall, &facts);
    playDecodeAlertSound (play_Wanted, play_DXcall);
    play_Wanted = play_DXcall = false;

    auto const key = rowKey (line);
    if (!wideRows.shown.contains (key)) wideRows.order << key;
    wideRows.shown.insert (key, d);
    while (wideRows.order.size () > RowsKept) wideRows.shown.remove (wideRows.order.takeFirst ());
  };

  // A row waits until the standard decoder has finished with its period (not for long: it
  // may be at work on something else), so that of two rows of a station the standard one comes first
  connect (timer, &QTimer::timeout, this, [this, showRow] {
    if (wideRows.waiting.isEmpty ()) return;
    if (!m_wideband->active () || !wideRows.selectable)
      {
        wideRows.waiting.clear ();
        return;
      }
    auto const now = QDateTime::currentMSecsSinceEpoch ();
    bool const busy = decoderBusy ();
    int ready = 0;
    while (ready < wideRows.waiting.size ())
      {
        qint64 const waited = now - wideRows.waiting[ready].since;
        if (busy && waited >= 0 && waited < RowHoldMs) break;
        ++ready;
      }
    if (!ready) return;
    auto const rows = wideRows.waiting.mid (0, ready);
    wideRows.waiting.remove (0, ready);
    for (auto const& row : rows) showRow (row.decode);
  });
}

void MainWindow::widebandSync ()
{
  if (!m_wideband) return;
  bool const on = "DUB" == m_mode && m_dubWideSwitch && m_dubWideSwitch->isChecked ();
  if (on)
    {
      m_wideband->setPeriod (int (m_TRperiod), m_nSubMode);
      WidebandDecodeParams p;
      p.effort = qBound (1, m_ndepth & 7, 3);
      p.maxDrift = ui->sbMaxDrift->value ();
      p.eme = m_config.decode_at_52s ();
      p.mycall = m_config.my_callsign ();
      p.hiscall = m_hisCall;
      p.hisgrid = m_hisGrid;
      // The same software Doppler compensation as the standard decoder (Decode menu,
      // "DUB Doppler"): this station's own drift over each period is taken out of the
      // whole band.  The CAT Doppler tracking of the Astronomical Data window retunes the
      // rig between periods as it does in the standard mode.
      p.dopplerCurve = [this] (qint64 periodStartMs, double& rate, double& accel) {
        return dubDopplerCurve (QDateTime::fromMSecsSinceEpoch (periodStartMs, Qt::UTC), rate, accel);
      };
      m_wideband->setDecodeParams (p);
    }
  if (on != m_wideband->active ())
    {
      m_wideband->setActive (on);
      m_wideGraph->setWidebandMode (on, m_wideband->centreHz ());
      if (!on) m_wideGraph->setWidebandLabels ({});
      m_wideGraph->setWidebandStatus (m_wideband->hint ());
      showStatusMessage (on ? tr ("DUB wide mode on: decoding the I/Q band segment")
                            : tr ("DUB standard mode: the receiver's audio passband"));
    }
}

void MainWindow::widebandDecoded (WidebandDecode const& d)
{
  auto const nowUtc = QDateTime::currentDateTimeUtc ();
  auto const heardAt = QDateTime::fromMSecsSinceEpoch (d.periodIndex * qint64 (d.period) * 1000, Qt::UTC);
  auto const submode = dubSubmodeName (d.period, d.submode);
  // Active Stations: kHz above the MHz of the dial.  Fsked is where the dial goes for
  // the station to fall on our Tx audio frequency.
  qint64 const mhz = qint64 (m_operatingFrequency.rx () / 1000000);
  double const frx = d.rfHz / 1000.0 - mhz * 1000.0;
  double const fsked = (d.rfHz - ui->TxFreqSpinBox->value ()) / 1000.0 - mhz * 1000.0;

  QsoHistory::Message heard;
  heard.time = heardAt;
  heard.kHz = frx;
  heard.snr = qRound (d.snr);
  heard.submode = submode;
  heard.dub = true;
  heard.text = d.message;
  m_qsoHistory.add (heard, nowUtc);

  auto const call = WidebandMode::senderCall (d.message);
  if (!call.isEmpty () && (stdCall (call) || LiveCQ::isValidCallsign (call)))
    {
      auto& station = m_EMECall[call];
      station.frx = frx;
      station.fsked = fsked;
      station.nsnr = qRound (d.snr);
      station.lastHeard = heardAt;
      station.submode = submode;
      station.dub = true;
      auto const grid = gridOf (d.message);
      if (!grid.isEmpty ()) station.grid4 = grid;
      station.ready2call = d.message.startsWith ("CQ ");
    }
  refreshQmapActiveStations (nowUtc);

  // ... and a row of the decode window (widebandSetup shows it)
  if (wideRows.selectable) wideRows.waiting.push_back ({d, nowUtc.toMSecsSinceEpoch ()});
}

// A click on the wide waterfall: on a station's label, take it over (its frequency,
// its call and locator, the other T/R half); anywhere else, only tune there.  A double
// click on a row of the wide mode in the decode window does the same for the row's station.
void MainWindow::widebandClicked (double rfHz)
{
  // (the row a double click in the decode window fell on, if this is one)
  WidebandDecode const pickedRow = wideRows.pickedRow;
  bool const fromRow = wideRows.picked;
  wideRows.picked = false;
  WidebandDecode const * const row = fromRow ? &pickedRow : nullptr;
  // (a row outlives the wide mode: its station can be taken over in the standard mode too)
  if (!m_wideband || (!row && !m_wideband->active ())) return;
  // Nothing changes under a transmission: not the frequency, not the station being worked
  if (m_transmitting)
    {
      showStatusMessage (tr ("Wideband: not while transmitting"));
      return;
    }
  // Without a centre frequency (a sound card or Linrad with none set) the waterfall has
  // no RF scale: there is nowhere to tune to
  if ((row ? row->centreHz : m_wideband->centreHz ()) <= 0.0 || !(rfHz > 0.0))
    {
      showStatusMessage (tr ("Wideband: set the centre frequency of the I/Q input first"));
      return;
    }
  double const width = frameWidthHz (int (m_TRperiod), m_nSubMode);
  WidebandLabel best;
  if (row)
    {
      // The station that sent the row, where it was heard last if its label is still there
      auto const call = WidebandMode::senderCall (row->message);
      if (!call.isEmpty () && (stdCall (call) || LiveCQ::isValidCallsign (call)))
        {
          best = {row->rfHz, call, row->snr};
          for (auto const& label : m_wideband->labels ()) if (label.call == call) best = label;
        }
    }
  else
    {
      double bestDistance = std::numeric_limits<double>::max ();
      for (auto const& label : m_wideband->labels ())
        {
          if (label.call.isEmpty ()) continue;
          if (rfHz < label.rfHz - 50.0 || rfHz > label.rfHz + width + 50.0) continue;
          double const distance = std::abs (rfHz - (label.rfHz + width / 2));
          if (distance < bestDistance) {bestDistance = distance; best = label;}
        }
    }
  double const rf = best.call.isEmpty () ? rfHz : best.rfHz;
  double const dialHz = rf - ui->TxFreqSpinBox->value ();
  if (!(dialHz >= 1000.0 && dialHz < 3.0e11)) return;   // Frequency is unsigned: never a negative one
  Frequency const dial = Frequency (std::llround (dialHz));
  bool const frequencyChanged = requestNominalFrequencyChange (dial, FrequencyRequestOrigin::User);
  if (frequencyChanged) setXIT (ui->TxFreqSpinBox->value ());
  if (best.call.isEmpty () || SpecOp::NONE != m_specOp) return;

  // Never carry a transmission over to another station
  if (ui->autoButton->isChecked ()) ui->autoButton->click ();
  auto const station = m_EMECall.value (best.call);
  QScopedValueRollback<bool> selectionContext {m_bDoubleClicked};
  cancelAutomaticCQSelection ();
  m_deCall = best.call;
  m_deGrid = station.grid4;
  if (row && m_deGrid.isEmpty ()) m_deGrid = gridOf (row->message);
  // It sent in the period it was heard in last: we send in the other half
  qint64 const period = qMax (1, int (m_TRperiod));
  qint64 heard = station.lastHeard.isValid () ? station.lastHeard.toMSecsSinceEpoch () / 1000 : 0;
  if (row) heard = qMax (heard, row->periodIndex * qint64 (row->period));
  qint64 const index = heard / period;
  m_txFirst = (index & 1) != 0;
  m_bDoubleClicked = true;
  setDXInfo (m_deCall, m_deGrid);
  int const report = qBound (-50, int (best.snr), 49);
  ui->rptSpinBox->setValue (report);
  genStdMsgs (QString::number (report));
  setTxMsg (1);
  ui->txFirstCheckBox->setChecked (m_txFirst);
  showStatusMessage (tr ("Wideband: %1 at %2 MHz").arg (best.call).arg (rf / 1e6, 0, 'f', 6));
}
