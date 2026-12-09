// DUB wide mode of the waterfall: a band segment of up to 256 kHz from an I/Q receiver.
//
// The rows arrive already in dB (WidebandIqSource: one value per FFT bin, lowest frequency
// first).  Each screen column takes the strongest bin under it, so a narrow DUB signal stays
// visible however many bins share a column.  Brightness follows the noise: the median of the
// rows is put at colour 45 and their ripple is given 50 colours, as the auto level of the audio
// waterfall does; with auto level off the Gain and Zero sliders move that scale.

#include "plotter.h"

#include <algorithm>
#include <cmath>

#include <QDateTime>
#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include "DubProfile.hpp"
#include "DubxTheme.hpp"

namespace
{
  int const lutSteps = 1024;

  // the waterfall colours, as in plotter.cpp (1024 steps between the palette's own colours)
  QRgb colourAt (double level)        // 0 ... 254
  {
    int const n = g_ColorTbl.size ();
    if (n < 2) {int const g = qBound (0, int (level), 254); return qRgb (g, g, g);}
    double const pos = qBound (0., level, 254.)/254.*(n - 1);
    int const a = qMin (n - 2, int (pos));
    double const t = qRound ((pos - a)*lutSteps)/double (lutSteps);
    auto const& c0 = g_ColorTbl[a];
    auto const& c1 = g_ColorTbl[a + 1];
    return qRgb (qRound (c0.red () + (c1.red () - c0.red ())*t),
                 qRound (c0.green () + (c1.green () - c0.green ())*t),
                 qRound (c0.blue () + (c1.blue () - c0.blue ())*t));
  }

  // a step of 1, 2 or 5 times a power of ten giving labels at least minPixels apart
  double niceStep (double hzPerPixel, int minPixels)
  {
    double const raw = hzPerPixel*minPixels;
    double const p = std::pow (10., std::floor (std::log10 (qMax (raw, 1.e-3))));
    for (double m : {1., 2., 5., 10.}) if (m*p >= raw) return m*p;
    return 10.*p;
  }

  QColor rxMarkColourWide () {return DubxTheme::modern () ? QColor {61, 214, 245} : QColor {Qt::green};}

  QString kHzText (double kHz, double stepKHz)
  {
    int const decimals = stepKHz >= 1. ? 0 : stepKHz >= .1 ? 1 : 2;
    auto t = QString::number (kHz, 'f', decimals);
    if (kHz > 0.) t.prepend ('+');
    if (t == "-0" || t == "+0") t = "0";
    return t;
  }
}

int CPlotter::wbWidth () const
{
  return qMax (1, qMin (m_scale.width (), wfWidth ()));
}

double CPlotter::wbHzFromX (double x) const
{
  return m_wbStart + (x + .5)*(m_wbEnd - m_wbStart)/wbWidth ();
}

double CPlotter::wbXFromHz (double hz) const
{
  if (m_wbEnd <= m_wbStart) return -1.;
  return (hz - m_wbStart)*wbWidth ()/(m_wbEnd - m_wbStart) - .5;
}

void CPlotter::setWidebandMode (bool on, double rfCentreHz)
{
  bool const was = m_wb;
  if (was != on) rulerAnimBegin ();
  m_wb = on;
  if (on) {
    bool const moved = std::fabs (rfCentreHz - m_wbCentre) > 1.;
    m_wbCentre = rfCentreHz;
    if (!was || m_wbEnd <= m_wbStart) {
      // until the first row says otherwise: 192 kHz around the centre
      m_wbStart = rfCentreHz - 96.e3;
      m_wbEnd = rfCentreHz + 96.e3;
    }
    if (!was) {
      m_wbRow.clear ();
      m_wbPeak.clear ();
      m_wbDeep.clear ();
      m_wbAuto.reset ();
      m_wbPeakOver = 0.;
      m_wbFrames.clear ();
      if (wfReady ()) wfFill (Qt::black);
    }
    if (!was || moved) DrawOverlay ();
    if (!was) {
      m_2DPixmap = m_OverlayPixmap.copy ();
      m_2DPixmap.setDevicePixelRatio (m_OverlayPixmap.devicePixelRatio ());
      m_2DMap = currentMapping ();
    }
  } else if (was) {
    m_wbLabels.clear ();
    m_wbFrames.clear ();
    m_wbHits.clear ();
    m_bFirst = true;                    // draw() starts the 2-D panel afresh
    if (wfReady ()) wfFill (Qt::black);
    DrawOverlay ();
    if (m_bScaleOK) drawSavedWaterfall ();
  }
  rulerAnimCommit ();
  update ();
}

