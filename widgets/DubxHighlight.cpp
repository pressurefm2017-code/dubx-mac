#include "DubxHighlight.hpp"

#include <cmath>

#include <QApplication>
#include <QBrush>
#include <QHash>
#include <QPair>
#include <QLinearGradient>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionViewItem>

#include "models/DecodeHighlightingModel.hpp"

namespace DubxHighlight
{
namespace
{
  double const wantedContrast {7.};       // WCAG AAA for text; 4.5 (AA) is the floor

  double channel (double c)
  {
    return c <= 0.03928 ? c / 12.92 : std::pow ((c + 0.055) / 1.055, 2.4);
  }

  QColor mix (QColor const& a, QColor const& b, qreal t)
  {
    return QColor::fromRgbF (a.redF () + (b.redF () - a.redF ()) * t,
                             a.greenF () + (b.greenF () - a.greenF ()) * t,
                             a.blueF () + (b.blueF () - a.blueF ()) * t);
  }

  // A hue and saturation at a wanted relative luminance.  For a fixed hue and saturation
  // the luminance grows with the HSL lightness, so it can be bisected.
  QColor atLuminance (qreal hue, qreal saturation, double target)
  {
    double lo {0.}, hi {1.};
    for (int i = 0; i < 18; ++i)
      {
        auto const mid = .5 * (lo + hi);
        if (luminance (QColor::fromHslF (hue, saturation, mid)) < target) lo = mid; else hi = mid;
      }
    return QColor::fromHslF (hue, saturation, .5 * (lo + hi));
  }

  qreal chroma (QColor const& c)
  {
    auto const hsv = c.toHsv ();
    return hsv.saturationF () * hsv.valueF ();
  }

  // A colour that carries a hue; greys, black and white carry only a lightness.
  bool chromatic (QColor const& c)
  {
    if (!c.isValid ()) return false;
    auto const hsv = c.toHsv ();
    return hsv.hueF () >= 0. && hsv.saturationF () >= 0.15 && chroma (c) >= 0.05;
  }

  // The wanted colour if it reads on the ground, otherwise the nearest lighter (on a dark
  // ground) or darker one of the same hue that does.  White and black always reach 4.5:1.
  QColor readable (QColor const& wanted, QColor const& on, double target = wantedContrast)
  {
    if (contrast (wanted, on) >= target) return wanted;
    bool const lighten = luminance (on) < 0.18;
    auto const hsl = wanted.toHsl ();
    qreal h = hsl.hslHueF (), s = hsl.hslSaturationF ();
    if (h < 0.) {h = 0.; s = 0.;}
    double limit = lighten ? 1. : 0.;
    if (contrast (QColor::fromHslF (h, s, limit), on) < target) return QColor::fromHslF (h, s, limit);
    double from = hsl.lightnessF ();
    for (int i = 0; i < 18; ++i)
      {
        auto const mid = .5 * (from + limit);
        if (contrast (QColor::fromHslF (h, s, mid), on) >= target) limit = mid; else from = mid;
      }
    return QColor::fromHslF (h, s, limit);
  }

  struct Accent
  {
    qreal hue;
    qreal saturation;
    double edge;        // relative luminance of the accent edge
    double chip;        // ... of the chip behind a key token
    double glow;        // ... of the light a new row comes in with
  };

  // Every hue is at its most colourful at a luminance of its own (a red is a red at 0.2, a
  // yellow only above 0.6), so the accents follow the hue instead of sharing one luminance:
  // at one luminance the reds go pale and the yellows olive.
  Accent accentOf (QColor const& c, DubxTheme::Look look)
  {
    auto const hsl = c.toHsl ();
    qreal degrees = hsl.hslHueF () * 360.;
    // a pure yellow as a tint is an olive; a little towards amber it is a gold
    degrees -= 12. * qMax (0., 1. - std::abs (degrees - 60.) / 15.);
    Accent a;
    a.hue = degrees / 360.;
    auto const natural = luminance (QColor::fromHsvF (a.hue, 1., 1.));
    if (look == DubxTheme::Look::Light)
      {
        a.saturation = qBound (0.55, hsl.hslSaturationF (), 0.95);
        a.edge = 0.12 + 0.22 * natural;
        a.chip = 0.085;                     // deep, for white text
        a.glow = a.edge + 0.10;
      }
    else
      {
        a.saturation = qBound (0.50, hsl.hslSaturationF (), 0.80);   // a full saturation is a neon on a dark pane
        a.edge = 0.22 + 0.38 * natural;
        a.chip = a.edge + 0.06;             // bright, for dark text
        a.glow = a.edge + 0.12;
      }
    return a;
  }

