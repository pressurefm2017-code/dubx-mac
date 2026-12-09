// -*- Mode: C++ -*-
#ifndef DUBX_DIALOG_FIT_HPP_
#define DUBX_DIALOG_FIT_HPP_

// Every dialog and secondary window fits the screen it is shown on, in every look.
//
// install() puts one filter on the application.  When a top-level dialog or tool window is
// shown, fit() runs on it:
//  - controls whose fixed or maximum width is smaller than their text get the room the text
//    needs (buttons, check boxes, labels, group boxes, spin boxes, combo boxes), combo box
//    lists are as wide as their longest item, table header sections as wide as their titles;
//  - a window whose content cannot fit the available screen area gets that content inside a
//    scroll area (tab pages one by one first, then the whole content with the row of
//    OK / Cancel buttons kept outside, always reachable);
//  - the window, also a remembered geometry, is kept inside the available screen area.
// The main window, pop-ups, menus and Qt's own standard dialogs are left alone.
//
// audit() looks for what must never be seen: text wider than its widget, widgets that cover
// one another, widgets that stick out of their parent, a page of controls that has to be
// scrolled sideways.  With DUBX_DIALOG_AUDIT=<directory>
// in the environment the program audits every window it shows (every tab page of it), writes
// the findings to <directory>/audit_<tag>.txt and a picture of each window next to it;
// DUBX_DIALOG_AUDIT_ACTIONS=<names separated by commas> opens the windows of the main
// window's actions one after the other ("button:<objectName>" presses a button instead) and
// quits when done, DUBX_DIALOG_AUDIT_TAG names the run, DUBX_DIALOG_AUDIT_CHILDREN=1 also
// shows the dialogs a window keeps for later (add a frequency ...), DUBX_DIALOG_AUDIT_STEP_MS
// is the time given to each action.  DUBX_DIALOG_FIT=0 switches the fitting off (the audit
// then shows the windows as they would be without it).

#include <QString>
#include <QVector>

class QApplication;
class QScrollArea;
class QWidget;

namespace DubxDialogFit
{
  void install (QApplication&);         // once is enough, more is harmless

  void fit (QWidget * window);          // what the filter does when a window is shown
  bool clampToScreen (QWidget * window);// true when the window was moved or resized
  bool clamp (QWidget * window, bool placed); // placed: its position may be corrected too
  QScrollArea * scrollAreaOf (QWidget * host); // the scroll area fit() gave host, if any

  struct Finding
  {
    QString kind;       // "clipped", "tight", "overlap", "outside", "sideways"
    QString widget;     // names from the window down to the widget
    QString detail;
  };
  QVector<Finding> audit (QWidget * window);
}

#endif
