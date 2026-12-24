/**
 * GCS failsafe: the vehicle side of RcFailsafe::Flow.
 */

#include "RcFailsafeController.h"

#include <QDebug>
#include <QGeoCoordinate>
#include <QLoggingCategory>
#include <QtMath>
#include <cmath>

#include "Comms/MAVLinkProtocol.h"
#include "FactSystem/Fact.h"
#include "FactSystem/ParameterManager.h"
#include "FlyViewSettings.h"
#include "SettingsManager.h"
#include "Vehicle/Vehicle.h"
#include "Vehicle/VehicleLinkManager.h"
#include "adapters/TelemetryBridge.h"
#include "utils/MonotonicClock.h"
#include "utils/RcOverrideInterlock.h"
#include "utils/TelemetryStream.h"

Q_LOGGING_CATEGORY(rcFailsafeLog, "preflight.rcfailsafe")

namespace {
const QString kOwner = QStringLiteral("RcFailsafe");
constexpr qint64 kLinkDownMs = 3000;   // no heartbeat for this long and the link is down
constexpr int kSampleMs = 200;
}

RcFailsafeController::RcFailsafeController(QObject *parent)
    : QObject(parent)
{
    m_sampleTimer.setInterval(kSampleMs);
    connect(&m_sampleTimer, &QTimer::timeout, this, &RcFailsafeController::sample);
    m_sendTimer.setInterval(1000 / kSendHz);
    connect(&m_sendTimer, &QTimer::timeout, this, &RcFailsafeController::sendControls);
    connect(this, &RcFailsafeController::changed, this, &RcFailsafeController::updateRcRate);
}

void RcFailsafeController::setTelemetryBridge(TelemetryBridge *bridge)
{
    m_bridge = bridge;
    if (!bridge)
        return;
    connect(bridge, &TelemetryBridge::isConnectedChanged, this, [this]() {
        forgetVehicle();
        emit changed();
    });
    m_sampleTimer.start();
}

/// A different vehicle, or none: nothing carries over.
void RcFailsafeController::forgetVehicle()
{
    m_sendTimer.stop();
    RcOverrideInterlock::release(kOwner);
    m_flow = RcFailsafe::Flow();
    m_limitedUid.clear();
    m_in = RcFailsafe::Inputs();
    m_sent = 0;
    m_peeking = false;
    m_landPicking = false;
    m_pitch = m_roll = m_yaw = m_throttle = 0.0;
    m_sticksAtMs = -1;
    clearSteps();
    m_link.reset();
    m_lastSyncMs = -1;
    m_rcFast = false;   // a new vehicle starts at its own stream rates
}

qint64 RcFailsafeController::nowMs() const
{
    return MonotonicClock::nowMs();
}

double RcFailsafeController::param(const QString &name, double fallback) const
{
    Vehicle *v = m_bridge ? m_bridge->vehicle() : nullptr;
    if (!v || !v->parameterManager())
        return fallback;
    ParameterManager *pm = v->parameterManager();
    const int comp = v->defaultComponentId();
    if (!pm->parameterExists(comp, name))
        return fallback;
    Fact *f = pm->getParameter(comp, name);
    return f ? f->rawValue().toDouble() : fallback;
}

// Sampling

