// GCS failsafe: the decisions (RcFailsafe::Flow) and the controller that
// carries them out (RcFailsafeController, fed directly, no vehicle). The same
// paths against ArduCopter's simulator are in RcFailsafeSitlTest and
// custom/tools/sitl/sc_rc_*.py.

#include <QTest>

#include "UnitTest.h"
#include "core/RcFailsafeFlow.h"
#include "controllers/RcFailsafeController.h"

using namespace RcFailsafe;

namespace {

Inputs flying(qint64 t, bool rcHealthy = true, const QString &mode = QStringLiteral("Loiter"))
{
    Inputs in;
    in.nowMs = t;
    in.linkUp = true;
    in.armed = true;
    in.rcKnown = true;
    in.rcHealthy = rcHealthy;
    in.mode = mode;
    in.gpsGood = true;
    in.throttle = 0.5;
    in.climbMs = 0.0;
    return in;
}

/// Flying with an unreliable GPS (RC still lost; the GCS controls).
Inputs badGps(qint64 t, const QString &mode = QStringLiteral("Loiter"))
{
    Inputs in = flying(t, false, mode);
    in.gpsGood = false;
    in.gpsWhy = QStringLiteral("too few satellites");
    return in;
}

/// While the GCS flies: the remote is back and its pilot flipped a switch.
Inputs remoteBack(qint64 t, const QString &mode = QStringLiteral("Loiter"))
{
    Inputs in = flying(t, true, mode);
    in.remoteMoved = true;
    return in;
}

bool has(const QList<Command> &cmds, Command::Kind k, const QString &text = QString())
{
    for (const auto &c : cmds)
        if (c.kind == k && (text.isNull() || c.text == text))
            return true;
    return false;
}

QString logDetail(const QList<Command> &cmds, const QString &event)
{
    for (const auto &c : cmds)
        if (c.kind == Command::Kind::Log && c.text == event)
            return c.detail;
    return QString();
}

/// RC lost in flight, the copter's RTL under way.
Flow lostFlow()
{
    Flow f;
    f.update(flying(1000));
    f.update(flying(1200, false, QStringLiteral("RTL")));
    return f;
}

/// The stick check passes: a fresh reading of the remote's throttle, centred
/// (52 %, so it differs from the GCS's own 50 % and counts at once).
QList<Command> passCheck(Flow &f, qint64 t)
{
    QList<Command> out = f.checkSticks();
    Inputs in = flying(t, true);
    in.throttle = 0.52;
    in.throttleAtMs = t;
    out << f.update(in);
    return out;
}

/// The same through the controller.
void passCheck(RcFailsafeController &c, qint64 t)
{
    c.checkSticks();
    Inputs in = flying(t, true);
    in.throttle = 0.52;
    in.throttleAtMs = t;
    c.feedForTest(in);
}

/// Flying from the GCS in Loiter, RC still lost.
Flow gcsFlow()
{
    Flow f = lostFlow();
    f.takeControl(false);
    f.update(flying(1400, false, QStringLiteral("Loiter")));    // our own mode change
    return f;
}

/// GCS mode, the remote healthy.
Inputs gcsMode(qint64 t, bool armed, bool landed, const QString &mode = QStringLiteral("Loiter"))
{
    Inputs in = flying(t, true, mode);
    in.armed = armed;
    in.landed = landed;
    in.gcsMode = true;
    return in;
}

/// Armed on the ground in GCS mode, the GCS on the controls.
Flow padFlow()
{
    Flow f;
    f.update(gcsMode(1000, false, true));
    f.update(gcsMode(1200, true, true));
    f.update(gcsMode(1400, true, true));
    return f;
}

/// Flying the whole flight from the GCS.
Flow gcsFlight()
{
    Flow f = padFlow();
    f.takeOff(5);
    f.update(gcsMode(3000, true, false));
    return f;
}

} // namespace

class RcFailsafeFlowTest : public UnitTest
{
    Q_OBJECT

private slots:
    void testRcLostAsksAndNeverTakesControlAlone();
    void testMissionContinueOfferedAfterAutoLoss();
    void testLandHere();
    void testLandAtAPoint();
    void testLandAtRefusedAndStopped();
    void testLandingWhileGcsFlies();
    void testFailsafeModeBackAfterTheGcsChangedIt();
    void testLandingWaitsOutTheModeRetries();
    void testLandingIgnoresAStaleLink();
    void testGoToSentAgainWhenNotMoving();
    void testLandingMessagesStayOutOfTheBanner();
    void testMissionContinueNotOfferedOutsideAMission();
    void testNoAskOnTheGround();
    void testNoAskWithoutRcEverSeen();
    void testLetFailsafeContinueKeepsTheBanner();
    void testTakeControlLoiterOrLimited();
    void testOwnModeChangeIsNotAHandover();
    void testRcBackAsksAndTheGcsKeepsControl();
    void testHandOverNeedsTheWaiverName();
    void testHandOverReleasesTheSticks();
    void testModeSwitchIsARequestNotAHandover();
    void testCopterModeChangeIsANotice();
    void testWatchTakesBackOnLowThrottle();
    void testWatchTakesBackWhenDropping();
    void testWatchTakesBackWhenRcGoesAgain();
    void testWatchEndsWithTheRemoteInControl();
    void testGcsLinkLostStopsAndAsks();
    void testRcBackDuringTheFailsafe();
    void testRcGoesAgainBeforeTheHandOver();
    void testDisarmEndsItAll();
    void testGiveBackToTheFailsafe();
    void testControllerSendsOnlyAfterConfirm();
    void testControllerLogsEveryStep();
    void testSticksOnlyWhileFlyingFromTheGcs();
    void testSticksToManualControl();
    void testReversedChannelIsFlipped();
    void testClickIsOneStep();
    void testHoldFliesOnAfterTheStep();
    void testClicksAddUp();
    void testStepEndsWithTheGcsOrTheLink();
    void testStepEveryDirection();
    void testStrengthIsBounded();
    void testStaleSticksCountAsLetGo();
    void testSticksStartAndEndNeutral();
    // limited mode
    void testBadGpsSwitchesToLimitedMode();
    void testLoiterOnlyAfterTheGpsStaysGood();
    void testPilotChoiceHoldsUntilTheGpsChanges();
    void testLoiterRefusedWithABadGps();
    void testLimitedModeIsThePilotsChoice();
    void testLimitedModeChangedInFlight();
    void testStabilizeKeepsTheThrottleNearHover();
    void testLimitedModeSavedPerAircraft();
    void testGcsFlightWaitsForLoiter();
    void testGcsFlightNotStarted();
    void testGcsFlightTakeOff();
    void testGcsFlightGpsLostOnTheGround();
    void testNoStabilizeWhileLanded();
    void testGcsFlightLinkLost();
    void testGcsFlightHandover();
    void testGcsFlightSettings();
    void testPadDeadUntilTakeOff();
    void testNoAutoSwitchWhileTheCopterOrPilotDecides();
    void testNoAutoSwitchUnlessFlyingFromTheGcs();
    void testControllerGpsAutoMode();
    // the stick check
    void testStickCheckReleasesOnlyTheThrottleUntilAReading();
    void testStickCheckLowThrottleBlocksTheHandOver();
    void testStickCheckWaitsTheRoundTripForAnEqualReading();
    void testStickCheckNoReading();
    void testStickCheckEndsWhenDropping();
    void testStickCheckGoesStale();
    void testNewRequestOrKeepControlVoidsTheCheck();
    void testStickCheckOnlyWhenAsked();
    void testControllerPeeksAndLogs();
    // the link
    void testLinkMeterRoundTrip();
    void testLinkMeterLoss();
    void testLinkQualityLoggedOnlyWhileInvolved();
    void testStaleLinkEndsTheStickCheck();
    void testMeasuredRoundTripUsedByTheCheck();
    void testControllerStaleLinkReleasesTheSticks();
    void testControllerLinkFigures();
    void testCompassPoint();
    // after the GCS stops; lost mode requests
    void testGiveBackIsNotRcBack();
    void testGiveBackThenTheRemoteReallyIsBack();
    void testGcsLinkLostIsNotRcBack();
    void testModeSwitchSeenAfterTheModeChange();
    void testLostModeRequestIsRepeated();
    void testModeRequestNotRepeatedOverSomeoneElse();
    void testModeRequestGivesUp();
    // edge cases
    void testClimbSignFromTheBridge();
    void testCheckIgnoresTheGcssOwnRecentThrottle();
    void testNoticeLoiterNeedsAGoodGps();
    void testSwitchLeftAwayIsNotANewRequest();
    void testFastRcChannelsOnlyForTheHandOver();
};

void RcFailsafeFlowTest::testRcLostAsksAndNeverTakesControlAlone()
{
    Flow f;
    QVERIFY(f.update(flying(1000)).isEmpty());
    const auto cmds = f.update(flying(1200, false, QStringLiteral("RTL")));
    QCOMPARE(f.state(), State::RcLost);
    QVERIFY(f.askOpen());
    QVERIFY(has(cmds, Command::Kind::Log, QStringLiteral("rc_lost")));
    QVERIFY(!has(cmds, Command::Kind::StartSending));
    QVERIFY(!has(cmds, Command::Kind::SetMode));
    // No answer for a long time: still only asking; nothing sent, no mode set.
    for (int i = 1; i <= 300; ++i) {
        const auto c = f.update(flying(1200 + i * 200, false, QStringLiteral("RTL")));
        QVERIFY(!has(c, Command::Kind::StartSending));
        QVERIFY(!has(c, Command::Kind::SetMode));
    }
    QCOMPARE(f.state(), State::RcLost);
}

// RC lost during a mission (Auto): the copter's failsafe already shows RTL;
// "Continue the mission" is offered, goes back to Auto, closes the dialog and
// keeps the banner (still RcLost: the GCS can fly). A good GPS is needed.
namespace {
/// Flying at a position (RC healthy, good GPS).
Inputs at(qint64 t, const QString &mode, double lat, double lon, double speed = 0.0, bool rc = true)
{
    Inputs in = flying(t, rc, mode);
    in.lat = lat;
    in.lon = lon;
    in.groundSpeedMs = speed;
    return in;
}
constexpr double kLat = 9.0481706, kLon = 38.8186616;
constexpr double kPerM = 1.0 / 111320.0;      // degrees of latitude per metre
}

// "Land here": LAND at once, from any mode in flight; landed = done, said so.
void RcFailsafeFlowTest::testLandHere()
{
    Flow f;
    QVERIFY(f.landHere().isEmpty());                     // not flying: nothing
    f.update(at(1000, QStringLiteral("Loiter"), kLat, kLon));
    auto cmds = f.landHere();
    QVERIFY(has(cmds, Command::Kind::SetMode, QStringLiteral("Land")));
    QVERIFY(has(cmds, Command::Kind::Log, QStringLiteral("gcs_land")));
    QCOMPARE(f.landing(), Landing::Landing);
    QCOMPARE(f.state(), State::Normal);                  // no failsafe involved
    f.update(at(1500, QStringLiteral("Land"), kLat, kLon));
    QCOMPARE(f.landing(), Landing::Landing);
    Inputs down = at(30000, QStringLiteral("Land"), kLat, kLon);
    down.armed = false;
    cmds = f.update(down);
    QVERIFY(has(cmds, Command::Kind::Log, QStringLiteral("gcs_land_done")));
    QCOMPARE(f.landing(), Landing::None);
    QCOMPARE(f.landMessage(), QStringLiteral("Landed."));
}

// "Land at a point": Guided first; the point is sent once Guided is reached
// (not before), LAND on arrival (close and slow), not while still moving.
void RcFailsafeFlowTest::testLandAtAPoint()
{
    Flow f;
    f.update(at(1000, QStringLiteral("Loiter"), kLat, kLon));
    QVERIFY(f.canLandAt());
    const double tLat = kLat + 200 * kPerM;              // 200 m north
    auto cmds = f.landAt(tLat, kLon);
    QVERIFY(has(cmds, Command::Kind::SetMode, QStringLiteral("Guided")));
    QVERIFY(!has(cmds, Command::Kind::GoTo));
    QCOMPARE(f.landing(), Landing::GoingTo);
    QVERIFY(qAbs(f.landDistanceM() - 200.0) < 1.0);
    cmds = f.update(at(1200, QStringLiteral("Loiter"), kLat, kLon));   // not Guided yet
    QVERIFY(!has(cmds, Command::Kind::GoTo));
    cmds = f.update(at(1500, QStringLiteral("Guided"), kLat, kLon));
    QVERIFY(has(cmds, Command::Kind::GoTo));
    for (const auto &c : cmds)
        if (c.kind == Command::Kind::GoTo) {
            QCOMPARE(c.lat, tLat);
            QCOMPARE(c.lon, kLon);
        }
    cmds = f.update(at(1700, QStringLiteral("Guided"), kLat + 10 * kPerM, kLon, 8.0));
    QVERIFY(!has(cmds, Command::Kind::GoTo));            // sent once
    QVERIFY(qAbs(f.landDistanceM() - 190.0) < 1.0);
    // There, but still moving: not yet.
    cmds = f.update(at(30000, QStringLiteral("Guided"), tLat - 1 * kPerM, kLon, 2.0));
    QVERIFY(!has(cmds, Command::Kind::SetMode));
    // There and still: LAND.
    cmds = f.update(at(31000, QStringLiteral("Guided"), tLat - 1 * kPerM, kLon, 0.2));
    QVERIFY(has(cmds, Command::Kind::SetMode, QStringLiteral("Land")));
    QCOMPARE(f.landing(), Landing::Landing);
    f.update(at(31500, QStringLiteral("Land"), tLat, kLon));
    QCOMPARE(f.landing(), Landing::Landing);
}

