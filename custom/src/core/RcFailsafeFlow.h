// Decisions for the GCS failsafe: what the GCS does when the RC remote's
// signal is lost. RcFailsafeController feeds in the copter's state and carries
// out the commands that come back; nothing in here talks to the vehicle.
//
//   Normal ──RC lost (armed)──► RcLost ──pilot confirms──► GcsFlying
//     ▲                          │  ▲                        │ │
//     │◄──RC back / disarmed─────┘  └──GCS link lost─────────┘ │
//     │                                                        │ RC back, or the remote's mode
//     │                                                        │ switch: ask; hand over only
//     │                                                        ▼ with the waiver ticked
//     └──────3 s clean──────────────── Watch ◄─────────────────┘
//                                        │ throttle far from the middle or dropping:
//                                        └── back to GcsFlying at once
//
// Ground rules:
// - The GCS never takes control on its own. RcLost only asks.
// - While the GCS flies it keeps sending MANUAL_CONTROL; that is what keeps
//   ArduCopter's RC failsafe cleared. Stopping lets the failsafe act again
//   after RC_FS_TIMEOUT.
// - ArduPilot's RC health bit means "not in RC failsafe", so it reads healthy
//   as soon as the GCS controls arrive, remote or not. While the GCS flies,
//   "the remote is back" comes from what only a live remote does: a switch on
//   channels 5-16 moving (the GCS overrides 1-4) or RSSI rising.
// - The remote's mode switch still changes the mode while the GCS flies. That
//   is treated as a request to hand over; the GCS keeps the sticks until the
//   pilot ticks the waiver.
// - A mode change the GCS did not ask for, with the remote still gone, is the
//   copter's own failsafe (EKF -> Land, battery). It is shown, not fought.
// - Before a hand-over the GCS checks the remote's throttle. It cannot see the
//   remote's sticks while it overrides them, so it sends MANUAL_CONTROL with
//   z = INT16_MAX, which hands only the throttle back, and reads RC_CHANNELS.
//   After the hand-over it watches for kWatchMs and takes control back if the
//   throttle is far from the middle or the copter drops.
// - While the GCS flies, the mode follows the GPS: Loiter when it can hold
//   position, limited mode when it cannot: AltHold, or Stabilize if the pilot
//   prefers it. Going to limited mode is immediate; back to Loiter waits until
//   the GPS has stayed good
//   for kGpsGoodForMs, so a flickering fix does not flip the mode. A mode the
//   pilot picks by hand holds until the GPS changes again. Outside GCS flying
//   (a landing cancelled with nobody flying) the no-GPS hold stays AltHold,
//   because nobody is sending a throttle.
// - QGC sends a mode command once. On a lossy link it can be lost, so a mode
//   the pilot chose is repeated (kModeRetryMs, kModeTries) as long as the
//   copter is still in the mode it was in when asked.
//
// Header-only with no Qt object model so RcFailsafeFlowTest can drive it
// directly with made-up inputs.
#pragma once

#include <QList>
#include <QPair>
#include <QString>
#include <QtGlobal>
#include <cmath>