  // How much of the row the colour takes: vivid colours more than the pale "on band" ones.
  qreal strengthOf (QColor const& c, Kind kind)
  {
    auto strength = 0.55 + 0.45 * qBound (0., (chroma (c) - 0.10) / 0.75, 1.);
    switch (kind)
      {
      case Kind::CQ: strength = qMax (strength, 0.85); break;
      case Kind::MyCall: strength = 1.; break;          // somebody calls me: nothing matters more
      case Kind::Tx: strength = qMax (strength, 0.80); break;
      case Kind::Plain: break;
      }
    return strength;
  }

  RowStyle makeRowStyle (QColor const& background, QColor const& foreground, Kind kind, DubxTheme::Look look)
  {
    auto const& c = DubxTheme::colorsFor (look);
    bool const light = look == DubxTheme::Look::Light;
    RowStyle style;
    style.kind = kind;
    style.outgoing = kind == Kind::Tx;
    bool const haveGround = background.isValid () && background.alpha () > 0;

    if (haveGround && chromatic (background))
      {
        auto const accent = accentOf (background, look);
        auto const strength = strengthOf (background, kind);
        auto const edge = atLuminance (accent.hue, accent.saturation, accent.edge);
        auto t = (light ? 0.24 : 0.30) * strength;
        style.row = mix (c.panel, edge, t);
        while (contrast (c.text, style.row) < wantedContrast && t > 0.08)
          {
            t -= 0.01;
            style.row = mix (c.panel, edge, t);
          }
        style.edge = mix (style.row, edge, 0.55 + 0.45 * strength);
        style.chip = atLuminance (accent.hue, accent.saturation, accent.chip);
        style.chipText = readable (light ? QColor {Qt::white} : c.bg, style.chip);
        style.glow = atLuminance (accent.hue, accent.saturation, accent.glow);
      }
    else if (haveGround)
      {
        // a grey: a quiet band, lighter or darker as the grey is
        auto const lightness = background.lightnessF ();
        auto k = light ? 0.05 + 0.13 * (1. - lightness) : 0.10 + 0.10 * lightness;
        style.row = mix (c.panel, c.text, k);
        while (contrast (c.text, style.row) < wantedContrast && k > 0.04)
          {
            k -= 0.01;
            style.row = mix (c.panel, c.text, k);
          }
        if (kind != Kind::Plain)
          {
            style.edge = mix (style.row, c.text, 0.55);
            style.chip = mix (c.panel, c.text, light ? 0.78 : 0.70);
            style.chipText = readable (c.panel, style.chip);
            style.glow = c.text;
          }
        else
          {
            style.glow = c.muted;
          }
      }

    auto const on = style.row.isValid () ? style.row : c.panel;
    if (chromatic (foreground))
      {
        style.text = readable (foreground, on);
      }
    else if (style.row.isValid () || foreground.isValid ())
      {
        style.text = readable (c.text, on);
      }
    return style;
  }
}

double luminance (QColor const& c)
{
  return 0.2126 * channel (c.redF ()) + 0.7152 * channel (c.greenF ()) + 0.0722 * channel (c.blueF ());
}

double contrast (QColor const& a, QColor const& b)
{
  auto const la = luminance (a);
  auto const lb = luminance (b);
  return (qMax (la, lb) + 0.05) / (qMin (la, lb) + 0.05);
}

RowStyle rowStyle (QColor const& background, QColor const& foreground, Kind kind, DubxTheme::Look look)
{
  if (look == DubxTheme::Look::Classic) look = DubxTheme::Look::Dark;
  // the same few colours come again for every row and every repaint
  static QHash<QPair<quint64, int>, RowStyle> cache;
  auto const key = qMakePair ((quint64 (background.isValid () ? background.rgba () : 0u) << 32)
                              | quint64 (foreground.isValid () ? foreground.rgba () : 0u),
                              (background.isValid () ? 1 : 0) | (foreground.isValid () ? 2 : 0)
                              | (static_cast<int> (kind) << 2) | (static_cast<int> (look) << 5));
  auto const hit = cache.constFind (key);
  if (hit != cache.constEnd ()) return hit.value ();
  if (cache.size () > 512) cache.clear ();
  auto const style = makeRowStyle (background, foreground, kind, look);
  cache.insert (key, style);
  return style;
}

QColor ground (RowStyle const& row, DubxTheme::Look look)
{
  return row.row.isValid () ? row.row : DubxTheme::colorsFor (look).panel;
}

TokenStyle tokenStyle (QColor const& background, QColor const& foreground, RowStyle const& row,
                       DubxTheme::Look look)
{
  if (look == DubxTheme::Look::Classic) look = DubxTheme::Look::Dark;
  auto const& c = DubxTheme::colorsFor (look);
  bool const light = look == DubxTheme::Look::Light;
  TokenStyle token;
  if (background.isValid () && background.alpha () > 0)
    {
      if (chromatic (background))
        {
          auto const accent = accentOf (background, look);
          token.chip = atLuminance (accent.hue, accent.saturation, accent.chip);
        }
      else
        {
          token.chip = mix (c.panel, c.text, light ? 0.78 : 0.70);
        }
      token.text = readable (chromatic (foreground) ? foreground : (light ? QColor {Qt::white} : c.bg), token.chip);
    }
  else if (foreground.isValid ())
    {
      token.text = readable (chromatic (foreground) ? foreground : c.text, ground (row, look));
    }
  return token;
}

int edgeWidth ()
{
  return 3;
}

void paintRow (QPainter& p, QRectF const& rect, RowStyle const& style)
{
  if (style.row.isValid ()) p.fillRect (rect, style.row);
  if (style.edge.isValid ())
    {
      QRectF edge {rect};
      edge.setWidth (edgeWidth ());
      if (style.outgoing) edge.moveRight (rect.right ());
      p.fillRect (edge, style.edge);
    }
}

void paintChip (QPainter& p, QRectF const& token, QColor const& fill)
{
  if (!fill.isValid () || token.width () <= 0.) return;
  p.save ();
  p.setRenderHint (QPainter::Antialiasing);
  p.setPen (Qt::NoPen);
  p.setBrush (fill);
  auto const pad = qMin (3.5, token.height () * 0.2);
  auto const r = token.adjusted (-pad, 1., pad, -1.);
  auto const radius = qMin (r.height () / 2., 4.5);
  p.drawRoundedRect (r, radius, radius);
  p.restore ();
}

int arrivalDuration (RowStyle const& style)
{
  if (style.kind == Kind::CQ || style.kind == Kind::MyCall) return 640;
  return style.glow.isValid () ? 480 : 340;
}

void paintArrival (QPainter& p, QRectF const& rect, RowStyle const& style, QColor const& under, qreal progress)
{
  progress = qBound (0., progress, 1.);
  // the row comes out of the pane: its text and ground clear up first ...
  auto const clearing = qMin (1., progress / 0.6);
  auto const veil = std::pow (1. - clearing, 3.);
  if (veil > 0.004)
    {
      QColor cover {under};
      cover.setAlphaF (0.82 * veil);
      p.fillRect (rect, cover);
    }
  // ... while a highlighted one lights up from its edge and settles
  if (style.glow.isValid ())
    {
      auto const peak = style.kind == Kind::CQ ? 0.50 : style.kind == Kind::MyCall ? 0.44 : 0.26;
      auto const level = peak * (1. - progress) * (1. - progress);
      if (level > 0.004)
        {
          QColor inner {style.glow}, outer {style.glow};
          inner.setAlphaF (level);
          outer.setAlphaF (level * 0.12);
          QLinearGradient sweep {style.outgoing ? rect.topRight () : rect.topLeft (),
                                 style.outgoing ? rect.topLeft () : rect.topRight ()};
          sweep.setColorAt (0., inner);
          sweep.setColorAt (0.75, outer);
          sweep.setColorAt (1., outer);
          p.fillRect (rect, sweep);
        }
    }
}

void RuleDelegate::paint (QPainter * p, QStyleOptionViewItem const& option, QModelIndex const& index) const
{
  if (!DubxTheme::modern ())
    {
      QStyledItemDelegate::paint (p, option, index);
      return;
    }
  QStyleOptionViewItem opt {option};
  initStyleOption (&opt, index);
  auto const colourOf = [&index] (int role) {
    auto const v = index.data (role);
    if (!v.canConvert<QBrush> ()) return QColor {};
    auto const brush = v.value<QBrush> ();
    return brush.style () == Qt::NoBrush ? QColor {} : brush.color ();
  };
  using Highlight = DecodeHighlightingModel::Highlight;
  auto kind = Kind::Plain;
  auto const type = index.data (DecodeHighlightingModel::TypeRole);
  if (type.isValid ())
    {
      switch (static_cast<Highlight> (type.toInt ()))
        {
        case Highlight::CQ: kind = Kind::CQ; break;
        case Highlight::MyCall: kind = Kind::MyCall; break;
        case Highlight::Tx: kind = Kind::Tx; break;
        default: break;
        }
    }
  auto const look = DubxTheme::look ();
  auto const& c = DubxTheme::colorsFor (look);
  auto const style = rowStyle (colourOf (Qt::BackgroundRole), colourOf (Qt::ForegroundRole), kind, look);
  auto const * widget = opt.widget;
  auto * const s = widget ? widget->style () : QApplication::style ();

  p->save ();
  p->setClipRect (opt.rect);
  p->fillRect (opt.rect, c.panel);                      // as a decode pane, whatever the list's own ground
  paintRow (*p, opt.rect, style);

  // the check box, drawn by the style; the text is drawn here, as a decode row is
  auto const text = opt.text;
  auto const textRect = s->subElementRect (QStyle::SE_ItemViewItemText, &opt, widget);
  opt.text.clear ();
  opt.backgroundBrush = Qt::NoBrush;
  bool const selected = opt.state & QStyle::State_Selected;
  opt.state &= ~(QStyle::State_Selected | QStyle::State_HasFocus | QStyle::State_MouseOver);
  s->drawControl (QStyle::CE_ItemViewItem, &opt, p, widget);

  p->setFont (opt.font);
  QFontMetricsF const metrics {opt.font};
  auto const margin = s->pixelMetric (QStyle::PM_FocusFrameHMargin, &opt, widget) + 1;
  QRectF line {textRect};
  line.adjust (margin, 0, -margin, 0);
  auto const rowText = style.text.isValid () ? style.text : c.text;
  QString const key {"CQ"};
  if (kind == Kind::CQ && style.chip.isValid () && text.startsWith (key)
      && (text.size () == key.size () || text.at (key.size ()).isSpace ()))
    {
      QRectF token {line.left (), line.center ().y () - metrics.height () / 2., metrics.horizontalAdvance (key),
                    metrics.height ()};
      paintChip (*p, token, style.chip);
      p->setPen (style.chipText);
      p->drawText (token, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, key);
      line.setLeft (token.right ());
      p->setPen (rowText);
      p->drawText (line, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                   metrics.elidedText (text.mid (key.size ()), Qt::ElideRight, line.width ()));
    }
  else
    {
      p->setPen (rowText);
      p->drawText (line, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                   metrics.elidedText (text, Qt::ElideRight, line.width ()));
    }
  if (selected)
    {
      // the chosen rule: a ring, so that its colours stay visible
      p->setRenderHint (QPainter::Antialiasing);
      p->setPen (QPen {c.rx, 1.5});
      p->setBrush (Qt::NoBrush);
      p->drawRoundedRect (QRectF {opt.rect}.adjusted (1., 1., -1., -1.), 4., 4.);
    }
  p->restore ();
}
}
