#include "plotter.h"
#include <cmath>
#include <QDateTime>
#include <math.h>
#include <QAction>
#include <QMenu>
#include <QPainter>
#include <QDateTime>
#include <QPen>
#include <QMouseEvent>
#include <QDebug>
#include <QPainterPath>
#include <QLinearGradient>
#include <QImage>
#include "qt_helpers.hpp"
#include "DubxTheme.hpp"
#include "DubxGpuRender.hpp"
#include "commons.h"
#include "Q65Like.hpp"
#include "DubProfile.hpp"
#include "moc_plotter.cpp"
#include <algorithm>
#include <fstream>
#include <iostream>

#define MAX_SCREENSIZE 8192
namespace
{
  // Matches WideGraph's m_swide capacity and dialog width limit.
  constexpr int kWaterfallStorageWidth = 2048;

  int drawablePixel(int x, int extent)
  {
    if(extent <= 1) return 0;
    if(x < 0) return 0;
    if(x >= extent) return extent - 1;
    return x;
  }

  // The waterfall's colours: 1024 steps interpolated from the 256 of the palette, so that
  // a slow fade or a weak trace is a smooth gradient instead of visible bands.  Rebuilt
  // whenever the palette changes.
  int const lutSize = 1024;
  QVector<QRgb> const& waterfallLut ()
  {
    static QVector<QRgb> lut;
    static quint64 key = 0;
    quint64 k = 1469598103934665603ull;
    for (auto const& c : g_ColorTbl) {k ^= c.rgb (); k *= 1099511628211ull;}
    if (lut.size () == lutSize && k == key) return lut;
    key = k;
    lut.resize (lutSize);
    int const n = g_ColorTbl.size ();
    for (int i = 0; i < lutSize; ++i)
      {
        if (n < 2) {lut[i] = qRgb (i/4, i/4, i/4); continue;}
        double const pos = i*(n - 1.0)/(lutSize - 1.0);
        int const a = qMin (n - 2, int (pos));
        double const t = pos - a;
        auto const& c0 = g_ColorTbl[a];
        auto const& c1 = g_ColorTbl[a + 1];
        lut[i] = qRgb (qRound (c0.red () + (c1.red () - c0.red ())*t),
                       qRound (c0.green () + (c1.green () - c0.green ())*t),
                       qRound (c0.blue () + (c1.blue () - c0.blue ())*t));
      }
    return lut;
  }

  // the overlays are drawn at the screen's own resolution (sharp text and lines at 125-200 %);
  // the waterfall itself keeps one column per frequency step
  QPixmap screenPixmap (int w, int h, qreal dpr)
  {
    QPixmap p {qMax (1, qRound (w*dpr)), qMax (1, qRound (h*dpr))};
    p.setDevicePixelRatio (dpr);
    return p;
  }

  QColor rxMarkColour () {return DubxTheme::modern () ? QColor {61, 214, 245} : QColor {Qt::green};}
  QColor txMarkColour () {return DubxTheme::modern () ? QColor {255, 90, 95} : QColor {Qt::red};}
}

extern "C" {
  void flat4_(float swide[], int* iz, int* nflatten);
  void plotsave_(float swide[], int* m_w , int* m_h1, int* irow);
}

extern dec_data_t& dec_data;

CPlotter::CPlotter(QWidget *parent) :                  //CPlotter Constructor
  QFrame {parent},
//  m_set_freq_action {new QAction {tr ("&Set Rx && Tx Offset"), this}},
  m_bScaleOK {false},
  m_bReference {false},
  m_bReference0 {false},
  m_plotZero {0},
  m_plotGain {0},
  m_plot2dGain {0},
  m_plot2dZero {0},
  m_nSubMode {0},
  m_Running {false},
  m_paintEventBusy {false},
  m_dialFreq {0.},
  m_sum {},
  m_dBStepSize {10},
  m_line {0},
  m_fSample {12000},
  m_nsps {6912},
  m_Percent2DScreen {30},      //percent of screen used for 2D display
  m_Percent2DScreen0 {0},
  m_rxFreq {1020},
  m_txFreq {0},
  m_lastMouseX {-1},
  m_lastPaintedX {-1}
//  m_tol {100}
{
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  setFocusPolicy(Qt::StrongFocus);
  setAttribute(Qt::WA_PaintOnScreen,false);
  setAutoFillBackground(false);
  setAttribute(Qt::WA_OpaquePaintEvent, false);
  setAttribute(Qt::WA_NoSystemBackground, true);
  setMouseTracking(true);
  m_bReplot=false;

  m_animTimer.setInterval (15);
  connect (&m_animTimer, &QTimer::timeout, this, [this] {
      if (rulerAnimProgress () >= 1.) {
        m_anim.active = false;
        m_anim.oldScale = QPixmap {};
        m_anim.old2D = QPixmap {};
        m_animTimer.stop ();
      }
      update ();
    });
  connect (DubxGpuRender::notifier (), &DubxGpuRender::Notifier::renderChanged, this, &CPlotter::setRenderBackend);
  setRenderBackend (DubxGpuRender::render ());

  // contextual pop up menu
//  setContextMenuPolicy (Qt::CustomContextMenu);
//  connect (this, &QWidget::customContextMenuRequested, [this] (QPoint const& pos) {
//      QMenu menu {this};
//      menu.addAction (m_set_freq_action);
//      auto const& connection = connect (m_set_freq_action, &QAction::triggered, [this, pos] () {
//          int newFreq = FreqfromX (pos.x ()) + .5;
//          emit setFreq1 (newFreq, newFreq);
//        });
//      menu.exec (mapToGlobal (pos));
//      disconnect (connection);
//    });
}

CPlotter::~CPlotter() { }                                      // Destructor

QSize CPlotter::minimumSizeHint() const
{
  return QSize(50, 50);
}

QSize CPlotter::sizeHint() const
{
  return QSize(180, 180);
}

void CPlotter::resizeEvent(QResizeEvent* )                    //resizeEvent()
{
  if(!size().isValid()) return;
  if (m_glView && m_glView->geometry () != rect ()) m_glView->setGeometry (rect ());
  auto const dpr = devicePixelRatioF ();
  if( m_Size != size() or (m_bReference != m_bReference0) or
      m_Percent2DScreen != m_Percent2DScreen0 or dpr != m_dpr) {
    m_dpr = dpr;
    // wide mode: its rows are not kept as spectra.  The picture of the waterfall is kept and
    // fitted to the new width - the band it shows is the same - with the times of its rows
    // (where the decoded frames are outlined); it used to start anew, black, with every
    // change of size.
    QImage wideRows;
    int wideWidth = 0;
    QVector<qint64> wideRowMs;
    if (m_wb && wfReady () && !m_wbRowMs.isEmpty ()) {
      wideWidth = wbWidth ();
      wideRows = m_glView ? wfLinear () : m_WaterfallPixmap.toImage ();
      wideRowMs = m_wbRowMs;
    }
    m_Size = size();
    m_scale.setWidth(m_Size.width());
    m_h = m_Size.height();
    m_h2 = m_Percent2DScreen*m_h/100.0;
    if(m_h2>m_h-30) m_h2=m_h-30;
    if(m_bReference) m_h2=m_h-30;
    if(m_h2<1) m_h2=1;
    m_h1=m_h-m_h2;
//    m_line=0;
    m_DialOverlayPixmap = screenPixmap(m_Size.width(), m_h, dpr);
    m_DialOverlayPixmap.fill(Qt::transparent);
    m_HoverOverlayPixmap = screenPixmap(m_Size.width(), m_h, dpr);
    m_HoverOverlayPixmap.fill(Qt::transparent);
    m_2DPixmap = screenPixmap(m_Size.width(), m_h2, dpr);
    m_2DPixmap.fill(Qt::black);
    wfAllocate();
    if (!wideRows.isNull () && wideWidth > 0 && m_h1 > 0) {
      int const rows = qMin (wideRows.height (), m_h1);
      int const width = wbWidth ();
      wfPaint (0, rows, [&] (QPainter& painter) {
        painter.setRenderHint (QPainter::SmoothPixmapTransform, width < wideWidth);
        painter.drawImage (QRect {0, 0, width, rows}, wideRows, QRect {0, 0, wideWidth, rows});
      });
      m_wbRowMs = wideRowMs;
      m_wbRowMs.resize (m_h1);
    }
    m_jttyRows.resize (m_h1);
    m_rowTimes.resize (m_h1);
    m_rowStamps.resize (m_h1);
    m_OverlayPixmap = screenPixmap(m_Size.width(), m_h2, dpr);
    m_OverlayPixmap.fill(Qt::black);
    m_ScalePixmap = screenPixmap(m_scale.width(), 30, dpr);
    m_ScalePixmap.fill(Qt::white);
    m_Percent2DScreen0 = m_Percent2DScreen;
    m_bResized = true;
    m_vpixperdiv = float(m_h2)/float(VERT_DIVS);
    m_x=0;
    DrawOverlay();
    // the spectrum panel shows its ground and its grid at once, also while no audio comes in
    // (the curve is drawn on a copy of the overlay with the next row)
    if (!m_OverlayPixmap.isNull ()) {
      m_2DPixmap = m_OverlayPixmap.copy ();
      m_2DPixmap.setDevicePixelRatio (m_OverlayPixmap.devicePixelRatio ());
    }
    if (m_wb) drawWidebandSpectrum ();          // (the curve of the last row; the next one fits the new width)
    if(m_bScaleOK) drawSavedWaterfall();
    return;
  }
  DrawOverlay();
  if(m_bScaleOK) drawSavedWaterfall();
}

void CPlotter::paintEvent(QPaintEvent *)                                // paintEvent()
{
  if (m_glView) {                       // the video card draws (see paintContents)
    m_glView->update ();
    return;
  }
  QPainter painter(this);
  paintContents (painter);
}

void CPlotter::paintContents (QPainter& painter)
{
  if(m_paintEventBusy) return;
  m_paintEventBusy=true;
  m_glPainting = m_glView != nullptr;
  if (m_anim.active) {
    paintAnimatedLayer (painter, QRect {0, 0, m_scale.width (), 30}, rulerGround (),
                        m_anim.oldScale, m_anim.oldScaleMap, m_ScalePixmap, m_anim.to);
  } else {
  painter.drawPixmap(0,0,m_ScalePixmap);
  }
  if (m_glView) {
    m_glView->drawRing (painter, m_wfRing, m_wfHead, m_wfDirty, m_wfAllDirty,
                        QRect {0, waterfallTop (), m_scale.width (), m_h1});
  } else {
  painter.drawPixmap(0,waterfallTop(),m_WaterfallPixmap,0,0,m_scale.width(),m_h1);
  }
  if (hasCallStrip () && !m_wb) drawCallStrip (painter);
  if (m_anim.active) {
    paintAnimatedLayer (painter, QRect {0, m_h1, m_scale.width (), m_h2},
                        m_hq ? QColor {4, 6, 12} : QColor {Qt::black},
                        m_anim.old2D, m_anim.old2DMap, m_2DPixmap, m_2DMap);
  } else {
  painter.drawPixmap(0,m_h1,m_2DPixmap);
  }
  if (m_wb) {
    paintWidebandLabels (painter);
  } else {
  if (m_dubMarks && !m_dubFrames.isEmpty ()) paintDubFrames (painter);
  if (!m_decodeLabels.isEmpty ()) paintDecodeLabels (painter);
  }
  int x = XfromFreq(m_rxFreq);
  if (m_bars && !m_wb) {
    painter.drawPixmap(0,30,m_DialOverlayPixmap);
    if(m_lastMouseX >= 0 && m_lastMouseX != x){
      painter.drawPixmap(m_lastMouseX, 0, m_HoverOverlayPixmap);
    }
  }
  if (DubxTheme::modern () && m_freq && !m_bTotalPower && m_lastMouseX >= 0 && underMouse ()) {
    // crosshair: a hairline through the ruler, waterfall and spectrum, and the frequency
    // under the pointer in a small tag at the top of the waterfall
    painter.save ();
    painter.setRenderHint (QPainter::Antialiasing, true);
    QPen line {QColor {255, 255, 255, 90}, 1.0, Qt::DashLine};
    painter.setPen (line);
    painter.drawLine (QPointF {m_lastMouseX + .5, 30.}, QPointF {m_lastMouseX + .5, double (height ())});
    QFont small = font ();
    small.setPixelSize (11);
    small.setWeight (QFont::DemiBold);
    painter.setFont (small);
    auto const text = m_wb
      ? QString {"%1%2 kHz  %3 MHz"}.arg (wbHzFromX (m_lastMouseX) >= m_wbCentre ? "+" : "")
                                     .arg ((wbHzFromX (m_lastMouseX) - m_wbCentre)/1.e3, 0, 'f', 2)
                                     .arg (wbHzFromX (m_lastMouseX)/1.e6, 0, 'f', 4)
      : QString {"%1 Hz"}.arg (qRound (FreqfromX (m_lastMouseX)));
    int const tw = painter.fontMetrics ().horizontalAdvance (text) + 12;
    int const th = painter.fontMetrics ().height () + 4;
    int tx = m_lastMouseX + 6;
    if (tx + tw > width () - 2) tx = m_lastMouseX - 6 - tw;
    QRectF const tag {double (tx), double (waterfallTop () + 4), double (tw), double (th)};
    painter.setPen (Qt::NoPen);
    painter.setBrush (QColor {14, 17, 22, 215});
    painter.drawRoundedRect (tag, th/2., th/2.);
    painter.setPen (QColor {61, 214, 245});
    painter.drawText (tag, Qt::AlignCenter, text);
    painter.restore ();
  }
  m_lastPaintedX = m_lastMouseX;
  m_paintEventBusy=false;
}

