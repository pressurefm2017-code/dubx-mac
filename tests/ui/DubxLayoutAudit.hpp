#ifndef DUBX_LAYOUT_AUDIT_HPP_
#define DUBX_LAYOUT_AUDIT_HPP_

// A layout audit for the DUBX main window (test support, header only).
//
// audit() walks the visible widgets of a window and reports
//   overlap   two sibling widgets whose rectangles intersect;
//   outside   a widget that reaches out of its parent (so it is cut or pushed off the window);
//   clipped   a label, button, check box or combo box narrower than its text, without a tooltip
//             (not the head of a table whose text scrolls sideways under it), a tab or the
//             title of a group box that is cut;
//   elided    the same, with a tooltip (a deliberate short form: reported, not counted as a fault);
//   small     a click target lower than 22 px;
//   scroll    a scroll bar in view in one of the layout's own scroll areas.
// The "More" panel of folded controls (dubxMoreButton / dubxMorePanel) is opened and audited too,
// and so is the panel of the waterfall's controls (cbControls / dubxWaterfallPanel) where the
// layout opens them over the window.
//
// runFromEnvironment() is the driver the application calls when DUBX_LAYOUT_AUDIT names a
// directory: for every size in DUBX_LAYOUT_AUDIT_SIZES ("1920x1080,1280x720,...") it resizes
// the window, lets the layout settle, writes <dir>/<tag>_<W>x<H>.txt and .png (tag from
// DUBX_LAYOUT_AUDIT_TAG) and prints one "AUDIT ..." summary line per size on stderr, then
// "AUDIT DONE".  tests/ui/layout_matrix.sh runs it over looks x scales x modes.
// DUBX_LAYOUT_AUDIT_SIDEWAYS=<pixels> moves the decode tables sideways by that much before the
// picture is taken, with the head's own text as a line of an empty table (head and line must
// stand one under the other).
// DUBX_LAYOUT_AUDIT_MESSAGE=<text> shows that temporary message in the status bar at every size.

#include <QAbstractButton>
#include <QAbstractScrollArea>
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFontMetrics>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QMenuBar>
#include <QPixmap>
#include <QPointer>
#include <QRadioButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitterHandle>
#include <QStatusBar>
#include <QStringList>
#include <QTabBar>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextEdit>
#include <QTextStream>
#include <QTimer>
#include <QWidget>
#include <cstdio>
#include <memory>

namespace DubxLayoutAudit
{
  struct Issue
  {
    QString kind;
    QString who;
    QString detail;
  };

  inline QString pathOf (QWidget const * w, QWidget const * top)
  {
    QStringList parts;
    for (auto const * p = w; p && p != top; p = p->parentWidget ())
      {
        auto name = p->objectName ();
        if (name.isEmpty ()) name = QString {"<%1>"}.arg (p->metaObject ()->className ());
        parts.prepend (name);
        if (parts.size () >= 4) break;
      }
    return parts.join ('/');
  }

  inline QString plain (QString text)
  {
    text.remove (QRegExp {"<[^>]*>"});
    text.replace ("&&", "\x01");
    text.remove ('&');
    text.replace ("\x01", "&");
    return text;
  }

  inline int textWidth (QWidget const * w, QString const& text)
  {
    QFontMetrics const fm {w->font ()};
    int width = 0;
    for (auto const& line : plain (text).split ('\n')) width = qMax (width, fm.horizontalAdvance (line));
    return width;
  }

  // widgets whose inside is their own business
  inline bool leaf (QWidget const * w)
  {
    return qobject_cast<QAbstractButton const *> (w) || qobject_cast<QAbstractSpinBox const *> (w)
      || qobject_cast<QComboBox const *> (w) || qobject_cast<QLineEdit const *> (w)
      || qobject_cast<QAbstractSlider const *> (w) || qobject_cast<QTabBar const *> (w)
      || qobject_cast<QMenuBar const *> (w) || qobject_cast<QLabel const *> (w)
      || (qobject_cast<QAbstractScrollArea const *> (w) && !qobject_cast<QScrollArea const *> (w));
  }

