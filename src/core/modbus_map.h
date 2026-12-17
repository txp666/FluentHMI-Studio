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

    int registerCount() const;
    QString effectiveRegOrder(const ModbusMapDevice &device) const;
    void applyToBinding(QJsonObject &binding, const ModbusMapDevice &device) const;
};

struct ModbusMapIssue
{
    qsizetype pointIndex; // -1 for device or map fields
    QString field, message;
    // A valid mbmap register with no equivalent here, as opposed to a malformed file.
    bool unsupported = false;
};

struct ModbusMap
{
    ModbusMapDevice device;
    QList<ModbusMapPoint> points;
    QHash<QString, QString> enums;

    // Rows with decoding errors cannot claim a key, name, or register in the preview.
    QList<ModbusMapIssue> diagnose(const QList<ModbusMapIssue> &decodingIssues = {}) const;
    bool validate(QString *error = nullptr) const;
    QJsonObject toJson() const;
    // For an interactive preview, collect row decoding errors and retain the rows for diagnose().
    // Without decodingIssues, loading requires a valid map.
    static std::optional<ModbusMap> fromJson(const QJsonObject &json, QString *error = nullptr,
                                             QList<ModbusMapIssue> *decodingIssues = nullptr);
    // An mbmap register map, version 2 (https://github.com/nobrega8/mbmap-library, SPEC.md). fromJson hands a
    // document with an "mbmap" key here. A register that has no equivalent in this model is reported in
    // decodingIssues, or left out when decodingIssues is null.
    static std::optional<ModbusMap> fromMbmap(const QJsonObject &json, QString *error = nullptr,
                                              QList<ModbusMapIssue> *decodingIssues = nullptr);
    static std::optional<ModbusMap> load(const QString &path, QString *error = nullptr,
                                         QList<ModbusMapIssue> *decodingIssues = nullptr);
    static std::optional<ModbusMap> loadAttachment(const QString &baseDir, const QString &file);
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
    QString defaultRegOrder; // Empty respects device metadata in the table.
};

namespace ModbusTable {
QList<QStringList> readRows(const QByteArray &bytes);
qsizetype headerRow(const QList<QStringList> &rows); // -1 if automatic detection found no header
std::optional<ModbusMap> fromRows(const QList<QStringList> &rows, const ModbusTableOptions &options = {},
                                  QString *error = nullptr, QList<ModbusMapIssue> *decodingIssues = nullptr);
std::optional<ModbusMap> parse(const QByteArray &bytes, const ModbusTableOptions &options = {},
                               QString *error = nullptr);
std::optional<ModbusMap> load(const QString &path, const ModbusTableOptions &options = {}, QString *error = nullptr,
                              qsizetype sheetIndex = 0);
} // namespace ModbusTable

enum class ModbusSyncAction
{
    Create,
    Update,
    SkipUnchanged,
    Invalid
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
// In preview mode, seed rowIssues with decoding errors. Validation and matching append diagnostics,
// and Invalid entries retain the same row indices as the source. Map-wide errors still stop planning.
std::optional<ModbusPointSyncPlan> planModbusPointSync(const Project &project, const ModbusMap &map,
                                                       const DataRoute &route, QString *error = nullptr,
                                                       QList<ModbusMapIssue> *rowIssues = nullptr);
bool applyModbusPointSync(Project &project, const ModbusMap &map, const DataRoute &route, QString *error = nullptr);
int modbusRouteDefaultSlave(const Project &project, const DataRoute &route);
int modbusPointSlave(const QJsonObject &binding, int routeDefault);
std::optional<ModbusMap> extractModbusMapFromProject(const Project &project, const DataRoute &route,
                                                     QString *error = nullptr, std::optional<int> slave = std::nullopt);
} // namespace fhmi
