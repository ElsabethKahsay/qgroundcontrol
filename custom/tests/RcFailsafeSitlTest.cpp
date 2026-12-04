// GCS failsafe end to end: the real app (plugin, controller, Vehicle, MAVLink)
// against ArduCopter's simulator, with the 22-inch copter's parameters.
//
// Each scenario is started by its own script in custom/tools/sitl, which runs
// SITL, plays the remote and answers the "SITLTEST <step>" lines this test
// prints. SKYWIN_SITL_SCENARIO picks the scenario; the others skip, and the
// whole class skips without SKYWIN_SITL_GCS_PORT, so the normal unit run
// never needs SITL.
//
//   fly (sc_rc_gcs_fly.py): fly from the GCS, the remote asks, the stick
//   check, the watch, the hand-over
//     READY          cut the remote (SIM_RC_FAIL = 1)
//     RC_BACK_LOW    remote throttle at the bottom, RC back, then the remote's
//                    pilot flips a switch (channel 6) to ask for control
//     THROTTLE_MID   remote throttle to the middle
//     THROTTLE_LOW   remote throttle to the bottom (after a passing check)
//
//   limited (sc_rc_limited.py): the GPS goes and comes back
//     READY          cut the remote
//     GPS_OFF        SIM_GPS1_ENABLE = 0 (twice: answered late, then at once)
//     GPS_ON         SIM_GPS1_ENABLE = 1
//
//   link (sc_rc_link.py): slow, lossy and cut links
//     READY          cut the remote
//     SLOW           the relay delays 0.4 s each way and drops 10 %
//     FAST           the relay back to normal
//     BLACKOUT_BRIEF nothing either way for 0.8 s
//     BLACKOUT_SHORT nothing either way for 2 s
//     BLACKOUT_LONG  nothing either way for 7 s
//
//   paths (sc_rc_paths.py): let the failsafe continue, the mode switch, give back
//     READY          cut the remote
//     SWITCH_RTL     remote back, then its mode switch (channel 7) to RTL
//     SWITCH_LOITER  its mode switch back to Loiter
//     CUT_AGAIN      cut the remote again
//
//   adverse (sc_rc_adverse.py): everything at once
//     SLOW           as above
//     GPS_OFF        as above
//     READY          cut the remote
//
//   land (sc_rc_land.py): fly from the GCS, then land at a point 60 m east
//     READY          cut the remote
//
// This test is the pilot: it calls what the dialogs' buttons call.

#include <QTest>
#include <QElapsedTimer>
#include <QtMath>
#include <cmath>
#include <cstdio>
#include <functional>

#include "UnitTest.h"
#include "PreflightPlugin.h"
#include "controllers/RcFailsafeController.h"
#include "adapters/TelemetryBridge.h"
#include "Comms/LinkManager.h"
#include "Comms/UDPLink.h"
#include "Vehicle/MultiVehicleManager.h"
#include "Vehicle/Vehicle.h"
#include "FactSystem/ParameterManager.h"

namespace {

void say(const char *step)
{
    std::fprintf(stdout, "SITLTEST %s\n", step);
    std::fflush(stdout);
}

bool waitFor(const std::function<bool()> &pred, int ms)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        if (pred())
            return true;
        QTest::qWait(50);
    }
    return pred();
}

/// Metres north and east of (lat0, lon0).
QPointF ne(double lat0, double lon0, double lat, double lon)
{
    return QPointF((lat - lat0) * 111320.0, (lon - lon0) * 111320.0 * qCos(qDegreesToRadians(lat0)));
}

} // namespace

class RcFailsafeSitlTest : public UnitTest
{
    Q_OBJECT

private slots:
    void testFlyFromTheGcsAfterRcLoss();
    void testLimitedModeWhenTheGpsGoes();
    void testLinkDelayStaleAndLost();
    void testEveryOtherPath();
    void testEverythingAtOnce();
    void testLandAtAPointFromTheGcs();

private:
    /// Fly down with the GCS controls only until the copter lands and disarms.
    bool landWithGcsControls(RcFailsafeController *c, TelemetryBridge *b, int timeoutMs)
    {
        QElapsedTimer e;
        e.start();
        const double strength = c->strength();
        c->setStrength(1.0);
        while (b->armed() && e.elapsed() < timeoutMs) {
            c->setSticks(0, 0, 0, -1.0);
            QTest::qWait(RcFailsafeController::kStickRefreshMs);
        }
        c->releaseSticks();
        c->setStrength(strength);
        qInfo() << "landed with the GCS controls in" << e.elapsed() / 1000 << "s; armed" << b->armed();
        return !b->armed();
    }

    /// Connects to SITL and waits for the copter flying in Loiter. `run` false:
    /// not this scenario (skip).
    void connectToSitl(const char *scenario, RcFailsafeController *&c, TelemetryBridge *&b, bool &run);
    /// Hold the sticks for `ms`, refreshing like the screen does.
    void hold(RcFailsafeController *c, double p, double r, double y, double t, int ms)
    {
        QElapsedTimer e;
        e.start();
        while (e.elapsed() < ms) {
            c->setSticks(p, r, y, t);
            QTest::qWait(RcFailsafeController::kStickRefreshMs);
        }
        c->releaseSticks();
    }
};

