#include "core/modbus_map.h"
#include "core/command_encoder.h"
#include "core/value_text.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QDir>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>

#include <cmath>
#include <algorithm>
#include <limits>
#include <tuple>
#include <utility>

namespace fhmi {
namespace {
constexpr auto Schema = "fluenthmi.modbus-map/v1";
QString tr(const char *text) { return QCoreApplication::translate("fhmi", text); }

QJsonObject pointJson(const ModbusMapPoint &p)
{
    QJsonObject obj{{"key", p.key},
                    {"name", p.name},
                    {"group", p.group},
                    {"area", p.area},
                    {"address", p.address},
                    {"bit", p.bit},
                    {"dataType", p.dataType},
                    {"regOrder", modbusMapOrderCode(p.regOrder)},
                    {"access", modbusAccessCode(p.access)},
                    {"writeFunction", p.writeFunction},
                    {"scale", p.scale},
                    {"offset", p.offset},
                    {"decimals", p.decimals},
                    {"unit", p.unit},
                    {"enumTable", p.enumTable},
                    {"pollMs", p.pollMs},
                    {"description", p.description}};
    if (p.defaultValue)
        obj.insert("defaultValue", *p.defaultValue);
    if (p.min)
        obj.insert("min", *p.min);
    if (p.max)
        obj.insert("max", *p.max);
    return obj;
}

bool validFields(const QJsonObject &obj, const QJsonObject &defaults, QString *error)
{
    for (auto it = defaults.begin(); it != defaults.end(); ++it) {
        const auto v = obj.value(it.key());
        if (!v.isUndefined() && v.type() != it.value().type()) {
            if (error)
                *error = tr("点表字段 %1 的类型无效").arg(it.key());
            return false;
        }
    }
    return true;
}

int integer(const QJsonObject &obj, const char *key, int fallback)
{
    const auto value = obj.value(QLatin1String(key));
    return value.isUndefined() ? fallback : value.toInt(std::numeric_limits<int>::min());
}

// mbmap names the areas and the byte and word order differently from the point table.
QString mbmapArea(const QString &area)
{
    if (area == u"coil")
        return QStringLiteral("co");
    if (area == u"discrete")
        return QStringLiteral("di");
    if (area == u"input")
        return QStringLiteral("ir");
    if (area == u"holding")
        return QStringLiteral("hr");
    return {};
}

// The same permutations as registerOrderTable(): little words reverse the registers, little bytes swap each one.
QString mbmapOrder(bool littleBytes, bool littleWords)
{
    const auto code = littleBytes ? (littleWords ? u"DC BA" : u"BA DC") : (littleWords ? u"CD AB" : u"AB CD");
    return modbusMapRegOrder(code);
}

bool mbmapLittle(const QJsonObject &obj, const char *key, bool fallback)
{
    const auto value = obj.value(QLatin1String(key));
    return value.isString() ? value.toString() == u"little" : fallback;
}

QString mbmapKey(const QString &name)
{
    static const QRegularExpression other(QStringLiteral("[^\\p{L}\\p{N}]+"), QRegularExpression::UseUnicodePropertiesOption);
    auto key = name.toLower();
    key.replace(other, QStringLiteral("_"));
    while (key.startsWith(u'_'))
        key.remove(0, 1);
    while (key.endsWith(u'_'))
        key.chop(1);
    return key.isEmpty() ? QStringLiteral("point") : key;
}

// An integer written as a JSON number or as a decimal or 0x string (SPEC §2.1).
std::optional<qint64> mbmapInteger(const QJsonValue &value)
{
    if (value.isDouble()) {
        const double number = value.toDouble();
        if (!std::isfinite(number) || std::trunc(number) != number || std::abs(number) > 9007199254740992.0)
            return {};
        return qint64(number);
    }
    if (!value.isString())
        return {};
    static const QRegularExpression pattern(QStringLiteral("^(?:(-?[0-9]+)|0[xX]([0-9a-fA-F]{1,15}))$"));
    const auto match = pattern.match(value.toString().trimmed());
    if (!match.hasMatch())
        return {};
    bool ok = false;
    const auto result = match.hasCaptured(1) ? match.captured(1).toLongLong(&ok, 10)
                                             : match.captured(2).toLongLong(&ok, 16);
    return ok ? std::optional(result) : std::nullopt;
}

// The key of an mbmap translation table as the canonical decimal integer the enum format uses, or nothing when it is
// not an integer (SPEC §2.1). Unsigned 64-bit keys above INT64_MAX are kept.
std::optional<QString> mbmapEnumKey(const QString &key)
{
    static const QRegularExpression pattern(QStringLiteral("^(?:(-?[0-9]+)|0[xX]([0-9a-fA-F]{1,16}))$"));
    const auto match = pattern.match(key.trimmed());
    if (!match.hasMatch())
        return {};
    bool ok = false;
    if (match.hasCaptured(2)) {
        const auto value = match.captured(2).toULongLong(&ok, 16);
        return ok ? std::optional(QString::number(value)) : std::nullopt;
    }
    const auto text = match.captured(1);
    if (text.startsWith(u'-')) {
        const auto value = text.toLongLong(&ok, 10);
        return ok ? std::optional(QString::number(value)) : std::nullopt;
    }
    const auto value = text.toULongLong(&ok, 10);
    return ok ? std::optional(QString::number(value)) : std::nullopt;
}

// An mbmap translation table as "value=label" lines with canonical decimal values. A table that is empty, has a
// key that is not an integer, two keys for one value, or a label that is not text is malformed. A label with "|"
// or a line break is valid in mbmap but has no equivalent in the enum format.
struct MbmapEnum
{
    QString text, problem;
    bool unsupported = false;
};

MbmapEnum mbmapEnum(const QJsonObject &table)
{
    const auto malformed = [] {
        return MbmapEnum{{}, tr("mbmap 枚举表为空、键不是整数或重复，或标签不是文字"), false};
    };
    if (table.isEmpty())
        return malformed();
    QStringList lines;
    QSet<QString> seen;
    bool unsupported = false;
    for (auto it = table.begin(); it != table.end(); ++it) {
        const auto key = mbmapEnumKey(it.key());
        if (!key || !it.value().isString() || it.value().toString().trimmed().isEmpty() || seen.contains(*key))
            return malformed();
        seen.insert(*key);
        const auto label = it.value().toString();
        if (label.contains(u'|') || label.contains(u'\n') || label.contains(u'\r'))
            unsupported = true;
        lines.append(*key + u'=' + label);
    }
    if (unsupported)
        return {{}, tr("mbmap 枚举表无法表示：标签含有 | 或换行"), true};
    return {lines.join(u'\n'), {}, false};
}

bool writeFile(const QString &path, const QByteArray &bytes, QString *error)
{
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit())
        return true;
    if (error)
        *error = file.errorString();
    return false;
}
} // namespace

