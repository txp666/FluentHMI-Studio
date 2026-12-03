#include "core/binding.h"
#include "core/modbus_map.h"
#include "core/protocol_parser.h"
#include "core/value_text.h"
#include "core/xlsx_reader.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fhmi {
namespace {
QString tr(const char *text) { return QCoreApplication::translate("fhmi", text); }

QString tableArea(QString text)
{
    text = text.trimmed().toLower();
    if (const auto area = ModbusArea::prefix(text); !area.isEmpty())
        return area;
    if (text.startsWith(u"fc"))
        text = text.mid(2).trimmed();
    if (text == u"01" || text == u"1" || text == u"05" || text == u"5" || text == u"coil" || text == u"co")
        return QStringLiteral("co");
    if (text == u"02" || text == u"2" || text == u"discrete input" || text == u"di")
        return QStringLiteral("di");
    if (text == u"03" || text == u"3" || text == u"06" || text == u"6" || text == u"16" ||
        text == u"holding register" || text == u"hr")
        return QStringLiteral("hr");
    if (text == u"04" || text == u"4" || text == u"input register" || text == u"ir")
        return QStringLiteral("ir");
    return {};
}

QString digitArea(QChar digit)
{
    switch (digit.unicode()) {
    case '0':
        return QStringLiteral("co");
    case '1':
        return QStringLiteral("di");
    case '3':
        return QStringLiteral("ir");
    case '4':
        return QStringLiteral("hr");
    default:
        return {};
    }
}

using Rows = QList<QStringList>;
using Columns = QHash<QString, int>;

// The field name is itself a recognised heading. Aliases are input vocabulary, independent of UI language.
const QList<QPair<QString, QString>> &columnNames()
{
    static const QList<QPair<QString, QString>> names = {
        {"key", "ID"},
        {"name", "名称|点名|信号名|变量名|参数名称|Tag|Signal"}, // i18n: ignore
        {"address", "地址|寄存器地址|起始地址|Reg"}, // i18n: ignore
        {"area", "区域|寄存器类型|功能码|Table|FC"}, // i18n: ignore
        {"dataType", "数据类型|类型|Format"}, // i18n: ignore
        {"bit", "位|位号|BitIndex"},                            // i18n: ignore
        {"regOrder", "字节序|字序|ByteOrder|WordOrder|Endian"}, // i18n: ignore
        {"scale", "系数|倍率|分辨率|精度|Factor|Gain|Resolution"}, // i18n: ignore
        {"offset", "偏移|偏移量|Bias"}, // i18n: ignore
        {"unit", "单位"}, // i18n: ignore
        {"access", "读写|权限|R/W"}, // i18n: ignore
        {"group", "分组|分类|模块|Category"}, // i18n: ignore
        {"enum", "枚举|状态说明|状态映射|States"}, // i18n: ignore
        {"defaultValue", "默认值|初值|Default"}, // i18n: ignore
        {"description", "备注|说明|Remark"}, // i18n: ignore
        {"enumTable", {}},
        {"writeFunction", {}},
        {"decimals", {}},
        {"min", {}},
        {"max", {}},
        {"pollMs", {}},
        {"deviceName", {}},
        {"vendor", {}},
        {"defaultSlave", {}},
        {"defaultRegOrder", {}},
        {"defaultPollMs", {}},
        {"maxGapRegisters", {}},
        {"enumDefinitions", {}}};
    return names;
}

Columns heading(const QStringList &row)
{
    static const auto aliases = [] {
        QHash<QString, QString> result;
        for (const auto &[name, synonyms] : columnNames()) {
            result.insert(name.toLower(), name);
            for (const auto &alias : synonyms.split(u'|', Qt::SkipEmptyParts))
                result.insert(alias.toLower(), name);
        }
        return result;
    }();
    Columns columns;
    QList<int> offsets;
    for (int i = 0; i < row.size(); ++i) {
        const auto text = row[i].trimmed().toLower();
        if (text == u"offset") {
            offsets.append(i);
            continue;
        }
        const auto key = aliases.value(text);
        if (!key.isEmpty() && !columns.contains(key))
            columns.insert(key, i);
    }
    for (int i : offsets) {
        const QString key = columns.contains("address") ? QStringLiteral("offset") : QStringLiteral("address");
        if (!columns.contains(key))
            columns.insert(key, i);
    }
    return columns;
}

bool blank(const QStringList &row)
{
    return std::all_of(row.begin(), row.end(), [](const QString &s) { return s.trimmed().isEmpty(); });
}

struct Header
{
    qsizetype index = -1;
    Columns columns;
};

Header header(const Rows &rows)
{
    int nonempty = 0;
    for (qsizetype i = 0; i < rows.size() && nonempty < 10; ++i) {
        if (blank(rows[i]))
            continue;
        ++nonempty;
        auto columns = heading(rows[i]);
        if (columns.size() >= 2)
            return {i, columns};
    }
    return {};
}

std::optional<Rows> splitTable(const QString &text, QChar delimiter)
{
    Rows rows;
    QStringList row;
    QString field;
    bool quoted = false, closed = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const auto c = text[i];
        if (quoted) {
            if (c != u'"')
                field += c;
            else if (i + 1 < text.size() && text[i + 1] == u'"') {
                field += c;
                ++i;
            } else {
                quoted = false;
                closed = true;
            }
        } else if (c == delimiter || c == u'\r' || c == u'\n') {
            row.append(std::move(field));
            field.clear();
            closed = false;
            if (c != delimiter) {
                rows.append(std::move(row));
                row.clear();
                if (c == u'\r' && i + 1 < text.size() && text[i + 1] == u'\n')
                    ++i;
            }
        } else if (c == u'"' && field.isEmpty() && !closed)
            quoted = true;
        else if (closed || c == u'"')
            return {};
        else
            field += c;
    }
    if (quoted)
        return {};
    if (!field.isEmpty() || closed || !row.isEmpty()) {
        row.append(std::move(field));
        rows.append(std::move(row));
    }
    return rows;
}

