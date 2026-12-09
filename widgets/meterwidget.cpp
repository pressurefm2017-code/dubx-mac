// Simple bargraph meter
// Implemented by Edson Pereira PY2SDR
// Meter ballistics, peak hold and themed drawing for DUBX

#include "meterwidget.h"

#include <cmath>

#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

#include "DubxTheme.hpp"

#include "moc_meterwidget.cpp"

namespace
{
  constexpr double attack_tau_ms {30.};     // rise: nearly immediate, but not a jump
  constexpr double release_tau_ms {380.};   // fall: a meter needle's slower return
  constexpr qint64 peak_hold_ms {1600};     // the peak mark stays put this long ...
  constexpr double peak_fall_db_per_s {14.}; // ... then sinks at this rate
  constexpr int frame_ms {33};

  struct MeterColours
  {
    QColor track;
    QColor trackBorder;
    QColor ok;
    QColor low;
    QColor hot;
    QColor peak;
    QColor gap;         // the limit between two zones
    int zoneAlpha;      // how strongly a zone tints the track, of 255
    bool modern;        // the classic look keeps the bar WSJT-X has always had
  };

  MeterColours meterColours (QPalette const& palette)
  {
    MeterColours m;
    if (DubxTheme::modern ())
      {
        auto const& c = DubxTheme::colors ();
        bool const light = DubxTheme::look () == DubxTheme::Look::Light;
        // on the light ground the idle meter must not look switched off: an inset track a
        // tone darker than the card, zones that are plainly coloured, a frame that is seen
        auto const blend = [] (QColor const& a, QColor const& b, qreal t) {
          return QColor::fromRgbF (a.redF () + (b.redF () - a.redF ()) * t, a.greenF () + (b.greenF () - a.greenF ()) * t,
                                   a.blueF () + (b.blueF () - a.blueF ()) * t);
        };
        m.track = light ? blend (c.raised, c.borderStrong, .30) : c.bg;
        m.trackBorder = light ? blend (c.borderStrong, c.muted, .30) : c.border;
        m.ok = c.ok;
        m.low = c.warn;
        m.hot = c.tx;
        m.peak = c.text;
        m.gap = light ? c.panel : m.track;
        m.zoneAlpha = light ? 112 : 84;
        m.modern = true;
      }
    else
      {
        // the colours WSJT-X has always used, on a faint track
        m.track = palette.color (QPalette::Mid);
        m.track.setAlpha (45);
        m.trackBorder = palette.color (QPalette::Mid);
        m.trackBorder.setAlpha (110);
        m.ok = QColor {85, 170, 85};
        m.low = QColor {232, 81, 0};
        m.hot = QColor {Qt::red};
        m.peak = palette.color (QPalette::WindowText);
        m.gap = palette.color (QPalette::Window);
        m.zoneAlpha = 28;
        m.modern = false;
      }
    return m;
  }

  QColor withAlpha (QColor c, int alpha)
  {
    c.setAlpha (alpha);
    return c;
  }
}

MeterWidget::MeterWidget(QWidget * parent)
  : QWidget {parent}
  , m_signal {0}
  , m_sigPeak {0}
  , m_shown {0.}
  , m_peak {0.}
  , m_peakSince {0}
  , m_lastStep {0}
  , m_frame {new QTimer {this}}
  , m_mapped {false}
{
  m_clock.start ();
  m_frame->setInterval (frame_ms);
  connect (m_frame, &QTimer::timeout, this, [this] {
    step ();
    update ();
    if (settled () || !onScreen () || !DubxTheme::animations ()) m_frame->stop ();
  });
}

