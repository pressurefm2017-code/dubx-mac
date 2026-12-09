// -*- Mode: C++ -*-
#ifndef QSO_HISTORY_HPP
#define QSO_HISTORY_HPP

#include <QDateTime>
#include <QHash>
#include <QString>
#include <QVector>

// Every message heard or sent in the Q65-like modes, kept for a limited time
// and grouped into QSOs for the "Full QSO" view of the Active Stations window.
// The sources are QMAP's decode rows and the main program's own decodes and
// transmissions.  A message reported more than once (QMAP republishes its rows,
// both programs may decode the same transmission) is held once.
class QsoHistory
{
public:
  struct Message
  {
    QDateTime time;       // UTC start of the T/R period
    double kHz {};        // frequency above the whole MHz
    int snr {};
    QString submode;      // "60C"
    bool dub {};          // DUB, otherwise Q65
    bool tx {};           // our own transmission
    QString text;
    // Filled in by add():
    QDateTime received;   // when it was added
    QString sender;       // empty if not recognised
    QString addressee;    // empty for a CQ, or if not recognised
    bool cq {};
  };

  explicit QsoHistory (int maxAgeMinutes = 60) : m_maxAgeMinutes {maxAgeMinutes} {}

  // Returns false, and keeps what it has, if the same text is already held
  // for the same period (or the message has no time or no text).
  bool add (Message message, QDateTime const& nowUtc);

  // Forgets the messages added longer ago than the age limit; add() does it
  // too.  The age counts from the arrival, not from the message's own time: a
  // recording played back in QMAP carries any time of day.
  void expire (QDateTime const& nowUtc);
  void clear () {m_messages.clear ();}
  int size () const {return m_messages.size ();}

  // For every station that sent or was sent a message: the messages of the
  // QSO it last transmitted in (for a station that was only ever called: of
  // the last call to it), oldest first.
  //
  // A QSO is the exchange between one pair of stations.  A CQ starts a new QSO
  // of its sender, which the first station seen in contact with the sender
  // joins; messages between a pair with no CQ in between continue their QSO.
  // A message with only one recognisable callsign ("<...> SM5XYZ -15") goes to
  // the QSO that station last transmitted in.
  QHash<QString, QVector<Message>> lastQsos () const;

  // One line of the "Full QSO" view: "15:02:00  SM5XYZ   -18  CQ SM5XYZ JO89".
  static QString line (Message const&);

private:
  int m_maxAgeMinutes;
  QVector<Message> m_messages;    // in time order
};

#endif
