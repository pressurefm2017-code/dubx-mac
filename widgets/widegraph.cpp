#include "widegraph.h"

#include <algorithm>
#include <QApplication>
#include <QSettings>
#include <QDateTime>
#include <QKeyEvent>
#include <QTranslator>
#include <QEvent>
#include <QTimer>
#include <QScopedValueRollback>
#include <math.h>
#include <QGridLayout>
#include <QLabel>
#include "DubxFlowLayout.hpp"
#include "ui_widegraph.h"
#include "commons.h"
#include "Q65Like.hpp"
#include "Configuration.hpp"
#include "MessageBox.hpp"
#include "SettingsGroup.hpp"
#include "PerformanceTrace.hpp"
#include "moc_widegraph.cpp"

namespace
{
  QString const user_defined_palette_id {QStringLiteral ("User Defined")};

  bool is_legacy_user_palette (QString const& name)
  {
    QDir const translations {":/Translations"};
    for (auto const& catalog : translations.entryList ({"dubx_*.qm"}, QDir::Files))
      {
        QTranslator translator;
        if (translator.load (catalog, translations.path ()))
          {
            auto const label = translator.translate ("WideGraph", "User Defined");
            if (!label.isEmpty () && label == name) return true;
          }
      }
    return false;
  }
}

WideGraph::WideGraph(QSettings * settings, QWidget *parent) :
  QDialog(parent),
  ui(new Ui::WideGraph),
  m_settings (settings),
  m_palettes_path {":/Palettes"},
  m_tr0 {0.0},
  m_n {0},
  m_bHaveTransmitted {false}
{
  PerformanceTrace::Phase construction {"widegraph.construct"};
  ui->setupUi(this);

  setWindowTitle (QApplication::applicationName () + " - " + tr ("Wide Graph"));
  setWindowFlags (Qt::WindowCloseButtonHint | Qt::WindowMinimizeButtonHint);
  setMaximumWidth (MAX_SCREENSIZE);
  setMaximumHeight (880);

  ui->widePlot->setCursor(Qt::CrossCursor);
  ui->widePlot->setMaximumHeight(800);
  ui->widePlot->setCurrent(false);
  ui->cbControls->setCursor(Qt::ArrowCursor);
  ui->widePlot->installEventFilter (this);     // the DUB passband follows the plot's width
  ui->cbBars->setCursor(Qt::ArrowCursor);

  connect(ui->widePlot, SIGNAL(freezeDecode1(int)),this,
          SLOT(wideFreezeDecode(int)));

  connect(ui->widePlot, SIGNAL(setFreq1(int,int)),this,
          SLOT(setFreq2(int,int)));

  connect (ui->widePlot, &CPlotter::jttyDecodeAgainAtSample,
           this, &WideGraph::jttyDecodeAgainAtSample);
  connect (ui->widePlot, &CPlotter::decodeLabelClicked, this, &WideGraph::decodeLabelClicked);
  connect (ui->widePlot, &CPlotter::widebandFrequencyClicked, this, &WideGraph::widebandFrequencyClicked);
  // clicked(), not toggled(): only the operator's own presses are passed on.
  connect (ui->pbWide, &QPushButton::clicked, this, &WideGraph::wideQmapToggled);
  connect (ui->widePlot, &CPlotter::jttyCallClicked, this, [this] (QString const& call, int frequency) {
      emit jttyCallClicked (call, frequency, ui->cbCallTx->isChecked ());
    });

  // labels expire on their own, whether or not anything new is decoded
  auto * callTimer = new QTimer {this};
  callTimer->setInterval (1000);
  connect (callTimer, &QTimer::timeout, this, &WideGraph::refreshJttyCalls);
  callTimer->start ();

  {
    //Restore user's settings
    SettingsGroup g {m_settings, "WideGraph"};
    restoreGeometry (m_settings->value ("geometry", saveGeometry ()).toByteArray ());
    ui->widePlot->setPlotZero(m_settings->value("PlotZero", 0).toInt());
    ui->widePlot->setPlotGain(m_settings->value("PlotGain", 0).toInt());
    ui->widePlot->setPlot2dGain(m_settings->value("Plot2dGain", 0).toInt());
    ui->widePlot->setPlot2dZero(m_settings->value("Plot2dZero", 0).toInt());
    ui->zeroSlider->setValue(ui->widePlot->plotZero());
    ui->gainSlider->setValue(ui->widePlot->plotGain());
    ui->gain2dSlider->setValue(ui->widePlot->plot2dGain());
    ui->zero2dSlider->setValue(ui->widePlot->plot2dZero());
    m_timestamp = 1; int itstamp=m_settings->value("Timestamp",1).toInt();
    QString ststamp=m_settings->value("Timestamp","1").toString();
    if(ststamp == "0" || ststamp == "1" || ststamp == "2") m_timestamp = itstamp;
    ui->timestampComboBox->setCurrentIndex(m_timestamp); ui->widePlot->setTimestamp(m_timestamp);
    m_hq=m_settings->value("HighQuality",true).toBool();
    ui->cbHQ->setChecked(m_hq);
    ui->widePlot->setHighQuality(m_hq);
    // dub39: Auto is the automatic level of DubxAutoLevel.hpp (weak signals, crowded bands, the
    // range of the spectrum).  A profile that had Auto switched off gets it once; after that
    // the box is the operator's again.
    ui->cbAuto->setChecked(m_settings->value("AutoLevel",true).toBool()
                           || !m_settings->value("AutoLevelDub39",false).toBool());
    m_bars=m_settings->value("Bars",true).toBool();
    ui->cbBars->setChecked(m_bars);
    ui->widePlot->setBars(m_bars);
    m_freq=m_settings->value("Freq",true).toBool();
    ui->cbFreq->setChecked(m_freq);
    ui->cbCallTx->setChecked (m_settings->value ("CallClickSetsTx", false).toBool ());
    ui->widePlot->showFreq(m_freq);
    int n = m_settings->value("BinsPerPixel",4).toInt();
    m_bFlatten=m_settings->value("Flatten",true).toBool();
    m_bRef=m_settings->value("UseRef",false).toBool();
    ui->cbFlatten->setChecked(m_bFlatten);
    ui->widePlot->setFlatten(m_bFlatten,m_bRef);
    ui->cbRef->setChecked(m_bRef);
    ui->widePlot->setBreadth(m_settings->value("PlotWidth",1000).toInt());
    ui->bppSpinBox->setValue(n);
    m_userBpp = ui->bppSpinBox->value ();
    m_nsmo=m_settings->value("SmoothYellow",1).toInt();
    ui->smoSpinBox->setValue(m_nsmo);
    m_Percent2DScreen=m_settings->value("Percent2D",30).toInt();
    m_waterfallAvg = m_settings->value("WaterfallAvg",2).toInt();
    ui->waterfallAvgSpinBox->setValue(m_waterfallAvg);
    ui->widePlot->setWaterfallAvg(m_waterfallAvg);
    ui->widePlot->setCurrent(m_settings->value("Current",false).toBool());
    ui->widePlot->setCumulative(m_settings->value("Cumulative",true).toBool());
    ui->widePlot->setLinearAvg(m_settings->value("LinearAvg",false).toBool());
    ui->widePlot->setReference(m_settings->value("Reference",false).toBool());
    ui->widePlot->setQ65_Sync(m_settings->value("Q65_Sync",false).toBool());
    ui->widePlot->setTotalPower(m_settings->value("TotalPower",false).toBool());
    if(ui->widePlot->current()) ui->spec2dComboBox->setCurrentIndex(0);
    if(ui->widePlot->cumulative()) ui->spec2dComboBox->setCurrentIndex(1);
    if(ui->widePlot->linearAvg()) ui->spec2dComboBox->setCurrentIndex(2);
    if(ui->widePlot->Reference()) ui->spec2dComboBox->setCurrentIndex(3);
    if(ui->widePlot->Q65_Sync()) ui->spec2dComboBox->setCurrentIndex(4);
    if(ui->widePlot->TotalPower()) ui->spec2dComboBox->setCurrentIndex(5);
    int nbpp=m_settings->value("BinsPerPixel",4).toInt();
    ui->widePlot->setBinsPerPixel(nbpp);
    ui->sbPercent2dPlot->setValue(m_Percent2DScreen);
    ui->widePlot->setStartFreq(m_settings->value("StartFreq",0).toInt());
    ui->fStartSpinBox->setValue(ui->widePlot->startFreq());
    m_waterfallPalette=m_settings->value("WaterfallPalette","DUBX").toString();   // (new settings only)
    m_userPalette = WFPalette {m_settings->value("UserPalette").value<WFPalette::Colours> ()};
    ui->controls_widget->setVisible(!m_settings->value("HideControls",false).toBool());
    ui->cbControls->setChecked(!m_settings->value("HideControls",false).toBool());
  }

  for (QString const& file:
         m_palettes_path.entryList(QDir::NoDotAndDotDot |
                                   QDir::System | QDir::Hidden |
                                   QDir::AllDirs | QDir::Files,
                                   QDir::DirsFirst)) {
    QString t=file.mid(0,file.length()-4);
    ui->paletteComboBox->addItem(t, t);
  }
  ui->paletteComboBox->addItem (tr ("User Defined"), user_defined_palette_id);
  auto index = ui->paletteComboBox->findData (m_waterfallPalette);
  if (index < 0 && (m_waterfallPalette == tr ("User Defined")
                    || is_legacy_user_palette (m_waterfallPalette)))
    {
      // Legacy settings can identify the custom palette by any bundled translation.
      m_waterfallPalette = user_defined_palette_id;
      index = ui->paletteComboBox->findData (m_waterfallPalette);
    }
  if (index >= 0) ui->paletteComboBox->setCurrentIndex (index);
  readPalette ();
}

