#include "Demo/DemoSignalGenerator.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

extern "C"
{
  // lib/streaming_encode.f90
  std::int32_t demo_jtty_render (char const * text, std::int32_t ntext, double f0,
                                 std::int16_t * samples, std::int32_t capacity);
  std::int32_t demo_slot_render (std::int32_t mode, std::int32_t submode, std::int32_t trperiod,
                                 char const * text, std::int32_t ntext, double freq,
                                 std::int16_t * samples, std::int32_t capacity);
  // lib/dub/gendub.f90
  void dub_profile_ (int * ntrperiod, int * nsubmode, int * nsps, int * nsym, int * ntones,
                     double * toneSpacing);
}

namespace Demo
{
  namespace
  {
    // demo_slot_render's mode numbers (lib/stream_slot_audio.cpp, and 2 for FT2)
    enum RenderMode : int
    {
      FT2 = 2, JT4 = 4, FT4 = 5, FT8 = 8, JT9 = 9, JT65 = 65, Q65 = 66, DUB = 67,
      MSK144 = 144, FST4 = 240, FST4W = 241, WSPR = 1001,
      JTTY = -1, TONE = -2      // rendered here
    };

    constexpr int DUB_HF = 13;      // DubProfile.hpp DUB_HF_SUBMODE

    int fst4Nsps (int trperiod)
    {
      switch (trperiod)
        {
        case 30: return 1680;
        case 60: return 3888;
        case 120: return 8200;
        case 300: return 21504;
        case 900: return 66560;
        case 1800: return 134400;
        default: return 720;
        }
    }

    int q65Nsps (int trperiod)
    {
      switch (trperiod)
        {
        case 30: return 3600;
        case 60: return 7200;
        case 120: return 16000;
        case 300: return 41472;
        default: return 1800;
        }
    }

    // Decoder thresholds (dB in 2500 Hz) for the slow VHF modes by period
    double slowThreshold (int trperiod)
    {
      switch (trperiod)
        {
        case 15: return -22.0;
        case 30: return -24.5;
        case 60: return -26.5;
        case 120: return -28.5;
        default: return -31.0;
        }
    }
  }

