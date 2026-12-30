#include "core/industrial_catalog.h"
#include "core/binding.h"
#include "core/i18n.h"
#include "core/widget_pack.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <algorithm>
#include <cmath>
#include <limits>

static void initializeIndustrialResources() { Q_INIT_RESOURCE(industrial); }

namespace fhmi {
namespace {
QString tr(const char *s) { return QCoreApplication::translate("fhmi", s); }

bool isRotatableType(QStringView type)
{
    static const QSet<QString> types{
        QStringLiteral("FlowPipe"),     QStringLiteral("OnOffValve"), QStringLiteral("ControlValve"),
        QStringLiteral("Pump"),         QStringLiteral("Motor"),      QStringLiteral("Fan"),
        QStringLiteral("Cylinder"),     QStringLiteral("Gripper"),    QStringLiteral("LinearAxis"),
        QStringLiteral("BeltConveyor"), QStringLiteral("ScrewConveyor"), QStringLiteral("IrBeam"),
    };
    return types.contains(type.toString());
}

bool isSwitchgearColorType(QStringView type)
{
    static const QSet<QString> types{
        QStringLiteral("CircuitBreaker"), QStringLiteral("Contactor"), QStringLiteral("RelayModule"),
        QStringLiteral("OnOffValve"),     QStringLiteral("Pump"),
    };
    return types.contains(type.toString());
}

bool isMediumColorType(QStringView type)
{
    static const QSet<QString> types{
        QStringLiteral("FlowPipe"), QStringLiteral("Tank"), QStringLiteral("Silo"),
        QStringLiteral("CoolantTemperature"),
    };
    return types.contains(type.toString());
}

bool isBlinkableType(QStringView type)
{
    static const QSet<QString> types{
        QStringLiteral("TurnIndicators"), QStringLiteral("ChargeState"), QStringLiteral("StackLight"),
        QStringLiteral("Buzzer"),
    };
    return types.contains(type.toString());
}

bool parseNumberToken(QStringView raw, double *out, bool *isInteger = nullptr)
{
    const QString text = raw.trimmed().toString();
    if (text.isEmpty())
        return false;
    bool ok = false;
    if (text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive) ||
        text.startsWith(QLatin1String("-0x"), Qt::CaseInsensitive) ||
        text.startsWith(QLatin1String("+0x"), Qt::CaseInsensitive)) {
        const bool neg = text.startsWith(u'-');
        const QString body = (neg || text.startsWith(u'+')) ? text.mid(3) : text.mid(2);
        if (body.isEmpty())
            return false;
        const quint64 v = body.toULongLong(&ok, 16);
        if (!ok)
            return false;
        if (out)
            *out = neg ? -double(v) : double(v);
        if (isInteger)
            *isInteger = true;
        return true;
    }
    if (text.startsWith(QLatin1String("0b"), Qt::CaseInsensitive) ||
        text.startsWith(QLatin1String("-0b"), Qt::CaseInsensitive) ||
        text.startsWith(QLatin1String("+0b"), Qt::CaseInsensitive)) {
        const bool neg = text.startsWith(u'-');
        const QString body = (neg || text.startsWith(u'+')) ? text.mid(3) : text.mid(2);
        if (body.isEmpty())
            return false;
        const quint64 v = body.toULongLong(&ok, 2);
        if (!ok)
            return false;
        if (out)
            *out = neg ? -double(v) : double(v);
        if (isInteger)
            *isInteger = true;
        return true;
    }
    const double d = text.toDouble(&ok);
    if (!ok || !std::isfinite(d))
        return false;
    if (out)
        *out = d;
    if (isInteger)
        *isInteger = std::floor(d) == d;
    return true;
}

bool parsePositiveMask(QStringView raw, quint64 *out)
{
    const QString text = raw.trimmed().toString();
    if (text.isEmpty())
        return false;
    bool ok = false;
    quint64 v = 0;
    if (text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
        v = text.mid(2).toULongLong(&ok, 16);
    else if (text.startsWith(QLatin1String("0b"), Qt::CaseInsensitive))
        v = text.mid(2).toULongLong(&ok, 2);
    else
        v = text.toULongLong(&ok, 10);
    if (!ok || v == 0)
        return false;
    if (out)
        *out = v;
    return true;
}

bool isValidHexColor(const QString &color)
{
    static const QRegularExpression hexColor(QStringLiteral("^#([0-9A-Fa-f]{6}|[0-9A-Fa-f]{8})$"));
    return hexColor.match(color).hasMatch();
}

QStringList splitMatchClauses(const QString &match)
{
    QString normalized = match;
    normalized.replace(QChar(0xFF0C), QLatin1Char(',')); // Chinese fullwidth comma
    QStringList out;
    for (const auto &part : normalized.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty())
            out.append(trimmed);
    }
    return out;
}

bool matchClauseValid(const QString &clause, QString *error)
{
    if (clause == u"*" || clause.compare(QLatin1String("default"), Qt::CaseInsensitive) == 0)
        return true;
    if (clause.startsWith(u'&')) {
        quint64 mask = 0;
        if (!parsePositiveMask(QStringView(clause).mid(1), &mask)) {
            if (error)
                *error = tr("位掩码条件无效：%1（示例：&0x04 或 &4）").arg(clause);
            return false;
        }
        return true;
    }
    if (clause.startsWith(QLatin1String(">=")) || clause.startsWith(QLatin1String("<="))) {
        double rhs = 0;
        if (!parseNumberToken(QStringView(clause).mid(2), &rhs)) {
            if (error)
                *error = tr("比较条件无效：%1").arg(clause);
            return false;
        }
        return true;
    }
    if (clause.startsWith(u'>') || clause.startsWith(u'<')) {
        double rhs = 0;
        if (!parseNumberToken(QStringView(clause).mid(1), &rhs)) {
            if (error)
                *error = tr("比较条件无效：%1").arg(clause);
            return false;
        }
        return true;
    }
    if (const qsizetype dots = clause.indexOf(QLatin1String("..")); dots >= 0) {
        double lo = 0, hi = 0;
        if (!parseNumberToken(QStringView(clause).left(dots), &lo) ||
            !parseNumberToken(QStringView(clause).mid(dots + 2), &hi) || lo > hi) {
            if (error)
                *error = tr("区间条件无效：%1（示例：10..20 或 0x10..0x1F）").arg(clause);
            return false;
        }
        return true;
    }
    if (clause.startsWith(QLatin1String("0x"), Qt::CaseInsensitive) ||
        clause.startsWith(QLatin1String("0b"), Qt::CaseInsensitive)) {
        double v = 0;
        if (!parseNumberToken(clause, &v)) {
            if (error)
                *error = tr("数值条件无效：%1").arg(clause);
            return false;
        }
        return true;
    }
    return true; // Exact number or string token (e.g. "CHARGING", "IDLE")
}

bool matchesClause(const QString &clause, const QVariant &raw, std::optional<double> numeric)
{
    const QString text = raw.typeId() == QMetaType::QString ? raw.toString().trimmed() : QString();
    if (clause == u"*" || clause.compare(QLatin1String("default"), Qt::CaseInsensitive) == 0)
        return numeric.has_value() || !text.isEmpty();
    if (clause.startsWith(u'&')) {
        quint64 mask = 0;
        if (!parsePositiveMask(QStringView(clause).mid(1), &mask) || !numeric)
            return false;
        if (std::floor(*numeric) != *numeric || *numeric < 0 || *numeric > 9007199254740991.0)
            return false;
        return (static_cast<quint64>(std::llround(*numeric)) & mask) != 0;
    }
    if (clause.startsWith(QLatin1String(">="))) {
        double rhs = 0;
        return numeric && parseNumberToken(QStringView(clause).mid(2), &rhs) && *numeric >= rhs;
    }
    if (clause.startsWith(QLatin1String("<="))) {
        double rhs = 0;
        return numeric && parseNumberToken(QStringView(clause).mid(2), &rhs) && *numeric <= rhs;
    }
    if (clause.startsWith(u'>')) {
        double rhs = 0;
        return numeric && parseNumberToken(QStringView(clause).mid(1), &rhs) && *numeric > rhs;
    }
    if (clause.startsWith(u'<')) {
        double rhs = 0;
        return numeric && parseNumberToken(QStringView(clause).mid(1), &rhs) && *numeric < rhs;
    }
    if (const qsizetype dots = clause.indexOf(QLatin1String("..")); dots >= 0) {
        double lo = 0, hi = 0;
        return numeric && parseNumberToken(QStringView(clause).left(dots), &lo) &&
               parseNumberToken(QStringView(clause).mid(dots + 2), &hi) && *numeric >= lo && *numeric <= hi;
    }
    double target = 0;
    if (parseNumberToken(clause, &target)) {
        if (numeric && *numeric == target)
            return true;
    }
    if (!text.isEmpty() && text.compare(clause, Qt::CaseInsensitive) == 0)
        return true;
    return false;
}

QString buildContractSummary(const QJsonObject &definition, const IndustrialCapabilities &caps)
{
    const QString type = definition.value(QStringLiteral("type")).toString();
    const bool english = language() == kLanguageEnglish;
    const QString sep = english ? QStringLiteral(", ") : QString::fromUtf8("，"); // i18n: ignore
    if (caps.supportsStateMap && !caps.states.isEmpty()) {
        QStringList items;
        for (int i = 0; i < caps.states.size(); ++i)
            items.append(QStringLiteral("%1=%2").arg(i).arg(caps.states.at(i)));
        return tr("状态码 0–%1：%2（可用「状态码映射」适配实际协议编码）")
            .arg(caps.sampleMaximum)
            .arg(items.join(sep));
    }
    if (caps.mode == QLatin1String("bits") && caps.bitWidth > 0) {
        QStringList bits;
        for (int b = 0; b < caps.bitWidth; ++b) {
            const int mask = 1 << b;
            const QString label = mask < caps.states.size() ? caps.states.at(mask) : QStringLiteral("B%1").arg(b);
            bits.append(QStringLiteral("B%1(%2)=%3").arg(b).arg(mask).arg(label));
        }
        const QString zero = caps.states.isEmpty() ? QStringLiteral("0") : caps.states.first();
        return tr("%1 位组合码 0–%2（0=%3）：%4，可按位叠加")
            .arg(caps.bitWidth)
            .arg(caps.sampleMaximum)
            .arg(zero, bits.join(sep));
    }
    if (caps.mode == QLatin1String("flags") && !caps.flags.isEmpty()) {
        QStringList bits;
        for (int b = 0; b < caps.flags.size(); ++b)
            bits.append(QStringLiteral("B%1(%2)=%3").arg(b).arg(1 << b).arg(caps.flags.at(b)));
        return tr("%1 位掩码 0–%2（0=%3）：%4")
            .arg(caps.bitWidth)
            .arg(caps.sampleMaximum)
            .arg(caps.clearLabel, bits.join(sep));
    }
    if (type == QLatin1String("SevenSegmentDisplay")) {
        return tr("默认接收段码字节 0–255（B0–B6 对应 a–g，B7 为小数点）；切换为十六进制数字模式时接收 0–15");
    }
    if (type == QLatin1String("GpioBank")) {
        return tr("8 位端口字节 0–255（0x00–0xFF），B0–B7 依次点亮引脚 0–7");
    }
    if (type == QLatin1String("I2cAddress")) {
        return tr("7 位 I2C 从机地址 0–127（0x00–0x7F）；含读写位首字节可设位偏移=1");
    }
    if (type == QLatin1String("StatusWordPanel")) {
        return tr("无符号状态字（8 位 0–255 / 16 位 0–65535），按共享位配置点亮各位");
    }
    if (type == QLatin1String("DigitalTimingChart")) {
        return tr("状态字模式接收 8/16 位无符号整数；逐路绑定每路接收布尔量或非零/零数值电平");
    }
    if (type == QLatin1String("RotaryEncoder")) {
        return tr("有符号整数累计脉冲计数，按每圈脉冲折算圈数并识别正反转方向");
    }
    if (type == QLatin1String("BmsCellMatrix")) {
        return tr("可选「工程数据点」绑定多节单体电压点（V/mV），或用 JSON 接收非空电压数组");
    }
    if (type == QLatin1String("DcPowerSupply")) {
        return tr("可选「工程数据点」分别绑定电压、电流与 CV/CC 模式点，或用 JSON 接收复合对象");
    }
    const QString unit = definition.value(QStringLiteral("unit")).toString();
    const QString unitSuffix = unit.isEmpty() ? QString() : QLatin1Char(' ') + unit;
    if (caps.scale) {
        const double lo = definition.value(QStringLiteral("minimum")).toDouble();
        const double hi = definition.value(QStringLiteral("maximum")).toDouble(100);
        return tr("数值读数（默认量程 %1…%2%3，可按实际量程调整）")
            .arg(QString::number(lo, 'g', 6), QString::number(hi, 'g', 6), unitSuffix);
    }
    return unit.isEmpty() ? tr("数值读数") : tr("数值读数（单位 %1）").arg(unit);
}

IndustrialCapabilities capabilitiesOf(const QJsonObject &definition, QStringView feedbackMode)
{
    IndustrialCapabilities capabilities;
    const QString type = definition.value(QStringLiteral("type")).toString();
    const QString mode = definition.value(QStringLiteral("mode")).toString();
    capabilities.mode = mode;
    capabilities.motion = definition.value(QStringLiteral("motion")).toString(QStringLiteral("none"));
    capabilities.sampleDefault = definition.value(QStringLiteral("value")).toDouble();
    const bool english = language() == kLanguageEnglish;
    if (type == QLatin1String("Motor") && feedbackMode == QStringLiteral("运行位")) { // i18n: value
        capabilities.states = {translated(QT_TR_NOOP("停止")), translated(QT_TR_NOOP("运行"))};
        capabilities.sampleDefault = 0;
        capabilities.supportsStateMap = true;
    } else if (type == QLatin1String("Cylinder") && feedbackMode == QStringLiteral("端位状态")) { // i18n: value
        capabilities.states = {translated(QT_TR_NOOP("两端未到位")), translated(QT_TR_NOOP("缩回")),
                               translated(QT_TR_NOOP("伸出"))};
        capabilities.sampleDefault = 0;
        capabilities.supportsStateMap = true;
    } else if (mode == QLatin1String("state") || mode == QLatin1String("bits")) {
        auto names = definition.value(english ? QStringLiteral("statesEn") : QStringLiteral("states")).toArray();
        if (names.isEmpty() && english) {
            names = definition.value(QStringLiteral("states")).toArray();
        }
        for (const auto &name : names)
            capabilities.states.append(name.toString());
        capabilities.supportsStateMap = mode == QLatin1String("state");
    } else if (mode == QLatin1String("flags")) {
        auto labels = definition.value(english ? QStringLiteral("flagsEn") : QStringLiteral("flags")).toArray();
        if (labels.isEmpty() && english) {
            labels = definition.value(QStringLiteral("flags")).toArray();
        }
        for (const auto &label : labels)
            capabilities.flags.append(label.toString());
        capabilities.clearLabel =
            definition.value(english ? QStringLiteral("clearLabelEn") : QStringLiteral("clearLabel")).toString();
        if (capabilities.clearLabel.isEmpty() && english) {
            capabilities.clearLabel = definition.value(QStringLiteral("clearLabel")).toString();
        }
    }

    if (!capabilities.states.isEmpty())
        capabilities.sampleMaximum = int(capabilities.states.size()) - 1;
    else if (mode == QLatin1String("flags")) {
        const QJsonValue maxVal = definition.value(QStringLiteral("maximum"));
        if ((maxVal.isUndefined() || maxVal.isNull()) && !capabilities.flags.isEmpty() &&
            capabilities.flags.size() <= 31) {
            const int n = int(capabilities.flags.size());
            capabilities.sampleMaximum = (n == 31) ? std::numeric_limits<int>::max() : ((1 << n) - 1);
        } else {
            capabilities.sampleMaximum = maxVal.toInt();
        }
    } else if (mode == QLatin1String("byte"))
        capabilities.sampleMaximum = definition.value(QStringLiteral("maximum")).toInt();
    else if (mode == QLatin1String("word") || mode == QLatin1String("timing"))
        capabilities.sampleMaximum = 65535;

    if (mode == QLatin1String("flags") || mode == QLatin1String("bits") || mode == QLatin1String("byte")) {
        capabilities.supportsBitAdapt = true;
        int w = 0;
        int maxVal = std::max(0, capabilities.sampleMaximum);
        while (maxVal > 0 && w < 31) {
            maxVal >>= 1;
            ++w;
        }
        capabilities.bitWidth = w;
    }

    capabilities.rotatable = definition.value(QStringLiteral("rotatable")).toBool(isRotatableType(type));
    capabilities.switchgearColors =
        definition.value(QStringLiteral("switchgearColors")).toBool(isSwitchgearColorType(type));
    capabilities.hasMediumColor =
        definition.value(QStringLiteral("hasMediumColor")).toBool(isMediumColorType(type));
    capabilities.animatable = capabilities.motion != QLatin1String("none") || type == QLatin1String("Motor");
    capabilities.blinkable = definition.value(QStringLiteral("blinkable")).toBool(isBlinkableType(type));

    capabilities.structuredInput = mode == QLatin1String("cells") || mode == QLatin1String("supply");
    if (mode == QLatin1String("cells"))
        capabilities.inputExample = QStringLiteral(R"({"cell_voltages":[3.692,3.701,3.687]})");
    else if (mode == QLatin1String("supply"))
        capabilities.inputExample = QStringLiteral(R"({"bench_supply":{"voltage":11.7,"current":1.0,"mode":"CC"}})");
    capabilities.numericReadout = mode == QLatin1String("number") && capabilities.states.isEmpty();
    if (capabilities.numericReadout) {
        const QString svg = definition.value(QStringLiteral("svg")).toString();
        const auto drivers = definition.value(QStringLiteral("slots")).toObject();
        capabilities.scale = capabilities.motion == QLatin1String("signed") ||
                             svg.contains(QLatin1String("{{minLabel}}")) ||
                             svg.contains(QLatin1String("{{maxLabel}}")) ||
                             svg.contains(QLatin1String("{{degrees}}")) ||
                             std::any_of(drivers.cbegin(), drivers.cend(), [](const QJsonValue &slot) {
                                 const QString driver = slot.toArray().at(0).toString();
                                 return driver == QLatin1String("level") || driver == QLatin1String("meniscus") ||
                                        driver == QLatin1String("partial") || driver == QLatin1String("magnitude") ||
                                        driver == QLatin1String("lowMark") || driver == QLatin1String("highMark") ||
                                        driver.startsWith(QLatin1String("seg"));
                             });
    }
    capabilities.contractSummary = buildContractSummary(definition, capabilities);
    return capabilities;
}

} // namespace

