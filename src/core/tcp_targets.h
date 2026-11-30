#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>

namespace fhmi {

struct TcpTarget
{
    QString name;
    QString host;
    int port;

    QString endpoint() const;
    bool operator==(const TcpTarget &other) const
    {
        return name == other.name && host == other.host && port == other.port;
    }
};

QList<TcpTarget> parseTcpTargets(const QJsonValue &value, QString *error = nullptr);
QString normalizeTcpTargets(QList<TcpTarget> &targets);
QList<TcpTarget> clientTcpTargets(const QJsonObject &properties);

} // namespace fhmi
