/**
 * @file PowerModel.h
 * @brief Pre-flight flight time and range from this aircraft's own recorded flights.
 *
 * The energy left comes from the pack the operator selected. How fast the
 * aircraft burns it is learned from its own past flights; until there are
 * enough of them it says so and gives no number (no per-airframe guesses).
 * Range from flight time uses the aircraft's own cruise speed parameter.
 */
#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

struct PowerEstimate {
    double whPerKm = -1.0;       ///< measured Wh per km; -1 when not learned
    double hoverWhPerMin = -1.0; ///< measured Wh per minute; -1 when not learned
    double rangeKm = -1.0;       ///< -1 when not known
    double flightTimeMin = -1.0; ///< -1 when not known
    QString sourceLabel;         ///< where the numbers come from, or how many flights are still needed
    int dataPointCount = 0;      ///< flights learned from
    bool isCalibrated = false;   ///< enough flights: the numbers are this aircraft's own
};

class PowerModel : public QObject {
    Q_OBJECT
public:
    explicit PowerModel(QObject *parent = nullptr);

    /// Nominal voltage of one cell for a chemistry name used in the pack
    /// dialog (LiPo, LiHV, LiIon, LiFe): the cell makers' figure. Unknown
    /// names are treated as LiPo.
    static double nominalCellVolts(const QString &chemistry);

    /// Wh that may still be used before the reserve, for a pack of
    /// @p series × @p parallel cells of @p cellMah at @p socPct charge.
    /// The reserve is a share of the whole pack. -1 when the pack or the
    /// charge is unknown.
    static double usablePackWh(int series, int parallel, int cellMah, const QString &chemistry,
                               int socPct, double reserve);

    /// The airframe name from the vehicle kind the profile manager resolves
    /// (MULTIROTOR, FIXED_WING, VTOL_CONVENTIONAL).
    static QString airframeForKind(const QString &vehicleKind);

    /// Time and range from the usable energy, with this aircraft's measured
    /// Wh per minute and Wh per km once it has enough flights. Range without
    /// a measured Wh per km: flight time × @p cruiseSpeedMs (the aircraft's
    /// own cruise speed; <= 0 when not known, then no range).
    PowerEstimate estimateFromEnergy(const QString &deviceUid, double payloadKg, double usableWh,
                                     double cruiseSpeedMs) const;

    /// The status-bar estimate for the connected vehicle and selected pack:
    /// {configured, usableWh, socPct, assumedFull, atReserve, rangeKm,
    ///  flightTimeMin, isCalibrated, dataPointCount, sourceLabel, airframe}.
    /// "configured" is false when no pack is set up; rangeKm and
    /// flightTimeMin are -1 until the aircraft has enough flights.
    Q_INVOKABLE QVariantMap preflightEstimate(const QString &deviceUid, double payloadKg) const;

    /// Flights needed before the numbers are this aircraft's own (from the
    /// check_config table, 5 when not set).
    static int minCalibrationPoints();
};
