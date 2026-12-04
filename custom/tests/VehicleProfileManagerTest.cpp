/**
 * @file VehicleProfileManagerTest.cpp
 * @brief Tests for VehicleProfileManager battery config, SOC/time estimation,
 *        and capacity calculation.
 *
 * Covers:
 *   - Battery config: series, parallel, cell mAh, reserve, type
 *   - Capacity calculation: parallel × cellMah / 1000
 *   - Vehicle kind resolution
 *   - Motor count resolution
 *   - Battery serial tracking
 *   - Live SOC/time estimation logic
 */

#include <QTest>
#include <QSignalSpy>
#include <QTemporaryFile>
#include <QDir>
#include <QSqlDatabase>
#include <QGeoCoordinate>
#include <QDateTime>

#include "UnitTest.h"
#include "MissionAssess.h"
#include "VehicleProfileManager.h"
#include "DatabaseManager.h"
#include "MotorTable.h"
#include "PowerTypeModel.h"
#include "utils/MonotonicClock.h"
#include "mocks/MockTelemetryBridge.h"
#include "MissionManager/MissionManager.h"
#include "MissionManager/MissionItem.h"
#include "Vehicle.h"

class VehicleProfileManagerTest : public UnitTest {
    Q_OBJECT

private slots:
    void init() override { UnitTest::init(); }
    void cleanup() override { UnitTest::cleanup(); }

    void testDefaultBatteryConfig();
    void testLiIonPackCountsAsFull();
    void testFullThresholdChargeHasNoJump();
    void testCapacityCalculation();
    void testBatteryConfigSignals();
    void testSetBatterySerial();
    void testKindFromMavType();
    void testKindFromTypeString();
    void testKindString();
    void testLiveSOCDefault();
    void testDisplaySocPropertyExists();
    void testDisplaySocUsesGcsCount();
    void testNoPackNoEstimate();
    void testCountedChargeStopsAtEmpty();
    void testChargeUnknownAfterJoin();
    void testLowVoltageOverrulesTheCount();
    void testTerrainWarningText();
    void testFlightAlertNotMoving();
    void testFlightAlertCrashText();
    void testFlightAlertUpDownFromTheBridge();
    void testGroundAtPosition();
    void testMotorTableChargerPlausibleAgainstPackCapacity();
    void testBatteryReserveBounds();
    void testUsableAhStopsAtTheReserve();
    void testPackSocFromSelectedPackNotFcCapacity();
    void testTakeoffPredictionForAnItem();
    void testReturnNowHysteresis();
    void testReturnNowOffWhy();
    void testCruiseMeasuredAgainstAMeasuredHover();
    void testFcCurrentJudgedInFlight();
    void testGpsTrustJudgesEachReading();
    void testEstimateMarkedWhileGpsPoor();
    void testNoMissionGpsPoorFromEstimate();
    void testHomeWithOneZeroCoordinateIsUnknown();
    void testMissionChargeUsesThisTick();
    void testHoverHoldForMissionReturnNow();
    void testMissionReturnNowHeldUntilHover();
    void testMissionLiveStaleOnLinkLoss();
};

// Default battery config: 6S 1P 5000mAh LiPo 20% reserve
void VehicleProfileManagerTest::testDefaultBatteryConfig()
{
    VehicleProfileManager vpm;
    QCOMPARE(vpm.batterySeriesCells(), 6);
    QCOMPARE(vpm.batteryParallelCells(), 1);
    QCOMPARE(vpm.batteryCellMah(), 5000);
    QCOMPARE(vpm.batteryReserve(), 0.20);
    QCOMPARE(vpm.batteryType(), QStringLiteral("LiPo"));
}

// Li-ion is charged to 4.20 V per cell: a 6S pack at 25.2 V is full, and so
// is one resting just below it (4.15 V/cell); 24.6 V (4.10 V/cell) is not.
void VehicleProfileManagerTest::testLiIonPackCountsAsFull()
{
    VehicleProfileManager vpm;
    vpm.setBatterySeriesCells(6);
    vpm.setBatteryType(QStringLiteral("LiIon"));

    QCOMPARE(vpm.packRestingSocPct(25.2), 100.0);
    QCOMPARE(vpm.packRestingSocPct(24.9), 100.0);
    QVERIFY(vpm.packRestingSocPct(24.6) < 100.0);
}

// A pack left full for days rests just below the full threshold. It must
// still count as practically full, so crossing the threshold does not jump
// the start % by several points.
void VehicleProfileManagerTest::testFullThresholdChargeHasNoJump()
{
    VehicleProfileManager vpm;
    vpm.setBatterySeriesCells(6);
    const double full = 6.0 * PowerTypeModel::fullCellVolts(vpm.batteryType());
    QVERIFY(vpm.packRestingSocPct(full - 0.006) >= 99.0);
    QCOMPARE(vpm.packRestingSocPct(full), 100.0);
}

// Capacity = parallel × cellMah / 1000
void VehicleProfileManagerTest::testCapacityCalculation()
{
    VehicleProfileManager vpm;

    // 1P × 5000mAh = 5.0 Ah
    vpm.setBatterySeriesCells(6);
    vpm.setBatteryParallelCells(1);
    vpm.setBatteryCellMah(5000);
    QCOMPARE(vpm.capacityAh(), 5.0);

    // 2P × 5000mAh = 10.0 Ah
    vpm.setBatteryParallelCells(2);
    QCOMPARE(vpm.capacityAh(), 10.0);

    // 1P × 2200mAh = 2.2 Ah
    vpm.setBatteryParallelCells(1);
    vpm.setBatteryCellMah(2200);
    QCOMPARE(vpm.capacityAh(), 2.2);
}

// Battery config changes emit batteryConfigChanged signal
void VehicleProfileManagerTest::testBatteryConfigSignals()
{
    VehicleProfileManager vpm;
    QSignalSpy spy(&vpm, &VehicleProfileManager::batteryConfigChanged);

    vpm.setBatterySeriesCells(4);
    QVERIFY(spy.count() >= 1);

    vpm.setBatteryParallelCells(2);
    QVERIFY(spy.count() >= 2);

    vpm.setBatteryCellMah(3000);
    QVERIFY(spy.count() >= 3);

    vpm.setBatteryReserve(0.30);
    QVERIFY(spy.count() >= 4);

    vpm.setBatteryType(QStringLiteral("LiIon"));
    QVERIFY(spy.count() >= 5);
}

// Battery serial tracking
void VehicleProfileManagerTest::testSetBatterySerial()
{
    VehicleProfileManager vpm;
    QSignalSpy spy(&vpm, &VehicleProfileManager::currentBatteryChanged);

    vpm.setBatterySerial(QStringLiteral("BAT-001"));
    QCOMPARE(vpm.currentBatterySerial(), QStringLiteral("BAT-001"));
    QVERIFY(spy.count() >= 1);
}

// VehicleKind resolution from MAV_TYPE integer
void VehicleProfileManagerTest::testKindFromMavType()
{
    // Quad
    QCOMPARE(VehicleProfileManager::kindFromMavType(MAV_TYPE_QUADROTOR), VehicleKind::Multirotor);
    // Hexacopter
    QCOMPARE(VehicleProfileManager::kindFromMavType(MAV_TYPE_HEXAROTOR), VehicleKind::Multirotor);
    // Fixed wing
    QCOMPARE(VehicleProfileManager::kindFromMavType(MAV_TYPE_FIXED_WING), VehicleKind::FixedWing);
    // Unknown
    QCOMPARE(VehicleProfileManager::kindFromMavType(int(MAV_TYPE_GENERIC)), VehicleKind::Unknown);
}

// VehicleKind resolution from type string
void VehicleProfileManagerTest::testKindFromTypeString()
{
    QCOMPARE(VehicleProfileManager::kindFromTypeString(QStringLiteral("MULTIROTOR")), VehicleKind::Multirotor);
    QCOMPARE(VehicleProfileManager::kindFromTypeString(QStringLiteral("FIXED_WING")), VehicleKind::FixedWing);
    QCOMPARE(VehicleProfileManager::kindFromTypeString(QStringLiteral("VTOL_CONVENTIONAL")), VehicleKind::VtolConventional);
    QCOMPARE(VehicleProfileManager::kindFromTypeString(QStringLiteral("UNKNOWN")), VehicleKind::Unknown);
    // Case insensitive
    QCOMPARE(VehicleProfileManager::kindFromTypeString(QStringLiteral("multirotor")), VehicleKind::Multirotor);
}

// Kind string output
void VehicleProfileManagerTest::testKindString()
{
    QCOMPARE(VehicleProfileManager::kindString(VehicleKind::Multirotor), QStringLiteral("MULTIROTOR"));
    QCOMPARE(VehicleProfileManager::kindString(VehicleKind::FixedWing), QStringLiteral("FIXED_WING"));
    QCOMPARE(VehicleProfileManager::kindString(VehicleKind::VtolConventional), QStringLiteral("VTOL_CONVENTIONAL"));
    QCOMPARE(VehicleProfileManager::kindString(VehicleKind::Unknown), QStringLiteral("UNKNOWN"));
}

// Live SOC default is -1 (unknown)
void VehicleProfileManagerTest::testLiveSOCDefault()
{
    VehicleProfileManager vpm;
    QCOMPARE(vpm.liveSOC(), -1);
    QCOMPARE(vpm.liveTimeMins(), -1.0);
}