namespace RcFailsafe {

enum class State { Normal, RcLost, GcsFlying, Watch };

/// Why the hand-over dialog is open.
enum class HandoverReason { None, RcBack, ModeSwitch };

/// Why the RC-lost dialog is open.
enum class LostReason { RcSignal, GcsLink };

/// The check of the remote's throttle before a hand-over.
enum class StickCheck { None, Checking, Ok, Bad, NoReading };

enum class LinkQuality { Good, Bad, Stale };

/// Landing asked for from the GCS: straight down (Landing), or first to a
/// point picked on the map in Guided (GoingTo).
enum class Landing { None, GoingTo, Landing };

/// The copter's state as sampled by the controller, a few times a second.
struct Inputs {
    qint64 nowMs = 0;
    bool linkUp = false;       ///< heartbeats are arriving
    bool armed = false;
    bool rcKnown = false;      ///< SYS_STATUS has been seen on this connection
    bool rcHealthy = false;    ///< SYS_STATUS RC receiver health bit
    QString mode;              ///< flight mode name as QGC spells it ("Loiter")
    bool gpsGood = false;      ///< good enough for Loiter
    QString gpsWhy;            ///< why not, for the pilot and the log
    double throttle = NAN;     ///< remote throttle 0..1 from RC_CHANNELS
    qint64 throttleAtMs = -1;  ///< when that reading arrived, -1 = never
    /// The throttle the GCS itself puts on the channel, scaled like `throttle`.
    double gcsThrottle = 0.5;
    /// When the GCS last changed its throttle. Readings still in flight from
    /// before then may show the old value.
    qint64 gcsThrottleSinceMs = 0;
    qint64 linkRttMs = -1;     ///< TIMESYNC round trip, -1 = not measured
    double linkLossPct = NAN;  ///< over the last kLossWindowMs
    qint64 linkAgeMs = -1;     ///< age of the newest message, -1 = none yet
    qint64 rcFsTimeoutMs = 1000;
    double climbMs = NAN;      ///< + up (see climbFromNedVz)
    /// While the GCS flies: a switch on channels 5-16 moved, or RSSI rose.
    bool remoteMoved = false;
    /// While the GCS flies: the flight-mode channel has just moved.
    bool modeSwitchMoved = false;
    double lat = NAN;
    double lon = NAN;
    double groundSpeedMs = NAN;
    bool gcsMode = false;      ///< the pilot chose to fly the whole flight from the GCS
    bool landed = false;       ///< the copter says it is on the ground
};

struct Command {
    /// PeekStart/PeekEnd: hand the throttle to the remote for the stick check,
    /// and take it back. GoTo: fly to lat/lon at the current height (Guided).
    /// TakeOff: climb to altM and hold (from Loiter).
    enum class Kind { SetMode, StartSending, StopSending, Release, Log, PeekStart, PeekEnd, GoTo, TakeOff };
    Kind kind;
    QString text;              ///< mode name, or the event name for Log
    QString detail;            ///< Log only
    double lat = NAN;          ///< GoTo only
    double lon = NAN;
    double altM = NAN;         ///< TakeOff only
};

inline const QString kLoiter = QStringLiteral("Loiter");
inline const QString kAltHold = QStringLiteral("Altitude Hold");
inline const QString kStabilize = QStringLiteral("Stabilize");
inline const QString kAuto = QStringLiteral("Auto");
inline const QString kGuided = QStringLiteral("Guided");
inline const QString kLand = QStringLiteral("Land");

// GPS
constexpr qint64 kGpsGoodForMs = 5000;    ///< GPS good this long before limited mode goes back to Loiter

// Hand-over
constexpr qint64 kWatchMs = 3000;
constexpr double kThrottleLow = 0.30;     ///< below this the copter would sink after the hand-over
constexpr double kThrottleHigh = 0.70;    ///< above this it would climb
constexpr double kDropMs = -1.5;          ///< sinking faster than this counts as dropping
constexpr qint64 kCheckValidMs = 15000;   ///< a passing stick check is good for this long
constexpr double kOwnThrottleTol = 0.02;  ///< a reading this close to the GCS's own throttle may be the GCS's
constexpr qint64 kPeekExtraMs = 1000;     ///< wait this long past the round trip for a reading

// Link
constexpr qint64 kRttDefaultMs = 1000;    ///< assumed until measured
constexpr qint64 kRttMaxMs = 3000;
constexpr qint64 kRttMarginMs = 200;      ///< added to a measured round trip for the copter's stream timing
constexpr qint64 kLinkSlowMs = 500;
constexpr double kLinkLossPct = 5.0;
constexpr qint64 kLinkStaleMs = 1000;     ///< nothing for this long: controls go neutral
constexpr qint64 kLossWindowMs = 5000;

// Modes
constexpr qint64 kOwnModeMs = 5000;       ///< a change to the mode we asked for within this is ours
constexpr qint64 kModeRetryMs = 3500;     ///< longer than QGC's 3 s wait for a command ack
constexpr int kModeTries = 3;
constexpr qint64 kSwitchLagMs = 2000;     ///< RC_CHANNELS can show the mode switch after the heartbeat shows the mode
constexpr qint64 kFailsafeModeLagMs = 3000; ///< a mode change this close to the RC loss is the failsafe's
constexpr qint64 kGcsFadeMarginMs = 2000; ///< see State::RcLost in update()

// Flying the whole flight from the GCS
constexpr double kTakeOffMinM = 2.0;
constexpr double kTakeOffMaxM = 30.0;
/// Loiter not reached by then: give up. Longer than all the mode retries.
constexpr qint64 kStartWaitMs = kModeRetryMs * kModeTries + 1500;

// Landing from the GCS
constexpr double kLandAtMaxM = 1000.0;    ///< QGC's default go-to limit
constexpr double kLandArriveM = 2.0;
constexpr double kLandArriveSpeedMs = 0.5;
/// Guided or Land not reached by then: give up. Longer than all the mode
/// retries together, so a late retry cannot land after we gave up.
constexpr qint64 kLandModeWaitMs = kModeRetryMs * kModeTries + 1500;
constexpr qint64 kGoToStallMs = 10000;    ///< no progress towards the point for this long: send it again
constexpr int kGoToTries = 3;
constexpr double kGoToProgressM = 1.0;

/// Metres between two positions. Flat-earth, fine for the distances here.
inline double distanceM(double lat1, double lon1, double lat2, double lon2)
{
    if (!std::isfinite(lat1) || !std::isfinite(lon1) || !std::isfinite(lat2) || !std::isfinite(lon2))
        return NAN;
    constexpr double kMPerDeg = 111320.0;
    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
    const double n = (lat2 - lat1) * kMPerDeg;
    const double e = (lon2 - lon1) * kMPerDeg * std::cos((lat1 + lat2) * 0.5 * kDegToRad);
    return std::hypot(n, e);
}

/// GLOBAL_POSITION_INT vz is NED (+ down); the flow works with + up.
inline double climbFromNedVz(double vzDownMs) { return std::isfinite(vzDownMs) ? -vzDownMs : NAN; }

/// Round trip from TIMESYNC requests and their echoes, and recent packet
/// loss from QGC's MAVLink sequence counts. The controller feeds it.
class LinkMeter {
public:
    /// Records a request sent now and returns the ts1 to put in it.
    qint64 request(qint64 nowMs)
    {
        const qint64 ts1 = nowMs * 1000000 + (++m_seq % 1000000);
        m_pending.append({ts1, nowMs});
        while (m_pending.size() > 10)
            m_pending.removeFirst();
        return ts1;
    }
    /// An answer echoing ts1 arrived now. False if it is not one of ours.
    bool reply(qint64 ts1, qint64 nowMs)
    {
        for (int i = 0; i < m_pending.size(); ++i) {
            if (m_pending.at(i).first != ts1)
                continue;
            m_samples.append(nowMs - m_pending.at(i).second);
            while (m_samples.size() > 5)
                m_samples.removeFirst();
            m_pending.remove(0, i + 1);   // anything older is not coming back
            return true;
        }
        return false;
    }
    /// Worst of the last five, -1 before the first.
    qint64 rttMs() const
    {
        qint64 r = -1;
        for (qint64 v : m_samples)
            r = qMax(r, v);
        return r;
    }
    void counts(quint64 received, quint64 lost, qint64 nowMs)
    {
        m_counts.append({nowMs, {received, lost}});
        while (m_counts.size() > 2 && nowMs - m_counts.at(1).first >= kLossWindowMs)
            m_counts.removeFirst();
    }
    /// Percent lost over the window, NaN until there are two counts.
    double lossPct() const
    {
        if (m_counts.size() < 2)
            return NAN;
        const auto &a = m_counts.first().second, &b = m_counts.last().second;
        const double rec = double(b.first) - double(a.first), lost = double(b.second) - double(a.second);
        return rec + lost > 0 && lost >= 0 ? 100.0 * lost / (rec + lost) : 0.0;
    }
    void reset() { m_pending.clear(); m_samples.clear(); m_counts.clear(); }

private:
    QList<QPair<qint64, qint64>> m_pending;    // ts1, sent at
    QList<qint64> m_samples;
    QList<QPair<qint64, QPair<quint64, quint64>>> m_counts;
    qint64 m_seq = 0;
};

/// Aircraft settings a flight from the GCS depends on. The GCS only reads them.
struct GcsFlightSettings {
    int rcOptions = 0;
    int fsGcsEnable = 0;
    int fsOptions = 16;                 ///< ArduCopter's default
    double fsGcsTimeoutS = 5.0;
    double rcOverrideTimeS = 3.0;
    int fsThrEnable = 1;
    bool hasOverrideSwitch = false;     ///< an RC switch with RCx_OPTION = 46
};

/// What is wrong with them, "" if nothing. With the link gone the copter must
/// start its failsafe before the GCS's last controls run out; otherwise it
/// first obeys the remote's sticks, wherever they were left.
inline QString gcsFlightProblem(const GcsFlightSettings &s)
{
    QStringList p;
    if (s.rcOptions & 2)
        p << QStringLiteral("RC_OPTIONS ignores the GCS controls (bit 1)");
    if (s.fsThrEnable == 0)
        p << QStringLiteral("FS_THR_ENABLE is 0");
    if (s.fsGcsEnable == 0)
        p << QStringLiteral("FS_GCS_ENABLE is 0: a lost link would not bring it home");
    if (s.fsOptions & 16)
        p << QStringLiteral("FS_OPTIONS bit 4 is on: in Loiter it would ignore a lost link");
    if (s.rcOverrideTimeS <= 0)
        p << QStringLiteral("RC_OVERRIDE_TIME is %1").arg(s.rcOverrideTimeS);
    else if (s.fsGcsTimeoutS >= s.rcOverrideTimeS)
        p << QStringLiteral("FS_GCS_TIMEOUT (%1 s) must be shorter than RC_OVERRIDE_TIME (%2 s)")
                 .arg(s.fsGcsTimeoutS).arg(s.rcOverrideTimeS);
    if (!s.hasOverrideSwitch)
        p << QStringLiteral("no switch on the remote cuts off the GCS controls (RCx_OPTION = 46)");
    return p.join(QStringLiteral("; "));
}

class Flow {
public:
    State state() const { return m_state; }
    LostReason lostReason() const { return m_lostReason; }
    bool askOpen() const { return m_askOpen; }
    HandoverReason handover() const { return m_handover; }
    QString handoverMode() const { return m_handoverMode; }    ///< what the remote's mode switch chose
    QString droneModeNotice() const { return m_droneNotice; }  ///< mode the copter picked by itself, "" = none
    bool limited() const { return m_limited; }
    /// The mode the GCS flies in: the limited mode, or Loiter.
    QString flyingMode() const { return m_limited ? m_limitedMode : kLoiter; }
    /// What limited mode means now: kAltHold or kStabilize.
    QString limitedMode() const { return m_limitedMode; }
    QString savedLimitedMode() const { return m_savedLimitedMode; }
    static QString shortName(const QString &mode) { return mode == kAltHold ? QStringLiteral("AltHold") : mode; }
    static QString limitedHint(const QString &mode)
    {
        return mode == kStabilize
            ? QStringLiteral("It holds neither its height nor its position; you steer and use up/down to hold it.")
            : QStringLiteral("It holds its height but not its position: it drifts with the wind, so you steer.");
    }
    /// The aircraft's saved choice. Takes effect now, or after this RC loss if
    /// one is being handled.
    void setSavedLimitedMode(const QString &mode)
    {
        m_savedLimitedMode = mode == kStabilize ? kStabilize : kAltHold;
        if (m_state == State::Normal)
            m_limitedMode = m_savedLimitedMode;
    }
    /// The GCS took off with it, or took it from a healthy remote: there is
    /// no RC failsafe to give it back to, only the remote.
    bool wholeFlight() const { return m_wholeFlight; }
    /// Armed in GCS mode, waiting for Loiter before anything is sent.
    bool starting() const { return m_starting; }
    /// On the ground and not told to take off: the pad does nothing yet.
    bool onPad() const { return m_state == State::GcsFlying && m_onPad; }
    bool canTakeOff() const
    {
        return onPad() && m_armed && m_landed && m_gpsGood && m_lastMode == kLoiter && m_landing == Landing::None;
    }
    /// GCS mode in flight with the remote flying: the GCS may ask for it.
    bool canTakeFromRemote() const
    {
        return m_state == State::Normal && m_gcsMode && m_armed && !m_landed && m_rcHealthy && !m_starting;
    }