  inline void walk (QWidget * w, QWidget * top, QList<Issue>& issues)
  {
    QList<QWidget *> children;
    for (auto * c : w->findChildren<QWidget *> (QString {}, Qt::FindDirectChildrenOnly))
      if (!c->isHidden () && !c->isWindow () && c->width () > 0 && c->height () > 0) children << c;
    bool const viewport = qobject_cast<QAbstractScrollArea *> (w->parentWidget ())
      && w->objectName () == "qt_scrollarea_viewport";
    for (int i = 0; i < children.size (); ++i)
      {
        auto * c = children[i];
        auto const g = c->geometry ();
        bool const handle = qobject_cast<QSplitterHandle *> (c);
        bool const bar = qobject_cast<QScrollBar *> (c) || c->objectName ().startsWith ("qt_scrollarea");
        // ---- outside its parent (the content of a scroll area may be: that is the scroll check)
        if (!viewport && !handle && !bar && !w->rect ().adjusted (-1, -1, 1, 1).contains (g))
          {
            issues << Issue {"outside", pathOf (c, top), QString {"%1,%2 %3x%4 in %5x%6"}
                               .arg (g.x ()).arg (g.y ()).arg (g.width ()).arg (g.height ())
                               .arg (w->width ()).arg (w->height ())};
          }
        // ---- overlapping a sibling (a label that shows nothing covers nothing and hides nothing)
        auto const shows = [] (QWidget const * x) {
          auto const * label = qobject_cast<QLabel const *> (x);
          return !label || !label->text ().trimmed ().isEmpty () || !label->pixmap (Qt::ReturnByValue).isNull ()
            || label->styleSheet ().contains ("background");
        };
        if (!handle && !bar && !c->testAttribute (Qt::WA_TransparentForMouseEvents) && shows (c))
          for (int j = i + 1; j < children.size (); ++j)
            {
              auto * d = children[j];
              if (qobject_cast<QSplitterHandle *> (d) || qobject_cast<QScrollBar *> (d)
                  || d->objectName ().startsWith ("qt_scrollarea")
                  || d->testAttribute (Qt::WA_TransparentForMouseEvents) || !shows (d)) continue;
              auto const x = g.intersected (d->geometry ());
              if (x.width () > 2 && x.height () > 2)
                {
                  issues << Issue {"overlap", pathOf (c, top), QString {"with %1 by %2x%3"}
                                     .arg (pathOf (d, top)).arg (x.width ()).arg (x.height ())};
                }
            }
        // ---- text wider than the widget
        QString text;
        int extra = 0;
        if (auto * label = qobject_cast<QLabel *> (c))
          {
            if (!label->wordWrap () && !label->pixmap (Qt::ReturnByValue).isNull ()) text.clear ();
            else if (!label->wordWrap ()) text = label->text ();
            extra = 2 * label->margin ();
          }
        else if (qobject_cast<QCheckBox *> (c) || qobject_cast<QRadioButton *> (c))
          {
            text = static_cast<QAbstractButton *> (c)->text ();
            extra = text.isEmpty () ? 0 : 20;
          }
        else if (auto * button = qobject_cast<QAbstractButton *> (c))
          {
            text = button->text ();
            extra = 6;
          }
        else if (auto * combo = qobject_cast<QComboBox *> (c))
          {
            text = combo->currentText ();
            extra = 30;
          }
        if (!text.isEmpty ())
          {
            int const need = textWidth (c, text) + extra;
            // the head of a table ("dubxTableHead") is whole when the text under it scrolls
            // sideways far enough to bring its last column into view (it moves with the text)
            bool scrolls = false;
            if (need > c->width () && c->property ("dubxTableHead").toBool () && c->parentWidget ())
              for (auto * view : c->parentWidget ()->findChildren<QAbstractScrollArea *> (QString {}, Qt::FindDirectChildrenOnly))
                if (auto * sb = view->horizontalScrollBar ())
                  scrolls = scrolls || sb->maximum () - sb->minimum () >= need - c->width ();
            if (need > c->width () && !scrolls)
              {
                issues << Issue {c->toolTip ().isEmpty () ? "clipped" : "elided", pathOf (c, top),
                                   QString {"'%1' needs %2 has %3"}.arg (plain (text).left (40)).arg (need).arg (c->width ())};
              }
          }
        // ---- the title of a group box wider than the box (the sheet's offsets round a title)
        if (auto * group = qobject_cast<QGroupBox *> (c))
          if (!group->title ().isEmpty ())
            {
              int need = textWidth (c, group->title ()) + 2 * 10 + 2 * 4;
              if (group->isCheckable ()) need += 16 + 7;
              if (need > c->width ())
                issues << Issue {"clipped", pathOf (c, top),
                                   QString {"title '%1' needs %2 has %3"}.arg (plain (group->title ()).left (40)).arg (need).arg (c->width ())};
            }
        // ---- a tab narrower than its text
        if (auto * tabs = qobject_cast<QTabBar *> (c))
          {
            struct Peek : QTabBar {using QTabBar::tabSizeHint;};
            for (int t = 0; t < tabs->count (); ++t)
              {
                if (!tabs->isTabVisible (t)) continue;
                int const want = static_cast<Peek const *> (tabs)->tabSizeHint (t).width ();
                int const has = tabs->tabRect (t).width ();
                if (want > has + 1)
                  issues << Issue {"clipped", pathOf (c, top),
                                     QString {"tab '%1' needs %2 has %3"}.arg (tabs->tabText (t).left (40)).arg (want).arg (has)};
              }
          }
        // ---- click targets
        if ((qobject_cast<QAbstractButton *> (c) || qobject_cast<QComboBox *> (c)
             || qobject_cast<QAbstractSpinBox *> (c) || qobject_cast<QLineEdit *> (c))
            && c->isEnabled () && c->height () < 22)
          {
            issues << Issue {"small", pathOf (c, top), QString {"%1x%2"}.arg (c->width ()).arg (c->height ())};
          }
        // ---- the layout's own scroll areas
        if (auto * area = qobject_cast<QScrollArea *> (c))
          {
            for (auto * sb : {area->horizontalScrollBar (), area->verticalScrollBar ()})
              if (sb && sb->isVisible () && sb->maximum () > sb->minimum ())
                {
                  issues << Issue {"scroll", pathOf (c, top), QString {"%1 by %2"}
                                     .arg (sb->orientation () == Qt::Horizontal ? "horizontal" : "vertical")
                                     .arg (sb->maximum () - sb->minimum ())};
                }
          }
        if (!leaf (c)) walk (c, top, issues);
      }
  }