const QJsonArray &industrialCatalog()
{
    static const QJsonArray catalog = [] {
        initializeIndustrialResources();
        QFile file(QStringLiteral(":/fluenthmi/industrial/catalog.json"));
        if (!file.open(QIODevice::ReadOnly)) {
            qFatal("Industrial widget catalog is missing");
        }
        const auto document = QJsonDocument::fromJson(file.readAll());
        return document.isArray() ? document.array() : document.object().value(QStringLiteral("widgets")).toArray();
    }();
    return catalog;
}

QJsonObject industrialDefinition(const QString &type)
{
    static const auto definitions = [] {
        QHash<QString, QJsonObject> result;
        for (const auto &item : industrialCatalog()) {
            const auto definition = item.toObject();
            result.insert(definition.value(QStringLiteral("type")).toString(), definition);
        }
        return result;
    }();
    const auto it = definitions.constFind(type);
    if (it != definitions.constEnd()) {
        return it.value();
    }
    if (isExtensionPackWidgetType(type)) {
        return SvgWidgetPackRegistry::instance().widgetDefinition(type);
    }
    return {};
}

bool isIndustrialCategory(WidgetCategory category)
{
    return category == WidgetCategory::IndustrialEquipment || category == WidgetCategory::IndustrialInstrument ||
           category == WidgetCategory::AutomotiveElectronics || category == WidgetCategory::ElectronicsDiy ||
           category == WidgetCategory::EmbeddedSystems;
}