void CPlotter::draw(float swide[], bool bScroll, bool bRed)
{
  if (m_wb) return;                     // wide mode: rows come from setWidebandRow()
  if (m_mode != "JTTY" && !m_TRperiod) return;
  int j,j0;
  float y,y2,ymin;
  bool const drawWaterfall = bScroll or bRed or m_bReplot;
  double fac = sqrt(m_scale.binsPerPixel()*m_waterfallAvg/15.0);
  double gain = fac*pow(10.0,0.015*m_plotGain);
  double gain2d = pow(10.0,0.02*(m_plot2dGain));

  if(m_bReference != m_bReference0) {
    m_bReference0=m_bReference;
    resizeEvent(NULL);
  }

//move current data down one line (must do this before attaching a QPainter object)
  int waterfallWidth = wfWidth();
  if(waterfallWidth<1) return;
  if(bScroll and !m_bReplot) {
    wfScroll();
    m_jttyRows.prepend ({m_pendingJttyRow,
        m_pendingJttyRow.reception && m_jttyRowsSinceTimestamp >= fontMetrics ().height ()});
    if (m_jttyRows.front ().timestamp) m_jttyRowsSinceTimestamp = 0;
    ++m_jttyRowsSinceTimestamp;
    m_jttyRows.resize (m_h1);
    m_pendingJttyRow = {};
    m_rowTimes.prepend (m_pendingRowTime);
    m_rowTimes.resize (m_h1);
    m_rowStamps.prepend (QString {});
    m_rowStamps.resize (m_h1);
  }
  // A replot (drawSavedWaterfall) draws the rows of the waterfall again from what was kept of
  // them, and with a row nothing but the row.  The spectrum panel and what is written on it
  // are drawn once, by a call of their own after the rows (m_replotPanel).
  bool const replotRow = m_bReplot && !m_replotPanel;
  if(!replotRow and (m_bFirst or bRed or !m_bQ65_Sync or m_mode!=m_mode0
     or m_bResized or m_rxFreq!=m_rxFreq0)) {
    m_2DPixmap = m_OverlayPixmap.copy();          // whole: copy() counts device pixels
    m_2DPixmap.setDevicePixelRatio (m_OverlayPixmap.devicePixelRatio ());
    m_bFirst=false;
    m_bResized=false;
    m_rxFreq0=m_rxFreq;
  }
  m_mode0=m_mode;
  QPainter painter2D(&m_2DPixmap);
  if(!painter2D.isActive()) return;
  m_2DMap = currentMapping ();
  QFont Font("Arial");
  Font.setPointSize(12);
  if (DubxTheme::modern ()) {Font = font (); Font.setPixelSize (12);}
  Font.setWeight(QFont::Normal);
  painter2D.setFont(Font);

  if(m_bLinearAvg) {
    painter2D.setPen(Qt::yellow);
  } else if(m_bReference) {
    painter2D.setPen(Qt::blue);
  } else {
    painter2D.setPen(Qt::green);
  }
  static QPoint LineBuf[MAX_SCREENSIZE];
  static QPointF LineBufF[MAX_SCREENSIZE];   // the same curve with sub-pixel heights (high quality)
  static QPointF PeakBufF[MAX_SCREENSIZE];   // peak hold of the current spectrum
  static QPointF DeepBufF[MAX_SCREENSIZE];   // the current spectrum averaged over the last seconds
  bool const peakHold = m_hq && m_bCurrent && !m_bLinearAvg && !m_bReference;
  if (m_peakHold.size () != MAX_SCREENSIZE) m_peakHold = QVector<float> (MAX_SCREENSIZE, -1.e30f);
  static QPoint LineBuf2[MAX_SCREENSIZE];
  static QPoint LineBuf3[MAX_SCREENSIZE];
  static QPoint LineBuf4[MAX_SCREENSIZE];
  j=0;
  j0=int(m_scale.startHz()/m_scale.fftBinWidthHz() + 0.5);
  int izVisible=XfromFreq(5000.0);
  if(izVisible>waterfallWidth) izVisible=waterfallWidth;
  if(izVisible<0) izVisible=0;
  int jz=izVisible*m_scale.binsPerPixel();

  if(bScroll and !m_bReplot) {
    m_j=0;
    // Auto: the sliding average of the rows (DubxAutoLevel::rowShare), before the row is kept
    // for a replot, so a redrawn waterfall is the one that scrolled by
    if (m_autoLevel && swide[0] < 1.e29f && waterfallWidth > 0) {
      double const key = m_scale.startHz () + 1.e6*m_scale.binsPerPixel () + 1.e9*waterfallWidth;
      if (key != m_autoKeptKey) {m_autoKeptKey = key; m_autoKept.clear ();}
      DubxAutoLevel::smooth (swide, qMin (waterfallWidth, int (MAX_SCREENSIZE)), m_autoKept,
                             DubxAutoLevel::rowShareFor (m_waterfallAvg));
    }
    int irow=-1;
    plotsave_(swide,&waterfallWidth,&m_h1,&irow);
  }

  m_swideDisplay.resize(waterfallWidth);
  std::copy(swide, swide + waterfallWidth, m_swideDisplay.data());
  float *swidePlot = m_swideDisplay.data();
  if(swidePlot[0]<1.e29 and izVisible>0) {
    flat4_(swidePlot,&izVisible,&m_Flatten);
  }

  m_savgDisplay.clear();
  if(bScroll and !m_bReplot) {
    int savgBins = jz;
    int availableBins = NSMAX - j0;
    if(savgBins > availableBins) savgBins = availableBins;
    if(savgBins > 0) {
      m_savgDisplay.resize(savgBins);
      auto const * average = m_mode == "JTTY" ? m_jttyCumulative.data () : dec_data.savg;
      std::copy(average + j0, average + j0 + savgBins, m_savgDisplay.data());
      flat4_(m_savgDisplay.data(),&savgBins,&m_Flatten);
    }
  }

  // Automatic brightness and contrast (DubxAutoLevel.hpp): the noise of the rows, measured where
  // the row is noise and followed over some seconds, is the reference of the colours.  The
  // sliders show the straight line through the same floor with the slope the signals get, which
  // is what the operator starts from when Auto is unticked.
  static float levelBuf[MAX_SCREENSIZE];
  double rowSeconds = 0.;                    // since the row before this one; 0: not known
  if (bScroll && !m_bReplot) {
    if (m_autoClock.isValid ()) rowSeconds = m_autoClock.restart ()/1000.;
    else m_autoClock.start ();
  }
  DubxAutoLevel::Noise rowNoise;             // of this row, where Auto measures it
  if (m_autoLevel && bScroll && !m_bReplot && swidePlot[0] < 1.e29 && izVisible > 50) {
    rowNoise = DubxAutoLevel::measure (swidePlot, izVisible, m_autoWork);
    m_auto.feed (rowNoise, rowSeconds);
    if (m_auto.ready ()) {
      m_plotGain = qBound (-50, qRound (std::log10 (DubxAutoLevel::aboveStep/(10.0*m_auto.sigma ()*fac))/0.015), 50);
      gain = fac*pow (10.0, 0.015*m_plotGain);
      m_plotZero = qRound (DubxAutoLevel::floorColour - 10.0*gain*m_auto.floor ());
    }
  }
  bool const autoColours = m_autoLevel && m_auto.ready ();

  ymin=1.e30;
  // a row of markers (period boundaries) is one colour; any other pixel without data repeats
  // the one before it, as the pen did when the row was drawn point by point
  QRgb pen = qRgb (0, 0, 0);
  if(swidePlot[0]>1.e29 and swidePlot[0]< 1.5e30) pen = qRgb (0, 255, 0);
  if(swidePlot[0]>1.4e30) pen = qRgb (255, 0, 0);
  ymin = 0;
  if(drawWaterfall && izVisible > 0) {
    auto const& lut = waterfallLut ();
    QImage row {izVisible, 1, QImage::Format_RGB32};
    auto * pixels = reinterpret_cast<QRgb *> (row.scanLine (0));
    double const toLut = (lutSize - 1)/254.0;
    for(int i=0; i<izVisible; i++) {
      y=swidePlot[i];
      if( y != y ) y=0.0;   // check for nan - a nan is not equal to itself
      y = autoColours ? m_auto.colour (y) : 10.0*gain*y + m_plotZero;
      // High quality: the top third of the colour scale is compressed instead of clipped, so a
      // signal up to several times stronger than "full scale" still shows its own structure
      // (tones, fading) rather than a flat block of the brightest colour.  Weak and medium
      // levels map exactly as before.
      // (Auto has its own, by the level in dB: DubxAutoLevel::colour)
      if (m_hq && !autoColours && y > 170.0) y = 170.0 + 84.0*(1.0 - std::exp (-(y - 170.0)/84.0));
      if (y<0.0) y=0.0;
      if (y>254.0) y=254.0;
      if (swidePlot[i]<1.e29) pen = m_hq ? lut[int (y*toLut + 0.5)] : g_ColorTbl[int (y)].rgb ();
      pixels[i] = pen;
    }
    wfSetRow (m_j, row);
  }
  if(drawWaterfall and !m_bReplot) m_line++;     // rows since the period began: the time stamp's place

  if(replotRow) return;

  float y2min=1.e30;
  float y2max=-1.e30;
  // ... and of the 2-D panel: its zero moves until the median of the curve (the noise floor) lies
  // 6 dB above the bottom line of the plot, half of what is missing with every row.  In a low
  // panel that would be a pixel or two over the bottom edge, under the labels: the floor is
  // then put higher, up to a third of the height in a panel of 50 pixels or less.
  double const floor2d = qBound (6.0, 6.0 + 0.1*(150 - m_h2), 16.0);
  bool const auto2d = m_autoLevel && bScroll && !m_bReplot && m_autoFloor2d < 1.e29 && !m_bLinearAvg
    && !m_bReference && (m_bCurrent || m_bCumulative);
  if (auto2d && std::fabs (floor2d - m_autoFloor2d) > 1.0) {
    int const before = m_plot2dZero;
    m_plot2dZero += qRound (0.5*(floor2d - m_autoFloor2d)/(m_bCumulative ? gain2d : 1.0));
    if (m_hq && m_plot2dZero != before) DrawOverlay ();        // the dB labels of the grid follow
  }
  // ... and its range (DubxAutoLevel::span): room for the strongest signal, and on a quiet band
  // ten ripples of the curve but never less than 10 dB, so a bump of a dB is a tenth of the
  // panel and is seen.  A signal that would leave the panel gets its room at once; the range
  // shrinks again only when a quarter of it stays empty, and then slowly - the grid does not
  // breathe with every row.  A low panel never shows 10 dB in less than 22 pixels unless a
  // signal needs the room.
  if (auto2d) {
    double const room = 61.0 - floor2d;                 // the panel's units from the floor to its top
    double const most = room/0.3163;                    // dB at the least gain
    double const quietMost = room/qBound (1.0, 154.0/qMax (1, m_h2), 5.5);
    double const want = DubxAutoLevel::span (m_autoPeak2d, m_autoSigma2d, 10.0, quietMost, most);
    double const has = room/gain2d;
    int g = m_plot2dGain;
    if (want > has) g = int (std::floor (std::log10 (room/(1.04*want))/0.02));            // more room, now
    else if (want < 0.75*has) g = int (std::floor (std::log10 (room/(1.04*want))/0.02));  // closer, slowly
    g = qBound (-25, g, 37);
    if (g != m_plot2dGain) {
      int const steps = qBound (1, qRound (rowSeconds/0.15), 4);
      m_plot2dGain = g < m_plot2dGain ? qMax (g, m_plot2dGain - 14) : qMin (g, m_plot2dGain + steps);
      // the noise floor stays where it is while the range changes: the zero goes with the gain
      // at once, and this row is drawn with both (the curve never drops out of the panel while
      // a strong signal gets its room)
      double const after = pow (10.0, 0.02*m_plot2dGain);
      double const shift = m_Flatten == 0 ? 15.0 : 0.0;
      double const floorNow = m_autoFloor2d - shift;
      int const zeroBefore = m_plot2dZero;
      if (m_bCumulative) m_plot2dZero += qRound (floorNow/after - floorNow/gain2d);
      else m_plot2dZero = qRound (floorNow - after/gain2d*(floorNow - m_plot2dZero));
      // (the peaks of the last seconds are kept in the panel's units: they go along)
      if (!m_bCumulative)
        for (auto& peak : m_peakHold)
          if (peak > -1.e29f) peak = float ((peak - shift - zeroBefore)*after/gain2d + m_plot2dZero + shift);
      gain2d = after;
      if (m_hq) DrawOverlay ();
    }
  }
  // Auto, the current spectrum: the curve of the panel is the spectrum averaged over the last
  // seconds, and the spectrum of the moment is a faint trace behind it.  The spectrum of the
  // moment ripples by a dB or two with every row and hides a carrier of that size; in the
  // average the ripple is a few times smaller, a weak steady signal stands as a small peak that
  // does not move - what the eye does by itself along a column of the waterfall - and the
  // curve is calm to look at.  What is averaged is the shape of the spectrum over its own noise
  // floor, over four seconds of audio (rows, not the clock: a recording played at speed gets
  // the same): a band that gets louder or quieter as a whole moves the curve at once, and so
  // does whatever changes by more than the noise can (a signal that comes or goes: 6 dB) - the
  // curve is as quick as before where it matters.  The average starts anew with another mode,
  // zoom, start frequency or band (not with the hertz of a Doppler correction).
  bool const deep2d = m_autoLevel && m_hq && m_bCurrent && !m_bLinearAvg && !m_bReference
    && swidePlot[0] < 1.e29 && izVisible > 50;
  if (deep2d) {
    double const key = m_scale.startHz () + 1.e6*m_scale.binsPerPixel () + 1.e9*waterfallWidth + (m_Flatten ? .5 : 0.);
    bool const fresh = key != m_deepKey2d || m_mode != m_deepMode2d || std::fabs (m_dialFreq - m_deepDial2d) > .003
      || int (m_deep2d.size ()) != izVisible;
    if (bScroll && !m_bReplot && rowNoise.valid) {
      float const floor = float (rowNoise.floor);
      if (fresh) {
        m_deepKey2d = key;
        m_deepMode2d = m_mode;
        m_deepDial2d = m_dialFreq;
        m_deep2d.assign (izVisible, 0.f);
        for (int i = 0; i < izVisible; ++i)
          if (std::isfinite (swidePlot[i]) && swidePlot[i] < 1.e29f) m_deep2d[i] = swidePlot[i] - floor;
      } else {
        double const share = 1. - std::exp (-qBound (.05, m_rowSeconds, 2.)/4.);
        for (int i = 0; i < izVisible; ++i) {
          if (!std::isfinite (swidePlot[i]) || swidePlot[i] > 1.e29f) continue;
          float const over = swidePlot[i] - floor;
          m_deep2d[i] = std::fabs (over - m_deep2d[i]) < 6.f ? float (m_deep2d[i] + share*(over - m_deep2d[i])) : over;
        }
      }
      m_deepFloor2d = floor;
    } else if (fresh) {
      m_deep2d.clear ();                // (nothing to show before a row has been measured)
    }
  } else if (!m_deep2d.empty () && (!m_autoLevel || !m_hq || !m_bCurrent || m_bLinearAvg || m_bReference)) {
    m_deep2d.clear ();
  }
  bool const deepDrawn = deep2d && int (m_deep2d.size ()) == izVisible;
  for(int i=0; i<izVisible; i++) {
    y=swidePlot[i] - ymin;
    y2=0;
    if(m_bCurrent) y2 = gain2d*y + m_plot2dZero;            //Current

    if(bScroll) {
      float sum=0.0;
      int j=m_scale.binsPerPixel()*i;
      for(int k=0; k<m_scale.binsPerPixel() && j<m_savgDisplay.size(); k++) {
        sum+=m_savgDisplay[j++];
      }
      m_sum[i]=sum;
    }
    if(m_bCumulative) y2=gain2d*(m_sum[i]/m_scale.binsPerPixel() + m_plot2dZero);
    if(m_Flatten==0) y2 += 15;                      //### could do better! ###

    if(m_bLinearAvg) {                                   //Linear Avg (yellow)
      float sum=0.0;
      int j=j0+m_scale.binsPerPixel()*i;
      int n=0;
      for(int k=0; k<m_scale.binsPerPixel() and j<NSMAX; k++) {
        sum += m_mode == "JTTY" ? m_jttyLinearAverage[j++] : spectra_.syellow[j++];
        n++;
      }
      if(n>0) y2=2.0*gain2d*sum/n + m_plot2dZero;
    }

    if(m_bReference) {                                   //Reference (red)
      float df_ref=12000.0/6912.0;
      int j=FreqfromX(i)/df_ref + 0.5;
      y2=spectra_.ref[j] + m_plot2dZero;
//      if(gain2d>1.5) y2=spectra_.filter[j] + m_plot2dZero;

    }

    if(i==izVisible-1 and !m_bQ65_Sync and !m_bTotalPower) {
      if (m_hq && j > 1) {
        // smooth line with a faint fill underneath: small bumps of weak signals stand out
        // from the baseline instead of drowning in a jagged one-pixel trace
        auto const pen = painter2D.pen ();
        painter2D.save ();
        painter2D.setRenderHint (QPainter::Antialiasing, true);
        QPainterPath area;
        QPointF const * const body = deepDrawn ? DeepBufF : LineBufF;     // (Auto: the calm average)
        area.moveTo (body[0].x (), m_h2);
        for (int k = 0; k < j; ++k) area.lineTo (body[k]);
        area.lineTo (body[j-1].x (), m_h2);
        area.closeSubpath ();
        QLinearGradient shade (0.0, 0.0, 0.0, m_h2);
        bool const live = !m_bLinearAvg && !m_bReference;
        if (live) {
          // filled with the waterfall's own colours, so that a level reads the same in both displays
          for (int k = 0; k <= 4; ++k) {
            auto c = g_ColorTbl[qMin (254, 30 + 55*k)];
            c.setAlpha (55 + 40*k);
            shade.setColorAt (1.0 - 0.25*k, c);
          }
        } else {
          auto top = pen.color (); top.setAlpha (110);
          auto bottom = pen.color (); bottom.setAlpha (10);
          shade.setColorAt (0.0, top);
          shade.setColorAt (1.0, bottom);
        }
        painter2D.fillPath (area, shade);
        // noise level (the median of the curve) and the strongest signal over it
        static float sorted[MAX_SCREENSIZE];
        for (int k = 0; k < j; ++k) sorted[k] = body[k].y ();
        std::nth_element (sorted, sorted + j/2, sorted + j);
        float const floorY = sorted[j/2];
        int kmax = 0;
        for (int k = 1; k < j; ++k) if (body[k].y () < body[kmax].y ()) kmax = k;
        if (live) {
          painter2D.setPen (QPen {QColor {255, 255, 255, 70}, 1.0, Qt::DashLine});
          painter2D.drawLine (QPointF {0.0, floorY}, QPointF {body[j-1].x (), floorY});
        }
        if (peakHold) {
          // where a tone has been during the last seconds: short FSK tones (FT8, Q65, DUB)
          // leave a comb here although each lasts a fraction of a second
          // (beside the calm curve of Auto it is fainter: there it would be the loudest thing)
          painter2D.setPen (QPen {QColor {255, 196, 64, deepDrawn ? 105 : 170}, 1.0});
          painter2D.drawPolyline (PeakBufF, j);
        }
        auto const line = live ? QColor {150, 240, 255} : pen.color ();
        if (deepDrawn) {
          // the spectrum of the moment, faint, behind the curve
          auto faint = line; faint.setAlpha (62);
          painter2D.setPen (QPen {faint, 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin});
          painter2D.drawPolyline (LineBufF, j);
        }
        auto glow = line; glow.setAlpha (55);
        painter2D.setPen (QPen {glow, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin});
        painter2D.drawPolyline (body, j);
        painter2D.setPen (QPen {line, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin});
        painter2D.drawPolyline (body, j);
        if (live && floorY - body[kmax].y () > 8.0*gain2d*m_h2/70.0) {      // 8 dB over the noise: worth a marker
          QFont small {"Segoe UI"};
          small.setPixelSize (11);
          painter2D.setFont (small);
          auto const p = body[kmax];
          QPainterPath tip;
          tip.moveTo (p.x (), p.y () - 3.0);
          tip.lineTo (p.x () - 4.0, p.y () - 10.0);
          tip.lineTo (p.x () + 4.0, p.y () - 10.0);
          tip.closeSubpath ();
          painter2D.fillPath (tip, QColor {255, 196, 64});
          auto const text = tr ("%1 Hz  +%2 dB").arg (qRound (FreqfromX (int (p.x ()))))
            .arg (qRound ((floorY - p.y ())*70.0/m_h2/gain2d));
          int const tw = painter2D.fontMetrics ().horizontalAdvance (text);
          int const tx = qBound (2, int (p.x ()) - tw/2, qMax (2, int (body[j-1].x ()) - tw - 2));
          painter2D.setPen (QColor {255, 220, 130});
          painter2D.drawText (tx, qMax (11, int (p.y ()) - 13), text);
        }
        painter2D.restore ();
      } else {
        painter2D.drawPolyline(LineBuf,j);
      }
    }
    LineBuf[j].setX(i);
    LineBuf[j].setY(int(0.9*m_h2-y2*m_h2/70.0));
    LineBufF[j] = QPointF {i + 0.5, 0.9*m_h2 - y2*m_h2/70.0};
    if (deepDrawn) {
      float const d2 = float (gain2d*(m_deep2d[i] + m_deepFloor2d - ymin) + m_plot2dZero + (m_Flatten == 0 ? 15 : 0));
      DeepBufF[j] = QPointF {i + 0.5, 0.9*m_h2 - d2*m_h2/70.0};
    }
    if (peakHold) {
      if (bScroll) m_peakHold[i] = qMax (y2, m_peakHold[i] - 1.0f);   // falls the full height in about 70 rows
      PeakBufF[j] = QPointF {i + 0.5, 0.9*m_h2 - qMax (y2, m_peakHold[i])*m_h2/70.0};
    }
    if(y2<y2min) y2min=y2;
    if(y2>y2max) y2max=y2;
    levelBuf[i]=y2;
    j++;
  }
  m_autoFloor2d = 1.e30;
  if (izVisible > 50 && swidePlot[0] < 1.e29) {
    // the curve as drawn: its floor in the panel's units; in dB its ripple (quick to fall, slow to
    // rise: an average that starts again with every period is rough for a moment only) and its
    // highest point over the floor (up at once, down over some seconds)
    double const top = *std::max_element (levelBuf, levelBuf + izVisible);
    auto const curve = DubxAutoLevel::measure (levelBuf, izVisible, m_autoWork);
    if (curve.valid) {
      m_autoFloor2d = curve.floor;
      if (bScroll && !m_bReplot) {
        double const sigma = curve.sigma/gain2d;
        // (rough: the first rows of a new average, where the highest points are noise; after a
        // dozen such rows it is the band that has changed)
        bool const rough = sigma > 2.0*m_autoSigma2d;
        m_autoRough = rough ? m_autoRough + 1 : 0;
        if (m_autoRough > 12) {m_autoSigma2d = sigma; m_autoRough = 0;}
        else m_autoSigma2d += (sigma < m_autoSigma2d ? 0.3 : 0.01)*(sigma - m_autoSigma2d);
        double const fall = std::exp (-qBound (0.05, rowSeconds, 2.0)/8.0);
        m_autoPeak2d = qMax (rough ? 0.0 : (top - curve.floor)/gain2d, m_autoPeak2d*fall);
      }
    }
  }

  if(!drawWaterfall) {
    update();
    m_bScaleOK=true;
    return;
  }

  if(!m_bReplot) {
    if(swidePlot[0]>1.0e29) m_line=0;
    if(m_mode=="FT4" and m_line==34) m_line=0;
  }
  int const rowFontHeight = wfFontHeight ();
  if (m_mode == "JTTY" && !m_bReplot) wfPaint (0, rowFontHeight + 2, [this] (QPainter& painter1) {drawJttyLabels (painter1, true);});
  if(m_mode != "JTTY" && !m_bReplot && m_line == rowFontHeight && m_timestamp!=0) {
    QString t;
    if(m_nUTC<0) {
      auto start = qt_truncate_date_time_to (QDateTime::currentDateTimeUtc(), m_TRperiod * 1e3)
        .toString (m_TRperiod < 60. ? "hh:mm:ss" : "hh:mm");
      t = QString {"%1    %2"}.arg (start, m_rxBand);
    } else {
      auto hr = m_nUTC / 10000;
      auto start = QTime {hr, (m_nUTC - 10000 * hr) / 100, m_nUTC % 100}
         .toString ((m_TRperiod < 60.0) or (m_mode=="JTTY") ? "hh:mm:ss" : "hh:mm");
      t = QString {"%1    %2"}.arg (start).arg (m_rxBand);
    }
    wfPaint (0, rowFontHeight + 2, [&] (QPainter& painter1) {
      painter1.setPen(Qt::white);
      QRect const rect{5, 0, m_scale.width()-10, painter1.fontMetrics().height()};
      painter1.drawText(rect, (m_timestamp==2 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignTop, t);
    });
    // (kept with its row: a replot writes it again where it then stands)
    if (!m_rowStamps.isEmpty ()) m_rowStamps[0] = t;
  }

  if(m_mode=="JT4" or (isQ65Like(m_mode) and m_nSubMode>=3 and m_nSubMode!=DUB_HF_SUBMODE)) {
    DrawOverlay();
    QPen pen3(Qt::yellow);                     //Mark freqs of JT4/Q65 single-tone msgs
    painter2D.setPen(pen3);
    Font.setWeight(QFont::Bold);
    painter2D.setFont(Font);
    int x1=XfromFreq(m_rxFreq);
    y=0.25*m_h2;
    painter2D.drawText(x1-4,y,"T");
    x1=XfromFreq(m_rxFreq+250);
    painter2D.drawText(x1-4,y,"M");
    x1=XfromFreq(m_rxFreq+500);
    painter2D.drawText(x1-4,y,"R");
    x1=XfromFreq(m_rxFreq+750);
    painter2D.drawText(x1-4,y,"73");
  }

  if(bRed and m_bQ65_Sync) {      //Plot the Q65 orange (current) and red (average) sync curves
    int k=0;
    int k2=0;
    std::ifstream f;
#ifdef _WIN32
    f.open(m_redFile.toStdWString().c_str());   // a Cyrillic user name survives (toLatin1 did not)
#else
    f.open(m_redFile.toLocal8Bit().constData());
#endif
    if(f) {
      int x,y;
      float freq,xdt,smin,smax,sync_avg,sync_current;
      f >> xdt >> smin >> smax;
      if(f) {
        for(int i=0; i<99999; i++) {
          f >> freq >> sync_avg >> sync_current;
          if(!f or f.eof() or k>=MAX_SCREENSIZE or k2>=MAX_SCREENSIZE) break;
          x=XfromFreq(freq);
          // Plot the red curve only if we have averaged 2 or more Rx sequences.
          if(sync_avg > -99.0 and (smin!=0.0 or smax != 0.0)) {
            y=m_h2*(0.9 - 0.09*gain2d*gain2d*sync_avg) - m_plot2dZero - 10;
            LineBuf2[k2].setX(x);                            //Red sync curve
            LineBuf2[k2].setY(y);
            k2++;
          }
          y=m_h2*(0.9 - 0.09*gain2d*gain2d*sync_current) - m_plot2dZero;
          LineBuf3[k].setX(x);                            //Orange sync curve
          LineBuf3[k].setY(y);
          k++;
        }
      }
      f.close();
      QPen pen0(Qt::red,2);
      painter2D.setPen(pen0);
      if(smin!=0.0 or smax != 0.0) {
        painter2D.drawPolyline(LineBuf2,k2);
      }
      pen0.setColor("orange");
      painter2D.setPen(pen0);
      painter2D.drawPolyline(LineBuf3,k);
      QString t;
      t = t.asprintf("DT = %6.2f",xdt);
      painter2D.setPen(Qt::white);
      Font.setWeight(QFont::Bold);
      painter2D.setFont(Font);
      painter2D.drawText(m_scale.width()-100,m_h2/2,t);
    }
  }

  if(m_bTotalPower and m_pdB>1.0) {
    painter2D.setPen(Qt::green);
    if(m_bReplot) {
      painter2D.drawPolyline(LineBuf4,m_x);      // the trace as it is: a replot adds no point
    } else {
      if(m_x==m_scale.width()-1) {
        for (int i=0; i<m_scale.width()-1; i++) {
          LineBuf4[i].setY(LineBuf4[i+1].y());
        }
      }
      int yy=m_h2 - 0.1*m_vpixperdiv*(m_pdB-20.0);
      LineBuf4[m_x].setX(m_x);
      LineBuf4[m_x].setY(yy);
      if(LineBuf4[m_scale.width()-1].y()==0) LineBuf4[m_scale.width()-1].setY(yy);
      painter2D.drawPolyline(LineBuf4,m_x);
      if(m_x < m_scale.width()-1) m_x++;
    }
  }

  update();                                    //trigger a new paintEvent
  m_bScaleOK=true;
}

// ---------------------------------------------------------------------------------------------
// DUB tone marks.  The waterfall cannot show a signal 25 dB under the noise, but once a frame is
// decoded the program knows where each of its tones was: the frame is rebuilt from the message
// and every symbol is outlined at its own time and frequency, pilots in another colour, with a
// thin line joining them and the sender's callsign beside the first symbol.  The marks are
// painted over the waterfall, not into it, so they move with it and can be switched off.

void CPlotter::noteRow (double secondsIntoPeriod, double rowSeconds, bool boundary, bool fromDisk)
{
  if (boundary)
    {
      ++m_periodCount;
      m_previousPeriodStartMs = m_periodStartMs;
      // live: the period that has just begun, on the wall clock; a recording has no clock
      m_periodStartMs = fromDisk || m_TRperiod <= 0. ? 0
        : (QDateTime::currentMSecsSinceEpoch () / qint64 (1000. * m_TRperiod)) * qint64 (1000. * m_TRperiod);
    }
  m_rowSeconds = rowSeconds;
  m_pendingRowTime = {float (secondsIntoPeriod), m_periodCount};
}

namespace
{
  // Twelve colours that stay apart from each other and from the waterfall palettes (which run
  // from dark blue through green and yellow to red and white): light, saturated, none of them
  // pure.  A station keeps its colour from period to period.
  QColor const dub_colours[] = {
    {255, 213, 79}, {77, 208, 225}, {255, 138, 101}, {174, 213, 129}, {206, 147, 216}, {79, 195, 247},
    {244, 143, 177}, {255, 241, 118}, {128, 203, 196}, {255, 183, 77}, {159, 168, 218}, {236, 239, 241}};
  int const n_dub_colours = sizeof dub_colours / sizeof dub_colours[0];
}

int CPlotter::stationColours () {return n_dub_colours;}

QColor CPlotter::stationColour (int index) {return dub_colours[qBound (0, index, n_dub_colours - 1)];}

// the colour a callsign asks for, or the next one that no other station on the waterfall has
int CPlotter::stationColourFor (QString const& key, bool const * used)
{
  int const first = int (qHash (key) % uint (n_dub_colours));
  for (int i = 0; i < n_dub_colours; ++i)
    {
      if (!used[(first + i) % n_dub_colours]) return (first + i) % n_dub_colours;
    }
  return first;
}

namespace
{
  // a mark is labelled "CALL  -21 dB": the station is what stands before the report
  QString stationOf (QString const& label) {return label.section ("  ", 0, 0);}
}

// The colour of a station: chosen by its callsign, so the same station has the same colour in
// every period, whatever its report is, and the same colour on the wide waterfall; if another
// station on the waterfall has that one, the next free colour.
int CPlotter::dubColour (QString const& label) const
{
  auto const station = stationOf (label);
  bool used[n_dub_colours] = {};
  for (auto const& f : m_dubFrames)
    {
      if (stationOf (f.label) == station) return f.colour;
      used[f.colour] = true;
    }
  return stationColourFor (station, used);
}

// the marks are animated while they are new: repaint until the youngest has settled
void CPlotter::startFrameAnimation ()
{
  if (!m_dubTimerWired)
    {
      m_dubTimerWired = true;
      m_dubTimer.setInterval (40);
      connect (&m_dubTimer, &QTimer::timeout, this, [this] {
          auto const now = markNowMs ();
          bool busy = false;
          for (auto const& f : m_dubFrames) busy = busy || now - f.born < 6500;
          for (auto const& f : m_wbFrames) busy = busy || now - f.born < 6500;
          if (!busy) m_dubTimer.stop ();
          update ();
        });
    }
  if (!m_dubTimer.isActive ()) m_dubTimer.start ();
  update ();
}

void CPlotter::setDubMarks (bool on)
{
  m_dubMarks = on;
  if (!on) m_dubFrames.clear ();
  update ();
}

void CPlotter::markDubFrame (qint64 periodStartMs, bool fromDisk, double startSeconds, double symbolSeconds,
                             double toneZeroHz, double toneSpacingHz, QVector<int> const& tones,
                             QVector<bool> const& pilot, QString const& label,
                             double driftHzPerSecond, double driftHzPerSecond2)
{
  if (!m_dubMarks || tones.isEmpty () || symbolSeconds <= 0.) return;
  // which of the periods on the waterfall: the one drawn last, unless the decode is of the one before
  int period = m_periodCount;
  if (!fromDisk && periodStartMs && periodStartMs == m_previousPeriodStartMs && periodStartMs != m_periodStartMs)
    period = m_periodCount - 1;
  for (auto const& f : m_dubFrames)       // the same frame decoded again (another pass, averaging)
    {
      if (f.period == period && f.label == label && qAbs (f.f0 - toneZeroHz) < 3. && f.tones == tones) return;
    }
  m_dubFrames.append ({period, startSeconds, symbolSeconds, toneZeroHz, toneSpacingHz, driftHzPerSecond,
                       driftHzPerSecond2, tones, pilot, label, markNowMs (),
                       dubColour (label)});
  while (m_dubFrames.size () > 60) m_dubFrames.removeFirst ();
  startFrameAnimation ();
}

void CPlotter::setDecodeLabels (QVector<DecodeLabel> const& labels)
{
  m_decodeLabels = labels;
  if (labels.isEmpty ()) m_labelHits.clear ();
  update ();
}

// Callsign labels along the top of the waterfall, stacked in up to four rows where they would overlap;
// red: the DX call, green: CQ, black: the others. Labels are kept inside the plot (WS let them run off).
void CPlotter::paintDecodeLabels (QPainter& painter)
{
  m_labelHits.clear ();
  auto sorted = m_decodeLabels;
  std::sort (sorted.begin (), sorted.end (), [] (DecodeLabel const& a, DecodeLabel const& b) {return a.freq < b.freq;});
  painter.save ();
  painter.setClipRect (0, 30, m_scale.width (), m_h1 - 30);
  QFont font {"Arial"};
  font.setPointSize (8);
  font.setBold (true);
  painter.setFont (font);
  QFontMetrics const metrics {font};
  int const row_height = metrics.height () + 1;
  int constexpr max_rows = 4;
  int right_edge[max_rows];
  std::fill (right_edge, right_edge + max_rows, -1000);
  int const width = m_scale.width ();
  for (auto const& l : sorted)
    {
      int const x = XfromFreq (l.freq);
      if (x < 0 || x > width) continue;                   // outside the frequency range shown
      int const w = metrics.horizontalAdvance (l.call) + 4;
      int const left = qBound (0, x - w / 2, qMax (0, width - w));
      int row = 0;
      while (row < max_rows && left <= right_edge[row] + 2) ++row;
      if (row == max_rows) continue;                      // no room: dropped
      right_edge[row] = left + w;
      QRect const rect {left, 30 + row * row_height, w, row_height};
      QColor const bg = l.active ? QColor {255, 0, 0, 230} : l.cq ? QColor {100, 255, 100, 230} : QColor {0, 0, 0, 230};
      QColor const fg = l.active ? Qt::white : l.cq ? Qt::black : QColor {255, 255, 0};
      painter.fillRect (rect, bg);
      painter.setPen (l.active || l.cq ? bg : fg);
      {
        RasterStroke const aligned {painter, m_glPainting};
        painter.drawLine (x, rect.bottom () + 1, x, rect.bottom () + 4);     // down to the signal
      }
      painter.setPen (fg);
      painter.drawText (rect, Qt::AlignCenter, l.call);
      m_labelHits.append ({rect, l.line});
    }
  painter.restore ();
}

void CPlotter::paintDubFrames (QPainter& painter)
{
  if (m_rowTimes.isEmpty ()) return;
  auto const now = markNowMs ();
  auto const oldest = m_rowTimes.last ().period;
  painter.save ();
  painter.setClipRect (0, 30, m_scale.width (), m_h1 - 30);
  painter.setRenderHint (QPainter::Antialiasing, false);
  QFont font {"Arial"};
  font.setPointSize (9);
  font.setBold (true);
  painter.setFont (font);
  bool const shine = DubxTheme::animations ();
  QVector<FrameLabel> wanted;         // one per frame in view; placed after all frames are drawn
  for (auto it = m_dubFrames.begin (); it != m_dubFrames.end ();)
    {
      auto const& f = *it;
      if (f.period < oldest - 1) {it = m_dubFrames.erase (it); continue;}       // scrolled away
      int const nsym = f.tones.size ();
      QVector<int> top (nsym, -1), bottom (nsym, -1);
      for (int y = 0; y < m_rowTimes.size (); ++y)
        {
          auto const& row = m_rowTimes[y];
          if (row.period != f.period) continue;
          int const first = qMax (0, int (std::floor ((row.seconds - m_rowSeconds - f.start) / f.symbol)));
          int const last = qMin (nsym - 1, int (std::floor ((row.seconds - f.start) / f.symbol)));
          for (int i = first; i <= last; ++i)
            {
              if (top[i] < 0) top[i] = y;
              bottom[i] = y;
            }
        }
      // animation: the symbols light up one after another in about a second, the outlines pulse
      // for a few seconds, then stay at a steady brightness
      qint64 const age = now - f.born;
      int const lit = int (qMin<qint64> (nsym, 1 + age * nsym / 1000));
      double const pulse = age < 6000 ? 0.5 + 0.5 * std::sin (age / 160.0) : 0.35;
      int const alpha = int (130 + 125 * pulse);
      // the shine: once the symbols are lit a glint runs over the boxes, twice; a box flashes
      // lighter and carries a small star at its corner while the glint is on it.  Light, only
      // while the frame is new, and only with the animations on.
      double const glintHalf = qMax (2.5, 0.07 * nsym);
      double glintAt = 0.;
      bool glint = false;
      if (shine)
        {
          for (qint64 const from : {qint64 {1000}, qint64 {3400}})
            {
              double const u = double (age - from) / 900.;
              if (u < 0. || u > 1.) continue;
              glint = true;
              glintAt = -glintHalf + u * (nsym + 2. * glintHalf);
            }
        }
      QVector<QPoint> track;
      QColor const station = stationColour (f.colour);
      int yTop = -1, yBottom = -1;
      long xSum = 0;
      for (int i = 0; i < nsym; ++i)
        {
          if (top[i] < 0) continue;
          double const t = f.start + (i + 0.5) * f.symbol;
          double const hz = f.f0 + f.tones[i] * f.spacing + t * (f.drift1 + f.drift2 * t);
          int const x = XfromFreq (float (hz));
          int const y1 = 30 + top[i], y2 = 30 + bottom[i];
          track.append ({x, (y1 + y2) / 2});
          xSum += x;
          if (yTop < 0 || y1 < yTop) yTop = y1;
          if (y2 > yBottom) yBottom = y2;
          if (i >= lit) continue;
          // the station's colour; a pilot is the same colour, whiter and with a double outline
          bool const isPilot = i < f.pilot.size () && f.pilot[i];
          QColor colour = isPilot ? station.lighter (135) : station;
          colour.setAlpha (alpha);
          QColor glow = colour;
          glow.setAlpha (alpha / 4);
          int const half = 4;                                                   // the tone itself stays uncovered
          RasterStroke const aligned {painter, m_glPainting};
          painter.setPen (QPen {glow, 3});
          painter.drawRect (x - half - 1, y1 - 2, 2 * half + 2, y2 - y1 + 4);
          painter.setPen (QPen {colour, 1});
          painter.drawRect (x - half, y1 - 1, 2 * half, y2 - y1 + 2);
          if (isPilot) painter.drawRect (x - half - 2, y1 - 3, 2 * half + 4, y2 - y1 + 6);
          double const away = qAbs (i - glintAt);
          if (glint && away < glintHalf)
            {
              double const g = (1. - away / glintHalf) * (1. - away / glintHalf);
              QColor flash {int (station.red () + (255 - station.red ()) * g),
                            int (station.green () + (255 - station.green ()) * g),
                            int (station.blue () + (255 - station.blue ()) * g),
                            int (255 * (0.35 + 0.65 * g))};
              painter.setPen (QPen {flash, 1});
              painter.drawRect (x - half, y1 - 1, 2 * half, y2 - y1 + 2);
              // the star: at the upper right corner, its rays grow and fade with the glint
              int const sx = x + half, sy = y1 - 1;
              int const ray = 2 + int (3. * g + 0.5);
              painter.setPen (QPen {QColor {255, 255, 255, int (235 * g)}, 1});
              painter.drawLine (sx - ray, sy, sx + ray, sy);
              painter.drawLine (sx, sy - ray, sx, sy + ray);
              if (g > 0.5)
                {
                  painter.setPen (QPen {QColor {255, 255, 255, int (150 * g)}, 1});
                  painter.drawLine (sx - 2, sy - 2, sx + 2, sy + 2);
                  painter.drawLine (sx - 2, sy + 2, sx + 2, sy - 2);
                }
            }
        }
      if (track.size () > 1)
        {
          QColor line = station;
          line.setAlpha (55);
          painter.setPen (QPen {line, 1, Qt::DotLine});
          RasterStroke const aligned {painter, m_glPainting};
          painter.drawPolyline (track.constData (), qMin (track.size (), lit));
        }
      if (!track.isEmpty () && !f.label.isEmpty ())
        wanted.append ({int (xSum / track.size ()), yTop, yBottom, f.label, station, age, -1});
      ++it;
    }
  // a time stamp written over the rows stays readable: no callsign is put over one (a frame
  // that fills the waterfall has its callsign at the bottom edge, where the stamp of the
  // period may stand)
  QVector<QRect> stamps;
  if (m_timestamp)
    {
      QFontMetrics const stampMetrics {QFont {}};
      for (int row = 0; row < m_rowStamps.size (); ++row)
        {
          if (m_rowStamps[row].isEmpty ()) continue;
          int const w = stampMetrics.horizontalAdvance (m_rowStamps[row]);
          stamps.append (QRect {2 == m_timestamp ? m_scale.width () - 5 - w : 5, 30 + row, w, stampMetrics.height ()});
        }
    }
  paintFrameLabels (painter, wanted, stamps);
  painter.restore ();
}

// The callsigns.  Each stands under its signal, centred on the middle of the frame, in the
// station's colour.  Frames that overlap in frequency (a pile-up, a full band) cannot all have
// their callsign in the same place: left to right, each takes the first free row under its
// frame, and from the second row on a thin line of its colour ties it to the frame.  Where
// there is no room below (the frame has only just begun at the bottom edge) the rows go up
// from the top of the frame instead.  'placed': what is on the waterfall already and must
// stay readable.  'drawn': where each callsign went.  The painter's font is the one of the
// callsigns.
void CPlotter::paintFrameLabels (QPainter& painter, QVector<FrameLabel> wanted, QVector<QRect> placed,
                                 QVector<QPair<QRect, int>> * drawn)
{
  bool const shine = DubxTheme::animations ();
  std::sort (wanted.begin (), wanted.end (), [] (FrameLabel const& a, FrameLabel const& b) {return a.x < b.x;});
  auto const metrics = painter.fontMetrics ();
  int const rowH = metrics.height () + 3;
  for (auto const& l : wanted)
    {
      int const w = metrics.horizontalAdvance (l.text) + 13;
      int const left = qBound (2, l.x - w / 2, qMax (2, m_scale.width () - 2 - w));
      // (a frame that fills the waterfall from top to bottom leaves room neither under nor over
      // itself: the rows then go up from the bottom edge, over the oldest part of the frame)
      bool const below = l.bottom + 6 + rowH <= m_h1 - 2;
      bool const above = !below && l.top - 6 - rowH >= 31;
      QRect box {left, below ? l.bottom + 6 : above ? l.top - 6 - rowH : m_h1 - 2 - rowH, w, rowH - 1};
      int row = 0;
      for (; row < 24; ++row)
        {
          bool clash = false;
          for (auto const& other : placed) clash = clash || other.adjusted (-3, 0, 3, 0).intersects (box);
          if (!clash) break;
          box.translate (0, below ? rowH : -rowH);
        }
      if (box.bottom () > m_h1 - 2 || box.top () < 31) continue;   // no room left: the colour still tells which is which
      placed.append (box);
      if (drawn) drawn->append ({box, l.id});
      QColor tie = l.colour;
      tie.setAlpha (150);
      painter.setPen (QPen {tie, 1});
      int const anchor = qBound (box.left () + 3, l.x, box.right () - 3);
      if (below || above) {
        RasterStroke const aligned {painter, m_glPainting};
        painter.drawLine (l.x, below ? l.bottom + 2 : l.top - 2, anchor, below ? box.top () : box.bottom ());
      }
      painter.fillRect (box, QColor (8, 12, 22, 215));
      painter.fillRect (QRect {box.left (), box.top (), 3, box.height ()}, l.colour);
      painter.setPen (l.colour);
      painter.drawText (box.adjusted (6, 0, -2, 0), Qt::AlignVCenter | Qt::AlignLeft, l.text);
      // the shine passes over the callsign once, while its boxes get theirs
      if (shine && l.age >= 1000 && l.age <= 1800)
        {
          double const u = double (l.age - 1000) / 800.;
          int const centre = box.left () - 12 + int (u * (box.width () + 24));
          QLinearGradient band {QPointF (centre - 11, 0), QPointF (centre + 11, 0)};
          band.setColorAt (0., QColor {255, 255, 255, 0});
          band.setColorAt (.5, QColor {255, 255, 255, 105});
          band.setColorAt (1., QColor {255, 255, 255, 0});
          painter.fillRect (QRect {centre - 11, box.top (), 22, box.height ()}.intersected (box), band);
        }
    }
}

void CPlotter::drawRed(int ia, int ib, float swide[])
{
  m_ia=ia;
  m_ib=ib;
  draw(swide,false,true);
}

void CPlotter::replot()
{
  resizeEvent(NULL);
}

// The waterfall drawn again from the rows kept of it (another size, zoom, palette or level).
//
// With every row only the row is drawn.  The Q65-like modes - DUB is one - used to go through
// the whole of draw() for each of the some hundred rows: the spectrum panel was copied and its
// curve painted again and again, the last time from the oldest row in sight.  With the smooth
// high quality curve that was some milliseconds a row: seconds in which the window did not
// answer, every time the waterfall changed its width.  Now the panel is drawn once, from the
// newest row, and in every mode (the other modes left it empty until the next row came).  The
// time stamps written over the rows are written again where their rows now stand - they used
// to vanish, or, in the Q65-like modes, to land at the top of the waterfall.
void CPlotter::drawSavedWaterfall()
{
  if(m_bReplot) return;
  if(m_wb) {                            // wide mode: its rows are not kept here
    update();
    return;
  }
  int waterfallWidth = wfWidth();
  if(waterfallWidth<1) return;
  m_replotRow.resize(waterfallWidth);
  m_bReplot=true;
  for(int irow=0; irow<m_h1; irow++) {
    m_j=irow;
    plotsave_(m_replotRow.data(),&waterfallWidth,&m_h1,&irow);
    draw(m_replotRow.data(),false,false);
  }
  // the panel: from the newest row that is a spectrum (the first one may be the line between
  // two periods)
  bool panel = false;
  if (m_mode != "JTTY" && m_TRperiod) {
    for (int irow = 0; irow < qMin (3, m_h1) && !panel; ++irow) {
      plotsave_(m_replotRow.data(),&waterfallWidth,&m_h1,&irow);
      if (!(m_replotRow[0] < 1.e29f) || !(m_replotRow[0] > 0.f)) continue;      // (the line; nothing kept)
      m_j = irow;
      m_replotPanel = true;
      draw(m_replotRow.data(),false,isQ65Like(m_mode) and m_bQ65_Sync);
      m_replotPanel = false;
      panel = true;
    }
  }
  if (!panel && !m_OverlayPixmap.isNull () && (!m_bQ65_Sync || m_bResized || m_bFirst)) {
    // nothing to draw a curve from: the ground and the grid, as they are now
    m_2DPixmap = m_OverlayPixmap.copy ();
    m_2DPixmap.setDevicePixelRatio (m_OverlayPixmap.devicePixelRatio ());
    m_2DMap = currentMapping ();
  }
  m_j = 0;
  // what is written over the rows, last
  if (m_mode == "JTTY") {
    wfPaint (0, m_h1, [this] (QPainter& painter) {drawJttyLabels (painter, false);});
  } else {
    drawRowStamps ();
  }
  update();                                    //trigger a new paintEvent
  m_bReplot=false;
}

// the time stamps of the rows in sight, each at its row
void CPlotter::drawRowStamps ()
{
  if (!m_timestamp) return;
  bool any = false;
  for (auto const& stamp : m_rowStamps) any = any || !stamp.isEmpty ();
  if (!any) return;
  wfPaint (0, m_h1, [this] (QPainter& painter) {
    painter.setPen (Qt::white);
    for (int row = 0; row < m_rowStamps.size (); ++row) {
      if (m_rowStamps[row].isEmpty ()) continue;
      QRect const rect {5, row, m_scale.width () - 10, painter.fontMetrics ().height ()};
      painter.drawText (rect, (m_timestamp == 2 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignTop, m_rowStamps[row]);
    }
  });
}

void CPlotter::setJttySpectrum (
    std::array<float, JttySpectrumFrame::BinCount> const& cumulative,
    std::array<float, JttySpectrumFrame::BinCount> const& linearAverage)
{
  m_jttyCumulative = cumulative;
  m_jttyLinearAverage = linearAverage;
}

void CPlotter::drawJttyLabels (QPainter& painter, bool newestOnly)
{
  if (!m_timestamp) return;
  painter.setPen (Qt::white);
  int const count = newestOnly ? std::min (1, m_jttyRows.size ()) : m_jttyRows.size ();
  for (int row = 0; row < count; ++row) {
    auto const& saved = m_jttyRows[row];
    if (!saved.audio.reception || (!saved.timestamp && !saved.audio.gap)) continue;
    QString label = QDateTime::fromMSecsSinceEpoch (saved.audio.utcEndMs, Qt::UTC).toString ("hh:mm:ss");
    if (saved.audio.gap) label += "  " + tr ("Input interrupted");
    QRect const rect {5, row, m_scale.width () - 10, painter.fontMetrics ().height ()};
    painter.drawText (rect, (m_timestamp == 2 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignTop, label);
  }
}

int CPlotter::waterfallTop () const
{
  return 30;
}

int CPlotter::callStripTop () const
{
  return std::max (30, m_h1 - callStripHeight);     // m_h1: where the spectrum starts
}

void CPlotter::setCallLabels (QVector<WaterfallCalls::Label> const& labels)
{
  if (labels.size () == m_callLabels.size ()) {
    bool same = true;
    for (int i = 0; i < labels.size () && same; ++i) {
      same = labels[i].call == m_callLabels[i].call && labels[i].freq == m_callLabels[i].freq
        && labels[i].kind == m_callLabels[i].kind;
    }
    if (same) return;
  }
  m_callLabels = labels;
  if (hasCallStrip ()) update ();
}

// The one font of the call labels: layout (and so the click boxes) and drawing
// both use it, so the boxes always match the drawn text.
QFont CPlotter::callLabelFont ()
{
  QFont font ("Arial");
  font.setPointSize (10);       // two rows in a 32 px strip
  font.setBold (true);
  return font;
}

QVector<CPlotter::PlacedCall> CPlotter::layoutCallLabels () const
{
  if (!hasCallStrip ()) return {};              // labels are a JTTY thing
  QFontMetrics const fm {callLabelFont ()};
  int const width = m_scale.width ();
  int const rowHeight = callStripHeight / 2;
  auto const placed = WaterfallCalls::place (
      m_callLabels,
      [this] (double f) {return double (m_scale.xFromFreqHz (float (f)));},
      [&fm] (QString const& call) {return double (fm.horizontalAdvance (call));},
      width);
  QVector<PlacedCall> out;
  for (auto const& p : placed) {
    auto const& label = m_callLabels[p.index];
    int const w = fm.horizontalAdvance (label.call);
    int const x = int (p.xCentre) - w / 2;
    out.append ({label, QRect (x, callStripTop () + p.row * rowHeight, w, rowHeight)});
  }
  return out;
}

QStringList CPlotter::shownCallLabels () const
{
  QStringList calls;
  for (auto const& p : layoutCallLabels ()) calls << p.label.call;
  return calls;
}

QRect CPlotter::callLabelBox (QRect const& textRect)
{
  return textRect.adjusted (-3, 0, 3, 0);       // the text plus a little room, under the 4 px gap
}

bool CPlotter::isOnCallLabel (QPoint const& pos) const
{
  if (!hasCallStrip ()) return false;
  for (auto const& p : layoutCallLabels ()) {
    if (callLabelBox (p.rect).contains (pos)) return true;
  }
  return false;
}

QRect CPlotter::callLabelRect (QString const& call) const
{
  for (auto const& p : layoutCallLabels ()) {
    if (p.label.call == call) return p.rect;
  }
  return {};
}

void CPlotter::drawCallStrip (QPainter& painter)
{
  painter.save ();
  painter.setFont (callLabelFont ());
  for (auto const& p : layoutCallLabels ()) {
    QColor colour {0xe0, 0xe0, 0xe0};
    switch (p.label.kind) {
    case WaterfallCalls::Kind::Me: colour = QColor (0xff, 0x70, 0x70); break;
    case WaterfallCalls::Kind::Own: colour = QColor (0xff, 0xe0, 0x60); break;
    case WaterfallCalls::Kind::Cq: colour = QColor (0x5e, 0xe0, 0x5e); break;
    case WaterfallCalls::Kind::Other: break;
    }
    // Only the label has a dark background; the waterfall shows between labels.
    painter.fillRect (callLabelBox (p.rect), QColor (0x18, 0x18, 0x18, 0xe0));
    painter.setPen (colour);
    painter.drawText (p.rect, Qt::AlignCenter, p.label.call);
  }
  painter.restore ();
}

void CPlotter::DrawOverlay()                   //DrawOverlay()
{
  if(m_OverlayPixmap.isNull()) return;
  if(!wfReady()) return;
  if (m_wb) {drawWidebandOverlay (); return;}
  auto const grid = m_scale.gridLayout();
  int x,y,x1,x2,x3,x4,x5,x6;

  QPen penOrange(QColor(255,165,0),3);
  QPen penGreen(QColor(15,153,105), 3);        //Mark Tol range or BW with dark green line
  if(m_useDarkStyle) penGreen.setBrush(Qt::green);   // lighter green for dark style
  QPen penRed(txMarkColour (), 3);             //Mark Tx freq with red
  QPainter painter(&m_OverlayPixmap);
  painter.setBackground (palette ().brush (backgroundRole ()));
  int const overlayRight = drawablePixel(m_OverlayPixmap.width(), m_OverlayPixmap.width());
  int const overlayBottom = drawablePixel(m_OverlayPixmap.height(), m_OverlayPixmap.height());
  QLinearGradient gradient(0, 0, 0 ,m_h2);     //fill background with gradient
  gradient.setColorAt(1, Qt::black);
  gradient.setColorAt(0, Qt::darkBlue);
  // High quality: a calm dark panel, hairline grid, levels written on it (see also draw())
  QPen const gridPen = m_hq ? QPen {QColor {255, 255, 255, 34}, 1, Qt::SolidLine} : QPen {Qt::white, 1, Qt::DotLine};
  if (m_hq) {
    gradient.setColorAt(0, QColor {18, 28, 48});
    gradient.setColorAt(1, QColor {4, 6, 12});
  }
  painter.setBrush(gradient);
  painter.drawRect(0, 0, overlayRight, overlayBottom);
  painter.setBrush(Qt::SolidPattern);

  if(!m_bTotalPower) {
    for( int i=1; i<grid.overlayDivisionCount; i++) { //draw vertical grids
      x = int(i*grid.pixelsPerDivision) - grid.verticalGridOffsetPixels;
      if(x >= 0 and x<=m_scale.width()) {
        painter.setPen(gridPen);
        x = drawablePixel(x, m_OverlayPixmap.width());
        painter.drawLine(x, 0, x , overlayBottom);
      }
    }
  }

  painter.setPen(gridPen);
  if(m_bTotalPower) painter.setPen(QPen(Qt::white, 1,Qt::DashLine));
  bool const levelGrid = m_hq && !m_bTotalPower;
  for( int i=1; i<VERT_DIVS && !levelGrid; i++) {   //draw horizontal grids
    y = int(i*m_vpixperdiv);
    if(m_bTotalPower) {
        painter.drawLine(15, y, overlayRight, y);
    } else {
        painter.drawLine(0, y, overlayRight, y);
    }
  }
  if (levelGrid) {
    // High quality: a line every 10 dB, placed by the curve's own formula in draw() and labelled -
    // dB over the reference level at the present 2-D gain and zero (relative: the audio level is
    // not calibrated).  Every 20 dB when the panel is low.
    QFont small {"Segoe UI"};
    small.setPixelSize (10);
    painter.save ();
    painter.setFont (small);
    double const gain2d = pow (10.0, 0.02*m_plot2dGain);
    // (a close range - Auto on a quiet band - gets lines every 5, 2 or 1 dB)
    int step = 20;
    for (int s : {1, 2, 5, 10}) if (s*gain2d*m_h2/70.0 >= 16.0) {step = s; break;}
    for (int dB = -40; dB <= 120; dB += step) {
      y = int ((0.9 - (dB*gain2d + m_plot2dZero)/70.0)*m_h2);
      if (y < 12 || y > m_h2 - 3) continue;
      painter.setPen (gridPen);
      painter.drawLine (0, y, overlayRight, y);
      // (under Auto the curve's floor is kept at one height: no label where the curve runs -
      // the text stands on its line, 12 px high, and the noise ripples some pixels around
      // the floor)
      double const floorY = (0.9 - qBound (6.0, 6.0 + 0.1*(150 - m_h2), 16.0)/70.0)*m_h2;
      if (m_h2 > 50 && !(m_autoLevel && y > floorY - 10.0 && y < floorY + 22.0)) {
        painter.setPen (QColor {205, 220, 240, 150});
        painter.drawText (4, y - 2, tr ("%1 dB").arg (dB));
      }
    }
    painter.restore ();
  }

  if(m_bTotalPower) {
    painter.setPen(QPen(Qt::white));
    for( int i=1; i<VERT_DIVS; i++) {               //draw horizontal grids
      y = int(i*m_vpixperdiv);
      painter.drawText(0,y+5,QString::number(10*(VERT_DIVS-i) + 20));
    }
  }

  if(m_bTotalPower and m_h2>100) {
    painter.setPen(QPen(Qt::white, 1,Qt::DotLine));
    for( int i=1; i<5*VERT_DIVS; i++) {             //draw horizontal 2 dB grids
      if(i%5 > 0) {
        y = int(0.2*i*m_vpixperdiv);
        painter.drawLine(0, y, overlayRight, y);
      }
    }
  }

  QRect rect0;
  QPainter painter0(&m_ScalePixmap);
  painter0.setBackground (palette ().brush (backgroundRole ()));
  int const scaleRight = drawablePixel(m_scale.width(), m_ScalePixmap.width());
  int const scaleBottom = drawablePixel(m_ScalePixmap.height(), m_ScalePixmap.height());

  //create Font to use for scales
  QFont Font("Arial");
  Font.setPointSize(12);
  Font.setWeight(QFont::Normal);
  bool const modernLook = DubxTheme::modern ();
  if (modernLook) {
      // the DUBX looks: a dark ruler in the colours of the spectrum under it
      Font = font ();
      Font.setPixelSize (12);
      Font.setWeight (QFont::Medium);
  }
  painter0.setFont(Font);
  if (modernLook) {
      painter0.setPen(QColor {139, 152, 169});
  } else if (m_useDarkStyle) {
      painter0.setPen(Qt::white);
  } else {
      painter0.setPen(Qt::black);
  }

  if (modernLook) {
      m_ScalePixmap.fill(QColor {10, 13, 17});
  } else if (m_useDarkStyle) {
      m_ScalePixmap.fill(Qt::black);
  } else {
      m_ScalePixmap.fill(Qt::white);
  }
  painter0.drawRect(0, 0, scaleRight, scaleBottom);
//draw tick marks on upper scale
  for( int i=0; i<grid.scaleDivisionCount; i++) {    //major ticks
    x = (int)((grid.firstMajorDivisionOffset+i)*grid.pixelsPerDivision);
    painter0.drawLine(drawablePixel(x, m_ScalePixmap.width()), 18,
                      drawablePixel(x, m_ScalePixmap.width()), scaleBottom);
  }
  for( int i=1; i<grid.minorDivisionCount*grid.scaleDivisionCount; i++) { //minor ticks
    x = i*grid.pixelsPerDivision/grid.minorDivisionCount;
    painter0.drawLine(drawablePixel(x, m_ScalePixmap.width()), 24,
                      drawablePixel(x, m_ScalePixmap.width()), scaleBottom);
  }

  //draw frequency values
  // (the DUBX looks: where the divisions are closer than a number is wide - a narrow waterfall
  // at a large display scale - only every second, third ... number is written, always the
  // round ones, so the numbers never run into each other)
  int labelEvery = 1;
  double labelStep = 0.;
  if (modernLook && grid.scaleDivisionCount >= 1 && grid.pixelsPerDivision > 0) {
    int widest = 0;
    for (int i = 0; i <= grid.scaleDivisionCount; ++i)
      widest = qMax (widest, painter0.fontMetrics ().horizontalAdvance (grid.labels[i]));
    labelEvery = qMax (1, int (std::ceil ((widest + 10.0)/grid.pixelsPerDivision)));
    labelStep = grid.majorSpacingHz;
    if (!(labelStep > 0.)) labelEvery = 1;
  }
  for( int i=0; i<=grid.scaleDivisionCount; i++) {
    x = (int)((grid.firstMajorDivisionOffset+i)*grid.pixelsPerDivision
              - grid.pixelsPerDivision/2);
    // (the DUBX looks: a number is written wherever it is whole, also near the left edge)
    if(modernLook ? x + grid.pixelsPerDivision/2 - painter0.fontMetrics ().horizontalAdvance (grid.labels[i])/2 >= 2
       : int(x+grid.pixelsPerDivision/2) > 70) {
      if (labelEvery > 1
          && qRound64 (QString {grid.labels[i]}.toDouble ()/labelStep) % labelEvery != 0) continue;
      // (the DUBX looks: no number cut in half by the right edge of the ruler)
      if (modernLook && x + grid.pixelsPerDivision / 2
          + painter0.fontMetrics ().horizontalAdvance (grid.labels[i]) / 2 + 2 > m_scale.width ()) continue;
      rect0.setRect(x,0, (int)grid.pixelsPerDivision, modernLook ? 15 : 20);
      painter0.drawText(rect0, Qt::AlignHCenter|Qt::AlignVCenter,grid.labels[i]);
    }
  }

  float bw=9.0*12000.0/m_nsps;               //JT9
  if(m_mode=="FT4") bw=3*12000.0/576.0;      //FT4  ### (3x, or 4x???) ###
  if(m_mode=="FT2") bw=3*12000.0/288.0;      //FT2
  if(m_mode=="FT8") bw=7*12000.0/1920.0;     //FT8
  if(m_mode=="JTTY") bw=3*12000.0/384.0;     //JTTY
  if(m_mode.startsWith("FST4")) {
    int h=int(pow(2.0,m_nSubMode));
    int nsps=800;
    if(m_TRperiod==30) nsps=1680;
    if(m_TRperiod==60) nsps=4000;
    if(m_TRperiod==120) nsps=8400;
    if(m_TRperiod==300) nsps=21504;
    if(m_TRperiod==900) nsps=66560;
    if(m_TRperiod==1800) nsps=134400;
    float baud=12000.0/nsps;
    bw=3.0*h*baud;
  }
  if(m_mode=="JT4") {                        //JT4
    bw=3*11025.0/2520.0;                     //Max tone spacing (3/4 of actual BW)
    if(m_nSubMode==1) bw=2*bw;
    if(m_nSubMode==2) bw=4*bw;
    if(m_nSubMode==3) bw=9*bw;
    if(m_nSubMode==4) bw=18*bw;
    if(m_nSubMode==5) bw=36*bw;
    if(m_nSubMode==6) bw=72*bw;

    painter0.setPen(penGreen);
    x1=XfromFreq(m_rxFreq-m_tol);
    x2=XfromFreq(m_rxFreq+m_tol);
    painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), scaleBottom,
                      drawablePixel(x2, m_ScalePixmap.width()), scaleBottom);
    for(int i=0; i<4; i++) {
      x1=XfromFreq(m_rxFreq+bw*i/3.0);
      int j=24;
      if(i==0) j=18;
      painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), j,
                        drawablePixel(x1, m_ScalePixmap.width()), scaleBottom);
    }
    painter0.setPen(penRed);
    for(int i=0; i<4; i++) {
      x1=XfromFreq(m_txFreq+bw*i/3.0);
      painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), 12,
                        drawablePixel(x1, m_ScalePixmap.width()), 18);
    }
  }

  if(m_mode=="JT9" and m_nSubMode>0) {     //JT9
    bw=8.0*12000.0/m_nsps;
    if(m_nSubMode==1) bw=2*bw;   //B
    if(m_nSubMode==2) bw=4*bw;   //C
    if(m_nSubMode==3) bw=8*bw;   //D
    if(m_nSubMode==4) bw=16*bw;  //E
    if(m_nSubMode==5) bw=32*bw;  //F
    if(m_nSubMode==6) bw=64*bw;  //G
    if(m_nSubMode==7) bw=128*bw; //H
  }

  if(isQ65Like(m_mode)) {                      //Q65
    int h=int(pow(2.0,m_nSubMode));
    int nsps=1800;
    if(m_TRperiod==30) nsps=3600;
    if(m_TRperiod==60) nsps=7200;
    if(m_TRperiod==120) nsps=16000;
    if(m_TRperiod==300) nsps=41472;
    float baud=12000.0/nsps;
    bw=65.0*h*baud;
    if(m_mode=="DUB") {                    //DUB: frame depends on period and submode
      auto const profile=dubProfile (m_TRperiod, m_nSubMode);
      bw=profile.ntones*profile.toneSpacing;
    }
  }
  if(m_mode=="JT65") {                     //JT65
    bw=65.0*11025.0/4096.0;
    if(m_nSubMode==1) bw=2*bw;   //B
    if(m_nSubMode==2) bw=4*bw;   //C
  }

  painter0.setPen(penGreen);
  if(m_mode=="WSPR") {
    x1=XfromFreq(1400);
    x2=XfromFreq(1600);
    painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), 26,
                      drawablePixel(x2, m_ScalePixmap.width()), 26);
  }

  if(m_mode=="FST4W") {
    x1=XfromFreq(m_rxFreq-m_tol);
    x2=XfromFreq(m_rxFreq+m_tol);
    painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), 26,
                      drawablePixel(x2, m_ScalePixmap.width()), 26);
  }

  if(m_mode=="FreqCal") {                   //FreqCal
    x1=XfromFreq(m_rxFreq-m_tol);
    x2=XfromFreq(m_rxFreq+m_tol);
    painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), scaleBottom,
                      drawablePixel(x2, m_ScalePixmap.width()), scaleBottom);
    x1=XfromFreq(m_rxFreq);
    painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), 24,
                      drawablePixel(x1, m_ScalePixmap.width()), scaleBottom);
  }

  int yh=5;
  int yTxTop=12;
  int yRxBottom=yTxTop + 2*yh + 4;
  if (modernLook) {
      // the DUBX looks: the goal posts sit under the numbers of the ruler, not across them
      yTxTop = 16;
      yRxBottom = 28;
  }
  if(m_mode=="JT9" or m_mode=="JT65" or isQ65Like(m_mode) or m_mode=="FT8"
     or (m_mode=="FT4" || m_mode=="FT2") or m_mode.startsWith("FST4") or m_mode=="JTTY") {

    if(m_mode=="FST4" and !m_bSingleDecode) {
      x1=XfromFreq(m_nfa);
      x2=XfromFreq(m_nfb);
      painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), 25,
                        drawablePixel(x1 + 5, m_ScalePixmap.width()), scaleBottom);
      painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), 25,
                        drawablePixel(x1 + 5, m_ScalePixmap.width()), 20);
      painter0.drawLine(drawablePixel(x2, m_ScalePixmap.width()), 25,
                        drawablePixel(x2 - 5, m_ScalePixmap.width()), scaleBottom);
      painter0.drawLine(drawablePixel(x2, m_ScalePixmap.width()), 25,
                        drawablePixel(x2 - 5, m_ScalePixmap.width()), 20);
    }

    if(m_mode=="DUB") {
      // DUB is decoded over the whole passband and has no F Tol: no receive marker (dub15: any letter)
    } else if(isQ65Like(m_mode) or m_mode=="JTTY" or (m_mode=="JT65" and m_bVHF) or
            (m_mode=="FT8" and m_bSuperHound)) {
      painter0.setPen(penGreen);
      x1=XfromFreq(m_rxFreq-m_tol);
      x2=XfromFreq(m_rxFreq+m_tol);
      painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), 26,
                        drawablePixel(x2, m_ScalePixmap.width()), 26);
      x1=XfromFreq(m_rxFreq);
      painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), 20,
                        drawablePixel(x1, m_ScalePixmap.width()), 26);

      if(m_mode=="JT65") {
        painter0.setPen(penOrange);
        x3=XfromFreq(m_rxFreq+20.0*bw/65.0);    //RO
        painter0.drawLine(drawablePixel(x3, m_ScalePixmap.width()), 20,
                          drawablePixel(x3, m_ScalePixmap.width()), 26);
        x4=XfromFreq(m_rxFreq+30.0*bw/65.0);    //RRR
        painter0.drawLine(drawablePixel(x4, m_ScalePixmap.width()), 20,
                          drawablePixel(x4, m_ScalePixmap.width()), 26);
        x5=XfromFreq(m_rxFreq+40.0*bw/65.0);    //73
        painter0.drawLine(drawablePixel(x5, m_ScalePixmap.width()), 20,
                          drawablePixel(x5, m_ScalePixmap.width()), 26);
      }
      painter0.setPen(penGreen);
      x6=XfromFreq(m_rxFreq+bw);             //Highest tone
      if(m_mode=="FT8" and m_bSuperHound) x6=XfromFreq(m_rxFreq+1500.0);
      painter0.drawLine(drawablePixel(x6, m_ScalePixmap.width()), 20,
                        drawablePixel(x6, m_ScalePixmap.width()), 26);

    } else {
      // Draw the green goal post
      painter0.setPen(penGreen);
      x1=XfromFreq(m_rxFreq);
      x2=XfromFreq(m_rxFreq+bw);
      painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), yRxBottom-yh,
                        drawablePixel(x1, m_ScalePixmap.width()), yRxBottom);
      painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), yRxBottom,
                        drawablePixel(x2, m_ScalePixmap.width()), yRxBottom);
      painter0.drawLine(drawablePixel(x2, m_ScalePixmap.width()), yRxBottom-yh,
                        drawablePixel(x2, m_ScalePixmap.width()), yRxBottom);
      if(m_mode.startsWith("FST4")) {
        x1=XfromFreq(m_rxFreq-m_tol);
        x2=XfromFreq(m_rxFreq+m_tol);
        painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), 26,
                          drawablePixel(x2, m_ScalePixmap.width()), 26);
      }
    }
  }

  QPainter overPainter(&m_DialOverlayPixmap);
  if (m_bars) {
    if (!overPainter.isActive()) overPainter.begin(this);
    overPainter.setCompositionMode(QPainter::CompositionMode_Source);
    overPainter.fillRect(0, 0, m_Size.width(), m_h, Qt::transparent);
  }

  if(m_mode.startsWith("FT") or m_mode.startsWith("JT") or isQ65Like(m_mode) or m_mode.startsWith("FST4")) {
    x1=XfromFreq(m_rxFreq);
    if(m_mode=="FT8" and m_bSuperHound) {
      x2=XfromFreq(m_rxFreq+1500);
    } else {
      x2=XfromFreq(m_rxFreq+bw);
    }
    if (m_bars and m_mode!="DUB") {                        // DUB: whole passband, no Rx bars
      overPainter.setPen(rxMarkColour ());              // Rx bars
      int const overlayBottom = drawablePixel(m_h, m_h);
      overPainter.drawLine(drawablePixel(x1, m_DialOverlayPixmap.width()), 0,
                           drawablePixel(x1, m_DialOverlayPixmap.width()), overlayBottom);
      overPainter.drawLine(drawablePixel(x2, m_DialOverlayPixmap.width()), 0,
                           drawablePixel(x2, m_DialOverlayPixmap.width()), overlayBottom);
    }
  }

  // red bars
  if(m_mode.startsWith("FT") or m_mode.startsWith("JT") or isQ65Like(m_mode) or m_mode.startsWith("FST4")
     or m_mode.mid(0,4)=="WSPR") {
    x1=XfromFreq(m_txFreq);
    x2=XfromFreq(m_txFreq+bw);
    if(m_mode=="FT8" and m_bSuperFox) x2=XfromFreq(m_txFreq+1500.0);
    if(m_mode=="WSPR") {
      bw=4*12000.0/8192.0;                  //WSPR
      x1=XfromFreq(m_txFreq-0.5*bw); x2=XfromFreq(m_txFreq+0.5*bw);
    }
    if (m_bars) {
      overPainter.setPen(txMarkColour ());              // Tx bars
      int const overlayBottom = drawablePixel(m_h, m_h);
      overPainter.drawLine(drawablePixel(x1, m_DialOverlayPixmap.width()), 0,
                           drawablePixel(x1, m_DialOverlayPixmap.width()), overlayBottom);
      overPainter.drawLine(drawablePixel(x2, m_DialOverlayPixmap.width()), 0,
                           drawablePixel(x2, m_DialOverlayPixmap.width()), overlayBottom);
    }
  }

  // red goal post
  if(m_mode=="JT9" or m_mode=="JT65" or m_mode.mid(0,4)=="WSPR" or isQ65Like(m_mode)
     or m_mode=="FT8" or (m_mode=="FT4" || m_mode=="FT2") or m_mode.startsWith("FST4") or m_mode=="JTTY") {
    painter0.setPen(penRed);
    x1=XfromFreq(m_txFreq);
    if(m_mode=="FT8" and m_bSuperFox) {
      x2=XfromFreq(m_txFreq+1500.0);
    } else {
      x2=XfromFreq(m_txFreq+bw);
    }
    if(m_mode=="WSPR") {
      bw=4*12000.0/8192.0;                  //WSPR
      x1=XfromFreq(m_txFreq-0.5*bw);
      x2=XfromFreq(m_txFreq+0.5*bw);
    }
    // Draw the red goal post
    x1 = drawablePixel(x1, m_ScalePixmap.width());
    x2 = drawablePixel(x2, m_ScalePixmap.width());
    painter0.drawLine(x1,yTxTop,x1,yTxTop+yh);
    painter0.drawLine(x1,yTxTop,x2,yTxTop);
    painter0.drawLine(x2,yTxTop,x2,yTxTop+yh);
  }

  QPainter hoverPainter(&m_HoverOverlayPixmap);
  if (m_bars) {
    if (!hoverPainter.isActive()) hoverPainter.begin(this);
//    if(m_mode=="FT8" and m_bSuperHound) bw=1500;  // not useful for the white bars
    int fwidth=XfromFreq(m_rxFreq+bw)-XfromFreq(m_rxFreq);;
    hoverPainter.setCompositionMode(QPainter::CompositionMode_Source);
    hoverPainter.fillRect(0, 0, m_Size.width(), m_h, Qt::transparent);
    hoverPainter.setPen(QPen(Qt::white));              // white bars
    int const hoverBottom = drawablePixel(m_h, m_HoverOverlayPixmap.height());
    hoverPainter.drawLine(0, 30, 0, hoverBottom);              // first slot, left line hover
    hoverPainter.drawLine(drawablePixel(fwidth, m_HoverOverlayPixmap.width()), 30,
                          drawablePixel(fwidth, m_HoverOverlayPixmap.width()), hoverBottom);
  }

  if(m_dialFreq>10.13 and m_dialFreq< 10.15 and m_mode.mid(0,4)!="WSPR" and m_mode!="FST4W") {
    float f1=1.0e6*(10.1401 - m_dialFreq);
    float f2=f1+200.0;
    x1=XfromFreq(f1);
    x2=XfromFreq(f2);
    if(x1<=m_scale.width() and x2>=0) {
      painter0.setPen(penOrange);               //Mark WSPR sub-band orange
      painter0.drawLine(drawablePixel(x1, m_ScalePixmap.width()), 9,
                        drawablePixel(x2, m_ScalePixmap.width()), 9);
    }
  }
}

