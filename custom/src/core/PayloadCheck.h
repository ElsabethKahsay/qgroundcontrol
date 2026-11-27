// The "Payload" item in the preflight checklist (Airframe & Physical). The
// pilot enters what the aircraft carries on this flight: its weight only, not
// the aircraft's own weight (that is set once in Vehicle Management). 0 kg
// means no payload. The weight is written on the flight record when the
// vehicle arms (flight_sessions.payload_weight_kg) and feeds the flight-time
// estimate.
//
// When the copter's drone type has a payload limit (its motor table), the
// weight is compared with it: up to the limit is green, above it up to the
// hard limit amber (it flies, but with less spare power), above the hard limit
// red (too heavy). Without a limit only the weight is shown.
//
// It does not block arming, even in red (it is not mandatory): the item stays
// Pending until a weight is entered for this connection, then shows the
// weight. The entry is cleared when the vehicle changes.
//
// Header-only and without Q_OBJECT (it adds no signals, slots or properties),
// so it needs no CMake or moc change.
#pragma once

#include <functional>

#include <QVariantMap>

#include "AbstractCheck.h"

class PayloadCheck : public AbstractCheck {
public:
    /// @p currentPayload returns {entered (bool), kg (double)} and, when the
    /// drone type has them, {maxKg, hardLimitKg} (double; 0 or absent = none).
    using PayloadProvider = std::function<QVariantMap()>;

    explicit PayloadCheck(PayloadProvider currentPayload, QObject *parent = nullptr)
        : AbstractCheck(QStringLiteral("airframe.payload"),
                        QStringLiteral("Payload"),
                        CheckCategory::Airframe, CheckType::Action,
                        /*mandatory*/ false, /*canOverride*/ false, parent)
        , m_currentPayload(std::move(currentPayload))
    {
        // Only an entered weight passes: a generic confirm() from a checklist
        // button is undone at once.
        QObject::connect(this, &AbstractCheck::statusChanged, this, [this]() {
            if (status() == CheckStatus::Passed && !entered())
                evaluate();
        });
        evaluate();
    }

    bool entered() const
    {
        return m_currentPayload && m_currentPayload().value(QStringLiteral("entered")).toBool();
    }

    void evaluate() override
    {
        const QVariantMap p = m_currentPayload ? m_currentPayload() : QVariantMap();
        if (!p.value(QStringLiteral("entered")).toBool()) {
            setCurrentValue(QVariant());
            setStatus(CheckStatus::Pending,
                      QStringLiteral("Enter the payload weight for this flight (0 kg if none)"));
            return;
        }
        const double kg = p.value(QStringLiteral("kg")).toDouble();
        const double maxKg = p.value(QStringLiteral("maxKg")).toDouble();
        const double hardKg = p.value(QStringLiteral("hardLimitKg")).toDouble();
        setCurrentValue(kg);
        const QString weight = QString::number(kg, 'f', 2);
        const QString maxText = QString::number(maxKg, 'f', 1);
        if (hardKg > 0.0 && kg > hardKg) {
            setStatus(CheckStatus::Failed,
                      QStringLiteral("%1 kg payload: too heavy (the limit is %2 kg). Take some weight off "
                                     "before flying.").arg(weight, maxText));
        } else if (maxKg > 0.0 && kg > maxKg) {
            setStatus(CheckStatus::Warning,
                      QStringLiteral("%1 kg payload: above the %2 kg limit. It will fly, but it responds "
                                     "more slowly and the flight is shorter.").arg(weight, maxText));
        } else if (kg > 0.0) {
            setStatus(CheckStatus::Passed,
                      maxKg > 0.0 ? QStringLiteral("%1 kg payload (limit %2 kg)").arg(weight, maxText)
                                  : QStringLiteral("%1 kg payload").arg(weight));
        } else {
            setStatus(CheckStatus::Passed, QStringLiteral("No payload (0 kg)"));
        }
    }

    /// Re-evaluating restores the entry: it is not a manual confirmation that
    /// a checklist reset should clear.
    void reset() override
    {
        AbstractCheck::reset();
        evaluate();
    }

    QString getRationale() const override
    {
        return QStringLiteral("The payload weight is logged on each flight record and is used "
                              "by the flight-time estimate. Above the drone type's payload limit "
                              "the copter has less spare power for wind, climbs and steering.");
    }

private:
    PayloadProvider m_currentPayload;
};
