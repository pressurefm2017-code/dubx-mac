#ifndef QMAP_DECODE_RECORD_H
#define QMAP_DECODE_RECORD_H

#include <optional>

#include <QByteArray>
#include <QString>

#include "qmap_ipc.h"

struct QMapDecodeRecord
{
  QByteArray raw;
  QString time;
  QString callsign;
  QString grid;
  QString submode;                // "60C"
  QString message;
  double receiveFrequencyKHz {};
  double scheduledFrequencyKHz {};
  int snr {};
  int secondsSinceMidnight {};
  bool secondHalf {};
  bool cq {};
  bool dub {};                    // DUB decode ('%' after the submode), otherwise Q65
};

std::optional<QMapDecodeRecord> parseQMapDecodeRecord (QByteArray const& row);

#endif // QMAP_DECODE_RECORD_H
