// -*- Mode: C++ -*-
#ifndef WIDEGRAPH_H_
#define WIDEGRAPH_H_

#include <QDialog>
#include <QPointer>
#include <QScopedPointer>
#include <QDir>
#include <QHash>
#include <QVector>
#include <QVariant>
#include "DecodeLabel.hpp"
#include "WFPalette.hpp"
#include "JttySpectrum.hpp"
#include "WaterfallCalls.hpp"
#include "WidebandLabel.hpp"

#define MAX_SCREENSIZE 2048

namespace Ui {
  class WideGraph;
}

class QSettings;
class Configuration;

class WideGraph : public QDialog
{
  Q_OBJECT

public:
  explicit WideGraph(QSettings *, QWidget *parent = 0);
  ~WideGraph ();

  void   dataSink2(float s[], float df3, int ihsym, int ndiskdata, float pdB);
  void   jttyDataSink (JttySpectrumFrame const& frame);
  void   jttyReceptionEnded ();
  // Callsign labels on the waterfall (JTTY): fed with every live decode update.
  void   jttyCallUpdate (qint64 messageId, QString const& text, float frequency,
                         bool growing, QString const& myCall);
  void   clearJttyCalls ();
  void   setRxFreq(int n);
  int    rxFreq();
  int    nStartFreq();
  int    Fmax();
  int    fSpan();
#if defined (WSJT_ENABLE_LIVE_AUDIO_TEST)
  void   setFrequencyScale(int startFrequency, int binsPerPixel, int plotWidth);
#endif
  void   saveSettings();
  void   setFsample(int n);
  void   setPeriod(double trperiod, int nsps);
  // DUB: outline the tones of a decoded frame on the waterfall (CPlotter::markDubFrame)
  void   markDubFrame (qint64 periodStartMs, bool fromDisk, double startSeconds, double symbolSeconds,
                       double toneZeroHz, double toneSpacingHz, QVector<int> const& tones,
                       QVector<bool> const& pilot, QString const& label,
                       double driftHzPerSecond, double driftHzPerSecond2);
  void   setDubMarks (bool on);
  void   setDecodeLabels (QVector<DecodeLabel> const&);   // View > Callsigns on waterfall
  void   setDubPreset (double symbolSeconds);
  void   setTxFreq(int n);
  void   setMode(QString mode);
  void   setSubMode(int n);
  bool   flatten();
  bool   useRef();
  void   setReferenceSpectrumAvailable(bool available);
  void   clearReferenceSpectrum(bool reference_spectrum_available);
  void   setTol(int n);
  void   setSuperFox(bool b);
  void   setSuperHound(bool b);
  int    smoothYellow();
  void   setRxBand (QString const& band);
  void   setWSPRtransmitted();
  void   drawRed(int ia, int ib);
  void   setVHF(bool bVHF);
  void   setRedFile(QString fRed);
  void   setFST4_FreqRange(int fLow,int fHigh);
  void   setSingleDecode(bool b);
  void   setDiskUTC(int nutc);
  void   restartTotalPower();
  void	 setDarkStyle(bool b);
  // DUBX: the waterfall inside the main window (DubxShell) or in its own window
  void   setEmbedded (bool);
  bool   embedded () const {return m_embedded;}
  void   fitDubBand ();                 // Bins/Pixel of the DUB preset at the present width
  void   fitBand ();                    // Bins/Pixel for the mode and the present width
  // DUBX look: the controls in titled groups (view, scale, palette, spectrum, levels) that
  // wrap to further rows when the waterfall is narrow; done once, kept in its own window too
  void   groupControls ();
  // DUBX: a strip above the plot, in the main window and in the waterfall's own window alike
  // (the wideband I/Q panel).  The widget becomes a child of this one; nullptr takes the
  // current strip out again and leaves it hidden and parentless to its owner.
  void   setHeaderWidget (QWidget *);
  QWidget * headerWidget () const {return m_header;}
  bool   wideQmap() const;        // state of the "Wide" button
  void   setWideQmap(bool b);     // make it show whether QMAP's wide spectrum is up
  bool   widebandMode () const;

signals:
  void freezeDecode2(int n);
  void f11f12(int n);
  void setXIT2(int n);
  void setFreq3(int rxFreq, int txFreq);
  void jttyDecodeAgainAtSample (quint64 reception, qint64 endSample);
  void wideQmapToggled (bool on); // the operator pressed the "Wide" button
  void decodeLabelClicked (QString const& line);
  // A click on a callsign label: the call, its frequency, and whether the
  // "Tx on call" box asks for the Tx frequency to follow.
  void jttyCallClicked (QString const& call, int frequency, bool setTx);
  // DUB wide mode: a click on the waterfall or on a station's tag, in RF Hz
  void widebandFrequencyClicked (double rfHz);

public slots:
  void wideFreezeDecode(int n);
  void setFreq2(int rxFreq, int txFreq);
  void setDialFreq(double d);
  // DUB wide mode (I/Q band segment up to 256 kHz, see CPlotter::setWidebandMode): the
  // waterfall shows the segment around rfCentreHz; rows in dB, lowest frequency first
  void setWidebandMode (bool on, double rfCentreHz);
  void setWidebandRow (QVector<float> const& bins, double fStartHz, double binHz);
  void setWidebandLabels (QVector<WidebandLabel> const& labels);
  void setWidebandStatus (QString const& text);   // a note over the wide waterfall (no source, ...)

protected:
  void keyPressEvent (QKeyEvent *e) override;
  void closeEvent (QCloseEvent *) override;
  bool eventFilter (QObject *, QEvent *) override;

private slots:
  void on_waterfallAvgSpinBox_valueChanged(int arg1);
  void on_bppSpinBox_valueChanged(int arg1);
  void on_spec2dComboBox_currentIndexChanged(int);
  void on_fStartSpinBox_valueChanged(int n);
  void on_paletteComboBox_activated(int index);
  void on_timestampComboBox_currentIndexChanged(int n);
  void on_cbFlatten_toggled(bool b);
  void on_cbRef_toggled(bool b);
  void on_cbControls_toggled(bool b);
  void on_cbBars_toggled(bool b);
  void on_cbFreq_toggled(bool b);
  void on_cbHQ_toggled(bool b);
  void on_cbAuto_toggled(bool b);
  void on_adjust_palette_push_button_clicked (bool);
  void on_gainSlider_valueChanged(int value);
  void on_zeroSlider_valueChanged(int value);
  void on_gain2dSlider_valueChanged(int value);
  void on_zero2dSlider_valueChanged(int value);
  void on_smoSpinBox_valueChanged(int n);  
  void on_sbPercent2dPlot_valueChanged(int n);

private:
  void readPalette ();
  void replot();
  void drawJttyAverage ();
  void refreshJttyCalls ();
  WaterfallCalls::Board m_jttyCalls;