  inline QList<Issue> audit (QWidget * window)
  {
    QList<Issue> issues;
    if (window) walk (window, window, issues);
    return issues;
  }

  inline int count (QList<Issue> const& issues, char const * kind)
  {
    int n = 0;
    for (auto const& issue : issues) if (issue.kind == kind) ++n;
    return n;
  }

  inline QString summary (QList<Issue> const& issues)
  {
    return QString {"overlap=%1 outside=%2 clipped=%3 elided=%4 small=%5 scroll=%6"}
      .arg (count (issues, "overlap")).arg (count (issues, "outside")).arg (count (issues, "clipped"))
      .arg (count (issues, "elided")).arg (count (issues, "small")).arg (count (issues, "scroll"));
  }

  // the driver: see the top of the file.  `describe' adds the layout's own state to the summary.
  template<typename Describe>
  void runFromEnvironment (QWidget * window, Describe describe)
  {
    auto const dir = qEnvironmentVariable ("DUBX_LAYOUT_AUDIT");
    if (dir.isEmpty () || !window) return;
    QDir {}.mkpath (dir);
    auto const tag = qEnvironmentVariable ("DUBX_LAYOUT_AUDIT_TAG", "audit");
    QList<QSize> sizes;
    for (auto const& item : qEnvironmentVariable ("DUBX_LAYOUT_AUDIT_SIZES", "1280x720").split (','))
      {
        auto const wh = item.trimmed ().split ('x');
        if (wh.size () == 2 && wh[0].toInt () > 0 && wh[1].toInt () > 0) sizes << QSize {wh[0].toInt (), wh[1].toInt ()};
      }
    int const settle = qEnvironmentVariable ("DUBX_LAYOUT_AUDIT_SETTLE", "1200").toInt ();
    int const sideways = qEnvironmentVariable ("DUBX_LAYOUT_AUDIT_SIDEWAYS", "-1").toInt ();
    auto * timer = new QTimer {window};
    auto index = std::make_shared<int> (-1);
    QPointer<QWidget> guard {window};
    QObject::connect (timer, &QTimer::timeout, window, [=] {
        if (!guard) return;
        if (*index >= 0 && *index < sizes.size ())
          {
            auto const size = sizes[*index];
            // (for the pictures of a table that scrolls sideways: the head's own text as a
            // line of the table, both moved; the line must stand exactly under the head)
            if (sideways >= 0)
              for (auto * head : guard->findChildren<QLabel *> ())
                if (head->property ("dubxTableHead").toBool () && head->parentWidget ())
                  if (auto * view = head->parentWidget ()->findChild<QTextEdit *> ())
                    {
                      if (view->document ()->isEmpty ())
                        {
                          QTextCharFormat format;
                          format.setFont (head->font ());
                          QTextCursor {view->document ()}.insertText (head->text (), format);
                        }
                      view->horizontalScrollBar ()->setValue (sideways);
                    }
            auto issues = audit (guard);
            auto const name = QString {"%1/%2_%3x%4"}.arg (dir, tag).arg (size.width ()).arg (size.height ());
            // the panel of folded controls, when the layout has one in use: opened, audited, pictured
            auto * more = guard->findChild<QAbstractButton *> ("dubxMoreButton");
            if (more && more->isVisible ())
              {
                more->click ();
                auto * panel = guard->findChild<QWidget *> ("dubxMorePanel");
                if (panel && panel->isVisible ())
                  {
                    for (auto issue : audit (panel))
                      {
                        issue.who.prepend ("dubxMorePanel/");
                        issues << issue;
                      }
                    panel->grab ().save (name + "_more.png");
                    panel->hide ();
                  }
              }
            guard->grab ().save (name + ".png");
            // the waterfall's controls, folded: where the layout opens them in a panel over the
            // window (a centre too narrow for their rows) the panel is audited and pictured too
            auto * controls = guard->findChild<QCheckBox *> ("cbControls");
            if (controls && controls->isVisible () && !controls->isChecked ())
              {
                controls->click ();
                auto * panel = guard->findChild<QWidget *> ("dubxWaterfallPanel");
                if (panel && panel->isVisible ())
                  {
                    for (auto issue : audit (panel))
                      {
                        issue.who.prepend ("dubxWaterfallPanel/");
                        issues << issue;
                      }
                    panel->grab ().save (name + "_wf.png");
                    panel->hide ();
                  }
                else
                  {
                    controls->click ();         // opened in the window: as it was
                  }
              }
            QFile file {name + ".txt"};
            if (file.open (QIODevice::WriteOnly | QIODevice::Text))
              {
                QTextStream out {&file};
                out << "window " << guard->width () << 'x' << guard->height () << ' ' << describe () << '\n'
                    << summary (issues) << '\n';
                for (auto const& issue : issues) out << issue.kind << '\t' << issue.who << '\t' << issue.detail << '\n';
              }
            fprintf (stderr, "AUDIT %s %dx%d got %dx%d %s %s\n", qPrintable (tag), size.width (), size.height (),
                     guard->width (), guard->height (), qPrintable (describe ()), qPrintable (summary (issues)));
          }
        ++*index;
        if (*index >= sizes.size ())
          {
            timer->stop ();
            fprintf (stderr, "AUDIT DONE\n");
            return;
          }
        guard->move (0, 0);
        guard->resize (sizes[*index]);
        // with DUBX_LAYOUT_AUDIT_MESSAGE the status bar shows that temporary message at every size
        auto const message = qEnvironmentVariable ("DUBX_LAYOUT_AUDIT_MESSAGE");
        if (!message.isEmpty ())
          {
            if (auto * bar = guard->findChild<QStatusBar *> ()) bar->showMessage (message);
          }
      });
    timer->start (settle);
  }
}

#endif
