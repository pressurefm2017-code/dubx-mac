// The dialog fitter: content the screen cannot hold scrolls, the buttons stay reachable,
// controls get the room their text needs, and the audit sees what must never be seen.
#include <QtTest>

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGuiApplication>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpacerItem>
#include <QTabWidget>
#include <QVBoxLayout>

#include "widgets/DubxDialogFit.hpp"

namespace
{
  int count (QVector<DubxDialogFit::Finding> const& findings, char const * kind)
  {
    int n = 0;
    for (auto const& f : findings) if (f.kind == QLatin1String (kind)) ++n;
    return n;
  }

  QSize available ()
  {
    return QGuiApplication::primaryScreen ()->availableGeometry ().size ();
  }
}

// like the Settings dialog: Qt centres it on show, then it grows
class GrowingDialog final
  : public QDialog
{
protected:
  void showEvent (QShowEvent * e) override
  {
    QDialog::showEvent (e);
    resize (available ().width () - 60, 200);
  }
};

class TestDubxDialogFit
  : public QObject
{
  Q_OBJECT

private slots:
  void tallDialogScrollsAndKeepsButtons ();
  void rowOfPushButtonsStaysOutsideTheScrolledContent ();
  void tabPagesScrollBeforeTheWholeDialog ();
  void smallDialogIsLeftAlone ();
  void narrowFixedButtonGetsRoomForItsText ();
  void rememberedGeometryIsClamped ();
  void dialogThatGrowsAfterItWasCentredStaysOnTheScreen ();
  void auditFindsClippedOverlappingAndOutside ();
  void auditIsQuietOnACleanDialog ();
};

void TestDubxDialogFit::tallDialogScrollsAndKeepsButtons ()
{
  QDialog dialog;
  dialog.setObjectName ("tall");
  auto * layout = new QVBoxLayout {&dialog};
  QList<QCheckBox *> boxes;
  for (int i = 0; i < 120; ++i)
    {
      boxes.append (new QCheckBox {QString {"Option number %1"}.arg (i)});
      layout->addWidget (boxes.last ());
    }
  auto * buttons = new QDialogButtonBox {QDialogButtonBox::Ok | QDialogButtonBox::Cancel};
  layout->addWidget (buttons);
  QVERIFY (dialog.sizeHint ().height () > available ().height ());

  dialog.show ();
  QVERIFY (QTest::qWaitForWindowExposed (&dialog));
  QTest::qWait (50);

  auto * area = DubxDialogFit::scrollAreaOf (&dialog);
  QVERIFY (area);
  QVERIFY (dialog.height () <= available ().height ());
  // as tall as the screen allows, not shrunk to the least the scroll area can take
  QVERIFY2 (dialog.height () > available ().height () * 2 / 3, qPrintable (QString::number (dialog.height ())));
  QVERIFY (dialog.width () >= boxes.first ()->sizeHint ().width ());
  QVERIFY (dialog.width () <= available ().width ());
  // the buttons are outside the scrolled content, inside the dialog
  QCOMPARE (buttons->parentWidget (), &dialog);
  QVERIFY (dialog.rect ().contains (buttons->geometry ()));
  QVERIFY (area->widget ()->isAncestorOf (boxes.first ()));
  // nothing is lost: the content keeps its full height and can be scrolled to
  QVERIFY (area->widget ()->height () > area->viewport ()->height ());
  QVERIFY (boxes.last ()->visibleRegion ().isEmpty ());
  dialog.activateWindow ();
  QApplication::setActiveWindow (&dialog);
  boxes.last ()->setFocus ();           // the keyboard brings a control into view
  QTRY_VERIFY (!boxes.last ()->visibleRegion ().isEmpty ());
  QCOMPARE (count (DubxDialogFit::audit (&dialog), "clipped"), 0);
  QCOMPARE (count (DubxDialogFit::audit (&dialog), "overlap"), 0);
}