void RcFailsafeSitlTest::connectToSitl(const char *scenario, RcFailsafeController *&c, TelemetryBridge *&b, bool &run)
{
    run = false;
    const int gcsPort = qEnvironmentVariableIntValue("SKYWIN_SITL_GCS_PORT");
    const int relayPort = qEnvironmentVariableIntValue("SKYWIN_SITL_RELAY_PORT");
    const QString want = qEnvironmentVariable("SKYWIN_SITL_SCENARIO", QStringLiteral("fly"));
    if (gcsPort <= 0 || relayPort <= 0 || want != QLatin1String(scenario))
        return;
    run = true;

    PreflightPlugin::instance()->init();
    c = PreflightPlugin::instance()->rcFailsafe();
    b = PreflightPlugin::instance()->telemetryBridgeForTest();
    QVERIFY(c && b);

    auto *cfg = new UDPConfiguration(QStringLiteral("sitl"));
    cfg->setLocalPort(static_cast<quint16>(gcsPort));
    cfg->addHost(QStringLiteral("127.0.0.1"), static_cast<quint16>(relayPort));
    SharedLinkConfigurationPtr shared = LinkManager::instance()->addConfiguration(cfg);
    QVERIFY(LinkManager::instance()->createConnectedLink(shared));

    QVERIFY2(waitFor([]() { return MultiVehicleManager::instance()->activeVehicle() != nullptr; }, 60000),
             "no vehicle from SITL");
    Vehicle *v = MultiVehicleManager::instance()->activeVehicle();
    QVERIFY2(waitFor([v]() { return v->parameterManager()->parametersReady(); }, 180000), "parameters not loaded");
    QVERIFY2(waitFor([b]() { return b->vehicle() && b->armed() && b->flightMode() == QStringLiteral("Loiter"); }, 30000),
             qPrintable(QStringLiteral("not flying in Loiter: %1").arg(b->flightMode())));
    QTest::qWait(3000);
    QCOMPARE(c->state(), QStringLiteral("normal"));
}

