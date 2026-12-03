// What the GCS does when the RC remote's signal is lost (Phase 2, GCS
// failsafe). This decides; RcFailsafeController reads the copter and carries
// out the commands it returns.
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
// Rules (PHASE2_PLAN.md, proven in SITL step 1):
// - The GCS never takes control on its own: RcLost only asks.
// - While the GCS flies it sends its controls (MANUAL_CONTROL) continuously;
//   the copter's own failsafe clears on them.
// - The remote's mode switch still changes the mode while the GCS flies; that
//   is a request to hand over, not a hand-over: the GCS keeps the sticks until
//   the waiver is ticked.
// - A mode change the GCS did not ask for, with RC still lost, is the copter's
//   own doing (EKF failsafe -> LAND, battery failsafe): shown as a notice.
// - The GCS cannot see the remote's sticks while it flies; after the hand-over
//   it watches for 3 s and takes control back if the throttle is far from the
//   middle or the copter drops.
// - While the GCS flies, ArduPilot's RC health bit says "healthy" even with the
//   remote still gone (it only means "not in RC failsafe", and the GCS
//   controls clear the failsafe; SITL step 3). So "the remote is back" is
//   read from what only a live remote does: a switch on channels 5-16 moving
//   (the GCS overrides only 1-4), or RSSI rising. The remote's pilot asks for
//   control by flipping a switch.
// - Limited mode (step 4): while the GCS flies in Loiter and the GPS becomes
//   unreliable, the GCS offers AltHold (holds height, drifts with the wind);
//   while it flies limited and the GPS is trusted again, it offers Loiter.
//   It never switches by itself: the pilot confirms each. Declining an offer
//   holds until the GPS changes again. The pilot can also choose either at
//   any time (Loiter only with a good GPS: ArduPilot refuses it otherwise).
// - The stick check (step 5): the GCS cannot see the remote's sticks while
//   it flies, so before a hand-over it peeks: MANUAL_CONTROL with the
//   throttle "released" (z = INT16_MAX, ArduPilot's manual_override) gives
//   only the throttle to the remote, briefly, and RC_CHANNELS
//   then shows the remote's real throttle. A reading that differs from the
//   GCS's own throttle is the remote's and ends the peek at once; one equal
//   to it counts only after the link's round trip (measured from the GCS's
//   own mode requests; kRttDefaultMs until then), since it may still be the
//   GCS's. The copter dropping ends it too; no reading within the round trip
//   + kPeekExtraMs is "no reading". The hand-over needs a passing check from
//   the last kCheckValidMs.
// - The link (step 6): from RC loss on, the GCS measures the round trip
//   (TIMESYNC once a second; LinkMeter), the packets lost over the last
//   kLossWindowMs and the age of the newest message. Slow (round trip above
//   kLinkSlowMs) or lossy (above kLinkLossPct) is "bad": an amber warning.
//   No message for kLinkStaleMs is "stale": the GCS sends neutral controls
//   (the copter holds) and greys its controls out until messages arrive
//   again; a stick check in progress ends. Each change is logged. The
//   measured round trip replaces the mode-change estimate in the stick check.
// - After the GCS stops flying (give back, GCS link lost) the RC health bit
//   still reads "healthy" until the copter's own RC failsafe trips again
//   (RC_FS_TIMEOUT after the last GCS control; SITL step 7). So it means "the
//   remote is back" only once it has gone unhealthy since, or after it has
//   stayed healthy for RC_FS_TIMEOUT + kGcsFadeMarginMs (a real remote).
// - The remote's mode switch can show in RC_CHANNELS after the mode change
//   shows in the heartbeat; a "the copter chose X" seen within kSwitchLagMs
//   before the switch moves is the remote's request after all (SITL step 7).
// - QGC never repeats a mode command (MAV_CMD_DO_SET_MODE; its own safety
//   rule), so on a lossy link a mode the pilot confirmed may never arrive
//   (SITL step 7: AltHold lost at 10 % loss). The flow repeats it every
//   kModeRetryMs (longer than QGC's 3 s wait for the answer, which refuses a
//   second identical command meanwhile), kModeTries in all, and only while
//   the copter is still in the mode it was in when asked: a change by the
//   copter or the remote is never fought. Each repeat is logged.
//
// Header-only and no QObject: tested directly (RcFailsafeFlowTest).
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

