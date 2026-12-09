#include "TxDriveSlider.hpp"

#include <cmath>

#include <QCursor>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QVariantAnimation>

#include "DubxTheme.hpp"

namespace
{
  constexpr int minor_tick_interval = 50;
  // Minimum HSL lightness difference (0-255) between scale and background.
  constexpr int min_scale_contrast = 40;
  constexpr int major_tick_interval = 100;   // 10 dB
  constexpr int label_gap = 2;
  constexpr int label_clear = 6;             // between the thumb and the dB numbers, modern looks

  QFont labelFont (QFont const& f)
  {
    // QFont::pointSizeF () is -1 for a font sized in pixels: scaledFont knows both
    return DubxTheme::scaledFont (f, 0.8, 6.5);
  }

  QColor blend (QColor const& a, QColor const& b, qreal t)
  {
    t = qBound<qreal> (0., t, 1.);
    return QColor::fromRgbF (a.redF () + (b.redF () - a.redF ()) * t,
                             a.greenF () + (b.greenF () - a.greenF ()) * t,
                             a.blueF () + (b.blueF () - a.blueF ()) * t);
  }
}

TxDriveSlider::TxDriveSlider (QWidget * parent)
  : QSlider {parent}
  , m_glide {new QVariantAnimation {this}}
  , m_shown {0}
{
  m_glide->setDuration (240);
  m_glide->setEasingCurve (QEasingCurve::OutCubic);
  connect (m_glide, &QVariantAnimation::valueChanged, this, [this] (QVariant const& v) {
    m_shown = v.toInt ();
    update ();
  });
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  // One-sided ticks preserve the native ticked handle and matching hit geometry.
  setTickPosition (QSlider::TicksRight);
  setTickInterval (minor_tick_interval);
#endif
}

QColor TxDriveSlider::scaleColor (QPalette const& palette)
{
  // Some application styles use an accent color for Mid. This scale conveys
  // attenuation positions, not a filled level, so retain its lightness while
  // removing hue and saturation. A light desktop palette can put Mid too near
  // the window background for the translucent scale to show, so fall back to
  // the text color there.
  auto lightness = palette.color (QPalette::Mid).lightness ();
  if (qAbs (lightness - palette.color (QPalette::Window).lightness ()) < min_scale_contrast)
    {
      lightness = palette.color (QPalette::WindowText).lightness ();
    }
  return QColor::fromHsl (0, 0, lightness);
}

QSize TxDriveSlider::sizeHint () const
{
  auto size = QSlider::sizeHint ();
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
  // the ticks on both sides, and on the left the dB numbers
  size.rwidth () += qMax (12, 2 * (labelWidth (true) + (DubxTheme::modern () ? label_clear : label_gap)));
#else
  // the modern looks draw the numbers on every platform; one-sided ticks move the groove
  if (DubxTheme::modern ()) size.rwidth () += qMax (12, 2 * (labelWidth (true) + label_clear)) + 8;
#endif
  return size;
}

QString TxDriveSlider::majorLabel (int value, bool signedLabels) const
{
  // the value is attenuation in tenths of a dB
  auto const db = value / 10;
  if (!db) return QStringLiteral ("0");
  return signedLabels ? QString {QChar (0x2212)} + QString::number (db) : QString::number (db);
}

int TxDriveSlider::labelWidth (bool signedLabels) const
{
  QFontMetrics const fm {labelFont (font ())};
  int width = 0;
  for (auto value = minimum (); value <= maximum (); value += major_tick_interval)
    {
      width = qMax (width, fm.horizontalAdvance (majorLabel (value, signedLabels)));
    }
  return width;
}

void TxDriveSlider::sliderChange (SliderChange change)
{
  if (change == SliderValueChange)
    {
      auto const target = value ();
      bool const jump = qAbs (target - m_shown) > 2 * singleStep () + pageStep () / 2;
      if (DubxTheme::animations () && jump && !isSliderDown () && isVisible ())
        {
          m_glide->stop ();
          m_glide->setStartValue (m_shown);
          m_glide->setEndValue (target);
          m_glide->start ();
        }
      else
        {
          m_glide->stop ();
          m_shown = target;
        }
    }
  else if (change == SliderRangeChange)
    {
      m_glide->stop ();
      m_shown = value ();
    }
  QSlider::sliderChange (change);
}

