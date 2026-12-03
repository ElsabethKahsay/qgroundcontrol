// What went wrong in flight, said in plain words on the Fly view instead of
// a drone that just sits there. Written for pilots, not engineers: no
// abbreviations beyond the flight-mode names on the screen, round numbers,
// and a "WHAT TO DO" list.
//
//   CRASH        the autopilot itself reported it: its crash check
//                ("Crash: Disarming"), thrust-loss check ("Potential Thrust
//                Loss") or parachute ("Parachute: Released"). Kept until the
//                next arm, so it is still there after the drone disarms.
//                The drone's later crash messages are added to the first.
//                The simulator's "SIM Hit ground at N m/s" is not one: it is
//                said at every touchdown, a normal landing included.
//   STOPPED      armed, flying a mission or returning (AUTO, GUIDED, RTL),
//                not yet within its own waypoint radius of where it is going
//                (a copter's WP_RADIUS_M, a plane's WP_RADIUS), and it has
//                not moved by that radius, in any direction, for
//                kStuckHoldMs. Said once, with the time it stopped. Cleared as
//                soon as it moves that far. Without the radius (parameters
//                not loaded) it is not judged.
//
// Whether it is on the ground is the drone's own land detector (QGC's
// Vehicle::flying, from the heartbeat), not a height guessed here.
//
// Each alert is a headline line, then one fact per line (where it is, the
// battery and motors, the ground under it, its location), then a line
// "WHAT TO DO:" and the steps, each starting with kBullet. The Fly view
// banner shows the headline large and the "WHAT TO DO" part on its own.
//
// On the ground, ArduCopter's AUTO, RTL and GUIDED keep the motors at idle
// and never take off again; only a pilot mode (LOITER, ALT_HOLD) with the
// throttle raised lifts it. The advice says so, since switching to RTL is
// the first thing a pilot tries.
//
// Advice only: nothing here commands the drone or holds an arm.
//
// Header-only and without Q_OBJECT, so it needs no CMake or moc change.
#pragma once

#include <cmath>
#include <limits>

#include <QDateTime>
#include <QString>
#include <QStringList>

#include "PowerTypeModel.h"

