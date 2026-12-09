#include "DubxStyle.hpp"

#include <cmath>

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QCursor>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QStyleFactory>
#include <QStyleOption>
#include <QTimer>
#include <QToolButton>
#include <QVariantAnimation>

#include "DubxTheme.hpp"

namespace
{
  char const * const hoverKey = "dubxHover";
  char const * const pressKey = "dubxPress";

  QColor mix (QColor const& a, QColor const& b, qreal t)
  {
    t = qBound (0., t, 1.);
    return QColor::fromRgbF (a.redF () + (b.redF () - a.redF ()) * t,
                             a.greenF () + (b.greenF () - a.greenF ()) * t,
                             a.blueF () + (b.blueF () - a.blueF ()) * t,
                             a.alphaF () + (b.alphaF () - a.alphaF ()) * t);
  }

  QColor withAlpha (QColor c, int alpha)
  {
    c.setAlpha (alpha);
    return c;
  }

  // one height for every push button, line edit, spin box and combo box of a row: the
  // style sheet gives the editors min-height 22 px + 2 x 3 px padding + 2 x 1 px border
  int controlHeight (QFontMetrics const& fm)
  {
    return qMax (22, fm.height () + 4) + 8;
  }

  // the least height of a check box or a radio button with its text: a target for the mouse
  int const checkTargetHeight = 22;

  QColor lampColour (QWidget const * w)
  {
    auto const& c = DubxTheme::colors ();
    auto const state = w ? w->property ("state").toString () : QString {};
    if (state == "ok") return c.ok;
    if (state == "warning") return c.warn;
    if (state == "error") return c.tx;
    return c.faint;
  }

  // A chevron centred on a point: crisp at any scale, the same weight as the check mark.
  void drawChevron (QPainter * p, QPointF centre, qreal halfWidth, qreal height, bool up, QColor const& colour,
                    qreal weight)
  {
    // the centre on the device's pixel grid, so that both arms come out alike
    auto const dpr = p->device () ? p->device ()->devicePixelRatioF () : 1.;
    centre = QPointF {std::round (centre.x () * dpr) / dpr, std::round (centre.y () * dpr) / dpr};
    auto const dy = up ? height / 2. : -height / 2.;
    QPainterPath path;
    path.moveTo (centre.x () - halfWidth, centre.y () + dy);
    path.lineTo (centre.x (), centre.y () - dy);
    path.lineTo (centre.x () + halfWidth, centre.y () + dy);
    p->setPen (QPen {colour, weight, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin});
    p->setBrush (Qt::NoBrush);
    p->drawPath (path);
  }

  bool styledButton (QWidget const * w)
  {
    return qobject_cast<QPushButton const *> (w) || qobject_cast<QToolButton const *> (w);
  }

  // The tint a button shows now, and whether that tint means "on".
  QColor activeTint (QWidget const * w, bool * active)
  {
    *active = false;
    if (!w) return {};
    auto const tints = w->property ("dubxTints").toMap ();
    auto const state = w->property ("wsjtxState").toString ();
    if (!state.isEmpty ())
      {
        auto const t = tints.value ("state:" + state);
        if (t.isValid ())
          {
            *active = state != "idle" && state != "off" && state != "inactive";
            return t.value<QColor> ();
          }
      }
    if (auto const * b = qobject_cast<QAbstractButton const *> (w))
      {
        if (b->isCheckable () && b->isChecked ())
          {
            auto const t = tints.value ("checked");
            if (t.isValid ())
              {
                *active = true;
                return t.value<QColor> ();
              }
            auto const accent = w->property ("dubxAccent");
            if (accent.isValid ())
              {
                *active = true;
                return accent.value<QColor> ();
              }
          }
      }
    auto const t = tints.value ("base");
    if (t.isValid ())
      {
        // a button painted in a strong colour all the time reads as "on"
        *active = true;
        return t.value<QColor> ();
      }
    return {};
  }
}

