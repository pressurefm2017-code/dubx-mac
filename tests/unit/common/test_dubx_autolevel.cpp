// The automatic level of the waterfall and the spectrum panel (widgets/DubxAutoLevel.hpp) on
// made-up rows: noise of 1 ... 64 averaged spectra at any level, weak and strong signals,
// crowded bands, level jumps.  What is checked is what the operator sees: the colour of the
// noise, how far a weak signal stands out of it, and that nothing pumps.

#include <QtTest>

#include <cmath>
#include <random>
#include <vector>

#include "widgets/DubxAutoLevel.hpp"

namespace
{
  // one row of n pixels of noise in dB: the mean of `looks` spectra at `level` dB
  std::vector<float> noiseRow (std::mt19937& rng, int n, int looks, double level)
  {
    std::exponential_distribution<double> power {1.};
    std::vector<float> row (n);
    for (auto& v : row)
      {
        double sum = 0.;
        for (int k = 0; k < looks; ++k) sum += power (rng);
        v = float (level + 10.*std::log10 (sum/looks));
      }
    return row;
  }

  // the same with a steady carrier in one pixel, `snr` times the mean noise power of the pixel
  void addCarrier (std::mt19937& rng, std::vector<float>& row, int pixel, int looks, double level, double snr)
  {
    std::exponential_distribution<double> power {1.};
    double sum = 0.;
    for (int k = 0; k < looks; ++k) sum += power (rng);
    row[pixel] = float (level + 10.*std::log10 (sum/looks + snr));
  }

  double median (std::vector<float> v)
  {
    std::nth_element (v.begin (), v.begin () + v.size ()/2, v.end ());
    return v[v.size ()/2];
  }

  // the colours of dub38's Auto: the median at 45 and the 10-90 % spread over 50 colours
  struct Before
  {
    double med {0.};
    double spread {1.};
    void feed (std::vector<float> v)
    {
      std::sort (v.begin (), v.end ());
      med = v[v.size ()/2];
      spread = std::max (0.3, double (v[v.size ()*9/10] - v[v.size ()/10]));
    }
    double colour (double dB) const {return 45. + 50.*(dB - med)/spread;}
  };
}

