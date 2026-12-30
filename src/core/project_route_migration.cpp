#include "core/project_route_migration.h"

#include "core/binding.h"
#include "core/can_channels.h"
#include "core/command_encoder.h"
#include "core/project_logic.h"
#include "core/tcp_targets.h"
#include "core/widget_meta.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QMap>
#include <tuple>

namespace fhmi {
namespace {

QString tr(const char *source) { return QCoreApplication::translate("fhmi", source); }

struct Use
{
    RouteUseKind kind;
    QString owner;
    int curve;
    DataRoute route;
    RouteFilter filter;
    RoutePurpose purpose;
};

DataRoute readRoute(const QJsonObject &fields, bool send = false)
{
    return {fields.value(send ? "commandTargetId" : "sourceCardId").toString(),
            fields.value(send ? "commandEndpoint" : "sourceEndpoint").toString()};
}

QList<Use> routeUses(const Project &project)
{
    QList<Use> uses;
    const auto binding = [&](RouteUseKind kind, const QString &owner, const QJsonObject &fields, int curve = -1) {
        const auto mode = fields.value("parseMode").toString(ParseMode::KeyValue);
        if (mode == ParseMode::DataPoint || mode == ParseMode::None)
            return;
        const auto route = readRoute(fields);
        if (kind != RouteUseKind::DevicePoint && route == DataRoute{} &&
            !BindingEntry::fromWidget({{"type", "NumericDisplay"}, {"binding", fields}}))
            return;
        uses.append({kind, owner, curve, route, bindingRouteTransport(mode),
                     kind == RouteUseKind::DevicePoint ? RoutePurpose::DataPoint : RoutePurpose::Binding});
    };
    for (const auto &entry : project.logic.value("points").toArray()) {
        const auto point = entry.toObject();
        if (isDeviceDataPoint(point))
            binding(RouteUseKind::DevicePoint, point.value("name").toString(), point.value("binding").toObject());
    }
    visitWidgets(project.widgets, [&](const QJsonObject &widget) {
        const auto type = widget.value("type").toString();
        const auto id = widget.value("id").toString();
        const auto props = widget.value("properties").toObject();
        if (!(isTimingChart(type) && TimingSource::usesChannels(props)) && widget.contains("binding"))
            binding(RouteUseKind::WidgetBinding, id, widget.value("binding").toObject());
        if (usesChartSeries(type, props))
            for (int i = 0; i < chartCurveCount(type, props); ++i)
                binding(RouteUseKind::ChartCurve, id, chartCurveBinding(props, i), i);
        const auto *meta = WidgetRegistry::instance().find(type);
        const auto source = readRoute(props);
        if (meta && meta->prop("sourceCardId") && !(source == DataRoute{}))
            uses.append({RouteUseKind::Observer, id, -1, source, widgetReceiveTransport(type), RoutePurpose::Observe});
        const auto target = readRoute(props, true);
        if (meta && meta->prop("commandMode") && widgetSendsCommands(type, props) &&
            props.value(ModbusWritePoint).toString().isEmpty() && props.value(S7WritePoint).toString().isEmpty() &&
            props.value(OpcUaWritePoint).toString().isEmpty() && props.value(McWritePoint).toString().isEmpty() &&
            props.value(ScpiWritePoint).toString().isEmpty() && props.value(PluginWritePoint).toString().isEmpty() &&
            props.value(AdsWritePoint).toString().isEmpty() &&
            CommandEncoder::hasConfiguredSendRoute(props, type))
            uses.append({RouteUseKind::Command, id, -1, target, CommandEncoder::sendRouteFilter(props, type),
                         RoutePurpose::Send});
        return true;
    });
    return uses;
}

// Thousands of signals on a bus usually share a handful of protocol/endpoint combinations.
// Resolve each distinct route once per snapshot, including failures in editable drafts.
class RouteLookup
{
  public:
    struct Result
    {
        std::optional<DataRoute> resolved;
        QString problem;
    };

    explicit RouteLookup(const Project &project) : m_parser(project.parserType())
    {
        visitWidgets(project.widgets, [&](QJsonObject widget) {
            if (isConnectionCard(widget.value("type").toString())) {
                m_ids.insert(widget.value("id").toString());
                widget.remove("children");
                m_cards.append(widget);
            }
            return true;
        });
    }

    Result get(const Use &use, const DataRoute &route)
    {
        const auto &mb = use.filter.modbus;
        const auto key = std::make_tuple(use.purpose, use.filter.transport, mb ? mb->slave : -1, mb ? mb->function : -1,
                                         route.connectionId, route.endpoint);
        const auto it = m_cache.constFind(key);
        if (it != m_cache.cend())
            return *it;
        Result result;
        if (!route.connectionId.isEmpty() && !route.isBroadcast() && !m_ids.contains(route.connectionId))
            result.problem = tr("连接引用不存在：%1").arg(route.connectionId);
        else
            result.resolved = resolveProjectRoute(m_cards, m_parser, use.filter, route, use.purpose, &result.problem,
                                                  ModbusParserChoice::OnConnect);
        m_cache.insert(key, result);
        return result;
    }