/// Why RcLost is showing (what the dialog says).
enum class LostReason { RcSignal, GcsLink };

/// What the GCS offers because of the GPS while it flies.
enum class GpsOffer { None, Limited, Loiter };

/// The check of the remote's throttle before a hand-over.
enum class StickCheck { None, Checking, Ok, Bad, NoReading };

/// The GCS link while the GCS is involved (step 6).
enum class LinkQuality { Good, Bad, Stale };

/// What the copter reports, sampled a few times a second.
struct Inputs {
    qint64 nowMs = 0;
    bool linkUp = false;       ///< the copter's heartbeats are arriving
    bool armed = false;
    bool rcKnown = false;      ///< SYS_STATUS has arrived on this connection
    bool rcHealthy = false;    ///< SYS_STATUS: RC receiver healthy
    QString mode;              ///< the copter's flight mode name, as QGC names it
    bool gpsGood = false;      ///< good enough to hold position (Loiter)
    QString gpsWhy;            ///< why it is not ("too few satellites"), for the log
    double throttle = NAN;     ///< remote throttle 0..1 from RC_CHANNELS (only real while the GCS is not flying, or peeking)
    qint64 throttleAtMs = -1;  ///< when that RC_CHANNELS reading arrived (-1 = never)
    /// The throttle the GCS itself puts on that channel, as `throttle` would
    /// read it (0.5 = its throttle stick centred).
    double gcsThrottle = 0.5;
    /// Since when the GCS has sent that throttle: readings in flight from
    /// before may still show its previous one (review of step 5).
    qint64 gcsThrottleSinceMs = 0;
    qint64 linkRttMs = -1;     ///< measured round trip (TIMESYNC), -1 = not measured
    double linkLossPct = NAN;  ///< packets lost over the last kLossWindowMs
    qint64 linkAgeMs = -1;     ///< age of the newest message from the copter, -1 = none yet
    qint64 rcFsTimeoutMs = 1000; ///< RC_FS_TIMEOUT: no new RC or GCS control this long = the copter's RC failsafe
    double climbMs = NAN;      ///< vertical speed, + UP (GLOBAL_POSITION_INT vz is + down: see climbFromNedVz)
    /// While the GCS flies: a switch on channels 5-16 moved (or RSSI rose)
    /// since the GCS took control: the remote is alive.
    bool remoteMoved = false;
    /// While the GCS flies: the flight-mode switch channel changed position.
    bool modeSwitchMoved = false;
};

/// What the controller must do.
struct Command {
    /// PeekStart/PeekEnd: release only the throttle to the remote / take it back.
    enum class Kind { SetMode, StartSending, StopSending, Release, Log, PeekStart, PeekEnd };
    Kind kind;
    QString text;              ///< mode name, or the event name for Log
    QString detail;            ///< Log only
};

inline const QString kLoiter = QStringLiteral("Loiter");
inline const QString kAltHold = QStringLiteral("Altitude Hold");

