// Phase 2 GCS failsafe: the aircraft settings that would stop the GCS flying
// the copter after RC loss (PHASE2_PLAN.md, "Settings on the aircraft").
// Read only; the GCS never writes them.
//   - RC_OPTIONS bit 1 (ignore MAVLink overrides): the GCS controls do nothing.
//   - MAV_GCS_SYSID (SYSID_MYGCS before 4.7) and MAV_GCS_SYSID_HI: the copter
//     accepts controls only from these system ids; the GCS's must be one.
//   - RC_OVERRIDE_TIME: 0 turns the GCS controls off; -1 never times out:
//     after a lost GCS link the last GCS values stay on pitch, roll, yaw and
//     throttle for good, so a returning remote could never take them back
//     (only the GCS's release clears them, and it cannot reach the copter);
//     long values delay the remote's return the same way. (The copter's own
//     RC failsafe does not wait for it: it acts when no new GCS control
//     arrives for RC_FS_TIMEOUT; SITL step 6.)
//   - FS_THR_ENABLE: 0 turns ArduCopter's RC failsafe off, and with it the
//     only sign of RC loss the GCS gets (SYS_STATUS RC health).
// A warning, not a blocker: the drone flies normally without this feature.
#pragma once
#include <functional>

#include "AbstractCheck.h"

class TelemetryBridge;

class GcsControlParamCheck : public AbstractCheck {
    Q_OBJECT
public:
    explicit GcsControlParamCheck(TelemetryBridge *telemetry, QObject *parent = nullptr);
    void evaluate() override;

    QString getRationale() const override;
    QStringList getFixSteps() const override;
    QString getThreshold() const override;

    /// The GCS's own MAVLink system id (QGC's, 255 by default); tests replace it.
    void setGcsSysIdProvider(std::function<int()> provider) { m_gcsSysId = std::move(provider); }

    static constexpr int kIgnoreOverridesBit = 1;     ///< RC_OPTIONS bit 1
    static constexpr double kLongOverrideS = 10.0;    ///< longer keeps a returning remote off its sticks after the GCS link drops

private:
    int gcsSysId() const;
    std::function<int()> m_gcsSysId;
};