QString csvField(QString text)
{
    if (!text.contains(u',') && !text.contains(u'"') && !text.contains(u'\n') && !text.contains(u'\r'))
        return text;
    return u'"' + text.replace(QStringLiteral("\""), QStringLiteral("\"\"")) + u'"';
}

QString inlineEnum(const QString &text)
{
    // Split only before the next numeric key so punctuation inside a label survives.
    static const QRegularExpression separator(
        QStringLiteral(R"([;,；，\r\n]+\s*(?=[+-]?[\d.]+\s*[:=]))")); // i18n: ignore
    QStringList result;
    for (const auto &entry : text.split(separator)) {
        static const QRegularExpression assignment(QStringLiteral("[:=]"));
        const auto sep = entry.indexOf(assignment);
        if (sep < 1)
            return {};
        result.append(entry.left(sep).trimmed() + u'=' + entry.mid(sep + 1).trimmed());
    }
    return result.join(u'\n');
}
} // namespace

QString ModbusMapAddress::preview() const
{
    const auto prefix = area.toUpper() + u' ' + QString::number(address);
    return bit >= 0 ? prefix + u'.' + QString::number(bit)
                    : prefix + QStringLiteral(" (0x%1)").arg(address, 4, 16, QLatin1Char('0'));
}

std::optional<ModbusMapAddress> parseModbusMapAddress(QString text, QString area, ModbusAddressBase base)
{
    text = text.trimmed().toUpper();
    const auto explicitArea = tableArea(area);
    if (!area.trimmed().isEmpty() && explicitArea.isEmpty())
        return {};
    int bit = -1;
    static const QRegularExpression bitSuffix(QStringLiteral(R"((?:\.(?:BIT)?|:)(\d+)$)"));
    const auto suffix = bitSuffix.match(text);
    if (suffix.hasMatch()) {
        bool ok = false;
        bit = suffix.capturedView(1).toInt(&ok);
        if (!ok || bit > 15)
            return {};
        text.truncate(suffix.capturedStart());
    }
    QString encodedArea;
    bool oneBased = base == ModbusAddressBase::OneBased;
    static const QRegularExpression prefix(QStringLiteral("^(HR|IR|CO|DI|[134]X)\\s*"));
    const auto match = prefix.match(text);
    if (match.hasMatch()) {
        const auto tag = match.captured(1);
        const bool modiconPrefix = tag.endsWith(u'X');
        encodedArea = modiconPrefix ? digitArea(tag[0]) : tag.toLower();
        text.remove(0, match.capturedLength());
        oneBased = oneBased || base == ModbusAddressBase::Modicon || (modiconPrefix && base == ModbusAddressBase::Auto);
    }
    int radix = 10;
    if (text.startsWith(u"0X")) {
        text.remove(0, 2);
        radix = 16;
    } else if (text.endsWith(u'H')) {
        text.chop(1);
        radix = 16;
    } else if (encodedArea.isEmpty()) {
        const bool modiconShape = (text.size() == 5 || text.size() == 6) && !digitArea(text[0]).isEmpty();
        if (base == ModbusAddressBase::Modicon && !modiconShape)
            return {};
        if (modiconShape && (base == ModbusAddressBase::Modicon || base == ModbusAddressBase::Auto)) {
            encodedArea = digitArea(text[0]);
            text.remove(0, 1);
            oneBased = true;
        }
    }
    if (text.isEmpty() || (!encodedArea.isEmpty() && !explicitArea.isEmpty() && encodedArea != explicitArea))
        return {};
    for (QChar c : text)
        if ((c < u'0' || c > u'9') && (radix != 16 || c < u'A' || c > u'F'))
            return {};
    bool ok = false;
    const uint number = text.toUInt(&ok, radix);
    if (!ok || number < uint(oneBased) || number - uint(oneBased) > 65535)
        return {};
    const QString resolved = !encodedArea.isEmpty()    ? encodedArea
                             : !explicitArea.isEmpty() ? explicitArea
                                                       : QStringLiteral("hr");
    if (bit != -1 && resolved != u"hr" && resolved != u"ir")
        return {};
    return ModbusMapAddress{resolved, int(number) - int(oneBased), bit};
}

