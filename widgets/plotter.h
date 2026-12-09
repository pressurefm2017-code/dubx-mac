// -*- Mode: C++ -*-
///////////////////////////////////////////////////////////////////////////
// Some code in this file and accompanying files is based on work by
// Moe Wheatley, AE4Y, released under the "Simplified BSD License".
// For more details see the accompanying file LICENSE_WHEATLEY.TXT
///////////////////////////////////////////////////////////////////////////

#ifndef PLOTTER_H_
#define PLOTTER_H_

#include <QFrame>
#include <QSize>
#include <QImage>
#include <QVector>
#include <QColor>
#include <QToolTip>
#include <QList>
#include <QTimer>
#include <QPair>
#include <functional>
#include <QRect>
#include <QPixmap>
#include <QElapsedTimer>
#include <QPainter>

#include "WaterfallScale.hpp"
#include "DecodeLabel.hpp"
#include "JttySpectrum.hpp"
#include "WaterfallCalls.hpp"
#include "WidebandLabel.hpp"
#include "DubxAutoLevel.hpp"
#include <vector>

#define VERT_DIVS 7	//specify grid screen divisions

extern bool g_single_decode;

class QAction;
class QPainter;
class PlotterGLView;

class CPlotter : public QFrame
{
  Q_OBJECT

public:
  // DUB: the tones of a decoded frame, outlined on the waterfall with the sender's callsign.
  // noteRow tells the plotter what time the next waterfall row belongs to; markDubFrame adds a frame.
  void noteRow (double secondsIntoPeriod, double rowSeconds, bool boundary, bool fromDisk);
  void markDubFrame (qint64 periodStartMs, bool fromDisk, double startSeconds, double symbolSeconds,
                     double toneZeroHz, double toneSpacingHz, QVector<int> const& tones,
                     QVector<bool> const& pilot, QString const& label,
                     double driftHzPerSecond, double driftHzPerSecond2);
  void setDubMarks (bool on);
  void setHighQuality (bool on) {m_hq = on; update ();}   // soft-knee colours, smooth filled spectrum
  bool highQuality () const {return m_hq;}
  void setAutoLevel (bool on)                              // see draw() and DubxAutoLevel.hpp
  {
    m_autoLevel = on;
    m_auto.reset ();
    m_wbAuto.reset ();
    m_autoKept.clear ();
    m_wbKept.clear ();
    update ();
  }
  bool autoLevel () const {return m_autoLevel;}

  // DUB wide mode (I/Q up to 256 kHz): the waterfall and the spectrum show a whole band
  // segment instead of the audio passband, the ruler is in kHz from the receiver's RF centre
  // and a click asks for that RF frequency.  The audio rows of draw() are ignored meanwhile;
  // switching back redraws the saved audio waterfall.  See plotter_wideband.cpp.
  void setWidebandMode (bool on, double rfCentreHz);
  bool widebandMode () const {return m_wb;}
  double widebandCentre () const {return m_wbCentre;}
  void setWidebandRow (QVector<float> const& bins, double fStartHz, double binHz);   // bins in dB
  void setWidebandLabels (QVector<WidebandLabel> const& labels);
  void setWidebandStatus (QString const& text);    // shown over the waterfall; empty: none
  // tests: another wall clock for the marks of the decoded frames (both waterfalls) and for
  // the rows of the wide waterfall
  void setMarkClock (std::function<qint64 ()> clock) {m_markNow = std::move (clock);}

  explicit CPlotter(QWidget *parent = 0);
  ~CPlotter();

  // Where the waterfall and the spectrum are drawn: 0 the processor (QPixmaps, the stock
  // path), 1 the video card (an OpenGL child view, the waterfall a ring-buffer texture).
  // Follows DubxGpuRender::render(); goes back to 0 by itself if OpenGL fails.
  void setRenderBackend (int backend);
  int renderBackend () const {return m_glView ? 1 : 0;}
  bool rulerAnimating () const {return m_anim.active;}

  // update() of the widget, or of its OpenGL view when the video card draws: every caller
  // (also WideGraph's ui->widePlot->update ()) repaints whichever is shown
  using QFrame::update;
  void update ();

