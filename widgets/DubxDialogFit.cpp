#include "DubxDialogFit.hpp"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractScrollArea>
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFontDialog>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHash>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QPixmap>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSlider>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyle>
#include <QStyleOptionComboBox>
#include <QTabBar>
#include <QTabWidget>
#include <QTextStream>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

namespace
{
  char const done_marker[] = "dubxDialogFitDone";
  char const scroll_marker[] = "dubxDialogFitScrollArea";
  char const skip_marker[] = "dubxDialogFitSkip";          // set it on a window to opt out

  // A scroll area that asks for the size of what it shows (QScrollArea asks for no more than
  // 36 x 24 text lines), so a dialog still opens at its natural size when the screen has room.
  class FitScrollArea final
    : public QScrollArea
  {
  public:
    explicit FitScrollArea (QWidget * parent)
      : QScrollArea {parent}
    {
    }

    QSize sizeHint () const override
    {
      auto const f = 2 * frameWidth ();
      QSize s {f, f};
      if (auto * w = widget ()) s += w->sizeHint ().expandedTo (w->minimumSize ());
      // room for the vertical bar: content that is too tall must not scroll sideways as well
      s.rwidth () += style ()->pixelMetric (QStyle::PM_ScrollBarExtent, nullptr, this);
      return s;
    }

    QSize minimumSizeHint () const override
    {
      auto const h = fontMetrics ().height ();
      return {10 * h, 5 * h};
    }
  };

  bool standardDialog (QWidget const * w)
  {
    return qobject_cast<QMessageBox const *> (w) || qobject_cast<QFileDialog const *> (w)
      || qobject_cast<QColorDialog const *> (w) || qobject_cast<QFontDialog const *> (w)
      || qobject_cast<QInputDialog const *> (w) || qobject_cast<QProgressDialog const *> (w);
  }

  // The windows this module looks after.
  bool eligible (QWidget const * w)
  {
    if (!w || !w->isWindow ()) return false;
    auto const type = w->windowType ();
    if (type != Qt::Dialog && type != Qt::Window && type != Qt::Tool) return false;
    if (qobject_cast<QMainWindow const *> (w) || qobject_cast<QDockWidget const *> (w)) return false;
    if (w->property (skip_marker).toBool ()) return false;
    if (w->testAttribute (Qt::WA_DontShowOnScreen)) return false;
    return true;
  }

  // The waterfall window arranges its controls with its own code: its content is never put
  // into a scroll area.
  bool ownLayout (QWidget const * w)
  {
    return w->inherits ("WideGraph");
  }

  QScreen * screenOf (QWidget const * w)
  {
    if (w->testAttribute (Qt::WA_Moved))
      {
        if (auto * s = QGuiApplication::screenAt (w->geometry ().center ())) return s;
      }
    if (auto * s = w->screen ()) return s;
    return QGuiApplication::primaryScreen ();
  }

  // Title bar and borders.  Unknown until the window manager has framed the window, so the
  // usual sizes are assumed until then.
  QSize frameAllowance (QWidget const * w)
  {
    if (auto * h = w->windowHandle ())
      {
        auto const m = h->frameMargins ();
        if (!m.isNull ()) return {m.left () + m.right (), m.top () + m.bottom ()};
      }
    auto const title = qMax (w->style ()->pixelMetric (QStyle::PM_TitleBarHeight, nullptr, w),
                             w->fontMetrics ().height () + 14);
    return {8, title + 8};
  }

  QSize roomFor (QWidget const * w)
  {
    auto * s = screenOf (w);
    if (!s) return {QWIDGETSIZE_MAX, QWIDGETSIZE_MAX};
    auto const avail = s->availableGeometry ().size ();
    auto const frame = frameAllowance (w);
    return {qMax (240, avail.width () - frame.width ()), qMax (160, avail.height () - frame.height ())};
  }

  int textWidth (QFontMetrics const& fm, QString text, bool mnemonics = true)
  {
    if (mnemonics)
      {
        text.replace (QStringLiteral ("&&"), QStringLiteral ("\x01"));
        text.remove (QLatin1Char {'&'});
        text.replace (QLatin1Char {'\x01'}, QLatin1Char {'&'});
      }
    int width = 0;
    for (auto const& line : text.split (QLatin1Char {'\n'}))
      {
        width = qMax (width, fm.horizontalAdvance (line));
      }
    return width;
  }

