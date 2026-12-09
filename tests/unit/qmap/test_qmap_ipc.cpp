#include <QtTest>

#include <array>
#include <cstring>

#include "qmap/qmap_ipc.h"

class TestQMapIpc final : public QObject
{
  Q_OBJECT

private slots:
  void leavesIncompleteBatchPending();
  void acknowledgesCompletedBatch_data();
  void acknowledgesCompletedBatch();
  void decoderPublicationPreservesRequests();
  void reportsMappingCapabilities();
  void controlExchangeTakesRequestAndReportsState();
  void heartbeatWatchCountsSilentPolls();
  void clearsOnlyMappedProtocolBytes();
};

void TestQMapIpc::leavesIncompleteBatchPending()
{
  QMapDecodeBlock shared {};
  shared.ndecodes = 3;

  QVERIFY (!acknowledgeQMapDecodeBatch (shared));
  QCOMPARE (shared.ndecodes, 3);
}

void TestQMapIpc::acknowledgesCompletedBatch_data()
{
  QTest::addColumn<int> ("completion");
  QTest::newRow ("live") << 1;
  QTest::newRow ("disk") << 2;
}

void TestQMapIpc::acknowledgesCompletedBatch()
{
  QFETCH (int, completion);
  QMapDecodeBlock shared {};
  shared.ndecodes = 3;
  shared.nQDecoderDone = completion;

  QVERIFY (acknowledgeQMapDecodeBatch (shared));
  QCOMPARE (shared.ndecodes, 0);
  QCOMPARE (shared.nQDecoderDone, 0);
}

void TestQMapIpc::decoderPublicationPreservesRequests()
{
  QMapSharedMemory shared {};
  shared.decodes.nWDecoderBusy = 1;
  shared.decodes.nWTransmitting = 60;
  shared.decodes.kHzRequested = 144;
  shared.click.action = QMapClickAction::Select;
  std::memset (shared.click.selectedDecode, 'x', sizeof shared.click.selectedDecode);
  QMapDecodeBlock publication {};
  publication.ndecodes = 2;

  publishQMapDecodeBlock (shared, publication);

  QCOMPARE (shared.decodes.ndecodes, 2);
  QCOMPARE (shared.decodes.nWDecoderBusy, 1);
  QCOMPARE (shared.decodes.nWTransmitting, 60);
  QCOMPARE (shared.decodes.kHzRequested, 144);
  QCOMPARE (shared.click.action, QMapClickAction::Select);
  QByteArray const selectedDecode {shared.click.selectedDecode,
                                   static_cast<int> (sizeof shared.click.selectedDecode)};
  QCOMPARE (selectedDecode, QByteArray (static_cast<int> (QMapDecodeRowSize), 'x'));
}

void TestQMapIpc::reportsMappingCapabilities()
{
  // Only a segment of exactly our size is used: 4096 + 16 was stock WSJT-X's.
  for (auto const available : {qmapDecoderRegionAvailable, qmapClickMailboxAvailable}) {
    QVERIFY (available (QMapSharedMemorySize));
    QVERIFY (!available (QMapSharedMemorySize - 4096));
    QVERIFY (!available (QMapSharedMemorySize + 4096));
    QVERIFY (!available (sizeof (QMapSharedMemory)));
    QVERIFY (!available (4112));
    QVERIFY (!available (0));
  }
}

void TestQMapIpc::controlExchangeTakesRequestAndReportsState()
{
  QMapSharedMemory shared {};
  shared.control.wideRequest = QMapWideRequest::Hide;
  shared.control.mainHeartbeat = 7;

  QCOMPARE (exchangeQMapControl (shared.control, true), QMapWideRequest::Hide);
  QCOMPARE (shared.control.wideRequest, QMapWideRequest::None);
  QCOMPARE (shared.control.qmapHeartbeat, 1u);
  QCOMPARE (shared.control.qmapVisible, 1);
  QCOMPARE (shared.control.mainHeartbeat, 7u);

  QCOMPARE (exchangeQMapControl (shared.control, false), QMapWideRequest::None);
  QCOMPARE (shared.control.qmapHeartbeat, 2u);
  QCOMPARE (shared.control.qmapVisible, 0);

  // A decode publication leaves the control block alone.
  QMapDecodeBlock publication {};
  publishQMapDecodeBlock (shared, publication);
  QCOMPARE (shared.control.qmapHeartbeat, 2u);
}

void TestQMapIpc::heartbeatWatchCountsSilentPolls()
{
  QMapHeartbeatWatch watch;
  QVERIFY (!watch.poll (0));          // nobody there yet
  QCOMPARE (watch.silent, 1);
  QVERIFY (watch.poll (1));
  QCOMPARE (watch.silent, 0);
  QVERIFY (!watch.poll (1));
  QVERIFY (!watch.poll (1));
  QCOMPARE (watch.silent, 2);
  QVERIFY (watch.poll (0));           // counter restarted: the segment was cleared
  QCOMPARE (watch.silent, 0);
}

void TestQMapIpc::clearsOnlyMappedProtocolBytes()
{
  std::array<unsigned char, QMapSharedMemorySize + 16> bytes;
  bytes.fill (0xA5);

  clearQMapSharedMemory (bytes.data (), sizeof (QMapSharedMemory));

  for (std::size_t i = 0; i < sizeof (QMapSharedMemory); ++i)
    QCOMPARE (bytes[i], static_cast<unsigned char> (0));
  for (std::size_t i = sizeof (QMapSharedMemory); i < bytes.size (); ++i)
    QCOMPARE (bytes[i], static_cast<unsigned char> (0xA5));
  QCOMPARE (qmapClearLength (0), std::size_t {0});
  QCOMPARE (qmapClearLength (QMapSharedMemorySize + 1), QMapSharedMemorySize);
}

QTEST_GUILESS_MAIN (TestQMapIpc)

#include "test_qmap_ipc.moc"