  QSize minimumSizeHint() const Q_DECL_OVERRIDE;
  QSize sizeHint() const Q_DECL_OVERRIDE;

  void draw(float swide[], bool bScroll, bool bRed);		//Update the waterfall
  void drawTotalPower(float pdB);
  void replot();
  void SetRunningState(bool running);
  void setPlotZero(int plotZero);
  int  plotZero();
  void setPlotGain(int plotGain);
  int  plotGain();
  int  plot2dGain();
  void setPlot2dGain(int n);
  int  plot2dZero();
  void setPlot2dZero(int plot2dZero);
  void setStartFreq(int f);
  int startFreq();
  int  plotWidth();
  void UpdateOverlay();
  void setDataFromDisk(bool b);
  void setBinsPerPixel(int n);
  int  binsPerPixel();
  void setWaterfallAvg(int n);
  void setRxFreq(int n);
  void DrawOverlay();
  int  rxFreq();
  void setFsample(int n);
  void setNsps(double trperiod, int nsps);
  void setTxFreq(int n);
  void setMode(QString mode);
  void setSubMode(int n);
  void SetPercent2DScreen(int percent);
  int  Fmax();
  void setDialFreq(double d);
  void setCurrent(bool b) {m_bCurrent = b;}
  bool current() const {return m_bCurrent;}
  void setCumulative(bool b) {m_bCumulative = b;}
  bool cumulative() const {return m_bCumulative;}
  void setLinearAvg(bool b) {m_bLinearAvg = b;}
  bool linearAvg() const {return m_bLinearAvg;}
  void setBreadth(qint32 w) {m_scale.setWidth(w);}
  qint32 breadth() const {return m_scale.width();}
  float fSpan() const {return m_scale.spanHz();}
  void setColours(QVector<QColor> const& cl);
  void setTimestamp(int n);
  void setBars(bool b);
  void showFreq(bool b);
  void setFlatten(bool b1, bool b2);
  void setTol(int n);
  void setSuperFox(bool b);
  void setSuperHound(bool b);
  void setRxBand(QString band);
  void setReference(bool b) {m_bReference = b;}
  bool Reference() const {return m_bReference;}
  void setQ65_Sync(bool b) {m_bQ65_Sync = b;}
  bool Q65_Sync() const {return m_bQ65_Sync;}
  void setTotalPower(bool b) {m_bTotalPower = b;}
  bool TotalPower() const {return m_bTotalPower;}
  void drawRed(int ia, int ib, float swide[]);
  void setVHF(bool bVHF);
  void setRedFile(QString fRed);
  void setFST4_FreqRange(int fLow,int fHigh);
  void setSingleDecode(bool b);
  void setDiskUTC(int nutc);
  void restartTotalPower();
  bool scaleOK () const {return m_bScaleOK;}
  void setDarkStyle(bool b);
  void setJttyRow (JttyWaterfallRow const& row) { m_pendingJttyRow = row; }
  void setJttySpectrum (std::array<float, JttySpectrumFrame::BinCount> const& cumulative,
                        std::array<float, JttySpectrumFrame::BinCount> const& linearAverage);

  void setDecodeLabels (QVector<DecodeLabel> const& labels);