void RcFailsafeSitlTest::testFlyFromTheGcsAfterRcLoss()
{
    RcFailsafeController *c = nullptr;
    TelemetryBridge *b = nullptr;
    bool run = false;
    connectToSitl("fly", c, b, run);
    if (QTest::currentTestFailed())
        return;
    if (!run)
        QSKIP("SITL only: run custom/tools/sitl/sc_rc_gcs_fly.py");
    qInfo() << "reversed on this aircraft:" << c->reversed();
    QVERIFY2(c->reversed().contains(QStringLiteral("pitch")), "expected RC2_REVERSED = 1 from 22Inches.params");

    // ---- RC lost: the GCS asks, and does nothing else
    say("READY");
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("rcLost"); }, 20000), "RC loss not seen");
    QVERIFY(c->askOpen());
    QVERIFY(waitFor([b]() { return b->flightMode() == QStringLiteral("RTL"); }, 5000));
    QTest::qWait(3000);
    QCOMPARE(b->flightMode(), QStringLiteral("RTL"));          // still the copter's own failsafe
    QCOMPARE(c->sentCount(), 0);

    // ---- The pilot confirms "Fly from the GCS"
    c->takeControl(false);
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 10000),
             qPrintable(b->flightMode()));
    QTest::qWait(5000);
    QCOMPARE(b->flightMode(), QStringLiteral("Loiter"));      // the failsafe cleared and stayed cleared
    QVERIFY(c->sentCount() > 30);
    // ArduPilot now reports RC "healthy" (its failsafe cleared on the GCS
    // controls), but the remote is still gone: no hand-over offered.
    QCOMPARE(c->handover(), QString());
    QVERIFY(waitFor([b]() { return b->groundSpeed() < 0.5; }, 15000));

    // ---- Forward: the copter moves the way it faces (pitch is reversed on this aircraft)
    double lat0 = b->gpsLatitude(), lon0 = b->gpsLongitude();
    const double hdg = qDegreesToRadians(b->heading());
    hold(c, 1.0, 0, 0, 0, 4000);
    QPointF d = ne(lat0, lon0, b->gpsLatitude(), b->gpsLongitude());
    const double fwd = d.x() * qCos(hdg) + d.y() * qSin(hdg);
    const double side = -d.x() * qSin(hdg) + d.y() * qCos(hdg);
    qInfo() << "forward press: forward" << fwd << "m, sideways" << side << "m";
    QVERIFY2(fwd > 5.0, qPrintable(QStringLiteral("forward %1 m").arg(fwd)));

    // ---- Let go: stops and holds
    QVERIFY2(waitFor([b]() { return b->groundSpeed() < 0.5; }, 12000), "did not stop");
    lat0 = b->gpsLatitude(); lon0 = b->gpsLongitude();
    QTest::qWait(5000);
    d = ne(lat0, lon0, b->gpsLatitude(), b->gpsLongitude());
    qInfo() << "drift while let go:" << std::hypot(d.x(), d.y()) << "m";
    QVERIFY(std::hypot(d.x(), d.y()) < 2.0);

    // ---- Right, turn right, up
    lat0 = b->gpsLatitude(); lon0 = b->gpsLongitude();
    const double hdg2 = qDegreesToRadians(b->heading());
    hold(c, 0, 1.0, 0, 0, 3000);
    d = ne(lat0, lon0, b->gpsLatitude(), b->gpsLongitude());
    const double right = -d.x() * qSin(hdg2) + d.y() * qCos(hdg2);
    qInfo() << "right press: right" << right << "m";
    QVERIFY(right > 3.0);
    waitFor([b]() { return b->groundSpeed() < 0.5; }, 12000);
    const double h0 = b->heading();
    hold(c, 0, 0, 1.0, 0, 1500);                                   // a hold: past the 0.6 s turn step
    QTest::qWait(1500);
    const double turned = std::fmod(b->heading() - h0 + 540.0, 360.0) - 180.0;
    qInfo() << "yaw press: turned" << turned << "deg";
    QVERIFY(turned > 15.0);
    const double a0 = b->altitudeRelative();
    hold(c, 0, 0, 0, 1.0, 3000);
    qInfo() << "up press:" << a0 << "->" << b->altitudeRelative() << "m";
    QVERIFY(b->altitudeRelative() - a0 > 1.5);
    QTest::qWait(3000);

    // ---- One click = one step (about 1 m, 1 m up, 15 degrees), whatever the Speed slider
    auto still = [b]() { return waitFor([b]() { return b->groundSpeed() < 0.15 && qAbs(b->verticalSpeed()) < 0.15; }, 15000); };
    auto click = [c](double p, double r, double y, double t) {
        c->setSticks(p, r, y, t);
        QTest::qWait(80);                                        // a mouse click
        c->releaseSticks();
    };
    c->setStrength(1.0);                                         // the step must not depend on it
    still();
    QTest::qWait(1000);
    double clat = b->gpsLatitude(), clon = b->gpsLongitude();
    const double chdg = qDegreesToRadians(b->heading());
    click(0, 1.0, 0, 0);
    QTest::qWait(1500);
    still();
    QTest::qWait(1000);
    d = ne(clat, clon, b->gpsLatitude(), b->gpsLongitude());
    const double stepRight = -d.x() * qSin(chdg) + d.y() * qCos(chdg);
    qInfo() << "one click right:" << stepRight << "m";
    QVERIFY2(stepRight > 0.6 && stepRight < 1.4, qPrintable(QString::number(stepRight)));
    const double ca = b->altitudeRelative();
    click(0, 0, 0, 1.0);
    QTest::qWait(1500);
    still();
    QTest::qWait(1000);
    qInfo() << "one click up:" << b->altitudeRelative() - ca << "m";
    QVERIFY2(b->altitudeRelative() - ca > 0.6 && b->altitudeRelative() - ca < 1.4,
             qPrintable(QString::number(b->altitudeRelative() - ca)));
    const double ch0 = b->heading();
    click(0, 0, 1.0, 0);
    QTest::qWait(2500);
    const double stepTurn = std::fmod(b->heading() - ch0 + 540.0, 360.0) - 180.0;
    qInfo() << "one click turn:" << stepTurn << "deg";
    QVERIFY2(stepTurn > 8.0 && stepTurn < 24.0, qPrintable(QString::number(stepTurn)));
    c->setStrength(0.5);
    QTest::qWait(2000);

    // ---- RC back, the remote's throttle at the bottom: the GCS keeps control and asks
    QCOMPARE(c->handover(), QString());                        // still nothing to hand over to
    say("RC_BACK_LOW");
    QVERIFY2(waitFor([c]() { return c->handover() == QStringLiteral("rcBack"); }, 20000), "RC return not seen");
    const double a1 = b->altitudeRelative();
    QTest::qWait(5000);
    QCOMPARE(b->flightMode(), QStringLiteral("Loiter"));
    QVERIFY2(qAbs(b->altitudeRelative() - a1) < 1.0, "height not held after RC returned");

    // ---- The stick check reads the low throttle; the hand-over is refused
    auto check = [c, b](double &dropM) {
        const double a = b->altitudeRelative();
        QElapsedTimer e;
        e.start();
        c->checkSticks();
        double lowest = a;
        while (c->stickCheck() == QStringLiteral("checking") && e.elapsed() < 6000) {
            lowest = qMin(lowest, b->altitudeRelative());
            QTest::qWait(50);
        }
        QTest::qWait(1500);                                     // the copter's answer to the throttle coming back
        dropM = a - qMin(lowest, b->altitudeRelative());
        qInfo() << "stick check:" << c->stickCheck() << "throttle" << c->stickCheckThrottle()
                << "in" << e.elapsed() - 1500 << "ms, height lost" << dropM << "m";
    };
    double drop = 0;
    check(drop);
    QCOMPARE(c->stickCheck(), QStringLiteral("bad"));
    QVERIFY(c->stickCheckThrottle() >= 0 && c->stickCheckThrottle() < 0.1);
    QVERIFY2(drop < 1.0, qPrintable(QStringLiteral("lost %1 m during the check").arg(drop)));
    c->handOver(QStringLiteral("SITL test"));
    QCOMPARE(c->state(), QStringLiteral("gcsFlying"));           // refused
    QCOMPARE(b->flightMode(), QStringLiteral("Loiter"));

    // ---- Throttle centred: the check passes
    say("THROTTLE_MID");
    QTest::qWait(2000);
    check(drop);
    QCOMPARE(c->stickCheck(), QStringLiteral("ok"));
    QVERIFY(qAbs(c->stickCheckThrottle() - 0.5) < 0.1);
    QVERIFY(drop < 1.0);

    // ---- The remote's pilot drops the throttle after the check: the watch takes control back
    say("THROTTLE_LOW");
    QTest::qWait(1500);
    c->handOver(QStringLiteral("SITL test"));
    QCOMPARE(c->state(), QStringLiteral("watch"));
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("gcsFlying"); }, 5000), "watch did not take back");
    qInfo() << "watch:" << c->message();
    QCOMPARE(c->handover(), QStringLiteral("rcBack"));         // asks again
    QCOMPARE(c->stickCheck(), QString());                       // with a new check

    // ---- Centred, checked, handed over: the remote flies
    say("THROTTLE_MID");
    QTest::qWait(2000);
    check(drop);
    QCOMPARE(c->stickCheck(), QStringLiteral("ok"));
    c->handOver(QStringLiteral("SITL test"));
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("normal"); }, 8000),
             qPrintable(QStringLiteral("state %1, %2").arg(c->state(), c->message())));
    qInfo() << "hand-over done:" << c->message();
    say("DONE");
}