  // Give a control the width its text needs when a fixed or maximum width from a .ui file
  // (measured for English) is smaller.
  void roomForText (QWidget * w, int need)
  {
    if (need <= 0) return;
    if (w->maximumWidth () < need) w->setMaximumWidth (need);
    if (w->minimumWidth () > 0 && w->minimumWidth () < need) w->setMinimumWidth (need);
  }

  void fixControls (QWidget * window, QSize const& room)
  {
    if (!ownLayout (window))
      {
        // a slider squeezed to the width of its handle cannot be used
        for (auto * slider : window->findChildren<QSlider *> ())
          {
            auto const length = qMax (80, 5 * slider->fontMetrics ().height ());
            if (slider->orientation () == Qt::Horizontal)
              {
                if (slider->minimumWidth () == 0 && slider->maximumWidth () >= length) slider->setMinimumWidth (length);
              }
            else if (slider->minimumHeight () == 0 && slider->maximumHeight () >= length)
              {
                slider->setMinimumHeight (length);
              }
          }
      }
    for (auto * b : window->findChildren<QAbstractButton *> ())
      {
        if (b->text ().isEmpty ()) continue;
        if (auto * tool = qobject_cast<QToolButton *> (b))
          {
            if (tool->toolButtonStyle () == Qt::ToolButtonIconOnly && !tool->icon ().isNull ()) continue;
          }
        roomForText (b, b->sizeHint ().width ());
      }
    for (auto * l : window->findChildren<QLabel *> ())
      {
        if (l->text ().isEmpty () || l->wordWrap ()) continue;
        if (l->sizePolicy ().horizontalPolicy () == QSizePolicy::Ignored) continue;
        auto const need = l->sizeHint ().width ();
        if (need <= room.width () * 2 / 3) roomForText (l, need);   // not a path or a long status text
      }
    for (auto * g : window->findChildren<QGroupBox *> ())
      {
        if (!g->title ().isEmpty ()) roomForText (g, g->minimumSizeHint ().width ());
      }
    for (auto * s : window->findChildren<QAbstractSpinBox *> ())
      {
        roomForText (s, s->sizeHint ().width ());
      }
    for (auto * c : window->findChildren<QComboBox *> ())
      {
        // the list is as wide as its longest item, whatever the width of the box
        auto * view = c->view ();
        if (!view || !c->count () || c->count () > 500) continue;
        view->ensurePolished ();
        auto need = view->sizeHintForColumn (c->modelColumn ());
        if (need <= 0) continue;
        need += 2 * view->frameWidth () + 8;
        if (c->count () > c->maxVisibleItems ())
          {
            need += c->style ()->pixelMetric (QStyle::PM_ScrollBarExtent, nullptr, c);
          }
        need = qMin (need, room.width ());
        if (need > view->minimumWidth () && need > c->width ()) view->setMinimumWidth (need);
      }
    for (auto * h : window->findChildren<QHeaderView *> ())
      {
        if (h->orientation () != Qt::Horizontal || !h->model () || h->isHidden ()) continue;
        for (int i = 0; i < h->count (); ++i)
          {
            if (h->isSectionHidden (i) || h->sectionSize (i) <= 0) continue;
            auto const mode = h->sectionResizeMode (i);
            if (mode != QHeaderView::Interactive && mode != QHeaderView::Fixed) continue;
            auto const need = h->sectionSizeHint (i);
            if (h->sectionSize (i) < need) h->resizeSection (i, need);
          }
      }
  }

  bool buttonRow (QLayoutItem * item)
  {
    if (auto * w = item->widget ()) return qobject_cast<QDialogButtonBox *> (w);
    if (auto * l = item->layout ())
      {
        bool buttons = false;
        for (int i = 0; i < l->count (); ++i)
          {
            auto * child = l->itemAt (i);
            if (child->spacerItem ()) continue;
            auto * w = child->widget ();
            if (!w || !(qobject_cast<QPushButton *> (w) || qobject_cast<QDialogButtonBox *> (w))) return false;
            buttons = true;
          }
        return buttons;
      }
    return false;
  }