void RcFailsafeFlowTest::testLandAtRefusedAndStopped()
{
    // Too far, bad GPS, position unknown: refused.
    Flow f;
    f.update(at(1000, QStringLiteral("Loiter"), kLat, kLon));
    QVERIFY(f.landAt(kLat + 1200 * kPerM, kLon).isEmpty());
    Inputs bad = at(1100, QStringLiteral("Loiter"), kLat, kLon);
    bad.gpsGood = false;
    f.update(bad);
    QVERIFY(!f.canLandAt());
    QVERIFY(f.landAt(kLat + 100 * kPerM, kLon).isEmpty());
    QVERIFY(!f.landHere().isEmpty());                    // Land here needs no GPS
    Flow u;
    u.update(flying(1000));                              // no position
    QVERIFY(!u.canLandAt());

    // Another mode on the way (the pilot's switch, a failsafe): stopped, said why.
    Flow g;
    g.update(at(1000, QStringLiteral("Loiter"), kLat, kLon));
    g.landAt(kLat + 100 * kPerM, kLon);
    g.update(at(1300, QStringLiteral("Guided"), kLat, kLon));
    auto cmds = g.update(at(5000, QStringLiteral("RTL"), kLat + 30 * kPerM, kLon, 5.0));
    QVERIFY(has(cmds, Command::Kind::Log, QStringLiteral("gcs_land_stopped")));
    QCOMPARE(g.landing(), Landing::None);
    QVERIFY(g.landMessage().contains(QStringLiteral("RTL")));
    QVERIFY(!has(cmds, Command::Kind::SetMode));         // the pilot's mode is left alone

    // Guided never reached: given up after kLandModeWaitMs.
    Flow h;
    h.update(at(1000, QStringLiteral("Loiter"), kLat, kLon));
    h.landAt(kLat + 100 * kPerM, kLon);
    h.update(at(1000 + kLandModeWaitMs - 100, QStringLiteral("Loiter"), kLat, kLon));
    QCOMPARE(h.landing(), Landing::GoingTo);
    h.update(at(1000 + kLandModeWaitMs + 100, QStringLiteral("Loiter"), kLat, kLon));
    QCOMPARE(h.landing(), Landing::None);
    QVERIFY(h.landMessage().contains(QStringLiteral("Guided")));

    // Cancel: hold in Loiter (AltHold without a good GPS).
    Flow k;
    k.update(at(1000, QStringLiteral("Loiter"), kLat, kLon));
    k.landHere();
    cmds = k.cancelLanding();
    QVERIFY(has(cmds, Command::Kind::SetMode, QStringLiteral("Loiter")));
    QCOMPARE(k.landing(), Landing::None);
    QVERIFY(k.cancelLanding().isEmpty());
    Inputs kb = at(1200, QStringLiteral("Land"), kLat, kLon);
    kb.gpsGood = false;
    k.update(kb);
    k.landHere();
    QVERIFY(has(k.cancelLanding(), Command::Kind::SetMode, QStringLiteral("Altitude Hold")));
}

// While the GCS flies: Guided and Land are the GCS's own requests (no "the
// copter chose" notice), the controls keep being sent, and landing ends the
// failsafe with "Landed.".
void RcFailsafeFlowTest::testLandingWhileGcsFlies()
{
    Flow f = gcsFlow();
    Inputs in = at(1600, QStringLiteral("Loiter"), kLat, kLon, 0.0, false);
    f.update(in);
    auto cmds = f.landAt(kLat + 50 * kPerM, kLon);
    QVERIFY(!has(cmds, Command::Kind::StopSending));
    in = at(1900, QStringLiteral("Guided"), kLat, kLon, 0.0, false);
    cmds = f.update(in);
    QVERIFY(has(cmds, Command::Kind::GoTo));
    QVERIFY(f.droneModeNotice().isEmpty());
    in = at(20000, QStringLiteral("Guided"), kLat + 50 * kPerM, kLon, 0.1, false);
    cmds = f.update(in);
    QVERIFY(has(cmds, Command::Kind::SetMode, QStringLiteral("Land")));
    in = at(20400, QStringLiteral("Land"), kLat + 50 * kPerM, kLon, 0.0, false);
    f.update(in);
    QVERIFY(f.droneModeNotice().isEmpty());
    QCOMPARE(f.state(), State::GcsFlying);               // still sending: no RC failsafe again
    in.nowMs = 40000;
    in.armed = false;
    cmds = f.update(in);
    QVERIFY(has(cmds, Command::Kind::StopSending));
    QCOMPARE(f.state(), State::Normal);
    QCOMPARE(f.landMessage(), QStringLiteral("Landed."));
}

void RcFailsafeFlowTest::testMissionContinueOfferedAfterAutoLoss()
{
    Flow f;
    f.update(flying(1000, true, QStringLiteral("Auto")));
    // The failsafe's RTL and the lost RC in the same sample.
    auto cmds = f.update(flying(1200, false, QStringLiteral("RTL")));
    QCOMPARE(f.state(), State::RcLost);
    QCOMPARE(f.lostFromMode(), QStringLiteral("Auto"));
    QVERIFY(f.missionOffered());
    QCOMPARE(logDetail(cmds, QStringLiteral("rc_lost")), QStringLiteral("mode RTL (was Auto)"));

    // The RTL shown a sample before the RC bit (HEARTBEAT before SYS_STATUS).
    Flow g;
    g.update(flying(1000, true, QStringLiteral("Auto")));
    g.update(flying(1100, true, QStringLiteral("RTL")));
    g.update(flying(1300, false, QStringLiteral("RTL")));
    QVERIFY(g.missionOffered());

    // Bad GPS: not possible (Auto needs it).
    Inputs bad = flying(1400, false, QStringLiteral("RTL"));
    bad.gpsGood = false;
    f.update(bad);
    QVERIFY(f.continueMission().isEmpty());
    QVERIFY(f.askOpen());

    f.update(flying(1600, false, QStringLiteral("RTL")));
    cmds = f.continueMission();
    QVERIFY(has(cmds, Command::Kind::SetMode, QStringLiteral("Auto")));
    QVERIFY(has(cmds, Command::Kind::Log, QStringLiteral("rc_mission_continues")));
    QVERIFY(!has(cmds, Command::Kind::StartSending));
    QVERIFY(!f.askOpen());
    QCOMPARE(f.state(), State::RcLost);             // the banner stays: the GCS can still fly
    f.update(flying(1800, false, QStringLiteral("Auto")));
    QVERIFY(!f.missionOffered());                    // in Auto: nothing to offer
    // The banner's "Fly from the GCS" still works.
    f.reopenAsk();
    QVERIFY(f.askOpen());
    QVERIFY(has(f.takeControl(false), Command::Kind::StartSending));
    QVERIFY(!f.missionOffered());

    // A later loss of the copter's failsafe mode (RTL -> Land) does not
    // change what was flown; a new flight forgets it.
    f.reset();
    QVERIFY(f.lostFromMode().isEmpty());
}

void RcFailsafeFlowTest::testMissionContinueNotOfferedOutsideAMission()
{
    // Lost in Loiter: no mission to continue.
    Flow f = lostFlow();
    QCOMPARE(f.lostFromMode(), QStringLiteral("Loiter"));
    QVERIFY(!f.missionOffered());
    QVERIFY(f.continueMission().isEmpty());

    // Auto long ago, then RTL chosen by the pilot, then the RC lost: RTL was flown.
    Flow g;
    g.update(flying(1000, true, QStringLiteral("Auto")));
    g.update(flying(2000, true, QStringLiteral("RTL")));
    g.update(flying(9000, false, QStringLiteral("RTL")));
    QCOMPARE(g.lostFromMode(), QStringLiteral("RTL"));
    QVERIFY(!g.missionOffered());

    // FS_OPTIONS "continue in Auto": the copter stays in Auto: nothing to offer.
    Flow h;
    h.update(flying(1000, true, QStringLiteral("Auto")));
    h.update(flying(1200, false, QStringLiteral("Auto")));
    QCOMPARE(h.state(), State::RcLost);
    QVERIFY(!h.missionOffered());
}

void RcFailsafeFlowTest::testNoAskOnTheGround()
{
    Flow f;
    Inputs in = flying(1000);
    in.armed = false;
    f.update(in);
    in.nowMs = 1200;
    in.rcHealthy = false;
    QVERIFY(f.update(in).isEmpty());
    QCOMPARE(f.state(), State::Normal);
}

void RcFailsafeFlowTest::testNoAskWithoutRcEverSeen()
{
    // Flown without a remote (or SYS_STATUS never said healthy): nothing was lost.
    Flow f;
    f.update(flying(1000, false));
    f.update(flying(1200, false));
    QCOMPARE(f.state(), State::Normal);
}

void RcFailsafeFlowTest::testLetFailsafeContinueKeepsTheBanner()
{
    Flow f = lostFlow();
    QVERIFY(has(f.letFailsafeContinue(), Command::Kind::Log, QStringLiteral("rc_failsafe_continues")));
    QCOMPARE(f.state(), State::RcLost);
    QVERIFY(!f.askOpen());
    f.reopenAsk();
    QVERIFY(f.askOpen());
}

void RcFailsafeFlowTest::testTakeControlLoiterOrLimited()
{
    Flow a = lostFlow();
    auto cmds = a.takeControl(false);
    QCOMPARE(a.state(), State::GcsFlying);
    QVERIFY(has(cmds, Command::Kind::StartSending));
    QVERIFY(has(cmds, Command::Kind::SetMode, kLoiter));
    QVERIFY(!a.limited());

    Flow b = lostFlow();
    cmds = b.takeControl(true);
    QVERIFY(has(cmds, Command::Kind::SetMode, kAltHold));
    QVERIFY(b.limited());

    // Not asked: refused.
    Flow c;
    QVERIFY(c.takeControl(false).isEmpty());
    QCOMPARE(c.state(), State::Normal);
}

void RcFailsafeFlowTest::testOwnModeChangeIsNotAHandover()
{
    Flow f = gcsFlow();
    QCOMPARE(f.handover(), HandoverReason::None);
    QVERIFY(f.droneModeNotice().isEmpty());
}

void RcFailsafeFlowTest::testRcBackAsksAndTheGcsKeepsControl()
{
    Flow f = gcsFlow();
    const auto cmds = f.update(remoteBack(2000));
    QCOMPARE(f.state(), State::GcsFlying);
    QCOMPARE(f.handover(), HandoverReason::RcBack);
    QVERIFY(!has(cmds, Command::Kind::StopSending));
    QVERIFY(!has(cmds, Command::Kind::Release));
    // Keep control: the dialog closes, still flying from the GCS.
    QVERIFY(has(f.keepControl(), Command::Kind::Log, QStringLiteral("rc_gcs_keeps_control")));
    QCOMPARE(f.handover(), HandoverReason::None);
    QCOMPARE(f.state(), State::GcsFlying);
}

void RcFailsafeFlowTest::testHandOverNeedsTheWaiverName()
{
    Flow f = gcsFlow();
    f.update(remoteBack(2000));
    passCheck(f, 2100);
    QVERIFY(f.handOver(QString()).isEmpty());
    QVERIFY(f.handOver(QStringLiteral("   ")).isEmpty());
    QCOMPARE(f.state(), State::GcsFlying);
}

void RcFailsafeFlowTest::testHandOverReleasesTheSticks()
{
    Flow f = gcsFlow();
    f.update(remoteBack(2000));
    passCheck(f, 2100);
    const auto cmds = f.handOver(QStringLiteral("Abebe"));
    QCOMPARE(f.state(), State::Watch);
    QVERIFY(has(cmds, Command::Kind::StopSending));
    QVERIFY(has(cmds, Command::Kind::Release));
    QVERIFY2(logDetail(cmds, QStringLiteral("rc_handover")).contains(QStringLiteral("waiver by Abebe")),
             qPrintable(logDetail(cmds, QStringLiteral("rc_handover"))));
}