bool usesIndustrialPointInputs(QStringView typeName, const QJsonObject &properties)
{
    return (typeName == QLatin1String("DcPowerSupply") || typeName == QLatin1String("BmsCellMatrix")) &&
           properties.value(QStringLiteral("inputSource")).toString() == QStringLiteral("工程数据点"); // i18n: value
}

IndustrialCapabilities industrialCapabilities(const QString &type, QStringView feedbackMode)
{
    return capabilitiesOf(industrialDefinition(type), feedbackMode);
}

bool industrialLimitsValid(double low, double high) { return std::isfinite(low) && std::isfinite(high) && low < high; }

QString validateIndustrialStateMap(const QJsonValue &rules, int maxState)
{
    if (rules.isUndefined() || rules.isNull())
        return {};
    if (!rules.isArray())
        return tr("状态码映射必须是规则列表");
    const auto array = rules.toArray();
    for (qsizetype i = 0; i < array.size(); ++i) {
        if (!array.at(i).isObject())
            return tr("第 %1 条状态映射规则格式无效").arg(i + 1);
        const auto row = array.at(i).toObject();
        const auto matchVal = row.value(QStringLiteral("match"));
        if (!matchVal.isString())
            return tr("第 %1 条状态映射缺少匹配条件").arg(i + 1);
        const auto clauses = splitMatchClauses(matchVal.toString());
        if (clauses.isEmpty())
            return tr("第 %1 条状态映射缺少匹配条件").arg(i + 1);
        for (const auto &clause : clauses) {
            QString err;
            if (!matchClauseValid(clause, &err))
                return tr("第 %1 条规则：%2").arg(i + 1).arg(err);
        }
        const auto stateVal = row.value(QStringLiteral("state"));
        if (!stateVal.isDouble() || std::floor(stateVal.toDouble()) != stateVal.toDouble())
            return tr("第 %1 条状态映射的目标状态无效").arg(i + 1);
        const int state = stateVal.toInt();
        if (state < -1 || state > maxState)
            return tr("第 %1 条状态映射的目标状态超出范围（允许 -1 至 %2）").arg(i + 1).arg(maxState);
        const auto labelVal = row.value(QStringLiteral("label"));
        if (!labelVal.isUndefined() && !labelVal.isString())
            return tr("第 %1 条状态映射的自定义文字必须是文本").arg(i + 1);
        const auto colorVal = row.value(QStringLiteral("color"));
        if (!colorVal.isUndefined()) {
            if (!colorVal.isString())
                return tr("第 %1 条状态映射的颜色格式无效").arg(i + 1);
            const QString color = colorVal.toString().trimmed();
            if (!color.isEmpty() && !isValidHexColor(color))
                return tr("第 %1 条状态映射的颜色无效：%2（需 #RRGGBB）").arg(i + 1).arg(color);
        }
    }
    return {};
}