  // Put what host shows into a scroll area.  host keeps its identity (and its place in a tab
  // widget); its layout moves to a content widget inside the scroll area.  Nothing leaves
  // the window, so the tab order stays as it was.
  QScrollArea * wrap (QWidget * host, bool keepButtons)
  {
    if (auto * have = DubxDialogFit::scrollAreaOf (host)) return have;
    auto * old = host->layout ();
    if (!old || !old->count ()) return nullptr;

    // the row of OK / Cancel at the bottom stays where it is, always reachable
    QLayoutItem * tail = nullptr;
    auto const margins = old->contentsMargins ();
    auto const spacing = qMax (0, old->spacing ());
    if (keepButtons && old->count () > 1)
      {
        int lowest = -1;
        for (int i = 0; i < old->count (); ++i)
          {
            if (old->itemAt (i)->isEmpty ()) continue;    // springs and hidden widgets take no place
            if (lowest < 0 || old->itemAt (i)->geometry ().top () > old->itemAt (lowest)->geometry ().top ())
              {
                lowest = i;
              }
          }
        bool alone = true;
        for (int i = 0; i < old->count () && lowest >= 0; ++i)
          {
            if (i != lowest && !old->itemAt (i)->isEmpty ()
                && old->itemAt (i)->geometry ().bottom () > old->itemAt (lowest)->geometry ().top ())
              {
                alone = false;
              }
          }
        if (lowest >= 0 && alone && buttonRow (old->itemAt (lowest))) tail = old->takeAt (lowest);
      }

    auto * content = new QWidget {host};
    content->setObjectName (host->objectName () + QStringLiteral ("_fit_content"));
    content->setFocusPolicy (Qt::NoFocus);
    content->setAutoFillBackground (false);
    content->setLayout (old);         // takes the layout and re-parents the widgets it manages

    auto * area = new FitScrollArea {host};
    area->setObjectName (host->objectName () + QStringLiteral ("_fit_scroll_area"));
    area->setProperty (scroll_marker, true);
    area->setFrameShape (QFrame::NoFrame);
    area->setFocusPolicy (Qt::NoFocus);
    area->setWidgetResizable (true);
    area->setWidget (content);
    area->viewport ()->setAutoFillBackground (false);
    area->horizontalScrollBar ()->setFocusPolicy (Qt::NoFocus);
    area->verticalScrollBar ()->setFocusPolicy (Qt::NoFocus);

    // the control the keyboard reaches is always in view
    QObject::connect (qApp, &QApplication::focusChanged, area, [area, content] (QWidget *, QWidget * now) {
        if (now && content->isAncestorOf (now))
          {
            auto const margin = qMax (4, area->fontMetrics ().height () / 2);
            area->ensureWidgetVisible (now, margin, margin);
          }
      });

    auto * outer = new QVBoxLayout {host};
    outer->setContentsMargins (0, 0, 0, 0);
    outer->setSpacing (0);
    outer->addWidget (area, 1);
    // a child added to a window that is already being shown stays hidden until the event
    // loop runs, and a hidden widget counts for nothing in the size its window asks for
    area->show ();
    if (tail)
      {
        auto * row = new QVBoxLayout;
        row->setContentsMargins (margins.left (), spacing, margins.right (), margins.bottom ());
        if (auto * w = tail->widget ())
          {
            row->addWidget (w);
            delete tail;
          }
        else if (auto * l = tail->layout ())
          {
            row->addLayout (l);       // the layout is its own item
          }
        outer->addLayout (row);
        // the buttons took the bottom margin with them
        old->setContentsMargins (margins.left (), margins.top (), margins.right (), spacing);
      }
    return area;
  }

  // Layouts and the items of a layout remember sizes: after a change deep inside a window
  // everything between it and the window has to forget them.
  void refresh (QWidget * from, QWidget * window)
  {
    for (auto * w = from; w; w = w->parentWidget ())
      {
        if (auto * l = w->layout ()) l->invalidate ();
        w->updateGeometry ();
        if (w == window) break;
      }
  }

  bool tooBig (QWidget * window, QSize const& room)
  {
    auto * l = window->layout ();
    if (!l) return false;
    l->invalidate ();
    l->activate ();
    auto const need = l->totalMinimumSize ();
    return need.width () > room.width () || need.height () > room.height ();
  }

  //
  // audit
  //

  QString nameOf (QWidget const * w)
  {
    auto name = w->objectName ();
    if (name.isEmpty ()) name = QStringLiteral ("<%1>").arg (QString::fromLatin1 (w->metaObject ()->className ()));
    return name;
  }

  QString pathOf (QWidget const * w, QWidget const * window)
  {
    QStringList parts;
    int depth = 0;
    for (auto * p = w; p && depth < 3; p = p->parentWidget (), ++depth)
      {
        if (p->objectName ().startsWith (QLatin1String ("qt_")) && p != w) {--depth; continue;}
        parts.prepend (nameOf (p));
        if (p == window) break;
      }
    return parts.join (QLatin1Char {'/'});
  }

  QString shortText (QString text)
  {
    text.replace (QLatin1Char {'\n'}, QLatin1Char {' '});
    if (text.size () > 48) text = text.left (45) + QStringLiteral ("...");
    return text;
  }