void RcFailsafeFlowTest::testModeSwitchIsARequestNotAHandover()
{
    Flow f = gcsFlow();
    f.update(remoteBack(2000));          // RC back
    f.keepControl();
    // The remote's switch flipped to RTL: a mode change the GCS did not ask for,
    // with the mode channel moving.
    Inputs sw = flying(2400, true, QStringLiteral("RTL"));
    sw.modeSwitchMoved = true;
    const auto cmds = f.update(sw);
    QCOMPARE(f.state(), State::GcsFlying);
    QCOMPARE(f.handover(), HandoverReason::ModeSwitch);
    QCOMPARE(f.handoverMode(), QStringLiteral("RTL"));
    QVERIFY(!has(cmds, Command::Kind::StopSending));     // the GCS keeps the sticks
    // Keep GCS control: back to Loiter.
    QVERIFY(has(f.keepControl(), Command::Kind::SetMode, kLoiter));
}

void RcFailsafeFlowTest::testCopterModeChangeIsANotice()
{
    // GPS lost: the copter's EKF failsafe lands it (FS_EKF_ACTION = 1). RC
    // reads healthy (the GCS controls) but no switch moved: the copter's own.
    Flow f = gcsFlow();
    f.update(flying(2000, true, QStringLiteral("Land")));
    QCOMPARE(f.handover(), HandoverReason::None);
    QCOMPARE(f.droneModeNotice(), QStringLiteral("Land"));
    const auto cmds = f.answerDroneMode(true, true);
    QVERIFY(has(cmds, Command::Kind::SetMode, kAltHold));
    QVERIFY(f.limited());
    QVERIFY(f.droneModeNotice().isEmpty());
    // "Let it": no mode change.
    Flow g = gcsFlow();
    g.update(flying(2000, false, QStringLiteral("Land")));
    QVERIFY(!has(g.answerDroneMode(false, false), Command::Kind::SetMode));
}

void RcFailsafeFlowTest::testWatchTakesBackOnLowThrottle()
{
    Flow f = gcsFlow();
    f.update(remoteBack(2000));
    passCheck(f, 2100);
    f.handOver(QStringLiteral("Abebe"));
    Inputs in = flying(2200, true);
    in.throttle = 0.05;                                   // the remote's throttle left at the bottom
    const auto cmds = f.update(in);
    QCOMPARE(f.state(), State::GcsFlying);
    QVERIFY(has(cmds, Command::Kind::StartSending));
    QVERIFY(has(cmds, Command::Kind::SetMode, kLoiter));
    QVERIFY(f.message().contains(QStringLiteral("throttle")));
    // The remote is still connected: the hand-over is offered again.
    QCOMPARE(f.handover(), HandoverReason::RcBack);
    QCOMPARE(f.stickCheck(), StickCheck::None);           // the old check no longer counts
    QVERIFY(f.handOver(QStringLiteral("Abebe")).isEmpty());
    passCheck(f, 2400);
    QVERIFY(!f.handOver(QStringLiteral("Abebe")).isEmpty());
}

void RcFailsafeFlowTest::testWatchTakesBackWhenDropping()
{
    Flow f = gcsFlow();
    f.update(remoteBack(2000));
    passCheck(f, 2100);
    f.handOver(QStringLiteral("Abebe"));
    Inputs in = flying(2600, true);
    in.climbMs = -2.5;
    QVERIFY(has(f.update(in), Command::Kind::StartSending));
    QCOMPARE(f.state(), State::GcsFlying);
}

void RcFailsafeFlowTest::testWatchTakesBackWhenRcGoesAgain()
{
    Flow f = gcsFlow();
    f.update(remoteBack(2000));
    passCheck(f, 2100);
    f.handOver(QStringLiteral("Abebe"));
    QVERIFY(has(f.update(flying(2400, false)), Command::Kind::StartSending));
    QCOMPARE(f.state(), State::GcsFlying);
    QCOMPARE(f.handover(), HandoverReason::None);    // the remote is gone: nothing to hand to
}

void RcFailsafeFlowTest::testWatchEndsWithTheRemoteInControl()
{
    Flow f = gcsFlow();
    f.update(remoteBack(2000));
    passCheck(f, 2100);
    f.handOver(QStringLiteral("Abebe"));
    f.update(flying(3000, true));
    QCOMPARE(f.state(), State::Watch);
    QVERIFY(f.watchLeftMs(3000) > 0);
    const auto cmds = f.update(flying(2100 + kWatchMs + 1, true));
    QCOMPARE(f.state(), State::Normal);
    QVERIFY(has(cmds, Command::Kind::Log, QStringLiteral("rc_handover_done")));
    QVERIFY(!f.message().isEmpty());
}

void RcFailsafeFlowTest::testGcsLinkLostStopsAndAsks()
{
    Flow f = gcsFlow();
    Inputs in = flying(2000, false);
    in.linkUp = false;
    const auto cmds = f.update(in);
    QVERIFY(has(cmds, Command::Kind::StopSending));
    QCOMPARE(f.state(), State::RcLost);
    QCOMPARE(f.lostReason(), LostReason::GcsLink);
    QVERIFY(f.askOpen());
    // Link back, RC still lost: still asking (the copter flies its failsafe).
    f.update(flying(9000, false, QStringLiteral("RTL")));
    QCOMPARE(f.state(), State::RcLost);
    QVERIFY(has(f.takeControl(false), Command::Kind::StartSending));
}

void RcFailsafeFlowTest::testRcBackDuringTheFailsafe()
{
    Flow f = lostFlow();
    f.letFailsafeContinue();
    QVERIFY(has(f.update(flying(3000, true, QStringLiteral("RTL"))), Command::Kind::Log, QStringLiteral("rc_restored")));
    QCOMPARE(f.state(), State::Normal);
    QVERIFY(!f.message().isEmpty());
}

void RcFailsafeFlowTest::testRcGoesAgainBeforeTheHandOver()
{
    // While the GCS flies, ArduPilot reports RC "healthy" (its failsafe
    // cleared on the GCS controls) even with the remote still gone: that
    // alone must not offer the hand-over.
    Flow f = gcsFlow();
    f.update(flying(2000, true));
    QCOMPARE(f.handover(), HandoverReason::None);
    QVERIFY(f.handOver(QStringLiteral("Abebe")).isEmpty());
    // A switch on the remote moves: now it is back.
    f.update(remoteBack(2200));
    QCOMPARE(f.handover(), HandoverReason::RcBack);
    // Kept control: not asked again for the same return...
    f.keepControl();
    f.update(remoteBack(2400));
    QCOMPARE(f.handover(), HandoverReason::None);
    // ...but the mode switch still asks.
    Inputs sw = flying(2600, true, QStringLiteral("RTL"));
    sw.modeSwitchMoved = true;
    f.update(sw);
    QCOMPARE(f.handover(), HandoverReason::ModeSwitch);
}

void RcFailsafeFlowTest::testDisarmEndsItAll()
{
    Flow f = gcsFlow();
    Inputs in = flying(5000, false, QStringLiteral("Land"));
    in.armed = false;
    const auto cmds = f.update(in);
    QVERIFY(has(cmds, Command::Kind::StopSending));
    QCOMPARE(f.state(), State::Normal);
}

void RcFailsafeFlowTest::testGiveBackToTheFailsafe()
{
    Flow f = gcsFlow();
    const auto cmds = f.giveBackToFailsafe();
    QVERIFY(has(cmds, Command::Kind::StopSending));
    QVERIFY(has(cmds, Command::Kind::Release));
    QCOMPARE(f.state(), State::RcLost);
    QVERIFY(!f.askOpen());
}

void RcFailsafeFlowTest::testControllerSendsOnlyAfterConfirm()
{
    RcFailsafeController c;
    c.feedForTest(flying(1000));
    c.feedForTest(flying(1200, false, QStringLiteral("RTL")));
    QCOMPARE(c.state(), QStringLiteral("rcLost"));
    QVERIFY(c.askOpen());
    QVERIFY(!c.sendingForTest());
    c.letFailsafeContinue();
    QVERIFY(!c.sendingForTest());
    c.reopenAsk();
    c.takeControl(false);
    QCOMPARE(c.state(), QStringLiteral("gcsFlying"));
    QVERIFY(c.sendingForTest());
    QVERIFY(c.actionsForTest().contains(QStringLiteral("mode:Loiter")));
    c.feedForTest(remoteBack(1400));
    QCOMPARE(c.handover(), QStringLiteral("rcBack"));
    c.handOver(QStringLiteral("Abebe"));
    QCOMPARE(c.state(), QStringLiteral("gcsFlying"));     // not without the stick check
    passCheck(c, 1500);
    c.handOver(QStringLiteral("Abebe"));
    QCOMPARE(c.state(), QStringLiteral("watch"));
    QVERIFY(!c.sendingForTest());
    QVERIFY(c.actionsForTest().contains(QStringLiteral("release")));
}

void RcFailsafeFlowTest::testControllerLogsEveryStep()
{
    RcFailsafeController c;
    QStringList events;
    c.setEventSink([&events](const QString &e, const QString &) { events << e; });
    c.feedForTest(flying(1000));
    c.feedForTest(flying(1200, false, QStringLiteral("RTL")));
    c.takeControl(false);
    c.feedForTest(remoteBack(1400));
    passCheck(c, 1500);
    c.handOver(QStringLiteral("Abebe"));
    c.feedForTest(flying(1500 + kWatchMs + 1, true, QStringLiteral("Loiter")));
    QCOMPARE(events, (QStringList{QStringLiteral("rc_lost"), QStringLiteral("rc_gcs_control"),
                                  QStringLiteral("rc_back"), QStringLiteral("rc_stick_check"),
                                  QStringLiteral("rc_stick_check_result"), QStringLiteral("rc_handover"),
                                  QStringLiteral("rc_handover_done")}));
}

namespace {
/// A controller flying from the GCS (RC lost, confirmed), no vehicle.
void flyFromGcs(RcFailsafeController &c)
{
    c.setReversedForTest(false, false, false, false);
    c.feedForTest(flying(1000));
    c.feedForTest(flying(1200, false, QStringLiteral("RTL")));
    c.takeControl(false);
}
}

void RcFailsafeFlowTest::testSticksOnlyWhileFlyingFromTheGcs()
{
    RcFailsafeController c;
    c.setReversedForTest(false, false, false, false);
    c.setSticks(1, 1, 1, 1);
    QCOMPARE(c.pitch(), 0.0);                 // not flying from the GCS: ignored
    const auto m = c.manualNow();
    QCOMPARE(m.x, 0); QCOMPARE(m.y, 0); QCOMPARE(m.r, 0); QCOMPARE(m.z, 500);
}

namespace {
/// Past any click's step: what follows is what is held.
void pastSteps(RcFailsafeController &c)
{
    for (int i = 0; i < 40; ++i)
        c.stepTickForTest();
}
}

void RcFailsafeFlowTest::testSticksToManualControl()
{
    // Held past the step: the Speed slider's strength.
    RcFailsafeController c;
    flyFromGcs(c);
    QCOMPARE(c.strength(), 0.5);
    c.setSticks(1, 0, 0, 0); pastSteps(c);
    QCOMPARE(c.manualNow().x, 500);            // forward, half strength
    c.setSticks(0, -1, 0, 0); pastSteps(c);
    QCOMPARE(c.manualNow().y, -500);           // left
    c.setSticks(0, 0, 1, 0); pastSteps(c);
    QCOMPARE(c.manualNow().r, 500);            // turn right
    c.setSticks(0, 0, 0, 1); pastSteps(c);
    QCOMPARE(c.manualNow().z, 750);            // climb
    c.setSticks(0, 0, 0, -1); pastSteps(c);
    QCOMPARE(c.manualNow().z, 250);            // descend
    c.setSticks(0, 0, 0, 0); pastSteps(c);
    const auto m = c.manualNow();
    QCOMPARE(m.x, 0); QCOMPARE(m.y, 0); QCOMPARE(m.r, 0); QCOMPARE(m.z, 500);   // let go: hold
    c.setStrength(1.0);
    c.setSticks(-1, 0, 0, 0); pastSteps(c);
    QCOMPARE(c.manualNow().x, -1000);
}

void RcFailsafeFlowTest::testClickIsOneStep()
{
    // A click (press and let go at once) pushes for exactly the step's
    // messages at the step's own strength, whatever the Speed slider says.
    RcFailsafeController c;
    flyFromGcs(c);
    c.setStrength(1.0);
    c.setSticks(0, 1, 0, 0);                   // right
    c.setSticks(0, 0, 0, 0);                   // let go at once
    for (int i = 0; i < RcFailsafeController::kStepMoveMsgs; ++i) {
        QCOMPARE(c.manualNow().y, qRound(1000 * RcFailsafeController::kStepStrength));
        c.stepTickForTest();
    }
    QCOMPARE(c.manualNow().y, 0);              // the step is over: the copter brakes and holds
    // Up and down: their own length; turning: its own strength and length.
    c.setSticks(0, 0, 0, 1); c.setSticks(0, 0, 0, 0);
    for (int i = 0; i < RcFailsafeController::kStepClimbMsgs; ++i) {
        QCOMPARE(c.manualNow().z, 750);
        c.stepTickForTest();
    }
    QCOMPARE(c.manualNow().z, 500);
    c.setSticks(0, 0, -1, 0); c.setSticks(0, 0, 0, 0);
    for (int i = 0; i < RcFailsafeController::kStepTurnMsgs; ++i) {
        QCOMPARE(c.manualNow().r, -qRound(1000 * RcFailsafeController::kStepTurnStrength));
        c.stepTickForTest();
    }
    QCOMPARE(c.manualNow().r, 0);
}