DubxStyle::DubxStyle ()
  : QProxyStyle {QStyleFactory::create ("Fusion")}
  , m_pulseTimer {new QTimer {this}}
  , m_epoch {QDateTime::currentMSecsSinceEpoch ()}
  , m_overlaying {false}
{
  setObjectName ("dubx");
  m_pulseTimer->setInterval (33);
  connect (m_pulseTimer, &QTimer::timeout, this, [this] {
      for (auto it = m_pulsers.begin (); it != m_pulsers.end (); )
        {
          auto * w = *it;
          if (!pulsing (w) || !w->isVisible ())
            {
              it = m_pulsers.erase (it);
              if (w->isVisible ()) w->update ();
              continue;
            }
          w->update ();
          ++it;
        }
      if (m_pulsers.isEmpty ()) m_pulseTimer->stop ();
    });
}

DubxStyle::~DubxStyle () = default;

QColor DubxStyle::tintOf (QWidget const * w)
{
  bool active;
  return activeTint (w, &active);
}

void DubxStyle::polish (QWidget * w)
{
  QProxyStyle::polish (w);
  if (styledButton (w) || qobject_cast<QCheckBox *> (w) || qobject_cast<QRadioButton *> (w)
      || qobject_cast<QComboBox *> (w) || qobject_cast<QAbstractSpinBox *> (w))
    {
      w->setAttribute (Qt::WA_Hover);
      w->installEventFilter (this);
    }
  if (DubxTheme::modern () && (qobject_cast<QCheckBox *> (w) || qobject_cast<QRadioButton *> (w))
      && w->minimumHeight () < checkTargetHeight && w->maximumHeight () >= checkTargetHeight)
    {
      // also a box with a sheet of its own ("Upload spots" in its warning colours): there the
      // sheet makes the size and sizeFromContents () is not asked
      w->setMinimumHeight (checkTargetHeight);
    }
}

void DubxStyle::unpolish (QWidget * w)
{
  w->removeEventFilter (this);
  m_pulsers.remove (w);
  QProxyStyle::unpolish (w);
}

bool DubxStyle::eventFilter (QObject * o, QEvent * e)
{
  if (auto * w = qobject_cast<QWidget *> (o))
    {
      if (e->type () == QEvent::Paint && !m_overlaying && DubxTheme::modern ()
          && (qobject_cast<QComboBox *> (w) || qobject_cast<QAbstractSpinBox *> (w)))
        {
          // the control paints itself (frame and text by the style sheet), then the arrows
          m_overlaying = true;
          o->event (e);
          paintArrows (w);
          m_overlaying = false;
          return true;
        }
      switch (e->type ())
        {
        case QEvent::Enter:
        case QEvent::HoverEnter:
          animate (w, hoverKey, 1., 140);
          break;
        case QEvent::Leave:
        case QEvent::HoverLeave:
          animate (w, hoverKey, 0., 220);
          break;
        case QEvent::MouseButtonPress:
          animate (w, pressKey, 1., 60);
          break;
        case QEvent::MouseButtonRelease:
          animate (w, pressKey, 0., 200);
          break;
        case QEvent::Destroy:
          m_pulsers.remove (w);
          break;
        case QEvent::Hide:
          m_pulsers.remove (w);
          break;
        default:
          break;
        }
    }
  return QProxyStyle::eventFilter (o, e);
}

void DubxStyle::animate (QWidget * w, char const * key, qreal to, int ms)
{
  if (!DubxTheme::animations ())
    {
      w->setProperty (key, to);
      w->update ();
      return;
    }
  auto const name = QString {"dubx-anim-"} + key;
  auto * a = w->findChild<QVariantAnimation *> (name, Qt::FindDirectChildrenOnly);
  if (!a)
    {
      a = new QVariantAnimation {w};
      a->setObjectName (name);
      QByteArray const k {key};
      connect (a, &QVariantAnimation::valueChanged, w, [w, k] (QVariant const& v) {
          w->setProperty (k.constData (), v);
          w->update ();
        });
    }
  a->stop ();
  a->setStartValue (w->property (key).isValid () ? w->property (key).toReal () : 1. - to);
  a->setEndValue (to);
  a->setDuration (ms);
  a->setEasingCurve (QEasingCurve::OutCubic);
  a->start ();
}

