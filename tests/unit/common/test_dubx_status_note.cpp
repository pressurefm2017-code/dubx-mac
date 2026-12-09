// SPDX-License-Identifier: GPL-3.0-or-later
// A temporary message of the status bar leaves the status in sight (widgets/DubxStatusNote.hpp):
// the badges and the permanent widgets stay visible and in place, the message has the room
// between them, lies over plain texts only when it needs their room, is cut with an ellipsis
// only when even that is not enough, and then carries the whole text as its tooltip.
// And the texts of the bar stay whole when the bar is short of room: the minimum of a label
// follows its text, a label that shows nothing takes no room, the badges give up their spare
// room before any text is cut, and the longest text is then shortened before its value, which
// stays whole, with the whole text as its tooltip (before the label's own one).
// DUBX_TEST_SHOTS=<dir> saves what was drawn.
#include <QApplication>
#include <QDir>
#include <QFontMetrics>
#include <QLabel>
#include <QMainWindow>
#include <QProgressBar>
#include <QStatusBar>
#include <QTest>

#include "widgets/DubxStatusNote.hpp"

namespace
{
  struct Bar
  {
    QMainWindow window;
    QLabel * rx {new QLabel {QStringLiteral ("Receiving")}};
    QLabel * config {new QLabel {QStringLiteral ("Contest")}};
    QLabel * mode {new QLabel {QStringLiteral ("DUB-30A")}};
    QLabel * count {new QLabel {QStringLiteral ("12")}};
    QLabel * lastTx {new QLabel {QStringLiteral ("Tx: CQ EA8DUB IL18")}};
    QProgressBar * progress {new QProgressBar};
    QLabel * watchdog {new QLabel {QStringLiteral ("WD:6m")}};
    DubxStatusNote * note {nullptr};

    explicit Bar (int width)
    {
      auto * bar = window.statusBar ();
      rx->setStyleSheet (QStringLiteral ("QLabel{color: #000000; background-color: #00ff00}"));
      mode->setStyleSheet (QStringLiteral ("QLabel{color: #000000; background-color: #66ff66}"));
      rx->setMinimumWidth (100);
      mode->setMinimumWidth (80);
      count->setMinimumWidth (30);
      lastTx->setMinimumWidth (150);
      progress->setMinimumWidth (150);
      bar->addWidget (rx);
      bar->addWidget (config);
      config->hide ();          // only shown for a configuration other than the default
      bar->addWidget (mode);
      bar->addWidget (count);
      bar->addWidget (lastTx);
      bar->addPermanentWidget (progress);
      bar->addPermanentWidget (watchdog);
      note = new DubxStatusNote {bar};
      window.resize (width, 200);
      window.show ();
      QVERIFY (QTest::qWaitForWindowExposed (&window));
      QCoreApplication::processEvents ();
    }

    QList<QWidget *> widgets () const {return {rx, config, mode, count, lastTx, progress, watchdog};}

    QList<QRect> places () const
    {
      QList<QRect> list;
      for (auto * w : widgets ()) list << w->geometry ();
      return list;
    }

    QList<bool> shown () const
    {
      QList<bool> list;
      for (auto * w : widgets ()) list << w->isVisible ();
      return list;
    }

    void say (QString const& text)
    {
      window.statusBar ()->showMessage (text);
      QCoreApplication::processEvents ();
    }

    void save (QString const& name)
    {
      auto const dir = qEnvironmentVariable ("DUBX_TEST_SHOTS");
      if (dir.isEmpty ()) return;
      QDir {}.mkpath (dir);
      window.statusBar ()->grab ().save (dir + "/status-" + name + ".png");
    }
  };

  // text of a given width in the bar's font, whatever the font is
  QString textOfWidth (QWidget const * w, int width)
  {
    QFontMetrics const fm {w->font ()};
    QString text {QStringLiteral ("History loaded:")};
    while (fm.horizontalAdvance (text) < width) text += QStringLiteral (" entry");
    while (text.size () > 3 && fm.horizontalAdvance (text) > width) text.chop (1);
    return text.trimmed ();
  }