void MeterWidget::setValue(int value)
{
  value = qBound (0, value, maxDb);
  step ();                    // bring the ballistics up to now before the target moves
  m_signal = value;
  if (!DubxTheme::animations ())
    {
      m_frame->stop ();
      m_shown = value;
      if (value >= m_peak)
        {
          m_peak = value;
          m_peakSince = m_clock.elapsed ();
        }
      update ();
      return;
    }
  if (value >= m_peak)
    {
      m_peak = value;
      m_peakSince = m_clock.elapsed ();
    }
  if (!settled () && onScreen () && !m_frame->isActive ()) m_frame->start ();
  update ();
}

bool MeterWidget::onScreen () const
{
  return m_mapped && isVisible () && !window ()->isMinimized ();
}

void MeterWidget::step ()
{
  auto const now = m_clock.elapsed ();
  auto const dt = static_cast<double> (qMin<qint64> (now - m_lastStep, 1000));
  m_lastStep = now;
  if (dt <= 0.) return;

  if (DubxTheme::animations ())
    {
      auto const tau = m_signal > m_shown ? attack_tau_ms : release_tau_ms;
      m_shown = m_signal + (m_shown - m_signal) * std::exp (-dt / tau);
      if (std::abs (m_shown - m_signal) < 0.05) m_shown = m_signal;
    }
  else
    {
      m_shown = m_signal;
    }

  // the peak mark: held, then falling at a steady rate, never below the bar
  auto const heldFor = now - m_peakSince;
  if (heldFor > peak_hold_ms)
    {
      auto const falling = qMin (dt, static_cast<double> (heldFor - peak_hold_ms));
      m_peak -= peak_fall_db_per_s * falling / 1000.;
    }
  if (m_peak <= qMax<double> (m_signal, m_shown))
    {
      m_peak = qMax<double> (m_signal, m_shown);
    }
}

bool MeterWidget::settled () const
{
  return m_shown == m_signal && m_peak <= m_signal + 0.01;
}

void MeterWidget::hideEvent (QHideEvent * e)
{
  m_mapped = false;
  m_frame->stop ();
  QWidget::hideEvent (e);
}

void MeterWidget::showEvent (QShowEvent * e)
{
  QWidget::showEvent (e);
  m_mapped = true;
  // what moved while the bar was away is not replayed: carry on from the reading as it is now
  step ();
  if (DubxTheme::animations () && !settled () && onScreen ()) m_frame->start ();
  update ();
}

QSize MeterWidget::sizeHint () const
{
  return {10, 100};
}

