#include <QtTest>

#include "QsoHistory.hpp"

namespace
{
  QDateTime at (int hour, int minute, int second = 0)
  {
    return QDateTime {QDate {2026, 11, 15}, QTime {hour, minute, second}, Qt::UTC};
  }

  QsoHistory::Message heard (QDateTime const& time, QString const& text, int snr = -20)
  {
    QsoHistory::Message m;
    m.time = time;
    m.kHz = 65.0;
    m.snr = snr;
    m.submode = "60C";
    m.text = text;
    return m;
  }

  // Live operation: a message arrives when it was sent.
  bool add (QsoHistory& history, QsoHistory::Message const& message)
  {
    return history.add (message, message.time);
  }

  QStringList texts (QVector<QsoHistory::Message> const& qso)
  {
    QStringList result;
    for (auto const& m : qso) result << m.text;
    return result;
  }
}

class TestQsoHistory : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void cqReplyAndReportFormOneQso();
  void repeatedPublicationsAreHeldOnce();
  void sameTransmissionFromBothProgramsIsHeldOnce();
  void sameTextInAnotherPeriodIsANewMessage();
  void stationInTwoQsosShowsTheLatest();
  void stationOnlyCalledIsFoundUnderItsCaller();
  void newCqStartsANewQso();
  void cqerAnsweringAnUnheardCallerKeepsItsCq();
  void laterCallersDoNotTakeOverAnAnsweredCq();
  void nonStandardAndHashedCallsigns();
  void unknownHashJoinsTheKnownStationsQso();
  void messagesWithoutCallsignsBelongToNobody();
  void lateArrivalIsSortedByTime();
  void oldMessagesExpire();
  void ageCountsFromArrivalNotFromTheMessageTime();
  void rejectsMessagesWithoutTimeOrText();
  void formatsHistoryLines();
};

void TestQsoHistory::cqReplyAndReportFormOneQso()
{
  QsoHistory history;
  QVERIFY (add (history, heard (at (15, 2), "CQ SM5XYZ JO89", -18)));
  QVERIFY (add (history, heard (at (15, 3), "SM5XYZ DL1ABC JO31", -21)));
  QVERIFY (add (history, heard (at (15, 4), "DL1ABC SM5XYZ -20", -19)));
  QVERIFY (add (history, heard (at (15, 5), "SM5XYZ DL1ABC R-17", -22)));
  QVERIFY (add (history, heard (at (15, 6), "DL1ABC SM5XYZ RR73", -19)));
  QVERIFY (add (history, heard (at (15, 7), "SM5XYZ DL1ABC 73", -22)));

  auto const qsos = history.lastQsos ();
  QStringList const expected {"CQ SM5XYZ JO89", "SM5XYZ DL1ABC JO31", "DL1ABC SM5XYZ -20",
                              "SM5XYZ DL1ABC R-17", "DL1ABC SM5XYZ RR73", "SM5XYZ DL1ABC 73"};
  QCOMPARE (texts (qsos.value ("SM5XYZ")), expected);
  QCOMPARE (texts (qsos.value ("DL1ABC")), expected);
  QCOMPARE (qsos.size (), 2);

  auto const first = qsos.value ("SM5XYZ").first ();
  QVERIFY (first.cq);
  QCOMPARE (first.sender, QString {"SM5XYZ"});
  QVERIFY (first.addressee.isEmpty ());
  auto const second = qsos.value ("SM5XYZ").at (1);
  QCOMPARE (second.sender, QString {"DL1ABC"});
  QCOMPARE (second.addressee, QString {"SM5XYZ"});
  QCOMPARE (second.snr, -21);
}

void TestQsoHistory::repeatedPublicationsAreHeldOnce()
{
  // QMAP republishes all rows of the minute several times.
  QsoHistory history;
  for (int publication = 0; publication < 4; ++publication) {
    QCOMPARE (add (history, heard (at (15, 2), "CQ SM5XYZ JO89")), publication == 0);
    QCOMPARE (add (history, heard (at (15, 2), "CQ G4ABC IO91")), publication == 0);
  }
  QCOMPARE (history.size (), 2);
}