std::optional<IndustrialStateMapHit> evaluateIndustrialStateMap(const QJsonArray &rules, const QVariant &raw,
                                                                int maxState)
{
    if (rules.isEmpty())
        return std::nullopt;
    std::optional<double> numeric;
    if (raw.typeId() == QMetaType::Bool) {
        numeric = raw.toBool() ? 1.0 : 0.0;
    } else if (raw.typeId() == QMetaType::QString) {
        double parsed = 0;
        if (parseNumberToken(raw.toString(), &parsed))
            numeric = parsed;
    } else {
        numeric = bindingFloat(raw);
    }
    for (const auto &entry : rules) {
        const auto row = entry.toObject();
        const auto clauses = splitMatchClauses(row.value(QStringLiteral("match")).toString());
        for (const auto &clause : clauses) {
            if (matchesClause(clause, raw, numeric)) {
                const int state = row.value(QStringLiteral("state")).toInt(-1);
                if (state < -1 || state > maxState)
                    return IndustrialStateMapHit{-1, {}, {}};
                const QString label = row.value(QStringLiteral("label")).toString().trimmed();
                const QString color = row.value(QStringLiteral("color")).toString().trimmed();
                return IndustrialStateMapHit{state, label, isValidHexColor(color) ? color : QString()};
            }
        }
    }
    return IndustrialStateMapHit{-1, {}, {}};
}

