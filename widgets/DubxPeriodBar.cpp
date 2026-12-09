#include "DubxPeriodBar.hpp"

#include <cmath>

#include <QDateTime>
#include <QDynamicPropertyChangeEvent>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QStringList>
#include <QTimer>
#include <QWindow>

#include "DubxTheme.hpp"

namespace
{
  constexpr qint64 idle_after_ms {1600};    // no new value for this long: the bar is not counting
  constexpr double blend_ms {280.};          // Rx <-> Tx colour cross-fade
  constexpr double pulse_ms {1800.};         // one breath of the Tx pulse
  constexpr qint64 flash_ms {650};           // the glow at the start of a period
  constexpr int frame_ms {33};               // 30 frames a second at most
  constexpr double text_contrast {4.5};      // every text against its ground, at least
  constexpr double pi {3.14159265358979323846};

  QColor mix (QColor const& a, QColor const& b, qreal t)
  {
    t = qBound<qreal> (0., t, 1.);
    return QColor::fromRgbF (a.redF () + (b.redF () - a.redF ()) * t,
                             a.greenF () + (b.greenF () - a.greenF ()) * t,
                             a.blueF () + (b.blueF () - a.blueF ()) * t,
                             a.alphaF () + (b.alphaF () - a.alphaF ()) * t);
  }

  QColor alpha (QColor c, qreal a)
  {
    c.setAlphaF (qBound<qreal> (0., a, 1.));
    return c;
  }

  struct BarColours
  {
    QColor track;
    QColor border;
    QColor text;
    QColor muted;
    QColor rx;
    QColor tx;
    QColor chipText;
    qreal fill;       // how much of the accent the swept part takes
    bool brightHead;  // the head of the rail is lighter than the accent (dark grounds)
    bool lightChip;   // the chip is deepened until white letters read on it
  };

  BarColours barColours (QPalette const& palette)
  {
    BarColours b;
    if (DubxTheme::modern ())
      {
        auto const& c = DubxTheme::colors ();
        bool const light = DubxTheme::look () == DubxTheme::Look::Light;
        b.track = c.raised;
        b.border = light ? c.border : c.borderStrong;
        b.text = c.text;
        b.muted = c.muted;
        b.rx = c.rx;
        b.tx = c.tx;
        b.chipText = light ? QColor {Qt::white} : c.bg;
        b.fill = light ? 0.22 : 0.30;
        b.brightHead = !light;
        b.lightChip = light;
      }
    else
      {
        b.track = palette.color (QPalette::Base);
        b.border = palette.color (QPalette::Mid);
        b.text = palette.color (QPalette::Text);
        b.muted = mix (palette.color (QPalette::Text), b.track, 0.4);
        b.rx = palette.color (QPalette::Highlight);
        b.tx = QColor {0xE8, 0x3A, 0x3A};
        b.chipText = palette.color (QPalette::HighlightedText);
        b.fill = 0.38;
        b.brightHead = b.track.lightness () < 128;
        b.lightChip = false;
      }
    return b;
  }
}

DubxPeriodBar::DubxPeriodBar (QWidget * parent)
  : QProgressBar {parent}
  , m_frame {new QTimer {this}}
  , m_anchorPhase {0.}
  , m_anchorAt {0}
  , m_changedAt {-1}
  , m_wrappedAt {-1}
  , m_lastValue {0}
  , m_txExplicitSet {false}
  , m_txExplicit {false}
  , m_txFromSheet {false}
  , m_txBlend {0.}
  , m_blendAt {0}
  , m_period {0.}
  , m_txSlot {-1}
  , m_txSlotExplicit {false}
  , m_doppler {std::nan ("")}
  , m_eme {false}
  , m_mapped {false}
  , m_minContrast {21.}
{
  m_clock.start ();
  setTextVisible (true);
  connect (m_frame, &QTimer::timeout, this, &DubxPeriodBar::tick);
  connect (this, &QProgressBar::valueChanged, this, &DubxPeriodBar::onValueChanged);
}

DubxPeriodBar::~DubxPeriodBar () = default;

QSize DubxPeriodBar::sizeHint () const
{
  QFontMetrics const fm {font ()};
  return {qMax (300, fm.horizontalAdvance ("RX 2nd 0:00  000A · Doppler +0000 Hz  -0:00 > 2nd")),
      fm.height () + 6};
}

