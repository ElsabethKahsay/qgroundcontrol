#include <QTest>
#include <QSignalSpy>

#include "UnitTest.h"
#include "detection/DetectionReceiver.h"

// DetectionReceiver without a socket: datagrams and time are fed by hand.
class DetectionReceiverTest : public UnitTest {
    Q_OBJECT

    static QByteArray msg(qint64 frame, qint64 t, const QByteArray &objects)
    {
        return "{\"v\":1,\"frame\":" + QByteArray::number(frame) + ",\"t\":" + QByteArray::number(t)
               + ",\"w\":960,\"h\":540,\"fps\":20.5,\"proc_ms\":40,\"objects\":[" + objects + "]}";
    }
    static QByteArray person(int id, double x = 0.1)
    {
        return "{\"id\":" + QByteArray::number(id) + ",\"cls\":0,\"label\":\"person\",\"conf\":0.8,\"x\":"
               + QByteArray::number(x) + ",\"y\":0.2,\"bw\":0.1,\"bh\":0.3}";
    }

    struct Events {
        QStringList list;
        void attach(DetectionReceiver &r)
        {
            r.setEventSink([this](const QString &e, const QString &d) { list.append(e + ": " + d); });
        }
    };

private slots:
    void init() override { UnitTest::init(); }
    void cleanup() override { UnitTest::cleanup(); }

    void testParsesObjects()
    {
        DetectionReceiver r(nullptr, false);
        QVERIFY(r.handleDatagram(msg(0, 1000, person(3) + "," + person(4, 0.5)), 1120));
        QVERIFY(r.active());
        QCOMPARE(r.objects().size(), 2);
        const QVariantMap o = r.objects().first().toMap();
        QCOMPARE(o.value("id").toInt(), 3);
        QCOMPARE(o.value("label").toString(), QStringLiteral("person"));
        QCOMPARE(o.value("x").toDouble(), 0.1);
        QCOMPARE(r.frameWidth(), 960);
        QCOMPARE(r.delayMs(), 120);
        QCOMPARE(r.fps(), 20.5);
    }

    void testRejectsBadMessages()
    {
        DetectionReceiver r(nullptr, false);
        QVERIFY(!r.handleDatagram("not json", 0));
        QVERIFY(!r.handleDatagram("{\"v\":2,\"w\":960,\"h\":540,\"objects\":[]}", 0));
        QVERIFY(!r.handleDatagram("{\"v\":1,\"w\":0,\"h\":540,\"objects\":[]}", 0));
        QVERIFY(!r.active());
        // A box outside the frame or with no ID is dropped; the rest of the message is used
        const QByteArray bad = "{\"id\":5,\"label\":\"car\",\"x\":0.95,\"y\":0.1,\"bw\":0.2,\"bh\":0.1},"
                               "{\"id\":0,\"label\":\"car\",\"x\":0.1,\"y\":0.1,\"bw\":0.2,\"bh\":0.1}";
        QVERIFY(r.handleDatagram(msg(0, 0, bad + "," + person(7)), 10));
        QCOMPARE(r.objects().size(), 1);
        QCOMPARE(r.objects().first().toMap().value("id").toInt(), 7);
    }

    void testStaleDetectorClears()
    {
        DetectionReceiver r(nullptr, false);
        Events ev;
        ev.attach(r);
        r.handleDatagram(msg(0, 0, person(1)), 0);
        r.tick(DetectionReceiver::kStaleMs);
        QVERIFY(r.active());
        r.tick(DetectionReceiver::kStaleMs + 1);
        QVERIFY(!r.active());
        QVERIFY(r.objects().isEmpty());
        QVERIFY(ev.list.last().startsWith("detection_stopped"));
    }