std::optional<int> decodeIndustrialBitValue(const QVariant &raw, int bitWidth, int bitOffset, bool maskHighBits,
                                            bool activeLow)
{
    if (bitWidth <= 0 || bitWidth > 31)
        return std::nullopt;
    const auto number = bindingFloat(raw);
    if (!number)
        return std::nullopt;
    const double v = *number;
    if (!std::isfinite(v) || v < 0.0 || v > 4294967295.0 || std::floor(v) != v)
        return std::nullopt;
    quint64 word = static_cast<quint64>(v);
    const int shift = std::clamp(bitOffset, 0, 31);
    if (shift > 0)
        word >>= shift;
    const quint64 mask = (quint64(1) << bitWidth) - 1;
    if (!maskHighBits && shift == 0 && word > mask)
        return std::nullopt;
    word &= mask;
    if (activeLow)
        word = (~word) & mask;
    return int(word);
}

int sevenSegmentPatternForDigit(int digit, bool decimalPoint)
{
    static constexpr int kDigits[16] = {
        0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07,
        0x7F, 0x6F, 0x77, 0x7C, 0x39, 0x5E, 0x79, 0x71,
    };
    if (digit < 0 || digit > 15)
        return 0;
    return kDigits[digit] | (decimalPoint ? 0x80 : 0);
}

