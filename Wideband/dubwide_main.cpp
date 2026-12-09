// dubwide: decoder process of the DUB wideband mode (dub39).
//
// DUBX starts several of these (one per processor core it can spare) and talks
// to each through its standard input and output, one line a command:
//
//   fft KEY SERIAL THREADS
//       Turn the period of I/Q in shared-memory segment KEY (wideband::SharedHeader,
//       state IqComplete, serial SERIAL) into its spectrum, in place.
//       Answer: "fftdone KEY SERIAL MS" or "fftfail KEY SERIAL REASON".
//   slice JOB KEY SERIAL KLO NFA NFB SUBMODE UTC EFFORT MAXDRIFT EME BUDGET DOP1 DOP2 MYCALL HISCALL HISGRID
//       Take 6 kHz of the spectrum from bin KLO (relative to the centre) as a
//       12 kHz audio period and run the DUB decoder on it, searching NFA..NFB Hz,
//       for at most BUDGET seconds, after taking out a Doppler drift of DOP1 Hz/s
//       (at the period start) and DOP2 Hz/s/s.  Empty calls are written "-".
//       Answer: "dec JOB SNR DT FREQ MESSAGE" for each decode, then
//       "done JOB NDEC MS", or "skip JOB REASON" if the segment has moved on.
//   reset   forget callers and averages
//   quit
//
// Each process has one DUB decoder; the decoder keeps state in Fortran
// modules, which is why the work is spread over processes, not threads.

#include <QByteArray>
#include <QElapsedTimer>
#include <QSharedMemory>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <fftw3.h>

#include "WidebandShared.hpp"

extern "C" {
  int dubwide_slice (short const * iwave, int npts, int period, int submode, int utc, int nfa, int nfb,
                     int effort, int maxdrift, int eme, double dop1, double dop2,
                     char const * mycall, char const * hiscall,
                     char const * hisgrid);
  void dubwide_result (int i, float * snr, float * dt, float * f, char * msg37);
  void dubwide_reset ();
}

namespace
{
  using wideband::SharedHeader;

  struct Segment
  {
    std::unique_ptr<QSharedMemory> mem;
    SharedHeader * header () { return static_cast<SharedHeader *> (mem->data ()); }
    std::complex<float> * samples ()
    {
      return reinterpret_cast<std::complex<float> *> (static_cast<char *> (mem->data ()) + wideband::HeaderBytes);
    }
  };

  std::map<std::string, Segment> segments;

  // The segment KEY, attached (again, if DUBX has made it anew at another size)
  Segment * attach (std::string const& key)
  {
    auto& s = segments[key];
    if (!s.mem)
      {
        s.mem.reset (new QSharedMemory);
        s.mem->setKey (QString::fromStdString (key));
      }
    if (s.mem->isAttached ())
      {
        auto const * h = s.header ();
        if (h->magic == wideband::SharedMagic
            && wideband::segmentBytes (h->nsamples) <= std::size_t (s.mem->size ()))
          return &s;
        s.mem->detach ();
      }
    if (!s.mem->attach (QSharedMemory::ReadWrite)) return nullptr;
    auto const * h = s.header ();
    if (std::size_t (s.mem->size ()) < wideband::HeaderBytes || h->magic != wideband::SharedMagic
        || h->version != wideband::SharedVersion
        || wideband::segmentBytes (h->nsamples) > std::size_t (s.mem->size ()))
      {
        s.mem->detach ();
        return nullptr;
      }
    return &s;
  }

  void say (std::string const& line)
  {
    std::fputs (line.c_str (), stdout);
    std::fputc ('\n', stdout);
    std::fflush (stdout);
  }

  void doFft (QStringList const& a)
  {
    if (a.size () < 4) return;
    auto const key = a[1].toStdString ();
    auto const serial = a[2].toULongLong ();
    int const threads = std::max (1, a[3].toInt ());
    auto fail = [&] (char const * why) {
      say ("fftfail " + key + ' ' + std::to_string (serial) + ' ' + why);
    };
    auto * s = attach (key);
    if (!s) return fail ("noattach");
    auto * h = s->header ();
    if (!s->mem->lock ()) return fail ("nolock");
    bool const ok = h->serial == serial && h->state == wideband::IqComplete;
    if (ok) h->state = wideband::Transforming;
    s->mem->unlock ();
    if (!ok) return fail ("state");

    QElapsedTimer t;
    t.start ();
    auto * x = reinterpret_cast<fftwf_complex *> (s->samples ());
    int const n = int (h->nsamples);
#ifdef DUBWIDE_FFTW_THREADS
    static bool threadsReady = fftwf_init_threads () != 0;
    if (threadsReady) fftwf_plan_with_nthreads (threads);
#else
    (void) threads;
#endif
    // FFTW_ESTIMATE leaves the data alone while planning; a new plan each period
    // costs little next to the transform itself
    fftwf_plan plan = fftwf_plan_dft_1d (n, x, x, FFTW_FORWARD, FFTW_ESTIMATE);
    if (!plan)
      {
        h->state = wideband::Failed;
        return fail ("plan");
      }
    fftwf_execute (plan);
    fftwf_destroy_plan (plan);

    if (!s->mem->lock ()) return fail ("nolock");
    bool const still = h->serial == serial;
    if (still) h->state = wideband::SpectrumReady;
    s->mem->unlock ();
    if (!still) return fail ("overwritten");
    say ("fftdone " + key + ' ' + std::to_string (serial) + ' ' + std::to_string (t.elapsed ()));
  }