// ---- Limited mode when the GPS goes, and Loiter when it is back
void RcFailsafeSitlTest::testLimitedModeWhenTheGpsGoes()
{
    RcFailsafeController *c = nullptr;
    TelemetryBridge *b = nullptr;
    bool run = false;
    connectToSitl("limited", c, b, run);
    if (QTest::currentTestFailed())
        return;
    if (!run)
        QSKIP("SITL only: run custom/tools/sitl/sc_rc_limited.py");
    QVERIFY2(c->gpsGood(), qPrintable(c->gpsReason()));

    // ---- RC lost; the pilot flies from the GCS in Loiter
    say("READY");
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("rcLost"); }, 20000), "RC loss not seen");
    c->takeControl(false);
    QVERIFY(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 10000));
    QVERIFY(waitFor([b]() { return b->groundSpeed() < 0.5; }, 15000));

    // ---- GPS off, the pilot does not answer: offered, never switched by the GCS;
    // the copter's own EKF failsafe starts landing (FS_EKF_ACTION = 1)
    QElapsedTimer t;
    say("GPS_OFF");
    t.start();
    QVERIFY2(waitFor([c]() { return c->gpsOffer() == QStringLiteral("limited"); }, 20000), "limited mode not offered");
    const qint64 offeredMs = t.elapsed();
    qInfo() << "GPS off: limited mode offered after" << offeredMs << "ms:" << c->gpsReason();
    QVERIFY(!c->limited());
    QVERIFY2(waitFor([c]() { return c->droneModeNotice() == QStringLiteral("Land"); }, 30000),
             qPrintable(QStringLiteral("no landing notice; mode %1").arg(c->mode())));
    qInfo() << "unanswered: the copter chose" << c->droneModeNotice() << "after" << t.elapsed() << "ms";
    QCOMPARE(c->gpsOffer(), QString());                         // the notice asks instead
    QVERIFY(offeredMs < t.elapsed());                           // offered before the copter acted
    QTest::qWait(2000);
    const double aLand = b->altitudeRelative();

    // ---- Limited mode from the notice: AltHold stops the landing
    c->answerDroneMode(true, true);
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("Altitude Hold"); }, 10000), qPrintable(b->flightMode()));
    QVERIFY(c->limited());
    QTest::qWait(2000);
    const double a0 = b->altitudeRelative();
    QTest::qWait(10000);
    qInfo() << "limited, let go 10 s:" << a0 << "->" << b->altitudeRelative() << "m (landing had reached" << aLand << "m)";
    QCOMPARE(b->flightMode(), QStringLiteral("Altitude Hold"));   // no forced landing
    QVERIFY2(qAbs(b->altitudeRelative() - a0) < 1.5, "height not held in limited mode");
    QCOMPARE(c->gpsOffer(), QString());                         // GPS still off: no Loiter offer
    const double a1 = b->altitudeRelative();
    hold(c, 0, 0, 0, 1.0, 3000);
    qInfo() << "limited, up press:" << a1 << "->" << b->altitudeRelative() << "m";
    QVERIFY(b->altitudeRelative() - a1 > 1.0);

    // ---- GPS back: Loiter offered once trusted (10 s of good readings), not switched
    say("GPS_ON");
    t.restart();
    QVERIFY2(waitFor([c]() { return c->gpsOffer() == QStringLiteral("loiter"); }, 90000),
             qPrintable(QStringLiteral("Loiter not offered: %1").arg(c->gpsReason())));
    qInfo() << "GPS on: Loiter offered after" << t.elapsed() << "ms";
    QCOMPARE(b->flightMode(), QStringLiteral("Altitude Hold"));
    c->setLimited(false);
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 10000),
             qPrintable(QStringLiteral("Loiter refused: %1").arg(b->flightMode())));
    QVERIFY(!c->limited());
    QTest::qWait(3000);
    QCOMPARE(b->flightMode(), QStringLiteral("Loiter"));
    QVERIFY(c->droneModeNotice().isEmpty());

    // ---- GPS off again, answered at once: AltHold before the copter lands by itself
    QVERIFY(waitFor([b]() { return b->groundSpeed() < 0.5; }, 15000));
    say("GPS_OFF");
    t.restart();
    QVERIFY2(waitFor([c]() { return c->gpsOffer() == QStringLiteral("limited"); }, 20000), "limited mode not offered again");
    QTest::qWait(1000);                                         // the pilot reads it and confirms
    c->setLimited(true);
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("Altitude Hold"); }, 5000), qPrintable(b->flightMode()));
    qInfo() << "answered: AltHold after" << t.elapsed() << "ms";
    QTest::qWait(15000);
    QCOMPARE(b->flightMode(), QStringLiteral("Altitude Hold"));
    QVERIFY(c->droneModeNotice().isEmpty());                    // the copter never chose Land
    QCOMPARE(c->state(), QStringLiteral("gcsFlying"));
    say("DONE");
}