void RcFailsafeController::sample()
{
    TelemetryBridge *b = m_bridge;
    if (!b || !b->vehicle())
        return;
    m_vehicle = b->vehicle();
    watchVehicle(m_vehicle);
    loadLimitedMode();

    RcFailsafe::Inputs in;
    in.nowMs = nowMs();
    const qint64 hbAge = b->streamAgeMs(TelemetryStream::Heartbeat);
    in.linkUp = hbAge >= 0 && hbAge < kLinkDownMs;
    in.armed = b->armed();
    in.rcKnown = b->streamAgeMs(TelemetryStream::SysStatus) >= 0;
    in.rcHealthy = (b->sensorHealth() & MAV_SYS_STATUS_SENSOR_RC_RECEIVER) != 0;
    in.mode = b->flightMode();
    // Same rule as the rest of the app (GpsTrust): ArduPilot's own limits plus
    // the EKF glitch flag, distrusted at once and trusted again only after
    // 10 s of good readings, so the offers don't flicker.
    in.gpsGood = b->gpsFixType() >= 3 && !b->gpsPoor();
    in.gpsWhy = b->gpsPoor() ? b->gpsPoorReason() : (b->gpsFixType() >= 3 ? QString() : tr("no 3D fix"));
    in.throttle = remoteThrottle();
    const qint64 rcAge = b->streamAgeMs(TelemetryStream::RcChannels);
    in.throttleAtMs = rcAge >= 0 ? in.nowMs - rcAge : -1;
    in.gcsThrottle = gcsThrottleReading();
    in.gcsThrottleSinceMs = m_zSinceMs;
    in.climbMs = RcFailsafe::climbFromNedVz(b->verticalSpeed());
    const double lat = b->gpsLatitude(), lon = b->gpsLongitude();
    if (qAbs(lat) > 1e-6 || qAbs(lon) > 1e-6) {   // the bridge reports 0, 0 until it knows
        in.lat = lat;
        in.lon = lon;
    }
    in.groundSpeedMs = b->groundSpeed();
    in.gcsMode = m_gcsMode && m_gcsMode();
    in.landed = !m_vehicle->flying();
    if (m_flow.state() == RcFailsafe::State::GcsFlying)
        remoteEvidence(in.remoteMoved, in.modeSwitchMoved);

    // The link is only measured once the GCS is involved.
    m_link.counts(m_vehicle->mavlinkReceivedCount(), m_vehicle->mavlinkLossCount(), in.nowMs);
    const bool involved = m_flow.state() != RcFailsafe::State::Normal;
    if (involved && in.linkUp && (m_lastSyncMs < 0 || in.nowMs - m_lastSyncMs >= kSyncMs))
        sendTimesync();
    in.linkRttMs = involved ? m_link.rttMs() : -1;
    in.linkLossPct = m_link.lossPct();
    qint64 newest = -1;
    for (int s = 0; s < int(TelemetryStream::Count); ++s) {
        const qint64 age = b->streamAgeMs(static_cast<TelemetryStream>(s));
        if (age >= 0 && (newest < 0 || age < newest))
            newest = age;
    }
    in.linkAgeMs = newest;
    in.rcFsTimeoutMs = qRound64(rcFsTimeoutS() * 1000.0);

    const double hLat = b->homeLatitude(), hLon = b->homeLongitude();
    if (qAbs(hLat) > 1e-6 && qAbs(hLon) > 1e-6 && std::isfinite(in.lat)) {
        const double n = (hLat - lat) * 111320.0, e = (hLon - lon) * 111320.0 * qCos(qDegreesToRadians(lat));
        m_homeDistM = std::hypot(n, e);
        m_homeDir = compassPoint(qRadiansToDegrees(std::atan2(e, n)));
    } else {
        m_homeDistM = -1;
        m_homeDir.clear();
    }

    // QGC refuses go-to points beyond its own limit without telling us, so
    // never offer one it would refuse.
    if (SettingsManager *sm = SettingsManager::instance())
        m_flow.setLandAtMaxM(sm->flyViewSettings()->maxGoToLocationDistance()->rawValue().toDouble());

    const bool wasInvolved = involved;
    runFlow(in);
    if (wasInvolved && m_flow.state() == RcFailsafe::State::Normal) {
        m_link.reset();   // measure afresh next time
        m_lastSyncMs = -1;
    }
}

/// The aircraft's UID arrives a little after the connection. Until then
/// limited mode is AltHold.
void RcFailsafeController::loadLimitedMode()
{
    if (!m_limitedStore.uid || !m_limitedStore.stabilize)
        return;
    const QString uid = m_limitedStore.uid();
    if (uid.isEmpty() || uid == m_limitedUid)
        return;
    m_limitedUid = uid;
    m_flow.setSavedLimitedMode(m_limitedStore.stabilize(uid) ? RcFailsafe::kStabilize : RcFailsafe::kAltHold);
    emit changed();
}

void RcFailsafeController::useStabilize(bool stabilize)
{
    apply(m_flow.useLimitedMode(stabilize ? RcFailsafe::kStabilize : RcFailsafe::kAltHold));
    emit changed();
}

bool RcFailsafeController::saveStabilize(bool stabilize)
{
    const QString uid = m_limitedStore.uid ? m_limitedStore.uid() : QString();
    if (uid.isEmpty() || m_in.armed || !m_limitedStore.save || !m_limitedStore.save(uid, stabilize))
        return false;
    m_limitedUid = uid;
    m_flow.setSavedLimitedMode(stabilize ? RcFailsafe::kStabilize : RcFailsafe::kAltHold);
    emit changed();
    return true;
}

QString RcFailsafeController::limitedHint(bool stabilize) const
{
    return RcFailsafe::Flow::limitedHint(stabilize ? RcFailsafe::kStabilize : RcFailsafe::kAltHold);
}