qreal DubxStyle::hoverLevel (QWidget const * w) const
{
  if (!w) return 0.;
  auto const v = w->property (hoverKey);
  if (!v.isValid () || !DubxTheme::animations ()) return w->underMouse () ? 1. : 0.;
  return v.toReal ();
}

qreal DubxStyle::pressLevel (QWidget const * w) const
{
  if (!w) return 0.;
  auto const v = w->property (pressKey);
  if (!v.isValid () || !DubxTheme::animations ())
    {
      auto const * b = qobject_cast<QAbstractButton const *> (w);
      return b && b->isDown () ? 1. : 0.;
    }
  return v.toReal ();
}

void DubxStyle::paintArrows (QWidget * w) const
{
  auto const& c = DubxTheme::colors ();
  bool const enabled = w->isEnabled ();
  auto const cursor = w->mapFromGlobal (QCursor::pos ());
  bool const inside = enabled && w->underMouse ();
  bool const held = QApplication::mouseButtons () & Qt::LeftButton;
  auto const weight = 1.6;
  QPainter p {w};
  p.setRenderHint (QPainter::Antialiasing);

  if (auto const * combo = qobject_cast<QComboBox const *> (w))
    {
      QStyleOptionComboBox opt;
      opt.initFrom (w);
      opt.editable = combo->isEditable ();
      opt.frame = combo->hasFrame ();
      opt.subControls = SC_All;
      auto r = w->style ()->subControlRect (CC_ComboBox, &opt, SC_ComboBoxArrow, w);
      if (!r.isValid () || r.width () > w->width () / 2 || r.width () < 8)
        {
          r = QRect {w->layoutDirection () == Qt::RightToLeft ? 1 : w->width () - 25, 0, 24, w->height ()};
        }
      QPointF const centre {r.center ().x () + .5 - (w->layoutDirection () == Qt::RightToLeft ? -1. : 1.),
          w->height () / 2. + .5};
      auto colour = c.disabled;
      if (enabled) colour = mix (c.muted, c.text, hoverLevel (w));
      if (inside && held) colour = c.rxText;
      drawChevron (&p, centre, 4., 4., false, colour, weight);
      return;
    }

  auto const * spin = qobject_cast<QAbstractSpinBox const *> (w);
  if (!spin || spin->buttonSymbols () == QAbstractSpinBox::NoButtons) return;
  QStyleOptionSpinBox opt;
  opt.initFrom (w);
  opt.buttonSymbols = spin->buttonSymbols ();
  opt.frame = spin->hasFrame ();
  opt.subControls = SC_All;
  opt.stepEnabled = QAbstractSpinBox::StepUpEnabled | QAbstractSpinBox::StepDownEnabled;
  // which way a step is possible, where the box tells
  bool canUp = enabled && !spin->isReadOnly ();
  bool canDown = canUp;
  if (auto const * i = qobject_cast<QSpinBox const *> (w))
    {
      if (!i->wrapping ())
        {
          canUp = canUp && i->value () < i->maximum ();
          canDown = canDown && i->value () > i->minimum ();
        }
    }
  else if (auto const * d = qobject_cast<QDoubleSpinBox const *> (w))
    {
      if (!d->wrapping ())
        {
          canUp = canUp && d->value () < d->maximum ();
          canDown = canDown && d->value () > d->minimum ();
        }
    }
  auto const middle = w->height () / 2.;
  // the pair sits around the middle of the box, a little closer than the two halves' centres
  auto const offset = qBound (3.5, w->height () * 0.17, 6.);
  for (bool up : {true, false})
    {
      auto r = w->style ()->subControlRect (CC_SpinBox, &opt, up ? SC_SpinBoxUp : SC_SpinBoxDown, w);
      if (!r.isValid () || r.width () < 6) continue;
      bool const can = up ? canUp : canDown;
      bool const hovered = inside && can && r.contains (cursor);
      bool const pressed = hovered && held;
      if (hovered)
        {
          // the button under the pointer: its half of the box's end, inside the border
          QRectF area {r};
          area.adjust (1., up ? 2. : .5, -2., up ? -.5 : -2.);
          p.setPen (Qt::NoPen);
          p.setBrush (pressed ? DubxTheme::tintBackground (c.rx, true) : c.raisedHover);
          p.drawRoundedRect (area, 4., 4.);
        }
      auto colour = c.disabled;
      if (can) colour = pressed ? c.rxText : hovered ? c.text : c.muted;
      else colour.setAlphaF (0.55);
      drawChevron (&p, QPointF {r.center ().x () + .5 - .5, middle + (up ? -offset : offset) + (up ? .5 : -.5) + .0},
                   3.5, 3.5, up, colour, weight);
    }
}

