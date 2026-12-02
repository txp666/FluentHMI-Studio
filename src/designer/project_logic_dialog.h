#pragma once
#include "core/project.h"
class QWidget;
namespace fhmi {
QJsonValue scalarValue(const QString &text);
QString editThresholdCondition(const QStringList &names, QWidget *parent);
bool editDevicePoint(Project *project, QJsonObject *point, QWidget *parent, bool editName);
} // namespace fhmi
