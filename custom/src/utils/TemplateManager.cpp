// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 UAV Preflight Contributors
// Implementation of TemplateManager.

#include "TemplateManager.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "DatabaseManager.h"

/**
 * Get the singleton instance of TemplateManager
 *
 * Uses Meyers' singleton pattern for thread-safe lazy initialization.
 */
TemplateManager &TemplateManager::instance()
{
    static TemplateManager instance;
    return instance;
}

TemplateManager::TemplateManager(QObject *parent) : QObject(parent)
{
}

TemplateManager::~TemplateManager()
{
}

/**
 * Save a checklist template to the database
 * Returns true if save successful, false on error
 *
 * Converts the QVariantList to JSON and stores it in the database
 * via DatabaseManager.
 */
bool TemplateManager::saveTemplate(const QString &templateId, const QString &vehicleType,
                                   const QString &templateName, const QVariantList &items)
{
    // Convert QVariantList to QJsonArray
    QJsonArray jsonArray;
    for (const QVariant &itemVar : items) {
        QVariantMap itemMap = itemVar.toMap();
        QJsonObject jsonObj;
        for (auto it = itemMap.begin(); it != itemMap.end(); ++it) {
            jsonObj[it.key()] = QJsonValue::fromVariant(it.value());
        }
        jsonArray.append(jsonObj);
    }
    
    // Convert to JSON string
    QJsonDocument doc(jsonArray);
    QString jsonString(doc.toJson(QJsonDocument::Compact));
    
    // Save via DatabaseManager
    return DatabaseManager::instance().saveTemplate(templateId, vehicleType, templateName, jsonString);
}

/**
 * Load a checklist template from the database
 * Returns list of checklist items as QVariantList, or empty list if not found
 *
 * Loads JSON from the database via DatabaseManager and converts
 * it to QVariantList for QML consumption.
 */
QVariantList TemplateManager::loadTemplate(const QString &templateId)
{
    QVariantList result;
    QString jsonString = DatabaseManager::instance().loadTemplate(templateId);
    if (jsonString.isEmpty()) return result;
    
    // Parse JSON
    QJsonDocument doc = QJsonDocument::fromJson(jsonString.toUtf8());
    if (!doc.isArray()) return result;
    
    // Convert QJsonArray to QVariantList
    QJsonArray jsonArray = doc.array();
    for (int i = 0; i < jsonArray.size(); ++i) {
        QJsonObject jsonObj = jsonArray[i].toObject();
        QVariantMap itemMap;
        for (const QString &key : jsonObj.keys()) {
            itemMap[key] = jsonObj[key].toVariant();
        }
        result.append(itemMap);
    }
    
    return result;
}

bool TemplateManager::deleteTemplate(const QString &templateId)
{
    return DatabaseManager::instance().deleteTemplate(templateId);
}
