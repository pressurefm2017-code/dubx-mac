#ifndef WIDEBAND_MODE_HPP
#define WIDEBAND_MODE_HPP

// DUB wideband mode (dub39): everything the main window needs in one object.
// It owns the I/Q receiver, the shared memory and the decoder processes, keeps
// their settings, and runs while the mode switch "DUB: standard / wideband" is
// on wideband (and the mode is DUB).

#include <QObject>
#include <QElapsedTimer>
#include <QString>
#include <QTimer>
#include <QVector>

#include <memory>

#include "WidebandDecoder.hpp"
#include "WidebandIqSource.hpp"
#include "WidebandLabel.hpp"
#include "WidebandSegments.hpp"

class QSettings;
class QWidget;

struct WidebandSettings
{
  WidebandIqConfig iq;
  int workers = 0;           // decoder processes, 0: cores less two
  double fromHz = 0.0;       // part of the band searched (offsets from the centre), 0/0: all
  double toHz = 0.0;

  void read (QSettings& s);
  void write (QSettings& s) const;
};

class WidebandMode : public QObject
{
  Q_OBJECT

public:
  explicit WidebandMode (QObject * parent = nullptr);
  ~WidebandMode () override;

  WidebandSettings settings () const { return settings_; }
  void setSettings (WidebandSettings const& s);       // restarts if running
  void readSettings (QSettings& s);
  void writeSettings (QSettings& s) const;
  // Where the settings are kept: with it, saveSettings () writes them (the panel does on Apply)
  void setStore (QSettings * store) { store_ = store; }
  void saveSettings ();

  // On or off.  The period and the decoder parameters come from the main window.
  void setActive (bool on);
  bool active () const { return active_; }

  // T/R period and DUB letter: a new period restarts the receiver (a new size of period)
  void setPeriod (int period, int submode);
  void setDecodeParams (WidebandDecodeParams const& p);  // period/submode taken from setPeriod

  double centreHz () const { return source_.centreHz (); }
  // DUBX demo mode: take the I/Q from the synthetic band, centred on centreHz (0: 144.125 MHz)
  void setDemo (bool on, double centreHz);
  bool demo () const { return demo_; }
  std::shared_ptr<Demo::IqSynth> demoSynth () const { return source_.demoSynth (); }
  QString statusText () const { return status_; }
  // Text for the wide waterfall while no I/Q arrives (a few lines); empty when it does
  QString hint () const { return hint_; }
  // I/Q is arriving (rows of the waterfall in the last three seconds)
  bool receiving () const { return receiving_; }
  // Times the I/Q stream broke off since the receiver was started (samples lost on the way)
  qint64 lostCount () const { return source_.lostCount (); }

  // The settings dialog (modal); true if accepted
  bool editSettings (QWidget * parent);

  // The labels of the stations decoded in the last periods, for the wide waterfall
  QVector<WidebandLabel> labels () const { return labels_; }

  static QString senderCall (QString const& message);

signals:
  void decoded (WidebandDecode const& d);
  void spectrumRow (QVector<float> bins, double fStartHz, double binHz);
  void centreChanged (double hz);
  void labelsChanged (QVector<WidebandLabel> const& labels);
  void status (QString const& text);
  void hintChanged (QString const& text);
  void activeChanged (bool on);
  void receivingChanged (bool on);
  void settingsChanged ();
  void periodDone (qint64 periodIndex, int searched, int total, int decodes, qint64 ms);

private:
  void restart ();
  void stopAll ();
  void setStatus (QString const& s);
  void updateHint ();

  WidebandSettings settings_;
  WidebandDecodeParams params_;
  WidebandSegments segments_;
  WidebandIqSource source_;
  WidebandDecoder decoder_;
  bool active_ = false;
  bool demo_ = false;
  double demoCentre_ = 0.0;
  QString status_;
  QString hint_;
  bool receiving_ = false;
  QSettings * store_ = nullptr;
  QElapsedTimer sinceStart_; // since the receiver was started
  QElapsedTimer lastRow_;    // since the last row of the waterfall
  QTimer watch_;
  QVector<WidebandLabel> labels_;
  QVector<qint64> labelPeriods_;
};

#endif
