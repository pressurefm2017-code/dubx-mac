#include <algorithm>

#include <QApplication>
#include <QDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFrame>
#include <QGroupBox>
#include <QHash>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QStringList>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTest>
#include <QWheelEvent>
#include <QWindow>

#include "models/DecodeHighlightingModel.hpp"
#include "widgets/SettingsDialogLayout.hpp"

#include "ui_Configuration.h"

namespace
{
  struct DialogFixture
  {
    explicit DialogFixture (int font_delta = 0)
    {
      if (font_delta)
        {
          auto font = dialog.font ();
          font.setPointSize (font.pointSize () + font_delta);
          dialog.setFont (font);
        }

      ui.setupUi (&dialog);
      highlighting_model.set_font (dialog.font ());
      ui.highlighting_list_view->setModel (&highlighting_model);
      SettingsDialogLayout::install (ui);
    }

    QDialog dialog;
    Ui::configuration_dialog ui;
    DecodeHighlightingModel highlighting_model;
  };

  QList<QWidget *> scrollablePages (Ui::configuration_dialog const& ui)
  {
    return {
      ui.general_tab,
      ui.radio_tab,
      ui.audio_tab,
      ui.reporting_tab,
      ui.colors_tab,
      ui.advanced_tab,
      ui.alerts_tab,
      ui.filters_tab,
    };
  }

  QList<QWidget *> allPages (Ui::configuration_dialog const& ui)
  {
    return {
      ui.general_tab,
      ui.radio_tab,
      ui.audio_tab,
      ui.tx_macros_tab,
      ui.reporting_tab,
      ui.frequencies_tab,
      ui.colors_tab,
      ui.advanced_tab,
      ui.alerts_tab,
      ui.filters_tab,
    };
  }

  void settleLayouts ()
  {
    QCoreApplication::sendPostedEvents ();
    QApplication::processEvents ();
  }

  void showDialog (QDialog& dialog, QSize size)
  {
    dialog.ensurePolished ();
    dialog.layout ()->activate ();
    dialog.resize (size);
    dialog.show ();
    settleLayouts ();
  }

  QRect geometryIn (QWidget const * widget, QWidget const * ancestor)
  {
    return {widget->mapTo (ancestor, {}), widget->size ()};
  }

  bool isFullyInside (QWidget const * widget, QWidget const * ancestor)
  {
    return ancestor->contentsRect ().contains (geometryIn (widget, ancestor));
  }

  bool isFullyVisible (QWidget const * widget, QScrollArea const * scroll_area)
  {
    return scroll_area->viewport ()->rect ().contains (
      geometryIn (widget, scroll_area->viewport ()));
  }

  QString sizeText (QSize size)
  {
    return QString {"%1x%2"}.arg (size.width ()).arg (size.height ());
  }

  QString scrollDiagnostics (QWidget const * page, QDialog const& dialog,
                             QScrollArea const * scroll_area)
  {
    auto const * content = scroll_area->widget ();
    return QString {"%1 style=%2 font=%3/%4pt dialog=%5 viewport=%6 "
                    "content=%7 contentHint=%8 contentMinimumHint=%9 ranges=%10x%11"}
      .arg (page->objectName (), qApp->style ()->objectName (), dialog.font ().family ())
      .arg (dialog.font ().pointSizeF ())
      .arg (sizeText (dialog.size ()), sizeText (scroll_area->viewport ()->size ()),
            sizeText (content->size ()), sizeText (content->sizeHint ()),
            sizeText (content->minimumSizeHint ()))
      .arg (scroll_area->horizontalScrollBar ()->maximum ())
      .arg (scroll_area->verticalScrollBar ()->maximum ());
  }

  void sendWheelEvent (QWidget * target, QPoint angle_delta)
  {
    auto const local_position = QPointF {target->rect ().center ()};
    auto const global_position = QPointF {target->mapToGlobal (local_position.toPoint ())};
    QWheelEvent event {local_position, global_position, {}, angle_delta,
                       Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false};
    QApplication::sendEvent (target, &event);
    settleLayouts ();
  }
}

class TestConfigurationDialogLayout final
  : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void pagesRetainIdentityAndScrollingPolicy ();
  void languageControlHasLabelAndRemainsReachable_data ();
  void languageControlHasLabelAndRemainsReachable ();
  void windowSizeIsBoundedByAvailableGeometry ();
  void compactControlsKeepNaturalGeometry_data ();
  void compactControlsKeepNaturalGeometry ();
  void constrainedDialogKeepsNavigationAndActionsReachable_data ();
  void constrainedDialogKeepsNavigationAndActionsReachable ();
  void preferredDialogSizeKeepsPagesUsable_data ();
  void preferredDialogSizeKeepsPagesUsable ();
  void narrowWindowsRearrangeThePages_data ();
  void narrowWindowsRearrangeThePages ();
  void keyboardFocusRevealsOffscreenControls ();
  void wheelEventsScrollThePage ();
  void colorsPageOwnsVerticalScrolling ();
};