void RcFailsafeController::runFlow(const RcFailsafe::Inputs &in)
{
    const RcFailsafe::Inputs was = m_in;
    const bool couldLandAt = m_flow.canLandAt();
    const bool couldLand = m_flow.canLand();
    const bool couldTake = m_flow.canTakeFromRemote();
    m_in = in;
    const auto cmds = m_flow.update(in);
    apply(cmds);
    if (m_landPicking && !m_flow.canLandAt())
        m_landPicking = false;   // landed, or the GPS went: no point to pick any more

    // Five samples a second: only tell QML when something it shows changed.
    const bool visible = !cmds.isEmpty() || was.linkUp != in.linkUp || was.mode != in.mode
            || was.gpsGood != in.gpsGood || was.gpsWhy != in.gpsWhy
            || couldLandAt != m_flow.canLandAt() || couldLand != m_flow.canLand()
            || couldTake != m_flow.canTakeFromRemote()
            || m_flow.state() != RcFailsafe::State::Normal          // link figures, watch countdown
            || m_flow.landing() != RcFailsafe::Landing::None        // distance to the point
            || m_flow.stickCheck() == RcFailsafe::StickCheck::Ok;   // a passing check expires
    if (visible)
        emit changed();
}

void RcFailsafeController::apply(const QList<RcFailsafe::Command> &cmds)
{
    using K = RcFailsafe::Command::Kind;
    for (const auto &c : cmds) {
        switch (c.kind) {
        case K::SetMode:
            m_actionLog << QStringLiteral("mode:%1").arg(c.text);
            qCInfo(rcFailsafeLog) << "requesting mode" << c.text;
            if (m_vehicle)
                m_vehicle->setFlightMode(c.text);
            break;
        case K::GoTo:
            m_actionLog << QStringLiteral("goto:%1,%2").arg(c.lat, 0, 'f', 7).arg(c.lon, 0, 'f', 7);
            qCInfo(rcFailsafeLog) << "flying to" << c.lat << c.lon;
            if (m_vehicle)
                m_vehicle->guidedModeGotoLocation(QGeoCoordinate(c.lat, c.lon));
            break;
        case K::TakeOff:
            m_actionLog << QStringLiteral("takeoff:%1").arg(c.altM);
            qCInfo(rcFailsafeLog) << "taking off to" << c.altM << "m";
            if (m_vehicle)
                m_vehicle->sendMavCommand(m_vehicle->defaultComponentId(), MAV_CMD_NAV_TAKEOFF, true,
                                          0, 0, 0, 0, 0, 0, float(c.altM));
            break;
        case K::StartSending:
            m_actionLog << QStringLiteral("start");
            snapshotRemote();
            m_pitch = m_roll = m_yaw = m_throttle = 0.0;
            m_sticksAtMs = -1;
            clearSteps();
            emit sticksChanged();
            if (!RcOverrideInterlock::acquire(kOwner))
                qCWarning(rcFailsafeLog) << "RC override held by" << RcOverrideInterlock::owner()
                                         << "- flying from the GCS takes it";
            sendControls();   // the first one clears the copter's failsafe; don't wait 100 ms
            m_sendTimer.start();
            break;
        case K::PeekStart:
            m_actionLog << QStringLiteral("peek:on");
            m_peeking = true;
            sendControls();   // the check is timed from now
            break;
        case K::PeekEnd:
            m_actionLog << QStringLiteral("peek:off");
            m_peeking = false;
            if (m_sendTimer.isActive())
                sendControls();
            break;
        case K::StopSending:
            m_actionLog << QStringLiteral("stop");
            m_peeking = false;
            m_pitch = m_roll = m_yaw = m_throttle = 0.0;
            m_sticksAtMs = -1;
            clearSteps();
            emit sticksChanged();
            m_sendTimer.stop();
            RcOverrideInterlock::release(kOwner);
            break;
        case K::Release:
            m_actionLog << QStringLiteral("release");
            sendRelease();
            break;
        case K::Log:
            m_actionLog << QStringLiteral("log:%1").arg(c.text);
            qCInfo(rcFailsafeLog) << c.text << c.detail;
            if (m_sink)
                m_sink(c.text, c.detail);
            break;
        }
    }
}

// The remote, as seen in RC_CHANNELS