  // JTTY: the callsign strip above the spectrum.
  static constexpr int callStripHeight = 32;
  void setCallLabels (QVector<WaterfallCalls::Label> const& labels);
  QStringList shownCallLabels () const;               // placed, in priority order
  QRect callLabelRect (QString const& call) const;    // in widget coordinates
  bool isOnCallLabel (QPoint const& pos) const;       // on a label's dark box
  int  waterfallTop () const;                         // y of the first waterfall row
  // y of the top of the label rows: on the lower edge of the waterfall, just
  // above the spectrum (or above the controls when the spectrum is 0 %). The
  // waterfall keeps its place; only a label's own box covers it.
  int  callStripTop () const;

signals:
  void freezeDecode1(int n);
  void decodeLabelClicked (QString const& line);
  void setFreq1(int rxFreq, int txFreq);
  void jttyDecodeAgainAtSample (quint64 reception, qint64 endSample);
  void jttyCallClicked (QString const& call, int frequency);   // a click on a call label
  void widebandFrequencyClicked (double rfHz);                 // wide mode: a click, in RF Hz

protected:
  //re-implemented widget event handlers
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mouseMoveEvent(QMouseEvent * event) override;
  void mouseReleaseEvent (QMouseEvent * event) override;
  void mouseDoubleClickEvent (QMouseEvent * event) override;

private:
  // the waterfall's storage: a QPixmap scrolled down one row per spectrum (processor), or
  // a ring of rows in a QImage sent to a texture row by row (video card).  Rows are logical:
  // 0 is the newest, as in the pixmap.
  bool wfReady () const;
  int  wfWidth () const;
  void wfAllocate ();
  void wfFill (QColor const&);
  void wfScroll ();
  void wfSetRow (int row, QImage const& image);
  void wfPaint (int firstRow, int rowCount, std::function<void (QPainter&)> const&);
  int  wfFontHeight ();
  void wfMarkDirty (int physicalRow);
  QImage wfLinear () const;         // the ring with the newest row on top
  void paintContents (QPainter&);
  bool m_glPainting {false};
  // The GL paint engine puts an aliased one-pixel stroke half a pixel up and left of where
  // the raster engine puts it; around such strokes this shifts it back (no-op on the CPU).
  struct RasterStroke
  {
    RasterStroke (QPainter& p, bool on) : painter (p), shift (on) {if (shift) painter.translate (.5, .5);}
    ~RasterStroke () {if (shift) painter.translate (-.5, -.5);}
    QPainter& painter;
    bool shift;
  };
  void glFailed (QString const& why);
  PlotterGLView * m_glView {nullptr};
  QImage m_wfRing;
  int m_wfHead {0};
  QVector<int> m_wfDirty;
  bool m_wfAllDirty {true};

  // The ruler and the grid move and zoom to new frequencies in ~180 ms: the old and the new
  // ruler (and 2-D panel) are drawn stretched to the frequency mapping of the moment and
  // cross-faded.  A mapping is x = (f - a)/b, f in audio Hz or (wide mode) RF Hz.
  struct Mapping {bool wide {false}; double a {0.}; double b {1.};};
  Mapping currentMapping () const;
  void rulerAnimBegin ();
  void rulerAnimCommit ();
  double rulerAnimProgress () const;
  Mapping rulerAnimMapping (double t) const;
  void paintAnimatedLayer (QPainter&, QRect const& area, QColor const& ground,
                           QPixmap const& before, Mapping const& beforeMap,
                           QPixmap const& after, Mapping const& afterMap);
  QColor rulerGround () const;
  struct RulerAnim
  {
    bool active {false};
    bool pending {false};
    QElapsedTimer clock;
    QPixmap oldScale, old2D;
    Mapping oldScaleMap, old2DMap, from, to;
  } m_anim;
  Mapping m_2DMap;
  QTimer m_animTimer;

  int XfromFreq(float f);
  float FreqfromX(int x);