int CPlotter::XfromFreq(float f)                               //XfromFreq()
{
  return m_scale.xFromFreqHz(f);
}

float CPlotter::FreqfromX(int x)                               //FreqfromX()
{
  return m_scale.freqHzFromX(x);
}

void CPlotter::SetRunningState(bool running)              //SetRunningState()
{
  m_Running = running;
}

void CPlotter::setPlotZero(int plotZero)                  //setPlotZero()
{
  m_plotZero=plotZero;
}

int CPlotter::plotZero()                                  //PlotZero()
{
  return m_plotZero;
}

void CPlotter::setPlotGain(int plotGain)                  //setPlotGain()
{
  m_plotGain=plotGain;
}

int CPlotter::plotGain()                                 //plotGain()
{
  return m_plotGain;
}

int CPlotter::plot2dGain()                                //plot2dGain
{
  return m_plot2dGain;
}

void CPlotter::setPlot2dGain(int n)                       //setPlot2dGain
{
  m_plot2dGain=n;
  if (m_hq) DrawOverlay ();                               // the dB labels of the grid follow
  update();
}

int CPlotter::plot2dZero()                                //plot2dZero
{
  return m_plot2dZero;
}

void CPlotter::setPlot2dZero(int plot2dZero)              //setPlot2dZero
{
  m_plot2dZero=plot2dZero;
  if (m_hq) DrawOverlay ();                               // the dB labels of the grid follow
}

