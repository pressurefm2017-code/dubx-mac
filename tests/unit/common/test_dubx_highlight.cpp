// SPDX-License-Identifier: GPL-3.0-or-later
// Decode highlighting in the modern looks (DubxHighlight, DisplayText): the contrast of every
// highlight class in both looks, the classic look left exactly as it was, the arrival of new
// rows (no timer when idle, bursts, the block limit), the text never touched, and - with
// DUBX_HL_SHOTS=<directory> - pictures of the panes fed through the API the main window uses.
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>
#include <memory>

#include "commons.h"
#include "Configuration.hpp"
#include "DecodeClassification.hpp"
#include "MetaDataRegistry.hpp"
#include "Decoder/decodedtext.h"
#include "logbook/logbook.h"
#include "models/DecodeHighlightingModel.hpp"
#include "widgets/DecodeHighlightingListView.hpp"
#include "widgets/DubxHighlight.hpp"
#include "widgets/DubxTheme.hpp"
#include "widgets/displaytext.h"

namespace
{
  dec_data_t test_dec_data {};
  int constexpr tone_buffer_size {250};

  using Highlight = DecodeHighlightingModel::Highlight;
  using Look = DubxTheme::Look;
  using Kind = DubxHighlight::Kind;

  Kind kindOf (Highlight type)
  {
    switch (type)
      {
      case Highlight::CQ: return Kind::CQ;
      case Highlight::MyCall: return Kind::MyCall;
      case Highlight::Tx: return Kind::Tx;
      default: return Kind::Plain;
      }
  }

  QColor colourOf (QBrush const& brush)
  {
    return brush.style () == Qt::NoBrush ? QColor {} : brush.color ();
  }

  char const * lookName (Look look)
  {
    return look == Look::Dark ? "dark" : look == Look::Light ? "light" : "classic";
  }

  void applyLook (Look look)
  {
    auto font = qApp->font ();
    DubxTheme::install (*qApp, look, font);
    qApp->setStyleSheet (DubxTheme::modern () ? DubxTheme::modernStyleSheet (font) : QString {});
  }

  QTimer * arrivalTimer (DisplayText& display)
  {
    return display.findChild<QTimer *> ("dubxArrivalTimer", Qt::FindDirectChildrenOnly);
  }

  struct PaintCounter final
    : public QObject
  {
    int paints {0};
    bool eventFilter (QObject *, QEvent * event) override
    {
      if (event->type () == QEvent::Paint) ++paints;
      return false;
    }
  };
}

// The transceiver objects linked through wsjt_qt reference globals normally owned by MainWindow.
dec_data_t& dec_data = test_dec_data;
int volatile itone[tone_buffer_size] {};
int volatile icw[tone_buffer_size] {};

float gran ()
{
  return 0.0f;
}