  ModeTraits modeTraits (ModeSpec const& spec)
  {
    ModeTraits t;
    int const tr = int (spec.trPeriod + 0.5);
    int const sub = std::max (0, spec.submode);
    auto const& m = spec.mode;
    t.supported = true;
    if (m == "FT8")
      {
        t.renderMode = FT8; t.startDelay = 0.5; t.duration = 79 * 1920 / 12000.0;
        t.bandwidth = 50.0; t.snrMin = -20.0; t.snrMax = 10.0; t.dtSpread = 0.4;
        t.maxStations = 14;
      }
    else if (m == "FT4")
      {
        t.renderMode = FT4; t.startDelay = 0.3; t.duration = 105 * 576 / 12000.0;
        t.bandwidth = 83.0; t.snrMin = -16.0; t.snrMax = 8.0; t.dtSpread = 0.2;
        t.maxStations = 10;
      }
    else if (m == "FT2")
      {
        t.renderMode = FT2; t.startDelay = 0.15; t.duration = 105 * 288 / 12000.0;
        t.bandwidth = 167.0; t.snrMin = -12.0; t.snrMax = 8.0; t.dtSpread = 0.1;
        t.maxStations = 7;
      }
    else if (m == "FST4" || m == "FST4W")
      {
        t.renderMode = m == "FST4" ? FST4 : FST4W;
        int const nsps = fst4Nsps (tr);
        t.startDelay = tr == 15 ? 0.5 : 1.0;
        t.duration = 160 * nsps / 12000.0;
        t.bandwidth = 4 * 12000.0 / nsps;
        double const thr[] = {-20.5, -24.0, -28.0, -31.0, -35.0, -40.0, -43.0};
        int const i = tr <= 15 ? 0 : tr <= 30 ? 1 : tr <= 60 ? 2 : tr <= 120 ? 3 : tr <= 300 ? 4
          : tr <= 900 ? 5 : 6;
        t.snrMin = thr[i] + 1.5; t.snrMax = thr[i] + 22.0; t.dtSpread = 0.5;
        t.maxStations = 8;
        if (m == "FST4W") {t.qso = false; t.fMin = 1400.0; t.fMax = 1600.0; t.maxStations = 5;}
      }
    else if (m == "Q65")
      {
        t.renderMode = Q65;
        int const nsps = q65Nsps (tr);
        t.startDelay = tr <= 30 ? 0.5 : 1.0;
        t.duration = 85 * nsps / 12000.0;
        t.bandwidth = 65 * (1 << std::min (sub, 5)) * 12000.0 / nsps;
        // a narrow range: the Q65 decoder loses the weak signals of a period beside a much stronger one
        t.snrMin = slowThreshold (tr) + 4.0; t.snrMax = slowThreshold (tr) + 12.0;
        t.dtSpread = tr <= 30 ? 0.5 : 1.0;
        t.maxStations = std::max (2, std::min (8, int (2400.0 / (t.bandwidth + 60.0))));
        t.fading = true;
      }
    else if (m == "DUB")
      {
        t.renderMode = DUB;
        int period = tr;
        int submode = spec.submode;
        int nsps = 0, nsym = 0, ntones = 0;
        double spacing = 0.0;
        dub_profile_ (&period, &submode, &nsps, &nsym, &ntones, &spacing);
        t.startDelay = tr <= 30 ? 0.5 : 1.0;
        t.duration = nsym * double (nsps) / 12000.0;
        t.bandwidth = ntones * spacing;
        t.snrMin = (submode == DUB_HF ? -20.0 : slowThreshold (tr)) + 1.0;
        t.snrMax = t.snrMin + 20.0;
        t.dtSpread = tr <= 30 ? 0.5 : 1.0;
        t.maxStations = std::max (2, std::min (8, int (2400.0 / (t.bandwidth + 60.0))));
        t.fading = submode != DUB_HF;
      }
    else if (m == "JT65")
      {
        t.renderMode = JT65; t.startDelay = 1.0; t.duration = 126 * 4096 / 11025.0;
        t.bandwidth = 66 * (1 << std::min (sub, 2)) * 11025.0 / 4096.0;
        t.snrMin = -24.0; t.snrMax = -2.0; t.dtSpread = 1.0;
        t.maxStations = std::max (2, std::min (8, int (2400.0 / (t.bandwidth + 60.0))));
      }
    else if (m == "JT9")
      {
        t.renderMode = JT9; t.startDelay = 1.0; t.duration = 85 * 6912 / 12000.0;
        t.bandwidth = 9 * (1 << std::min (sub, 7)) * 12000.0 / 6912.0;
        t.snrMin = -25.0; t.snrMax = -2.0; t.dtSpread = 1.0; t.maxStations = 12;
      }
    else if (m == "JT4")
      {
        t.renderMode = JT4; t.startDelay = 1.0; t.duration = 206 * 2520 / 11025.0;
        double const mult[] = {1, 2, 4, 9, 18, 36, 72};
        t.bandwidth = 4 * mult[std::min (sub, 6)] * 4.375;
        t.snrMin = -22.0; t.snrMax = -2.0; t.dtSpread = 1.0;
        t.maxStations = std::max (2, std::min (8, int (2000.0 / (t.bandwidth + 100.0))));
      }
    else if (m == "WSPR")
      {
        t.renderMode = WSPR; t.startDelay = 1.0; t.duration = 162 * 8192 / 12000.0;
        t.bandwidth = 6.0; t.snrMin = -27.0; t.snrMax = -5.0; t.dtSpread = 1.0;
        t.fMin = 1400.0; t.fMax = 1600.0; t.maxStations = 8; t.qso = false;
      }
    else if (m == "MSK144")
      {
        t.renderMode = MSK144; t.startDelay = 0.0; t.duration = spec.trPeriod - 0.5;
        t.bandwidth = 1000.0; t.snrMin = 4.0; t.snrMax = 14.0; t.dtSpread = 0.0;
        t.fMin = t.fMax = 1000.0; t.maxStations = 1; t.fixedFrequency = true;
        t.meteorPings = true;
      }
    else if (m == "JTTY")
      {
        // Unsynchronised: a transmission starts anywhere and may run into
        // the next block (SignalGenerator keeps the tail).
        t.renderMode = JTTY; t.startDelay = 0.0; t.duration = 6.0;
        t.bandwidth = 4 * 12000.0 / 384.0; t.snrMin = -12.0; t.snrMax = 10.0;
        t.dtSpread = 0.0; t.maxStations = 3;
      }
    else if (m == "FreqCal" || m == "Echo")
      {
        // A steady carrier (FreqCal) or a Doppler-spread echo (Echo)
        t.renderMode = TONE; t.startDelay = 0.0; t.duration = spec.trPeriod;
        t.bandwidth = 0.0; t.snrMin = m == "Echo" ? -20.0 : 0.0; t.snrMax = m == "Echo" ? -5.0 : 20.0;
        t.dtSpread = 0.0; t.maxStations = 1; t.qso = false;
        t.fMin = t.fMax = 1500.0; t.fixedFrequency = true; t.fading = m == "Echo";
      }
    else
      {
        t.supported = false;
      }
    return t;
  }

