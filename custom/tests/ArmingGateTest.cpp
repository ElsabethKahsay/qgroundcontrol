#include <QTest>
#include <QSignalSpy>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>

#include "UnitTest.h"
#include "ArmingGate.h"
#include "AbstractCheck.h"
#include "core/BatteryPackCheck.h"
#include "core/PayloadCheck.h"
#include "core/MotorTableCheck.h"
#include "core/MotorTable.h"
#include "core/GcsFailsafeCheck.h"
#include "PreflightManager.h"
#include "VehicleProfileManager.h"
#include "utils/DatabaseManager.h"
#include "mocks/MockTelemetryBridge.h"

// ArmingGate::decide() is the single arm decision.
// Most rules are tested on the pure function; gate-level behaviour (force
// window, overrideKind, inbound peer arms, token reuse) on a bare ArmingGate.
class ArmingGateTest : public UnitTest {
    Q_OBJECT

private slots:
    void init() override { UnitTest::init(); }
    void cleanup() override { UnitTest::cleanup(); }

    void testDisarmAlwaysAllowed();
    void testTrainingBlocksGcsArm();
    void testHardBlocksNotOverridableByAck();
    void testAckAllowsOnlyItsTokenAndItsChecks();
    void testAllPassedAllows();
    void testForceWindowOnlyForMintedToken();
    void testPassiveModeAllows();
    void testArmingAllowedFalseDuringForceWindow();
    void testForceWindowClosesOnUse();
    void testInboundPeerArmNeverSpendsAck();
    void testTokensNeverRepeatAfterReset();
    void testNoBatteryPackIsHardBlock();
    void testBatteryPackCheckFollowsSelection();
    void testBatteryPackWaiverAllowsArmWithoutEstimate();
    void testPayloadItemNeedsAnEnteredWeight();
    void testPayloadItemComparesWithTheLimit();
    void testBatteryPackWarnsOnFcCapacityMismatch();
    void testMotorTableItemNeedsLinkOrWaiver();
    void testMotorTableItemWithMotorTable();
    void testMotorTableWaiverAndTimeAtTarget();
    void testRcModeRefusesAppArms();

private:
    static ArmingGate::ArmRequest freshFailing(const QStringList &failing);
};

ArmingGate::ArmRequest ArmingGateTest::freshFailing(const QStringList &failing)
{
    ArmingGate::ArmRequest r;
    r.heartbeatAgeMs = 500;
    r.allMandatoryPassed = failing.isEmpty();
    r.failingMandatoryIds = failing;
    r.blocker = failing.isEmpty() ? QString() : failing.first() + QStringLiteral(" failed");
    return r;
}

// Disarm passes in every gate state.
void ArmingGateTest::testDisarmAlwaysAllowed()
{
    ArmingGate::GateSnapshot g;
    g.forceWindowOpen = true;
    g.forceToken = 7;
    ArmingGate::ArmRequest r;          // no heartbeat ever, nothing passed
    r.isArm = false;
    r.training = true;
    r.anyMandatoryStale = true;
    r.batteryPackSelected = false;
    QCOMPARE(ArmingGate::decide(r, g).verdict, ArmingGate::ArmDecision::Allow);
}

// Training blocks the GCS's own arm, even with everything green.
void ArmingGateTest::testTrainingBlocksGcsArm()
{
    ArmingGate::ArmRequest r = freshFailing({});
    r.training = true;
    const auto d = ArmingGate::decide(r, ArmingGate::GateSnapshot{});
    QCOMPARE(d.verdict, ArmingGate::ArmDecision::Deny);
    QVERIFY(d.reason.contains(QStringLiteral("training"), Qt::CaseInsensitive));
}