// The Fly view's battery % has a property of its own so every screen can use
// it. With nothing better known it is the flight controller's liveSOC.
void VehicleProfileManagerTest::testDisplaySocPropertyExists()
{
    VehicleProfileManager vpm;
    const QVariant shown = vpm.property("displaySocPct");
    QVERIFY2(shown.isValid(), "VehicleProfileManager has no displaySocPct property");
    QCOMPARE(shown.toInt(), vpm.liveSOC());
}

// With the estimate running, the % shown is the GCS's own: in flight the charge
// counted from the arm (whenever the count covers the flight), on the ground the
// pack's resting-voltage charge. It does not wait for the current sensor to be
// found dead (that takes ~10 s airborne; until then the controller showed 100 %
// with a dead sensor). The flight controller's % otherwise. liveSOC itself is
// left alone: the records and the database still use the FC's figure.
void VehicleProfileManagerTest::testDisplaySocUsesGcsCount()
{
    QCOMPARE(VehicleProfileManager::displaySocPctFor(true, true, true, true, 82.0, 100), 82);
    QVERIFY(VehicleProfileManager::socFromGcsCount(true, true, true, true, 82.0));

    // A working (or not yet judged) sensor: still the count from the arm.
    QCOMPARE(VehicleProfileManager::displaySocPctFor(true, true, false, true, 82.0, 100), 82);
    QVERIFY(VehicleProfileManager::socFromGcsCount(true, true, false, true, 82.0));

    // The flight controller's % whenever one of the conditions is missing.
    QCOMPARE(VehicleProfileManager::displaySocPctFor(false, true, true, true, 82.0, 100), 100);  // no estimate
    QCOMPARE(VehicleProfileManager::displaySocPctFor(true, false, true, true, 82.0, 100), 100);  // on the ground
    QCOMPARE(VehicleProfileManager::displaySocPctFor(true, true, true, true, -1.0, 100), 100);   // count not yet
    QCOMPARE(VehicleProfileManager::displaySocPctFor(true, true, true, true, 82.4, -1), 82);     // rounded

    // Joined armed with a dead sensor: no % at all (-1), so the panels that
    // show a plain % say "?" instead of the controller's 100.
    QCOMPARE(VehicleProfileManager::displaySocPctFor(true, true, true, false, 82.0, 100), -1);

    // On the ground the pack's resting-voltage charge, sensor dead or not
    // (the real copter: controller 100 %, pack at 24.4 V).
    QCOMPARE(VehicleProfileManager::displaySocPctFor(true, false, true, true, -1.0, 100, 55.0), 55);
    QVERIFY(VehicleProfileManager::restingSocShown(true, false, true, 55.0));
    QCOMPARE(VehicleProfileManager::displaySocPctFor(true, false, false, true, -1.0, 100, 55.0), 55);
    QVERIFY(VehicleProfileManager::restingSocShown(true, false, false, 55.0));
    QCOMPARE(VehicleProfileManager::displaySocPctFor(false, false, true, true, -1.0, 100, 55.0), 100);  // no estimate
    QCOMPARE(VehicleProfileManager::displaySocPctFor(true, false, true, true, -1.0, 100, -1.0), 100);  // no voltage
    QCOMPARE(VehicleProfileManager::displaySocPctFor(true, true, true, true, 82.0, 100, 55.0), 82);    // armed: count
}

// No pack entered (4 Dec 2026): no estimate at all. The charge shown is the
// autopilot's own % (as stock QGC), never one worked out from the default
// pack (6S 1P 5000 mAh); no time left, no mission estimate, no pre-flight
// figure; the reason is there for the screens.
void VehicleProfileManagerTest::testNoPackNoEstimate()
{
    VehicleProfileManager vpm;
    MockTelemetryBridge bridge;
    bridge.setConnected(true);
    bridge.setBatteryVoltage(24.4);              // a resting voltage the default pack would turn into a %
    bridge.setBatterySocPct(97);                 // the autopilot's own
    vpm.setTelemetryBridge(&bridge);

    QVERIFY(!vpm.packEntered());
    QCOMPARE(vpm.estimateCapacityAh(), 0.0);
    QVERIFY(vpm.capacityAh() > 0.0);             // the default still exists, but is not used
    QCOMPARE(vpm.displaySocPct(), 97);           // exactly the autopilot's figure
    QVERIFY(!vpm.displaySocFromCount());
    QVERIFY(vpm.estimateOffWhy().contains(QStringLiteral("not entered")));
    QVERIFY(vpm.estimateOffWhy().contains(QStringLiteral("autopilot's own")));
    const QVariantMap est = vpm.missionEstimate();
    QCOMPARE(est.value(QStringLiteral("ready")).toBool(), false);
    // (PowerModel's pre-flight figure and the time left use estimateCapacityAh(): 0 here.)
    QCOMPARE(vpm.liveTimeMins(), -1.0);

    // Waived: the same, said differently.
    QVERIFY(vpm.waiveBatteryPack(QStringLiteral("Abebe")));
    QVERIFY(!vpm.packEntered());
    QCOMPARE(vpm.displaySocPct(), 97);
    QVERIFY(vpm.estimateOffWhy().contains(QStringLiteral("waived")));

    // A pack selected: the estimate may use its capacity again.
    vpm.setBatteryParallelCells(8);
    vpm.setBatterySerial(QStringLiteral("PACK-A"), QStringLiteral("Pack A"));
    QVERIFY(vpm.packEntered());
    QCOMPARE(vpm.estimateCapacityAh(), vpm.capacityAh());
    QVERIFY(vpm.estimateOffWhy().isEmpty());
}

// Flown past what the GCS believes is in the pack, the counted charge is 0 %,
// not a negative number: negative is the "count unknown" mark, and taking it
// for one made the Fly view fall back to the controller's % (0 % became 22 %
// on the way home) and the mission estimate with it.
void VehicleProfileManagerTest::testCountedChargeStopsAtEmpty()
{
    // 14 % of 20 Ah at the arm (2.8 Ah), 5.51 Ah used: past empty.
    QCOMPARE(VehicleProfileManager::socNowPctFromCount(14.0, 5510.0, 1.0, 20.0), 0.0);
    QCOMPARE(VehicleProfileManager::displaySocPctFor(true, true, true, true,
                 VehicleProfileManager::socNowPctFromCount(14.0, 5510.0, 1.0, 20.0), 22), 0);
    // Not past empty: unchanged. Unknown count: still the "unknown" mark.
    QCOMPARE(VehicleProfileManager::socNowPctFromCount(50.0, 2000.0, 1.0, 20.0), 40.0);
    QVERIFY(VehicleProfileManager::socNowPctFromCount(50.0, -1.0, 1.0, 20.0) < 0.0);
}

// A GCS that joins an armed copter whose current sensor does not measure has
// no charge reading: the FC's % (100 all flight) must not stand in for it, in
// the chip or in the mission estimate. A real sensor or a whole count is fine.
void VehicleProfileManagerTest::testChargeUnknownAfterJoin()
{
    using VPM = VehicleProfileManager;
    QVERIFY(VPM::chargeUnknown(true, true, false));
    QVERIFY(!VPM::chargeUnknown(true, false, false));   // a real sensor: the FC's % is real
    QVERIFY(!VPM::chargeUnknown(true, true, true));     // count whole from the arm
    QVERIFY(!VPM::chargeUnknown(false, true, false));   // on the ground

    QVERIFY(VPM::chargeUnknownWhy().contains(QStringLiteral("current sensor reads 0 A")));
    const QVariantMap m = VPM::missionLiveChargeUnknown();
    QVERIFY(m.value(QStringLiteral("chargeUnknown")).toBool());
    QVERIFY(m.value(QStringLiteral("live")).toBool());
    QVERIFY(!m.value(QStringLiteral("ready")).toBool());
    QCOMPARE(m.value(QStringLiteral("result")).toInt(), int(MissionAssess::CantAssess));
    QVERIFY(m.value(QStringLiteral("problem")).toString().contains(QStringLiteral("charge unknown (joined in flight)")));
    QVERIFY(!m.value(QStringLiteral("returnNow")).toBool());
}