    StickCheck stickCheck() const { return m_check; }
    double stickCheckThrottle() const { return m_checkThrottle; }
    /// The round trip the stick check allows for: measured plus a margin, or
    /// the time our last mode change took to show up.
    qint64 rttMs() const { return m_measuredRttMs >= 0 ? qMin(kRttMaxMs, m_measuredRttMs + kRttMarginMs) : m_rttMs; }
    LinkQuality linkQuality() const { return m_linkQ; }
    /// For the failsafe banner. "" = nothing to say.
    QString message() const { return m_message; }
    qint64 watchLeftMs(qint64 nowMs) const
    {
        return m_state == State::Watch ? qMax<qint64>(0, kWatchMs - (nowMs - m_watchStartMs)) : 0;
    }

    /// The mode being flown when the RC was lost, before the failsafe's own.
    QString lostFromMode() const { return m_lostFromMode; }
    /// The RC was lost during a mission and the failsafe took the copter out of it.
    bool missionOffered() const
    {
        return m_state == State::RcLost && m_lostFromMode == kAuto && m_lastMode != kAuto;
    }
    /// The pilot sent it back to the mission after the RC loss.
    bool missionContinued() const { return m_state == State::RcLost && m_missionContinued && m_lastMode == kAuto; }

    Landing landing() const { return m_landing; }
    double landLat() const { return m_landLat; }
    double landLon() const { return m_landLon; }
    double landDistanceM() const
    {
        return m_landing == Landing::GoingTo ? distanceM(m_lat, m_lon, m_landLat, m_landLon) : NAN;
    }
    bool canLand() const { return m_armed; }
    bool canLandAt() const { return m_armed && m_gpsGood && std::isfinite(m_lat) && std::isfinite(m_lon); }
    double landAtMaxM() const { return m_landAtMaxM; }
    /// The controller lowers this to QGC's own go-to limit when that is smaller.
    void setLandAtMaxM(double m) { m_landAtMaxM = qBound(1.0, m, kLandAtMaxM); }
    /// Landing progress for the Fly view, kept apart from the failsafe banner.
    QString landMessage() const { return m_landMessage; }

