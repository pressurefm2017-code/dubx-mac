#include "echograph.h"
#include "commons.h"
#include <QSettings>
#include <QApplication>
#include <QDebug>
#include "echoplot.h"
#include "ui_echograph.h"
#include "moc_echograph.cpp"
#include "PerformanceTrace.hpp"
#include <QPainter>
#include <QTimer>
#include <QElapsedTimer>
#include <QCoreApplication>
#include <cmath>

// DUBX: what the echo measurement (lib/echo_meas.f90, common echocom3) says, in words and
// pictures, above the spectrum.  Left: the path of the signal to the Moon and back, moving in
// real time from the moment the transmission starts.  Middle: the verdict - echo or no echo,
// its strength in dB (2500 Hz) with the limits, how sure.  Right: every cycle so far - the
// cycles alone (bars; their scatter is the libration fading) and the running result (line with
// its error band).  Display only: it reads the measurement and the time, and sets nothing.
class EchoMeter final : public QWidget
{
public:
  explicit EchoMeter (QWidget * parent = nullptr)
    : QWidget {parent}
  {
    setMinimumHeight (168);
    setMaximumHeight (168);
    setSizePolicy (QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_timer.setInterval (40);
    QObject::connect (&m_timer, &QTimer::timeout, this, [this] {
        m_shown += 0.15*(m_target - m_shown);          // the number glides to its new value
        m_grow = qMin (1.0, m_grow + 0.08);            // the newest point of the history grows in
        update ();
      });
  }

  void txStarted (double echoDelay)
  {
    m_txStart.start ();
    m_haveTx = true;
    m_delay = echoDelay > 2.0 && echoDelay < 3.0 ? echoDelay : 2.56;
  }

  void measured ()
  {
    float const v = echocom3_.snr > -90.f ? echocom3_.snr : echocom3_.snrhi;
    m_target = v;
    if (m_lastMeas < 0 || echocom3_.nhist <= 1) m_shown = v;
    m_lastMeas = echocom3_.nmeas;
    m_grow = 0.;
    update ();
  }

protected:
  void showEvent (QShowEvent *) override {m_timer.start ();}
  void hideEvent (QHideEvent *) override {m_timer.stop ();}

  void paintEvent (QPaintEvent *) override
  {
    QPainter p {this};
    p.setRenderHint (QPainter::Antialiasing, true);
    p.fillRect (rect (), QColor {16, 20, 28});
    int const w = width (), h = height ();
    int const wPath = qBound (150, w/5, 240);
    int const wHist = qBound (150, 3*w/10, 420);
    drawPath (p, QRectF (6, 6, wPath - 12, h - 12));
    drawHistory (p, QRectF (w - wHist + 6, 6, wHist - 12, h - 12));
    drawVerdict (p, QRectF (wPath, 6, w - wPath - wHist, h - 12));
  }

private:
  static QString tx (char const * s) {return QCoreApplication::translate ("EchoGraph", s);}

  void drawPath (QPainter& p, QRectF const& r)
  {
    double const TXLEN = 6*4096/12000.0;               // seconds of tone in an echo transmission
    double const t = m_haveTx ? 0.001*m_txStart.elapsed () : 1.e9;
    double const xE = r.left () + 16, xM = r.right () - 12, y = r.top () + 44;
    QFont f {"Segoe UI"}; f.setPixelSize (11); p.setFont (f);
    p.setPen (QPen {QColor {70, 80, 96}, 1, Qt::DotLine});
    p.drawLine (QPointF {xE, y - 7}, QPointF {xM, y - 7});
    p.drawLine (QPointF {xE, y + 7}, QPointF {xM, y + 7});
    // the tone as a train of TXLEN seconds: out on the upper lane, back on the lower one
    auto pos = [&] (double age) {return qBound (0.0, age/(0.5*m_delay), 2.0);};   // 0 Earth, 1 Moon, 2 Earth
    if (t < m_delay + TXLEN + 0.3) {
      double const head = pos (t), tail = pos (t - TXLEN);
      auto lane = [&] (double a, double b, bool out) {
        if (b <= a) return;
        double const x1 = out ? xE + (xM - xE)*a : xM - (xM - xE)*(a - 1.0);
        double const x2 = out ? xE + (xM - xE)*b : xM - (xM - xE)*(b - 1.0);
        p.setPen (QPen {out ? QColor {255, 170, 60} : QColor {90, 230, 140}, out ? 4.0 : 2.5,
                        Qt::SolidLine, Qt::RoundCap});
        p.drawLine (QPointF {x1, out ? y - 7 : y + 7}, QPointF {x2, out ? y - 7 : y + 7});
      };
      lane (qMin (tail, 1.0), qMin (head, 1.0), true);
      lane (qMax (tail, 1.0), qMax (head, 1.0), false);
    }
    p.setPen (Qt::NoPen);
    p.setBrush (QColor {70, 140, 255}); p.drawEllipse (QPointF {xE, y}, 11, 11);
    p.setBrush (QColor {200, 200, 190}); p.drawEllipse (QPointF {xM, y}, 7, 7);
    p.setPen (QColor {150, 160, 175});
    p.drawText (QRectF (r.left (), y + 16, 80, 14), Qt::AlignLeft, tx (QT_TRANSLATE_NOOP ("EchoGraph", "Earth")));
    p.drawText (QRectF (r.right () - 80, y + 16, 80, 14), Qt::AlignRight, tx (QT_TRANSLATE_NOOP ("EchoGraph", "Moon")));
    QString phase; QColor c {150, 160, 175};
    if (t < TXLEN) {phase = tx (QT_TRANSLATE_NOOP ("EchoGraph", "Transmitting")); c = QColor {255, 170, 60};}
    else if (t < m_delay) {phase = tx (QT_TRANSLATE_NOOP ("EchoGraph", "Waiting for the echo")); c = QColor {220, 220, 140};}
    else if (t < m_delay + TXLEN) {phase = tx (QT_TRANSLATE_NOOP ("EchoGraph", "Receiving the echo")); c = QColor {90, 230, 140};}
    else if (m_haveTx && t < 12.0) phase = tx (QT_TRANSLATE_NOOP ("EchoGraph", "Measuring"));
    else phase = tx (QT_TRANSLATE_NOOP ("EchoGraph", "Not transmitting"));
    f.setPixelSize (13); f.setBold (true); p.setFont (f);
    p.setPen (c);
    p.drawText (QRectF (r.left (), r.top (), r.width (), 18), Qt::AlignLeft, phase);
    f.setBold (false); f.setPixelSize (11); p.setFont (f);
    p.setPen (QColor {150, 160, 175});
    p.drawText (QRectF (r.left (), r.bottom () - 34, r.width (), 14), Qt::AlignLeft,
                tx (QT_TRANSLATE_NOOP ("EchoGraph", "Echo delay %1 s")).arg (m_delay, 0, 'f', 2));
    p.drawText (QRectF (r.left (), r.bottom () - 18, r.width (), 14), Qt::AlignLeft,
                tx (QT_TRANSLATE_NOOP ("EchoGraph", "Distance %1 km")).arg (qRound (0.5*m_delay*299792.458/100.0)*100));
  }

  void drawVerdict (QPainter& p, QRectF const& r)
  {
    auto const& e = echocom3_;
    QFont f {"Segoe UI"};
    QString head; QColor c;
    if (e.nhist < 1) {head = tx (QT_TRANSLATE_NOOP ("EchoGraph", "No measurement yet")); c = QColor {150, 160, 175};}
    else if (e.ndet >= 2) {head = tx (QT_TRANSLATE_NOOP ("EchoGraph", "ECHO DETECTED")); c = QColor {90, 230, 140};}
    else if (e.ndet == 1) {head = tx (QT_TRANSLATE_NOOP ("EchoGraph", "Echo probable")); c = QColor {235, 215, 110};}
    else {head = tx (QT_TRANSLATE_NOOP ("EchoGraph", "No echo so far")); c = QColor {170, 175, 185};}
    f.setPixelSize (15); f.setBold (true); p.setFont (f); p.setPen (c);
    p.drawText (QRectF (r.left (), r.top (), r.width (), 20), Qt::AlignHCenter, head);
    if (e.nhist < 1) return;
    f.setPixelSize (34); p.setFont (f);
    QString big;
    if (e.snr > -90.f) big = tx (QT_TRANSLATE_NOOP ("EchoGraph", "%1 dB")).arg (m_shown, 0, 'f', 1);
    else big = tx (QT_TRANSLATE_NOOP ("EchoGraph", "< %1 dB")).arg (m_shown, 0, 'f', 1);
    p.drawText (QRectF (r.left (), r.top () + 22, r.width (), 42), Qt::AlignHCenter, big);
    f.setPixelSize (12); f.setBold (false); p.setFont (f);
    p.setPen (QColor {190, 198, 210});
    QString l1, l2, l3;
    if (e.snr > -90.f)
      l1 = tx (QT_TRANSLATE_NOOP ("EchoGraph", "in 2500 Hz, between %1 and %2 dB")).arg (e.snrlo, 0, 'f', 1).arg (e.snrhi, 0, 'f', 1);
    else
      l1 = tx (QT_TRANSLATE_NOOP ("EchoGraph", "if there is an echo, it is weaker than this"));
    if (e.ndet >= 1) {
      l2 = tx (QT_TRANSLATE_NOOP ("EchoGraph", "DF %1 +-%2 Hz")).arg (e.dfm, 0, 'f', 1).arg (e.dferr, 0, 'f', 1);
      if (e.wmeas > 0.f)
        l3 = tx (QT_TRANSLATE_NOOP ("EchoGraph", "width %1 Hz (predicted %2)")).arg (e.wmeas, 0, 'f', 1).arg (e.wpred, 0, 'f', 1);
    } else if (e.zdet > 0.5f) {
      // the excess grows as the square root of the number of cycles
      int const need = qRound (e.nhist*double (e.zthr)*e.zthr/(double (e.zdet)*e.zdet));
      if (need > e.nhist && need < 5000) l2 = tx (QT_TRANSLATE_NOOP ("EchoGraph", "at this rate about %1 cycles are needed")).arg (need);
    }
    p.drawText (QRectF (r.left (), r.top () + 66, r.width (), 16), Qt::AlignHCenter, l1);
    p.drawText (QRectF (r.left (), r.top () + 82, r.width (), 16), Qt::AlignHCenter, l2);
    p.drawText (QRectF (r.left (), r.top () + 98, r.width (), 16), Qt::AlignHCenter, l3);
    // how sure: the excess over the noise in deviations, against the threshold
    QRectF bar {r.left () + 20, r.bottom () - 26, r.width () - 40, 8};
    double const full = qMax (3.0*e.zthr, 1.2*double (e.zdet));
    p.setPen (Qt::NoPen); p.setBrush (QColor {40, 48, 60}); p.drawRoundedRect (bar, 4, 4);
    QRectF fill = bar; fill.setWidth (bar.width ()*qBound (0.0, double (e.zdet)/full, 1.0));
    p.setBrush (c); p.drawRoundedRect (fill, 4, 4);
    double const xt = bar.left () + bar.width ()*e.zthr/full;
    p.setPen (QPen {QColor {255, 255, 255, 200}, 1.5});
    p.drawLine (QPointF {xt, bar.top () - 3}, QPointF {xt, bar.bottom () + 3});
    p.setPen (QColor {150, 160, 175});
    p.drawText (QRectF (r.left (), r.bottom () - 15, r.width (), 15), Qt::AlignHCenter,
                tx (QT_TRANSLATE_NOOP ("EchoGraph", "%1 sigma over the noise (needed %2), cycles: %3"))
                .arg (e.zdet, 0, 'f', 1).arg (e.zthr, 0, 'f', 1).arg (e.nhist));
  }

  void drawHistory (QPainter& p, QRectF const& r)
  {
    auto const& e = echocom3_;
    QFont f {"Segoe UI"}; f.setPixelSize (10); p.setFont (f);
    QRectF const a {r.left () + 30, r.top () + 16, r.width () - 34, r.height () - 32};
    p.setPen (QColor {150, 160, 175});
    p.drawText (QRectF (r.left (), r.top (), r.width (), 14), Qt::AlignLeft,
                tx (QT_TRANSLATE_NOOP ("EchoGraph", "Cycles: bars - each alone, line - average")));
    p.setPen (QPen {QColor {60, 70, 85}, 1});
    p.setBrush (Qt::NoBrush);
    p.drawRect (a);
    int const n = qMin (int (e.nhist), ECHO_NH);
    if (n < 1) return;
    // dB scale that holds the running result and the stronger single cycles
    double lo = 1.e9, hi = -1.e9;
    for (int i = 0; i < n; ++i) {
      double const v = e.hsnr[i] > -90.f ? e.hsnr[i] : e.hhi[i];
      lo = qMin (lo, v); hi = qMax (hi, v);
      if (e.hr[i] > 0.f) hi = qMax (hi, 10.0*std::log10 (double (e.hr[i])));
    }
    lo = 5.0*std::floor ((lo - 4.0)/5.0); hi = 5.0*std::ceil ((hi + 1.0)/5.0);
    auto Y = [&] (double dB) {return a.bottom () - a.height ()*qBound (0.0, (dB - lo)/(hi - lo), 1.0);};
    for (double dB = lo; dB <= hi + 0.1; dB += (hi - lo > 20.0 ? 10.0 : 5.0)) {
      p.setPen (QPen {QColor {45, 54, 68}, 1});
      p.drawLine (QPointF {a.left (), Y (dB)}, QPointF {a.right (), Y (dB)});
      p.setPen (QColor {130, 140, 155});
      p.drawText (QRectF (r.left (), Y (dB) - 7, 27, 14), Qt::AlignRight | Qt::AlignVCenter,
                  QString::number (qRound (dB)));
    }
    int const shown = qMax (n, 12);
    double const step = a.width ()/shown;
    QPolygonF line, band;
    for (int i = 0; i < n; ++i) {
      double const x = a.left () + (i + 0.5)*step;
      double const g = i == n - 1 ? m_grow : 1.0;
      if (e.hr[i] > 0.f) {
        double const yb = a.bottom () - g*(a.bottom () - Y (10.0*std::log10 (double (e.hr[i]))));
        p.fillRect (QRectF (x - 0.35*step, yb, qMax (1.0, 0.7*step), a.bottom () - yb), QColor {70, 130, 200, 150});
      } else {
        p.fillRect (QRectF (x - 0.35*step, a.bottom () - 2, qMax (1.0, 0.7*step), 2), QColor {110, 110, 120});
      }
      if (e.hsnr[i] > -90.f) {
        line << QPointF {x, Y (e.hsnr[i])};
        band << QPointF {x, Y (e.hhi[i])};
      } else {                                         // upper limit: a small arrow down
        p.setPen (QPen {QColor {170, 175, 185}, 1});
        double const yy = Y (e.hhi[i]);
        p.drawLine (QPointF {x - 2, yy}, QPointF {x + 2, yy});
        p.drawLine (QPointF {x, yy}, QPointF {x, yy + 5});
      }
    }
    if (line.size () >= 1) {
      for (int i = n - 1; i >= 0; --i)
        if (e.hsnr[i] > -90.f) band << QPointF {a.left () + (i + 0.5)*step, Y (e.hlo[i])};
      p.setPen (Qt::NoPen); p.setBrush (QColor {90, 230, 140, 45}); p.drawPolygon (band);
      p.setPen (QPen {QColor {90, 230, 140}, 1.8}); p.setBrush (Qt::NoBrush); p.drawPolyline (line);
      p.setBrush (QColor {90, 230, 140}); p.drawEllipse (line.last (), 3, 3);
    }
    p.setPen (QColor {130, 140, 155});
    p.drawText (QRectF (a.left (), a.bottom () + 1, a.width (), 14), Qt::AlignRight, tx (QT_TRANSLATE_NOOP ("EchoGraph", "dB in 2500 Hz")));
  }

  QTimer m_timer;
  QElapsedTimer m_txStart;
  bool m_haveTx {false};
  double m_delay {2.56};
  double m_shown {-30.}, m_target {-30.}, m_grow {1.};
  int m_lastMeas {-1};
};

#define NSMAX2 1366

EchoGraph::EchoGraph(QSettings * settings, QWidget *parent) :
  QDialog {parent, Qt::Window | Qt::WindowTitleHint | Qt::WindowCloseButtonHint | Qt::WindowMinimizeButtonHint},
  m_settings (settings),
  ui(new Ui::EchoGraph)
{
  PerformanceTrace::Phase construction {"echograph.construct"};
  ui->setupUi(this);
  setWindowTitle (QApplication::applicationName () + " - " + tr ("Echo Graph"));
  installEventFilter(parent);                   //Installing the filter
  ui->echoPlot->setCursor(Qt::CrossCursor);
  setMaximumWidth(2048);
  setMaximumHeight(1060);
  ui->echoPlot->setMaximumHeight(800);
  m_meter = new EchoMeter {this};
  ui->verticalLayout->insertWidget (0, m_meter);

//Restore user's settings
  m_settings->beginGroup("EchoGraph");
  restoreGeometry (m_settings->value ("geometry", saveGeometry ()).toByteArray ());
  ui->echoPlot->setPlotZero(m_settings->value("PlotZero", 0).toInt());
  ui->echoPlot->setPlotGain(m_settings->value("PlotGain", 0).toInt());
  ui->zeroSlider->setValue(ui->echoPlot->getPlotZero());
  ui->gainSlider->setValue(ui->echoPlot->getPlotGain());
  int n=m_settings->value("Smooth",0).toInt();
  ui->echoPlot->m_smooth=n;
  ui->smoothSpinBox->setValue(n);
  n=m_settings->value("EchoBPP",1).toInt();
  ui->echoPlot->m_binsPerPixel=n;
  ui->binsPerPixelSpinBox->setValue(n);
  ui->echoPlot->m_blue=m_settings->value("BlueCurve",false).toBool();
  m_nColor=m_settings->value("EchoColors",0).toInt();
  ui->cbBaseline->setChecked(m_settings->value("Baseline",false).toBool());
  m_settings->endGroup();
  ui->echoPlot->setColors(m_nColor);
}

EchoGraph::~EchoGraph()
{
  saveSettings();
}

void EchoGraph::closeEvent (QCloseEvent * e)
{
  saveSettings ();
  QDialog::closeEvent (e);
}

void EchoGraph::saveSettings()
{
//Save user's settings
  m_settings->beginGroup("EchoGraph");
  m_settings->setValue ("geometry", saveGeometry ());
  m_settings->setValue("PlotZero",ui->echoPlot->m_plotZero);
  m_settings->setValue("PlotGain",ui->echoPlot->m_plotGain);
  m_settings->setValue("Smooth",ui->echoPlot->m_smooth);
  m_settings->setValue("EchoBPP",ui->echoPlot->m_binsPerPixel);
  m_settings->setValue("BlueCurve",ui->echoPlot->m_blue);
  m_settings->setValue("EchoColors",m_nColor);
  m_settings->setValue("Baseline",ui->cbBaseline->isChecked());
  m_settings->endGroup();
}

void EchoGraph::plotSpec()
{
  ui->echoPlot->draw();
  ui->nsum_label->setText("N: " + QString::number(echocom_.nsum));
  m_meter->measured ();
}

void EchoGraph::txStarted (double echoDelay)
{
  m_meter->txStarted (echoDelay);
}

void EchoGraph::on_smoothSpinBox_valueChanged(int n)
{
  ui->echoPlot->setSmooth(n);
  ui->echoPlot->draw();
}

void EchoGraph::on_gainSlider_valueChanged(int value)
{
  ui->echoPlot->setPlotGain(value);
  ui->echoPlot->draw();
}

void EchoGraph::on_zeroSlider_valueChanged(int value)
{
  ui->echoPlot->setPlotZero(value);
  ui->echoPlot->draw();
}

void EchoGraph::on_binsPerPixelSpinBox_valueChanged(int n)
{
  ui->echoPlot->m_binsPerPixel=n;
  ui->echoPlot->DrawOverlay();
  ui->echoPlot->draw();
}

void EchoGraph::on_pbColors_clicked()
{
  m_nColor = (m_nColor+1) % 6;
  ui->echoPlot->setColors(m_nColor);
}

void EchoGraph::on_cbBaseline_toggled(bool b)
{
  ui->echoPlot->setBaseline(b);
}

bool EchoGraph::baseline()
{
  return ui->cbBaseline->isChecked();
}

void EchoGraph::clearAvg()
{
  for(int i=0; i<4096; i++) {
    echocom_.blue[i]=0;
    echocom_.red[i]=0;
  }
  echocom_.nsum=0;
  echocom3_.nhist=0;
  echocom3_.ndet=0;
  plotSpec();
}