// No heartbeat, a stale heartbeat, or a Stale mandatory check
// deny even with a valid, matching acknowledgment.
void ArmingGateTest::testHardBlocksNotOverridableByAck()
{
    ArmingGate::GateSnapshot g;
    g.ackValid = true;
    g.ackToken = 42;
    g.ackCheckIds = {QStringLiteral("nav.gps.fix")};

    ArmingGate::ArmRequest r = freshFailing({QStringLiteral("nav.gps.fix")});
    r.callToken = 42;
    QCOMPARE(ArmingGate::decide(r, g).verdict, ArmingGate::ArmDecision::Allow);   // baseline: ack works

    ArmingGate::ArmRequest noHb = r;
    noHb.heartbeatAgeMs = -1;
    QCOMPARE(ArmingGate::decide(noHb, g).verdict, ArmingGate::ArmDecision::Deny);

    ArmingGate::ArmRequest staleHb = r;
    staleHb.heartbeatAgeMs = (kTelemetryStalenessSec + 1) * 1000;
    QCOMPARE(ArmingGate::decide(staleHb, g).verdict, ArmingGate::ArmDecision::Deny);

    ArmingGate::ArmRequest staleCheck = r;
    staleCheck.anyMandatoryStale = true;
    QCOMPARE(ArmingGate::decide(staleCheck, g).verdict, ArmingGate::ArmDecision::Deny);
}

// Only the ack's own token spends it, and only while every
// failing check is one the pilot acknowledged.
void ArmingGateTest::testAckAllowsOnlyItsTokenAndItsChecks()
{
    ArmingGate::GateSnapshot g;
    g.ackValid = true;
    g.ackToken = 42;
    g.ackCheckIds = {QStringLiteral("nav.gps.fix")};

    ArmingGate::ArmRequest r = freshFailing({QStringLiteral("nav.gps.fix")});
    QCOMPARE(ArmingGate::decide(r, g).verdict, ArmingGate::ArmDecision::NeedsAck);   // stock arm, token 0

    r.callToken = 42;
    const auto ok = ArmingGate::decide(r, g);
    QCOMPARE(ok.verdict, ArmingGate::ArmDecision::Allow);
    QCOMPARE(ok.kind, ArmingGate::ArmDecision::Ack);

    ArmingGate::ArmRequest newFailure = freshFailing({QStringLiteral("nav.gps.fix"), QStringLiteral("power.battery.voltage")});
    newFailure.callToken = 42;
    const auto voided = ArmingGate::decide(newFailure, g);
    QCOMPARE(voided.verdict, ArmingGate::ArmDecision::Deny);
    QVERIFY(voided.reason.contains(QStringLiteral("power.battery.voltage")));

    ArmingGate::GateSnapshot noAck;     // no ack at all: failing → NeedsAck
    QCOMPARE(ArmingGate::decide(freshFailing({QStringLiteral("x")}), noAck).verdict,
             ArmingGate::ArmDecision::NeedsAck);
}

void ArmingGateTest::testAllPassedAllows()
{
    const auto d = ArmingGate::decide(freshFailing({}), ArmingGate::GateSnapshot{});
    QCOMPARE(d.verdict, ArmingGate::ArmDecision::Allow);
    QCOMPARE(d.kind, ArmingGate::ArmDecision::Normal);
}

// Inside a force window only the minted token passes; a plain arm (token
// 0, i.e. armingAllowed) is denied even with every check green.
void ArmingGateTest::testForceWindowOnlyForMintedToken()
{
    ArmingGate::GateSnapshot g;
    g.forceWindowOpen = true;
    g.forceToken = 9;
    ArmingGate::ArmRequest r = freshFailing({});
    QCOMPARE(ArmingGate::decide(r, g).verdict, ArmingGate::ArmDecision::Deny);
    r.callToken = 9;
    const auto d = ArmingGate::decide(r, g);
    QCOMPARE(d.verdict, ArmingGate::ArmDecision::Allow);
    QCOMPARE(d.kind, ArmingGate::ArmDecision::Force);
}

// Passive is test-only now (QML cannot set the mode) and still allows.
void ArmingGateTest::testPassiveModeAllows()
{
    ArmingGate::GateSnapshot g;
    g.mode = ArmingGate::Passive;
    QCOMPARE(ArmingGate::decide(ArmingGate::ArmRequest{}, g).verdict, ArmingGate::ArmDecision::Allow);
}