    QList<Command> update(const Inputs &in)
    {
        QList<Command> out;
        m_now = in.nowMs;
        const bool modeChanged = !m_lastMode.isEmpty() && !in.mode.isEmpty() && in.mode != m_lastMode;
        const bool modeOurs = modeChanged && in.mode == m_requestedMode && in.nowMs - m_requestedAtMs <= kOwnModeMs;
        const bool rcWasHealthy = m_rcHealthy;
        if (in.rcKnown && in.linkUp)
            m_rcHealthy = in.rcHealthy;
        if (in.rcKnown && in.rcHealthy && in.linkUp)
            m_rcSeenHealthy = true;
        if (modeChanged) {
            m_prevMode = m_lastMode;
            m_modeChangedAtMs = in.nowMs;
        }
        if (!in.mode.isEmpty())
            m_lastMode = in.mode;
        if (modeOurs)   // asked -> reported is an upper bound on the round trip
            m_rttMs = qBound<qint64>(0, in.nowMs - m_requestedAtMs, kRttMaxMs);
        m_gpsGood = in.gpsGood;
        m_gpsWhy = in.gpsWhy;
        m_armed = in.armed && in.linkUp;
        m_gcsMode = in.gcsMode;
        m_landed = in.landed;
        m_lat = in.lat;
        m_lon = in.lon;
        if (in.linkRttMs >= 0)
            m_measuredRttMs = in.linkRttMs;
        out << linkStep(in);
        out << landingStep(in);
        out << wholeFlightStep(in);

        if (!in.armed && in.linkUp && m_state != State::Normal) {
            if (m_state == State::GcsFlying || m_state == State::Watch)
                out << stopSending();
            out << log(m_wholeFlight ? QStringLiteral("gcs_flight_end") : QStringLiteral("rc_failsafe_end"),
                       QStringLiteral("disarmed"));
            reset();
            return out;
        }

        switch (m_state) {
        case State::Normal:
            if (in.armed && in.linkUp && in.rcKnown && m_rcSeenHealthy && rcWasHealthy && !in.rcHealthy) {
                m_state = State::RcLost;
                m_lostReason = LostReason::RcSignal;
                m_askOpen = true;
                m_message.clear();
                m_lostAtMs = in.nowMs;
                // The heartbeat may already show the failsafe's RTL by the
                // time the RC bit drops.
                const bool failsafeShowing = !m_prevMode.isEmpty() && m_modeChangedAtMs >= 0
                        && in.nowMs - m_modeChangedAtMs <= kFailsafeModeLagMs;
                m_lostFromMode = failsafeShowing ? m_prevMode : in.mode;
                m_failsafeMode = failsafeShowing ? in.mode : QString();
                out << log(QStringLiteral("rc_lost"), failsafeShowing
                                                          ? QStringLiteral("mode %1 (was %2)").arg(in.mode, m_lostFromMode)
                                                          : QStringLiteral("mode %1").arg(in.mode));
            }
            break;

        case State::RcLost:
            // ...or it shows a moment after.
            if (modeChanged && !modeOurs && m_failsafeMode.isEmpty() && in.nowMs - m_lostAtMs <= kFailsafeModeLagMs)
                m_failsafeMode = in.mode;
            // After the GCS stops sending, the RC bit stays healthy until the
            // copter's failsafe trips again, RC_FS_TIMEOUT later. Until it has
            // dropped once, or stayed healthy well past that, it is our own
            // controls fading out and not the remote coming back.
            if (in.rcKnown && in.linkUp && !in.rcHealthy)
                m_gcsFading = false;
            if (m_gcsFading && in.nowMs - m_gcsStoppedMs >= in.rcFsTimeoutMs + kGcsFadeMarginMs)
                m_gcsFading = false;
            if (in.linkUp && in.rcKnown && in.rcHealthy && !m_gcsFading) {
                out << log(QStringLiteral("rc_restored"), QStringLiteral("the remote has control (mode %1)").arg(in.mode));
                reset();
                m_message = QStringLiteral("RC signal is back: the remote has control.");
            }
            break;

        case State::GcsFlying:
            if (!in.linkUp && m_wholeFlight) {
                // The remote is alive, so there is no RC failsafe coming: the
                // copter's GCS failsafe acts, or the remote's pilot does.
                out << stopSending();
                out << log(QStringLiteral("rc_gcs_link_lost"), QStringLiteral("GCS flight"));
                reset();
                m_message = QStringLiteral("The GCS link was lost: the drone flies its link-loss failsafe and the remote can take it.");
                break;
            }
            if (!in.linkUp) {
                // Our controls are not reaching the copter, so its RC failsafe
                // will take over after RC_FS_TIMEOUT. Stop, and ask again once
                // the link is back.
                out << stopSending();
                out << log(QStringLiteral("rc_gcs_link_lost"), QString());
                m_state = State::RcLost;
                m_lostReason = LostReason::GcsLink;
                m_lostAtMs = in.nowMs;
                m_gcsFading = true;
                m_gcsStoppedMs = in.nowMs;
                m_retryMode.clear();
                m_askOpen = true;
                m_handover = HandoverReason::None;
                m_droneNotice.clear();
                m_check = StickCheck::None;
                break;
            }
            out << stickCheckStep(in);
            if (in.remoteMoved || in.modeSwitchMoved)
                m_remoteSeen = true;
            if (modeChanged && !modeOurs) {
                if (in.modeSwitchMoved) {
                    if (m_handover != HandoverReason::ModeSwitch || m_handoverMode != in.mode)
                        out << clearCheck();
                    m_handover = HandoverReason::ModeSwitch;
                    m_handoverMode = in.mode;
                    out << log(QStringLiteral("rc_mode_switch"), QStringLiteral("the remote chose %1").arg(in.mode));
                } else {
                    m_droneNotice = in.mode;
                    m_noticeAtMs = in.nowMs;
                    out << log(QStringLiteral("rc_drone_mode"), QStringLiteral("the copter chose %1").arg(in.mode));
                }
            }
            // The switch turned up in RC_CHANNELS just after the mode did: it
            // was the remote after all.
            if (!m_droneNotice.isEmpty() && in.modeSwitchMoved && in.nowMs - m_noticeAtMs <= kSwitchLagMs) {
                out << clearCheck();
                m_handover = HandoverReason::ModeSwitch;
                m_handoverMode = m_droneNotice;
                m_droneNotice.clear();
                out << log(QStringLiteral("rc_mode_switch"), QStringLiteral("the remote chose %1 (its switch seen after the mode)").arg(m_handoverMode));
            }
            out << modeRetryStep(in);
            if (m_remoteSeen && !m_remoteAsked && m_handover == HandoverReason::None) {
                m_remoteAsked = true;
                m_handover = HandoverReason::RcBack;
                out << clearCheck();
                out << log(QStringLiteral("rc_back"), QStringLiteral("a switch on the remote moved; GCS keeps control until the hand-over"));
            }
            out << gpsAutoMode(in);
            break;

        case State::Watch: {
            const bool throttleBad = std::isfinite(in.throttle)
                    && (in.throttle < kThrottleLow || in.throttle > kThrottleHigh);
            const bool dropping = std::isfinite(in.climbMs) && in.climbMs < kDropMs;
            if (!in.linkUp) {
                out << log(QStringLiteral("rc_handover_done"), QStringLiteral("link lost during the watch"));
                reset();
            } else if (!m_rcHealthy || throttleBad || dropping) {
                const QString why = !m_rcHealthy ? QStringLiteral("RC signal lost again")
                                  : throttleBad ? QStringLiteral("remote throttle at %1 %").arg(qRound(in.throttle * 100))
                                                : QStringLiteral("dropping at %1 m/s").arg(in.climbMs, 0, 'f', 1);
                m_state = State::GcsFlying;
                m_check = StickCheck::None;
                m_checkThrottle = NAN;
                m_message = QStringLiteral("Control taken back from the remote: %1.").arg(why);
                // If the remote is still there, ask again straight away.
                if (m_rcHealthy) {
                    m_handover = HandoverReason::RcBack;
                    m_remoteSeen = m_remoteAsked = true;
                } else {
                    m_remoteSeen = m_remoteAsked = false;
                }
                out << startSending();
                out << setMode(in.nowMs, flyingMode());
                out << log(QStringLiteral("rc_handover_reverted"), why);
            } else if (in.nowMs - m_watchStartMs >= kWatchMs) {
                out << log(QStringLiteral("rc_handover_done"), QStringLiteral("the remote has control"));
                reset();
                m_message = QStringLiteral("The remote has control.");
            }
            break;
        }
        }
        return out;
    }

    // ---- What the pilot can do while the RC is lost

    /// "Let the failsafe continue". If the GCS changed the mode since the loss
    /// (mission, landing), the failsafe's own mode goes back on.
    QList<Command> letFailsafeContinue()
    {
        if (m_state != State::RcLost)
            return {};
        m_askOpen = false;
        QList<Command> out;
        if (m_gcsSetMode && !m_failsafeMode.isEmpty() && m_lastMode != m_failsafeMode) {
            m_missionContinued = false;
            out << setMode(m_now, m_failsafeMode);
        }
        m_gcsSetMode = false;
        out << log(QStringLiteral("rc_failsafe_continues"),
                   out.size() > 0 ? QStringLiteral("pilot's choice: back to %1").arg(m_failsafeMode)
                                  : QStringLiteral("pilot's choice"));
        return out;
    }

    /// Back to Auto: the mission carries on from its current item without the
    /// remote. Needs a good GPS. The banner stays, so the GCS can still take over.
    QList<Command> continueMission()
    {
        if (!missionOffered() || !m_gpsGood)
            return {};
        m_askOpen = false;
        m_gcsSetMode = true;
        m_missionContinued = true;
        return {setMode(m_now, kAuto), log(QStringLiteral("rc_mission_continues"), QStringLiteral("pilot's choice"))};
    }

