// -*- Mode: C++ -*-
// DUBX demo mode, wideband DUB: a synthetic I/Q band, up to 256 kHz wide.
// The GUI thread (Demo/DemoController) adds the stations of each period as
// 12 kHz audio renders; the I/Q receiver's thread (WidebandIqSource, source
// Demo) asks for the samples as time goes by. Each render is turned into
// complex baseband (mixed down, image filtered), interpolated to the I/Q rate
// and moved to its place in the band, on the fly. Thread-safe; Qt-free.
#ifndef DEMO_IQ_SYNTH_HPP__
#define DEMO_IQ_SYNTH_HPP__

#include <complex>
#include <cstdint>
#include <deque>
#include <mutex>
#include <random>
#include <vector>

namespace Demo
{
  class IqSynth
  {
  public:
    // A render's frequencies are centred on this audio frequency
    static constexpr double audioCentre () {return 3000.0;}

    struct Signal
    {
      std::vector<std::int16_t> audio;  // 12 kHz render, centred on audioCentre ()
      double offsetHz {0.0};            // where its centre goes, from the middle of the band
      double snr {-20.0};               // dB in 2500 Hz
      std::int64_t startMs {0};         // UTC of its first sample
    };

    explicit IqSynth (int rateHz = 192000);

    void setRate (int rateHz);
    int rate () const;
    void clear ();
    void add (Signal const&);

    // n samples I,Q,I,Q,... (full scale about 1) for the samples from UTC
    // time firstMs on: sample k is at firstMs + k / rate. Consecutive calls
    // continue where the last one stopped.
    void render (std::int64_t firstSample, int n, float * iq);

    // The absolute sample number (UTC ms * rate / 1000) of UTC time ms
    std::int64_t sampleAt (std::int64_t ms) const;

  private:
    struct Active
    {
      Signal s;
      double amp {0.0};
      std::int64_t start12k {0};        // absolute 12 kHz index of audio[0]
      std::int64_t j {-1};              // last 12 kHz index computed
      std::complex<float> hist[5];      // mixed samples, newest first
      std::complex<float> z0, z1;       // baseband at j-1, j (filter delay included)
      std::complex<double> phasor {1.0, 0.0};
      std::complex<double> step {1.0, 0.0};
    };
    void advance (Active&, std::int64_t j);

    mutable std::mutex m_mutex;
    int m_rate;
    std::deque<Active> m_active;
    std::mt19937 m_rng;
    std::normal_distribution<float> m_gauss;
    static constexpr float noiseSigma () {return 0.01f;}
  };
}

#endif
