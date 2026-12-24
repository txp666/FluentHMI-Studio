#pragma once

#include "core/industrial_catalog.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <functional>
#include <optional>

class QWidget;

namespace fhmi {

QWidget *createIndustrialValueEditor(const QString &typeName, const IndustrialCapabilities &caps,
                                     const QJsonObject &properties, const QJsonValue &value, QWidget *parent,
                                     const std::function<void(const QJsonValue &)> &commit);

std::optional<QJsonArray> editIndustrialStateMap(const QString &typeName, const IndustrialCapabilities &caps,
                                                 const QJsonObject &properties, const QJsonObject &enumTables,
                                                 QWidget *parent);

std::optional<QJsonArray> editBmsCellPoints(const QJsonArray &currentPoints, const QJsonObject &logic, QWidget *parent);

} // namespace fhmi
