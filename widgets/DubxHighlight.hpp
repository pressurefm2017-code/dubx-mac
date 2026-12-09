// -*- Mode: C++ -*-
#ifndef DUBX_HIGHLIGHT_HPP_
#define DUBX_HIGHLIGHT_HPP_

// Decode highlighting in the modern looks.
//
// The highlight colours of Settings > Colors are kept exactly as the user configured them;
// here they are turned, at drawing time, into a row that belongs to the look:
//
//   - a tinted row ground (the look's panel with some of the colour mixed in),
//   - an accent edge in the same hue (left for what was received, right for what I sent),
//   - a chip behind the key token ("CQ", a callsign highlighted on its own),
//   - a text colour that reads on that ground (WCAG contrast 7:1, never below 4.5:1).
//
// The hue of the configured colour is kept, so a colour still means what the user made it
// mean; its strength (pale "on band" colours against vivid ones) becomes the strength of the
// tint.  The classic look does not come here at all.

#include <QColor>
#include <QRectF>
#include <QStyledItemDelegate>

#include "DubxTheme.hpp"

class QPainter;

namespace DubxHighlight
{
  enum class Kind {Plain, CQ, MyCall, Tx};

  struct RowStyle
  {
    Kind kind {Kind::Plain};
    QColor row;         // opaque row ground; invalid: the pane's own
    QColor edge;        // accent edge; invalid: none
    QColor text;        // text; invalid: the look's own text colour
    QColor chip;        // ground of the key token; invalid: none
    QColor chipText;
    QColor glow;        // the colour a new row lights up in
    bool outgoing {false};   // the edge goes on the right: my own transmission
  };

  struct TokenStyle
  {
    QColor chip;        // invalid: no ground, only the text colour
    QColor text;        // invalid: as the row
  };

  double luminance (QColor const&);                   // WCAG relative luminance
  double contrast (QColor const&, QColor const&);     // WCAG contrast ratio, 1 ... 21

  // The row for the configured colours (either may be invalid: not set).  look: Dark or Light.
  RowStyle rowStyle (QColor const& background, QColor const& foreground, Kind, DubxTheme::Look look);
  // A token highlighted on its own inside a row (a callsign): colours as given by the caller.
  TokenStyle tokenStyle (QColor const& background, QColor const& foreground, RowStyle const& row,
                         DubxTheme::Look look);
  // The ground the text of a row lies on.
  QColor ground (RowStyle const&, DubxTheme::Look look);

  int edgeWidth ();
  // Drawing, shared by the decode panes and the preview in Settings > Colors.
  void paintRow (QPainter&, QRectF const& row, RowStyle const&);
  void paintChip (QPainter&, QRectF const& token, QColor const& fill);
  // A new row: 0 ... 1 through its arrival; ground is what lies under the row.
  void paintArrival (QPainter&, QRectF const& row, RowStyle const&, QColor const& ground, qreal progress);
  int arrivalDuration (RowStyle const&);              // ms

  // The rules list of Settings > Colors, drawn as the panes will draw each rule.  In the
  // classic look it is the plain delegate.
  class RuleDelegate final
    : public QStyledItemDelegate
  {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint (QPainter *, QStyleOptionViewItem const&, QModelIndex const&) const override;
  };
}

#endif