void CPlotter::setStartFreq(int f)                    //SetStartFreq()
{
  if (f != m_scale.startHz ()) rulerAnimBegin ();
  m_scale.setStartHz(f);
  resizeEvent(NULL);
  DrawOverlay();
  rulerAnimCommit ();
  update();
}

int CPlotter::startFreq()                              //startFreq()
{
  return m_scale.startHz();
}

int CPlotter::plotWidth(){return m_scale.width();}                //plotWidth
void CPlotter::UpdateOverlay() {DrawOverlay();}                  //UpdateOverlay
void CPlotter::setDataFromDisk(bool b) {m_dataFromDisk=b;}       //setDataFromDisk

void CPlotter::setBinsPerPixel(int n)                         //setBinsPerPixel
{
  if (qMax (1, n) != m_scale.binsPerPixel ()) rulerAnimBegin ();
  m_scale.setBinsPerPixel(n);
  DrawOverlay();                         //Redraw scales and ticks
  rulerAnimCommit ();
  update();                              //trigger a new paintEvent}
}

int CPlotter::binsPerPixel()                                   //binsPerPixel
{
  return m_scale.binsPerPixel();
}

void CPlotter::setWaterfallAvg(int n)                         //setNavg
{
  m_waterfallAvg = n;
}

void CPlotter::setRxFreq (int x)                               //setRxFreq
{
  m_rxFreq = x;         // x is freq in Hz
  DrawOverlay();
  update();
}