void TestConfigurationDialogLayout::languageControlHasLabelAndRemainsReachable_data ()
{
  QTest::addColumn<QSize> ("dialog_size");
  QTest::newRow ("default-size") << QSize {700, 650};
  QTest::newRow ("constrained-size") << QSize {683, 439};
}

void TestConfigurationDialogLayout::languageControlHasLabelAndRemainsReachable ()
{
  QFETCH (QSize, dialog_size);
  DialogFixture fixture;
  auto& ui = fixture.ui;
  QCOMPARE (ui.language_label->buddy (), ui.language_combo_box);
  QVERIFY (!ui.language_combo_box->accessibleName ().isEmpty ());
  QVERIFY (!ui.language_combo_box->accessibleDescription ().isEmpty ());
  ui.language_combo_box->addItem (QStringLiteral ("System default"));
  ui.configuration_tabs->setCurrentWidget (ui.general_tab);
  showDialog (fixture.dialog, dialog_size);
  auto * scroll_area = SettingsDialogLayout::pageScrollArea (ui.general_tab);
  auto const selector_width = ui.language_combo_box->sizeHint ().width ();
  auto const content_minimum_width = scroll_area->widget ()->minimumSizeHint ().width ();
  ui.language_combo_box->addItem (QString (60, QChar {'W'}));
  ui.language_combo_box->setCurrentIndex (ui.language_combo_box->count () - 1);
  settleLayouts ();
  auto const reveal_language = [&] {
    scroll_area->ensureWidgetVisible (ui.language_combo_box);
    settleLayouts ();
    return isFullyVisible (ui.language_combo_box, scroll_area);
  };
  QTRY_VERIFY2 (reveal_language (),
            qPrintable (scrollDiagnostics (ui.general_tab, fixture.dialog, scroll_area)
                        + QString {" control=%1,%2 %3x%4"}
                          .arg (geometryIn (ui.language_combo_box, scroll_area->viewport ()).x ())
                          .arg (geometryIn (ui.language_combo_box, scroll_area->viewport ()).y ())
                          .arg (ui.language_combo_box->width ()).arg (ui.language_combo_box->height ())));
  QCOMPARE (ui.language_combo_box->sizeHint ().width (), selector_width);
  QCOMPARE (scroll_area->widget ()->minimumSizeHint ().width (), content_minimum_width);
}

void TestConfigurationDialogLayout::pagesRetainIdentityAndScrollingPolicy ()
{
  DialogFixture fixture;
  auto& ui = fixture.ui;

  auto const pages = allPages (ui);
  QStringList const page_names {
    "general_tab",
    "radio_tab",
    "audio_tab",
    "tx_macros_tab",
    "reporting_tab",
    "frequencies_tab",
    "colors_tab",
    "advanced_tab",
    "alerts_tab",
    "filters_tab",
  };

  QCOMPARE (ui.configuration_tabs->count (), page_names.size ());
  for (int index = 0; index < pages.size (); ++index)
    {
      QCOMPARE (ui.configuration_tabs->widget (index), pages.at (index));
      QCOMPARE (pages.at (index)->objectName (), page_names.at (index));
      QVERIFY (!ui.configuration_tabs->tabText (index).isEmpty ());
    }

  SettingsDialogLayout::install (ui);
  for (auto * page : scrollablePages (ui))
    {
      auto * scroll_area = SettingsDialogLayout::pageScrollArea (page);
      QVERIFY (scroll_area);
      QCOMPARE (scroll_area->parentWidget (), page);
      QCOMPARE (scroll_area->objectName (), page->objectName () + "_scroll_area");
      QCOMPARE (scroll_area->focusPolicy (), Qt::NoFocus);
      QCOMPARE (scroll_area->viewport ()->focusPolicy (), Qt::NoFocus);
      QCOMPARE (scroll_area->horizontalScrollBar ()->focusPolicy (), Qt::NoFocus);
      QCOMPARE (scroll_area->verticalScrollBar ()->focusPolicy (), Qt::NoFocus);
      QCOMPARE (scroll_area->frameShape (), QFrame::NoFrame);
      QCOMPARE (scroll_area->horizontalScrollBarPolicy (), Qt::ScrollBarAsNeeded);
      QCOMPARE (scroll_area->verticalScrollBarPolicy (), Qt::ScrollBarAsNeeded);
      QVERIFY (scroll_area->widgetResizable ());
      QVERIFY (scroll_area->widget ());
      QCOMPARE (scroll_area->widget ()->focusPolicy (), Qt::NoFocus);
      QCOMPARE (page->findChildren<QScrollArea *> (QString {}, Qt::FindDirectChildrenOnly).size (), 1);
      QVERIFY (scroll_area->widget ()->findChildren<QScrollArea *>().isEmpty ());
    }

  auto * general_scroll_area = SettingsDialogLayout::pageScrollArea (ui.general_tab);
  QVERIFY (general_scroll_area->widget ()->isAncestorOf (ui.callsign_line_edit));
  QCOMPARE (ui.callsign_label->buddy (), ui.callsign_line_edit);
  auto * colors_scroll_area = SettingsDialogLayout::pageScrollArea (ui.colors_tab);
  QVERIFY (colors_scroll_area->widget ()->isAncestorOf (ui.highlighting_list_view));
  QCOMPARE (ui.highlighting_list_view->verticalScrollBarPolicy (), Qt::ScrollBarAlwaysOff);
  QCOMPARE (SettingsDialogLayout::pageScrollArea (ui.tx_macros_tab), nullptr);
  QCOMPARE (SettingsDialogLayout::pageScrollArea (ui.frequencies_tab), nullptr);
  QVERIFY (ui.configuration_tabs->tabBar ()->usesScrollButtons ());
}