// The pack held below its critical voltage is empty whatever was counted
// (seen in SITL: a 20 Ah simulated pack set up as 40 Ah fell at "34 %, 308 min").
// A short sag under full throttle does not count; once empty it stays so
// until the next arm (a fresh hold).
void VehicleProfileManagerTest::testLowVoltageOverrulesTheCount()
{
    using VPM = VehicleProfileManager;
    VPM::LowVoltHold h;
    QVERIFY(!VPM::lowVoltStep(h, 17.5, 18.0, 0, 10000));          // just went below
    QVERIFY(!VPM::lowVoltStep(h, 17.0, 18.0, 9000, 10000));       // 9 s: still a sag
    QVERIFY(!VPM::lowVoltStep(h, 18.4, 18.0, 9500, 10000));       // recovered: the hold restarts
    QVERIFY(!VPM::lowVoltStep(h, 17.8, 18.0, 10000, 10000));
    QVERIFY(!VPM::lowVoltStep(h, 17.8, 18.0, 19000, 10000));      // 9 s since the restart
    QVERIFY(VPM::lowVoltStep(h, 17.8, 18.0, 20000, 10000));       // 10 s below: empty
    QVERIFY(VPM::lowVoltStep(h, 19.5, 18.0, 21000, 10000));       // stays empty (rest after landing)

    VPM::LowVoltHold none;
    QVERIFY(!VPM::lowVoltStep(none, 0.0, 18.0, 0, 10000));        // no reading
    QVERIFY(!VPM::lowVoltStep(none, 0.0, 18.0, 60000, 10000));
    QVERIFY(!VPM::lowVoltStep(none, 2.5, 0.0, 0, 10000));         // no critical voltage known
    QVERIFY(!VPM::lowVoltStep(none, 2.5, 0.0, 60000, 10000));
    VPM::LowVoltHold collapsed;                            // the SITL pack: 2.5 V
    QVERIFY(!VPM::lowVoltStep(collapsed, 2.52, 18.0, 0, 10000));
    QVERIFY(VPM::lowVoltStep(collapsed, 2.52, 18.0, 10000, 10000));

    VPM::LowVoltHold quick;                                // BATT_LOW_TIMER 3 s
    QVERIFY(!VPM::lowVoltStep(quick, 17.5, 18.0, 0, 3000));
    QVERIFY(VPM::lowVoltStep(quick, 17.5, 18.0, 3000, 3000));

    QCOMPARE(VPM::critVoltsFor(18.0, 6, QStringLiteral("LiIon")), 18.0);   // BATT_CRT_VOLT set
    // Not set: the pack's own empty voltage (its chemistry at 0 %) a cell.
    QVERIFY(qAbs(VPM::critVoltsFor(0.0, 6, QStringLiteral("LiIon")) - 6 * 2.90) < 1e-9);
    QVERIFY(qAbs(VPM::critVoltsFor(-1.0, 12, QStringLiteral("LiPo")) - 12 * 3.27) < 1e-9);
    QCOMPARE(VPM::critVoltsFor(0.0, 0, QStringLiteral("LiIon")), 0.0);      // nothing known: off
}

// The Fly view's terrain banner: the lowest leg (below the ground or just
// above it), how many others; nothing when no leg is too low.
void VehicleProfileManagerTest::testTerrainWarningText()
{
    using VPM = VehicleProfileManager;
    QVERIFY(VPM::terrainWarningText({}).isEmpty());
    TerrainClearance::Low a; a.seq = 2; a.clearanceM = 8.0;
    TerrainClearance::Low b; b.seq = 3; b.clearanceM = -12.0;
    TerrainClearance::Low home; home.seq = -1; home.clearanceM = 15.0;
    const QString todo = QStringLiteral("WHAT TO DO: raise the waypoint heights so the route clears the hills. If it is "
                                        "already flying, climb higher now. Tap Mission to see which waypoints.");
    QCOMPARE(VPM::terrainWarningText({a}),
             QStringLiteral("ROUTE TOO LOW: on the way to waypoint 2 the drone passes only 8 m above the ground.\n"
                            "The drone should stay at least 20 m above the ground.\n") + todo);
    QCOMPARE(VPM::terrainWarningText({a, b, home}),
             QStringLiteral("ROUTE TOO LOW: the drone would hit the ground on the way to waypoint 3 (12 m into the hill).\n"
                            "2 other parts of the route also pass closer than 20 m to the ground.\n") + todo);
    QCOMPARE(VPM::terrainWarningText({a, b}).split(QLatin1Char('\n')).at(1),
             QStringLiteral("1 other part of the route also passes closer than 20 m to the ground."));
    QVERIFY(VPM::terrainWarningText({home}).startsWith(
        QStringLiteral("ROUTE TOO LOW: on the way home the drone passes only 15 m above the ground.")));
}

// Standing still in a mission (seen in SITL: a hill under the leg to item 4
// at the mission's height; the copter sat on it, armed in AUTO, for minutes,
// and RTL did not lift it off).
void VehicleProfileManagerTest::testFlightAlertNotMoving()
{
    using namespace FlightAlert;
    State s;
    Input in;
    in.armed = true;
    in.mode = QStringLiteral("Auto");
    in.altRelM = 50.0;
    in.targetSeq = 4;
    in.distM = 230.0;
    in.clearanceM = -1.0;
    in.throttlePct = 0.0;
    in.homeDistM = 1240.0;
    in.volts = 22.4;
    in.socPct = 61;
    in.lat = 9.0123456;
    in.lon = 38.8123456;
    in.landed = true;                              // its land detector: on the ground
    in.wpRadiusM = 2.0;                            // WPNAV_RADIUS 200 cm
    in.nowMs = 1000;
    QVERIFY(!step(s, in));                         // stopped: nothing yet
    in.nowMs = 10000;
    in.lat += 0.000005;                            // GPS wobble, about 0.6 m: less than the radius
    QVERIFY(!step(s, in));
    in.nowMs = 20999;
    QVERIFY(!step(s, in));                         // 19.999 s
    QVERIFY(s.text().isEmpty());
    in.nowMs = 21000;
    QVERIFY(step(s, in));                          // 20 s still
    const QString t = s.text();
    const QStringList lines = t.split(QLatin1Char('\n'));
    QCOMPARE(lines.size(), 11);
    QCOMPARE(lines[0], QStringLiteral("DRONE STOPPED at %1: it is on the ground and not flying on to waypoint 4")
                           .arg(QDateTime::fromMSecsSinceEpoch(1000).toString(QStringLiteral("HH:mm:ss"))));
    QCOMPARE(lines[1], QStringLiteral("Mode: AUTO (flying the mission)."));
    QCOMPARE(lines[2], QStringLiteral("Where: on the way to waypoint 4 (still 230 m away), 50 m above the take-off "
                                      "point, 1.2 km from home."));
    QCOMPARE(lines[3], QStringLiteral("Battery: 22.4 V (61 %). Motors: 0 % power."));
    QCOMPARE(lines[4], QStringLiteral("Ground: it is sitting on the ground, 50 m above where it took off."));
    QCOMPARE(lines[5], QStringLiteral("Location (to find it): 9.012351, 38.812346"));
    QCOMPARE(lines[6], QStringLiteral("WHAT TO DO:"));
    // RTL is what a pilot tries first; on the ground it does nothing.
    QCOMPARE(lines[7], QStringLiteral("• RTL and AUTO will NOT lift it off the ground. The drone thinks it has landed."));
    QVERIFY2(lines[9].contains(QStringLiteral("switch to LOITER, push the throttle stick up")), qPrintable(lines[9]));
    in.nowMs = 40000;
    in.distM = 229.0;
    QVERIFY(!step(s, in));                         // said once: the same text
    QCOMPARE(s.text(), t);
    in.nowMs = 42000;
    in.lat += 0.00003;                             // about 3 m: more than its radius, moving again
    QVERIFY(step(s, in));
    QVERIFY(s.text().isEmpty());

    // Its waypoint radius not loaded yet: not judged.
    State n;
    Input unknown = in;
    unknown.wpRadiusM = qQNaN();
    unknown.nowMs = 0; step(n, unknown); unknown.nowMs = 60000; step(n, unknown);
    QVERIFY(n.text().isEmpty());

    // Not a problem: hovering at the waypoint, loitering, landed, disarmed,
    // or climbing/sinking in place.
    State h;
    Input at = in;
    at.groundSpeedMs = 0.0;
    at.distM = 1.5;                                // within its radius: at the waypoint (a delay there)
    at.nowMs = 0; step(h, at); at.nowMs = 60000; step(h, at);
    QVERIFY(h.text().isEmpty());
    State l;
    Input loiter = at;
    loiter.distM = 300.0;
    loiter.mode = QStringLiteral("Loiter");
    loiter.nowMs = 0; step(l, loiter); loiter.nowMs = 60000; step(l, loiter);
    QVERIFY(l.text().isEmpty());
    State c;
    Input climb = loiter;
    climb.mode = QStringLiteral("Auto");
    climb.landed = false;
    climb.climbMs = 1.5;                           // a take-off straight up: the height changes
    climb.nowMs = 0; step(c, climb); climb.altRelM += 90.0; climb.nowMs = 60000; step(c, climb);
    QVERIFY(c.text().isEmpty());
    State d;
    Input off = loiter;
    off.mode = QStringLiteral("RTL");
    off.armed = false;
    off.nowMs = 0; step(d, off); off.nowMs = 60000; step(d, off);
    QVERIFY(d.text().isEmpty());
    // RTL counts, to home; in the air the advice is to take over.
    State r;
    Input rtl = off;
    rtl.armed = true;
    rtl.landed = false;
    rtl.targetSeq = -1;
    rtl.clearanceM = qQNaN();
    rtl.throttlePct = 40.0;
    rtl.homeDistM = 300.0;
    rtl.volts = 0.0;                               // not known: left out
    rtl.lat = qQNaN();
    rtl.nowMs = 0; step(r, rtl); rtl.nowMs = 25000; step(r, rtl);
    const QStringList rl = r.text().split(QLatin1Char('\n'));
    QCOMPARE(rl.size(), 8);
    QVERIFY2(rl[0].endsWith(QStringLiteral(": it is not getting any closer to home")), qPrintable(rl[0]));
    QCOMPARE(rl[1], QStringLiteral("Mode: RTL (coming home)."));
    QCOMPARE(rl[2], QStringLiteral("Where: on the way home (still 300 m away), 50 m above the take-off point."));   // home said once
    QCOMPARE(rl[3], QStringLiteral("Motors: 40 % power."));
    QCOMPARE(rl[4], QStringLiteral("WHAT TO DO:"));
    QCOMPARE(rl[5], QStringLiteral("• Take control with the remote: switch to LOITER."));
    QVERIFY(!r.text().contains(QStringLiteral("Ground:")));
    QVERIFY(!r.text().contains(QStringLiteral("Location")));
}