constexpr qint64 kWatchMs = 3000;        ///< after a hand-over
constexpr qint64 kOwnModeMs = 5000;      ///< a mode change this soon after our request is ours
constexpr double kThrottleLow = 0.30;    ///< hand-over watch: below this the copter would descend
constexpr double kThrottleHigh = 0.70;   ///< above this it would climb
constexpr double kDropMs = -1.5;         ///< sinking faster than this during the watch
constexpr qint64 kRttDefaultMs = 1000;   ///< link round trip assumed until measured
constexpr qint64 kRttMaxMs = 3000;
constexpr qint64 kPeekExtraMs = 1000;    ///< after the round trip, wait this long for a reading
constexpr double kOwnThrottleTol = 0.02; ///< a reading this close to the GCS's own throttle may be the GCS's
constexpr qint64 kRttMarginMs = 200;     ///< added to a measured round trip (the copter's stream timing)
constexpr qint64 kLinkSlowMs = 500;      ///< round trip above this: the link is bad
constexpr double kLinkLossPct = 5.0;     ///< packets lost above this: the link is bad
constexpr qint64 kLinkStaleMs = 1000;    ///< no message for this long: stale, controls released
constexpr qint64 kLossWindowMs = 5000;
constexpr qint64 kGcsFadeMarginMs = 2000; ///< after the GCS stops: RC healthy this long past RC_FS_TIMEOUT = the remote
constexpr qint64 kSwitchLagMs = 2000;    ///< the mode switch seen this long after the mode change still counts
constexpr qint64 kModeRetryMs = 3500;    ///< repeat a mode request not reached after this long
constexpr int kModeTries = 3;

/// The link's round trip (TIMESYNC requests and their echoes) and recent loss
/// (MAVLink sequence counts). Pure; the controller feeds it.
class LinkMeter {
public:
    /// A TIMESYNC request is sent now: returns its ts1 (unique).
    qint64 request(qint64 nowMs)
    {
        const qint64 ts1 = nowMs * 1000000 + (++m_seq % 1000000);
        m_pending.append({ts1, nowMs});
        while (m_pending.size() > 10)
            m_pending.removeFirst();
        return ts1;
    }
    /// A TIMESYNC answer (tc1 != 0) echoing ts1 arrived now; false if not ours.
    bool reply(qint64 ts1, qint64 nowMs)
    {
        for (int i = 0; i < m_pending.size(); ++i) {
            if (m_pending.at(i).first != ts1)
                continue;
            m_samples.append(nowMs - m_pending.at(i).second);
            while (m_samples.size() > 5)
                m_samples.removeFirst();
            m_pending.remove(0, i + 1);           // older requests will not count any more
            return true;
        }
        return false;
    }
    /// The slowest of the last 5 round trips (cautious), -1 before any.
    qint64 rttMs() const
    {
        qint64 r = -1;
        for (qint64 v : m_samples)
            r = qMax(r, v);
        return r;
    }
    /// Running message counts (received, lost) now.
    void counts(quint64 received, quint64 lost, qint64 nowMs)
    {
        m_counts.append({nowMs, {received, lost}});
        while (m_counts.size() > 2 && nowMs - m_counts.at(1).first >= kLossWindowMs)
            m_counts.removeFirst();
    }
    /// Lost / (lost + received) over the window, NaN before two counts.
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
    QList<QPair<qint64, qint64>> m_pending;    ///< ts1, sent at
    QList<qint64> m_samples;
    QList<QPair<qint64, QPair<quint64, quint64>>> m_counts;
    qint64 m_seq = 0;
};
constexpr qint64 kCheckValidMs = 15000;  ///< a passing check allows the hand-over this long

/// GLOBAL_POSITION_INT's vz (TelemetryBridge::verticalSpeed) is NED, + down
/// (ArduPilot: "Z speed cm/s (+ve Down)"); the flow's climb is + up.
inline double climbFromNedVz(double vzDownMs) { return std::isfinite(vzDownMs) ? -vzDownMs : NAN; }