WidgetMeta buildIndustrialWidgetMeta(const QJsonObject &definition)
{
    const auto capabilities = capabilitiesOf(definition, {});
    WidgetMeta meta;
    meta.typeName = definition.value(QStringLiteral("type")).toString();
    const bool timing = meta.typeName == QLatin1String("DigitalTimingChart");
    meta.displayName = definition.value(QStringLiteral("name")).toString(meta.typeName);
    meta.displayNameEn = definition.value(QStringLiteral("en")).toString().trimmed();
    const QHash<QString, WidgetCategory> categories{
        {QStringLiteral("equipment"), WidgetCategory::IndustrialEquipment},
        {QStringLiteral("instrument"), WidgetCategory::IndustrialInstrument},
        {QStringLiteral("automotive"), WidgetCategory::AutomotiveElectronics},
        {QStringLiteral("diy"), WidgetCategory::ElectronicsDiy},
        {QStringLiteral("embedded"), WidgetCategory::EmbeddedSystems}};
    meta.category = categories.value(definition.value(QStringLiteral("group")).toString(),
                                     WidgetCategory::IndustrialInstrument);
    meta.icon = definition.value(QStringLiteral("icon")).toString(QStringLiteral("speed_high"));
    meta.defaultWidth = 160;
    meta.defaultHeight = 140;
    const auto size = definition.value(QStringLiteral("size")).toArray();
    if (size.size() == 2) {
        meta.defaultWidth = size.at(0).toInt(160);
        meta.defaultHeight = size.at(1).toInt(140);
    }
    if (timing) {
        meta.defaultWidth = 480;
        meta.defaultHeight = 300;
    }
    meta.minWidth = 80;
    meta.minHeight = 72;
    const auto stringProp = [](const QString &name, const QString &label, const QJsonValue &value) {
        PropDef prop;
        prop.name = name;
        prop.label = label;
        prop.defaultValue = value;
        return prop;
    };
    const auto choice = [&](const QString &name, const QString &label, const QStringList &options) {
        auto prop = stringProp(name, label, options.first());
        prop.type = PropType::Enum;
        prop.options = options;
        return prop;
    };
    const auto number = [&](const QString &name, const QString &label, double value) {
        auto prop = stringProp(name, label, value);
        prop.type = PropType::Float;
        prop.minimum = -1e12;
        prop.maximum = 1e12;
        return prop;
    };
    const auto toggle = [&](const QString &name, const QString &label, bool value) {
        auto prop = stringProp(name, label, value);
        prop.type = PropType::Bool;
        return prop;
    };
    const auto color = [&](const QString &name, const QString &label, const QString &value) {
        auto prop = stringProp(name, label, value);
        prop.type = PropType::Color;
        return prop;
    };
    const auto arrayProp = [&](const QString &name, const QString &label) {
        auto prop = stringProp(name, label, QJsonArray{});
        return prop;
    };

    meta.properties = {stringProp(QStringLiteral("title"), QString::fromUtf8(QT_TR_NOOP("标题")), meta.displayName)};
    if (capabilities.numericReadout) {
        meta.properties.append(stringProp(QStringLiteral("unit"), QString::fromUtf8(QT_TR_NOOP("单位")),
                                          definition.value(QStringLiteral("unit")).toString()));
    }
    if (!capabilities.structuredInput) {
        auto sample = number(QStringLiteral("value"), QString::fromUtf8(QT_TR_NOOP("设计示意值")),
                             capabilities.sampleDefault);
        sample.bindable = true;
        if (capabilities.sampleMaximum >= 0) {
            sample.type = PropType::Int;
            sample.minimum = 0;
            sample.maximum = capabilities.sampleMaximum;
        } else if (meta.typeName == QLatin1String("RotaryEncoder")) {
            sample.minimum = -9007199254740991.0;
            sample.maximum = 9007199254740991.0;
        }
        meta.properties.append(sample);
    }
    if (capabilities.scale) {
        meta.properties += {
            number(QStringLiteral("minimum"), QString::fromUtf8(QT_TR_NOOP("最小值")),
                   definition.value(QStringLiteral("minimum")).toDouble()),
            number(QStringLiteral("maximum"), QString::fromUtf8(QT_TR_NOOP("最大值")),
                   definition.value(QStringLiteral("maximum")).toDouble(100))};
    }
    if (capabilities.numericReadout) {
        auto decimals = stringProp(QStringLiteral("decimals"), QString::fromUtf8(QT_TR_NOOP("小数位数")),
                                   definition.value(QStringLiteral("decimals")).toInt(1));
        decimals.type = PropType::Int;
        decimals.minimum = 0;
        decimals.maximum = 6;
        meta.properties.append(decimals);
    }
    const auto limits = definition.value(QStringLiteral("limits")).toArray();
    if (limits.size() == 2) {
        auto enabled = toggle(QStringLiteral("showLimits"), QString::fromUtf8(QT_TR_NOOP("显示限值")),
                              definition.value(QStringLiteral("limitsOn")).toBool());
        meta.properties +=
            {enabled,
             number(QStringLiteral("lowLimit"), QString::fromUtf8(QT_TR_NOOP("低限")), limits.at(0).toDouble()),
             number(QStringLiteral("highLimit"), QString::fromUtf8(QT_TR_NOOP("高限")), limits.at(1).toDouble())};
    }
    if (meta.typeName == QLatin1String("FlowPipe")) {
        auto width = number(QStringLiteral("pipeWidth"), QString::fromUtf8(QT_TR_NOOP("管径")), 16);
        width.minimum = 8;
        width.maximum = 26;
        meta.properties +=
            {choice(QStringLiteral("pipeShape"), QString::fromUtf8(QT_TR_NOOP("管道形状")),
                    {QString::fromUtf8(QT_TR_NOOP("弯管")), QString::fromUtf8(QT_TR_NOOP("直管"))}),
             choice(QStringLiteral("pipeDirection"), QString::fromUtf8(QT_TR_NOOP("管道布局")),
                    {QString::fromUtf8(QT_TR_NOOP("正向布局")), QString::fromUtf8(QT_TR_NOOP("镜像布局"))}),
             width};
    }
    if (meta.typeName == QLatin1String("Motor")) {
        meta.properties +=
            {choice(QStringLiteral("feedbackMode"), QString::fromUtf8(QT_TR_NOOP("反馈模式")),
                    {QString::fromUtf8(QT_TR_NOOP("转速")), QString::fromUtf8(QT_TR_NOOP("运行位"))})};
    }
    if (meta.typeName == QLatin1String("Cylinder")) {
        meta.properties +=
            {choice(QStringLiteral("feedbackMode"), QString::fromUtf8(QT_TR_NOOP("反馈模式")),
                    {QString::fromUtf8(QT_TR_NOOP("行程")), QString::fromUtf8(QT_TR_NOOP("端位状态"))})};
    }
    if (capabilities.supportsStateMap || meta.typeName == QLatin1String("Motor") ||
        meta.typeName == QLatin1String("Cylinder")) {
        meta.properties += {
            arrayProp(QStringLiteral("stateMap"), QString::fromUtf8(QT_TR_NOOP("状态码映射")))
                .withHelp("industrial.contract"),
            choice(QStringLiteral("valueFormat"), QString::fromUtf8(QT_TR_NOOP("读值格式")),
                   {QString::fromUtf8(QT_TR_NOOP("仅状态名")), QString::fromUtf8(QT_TR_NOOP("编码与状态"))})};
    }
    if (capabilities.supportsBitAdapt) {
        if (meta.typeName == QLatin1String("SevenSegmentDisplay")) {
            meta.properties.append(
                choice(QStringLiteral("segmentMode"), QString::fromUtf8(QT_TR_NOOP("译码模式")),
                       {QString::fromUtf8(QT_TR_NOOP("原始段码")),
                        QString::fromUtf8(QT_TR_NOOP("十六进制数字(0-F)"))}));
        }
        auto bitOffset = stringProp(QStringLiteral("bitOffset"), QString::fromUtf8(QT_TR_NOOP("位偏移")), 0);
        bitOffset.type = PropType::Int;
        bitOffset.minimum = 0;
        bitOffset.maximum = 31;
        meta.properties += {
            bitOffset,
            toggle(QStringLiteral("maskHighBits"), QString::fromUtf8(QT_TR_NOOP("忽略高位")), false),
            choice(QStringLiteral("activeLevel"), QString::fromUtf8(QT_TR_NOOP("有效电平")),
                   {QString::fromUtf8(QT_TR_NOOP("高电平有效")), QString::fromUtf8(QT_TR_NOOP("低电平有效"))})};
    }
    if (meta.typeName == QLatin1String("DcPowerSupply")) {
        meta.properties += {
            choice(QStringLiteral("inputSource"), QString::fromUtf8(QT_TR_NOOP("数据来源")),
                   {QString::fromUtf8(QT_TR_NOOP("JSON复合输入")), QString::fromUtf8(QT_TR_NOOP("工程数据点"))})
                .withHelp("industrial.contract"),
            stringProp(QStringLiteral("voltagePoint"), QString::fromUtf8(QT_TR_NOOP("电压数据点")), QString()),
            stringProp(QStringLiteral("currentPoint"), QString::fromUtf8(QT_TR_NOOP("电流数据点")), QString()),
            stringProp(QStringLiteral("modePoint"), QString::fromUtf8(QT_TR_NOOP("稳压/恒流点")), QString()),
            choice(QStringLiteral("ccModeRule"), QString::fromUtf8(QT_TR_NOOP("恒流(CC)判定")),
                   {QString::fromUtf8(QT_TR_NOOP("非零为CC(恒流)")),
                    QString::fromUtf8(QT_TR_NOOP("零为CC(恒流)"))})};
    }
    if (meta.typeName == QLatin1String("BmsCellMatrix")) {
        meta.properties += {
            choice(QStringLiteral("inputSource"), QString::fromUtf8(QT_TR_NOOP("数据来源")),
                   {QString::fromUtf8(QT_TR_NOOP("JSON复合输入")), QString::fromUtf8(QT_TR_NOOP("工程数据点"))})
                .withHelp("industrial.contract"),
            arrayProp(QStringLiteral("cellPoints"), QString::fromUtf8(QT_TR_NOOP("单体数据点"))),
            choice(QStringLiteral("cellUnit"), QString::fromUtf8(QT_TR_NOOP("输入单位")),
                   {QStringLiteral("V"), QStringLiteral("mV")}),
            toggle(QStringLiteral("showLimits"), QString::fromUtf8(QT_TR_NOOP("显示限值")), false),
            number(QStringLiteral("lowLimit"), QString::fromUtf8(QT_TR_NOOP("低限")), 2.8),
            number(QStringLiteral("highLimit"), QString::fromUtf8(QT_TR_NOOP("高限")), 4.2)};
    }
    if (capabilities.rotatable) {
        meta.properties += {
            choice(QStringLiteral("graphicRotation"), QString::fromUtf8(QT_TR_NOOP("图形旋转")),
                   {QStringLiteral("0°"), QStringLiteral("90°"), QStringLiteral("180°"), QStringLiteral("270°")}),
            toggle(QStringLiteral("graphicMirror"), QString::fromUtf8(QT_TR_NOOP("水平镜像")), false)};
    }
    if (capabilities.switchgearColors) {
        meta.properties.append(
            choice(QStringLiteral("colorConvention"), QString::fromUtf8(QT_TR_NOOP("状态配色")),
                   {QString::fromUtf8(QT_TR_NOOP("通用工业(绿合/红分)")),
                    QString::fromUtf8(QT_TR_NOOP("电力继保(红合/绿分)"))}));
    }
    if (capabilities.hasMediumColor) {
        meta.properties.append(
            color(QStringLiteral("mediumColor"), QString::fromUtf8(QT_TR_NOOP("介质颜色")), QString()));
    }
    if (capabilities.animatable) {
        meta.properties.append(
            toggle(QStringLiteral("animate"), QString::fromUtf8(QT_TR_NOOP("运行动效")), true));
    }
    if (capabilities.blinkable) {
        meta.properties.append(
            toggle(QStringLiteral("blinkActive"), QString::fromUtf8(QT_TR_NOOP("激活闪烁")), false));
    }

    if (meta.typeName == QLatin1String("StatusWordPanel") || timing)
        meta.properties.append(stringProp(QStringLiteral("bitProfile"), QString::fromUtf8(QT_TR_NOOP("位配置")),
                                          QStringLiteral("default")));
    else if (meta.typeName == QLatin1String("RotaryEncoder")) {
        auto pulses = number(QStringLiteral("pulsesPerTurn"), QString::fromUtf8(QT_TR_NOOP("每圈脉冲")), 1024);
        pulses.minimum = 1;
        pulses.maximum = 9007199254740991.0;
        meta.properties.append(pulses);
    }
    const auto offset = [&](const QString &name, const QString &label, int value) {
        auto prop = number(name, label, value);
        prop.type = PropType::Int;
        prop.minimum = -2000;
        prop.maximum = 2000;
        return prop;
    };
    meta.properties +=
        {toggle(QStringLiteral("showTitle"), QString::fromUtf8(QT_TR_NOOP("显示标题")), true),
         toggle(QStringLiteral("showValue"), QString::fromUtf8(QT_TR_NOOP("显示读值")), true)};
    if (!timing) {
        meta.properties +=
            {choice(QStringLiteral("textLayout"), QString::fromUtf8(QT_TR_NOOP("文字定位")),
                    {QString::fromUtf8(QT_TR_NOOP("图形周围")), QString::fromUtf8(QT_TR_NOOP("中心偏移"))})
                 .withHelp("industrial.text-layout"),
             offset(QStringLiteral("titleOffsetX"), QString::fromUtf8(QT_TR_NOOP("标题水平偏移")), 0),
             offset(QStringLiteral("titleOffsetY"), QString::fromUtf8(QT_TR_NOOP("标题垂直偏移")), -50),
             offset(QStringLiteral("valueOffsetX"), QString::fromUtf8(QT_TR_NOOP("读值水平偏移")), 0),
             offset(QStringLiteral("valueOffsetY"), QString::fromUtf8(QT_TR_NOOP("读值垂直偏移")), 0),
             toggle(QStringLiteral("textPositionLocked"), QString::fromUtf8(QT_TR_NOOP("锁定文字位置")), false),
             toggle(QStringLiteral("showToolTip"), QString::fromUtf8(QT_TR_NOOP("悬浮读值")), false)};
    }
    if (meta.typeName == QLatin1String("TractionBattery")) {
        const auto percent = [&](const QString &name, const QString &label, double value) {
            auto prop = number(name, label, value);
            prop.minimum = 0;
            prop.maximum = 100;
            return prop;
        };
        meta.properties +=
            {toggle(QStringLiteral("chargeColors"), QString::fromUtf8(QT_TR_NOOP("电量分段变色")), false)
                 .withHelp("display.threshold"),
             percent(QStringLiteral("chargeLow"), QString::fromUtf8(QT_TR_NOOP("低电量上限(%)")), 20),
             percent(QStringLiteral("chargeWarning"), QString::fromUtf8(QT_TR_NOOP("预警电量上限(%)")), 40),
             color(QStringLiteral("chargeLowColor"), QString::fromUtf8(QT_TR_NOOP("低电量颜色")),
                   QStringLiteral("#e55252")),
             color(QStringLiteral("chargeWarningColor"), QString::fromUtf8(QT_TR_NOOP("预警颜色")),
                   QStringLiteral("#e8b643")),
             color(QStringLiteral("chargeNormalColor"), QString::fromUtf8(QT_TR_NOOP("正常颜色")),
                   QStringLiteral("#3dbd84"))};
    }
    return meta;
}

QList<WidgetMeta> industrialWidgets()
{
    QList<WidgetMeta> result;
    for (const auto &item : industrialCatalog()) {
        result.append(buildIndustrialWidgetMeta(item.toObject()));
    }
    std::stable_sort(result.begin(), result.end(),
                     [](const WidgetMeta &a, const WidgetMeta &b) { return a.category < b.category; });
    return result;
}
} // namespace fhmi
