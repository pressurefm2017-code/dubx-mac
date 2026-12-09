// The automatic level through the real plot (widgets/plotter.cpp, plotter_wideband.cpp): rows
// of made-up noise with weak and strong carriers go in, the picture of the widget comes out
// and is measured the way the eye reads it - a carrier is a vertical line, and what counts is
// how far the mean lightness of its column lies outside the scatter of the columns of noise.
// The same rows are drawn with the colours of dub38's Auto for comparison.
//
//   DUBX_TEST_SHOTS=<dir> saves the pictures.

#include <QtTest>
#include <QSignalSpy>
#include <QImage>
#include <QPixmap>

#include <array>
#include <cmath>
#include <random>
#include <vector>

#include "commons.h"
#include "widgets/plotter.h"
#include "widgets/DubxTheme.hpp"
#include "DubProfile.hpp"

namespace {
dec_data_t storage {};
}
dec_data_t& dec_data = storage;
extern "C" void plotsave_ (float swide[], int * width, int * rows, int * row);    // the kept rows (lib/plotsave.f90)
QVector<QColor> g_ColorTbl (256, Qt::black);

namespace
{
  // Palettes/DUBX.pal, spread as WFPalette::interpolate() does
  QVector<QColor> dubxPalette ()
  {
    int const points[9][3] = {{0, 0, 0}, {6, 12, 64}, {12, 48, 150}, {0, 128, 200}, {32, 196, 128},
                              {216, 228, 40}, {255, 150, 0}, {255, 48, 40}, {255, 255, 255}};
    QVector<QColor> colours;
    for (int i = 0; i < 256; ++i)
      {
        int const a = qMin (7, i/32);
        double const t = (i - 32.*a)/32.;
        colours << QColor {qRound (points[a][0] + t*(points[a + 1][0] - points[a][0])),
                           qRound (points[a][1] + t*(points[a + 1][1] - points[a][1])),
                           qRound (points[a][2] + t*(points[a + 1][2] - points[a][2]))};
      }
    return colours;
  }

  // CIE lightness of a colour, 0 ... 100
  double lightness (QRgb c)
  {
    auto lin = [] (int v) {double const s = v/255.; return s <= 0.04045 ? s/12.92 : std::pow ((s + 0.055)/1.055, 2.4);};
    double const y = 0.2126*lin (qRed (c)) + 0.7152*lin (qGreen (c)) + 0.0722*lin (qBlue (c));
    return y > 0.008856 ? 116.*std::cbrt (y) - 16. : 903.3*y;
  }

  int const plotWidth = 900;
  int const plotHeight = 520;
  int const looks = 8;                       // spectra averaged per pixel
  // carriers: column and power over the mean noise power of a pixel
  struct Carrier {int x; double snr;};
  Carrier const carriers[] = {{120, 0.25}, {200, 0.5}, {280, 1.}, {360, 2.}, {440, 4.}, {520, 10.}, {600, 100.}};

  struct Scene
  {
    std::mt19937 rng {4242};
    bool crowd {false};                      // strong signals over the right 40 % of the band
    std::array<float, 2048> row (double level)
    {
      std::exponential_distribution<double> power {1.};
      std::uniform_real_distribution<double> strength {30., 3000.};
      std::array<float, 2048> values {};
      for (int x = 0; x < int (values.size ()); ++x)
        {
          double sum = 0.;
          for (int k = 0; k < looks; ++k) sum += power (rng);
          values[x] = float (level*sum/looks);
        }
      for (auto const& c : carriers) values[c.x] += float (level*c.snr);
      if (crowd)
        for (int x = 0; x < plotWidth; ++x)
          if (x < 90 || (x > 640 && (x/12)%4 != 3)) values[x] += float (level*strength (rng));
      return values;
    }
  };

  // dub38's Auto: the median of the row at colour 45, its 10-90 % spread over 50 colours,
  // both followed at a twentieth per row, as gain and zero of the plot
  struct Dub38
  {
    double median {1.e30};
    double spread {0.};
    void apply (CPlotter& plotter, std::array<float, 2048> const& values)
    {
      std::vector<float> dB;
      for (int x = 0; x < plotWidth; ++x) dB.push_back (10.f*std::log10 (values[x]));
      std::sort (dB.begin (), dB.end ());
      double const med = dB[dB.size ()/2];
      double const spr = std::max (0.3, double (dB[dB.size ()*9/10] - dB[dB.size ()/10]));
      if (median > 1.e29) {median = med; spread = spr;}
      median += 0.05*(med - median);
      spread += 0.05*(spr - spread);
      double const fac = std::sqrt (1.*1./15.);            // one bin per pixel, no averaging
      int const g = qBound (-50, qRound (std::log10 (5./(spread*fac))/0.015), 50);
      plotter.setPlotGain (g);
      plotter.setPlotZero (qRound (45. - 10.*fac*std::pow (10., 0.015*g)*median));
    }
  };

  struct Reading
  {
    double ground {0.};                      // mean lightness of the columns of noise
    double scatter {0.};                     // ... and how far single columns lie from it
    double grain {0.};                       // ... and single pixels
    double sparkle {0.};                     // share of noise pixels lighter than L* 60
    QVector<double> lines;                   // per carrier: its column over the ground, in scatters
    QVector<double> steps;                   // ... and in lightness
  };

  Reading read (QImage const& image, int top, int bottom)
  {
    Reading r;
    auto column = [&] (int x) {
      double sum = 0.;
      for (int y = top; y < bottom; ++y) sum += lightness (image.pixel (x, y));
      return sum/(bottom - top);
    };
    std::vector<double> noise;
    int bright = 0;
    int count = 0;
    double sum = 0., sum2 = 0.;
    for (int x = 130; x < 620; ++x)
      {
        bool near = false;
        for (auto const& c : carriers) if (std::abs (x - c.x) < 6) near = true;
        if (near) continue;
        noise.push_back (column (x));
        for (int y = top; y < bottom; ++y, ++count)
          {
            double const l = lightness (image.pixel (x, y));
            sum += l;
            sum2 += l*l;
            if (l > 60.) ++bright;
          }
      }
    r.grain = std::sqrt (sum2/count - (sum/count)*(sum/count));
    for (double v : noise) r.ground += v;
    r.ground /= noise.size ();
    for (double v : noise) r.scatter += (v - r.ground)*(v - r.ground);
    r.scatter = std::sqrt (r.scatter/noise.size ());
    r.sparkle = double (bright)/count;
    for (auto const& c : carriers)
      {
        r.steps << column (c.x) - r.ground;
        r.lines << r.steps.last ()/r.scatter;
      }
    return r;
  }