class Flow {
public:
    State state() const { return m_state; }
    LostReason lostReason() const { return m_lostReason; }
    bool askOpen() const { return m_askOpen; }                 ///< the RC-lost dialog is up
    HandoverReason handover() const { return m_handover; }     ///< the hand-over dialog is up (None = closed)
    QString handoverMode() const { return m_handoverMode; }    ///< the mode the remote's switch chose
    QString droneModeNotice() const { return m_droneNotice; }  ///< the copter changed mode on its own ("" = none)
    bool limited() const { return m_limited; }                 ///< flying in AltHold (GPS not trusted)
    GpsOffer gpsOffer() const { return m_gpsOffer; }           ///< limited mode / Loiter offered (None = no)
    StickCheck stickCheck() const { return m_check; }
    double stickCheckThrottle() const { return m_checkThrottle; } ///< the remote's throttle 0..1 the check read (NaN = none)
    /// The round trip the stick check allows for: measured + a margin, else the mode-change estimate.
    qint64 rttMs() const { return m_measuredRttMs >= 0 ? qMin(kRttMaxMs, m_measuredRttMs + kRttMarginMs) : m_rttMs; }
    LinkQuality linkQuality() const { return m_linkQ; }
    QString message() const { return m_message; }             ///< last thing to tell the pilot ("" = none)
    qint64 watchLeftMs(qint64 nowMs) const
    {
        return m_state == State::Watch ? qMax<qint64>(0, kWatchMs - (nowMs - m_watchStartMs)) : 0;
    }