void TestQsoHistory::sameTransmissionFromBothProgramsIsHeldOnce()
{
  // The two decoders differ in SNR, frequency and how they print a hashed call.
  QsoHistory history;
  QVERIFY (add (history, heard (at (15, 2), "<EA8/DL1ABC> SM5XYZ -15", -18)));
  auto other = heard (at (15, 2), "EA8/DL1ABC  SM5XYZ -15 ", -20);
  other.kHz = 65.012;
  QVERIFY (!add (history, other));
  QCOMPARE (history.size (), 1);
  QCOMPARE (history.lastQsos ().value ("SM5XYZ").first ().snr, -18);
}

void TestQsoHistory::sameTextInAnotherPeriodIsANewMessage()
{
  QsoHistory history;
  QVERIFY (add (history, heard (at (15, 2), "CQ SM5XYZ JO89")));
  QVERIFY (add (history, heard (at (15, 4), "CQ SM5XYZ JO89")));
  QVERIFY (add (history, heard (at (15, 4, 30), "CQ SM5XYZ JO89")));
  QCOMPARE (history.size (), 3);
}

void TestQsoHistory::stationInTwoQsosShowsTheLatest()
{
  QsoHistory history;
  add (history, heard (at (15, 2), "CQ SM5XYZ JO89"));
  add (history, heard (at (15, 3), "SM5XYZ DL1ABC JO31"));
  add (history, heard (at (15, 4), "DL1ABC SM5XYZ -20"));
  add (history, heard (at (15, 5), "SM5XYZ DL1ABC R-17"));
  add (history, heard (at (15, 6), "DL1ABC SM5XYZ RR73"));
  // A tail-ender calls, no CQ in between: being called does not end what
  // SM5XYZ is doing, its QSO is still the one it last transmitted in.
  add (history, heard (at (15, 7), "SM5XYZ G4ABC IO91"));
  QCOMPARE (texts (history.lastQsos ().value ("G4ABC")), (QStringList {"SM5XYZ G4ABC IO91"}));
  QCOMPARE (history.lastQsos ().value ("SM5XYZ").size (), 5);
  QCOMPARE (history.lastQsos ().value ("SM5XYZ").last ().text, QString {"DL1ABC SM5XYZ RR73"});

  add (history, heard (at (15, 8), "G4ABC SM5XYZ -15"));     // SM5XYZ answers the tail-ender
  add (history, heard (at (15, 9), "SM5XYZ DL1ABC 73"));     // the first partner signs off late
  auto const qsos = history.lastQsos ();
  QCOMPARE (texts (qsos.value ("SM5XYZ")),
            (QStringList {"SM5XYZ G4ABC IO91", "G4ABC SM5XYZ -15"}));
  QCOMPARE (texts (qsos.value ("G4ABC")), texts (qsos.value ("SM5XYZ")));
  QCOMPARE (texts (qsos.value ("DL1ABC")),
            (QStringList {"CQ SM5XYZ JO89", "SM5XYZ DL1ABC JO31", "DL1ABC SM5XYZ -20",
                          "SM5XYZ DL1ABC R-17", "DL1ABC SM5XYZ RR73", "SM5XYZ DL1ABC 73"}));
}

void TestQsoHistory::stationOnlyCalledIsFoundUnderItsCaller()
{
  QsoHistory history;
  add (history, heard (at (15, 2), "K1ABC W9XYZ EN52"));     // K1ABC itself is not heard
  auto const qsos = history.lastQsos ();
  QCOMPARE (texts (qsos.value ("K1ABC")), (QStringList {"K1ABC W9XYZ EN52"}));
  QCOMPARE (texts (qsos.value ("W9XYZ")), (QStringList {"K1ABC W9XYZ EN52"}));
}

void TestQsoHistory::newCqStartsANewQso()
{
  QsoHistory history;
  add (history, heard (at (15, 2), "CQ SM5XYZ JO89"));
  add (history, heard (at (15, 3), "SM5XYZ DL1ABC JO31"));
  add (history, heard (at (15, 4), "DL1ABC SM5XYZ RR73"));
  add (history, heard (at (15, 6), "CQ SM5XYZ JO89"));
  QCOMPARE (texts (history.lastQsos ().value ("SM5XYZ")), (QStringList {"CQ SM5XYZ JO89"}));
  QCOMPARE (history.lastQsos ().value ("DL1ABC").size (), 3);

  // The same pair again after the new CQ: a second QSO, not more of the first.
  add (history, heard (at (15, 7), "SM5XYZ DL1ABC JO31"));
  QCOMPARE (texts (history.lastQsos ().value ("DL1ABC")),
            (QStringList {"CQ SM5XYZ JO89", "SM5XYZ DL1ABC JO31"}));
  QCOMPARE (history.lastQsos ().value ("DL1ABC").first ().time, at (15, 6));
}