  QString describe (Reading const& r)
  {
    QStringList lines, steps;
    for (double v : r.lines) lines << QString::number (v, 'f', 1);
    for (double v : r.steps) steps << QString::number (v, 'f', 1);
    return QString {"ground L* %1, grain %2, scatter of its columns %3, sparkle %4 %; lines over the ground in scatters: %5, in lightness: %6"}
      .arg (r.ground, 0, 'f', 1).arg (r.grain, 0, 'f', 1).arg (r.scatter, 0, 'f', 2).arg (100.*r.sparkle, 0, 'f', 2)
      .arg (lines.join (' ')).arg (steps.join (' '));
  }
}

class TestDubxWaterfallLevel final : public QObject
{
  Q_OBJECT

  void prepare (CPlotter& plotter)
  {
    g_ColorTbl = dubxPalette ();
    plotter.setMode ("Q65");
    plotter.setNsps (60., 6912);
    plotter.setCurrent (true);
    plotter.setCumulative (false);
    plotter.setLinearAvg (false);
    plotter.setReference (false);
    plotter.setQ65_Sync (false);
    plotter.setVHF (true);
    plotter.setSingleDecode (false);
    plotter.setFlatten (false, false);
    plotter.setWaterfallAvg (1);
    plotter.setBinsPerPixel (1);
    plotter.setBars (false);
    plotter.setTimestamp (0);
    plotter.setDataFromDisk (true);
    plotter.setRxBand ("2m");
    plotter.setTol (100);
    plotter.SetPercent2DScreen (30);
    plotter.resize (plotWidth, plotHeight);
    plotter.setAttribute (Qt::WA_DontShowOnScreen);
    plotter.show ();
    QCoreApplication::processEvents ();
  }

  QImage picture (CPlotter& plotter, QString const& name)
  {
    QPixmap shot (plotter.size ());
    plotter.render (&shot);
    auto const dir = qEnvironmentVariable ("DUBX_TEST_SHOTS");
    if (!dir.isEmpty ()) shot.save (QDir {dir}.filePath (name + ".png"));
    return shot.toImage ();
  }

  // the callsign of a frame stands in a box that begins with a bar of the station's colour:
  // the colour of that bar under row 'under' near column x0, and how many rows it has
  QColor barOf (QImage const& picture, int x0, int under, int * rows)
  {
    QColor found;
    *rows = 0;
    for (int y = under + 4; y < under + 30 && y < picture.height (); ++y)
      for (int x = qMax (0, x0 - 80); x < x0 + 10 && x + 2 < picture.width (); ++x)
        {
          QColor const c = picture.pixelColor (x, y);
          if (c == picture.pixelColor (x + 1, y) && c == picture.pixelColor (x + 2, y)
              && c.value () > 180 && (!found.isValid () || c == found))
            {
              found = c;
              ++*rows;
              break;
            }
        }
    return found;
  }

private slots:
  void weakCarriersAreLinesOnAQuietGround ()
  {
    Reading now, before;
    int rangeQuiet = 0;
    for (bool auto_ : {true, false})
      {
        CPlotter plotter;
        prepare (plotter);
        plotter.setAutoLevel (auto_);
        Scene scene;
        Dub38 dub38;
        for (int i = 0; i < 330; ++i)
          {
            auto values = scene.row (3.e4);
            if (!auto_) dub38.apply (plotter, values);
            plotter.draw (values.data (), true, false);
          }
        auto const image = picture (plotter, auto_ ? "level-quiet-now" : "level-quiet-dub38");
        (auto_ ? now : before) = read (image, 40, 330);
        if (auto_) rangeQuiet = plotter.plot2dGain ();
      }
    qInfo ().noquote () << "now:  " << describe (now);
    qInfo ().noquote () << "dub38:" << describe (before);
    // the ground: dark but not black, even, without sparkle
    QVERIFY2 (now.ground > 4. && now.ground < 22., qPrintable (describe (now)));
    QVERIFY2 (now.sparkle < 0.01, qPrintable (describe (now)));
    // a carrier 3 dB under the noise of its pixel is a clear line, one 6 dB under it is there
    QVERIFY2 (now.lines[1] > 5., qPrintable (describe (now)));
    QVERIFY2 (now.lines[0] > 2.5, qPrintable (describe (now)));
    // ... and every weak line is clearer than it was: lighter over the ground, further out of
    // the scatter of the ground's columns, and much further out of the grain of the ground
    // where the eye looks at a short piece of it
    for (int i = 0; i < 3; ++i)
      {
        QVERIFY2 (now.steps[i] > 1.2*before.steps[i], qPrintable (describe (now) + " / " + describe (before)));
        QVERIFY2 (now.lines[i] > 1.05*before.lines[i], qPrintable (describe (now) + " / " + describe (before)));
        QVERIFY2 (now.steps[i]/now.grain > 1.7*before.steps[i]/before.grain, qPrintable (describe (now) + " / " + describe (before)));
      }
    // and the ground is quieter for the eyes: darker and with a third less grain
    QVERIFY2 (now.grain < 0.75*before.grain, qPrintable (describe (now) + " / " + describe (before)));
    QVERIFY2 (now.ground < before.ground, qPrintable (describe (now) + " / " + describe (before)));
    Q_UNUSED (rangeQuiet);
  }

  void aCrowdedBandDoesNotHideTheWeakOnes ()
  {
    Reading now, before;
    for (bool auto_ : {true, false})
      {
        CPlotter plotter;
        prepare (plotter);
        plotter.setAutoLevel (auto_);
        Scene scene;
        scene.crowd = true;
        Dub38 dub38;
        for (int i = 0; i < 330; ++i)
          {
            auto values = scene.row (3.e4);
            if (!auto_) dub38.apply (plotter, values);
            plotter.draw (values.data (), true, false);
          }
        auto const image = picture (plotter, auto_ ? "level-crowded-now" : "level-crowded-dub38");
        (auto_ ? now : before) = read (image, 40, 330);
      }
    qInfo ().noquote () << "now:  " << describe (now);
    qInfo ().noquote () << "dub38:" << describe (before);
    QVERIFY2 (now.ground > 4. && now.ground < 22., qPrintable (describe (now)));
    QVERIFY2 (now.lines[1] > 5., qPrintable (describe (now)));
    // with dub38's colours the strong half of the band takes the contrast away: the weak lines
    // were there in the numbers but a lightness or two over the ground, which the eye does not see
    QVERIFY2 (now.steps[1] > 4.*before.steps[1], qPrintable (describe (now) + " / " + describe (before)));
    QVERIFY2 (now.steps[2] > 4.*before.steps[2], qPrintable (describe (now) + " / " + describe (before)));
    QVERIFY2 (now.steps[1] > 8., qPrintable (describe (now)));
  }

  void theLevelOfTheReceiverDoesNotMatter ()
  {
    // the same band 50 dB quieter and 30 dB louder: the same picture
    QVector<Reading> readings;
    for (double level : {3.e-1, 3.e4, 3.e7})
      {
        CPlotter plotter;
        prepare (plotter);
        plotter.setAutoLevel (true);
        Scene scene;
        for (int i = 0; i < 330; ++i)
          {
            auto values = scene.row (level);
            plotter.draw (values.data (), true, false);
          }
        readings << read (picture (plotter, QString {"level-at-%1"}.arg (level)), 40, 330);
      }
    for (auto const& r : readings)
      {
        QVERIFY2 (std::fabs (r.ground - readings[1].ground) < 0.5, qPrintable (describe (r)));
        QVERIFY2 (std::fabs (r.lines[1] - readings[1].lines[1]) < 0.2*readings[1].lines[1], qPrintable (describe (r)));
      }
  }