class TestDubxAutoLevel
  : public QObject
{
  Q_OBJECT

private:
  Q_SLOT void theNoiseIsOneQuietColourAtAnyLevelAndAveraging ()
  {
    std::mt19937 rng {20261208};
    std::vector<float> work;
    for (int looks : {1, 2, 4, 16, 64})
      for (double level : {-60., 0., 35.})
        {
          DubxAutoLevel level_;
          for (int i = 0; i < 40; ++i)
            {
              auto const row = noiseRow (rng, 1200, looks, level);
              level_.feed (DubxAutoLevel::measure (row.data (), int (row.size ()), work), 0.2);
            }
          auto const row = noiseRow (rng, 20000, looks, level);
          double sum = 0.;
          int bright = 0;
          int black = 0;
          for (float v : row)
            {
              double const c = std::min (254., std::max (0., level_.colour (v)));
              sum += c;
              if (c > 120.) ++bright;
              if (c <= 0.) ++black;
            }
          double const mean = sum/row.size ();
          double const middle = level_.colour (median (row));
          auto const what = QString {"%1 looks at %2 dB: middle %3, mean %4, bright %5 %, black %6 %"}
            .arg (looks).arg (level).arg (middle, 0, 'f', 1).arg (mean, 0, 'f', 1)
            .arg (100.*bright/row.size (), 0, 'f', 2).arg (100.*black/row.size (), 0, 'f', 2);
          QVERIFY2 (std::fabs (middle - DubxAutoLevel::floorColour) < 3., qPrintable (what));
          QVERIFY2 (mean > 22. && mean < 42., qPrintable (what));       // dark, not black
          QVERIFY2 (bright < 0.012*row.size (), qPrintable (what));     // no sparkle
          QVERIFY2 (black < 0.05*row.size (), qPrintable (what));       // few holes (a single spectrum: 4 %)
        }
  }

  Q_SLOT void aWeakCarrierStandsOutOfAveragedNoiseMoreThanBefore ()
  {
    // a carrier at half the noise power of its pixel (-3 dB): invisible in one row, a line to
    // the eye over many.  The eye averages along the line: what counts is the mean colour of
    // the line against that of the background, in units of the background's own scatter.
    // The more spectra a pixel averages, the more the new colours help; with a single one the
    // lower half of the noise carries more, and the loss there is kept small.
    std::mt19937 rng {7};
    std::vector<float> work;
    struct Case {int looks; double least;};
    for (auto const& c : {Case {1, 0.85}, Case {4, 1.0}, Case {16, 1.1}, Case {64, 1.15}})
      {
        DubxAutoLevel now;
        Before before;
        double lineNow = 0., groundNow = 0., groundNow2 = 0.;
        double lineBefore = 0., groundBefore = 0., groundBefore2 = 0.;
        int const rows = 3000;
        int const n = 1000;
        for (int i = 0; i < rows + 40; ++i)
          {
            auto row = noiseRow (rng, n, c.looks, 12.);
            addCarrier (rng, row, 500, c.looks, 12., 0.5);
            now.feed (DubxAutoLevel::measure (row.data (), n, work), 0.2);
            before.feed (row);
            if (i < 40) continue;
            auto clip = [] (double v) {return std::min (254., std::max (0., v));};
            lineNow += clip (now.colour (row[500]));
            lineBefore += clip (before.colour (row[500]));
            for (int k = 100; k < 120; ++k)
              {
                double const a = clip (now.colour (row[k]));
                double const b = clip (before.colour (row[k]));
                groundNow += a; groundNow2 += a*a;
                groundBefore += b; groundBefore2 += b*b;
              }
          }
        int const g = rows*20;
        double const meanNow = groundNow/g;
        double const meanBefore = groundBefore/g;
        double const scatterNow = std::sqrt (groundNow2/g - meanNow*meanNow);
        double const scatterBefore = std::sqrt (groundBefore2/g - meanBefore*meanBefore);
        double const stepNow = lineNow/rows - meanNow;
        double const stepBefore = lineBefore/rows - meanBefore;
        auto const what = QString {"%1 spectra per pixel: the line is %2 colours over the ground (was %3), %4 of its scatter (was %5)"}
          .arg (c.looks).arg (stepNow, 0, 'f', 1).arg (stepBefore, 0, 'f', 1)
          .arg (stepNow/scatterNow, 0, 'f', 2).arg (stepBefore/scatterBefore, 0, 'f', 2);
        qInfo ().noquote () << what;
        QVERIFY2 (stepNow/scatterNow > c.least*stepBefore/scatterBefore, qPrintable (what));
      }
  }

  Q_SLOT void aCrowdedBandKeepsItsNoiseAndItsContrast ()
  {
    // 45 % of the band under signals 10 ... 30 dB over the noise (a contest, a pile-up)
    std::mt19937 rng {99};
    std::vector<float> work;
    std::uniform_real_distribution<double> strength {10., 1000.};
    for (int looks : {2, 8, 32})
      {
        DubxAutoLevel now;
        Before before;
        std::vector<float> clean;
        for (int i = 0; i < 40; ++i)
          {
            auto row = noiseRow (rng, 1500, looks, -20.);
            clean = row;
            for (int k = 0; k < 1500; ++k)
              if ((k/25)%20 < 9) addCarrier (rng, row, k, looks, -20., strength (rng));
            now.feed (DubxAutoLevel::measure (row.data (), int (row.size ()), work), 0.2);
            before.feed (row);
          }
        auto const quiet = DubxAutoLevel::measure (clean.data (), int (clean.size ()), work);
        double const middleNow = now.colour (median (clean));
        double const middleBefore = before.colour (median (clean));
        double const stepNow = now.colour (quiet.floor + 2.*quiet.sigma) - now.colour (quiet.floor);
        double const stepBefore = before.colour (quiet.floor + 2.*quiet.sigma) - before.colour (quiet.floor);
        auto const what = QString {"%1 looks: noise at colour %2 (was %3), two ripples over it are %4 colours (were %5)"}
          .arg (looks).arg (middleNow, 0, 'f', 1).arg (middleBefore, 0, 'f', 1)
          .arg (stepNow, 0, 'f', 1).arg (stepBefore, 0, 'f', 1);
        qInfo ().noquote () << what;
        QVERIFY2 (std::fabs (middleNow - DubxAutoLevel::floorColour) < 10., qPrintable (what));
        QVERIFY2 (stepNow > 0.7*(DubxAutoLevel::liftToColour - DubxAutoLevel::floorColour), qPrintable (what));
        QVERIFY2 (stepNow > 2.*stepBefore, qPrintable (what));
      }
  }

  Q_SLOT void aNewLevelIsThereInThreeRowsAndAStrayRowIsIgnored ()
  {
    std::mt19937 rng {5};
    std::vector<float> work;
    DubxAutoLevel level;
    for (int i = 0; i < 30; ++i)
      {
        auto const row = noiseRow (rng, 1000, 8, 0.);
        level.feed (DubxAutoLevel::measure (row.data (), 1000, work), 0.3);
      }
    double const settled = level.floor ();

    // a static crash: one row 20 dB up
    auto const crash = noiseRow (rng, 1000, 8, 20.);
    level.feed (DubxAutoLevel::measure (crash.data (), 1000, work), 0.3);
    QCOMPARE (level.floor (), settled);
    auto const after = noiseRow (rng, 1000, 8, 0.);
    level.feed (DubxAutoLevel::measure (after.data (), 1000, work), 0.3);
    QVERIFY (std::fabs (level.floor () - settled) < 0.2);

    // the preamplifier: 25 dB up and staying there
    for (int i = 0; i < 3; ++i)
      {
        auto const row = noiseRow (rng, 1000, 8, 25.);
        level.feed (DubxAutoLevel::measure (row.data (), 1000, work), 0.3);
      }
    auto const row = noiseRow (rng, 4000, 8, 25.);
    double const middle = level.colour (median (row));
    QVERIFY2 (std::fabs (middle - DubxAutoLevel::floorColour) < 6., qPrintable (QString::number (middle)));
  }

  Q_SLOT void aSteadyBandDoesNotPump ()
  {
    // noise only, then a slow fade of 3 dB and back over 20 seconds: the colour of the noise
    // stays within half a ripple step and never moves by more than three colours from one row
    // to the next
    std::mt19937 rng {11};
    std::vector<float> work;
    DubxAutoLevel level;
    double last = 0.;
    for (int i = 0; i < 260; ++i)
      {
        double const fade = i < 80 ? 0. : 1.5 - 1.5*std::cos ((i - 80)*M_PI/50.);
        auto const row = noiseRow (rng, 1000, 8, -fade);
        level.feed (DubxAutoLevel::measure (row.data (), 1000, work), 0.2);
        double const middle = level.colour (-fade - 0.18);      // the median of 8 spectra is 0.18 dB under the mean
        if (i > 40)
          {
            QVERIFY2 (std::fabs (middle - DubxAutoLevel::floorColour) < 12., qPrintable (QString {"row %1: %2"}.arg (i).arg (middle)));
            QVERIFY2 (std::fabs (middle - last) < 3., qPrintable (QString {"row %1: %2 after %3"}.arg (i).arg (middle).arg (last)));
          }
        last = middle;
      }
  }

  Q_SLOT void markersAndGapsAreNotLevels ()
  {
    std::mt19937 rng {3};
    std::vector<float> work;
    auto row = noiseRow (rng, 600, 4, 5.);
    auto const clean = DubxAutoLevel::measure (row.data (), 600, work);
    for (int i = 0; i < 600; i += 7) row[i] = i%2 ? 1.e30f : std::nanf ("");
    auto const holes = DubxAutoLevel::measure (row.data (), 600, work);
    QVERIFY (clean.valid && holes.valid);
    QVERIFY (std::fabs (clean.floor - holes.floor) < 0.3);
    std::vector<float> marks (600, 2.e30f);
    QVERIFY (!DubxAutoLevel::measure (marks.data (), 600, work).valid);
    QVERIFY (!DubxAutoLevel::measure (row.data (), 8, work).valid);

    DubxAutoLevel level;
    QVERIFY (!level.ready ());
    level.feed (DubxAutoLevel::measure (marks.data (), 600, work), 1.);
    QVERIFY (!level.ready ());
    level.feed (clean, 1.);
    QVERIFY (level.ready ());
    QCOMPARE (level.floor (), clean.floor);
  }

  Q_SLOT void strongSignalsKeepTheirOwnColours ()
  {
    // heavy averaging: a ripple of half a dB.  Signals 10, 20, 30 and 40 dB over the noise are
    // four colours and none of them is white; the scale ends 50 dB and more over the knee.
    std::mt19937 rng {21};
    std::vector<float> work;
    for (int looks : {1, 8, 64})
      {
        DubxAutoLevel level;
        for (int i = 0; i < 20; ++i)
          {
            auto const row = noiseRow (rng, 2000, looks, 0.);
            level.feed (DubxAutoLevel::measure (row.data (), 2000, work), 0.2);
          }
        double const knee = level.floor () + DubxAutoLevel::kneeRipples*level.sigma ();
        double last = level.colour (knee);
        QVERIFY (std::fabs (last - DubxAutoLevel::kneeColour) < 1.e-6);
        for (double over : {10., 20., 30., 40.})
          {
            double const c = level.colour (knee + over);
            auto const what = QString {"%1 looks, %2 dB over the knee: colour %3 after %4"}.arg (looks).arg (over).arg (c).arg (last);
            QVERIFY2 (c > last + 6. && c < 246., qPrintable (what));
            last = c;
          }
        QVERIFY (level.colour (knee + 90.) > 252.);
        QVERIFY (level.colour (knee + 500.) <= 254.);
        // ... and the curve has no step at the floor or at the knee
        QVERIFY (std::fabs (level.colour (level.floor () - 1.e-6) - level.colour (level.floor () + 1.e-6)) < 1.e-3);
        QVERIFY (std::fabs (level.colour (knee - 1.e-6) - level.colour (knee + 1.e-6)) < 1.e-3);
      }
  }

  Q_SLOT void theSlidingAverageCalmsTheNoiseAndKeepsALine ()
  {
    std::mt19937 rng {8};
    std::vector<float> kept;
    std::exponential_distribution<double> power {1.};
    double sum = 0., sum2 = 0., line = 0.;
    int count = 0;
    int const rows = 2000;
    for (int i = 0; i < rows; ++i)
      {
        std::vector<float> row (400);
        for (auto& v : row) v = float (power (rng));
        row[200] += 3.f;                            // a steady carrier
        if (i == 700) for (auto& v : row) v = 1.e30f;         // a row of markers passes untouched
        DubxAutoLevel::smooth (row.data (), 400, kept);
        if (i == 700) {for (float v : row) QCOMPARE (v, 1.e30f); continue;}
        if (i < 20) continue;
        for (int k = 0; k < 100; ++k, ++count) {sum += row[k]; sum2 += double (row[k])*row[k];}
        line += row[200];
      }
    double const mean = sum/count;
    double const ripple = std::sqrt (sum2/count - mean*mean);
    // the mean power stays, the ripple of one spectrum (1) falls to that of three (0.58)
    QVERIFY2 (std::fabs (mean - 1.) < 0.02, qPrintable (QString::number (mean)));
    QVERIFY2 (std::fabs (ripple - std::sqrt (DubxAutoLevel::rowShare/(2. - DubxAutoLevel::rowShare))) < 0.02, qPrintable (QString::number (ripple)));
    QVERIFY2 (std::fabs (line/(rows - 21) - 4.) < 0.06, qPrintable (QString::number (line/(rows - 21))));
    // another width (a resized plot, another zoom): the average starts anew
    std::vector<float> narrow (300, 5.f);
    DubxAutoLevel::smooth (narrow.data (), 300, kept);
    for (float v : narrow) QCOMPARE (v, 5.f);
  }

  Q_SLOT void theSpectrumPanelComesCloseOnAQuietBandAndMakesRoomForAStrongSignal ()
  {
    // a long average on a quiet band: 10 dB over the panel, a bump of 1 dB is a tenth of it
    QCOMPARE (DubxAutoLevel::span (1.2, 0.3, 10., 55., 190.), 10.);
    // the newest spectrum alone, ripple 2 dB: ten ripples
    QCOMPARE (DubxAutoLevel::span (7., 2., 10., 55., 190.), 20.);
    // a strong signal: its height and a tenth
    QCOMPARE (DubxAutoLevel::span (40., 2., 10., 55., 190.), 44.);
    // a low panel keeps 10 dB at 22 pixels unless a signal needs the room
    QCOMPARE (DubxAutoLevel::span (3., 4., 10., 14.6, 190.), 14.6);
    QCOMPARE (DubxAutoLevel::span (30., 4., 10., 14.6, 190.), 33.);
    // ... and a panel too low for 10 dB at 22 pixels shows what it can
    QCOMPARE (DubxAutoLevel::span (1., 0.2, 10., 8., 190.), 8.);
    // never more than the panel can show
    QCOMPARE (DubxAutoLevel::span (500., 1., 10., 55., 190.), 190.);
  }
};

QTEST_APPLESS_MAIN (TestDubxAutoLevel);

#include "test_dubx_autolevel.moc"