void RcFailsafeFlowTest::testHoldFliesOnAfterTheStep()
{
    RcFailsafeController c;
    flyFromGcs(c);
    c.setStrength(1.0);
    c.setSticks(1, 0, 0, 0);                   // held
    for (int i = 0; i < RcFailsafeController::kStepMoveMsgs; ++i)
        c.stepTickForTest();
    QCOMPARE(c.manualNow().x, 1000);           // past the step: the slider's full speed
    c.setSticks(0, 0, 0, 0);
    QCOMPARE(c.manualNow().x, 0);              // let go: stop
}

void RcFailsafeFlowTest::testClicksAddUp()
{
    RcFailsafeController c;
    flyFromGcs(c);
    const int n = RcFailsafeController::kStepMoveMsgs;
    // Two quick clicks the same way: two steps.
    c.setSticks(1, 0, 0, 0); c.setSticks(0, 0, 0, 0);
    c.stepTickForTest();
    c.setSticks(1, 0, 0, 0); c.setSticks(0, 0, 0, 0);
    int pushed = 1;
    while (c.manualNow().x != 0 && pushed < 100) { c.stepTickForTest(); ++pushed; }
    QCOMPARE(pushed, 2 * n);
    // Many clicks: at most kStepMaxQueued steps.
    for (int i = 0; i < 6; ++i) { c.setSticks(1, 0, 0, 0); c.setSticks(0, 0, 0, 0); }
    pushed = 0;
    while (c.manualNow().x != 0 && pushed < 100) { c.stepTickForTest(); ++pushed; }
    QCOMPARE(pushed, RcFailsafeController::kStepMaxQueued * n);
    // The other way replaces the step in progress.
    c.setSticks(1, 0, 0, 0); c.setSticks(0, 0, 0, 0);
    c.stepTickForTest();
    c.setSticks(-1, 0, 0, 0); c.setSticks(0, 0, 0, 0);
    QCOMPARE(c.manualNow().x, -500);
    pushed = 0;
    while (c.manualNow().x != 0 && pushed < 100) { c.stepTickForTest(); ++pushed; }
    QCOMPARE(pushed, n);
}

void RcFailsafeFlowTest::testStepEndsWithTheGcsOrTheLink()
{
    RcFailsafeController c;
    flyFromGcs(c);
    c.setSticks(1, 0, 0, 0); c.setSticks(0, 0, 0, 0);
    Inputs quiet = flying(1400, false);
    quiet.linkAgeMs = 1500;
    c.feedForTest(quiet);
    QCOMPARE(c.manualNow().x, 0);              // a stale link: neutral, step or not
    Inputs back = flying(1600, false);
    back.linkAgeMs = 50;
    c.feedForTest(back);
    c.setSticks(1, 0, 0, 0); c.setSticks(0, 0, 0, 0);
    c.giveBackToFailsafe();                    // the GCS stops: no step left over
    c.reopenAsk();
    c.takeControl(false);
    c.setSticks(0, 0, 0, 0);
    QCOMPARE(c.manualNow().x, 0);
}

void RcFailsafeFlowTest::testReversedChannelIsFlipped()
{
    // This aircraft: RC2_REVERSED = 1; ArduPilot applies it to MANUAL_CONTROL
    // too, so forward must be sent as negative x.
    RcFailsafeController c;
    flyFromGcs(c);
    c.setReversedForTest(true, false, false, false);
    QCOMPARE(c.reversed(), QStringList{QStringLiteral("pitch")});
    c.setSticks(1, 1, 0, 0);
    QCOMPARE(c.manualNow().x, -500);
    QCOMPARE(c.manualNow().y, 500);
    c.setReversedForTest(false, false, false, true);
    c.setSticks(0, 0, 0, 1);
    QCOMPARE(c.manualNow().z, 250);            // reversed throttle channel: up is a low value
}

void RcFailsafeFlowTest::testStrengthIsBounded()
{
    RcFailsafeController c;
    c.setStrength(5.0);
    QCOMPARE(c.strength(), 1.0);
    c.setStrength(0.0);
    QCOMPARE(c.strength(), 0.25);
}

void RcFailsafeFlowTest::testStaleSticksCountAsLetGo()
{
    RcFailsafeController c;
    qint64 t = 10000;
    c.setStickClockForTest([&t]() { return t; });
    flyFromGcs(c);
    c.setSticks(1, 0, 0, 0);
    t += RcFailsafeController::kStickStaleMs - 50;
    QCOMPARE(c.manualNow().x, 500);
    t += 100;                                  // no refresh: a key-release was lost
    QCOMPARE(c.manualNow().x, 0);
    QCOMPARE(c.manualNow().z, 500);
}

void RcFailsafeFlowTest::testSticksStartAndEndNeutral()
{
    RcFailsafeController c;
    flyFromGcs(c);
    c.setSticks(1, 0, 0, 0);
    c.feedForTest(remoteBack(1400));      // RC back
    passCheck(c, 1500);
    c.handOver(QStringLiteral("Abebe"));
    QCOMPARE(c.pitch(), 0.0);                  // stopped: neutral
    QCOMPARE(c.manualNow().x, 0);
    Inputs low = flying(1600, true, QStringLiteral("Loiter"));
    low.throttle = 0.05;
    c.feedForTest(low);                        // the watch takes control back
    QCOMPARE(c.state(), QStringLiteral("gcsFlying"));
    QCOMPARE(c.manualNow().x, 0);              // starts again from neutral, not the old stick
}

// ---- Limited mode

void RcFailsafeFlowTest::testBadGpsSwitchesToLimitedMode()
{
    Flow f = gcsFlow();
    const auto cmds = f.update(badGps(2000));
    QVERIFY(has(cmds, Command::Kind::SetMode, kAltHold));
    QVERIFY(logDetail(cmds, QStringLiteral("rc_gps_auto")).contains(QStringLiteral("too few satellites")));
    QVERIFY(f.limited());
    QCOMPARE(f.flyingMode(), kAltHold);
    QVERIFY(f.message().contains(QStringLiteral("AltHold")));
    // Our own mode change is not the copter's doing; nothing more is sent or logged.
    for (int i = 1; i <= 50; ++i) {
        const auto c = f.update(badGps(2000 + i * 200, kAltHold));
        QVERIFY(!has(c, Command::Kind::SetMode));
        QVERIFY(!has(c, Command::Kind::Log, QStringLiteral("rc_gps_auto")));
    }
    QVERIFY(f.droneModeNotice().isEmpty());
    QCOMPARE(f.state(), State::GcsFlying);
}

void RcFailsafeFlowTest::testLoiterOnlyAfterTheGpsStaysGood()
{
    Flow f = gcsFlow();
    f.update(badGps(2000));
    f.update(badGps(2200, kAltHold));
    // Good again, but not for long enough: still limited.
    auto cmds = f.update(flying(10000, false, kAltHold));
    QVERIFY(!has(cmds, Command::Kind::SetMode));
    cmds = f.update(flying(10000 + kGpsGoodForMs - 200, false, kAltHold));
    QVERIFY(!has(cmds, Command::Kind::SetMode));
    // A flicker restarts the wait.
    f.update(badGps(14800, kAltHold));
    cmds = f.update(flying(15000, false, kAltHold));
    cmds << f.update(flying(15000 + kGpsGoodForMs - 200, false, kAltHold));
    QVERIFY(!has(cmds, Command::Kind::SetMode));
    QVERIFY(f.limited());
    // Good for the whole time: Loiter.
    cmds = f.update(flying(15000 + kGpsGoodForMs, false, kAltHold));
    QVERIFY(has(cmds, Command::Kind::SetMode, kLoiter));
    QVERIFY(logDetail(cmds, QStringLiteral("rc_gps_auto")).contains(QStringLiteral("Loiter")));
    QVERIFY(!f.limited());
    QVERIFY(f.message().contains(QStringLiteral("Loiter")));
}

void RcFailsafeFlowTest::testPilotChoiceHoldsUntilTheGpsChanges()
{
    // Limited mode by hand with a good GPS: kept, not switched back.
    Flow f = gcsFlow();
    auto cmds = f.setLimited(true);
    QVERIFY(has(cmds, Command::Kind::SetMode, kAltHold));
    QCOMPARE(logDetail(cmds, QStringLiteral("rc_limited_on")), QStringLiteral("pilot's choice"));
    for (int i = 1; i <= 50; ++i)
        QVERIFY(!has(f.update(flying(2000 + i * 200, false, kAltHold)), Command::Kind::SetMode));
    QVERIFY(f.limited());
    // The GPS goes bad, then good again: from then on it is automatic.
    f.update(badGps(20000, kAltHold));
    f.update(flying(21000, false, kAltHold));
    cmds = f.update(flying(21000 + kGpsGoodForMs, false, kAltHold));
    QVERIFY(has(cmds, Command::Kind::SetMode, kLoiter));
    // The same from the RC-lost dialog: limited mode chosen with a good GPS holds.
    Flow g = lostFlow();
    g.takeControl(true);
    for (int i = 1; i <= 50; ++i)
        QVERIFY(!has(g.update(flying(1400 + i * 200, false, kAltHold)), Command::Kind::SetMode));
    QVERIFY(g.limited());
    // Loiter chosen with a bad GPS does not hold: it cannot fly.
    Flow h = lostFlow();
    h.update(badGps(1300, QStringLiteral("RTL")));
    h.takeControl(false);
    QVERIFY(has(h.update(badGps(1500, kLoiter)), Command::Kind::SetMode, kAltHold));
}

// AltHold unless Stabilize was saved for the aircraft or picked for this loss.
void RcFailsafeFlowTest::testLimitedModeIsThePilotsChoice()
{
    Flow f;
    QCOMPARE(f.limitedMode(), kAltHold);
    f.setSavedLimitedMode(kStabilize);
    f.update(flying(1000));
    f.update(flying(1200, false, QStringLiteral("RTL")));
    f.takeControl(false);
    const auto cmds = f.update(badGps(1400));
    QVERIFY(has(cmds, Command::Kind::SetMode, kStabilize));
    QVERIFY(f.message().contains(QStringLiteral("Stabilize")));
    QVERIFY(f.message().contains(QStringLiteral("neither its height")));

    // Picked in the RC-lost dialog: this loss only.
    Flow g = lostFlow();
    QVERIFY(g.useLimitedMode(kStabilize).isEmpty());
    QVERIFY(has(g.takeControl(true), Command::Kind::SetMode, kStabilize));
    g.reset();
    QCOMPARE(g.limitedMode(), kAltHold);

    // Anything unknown is AltHold.
    g.setSavedLimitedMode(QStringLiteral("Acro"));
    QCOMPARE(g.savedLimitedMode(), kAltHold);
}

void RcFailsafeFlowTest::testLimitedModeChangedInFlight()
{
    Flow f = gcsFlow();
    QVERIFY(f.useLimitedMode(kStabilize).isEmpty());       // in Loiter: only remembered
    QVERIFY(has(f.update(badGps(2000)), Command::Kind::SetMode, kStabilize));
    f.update(badGps(2200, kStabilize));
    const auto cmds = f.useLimitedMode(kAltHold);
    QVERIFY(has(cmds, Command::Kind::SetMode, kAltHold));
    QCOMPARE(logDetail(cmds, QStringLiteral("rc_limited_mode")), QStringLiteral("AltHold, pilot's choice"));
    f.update(badGps(2400, kAltHold));
    QVERIFY(f.droneModeNotice().isEmpty());                // ours, not the copter's
    // A saved choice changed meanwhile waits for the next loss.
    f.setSavedLimitedMode(kStabilize);
    QCOMPARE(f.limitedMode(), kAltHold);
    // The GPS still brings Loiter back by itself.
    f.update(flying(10000, false, kAltHold));
    QVERIFY(has(f.update(flying(10000 + kGpsGoodForMs, false, kAltHold)), Command::Kind::SetMode, kLoiter));

    // A landing is not interrupted.
    Flow g = gcsFlow();
    g.update(badGps(2000));
    g.landHere();
    QVERIFY(g.useLimitedMode(kStabilize).isEmpty());
}