  // the period bar of the new look: a long text when it has room, a short one at 150 px
  class PeriodBar final
    : public QProgressBar
  {
  public:
    QSize sizeHint () const override {return {330, 20};}
    QSize minimumSizeHint () const override {return {150, 18};}
  };

  // The bar as the main window builds it in DUB (MainWindow::setup_status_bar, the badge of the
  // demo mode in front, the badge of the Doppler compensation at the end, the SWR label of a
  // station that shows power and SWR), with the padding the new look gives the labels of a bar
  // (DubxTheme: "QStatusBar QLabel {padding: 2px 10px}").  Without the note when withNote is
  // false: the bar as Qt alone lays it out.
  struct Station
  {
    QMainWindow window;
    QLabel * demo {new QLabel {QStringLiteral ("ДЕМО")}};
    QLabel * rx {new QLabel {QStringLiteral ("Приём")}};
    QLabel * config {new QLabel};
    QLabel * mode {new QLabel {QStringLiteral ("DUB-30A")}};
    QLabel * count {new QLabel {QStringLiteral ("0  0")}};
    QLabel * lastTx {new QLabel};
    QLabel * hop {new QLabel};
    QLabel * swr {new QLabel};
    PeriodBar * period {new PeriodBar};
    QLabel * watchdog {new QLabel {QStringLiteral ("WD:6 мин")}};
    QLabel * doppler {new QLabel {QStringLiteral ("Компенс. Доплера -1.10 Гц/мин")}};
    DubxStatusNote * note {nullptr};

    Station (int width, bool withNote)
    {
      auto * bar = window.statusBar ();
      bar->setStyleSheet (QStringLiteral ("QStatusBar QLabel {padding: 2px 10px; border-radius: 6px;}"));
      auto framed = [] (QLabel * label, int least) {
        label->setAlignment (Qt::AlignHCenter);
        label->setMinimumSize (QSize {least, 18});
        label->setFrameStyle (QFrame::Panel | QFrame::Sunken);
      };
      framed (rx, 100);
      rx->setStyleSheet (QStringLiteral ("QLabel{color: #000000; background-color: #00ff00}"));
      framed (config, 80);
      framed (mode, 80);
      mode->setStyleSheet (QStringLiteral ("QLabel{color: #000000; background-color: #66ffff}"));
      framed (count, 30);
      framed (lastTx, 150);
      framed (hop, 80);
      framed (swr, 80);
      period->setMinimumSize (QSize {150, 18});
      doppler->setAlignment (Qt::AlignHCenter);
      doppler->setFrameStyle (QFrame::Panel | QFrame::Sunken);
      doppler->setStyleSheet (QStringLiteral ("QLabel{color: #000000; background-color: #ffd27f}"));
      demo->setAlignment (Qt::AlignHCenter);
      demo->setMinimumSize (QSize {60, 18});
      demo->setStyleSheet (QStringLiteral ("QLabel{color: #000000; background-color: #f5a524; font-weight: bold}"));
      bar->addWidget (rx);
      bar->addWidget (config);
      config->hide ();
      bar->addWidget (mode);
      bar->addWidget (count);
      bar->addWidget (lastTx);
      bar->addWidget (hop);
      hop->hide ();
      bar->addPermanentWidget (swr);
      bar->addPermanentWidget (period);
      bar->addPermanentWidget (watchdog);
      bar->addPermanentWidget (doppler);
      bar->insertWidget (0, demo);
      if (withNote) note = new DubxStatusNote {bar};
      window.resize (width, 200);
      window.show ();
      QVERIFY (QTest::qWaitForWindowExposed (&window));
      settle ();
    }

    void settle ()
    {
      for (int i = 0; i < 4; ++i) QCoreApplication::processEvents ();
    }

    QList<QWidget *> widgets () const
    {
      return {demo, rx, config, mode, count, lastTx, hop, swr, period, watchdog, doppler};
    }