void CPlotter::setWidebandStatus (QString const& text)
{
  if (text == m_wbStatus) return;
  m_wbStatus = text;
  if (m_wb) update ();
}

void CPlotter::setWidebandLabels (QVector<WidebandLabel> const& labels)
{
  auto const before = m_wbLabels;
  m_wbLabels = labels;
  if (!m_wb) return;
  wbNoteDecodes (before);
  update ();
}

qint64 CPlotter::markNowMs () const
{
  return m_markNow ? m_markNow () : QDateTime::currentMSecsSinceEpoch ();
}

// the wall clock of the oldest row on the waterfall; 0: there is none
qint64 CPlotter::wbOldestRowMs () const
{
  for (int y = m_wbRowMs.size () - 1; y >= 0; --y) if (m_wbRowMs[y] > 0) return m_wbRowMs[y];
  return 0;
}

// The colour of a station on the wide waterfall: the one its callsign has on the audio
// waterfall (CPlotter::dubColour); if another station in the band segment has it, the next free.
int CPlotter::wbColour (QString const& call) const
{
  QVector<bool> used (stationColours (), false);
  for (auto const& f : m_wbFrames)
    {
      if (f.call == call) return f.colour;
      used[f.colour] = true;
    }
  return stationColourFor (call, used.constData ());
}

// Every decode is a frame to outline.  The list of labels says which stations there are; a
// label that carries its period (WidebandLabel::periodStartMs) is a frame of that period.  One
// that does not is a frame of the period that ended last, once: when the station is new in the
// list or its report has changed - the decoder works on whole periods, after they have ended.
void CPlotter::wbNoteDecodes (QVector<WidebandLabel> const& before)
{
  if (!m_dubMarks || m_TRperiod < 1.) return;
  qint64 const oldest = wbOldestRowMs ();
  if (!oldest) return;                  // no rows: nothing to outline
  auto const now = markNowMs ();
  qint64 const periodMs = qint64 (1000.*m_TRperiod);
  auto const profile = dubProfile (m_TRperiod, m_nSubMode);
  double const frameSeconds = profile.nsym > 0 && profile.nsps > 0
    ? profile.nsym*(profile.nsps/12000.) : qMax (1., m_TRperiod - 2.);
  bool added = false;
  for (auto const& l : m_wbLabels) {
    if (l.call.isEmpty ()) continue;
    qint64 period = l.periodStartMs;
    if (period <= 0) {
      bool known = false;
      for (auto const& b : before) known = known || (b.call == l.call && b.snr == l.snr && b.rfHz == l.rfHz);
      if (known) continue;
      period = (now/periodMs - 1)*periodMs;
    }
    // (the frame starts half a second into a period of up to 30 s, a second into a longer one,
    // as in MainWindow's call of markDubFrame)
    qint64 const from = period + qint64 (1000.*((m_TRperiod <= 30. ? .5 : 1.) + l.dt));
    qint64 const to = from + qint64 (1000.*frameSeconds);
    if (to < oldest) continue;          // scrolled away already
    bool again = false;
    for (auto& f : m_wbFrames) {
      if (f.call != l.call || f.periodMs != period) continue;
      f.rfHz = l.rfHz;                  // the same frame decoded again (another pass)
      f.snr = l.snr;
      f.fromMs = from;
      f.toMs = to;
      again = true;
    }
    if (again) continue;
    m_wbFrames.append ({l.call, l.rfHz, l.snr, period, from, to, now, wbColour (l.call)});
    added = true;
  }
  while (m_wbFrames.size () > 240) m_wbFrames.removeFirst ();
  if (added) startFrameAnimation ();
}

