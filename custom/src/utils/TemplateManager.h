// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 UAV Preflight Contributors
// Manages saving and loading of templates via DatabaseManager.

#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

class TemplateManager : public QObject {
    Q_OBJECT
public:
    static TemplateManager &instance();

    /**
     * Save a checklist template to the database
     * Returns true if save successful, false on error
     *
     * Converts the QVariantList to JSON and stores it in the database
     * via DatabaseManager.
     */
    Q_INVOKABLE bool saveTemplate(const QString &templateId, const QString &vehicleType,
                                  const QString &templateName, const QVariantList &items);
    
    /**
     * Load a checklist template from the database
     * Returns list of checklist items as QVariantList, or empty list if not found
     *
     * Loads JSON from the database via DatabaseManager and converts
     * it to QVariantList for QML consumption.
     */
    Q_INVOKABLE QVariantList loadTemplate(const QString &templateId);

    Q_INVOKABLE bool deleteTemplate(const QString &templateId);

private:
    explicit TemplateManager(QObject *parent = nullptr);
    ~TemplateManager() override;
};
