// -*- Mode: C++ -*-
// DUBX demo mode: who is on the synthetic band and what they send. Stations
// call CQ, answer each other and complete standard QSOs (call, report,
// R-report, RR73, 73), WSPR and FST4W stations beacon, and a station answers
// the operator: their CQ, a call to it, and each next step of the QSO.
// Qt-free (Demo/tests).
#ifndef DEMO_TRAFFIC_HPP__
#define DEMO_TRAFFIC_HPP__

#include "Demo/DemoSignalGenerator.hpp"

#include <random>
#include <string>
#include <vector>

namespace Demo
{
  // The operator's last transmission, as the GUI sent it.
  struct OperatorTx
  {
    std::string text;           // e.g. "K1ABC EA8DUB IL18"
    double frequency {0.0};     // Hz, the Tx frequency
    long long period {-1};      // the T/R period it went in (utc ms / period ms)
  };

  // What the operator's decoder covers, so that stations are put where it can decode them.
  struct Reception
  {
    double low {0.0};          // Hz: lowest frequency the decoder searches (0 with high 0: the mode's own band)
    double high {0.0};         // Hz: highest frequency the decoder searches
    double fTol {0.0};         // Hz: +- around rxFrequency that a single-signal decoder covers
    bool singleSignal {false}; // the decoder takes only one signal, at rxFrequency +- fTol (JT4; JT65 with VHF features)
    bool emeDelay {false};     // the GUI's "Decode after EME delay" setting is on
  };

  class Traffic
  {
  public:
    explicit Traffic (unsigned seed = std::random_device {} ());

    void setOperator (std::string const& call, std::string const& grid);
    // Use the band fMin..fMax (Hz, lowest tones) with up to maxStations at
    // once instead of the mode's audio passband (wideband I/Q)
    void setBand (double fMin, double fMax, int maxStations);
    // Where and how the operator's decoder listens. A new low, high,
    // singleSignal or emeDelay plans the band again (as reset does); fTol
    // alone does not. setBand's band comes before low and high.
    void setReception (Reception const&);
    // Forget every station and QSO (a new mode, or demo restarted).
    void reset ();

    // The transmissions of period number period (utc ms / period ms) in
    // spec's mode. rxFrequency: where the operator listens (single-signal
    // decoders get a station there). op: the operator's last transmission.
    std::vector<Transmission> next (ModeSpec const& spec, long long period,
                                    double rxFrequency, OperatorTx const& op);

  private:
    struct Station
    {
      std::string call;
      std::string grid;
      double frequency {1500.0};
      double dt {0.0};
      double snr {-10.0};
      int parity {0};
      bool busy {false};
      int beaconEvery {0};      // WSPR, FST4W: periods between beacons
      int channel {-1};         // its channel of the band plan (-1: none, or on the operator's Rx frequency)
    };

    struct Qso
    {
      int a {-1};               // the station that called CQ
      int b {-1};               // its partner: a station, or -2 the operator
      int step {0};             // 0 CQ, 1 call, 2 report, 3 R-report, 4 RR73, 5 73, 6 done
      int cqs {0};              // CQs without an answer
      int reportA {0};          // reports each side sends
      int reportB {0};
      long long lastPeriod {-1};
      long long opPeriod {-1};   // the operator transmission the station answers next
      long long answered {-1};   // the operator transmission it last answered
      bool onFrequency {false};  // single-signal decoder: the QSO on the operator's Rx frequency
    };

    // The band as channels: signals of one period never share one, unless
    // it is the only one.
    struct Plan
    {
      double low {0.0};         // Hz: the first channel
      double top {0.0};         // Hz: the highest frequency a signal starts at
      double guard {20.0};      // Hz free between neighbours
      double slot {70.0};       // Hz from a channel to the next: bandwidth + guard
      int channels {1};
      bool fixed {false};       // MSK144, FreqCal, Echo: one frequency
    };

    int freeStation (int parity);
    Plan plan (ModeTraits const&) const;
    double channelFrequency (int channel);
    bool channelBlocked (int channel) const;
    bool channelFree (int channel, int parity, int except) const;
    bool assignChannel (int station, bool keep, bool near = false, double nearHz = 0.0,
                        int choices = 3);
    void retune ();
    void endQso (Qso&);
    bool moonDelay (ModeSpec const&) const;
    bool hashedOperator () const;
    std::string report (int db, bool r) const;
    std::string messageFor (Qso const&) const;
    void handleOperator (ModeSpec const&, ModeTraits const&, long long period,
                         double rxFrequency, OperatorTx const& op);
    void populate (ModeSpec const&, ModeTraits const&);

    std::mt19937 m_rng;
    std::string m_myCall;
    std::string m_myGrid;
    std::vector<Station> m_stations;
    std::vector<Qso> m_qsos;
    ModeSpec m_spec;
    bool m_v1Messages {false};  // JT4, JT9, JT65: RRR rather than RR73, reports below 0
    long long m_lastOperatorPeriod {-2};
    std::string m_lastOperatorText;
    bool m_bandSet {false};
    double m_bandMin {0.0}, m_bandMax {0.0};
    int m_bandStations {0};
    Reception m_reception;
    Plan m_plan;
    double m_moon {0.0};        // s: the Moon's delay of this band plan (emeDelay)
    bool m_single {false};      // this period: a single-signal decoder at m_rx
    double m_rx {1500.0};       // Hz: the operator's Rx frequency this period
    double m_zone {0.0};        // Hz: +- around m_rx that holds one signal a period
    ModeTraits traits (ModeSpec const&) const;
  };
}

#endif