    /// The banner's "Fly from the GCS" brings the question back.
    void reopenAsk()
    {
        if (m_state == State::RcLost)
            m_askOpen = true;
    }

    QList<Command> takeControl(bool limited)
    {
        if (m_state != State::RcLost)
            return {};
        m_state = State::GcsFlying;
        m_askOpen = false;
        m_limited = limited;
        m_message.clear();
        m_remoteSeen = m_remoteAsked = false;
        // From here the mode follows the GPS. Limited mode picked with a good GPS
        // is the pilot's choice and holds until the GPS changes; Loiter with a
        // bad GPS cannot fly, so it is switched at once.
        m_pilotHold = limited && m_gpsGood;
        m_gpsGoodSeen = m_gpsGood;
        m_gpsGoodSinceMs = m_gpsGood ? m_now : -1;
        m_missionContinued = false;
        return {startSending(), setMode(m_now, flyingMode()),
                log(QStringLiteral("rc_gcs_control"), limited ? QStringLiteral("limited mode (%1)").arg(shortName(m_limitedMode))
                                                              : QStringLiteral("Loiter"))};
    }

    // ---- Landing, from any state while flying

    /// LAND where it is. If the GCS is flying, it keeps sending: Land lets
    /// the sticks reposition it, and going quiet would bring the RC failsafe
    /// back with its RTL.
    QList<Command> landHere()
    {
        if (!m_armed)
            return {};
        startLanding(Landing::Landing);
        m_landMessage = QStringLiteral("Landing.");
        return {setMode(m_now, kLand), log(QStringLiteral("gcs_land"), QStringLiteral("here (mode %1)").arg(m_lastMode))};
    }

    /// Guided, then to the point at the current height, then LAND once there.
    QList<Command> landAt(double lat, double lon)
    {
        const double d = distanceM(m_lat, m_lon, lat, lon);
        if (!canLandAt() || !std::isfinite(d) || d > m_landAtMaxM)
            return {};
        startLanding(Landing::GoingTo);
        m_landLat = lat;
        m_landLon = lon;
        m_landMessage = QStringLiteral("Flying to the landing point.");
        return {setMode(m_now, kGuided),
                log(QStringLiteral("gcs_land"), QStringLiteral("at a point %1 m away (%2, %3)")
                                                    .arg(qRound(d)).arg(lat, 0, 'f', 7).arg(lon, 0, 'f', 7))};
    }

    /// Stop a landing and hold. While the GCS flies: its flying mode (Loiter,
    /// or limited mode without a usable GPS). With nobody sending a throttle:
    /// Loiter, or AltHold without a usable GPS, and the pilot is asked what next.
    QList<Command> cancelLanding()
    {
        if (m_landing == Landing::None)
            return {};
        m_landing = Landing::None;
        m_retryMode.clear();
        if (m_state == State::GcsFlying && !m_gpsGood)
            m_limited = true;
        const QString hold = m_state == State::GcsFlying ? flyingMode() : m_gpsGood ? kLoiter : kAltHold;
        m_landMessage = QStringLiteral("Landing cancelled: holding in %1.").arg(hold);
        if (m_state == State::RcLost)
            m_askOpen = true;
        return {setMode(m_now, hold), log(QStringLiteral("gcs_land_cancelled"), QStringLiteral("holding in %1").arg(hold))};
    }

    // ---- While the GCS flies

    /// Hand-over dialog: "Check the remote's throttle".
    QList<Command> checkSticks()
    {
        if (m_state != State::GcsFlying || m_handover == HandoverReason::None || !m_remoteSeen
                || m_check == StickCheck::Checking)
            return {};
        m_check = StickCheck::Checking;
        m_checkStartMs = m_now;
        m_checkThrottle = NAN;
        return {{Command::Kind::PeekStart, {}, {}},
                log(QStringLiteral("rc_stick_check"), QStringLiteral("throttle released to the remote for up to %1 s").arg((rttMs() + kPeekExtraMs) / 1000.0, 0, 'f', 1))};
    }

    /// Takes off in Loiter and holds at `altM` above the ground.
    QList<Command> takeOff(double altM)
    {
        if (!canTakeOff() || !std::isfinite(altM))
            return {};
        m_onPad = false;        // the pad works from here: down stops the climb
        Command c{Command::Kind::TakeOff, {}, {}};
        c.altM = qBound(kTakeOffMinM, altM, kTakeOffMaxM);
        m_message = QStringLiteral("Taking off to %1 m. Press down to stop the climb.").arg(c.altM, 0, 'f', 0);
        return {c, log(QStringLiteral("gcs_takeoff"), QStringLiteral("to %1 m").arg(c.altM, 0, 'f', 0))};
    }

    /// GCS mode, in flight, the remote flying: the GCS takes it.
    QList<Command> takeFromRemote()
    {
        if (!canTakeFromRemote())
            return {};
        return beginWholeFlight(!m_gpsGood, QStringLiteral("taken from the remote"));
    }

    /// The GCS pilot offers control to the remote: the usual hand-over dialog.
    QList<Command> offerToRemote()
    {
        if (m_state != State::GcsFlying || !m_wholeFlight || m_onPad || m_handover != HandoverReason::None)
            return {};
        m_handover = HandoverReason::RcBack;
        m_remoteSeen = m_remoteAsked = true;
        QList<Command> out = clearCheck();
        out << log(QStringLiteral("rc_offered"), QStringLiteral("the GCS pilot offers control"));
        return out;
    }

    /// Hand-over dialog: waiver ticked by `pilot`, after a passing check.
    QList<Command> handOver(const QString &pilot)
    {
        if (m_state != State::GcsFlying || m_handover == HandoverReason::None || !m_remoteSeen
                || pilot.trimmed().isEmpty() || m_check != StickCheck::Ok)
            return {};
        const QString checked = QStringLiteral("throttle checked at %1 %").arg(qRound(m_checkThrottle * 100));
        const QString why = m_handover == HandoverReason::ModeSwitch ? QStringLiteral("mode switch (%1)").arg(m_handoverMode)
                                                                     : QStringLiteral("RC back");
        m_state = State::Watch;
        m_watchStartMs = m_now;
        m_check = StickCheck::None;
        m_retryMode.clear();
        m_handover = HandoverReason::None;
        m_droneNotice.clear();
        m_message.clear();
        return {stopSending(), {Command::Kind::Release, {}, {}},
                log(QStringLiteral("rc_handover"), QStringLiteral("waiver by %1; %2; %3").arg(pilot.trimmed(), why, checked))};
    }

    /// Hand-over dialog: "Keep GCS control". After a mode-switch request the
    /// mode goes back to what the GCS was flying.
    QList<Command> keepControl()
    {
        if (m_state != State::GcsFlying || m_handover == HandoverReason::None)
            return {};
        QList<Command> out = clearCheck();
        if (m_handover == HandoverReason::ModeSwitch)
            out << setMode(m_now, flyingMode());
        out << log(QStringLiteral("rc_gcs_keeps_control"),
                   m_handover == HandoverReason::ModeSwitch ? QStringLiteral("after the mode switch") : QStringLiteral("RC back"));
        m_handover = HandoverReason::None;
        m_remoteAsked = true;   // a later flip of the mode switch still asks again
        return out;
    }