double RcFailsafeController::remoteThrottle() const
{
    if (!m_bridge)
        return NAN;
    const int ch = qMax(1, int(param(QStringLiteral("RCMAP_THROTTLE"), 3)));
    const QVariantList vals = m_bridge->rcChannelValues();
    if (vals.size() < ch)
        return NAN;
    const double pwm = vals.at(ch - 1).toDouble();
    const double lo = param(QStringLiteral("RC%1_MIN").arg(ch), 1000);
    const double hi = param(QStringLiteral("RC%1_MAX").arg(ch), 2000);
    if (pwm <= 0 || hi <= lo)
        return NAN;
    double t = qBound(0.0, (pwm - lo) / (hi - lo), 1.0);
    if (param(QStringLiteral("RC%1_REVERSED").arg(ch), 0) > 0.5)
        t = 1.0 - t;
    return t;
}

void RcFailsafeController::snapshotRemote()
{
    m_snapValid = false;
    if (!m_bridge)
        return;
    m_snapChannels = m_bridge->rcChannelValues();
    m_snapRssi = m_bridge->rcRssi();
    m_snapValid = true;
    const int modeCh = int(param(QStringLiteral("FLTMODE_CH"), 5));
    m_modePwm = modeCh >= 1 && modeCh <= m_snapChannels.size() ? m_snapChannels.at(modeCh - 1).toInt() : -1;
    m_modeMovedAtMs = -1;
}

void RcFailsafeController::remoteEvidence(bool &moved, bool &modeMoved)
{
    moved = modeMoved = false;
    if (!m_bridge || !m_snapValid)
        return;
    const QVariantList now = m_bridge->rcChannelValues();
    const int modeCh = int(param(QStringLiteral("FLTMODE_CH"), 5));
    for (int i = 4; i < qMin(now.size(), m_snapChannels.size()); ++i) {   // channels 5 and up
        if (i + 1 == modeCh)
            continue;
        const int before = m_snapChannels.at(i).toInt(), after = now.at(i).toInt();
        if (before > 0 && after > 0 && qAbs(after - before) > kSwitchMovedUs)
            moved = true;
    }
    // The mode switch counts only right after it moves. If it just sits away
    // from where it was (say left on RTL after "Keep GCS control"), a later
    // mode change by the copter itself must not look like the remote asking.
    if (modeCh >= 1 && modeCh <= now.size()) {
        const int pwm = now.at(modeCh - 1).toInt();
        if (pwm > 0) {
            if (m_modePwm > 0 && qAbs(pwm - m_modePwm) > kSwitchMovedUs)
                m_modeMovedAtMs = nowMs();
            m_modePwm = pwm;
        }
    }
    modeMoved = m_modeMovedAtMs >= 0 && nowMs() - m_modeMovedAtMs <= RcFailsafe::kSwitchLagMs;
    // Receivers that report RSSI go from 0 to something when the link returns.
    const int rssi = m_bridge->rcRssi();
    if (m_snapRssi == 0 && rssi > 0)
        moved = true;
}

bool RcFailsafeController::isReversed(const QString &axisParam, int defaultChannel) const
{
    const int ch = int(param(axisParam, defaultChannel));
    return param(QStringLiteral("RC%1_REVERSED").arg(ch), 0) > 0.5;
}

QStringList RcFailsafeController::reversed() const
{
    QStringList out;
    const bool p = m_revTest ? m_revPitch : isReversed(QStringLiteral("RCMAP_PITCH"), 2);
    const bool r = m_revTest ? m_revRoll : isReversed(QStringLiteral("RCMAP_ROLL"), 1);
    const bool y = m_revTest ? m_revYaw : isReversed(QStringLiteral("RCMAP_YAW"), 4);
    const bool t = m_revTest ? m_revThr : isReversed(QStringLiteral("RCMAP_THROTTLE"), 3);
    if (p) out << QStringLiteral("pitch");
    if (r) out << QStringLiteral("roll");
    if (y) out << QStringLiteral("yaw");
    if (t) out << QStringLiteral("throttle");
    return out;
}

// The GCS pad

void RcFailsafeController::setStrength(double s)
{
    s = qBound(0.25, s, 1.0);
    if (qFuzzyCompare(s, m_strength))
        return;
    m_strength = s;
    emit changed();
}