  std::vector<float> renderTransmission (ModeSpec const& spec, std::string const& text, double frequency)
  {
    auto const traits = modeTraits (spec);
    if (!traits.supported) return {};
    if (TONE == traits.renderMode)
      {
        std::vector<float> wave (std::size_t (spec.trPeriod * 12000.0));
        double phi = 0.0;
        double f = frequency;
        double const spread = spec.mode == "Echo" ? 4.0 : 0.0;
        std::mt19937 rng (unsigned (frequency * 1000.0));
        std::uniform_real_distribution<double> u (-0.5, 0.5);
        for (std::size_t i = 0; i < wave.size (); ++i)
          {
            if (spread > 0.0 && i % 480 == 0) f = frequency + spread * u (rng);
            phi += 6.283185307179586 * f / 12000.0;
            if (phi > 6.283185307179586) phi -= 6.283185307179586;
            wave[i] = float (std::sin (phi));
          }
        return wave;
      }
    int const capacity = int (std::max (spec.trPeriod, traits.duration + 1.0) * 12000.0) + 12000
      + (JTTY == traits.renderMode ? 59 * 16 * 384 : 0);
    std::vector<std::int16_t> samples (capacity);
    auto const n = JTTY == traits.renderMode
      ? demo_jtty_render (text.data (), std::int32_t (text.size ()), frequency, samples.data (), capacity)
      : demo_slot_render (traits.renderMode, spec.submode, int (spec.trPeriod + 0.5),
                                     text.data (), std::int32_t (text.size ()), frequency,
                                     samples.data (), capacity);
    std::vector<float> wave;
    if (n <= 0) return wave;
    wave.resize (n);
    for (int i = 0; i < n; ++i) wave[i] = samples[i] / 32767.0f;
    return wave;
  }

  SignalGenerator::SignalGenerator (unsigned seed)
    : m_rng {seed}
  {
  }