  bool plainContainer (QWidget const * p)
  {
    if (qobject_cast<QAbstractScrollArea const *> (p) || qobject_cast<QTabWidget const *> (p)
        || qobject_cast<QStackedWidget const *> (p) || qobject_cast<QSplitter const *> (p)
        || qobject_cast<QAbstractSpinBox const *> (p) || qobject_cast<QComboBox const *> (p)
        || qobject_cast<QTabBar const *> (p) || qobject_cast<QAbstractSlider const *> (p)
        || qobject_cast<QToolBar const *> (p) || qobject_cast<QStatusBar const *> (p)
        || qobject_cast<QMainWindow const *> (p) || qobject_cast<QDialogButtonBox const *> (p)
        || qobject_cast<QAbstractButton const *> (p) || qobject_cast<QLineEdit const *> (p))
      {
        return false;
      }
    if (p->inherits ("QCalendarWidget") || p->inherits ("QDateTimeEdit")) return false;
    if (p->objectName () == QLatin1String ("qt_scrollarea_viewport")) return false;
    if (auto * pp = p->parentWidget ())
      {
        // the viewports of lists, tables and text edits arrange their own children
        if (qobject_cast<QAbstractItemView const *> (pp) || pp->inherits ("QAbstractItemView")) return false;
        if (qobject_cast<QAbstractScrollArea const *> (pp) && !qobject_cast<QScrollArea const *> (pp)) return false;
      }
    return true;
  }

  void auditText (QWidget * w, QWidget * window, QVector<DubxDialogFit::Finding> * out)
  {
    auto const fm = w->fontMetrics ();
    auto add = [&] (char const * kind, QString const& text, int need, int have) {
      out->append ({QString::fromLatin1 (kind), pathOf (w, window),
                    QStringLiteral ("\"%1\" needs %2 px, has %3 px").arg (shortText (text)).arg (need).arg (have)});
    };
    if (auto * label = qobject_cast<QLabel *> (w))
      {
        if (label->text ().isEmpty ()) return;
        if (label->pixmap (Qt::ReturnByValue).isNull () == false) return;
        if (label->wordWrap ())
          {
            auto const need = label->heightForWidth (label->width ());
            if (need > label->height () + 2) add ("clipped", label->text (), need, label->height ());
          }
        else
          {
            auto const need = label->sizeHint ().width ();
            if (need > label->width () + 1) add ("clipped", label->text (), need, label->width ());
            auto const tall = label->sizeHint ().height ();
            if (tall > label->height () + 3) add ("clipped", label->text () + QStringLiteral (" (height)"), tall, label->height ());
          }
      }
    else if (auto * button = qobject_cast<QAbstractButton *> (w))
      {
        if (button->text ().isEmpty ()) return;
        auto const hint = button->sizeHint ().width ();
        auto const lines = button->text ().count (QLatin1Char {'\n'}) + 1;
        if (lines * fm.height () > w->height () + 1)
          {
            add ("clipped", button->text () + QStringLiteral (" (height)"), lines * fm.height (), w->height ());
          }
        if (qobject_cast<QCheckBox *> (w) || qobject_cast<QRadioButton *> (w))
          {
            if (hint > w->width () + 1) add ("clipped", button->text (), hint, w->width ());
          }
        else
          {
            auto bare = textWidth (fm, button->text ()) + 6;
            if (!button->icon ().isNull ()) bare += button->iconSize ().width () + 4;
            if (bare > w->width ()) add ("clipped", button->text (), bare, w->width ());
            else if (hint > w->width () + 1) add ("tight", button->text (), hint, w->width ());
          }
      }
    else if (auto * group = qobject_cast<QGroupBox *> (w))
      {
        if (group->title ().isEmpty ()) return;
        auto need = textWidth (fm, group->title ()) + 16;
        if (group->isCheckable ()) need += w->style ()->pixelMetric (QStyle::PM_IndicatorWidth, nullptr, w) + 6;
        if (need > w->width ()) add ("clipped", group->title (), need, w->width ());
      }
    else if (auto * tabs = qobject_cast<QTabBar *> (w))
      {
        for (int i = 0; i < tabs->count (); ++i)
          {
            if (!tabs->isTabVisible (i)) continue;
            auto const need = textWidth (fm, tabs->tabText (i)) + 8;
            auto const have = tabs->tabRect (i).width ();
            if (need > have) add ("clipped", tabs->tabText (i), need, have);
          }
      }
    else if (auto * header = qobject_cast<QHeaderView *> (w))
      {
        if (header->orientation () != Qt::Horizontal || !header->model ()) return;
        for (int i = 0; i < header->count (); ++i)
          {
            if (header->isSectionHidden (i) || header->sectionSize (i) <= 0) continue;
            auto const text = header->model ()->headerData (i, Qt::Horizontal).toString ();
            if (text.isEmpty ()) continue;
            auto const need = textWidth (header->fontMetrics (), text, false) + 4;
            if (need > header->sectionSize (i)) add ("clipped", text, need, header->sectionSize (i));
          }
      }
    else if (auto * combo = qobject_cast<QComboBox *> (w))
      {
        if (combo->currentText ().isEmpty () || combo->isEditable ()) return;
        QStyleOptionComboBox option;
        option.initFrom (combo);
        option.editable = false;
        option.subControls = QStyle::SC_All;
        auto const field = combo->style ()->subControlRect (QStyle::CC_ComboBox, &option,
                                                            QStyle::SC_ComboBoxEditField, combo);
        auto need = textWidth (fm, combo->currentText (), false);
        if (!combo->itemIcon (combo->currentIndex ()).isNull ()) need += combo->iconSize ().width () + 4;
        if (need > field.width () + 1) add ("clipped", combo->currentText (), need, field.width ());
      }
    else if (auto * slider = qobject_cast<QSlider *> (w))
      {
        auto const length = slider->orientation () == Qt::Horizontal ? w->width () : w->height ();
        if (length < 48)
          {
            out->append ({QStringLiteral ("tight"), pathOf (w, window),
                          QStringLiteral ("slider only %1 px long").arg (length)});
          }
      }
    else if (auto * spin = qobject_cast<QAbstractSpinBox *> (w))
      {
        if (auto * edit = spin->findChild<QLineEdit *> ())
          {
            auto const need = textWidth (edit->fontMetrics (), edit->displayText (), false) + 2;
            if (need > edit->width ()) add ("clipped", edit->displayText (), need, edit->width ());
          }
      }
  }