namespace FlightAlert {

/// How long it may make no progress in a mission before it is said: the
/// pilot's reaction time, not a property of the aircraft.
constexpr qint64 kStuckHoldMs = 20000;
constexpr int kMaxCrashTexts = 4;          ///< crash messages kept in one alert
inline const QString kAdviceTitle = QStringLiteral("WHAT TO DO:");
inline const QString kBullet = QStringLiteral("• ");

/// The drone's text messages that mean it crashed or lost its lift.
inline bool isCrashText(const QString &text)
{
    for (const char *k : {"crash", "thrust loss", "parachute"})
        if (text.contains(QLatin1String(k), Qt::CaseInsensitive))
            return true;
    return false;
}

/// What a crash message means, in everyday words.
inline QString crashMeaning(const QString &text)
{
    if (text.contains(QLatin1String("thrust loss"), Qt::CaseInsensitive))
        return QStringLiteral("the motors could not hold it up (weak battery, a motor or propeller problem, or too heavy)");
    if (text.contains(QLatin1String("parachute"), Qt::CaseInsensitive))
        return QStringLiteral("its parachute opened");
    return QStringLiteral("it hit something or tipped over");
}

/// TelemetryBridge::verticalSpeed is GLOBAL_POSITION_INT's vz, which is + DOWN
/// (ArduPilot: "Z speed cm/s (+ve Down)"); Input::climbMs is + up. Before this
/// the alert said "going up" for a drone coming down (review of 2 Dec 2026).
inline double climbFromVerticalSpeed(double vzDownMs) { return -vzDownMs; }

struct Input {
    qint64 nowMs = 0;
    bool armed = false;
    QString mode;                    ///< the flight mode as the drone names it
    double groundSpeedMs = 0.0;
    double climbMs = 0.0;            ///< + up (from the bridge: climbFromVerticalSpeed)
    double altRelM = std::numeric_limits<double>::quiet_NaN();
    /// Where it is going: the mission item (seq, >= 0) or home (-1), and how
    /// far over the ground; distM < 0 when not known.
    int targetSeq = -1;
    double distM = -1.0;
    /// Height above the ground under it; NaN when the ground is not known.
    double clearanceM = std::numeric_limits<double>::quiet_NaN();
    double throttlePct = -1.0;       ///< -1 when not known
    /// Armed but its land detector says it is on the ground (Vehicle::flying
    /// false while armed).
    bool landed = false;
    /// Its own waypoint radius (WP_RADIUS_M, WPNAV_RADIUS or WP_RADIUS), metres: reached
    /// within it, moving when it goes this far. NaN when not loaded.
    double wpRadiusM = std::numeric_limits<double>::quiet_NaN();
    double homeDistM = -1.0;         ///< over the ground; -1 when not known
    double volts = 0.0;              ///< the pack; <= 0 when not known
    int socPct = -1;                 ///< the drone's charge %; -1 when not known
    double lat = std::numeric_limits<double>::quiet_NaN();
    double lon = std::numeric_limits<double>::quiet_NaN();
};

struct State {
    bool wasArmed = false;
    qint64 stillSinceMs = -1;
    Input stillFrom;                 ///< where the no-progress time started
    QString crash;                   ///< the crash said, kept until the next arm
    QString stuck;                   ///< the standing still said, while it lasts
    QStringList crashTexts;          ///< the drone's crash messages, first first
    Input crashAt;                   ///< what it was doing at the first one
    QString text() const { return !crash.isEmpty() ? crash : stuck; }
};

/// Modes that fly somewhere on their own: standing still in them is wrong.
inline bool isNavigatingMode(const QString &mode)
{
    const QString m = mode.trimmed().toLower();
    return m == QLatin1String("auto") || m == QLatin1String("guided") || m.contains(QLatin1String("rtl"));
}

inline QString clockText(qint64 ms)
{
    return QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("HH:mm:ss"));
}

inline QString distanceText(double m)
{
    return m >= 1000.0 ? QStringLiteral("%1 km").arg(m / 1000.0, 0, 'f', 1) : QStringLiteral("%1 m").arg(m, 0, 'f', 0);
}

/// How far it went between two updates, in any direction.
inline double movedM(const Input &a, const Input &b)
{
    if (!std::isfinite(a.lat) || !std::isfinite(b.lat))
        return 0.0;
    const double ground = PowerTypeModel::distanceM(a.lat, a.lon, b.lat, b.lon);
    const double up = std::isfinite(a.altRelM) && std::isfinite(b.altRelM) ? b.altRelM - a.altRelM : 0.0;
    return std::hypot(ground, up);
}

/// "AUTO (flying the mission)"
inline QString modeText(const QString &mode)
{
    const QString m = mode.trimmed().toUpper();
    const QString l = m.toLower();
    if (l == QLatin1String("auto"))
        return m + QStringLiteral(" (flying the mission)");
    if (l.contains(QLatin1String("rtl")))
        return m + QStringLiteral(" (coming home)");
    if (l == QLatin1String("guided"))
        return m + QStringLiteral(" (flying to a point set in the app)");
    return m;
}

/// "Where: on the way to waypoint 4 (still 230 m away), 50 m above the take-off point, 1.2 km from home."
inline QString whereText(const Input &in)
{
    QStringList parts;
    if (in.distM >= 0.0)
        parts << (in.targetSeq >= 0
                      ? QStringLiteral("on the way to waypoint %1 (still %2 away)").arg(in.targetSeq).arg(distanceText(in.distM))
                      : QStringLiteral("on the way home (still %1 away)").arg(distanceText(in.distM)));
    if (std::isfinite(in.altRelM))
        parts << QStringLiteral("%1 m above the take-off point").arg(in.altRelM, 0, 'f', 0);
    if (in.homeDistM >= 0.0 && !(in.targetSeq < 0 && in.distM >= 0.0))
        parts << QStringLiteral("%1 from home").arg(distanceText(in.homeDistM));
    return parts.isEmpty() ? QString() : QStringLiteral("Where: ") + parts.join(QStringLiteral(", ")) + QLatin1Char('.');
}

