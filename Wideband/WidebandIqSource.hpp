#ifndef WIDEBAND_IQ_SOURCE_HPP
#define WIDEBAND_IQ_SOURCE_HPP

// DUB wideband mode (dub39): the receiver of I/Q, up to 256 kHz wide, from
//   - the TCI server of an SDR (ExpertSDR, Thetis, ...): iq_start on its own
//     connection, next to the one DUBX keeps for CAT and audio;
//   - a sound card or a virtual cable (VAC) in stereo: I left, Q right;
//   - Linrad's timf2 network output (UDP, as QMAP takes it).
// It puts each period of samples into a shared-memory segment for the
// decoders (WidebandSegments, WidebandPeriodAssembler) and makes the rows of
// the wide waterfall.  Runs in a thread of its own.

#include <QMutex>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QVector>
#include <atomic>
#include <complex>
#include <memory>
#include <vector>

#include "WidebandFft.hpp"
#include "WidebandPeriodAssembler.hpp"

class WidebandSegments;
namespace Demo {class IqSynth;}

struct WidebandIqConfig
{
  enum Source {Tci, SoundCard, Linrad, Demo};   // Demo: DUBX demo mode, never saved
  Source source = Tci;
  QString tciServer = "127.0.0.1:50001";   // host:port
  int tciReceiver = 0;
  QString soundDevice;                     // "MME: Line 1 (Virtual Audio Cable)", as inputDevices()
  double soundCentreHz = 0.0;              // a sound card does not say it
  int udpPort = 50004;
  int rateHz = 192000;
  int period = 60;                         // T/R period, s
  bool swapIQ = false;
  double gainDb = 0.0;
  double latencyMs = 0.0;                  // the source's delay: samples are this much older than their arrival
  double fAddHz = 0.0;                     // added to the centre (transverter)
};

class WidebandIqSource : public QThread
{
  Q_OBJECT

public:
  explicit WidebandIqSource (WidebandSegments * segments, QObject * parent = nullptr);
  ~WidebandIqSource () override;

  // Only while stopped
  void setConfig (WidebandIqConfig const& c);
  WidebandIqConfig config () const;
  void stop ();                            // returns when the thread has ended

  // Stereo inputs of every host API PortAudio offers, "host API: name"
  static QStringList inputDevices ();

  static bool supportedRate (int hz) { return hz == 48000 || hz == 96000 || hz == 128000
                                         || hz == 192000 || hz == 256000; }

  double centreHz () const { return centre_.load (); }
  // The synthetic band source Demo plays (DUBX demo mode fills it)
  std::shared_ptr<Demo::IqSynth> demoSynth () const { return demo_; }
  QString statusText () const;
  // Since the start: times the stream had to be placed anew by the clock (samples were lost),
  // and times a difference between the source's clock and this computer's was taken out
  // between two periods (WidebandPeriodAssembler.hpp)
  qint64 lostCount () const { return lost_.load (); }
  qint64 slewCount () const { return slews_.load (); }

signals:
  // A period of I/Q is complete in shared-memory segment 'segment'
  void periodReady (int segment, quint64 serial, qint64 periodIndex, qint64 received);
  // A row of the wide waterfall: power (dB) of bins binHz wide, the first one at fStartHz (RF)
  void spectrumRow (QVector<float> bins, double fStartHz, double binHz);
  void status (QString const& text);       // why nothing usable arrives; empty when all is well
  void centreChanged (double hz);          // RF frequency of the middle of the band

protected:
  void run () override;

private:
  void inputTci ();
  void inputSoundCard ();
  void inputLinrad ();
  void inputDemo ();

  // n samples I,Q,I,Q... ordinary baseband (centre at 0 Hz, I + jQ), full scale about 1
  void deliver (float * iq, int n);
  void setCentre (double hz);
  void setStatus (QString const& text);
  void checkRate (int n, char const * source);
  void periodBegins (qint64 p);

  WidebandSegments * segments_;
  std::shared_ptr<Demo::IqSynth> demo_;
  WidebandIqConfig cfg_;
  mutable QMutex mutex_;
  QString status_;
  std::atomic<bool> quit_ {false};
  std::atomic<double> centre_ {0.0};
  std::atomic<qint64> lost_ {0};
  std::atomic<qint64> slews_ {0};
  wideband::PeriodAssembler assembler_;
  qint64 curPeriod_ = -1;

  // waterfall
  wideband::Fft fft_;
  std::vector<std::complex<float>> ring_;
  std::size_t head_ = 0;
  qint64 sinceRow_ = 0;
  int rowEvery_ = 0;

  // rate check
  qint64 rateStart_ = 0, rateLast_ = -100000, rateCount_ = 0;
  bool rateWrong_ = false;
};

#endif