  void auditGeometry (QWidget * parent, QWidget * window, QVector<DubxDialogFit::Finding> * out)
  {
    if (!plainContainer (parent)) return;
    QList<QWidget *> children;
    for (auto * child : parent->findChildren<QWidget *> (QString {}, Qt::FindDirectChildrenOnly))
      {
        if (child->isWindow () || !child->isVisibleTo (window) || child->size ().isEmpty ()) continue;
        if (child->inherits ("QSizeGrip") || child->inherits ("QRubberBand") || child->inherits ("QFocusFrame")) continue;
        children.append (child);
      }
    auto const frame = parent->rect ();
    for (auto * child : children)
      {
        auto const g = child->geometry ();
        if (g.left () < frame.left () - 1 || g.top () < frame.top () - 1
            || g.right () > frame.right () + 1 || g.bottom () > frame.bottom () + 1)
          {
            out->append ({QStringLiteral ("outside"), pathOf (child, window),
                          QStringLiteral ("%1,%2 %3x%4 in a parent of %5x%6")
                          .arg (g.x ()).arg (g.y ()).arg (g.width ()).arg (g.height ())
                          .arg (frame.width ()).arg (frame.height ())});
          }
      }
    for (int i = 0; i < children.size (); ++i)
      {
        for (int j = i + 1; j < children.size (); ++j)
          {
            auto const common = children[i]->geometry ().intersected (children[j]->geometry ());
            if (common.width () > 1 && common.height () > 1)
              {
                out->append ({QStringLiteral ("overlap"), pathOf (children[i], window),
                              QStringLiteral ("with %1 by %2x%3 px").arg (nameOf (children[j]))
                              .arg (common.width ()).arg (common.height ())});
              }
          }
      }
  }

  //
  // the environment-driven audit run
  //

