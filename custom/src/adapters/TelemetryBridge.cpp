/// @file TelemetryBridge.cpp
/// @brief Implementation of the TelemetryBridge telemetry adapter.
///
/// This file wires up all Vehicle Fact signals, raw MAVLink message handlers,
/// and a periodic 200ms polling timer to keep cached telemetry values current.
/// MAVLink message decoding is handled in _handleMavlinkMessage() via a switch
/// on message.msgid. Connection quality is computed from heartbeat arrival timing
/// combined with the communication drop rate.

#include "TelemetryBridge.h"
#include "core/MotorTable.h"

#include <QDateTime>
#include <QDebug>
#include <QPointer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QTimer>
#include <QUuid>
#include <cmath>
#include <limits>
#include <QtMath>

#include "FactSystem/Fact.h"
#include "FactSystem/FactMetaData.h"
#include "FactSystem/ParameterManager.h"
#include "MissionManager/MissionManager.h"
#include "MissionManager/PlanManager.h"
#include "MultiVehicleManager.h"
#include "QGCApplication.h"
#include "QmlObjectListModel.h"
#include "Vehicle/FactGroups/VehicleBatteryFactGroup.h"
#include "Vehicle/FactGroups/VehicleEstimatorStatusFactGroup.h"
#include "Vehicle/FactGroups/VehicleVibrationFactGroup.h"
#include "Vehicle/FactGroups/VehicleWindFactGroup.h"
#include "Vehicle/Vehicle.h"
#include "utils/MonotonicClock.h"
#include "core/ParameterWatchlist.h"
#include "core/ArmingGate.h"
#include "managers/FlightSession.h"
#include "utils/Config.h"
#include "utils/DatabaseManager.h"
#include "utils/GeoUtil.h"

/// Logging category for TelemetryBridge debug/warning output.
Q_LOGGING_CATEGORY(telemetryBridgeLog, "telemetry.bridge")

namespace {
// Exponential moving average for battery current: alpha = 1 - exp(-1/10) for a
// ~10 s time constant when BATTERY_STATUS streams at ~1 Hz.
constexpr double kBattCurrentEmaAlpha = 0.095;
// BATTERY_STATUS stale threshold in milliseconds.
constexpr qint64 kBatteryStaleMs = 5000;

// A new reading differs from the one held by more than `step`, or nothing is
// held yet: a reading that starts as NaN ("not known") must take the first
// value, and any comparison with NaN is false.
inline bool changedBy(double now, double was, double step)
{
    return std::isnan(was) || qAbs(now - was) > step;
}

// Battery SOC is a 0-100 percentage; anything outside that range (255 when the
// flight controller has no battery configured, QNaN before first telemetry)
// means "we don't know" and must be surfaced as -1, never as a bogus number.
int normalizeBatterySoc(int raw) { return (raw >= 0 && raw <= 100) ? raw : -1; }

// ---------------------------------------------------------------------------
// Fork-native ArduPilot RTL.
//
// The RTL custom-mode numbers come from the real ArduPilot mode enums
// (source files in the ArduPilot tree):
//   - ArduCopter/mode.h   : enum Number { ..., LOITER=5, RTL=6, ... }
//   - ArduPlane/mode.h    : enum Number { ..., AUTO=10, RTL=11, ... }
//   - APMrover2/mode.h    : enum Number { ..., AUTO=10, RTL=11, ... }
// A DO_SET_MODE command-long carries them as param2 (param1 must be
// MAV_MODE_FLAG_CUSTOM_MODE_ENABLED = 1 << 7 = 128). DO_SET_MODE changes the
// mode only; the armed state is untouched.
// ---------------------------------------------------------------------------
constexpr int kCopterRtlModeNumber     = 6;
constexpr int kPlaneRoverRtlModeNumber = 11;

bool isPlaneFamily(MAV_TYPE type)
{
    switch (type) {
    case MAV_TYPE_FIXED_WING:
    case MAV_TYPE_GROUND_ROVER:
    case MAV_TYPE_SURFACE_BOAT:
    case MAV_TYPE_VTOL_TAILSITTER_DUOROTOR:
    case MAV_TYPE_VTOL_TAILSITTER_QUADROTOR:
    case MAV_TYPE_VTOL_TILTROTOR:
    case MAV_TYPE_VTOL_FIXEDROTOR:
    case MAV_TYPE_VTOL_TAILSITTER:
    case MAV_TYPE_VTOL_TILTWING:
        return true;
    default:
        return false;
    }
}

// ArduPilot RTL custom-mode number for the given MAV_TYPE.
int rtlModeNumberFor(MAV_TYPE type)
{
    return isPlaneFamily(type) ? kPlaneRoverRtlModeNumber : kCopterRtlModeNumber;
}

// Whether the vehicle's reported flight mode (heartbeat `custom_mode`) matches
// the given ArduPilot mode number. Compare the RAW custom mode, not the
// rendered name: with the firmware plugin enabled the plugin renders a friendly
// name ("RTL") and FlightModeUtil::planeModeNumber() decodes it with the
// *Plane* table, which returns 11 for every vehicle type — so an ArduCopter RTL
// (custom mode 6) could never confirm. The raw value is also what we send as
// DO_SET_MODE param2, so this compares like with like.
bool isArduPilotModeReported(const Vehicle* vehicle, int modeNumber)
{
    return static_cast<int>(vehicle->customMode()) == modeNumber;
}

// Name of the child object that tracks a pending RTL confirmation.
const char *const kRtlConfirmWaitName = "rtlConfirmWait";
constexpr int kRtlConfirmTimeoutMs = 5000;
}  // namespace

TelemetryBridge::TelemetryBridge(QObject* parent) : QObject(parent) {
    _streamLastMs.fill(MonotonicClock::kNever);   // no stream has arrived yet

    // Fire the polling timer every 200ms to pick up values that aren't pushed via signals.
    _updateTimer.setInterval(kTelemetryUpdateMs);
    connect(&_updateTimer, &QTimer::timeout, this, &TelemetryBridge::_onTelemetryUpdate);
    _homeAskTimer.setInterval(kHomeAskMs);
    connect(&_homeAskTimer, &QTimer::timeout, this, &TelemetryBridge::_askForHome);
}

// The autopilot's own GPS limits: its parameter when it has one; ArduPilot's
// default until the parameters have loaded; and when they have loaded without
// it, the autopilot has no such check, so neither does the GCS. EKF3's
// accuracy check is built in: only its scale is a parameter.
GpsTrust::Reading TelemetryBridge::gpsLimits() const
{
    GpsTrust::Reading r;
    const bool loaded = parametersReady();
    if (hasParameter(QStringLiteral("AHRS_GPS_MINSATS")))
        r.minSatellites = int(parameterValue(QStringLiteral("AHRS_GPS_MINSATS")));
    else if (loaded)
        r.minSatellites = 0;
    if (hasParameter(QStringLiteral("GPS_HDOP_GOOD")))
        r.maxHdop = parameterValue(QStringLiteral("GPS_HDOP_GOOD")) / 100.0;
    else if (loaded)
        r.maxHdop = std::numeric_limits<double>::infinity();
    if (hasParameter(QStringLiteral("EK3_CHECK_SCALE")))
        r.maxHAccM = GpsTrust::kEkf3GpsHAccM * parameterValue(QStringLiteral("EK3_CHECK_SCALE")) / 100.0;
    return r;
}

void TelemetryBridge::judgeGps(const GpsTrust::Reading &reading)
{
    const qint64 now = MonotonicClock::nowMs();
    const double dtS = _gpsJudgedMs >= 0 ? (now - _gpsJudgedMs) / 1000.0 : 0.0;
    _gpsJudgedMs = now;
    const bool wasPoor = gpsPoor();
    if (!GpsTrust::readingGood(reading))
        _gpsPoorWhy = QString::fromLatin1(GpsTrust::whyNotGood(reading));
    GpsTrust::step(_gpsTrust, reading, dtS);
    if (gpsPoor() == wasPoor)
        return;
    if (gpsPoor())
        qInfo().noquote() << QStringLiteral("TelemetryBridge: GPS unreliable: %1 (fix %2, %3 satellites, HDOP %4, accuracy %5 m)")
                                 .arg(QString::fromLatin1(GpsTrust::whyNotGood(reading)))
                                 .arg(reading.fixType).arg(reading.satellites)
                                 .arg(reading.hdop, 0, 'f', 2).arg(reading.hAccM, 0, 'f', 1);
    else
        qInfo().noquote() << QStringLiteral("TelemetryBridge: GPS trusted again (%1 s of good readings)")
                                 .arg(GpsTrust::kTrustAgainS, 0, 'f', 0);
    emit gpsPoorChanged();
}

// No vehicle, or none of its GPS readings yet: the GPS stream's stamp is
// "never" (reset per vehicle in setVehicle), which is not a stop.
void TelemetryBridge::checkGpsReadings()
{
    if (!GpsTrust::readingsStopped(streamAgeMs(TelemetryStream::GpsRawInt), streamAgeMs(TelemetryStream::Heartbeat)))
        return;
    GpsTrust::Reading reading;
    reading.missing = true;
    judgeGps(reading);
}

void TelemetryBridge::_askForHome()
{
    const bool known = qAbs(_homeLatitude) > 1e-6 && qAbs(_homeLongitude) > 1e-6;
    if (!_vehicle || known) {
        _homeAskTimer.stop();
        return;
    }
    if (!_homeAsked)
        qInfo().noquote() << QStringLiteral("TelemetryBridge: no home position yet: asking the vehicle for it every %1 s")
                                 .arg(kHomeAskMs / 1000);
    _homeAsked = true;
    _vehicle->sendMavCommand(_vehicle->defaultComponentId(), MAV_CMD_REQUEST_MESSAGE, false /* showError */,
                             static_cast<float>(MAVLINK_MSG_ID_HOME_POSITION));
}

void TelemetryBridge::stampStream(TelemetryStream stream) {
    const int i = static_cast<int>(stream);
    if (i >= 0 && i < static_cast<int>(_streamLastMs.size()))
        _streamLastMs[i] = MonotonicClock::nowMs();
}