void RcFailsafeController::setSticks(double pitch, double roll, double yaw, double throttle)
{
    if (m_flow.state() != RcFailsafe::State::GcsFlying || m_flow.onPad())
        pitch = roll = yaw = throttle = 0.0;
    auto clamp = [](double v) { return std::isfinite(v) ? qBound(-1.0, v, 1.0) : 0.0; };
    const double was[4] = {m_pitch, m_roll, m_yaw, m_throttle};
    m_pitch = clamp(pitch);
    m_roll = clamp(roll);
    m_yaw = clamp(yaw);
    m_throttle = clamp(throttle);
    m_sticksAtMs = stickNow();
    // A press starts one step on its axis. Pressing the same way during it
    // queues another (up to kStepMaxQueued); the other way replaces it.
    // Holding on past the step flies at the Speed slider's strength.
    const double now[4] = {m_pitch, m_roll, m_yaw, m_throttle};
    for (int a = 0; a < 4; ++a) {
        if (qFuzzyIsNull(was[a]) && !qFuzzyIsNull(now[a])) {
            const int dir = now[a] > 0 ? 1 : -1;
            Step &st = m_steps[a];
            if (st.left > 0 && st.dir == dir)
                st.left = qMin(st.left + stepMessages(a), kStepMaxQueued * stepMessages(a));
            else
                st = {dir, stepMessages(a)};
        }
    }
    emit sticksChanged();
}

RcFailsafeController::Manual RcFailsafeController::manualNow() const
{
    Manual m;
    // The screen stopped refreshing (lost key-release, frozen UI): let go.
    const bool fresh = m_sticksAtMs >= 0 && stickNow() - m_sticksAtMs <= kStickStaleMs;
    // On a stale link whatever is held may be long out of date by the time it
    // arrives, so send neutral and let the copter hold.
    if (!fresh || m_flow.state() != RcFailsafe::State::GcsFlying
            || m_flow.linkQuality() == RcFailsafe::LinkQuality::Stale)
        return m;
    // ArduPilot applies RCn_REVERSED to MANUAL_CONTROL as well (this airframe
    // has RC2_REVERSED = 1 and pitched backwards), so flip our sign to match.
    const QStringList rev = reversed();
    const double k = m_strength;
    auto sgn = [&rev](const char *axis) { return rev.contains(QLatin1String(axis)) ? -1.0 : 1.0; };
    auto axis = [this, k](int a, double held) {
        const Step &st = m_steps[a];
        return st.left > 0 ? st.dir * stepStrength(a) : held * k;
    };
    m.x = qRound(1000.0 * axis(0, m_pitch) * sgn("pitch"));
    m.y = qRound(1000.0 * axis(1, m_roll) * sgn("roll"));
    m.r = qRound(1000.0 * axis(2, m_yaw) * sgn("yaw"));
    // In Stabilize the throttle goes straight to the motors: a full "down"
    // would be zero throttle and the copter would fall. ArduCopter puts its
    // hover throttle at mid-stick there, so up/down only nudge it either side.
    // The reported mode counts too: a switch to AltHold can be late or lost.
    const bool direct = m_flow.flyingMode() == RcFailsafe::kStabilize || m_in.mode == RcFailsafe::kStabilize;
    const double span = direct ? kLimitedThrottleSpan : 1.0;
    m.z = qRound(500.0 + 500.0 * span * axis(3, m_throttle) * sgn("throttle"));
    return m;
}

int RcFailsafeController::stepMessages(int axis)
{
    switch (axis) {
    case 0: case 1: return kStepMoveMsgs;
    case 2:         return kStepTurnMsgs;
    default:        return kStepClimbMsgs;
    }
}

double RcFailsafeController::stepStrength(int axis)
{
    return axis == 2 ? kStepTurnStrength : kStepStrength;
}

void RcFailsafeController::advanceSteps()
{
    for (Step &st : m_steps)
        if (st.left > 0)
            --st.left;
}

void RcFailsafeController::clearSteps()
{
    for (Step &st : m_steps)
        st = Step();
}

// Sending

void RcFailsafeController::sendControls()
{
    const Manual m = manualNow();
    advanceSteps();
    if (m.z != m_lastZ) {   // the stick check needs to know when our throttle changed
        m_lastZ = m.z;
        m_zSinceMs = nowMs();
    }
    if (!m_vehicle)
        return;
    if (m_peeking) {
        sendThrottleReleased(m);
        ++m_sent;
        return;
    }
    // sendJoystickDataThreadSafe takes -1..1 (thrust 0..1) and scales by 1000
    // into MANUAL_CONTROL x (pitch), y (roll), z, r (yaw).
    m_vehicle->sendJoystickDataThreadSafe(float(m.y) / 1000.0f, float(m.x) / 1000.0f, float(m.r) / 1000.0f,
                                          float(m.z) / 1000.0f, 0);
    ++m_sent;
}