// Same rule at gate level: armingAllowed is false inside a force window.
void ArmingGateTest::testArmingAllowedFalseDuringForceWindow()
{
    ArmingGate gate;
    QCOMPARE(gate.overrideKind(), ArmingGate::NoOverride);
    gate.forceArm();
    QCOMPARE(gate.overrideKind(), ArmingGate::ForceOverride);
    QVERIFY(gate.isOverrideActive());
    QVERIFY2(!gate.isArmingAllowed(), "armingAllowed must answer for a plain arm, which a force window denies");
}

// The force window closes as soon as its token is used.
void ArmingGateTest::testForceWindowClosesOnUse()
{
    ArmingGate gate;
    const quint32 token = gate.forceArm();
    auto interceptor = gate.makeArmInterceptor();
    QString reason;
    QVERIFY2(interceptor(reason, token), qPrintable(reason));
    QCOMPARE(gate.overrideKind(), ArmingGate::NoOverride);
    QVERIFY(!gate.isOverrideActive());
    QVERIFY(!interceptor(reason, token));   // spent: and the gate is otherwise closed
}

// A peer's inbound arm is judged read-only with token 0; it can
// never spend the operator's acknowledgment.
void ArmingGateTest::testInboundPeerArmNeverSpendsAck()
{
    ArmingGate gate;
    MockTelemetryBridge bridge;      // live link, so only the token decides
    gate.setTelemetryBridge(&bridge);
    bridge.emitHeartbeat();
    QVERIFY(gate.acknowledgeOverride(QStringLiteral("Pilot"), QStringLiteral("Test")));
    const quint32 ack = gate.ackTokenForArm();
    QVERIFY(ack != 0);

    QMap<int, float> arm;
    arm.insert(1, 1.0f);
    QVERIFY(!gate.interceptCommandLong(MAV_CMD_COMPONENT_ARM_DISARM, arm));
    QCOMPARE(gate.ackTokenForArm(), ack);
    QCOMPARE(gate.overrideKind(), ArmingGate::AckOverride);
}

// resetGate() no longer resets the token counter, so a force token from an
// earlier window can never match a later one.
void ArmingGateTest::testTokensNeverRepeatAfterReset()
{
    ArmingGate gate;
    const quint32 first = gate.forceArm();
    gate.resetGate();
    const quint32 second = gate.forceArm();
    QVERIFY(second != first);
}

// No pack selected denies even with a valid ack, in Flight and Testing
// alike, and a bench force token does not get past it either.
void ArmingGateTest::testNoBatteryPackIsHardBlock()
{
    ArmingGate::GateSnapshot g;
    g.ackValid = true;
    g.ackToken = 42;
    g.ackCheckIds = {QStringLiteral("power.battery.pack")};
    ArmingGate::ArmRequest r = freshFailing({QStringLiteral("power.battery.pack")});
    r.callToken = 42;
    r.batteryPackSelected = false;
    const auto d = ArmingGate::decide(r, g);
    QCOMPARE(d.verdict, ArmingGate::ArmDecision::Deny);
    QVERIFY(d.reason.contains(QStringLiteral("battery pack"), Qt::CaseInsensitive));

    ArmingGate::GateSnapshot force;
    force.forceWindowOpen = true;
    force.forceToken = 9;
    r.callToken = 9;
    const auto f = ArmingGate::decide(r, force);
    QCOMPARE(f.verdict, ArmingGate::ArmDecision::Deny);
    QVERIFY2(f.reason.contains(QStringLiteral("battery pack"), Qt::CaseInsensitive), qPrintable(f.reason));

    // With the pack chosen (or waived) the same force token passes.
    r.batteryPackSelected = true;
    QCOMPARE(ArmingGate::decide(r, force).verdict, ArmingGate::ArmDecision::Allow);
}

