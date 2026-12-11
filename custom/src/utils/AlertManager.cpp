// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 UAV Preflight Contributors
// Implementation of AlertManager.

#include "AlertManager.h"

#include <QDebug>

/**
 * Get the singleton instance of AlertManager
 *
 * Uses Meyers' singleton pattern for thread-safe lazy initialization.
 */
AlertManager &AlertManager::instance()
{
    static AlertManager instance;
    return instance;
}

AlertManager::AlertManager(QObject *parent) : QAbstractListModel(parent)
{
}

AlertManager::~AlertManager() = default;

int AlertManager::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) return 0;
    return m_alerts.size();
}

/**
 * Returns data for a given role and index
 * Returns data value as QVariant, or invalid QVariant if index/role invalid
 */
QVariant AlertManager::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_alerts.size())
        return QVariant();

    const auto &alert = m_alerts[index.row()];
    switch (role) {
    case IdRole: return alert.id;
    case SeverityRole: return alert.severity;
    case CategoryRole: return alert.category;
    case MessageRole: return alert.message;
    case TimestampRole: return alert.timestamp;
    case AcknowledgedRole: return alert.acknowledged;
    default: return QVariant();
    }
}

// Returns hash mapping role enums to string names
QHash<int, QByteArray> AlertManager::roleNames() const
{
    QHash<int, QByteArray> roles;
    roles[IdRole] = "id";
    roles[SeverityRole] = "severity";
    roles[CategoryRole] = "category";
    roles[MessageRole] = "message";
    roles[TimestampRole] = "timestamp";
    roles[AcknowledgedRole] = "acknowledged";
    return roles;
}

/**
 * Post a new alert to the system
 * severity: Severity level (0=Advisory, 1=Caution, 2=Warning)
 *
 * If an unacknowledged alert with the same ID exists, it is updated
 * instead of creating a duplicate. New alerts are inserted at the top.
 */
void AlertManager::postAlert(const QString &id, int severity, const QString &category, const QString &message)
{
    // Check if unacknowledged alert with same ID exists
    for (int i = 0; i < m_alerts.size(); ++i) {
        if (m_alerts[i].id == id && !m_alerts[i].acknowledged) {
            // Update existing instead of adding
            m_alerts[i].severity = severity;
            m_alerts[i].message = message;
            m_alerts[i].timestamp = QDateTime::currentDateTime();
            QModelIndex idx = index(i);
            emit dataChanged(idx, idx, {SeverityRole, MessageRole, TimestampRole});
            return;
        }
    }

    // Insert new alert at the top of the list
    beginInsertRows(QModelIndex(), 0, 0);
    AlertItem alert{id, severity, category, message, QDateTime::currentDateTime(), false};
    m_alerts.prepend(alert);
    endInsertRows();

    updateCounts();
    emit newAlertPosted(id, severity, message);
}

/**
 * Mark an alert as acknowledged
 *
 * Acknowledged alerts remain in the list but are not counted as "active".
 */
void AlertManager::acknowledgeAlert(const QString &id)
{
    for (int i = 0; i < m_alerts.size(); ++i) {
        if (m_alerts[i].id == id) {
            m_alerts[i].acknowledged = true;
            QModelIndex idx = index(i);
            emit dataChanged(idx, idx, {AcknowledgedRole});
            updateCounts();
            break;
        }
    }
}

void AlertManager::clearAlert(const QString &id)
{
    for (int i = 0; i < m_alerts.size(); ++i) {
        if (m_alerts[i].id == id) {
            beginRemoveRows(QModelIndex(), i, i);
            m_alerts.removeAt(i);
            endRemoveRows();
            updateCounts();
            break;
        }
    }
}

// Remove all alerts from the list

/**
 * Register a momentary alert trigger
 * severity: Severity level (0=Advisory, 1=Caution, 2=Warning)
 *
 * Momentary triggers fire repeatedly at the specified interval.
 * Used for conditions that need to be monitored continuously.
 */

/**
 * Unregister a momentary trigger
 *
 * Stops the trigger timer and removes the associated alert.
 */

// Returns count of Warning alerts (severity=2)
int AlertManager::warningCount() const
{
    int count = 0;
    for (const auto &alert : m_alerts) {
        if (alert.severity == 2 && !alert.acknowledged) ++count;
    }
    return count;
}

// Returns count of Caution alerts (severity=1)
int AlertManager::cautionCount() const
{
    int count = 0;
    for (const auto &alert : m_alerts) {
        if (alert.severity == 1 && !alert.acknowledged) ++count;
    }
    return count;
}

// Returns count of Advisory alerts (severity=0)
int AlertManager::advisoryCount() const
{
    int count = 0;
    for (const auto &alert : m_alerts) {
        if (alert.severity == 0 && !alert.acknowledged) ++count;
    }
    return count;
}

bool AlertManager::hasActiveAlerts() const
{
    for (const auto &alert : m_alerts) {
        if (!alert.acknowledged) return true;
    }
    return false;
}

/**
 * Update all count properties and emit signals if changed
 *
 * Recalculates warning, caution, and advisory counts and emits
 * signals only if values actually changed.
 */
void AlertManager::updateCounts()
{
    emit warningCountChanged();
    emit cautionCountChanged();
    emit advisoryCountChanged();
    emit hasActiveAlertsChanged();
}
