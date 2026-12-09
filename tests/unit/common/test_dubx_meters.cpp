// SPDX-License-Identifier: GPL-3.0-or-later
// The animated receive meter and the DUBX period bar: ballistics, idle timers, the
// transmit state read from the legacy sheets, and drawing at every look and width.
#include <cmath>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QTest>
#include <QTimer>

#include "widgets/DubxPeriodBar.hpp"
#include "widgets/DubxTheme.hpp"
#include "widgets/meterwidget.h"

namespace
{
  QTimer * frameTimer (QObject * o)
  {
    for (auto * t : o->findChildren<QTimer *> ()) return t;
    return nullptr;
  }

  // the bar's pixels differ from its plain track somewhere: something was drawn
  bool drawsSomething (QWidget& w)
  {
    auto const image = w.grab ().toImage ();
    auto const first = image.pixel (image.width () / 2, image.height () / 2);
    for (int x = 0; x < image.width (); x += 2)
      if (image.pixel (x, image.height () / 2) != first) return true;
    return false;
  }
}

class DubxMetersTest : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void initTestCase ()
  {
    DubxTheme::install (*qApp, DubxTheme::Look::Dark, qApp->font ());
    DubxTheme::setAnimations (true);
  }

  void meterAttackReleaseAndPeakHold ()
  {
    if (!DubxTheme::animations ()) QSKIP ("animations are switched off here");
    MeterWidget meter;
    meter.resize (12, 300);
    meter.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&meter));
    auto * frame = frameTimer (&meter);
    QVERIFY (frame);
    QVERIFY (!frame->isActive ());          // nothing moves: no timer

    meter.setValue (60);
    QVERIFY (frame->isActive ());
    meter.setValue (10);                     // the level drops at once, the bar falls back slowly
    QVERIFY (frame->isActive ());
    // the peak mark holds, then falls; everything settles and the timer stops
    QTRY_VERIFY_WITH_TIMEOUT (!frame->isActive (), 8000);
    QCOMPARE (meter.value (), 10);
  }

  void meterFramesFollowVisibility ()
  {
    if (!DubxTheme::animations ()) QSKIP ("animations are switched off here");
    MeterWidget meter;
    meter.resize (12, 300);
    auto * frame = frameTimer (&meter);
    // not shown yet: a reading starts no frames
    meter.setValue (60);
    QVERIFY (!frame->isActive ());
    // shown while the bar still has to move: the frames start with the show event
    meter.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&meter));
    QVERIFY (frame->isActive ());
    // hidden: they stop, and a new reading does not start them
    meter.hide ();
    QVERIFY (!frame->isActive ());
    meter.setValue (20);
    QVERIFY (!frame->isActive ());
    // shown again: they pick up and run until the bar and the peak mark have settled
    meter.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&meter));
    QVERIFY (frame->isActive ());
    QTRY_VERIFY_WITH_TIMEOUT (!frame->isActive (), 8000);
    QCOMPARE (meter.value (), 20);
  }

  void meterWithoutAnimations ()
  {
    DubxTheme::setAnimations (false);
    MeterWidget meter;
    meter.resize (12, 300);
    meter.show ();
    meter.setValue (70);
    meter.setValue (20);
    QVERIFY (!frameTimer (&meter)->isActive ());
    DubxTheme::setAnimations (true);
  }

  void periodBarIsAProgressBar ()
  {
    DubxPeriodBar bar;
    QProgressBar& plain = bar;
    plain.setMaximum (60);
    plain.setValue (12);
    plain.setFormat ("%v/%m");
    QCOMPARE (bar.value (), 12);
    QCOMPARE (bar.text (), QStringLiteral ("12/60"));
    bar.setAccessibleName ("Decode progress");
    QCOMPARE (bar.accessibleName (), QStringLiteral ("Decode progress"));
  }

  void periodBarReadsTransmitFromTheLegacySheet ()
  {
    DubxPeriodBar bar;
    QVERIFY (!bar.transmitting ());
    DubxTheme::setSheet (bar, "QProgressBar {color: #000000; text-align: center;} QProgressBar::chunk {background-color: #ff4141;}");
    QVERIFY (bar.transmitting ());
    DubxTheme::setSheet (bar, "");
    QVERIFY (!bar.transmitting ());
    // the explicit state wins over the sheet
    bar.setTransmitting (true);
    DubxTheme::setSheet (bar, "");
    QVERIFY (bar.transmitting ());
    bar.setTransmitting (false);
    DubxTheme::setSheet (bar, "QProgressBar::chunk {background-color: #ff0000;}");
    QVERIFY (!bar.transmitting ());
  }

  void periodBarSweepsBetweenUpdatesAndStopsWhenIdle ()
  {
    if (!DubxTheme::animations ()) QSKIP ("animations are switched off here");
    DubxPeriodBar bar;
    bar.resize (400, 22);
    bar.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&bar));
    bar.setMaximum (60);
    auto * frame = frameTimer (&bar);
    QVERIFY (frame);
    QVERIFY (!frame->isActive ());

    auto const now = std::fmod ((QDateTime::currentMSecsSinceEpoch () % 86400000) / 1000., 60.);
    bar.setValue (int (now));
    QVERIFY (frame->isActive ());
    auto const first = bar.phase ();
    QTest::qWait (300);
    auto const later = bar.phase ();
    QVERIFY (later >= first);
    QVERIFY (later < bar.value () + 1.);    // never more than a second ahead of the value
    // no new value: the bar stops counting and its timer stops
    QTRY_VERIFY_WITH_TIMEOUT (!frame->isActive (), 4000);
    QCOMPARE (bar.phase (), double (bar.value ()));
  }

  void periodBarDrawsEverywhere_data ()
  {
    QTest::addColumn<int> ("look");
    QTest::addColumn<int> ("width");
    QTest::addColumn<int> ("period");
    QTest::addColumn<bool> ("tx");
    for (int look : {int (DubxTheme::Look::Dark), int (DubxTheme::Look::Light), int (DubxTheme::Look::Classic)})
      for (int width : {150, 220, 400, 600})
        for (int period : {15, 60, 300})
          for (bool tx : {false, true})
            QTest::addRow ("look%d-w%d-p%d-%s", look, width, period, tx ? "tx" : "rx") << look << width << period << tx;
  }

  void periodBarDrawsEverywhere ()
  {
    QFETCH (int, look);
    QFETCH (int, width);
    QFETCH (int, period);
    QFETCH (bool, tx);
    DubxTheme::install (*qApp, static_cast<DubxTheme::Look> (look), qApp->font ());
    DubxPeriodBar bar;
    bar.setPeriod (period, false);
    bar.setDubInfo (QString::number (period) + "A", -87.);
    bar.setEme (true);
    bar.setTransmitting (tx);
    bar.setMaximum (period);
    bar.resize (width, bar.sizeHint ().height ());
    bar.setValue (period / 3);
    QVERIFY (drawsSomething (bar));
    auto const dir = qEnvironmentVariable ("DUBX_TEST_SHOTS");
    if (!dir.isEmpty ())
      {
        QDir {}.mkpath (dir);
        bar.grab ().save (dir + '/' + QTest::currentDataTag () + ".png");
      }
    DubxTheme::install (*qApp, DubxTheme::Look::Dark, qApp->font ());
  }
};

QTEST_MAIN (DubxMetersTest)
#include "test_dubx_meters.moc"
