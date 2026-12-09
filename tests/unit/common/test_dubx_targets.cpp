// Click targets under the DUBX looks: a check box or a radio button is at least 22 px high
// whatever the font gives (Segoe UI 9 pt on Windows made them 20 px, a box without a text
// 17 px), also a box that carries a sheet of its own; the classic look is left as it is.

#include <initializer_list>

#include <QApplication>
#include <QCheckBox>
#include <QFont>
#include <QHBoxLayout>
#include <QRadioButton>
#include <QTest>
#include <QWidget>

#include "widgets/DubxTheme.hpp"

namespace
{
  void useLook (DubxTheme::Look look)
  {
    DubxTheme::install (*qApp, look, qApp->font ());
    qApp->setStyleSheet (DubxTheme::modern () ? DubxTheme::modernStyleSheet (qApp->font ()) : QString {});
  }
}

class TestDubxTargets final
  : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void cleanup ()
  {
    useLook (DubxTheme::Look::Dark);
  }

  void boxesAreTargets_data ()
  {
    QTest::addColumn<int> ("look");
    QTest::addColumn<double> ("points");
    for (double points : {6., 9., 12.})
      {
        QTest::addRow ("dark-%g", points) << int (DubxTheme::Look::Dark) << points;
        QTest::addRow ("light-%g", points) << int (DubxTheme::Look::Light) << points;
      }
  }

  void boxesAreTargets ()
  {
    QFETCH (int, look);
    QFETCH (double, points);
    useLook (static_cast<DubxTheme::Look> (look));
    QWidget panel;
    QFont font {panel.font ()};
    font.setPointSizeF (points);
    panel.setFont (font);
    auto * row = new QHBoxLayout {&panel};
    auto * bare = new QCheckBox;                        // the box alone ("Tx CQ" of the main window)
    bare->setObjectName ("bare");
    auto * plain = new QCheckBox {"Hold Tx Freq"};
    plain->setObjectName ("plain");
    auto * own = new QCheckBox {"Upload spots"};        // warns in its own colours
    own->setObjectName ("own");
    own->setStyleSheet ("QCheckBox:unchecked {color: rgb(0, 0, 0); background-color: rgb(255, 255, 0);}");
    auto * radio = new QRadioButton {"Tx 1"};
    radio->setObjectName ("radio");
    auto * bareRadio = new QRadioButton;
    bareRadio->setObjectName ("bareRadio");
    for (QWidget * w : std::initializer_list<QWidget *> {bare, plain, own, radio, bareRadio}) row->addWidget (w, 0, Qt::AlignTop);
    panel.resize (panel.sizeHint ());
    panel.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&panel));
    for (QWidget * w : std::initializer_list<QWidget *> {bare, plain, own, radio, bareRadio})
      {
        QVERIFY2 (w->height () >= 22, qPrintable (QString {"%1 is %2 px high"}.arg (w->objectName ()).arg (w->height ())));
        // a target, not a taller row: no higher than the text or the 22 px ask for
        int const most = qMax (22, w->fontMetrics ().height () + 8);
        QVERIFY2 (w->height () <= most, qPrintable (QString {"%1 is %2 px high, more than %3"}.arg (w->objectName ()).arg (w->height ()).arg (most)));
      }
  }

  void classicIsLeftAlone ()
  {
    useLook (DubxTheme::Look::Classic);
    QWidget panel;
    auto * row = new QHBoxLayout {&panel};
    auto * bare = new QCheckBox;
    auto * radio = new QRadioButton {"Tx 1"};
    row->addWidget (bare);
    row->addWidget (radio);
    panel.show ();
    QVERIFY (QTest::qWaitForWindowExposed (&panel));
    QCOMPARE (bare->minimumHeight (), 0);
    QCOMPARE (radio->minimumHeight (), 0);
  }
};

QTEST_MAIN (TestDubxTargets)
#include "test_dubx_targets.moc"