  void theSpectrumPanelComesCloseOnAQuietBandAndMakesRoom ()
  {
    CPlotter plotter;
    prepare (plotter);
    plotter.setAutoLevel (true);
    Scene scene;
    std::exponential_distribution<double> power {1.};
    // a quiet band: noise only
    for (int i = 0; i < 200; ++i)
      {
        std::array<float, 2048> values {};
        for (auto& v : values)
          {
            double sum = 0.;
            for (int k = 0; k < looks; ++k) sum += power (scene.rng);
            v = float (3.e4*sum/looks);
          }
        plotter.draw (values.data (), true, false);
      }
    int const quiet = plotter.plot2dGain ();
    picture (plotter, "range-quiet");
    // a carrier 40 dB over the noise arrives: room for it within a few rows
    for (int i = 0; i < 6; ++i)
      {
        auto values = scene.row (3.e4);
        values[300] += 3.e8f;
        plotter.draw (values.data (), true, false);
      }
    int const strong = plotter.plot2dGain ();
    picture (plotter, "range-strong");
    // 70 units of the panel show (61 - floor)/gain dB over the floor
    double const spanQuiet = 55./std::pow (10., 0.02*quiet);
    double const spanStrong = 55./std::pow (10., 0.02*strong);
    auto const what = QString {"quiet: gain %1, %2 dB over the floor; strong: gain %3, %4 dB"}
      .arg (quiet).arg (spanQuiet, 0, 'f', 1).arg (strong).arg (spanStrong, 0, 'f', 1);
    qInfo ().noquote () << what;
    QVERIFY2 (spanQuiet < 22., qPrintable (what));            // ten ripples of 8 averaged spectra
    QVERIFY2 (spanStrong > 40., qPrintable (what));           // the carrier is inside the panel
    // ... and it goes: the panel comes close again, slowly
    for (int i = 0; i < 400; ++i)
      {
        auto values = scene.row (3.e4);
        plotter.draw (values.data (), true, false);
      }
    double const spanAfter = 55./std::pow (10., 0.02*plotter.plot2dGain ());
    QVERIFY2 (spanAfter < 30., qPrintable (QString::number (spanAfter)));
  }

  void theWideWaterfallHasTheSameColours ()
  {
    g_ColorTbl = dubxPalette ();
    CPlotter plotter;
    prepare (plotter);
    plotter.setAutoLevel (true);
    plotter.setWidebandMode (true, 144.12e6);
    QCoreApplication::processEvents ();
    std::mt19937 rng {77};
    std::exponential_distribution<double> power {1.};
    int const bins = 4096;                    // 192 kHz in bins of 46.9 Hz
    QVector<float> row (bins);
    for (int i = 0; i < 330; ++i)
      {
        for (int b = 0; b < bins; ++b)
          {
            double sum = 0.;
            for (int k = 0; k < 4; ++k) sum += power (rng);
            row[b] = float (-95. + 10.*std::log10 (sum/4.));
          }
        // carriers 3, 6 and 10 dB over the mean noise of a bin, each four bins wide, and a strong one
        for (int k = 0; k < 4; ++k)
          {
            row[1000 + k] = float (-95. + 10.*std::log10 (std::pow (10., row[1000 + k]/10. + 9.5) + 2.));
            row[1500 + k] = float (-95. + 10.*std::log10 (std::pow (10., row[1500 + k]/10. + 9.5) + 4.));
            row[2000 + k] = float (-95. + 10.*std::log10 (std::pow (10., row[2000 + k]/10. + 9.5) + 10.));
            row[3000 + k] = float (-95. + 10.*std::log10 (std::pow (10., row[3000 + k]/10. + 9.5) + 1.e4));
          }
        plotter.setWidebandRow (row, 144.12e6 - 96.e3, 192.e3/bins);
      }
    auto const image = picture (plotter, "level-wide-now");
    // columns of the picture: 900 for 4096 bins
    auto column = [&] (int bin) {return qRound ((bin + 2.)*plotWidth/bins);};
    auto lightnessOf = [&] (int x) {
      double sum = 0.;
      for (int y = 40; y < 330; ++y) sum += lightness (image.pixel (x, y));
      return sum/290.;
    };
    std::vector<double> ground;
    for (int x = 20; x < 200; ++x) ground.push_back (lightnessOf (x));
    double mean = 0.;
    for (double v : ground) mean += v;
    mean /= ground.size ();
    double scatter = 0.;
    for (double v : ground) scatter += (v - mean)*(v - mean);
    scatter = std::sqrt (scatter/ground.size ());
    auto const what = QString {"wide: ground L* %1, scatter %2; lines %3 %4 %5 %6"}
      .arg (mean, 0, 'f', 1).arg (scatter, 0, 'f', 2)
      .arg ((lightnessOf (column (1000)) - mean)/scatter, 0, 'f', 1)
      .arg ((lightnessOf (column (1500)) - mean)/scatter, 0, 'f', 1)
      .arg ((lightnessOf (column (2000)) - mean)/scatter, 0, 'f', 1)
      .arg ((lightnessOf (column (3000)) - mean)/scatter, 0, 'f', 1);
    qInfo ().noquote () << what;
    QVERIFY2 (mean > 4. && mean < 22., qPrintable (what));
    QVERIFY2 ((lightnessOf (column (1000)) - mean)/scatter > 5., qPrintable (what));
    // the strong carrier (40 dB) is neither white nor the colour of the one at 10 dB
    QColor const strong = image.pixelColor (column (3000), 200);
    QColor const medium = image.pixelColor (column (2000), 200);
    QVERIFY2 (qMin (strong.red (), qMin (strong.green (), strong.blue ())) < 235, qPrintable (strong.name ()));
    QVERIFY2 (std::abs (strong.red () - medium.red ()) + std::abs (strong.green () - medium.green ())
              + std::abs (strong.blue () - medium.blue ()) > 60, qPrintable (strong.name () + " " + medium.name ()));
  }