// like the About dialog: a tall text, a spacer, and a row with the OK button between springs
void TestDubxDialogFit::rowOfPushButtonsStaysOutsideTheScrolledContent ()
{
  QDialog dialog;
  auto * layout = new QVBoxLayout {&dialog};
  auto * text_row = new QHBoxLayout;
  QStringList lines;
  for (int i = 0; i < 150; ++i) lines << QString {"Line %1 of a long text"}.arg (i);
  auto * text = new QLabel {lines.join ('\n')};
  text_row->addWidget (text);
  layout->addLayout (text_row);
  layout->addItem (new QSpacerItem {20, 40, QSizePolicy::Minimum, QSizePolicy::Expanding});
  auto * button_row = new QHBoxLayout;
  button_row->addStretch ();
  auto * ok = new QPushButton {"OK"};
  button_row->addWidget (ok);
  button_row->addStretch ();
  layout->addLayout (button_row);

  dialog.show ();
  QVERIFY (QTest::qWaitForWindowExposed (&dialog));
  QTest::qWait (50);

  auto * area = DubxDialogFit::scrollAreaOf (&dialog);
  QVERIFY (area);
  QCOMPARE (ok->parentWidget (), &dialog);          // not scrolled away
  QVERIFY (dialog.rect ().contains (ok->geometry ()));
  QVERIFY (area->widget ()->isAncestorOf (text));
  QCOMPARE (area->verticalScrollBar ()->value (), 0); // the text starts at its beginning
  QVERIFY (dialog.height () <= available ().height ());
}

void TestDubxDialogFit::tabPagesScrollBeforeTheWholeDialog ()
{
  QDialog dialog;
  auto * layout = new QVBoxLayout {&dialog};
  auto * tabs = new QTabWidget;
  layout->addWidget (tabs);
  auto * page = new QWidget;
  page->setObjectName ("page");
  auto * page_layout = new QVBoxLayout {page};
  for (int i = 0; i < 120; ++i) page_layout->addWidget (new QLabel {QString {"Line %1"}.arg (i)});
  tabs->addTab (page, "Tall");
  auto * small = new QWidget;
  new QVBoxLayout {small};
  small->layout ()->addWidget (new QLabel {"Short"});
  tabs->addTab (small, "Short");
  layout->addWidget (new QDialogButtonBox {QDialogButtonBox::Close});

  dialog.show ();
  QVERIFY (QTest::qWaitForWindowExposed (&dialog));
  QTest::qWait (50);

  QCOMPARE (tabs->widget (0), page);              // the page is still the page
  QVERIFY (DubxDialogFit::scrollAreaOf (page));
  QVERIFY (!DubxDialogFit::scrollAreaOf (&dialog)); // the pages were enough
  QVERIFY (dialog.height () <= available ().height ());
  QVERIFY2 (dialog.height () > available ().height () * 2 / 3, qPrintable (QString::number (dialog.height ())));
}

void TestDubxDialogFit::smallDialogIsLeftAlone ()
{
  QDialog dialog;
  auto * layout = new QVBoxLayout {&dialog};
  layout->addWidget (new QLabel {"Hello"});
  layout->addWidget (new QDialogButtonBox {QDialogButtonBox::Ok});
  auto const hint = dialog.sizeHint ();
  dialog.show ();
  QVERIFY (QTest::qWaitForWindowExposed (&dialog));
  QVERIFY (!DubxDialogFit::scrollAreaOf (&dialog));
  QCOMPARE (dialog.findChildren<QScrollArea *> ().size (), 0);
  QVERIFY (dialog.width () >= hint.width ());
  QCOMPARE (dialog.height (), hint.height ());
}