WideGraph::~WideGraph ()
{
}

void WideGraph::closeEvent (QCloseEvent * e)
{
  saveSettings ();
  QDialog::closeEvent (e);
}

void WideGraph::saveSettings()                                           //saveSettings
{
  SettingsGroup g {m_settings, "WideGraph"};
  if (!m_embedded) m_settings->setValue ("geometry", saveGeometry ());
  m_settings->setValue ("PlotZero", ui->widePlot->plotZero());
  m_settings->setValue ("PlotGain", ui->widePlot->plotGain());
  m_settings->setValue ("Plot2dGain", ui->widePlot->plot2dGain());
  m_settings->setValue ("Plot2dZero", ui->widePlot->plot2dZero());
  m_settings->setValue ("PlotWidth", ui->widePlot->plotWidth ());
  // the operator's own value: what the program sets for a narrow plot or for DUB is not kept
  m_settings->setValue ("BinsPerPixel", m_userBpp > 0 ? m_userBpp : ui->bppSpinBox->value ());
  m_settings->setValue ("SmoothYellow", ui->smoSpinBox->value ());
  m_settings->setValue ("Percent2D",m_Percent2DScreen);
  m_settings->setValue ("WaterfallAvg", ui->waterfallAvgSpinBox->value ());
  m_settings->setValue ("Current", ui->widePlot->current());
  m_settings->setValue ("Cumulative", ui->widePlot->cumulative());
  m_settings->setValue ("LinearAvg", ui->widePlot->linearAvg());
  m_settings->setValue ("Reference", ui->widePlot->Reference());
  m_settings->setValue ("Q65_Sync", ui->widePlot->Q65_Sync());
  m_settings->setValue ("TotalPower", ui->widePlot->TotalPower());
  m_settings->setValue ("StartFreq", ui->widePlot->startFreq ());
  m_settings->setValue ("WaterfallPalette", m_waterfallPalette);
  m_settings->setValue ("UserPalette", QVariant::fromValue (m_userPalette.colours ()));
  m_settings->setValue("Flatten",m_bFlatten);
  m_settings->setValue("UseRef",m_bRef);
  m_settings->setValue ("HideControls", ui->controls_widget->isHidden ());
  m_settings->setValue ("Timestamp",m_timestamp);
  m_settings->setValue ("Bars", m_bars);
  m_settings->setValue ("HighQuality", m_hq);
  m_settings->setValue ("AutoLevel", ui->cbAuto->isChecked ());
  m_settings->setValue ("AutoLevelDub39", true);
  m_settings->setValue ("Freq", m_freq);
  m_settings->setValue ("CallClickSetsTx", ui->cbCallTx->isChecked ());
}