qint64 TelemetryBridge::streamAgeMs(TelemetryStream stream) const {
    const int i = static_cast<int>(stream);
    if (i < 0 || i >= static_cast<int>(_streamLastMs.size()))
        return MonotonicClock::kNever;
    return MonotonicClock::ageMs(_streamLastMs[i]);
}

bool TelemetryBridge::isAutopilotMessage(int sysId, int compId, int vehicleId, int autopilotCompId) {
    return sysId == vehicleId && compId == autopilotCompId;
}

bool TelemetryBridge::decodeGimbalAttitude(const mavlink_message_t &message, double vehicleYawRad,
                                           double &pitchDeg, double &rollDeg, double &yawDeg)
{
    auto wrap180 = [](double deg) { return std::remainder(deg, 360.0); };
    switch (message.msgid) {
    case MAVLINK_MSG_ID_GIMBAL_DEVICE_ATTITUDE_STATUS: {
        mavlink_gimbal_device_attitude_status_t st;
        mavlink_msg_gimbal_device_attitude_status_decode(&message, &st);
        const double w = st.q[0], x = st.q[1], y = st.q[2], z = st.q[3];
        if (!std::isfinite(w) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return false;
        rollDeg = qRadiansToDegrees(std::atan2(2.0 * (w * x + y * z), 1.0 - 2.0 * (x * x + y * y)));
        pitchDeg = qRadiansToDegrees(std::asin(qBound(-1.0, 2.0 * (w * y - z * x), 1.0)));
        double yaw = qRadiansToDegrees(std::atan2(2.0 * (w * z + x * y), 1.0 - 2.0 * (y * y + z * z)));
        // Earth frame: YAW_IN_EARTH_FRAME, or the older YAW_LOCK without
        // YAW_IN_VEHICLE_FRAME. The tests command yaw relative to the nose.
        const bool earth = (st.flags & GIMBAL_DEVICE_FLAGS_YAW_IN_EARTH_FRAME)
                || ((st.flags & GIMBAL_DEVICE_FLAGS_YAW_LOCK) && !(st.flags & GIMBAL_DEVICE_FLAGS_YAW_IN_VEHICLE_FRAME));
        if (earth)
            yaw -= qRadiansToDegrees(std::isfinite(st.delta_yaw) ? double(st.delta_yaw) : vehicleYawRad);
        yawDeg = wrap180(yaw);
        return true;
    }
    case MAVLINK_MSG_ID_MOUNT_ORIENTATION: {
        mavlink_mount_orientation_t mo;
        mavlink_msg_mount_orientation_decode(&message, &mo);
        pitchDeg = mo.pitch;
        rollDeg = mo.roll;
        yawDeg = wrap180(mo.yaw);
        return true;
    }
    case MAVLINK_MSG_ID_MOUNT_STATUS: {
        mavlink_mount_status_t ms;
        mavlink_msg_mount_status_decode(&message, &ms);
        pitchDeg = ms.pointing_a / 100.0;   // centidegrees
        rollDeg = ms.pointing_b / 100.0;
        yawDeg = wrap180(ms.pointing_c / 100.0);
        return true;
    }
    default:
        return false;
    }
}

void TelemetryBridge::sendMountControl(double pitchDeg, double rollDeg, double yawDeg, int mode)
{
    if (!_vehicle)
        return;
    qCInfo(telemetryBridgeLog) << "Gimbal: DO_MOUNT_CONTROL pitch" << pitchDeg << "roll" << rollDeg
                               << "yaw" << yawDeg << "mode" << mode;
    _vehicle->sendMavCommand(_vehicle->defaultComponentId(), MAV_CMD_DO_MOUNT_CONTROL,
                             false /* showError: the page shows the ack */,
                             static_cast<float>(pitchDeg), static_cast<float>(rollDeg),
                             static_cast<float>(yawDeg), 0.0f, 0.0f, 0.0f,
                             static_cast<float>(mode));
}

int TelemetryBridge::connectionQualityForGap(qint64 gapMs, double dropRatePct) {
    int quality = 100;
    if (gapMs > 1200)
        quality = static_cast<int>(qMax<qint64>(0, 100 - (gapMs - 1000) / 50));
    if (dropRatePct > 0.0)
        quality = qMin(quality, static_cast<int>(100.0 - dropRatePct));
    return qBound(0, quality, 100);
}

void TelemetryBridge::setVehicle(Vehicle* vehicle) {
    if (_vehicle == vehicle) return;

    // Disconnect all signals from the previous vehicle before switching.
    if (_vehicle) {
        disconnect(_vehicle, nullptr, this, nullptr);
    }

    _vehicle = vehicle;

    // Reinstall the arm interceptor for the new vehicle (last-writer-wins).
    // Skipped in unit tests; ArmSendTest installs its own interceptor directly.
    _installArmInterceptor();

    // Home is per vehicle: the previous one's is not this one's. Asked for
    // until it arrives (_askForHome).
    const bool hadHome = qAbs(_homeLatitude) > 1e-6 && qAbs(_homeLongitude) > 1e-6;
    _homeLatitude = _homeLongitude = _homeAltitude = 0.0;
    _homeAsked = false;
    _homeAskSinceMs = MonotonicClock::nowMs();
    if (hadHome)
        emit homePositionChanged();
    // The GPS is judged per vehicle too.
    const bool hadPoorGps = gpsPoor();
    _gpsTrust = GpsTrust::State();
    _gpsPoorWhy.clear();
    _gpsJudgedMs = -1;
    _ekfGpsGlitching = false;
    if (hadPoorGps)
        emit gpsPoorChanged();

    // Battery data is per-vehicle; reset SOC / EMA / freshness when switching.
    _batterySocPct = -1;
    _batteryPercent = -1;
    _batteryEnergyWh = -1;
    _batteryCurrentSmoothAmps = 0.0;
    _batteryDataValid = false;
    _streamLastMs.fill(MonotonicClock::kNever);   // freshness is per vehicle
    emit batterySocPctChanged();
    emit batteryPercentChanged();
    emit batteryCurrentSmoothAmpsChanged();
    emit batteryDataValidChanged();

    if (_vehicle) {
        _connectVehicleSignals();
        _updateTimer.start();
        // First asked soon after connecting (QGroundControl's own request may
        // be lost), then every kHomeAskMs until home arrives.
        _homeAskTimer.start();
        QTimer::singleShot(kHomeFirstAskMs, this, &TelemetryBridge::_askForHome);
        // QGroundControl's Vehicle may already know this vehicle's home.
        const QGeoCoordinate home = _vehicle->homePosition();
        if (home.isValid()) {
            _homeLatitude = home.latitude();
            _homeLongitude = home.longitude();
            _homeAltitude = home.altitude();
            emit homePositionChanged();
        }
        emit isConnectedChanged();
    } else {
        // No vehicle: stop polling and reset connection quality to zero.
        _updateTimer.stop();
        _homeAskTimer.stop();
        _connectionQuality = 0;
        emit connectionQualityChanged();
        emit isConnectedChanged();
    }
}

bool TelemetryBridge::isConnected() const { return _vehicle != nullptr; }

bool TelemetryBridge::armed() const { return _vehicle ? _vehicle->armed() : false; }

QString TelemetryBridge::flightMode() const { return _vehicle ? _vehicle->flightMode() : QString(); }

/// Wires up all Vehicle Fact signals, FactGroup subscriptions, mission manager,
/// battery model, and raw MAVLink message routing. Called once per setVehicle().
void TelemetryBridge::_connectVehicleSignals() {
    if (!_vehicle) return;

    // Forward arming and flight mode state changes directly.
    connect(_vehicle, &Vehicle::armedChanged, this, &TelemetryBridge::armedChanged);
    connect(_vehicle, &Vehicle::flightModeChanged, this, &TelemetryBridge::flightModeChanged);

    // GPS position: only emit when values change by more than ~1cm to avoid signal storms.
    connect(_vehicle, &Vehicle::coordinateChanged, this, [this](QGeoCoordinate coord) {
        bool changed = false;
        if (qAbs(coord.latitude() - _gpsLatitude) > 1e-7) {
            _gpsLatitude = coord.latitude();
            changed = true;
        }
        if (qAbs(coord.longitude() - _gpsLongitude) > 1e-7) {
            _gpsLongitude = coord.longitude();
            changed = true;
        }
        if (changed) emit gpsPositionChanged();
    });

    // The vehicle facts are read in their raw units (metres, m/s, degrees C,
    // volts), which the estimates and checks expect. Their shown value
    // (valueChanged) is in the units picked in the app's settings instead:
    // feet and mph on a computer set to US units.

    // Altitude relative to home (from Vehicle Fact).
    Fact* altFact = _vehicle->altitudeRelative();
    if (altFact) {
        connect(altFact, &Fact::rawValueChanged, this, [this](QVariant val) {
            _altitudeRelative = val.toDouble();
            emit altitudeChanged();
        });
        _altitudeRelative = altFact->rawValue().toDouble();
    }

    // Heading in degrees.
    Fact* headingFact = _vehicle->heading();
    if (headingFact) {
        connect(headingFact, &Fact::rawValueChanged, this, [this](QVariant val) {
            _heading = val.toDouble();
            emit headingChanged();
        });
        _heading = headingFact->rawValue().toDouble();
    }

    // Ground speed in m/s.
    Fact* gsFact = _vehicle->groundSpeed();
    if (gsFact) {
        connect(gsFact, &Fact::rawValueChanged, this, [this](QVariant val) {
            _groundSpeed = val.toDouble();
            emit groundSpeedChanged();
        });
        _groundSpeed = gsFact->rawValue().toDouble();
    }

    // Indicated airspeed in m/s.
    Fact* asFact = _vehicle->airSpeed();
    if (asFact) {
        connect(asFact, &Fact::rawValueChanged, this, [this](QVariant val) {
            _airspeed = val.toDouble();
            emit airspeedChanged();
        });
        _airspeed = asFact->rawValue().toDouble();
    }

    // Mark heartbeat as received on first connect.
    _heartbeatReceived = true;
    emit heartbeatReceivedChanged();

    // Load parameters immediately if already available, otherwise wait for ready signal.
    if (_vehicle->parameterManager()->parametersReady()) {
        _loadParameters();
    }
    connect(_vehicle->parameterManager(), &ParameterManager::parametersReadyChanged, this,
            &TelemetryBridge::_onParameterReadyChanged);

    // RC Channels via mavlinkMessageReceived

    // Vibration FactGroup: connect each axis + clipping count.
    auto* vibGroup = static_cast<VehicleVibrationFactGroup*>(_vehicle->vibrationFactGroup());
    if (vibGroup) {
        connect(vibGroup->xAxis(), &Fact::rawValueChanged, this, [this](QVariant val) {
            _vibrationX = val.toDouble();
            emit vibrationChanged();
        });
        connect(vibGroup->yAxis(), &Fact::rawValueChanged, this, [this](QVariant val) {
            _vibrationY = val.toDouble();
            emit vibrationChanged();
        });
        connect(vibGroup->zAxis(), &Fact::rawValueChanged, this, [this](QVariant val) {
            _vibrationZ = val.toDouble();
            emit vibrationChanged();
        });
        connect(vibGroup->clipCount1(), &Fact::rawValueChanged, this, [this](QVariant val) {
            _vibrationClipping = val.toUInt();
            emit vibrationChanged();
        });
    }

    // Estimator Status FactGroup: connect velocity, horizontal, vertical, and mag ratios.
    auto* estGroup = static_cast<VehicleEstimatorStatusFactGroup*>(_vehicle->estimatorStatusFactGroup());
    if (estGroup) {
        connect(estGroup->velRatio(), &Fact::rawValueChanged, this, [this](QVariant val) {
            _estimatorVelRatio = val.toDouble();
            emit estimatorStatusChanged();
        });
        connect(estGroup->horizPosRatio(), &Fact::rawValueChanged, this, [this](QVariant val) {
            _estimatorPosHorizRatio = val.toDouble();
            emit estimatorStatusChanged();
        });
        connect(estGroup->vertPosRatio(), &Fact::rawValueChanged, this, [this](QVariant val) {
            _estimatorPosVertRatio = val.toDouble();
            emit estimatorStatusChanged();
        });
        connect(estGroup->magRatio(), &Fact::rawValueChanged, this, [this](QVariant val) {
            _estimatorMagRatio = val.toDouble();
            emit estimatorStatusChanged();
        });
    }

    // Wind FactGroup: speed and direction.
    auto* windGroup = static_cast<VehicleWindFactGroup*>(_vehicle->windFactGroup());
    if (windGroup) {
        connect(windGroup->speed(), &Fact::rawValueChanged, this, [this](QVariant val) {
            _windSpeed = val.toDouble();
            emit windChanged();
        });
        connect(windGroup->direction(), &Fact::rawValueChanged, this, [this](QVariant val) {
            _windDirection = val.toDouble();
            emit windChanged();
        });
    }

    // Home position: only update when values change significantly to avoid redundant signals.
    connect(_vehicle, &Vehicle::homePositionChanged, this, [this](QGeoCoordinate home) {
        double lat = home.latitude();
        double lon = home.longitude();
        double alt = home.altitude();
        bool changed = false;
        if (qAbs(lat - _homeLatitude) > 1e-7) {
            _homeLatitude = lat;
            changed = true;
        }
        if (qAbs(lon - _homeLongitude) > 1e-7) {
            _homeLongitude = lon;
            changed = true;
        }
        if (qAbs(alt - _homeAltitude) > 0.1) {
            _homeAltitude = alt;
            changed = true;
        }
        if (changed) {
            if (_homeAsked && _homeAskTimer.isActive())
                qInfo().noquote() << QStringLiteral("TelemetryBridge: home position received %1 s after connecting")
                                         .arg((MonotonicClock::nowMs() - _homeAskSinceMs) / 1000.0, 0, 'f', 1);
            if (qAbs(_homeLatitude) > 1e-6 && qAbs(_homeLongitude) > 1e-6)
                _homeAskTimer.stop();
            _updateMissionInfo();
            emit homePositionChanged();
        }
    });

    // Primary battery from VehicleBatteryFactGroup (id=0). Also subscribes to the
    // battery list model for dynamically-added batteries (e.g. secondary battery).
    {
        QmlObjectListModel* battModel = _vehicle->batteries();
        _connectBatteryFacts(battModel);
        connect(battModel, &QmlObjectListModel::rowsInserted, this,
                [this]() { _connectBatteryFacts(_vehicle->batteries()); });
    }

    // Subscribe to raw MAVLink messages for servo outputs, ESC telemetry, GPS2, etc.
    connect(_vehicle, &Vehicle::mavlinkMessageReceived, this, &TelemetryBridge::_handleMavlinkMessage);

    // The motor-table flight-time estimate reads each motor's output signal:
    // ask a copter for them at a steady rate. A message-rate request changes no
    // parameter and is gone after a reboot.
    if (_vehicle->multiRotor())
        _vehicle->sendMavCommand(_vehicle->defaultComponentId(), MAV_CMD_SET_MESSAGE_INTERVAL, false,
                                 static_cast<float>(MAVLINK_MSG_ID_SERVO_OUTPUT_RAW), MotorTable::kMotorOutputIntervalUs,
                                 0, 0, 0, 0, 0);

    // Gimbal command acks for the gimbal page.
    connect(_vehicle, &Vehicle::mavCommandResult, this,
            [this](int, int, int command, int ackResult, int) {
        if (command == MAV_CMD_DO_MOUNT_CONTROL || command == MAV_CMD_DO_GIMBAL_MANAGER_PITCHYAW)
            emit gimbalCommandResult(command, ackResult);
    });

    // Mission Manager: update mission distances when items or current index change.
    if (auto* missionMgr = _vehicle->missionManager()) {
        connect(missionMgr, &MissionManager::newMissionItemsAvailable, this, [this](bool) { _updateMissionInfo(); });
        connect(missionMgr, &MissionManager::currentIndexChanged, this, [this](int) { _updateMissionInfo(); });
    }

    // Initialize connection quality to 100% on fresh connect.
    _connectionQuality = 100;
    emit connectionQualityChanged();
}

/// Iterates the battery list model, identifies primary (id=0) and secondary (id=1)
/// batteries, and connects their Fact signals to the bridge's cached member variables.
static QString parseBatteryChargeState(uint8_t state) {
    switch (state) {
        case MAV_BATTERY_CHARGE_STATE_LOW:
            return QStringLiteral("low");
        case MAV_BATTERY_CHARGE_STATE_CRITICAL:
            return QStringLiteral("critical");
        case MAV_BATTERY_CHARGE_STATE_UNHEALTHY:
            // The autopilot's battery MONITOR has a sensor/config fault; it says
            // nothing about the charge. Kept distinct from "critical" so the
            // operator is not told a healthy pack is nearly empty.
            return QStringLiteral("unhealthy");
        case MAV_BATTERY_CHARGE_STATE_EMERGENCY:
        case MAV_BATTERY_CHARGE_STATE_FAILED:
            return QStringLiteral("emergency");
        case MAV_BATTERY_CHARGE_STATE_OK:
        case MAV_BATTERY_CHARGE_STATE_UNDEFINED:
        case MAV_BATTERY_CHARGE_STATE_CHARGING:
        default:
            return QStringLiteral("OK");
    }
}

void TelemetryBridge::_connectBatteryFacts(QObject* batteryModel) {
    auto* model = qobject_cast<QmlObjectListModel*>(batteryModel);
    if (!model) return;

    for (int i = 0; i < model->count(); ++i) {
        auto* batt = qobject_cast<VehicleBatteryFactGroup*>(model->get(i));
        if (!batt) continue;
        uint8_t id = static_cast<uint8_t>(batt->id()->rawValue().toUInt());

        if (id == 0 || id == 1) {
            // Voltage: route to primary (id=0) or secondary (id=1) cache.
            connect(batt->voltage(), &Fact::rawValueChanged, this, [this, id](QVariant val) {
                double v = val.toDouble();
                if (id == 0 || id == 1) {
                    if (id == 0) {
                        _batteryVoltage = v;
                        emit batteryVoltageChanged();
                    } else {
                        _battery2Voltage = v;
                        if (!_battery2Present) {
                            _battery2Present = true;
                            emit battery2PresentChanged();
                        }
                        emit battery2VoltageChanged();
                    }
                }
            });
            // Current draw (amps).
            connect(batt->current(), &Fact::rawValueChanged, this, [this, id](QVariant val) {
                double c = val.toDouble();
                if (id == 0) {
                    _batteryCurrent = c;
                    _batteryCurrentAmps = c;
                    emit batteryCurrentChanged();
                    emit batteryCurrentAmpsChanged();
                } else {
                    _battery2Current = c;
                    emit battery2CurrentChanged();
                }
            });
            // Remaining percentage (0-100). The stock QGC fact maps "battery not
            // configured" (battery_remaining 255) inconsistently, so re-normalize
            // here to the same -1 = unknown convention used by _batterySocPct.
            connect(batt->percentRemaining(), &Fact::rawValueChanged, this, [this, id](QVariant val) {
                int pct = normalizeBatterySoc(val.toInt());
                if (id == 0) {
                    _batteryPercent = pct;
                    emit batteryPercentChanged();
                } else {
                    _battery2Percent = pct;
                    emit battery2PercentChanged();
                }
            });
            // Temperature (primary battery only).
            connect(batt->temperature(), &Fact::rawValueChanged, this, [this, id](QVariant val) {
                if (id == 0) {
                    _batteryTemperature = val.toDouble();
                    emit batteryTemperatureChanged();
                }
            });
            // Charge state (primary battery only).
            connect(batt->chargeState(), &Fact::rawValueChanged, this, [this, id](QVariant val) {
                if (id == 0) {
                    QString st = parseBatteryChargeState(static_cast<uint8_t>(val.toUInt()));
                    if (_batteryChargeState != st) {
                        _batteryChargeState = st;
                        emit batteryChargeStateChanged();
                    }
                }
            });
            // Time remaining (primary battery only).
            connect(batt->timeRemaining(), &Fact::rawValueChanged, this, [this, id](QVariant val) {
                if (id == 0) {
                    double sec = val.toDouble();
                    if (changedBy(sec, _batteryTimeRemainingSeconds, 1.0)) {
                        _batteryTimeRemainingSeconds = sec;
                        emit batteryTimeRemainingSecondsChanged();
                    }
                }
            });

            // Seed initial values from the current Fact raw values.
            if (id == 0) {
                _batteryVoltage = batt->voltage()->rawValue().toDouble();
                _batteryCurrent = batt->current()->rawValue().toDouble();
                _batteryCurrentAmps = _batteryCurrent;
                _batteryPercent = normalizeBatterySoc(batt->percentRemaining()->rawValue().toInt());
                _batteryTemperature = batt->temperature()->rawValue().toDouble();
                _batteryChargeState =
                    parseBatteryChargeState(static_cast<uint8_t>(batt->chargeState()->rawValue().toUInt()));
                _batteryTimeRemainingSeconds = batt->timeRemaining()->rawValue().toDouble();
            } else {
                _battery2Voltage = batt->voltage()->rawValue().toDouble();
                _battery2Current = batt->current()->rawValue().toDouble();
                _battery2Percent = normalizeBatterySoc(batt->percentRemaining()->rawValue().toInt());
                _battery2Present = true;
            }
        }
    }
}

void TelemetryBridge::_onParameterReadyChanged(bool ready) {
    if (ready && _vehicle) {
        _fwMotorChannel = -1;  // re-detect the fixed-wing motor channel with fresh parameters
        _loadParameters();
    }
}

/// Auto-detects the servo output channel that drives the fixed-wing motor.
///
/// Mirrors HardwareTestController: SERVOn_FUNCTION 70 (Throttle) or 73 (Motor)
/// identifies the throttle output on ArduPilot; fall back to the RC throttle
/// channel (RCMAP_THROTTLE / RC_MAP_THROTTLE, default 3) when params are
/// unavailable. The result is cached until parameters reload.
int TelemetryBridge::_fwMotorOutputChannel() {
    if (_fwMotorChannel > 0) return _fwMotorChannel;

    int detected = 3;
    if (_vehicle && _vehicle->parameterManager() && _vehicle->parameterManager()->parametersReady()) {
        ParameterManager* paramMgr = _vehicle->parameterManager();
        const int compId = _vehicle->defaultComponentId();

        const int functions[] = {70, 73};
        for (int fn : functions) {
            for (int ch = 1; ch <= 16; ++ch) {
                Fact* fact = paramMgr->getParameter(compId, QStringLiteral("SERVO%1_FUNCTION").arg(ch));
                if (fact && qRound(fact->rawValue().toFloat()) == fn) {
                    detected = ch;
                    ch = 16;
                    break;
                }
            }
            if (detected != 3) break;
        }

        if (detected == 3) {
            const QStringList names = {QStringLiteral("RCMAP_THROTTLE"), QStringLiteral("RC_MAP_THROTTLE")};
            for (const QString& name : names) {
                Fact* fact = paramMgr->getParameter(compId, name);
                if (fact) {
                    int ch = fact->rawValue().toInt();
                    if (ch >= 1 && ch <= 16) {
                        detected = ch;
                        break;
                    }
                }
            }
        }
    }

    _fwMotorChannel = qBound(1, detected, 16);
    return _fwMotorChannel;
}

/// Loads watchlist parameters from the ParameterManager into the local cache
/// and connects Fact::valueChanged signals so subsequent changes are tracked.
/// Also exposes each parameter as a dynamic Qt property for QML binding.
void TelemetryBridge::_loadParameters() {
    if (!_vehicle) return;

    ParameterManager* paramMgr = _vehicle->parameterManager();
    int compId = _vehicle->defaultComponentId();

    _parameterCache.clear();

    // Disconnect any previously established per-parameter Fact connections.
    if (!_paramConnections.isEmpty()) {
        for (auto& c : _paramConnections) disconnect(c);
        _paramConnections.clear();
    }
    int loadedCount = 0;

    // Iterate the global watchlist and load matching parameters from the vehicle.
    QStringList availableParams = paramMgr->parameterNames(compId);
    const QSet<QString> watchlistNames = ParameterWatchlist::names();

    for (const QString& name : watchlistNames) {
        if (!availableParams.contains(name)) continue;
        Fact* fact = paramMgr->getParameter(compId, name);
        if (!fact) continue;
        double val = fact->rawValue().toDouble();
        _parameterCache[name] = static_cast<float>(val);

        // Expose the parameter as a dynamic Q_PROPERTY so QML can bind to it by name.
        setProperty(name.toLatin1().constData(), val);

        // Subscribe to future changes on this parameter.
        QString paramName = name;
        _paramConnections.append(connect(fact, &Fact::valueChanged, this, [this, paramName]() {
            Vehicle* v = _vehicle;
            if (!v) return;
            auto* pm = v->parameterManager();
            if (!pm) return;
            int cid = v->defaultComponentId();
            Fact* f = pm->getParameter(cid, paramName);
            if (!f) return;
            float val = f->rawValue().toFloat();
            _parameterCache[paramName] = val;
            setProperty(paramName.toLatin1().constData(), static_cast<double>(val));
            emit parameterUpdated(paramName, val);
        }));
        ++loadedCount;
    }

    _parametersReady = true;
    emit parametersReadyChanged(true);
    qCDebug(telemetryBridgeLog) << "Parameters loaded:" << loadedCount << "/" << watchlistNames.size();
}

void TelemetryBridge::_onTelemetryUpdate() { _updateFromVehicle(); }

/// Periodic poll callback. Currently only ensures parameters are loaded once
/// the ParameterManager becomes ready (covers the case where parameters weren't
/// available at connect time) and flips battery data stale after 5 s of silence.
void TelemetryBridge::_updateFromVehicle() {
    if (!_vehicle) return;

    if (_vehicle->parameterManager()->parametersReady() && !_parametersReady) {
        _loadParameters();
    }

    // Stale battery data: no BATTERY_STATUS for > 5 s → invalid. Emit only on
    // the valid→invalid transition; the next BATTERY_STATUS re-arms validity.
    if (_batteryDataValid && streamAgeMs(TelemetryStream::BatteryStatus) > kBatteryStaleMs) {
        _batteryDataValid = false;
        emit batteryDataValidChanged();
    }

    checkGpsReadings();

    // Connection quality decays while autopilot heartbeats are missing,
    // instead of freezing at the value of the last heartbeat that arrived.
    const qint64 hbAge = streamAgeMs(TelemetryStream::Heartbeat);
    if (hbAge >= 0) {
        const int decayed = connectionQualityForGap(hbAge, _commDropRate);
        if (decayed < _connectionQuality) {
            _connectionQuality = decayed;
            emit connectionQualityChanged();
        }
    }
}

/// Central MAVLink message dispatcher. Decodes each supported message type and
/// updates the corresponding cached member variable + emits the change signal.
/// Only fires an emit when the value actually changes (with a small deadband)
/// to avoid unnecessary QML re-evaluation.
void TelemetryBridge::_handleMavlinkMessage(const mavlink_message_t& message) {
    // Per-stream arrival stamps. HEARTBEAT is stamped in its case below,
    // and only for the autopilot component.
    switch (message.msgid) {
    case MAVLINK_MSG_ID_SYS_STATUS:          stampStream(TelemetryStream::SysStatus); break;
    case MAVLINK_MSG_ID_BATTERY_STATUS:      stampStream(TelemetryStream::BatteryStatus); break;
    case MAVLINK_MSG_ID_GPS_RAW_INT:         stampStream(TelemetryStream::GpsRawInt); break;
    case MAVLINK_MSG_ID_ATTITUDE:            stampStream(TelemetryStream::Attitude); break;
    case MAVLINK_MSG_ID_RC_CHANNELS:         stampStream(TelemetryStream::RcChannels); break;
    case MAVLINK_MSG_ID_EKF_STATUS_REPORT:   stampStream(TelemetryStream::EkfStatus); break;
    case MAVLINK_MSG_ID_GLOBAL_POSITION_INT: stampStream(TelemetryStream::GlobalPosition); break;
    case MAVLINK_MSG_ID_SERVO_OUTPUT_RAW:
        if (mavlink_msg_servo_output_raw_get_port(&message) == 0)
            stampStream(TelemetryStream::ServoOutputRaw);
        break;
    default: break;
    }
    switch (message.msgid) {
        case MAVLINK_MSG_ID_GPS_RAW_INT: {
            mavlink_gps_raw_int_t gps;
            mavlink_msg_gps_raw_int_decode(&message, &gps);

            // Speed accuracy: centimeters → meters. UINT16_MAX = invalid/unknown.
            double acc = static_cast<double>(gps.vel_acc) / 100.0;
            if (gps.vel_acc != UINT16_MAX && qAbs(acc - _gpsSpeedAccuracy) > 0.01) {
                _gpsSpeedAccuracy = acc;
                emit gpsSpeedAccuracyChanged();
            }

            // Altitude MSL: millimeters → meters. INT32_MAX = invalid.
            double alt = gps.alt / 1000.0;
            if (gps.alt != INT32_MAX && changedBy(alt, _gpsAltitude, 0.1)) {
                _gpsAltitude = alt;
                emit gpsAltitudeChanged();
            }

            _gpsFixType = gps.fix_type;
            _gpsSatellites = gps.satellites_visible;

            // HDOP: centi-units → dimensionless. UINT16_MAX = invalid.
            double hdop = gps.eph / 100.0;
            if (gps.eph != UINT16_MAX && qAbs(hdop - _gpsHdop) > 0.01) {
                _gpsHdop = hdop;
                emit gpsHdopChanged();
            }
            emit gpsFixTypeChanged();
            emit gpsSatellitesChanged();

            GpsTrust::Reading reading;
            reading.fixType = gps.fix_type;
            reading.satellites = gps.satellites_visible == UINT8_MAX ? 0 : gps.satellites_visible;
            reading.hdop = gps.eph == UINT16_MAX ? std::nan("") : gps.eph / 100.0;
            reading.hAccM = gps.h_acc > 0 ? gps.h_acc / 1000.0 : std::nan("");   // mm; 0 = not reported
            reading.ekfGlitching = _ekfGpsGlitching;
            const GpsTrust::Reading limits = gpsLimits();
            reading.minSatellites = limits.minSatellites;
            reading.maxHdop = limits.maxHdop;
            reading.maxHAccM = limits.maxHAccM;
            judgeGps(reading);
            break;
        }
        case MAVLINK_MSG_ID_GLOBAL_POSITION_INT: {
            mavlink_global_position_int_t gp;
            mavlink_msg_global_position_int_decode(&message, &gp);

            // MSL altitude (mm → m) from EKF-blended solution.
            double altMsl = gp.alt / 1000.0;
            if (gp.alt != INT32_MAX && changedBy(altMsl, _globalAltitude, 0.1)) {
                _globalAltitude = altMsl;
                emit globalAltitudeChanged();
            }

            // Relative altitude (mm → m) from same source, used as fallback
            // when the Vehicle Fact for altitudeRelative is not available.
            double relAlt = gp.relative_alt / 1000.0;
            if (gp.relative_alt != INT32_MAX && qAbs(relAlt - _altitudeRelative) > 0.1) {
                _altitudeRelative = relAlt;
                emit altitudeChanged();
            }

            // Ground velocity north / east (cm/s -> m/s), no signal: read
            // every 2 s by the wind from the lean.
            _velocityN = gp.vx / 100.0;
            _velocityE = gp.vy / 100.0;

            // Vertical speed (cm/s → m/s) from the same EKF solution.
            double vs = gp.vz / 100.0;
            if (gp.vz != INT32_MAX && qAbs(vs - _verticalSpeed) > 0.01) {
                _verticalSpeed = vs;
                emit verticalSpeedChanged();
            }
            break;
        }
        case MAVLINK_MSG_ID_RC_CHANNELS: {
            mavlink_rc_channels_t rc;
            mavlink_msg_rc_channels_decode(&message, &rc);

            // Failsafe detection: no channels, or a MEASURED RSSI of 0, means RC
            // loss. RSSI 255 (UINT8_MAX) is "not reported" in MAVLink — ArduPilot
            // sends it whenever no RSSI source is configured (RSSI_TYPE = 0) — so
            // it must not read as a lost link (it used to fail the RC failsafe
            // and RSSI checks with a working transmitter). Not reported → -1.
            bool wasFailsafe = _rcFailsafe;
            _rcFailsafe = (rc.chancount == 0 || rc.rssi == 0);
            const int rssi = (rc.rssi == UINT8_MAX) ? -1 : static_cast<int>(rc.rssi);
            if (rssi != _rcRssi) {
                _rcRssi = rssi;
                emit rcRssiChanged();
            }
            if (wasFailsafe != _rcFailsafe) {
                emit rcFailsafeChanged();
            }

            // Populate the channel list read by the preflight RC checks
            // (RcCheck, RcTrimCheck, RcModeSwitchCheck, RcCalibrationCheck).
            // This property was previously never assigned, which left every
            // channel-based RC check stuck in Pending forever.
            const uint16_t raw[18] = {
                rc.chan1_raw,  rc.chan2_raw,  rc.chan3_raw,  rc.chan4_raw,
                rc.chan5_raw,  rc.chan6_raw,  rc.chan7_raw,  rc.chan8_raw,
                rc.chan9_raw,  rc.chan10_raw, rc.chan11_raw, rc.chan12_raw,
                rc.chan13_raw, rc.chan14_raw, rc.chan15_raw, rc.chan16_raw,
                rc.chan17_raw, rc.chan18_raw
            };

            // chancount may exceed 18: the message only carries the first 18.
            const int count = qBound(0, static_cast<int>(rc.chancount),
                                     static_cast<int>(sizeof(raw) / sizeof(raw[0])));

            QVariantList channels;
            channels.reserve(count);
            for (int i = 0; i < count; ++i)
                channels.append(raw[i]);

            if (_rcChannelValues != channels) {
                _rcChannelValues = channels;
                emit rcChannelValuesChanged();
            }

            // RC link present == the autopilot reports RC channels in use.
            // RSSI is deliberately not consulted here: 0 / UINT8_MAX mean
            // "unknown" on many autopilots and would mask a live link. Signal
            // quality stays reported separately through _rcFailsafe/_rcRssi.
            const bool connected = count > 0;
            if (_rcConnected != connected) {
                _rcConnected = connected;
                emit rcConnectedChanged();
            }

            // Record the timestamp of this RC update (local clock, microseconds).
            qint64 nowUsec = QDateTime::currentMSecsSinceEpoch() * 1000;
            if (nowUsec != _rcLastUpdateUsec) {
                _rcLastUpdateUsec = nowUsec;
                emit rcLastUpdateChanged();
            }
            break;
        }
        case MAVLINK_MSG_ID_SYS_STATUS: {
            mavlink_sys_status_t sys;
            mavlink_msg_sys_status_decode(&message, &sys);

            // Sensor health bitmask from the autopilot.
            uint32_t health = sys.onboard_control_sensors_health;
            if (health != _sensorHealth) {
                _sensorHealth = health;
                emit sensorHealthChanged();
            }

            // AHRS health: bit 11 (MAV_SYS_STATUS_AHRS) of the health bitmask.
            bool ahrsOk = (health & MAV_SYS_STATUS_AHRS) != 0;
            if (ahrsOk != _ahrsHealth) {
                _ahrsHealth = ahrsOk;
                emit ahrsHealthChanged();
            }

            // Pre-arm check result: bit 14 (MAV_SYS_STATUS_PREARM_CHECK).
            bool preArmOk = (health & MAV_SYS_STATUS_PREARM_CHECK) != 0;
            if (preArmOk != _preArmOk) {
                _preArmOk = preArmOk;
                emit preArmOkChanged();
            }

            // Communication drop rate: hundredths of a percent → percentage.
            double drop = static_cast<double>(sys.drop_rate_comm) / 100.0;
            if (qAbs(drop - _commDropRate) > 0.01) {
                _commDropRate = drop;
                emit commDropRateChanged();
            }

            // System voltage from the power module (mV → V).
            if (sys.voltage_battery != UINT16_MAX) {
                double vb = sys.voltage_battery / 1000.0;
                if (qAbs(vb - _sysVoltageBattery) > 0.01) {
                    _sysVoltageBattery = vb;
                    emit sysVoltageBatteryChanged();
                }
            }
            break;
        }
        case MAVLINK_MSG_ID_ATTITUDE: {
            mavlink_attitude_t att;
            mavlink_msg_attitude_decode(&message, &att);
            _roll = att.roll;
            _pitch = att.pitch;
            _yaw = att.yaw;
            emit attitudeChanged();
            break;
        }
        case MAVLINK_MSG_ID_SERVO_OUTPUT_RAW: {
            mavlink_servo_output_raw_t servo;
            mavlink_msg_servo_output_raw_decode(&message, &servo);

            // Only process port 0 (channels 1-16). Port 1 would be channels 17-32.
            if (servo.port == 0) {
                uint16_t vals[16] = {servo.servo1_raw,  servo.servo2_raw,  servo.servo3_raw,  servo.servo4_raw,
                                     servo.servo5_raw,  servo.servo6_raw,  servo.servo7_raw,  servo.servo8_raw,
                                     servo.servo9_raw,  servo.servo10_raw, servo.servo11_raw, servo.servo12_raw,
                                     servo.servo13_raw, servo.servo14_raw, servo.servo15_raw, servo.servo16_raw};
                QVariantList outputs;
                outputs.reserve(16);

                // A fixed-wing airframe has a single motor regardless of which
                // servo output drives it (e.g. CH3). Report just that motor.
                if (_vehicle && (_vehicle->fixedWing() || _vehicle->vehicleType() == MAV_TYPE_FIXED_WING)) {
                    const int ch = _fwMotorOutputChannel();
                    int motorCount = 1;
                    if (motorCount != _motorCount) {
                        _motorCount = motorCount;
                        emit motorCountChanged();
                    }
                    outputs.append(ch >= 1 && ch <= 16 ? vals[ch - 1] : 0);
                    if (_motorOutputs != outputs) {
                        _motorOutputs = outputs;
                        emit servoOutputsChanged();
                    }
                    break;
                }

                // Multirotor: motor count = index of the highest non-zero channel + 1.
                int count = 0;
                for (int i = 0; i < 16; ++i) {
                    outputs.append(vals[i]);
                    if (vals[i] > 0) count = i + 1;
                }
                if (count != _motorCount) {
                    _motorCount = count;
                    emit motorCountChanged();
                }
                if (_motorOutputs != outputs) {
                    _motorOutputs = outputs;
                    emit servoOutputsChanged();
                }
                emit motorOutputsReceived();
            }
            break;
        }
        case MAVLINK_MSG_ID_ESTIMATOR_STATUS: {
            mavlink_estimator_status_t est;
            mavlink_msg_estimator_status_decode(&message, &est);
            if (_estimatorFlags != est.flags) {
                _estimatorFlags = est.flags;
                emit estimatorStatusChanged();
            }
            break;
        }
        case MAVLINK_MSG_ID_EKF_STATUS_REPORT: {
            // ArduPilot EKF_STATUS_REPORT provides similar data as ESTIMATOR_STATUS
            // but with different field names. Both populate the same bridge properties.
            mavlink_ekf_status_report_t ekf;
            mavlink_msg_ekf_status_report_decode(&message, &ekf);
            // ArduPilot's own judgement that the GPS is faulty; read with the
            // next GPS reading (judgeGps).
            _ekfGpsGlitching = (ekf.flags & EKF_GPS_GLITCHING) != 0;
            if (ekf.flags != _estimatorFlags) {
                _estimatorFlags = ekf.flags;
                emit estimatorStatusChanged();
            }

            // Each ratio is a consistency check: 0 = perfect, >1 = innovation exceeds threshold.
            double velRatio = ekf.velocity_variance;
            double posHorizRatio = ekf.pos_horiz_variance;
            double posVertRatio = ekf.pos_vert_variance;
            double compassRatio = ekf.compass_variance;
            double terrainRatio = ekf.terrain_alt_variance;

            if (qAbs(velRatio - _estimatorVelRatio) > 0.0001) {
                _estimatorVelRatio = velRatio;
                emit estimatorStatusChanged();
            }
            if (qAbs(posHorizRatio - _estimatorPosHorizRatio) > 0.0001) {
                _estimatorPosHorizRatio = posHorizRatio;
                emit estimatorStatusChanged();
            }
            if (qAbs(posVertRatio - _estimatorPosVertRatio) > 0.0001) {
                _estimatorPosVertRatio = posVertRatio;
                emit estimatorStatusChanged();
            }
            if (qAbs(compassRatio - _estimatorMagRatio) > 0.0001) {
                _estimatorMagRatio = compassRatio;
                emit estimatorStatusChanged();
            }
            if (qAbs(terrainRatio - _ekfTerrainVariance) > 0.0001) {
                _ekfTerrainVariance = terrainRatio;
                emit ekfVarianceChanged();
            }
            break;
        }
        case MAVLINK_MSG_ID_ESC_TELEMETRY_1_TO_4: {
            mavlink_esc_telemetry_1_to_4_t esc;
            mavlink_msg_esc_telemetry_1_to_4_decode(&message, &esc);

            // Decode the first 4 ESCs (indices 0-3). Temperature is in degrees C,
            // voltage in centivolts (÷100), current in centiamps (÷100).
            QVariantList temps, volts, currents, rpms;
            temps.reserve(4);
            volts.reserve(4);
            currents.reserve(4);
            rpms.reserve(4);
            for (int i = 0; i < 4; ++i) {
                temps.append(static_cast<double>(esc.temperature[i]));
                volts.append(esc.voltage[i] / 100.0);
                currents.append(esc.current[i] / 100.0);
                rpms.append(static_cast<double>(esc.rpm[i]));
            }
            _escTemperatures = temps;
            _escVoltages = volts;
            _escCurrents = currents;
            _escRpm = rpms;
            emit escTelemetryChanged();
            break;
        }
        case MAVLINK_MSG_ID_ESC_TELEMETRY_5_TO_8: {
            mavlink_esc_telemetry_5_to_8_t esc;
            mavlink_msg_esc_telemetry_5_to_8_decode(&message, &esc);

            // Append or update ESCs 5-8 (indices 4-7) into the existing lists.
            // Depends on ESC_TELEMETRY_1_TO_4 having already populated indices 0-3.
            if (_escTemperatures.size() >= 4) {
                for (int i = 0; i < 4; ++i) {
                    int idx = i + 4;
                    if (idx < _escTemperatures.size()) {
                        _escTemperatures[idx] = static_cast<double>(esc.temperature[i]);
                        _escVoltages[idx] = esc.voltage[i] / 100.0;
                        _escCurrents[idx] = esc.current[i] / 100.0;
                        _escRpm[idx] = static_cast<double>(esc.rpm[i]);
                    } else {
                        _escTemperatures.append(static_cast<double>(esc.temperature[i]));
                        _escVoltages.append(esc.voltage[i] / 100.0);
                        _escCurrents.append(esc.current[i] / 100.0);
                        _escRpm.append(static_cast<double>(esc.rpm[i]));
                    }
                }
                emit escTelemetryChanged();
            }
            break;
        }
        case MAVLINK_MSG_ID_ESC_TELEMETRY_9_TO_12: {
            mavlink_esc_telemetry_9_to_12_t esc;
            mavlink_msg_esc_telemetry_9_to_12_decode(&message, &esc);

            // Append or update ESCs 9-12 (indices 8-11). Requires 1_TO_4 + 5_TO_8 first.
            if (_escTemperatures.size() >= 8) {
                for (int i = 0; i < 4; ++i) {
                    int idx = i + 8;
                    if (idx < _escTemperatures.size()) {
                        _escTemperatures[idx] = static_cast<double>(esc.temperature[i]);
                        _escVoltages[idx] = esc.voltage[i] / 100.0;
                        _escCurrents[idx] = esc.current[i] / 100.0;
                        _escRpm[idx] = static_cast<double>(esc.rpm[i]);
                    } else {
                        _escTemperatures.append(static_cast<double>(esc.temperature[i]));
                        _escVoltages.append(esc.voltage[i] / 100.0);
                        _escCurrents.append(esc.current[i] / 100.0);
                        _escRpm.append(static_cast<double>(esc.rpm[i]));
                    }
                }
                emit escTelemetryChanged();
            }
            break;
        }
        case MAVLINK_MSG_ID_GPS2_RAW: {
            mavlink_gps2_raw_t g2;
            mavlink_msg_gps2_raw_decode(&message, &g2);

            _gps2FixType = g2.fix_type;
            _gps2Satellites = g2.satellites_visible;
            _gps2Latitude = g2.lat / 1e7;  // degrees * 1e7 → degrees
            _gps2Longitude = g2.lon / 1e7;
            _gps2Eph = g2.eph;  // horizontal position accuracy (cm)
            _gps2Yaw = g2.yaw;  // dual-antenna yaw (centidegrees)
            emit gps2Changed();
            break;
        }
        case MAVLINK_MSG_ID_SCALED_PRESSURE: {
            mavlink_scaled_pressure_t sp;
            mavlink_msg_scaled_pressure_decode(&message, &sp);
            _baroPressure = sp.press_abs;               // absolute pressure in hPa
            _baroTemperature = sp.temperature / 100.0;  // centidegrees → degrees C
            emit baroChanged();
            break;
        }
        case MAVLINK_MSG_ID_OPTICAL_FLOW: {
            mavlink_optical_flow_t of;
            mavlink_msg_optical_flow_decode(&message, &of);
            if (_opticalFlowQuality != static_cast<int>(of.quality)) {
                _opticalFlowQuality = of.quality;
                emit opticalFlowQualityChanged();
            }
            break;
        }
        case MAVLINK_MSG_ID_MOUNT_ORIENTATION:
        case MAVLINK_MSG_ID_MOUNT_STATUS:
        case MAVLINK_MSG_ID_GIMBAL_DEVICE_ATTITUDE_STATUS: {
            // Presence of any of these means a mount/gimbal is configured and
            // publishing on the bus. Detection is latched for the session — the
            // protocol has no "gimbal removed" message. None carries the
            // control mode, so _gimbalMode keeps its MAVLink default.
            if (!_gimbalDetected) {
                _gimbalDetected = true;
                emit gimbalDetectedChanged();
            }
            // The measured attitude the gimbal tests pass or fail on.
            double pitch = 0.0, roll = 0.0, yaw = 0.0;
            if (decodeGimbalAttitude(message, _yaw, pitch, roll, yaw)) {
                _gimbalPitch = pitch;
                _gimbalRoll = roll;
                _gimbalYaw = yaw;
                emit gimbalAttitudeChanged();
            }
            break;
        }
        case MAVLINK_MSG_ID_RADIO_STATUS: {
            mavlink_radio_status_t rs;
            mavlink_msg_radio_status_decode(&message, &rs);

            // UINT8_MAX = invalid RSSI → treat as 0.
            _radioRssi = rs.rssi == UINT8_MAX ? 0 : rs.rssi;
            _radioTxBuf = rs.txbuf;
            _radioRxErrors = rs.rxerrors;
            emit radioStatusChanged();
            break;
        }
        case MAVLINK_MSG_ID_TERRAIN_REPORT: {
            mavlink_terrain_report_t tr;
            mavlink_msg_terrain_report_decode(&message, &tr);
            _terrainHeight = static_cast<double>(tr.current_height);
            emit terrainReportChanged();
            break;
        }
        case MAVLINK_MSG_ID_HEARTBEAT: {
            mavlink_heartbeat_t hb;
            mavlink_msg_heartbeat_decode(&message, &hb);

            // Detect companion computer: any component ID other than 1 (autopilot) or 0.
            bool wasCompanion = _companionDetected;
            if (message.compid != 1 && message.compid != 0) _companionDetected = true;
            if (wasCompanion != _companionDetected) emit companionDetectedChanged();

            // Only the autopilot's own heartbeat counts as link liveness. A
            // companion or gimbal heartbeat must not keep the gate fresh while
            // the autopilot is silent.
            if (!_vehicle || !isAutopilotMessage(message.sysid, message.compid,
                                                 _vehicle->id(), _vehicle->defaultComponentId())) {
                break;
            }
            // Measure the gap before this heartbeat restamps the stream.
            const qint64 hbGapMs = streamAgeMs(TelemetryStream::Heartbeat);
            stampStream(TelemetryStream::Heartbeat);

            // Liveness edge for telemetry-arrival-driven consumers (e.g. the
            // ArmingGate freshness clock). Fires on EVERY autopilot heartbeat,
            // before any change-gated emits below, so a steady link still ticks.
            emit heartbeatTick();

            // Track the MAVLink protocol version.
            uint8_t ver = hb.mavlink_version;
            if (ver != _mavlinkVersion) {
                _mavlinkVersion = ver;
                emit mavlinkVersionChanged();
            }

            // Connection quality algorithm:
            //   1. Start at 100% on each heartbeat.
            //   2. If the heartbeat arrived late (>1200ms vs expected ~1000ms), degrade
            //      proportionally: 1 point lost per 50ms of excess delay.
            //   3. Factor in the comm drop rate as a hard ceiling.
            //   4. Clamp to [0, 100].
            {
                const int newQuality = connectionQualityForGap(hbGapMs < 0 ? 0 : hbGapMs, _commDropRate);
                if (newQuality != _connectionQuality) {
                    _connectionQuality = newQuality;
                    emit connectionQualityChanged();
                }
            }
            break;
        }
        case MAVLINK_MSG_ID_ESC_INFO: {
            mavlink_esc_info_t ei;
            mavlink_msg_esc_info_decode(&message, &ei);

            // Only update when count or connection type changes to avoid redundant signals.
            if (ei.count != _escInfoCount || ei.connection_type != _escInfoConnectionType) {
                _escInfoCount = ei.count;
                _escInfoConnectionType = ei.connection_type;
                QVariantList failures, errors;
                failures.reserve(4);
                errors.reserve(4);
                for (int i = 0; i < 4; ++i) {
                    failures.append(static_cast<uint16_t>(ei.failure_flags[i]));
                    errors.append(static_cast<uint32_t>(ei.error_count[i]));
                }
                _escInfoFailureFlags = failures;
                _escInfoErrorCount = errors;
                emit escInfoChanged();
            }
            break;
        }
        case MAVLINK_MSG_ID_BATTERY_STATUS: {
            mavlink_battery_status_t batt;
            mavlink_msg_battery_status_decode(&message, &batt);

            if (batt.id == 0) {
                // Energy used (hJ; -1 = not provided). 1 Wh = 36 hJ.
                _batteryEnergyWh = batt.energy_consumed >= 0 ? batt.energy_consumed / 36.0 : -1;
                // Temperature (int16_t in centidegrees C, INT16_MAX = invalid)
                if (batt.temperature != INT16_MAX) {
                    double tempC = batt.temperature / 100.0;
                    if (qIsNaN(_batteryTemperature) || qAbs(tempC - _batteryTemperature) > 0.1) {
                        _batteryTemperature = tempC;
                        emit batteryTemperatureChanged();
                    }
                }

                // Current (int16_t in 10mA units / centiamps, -1 = invalid)
                if (batt.current_battery >= 0) {
                    double amps = batt.current_battery / 100.0;
                    if (qAbs(amps - _batteryCurrentAmps) > 0.01) {
                        _batteryCurrentAmps = amps;
                        _batteryCurrent = amps;
                        emit batteryCurrentAmpsChanged();
                        emit batteryCurrentChanged();
                    }

                    // 10-second EMA accumulated over every message (never reset mid-stream).
                    // First valid sample primes the filter so the chip shows a value
                    // almost immediately after connect/arm.
                    if (_batteryCurrentSmoothAmps <= 0.0) {
                        _batteryCurrentSmoothAmps = amps;
                    } else {
                        _batteryCurrentSmoothAmps =
                            kBattCurrentEmaAlpha * amps + (1.0 - kBattCurrentEmaAlpha) * _batteryCurrentSmoothAmps;
                    }
                    emit batteryCurrentSmoothAmpsChanged();
                }

                // SOC: raw battery_remaining 0-100, UINT8_MAX (255) = not configured.
                // Never derived from voltage — the FC value (or absence) is authoritative.
                // This is the single source of truth for the SOC percentage: the SAME
                // value is mirrored into _batteryPercent (below) so every consumer —
                // power model, cycle recording, checks, chip — sees identical numbers.
                {
                    const int socRaw = static_cast<int>(batt.battery_remaining);
                    const int soc = normalizeBatterySoc(socRaw);
                    if (soc != _batterySocPct) {
                        _batterySocPct = soc;
                        emit batterySocPctChanged();
                    }
                    if (soc != _batteryPercent) {
                        _batteryPercent = soc;
                        emit batteryPercentChanged();
                    }
                }

                // Mark battery data fresh when SOC is meaningful; the poll timer
                // drops it to false after 5 s of silence. When the FC does not
                // report SOC (battery not configured) data stays invalid so callers
                // can distinguish "SOC unknown" from "battery telemetry stale".
                if (batt.battery_remaining != UINT8_MAX && !_batteryDataValid) {
                    _batteryDataValid = true;
                    emit batteryDataValidChanged();
                }

                // Time remaining (int32_t seconds, <=0 = invalid)
                if (batt.time_remaining > 0) {
                    double sec = static_cast<double>(batt.time_remaining);
                    if (changedBy(sec, _batteryTimeRemainingSeconds, 1.0)) {
                        _batteryTimeRemainingSeconds = sec;
                        emit batteryTimeRemainingSecondsChanged();
                    }
                }

                // Charge state
                QString st = parseBatteryChargeState(batt.charge_state);
                if (_batteryChargeState != st) {
                    _batteryChargeState = st;
                    emit batteryChargeStateChanged();
                }

                // Cell voltages (voltages: uint16_t[10] in mV, voltages_ext: uint16_t[4] in mV)
                QVariantList cells;
                for (int i = 0; i < 10; ++i) {
                    if (batt.voltages[i] != UINT16_MAX) {
                        cells.append(batt.voltages[i] / 1000.0);
                    }
                }
                for (int i = 0; i < 4; ++i) {
                    if (batt.voltages_ext[i] != 0 && batt.voltages_ext[i] != UINT16_MAX) {
                        cells.append(batt.voltages_ext[i] / 1000.0);
                    }
                }
                if (_batteryCellVoltages != cells) {
                    _batteryCellVoltages = cells;
                    emit batteryCellVoltagesChanged();
                }
            }
            break;
        }
        default:
            break;
    }
}

/// Recalculates mission item count, home-to-first-waypoint distance, and
/// total mission distance (Haversine) across all consecutive waypoints.
/// Called whenever the mission items list or current index changes.
void TelemetryBridge::_updateMissionInfo() {
    if (!_vehicle) return;
    auto* mgr = _vehicle->missionManager();
    if (!mgr) return;
    const auto& items = mgr->missionItems();
    int count = items.size();
    if (count != _missionCount) {
        _missionCount = count;
        emit missionCountChanged();
    }

    // Distance from home position to the first waypoint.
    const QGeoCoordinate home(_homeLatitude, _homeLongitude);
    if (count > 0 && home.isValid() && !qFuzzyIsNull(_homeLatitude) && !qFuzzyIsNull(_homeLongitude)) {
        const MissionItem* first = items.first();
        double dist = home.distanceTo(first->coordinate());
        if (qAbs(dist - _missionFirstWpDistance) > 0.5) {
            _missionFirstWpDistance = dist;
            emit missionFirstWpDistanceChanged();
        }
    }

    // Sum of Haversine distances between consecutive waypoints (ignoring invalid coords).
    double totalDist = 0.0;
    QGeoCoordinate prev;
    bool firstValid = false;
    for (const auto* item : items) {
        QGeoCoordinate coord = item->coordinate();
        if (!coord.isValid()) continue;
        if (firstValid) totalDist += prev.distanceTo(coord);
        prev = coord;
        firstValid = true;
    }
    if (qAbs(totalDist - _missionTotalDistance) > 0.5) {
        _missionTotalDistance = totalDist;
        emit missionTotalDistanceChanged();
    }
}

/// Check whether a named parameter exists in the local watchlist cache.
bool TelemetryBridge::hasParameter(const QString& name) const { return _parameterCache.contains(name); }

/// Read a parameter from the cache, returning defaultValue if the name is not present.
float TelemetryBridge::parameterValue(const QString& name, float defaultValue) const {
    auto it = _parameterCache.find(name);
    if (it != _parameterCache.end()) {
        return it.value();
    }
    return defaultValue;
}

/// Send an arm command to the vehicle via MAV_CMD_COMPONENT_ARM_DISARM.
/// The application-level gate lives on the Vehicle itself: Vehicle::_sendMavCommandWorker
/// consults the arm interceptor installed from this bridge's ArmingGate, so any
/// outbound ARM_DISARM (param1==1) is vetoed locally when the gate is closed.
/// This call is therefore gate-agnostic: gate state is enforced downstream.
void TelemetryBridge::arm()
{
    if (!_vehicle) {
        qCWarning(telemetryBridgeLog) << "arm(): no vehicle connected";
        return;
    }

    // If ArmingGate has a pending ALLOW_WITH_ACK token, attach it so the
    // interceptor can authorize exactly this dialog's arm call.
    bool attachedAckToken = false;
    if (_armingGate) {
        auto *gate = qobject_cast<ArmingGate*>(_armingGate);
        if (gate) {
            const quint32 ackToken = gate->ackTokenForArm();
            if (ackToken != 0) {
                _vehicle->setArmOverrideToken(ackToken);
                attachedAckToken = true;
            }
        } else {
            // dynamic invoke not straightforward; skip if not castable
        }
    }
    if (!attachedAckToken) {
        _vehicle->setArmOverrideToken(0);
    }
    qCWarning(telemetryBridgeLog) << "arm(): sending MAV_CMD_COMPONENT_ARM_DISARM";
    _vehicle->sendMavCommand(_vehicle->defaultComponentId(), MAV_CMD_COMPONENT_ARM_DISARM,
                             true,   // showError
                             1.0f);  // param1 = 1 (arm)
}

/// Store a reference to the ArmingGate so arm vetoes consult the right gate,
/// and reinstall the vehicle's arm interceptor (last-writer-wins). Uses QObject*
/// to avoid circular header dependency; accesses properties dynamically.
void TelemetryBridge::setArmingGate(QObject* gate) {
    _armingGate = gate;
    _installArmInterceptor();
}

/// Test seam — see declaration. Production always installs; only the unit-test
/// harness opts out (its PreflightPlugin instance would otherwise stick a live
/// gate predicate on every mock vehicle and veto the direct arm() calls used by
/// HardwareTestControllerTest / ControlSurfaceTestControllerTest / QmlSmokeTest).
bool TelemetryBridge::_skipArmInterceptorInstall() const
{
    return qgcApp()->runningUnitTests();
}

/// Rebuilds the Vehicle's MAV_CMD_COMPONENT_ARM_DISARM arm interceptor from the
/// current _armingGate. No gate => no interceptor => stock behavior. Under the
/// unit-test harness this is skipped entirely: the PreflightPlugin still runs
/// there and would otherwise stick a gate predicate onto every mock vehicle and
/// veto the direct arm() calls used by HardwareTestControllerTest /
/// ControlSurfaceTestControllerTest / QmlSmokeTest. Those tests therefore see no
/// interceptor unless they install one themselves (as ArmSendTest does).
void TelemetryBridge::_installArmInterceptor() {
    if (!_vehicle) {
        return;
    }
    if (_skipArmInterceptorInstall()) {
        return;
    }
    if (_armingGate) {
        auto* gate = qobject_cast<ArmingGate*>(_armingGate);
        if (gate) {
            _vehicle->setArmCommandInterceptor(gate->makeArmInterceptor());
            return;
        }
    }
    _vehicle->setArmCommandInterceptor({});
}

/// Force-arms the vehicle by opening the ArmingGate override window,
/// then sending MAV_CMD_COMPONENT_ARM_DISARM with param1=1 (arm) and the
/// ArduPilot force-arm magic number (param2) accepted by both ArduPilot and PX4.
/// The override window is bounded (kForceArmOverrideSec) and logged.
QString TelemetryBridge::forceArm(const QString &pilotName, const QString &reason) {
    const QString pilot = pilotName.trimmed();
    const QString why = reason.trimmed();

    // Every attempt — accepted or refused — is recorded with the operator's
    // identity so a bench override can always be traced back to a person.
    auto recordAudit = [this, &pilot, &why](const QString &event, const QString &result) {
        QJsonObject entry;
        entry[QStringLiteral("event")] = event;
        entry[QStringLiteral("pilot")] = pilot;
        entry[QStringLiteral("reason")] = why;
        entry[QStringLiteral("result")] = result;
        entry[QStringLiteral("timestamp")] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        DatabaseManager::instance().saveComplianceLog(
            QStringLiteral("force-arm-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)),
            // compliance_logs.vehicle_id is NOT NULL: a refusal with no
            // vehicle connected is still kept, under "unknown".
            _vehicle ? QString::number(_vehicle->id()) : QStringLiteral("unknown"),
            _vehicle ? _vehicle->vehicleTypeString() : QStringLiteral("unknown"), pilot,
            QString::fromUtf8(QJsonDocument(entry).toJson(QJsonDocument::Compact)), QString());
    };
    auto refuse = [this, &recordAudit](const QString &msg) {
        qCWarning(telemetryBridgeLog).noquote() << msg;
        recordAudit(QStringLiteral("force_arm_refused"), msg);
        return msg;
    };

    if (!_vehicle) {
        return refuse(tr("No vehicle connected"));
    }
    if (pilot.isEmpty() || why.isEmpty()) {
        return refuse(tr("Force-arm refused: pilot name and reason are required"));
    }
    FlightSession *session = FlightSession::instance();
    if (!session || !session->isTesting()) {
        return refuse(tr("Force-arm refused: only available in a Testing session"));
    }

    const double gs = groundSpeed();
    if (gs > static_cast<double>(kForceArmMaxGroundSpeedMs)) {
        // QString::arg placeholders are %1/%2 — NOT printf %.1f, which would leave
        // the literal "%.1f" in the operator-facing text.
        const QString msg = tr("Force-arm refused: vehicle is airborne (ground speed %1 m/s > %2 m/s)",
                               "Force-arm refusal — airborne/groundspeed")
                                .arg(gs, 0, 'f', 1)
                                .arg(static_cast<double>(kForceArmMaxGroundSpeedMs), 0, 'f', 1);
        return refuse(msg);
    }
    if (_vehicle->flying()) {
        return refuse(tr("Force-arm refused: vehicle reports flying"));
    }
    if (_vehicle->property("takeoffInProgress").toBool() ||
        _vehicle->property("landingInProgress").toBool()) {
        return refuse(tr("Force-arm refused: vehicle in takeoff/landing"));
    }

    // Open the ArmingGate override window (bounded, logged) and mint the one-shot
    // caller-scoped token for THIS specific pending command. The token is attached
    // to the vehicle so the arm interceptor authorizes exactly this command and
    // consumes it — any other arm inside the window (the stock force-arm chain
    // included) is denied. This is the only gate relevant to the outbound
    // force-arm path. PreflightPlugin's mavlinkMessage() intercepts only INBOUND
    // commands from link peers and does not see this locally-sent command.
    // A token left over from an earlier attempt must never authorize this one.
    _vehicle->setArmOverrideToken(0);

    // No gate means nothing bounds or records the override: refuse rather
    // than send an unbounded force-arm.
    auto *gate = qobject_cast<ArmingGate*>(_armingGate);
    if (!gate) {
        return refuse(tr("Force-arm refused: no arming gate"));
    }
    _vehicle->setArmOverrideToken(gate->forceArm());

    qCWarning(telemetryBridgeLog).noquote()
        << QStringLiteral("forceArm(): sending MAV_CMD_COMPONENT_ARM_DISARM with force flag (pilot %1)")
               .arg(pilot);
    _vehicle->sendMavCommand(_vehicle->defaultComponentId(), MAV_CMD_COMPONENT_ARM_DISARM,
                              true,  // showError
                              1.0f,  // param1 = 1 (arm)
                              kForceArmParam2);

    // The command has been handed to the link; the token is single-use, so do
    // not leave it attached to the vehicle.
    _vehicle->setArmOverrideToken(0);

    recordAudit(QStringLiteral("force_arm"), QStringLiteral("sent"));
    return QString();
}

/// Command the vehicle to Return To Launch. THE single RTL code path for the
/// custom layer (RC-primary quad/FW spec): monitoring/backstop authority, never
/// a duplicate of RC RTL. Mirrors stock QGC's own Return button contract
/// Fork-native ArduPilot RTL.
///
/// THIS IS THE REGRESSION: in the fork the stock firmware plugins were disabled,
/// so the generic FirmwarePlugin knew no ArduPilot modes and the old path
/// (`Vehicle::guidedModeRTL(false)` -> `Vehicle::setFlightMode("RTL")`) ended at
/// "flight mode change not supported / not sent" — the live repro showed ZERO
/// MAV_CMD_DO_SET_MODE on the wire and the vehicle never left its mode. The
/// APM plugin has since been re-enabled (docs/test-flakiness.md), so the stock
/// path would now work; this raw path is kept deliberately until RTL has been
/// re-validated on hardware. The driver-supported ArduPilot way to switch modes
/// is the raw
/// MAV_CMD_DO_SET_MODE command-long in the custom-mode form (param1 =
/// MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, param2 = the RTL custom-mode number);
/// real ArduPilot confirms by reporting the new mode in its heartbeat, which we
/// wait for (bounded) before claiming success. DO_SET_MODE never touches the
/// armed state, so the result additionally verifies armed-bit preservation.
///
/// Availability: connection state alone — no arming/preflight gating by design.
bool TelemetryBridge::returnToLaunch()
{
    if (!_vehicle) {
        qCWarning(telemetryBridgeLog) << "returnToLaunch(): no vehicle connected — RTL refused";
        return false;
    }

    // A second press while a confirmation is pending does not start another
    // command or wait; the pending one reports through rtlCommandCompleted.
    if (findChild<QObject *>(QString::fromLatin1(kRtlConfirmWaitName), Qt::FindDirectChildrenOnly)) {
        qCWarning(telemetryBridgeLog) << "returnToLaunch(): RTL already pending confirmation — not resent";
        return true;
    }

    const double altM = altitudeRelative();
    const double gsMs = groundSpeed();
    const double distM = distanceToHome();
    const QString mode = flightMode();

    qCWarning(telemetryBridgeLog)
        << "RTL_TRIGGERED ts=" << QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)
        << "mode=" << mode
        << "altitudeM=" << altM
        << "groundSpeedMs=" << gsMs
        << "distanceHomeM=" << distM;

    // Compliance event (TelemetryEventLogger writes the DB row).
    emit rtlTriggered(altM, gsMs, distM);

    const int rtlModeId = rtlModeNumberFor(_vehicle->vehicleType());
    const bool armedBefore = _vehicle->armed();

    qCWarning(telemetryBridgeLog)
        << "returnToLaunch(): sending MAV_CMD_DO_SET_MODE"
        << "param1=MAV_MODE_FLAG_CUSTOM_MODE_ENABLED"
        << "param2=" << rtlModeId
        << "(RTL custom-mode number, fork-native path)";
    _vehicle->sendMavCommand(_vehicle->defaultComponentId(), MAV_CMD_DO_SET_MODE,
                             true /* showError */,
                             static_cast<float>(MAV_MODE_FLAG_CUSTOM_MODE_ENABLED), // param1
                             static_cast<float>(rtlModeId),                         // param2
                             0.0f, 0.0f, 0.0f, 0.0f, 0.0f);                        // param3..7

    // Real feedback, asynchronously: the heartbeat must report
    // the RTL mode within 5 s and the armed state must be unchanged. No nested
    // event loop and no raw Vehicle* across the wait — Return is most likely
    // pressed during link loss, when the vehicle can be deleted mid-wait.
    QPointer<Vehicle> vehicle(_vehicle);
    QObject *wait = new QObject(this);
    wait->setObjectName(QString::fromLatin1(kRtlConfirmWaitName));
    auto finish = [this, wait, vehicle, rtlModeId, armedBefore](bool modeConfirmed) {
        if (wait->property("done").toBool())
            return;
        wait->setProperty("done", true);
        const bool armedPreserved = vehicle && vehicle->armed() == armedBefore;
        const bool confirmed = vehicle && modeConfirmed && armedPreserved;
        qCWarning(telemetryBridgeLog)
            << "returnToLaunch():"
            << (!vehicle ? QStringLiteral("RTL NOT confirmed — vehicle lost during the wait")
                : modeConfirmed ? QStringLiteral("RTL confirmed via heartbeat (custom mode %1)").arg(rtlModeId)
                                : QStringLiteral("RTL NOT confirmed by vehicle within %1 s").arg(kRtlConfirmTimeoutMs / 1000))
            << "armedPreserved=" << armedPreserved;
        emit rtlCommandCompleted(confirmed);
        wait->deleteLater();
    };
    connect(_vehicle, &Vehicle::flightModeChanged, wait, [vehicle, rtlModeId, finish](const QString &) {
        if (vehicle && isArduPilotModeReported(vehicle, rtlModeId))
            finish(true);
    });
    connect(_vehicle, &QObject::destroyed, wait, [finish]() { finish(false); });
    QTimer::singleShot(kRtlConfirmTimeoutMs, wait, [finish]() { finish(false); });
    if (isArduPilotModeReported(_vehicle, rtlModeId))
        QTimer::singleShot(0, wait, [finish]() { finish(true); });   // already in RTL
    return true;
}

double TelemetryBridge::distanceToHome() const
{
    const double gpsLat = gpsLatitude();
    const double gpsLon = gpsLongitude();
    const double homeLat = homeLatitude();
    const double homeLon = homeLongitude();
    if ((gpsLat == 0.0 && gpsLon == 0.0) || (homeLat == 0.0 && homeLon == 0.0)) {
        return 0.0;
    }
    return GeoUtil::haversineMeters(gpsLat, gpsLon, homeLat, homeLon);
}

/// Set a parameter value in the local cache and expose it as a dynamic Qt property.
/// This does NOT send the value to the vehicle — use Vehicle::writeParameter
/// or Vehicle::sendMavCommand for that.
void TelemetryBridge::setParameterValue(const QString& name, float value) {
    _parameterCache[name] = value;
    setProperty(name.toLatin1().constData(), static_cast<double>(value));
}
