/**
 * @file PowerModel.cpp
 * @brief Pre-flight flight time and range from this aircraft's own recorded flights.
 */

#include "PowerModel.h"

#include <QtMath>

#include "DatabaseManager.h"
#include "VehicleProfileManager.h"

PowerModel::PowerModel(QObject *parent)
    : QObject(parent)
{
}

// Minimum number of flight sessions required before using a calibrated model.
// Configurable via check_config database, defaults to 5.
int PowerModel::minCalibrationPoints()
{
    QString val = DatabaseManager::instance().getCheckConfig("power_model", "min_calibration_points");
    if (!val.isEmpty()) { bool ok; int v = val.toInt(&ok); if (ok) return v; }
    return 5;
}

double PowerModel::nominalCellVolts(const QString &chemistry)
{
    // Nominal (mid-discharge) voltage per cell, which is what turns Ah into Wh
    // over a whole discharge. Full-charge voltages would overstate the energy.
    if (chemistry.compare(QStringLiteral("LiHV"), Qt::CaseInsensitive) == 0)  return 3.85;
    if (chemistry.compare(QStringLiteral("LiIon"), Qt::CaseInsensitive) == 0) return 3.6;
    if (chemistry.compare(QStringLiteral("LiFe"), Qt::CaseInsensitive) == 0)  return 3.2;
    return 3.7;   // LiPo and anything we do not recognise
}

double PowerModel::usablePackWh(int series, int parallel, int cellMah, const QString &chemistry,
                                int socPct, double reserve)
{
    if (series <= 0 || parallel <= 0 || cellMah <= 0)
        return -1.0;
    // Same rule as the live battery chip: Ah above the reserve, where the
    // reserve is a share of the whole pack and the result never goes below 0.
    const double capacityAh = parallel * cellMah / 1000.0;
    const double usableAh = VehicleProfileManager::usableAhAboveReserve(capacityAh, socPct, reserve);
    if (usableAh < 0.0)
        return -1.0;
    return usableAh * series * nominalCellVolts(chemistry);
}

QString PowerModel::airframeForKind(const QString &vehicleKind)
{
    if (vehicleKind == QLatin1String("MULTIROTOR"))         return QStringLiteral("MultiRotor");
    if (vehicleKind == QLatin1String("FIXED_WING"))         return QStringLiteral("FixedWing");
    if (vehicleKind == QLatin1String("VTOL_CONVENTIONAL"))  return QStringLiteral("VTOL");
    return QStringLiteral("Unknown");
}

PowerEstimate PowerModel::estimateFromEnergy(const QString &deviceUid, double payloadKg, double usableWh,
                                             double cruiseSpeedMs) const
{
    PowerEstimate est;
    const int needed = minCalibrationPoints();
    // Only what this aircraft really burned: average Wh per minute over whole
    // flights, and Wh per km over the distance it flew (payload-adjusted when
    // flights recorded a payload). No flights yet: no number.
    if (!deviceUid.isEmpty()) {
        const auto db = DatabaseManager::instance().getCalibratedPowerModel(deviceUid, payloadKg, needed);
        est.dataPointCount = db.dataPointCount;
        if (db.isCalibrated && db.hoverWhPerMin > 0.0) {
            est.isCalibrated = true;
            est.hoverWhPerMin = db.hoverWhPerMin;
            est.whPerKm = db.whPerKm > 0.0 ? db.whPerKm : -1.0;
        }
    }
    if (!est.isCalibrated) {
        est.sourceLabel = QStringLiteral("learning: %1 more flight(s) needed").arg(qMax(1, needed - est.dataPointCount));
        return est;
    }
    est.flightTimeMin = usableWh > 0.0 ? usableWh / est.hoverWhPerMin : 0.0;
    if (est.whPerKm > 0.0)
        est.rangeKm = usableWh > 0.0 ? usableWh / est.whPerKm : 0.0;
    else if (cruiseSpeedMs > 0.0)
        est.rangeKm = est.flightTimeMin * 60.0 * cruiseSpeedMs / 1000.0;
    est.sourceLabel = QStringLiteral("from %1 flights").arg(est.dataPointCount);
    return est;
}

QVariantMap PowerModel::preflightEstimate(const QString &deviceUid, double payloadKg) const
{
    QVariantMap m;
    VehicleProfileManager *vpm = VehicleProfileManager::instance();
    // No pack entered for this flight: no estimate (the default pack is never assumed).
    if (!vpm || vpm->estimateCapacityAh() <= 0.0 || vpm->batterySeriesCells() <= 0) {
        m[QStringLiteral("configured")] = false;
        return m;
    }
    // The charge of the selected pack (from the flight controller's mAh
    // counter). Before any battery data arrives we assume a full pack and
    // say so in the label rather than show nothing.
    int soc = vpm->liveSOC();
    const bool assumedFull = soc < 0;
    if (assumedFull)
        soc = 100;

    const double usableWh = usablePackWh(vpm->batterySeriesCells(), vpm->batteryParallelCells(),
                                         vpm->batteryCellMah(), vpm->batteryType(), soc, vpm->batteryReserve());
    const QString airframe = airframeForKind(vpm->vehicleKindString());
    const PowerEstimate est = estimateFromEnergy(deviceUid, payloadKg, qMax(0.0, usableWh), vpm->cruiseSpeedMs());

    m[QStringLiteral("configured")] = true;
    m[QStringLiteral("usableWh")] = usableWh;
    m[QStringLiteral("socPct")] = soc;
    m[QStringLiteral("assumedFull")] = assumedFull;
    m[QStringLiteral("atReserve")] = usableWh <= 0.0;
    m[QStringLiteral("rangeKm")] = est.rangeKm;
    m[QStringLiteral("flightTimeMin")] = est.flightTimeMin;
    m[QStringLiteral("isCalibrated")] = est.isCalibrated;
    m[QStringLiteral("dataPointCount")] = est.dataPointCount;
    m[QStringLiteral("sourceLabel")] = est.sourceLabel;
    m[QStringLiteral("airframe")] = airframe;
    return m;
}
