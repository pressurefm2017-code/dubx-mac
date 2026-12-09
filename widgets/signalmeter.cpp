// Simple bargraph dB meter
// Implemented by Edson Pereira PY2SDR
//

#include "signalmeter.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QFontMetrics>
#include <QDebug>
#include <QEvent>
#include <QMargins>

#include <cmath>

#include "DubxTheme.hpp"

#include "meterwidget.h"

#include "moc_signalmeter.cpp"

namespace
{
  // The value of a scale position, as the bar draws it (MeterWidget::paintEvent).
  constexpr int maxDb {MeterWidget::maxDb};
}

class Scale final
  : public QWidget
{
public:
  explicit Scale (QWidget * parent = 0)
    : QWidget {parent}
  {
    setSizePolicy (QSizePolicy::Minimum, QSizePolicy::MinimumExpanding);
  }

  QSize sizeHint () const override
  {
    return minimumSizeHint ();
  }

  QSize minimumSizeHint () const override
  {
    QFontMetrics font_metrics {labelFont (), nullptr};
    return {(DubxTheme::modern () ? strip_width + 1 : 0) + tick_length + text_indent + font_metrics.horizontalAdvance ("00+"),
        (font_metrics.height () + line_spacing) * maxDb / label_step};
  }

  // the bar's margins that put its 0 and 90 dB at this scale's end ticks
  QMargins barMargins () const
  {
    QFontMetrics font_metrics {labelFont (), nullptr};
    auto const half = font_metrics.ascent () / 2;
    return {0, half, 0, half + font_metrics.descent ()};
  }

protected:
  void paintEvent (QPaintEvent * event) override
  {
    QWidget::paintEvent (event);

    QPainter p {this};
    p.setFont (labelFont ());
    auto const& target = contentsRect ();
    auto const margins = barMargins ();
    double const top = target.top () + margins.top ();
    double const span = target.height () - margins.top () - margins.bottom ();
    if (span <= 0) return;
    QFontMetricsF font_metrics {p.font (), this};
    auto const yOf = [&] (int db) {return top + span * (1. - double (db) / maxDb);};

    QColor line;
    QColor minor;
    QColor text;
    QColor low;
    QColor ok;
    QColor hot;
    bool const modern = DubxTheme::modern ();
    if (modern)
      {
        auto const& c = DubxTheme::colors ();
        line = c.muted;
        minor = c.faint;
        text = c.muted;
        low = c.warn;
        ok = c.ok;
        hot = c.tx;
      }
    else
      {
        line = text = palette ().color (QPalette::WindowText);
        minor = line;
        minor.setAlpha (line.alpha () * 6 / 10);
        low = QColor {232, 81, 0};
        ok = line;
        hot = QColor {Qt::red};
      }

    // everything on the device's pixel grid: crisp at 125 % and 150 % too
    auto const dpr = devicePixelRatioF ();
    auto const snap = [dpr] (double v) {return std::floor (v * dpr + 1e-6) / dpr;};   // the row a tick lies in
    auto const px = qMax (1., std::round (dpr)) / dpr;
    p.setRenderHint (QPainter::Antialiasing, false);
    p.setPen (Qt::NoPen);

    // the spine: the three zones of the level as a strip (modern looks) or a line; the
    // tick at a zone's limit is the gap between two zones
    double const left = target.left ();
    double const spine = modern ? std::round (strip_width * dpr) / dpr : px;
    auto const yBottom = snap (yOf (0)) + px;
    auto const yLow = snap (yOf (MeterWidget::lowDb));
    auto const yHot = snap (yOf (MeterWidget::hotDb));
    auto const yTop = snap (yOf (maxDb));
    auto const gap = modern ? px : 0.;
    p.fillRect (QRectF {QPointF {left, yLow + gap}, QPointF {left + spine, yBottom}}, low);
    p.fillRect (QRectF {QPointF {left, yHot + gap}, QPointF {left + spine, yLow}}, ok);
    p.fillRect (QRectF {QPointF {left, yTop}, QPointF {left + spine, yHot}}, hot);

    // ticks every 5 dB, longer every 10 dB, numbers every 20 dB
    double const x = left + spine + (modern ? px : 0.);
    for (int db = 0; db <= maxDb; db += 5)
      {
        auto const y = snap (yOf (db));
        bool const major = db % 10 == 0;
        p.fillRect (QRectF {x, y, double (major ? tick_length : tick_length / 2 + (modern ? 1 : 0)), px}, major ? line : minor);
        if (db % label_step == 0)
          {
            p.setRenderHint (QPainter::TextAntialiasing, true);
            p.setPen (text);
            // the digits centred on their tick
            p.drawText (QPointF {x + tick_length + text_indent,
                                 modern ? y + px / 2. + font_metrics.capHeight () / 2. : y + 0.5 + font_metrics.ascent () / 2. - 1.},
                        QString::number (db));
            p.setPen (Qt::NoPen);
          }
      }
  }

  void changeEvent (QEvent * e) override
  {
    QWidget::changeEvent (e);
    if (e->type () == QEvent::FontChange) updateGeometry ();
  }

private:
  QFont labelFont () const
  {
    // QFont::pointSizeF () is -1 for a font sized in pixels: scaledFont knows both
    return DubxTheme::modern () ? DubxTheme::scaledFont (font (), 0.88, 6.5) : font ();
  }

  static int constexpr strip_width {3};
  static int constexpr tick_length {5};
  static int constexpr text_indent {3};
  static int constexpr line_spacing {0};
  static int constexpr label_step {20};
};