int ModbusMapPoint::registerCount() const
{
    return dataType == u"bool" ? 1 : CommandEncoder::registerCount(dataType);
}

QString ModbusMapPoint::effectiveRegOrder(const ModbusMapDevice &device) const
{
    return modbusMapRegOrder(regOrder.isEmpty() ? device.defaultRegOrder : regOrder);
}

std::optional<ModbusMap> ModbusMap::loadAttachment(const QString &baseDir, const QString &file)
{
    const auto path = file.trimmed();
    return path.isEmpty() ? std::nullopt : load(QDir(baseDir).absoluteFilePath(path));
}

QString modbusMapRegOrder(QStringView text)
{
    const QString upper = text.trimmed().toString().toUpper();
    static const QStringList orders = CommandEncoder::registerOrders();
    if (upper.isEmpty())
        return {};
    if (upper == u"BE")
        return orders[0];
    if (upper == u"LE")
        return orders[1];
    for (const auto &order : orders) {
        const auto open = order.indexOf(u'(');
        const QStringView label(order);
        if (upper == order || upper == label.first(open) || upper == label.sliced(open + 1).chopped(1))
            return order;
    }
    return {};
}

QString modbusMapOrderCode(QStringView order)
{
    const QString label = modbusMapRegOrder(order);
    return label.isEmpty() ? QString() : label.mid(label.indexOf(u'(') + 1).chopped(1);
}

QString modbusAccessCode(ModbusAccess access)
{
    switch (access) {
    case ModbusAccess::ReadOnly:
        return QStringLiteral("R");
    case ModbusAccess::ReadWrite:
        return QStringLiteral("RW");
    case ModbusAccess::WriteOnly:
        return QStringLiteral("W");
    }
    return {};
}

