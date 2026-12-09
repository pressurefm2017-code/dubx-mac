// -*- Mode: C++ -*-
#ifndef DUBX_STATUS_NOTE_HPP_
#define DUBX_STATUS_NOTE_HPP_

// The temporary message of a status bar, shown without taking the status away.
//
// QStatusBar hides its ordinary widgets (the receive/transmit badge, the mode, the count of
// decodes, the last transmitted message) for as long as it shows a temporary message, and
// draws the message over their place up to the first permanent widget, cut in the middle of
// a letter.  With a DubxStatusNote on the bar
//  - every widget stays where it is: nothing is hidden, nothing moves when the message
//    comes and goes;
//  - the message has the room between the ordinary and the permanent widgets (labels that
//    show nothing count as room);
//  - a message that needs more lies over the plain texts next to it for the time it is
//    shown, never over a badge (a label with a ground of its own, or any widget with the
//    property dubxStatusKeep) and never over the permanent widgets;
//  - only then it ends in an ellipsis, and the whole text is its tooltip;
//  - a click on the message dismisses it.
// It also keeps the texts of the bar whole.  QStatusBar gives every widget the minimum width it
// was set up with (a count of decodes 30 px, the last transmitted message 150 px), and when the
// bar is short of room it takes the same share from each widget down to that minimum: a count
// "0  0" in a 30 px box shows the inner edges of its noughts.  The main window may be narrower
// than the bar's minimum (its own minimum leaves the bar out), and then the widgets overlap and a
// badge at the end goes past the window's edge.  So the minimum of a label follows its text, and
// a label that shows nothing (no text, no ground of its own) takes no room until it does.  When
// the room is short, what gives way is first the stretch and the period bar (it has a short form
// of its own), then the room the labels were set up with beyond their texts (a receive badge of
// 100 px for "Receiving"), and only then the longest text: shortened before its value, which
// stays whole ("Doppler co… -1.10 Hz/min", at the least "… -1.10 Hz/min"), with the whole text
// as its tooltip (before the label's own tooltip, when it has one).
// Header only: a QWidget without signals or slots of its own.

#include <algorithm>

#include <QBoxLayout>
#include <QEvent>
#include <QFontMetrics>
#include <QLabel>
#include <QLayout>
#include <QList>
#include <QMouseEvent>
#include <QPainter>
#include <QPair>
#include <QScopedValueRollback>
#include <QSizeGrip>
#include <QStatusBar>
#include <QStyle>
#include <QStyleOption>
#include <QTextDocument>
#include <QVariant>
#include <QVariantAnimation>
#include <QVector>
#include <QWidget>