// A crash the copter reports is said with what it means, where it was, and
// what to do; kept after it disarms, until the next arm.
// The bridge's vertical speed is + down (GLOBAL_POSITION_INT vz): a drone
// falling at 2.5 m/s reads +2.5 there and must be said to be coming down.
void VehicleProfileManagerTest::testFlightAlertUpDownFromTheBridge()
{
    FlightAlert::Input in;
    in.groundSpeedMs = 4.0;
    in.climbMs = FlightAlert::climbFromVerticalSpeed(2.5);
    QCOMPARE(FlightAlert::movingText(in), QStringLiteral("Moving: 4 m/s, coming down at 2.5 m/s."));
    in.climbMs = FlightAlert::climbFromVerticalSpeed(-1.0);
    QCOMPARE(FlightAlert::movingText(in), QStringLiteral("Moving: 4 m/s, going up at 1.0 m/s."));
    in.climbMs = FlightAlert::climbFromVerticalSpeed(0.0);
    QCOMPARE(FlightAlert::movingText(in), QStringLiteral("Moving: 4 m/s."));
}

void VehicleProfileManagerTest::testFlightAlertCrashText()
{
    using namespace FlightAlert;
    QVERIFY(isCrashText(QStringLiteral("Crash: Disarming")));
    QVERIFY(isCrashText(QStringLiteral("Potential Thrust Loss (3)")));
    // The simulator says this at every touchdown (seen after a normal RTL
    // landing); a real crash there also trips the autopilot's crash check.
    QVERIFY(!isCrashText(QStringLiteral("SIM Hit ground at 0.501359 m/s")));
    QVERIFY(!isCrashText(QStringLiteral("SIM Hit ground at 12 m/s")));
    QVERIFY(isCrashText(QStringLiteral("Parachute: Released")));
    QVERIFY(!isCrashText(QStringLiteral("Mission: 4 WP")));
    QVERIFY(!isCrashText(QStringLiteral("Battery 1 is low 18.83V")));
    QCOMPARE(crashMeaning(QStringLiteral("Crash: Disarming")), QStringLiteral("it hit something or tipped over"));

    State s;
    Input in;
    in.armed = true;
    in.mode = QStringLiteral("Auto");
    in.altRelM = 29.6;
    in.targetSeq = 3;
    in.distM = 120.0;
    in.groundSpeedMs = 4.0;
    in.climbMs = -2.5;
    in.throttlePct = 100.0;
    in.volts = 19.1;
    in.socPct = 12;
    in.homeDistM = 860.0;
    in.lat = 9.0;
    in.lon = 38.8;
    in.nowMs = 0;
    step(s, in);
    noteText(s, in, QStringLiteral("Mission: 3 WP"));
    QVERIFY(s.text().isEmpty());
    in.nowMs = 3000;
    noteText(s, in, QStringLiteral("Potential Thrust Loss (4)"));
    const QString when = QDateTime::fromMSecsSinceEpoch(3000).toString(QStringLiteral("HH:mm:ss"));
    QCOMPARE(s.text(), QStringLiteral("CRASH at %1: the motors could not hold it up (weak battery, a motor or "
                                      "propeller problem, or too heavy)\n"
                                      "The drone said: \"Potential Thrust Loss (4)\".\n"
                                      "Mode: AUTO (flying the mission).\n"
                                      "Where: on the way to waypoint 3 (still 120 m away), 30 m above the take-off "
                                      "point, 860 m from home.\n"
                                      "Battery: 19.1 V (12 %). Motors: 100 % power.\n"
                                      "Moving: 4 m/s, coming down at 2.5 m/s.\n"
                                      "Location (to find it): 9.000000, 38.800000\n"
                                      "WHAT TO DO:\n"
                                      "• Take control with the remote NOW: switch to LOITER or LAND.\n"
                                      "• If it has come down, disarm it.")
                           .arg(when));
    // Later crash messages are added; where and when stay those of the first.
    Input later = in;
    later.nowMs = 9000;
    later.altRelM = 0.0;
    noteText(s, later, QStringLiteral("Crash: Disarming"));
    noteText(s, later, QStringLiteral("Crash: Disarming"));       // the same one once
    QVERIFY2(s.text().contains(QStringLiteral("\nThe drone said: \"Potential Thrust Loss (4)\", then "
                                              "\"Crash: Disarming\".\n")), qPrintable(s.text()));
    QVERIFY(s.text().startsWith(QStringLiteral("CRASH at %1: the motors could not hold it up").arg(when)));
    QVERIFY(s.text().contains(QStringLiteral("30 m above the take-off point")));
    // On the ground, the advice is to disarm and pick it up.
    State g;
    Input down = in;
    down.landed = true;
    step(g, down);
    noteText(g, down, QStringLiteral("Crash: Disarming"));
    QVERIFY2(g.text().contains(QStringLiteral("\nGround: it is sitting on the ground, 30 m above where it took off.")),
             qPrintable(g.text()));
    QVERIFY2(g.text().endsWith(QStringLiteral("• Save the flight log before the next flight.")), qPrintable(g.text()));
    in.armed = false;
    in.nowMs = 15000;
    step(s, in);
    QVERIFY(s.text().startsWith(QStringLiteral("CRASH")));        // still there after the disarm
    in.armed = true;
    in.nowMs = 600000;
    step(s, in);
    QVERIFY(s.text().isEmpty());                                  // the next flight starts clean
}

// The terrain under a point on a mission leg, from that leg's profile.
void VehicleProfileManagerTest::testGroundAtPosition()
{
    using namespace TerrainClearance;
    Leg l;
    l.fromLat = 9.0; l.fromLon = 38.8;
    l.toLat = 9.0; l.toLon = 38.8 + 0.01;          // about 1.1 km east
    Profile p;
    p.ok = true;
    p.heights = {2600.0, 2620.0, 2640.0, 2660.0, 2680.0, 2700.0};
    p.spacingM = p.finalSpacingM = l.lengthM() / 5.0;
    QHash<QString, Profile> profiles{{l.key(), p}};
    const QVector<Leg> legs{l};
    QCOMPARE(groundAt(legs, profiles, 9.0, 38.8), 2600.0);
    QVERIFY(std::fabs(groundAt(legs, profiles, 9.0, 38.805) - 2650.0) < 1.0);       // halfway
    QVERIFY(std::fabs(groundAt(legs, profiles, 9.0002, 38.805) - 2650.0) < 1.0);    // 22 m off the line
    QVERIFY(std::isnan(groundAt(legs, profiles, 9.001, 38.805)));                   // 110 m off: not on it
    QVERIFY(std::isnan(groundAt(legs, profiles, 9.0, 38.79)));                      // before its start
    QVERIFY(std::isnan(groundAt(legs, {}, 9.0, 38.805)));                           // no terrain
}

// Battery reserve should be clamped to valid range
void VehicleProfileManagerTest::testBatteryReserveBounds()
{
    VehicleProfileManager vpm;

    vpm.setBatteryReserve(0.50);
    QCOMPARE(vpm.batteryReserve(), 0.50);

    // Negative should be clamped
    vpm.setBatteryReserve(-0.10);
    QVERIFY(vpm.batteryReserve() >= 0.0);

    // Very high should be clamped
    vpm.setBatteryReserve(1.0);
    QVERIFY(vpm.batteryReserve() <= 0.9);
}

// Flight time near the end must not be overstated: the reserve is a share of
// the WHOLE pack, so usable Ah = capacity × (SOC − reserve) and reaches 0 at the
// reserve ("land now"). The old rule, remaining × (1 − reserve), still showed
// 0.8 Ah (2.4 min at 20 A) at 20 % SOC with a 20 % reserve.
void VehicleProfileManagerTest::testUsableAhStopsAtTheReserve()
{
    auto usable = &VehicleProfileManager::usableAhAboveReserve;
    QVERIFY(qAbs(usable(5.0, 60, 0.20) - 2.0) < 1e-9);
    QVERIFY(qAbs(usable(5.0, 30, 0.20) - 0.5) < 1e-9);
    QCOMPARE(usable(5.0, 20, 0.20), 0.0);       // at the reserve: land
    QCOMPARE(usable(5.0, 10, 0.20), 0.0);       // below it: still 0, never negative
    QCOMPARE(usable(0.0, 50, 0.20), -1.0);      // pack not configured
    QCOMPARE(usable(5.0, -1, 0.20), -1.0);      // SOC not reported

    // Minutes at 20 A for the documented example: 1.5 min at 30 %, 0 at 20 %.
    QVERIFY(qAbs(usable(5.0, 30, 0.20) / 20.0 * 60.0 - 1.5) < 1e-9);

    VehicleProfileManager vpm;
    vpm.setBatteryParallelCells(1);
    vpm.setBatteryCellMah(5000);
    vpm.setBatteryReserve(0.25);
    QVERIFY(qAbs(vpm.usableAhAboveReserveFor(45) - 1.0) < 1e-9);   // 5 Ah × (0.45 − 0.25)
    QCOMPARE(vpm.usableAhAboveReserveFor(25), 0.0);
}

