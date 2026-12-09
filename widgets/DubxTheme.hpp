// -*- Mode: C++ -*-
#ifndef DUBX_THEME_HPP_
#define DUBX_THEME_HPP_

// DUBX look: a modern dark or light theme drawn by a Fusion-based style, or the classic
// WSJT-X look.  The program's own code still asks for colours the old way (style sheets with
// pure #00ff00, #ff0000 ...); setSheet() translates those into the theme's colours, so the
// meaning of every state survives and nothing had to be rewritten at the call sites.

#include <QColor>
#include <QFont>
#include <QString>

class QApplication;
class QWidget;
class QSettings;

namespace DubxTheme
{
  enum class Look {Classic, Dark, Light};

  // Settings keys (in the [Common] group of the main settings file).
  QString const& lookKey ();          // "DubxLook": "classic" | "dark" | "light"
  QString const& animationsKey ();    // "DubxAnimations": bool
  QString const& waterfallKey ();     // "DubxWaterfall": "top" | "bottom" | "window"

  Look look ();
  bool modern ();                     // Dark or Light
  bool dark ();                       // the colours are dark (Dark, or Classic with the dark style)
  Look lookFromString (QString const&);
  QString lookToString (Look);
  bool animations ();                 // on, and not switched off by the system (remote desktop)
  void setAnimations (bool);

  struct Colors
  {
    QColor bg;          // window ground
    QColor panel;       // cards
    QColor raised;      // buttons, fields
    QColor raisedHover;
    QColor border;
    QColor borderStrong;
    QColor text;
    QColor muted;
    QColor faint;
    QColor rx;          // receive, Rx frequency
    QColor tx;          // transmit, Tx frequency
    QColor ok;          // monitor on, CQ
    QColor warn;
    QColor info;
    QColor spectrumBg0; // spectrum panel gradient, top and bottom
    QColor spectrumBg1;
    QColor grid;
    // texts: every one of these reads at 4.5:1 or better on bg, panel and raised
    QColor disabled;    // the text of a disabled control: 3.5 .. 4.4:1, legible and plainly off
    QColor rxText;      // the accents as text (the dial frequency, links, "next" marks)
    QColor txText;
    QColor okText;
    QColor warnText;
  };
  Colors const& colors ();
  Colors const& colorsFor (Look);     // Dark and Light; Classic has no colours of its own and gets Dark

  // Called once before the main window exists, and again whenever the look changes.
  void install (QApplication&, Look, QFont const&);
  // The application style sheet of the modern looks (the classic look keeps its own).
  QString modernStyleSheet (QFont const&);
  QFont monoFont (int pointSize = 0);

  // WCAG 2 contrast ratio of two opaque colours, 1 .. 21.
  qreal contrast (QColor const&, QColor const&);
  // The foreground moved towards white or black (whichever serves) just far enough for
  // the ratio against both grounds; returned as it is when it already reads.
  QColor legible (QColor const& foreground, QColor const& ground, QColor const& ground2, qreal ratio = 4.5);
  inline QColor legible (QColor const& foreground, QColor const& ground, qreal ratio = 4.5)
  {
    return legible (foreground, ground, ground, ratio);
  }
  // A font scaled by factor, whether its size is set in points or in pixels
  // (QFont::pointSizeF () is -1 for a pixel-sized font); never below minimumPointSize.
  QFont scaledFont (QFont const&, qreal factor, qreal minimumPointSize = 6.);

  // The theme's equivalent of a legacy colour.
  QColor tintFor (QColor const& legacy);
  QColor tintBackground (QColor const& accent, bool strong = false);
  QColor tintText (QColor const& accent);
  QColor tintBorder (QColor const& accent);

  // Use in place of QWidget::setStyleSheet for state colours.  The classic look gets the
  // sheet as it is; the modern looks get it translated.  Setting the same sheet again is free.
  void setSheet (QWidget *, QString const& legacy);
  inline void setSheet (QWidget& w, QString const& legacy) {setSheet (&w, legacy);}
  // Re-translate every sheet set so far (after a change of look).
  void refreshSheets (QWidget * root);
  // Translate the sheets a .ui file put on widgets under root (done once per widget).
  void adoptDesignerSheets (QWidget * root);
}

#endif
