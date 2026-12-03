#include "GcsControlParamCheck.h"

#include <QtMath>

#include "Comms/MAVLinkProtocol.h"
#include "TelemetryBridge.h"

GcsControlParamCheck::GcsControlParamCheck(TelemetryBridge *telemetry, QObject *parent)
    : AbstractCheck(QStringLiteral("safety.gcs_control"),
                    QStringLiteral("GCS control after RC loss"),
                    CheckCategory::Safety, CheckType::Auto, false, false, parent)
{
    m_telemetry = telemetry;
}

int GcsControlParamCheck::gcsSysId() const
{
    if (m_gcsSysId)
        return m_gcsSysId();
    MAVLinkProtocol *proto = MAVLinkProtocol::instance();
    return proto ? proto->getSystemId() : 255;
}

void GcsControlParamCheck::evaluate()
{
    if (!hasTelemetry()) {
        setStatus(CheckStatus::Pending, QStringLiteral("Waiting for telemetry"));
        return;
    }
    const bool hasOptions = isParamAvailable(QStringLiteral("param_RC_OPTIONS"));
    const bool hasOverride = isParamAvailable(QStringLiteral("param_RC_OVERRIDE_TIME"));
    const QString sysParam = isParamAvailable(QStringLiteral("param_MAV_GCS_SYSID")) ? QStringLiteral("MAV_GCS_SYSID")
                           : isParamAvailable(QStringLiteral("param_SYSID_MYGCS")) ? QStringLiteral("SYSID_MYGCS")
                                                                                     : QString();
    if (!hasOptions && !hasOverride && sysParam.isEmpty()) {
        setStatus(CheckStatus::Skipped, QStringLiteral("RC_OPTIONS, RC_OVERRIDE_TIME and MAV_GCS_SYSID not available from vehicle"));
        return;
    }

    QStringList problems;
    QStringList ok;
    if (hasOptions) {
        const int options = qRound(getTelemetryDouble(QStringLiteral("param_RC_OPTIONS")));
        if (options & (1 << kIgnoreOverridesBit))
            problems << QStringLiteral("RC_OPTIONS ignores GCS overrides (bit 1): the GCS controls would do nothing");
        else
            ok << QStringLiteral("RC_OPTIONS accepts GCS controls");
    }
    if (!sysParam.isEmpty()) {
        const int lo = qRound(getTelemetryDouble(QStringLiteral("param_") + sysParam));
        const int hi = isParamAvailable(QStringLiteral("param_MAV_GCS_SYSID_HI"))
                ? qRound(getTelemetryDouble(QStringLiteral("param_MAV_GCS_SYSID_HI"))) : 0;
        const int me = gcsSysId();
        const bool accepted = hi >= lo ? (me >= lo && me <= hi) : me == lo;
        if (accepted)
            ok << QStringLiteral("%1 %2 includes the GCS (%3)").arg(sysParam).arg(hi >= lo ? QStringLiteral("%1-%2").arg(lo).arg(hi)
                                                                                            : QString::number(lo)).arg(me);
        else
            problems << QStringLiteral("%1 = %2 but the GCS is %3: the copter would ignore the GCS controls")
                            .arg(sysParam).arg(hi >= lo ? QStringLiteral("%1-%2").arg(lo).arg(hi) : QString::number(lo)).arg(me);
    }
    // The GCS sees RC loss through ArduCopter's RC failsafe (SYS_STATUS RC
    // health = not in RC failsafe), which FS_THR_ENABLE = 0 turns off.
    if (isParamAvailable(QStringLiteral("param_FS_THR_ENABLE"))
            && qRound(getTelemetryDouble(QStringLiteral("param_FS_THR_ENABLE"))) == 0)
        problems << QStringLiteral("FS_THR_ENABLE = 0: the copter never enters its RC failsafe, so the GCS cannot see the RC signal being lost");
    if (hasOverride) {
        const double t = getTelemetryDouble(QStringLiteral("param_RC_OVERRIDE_TIME"));
        setCurrentValue(t);
        if (qFuzzyIsNull(t))
            problems << QStringLiteral("RC_OVERRIDE_TIME = 0 turns the GCS controls off");
        else if (t < 0)
            problems << QStringLiteral("RC_OVERRIDE_TIME = -1 never times out: after a lost GCS link the last GCS controls stay on the sticks for good and a returning remote cannot take them back");
        else if (t > kLongOverrideS)
            problems << QStringLiteral("RC_OVERRIDE_TIME = %1 s: after a lost GCS link a returning remote gets its sticks back only after that long")
                            .arg(t, 0, 'f', 1);
        else
            ok << QStringLiteral("RC_OVERRIDE_TIME %1 s").arg(t, 0, 'f', 1);
    }

    if (!problems.isEmpty())
        setStatus(CheckStatus::Warning, problems.join(QStringLiteral("; ")));
    else
        setStatus(CheckStatus::Passed, ok.join(QStringLiteral(", ")) + QStringLiteral(": the GCS can fly the drone after RC loss"));
}

QString GcsControlParamCheck::getRationale() const
{
    return QStringLiteral("When the RC remote's signal is lost the GCS can fly the drone with its own controls "
                          "(MANUAL_CONTROL). ArduPilot accepts them only from the GCS's system id, only when "
                          "RC_OPTIONS does not ignore overrides, and keeps the last ones on the sticks for "
                          "RC_OVERRIDE_TIME after they stop (the remote gets its sticks back after that). "
                          "The GCS never changes these settings.");
}

QStringList GcsControlParamCheck::getFixSteps() const
{
    return {QStringLiteral("Ask the team to review these settings on the aircraft (the GCS never writes them):"),
            QStringLiteral("RC_OPTIONS: bit 1 (Ignore MAVLink Overrides) off"),
            QStringLiteral("MAV_GCS_SYSID (SYSID_MYGCS before ArduPilot 4.7): the GCS's system id, %1").arg(gcsSysId()),
            QStringLiteral("RC_OVERRIDE_TIME: a few seconds (default 3), not 0 and not -1")};
}

QString GcsControlParamCheck::getThreshold() const
{
    return QStringLiteral("RC_OPTIONS bit 1 off; MAV_GCS_SYSID includes %1; 0 < RC_OVERRIDE_TIME <= %2 s")
        .arg(gcsSysId()).arg(kLongOverrideS, 0, 'f', 0);
}
