#ifndef WIDEBAND_SLICE_PLAN_HPP
#define WIDEBAND_SLICE_PLAN_HPP

// DUB wideband mode: how the sampled band is cut into the 12 kHz audio slices
// the ordinary DUB decoder works on, and in which order they are searched.
// Plain C++ (no Qt) so that it can be tested on its own.
//
// A slice is the part of the spectrum from bin kLo up, 6 kHz of it, shifted
// down to 0 Hz of a 12 kHz audio period.  Its decoder searches tone 0 of a
// frame from nfa Hz and the whole frame below nfb Hz (the limits the
// decoder takes as low/high frequency).  Adjacent slices overlap by one frame
// width plus 10 Hz, so that a frame lies whole in at least one slice; a frame
// found in two is reported once (WidebandDecoder).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace wideband
{
  constexpr double SliceLowHz = 150.0;   // lowest audio frequency searched in a slice
  constexpr double SliceHighHz = 5900.0; // highest (12 kHz audio: 6 kHz Nyquist, less the edge)

  struct Slice
  {
    int index;            // 0 = lowest in frequency
    std::int64_t kLo;     // first spectrum bin of the slice, relative to the centre (may be < 0)
    int nfa;              // search limits within the slice's audio, Hz
    int nfb;
    double tone0LowHz;    // lowest tone 0 (offset from the centre, Hz) this slice is responsible for
    double tone0HighHz;   // ... and the highest
  };

  // fa, fb: offsets from the centre frequency (Hz) of the part of the band to search
  // (tone 0 of a frame between fa and fb - bw); bw: frame width, Hz; period: s.
  inline std::vector<Slice> planSlices (double fa, double fb, double bw, int period)
  {
    std::vector<Slice> slices;
    if (period <= 0 || bw <= 0.0 || fb - fa < bw) return slices;
    double const df = 1.0 / period;
    double const step = SliceHighHz - SliceLowHz - bw - 10.0;
    if (step <= 0.0) return slices;
    double const top = fb - bw;                   // highest tone 0 searched
    int const n = std::max (1, int (std::ceil ((top - fa) / step + 1e-9)));
    for (int m = 0; m < n; ++m)
      {
        double const f0 = fa + m * step;          // lowest tone 0 of this slice
        double const f1 = std::min (f0 + step, top);
        Slice s;
        s.index = m;
        s.kLo = std::llround (std::floor ((f0 - SliceLowHz) / df));
        double const base = s.kLo * df;           // audio 0 Hz of the slice
        s.nfa = int (std::lround (f0 - base));
        s.nfb = std::min (int (std::lround (SliceHighHz)),
                          int (std::lround (f1 + 10.0 - base + bw)) + 5);
        s.tone0LowHz = f0;
        s.tone0HighHz = f1;
        slices.push_back (s);
      }
    return slices;
  }

  // The order in which to search them: slices with a band one frame wide that stands
  // well above the rest (the strongest first, at most half of them), then the others
  // in turn from 'next' on, so that a wide band is searched where something is and
  // the quiet parts are reached over the following periods.  One slice in turn always
  // comes second, so that a band busy all the time cannot keep the others waiting
  // for ever (as dub2scan in QMAP, dub28).
  //
  // power: average power per spectrum bin over the searched band, from fa (bin 0) up,
  // binHz apart.  Returns the slice indices in search order.
  inline std::vector<int> orderSlices (std::vector<Slice> const& slices,
                                       std::vector<float> const& power, double fa, double binHz,
                                       double bw, int next, std::vector<bool> * inTurn = nullptr)
  {
    int const n = int (slices.size ());
    std::vector<int> order;
    if (!n) return order;
    std::vector<double> z (n, 0.0), zthr (n, 1e30);
    int const nbb = std::max (1, int (std::lround (bw / binHz)));
    int const nbm = int (power.size ()) - nbb + 1;
    if (nbm >= 10)
      {
        // power of every band one frame wide, by running sum
        std::vector<double> bm (nbm);
        double sum = 0.0;
        for (int i = 0; i < nbb; ++i) sum += power[i];
        for (int i = 0; i < nbm; ++i)
          {
            bm[i] = sum / nbb;
            if (i + nbb < int (power.size ())) sum += power[i + nbb] - power[i];
          }
        auto quant = [] (std::vector<double> v, double q) {
          auto const k = std::size_t (q * (v.size () - 1));
          std::nth_element (v.begin (), v.begin () + k, v.end ());
          return v[k];
        };
        double const med = quant (bm, 0.5);
        std::vector<double> dev (nbm);
        for (int i = 0; i < nbm; ++i) dev[i] = std::abs (bm[i] - med);
        double const mad = quant (dev, 0.5);
        if (mad > 0.0)
          {
            for (int k = 0; k < n; ++k)
              {
                int const i = std::max (0, int (std::lround ((slices[k].tone0LowHz - fa) / binHz)));
                int const j = std::min (nbm - 1, int (std::lround ((slices[k].tone0HighHz - fa) / binHz)));
                if (j < i) continue;
                double const top = *std::max_element (bm.begin () + i, bm.begin () + j + 1);
                z[k] = (top - med) / (1.4826 * mad);
                int const nw = std::max (2, (j - i + 1) / nbb);
                zthr[k] = std::max (3.0, 1.0 + std::sqrt (2.0 * std::log (double (nw))));
              }
          }
      }
    std::vector<bool> taken (n, false);
    std::vector<int> busy;
    for (int b = 0; b < n / 2; ++b)
      {
        int best = -1;
        for (int k = 0; k < n; ++k)
          if (!taken[k] && (best < 0 || z[k] - zthr[k] > z[best] - zthr[best])) best = k;
        if (best < 0 || z[best] < zthr[best]) break;
        busy.push_back (best);
        taken[best] = true;
      }
    std::vector<int> rot;
    next = ((next % n) + n) % n;
    for (int k = 0; k < n; ++k)
      {
        int const i = (next + k) % n;
        if (!taken[i]) rot.push_back (i);
      }
    if (inTurn)
      {
        inTurn->assign (n, false);
        for (int i : rot) (*inTurn)[i] = true;
      }
    // busy[0], rot[0], busy[1..], rot[1..]
    std::size_t ib = 0, ir = 0;
    if (ib < busy.size ()) order.push_back (busy[ib++]);
    if (ir < rot.size ()) order.push_back (rot[ir++]);
    while (ib < busy.size ()) order.push_back (busy[ib++]);
    while (ir < rot.size ()) order.push_back (rot[ir++]);
    return order;
  }

  // Absolute RF frequency (Hz) of a decode at audio frequency freqHz of slice s.
  inline double sliceRfHz (Slice const& s, double centreHz, int period, double freqHz)
  {
    return centreHz + s.kLo * (1.0 / period) + freqHz;
  }
}

#endif