  class AuditRun final
    : public QObject
  {
  public:
    AuditRun (QString const& directory, QObject * parent)
      : QObject {parent}
      , directory_ {directory}
      , tag_ {QString::fromLocal8Bit (qgetenv ("DUBX_DIALOG_AUDIT_TAG"))}
      , actions_ {QString::fromLocal8Bit (qgetenv ("DUBX_DIALOG_AUDIT_ACTIONS")).split (QLatin1Char {','}, Qt::SkipEmptyParts)}
    {
      if (tag_.isEmpty ()) tag_ = QStringLiteral ("run");
      QDir {}.mkpath (directory_);
      QFile {reportName ()}.remove ();
    }

    void shown (QWidget * window)
    {
      if (auto * main = qobject_cast<QMainWindow *> (window))
        {
          if (!main_ && !actions_.isEmpty ())
            {
              main_ = main;
              QTimer::singleShot (4000, this, [this] {step ();});
            }
          return;
        }
      if (!eligible (window) || seen_.contains (window)) return;
      ++pending_;
      schedule (window, 700);
    }

  private:
    static int stepDelay ()
    {
      auto const ms = qEnvironmentVariableIntValue ("DUBX_DIALOG_AUDIT_STEP_MS");
      return ms > 0 ? ms : 2000;
    }

    // one window at a time; a window shown while another is examined waits for its turn
    void schedule (QPointer<QWidget> guard, int ms)
    {
      QTimer::singleShot (ms, this, [this, guard] {
          if (busy_)
            {
              schedule (guard, 300);
              return;
            }
          --pending_;
          if (guard && guard->isVisible ()) examine (guard);
        });
    }

    QString reportName () const {return QDir {directory_}.filePath (QStringLiteral ("audit_%1.txt").arg (tag_));}

    void examine (QWidget * window)
    {
      if (seen_.contains (window)) return;
      seen_.insert (window);
      busy_ = true;
      auto name = nameOf (window).remove (QLatin1Char {'<'}).remove (QLatin1Char {'>'});
      // several windows of one class (help texts, message boxes) get a number each
      auto const nth = ++names_[name];
      if (nth > 1) name += QString::number (nth);
      auto * tabs = window->findChild<QTabWidget *> ();
      auto const pages = tabs ? tabs->count () : 1;
      auto const start = tabs ? tabs->currentIndex () : 0;
      for (int page = 0; page < pages; ++page)
        {
          QString suffix;
          if (tabs)
            {
              if (!tabs->isTabEnabled (page) || !tabs->isTabVisible (page)) continue;
              tabs->setCurrentIndex (page);
              suffix = QStringLiteral ("_tab%1").arg (page);
            }
          QCoreApplication::sendPostedEvents ();
          QCoreApplication::processEvents (QEventLoop::ExcludeUserInputEvents, 200);
          QCoreApplication::sendPostedEvents ();
          auto const findings = DubxDialogFit::audit (window);
          auto * screen = screenOf (window);
          auto const avail = screen ? screen->availableGeometry () : QRect {};
          auto const frame = window->frameGeometry ();
          QFile file {reportName ()};
          if (file.open (QIODevice::Append | QIODevice::Text))
            {
              QTextStream out {&file};
              out.setCodec ("UTF-8");
              out << "WINDOW " << name << suffix << " \"" << window->windowTitle () << "\" "
                  << frame.width () << 'x' << frame.height () << " at " << frame.x () << ',' << frame.y ()
                  << " screen " << avail.width () << 'x' << avail.height ()
                  << (avail.isValid () && !avail.contains (frame) ? " OFFSCREEN" : "")
                  << " findings " << findings.size () << '\n';
              for (auto const& f : findings)
                {
                  out << "  " << f.kind << " | " << f.widget << " | " << f.detail << '\n';
                }
            }
          window->grab ().save (QDir {directory_}.filePath (
                                  QStringLiteral ("%1_%2%3.png").arg (tag_, name, suffix)));
        }
      if (tabs) tabs->setCurrentIndex (start);
      busy_ = false;
      // DUBX_DIALOG_AUDIT_CHILDREN: the dialogs a window keeps for later (add a frequency,
      // add a station ...) are shown as well, each is then examined like any other window
      if (qEnvironmentVariableIsSet ("DUBX_DIALOG_AUDIT_CHILDREN"))
        {
          for (auto * child : window->findChildren<QDialog *> ())
            {
              if (!child->isVisible () && !seen_.contains (child) && !standardDialog (child)) child->show ();
            }
        }
    }

    void step ()
    {
      if (busy_ || pending_ > 0)
        {
          QTimer::singleShot (300, this, [this] {step ();});
          return;
        }
      // close what the previous action opened
      if (current_ && current_->isCheckable () && current_->isChecked ()) current_->trigger ();
      current_ = nullptr;
      for (auto * w : QApplication::topLevelWidgets ())
        {
          if (w == main_ || !w->isVisible () || !eligible (w) || baseline_.contains (w)) continue;
          if (auto * dialog = qobject_cast<QDialog *> (w)) dialog->reject ();
          else w->close ();
        }
      if (index_ < 0)
        {
          // what is on the screen from the start (the waterfall window ...) is examined once
          for (auto * w : QApplication::topLevelWidgets ())
            {
              if (w->isVisible () && w != main_) baseline_.insert (w);
            }
        }
      if (++index_ >= actions_.size ())
        {
          QFile file {reportName ()};
          if (file.open (QIODevice::Append | QIODevice::Text)) file.write ("DONE\n");
          QTimer::singleShot (300, qApp, [] {QCoreApplication::exit (0);});
          return;
        }
      auto const name = actions_.at (index_).trimmed ();
      if (name.startsWith (QLatin1String ("button:")))
        {
          if (auto * button = main_->findChild<QAbstractButton *> (name.mid (7)))
            {
              QTimer::singleShot (0, button, [button] {button->click ();});
            }
        }
      else if (auto * action = main_->findChild<QAction *> (name))
        {
          current_ = action;
          QTimer::singleShot (0, action, [action] {action->trigger ();});
        }
      QTimer::singleShot (stepDelay (), this, [this] {step ();});
    }

    QString directory_;
    QString tag_;
    QStringList actions_;
    QPointer<QMainWindow> main_;
    QPointer<QAction> current_;
    QSet<QWidget *> seen_;
    QHash<QString, int> names_;
    QSet<QWidget *> baseline_;
    int index_ {-1};
    int pending_ {0};
    bool busy_ {false};
  };