  void SignalGenerator::addTransmission (std::vector<float>& out, ModeSpec const& spec,
                                         ModeTraits const& traits, Transmission const& tx)
  {
    auto wave = renderTransmission (spec, tx.text, tx.frequency);
    if (wave.empty ()) return;
    // A sine of peak A has power A*A/2; the noise (RMS 1 over 6 kHz) has
    // 2500/6000 of its power in the 2500 Hz reference bandwidth.
    double const amp = std::sqrt (2.0 * 2500.0 / 6000.0) * std::pow (10.0, 0.05 * tx.snr);
    long const start = std::lround ((traits.startDelay + tx.dt) * 12000.0);
    if (start + long (wave.size ()) <= 0) return;
    if (long (out.size ()) < start + long (wave.size ())) out.resize (start + wave.size (), 0.0f);
    long const n = long (out.size ());

    std::vector<float> envelope;
    if (traits.meteorPings)
      {
        // Meteor pings: a sharp rise, then an exponential decay (underdense
        // trails, most of them) or a plateau first (overdense ones). One
        // every 2 to 4 s on average, most of them weak and short as on the
        // air; the first is, in nine periods of ten, one that the decoder
        // gets: near the station's full strength for a few 72 ms frames.
        envelope.assign (wave.size (), 0.0f);
        double const seconds = double (wave.size ()) / 12000.0;
        std::uniform_int_distribution<int> count (std::max (2, int (seconds / 4.0)),
                                                  std::max (4, int (seconds / 2.0)));
        std::uniform_real_distribution<double> at (0.0, std::max (1.0, seconds - 1.0));
        std::uniform_real_distribution<double> u (0.0, 1.0);
        int const pings = count (m_rng);
        for (int k = 0; k < pings; ++k)
          {
            bool const strong = 0 == k && u (m_rng) < 0.92;
            bool const overdense = u (m_rng) < (strong ? 0.5 : 0.2);
            double const g = strong ? 0.8 + 0.2 * u (m_rng) : 0.35 + 0.65 * u (m_rng);
            double const tau = 12000.0 * (strong ? 0.12 + 0.2 * u (m_rng) : 0.03 + 0.2 * u (m_rng));
            double const flat = overdense ? 12000.0 * (0.15 + 0.6 * u (m_rng)) : 0.0;
            long const i0 = std::lround (at (m_rng) * 12000.0);
            for (long i = i0; i < long (envelope.size ()) && i < i0 + long (flat + 5.0 * tau); ++i)
              {
                double const rise = std::min (1.0, (i - i0) / 60.0);
                double const decay = i - i0 <= flat ? 1.0 : std::exp (-(i - i0 - flat) / tau);
                envelope[i] = std::max (envelope[i], float (g * rise * decay));
              }
          }
      }
    else if (traits.fading)
      {
        // Slow fading (libration-like), 1 to 4 dB deep
        envelope.resize (wave.size ());
        std::uniform_real_distribution<double> rate (0.05, 0.4);
        std::uniform_real_distribution<double> phase (0.0, 6.283185307);
        std::uniform_real_distribution<double> depth (0.1, 0.35);
        double const r = rate (m_rng), p = phase (m_rng), d = depth (m_rng);
        for (std::size_t i = 0; i < wave.size (); ++i)
          envelope[i] = float (1.0 - d + d * std::sin (6.283185307 * r * i / 12000.0 + p));
      }

    for (std::size_t i = 0; i < wave.size (); ++i)
      {
        long const j = start + long (i);
        if (j < 0) continue;
        if (j >= n) break;
        float const e = envelope.empty () ? 1.0f : envelope[i];
        out[j] += float (amp) * e * wave[i];
      }
  }

  std::vector<float> SignalGenerator::periodFloat (ModeSpec const& spec,
                                                   std::vector<Transmission> const& txs)
  {
    auto const traits = modeTraits (spec);
    std::size_t const n = std::size_t (std::lround (spec.trPeriod * 12000.0));
    // Signals that ran past the last block carry on into this one, unless
    // the mode changed meanwhile.
    std::vector<float> out (n, 0.0f);
    if (spec.mode == m_tailMode.mode && spec.submode == m_tailMode.submode
        && spec.trPeriod == m_tailMode.trPeriod)
      {
        if (m_tail.size () > out.size ()) out.resize (m_tail.size (), 0.0f);
        for (std::size_t i = 0; i < m_tail.size (); ++i) out[i] += m_tail[i];
      }
    m_tail.clear ();
    if (traits.supported)
      for (auto const& tx : txs) addTransmission (out, spec, traits, tx);
    if (out.size () > n)
      {
        m_tail.assign (out.begin () + n, out.end ());
        out.resize (n);
      }
    m_tailMode = spec;
    std::normal_distribution<float> gauss (0.0f, 1.0f);
    for (auto& x : out) x += gauss (m_rng);
    return out;
  }

  std::vector<std::int16_t> SignalGenerator::period (ModeSpec const& spec,
                                                     std::vector<Transmission> const& txs,
                                                     double noiseRms)
  {
    auto const f = periodFloat (spec, txs);
    std::vector<std::int16_t> out (f.size ());
    for (std::size_t i = 0; i < f.size (); ++i)
      {
        double const v = std::round (noiseRms * f[i]);
        out[i] = std::int16_t (std::max (-32767.0, std::min (32767.0, v)));
      }
    return out;
  }
}