  // The curve of the spectrum panel under Auto is the spectrum averaged over the last seconds:
  // a steady carrier of 2 or 3 dB, which the waterfall shows as a line and the spectrum of the
  // moment hides in its ripple, is a peak of the curve; a strong signal is in the curve with
  // the row that brings it and out of it with the row that ends it.
  void theSpectrumCurveShowsWeakSteadyCarriers ()
  {
    g_ColorTbl = dubxPalette ();
    CPlotter plotter;
    prepare (plotter);
    plotter.setAutoLevel (true);
    Scene scene;
    for (int i = 0; i < 160; ++i)
      {
        auto values = scene.row (3.e4);
        plotter.draw (values.data (), true, false);
      }
    int const panelTop = plotHeight*7/10 + 2;
    // the height of the curve in every column: its highest pixel of the line's own colour (the
    // spectrum of the moment behind it is faint, the peaks of the last seconds are amber)
    auto curve = [&] (QImage const& image) {
      QVector<int> top (plotWidth, plotHeight);
      for (int x = 0; x < plotWidth; ++x)
        for (int y = panelTop; y < plotHeight; ++y)
          {
            QColor const c = image.pixelColor (x, y);
            if (c.blue () > 200 && c.green () > 180 && c.red () > 90 && c.red () < 200) {top[x] = y; break;}
          }
      return top;
    };
    auto image = picture (plotter, "curve-weak");
    auto top = curve (image);
    std::vector<double> noise;
    for (int x = 130; x < 620; ++x)
      {
        bool near = false;
        for (auto const& c : carriers) if (std::abs (x - c.x) < 6) near = true;
        if (!near && top[x] < plotHeight) noise.push_back (top[x]);
      }
    QVERIFY (noise.size () > 300);
    std::sort (noise.begin (), noise.end ());
    double const middle = noise[noise.size ()/2];
    double const scatter = qMax (.5, (noise[noise.size ()*84/100] - noise[noise.size ()*16/100])/2.);
    auto over = [&] (int x) {
      int best = plotHeight;
      for (int k = -1; k <= 1; ++k) best = qMin (best, top[x + k]);
      return (middle - best)/scatter;
    };
    // carriers of 1.8 dB (x 280), 3 dB (360) and 4.8 dB (440) over the noise of a pixel
    auto what = QString {"curve: floor row %1, scatter %2 px; carriers over it, in scatters: %3 %4 %5 %6"}
      .arg (middle).arg (scatter, 0, 'f', 2).arg (over (200), 0, 'f', 1).arg (over (280), 0, 'f', 1)
      .arg (over (360), 0, 'f', 1).arg (over (440), 0, 'f', 1);
    qInfo ().noquote () << what;
    QVERIFY2 (over (280) > 3. && over (360) > 5. && over (440) > 8., qPrintable (what));

    // a strong carrier comes: it is in the curve with its first row, and it leaves the curve
    // as fast as it leaves the rows (under Auto a row is a sliding average: 3 dB less with
    // every row, so 20 dB are gone in seven)
    auto values = scene.row (3.e4);
    values[700] += 3.e6f;                     // 20 dB
    plotter.draw (values.data (), true, false);
    auto const came = curve (picture (plotter, "curve-strong-came"));
    for (int i = 0; i < 3; ++i)
      {
        values = scene.row (3.e4);
        plotter.draw (values.data (), true, false);
      }
    auto const going = curve (picture (plotter, "curve-strong-going"));
    for (int i = 0; i < 6; ++i)
      {
        values = scene.row (3.e4);
        plotter.draw (values.data (), true, false);
      }
    auto const gone = curve (picture (plotter, "curve-strong-gone"));
    what = QString {"strong carrier: curve at row %1 with it, %2 three rows later, %3 nine rows later (floor about %4)"}
      .arg (came[700]).arg (going[700]).arg (gone[700]).arg (middle);
    qInfo ().noquote () << what;
    QVERIFY2 (came[700] < middle - 30 && going[700] > came[700] + 15 && gone[700] > middle - 8, qPrintable (what));
  }

