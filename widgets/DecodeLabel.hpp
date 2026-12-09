#ifndef DECODE_LABEL_HPP__
#define DECODE_LABEL_HPP__

#include <QString>
#include <QtGlobal>

// A decoded callsign drawn on the waterfall at its audio frequency (View > Callsigns on waterfall,
// after WS 3.2.1). MainWindow keeps the list (the latest decode of each call, this and the last
// T/R period); CPlotter draws it and reports clicks.
struct DecodeLabel
{
  int freq;            // audio frequency, Hz
  QString call;
  QString line;        // the decoded line: a click works like a double click on it in Band Activity
  qint64 periodMs;     // start of its T/R period, ms since the epoch
  bool cq;
  bool active;         // the call in DX Call
};

#endif