QSize TxDriveSlider::minimumSizeHint () const
{
  auto size = QSlider::minimumSizeHint ();
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
  size.rwidth () += 12;
#endif
  return size;
}

void TxDriveSlider::paintModern ()
{
  auto const& c = DubxTheme::colors ();
  QStyleOptionSlider option;
  initStyleOption (&option);
  if (m_glide->state () == QAbstractAnimation::Running) option.sliderPosition = option.sliderValue = m_shown;

  // the places come from the style, so that what is painted is what the mouse takes hold of
  auto const groove = style ()->subControlRect (QStyle::CC_Slider, &option, QStyle::SC_SliderGroove, this);
  auto const handle = style ()->subControlRect (QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this);
  auto endpoint = option;
  endpoint.sliderPosition = endpoint.sliderValue = minimum ();
  auto const yMinimum = style ()->subControlRect (QStyle::CC_Slider, &endpoint, QStyle::SC_SliderHandle, this).center ().y () + .5;
  endpoint.sliderPosition = endpoint.sliderValue = maximum ();
  auto const yMaximum = style ()->subControlRect (QStyle::CC_Slider, &endpoint, QStyle::SC_SliderHandle, this).center ().y () + .5;
  if (qFuzzyCompare (yMinimum, yMaximum)) return;
  auto const yOf = [&] (int value) {
    return yMinimum + (yMaximum - yMinimum) * double (value - minimum ()) / double (maximum () - minimum ());
  };

  QPainter p {this};
  auto const dpr = devicePixelRatioF ();
  auto const snap = [dpr] (double v) {return std::floor (v * dpr + 1e-6) / dpr;};
  auto const px = qMax (1., std::round (dpr)) / dpr;
  bool const enabled = isEnabled ();
  double const cx = groove.center ().x () + .5;
  double const handleY = handle.center ().y () + .5;
  bool const hovered = enabled && underMouse () && handle.adjusted (-2, -2, 2, 2).contains (mapFromGlobal (QCursor::pos ()));
  bool const pressed = enabled && isSliderDown ();

  // the groove, and in it the drive that is left: from full attenuation up to the handle
  p.setRenderHint (QPainter::Antialiasing, true);
  auto const grooveWidth = std::round (4. * dpr) / dpr;
  auto const top = qMin (yMinimum, yMaximum);
  auto const bottom = qMax (yMinimum, yMaximum);
  QRectF const grooveRect {snap (cx - grooveWidth / 2.), top - grooveWidth / 2., grooveWidth, bottom - top + grooveWidth};
  // (on the light ground an inset groove a tone darker than the card, as the level meter's track)
  p.setPen (QPen {DubxTheme::dark () ? c.border : blend (c.borderStrong, c.muted, .30), px});
  p.setBrush (DubxTheme::dark () ? c.bg : blend (c.raised, c.borderStrong, .30));
  p.drawRoundedRect (grooveRect, grooveWidth / 2., grooveWidth / 2.);
  auto const accent = enabled ? c.rx : c.faint;
  QRectF filled {grooveRect.left (), qMin (handleY, yMaximum) - (handleY < yMaximum ? 0. : grooveWidth / 2.), grooveWidth, 0.};
  filled.setBottom (qMax (handleY, yMaximum) + (handleY < yMaximum ? grooveWidth / 2. : 0.));
  p.setPen (Qt::NoPen);
  p.setBrush (accent);
  if (std::abs (handleY - yMaximum) > 1.) p.drawRoundedRect (filled, grooveWidth / 2., grooveWidth / 2.);

  // ticks at the right, dB numbers at the left; without room for the numbers, ticks at both sides
  auto const handleWidth = qMin (handle.width (), 16);
  auto const label_font = labelFont (font ());
  QFontMetricsF const label_metrics {label_font, this};
  auto const room = int (cx) - handleWidth / 2 - label_clear;
  int labels = 0;   // 0 none, 1 unsigned, 2 signed
  if (room >= labelWidth (true) + label_gap) labels = 2;
  else if (room >= labelWidth (false) + label_gap) labels = 1;
  auto const tickStart = snap (cx + handleWidth / 2. + 2.);
  p.setRenderHint (QPainter::Antialiasing, false);
  p.setFont (label_font);
  for (auto value = minimum (); value <= maximum (); value += minor_tick_interval)
    {
      auto const y = snap (yOf (value));
      bool const major = value % major_tick_interval == 0;
      auto const length = major ? 5. : 3.;
      auto const colour = major ? (enabled ? c.muted : c.faint) : c.faint;
      p.fillRect (QRectF {tickStart, y, length, px}, colour);
      if (!labels) p.fillRect (QRectF {snap (cx - handleWidth / 2. - 2. - length), y, length, px}, colour);
      if (labels && major)
        {
          p.setRenderHint (QPainter::TextAntialiasing, true);
          p.setPen (enabled ? c.muted : c.disabled);
          auto const text = majorLabel (value, labels == 2);
          // right-aligned to one edge, the digits centred on their tick
          p.drawText (QPointF {cx - handleWidth / 2. - label_clear - label_metrics.horizontalAdvance (text),
                               y + px / 2. + label_metrics.capHeight () / 2.}, text);
          p.setPen (Qt::NoPen);
        }
    }

  // the handle: a thumb with a grip line; it lights up under the pointer and when held
  p.setRenderHint (QPainter::Antialiasing, true);
  auto const thumbHeight = qMin (double (handle.height ()), 12.);
  QRectF thumb {cx - handleWidth / 2., handleY - thumbHeight / 2., double (handleWidth), thumbHeight};
  thumb = QRectF {QPointF {snap (thumb.left ()) + px / 2., snap (thumb.top ()) + px / 2.},
                  QPointF {snap (thumb.right ()) - px / 2., snap (thumb.bottom ()) - px / 2.}};
  if (hasFocus () && (option.state & QStyle::State_KeyboardFocusChange))
    {
      // keyboard focus: a ring around the thumb
      p.setPen (QPen {c.rx, 2.});
      p.setBrush (Qt::NoBrush);
      p.drawRoundedRect (thumb.adjusted (-2.5, -2.5, 2.5, 2.5), 6.5, 6.5);
    }
  // the thumb's edge is what sets it off from the ground: 3:1 at least
  QColor fill = DubxTheme::dark () ? c.raisedHover : c.panel;
  QColor edge = c.muted;
  if (!enabled)
    {
      // off, and still plainly a thumb
      fill = c.panel;
      edge = c.faint;
    }
  else if (pressed)
    {
      fill = DubxTheme::tintBackground (c.rx, true);
      edge = c.rx;
    }
  else if (hovered)
    {
      fill = blend (fill, c.text, DubxTheme::dark () ? 0.10 : 0.04);
      edge = c.rx;
    }
  QLinearGradient g {thumb.topLeft (), thumb.bottomLeft ()};
  g.setColorAt (0., fill.lighter (DubxTheme::dark () ? 112 : 100));
  g.setColorAt (1., fill);
  p.setPen (QPen {edge, px});
  p.setBrush (g);
  p.drawRoundedRect (thumb, 4., 4.);
  p.setRenderHint (QPainter::Antialiasing, false);
  auto const grip = enabled ? (pressed || hovered ? c.rx : c.muted) : c.faint;
  p.fillRect (QRectF {snap (cx - 3.), snap (handleY - px / 2.), 6., px}, grip);
}