// ---- The link: measured, slow, stale (controls released), lost (the copter's failsafe)
void RcFailsafeSitlTest::testLinkDelayStaleAndLost()
{
    RcFailsafeController *c = nullptr;
    TelemetryBridge *b = nullptr;
    bool run = false;
    connectToSitl("link", c, b, run);
    if (QTest::currentTestFailed())
        return;
    if (!run)
        QSKIP("SITL only: run custom/tools/sitl/sc_rc_link.py");

    say("READY");
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("rcLost"); }, 20000), "RC loss not seen");
    QVERIFY2(waitFor([c]() { return c->linkRttMs() >= 0; }, 5000), "no round trip measured while RC is lost");
    qInfo() << "RC lost: round trip" << c->linkRttMs() << "ms, lost" << c->linkLossPct() << "%";
    c->takeControl(false);
    QVERIFY(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 10000));
    QVERIFY(waitFor([b]() { return b->groundSpeed() < 0.5; }, 15000));
    QCOMPARE(c->linkQuality(), QStringLiteral("good"));
    QVERIFY2(c->linkRttMs() < 300, qPrintable(QString::number(c->linkRttMs())));
    qInfo() << "home" << c->homeDistanceM() << "m" << c->homeDirection();
    QVERIFY(c->homeDistanceM() >= 0);

    // ---- A slow, lossy link: measured and flagged; the controls still work
    say("SLOW");
    QVERIFY2(waitFor([c]() { return c->linkQuality() == QStringLiteral("bad"); }, 15000),
             qPrintable(QStringLiteral("rtt %1 loss %2").arg(c->linkRttMs()).arg(c->linkLossPct())));
    QVERIFY2(waitFor([c]() { return c->linkRttMs() >= 700; }, 10000), qPrintable(QString::number(c->linkRttMs())));
    QTest::qWait(6000);
    qInfo() << "slow link: round trip" << c->linkRttMs() << "ms, lost" << c->linkLossPct() << "%";
    QVERIFY2(c->linkRttMs() >= 700 && c->linkRttMs() < 1500, qPrintable(QString::number(c->linkRttMs())));
    QVERIFY2(c->linkLossPct() > 3.0, qPrintable(QString::number(c->linkLossPct())));
    const double lat0 = b->gpsLatitude(), lon0 = b->gpsLongitude();
    hold(c, 0, 1.0, 0, 0, 3000);
    QTest::qWait(1000);
    const QPointF moved = ne(lat0, lon0, b->gpsLatitude(), b->gpsLongitude());
    qInfo() << "slow link, right press:" << std::hypot(moved.x(), moved.y()) << "m";
    QVERIFY(std::hypot(moved.x(), moved.y()) > 2.0);
    QVERIFY2(waitFor([b]() { return b->groundSpeed() < 0.5; }, 15000), "did not stop on the slow link");

    say("FAST");
    QVERIFY2(waitFor([c]() { return c->linkQuality() == QStringLiteral("good"); }, 20000),
             qPrintable(QStringLiteral("rtt %1 loss %2").arg(c->linkRttMs()).arg(c->linkLossPct())));

    // ---- 0.8 s with nothing: under RC_FS_TIMEOUT (1 s): the copter holds in Loiter
    const double lat1 = b->gpsLatitude(), lon1 = b->gpsLongitude();
    say("BLACKOUT_BRIEF");
    QTest::qWait(4000);
    QPointF drift = ne(lat1, lon1, b->gpsLatitude(), b->gpsLongitude());
    qInfo() << "0.8 s blackout: drift" << std::hypot(drift.x(), drift.y()) << "m, mode" << b->flightMode();
    QCOMPARE(b->flightMode(), QStringLiteral("Loiter"));
    QCOMPARE(c->state(), QStringLiteral("gcsFlying"));
    QVERIFY(std::hypot(drift.x(), drift.y()) < 2.0);
    QVERIFY(c->droneModeNotice().isEmpty());

    // ---- 2 s with nothing: stale -> controls released (presses sent as
    // neutral); no new GCS control for RC_FS_TIMEOUT -> the copter's own RC
    // failsafe (RTL); when the link is back the GCS shows it and offers Loiter
    say("BLACKOUT_SHORT");
    QVERIFY2(waitFor([c]() { return c->linkQuality() == QStringLiteral("stale"); }, 3000), "stale not seen");
    c->setSticks(1.0, 0, 0, 0);                                  // the pilot presses during it
    QCOMPARE(c->manualNow().x, 0);                               // ... sent as neutral
    QCOMPARE(c->state(), QStringLiteral("gcsFlying"));
    c->releaseSticks();
    QVERIFY2(waitFor([c]() { return c->linkQuality() != QStringLiteral("stale"); }, 6000), "link did not come back");
    QVERIFY2(waitFor([c]() { return !c->droneModeNotice().isEmpty(); }, 5000), qPrintable(c->mode()));
    qInfo() << "2 s blackout: the copter chose" << c->droneModeNotice() << "(RC_FS_TIMEOUT" << c->rcFsTimeoutS() << "s)";
    QCOMPARE(c->droneModeNotice(), QStringLiteral("RTL"));
    QCOMPARE(c->state(), QStringLiteral("gcsFlying"));
    c->answerDroneMode(true, false);                             // "Back to Loiter"
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 10000), qPrintable(b->flightMode()));
    QTest::qWait(3000);
    QCOMPARE(b->flightMode(), QStringLiteral("Loiter"));        // the GCS controls clear the failsafe again

    // ---- 7 s with nothing: the GCS stops; the copter's own failsafe acts
    // after RC_OVERRIDE_TIME; when the link is back the GCS asks again
    say("BLACKOUT_LONG");
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("rcLost"); }, 6000), qPrintable(c->state()));
    QCOMPARE(c->lostReason(), QStringLiteral("gcsLink"));
    QVERIFY(!c->sendingForTest());
    QVERIFY2(waitFor([b, c]() { return c->linkQuality() != QStringLiteral("stale") && b->flightMode() == QStringLiteral("RTL"); }, 15000),
             qPrintable(QStringLiteral("after the long blackout: %1, link %2").arg(b->flightMode(), c->linkQuality())));
    qInfo() << "long blackout: the copter flies" << b->flightMode() << "; the GCS asks:" << c->askOpen();
    QVERIFY(c->askOpen());
    c->takeControl(false);
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 10000), qPrintable(b->flightMode()));
    say("DONE");
}

