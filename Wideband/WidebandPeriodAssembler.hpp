#ifndef WIDEBAND_PERIOD_ASSEMBLER_HPP
#define WIDEBAND_PERIOD_ASSEMBLER_HPP

// DUB wideband mode: puts the I/Q samples, as they arrive, at their place in
// the T/R period they belong to.  Plain C++ (no Qt) so that it can be tested
// on its own.
//
// Every sample has an absolute index: its time (ms since the epoch) times the
// rate.  A block that arrives at time t is taken to end at t - latency, and
// follows the previous block without a gap as long as that agrees with the
// clock to within 'tolerance'; otherwise (first block, samples lost, the
// source restarted) it is placed by the clock.  So the sample of index 0 of a
// period is at the start of the period to within the source's latency, and
// a lost block leaves zeros instead of shifting the rest of the period.
//
// The source's sample clock is never this computer's clock: a sound card may be
// hundreds of ppm off, which is a quarter of a second in a quarter of an hour.
// Blocks can only be late for their place, never early (the system and the
// network hold them up), so the least lateness seen lately is how far the two
// clocks have moved apart.  It is taken out at the start of the next period,
// where no station is sending, as soon as it is more than 'slew': the samples
// of a period stay in one piece and every period begins where the clock says,
// whatever the source's rate really is.  ("Lately": the least lateness is let
// rise by 'drift' of the time that passes, more than any sample clock is off,
// so that a clock that is slow is followed as well as one that is fast.)
//
// A block far from its place does not mean that samples were lost: a busy
// computer or the network may have held the stream up, and then the blocks that
// were waiting follow at once and nothing is missing.  So blocks stay in line
// for 'patience' after the first one that is far off, and only if they are
// still far off then are they placed by the clock.  (A stream may begin with
// what the source had kept back, all at once: it finds its place the same way a
// moment later, and that is its start, not a break to be counted.)

#include <algorithm>
#include <cstdint>
#include <functional>
#include <cmath>
#include <cstring>

namespace wideband
{
  class PeriodAssembler
  {
  public:
    // begin(period index p): where the samples of period p go (2 floats a sample,
    // period*rate of them, zeroed by the callee), or nullptr to drop the period.
    using Begin = std::function<float * (std::int64_t p)>;
    // finish(p, samples received): period p is over.
    using Finish = std::function<void (std::int64_t p, std::int64_t received)>;

    PeriodAssembler (Begin begin, Finish finish)
      : begin_ {std::move (begin)}
      , finish_ {std::move (finish)}
    {
    }

    void configure (int rateHz, int periodS, double latencyMs = 0.0, double toleranceS = 0.25,
                    double slewS = 0.010, double patienceS = 0.5, double drift = 0.005)
    {
      reset ();
      rate_ = rateHz;
      period_ = periodS;
      latencyMs_ = latencyMs;
      tolerance_ = std::int64_t (toleranceS * rateHz);
      slew_ = std::int64_t (slewS * rateHz);
      patienceMs_ = std::int64_t (patienceS * 1000.0);
      drift_ = drift;
      realigned_ = 0;
      slewed_ = 0;
    }

    // Forget the period being assembled without finishing it (source changed).
    void reset ()
    {
      cur_ = -1;
      open_ = false;
      buf_ = nullptr;
      received_ = 0;
      next_ = -1;
      haveLeast_ = false;
      slewPeriod_ = -1;
      farSince_ = -1;
      firstMs_ = -1;
    }

    std::int64_t periodSamples () const { return std::int64_t (period_) * rate_; }
    std::int64_t currentPeriod () const { return cur_; }
    std::int64_t realignments () const { return realigned_; }   // placed anew by the clock (samples lost)
    std::int64_t slews () const { return slewed_; }             // clock differences taken out between periods