void TxDriveSlider::paintEvent (QPaintEvent * event)
{
  if (DubxTheme::modern () && orientation () == Qt::Vertical && maximum () > minimum ())
    {
      paintModern ();
      return;
    }
#ifdef Q_OS_WIN
  if (!property ("wsjtxDarkStyle").toBool ())
    {
      QSlider::paintEvent (event);
      return;
    }
#endif
  if (orientation () != Qt::Vertical || maximum () <= minimum ())
    {
      QSlider::paintEvent (event);
      return;
    }

  QStyleOptionSlider option;
  initStyleOption (&option);
  if (m_glide->state () == QAbstractAnimation::Running)
    {
      option.sliderPosition = option.sliderValue = m_shown;
    }

  auto const groove = style ()->subControlRect (QStyle::CC_Slider, &option, QStyle::SC_SliderGroove, this);
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  // Style-reported handle endpoints keep painting aligned with interaction geometry.
  auto endpoint = option;
  endpoint.sliderPosition = endpoint.sliderValue = minimum ();
  auto const minimum_y = style ()->subControlRect (QStyle::CC_Slider, &endpoint, QStyle::SC_SliderHandle, this).center ().y ();
  endpoint.sliderPosition = endpoint.sliderValue = maximum ();
  auto const maximum_y = style ()->subControlRect (QStyle::CC_Slider, &endpoint, QStyle::SC_SliderHandle, this).center ().y ();
  auto const groove_top = qMin (minimum_y, maximum_y);
  auto const span = qAbs (maximum_y - minimum_y);
#else
  auto const handle = style ()->subControlRect (QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this);
  auto const span = qMax (0, groove.height () - handle.height ());
  auto const groove_top = groove.top () + handle.height () / 2;
#endif
  if (span == 0)
    {
      QSlider::paintEvent (event);
      return;
    }

  auto const groove_x = groove.center ().x ();
  auto const groove_bottom = groove_top + span;
  auto const tick_gap = 4;

  QPainter painter {this};

  auto const neutral_mid = scaleColor (palette ());
  auto groove_color = neutral_mid;
  groove_color.setAlpha (120);
  painter.setRenderHint (QPainter::Antialiasing, true);
  painter.setPen (QPen {groove_color, 3, Qt::SolidLine, Qt::RoundCap});
  painter.drawLine (groove_x, groove_top, groove_x, groove_bottom);

  auto tick_color = neutral_mid;
  tick_color.setAlpha (190);
  painter.setRenderHint (QPainter::Antialiasing, false);
  painter.setPen (QPen {tick_color, 1});

#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
  // numbers to the left of the handle, where there is room for them
  QStyleOptionSlider handle_option = option;
  auto const handle_width = style ()->subControlRect (QStyle::CC_Slider, &handle_option, QStyle::SC_SliderHandle, this).width ();
  auto const room = groove_x - handle_width / 2 - 1;
  int labels = 0;   // 0 none, 1 unsigned, 2 signed
  if (room >= labelWidth (true) + label_gap) labels = 2;
  else if (room >= labelWidth (false) + label_gap) labels = 1;
  auto const label_font = labelFont (font ());
  QFontMetrics const label_metrics {label_font};
  auto label_color = palette ().color (QPalette::WindowText);
  if (DubxTheme::modern ()) label_color = DubxTheme::colors ().muted;
#else
  int const labels = 0;
#endif

  for (auto value = minimum (); value <= maximum (); value += minor_tick_interval)
    {
      auto const position = QStyle::sliderPositionFromValue (minimum (), maximum (), value, span, option.upsideDown);
      auto const y = groove_top + position;
      auto const is_major_tick = value % major_tick_interval == 0;
      auto const tick_length = is_major_tick ? 5 : 3;
      if (!labels || !is_major_tick)
        {
          painter.drawLine (groove_x - tick_gap - tick_length, y, groove_x - tick_gap, y);
        }
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
      painter.drawLine (groove_x + tick_gap, y, groove_x + tick_gap + tick_length, y);
      if (labels && is_major_tick)
        {
          painter.save ();
          painter.setRenderHint (QPainter::TextAntialiasing, true);
          painter.setFont (label_font);
          painter.setPen (label_color);
          auto const text = majorLabel (value, labels == 2);
          auto const right = groove_x - handle_width / 2 - 1;
          QRect const box {right - label_metrics.horizontalAdvance (text) - 1, y - label_metrics.height () / 2,
                           label_metrics.horizontalAdvance (text) + 1, label_metrics.height ()};
          painter.drawText (box, Qt::AlignRight | Qt::AlignVCenter, text);
          painter.restore ();
        }
#endif
    }

  option.subControls = QStyle::SC_SliderHandle;
#if !defined(Q_OS_MACOS)
  // QStyleSheetStyle may paint its highlighted add/sub-page even when only the
  // handle subcontrol is requested. Keep that painting inside the handle so it
  // cannot cover the neutral attenuation scale.
  auto const handle_rect = style ()->subControlRect (
    QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this);
  painter.setClipRect (handle_rect, Qt::IntersectClip);
#else
  if (property ("wsjtxDarkStyle").toBool ())
    {
      auto const handle_rect = style ()->subControlRect (
        QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this);
      painter.setClipRect (handle_rect, Qt::IntersectClip);
    }
#endif
  style ()->drawComplexControl (QStyle::CC_Slider, &option, &painter, this);
}