void CPlotter::setWidebandRow (QVector<float> const& bins, double fStartHz, double binHz)
{
  if (!m_wb || bins.isEmpty () || binHz <= 0. || !wfReady () || m_h1 < 1) return;
  int const nb = bins.size ();
  double const fEnd = fStartHz + nb*binHz;

  // a new span (another rate, another centre): a new ruler and a clean waterfall
  if (std::fabs (fStartHz - m_wbStart) > binHz || std::fabs (fEnd - m_wbEnd) > binHz) {
    rulerAnimBegin ();
    m_wbStart = fStartHz;
    m_wbEnd = fEnd;
    wfFill (Qt::black);
    m_wbFrames.clear ();
    m_wbPeak.clear ();
    m_wbKept.clear ();
    m_wbDeep.clear ();
    DrawOverlay ();
    rulerAnimCommit ();
  }

  int const w = wbWidth ();
  m_wbRow.resize (w);
  double const binsPerColumn = (m_wbEnd - m_wbStart)/binHz/w;
  double const first = (m_wbStart - fStartHz)/binHz;
  for (int x = 0; x < w; ++x) {
    int lo = int (std::floor (first + x*binsPerColumn));
    int hi = qMax (lo, int (std::ceil (first + (x + 1)*binsPerColumn)) - 1);
    lo = qBound (0, lo, nb - 1);
    hi = qBound (0, hi, nb - 1);
    float v = bins[lo];
    for (int i = lo + 1; i <= hi; ++i) v = qMax (v, bins[i]);
    m_wbRow[x] = std::isfinite (v) ? v : -200.f;
  }

  // noise floor and ripple of the rows (DubxAutoLevel.hpp): the reference of the colours and of
  // the 2-D panel.  A new span starts afresh.
  double rowSeconds = 0.;
  if (m_wbClock.isValid ()) rowSeconds = m_wbClock.restart ()/1000.;
  else m_wbClock.start ();
  // Auto: the sliding average of the rows (DubxAutoLevel::rowShare)
  if (m_autoLevel) DubxAutoLevel::smooth (m_wbRow.data (), w, m_wbKept);
  else m_wbKept.clear ();
  std::vector<float> filled;                      // (columns without data are -200)
  filled.reserve (w);
  for (float v : m_wbRow) if (v > -199.f) filled.push_back (v);
  auto const noise = DubxAutoLevel::measure (filled.data (), int (filled.size ()), m_autoWork);
  m_wbAuto.feed (noise, rowSeconds);
  // Auto: the curve of the 2-D panel is the shape of the rows over their own noise floor,
  // averaged over four seconds - calm to look at, a weak steady signal is a small peak of it;
  // what changes by more than the noise can (6 dB) is taken over at once.  As CPlotter::draw
  // does for the audio spectrum.
  if (m_autoLevel && noise.valid) {
    double const share = 1. - std::exp (-qBound (.05, rowSeconds > .02 ? rowSeconds : .25, 2.)/4.);
    float const base = float (noise.floor);
    if (m_wbDeep.size () != w) {
      m_wbDeep.resize (w);
      for (int x = 0; x < w; ++x) m_wbDeep[x] = m_wbRow[x] - base;
    } else {
      for (int x = 0; x < w; ++x) {
        float const over = m_wbRow[x] - base;
        m_wbDeep[x] = std::fabs (over - m_wbDeep[x]) < 6.f ? float (m_wbDeep[x] + share*(over - m_wbDeep[x])) : over;
      }
    }
    m_wbDeepFloor = noise.floor;
  } else if (!m_autoLevel) {
    m_wbDeep.clear ();
  }
  if (!m_wbAuto.ready ()) return;
  double const floor = m_wbAuto.floor ();
  double const sigma = m_wbAuto.sigma ();

  // Auto: the colours of DubxAutoLevel.  By hand: a straight line through the same floor, the
  // Gain slider its slope and the Zero slider its place.
  double const scale = DubxAutoLevel::aboveStep/sigma*std::pow (10., .015*m_plotGain);
  double const offset = DubxAutoLevel::floorColour + m_plotZero;

  wfScroll ();
  m_wbRowMs.prepend (markNowMs ());       // when the row was drawn: where a decoded frame is
  m_wbRowMs.resize (m_h1);
  QImage row {w, 1, QImage::Format_RGB32};
  auto * pixels = reinterpret_cast<QRgb *> (row.scanLine (0));
  for (int x = 0; x < w; ++x) {
    double y = m_autoLevel ? m_wbAuto.colour (m_wbRow[x]) : offset + scale*(m_wbRow[x] - floor);
    if (m_hq && !m_autoLevel && y > 170.) y = 170. + 84.*(1. - std::exp (-(y - 170.)/84.));
    pixels[x] = colourAt (y);
  }
  wfSetRow (0, row);

  // the 2-D panel under Auto: room for the strongest signal at once, closer again slowly and
  // only when a quarter of the panel stays empty; a quiet band shows ten ripples, 12 dB or more
  if (noise.valid) {
    double const top = *std::max_element (m_wbRow.constBegin (), m_wbRow.constEnd ());
    m_wbPeakOver = qMax (top - floor, m_wbPeakOver*std::exp (-qBound (.05, rowSeconds, 2.)/8.));
  }
  if (m_autoLevel) {
    double const want = DubxAutoLevel::span (m_wbPeakOver, sigma, 12., 60., 140.);
    if (want > m_wbSpan) m_wbSpan = 1.04*want;
    else if (want < .75*m_wbSpan) m_wbSpan = qMax (1.04*want, m_wbSpan*(1. - .05*qBound (1, qRound (rowSeconds/.15), 4)));
    if (std::fabs (m_wbSpan - m_wbSpanDrawn) > .01*m_wbSpan) DrawOverlay ();     // the grid follows
  }

  if (m_wbPeak.size () != w) m_wbPeak = m_wbRow;
  for (int x = 0; x < w; ++x) m_wbPeak[x] = qMax (m_wbRow[x], m_wbPeak[x] - .4f);
  drawWidebandSpectrum ();
  update ();
}