void WideGraph::drawRed(int ia, int ib)
{
  ui->widePlot->drawRed(ia,ib,m_swide);
}

void WideGraph::dataSink2(float s[], float df3, int ihsym, int ndiskdata, float pdB)  //dataSink2
{
  static float splot[NSMAX];
  int nbpp = ui->widePlot->binsPerPixel();

  if(ui->widePlot->TotalPower()) ui->widePlot->drawTotalPower(pdB);
//Average spectra over specified number, m_waterfallAvg
  if (m_n==0) {
    for (int i=0; i<NSMAX; i++)
      splot[i]=s[i];
  } else {
    for (int i=0; i<NSMAX; i++)
      splot[i] += s[i];
  }
  m_n++;

  if (m_n>=m_waterfallAvg) {
    for (int i=0; i<NSMAX; i++)
        splot[i] /= m_n;        //Normalize the average
    m_n=0;
    int i=int(ui->widePlot->startFreq()/df3 + 0.5);
    int jz=5000.0/(nbpp*df3);
		if(jz>MAX_SCREENSIZE) jz=MAX_SCREENSIZE;
    m_jz=jz;
    for (int j=0; j<jz; j++) {
      float ss=0.0;
      float smax=0;
      for (int k=0; (k<nbpp && i<NSMAX-1); k++) {
        float sp=splot[i++];
        ss += sp;
        smax=qMax(smax,sp);
      }
//      m_swide[j]=nbpp*smax;
      m_swide[j]=nbpp*ss;
      if (m_hq && nbpp > 1) {
        // High quality: a pixel that covers several FFT bins shows half their mean and half their
        // peak.  The peak is divided by what noise alone gives for the largest of nbpp bins
        // (1 + 1/2 + ... + 1/nbpp), so the noise floor keeps its brightness while a narrow tone,
        // which the mean dilutes by a factor nbpp, keeps most of its own.
        float h = 0.0f;
        for (int k = 1; k <= nbpp; ++k) h += 1.0f / k;
        m_swide[j] = nbpp * (0.5f * ss + 0.5f * nbpp * smax / h);
      }
    }

// Time according to this computer
    qint64 ms = QDateTime::currentMSecsSinceEpoch() % 86400000;
    double tr = fmod(0.001*ms,m_TRperiod);
    if((ndiskdata && ihsym <= m_waterfallAvg) || (!ndiskdata && (tr<m_tr0))) {
      float flagValue=1.0e30;
      if(m_bHaveTransmitted) flagValue=2.0e30;
      for(int i=0; i<MAX_SCREENSIZE; i++) {
        m_swide[i] = flagValue;
      }
      for(int i=0; i<NSMAX; i++) {
        splot[i] = flagValue;
      }
      m_bHaveTransmitted=false;
    }
    bool const boundary = (ndiskdata && ihsym <= m_waterfallAvg) || (!ndiskdata && (tr<m_tr0));
    m_tr0=tr;
    // what time this row belongs to, for the DUB tone marks
    double const half = 0.5 * m_nsps / 12000.0;
    ui->widePlot->noteRow (ndiskdata ? ihsym * half : tr, m_waterfallAvg * half, boundary, ndiskdata);
    ui->widePlot->draw(m_swide,true,false);
    if (ui->widePlot->autoLevel ()) {         // the sliders show what Auto has chosen
      QSignalBlocker b1 {ui->gainSlider}, b2 {ui->zeroSlider}, b3 {ui->zero2dSlider}, b4 {ui->gain2dSlider};
      ui->gain2dSlider->setValue (ui->widePlot->plot2dGain ());
      ui->gainSlider->setValue (ui->widePlot->plotGain ());
      ui->zeroSlider->setValue (ui->widePlot->plotZero ());
      ui->zero2dSlider->setValue (ui->widePlot->plot2dZero ());
    }
  }
}

// Auto: the plotter sets gain and zero of the waterfall and the zero of the 2-D panel from the
// noise itself (CPlotter::draw); the three sliders follow and cannot be moved.  Unticked, the
// sliders are the operator's again, starting from where Auto left them.
void WideGraph::on_cbAuto_toggled(bool b)
{
  ui->widePlot->setAutoLevel (b);
  ui->gainSlider->setEnabled (!b);
  ui->zeroSlider->setEnabled (!b);
  ui->zero2dSlider->setEnabled (!b);
  ui->gain2dSlider->setEnabled (!b);
}

void WideGraph::on_bppSpinBox_valueChanged(int n)                            //bpp
{
  ui->widePlot->setBinsPerPixel(n);
  if (!m_fitting) m_userBpp = n;
}

