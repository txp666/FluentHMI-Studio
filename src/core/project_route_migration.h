#pragma once

#include "core/project.h"
#include "core/project_diagnostics.h"
#include <QtCore/QSet>

namespace fhmi {

struct RouteMapping
{
    DataRoute from, to;
    bool allEndpoints = false; // Whole-card match; an ordinary empty endpoint matches only an unspecified endpoint.
};

struct RouteMigrationSpec
{
    QList<RouteMapping> mappings;
    std::optional<QSet<QString>> pointNames; // No restriction for a route/group migration.
    bool includeCanvas = true;
    bool cardConfigurationChange = false; // Keep whole-card listeners and routes still resolved identically.
};

enum class RouteUseKind
{
    DevicePoint,
    WidgetBinding,
    ChartCurve,
    Observer,
    Command
};

struct RouteChange
{
    RouteUseKind kind;
    QString owner;
    int curve = -1;
    DataRoute before, after; // Stored routes, including automatic connections.
    QString problem;
};

struct RouteFollower
{
    ProjectOwnerKind ownerKind;
    QString owner, slot, summary;
    QStringList origins; // Changed device points feeding this location, including across calculations.
};

struct RouteMigrationPlan
{
    QList<RouteChange> changes;
    QList<RouteFollower> followers;
};

// Configured CAN IDs or normalized TCP client endpoints, in card order. Labels include configured channel/peer names.
QStringList cardRouteEndpoints(const QJsonObject &card, QHash<QString, QString> *labels = nullptr);
QList<DataRoute> usedProjectRoutes(const Project &project);
RouteMigrationSpec cardRouteMigrationSpec(const Project &before, const QJsonObject &oldCard,
                                          const QJsonObject &newCard);
// Match uses against before. Supply staged when the target card configuration changes.
RouteMigrationPlan planRouteMigration(const Project &before, const RouteMigrationSpec &spec,
                                      const Project *staged = nullptr);
// Rechecks live locations and destination compatibility. Failure leaves candidate untouched.
bool applyRouteMigration(Project &candidate, const RouteMigrationPlan &plan, QString *error = nullptr);

} // namespace fhmi
