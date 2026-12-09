// -*- Mode: C++ -*-
#ifndef DUBX_PERIOD_BAR_HPP_
#define DUBX_PERIOD_BAR_HPP_

#include <QElapsedTimer>
#include <QProgressBar>
#include <QString>

class QTimer;

// The T/R period bar of the status bar.
//
// A QProgressBar, so that MainWindow drives it as before: value = whole seconds into
// the period, maximum = the T/R period.  It paints itself in the DUBX look:
//
//   [RX 1st 0:42 ········ EME · 60A · Doppler +120 Hz ········ −0:18 › 2nd]
//
//   - a state chip, cool cyan while receiving and warm coral while transmitting
//     (a gentle pulse while transmitting), cross-faded when the state changes;
//   - the swept part is a calm tint with a saturated rail along the bottom edge that
//     carries the bright head and the ticks; nothing bright passes behind a text;
//   - every text is drawn twice, clipped to the swept and to the unswept part, each in
//     a colour that reads at 4.5:1 or better on what is behind it there;
//   - which period of the pair this is (1st = even, 2nd = odd, from the UTC clock),
//     the time elapsed and the time remaining (seconds below 60 s, m:ss from 60 s);
//   - the next period boundary at the right end, marked with the colour of whose turn
//     comes next once that is known;
//   - ticks every 5 s .. 1 min depending on the period;
//   - in the middle "EME", the DUB submode and the Doppler shift when they are set;
//   - when the bar is narrow it drops, in this order, the middle text, the period
//     names, the time elapsed and at last the chip (its colour stays);
//   - the sweep moves continuously between the whole-second updates: the fraction is
//     taken from the UTC clock (the clock MainWindow counts the period with) when it
//     agrees with the value, and advanced on a monotonic clock.
//
// The frame timer runs only while the value keeps changing (monitoring or
// transmitting), at 30 frames a second at most, and stops when the bar is idle, hidden,
// or its window is minimized or not exposed; it starts again when the bar is back on
// screen.  The time shown never depends on the timer: it is computed from the clocks
// at each paint.  With animations off the bar steps once a second and does not pulse.
//
// The legacy colour sheets MainWindow sets do not change the look; a red chunk in
// them is read as "transmitting" until setTransmitting() is called once.
class DubxPeriodBar
  : public QProgressBar
{
  Q_OBJECT

public:
  explicit DubxPeriodBar (QWidget * parent = nullptr);
  ~DubxPeriodBar () override;

  QSize sizeHint () const override;
  QSize minimumSizeHint () const override;

  // Explicit state, preferred to what the bar works out by itself.
  void setTransmitting (bool);
  // The T/R period in seconds (fractional periods allowed) and whether we transmit
  // in the first (even) period of each pair.
  void setPeriod (double seconds, bool txFirst);
  // "60A", "HF", ... and the Doppler shift in Hz; an empty submode hides both, a NaN
  // Doppler hides the Doppler.
  void setDubInfo (QString const& submode, double dopplerHz);
  void setEme (bool);

  bool transmitting () const;
  // seconds into the period as painted, with the fraction between value updates
  double phase () const;
  // the lowest contrast ratio between a text and its ground in the last paint
  double minTextContrast () const {return m_minContrast;}

protected:
  void paintEvent (QPaintEvent *) override;
  bool event (QEvent *) override;
  void hideEvent (QHideEvent *) override;
  void showEvent (QShowEvent *) override;

private:
  void onValueChanged (int);
  void readLegacySheet (QString const&);
  void schedule ();
  void tick ();
  bool onScreen () const;
  double period () const;
  bool idle () const;
  int slotOf (double utcSeconds) const;   // 0: 1st/even, 1: 2nd/odd
  double utcSeconds () const;
  QString clock (double seconds, bool remaining) const;

  QTimer * m_frame;
  QElapsedTimer m_clock;

  // the anchor of the interpolated phase
  double m_anchorPhase;
  qint64 m_anchorAt;
  qint64 m_changedAt;     // last value change, ms on m_clock; <0: never
  qint64 m_wrappedAt;     // last start of a period, for the boundary flash
  int m_lastValue;

  bool m_txExplicitSet;
  bool m_txExplicit;
  bool m_txFromSheet;
  double m_txBlend;       // 0 Rx colour .. 1 Tx colour
  qint64 m_blendAt;

  double m_period;        // 0: use maximum ()
  int m_txSlot;           // -1 unknown, else the slot we transmit in
  bool m_txSlotExplicit;

  QString m_submode;
  double m_doppler;
  bool m_eme;
  bool m_mapped;          // between a show and a hide event, spontaneous ones included
  double m_minContrast;
};

#endif
