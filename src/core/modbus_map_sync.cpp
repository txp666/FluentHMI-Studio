#include "core/binding.h"
#include "core/modbus_map.h"
#include "core/project.h"
#include "core/project_logic.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QSet>

#include <utility>

namespace fhmi {
namespace {
QString tr(const char *text) { return QCoreApplication::translate("fhmi", text); }

QString bindingArea(const QString &prefix)
{
    for (const auto &area : ModbusArea::options())
        if (ModbusArea::prefix(area) == prefix)
            return area;
    return {};
}

QString location(const QString &area, int address, int bit)
{
    return area + QString::number(address) + u'.' + QString::number(bit);
}

bool onRoute(const QJsonObject &point, const QJsonObject &binding, const DataRoute &route)
{
    return isDeviceDataPoint(point) && binding.value("parseMode").toString() == ParseMode::Modbus &&
           binding.value("sourceCardId").toString() == route.connectionId &&
           binding.value("sourceEndpoint").toString() == route.endpoint;
}

QJsonObject mergedPoint(QJsonObject point, const QString &name, const ModbusMapPoint &p, const ModbusMapDevice &device,
                        const DataRoute &route)
{
    auto binding = point.value("binding").toObject();
    const QJsonValue absent(QJsonValue::Undefined);
    binding.insert("parseMode", ParseMode::Modbus);
    binding.insert("sourceCardId", route.connectionId);
    binding.insert("sourceEndpoint", route.endpoint.isEmpty() ? absent : QJsonValue(route.endpoint));
    p.applyToBinding(binding, device);
    point.insert("binding", binding);
    point.insert("name", name);
    point.insert("group", p.group.isEmpty() ? absent : QJsonValue(p.group));
    point.insert("unit", p.unit.isEmpty() ? absent : QJsonValue(p.unit));
    point.insert("enumTable", p.enumTable.isEmpty() ? absent : QJsonValue(p.enumTable));
    point.insert("description", p.description.isEmpty() ? absent : QJsonValue(p.description));
    point.insert("decimals", p.decimals < 0 ? absent : QJsonValue(p.decimals));
    point.insert("defaultValue", p.defaultValue ? QJsonValue(*p.defaultValue) : absent);
    point.insert("min", p.min ? QJsonValue(*p.min) : absent);
    point.insert("max", p.max ? QJsonValue(*p.max) : absent);
    return point;
}

struct Index
{
    QHash<QString, qsizetype> rows;
    void add(const QString &key, qsizetype row)
    {
        if (!key.isEmpty())
            rows.insert(key, rows.contains(key) ? -2 : row);
    }
};
} // namespace

void ModbusMapPoint::applyToBinding(QJsonObject &binding, const ModbusMapDevice &device) const
{
    const QJsonValue absent(QJsonValue::Undefined);
    binding.insert("mbMapKey", key);
    binding.insert("mbArea", bindingArea(area));
    binding.insert("mbRegIndex", address);
    binding.insert("mbBit", bit);
    binding.insert("mbDataType", dataType == u"bool" ? QStringLiteral("uint16") : dataType);
    binding.insert("mbRegOrder", effectiveRegOrder(device));
    binding.insert("mbSlaveFilter", device.defaultSlave);
    binding.insert("mbPeriod", pollMs ? pollMs : device.defaultPollMs);
    binding.insert("mbAccess", modbusAccessCode(access));
    binding.insert("mbWriteFunc", writeFunction ? QJsonValue(writeFunction) : absent);
    binding.insert("mbScale", scale == 1 ? absent : QJsonValue(scale));
    binding.insert("mbOffset", offset == 0 ? absent : QJsonValue(offset));
}

int modbusRouteDefaultSlave(const Project &project, const DataRoute &route)
{
    int slave = 1;
    visitWidgets(project.widgets, [&](const QJsonObject &card) {
        if (card.value("id").toString() != route.connectionId)
            return true;
        slave = card.value("properties").toObject().value("modbusSlave").toInt(1);
        return false;
    });
    return slave;
}

int modbusPointSlave(const QJsonObject &binding, int routeDefault)
{
    const int filter = binding.value("mbSlaveFilter").toInt(-1);
    return filter == -1 ? routeDefault : filter;
}

std::optional<ModbusPointSyncPlan> planModbusPointSync(const Project &project, const ModbusMap &map,
                                                       const DataRoute &route, QString *error,
                                                       QList<ModbusMapIssue> *rowIssues)
{
    QSet<qsizetype> invalid;
    if (rowIssues) {
        *rowIssues = map.diagnose(*rowIssues);
        for (const auto &issue : std::as_const(*rowIssues)) {
            if (issue.pointIndex < 0 || issue.pointIndex >= map.points.size()) {
                if (error)
                    *error = issue.message;
                return {};
            }
            invalid.insert(issue.pointIndex);
        }
    } else if (!map.validate(error))
        return {};
    const int routeSlave = modbusRouteDefaultSlave(project, route);
    const auto existing = project.logic.value("points").toArray();
    QSet<QString> names;
    Index byKey, byName, byAddress;
    for (qsizetype i = 0; i < existing.size(); ++i) {
        const auto point = existing[i].toObject();
        const auto name = point.value("name").toString();
        names.insert(name.trimmed());
        const auto b = point.value("binding").toObject();
        if (!onRoute(point, b, route) || modbusPointSlave(b, routeSlave) != map.device.defaultSlave)
            continue;
        byKey.add(b.value("mbMapKey").toString(), i);
        byName.add(name.trimmed(), i);
        const auto area = ModbusArea::prefix(b.value("mbArea").toString(ModbusArea::HoldingRegisters));
        byAddress.add(location(area, b.value("mbRegIndex").toInt(), b.value("mbBit").toInt(-1)), i);
    }
    // Reserve every stable key before trying names, and all names before trying wire addresses.
    // Otherwise a row appearing earlier in a revised vendor file could steal a later point's identity.
    QList<qsizetype> matched(map.points.size(), -1);
    QSet<qsizetype> claimed;
    const auto match = [&](const Index &index, auto keyFor) {
        for (qsizetype i = 0; i < map.points.size(); ++i) {
            if (matched[i] >= 0 || invalid.contains(i))
                continue;
            const auto key = keyFor(map.points[i]);
            const auto j = index.rows.value(key, -1);
            if (j == -2) {
                const auto problem = tr("多个工程数据点匹配 %1").arg(key);
                if (rowIssues) {
                    rowIssues->append({i, "binding", problem});
                    invalid.insert(i);
                    continue;
                }
                if (error)
                    *error = problem;
                return false;
            }
            if (j >= 0 && !claimed.contains(j)) {
                claimed.insert(j);
                matched[i] = j;
            }
        }
        return true;
    };
    if (!match(byKey, [](const auto &p) { return p.key; }))
        return {};
    // A rejected row still owns its existing stable identity. A weaker address or name
    // match on another row must not redirect the project's bindings to a different point.
    for (const auto i : std::as_const(invalid)) {
        const auto j = byKey.rows.value(map.points.at(i).key, -1);
        if (j >= 0)
            claimed.insert(j);
    }
    if (!match(byName, [](const auto &p) { return p.name.trimmed(); }) ||
        !match(byAddress, [](const auto &p) { return location(p.area, p.address, p.bit); }))
        return {};

    ModbusPointSyncPlan plan;
    for (auto it = map.enums.begin(); it != map.enums.end(); ++it)
        if (project.enumTables.value(it.key()) != QJsonValue(it.value()))
            plan.enumUpdates.insert(it.key(), it.value());
    for (qsizetype i = 0; i < map.points.size(); ++i) {
        const auto &p = map.points[i];
        if (invalid.contains(i)) {
            plan.changes.append({ModbusSyncAction::Invalid, p.key, -1, {}});
            continue;
        }
        const auto j = matched[i];
        const auto original = j >= 0 ? existing[j].toObject() : QJsonObject();
        QString name = original.value("name").toString(p.name);
        if (j < 0) {
            for (int suffix = 2; names.contains(name.trimmed()); ++suffix)
                name = p.name.trimmed() + u'_' + QString::number(suffix);
            names.insert(name.trimmed());
        }
        const auto point = mergedPoint(original, name, p, map.device, route);
        const bool enumChanged = plan.enumUpdates.contains(p.enumTable);
        const auto action = j < 0 ? ModbusSyncAction::Create
                            : point != original || enumChanged ? ModbusSyncAction::Update
                                                               : ModbusSyncAction::SkipUnchanged;
        plan.changes.append({action, p.key, j, point});
    }
    return plan;
}

bool applyModbusPointSync(Project &project, const ModbusMap &map, const DataRoute &route, QString *error)
{
    const auto plan = planModbusPointSync(project, map, route, error);
    if (!plan)
        return false;
    const auto before = project.logic.value("points").toArray();
    auto points = before;
    for (const auto &change : plan->changes) {
        if (change.action == ModbusSyncAction::Create)
            points.append(change.point);
        else if (change.action == ModbusSyncAction::Update)
            points.replace(change.projectIndex, change.point);
    }
    if (points != before)
        project.logic.insert("points", points);
    for (auto it = plan->enumUpdates.begin(); it != plan->enumUpdates.end(); ++it)
        project.enumTables.insert(it.key(), it.value());
    return true;
}

std::optional<ModbusMap> extractModbusMapFromProject(const Project &project, const DataRoute &route, QString *error,
                                                     std::optional<int> slaveFilter)
{
    ModbusMap map;
    const int routeSlave = modbusRouteDefaultSlave(project, route);
    const auto points = project.logic.value("points").toArray();
    for (const auto &value : points) {
        const auto point = value.toObject();
        const auto b = point.value("binding").toObject();
        if (!onRoute(point, b, route))
            continue;
        const int slave = modbusPointSlave(b, routeSlave);
        if (slaveFilter && slave != *slaveFilter)
            continue;
        ModbusMapPoint p;
        p.name = point.value("name").toString();
        p.key = b.value("mbMapKey").toString();
        if (p.key.isEmpty())
            p.key = p.name;
        p.group = point.value("group").toString();
        p.area = ModbusArea::prefix(b.value("mbArea").toString(ModbusArea::HoldingRegisters));
        p.address = b.value("mbRegIndex").toInt();
        p.bit = b.value("mbBit").toInt(-1);
        const bool discrete = p.area == u"di" || p.area == u"co";
        p.dataType = discrete || p.bit >= 0 ? QStringLiteral("bool") : b.value("mbDataType").toString(p.dataType);
        p.regOrder = b.value("mbRegOrder").toString(ModbusMapDevice{}.defaultRegOrder);
        if (map.points.isEmpty()) {
            map.device.defaultSlave = slave;
            map.device.defaultRegOrder = p.regOrder;
        } else if (slave != map.device.defaultSlave) {
            if (error)
                *error = tr("同一点表只能包含一个从站地址");
            return {};
        }
        if (p.regOrder == map.device.defaultRegOrder)
            p.regOrder.clear();
        const auto fallback = p.area == u"hr" || p.area == u"co" ? ModbusAccess::ReadWrite : ModbusAccess::ReadOnly;
        p.access = parseModbusAccess(b.value("mbAccess").toString()).value_or(fallback);
        p.writeFunction = b.value("mbWriteFunc").toInt();
        p.scale = b.value("mbScale").toDouble(1);
        p.offset = b.value("mbOffset").toDouble();
        p.pollMs = b.value("mbPeriod").toInt();
        p.decimals = point.value("decimals").toInt(-1);
        p.unit = point.value("unit").toString();
        p.description = point.value("description").toString();
        p.enumTable = point.value("enumTable").toString();
        if (!p.enumTable.isEmpty() && project.enumTables.contains(p.enumTable))
            map.enums.insert(p.enumTable, project.enumTables.value(p.enumTable).toString());
        for (const auto &[key, dest] : {std::pair{"defaultValue", &p.defaultValue}, {"min", &p.min}, {"max", &p.max}})
            if (point.value(QLatin1String(key)).isDouble())
                *dest = point.value(QLatin1String(key)).toDouble();
        map.points.append(std::move(p));
    }
    return map.validate(error) ? std::optional(std::move(map)) : std::nullopt;
}
} // namespace fhmi
