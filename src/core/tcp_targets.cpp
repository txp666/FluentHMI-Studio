#include "core/tcp_targets.h"

#include "core/data_source.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QSet>
#include <QtCore/QUrl>

namespace fhmi {

namespace {

QString targetAddressProblem(qsizetype row)
{
    return QCoreApplication::translate("fhmi", "第 %1 行需要有效的主机名或 IP 地址及 1–65535 的端口").arg(row + 1);
}

} // namespace

QString TcpTarget::endpoint() const { return networkEndpoint(host, quint16(port)); }

QString normalizeTcpTargets(QList<TcpTarget> &targets)
{
    QSet<QString> endpoints;
    for (qsizetype row = 0; row < targets.size(); ++row) {
        auto &target = targets[row];
        QUrl url;
        url.setHost(target.host.trimmed(), QUrl::StrictMode);
        if (!url.isValid() || url.host().isEmpty() || target.port < 1 || target.port > 65535)
            return targetAddressProblem(row);
        target.host = url.host();
        target.modbusMapFile = target.modbusMapFile.trimmed();
        const auto endpoint = target.endpoint();
        if (endpoints.contains(endpoint))
            return QCoreApplication::translate("fhmi", "重复的 TCP 目标地址 %1").arg(endpoint);
        endpoints.insert(endpoint);
    }
    return {};
}

QList<TcpTarget> parseTcpTargets(const QJsonValue &value, QString *error)
{
    const auto fail = [error](const QString &problem) {
        if (error)
            *error = problem;
        return QList<TcpTarget>();
    };
    if (value.isUndefined())
        return {};
    if (!value.isArray())
        return fail(QCoreApplication::translate("fhmi", "TCP 目标设备必须是列表"));

    QList<TcpTarget> targets;
    for (const auto &item : value.toArray()) {
        const auto row = item.toObject();
        const auto name = row.value(QStringLiteral("name"));
        const auto map = row.value(QStringLiteral("modbusMapFile"));
        if (!map.isUndefined() && !map.isString())
            return fail(QCoreApplication::translate("fhmi", "第 %1 行的 %2 无效")
                            .arg(targets.size() + 1).arg(QStringLiteral("modbusMapFile")));
        if (!name.isUndefined() && !name.isString())
            return fail(targetAddressProblem(targets.size()));
        targets.append(TcpTarget{name.toString().trimmed(), row.value(QStringLiteral("host")).toString(),
                                 row.value(QStringLiteral("port")).toInt(), map.toString()});
    }
    if (const auto problem = normalizeTcpTargets(targets); !problem.isEmpty())
        return fail(problem);
    return targets;
}

QList<TcpTarget> clientTcpTargets(const QJsonObject &properties)
{
    if (properties.value(QStringLiteral("defaultMode")).toString() == QStringLiteral("服务端")) // i18n: value
        return {};
    return parseTcpTargets(properties.value(QStringLiteral("tcpTargets")));
}

QString effectiveTcpTargetMap(const QJsonObject &properties, const TcpTarget &target)
{
    return target.modbusMapFile.isEmpty() ? properties.value("modbusMapFile").toString().trimmed() : target.modbusMapFile;
}

QString modbusMapFileForEndpoint(const QJsonObject &properties, const QString &endpoint)
{
    if (!endpoint.isEmpty()) {
        const auto targets = clientTcpTargets(properties);
        for (const auto &target : targets)
            if (target.endpoint() == endpoint)
                return effectiveTcpTargetMap(properties, target);
        if (!targets.isEmpty())
            return {};
    }
    return properties.value("modbusMapFile").toString().trimmed();
}

} // namespace fhmi