    // n complex samples (I,Q,I,Q... ordinary baseband), arrived at nowMs.
    void push (float const * iq, int n, std::int64_t nowMs)
    {
      if (rate_ <= 0 || period_ <= 0 || n <= 0) return;
      std::int64_t const clock = std::int64_t (std::floor ((nowMs - latencyMs_) * 1e-3 * rate_)) - n;
      std::int64_t const np = periodSamples ();
      std::int64_t a = next_;
      bool anew = a < 0;                  // the first block
      bool far = false;
      if (anew)
        {
          firstMs_ = nowMs;
        }
      else if (std::llabs (clock - a) > tolerance_)
        {
          // far from its place: held up on the way, or samples were lost?  Wait and see.
          far = true;
          if (farSince_ < 0) farSince_ = nowMs;
          anew = nowMs - farSince_ >= patienceMs_ || nowMs < farSince_;
          if (anew && (nowMs - firstMs_ > SettleMs || nowMs < firstMs_)) ++realigned_;
        }
      else
        {
          farSince_ = -1;
        }
      if (anew)
        {
          a = clock;
          haveLeast_ = false;
          slewPeriod_ = floorDiv (a, np);
          farSince_ = -1;
        }
      else
        {
          if (!far)
            {
              double const late = double (clock - a);
              least_ = haveLeast_ ? std::min (least_ + drift_ * n, late) : late;
              haveLeast_ = true;
            }
          std::int64_t const start = floorDiv (a, np);
          if (start > slewPeriod_)
            {
              // the first block that begins in a new period: the place to take out what
              // the clocks have moved apart (once for a period, also when that puts the
              // next blocks back before the boundary)
              slewPeriod_ = start;
              if (haveLeast_ && std::abs (least_) > double (slew_))
                {
                  std::int64_t const shift = std::llround (least_);
                  a += shift;
                  least_ -= double (shift);
                  ++slewed_;
                }
            }
        }
      next_ = a + n;
      int i = 0;
      while (i < n)
        {
          std::int64_t const p = floorDiv (a + i, np);
          if (p != cur_)
            {
              if (p < cur_)               // late: belongs to a period already given away
                {
                  std::int64_t const skip = std::min<std::int64_t> (n - i, (cur_ * np) - (a + i));
                  i += int (skip);
                  continue;
                }
              finishCurrent ();
              cur_ = p;
              received_ = 0;
              open_ = true;
              buf_ = begin_ ? begin_ (p) : nullptr;
            }
          std::int64_t const off = a + i - cur_ * np;
          int const run = int (std::min<std::int64_t> (n - i, np - off));
          if (buf_ && open_)
            {
              std::memcpy (buf_ + 2 * off, iq + 2 * i, std::size_t (run) * 2 * sizeof (float));
            }
          received_ += run;
          i += run;
        }
    }

    // Called now and then (and when the source stops): a period whose end has passed
    // by more than 'grace' seconds is finished even if no more samples come.
    void tick (std::int64_t nowMs, double graceS = 1.0)
    {
      if (cur_ < 0 || !open_) return;
      double const endMs = double (cur_ + 1) * period_ * 1000.0 + latencyMs_;
      if (nowMs > endMs + graceS * 1000.0) finishCurrent ();
    }

  private:
    static std::int64_t floorDiv (std::int64_t a, std::int64_t b)
    {
      std::int64_t q = a / b;
      if ((a % b) && ((a < 0) != (b < 0))) --q;
      return q;
    }

    void finishCurrent ()
    {
      // (after a slew a few samples are written twice: never more than the period holds)
      if (cur_ >= 0 && open_ && finish_) finish_ (cur_, std::min (received_, periodSamples ()));
      open_ = false;
      buf_ = nullptr;
      received_ = 0;
      // cur_ stays: samples of an earlier period are late and dropped
    }

    Begin begin_;
    Finish finish_;
    int rate_ = 0;
    int period_ = 0;
    double latencyMs_ = 0.0;
    std::int64_t tolerance_ = 0;
    std::int64_t cur_ = -1;
    bool open_ = false;
    float * buf_ = nullptr;
    std::int64_t received_ = 0;
    std::int64_t next_ = -1;
    std::int64_t realigned_ = 0;
    std::int64_t slew_ = 0;
    double drift_ = 0.005;
    bool haveLeast_ = false;
    double least_ = 0.0;                    // the least lateness of the blocks lately, samples
    std::int64_t slewPeriod_ = -1;          // the last period a clock difference was looked for at the start of
    std::int64_t slewed_ = 0;
    std::int64_t patienceMs_ = 500;
    std::int64_t farSince_ = -1;            // ms: when the blocks began to be far from their place
    std::int64_t firstMs_ = -1;             // ms: when the stream began
    static constexpr std::int64_t SettleMs = 3000;   // a stream finding its place for this long is not a break
  };
}

#endif