namespace
{
  // The reading under the bar.  It asks for the room of its widest text - two of the widest
  // digit of its font - whatever it shows: in the slim levels rail the reading is the widest
  // part, and a rail that grows when "9 dB" becomes "10 dB" takes that width from everything
  // beside it.  The waterfall then has another width and is drawn anew from its kept rows, the
  // decode panes are laid out again - with a level that moves around 10 dB (no audio, the
  // receiver muted while transmitting) the window did that all the time.
  class Reading final
    : public QLabel
  {
  public:
    using QLabel::QLabel;

    QSize sizeHint () const override {return widest (QLabel::sizeHint ());}
    QSize minimumSizeHint () const override {return widest (QLabel::minimumSizeHint ());}

  private:
    QSize widest (QSize hint) const
    {
      // the width of a text as the label itself measures it; what the frame, the margins and
      // the style add to it stays as the label counts it
      QFontMetrics const metrics {font ()};
      int const flags = int (alignment ()) & ~int (Qt::AlignVCenter | Qt::AlignTop);
      auto const wide = [&] (QString const& t) {return metrics.boundingRect (QRect {0, 0, 2000, 2000}, flags, t).width ();};
      int most = 0;
      for (int d = 0; d < 10; ++d) most = qMax (most, wide (SignalMeter::tr ("%1 dB").arg (11*d)));
      hint.setWidth (qMax (0, hint.width () - wide (text ())) + qMax (most, wide (text ())));
      return hint;
    }
  };
}

SignalMeter::SignalMeter (QWidget * parent)
  : QFrame {parent}
{
  auto outer_layout = new QVBoxLayout;
  outer_layout->setSpacing (0);

  auto inner_layout = new QHBoxLayout;
  inner_layout->setContentsMargins (0, 0, 0, 0);
  inner_layout->setSpacing (0);

  m_meter = new MeterWidget;
  m_meter->setSizePolicy (QSizePolicy::Minimum, QSizePolicy::Minimum);
  inner_layout->addWidget (m_meter);

  auto * scale = new Scale;
  m_scale = scale;
  inner_layout->addWidget (m_scale);
  m_meter->setContentsMargins (scale->barMargins ());

  m_reading = new Reading (this);

  outer_layout->addLayout (inner_layout);
  outer_layout->addWidget (m_reading);
  setLayout (outer_layout);
}

void SignalMeter::setValue(float value, float valueMax)
{
  if(value<0) value=0;
  m_meter->setContentsMargins (static_cast<Scale *> (m_scale)->barMargins ());
  m_meter->setValue(int(value));
  m_meter->set_sigPeak(valueMax);
  m_reading->setText (tr ("%1 dB").arg (int (value + 0.5)));
}
