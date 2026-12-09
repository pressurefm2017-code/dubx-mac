// -*- Mode: C++ -*-
#ifndef METERWIDGET_H
#define METERWIDGET_H

#include <QElapsedTimer>
#include <QWidget>

class QTimer;

// Vertical receive-level bar, 0..90 dB.
//
// The bar moves like a meter needle: a fast attack and a slower release, and a
// peak-hold mark that holds for a moment and then falls back.  The ballistics
// are computed from a monotonic clock, so they are the same with or without the
// frame timer; the timer only adds the frames in between, runs while something
// still moves, and stops when the reading has settled.  With animations off
// (classic look, DUBX_NO_ANIMATIONS, remote desktop) the bar jumps to each
// reading and the peak mark is recomputed at every reading instead.
//
// The track shows the three zones of the level (too quiet, right, too hot) as tinted
// grounds with a gap between them; the scale beside it (SignalMeter) repeats them as a
// solid strip.  The frame timer runs only while the bar is on screen: it stops on a hide
// event (a minimized window sends one too) and a show event starts it again.
class MeterWidget : public QWidget
{
  Q_OBJECT
  Q_PROPERTY (int value READ value WRITE setValue)

public:
  explicit MeterWidget (QWidget *parent = 0);

  // value property
  int value () const {return m_signal;}
  Q_SLOT void setValue (int value);

  // QWidget implementation
  QSize sizeHint () const override;
  void set_sigPeak(int value);

  static constexpr int maxDb {90};
  // the level zones: below lowDb the input is too quiet, above the overload
  // limit of the sample peak the input clips
  static constexpr int lowDb {15};
  static constexpr int hotDb {75};
  static constexpr int overloadDb {85};

protected:
  void paintEvent( QPaintEvent * ) override;
  void hideEvent (QHideEvent *) override;
  void showEvent (QShowEvent *) override;

private:
  void step ();               // advance the ballistics to now
  bool settled () const;
  bool onScreen () const;

  int m_signal;
  int m_sigPeak; // peak value for color coding
  double m_shown;             // the displayed level, dB
  double m_peak;              // the peak-hold mark, dB
  qint64 m_peakSince;         // ms on m_clock when the peak was caught
  qint64 m_lastStep;
  QElapsedTimer m_clock;
  QTimer * m_frame;
  bool m_mapped;              // between a show and a hide event, spontaneous ones included
};

#endif // METERWIDGET_H
