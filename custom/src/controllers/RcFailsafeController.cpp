/**
 * @file RcFailsafeController.cpp
 * @brief Phase 2 GCS failsafe: the copter side of RcFailsafe::Flow.
 */

#include "RcFailsafeController.h"

#include <QDebug>
#include <QLoggingCategory>
#include <QtMath>
#include <cmath>

#include "Comms/MAVLinkProtocol.h"
#include "FactSystem/Fact.h"
#include "FactSystem/ParameterManager.h"
#include "Vehicle/Vehicle.h"
#include "Vehicle/VehicleLinkManager.h"
#include "adapters/TelemetryBridge.h"
#include "utils/MonotonicClock.h"
#include "utils/RcOverrideInterlock.h"
#include "utils/TelemetryStream.h"

Q_LOGGING_CATEGORY(rcFailsafeLog, "preflight.rcfailsafe")

namespace {
const QString kOwner = QStringLiteral("RcFailsafe");
constexpr qint64 kLinkDownMs = 3000;    // no heartbeat for this long: the link is down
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
        // A new (or no) vehicle: nothing carries over.
        m_sendTimer.stop();
        RcOverrideInterlock::release(kOwner);
        m_flow = RcFailsafe::Flow();
        m_in = RcFailsafe::Inputs();
        m_sent = 0;
        m_rcFast = false;              // a new vehicle starts at its own rates
        emit changed();
    });
    m_sampleTimer.start();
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

