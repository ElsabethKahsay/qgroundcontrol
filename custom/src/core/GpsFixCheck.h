// Checks GPS has a 3D fix with enough satellites and a low enough HDOP, by
// the autopilot's own limits (TelemetryBridge::gpsLimits: AHRS_GPS_MINSATS,
// GPS_HDOP_GOOD / 100). Fails on no fix, a 2D fix, too few satellites or
// HDOP above the limit. With all that met it still warns while the GCS does
// not trust the GPS (TelemetryBridge::gpsPoor: accuracy, EKF glitch, or not
// yet 10 s good): ArduPilot sets home where the copter arms, so home would
// be in the wrong place.
#pragma once
#include "AbstractCheck.h"

class TelemetryBridge;

class GpsFixCheck : public AbstractCheck {
    Q_OBJECT
public:
    explicit GpsFixCheck(TelemetryBridge *telemetry, QObject *parent = nullptr);
    void evaluate() override;
    QString getRationale() const override;
    QStringList getFixSteps() const override;
    QString getThreshold() const override;
    QString getCurrentValueString() const override;

};