void RcFailsafeFlowTest::testStabilizeKeepsTheThrottleNearHover()
{
    RcFailsafeController c;
    c.feedForTest(flying(1000));
    c.feedForTest(flying(1200, false, QStringLiteral("RTL")));
    c.takeControl(true);
    c.setStrength(1.0);
    auto fullDown = [&c]() {
        c.releaseSticks();
        c.setSticks(0, 0, 0, -1.0);
        for (int i = 0; i < RcFailsafeController::kStepClimbMsgs; ++i)
            c.stepTickForTest();
        return c.manualNow().z;
    };
    c.feedForTest(badGps(1400, kAltHold));
    QCOMPARE(fullDown(), 0);                               // AltHold: a sink rate, full range
    c.useStabilize(true);
    const int nearHover = qRound(500 - 500 * RcFailsafeController::kLimitedThrottleSpan);
    QCOMPARE(fullDown(), nearHover);
    c.feedForTest(badGps(1600, kStabilize));
    // Back to AltHold, but the copter still reports Stabilize: a full "down"
    // would stop the motors, so the range stays small until it has switched.
    c.useStabilize(false);
    QCOMPARE(fullDown(), nearHover);
    c.feedForTest(badGps(1800, kAltHold));
    QCOMPARE(fullDown(), 0);
}

void RcFailsafeFlowTest::testLimitedModeSavedPerAircraft()
{
    RcFailsafeController c;
    QString uid;
    QMap<QString, bool> stored;
    c.setLimitedModeStore({[&uid]() { return uid; },
                           [&stored](const QString &u) { return stored.value(u, false); },
                           [&stored](const QString &u, bool stab) { stored[u] = stab; return true; }});
    QVERIFY(!c.saveStabilize(true));                       // no aircraft yet
    QVERIFY(!c.savedStabilize());
    uid = QStringLiteral("QUAD-A");
    QVERIFY(c.saveStabilize(true));
    QVERIFY(c.savedStabilize());
    QVERIFY(c.limitedStabilize());
    QCOMPARE(stored, (QMap<QString, bool>{{QStringLiteral("QUAD-A"), true}}));
    c.feedForTest(flying(1000));                           // armed: locked
    QVERIFY(!c.saveStabilize(false));
    QVERIFY(c.savedStabilize());
}

// Neutral is mid throttle: in Stabilize on the ground that would be a jump.
void RcFailsafeFlowTest::testGcsFlightWaitsForLoiter()
{
    Flow f;
    f.update(gcsMode(1000, false, true, kStabilize));
    auto cmds = f.update(gcsMode(1200, true, true, kStabilize));
    QVERIFY(has(cmds, Command::Kind::SetMode, kLoiter));
    QVERIFY(!has(cmds, Command::Kind::StartSending));
    QVERIFY(f.starting());
    cmds = f.update(gcsMode(1400, true, true, kStabilize));
    QVERIFY(!has(cmds, Command::Kind::StartSending));
    cmds = f.update(gcsMode(1600, true, true, kLoiter));
    QVERIFY(has(cmds, Command::Kind::StartSending));
    QCOMPARE(f.state(), State::GcsFlying);
    QVERIFY(f.wholeFlight());
    QVERIFY(f.onPad());
}

void RcFailsafeFlowTest::testGcsFlightNotStarted()
{
    auto never = [](Flow &f, qint64 from, const Inputs &tmpl) {
        for (qint64 t = from; t <= from + kStartWaitMs + 1000; t += 200) {
            Inputs in = tmpl;
            in.nowMs = t;
            if (has(f.update(in), Command::Kind::StartSending))
                return false;
        }
        return f.state() == State::Normal && !f.starting();
    };
    Flow stuck;     // Loiter never comes
    stuck.update(gcsMode(1000, false, true, kStabilize));
    QVERIFY(never(stuck, 1200, gcsMode(0, true, true, kStabilize)));
    QVERIFY(stuck.message().contains(QStringLiteral("did not switch to Loiter")));

    Flow gps;
    gps.update(gcsMode(1000, false, true));
    Inputs bad = gcsMode(0, true, true);
    bad.gpsGood = false;
    QVERIFY(never(gps, 1200, bad));

    Flow rc;        // RC mode: arming starts nothing
    Inputs in = gcsMode(1000, false, true);
    in.gcsMode = false;
    rc.update(in);
    in.armed = true;
    QVERIFY(never(rc, 1200, in));

    Flow late;      // connected to a copter that was already armed
    QVERIFY(never(late, 1200, gcsMode(0, true, true)));
}

void RcFailsafeFlowTest::testGcsFlightTakeOff()
{
    Flow f = padFlow();
    QVERIFY(f.canTakeOff());
    QVERIFY(f.takeOff(NAN).isEmpty());
    const auto cmds = f.takeOff(500);
    QVERIFY(has(cmds, Command::Kind::TakeOff));
    QCOMPARE(cmds.first().altM, kTakeOffMaxM);
    QVERIFY(!f.onPad());
    QVERIFY(f.takeOff(5).isEmpty());                       // once
    f.update(gcsMode(3000, true, false));
    QVERIFY(f.giveBackToFailsafe().isEmpty());             // there is no RC failsafe
    const auto end = f.update(gcsMode(9000, false, true));
    QVERIFY(has(end, Command::Kind::StopSending));
    QCOMPARE(logDetail(end, QStringLiteral("gcs_flight_end")), QStringLiteral("disarmed"));
    QCOMPARE(f.state(), State::Normal);
}

void RcFailsafeFlowTest::testGcsFlightGpsLostOnTheGround()
{
    Flow f = padFlow();
    f.setSavedLimitedMode(kStabilize);
    Inputs in = gcsMode(1600, true, true);
    in.gpsGood = false;
    QVERIFY(!has(f.update(in), Command::Kind::SetMode));
    QVERIFY(!f.canTakeOff());
    QVERIFY(f.setLimited(true).isEmpty());
}

void RcFailsafeFlowTest::testNoStabilizeWhileLanded()
{
    Flow f = gcsFlight();
    f.useLimitedMode(kStabilize);
    Inputs in = gcsMode(5000, true, true);
    in.gpsGood = false;
    const auto cmds = f.update(in);
    QVERIFY(has(cmds, Command::Kind::SetMode, kAltHold));
    QVERIFY(!has(cmds, Command::Kind::SetMode, kStabilize));
    QVERIFY(f.useLimitedMode(kStabilize).isEmpty());
}

void RcFailsafeFlowTest::testGcsFlightLinkLost()
{
    Flow f = gcsFlight();
    Inputs in = gcsMode(4000, true, false);
    in.linkUp = false;
    QVERIFY(has(f.update(in), Command::Kind::StopSending));
    QCOMPARE(f.state(), State::Normal);                    // nothing restarts by itself
    QVERIFY(!f.askOpen());
    QVERIFY(!f.canTakeFromRemote());
    QVERIFY(!has(f.update(gcsMode(9000, true, false, QStringLiteral("RTL"))), Command::Kind::StartSending));
    QVERIFY(f.canTakeFromRemote());
    const auto cmds = f.takeFromRemote();
    QVERIFY(has(cmds, Command::Kind::StartSending));
    QVERIFY(has(cmds, Command::Kind::SetMode, kLoiter));
    QVERIFY(f.wholeFlight());
    QVERIFY(!f.onPad());
}

void RcFailsafeFlowTest::testGcsFlightHandover()
{
    Flow f = gcsFlight();
    QVERIFY(!f.offerToRemote().isEmpty());
    QCOMPARE(f.handover(), HandoverReason::RcBack);
    QVERIFY(f.handOver(QStringLiteral("Pilot")).isEmpty());        // not before the throttle check
    passCheck(f, 20000);
    QVERIFY(has(f.handOver(QStringLiteral("Pilot")), Command::Kind::Release));
    QCOMPARE(f.state(), State::Watch);
    // The remote's throttle low: the GCS takes it back and is still in its own flight.
    Inputs in = gcsMode(20400, true, false);
    in.throttle = 0.1;
    f.update(in);
    QCOMPARE(f.state(), State::GcsFlying);
    QVERIFY(f.wholeFlight());
}

void RcFailsafeFlowTest::testGcsFlightSettings()
{
    GcsFlightSettings s;
    s.fsGcsEnable = 1;
    s.fsOptions = 0;
    s.fsGcsTimeoutS = 3;
    s.rcOverrideTimeS = 4;
    s.hasOverrideSwitch = true;
    QCOMPARE(gcsFlightProblem(s), QString());
    auto bad = [s](auto change) { GcsFlightSettings b = s; change(b); return !gcsFlightProblem(b).isEmpty(); };
    QVERIFY(bad([](auto &b) { b.fsGcsEnable = 0; }));
    QVERIFY(bad([](auto &b) { b.fsOptions = 16; }));
    QVERIFY(bad([](auto &b) { b.fsGcsTimeoutS = 5; }));
    QVERIFY(bad([](auto &b) { b.fsGcsTimeoutS = 4; }));
    QVERIFY(bad([](auto &b) { b.rcOverrideTimeS = -1; }));
    QVERIFY(bad([](auto &b) { b.rcOverrideTimeS = 0; }));
    QVERIFY(bad([](auto &b) { b.rcOptions = 2; }));
    QVERIFY(bad([](auto &b) { b.fsThrEnable = 0; }));
    QVERIFY(bad([](auto &b) { b.hasOverrideSwitch = false; }));
}

void RcFailsafeFlowTest::testPadDeadUntilTakeOff()
{
    RcFailsafeController c;
    c.feedForTest(gcsMode(1000, false, true));
    c.feedForTest(gcsMode(1200, true, true));
    c.feedForTest(gcsMode(1400, true, true));
    QVERIFY(c.onPad());
    c.setSticks(1, 1, 1, 1);
    QCOMPARE(c.manualNow().z, 500);
    QCOMPARE(c.manualNow().x, 0);
    c.takeOff(5);
    QVERIFY(c.actionsForTest().contains(QStringLiteral("takeoff:5")));
    c.setSticks(0, 0, 0, -1);
    QVERIFY(c.manualNow().z < 500);
}

void RcFailsafeFlowTest::testLoiterRefusedWithABadGps()
{
    Flow f = gcsFlow();
    f.update(badGps(2000));
    QVERIFY(f.limited());
    QVERIFY(f.setLimited(false).isEmpty());     // ArduPilot would refuse Loiter anyway
    QVERIFY(f.limited());
}

void RcFailsafeFlowTest::testNoAutoSwitchWhileTheCopterOrPilotDecides()
{
    // The EKF failsafe lands it: the notice asks, the GCS does not fight it.
    Flow f = gcsFlow();
    f.update(badGps(2000, QStringLiteral("Land")));
    QCOMPARE(f.droneModeNotice(), QStringLiteral("Land"));
    QVERIFY(!f.limited());
    // "Let it": it lands, no switch afterwards while the GPS stays bad.
    f.answerDroneMode(false, false);
    for (int i = 1; i <= 20; ++i)
        QVERIFY(!has(f.update(badGps(2000 + i * 200, QStringLiteral("Land"))), Command::Kind::SetMode));
    // Limited mode from the notice.
    Flow g = gcsFlow();
    g.update(badGps(2000, QStringLiteral("Land")));
    QVERIFY(has(g.answerDroneMode(true, true), Command::Kind::SetMode, kAltHold));
    QVERIFY(g.limited());
    // A landing from the GCS is left alone too.
    Flow h = gcsFlow();
    h.landHere();
    QVERIFY(!has(h.update(badGps(2000, QStringLiteral("Land"))), Command::Kind::SetMode, kAltHold));
    // The remote's mode switch is being asked about: left alone.
    Flow k = gcsFlow();
    Inputs sw = flying(2000, false, QStringLiteral("AltHold"));
    sw.modeSwitchMoved = true;
    k.update(sw);
    QCOMPARE(k.handover(), HandoverReason::ModeSwitch);
    Inputs swBad = badGps(2200, QStringLiteral("AltHold"));
    QVERIFY(!has(k.update(swBad), Command::Kind::SetMode));
}

void RcFailsafeFlowTest::testNoAutoSwitchUnlessFlyingFromTheGcs()
{
    Flow f = lostFlow();
    QVERIFY(!has(f.update(badGps(2000, QStringLiteral("RTL"))), Command::Kind::SetMode));
    QVERIFY(f.setLimited(true).isEmpty());
    QVERIFY(!f.limited());
    // A landing cancelled with nobody flying holds in AltHold, even when
    // Stabilize is chosen: nobody is sending a throttle.
    Flow g = lostFlow();
    g.useLimitedMode(kStabilize);
    g.update(badGps(1400, QStringLiteral("RTL")));
    g.landHere();
    QVERIFY(has(g.cancelLanding(), Command::Kind::SetMode, kAltHold));
    // While the GCS flies, the same cancel holds in limited mode.
    Flow h = gcsFlow();
    h.update(badGps(2000));
    h.landHere();
    QVERIFY(has(h.cancelLanding(), Command::Kind::SetMode, kAltHold));
}

