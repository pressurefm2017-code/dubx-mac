#ifndef SETTINGS_DIALOG_LAYOUT_HPP_
#define SETTINGS_DIALOG_LAYOUT_HPP_

#include <QList>
#include <QMargins>
#include <QSize>

class QScrollArea;
class QDialog;
class QWidget;

namespace Ui
{
  class configuration_dialog;
}

namespace SettingsDialogLayout
{
  void install (Ui::configuration_dialog const& ui);
  QScrollArea * pageScrollArea (QWidget * page);
  // the size for the pages as they are designed (three columns of check boxes ...)
  QSize preferredWindowSize (QDialog& dialog, Ui::configuration_dialog const& ui);
  QSize boundedWindowSize (QSize requested, QSize available, QMargins frame_margins);

  // Narrow windows: a page that is narrower than its design needs takes a narrower
  // arrangement (0 is the design, arrangements (page) - 1 the narrowest), so that it never
  // has to be moved sideways.  leastWindowWidth() is the width at which every page still
  // shows the whole of its narrowest arrangement; it is known after preferredWindowSize().
  // focusOrder() puts the Tab stops of a page into the order of the arrangement in force.
  int leastWindowWidth (QDialog const& dialog);
  int arrangement (QWidget * page);
  int arrangements (QWidget * page);
  QList<QWidget *> focusOrder (QList<QWidget *> const& stops);
}

#endif