// ---- Let the failsafe continue, then fly; the remote's mode switch
// (keep control, then hand over); give back to the failsafe; land with the
// GCS controls only
void RcFailsafeSitlTest::testEveryOtherPath()
{
    RcFailsafeController *c = nullptr;
    TelemetryBridge *b = nullptr;
    bool run = false;
    connectToSitl("paths", c, b, run);
    if (QTest::currentTestFailed())
        return;
    if (!run)
        QSKIP("SITL only: run custom/tools/sitl/sc_rc_paths.py");
    QStringList events;
    c->setEventSink([&events](const QString &e, const QString &) { events << e; });

    // ---- A: "Let the failsafe continue", later "Fly from the GCS" from the banner
    say("READY");
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("rcLost"); }, 20000), "RC loss not seen");
    c->letFailsafeContinue();
    QVERIFY(!c->askOpen());
    QVERIFY(waitFor([b]() { return b->flightMode() == QStringLiteral("RTL"); }, 5000));
    QTest::qWait(4000);
    QCOMPARE(b->flightMode(), QStringLiteral("RTL"));
    QCOMPARE(c->sentCount(), 0);
    QCOMPARE(c->state(), QStringLiteral("rcLost"));             // the banner stays
    c->reopenAsk();
    QVERIFY(c->askOpen());
    c->takeControl(false);
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 10000), qPrintable(b->flightMode()));
    QVERIFY(waitFor([b]() { return b->groundSpeed() < 0.5; }, 15000));

    // ---- C: the remote comes back and its mode switch picks RTL: a request, not a hand-over
    say("SWITCH_RTL");
    QVERIFY2(waitFor([c]() { return c->handover() == QStringLiteral("modeSwitch"); }, 20000),
             qPrintable(QStringLiteral("handover '%1', notice '%2', mode %3").arg(c->handover(), c->droneModeNotice(), c->mode())));
    qInfo() << "mode switch: the remote chose" << c->handoverMode() << "; the copter flies" << b->flightMode();
    QCOMPARE(c->handoverMode(), QStringLiteral("RTL"));
    QVERIFY(c->droneModeNotice().isEmpty());                    // not mistaken for the copter's own choice
    QCOMPARE(c->state(), QStringLiteral("gcsFlying"));
    QVERIFY(c->sendingForTest());                               // the GCS keeps the sticks
    // "Keep GCS control": back to Loiter
    c->keepControl();
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 8000), qPrintable(b->flightMode()));
    QTest::qWait(3000);
    QCOMPARE(b->flightMode(), QStringLiteral("Loiter"));
    QCOMPARE(c->handover(), QString());
    // Flipped again: asked again; checked and handed over this time
    say("SWITCH_LOITER");
    QTest::qWait(2000);
    QCOMPARE(c->handover(), QString());                         // back to the mode the GCS flies: nothing to ask
    say("SWITCH_RTL");
    QVERIFY2(waitFor([c]() { return c->handover() == QStringLiteral("modeSwitch"); }, 15000), "second flip not seen");
    c->checkSticks();
    QVERIFY(waitFor([c]() { return c->stickCheck() != QStringLiteral("checking"); }, 6000));
    QCOMPARE(c->stickCheck(), QStringLiteral("ok"));
    c->handOver(QStringLiteral("SITL test"));
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("normal"); }, 8000),
             qPrintable(QStringLiteral("state %1, %2").arg(c->state(), c->message())));
    QCOMPARE(b->flightMode(), QStringLiteral("RTL"));          // the remote's choice
    say("SWITCH_LOITER");
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 8000), "the remote did not get control");
    QTest::qWait(2000);

    // ---- D: RC lost again; fly, then "Give back to the failsafe": the copter's RTL resumes
    say("CUT_AGAIN");
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("rcLost"); }, 20000), "second RC loss not seen");
    c->takeControl(false);
    QVERIFY(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 10000));
    QTest::qWait(3000);
    c->giveBackToFailsafe();
    QCOMPARE(c->state(), QStringLiteral("rcLost"));
    QVERIFY(!c->sendingForTest());
    QElapsedTimer t;
    t.start();
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("RTL"); }, 8000), qPrintable(b->flightMode()));
    qInfo() << "given back: the copter's failsafe (RTL) after" << t.elapsed() << "ms";

    // ---- B: fly from the GCS again and land with its controls only; disarmed = over
    c->reopenAsk();
    c->takeControl(false);
    QVERIFY(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 10000));
    QVERIFY2(landWithGcsControls(c, b, 150000), qPrintable(QStringLiteral("still armed at %1 m").arg(b->altitudeRelative())));
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("normal"); }, 5000), qPrintable(c->state()));
    QVERIFY(!c->sendingForTest());
    qInfo() << "events:" << events;
    for (const char *e : {"rc_lost", "rc_failsafe_continues", "rc_gcs_control", "rc_mode_switch", "rc_gcs_keeps_control",
                          "rc_stick_check", "rc_handover", "rc_handover_done", "rc_back_to_failsafe", "rc_failsafe_end"})
        QVERIFY2(events.contains(QLatin1String(e)), e);
    say("DONE");
}

