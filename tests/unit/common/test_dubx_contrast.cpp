// SPDX-License-Identifier: GPL-3.0-or-later
// Legibility of the DUBX looks, computed from the theme's own colours: body and accent
// texts, disabled controls, tinted buttons, every text of the period bar at every fill
// position; and the arrows of spin and combo boxes, which must be chevrons, not bars.
// DUBX_TEST_SHOTS=<dir> saves what was drawn.
#include <cmath>

#include <QApplication>
#include <QStyleOptionButton>
#include <QRadioButton>
#include <QHash>
#include <QGridLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTest>
#include <QTimer>
#include <QDateTime>

#include "widgets/DubxPeriodBar.hpp"
#include "widgets/DubxTheme.hpp"
#include "widgets/TxDriveSlider.hpp"
#include "widgets/signalmeter.h"

namespace
{
  using DubxTheme::contrast;

  void useLook (DubxTheme::Look look)
  {
    DubxTheme::install (*qApp, look, qApp->font ());
    qApp->setStyleSheet (DubxTheme::modern () ? DubxTheme::modernStyleSheet (qApp->font ()) : QString {});
  }

  QString lookName (DubxTheme::Look look) {return DubxTheme::lookToString (look);}

  void save (QWidget& w, QString const& name)
  {
    auto const dir = qEnvironmentVariable ("DUBX_TEST_SHOTS");
    if (dir.isEmpty ()) return;
    QDir {}.mkpath (dir);
    w.grab ().save (dir + '/' + name + ".png");
  }

  // The strongest contrast of any pixel of a region against the region's commonest colour
  // (its ground): how well the ink in it can be seen.
  // With `against' the ground is that colour (an outline is judged against what lies outside).
  qreal strongestInk (QImage const& image, QRect region, QColor const * against = nullptr)
  {
    region &= image.rect ();
    QHash<QRgb, int> counts;
    for (int y = region.top (); y <= region.bottom (); ++y)
      for (int x = region.left (); x <= region.right (); ++x) ++counts[image.pixel (x, y)];
    QRgb ground = 0;
    int most = 0;
    for (auto it = counts.cbegin (); it != counts.cend (); ++it)
      if (it.value () > most) {most = it.value (); ground = it.key ();}
    if (against) ground = against->rgb ();
    qreal best = 1.;
    for (auto it = counts.cbegin (); it != counts.cend (); ++it) best = qMax (best, contrast (QColor {it.key ()}, QColor {ground}));
    return best;
  }

  // The rows of a region that hold ink (pixels unlike the ground at the region's corner),
  // as the width of the ink in each such row, top to bottom.
  QList<int> inkWidths (QImage const& image, QRect const& region)
  {
    QList<int> widths;
    auto const ground = QColor {image.pixel (region.topLeft ())};
    for (int y = region.top (); y <= region.bottom (); ++y)
      {
        int first = -1;
        int last = -1;
        for (int x = region.left (); x <= region.right (); ++x)
          {
            if (contrast (QColor {image.pixel (x, y)}, ground) < 1.6) continue;
            if (first < 0) first = x;
            last = x;
          }
        if (first >= 0) widths << last - first + 1;
      }
    return widths;
  }
}