    /// The copter switched mode by itself: carry on in Loiter or limited mode, or let it be.
    QList<Command> answerDroneMode(bool resume, bool limited)
    {
        if (m_state != State::GcsFlying || m_droneNotice.isEmpty())
            return {};
        if (resume && !limited && !m_gpsGood)
            return {};          // ArduPilot would refuse Loiter
        QList<Command> out;
        if (resume) {
            m_limited = limited;
            out << setMode(m_now, flyingMode());
        }
        // The pilot answered about the mode: no automatic switch until the
        // GPS changes again.
        m_pilotHold = true;
        out << log(QStringLiteral("rc_drone_mode_answer"),
                   resume ? QStringLiteral("back to %1").arg(flyingMode())
                          : QStringLiteral("accepted %1").arg(m_droneNotice));
        m_droneNotice.clear();
        return out;
    }

    /// Stop flying and let the copter's own RC failsafe take it again.
    QList<Command> giveBackToFailsafe()
    {
        if (m_state != State::GcsFlying || m_wholeFlight)
            return {};
        m_state = State::RcLost;
        m_lostReason = LostReason::RcSignal;
        m_askOpen = false;
        m_gcsFading = true;
        m_gcsStoppedMs = m_now;
        m_lostAtMs = m_now;
        m_gcsSetMode = false;   // the failsafe sets its own mode when it trips
        m_retryMode.clear();
        m_handover = HandoverReason::None;
        m_droneNotice.clear();
        m_check = StickCheck::None;
        return {stopSending(), {Command::Kind::Release, {}, {}},
                log(QStringLiteral("rc_back_to_failsafe"), QStringLiteral("pilot's choice"))};
    }

    /// The pilot picks limited mode or Loiter by hand. Loiter
    /// needs a good GPS. The choice holds until the GPS changes again.
    QList<Command> setLimited(bool limited)
    {
        if (m_state != State::GcsFlying || m_onPad || (!limited && !m_gpsGood))
            return {};
        m_limited = limited;
        if (limited)
            noStabilizeOnTheGround();
        m_pilotHold = true;
        m_droneNotice.clear();
        return {setMode(m_now, flyingMode()),
                log(limited ? QStringLiteral("rc_limited_on") : QStringLiteral("rc_limited_off"),
                    QStringLiteral("pilot's choice"))};
    }

    /// AltHold or Stabilize for this RC loss only; the saved choice stays. If
    /// limited mode is being flown, the copter is switched now.
    QList<Command> useLimitedMode(const QString &mode)
    {
        const QString want = mode == kStabilize ? kStabilize : kAltHold;
        if (want == m_limitedMode || (m_state != State::RcLost && m_state != State::GcsFlying))
            return {};
        if (m_state == State::GcsFlying && m_landed && want == kStabilize)
            return {};
        m_limitedMode = want;
        if (m_state != State::GcsFlying || !m_limited || m_landing != Landing::None
                || !m_droneNotice.isEmpty() || m_handover == HandoverReason::ModeSwitch)
            return {};
        m_message = QStringLiteral("Limited mode is now %1. %2").arg(shortName(want), limitedHint(want));
        return {setMode(m_now, want),
                log(QStringLiteral("rc_limited_mode"), QStringLiteral("%1, pilot's choice").arg(shortName(want)))};
    }

    void clearMessage() { m_message.clear(); }

    /// Back to Normal. A landing in progress is left alone: it is not tied
    /// to the RC failsafe.
    void reset()
    {
        m_state = State::Normal;
        m_askOpen = false;
        m_handover = HandoverReason::None;
        m_handoverMode.clear();
        m_droneNotice.clear();
        m_limited = false;
        m_limitedMode = m_savedLimitedMode;
        m_message.clear();
        m_pilotHold = false;
        m_gpsGoodSinceMs = -1;
        m_check = StickCheck::None;
        m_checkThrottle = NAN;
        m_gcsFading = false;
        m_retryMode.clear();
        m_lostFromMode.clear();
        m_failsafeMode.clear();
        m_gcsSetMode = false;
        m_missionContinued = false;
        m_wholeFlight = false;
        m_starting = false;
        m_onPad = false;
    }

private:
    /// Armed on the ground in GCS mode: ask for Loiter, and only once the
    /// copter reports it start sending. Our neutral throttle is mid-stick; in
    /// Stabilize that is hover power and it would jump off the ground.
    QList<Command> wholeFlightStep(const Inputs &in)
    {
        QList<Command> out;
        if (!in.linkUp)
            return out;
        const bool justArmed = in.armed && m_disarmedSeen;
        m_disarmedSeen = !in.armed;
        if (m_starting) {
            QString why;
            if (!in.armed)
                why = QStringLiteral("disarmed");
            else if (!in.landed)
                why = QStringLiteral("the remote took off");
            else if (!in.gpsGood)
                why = QStringLiteral("GPS not good (%1)").arg(in.gpsWhy);
            else if (in.nowMs - m_startedAtMs > kStartWaitMs)
                why = QStringLiteral("the drone did not switch to Loiter");
            if (!why.isEmpty()) {
                m_starting = false;
                m_retryMode.clear();
                m_message = QStringLiteral("Not flying from the GCS: %1. The remote has control.").arg(why);
                out << log(QStringLiteral("gcs_flight_refused"), why);
            } else if (in.mode == kLoiter) {
                m_starting = false;
                out << beginWholeFlight(false, QStringLiteral("on the ground"));
                m_onPad = true;
            } else {
                out << modeRetryStep(in);
            }
            return out;
        }
        if (justArmed && in.gcsMode && in.landed && m_state == State::Normal) {
            m_starting = true;
            m_startedAtMs = in.nowMs;
            m_message = QStringLiteral("Switching to Loiter before the GCS takes the controls.");
            if (in.mode != kLoiter)
                out << setMode(in.nowMs, kLoiter);
        } else if (m_onPad && !in.landed) {
            m_onPad = false;    // in the air some other way: the pad must work
        }
        return out;
    }

    QList<Command> beginWholeFlight(bool limited, const QString &how)
    {
        m_state = State::GcsFlying;
        m_wholeFlight = true;
        m_limited = limited;
        m_message.clear();
        m_remoteSeen = m_remoteAsked = false;
        m_pilotHold = false;
        m_gpsGoodSeen = m_gpsGood;
        m_gpsGoodSinceMs = m_gpsGood ? m_now : -1;
        QList<Command> out{startSending()};
        if (m_lastMode != flyingMode())
            out << setMode(m_now, flyingMode());
        out << log(QStringLiteral("gcs_flight"), QStringLiteral("%1, %2").arg(how, shortName(flyingMode())));
        return out;
    }

    /// Letting go in Stabilize is hover power: never while it stands on the ground.
    void noStabilizeOnTheGround()
    {
        if (m_landed)
            m_limitedMode = kAltHold;
    }

    void startLanding(Landing kind)
    {
        m_landing = kind;
        m_landModeSeen = false;
        m_landAskedMs = m_now;
        m_gotoTries = 0;
        m_gotoBestM = NAN;
        m_gotoBestAtMs = m_now;
        if (m_state == State::RcLost) {
            m_gcsSetMode = true;
            m_askOpen = false;      // landing answers the RC-lost question
        }
    }