void WideGraph::jttyDataSink (JttySpectrumFrame const& frame)
{
  if (m_jttyLastRow.reception &&
      (m_jttyLastRow.reception != frame.row.reception ||
       m_jttyLastRow.endSample != frame.row.beginSample)) {
    jttyReceptionEnded ();
  }
  ui->widePlot->setJttySpectrum (frame.cumulative, frame.linearAverage);
  if (ui->widePlot->TotalPower ()) ui->widePlot->drawTotalPower (frame.powerDb);
  if (!m_jttySpectrumCount) m_jttyAverageRow = frame.row;
  m_jttyAverageRow.endSample = frame.row.endSample;
  m_jttyAverageRow.utcEndMs = frame.row.utcEndMs;
  m_jttyLastRow = frame.row;
  for (int i = 0; i < JttySpectrumFrame::BinCount; ++i) m_jttySpectrumSum[i] += frame.bins[i];
  if (++m_jttySpectrumCount >= std::max (1, m_waterfallAvg)) drawJttyAverage ();
}

void WideGraph::drawJttyAverage ()
{
  if (!m_jttySpectrumCount) return;
  int const nbpp = ui->widePlot->binsPerPixel ();
  int bin = int (ui->widePlot->startFreq () / JttySpectrumFrame::BinWidth + 0.5);
  m_jz = std::min (MAX_SCREENSIZE, int (5000.0f / (nbpp * JttySpectrumFrame::BinWidth)));
  std::fill (std::begin (m_swide), std::end (m_swide), 0);
  for (int pixel = 0; pixel < m_jz; ++pixel) {
    double sum = 0;
    for (int k = 0; k < nbpp; ++k, ++bin) {
      if (bin >= 0 && bin < JttySpectrumFrame::BinCount - 1) sum += m_jttySpectrumSum[bin];
    }
    m_swide[pixel] = nbpp * sum / m_jttySpectrumCount;
  }
  ui->widePlot->setJttyRow (m_jttyAverageRow);
  ui->widePlot->draw (m_swide, true, false);
  m_jttySpectrumCount = 0;
  m_jttySpectrumSum.fill (0);
}

void WideGraph::jttyReceptionEnded ()
{
  drawJttyAverage ();
  if (m_jttyLastRow.reception) {
    auto gap = m_jttyLastRow;
    gap.beginSample = gap.endSample;
    gap.gap = true;
    std::fill (std::begin (m_swide), std::end (m_swide), 1.0e30f);
    ui->widePlot->setJttyRow (gap);
    ui->widePlot->draw (m_swide, true, false);
  }
  m_jttyLastRow = {};
}

void WideGraph::on_waterfallAvgSpinBox_valueChanged(int n)                  //Navg
{
  if (m_mode == "JTTY") drawJttyAverage ();
  m_waterfallAvg = n;
  ui->widePlot->setWaterfallAvg(n);
}

void WideGraph::keyPressEvent(QKeyEvent *e)                                 //F11, F12
{  
  switch(e->key())
  {
  int n;
  case Qt::Key_F11:
    n=11;
    if(e->modifiers() & Qt::ControlModifier) n+=100;
    emit f11f12(n);
    break;
  case Qt::Key_F12:
    n=12;
    if(e->modifiers() & Qt::ControlModifier) n+=100;
    emit f11f12(n);
    break;
  case Qt::Key_Escape:
    if (m_embedded)
      {
        e->ignore ();           // inside the main window Esc must not close the waterfall
        break;
      }
    QDialog::keyPressEvent (e);
    break;
  default:
    QDialog::keyPressEvent (e);
  }
}

void WideGraph::setRxFreq(int n)                                           //setRxFreq
{
  ui->widePlot->setRxFreq(n);
  if(!isQ65Like(m_mode)) ui->widePlot->draw(m_swide,false,false);
}

int WideGraph::rxFreq()                                                   //rxFreq
{
  return ui->widePlot->rxFreq();
}

int WideGraph::nStartFreq()                                             //nStartFreq
{
  return ui->widePlot->startFreq();
}

void WideGraph::wideFreezeDecode(int n)                              //wideFreezeDecode
{
  emit freezeDecode2(n);
}

int WideGraph::Fmax()                                              //Fmax
{
  return std::min(5000,ui->widePlot->Fmax());
}

int WideGraph::fSpan()
{
  return ui->widePlot->fSpan ();
}

#if defined (WSJT_ENABLE_LIVE_AUDIO_TEST)
void WideGraph::setFrequencyScale(int startFrequency, int binsPerPixel, int plotWidth)
{
  ui->widePlot->setFixedWidth(plotWidth);
  ui->widePlot->setStartFreq(startFrequency);
  ui->widePlot->setBinsPerPixel(binsPerPixel);
  ui->fStartSpinBox->setValue(startFrequency);
  ui->bppSpinBox->setValue(binsPerPixel);
}
#endif

void WideGraph::setDecodeLabels (QVector<DecodeLabel> const& labels)
{
  ui->widePlot->setDecodeLabels (labels);
}

void WideGraph::markDubFrame (qint64 periodStartMs, bool fromDisk, double startSeconds, double symbolSeconds,
                             double toneZeroHz, double toneSpacingHz, QVector<int> const& tones,
                             QVector<bool> const& pilot, QString const& label,
                             double driftHzPerSecond, double driftHzPerSecond2)
{
  ui->widePlot->markDubFrame (periodStartMs, fromDisk, startSeconds, symbolSeconds, toneZeroHz, toneSpacingHz,
                              tones, pilot, label, driftHzPerSecond, driftHzPerSecond2);
}