class DubxStatusNote final
  : public QWidget
{
public:
  explicit DubxStatusNote (QStatusBar * bar)
    : QWidget {bar}
    , m_bar {bar}
  {
    setObjectName (QStringLiteral ("dubxStatusNote"));
    setFocusPolicy (Qt::NoFocus);
    hide ();
    m_fade.setEasingCurve (QEasingCurve::OutCubic);
    QObject::connect (&m_fade, &QVariantAnimation::valueChanged, this, [this] (QVariant const& v) {
        m_opacity = v.toReal ();
        update ();
      });
    QObject::connect (&m_fade, &QVariantAnimation::finished, this, [this] {
        if (m_leaving)
          {
            // gone: what it lay over is in sight again
            m_leaving = false;
            m_text.clear ();
            m_opacity = 1.;
            place ();
          }
      });
    bar->installEventFilter (this);
    QObject::connect (bar, &QStatusBar::messageChanged, this, [this] (QString const&) {messageChanged ();});
    fitRow ();
    messageChanged ();
  }

  // the message comes and goes softly; without animation at once
  void setAnimated (bool on) {m_animated = on;}

  QString text () const {return m_text;}                // the message being shown
  bool elided () const {return m_drawn != m_text;}       // whether it had to be cut
  bool coversPlainTexts () const {return m_covers;}      // whether it lies over plain texts

  // the widgets of the bar's row, left and right of its stretch (empty when the bar is
  // not built the way Qt 5 builds it)
  struct Row
  {
    QList<QWidget *> ordinary;
    QList<QWidget *> permanent;
  };
  static Row rowOf (QStatusBar const * bar)
  {
    Row row;
    if (auto const * box = rowLayout (bar->layout ()))
      {
        bool stretchSeen = false;
        for (int i = 0; i < box->count (); ++i)
          {
            auto * item = box->itemAt (i);
            if (auto const * spacer = item->spacerItem ())
              {
                stretchSeen = stretchSeen || (spacer->expandingDirections () & Qt::Horizontal);
              }
            else if (auto * w = item->widget ())
              {
                (stretchSeen ? row.permanent : row.ordinary) << w;
              }
          }
      }
    return row;
  }

protected:
  bool eventFilter (QObject * o, QEvent * e) override
  {
    if (o == m_bar)
      {
        switch (e->type ())
          {
          case QEvent::Paint:
            if (!m_bar->currentMessage ().isEmpty ())
              {
                // the bar's ground only: the message is this widget's to draw, in its room
                QPainter p {m_bar};
                QStyleOption option;
                option.initFrom (m_bar);
                m_bar->style ()->drawPrimitive (QStyle::PE_PanelStatusBar, &option, &p, m_bar);
                return true;
              }
            break;

          case QEvent::Resize:
          case QEvent::LayoutRequest: // a widget of the bar changed its text or its size
          case QEvent::Show:
          case QEvent::FontChange:
          case QEvent::StyleChange:
            fitRow ();          // (before the layout of the bar takes the request)
            place ();
            break;

          default:
            break;
          }
      }
    return QWidget::eventFilter (o, e);
  }

  void paintEvent (QPaintEvent *) override
  {
    QPainter p {this};
    // the bar's own ground, as the bar draws it here: what lies under the note is covered
    p.save ();
    p.translate (-pos ());
    QStyleOption option;
    option.initFrom (m_bar);
    p.fillRect (geometry (), m_bar->palette ().brush (m_bar->backgroundRole ()));
    m_bar->style ()->drawPrimitive (QStyle::PE_PanelStatusBar, &option, &p, m_bar);
    p.restore ();
    p.setFont (m_bar->font ());
    auto colour = m_bar->palette ().color (QPalette::WindowText);
    colour.setAlphaF (colour.alphaF () * m_opacity);
    p.setPen (colour);
    p.drawText (rect ().adjusted (inset, 0, -inset, 0),
                Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, m_drawn);
  }

  void mouseReleaseEvent (QMouseEvent * e) override
  {
    if (e->button () == Qt::LeftButton && rect ().contains (e->pos ())) m_bar->clearMessage ();
    else QWidget::mouseReleaseEvent (e);
  }

private:
  // the note keeps `edge' px from its neighbours and covers all between them (a text under it
  // never shows a sliver); its own text keeps `inset' px from the note's ends
  enum {edge = 2, inset = 8};

  // the horizontal box of the bar that holds its stretch: QStatusBar builds
  // [2] ordinary widgets [stretch] permanent widgets [4], inside one or two other boxes
  static QBoxLayout const * rowLayout (QLayout const * layout)
  {
    if (!layout) return nullptr;
    if (auto const * box = qobject_cast<QBoxLayout const *> (layout))
      {
        if (box->direction () == QBoxLayout::LeftToRight || box->direction () == QBoxLayout::RightToLeft)
          {
            for (int i = 0; i < box->count (); ++i)
              {
                auto const * spacer = box->itemAt (i)->spacerItem ();
                if (spacer && (spacer->expandingDirections () & Qt::Horizontal)) return box;
              }
          }
      }
    for (int i = 0; i < layout->count (); ++i)
      {
        if (auto const * found = rowLayout (layout->itemAt (i)->layout ())) return found;
      }
    return nullptr;
  }

  static bool hasOwnGround (QWidget const * w)
  {
    return w->styleSheet ().contains (QLatin1String ("background"), Qt::CaseInsensitive);
  }

  // a label that shows nothing is room for the message
  static bool blank (QWidget const * w)
  {
    auto const * label = qobject_cast<QLabel const *> (w);
    if (!label || !label->text ().trimmed ().isEmpty () || hasOwnGround (w)) return false;
#if QT_VERSION >= QT_VERSION_CHECK (5, 15, 0)
    return label->pixmap (Qt::ReturnByValue).isNull ();
#else
    return !label->pixmap () || label->pixmap ()->isNull ();
#endif
  }

  // The width a label needs to show `text', measured as QLabel measures it but without the
  // minimum it was given (QLabel::sizeHint is never less than that); -1 for a rich text.
  static int textWidth (QLabel const * label, QString const& text)
  {
    if (label->textFormat () == Qt::RichText
        || (label->textFormat () == Qt::AutoText && Qt::mightBeRichText (text)))
      {
        return -1;
      }
    QFontMetrics const fm {label->font ()};
    return fm.boundingRect (QRect {0, 0, 2000, 2000}, textFlags (label), text).width () + textExtra (label);
  }

  static int textFlags (QLabel const * label)
  {
    int const align = int (QStyle::visualAlignment (label->layoutDirection (), label->alignment ()));
    return align & ~int (Qt::AlignVCenter | Qt::AlignHCenter);
  }

  // what a label needs besides its text: its frame, the style's padding, its margin and indent
  static int textExtra (QLabel const * label)
  {
    QFontMetrics const fm {label->font ()};
    auto const margins = label->contentsMargins ();
    int extra = 2 * label->margin () + margins.left () + margins.right ();
    int indent = label->indent ();
    if (indent < 0 && label->frameWidth ()) indent = fm.horizontalAdvance (QLatin1Char {'x'}) - 2 * label->margin ();
    if (indent > 0 && (textFlags (label) & (Qt::AlignLeft | Qt::AlignRight))) extra += indent;
    return extra;
  }

  // The minimum of every label of the bar follows its text (see the head of this file).  The
  // minimum it was set up with is kept in a property the first time the label is seen, and again
  // whenever the program gives it another one.  When the texts and the other widgets cannot all
  // have their room, the labels first give up their room beyond their texts, then the longest
  // texts are shortened (cutTo), with the whole text as the tooltip (and then the label's own
  // tooltip, when it has one).  A text the program sets anew is taken as the whole one.
  void fitRow ()
  {
    if (m_fitting) return;
    QScopedValueRollback<bool> guard {m_fitting, true};
    auto const * box = rowLayout (m_bar->layout ());
    if (!box) return;
    auto const row = rowOf (m_bar);
    auto const all = row.ordinary + row.permanent;

    struct Fit
    {
      QLabel * label;
      QString whole;            // the text as the program set it
      int need;                 // its minimum for the whole text (1: it shows nothing)
      int bare;                 // ... without the minimum it was set up with
      bool fitted;              // the minimum follows the text (not for a rich text)
    };
    QVector<Fit> fits;
    int now = 0;                // the minimum widths the widgets in sight have in the row now
    int wanted = 0;             // ... and the ones they want
    for (auto * w : all)
      {
        bool const shown = !w->isHidden ();
        int const index = box->indexOf (w);
        int const current = index >= 0 ? box->itemAt (index)->minimumSize ().width () : w->minimumWidth ();
        if (shown) now += current;
        auto * label = qobject_cast<QLabel *> (w);
        if (!label)
          {
            if (shown) wanted += current;
            continue;
          }
        // the minimum it was set up with, or the one the program gave it since (the program may
        // change it: a wider receive badge while filters are on)
        auto const kept = label->property ("dubxStatusLeast");
        auto const given = label->property ("dubxStatusGiven");
        int least = kept.toInt ();
        if (!kept.isValid () || !given.isValid () || given.toInt () != label->minimumWidth ())
          {
            least = label->minimumWidth ();
            label->setProperty ("dubxStatusLeast", least);
          }
        // the text shown is the one this note cut, or a new one from the program
        auto const cut = label->property ("dubxStatusCut");
        QString whole = label->text ();
        if (cut.isValid () && cut.toString () == whole) whole = label->property ("dubxStatusWhole").toString ();
        else if (cut.isValid ()) dropCut (label);
        Fit f {label, whole, least, least, true};
        if (blank (label))
          {
            f.need = f.bare = 1;              // room, until it shows something (0 would leave
                                              // QLabel's own minimum, its padding)
          }
        else if (!whole.trimmed ().isEmpty ())
          {
            int const width = textWidth (label, whole);
            if (width < 0) f.fitted = false;  // (a rich text: as it was set up)
            else
              {
                f.need = qMax (least, width);
                f.bare = qMax (1, width);
              }
          }
        if (shown) wanted += f.fitted && f.need > 0 ? f.need : current;
        fits << f;
      }

    // what the bar needs besides its widgets (spacing, ends, size grip), as its layout has it
    int const besides = m_bar->layout ()->totalMinimumSize ().width () - now;
    int over = m_bar->isVisible () && m_bar->width () > 0 ? wanted + besides - m_bar->width () : 0;

    // first the room labels were set up with beyond their texts goes (a receive badge of 100 px
    // for "Receiving"): no text is cut for it
    QVector<int> wants (fits.size ());
    QVector<int> order;
    for (int i = 0; i < fits.size (); ++i)
      {
        auto const& f = fits[i];
        wants[i] = f.need;
        if (f.fitted && !f.label->isHidden () && f.need > f.bare) order << i;
      }
    std::stable_sort (order.begin (), order.end (), [&fits] (int a, int b) {
        return fits[a].need - fits[a].bare > fits[b].need - fits[b].bare;
      });
    for (int i : order)
      {
        if (over <= 0) break;
        int const give = qMin (over, fits[i].need - fits[i].bare);
        wants[i] -= give;
        over -= give;
      }

    // then the longest texts give way, each down to the least of it that still says something
    order.clear ();
    for (int i = 0; i < fits.size (); ++i)
      {
        auto const& f = fits[i];
        if (f.fitted && f.need > 1 && !f.label->isHidden () && f.whole.trimmed ().size () > 8) order << i;
      }
    std::stable_sort (order.begin (), order.end (), [&wants] (int a, int b) {return wants[a] > wants[b];});
    QVector<QString> cuts (fits.size ());
    for (int i : order)
      {
        if (over <= 0) break;
        auto const& f = fits[i];
        int const give = qMin (over, wants[i] - textWidth (f.label, shortest (f.whole)));
        if (give <= 0) continue;
        cuts[i] = cutTo (f.label, f.whole, wants[i] - give);
        int const width = textWidth (f.label, cuts[i]);
        over -= wants[i] - width;
        wants[i] = width;
      }

    for (int i = 0; i < fits.size (); ++i)
      {
        auto const& f = fits[i];
        auto * label = f.label;
        if (!f.fitted) continue;
        int const want = wants[i];
        if (!cuts[i].isNull ())
          {
            auto const& text = cuts[i];
            if (label->text () != text)
              {
                label->setProperty ("dubxStatusWhole", f.whole);
                label->setProperty ("dubxStatusCut", text);
                label->setText (text);
              }
            // the whole text is the tooltip, before the label's own one when it has one (the
            // program may set its own anew while the text is cut: it is taken in here)
            auto const ours = label->property ("dubxStatusTip");
            auto const current = label->toolTip ();
            QString own = label->property ("dubxStatusOwnTip").toString ();
            if (!ours.isValid () || current != ours.toString ()) own = current;
            QString const tip = own.isEmpty () || own == f.whole ? f.whole : f.whole + QStringLiteral ("\n\n") + own;
            if (current != tip) label->setToolTip (tip);
            label->setProperty ("dubxStatusTip", tip);
            label->setProperty ("dubxStatusOwnTip", own);
          }
        else if (label->property ("dubxStatusCut").isValid ())
          {
            // room for the whole text again
            dropCut (label);
            label->setText (f.whole);
          }
        if (label->minimumWidth () != want)
          {
            label->setMinimumWidth (want);
            // QLabel keeps the size hint it worked out with the minimum it had (it is never
            // less than that one) until its text changes: setting the indent works it out anew
            label->setIndent (label->indent ());
          }
        label->setProperty ("dubxStatusGiven", want);
      }
  }

  // Where the value at the end of a text begins: its last word with a digit, with the signs
  // before it ("-1.10 Hz/min", "< 1000 km"); -1 when it has none, or nothing much before it.
  static int valueAt (QString const& text)
  {
    QVector<QPair<int, int>> words;     // where each word begins and ends
    for (int i = 0; i < text.size (); )
      {
        while (i < text.size () && text[i].isSpace ()) ++i;
        int const from = i;
        while (i < text.size () && !text[i].isSpace ()) ++i;
        if (i > from) words.append ({from, i});
      }
    auto const has = [&text, &words] (int k, bool (QChar::*test) () const) {
      for (int i = words[k].first; i < words[k].second; ++i) if ((text[i].*test) ()) return true;
      return false;
    };
    int last = -1;
    for (int k = 0; k < words.size (); ++k) if (has (k, &QChar::isDigit)) last = k;
    if (last < 0) return -1;
    while (last > 0 && !has (last - 1, &QChar::isLetterOrNumber)) --last;
    int const at = words[last].first;
    return text.left (at).trimmed ().size () >= 5 ? at : -1;
  }

  // the text cut to the least that still says something: the value at its end after the dots
  // ("… -1.10 Hz/min": the badge's colour says whose value it is), or a few letters on either
  // side of a cut in its middle
  static QString shortest (QString const& whole)
  {
    QString const dots {QChar {0x2026}};
    int const at = valueAt (whole);
    if (at > 0) return dots + QLatin1Char {' '} + whole.mid (at);
    auto const text = whole.trimmed ();
    return text.left (5) + dots + text.right (5);
  }

  // `whole' cut so that the label needs no more than `width' px for it: the value at its end
  // stays whole and what comes before it is cut at its end (down to four letters, then to the
  // dots alone), a text without one is cut in its middle; never less than shortest ()
  static QString cutTo (QLabel const * label, QString const& whole, int width)
  {
    QFontMetrics const fm {label->font ()};
    int const at = valueAt (whole);
    QString text;
    int slack = 0;                      // what the measure of the cut text adds to the sum of its parts
    for (int round = 0; round < 4; ++round)
      {
        int const room = width - textExtra (label) - slack;
        if (at > 0)
          {
            auto const value = QString {QLatin1Char {' '}} + whole.mid (at);
            auto const head = whole.left (at).trimmed ();
            auto cut = fm.elidedText (head, Qt::ElideRight, room - fm.horizontalAdvance (value));
            // fewer than four letters of it say nothing: then the dots alone stand for it
            if (cut != head && cut.size () < 5) cut = QString {QChar {0x2026}};
            text = cut + value;
          }
        else
          {
            text = fm.elidedText (whole.trimmed (), Qt::ElideMiddle, room);
          }
        if (text.size () < shortest (whole).size ())
          {
            text = shortest (whole);
            break;
          }
        int const need = textWidth (label, text);
        if (need <= width) break;
        slack += need - width;
      }
    return text;
  }

  // forget a cut text (the text itself is the caller's to set)
  static void dropCut (QLabel * label)
  {
    // the label's own tooltip comes back, unless the program has set another one since
    auto const ours = label->property ("dubxStatusTip");
    if (ours.isValid () && label->toolTip () == ours.toString ())
      {
        label->setToolTip (label->property ("dubxStatusOwnTip").toString ());
      }
    label->setProperty ("dubxStatusTip", QVariant {});
    label->setProperty ("dubxStatusOwnTip", QVariant {});
    label->setProperty ("dubxStatusCut", QVariant {});
    label->setProperty ("dubxStatusWhole", QVariant {});
  }

  // what the message never lies over
  static bool keeps (QWidget const * w)
  {
    return w->property ("dubxStatusKeep").toBool () || !qobject_cast<QLabel const *> (w) || hasOwnGround (w);
  }

  void messageChanged ()
  {
    auto const message = m_bar->currentMessage ();
    if (!message.isEmpty ())
      {
        // what QStatusBar has hidden for the message comes back in the same call, before
        // anything is laid out or painted: the widgets never leave
        auto ordinary = rowOf (m_bar).ordinary;
        if (ordinary.isEmpty ())
          {
            for (auto * w : m_bar->findChildren<QWidget *> (QString {}, Qt::FindDirectChildrenOnly))
              if (w != this && !qobject_cast<QSizeGrip *> (w)) ordinary << w;
          }
        for (auto * w : ordinary)
          {
            if (w->isHidden () && !w->testAttribute (Qt::WA_WState_ExplicitShowHide)) w->show ();
          }
        // a message that replaces one in sight just changes the text; one that comes while
        // the last one leaves starts from where that one is, so nothing flashes
        bool const arriving = m_text.isEmpty () || m_leaving;
        qreal const from = m_text.isEmpty () ? 0. : m_opacity;
        m_text = message;
        if (arriving) fade (from, 1.);
      }
    else if (!m_text.isEmpty () && !m_leaving)
      {
        fade (m_opacity, 0.);
      }
    place ();
  }

  void fade (qreal from, qreal to)
  {
    m_fade.stop ();
    m_leaving = to <= 0.;
    if (!m_animated || !m_bar->isVisible ())
      {
        m_leaving = false;
        m_opacity = 1.;
        if (to <= 0.) m_text.clear ();
        return;
      }
    m_opacity = from;
    m_fade.setDuration (to > 0. ? 160 : 220);
    m_fade.setStartValue (from);
    m_fade.setEndValue (to);
    m_fade.start ();
  }

  void place ()
  {
    if (m_placing) return;
    QScopedValueRollback<bool> guard {m_placing, true};
    if (m_text.isEmpty ())
      {
        m_drawn.clear ();
        m_covers = false;
        if (!isHidden ()) hide ();
        return;
      }
    if (auto * layout = m_bar->layout ()) layout->activate ();

    QFontMetrics const fm {m_bar->font ()};
    int const need = fm.horizontalAdvance (m_text) + 2 * inset + 2;

    // the room ends at the first permanent widget, or at the size grip, or at the bar's end
    int right = m_bar->width () - 4;
    for (auto * grip : m_bar->findChildren<QSizeGrip *> (QString {}, Qt::FindDirectChildrenOnly))
      {
        if (!grip->isHidden ()) right = qMin (right, grip->x ());
      }
    auto const row = rowOf (m_bar);
    int afterAll = 2;
    int afterKept = 2;
    if (row.ordinary.isEmpty () && row.permanent.isEmpty ())
      {
        // a bar that is not built the way Qt 5 builds it: its widest free stretch
        QVector<QPair<int, int>> taken;
        for (auto * w : m_bar->findChildren<QWidget *> (QString {}, Qt::FindDirectChildrenOnly))
          {
            if (w == this || w->isHidden () || qobject_cast<QSizeGrip *> (w) || blank (w)) continue;
            taken.append ({w->x (), w->geometry ().right () + 1});
          }
        std::sort (taken.begin (), taken.end ());
        int from = 2;
        int bestFrom = 2;
        int bestTo = 2;
        for (auto const& t : taken)
          {
            if (t.first - from > bestTo - bestFrom) {bestFrom = from; bestTo = t.first;}
            from = qMax (from, t.second);
          }
        if (right - from > bestTo - bestFrom) {bestFrom = from; bestTo = right;}
        afterAll = afterKept = bestFrom;
        right = bestTo;
      }
    for (auto * w : row.permanent)
      {
        if (!w->isHidden () && !blank (w)) right = qMin (right, w->x ());
      }
    // and begins after the last ordinary widget that shows something, or, for a message
    // that needs more, after the last of them that must stay in sight
    for (auto * w : row.ordinary)
      {
        if (w->isHidden () || blank (w)) continue;
        int const end = w->geometry ().right () + 1;
        if (end > right) continue;
        afterAll = qMax (afterAll, end);
        if (keeps (w)) afterKept = qMax (afterKept, end);
      }
    int left = afterAll + edge;
    m_covers = false;
    if (right - edge - left < need && afterKept < afterAll)
      {
        left = afterKept + edge;
        m_covers = true;
      }
    int const width = right - edge - left;
    if (width < 2 * inset + 4 * fm.averageCharWidth ())
      {
        // no room at all (a very narrow window): the widgets matter more than the message
        m_drawn.clear ();
        m_covers = false;
        if (!isHidden ()) hide ();
        return;
      }
    m_drawn = fm.elidedText (m_text, Qt::ElideRight, width - 2 * inset);
    setToolTip (m_drawn != m_text ? m_text : QString {});
    QRect const room {left, 0, width, m_bar->height ()};
    if (geometry () != room) setGeometry (room);
    if (isHidden ()) show ();
    if (m_bar->children ().last () != this) raise ();    // above the texts it may lie over
    update ();
  }

  QStatusBar * m_bar;
  QString m_text;               // the message, kept while it fades out
  QString m_drawn;              // as it fits the room
  QVariantAnimation m_fade;
  qreal m_opacity {1.};
  bool m_animated {false};
  bool m_leaving {false};        // fading out after the bar's message was cleared
  bool m_covers {false};
  bool m_placing {false};
  bool m_fitting {false};
};

#endif