    // the width a label needs to show its text whole (QLabel's own measure, without its minimum)
    static int need (QLabel const * label)
    {
      QFontMetrics const fm {label->font ()};
      auto const margins = label->contentsMargins ();
      int const flags = int (label->alignment ()) & ~int (Qt::AlignVCenter | Qt::AlignHCenter);
      int extra = margins.left () + margins.right () + 2 * label->margin ();
      if ((label->alignment () & (Qt::AlignLeft | Qt::AlignRight)) && label->frameWidth ())
        extra += fm.horizontalAdvance (QLatin1Char {'x'});
      return fm.boundingRect (QRect {0, 0, 2000, 2000}, flags, label->text ()).width () + extra;
    }

    // the width every visible widget must have at least, and the spacing between them
    int least () const
    {
      int sum = 0;
      int n = 0;
      for (auto * w : widgets ())
        {
          if (!w->isVisible ()) continue;
          auto const * label = qobject_cast<QLabel const *> (w);
          bool const empty = label && label->text ().isEmpty ();
          sum += empty ? 0 : label ? need (label) : w->minimumWidth ();
          ++n;
        }
      return sum + 6 * (n + 1) + 24;           // QStatusBar's spacing, its ends and its size grip
    }

    void save (QString const& name)
    {
      auto const dir = qEnvironmentVariable ("DUBX_TEST_SHOTS");
      if (dir.isEmpty ()) return;
      QDir {}.mkpath (dir);
      window.statusBar ()->grab ().save (dir + "/status-" + name + ".png");
    }
  };
}