int CPlotter::rxFreq() {return m_rxFreq;}                      //rxFreq

void CPlotter::leaveEvent(QEvent *event)
{
    m_lastMouseX = -1;
    m_lastPaintedX = -1;
    event->ignore();
}

void CPlotter::mouseMoveEvent (QMouseEvent * event)
{
  int x=event->x();
  if(x < 0) x = 0;
  if(x>m_Size.width()) x = m_Size.width();
  if(m_freq) m_pos = event->globalPos();
  m_lastMouseX = x;
  update();

  event->ignore();
  if(m_freq && !(DubxTheme::modern () && !m_bTotalPower)) {   // the DUBX looks show a tag instead
    if (m_wb) {
        QToolTip::showText(event->globalPos(),
                           tr ("%1 kHz").arg ((wbHzFromX (x) - m_wbCentre)/1.e3, 0, 'f', 2),this);
    } else if (!m_bTotalPower){
        QToolTip::showText(event->globalPos(),QString::number(int(FreqfromX(x))),this);
    } else {
        int y=event->y();
        float pdB=10.0*(m_h-y)/m_vpixperdiv + 20.0;
        if(y<(m_h-m_h2)) {
            QToolTip::showText(event->globalPos(),QString::number(int(FreqfromX(x))),this);
        } else {
            QToolTip::showText(event->globalPos(),tr ("%1 dB").arg (pdB, 0, 'f', 1),this);
        }
    }
  }
  QWidget::mouseMoveEvent(event);
}

