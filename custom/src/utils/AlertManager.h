// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 UAV Preflight Contributors
// Alert severity system with QAbstractListModel for UI binding.
//
// Thread affinity: AlertManager is a Meyers' singleton accessed from the main
// thread only.  All methods are called from QML or signal handlers that
// execute on the GUI thread.  Do NOT call from background threads without
// external synchronization.

#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QString>
#include <QTimer>
#include <QMap>

struct AlertItem {
    QString id;
    int severity;       // 0: Advisory, 1: Caution, 2: Warning
    QString category;
    QString message;
    QDateTime timestamp;
    bool acknowledged = false;
};

class AlertManager : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int warningCount READ warningCount NOTIFY warningCountChanged)
    Q_PROPERTY(int cautionCount READ cautionCount NOTIFY cautionCountChanged)
    Q_PROPERTY(int advisoryCount READ advisoryCount NOTIFY advisoryCountChanged)
    Q_PROPERTY(bool hasActiveAlerts READ hasActiveAlerts NOTIFY hasActiveAlertsChanged)

public:
    enum AlertRoles {
        IdRole = Qt::UserRole + 1,
        SeverityRole,
        CategoryRole,
        MessageRole,
        TimestampRole,
        AcknowledgedRole
    };
    Q_ENUM(AlertRoles)

    static AlertManager &instance();

    // QAbstractListModel overrides
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Alert management
    /**
     * Post a new alert to the system
     * severity: Severity level (0=Advisory, 1=Caution, 2=Warning)
     *
     * If an unacknowledged alert with the same ID exists, it is updated
     * instead of creating a duplicate. New alerts are inserted at the top.
     */
    Q_INVOKABLE void postAlert(const QString &id, int severity, const QString &category, const QString &message);
    /**
     * Mark an alert as acknowledged
     *
     * Acknowledged alerts remain in the list but are not counted as "active".
     */
    Q_INVOKABLE void acknowledgeAlert(const QString &id);
    Q_INVOKABLE void clearAlert(const QString &id);
    // Remove all alerts from the list

    // Momentary triggers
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

    // Property getters
    /**
     */
    int warningCount() const;
    int cautionCount() const;
    int advisoryCount() const;
    bool hasActiveAlerts() const;

signals:
    // Emitted when warning count changes
    void warningCountChanged();
    void cautionCountChanged();
    void advisoryCountChanged();
    void hasActiveAlertsChanged();
    void newAlertPosted(const QString &id, int severity, const QString &message);

private:
    explicit AlertManager(QObject *parent = nullptr);
    ~AlertManager() override;

    /**
     * Update all count properties and emit signals if changed
     *
     * Recalculates warning, caution, and advisory counts and emits
     * signals only if values actually changed.
     */
    void updateCounts();

    QList<AlertItem> m_alerts;                       ///< List of all alerts
};