// pixels per dB of the 2-D panel: by hand 60 dB over the panel's height at 2-D gain 0; under
// Auto the range that setWidebandRow() keeps, from the noise floor to the top
double CPlotter::wbPixPerDb () const
{
  if (m_autoLevel) return m_h2*(5./6.)/qMax (1., m_wbSpan);
  return m_h2/60.*std::pow (10., .02*m_plot2dGain);
}

// the 2-D panel: the newest row as a filled curve, its peaks as a faint line; the noise floor at
// a sixth of the height (by hand, Zero moves it)
void CPlotter::drawWidebandSpectrum ()
{
  if (m_OverlayPixmap.isNull () || m_wbRow.isEmpty () || m_h2 < 2) return;
  m_2DPixmap = m_OverlayPixmap.copy ();
  m_2DPixmap.setDevicePixelRatio (m_OverlayPixmap.devicePixelRatio ());
  m_2DMap = currentMapping ();
  QPainter p {&m_2DPixmap};
  p.setRenderHint (QPainter::Antialiasing, true);
  double const pixPerDb = wbPixPerDb ();
  double const base = m_h2*(5./6.) - (m_autoLevel ? 0. : m_plot2dZero);
  double const floor = m_wbAuto.floor ();
  auto yOf = [&] (float dB) {
    return qBound (0., base - (dB - floor)*pixPerDb, double (m_h2));
  };
  int const w = m_wbRow.size ();
  // Auto: the curve is the average of the last seconds, the row of the moment a faint trace
  bool const deep = m_autoLevel && m_wbDeep.size () == w;
  QPainterPath line, peaks, moment;
  for (int x = 0; x < w; ++x) {
    QPointF const a {x + .5, yOf (deep ? float (m_wbDeep[x] + m_wbDeepFloor) : m_wbRow[x])};
    QPointF const b {x + .5, yOf (m_wbPeak.value (x, m_wbRow[x]))};
    if (x) {line.lineTo (a); peaks.lineTo (b);} else {line.moveTo (a); peaks.moveTo (b);}
    if (deep) {
      QPointF const c {x + .5, yOf (m_wbRow[x])};
      if (x) moment.lineTo (c); else moment.moveTo (c);
    }
  }
  QPainterPath area = line;
  area.lineTo (w - .5, m_h2);
  area.lineTo (.5, m_h2);
  area.closeSubpath ();
  QLinearGradient shade {0., 0., 0., double (m_h2)};
  for (int k = 0; k <= 4; ++k) {
    auto c = g_ColorTbl.size () > 254 ? g_ColorTbl[qMin (254, 30 + 55*k)] : QColor {Qt::green};
    c.setAlpha (55 + 40*k);
    shade.setColorAt (1. - .25*k, c);
  }
  p.fillPath (area, shade);
  p.setPen (QPen {QColor {255, 255, 255, deep ? 46 : 70}, 1.});
  p.drawPath (peaks);
  QColor const ink = DubxTheme::modern () ? QColor {61, 214, 245} : QColor {Qt::green};
  if (deep) {
    QColor faint = ink;
    faint.setAlpha (70);
    p.setPen (QPen {faint, 1.});
    p.drawPath (moment);
  }
  p.setPen (QPen {ink, 1.2});
  p.drawPath (line);
}

