#include "Demo/DemoTraffic.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace Demo
{
  namespace
  {
    struct Pool {char const * call; char const * grid;};
    // Demo stations chosen by the author (grids approximate)
    Pool const pool[] = {
      {"RD4D", "LO53"}, {"EA8DBM", "IL18"}, {"EA8DUB", "IL18"}, {"RA4HL", "LO53"},
      {"SP4ELF", "KO13"}, {"OK1DFC", "JO70"}, {"RW3BP", "KO85"}, {"UA3PTW", "KO84"},
      {"UA9FAD", "LO88"}, {"HB9Q", "JN37"},
      {"K1JT", "FN20"}, {"W5UN", "EM13"}, {"DL7APV", "JO62"}, {"SM2CEW", "KP15"},
      {"OK1KIR", "JO70"}, {"G4CCH", "IO92"}, {"VK7MO", "QE37"}, {"ZS6EME", "KG44"},
      {"K2UYH", "FN20"}, {"W7GJ", "DN27"}, {"I2FAK", "JN45"}, {"W5LUA", "EM13"},
      {"OK1CA", "JO70"}
    };

    std::vector<std::string> words (std::string const& s)
    {
      std::istringstream in (s);
      std::vector<std::string> w;
      std::string x;
      while (in >> x)
        {
          // "<K1JT>": a hashed call, the call itself here
          x.erase (std::remove_if (x.begin (), x.end (), [] (char c) {return c == '<' || c == '>';}),
                   x.end ());
          if (x.empty ()) continue;
          for (auto& c : x) c = char (std::toupper (static_cast<unsigned char> (c)));
          w.push_back (x);
        }
      return w;
    }

    // A standard callsign, as lib/77bit/packjt77.f90 packs one in 28 bits
    // (pack28, and stdcall in lib/qra/q65/q65_set_list.f90): a call area digit
    // second or third, a letter before it, a suffix of up to three letters;
    // /P and /R are allowed. Any other call goes as a hash, in <>.
    bool standardCall (std::string call)
    {
      auto const n0 = call.size ();
      if (n0 > 2 && (call.compare (n0 - 2, 2, "/P") == 0 || call.compare (n0 - 2, 2, "/R") == 0))
        call.erase (n0 - 2);
      // pack28's work-arounds for Swaziland's and Guinea's prefixes
      if (call.compare (0, 4, "3DA0") == 0) call = "3D0" + call.substr (4);
      else if (call.size () > 2 && call.compare (0, 2, "3X") == 0 && call[2] >= 'A' && call[2] <= 'Z')
        call = "Q" + call.substr (2);
      int const n = int (call.size ());
      if (n < 2 || n > 6) return false;
      for (auto c : call)
        if (!std::isdigit (static_cast<unsigned char> (c)) && !(c >= 'A' && c <= 'Z')) return false;
      int area = n - 1;
      while (area >= 1 && !std::isdigit (static_cast<unsigned char> (call[area]))) --area;
      if (area < 1 || area > 2) return false;         // the digit is the 2nd or 3rd character
      int digits = 0, letters = 0;
      for (int i = 0; i < area; ++i)
        {
          if (std::isdigit (static_cast<unsigned char> (call[i]))) ++digits; else ++letters;
        }
      if (!letters || digits >= area) return false;
      return n - 1 - area <= 3;
    }

    bool isGrid4 (std::string const& w)
    {
      return w.size () == 4 && w[0] >= 'A' && w[0] <= 'R' && w[1] >= 'A' && w[1] <= 'R'
        && std::isdigit (static_cast<unsigned char> (w[2]))
        && std::isdigit (static_cast<unsigned char> (w[3])) && w != "RR73";
    }

    bool isReport (std::string const& w, bool& r)
    {
      std::string x = w;
      r = false;
      if (!x.empty () && x[0] == 'R' && x.size () > 1 && (x[1] == '-' || x[1] == '+'))
        {
          r = true;
          x = x.substr (1);
        }
      if (x.size () < 2 || (x[0] != '-' && x[0] != '+')) return false;
      for (std::size_t i = 1; i < x.size (); ++i)
        if (!std::isdigit (static_cast<unsigned char> (x[i]))) return false;
      return true;
    }
  }

  Traffic::Traffic (unsigned seed)
    : m_rng {seed}
  {
  }

  void Traffic::setOperator (std::string const& call, std::string const& grid)
  {
    auto upper = [] (std::string s) {
      for (auto& c : s) c = char (std::toupper (static_cast<unsigned char> (c)));
      return s;
    };
    m_myCall = upper (call);
    m_myGrid = upper (grid).substr (0, 4);
  }

  void Traffic::setBand (double fMin, double fMax, int maxStations)
  {
    if (m_bandSet && fMin == m_bandMin && fMax == m_bandMax && maxStations == m_bandStations) return;
    m_bandSet = true;
    m_bandMin = fMin;
    m_bandMax = fMax;
    m_bandStations = maxStations;
    reset ();
  }

  void Traffic::setReception (Reception const& r)
  {
    bool again = r.singleSignal != m_reception.singleSignal || r.emeDelay != m_reception.emeDelay;
    if (!again && (r.low != m_reception.low || r.high != m_reception.high))
      {
        // New limits matter when they move the channels: a waterfall made
        // wider than the mode's own band leaves every station where it is.
        again = true;
        if (!m_spec.mode.empty ())
          {
            auto const t = traits (m_spec);
            auto const before = plan (t);
            auto const kept = m_reception;
            m_reception = r;
            auto const after = plan (t);
            m_reception = kept;
            again = before.low != after.low || before.top != after.top
              || before.channels != after.channels;
          }
      }
    m_reception = r;
    if (again) reset ();
  }

  ModeTraits Traffic::traits (ModeSpec const& spec) const
  {
    auto t = modeTraits (spec);
    if (m_bandSet)
      {
        t.fMin = m_bandMin;
        t.fMax = m_bandMax;
        t.maxStations = m_bandStations;
        t.fixedFrequency = false;
      }
    return t;
  }

  void Traffic::reset ()
  {
    m_stations.clear ();
    m_qsos.clear ();
    m_lastOperatorPeriod = -2;
    m_lastOperatorText.clear ();
  }

  std::string Traffic::report (int db, bool r) const
  {
    if (m_v1Messages) db = std::min (db, -1);
    db = std::max (-30, std::min (db, 49));
    char buf[8];
    std::snprintf (buf, sizeof buf, "%s%c%02d", r ? "R" : "", db < 0 ? '-' : '+', std::abs (db));
    return buf;
  }

  // EME signals come about 2.5 s late and, with "Decode after EME delay",
  // the decoders of these modes expect that (FST4's then look nowhere else).
  bool Traffic::moonDelay (ModeSpec const& spec) const
  {
    if (!m_reception.emeDelay) return false;
    auto const& m = spec.mode;
    if (m == "FST4" || m == "FST4W" || m == "JT65" || m == "JT4") return true;
    if (m == "Q65") return spec.trPeriod >= 30.0;
    if (m == "DUB") return spec.trPeriod >= 30.0 && spec.submode != 13;   // not DUB-HF
    return false;
  }

  // The operator's call does not fit a 77-bit message's 28 bits: stations
  // send it hashed, "<EA8/RD4D> K1JT -12"
  bool Traffic::hashedOperator () const
  {
    auto const& m = m_spec.mode;
    return (m == "FT8" || m == "FT4" || m == "FT2" || m == "FST4" || m == "Q65" || m == "DUB"
            || m == "MSK144") && !m_myCall.empty () && !standardCall (m_myCall);
  }

  // The band in channels a guard apart. The whole signal lies in the band:
  // the mode's own, cut to what the operator's decoder searches (with a
  // margin at its lower edge, where a signal right on the limit is lost),
  // or setBand's.
  Traffic::Plan Traffic::plan (ModeTraits const& t) const
  {
    Plan p;
    p.guard = std::max (20.0, 0.25 * t.bandwidth);
    p.slot = t.bandwidth + p.guard;
    p.fixed = t.fixedFrequency;
    double low = t.fMin;
    double high = t.fMax;
    if (!m_bandSet && !t.fixedFrequency && (m_reception.low != 0.0 || m_reception.high != 0.0))
      {
        double const wLow = m_reception.low + std::max (20.0, 0.1 * t.bandwidth);
        double const wHigh = m_reception.high > 0.0 ? m_reception.high : high;
        if (std::min (high, wHigh) > std::max (low, m_reception.low))
          {
            low = std::max (low, wLow);
            high = std::min (high, wHigh);
          }
        else
          {
            // the decoder searches outside the mode's band: there, then
            low = wLow;
            high = wHigh;
          }
      }
    p.low = low;
    p.top = high - t.bandwidth;
    if (t.fixedFrequency || p.top < p.low)
      {
        // one frequency, or a window narrower than a signal: one channel at its lower edge
        p.top = p.low;
        p.channels = 1;
      }
    else
      {
        p.channels = int (std::floor ((p.top - p.low) / p.slot)) + 1;
      }
    return p;
  }

  // A channel's frequency, off its centre by up to a quarter of the guard
  // so that the band does not look like a comb
  double Traffic::channelFrequency (int channel)
  {
    auto const& p = m_plan;
    if (p.fixed) return p.low;
    if (p.channels <= 1) return std::ceil (p.low);
    std::uniform_real_distribution<double> jitter (-0.25 * p.guard, 0.25 * p.guard);
    double f = std::round (p.low + channel * p.slot + jitter (m_rng));
    if (f > p.top) f = std::floor (p.top);
    if (f < p.low) f = std::ceil (p.low);
    return f;
  }

  // Single-signal decoder: the channels that reach into the operator's zone
  bool Traffic::channelBlocked (int channel) const
  {
    return m_single
      && std::abs (m_plan.low + channel * m_plan.slot - m_rx) < m_zone + 0.25 * m_plan.guard + 1.0;
  }

  // No other busy station of this parity has the channel. Stations of the
  // other parity never transmit in the same period and may share it;
  // beacons (parity -1) have no parity.
  bool Traffic::channelFree (int channel, int parity, int except) const
  {
    for (int i = 0; i < int (m_stations.size ()); ++i)
      {
        auto const& s = m_stations[i];
        if (i != except && s.busy && s.channel == channel && (parity < 0 || s.parity == parity))
          return false;
      }
    return true;
  }

  // A channel for a station that becomes active: its last one if it may
  // keep it and it is free, else one of the choices (three) free ones
  // nearest to nearHz, or any free one. false: none was free (it then
  // shares one).
  bool Traffic::assignChannel (int x, bool keep, bool near, double nearHz, int choices)
  {
    auto& s = m_stations[x];
    auto const& p = m_plan;
    if (p.channels <= 1)
      {
        s.channel = 0;
        s.frequency = channelFrequency (0);
        return true;
      }
    if (keep && s.channel >= 0 && s.channel < p.channels && !channelBlocked (s.channel)
        && channelFree (s.channel, s.parity, x))
      return true;
    std::vector<int> free;
    for (int c = 0; c < p.channels; ++c)
      if (!channelBlocked (c) && channelFree (c, s.parity, x)) free.push_back (c);
    bool const found = !free.empty ();
    if (!found)
      for (int c = 0; c < p.channels; ++c)
        if (!channelBlocked (c)) free.push_back (c);
    if (free.empty ())
      for (int c = 0; c < p.channels; ++c) free.push_back (c);
    int count = int (free.size ());
    if (near)
      {
        std::sort (free.begin (), free.end (), [&] (int l, int r) {
            return std::abs (p.low + l * p.slot - nearHz) < std::abs (p.low + r * p.slot - nearHz);});
        count = std::min (count, std::max (1, choices));
      }
    std::uniform_int_distribution<int> pick (0, count - 1);
    s.channel = free[pick (m_rng)];
    s.frequency = channelFrequency (s.channel);
    return found;
  }

  void Traffic::endQso (Qso& qs)
  {
    qs.step = 6;
    if (qs.a >= 0) m_stations[qs.a].busy = false;
    if (qs.b >= 0) m_stations[qs.b].busy = false;
  }

  // Single-signal decoder: one signal a period within m_zone of the
  // operator's Rx frequency. The QSO the operator tuned to becomes the
  // on-frequency one; the others keep, or get, channels outside the zone.
  void Traffic::retune ()
  {
    Qso * on = nullptr;
    Qso * tuned = nullptr;
    double nearest = m_zone;
    for (auto& qs : m_qsos)
      {
        if (qs.step >= 6 || qs.a < 0 || qs.b == -2) continue;
        if (qs.onFrequency) {on = &qs; continue;}
        auto const& s = m_stations[qs.a];
        double const d = std::abs (s.frequency - m_rx);
        if (s.channel >= 0 && d < nearest) {nearest = d; tuned = &qs;}
      }
    if (tuned)
      {
        if (on) on->onFrequency = false;        // stays near where it was
        tuned->onFrequency = true;
        for (int const x : {tuned->a, tuned->b})
          if (x >= 0) m_stations[x].channel = -1;
      }
    for (auto& qs : m_qsos)
      {
        if (qs.step >= 6 || qs.a < 0 || qs.b == -2 || qs.onFrequency) continue;
        for (int const x : {qs.a, qs.b})
          {
            if (x < 0) continue;
            auto& s = m_stations[x];
            if (s.channel >= 0 && !channelBlocked (s.channel) && std::abs (s.frequency - m_rx) >= m_zone)
              continue;
            auto const& a = m_stations[qs.a];
            if (x == qs.b && a.channel >= 0 && channelFree (a.channel, s.parity, x))
              {
                s.channel = a.channel;          // with its CQ station
                s.frequency = a.frequency;
                continue;
              }
            s.channel = -1;
            if (!assignChannel (x, false, true, s.frequency, 1))    // the least move
              {
                endQso (qs);                    // no room left outside the zone
                break;
              }
          }
      }
  }

  int Traffic::freeStation (int parity)
  {
    std::vector<int> free;
    for (int i = 0; i < int (m_stations.size ()); ++i)
      if (!m_stations[i].busy) free.push_back (i);
    if (free.empty ()) return -1;
    std::uniform_int_distribution<int> pick (0, int (free.size ()) - 1);
    int const i = free[pick (m_rng)];
    if (parity >= 0) m_stations[i].parity = parity;
    return i;
  }

  void Traffic::populate (ModeSpec const& spec, ModeTraits const& t)
  {
    if (!m_stations.empty () && spec.mode == m_spec.mode && spec.submode == m_spec.submode
        && spec.trPeriod == m_spec.trPeriod)
      return;
    reset ();
    m_spec = spec;
    m_plan = plan (t);
    m_v1Messages = spec.mode == "JT4" || spec.mode == "JT9" || spec.mode == "JT65";
    std::vector<int> order (sizeof pool / sizeof pool[0]);
    for (int i = 0; i < int (order.size ()); ++i) order[i] = i;
    std::shuffle (order.begin (), order.end (), m_rng);
    int const n = std::min (int (order.size ()), 2 * t.maxStations + 6);
    m_stations.reserve (n);
    std::uniform_real_distribution<double> snr (t.snrMin, t.snrMax);
    std::uniform_real_distribution<double> dt (-t.dtSpread, t.dtSpread);
    std::uniform_int_distribution<int> coin (0, 1);
    std::uniform_int_distribution<int> every (2, 5);
    // Off the Moon: every signal late by its delay, and each station's clock
    bool const moon = moonDelay (spec);
    std::uniform_real_distribution<double> delay (2.4, 2.7);
    std::uniform_real_distribution<double> clock (-0.15, 0.15);
    m_moon = moon ? delay (m_rng) : 0.0;
    for (int i = 0; i < n; ++i)
      {
        Station s;
        s.call = pool[order[i]].call;
        if (s.call == m_myCall) continue;
        s.grid = pool[order[i]].grid;
        s.snr = std::round (snr (m_rng));
        s.dt = moon ? m_moon + clock (m_rng)
          : std::max (0.1 - t.startDelay, std::round (10.0 * dt (m_rng)) / 10.0);
        s.parity = coin (m_rng);
        s.beaconEvery = every (m_rng);
        m_stations.push_back (s);
      }
    if (!t.qso)
      {
        // Beacons keep a frequency: a channel each while there are enough
        // (next moves one that meets another in a period)
        std::vector<int> channels (m_plan.channels);
        for (int c = 0; c < m_plan.channels; ++c) channels[c] = c;
        std::shuffle (channels.begin (), channels.end (), m_rng);
        for (int i = 0; i < int (m_stations.size ()); ++i)
          {
            m_stations[i].channel = channels[i % m_plan.channels];
            m_stations[i].frequency = channelFrequency (m_stations[i].channel);
          }
      }
    // QSO modes: a station gets its channel when it becomes active
  }

  std::string Traffic::messageFor (Qso const& q) const
  {
    auto const& a = q.a >= 0 ? m_stations[q.a].call : m_myCall;
    auto const& b = q.b >= 0 ? m_stations[q.b].call : m_myCall;
    if ((q.a == -2 || q.b == -2) && q.step > 0 && hashedOperator ())
      {
        // To an operator whose call goes hashed, and so without a grid:
        // "<EA8/RD4D> K1JT", "<EA8/RD4D> K1JT R-12", "<EA8/RD4D> K1JT RR73"
        std::string const head = "<" + m_myCall + "> " + (q.a >= 0 ? a : b);
        switch (q.step)
          {
          case 1: return head;
          case 2: return head + " " + report (q.reportA, false);
          case 3: return head + " " + report (q.reportB, true);
          case 4: return head + " RR73";
          default: return head + " 73";
          }
      }
    switch (q.step)
      {
      case 0: return "CQ " + a + " " + m_stations[q.a].grid;
      case 1: return a + " " + b + " " + (q.b >= 0 ? m_stations[q.b].grid : m_myGrid);
      case 2: return b + " " + a + " " + report (q.reportA, false);
      case 3: return a + " " + b + " " + report (q.reportB, true);
      case 4: return b + " " + a + (m_v1Messages ? " RRR" : " RR73");
      default: return a + " " + b + " 73";
      }
  }

  void Traffic::handleOperator (ModeSpec const& spec, ModeTraits const& t, long long period,
                                double rxFrequency, OperatorTx const& op)
  {
    if (m_myCall.empty () || op.text.empty () || !t.qso) return;
    bool const jtty = spec.mode == "JTTY";
    // Only a transmission in the last period (any recent one for JTTY), once
    if (!jtty && op.period != period - 1) return;
    if (op.period == m_lastOperatorPeriod && op.text == m_lastOperatorText) return;
    m_lastOperatorPeriod = op.period;
    m_lastOperatorText = op.text;

    auto const w = words (op.text);
    if (w.empty ()) return;
    // The old 72-bit messages (JT65, JT9, JT4) have no hashed calls: nobody
    // answers a call that is not a standard one
    if (m_v1Messages && !standardCall (m_myCall)) return;
    int const replyParity = int ((op.period + 1) % 2);
    std::uniform_int_distribution<int> rep (-22, -3);

    // The operator's CQ: a free station answers near their Tx frequency
    if (w[0] == "CQ")
      {
        for (auto& q : m_qsos)
          if (q.step < 6 && (q.a == -2 || q.b == -2))
            {
              // The station that answered the last CQ calls again; a QSO the
              // operator has left is over.
              if (q.a == -2 && q.step == 1) {q.opPeriod = op.period; return;}
              q.step = 6;
              if (q.a >= 0) m_stations[q.a].busy = false;
              if (q.b >= 0) m_stations[q.b].busy = false;
            }
        std::uniform_real_distribution<double> u (0.0, 1.0);
        if (u (m_rng) > 0.85) return;                           // nobody heard it
        int const x = freeStation (replyParity);
        if (x < 0) return;
        auto& s = m_stations[x];
        s.busy = true;
        // near the operator's Tx frequency; a single-signal decoder: on its Rx frequency (next)
        if (m_single) s.channel = -1;
        else assignChannel (x, false, true, op.frequency > 0 ? op.frequency : rxFrequency);
        Qso q;
        q.a = -2;
        q.b = x;
        q.step = 1;
        q.reportA = rep (m_rng);
        q.reportB = rep (m_rng);
        q.lastPeriod = op.period;
        q.opPeriod = op.period;
        m_qsos.push_back (q);
        return;
      }

    // A message to a demo station: "<X> <MYCALL> ..."
    if (w.size () < 2 || w[1] != m_myCall) return;
    int x = -1;
    for (int i = 0; i < int (m_stations.size ()); ++i)
      if (m_stations[i].call == w[0]) x = i;
    if (x < 0) return;
    std::string const third = w.size () > 2 ? w[2] : std::string {};
    bool r = false;
    bool const isRep = isReport (third, r);

    // Its QSO with the operator, if any, and any other QSO it is in
    Qso * mine = nullptr;
    for (auto& q : m_qsos)
      if (q.step < 6 && ((q.a == x && q.b == -2) || (q.a == -2 && q.b == x))) mine = &q;
    if (!mine)
      {
        for (auto& q : m_qsos)
          if (q.step < 6 && (q.a == x || q.b == x))
            {
              // A station calling CQ takes the operator's call, also when
              // another station called it in the same period; one in a QSO is busy.
              if (q.a == x && q.b != -2 && (q.step <= 1 || (q.step == 2 && q.lastPeriod == op.period)))
                {
                  if (q.b >= 0) m_stations[q.b].busy = false;
                  q.b = -2;
                  q.onFrequency = false;
                  mine = &q;
                }
              else
                return;
            }
      }
    // Stations of QSOs the operator has left wait off the band plan: the
    // one they work now has a channel of its own
    for (auto const& q : m_qsos)
      if (q.step < 6 && (q.a == -2 || q.b == -2) && &q != mine)
        m_stations[q.a >= 0 ? q.a : q.b].channel = -1;
    m_stations[x].busy = true;
    m_stations[x].parity = replyParity;
    // It stays where it is, or was last heard, if it can; a single-signal
    // decoder: on the operator's Rx frequency (next)
    if (m_single) m_stations[x].channel = -1;
    else assignChannel (x, true, true, m_stations[x].channel >= 0 ? m_stations[x].frequency
                        : op.frequency > 0 ? op.frequency : rxFrequency);
    if (!mine)
      {
        m_qsos.push_back (Qso {});
        mine = &m_qsos.back ();
        mine->a = x;
        mine->b = -2;
        mine->reportA = rep (m_rng);
        mine->reportB = rep (m_rng);
      }
    mine->lastPeriod = op.period;
    mine->opPeriod = op.period;
    bool const xIsA = mine->a == x;
    // The next step is the station's answer to what the operator sent.
    if (third.empty () || isGrid4 (third))
      mine->step = xIsA ? 2 : 1;                      // a call: X sends a report (or its call again)
    else if (isRep && !r)
      mine->step = xIsA ? 4 : 3;                      // a report: R-report (X answered the CQ)
    else if (isRep && r)
      mine->step = xIsA ? 4 : 5;                      // R-report: RR73
    else if (third == "RR73" || third == "RRR")
      mine->step = xIsA ? 6 : 5;                      // X sends 73
    else if (third == "73")
      mine->step = 6;
    if (mine->step >= 6) m_stations[x].busy = false;
    // X's answer must be one it sends: steps 0, 2 and 4 when it called CQ,
    // 1, 3 and 5 when it answered the operator's.
    if (mine->step < 6 && (mine->step % 2 == 0) != xIsA) ++mine->step;
  }

  std::vector<Transmission> Traffic::next (ModeSpec const& spec, long long period,
                                           double rxFrequency, OperatorTx const& op)
  {
    std::vector<Transmission> out;
    auto const t = traits (spec);
    if (!t.supported) return out;
    populate (spec, t);
    std::normal_distribution<double> jitter (0.0, 1.0);
    std::uniform_real_distribution<double> u (0.0, 1.0);
    bool const moon = moonDelay (spec);

    auto emit = [&] (Station const& s, std::string const& text) {
      Transmission tx;
      tx.text = text;
      tx.frequency = s.frequency;
      // off the Moon: its delay and the station's clock, nothing else
      tx.dt = moon ? s.dt
        : std::max (-t.startDelay, s.dt + (t.dtSpread > 0.0 ? 0.03 * jitter (m_rng) : 0.0));
      tx.snr = s.snr + 1.5 * jitter (m_rng);
      if (spec.mode == "JTTY")
        {
          // Anywhere in the block, one after another
          std::uniform_real_distribution<double> at (0.0, spec.trPeriod - 4.0);
          tx.dt = std::round (at (m_rng) * 10.0) / 10.0;
        }
      out.push_back (tx);
    };

    // FreqCal and Echo: one steady carrier at the operator's Rx frequency
    if (spec.mode == "FreqCal" || spec.mode == "Echo")
      {
        Station s;
        s.frequency = spec.mode == "Echo" ? 1500.0 : (rxFrequency > 0 ? rxFrequency + 3.0 : 1500.0);
        s.snr = spec.mode == "Echo" ? -12.0 : 10.0;
        emit (s, "TONE");
        return out;
      }

    int const q = int (period % 2);
    // One channel: one signal a period
    int const maxTx = m_plan.channels <= 1 ? 1 : std::min (t.maxStations, m_plan.channels);

    // Beacons: WSPR and FST4W
    if (!t.qso)
      {
        int const powers[] = {20, 23, 27, 30, 33, 37, 40};
        std::vector<char> used (m_plan.channels, 0);
        for (int i = 0; i < int (m_stations.size ()) && int (out.size ()) < maxTx; ++i)
          {
            auto& s = m_stations[i];
            if ((period + i) % s.beaconEvery) continue;
            if (s.channel < 0 || s.channel >= m_plan.channels || used[s.channel])
              {
                // its channel is taken this period: another one from now on
                std::vector<int> free;
                for (int c = 0; c < m_plan.channels; ++c) if (!used[c]) free.push_back (c);
                std::uniform_int_distribution<int> pick (0, int (free.size ()) - 1);
                s.channel = free[pick (m_rng)];
                s.frequency = channelFrequency (s.channel);
              }
            used[s.channel] = 1;
            std::string const call = s.call;
            emit (s, call + " " + s.grid + " " + std::to_string (powers[(i + period / 7) % 7]));
          }
        return out;
      }

    // A single-signal decoder hears its Rx frequency +- F Tol and nothing
    // else: the operator's partner and one ordinary QSO are there, one
    // signal a period, and everybody else is a channel or more away.
    m_single = m_reception.singleSignal && !t.fixedFrequency && !m_bandSet;
    m_rx = rxFrequency > 0.0 ? rxFrequency : 1500.0;
    m_zone = std::max (10.0, m_reception.fTol) + m_plan.slot;

    handleOperator (spec, t, period, rxFrequency, op);
    if (m_single) retune ();

    // Keep the band busy: new CQs while there are free stations, and
    // channels: a QSO has a station in each parity, the operator's partner
    // needs one more.
    int active = 0;
    bool onFrequency = false;
    for (auto const& qs : m_qsos)
      if (qs.step < 6 && qs.a != -2 && qs.b != -2)
        {
          ++active;
          if (qs.onFrequency) onFrequency = true;
        }
    int target = std::max (1, (t.maxStations * 2) / 3);
    if (m_plan.channels <= 1)
      {
        target = 1;
      }
    else if (m_single)
      {
        int outside = 0;
        for (int c = 0; c < m_plan.channels; ++c) if (!channelBlocked (c)) ++outside;
        target = std::min (target, 1 + outside);
      }
    else
      {
        target = std::min (target, m_plan.channels - 1);
      }
    while (active < target)
      {
        int const a = freeStation (q);
        if (a < 0) break;
        auto& s = m_stations[a];
        s.busy = true;
        Qso qs;
        qs.a = a;
        if (m_single && !onFrequency)
          {
            qs.onFrequency = onFrequency = true;
            s.channel = -1;
          }
        else if (!assignChannel (a, false) && m_single)
          {
            s.busy = false;                          // no room outside the operator's zone
            break;
          }
        std::uniform_int_distribution<int> rep (-24, 5);
        qs.reportA = rep (m_rng);
        qs.reportB = rep (m_rng);
        m_qsos.push_back (qs);
        ++active;
      }
    // A sparse band: few CQs go unanswered
    double const answers = target <= 2 ? 0.85 : 0.6;

    // The operator's QSO goes first: a narrow mode (MSK144) has room for one signal
    std::stable_partition (m_qsos.begin (), m_qsos.end (),
                           [] (Qso const& x) {return x.a == -2 || x.b == -2;});
    bool zoneTaken = false;     // single-signal decoder: a signal on the Rx frequency this period
    for (auto& qs : m_qsos)
      {
        if (qs.step >= 6 || int (out.size ()) >= maxTx) continue;
        bool const aSpeaks = qs.step % 2 == 0;
        int const who = aSpeaks ? qs.a : qs.b;
        if (who < 0) continue;                       // the operator's turn
        auto& s = m_stations[who];
        bool const operatorQso = qs.a == -2 || qs.b == -2;
        int const parity = operatorQso ? s.parity
          : (aSpeaks ? m_stations[qs.a].parity : 1 - m_stations[qs.a].parity);
        if (parity != q || qs.lastPeriod == period) continue;
        if (operatorQso)
          {
            // One answer to each operator transmission, sent the period after
            // it (JTTY: in the next block); silent operator: over after a while
            bool const jttyMode = spec.mode == "JTTY";
            if (qs.answered == qs.opPeriod || (!jttyMode && period != qs.opPeriod + 1))
              {
                if (period - qs.opPeriod > 8) {qs.step = 6; s.busy = false;}
                continue;
              }
            if (m_single)
              {
                s.frequency = m_rx;                  // wherever the operator listens now
                zoneTaken = true;
              }
            else if (s.channel < 0)
              {
                assignChannel (who, false, true, op.frequency > 0 ? op.frequency : m_rx);
              }
            emit (s, messageFor (qs));
            qs.lastPeriod = period;
            qs.answered = qs.opPeriod;
            if (qs.step == 5)
              {
                qs.step = 6;
                s.busy = false;
              }
            continue;
          }
        if (m_single && qs.onFrequency)
          {
            if (zoneTaken) continue;                 // the operator's partner has the frequency
            s.frequency = m_rx;
            zoneTaken = true;
          }
        emit (s, messageFor (qs));
        qs.lastPeriod = period;
        if (u (m_rng) < 0.08) continue;              // not copied: sent again next time
        if (qs.step == 0)
          {
            if (qs.b == -2) continue;
            if (u (m_rng) < answers || qs.cqs >= 3)
              {
                int const b = freeStation (1 - q);
                if (b >= 0)
                  {
                    auto& sb = m_stations[b];
                    sb.busy = true;
                    if (m_single && qs.onFrequency)
                      {
                        sb.channel = -1;             // on the Rx frequency, as the CQ
                      }
                    else if ((t.maxStations <= 4 || m_single || m_plan.channels <= 1)
                             && s.channel >= 0 && channelFree (s.channel, sb.parity, b))
                      {
                        // a narrow band holds few signals, and a single-signal
                        // decoder hears one frequency: answer on the CQ's
                        sb.channel = s.channel;
                        sb.frequency = s.frequency;
                      }
                    else
                      {
                        assignChannel (b, false);
                      }
                    qs.b = b;
                    qs.step = 1;
                  }
              }
            if (qs.step == 0 && ++qs.cqs > 5) {qs.step = 6; s.busy = false;}
            continue;
          }
        if (++qs.step >= 6)
          {
            s.busy = false;
            if (qs.a >= 0) m_stations[qs.a].busy = false;
            if (qs.b >= 0) m_stations[qs.b].busy = false;
          }
      }
    m_qsos.erase (std::remove_if (m_qsos.begin (), m_qsos.end (),
                                  [] (Qso const& x) {return x.step >= 6;}),
                  m_qsos.end ());
    return out;
  }
}
