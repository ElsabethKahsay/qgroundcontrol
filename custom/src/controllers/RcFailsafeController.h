/**
 * @file RcFailsafeController.h
 * @brief Phase 2 GCS failsafe: flying the copter from the GCS when its RC
 *        remote's signal is lost.
 *
 * RcFailsafe::Flow (core/RcFailsafeFlow.h) decides; this reads the copter
 * through TelemetryBridge, carries out the flow's commands on the Vehicle
 * (mode changes, MANUAL_CONTROL 10 times a second, the RC_CHANNELS_OVERRIDE
 * release) and exposes the state to QML as "RcFailsafe".
 *
 * What "RC lost" means here is ArduPilot's own: the RC receiver health bit in
 * SYS_STATUS (proven in SITL; RC_CHANNELS keeps reporting channels after the
 * loss, so it cannot tell).
 *
 * Never sends anything unless the pilot has confirmed flying from the GCS.
 */

#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <functional>

#include "QGCMAVLink.h"

#include "core/RcFailsafeFlow.h"

class TelemetryBridge;
class Vehicle;

class RcFailsafeController : public QObject
{
    Q_OBJECT

    /// "normal", "rcLost", "gcsFlying", "watch"
    Q_PROPERTY(QString state READ state NOTIFY changed)
    /// "rcSignal" or "gcsLink": why the RC-lost dialog/banner is up
    Q_PROPERTY(QString lostReason READ lostReason NOTIFY changed)
    Q_PROPERTY(bool askOpen READ askOpen NOTIFY changed)
    /// "", "rcBack" or "modeSwitch": the hand-over dialog is up when not ""
    Q_PROPERTY(QString handover READ handover NOTIFY changed)
    Q_PROPERTY(QString handoverMode READ handoverMode NOTIFY changed)
    /// The copter changed mode on its own while the GCS flies ("" = none)
    Q_PROPERTY(QString droneModeNotice READ droneModeNotice NOTIFY changed)
    Q_PROPERTY(bool limited READ limited NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(int watchLeftMs READ watchLeftMs NOTIFY changed)
    /// What the copter is flying now, and whether GPS is good enough for Loiter
    Q_PROPERTY(QString mode READ mode NOTIFY changed)
    Q_PROPERTY(bool gpsGood READ gpsGood NOTIFY changed)
    /// Why the GPS is not trusted ("too few satellites"); "" when it is
    Q_PROPERTY(QString gpsReason READ gpsReason NOTIFY changed)
    /// "", "limited" or "loiter": what the GCS offers because of the GPS while it flies
    Q_PROPERTY(QString gpsOffer READ gpsOffer NOTIFY changed)
    /// The check of the remote's throttle before a hand-over:
    /// "", "checking", "ok", "bad", "noReading"
    Q_PROPERTY(QString stickCheck READ stickCheck NOTIFY changed)
    /// The remote's throttle the check read, 0..1 (-1 = none)
    Q_PROPERTY(double stickCheckThrottle READ stickCheckThrottle NOTIFY changed)
    /// What the copter's RC failsafe does (FS_THR_ENABLE), in words
    Q_PROPERTY(QString failsafeAction READ failsafeAction NOTIFY changed)
    /// MANUAL_CONTROL messages sent on this connection
    Q_PROPERTY(int sentCount READ sentCount NOTIFY changed)
    /// How far a button moves the stick, 0.25..1.0 (default 0.5: half the speed)
    Q_PROPERTY(double strength READ strength WRITE setStrength NOTIFY changed)
    /// The sticks being sent now, -1..1 (throttle: -1 down, 0 hold, +1 up)
    Q_PROPERTY(double pitch READ pitch NOTIFY sticksChanged)
    Q_PROPERTY(double roll READ roll NOTIFY sticksChanged)
    Q_PROPERTY(double yaw READ yaw NOTIFY sticksChanged)
    Q_PROPERTY(double throttle READ throttle NOTIFY sticksChanged)
    /// The link while the GCS is involved (step 6): measured round trip (-1 =
    /// not yet), packets lost over 5 s on the way from the drone (QGC's
    /// sequence counts; the way to it is not counted) (-1 = not yet), the newest message's
    /// age, and "good" / "bad" (slow or lossy) / "stale" (no message for 1 s:
    /// controls released)
    Q_PROPERTY(int linkRttMs READ linkRttMs NOTIFY changed)
    Q_PROPERTY(double linkLossPct READ linkLossPct NOTIFY changed)
    Q_PROPERTY(int linkAgeMs READ linkAgeMs NOTIFY changed)
    Q_PROPERTY(QString linkQuality READ linkQuality NOTIFY changed)
    /// RC_FS_TIMEOUT: no new GCS control for this long and the copter flies its
    /// own RC failsafe (SITL step 6), whatever RC_OVERRIDE_TIME says
    Q_PROPERTY(double rcFsTimeoutS READ rcFsTimeoutS NOTIFY changed)
    /// Home from the drone: distance (m, -1 = unknown) and compass direction ("NE")
    Q_PROPERTY(double homeDistanceM READ homeDistanceM NOTIFY changed)
    Q_PROPERTY(QString homeDirection READ homeDirection NOTIFY changed)
    /// Channels the GCS flips because the copter has them reversed (e.g. "pitch")
    Q_PROPERTY(QStringList reversed READ reversed NOTIFY changed)

public:
    explicit RcFailsafeController(QObject *parent = nullptr);

    void setTelemetryBridge(TelemetryBridge *bridge);
    /// Where events go (the flight record); event name, detail.
    void setEventSink(std::function<void(const QString &, const QString &)> sink) { m_sink = std::move(sink); }

    QString state() const;
    QString lostReason() const;
    bool askOpen() const { return m_flow.askOpen(); }
    QString handover() const;
    QString handoverMode() const { return m_flow.handoverMode(); }
    QString droneModeNotice() const { return m_flow.droneModeNotice(); }
    bool limited() const { return m_flow.limited(); }
    QString message() const { return m_flow.message(); }
    int watchLeftMs() const;
    QString mode() const { return m_in.mode; }
    bool gpsGood() const { return m_in.gpsGood; }
    QString gpsReason() const { return m_in.gpsGood ? QString() : m_in.gpsWhy; }
    QString gpsOffer() const;
    QString stickCheck() const;
    int linkRttMs() const { return int(m_in.linkRttMs); }
    double linkLossPct() const { return std::isfinite(m_in.linkLossPct) ? m_in.linkLossPct : -1.0; }
    int linkAgeMs() const { return int(m_in.linkAgeMs); }
    QString linkQuality() const;
    double rcFsTimeoutS() const { return param(QStringLiteral("RC_FS_TIMEOUT"), 1.0); }
    double homeDistanceM() const { return m_homeDistM; }
    QString homeDirection() const { return m_homeDir; }
    /// Compass point (8) for a bearing in degrees.
    static QString compassPoint(double bearingDeg);
    double stickCheckThrottle() const
    { return std::isfinite(m_flow.stickCheckThrottle()) ? m_flow.stickCheckThrottle() : -1.0; }
    QString failsafeAction() const;
    int sentCount() const { return m_sent; }

    Q_INVOKABLE void letFailsafeContinue();
    Q_INVOKABLE void reopenAsk();
    Q_INVOKABLE void takeControl(bool limited);
    /// Releases only the throttle to the remote for a moment and reads it.
    Q_INVOKABLE void checkSticks();
    Q_INVOKABLE void handOver(const QString &pilot);
    Q_INVOKABLE void keepControl();
    Q_INVOKABLE void answerDroneMode(bool resume, bool limited);
    Q_INVOKABLE void giveBackToFailsafe();
    /// Limited mode (AltHold) or back to Loiter while the GCS flies (Loiter only with a good GPS).
    Q_INVOKABLE void setLimited(bool limited);
    Q_INVOKABLE void declineGpsOffer();
    Q_INVOKABLE void clearMessage();

    /// The pilot's controls, each -1..1 before the strength: pitch + forward,
    /// roll + right, yaw + right (clockwise), throttle + up. Only used while
    /// flying from the GCS. The screen sends them again at least every
    /// kStickRefreshMs while anything is held; older than kStickStaleMs they
    /// count as let go (a lost key-release cannot keep the copter moving).
    Q_INVOKABLE void setSticks(double pitch, double roll, double yaw, double throttle);
    Q_INVOKABLE void releaseSticks() { setSticks(0, 0, 0, 0); }

    double strength() const { return m_strength; }
    void setStrength(double s);
    double pitch() const { return m_pitch; }
    double roll() const { return m_roll; }
    double yaw() const { return m_yaw; }
    double throttle() const { return m_throttle; }
    QStringList reversed() const;

    /// What goes into MANUAL_CONTROL for the current sticks: x, y, z, r
    /// (-1000..1000, z 0..1000), with the strength and the copter's channel
    /// reversal applied. Public for tests.
    struct Manual { int x = 0; int y = 0; int z = 500; int r = 0; };
    Manual manualNow() const;
    /// Tests: the channel reversals without a vehicle.
    void setReversedForTest(bool pitch, bool roll, bool yaw, bool throttle)
    { m_revTest = true; m_revPitch = pitch; m_revRoll = roll; m_revYaw = yaw; m_revThr = throttle; }
    void setStickClockForTest(std::function<qint64()> clock) { m_stickClock = std::move(clock); }

    /// One click = one step: a fixed push for a fixed number of the
    /// 10-a-second messages, measured in SITL on this aircraft (Loiter,
    /// LOIT_ACC_MAX_M 5, LOIT_BRK_DELAY 1; sc_rc_step_calibrate.py):
    /// 50 % for 4 messages = 0.91-0.96 m sideways or forward; 50 % for 10 =
    /// 0.97 m up, 1.06 m down; exact message counts (as the app sends them):
    /// 0.90-1.01 m sideways, 0.93-0.96 m up, 1.03 m down; turning 15 % for 6
    /// = 13.5-15.0 degrees (shorter, stronger pushes scattered 6-14 degrees).
    /// In limited mode (AltHold) a step is a short lean and the drone drifts on.
    static constexpr double kStepStrength = 0.5;
    static constexpr int kStepMoveMsgs = 4;
    static constexpr int kStepClimbMsgs = 10;
    static constexpr double kStepTurnStrength = 0.15;
    static constexpr int kStepTurnMsgs = 6;
    static constexpr int kStepMaxQueued = 3;   ///< clicks during a step add up to this many
    /// Tests: what one more MANUAL_CONTROL message does to the steps.
    void stepTickForTest() { advanceSteps(); }
    static constexpr int kStickRefreshMs = 200;
    static constexpr int kStickStaleMs = 600;

    /// Tests: feed the copter's state directly, without a vehicle.
    void feedForTest(const RcFailsafe::Inputs &in) { m_in = in; apply(m_flow.update(in)); emit changed(); }
    bool sendingForTest() const { return m_sendTimer.isActive(); }
    bool peekingForTest() const { return m_peeking; }
    RcFailsafe::LinkMeter &linkMeterForTest() { return m_link; }
    /// Tests: a TIMESYNC answer echoing ts1 arrives.
    void timesyncReplyForTest(qint64 ts1) { m_link.reply(ts1, nowMs()); }
    void resetForTest() { m_sendTimer.stop(); m_flow = RcFailsafe::Flow(); m_in = RcFailsafe::Inputs(); m_actionLog.clear(); emit changed(); }
    /// Tests: what the controller asked of the vehicle ("mode:Loiter", "release", ...).
    QStringList actionsForTest() const { return m_actionLog; }

    static constexpr int kSendHz = 10;

signals:
    void changed();
    void sticksChanged();

private:
    void sample();
    void apply(const QList<RcFailsafe::Command> &cmds);
    void sendControls();
    void sendRelease();
    void sendTimesync();
    void onMessage(const mavlink_message_t &msg);
    void watchVehicle(Vehicle *v);
    RcFailsafe::LinkMeter m_link;
    qint64 m_lastSyncMs = -1;
    QMetaObject::Connection m_msgConn;
    QPointer<Vehicle> m_watched;
    double m_homeDistM = -1;
    QString m_homeDir;
    static constexpr int kSyncMs = 1000;      ///< TIMESYNC while the GCS is involved
    void sendThrottleReleased(const Manual &m);
    /// The throttle the GCS puts on the throttle channel, as remoteThrottle() reads it.
    double gcsThrottleReading() const;
    bool m_peeking = false;     ///< the stick check: throttle released to the remote
    void updateRcRate();
    struct Step { int dir = 0; int left = 0; };   ///< messages left of a click's step
    Step m_steps[4];                              ///< pitch, roll, yaw, throttle
    static int stepMessages(int axis);
    static double stepStrength(int axis);
    void advanceSteps();
    void clearSteps();
    bool m_rcFast = false;      ///< RC_CHANNELS asked for at kRcFastHz (hand-over question, watch)
    static constexpr int kRcFastHz = 10;
    int m_lastZ = 500;          ///< the GCS's own throttle (MANUAL_CONTROL z) last sent
    qint64 m_zSinceMs = 0;      ///< ... since then
    double param(const QString &name, double fallback) const;
    double remoteThrottle() const;
    qint64 nowMs() const;

    QPointer<TelemetryBridge> m_bridge;
    QPointer<Vehicle> m_vehicle;
    RcFailsafe::Flow m_flow;
    RcFailsafe::Inputs m_in;
    QTimer m_sampleTimer;
    QTimer m_sendTimer;
    int m_sent = 0;
    std::function<void(const QString &, const QString &)> m_sink;
    QStringList m_actionLog;
    bool isReversed(const QString &axisParam, int defaultChannel) const;
    qint64 stickNow() const { return m_stickClock ? m_stickClock() : nowMs(); }

    /// Channels 5-16 and RSSI when the GCS took control: what "a switch
    /// moved" is measured from (the GCS overrides only channels 1-4).
    QVariantList m_snapChannels;
    int m_snapRssi = -1;
    bool m_snapValid = false;
    void snapshotRemote();
    void remoteEvidence(bool &moved, bool &modeMoved);
    int m_modePwm = -1;            ///< the mode switch channel's last reading
    qint64 m_modeMovedAtMs = -1;   ///< when it last changed position
    static constexpr int kSwitchMovedUs = 50;

    double m_strength = 0.5;
    double m_pitch = 0, m_roll = 0, m_yaw = 0, m_throttle = 0;
    qint64 m_sticksAtMs = -1;
    bool m_revTest = false, m_revPitch = false, m_revRoll = false, m_revYaw = false, m_revThr = false;
    std::function<qint64()> m_stickClock;
};