QSize DubxPeriodBar::minimumSizeHint () const
{
  QFontMetrics const fm {font ()};
  return {150, fm.height () + 2};
}

void DubxPeriodBar::setTransmitting (bool tx)
{
  bool const was = transmitting ();
  m_txExplicitSet = true;
  m_txExplicit = tx;
  if (was != transmitting ())
    {
      if (tx && !m_txSlotExplicit) m_txSlot = slotOf (utcSeconds ());
      schedule ();
      update ();
    }
}

void DubxPeriodBar::setPeriod (double seconds, bool txFirst)
{
  m_period = seconds > 0. ? seconds : 0.;
  m_txSlot = txFirst ? 0 : 1;
  m_txSlotExplicit = true;
  update ();
}

void DubxPeriodBar::setDubInfo (QString const& submode, double dopplerHz)
{
  if (submode == m_submode
      && (dopplerHz == m_doppler || (std::isnan (dopplerHz) && std::isnan (m_doppler)))) return;
  m_submode = submode;
  m_doppler = dopplerHz;
  update ();
}

void DubxPeriodBar::setEme (bool eme)
{
  if (eme == m_eme) return;
  m_eme = eme;
  update ();
}

bool DubxPeriodBar::transmitting () const
{
  return m_txExplicitSet ? m_txExplicit : m_txFromSheet;
}

double DubxPeriodBar::period () const
{
  // MainWindow keeps the maximum at the whole-second period; a fractional period given
  // by setPeriod refines it, any other maximum (the Echo cycle) wins
  auto const max = maximum () - minimum ();
  if (m_period > 0. && int (m_period) == max) return m_period;
  return max > 0 ? double (max) : 1.;
}

double DubxPeriodBar::utcSeconds () const
{
  return (QDateTime::currentMSecsSinceEpoch () % 86400000) / 1000.;
}

int DubxPeriodBar::slotOf (double utc) const
{
  return int (std::floor (utc / period ())) % 2;
}

bool DubxPeriodBar::idle () const
{
  return m_changedAt < 0 || m_clock.elapsed () - m_changedAt > idle_after_ms;
}

double DubxPeriodBar::phase () const
{
  auto const v = double (value () - minimum ());
  if (!DubxTheme::animations () || idle ()) return v;
  auto const p = m_anchorPhase + (m_clock.elapsed () - m_anchorAt) / 1000.;
  // never run more than a second ahead of the last value, nor past the boundary
  return qBound (v, p, qMin (v + 0.999, period ()));
}

void DubxPeriodBar::onValueChanged (int v)
{
  auto const now = m_clock.elapsed ();
  auto const whole = double (v - minimum ());
  // the fraction of the second from the UTC clock when it tells the same second
  auto const p = std::fmod (utcSeconds (), period ());
  bool const inStep = p >= whole && p < whole + 1.;
  bool const wasCounting = !idle ();
  auto const last = m_lastValue;
  m_lastValue = v;
  if (v == minimum () && !inStep)
    {
      // reset to zero away from a period start: monitoring and transmitting have stopped
      m_changedAt = -1;
      schedule ();
      update ();
      return;
    }
  if (wasCounting && v < last) m_wrappedAt = now;
  m_anchorPhase = inStep ? p : whole;
  m_anchorAt = now;
  m_changedAt = now;
  if (transmitting () && !m_txSlotExplicit) m_txSlot = slotOf (utcSeconds ());
  schedule ();
  update ();
}

void DubxPeriodBar::readLegacySheet (QString const& sheet)
{
  // MainWindow paints the chunk red while transmitting (Settings: "progress bar red")
  static QRegularExpression const chunk {R"(::chunk\s*\{([^}]*)\})"};
  static QRegularExpression const background {R"(background(?:-color)?\s*:\s*([^;]+))"};
  bool tx = false;
  auto const m = chunk.match (sheet);
  if (m.hasMatch ())
    {
      auto const b = background.match (m.captured (1));
      if (b.hasMatch ())
        {
          QColor const c {b.captured (1).trimmed ()};
          auto const hue = c.hsvHue ();
          tx = c.isValid () && c.hsvSaturation () > 100 && (hue <= 15 || hue >= 345);
        }
    }
  if (tx == m_txFromSheet) return;
  bool const was = transmitting ();
  m_txFromSheet = tx;
  if (was != transmitting ())
    {
      if (transmitting () && !m_txSlotExplicit) m_txSlot = slotOf (utcSeconds ());
      schedule ();
      update ();
    }
}

