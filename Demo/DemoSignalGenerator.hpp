// -*- Mode: C++ -*-
// DUBX demo mode: a synthetic band for the current mode, made of the same
// transmissions the GUI's own transmitter would send (lib/streaming_encode.f90
// demo_slot_render), plus Gaussian noise. Qt-free so the generator can be
// tested on its own (Demo/tests).
#ifndef DEMO_SIGNAL_GENERATOR_HPP__
#define DEMO_SIGNAL_GENERATOR_HPP__

#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace Demo
{
  // The mode as the GUI names it (MainWindow::m_mode), its submode
  // (m_nSubMode: 0 for A, DUB_HF_SUBMODE for DUB-HF) and T/R period in s.
  struct ModeSpec
  {
    std::string mode;
    int submode {0};
    double trPeriod {15.0};
  };

  // What the demo knows about a mode.
  struct ModeTraits
  {
    bool supported {false};     // demo_slot_render renders it
    int renderMode {0};         // demo_slot_render's mode number
    double startDelay {0.0};    // s after the period start that a transmission begins (Modulator)
    double duration {0.0};      // s of signal
    double bandwidth {0.0};     // Hz above the nominal frequency
    double snrMin {-20.0};      // dB in 2500 Hz: near the decoder's threshold
    double snrMax {5.0};
    double dtSpread {0.3};      // s: DT jitter, +-
    double fMin {300.0};        // Hz: nominal frequencies the band uses
    double fMax {2800.0};
    int maxStations {8};        // transmissions a period can hold
    bool qso {true};            // stations make QSOs (false: beacons, WSPR and FST4W)
    bool fixedFrequency {false};// MSK144: every signal at 1000 Hz (the GUI's fast mode)
    bool meteorPings {false};   // MSK144: the signal comes in short pings
    bool fading {false};        // EME-ish slow fading and a little Doppler drift
  };

  ModeTraits modeTraits (ModeSpec const&);

  // One transmission in a period.
  struct Transmission
  {
    std::string text;           // the message, as typed in a Tx box
    double frequency {1500.0};  // Hz, as the GUI's Tx frequency
    double dt {0.0};            // s, relative to the mode's nominal start
    double snr {-10.0};         // dB in 2500 Hz
    double drift {0.0};         // Hz over the transmission (fading modes)
  };

  // Render one station's transmission at 12000 Hz, peak 1.0, from its first
  // sample; empty when the text does not encode in the mode.
  std::vector<float> renderTransmission (ModeSpec const&, std::string const& text, double frequency);

  class SignalGenerator
  {
  public:
    explicit SignalGenerator (unsigned seed = std::random_device {} ());

    // The audio of one whole T/R period at 12000 Hz, starting at the
    // period's first sample: noise with every transmission added. Noise RMS
    // is noiseRms (int16 units); samples are clipped to int16.
    std::vector<std::int16_t> period (ModeSpec const&, std::vector<Transmission> const&,
                                      double noiseRms = 300.0);

    // Same, as float with noise RMS 1.0, for the wideband source.
    std::vector<float> periodFloat (ModeSpec const&, std::vector<Transmission> const&);

    std::mt19937& rng () {return m_rng;}
    void reset () {m_tail.clear (); m_tailMode = {};}

  private:
    void addTransmission (std::vector<float>& out, ModeSpec const&, ModeTraits const&,
                          Transmission const&);
    std::mt19937 m_rng;
    std::vector<float> m_tail;  // signal past the end of the last block
    ModeSpec m_tailMode;
  };
}

#endif