/// "Battery: 22.4 V (61 %). Motors: barely turning."
inline QString batteryMotorsText(const Input &in)
{
    QStringList parts;
    if (in.volts > 0.0)
        parts << (in.socPct >= 0 ? QStringLiteral("Battery: %1 V (%2 %).").arg(in.volts, 0, 'f', 1).arg(in.socPct)
                                 : QStringLiteral("Battery: %1 V.").arg(in.volts, 0, 'f', 1));
    if (in.throttlePct >= 0.0)
        parts << QStringLiteral("Motors: %1 % power.").arg(in.throttlePct, 0, 'f', 0);
    return parts.join(QLatin1Char(' '));
}

/// "Moving: 4 m/s, coming down at 2.5 m/s."
inline QString movingText(const Input &in)
{
    QString s = QStringLiteral("Moving: %1 m/s").arg(in.groundSpeedMs, 0, 'f', 0);
    // Up or down only when it shows at the one decimal printed.
    const QString climb = QString::number(std::fabs(in.climbMs), 'f', 1);
    if (climb != QLatin1String("0.0"))
        s += (in.climbMs < 0.0 ? QStringLiteral(", coming down at %1 m/s") : QStringLiteral(", going up at %1 m/s")).arg(climb);
    return s + QLatin1Char('.');
}

inline QString groundText(const Input &in)
{
    if (in.landed)
        return std::isfinite(in.altRelM)
                   ? QStringLiteral("Ground: it is sitting on the ground, %1 m %2 where it took off.")
                         .arg(std::fabs(in.altRelM), 0, 'f', 0)
                         .arg(in.altRelM < 0.0 ? QStringLiteral("below") : QStringLiteral("above"))
                   : QStringLiteral("Ground: it is sitting on the ground.");
    if (!std::isfinite(in.clearanceM))
        return QString();
    return QStringLiteral("Ground: about %1 m below the drone.").arg(in.clearanceM, 0, 'f', 0);
}

inline QString positionText(const Input &in)
{
    if (!std::isfinite(in.lat) || !std::isfinite(in.lon))
        return QString();
    return QStringLiteral("Location (to find it): %1, %2").arg(in.lat, 0, 'f', 6).arg(in.lon, 0, 'f', 6);
}

inline QStringList adviceLines(const QStringList &steps)
{
    QStringList l{kAdviceTitle};
    for (const QString &s : steps)
        l << kBullet + s;
    return l;
}

/// It is down: its land detector says it is on the ground.
inline QStringList groundAdvice()
{
    return adviceLines({QStringLiteral("RTL and AUTO will NOT lift it off the ground. The drone thinks it has landed."),
                        QStringLiteral("If it may be damaged: disarm it with the remote and go pick it up at the location above."),
                        QStringLiteral("If it is upright and fine: switch to LOITER, push the throttle stick up, climb well above "
                                       "the hill, then switch to RTL."),
                        QStringLiteral("Before the next flight, raise the waypoint heights so the route clears the hills.")});
}

