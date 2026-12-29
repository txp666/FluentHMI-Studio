#pragma once

#include <QtCore/QDateTime>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaType>
#include <QtCore/QString>
#include <QtCore/QStringView>
#include <QtCore/QVariant>

namespace fhmi {

QString pointSessionMatchKey(QStringView protocolId, QStringView sourceCardId, QStringView address,
                             QStringView dataType);

struct PointNeed
{
    QString protocolId;
    QString sourceCardId;
    QString address;
    QString dataType;
    int periodMs = 0;
    QJsonObject extra;

    QString matchKey() const;
    bool operator==(const PointNeed &other) const;
    bool operator!=(const PointNeed &other) const { return !(*this == other); }
};

struct PointWriteCommand
{
    QString protocolId;
    QString targetId;
    QString address;
    QString dataType;
    QVariant value;
    QJsonObject extra;

    bool operator==(const PointWriteCommand &other) const;
    bool operator!=(const PointWriteCommand &other) const { return !(*this == other); }
};

struct PointSample
{
    QString protocolId;
    QString sourceCardId;
    QString address;
    QString dataType;
    QVariant value;
    QString quality = QStringLiteral("good");
    QString detail;
    QDateTime timestamp;
    quint64 sessionGeneration = 0;

    QString matchKey() const;
};

struct PointReadTelemetry
{
    QString protocolId;
    QString connectionId;
    QString endpoint;
    QString blockKey;
    int configuredPeriodMs = 0;
    qint64 rttMs = 0;
    bool ok = false;
    QString error;
};

} // namespace fhmi

Q_DECLARE_METATYPE(fhmi::PointNeed)
Q_DECLARE_METATYPE(fhmi::PointWriteCommand)
Q_DECLARE_METATYPE(fhmi::PointSample)
Q_DECLARE_METATYPE(fhmi::PointReadTelemetry)