void ArmingGateTest::testBatteryPackCheckFollowsSelection()
{
    QVariantMap pack;
    BatteryPackCheck check([&pack]() { return pack; });
    QCOMPARE(check.status(), CheckStatus::Pending);
    QVERIFY(check.mandatory());

    pack = {{QStringLiteral("serial"), QStringLiteral("PK-07")},
            {QStringLiteral("label"), QStringLiteral("Wing A")},
            {QStringLiteral("ratedMah"), 6000}, {QStringLiteral("cycles"), 3}};
    check.evaluate();
    QCOMPARE(check.status(), CheckStatus::Passed);
    QVERIFY(check.message().contains(QStringLiteral("3 cycles")));
    check.reset();                                    // a selection survives a checklist reset
    QCOMPARE(check.status(), CheckStatus::Passed);

    pack.clear();
    check.evaluate();
    QCOMPARE(check.status(), CheckStatus::Pending);
    // A generic "Run"/confirm button cannot pass it without a pack.
    check.confirm(QStringLiteral("Action completed"));
    QCOMPARE(check.status(), CheckStatus::Pending);

    QVERIFY(!batteryFlightCountsAsCycle(1199.0, 6000));
    QVERIFY(batteryFlightCountsAsCycle(1200.0, 6000));
    QVERIFY(!batteryFlightCountsAsCycle(5000.0, 0));
}

// The pilot can waive the pack for one flight. The waiver needs a name, is
// logged, turns the "Battery pack" item into a warning (so the gate no longer
// sees a missing pack), and is dropped by choosing a pack or by
// clearBatteryPackWaiver() (disarm, vehicle change).
void ArmingGateTest::testBatteryPackWaiverAllowsArmWithoutEstimate()
{
    DatabaseManager &db = DatabaseManager::instance();
    db.reset();
    QVERIFY(db.initialize());
    const QStringList before = db.listComplianceLogs(QStringLiteral("unknown"), 100000);

    VehicleProfileManager vpm;
    // The same provider shape PreflightPlugin gives the check.
    auto *pack = new BatteryPackCheck([&vpm]() -> QVariantMap {
        if (!vpm.currentBatterySerial().isEmpty())
            return {{QStringLiteral("serial"), vpm.currentBatterySerial()}};
        if (vpm.batteryPackWaived())
            return {{QStringLiteral("waivedBy"), vpm.batteryPackWaivedBy()}};
        return {};
    });
    QObject::connect(&vpm, &VehicleProfileManager::currentBatteryChanged, pack, [pack]() { pack->evaluate(); });

    ArmingGate gate;
    PreflightManager *mgr = new PreflightManager(1, &gate);
    gate.setPreflightManager(mgr);
    for (auto *c : mgr->checks())
        c->setMandatory(false);
    mgr->addCheck(pack);
    pack->setMandatory(true);

    QCOMPARE(pack->status(), CheckStatus::Pending);
    QVERIFY(!gate.currentRequest(0).batteryPackSelected);

    QVERIFY(!vpm.waiveBatteryPack(QStringLiteral("   ")));   // a name is required
    QVERIFY(!vpm.batteryPackWaived());
    QVERIFY(!gate.currentRequest(0).batteryPackSelected);

    QVERIFY(vpm.waiveBatteryPack(QStringLiteral("Waiver Pilot")));
    QVERIFY(vpm.batteryPackWaived());
    QCOMPARE(vpm.batteryPackWaivedBy(), QStringLiteral("Waiver Pilot"));
    QCOMPARE(pack->status(), CheckStatus::Warning);
    QVERIFY2(pack->message().contains(QStringLiteral("Waiver Pilot"))
                 && pack->message().contains(QStringLiteral("no flight-time estimate")),
             qPrintable(pack->message()));
    QVERIFY(gate.currentRequest(0).batteryPackSelected);

    bool logged = false;
    for (const QString &id : db.listComplianceLogs(QStringLiteral("unknown"), 100000)) {
        if (before.contains(id))
            continue;
        const QJsonObject e = QJsonDocument::fromJson(db.loadComplianceLog(id).toUtf8()).object();
        logged |= e.value(QStringLiteral("event")).toString() == QLatin1String("battery_pack_waived")
                  && e.value(QStringLiteral("pilot")).toString() == QLatin1String("Waiver Pilot");
    }
    QVERIFY2(logged, "the pack waiver was not written to compliance_logs");

    // Disarm (or a vehicle change) drops it: the next flight needs a pack again.
    vpm.clearBatteryPackWaiver();
    QVERIFY(!vpm.batteryPackWaived());
    QCOMPARE(pack->status(), CheckStatus::Pending);
    QVERIFY(!gate.currentRequest(0).batteryPackSelected);

    // Choosing a pack also replaces a waiver.
    QVERIFY(vpm.waiveBatteryPack(QStringLiteral("Waiver Pilot")));
    vpm.setBatterySerial(QStringLiteral("PK-WAIVER-TEST"));
    QVERIFY(!vpm.batteryPackWaived());
    QCOMPARE(pack->status(), CheckStatus::Passed);

    delete mgr;
}