void TestQsoHistory::cqerAnsweringAnUnheardCallerKeepsItsCq()
{
  QsoHistory history;
  add (history, heard (at (15, 2), "CQ SM5XYZ JO89"));
  add (history, heard (at (15, 4), "DL1ABC SM5XYZ -20"));
  QCOMPARE (texts (history.lastQsos ().value ("DL1ABC")),
            (QStringList {"CQ SM5XYZ JO89", "DL1ABC SM5XYZ -20"}));
}

void TestQsoHistory::laterCallersDoNotTakeOverAnAnsweredCq()
{
  QsoHistory history;
  add (history, heard (at (15, 2), "CQ SM5XYZ JO89"));
  add (history, heard (at (15, 3), "SM5XYZ DL1ABC JO31"));
  add (history, heard (at (15, 3), "SM5XYZ G4ABC IO91"));
  auto const qsos = history.lastQsos ();
  QCOMPARE (texts (qsos.value ("DL1ABC")), (QStringList {"CQ SM5XYZ JO89", "SM5XYZ DL1ABC JO31"}));
  QCOMPARE (texts (qsos.value ("G4ABC")), (QStringList {"SM5XYZ G4ABC IO91"}));
}

void TestQsoHistory::nonStandardAndHashedCallsigns()
{
  QsoHistory history;
  add (history, heard (at (15, 2), "CQ EA8/DL1ABC"));
  add (history, heard (at (15, 3), "<EA8/DL1ABC> SM5XYZ"));
  add (history, heard (at (15, 4), "<SM5XYZ> EA8/DL1ABC -12"));
  add (history, heard (at (15, 5), "<EA8/DL1ABC> SM5XYZ/P R-09"));    // another station

  auto const qsos = history.lastQsos ();
  QCOMPARE (texts (qsos.value ("SM5XYZ")),
            (QStringList {"CQ EA8/DL1ABC", "<EA8/DL1ABC> SM5XYZ", "<SM5XYZ> EA8/DL1ABC -12"}));
  QCOMPARE (texts (qsos.value ("SM5XYZ/P")), (QStringList {"<EA8/DL1ABC> SM5XYZ/P R-09"}));
  QCOMPARE (texts (qsos.value ("EA8/DL1ABC")), texts (qsos.value ("SM5XYZ")));   // not yet answered SM5XYZ/P
  QCOMPARE (qsos.value ("SM5XYZ").at (1).addressee, QString {"EA8/DL1ABC"});
}

void TestQsoHistory::unknownHashJoinsTheKnownStationsQso()
{
  QsoHistory history;
  add (history, heard (at (15, 2), "CQ SM5XYZ JO89"));
  add (history, heard (at (15, 3), "SM5XYZ <...> -15"));     // caller's hash not known
  add (history, heard (at (15, 4), "<...> SM5XYZ R-11"));
  add (history, heard (at (15, 5), "<...> G4ABC 73"));       // a station never seen before

  auto const qsos = history.lastQsos ();
  auto const qso = qsos.value ("SM5XYZ");
  QCOMPARE (texts (qso), (QStringList {"CQ SM5XYZ JO89", "SM5XYZ <...> -15", "<...> SM5XYZ R-11"}));
  QVERIFY (qso.at (1).sender.isEmpty ());
  QCOMPARE (qso.at (1).addressee, QString {"SM5XYZ"});
  QCOMPARE (qso.at (2).sender, QString {"SM5XYZ"});
  QCOMPARE (texts (qsos.value ("G4ABC")), (QStringList {"<...> G4ABC 73"}));
}

void TestQsoHistory::messagesWithoutCallsignsBelongToNobody()
{
  QsoHistory history;
  QVERIFY (add (history, heard (at (15, 2), "TNX BOB 73 GL")));
  QVERIFY (add (history, heard (at (15, 2), "CQ JO89")));
  QVERIFY (add (history, heard (at (15, 2), "RR73 JO31")));
  QVERIFY (add (history, heard (at (15, 2), "TUNE")));
  QCOMPARE (history.size (), 4);
  QVERIFY (history.lastQsos ().isEmpty ());
}