// The waterfall set up for the DUB profile in use (called when the period or the letter changes):
//   Bins/Pixel  the smallest that still shows the whole passband, from Start to 2700 Hz, in
//               the window as it is - the finest frequency detail without scrolling;
//   N Avg       rows about 0.4 of a symbol long (never shorter than one spectrum, 0.29 s), so
//               that every tone is a block of its own: 1 at 15 and 30 s, 2 at 60 s, 5 at 120 s.
// The operator can still change either; the next change of profile sets them again.
void WideGraph::setDubPreset (double symbolSeconds)
{
  if (m_mode != "DUB" || symbolSeconds <= 0.0 || m_nsps <= 0) return;
  int const navg = qBound (1, qRound (0.4 * symbolSeconds / (0.5 * m_nsps / 12000.0)), ui->waterfallAvgSpinBox->maximum ());
  if (navg != ui->waterfallAvgSpinBox->value ()) ui->waterfallAvgSpinBox->setValue (navg);
  fitDubBand ();
}

// Bins/Pixel of the DUB preset for the plot as wide as it is now.  The waterfall inside the
// main window changes its width with the window and with the layout: the whole passband stays
// in sight at any size (and is not cut off at the right when the window is made smaller).
void WideGraph::fitDubBand ()
{
  if (m_mode != "DUB" || ui->widePlot->widebandMode ()) return;
  int const width = ui->widePlot->plotWidth ();
  int const bpp0 = ui->widePlot->binsPerPixel ();
  int const start = ui->widePlot->startFreq ();
  if (width < 100 || bpp0 < 1 || ui->widePlot->fSpan () <= 0.f) return;
  double const binHz = double (ui->widePlot->fSpan ()) / (double (width) * bpp0);
  int const bpp = qBound (1, int (std::ceil ((2700.0 - start) / (width * binHz))), ui->bppSpinBox->maximum ());
  if (bpp != bpp0)
    {
      QScopedValueRollback<bool> guard {m_fitting, true};
      ui->bppSpinBox->setValue (bpp);
    }
}

// Bins/Pixel for the mode in force and the plot as wide as it is now.
//   DUB     the preset: the whole passband, Start to 2700 Hz, as fine as the width allows.
//   others  the operator's own value.  Inside the main window the width of the waterfall
//           follows the window and the layout, and its right edge is the upper limit of what
//           is decoded: there the value is never so small that the waterfall ends under
//           2700 Hz (a small window must not cut the decoded range), and never so large that
//           the waterfall is wider than the spectrum has data (no empty strip at the right).
//           The operator's value itself is kept, and comes back when the plot has the room.
void WideGraph::fitBand ()
{
  if (ui->widePlot->widebandMode ()) return;
  if (m_mode == "DUB")
    {
      fitDubBand ();
      return;
    }
  if (m_userBpp < 1) return;
  int bpp = m_userBpp;
  int const width = ui->widePlot->plotWidth ();
  int const bpp0 = ui->widePlot->binsPerPixel ();
  int const start = ui->widePlot->startFreq ();
  if (m_embedded && width >= 100 && bpp0 >= 1 && ui->widePlot->fSpan () > 0.f)
    {
      double const binHz = double (ui->widePlot->fSpan ()) / (double (width) * bpp0);
      // these modes listen in a range of their own, or do not decode from this spectrum
      bool const ownRange = m_mode == "WSPR" || m_mode == "FST4W" || m_mode == "Echo"
        || m_mode == "FreqCal" || m_mode == "MSK144" || m_mode == "JTTY";
      int const least = ownRange || start >= 2700 ? 1
        : int (std::ceil ((2700.0 - start) / (width * binHz)));
      int const most = qMax (least, int (std::floor ((5000.0 - start) / (width * binHz))));
      bpp = qBound (least, bpp, qMax (1, most));
    }
  bpp = qBound (ui->bppSpinBox->minimum (), bpp, ui->bppSpinBox->maximum ());
  if (bpp != ui->bppSpinBox->value ())
    {
      QScopedValueRollback<bool> guard {m_fitting, true};
      ui->bppSpinBox->setValue (bpp);
    }
}

bool WideGraph::eventFilter (QObject * object, QEvent * event)
{
  if (object == ui->widePlot && event->type () == QEvent::Resize && m_embedded && !m_fitQueued)
    {
      // once, after the layout has settled
      m_fitQueued = true;
      QTimer::singleShot (0, this, [this] {m_fitQueued = false; if (m_embedded) fitBand ();});
    }
  return QDialog::eventFilter (object, event);
}

void WideGraph::setDubMarks (bool on)
{
  ui->widePlot->setDubMarks (on);
}

void WideGraph::setPeriod(double trperiod, int nsps)                  //SetPeriod
{
  m_TRperiod=trperiod;
  m_nsps=nsps;
  ui->widePlot->setNsps(trperiod, nsps);
}

void WideGraph::setTxFreq(int n)                                   //setTxFreq
{
  emit setXIT2(n);
  ui->widePlot->setTxFreq(n);
}

void WideGraph::jttyCallUpdate (qint64 messageId, QString const& text, float frequency,
                                bool growing, QString const& myCall)
{
  if (m_mode != "JTTY") return;
  if (m_jttyCalls.update (messageId, text, frequency, growing, myCall,
                          QDateTime::currentMSecsSinceEpoch ())) {
    refreshJttyCalls ();
  }
}

void WideGraph::clearJttyCalls ()
{
  m_jttyCalls.clear ();
  ui->widePlot->setCallLabels ({});
}

void WideGraph::refreshJttyCalls ()
{
  ui->widePlot->setCallLabels (m_mode == "JTTY"
                               ? m_jttyCalls.labels (QDateTime::currentMSecsSinceEpoch ())
                               : QVector<WaterfallCalls::Label> {});
}