  // 12 kHz audio of one slice: bins kLo .. kLo + M/2 of the spectrum at 0 .. 6000 Hz
  struct Audio
  {
    int m = 0;
    std::vector<std::complex<float>> spec;
    std::vector<float> x;
    std::vector<short> pcm;
    fftwf_plan plan = nullptr;

    void size (int npts)
    {
      if (npts == m) return;
      if (plan) fftwf_destroy_plan (plan);
      m = npts;
      spec.assign (m / 2 + 1, {});
      x.assign (m, 0.f);
      pcm.assign (m, 0);
      plan = fftwf_plan_dft_c2r_1d (m, reinterpret_cast<fftwf_complex *> (spec.data ()), x.data (),
                                    FFTW_ESTIMATE);
    }
  } audio;

  // Scale to 16 bits: the noise (the median of |x|) at about 200, as a sound card at a
  // normal level gives, with the peaks kept below full scale.
  void toPcm ()
  {
    std::vector<float> a (audio.x.size ());
    for (std::size_t i = 0; i < a.size (); ++i) a[i] = std::abs (audio.x[i]);
    auto mid = a.begin () + a.size () / 2;
    std::nth_element (a.begin (), mid, a.end ());
    float const med = *mid;
    float const peak = *std::max_element (a.begin (), a.end ());
    float scale = med > 0.f ? 200.f / med : 1.f;
    if (peak * scale > 32000.f) scale = 32000.f / peak;
    for (std::size_t i = 0; i < audio.x.size (); ++i)
      {
        float const v = std::round (audio.x[i] * scale);
        audio.pcm[i] = short (std::max (-32767.f, std::min (32767.f, v)));
      }
  }

  void call12 (QString const& s, char * dest, int len)
  {
    std::memset (dest, ' ', len);
    if (s == QLatin1String ("-")) return;
    auto const b = s.toLatin1 ();
    std::memcpy (dest, b.constData (), std::min (len, int (b.size ())));
  }

  void doSlice (QStringList const& a)
  {
    if (a.size () < 18) return;
    auto const job = a[1].toStdString ();
    auto const key = a[2].toStdString ();
    auto const serial = a[3].toULongLong ();
    qint64 const kLo = a[4].toLongLong ();
    int const nfa = a[5].toInt ();
    int const nfb = a[6].toInt ();
    int const submode = a[7].toInt ();
    int const utc = a[8].toInt ();
    int const effort = a[9].toInt ();
    int const maxdrift = a[10].toInt ();
    int const eme = a[11].toInt ();
    double const budget = a[12].toDouble ();
    double const dop1 = a[13].toDouble ();
    double const dop2 = a[14].toDouble ();
    char mycall[12], hiscall[12], hisgrid[6];
    call12 (a[15], mycall, 12);
    call12 (a[16], hiscall, 12);
    call12 (a[17], hisgrid, 6);

    QElapsedTimer t;
    t.start ();
    auto * s = attach (key);
    if (!s) return say ("skip " + job + " noattach");
    auto * h = s->header ();
    int period = 0;
    qint64 n = 0;
    {
      if (!s->mem->lock ()) return say ("skip " + job + " nolock");
      bool const ok = h->serial == serial && h->state == wideband::SpectrumReady;
      period = h->period;
      n = h->nsamples;
      if (ok)
        {
          int const m = period * 12000;
          audio.size (m);
          auto const * X = s->samples ();
          audio.spec[0] = {};
          for (int j = 1; j < m / 2; ++j)
            {
              qint64 k = (kLo + j) % n;
              if (k < 0) k += n;
              audio.spec[j] = X[k];
            }
          audio.spec[m / 2] = {};
        }
      s->mem->unlock ();
      if (!ok) return say ("skip " + job + " state");
    }
    fftwf_execute (audio.plan);
    toPcm ();

    if (budget > 0.0) qputenv ("DUB_BUDGET", QByteArray::number (std::max (0.3, budget), 'f', 2));
    else qunsetenv ("DUB_BUDGET");
    int const nd = dubwide_slice (audio.pcm.data (), audio.m, period, submode, utc, nfa, nfb,
                                  effort, maxdrift, eme, dop1, dop2, mycall, hiscall, hisgrid);
    for (int i = 1; i <= nd; ++i)
      {
        float snr, dt, f;
        char msg[38];
        dubwide_result (i, &snr, &dt, &f, msg);
        msg[37] = 0;
        std::string text {msg};
        text.erase (text.find_last_not_of (' ') + 1);
        char head[96];
        std::snprintf (head, sizeof head, "dec %s %.1f %.2f %.2f ", job.c_str (), snr, dt, f);
        say (head + text);
      }
    say ("done " + job + ' ' + std::to_string (std::max (0, nd)) + ' ' + std::to_string (t.elapsed ()));
  }
}

int main (int argc, char * argv[])
{
  if (argc > 1 && std::string {argv[1]} == "--version")
    {
      say ("dubwide 1");
      return 0;
    }
  std::string line;
  say ("ready");
  while (std::getline (std::cin, line))
    {
      if (!line.empty () && line.back () == '\r') line.pop_back ();
      auto const args = QString::fromStdString (line).split (' ', Qt::SkipEmptyParts);
      if (args.isEmpty ()) continue;
      auto const& cmd = args[0];
      if (cmd == QLatin1String ("fft")) doFft (args);
      else if (cmd == QLatin1String ("slice")) doSlice (args);
      else if (cmd == QLatin1String ("reset")) { dubwide_reset (); say ("resetdone"); }
      else if (cmd == QLatin1String ("quit")) break;
    }
  for (auto& s : segments) if (s.second.mem && s.second.mem->isAttached ()) s.second.mem->detach ();
  return 0;
}