    /// Feed the copter's latest state; returns what to do.
    QList<Command> update(const Inputs &in)
    {
        QList<Command> out;
        m_now = in.nowMs;
        const bool modeChanged = !m_lastMode.isEmpty() && in.mode != m_lastMode;
        const bool modeOurs = modeChanged && in.mode == m_requestedMode && in.nowMs - m_requestedAtMs <= kOwnModeMs;
        const bool rcWasHealthy = m_rcHealthy;
        if (in.rcKnown && in.linkUp)
            m_rcHealthy = in.rcHealthy;
        if (in.rcKnown && in.rcHealthy && in.linkUp)
            m_rcSeenHealthy = true;
        if (!in.mode.isEmpty())
            m_lastMode = in.mode;
        if (modeOurs)          // asked -> reported: the link's round trip (an upper bound)
            m_rttMs = qBound<qint64>(0, in.nowMs - m_requestedAtMs, kRttMaxMs);
        m_gpsGood = in.gpsGood;
        m_gpsWhy = in.gpsWhy;
        if (in.linkRttMs >= 0)
            m_measuredRttMs = in.linkRttMs;
        out << linkStep(in);

        // Disarmed (landed, or the link came back after it landed): over.
        if (!in.armed && in.linkUp && m_state != State::Normal) {
            if (m_state == State::GcsFlying || m_state == State::Watch)
                out << stopSending();
            out << log(QStringLiteral("rc_failsafe_end"), QStringLiteral("disarmed"));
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
                out << log(QStringLiteral("rc_lost"), QStringLiteral("mode %1").arg(in.mode));
            }
            break;

        case State::RcLost:
            if (in.rcKnown && in.linkUp && !in.rcHealthy)
                m_gcsFading = false;       // the copter's failsafe is back on: the bit means the remote again
            if (m_gcsFading && in.nowMs - m_gcsStoppedMs >= in.rcFsTimeoutMs + kGcsFadeMarginMs)
                m_gcsFading = false;       // still healthy long after the GCS stopped: a remote is sending
            if (in.linkUp && in.rcKnown && in.rcHealthy && !m_gcsFading) {
                out << log(QStringLiteral("rc_restored"), QStringLiteral("the remote has control (mode %1)").arg(in.mode));
                reset();
                m_message = QStringLiteral("RC signal is back: the remote has control.");
            }
            break;

        case State::GcsFlying:
            if (!in.linkUp) {
                // The controls stop reaching the copter; with no new one for
                // RC_FS_TIMEOUT its own RC failsafe acts again (SITL step 6). Stop and ask once the link is back.
                out << stopSending();
                out << log(QStringLiteral("rc_gcs_link_lost"), QString());
                m_state = State::RcLost;
                m_lostReason = LostReason::GcsLink;
                m_gcsFading = true;
                m_gcsStoppedMs = in.nowMs;
                m_retryMode.clear();
                m_askOpen = true;
                m_handover = HandoverReason::None;
                m_droneNotice.clear();
                m_gpsOffer = GpsOffer::None;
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
            // The mode switch showing up just after the mode change: the remote's request after all.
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
            out << gpsOffers(in);
            break;

        case State::Watch: {
            const bool throttleBad = std::isfinite(in.throttle)
                    && (in.throttle < kThrottleLow || in.throttle > kThrottleHigh);
            const bool dropping = std::isfinite(in.climbMs) && in.climbMs < kDropMs;
            if (!in.linkUp) {
                // Nothing to watch with: the remote flies.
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
                // The remote is still there: ask again (the dialog says to centre the sticks).
                if (m_rcHealthy) {
                    m_handover = HandoverReason::RcBack;
                    m_remoteSeen = m_remoteAsked = true;
                } else {
                    m_remoteSeen = m_remoteAsked = false;
                }
                out << startSending();
                out << setMode(in.nowMs, m_limited ? kAltHold : kLoiter);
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

    // ---- the pilot's answers

    /// RC-lost dialog: "Let the failsafe continue". The banner stays.
    QList<Command> letFailsafeContinue()
    {
        if (m_state != State::RcLost)
            return {};
        m_askOpen = false;
        return {log(QStringLiteral("rc_failsafe_continues"), QStringLiteral("pilot's choice"))};
    }

    /// The banner's "Fly from the GCS": ask again.
    void reopenAsk()
    {
        if (m_state == State::RcLost)
            m_askOpen = true;
    }

    /// Confirmed "Fly from the GCS". limited = AltHold (GPS not trusted).
    QList<Command> takeControl(bool limited)
    {
        if (m_state != State::RcLost)
            return {};
        m_state = State::GcsFlying;
        m_askOpen = false;
        m_limited = limited;
        m_message.clear();
        m_remoteSeen = m_remoteAsked = false;
        m_gpsOffer = GpsOffer::None;
        m_gpsDeclined = false;
        return {startSending(), setMode(m_now, limited ? kAltHold : kLoiter),
                log(QStringLiteral("rc_gcs_control"), limited ? QStringLiteral("limited mode (AltHold)")
                                                              : QStringLiteral("Loiter"))};
    }

    /// Hand-over dialog: "Check the remote's throttle". Releases only the
    /// throttle to the remote until a fresh reading arrives (the round trip + kPeekExtraMs at most).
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

    /// Hand-over dialog: the waiver ticked, by `pilot`.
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
        m_gpsOffer = GpsOffer::None;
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
            out << setMode(m_now, m_limited ? kAltHold : kLoiter);
        out << log(QStringLiteral("rc_gcs_keeps_control"),
                   m_handover == HandoverReason::ModeSwitch ? QStringLiteral("after the mode switch") : QStringLiteral("RC back"));
        m_handover = HandoverReason::None;
        m_remoteAsked = true;          // asked once; a mode-switch flip still asks again
        return out;
    }

    /// Notice "the copter switched to X": fly on in Loiter/AltHold, or accept it.
    QList<Command> answerDroneMode(bool resume, bool limited)
    {
        if (m_state != State::GcsFlying || m_droneNotice.isEmpty())
            return {};
        if (resume && !limited && !m_gpsGood)
            return {};                            // Loiter needs a good GPS (ArduPilot would refuse it)
        QList<Command> out;
        if (resume) {
            m_limited = limited;
            out << setMode(m_now, limited ? kAltHold : kLoiter);
        }
        // The notice already asked about the mode: no second offer on top of
        // it, and none after "Let it" (the copter's own choice, e.g. LAND).
        m_gpsOffer = GpsOffer::None;
        m_gpsDeclined = true;
        out << log(QStringLiteral("rc_drone_mode_answer"),
                   resume ? QStringLiteral("back to %1").arg(limited ? kAltHold : kLoiter)
                          : QStringLiteral("accepted %1").arg(m_droneNotice));
        m_droneNotice.clear();
        return out;
    }

    /// The banner's "Give back to the failsafe": stop flying; the copter's own
    /// RC failsafe acts again once the controls stop arriving.
    QList<Command> giveBackToFailsafe()
    {
        if (m_state != State::GcsFlying)
            return {};
        m_state = State::RcLost;
        m_lostReason = LostReason::RcSignal;
        m_askOpen = false;
        m_gcsFading = true;               // the RC bit stays "healthy" until the copter's failsafe trips
        m_gcsStoppedMs = m_now;
        m_retryMode.clear();
        m_handover = HandoverReason::None;
        m_droneNotice.clear();
        m_gpsOffer = GpsOffer::None;
        m_check = StickCheck::None;
        return {stopSending(), {Command::Kind::Release, {}, {}},
                log(QStringLiteral("rc_back_to_failsafe"), QStringLiteral("pilot's choice"))};
    }

    /// The pilot's choice of limited mode (AltHold) or Loiter while the GCS
    /// flies: from a GPS offer, or on their own. Loiter needs a good GPS.
    QList<Command> setLimited(bool limited)
    {
        if (m_state != State::GcsFlying || (!limited && !m_gpsGood))
            return {};
        const bool fromOffer = m_gpsOffer != GpsOffer::None;
        m_limited = limited;
        m_gpsOffer = GpsOffer::None;
        m_gpsDeclined = false;
        m_droneNotice.clear();
        return {setMode(m_now, limited ? kAltHold : kLoiter),
                log(limited ? QStringLiteral("rc_limited_on") : QStringLiteral("rc_limited_off"),
                    fromOffer ? (limited ? QStringLiteral("GPS unreliable: %1").arg(m_gpsWhy)
                                         : QStringLiteral("GPS good again"))
                              : QStringLiteral("pilot's choice"))};
    }

    /// "Stay in Loiter" / "Stay limited": no offer again until the GPS changes.
    QList<Command> declineGpsOffer()
    {
        if (m_state != State::GcsFlying || m_gpsOffer == GpsOffer::None)
            return {};
        const bool wasLimited = m_gpsOffer == GpsOffer::Limited;
        m_gpsOffer = GpsOffer::None;
        m_gpsDeclined = true;
        return {log(QStringLiteral("rc_gps_offer_declined"),
                    wasLimited ? QStringLiteral("stays in Loiter with an unreliable GPS")
                               : QStringLiteral("stays limited with a good GPS"))};
    }

    void clearMessage() { m_message.clear(); }

    /// New connection: forget everything.
    void reset()
    {
        m_state = State::Normal;
        m_askOpen = false;
        m_handover = HandoverReason::None;
        m_handoverMode.clear();
        m_droneNotice.clear();
        m_limited = false;
        m_message.clear();
        m_gpsOffer = GpsOffer::None;
        m_gpsDeclined = false;
        m_check = StickCheck::None;
        m_checkThrottle = NAN;
        m_gcsFading = false;
        m_retryMode.clear();
    }

private:
    /// The link's quality from the inputs; changes logged while the GCS is involved.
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

    /// GcsFlying: the peek in progress, and a passing check going stale.
    QList<Command> stickCheckStep(const Inputs &in)
    {
        QList<Command> out;
        if (m_check == StickCheck::Ok && in.nowMs - m_checkAtMs > kCheckValidMs) {
            m_check = StickCheck::None;              // the sticks may have moved since: check again
            return out;
        }
        if (m_check != StickCheck::Checking)
            return out;
        const qint64 age = in.nowMs - m_checkStartMs;
        // A reading unlike the GCS's own throttle is the remote's at once, but
        // only if the GCS's throttle had been steady for a round trip before
        // the check: else it may be the GCS's previous one still in flight.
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
            return out;                               // still peeking
        }
        m_checkAtMs = in.nowMs;
        out << Command{Command::Kind::PeekEnd, {}, {}};
        out << log(QStringLiteral("rc_stick_check_result"), result);
        return out;
    }

    /// A new hand-over question, or none: any check is void (ends a peek).
    QList<Command> clearCheck()
    {
        QList<Command> out;
        if (m_check == StickCheck::Checking)
            out << Command{Command::Kind::PeekEnd, {}, {}};
        m_check = StickCheck::None;
        m_checkThrottle = NAN;
        return out;
    }

    /// GcsFlying: offer limited mode when the GPS goes bad in Loiter, Loiter
    /// when it is good again in limited mode; withdraw an offer the GPS no
    /// longer supports. Declined holds until the GPS changes.
    QList<Command> gpsOffers(const Inputs &in)
    {
        QList<Command> out;
        if (in.gpsGood != m_gpsGoodSeen) {
            m_gpsGoodSeen = in.gpsGood;
            m_gpsDeclined = false;
        }
        const GpsOffer want = m_droneNotice.isEmpty() && !m_gpsDeclined
                ? (!m_limited && !in.gpsGood ? GpsOffer::Limited
                   : m_limited && in.gpsGood ? GpsOffer::Loiter : GpsOffer::None)
                : GpsOffer::None;
        if (want == m_gpsOffer)
            return out;
        if (want == GpsOffer::Limited)
            out << log(QStringLiteral("rc_gps_unreliable"), QStringLiteral("%1; limited mode offered").arg(in.gpsWhy));
        else if (want == GpsOffer::Loiter)
            out << log(QStringLiteral("rc_gps_good"), QStringLiteral("Loiter offered"));
        m_gpsOffer = want;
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

    /// GcsFlying: repeat a confirmed mode request that has not arrived.
    QList<Command> modeRetryStep(const Inputs &in)
    {
        QList<Command> out;
        if (m_retryMode.isEmpty())
            return out;
        if (in.mode == m_retryMode || in.mode != m_retryFrom) {
            m_retryMode.clear();                  // reached, or someone else changed the mode: stop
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

    State m_state = State::Normal;
    LostReason m_lostReason = LostReason::RcSignal;
    bool m_gcsFading = false;      ///< the GCS just stopped: the RC bit may still be its doing
    qint64 m_gcsStoppedMs = 0;
    bool m_askOpen = false;
    HandoverReason m_handover = HandoverReason::None;
    QString m_handoverMode;
    QString m_droneNotice;
    bool m_limited = false;
    GpsOffer m_gpsOffer = GpsOffer::None;
    bool m_gpsDeclined = false;
    StickCheck m_check = StickCheck::None;
    double m_checkThrottle = NAN;
    qint64 m_checkStartMs = 0;
    qint64 m_checkAtMs = 0;
    qint64 m_rttMs = kRttDefaultMs;
    qint64 m_measuredRttMs = -1;
    qint64 m_noticeAtMs = 0;
    QString m_retryMode;           ///< a confirmed mode request not yet reached ("" = none)
    QString m_retryFrom;           ///< the mode when it was asked: only repeated while still in it
    int m_retryTries = 0;
    LinkQuality m_linkQ = LinkQuality::Good;    ///< the offer was declined; holds until the GPS changes
    bool m_gpsGoodSeen = true;     ///< the GPS state the offer was last judged on
    bool m_gpsGood = false;
    QString m_gpsWhy;
    QString m_message;
    bool m_rcHealthy = false;
    bool m_rcSeenHealthy = false;
    bool m_remoteSeen = false;     ///< while the GCS flies: the remote showed it is alive
    bool m_remoteAsked = false;    ///< ... and the hand-over was offered for it
    QString m_lastMode;
    QString m_requestedMode;
    qint64 m_requestedAtMs = -1;
    qint64 m_watchStartMs = 0;
    qint64 m_now = 0;
};

} // namespace RcFailsafe