void TestConfigurationDialogLayout::windowSizeIsBoundedByAvailableGeometry ()
{
  QMargins const frame_margins {10, 20, 10, 20};
  QSize const available {1200, 900};

  QCOMPARE (SettingsDialogLayout::boundedWindowSize ({800, 600}, available, frame_margins),
            QSize (800, 600));
  QCOMPARE (SettingsDialogLayout::boundedWindowSize ({1400, 1000}, available, frame_margins),
            QSize (1180, 860));
  QCOMPARE (SettingsDialogLayout::boundedWindowSize ({1400, 500}, available, frame_margins),
            QSize (1180, 500));
  QCOMPARE (SettingsDialogLayout::boundedWindowSize ({100, 100}, {10, 10}, frame_margins),
            QSize (1, 1));
}

void TestConfigurationDialogLayout::compactControlsKeepNaturalGeometry_data ()
{
  QTest::addColumn<int> ("font_delta");
  QTest::newRow ("default-font") << 0;
  QTest::newRow ("larger-accessibility-font") << 4;
}

void TestConfigurationDialogLayout::compactControlsKeepNaturalGeometry ()
{
  QFETCH (int, font_delta);

  QWidget host;
  DialogFixture fixture {font_delta};
  auto& dialog = fixture.dialog;
  auto& ui = fixture.ui;
  dialog.setParent (&host, Qt::Widget);
  host.show ();
  showDialog (dialog, {640, 480});

  ui.configuration_tabs->setCurrentWidget (ui.general_tab);
  settleLayouts ();
  QVERIFY (qAbs (ui.grid_line_edit->geometry ().center ().y ()
                 - ui.use_dynamic_grid->geometry ().center ().y ()) <= 2);

  ui.configuration_tabs->setCurrentWidget (ui.advanced_tab);
  settleLayouts ();
  for (auto * label : {ui.best_sp_explanation_label, ui.best_sp_matching_explanation_label})
    {
      QVERIFY (isFullyInside (label, ui.best_sp_group_box));
      QVERIFY2 (label->height () >= label->heightForWidth (label->width ()),
                qPrintable (label->objectName () + " clips its wrapped explanation"));
    }
  for (auto const& group_and_controls : {
         qMakePair (ui.groupBox_10,
                    QList<QWidget *> {ui.cbx2ToneSpacing, ui.cbx4ToneSpacing}),
         qMakePair (ui.groupBox_7,
                    QList<QWidget *> {ui.rbLowSidelobes, ui.rbMaxSensitivity}),
       })
    {
      auto * group = group_and_controls.first;
      QCOMPARE (group->sizePolicy ().verticalPolicy (), QSizePolicy::Minimum);
      QVERIFY (group->height () >= group->sizeHint ().height ());
      for (auto * control : group_and_controls.second)
        {
          QVERIFY (isFullyInside (control, group));
        }
    }

  ui.configuration_tabs->setCurrentWidget (ui.colors_tab);
  for (int width : {420, 640, 1100})
    {
      dialog.resize (width, 480);
      settleLayouts ();
      QCOMPARE (dialog.width (), width);
      auto * up = ui.move_highlighting_up_push_button;
      auto * down = ui.move_highlighting_down_push_button;
      for (auto * button : {up, down})
        {
          QVERIFY (button->width () >= button->minimumSizeHint ().width ());
          QVERIFY2 (button->width () <= button->sizeHint ().width () + 2,
                    qPrintable (QString {"%1 dialogWidth=%2 actual=%3 hint=%4"}
                      .arg (button->objectName ()).arg (width)
                      .arg (sizeText (button->size ()), sizeText (button->sizeHint ()))));
          QVERIFY (isFullyInside (button, ui.groupBox_12));
        }
      QVERIFY (qAbs (up->geometry ().center ().y ()
                     - down->geometry ().center ().y ()) <= 2);
      QVERIFY (ui.highlighting_actions_tool_button->geometry ().right ()
               < up->geometry ().left ());
      QVERIFY (up->geometry ().right () < down->geometry ().left ());
    }
}

void TestConfigurationDialogLayout::constrainedDialogKeepsNavigationAndActionsReachable_data ()
{
  QTest::addColumn<int> ("font_delta");
  QTest::newRow ("default-font") << 0;
  QTest::newRow ("larger-accessibility-font") << 4;
}