void MeterWidget::paintEvent (QPaintEvent * event)
{
  QWidget::paintEvent (event);
  if (!DubxTheme::animations ()) step ();   // the peak mark sinks with each reading

  auto const colours = meterColours (palette ());
  QRectF const target {contentsRect ()};
  if (target.height () <= 0. || target.width () <= 0.) return;

  auto const yOf = [&] (double db) {
    return target.top () + target.height () * (1. - qBound (0., db, double (maxDb)) / maxDb);
  };

  QPainter p {this};
  p.setRenderHint (QPainter::Antialiasing, true);
  // lines on the device's pixel grid at any scale factor
  auto const dpr = devicePixelRatioF ();
  auto const snap = [dpr] (double v) {return std::floor (v * dpr + 1e-6) / dpr;};   // as the scale's ticks
  auto const line = qMax (1., std::round (dpr)) / dpr;

  // the track, with the three zones as tinted grounds: too quiet, right, too hot
  auto const radius = qMin (3., target.width () / 4.);
  QPainterPath track;
  track.addRoundedRect (target.adjusted (line / 2., line / 2., -line / 2., -line / 2.), radius, radius);
  p.fillPath (track, colours.track);
  p.save ();
  p.setClipPath (track);
  auto const lowTop = snap (yOf (lowDb));
  auto const hotTop = snap (yOf (hotDb));
  p.fillRect (QRectF {QPointF {target.left (), lowTop}, target.bottomRight ()}, withAlpha (colours.low, colours.zoneAlpha));
  if (colours.modern)
    {
      p.fillRect (QRectF {QPointF {target.left (), hotTop}, QPointF {target.right (), lowTop}},
                  withAlpha (colours.ok, colours.zoneAlpha * 2 / 3));
    }
  p.fillRect (QRectF {target.topLeft (), QPointF {target.right (), hotTop}}, withAlpha (colours.hot, colours.zoneAlpha));

  // the bar: green when the level is right, amber when too quiet, red when the input clips;
  // the part above the hot mark is always red
  auto const level = m_shown;
  if (level > 0.)
    {
      QColor body = colours.ok;
      if (m_sigPeak > overloadDb) body = colours.hot;
      else if (m_peak < lowDb) body = colours.low;
      auto const top = yOf (level);
      auto const paint = [&] (QRectF const& r, QColor const& c) {
        if (r.height () <= 0.) return;
        QLinearGradient g {r.topLeft (), r.topRight ()};
        g.setColorAt (0., c.darker (112));
        g.setColorAt (0.45, c.lighter (112));
        g.setColorAt (1., c.darker (118));
        p.fillRect (r, g);
      };
      paint (QRectF {QPointF {target.left (), qMax (top, hotTop)}, target.bottomRight ()}, body);
      if (top < hotTop) paint (QRectF {QPointF {target.left (), top}, QPointF {target.right (), hotTop}}, colours.hot);
      // a bright edge on top of the bar
      p.fillRect (QRectF {target.left (), top, target.width (), qMin (1.5, target.bottom () - top)},
                  (top < hotTop ? colours.hot : body).lighter (140));
    }
  // a bar wide enough carries its own ticks every 10 dB, longer every 20 dB: the slim
  // rail of the main window shows it without the scale beside it
  if (colours.modern && target.width () >= 20.)
    {
      for (int db = 10; db < maxDb; db += 10)
        {
          auto tick = colours.peak;
          tick.setAlphaF (db % 20 == 0 ? 0.5 : 0.3);
          auto const length = snap (db % 20 == 0 ? 6. : 3.5);
          auto const y = snap (yOf (db));
          p.fillRect (QRectF {target.left (), y, length + line, line}, tick);
          p.fillRect (QRectF {target.right () - length - line, y, length + line, line}, tick);
        }
    }
  // the zone limits stay visible through the bar: a gap in the colour of the track
  if (colours.modern)
    {
      p.fillRect (QRectF {target.left (), lowTop, target.width (), line}, colours.gap);
      p.fillRect (QRectF {target.left (), hotTop, target.width (), line}, colours.gap);
    }
  p.restore ();
  p.setPen (QPen {colours.trackBorder, line});
  p.setBrush (Qt::NoBrush);
  p.drawPath (track);

  // peak-hold mark: a line across the bar with a notch on the scale side
  if (m_peak >= 0.5)
    {
      auto const y = snap (yOf (m_peak)) + line / 2.;
      auto mark = colours.peak;
      mark.setAlphaF (m_peak > level + 0.5 ? 1. : 0.7);
      auto const thickness = qMax (2., std::round (2. * dpr)) / dpr;
      p.setPen (Qt::NoPen);
      if (colours.modern)
        {
          // a hairline of the track's colour under the mark keeps it apart from the bar
          p.setBrush (withAlpha (colours.gap, 150));
          p.drawRect (QRectF {target.left () + line, y - thickness / 2. - line, target.width () - 2. * line, thickness + 2. * line});
        }
      p.setBrush (mark);
      p.drawRect (QRectF {target.left () + line, y - thickness / 2., target.width () - 2. * line, thickness});
      QPainterPath notch;
      notch.moveTo (target.right (), y - 3.5);
      notch.lineTo (target.right () - 4., y);
      notch.lineTo (target.right (), y + 3.5);
      notch.closeSubpath ();
      p.drawPath (notch);
    }
}

//
void MeterWidget::set_sigPeak(int value)
{
  if (m_sigPeak != value)
    {
      m_sigPeak = value;
      update ();
    }
}
