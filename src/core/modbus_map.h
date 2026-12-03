#pragma once

#include "core/data_source.h"

#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QStringList>

#include <optional>

namespace fhmi {

class Project;

enum class ModbusAccess
{
    ReadOnly,
    ReadWrite,
    WriteOnly
};

struct ModbusMapDevice
{
    QString name, vendor;
    int defaultSlave = 1;
    QString defaultRegOrder = QStringLiteral("大端(AB CD)"); // i18n: value
    int defaultPollMs = 0;
    int maxGapRegisters = 8;
};

struct ModbusMapPoint
{
    QString key, name, group;
    QString area = QStringLiteral("hr");
    int address = 0, bit = -1;
    QString dataType = QStringLiteral("uint16"), regOrder;
    ModbusAccess access = ModbusAccess::ReadOnly;
    int writeFunction = 0;
    double scale = 1, offset = 0;
    int decimals = -1;
    QString unit, enumTable;
    int pollMs = 0;
    std::optional<double> defaultValue, min, max;
    QString description;
};

struct ModbusMapIssue
{
    qsizetype pointIndex; // -1 for device or map fields
    QString field, message;
};

struct ModbusMap
{
    ModbusMapDevice device;
    QList<ModbusMapPoint> points;
    QHash<QString, QString> enums;

    QList<ModbusMapIssue> diagnose() const;
    bool validate(QString *error = nullptr) const;
    QJsonObject toJson() const;
    static std::optional<ModbusMap> fromJson(const QJsonObject &json, QString *error = nullptr);
    static std::optional<ModbusMap> load(const QString &path, QString *error = nullptr);
    bool save(const QString &path, QString *error = nullptr) const;

    QByteArray toCsv() const;
    bool saveCsv(const QString &path, QString *error = nullptr) const;
};

QString modbusMapRegOrder(QStringView text);   // FluentHMI binding label, empty when unknown
QString modbusMapOrderCode(QStringView order); // compact file representation
QString modbusAccessCode(ModbusAccess access);
std::optional<ModbusAccess> parseModbusAccess(QStringView text);

enum class ModbusAddressBase
{
    Auto,
    ZeroBased,
    OneBased,
    Modicon
};
enum class ModbusScaleMode
{
    Multiply,
    Divide
};

struct ModbusMapAddress
{
    QString area;
    int address, bit;
    QString preview() const;
};
std::optional<ModbusMapAddress> parseModbusMapAddress(QString text, QString area = {},
                                                      ModbusAddressBase base = ModbusAddressBase::Auto);

struct ModbusTableOptions
{
    ModbusAddressBase addressBase = ModbusAddressBase::Auto;
    ModbusScaleMode scaleMode = ModbusScaleMode::Multiply;
    // Keys are the point's JSON field names ("enum" for inline definitions). -1 disables a column.
    QHash<QString, int> columns;
    // Zero-based first data row. With an override, a headerless table can start at row 0.
    std::optional<qsizetype> firstDataRow;
};

namespace ModbusTable {
std::optional<ModbusMap> fromRows(const QList<QStringList> &rows, const ModbusTableOptions &options = {},
                                  QString *error = nullptr);
std::optional<ModbusMap> parse(const QByteArray &bytes, const ModbusTableOptions &options = {},
                               QString *error = nullptr);
std::optional<ModbusMap> load(const QString &path, const ModbusTableOptions &options = {}, QString *error = nullptr,
                              qsizetype sheetIndex = 0);
} // namespace ModbusTable

enum class ModbusSyncAction
{
    Create,
    Update,
    SkipUnchanged
};

struct ModbusPointChange
{
    ModbusSyncAction action;
    QString key;
    qsizetype projectIndex; // -1 for a new point
    QJsonObject point;      // includes the preserved project name and any unrelated fields
};

struct ModbusPointSyncPlan
{
    QList<ModbusPointChange> changes;
    QJsonObject enumUpdates;
};
std::optional<ModbusPointSyncPlan> planModbusPointSync(const Project &project, const ModbusMap &map,
                                                       const DataRoute &route, QString *error = nullptr);
bool applyModbusPointSync(Project &project, const ModbusMap &map, const DataRoute &route, QString *error = nullptr);
std::optional<ModbusMap> extractModbusMapFromProject(const Project &project, const DataRoute &route,
                                                     QString *error = nullptr);
} // namespace fhmi
