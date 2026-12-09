#ifndef WIDEBAND_DECODER_HPP
#define WIDEBAND_DECODER_HPP

// DUB wideband mode (dub39): decodes each period of I/Q over the whole band.
//
// When the receiver (WidebandIqSource) has a period in shared memory, one
// decoder process (dubwide) turns it into its spectrum; then the band is cut
// into 12 kHz audio slices (WidebandSlicePlan.hpp), the busiest first, and the
// slices are handed out to all the decoder processes, one at a time to each,
// until the next period is due.  What is not searched in time comes first in
// turn in the next period of the same T/R sequence.

#include <QElapsedTimer>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QVector>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include "WidebandSlicePlan.hpp"

class WidebandSegments;

struct WidebandDecodeParams
{
  int period = 60;           // T/R period, s
  int submode = 0;           // DUB letter (0 = A), 13 = DUB-HF
  int effort = 1;            // decoder depth (1..3)
  int maxDrift = 0;
  bool eme = false;
  QString mycall;
  QString hiscall;
  QString hisgrid;
  // The station's own Doppler drift over a period that starts at periodStartMs (UTC ms):
  // Hz/s and Hz/s/s, false when there is none to take out (Moon below the horizon, terrestrial
  // path, software compensation off).  MainWindow::dubDopplerCurve.
  std::function<bool (qint64 periodStartMs, double& rate, double& accel)> dopplerCurve;
  double fromHz = 0.0;       // part of the band to search, offsets from the centre;
  double toHz = 0.0;         // both 0: all of it, less 2% at each edge
};

struct WidebandDecode
{
  qint64 periodIndex = 0;    // period since the epoch
  int utc = 0;               // HHMMSS of its start
  int period = 0;
  int submode = 0;
  double rfHz = 0.0;         // RF frequency of tone 0
  double centreHz = 0.0;     // of the band it was found in
  float snr = -99.f;
  float dt = 0.f;
  QString message;
};
Q_DECLARE_METATYPE (WidebandDecode)

class WidebandDecoder : public QObject
{
  Q_OBJECT

public:
  explicit WidebandDecoder (WidebandSegments * segments, QObject * parent = nullptr);
  ~WidebandDecoder () override;

  // Start (or restart) 'workers' decoder processes; 0: defaultWorkers ()
  bool start (int workers = 0);
  // Half of the cores, eight at most: the rest of the program and the sound need the others
  static int defaultWorkers ();
  void stop ();
  bool running () const { return !workers_.empty (); }
  int workerCount () const { return int (workers_.size ()); }

  void setParams (WidebandDecodeParams const& p);
  WidebandDecodeParams params () const { return params_; }

  // Frame width (Hz) of DUB-<period><submode>
  static double frameWidth (int period, int submode);

public slots:
  // From WidebandIqSource::periodReady
  void periodReady (int segment, quint64 serial, qint64 periodIndex, qint64 received);

signals:
  void decoded (WidebandDecode const& d);
  // The search of a period has ended: slices searched out of all, decodes, ms taken
  void periodDone (qint64 periodIndex, int searched, int total, int decodes, qint64 ms);
  void status (QString const& text);

private:
  struct Job
  {
    enum Kind {Fft, Slice} kind;
    int segment;
    quint64 serial;
    int slice;               // index into plan_
  };
  struct Worker
  {
    std::unique_ptr<QProcess> proc;
    QByteArray pending;      // partial line
    bool ready = false;      // said "ready"
    bool busy = false;
    Job job {};
    QString jobId;
    int restarts = 0;        // times it was started again after it ended by itself
  };

  void launch (Worker& w);

  void dispatch ();
  void send (Worker& w, Job const& job);
  void line (Worker& w, QByteArray const& text);
  void fftDone (int segment, quint64 serial);
  void planPeriod (int segment, quint64 serial);
  double sliceBudget () const;

  WidebandSegments * segments_;
  WidebandDecodeParams params_;
  QString program_;          // dubwide
  bool firstPeriod_ = true;  // the period the receiver was switched on in is never whole
  std::vector<std::unique_ptr<Worker>> workers_;
  std::deque<Job> queue_;

  // a period being searched, or with slices still in the decoders
  struct PeriodCtx
  {
    qint64 period = -1;
    int segment = -1;
    int utc = 0;
    double centreHz = 0.0;
    double dop1 = 0.0, dop2 = 0.0;
    std::vector<wideband::Slice> plan;
    std::vector<bool> inTurn;    // plan[i] is searched in turn, not for its power
    int searched = 0;
    int lastInTurn = -1;
    int outstanding = 0;         // jobs sent and not answered
    int ndecodes = 0;
    std::set<QString> seen;
    QElapsedTimer clock;
    bool open = true;            // slices may still be handed out
  };
  std::map<quint64, PeriodCtx> ctx_;   // by serial
  quint64 current_ = 0;                // serial of the period being searched
  qint64 deadlineMs_ = 0;              // on clock_: no new slice after this
  QElapsedTimer clock_;
  void closePeriod (quint64 serial);
  void forget (quint64 serial);
  int next_[2] {0, 0};       // next slice in turn, per T/R sequence
  int jobCounter_ = 0;
};

#endif