std::optional<ModbusAccess> parseModbusAccess(QStringView text)
{
    const auto code = text.trimmed().toString().toUpper();
    if (code == u"R" || code == u"RO" || code == u"只读") // i18n: ignore
        return ModbusAccess::ReadOnly;
    if (code == u"RW" || code == u"R/W" || code == u"读写") // i18n: ignore
        return ModbusAccess::ReadWrite;
    if (code == u"W" || code == u"WO" || code == u"只写") // i18n: ignore
        return ModbusAccess::WriteOnly;
    return {};
}

QList<ModbusMapIssue> ModbusMap::diagnose(const QList<ModbusMapIssue> &decodingIssues) const
{
    auto issues = decodingIssues;
    QSet<qsizetype> undecoded;
    for (const auto &issue : decodingIssues)
        undecoded.insert(issue.pointIndex);
    qsizetype index = -1;
    const auto bad = [&](const QString &field, const QString &message) { issues.append({index, field, message}); };
    if (device.defaultSlave < 1 || device.defaultSlave > 247)
        bad("defaultSlave", tr("从站地址必须在 1 到 247 之间"));
    if (modbusMapRegOrder(device.defaultRegOrder).isEmpty())
        bad("defaultRegOrder", tr("未知的 Modbus 寄存器序: %1").arg(device.defaultRegOrder));
    if (device.defaultPollMs != 0 && device.defaultPollMs < 20)
        bad("defaultPollMs", tr("默认采集周期必须为 0 或至少 20 毫秒"));
    if (device.maxGapRegisters < 0 || device.maxGapRegisters > 120)
        bad("maxGapRegisters", tr("最大寄存器间隔必须在 0 到 120 之间"));

    for (auto it = enums.begin(); it != enums.end(); ++it) {
        QString why;
        orderedEnumEntries(it.value(), &why);
        if (it.key().isEmpty() || it.key() != it.key().trimmed() || !why.isEmpty())
            bad("enums", tr("无效的枚举表 %1").arg(it.key()) + QStringLiteral(" ") + why);
    }

    QSet<QString> keys, names;
    struct Occupancy
    {
        quint16 bits = 0;
        bool whole = false;
    };
    QHash<QString, QHash<int, Occupancy>> occupied;
    for (const auto &p : points) {
        ++index;
        if (undecoded.contains(index))
            continue;
        const auto before = issues.size();
        if (p.key.trimmed().isEmpty() || keys.contains(p.key.trimmed()))
            bad("key", tr("点表标识不能为空或重复"));
        if (p.name.trimmed().isEmpty() || names.contains(p.name.trimmed()))
            bad("name", tr("数据点名称不能为空或重复"));
        const bool reg = p.area == u"hr" || p.area == u"ir";
        const bool discrete = p.area == u"co" || p.area == u"di";
        const int count = reg && p.bit == -1 ? CommandEncoder::registerCount(p.dataType) : 1;
        if (!reg && !discrete)
            bad("area", tr("无效的 Modbus 区域"));
        if (p.bit < -1 || p.bit > 15 || (p.bit >= 0 && !reg))
            bad("bit", tr("只有寄存器可指定位号 0 到 15"));
        if ((discrete || p.bit >= 0) ? p.dataType != u"bool" : count == 0)
            bad("dataType", tr("数据类型与 Modbus 区域或位号不匹配"));
        if (!p.regOrder.isEmpty() && modbusMapRegOrder(p.regOrder).isEmpty())
            bad("regOrder", tr("未知的 Modbus 寄存器序: %1").arg(p.regOrder));
        const bool inRange = p.address >= 0 && p.address <= 65535 && p.address <= 65536 - count;
        if (!inRange)
            bad("address", tr("寄存器地址或占用范围超出 0 到 65535"));
        if (modbusAccessCode(p.access).isEmpty())
            bad("access", tr("无效的 Modbus 访问权限"));
        if ((p.area == u"ir" || p.area == u"di") && p.access != ModbusAccess::ReadOnly)
            bad("access", tr("输入寄存器和离散输入只允许读取"));
        if (p.writeFunction != 0 &&
            !CommandEncoder::acceptsPointWriteFunction(p.area, p.bit, p.dataType, p.writeFunction))
            bad("writeFunction", tr("写入功能码与区域或寄存器宽度不匹配"));
        if (!std::isfinite(p.scale) || p.scale == 0)
            bad("scale", tr("缩放系数必须为有限非零数值"));
        if (!std::isfinite(p.offset))
            bad("offset", tr("偏移量必须为有限数值"));
        if (p.decimals < -1 || p.decimals > 6)
            bad("decimals", tr("小数位数必须在 -1 到 6 之间"));
        if (p.pollMs < 0)
            bad("pollMs", tr("采集周期不能为负数"));
        for (const auto &[field, value] : {std::pair{"defaultValue", p.defaultValue}, {"min", p.min}, {"max", p.max}})
            if (value && !std::isfinite(*value))
                bad(field, tr("点表字段 %1 必须为有限数值").arg(field));
        if (p.min && p.max && *p.min > *p.max)
            bad("min", tr("最小值不能大于最大值"));
        if (!p.enumTable.isEmpty() && !enums.contains(p.enumTable))
            bad("enumTable", tr("枚举表不存在：%1").arg(p.enumTable));
        if (!inRange || p.bit < -1 || p.bit > 15)
            continue;
        // A whole register and single bits of it coexist, as in a status word and its flags. Two whole points, or two
        // points on one bit, overlap.
        const bool single = p.bit >= 0;
        auto &area = occupied[p.area];
        for (int i = 0; i < count; ++i) {
            const auto used = area.value(p.address + i);
            if (single ? (used.bits >> p.bit) & 1 : used.whole) {
                bad("address", tr("点表地址与其他数据点重叠"));
                break;
            }
        }
        if (issues.size() == before) {
            keys.insert(p.key.trimmed());
            names.insert(p.name.trimmed());
            for (int i = 0; i < count; ++i) {
                auto &slot = area[p.address + i];
                if (single)
                    slot.bits |= quint16(1 << p.bit);
                else
                    slot.whole = true;
            }
        }
    }
    return issues;
}