  // The tone marks of the audio waterfall (dub36 ... dub38, kept as they were): every symbol of
  // a decoded frame is outlined at its own time and frequency in the station's colour, the
  // symbols light up one after another in about a second, the callsign stands under the frame.
  // New in dub39: a station keeps its colour whatever its report is, and while a mark is new a
  // glint runs over it - only with the animations on.
  void theToneMarksOutlineEverySymbolOfADecodedFrame ()
  {
    DubxTheme::install (*qApp, DubxTheme::Look::Dark, DubxTheme::monoFont (10));
    DubxTheme::setAnimations (true);
    g_ColorTbl = dubxPalette ();
    CPlotter plotter;
    prepare (plotter);
    plotter.setMode ("DUB");
    plotter.setNsps (30., 3600);
    plotter.setSubMode (0);
    plotter.setBinsPerPixel (2);              // 1.46 Hz a column: 0 ... 1300 Hz
    plotter.setAutoLevel (true);
    qint64 clock = 1796774400000;
    plotter.setMarkClock ([&clock] {return clock;});
    QCoreApplication::processEvents ();
    auto const profile = dubProfile (30., 0);
    QVERIFY (profile.nsym > 0 && profile.nsps > 0);
    int const nsym = profile.nsym;
    double const symbol = profile.nsps/12000.;
    double const rowSeconds = .3;
    int const rowsPerPeriod = 100;
    Scene scene;
    auto feedPeriod = [&] {
      for (int i = 1; i <= rowsPerPeriod; ++i)
        {
          auto values = scene.row (3.e4);
          plotter.noteRow (i*rowSeconds, rowSeconds, 1 == i, true);
          plotter.draw (values.data (), true, false);
        }
    };
    // a frame as the decoder reports it: where it began, its tones
    double const f0 = 420.;
    int const span = qMax (1, qMin (profile.ntones, int ((1150. - f0)/profile.toneSpacing)));
    QVector<int> tones (nsym);
    QVector<bool> pilot (nsym, false);
    for (int i = 0; i < nsym; ++i) tones[i] = (i*37 + 5) % span;
    double const start = .5 + .2;
    auto columnOf = [&] (double hz) {
      return int ((hz - plotter.startFreq ())*plotWidth/plotter.fSpan () + .5);
    };
    // the picture row in the middle of symbol i, the newest row of the period being row 0
    auto rowOf = [&] (int i, int periodsAgo) {
      double const t = start + (i + .5)*symbol;
      return 30 + periodsAgo*rowsPerPeriod + int (std::floor ((rowsPerPeriod*rowSeconds - t)/rowSeconds));
    };
    auto differs = [] (QImage const& a, QImage const& b, int x, int y) {
      QColor const p = a.pixelColor (x, y), q = b.pixelColor (x, y);
      return qAbs (p.red () - q.red ()) + qAbs (p.green () - q.green ()) + qAbs (p.blue () - q.blue ()) > 60;
    };
    auto changed = [&] (QImage const& a, QImage const& b) {
      int n = 0;
      for (int y = 30; y < plotHeight*7/10; ++y)
        for (int x = 0; x < plotWidth; ++x) if (differs (a, b, x, y)) ++n;
      return n;
    };
    // pixels that are white in one picture and something else in the other: the glint
    auto white = [&] (QImage const& a, QImage const& b) {
      int n = 0;
      for (int y = 30; y < plotHeight*7/10; ++y)
        for (int x = 0; x < plotWidth; ++x)
          {
            QColor const c = a.pixelColor (x, y);
            if (c.red () > 225 && c.green () > 225 && c.blue () > 225 && differs (a, b, x, y)) ++n;
          }
      return n;
    };

    feedPeriod ();
    auto const bare = picture (plotter, "marks-bare");
    plotter.markDubFrame (0, true, start, symbol, f0, profile.toneSpacing, tones, pilot, "EA8DUB  -21 dB", 0., 0.);
    // the symbols light up one after another in about a second
    int const atOnce = changed (picture (plotter, "marks-000"), bare);
    clock += 500;
    int const half = changed (picture (plotter, "marks-500"), bare);
    clock += 600;
    int const lit = changed (picture (plotter, "marks-1100"), bare);
    auto what = QString {"%1 symbols of %2 s, tones up to %3: changed pixels at once %4, after 0.5 s %5, after 1.1 s %6"}
      .arg (nsym).arg (symbol, 0, 'f', 3).arg (span).arg (atOnce).arg (half).arg (lit);
    qInfo ().noquote () << what;
    QVERIFY2 (atOnce > 0 && half > 2*atOnce && lit > half + (half - atOnce)/2, qPrintable (what));
    // the shine: a glint with a small star runs over the boxes, twice, then no more
    clock += 350;                             // 1.45 s: the first glint is half way
    auto const first = picture (plotter, "marks-1450");
    clock += 1050;                            // 2.5 s: between the two
    auto const pause = picture (plotter, "marks-2500");
    clock += 1350;                            // 3.85 s: the second one
    auto const second = picture (plotter, "marks-3850");
    clock += 3150;                            // 7 s: the marks are steady
    auto const steady = picture (plotter, "marks-steady");
    int const glint = white (first, steady), between = white (pause, steady), again = white (second, steady);
    what = QString {"white pixels of the glint at 1.45 s %1, at 2.5 s %2, at 3.85 s %3"}
      .arg (glint).arg (between).arg (again);
    qInfo ().noquote () << what;
    QVERIFY2 (glint >= 8 && again >= 8 && !between, qPrintable (what));
    // every symbol is outlined at its own time and frequency: the sides of its box, four
    // columns left and right of the tone, in the middle row of the symbol
    int outlined = 0;
    for (int i = 0; i < nsym; ++i)
      {
        int const x = columnOf (f0 + tones[i]*profile.toneSpacing);
        int const y = rowOf (i, 0);
        if (differs (steady, bare, x - 4, y) && differs (steady, bare, x + 4, y)) ++outlined;
      }
    what = QString {"%1 of %2 symbols outlined"}.arg (outlined).arg (nsym);
    qInfo ().noquote () << what;
    QVERIFY2 (outlined >= nsym - 1, qPrintable (what));
    // ... and the tone itself stays in sight: inside a box only the thin dotted line that
    // joins the symbols is drawn
    int covered = 0, inside = 0;
    for (int i = 0; i < nsym; ++i)
      for (int dx = -2; dx <= 2; ++dx, ++inside)
        if (differs (steady, bare, columnOf (f0 + tones[i]*profile.toneSpacing) + dx, rowOf (i, 0))) ++covered;
    QVERIFY2 (covered <= inside/5, qPrintable (QString {"%1 of %2"}.arg (covered).arg (inside)));
    // the callsign under the frame, in the station's colour
    int bar = 0;
    int const middle = columnOf (f0 + .5*span*profile.toneSpacing);
    QColor const colour = barOf (steady, middle, rowOf (0, 0), &bar);
    QVERIFY2 (bar >= 10, qPrintable (QString {"rows with the bar of the callsign: %1"}.arg (bar)));

    // the next period: the same station with another report keeps its colour, another station
    // has another colour
    feedPeriod ();
    plotter.markDubFrame (0, true, start, symbol, f0, profile.toneSpacing, tones, pilot, "EA8DUB  -19 dB", 0., 0.);
    QVector<int> other (nsym);
    for (int i = 0; i < nsym; ++i) other[i] = (i*11 + 3) % qMax (1, span/3);
    double const f1 = 60.;
    plotter.markDubFrame (0, true, start, symbol, f1, profile.toneSpacing, other, pilot, "RA4HL  -17 dB", 0., 0.);
    clock += 7000;
    auto const two = picture (plotter, "marks-two");
    QCOMPARE (barOf (two, middle, rowOf (0, 0), &bar), colour);
    QVERIFY (bar >= 10);
    QColor const colour2 = barOf (two, columnOf (f1 + .5*(span/3)*profile.toneSpacing), rowOf (0, 0), &bar);
    QVERIFY2 (bar >= 10 && colour2.isValid () && colour2 != colour, qPrintable (colour2.name () + " " + colour.name ()));

    // with the animations off the marks light up and stay as before, without the glint
    DubxTheme::setAnimations (false);
    feedPeriod ();
    plotter.markDubFrame (0, true, start, symbol, f0, profile.toneSpacing, tones, pilot, "EA8DUB  -20 dB", 0., 0.);
    clock += 1450;
    auto const plain = picture (plotter, "marks-1450-plain");
    clock += 5550;
    QCOMPARE (white (plain, picture (plotter, "marks-steady-plain")), 0);
    DubxTheme::setAnimations (true);

    // A time stamp written over the rows stays readable.  In a waterfall lower than a period
    // the frame fills it from top to bottom, its callsign then stands at the bottom edge -
    // where the time stamp of the period is, just over the line between the periods.
    plotter.setTimestamp (1);
    plotter.setDiskUTC (123456);
    plotter.resize (plotWidth, 180);              // 96 rows of waterfall in sight
    QCoreApplication::processEvents ();
    std::array<float, 2048> boundary {};
    boundary.fill (1.1e30f);
    plotter.draw (boundary.data (), true, false);
    for (int i = 1; i <= 94; ++i)
      {
        auto values = scene.row (3.e4);
        plotter.noteRow (i*rowSeconds, rowSeconds, 1 == i, true);
        plotter.draw (values.data (), true, false);
      }
    int const stampHeight = QFontMetrics {QFont {}}.height ();
    auto stampPixels = [&] (QImage const& image) {
      int count = 0;
      for (int y = 30 + 94 - stampHeight; y < 30 + 94; ++y)
        for (int x = 5; x < 150; ++x)
          {
            QRgb const c = image.pixel (x, y);
            if (qRed (c) > 190 && qGreen (c) > 190 && qBlue (c) > 190) ++count;
          }
      return count;
    };
    int const stampAlone = stampPixels (picture (plotter, "marks-stamp-alone"));
    QVERIFY2 (stampAlone > 30, qPrintable (QString::number (stampAlone)));
    plotter.markDubFrame (0, true, start, symbol, f1, profile.toneSpacing, other, pilot, "RA4HL  -17 dB", 0., 0.);
    clock += 7000;
    auto const stamped = picture (plotter, "marks-stamp-and-callsign");
    // (the outlines of the first symbols cross its digits: that much of it they may take)
    QVERIFY2 (stampPixels (stamped) >= stampAlone*75/100,
              qPrintable (QString {"white pixels of the time stamp: %1 alone, %2 with the callsign of a frame"}.arg (stampAlone).arg (stampPixels (stamped))));
    // (the callsign is there: it went one row up, over the stamp)
    barOf (stamped, 60, 30 + 94 - stampHeight - 34, &bar);
    QVERIFY2 (bar >= 10, qPrintable (QString {"rows with the bar of the callsign over the time stamp: %1"}.arg (bar)));
  }