double RcFailsafeController::gcsThrottleReading() const
{
    // ArduPilot maps z onto the throttle channel as RCn_MIN + (MAX - MIN) * z / 1000,
    // so remoteThrottle() would read our own throttle back as z / 1000.
    const double t = manualNow().z / 1000.0;
    return isReversed(QStringLiteral("RCMAP_THROTTLE"), 3) ? 1.0 - t : t;
}

void RcFailsafeController::sendThrottleReleased(const Manual &m)
{
    // z = INT16_MAX makes ArduPilot's manual_override clear the throttle
    // override (the remote's throttle goes through) while pitch, roll and yaw
    // stay ours. sendJoystickDataThreadSafe can't produce that value.
    if (!m_vehicle)
        return;
    SharedLinkInterfacePtr link = m_vehicle->vehicleLinkManager()->primaryLink().lock();
    if (!link || link->linkConfiguration()->isHighLatency())
        return;
    MAVLinkProtocol *proto = MAVLinkProtocol::instance();
    mavlink_message_t msg;
    mavlink_msg_manual_control_pack_chan(
        proto ? proto->getSystemId() : 255, MAVLinkProtocol::getComponentId(), link->mavlinkChannel(), &msg,
        static_cast<uint8_t>(m_vehicle->id()),
        static_cast<int16_t>(m.x), static_cast<int16_t>(m.y), INT16_MAX, static_cast<int16_t>(m.r),
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    m_vehicle->sendMessageOnLinkThreadSafe(link.get(), msg);
}

void RcFailsafeController::sendRelease()
{
    // RC_CHANNELS_OVERRIDE with 0 on channels 1-8 hands them back to the
    // remote now; otherwise the copter keeps our last values for
    // RC_OVERRIDE_TIME. 0 on channels 9-18 means "ignore".
    if (!m_vehicle)
        return;
    SharedLinkInterfacePtr link = m_vehicle->vehicleLinkManager()->primaryLink().lock();
    if (!link)
        return;
    MAVLinkProtocol *proto = MAVLinkProtocol::instance();
    mavlink_message_t msg;
    mavlink_msg_rc_channels_override_pack_chan(
        proto ? proto->getSystemId() : 255, MAVLinkProtocol::getComponentId(), link->mavlinkChannel(), &msg,
        static_cast<uint8_t>(m_vehicle->id()), 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    m_vehicle->sendMessageOnLinkThreadSafe(link.get(), msg);
}

void RcFailsafeController::watchVehicle(Vehicle *v)
{
    if (v == m_watched)
        return;
    disconnect(m_msgConn);
    m_watched = v;
    m_link.reset();
    m_lastSyncMs = -1;
    if (v)
        m_msgConn = connect(v, &Vehicle::mavlinkMessageReceived, this, &RcFailsafeController::onMessage);
}

void RcFailsafeController::onMessage(const mavlink_message_t &msg)
{
    if (msg.msgid != MAVLINK_MSG_ID_TIMESYNC)
        return;
    mavlink_timesync_t t;
    mavlink_msg_timesync_decode(&msg, &t);
    if (t.tc1 != 0)   // tc1 = 0 is the copter's own request, not an answer
        m_link.reply(t.ts1, nowMs());
}

void RcFailsafeController::sendTimesync()
{
    // A TIMESYNC with tc1 = 0 is a request; ArduPilot answers with our ts1
    // echoed back, and the time until then is the round trip.
    if (!m_vehicle)
        return;
    SharedLinkInterfacePtr link = m_vehicle->vehicleLinkManager()->primaryLink().lock();
    if (!link)
        return;
    m_lastSyncMs = nowMs();
    const qint64 ts1 = m_link.request(m_lastSyncMs);
    MAVLinkProtocol *proto = MAVLinkProtocol::instance();
    mavlink_message_t msg;
    mavlink_msg_timesync_pack_chan(proto ? proto->getSystemId() : 255, MAVLinkProtocol::getComponentId(),
                                   link->mavlinkChannel(), &msg, 0, ts1,
                                   static_cast<uint8_t>(m_vehicle->id()), 0);
    m_vehicle->sendMessageOnLinkThreadSafe(link.get(), msg);
}

void RcFailsafeController::updateRcRate()
{
    // RC_CHANNELS is our only view of the remote's sticks. At this airframe's
    // usual 2 Hz the stick check can leave a bad throttle with the remote for
    // half a second longer than it needs to (0.6-1.5 m of height in SITL), so
    // ask for kRcFastHz while the hand-over question is open and during the
    // watch, and go back to the default after.
    using S = RcFailsafe::State;
    const bool want = (m_flow.state() == S::GcsFlying && m_flow.handover() != RcFailsafe::HandoverReason::None)
            || m_flow.state() == S::Watch;
    if (want == m_rcFast)
        return;
    m_rcFast = want;
    m_actionLog << (want ? QStringLiteral("rcrate:fast") : QStringLiteral("rcrate:default"));
    if (!m_vehicle)
        return;
    SharedLinkInterfacePtr link = m_vehicle->vehicleLinkManager()->primaryLink().lock();
    if (!link)
        return;
    // Sent directly: QGC's command queue rejects a second SET_MESSAGE_INTERVAL
    // while the first is waiting for its ack. If this one is lost the check
    // still works, just more slowly. An interval of 0 restores the default.
    MAVLinkProtocol *proto = MAVLinkProtocol::instance();
    mavlink_message_t msg;
    mavlink_msg_command_long_pack_chan(proto ? proto->getSystemId() : 255, MAVLinkProtocol::getComponentId(),
                                       link->mavlinkChannel(), &msg, static_cast<uint8_t>(m_vehicle->id()),
                                       static_cast<uint8_t>(m_vehicle->defaultComponentId()),
                                       MAV_CMD_SET_MESSAGE_INTERVAL, 0, MAVLINK_MSG_ID_RC_CHANNELS,
                                       want ? 1000000.0f / kRcFastHz : 0.0f, 0, 0, 0, 0, 0);
    m_vehicle->sendMessageOnLinkThreadSafe(link.get(), msg);
    qCInfo(rcFailsafeLog) << "RC_CHANNELS rate" << (want ? QStringLiteral("%1 Hz").arg(kRcFastHz) : QStringLiteral("default"));
}

// QML-facing state

QString RcFailsafeController::state() const
{
    switch (m_flow.state()) {
    case RcFailsafe::State::Normal:    return QStringLiteral("normal");
    case RcFailsafe::State::RcLost:    return QStringLiteral("rcLost");
    case RcFailsafe::State::GcsFlying: return QStringLiteral("gcsFlying");
    case RcFailsafe::State::Watch:     return QStringLiteral("watch");
    }
    return QStringLiteral("normal");
}

QString RcFailsafeController::lostReason() const
{
    return m_flow.lostReason() == RcFailsafe::LostReason::GcsLink ? QStringLiteral("gcsLink")
                                                                  : QStringLiteral("rcSignal");
}

QString RcFailsafeController::handover() const
{
    switch (m_flow.handover()) {
    case RcFailsafe::HandoverReason::None:       return QString();
    case RcFailsafe::HandoverReason::RcBack:     return QStringLiteral("rcBack");
    case RcFailsafe::HandoverReason::ModeSwitch: return QStringLiteral("modeSwitch");
    }
    return QString();
}

QString RcFailsafeController::stickCheck() const
{
    switch (m_flow.stickCheck()) {
    case RcFailsafe::StickCheck::None:      return QString();
    case RcFailsafe::StickCheck::Checking:  return QStringLiteral("checking");
    case RcFailsafe::StickCheck::Ok:        return QStringLiteral("ok");
    case RcFailsafe::StickCheck::Bad:       return QStringLiteral("bad");
    case RcFailsafe::StickCheck::NoReading: return QStringLiteral("noReading");
    }
    return QString();
}

QString RcFailsafeController::linkQuality() const
{
    switch (m_flow.linkQuality()) {
    case RcFailsafe::LinkQuality::Good:  return QStringLiteral("good");
    case RcFailsafe::LinkQuality::Bad:   return QStringLiteral("bad");
    case RcFailsafe::LinkQuality::Stale: return QStringLiteral("stale");
    }
    return QStringLiteral("good");
}

QString RcFailsafeController::landing() const
{
    switch (m_flow.landing()) {
    case RcFailsafe::Landing::None:    return QString();
    case RcFailsafe::Landing::GoingTo: return QStringLiteral("goingTo");
    case RcFailsafe::Landing::Landing: return QStringLiteral("landing");
    }
    return QString();
}

QString RcFailsafeController::failsafeAction() const
{
    switch (int(param(QStringLiteral("FS_THR_ENABLE"), -1))) {
    case 0: return tr("none: it keeps its current mode");
    case 1: return tr("return home");
    case 2: return tr("continue the mission, else return home");
    case 3: return tr("land");
    case 4: return tr("SmartRTL, else return home");
    case 5: return tr("SmartRTL, else land");
    case 6: return tr("auto do-land-start, else return home");
    case 7: return tr("brake, else land");
    default: return tr("its RC failsafe");
    }
}

QString RcFailsafeController::compassPoint(double bearingDeg)
{
    static const char *pts[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    const double b = std::fmod(std::fmod(bearingDeg, 360.0) + 360.0, 360.0);
    return QString::fromLatin1(pts[int(std::floor((b + 22.5) / 45.0)) % 8]);
}

double RcFailsafeController::distanceToM(double lat, double lon) const
{
    const double d = RcFailsafe::distanceM(m_in.lat, m_in.lon, lat, lon);
    return std::isfinite(d) ? d : -1.0;
}

void RcFailsafeController::setLandPicking(bool picking)
{
    picking = picking && m_flow.canLandAt();
    if (picking == m_landPicking)
        return;
    m_landPicking = picking;
    emit changed();
}

// The pilot's choices. Each runs the flow and applies what it returns.

void RcFailsafeController::letFailsafeContinue()  { apply(m_flow.letFailsafeContinue()); emit changed(); }
void RcFailsafeController::continueMission()      { apply(m_flow.continueMission()); emit changed(); }
void RcFailsafeController::reopenAsk()            { m_flow.reopenAsk(); emit changed(); }
void RcFailsafeController::takeControl(bool limited) { apply(m_flow.takeControl(limited)); emit changed(); }
void RcFailsafeController::giveBackToFailsafe()   { apply(m_flow.giveBackToFailsafe()); emit changed(); }
void RcFailsafeController::setLimited(bool limited) { apply(m_flow.setLimited(limited)); emit changed(); }
void RcFailsafeController::answerDroneMode(bool resume, bool limited) { apply(m_flow.answerDroneMode(resume, limited)); emit changed(); }
void RcFailsafeController::clearMessage()         { m_flow.clearMessage(); emit changed(); }
void RcFailsafeController::checkSticks()          { apply(m_flow.checkSticks()); emit changed(); }
void RcFailsafeController::handOver(const QString &pilot) { apply(m_flow.handOver(pilot)); emit changed(); }
void RcFailsafeController::keepControl()          { apply(m_flow.keepControl()); emit changed(); }
void RcFailsafeController::landHere()             { apply(m_flow.landHere()); emit changed(); }
void RcFailsafeController::cancelLanding()        { apply(m_flow.cancelLanding()); emit changed(); }

void RcFailsafeController::takeOff(double altM)   { apply(m_flow.takeOff(altM)); emit changed(); }
void RcFailsafeController::takeFromRemote()       { apply(m_flow.takeFromRemote()); emit changed(); }
void RcFailsafeController::offerToRemote()        { apply(m_flow.offerToRemote()); emit changed(); }

QString RcFailsafeController::gcsFlightProblem() const
{
    RcFailsafe::GcsFlightSettings s;
    s.rcOptions = int(param(QStringLiteral("RC_OPTIONS"), 0));
    s.fsGcsEnable = int(param(QStringLiteral("FS_GCS_ENABLE"), 0));
    s.fsOptions = int(param(QStringLiteral("FS_OPTIONS"), 16));
    s.fsGcsTimeoutS = param(QStringLiteral("FS_GCS_TIMEOUT"), 5);
    s.rcOverrideTimeS = param(QStringLiteral("RC_OVERRIDE_TIME"), 3);
    s.fsThrEnable = int(param(QStringLiteral("FS_THR_ENABLE"), 0));
    for (int ch = 5; ch <= 16 && !s.hasOverrideSwitch; ++ch)
        s.hasOverrideSwitch = int(param(QStringLiteral("RC%1_OPTION").arg(ch), 0)) == 46;
    QString why = RcFailsafe::gcsFlightProblem(s);
    if (why.isEmpty() && !m_in.gpsGood)
        why = tr("the GPS is not good enough for Loiter (%1)").arg(m_in.gpsWhy);
    if (why.isEmpty() && !(m_in.rcKnown && m_in.rcHealthy))
        why = tr("the remote is not connected; it is the safety backup");
    return why;
}

void RcFailsafeController::landAt(double lat, double lon)
{
    m_landPicking = false;
    apply(m_flow.landAt(lat, lon));
    emit changed();
}

// Tests

void RcFailsafeController::feedForTest(const RcFailsafe::Inputs &in)
{
    runFlow(in);
    emit changed();
}

void RcFailsafeController::resetForTest()
{
    forgetVehicle();
    m_actionLog.clear();
    emit changed();
}