    void testNewObjectsLoggedTogether()
    {
        DetectionReceiver r(nullptr, false);
        Events ev;
        ev.attach(r);
        r.handleDatagram(msg(0, 0, person(1)), 0);
        r.handleDatagram(msg(1, 0, person(1) + "," + person(2, 0.5)), 500);
        QVERIFY(ev.list.isEmpty());
        r.handleDatagram(msg(2, 0, person(1) + "," + person(2, 0.5)), DetectionReceiver::kEventBatchMs);
        QCOMPARE(ev.list, QStringList{"detection: person #1, person #2"});
        // Already seen: not logged again
        r.handleDatagram(msg(3, 0, person(1)), 5000);
        r.tick(5500);
        QCOMPARE(ev.list.size(), 1);
    }

    void testSelectAndLose()
    {
        DetectionReceiver r(nullptr, false);
        Events ev;
        ev.attach(r);
        QSignalSpy sel(&r, &DetectionReceiver::selectedChanged);
        r.handleDatagram(msg(0, 0, person(4)), 0);
        r.select(99);
        QCOMPARE(r.selectedId(), 0);
        r.select(4);
        QCOMPARE(r.selectedId(), 4);
        QCOMPARE(r.selectedLabel(), QStringLiteral("person"));
        QVERIFY(r.selectedInView());
        QVERIFY(ev.list.contains("detection_selected: person #4"));

        // Out of view, but not yet long enough to let go
        r.handleDatagram(msg(1, 0, ""), 1000);
        QVERIFY(!r.selectedInView());
        r.tick(DetectionReceiver::kSelectionLostMs);
        QCOMPARE(r.selectedId(), 4);
        // Back in view: the clock restarts
        r.handleDatagram(msg(2, 0, person(4)), 2500);
        QVERIFY(r.selectedInView());
        r.handleDatagram(msg(3, 0, ""), 3000);
        r.tick(2500 + DetectionReceiver::kSelectionLostMs + 1);
        QCOMPARE(r.selectedId(), 0);
        QVERIFY(ev.list.contains("detection_selection_lost: person #4"));
        QCOMPARE(sel.count(), 2);
    }

    void testSwitchOff()
    {
        DetectionReceiver r(nullptr, false);
        bool saved = true;
        r.setEnabledStore([] { return true; }, [&saved](bool on) { saved = on; });
        r.handleDatagram(msg(0, 0, person(1)), 0);
        r.select(1);
        r.setEnabled(false);
        QVERIFY(!saved);
        QVERIFY(r.objects().isEmpty());
        QCOMPARE(r.selectedId(), 0);
        // Still seen as running, so the switch stays on screen, but nothing is shown
        QVERIFY(!r.handleDatagram(msg(1, 0, person(1)), 100));
        QVERIFY(r.active());
        QVERIFY(r.objects().isEmpty());
        r.setEnabled(true);
        QVERIFY(r.handleDatagram(msg(2, 0, person(1)), 200));
        QCOMPARE(r.objects().size(), 1);
    }

    void testStoreLoadsOff()
    {
        DetectionReceiver r(nullptr, false);
        r.setEnabledStore([] { return false; }, nullptr);
        QVERIFY(!r.enabled());
    }

    void testRestartedDetectorLogsAgain()
    {
        DetectionReceiver r(nullptr, false);
        Events ev;
        ev.attach(r);
        r.handleDatagram(msg(100, 0, person(1)), 0);
        r.select(1);
        r.handleDatagram(msg(101, 0, person(1)), DetectionReceiver::kEventBatchMs);
        QCOMPARE(ev.list.count("detection: person #1"), 1);
        // Frame count went back: a new detector run, whose #1 is a different object
        r.handleDatagram(msg(0, 0, person(1)), 3000);
        QCOMPARE(r.selectedId(), 0);
        r.tick(3000 + DetectionReceiver::kEventBatchMs);
        QCOMPARE(ev.list.count("detection: person #1"), 2);
    }
};

UT_REGISTER_TEST(DetectionReceiverTest)

#include "DetectionReceiverTest.moc"
