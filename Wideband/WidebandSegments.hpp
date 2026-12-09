#ifndef WIDEBAND_SEGMENTS_HPP
#define WIDEBAND_SEGMENTS_HPP

// DUB wideband mode: the two shared-memory segments that hold a period of I/Q
// each (WidebandShared.hpp).  Owned by DUBX; the receiver thread fills them,
// the decoder processes read them.  Thread-safe.
//
// A segment is made at the size of the period at the current rate.  When that
// changes it is made anew under a new name (a decoder process may still hold
// the old mapping, which keeps it alive, so the old name cannot be reused);
// every command to the decoders names the segment, so they follow.

#include <QMutex>
#include <QSharedMemory>
#include <QString>
#include <complex>
#include <memory>

#include "WidebandShared.hpp"

class WidebandSegments
{
public:
  WidebandSegments ();
  ~WidebandSegments ();

  // Make both segments for this period and rate.  False (and why) if the period of
  // I/Q is too large or the memory cannot be had.
  bool configure (int period, int rateHz, QString * why = nullptr);
  void release ();

  // The receiver begins period p (index since the epoch) in segment p % 2: marks it
  // Filling with a new serial, zeroes it and returns where the samples go.
  float * begin (qint64 p, double centreHz, int utc, qint64 periodStartMs);
  // ... and ends it: IqComplete, with the number of samples received.  Returns the
  // segment's index and serial for the decoder (-1 if the period was not begun).
  int finish (qint64 p, qint64 received, quint64 * serial);

  // The centre frequency may change during a period (the operator tunes); the last
  // value counts.  Decodes of such a period are on the new frequency.
  void setCentre (qint64 p, double centreHz);

  QString key (int i) const;
  int period () const { return period_; }
  int rateHz () const { return rate_; }
  qint64 nsamples () const { return qint64 (period_) * rate_; }

  // A copy of segment i's header, read under the lock
  bool header (int i, wideband::SharedHeader * h);
  // Lock segment i for reading the spectrum in place (WidebandDecoder's spectrum
  // statistics); data() valid while locked.
  bool lock (int i);
  void unlock (int i);
  std::complex<float> const * data (int i) const;

private:
  wideband::SharedHeader * hdr (int i) const;

  mutable QMutex mutex_;
  std::unique_ptr<QSharedMemory> mem_[wideband::SegmentCount];
  QString keys_[wideband::SegmentCount];
  qint64 begun_[wideband::SegmentCount] {-1, -1};
  int period_ = 0;
  int rate_ = 0;
  int generation_ = 0;
  quint64 serial_ = 0;
};

#endif