  class ShowFilter final
    : public QObject
  {
  public:
    explicit ShowFilter (QObject * parent)
      : QObject {parent}
    {
      auto const directory = QString::fromLocal8Bit (qgetenv ("DUBX_DIALOG_AUDIT"));
      if (!directory.isEmpty ()) audit_ = new AuditRun {directory, this};
    }

  protected:
    bool eventFilter (QObject * o, QEvent * e) override
    {
      if (e->type () == QEvent::Show && o->isWidgetType ())
        {
          auto * w = static_cast<QWidget *> (o);
          if (w->isWindow ())
            {
              if (enabled_ && eligible (w))
                {
                  DubxDialogFit::fit (w);
                  // again when the window's own show handler has restored its geometry and
                  // the window manager has framed it
                  QPointer<QWidget> guard {w};
                  QTimer::singleShot (0, w, [guard] {
                      if (guard && guard->isVisible ())
                        {
                          DubxDialogFit::clamp (guard, guard->testAttribute (Qt::WA_Moved)
                                                || qobject_cast<QDialog *> (guard.data ()));
                        }
                    });
                }
              if (audit_) audit_->shown (w);
            }
        }
      return QObject::eventFilter (o, e);
    }

  private:
    AuditRun * audit_ {nullptr};
    bool enabled_ {qgetenv ("DUBX_DIALOG_FIT") != "0"};   // DUBX_DIALOG_FIT=0: audit only
  };
}

void DubxDialogFit::install (QApplication& app)
{
  static QPointer<ShowFilter> filter;
  if (filter) return;
  filter = new ShowFilter {&app};
  app.installEventFilter (filter);
}

QScrollArea * DubxDialogFit::scrollAreaOf (QWidget * host)
{
  if (!host) return nullptr;
  for (auto * area : host->findChildren<QScrollArea *> (QString {}, Qt::FindDirectChildrenOnly))
    {
      if (area->property (scroll_marker).toBool ()) return area;
    }
  return nullptr;
}

void DubxDialogFit::fit (QWidget * window)
{
  if (!eligible (window)) return;
  if (window->windowState () & (Qt::WindowMaximized | Qt::WindowFullScreen)) return;
  auto const room = roomFor (window);
  auto const own = ownLayout (window);
  fixControls (window, room);

  if (!own && !standardDialog (window) && !window->property (done_marker).toBool ())
    {
      // a content that the screen cannot hold scrolls: tab pages first, then all of it
      bool wrapped = false;
      if (tooBig (window, room))
        {
          for (auto * tabs : window->findChildren<QTabWidget *> ())
            {
              for (int i = 0; i < tabs->count (); ++i)
                {
                  auto * page = tabs->widget (i);
                  if (qobject_cast<QScrollArea *> (page) || !page->layout ()) continue;
                  if (!page->findChildren<QScrollArea *> (QString {}, Qt::FindDirectChildrenOnly).isEmpty ()) continue;
                  if (wrap (page, false))
                    {
                      wrapped = true;
                      refresh (page, window);
                    }
                }
            }
          if (tooBig (window, room) && wrap (window, true)) wrapped = true;
        }
      if (wrapped)
        {
          // the old minimum belonged to the old layout; the new layout sets its own
          window->setMinimumSize (0, 0);
          if (auto * l = window->layout ())
            {
              l->invalidate ();
              l->activate ();
            }
          if (!window->testAttribute (Qt::WA_Resized))
            {
              window->resize (window->sizeHint ().boundedTo (room));
              window->setAttribute (Qt::WA_Resized, false);
            }
        }
      if (wrapped) window->setProperty (done_marker, true);
      // a minimum from a .ui file, measured for English, must not let the window squeeze
      // its controls into one another
      if (auto * l = window->layout ())
        {
          auto const need = l->totalMinimumSize ();
          if (window->minimumWidth () < need.width () && need.width () <= room.width ()
              && need.width () <= window->maximumWidth ())
            {
              window->setMinimumWidth (need.width ());
            }
          if (window->minimumHeight () < need.height () && need.height () <= room.height ()
              && need.height () <= window->maximumHeight ())
            {
              window->setMinimumHeight (need.height ());
            }
        }
    }
  clampToScreen (window);
}