// the ruler in kHz from the RF centre, the grid of the 2-D panel and a mark at the centre
void CPlotter::drawWidebandOverlay ()
{
  int const w = m_scale.width ();
  double const hzPerPixel = (m_wbEnd - m_wbStart)/wbWidth ();
  bool const modern = DubxTheme::modern ();

  {
    QPainter p {&m_OverlayPixmap};
    QLinearGradient g {0., 0., 0., double (m_h2)};
    g.setColorAt (0, m_hq ? QColor {18, 28, 48} : QColor {Qt::darkBlue});
    g.setColorAt (1, m_hq ? QColor {4, 6, 12} : QColor {Qt::black});
    p.fillRect (QRect {0, 0, w, m_h2}, g);
    QPen const gridPen = m_hq ? QPen {QColor {255, 255, 255, 34}, 1} : QPen {Qt::white, 1, Qt::DotLine};
    p.setPen (gridPen);
    double const step = niceStep (hzPerPixel, 90);
    for (double f = std::ceil ((m_wbStart - m_wbCentre)/step)*step; f + m_wbCentre <= m_wbEnd; f += step) {
      int const x = qRound (wbXFromHz (m_wbCentre + f));
      p.drawLine (x, 0, x, m_h2);
    }
    double const pixPerDb = wbPixPerDb ();
    m_wbSpanDrawn = m_wbSpan;
    double const base = m_h2*(5./6.) - (m_autoLevel ? 0. : m_plot2dZero);
    int dbStep = 20;
    for (int step : {1, 2, 5, 10}) if (step*pixPerDb >= 16.) {dbStep = step; break;}
    QFont small {font ()};
    small.setPixelSize (10);
    p.setFont (small);
    QFontMetrics const labelMetrics {small};
    int lastLabelBottom = -1;
    for (int dB = 120 - 120 % dbStep; dB >= 0; dB -= dbStep) {        // from the top of the panel down
      int const y = qRound (base - dB*pixPerDb);
      if (y < 12 || y > m_h2 - 3) continue;
      p.setPen (gridPen);
      p.drawLine (0, y, w, y);
      if (m_h2 > 50 && dB) {
        // a label is drawn whole or not at all: above its line where the panel has that room
        // under its top edge (the waterfall ends there), else below the line; never over the
        // label of the line above, never past the bottom edge
        int baseline = y - 2;
        if (baseline - labelMetrics.ascent () < 2) baseline = y + 1 + labelMetrics.ascent ();
        int const top = baseline - labelMetrics.ascent ();
        int const bottom = baseline + labelMetrics.descent ();
        if (top < 2 || bottom > m_h2 - 1 || top <= lastLabelBottom) continue;
        p.setPen (QColor {205, 220, 240, 150});
        p.drawText (4, baseline, tr ("+%1 dB").arg (dB));
        lastLabelBottom = bottom;
      }
    }
  }

  m_DialOverlayPixmap.fill (Qt::transparent);
  m_HoverOverlayPixmap.fill (Qt::transparent);

  QPainter p {&m_ScalePixmap};
  QFont f {font ()};
  f.setPixelSize (12);
  f.setWeight (QFont::Medium);
  p.setFont (f);
  m_ScalePixmap.fill (modern ? QColor {10, 13, 17} : m_useDarkStyle ? QColor {Qt::black} : QColor {Qt::white});
  QColor const ink = modern ? QColor {139, 152, 169} : m_useDarkStyle ? QColor {Qt::white} : QColor {Qt::black};
  p.setPen (ink);
  double const step = niceStep (hzPerPixel, 90);
  double const minor = step/5.;
  QFont unit {f};
  unit.setPixelSize (10);
  // whole numbers only: none cut by an edge, none under the unit at the right
  int const unitRoom = QFontMetrics {unit}.horizontalAdvance (tr ("kHz")) + 8;
  for (double fHz = std::ceil ((m_wbStart - m_wbCentre)/minor)*minor; fHz + m_wbCentre <= m_wbEnd; fHz += minor) {
    int const x = qRound (wbXFromHz (m_wbCentre + fHz));
    bool const major = std::fabs (std::remainder (fHz, step)) < minor/2.;
    p.drawLine (x, major ? 18 : 24, x, 29);
    if (major) {
      auto const text = kHzText (fHz/1.e3, step/1.e3);
      int const half = (p.fontMetrics ().horizontalAdvance (text) + 1)/2;
      if (x - half >= 2 && x + half <= w - unitRoom)
        p.drawText (QRect {x - 60, 0, 120, 18}, Qt::AlignHCenter | Qt::AlignVCenter, text);
    }
  }
  // the centre (the receiver's own frequency) and the unit
  int const xc = qRound (wbXFromHz (m_wbCentre));
  p.setPen (QPen {rxMarkColourWide (), 3});
  p.drawLine (xc - 5, 29, xc, 22);
  p.drawLine (xc, 22, xc + 5, 29);
  p.setPen (ink);
  p.setFont (unit);
  p.drawText (QRect {w - 46, 0, 44, 16}, Qt::AlignRight | Qt::AlignVCenter, tr ("kHz"));
}