void TestConfigurationDialogLayout::constrainedDialogKeepsNavigationAndActionsReachable ()
{
  QFETCH (int, font_delta);

  QWidget host;
  DialogFixture fixture {font_delta};
  auto& dialog = fixture.dialog;
  auto& ui = fixture.ui;
  dialog.setParent (&host, Qt::Widget);
  host.show ();
  QSize const constrained_size {640, 480};
  showDialog (dialog, constrained_size);

  QCOMPARE (dialog.size (), constrained_size);
  QVERIFY (ui.configuration_tabs->isVisibleTo (&dialog));
  QVERIFY (isFullyInside (ui.configuration_tabs, &dialog));
  QVERIFY (ui.configuration_dialog_button_box->isVisibleTo (&dialog));
  QVERIFY (isFullyInside (ui.configuration_dialog_button_box, &dialog));

  auto * ok = ui.configuration_dialog_button_box->button (QDialogButtonBox::Ok);
  auto * cancel = ui.configuration_dialog_button_box->button (QDialogButtonBox::Cancel);
  QVERIFY (ok);
  QVERIFY (cancel);
  auto const button_box_geometry = geometryIn (ui.configuration_dialog_button_box, &dialog);

  for (int index = 0; index < ui.configuration_tabs->count (); ++index)
    {
      ui.configuration_tabs->setCurrentIndex (index);
      settleLayouts ();

      QCOMPARE (ui.configuration_tabs->currentWidget (), allPages (ui).at (index));
      QVERIFY (ui.configuration_tabs->currentWidget ()->isVisibleTo (&dialog));
      QVERIFY (ui.configuration_tabs->tabBar ()->rect ().intersects (
        ui.configuration_tabs->tabBar ()->tabRect (index)));
      QVERIFY (isFullyInside (ui.configuration_dialog_button_box, &dialog));
      QCOMPARE (geometryIn (ui.configuration_dialog_button_box, &dialog), button_box_geometry);
      QVERIFY (ok->isVisibleTo (&dialog));
      QVERIFY (cancel->isVisibleTo (&dialog));
      QVERIFY (isFullyInside (ok, &dialog));
      QVERIFY (isFullyInside (cancel, &dialog));

      if (auto * scroll_area = SettingsDialogLayout::pageScrollArea (
            ui.configuration_tabs->currentWidget ()))
        {
          auto const minimum_hint = scroll_area->widget ()->minimumSizeHint ();
          auto const message = scrollDiagnostics (ui.configuration_tabs->currentWidget (),
                                                  dialog, scroll_area);
          QVERIFY2 (scroll_area->widget ()->width () >= minimum_hint.width (),
                    qPrintable (message));
          QVERIFY2 (scroll_area->widget ()->height () >= minimum_hint.height (),
                    qPrintable (message));
        }
    }

  ui.configuration_tabs->setCurrentWidget (ui.frequencies_tab);
  settleLayouts ();
  for (auto * table : {ui.frequencies_table_view, ui.stations_table_view})
    {
      QVERIFY (table->height () >= table->minimumHeight ());
      QVERIFY (table->viewport ()->height () >= table->fontMetrics ().height ());
      QVERIFY (isFullyInside (table, ui.frequencies_tab));
    }

  ui.configuration_tabs->setCurrentWidget (ui.advanced_tab);
  settleLayouts ();
  auto * advanced_scroll_area = SettingsDialogLayout::pageScrollArea (ui.advanced_tab);
  QVERIFY (advanced_scroll_area->verticalScrollBar ()->maximum () > 0);
  advanced_scroll_area->verticalScrollBar ()->setValue (
    advanced_scroll_area->verticalScrollBar ()->maximum ());
  advanced_scroll_area->horizontalScrollBar ()->setValue (
    advanced_scroll_area->horizontalScrollBar ()->maximum ());
  settleLayouts ();
  QCOMPARE (geometryIn (ui.configuration_dialog_button_box, &dialog), button_box_geometry);

  dialog.resize ({420, 480});
  settleLayouts ();
  QVERIFY (ui.configuration_tabs->tabBar ()->width ()
           < ui.configuration_tabs->tabBar ()->sizeHint ().width ());
  for (int index = 0; index < ui.configuration_tabs->count (); ++index)
    {
      ui.configuration_tabs->setCurrentIndex (index);
      settleLayouts ();
      QVERIFY (ui.configuration_tabs->tabBar ()->rect ().intersects (
        ui.configuration_tabs->tabBar ()->tabRect (index)));
      QVERIFY (isFullyInside (ui.configuration_dialog_button_box, &dialog));
    }
}

void TestConfigurationDialogLayout::preferredDialogSizeKeepsPagesUsable_data ()
{
  QTest::addColumn<int> ("font_delta");
  QTest::newRow ("default-font") << 0;
  QTest::newRow ("larger-accessibility-font") << 4;
}

