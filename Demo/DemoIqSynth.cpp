#include "Demo/DemoIqSynth.hpp"

#include <algorithm>
#include <cmath>

namespace Demo
{
  namespace
  {
    constexpr double twoPi = 6.283185307179586;
  }

  IqSynth::IqSynth (int rateHz)
    : m_rate {rateHz}
    , m_rng {std::random_device {} ()}
    , m_gauss {0.0f, 1.0f}
  {
  }

  void IqSynth::setRate (int rateHz)
  {
    std::lock_guard<std::mutex> lock {m_mutex};
    if (rateHz == m_rate) return;    // keep what the demo has queued
    m_rate = rateHz;
    m_active.clear ();
  }

  int IqSynth::rate () const
  {
    std::lock_guard<std::mutex> lock {m_mutex};
    return m_rate;
  }

  void IqSynth::clear ()
  {
    std::lock_guard<std::mutex> lock {m_mutex};
    m_active.clear ();
  }

  std::int64_t IqSynth::sampleAt (std::int64_t ms) const
  {
    std::lock_guard<std::mutex> lock {m_mutex};
    return ms * m_rate / 1000;
  }

  void IqSynth::add (Signal const& s)
  {
    if (s.audio.empty ()) return;
    std::lock_guard<std::mutex> lock {m_mutex};
    Active a;
    a.s = s;
    a.start12k = s.startMs * 12;
    // the render peaks at 1 as a real cosine: 0.5 in complex baseband. Noise
    // power noiseSigma^2 over the rate; 2500/rate of it in the reference band.
    // (sqrt 2: the decoders measure SNR on the real audio of a slice, where a
    // tone keeps half its power and the noise density is that of I+jQ)
    double const A = noiseSigma () * std::sqrt (2.0 * 2500.0 / m_rate) * std::pow (10.0, 0.05 * s.snr);
    a.amp = 2.0 * A / 32767.0;
    a.step = std::polar (1.0, twoPi * s.offsetHz / m_rate);
    m_active.push_back (a);
  }

  void IqSynth::advance (Active& a, std::int64_t j)
  {
    while (a.j < j)
      {
        ++a.j;
        std::int64_t const rel = a.j - a.start12k;
        float r = 0.0f;
        if (rel >= 0 && rel < std::int64_t (a.s.audio.size ())) r = a.s.audio[std::size_t (rel)];
        // mix the render's centre down to 0 Hz; its image lands near +-6 kHz
        double const ph = -twoPi * audioCentre () * double (rel) / 12000.0;
        std::complex<float> const m {float (r * std::cos (ph)), float (r * std::sin (ph))};
        for (int k = 4; k > 0; --k) a.hist[k] = a.hist[k - 1];
        a.hist[0] = m;
        // binomial low-pass [1 4 6 4 1]/16: a zero at 6 kHz takes the image out
        a.z0 = a.z1;
        a.z1 = (a.hist[0] + 4.0f * a.hist[1] + 6.0f * a.hist[2] + 4.0f * a.hist[3] + a.hist[4]) / 16.0f;
      }
  }

  void IqSynth::render (std::int64_t firstSample, int n, float * iq)
  {
    std::lock_guard<std::mutex> lock {m_mutex};
    float const sigma = noiseSigma () / std::sqrt (2.0f);
    for (int k = 0; k < n; ++k)
      {
        iq[2 * k] = sigma * m_gauss (m_rng);
        iq[2 * k + 1] = sigma * m_gauss (m_rng);
      }
    for (auto& a : m_active)
      {
        std::int64_t const endSample = (a.start12k + std::int64_t (a.s.audio.size ()) + 8) * m_rate / 12000;
        std::int64_t const beginSample = a.start12k * m_rate / 12000;
        if (firstSample + n <= beginSample || firstSample >= endSample) continue;
        if (a.j < 0)
          {
            a.j = std::max (a.start12k - 8, firstSample * 12000 / m_rate - 4);
            // the phasor as it is at firstSample
            a.phasor = std::polar (1.0, std::fmod (twoPi * a.s.offsetHz * double (firstSample % (std::int64_t (m_rate) * 1000)) / m_rate, twoPi));
          }
        for (int k = 0; k < n; ++k)
          {
            std::int64_t const s = firstSample + k;
            // position in the 12 kHz stream (minus the filter's 2-sample delay)
            double const x = double (s) * 12000.0 / m_rate + 2.0;
            std::int64_t const j0 = std::int64_t (std::floor (x));
            advance (a, j0 + 1);
            float const f = float (x - double (j0));
            std::complex<float> const z = a.z0 + f * (a.z1 - a.z0);
            std::complex<double> const v = std::complex<double> (z) * a.phasor * a.amp;
            iq[2 * k] += float (v.real ());
            iq[2 * k + 1] += float (v.imag ());
            a.phasor *= a.step;
          }
        a.phasor /= std::abs (a.phasor);
      }
    // forget signals that are over
    std::int64_t const now12k = (firstSample + n) * 12000 / m_rate;
    m_active.erase (std::remove_if (m_active.begin (), m_active.end (), [now12k] (Active const& a) {
          return a.start12k + std::int64_t (a.s.audio.size ()) + 16 < now12k;
        }), m_active.end ());
  }
}