class DubxStatusNoteTest
  : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void init ()
  {
    if (QFontMetrics {qApp->font ()}.horizontalAdvance (QStringLiteral ("History")) < 8)
      {
        QSKIP ("this platform has no usable font");
      }
  }

  void rowIsFound ()
  {
    Bar b {1200};
    auto const row = DubxStatusNote::rowOf (b.window.statusBar ());
    QCOMPARE (row.ordinary, (QList<QWidget *> {b.rx, b.config, b.mode, b.count, b.lastTx}));
    QCOMPARE (row.permanent, (QList<QWidget *> {b.progress, b.watchdog}));
  }

  void aShortMessageSitsInTheFreeRoom ()
  {
    Bar b {1200};
    auto const before = b.places ();
    auto const shownBefore = b.shown ();
    b.say (QStringLiteral ("Short note"));
    b.save ("short");
    QCOMPARE (b.shown (), shownBefore);         // nothing hidden, the hidden one not shown
    QCOMPARE (b.places (), before);             // nothing moved
    QVERIFY (b.note->isVisible ());
    QVERIFY (!b.note->elided ());
    QVERIFY (!b.note->coversPlainTexts ());
    QVERIFY (b.note->toolTip ().isEmpty ());
    for (auto * w : b.widgets ())
      {
        if (w->isVisible ()) QVERIFY2 (!b.note->geometry ().intersects (w->geometry ()), qPrintable (w->metaObject ()->className ()));
      }
    QVERIFY (b.note->x () >= b.lastTx->geometry ().right ());
    QVERIFY (b.note->geometry ().right () < b.progress->x ());

    b.window.statusBar ()->clearMessage ();
    QCoreApplication::processEvents ();
    QVERIFY (!b.note->isVisible ());
    QCOMPARE (b.shown (), shownBefore);
    QCOMPARE (b.places (), before);
  }

  void aLongMessageLiesOverPlainTextsOnly ()
  {
    Bar b {1200};
    auto const before = b.places ();
    auto const shownBefore = b.shown ();
    // more than the free room, less than the room after the last badge
    int const freeRoom = b.progress->x () - b.lastTx->geometry ().right ();
    int const roomAfterBadges = b.progress->x () - b.mode->geometry ().right ();
    QVERIFY (roomAfterBadges > freeRoom + 100);
    auto const text = textOfWidth (b.window.statusBar (), (freeRoom + roomAfterBadges) / 2);
    b.say (text);
    b.save ("long");
    QCOMPARE (b.shown (), shownBefore);
    QCOMPARE (b.places (), before);
    QVERIFY (b.note->isVisible ());
    QVERIFY (b.note->coversPlainTexts ());
    QVERIFY2 (!b.note->elided (), "the whole text has room once the plain texts give way");
    QVERIFY (b.note->toolTip ().isEmpty ());
    // over the count and the last transmitted message, never over a badge or a permanent widget
    QVERIFY (b.note->geometry ().intersects (b.lastTx->geometry ()));
    QVERIFY (b.note->geometry ().intersects (b.count->geometry ()));
    for (auto * w : {static_cast<QWidget *> (b.rx), static_cast<QWidget *> (b.mode),
                     static_cast<QWidget *> (b.progress), static_cast<QWidget *> (b.watchdog)})
      {
        QVERIFY (!b.note->geometry ().intersects (w->geometry ()));
      }
    // what it lies over is covered whole, not shining through and not showing a sliver:
    // the note is the topmost child and holds the plain texts entirely
    QCOMPARE (b.window.statusBar ()->children ().last (), static_cast<QObject *> (b.note));
    QVERIFY (b.note->geometry ().contains (b.count->geometry ()));
    QVERIFY (b.note->geometry ().contains (b.lastTx->geometry ()));

    // a short one again: the plain texts are back in sight
    b.say (QStringLiteral ("Short note"));
    QVERIFY (!b.note->coversPlainTexts ());
    QVERIFY (!b.note->geometry ().intersects (b.lastTx->geometry ()));
    QCOMPARE (b.places (), before);
  }

  void onlyThenItEndsInAnEllipsis ()
  {
    Bar b {1200};
    auto const before = b.places ();
    int const roomAfterBadges = b.progress->x () - b.mode->geometry ().right ();
    auto const text = textOfWidth (b.window.statusBar (), roomAfterBadges + 300);
    b.say (text);
    b.save ("cut");
    QCOMPARE (b.places (), before);
    QVERIFY (b.note->isVisible ());
    QVERIFY (b.note->elided ());
    QCOMPARE (b.note->toolTip (), text);        // the whole text is at hand
    QVERIFY (b.rx->isVisible () && b.mode->isVisible () && b.progress->isVisible () && b.watchdog->isVisible ());
    QVERIFY (!b.note->geometry ().intersects (b.rx->geometry ()));
    QVERIFY (!b.note->geometry ().intersects (b.mode->geometry ()));
    QVERIFY (!b.note->geometry ().intersects (b.progress->geometry ()));
  }

  void aNarrowWindowKeepsTheBadges_data ()
  {
    QTest::addColumn<int> ("width");
    for (int width : {820, 640, 520}) QTest::addRow ("%d", width) << width;
  }

  void aNarrowWindowKeepsTheBadges ()
  {
    QFETCH (int, width);
    Bar b {width};
    auto const before = b.places ();
    b.say (QStringLiteral ("History loaded: 12345 unique worked-before entries; 3 files loaded."));
    b.save (QString {"narrow-%1"}.arg (width));
    QCOMPARE (b.places (), before);
    for (auto * w : {static_cast<QWidget *> (b.rx), static_cast<QWidget *> (b.mode),
                     static_cast<QWidget *> (b.progress), static_cast<QWidget *> (b.watchdog)})
      {
        QVERIFY (w->isVisible ());
        if (b.note->isVisible ()) QVERIFY (!b.note->geometry ().intersects (w->geometry ()));
      }
    if (b.note->isVisible ())
      {
        QVERIFY (b.note->geometry ().left () >= 0);
        QVERIFY (b.note->geometry ().right () < b.window.statusBar ()->width ());
      }
  }

  void emptyLabelsAreRoom ()
  {
    Bar b {900};
    b.count->setText (QString {});
    b.lastTx->setText (QString {});
    for (int i = 0; i < 3; ++i) QCoreApplication::processEvents ();   // (the labels give their room back)
    int const roomAfterBadges = b.progress->x () - b.mode->geometry ().right ();
    b.say (textOfWidth (b.window.statusBar (), roomAfterBadges - 60));
    QVERIFY (b.note->isVisible ());
    QVERIFY (!b.note->elided ());
    QVERIFY (!b.note->coversPlainTexts ());     // nothing is hidden by lying over an empty label
    // (an empty label takes no room at all now: the note begins where it stands)
    QVERIFY (b.lastTx->width () == 0 || b.note->geometry ().intersects (b.lastTx->geometry ()));
    QVERIFY (b.note->x () <= b.lastTx->x ());

    // the count of decodes arrives while the message is shown: the note sees it
    b.count->setText (QStringLiteral ("7"));
    QCoreApplication::processEvents ();
    QVERIFY (b.note->isVisible ());
    QVERIFY (b.note->coversPlainTexts () || !b.note->geometry ().intersects (b.count->geometry ()));
  }

  void whatTheProgramHidStaysHidden ()
  {
    Bar b {1200};
    QVERIFY (!b.config->isVisible ());
    b.say (QStringLiteral ("one"));
    QVERIFY (!b.config->isVisible ());
    b.lastTx->hide ();                          // the program hides one while the message is shown
    b.say (QStringLiteral ("two"));
    b.window.statusBar ()->clearMessage ();
    QCoreApplication::processEvents ();
    QVERIFY (!b.config->isVisible ());
    QVERIFY (!b.lastTx->isVisible ());
    QVERIFY (b.rx->isVisible () && b.mode->isVisible () && b.count->isVisible ());
    b.config->show ();                          // and shows one
    b.say (QStringLiteral ("three"));
    QVERIFY (b.config->isVisible ());
    b.window.statusBar ()->clearMessage ();
    QCoreApplication::processEvents ();
    QVERIFY (b.config->isVisible ());
  }

  void aClickDismissesIt ()
  {
    Bar b {1200};
    b.say (QStringLiteral ("Footswitch is closed: release it to arm it"));
    QVERIFY (b.note->isVisible ());
    QTest::mouseClick (b.note, Qt::LeftButton);
    QCoreApplication::processEvents ();
    QVERIFY (b.window.statusBar ()->currentMessage ().isEmpty ());
    QVERIFY (!b.note->isVisible ());
  }

  void itComesAndGoesSoftly ()
  {
    Bar b {1200};
    b.note->setAnimated (true);
    auto const before = b.places ();
    b.say (QStringLiteral ("A note that fades in"));
    QVERIFY (b.note->isVisible ());
    QCOMPARE (b.places (), before);
    QTest::qWait (260);
    b.window.statusBar ()->clearMessage ();
    QCoreApplication::processEvents ();
    QVERIFY (b.note->isVisible ());             // leaving
    QCOMPARE (b.places (), before);
    QTRY_VERIFY_WITH_TIMEOUT (!b.note->isVisible (), 2000);
    QCOMPARE (b.places (), before);
    // one that comes while the last one leaves is shown at once
    b.say (QStringLiteral ("first"));
    b.window.statusBar ()->clearMessage ();
    b.say (QStringLiteral ("second"));
    QTest::qWait (400);
    QVERIFY (b.note->isVisible ());
    QCOMPARE (b.note->text (), QStringLiteral ("second"));
  }

  // What the note mends: Qt alone takes the same share of a bar short of room from every widget
  // down to the minimum it was set up with, and the count of decodes "0  0" in its 30 px shows
  // the inner edges of its noughts (dub39, DUB in the demo mode at 1280 px with the Doppler badge).
  // A width where that happens with the fonts at hand; with the note there the count is whole.
  void theCountOfDecodesIsWholeWhereQtAloneCutsIt ()
  {
    int cutAt = 0;
    for (int width = 1400; width >= 700 && !cutAt; width -= 20)
      {
        Station bare {width, false};
        if (bare.count->width () < Station::need (bare.count)) cutAt = width;
      }
    if (!cutAt) QSKIP ("with these fonts Qt alone never cuts the count");
    Station s {cutAt, true};
    s.save (QString {"count-%1"}.arg (cutAt));
    QVERIFY2 (s.count->width () >= Station::need (s.count),
              qPrintable (QString {"%1 px for %2 at %3"}.arg (s.count->width ()).arg (Station::need (s.count)).arg (cutAt)));
  }

  void textsStayWholeWhenRoomIsShort_data ()
  {
    QTest::addColumn<int> ("width");
    for (int width : {1600, 1280, 1015, 900, 820, 760}) QTest::addRow ("%d", width) << width;
  }

  void textsStayWholeWhenRoomIsShort ()
  {
    QFETCH (int, width);
    Station s {width, true};
    s.save (QString {"station-%1"}.arg (width));
    auto * bar = s.window.statusBar ();
    // no text is cut by the layout: every label has the room for what it shows
    for (auto * label : {s.demo, s.rx, s.mode, s.count, s.watchdog, s.doppler})
      {
        QVERIFY2 (label->width () >= Station::need (label),
                  qPrintable (QString {"\"%1\": %2 px of %3"}.arg (label->text ()).arg (label->width ()).arg (Station::need (label))));
      }
    // a label that shows nothing takes no room (the last transmitted message, the SWR): about
    // its padding, not the 150 and 80 px it was set up with
    for (auto * label : {s.lastTx, s.swr})
      {
        QVERIFY2 (label->width () < 40, qPrintable (QString::number (label->width ())));
      }
    // nothing goes past the bar's end: when the room is short the badges first give up the room
    // they were set up with beyond their texts, then the longest text gives way, cut before its
    // value - it keeps the start of its name and its value, and the whole text is its tooltip
    for (auto * w : s.widgets ())
      {
        if (w->isVisible ()) QVERIFY2 (w->geometry ().right () < bar->width (), qPrintable (QString {"%1 ends at %2 of %3"}
                                                                                          .arg (w->metaObject ()->className ()).arg (w->geometry ().right ()).arg (bar->width ())));
      }
    QString const whole {QStringLiteral ("Компенс. Доплера -1.10 Гц/мин")};
    if (s.doppler->text () != whole)
      {
        qInfo ("%d px: \"%s\"", width, qPrintable (s.doppler->text ()));
        QVERIFY (s.doppler->text ().contains (QChar {0x2026}));
        QVERIFY (s.doppler->text ().startsWith (whole.left (4)) || s.doppler->text ().startsWith (QChar {0x2026}));
        QVERIFY (s.doppler->text ().endsWith (QStringLiteral (" -1.10 Гц/мин")));
        QCOMPARE (s.doppler->toolTip (), whole);
        QVERIFY (s.rx->width () < 100);         // (the receive badge gave up its spare room first)
      }
    else
      {
        QVERIFY (s.doppler->toolTip ().isEmpty ());
      }
    // and the whole text comes back with the room
    s.window.resize (1600, 200);
    s.settle ();
    QCOMPARE (s.doppler->text (), whole);
    QVERIFY (s.doppler->toolTip ().isEmpty ());
    QVERIFY (s.doppler->width () >= Station::need (s.doppler));
  }

  // the program's own text and tooltip win: a new text is taken whole; a shortened text shows the
  // whole one in its tooltip before the program's own tooltip, which alone comes back with the room
  void theProgramsTextAndTooltipWin ()
  {
    QString const off {QStringLiteral ("Компенс. Доплера выкл.: DX < 1000 км")};
    Station s {820, true};
    QVERIFY (s.doppler->text ().contains (QChar {0x2026}));
    s.doppler->setToolTip (QStringLiteral ("own tooltip"));
    s.doppler->setText (off);
    s.settle ();
    QVERIFY (s.doppler->text ().startsWith (QStringLiteral ("Комп")) || s.doppler->text ().startsWith (QChar {0x2026}));
    QVERIFY (s.doppler->text ().endsWith (QStringLiteral ("< 1000 км")));
    QCOMPARE (s.doppler->toolTip (), off + QStringLiteral ("\n\nown tooltip"));
    // the program sets its texts again (as it does with every Doppler update), with another tooltip
    s.doppler->setToolTip (QStringLiteral ("another tooltip"));
    s.doppler->setText (off);
    s.settle ();
    QVERIFY (s.doppler->text ().endsWith (QStringLiteral ("< 1000 км")));
    QCOMPARE (s.doppler->toolTip (), off + QStringLiteral ("\n\nanother tooltip"));
    s.window.resize (1600, 200);
    s.settle ();
    QCOMPARE (s.doppler->text (), off);
    QCOMPARE (s.doppler->toolTip (), QStringLiteral ("another tooltip"));
  }

  void theMinimumFollowsTheText ()
  {
    Station s {1280, true};
    QCOMPARE (s.count->minimumWidth (), qMax (30, Station::need (s.count)));
    s.count->setText (QStringLiteral ("7"));                    // a short count: the 30 px it had
    s.settle ();
    QCOMPARE (s.count->minimumWidth (), 30);
    s.count->setText (QStringLiteral ("12  345"));              // a longer one: its text
    s.settle ();
    QCOMPARE (s.count->minimumWidth (), qMax (30, Station::need (s.count)));
    QVERIFY (s.count->width () >= Station::need (s.count));
    s.lastTx->setText (QStringLiteral ("Последняя передача: EA8DUB K1JT -15"));   // a message shown: room for it
    s.settle ();
    QVERIFY (s.lastTx->width () >= Station::need (s.lastTx));
    QVERIFY (s.lastTx->minimumWidth () >= 150);
    s.lastTx->setText (QString {});                             // and gone: no room again
    s.settle ();
    QVERIFY (s.lastTx->minimumWidth () <= 1);
    QVERIFY (s.lastTx->width () < 150);
  }

  // the badges give up the room they were set up with beyond their texts before any text is cut:
  // the first width where the receive badge is narrower than its 100 px still has every text whole
  void spareRoomGoesBeforeAnyText ()
  {
    QString const whole {QStringLiteral ("Компенс. Доплера -1.10 Гц/мин")};
    int found = 0;
    for (int width = 1400; width >= 800 && !found; width -= 4)
      {
        Station s {width, true};
        if (s.rx->width () >= 100) continue;
        found = width;
        s.save (QString {"spare-%1"}.arg (width));
        QCOMPARE (s.doppler->text (), whole);
        QVERIFY (s.rx->width () >= Station::need (s.rx));
        for (auto * w : s.widgets ())
          {
            if (w->isVisible ()) QVERIFY (w->geometry ().right () < s.window.statusBar ()->width ());
          }
      }
    QVERIFY (found);
  }

  // a minimum the program gives a label later is kept (the receive badge is 120 px while
  // filters are on, and the program sets it every second): the note follows it, and the program
  // setting the same minimum again changes nothing
  void theProgramsMinimumIsKept ()
  {
    Station s {1600, true};
    QCOMPARE (s.rx->minimumWidth (), 100);
    s.rx->setMinimumSize (QSize {140, 18});
    s.settle ();
    QCOMPARE (s.rx->minimumWidth (), 140);
    QVERIFY (s.rx->width () >= 140);
    s.rx->setText (QStringLiteral (" Приём, фильтры включены "));
    s.settle ();
    QCOMPARE (s.rx->minimumWidth (), qMax (140, Station::need (s.rx)));
    int const fitted = s.rx->minimumWidth ();
    auto const places = [&s] {
      QList<QRect> list;
      for (auto * w : s.widgets ()) list << w->geometry ();
      return list;
    };
    auto const before = places ();
    for (int second = 0; second < 3; ++second)
      {
        s.rx->setMinimumSize (QSize {140, 18});         // as the program does every second
        s.settle ();
        QCOMPARE (s.rx->minimumWidth (), fitted);
        QCOMPARE (places (), before);
      }
    s.rx->setText (QStringLiteral ("Приём"));
    s.rx->setMinimumSize (QSize {100, 18});
    s.settle ();
    QCOMPARE (s.rx->minimumWidth (), 100);
  }
};

QTEST_MAIN (DubxStatusNoteTest)
#include "test_dubx_status_note.moc"