void RcFailsafeFlowTest::testControllerGpsAutoMode()
{
    RcFailsafeController c;
    QStringList events;
    c.setEventSink([&events](const QString &e, const QString &) { events << e; });
    c.feedForTest(flying(1000));
    QVERIFY(c.gpsReason().isEmpty());
    c.feedForTest(flying(1200, false, QStringLiteral("RTL")));
    c.takeControl(false);
    c.feedForTest(badGps(1400));
    QVERIFY(c.limited());
    QCOMPARE(c.gpsReason(), QStringLiteral("too few satellites"));
    QVERIFY(c.actionsForTest().contains(QStringLiteral("mode:Altitude Hold")));
    QVERIFY(c.sendingForTest());                    // still flying from the GCS
    c.setLimited(false);                            // refused: bad GPS
    QVERIFY(c.limited());
    c.feedForTest(badGps(1600, kAltHold));        // the copter reports the mode it was asked for
    QVERIFY(c.droneModeNotice().isEmpty());
    c.feedForTest(flying(14000, false, kAltHold));
    c.feedForTest(flying(14000 + kGpsGoodForMs, false, kAltHold));
    QVERIFY(!c.limited());
    QCOMPARE(c.actionsForTest().filter(QStringLiteral("mode:Loiter")).size(), 2);
    QCOMPARE(events, (QStringList{QStringLiteral("rc_lost"), QStringLiteral("rc_gcs_control"),
                                  QStringLiteral("rc_gps_auto"), QStringLiteral("rc_gps_auto")}));
}

// ---- The stick check

namespace {
/// A reading of the remote's throttle arriving at t.
Inputs reading(qint64 t, double throttle)
{
    Inputs in = flying(t, true);
    in.throttle = throttle;
    in.throttleAtMs = t;
    return in;
}
/// Flying from the GCS, the remote asking (RC back).
Flow askingFlow()
{
    Flow f = gcsFlow();
    f.update(remoteBack(2000));
    return f;
}
}

void RcFailsafeFlowTest::testStickCheckReleasesOnlyTheThrottleUntilAReading()
{
    Flow f = askingFlow();
    QCOMPARE(f.rttMs(), qint64(200));                          // takeControl 1200 -> Loiter reported 1400
    auto cmds = f.checkSticks();
    QVERIFY(has(cmds, Command::Kind::PeekStart));
    QVERIFY(!has(cmds, Command::Kind::StopSending));           // pitch, roll, yaw stay with the GCS
    QVERIFY(!has(cmds, Command::Kind::Release));
    QCOMPARE(f.stickCheck(), StickCheck::Checking);
    QVERIFY(f.checkSticks().isEmpty());                         // one at a time
    // A reading from before the check: not the remote's.
    cmds = f.update(reading(2000, 0.55));
    QCOMPARE(f.stickCheck(), StickCheck::Checking);
    QVERIFY(!has(cmds, Command::Kind::PeekEnd));
    // The first fresh reading ends it.
    cmds = f.update(reading(2100, 0.55));
    QCOMPARE(f.stickCheck(), StickCheck::Ok);
    QCOMPARE(f.stickCheckThrottle(), 0.55);
    QVERIFY(has(cmds, Command::Kind::PeekEnd));
    QCOMPARE(logDetail(cmds, QStringLiteral("rc_stick_check_result")), QStringLiteral("throttle at 55 %: centred"));
    cmds = f.handOver(QStringLiteral("Abebe"));
    QVERIFY(logDetail(cmds, QStringLiteral("rc_handover")).contains(QStringLiteral("throttle checked at 55 %")));
}

void RcFailsafeFlowTest::testStickCheckLowThrottleBlocksTheHandOver()
{
    Flow f = askingFlow();
    f.checkSticks();
    const auto cmds = f.update(reading(2050, 0.03));          // at once, even before the round trip
    QCOMPARE(f.stickCheck(), StickCheck::Bad);
    QVERIFY(has(cmds, Command::Kind::PeekEnd));
    QCOMPARE(logDetail(cmds, QStringLiteral("rc_stick_check_result")), QStringLiteral("throttle at 3 %: not centred"));
    QVERIFY(f.handOver(QStringLiteral("Abebe")).isEmpty());
    QCOMPARE(f.state(), State::GcsFlying);
    // High is as bad as low.
    f.checkSticks();
    f.update(reading(2300, 0.9));
    QCOMPARE(f.stickCheck(), StickCheck::Bad);
    // Centred, checked again: allowed.
    passCheck(f, 2500);
    QVERIFY(!f.handOver(QStringLiteral("Abebe")).isEmpty());
}

void RcFailsafeFlowTest::testStickCheckWaitsTheRoundTripForAnEqualReading()
{
    // A reading equal to the GCS's own throttle may still be the GCS's: it
    // counts only once the release has had the round trip to show.
    Flow f = lostFlow();
    f.takeControl(false);                                       // asked at 1200
    f.update(flying(2400, false, QStringLiteral("Loiter")));    // reported at 2400: a slow link
    QCOMPARE(f.rttMs(), qint64(1200));
    f.update(remoteBack(2600));
    f.checkSticks();                                            // at 2600
    f.update(reading(3000, 0.5));
    QCOMPARE(f.stickCheck(), StickCheck::Checking);
    f.update(reading(3700, 0.5));
    QCOMPARE(f.stickCheck(), StickCheck::Checking);
    f.update(reading(3800, 0.5));                               // 2600 + 1200
    QCOMPARE(f.stickCheck(), StickCheck::Ok);
}

void RcFailsafeFlowTest::testStickCheckNoReading()
{
    Flow f = askingFlow();
    f.checkSticks();                                            // at 2000, round trip 200
    Inputs stale = flying(2000 + 200 + kPeekExtraMs - 100, true);
    stale.throttleAtMs = 1500;                                  // nothing new arrives
    QVERIFY(!has(f.update(stale), Command::Kind::PeekEnd));
    stale.nowMs = 2000 + 200 + kPeekExtraMs;
    const auto cmds = f.update(stale);
    QCOMPARE(f.stickCheck(), StickCheck::NoReading);
    QVERIFY(has(cmds, Command::Kind::PeekEnd));
    QVERIFY(f.handOver(QStringLiteral("Abebe")).isEmpty());
}

void RcFailsafeFlowTest::testStickCheckEndsWhenDropping()
{
    Flow f = askingFlow();
    f.checkSticks();
    Inputs in = flying(2100, true);
    in.climbMs = -2.0;
    const auto cmds = f.update(in);
    QCOMPARE(f.stickCheck(), StickCheck::Bad);
    QVERIFY(has(cmds, Command::Kind::PeekEnd));
    QVERIFY(logDetail(cmds, QStringLiteral("rc_stick_check_result")).contains(QStringLiteral("dropping")));
}

void RcFailsafeFlowTest::testStickCheckGoesStale()
{
    Flow f = askingFlow();
    passCheck(f, 2100);
    f.update(flying(2100 + kCheckValidMs, true));
    QCOMPARE(f.stickCheck(), StickCheck::Ok);
    f.update(flying(2100 + kCheckValidMs + 200, true));
    QCOMPARE(f.stickCheck(), StickCheck::None);                 // the sticks may have moved: check again
    QVERIFY(f.handOver(QStringLiteral("Abebe")).isEmpty());
}

void RcFailsafeFlowTest::testNewRequestOrKeepControlVoidsTheCheck()
{
    // Keep control: the check ends (a peek in progress is ended too).
    Flow f = askingFlow();
    f.checkSticks();
    const auto cmds = f.keepControl();
    QVERIFY(has(cmds, Command::Kind::PeekEnd));
    QCOMPARE(f.stickCheck(), StickCheck::None);
    // A passed check, then the mode switch asks anew: check again.
    Flow g = askingFlow();
    passCheck(g, 2100);
    Inputs sw = flying(2400, true, QStringLiteral("RTL"));
    sw.modeSwitchMoved = true;
    g.update(sw);
    QCOMPARE(g.handover(), HandoverReason::ModeSwitch);
    QCOMPARE(g.stickCheck(), StickCheck::None);
    // The GCS link lost mid-check: over, and the peek ends with the sending.
    Flow h = askingFlow();
    h.checkSticks();
    Inputs down = flying(2100, true);
    down.linkUp = false;
    QVERIFY(has(h.update(down), Command::Kind::StopSending));
    QCOMPARE(h.stickCheck(), StickCheck::None);
}

void RcFailsafeFlowTest::testStickCheckOnlyWhenAsked()
{
    QVERIFY(gcsFlow().checkSticks().isEmpty());                 // the remote has not asked
    QVERIFY(lostFlow().checkSticks().isEmpty());                // the GCS is not flying
    Flow f;
    QVERIFY(f.checkSticks().isEmpty());
}

void RcFailsafeFlowTest::testControllerPeeksAndLogs()
{
    RcFailsafeController c;
    QStringList events;
    c.setEventSink([&events](const QString &e, const QString &) { events << e; });
    flyFromGcs(c);
    c.feedForTest(remoteBack(1400));
    QCOMPARE(c.stickCheck(), QString());
    QCOMPARE(c.stickCheckThrottle(), -1.0);
    c.checkSticks();
    QCOMPARE(c.stickCheck(), QStringLiteral("checking"));
    QVERIFY(c.peekingForTest());
    QVERIFY(c.sendingForTest());                                // still flying the other sticks
    c.feedForTest(reading(1500, 0.04));
    QCOMPARE(c.stickCheck(), QStringLiteral("bad"));
    QCOMPARE(c.stickCheckThrottle(), 0.04);
    QVERIFY(!c.peekingForTest());                               // the throttle is back with the GCS
    QVERIFY(c.sendingForTest());
    c.handOver(QStringLiteral("Abebe"));
    QCOMPARE(c.state(), QStringLiteral("gcsFlying"));
    QStringList acts = c.actionsForTest();
    QVERIFY(acts.indexOf(QStringLiteral("peek:on")) >= 0);
    QVERIFY(acts.indexOf(QStringLiteral("peek:off")) > acts.indexOf(QStringLiteral("peek:on")));
    QVERIFY(!acts.contains(QStringLiteral("release")));
    QVERIFY(events.contains(QStringLiteral("rc_stick_check")));
    QVERIFY(events.contains(QStringLiteral("rc_stick_check_result")));
}

// ---- The link

void RcFailsafeFlowTest::testLinkMeterRoundTrip()
{
    LinkMeter m;
    QCOMPARE(m.rttMs(), qint64(-1));
    const qint64 a = m.request(1000);
    const qint64 b = m.request(2000);
    QVERIFY(a != b);
    QVERIFY(!m.reply(12345, 2100));                 // not ours
    QVERIFY(m.reply(b, 2300));
    QCOMPARE(m.rttMs(), qint64(300));
    QVERIFY(!m.reply(a, 2400));                     // older than an answered one: no longer counts
    QVERIFY(!m.reply(b, 2500));                     // answered already
    // The slowest of the last 5.
    qint64 t = 3000;
    for (qint64 rtt : {900, 100, 100, 100, 100}) {
        const qint64 r = m.request(t);
        m.reply(r, t + rtt);
        t += 1000;
    }
    QCOMPARE(m.rttMs(), qint64(900));
    const qint64 r = m.request(t);
    m.reply(r, t + 120);                            // the 900 drops out of the last 5
    QCOMPARE(m.rttMs(), qint64(120));
    m.reset();
    QCOMPARE(m.rttMs(), qint64(-1));
}

void RcFailsafeFlowTest::testLinkMeterLoss()
{
    LinkMeter m;
    QVERIFY(std::isnan(m.lossPct()));
    m.counts(1000, 0, 0);
    m.counts(1090, 10, 1000);                       // 10 lost of 100
    QCOMPARE(m.lossPct(), 10.0);
    // Old counts fall out of the 5 s window: later, a clean link reads 0 %.
    for (qint64 t = 2000; t <= 9000; t += 1000)
        m.counts(1090 + (t - 1000) / 10, 10, t);
    QCOMPARE(m.lossPct(), 0.0);
}