class DubxContrastTest : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void cleanup ()
  {
    useLook (DubxTheme::Look::Dark);
  }

  void looks_data ()
  {
    QTest::addColumn<int> ("look");
    QTest::newRow ("dark") << int (DubxTheme::Look::Dark);
    QTest::newRow ("light") << int (DubxTheme::Look::Light);
  }

  void themeTextsRead_data () {looks_data ();}
  void themeTextsRead ()
  {
    QFETCH (int, look);
    auto const& c = DubxTheme::colorsFor (static_cast<DubxTheme::Look> (look));
    for (auto const& ground : {c.bg, c.panel, c.raised})
      {
        QVERIFY2 (contrast (c.text, ground) >= 7., "text");
        QVERIFY2 (contrast (c.muted, ground) >= 4.5, "muted");
        // the accents as text: the dial frequency, marks, links
        QVERIFY2 (contrast (c.rxText, ground) >= 4.5, qPrintable (QString {"rxText %1"}.arg (contrast (c.rxText, ground))));
        QVERIFY2 (contrast (c.txText, ground) >= 4.5, qPrintable (QString {"txText %1"}.arg (contrast (c.txText, ground))));
        QVERIFY2 (contrast (c.okText, ground) >= 4.5, qPrintable (QString {"okText %1"}.arg (contrast (c.okText, ground))));
        QVERIFY2 (contrast (c.warnText, ground) >= 4.5, qPrintable (QString {"warnText %1"}.arg (contrast (c.warnText, ground))));
      }
    // a disabled control lies on the panel or the window ground: legible, and plainly off
    for (auto const& ground : {c.bg, c.panel})
      {
        auto const ratio = contrast (c.disabled, ground);
        QVERIFY2 (ratio >= 4.2 && ratio <= 5.0, qPrintable (QString {"disabled %1"}.arg (ratio)));
        QVERIFY (ratio < contrast (c.muted, ground) - 0.5);
      }
  }

  void tintedButtonsRead_data () {looks_data ();}
  void tintedButtonsRead ()
  {
    QFETCH (int, look);
    useLook (static_cast<DubxTheme::Look> (look));
    auto const& c = DubxTheme::colors ();
    QList<QColor> accents {c.rx, c.tx, c.ok, c.warn, c.info};
    // what MainWindow's legacy sheets ask for: Monitor green, Tx red, Tune, Halt ...
    for (auto const& legacy : {"#00ff00", "#ff0000", "#ffff00", "#00ffff", "#0000ff", "#ff00ff", "#ff8000", "#80ff00", "#ff3c3c", "#86ff86"})
      accents << DubxTheme::tintFor (QColor {legacy});
    for (auto const& accent : accents)
      for (bool strong : {false, true})
        {
          auto const ratio = contrast (DubxTheme::tintText (accent), DubxTheme::tintBackground (accent, strong));
          QVERIFY2 (ratio >= 4.5, qPrintable (QString {"%1 on its %2 tint: %3"}.arg (accent.name (), strong ? "strong" : "weak").arg (ratio)));
        }
  }

  void legibleKeepsItsPromise ()
  {
    // any colour on any pair of grounds that white or black can serve at all
    for (int i = 0; i < 400; ++i)
      {
        QColor const fg {(i * 37) % 256, (i * 91) % 256, (i * 53) % 256};
        QColor const ground {(i * 17) % 256, (i * 29) % 256, (i * 71) % 256};
        QColor const ground2 {qMin (255, ground.red () + 30), qMin (255, ground.green () + 30), qMin (255, ground.blue () + 30)};
        auto const best = qMax (qMin (contrast (QColor {Qt::white}, ground), contrast (QColor {Qt::white}, ground2)),
                                qMin (contrast (QColor {Qt::black}, ground), contrast (QColor {Qt::black}, ground2)));
        auto const got = DubxTheme::legible (fg, ground, ground2, 4.5);
        auto const ratio = qMin (contrast (got, ground), contrast (got, ground2));
        QVERIFY2 (ratio >= qMin (4.5, best) - 0.02, qPrintable (QString {"%1 on %2: %3"}.arg (fg.name (), ground.name ()).arg (ratio)));
      }
  }

  void scaledFontKnowsPixelSizes ()
  {
    QFont points;
    points.setPointSizeF (10.);
    QCOMPARE (DubxTheme::scaledFont (points, 0.8, 6.).pointSizeF (), 8.);
    QCOMPARE (DubxTheme::scaledFont (points, 0.1, 6.).pointSizeF (), 6.);
    QFont pixels;
    pixels.setPixelSize (20);
    QCOMPARE (pixels.pointSizeF (), -1.);
    auto const scaled = DubxTheme::scaledFont (pixels, 0.8, 6.);
    QCOMPARE (scaled.pixelSize (), 16);
    QVERIFY (DubxTheme::scaledFont (pixels, 0.1, 6.).pixelSize () >= 8);
  }

  void periodBarTextsRead_data ()
  {
    QTest::addColumn<int> ("look");
    QTest::addColumn<bool> ("tx");
    QTest::addColumn<double> ("period");
    for (int look : {int (DubxTheme::Look::Dark), int (DubxTheme::Look::Light), int (DubxTheme::Look::Classic)})
      for (bool tx : {false, true})
        for (double period : {7.5, 15., 60.})
          QTest::addRow ("%s-%s-%g", qPrintable (lookName (static_cast<DubxTheme::Look> (look))), tx ? "tx" : "rx", period)
            << look << tx << period;
  }

  void periodBarTextsRead ()
  {
    QFETCH (int, look);
    QFETCH (bool, tx);
    QFETCH (double, period);
    useLook (static_cast<DubxTheme::Look> (look));
    for (bool txFirst : {false, true})
      {
        DubxPeriodBar bar;
        bar.setPeriod (period, txFirst);
        bar.setDubInfo (QStringLiteral ("60A"), -87.);
        bar.setEme (true);
        bar.setTransmitting (tx);
        bar.setMaximum (int (period));
        bar.resize (620, bar.sizeHint ().height ());
        // idle, then every whole second of the period: the sweep under each of the texts
        (void) bar.grab ();
        QVERIFY2 (bar.minTextContrast () >= 4.5, qPrintable (QString {"idle: %1"}.arg (bar.minTextContrast ())));
        for (int v = 0; v <= int (period); ++v)
          {
            bar.setValue (v);
            (void) bar.grab ();
            QVERIFY2 (bar.minTextContrast () >= 4.5,
                      qPrintable (QString {"at %1 s: %2"}.arg (v).arg (bar.minTextContrast ())));
            if (txFirst && (v == int (period) / 3 || v == int (period) - 1))
              save (bar, QString {"bar-%1-%2"}.arg (QTest::currentDataTag ()).arg (v));
          }
      }
  }

  void periodBarStopsOffScreen ()
  {
    useLook (DubxTheme::Look::Dark);
    DubxTheme::setAnimations (true);
    if (!DubxTheme::animations ()) QSKIP ("animations are switched off here");
    QWidget window;
    auto * bar = new DubxPeriodBar {&window};
    bar->setGeometry (0, 0, 400, 24);
    window.resize (400, 24);
    window.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&window));
    bar->setMaximum (60);
    auto * frame = bar->findChild<QTimer *> ();
    QVERIFY (frame);
    auto const second = [] {return int (std::fmod ((QDateTime::currentMSecsSinceEpoch () % 86400000) / 1000., 60.));};
    bar->setValue (second ());
    QVERIFY (frame->isActive ());
    QVERIFY2 (frame->interval () >= 33, "30 frames a second at most");
    // hidden: no frames, and a new value does not start them
    window.hide ();
    QVERIFY (!frame->isActive ());
    bar->setValue (second ());
    QVERIFY (!frame->isActive ());
    // back on screen: frames again, and the time shown is the clock's
    window.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&window));
    bar->setValue (second ());
    QVERIFY (frame->isActive ());
    QVERIFY (std::abs (bar->phase () - std::fmod ((QDateTime::currentMSecsSinceEpoch () % 86400000) / 1000., 60.)) < 1.05);
    // minimized: the same
    window.showMinimized ();
    QTest::qWait (120);
    bar->setValue (second ());
    QTRY_VERIFY_WITH_TIMEOUT (!frame->isActive (), 500);
    // animations switched off: no frames at all
    window.showNormal ();
    QVERIFY (QTest::qWaitForWindowExposed (&window));
    DubxTheme::setAnimations (false);
    bar->setValue (second ());
    QVERIFY (!frame->isActive ());
    DubxTheme::setAnimations (true);
  }

  void arrowsAreChevrons_data () {looks_data ();}
  void arrowsAreChevrons ()
  {
    QFETCH (int, look);
    useLook (static_cast<DubxTheme::Look> (look));
    QWidget panel;
    auto * row = new QHBoxLayout {&panel};
    auto * spin = new QSpinBox;
    spin->setRange (0, 5000);
    spin->setValue (1500);
    spin->setSuffix (" Hz");
    auto * real = new QDoubleSpinBox;
    real->setValue (2.5);
    auto * combo = new QComboBox;
    combo->addItems ({"DUB", "Q65", "FT8"});
    auto * off = new QSpinBox;
    off->setValue (30);
    off->setEnabled (false);
    auto * offCombo = new QComboBox;
    offCombo->addItem ("20m");
    offCombo->setEnabled (false);
    auto * offEdit = new QLineEdit {"DX call"};
    offEdit->setEnabled (false);
    auto * offButton = new QPushButton {"Erase"};
    offButton->setEnabled (false);
    auto * offLabel = new QLabel {"Report"};
    offLabel->setEnabled (false);
    for (QWidget * w : std::initializer_list<QWidget *> {spin, real, combo, off, offCombo, offEdit, offButton, offLabel}) row->addWidget (w);
    panel.resize (panel.sizeHint ());
    panel.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&panel));
    auto const dpr = panel.devicePixelRatioF ();
    auto const image = panel.grab ().toImage ();
    save (panel, QString {"controls-%1"}.arg (lookName (static_cast<DubxTheme::Look> (look))));

    auto const region = [&] (QWidget * w, QRect const& r) {
      QRect const mapped {w->mapTo (&panel, r.topLeft ()), r.size ()};
      return QRect {QPoint {int (mapped.left () * dpr), int (mapped.top () * dpr)},
                    QSize {int (mapped.width () * dpr), int (mapped.height () * dpr)}};
    };
    // the upper half of the spin box's button column: narrow at the top, wide at the bottom
    for (QWidget * w : std::initializer_list<QWidget *> {spin, real, off})
      {
        QRect const column {w->width () - 19, 2, 17, w->height () - 4};
        auto const up = inkWidths (image, region (w, QRect {column.left (), column.top (), column.width (), column.height () / 2}));
        auto const down = inkWidths (image, region (w, QRect {column.left (), column.top () + column.height () / 2, column.width (), column.height () / 2}));
        QVERIFY2 (up.size () >= 3 && down.size () >= 3, "an arrow in each half");
        QVERIFY2 (up.first () < up.last (), "the up arrow points up");
        QVERIFY2 (down.first () > down.last (), "the down arrow points down");
        QVERIFY2 (up.size () <= w->height () * dpr / 3, "an arrow, not a bar");
      }
    for (QWidget * w : std::initializer_list<QWidget *> {combo, offCombo})
      {
        auto const rows = inkWidths (image, region (w, QRect {w->width () - 22, 3, 19, w->height () - 6}));
        QVERIFY2 (rows.size () >= 3, "an arrow");
        QVERIFY2 (rows.first () > rows.last (), "the combo box's arrow points down");
      }
  }

  // A disabled control reads as present but off: its text about 4:1, its outline in sight,
  // a set box showing its mark; the live control beside it is far stronger.
  void disabledControlsStayInSight_data () {looks_data ();}
  void disabledControlsStayInSight ()
  {
    QFETCH (int, look);
    useLook (static_cast<DubxTheme::Look> (look));
    QWidget panel;
    auto * grid = new QGridLayout {&panel};
    grid->setContentsMargins (16, 16, 16, 16);
    grid->setHorizontalSpacing (24);
    grid->setVerticalSpacing (12);
    struct Pair {QWidget * live; QWidget * off;};
    auto const both = [&] (int row, QWidget * live, QWidget * off) {
      off->setEnabled (false);
      grid->addWidget (live, row, 0);
      grid->addWidget (off, row, 1);
      return Pair {live, off};
    };
    auto const check = [] (bool on) {auto * b = new QCheckBox {"Tx6"}; b->setChecked (on); return b;};
    auto const radio = [] (bool on) {auto * b = new QRadioButton {"Fox"}; b->setAutoExclusive (false); b->setChecked (on); return b;};
    auto const boxOff = both (0, check (false), check (false));
    auto const boxOn = both (1, check (true), check (true));
    auto const radioOn = both (2, radio (true), radio (true));
    auto const button = both (3, new QPushButton {"Apply"}, new QPushButton {"Apply"});
    auto const edit = both (4, new QLineEdit {"EA8DUB"}, new QLineEdit {"EA8DUB"});
    auto const label = both (5, new QLabel {"Reference spectrum"}, new QLabel {"Reference spectrum"});
    auto * spin = new QSpinBox;
    auto * spinOff = new QSpinBox;
    spin->setValue (30);
    spinOff->setValue (30);
    auto const box = both (6, spin, spinOff);
    panel.resize (panel.sizeHint ());
    panel.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&panel));
    QTest::qWait (250);         // hover and press levels at rest
    auto const dpr = panel.devicePixelRatioF ();
    auto const image = panel.grab ().toImage ();
    save (panel, QString {"disabled-%1"}.arg (lookName (static_cast<DubxTheme::Look> (look))));
    auto const region = [&] (QWidget * w, QRect const& r) {
      QRect const mapped {w->mapTo (&panel, r.topLeft ()), r.size ()};
      return QRect {QPoint {int (mapped.left () * dpr), int (mapped.top () * dpr)},
                    QSize {int (mapped.width () * dpr), int (mapped.height () * dpr)}};
    };
    auto const indicator = [&] (QWidget * w, bool isRadio) {
      QStyleOptionButton option;
      option.initFrom (w);
      return w->style ()->subElementRect (isRadio ? QStyle::SE_RadioButtonIndicator : QStyle::SE_CheckBoxIndicator, &option, w);
    };
    auto const text = [&] (QWidget * w, bool isRadio) {
      auto const i = indicator (w, isRadio);
      return QRect {i.right () + 3, 0, w->width () - i.right () - 3, w->height ()};
    };
    auto const say = [] (char const * what, qreal value) {return QString {"%1: %2"}.arg (what).arg (value).toLocal8Bit ();};

    // texts
    auto const offText = strongestInk (image, region (boxOff.off, text (boxOff.off, false)));
    auto const liveText = strongestInk (image, region (boxOff.live, text (boxOff.live, false)));
    QVERIFY2 (offText >= 3.9 && offText <= 5.2, say ("disabled check box text", offText).constData ());
    QVERIFY2 (liveText >= 2.4 * offText, say ("live check box text", liveText).constData ());
    auto const offLabel = strongestInk (image, region (label.off, label.off->rect ()));
    QVERIFY2 (offLabel >= 3.9 && offLabel <= 5.2, say ("disabled label", offLabel).constData ());
    auto const offButton = strongestInk (image, region (button.off, button.off->rect ().adjusted (6, 4, -6, -4)));
    QVERIFY2 (offButton >= 3.6, say ("disabled button text on its face", offButton).constData ());
    auto const offEdit = strongestInk (image, region (edit.off, edit.off->rect ().adjusted (4, 4, -4, -4)));
    QVERIFY2 (offEdit >= 3.7, say ("disabled field text on its ground", offEdit).constData ());
    auto const offSpin = strongestInk (image, region (box.off, box.off->rect ().adjusted (4, 4, -24, -4)));
    QVERIFY2 (offSpin >= 3.7, say ("disabled spin box text", offSpin).constData ());

    // outlines: the box of a check box, the frame of a field and of a button
    QColor const outside {image.pixel (1, 1)};
    auto const offBox = strongestInk (image, region (boxOff.off, indicator (boxOff.off, false)), &outside);
    auto const liveBox = strongestInk (image, region (boxOff.live, indicator (boxOff.live, false)), &outside);
    QVERIFY2 (offBox >= 2.1, say ("disabled check box outline", offBox).constData ());
    QVERIFY2 (liveBox >= 2.6, say ("live check box outline", liveBox).constData ());
    QVERIFY2 (liveBox >= offBox + 0.3, say ("a box that can be set is the stronger one", liveBox - offBox).constData ());
    auto const frameOf = [&] (QWidget * w) {
      // the left edge of the control against the ground outside it, at mid height
      return strongestInk (image, region (w, QRect {-3, w->height () / 2 - 2, 5, 4}));
    };
    QVERIFY2 (frameOf (edit.off) >= 1.3, say ("disabled field frame", frameOf (edit.off)).constData ());
    QVERIFY2 (frameOf (button.off) >= 1.3, say ("disabled button frame", frameOf (button.off)).constData ());

    // a set box that is disabled still shows that it is set
    auto const inner = [&] (QWidget * w, bool isRadio) {
      auto const i = indicator (w, isRadio);
      return i.adjusted (i.width () / 5, i.height () / 5, -i.width () / 5, -i.height () / 5);
    };
    auto const offTick = strongestInk (image, region (boxOn.off, inner (boxOn.off, false)));
    QVERIFY2 (offTick >= 3., say ("tick of a disabled set box on its fill", offTick).constData ());
    auto const offDot = strongestInk (image, region (radioOn.off, inner (radioOn.off, true)));
    QVERIFY2 (offDot >= 3., say ("dot of a disabled set radio button", offDot).constData ());
  }

  void scalesDraw_data () {looks_data ();}
  void scalesDraw ()
  {
    QFETCH (int, look);
    useLook (static_cast<DubxTheme::Look> (look));
    QWidget panel;
    auto * row = new QHBoxLayout {&panel};
    for (float level : {8.f, 52.f, 81.f})
      {
        auto * meter = new SignalMeter;
        meter->setValue (level, level + 3.f);
        row->addWidget (meter);
      }
    for (bool enabled : {true, false})
      {
        auto * slider = new TxDriveSlider;
        slider->setOrientation (Qt::Vertical);
        slider->setMaximum (450);
        slider->setInvertedAppearance (true);
        slider->setValue (enabled ? 130 : 300);
        slider->setEnabled (enabled);
        row->addWidget (slider);
      }
    panel.resize (qMax (320, panel.sizeHint ().width ()), 260);
    panel.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&panel));
    QTest::qWait (250);       // the meters' attack
    save (panel, QString {"scales-%1"}.arg (lookName (static_cast<DubxTheme::Look> (look))));
    QVERIFY (!panel.grab ().toImage ().isNull ());
  }

  // The level meter asks for the same width whatever level it reads.  Its reading is the widest
  // part of the slim levels rail: a meter that grew from "9 dB" to "10 dB" changed the width of
  // the rail and of the waterfall beside it, which was then drawn anew - with every such step
  // of the level.
  void theLevelMeterKeepsItsWidth_data () {looks_data ();}
  void theLevelMeterKeepsItsWidth ()
  {
    QFETCH (int, look);
    useLook (static_cast<DubxTheme::Look> (look));
    for (bool slim : {false, true})
      {
        QWidget rail;
        auto * layout = new QHBoxLayout {&rail};
        layout->setContentsMargins (4, 4, 4, 4);
        auto * meter = new SignalMeter;
        layout->addWidget (meter);
        if (slim)
          // the slim rail hides the meter's dB scale: the plain widget beside the bar
          for (auto * part : meter->findChildren<QWidget *> (QString {}, Qt::FindDirectChildrenOnly))
            if (!qobject_cast<QLabel *> (part) && QByteArray {part->metaObject ()->className ()} == "QWidget") part->hide ();
        rail.show ();
        QVERIFY (QTest::qWaitForWindowExposed (&rail));
        meter->setValue (88.f, 88.f);
        QCoreApplication::processEvents ();
        int const width = rail.sizeHint ().width ();
        int const least = rail.minimumSizeHint ().width ();
        auto * reading = meter->findChild<QLabel *> ();
        QVERIFY (reading);
        for (float level = 0.f; level < 90.7f; level += .7f)
          {
            meter->setValue (level, level);
            QCoreApplication::processEvents ();
            auto const what = QString {"%1 rail, level %2 (\"%3\"): asks for %4 px, at least %5; with 88 dB %6 and %7"}
              .arg (slim ? "slim" : "full").arg (level).arg (reading->text ()).arg (rail.sizeHint ().width ())
              .arg (rail.minimumSizeHint ().width ()).arg (width).arg (least);
            QVERIFY2 (rail.sizeHint ().width () == width && rail.minimumSizeHint ().width () == least, qPrintable (what));
            // ... and the reading has the room for what it shows
            QVERIFY2 (reading->width () >= reading->fontMetrics ().horizontalAdvance (reading->text ()), qPrintable (what));
          }
        // (the widest reading is not cut either)
        meter->setValue (88.f, 88.f);
        QCoreApplication::processEvents ();
        rail.resize (rail.minimumSizeHint ());
        QCoreApplication::processEvents ();
        QVERIFY (reading->width () >= reading->fontMetrics ().horizontalAdvance (reading->text ()));
      }
  }
};

QTEST_MAIN (DubxContrastTest)
#include "test_dubx_contrast.moc"