// The Payload item passes only once the pilot has entered a weight (0 kg =
// none); a generic confirm cannot pass it, and it never blocks arming. The
// profile manager accepts only finite, non-negative weights and forgets the
// entry on a vehicle change.
void ArmingGateTest::testPayloadItemNeedsAnEnteredWeight()
{
    VehicleProfileManager vpm;
    PayloadCheck check([&vpm]() -> QVariantMap {
        return {{QStringLiteral("entered"), vpm.payloadEntered()},
                {QStringLiteral("kg"), vpm.currentPayloadWeightKg()}};
    });
    QObject::connect(&vpm, &VehicleProfileManager::payloadWeightChanged, &check, [&check]() { check.evaluate(); });

    QVERIFY(!check.mandatory());
    QCOMPARE(check.status(), CheckStatus::Pending);
    check.confirm(QStringLiteral("Action completed"));
    QCOMPARE(check.status(), CheckStatus::Pending);

    QVERIFY(!vpm.enterPayloadWeightKg(-0.5));
    QVERIFY(!vpm.enterPayloadWeightKg(qQNaN()));
    QVERIFY(!vpm.payloadEntered());
    QCOMPARE(check.status(), CheckStatus::Pending);

    QVERIFY(vpm.enterPayloadWeightKg(0.0));          // "No payload" is an entry too
    QVERIFY(vpm.payloadEntered());
    QCOMPARE(check.status(), CheckStatus::Passed);
    QCOMPARE(check.message(), QStringLiteral("No payload (0 kg)"));

    QVERIFY(vpm.enterPayloadWeightKg(1.2));
    QCOMPARE(vpm.currentPayloadWeightKg(), 1.2);
    QCOMPARE(check.status(), CheckStatus::Passed);
    QCOMPARE(check.message(), QStringLiteral("1.20 kg payload"));

    vpm.clearPayloadEntry();
    QVERIFY(!vpm.payloadEntered());
    QCOMPARE(vpm.currentPayloadWeightKg(), 0.0);
    QCOMPARE(check.status(), CheckStatus::Pending);
}