void CPlotter::mouseReleaseEvent (QMouseEvent * event)
{
  if (m_wb) {
    if (!widebandMouseRelease (event)) event->ignore ();
    return;
  }
  // a plain left click on a callsign label picks that station (the topmost label, drawn last)
  if (event->button () == Qt::LeftButton && !(event->modifiers () & (Qt::ShiftModifier | Qt::ControlModifier)))
    {
      for (auto it = m_labelHits.crbegin (); it != m_labelHits.crend (); ++it)
        {
          if (it->first.contains (event->pos ()))
            {
              emit decodeLabelClicked (it->second);
              return;
            }
        }
    }
  bool rightbutton = (event->button() & Qt::RightButton);
  bool leftbutton = (event->button() & Qt::LeftButton);
  bool shift = (event->modifiers() & Qt::ShiftModifier);
  if (rightbutton) {
     leftbutton = true;
     shift = true;
  }
  if (leftbutton) {
    int x=event->x();
    if(x<0) x=0;
    if(x>m_Size.width()) x=m_Size.width();
    bool ctrl = (event->modifiers() & Qt::ControlModifier);
    if(!shift and m_mode=="FST4W") return;
    int newFreq = int(FreqfromX(x)+0.5);
    // A click on a call label = that signal. Keep this block above the read
    // of m_txFreq below: jttyCallClicked's slot in MainWindow sets the Tx
    // frequency (Tx on call) before oldTxFreq is read, and that is the only
    // reason setFreq1 (newFreq, oldTxFreq) does not put the old Tx frequency back.
    if (hasCallStrip ()) {
      for (auto const& p : layoutCallLabels ()) {
        if (callLabelBox (p.rect).contains (event->pos ())) {
          newFreq = int (p.label.freq + 0.5f);
          if (!shift) emit jttyCallClicked (p.label.call, newFreq);
          break;
        }
      }
    }
    int oldTxFreq = m_txFreq;
    int oldRxFreq = m_rxFreq;
    if (ctrl and m_mode!="FST4W") {
      emit setFreq1 (newFreq, newFreq);
    } else if (shift) {
      emit setFreq1 (oldRxFreq, newFreq);
    } else {
      emit setFreq1(newFreq,oldTxFreq);
    }

    int n=1;
    if(ctrl) n+=100;
    emit freezeDecode1(n);
  }
  else {
    event->ignore ();           // let parent handle
  }
//  replot();                // ### Not needed?  ###
}