    QString targetProblem(const Use &use, const DataRoute &route)
    {
        if (route.connectionId.isEmpty() || route.isBroadcast())
            return tr("请选择目标连接");
        return get(use, route).problem;
    }

  private:
    QJsonArray m_cards;
    QSet<QString> m_ids;
    QString m_parser;
    QMap<std::tuple<RoutePurpose, RouteTransport, int, int, QString, QString>, Result> m_cache;
};

void writeRoute(QJsonObject &owner, const RouteChange &change)
{
    const bool binding = change.kind == RouteUseKind::DevicePoint || change.kind == RouteUseKind::WidgetBinding;
    const bool send = change.kind == RouteUseKind::Command;
    const auto container = binding ? "binding" : "properties";
    const auto prefix =
        change.kind == RouteUseKind::ChartCurve ? QStringLiteral("_curve_%1_").arg(change.curve) : QString();
    auto fields = owner.value(container).toObject();
    fields.insert(prefix + (send ? "commandTargetId" : "sourceCardId"), change.after.connectionId);
    const auto endpoint = prefix + (send ? "commandEndpoint" : "sourceEndpoint");
    if (change.after.endpoint.isEmpty())
        fields.remove(endpoint);
    else
        fields.insert(endpoint, change.after.endpoint);
    owner.insert(container, fields);
}

using ChangesByOwner = QHash<QString, QList<const RouteChange *>>;

QJsonArray applyWidgets(QJsonArray widgets, const ChangesByOwner &changes)
{
    for (qsizetype i = 0; i < widgets.size(); ++i) {
        const auto original = widgets.at(i).toObject();
        auto widget = original;
        for (const auto *change : changes.value(widget.value("id").toString()))
            writeRoute(widget, *change);
        const auto children = widget.value("children").toArray();
        if (!children.isEmpty()) {
            const auto updated = applyWidgets(children, changes);
            if (updated != children)
                widget.insert("children", updated);
        }
        if (widget != original)
            widgets[i] = widget;
    }
    return widgets;
}

} // namespace

QStringList cardRouteEndpoints(const QJsonObject &card, QHash<QString, QString> *labels)
{
    QStringList endpoints;
    if (labels)
        labels->clear();
    const auto type = card.value("type").toString();
    const auto props = card.value("properties").toObject();
    if (type == u"CanConfigCard")
        for (const auto &channel : configuredCanChannels(props)) {
            endpoints.append(channel.id);
            if (labels)
                labels->insert(channel.id, canChannelLabel(channel));
        }
    if (type == u"TcpConfigCard")
        for (const auto &target : clientTcpTargets(props)) {
            const auto endpoint = target.endpoint();
            endpoints.append(endpoint);
            if (labels)
                labels->insert(endpoint,
                               target.name.isEmpty() ? endpoint : target.name + QStringLiteral(" · ") + endpoint);
        }
    return endpoints;
}

QList<DataRoute> usedProjectRoutes(const Project &project)
{
    QList<DataRoute> routes;
    for (const auto &use : routeUses(project))
        if (!routes.contains(use.route))
            routes.append(use.route);
    return routes;
}

RouteMigrationSpec cardRouteMigrationSpec(const Project &before, const QJsonObject &oldCard, const QJsonObject &newCard)
{
    RouteMigrationSpec spec;
    spec.cardConfigurationChange = true;
    const auto old = cardRouteEndpoints(oldCard);
    const auto next = cardRouteEndpoints(newCard);
    const auto id = oldCard.value("id").toString();
    const DataRoute first{id, next.value(0)};
    auto previouslyValid = old;
    // A single TCP client also accepts explicit peer addresses before a target list is configured.
    if (old.isEmpty() && !next.isEmpty() && oldCard.value("type").toString() == u"TcpConfigCard") {
        RouteLookup original(before);
        for (const auto &use : routeUses(before)) {
            if (use.route.endpoint.isEmpty())
                continue;
            const auto route = original.get(use, use.route).resolved;
            if (route && route->connectionId == id && !previouslyValid.contains(use.route.endpoint))
                previouslyValid.append(use.route.endpoint);
        }
    }
    for (const auto &endpoint : previouslyValid)
        if (!next.contains(endpoint))
            spec.mappings.append({{id, endpoint}, first});
    if (old.size() <= 1 && !next.isEmpty() && (old.isEmpty() || next.size() > 1 || !next.contains(old.first())))
        spec.mappings.append({{id, {}}, first});
    return spec;
}

RouteMigrationPlan planRouteMigration(const Project &before, const RouteMigrationSpec &spec, const Project *staged)
{
    RouteMigrationPlan plan;
    if (spec.mappings.isEmpty())
        return plan;
    RouteLookup original(before), target(staged ? *staged : before);
    QStringList origins;
    for (const auto &use : routeUses(before)) {
        const bool point = use.kind == RouteUseKind::DevicePoint;
        if ((point && spec.pointNames && !spec.pointNames->contains(use.owner)) || (!point && !spec.includeCanvas))
            continue;
        if (spec.cardConfigurationChange && use.kind == RouteUseKind::Observer && use.route.endpoint.isEmpty())
            continue;
        auto source = use.route;
        if (source.connectionId.isEmpty()) {
            // An implicit, unique old connection participates in the same group as its explicit references.
            // Keep the stored empty endpoint distinct from a specifically selected channel.
            const auto resolved = original.get(use, source).resolved;
            if (resolved)
                source.connectionId = resolved->connectionId;
        }
        if (spec.pointNames && !point && source.connectionId.isEmpty())
            continue; // No unique old card identifies a canvas route shared with the selected points.
        const RouteMapping *match = nullptr;
        QString problem;
        for (const auto &mapping : spec.mappings) {
            const bool cardMatches =
                mapping.from.connectionId == source.connectionId ||
                (!spec.pointNames && mapping.from.connectionId.isEmpty() && use.route.connectionId.isEmpty());
            if (!cardMatches || (!mapping.allEndpoints && mapping.from.endpoint != source.endpoint))
                continue;
            if (match && !(match->to == mapping.to)) {
                problem = tr("同一原路由指定了多个目标");
                break;
            }
            match = &mapping;
        }
        if (!match || (match->to == use.route && problem.isEmpty()))
            continue;
        if (staged && spec.cardConfigurationChange && use.route.endpoint.isEmpty()) {
            // In particular, the local Modbus slave table has no remote TCP endpoint.
            const auto previous = original.get(use, use.route).resolved;
            const auto current = target.get(use, use.route).resolved;
            if (previous && current && *previous == *current)
                continue;
        }
        if (problem.isEmpty())
            problem = target.targetProblem(use, match->to);
        plan.changes.append({use.kind, use.owner, use.curve, use.route, match->to, problem});
        if (point)
            origins.append(use.owner);
    }
    if (!origins.isEmpty()) {
        QHash<QString, QList<ProjectReference>> downstream;
        for (const auto &ref : collectDataPointReferences(before))
            downstream[ref.target].append(ref);
        QMap<std::tuple<ProjectOwnerKind, QString, QString>, qsizetype> locations;
        for (const auto &origin : origins) {
            QStringList pending{origin};
            QSet<QString> visited{origin};
            for (qsizetype i = 0; i < pending.size(); ++i) {
                for (const auto &ref : downstream.value(pending.at(i))) {
                    const auto location = std::make_tuple(ref.ownerKind, ref.ownerKey, ref.slot);
                    auto it = locations.find(location);
                    if (it == locations.end()) {
                        it = locations.insert(location, plan.followers.size());
                        plan.followers.append({ref.ownerKind, ref.ownerKey, ref.slot, ref.summary, {}});
                    }
                    auto &roots = plan.followers[*it].origins;
                    if (roots.isEmpty() || roots.last() != origin)
                        roots.append(origin);
                    if (ref.ownerKind == ProjectOwnerKind::DataPoint && !visited.contains(ref.ownerKey)) {
                        visited.insert(ref.ownerKey);
                        pending.append(ref.ownerKey);
                    }
                }
            }
        }
    }
    return plan;
}

bool applyRouteMigration(Project &candidate, const RouteMigrationPlan &plan, QString *error)
{
    if (error)
        error->clear();
    const auto reject = [&](const QString &reason) {
        if (error)
            *error = reason;
        return false;
    };
    if (plan.changes.isEmpty())
        return true;
    ChangesByOwner points, widgets;
    for (const auto &change : plan.changes) {
        if (!change.problem.isEmpty())
            return reject(change.problem);
        auto &byOwner = change.kind == RouteUseKind::DevicePoint ? points : widgets;
        auto &entries = byOwner[change.owner];
        if (std::any_of(entries.cbegin(), entries.cend(), [&](const RouteChange *other) {
                return other->kind == change.kind && other->curve == change.curve;
            }))
            return reject(tr("迁移对象重复：%1").arg(change.owner));
        entries.append(&change);
    }
    RouteLookup target(candidate);
    QSet<const RouteChange *> verified;
    for (const auto &use : routeUses(candidate)) {
        const auto &byOwner = use.kind == RouteUseKind::DevicePoint ? points : widgets;
        for (const auto *change : byOwner.value(use.owner)) {
            if (change->kind != use.kind || change->curve != use.curve)
                continue;
            if (verified.contains(change))
                return reject(tr("迁移对象重复：%1").arg(change->owner));
            if (!(change->before == use.route))
                return reject(tr("原路由已变化，请重新预览"));
            const auto problem = target.targetProblem(use, change->after);
            if (!problem.isEmpty())
                return reject(problem);
            verified.insert(change);
        }
    }
    if (verified.size() != plan.changes.size())
        return reject(tr("迁移对象已变化，请重新预览"));
    if (!points.isEmpty()) {
        auto rows = candidate.logic.value("points").toArray();
        for (auto entry : rows) {
            auto point = entry.toObject();
            const auto changes = points.value(point.value("name").toString());
            if (!changes.isEmpty()) {
                writeRoute(point, *changes.first());
                entry = point;
            }
        }
        candidate.logic.insert("points", rows);
    }
    if (!widgets.isEmpty())
        candidate.widgets = applyWidgets(candidate.widgets, widgets);
    return true;
}

} // namespace fhmi
