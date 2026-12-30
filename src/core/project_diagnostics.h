#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>

namespace fhmi {
class Project;

enum class ProjectOwnerKind { DataPoint, Alarm, Rule, Widget, TestSequence };

// Slots use field names and zero-based array indices, independent of the UI language.
struct ProjectReference
{
    ProjectOwnerKind ownerKind;
    QString ownerKey;
    QString slot;
    QString target;
    QString summary;
};

struct ProjectIssue
{
    QString code;
    ProjectOwnerKind ownerKind;
    QString ownerKey;
    QString slot;
    QString target;
    QString message;
};

struct ProjectInspection
{
    QList<ProjectIssue> issues;
    QList<ProjectReference> references;
};

ProjectInspection inspectProject(const Project &project);
QList<ProjectReference> collectDataPointReferences(const Project &project, const QString &pointName = {});
QList<ProjectIssue> collectProjectIssues(const Project &project);
// Local card and display settings are also checked at the strict document boundary.
QList<ProjectIssue> widgetProtocolIssues(const QJsonObject &widget, const Project &project);
QList<ProjectIssue> widgetConfigurationIssues(const QJsonObject &widget, const QJsonObject &enumTables);
QString modbusConfigurationProblem(const QJsonObject &widget);
} // namespace fhmi