void CPlotter::mouseDoubleClickEvent (QMouseEvent * event)
{
  if (m_wb) {event->ignore (); return;}  // the first click already tuned
    bool rightbutton = (event->button() & Qt::RightButton);
    bool leftbutton = (event->button() & Qt::LeftButton);
    bool ctrl = (event->modifiers() & Qt::ControlModifier);
  if (leftbutton and m_mode=="JTTY" and !ctrl) {
    int const row = event->y() - waterfallTop();
    bool const onLabel = isOnCallLabel (event->pos ());       // a label covers that row
    if (!onLabel && row >= 0 && row < m_jttyRows.size ()) {
      auto const& audio = m_jttyRows[row].audio;
      if (audio.hasAudio ()) emit jttyDecodeAgainAtSample (audio.reception, audio.endSample);
    }
  } else if (leftbutton) {
    int n=2;
    if(ctrl) n+=100;
    emit freezeDecode1(n);
  } else if (rightbutton) {
      int x=event->x();
      if(x<0) x=0;
      if(x>m_Size.width()) x=m_Size.width();
      int newFreq = int(FreqfromX(x)+0.5);
      if (m_mode!="FST4W") emit setFreq1 (newFreq, newFreq);
      int n=1;
      if(ctrl) n+=100;
      emit freezeDecode1(n);
  } else {
      event->ignore ();           // let parent handle
  }
}

void CPlotter::setNsps(double trperiod, int nsps)                    //setNsps
{
  m_TRperiod=trperiod;
  m_nsps=nsps;
  double fftBinWidth=1500.0/2048.0;
  if(m_nsps==15360)  fftBinWidth=1500.0/2048.0;
  if(m_nsps==40960)  fftBinWidth=1500.0/6144.0;
  if(m_nsps==82944)  fftBinWidth=1500.0/12288.0;
  if(m_nsps==252000) fftBinWidth=1500.0/32768.0;
  if (fftBinWidth != m_scale.fftBinWidthHz ()) rulerAnimBegin ();
  m_scale.setFftBinWidthHz(fftBinWidth);
  DrawOverlay();                         //Redraw scales and ticks
  rulerAnimCommit ();
  update();                              //trigger a new paintEvent}
}