bool DubxStyle::pulsing (QWidget const * w) const
{
  if (!w || !w->property ("dubxPulse").toBool () || !w->isEnabled () || !DubxTheme::animations ()) return false;
  bool active;
  auto const t = activeTint (w, &active);
  return t.isValid () && active;
}

void DubxStyle::drawButton (QStyleOptionButton const * opt, QPainter * p, QWidget const * w) const
{
  auto const& c = DubxTheme::colors ();
  bool const enabled = opt->state & State_Enabled;
  bool const flat = opt->features & QStyleOptionButton::Flat;
  bool const down = (opt->state & State_Sunken) || (opt->state & State_On && !w);
  auto hover = hoverLevel (w);
  if (!w && (opt->state & State_MouseOver)) hover = 1.;
  auto press = qMax (pressLevel (w), down ? 1. : 0.);
  bool active = false;
  auto accent = activeTint (w, &active);
  if (!accent.isValid () && (opt->state & State_On) && w && w->property ("dubxAccent").isValid ())
    {
      accent = w->property ("dubxAccent").value<QColor> ();
      active = true;
    }

  qreal pulse = 0.;
  if (enabled && pulsing (w))
    {
      auto * self = const_cast<DubxStyle *> (this);
      self->m_pulsers.insert (const_cast<QWidget *> (w));
      if (!m_pulseTimer->isActive ()) self->m_pulseTimer->start ();
      auto const period = w->property ("dubxPulsePeriod").isValid () ? w->property ("dubxPulsePeriod").toInt () : 1800;
      auto const t = (QDateTime::currentMSecsSinceEpoch () - m_epoch) % period / qreal (period);
      pulse = .5 - .5 * std::cos (2 * M_PI * t);
    }

  QColor fill, border, text;
  if (!enabled)
    {
      // present but off: a flatter face than a live button's, its outline kept in sight
      fill = flat ? withAlpha (c.panel, 0) : mix (c.raised, c.bg, .5);
      border = flat ? withAlpha (c.border, 0) : mix (c.border, c.borderStrong, .5);
      text = c.disabled;
    }
  else if (accent.isValid ())
    {
      fill = DubxTheme::tintBackground (accent, active);
      fill = mix (fill, accent, .10 * hover + .14 * pulse);
      border = mix (DubxTheme::tintBorder (accent), accent, pulse);
      text = DubxTheme::tintText (accent);
    }
  else
    {
      fill = flat ? withAlpha (c.raised, int (255 * hover)) : mix (c.raised, c.raisedHover, hover);
      border = flat ? withAlpha (c.border, int (255 * hover)) : mix (c.border, c.borderStrong, hover);
      text = c.text;
    }
  if (press > 0.) fill = mix (fill, DubxTheme::dark () ? QColor {Qt::black} : c.borderStrong, .18 * press);

  p->save ();
  p->setRenderHint (QPainter::Antialiasing);
  QRectF r = QRectF (opt->rect).adjusted (.5, .5, -.5, -.5);
  auto const shrink = .6 * press;
  r.adjust (shrink, shrink, -shrink, -shrink);
  qreal const radius = qMin (7., r.height () / 2.);

  if (pulse > 0. && accent.isValid ())
    {
      // soft halo inside the button's own rectangle, so layouts are untouched
      for (int i = 3; i >= 1; --i)
        {
          p->setPen (QPen {withAlpha (accent, int (40 * pulse / i)), qreal (i) * 1.6});
          p->setBrush (Qt::NoBrush);
          p->drawRoundedRect (r.adjusted (i * .8, i * .8, -i * .8, -i * .8), radius, radius);
        }
    }

  QLinearGradient g {r.topLeft (), r.bottomLeft ()};
  g.setColorAt (0., fill.lighter (DubxTheme::dark () ? 108 : 102));
  g.setColorAt (1., fill);
  p->setBrush (g);
  p->setPen (QPen {border, 1.});
  p->drawRoundedRect (r, radius, radius);

  if (active && accent.isValid () && enabled)
    {
      // a small lamp on the left edge tells "on" without relying on colour alone
      QRectF lamp {r.left () + 6., r.center ().y () - 3., 6., 6.};
      if (r.width () > 60. && w && w->property ("dubxLamp").toBool ())
        {
          p->setPen (Qt::NoPen);
          p->setBrush (withAlpha (accent, 70 + int (60 * pulse)));
          p->drawEllipse (lamp.adjusted (-2, -2, 2, 2));
          p->setBrush (accent);
          p->drawEllipse (lamp);
        }
    }

  if ((opt->state & State_HasFocus) && (opt->state & State_KeyboardFocusChange))
    {
      p->setPen (QPen {withAlpha (c.rx, 200), 1.5});
      p->setBrush (Qt::NoBrush);
      p->drawRoundedRect (r.adjusted (1.5, 1.5, -1.5, -1.5), radius - 1, radius - 1);
    }
  p->restore ();

  QStyleOptionButton label {*opt};
  label.palette.setColor (QPalette::ButtonText, text);
  label.palette.setColor (QPalette::WindowText, text);
  if (w && w->property ("dubxStatusLamp").toBool ())
    {
      // a status lamp (rig control): a dot in the state's colour, any text beside it
      auto const colour = enabled ? lampColour (w) : c.faint;
      qreal const d = qMin (10., r.height () / 3.);
      QPointF const centre {label.text.isEmpty () ? r.center ().x () : r.left () + 6. + d / 2., r.center ().y ()};
      p->save ();
      p->setRenderHint (QPainter::Antialiasing);
      p->setPen (Qt::NoPen);
      p->setBrush (withAlpha (colour, 70));
      p->drawEllipse (centre, d / 2. + 2., d / 2. + 2.);
      p->setBrush (colour);
      p->drawEllipse (centre, d / 2., d / 2.);
      p->restore ();
      if (label.text.isEmpty ()) return;
      label.rect.adjust (int (d) + 6, 0, 0, 0);
    }
  if (w && w->property ("dubxLamp").toBool () && active && r.width () > 60.)
    {
      label.rect.adjust (8, 0, 0, 0);
    }
  if (!label.text.isEmpty ())
    {
      // a label wider than its button is cut short with an ellipsis, never clipped at both ends
      int const room = label.rect.width () - 8 - (label.icon.isNull () ? 0 : label.iconSize.width () + 4);
      QString plain = label.text;
      plain.remove (QRegularExpression {"&(?!&)"});
      if (room > 0 && label.fontMetrics.horizontalAdvance (plain) > room)
        {
          label.text = label.fontMetrics.elidedText (plain, Qt::ElideRight, room);
        }
    }
  QProxyStyle::drawControl (CE_PushButtonLabel, &label, p, w);
}