inline QString crashText(const State &s)
{
    const Input &in = s.crashAt;
    QStringList said;
    for (const QString &t : s.crashTexts)
        said << QStringLiteral("\"%1\"").arg(t);
    QStringList lines{QStringLiteral("CRASH at %1: %2").arg(clockText(in.nowMs), crashMeaning(s.crashTexts.first())),
                      QStringLiteral("The drone said: %1.").arg(said.join(QStringLiteral(", then "))),
                      QStringLiteral("Mode: %1.").arg(modeText(in.mode)), whereText(in), batteryMotorsText(in),
                      movingText(in), groundText(in), positionText(in)};
    if (in.landed || !in.armed)
        lines << adviceLines({QStringLiteral("Make sure it is disarmed (use the remote)."),
                              QStringLiteral("Go and pick it up at the location above. Check it for damage."),
                              QStringLiteral("Save the flight log before the next flight.")});
    else
        lines << adviceLines({QStringLiteral("Take control with the remote NOW: switch to LOITER or LAND."),
                              QStringLiteral("If it has come down, disarm it.")});
    lines.removeAll(QString());
    return lines.join(QLatin1Char('\n'));
}

/// A text message from the drone, while armed or just after. The first
/// crash message fixes where and when; later ones are added to it.
inline void noteText(State &s, const Input &in, const QString &text)
{
    if (!isCrashText(text) || s.crashTexts.size() >= kMaxCrashTexts || s.crashTexts.contains(text.trimmed()))
        return;
    if (s.crashTexts.isEmpty())
        s.crashAt = in;
    s.crashTexts << text.trimmed();
    s.crash = crashText(s);
}

inline QString stuckText(const Input &in, qint64 sinceMs)
{
    const bool down = in.landed;
    const QString target = in.targetSeq >= 0 ? QStringLiteral("waypoint %1").arg(in.targetSeq) : QStringLiteral("home");
    QStringList lines{down ? QStringLiteral("DRONE STOPPED at %1: it is on the ground and not flying on to %2")
                                 .arg(clockText(sinceMs), target)
                           : QStringLiteral("DRONE STOPPED at %1: it is not getting any closer to %2").arg(clockText(sinceMs), target),
                      QStringLiteral("Mode: %1.").arg(modeText(in.mode)), whereText(in), batteryMotorsText(in),
                      groundText(in), positionText(in)};
    if (down)
        lines << groundAdvice();
    else
        lines << adviceLines({QStringLiteral("Take control with the remote: switch to LOITER."),
                              QStringLiteral("Look for what stops it: strong wind, a no-fly fence, or a hill in the way."),
                              QStringLiteral("Then continue the mission, or switch to RTL to bring it home.")});
    lines.removeAll(QString());
    return lines.join(QLatin1Char('\n'));
}

/// One update (every couple of seconds). Returns true when text() changed.
inline bool step(State &s, const Input &in)
{
    const QString before = s.text();
    if (in.armed && !s.wasArmed) {          // a new flight: start clean
        s.crash.clear();
        s.crashTexts.clear();
        s.stuck.clear();
        s.stillSinceMs = -1;
    }
    s.wasArmed = in.armed;
    // On its way somewhere and not there yet, by its own waypoint radius.
    const bool enRoute = in.armed && isNavigatingMode(in.mode) && std::isfinite(in.wpRadiusM) && in.wpRadiusM > 0.0
                         && in.distM > in.wpRadiusM;
    // Moving: it has gone that radius since the no-progress time started.
    const bool moved = s.stillSinceMs >= 0 && movedM(s.stillFrom, in) >= in.wpRadiusM;
    if (!enRoute || moved) {
        s.stillSinceMs = enRoute ? in.nowMs : -1;
        s.stillFrom = in;
        s.stuck.clear();
    } else {
        if (s.stillSinceMs < 0) {
            s.stillSinceMs = in.nowMs;
            s.stillFrom = in;
        }
        // Said once when it has stood still long enough, then kept as it is
        // (a text that changed every update would undo a tap-to-hide).
        if (s.stuck.isEmpty() && in.nowMs - s.stillSinceMs >= kStuckHoldMs)
            s.stuck = stuckText(in, s.stillSinceMs);
    }
    return s.text() != before;
}

}   // namespace FlightAlert