    /// Guided reached -> send the point; there and slow -> LAND; landed ->
    /// done. Any other mode once ours was reached means someone else took
    /// over (the pilot's switch, a failsafe): stop and say so.
    QList<Command> landingStep(const Inputs &in)
    {
        QList<Command> out;
        if (m_landing == Landing::None || !in.linkUp)
            return out;     // with no link the mode we see is stale: decide nothing
        if (!in.armed) {
            out << log(QStringLiteral("gcs_land_done"), QStringLiteral("landed and disarmed"));
            m_landing = Landing::None;
            m_landMessage = QStringLiteral("Landed.");
            return out;
        }
        auto stop = [&](const QString &why) {
            m_landing = Landing::None;
            m_retryMode.clear();
            m_landMessage = QStringLiteral("Landing stopped: %1.").arg(why);
            out << log(QStringLiteral("gcs_land_stopped"), why);
        };
        const QString want = m_landing == Landing::GoingTo ? kGuided : kLand;
        if (in.mode != want) {
            if (m_landModeSeen)
                stop(QStringLiteral("the drone switched to %1").arg(in.mode));
            else if (in.nowMs - m_landAskedMs > kLandModeWaitMs)
                stop(QStringLiteral("the drone did not switch to %1").arg(want));
            return out;
        }
        m_landModeSeen = true;
        if (m_landing == Landing::Landing)
            return out;

        const double d = distanceM(in.lat, in.lon, m_landLat, m_landLon);
        if (std::isfinite(d) && (!std::isfinite(m_gotoBestM) || d < m_gotoBestM - kGoToProgressM)) {
            m_gotoBestM = d;
            m_gotoBestAtMs = in.nowMs;
        }
        if (m_gotoTries == 0 || in.nowMs - m_gotoBestAtMs > kGoToStallMs) {
            // First time, or a go-to that seems to have been lost on the way.
            if (m_gotoTries >= kGoToTries) {
                stop(QStringLiteral("it is not flying to the point"));
                return out;
            }
            ++m_gotoTries;
            m_gotoBestAtMs = in.nowMs;
            Command c{Command::Kind::GoTo, {}, {}};
            c.lat = m_landLat;
            c.lon = m_landLon;
            out << c;
            if (m_gotoTries > 1)
                out << log(QStringLiteral("gcs_land_goto_again"), QStringLiteral("no progress; request %1 of %2").arg(m_gotoTries).arg(kGoToTries));
        }
        const bool slow = !std::isfinite(in.groundSpeedMs) || in.groundSpeedMs <= kLandArriveSpeedMs;
        if (std::isfinite(d) && d <= kLandArriveM && slow) {
            m_landing = Landing::Landing;
            m_landModeSeen = false;
            m_landAskedMs = in.nowMs;
            m_landMessage = QStringLiteral("Landing.");
            out << setMode(in.nowMs, kLand)
                << log(QStringLiteral("gcs_land"), QStringLiteral("at the point (%1 m off): landing").arg(d, 0, 'f', 1));
        }
        return out;
    }

    /// Link quality from the inputs. Changes are logged once the GCS is involved.
    QList<Command> linkStep(const Inputs &in)
    {
        QList<Command> out;
        LinkQuality q = LinkQuality::Good;
        if (in.linkAgeMs > kLinkStaleMs || !in.linkUp)
            q = LinkQuality::Stale;
        else if (in.linkRttMs > kLinkSlowMs || (std::isfinite(in.linkLossPct) && in.linkLossPct > kLinkLossPct))
            q = LinkQuality::Bad;
        if (q == m_linkQ)
            return out;
        const LinkQuality was = m_linkQ;
        m_linkQ = q;
        if (m_state == State::Normal)
            return out;
        const QString figures = QStringLiteral("round trip %1, %2 % lost")
                .arg(in.linkRttMs >= 0 ? QStringLiteral("%1 ms").arg(in.linkRttMs) : QStringLiteral("not measured"))
                .arg(std::isfinite(in.linkLossPct) ? qRound(in.linkLossPct) : 0);
        if (q == LinkQuality::Stale)
            out << log(QStringLiteral("rc_link_stale"), QStringLiteral("no message for %1 s; controls released")
                                                           .arg(in.linkAgeMs / 1000.0, 0, 'f', 1));
        else if (q == LinkQuality::Bad)
            out << log(QStringLiteral("rc_link_bad"), figures);
        else
            out << log(QStringLiteral("rc_link_ok"), was == LinkQuality::Stale ? QStringLiteral("messages again; ") + figures : figures);
        return out;
    }

    /// A stick check in progress, and a passing one going out of date.
    QList<Command> stickCheckStep(const Inputs &in)
    {
        QList<Command> out;
        if (m_check == StickCheck::Ok && in.nowMs - m_checkAtMs > kCheckValidMs) {
            m_check = StickCheck::None;     // the sticks may have moved since
            return out;
        }
        if (m_check != StickCheck::Checking)
            return out;
        const qint64 age = in.nowMs - m_checkStartMs;
        // A reading different from our own throttle is the remote's, but only
        // if ours had not changed for a round trip before the check; otherwise
        // it could be our old value still on its way back.
        const bool gcsSteady = in.gcsThrottleSinceMs <= m_checkStartMs - rttMs();
        const bool fresh = std::isfinite(in.throttle) && in.throttleAtMs > m_checkStartMs
                && ((gcsSteady && qAbs(in.throttle - in.gcsThrottle) > kOwnThrottleTol)
                    || in.throttleAtMs >= m_checkStartMs + rttMs());
        const bool dropping = std::isfinite(in.climbMs) && in.climbMs < kDropMs;
        QString result;
        if (m_linkQ == LinkQuality::Stale) {
            m_check = StickCheck::NoReading;
            result = QStringLiteral("the link went quiet");
        } else if (dropping) {
            m_check = StickCheck::Bad;
            result = QStringLiteral("dropping at %1 m/s").arg(in.climbMs, 0, 'f', 1);
        } else if (fresh) {
            m_checkThrottle = in.throttle;
            const bool centred = in.throttle >= kThrottleLow && in.throttle <= kThrottleHigh;
            m_check = centred ? StickCheck::Ok : StickCheck::Bad;
            result = QStringLiteral("throttle at %1 %").arg(qRound(in.throttle * 100))
                     + (centred ? QStringLiteral(": centred") : QStringLiteral(": not centred"));
        } else if (age >= rttMs() + kPeekExtraMs) {
            m_check = StickCheck::NoReading;
            result = QStringLiteral("no reading from the remote in %1 s").arg(age / 1000.0, 0, 'f', 1);
        } else {
            return out;
        }
        m_checkAtMs = in.nowMs;
        out << Command{Command::Kind::PeekEnd, {}, {}};
        out << log(QStringLiteral("rc_stick_check_result"), result);
        return out;
    }