void TestConfigurationDialogLayout::preferredDialogSizeKeepsPagesUsable ()
{
  QFETCH (int, font_delta);

  QWidget host;
  DialogFixture fixture {font_delta};
  auto& dialog = fixture.dialog;
  auto& ui = fixture.ui;
  dialog.setParent (&host, Qt::Widget);
  host.show ();
  showDialog (dialog, {827, 705});
  auto const preferred_size = SettingsDialogLayout::preferredWindowSize (dialog, ui);
  QVERIFY (preferred_size.width () >= dialog.sizeHint ().width ());
  QVERIFY (preferred_size.height () >= dialog.sizeHint ().height ());
  showDialog (dialog, preferred_size);

  int vertically_scrolling_pages = 0;
  for (auto * page : scrollablePages (ui))
    {
      ui.configuration_tabs->setCurrentWidget (page);
      settleLayouts ();
      auto * scroll_area = SettingsDialogLayout::pageScrollArea (page);
      auto const message = scrollDiagnostics (page, dialog, scroll_area);
      QVERIFY2 (scroll_area->horizontalScrollBar ()->maximum () == 0,
                qPrintable (message));
      if (scroll_area->verticalScrollBar ()->maximum () > 0)
        {
          ++vertically_scrolling_pages;
        }
    }
  QVERIFY (vertically_scrolling_pages <= 1);

  ui.configuration_tabs->setCurrentWidget (ui.general_tab);
  settleLayouts ();
  QVERIFY (ui.station_group_box->height () <= ui.station_group_box->sizeHint ().height () + 2);

  dialog.resize (preferred_size.width (), qMax (480, preferred_size.height () - 200));
  settleLayouts ();
  for (auto * page : scrollablePages (ui))
    {
      ui.configuration_tabs->setCurrentWidget (page);
      settleLayouts ();
      auto * scroll_area = SettingsDialogLayout::pageScrollArea (page);
      auto const message = scrollDiagnostics (page, dialog, scroll_area);
      QVERIFY2 (scroll_area->horizontalScrollBar ()->maximum () == 0,
                qPrintable (message));
    }
}

namespace
{
  // every widget that the layouts of a page hold, as often as they hold it
  void collectLaidOut (QLayout const * layout, QList<QWidget *> * widgets)
  {
    for (int index = 0; index < layout->count (); ++index)
      {
        auto * item = layout->itemAt (index);
        if (auto * widget = item->widget ())
          {
            widgets->append (widget);
            if (widget->layout ())
              {
                collectLaidOut (widget->layout (), widgets);
              }
          }
        else if (item->layout ())
          {
            collectLaidOut (item->layout (), widgets);
          }
      }
  }

  QList<QWidget *> laidOut (QScrollArea const * scroll_area)
  {
    QList<QWidget *> widgets;
    collectLaidOut (scroll_area->widget ()->layout (), &widgets);
    std::sort (widgets.begin (), widgets.end ());
    return widgets;
  }

  QList<QRect> placesOf (QList<QWidget *> const& widgets, QWidget const * ancestor)
  {
    QList<QRect> places;
    for (auto const * widget : widgets)
      {
        places.append (geometryIn (widget, ancestor));
      }
    return places;
  }
}

void TestConfigurationDialogLayout::narrowWindowsRearrangeThePages_data ()
{
  QTest::addColumn<int> ("font_delta");
  QTest::newRow ("default-font") << 0;
  QTest::newRow ("larger-accessibility-font") << 4;
}