void TestDubxDialogFit::narrowFixedButtonGetsRoomForItsText ()
{
  QDialog dialog;
  auto * layout = new QHBoxLayout {&dialog};
  auto * button = new QPushButton {QString::fromUtf8 ("Сбросить частоты по умолчанию")};
  button->setFixedWidth (40);
  auto * label = new QLabel {QString::fromUtf8 ("Позывной оператора:")};
  label->setMaximumWidth (30);
  layout->addWidget (label);
  layout->addWidget (button);
  layout->addStretch ();
  dialog.show ();
  QVERIFY (QTest::qWaitForWindowExposed (&dialog));
  QTest::qWait (50);
  QVERIFY (button->width () >= button->sizeHint ().width ());
  QVERIFY (label->width () >= label->sizeHint ().width ());
  QCOMPARE (count (DubxDialogFit::audit (&dialog), "clipped"), 0);
}

void TestDubxDialogFit::rememberedGeometryIsClamped ()
{
  QDialog dialog;
  auto * layout = new QVBoxLayout {&dialog};
  layout->addWidget (new QLabel {"Remembered on a bigger screen"});
  auto const screen = QGuiApplication::primaryScreen ()->availableGeometry ();
  dialog.setGeometry (screen.right () - 50, screen.bottom () - 50, screen.width () + 400, screen.height () + 300);
  dialog.show ();
  QVERIFY (QTest::qWaitForWindowExposed (&dialog));
  QTest::qWait (100);
  QVERIFY (dialog.width () <= screen.width ());
  QVERIFY (dialog.height () <= screen.height ());
  QVERIFY (screen.contains (dialog.geometry ()));
}

void TestDubxDialogFit::dialogThatGrowsAfterItWasCentredStaysOnTheScreen ()
{
  GrowingDialog dialog;
  auto * layout = new QVBoxLayout {&dialog};
  layout->addWidget (new QLabel {"Grows when shown"});
  dialog.show ();
  QVERIFY (QTest::qWaitForWindowExposed (&dialog));
  auto const screen = QGuiApplication::primaryScreen ()->availableGeometry ();
  QTRY_VERIFY (screen.contains (dialog.geometry ()));
}

void TestDubxDialogFit::auditFindsClippedOverlappingAndOutside ()
{
  QWidget window;
  window.resize (300, 200);
  auto * clipped = new QLabel {"A label that is far too long for its place", &window};
  clipped->setObjectName ("clipped");
  clipped->setGeometry (10, 10, 60, 20);
  auto * a = new QPushButton {"A", &window};
  a->setGeometry (10, 60, 100, 30);
  auto * b = new QPushButton {"B", &window};
  b->setGeometry (60, 70, 100, 30);
  auto * out = new QCheckBox {"Out", &window};
  out->setGeometry (260, 150, 120, 30);
  window.setProperty ("dubxDialogFitSkip", true);   // as it is, not as the fitter would leave it
  window.show ();
  QVERIFY (QTest::qWaitForWindowExposed (&window));
  auto const findings = DubxDialogFit::audit (&window);
  QCOMPARE (count (findings, "clipped"), 1);
  QCOMPARE (count (findings, "overlap"), 1);
  QCOMPARE (count (findings, "outside"), 1);
}

void TestDubxDialogFit::auditIsQuietOnACleanDialog ()
{
  QDialog dialog;
  auto * layout = new QVBoxLayout {&dialog};
  layout->addWidget (new QLabel {QString::fromUtf8 ("Все буквы на месте")});
  layout->addWidget (new QCheckBox {QString::fromUtf8 ("Ничего не обрезано")});
  layout->addWidget (new QDialogButtonBox {QDialogButtonBox::Ok | QDialogButtonBox::Cancel});
  dialog.show ();
  QVERIFY (QTest::qWaitForWindowExposed (&dialog));
  QCOMPARE (DubxDialogFit::audit (&dialog).size (), 0);
}

int main (int argc, char * argv[])
{
  QApplication app {argc, argv};
  DubxDialogFit::install (app);
  TestDubxDialogFit test;
  return QTest::qExec (&test, argc, argv);
}

#include "test_dubx_dialog_fit.moc"