  QScopedPointer<Ui::WideGraph> ui;

  QSettings * m_settings;
  QDir m_palettes_path;
  WFPalette m_userPalette;

  double m_tr0;
  double m_TRperiod;

  qint32 m_waterfallAvg;
  qint32 m_nsps;
  qint32 m_fMax;
  qint32 m_nSubMode;
  qint32 m_nsmo;
  qint32 m_Percent2DScreen;
  qint32 m_jz=MAX_SCREENSIZE;
  qint32 m_n;
  qint32 m_timestamp;

  bool	 m_bars;
  bool	 m_hq {true};
  bool	 m_freq;
  bool   m_bFlatten;
  bool   m_bRef;
  bool   m_embedded {false};
  bool   m_fitQueued {false};
  bool   m_fitting {false};             // Bins/Pixel is being set by the program
  int    m_userBpp {0};                 // Bins/Pixel as the operator set it
  QPointer<QWidget> m_header;         // DUBX: the strip above the plot (setHeaderWidget)
  bool   m_groupedControls {false};   // DUBX: the controls in titled groups that wrap (groupControls)
  bool   m_bHaveTransmitted;    //Set true at end of a WSPR or FT4 transmission

  QString m_rxBand;
  QString m_mode;
  QString m_waterfallPalette;  
  float   m_swide[MAX_SCREENSIZE];
  std::array<double, JttySpectrumFrame::BinCount> m_jttySpectrumSum {};
  JttyWaterfallRow m_jttyAverageRow;
  JttyWaterfallRow m_jttyLastRow;
  int m_jttySpectrumCount = 0;
};

#endif // WIDEGRAPH_H