// With the drone type's payload limit: up to the limit green, above it up to
// the hard limit amber, above that red; never mandatory, so red does not block
// arming. Without a limit only the weight is shown. The 6S 320 KV quad's table
// carries the maker's 4.3 kg limit and 4.5 kg hard limit.
void ArmingGateTest::testPayloadItemComparesWithTheLimit()
{
    QVariantMap p{{QStringLiteral("entered"), true}, {QStringLiteral("kg"), 4.3},
                  {QStringLiteral("maxKg"), 4.3}, {QStringLiteral("hardLimitKg"), 4.5}};
    PayloadCheck check([&p]() { return p; });
    QVERIFY(!check.mandatory());
    QCOMPARE(check.status(), CheckStatus::Passed);
    QCOMPARE(check.message(), QStringLiteral("4.30 kg payload (limit 4.3 kg)"));

    p[QStringLiteral("kg")] = 4.4;
    check.evaluate();
    QCOMPARE(check.status(), CheckStatus::Warning);
    QCOMPARE(check.message(), QStringLiteral("4.40 kg payload: above the 4.3 kg limit. It will fly, but it "
                                             "responds more slowly and the flight is shorter."));

    p[QStringLiteral("kg")] = 4.5;                   // the hard limit itself is still a warning
    check.evaluate();
    QCOMPARE(check.status(), CheckStatus::Warning);

    p[QStringLiteral("kg")] = 4.8;
    check.evaluate();
    QCOMPARE(check.status(), CheckStatus::Failed);
    QCOMPARE(check.message(), QStringLiteral("4.80 kg payload: too heavy (the limit is 4.3 kg). Take some "
                                             "weight off before flying."));

    p[QStringLiteral("kg")] = 0.0;
    check.evaluate();
    QCOMPARE(check.status(), CheckStatus::Passed);
    QCOMPARE(check.message(), QStringLiteral("No payload (0 kg)"));

    p.remove(QStringLiteral("maxKg"));               // no table linked: no limit
    p.remove(QStringLiteral("hardLimitKg"));
    p[QStringLiteral("kg")] = 6.0;
    check.evaluate();
    QCOMPARE(check.status(), CheckStatus::Passed);
    QCOMPARE(check.message(), QStringLiteral("6.00 kg payload"));

    const MotorTable::Table &t = MotorTable::m6215_320kv_22x78_6s();
    QCOMPARE(t.maxPayloadKg, 4.3);
    QCOMPARE(t.payloadHardLimitKg, 4.5);
}

// The FC's BATT_CAPACITY must match the fitted pack, or its % and battery
// failsafes are wrong: a Warning (not a block), with the value to set.
void ArmingGateTest::testBatteryPackWarnsOnFcCapacityMismatch()
{
    QVariantMap pack{{QStringLiteral("serial"), QStringLiteral("PK-01")},
                     {QStringLiteral("ratedMah"), 5000}, {QStringLiteral("cycles"), 0},
                     {QStringLiteral("fcCapacityMah"), 3300}};
    BatteryPackCheck check([&pack]() { return pack; });
    QCOMPARE(check.status(), CheckStatus::Warning);
    QVERIFY2(check.message().contains(QStringLiteral("BATT_CAPACITY = 5000")), qPrintable(check.message()));

    pack[QStringLiteral("fcCapacityMah")] = 5100;      // within 5 %
    check.evaluate();
    QCOMPARE(check.status(), CheckStatus::Passed);
    pack.remove(QStringLiteral("fcCapacityMah"));       // parameter not loaded yet
    check.evaluate();
    QCOMPARE(check.status(), CheckStatus::Passed);

    // A Warning still counts as a selected pack for the arming gate.
    pack[QStringLiteral("fcCapacityMah")] = 3300;
    check.evaluate();
    QVERIFY(check.status() == CheckStatus::Warning);
}

namespace {
// A gate whose only mandatory check is @p check; returns the gate's list of
// failing mandatory ids after @p check re-evaluates.
struct OneCheckGate {
    ArmingGate gate;
    PreflightManager *mgr = nullptr;
    explicit OneCheckGate(AbstractCheck *check)
    {
        mgr = new PreflightManager(1, &gate);
        gate.setPreflightManager(mgr);
        for (auto *c : mgr->checks())
            c->setMandatory(false);
        mgr->addCheck(check);
        check->setMandatory(true);
    }
    bool failing(const QString &id) { return gate.currentRequest(0).failingMandatoryIds.contains(id); }
};
} // namespace