void DubxStyle::drawControl (ControlElement element, QStyleOption const * opt, QPainter * p, QWidget const * w) const
{
  if (DubxTheme::modern () && element == CE_PushButton)
    {
      if (auto const * b = qstyleoption_cast<QStyleOptionButton const *> (opt))
        {
          drawButton (b, p, w);
          return;
        }
    }
  QProxyStyle::drawControl (element, opt, p, w);
}

void DubxStyle::drawPrimitive (PrimitiveElement element, QStyleOption const * opt, QPainter * p, QWidget const * w) const
{
  if (!DubxTheme::modern ())
    {
      QProxyStyle::drawPrimitive (element, opt, p, w);
      return;
    }
  auto const& c = DubxTheme::colors ();
  bool const enabled = opt->state & State_Enabled;
  switch (element)
    {
    case PE_IndicatorCheckBox:
    case PE_IndicatorRadioButton:
      {
        bool const radio = element == PE_IndicatorRadioButton;
        bool const on = opt->state & State_On;
        bool const partial = opt->state & State_NoChange;
        auto const hover = w ? hoverLevel (w) : ((opt->state & State_MouseOver) ? 1. : 0.);
        auto accent = c.rx;
        if (w && w->property ("dubxAccent").isValid ()) accent = w->property ("dubxAccent").value<QColor> ();
        p->save ();
        p->setRenderHint (QPainter::Antialiasing);
        QRectF r = QRectF (opt->rect).adjusted (1.5, 1.5, -1.5, -1.5);
        auto const side = qMin (r.width (), r.height ());
        r = QRectF {r.center ().x () - side / 2, r.center ().y () - side / 2, side, side};
        auto const radius = radio ? side / 2 : 4.;
        // the outline of a box that can be set is a plain boundary (about 3:1 on its ground);
        // a disabled box stays in sight, weaker: it reads as present but off.  A disabled box
        // that is set keeps that outline and shows its tick or dot in the disabled colour.
        auto const line = mix (c.borderStrong, c.muted, .5);
        auto const offLine = mix (c.borderStrong, c.disabled, .4);
        auto const mark = !enabled ? c.disabled : DubxTheme::dark () ? c.bg : QColor {Qt::white};
        if (!enabled)
          {
            p->setPen (QPen {offLine, 1.2});
            p->setBrush (c.panel);
          }
        else if (on || partial)
          {
            p->setPen (QPen {accent, 1.});
            p->setBrush (radio ? DubxTheme::tintBackground (accent, true) : accent);
          }
        else
          {
            p->setPen (QPen {mix (line, accent, .55 * hover), 1.2});
            p->setBrush (c.raised);
          }
        p->drawRoundedRect (r, radius, radius);
        if (radio && on)
          {
            p->setPen (Qt::NoPen);
            p->setBrush (enabled ? accent : c.disabled);
            p->drawEllipse (r.center (), side * .24, side * .24);
          }
        else if (on)
          {
            QPen pen {mark, qMax (1.6, side / 8.)};
            pen.setCapStyle (Qt::RoundCap);
            pen.setJoinStyle (Qt::RoundJoin);
            p->setPen (pen);
            QPainterPath tick;
            tick.moveTo (r.left () + side * .24, r.top () + side * .52);
            tick.lineTo (r.left () + side * .43, r.top () + side * .70);
            tick.lineTo (r.left () + side * .77, r.top () + side * .32);
            p->setBrush (Qt::NoBrush);
            p->drawPath (tick);
          }
        else if (partial)
          {
            QPen pen {mark, qMax (1.6, side / 8.)};
            pen.setCapStyle (Qt::RoundCap);
            p->setPen (pen);
            p->drawLine (QPointF {r.left () + side * .28, r.center ().y ()}, QPointF {r.right () - side * .28, r.center ().y ()});
          }
        p->restore ();
        return;
      }
    case PE_FrameFocusRect:
      if (qobject_cast<QAbstractButton const *> (w)) return;   // buttons draw their own ring
      break;
    case PE_PanelButtonTool:
    case PE_PanelButtonCommand:
      if (w && qobject_cast<QToolButton const *> (w))
        {
          auto const hover = hoverLevel (w);
          bool const on = opt->state & (State_On | State_Sunken);
          if (!hover && !on && (opt->state & State_AutoRaise)) return;
          p->save ();
          p->setRenderHint (QPainter::Antialiasing);
          QRectF r = QRectF (opt->rect).adjusted (.5, .5, -.5, -.5);
          p->setPen (QPen {mix (c.border, c.borderStrong, hover), 1.});
          p->setBrush (on ? DubxTheme::tintBackground (c.rx, true) : mix (c.raised, c.raisedHover, hover));
          p->drawRoundedRect (r, 6, 6);
          p->restore ();
          return;
        }
      break;
    default:
      break;
    }
  QProxyStyle::drawPrimitive (element, opt, p, w);
}