// The frames decoded in the band segment.  At a hundred hertz and more per column the tones of
// a frame are one streak, so the frame is outlined as a whole: a box in the station's colour
// around its streak, from the row where the frame began to the row where it ended.  The
// colours, the animation and the shine are those of the tone marks of the audio waterfall
// (CPlotter::paintDubFrames): the box lights up from the start of the frame in about a second,
// its outline pulses for a few seconds and stays, a glint runs over it twice.  Returns the
// callsigns to write under the frames; 'stations': the RF frequency of each (FrameLabel::id).
// A click into a box is a click on that station.
QVector<CPlotter::FrameLabel> CPlotter::paintWidebandFrames (QPainter& painter, QVector<double>& stations)
{
  QVector<FrameLabel> wanted;
  if (!m_dubMarks || m_wbFrames.isEmpty ()) return wanted;
  painter.setBrush (Qt::NoBrush);
  qint64 const oldest = wbOldestRowMs ();
  if (!oldest) {m_wbFrames.clear (); return wanted;}
  auto const now = markNowMs ();
  int const top = waterfallTop ();
  int const rows = qMin (m_wbRowMs.size (), m_h1);
  bool const shine = DubxTheme::animations ();
  int const half = 4;                   // the streak itself stays uncovered
  painter.setRenderHint (QPainter::Antialiasing, false);
  for (auto it = m_wbFrames.begin (); it != m_wbFrames.end ();) {
    auto const& f = *it;
    if (f.toMs < oldest) {it = m_wbFrames.erase (it); continue;}       // scrolled away
    // the rows of the frame: a row is what came in since the row before it (a quarter of a
    // second, unless the stream paused)
    int first = -1, last = -1;
    for (int y = 0; y < rows; ++y) {
      qint64 const end = m_wbRowMs[y];
      if (end <= 0 || end <= f.fromMs) break;
      qint64 const before = y + 1 < rows ? m_wbRowMs[y + 1] : 0;
      qint64 const begin = before > 0 && end - before < 1000 ? before : end - 250;
      if (begin >= f.toMs) continue;    // after the frame
      if (first < 0) first = y;
      last = y;
    }
    int const x = qRound (wbXFromHz (f.rfHz));
    if (first < 0 || x < -half || x > m_scale.width () + half) {++it; continue;}
    int const y1 = top + first, y2 = top + last;       // y1: where the frame ended (the newest row)
    qint64 const age = now - f.born;
    double const lit = qBound (0., (age + 40.)/1000., 1.);
    int const yLit = y2 - int ((y2 - y1)*lit);
    double const pulse = age < 6000 ? .5 + .5*std::sin (age/160.) : .35;
    int const alpha = int (130 + 125*pulse);
    QColor const station = stationColour (f.colour);
    QColor colour = station;
    colour.setAlpha (alpha);
    QColor glow = colour;
    glow.setAlpha (alpha/4);
    {
      RasterStroke const aligned {painter, m_glPainting};
      painter.setPen (QPen {glow, 3});
      painter.drawRect (x - half - 1, yLit - 2, 2*half + 2, y2 - yLit + 4);
      painter.setPen (QPen {colour, 1});
      painter.drawRect (x - half, yLit - 1, 2*half, y2 - yLit + 2);
    }
    // the shine: a glint runs along the box from the start of the frame to its end, twice; the
    // sides of the box flash white where it is and a small star rides on it.  Only while the
    // frame is new, and only with the animations on.
    if (shine) {
      for (qint64 const from : {qint64 {1000}, qint64 {3400}}) {
        double const u = double (age - from)/900.;
        if (u < 0. || u > 1.) continue;
        double const reach = qMax (7., .08*(y2 - y1));
        double const at = y2 + reach - u*(y2 - y1 + 2.*reach);
        int const a = qMax (y1 - 1, int (std::floor (at - reach)));
        int const b = qMin (y2 + 1, int (std::ceil (at + reach)));
        if (b > a) {
          QLinearGradient flash {QPointF (0., at - reach), QPointF (0., at + reach)};
          flash.setColorAt (0., QColor {255, 255, 255, 0});
          flash.setColorAt (.5, QColor {255, 255, 255, 235});
          flash.setColorAt (1., QColor {255, 255, 255, 0});
          RasterStroke const aligned {painter, m_glPainting};
          painter.setPen (QPen {QBrush {flash}, 1});
          painter.drawLine (x - half, a, x - half, b);
          painter.drawLine (x + half, a, x + half, b);
        }
        // the star: on the right side of the box, at the glint; it grows as the glint comes
        // into the box and fades as it leaves
        double const inside = qBound (double (y1 - 1), at, double (y2 + 1));
        double const g = qMax (0., 1. - std::fabs (at - inside)/reach);
        if (g > 0.) {
          int const sx = x + half, sy = qRound (inside);
          int const ray = 2 + int (3.*g + .5);
          RasterStroke const aligned {painter, m_glPainting};
          painter.setPen (QPen {QColor {255, 255, 255, int (235*g)}, 1});
          painter.drawLine (sx - ray, sy, sx + ray, sy);
          painter.drawLine (sx, sy - ray, sx, sy + ray);
          if (g > .5) {
            painter.setPen (QPen {QColor {255, 255, 255, int (150*g)}, 1});
            painter.drawLine (sx - 2, sy - 2, sx + 2, sy + 2);
            painter.drawLine (sx - 2, sy + 2, sx + 2, sy - 2);
          }
        }
      }
    }
    auto const text = f.snr > -99.f ? QString {"%1  %2 dB"}.arg (f.call).arg (qRound (f.snr)) : f.call;
    wanted.append ({x, y1, y2, text, station, age, stations.size ()});
    stations.append (f.rfHz);
    m_wbHits.append ({QRect {x - half - 1, y1 - 2, 2*half + 3, y2 - y1 + 5}, f.rfHz});
    ++it;
  }
  return wanted;
}