void RcFailsafeController::sample()
{
    TelemetryBridge *b = m_bridge;
    if (!b || !b->vehicle())
        return;                       // no copter: nothing to watch (and tests drive feedForTest)
    m_vehicle = b->vehicle();
    watchVehicle(m_vehicle);
    RcFailsafe::Inputs in;
    in.nowMs = nowMs();
    const qint64 hbAge = b->streamAgeMs(TelemetryStream::Heartbeat);
    in.linkUp = m_vehicle && hbAge >= 0 && hbAge < kLinkDownMs;
    in.armed = b->armed();
    in.rcKnown = b->streamAgeMs(TelemetryStream::SysStatus) >= 0;
    in.rcHealthy = (b->sensorHealth() & MAV_SYS_STATUS_SENSOR_RC_RECEIVER) != 0;
    in.mode = b->flightMode();
    // GpsTrust (the app's one judgement of the GPS): ArduPilot's own limits
    // and the EKF's glitch flag; untrusted at once, trusted again after 10 s
    // of good readings, so the offers below do not flicker.
    in.gpsGood = b->gpsFixType() >= 3 && !b->gpsPoor();
    in.gpsWhy = b->gpsPoor() ? b->gpsPoorReason() : (b->gpsFixType() >= 3 ? QString() : tr("no 3D fix"));
    in.throttle = remoteThrottle();
    const qint64 rcAge = b->streamAgeMs(TelemetryStream::RcChannels);
    in.throttleAtMs = rcAge >= 0 ? in.nowMs - rcAge : -1;
    in.gcsThrottle = gcsThrottleReading();
    in.gcsThrottleSinceMs = m_zSinceMs;
    in.climbMs = RcFailsafe::climbFromNedVz(b->verticalSpeed());   // the bridge's is + down
    if (m_flow.state() == RcFailsafe::State::GcsFlying)
        remoteEvidence(in.remoteMoved, in.modeSwitchMoved);

    // The link (step 6): measured only while the GCS is involved.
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

    // Home from the drone.
    const double hLat = b->homeLatitude(), hLon = b->homeLongitude(), lat = b->gpsLatitude(), lon = b->gpsLongitude();
    if (qAbs(hLat) > 1e-6 && qAbs(hLon) > 1e-6 && qAbs(lat) > 1e-6 && qAbs(lon) > 1e-6) {
        const double n = (hLat - lat) * 111320.0, e = (hLon - lon) * 111320.0 * qCos(qDegreesToRadians(lat));
        m_homeDistM = std::hypot(n, e);
        m_homeDir = compassPoint(qRadiansToDegrees(std::atan2(e, n)));
    } else {
        m_homeDistM = -1;
        m_homeDir.clear();
    }
    const bool before = m_in.linkUp != in.linkUp || m_in.mode != in.mode || m_in.gpsGood != in.gpsGood
            || m_in.gpsWhy != in.gpsWhy;
    m_in = in;
    const auto cmds = m_flow.update(in);
    apply(cmds);
    if (involved && m_flow.state() == RcFailsafe::State::Normal) {
        m_link.reset();                    // the next RC loss measures afresh
        m_lastSyncMs = -1;
    }
    if (!cmds.isEmpty() || before || involved
            || m_flow.stickCheck() == RcFailsafe::StickCheck::Ok)     // a passing check goes stale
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
        case K::StartSending:
            m_actionLog << QStringLiteral("start");
            snapshotRemote();
            m_pitch = m_roll = m_yaw = m_throttle = 0.0;     // always start from neutral
            m_sticksAtMs = -1;
            clearSteps();
            emit sticksChanged();
            if (!RcOverrideInterlock::acquire(kOwner))
                qCWarning(rcFailsafeLog) << "RC override held by" << RcOverrideInterlock::owner()
                                         << "- flying from the GCS takes it";
            sendControls();                   // at once: the copter's failsafe clears on the first one
            m_sendTimer.start();
            break;
        case K::PeekStart:
            m_actionLog << QStringLiteral("peek:on");
            m_peeking = true;
            sendControls();                   // at once: the check is timed from now
            break;
        case K::PeekEnd:
            m_actionLog << QStringLiteral("peek:off");
            m_peeking = false;
            if (m_sendTimer.isActive())
                sendControls();               // the throttle back to the GCS at once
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
    const int modeCh = int(param(QStringLiteral("FLTMODE_CH"), 5));     // ArduCopter's flight-mode channel
    for (int i = 4; i < qMin(now.size(), m_snapChannels.size()); ++i) {   // channels 5..
        if (i + 1 == modeCh)
            continue;
        const int before = m_snapChannels.at(i).toInt(), after = now.at(i).toInt();
        if (before > 0 && after > 0 && qAbs(after - before) > kSwitchMovedUs)
            moved = true;                     // any other switch away from where it was: the remote lives
    }
    // The mode switch counts when it has just moved (within kSwitchLagMs),
    // not merely when it sits away from where it was: a switch left on RTL
    // after "Keep GCS control" must not make a later change by the copter
    // itself look like the remote's request (review of steps 1-7).
    if (modeCh >= 1 && modeCh <= now.size()) {
        const int pwm = now.at(modeCh - 1).toInt();
        if (pwm > 0) {
            if (m_modePwm > 0 && qAbs(pwm - m_modePwm) > kSwitchMovedUs)
                m_modeMovedAtMs = nowMs();
            m_modePwm = pwm;
        }
    }
    modeMoved = m_modeMovedAtMs >= 0 && nowMs() - m_modeMovedAtMs <= RcFailsafe::kSwitchLagMs;
    // RSSI (when the receiver reports it): from 0 to something = the link is back.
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
    // Not flying from the GCS: there is nothing to steer.
    if (m_flow.state() != RcFailsafe::State::GcsFlying) {
        pitch = roll = yaw = throttle = 0.0;
    }
    auto clamp = [](double v) { return std::isfinite(v) ? qBound(-1.0, v, 1.0) : 0.0; };
    const double was[4] = {m_pitch, m_roll, m_yaw, m_throttle};
    m_pitch = clamp(pitch);
    m_roll = clamp(roll);
    m_yaw = clamp(yaw);
    m_throttle = clamp(throttle);
    m_sticksAtMs = stickNow();
    // A press (0 -> +/-1) starts one step on that axis; pressing the same way
    // again during it adds a step (at most kStepMaxQueued), the other way
    // replaces it. Holding past the step flies on at the Speed slider.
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
    // Let go if the screen stopped refreshing (a lost key-release, a frozen UI).
    const bool fresh = m_sticksAtMs >= 0 && stickNow() - m_sticksAtMs <= kStickStaleMs;
    // A stale link: whatever was held may be long out of date when the
    // messages reach the copter, so neutral (the copter holds).
    if (!fresh || m_flow.state() != RcFailsafe::State::GcsFlying
            || m_flow.linkQuality() == RcFailsafe::LinkQuality::Stale)
        return m;
    // ArduPilot applies a channel's RCn_REVERSED to the GCS controls too
    // (SITL step 1: pitch flew backwards on this copter, RC2_REVERSED = 1),
    // so the GCS flips its own sign for a reversed channel.
    const QStringList rev = reversed();
    const double k = m_strength;
    auto sgn = [&rev](const char *axis) { return rev.contains(QLatin1String(axis)) ? -1.0 : 1.0; };
    // A step in progress: its fixed push (the same for every click, whatever
    // the Speed slider says); else what is held, at the slider's strength.
    auto axis = [this, k](int a, double held) {
        const Step &st = m_steps[a];
        return st.left > 0 ? st.dir * stepStrength(a) : held * k;
    };
    m.x = qRound(1000.0 * axis(0, m_pitch) * sgn("pitch"));
    m.y = qRound(1000.0 * axis(1, m_roll) * sgn("roll"));
    m.r = qRound(1000.0 * axis(2, m_yaw) * sgn("yaw"));
    m.z = qRound(500.0 + 500.0 * axis(3, m_throttle) * sgn("throttle"));
    return m;
}