// The charge comes from the SELECTED pack (rated mAh − FC mAh used), not the
// FC's own % (relative to BATT_CAPACITY). Example: the FC said 81 %
// after 621 mAh, i.e. BATT_CAPACITY ≈ 3300 mAh; with a 5000 mAh pack the real
// charge was ~88 %.
void VehicleProfileManagerTest::testPackSocFromSelectedPackNotFcCapacity()
{
    auto soc = &VehicleProfileManager::packSocPct;
    QCOMPARE(soc(81, 621.0, 5.0), 88);        // pack-based, not the FC's 81
    QCOMPARE(soc(50, 0.0, 5.0), 100);         // fresh counter
    QCOMPARE(soc(10, 6000.0, 5.0), 0);        // used more than rated: 0, not negative
    QCOMPARE(soc(73, -1.0, 5.0), 73);         // no mAh counter: FC % as fallback
    QCOMPARE(soc(73, 500.0, 0.0), 73);        // no pack configured: FC % as fallback
    QCOMPARE(soc(-1, -1.0, 5.0), -1);         // nothing known
}

// The in-flight list of reached items shows the take-off prediction beside
// the real figures: the item's time from the arm and its pessimistic charge,
// found by the item's number in the estimate kept at the arm (not by its
// place in the list); an item the estimate does not have gives -1, -1.
void VehicleProfileManagerTest::testTakeoffPredictionForAnItem()
{
    auto wp = [](int seq, double timeS, double likely, double pess) {
        return QVariantMap{{QStringLiteral("seq"), seq}, {QStringLiteral("timeS"), timeS},
                           {QStringLiteral("socLikelyPct"), likely}, {QStringLiteral("socPessimisticPct"), pess}};
    };
    const QVariantMap estimate{{QStringLiteral("waypoints"),
                                QVariantList{wp(1, 12.0, 96.0, 95.0), wp(3, 75.5, 81.0, 78.0), wp(2, 40.0, 90.0, 88.0)}}};
    const auto p3 = VehicleProfileManager::takeoffPredictionFor(estimate, 3);
    QCOMPARE(p3.first, 75.5);
    QCOMPARE(p3.second, 78.0);                          // the pessimistic charge, not the likely one
    const auto p2 = VehicleProfileManager::takeoffPredictionFor(estimate, 2);
    QCOMPARE(p2.first, 40.0);
    QCOMPARE(p2.second, 88.0);
    const auto none = VehicleProfileManager::takeoffPredictionFor(estimate, 7);
    QCOMPARE(none.first, -1.0);
    QCOMPARE(none.second, -1.0);
    const auto empty = VehicleProfileManager::takeoffPredictionFor(QVariantMap(), 1);
    QCOMPARE(empty.first, -1.0);
    QCOMPARE(empty.second, -1.0);
}

// RETURN NOW does not flicker: on as soon as the return no longer fits
// (margin below 0); once on, it stays on until the margin is back to
// kReturnNowClearPts (3 points of the pack) or more; never while already
// returning or landing; an update that cannot work out the margin keeps the
// last state. A margin wobbling around 0, as in a simulated flight where it
// came on five times, now turns it on once.
void VehicleProfileManagerTest::testReturnNowHysteresis()
{
    auto held = &VehicleProfileManager::returnNowHeld;
    const double clear = VehicleProfileManager::kReturnNowClearPts;
    QCOMPARE(clear, 3.0);

    QVERIFY(!held(false, 0.5, false));                  // fits: off
    QVERIFY(!held(false, 0.0, false));                  // exactly at the reserve: still fits
    QVERIFY(held(false, -0.1, false));                  // no longer fits: on
    QVERIFY(held(true, 0.5, false));                    // back above, but not clearly: stays on
    QVERIFY(held(true, clear - 0.01, false));
    QVERIFY(!held(true, clear, false));                 // clearly back: off
    QVERIFY(!held(true, -5.0, true));                   // already returning: off
    QVERIFY(!held(false, -5.0, true));
    QVERIFY(held(true, qQNaN(), false));                // margin not known: keeps the last state
    QVERIFY(!held(false, qQNaN(), false));

    // A wobbling margin, one value per 2 s update.
    const double wobble[] = {0.8, -0.2, 0.4, -0.1, 1.2, 0.3, -0.3, 2.0, 2.9, 3.4, 1.0};
    bool on = false;
    int turnedOn = 0;
    for (double m : wobble) {
        const bool next = held(on, m, false);
        turnedOn += (next && !on) ? 1 : 0;
        on = next;
    }
    QCOMPARE(turnedOn, 1);
    QVERIFY(!on);                                       // off after 3.4, not back on at 1.0
}

// The "RETURN NOW off" log must say why it went off: trip numbers there read
// as a contradiction when the real reason was the flight ending or RTL.
void VehicleProfileManagerTest::testReturnNowOffWhy()
{
    using VPM = VehicleProfileManager;
    QVariantMap m;
    m[QStringLiteral("active")] = true;
    m[QStringLiteral("armed")] = true;
    m[QStringLiteral("airborne")] = true;
    m[QStringLiteral("returnNowFrom")] = QStringLiteral("trip");
    m[QStringLiteral("tripNeedAh")] = 4.0;
    m[QStringLiteral("usableAh")] = 1.0;
    QCOMPARE(VPM::returnNowOffWhy(m, false), QStringLiteral("trip fits again"));

    m[QStringLiteral("armed")] = false;
    QCOMPARE(VPM::returnNowOffWhy(m, false), QStringLiteral("disarmed / flight ended"));
    m[QStringLiteral("armed")] = true;
    m[QStringLiteral("airborne")] = false;
    QCOMPARE(VPM::returnNowOffWhy(m, false), QStringLiteral("on the ground / flight ended"));
    m[QStringLiteral("airborne")] = true;
    QCOMPARE(VPM::returnNowOffWhy(m, true), QStringLiteral("already returning"));
    m[QStringLiteral("chargeUnknown")] = true;
    QCOMPARE(VPM::returnNowOffWhy(m, false), QStringLiteral("charge unknown (joined in flight)"));
    m[QStringLiteral("chargeUnknown")] = false;
    m[QStringLiteral("returnNowFrom")] = QStringLiteral("mission");
    QCOMPARE(VPM::returnNowOffWhy(m, false), QStringLiteral("from the mission estimate"));
}

// A cruise ratio (cruise power ÷ hover power) is measured only against a
// hover that was measured: this flight's own steady hover once it has its
// 15 samples (30 s), else the hover remembered from an earlier flight; never
// one worked out from MOT_THST_HOVER (in a simulated flight that gave a
// ratio of 1.94, which would have been saved for the next estimate).
void VehicleProfileManagerTest::testCruiseMeasuredAgainstAMeasuredHover()
{
    auto ref = &VehicleProfileManager::cruiseReferenceThrustG;
    const int enough = MotorTable::kMinHoverSamples;
    const QString last = QStringLiteral("last flight");
    const QString param = QStringLiteral("MOT_THST_HOVER");

    // This flight's own hover, once it has enough samples: it wins.
    QCOMPARE(ref(3000.0 * enough, enough, 2800.0, last), 3000.0);
    QCOMPARE(ref(3000.0 * enough, enough, 2500.0, param), 3000.0);
    // Not enough of its own yet: the remembered hover.
    QCOMPARE(ref(3000.0 * (enough - 1), enough - 1, 2800.0, last), 2800.0);
    // Only MOT_THST_HOVER, or nothing: no ratio.
    QCOMPARE(ref(3000.0 * (enough - 1), enough - 1, 2500.0, param), -1.0);
    QCOMPARE(ref(0.0, 0, 2500.0, param), -1.0);
    QCOMPARE(ref(0.0, 0, -1.0, QString()), -1.0);
    QCOMPARE(ref(0.0, 0, 0.0, last), -1.0);              // a remembered hover of nothing is no hover
}

// Whether the flight controller's current is measured, judged in flight (a
// DroneCAN monitor on the 22-inch copter reported 0.01 A while it hovered on
// about 50 A): airborne with the table at 10 A or more, a reading under 2 A
// and 10 % of the table for 10 s in a row means it is not measuring; half
// the table or more for 10 s means it is again. On the ground, at low
// current, or with no reading nothing is decided, and the run starts again.
void VehicleProfileManagerTest::testFcCurrentJudgedInFlight()
{
    using VPM = VehicleProfileManager;
    auto run = [](VPM::FcCurrentCheck s, int steps, bool airborne, double tableA, double fcA) {
        for (int i = 0; i < steps; ++i)
            s = VPM::fcCurrentCheck(s, airborne, tableA, fcA, 2.0);
        return s;
    };
    const VPM::FcCurrentCheck fresh;

    // 0.01 A against 50 A, airborne: not measuring after 10 s, not before.
    QVERIFY(!run(fresh, 4, true, 50.0, 0.01).dead);              // 8 s
    QVERIFY(run(fresh, 5, true, 50.0, 0.01).dead);               // 10 s
    // On the ground, below 10 A on the table, or no reading: no decision.
    QVERIFY(!run(fresh, 20, false, 50.0, 0.01).dead);
    QVERIFY(!run(fresh, 20, true, 9.0, 0.01).dead);
    QVERIFY(!run(fresh, 20, true, 50.0, qQNaN()).dead);
    QVERIFY(!run(fresh, 20, true, 50.0, -1.0).dead);
    // A working sensor (close to the table) stays trusted.
    QVERIFY(!run(fresh, 20, true, 50.0, 47.0).dead);
    // 10 % of the table is the line at high current: 5.5 A of 60 A is under it.
    QVERIFY(run(fresh, 5, true, 60.0, 5.5).dead);
    QVERIFY(!run(fresh, 20, true, 60.0, 6.5).dead);              // between 10 % and 50 %: no decision
    // The 10 s must be in a row: a moment on the ground starts it again.
    VPM::FcCurrentCheck s = run(fresh, 4, true, 50.0, 0.01);
    s = VPM::fcCurrentCheck(s, false, 50.0, 0.01, 2.0);
    QVERIFY(!run(s, 4, true, 50.0, 0.01).dead);
    QVERIFY(run(s, 5, true, 50.0, 0.01).dead);
    // Found not measuring, then measuring again (a sensor fixed): trusted
    // again after 10 s at half the table or more, not before.
    VPM::FcCurrentCheck dead = run(fresh, 5, true, 50.0, 0.01);
    QVERIFY(run(dead, 4, true, 50.0, 30.0).dead);
    QVERIFY(!run(dead, 5, true, 50.0, 30.0).dead);
    // Remembered (dead from the start) and flown on the ground only: stays.
    VPM::FcCurrentCheck remembered;
    remembered.dead = true;
    QVERIFY(run(remembered, 20, false, 50.0, 30.0).dead);
    // No time passed: nothing counted.
    QVERIFY(!VPM::fcCurrentCheck(fresh, true, 50.0, 0.01, 0.0).dead);
}