namespace ModbusTable {
qsizetype headerRow(const Rows &rows) { return header(rows).index; }

std::optional<ModbusMap> fromRows(const Rows &rows, const ModbusTableOptions &options, QString *error,
                                  QList<ModbusMapIssue> *decodingIssues)
{
    const auto fail = [&](const QString &message) -> std::optional<ModbusMap> {
        if (error)
            *error = message;
        return {};
    };
    const auto found = header(rows);
    auto columns = found.columns;
    for (auto it = options.columns.begin(); it != options.columns.end(); ++it)
        columns.insert(it.key(), it.value());
    if (columns.value("name", -1) < 0 || columns.value("address", -1) < 0)
        return fail(tr("点表需要名称列和地址列"));
    const qsizetype first = options.firstDataRow.value_or(found.index + 1);
    if (first < 0 || first > rows.size())
        return fail(tr("数据起始行超出表格范围"));
    QJsonObject device, enums;
    QJsonArray points;
    QList<ModbusMapIssue> issues;
    for (qsizetype i = first; i < rows.size(); ++i) {
        const auto &row = rows[i];
        if (blank(row))
            continue;
        const auto rawCell = [&](const QString &key) { return row.value(columns.value(key, -1)); };
        const auto cell = [&](const QString &key) { return rawCell(key).trimmed(); };
        const auto invalid = [&](const QString &key) { return tr("点表第 %1 行的 %2 无效").arg(i + 1).arg(key); };
        const auto rowIssue = [&](const QString &key) { issues.append({points.size(), key, invalid(key)}); };
        for (const char *key : {"deviceName", "vendor", "defaultRegOrder"}) {
            if (!rawCell(key).isEmpty())
                device.insert(QLatin1String(key) == u"deviceName" ? QStringLiteral("name") : QString::fromLatin1(key),
                              rawCell(key));
        }
        for (const char *key : {"defaultSlave", "defaultPollMs", "maxGapRegisters"}) {
            if (!cell(key).isEmpty()) {
                bool ok = false;
                const int n = cell(key).toInt(&ok);
                if (!ok)
                    return fail(invalid(key));
                device.insert(key, n);
            }
        }
        if (!cell("enumDefinitions").isEmpty()) {
            const auto json = QJsonDocument::fromJson(cell("enumDefinitions").toUtf8());
            if (!json.isObject())
                return fail(invalid("enumDefinitions"));
            const auto tables = json.object();
            for (auto it = tables.begin(); it != tables.end(); ++it)
                enums.insert(it.key(), it.value());
        }
        // An empty exported map has one row containing only device metadata.
        if (i == first && i + 1 == rows.size() && !cell("defaultSlave").isEmpty() && cell("key").isEmpty() &&
            cell("name").isEmpty() && cell("address").isEmpty())
            continue;
        auto addr = parseModbusMapAddress(cell("address"), cell("area"), options.addressBase);
        if (!addr) {
            rowIssue("address");
            addr = ModbusMapAddress{cell("area"), -1, -1};
        }
        if (!cell("bit").isEmpty()) {
            bool ok = false;
            const int bit = cell("bit").toInt(&ok);
            if (!ok || (addr->bit >= 0 && addr->bit != bit))
                rowIssue("bit");
            addr->bit = bit;
        }
        QJsonObject p{{"area", addr->area}, {"address", addr->address}, {"bit", addr->bit}};
        for (const char *key : {"key", "name", "group", "unit", "description"})
            if (!rawCell(key).isEmpty())
                p.insert(key, rawCell(key));
        for (const char *key : {"dataType", "regOrder", "access", "enumTable"})
            if (!cell(key).isEmpty())
                p.insert(key, cell(key));
        if (!p.contains("key"))
            p.insert("key", p.value("name"));
        for (const char *key :
             {"scale", "offset", "defaultValue", "min", "max", "decimals", "pollMs", "writeFunction"}) {
            if (cell(key).isEmpty())
                continue;
            bool ok = false;
            double number = cell(key).toDouble(&ok);
            const bool divide = QLatin1String(key) == u"scale" && options.scaleMode == ModbusScaleMode::Divide;
            if (!ok || !std::isfinite(number) || (divide && number == 0)) {
                rowIssue(key);
                continue;
            }
            if (divide)
                number = 1.0 / number;
            p.insert(key, number);
        }
        const auto states = cell("enum");
        if (!states.isEmpty()) {
            const auto mapping = inlineEnum(states);
            const auto name = p.value("enumTable").toString(p.value("key").toString());
            if (orderedEnumEntries(mapping).isEmpty())
                rowIssue("enum");
            else if (name.trimmed().isEmpty() || name != name.trimmed() ||
                     (enums.contains(name) && enums.value(name).toString() != mapping))
                rowIssue("enumTable");
            else
                enums.insert(name, mapping);
            p.insert("enumTable", name);
        }
        if (!decodingIssues && !issues.isEmpty())
            return fail(issues.first().message);
        points.append(p);
    }
    if (!options.defaultRegOrder.isEmpty())
        device.insert("defaultRegOrder", options.defaultRegOrder);
    auto map = ModbusMap::fromJson({{"schema", QStringLiteral("fluenthmi.modbus-map/v1")},
                                    {"device", device},
                                    {"enums", enums},
                                    {"points", points}},
                                   error, decodingIssues);
    if (decodingIssues)
        decodingIssues->append(issues);
    return map;
}

Rows readRows(const QByteArray &bytes)
{
    const QString text =
        bytes.isValidUtf8() ? QString::fromUtf8(bytes) : LineParser::decode(bytes, QStringLiteral("gbk"));
    Rows best;
    qsizetype bestHeaders = -1, bestWidth = -1;
    for (QChar delimiter : {u'\t', u',', u';'}) {
        auto rows = splitTable(text, delimiter);
        if (!rows)
            continue;
        const auto heads = header(*rows).columns.size();
        qsizetype width = 0;
        for (const auto &row : *rows)
            width = std::max(width, row.size());
        if (heads > bestHeaders || (heads == bestHeaders && width > bestWidth)) {
            bestHeaders = heads;
            bestWidth = width;
            best = std::move(*rows);
        }
    }
    return best;
}

std::optional<ModbusMap> parse(const QByteArray &bytes, const ModbusTableOptions &options, QString *error)
{
    return fromRows(readRows(bytes), options, error);
}

std::optional<ModbusMap> load(const QString &path, const ModbusTableOptions &options, QString *error,
                              qsizetype sheetIndex)
{
    if (path.endsWith(u".xlsx", Qt::CaseInsensitive)) {
        const auto sheets = XlsxReader::load(path, error);
        if (!sheets)
            return {};
        if (sheetIndex < 0 || sheetIndex >= sheets->size()) {
            if (error)
                *error = tr("工作表序号超出范围");
            return {};
        }
        return fromRows(sheets->at(sheetIndex).rows, options, error);
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return {};
    }
    return parse(file.readAll(), options, error);
}
} // namespace ModbusTable