void WideGraph::setMode(QString mode)                              //setMode
{
  if (m_mode == "JTTY" && mode != m_mode) {
    jttyReceptionEnded ();
    clearJttyCalls ();
  }
  m_mode=mode;
  ui->cbCallTx->setVisible(m_mode == "JTTY");    // only used by the JTTY call labels
  ui->labTime->setVisible(!m_mode.startsWith("FST4"));
  ui->timestampComboBox->setVisible(!m_mode.startsWith("FST4"));
  ui->widePlot->setMode(mode);
  fitBand ();
  ui->widePlot->DrawOverlay();
  ui->widePlot->update();
}

void WideGraph::setSubMode(int n)                                  //setSubMode
{
  m_nSubMode=n;
  ui->widePlot->setSubMode(n);
  ui->widePlot->DrawOverlay();
  ui->widePlot->update();
}

void WideGraph::on_spec2dComboBox_currentIndexChanged(int index)
{
  ui->widePlot->setCurrent(false);
  ui->widePlot->setCumulative(false);
  ui->widePlot->setLinearAvg(false);
  ui->widePlot->setReference(false);
  ui->widePlot->setQ65_Sync(false);
  ui->widePlot->setTotalPower(false);
  ui->smoSpinBox->setEnabled(false);
  switch (index)
    {
    case 0:                     // Current
      ui->widePlot->setCurrent(true);
      break;
    case 1:                     // Cumulative
      ui->widePlot->setCumulative(true);
      break;
    case 2:                     // Linear Avg
      ui->widePlot->setLinearAvg(true);
      ui->smoSpinBox->setEnabled(true);
      break;
    case 3:                     // Reference
      ui->widePlot->setReference(true);
      break;
    case 4:
      ui->widePlot->setQ65_Sync(true);
      break;
    case 5:
      ui->widePlot->setTotalPower(true);
      break;
    }
  replot();
}

void WideGraph::setFreq2(int rxFreq, int txFreq)                  //setFreq2
{
  emit setFreq3(rxFreq,txFreq);
}

void WideGraph::setDialFreq(double d)                             //setDialFreq
{
  ui->widePlot->setDialFreq(d);
}

void WideGraph::setRxBand (QString const& band)
{
  if (band != m_rxBand) clearJttyCalls ();       // labels of the old band are not valid
  m_rxBand = band;
  ui->widePlot->setRxBand(band);
}


void WideGraph::on_fStartSpinBox_valueChanged(int n)             //fStart
{
  ui->widePlot->setStartFreq(n);
  if (m_embedded && !m_fitQueued)
    {
      m_fitQueued = true;
      QTimer::singleShot (0, this, [this] {m_fitQueued = false; if (m_embedded) fitBand ();});
    }
}

void WideGraph::readPalette ()                                   //readPalette
{
  try
    {
      if (user_defined_palette_id == m_waterfallPalette)
        {
          ui->widePlot->setColours (WFPalette {m_userPalette}.interpolate ());
        }
      else
        {
          ui->widePlot->setColours (WFPalette {m_palettes_path.absoluteFilePath (m_waterfallPalette + ".pal")}.interpolate());
        }
    }
  catch (std::exception const& e)
    {
      MessageBox::warning_message (this, tr ("Read Palette"), e.what ());
    }
}

void WideGraph::on_paletteComboBox_activated (int index)    //palette selector
{
  m_waterfallPalette = ui->paletteComboBox->itemData (index).toString ();
  readPalette();
  replot();
}

void WideGraph::on_cbFlatten_toggled(bool b)                          //Flatten On/Off
{
  m_bFlatten=b;
  if(m_bRef and m_bFlatten) {
    m_bRef=false;
    ui->cbRef->setChecked(false);
  }
  ui->widePlot->setFlatten(m_bFlatten,m_bRef);
}

void WideGraph::on_cbRef_toggled(bool b)
{
  m_bRef=b;
  if(m_bRef and m_bFlatten) {
    m_bFlatten=false;
    ui->cbFlatten->setChecked(false);
  }
  ui->widePlot->setFlatten(m_bFlatten,m_bRef);
}

void WideGraph::on_cbControls_toggled(bool b)
{
  ui->controls_widget->setVisible(b);
}

void WideGraph::on_timestampComboBox_currentIndexChanged(int n)
{
  m_timestamp = n;
  ui->widePlot->setTimestamp(n);
}

void WideGraph::on_cbBars_toggled(bool b)
{
  m_bars = b;
  ui->widePlot->setBars(m_bars);
}

void WideGraph::on_cbHQ_toggled(bool b)
{
  m_hq = b;
  ui->widePlot->setHighQuality(m_hq);
}

void WideGraph::on_cbFreq_toggled(bool b)
{
  m_freq = b;
  ui->widePlot->showFreq(m_freq);
}

void WideGraph::on_adjust_palette_push_button_clicked (bool)   //Adjust Palette
{
  try
    {
      if (m_userPalette.design ())
        {
          m_waterfallPalette = user_defined_palette_id;
          ui->paletteComboBox->setCurrentIndex (ui->paletteComboBox->findData (m_waterfallPalette));
          readPalette ();
        }
    }
  catch (std::exception const& e)
    {
      MessageBox::warning_message (this, tr ("Read Palette"), e.what ());
    }
}

bool WideGraph::flatten()                                              //Flatten
{
  return m_bFlatten;
}

bool WideGraph::useRef()                                              //Flatten
{
  return m_bRef;
}

void WideGraph::setReferenceSpectrumAvailable(bool available)
{
  if(!available) {
    m_bRef=false;
    ui->cbRef->setChecked(false);
    ui->widePlot->setFlatten(m_bFlatten,m_bRef);
  }
  ui->cbRef->setEnabled(available);
}

