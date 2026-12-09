#include "QsoHistory.hpp"

#include <algorithm>

#include <QRegularExpression>

#include "Decoder/decodedtext.h"
#include "Radio.hpp"

namespace
{
  // The message parser returns the first two words of any text; keep only what
  // can be a callsign (not a locator, "RR73" or a word of free text).
  QString callsign (QString const& word)
  {
    static QRegularExpression const not_a_call {R"(^(?:[A-R]{2}[0-9]{2}|R?R?73|[0-9]+)$)"};
    return word.size () >= 3 && Radio::is_callsign (word) && !not_a_call.match (word).hasMatch ()
      ? word : QString {};
  }

  // The two programs print hashed callsigns and spacing differently.
  QString comparable (QString text)
  {
    static QRegularExpression const angle_brackets {"[<>]"};
    return text.remove (angle_brackets).simplified ();
  }
}

bool QsoHistory::add (Message message, QDateTime const& nowUtc)
{
  message.text = message.text.simplified ();
  if (!message.time.isValid () || message.text.isEmpty ()) return false;

  auto const key = comparable (message.text);
  for (auto i = m_messages.size (); i > 0 && m_messages[i - 1].time >= message.time; --i) {
    if (m_messages[i - 1].time == message.time && comparable (m_messages[i - 1].text) == key) return false;
  }
  expire (nowUtc);
  auto position = m_messages.size ();           // after the last message that is not later
  while (position > 0 && m_messages[position - 1].time > message.time) --position;

  auto const fields = parseDecodedMessage (message.text);
  message.sender = callsign (fields.sender);
  message.cq = fields.cq && !message.sender.isEmpty ();
  message.addressee = message.cq ? QString {} : callsign (fields.destination);
  message.received = nowUtc;
  m_messages.insert (position, message);
  return true;
}

void QsoHistory::expire (QDateTime const& nowUtc)
{
  auto const oldest = nowUtc.addSecs (-60 * m_maxAgeMinutes);
  m_messages.erase (std::remove_if (m_messages.begin (), m_messages.end (),
                                    [&oldest] (Message const& m) {return m.received < oldest;}),
                    m_messages.end ());
}

QHash<QString, QVector<QsoHistory::Message>> QsoHistory::lastQsos () const
{
  // ponytail: a pair's QSO ends only at a CQ of one of the two; if the same
  // pair must be split into separate contacts within the age limit, end a QSO
  // at its 73 or after a gap.
  QHash<QString, int> openCq;         // station -> its CQ that nobody has been seen answering
  QHash<QString, int> pairQso;        // "A B" (sorted) -> the pair's QSO
  QHash<QString, int> sent;           // station -> QSO of the last message it sent
  QHash<QString, int> called;         // station -> QSO of the last message sent to it
  QVector<QVector<Message>> qsos;
  for (auto const& m : m_messages) {
    auto const& s = m.sender;
    auto const& a = m.addressee;
    int q = -1;
    if (m.cq) {
      openCq[s] = q = qsos.size ();
    } else if (!s.isEmpty () && !a.isEmpty ()) {
      auto const pair = s < a ? s + ' ' + a : a + ' ' + s;
      if (openCq.contains (a)) q = openCq.take (a);         // an answer to a's CQ
      else if (openCq.contains (s)) q = openCq.take (s);    // the CQer answers a call we did not copy
      else q = pairQso.value (pair, qsos.size ());
      pairQso[pair] = q;
    } else if (!s.isEmpty () || !a.isEmpty ()) {
      auto const& known = s.isEmpty () ? a : s;             // the other callsign is a hash we cannot resolve
      q = sent.value (known, called.value (known, qsos.size ()));
    } else {
      continue;                       // nobody to attribute it to
    }
    if (q == qsos.size ()) qsos.append (QVector<Message> {});
    qsos[q].append (m);
    if (!s.isEmpty ()) sent[s] = q;
    if (!a.isEmpty ()) called[a] = q;
  }

  // A station's QSO is the one it last transmitted in: somebody else calling
  // it does not end what it is doing.  Stations only ever called come last.
  QHash<QString, QVector<Message>> result;
  for (auto i = called.constBegin (); i != called.constEnd (); ++i) result[i.key ()] = qsos[i.value ()];
  for (auto i = sent.constBegin (); i != sent.constEnd (); ++i) result[i.key ()] = qsos[i.value ()];
  return result;
}

QString QsoHistory::line (Message const& m)
{
  return QString {"      %1  %2 %3  %4"}
    .arg (m.time.toString ("hh:mm:ss"),
          (m.sender.isEmpty () ? QString {"?"} : m.sender).leftJustified (8),
          m.tx ? QString {" Tx"} : QString::asprintf ("%+03d", m.snr),
          m.text);
}