class DubxHighlightTest final
  : public QObject
{
  Q_OBJECT

  QTemporaryDir directory_;
  QNetworkAccessManager network_;
  std::unique_ptr<QSettings> settings_;
  std::unique_ptr<Configuration> configuration_;

  void createConfiguration ()
  {
    configuration_.reset ();
    settings_.reset (new QSettings {directory_.filePath ("settings.ini"), QSettings::IniFormat});
    settings_->clear ();
    auto highlights = DecodeHighlightingModel::default_items ();
    for (auto& highlight : highlights) highlight.enabled_ = true;
    settings_->setValue ("Configuration/DecodeHighlighting", QVariant::fromValue (highlights));
    settings_->sync ();
    configuration_.reset (new Configuration {&network_, QDir {directory_.path ()}, settings_.get (), nullptr});
  }

  // a period of decodes, as the main window shows them
  void feed (DisplayText& band, DisplayText& rx, LogBook const& logbook)
  {
    QString const me {"EA8DUB"};
    auto const decode = [&] (DisplayText& pane, QString const& line, QString const& mode,
                             DecodeHighlightingModel::HighlightTypes const& types = {}) {
      DecodedText const decoded {line};
      if (types.empty ())
        {
          pane.displayDecodedText (decoded, me, mode, false, logbook, "20m");
          return;
        }
      auto classification = classifyDecode (decoded, mode, "20m", logbook);
      classification.highlights = types;
      pane.displayDecodedText (decoded, me, mode, true, logbook, "20m", false, false, false, 0.0, false, -99,
                               QString {}, true, &classification);
    };
    band.insertText ("------ 2026-12-08 - 18:30:00 UTC - 20m - FT8 ------", "#a2a2a2", "#000000");
    decode (band, "183000 -12  0.3 1200 ~  CQ K1ABC FN42", "FT8");
    decode (band, "183000  -5  0.1  900 ~  EA8DUB K1ABC -10", "FT8");
    decode (band, "183000 -17  0.4 1450 ~  K1ABC DL1XYZ JO62", "FT8");
    decode (band, "183000  -3  0.2 2100 ~  CQ DX JA1XYZ PM95", "FT8", {Highlight::CQ, Highlight::DXCC});
    decode (band, "183000 -21  0.1  655 ~  CQ UA9ABC MO27", "FT8", {Highlight::CQ, Highlight::DXCCBand});
    decode (band, "183000  -9 -0.2 1810 ~  CQ TA2ABC KN40", "FT8", {Highlight::CQ, Highlight::Continent});
    decode (band, "183000 -14  0.5 2350 ~  CQ TA1ABC KN41", "FT8", {Highlight::CQ, Highlight::ContinentBand});
    decode (band, "183000  -1  0.0  410 ~  CQ DL1XYZ JO62", "FT8", {Highlight::CQ, Highlight::CQZone});
    decode (band, "183000 -19  0.3 1675 ~  CQ DL2ABC JN58", "FT8", {Highlight::CQ, Highlight::CQZoneBand});
    decode (band, "183000 -11  0.2 1320 ~  CQ K9ZZZ EN52", "FT8", {Highlight::CQ, Highlight::Grid});
    decode (band, "183000  -7  0.1 2590 ~  CQ K4QRP EM73", "FT8", {Highlight::CQ, Highlight::GridBand});
    decode (band, "183000 -15  0.4  760 ~  CQ JA7XYZ QM08", "FT8", {Highlight::CQ, Highlight::Call});
    decode (band, "183000 -23  0.6 1990 ~  CQ JA3ABC PM74", "FT8", {Highlight::CQ, Highlight::CallBand});
    decode (band, "183000 -10  0.2 1105 ~  CQ UA9XYZ NO14", "FT8", {Highlight::CQ, Highlight::ITUZone});
    decode (band, "183000 -16  0.2 2240 ~  CQ UA9DEF MO05", "FT8", {Highlight::CQ, Highlight::ITUZoneBand});
    decode (band, "183000  -8  0.3 1560 ~  CQ K1LTW FN31", "FT8", {Highlight::CQ, Highlight::LotW});
    decode (band, "183000 -13  0.1  985 ~  DL1XYZ JA1XYZ RR73", "FT8");
    band.insertText ("------ 2026-12-08 - 18:31:00 UTC - 23cm - DUB ------", "#a2a2a2", "#000000");
    decode (band, "183100 -24  2.6 1500 %  CQ EA8DUB IL18", "DUB");
    decode (band, "183100 -27  2.5 1500 %  EA8DUB DL1XYZ JO62", "DUB");
    decode (band, "183100 -22  2.4 1287 :  CQ K1ABC FN42", "Q65");
    band.highlight_callsign ("K1ABC", QColor {255, 0, 0}, QColor {255, 255, 255}, true);

    rx.insertLineSpacer ("------------------- 20m -----------------");
    decode (rx, "183000 -12  0.3 1200 ~  CQ K1ABC FN42", "FT8");
    rx.displayTransmittedText ("K1ABC EA8DUB IL18", "FT8", 1500, false, 15.0, false);
    decode (rx, "183030  -5  0.1 1200 ~  EA8DUB K1ABC -10", "FT8");
    rx.displayTransmittedText ("K1ABC EA8DUB R-12", "FT8", 1500, false, 15.0, false);
    decode (rx, "183100  -4  0.1 1200 ~  EA8DUB K1ABC RR73", "FT8");
    rx.displayTransmittedText ("K1ABC EA8DUB 73", "FT8", 1500, false, 15.0, false);
    rx.displayQSY ("QSY 14.090");
    decode (rx, "183130 -24  2.6 1500 %  EA8DUB DL1XYZ JO62", "DUB");
    rx.displayTransmittedText ("DL1XYZ EA8DUB -24", "DUB", 1500, false, 60.0, false);
  }

private Q_SLOTS:
  void initTestCase ()
  {
    register_types ();
    QStandardPaths::setTestModeEnabled (true);
    QCoreApplication::setApplicationName ("test_dubx_highlight");
    QVERIFY (directory_.isValid ());
    QDir data_dir {QStandardPaths::writableLocation (QStandardPaths::DataLocation)};
    QVERIFY (QDir {}.mkpath (data_dir.path ()));
    QFile countries {data_dir.filePath ("cty.dat")};
    QVERIFY (countries.open (QIODevice::WriteOnly | QIODevice::Text));
    QByteArray const contents {
      "United States:05:08:NA:37.53:91.67:5.0:K\nK;\n"
      "Canary Islands:33:36:AF:28.32:15.85:0.0:EA8\nEA8;\n"
      "Fed. Rep. of Germany:14:28:EU:51.00:-10.00:-1.0:DL\nDL;\n"
      "Japan:25:45:AS:36.40:-138.38:-9.0:JA\nJA;\n"
      "Asiatic Turkey:20:39:AS:39:-35:-3:TA\nTA;\n"
      "European Turkey:20:39:EU:41:-28:-3:*TA1\nTA1;\n"
      "Asiatic Russia:17:30:AS:55:-80:-6:UA9\nUA9;\n"};
    QCOMPARE (countries.write (contents), qint64 {contents.size ()});
    countries.close ();
    auto font = DubxTheme::monoFont (10);
    Q_UNUSED (font);
  }

  void cleanupTestCase ()
  {
    configuration_.reset ();
    QFile::remove (QDir {QStandardPaths::writableLocation (QStandardPaths::DataLocation)}.filePath ("cty.dat"));
    applyLook (Look::Classic);
  }

  // every colour of every preset, alone and combined with every text colour of the preset
  void textReadsOnEveryHighlight ()
  {
    struct Named {char const * name; DecodeHighlightingModel::ColorPreset const * preset;};
    Named const presets[] = {
      {"default 1", &DecodeHighlightingModel::default_color_preset ()},
      {"default 2", &DecodeHighlightingModel::default2_color_preset ()},
      {"red-green", &DecodeHighlightingModel::red_green_color_vision_preset ()},
      {"blue-yellow", &DecodeHighlightingModel::blue_yellow_color_vision_preset ()},
      {"high contrast", &DecodeHighlightingModel::high_contrast_color_preset ()},
      {"dark shack", &DecodeHighlightingModel::dark_shack_color_preset ()},
      {"solarized", &DecodeHighlightingModel::solarized_color_preset ()},
      {"monochrome", &DecodeHighlightingModel::monochrome_color_preset ()},
    };
    for (auto look : {Look::Dark, Look::Light})
      {
        auto const& theme = DubxTheme::colorsFor (look);
        for (auto const& named : presets)
          {
            double lowest {21.}, lowestChip {21.};
            for (auto const& entry : *named.preset)
              {
                auto const bg = colourOf (entry.background_);
                // its own text colour, none, and the text colour of every other class (LoTW over CQ ...)
                QList<QColor> texts {colourOf (entry.foreground_), QColor {}};
                for (auto const& other : *named.preset) texts << colourOf (other.foreground_);
                for (auto const& fg : texts)
                  for (auto kind : {kindOf (entry.type_), Kind::Plain})
                    {
                      auto const style = DubxHighlight::rowStyle (bg, fg, kind, look);
                      auto const text = style.text.isValid () ? style.text : theme.text;
                      auto const ratio = DubxHighlight::contrast (text, DubxHighlight::ground (style, look));
                      lowest = qMin (lowest, ratio);
                      QVERIFY2 (ratio >= 4.5, qPrintable (QString {"%1 %2 %3: text %4 on %5 is %6:1"}
                                                         .arg (lookName (look), named.name,
                                                               DecodeHighlightingModel::highlight_name (entry.type_),
                                                               text.name (), DubxHighlight::ground (style, look).name ())
                                                         .arg (ratio)));
                      if (style.chip.isValid ())
                        {
                          auto const chip = DubxHighlight::contrast (style.chipText, style.chip);
                          lowestChip = qMin (lowestChip, chip);
                          QVERIFY2 (chip >= 4.5, qPrintable (QString {"%1 %2: chip %3:1"}.arg (lookName (look), named.name).arg (chip)));
                        }
                      // the row never leaves the look: a tint of the pane, not a bar of colour
                      if (style.row.isValid ())
                        QVERIFY (DubxHighlight::contrast (style.row, theme.panel) < 2.2);
                    }
              }
            qInfo ("%s look, preset %-13s: lowest text contrast %.2f:1, lowest chip contrast %.2f:1",
                   lookName (look), named.name, lowest, lowestChip);
            // the colours the program ships with reach 7:1
            if (QByteArray {named.name}.startsWith ("default")) QVERIFY (lowest >= 7.);
          }
      }
  }

  // the callsign highlights the main window asks for with fixed colours
  void callsignChipsRead ()
  {
    QPair<QColor, QColor> const fixed[] = {
      {QColor {225, 75, 0}, QColor {255, 255, 255}}, {QColor {0, 100, 255}, QColor {255, 255, 255}},
      {QColor {170, 0, 127}, QColor {255, 255, 255}}, {QColor {195, 195, 195}, QColor {0, 0, 0}},
      {QColor {100, 100, 100}, QColor {255, 255, 0}}, {QColor {85, 0, 0}, QColor {255, 255, 0}},
      {QColor {115, 43, 245}, QColor {255, 255, 255}}, {QColor {255, 0, 0}, QColor {255, 255, 255}},
      {QColor {0, 0, 200}, QColor {255, 255, 255}}, {QColor {}, QColor {255, 0, 0}},
    };
    for (auto look : {Look::Dark, Look::Light})
      for (auto const& row : {DubxHighlight::rowStyle ({}, {}, Kind::Plain, look),
                              DubxHighlight::rowStyle (QColor {0x66, 0xff, 0x66}, {}, Kind::CQ, look)})
        for (auto const& colours : fixed)
          {
            auto const token = DubxHighlight::tokenStyle (colours.first, colours.second, row, look);
            QVERIFY (token.text.isValid ());
            auto const on = token.chip.isValid () ? token.chip : DubxHighlight::ground (row, look);
            QVERIFY2 (DubxHighlight::contrast (token.text, on) >= 4.5,
                      qPrintable (QString {"%1: %2 on %3"}.arg (lookName (look), token.text.name (), on.name ())));
          }
  }

  void classesStayApart ()
  {
    auto const& preset = DecodeHighlightingModel::default_color_preset ();
    auto const colour = [&preset] (Highlight type) {
      for (auto const& entry : preset) if (entry.type_ == type) return colourOf (entry.background_);
      return QColor {};
    };
    for (auto look : {Look::Dark, Look::Light})
      {
        auto const& theme = DubxTheme::colorsFor (look);
        auto const cq = DubxHighlight::rowStyle (colour (Highlight::CQ), {}, Kind::CQ, look);
        auto const mine = DubxHighlight::rowStyle (colour (Highlight::MyCall), {}, Kind::MyCall, look);
        auto const tx = DubxHighlight::rowStyle (colour (Highlight::Tx), {}, Kind::Tx, look);
        // CQ: a chip behind the token and an edge that stands out of the pane
        QVERIFY (cq.chip.isValid ());
        QVERIFY (DubxHighlight::contrast (cq.chip, theme.panel) >= 3.);
        QVERIFY (DubxHighlight::contrast (cq.edge, theme.panel) >= 3.);
        // my transmissions carry their edge on the other side; a call to me is the strongest tint
        QVERIFY (tx.outgoing && !cq.outgoing && !mine.outgoing);
        auto const hue = [] (QColor const& c) {return c.toHsl ().hslHue ();};
        auto const apart = [&hue] (QColor const& a, QColor const& b) {
          auto const d = std::abs (hue (a) - hue (b));
          return qMin (d, 360 - d);
        };
        QVERIFY (apart (cq.row, mine.row) >= 60);
        QVERIFY (apart (cq.row, tx.row) >= 30);
        QVERIFY (apart (mine.row, tx.row) >= 30);
        // the hue the user chose is the hue of the row
        QVERIFY (apart (cq.edge, colour (Highlight::CQ)) <= 6);
        QVERIFY (apart (mine.edge, colour (Highlight::MyCall)) <= 6);
        // a vivid class against its pale "on band" twin: the same hue, a stronger row
        auto const strong = DubxHighlight::rowStyle (colour (Highlight::DXCC), {}, Kind::Plain, look);
        auto const pale = DubxHighlight::rowStyle (colour (Highlight::DXCCBand), {}, Kind::Plain, look);
        QVERIFY (DubxHighlight::contrast (strong.row, theme.panel) > DubxHighlight::contrast (pale.row, theme.panel));
        QVERIFY (strong.row != pale.row);
      }
  }

  // the modern looks show whole rows: none is cut at the top while the pane follows the live
  // end, whatever the height of the pane, and a step of the scroll bar is one row
  void rowsAreShownWhole ()
  {
    for (auto look : {Look::Dark, Look::Light})
      {
        applyLook (look);
        DubxTheme::setAnimations (false);
        createConfiguration ();
        LogBook logbook {configuration_.get ()};
        for (int height = 140; height <= 430; height += 23)
          {
            DisplayText band;
            DisplayText rx;
            band.set_configuration (configuration_.get (), true);
            rx.set_configuration (configuration_.get ());
            band.setContentFont (DubxTheme::monoFont (10));
            band.resize (640, height);
            band.show ();
            QVERIFY (QTest::qWaitForWindowExposed (&band));
            feed (band, rx, logbook);
            feed (band, rx, logbook);
            QCoreApplication::processEvents ();
            auto * bar = band.verticalScrollBar ();
            QVERIFY (bar->maximum () > 0);
            QCOMPARE (bar->value (), bar->maximum ());
            auto const first_row = [&] {
              return band.cursorRect (band.cursorForPosition (QPoint {6, 3}));
            };
            auto const describe = [&] (QRect const& row) {
              return qPrintable (QString {"%1 height %2: row %3..%4 in a view of %5"}
                                 .arg (lookName (look)).arg (height).arg (row.top ()).arg (row.bottom ())
                                 .arg (band.viewport ()->height ()));
            };
            auto top = first_row ();
            QVERIFY2 (top.top () >= 0 && top.top () <= 1, describe (top));
            QTextCursor last {band.document ()->lastBlock ()};
            auto const bottom = band.cursorRect (last);
            QVERIFY2 (bottom.bottom () <= band.viewport ()->height (), describe (bottom));
            // what is left over is less than a row, and it is under the text
            QVERIFY2 (band.viewport ()->height () - bottom.bottom () < top.height () + 6, describe (bottom));
            // one step up: again whole rows
            bar->triggerAction (QAbstractSlider::SliderSingleStepSub);
            QCoreApplication::processEvents ();
            QVERIFY (bar->value () < bar->maximum ());
            top = first_row ();
            QVERIFY2 (top.top () >= -1 && top.top () <= 1, describe (top));
            // the start of the text: the first row is whole as well
            bar->setValue (bar->minimum ());
            QCoreApplication::processEvents ();
            QTextCursor start {band.document ()->firstBlock ()};
            QVERIFY2 (band.cursorRect (start).top () >= 0, describe (band.cursorRect (start)));
          }
      }
    DubxTheme::setAnimations (true);
    applyLook (Look::Classic);
  }

  // the classic look: pixel for pixel the plain QTextEdit it always was
  void classicLookIsUntouched ()
  {
    applyLook (Look::Classic);
    QFont const font {"DejaVu Sans Mono", 10};
    DisplayText display;
    display.setContentFont (font);
    QTextEdit reference;
    reference.setReadOnly (true);
    reference.setUndoRedoEnabled (false);
    reference.setWordWrapMode (QTextOption::NoWrap);
    struct Row {QString text; QColor bg; QColor fg;};
    QList<Row> const rows {
      {"183000 -12  0.3 1200 ~  CQ K1ABC FN42", QColor {0x66, 0xff, 0x66}, {}},
      {"183000  -5  0.1  900 ~  EA8DUB K1ABC -10", QColor {0xff, 0x66, 0x66}, {}},
      {"183000 -17  0.4 1450 ~  K1ABC DL1XYZ JO62", {}, {}},
      {"183000  -3  0.2 2100 ~  CQ DX JA1XYZ PM95", QColor {0xff, 0x00, 0xff}, QColor {0x99, 0x00, 0x00}},
      {"183015  Tx      1500 ~  K1ABC EA8DUB R-12", QColor {Qt::yellow}, {}},
      {"183000 -11  0.2 1320 ~  CQ K9ZZZ EN52", QColor {0x17, 0x33, 0x23}, {}},
    };
    for (auto const& row : rows)
      {
        display.insertText (row.text, row.bg, row.fg);
        auto cursor = reference.textCursor ();
        cursor.movePosition (QTextCursor::End);
        QTextBlockFormat block_format;
        QTextCharFormat format;
        format.setFont (font);
        if (row.bg.isValid ()) block_format.setBackground (row.bg);
        if (row.fg.isValid ()) format.setForeground (row.fg);
        else if (row.bg.isValid ())
          {
            double const luma = 0.2126*row.bg.redF () + 0.7152*row.bg.greenF () + 0.0722*row.bg.blueF ();
            format.setForeground (luma > 0.5 ? QColor {Qt::black} : QColor {Qt::white});
          }
        if (cursor.position ()) cursor.insertBlock (block_format, format);
        else {cursor.setBlockFormat (block_format); cursor.setBlockCharFormat (format);}
        cursor.insertText (row.text, format);
        cursor.movePosition (QTextCursor::StartOfLine);
        reference.setTextCursor (cursor);
      }
    for (auto * w : {static_cast<QTextEdit *> (&display), &reference})
      {
        w->resize (520, 200);
        w->show ();
        QVERIFY (QTest::qWaitForWindowExposed (w));
      }
    QTest::qWait (50);
    QVERIFY (!arrivalTimer (display) || !arrivalTimer (display)->isActive ());
    QCOMPARE (display.viewport ()->grab ().toImage (), reference.viewport ()->grab ().toImage ());
    QCOMPARE (display.document ()->lastBlock ().previous ().blockFormat ().background ().color (), QColor {Qt::yellow});
  }

  void modernRowsKeepTheTextAndTheColoursAsConfigured ()
  {
    for (auto look : {Look::Dark, Look::Light})
      {
        applyLook (look);
        createConfiguration ();
        LogBook logbook {configuration_.get ()};
        DisplayText display;
        display.set_configuration (configuration_.get ());
        QString const line {"183000 -12  0.3 1200 ~  CQ K1ABC FN42"};
        QVERIFY (display.displayDecodedText (DecodedText {line}, "EA8DUB", "FT8", false, logbook, "20m"));
        display.displayTransmittedText ("K1ABC EA8DUB IL18", "FT8", 1500, false, 15.0, false);
        QVERIFY (display.displayDecodedText (DecodedText {"183030  -5  0.1 1200 ~  EA8DUB K1ABC -10"}, "EA8DUB",
                                             "FT8", false, logbook, "20m"));
        auto const lines = display.toPlainText ().split ('\n');
        QCOMPARE (lines.size (), 3);
        QCOMPARE (lines.at (0), line);                           // the text is what the decoder gave
        QVERIFY (lines.at (1).contains ("  Tx      1500 ~  K1ABC EA8DUB IL18"));

        // no bar of raw colour in the document; the text colour reads on the row drawn for it
        auto const& theme = DubxTheme::colorsFor (look);
        for (auto block = display.document ()->begin (); block.isValid (); block = block.next ())
          {
            QCOMPARE (block.blockFormat ().background ().style (), Qt::NoBrush);
            for (auto it = block.begin (); !it.atEnd (); ++it)
              {
                auto const format = it.fragment ().charFormat ();
                QCOMPARE (format.background ().style (), Qt::NoBrush);
                QVERIFY (format.foreground ().style () != Qt::NoBrush);
              }
          }
        // "CQ" lies on its chip: a colour of its own, the callsign after it does not
        QTextCursor cursor {display.document ()->find ("CQ")};
        QVERIFY (!cursor.isNull ());
        auto const chipText = cursor.charFormat ().foreground ().color ();
        cursor = display.document ()->find ("K1ABC");
        auto const rowText = cursor.charFormat ().foreground ().color ();
        QVERIFY (chipText != rowText);
        QCOMPARE (rowText, theme.text);
        // a call to me: my own call lies on a chip, the caller's does not
        auto const toMe = display.document ()->lastBlock ();
        QCOMPARE (toMe.text (), QString {"183030  -5  0.1 1200 ~  EA8DUB K1ABC -10"});
        QTextCursor mine {toMe};
        mine.setPosition (toMe.position () + toMe.text ().indexOf ("EA8DUB") + 1);
        QVERIFY (mine.charFormat ().foreground ().color () != rowText);
        mine.setPosition (toMe.position () + toMe.text ().indexOf ("K1ABC") + 1);
        QCOMPARE (mine.charFormat ().foreground ().color (), rowText);

        display.resize (560, 160);
        display.show ();
        QVERIFY (QTest::qWaitForWindowExposed (&display));
        QTest::qWait (900);                                       // the arrival is over
        auto const image = display.viewport ()->grab ().toImage ();
        auto const cq = DubxHighlight::rowStyle (QColor {0x66, 0xff, 0x66}, {}, Kind::CQ, look);
        auto const tx = DubxHighlight::rowStyle (QColor {Qt::yellow}, {}, Kind::Tx, look);
        auto const rowHeight = display.cursorRect (QTextCursor {display.document ()->findBlockByNumber (1)}).top ()
          - display.cursorRect (QTextCursor {display.document ()->begin ()}).top ();
        auto const ratio = image.devicePixelRatioF ();
        auto const at = [&] (qreal x, qreal y) {return QColor {image.pixel (int (x * ratio), int (y * ratio))}.name ();};
        auto const top = display.cursorRect (QTextCursor {display.document ()->begin ()}).top ();
        auto const width = display.viewport ()->width ();
        QCOMPARE (at (1, top + rowHeight / 2.), cq.edge.name ());              // CQ: edge on the left
        QCOMPARE (at (width - 2, top + rowHeight / 2.), cq.row.name ());       // ... the tint to the right end
        QCOMPARE (at (width - 2, top + rowHeight * 1.5), tx.edge.name ());     // Tx: edge on the right
        QCOMPARE (at (1, top + rowHeight * 1.5), tx.row.name ());

        // another font: every row keeps its own colours
        display.setContentFont (QFont {"DejaVu Sans Mono", 11});
        QCOMPARE (display.document ()->find ("CQ").charFormat ().foreground ().color (), chipText);
        QCOMPARE (display.document ()->find ("K1ABC").charFormat ().foreground ().color (), rowText);
        QCOMPARE (display.document ()->find ("K1ABC").charFormat ().font ().pointSize (), 11);

        // selection and copy see the same text
        display.selectAll ();
        QCOMPARE (display.textCursor ().selectedText ().replace (QChar::ParagraphSeparator, '\n'), display.toPlainText ());
        display.copy ();
        QCOMPARE (QApplication::clipboard ()->text (), display.toPlainText ());
      }
    applyLook (Look::Classic);
  }

  void arrivalRunsOnlyWhileRowsComeIn ()
  {
    applyLook (Look::Dark);
    DubxTheme::setAnimations (true);
    if (!DubxTheme::animations ()) QSKIP ("animations are switched off here");
    DisplayText display;
    display.resize (520, 300);
    display.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&display));
    auto * timer = arrivalTimer (display);
    QVERIFY (timer);
    QVERIFY (!timer->isActive ());                               // idle: nothing runs

    PaintCounter counter;
    display.viewport ()->installEventFilter (&counter);
    // a burst: 200 rows in one pass of the event loop, more than the pane can show
    for (int i = 0; i < 200; ++i)
      display.insertText (QString {"183000 -12  0.3 %1 ~  CQ K1ABC FN42"}.arg (200 + 10 * i, 4), QColor {0x66, 0xff, 0x66});
    QVERIFY (timer->isActive ());
    QTest::qWait (300);
    QVERIFY (timer->isActive ());                                // CQ rows take 640 ms
    QTRY_VERIFY_WITH_TIMEOUT (!timer->isActive (), 1500);
    // one repaint per frame at most: about 40 frames, never a repaint per row
    QVERIFY2 (counter.paints <= 75, qPrintable (QString::number (counter.paints)));
    QVERIFY (counter.paints >= 5);
    qInfo ("200 rows in one pass: %d repaints over the whole arrival", counter.paints);
    QTest::qWait (120);
    auto const settled = counter.paints;
    QTest::qWait (300);
    QCOMPARE (counter.paints, settled);                          // and none once it is over

    // the block limit: rows dropped at the top while they are still arriving
    display.document ()->setMaximumBlockCount (40);
    for (int i = 0; i < 400; ++i)
      {
        display.insertText (QString {"183015  -5  0.1 %1 ~  EA8DUB K1ABC -10"}.arg (300 + i, 4), QColor {0xff, 0x66, 0x66});
        if (i % 50 == 0) QTest::qWait (20);
      }
    QVERIFY (display.document ()->blockCount () <= 40);
    QTRY_VERIFY_WITH_TIMEOUT (!timer->isActive (), 1500);

    // erase in the middle of an arrival
    display.insertText ("183030 -12  0.3 1200 ~  CQ K1ABC FN42", QColor {0x66, 0xff, 0x66});
    QVERIFY (timer->isActive ());
    display.erase ();
    QVERIFY (!timer->isActive ());
    QVERIFY (display.toPlainText ().isEmpty ());

    // animations off in the settings: no timer at all
    DubxTheme::setAnimations (false);
    display.insertText ("183030 -12  0.3 1200 ~  CQ K1ABC FN42", QColor {0x66, 0xff, 0x66});
    QVERIFY (!timer->isActive ());
    DubxTheme::setAnimations (true);
    // the classic look: never
    applyLook (Look::Classic);
    display.insertText ("183030 -12  0.3 1200 ~  CQ K1ABC FN42", QColor {0x66, 0xff, 0x66});
    QVERIFY (!timer->isActive ());
  }

  void lookChangeFormatsTheRowsAgain ()
  {
    applyLook (Look::Dark);
    DisplayText display;
    QColor const green {0x66, 0xff, 0x66};
    display.insertText ("183000 -12  0.3 1200 ~  CQ K1ABC FN42", green);
    display.insertText ("183000 -17  0.4 1450 ~  K1ABC DL1XYZ JO62");
    display.highlight_callsign ("DL1XYZ", QColor {255, 0, 0}, QColor {255, 255, 255}, false);
    auto const textOf = [&display] (QString const& word) {
      return display.document ()->find (word).charFormat ().foreground ().color ();
    };
    auto const darkText = textOf ("K1ABC");
    QCOMPARE (darkText, DubxTheme::colorsFor (Look::Dark).text);

    applyLook (Look::Light);
    QCoreApplication::processEvents ();
    QCOMPARE (textOf ("K1ABC"), DubxTheme::colorsFor (Look::Light).text);
    QCOMPARE (display.document ()->begin ().blockFormat ().background ().style (), Qt::NoBrush);
    QCOMPARE (textOf ("DL1XYZ"), QColor {Qt::white});            // on its deep red chip

    applyLook (Look::Classic);
    QCoreApplication::processEvents ();
    QCOMPARE (display.document ()->begin ().blockFormat ().background ().color (), green);
    QCOMPARE (textOf ("K1ABC"), QColor {Qt::black});
    auto const token = display.document ()->find ("DL1XYZ").charFormat ();
    QCOMPARE (token.background ().color (), QColor (255, 0, 0));
    QCOMPARE (token.foreground ().color (), QColor (255, 255, 255));
    QCOMPARE (display.toPlainText (), QString {"183000 -12  0.3 1200 ~  CQ K1ABC FN42\n183000 -17  0.4 1450 ~  K1ABC DL1XYZ JO62"});

    applyLook (Look::Dark);
    QCoreApplication::processEvents ();
    QCOMPARE (textOf ("K1ABC"), darkText);
    QCOMPARE (display.document ()->begin ().blockFormat ().background ().style (), Qt::NoBrush);
    applyLook (Look::Classic);
  }

  // The spin boxes of the main window under the DUBX sheet, at the width DubxShell gives them:
  // the whole value text shows ("Rx  1500  Hz" was cut to "... H").  Run it with
  // QT_SCALE_FACTOR=1.25 and 1.5 as well; with DUBX_HL_SHOTS it also saves what it sees.
  void spinBoxShowsItsWholeText ()
  {
    auto const target = qEnvironmentVariable ("DUBX_HL_SHOTS");
    auto const scale = qEnvironmentVariable ("QT_SCALE_FACTOR", "1");
    struct Box {char const * prefix; char const * suffix; int minimum; int maximum; int value;};
    Box const boxes[] = {
      {"Rx  ", "  Hz", 200, 5000, 1500}, {"Tx  ", "  Hz", 200, 5000, 1500}, {" Report ", "", -50, 49, -15},
      {"T/R  ", "  s", 5, 1800, 1800}, {"", " Hz", 200, 5000, 1500}, {"F Tol  ", "", 1, 1000, 1000},
    };
    for (auto look : {Look::Dark, Look::Light})
      {
        applyLook (look);
        QWidget row;
        auto * layout = new QHBoxLayout {&row};
        QList<QSpinBox *> all;
        for (auto const& box : boxes)
          {
            auto * sb = new QSpinBox;
            sb->setPrefix (box.prefix);
            sb->setSuffix (box.suffix);
            sb->setRange (box.minimum, box.maximum);
            sb->setValue (box.value);
            sb->ensurePolished ();
            auto const fm = sb->fontMetrics ();
            int text = 0;
            for (int v : {sb->minimum (), sb->maximum ()})
              text = qMax (text, fm.horizontalAdvance (sb->prefix () + QString::number (v) + sb->suffix ()));
            sb->setFixedWidth (text + 7 + 7 + 20 + 8);          // DubxShell: widenSpinBox
            layout->addWidget (sb);
            all << sb;
          }
        row.show ();
        QVERIFY (QTest::qWaitForWindowExposed (&row));
        QTest::qWait (50);
        for (auto * sb : all)
          {
            auto * edit = sb->findChild<QLineEdit *> ();
            QVERIFY (edit);
            auto const shown = sb->fontMetrics ().horizontalAdvance (edit->text ());
            auto const room = edit->contentsRect ().width () - 2 * 2;   // QLineEdit keeps 2 px on each side
            QVERIFY2 (room >= shown + 1, qPrintable (QString {"%1 look, scale %2: '%3' needs %4 px, the field has %5"}
                                                     .arg (lookName (look), scale, edit->text ()).arg (shown).arg (room)));
            if (sb == all.first ())
              qInfo ("%s look, scale %s: '%s' needs %d px, the field has %d", lookName (look), qPrintable (scale),
                     qPrintable (edit->text ()), shown, room);
          }
        if (!target.isEmpty ())
          {
            QDir {}.mkpath (target);
            row.grab ().save (QString {"%1/spinboxes-%2-x%3.png"}.arg (target, lookName (look), scale));
          }
      }
    applyLook (Look::Classic);
  }

  // pictures: DUBX_HL_SHOTS=<directory> ./test_dubx_highlight shots
  void shots ()
  {
    auto const target = qEnvironmentVariable ("DUBX_HL_SHOTS");
    if (target.isEmpty ()) QSKIP ("set DUBX_HL_SHOTS to a directory to get the pictures");
    QDir {}.mkpath (target);
    auto const scale = qEnvironmentVariable ("QT_SCALE_FACTOR", "1");
    for (auto look : {Look::Dark, Look::Light, Look::Classic})
      {
        applyLook (look);
        DubxTheme::setAnimations (true);
        createConfiguration ();
        LogBook logbook {configuration_.get ()};
        QWidget window;
        window.setWindowTitle ("DUBX");
        auto * columns = new QHBoxLayout {&window};
        DisplayText * panes[2];
        char const * const titles[] = {"Band Activity", "Rx Frequency"};
        for (int i = 0; i < 2; ++i)
          {
            auto * card = new QWidget;
            card->setProperty ("dubxCard", true);
            auto * column = new QVBoxLayout {card};
            column->setContentsMargins (1, 1, 1, 8);
            column->setSpacing (0);
            auto * title = new QLabel {titles[i]};
            title->setObjectName (i ? "rh_decodes_title_label" : "lh_decodes_title_label");
            column->addWidget (title);
            panes[i] = new DisplayText;
            panes[i]->set_configuration (configuration_.get (), i == 0);
            panes[i]->setContentFont (DubxTheme::monoFont (10));
            column->addWidget (panes[i]);
            columns->addWidget (card, i ? 4 : 5);
          }
        window.resize (1180, 520);
        window.show ();
        QVERIFY (QTest::qWaitForWindowExposed (&window));
        feed (*panes[0], *panes[1], logbook);
        if (DubxTheme::modern ())
          {
            QTest::qWait (110);          // rows on their way in
            window.grab ().save (QString {"%1/panes-%2-arrival-x%3.png"}.arg (target, lookName (look), scale));
          }
        QTest::qWait (1000);
        window.grab ().save (QString {"%1/panes-%2-x%3.png"}.arg (target, lookName (look), scale));
        // a selection across highlighted rows
        auto cursor = panes[0]->textCursor ();
        cursor.setPosition (panes[0]->document ()->findBlockByNumber (3).position () + 10);
        cursor.setPosition (panes[0]->document ()->findBlockByNumber (7).position () + 30, QTextCursor::KeepAnchor);
        panes[0]->setTextCursor (cursor);
        QTest::qWait (50);
        window.grab ().save (QString {"%1/panes-%2-selection-x%3.png"}.arg (target, lookName (look), scale));

        // Settings > Colors: the rules as the panes draw them
        DecodeHighlightingModel model;
        auto items = DecodeHighlightingModel::default_items ();
        model.items (items);
        DecodeHighlightingListView rules;
        rules.setModel (&model);
        rules.setItemDelegate (new DubxHighlight::RuleDelegate {&rules});
        rules.resize (420, static_cast<QWidget&> (rules).sizeHint ().height () + 8);
        rules.setCurrentIndex (model.index (3, 0));
        rules.show ();
        QVERIFY (QTest::qWaitForWindowExposed (&rules));
        QTest::qWait (50);
        rules.grab ().save (QString {"%1/rules-%2-x%3.png"}.arg (target, lookName (look), scale));
      }
    applyLook (Look::Classic);
  }
};

QTEST_MAIN (DubxHighlightTest)

#include "test_dubx_highlight.moc"