  // Wide mode: every decoded frame is outlined on the waterfall - a box in the station's colour
  // around its streak, from the row where the frame began to the row where it ended, with the
  // callsign under it; the outline scrolls with the waterfall, a station keeps its colour, and
  // the marks can be switched off.  DUBX_TEST_SHOTS also saves the frames of the animation
  // (wide-frames-anim-NNN.png, 25 a second).
  void theWideWaterfallOutlinesDecodedFrames ()
  {
    DubxTheme::install (*qApp, DubxTheme::Look::Dark, DubxTheme::monoFont (10));
    DubxTheme::setAnimations (true);
    g_ColorTbl = dubxPalette ();
    CPlotter plotter;
    prepare (plotter);
    plotter.setMode ("DUB");
    plotter.setNsps (30., 3600);
    plotter.setSubMode (0);
    plotter.setAutoLevel (true);
    qint64 const period = 30000;
    qint64 const start = (qint64 (1796774400000) / period) * period;   // a period starts here
    qint64 clock = start - 5000;
    plotter.setMarkClock ([&clock] {return clock;});
    plotter.setWidebandMode (true, 144.12e6);
    QCoreApplication::processEvents ();
    auto const profile = dubProfile (30., 0);
    QVERIFY (profile.nsym > 0 && profile.nsps > 0);
    qint64 const frameMs = qint64 (1000.*profile.nsym*profile.nsps/12000.);

    std::mt19937 rng {91};
    std::exponential_distribution<double> power {1.};
    int const bins = 4096;                    // 192 kHz in bins of 46.9 Hz
    double const binHz = 192.e3/bins;
    double const fStart = 144.12e6 - 96.e3;
    // two stations: one sends in the period that starts at 'start', DT +0.3 s, the other one
    // in the period after it
    struct Station {int bin; qint64 period; double dt; QString call; float snr;};
    Station const one {1800, start, .3, "EA8DUB", -21.f};
    Station const two {2600, start + period, -.2, "RA4HL", -17.f};
    auto sending = [&] (Station const& st) {
      qint64 const from = st.period + 500 + qint64 (1000.*st.dt);
      return clock > from && clock - 250 < from + frameMs;
    };
    auto feed = [&] (qint64 until) {
      QVector<float> row (bins);
      while (clock < until)
        {
          clock += 250;
          for (int b = 0; b < bins; ++b)
            {
              double sum = 0.;
              for (int k = 0; k < 4; ++k) sum += power (rng);
              row[b] = float (-95. + 10.*std::log10 (sum/4.));
            }
          for (auto const& st : {one, two})
            if (sending (st))
              for (int k = 0; k < 2; ++k)
                row[st.bin + k] = float (-95. + 10.*std::log10 (std::pow (10., row[st.bin + k]/10. + 9.5) + 6.));
          plotter.setWidebandRow (row, fStart, binHz);
        }
    };
    auto columnOf = [&] (int bin) {return qRound ((bin + .5)*plotWidth/bins - .5);};
    // the rows of a frame on the picture: row y was drawn at clock - 250 y and holds the
    // quarter of a second before
    auto rowsOf = [&] (Station const& st, int * top, int * bottom) {
      qint64 const from = st.period + 500 + qint64 (1000.*st.dt);
      qint64 const to = from + frameMs;
      *top = -1;
      for (int y = 0; y < plotHeight; ++y)
        {
          qint64 const end = clock - 250*y;
          if (end <= from) break;
          if (end - 250 >= to) continue;
          if (*top < 0) *top = y;
          *bottom = y;
        }
      *top += 30;                             // the waterfall starts under the ruler
      *bottom += 30;
    };
    // how far the left side of a frame's box stands out of the waterfall beside it, per row
    auto outlined = [&] (QImage const& image, int x, int y) {
      QColor const side = image.pixelColor (x - 4, y);
      QColor const beside = image.pixelColor (x - 7, y);
      int const sat = qMax (side.red (), qMax (side.green (), side.blue ()));
      return sat > 150 && sat - qMax (beside.red (), qMax (beside.green (), beside.blue ())) > 40;
    };
    // (a few rows of the noise alone are as light there: an outline is nearly every row, no
    // outline is less than a fifth of them)
    auto share = [&] (QImage const& image, int x, int from, int to) {
      int hits = 0, n = 0;
      for (int y = from; y <= to; ++y, ++n) if (outlined (image, x, y)) ++hits;
      return n ? double (hits)/n : 0.;
    };

    // the first period and four seconds more: the decoder is ready, it does not say which period
    feed (start + period + 4000);
    QVERIFY (clock == start + period + 4000);
    WidebandLabel first;
    first.rfHz = fStart + one.bin*binHz;
    first.call = one.call;
    first.snr = one.snr;
    first.dt = float (one.dt);
    plotter.setWidebandLabels ({first});
    auto const dir = qEnvironmentVariable ("DUBX_TEST_SHOTS");
    int shot = 0;
    auto film = [&] (qint64 until) {
      while (clock < until)
        {
          // (the waterfall goes on while the marks are animated: a row every quarter of a second)
          qint64 const next = qMin (until, (clock/250 + 1)*250);
          for (; clock < next; clock += 40)
            if (!dir.isEmpty ()) picture (plotter, QString {"wide-frames-anim-%1"}.arg (shot++, 3, 10, QChar {'0'}));
          clock = next - 250;
          feed (next);
        }
    };
    film (clock + 7000);                      // the animation is over: the outline is steady
    int top = 0, bottom = 0;
    rowsOf (one, &top, &bottom);
    auto image = picture (plotter, "wide-frames-one");
    int const x1 = columnOf (one.bin);
    auto what = QString {"frame rows %1..%2, column %3: outlined %4, above %5, below %6"}
      .arg (top).arg (bottom).arg (x1).arg (share (image, x1, top, bottom), 0, 'f', 2)
      .arg (share (image, x1, 34, top - 8), 0, 'f', 2).arg (share (image, x1, bottom + 30, bottom + 60), 0, 'f', 2);
    qInfo ().noquote () << what;
    QVERIFY2 (bottom - top > 80, qPrintable (what));                     // some 28 s of a 30 s period
    QVERIFY2 (share (image, x1, top, bottom) > .95, qPrintable (what));
    QVERIFY2 (share (image, x1, bottom + 30, bottom + 60) < .2, qPrintable (what));
    // the callsign under the frame: a bar of the station's colour starts its box
    int bar = 0;
    QColor const colour = barOf (image, x1, bottom, &bar);
    QVERIFY2 (bar >= 10, qPrintable (QString {"rows with the bar of the callsign: %1"}.arg (bar)));
    // ... and the outline is of that colour (lighter where the waterfall under it is)
    QVERIFY2 (qAbs (image.pixelColor (x1 - 4, (top + bottom)/2).hue () - colour.hue ()) < 14,
              qPrintable (colour.name () + " " + image.pixelColor (x1 - 4, (top + bottom)/2).name ()));

    // the second period: the other station is decoded, this time with its period and its DT;
    // the first frame has scrolled down with the waterfall and is still outlined
    feed (start + 2*period + 3000);
    WidebandLabel second;
    second.rfHz = fStart + two.bin*binHz;
    second.call = two.call;
    second.snr = two.snr;
    second.periodStartMs = two.period;
    second.dt = float (two.dt);
    plotter.setWidebandLabels ({first, second});
    film (clock + 7000);
    image = picture (plotter, "wide-frames-two");
    rowsOf (one, &top, &bottom);
    what = QString {"first frame now rows %1..%2: outlined %3"}.arg (top).arg (bottom)
      .arg (share (image, x1, top, qMin (bottom, plotHeight*7/10 - 12)), 0, 'f', 2);
    qInfo ().noquote () << what;
    QVERIFY2 (share (image, x1, top, qMin (bottom, plotHeight*7/10 - 12)) > .95, qPrintable (what));
    int top2 = 0, bottom2 = 0;
    rowsOf (two, &top2, &bottom2);
    int const x2 = columnOf (two.bin);
    what = QString {"second frame rows %1..%2, column %3: outlined %4"}.arg (top2).arg (bottom2).arg (x2)
      .arg (share (image, x2, top2, bottom2), 0, 'f', 2);
    qInfo ().noquote () << what;
    QVERIFY2 (share (image, x2, top2, bottom2) > .95, qPrintable (what));
    // ... not in the first station's period: nothing at its column over the rows of that period
    QVERIFY2 (share (image, x2, bottom2 + 12, qMin (bottom2 + 60, plotHeight*7/10 - 12)) < .2, qPrintable (what));
    // two stations, two colours; a station keeps its own
    QColor const colour2 = barOf (image, x2, bottom2, &bar);
    QVERIFY2 (bar >= 10, qPrintable (QString {"rows with the bar of the second callsign: %1"}.arg (bar)));
    QVERIFY2 (colour2 != colour, qPrintable (colour2.name () + " " + colour.name ()));
    QCOMPARE (barOf (image, x1, bottom, &bar), colour);
    // the same list again (another station was decoded): no frame twice, none restarted
    plotter.setWidebandLabels ({first, second});
    QCOMPARE (picture (plotter, "wide-frames-again"), image);

    // a click into the box of a frame is a click on that station, not on the kilohertz beside it
    QSignalSpy clicked {&plotter, &CPlotter::widebandFrequencyClicked};
    QTest::mouseClick (&plotter, Qt::LeftButton, Qt::NoModifier, QPoint {x2 + 3, (top2 + bottom2)/2});
    QCOMPARE (clicked.size (), 1);
    QCOMPARE (clicked.takeFirst ().at (0).toDouble (), second.rfHz);
    QTest::mouseClick (&plotter, Qt::LeftButton, Qt::NoModifier, QPoint {x2 + 30, (top2 + bottom2)/2});
    QCOMPARE (clicked.size (), 1);
    QVERIFY (std::fabs (clicked.takeFirst ().at (0).toDouble () - second.rfHz) > 3000.);

    // another width of the window: the waterfall keeps its rows, fitted to the new width, and
    // the frames keep their outlines (it used to start anew, black, with every change of size)
    auto ground = [&] (QImage const& picture, int width) {
      double sum = 0.;
      int n = 0;
      for (int y = 40; y < 200; y += 3)
        for (int x = 20; x < width - 20; x += 7, ++n) sum += lightness (picture.pixel (x, y));
      return sum/n;
    };
    double const groundBefore = ground (image, plotWidth);
    int const narrower = plotWidth - 60;
    plotter.resize (narrower, plotHeight);
    QCoreApplication::processEvents ();
    image = picture (plotter, "wide-frames-narrower");
    int const x2n = qRound ((two.bin + .5)*narrower/bins - .5);
    what = QString {"narrower: ground L* %1 (%2 before), outline of the second frame %3 of its rows at column %4"}
      .arg (ground (image, narrower), 0, 'f', 1).arg (groundBefore, 0, 'f', 1).arg (share (image, x2n, top2, bottom2), 0, 'f', 2).arg (x2n);
    qInfo ().noquote () << what;
    QVERIFY2 (std::fabs (ground (image, narrower) - groundBefore) < .25*groundBefore + .5, qPrintable (what));
    QVERIFY2 (share (image, x2n, top2, bottom2) > .8, qPrintable (what));
    // the signal of the station is still a line of the waterfall at its column, where it was sent
    {
      double on = 0., off = 0.;
      for (int y = top2 + 2; y < bottom2 - 2; ++y)
        {
          on += qMax (lightness (image.pixel (x2n, y)), lightness (image.pixel (x2n + 1, y)));
          off += lightness (image.pixel (x2n + 12, y));
        }
      QVERIFY2 (on > off + 10.*(bottom2 - top2 - 4), qPrintable (QString {"signal %1, beside it %2 over %3 rows"}.arg (on).arg (off).arg (bottom2 - top2 - 4)));
    }
    plotter.resize (plotWidth, plotHeight);
    QCoreApplication::processEvents ();
    image = picture (plotter, "wide-frames-wide-again");
    QVERIFY2 (share (image, x2, top2, bottom2) > .8, qPrintable (QString::number (share (image, x2, top2, bottom2))));

    // the marks switched off: the waterfall alone
    plotter.setDubMarks (false);
    image = picture (plotter, "wide-frames-off");
    QVERIFY (share (image, x2, top2, bottom2) < .2);
    QVERIFY (share (image, x1, top, qMin (bottom, plotHeight*7/10 - 12)) < .2);
  }

