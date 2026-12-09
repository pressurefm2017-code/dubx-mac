#ifndef DUBX_AUTO_LEVEL_HPP_
#define DUBX_AUTO_LEVEL_HPP_

// The automatic brightness and contrast of the waterfall and the range of the spectrum panel
// (the "Auto" box of the waterfall controls), for the audio waterfall and the wideband one.
//
// What it is for: the weakest signals have to show and the picture has to stay easy on the
// eyes whatever the audio level, the averaging, the zoom and the band are.  A row of the
// waterfall is mostly noise, so the noise itself is the reference:
//
//  - its middle (the floor) is always painted the same dark colour, a little above black, and
//    the noise around it gets few colours: the background is an even, quiet, dark texture and
//    never a bright, grainy or black sheet;
//  - the colours go where the signals are.  Up to one ripple of the noise over the floor a
//    pixel is most likely noise and a ripple is a small step of colour; from two ripples on it
//    hardly is noise any more and a ripple is a step two and a half times as large, so what
//    rises out of the noise is lifted out of the background.  (Measured on made-up noise with
//    the program's palette against one straight line for all of it: the grain of the background
//    is half as strong, a line 3 dB under the noise of its pixel stands out of that grain as
//    much as before, a line as strong as the noise or 3 dB over it stands out up to twice as
//    much.)  What lies under the floor gets fewer colours still;
//  - the unit is the ripple of the noise, not a dB: one ripple over the floor always is the
//    same step of colour, with one FFT bin per pixel and no averaging (a ripple of 4 dB) as
//    with heavy averaging (a fraction of a dB), where a signal 1 dB over the noise is a clear
//    line and is painted as one;
//  - signals may fill half of the band (a contest on FT8, a pile-up): the floor and the ripple
//    are taken from the part of the row that is noise, not from all of it, so strong or many
//    signals neither darken the picture nor flatten its contrast;
//  - strong signals share the upper part of the scale by their level in dB instead of all
//    ending in white, and every row is drawn as half itself and half the rows before it, which
//    takes 40 % of the ripple out of the noise without slowing the waterfall down;
//  - the level follows within a second or so, smoothly, so nothing pumps or flickers; a new level
//    altogether - another band, the preamplifier, the receiver's AGC - is taken over with its
//    second row, and one stray row (a static crash) is not followed at all.
//
// No Qt in here: the unit test builds it alone.

#include <algorithm>
#include <cmath>
#include <vector>

class DubxAutoLevel
{
public:
  struct Noise
  {
    double floor {0.};          // the middle of the noise
    double sigma {1.};          // its ripple: one standard deviation of the upper half
    bool valid {false};
  };

  // Colours of the palette (0 ... 254).  The floor and a ripple under it:
  static constexpr double floorColour = 30.;
  static constexpr double belowStep = 10.;
  // a ripple over the floor while a pixel is most likely noise (up to liftFrom ripples), and
  // where it hardly is noise any more (from liftTo ripples on); in between the step grows evenly
  static constexpr double noiseStep = 13.;
  static constexpr double signalStep = 32.;
  static constexpr double liftFrom = 1.;
  static constexpr double liftTo = 2.;
  // ... up to five ripples over the floor.  From there on a signal is strong, and the rest of
  // the scale is spread over its level in dB, 63 % of what is left with every 18 dB: 10, 20
  // and 30 dB over the knee are three different colours and white is 50 dB away, so a band
  // full of strong signals is not a white sheet and each of them keeps its structure.
  static constexpr double kneeRipples = 5.;
  static constexpr double kneeDecibels = 18.;
  // The straight line the sliders show under Auto and the operator starts from without it:
  // through the floor, with the mean step of the first three ripples.
  static constexpr double aboveStep = 22.;

  static constexpr double liftFromColour = floorColour + noiseStep*liftFrom;
  static constexpr double liftToColour = liftFromColour + (noiseStep + signalStep)/2.*(liftTo - liftFrom);
  static constexpr double kneeColour = liftToColour + signalStep*(kneeRipples - liftTo);

  // How much of a new row a drawn row is (the rest is the row drawn before it): a sliding
  // average over some three rows.  The waterfall keeps its speed, the noise loses 40 % of its
  // ripple and a steady or repeated tone (a carrier, a sync tone) stands out 1.7 times more.
  // Where the operator averages spectra himself (N Avg of the waterfall) a row is long and
  // quiet already and gets less of the rows before it.
  static constexpr double rowShare = 0.5;
  static double rowShareFor (int averagedSpectra)
  {
    return averagedSpectra <= 2 ? rowShare : averagedSpectra <= 4 ? 0.65 : 0.8;
  }