  bool m_wb {false};
  double m_wbCentre {0.};
  double m_wbStart {0.};                // RF span on the screen, Hz
  double m_wbEnd {0.};
  QVector<WidebandLabel> m_wbLabels;
  QString m_wbStatus;
  QVector<float> m_wbRow;               // newest row, dB per screen column
  QVector<float> m_wbPeak;              // its slowly falling peaks
  DubxAutoLevel m_wbAuto;               // noise floor and ripple of the rows, dB, smoothed
  QElapsedTimer m_wbClock;              // time between rows
  std::vector<float> m_wbKept;          // the rows before this one, averaged
  QVector<float> m_wbDeep;              // the rows over their noise floor, averaged over some seconds (Auto)
  double m_wbDeepFloor {0.};            // ... the floor of the newest row
  double m_wbPeakOver {0.};             // the strongest signal over the floor, dB, falling slowly
  double m_wbSpan {60.};                // dB from the floor to the top of the 2-D panel
  double m_wbSpanDrawn {0.};            // ... as the grid was last drawn
  QVector<QPair<QRect, double>> m_wbHits;
  // ... the frames decoded in the band segment, outlined on the waterfall as the tones of a
  // frame are on the audio waterfall (markDubFrame)
  struct WbFrame
  {
    QString call;
    double rfHz;
    float snr;
    qint64 periodMs;                    // start of its period, ms since the epoch
    qint64 fromMs, toMs;                // the frame itself
    qint64 born;                        // drives the animation
    int colour;                         // index into the station colours
  };
  QList<WbFrame> m_wbFrames;
  QVector<qint64> m_wbRowMs;            // the wall clock of every waterfall row, newest first; 0: none
  std::function<qint64 ()> m_markNow;     // tests: another clock
  qint64 markNowMs () const;
  qint64 wbOldestRowMs () const;
  int wbColour (QString const& call) const;
  void wbNoteDecodes (QVector<WidebandLabel> const& before);
  int wbWidth () const;
  double wbHzFromX (double x) const;
  double wbXFromHz (double hz) const;
  double wbPixPerDb () const;
  void drawWidebandOverlay ();
  void drawWidebandSpectrum ();
  void paintWidebandLabels (QPainter&);
  bool widebandMouseRelease (QMouseEvent *);
  void drawSavedWaterfall();
  void drawJttyLabels (QPainter& painter, bool newestOnly);
  bool hasCallStrip () const {return m_mode == "JTTY";}
  struct PlacedCall {
    WaterfallCalls::Label label;
    QRect rect;                 // widget coordinates
  };
  static QFont callLabelFont ();
  QVector<PlacedCall> layoutCallLabels () const;
  static QRect callLabelBox (QRect const& textRect);
  void drawCallStrip (QPainter& painter);
  QVector<WaterfallCalls::Label> m_callLabels;

  QAction * m_set_freq_action;

  bool    m_bScaleOK;
  bool    m_bCurrent;
  bool    m_bCumulative;
  bool    m_bLinearAvg;
  bool    m_bReference;
  bool    m_bReference0;
  bool    m_bQ65_Sync;
  bool    m_bTotalPower=false;
  bool    m_bVHF;
  bool    m_bSingleDecode;
  bool    m_bFirst=true;
  bool    m_bResized;
  bool    m_bSuperFox=false;
  bool    m_bSuperHound=false;
  bool	  m_bars;
  bool    m_freq=false;
  float   m_pdB=0.0;
  float   m_vpixperdiv;
  bool	  m_useDarkStyle=false;

  qint32  m_plotZero;
  qint32  m_plotGain;
  qint32  m_plot2dGain;
  qint32  m_plot2dZero;
  qint32  m_waterfallAvg;
  qint32  m_Flatten;
  qint32  m_nSubMode;
  qint32  m_ia;
  qint32  m_ib;
  qint32  m_nfa;
  qint32  m_nfb;
  qint32  m_nUTC;
  qint32  m_x=0;
  qint32  m_timestamp;