bool DubxPeriodBar::event (QEvent * e)
{
  if (e->type () == QEvent::DynamicPropertyChange)
    {
      auto const name = static_cast<QDynamicPropertyChangeEvent *> (e)->propertyName ();
      if (name == "dubxLegacySheet") readLegacySheet (property (name).toString ());
    }
  else if (e->type () == QEvent::StyleChange && !property ("dubxLegacySheet").isValid ())
    {
      readLegacySheet (styleSheet ());
    }
  return QProgressBar::event (e);
}

void DubxPeriodBar::hideEvent (QHideEvent * e)
{
  // also the spontaneous one a minimized window sends its children
  m_mapped = false;
  m_frame->stop ();
  QProgressBar::hideEvent (e);
}

void DubxPeriodBar::showEvent (QShowEvent * e)
{
  QProgressBar::showEvent (e);
  m_mapped = true;
  schedule ();
}

bool DubxPeriodBar::onScreen () const
{
  if (!m_mapped || !isVisible ()) return false;
  auto const * top = window ();
  if (top->isMinimized ()) return false;
  auto const * handle = top->windowHandle ();
  return !handle || handle->isExposed ();
}

void DubxPeriodBar::schedule ()
{
  auto const target = transmitting () ? 1. : 0.;
  if (!DubxTheme::animations () || !onScreen ())
    {
      m_frame->stop ();
      m_txBlend = target;
      return;
    }
  auto const now = m_clock.elapsed ();
  bool const flashing = m_wrappedAt >= 0 && now - m_wrappedAt < flash_ms;
  if (idle () && !flashing && m_txBlend == target)
    {
      m_frame->stop ();
      return;
    }
  // half a device pixel of sweep per frame, 8 .. 30 frames a second; 20 a second for
  // the transmit pulse, 30 for the cross-fade and the flash
  auto const pxPerSecond = qMax (1., width () * devicePixelRatioF () / period ());
  int ms = qBound (frame_ms, int (1000. / (pxPerSecond * 2.)), 125);
  if (m_txBlend != target || flashing) ms = frame_ms;
  else if (transmitting ()) ms = qMin (ms, 50);
  if (m_frame->interval () != ms) m_frame->setInterval (ms);
  if (!m_frame->isActive ())
    {
      m_blendAt = now;
      m_frame->start ();
    }
}

void DubxPeriodBar::tick ()
{
  auto const now = m_clock.elapsed ();
  auto const target = transmitting () ? 1. : 0.;
  auto const step = (now - m_blendAt) / blend_ms;
  m_blendAt = now;
  if (m_txBlend < target) m_txBlend = qMin (target, m_txBlend + step);
  else if (m_txBlend > target) m_txBlend = qMax (target, m_txBlend - step);
  update ();
  schedule ();    // stops the timer when idle or off screen, retunes it otherwise
}

QString DubxPeriodBar::clock (double seconds, bool remaining) const
{
  // whole seconds, rounded the way a countdown reads: elapsed down, remaining up
  int s = remaining ? int (std::ceil (seconds - 1e-6)) : int (std::floor (seconds + 1e-6));
  s = qMax (0, s);
  QString text;
  if (period () >= 60.)
    text = QString {"%1:%2"}.arg (s / 60).arg (s % 60, 2, 10, QChar {'0'});
  else
    text = tr ("%1 s").arg (s);
  if (remaining) text.prepend (QChar (0x2212));
  return text;
}