// The GPS judged per reading (GpsTrust.h): each limit on its own, untrusted
// at once, trusted again only after 10 s of good readings in a row.
void VehicleProfileManagerTest::testGpsTrustJudgesEachReading()
{
    GpsTrust::Reading good;
    good.fixType = 3;
    good.satellites = 20;
    good.hdop = 0.6;
    good.hAccM = 1.5;
    QVERIFY(GpsTrust::readingGood(good));
    auto with = [&good](auto change) { GpsTrust::Reading r = good; change(r); return GpsTrust::readingGood(r); };
    QVERIFY(!with([](GpsTrust::Reading &r) { r.fixType = 2; }));
    QVERIFY(with([](GpsTrust::Reading &r) { r.fixType = 6; }));         // RTK: better than 3D
    // The autopilot's limits, as they came with the reading.
    good.minSatellites = 8;                                          // AHRS_GPS_MINSATS 8
    good.maxHdop = 2.0;                                              // GPS_HDOP_GOOD 200
    good.maxHAccM = 7.5;                                             // EK3_CHECK_SCALE 150
    QVERIFY(!with([](GpsTrust::Reading &r) { r.satellites = 7; }));
    QVERIFY(with([](GpsTrust::Reading &r) { r.satellites = 8; }));
    QVERIFY(!with([](GpsTrust::Reading &r) { r.hdop = 2.01; }));
    QVERIFY(with([](GpsTrust::Reading &r) { r.hdop = 2.0; }));
    QVERIFY(!with([](GpsTrust::Reading &r) { r.hdop = qQNaN(); }));     // not reported
    QVERIFY(!with([](GpsTrust::Reading &r) { r.hAccM = 7.6; }));        // satellites kept, position wanders
    QVERIFY(with([](GpsTrust::Reading &r) { r.hAccM = 7.5; }));
    QVERIFY(with([](GpsTrust::Reading &r) { r.hAccM = qQNaN(); }));     // older receivers: not judged
    QVERIFY(!with([](GpsTrust::Reading &r) { r.ekfGlitching = true; }));
    QVERIFY(!with([](GpsTrust::Reading &r) { r.missing = true; }));
    GpsTrust::Reading gone;
    gone.missing = true;
    QCOMPARE(QString::fromLatin1(GpsTrust::whyNotGood(gone)), QStringLiteral("no GPS reading for 3 s"));
    // Readings stopped: more than 3 s without one while the vehicle is heard
    // (a heartbeat within 2 s). Nothing heard is the link; never a reading
    // is not a stop.
    QVERIFY(!GpsTrust::readingsStopped(3000, 100));
    QVERIFY(GpsTrust::readingsStopped(3001, 100));
    QVERIFY(GpsTrust::readingsStopped(3001, 2000));
    QVERIFY(!GpsTrust::readingsStopped(3001, 2001));
    QVERIFY(!GpsTrust::readingsStopped(-1, 100));
    QVERIFY(!GpsTrust::readingsStopped(9000, -1));
    QCOMPARE(QString::fromLatin1(GpsTrust::whyNotGood(good)), QString());

    GpsTrust::Reading bad = good;
    bad.satellites = 0;
    bad.fixType = 1;
    QCOMPARE(QString::fromLatin1(GpsTrust::whyNotGood(bad)), QStringLiteral("no 3D fix"));

    // The first reading decides at once, good or bad.
    GpsTrust::State s;
    QVERIFY(!s.known);
    QVERIFY(GpsTrust::step(s, good, 0.0));
    QVERIFY(s.known && s.trusted);
    GpsTrust::State s2;
    QVERIFY(!GpsTrust::step(s2, bad, 0.0));
    QVERIFY(s2.known);
    // One bad reading: untrusted at once.
    QVERIFY(!GpsTrust::step(s, bad, 0.2));
    // Good again: 9.8 s is not enough, 10 s is.
    for (int i = 0; i < 49; ++i)
        QVERIFY(!GpsTrust::step(s, good, 0.2));
    QVERIFY(GpsTrust::step(s, good, 0.2));
    // The 10 s must be in a row: one bad reading starts them again.
    QVERIFY(!GpsTrust::step(s, bad, 0.2));
    for (int i = 0; i < 40; ++i)
        GpsTrust::step(s, good, 0.2);
    QVERIFY(!GpsTrust::step(s, bad, 0.2));
    for (int i = 0; i < 49; ++i)
        QVERIFY(!GpsTrust::step(s, good, 0.2));
    QVERIFY(GpsTrust::step(s, good, 0.2));
    // A time going backwards counts as none.
    QVERIFY(!GpsTrust::step(s, bad, 0.2));
    QVERIFY(!GpsTrust::step(s, good, -100.0));
    QCOMPARE(s.goodS, 0.0);
}

// The in-flight mission estimate while the GPS is unreliable: marked, the
// reason first, RETURN NOW's reason says the distance home may be wrong, and
// the numbers left as they are. A good GPS changes nothing.
void VehicleProfileManagerTest::testEstimateMarkedWhileGpsPoor()
{
    using VPM = VehicleProfileManager;
    QVariantMap live;
    live[QStringLiteral("ready")] = true;
    live[QStringLiteral("landPessimisticPct")] = 27.0;
    live[QStringLiteral("reasons")] = QStringList{QStringLiteral("Wind from the lean")};
    live[QStringLiteral("returnNow")] = false;
    QCOMPARE(VPM::withGpsPoor(live, false), live);

    QVariantMap m = VPM::withGpsPoor(live, true);
    QVERIFY(m.value(QStringLiteral("gpsPoor")).toBool());
    QCOMPARE(m.value(QStringLiteral("reasons")).toStringList(),
             (QStringList{VPM::kGpsPoorReason, QStringLiteral("Wind from the lean")}));
    QCOMPARE(m.value(QStringLiteral("landPessimisticPct")).toDouble(), 27.0);
    QVERIFY(!m.contains(QStringLiteral("returnNowWhy")));

    live[QStringLiteral("returnNow")] = true;
    live[QStringLiteral("returnNowWhy")] = QStringLiteral("Too little left for the return: return now");
    m = VPM::withGpsPoor(live, true);
    QVERIFY(m.value(QStringLiteral("returnNow")).toBool());              // still said
    QCOMPARE(m.value(QStringLiteral("returnNowWhy")).toString(),
             QStringLiteral("Too little left for the return: return now (GPS unreliable: the distance home may be wrong)"));
}

// A mistyped charger value must not move the calibration: reject anything over
// 1.2x the pack's mAh when the capacity is known. With no capacity, the
// database's own 1-200000 mAh limit still governs.
void VehicleProfileManagerTest::testMotorTableChargerPlausibleAgainstPackCapacity()
{
    DatabaseManager &db = DatabaseManager::instance();
    db.reset();
    const QString tmpPath = QDir::tempPath() + QStringLiteral("/vpm_charger_XXXXXX.db");
    QTemporaryFile tmp;
    tmp.setFileTemplate(tmpPath);
    QVERIFY(tmp.open());
    const QString path = tmp.fileName();
    tmp.close();
    QVERIFY(db.initialize(path));

    QVariantMap f;
    f[QStringLiteral("deviceUid")] = QStringLiteral("charger-test-uid");
    f[QStringLiteral("tableId")] = QStringLiteral("t");
    f[QStringLiteral("gcsAh")] = 14.0;
    f[QStringLiteral("startedFull")] = true;
    const int flightId = db.insertMotorTableFlight(f);
    QVERIFY(flightId > 0);

    VehicleProfileManager vpm;
    // 8P x 5000 mAh = 40 Ah -> limit 48000 mAh.
    vpm.setBatteryParallelCells(8);
    vpm.setBatteryCellMah(5000);
    QCOMPARE(vpm.capacityAh(), 40.0);

    QVERIFY(vpm.setMotorTableFlightCharger(flightId, 48000.0));
    QVERIFY(vpm.motorTableChargerError().isEmpty());
    QVERIFY(!vpm.setMotorTableFlightCharger(flightId, 48001.0));
    QVERIFY2(vpm.motorTableChargerError().contains(QStringLiteral("pack")),
             qPrintable(vpm.motorTableChargerError()));
    // The text shown on the Vehicles page reads "120%", not "120%%".
    QVERIFY2(vpm.motorTableChargerError().contains(QStringLiteral("120% of the 40000 mAh pack")),
             qPrintable(vpm.motorTableChargerError()));

    // Unknown capacity: no 1.2x limit; the database's 1-200000 still applies.
    QVERIFY(VehicleProfileManager::chargerMahPlausible(48001.0, 0.0));
    QVERIFY(VehicleProfileManager::chargerMahPlausible(200001.0, 0.0));  // DB, not VPM, rejects
    QVERIFY(VehicleProfileManager::chargerMahPlausible(48000.0, 40000.0));
    QVERIFY(!VehicleProfileManager::chargerMahPlausible(48001.0, 40000.0));

    db.reset();
}