  QPixmap m_DialOverlayPixmap;
  QPixmap m_HoverOverlayPixmap;
  QPixmap m_WaterfallPixmap;
  QPixmap m_2DPixmap;
  QPixmap m_ScalePixmap;
  QPixmap m_OverlayPixmap;
  QPoint  m_pos;
  QSize   m_Size;
  QString m_Str;
  QVector<float> m_swideDisplay;
  QVector<float> m_savgDisplay;
  QVector<float> m_replotRow;
  struct JttyRowHistory {
    JttyWaterfallRow audio;
    bool timestamp = false;
  };
  QVector<JttyRowHistory> m_jttyRows;
  struct RowTime {float seconds; int period;};      // end of the row, s into its period; which period
  struct DubFrame
  {
    int period;
    double start, symbol, f0, spacing, drift1, drift2;
    QVector<int> tones;
    QVector<bool> pilot;
    QString label;
    qint64 born;                                    // ms since epoch: drives the animation
    int colour;                                     // index into the station colours (see dubColour)
  };
  QVector<RowTime> m_rowTimes;                      // one per waterfall row, newest first
  QVector<QString> m_rowStamps;                     // ... and the time stamp written with that row at the top
  bool m_replotPanel {false};                       // a replot draws the spectrum panel: once, not with every row
  void drawRowStamps ();
  RowTime m_pendingRowTime {0.f, 0};
  double m_rowSeconds {0.288};
  int m_periodCount {0};
  qint64 m_periodStartMs {0};
  qint64 m_previousPeriodStartMs {0};
  QList<DubFrame> m_dubFrames;
  bool m_hq {true};
  qreal m_dpr {0.};             // device pixel ratio the overlay pixmaps were made for
  bool m_autoLevel {false};        // colours follow the noise (waterfall); zero and range (2-D panel)
  DubxAutoLevel m_auto;            // noise floor and ripple of the waterfall rows, dB, smoothed
  QElapsedTimer m_autoClock;       // time between rows
  std::vector<float> m_autoWork;
  std::vector<float> m_autoKept;   // the rows before this one, averaged (DubxAutoLevel::smooth)
  std::vector<float> m_deep2d;     // the 2-D curve over its noise floor, averaged over the last seconds, per pixel (Auto)
  float m_deepFloor2d {0.f};       // ... the noise floor of the row it was last fed with
  double m_deepKey2d {0.};         // ... for this start frequency, zoom and width
  double m_deepDial2d {0.};        // ... on this dial frequency, MHz
  QString m_deepMode2d;            // ... in this mode
  double m_autoKeptKey {0.};       // ... for this start frequency and zoom
  double m_autoPeak2d {0.};        // the 2-D curve: its highest point over its floor, dB, falling slowly
  double m_autoFloor2d {1.e30};    // ... its noise floor as last drawn, in the panel's units
  double m_autoSigma2d {1.};       // ... its ripple, dB: quick to fall, slow to rise
  int m_autoRough {0};             // ... rows in a row much rougher than that
  QVector<float> m_peakHold;     // spectrum peaks of the last seconds, per pixel (high quality)
  bool m_dubMarks {true};
  QVector<DecodeLabel> m_decodeLabels;
  QVector<QPair<QRect, QString>> m_labelHits;      // drawn labels and their lines, for clicks
  void paintDecodeLabels (QPainter&);
  QTimer m_dubTimer;
  bool m_dubTimerWired {false};
  void startFrameAnimation ();
  void paintDubFrames (QPainter&);
  int dubColour (QString const& label) const;
  // a callsign under (or over) its frame: where the frame is, what to write, how old the mark is
  // (id: the caller's own number of the frame, given back with the place of the callsign)
  struct FrameLabel {int x, top, bottom; QString text; QColor colour; qint64 age; int id;};
  void paintFrameLabels (QPainter&, QVector<FrameLabel> wanted, QVector<QRect> placed = {},
                         QVector<QPair<QRect, int>> * drawn = nullptr);
  static int stationColours ();
  static QColor stationColour (int index);
  static int stationColourFor (QString const& key, bool const * used);
  QVector<FrameLabel> paintWidebandFrames (QPainter&, QVector<double>& stations);
  JttyWaterfallRow m_pendingJttyRow;
  std::array<float, JttySpectrumFrame::BinCount> m_jttyCumulative {};
  std::array<float, JttySpectrumFrame::BinCount> m_jttyLinearAverage {};
  int m_jttyRowsSinceTimestamp = 1000;
  QString m_mode;
  QString m_mode0;
  QString m_rxBand;
  QString m_redFile;

  bool    m_Running;
  bool    m_paintEventBusy;
  bool    m_dataFromDisk;
  bool    m_bReplot;

  double  m_dialFreq;
  double  m_TRperiod;

  float   m_sum[2048];

  qint32  m_dBStepSize;
  qint32  m_line;
  qint32  m_fSample;
  qint32  m_xClick;
  qint32  m_nsps;
  qint32  m_Percent2DScreen;
  qint32  m_Percent2DScreen0;
  qint32  m_h;
  qint32  m_h1;
  qint32  m_h2;
  qint32  m_rxFreq;
  qint32  m_rxFreq0=0;
  qint32  m_txFreq;
  qint32  m_tol;
  qint32  m_lastMouseX;
  qint32  m_lastPaintedX;
  qint32  m_j;
  char    m_sutc[6];

  WaterfallScale m_scale;

private slots:
  void leaveEvent(QEvent *event) override;

};

extern QVector<QColor> g_ColorTbl;

#endif // PLOTTER_H