  // A replot: the waterfall drawn again from the rows kept of it, after it got another width
  // (the window, a splitter, a column beside it).  With a row only the row is drawn; the
  // spectrum panel is drawn once, from the newest row; the time stamps stand at their rows.
  // In the Q65-like modes (DUB) the whole panel was painted with every one of the some hundred
  // rows - seconds in which the window did not answer - and the time stamp landed at the top;
  // in the other modes the stamps vanished and the panel stayed empty until the next row.
  void aReplotDrawsTheRowsAndThePanelOnce_data ()
  {
    QTest::addColumn<QString> ("mode");
    QTest::newRow ("DUB") << "DUB";
    QTest::newRow ("FT8") << "FT8";
  }

  void aReplotDrawsTheRowsAndThePanelOnce ()
  {
    QFETCH (QString, mode);
    g_ColorTbl = dubxPalette ();
    {
      float none = 0.f;
      int one = 1, forget = -99;
      plotsave_ (&none, &one, &one, &forget);         // (the rows of the cases before this one)
    }
    CPlotter plotter;
    prepare (plotter);
    plotter.setMode (mode);
    plotter.setNsps (mode == "DUB" ? 30. : 15., mode == "DUB" ? 3600 : 1920);
    plotter.setSubMode (0);
    plotter.setHighQuality (true);
    plotter.setAutoLevel (true);
    plotter.setTimestamp (1);
    plotter.setDiskUTC (123456);
    QCoreApplication::processEvents ();
    int const fontHeight = QFontMetrics {QFont {}}.height ();
    int const panelTop = plotHeight*7/10 + 2;
    Scene scene;
    std::array<float, 2048> boundary {};
    boundary.fill (1.1e30f);
    auto feed = [&] (int rows, int carrierAt) {
      for (int i = 0; i < rows; ++i)
        {
          auto values = scene.row (3.e4);
          if (carrierAt > 0) values[carrierAt] += 3.e6f;        // 20 dB
          plotter.draw (values.data (), true, false);
        }
    };
    // white pixels (a time stamp; the line between two periods is green) in the rows under
    // 'top', left of the carriers
    auto written = [&] (QImage const& image, int top) {
      int count = 0;
      for (int y = top; y < top + fontHeight; ++y)
        for (int x = 5; x < 110; ++x)
          {
            QRgb const c = image.pixel (x, y);
            if (qRed (c) > 190 && qGreen (c) > 190 && qBlue (c) > 190) ++count;
          }
      return count;
    };
    auto curve = [&] (QImage const& image, int x) {
      for (int y = panelTop; y < plotHeight; ++y)
        {
          QColor const c = image.pixelColor (x, y);
          if (c.blue () > 200 && c.green () > 180 && c.red () > 90 && c.red () < 200) return y;
        }
      return plotHeight;
    };

    // an older period with a carrier at column 300, the line between two periods, the new
    // period, and in its newest rows a carrier at column 700
    feed (60, 300);
    plotter.draw (boundary.data (), true, false);
    feed (70, 0);
    QElapsedTimer timer;
    timer.start ();
    feed (12, 700);
    double const rowMs = timer.nsecsElapsed ()/12.e6;
    int const stampTop = 30 + 82 - fontHeight;        // (the line between the periods is row 82 now)
    auto before = picture (plotter, "replot-" + mode + "-before");
    int const stamp = written (before, stampTop);
    QVERIFY2 (stamp > 30, qPrintable (QString {"white pixels of the time stamp: %1"}.arg (stamp)));
    QVERIFY (written (before, 30) < 8);
    int const peak = curve (before, 700);
    int const ground = curve (before, 500);
    QVERIFY2 (peak < ground - 30, qPrintable (QString {"curve at the carrier row %1, beside it %2"}.arg (peak).arg (ground)));

    // twelve pixels narrower
    timer.restart ();
    plotter.resize (plotWidth - 12, plotHeight);
    QCoreApplication::processEvents ();
    double const replotMs = timer.nsecsElapsed ()/1.e6;
    auto after = picture (plotter, "replot-" + mode + "-after");
    int const rows = plotHeight*7/10 - 30;
    auto what = QString {"%1: a row with its panel %2 ms, the replot of %3 rows %4 ms; time stamp %5 white pixels at its row (%6 before), %7 at the top; curve at the carrier row %8, beside it %9"}
      .arg (mode).arg (rowMs, 0, 'f', 2).arg (rows).arg (replotMs, 0, 'f', 1).arg (written (after, stampTop)).arg (stamp)
      .arg (written (after, 30)).arg (curve (after, 700)).arg (curve (after, 500));
    qInfo ().noquote () << what;
    // the rows are there again ...
    for (int x : {300, 700})
      {
        int const y = 300 == x ? 30 + 82 + 30 : 30 + 5;
        QVERIFY2 (lightness (after.pixel (x, y)) > lightness (after.pixel (x + 20, y)) + 20., qPrintable (what));
      }
    // ... the time stamp at its row and nowhere else ...
    QVERIFY2 (written (after, stampTop) > stamp*8/10, qPrintable (what));
    QVERIFY2 (written (after, 30) < 8, qPrintable (what));
    // ... the panel shows the newest row ...
    QVERIFY2 (curve (after, 700) < curve (after, 500) - 30, qPrintable (what));
    QVERIFY2 (curve (after, 300) > curve (after, 500) - 12, qPrintable (what));
    // ... and all of it costs a fraction of what the rows cost when each came with its panel
    QVERIFY2 (replotMs < .25*rows*rowMs, qPrintable (what));

    // a replot before the time stamp of a period is due does not lose it
    plotter.draw (boundary.data (), true, false);
    feed (3, 0);
    plotter.resize (plotWidth, plotHeight);
    QCoreApplication::processEvents ();
    QVERIFY (written (picture (plotter, "replot-" + mode + "-early"), 30) < 8);
    feed (fontHeight - 3, 0);
    auto later = picture (plotter, "replot-" + mode + "-later");
    QVERIFY2 (written (later, 30) > stamp*8/10, qPrintable (QString {"white pixels of the new time stamp: %1"}.arg (written (later, 30))));
    // ... and one right after it was written keeps every row of it (the panel is drawn from
    // the newest row: the row itself must not be drawn over its text)
    plotter.resize (plotWidth - 12, plotHeight);
    QCoreApplication::processEvents ();
    auto const again = picture (plotter, "replot-" + mode + "-again");
    for (int y = 30; y < 30 + fontHeight; ++y)
      {
        int was = 0, is = 0;
        for (int x = 5; x < 110; ++x)
          {
            QRgb const a = later.pixel (x, y), b = again.pixel (x, y);
            if (qRed (a) > 190 && qGreen (a) > 190 && qBlue (a) > 190) ++was;
            if (qRed (b) > 190 && qGreen (b) > 190 && qBlue (b) > 190) ++is;
          }
        QVERIFY2 (std::abs (was - is) <= 1, qPrintable (QString {"row %1 of the time stamp: %2 white pixels, %3 after the replot"}.arg (y - 30).arg (was).arg (is)));
      }
    plotter.resize (plotWidth, plotHeight);
    QCoreApplication::processEvents ();
    later = picture (plotter, "replot-" + mode + "-later2");
    // (the one of the period before went down with its rows)
    QVERIFY2 (written (later, stampTop + fontHeight + 1) > stamp*8/10,
              qPrintable (QString {"white pixels of the older time stamp: %1"}.arg (written (later, stampTop + fontHeight + 1))));
  }
};

QTEST_MAIN (TestDubxWaterfallLevel)
#include "test_dubx_waterfall_level.moc"