// ---- A slow, lossy link and a bad GPS, then RC cut: limited mode by
// default, flown and landed with the GCS controls only
void RcFailsafeSitlTest::testEverythingAtOnce()
{
    RcFailsafeController *c = nullptr;
    TelemetryBridge *b = nullptr;
    bool run = false;
    connectToSitl("adverse", c, b, run);
    if (QTest::currentTestFailed())
        return;
    if (!run)
        QSKIP("SITL only: run custom/tools/sitl/sc_rc_adverse.py");

    say("SLOW");
    QTest::qWait(3000);
    say("GPS_OFF");
    QVERIFY2(waitFor([c]() { return !c->gpsGood(); }, 10000), "GPS still trusted");
    say("READY");
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("rcLost"); }, 20000), "RC loss not seen");
    qInfo() << "RC lost with GPS" << c->gpsReason() << "; the copter flies" << b->flightMode()
            << "; link" << c->linkRttMs() << "ms";
    QVERIFY(!c->gpsGood());                                     // the dialog defaults to limited mode
    QVERIFY(waitFor([c]() { return c->linkQuality() == QStringLiteral("bad"); }, 10000));
    c->takeControl(true);
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("Altitude Hold"); }, 10000), qPrintable(b->flightMode()));
    QVERIFY(c->limited());
    QTest::qWait(2000);
    const double a0 = b->altitudeRelative();
    QTest::qWait(10000);
    qInfo() << "limited on a slow link, let go 10 s:" << a0 << "->" << b->altitudeRelative() << "m, mode" << b->flightMode();
    QCOMPARE(b->flightMode(), QStringLiteral("Altitude Hold"));   // no forced landing
    QVERIFY(qAbs(b->altitudeRelative() - a0) < 2.0);
    QCOMPARE(c->gpsOffer(), QString());
    const double h0 = b->heading();
    hold(c, 0, 0, 1.0, 0, 1000);
    QTest::qWait(2500);
    const double turned = std::fmod(b->heading() - h0 + 540.0, 360.0) - 180.0;
    qInfo() << "turn on a slow link:" << turned << "deg";
    QVERIFY(turned > 10.0);

    QVERIFY2(landWithGcsControls(c, b, 150000), qPrintable(QStringLiteral("still armed at %1 m").arg(b->altitudeRelative())));
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("normal"); }, 8000), qPrintable(c->state()));
    QVERIFY(!c->sendingForTest());
    say("DONE");
}