bool DubxDialogFit::clampToScreen (QWidget * window)
{
  return clamp (window, window && window->testAttribute (Qt::WA_Moved));
}

// placed: the window's position is one that was asked for, so it may be corrected
bool DubxDialogFit::clamp (QWidget * window, bool placed)
{
  if (!eligible (window)) return false;
  if (window->windowState () & (Qt::WindowMaximized | Qt::WindowFullScreen)) return false;
  auto * screen = screenOf (window);
  if (!screen) return false;
  auto const avail = screen->availableGeometry ();
  auto const room = roomFor (window);
  bool changed = false;

  // a minimum that the screen cannot hold helps nobody (the waterfall window keeps its own:
  // its controls neither wrap nor scroll in the classic look, they would run into each other)
  if (!ownLayout (window))
    {
      if (window->minimumWidth () > room.width ()) window->setMinimumWidth (room.width ());
      if (window->minimumHeight () > room.height ()) window->setMinimumHeight (room.height ());
    }

  auto const size = window->size ().boundedTo (room).expandedTo (window->minimumSize ());
  if (size != window->size ())
    {
      auto const resized = window->testAttribute (Qt::WA_Resized);
      window->resize (size);
      window->setAttribute (Qt::WA_Resized, resized || window->isVisible ());
      changed = true;
    }

  // Only a position that was asked for is corrected: a remembered geometry, a move by the
  // program, and - once it is on the screen - a dialog that Qt centred on its parent (the
  // Settings dialog grows after that and would stick out of the screen).  Before that Qt has
  // yet to place the dialog, and any other window is placed by the window manager: moving
  // those here would only take that placement away from them.
  if (placed)
    {
      auto const frame = window->frameGeometry ();
      auto const allowance = frameAllowance (window);
      // before the window manager frames it the frame is the bare window
      QSize const outer {qMax (frame.width (), window->width ()),
                         frame.height () > window->height () ? frame.height () : window->height () + allowance.height ()};
      auto p = frame.topLeft ();
      if (p.x () + outer.width () > avail.right () + 1) p.setX (avail.right () + 1 - outer.width ());
      if (p.y () + outer.height () > avail.bottom () + 1) p.setY (avail.bottom () + 1 - outer.height ());
      if (p.x () < avail.left ()) p.setX (avail.left ());
      if (p.y () < avail.top ()) p.setY (avail.top ());
      if (p != frame.topLeft ())
        {
          window->move (p);
          changed = true;
        }
    }
  return changed;
}

QVector<DubxDialogFit::Finding> DubxDialogFit::audit (QWidget * window)
{
  QVector<Finding> findings;
  if (!window) return findings;
  QList<QWidget *> all {window};
  all.append (window->findChildren<QWidget *> ());
  for (auto * w : all)
    {
      if (w != window && (w->isWindow () || !w->isVisibleTo (window))) continue;
      if (w != window) auditText (w, window, &findings);
      auditGeometry (w, window, &findings);
      // a page of controls that has to be moved sideways hides a part of itself (lists,
      // tables and text views scroll by their nature and are not meant here)
      if (auto * area = qobject_cast<QScrollArea *> (w))
        {
          auto const * bar = area->horizontalScrollBar ();
          if (area->widget () && bar && bar->maximum () > bar->minimum ())
            {
              findings.append ({QStringLiteral ("sideways"), pathOf (area, window),
                                QStringLiteral ("content %1 px wide in a view of %2 px")
                                .arg (area->widget ()->width ()).arg (area->viewport ()->width ())});
            }
        }
    }
  return findings;
}
