#ifndef WIDEBAND_SHARED_HPP
#define WIDEBAND_SHARED_HPP

// DUB wideband mode (dub39): the period of I/Q that DUBX hands to its decoder
// processes (dubwide.exe) through shared memory.
//
// Two segments alternate (WidebandSegments names them; QSharedMemory::setKey in
// both programs), period by period: while the decoders work on one, the
// receiver fills the other.  A segment holds a header and nsamples complex
// samples (float I, float Q), ordinary baseband: I + jQ, the centre frequency at
// 0 Hz, the sample of index 0 at the start of the T/R period.  The first
// decoder process turns them, in place, into their spectrum (one FFT of the
// whole period, so the bin width is 1/period Hz, the same as the bin width of a
// 12 kHz audio period); every decoder then takes the 6 kHz slices it is asked
// for out of that spectrum.

#include <cstdint>
#include <cstddef>

namespace wideband
{
  constexpr std::uint32_t SharedMagic = 0x44575831u;      // "DWX1"
  constexpr std::uint32_t SharedVersion = 1u;
  constexpr int SegmentCount = 2;

  // Largest period of I/Q held: the longest DUB period, 300 s, at the highest I/Q rate,
  // 256 kHz.  Each of the two segments is 8 bytes a sample: 44 MB for 30 s at 192 kHz,
  // 439 MB for 300 s at 192 kHz, 586 MB for 300 s at 256 kHz.  WidebandSegments says so
  // when the computer does not have that much.
  constexpr std::int64_t MaxSamples = 76800000;

  enum SegmentState : std::int32_t
  {
    Filling = 0,       // the receiver is writing I/Q
    IqComplete = 1,    // the whole period is there, not yet transformed
    Transforming = 2,  // a decoder process is doing the FFT
    SpectrumReady = 3, // samples[] holds the spectrum: bin k at k/period Hz (k >= n/2: negative)
    Failed = 4,
  };

  struct SharedHeader
  {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint64_t serial;       // changes whenever the receiver starts a new period here
    std::int32_t state;         // SegmentState
    std::int32_t period;        // T/R period, s
    std::int32_t rateHz;        // I/Q sample rate
    std::int32_t reserved0;
    std::int64_t nsamples;      // period * rateHz
    std::int64_t received;      // samples really received (the rest is zero)
    double centreHz;            // RF frequency of 0 Hz in the baseband
    std::int64_t periodStartMs; // UTC ms since the epoch of sample 0
    std::int32_t utc;           // HHMMSS of the period start
    std::int32_t reserved1;
    double reserved[4];
  };
  static_assert (sizeof (SharedHeader) == 104, "wideband shared header layout changed");

  // Bytes of one segment: header, padded to 128, then the samples
  constexpr std::size_t HeaderBytes = 128;
  inline std::size_t segmentBytes (std::int64_t nsamples)
  {
    return HeaderBytes + static_cast<std::size_t> (nsamples) * 2u * sizeof (float);
  }

}

#endif
