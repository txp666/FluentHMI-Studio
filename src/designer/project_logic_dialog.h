#pragma once
#include "core/project.h"
class QWidget;
namespace fhmi {
struct ThresholdAlarmConditions
{
    QString condition;
    QString clearCondition;
    bool accepted = false;
};
QJsonValue scalarValue(const QString &text);
ThresholdAlarmConditions editThresholdAlarmConditions(const QStringList &names, QWidget *parent);
QString editThresholdCondition(const QStringList &names, QWidget *parent);
bool editDevicePoint(Project *project, QJsonObject *point, QWidget *parent, bool editName);
} // namespace fhmi
