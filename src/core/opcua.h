#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaType>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QUuid>
#include <QtCore/QVariant>

#include <optional>

namespace fhmi::OpcUa {

struct NodeId
{
    enum class IdType
    {
        Numeric,
        String,
        Guid,
        ByteString,
    };

    quint16 ns = 0;
    IdType idType = IdType::Numeric;
    quint32 numericId = 0;
    QString stringId;
    QUuid guidId;
    QByteArray byteStringId;
    QString canonical;

    bool operator==(const NodeId &other) const { return canonical == other.canonical; }
};

struct Config
{
    QString endpointUrl = QStringLiteral("opc.tcp://127.0.0.1:4840");
    QString securityPolicy = QStringLiteral("None");
    QString securityMode = QStringLiteral("None");
    QString authMode = QStringLiteral("Anonymous");
    QString username;
    QString password; // Runtime-only / in-memory credential; never persisted to .uidp by the designer.
    bool trustAnyServerCertificate = false;
    int publishingIntervalMs = 250;
    int samplingIntervalMs = 250;
    int timeoutMs = 3000;
    int reconnectIntervalMs = 2000;
    bool autoConnect = false;
    bool autoReconnect = true;
};

struct Point
{
    NodeId nodeId;
    QString dataType = QStringLiteral("Auto");
    int samplingMs = 0; // 0 inherits card samplingIntervalMs
    QString access = QStringLiteral("RW");

    bool isWritable() const { return access != QLatin1String("R"); }
    QString key() const
    {
        return nodeId.canonical + QLatin1Char('|') + dataType + QLatin1Char('|') + QString::number(samplingMs);
    }
    bool operator==(const Point &other) const
    {
        return nodeId == other.nodeId && dataType == other.dataType && samplingMs == other.samplingMs &&
               access == other.access;
    }
};

struct Need
{
    QString sourceCardId;
    Point point;
};

struct Command
{
    QString targetId;
    Point point;
    QVariant value;
};

struct Sample
{
    QString sourceCardId;
    QString nodeId;
    QString dataType;
    QVariant value;
    QString quality = QStringLiteral("good");
    quint32 statusCode = 0;
    QDateTime timestamp;
    quint64 sessionGeneration = 0;
};

struct BrowseNode
{
    QString nodeId;
    QString browseName;
    QString displayName;
    QString nodeClass; // "Object", "Variable", "View", ...
    QString dataType;
    bool writable = false;
    bool hasChildren = false;
    QVariant value;
};

QStringList dataTypes();
QStringList securityPolicies();
QStringList securityModes();
QStringList authModes();
QStringList accessModes();
int integerBitWidth(QStringView dataType);

bool parseNodeId(const QString &raw, NodeId *out, QString *error = nullptr);
bool parseValueForType(const QVariant &raw, const QString &dataType, QVariant *out, QString *error = nullptr);

std::optional<Config> config(const QJsonObject &properties, QString *error = nullptr);
std::optional<Point> point(const QJsonObject &object, QString *error = nullptr);
QJsonObject pointJson(const Point &point);
QString writeValueProblem(const QJsonObject &properties, const QString &dataType, QStringView widgetType);

bool usesOpcUa(const QJsonArray &widgets, const QJsonObject &logic = {});
bool validateWidgets(const QJsonArray &widgets, QString *error = nullptr, bool allowExternalReferences = false);

} // namespace fhmi::OpcUa

Q_DECLARE_METATYPE(fhmi::OpcUa::Sample)
Q_DECLARE_METATYPE(fhmi::OpcUa::BrowseNode)
