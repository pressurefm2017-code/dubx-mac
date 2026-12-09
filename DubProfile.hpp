#ifndef DUB_PROFILE_HPP
#define DUB_PROFILE_HPP

#if __has_include(<QString>)   // (lib/stream_slot_audio.cpp includes this without Qt)
#include <QString>
#define DUB_PROFILE_HAS_QT 1
#endif

// Frame parameters of DUB-<period><submode>: the 1024-tone DUB2 frame where it
// fits in 2 kHz, the 64-tone frame otherwise (lib/dub/gendub.f90 dub_profile).
extern "C" void dub_profile_ (int * ntrperiod, int * nsubmode, int * nsps, int * nsym, int * ntones,
                              double * toneSpacing);

struct DubProfile
{
  int nsps;     // samples per symbol at 12000 Hz
  int nsym;     // symbols per frame
  int ntones;   // tones in the signal; bandwidth = ntones * toneSpacing
  double toneSpacing;   // Hz
};

inline DubProfile dubProfile (double trPeriod, int subMode)
{
  int period = int (trPeriod);
  DubProfile p;
  dub_profile_ (&period, &subMode, &p.nsps, &p.nsym, &p.ntones, &p.toneSpacing);
  return p;
}

// DUB-HF: the 16-tone frame 50 Hz wide for 15 s periods (letter N of lib/dub/dub_frame.f90 dub_mult)
constexpr int DUB_HF_SUBMODE = 13;
// ... and its position in the Submode box: before A
constexpr int DUB_HF_POSITION = -1;

#ifdef DUB_PROFILE_HAS_QT
// "15A", "30B", ... or "HF"
inline QString dubSubmodeName (double trPeriod, int subMode)
{
  if (DUB_HF_SUBMODE == subMode) return QStringLiteral ("HF");
  return QString::number (int (trPeriod)) + QChar ('A' + subMode);
}
#endif

#endif