void RcFailsafeFlowTest::testLinkQualityLoggedOnlyWhileInvolved()
{
    Flow f;
    Inputs in = flying(1000);
    in.linkRttMs = 800;                             // slow, but nothing is happening: not logged
    QVERIFY(!has(f.update(in), Command::Kind::Log, QStringLiteral("rc_link_bad")));
    QCOMPARE(f.linkQuality(), LinkQuality::Bad);

    Flow g = gcsFlow();
    Inputs slow = flying(2000, false);
    slow.linkRttMs = 700;
    auto cmds = g.update(slow);
    QCOMPARE(g.linkQuality(), LinkQuality::Bad);
    QVERIFY(logDetail(cmds, QStringLiteral("rc_link_bad")).contains(QStringLiteral("700 ms")));
    slow.nowMs = 2200;
    QVERIFY(!has(g.update(slow), Command::Kind::Log, QStringLiteral("rc_link_bad")));   // logged once
    Inputs lossy = flying(2400, false);
    lossy.linkRttMs = 200;
    lossy.linkLossPct = 12;
    g.update(lossy);
    QCOMPARE(g.linkQuality(), LinkQuality::Bad);
    Inputs quiet = lossy;
    quiet.nowMs = 3600;
    quiet.linkAgeMs = 1200;
    cmds = g.update(quiet);
    QCOMPARE(g.linkQuality(), LinkQuality::Stale);
    QVERIFY(has(cmds, Command::Kind::Log, QStringLiteral("rc_link_stale")));
    QCOMPARE(g.state(), State::GcsFlying);          // still flying: the 3 s link loss is a separate step
    Inputs back = flying(3800, false);
    back.linkRttMs = 200;
    back.linkLossPct = 1;
    back.linkAgeMs = 50;
    cmds = g.update(back);
    QCOMPARE(g.linkQuality(), LinkQuality::Good);
    QVERIFY(logDetail(cmds, QStringLiteral("rc_link_ok")).startsWith(QStringLiteral("messages again")));
}

void RcFailsafeFlowTest::testStaleLinkEndsTheStickCheck()
{
    Flow f = askingFlow();
    f.checkSticks();
    Inputs quiet = flying(2100, true);
    quiet.linkAgeMs = 1100;
    const auto cmds = f.update(quiet);
    QCOMPARE(f.stickCheck(), StickCheck::NoReading);
    QVERIFY(has(cmds, Command::Kind::PeekEnd));
    QVERIFY(logDetail(cmds, QStringLiteral("rc_stick_check_result")).contains(QStringLiteral("quiet")));
}

void RcFailsafeFlowTest::testMeasuredRoundTripUsedByTheCheck()
{
    Flow f = askingFlow();                          // mode-change estimate: 200 ms
    QCOMPARE(f.rttMs(), qint64(200));
    Inputs measured = remoteBack(2050);
    measured.linkRttMs = 900;
    f.update(measured);
    QCOMPARE(f.rttMs(), qint64(900 + kRttMarginMs));
    f.checkSticks();                                // at 2050
    Inputs r = reading(2400, 0.5);
    r.linkRttMs = 900;
    f.update(r);
    QCOMPARE(f.stickCheck(), StickCheck::Checking); // equal reading within the measured round trip
    r = reading(2050 + 900 + kRttMarginMs, 0.5);
    r.linkRttMs = 900;
    f.update(r);
    QCOMPARE(f.stickCheck(), StickCheck::Ok);
}

void RcFailsafeFlowTest::testControllerStaleLinkReleasesTheSticks()
{
    RcFailsafeController c;
    flyFromGcs(c);
    c.setSticks(1, 0, 0, 0);
    QVERIFY(c.manualNow().x != 0);
    Inputs quiet = flying(1400, false);
    quiet.linkAgeMs = 1500;
    c.feedForTest(quiet);
    QCOMPARE(c.linkQuality(), QStringLiteral("stale"));
    QCOMPARE(c.manualNow().x, 0);                   // neutral: the copter holds
    QCOMPARE(c.manualNow().z, 500);
    QVERIFY(c.sendingForTest());                    // still sending (neutral), so the copter's failsafe stays off
    Inputs back = flying(1600, false);
    back.linkAgeMs = 80;
    c.feedForTest(back);
    QCOMPARE(c.linkQuality(), QStringLiteral("good"));
    c.setSticks(1, 0, 0, 0);
    QVERIFY(c.manualNow().x != 0);
}

void RcFailsafeFlowTest::testControllerLinkFigures()
{
    RcFailsafeController c;
    flyFromGcs(c);
    QCOMPARE(c.linkRttMs(), -1);
    QCOMPARE(c.linkLossPct(), -1.0);
    Inputs in = flying(1400, false);
    in.linkRttMs = 640;
    in.linkLossPct = 3.0;
    in.linkAgeMs = 120;
    c.feedForTest(in);
    QCOMPARE(c.linkRttMs(), 640);
    QCOMPARE(c.linkLossPct(), 3.0);
    QCOMPARE(c.linkAgeMs(), 120);
    QCOMPARE(c.linkQuality(), QStringLiteral("bad"));
    // A TIMESYNC answer for a request the controller made counts.
    const qint64 ts1 = c.linkMeterForTest().request(0);
    c.timesyncReplyForTest(ts1);
    QVERIFY(c.linkMeterForTest().rttMs() >= 0);
}

void RcFailsafeFlowTest::testCompassPoint()
{
    QCOMPARE(RcFailsafeController::compassPoint(0), QStringLiteral("N"));
    QCOMPARE(RcFailsafeController::compassPoint(22), QStringLiteral("N"));
    QCOMPARE(RcFailsafeController::compassPoint(23), QStringLiteral("NE"));
    QCOMPARE(RcFailsafeController::compassPoint(90), QStringLiteral("E"));
    QCOMPARE(RcFailsafeController::compassPoint(-90), QStringLiteral("W"));
    QCOMPARE(RcFailsafeController::compassPoint(359), QStringLiteral("N"));
    QCOMPARE(RcFailsafeController::compassPoint(200), QStringLiteral("S"));
}

// ---- After the GCS stops, the RC bit stays "healthy" until the copter's failsafe trips

void RcFailsafeFlowTest::testGiveBackIsNotRcBack()
{
    Flow f = gcsFlow();
    f.update(flying(2000, true));                   // GCS controls: ArduPilot says RC healthy
    f.giveBackToFailsafe();                         // at 2000
    // Still "healthy" (the last GCS controls) for RC_FS_TIMEOUT: not the remote.
    for (qint64 t = 2200; t <= 3000; t += 200)
        QVERIFY(!has(f.update(flying(t, true)), Command::Kind::Log, QStringLiteral("rc_restored")));
    QCOMPARE(f.state(), State::RcLost);
    f.update(flying(3200, false, QStringLiteral("RTL")));   // the copter's failsafe trips
    QCOMPARE(f.state(), State::RcLost);
    // The pilot can still fly from the GCS throughout.
    f.reopenAsk();
    QVERIFY(has(f.takeControl(false), Command::Kind::StartSending));
    // Back to the failsafe again; now the remote really returns.
    f.giveBackToFailsafe();
    f.update(flying(4000, false, QStringLiteral("RTL")));
    const auto cmds = f.update(flying(4200, true, QStringLiteral("RTL")));
    QVERIFY(has(cmds, Command::Kind::Log, QStringLiteral("rc_restored")));
    QCOMPARE(f.state(), State::Normal);
}

void RcFailsafeFlowTest::testGiveBackThenTheRemoteReallyIsBack()
{
    // The remote was back all along (no switch flipped): the bit never goes
    // unhealthy; after RC_FS_TIMEOUT + the margin it counts as the remote.
    Flow f = gcsFlow();
    f.update(flying(2000, true));
    f.giveBackToFailsafe();
    f.update(flying(2000 + 1000 + kGcsFadeMarginMs - 100, true));
    QCOMPARE(f.state(), State::RcLost);
    f.update(flying(2000 + 1000 + kGcsFadeMarginMs, true));
    QCOMPARE(f.state(), State::Normal);
}

void RcFailsafeFlowTest::testGcsLinkLostIsNotRcBack()
{
    Flow f = gcsFlow();
    Inputs down = flying(2000, true);
    down.linkUp = false;
    f.update(down);
    QCOMPARE(f.lostReason(), LostReason::GcsLink);
    f.update(flying(2200, true));                   // the link is back; the bit still from the GCS
    QCOMPARE(f.state(), State::RcLost);
    f.update(flying(2400, false, QStringLiteral("RTL")));
    f.update(flying(2600, true, QStringLiteral("RTL")));    // now it is the remote
    QCOMPARE(f.state(), State::Normal);
}

void RcFailsafeFlowTest::testModeSwitchSeenAfterTheModeChange()
{
    // The heartbeat shows RTL before RC_CHANNELS shows the switch: first read
    // as the copter's own, then corrected.
    Flow f = gcsFlow();
    f.update(flying(3000, true, QStringLiteral("RTL")));
    QCOMPARE(f.droneModeNotice(), QStringLiteral("RTL"));
    Inputs sw = flying(3200, true, QStringLiteral("RTL"));
    sw.modeSwitchMoved = true;
    const auto cmds = f.update(sw);
    QCOMPARE(f.handover(), HandoverReason::ModeSwitch);
    QCOMPARE(f.handoverMode(), QStringLiteral("RTL"));
    QVERIFY(f.droneModeNotice().isEmpty());
    QVERIFY(has(cmds, Command::Kind::Log, QStringLiteral("rc_mode_switch")));
    QVERIFY(!has(cmds, Command::Kind::Log, QStringLiteral("rc_back")));
    // Long after the copter's own change, a switch moving is the plain "remote is back".
    Flow g = gcsFlow();
    g.update(flying(3000, true, QStringLiteral("Land")));
    Inputs late = flying(3000 + kSwitchLagMs + 200, true, QStringLiteral("Land"));
    late.modeSwitchMoved = true;
    g.update(late);
    QCOMPARE(g.droneModeNotice(), QStringLiteral("Land"));
    QCOMPARE(g.handover(), HandoverReason::RcBack);
}

void RcFailsafeFlowTest::testLostModeRequestIsRepeated()
{
    Flow f = lostFlow();                                       // RTL, m_now 1200
    QVERIFY(has(f.takeControl(true), Command::Kind::SetMode, kAltHold));
    QVERIFY(!has(f.update(flying(1200 + kModeRetryMs - 200, false, QStringLiteral("RTL"))), Command::Kind::SetMode));
    const auto cmds = f.update(flying(1200 + kModeRetryMs, false, QStringLiteral("RTL")));
    QVERIFY(has(cmds, Command::Kind::SetMode, kAltHold));
    QVERIFY(logDetail(cmds, QStringLiteral("rc_mode_retry")).contains(QStringLiteral("2 of 3")));
    // Reached: no more.
    f.update(flying(1200 + kModeRetryMs + 400, false, kAltHold));
    QVERIFY(f.droneModeNotice().isEmpty());                    // ours
    for (qint64 t = 1200 + kModeRetryMs + 600; t < 20000; t += 500)
        QVERIFY(!has(f.update(flying(t, false, kAltHold)), Command::Kind::SetMode));
}

void RcFailsafeFlowTest::testModeRequestNotRepeatedOverSomeoneElse()
{
    // Asked for limited mode in RTL; before it arrives the copter lands by itself:
    // the notice asks the pilot; the GCS does not repeat over the copter.
    Flow f = lostFlow();
    f.takeControl(true);
    f.update(flying(2000, false, QStringLiteral("Land")));
    QCOMPARE(f.droneModeNotice(), QStringLiteral("Land"));
    for (qint64 t = 2200; t < 15000; t += 500)
        QVERIFY(!has(f.update(flying(t, false, QStringLiteral("Land"))), Command::Kind::SetMode));
}

void RcFailsafeFlowTest::testModeRequestGivesUp()
{
    Flow f = lostFlow();
    f.takeControl(false);
    int requests = 1;
    QList<Command> last;
    for (qint64 t = 1400; t < 30000; t += 200) {
        last = f.update(flying(t, false, QStringLiteral("RTL")));
        if (has(last, Command::Kind::SetMode))
            ++requests;
        if (has(last, Command::Kind::Log, QStringLiteral("rc_mode_failed")))
            break;
    }
    QCOMPARE(requests, kModeTries);
    QVERIFY(has(last, Command::Kind::Log, QStringLiteral("rc_mode_failed")));
    QVERIFY(f.message().contains(QStringLiteral("did not switch to Loiter")));
    QCOMPARE(f.state(), State::GcsFlying);                    // still flying from the GCS
}

// ---- Edge cases

void RcFailsafeFlowTest::testClimbSignFromTheBridge()
{
    // GLOBAL_POSITION_INT vz is + down: falling at 2 m/s is vz +2.
    QCOMPARE(climbFromNedVz(2.0), -2.0);
    QCOMPARE(climbFromNedVz(-1.0), 1.0);
    QVERIFY(std::isnan(climbFromNedVz(NAN)));
    // ... and that is "dropping" for the watch.
    Flow f = askingFlow();
    passCheck(f, 2100);
    f.handOver(QStringLiteral("Abebe"));
    Inputs in = flying(2300, true);
    in.climbMs = climbFromNedVz(2.0);
    QVERIFY(has(f.update(in), Command::Kind::StartSending));
    // Climbing fast is not.
    Flow g = askingFlow();
    passCheck(g, 2100);
    g.handOver(QStringLiteral("Abebe"));
    in.climbMs = climbFromNedVz(-2.0);
    QVERIFY(!has(g.update(in), Command::Kind::StartSending));
    QCOMPARE(g.state(), State::Watch);
}