void WideGraph::clearReferenceSpectrum(bool reference_spectrum_available)
{
  m_bRef=false;
  ui->cbRef->setChecked(false);
  ui->widePlot->setFlatten(m_bFlatten,m_bRef);
  setReferenceSpectrumAvailable(reference_spectrum_available);
  m_n=0;
}

void WideGraph::replot()
{
  if(ui->widePlot->scaleOK()) {
    ui->widePlot->replot();
    ui->widePlot->draw(m_swide,false,false);
  }
}

void WideGraph::on_gainSlider_valueChanged(int value)                 //Gain
{
  ui->widePlot->setPlotGain(value);
  replot();
}

void WideGraph::on_zeroSlider_valueChanged(int value)                 //Zero
{
  ui->widePlot->setPlotZero(value);
  replot();
}

void WideGraph::on_gain2dSlider_valueChanged(int value)               //Gain2
{
  ui->widePlot->setPlot2dGain(value);
  if(ui->widePlot->TotalPower()) return;
  if(ui->widePlot->scaleOK ()) {
    ui->widePlot->draw(m_swide,false,false);
    if(isQ65Like(m_mode)) ui->widePlot->draw(m_swide,false,true);
  }
}

void WideGraph::on_zero2dSlider_valueChanged(int value)               //Zero2
{
  ui->widePlot->setPlot2dZero(value);
  if(ui->widePlot->TotalPower()) return;
  if(ui->widePlot->scaleOK ()) {
    ui->widePlot->draw(m_swide,false,false);
    if(isQ65Like(m_mode)) ui->widePlot->draw(m_swide,false,true);
  }
}

void WideGraph::setSuperFox(bool b)
{
  ui->widePlot->setSuperFox(b);
}

void WideGraph::setSuperHound(bool b)
{
  ui->widePlot->setSuperHound(b);
}

void WideGraph::setTol(int n)                                         //setTol
{
  ui->widePlot->setTol(n);
  ui->widePlot->DrawOverlay();
  ui->widePlot->update();
}

void WideGraph::setFST4_FreqRange(int fLow,int fHigh)
{
  ui->widePlot->setFST4_FreqRange(fLow,fHigh);
}

void WideGraph::setSingleDecode(bool b)
{
  ui->widePlot->setSingleDecode(b);
}

void WideGraph::on_smoSpinBox_valueChanged(int n)
{
  m_nsmo=n;
}

int WideGraph::smoothYellow()
{
  return m_nsmo;
}

void WideGraph::setWSPRtransmitted()
{
  m_bHaveTransmitted=true;
}

void WideGraph::setVHF(bool bVHF)
{
  ui->widePlot->setVHF(bVHF);
}

void WideGraph::on_sbPercent2dPlot_valueChanged(int n)
{
  m_Percent2DScreen=n;
  ui->widePlot->SetPercent2DScreen(n);
}

void WideGraph::setRedFile(QString fRed)
{
  ui->widePlot->setRedFile(fRed);
}

void WideGraph::setDiskUTC(int nutc)
{
  ui->widePlot->setDiskUTC(nutc);
}

void WideGraph::setEmbedded (bool on)
{
  if (on == m_embedded) return;
  if (on)
    {
      {
        SettingsGroup g {m_settings, "WideGraph"};
        if (isWindow ()) m_settings->setValue ("geometry", saveGeometry ());
      }
      m_embedded = true;
      setMaximumHeight (QWIDGETSIZE_MAX);
      groupControls ();
      setWindowFlags (Qt::Widget);
    }
  else
    {
      m_embedded = false;
      setParent (nullptr);
      setWindowFlags (Qt::WindowCloseButtonHint | Qt::WindowMinimizeButtonHint);
      setMaximumHeight (880);
      SettingsGroup g {m_settings, "WideGraph"};
      restoreGeometry (m_settings->value ("geometry", saveGeometry ()).toByteArray ());
    }
}

void WideGraph::setHeaderWidget (QWidget * header)
{
  if (m_header == header) return;
  if (m_header)
    {
      ui->verticalLayout->removeWidget (m_header);
      m_header->hide ();
      m_header->setParent (nullptr);
    }
  m_header = header;
  if (m_header)
    {
      bool const shown = !m_header->isHidden ();
      m_header->setParent (this);
      ui->verticalLayout->insertWidget (0, m_header);
      m_header->setVisible (shown);
    }
}

void WideGraph::setDarkStyle(bool b)
{
  ui->widePlot->setDarkStyle(b);
}

bool WideGraph::wideQmap() const
{
  return ui->pbWide->isChecked();
}

void WideGraph::setWideQmap(bool b)
{
  ui->pbWide->setChecked(b);
}

void WideGraph::restartTotalPower()
{
  ui->widePlot->restartTotalPower();
}

bool WideGraph::widebandMode () const
{
  return ui->widePlot->widebandMode ();
}

void WideGraph::setWidebandMode (bool on, double rfCentreHz)
{
  // the span is the receiver's: the audio start frequency and Bins/Pixel do not apply
  ui->fStartSpinBox->setEnabled (!on);
  ui->bppSpinBox->setEnabled (!on);
  ui->widePlot->setWidebandMode (on, rfCentreHz);
}

void WideGraph::setWidebandRow (QVector<float> const& bins, double fStartHz, double binHz)
{
  ui->widePlot->setWidebandRow (bins, fStartHz, binHz);
}

void WideGraph::setWidebandLabels (QVector<WidebandLabel> const& labels)
{
  ui->widePlot->setWidebandLabels (labels);
}