// "Motor table" (copters): Pending blocks until the copter is linked to a
// motor table or the pilot waives it for the flight; a plane skips it; a
// generic confirm() cannot pass it.
void ArmingGateTest::testMotorTableItemNeedsLinkOrWaiver()
{
    QVariantMap st{{QStringLiteral("applicable"), true}};
    auto *item = new MotorTableCheck([&st]() { return st; });
    OneCheckGate g(item);
    const QString id = QStringLiteral("power.power_type");

    item->evaluate();
    QCOMPARE(item->status(), CheckStatus::Pending);
    // Not linked points to where the link is made.
    QCOMPARE(item->label(), QStringLiteral("Motor table"));
    QVERIFY2(item->message().contains(QStringLiteral("motor table (Analyze → Vehicles → Motor table)")),
             qPrintable(item->message()));
    QVERIFY(!item->satisfied());
    QVERIFY(g.failing(id));
    item->confirm(QStringLiteral("Action completed"));          // a checklist button's generic confirm
    QCOMPARE(item->status(), CheckStatus::Pending);
    QVERIFY(g.failing(id));

    st[QStringLiteral("waivedBy")] = QStringLiteral("Waiver Pilot");
    item->evaluate();
    QCOMPARE(item->status(), CheckStatus::Warning);
    QVERIFY(item->message().contains(QStringLiteral("Waiver Pilot")));
    QVERIFY(item->satisfied());
    QVERIFY(!g.failing(id));

    st = {{QStringLiteral("applicable"), false}};
    item->evaluate();
    QCOMPARE(item->status(), CheckStatus::Skipped);
    QVERIFY(!g.failing(id));
}

// The state behind the Motor table item without a copter: the waiver is
// kept per copter, so with none connected it is refused (nothing logged, no
// change); time at target is 0–600 min and goes with the payload entry.
void ArmingGateTest::testMotorTableWaiverAndTimeAtTarget()
{
    DatabaseManager &db = DatabaseManager::instance();
    db.reset();
    QVERIFY(db.initialize());
    const QStringList before = db.listComplianceLogs(QStringLiteral("unknown"), 100000);

    VehicleProfileManager vpm;
    QSignalSpy changed(&vpm, &VehicleProfileManager::motorTableChanged);
    QVERIFY(!vpm.waiveMotorTable(QStringLiteral("  ")));
    QVERIFY(!vpm.waiveMotorTable(QStringLiteral("Table Pilot")));
    QVERIFY(vpm.motorTableWaivedBy().isEmpty());
    vpm.clearMotorTableWaiver();                         // nothing to withdraw: no change
    QCOMPARE(changed.count(), 0);
    QCOMPARE(db.listComplianceLogs(QStringLiteral("unknown"), 100000), before);

    QCOMPARE(vpm.timeAtTargetMin(), -1.0);
    QVERIFY(!vpm.enterTimeAtTargetMin(-1.0));
    QVERIFY(!vpm.enterTimeAtTargetMin(601.0));
    QVERIFY(vpm.enterTimeAtTargetMin(2.5));
    QCOMPARE(vpm.timeAtTargetMin(), 2.5);
    vpm.clearPayloadEntry();
    QCOMPARE(vpm.timeAtTargetMin(), -1.0);

    // The pack's charge from its resting voltage, by its cell count and
    // chemistry: 6S at 23.7 V is 3.95 V per cell, about 70 % on the LiPo
    // curve; a full pack (or no reading) counts as 100 %.
    vpm.setBatterySeriesCells(6);
    QCOMPARE(vpm.packRestingSocPct(23.7), 70.0);
    QCOMPARE(vpm.packRestingSocPct(25.2), 100.0);
    QCOMPARE(vpm.packRestingSocPct(24.9), 100.0);       // 4.15 V per cell: full
    QCOMPARE(vpm.packRestingSocPct(0.0), 100.0);        // no reading
    vpm.setBatteryType(QStringLiteral("LiHV"));
    QCOMPARE(vpm.packRestingSocPct(24.9), 77.5);        // 4.15 V on LiHV is 4.00 V on the LiPo curve
    vpm.setBatteryType(QStringLiteral("LiPo"));
}

