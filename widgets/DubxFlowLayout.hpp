#ifndef DUBX_FLOW_LAYOUT_HPP_
#define DUBX_FLOW_LAYOUT_HPP_

#include <QEvent>
#include <QLayout>
#include <QList>
#include <QStyle>
#include <QVariant>
#include <QWidget>

// A layout that places its items in rows and wraps them to a new row when the width
// runs out (the band buttons, the mode buttons, the groups of the action bar and of the
// waterfall controls).  Hidden widgets take no room.
//
//   uniform: every item gets the width of the widest one, so that buttons line up in
//            columns (mode and band buttons);
//   fill:    the room left at the end of a row is shared out among the row's items, so
//            that a row ends at the right edge instead of leaving a gap.
//
// DubxFlowLayout::track() keeps the minimum height of the widget that owns the layout equal
// to the height its rows need at its width, so that no parent layout, splitter or scroll
// area can squeeze the rows over one another.
class DubxFlowLayout final
  : public QLayout
{
public:
  explicit DubxFlowLayout (QWidget * parent = nullptr, int hSpacing = 6, int vSpacing = 6)
    : QLayout {parent}
    , m_hSpace {hSpacing}
    , m_vSpace {vSpacing}
  {
    setContentsMargins (0, 0, 0, 0);
  }

  ~DubxFlowLayout () override
  {
    while (auto * item = takeAt (0)) delete item;
  }

  void setUniform (bool on) {m_uniform = on; invalidate ();}
  void setFill (bool on) {m_fill = on; invalidate ();}
  void setMaxColumns (int n) {m_maxColumns = n; invalidate ();}   // uniform only; 0: no limit
  void setSpacings (int h, int v) {m_hSpace = h; m_vSpace = v; invalidate ();}
  int horizontalSpacing () const {return m_hSpace;}
  int verticalSpacing () const {return m_vSpace;}

  // keep the owner's minimum height equal to the height its rows need at its width
  static void track (QWidget * owner);

  void addItem (QLayoutItem * item) override {m_items.append (item);}
  int count () const override {return m_items.size ();}
  QLayoutItem * itemAt (int index) const override {return m_items.value (index);}
  QLayoutItem * takeAt (int index) override
  {
    return index >= 0 && index < m_items.size () ? m_items.takeAt (index) : nullptr;
  }
  Qt::Orientations expandingDirections () const override {return {};}
  // The height for a width is not announced (hasHeightForWidth false): a QScrollArea or a
  // box layout that sees one anywhere below it sizes the whole tree by size hints instead of
  // minimum sizes.  track() turns it into the owner's minimum height instead.
  bool hasHeightForWidth () const override {return false;}
  int heightForWidth (int width) const override {return arrange (QRect {0, 0, width, 0}, false);}

  QSize sizeHint () const override
  {
    // all on one row
    int w = 0, h = 0, n = 0;
    int const uw = uniformWidth ();
    for (auto * item : m_items)
      {
        if (item->isEmpty ()) continue;
        auto const s = item->sizeHint ();
        w += (m_uniform ? uw : s.width ()) + (n++ ? m_hSpace : 0);
        h = qMax (h, s.height ());
      }
    auto const m = contentsMargins ();
    return QSize {w, h} + QSize {m.left () + m.right (), m.top () + m.bottom ()};
  }

  QSize minimumSize () const override
  {
    // the widest item alone on its row
    QSize s;
    int const uw = uniformWidth ();
    for (auto * item : m_items)
      {
        if (item->isEmpty ()) continue;
        // a row of groups (fill) never squeezes a group below its natural width: it wraps
        auto const ms = item->minimumSize ().expandedTo (m_uniform ? QSize {uw, 0} : QSize {})
          .expandedTo (m_fill ? QSize {item->sizeHint ().width (), 0} : QSize {});
        s = s.expandedTo (ms);
      }
    auto const m = contentsMargins ();
    return s + QSize {m.left () + m.right (), m.top () + m.bottom ()};
  }

  void setGeometry (QRect const& rect) override
  {
    QLayout::setGeometry (rect);
    arrange (rect, true);
  }

private:
  int uniformWidth () const
  {
    if (!m_uniform) return 0;
    int w = 0;
    for (auto * item : m_items)
      if (!item->isEmpty ()) w = qMax (w, item->sizeHint ().width ());
    return w;
  }

  // lay the items out (apply) or only measure; returns the height used
  int arrange (QRect const& rect, bool apply) const
  {
    auto const m = contentsMargins ();
    QRect const area = rect.adjusted (m.left (), m.top (), -m.right (), -m.bottom ());
    int const uw = uniformWidth ();
    QList<QLayoutItem *> visible;
    for (auto * item : m_items)
      if (!item->isEmpty ()) visible << item;
    if (visible.isEmpty ()) return 0;

    auto widthOf = [&] (QLayoutItem * item) {
      return m_uniform ? uw : item->sizeHint ().width ();
    };

    // split into rows
    int columns = 0;
    if (m_uniform && uw > 0)
      {
        columns = qMax (1, (area.width () + m_hSpace) / (uw + m_hSpace));
        if (m_maxColumns > 0) columns = qMin (columns, m_maxColumns);
      }
    auto split = [&] (int limit) {
      QList<QList<QLayoutItem *>> rows;
      QList<QLayoutItem *> row;
      int x = 0;
      for (auto * item : visible)
        {
          int const w = widthOf (item);
          bool const full = m_uniform ? row.size () >= columns
            : !row.isEmpty () && x + m_hSpace + w > limit;
          if (full)
            {
              rows << row;
              row.clear ();
              x = 0;
            }
          x += (row.isEmpty () ? 0 : m_hSpace) + w;
          row << item;
        }
      if (!row.isEmpty ()) rows << row;
      return rows;
    };
    auto rows = split (area.width ());
    if (m_fill && !m_uniform && rows.size () > 1)
      {
        // as many rows as needed, but with the items shared out evenly among them (no row
        // of one lonely group stretched across the whole width)
        int lo = 0, hi = area.width ();
        for (auto * item : visible) lo = qMax (lo, widthOf (item));
        while (lo < hi)
          {
            int const mid = (lo + hi) / 2;
            if (split (mid).size () <= rows.size ()) hi = mid;
            else lo = mid + 1;
          }
        rows = split (lo);
      }

    int y = area.top ();
    for (int r = 0; r < rows.size (); ++r)
      {
        auto const& items = rows[r];
        int rowHeight = 0;
        for (auto * item : items) rowHeight = qMax (rowHeight, item->sizeHint ().height ());
        if (apply)
          {
            QList<int> widths;
            int used = 0;
            for (auto * item : items)
              {
                widths << widthOf (item);
                used += widths.last ();
              }
            used += m_hSpace * (items.size () - 1);
            if (m_uniform && columns > 0)
              {
                // equal columns across the whole width, rows aligned under each other
                int const cell = (area.width () - m_hSpace * (columns - 1)) / columns;
                for (auto& w : widths) w = qMax (w, cell);
              }
            int gap = m_hSpace;
            if (!m_uniform && m_fill && used < area.width ())
              {
                // share the room left over: every item grows by the same share, up to 3/5 of
                // its own width (a group drawn twice as wide as it needs looks empty); what is
                // left then goes between the items, so that the row still ends at the right edge
                int spare = area.width () - used;
                int growable = 0;
                auto room = [&] (int i) {
                  auto * item = items[i];
                  return qMax (0, qMin (item->maximumSize ().width (), widths[i] * 8 / 5) - widths[i]);
                };
                for (int i = 0; i < items.size (); ++i)
                  if (room (i) > 0) ++growable;
                for (int i = 0; i < items.size () && growable > 0; ++i)
                  {
                    int const r = room (i);
                    if (!r) continue;
                    int const add = qMin (spare / growable, r);
                    widths[i] += add;
                    spare -= add;
                    --growable;
                  }
                if (items.size () > 1) gap += spare / (items.size () - 1);
              }
            int cx = area.left ();
            for (int i = 0; i < items.size (); ++i)
              {
                auto * item = items[i];
                int const w = qMin (widths[i], area.right () + 1 - cx);
                int h = rowHeight;
                if (!(item->expandingDirections () & Qt::Vertical) && !item->hasHeightForWidth ())
                  h = qMin (rowHeight, qMax (item->sizeHint ().height (), item->minimumSize ().height ()));
                if (item->hasHeightForWidth ()) h = qMax (h, item->heightForWidth (w));
                item->setGeometry (QRect {cx, y + (rowHeight - h) / 2, w, h});
                cx += w + gap;
              }
          }
        y += rowHeight + (r + 1 < rows.size () ? m_vSpace : 0);
      }
    return y - area.top () + m.top () + m.bottom ();
  }

  QList<QLayoutItem *> m_items;
  int m_hSpace;
  int m_vSpace;
  bool m_uniform {false};
  bool m_fill {false};
  int m_maxColumns {0};
};

namespace DubxFlowDetail
{
  // follows the owner's resizes and sets its minimum height
  class Tracker final
    : public QObject
  {
  public:
    explicit Tracker (QWidget * owner) : QObject {owner}, m_owner {owner} {owner->installEventFilter (this);}

    bool eventFilter (QObject * o, QEvent * e) override
    {
      if (o == m_owner && (e->type () == QEvent::Resize || e->type () == QEvent::LayoutRequest
                           || e->type () == QEvent::Show))
        {
          if (auto * l = m_owner->layout ())
            {
              int const h = l->heightForWidth (m_owner->width ());
              if (h > 0 && h != m_owner->minimumHeight ()) m_owner->setMinimumHeight (h);
            }
        }
      return QObject::eventFilter (o, e);
    }

  private:
    QWidget * m_owner;
  };
}

inline void DubxFlowLayout::track (QWidget * owner)
{
  if (!owner || owner->property ("dubxFlowTracked").toBool ()) return;
  owner->setProperty ("dubxFlowTracked", true);
  new DubxFlowDetail::Tracker {owner};
}

#endif