QByteArray ModbusMap::toCsv() const
{
    QStringList keys;
    for (const auto &column : columnNames())
        if (column.first != u"enum") // enumDefinitions preserves the original text, order, and unreferenced tables.
            keys.append(column.first);
    QByteArray bytes = QByteArray::fromHex("efbbbf") + keys.join(u',').toUtf8() + "\r\n";
    const auto json = toJson();
    auto rows = json.value("points").toArray();
    if (rows.isEmpty())
        rows.append(QJsonObject());
    for (qsizetype i = 0; i < rows.size(); ++i) {
        auto row = rows[i].toObject();
        if (row.contains("address")) {
            // Hex makes the wire address unambiguous in Auto, even for offsets like 40001.
            row.insert("address", QStringLiteral("0x%1").arg(row.value("address").toInt(), 4, 16, QLatin1Char('0')));
        }
        if (i == 0) {
            const auto metadata = json.value("device").toObject();
            for (auto it = metadata.begin(); it != metadata.end(); ++it)
                row.insert(it.key() == u"name" ? QStringLiteral("deviceName") : it.key(), it.value());
            if (!enums.isEmpty())
                row.insert(
                    "enumDefinitions",
                    QString::fromUtf8(QJsonDocument(json.value("enums").toObject()).toJson(QJsonDocument::Compact)));
        }
        QStringList cells;
        for (const auto &key : keys) {
            const auto value = row.value(key);
            cells.append(csvField(value.isDouble() ? QString::number(value.toDouble(), 'g', 17) : value.toString()));
        }
        bytes += cells.join(u',').toUtf8() + "\r\n";
    }
    return bytes;
}
} // namespace fhmi