UT_REGISTER_TEST(RcFailsafeSitlTest)

// The GCS flies after the RC is lost, then lands at a point 60 m east picked
// "on the map": Guided there at the same height, LAND on arrival, disarmed
// within 3 m of it; the controls keep going so the RC failsafe never comes
// back (no RTL on the way).
void RcFailsafeSitlTest::testLandAtAPointFromTheGcs()
{
    RcFailsafeController *c = nullptr;
    TelemetryBridge *b = nullptr;
    bool run = false;
    connectToSitl("land", c, b, run);
    if (QTest::currentTestFailed())
        return;
    if (!run)
        QSKIP("SITL only: run custom/tools/sitl/sc_rc_land.py");

    say("READY");
    QVERIFY2(waitFor([c]() { return c->state() == QStringLiteral("rcLost"); }, 20000), "RC loss not seen");
    c->takeControl(false);
    QVERIFY2(waitFor([b]() { return b->flightMode() == QStringLiteral("Loiter"); }, 10000), qPrintable(b->flightMode()));
    QVERIFY(waitFor([b]() { return b->groundSpeed() < 0.5; }, 20000));
    QVERIFY2(c->canLandAt(), "no point can be picked (GPS or position)");

    const double lat0 = b->gpsLatitude(), lon0 = b->gpsLongitude();
    const double tLat = lat0, tLon = lon0 + 60.0 / (111320.0 * qCos(qDegreesToRadians(lat0)));
    QVERIFY(qAbs(c->distanceToM(tLat, tLon) - 60.0) < 2.0);
    c->landAt(tLat, tLon);
    QCOMPARE(c->landing(), QStringLiteral("goingTo"));

    QStringList modes;
    auto watch = [&modes, b]() {
        if (modes.isEmpty() || modes.last() != b->flightMode())
            modes << b->flightMode();
    };
    QVERIFY2(waitFor([&]() { watch(); return b->flightMode() == QStringLiteral("Guided"); }, 10000),
             qPrintable(modes.join(QStringLiteral(" > "))));
    QVERIFY2(waitFor([&]() { watch(); return b->flightMode() == QStringLiteral("Land"); }, 90000),
             qPrintable(QStringLiteral("no Land: %1, %2 m to go").arg(modes.join(QStringLiteral(" > "))).arg(c->landDistanceM())));
    const QPointF atLand = ne(tLat, tLon, b->gpsLatitude(), b->gpsLongitude());
    qInfo() << "Land started" << std::hypot(atLand.x(), atLand.y()) << "m from the point";
    QCOMPARE(c->landing(), QStringLiteral("landing"));
    QVERIFY2(waitFor([&]() { watch(); return !b->armed(); }, 180000), qPrintable(modes.join(QStringLiteral(" > "))));
    const QPointF off = ne(tLat, tLon, b->gpsLatitude(), b->gpsLongitude());
    const double offM = std::hypot(off.x(), off.y());
    qInfo() << "landed" << offM << "m from the point; modes" << modes;
    QVERIFY2(offM < 3.0, qPrintable(QStringLiteral("landed %1 m from the point").arg(offM)));
    QVERIFY2(!modes.contains(QStringLiteral("RTL")), qPrintable(modes.join(QStringLiteral(" > "))));
    QVERIFY(waitFor([c]() { return c->state() == QStringLiteral("normal"); }, 5000));
    QCOMPARE(c->landMessage(), QStringLiteral("Landed."));
    QCOMPARE(c->landing(), QString());
    say("DONE");
}

#include "RcFailsafeSitlTest.moc"