void WideGraph::groupControls ()
{
  if (m_groupedControls) return;
  m_groupedControls = true;
  auto * controls = ui->controls_widget;
  // the designer grid goes (its separators and spacers with it); every control stays,
  // with its name, in a titled group
  delete controls->layout ();
  ui->line->hide ();
  ui->line_2->hide ();
  ui->labPalette->hide ();                    // the group's title says it
  ui->adjust_palette_push_button->setMaximumWidth (QWIDGETSIZE_MAX);
  for (auto * slider : {ui->gainSlider, ui->zeroSlider, ui->gain2dSlider, ui->zero2dSlider})
    {
      slider->setMinimumWidth (70);
      slider->setMaximumWidth (180);
    }
  ui->bppSpinBox->setMinimumWidth (0);
  ui->sbPercent2dPlot->setMinimumWidth (0);

  // the box that shows and hides the controls leaves the corner of the frequency ruler (a bare
  // 18 px box there, over the ruler's first numbers) for a strip of its own between the plot
  // and the controls it opens, with its name beside it
  auto * bar = new QWidget {this};
  bar->setObjectName ("wfControlsBar");
  auto * barLayout = new QHBoxLayout {bar};
  barLayout->setContentsMargins (8, 2, 8, 2);
  barLayout->setSpacing (8);
  ui->cbControls->setParent (bar);
  ui->cbControls->setMaximumWidth (QWIDGETSIZE_MAX);
  ui->cbControls->setMinimumHeight (24);
  ui->cbControls->setText (QCoreApplication::translate ("DubxShell", "Waterfall controls"));
  ui->cbControls->setToolTip (QCoreApplication::translate ("DubxShell", "Show the waterfall's settings under the plot"));
  ui->cbControls->setCursor (Qt::PointingHandCursor);
  barLayout->addWidget (ui->cbControls);
  barLayout->addStretch (1);
  ui->verticalLayout->insertWidget (ui->verticalLayout->indexOf (controls), bar);

  auto * flow = new DubxFlowLayout {controls, 14, 4};
  flow->setContentsMargins (6, 2, 6, 2);
  flow->setFill (true);
  auto group = [&] (QString const& title, char const * name) {
    auto * box = new QWidget {controls};
    box->setObjectName (name);
    auto * column = new QVBoxLayout {box};
    column->setContentsMargins (0, 0, 0, 0);
    column->setSpacing (2);
    auto * caption = new QLabel {title, box};
    caption->setProperty ("dubxRole", "caption");
    column->addWidget (caption);
    auto * grid = new QGridLayout;
    grid->setContentsMargins (0, 0, 0, 0);
    grid->setHorizontalSpacing (8);
    grid->setVerticalSpacing (4);
    column->addLayout (grid);
    column->addStretch (1);
    flow->addWidget (box);
    return grid;
  };

  auto * view = group (tr ("View"), "wfGroupView");
  view->addWidget (ui->cbBars, 0, 0);
  view->addWidget (ui->cbFreq, 0, 1);
  view->addWidget (ui->cbHQ, 0, 2);
  view->addWidget (ui->cbAuto, 1, 0);
  view->addWidget (ui->cbCallTx, 1, 1);
  view->addWidget (ui->pbWide, 1, 2);
  view->setColumnStretch (3, 1);              // the boxes stay together at the left

  auto * scale = group (tr ("Scale"), "wfGroupScale");
  auto * stamp = new QHBoxLayout;
  stamp->setSpacing (6);
  stamp->addWidget (ui->labTime);
  stamp->addWidget (ui->timestampComboBox, 1);
  scale->addWidget (ui->bppSpinBox, 0, 0);
  scale->addWidget (ui->fStartSpinBox, 0, 1);
  scale->addLayout (stamp, 1, 0);
  scale->addWidget (ui->waterfallAvgSpinBox, 1, 1);

  ui->paletteComboBox->setSizeAdjustPolicy (QComboBox::AdjustToMinimumContentsLengthWithIcon);
  ui->paletteComboBox->setMinimumContentsLength (8);
  auto * palette = group (tr ("Palette"), "wfGroupPalette");
  palette->addWidget (ui->paletteComboBox, 0, 0);
  palette->addWidget (ui->adjust_palette_push_button, 1, 0);

  auto * spectrum = group (tr ("Spectrum"), "wfGroupSpectrum");
  spectrum->addWidget (ui->cbFlatten, 0, 0);
  spectrum->addWidget (ui->cbRef, 0, 1);
  spectrum->addWidget (ui->sbPercent2dPlot, 0, 2);
  spectrum->addWidget (ui->spec2dComboBox, 1, 0, 1, 2);
  spectrum->addWidget (ui->smoSpinBox, 1, 2);

  // gain and zero of the waterfall (upper row) and of the spectrum (lower row)
  auto * levels = group (tr ("Gain and zero"), "wfGroupLevels");
  auto rowLabel = [controls] (QString const& text, QWidget * buddy) {
    auto * label = new QLabel {text, controls};
    label->setBuddy (buddy);
    return label;
  };
  levels->addWidget (rowLabel (tr ("Waterfall"), ui->gainSlider), 0, 0);
  levels->addWidget (ui->gainSlider, 0, 1);
  levels->addWidget (ui->zeroSlider, 0, 2);
  levels->addWidget (rowLabel (tr ("Spectrum"), ui->gain2dSlider), 1, 0);
  levels->addWidget (ui->gain2dSlider, 1, 1);
  levels->addWidget (ui->zero2dSlider, 1, 2);
  levels->setColumnStretch (1, 1);
  levels->setColumnStretch (2, 1);

  controls->setSizePolicy (QSizePolicy::Preferred, QSizePolicy::Fixed);
  DubxFlowLayout::track (controls);
}

void WideGraph::setWidebandStatus (QString const& text)
{
  ui->widePlot->setWidebandStatus (text);
}