void TestConfigurationDialogLayout::narrowWindowsRearrangeThePages ()
{
  QFETCH (int, font_delta);

  QWidget host;
  DialogFixture fixture {font_delta};
  auto& dialog = fixture.dialog;
  auto& ui = fixture.ui;
  dialog.setParent (&host, Qt::Widget);
  host.show ();
  showDialog (dialog, {827, 705});
  auto const preferred_size = SettingsDialogLayout::preferredWindowSize (dialog, ui);
  auto const least_width = SettingsDialogLayout::leastWindowWidth (dialog);
  // with narrow fonts a page that has one arrangement only may be the widest one: then the
  // window cannot become narrower than designed
  QVERIFY2 (least_width <= preferred_size.width (),
            qPrintable (QString {"least %1 preferred %2"}.arg (least_width).arg (preferred_size.width ())));
  QVERIFY (SettingsDialogLayout::arrangements (ui.general_tab) == 3);
  QCOMPARE (SettingsDialogLayout::arrangements (ui.audio_tab), 1);

  // as designed at the preferred size
  showDialog (dialog, preferred_size);
  QHash<QWidget *, QList<QWidget *>> designed_widgets;
  QHash<QWidget *, QList<QRect>> designed_places;
  QHash<QWidget *, int> designed_width;
  for (auto * page : scrollablePages (ui))
    {
      ui.configuration_tabs->setCurrentWidget (page);
      settleLayouts ();
      auto * scroll_area = SettingsDialogLayout::pageScrollArea (page);
      QCOMPARE (SettingsDialogLayout::arrangement (page), 0);
      designed_widgets[page] = laidOut (scroll_area);
      designed_places[page] = placesOf (designed_widgets[page], scroll_area->widget ());
      designed_width[page] = scroll_area->widget ()->minimumSizeHint ().width ();
    }
  auto const general_stops = QList<QWidget *> {
    ui.decodes_from_top_check_box, ui.insert_blank_check_box, ui.cb_detailed_blank_line,
    ui.miles_check_box, ui.cbHighlightDXcall, ui.font_push_button,
    ui.TX_messages_check_box, ui.cbHighlightDXgrid, ui.decoded_text_font_push_button,
    ui.DXCC_check_box, ui.ppfx_check_box, ui.show_country_names_check_box,
    ui.language_combo_box, ui.monitor_off_check_box, ui.tune_watchdog_check_box,
    ui.tune_watchdog_spin_box, ui.tx_watchdog_spin_box, ui.cb_Align, ui.align_spin_box,
    ui.align_spin_box2,
  };
  QCOMPARE (SettingsDialogLayout::focusOrder (general_stops), general_stops);

  // a little narrower than the General page is designed for: two columns
  ui.configuration_tabs->setCurrentWidget (ui.general_tab);
  settleLayouts ();
  auto * general_area = SettingsDialogLayout::pageScrollArea (ui.general_tab);
  auto const chrome = dialog.width () - general_area->viewport ()->width ();
  dialog.resize (designed_width[ui.general_tab] - 12 + chrome, preferred_size.height ());
  settleLayouts ();
  settleLayouts ();
  QVERIFY2 (general_area->horizontalScrollBar ()->maximum () == 0,
            qPrintable (scrollDiagnostics (ui.general_tab, dialog, general_area)));
  QCOMPARE (SettingsDialogLayout::arrangement (ui.general_tab), 1);
  QCOMPARE (laidOut (general_area), designed_widgets[ui.general_tab]);
  QVERIFY (general_area->widget ()->minimumSizeHint ().width ()
           < designed_width[ui.general_tab] - 100);
  // the controls of a unit stay on one line, and the focus goes along the rows
  QCOMPARE (geometryIn (ui.language_label, general_area->widget ()).center ().y () / 4,
            geometryIn (ui.language_combo_box, general_area->widget ()).center ().y () / 4);
  QVERIFY (geometryIn (ui.align_spin_box, general_area->widget ()).left ()
           > geometryIn (ui.cb_Align, general_area->widget ()).right ());
  QVERIFY (qAbs (geometryIn (ui.align_spin_box, general_area->widget ()).center ().y ()
                 - geometryIn (ui.cb_Align, general_area->widget ()).center ().y ()) <= 4);
  QVERIFY (qAbs (geometryIn (ui.tx_watchdog_spin_box, general_area->widget ()).center ().y ()
                 - geometryIn (ui.label_10, general_area->widget ()).center ().y ()) <= 4);
  auto const narrow_stops = SettingsDialogLayout::focusOrder (general_stops);
  {
    auto sorted_designed = general_stops;
    auto sorted_narrow = narrow_stops;
    std::sort (sorted_designed.begin (), sorted_designed.end ());
    std::sort (sorted_narrow.begin (), sorted_narrow.end ());
    QCOMPARE (sorted_narrow, sorted_designed);
  }
  for (int index = 1; index < 12; ++index)      // the twelve units of the Display grid
    {
      auto const before = geometryIn (narrow_stops[index - 1], general_area->widget ());
      auto const after = geometryIn (narrow_stops[index], general_area->widget ());
      QVERIFY2 (after.center ().y () > before.center ().y () + 8
                || (qAbs (after.center ().y () - before.center ().y ()) <= 8
                    && after.left () > before.left ()),
                qPrintable (QString {"%1 after %2"}.arg (narrow_stops[index]->objectName (),
                                                         narrow_stops[index - 1]->objectName ())));
    }

  // as narrow as the window may become: no page is moved sideways, nothing is lost
  dialog.resize (least_width, preferred_size.height ());
  settleLayouts ();
  for (auto * page : scrollablePages (ui))
    {
      ui.configuration_tabs->setCurrentWidget (page);
      settleLayouts ();
      settleLayouts ();
      auto * scroll_area = SettingsDialogLayout::pageScrollArea (page);
      QVERIFY2 (scroll_area->horizontalScrollBar ()->maximum () == 0,
                qPrintable (scrollDiagnostics (page, dialog, scroll_area)));
      QCOMPARE (laidOut (scroll_area), designed_widgets[page]);
      QVERIFY (scroll_area->widget ()->minimumSizeHint ().width ()
               <= scroll_area->viewport ()->width ());
    }
  // with narrow fonts the General page as designed may still fit into the narrowest window
  if (general_area->viewport ()->width () < designed_width[ui.general_tab])
    QVERIFY (SettingsDialogLayout::arrangement (ui.general_tab) >= 1);

  // and back: every page exactly as designed
  dialog.resize (preferred_size);
  settleLayouts ();
  for (auto * page : scrollablePages (ui))
    {
      ui.configuration_tabs->setCurrentWidget (page);
      settleLayouts ();
      settleLayouts ();
      auto * scroll_area = SettingsDialogLayout::pageScrollArea (page);
      QCOMPARE (SettingsDialogLayout::arrangement (page), 0);
      QCOMPARE (laidOut (scroll_area), designed_widgets[page]);
      QCOMPARE (placesOf (designed_widgets[page], scroll_area->widget ()), designed_places[page]);
      QCOMPARE (scroll_area->widget ()->minimumSizeHint ().width (), designed_width[page]);
    }
  QCOMPARE (SettingsDialogLayout::focusOrder (general_stops), general_stops);
}

