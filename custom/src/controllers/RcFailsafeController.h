/**
 * GCS failsafe: lets the pilot fly the copter from the GCS when the RC
 *        remote's signal is lost, and land it from the GCS at any time.
 *
 * RcFailsafe::Flow (core/RcFailsafeFlow.h) makes the decisions. This class
 * samples the copter through TelemetryBridge five times a second, runs the
 * flow, and carries out what it returns on the Vehicle: mode changes,
 * MANUAL_CONTROL at 10 Hz, the RC_CHANNELS_OVERRIDE release, go-to points.
 * It is exposed to QML as "RcFailsafe".
 *
 * "RC lost" is ArduPilot's own judgement: the RC receiver health bit in
 * SYS_STATUS. RC_CHANNELS keeps reporting the last values after a loss, so it
 * cannot be used for that.
 *
 * Nothing is sent to the copter unless the pilot asked for it.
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

    // ---- Where things stand
    /// "normal", "rcLost", "gcsFlying" or "watch"
    Q_PROPERTY(QString state READ state NOTIFY changed)
    /// "rcSignal" or "gcsLink": why the RC-lost dialog is up
    Q_PROPERTY(QString lostReason READ lostReason NOTIFY changed)
    Q_PROPERTY(bool askOpen READ askOpen NOTIFY changed)
    /// For the failsafe banner, "" = nothing to say
    Q_PROPERTY(QString message READ message NOTIFY changed)
    /// The copter's flight mode now
    Q_PROPERTY(QString mode READ mode NOTIFY changed)
    /// What FS_THR_ENABLE makes the copter do, in words
    Q_PROPERTY(QString failsafeAction READ failsafeAction NOTIFY changed)
    /// RC_FS_TIMEOUT: how long after the last GCS control the copter's own
    /// RC failsafe takes over
    Q_PROPERTY(double rcFsTimeoutS READ rcFsTimeoutS NOTIFY changed)
    Q_PROPERTY(bool gpsGood READ gpsGood NOTIFY changed)
    /// Why the GPS is not trusted, "" when it is
    Q_PROPERTY(QString gpsReason READ gpsReason NOTIFY changed)
    Q_PROPERTY(double homeDistanceM READ homeDistanceM NOTIFY changed)
    /// Compass point to home, "NE"
    Q_PROPERTY(QString homeDirection READ homeDirection NOTIFY changed)

    // ---- RC lost during a mission
    /// "Continue the mission" can be offered
    Q_PROPERTY(bool missionOffered READ missionOffered NOTIFY changed)
    /// The pilot sent it back to the mission and it is flying it
    Q_PROPERTY(bool missionContinued READ missionContinued NOTIFY changed)

    // ---- Flying from the GCS
    /// Flying without GPS hold, in AltHold or Stabilize. The flow switches
    /// between this and Loiter by itself as the GPS changes.
    Q_PROPERTY(bool limited READ limited NOTIFY changed)
    /// Limited mode is Stabilize (true) or AltHold: now, and as saved for this aircraft
    Q_PROPERTY(bool limitedStabilize READ limitedStabilize NOTIFY changed)
    Q_PROPERTY(bool savedStabilize READ savedStabilize NOTIFY changed)
    /// "AltHold" or "Stabilize"
    Q_PROPERTY(QString limitedName READ limitedName NOTIFY changed)
    /// A mode the copter picked by itself while the GCS flies, "" = none
    Q_PROPERTY(QString droneModeNotice READ droneModeNotice NOTIFY changed)
    /// Button strength, 0.25..1.0
    Q_PROPERTY(double strength READ strength WRITE setStrength NOTIFY changed)
    /// The sticks being sent, -1..1 (throttle: -1 down, 0 hold, +1 up)
    Q_PROPERTY(double pitch READ pitch NOTIFY sticksChanged)
    Q_PROPERTY(double roll READ roll NOTIFY sticksChanged)
    Q_PROPERTY(double yaw READ yaw NOTIFY sticksChanged)
    Q_PROPERTY(double throttle READ throttle NOTIFY sticksChanged)
    /// Axes the GCS flips because the copter has their channel reversed
    Q_PROPERTY(QStringList reversed READ reversed NOTIFY changed)
    /// MANUAL_CONTROL messages sent on this connection
    Q_PROPERTY(int sentCount READ sentCount NOTIFY changed)

    // ---- Flying the whole flight from the GCS (GCS mode on the top bar)
    Q_PROPERTY(bool wholeFlight READ wholeFlight NOTIFY changed)
    /// On the ground, waiting for "Take off"; the pad does nothing yet
    Q_PROPERTY(bool onPad READ onPad NOTIFY changed)
    Q_PROPERTY(bool canTakeOff READ canTakeOff NOTIFY changed)
    /// The remote is flying in GCS mode and the GCS may take over
    Q_PROPERTY(bool canTakeFromRemote READ canTakeFromRemote NOTIFY changed)

    // ---- The link, measured once the RC is lost
    /// TIMESYNC round trip in ms, -1 = not yet
    Q_PROPERTY(int linkRttMs READ linkRttMs NOTIFY changed)
    /// Packets lost from the copter over 5 s, -1 = not yet. Losses towards
    /// the copter cannot be counted.
    Q_PROPERTY(double linkLossPct READ linkLossPct NOTIFY changed)
    Q_PROPERTY(int linkAgeMs READ linkAgeMs NOTIFY changed)
    /// "good", "bad" (slow or lossy) or "stale" (nothing for 1 s: controls neutral)
    Q_PROPERTY(QString linkQuality READ linkQuality NOTIFY changed)

    // ---- Handing back to the remote
    /// "", "rcBack" or "modeSwitch"; the hand-over dialog is up unless ""
    Q_PROPERTY(QString handover READ handover NOTIFY changed)
    Q_PROPERTY(QString handoverMode READ handoverMode NOTIFY changed)
    /// "", "checking", "ok", "bad" or "noReading"
    Q_PROPERTY(QString stickCheck READ stickCheck NOTIFY changed)
    /// The remote's throttle the check read, 0..1, -1 = none
    Q_PROPERTY(double stickCheckThrottle READ stickCheckThrottle NOTIFY changed)
    Q_PROPERTY(int watchLeftMs READ watchLeftMs NOTIFY changed)

    // ---- Landing from the GCS
    /// In flight, so a landing can be asked for
    Q_PROPERTY(bool canLand READ canLand NOTIFY changed)
    /// A point can be picked on the map: in flight, good GPS, position known
    Q_PROPERTY(bool canLandAt READ canLandAt NOTIFY changed)
    /// "", "goingTo" or "landing"
    Q_PROPERTY(QString landing READ landing NOTIFY changed)
    /// Metres to the point while going there, -1 otherwise
    Q_PROPERTY(double landDistanceM READ landDistanceM NOTIFY changed)
    Q_PROPERTY(double landLat READ landLat NOTIFY changed)
    Q_PROPERTY(double landLon READ landLon NOTIFY changed)
    /// Farthest point allowed: ours, or QGC's go-to limit if that is lower
    Q_PROPERTY(double landAtMaxM READ landAtMaxM NOTIFY changed)
    /// Progress and outcome of a landing, for the Fly view
    Q_PROPERTY(QString landMessage READ landMessage NOTIFY changed)
    /// The Fly view is waiting for a tap on the map. Shared by the toolbar,
    /// the GCS pad and the map; drops by itself when canLandAt goes false.
    Q_PROPERTY(bool landPicking READ landPicking WRITE setLandPicking NOTIFY changed)

public:
    explicit RcFailsafeController(QObject *parent = nullptr);

    void setTelemetryBridge(TelemetryBridge *bridge);
    /// Where events go (the flight record): event name, detail.
    void setEventSink(std::function<void(const QString &, const QString &)> sink) { m_sink = std::move(sink); }

    /// Where the AltHold/Stabilize choice is kept, by aircraft UID.
    struct LimitedModeStore {
        std::function<QString()> uid;                       ///< "" = not known yet
        std::function<bool(const QString &)> stabilize;
        std::function<bool(const QString &, bool)> save;
    };
    void setLimitedModeStore(LimitedModeStore store) { m_limitedStore = std::move(store); }

    void setGcsModeProvider(std::function<bool()> provider) { m_gcsMode = std::move(provider); }
    /// Aircraft settings that rule out a flight from the GCS, "" = none.
    QString gcsFlightProblem() const;

    bool wholeFlight() const { return m_flow.wholeFlight(); }
    bool onPad() const { return m_flow.onPad(); }
    bool canTakeOff() const { return m_flow.canTakeOff(); }
    bool canTakeFromRemote() const { return m_flow.canTakeFromRemote(); }

    QString state() const;
    QString lostReason() const;
    bool askOpen() const { return m_flow.askOpen(); }
    QString message() const { return m_flow.message(); }
    QString mode() const { return m_in.mode; }
    QString failsafeAction() const;
    double rcFsTimeoutS() const { return param(QStringLiteral("RC_FS_TIMEOUT"), 1.0); }
    bool gpsGood() const { return m_in.gpsGood; }
    QString gpsReason() const { return m_in.gpsGood ? QString() : m_in.gpsWhy; }
    double homeDistanceM() const { return m_homeDistM; }
    QString homeDirection() const { return m_homeDir; }
    static QString compassPoint(double bearingDeg);

    bool missionOffered() const { return m_flow.missionOffered(); }
    bool missionContinued() const { return m_flow.missionContinued(); }

    bool limited() const { return m_flow.limited(); }
    bool limitedStabilize() const { return m_flow.limitedMode() == RcFailsafe::kStabilize; }
    bool savedStabilize() const { return m_flow.savedLimitedMode() == RcFailsafe::kStabilize; }
    QString limitedName() const { return RcFailsafe::Flow::shortName(m_flow.limitedMode()); }
    QString droneModeNotice() const { return m_flow.droneModeNotice(); }
    double strength() const { return m_strength; }
    void setStrength(double s);
    double pitch() const { return m_pitch; }
    double roll() const { return m_roll; }
    double yaw() const { return m_yaw; }
    double throttle() const { return m_throttle; }
    QStringList reversed() const;
    int sentCount() const { return m_sent; }

    int linkRttMs() const { return int(m_in.linkRttMs); }
    double linkLossPct() const { return std::isfinite(m_in.linkLossPct) ? m_in.linkLossPct : -1.0; }
    int linkAgeMs() const { return int(m_in.linkAgeMs); }
    QString linkQuality() const;

    QString handover() const;
    QString handoverMode() const { return m_flow.handoverMode(); }
    QString stickCheck() const;
    double stickCheckThrottle() const
    { return std::isfinite(m_flow.stickCheckThrottle()) ? m_flow.stickCheckThrottle() : -1.0; }
    int watchLeftMs() const { return int(m_flow.watchLeftMs(m_in.nowMs)); }

    bool canLand() const { return m_flow.canLand(); }
    bool canLandAt() const { return m_flow.canLandAt(); }
    QString landing() const;
    double landDistanceM() const
    { return std::isfinite(m_flow.landDistanceM()) ? m_flow.landDistanceM() : -1.0; }
    double landLat() const { return m_flow.landLat(); }
    double landLon() const { return m_flow.landLon(); }
    double landAtMaxM() const { return m_flow.landAtMaxM(); }
    QString landMessage() const { return m_flow.landMessage(); }
    bool landPicking() const { return m_landPicking; }
    void setLandPicking(bool picking);

    // RC-lost dialog and banner
    Q_INVOKABLE void letFailsafeContinue();
    Q_INVOKABLE void continueMission();
    Q_INVOKABLE void reopenAsk();
    Q_INVOKABLE void takeControl(bool limited);
    Q_INVOKABLE void giveBackToFailsafe();
    Q_INVOKABLE void setLimited(bool limited);
    /// AltHold or Stabilize for this RC loss only.
    Q_INVOKABLE void useStabilize(bool stabilize);
    /// Saves the choice for this aircraft. False while armed, or before the
    /// aircraft is known.
    Q_INVOKABLE bool saveStabilize(bool stabilize);
    Q_INVOKABLE QString limitedHint(bool stabilize) const;
    Q_INVOKABLE void answerDroneMode(bool resume, bool limited);
    Q_INVOKABLE void clearMessage();

    // Whole flight
    Q_INVOKABLE void takeOff(double altM);
    Q_INVOKABLE void takeFromRemote();
    Q_INVOKABLE void offerToRemote();

    // Hand-over dialog
    /// Hands only the throttle to the remote for a moment and reads it.
    Q_INVOKABLE void checkSticks();
    Q_INVOKABLE void handOver(const QString &pilot);
    Q_INVOKABLE void keepControl();

    // Landing
    Q_INVOKABLE void landHere();
    Q_INVOKABLE void landAt(double lat, double lon);
    Q_INVOKABLE void cancelLanding();
    /// Metres from the copter to a point, -1 if its position is unknown.
    Q_INVOKABLE double distanceToM(double lat, double lon) const;

    /// The GCS pad: each axis -1..1 before the strength. Pitch + forward, roll
    /// + right, yaw + clockwise, throttle + up. The screen repeats the call at
    /// least every kStickRefreshMs while something is held; anything older
    /// than kStickStaleMs counts as let go, so a lost key-release cannot keep
    /// the copter moving.
    Q_INVOKABLE void setSticks(double pitch, double roll, double yaw, double throttle);
    Q_INVOKABLE void releaseSticks() { setSticks(0, 0, 0, 0); }

    /// MANUAL_CONTROL x, y, z, r for the current sticks (-1000..1000, z
    /// 0..1000), with strength and channel reversal applied.
    struct Manual { int x = 0; int y = 0; int z = 500; int r = 0; };
    Manual manualNow() const;

    static constexpr int kSendHz = 10;
    static constexpr int kStickRefreshMs = 200;
    static constexpr int kStickStaleMs = 600;

    // One click on the pad is a fixed push for a fixed number of messages,
    // whatever the Speed slider says. Measured in SITL with this aircraft's
    // parameters (sc_rc_step_calibrate.py), Loiter:
    //   50 % for 4 messages   0.90-1.01 m sideways or forward
    //   50 % for 10 messages  0.93-0.96 m up, 1.03 m down
    //   10 % for 2 messages   -1.2 to +2.8 degrees of turn
    // A turn click is the smallest push that turns at all, shown as "1-2
    // degrees". It cannot be an exact degree: the heading controller
    // overshoots and settles a degree or two either side after any push
    // (with no push it does not move), so a single push from 8 % to 20 %
    // gave anything from -4.4 to +3 degrees.
    // In limited mode a sideways click is a short lean and the copter drifts on.
    static constexpr double kStepStrength = 0.5;
    static constexpr int kStepMoveMsgs = 4;
    static constexpr int kStepClimbMsgs = 10;
    static constexpr double kStepTurnStrength = 0.10;
    static constexpr int kStepTurnMsgs = 2;
    static constexpr int kStepMaxQueued = 3;   ///< extra clicks during a step queue up to this
    /// In Stabilize the throttle moves only this share of its range either
    /// side of hover (mid-stick), whatever the Speed slider says.
    static constexpr double kLimitedThrottleSpan = 0.15;

    // Test hooks
    void feedForTest(const RcFailsafe::Inputs &in);
    void resetForTest();
    bool sendingForTest() const { return m_sendTimer.isActive(); }
    bool peekingForTest() const { return m_peeking; }
    RcFailsafe::LinkMeter &linkMeterForTest() { return m_link; }
    void timesyncReplyForTest(qint64 ts1) { m_link.reply(ts1, nowMs()); }
    /// What was asked of the vehicle: "mode:Loiter", "goto:lat,lon", "release", ...
    QStringList actionsForTest() const { return m_actionLog; }
    void setReversedForTest(bool pitch, bool roll, bool yaw, bool throttle)
    { m_revTest = true; m_revPitch = pitch; m_revRoll = roll; m_revYaw = yaw; m_revThr = throttle; }
    void setStickClockForTest(std::function<qint64()> clock) { m_stickClock = std::move(clock); }
    void stepTickForTest() { advanceSteps(); }

signals:
    void changed();
    void sticksChanged();

private:
    struct Step { int dir = 0; int left = 0; };   // messages left of a click's push

    // Sampling and the flow
    void sample();
    void loadLimitedMode();
    void runFlow(const RcFailsafe::Inputs &in);
    void apply(const QList<RcFailsafe::Command> &cmds);
    void forgetVehicle();

    // Sending
    void sendControls();
    void sendThrottleReleased(const Manual &m);
    void sendRelease();
    void sendTimesync();
    void updateRcRate();
    double gcsThrottleReading() const;

    // The remote, read through RC_CHANNELS
    double remoteThrottle() const;
    void snapshotRemote();
    void remoteEvidence(bool &moved, bool &modeMoved);
    bool isReversed(const QString &axisParam, int defaultChannel) const;

    // Click steps
    static int stepMessages(int axis);
    static double stepStrength(int axis);
    void advanceSteps();
    void clearSteps();

    void watchVehicle(Vehicle *v);
    void onMessage(const mavlink_message_t &msg);
    double param(const QString &name, double fallback) const;
    qint64 nowMs() const;
    qint64 stickNow() const { return m_stickClock ? m_stickClock() : nowMs(); }

    static constexpr int kSyncMs = 1000;           // TIMESYNC interval while the GCS is involved
    static constexpr int kRcFastHz = 10;           // RC_CHANNELS rate during a hand-over
    static constexpr int kSwitchMovedUs = 50;

    QPointer<TelemetryBridge> m_bridge;
    QPointer<Vehicle> m_vehicle;
    RcFailsafe::Flow m_flow;
    RcFailsafe::Inputs m_in;
    QTimer m_sampleTimer;
    QTimer m_sendTimer;
    std::function<void(const QString &, const QString &)> m_sink;
    LimitedModeStore m_limitedStore;
    std::function<bool()> m_gcsMode;
    QString m_limitedUid;           // aircraft the saved choice was read for
    QStringList m_actionLog;
    bool m_landPicking = false;

    // Link
    RcFailsafe::LinkMeter m_link;
    qint64 m_lastSyncMs = -1;
    QPointer<Vehicle> m_watched;
    QMetaObject::Connection m_msgConn;
    bool m_rcFast = false;
    double m_homeDistM = -1;
    QString m_homeDir;

    // What we send
    int m_sent = 0;
    double m_strength = 0.5;
    double m_pitch = 0, m_roll = 0, m_yaw = 0, m_throttle = 0;
    qint64 m_sticksAtMs = -1;
    Step m_steps[4];                // pitch, roll, yaw, throttle
    bool m_peeking = false;         // stick check: throttle handed to the remote
    int m_lastZ = 500;              // our last MANUAL_CONTROL z
    qint64 m_zSinceMs = 0;

    // Channels 5-16 and RSSI when the GCS took control; "a switch moved" is
    // measured against these. The GCS only overrides channels 1-4.
    QVariantList m_snapChannels;
    int m_snapRssi = -1;
    bool m_snapValid = false;
    int m_modePwm = -1;
    qint64 m_modeMovedAtMs = -1;

    std::function<qint64()> m_stickClock;
    bool m_revTest = false, m_revPitch = false, m_revRoll = false, m_revYaw = false, m_revThr = false;
};
