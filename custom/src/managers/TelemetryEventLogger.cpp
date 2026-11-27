#include "TelemetryEventLogger.h"
#include "TelemetryBridge.h"
#include "ArmingGate.h"
#include "ChecklistEngine.h"
#include "FlightSession.h"
#include "DatabaseManager.h"
#include "OperatorManager.h"
#include "utils/GeoUtil.h"
#include "utils/MonotonicClock.h"

#include <QtMath>

TelemetryEventLogger::TelemetryEventLogger(QObject *parent)
    : QObject(parent)
{
}

void TelemetryEventLogger::setDependencies(TelemetryBridge *bridge, ArmingGate *gate, ChecklistEngine *engine)
{
    if (m_bridge == bridge && m_gate == gate && m_engine == engine)
        return;

    if (m_bridge) {
        disconnect(m_bridge, nullptr, this, nullptr);
    }
    if (m_gate) {
        disconnect(m_gate, nullptr, this, nullptr);
    }
    if (m_engine) {
        disconnect(m_engine, nullptr, this, nullptr);
    }

    m_bridge = bridge;
    m_gate = gate;
    m_engine = engine;

    if (m_gate) {
        connect(m_gate, &ArmingGate::vehicleArmed, this, [this]() {
            m_maxAltitude = 0.0;
            m_minBatteryV = 999.0;
            m_maxBatteryV = 0.0;
            m_modeChanges = 0;
            m_maxGroundSpeedMs = 0.0;
            m_maxVerticalSpeedMs = 0.0;
            m_distanceFlownM = 0.0;
            m_batterySumV = 0.0;
            m_batterySamples = 0;
            m_warnAlarm = BatteryAlarm{};
            m_critAlarm = BatteryAlarm{};
            m_hasPrevPosition = false;
        });

        connect(m_gate, &ArmingGate::vehicleDisarmed, this, [this]() {
            FlightSession *fs = FlightSession::instance();
            if (fs) {
                double avgBatteryV = (m_batterySamples > 0) ? (m_batterySumV / m_batterySamples) : 0.0;
                fs->onDisarmedWithStats(m_maxAltitude, m_minBatteryV, m_maxBatteryV, m_modeChanges,
                                        m_maxGroundSpeedMs, m_maxVerticalSpeedMs,
                                        m_distanceFlownM, avgBatteryV);
            }
        });
    }

    if (m_bridge) {
        connect(m_bridge, &TelemetryBridge::flightModeChanged, this, [this]() {
            m_modeChanges++;
            _writeEvent(QStringLiteral("MODE_CHANGE"), m_bridge->flightMode());
        });

        connect(m_bridge, &TelemetryBridge::rtlTriggered,
                this, &TelemetryEventLogger::onRtlTriggered);

        connect(m_bridge, &TelemetryBridge::groundSpeedChanged, this, [this]() {
            double gs = m_bridge->groundSpeed();
            if (gs > 0.0)
                m_maxGroundSpeedMs = qMax(m_maxGroundSpeedMs, gs);
        });

        connect(m_bridge, &TelemetryBridge::verticalSpeedChanged, this, [this]() {
            double vs = qAbs(m_bridge->verticalSpeed());
            if (vs > 0.0)
                m_maxVerticalSpeedMs = qMax(m_maxVerticalSpeedMs, vs);
        });

        connect(m_bridge, &TelemetryBridge::gpsPositionChanged, this, [this]() {
            double lat = m_bridge->gpsLatitude();
            double lon = m_bridge->gpsLongitude();
            if (qAbs(lat) < 0.0001 && qAbs(lon) < 0.0001)
                return; // no valid fix yet
            if (m_hasPrevPosition) {
                m_distanceFlownM += GeoUtil::haversineMeters(m_prevLat, m_prevLon, lat, lon);
            }
            m_prevLat = lat;
            m_prevLon = lon;
            m_hasPrevPosition = true;
        });

        connect(m_bridge, &TelemetryBridge::batteryVoltageChanged, this, [this]() {
            double v = m_bridge->batteryVoltage();
            if (v <= 0.0) return;
            m_maxBatteryV = qMax(m_maxBatteryV, v);
            m_minBatteryV = qMin(m_minBatteryV, v);
            m_batterySumV += v;
            m_batterySamples++;

            // The copter's own low/critical voltages, held for its own
            // BATT_LOW_TIMER (batteryAlarmStep). The voltage changes
            // continuously in flight, so this is re-evaluated on every reading.
            const qint64 now = MonotonicClock::nowMs();
            const qint64 holdMs = m_bridge->battLowTimerMs();
            const double warnV = batteryThreshold(m_bridge->hasParameter(QStringLiteral("BATT_LOW_VOLT")),
                                                  m_bridge->parameterValue(QStringLiteral("BATT_LOW_VOLT"), 0.0f));
            const double critV = batteryThreshold(m_bridge->hasParameter(QStringLiteral("BATT_CRT_VOLT")),
                                                  m_bridge->parameterValue(QStringLiteral("BATT_CRT_VOLT"), 0.0f));
            if (batteryAlarmStep(m_warnAlarm, v, warnV, now, holdMs))
                _writeEvent(QStringLiteral("BATTERY_WARN"), QString());
            if (batteryAlarmStep(m_critAlarm, v, critV, now, holdMs))
                _writeEvent(QStringLiteral("BATTERY_CRIT"), QString());
        });
    }
}

void TelemetryEventLogger::onRtlTriggered(double altitudeM, double groundSpeedMs, double distanceHomeM)
{
    Q_UNUSED(altitudeM);
    Q_UNUSED(groundSpeedMs);
    Q_UNUSED(distanceHomeM);

    QString triggeredBy;
    if (OperatorManager *om = OperatorManager::instance()) {
        triggeredBy = om->currentOperatorName();
    }
    _writeEvent(QStringLiteral("RTL_TRIGGERED"), triggeredBy);
}

void TelemetryEventLogger::_writeEvent(const QString &eventType, const QString &triggeredBy)
{
    // The flight's Flight History row: FlightSession's own (the old form
    // flow) or, as for every flight now, the one SessionRecorder opened at
    // the arm. With neither (on the ground), nothing is written.
    FlightSession *fs = FlightSession::instance();
    const int flightId = (fs && fs->currentFlightId() > 0) ? fs->currentFlightId()
                                                         : DatabaseManager::instance().recordingHistoryFlightId();
    if (flightId <= 0)
        return;

    double batteryV = m_bridge ? m_bridge->batteryVoltage() : 0.0;
    double altitudeM = m_bridge ? m_bridge->altitudeRelative() : 0.0;
    int gpsSats = m_bridge ? m_bridge->gpsSatellites() : 0;
    QString flightMode = m_bridge ? m_bridge->flightMode() : QString();

    DatabaseManager::instance().insertTelemetryEvent(
        flightId, eventType, triggeredBy,
        batteryV, altitudeM, gpsSats, flightMode);
}
