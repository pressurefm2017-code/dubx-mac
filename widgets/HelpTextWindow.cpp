#include "HelpTextWindow.hpp"

#include <QApplication>
#include <QScrollArea>
#include <QScrollBar>
#include <QString>
#include <QStyle>
#include <QPalette>
#include <QVBoxLayout>

#include "qt_helpers.hpp"

#include "moc_HelpTextWindow.cpp"

// The text sits in a scroll area inside the window: on a screen that cannot hold all of it
// (the list of keyboard shortcuts at 125 or 150 %) the window fits the screen and the text
// scrolls, where it used to be cut off at the bottom of the screen.
HelpTextWindow::HelpTextWindow (QString const& title, QString const& text, QFont const& font, QWidget * parent)
  : QLabel {parent, Qt::WindowCloseButtonHint | Qt::WindowMinimizeButtonHint}
{
  setWindowTitle(QApplication::applicationName () + " - " + title);
  setBackgroundRole (QPalette::Base);
  setAutoFillBackground (true);
  setStyleSheet (font_as_stylesheet (font));

  auto * content = new QLabel {text};
  content->setObjectName ("help_text");
  content->setMargin (10);
  content->setAlignment (Qt::AlignLeft | Qt::AlignTop);
  content->setTextInteractionFlags (Qt::TextSelectableByMouse);
  content->setAutoFillBackground (false);

  auto * area = new QScrollArea {this};
  area->setObjectName ("help_text_scroll_area");
  area->setFrameShape (QFrame::NoFrame);
  area->setWidgetResizable (true);
  area->setWidget (content);
  area->viewport ()->setAutoFillBackground (false);

  auto * layout = new QVBoxLayout {this};
  layout->setContentsMargins (0, 0, 0, 0);
  layout->addWidget (area);

  // all of the text when the screen has the room (the window is fitted to the screen when
  // it is shown); the width leaves room for the scroll bar a low screen needs
  content->ensurePolished ();
  resize (content->sizeHint ()
          + QSize {style ()->pixelMetric (QStyle::PM_ScrollBarExtent, nullptr, this) + 2, 2});
}