void TestConfigurationDialogLayout::keyboardFocusRevealsOffscreenControls ()
{
  DialogFixture fixture;
  auto& dialog = fixture.dialog;
  auto& ui = fixture.ui;
  auto const focus_diagnostics = [&] (QWidget const * target) {
    auto const name = [] (QWidget const * widget) {
      return widget ? QString {"%1:%2"}.arg (widget->metaObject ()->className (), widget->objectName ())
                    : QStringLiteral ("none");
    };
    return QString {"page=%1 activeWindow=%2 dialogActive=%3 exposed=%4 target=%5 "
                    "visible=%6 enabled=%7 focusPolicy=%8 focusProxy=%9 focusWidget=%10"}
      .arg (ui.configuration_tabs->currentWidget ()->objectName (), name (QApplication::activeWindow ()))
      .arg (dialog.isActiveWindow ())
      .arg (dialog.windowHandle () && dialog.windowHandle ()->isExposed ())
      .arg (name (target)).arg (target->isVisible ()).arg (target->isEnabled ())
      .arg (int (target->focusPolicy ())).arg (name (target->focusProxy ()), name (QApplication::focusWidget ()));
  };
  auto const prepare_focus = [&] (QWidget const * target) {
    dialog.raise ();
    dialog.activateWindow ();
    return QTest::qWaitFor ([&] {
      return dialog.isActiveWindow () && target->isVisible () && target->isEnabled ();
    }, 10000);
  };
  ui.configuration_tabs->setCurrentWidget (ui.advanced_tab);
  showDialog (dialog, {620, 360});

  auto * advanced_scroll_area = SettingsDialogLayout::pageScrollArea (ui.advanced_tab);
  auto * vertical_scroll_bar = advanced_scroll_area->verticalScrollBar ();
  QVERIFY (vertical_scroll_bar->maximum () > 0);
  vertical_scroll_bar->setValue (vertical_scroll_bar->minimum ());
  advanced_scroll_area->horizontalScrollBar ()->setValue (
    advanced_scroll_area->horizontalScrollBar ()->minimum ());
  settleLayouts ();

  QVERIFY (!isFullyVisible (ui.pbTestCloudlog, advanced_scroll_area));
  auto const button_box_geometry = geometryIn (ui.configuration_dialog_button_box, &dialog);
  QVERIFY2 (prepare_focus (ui.pbTestCloudlog), qPrintable (focus_diagnostics (ui.pbTestCloudlog)));
  ui.pbTestCloudlog->setFocus (Qt::TabFocusReason);

  QTRY_VERIFY2_WITH_TIMEOUT (QApplication::focusWidget () == ui.pbTestCloudlog,
                            qPrintable (focus_diagnostics (ui.pbTestCloudlog)), 10000);
  QTRY_VERIFY (vertical_scroll_bar->value () > vertical_scroll_bar->minimum ());
  QTRY_VERIFY (isFullyVisible (ui.pbTestCloudlog, advanced_scroll_area));
  QCOMPARE (geometryIn (ui.configuration_dialog_button_box, &dialog), button_box_geometry);

  ui.configuration_tabs->setCurrentWidget (ui.filters_tab);
  dialog.resize ({420, 480});
  settleLayouts ();
  auto * filters_scroll_area = SettingsDialogLayout::pageScrollArea (ui.filters_tab);
  auto * horizontal_scroll_bar = filters_scroll_area->horizontalScrollBar ();
  QVERIFY (horizontal_scroll_bar->maximum () > 0);
  auto * ok = ui.configuration_dialog_button_box->button (QDialogButtonBox::Ok);
  QVERIFY2 (prepare_focus (ok), qPrintable (focus_diagnostics (ok)));
  ok->setFocus (Qt::TabFocusReason);
  QTRY_VERIFY2_WITH_TIMEOUT (QApplication::focusWidget () == ok,
                            qPrintable (focus_diagnostics (ok)), 10000);
  horizontal_scroll_bar->setValue (horizontal_scroll_bar->maximum ());
  filters_scroll_area->verticalScrollBar ()->setValue (
    filters_scroll_area->verticalScrollBar ()->minimum ());
  settleLayouts ();
  auto const filters_button_box_geometry = geometryIn (
    ui.configuration_dialog_button_box, &dialog);

  auto * left_side_control = ui.Territory1;
  auto const initial_horizontal_position = horizontal_scroll_bar->value ();
  QVERIFY (!isFullyVisible (left_side_control, filters_scroll_area));
  QVERIFY2 (prepare_focus (left_side_control), qPrintable (focus_diagnostics (left_side_control)));
  left_side_control->setFocus (Qt::TabFocusReason);
  QTRY_VERIFY2_WITH_TIMEOUT (QApplication::focusWidget () == left_side_control,
                            qPrintable (focus_diagnostics (left_side_control)), 10000);
  QTRY_VERIFY (horizontal_scroll_bar->value () < initial_horizontal_position);
  QTRY_VERIFY (isFullyVisible (left_side_control, filters_scroll_area));
  QCOMPARE (geometryIn (ui.configuration_dialog_button_box, &dialog),
            filters_button_box_geometry);

  ui.configuration_tabs->setCurrentWidget (ui.colors_tab);
  settleLayouts ();
  auto * colors_scroll_area = SettingsDialogLayout::pageScrollArea (ui.colors_tab);
  QVERIFY2 (prepare_focus (ui.move_highlighting_up_push_button),
            qPrintable (focus_diagnostics (ui.move_highlighting_up_push_button)));
  ui.move_highlighting_up_push_button->setFocus (Qt::TabFocusReason);
  QTRY_VERIFY2_WITH_TIMEOUT (QApplication::focusWidget () == ui.move_highlighting_up_push_button,
                            qPrintable (focus_diagnostics (ui.move_highlighting_up_push_button)), 10000);
  QTRY_VERIFY (isFullyVisible (ui.move_highlighting_up_push_button, colors_scroll_area));
  QCOMPARE (ui.move_highlighting_up_push_button->nextInFocusChain (),
            ui.move_highlighting_down_push_button);
  QCOMPARE (ui.move_highlighting_down_push_button->previousInFocusChain (),
            ui.move_highlighting_up_push_button);
  QVERIFY2 (prepare_focus (ui.move_highlighting_down_push_button),
            qPrintable (focus_diagnostics (ui.move_highlighting_down_push_button)));
  ui.move_highlighting_down_push_button->setFocus (Qt::TabFocusReason);
  QTRY_VERIFY2_WITH_TIMEOUT (QApplication::focusWidget () == ui.move_highlighting_down_push_button,
                            qPrintable (focus_diagnostics (ui.move_highlighting_down_push_button)), 10000);
  QTRY_VERIFY (isFullyVisible (ui.move_highlighting_down_push_button, colors_scroll_area));
}