// The no-mission pre-arm row still warns about an unreliable GPS. The map
// must carry gpsPoor from missionEstimate() itself, not only from a map built
// by hand in the check's own test: before arming the no-mission branch used
// to return before gpsPoor was set further down.
void VehicleProfileManagerTest::testNoMissionGpsPoorFromEstimate()
{
    DatabaseManager &db = DatabaseManager::instance();
    db.reset();
    QTemporaryFile tmpDb;
    tmpDb.setFileTemplate(QDir::tempPath() + QStringLiteral("/vpm_nomission_XXXXXX.db"));
    QVERIFY(tmpDb.open());
    const QString dbPath = tmpDb.fileName();
    tmpDb.close();
    QVERIFY(db.initialize(dbPath));

    _connectMockLink(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QVERIFY(_vehicle);
    VehicleProfileManager vpm;
    vpm.setBatterySerial(QStringLiteral("TEST-PACK"), QStringLiteral("Test pack"));   // a pack entered: the estimate runs
    TelemetryBridge bridge;
    vpm.setTelemetryBridge(&bridge);
    bridge.setVehicle(_vehicle);   // connected: resolves UID, kind and table link
    // The key comes once the registry has settled the vehicle's identity
    // (AUTOPILOT_VERSION), which can be after the parameters.
    for (int i = 0; i < 200 && (!bridge.parametersReady() || vpm.kind() != VehicleKind::Multirotor
                                || vpm.currentDeviceUid().isEmpty()); ++i)
        QTest::qWait(50);
    QCOMPARE(vpm.kind(), VehicleKind::Multirotor);
    QVERIFY(!vpm.currentDeviceUid().isEmpty());
    QVERIFY(vpm.linkCurrentVehicleMotorTable(MotorTable::m6215_320kv_22x78_6s().id));

    GpsTrust::Reading bad;
    bad.fixType = 1;
    bad.satellites = 0;
    bridge.judgeGps(bad);
    QVERIFY(bridge.gpsPoor());

    const QVariantMap r = vpm.missionEstimate();
    QVERIFY2(r.value(QStringLiteral("noMission")).toBool(),
             qPrintable(r.value(QStringLiteral("problem")).toString()));
    QVERIFY2(r.value(QStringLiteral("gpsPoor")).toBool(),
             "the no-mission estimate must carry gpsPoor before arming");

    db.reset();
}

// Home is known only when both coordinates are non-zero, agreeing with the
// bridge's _askForHome. A home with one field zero gave "home not known yet"
// nowhere: the estimate accepted it and costed a mission from (0, 0).
void VehicleProfileManagerTest::testHomeWithOneZeroCoordinateIsUnknown()
{
    DatabaseManager &db = DatabaseManager::instance();
    db.reset();
    QTemporaryFile tmpDb;
    tmpDb.setFileTemplate(QDir::tempPath() + QStringLiteral("/vpm_home_XXXXXX.db"));
    QVERIFY(tmpDb.open());
    const QString dbPath = tmpDb.fileName();
    tmpDb.close();
    QVERIFY(db.initialize(dbPath));

    _connectMockLink(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QVERIFY(_vehicle);
    VehicleProfileManager vpm;
    vpm.setBatterySerial(QStringLiteral("TEST-PACK"), QStringLiteral("Test pack"));   // a pack entered: the estimate runs
    TelemetryBridge bridge;
    vpm.setTelemetryBridge(&bridge);
    bridge.setVehicle(_vehicle);
    // Wait for the key too: it comes once the registry settles the identity.
    for (int i = 0; i < 200 && (!bridge.parametersReady() || vpm.kind() != VehicleKind::Multirotor
                                || vpm.currentDeviceUid().isEmpty()); ++i)
        QTest::qWait(50);
    QCOMPARE(vpm.kind(), VehicleKind::Multirotor);
    QVERIFY(vpm.linkCurrentVehicleMotorTable(MotorTable::m6215_320kv_22x78_6s().id));

    // A mission (item 0 is home, as ArduPilot keeps it) so the estimate walks
    // past "no mission" to the home check. The coordinates need only be valid.
    MissionManager *mm = _vehicle->missionManager();
    QVERIFY(mm);
    for (int i = 0; i < 200 && !(qAbs(bridge.homeLatitude()) > 1e-6); ++i)
        QTest::qWait(50);
    const double hLat = qAbs(bridge.homeLatitude()) > 1e-6 ? bridge.homeLatitude() : 37.4;
    const double hLon = qAbs(bridge.homeLongitude()) > 1e-6 ? bridge.homeLongitude() : -122.1;
    const double dLat = 80.0 / 111195.0;
    QList<MissionItem *> plan;
    auto add = [&](int seq, MAV_CMD cmd, double lat, double lon, double alt) {
        plan << new MissionItem(seq, cmd, seq == 0 ? MAV_FRAME_GLOBAL : MAV_FRAME_GLOBAL_RELATIVE_ALT,
                                0, 0, 0, 0, lat, lon, alt, true, seq == 0, mm);
    };
    add(0, MAV_CMD_NAV_WAYPOINT, hLat, hLon, 0);
    add(1, MAV_CMD_NAV_TAKEOFF, 0, 0, 30);
    add(2, MAV_CMD_NAV_WAYPOINT, hLat + dLat, hLon, 30);
    mm->writeMissionItems(plan);
    for (int i = 0; i < 200 && mm->missionItems().size() != 3; ++i)
        QTest::qWait(50);
    QCOMPARE(mm->missionItems().size(), 3);

    // A HOME_POSITION with one coordinate zero is not a known home.
    emit _vehicle->homePositionChanged(QGeoCoordinate(37.4, 0.0, 0.0));
    QVERIFY2(qAbs(bridge.homeLatitude()) > 1e-6, "latitude did not reach the bridge");
    QVERIFY2(qAbs(bridge.homeLongitude()) < 1e-6, "longitude did not reach the bridge");
    QCOMPARE(vpm.missionEstimate().value(QStringLiteral("problem")).toString(),
             QStringLiteral("Home position not known yet"));

    emit _vehicle->homePositionChanged(QGeoCoordinate(0.0, -122.1, 0.0));
    QVERIFY2(qAbs(bridge.homeLongitude()) > 1e-6, "longitude did not reach the bridge");
    QCOMPARE(vpm.missionEstimate().value(QStringLiteral("problem")).toString(),
             QStringLiteral("Home position not known yet"));
    db.reset();
}

// The mission estimate must start from this update's charge, not the power
// estimate's previous value: _updatePowerLive runs after _updateMissionLive,
// so reusing m_powerLive.socNowPct costed the mission against a charge 2 s
// old. The stale power map says 99 % here while the count says 80 %; a 99 in
// the mission charge means the old path is back. The chargeUnknown guard is
// checked too: a join with a dead sensor and no whole count must still show
// "charge unknown" rather than cost a mission from the FC's 100 %.
void VehicleProfileManagerTest::testMissionChargeUsesThisTick()
{
    // TelemetryBridge::armed() reads the Vehicle, not the mock's property, so
    // a real mock vehicle is needed for the armed charge count.
    _connectMockLink(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QVERIFY(_vehicle);
    VehicleProfileManager vpm;
    vpm.setBatterySerial(QStringLiteral("TEST-PACK"), QStringLiteral("Test pack"));   // a pack entered: the estimate runs
    MockTelemetryBridge bridge;
    vpm.setTelemetryBridge(&bridge);
    bridge.setVehicle(_vehicle);
    _vehicle->setArmed(true, false);
    for (int i = 0; i < 100 && !_vehicle->armed(); ++i)
        QTest::qWait(20);
    QVERIFY(_vehicle->armed());

    vpm.m_powerLive[QStringLiteral("active")] = true;
    vpm.m_powerLive[QStringLiteral("socNowPct")] = 99.0;   // last tick, not this one
    vpm.m_armStartSocPct = 100.0;
    vpm.m_fcCurrent.dead = true;   // a dead sensor makes the GCS count authoritative
    vpm.m_gcsCountKnown = true;
    vpm.m_gcsUsedAh = 1.0;   // 1 Ah used of a 5 Ah pack: 80 % from the count

    vpm._updateLiveEstimate();
    QCOMPARE(vpm.m_lastMissionSocPct, 80);
    QVERIFY(!vpm.missionLive().value(QStringLiteral("chargeUnknown")).toBool());

    vpm.m_fcCurrent.dead = true;
    vpm.m_gcsCountKnown = false;
    vpm._updateLiveEstimate();
    QCOMPARE(vpm.m_lastMissionSocPct, -1);
    QVERIFY(vpm.missionLive().value(QStringLiteral("chargeUnknown")).toBool());
}

// The hold's own rules, independently of a live mission: only a ready, green
// take-off estimate qualifies; one hover sample changes nothing, 15 are the
// same test cruiseReferenceThrustG uses; the cap ends even the longest hold.
void VehicleProfileManagerTest::testHoverHoldForMissionReturnNow()
{
    using VPM = VehicleProfileManager;
    QVariantMap fits;
    fits[QStringLiteral("ready")] = true;
    fits[QStringLiteral("result")] = int(MissionAssess::Fits);
    QVariantMap comfy = fits;
    comfy[QStringLiteral("result")] = int(MissionAssess::Comfortable);
    QVERIFY(VPM::takeoffEstimateFits(fits));
    QVERIFY(VPM::takeoffEstimateFits(comfy));
    QVariantMap red = fits;
    red[QStringLiteral("result")] = int(MissionAssess::TooHeavy);
    QVERIFY(!VPM::takeoffEstimateFits(red));
    QVariantMap amber = fits;
    amber[QStringLiteral("result")] = int(MissionAssess::Tight);
    QVERIFY(!VPM::takeoffEstimateFits(amber));
    QVariantMap notReady = fits;
    notReady[QStringLiteral("ready")] = false;
    QVERIFY(!VPM::takeoffEstimateFits(notReady));
    QVERIFY(!VPM::takeoffEstimateFits(QVariantMap()));

    QVERIFY(VPM::holdMissionReturnNow(fits, 0, 1000));
    QVERIFY(VPM::holdMissionReturnNow(fits, 14, 1000));
    QVERIFY(!VPM::holdMissionReturnNow(fits, 15, 1000));
    QVERIFY(!VPM::holdMissionReturnNow(fits, 0, VPM::kHoverHoldMaxMs));
    QVERIFY(!VPM::holdMissionReturnNow(red, 0, 1000));
    QVERIFY(!VPM::holdMissionReturnNow(QVariantMap(), 0, 1000));
}

// The hold is applied to what the pilot sees: a sticky unheld RETURN NOW
// stays hidden until this flight's 15th hover sample, or until the cap, and
// a take-off estimate that already said "doesn't fit" shows at once. No
// returnNowWhy while held, and no spoken mission alert either.
void VehicleProfileManagerTest::testMissionReturnNowHeldUntilHover()
{
    DatabaseManager &db = DatabaseManager::instance();
    db.reset();
    QTemporaryFile tmpDb;
    tmpDb.setFileTemplate(QDir::tempPath() + QStringLiteral("/vpm_hoverhold_XXXXXX.db"));
    QVERIFY(tmpDb.open());
    const QString dbPath = tmpDb.fileName();
    tmpDb.close();
    QVERIFY(db.initialize(dbPath));

    _connectMockLink(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QVERIFY(_vehicle);
    VehicleProfileManager vpm;
    vpm.setBatterySerial(QStringLiteral("TEST-PACK"), QStringLiteral("Test pack"));   // a pack entered: the estimate runs
    MockTelemetryBridge bridge;
    vpm.setTelemetryBridge(&bridge);
    bridge.setVehicle(_vehicle);
    bridge.setConnected(true);   // the mock's isConnected() is its own flag
    for (int i = 0; i < 100 && vpm.m_currentDeviceUid.isEmpty(); ++i)
        QTest::qWait(50);
    QVERIFY(!vpm.m_currentDeviceUid.isEmpty());
    vpm.m_kind = VehicleKind::Multirotor;   // the mock bridge never loads FRAME_CLASS
    _vehicle->setArmed(true, false);
    for (int i = 0; i < 100 && !_vehicle->armed(); ++i)
        QTest::qWait(20);
    QVERIFY(_vehicle->armed());
    bridge.setAltitudeRelative(20.0);   // airborne, without waiting on mock-link facts
    QVERIFY(bridge.altitudeRelative() > 1.0);
    for (int i = 0; i < 200 && !_vehicle->coordinate().isValid(); ++i)
        QTest::qWait(50);
    QVERIFY2(_vehicle->coordinate().isValid(), "the mock vehicle never sent a position");
    QVERIFY(vpm.linkCurrentVehicleMotorTable(MotorTable::m6215_320kv_22x78_6s().id));

    // A mission and a known home so the in-flight estimate reaches the
    // RETURN NOW block instead of stopping at "no mission".
    MissionManager *mm = _vehicle->missionManager();
    QVERIFY(mm);
    bridge.setHomePosition(37.4, -122.1);   // the mock keeps its own home fields
    QList<MissionItem *> plan;
    auto add = [&](int seq, MAV_CMD cmd, double lat, double lon, double alt) {
        plan << new MissionItem(seq, cmd, seq == 0 ? MAV_FRAME_GLOBAL : MAV_FRAME_GLOBAL_RELATIVE_ALT,
                                0, 0, 0, 0, lat, lon, alt, true, seq == 0, mm);
    };
    add(0, MAV_CMD_NAV_WAYPOINT, 37.4, -122.1, 0);
    add(1, MAV_CMD_NAV_TAKEOFF, 0, 0, 30);
    add(2, MAV_CMD_NAV_WAYPOINT, 37.401, -122.1, 30);
    mm->writeMissionItems(plan);
    for (int i = 0; i < 200 && mm->missionItems().size() != 3; ++i)
        QTest::qWait(50);
    QCOMPARE(mm->missionItems().size(), 3);

    vpm.m_flightStartMs = QDateTime::currentMSecsSinceEpoch();
    vpm.m_takeoffEstimate[QStringLiteral("ready")] = true;
    vpm.m_takeoffEstimate[QStringLiteral("result")] = int(MissionAssess::Fits);
    vpm.m_hoverSamples = 0;
    vpm.m_missionReturnNowRaw = true;   // the estimate would raise RETURN NOW now

    QSignalSpy spy(&vpm, &VehicleProfileManager::missionAlert);
    vpm._updateMissionLive(100);
    QVERIFY2(!vpm.missionLive().value(QStringLiteral("returnNow")).toBool(), "return now must be held");
    QVERIFY(vpm.missionLive().value(QStringLiteral("returnNowWhy")).toString().isEmpty());
    QCOMPARE(spy.count(), 0);

    vpm.m_hoverSamples = 14;
    vpm._updateMissionLive(100);
    QVERIFY2(!vpm.missionLive().value(QStringLiteral("returnNow")).toBool(), "14 samples still hold");

    vpm.m_hoverSamples = 15;
    vpm._updateMissionLive(100);
    QVERIFY2(vpm.missionLive().value(QStringLiteral("returnNow")).toBool(), "15 samples end the hold");

    vpm.m_hoverSamples = 0;
    vpm.m_flightStartMs = QDateTime::currentMSecsSinceEpoch() - VehicleProfileManager::kHoverHoldMaxMs - 1000;
    vpm._updateMissionLive(100);
    QVERIFY2(vpm.missionLive().value(QStringLiteral("returnNow")).toBool(), "the 90 s cap ends the hold");

    vpm.m_flightStartMs = QDateTime::currentMSecsSinceEpoch();
    vpm.m_takeoffEstimate[QStringLiteral("result")] = int(MissionAssess::TooHeavy);
    vpm.m_hoverSamples = 0;
    vpm.m_missionReturnNowRaw = true;
    vpm._updateMissionLive(100);
    QVERIFY2(vpm.missionLive().value(QStringLiteral("returnNow")).toBool(),
             "a take-off estimate that said it does not fit shows at once");
    db.reset();
}

// A link that goes quiet in flight freezes the mission numbers. The battery
// chip goes stale at 5 s (the same rule); the mission estimate must too, so a
// frozen RETURN NOW is not shown as valid. The 2 s live timer re-evaluates
// with no new messages, which a config setter stands in for here.
void VehicleProfileManagerTest::testMissionLiveStaleOnLinkLoss()
{
    TestClock clock;
    MonotonicClock::setForTesting(&clock);
    struct Restore { ~Restore() { MonotonicClock::setForTesting(nullptr); } } restore;

    VehicleProfileManager vpm;
    MockTelemetryBridge bridge;
    vpm.setTelemetryBridge(&bridge);
    bridge.setConnected(true);
    bridge.stampStream(TelemetryStream::Heartbeat);

    // A fresh heartbeat: not stale. setBatteryCellMah drives the same live
    // estimate the timer does, without waiting 2 s.
    vpm.setBatteryCellMah(5001);
    QVERIFY2(!vpm.missionLive().value(QStringLiteral("stale")).toBool(),
             "a fresh heartbeat must not be stale");

    // The link goes quiet while the copter is still present and armed.
    clock.advance(6000);
    vpm.setBatteryCellMah(5002);
    QVERIFY2(vpm.missionLive().value(QStringLiteral("stale")).toBool(),
             "mission estimate must go stale 5 s after the last heartbeat");
    QVERIFY2(!vpm.missionLive().value(QStringLiteral("returnNow")).toBool(),
             "no red RETURN NOW from frozen numbers");

    // Heartbeats return: stale clears on the next tick.
    bridge.stampStream(TelemetryStream::Heartbeat);
    vpm.setBatteryCellMah(5003);
    QVERIFY2(!vpm.missionLive().value(QStringLiteral("stale")).toBool(),
             "stale must clear when heartbeats return");
}

UT_REGISTER_TEST(VehicleProfileManagerTest)

#include "VehicleProfileManagerTest.moc"