void TestQsoHistory::lateArrivalIsSortedByTime()
{
  // The main program reports its decode of an earlier period after QMAP's rows.
  QsoHistory history;
  add (history, heard (at (15, 4), "DL1ABC SM5XYZ -20"));
  add (history, heard (at (15, 3), "SM5XYZ DL1ABC JO31"));
  add (history, heard (at (15, 2), "CQ SM5XYZ JO89"));
  QCOMPARE (texts (history.lastQsos ().value ("DL1ABC")),
            (QStringList {"CQ SM5XYZ JO89", "SM5XYZ DL1ABC JO31", "DL1ABC SM5XYZ -20"}));
}

void TestQsoHistory::oldMessagesExpire()
{
  QsoHistory history;                           // 60 minutes
  add (history, heard (at (14, 0), "CQ SM5XYZ JO89"));
  add (history, heard (at (14, 30), "SM5XYZ DL1ABC JO31"));
  add (history, heard (at (15, 0), "DL1ABC SM5XYZ -20"));

  history.expire (at (15, 0));
  QCOMPARE (history.size (), 3);                // exactly 60 minutes old is kept
  history.expire (at (15, 0, 1));
  QCOMPARE (history.size (), 2);
  QCOMPARE (texts (history.lastQsos ().value ("SM5XYZ")),
            (QStringList {"SM5XYZ DL1ABC JO31", "DL1ABC SM5XYZ -20"}));
  history.expire (at (16, 0, 1));
  QCOMPARE (history.size (), 0);
  QVERIFY (history.lastQsos ().isEmpty ());

  QsoHistory brief {10};
  add (brief, heard (at (15, 0), "CQ SM5XYZ JO89"));
  brief.expire (at (15, 11));
  QCOMPARE (brief.size (), 0);
}

void TestQsoHistory::ageCountsFromArrivalNotFromTheMessageTime()
{
  // A recording played back in QMAP at 15:00 carries its own time of day.
  QsoHistory history;
  QVERIFY (history.add (heard (at (3, 10), "CQ SM5XYZ JO89"), at (15, 0)));
  QVERIFY (history.add (heard (at (3, 11), "SM5XYZ DL1ABC JO31"), at (15, 0)));
  QVERIFY (history.add (heard (at (15, 20), "CQ G4ABC IO91"), at (15, 20)));    // live, meanwhile
  QCOMPARE (history.size (), 3);
  QCOMPARE (history.lastQsos ().value ("DL1ABC").size (), 2);

  QVERIFY (history.add (heard (at (16, 0, 30), "CQ G4ABC IO91"), at (16, 0, 30)));
  QCOMPARE (history.size (), 2);                // the recording's two have gone
  QVERIFY (!history.lastQsos ().contains ("SM5XYZ"));
}

void TestQsoHistory::rejectsMessagesWithoutTimeOrText()
{
  QsoHistory history;
  QVERIFY (!add (history, heard (QDateTime {}, "CQ SM5XYZ JO89")));
  QVERIFY (!add (history, heard (at (15, 2), "   ")));
  QCOMPARE (history.size (), 0);
}

void TestQsoHistory::formatsHistoryLines()
{
  QsoHistory history;
  add (history, heard (at (15, 2), "CQ SM5XYZ JO89", -18));
  auto sent = heard (at (15, 3), "SM5XYZ EA8DUB IL18");
  sent.tx = true;
  add (history, sent);
  add (history, heard (at (15, 4, 30), "<...> SM5XYZ +03", 3));
  add (history, heard (at (15, 5), "SM5XYZ <...> 73", -7));

  auto const qso = history.lastQsos ().value ("SM5XYZ");
  QCOMPARE (qso.size (), 4);
  QCOMPARE (QsoHistory::line (qso.at (0)), QString {"      15:02:00  SM5XYZ   -18  CQ SM5XYZ JO89"});
  QCOMPARE (QsoHistory::line (qso.at (1)), QString {"      15:03:00  EA8DUB    Tx  SM5XYZ EA8DUB IL18"});
  QCOMPARE (QsoHistory::line (qso.at (2)), QString {"      15:04:30  SM5XYZ   +03  <...> SM5XYZ +03"});
  QCOMPARE (QsoHistory::line (qso.at (3)), QString {"      15:05:00  ?        -07  SM5XYZ <...> 73"});
}

QTEST_GUILESS_MAIN (TestQsoHistory)

#include "test_qso_history.moc"