bool ModbusMap::validate(QString *error) const
{
    const auto issues = diagnose();
    if (issues.isEmpty())
        return true;
    if (error) {
        const auto &issue = issues.first();
        *error = issue.pointIndex < 0 ? issue.message
                                      : tr("数据点 %1 · %2").arg(points[issue.pointIndex].name, issue.message);
    }
    return false;
}

QJsonObject ModbusMap::toJson() const
{
    QJsonObject tables;
    for (auto it = enums.begin(); it != enums.end(); ++it)
        tables.insert(it.key(), it.value());
    QJsonArray rows;
    for (const auto &p : points)
        rows.append(pointJson(p));
    return {{"schema", Schema},
            {"device", QJsonObject{{"name", device.name},
                                   {"vendor", device.vendor},
                                   {"defaultSlave", device.defaultSlave},
                                   {"defaultRegOrder", modbusMapOrderCode(device.defaultRegOrder)},
                                   {"defaultPollMs", device.defaultPollMs},
                                   {"maxGapRegisters", device.maxGapRegisters}}},
            {"points", rows},
            {"enums", tables}};
}

std::optional<ModbusMap> ModbusMap::fromJson(const QJsonObject &json, QString *error,
                                            QList<ModbusMapIssue> *decodingIssues)
{
    if (decodingIssues)
        decodingIssues->clear();
    const auto fail = [&](const QString &message) -> std::optional<ModbusMap> {
        if (error)
            *error = message;
        return {};
    };
    if (json.contains(QLatin1String("mbmap")) && !json.contains(QLatin1String("schema")))
        return fromMbmap(json, error, decodingIssues);
    ModbusMap map;
    if (json.value("schema").toString() != QLatin1String(Schema) || !json.value("points").isArray())
        return fail(tr("无效的 Modbus 点表格式"));
    const auto schema = map.toJson();
    const auto obj = json.value("device").toObject();
    if (!validFields(json, schema, error) || !validFields(obj, schema.value("device").toObject(), error))
        return {};
    auto &d = map.device;
    d.name = obj.value("name").toString();
    d.vendor = obj.value("vendor").toString();
    d.defaultSlave = integer(obj, "defaultSlave", d.defaultSlave);
    const auto defaultOrder = obj.value("defaultRegOrder").toString(d.defaultRegOrder);
    d.defaultRegOrder = modbusMapRegOrder(defaultOrder);
    if (d.defaultRegOrder.isEmpty())
        d.defaultRegOrder = defaultOrder;
    d.defaultPollMs = integer(obj, "defaultPollMs", d.defaultPollMs);
    d.maxGapRegisters = integer(obj, "maxGapRegisters", d.maxGapRegisters);
    const auto enums = json.value("enums").toObject();
    for (auto it = enums.begin(); it != enums.end(); ++it) {
        if (it.value().isString())
            map.enums.insert(it.key(), it.value().toString());
        else if (it.value().isObject()) {
            QStringList lines;
            const auto states = it.value().toObject();
            for (auto state = states.begin(); state != states.end(); ++state) {
                if (!state.value().isString())
                    return fail(tr("无效的枚举表 %1").arg(it.key()));
                lines.append(state.key() + u'=' + state.value().toString());
            }
            map.enums.insert(it.key(), lines.join(u'\n'));
        } else
            return fail(tr("无效的枚举表 %1").arg(it.key()));
    }
    const auto defaults = pointJson(ModbusMapPoint{});
    const auto rows = json.value("points").toArray();
    for (const auto &row : rows) {
        const auto o = row.toObject();
        const auto rowIssue = [&](const QString &field, const QString &message) {
            if (decodingIssues) {
                decodingIssues->append({map.points.size(), field, message});
                return true;
            }
            if (error)
                *error = message;
            return false;
        };
        QString problem;
        if (!row.isObject())
            problem = tr("无效的 Modbus 点表格式");
        else
            validFields(o, defaults, &problem);
        if (!problem.isEmpty() && !rowIssue("points", problem))
            return {};
        ModbusMapPoint p;
        p.key = o.value("key").toString();
        p.name = o.value("name").toString();
        p.group = o.value("group").toString();
        p.area = o.value("area").toString(p.area).toLower();
        p.address = integer(o, "address", -1);
        p.bit = integer(o, "bit", -1);
        const bool boolean = p.area == u"di" || p.area == u"co" || p.bit >= 0;
        p.dataType = o.value("dataType").toString(boolean ? QStringLiteral("bool") : p.dataType).toLower();
        const auto order = o.value("regOrder").toString();
        p.regOrder = modbusMapRegOrder(order);
        if (!order.isEmpty() && p.regOrder.isEmpty())
            p.regOrder = order; // diagnose() reports the unrecognised value.
        const auto access = parseModbusAccess(o.value("access").toString(QStringLiteral("R")));
        if (!access && !rowIssue("access", tr("无效的 Modbus 访问权限")))
            return {};
        p.access = access.value_or(ModbusAccess::ReadOnly);
        p.writeFunction = integer(o, "writeFunction", 0);
        p.scale = o.value("scale").toDouble(1);
        p.offset = o.value("offset").toDouble();
        p.decimals = integer(o, "decimals", -1);
        p.unit = o.value("unit").toString();
        p.enumTable = o.value("enumTable").toString();
        p.pollMs = integer(o, "pollMs", 0);
        for (const auto &[key, dest] : {std::pair{"defaultValue", &p.defaultValue}, {"min", &p.min}, {"max", &p.max}}) {
            auto value = o.value(QLatin1String(key));
            if (value.isDouble())
                *dest = value.toDouble();
            else if (!value.isUndefined() && !value.isNull() && !rowIssue(key, tr("点表字段 %1 的类型无效").arg(key)))
                return {};
        }
        p.description = o.value("description").toString();
        map.points.append(std::move(p));
    }
    return decodingIssues || map.validate(error) ? std::optional(std::move(map)) : std::nullopt;
}