void TestConfigurationDialogLayout::wheelEventsScrollThePage ()
{
  DialogFixture fixture;
  auto& dialog = fixture.dialog;
  auto& ui = fixture.ui;
  ui.configuration_tabs->setCurrentWidget (ui.advanced_tab);
  showDialog (dialog, {620, 360});

  auto * scroll_area = SettingsDialogLayout::pageScrollArea (ui.advanced_tab);
  auto * scroll_bar = scroll_area->verticalScrollBar ();
  QVERIFY (scroll_bar->maximum () > 0);
  auto const button_box_geometry = geometryIn (ui.configuration_dialog_button_box, &dialog);

  scroll_bar->setValue (scroll_bar->minimum ());
  sendWheelEvent (scroll_area->viewport (), {0, -120});
  QVERIFY (scroll_bar->value () > scroll_bar->minimum ());
  QCOMPARE (geometryIn (ui.configuration_dialog_button_box, &dialog), button_box_geometry);

}

void TestConfigurationDialogLayout::colorsPageOwnsVerticalScrolling ()
{
  DialogFixture fixture;
  auto& dialog = fixture.dialog;
  auto& ui = fixture.ui;
  ui.configuration_tabs->setCurrentWidget (ui.colors_tab);
  showDialog (dialog, {620, 360});

  auto * page_scroll_area = SettingsDialogLayout::pageScrollArea (ui.colors_tab);
  auto * page_scroll_bar = page_scroll_area->verticalScrollBar ();
  QCOMPARE (ui.highlighting_list_view->model ()->rowCount (), 18);        // the highlight rules of DecodeHighlightingModel
  QCOMPARE (ui.highlighting_list_view->verticalScrollBarPolicy (), Qt::ScrollBarAlwaysOff);
  QCOMPARE (ui.highlighting_list_view->verticalScrollBar ()->maximum (), 0);
  QVERIFY (page_scroll_bar->maximum () > 0);

  page_scroll_bar->setValue (page_scroll_bar->minimum ());
  sendWheelEvent (ui.highlighting_list_view->viewport (), {0, -120});
  QVERIFY (page_scroll_bar->value () > page_scroll_bar->minimum ());
  QCOMPARE (ui.highlighting_list_view->verticalScrollBar ()->value (), 0);
}

QTEST_MAIN (TestConfigurationDialogLayout)

#include "test_configuration_dialog_layout.moc"