void RcFailsafeFlowTest::testCheckIgnoresTheGcssOwnRecentThrottle()
{
    // The GCS was climbing at 25 % strength (its throttle read 62.5 %) until
    // just before the check: a 62.5 % reading may be its own, still in flight.
    Flow f = askingFlow();                                     // round trip 200 ms
    f.checkSticks();                                           // at 2000
    Inputs r = reading(2100, 0.625);
    r.gcsThrottle = 0.5;
    r.gcsThrottleSinceMs = 1950;                               // let go 50 ms before the check
    f.update(r);
    QCOMPARE(f.stickCheck(), StickCheck::Checking);            // not taken as the remote's
    r = reading(2000 + 200, 0.55);
    r.gcsThrottleSinceMs = 1950;
    f.update(r);
    QCOMPARE(f.stickCheck(), StickCheck::Ok);                  // after the round trip: the remote's
    QCOMPARE(f.stickCheckThrottle(), 0.55);
    // Steady long enough before the check: the fast path still works.
    Flow g = askingFlow();
    g.checkSticks();
    r = reading(2050, 0.03);
    r.gcsThrottleSinceMs = 1000;
    g.update(r);
    QCOMPARE(g.stickCheck(), StickCheck::Bad);
}

void RcFailsafeFlowTest::testNoticeLoiterNeedsAGoodGps()
{
    Flow f = gcsFlow();
    Inputs land = flying(8000, false, QStringLiteral("Land"));
    land.gpsGood = false;
    f.update(land);
    QCOMPARE(f.droneModeNotice(), QStringLiteral("Land"));
    QVERIFY(f.answerDroneMode(true, false).isEmpty());        // Loiter refused: no GPS
    QVERIFY(has(f.answerDroneMode(true, true), Command::Kind::SetMode, kAltHold));
}

void RcFailsafeFlowTest::testSwitchLeftAwayIsNotANewRequest()
{
    // The remote's switch picks RTL; the GCS keeps control (Loiter); the
    // switch stays on RTL. Later the copter lands by itself: that is its own
    // choice (a notice), not the remote asking (the switch did not move again).
    Flow f = gcsFlow();
    Inputs sw = flying(3000, true, QStringLiteral("RTL"));
    sw.modeSwitchMoved = true;
    f.update(sw);
    QCOMPARE(f.handover(), HandoverReason::ModeSwitch);
    f.keepControl();                                           // Loiter requested at 3000
    f.update(flying(3200, true, kLoiter));
    f.update(flying(20000, true, QStringLiteral("Land")));     // switch untouched since (modeSwitchMoved false)
    QCOMPARE(f.droneModeNotice(), QStringLiteral("Land"));
    QCOMPARE(f.handover(), HandoverReason::None);
}

void RcFailsafeFlowTest::testFastRcChannelsOnlyForTheHandOver()
{
    // RC_CHANNELS fast while the hand-over question is open and during the
    // watch; the default rate again afterwards (and after "Keep GCS control").
    RcFailsafeController c;
    flyFromGcs(c);
    QVERIFY(!c.actionsForTest().contains(QStringLiteral("rcrate:fast")));
    c.feedForTest(remoteBack(1400));
    QCOMPARE(c.actionsForTest().count(QStringLiteral("rcrate:fast")), 1);
    c.keepControl();
    QCOMPARE(c.actionsForTest().last(), QStringLiteral("rcrate:default"));
    // Asked again by the mode switch, checked, handed over: fast through the watch.
    Inputs sw = flying(1600, true, QStringLiteral("RTL"));
    sw.modeSwitchMoved = true;
    c.feedForTest(sw);
    passCheck(c, 1700);
    c.handOver(QStringLiteral("Abebe"));
    QCOMPARE(c.state(), QStringLiteral("watch"));
    QCOMPARE(c.actionsForTest().count(QStringLiteral("rcrate:default")), 1);   // still fast
    c.feedForTest(flying(1700 + kWatchMs + 1, true, QStringLiteral("RTL")));
    QCOMPARE(c.state(), QStringLiteral("normal"));
    QCOMPARE(c.actionsForTest().count(QStringLiteral("rcrate:default")), 2);
}

// One click in each of the 8 directions: the right
// stick, the right sign (pitch reversed on this aircraft), the right length.
void RcFailsafeFlowTest::testStepEveryDirection()
{
    struct Case { double p, r, y, t; int axis; int sign; int msgs; double strength; };
    const int mv = RcFailsafeController::kStepMoveMsgs, cl = RcFailsafeController::kStepClimbMsgs,
              tu = RcFailsafeController::kStepTurnMsgs;
    const double ks = RcFailsafeController::kStepStrength, kt = RcFailsafeController::kStepTurnStrength;
    const Case cases[] = {
        { 1, 0, 0, 0, 0, -1, mv, ks},     // forward: pitch reversed on this aircraft -> x < 0
        {-1, 0, 0, 0, 0, +1, mv, ks},     // back
        { 0, 1, 0, 0, 1, +1, mv, ks},     // right
        { 0,-1, 0, 0, 1, -1, mv, ks},     // left
        { 0, 0, 1, 0, 2, +1, tu, kt},     // turn right
        { 0, 0,-1, 0, 2, -1, tu, kt},     // turn left
        { 0, 0, 0, 1, 3, +1, cl, ks},     // up
        { 0, 0, 0,-1, 3, -1, cl, ks},     // down
    };
    for (const Case &k : cases) {
        RcFailsafeController c;
        flyFromGcs(c);
        c.setReversedForTest(true, false, false, false);      // like this aircraft
        c.setStrength(0.25);                                   // the step must not depend on it
        c.setSticks(k.p, k.r, k.y, k.t);
        c.setSticks(0, 0, 0, 0);                               // a click
        auto value = [&c, &k]() {
            const auto m = c.manualNow();
            return k.axis == 0 ? m.x : k.axis == 1 ? m.y : k.axis == 2 ? m.r : m.z - 500;
        };
        const int expected = k.axis == 3 ? k.sign * qRound(500 * k.strength) : k.sign * qRound(1000 * k.strength);
        for (int i = 0; i < k.msgs; ++i) {
            QCOMPARE(value(), expected);
            c.stepTickForTest();
        }
        QCOMPARE(value(), 0);                                  // over: the copter brakes and holds
    }
}

UT_REGISTER_TEST(RcFailsafeFlowTest)


// After "Continue the mission" or a landing, "Let the failsafe continue" puts
// the failsafe's own mode back. Without a GCS change it touches nothing, and
// a later mode change by the copter itself (RTL -> Land at home) is not undone.
void RcFailsafeFlowTest::testFailsafeModeBackAfterTheGcsChangedIt()
{
    Flow f;
    f.update(at(1000, QStringLiteral("Auto"), kLat, kLon));
    f.update(at(1200, QStringLiteral("RTL"), kLat, kLon, 0.0, false));
    QVERIFY(f.missionOffered());
    f.continueMission();
    f.update(at(1500, QStringLiteral("Auto"), kLat, kLon, 5.0, false));
    QVERIFY(f.missionContinued());
    f.reopenAsk();
    auto cmds = f.letFailsafeContinue();
    QVERIFY(has(cmds, Command::Kind::SetMode, QStringLiteral("RTL")));
    QCOMPARE(logDetail(cmds, QStringLiteral("rc_failsafe_continues")), QStringLiteral("pilot's choice: back to RTL"));
    f.update(at(1800, QStringLiteral("RTL"), kLat, kLon, 5.0, false));
    QVERIFY(!f.missionContinued());
    QVERIFY(f.missionOffered());                         // can go back again

    // The failsafe mode showing a sample after the RC bit is still recognised.
    Flow g;
    g.update(at(1000, QStringLiteral("Auto"), kLat, kLon));
    g.update(at(1200, QStringLiteral("Auto"), kLat, kLon, 0.0, false));
    g.update(at(1400, QStringLiteral("RTL"), kLat, kLon, 0.0, false));
    g.landHere();
    g.update(at(1600, QStringLiteral("Land"), kLat, kLon, 0.0, false));
    // Landing stopped from the GCS while nobody flies: hold, and ask again.
    QVERIFY(!g.askOpen());
    cmds = g.cancelLanding();
    QVERIFY(has(cmds, Command::Kind::SetMode, QStringLiteral("Loiter")));
    QVERIFY(g.askOpen());
    g.update(at(1800, QStringLiteral("Loiter"), kLat, kLon, 0.0, false));
    QVERIFY(has(g.letFailsafeContinue(), Command::Kind::SetMode, QStringLiteral("RTL")));

    // No GCS change: nothing to put back. The copter's own RTL -> Land stays.
    Flow h = lostFlow();
    h.update(flying(5000, false, QStringLiteral("Land")));
    QVERIFY(!has(h.letFailsafeContinue(), Command::Kind::SetMode));
}

// QGC sends a mode once; the flow repeats it. The landing must not give up
// before the last repeat could have arrived.
void RcFailsafeFlowTest::testLandingWaitsOutTheModeRetries()
{
    QVERIFY(kLandModeWaitMs > kModeRetryMs * kModeTries);
    Flow f = gcsFlow();
    f.update(at(1600, QStringLiteral("Loiter"), kLat, kLon, 0.0, false));
    f.landHere();
    qint64 t = 1600;
    int sets = 0;
    while (t < 1600 + kModeRetryMs * kModeTries + 200) {
        t += 200;
        const auto c = f.update(at(t, QStringLiteral("Loiter"), kLat, kLon, 0.0, false));
        if (has(c, Command::Kind::SetMode, QStringLiteral("Land")))
            ++sets;
    }
    QCOMPARE(sets, kModeTries - 1);                     // the repeats went out
    QCOMPARE(f.landing(), Landing::Landing);             // and we are still waiting
    f.update(at(1600 + kLandModeWaitMs + 200, QStringLiteral("Loiter"), kLat, kLon, 0.0, false));
    QCOMPARE(f.landing(), Landing::None);
    QVERIFY(f.landMessage().contains(QStringLiteral("did not switch to Land")));
}

// With the link down the mode we hold is old news: no conclusions from it.
void RcFailsafeFlowTest::testLandingIgnoresAStaleLink()
{
    Flow f;
    f.update(at(1000, QStringLiteral("Loiter"), kLat, kLon));
    f.landHere();
    f.update(at(1200, QStringLiteral("Land"), kLat, kLon));
    Inputs down = at(1400, QStringLiteral("Loiter"), kLat, kLon);
    down.linkUp = false;
    for (qint64 t = 1400; t < 1400 + 2 * kLandModeWaitMs; t += 500) {
        down.nowMs = t;
        f.update(down);
    }
    QCOMPARE(f.landing(), Landing::Landing);
}

// A go-to lost on a bad link: no progress for kGoToStallMs, so it is sent
// again, up to kGoToTries; then the landing stops and says why.
void RcFailsafeFlowTest::testGoToSentAgainWhenNotMoving()
{
    Flow f;
    f.update(at(1000, QStringLiteral("Loiter"), kLat, kLon));
    f.landAt(kLat + 100 * kPerM, kLon);
    int gotos = 0;
    qint64 t = 1000;
    for (; t < 1000 + kGoToStallMs * (kGoToTries + 1) + 1000 && f.landing() == Landing::GoingTo; t += 500)
        if (has(f.update(at(t, QStringLiteral("Guided"), kLat, kLon)), Command::Kind::GoTo))
            ++gotos;
    QCOMPARE(gotos, kGoToTries);
    QCOMPARE(f.landing(), Landing::None);
    QVERIFY(f.landMessage().contains(QStringLiteral("not flying to the point")));

    // Moving towards it: sent once.
    Flow g;
    g.update(at(1000, QStringLiteral("Loiter"), kLat, kLon));
    g.landAt(kLat + 100 * kPerM, kLon);
    gotos = 0;
    for (int i = 0; i < 40; ++i)
        if (has(g.update(at(1500 + i * 500, QStringLiteral("Guided"), kLat + i * 2.5 * kPerM, kLon, 5.0)), Command::Kind::GoTo))
            ++gotos;
    QCOMPARE(gotos, 1);
}

// A normal landing must not bring up the RC failsafe banner.
void RcFailsafeFlowTest::testLandingMessagesStayOutOfTheBanner()
{
    Flow f;
    f.update(at(1000, QStringLiteral("Loiter"), kLat, kLon));
    f.landHere();
    QVERIFY(f.message().isEmpty());
    QCOMPARE(f.landMessage(), QStringLiteral("Landing."));
    f.update(at(1200, QStringLiteral("Land"), kLat, kLon));
    Inputs down = at(20000, QStringLiteral("Land"), kLat, kLon);
    down.armed = false;
    f.update(down);
    QVERIFY(f.message().isEmpty());
    QCOMPARE(f.landMessage(), QStringLiteral("Landed."));
}

#include "RcFailsafeFlowTest.moc"