std::optional<ModbusMap> ModbusMap::fromMbmap(const QJsonObject &json, QString *error,
                                             QList<ModbusMapIssue> *decodingIssues)
{
    if (decodingIssues)
        decodingIssues->clear();
    const auto fail = [&](const QString &message) -> std::optional<ModbusMap> {
        if (error)
            *error = message;
        return {};
    };
    if (json.value("mbmap").toInt(-1) != 2)
        return fail(tr("只能读取 mbmap 版本 2"));
    if (!json.value("registers").isArray())
        return fail(tr("mbmap 文件没有 registers 数组"));

    ModbusMap map;
    auto &d = map.device;
    d.name = json.value("model").toString();
    d.vendor = json.value("vendor").toString();
    const auto unitId = json.value("unit_id");
    if (unitId.isDouble() && unitId.toInt() >= 1 && unitId.toInt() <= 247)
        d.defaultSlave = unitId.toInt();
    const auto validOrder = [](const QJsonValue &value) {
        return value.isUndefined() || value.toString() == u"big" || value.toString() == u"little";
    };
    if (!validOrder(json.value("byte_order")) || !validOrder(json.value("word_order")))
        return fail(tr("byte_order 和 word_order 只能是 big 或 little"));
    const bool fileLittleBytes = mbmapLittle(json, "byte_order", false);
    const bool fileLittleWords = mbmapLittle(json, "word_order", false);
    d.defaultRegOrder = mbmapOrder(fileLittleBytes, fileLittleWords);
    int addressBase = 0;
    if (json.contains(QLatin1String("address_base"))) {
        const auto base = json.value("address_base");
        if (!base.isDouble() || (base.toDouble() != 0 && base.toDouble() != 1))
            return fail(tr("address_base 必须是整数 0 或 1"));
        addressBase = base.toInt();
    }
    if (!json.value("enums").isUndefined() && !json.value("enums").isObject())
        return fail(tr("mbmap 字段 %1 的类型无效").arg(QStringLiteral("enums")));
    const auto namedEnums = json.value("enums").toObject();

    static const QStringList numeric{"int16", "uint16", "int32", "uint32", "int64", "uint64", "float32", "float64"};
    QSet<QString> keys, names;
    qsizetype rowNumber = 0;
    for (const auto &row : json.value("registers").toArray()) {
        ++rowNumber;
        const auto o = row.toObject();
        ModbusMapPoint p;
        QString field, problem;
        // A register that is valid but has no equivalent here (string, wide bit field, scale_factor, ...) is
        // left out of an attachment. Anything else is a malformed file, which overrides an unsupported marker.
        bool unsupported = false;
        const auto malformed = [&] { return !problem.isEmpty() && !unsupported; };
        const auto reject = [&](const QString &where, const QString &message, bool noEquivalent = false) {
            if (problem.isEmpty() || (unsupported && !noEquivalent)) {
                field = where;
                problem = message;
                unsupported = noEquivalent;
            }
        };
        const auto text = [&](const char *key, QString &target) {
            const auto value = o.value(QLatin1String(key));
            if (value.isUndefined())
                return;
            if (!value.isString())
                reject(QString::fromLatin1(key), tr("mbmap 字段 %1 的类型无效").arg(QString::fromLatin1(key)));
            else
                target = value.toString();
        };

        if (!row.isObject())
            reject("registers", tr("mbmap 寄存器需要名称、区域、地址和类型"));
        const auto type = o.value("type").toString();
        const bool isString = type == u"string";
        p.name = o.value("name").toString().trimmed();
        p.area = mbmapArea(o.value("area").toString());
        if (p.name.isEmpty() || p.area.isEmpty() || type.isEmpty())
            reject("registers", tr("mbmap 寄存器需要名称、区域、地址和类型"));
        const auto wire = mbmapInteger(o.value("address"));
        if (!wire)
            reject("address", tr("mbmap 寄存器需要名称、区域、地址和类型"));
        p.address = wire ? int(std::clamp<qint64>(*wire - addressBase, -1, 1 << 20)) : -1;
        text("group", p.group);
        text("unit", p.unit);
        text("description", p.description);

        const bool discrete = p.area == u"co" || p.area == u"di";
        const bool registerArea = p.area == u"hr" || p.area == u"ir";
        const bool hasBit = o.contains(QLatin1String("bit"));
        const bool hasBits = o.contains(QLatin1String("bits"));
        if (!malformed()) {
            if (discrete) {
                if (type != u"bool")
                    reject("dataType", tr("线圈和离散输入只能使用 bool 类型"));
                if (hasBit || hasBits)
                    reject("bit", tr("只有寄存器可指定位号 0 到 15"));
                p.dataType = QStringLiteral("bool");
            } else if (numeric.contains(type) || type == u"bool" || isString) {
                p.dataType = isString || type == u"bool" ? QStringLiteral("uint16") : type;
            } else {
                reject("dataType", tr("不支持的 mbmap 数据类型：%1").arg(type));
            }
        }
        if (!malformed() && registerArea && (type == u"bool" || hasBit || hasBits)) {
            if (type != u"bool" && type != u"uint16")
                reject("bit", tr("只有 bool 和 uint16 寄存器可以有位号"));
            // In the schema, bit and bits are JSON integers, not strings.
            const auto bit = o.value("bit").isDouble() ? mbmapInteger(o.value("bit")) : std::nullopt;
            if (!bit || *bit < 0 || *bit > 15)
                reject("bit", tr("寄存器中的位需要 0 到 15 的位号"));
            const auto bitsValue = o.value("bits");
            const auto bits = bitsValue.isUndefined() ? std::optional<qint64>(1)
                                      : (type == u"uint16" && bitsValue.isDouble()) ? mbmapInteger(bitsValue)
                                                                                    : std::nullopt;
            if (!bits || *bits < 1 || *bits > 16 || (bit && *bit + *bits > 16))
                reject("bit", tr("bits 必须是 1 到 16 的整数，且 bit 加 bits 不超过 16"));
            else if (*bits > 1)
                reject("bit", tr("宽度大于 1 位的位字段无法表示"), true);
            if (bit && *bit >= 0 && *bit <= 15) {
                p.bit = int(*bit);
                p.dataType = QStringLiteral("bool");
            }
        }
        int words = registerArea && p.bit < 0 && !hasBits ? p.registerCount() : 1;
        if (!malformed() && isString) {
            const auto length = mbmapInteger(o.value("length"));
            if (!length || *length < 1 || *length > 65536)
                reject("length", tr("mbmap 字段 %1 的类型无效").arg(QStringLiteral("length")));
            else {
                words = int(*length);
                reject("dataType", tr("字符串寄存器无法表示"), true);
            }
        }
        if (o.contains(QLatin1String("scale_factor"))) {
            const auto sf = o.value("scale_factor");
            if (!sf.isString() || sf.toString().trimmed().isEmpty() || discrete || type == u"bool" || isString)
                reject("scale", tr("mbmap 字段 %1 的类型无效").arg(QStringLiteral("scale_factor")));
            else
                reject("scale", tr("缩放系数寄存器（scale_factor）无法表示"), true);
        }

        // A byte swap needs two registers to act on; the order of a single register is not applied.
        if (!validOrder(o.value("byte_order")) || !validOrder(o.value("word_order")))
            reject("regOrder", tr("byte_order 和 word_order 只能是 big 或 little"));
        const bool littleBytes = mbmapLittle(o, "byte_order", fileLittleBytes);
        const bool littleWords = mbmapLittle(o, "word_order", fileLittleWords);
        if (!malformed() && !isString && registerArea && p.bit < 0 && !hasBits) {
            if (p.registerCount() == 1 && littleBytes)
                reject("regOrder", tr("单个寄存器的字节交换无法表示"), true);
            const auto order = mbmapOrder(littleBytes, littleWords);
            if (p.registerCount() > 1 && order != d.defaultRegOrder)
                p.regOrder = order;
        }
        if (wire && (p.address < 0 || p.address > 65535 || p.address + words > 65536))
            reject("address", tr("寄存器地址或占用范围超出 0 到 65535"));

        if (o.contains(QLatin1String("access"))) {
            const auto access = o.value("access").isString() ? parseModbusAccess(o.value("access").toString())
                                                             : std::nullopt;
            if (!access)
                reject("access", tr("无效的 Modbus 访问权限"));
            else
                p.access = *access;
        }
        if ((p.area == u"ir" || p.area == u"di") && p.access != ModbusAccess::ReadOnly)
            reject("access", tr("输入寄存器和离散输入只允许读取"));
        for (const auto &[key, dest, nonzero] : {std::tuple{"scale", &p.scale, true}, {"offset", &p.offset, false}}) {
            const auto value = o.value(QLatin1String(key));
            if (value.isUndefined())
                continue;
            if (!value.isDouble() || !std::isfinite(value.toDouble()) || (nonzero && value.toDouble() == 0))
                reject(QString::fromLatin1(key), nonzero ? tr("缩放系数必须为有限非零数值") : tr("偏移量必须为有限数值"));
            else
                *dest = value.toDouble();
        }
        for (const auto &[key, dest] : {std::pair{"write_min", &p.min}, {"write_max", &p.max}}) {
            const auto value = o.value(QLatin1String(key));
            if (value.isUndefined())
                continue;
            if (!value.isDouble() || !std::isfinite(value.toDouble()))
                reject("min", tr("点表字段 %1 必须为有限数值").arg(QString::fromLatin1(key)));
            else
                *dest = value.toDouble();
        }
        if (p.min && p.max && *p.min > *p.max)
            reject("min", tr("最小值不能大于最大值"));

        QString enumText, namedTable;
        const auto enumValue = o.value("enum");
        if (!enumValue.isUndefined()) {
            if (!enumValue.isString() && !enumValue.isObject()) {
                reject("enumTable", tr("mbmap 字段 %1 的类型无效").arg(QStringLiteral("enum")));
            } else if (const auto enumName = enumValue.toString();
                       enumValue.isString() && (enumName.trimmed().isEmpty() || enumName != enumName.trimmed())) {
                reject("enumTable", tr("找不到 mbmap 枚举表：%1").arg(enumName));
            } else {
                const auto table = enumValue.isString() ? namedEnums.value(enumName) : enumValue;
                if (!table.isObject()) {
                    reject("enumTable", tr("找不到 mbmap 枚举表：%1").arg(enumName));
                } else if (const auto converted = mbmapEnum(table.toObject()); !converted.problem.isEmpty()) {
                    reject("enumTable", converted.problem, converted.unsupported);
                } else {
                    enumText = converted.text;
                    namedTable = enumValue.isString() ? enumName : QString();
                }
            }
        }

        if (!problem.isEmpty()) {
            if (!decodingIssues) {
                if (unsupported)
                    continue;
                return fail(tr("mbmap 寄存器 %1：%2").arg(rowNumber).arg(problem));
            }
            // The row stays, so the preview's row numbers match the source. It claims no key or name, and
            // diagnose() skips it.
            p.key = mbmapKey(p.name);
            decodingIssues->append({map.points.size(), field, problem, unsupported});
            map.points.append(std::move(p));
            continue;
        }

        // Keys and names are unique within the map, so a repeated name gets its address.
        auto name = p.name;
        if (names.contains(name))
            name += QStringLiteral(" (%1)").arg(*wire);
        for (int n = 2; names.contains(name); ++n)
            name = QStringLiteral("%1 (%2)").arg(p.name).arg(n);
        p.name = name;
        auto key = mbmapKey(p.name);
        for (int n = 2; keys.contains(key); ++n)
            key = QStringLiteral("%1_%2").arg(mbmapKey(p.name)).arg(n);
        p.key = key;
        names.insert(p.name);
        keys.insert(p.key);

        if (!enumText.isEmpty()) {
            // An inline table is named after the register. A name taken by a different table gets a number.
            const auto base = namedTable.isEmpty() ? p.name : namedTable;
            auto table = base;
            for (int n = 2; map.enums.contains(table) && map.enums.value(table) != enumText; ++n)
                table = QStringLiteral("%1 (%2)").arg(base).arg(n);
            p.enumTable = table;
            map.enums.insert(table, enumText);
        }
        map.points.append(std::move(p));
    }
    return decodingIssues || map.validate(error) ? std::optional(std::move(map)) : std::nullopt;
}

std::optional<ModbusMap> ModbusMap::load(const QString &path, QString *error, QList<ModbusMapIssue> *decodingIssues)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return {};
    }
    QJsonParseError why;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &why);
    if (why.error != QJsonParseError::NoError) {
        if (error)
            *error = why.errorString();
        return {};
    }
    return fromJson(doc.object(), error, decodingIssues);
}

bool ModbusMap::save(const QString &path, QString *error) const
{
    return validate(error) && writeFile(path, QJsonDocument(toJson()).toJson(), error);
}

bool ModbusMap::saveCsv(const QString &path, QString *error) const
{
    return validate(error) && writeFile(path, toCsv(), error);
}
} // namespace fhmi