  // The noise of one row of levels: any unit, dB in practice.  Values that are not numbers or
  // are markers (1.e29 and more) are skipped.  Three times over, what lies more than 2.5
  // ripples over the middle is left out and the rest measured again; the ripple is that of
  // the upper side, but never more than 1.5 times the lower one, which signals cannot widen.
  static Noise measure (float const * level, int n, std::vector<float>& work)
  {
    Noise noise;
    work.clear ();
    work.reserve (n > 0 ? n : 0);
    for (int i = 0; i < n; ++i) if (std::isfinite (level[i]) && level[i] < 1.e29f) work.push_back (level[i]);
    int m = int (work.size ());
    if (m < 16) return noise;
    auto const begin = work.begin ();
    for (int pass = 0; pass < 3; ++pass)
      {
        auto const mid = begin + m/2;
        std::nth_element (begin, mid, begin + m);
        double const median = *mid;
        auto const low = begin + int (m*0.1587);
        std::nth_element (begin, low, mid);
        auto const high = begin + qMinInt (m - 1, int (m*0.8413));
        std::nth_element (mid, high, begin + m);
        double const below = median - *low;
        double const above = *high - median;
        noise.floor = median;
        noise.sigma = std::max (1.e-3, std::min (above, 1.5*below));
        noise.valid = true;
        float const limit = float (median + 2.5*noise.sigma);
        int const kept = int (std::partition (begin, begin + m, [limit] (float v) {return v <= limit;}) - begin);
        if (kept == m || kept < 16) break;
        m = kept;
      }
    return noise;
  }

  void reset () {m_ready = false; m_far = 0;}
  bool ready () const {return m_ready;}
  double floor () const {return m_floor;}
  double sigma () const {return m_sigma;}

  // One more row.  dt is the time since the row before it in seconds, 0 when it is not known
  // (a recording played back as fast as it reads).
  void feed (Noise const& row, double dt)
  {
    if (!row.valid) return;
    if (!m_ready)
      {
        m_floor = row.floor;
        m_sigma = row.sigma;
        m_ready = true;
        m_far = 0;
        return;
      }
    // about a second, and between two and eight rows: one row tells the level of the noise to
    // a twentieth of its ripple, so following it this fast does not flicker
    double rate = dt > 0. ? 1. - std::exp (-dt/1.) : 0.12;
    rate = std::min (0.5, std::max (0.12, rate));
    bool const far = std::fabs (row.floor - m_floor) > 3.*std::max (m_sigma, row.sigma);
    m_far = far ? m_far + 1 : 0;
    if (m_far == 1) return;                     // one stray row: wait for the next
    if (m_far >= 2) rate = 1.;                  // the next is there too: a new level, taken as it is
    m_floor += rate*(row.floor - m_floor);
    m_sigma += rate*(row.sigma - m_sigma);
  }

  // the colour of a level (levels in dB)
  double colour (double level) const
  {
    double const z = (level - m_floor)/m_sigma;
    if (z < 0.) return floorColour + belowStep*z;
    if (z <= liftFrom) return floorColour + noiseStep*z;
    if (z <= liftTo)
      {
        double const u = z - liftFrom;
        return liftFromColour + noiseStep*u + (signalStep - noiseStep)*u*u/(2.*(liftTo - liftFrom));
      }
    if (z <= kneeRipples) return liftToColour + signalStep*(z - liftTo);
    return kneeColour + (254. - kneeColour)*(1. - std::exp (-(z - kneeRipples)*m_sigma/kneeDecibels));
  }

  // One more row into the sliding average of the rows in `kept` (any linear or dB unit, the same
  // for every row); `row` comes back as it is to be drawn.  A row of another length starts anew.
  static void smooth (float * row, int n, std::vector<float>& kept, double share = rowShare)
  {
    if (int (kept.size ()) != n)
      {
        kept.assign (row, row + n);
        return;
      }
    for (int i = 0; i < n; ++i)
      {
        if (!std::isfinite (row[i]) || row[i] > 1.e29f) continue;
        if (std::isfinite (kept[i]) && kept[i] < 1.e29f) row[i] = float (kept[i] + share*(row[i] - kept[i]));
        kept[i] = row[i];
      }
  }

  // The range of a spectrum panel over the noise floor of its curve, in the curve's unit: ten
  // ripples of the curve on a quiet band - between least and quietMost, so a bump of a dB is
  // seen - and more when the strongest signal (peakOverFloor) needs the room, up to most.
  static double span (double peakOverFloor, double sigma, double least, double quietMost, double most)
  {
    double const quiet = std::min (quietMost, std::max (std::min (least, quietMost), 10.*sigma));
    return std::min (most, std::max (quiet, 1.1*peakOverFloor));
  }

private:
  static int qMinInt (int a, int b) {return a < b ? a : b;}

  bool m_ready {false};
  double m_floor {0.};
  double m_sigma {1.};
  int m_far {0};                // rows in a row far from the smoothed floor
};

#endif