    /// The hand-over question changed: any check result no longer applies.
    QList<Command> clearCheck()
    {
        QList<Command> out;
        if (m_check == StickCheck::Checking)
            out << Command{Command::Kind::PeekEnd, {}, {}};
        m_check = StickCheck::None;
        m_checkThrottle = NAN;
        return out;
    }

    /// While the GCS flies, the mode follows the GPS: limited mode as soon as it
    /// cannot hold Loiter, Loiter once it has been good for kGpsGoodForMs.
    /// Left alone during a landing, while the remote's mode switch is being
    /// asked about, after the copter chose a mode itself, and after the pilot
    /// picked one by hand (until the GPS changes again).
    QList<Command> gpsAutoMode(const Inputs &in)
    {
        QList<Command> out;
        if (in.gpsGood != m_gpsGoodSeen) {
            m_gpsGoodSeen = in.gpsGood;
            m_pilotHold = false;
            m_gpsGoodSinceMs = in.gpsGood ? in.nowMs : -1;
        }
        if (m_onPad || m_pilotHold || m_landing != Landing::None || !m_droneNotice.isEmpty()
                || m_handover == HandoverReason::ModeSwitch)
            return out;
        if (!m_limited && !in.gpsGood) {
            m_limited = true;
            noStabilizeOnTheGround();
            const QString name = shortName(m_limitedMode);
            m_message = QStringLiteral("GPS unreliable (%1): switched to %2. %3")
                            .arg(in.gpsWhy, name, limitedHint(m_limitedMode));
            out << setMode(in.nowMs, m_limitedMode);
            out << log(QStringLiteral("rc_gps_auto"), QStringLiteral("GPS unreliable (%1): %2").arg(in.gpsWhy, name));
        } else if (m_limited && in.gpsGood && m_gpsGoodSinceMs >= 0
                   && in.nowMs - m_gpsGoodSinceMs >= kGpsGoodForMs) {
            m_limited = false;
            m_message = QStringLiteral("GPS good again: switched to Loiter. It holds its position.");
            out << setMode(in.nowMs, kLoiter);
            out << log(QStringLiteral("rc_gps_auto"), QStringLiteral("GPS good for %1 s: Loiter").arg(kGpsGoodForMs / 1000));
        }
        return out;
    }

    /// Repeat a mode request that has not shown up, while the copter is still
    /// in the mode it was in when we asked. A change by anyone else ends it.
    QList<Command> modeRetryStep(const Inputs &in)
    {
        QList<Command> out;
        if (m_retryMode.isEmpty())
            return out;
        if (in.mode == m_retryMode || in.mode != m_retryFrom) {
            m_retryMode.clear();
            return out;
        }
        if (in.nowMs - m_requestedAtMs < kModeRetryMs)
            return out;
        if (m_retryTries >= kModeTries) {
            out << log(QStringLiteral("rc_mode_failed"), QStringLiteral("%1 not reached after %2 requests").arg(m_retryMode).arg(m_retryTries));
            m_message = QStringLiteral("The drone did not switch to %1. Check the link; choose it again from the banner.").arg(m_retryMode);
            m_retryMode.clear();
            return out;
        }
        const QString mode = m_retryMode;
        const QString from = m_retryFrom;
        const int tries = m_retryTries + 1;
        out << setMode(in.nowMs, mode);
        m_retryFrom = from;
        m_retryTries = tries;
        out << log(QStringLiteral("rc_mode_retry"), QStringLiteral("%1 not reached; request %2 of %3").arg(mode).arg(tries).arg(kModeTries));
        return out;
    }

    static Command log(const QString &event, const QString &detail) { return {Command::Kind::Log, event, detail}; }
    static Command startSending() { return {Command::Kind::StartSending, {}, {}}; }
    static Command stopSending() { return {Command::Kind::StopSending, {}, {}}; }
    Command setMode(qint64 nowMs, const QString &mode)
    {
        m_requestedMode = mode;
        m_requestedAtMs = nowMs;
        m_retryMode = mode;
        m_retryFrom = m_lastMode;
        m_retryTries = 1;
        return {Command::Kind::SetMode, mode, {}};
    }

    State m_state = State::Normal;
    qint64 m_now = 0;
    QString m_message;

    // What the copter last reported
    QString m_lastMode;
    QString m_prevMode;
    qint64 m_modeChangedAtMs = -1;
    bool m_rcHealthy = false;
    bool m_rcSeenHealthy = false;
    bool m_gpsGood = false;
    bool m_gpsGoodSeen = true;      // GPS state at the last automatic-mode decision
    qint64 m_gpsGoodSinceMs = -1;   // when the GPS last turned good, -1 = not good
    QString m_gpsWhy;
    bool m_armed = false;
    double m_lat = NAN;
    double m_lon = NAN;

    // RC lost
    LostReason m_lostReason = LostReason::RcSignal;
    bool m_askOpen = false;
    qint64 m_lostAtMs = 0;
    QString m_lostFromMode;
    QString m_failsafeMode;         // the mode the copter's RC failsafe chose
    bool m_gcsSetMode = false;      // we changed the mode since the loss
    bool m_missionContinued = false;
    bool m_gcsFading = false;       // we just stopped sending; the RC bit may still be ours
    qint64 m_gcsStoppedMs = 0;

    // Flying from the GCS
    bool m_limited = false;         // flying in the limited mode
    QString m_limitedMode = kAltHold;       // for this RC loss
    QString m_savedLimitedMode = kAltHold;  // this aircraft's setting
    bool m_pilotHold = false;       // the pilot chose the mode: no automatic switch until the GPS changes
    QString m_droneNotice;
    qint64 m_noticeAtMs = 0;
    bool m_remoteSeen = false;      // the remote showed it is alive
    bool m_remoteAsked = false;     // and we asked about it

    // Flying the whole flight
    bool m_gcsMode = false;
    bool m_landed = false;
    bool m_wholeFlight = false;
    bool m_disarmedSeen = false;    // so connecting to a flying copter is not "just armed"
    bool m_starting = false;
    qint64 m_startedAtMs = 0;
    bool m_onPad = false;

    // Hand-over
    HandoverReason m_handover = HandoverReason::None;
    QString m_handoverMode;
    StickCheck m_check = StickCheck::None;
    double m_checkThrottle = NAN;
    qint64 m_checkStartMs = 0;
    qint64 m_checkAtMs = 0;
    qint64 m_watchStartMs = 0;

    // Mode requests
    QString m_requestedMode;
    qint64 m_requestedAtMs = -1;
    QString m_retryMode;            // "" = nothing to repeat
    QString m_retryFrom;
    int m_retryTries = 0;

    // Link
    LinkQuality m_linkQ = LinkQuality::Good;
    qint64 m_rttMs = kRttDefaultMs;
    qint64 m_measuredRttMs = -1;

    // Landing
    Landing m_landing = Landing::None;
    QString m_landMessage;
    double m_landAtMaxM = kLandAtMaxM;
    double m_landLat = NAN;
    double m_landLon = NAN;
    bool m_landModeSeen = false;    // Guided/Land was reached at least once
    qint64 m_landAskedMs = 0;
    int m_gotoTries = 0;
    double m_gotoBestM = NAN;       // closest we have been to the point
    qint64 m_gotoBestAtMs = 0;
};

} // namespace RcFailsafe