// stations decoded in the band segment: their frames outlined on the waterfall, a line down
// from the ruler and the callsign in a small tag at the top of the waterfall, in the station's
// colour; tags that would overlap go one row lower
void CPlotter::paintWidebandLabels (QPainter& painter)
{
  m_wbHits.clear ();
  // the centre line, faint, through the waterfall
  int const top = waterfallTop ();
  int const xc = qRound (wbXFromHz (m_wbCentre));
  painter.save ();
  painter.setPen (QPen {QColor {255, 255, 255, 40}, 1, Qt::DashLine});
  {
    RasterStroke const aligned {painter, m_glPainting};
    painter.drawLine (xc, top, xc, m_h1);
  }
  // no rows yet, or the source says why not: a calm note in the middle of the waterfall
  QString const note = !m_wbStatus.isEmpty () ? m_wbStatus
    : m_wbRow.isEmpty () ? tr ("Waiting for I/Q data\u2026 Choose the source: Decode > Wideband I/Q input")
    : QString {};
  if (!note.isEmpty ()) {
    QFont nf {font ()};
    nf.setPixelSize (13);
    painter.setFont (nf);
    int const tw = qMin (width () - 20, painter.fontMetrics ().horizontalAdvance (note) + 28);
    int const th = painter.fontMetrics ().height () + 12;
    QRect const box {(width () - tw)/2, top + qMax (8, (m_h1 - top - th)/2), tw, th};
    painter.setRenderHint (QPainter::Antialiasing, true);
    // opaque, with a hairline: the centre line must not strike the text through
    painter.setPen (QPen {QColor {255, 255, 255, 46}, 1});
    painter.setBrush (QColor {14, 17, 22});
    painter.drawRoundedRect (QRectF {box}.adjusted (.5, .5, -.5, -.5), th/2., th/2.);
    painter.setPen (QColor {205, 220, 240});
    painter.drawText (box.adjusted (14, 0, -14, 0), Qt::AlignCenter,
                      painter.fontMetrics ().elidedText (note, Qt::ElideRight, tw - 28));
    painter.setBrush (Qt::NoBrush);
  }
  if (m_wbLabels.isEmpty () && m_wbFrames.isEmpty ()) {painter.restore (); return;}

  painter.setClipRect (0, top, m_scale.width (), m_h1 - top);
  QVector<double> stations;
  auto const under = paintWidebandFrames (painter, stations);

  QFont f {font ()};
  f.setPixelSize (11);
  f.setWeight (QFont::DemiBold);
  painter.setFont (f);
  painter.setRenderHint (QPainter::Antialiasing, true);
  bool const shine = DubxTheme::animations ();
  auto const now = markNowMs ();
  int const th = painter.fontMetrics ().height () + 4;
  QVector<int> rowRight;                // right edge of the last tag in each row
  QVector<QRect> tags;
  auto sorted = m_wbLabels;
  std::sort (sorted.begin (), sorted.end (),
             [] (WidebandLabel const& a, WidebandLabel const& b) {return a.rfHz < b.rfHz;});
  for (auto const& l : sorted) {
    int const x = qRound (wbXFromHz (l.rfHz));
    if (x < 0 || x >= width ()) continue;
    auto const text = l.snr > -99.f ? QString {"%1 %2"}.arg (l.call).arg (qRound (l.snr)) : l.call;
    int const tw = painter.fontMetrics ().horizontalAdvance (text) + 12;
    int tx = qBound (0, x - tw/2, qMax (0, width () - tw));
    int row = 0;
    while (row < rowRight.size () && rowRight[row] + 4 > tx) ++row;
    if (row >= 4) continue;             // a crowded spot: the rest stay in the decode list
    if (row == rowRight.size ()) rowRight.append (0);
    rowRight[row] = tx + tw;
    QRect const tag {tx, top + 4 + row*(th + 3), tw, th};
    // the station's colour, as its frames have it; how new its last frame is
    QColor const station = stationColour (wbColour (l.call));
    qint64 age = -1;
    for (auto const& frame : m_wbFrames) if (frame.call == l.call) age = now - frame.born;
    QColor line = station;
    line.setAlpha (170);
    painter.setPen (QPen {line, 1});
    painter.drawLine (x, top, x, tag.top ());
    painter.setPen (Qt::NoPen);
    painter.setBrush (QColor {14, 17, 22, 215});
    painter.drawRoundedRect (tag, th/2., th/2.);
    painter.setPen (station);
    painter.drawText (tag, Qt::AlignCenter, text);
    // the shine passes over the tag once, while the frame gets its own
    if (shine && age >= 1000 && age <= 1800) {
      double const u = double (age - 1000)/800.;
      int const centre = tag.left () - 12 + int (u*(tag.width () + 24));
      QLinearGradient band {QPointF (centre - 11, 0), QPointF (centre + 11, 0)};
      band.setColorAt (0., QColor {255, 255, 255, 0});
      band.setColorAt (.5, QColor {255, 255, 255, 105});
      band.setColorAt (1., QColor {255, 255, 255, 0});
      QPainterPath round;
      round.addRoundedRect (QRectF {tag}, th/2., th/2.);
      painter.save ();
      painter.setClipPath (round, Qt::IntersectClip);
      painter.fillRect (QRect {centre - 11, tag.top (), 22, tag.height ()}, band);
      painter.restore ();
    }
    tags.append (tag);
    m_wbHits.append ({tag, l.rfHz});
  }
  if (!under.isEmpty ()) {
    // the callsigns under the frames: the type of the tone marks of the audio waterfall
    QFont marks {"Arial"};
    marks.setPointSize (9);
    marks.setBold (true);
    painter.setFont (marks);
    painter.setRenderHint (QPainter::Antialiasing, false);
    painter.setBrush (Qt::NoBrush);
    QVector<QPair<QRect, int>> drawn;
    paintFrameLabels (painter, under, tags, &drawn);
    // a click on a callsign is a click on that station
    for (auto const& d : drawn) m_wbHits.append ({d.first, stations.value (d.second)});
  }
  painter.restore ();
}

// a left click (on a tag: that station) asks for that RF frequency
bool CPlotter::widebandMouseRelease (QMouseEvent * event)
{
  if (event->button () != Qt::LeftButton) return false;
  if (event->y () < waterfallTop ()) return true;   // the ruler: no retuning
  for (auto it = m_wbHits.crbegin (); it != m_wbHits.crend (); ++it) {
    if (it->first.contains (event->pos ())) {
      emit widebandFrequencyClicked (it->second);
      return true;
    }
  }
  int const x = qBound (0, event->x (), wbWidth () - 1);
  emit widebandFrequencyClicked (std::round (wbHzFromX (x)));
  return true;
}
