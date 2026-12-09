#ifndef WIDEBAND_LABEL_HPP
#define WIDEBAND_LABEL_HPP

#include <QMetaType>
#include <QString>
#include <QVector>

// A DUB station decoded in the wideband (I/Q) mode, as the waterfall labels it.
struct WidebandLabel
{
  double rfHz = 0.0;    // absolute RF frequency of the signal (tone 0), Hz
  QString call;         // callsign shown on the waterfall
  float snr = -99.f;    // dB in 2500 Hz
  // The frame that was decoded, for its outline on the waterfall: the start of its period on
  // the clock by which the samples arrive (UTC, ms since the epoch, plus the I/Q delay of the
  // settings; 0: not known - the waterfall then takes the period that ended last) and the
  // decoder's DT, s.
  qint64 periodStartMs = 0;
  float dt = 0.f;
};

Q_DECLARE_METATYPE (WidebandLabel)
Q_DECLARE_METATYPE (QVector<WidebandLabel>)

#endif