void RcFailsafeController::sendControls()
{
    const Manual m = manualNow();
    advanceSteps();                           // this message carried one more of each step
    if (m.z != m_lastZ) {                     // the GCS's own throttle changed (the stick check needs to know)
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
    // Vehicle::sendJoystickDataThreadSafe takes -1..1 (thrust 0..1) and
    // multiplies by 1000 into MANUAL_CONTROL x (pitch), y (roll), z, r (yaw).
    m_vehicle->sendJoystickDataThreadSafe(float(m.y) / 1000.0f, float(m.x) / 1000.0f, float(m.r) / 1000.0f,
                                          float(m.z) / 1000.0f, 0);
    ++m_sent;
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
    if (t.tc1 != 0)                        // an answer (tc1 = 0 is the copter's own request)
        m_link.reply(t.ts1, nowMs());
}

void RcFailsafeController::sendTimesync()
{
    // TIMESYNC with tc1 = 0 is a request: ArduPilot answers with our ts1
    // echoed (GCS_MAVLINK::handle_timesync); the time until the answer is the
    // round trip.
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

QString RcFailsafeController::compassPoint(double bearingDeg)
{
    static const char *pts[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    const double b = std::fmod(std::fmod(bearingDeg, 360.0) + 360.0, 360.0);
    return QString::fromLatin1(pts[int(std::floor((b + 22.5) / 45.0)) % 8]);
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

void RcFailsafeController::updateRcRate()
{
    // RC_CHANNELS is the GCS's only view of the remote's sticks: the stick
    // check waits for it, and the watch reads it. At the usual 2 per second
    // (MAV1_RC_CHAN on this aircraft) a check can leave a bad throttle with
    // the remote for half a second longer than needed (review of steps
    // 1-7: 0.4-0.56 s, 0.6-1.5 m in SITL). So while the hand-over question
    // is open and during the watch, ask for kRcFastHz; then the default.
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
    // Sent directly: QGC's command queue refuses a second MAV_CMD_SET_MESSAGE_INTERVAL
    // while the first waits 3 s for its answer. If it is lost, the check still
    // works at the usual rate, only slower. Interval 0 = the copter's default.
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

int RcFailsafeController::stepMessages(int axis)
{
    switch (axis) {
    case 0: case 1: return kStepMoveMsgs;     // pitch, roll: about 1 m
    case 2:         return kStepTurnMsgs;     // yaw: about 15 degrees
    default:        return kStepClimbMsgs;    // throttle: about 1 m up or down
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

double RcFailsafeController::gcsThrottleReading() const
{
    // ArduPilot: throttle PWM = RCn_MIN + (RCn_MAX - RCn_MIN) * z / 1000, so
    // remoteThrottle() reads z / 1000 (flipped for a reversed channel).
    const double t = manualNow().z / 1000.0;
    return isReversed(QStringLiteral("RCMAP_THROTTLE"), 3) ? 1.0 - t : t;
}

void RcFailsafeController::sendThrottleReleased(const Manual &m)
{
    // MANUAL_CONTROL with z = INT16_MAX: ArduPilot's manual_override sets the
    // throttle override to 0 (the remote's throttle) and keeps pitch, roll
    // and yaw from the GCS. Vehicle::sendJoystickDataThreadSafe cannot send
    // that value, so the message is packed here the same way.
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
    // RC_CHANNELS_OVERRIDE: 0 on channels 1-8 = give them back to the remote
    // now (else the copter keeps the last GCS values for RC_OVERRIDE_TIME);
    // 0 on 9-18 = ignore.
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

QString RcFailsafeController::gpsOffer() const
{
    switch (m_flow.gpsOffer()) {
    case RcFailsafe::GpsOffer::None:    return QString();
    case RcFailsafe::GpsOffer::Limited: return QStringLiteral("limited");
    case RcFailsafe::GpsOffer::Loiter:  return QStringLiteral("loiter");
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

int RcFailsafeController::watchLeftMs() const
{
    return int(m_flow.watchLeftMs(m_in.nowMs));
}

QString RcFailsafeController::failsafeAction() const
{
    // ArduCopter FS_THR_ENABLE.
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

void RcFailsafeController::letFailsafeContinue() { apply(m_flow.letFailsafeContinue()); emit changed(); }
void RcFailsafeController::reopenAsk()           { m_flow.reopenAsk(); emit changed(); }
void RcFailsafeController::takeControl(bool limited) { apply(m_flow.takeControl(limited)); emit changed(); }
void RcFailsafeController::checkSticks()         { apply(m_flow.checkSticks()); emit changed(); }
void RcFailsafeController::handOver(const QString &pilot) { apply(m_flow.handOver(pilot)); emit changed(); }
void RcFailsafeController::keepControl()         { apply(m_flow.keepControl()); emit changed(); }
void RcFailsafeController::answerDroneMode(bool resume, bool limited) { apply(m_flow.answerDroneMode(resume, limited)); emit changed(); }
void RcFailsafeController::giveBackToFailsafe()  { apply(m_flow.giveBackToFailsafe()); emit changed(); }
void RcFailsafeController::setLimited(bool limited) { apply(m_flow.setLimited(limited)); emit changed(); }
void RcFailsafeController::declineGpsOffer()     { apply(m_flow.declineGpsOffer()); emit changed(); }
void RcFailsafeController::clearMessage()        { m_flow.clearMessage(); emit changed(); }