QSize DubxStyle::sizeFromContents (ContentsType type, QStyleOption const * opt, QSize const& size, QWidget const * w) const
{
  auto s = QProxyStyle::sizeFromContents (type, opt, size, w);
  if (DubxTheme::modern () && type == CT_PushButton)
    {
      int const h = controlHeight (opt ? opt->fontMetrics : (w ? w->fontMetrics () : QFontMetrics {QFont {}}));
      auto const * b = qstyleoption_cast<QStyleOptionButton const *> (opt);
      if (b && !b->text.isEmpty ())
        {
          // the width of the label and an even padding, not Fusion's 80 px floor that makes
          // "Stop" as wide as "Clear Avg"; never narrower than two heights
          s.setWidth (qMax (size.width () + 2 * qMax (8, h / 4) + 2, 2 * h));
        }
      else
        {
          s.rwidth () += 4;
        }
      if (w && w->property ("dubxLamp").toBool ()) s.rwidth () += 12;
      s.setHeight (qMax (s.height (), h));
      if (w && w->property ("dubxStatusLamp").toBool ())
        {
          auto const * b = qobject_cast<QAbstractButton const *> (w);
          bool const bare = !b || b->text ().isEmpty ();
          s.setWidth (bare ? h : qMax (h, size.width () + h / 3 + 16));
        }
    }
  else if (DubxTheme::modern () && (type == CT_CheckBox || type == CT_RadioButton))
    {
      // a click target of 22 px whatever the platform's font is (Segoe UI on Windows gave
      // 20 px, a box without a text 17 px); the box itself keeps its size, centred in the row
      s.setHeight (qMax (s.height (), checkTargetHeight));
    }
  return s;
}

int DubxStyle::pixelMetric (PixelMetric metric, QStyleOption const * opt, QWidget const * w) const
{
  if (DubxTheme::modern ())
    {
      switch (metric)
        {
        case PM_IndicatorWidth:
        case PM_IndicatorHeight:
        case PM_ExclusiveIndicatorWidth:
        case PM_ExclusiveIndicatorHeight:
          return qMax (16, QProxyStyle::pixelMetric (metric, opt, w));
        case PM_CheckBoxLabelSpacing:
        case PM_RadioButtonLabelSpacing:
          return 7;
        default:
          break;
        }
    }
  return QProxyStyle::pixelMetric (metric, opt, w);
}

int DubxStyle::styleHint (StyleHint hint, QStyleOption const * opt, QWidget const * w, QStyleHintReturn * ret) const
{
  if (DubxTheme::modern ())
    {
      switch (hint)
        {
        case SH_DitherDisabledText: return 0;
        case SH_ComboBox_Popup: return 0;
        case SH_Menu_SubMenuPopupDelay: return 120;
        default: break;
        }
    }
  return QProxyStyle::styleHint (hint, opt, w, ret);
}
