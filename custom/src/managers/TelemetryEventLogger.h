#pragma once
#include <QObject>

class TelemetryBridge;
class ArmingGate;
class ChecklistEngine;

class TelemetryEventLogger : public QObject
{
    Q_OBJECT
public:
    explicit TelemetryEventLogger(QObject *parent = nullptr);

    void setDependencies(TelemetryBridge *bridge, ArmingGate *gate, ChecklistEngine *engine);

    /// Compliance hook for RTL triggers. Persists an RTL_TRIGGERED event with the
    /// operator attribution; the flight-context values are captured in the DB row
    /// (battery/altitude/sats/mode) by _writeEvent.
    void onRtlTriggered(double altitudeM, double groundSpeedMs, double distanceHomeM);

    /// Low- and critical-battery events fire once the voltage has stayed below
    /// the threshold for holdMs (the copter's BATT_LOW_TIMER), so a
    /// take-off or climb sag does not raise them. Returns true on the step that
    /// fires; fires once per flight (reset with a fresh BatteryAlarm).
    struct BatteryAlarm {
        qint64 belowSinceMs = -1;
        bool fired = false;
    };
    static bool batteryAlarmStep(BatteryAlarm &a, double volts, double threshold, qint64 nowMs, qint64 holdMs)
    {
        if (a.fired || threshold <= 0.0 || volts <= 0.0)
            return false;
        if (volts >= threshold) {
            a.belowSinceMs = -1;
            return false;
        }
        if (a.belowSinceMs < 0)
            a.belowSinceMs = nowMs;
        if (nowMs - a.belowSinceMs < holdMs)
            return false;
        a.fired = true;
        return true;
    }
    /// The copter's own BATT_LOW_VOLT / BATT_CRT_VOLT when set (> 0), else
    /// the fallback (21.0 V / 19.8 V, a 6S pack's 3.5 / 3.3 V per cell).
    /// The copter's own low or critical voltage; 0 (no event) when it has
    /// none set, as the copter itself then has no such failsafe.
    static double batteryThreshold(bool hasParam, double paramVolts)
    {
        return hasParam && paramVolts > 0.0 ? paramVolts : 0.0;
    }

private:
    void _writeEvent(const QString &eventType, const QString &triggeredBy);

    TelemetryBridge  *m_bridge  = nullptr;
    ArmingGate       *m_gate    = nullptr;
    ChecklistEngine  *m_engine  = nullptr;

    double  m_maxAltitude  = 0.0;
    double  m_minBatteryV  = 999.0;
    double  m_maxBatteryV  = 0.0;
    int     m_modeChanges  = 0;
    double  m_maxGroundSpeedMs = 0.0;
    double  m_maxVerticalSpeedMs = 0.0;
    double  m_distanceFlownM = 0.0;
    double  m_batterySumV   = 0.0;
    int     m_batterySamples = 0;
    BatteryAlarm m_warnAlarm;
    BatteryAlarm m_critAlarm;
    // Previous GPS sample for Haversine distance accumulation.
    double  m_prevLat = 0.0;
    double  m_prevLon = 0.0;
    bool    m_hasPrevPosition = false;
};