void DubxPeriodBar::paintEvent (QPaintEvent *)
{
  // exposed again without a show event (another window moved away): pick the frames up
  if (!m_frame->isActive ()) schedule ();

  QPainter p {this};
  p.setRenderHint (QPainter::Antialiasing, true);
  p.setRenderHint (QPainter::TextAntialiasing, true);

  auto const colours = barColours (palette ());
  auto const now = m_clock.elapsed ();
  bool const animated = DubxTheme::animations ();
  bool const counting = !idle ();
  bool const tx = transmitting ();
  auto const blend = animated ? m_txBlend : (tx ? 1. : 0.);
  auto const accent = mix (colours.rx, colours.tx, blend);

  // everything that is a line sits on the device's pixel grid, at any scale factor
  auto const dpr = devicePixelRatioF ();
  auto const snap = [dpr] (double v) {return std::round (v * dpr) / dpr;};
  auto const line = qMax (1., std::round (dpr)) / dpr;      // a whole number of device pixels
  QRectF const outer {QPointF {0., snap (1.)}, QPointF {snap (width ()), snap (height () - 1.)}};
  QRectF const track = outer.adjusted (line / 2., line / 2., -line / 2., -line / 2.);
  if (track.width () < 8. || track.height () < 6.) return;
  auto const radius = qMin (track.height () / 2., 6.);
  QPainterPath shape;
  shape.addRoundedRect (track, radius, radius);

  auto const P = period ();
  auto const ph = counting ? qBound (0., phase (), P) : 0.;
  auto const xOf = [&] (double seconds) {return track.left () + track.width () * seconds / P;};
  auto const head = counting ? xOf (ph) : track.left ();

  // the transmit pulse, 0 .. 1
  double pulse = 0.;
  if (tx && animated && counting) pulse = 0.5 - 0.5 * std::cos (2. * pi * std::fmod (double (now), pulse_ms) / pulse_ms);
  // the swept part: a calm tint, a little deeper towards the head
  auto const strength = colours.fill + 0.10 * pulse;
  auto const fillFar = mix (colours.track, accent, colours.fill * 0.7);
  auto const fillNear = mix (colours.track, accent, strength);
  auto const fillDeepest = mix (colours.track, accent, colours.fill + (tx ? 0.10 : 0.));

  // the rail along the bottom edge carries what is bright: the sweep, its head, the ticks
  auto const railHeight = std::round ((track.height () >= 20. ? 3. : 2.) * dpr) / dpr;
  auto const railBottom = snap (track.bottom () - line / 2.);
  auto const railTop = railBottom - railHeight;

  p.fillPath (shape, colours.track);
  p.save ();
  p.setClipPath (shape);
  if (counting && head > track.left ())
    {
      QLinearGradient g {QPointF {track.left (), 0.}, QPointF {head, 0.}};
      g.setColorAt (0., fillFar);
      g.setColorAt (1., fillNear);
      p.fillRect (QRectF {QPointF {track.left (), track.top ()}, QPointF {head, track.bottom ()}}, g);
    }
  // the rail: faint where the period is still to come
  p.fillRect (QRectF {QPointF {track.left (), railTop}, QPointF {track.right (), railBottom}},
              alpha (colours.text, 0.10));
  if (counting && head > track.left ())
    {
      auto const body = alpha (accent, 0.78 + 0.22 * pulse);
      auto const bright = colours.brightHead ? mix (accent, QColor {Qt::white}, 0.5) : accent.darker (125);
      auto const glow = qMin (26., head - track.left ());
      QLinearGradient g {QPointF {head - glow, 0.}, QPointF {head, 0.}};
      g.setColorAt (0., body);
      g.setColorAt (1., bright);
      p.fillRect (QRectF {QPointF {track.left (), railTop}, QPointF {head - glow, railBottom}}, body);
      p.fillRect (QRectF {QPointF {head - glow, railTop}, QPointF {head, railBottom}}, g);
    }
  // ticks in the rail: every second for the shortest periods, every minute for long ones
  {
    double const minor = P <= 10. ? 1. : P <= 30. ? 5. : P <= 120. ? 10. : 30.;
    double const major = P <= 10. ? 5. : P <= 30. ? 0. : P <= 60. ? 30. : 60.;
    if (track.width () * minor / P >= 5.)
      {
        for (double t = minor; t < P - 0.01; t += minor)
          {
            bool const isMajor = major > 0. && std::fmod (t + 1e-6, major) < 1e-3;
            auto const x = snap (xOf (t));
            auto const w = isMajor ? 2. * line : line;
            bool const swept = counting && x + w <= head;
            p.fillRect (QRectF {x - (isMajor ? line : 0.), railTop, w, railHeight},
                        swept ? colours.track : alpha (colours.text, isMajor ? 0.55 : 0.34));
          }
      }
  }

  // the boundary ahead, in the colour of whose turn comes next
  auto const utc = utcSeconds ();
  auto const slot = slotOf (utc);
  auto const nextSlot = 1 - slot;
  QColor nextColour = colours.muted;
  if (m_txSlot >= 0) nextColour = nextSlot == m_txSlot ? colours.tx : colours.rx;
  auto const boundary = snap (3.);
  if (counting)
    {
      p.fillRect (QRectF {track.right () - boundary, track.top () - 1., boundary + 1., track.height () + 2.},
                  m_txSlot >= 0 ? nextColour : alpha (colours.muted, 0.6));
    }
  p.restore ();

  // the frame; it lights up for a moment when a period begins (nothing flashes behind the texts)
  auto border = colours.border;
  if (animated && m_wrappedAt >= 0 && now - m_wrappedAt < flash_ms)
    {
      auto const t = (now - m_wrappedAt) / double (flash_ms);
      border = mix (border, accent, (1. - t) * (1. - t));
    }
  p.setPen (QPen {border, line});
  p.setBrush (Qt::NoBrush);
  p.drawPath (shape);

  // text, sized to the room above the rail
  QRectF const room {QPointF {track.left (), track.top ()}, QPointF {track.right (), railTop}};
  auto f = font ();
  {
    QFontMetricsF fm {f, this};
    // the line height has room above and below the glyphs: let it touch the edges
    if (fm.height () > room.height () + 3.)
      {
        f = DubxTheme::scaledFont (f, (room.height () + 3.) / fm.height (), 6.);
      }
  }
  p.setFont (f);
  QFontMetricsF const fm {f, this};
  auto const pad = qMax (4., track.height () / 3.);
  auto const baseline = snap (room.center ().y () + (fm.ascent () - fm.descent ()) / 2.);
  auto const width = [&] (QString const& s) {return fm.horizontalAdvance (s);};

  // the colours of the texts on either ground
  struct Ink {QColor text; QColor muted; QColor next;};
  Ink const onTrack {DubxTheme::legible (colours.text, colours.track, text_contrast),
      DubxTheme::legible (colours.muted, colours.track, text_contrast),
      DubxTheme::legible (nextColour, colours.track, text_contrast)};
  Ink const onFill {DubxTheme::legible (colours.text, fillFar, fillDeepest, text_contrast),
      DubxTheme::legible (colours.muted, fillFar, fillDeepest, text_contrast),
      DubxTheme::legible (nextColour, fillFar, fillDeepest, text_contrast)};
  auto const lowest = [] (QColor const& ink, QColor const& a, QColor const& b) {
    return qMin (DubxTheme::contrast (ink, a), DubxTheme::contrast (ink, b));
  };
  double least = qMin (lowest (onTrack.text, colours.track, colours.track), lowest (onTrack.muted, colours.track, colours.track));

  if (!counting)
    {
      // not monitoring: say which period the bar would count
      auto const text = tr ("T/R %1").arg (P >= 60. ? QString {"%1:%2"}.arg (int (P) / 60).arg (int (P) % 60, 2, 10, QChar {'0'})
                                           : tr ("%1 s").arg (P, 0, 'g', 3));
      p.setPen (onTrack.muted);
      p.drawText (QPointF {track.center ().x () - width (text) / 2., baseline}, text);
      m_minContrast = lowest (onTrack.muted, colours.track, colours.track);
      return;
    }

  auto const chipText = tx ? tr ("TX") : tr ("RX");
  auto const slotText = slot ? tr ("2nd") : tr ("1st");
  auto const nextText = nextSlot ? tr ("2nd") : tr ("1st");
  auto const elapsed = clock (ph, false);
  auto const remaining = clock (P - ph, true);
  QStringList infoParts;
  if (m_eme) infoParts << tr ("EME");
  if (!m_submode.isEmpty ()) infoParts << m_submode;
  if (!m_submode.isEmpty () && !std::isnan (m_doppler))
    {
      auto const d = qRound (m_doppler);
      infoParts << tr ("Doppler %1 Hz").arg ((d > 0 ? "+" : "") + QString::number (d));
    }
  auto const info = infoParts.join (QStringLiteral (" · "));

  auto bold = f;
  bold.setBold (true);
  QFontMetricsF const bfm {bold, this};
  auto const gap = fm.averageCharWidth () * 0.9;
  auto const chipW = std::ceil (bfm.horizontalAdvance (chipText) + 2. * gap);
  auto const chevronW = fm.height () * 0.6;
  auto const available = track.width () - 2. * pad - boundary - 1.;
  // what fits, most important first: the state, the time remaining, the time elapsed,
  // which period this is and whose turn is next, the DUB information
  auto const core = chipW + 2. * gap + width (remaining);
  bool const showChip = core <= available;
  bool const showElapsed = core + gap + width (elapsed) <= available;
  auto const withElapsed = core + gap + width (elapsed);
  auto const slotsW = gap + width (slotText) + gap + chevronW + width (nextText);
  bool const showSlots = showElapsed && withElapsed + slotsW <= available;
  bool const showInfo = showSlots && !info.isEmpty () && withElapsed + slotsW + width (info) + 6. * gap <= available;

  double x = track.left () + pad;
  if (showChip)
    {
      // the chip keeps the same distance from the frame on three sides and ends above the rail
      auto const inset = snap (qMax (2., track.height () * 0.12));
      QRectF chip {snap (track.left () + inset + line / 2.), snap (track.top () + inset + line / 2.), chipW, 0.};
      chip.setBottom (snap (railTop - qMin (inset, 2.)));
      // in the light look the accents are too light for white letters: a deeper chip
      QColor const white {Qt::white};
      auto const chipFill = colours.lightChip ? DubxTheme::legible (accent, white, text_contrast + 0.1)
        : mix (accent, white, 0.10 * pulse);
      auto const chipInk = DubxTheme::legible (colours.chipText, chipFill, text_contrast);
      least = qMin (least, DubxTheme::contrast (chipInk, chipFill));
      p.setPen (Qt::NoPen);
      p.setBrush (chipFill);
      auto const r = qMin (chip.height () / 2., 4.);
      p.drawRoundedRect (chip, r, r);
      p.setPen (chipInk);
      p.setFont (bold);
      p.drawText (QPointF {chip.center ().x () - bfm.horizontalAdvance (chipText) / 2., baseline}, chipText);
      p.setFont (f);
      x = chip.right () + gap;
    }

  auto const drawTexts = [&] (Ink const& ink) {
    double left = x;
    if (showSlots)
      {
        p.setPen (ink.muted);
        p.drawText (QPointF {left, baseline}, slotText);
        left += width (slotText) + gap;
      }
    if (showElapsed)
      {
        p.setPen (ink.text);
        p.drawText (QPointF {left, baseline}, elapsed);
        left += width (elapsed);
      }
    double right = track.right () - pad - boundary - 1.;
    if (showSlots)
      {
        p.setPen (ink.next);
        p.drawText (QPointF {right - width (nextText), baseline}, nextText);
        right -= width (nextText);
        // a chevron pointing at the boundary
        auto const cy = baseline - fm.capHeight () / 2.;
        auto const ch = fm.capHeight () * 0.36;
        auto const cx = right - chevronW * 0.5;
        QPainterPath chevron;
        chevron.moveTo (cx - ch * 0.6, cy - ch);
        chevron.lineTo (cx + ch * 0.4, cy);
        chevron.lineTo (cx - ch * 0.6, cy + ch);
        p.setBrush (Qt::NoBrush);
        p.setPen (QPen {ink.next, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin});
        p.drawPath (chevron);
        right -= chevronW + gap;
      }
    p.setPen (ink.text);
    p.drawText (QPointF {right - width (remaining), baseline}, remaining);
    if (showInfo)
      {
        // centred on the bar, or as near as the texts on either side allow
        auto const w = width (info);
        auto const lo = left + 2. * gap;
        auto const hi = right - width (remaining) - 2. * gap - w;
        if (hi >= lo)
          {
            p.setPen (ink.muted);
            p.drawText (QPointF {qBound (lo, track.center ().x () - w / 2., hi), baseline}, info);
          }
      }
  };

  // each text twice: its part over the swept ground and its part over the track
  if (head < track.right ())
    {
      p.save ();
      p.setClipRect (QRectF {QPointF {head, 0.}, QPointF {double (this->width ()), double (height ())}});
      drawTexts (onTrack);
      p.restore ();
      least = qMin (least, lowest (onTrack.next, colours.track, colours.track));
    }
  if (head > track.left ())
    {
      p.save ();
      p.setClipRect (QRectF {QPointF {0., 0.}, QPointF {head, double (height ())}});
      drawTexts (onFill);
      p.restore ();
      least = qMin (least, qMin (lowest (onFill.text, fillFar, fillDeepest),
                                 qMin (lowest (onFill.muted, fillFar, fillDeepest),
                                       lowest (onFill.next, fillFar, fillDeepest))));
    }
  m_minContrast = least;
}