// "Motor table" for a copter linked to one: it passes; when the table's
// setup checks turn the estimate off it warns and says why; neither blocks.
// A link wins over a waiver left from earlier.
void ArmingGateTest::testMotorTableItemWithMotorTable()
{
    QVariantMap st{{QStringLiteral("applicable"), true},
                   {QStringLiteral("tableName"), QStringLiteral("M6215 HighProt 320KV · MSC 22×7.8 · 6S quad")}};
    auto *item = new MotorTableCheck([&st]() { return st; });
    OneCheckGate g(item);
    const QString id = QStringLiteral("power.power_type");

    item->evaluate();
    QCOMPARE(item->status(), CheckStatus::Passed);
    QVERIFY2(item->message().contains(QStringLiteral("(motor table)")), qPrintable(item->message()));
    QCOMPARE(item->currentValue().toString(), QStringLiteral("M6215 HighProt 320KV · MSC 22×7.8 · 6S quad"));
    QVERIFY(item->satisfied());
    QVERIFY(!g.failing(id));

    st[QStringLiteral("waivedBy")] = QStringLiteral("Earlier Pilot");
    item->evaluate();
    QCOMPARE(item->status(), CheckStatus::Passed);
    st.remove(QStringLiteral("waivedBy"));

    st[QStringLiteral("tableOffText")] = QStringLiteral("The motor table is for 6S; this pack is 8S");
    item->evaluate();
    QCOMPARE(item->status(), CheckStatus::Warning);
    QVERIFY2(item->message().contains(QStringLiteral("this pack is 8S")) && item->message().contains(QStringLiteral("estimate off")),
             qPrintable(item->message()));
    QVERIFY(!g.failing(id));

    // Unlinked again: back to needing a link or a waiver.
    st.remove(QStringLiteral("tableName"));
    st.remove(QStringLiteral("tableOffText"));
    item->evaluate();
    QCOMPARE(item->status(), CheckStatus::Pending);
    QVERIFY(g.failing(id));
}

// RC mode: the app's own arms are refused unless the pilot picked GCS on the
// top-bar chip. Force arms (the motor tests) still pass.
void ArmingGateTest::testRcModeRefusesAppArms()
{
    ArmingGate gate;
    gate.setMode(ArmingGate::Passive);   // checks aside, only the fly mode decides
    PreflightManager *mgr = new PreflightManager(1, &gate);
    gate.setPreflightManager(mgr);
    for (auto *c : mgr->checks())
        c->setMandatory(false);
    auto *fs = qobject_cast<GcsFailsafeCheck *>(mgr->checkById(QStringLiteral("safety.failsafe.gcs")));
    QVERIFY(fs);
    // A fresh airframe each run, so a choice left in the test database can't leak in.
    const QString uid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    fs->setDeviceUidProvider([uid]() { return uid; });

    auto interceptor = gate.makeArmInterceptor();
    QString reason;
    QVERIFY2(interceptor(reason, 0), qPrintable(reason));   // rule off: as before

    gate.setRcArmsUnlessGcsMode(true);
    QVERIFY(!gate.isGcsMode());
    QVERIFY(!interceptor(reason, 0));
    QVERIFY2(reason.contains(QStringLiteral("RC mode")), qPrintable(reason));
    QCOMPARE(gate.previewArm().value(QStringLiteral("verdict")).toString(), QStringLiteral("deny"));

    const quint32 token = gate.forceArm();
    QVERIFY2(interceptor(reason, token), qPrintable(reason));

    QSignalSpy changed(&gate, &ArmingGate::gcsModeChanged);
    QVERIFY(gate.setGcsMode(true));
    QVERIFY(gate.isGcsMode());
    QCOMPARE(changed.count(), 1);
    QCOMPARE(fs->policy(), QStringLiteral("telemetry_primary"));
    QVERIFY2(interceptor(reason, 0), qPrintable(reason));

    // An aircraft not set up for it is refused; a force arm still passes.
    QString problem = QStringLiteral("FS_GCS_ENABLE is 0");
    gate.setGcsFlightProblem([&problem]() { return problem; });
    QVERIFY(!interceptor(reason, 0));
    QVERIFY2(reason.contains(problem), qPrintable(reason));
    QVERIFY(interceptor(reason, gate.forceArm()));
    problem.clear();
    QVERIFY2(interceptor(reason, 0), qPrintable(reason));

    QVERIFY(gate.setGcsMode(false));
    QVERIFY(!interceptor(reason, 0));
}

UT_REGISTER_TEST(ArmingGateTest)

#include "ArmingGateTest.moc"
