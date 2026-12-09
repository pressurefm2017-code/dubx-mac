#ifndef WIDEBAND_FFT_HPP
#define WIDEBAND_FFT_HPP

// A small in-place radix-2 complex FFT for the wideband waterfall (a few
// transforms a second of up to 65536 points).  The receiver thread uses it so
// that it never calls the FFTW planner, which is not thread-safe and which the
// program's other code calls from the GUI thread.

#include <cmath>
#include <complex>
#include <vector>

namespace wideband
{
  class Fft
  {
  public:
    explicit Fft (int n = 0) { resize (n); }

    int size () const { return n_; }

    void resize (int n)
    {
      if (n == n_) return;
      n_ = n;
      rev_.assign (n, 0);
      tw_.assign (n / 2, {});
      if (n < 2) return;
      int bits = 0;
      while ((1 << bits) < n) ++bits;
      for (int i = 0; i < n; ++i)
        {
          int r = 0;
          for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
          rev_[i] = r;
        }
      double const pi = 3.14159265358979323846;
      for (int i = 0; i < n / 2; ++i)
        tw_[i] = std::complex<float> (float (std::cos (-2 * pi * i / n)), float (std::sin (-2 * pi * i / n)));
    }

    // Forward transform (e^{-i...}) of x[0..n-1]; n must be a power of 2.
    void forward (std::complex<float> * x) const
    {
      int const n = n_;
      for (int i = 0; i < n; ++i) if (i < rev_[i]) std::swap (x[i], x[rev_[i]]);
      for (int len = 2; len <= n; len <<= 1)
        {
          int const half = len / 2, step = n / len;
          for (int i = 0; i < n; i += len)
            for (int j = 0; j < half; ++j)
              {
                auto const t = tw_[j * step] * x[i + j + half];
                x[i + j + half] = x[i + j] - t;
                x[i + j] += t;
              }
        }
    }

    static int powerOf2AtLeast (int n)
    {
      int m = 1;
      while (m < n) m <<= 1;
      return m;
    }

  private:
    int n_ = 0;
    std::vector<int> rev_;
    std::vector<std::complex<float>> tw_;
  };

  // Power spectrum (dB) of the latest n samples, centre frequency in the middle,
  // averaged down to at most maxBins bins.  window: Hann.
  inline std::vector<float> waterfallRow (Fft const& fft, std::vector<std::complex<float>> const& ring,
                                          std::size_t head, int maxBins, int * binsPerOut)
  {
    int const n = fft.size ();
    std::vector<std::complex<float>> x (n);
    double const pi = 3.14159265358979323846;
    std::size_t const rn = ring.size ();
    for (int i = 0; i < n; ++i)
      {
        float const w = float (0.5 - 0.5 * std::cos (2 * pi * i / n));
        x[i] = ring[(head + rn - n + i) % rn] * w;
      }
    fft.forward (x.data ());
    int group = 1;
    while (n / group > maxBins) group <<= 1;
    int const nout = n / group;
    std::vector<float> out (nout);
    for (int o = 0; o < nout; ++o)
      {
        double p = 0.0;
        for (int g = 0; g < group; ++g)
          {
            int const k = (o * group + g + n / 2) % n;   // fftshift: -fs/2 first
            p += std::norm (x[k]);
          }
        out[o] = float (10.0 * std::log10 (p / group / double (n) + 1e-20));
      }
    if (binsPerOut) *binsPerOut = group;
    return out;
  }
}

#endif