void CPlotter::setTxFreq(int n)                                 //setTxFreq
{
  m_txFreq=n;
  DrawOverlay();
  update();
}

void CPlotter::setMode(QString mode)                            //setMode
{
  bool const strip = hasCallStrip ();
  m_mode=mode;
  if (strip != hasCallStrip ()) update ();      // the waterfall moves up or down
}

void CPlotter::setSubMode(int n)                                //setSubMode
{
  m_nSubMode=n;
}

int CPlotter::Fmax()
{
  return m_scale.maxFreqHz();
}

void CPlotter::setDialFreq(double d)
{
  m_dialFreq=d;
  DrawOverlay();
  update();
}

void CPlotter::setRxBand(QString band)
{
  m_rxBand=band;
}

void CPlotter::setFlatten(bool b1, bool b2)
{
  m_Flatten=0;
  if(b1) m_Flatten=1;
  if(b2) m_Flatten=2;
}

void CPlotter::setSuperFox(bool b)
{
  m_bSuperFox=b;
  if(m_bSuperFox) m_bSuperHound=false;
}
void CPlotter::setSuperHound(bool b)
{
  m_bSuperHound=b;
  if(m_bSuperHound) m_bSuperFox=false;
}

void CPlotter::setTol(int n)                                 //setTol()
{
  m_tol=n;
  DrawOverlay();
}

void CPlotter::setFST4_FreqRange(int fLow,int fHigh)
{
  m_nfa=fLow;
  m_nfb=fHigh;
  DrawOverlay();
  update();
}

void CPlotter::setSingleDecode(bool b)
{
  m_bSingleDecode=b;
}


void CPlotter::setColours(QVector<QColor> const& cl)
{
  g_ColorTbl = cl;
}

void CPlotter::SetPercent2DScreen(int percent)
{
  m_Percent2DScreen=percent;
  resizeEvent(NULL);
  update();
}
void CPlotter::setVHF(bool bVHF)
{
  m_bVHF=bVHF;
}

void CPlotter::setRedFile(QString fRed)
{
  m_redFile=fRed;
}

void CPlotter::setDiskUTC(int nutc)
{
  m_nUTC=nutc;
}

void CPlotter::drawTotalPower(float pdB)
{
  m_pdB=pdB;
}

void CPlotter::restartTotalPower()
{
  m_x=0;
}

void CPlotter::setTimestamp(int n)
{
    m_timestamp=n;
}

void CPlotter::setBars(bool b)
{
  setMouseTracking(b || m_freq);
  m_bars=b;
  DrawOverlay();
  update();
}

void CPlotter::showFreq(bool b)
{
  setMouseTracking(b || m_bars);
  m_freq=b;
}

void CPlotter::setDarkStyle (bool b)     //set wide filter lines for Hound mode
{
  m_useDarkStyle=b;
  DrawOverlay();
  update();
}

// ---------------------------------------------------------------------------------------------
// Render backends.  The processor keeps the waterfall in m_WaterfallPixmap exactly as before;
// the video card keeps it in m_wfRing, whose rows go to a texture as they change, and draws
// it with a moving offset instead of scrolling.

void CPlotter::update ()
{
  if (m_glView) m_glView->update ();
  else QFrame::update ();
}

void CPlotter::setRenderBackend (int backend)
{
  bool const gpu = backend == 1 && !DubxGpuRender::failed ();
  if (gpu == (m_glView != nullptr)) return;
  if (gpu) {
    if (!m_WaterfallPixmap.isNull ()) {
      m_wfRing = m_WaterfallPixmap.toImage ().convertToFormat (QImage::Format_RGB32);
      m_WaterfallPixmap = QPixmap {};
    }
    m_wfHead = 0;
    m_wfDirty.clear ();
    m_wfAllDirty = true;
    m_glView = new PlotterGLView {this};
    m_glView->setPaintFunction ([this] (QPainter& painter) {paintContents (painter);});
    connect (m_glView, &PlotterGLView::failed, this, &CPlotter::glFailed);
    m_glView->setGeometry (rect ());
    m_glView->lower ();                 // under the controls WideGraph puts on the plotter
    m_glView->show ();
  } else {
    if (!m_wfRing.isNull ()) {
      m_WaterfallPixmap = QPixmap::fromImage (wfLinear ());
    }
    m_wfRing = QImage {};
    auto * view = m_glView;
    m_glView = nullptr;
    view->hide ();
    view->deleteLater ();
  }
  QFrame::update ();
  update ();
}

void CPlotter::glFailed (QString const& why)
{
  DubxGpuRender::reportFailure (why);
  setRenderBackend (0);
}

bool CPlotter::wfReady () const
{
  return m_glView ? !m_wfRing.isNull () : !m_WaterfallPixmap.isNull ();
}

int CPlotter::wfWidth () const
{
  return m_glView ? m_wfRing.width () : m_WaterfallPixmap.width ();
}

void CPlotter::wfAllocate ()
{
  m_wbRowMs.clear ();                   // (the rows of the wide waterfall are gone with the image)
  if (m_glView) {
    m_wfRing = QImage {kWaterfallStorageWidth, qMax (1, m_h1), QImage::Format_RGB32};
    m_wfRing.fill (Qt::black);
    m_wfHead = 0;
    m_wfDirty.clear ();
    m_wfAllDirty = true;
  } else {
    m_WaterfallPixmap = QPixmap(kWaterfallStorageWidth, m_h1);
    m_WaterfallPixmap.fill(Qt::black);
  }
}

void CPlotter::wfFill (QColor const& colour)
{
  m_wbRowMs.clear ();
  if (m_glView) {
    m_wfRing.fill (colour);
    m_wfAllDirty = true;
  } else {
    m_WaterfallPixmap.fill (colour);
  }
}

void CPlotter::wfScroll ()
{
  if (!m_glView) {
    m_WaterfallPixmap.scroll(0,1,0,0,m_WaterfallPixmap.width(),m_h1);
    return;
  }
  int const rows = m_wfRing.height ();
  if (rows < 1) return;
  // the ring turns one row; the new top row starts as a copy of the old one, as after a scroll
  int const top = (m_wfHead + rows - 1) % rows;
  if (rows > 1) {
    std::copy_n (m_wfRing.constScanLine (m_wfHead), m_wfRing.bytesPerLine (), m_wfRing.scanLine (top));
  }
  m_wfHead = top;
  wfMarkDirty (top);
}

void CPlotter::wfSetRow (int row, QImage const& image)
{
  if (!m_glView) {
    QPainter painter {&m_WaterfallPixmap};
    painter.drawImage (QPoint {0, row}, image);
    return;
  }
  int const rows = m_wfRing.height ();
  if (row < 0 || row >= rows || image.isNull ()) return;
  int const physical = (m_wfHead + row) % rows;
  QImage const source = image.format () == QImage::Format_RGB32 ? image : image.convertToFormat (QImage::Format_RGB32);
  int const columns = qMin (source.width (), m_wfRing.width ());
  std::copy_n (reinterpret_cast<QRgb const *> (source.constScanLine (0)), columns,
               reinterpret_cast<QRgb *> (m_wfRing.scanLine (physical)));
  wfMarkDirty (physical);
}

void CPlotter::wfPaint (int firstRow, int rowCount, std::function<void (QPainter&)> const& paint)
{
  if (!m_glView) {
    QPainter painter {&m_WaterfallPixmap};
    paint (painter);
    return;
  }
  int const rows = m_wfRing.height ();
  int const first = qBound (0, firstRow, rows);
  int const last = qBound (0, firstRow + rowCount, rows);         // exclusive
  if (last <= first) return;
  // the rows in screen order, painted as on the pixmap, and put back into the ring
  QImage strip {m_wfRing.width (), last - first, QImage::Format_RGB32};
  strip.setDotsPerMeterX (m_wfRing.dotsPerMeterX ());
  strip.setDotsPerMeterY (m_wfRing.dotsPerMeterY ());
  for (int r = first; r < last; ++r) {
    std::copy_n (m_wfRing.constScanLine ((m_wfHead + r) % rows), m_wfRing.bytesPerLine (), strip.scanLine (r - first));
  }
  {
    QPainter painter {&strip};
    painter.translate (0, -first);
    paint (painter);
  }
  for (int r = first; r < last; ++r) {
    int const physical = (m_wfHead + r) % rows;
    std::copy_n (strip.constScanLine (r - first), m_wfRing.bytesPerLine (), m_wfRing.scanLine (physical));
    wfMarkDirty (physical);
  }
}

// a ring row to send to the texture at the next paint; while nothing is painted (the
// waterfall hidden) the list stays short: past a full ring the whole texture goes
void CPlotter::wfMarkDirty (int physicalRow)
{
  if (m_wfAllDirty) return;
  if (m_wfDirty.size () >= m_wfRing.height ()) {
    m_wfDirty.clear ();
    m_wfAllDirty = true;
    return;
  }
  m_wfDirty.append (physicalRow);
}

int CPlotter::wfFontHeight ()
{
  if (m_glView) {
    if (m_wfRing.isNull ()) return QFontMetrics {QFont {}}.height ();
    QPainter painter {&m_wfRing};
    return painter.fontMetrics ().height ();
  }
  QPainter painter {&m_WaterfallPixmap};
  return painter.fontMetrics ().height ();
}

QImage CPlotter::wfLinear () const
{
  int const rows = m_wfRing.height ();
  QImage out {m_wfRing.width (), rows, QImage::Format_RGB32};
  for (int r = 0; r < rows; ++r) {
    std::copy_n (m_wfRing.constScanLine ((m_wfHead + r) % rows), m_wfRing.bytesPerLine (), out.scanLine (r));
  }
  return out;
}

// ---------------------------------------------------------------------------------------------
// The animated ruler.

CPlotter::Mapping CPlotter::currentMapping () const
{
  Mapping m;
  if (m_wb) {
    m.wide = true;
    m.b = (m_wbEnd - m_wbStart)/qMax (1, qMin (m_scale.width (), qMax (1, wfWidth ())));
    if (!(m.b > 0.)) m.b = 1.;
    m.a = m_wbStart + .5*m.b;
  } else {
    m.a = m_scale.startHz ();
    m.b = m_scale.hzPerPixel ();
    if (!(m.b > 0.)) m.b = 1.;
  }
  return m;
}

double CPlotter::rulerAnimProgress () const
{
  return qBound (0., m_anim.clock.isValid () ? m_anim.clock.elapsed ()/180. : 1., 1.);
}

CPlotter::Mapping CPlotter::rulerAnimMapping (double t) const
{
  if (m_anim.from.wide != m_anim.to.wide) return m_anim.to;
  Mapping m = m_anim.to;
  m.a = m_anim.from.a + (m_anim.to.a - m_anim.from.a)*t;
  m.b = m_anim.from.b*std::pow (m_anim.to.b/m_anim.from.b, t);          // zoom at an even pace
  return m;
}

void CPlotter::rulerAnimBegin ()
{
  m_anim.pending = false;
  if (!DubxTheme::animations () || !isVisible () || m_ScalePixmap.isNull () || m_2DPixmap.isNull ()) return;
  if (m_anim.active) {
    // a new change while moving: go on from where the ruler is now, the old picture stays
    double const t = rulerAnimProgress ();
    double const eased = 1. - std::pow (1. - t, 3.);
    m_anim.from = rulerAnimMapping (eased);
  } else {
    m_anim.oldScale = m_ScalePixmap;
    m_anim.old2D = m_2DPixmap;
    m_anim.oldScaleMap = currentMapping ();
    m_anim.old2DMap = m_2DMap;
    m_anim.from = m_anim.oldScaleMap;
  }
  m_anim.pending = true;
}

void CPlotter::rulerAnimCommit ()
{
  if (!m_anim.pending) return;
  m_anim.pending = false;
  m_anim.to = currentMapping ();
  auto const& f = m_anim.from;
  auto const& t = m_anim.to;
  if (!m_anim.active && f.wide == t.wide && std::fabs (f.a - t.a) < 1.e-6*qMax (1., std::fabs (t.a))
      && std::fabs (f.b - t.b) < 1.e-9*t.b) {
    m_anim.oldScale = QPixmap {};
    m_anim.old2D = QPixmap {};
    return;                                     // nothing moved
  }
  m_anim.active = true;
  m_anim.clock.restart ();
  m_animTimer.start ();
  update ();
}

QColor CPlotter::rulerGround () const
{
  if (DubxTheme::modern ()) return QColor {10, 13, 17};
  return m_useDarkStyle ? QColor {Qt::black} : QColor {Qt::white};
}

// One band of the plot (the ruler or the 2-D panel) during the animation: the picture before
// the change fades out and the picture after it fades in, each stretched from the frequency
// mapping it was drawn with to the mapping of the moment.  Between the audio passband and
// wide mode (no common frequencies) the old picture grows and fades, the new one settles in.
void CPlotter::paintAnimatedLayer (QPainter& painter, QRect const& area, QColor const& ground,
                                   QPixmap const& before, Mapping const& beforeMap,
                                   QPixmap const& after, Mapping const& afterMap)
{
  double const t = 1. - std::pow (1. - rulerAnimProgress (), 3.);        // ease out
  auto const now = rulerAnimMapping (t);
  painter.save ();
  painter.setClipRect (area);
  painter.fillRect (area, ground);
  painter.setRenderHint (QPainter::SmoothPixmapTransform, true);
  auto layer = [&] (QPixmap const& pixmap, Mapping const& map, double opacity, double crossScale) {
    if (pixmap.isNull () || opacity <= 0.) return;
    painter.save ();
    painter.setOpacity (opacity);
    if (map.wide == now.wide && m_anim.from.wide == m_anim.to.wide) {
      // x(now) = x(map)*map.b/now.b + (map.a - now.a)/now.b
      painter.translate ((map.a - now.a)/now.b, area.top ());
      painter.scale (map.b/now.b, 1.);
    } else {
      double const cx = area.width ()/2.;
      painter.translate (cx*(1. - crossScale), area.top ());
      painter.scale (crossScale, 1.);
    }
    painter.drawPixmap (0, 0, pixmap);
    painter.restore ();
  };
  layer (before, beforeMap, 1. - t, 1. + .25*t);
  layer (after, afterMap, t, .8 + .2*t);
  painter.restore ();
}
