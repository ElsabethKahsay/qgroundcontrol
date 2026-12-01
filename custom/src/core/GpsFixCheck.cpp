#include "GpsFixCheck.h"

#include "TelemetryBridge.h"

#include <cmath>

GpsFixCheck::GpsFixCheck(TelemetryBridge *telemetry, QObject *parent)
    : AbstractCheck(QStringLiteral("nav.gps.fix"),
                    QStringLiteral("GPS Fix"),
                    CheckCategory::Navigation, CheckType::Auto, true, false, parent)
{
    m_telemetry = telemetry;
}

void GpsFixCheck::evaluate()
{
    if (!hasTelemetry()) {
        setStatus(CheckStatus::Pending, QStringLiteral("Waiting for telemetry"));
        return;
    }

    const int fixType = static_cast<int>(getTelemetryDouble(QStringLiteral("gpsFixType")));
    const int sats = static_cast<int>(getTelemetryDouble(QStringLiteral("gpsSatellites")));
    const double lat = getTelemetryDouble(QStringLiteral("gpsLatitude"));
    const double lon = getTelemetryDouble(QStringLiteral("gpsLongitude"));
    const double hdop = getTelemetryDouble(QStringLiteral("gpsHdop"));
    setCurrentValue(sats);

    // The autopilot's own limits (its parameters, or ArduPilot's defaults
    // until they load).
    const GpsTrust::Reading limits = m_telemetry ? m_telemetry->gpsLimits() : GpsTrust::Reading();

    if (fixType == 0) {
        setStatus(CheckStatus::Pending, QStringLiteral("No GPS fix"));
        return;
    }
    if (fixType < 3) {
        setStatus(CheckStatus::Failed, QStringLiteral("2D fix only — need 3D fix"));
        return;
    }
    if (sats < limits.minSatellites) {
        setStatus(CheckStatus::Failed, QStringLiteral("%1 sats — need %2").arg(sats).arg(limits.minSatellites));
        return;
    }
    if (hdop >= 0.0 && std::isfinite(limits.maxHdop) && hdop > limits.maxHdop) {
        setStatus(CheckStatus::Failed,
                  QStringLiteral("HDOP %1 — above the copter's %2 (GPS_HDOP_GOOD)").arg(hdop, 0, 'f', 1).arg(limits.maxHdop, 0, 'f', 1));
        return;
    }
    if (qIsNaN(lat) || qIsNaN(lon)) {
        setStatus(CheckStatus::Pending, QStringLiteral("No GPS position data"));
        return;
    }
    if (qFuzzyIsNull(lat) && qFuzzyIsNull(lon)) {
        setStatus(CheckStatus::Warning, QStringLiteral("Fix acquired but position is origin"));
        return;
    }
    if (qIsNaN(hdop)) {
        setStatus(CheckStatus::Warning, QStringLiteral("3D fix, but HDOP not reported — fix quality unverified"));
        return;
    }
    // Everything above met, but the GCS does not trust the GPS yet.
    if (m_telemetry && m_telemetry->gpsPoor()) {
        setStatus(CheckStatus::Warning,
                  QStringLiteral("GPS unreliable: home would be set in the wrong place (ArduPilot sets home "
                                 "where the copter arms). Wait for the GPS to settle before arming."));
        return;
    }

    QString msg = QStringLiteral("%1 sats, 3D fix").arg(sats);
    if (hdop >= 0.0)
        msg += QStringLiteral(", HDOP %1").arg(hdop, 0, 'f', 1);
    setStatus(CheckStatus::Passed, msg);
}

QString GpsFixCheck::getRationale() const
{
    return QStringLiteral("A 3D GPS fix with sufficient satellites and low HDOP is required for "
                          "accurate position estimation, navigation, and safe autonomous flight.");
}

QStringList GpsFixCheck::getFixSteps() const
{
    return {
        QStringLiteral("Move the vehicle to an open area with clear sky view"),
        QStringLiteral("Ensure the GPS antenna is unobstructed and securely connected"),
        QStringLiteral("Wait for GPS lock — this may take up to 60 seconds"),
        QStringLiteral("Check the copter's AHRS_GPS_MINSATS and GPS_HDOP_GOOD if the fix is marginal")
    };
}

QString GpsFixCheck::getThreshold() const
{
    const GpsTrust::Reading limits = m_telemetry ? m_telemetry->gpsLimits() : GpsTrust::Reading();
    return QStringLiteral("3D fix, >=%1 sats, HDOP <=%2 (the copter's own limits)")
        .arg(limits.minSatellites).arg(limits.maxHdop, 0, 'f', 1);
}

QString GpsFixCheck::getCurrentValueString() const
{
    int sats = static_cast<int>(getTelemetryDouble(QStringLiteral("gpsSatellites")));
    double hdop = getTelemetryDouble(QStringLiteral("gpsHdop"));
    int fix = static_cast<int>(getTelemetryDouble(QStringLiteral("gpsFixType")));
    QString fixStr = fix >= 3 ? QStringLiteral("3D") : fix == 2 ? QStringLiteral("2D") : QStringLiteral("none");
    if (hdop >= 0.0)
        return QStringLiteral("%1 sats, %2 fix, HDOP %3").arg(sats).arg(fixStr).arg(hdop, 0, 'f', 1);
    return QStringLiteral("%1 sats, %2 fix").arg(sats).arg(fixStr);
}
