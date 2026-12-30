#include "core/ads_protocol.h"

#include "core/binding.h"
#include "core/project.h"
#include "core/project_logic.h"
#include "core/widget_meta.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QLocale>
#include <QtCore/QSet>
#include <QtCore/QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace fhmi::Ads {
namespace {

QString tr(const char *source) { return QCoreApplication::translate("fhmi", source); }

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool integerField(const QJsonObject &object, const char *key, int fallback, int lo, int hi, int *out)
{
    const auto value = object.value(QLatin1String(key));
    if (value.isUndefined() || value.isNull()) {
        *out = fallback;
        return true;
    }
    if (!value.isDouble() || !std::isfinite(value.toDouble()) || value.toDouble() != std::floor(value.toDouble()) ||
        value.toDouble() < lo || value.toDouble() > hi)
        return false;
    *out = value.toInt();
    return true;
}

bool isValidHost(const QString &host)
{
    if (host.isEmpty() || host.size() > 253)
        return false;
    for (QChar ch : host) {
        if (ch.isSpace() || ch.unicode() < 0x20 || ch == QLatin1Char('/') || ch == QLatin1Char('\\'))
            return false;
    }
    return true;
}

bool parseStrictUint(QStringView text, int base, quint64 *out)
{
    if (text.isEmpty())
        return false;
    quint64 value = 0;
    for (QChar ch : text) {
        int digit = -1;
        if (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
            digit = ch.unicode() - '0';
        else if (base == 16 && ch >= QLatin1Char('A') && ch <= QLatin1Char('F'))
            digit = 10 + (ch.unicode() - 'A');
        else if (base == 16 && ch >= QLatin1Char('a') && ch <= QLatin1Char('f'))
            digit = 10 + (ch.unicode() - 'a');
        if (digit < 0 || digit >= base)
            return false;
        if (value > (std::numeric_limits<quint64>::max() - quint64(digit)) / quint64(base))
            return false;
        value = value * quint64(base) + quint64(digit);
    }
    if (out)
        *out = value;
    return true;
}

bool parseDecOrHexUint32(QStringView text, quint32 *out)
{
    if (text.isEmpty())
        return false;
    quint64 val = 0;
    if (text.startsWith(u"0x") || text.startsWith(u"0X")) {
        if (!parseStrictUint(text.mid(2), 16, &val))
            return false;
    } else {
        if (!parseStrictUint(text, 10, &val))
            return false;
    }
    if (val > std::numeric_limits<quint32>::max())
        return false;
    if (out)
        *out = static_cast<quint32>(val);
    return true;
}

bool parseOctets(QStringView text, int expectedCount, quint8 *out)
{
    if (text.isEmpty())
        return false;
    int count = 0;
    qsizetype pos = 0;
    while (pos <= text.size()) {
        if (count >= expectedCount)
            return false;
        qsizetype dot = text.indexOf(QLatin1Char('.'), pos);
        const QStringView part = (dot < 0) ? text.mid(pos) : text.mid(pos, dot - pos);
        quint64 val = 0;
        if (part.isEmpty() || part.size() > 3 || !parseStrictUint(part, 10, &val) || val > 255)
            return false;
        out[count++] = static_cast<quint8>(val);
        if (dot < 0)
            break;
        pos = dot + 1;
        if (pos == text.size())
            return false; // trailing dot
    }
    return count == expectedCount;
}

void appendLe16(QByteArray &buf, quint16 v)
{
    char raw[2];
    qToLittleEndian(v, raw);
    buf.append(raw, 2);
}

void appendLe32(QByteArray &buf, quint32 v)
{
    char raw[4];
    qToLittleEndian(v, raw);
    buf.append(raw, 4);
}

void appendLe64(QByteArray &buf, quint64 v)
{
    char raw[8];
    qToLittleEndian(v, raw);
    buf.append(raw, 8);
}

bool parseSignedInteger(const QVariant &raw, qint64 lo, qint64 hi, qint64 *out)
{
    if (raw.typeId() == QMetaType::Bool)
        return false;
    switch (raw.typeId()) {
    case QMetaType::Char:
    case QMetaType::SChar:
    case QMetaType::Short:
    case QMetaType::Int:
    case QMetaType::Long:
    case QMetaType::LongLong: {
        const qint64 v = raw.toLongLong();
        if (v < lo || v > hi)
            return false;
        *out = v;
        return true;
    }
    case QMetaType::UChar:
    case QMetaType::UShort:
    case QMetaType::UInt:
    case QMetaType::ULong:
    case QMetaType::ULongLong: {
        const quint64 v = raw.toULongLong();
        if (hi < 0 || v > static_cast<quint64>(hi))
            return false;
        *out = static_cast<qint64>(v);
        return true;
    }
    default:
        break;
    }
    const QString text = raw.toString().trimmed();
    if (text.isEmpty())
        return false;
    bool ok = false;
    const qint64 parsed = QLocale::c().toLongLong(text, &ok);
    if (ok && parsed >= lo && parsed <= hi) {
        *out = parsed;
        return true;
    }
    const double d = QLocale::c().toDouble(text, &ok);
    constexpr double kMaxExactDoubleInt = 9007199254740992.0;
    if (ok && std::isfinite(d) && std::trunc(d) == d && d >= -kMaxExactDoubleInt && d <= kMaxExactDoubleInt) {
        const qint64 v = static_cast<qint64>(d);
        if (v >= lo && v <= hi) {
            *out = v;
            return true;
        }
    }
    return false;
}

bool parseUnsignedInteger(const QVariant &raw, quint64 hi, quint64 *out)
{
    if (raw.typeId() == QMetaType::Bool)
        return false;
    switch (raw.typeId()) {
    case QMetaType::Char:
    case QMetaType::SChar:
    case QMetaType::Short:
    case QMetaType::Int:
    case QMetaType::Long:
    case QMetaType::LongLong: {
        const qint64 v = raw.toLongLong();
        if (v < 0 || static_cast<quint64>(v) > hi)
            return false;
        *out = static_cast<quint64>(v);
        return true;
    }
    case QMetaType::UChar:
    case QMetaType::UShort:
    case QMetaType::UInt:
    case QMetaType::ULong:
    case QMetaType::ULongLong: {
        const quint64 v = raw.toULongLong();
        if (v > hi)
            return false;
        *out = v;
        return true;
    }
    default:
        break;
    }
    const QString text = raw.toString().trimmed();
    if (text.isEmpty() || text.startsWith(QLatin1Char('-')))
        return false;
    bool ok = false;
    const quint64 parsed = QLocale::c().toULongLong(text, &ok);
    if (ok && parsed <= hi) {
        *out = parsed;
        return true;
    }
    const double d = QLocale::c().toDouble(text, &ok);
    constexpr double kMaxExactDoubleInt = 9007199254740992.0;
    if (ok && std::isfinite(d) && std::trunc(d) == d && d >= 0.0 && d <= kMaxExactDoubleInt) {
        const quint64 v = static_cast<quint64>(d);
        if (v <= hi) {
            *out = v;
            return true;
        }
    }
    return false;
}

bool bindsAds(const QJsonObject &widget, const WidgetMeta *meta)
{
    return meta && !meta->bindProperty().isEmpty() &&
           widgetReadsStoredBinding(*meta, widget.value(QStringLiteral("properties")).toObject()) &&
           widget.value(QStringLiteral("binding")).toObject().value(QStringLiteral("parseMode")).toString() ==
               ParseMode::Ads;
}

bool sendsAds(const QJsonObject &props, const WidgetMeta *meta)
{
    return meta && meta->prop(QStringLiteral("commandMode")) && widgetSendsCommands(meta->typeName, props) &&
           props.value(QStringLiteral("commandMode")).toString() == ParseMode::Ads;
}

} // namespace

bool parseNetId(QStringView text, NetId *out, QString *error)
{
    if (text.isEmpty())
        return fail(error, tr("AmsNetId 不能为空，格式应为 6 段 0–255 十进制数（如 192.168.1.10.1.1）"));
    NetId parsed{};
    if (!parseOctets(text, 6, parsed.data()))
        return fail(error, tr("AmsNetId 格式无效：%1（应为 6 段 0–255，如 192.168.1.10.1.1）").arg(text.toString()));
    if (out)
        *out = parsed;
    return true;
}

QString formatNetId(const NetId &netId)
{
    return QStringLiteral("%1.%2.%3.%4.%5.%6")
        .arg(netId[0])
        .arg(netId[1])
        .arg(netId[2])
        .arg(netId[3])
        .arg(netId[4])
        .arg(netId[5]);
}

NetId deriveNetIdFromIpv4(const QString &hostOrIp, quint8 fifth, quint8 sixth)
{
    const QString trimmed = hostOrIp.trimmed();
    quint8 ip[4]{};
    if (parseOctets(trimmed, 4, ip))
        return NetId{ip[0], ip[1], ip[2], ip[3], fifth, sixth};
    return NetId{127, 0, 0, 1, fifth, sixth};
}

QStringList dataTypes()
{
    return {QStringLiteral("bool"),   QStringLiteral("int8"),    QStringLiteral("uint8"),  QStringLiteral("int16"),
            QStringLiteral("uint16"), QStringLiteral("int32"),   QStringLiteral("uint32"), QStringLiteral("int64"),
            QStringLiteral("uint64"), QStringLiteral("float32"), QStringLiteral("float64"), QStringLiteral("string")};
}

QStringList accessModes()
{
    return {QStringLiteral("RW"), QStringLiteral("R"), QStringLiteral("W")};
}

int integerBitWidth(QStringView dataType)
{
    if (dataType == u"int8" || dataType == u"uint8")
        return 8;
    if (dataType == u"int16" || dataType == u"uint16")
        return 16;
    if (dataType == u"int32" || dataType == u"uint32")
        return 32;
    if (dataType == u"int64" || dataType == u"uint64")
        return 64;
    return 0;
}

bool parseAddress(QStringView raw, Address *out, QString *error)
{
    const QString text = raw.trimmed().toString();
    if (text.isEmpty())
        return fail(error, tr("请填写倍福 ADS 符号路径或直接地址（如 MAIN.fMotorSpeed、%MB10、%MX10.3 或 0x4020:10）"));

    // 1. IEC 61131-3 shorthand: %MBn, %MWn, %MDn, %MXn.b, %IBn, %IWn, %IDn, %IXn.b, %QBn, %QWn, %QDn, %QXn.b
    if (text.startsWith(QLatin1Char('%'))) {
        if (text.size() < 4)
            return fail(error, tr("倍福 ADS IEC 地址格式无效：%1").arg(text));
        const QChar areaCh = text.at(1).toUpper();
        const QChar sizeCh = text.at(2).toUpper();
        const QString rest = text.mid(3);

        quint32 baseGroup = 0;
        quint32 bitGroup = 0;
        if (areaCh == QLatin1Char('M')) {
            baseGroup = IdxGrpPlcMemory;
            bitGroup = IdxGrpPlcMemoryBit;
        } else if (areaCh == QLatin1Char('I')) {
            baseGroup = IdxGrpInput;
            bitGroup = IdxGrpInputBit;
        } else if (areaCh == QLatin1Char('Q')) {
            baseGroup = IdxGrpOutput;
            bitGroup = IdxGrpOutputBit;
        } else {
            return fail(error, tr("不支持的倍福 ADS IEC 区域：%1（仅支持 %%M、%%I、%%Q）").arg(text));
        }

        if (sizeCh == QLatin1Char('X')) {
            const qsizetype dot = rest.indexOf(QLatin1Char('.'));
            if (dot <= 0 || dot + 1 >= rest.size())
                return fail(error, tr("倍福 ADS 位地址格式须为 %%MX字节.位（位 0–7）：%1").arg(text));
            quint64 byteOff = 0;
            quint64 bitOff = 0;
            if (!parseStrictUint(QStringView(rest).left(dot), 10, &byteOff) ||
                !parseStrictUint(QStringView(rest).mid(dot + 1), 10, &bitOff) || bitOff > 7)
                return fail(error, tr("倍福 ADS 位地址偏移或位号无效（位须为 0–7）：%1").arg(text));
            if (byteOff > (std::numeric_limits<quint32>::max() - bitOff) / 8ULL)
                return fail(error, tr("倍福 ADS 位地址偏移超出 32 位范围：%1").arg(text));
            Address parsed;
            parsed.isSymbolic = false;
            parsed.indexGroup = bitGroup;
            parsed.indexOffset = static_cast<quint32>(byteOff * 8ULL + bitOff);
            parsed.isBit = true;
            parsed.bitIndex = -1;
            parsed.canonical = QLatin1Char('%') + QStringLiteral("%1X%2.%3").arg(areaCh).arg(byteOff).arg(bitOff);
            if (out)
                *out = std::move(parsed);
            return true;
        }

        if (sizeCh == QLatin1Char('B') || sizeCh == QLatin1Char('W') || sizeCh == QLatin1Char('D')) {
            const quint32 stride = (sizeCh == QLatin1Char('W')) ? 2u : (sizeCh == QLatin1Char('D') ? 4u : 1u);
            quint64 elemIndex = 0;
            if (!parseStrictUint(rest, 10, &elemIndex) ||
                elemIndex > static_cast<quint64>(std::numeric_limits<quint32>::max() / stride))
                return fail(error, tr("倍福 ADS IEC 字节偏移无效或超出范围：%1").arg(text));
            Address parsed;
            parsed.isSymbolic = false;
            parsed.indexGroup = baseGroup;
            parsed.indexOffset = static_cast<quint32>(elemIndex) * stride;
            parsed.isBit = false;
            parsed.bitIndex = -1;
            parsed.canonical = QLatin1Char('%') + QStringLiteral("%1%2%3").arg(areaCh).arg(sizeCh).arg(elemIndex);
            if (out)
                *out = std::move(parsed);
            return true;
        }

        return fail(error, tr("不支持的倍福 ADS IEC 宽度标识：%1（仅支持 B、W、D、X）").arg(text));
    }

    // 2. Direct IndexGroup:IndexOffset[.bit]
    const qsizetype colon = text.indexOf(QLatin1Char(':'));
    if (colon >= 0) {
        if (text.indexOf(QLatin1Char(':'), colon + 1) >= 0)
            return fail(error, tr("倍福 ADS 直接地址格式无效：%1").arg(text));
        const QStringView grpPart = QStringView(text).left(colon);
        QStringView offPart = QStringView(text).mid(colon + 1);
        int bitIndex = -1;
        const qsizetype dot = offPart.indexOf(QLatin1Char('.'));
        if (dot >= 0) {
            const QStringView bitPart = offPart.mid(dot + 1);
            offPart = offPart.left(dot);
            quint64 b = 0;
            if (!parseStrictUint(bitPart, 10, &b) || b > 7)
                return fail(error, tr("倍福 ADS 直接地址位号须为 0–7：%1").arg(text));
            bitIndex = static_cast<int>(b);
        }
        quint32 grp = 0;
        quint32 off = 0;
        if (!parseDecOrHexUint32(grpPart, &grp) || !parseDecOrHexUint32(offPart, &off))
            return fail(error, tr("倍福 ADS IndexGroup 或 IndexOffset 无效：%1").arg(text));

        const bool isBitGroup =
            (grp == IdxGrpPlcMemoryBit || grp == IdxGrpInputBit || grp == IdxGrpOutputBit);
        if (isBitGroup && bitIndex >= 0)
            return fail(error, tr("倍福 ADS 位 IndexGroup (0x%1) 不支持额外的 .bit 后缀：%2")
                                   .arg(QString::number(grp, 16).toUpper(), text));

        Address parsed;
        parsed.isSymbolic = false;
        parsed.indexGroup = grp;
        parsed.indexOffset = off;
        parsed.isBit = isBitGroup || (bitIndex >= 0);
        parsed.bitIndex = bitIndex;
        parsed.canonical = QStringLiteral("0x%1:%2").arg(QString::number(grp, 16).toUpper()).arg(off);
        if (bitIndex >= 0)
            parsed.canonical += QLatin1Char('.') + QString::number(bitIndex);
        if (out)
            *out = std::move(parsed);
        return true;
    }

    // 3. TwinCAT symbolic path
    if (text.size() > 255)
        return fail(error, tr("倍福 ADS 符号路径长度不能超过 255 个字符"));
    for (QChar ch : text) {
        const char16_t u = ch.unicode();
        if (u < 0x21 || u == 0x7F || ch.isSpace() || ch == QLatin1Char(':') || ch == QLatin1Char('%'))
            return fail(error, tr("倍福 ADS 符号路径包含无效字符：%1").arg(text));
    }

    Address parsed;
    parsed.isSymbolic = true;
    parsed.symbolName = text;
    parsed.isBit = false;
    parsed.bitIndex = -1;
    parsed.canonical = text;
    if (out)
        *out = std::move(parsed);
    return true;
}

quint32 Point::wireByteSize() const
{
    if (address.isBit || dataType == QLatin1String("bool") || dataType == QLatin1String("int8") ||
        dataType == QLatin1String("uint8"))
        return 1;
    if (dataType == QLatin1String("int16") || dataType == QLatin1String("uint16"))
        return 2;
    if (dataType == QLatin1String("int32") || dataType == QLatin1String("uint32") ||
        dataType == QLatin1String("float32"))
        return 4;
    if (dataType == QLatin1String("int64") || dataType == QLatin1String("uint64") ||
        dataType == QLatin1String("float64"))
        return 8;
    if (dataType == QLatin1String("string"))
        return static_cast<quint32>(std::clamp(stringLen, 1, 255) + 1);
    return 4;
}

QString Point::sampleAddress() const
{
    QString base = address.canonical;
    if (dataType != QLatin1String("float32"))
        base += QStringLiteral("|t:") + dataType;
    if (dataType == QLatin1String("string") && stringLen != 80)
        base += QStringLiteral("|len:") + QString::number(std::clamp(stringLen, 1, 255));
    if (scale != 1.0 || offset != 0.0) {
        const double normOffset = (offset == 0.0) ? 0.0 : offset;
        base += QStringLiteral("|s:") + QString::number(scale, 'g', 15) + QStringLiteral("|o:") +
                QString::number(normOffset, 'g', 15);
    }
    return base;
}

QString Point::key() const
{
    return sampleAddress() + QLatin1Char('|') + dataType + QLatin1Char('|') + QString::number(periodMs);
}

std::optional<Config> config(const QJsonObject &props, QString *error)
{
    Config out;
    const auto bad = [&](const QString &msg) -> std::optional<Config> {
        fail(error, msg);
        return std::nullopt;
    };

    for (const char *key : {"host", "targetNetId", "sourceNetId"}) {
        if (props.contains(QLatin1String(key)) && !props.value(QLatin1String(key)).isString())
            return bad(tr("倍福 ADS 连接字符串参数类型无效"));
    }

    out.host = props.value(QStringLiteral("host")).toString(out.host).trimmed();
    if (!isValidHost(out.host))
        return bad(tr("倍福 ADS 主机地址无效"));

    const auto validateNetIdField = [&](const char *key, QString &target) -> bool {
        const QString val = props.value(QLatin1String(key)).toString(QStringLiteral("auto")).trimmed();
        if (val.isEmpty() || val.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0) {
            target = QStringLiteral("auto");
            return true;
        }
        NetId parsed{};
        if (!parseNetId(val, &parsed, error))
            return false;
        target = formatNetId(parsed);
        return true;
    };
    if (!validateNetIdField("targetNetId", out.targetNetId) || !validateNetIdField("sourceNetId", out.sourceNetId))
        return std::nullopt;

    if (!integerField(props, "port", DefaultTcpPort, 1, 65535, &out.port) ||
        !integerField(props, "amsPort", DefaultAmsPort, 1, 65535, &out.amsPort) ||
        !integerField(props, "sourcePort", DefaultSourcePort, 1, 65535, &out.sourcePort) ||
        !integerField(props, "periodMs", 250, 10, 60000, &out.periodMs) ||
        !integerField(props, "timeoutMs", 1500, 50, 60000, &out.timeoutMs) ||
        !integerField(props, "reconnectIntervalMs", 2000, 200, 60000, &out.reconnectIntervalMs))
        return bad(tr("倍福 ADS 端口、AMS 端口或周期参数超出允许范围"));

    for (const char *key : {"autoConnect", "autoReconnect"}) {
        if (props.contains(QLatin1String(key)) && !props.value(QLatin1String(key)).isBool())
            return bad(tr("倍福 ADS 布尔配置项类型无效"));
    }
    out.autoConnect = props.value(QStringLiteral("autoConnect")).toBool(false);
    out.autoReconnect = props.value(QStringLiteral("autoReconnect")).toBool(true);
    return out;
}

std::optional<Point> point(const QJsonObject &obj, QString *error)
{
    Point out;
    const auto addrVal = obj.value(QStringLiteral("address"));
    if (!addrVal.isString() || !parseAddress(addrVal.toString(), &out.address, error)) {
        if (error && error->isEmpty())
            *error = tr("请填写有效的倍福 ADS 符号路径或地址");
        return std::nullopt;
    }

    const auto typeVal = obj.value(QStringLiteral("dataType"));
    if (!typeVal.isUndefined() && !typeVal.isString()) {
        fail(error, tr("倍福 ADS 数据类型必须是文本"));
        return std::nullopt;
    }
    const QString fallbackType = out.address.isBit ? QStringLiteral("bool") : QStringLiteral("float32");
    out.dataType = typeVal.toString(fallbackType);
    if (out.dataType.isEmpty())
        out.dataType = fallbackType;
    if (!dataTypes().contains(out.dataType)) {
        fail(error, tr("不支持的倍福 ADS 数据类型：%1").arg(out.dataType));
        return std::nullopt;
    }
    if (out.address.isBit && out.dataType != QLatin1String("bool")) {
        fail(error, tr("倍福 ADS 位地址 %1 只能使用 bool 数据类型").arg(out.address.canonical));
        return std::nullopt;
    }

    if (!integerField(obj, "stringLen", 80, 1, 255, &out.stringLen)) {
        fail(error, tr("倍福 ADS 字符串长度须为 1–255"));
        return std::nullopt;
    }

    const auto scaleVal = obj.value(QStringLiteral("scale"));
    if (!scaleVal.isUndefined() && !scaleVal.isNull()) {
        if (!scaleVal.isDouble() || !std::isfinite(scaleVal.toDouble()) || std::abs(scaleVal.toDouble()) <= 1e-15) {
            fail(error, tr("倍福 ADS 缩放系数必须为有限非零数值"));
            return std::nullopt;
        }
        out.scale = scaleVal.toDouble();
    }

    const auto offsetVal = obj.value(QStringLiteral("offset"));
    if (!offsetVal.isUndefined() && !offsetVal.isNull()) {
        if (!offsetVal.isDouble() || !std::isfinite(offsetVal.toDouble())) {
            fail(error, tr("倍福 ADS 偏移量必须为有限数值"));
            return std::nullopt;
        }
        out.offset = offsetVal.toDouble();
    }

    if (!integerField(obj, "periodMs", 0, 0, 60000, &out.periodMs)) {
        fail(error, tr("倍福 ADS 采集周期须为 0–60000 毫秒"));
        return std::nullopt;
    }

    const auto accessVal = obj.value(QStringLiteral("access"));
    if (!accessVal.isUndefined() && !accessVal.isString()) {
        fail(error, tr("倍福 ADS 读写权限必须是文本"));
        return std::nullopt;
    }
    out.access = accessVal.toString(QStringLiteral("RW"));
    if (out.access.isEmpty())
        out.access = QStringLiteral("RW");
    if (!accessModes().contains(out.access)) {
        fail(error, tr("倍福 ADS 读写权限只能为 RW、R 或 W"));
        return std::nullopt;
    }
    return out;
}

QJsonObject pointJson(const Point &pt)
{
    QJsonObject obj{
        {QStringLiteral("address"), pt.address.canonical},
        {QStringLiteral("dataType"), pt.dataType},
        {QStringLiteral("periodMs"), pt.periodMs},
        {QStringLiteral("access"), pt.access},
    };
    if (pt.dataType == QLatin1String("string"))
        obj.insert(QStringLiteral("stringLen"), pt.stringLen);
    if (pt.scale != 1.0)
        obj.insert(QStringLiteral("scale"), pt.scale);
    if (pt.offset != 0.0)
        obj.insert(QStringLiteral("offset"), pt.offset);
    return obj;
}

QString pointSummary(const Point &pt)
{
    QString text = QStringLiteral("%1 (%2)").arg(pt.address.canonical, pt.dataType);
    if (pt.scale != 1.0 || pt.offset != 0.0)
        text += QStringLiteral(" ×%1+%2").arg(QString::number(pt.scale, 'g', 12), QString::number(pt.offset, 'g', 12));
    return text;
}

QString writeValueProblem(const QJsonObject &settings, const Point &pt, QStringView widgetType)
{
    const auto command = settings.value(QStringLiteral("adsCommand")).toObject();
    QStringList fields;
    if (widgetType == u"PushButton" && settings.value(QStringLiteral("adsInputId")).toString().isEmpty())
        fields = {QStringLiteral("value")};
    else if (widgetType == u"ToggleSwitch")
        fields = {QStringLiteral("onValue"), QStringLiteral("offValue")};
    for (const auto &field : fields) {
        const auto value = command.value(field);
        if (value.isUndefined())
            continue;
        QByteArray bytes;
        QString error;
        if (!encodeValue(pt, value.toVariant(), &bytes, &error))
            return error;
    }
    return {};
}

bool decodeBytes(const Point &pt, const QByteArray &rawBytes, QVariant *out, QString *error)
{
    const uchar *ptr = reinterpret_cast<const uchar *>(rawBytes.constData());
    const bool scaled = (pt.scale != 1.0 || pt.offset != 0.0);

    if (pt.dataType == QLatin1String("string")) {
        if (rawBytes.isEmpty())
            return fail(error, tr("倍福 ADS 字符串数据长度不足"));
        QByteArray slice = rawBytes.left(std::clamp(pt.stringLen, 1, 255));
        const qsizetype nul = slice.indexOf('\0');
        if (nul >= 0)
            slice.truncate(nul);
        if (out)
            *out = QVariant(QString::fromUtf8(slice));
        return true;
    }

    const qsizetype needed = static_cast<qsizetype>(pt.wireByteSize());
    if (rawBytes.size() < needed)
        return fail(error, tr("倍福 ADS 响应数据长度不足（需要 %1 字节，实际 %2 字节）")
                               .arg(needed)
                               .arg(rawBytes.size()));

    if (pt.address.bitIndex >= 0) {
        const bool bitVal = ((ptr[0] >> pt.address.bitIndex) & 1u) != 0;
        if (out)
            *out = QVariant(bitVal);
        return true;
    }
    if (pt.dataType == QLatin1String("bool")) {
        if (out)
            *out = QVariant(ptr[0] != 0);
        return true;
    }

    const auto finishScaled = [&](long double rawVal) -> bool {
        const double result = static_cast<double>(rawVal * static_cast<long double>(pt.scale) +
                                                  static_cast<long double>(pt.offset));
        if (!std::isfinite(result))
            return fail(error, tr("倍福 ADS 数值缩放结果溢出"));
        if (out)
            *out = QVariant(result);
        return true;
    };

    if (pt.dataType == QLatin1String("int8")) {
        const qint8 v = static_cast<qint8>(ptr[0]);
        if (scaled)
            return finishScaled(static_cast<long double>(v));
        if (out)
            *out = QVariant(qlonglong(v));
        return true;
    }
    if (pt.dataType == QLatin1String("uint8")) {
        const quint8 v = ptr[0];
        if (scaled)
            return finishScaled(static_cast<long double>(v));
        if (out)
            *out = QVariant(qlonglong(v));
        return true;
    }
    if (pt.dataType == QLatin1String("int16")) {
        const qint16 v = qFromLittleEndian<qint16>(ptr);
        if (scaled)
            return finishScaled(static_cast<long double>(v));
        if (out)
            *out = QVariant(qlonglong(v));
        return true;
    }
    if (pt.dataType == QLatin1String("uint16")) {
        const quint16 v = qFromLittleEndian<quint16>(ptr);
        if (scaled)
            return finishScaled(static_cast<long double>(v));
        if (out)
            *out = QVariant(qlonglong(v));
        return true;
    }
    if (pt.dataType == QLatin1String("int32")) {
        const qint32 v = qFromLittleEndian<qint32>(ptr);
        if (scaled)
            return finishScaled(static_cast<long double>(v));
        if (out)
            *out = QVariant(qlonglong(v));
        return true;
    }
    if (pt.dataType == QLatin1String("uint32")) {
        const quint32 v = qFromLittleEndian<quint32>(ptr);
        if (scaled)
            return finishScaled(static_cast<long double>(v));
        if (out)
            *out = QVariant(qlonglong(v));
        return true;
    }
    if (pt.dataType == QLatin1String("int64")) {
        const qint64 v = qFromLittleEndian<qint64>(ptr);
        if (scaled)
            return finishScaled(static_cast<long double>(v));
        if (out)
            *out = QVariant(qlonglong(v));
        return true;
    }
    if (pt.dataType == QLatin1String("uint64")) {
        const quint64 v = qFromLittleEndian<quint64>(ptr);
        if (scaled)
            return finishScaled(static_cast<long double>(v));
        if (out)
            *out = (v <= static_cast<quint64>(std::numeric_limits<qint64>::max())) ? QVariant(qlonglong(v))
                                                                                   : QVariant(qulonglong(v));
        return true;
    }
    if (pt.dataType == QLatin1String("float32")) {
        const quint32 bits = qFromLittleEndian<quint32>(ptr);
        float f = 0.0f;
        std::memcpy(&f, &bits, sizeof(f));
        if (!std::isfinite(f))
            return fail(error, tr("倍福 ADS float32 响应为非有限数值"));
        if (scaled)
            return finishScaled(static_cast<long double>(f));
        if (out)
            *out = QVariant(double(f));
        return true;
    }
    if (pt.dataType == QLatin1String("float64")) {
        const quint64 bits = qFromLittleEndian<quint64>(ptr);
        double d = 0.0;
        std::memcpy(&d, &bits, sizeof(d));
        if (!std::isfinite(d))
            return fail(error, tr("倍福 ADS float64 响应为非有限数值"));
        if (scaled)
            return finishScaled(static_cast<long double>(d));
        if (out)
            *out = QVariant(d);
        return true;
    }
    return fail(error, tr("不支持的倍福 ADS 数据类型：%1").arg(pt.dataType));
}

bool encodeValue(const Point &pt, const QVariant &engValue, QByteArray *wireBytesOut, QString *error)
{
    if (!engValue.isValid() || engValue.isNull())
        return fail(error, tr("倍福 ADS 写入值不能为空"));

    QByteArray out;
    if (pt.address.isBit || pt.dataType == QLatin1String("bool")) {
        const auto truth = bindingBoolean(engValue);
        if (!truth)
            return fail(error, tr("倍福 ADS 布尔值需要 true/false 或 1/0"));
        out.append(*truth ? char(1) : char(0));
        if (wireBytesOut)
            *wireBytesOut = std::move(out);
        return true;
    }

    if (pt.dataType == QLatin1String("string")) {
        const int maxLen = std::clamp(pt.stringLen, 1, 255);
        QByteArray utf8 = engValue.toString().toUtf8();
        utf8.truncate(maxLen);
        utf8.resize(maxLen + 1, '\0');
        if (wireBytesOut)
            *wireBytesOut = std::move(utf8);
        return true;
    }

    if (engValue.typeId() == QMetaType::Bool)
        return fail(error, tr("倍福 ADS 写入值必须为有限数值"));

    const bool scaled = (pt.scale != 1.0 || pt.offset != 0.0);
    long double scaledRaw = 0.0L;
    if (scaled) {
        if (!std::isfinite(pt.scale) || std::abs(pt.scale) <= 1e-15 || !std::isfinite(pt.offset))
            return fail(error, tr("倍福 ADS 缩放系数或偏移量无效"));
        const auto num = bindingFloat(engValue);
        if (!num)
            return fail(error, tr("倍福 ADS 写入值必须为有限数值"));
        scaledRaw = (static_cast<long double>(*num) - static_cast<long double>(pt.offset)) /
                    static_cast<long double>(pt.scale);
        if (!std::isfinite(scaledRaw))
            return fail(error, tr("倍福 ADS 逆缩放计算结果溢出"));
    }

    const auto encodeSigned = [&](int bits, qint64 lo, qint64 hi) -> bool {
        qint64 v = 0;
        if (scaled) {
            const long double rounded = std::round(scaledRaw);
            const long double end = std::ldexp(1.0L, bits - 1);
            if (!std::isfinite(rounded) || rounded < -end || rounded >= end)
                return fail(error, tr("倍福 ADS 写入值超出 %1 范围").arg(pt.dataType));
            v = static_cast<qint64>(std::llround(scaledRaw));
        } else {
            if (!parseSignedInteger(engValue, lo, hi, &v))
                return fail(error, tr("倍福 ADS 写入值超出 %1 范围").arg(pt.dataType));
        }
        if (bits == 8)
            out.append(static_cast<char>(static_cast<qint8>(v)));
        else if (bits == 16)
            appendLe16(out, static_cast<quint16>(static_cast<qint16>(v)));
        else if (bits == 32)
            appendLe32(out, static_cast<quint32>(static_cast<qint32>(v)));
        else
            appendLe64(out, static_cast<quint64>(v));
        return true;
    };

    const auto encodeUnsigned = [&](int bits, quint64 hi) -> bool {
        quint64 v = 0;
        if (scaled) {
            const long double rounded = std::round(scaledRaw);
            const long double end = std::ldexp(1.0L, bits);
            if (!std::isfinite(rounded) || rounded < 0.0L || rounded >= end)
                return fail(error, tr("倍福 ADS 写入值超出 %1 范围").arg(pt.dataType));
            v = static_cast<quint64>(rounded);
        } else {
            if (!parseUnsignedInteger(engValue, hi, &v))
                return fail(error, tr("倍福 ADS 写入值超出 %1 范围").arg(pt.dataType));
        }
        if (bits == 8)
            out.append(static_cast<char>(static_cast<quint8>(v)));
        else if (bits == 16)
            appendLe16(out, static_cast<quint16>(v));
        else if (bits == 32)
            appendLe32(out, static_cast<quint32>(v));
        else
            appendLe64(out, v);
        return true;
    };

    if (pt.dataType == QLatin1String("int8")) {
        if (!encodeSigned(8, -128, 127))
            return false;
    } else if (pt.dataType == QLatin1String("uint8")) {
        if (!encodeUnsigned(8, 255))
            return false;
    } else if (pt.dataType == QLatin1String("int16")) {
        if (!encodeSigned(16, -32768, 32767))
            return false;
    } else if (pt.dataType == QLatin1String("uint16")) {
        if (!encodeUnsigned(16, 65535))
            return false;
    } else if (pt.dataType == QLatin1String("int32")) {
        if (!encodeSigned(32, std::numeric_limits<qint32>::min(), std::numeric_limits<qint32>::max()))
            return false;
    } else if (pt.dataType == QLatin1String("uint32")) {
        if (!encodeUnsigned(32, std::numeric_limits<quint32>::max()))
            return false;
    } else if (pt.dataType == QLatin1String("int64")) {
        if (!encodeSigned(64, std::numeric_limits<qint64>::min(), std::numeric_limits<qint64>::max()))
            return false;
    } else if (pt.dataType == QLatin1String("uint64")) {
        if (!encodeUnsigned(64, std::numeric_limits<quint64>::max()))
            return false;
    } else if (pt.dataType == QLatin1String("float32")) {
        double num = 0.0;
        if (scaled) {
            num = static_cast<double>(scaledRaw);
        } else {
            const auto parsed = bindingFloat(engValue);
            if (!parsed)
                return fail(error, tr("倍福 ADS float32 写入值无效"));
            num = *parsed;
        }
        if (!std::isfinite(num) || std::abs(num) > static_cast<double>(std::numeric_limits<float>::max()))
            return fail(error, tr("倍福 ADS float32 写入值无效或超出范围"));
        const float f = static_cast<float>(num);
        quint32 bits = 0;
        std::memcpy(&bits, &f, sizeof(bits));
        appendLe32(out, bits);
    } else if (pt.dataType == QLatin1String("float64")) {
        double num = 0.0;
        if (scaled) {
            num = static_cast<double>(scaledRaw);
        } else {
            const auto parsed = bindingFloat(engValue);
            if (!parsed)
                return fail(error, tr("倍福 ADS float64 写入值无效"));
            num = *parsed;
        }
        if (!std::isfinite(num))
            return fail(error, tr("倍福 ADS float64 写入值无效"));
        quint64 bits = 0;
        std::memcpy(&bits, &num, sizeof(bits));
        appendLe64(out, bits);
    } else {
        return fail(error, tr("不支持的倍福 ADS 数据类型：%1").arg(pt.dataType));
    }

    if (wireBytesOut)
        *wireBytesOut = std::move(out);
    return true;
}

FrameStatus inspectAmsTcpFrame(const QByteArray &buf, ParsedFrame *out, QString *error)
{
    if (out)
        *out = {};
    if (buf.size() < 6)
        return FrameStatus::Incomplete;

    const uchar *raw = reinterpret_cast<const uchar *>(buf.constData());
    const quint16 reserved = qFromLittleEndian<quint16>(raw);
    if (reserved != 0) {
        fail(error, tr("AMS/TCP 帧头保留字段非零 (0x%1)").arg(QString::number(reserved, 16).toUpper()));
        return FrameStatus::Malformed;
    }

    const quint32 tcpLen = qFromLittleEndian<quint32>(raw + 2);
    if (tcpLen < 32u || tcpLen > static_cast<quint32>(MaxFramePayloadBytes)) {
        fail(error, tr("AMS/TCP 帧长度无效或超过上限 (%1 字节)").arg(tcpLen));
        return FrameStatus::Malformed;
    }

    const qsizetype totalLen = 6 + qsizetype(tcpLen);
    if (buf.size() < totalLen)
        return FrameStatus::Incomplete;

    const uchar *ams = raw + 6;
    AmsHeader hdr;
    std::memcpy(hdr.targetNetId.data(), ams, 6);
    hdr.targetPort = qFromLittleEndian<quint16>(ams + 6);
    std::memcpy(hdr.sourceNetId.data(), ams + 8, 6);
    hdr.sourcePort = qFromLittleEndian<quint16>(ams + 14);
    hdr.commandId = qFromLittleEndian<quint16>(ams + 16);
    hdr.stateFlags = qFromLittleEndian<quint16>(ams + 18);
    const quint32 dataLen = qFromLittleEndian<quint32>(ams + 20);
    hdr.errorCode = qFromLittleEndian<quint32>(ams + 24);
    hdr.invokeId = qFromLittleEndian<quint32>(ams + 28);

    if (quint64(32) + quint64(dataLen) != quint64(tcpLen)) {
        fail(error, tr("AMS 头部数据长度 (%1) 与 AMS/TCP 载荷长度 (%2) 不一致").arg(dataLen).arg(tcpLen));
        return FrameStatus::Malformed;
    }

    if (out) {
        out->header = hdr;
        out->data = buf.mid(38, qsizetype(dataLen));
        out->consumedBytes = totalLen;
    }
    return FrameStatus::Complete;
}

QByteArray encodeAmsTcpFrame(const AmsHeader &header, const QByteArray &payload)
{
    const qsizetype tcpLen = 32 + payload.size();
    if (tcpLen > MaxFramePayloadBytes)
        return {};
    QByteArray frame;
    frame.reserve(6 + tcpLen);
    // 6-byte AMS/TCP header
    appendLe16(frame, 0);
    appendLe32(frame, static_cast<quint32>(tcpLen));
    // 32-byte AMS header
    frame.append(reinterpret_cast<const char *>(header.targetNetId.data()), 6);
    appendLe16(frame, header.targetPort);
    frame.append(reinterpret_cast<const char *>(header.sourceNetId.data()), 6);
    appendLe16(frame, header.sourcePort);
    appendLe16(frame, header.commandId);
    appendLe16(frame, header.stateFlags);
    appendLe32(frame, static_cast<quint32>(payload.size()));
    appendLe32(frame, header.errorCode);
    appendLe32(frame, header.invokeId);
    frame.append(payload);
    return frame;
}

QByteArray encodeReadDeviceInfoRequest(const AmsHeader &hdr)
{
    AmsHeader req = hdr;
    req.commandId = CmdReadDeviceInfo;
    req.stateFlags = StateFlagRequest;
    return encodeAmsTcpFrame(req, {});
}

QByteArray encodeReadStateRequest(const AmsHeader &hdr)
{
    AmsHeader req = hdr;
    req.commandId = CmdReadState;
    req.stateFlags = StateFlagRequest;
    return encodeAmsTcpFrame(req, {});
}

QByteArray encodeReadRequest(const AmsHeader &hdr, quint32 indexGroup, quint32 indexOffset, quint32 readLength)
{
    AmsHeader req = hdr;
    req.commandId = CmdRead;
    req.stateFlags = StateFlagRequest;
    QByteArray data;
    data.reserve(12);
    appendLe32(data, indexGroup);
    appendLe32(data, indexOffset);
    appendLe32(data, readLength);
    return encodeAmsTcpFrame(req, data);
}

QByteArray encodeWriteRequest(const AmsHeader &hdr, quint32 indexGroup, quint32 indexOffset,
                              const QByteArray &writeData)
{
    AmsHeader req = hdr;
    req.commandId = CmdWrite;
    req.stateFlags = StateFlagRequest;
    QByteArray data;
    data.reserve(12 + writeData.size());
    appendLe32(data, indexGroup);
    appendLe32(data, indexOffset);
    appendLe32(data, static_cast<quint32>(writeData.size()));
    data.append(writeData);
    return encodeAmsTcpFrame(req, data);
}

QByteArray encodeReadWriteRequest(const AmsHeader &hdr, quint32 indexGroup, quint32 indexOffset, quint32 readLength,
                                  const QByteArray &writeData)
{
    AmsHeader req = hdr;
    req.commandId = CmdReadWrite;
    req.stateFlags = StateFlagRequest;
    QByteArray data;
    data.reserve(16 + writeData.size());
    appendLe32(data, indexGroup);
    appendLe32(data, indexOffset);
    appendLe32(data, readLength);
    appendLe32(data, static_cast<quint32>(writeData.size()));
    data.append(writeData);
    return encodeAmsTcpFrame(req, data);
}

QByteArray encodeGetSymHandleRequest(const AmsHeader &hdr, const QString &symbolName)
{
    const QByteArray nameBytes = symbolName.toUtf8();
    if (nameBytes.isEmpty())
        return {};
    return encodeReadWriteRequest(hdr, IdxGrpSymHndByName, 0, 4, nameBytes);
}

QByteArray encodeReleaseSymHandleRequest(const AmsHeader &hdr, quint32 handle)
{
    QByteArray payload;
    payload.reserve(4);
    appendLe32(payload, handle);
    return encodeWriteRequest(hdr, IdxGrpSymReleaseHnd, 0, payload);
}

QByteArray encodeSumUpReadRequest(const AmsHeader &hdr, const QList<SumUpReadItem> &items)
{
    if (items.isEmpty() || items.size() > MaxSumUpPoints)
        return {};
    quint64 totalReadLen = 0;
    QByteArray writeData;
    writeData.reserve(items.size() * 12);
    for (const SumUpReadItem &item : items) {
        if (item.readLength == 0 || item.readLength > quint32(MaxFramePayloadBytes))
            return {};
        totalReadLen += 4ULL + quint64(item.readLength);
        if (totalReadLen > quint64(MaxFramePayloadBytes - 64))
            return {};
        appendLe32(writeData, item.indexGroup);
        appendLe32(writeData, item.indexOffset);
        appendLe32(writeData, item.readLength);
    }
    return encodeReadWriteRequest(hdr, IdxGrpSumUpRead, static_cast<quint32>(items.size()),
                                  static_cast<quint32>(totalReadLen), writeData);
}

bool decodeReadDeviceInfoResponse(const QByteArray &data, quint32 *adsResult, QString *deviceName, quint8 *major,
                                  quint8 *minor, quint16 *build, QString *error)
{
    if (data.size() < 4)
        return fail(error, tr("ADS ReadDeviceInfo 响应数据长度不足"));
    const uchar *raw = reinterpret_cast<const uchar *>(data.constData());
    const quint32 res = qFromLittleEndian<quint32>(raw);
    if (adsResult)
        *adsResult = res;
    if (res != 0 && data.size() < 24) {
        if (deviceName)
            deviceName->clear();
        if (major)
            *major = 0;
        if (minor)
            *minor = 0;
        if (build)
            *build = 0;
        return true;
    }
    if (data.size() < 24)
        return fail(error, tr("ADS ReadDeviceInfo 响应数据不完整（需要 24 字节）"));
    if (major)
        *major = raw[4];
    if (minor)
        *minor = raw[5];
    if (build)
        *build = qFromLittleEndian<quint16>(raw + 6);
    if (deviceName) {
        QByteArray nameBuf = data.mid(8, 16);
        const qsizetype nul = nameBuf.indexOf('\0');
        if (nul >= 0)
            nameBuf.truncate(nul);
        *deviceName = QString::fromUtf8(nameBuf).trimmed();
    }
    return true;
}

bool decodeReadStateResponse(const QByteArray &data, quint32 *adsResult, quint16 *adsState, quint16 *deviceState,
                             QString *error)
{
    if (data.size() < 4)
        return fail(error, tr("ADS ReadState 响应数据长度不足"));
    const uchar *raw = reinterpret_cast<const uchar *>(data.constData());
    const quint32 res = qFromLittleEndian<quint32>(raw);
    if (adsResult)
        *adsResult = res;
    if (res != 0 && data.size() < 8) {
        if (adsState)
            *adsState = 0;
        if (deviceState)
            *deviceState = 0;
        return true;
    }
    if (data.size() < 8)
        return fail(error, tr("ADS ReadState 响应数据不完整（需要 8 字节）"));
    if (adsState)
        *adsState = qFromLittleEndian<quint16>(raw + 4);
    if (deviceState)
        *deviceState = qFromLittleEndian<quint16>(raw + 6);
    return true;
}

bool decodeReadResponse(const QByteArray &data, quint32 *adsResult, QByteArray *payload, QString *error)
{
    if (data.size() < 4)
        return fail(error, tr("ADS Read 响应数据长度不足"));
    const uchar *raw = reinterpret_cast<const uchar *>(data.constData());
    const quint32 res = qFromLittleEndian<quint32>(raw);
    if (adsResult)
        *adsResult = res;
    if (res != 0 && data.size() < 8) {
        if (payload)
            payload->clear();
        return true;
    }
    if (data.size() < 8)
        return fail(error, tr("ADS Read 响应缺少长度字段"));
    const quint32 len = qFromLittleEndian<quint32>(raw + 4);
    if (quint64(8) + quint64(len) > quint64(data.size()))
        return fail(error, tr("ADS Read 响应数据长度不足（声明 %1 字节，剩余 %2 字节）").arg(len).arg(data.size() - 8));
    if (payload)
        *payload = data.mid(8, qsizetype(len));
    return true;
}

bool decodeWriteResponse(const QByteArray &data, quint32 *adsResult, QString *error)
{
    if (data.size() < 4)
        return fail(error, tr("ADS Write 响应数据长度不足"));
    const uchar *raw = reinterpret_cast<const uchar *>(data.constData());
    if (adsResult)
        *adsResult = qFromLittleEndian<quint32>(raw);
    return true;
}

bool decodeReadWriteResponse(const QByteArray &data, quint32 *adsResult, QByteArray *payload, QString *error)
{
    return decodeReadResponse(data, adsResult, payload, error);
}

bool decodeSumUpReadResponse(const QByteArray &data, const QList<SumUpReadItem> &requested, quint32 *topAdsResult,
                             QList<SumUpReadResultItem> *resultsOut, QString *error)
{
    if (resultsOut)
        resultsOut->clear();
    quint32 topRes = 0;
    QByteArray payload;
    if (!decodeReadWriteResponse(data, &topRes, &payload, error))
        return false;
    if (topAdsResult)
        *topAdsResult = topRes;
    if (topRes != 0)
        return true;

    const qsizetype count = requested.size();
    const quint64 headerBytes = quint64(count) * 4ULL;
    if (quint64(payload.size()) < headerBytes)
        return fail(error, tr("ADS SumUpRead 响应载荷长度不足（需要 %1 字节，实际 %2 字节）")
                               .arg(headerBytes)
                               .arg(payload.size()));

    const uchar *raw = reinterpret_cast<const uchar *>(payload.constData());
    QList<SumUpReadResultItem> items;
    items.reserve(count);
    quint64 allDataBytes = 0;
    quint64 okDataBytes = 0;
    for (qsizetype i = 0; i < count; ++i) {
        SumUpReadResultItem resItem;
        resItem.adsResult = qFromLittleEndian<quint32>(raw + i * 4);
        const quint64 itemLen = quint64(requested.at(i).readLength);
        if (allDataBytes > std::numeric_limits<quint64>::max() - itemLen)
            return fail(error, tr("ADS SumUpRead 响应载荷长度不足（需要 %1 字节，实际 %2 字节）")
                                   .arg(std::numeric_limits<quint64>::max())
                                   .arg(payload.size()));
        allDataBytes += itemLen;
        if (resItem.adsResult == 0)
            okDataBytes += itemLen;
        items.append(std::move(resItem));
    }

    const quint64 payloadSize = quint64(payload.size());
    const bool fixedStride =
        (allDataBytes <= std::numeric_limits<quint64>::max() - headerBytes) && (payloadSize >= headerBytes + allDataBytes);
    const bool compactLayout = !fixedStride && (okDataBytes <= std::numeric_limits<quint64>::max() - headerBytes) &&
                               (payloadSize >= headerBytes + okDataBytes);
    if (!fixedStride && !compactLayout)
        return fail(error, tr("ADS SumUpRead 响应载荷长度不足（需要 %1 字节，实际 %2 字节）")
                               .arg(headerBytes + okDataBytes)
                               .arg(payload.size()));

    qsizetype dataOffset = static_cast<qsizetype>(headerBytes);
    for (qsizetype i = 0; i < count; ++i) {
        const qsizetype itemLen = static_cast<qsizetype>(requested.at(i).readLength);
        if (items[i].adsResult == 0) {
            items[i].data = payload.mid(dataOffset, itemLen);
            dataOffset += itemLen;
        } else if (fixedStride) {
            dataOffset += itemLen;
        }
    }
    if (resultsOut)
        *resultsOut = std::move(items);
    return true;
}

QString adsErrorString(quint32 code)
{
    switch (code) {
    case 0x0000: return tr("无错误");
    case 0x0001: return tr("内部错误 (0x0001)");
    case 0x0002: return tr("无实时环境 (0x0002)");
    case 0x0006: return tr("目标 AMS 端口未找到 (0x0006)");
    case 0x0007: return tr("目标主机/路由未找到 (0x0007)");
    case 0x0700: return tr("设备内部错误 (0x0700)");
    case 0x0701: return tr("ADS 服务不支持 (0x0701)");
    case 0x0702: return tr("无效的 IndexGroup (0x0702)");
    case 0x0703: return tr("无效的 IndexOffset (0x0703)");
    case 0x0704: return tr("不允许读取或写入 (0x0704)");
    case 0x0705: return tr("参数字节大小不正确 (0x0705)");
    case 0x0706: return tr("无效的参数值 (0x0706)");
    case 0x0707: return tr("设备未处于就绪状态 (0x0707)");
    case 0x0708: return tr("设备忙 (0x0708)");
    case 0x070E: return tr("无效的句柄 (0x070E)");
    case 0x0710: return tr("符号未找到 (0x0710)");
    case 0x0711: return tr("符号版本已失效 (0x0711)");
    case 0x0712: return tr("ADS 服务器处于无效状态 (0x0712)");
    case 0x071E: return tr("请求挂起或通知未就绪 (0x071E)");
    case 0x0745: return tr("客户端同步超时 (0x0745)");
    default:
        return tr("ADS 错误 (0x%1)").arg(QString::number(code, 16).toUpper().rightJustified(4, QLatin1Char('0')));
    }
}

QString adsStateName(quint16 adsState)
{
    switch (adsState) {
    case 0: return QStringLiteral("Invalid");
    case 1: return QStringLiteral("Idle");
    case 2: return QStringLiteral("Reset");
    case 3: return QStringLiteral("Init");
    case 4: return QStringLiteral("Start");
    case 5: return QStringLiteral("Run");
    case 6: return QStringLiteral("Stop");
    case 7: return QStringLiteral("SaveCfg");
    case 8: return QStringLiteral("LoadCfg");
    case 9: return QStringLiteral("PowerFailure");
    case 10: return QStringLiteral("PowerGood");
    case 11: return QStringLiteral("Error");
    case 12: return QStringLiteral("Shutdown");
    case 13: return QStringLiteral("Suspend");
    case 14: return QStringLiteral("Resume");
    case 15: return QStringLiteral("Config");
    case 16: return QStringLiteral("Reconfig");
    default: return QStringLiteral("State(%1)").arg(adsState);
    }
}

bool usesAds(const QJsonArray &widgets, const QJsonObject &logic)
{
    for (const auto &entry : logic.value(QStringLiteral("points")).toArray()) {
        const auto binding = entry.toObject().value(QStringLiteral("binding")).toObject();
        if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Ads)
            return true;
    }
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const auto *meta = WidgetRegistry::instance().find(type);
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        if (type == QLatin1String("AdsConfigCard") || bindsAds(widget, meta) || sendsAds(props, meta))
            return false;
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                if (props.value(QStringLiteral("_curve_%1_parseMode").arg(i)).toString() == ParseMode::Ads)
                    return false;
            }
        }
        return true;
    });
}

bool validateWidgets(const QJsonArray &widgets, QString *error, bool allowExternalReferences)
{
    QSet<QString> cards;
    if (!visitWidgets(widgets, [&](const QJsonObject &widget) {
            if (widget.value(QStringLiteral("type")).toString() != QLatin1String("AdsConfigCard"))
                return true;
            const QString id = widget.value(QStringLiteral("id")).toString();
            if (id.isEmpty() || cards.contains(id))
                return fail(error, tr("倍福 ADS 连接卡片需要唯一的控件 ID"));
            cards.insert(id);
            return config(widget.value(QStringLiteral("properties")).toObject(), error).has_value();
        }))
        return false;

    const auto checkPoint = [&](const QString &id, const QJsonObject &settings) -> std::optional<Point> {
        if (id.isEmpty() || (!allowExternalReferences && !cards.contains(id))) {
            fail(error, tr("倍福 ADS 连接引用不存在或不是倍福 ADS 卡片：%1").arg(id));
            return std::nullopt;
        }
        QString problem;
        const auto parsed = point(settings, &problem);
        if (!parsed)
            fail(error, problem);
        return parsed;
    };

    return visitWidgets(widgets, [&](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const auto *meta = WidgetRegistry::instance().find(type);
        const auto binding = widget.value(QStringLiteral("binding")).toObject();
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        if (bindsAds(widget, meta)) {
            const auto p = checkPoint(binding.value(QStringLiteral("sourceCardId")).toString(),
                                      binding.value(QStringLiteral("ads")).toObject());
            if (!p)
                return false;
            if (!p->isReadable())
                return fail(error, tr("倍福 ADS 只写点位不支持读取绑定"));
        }
        if (sendsAds(props, meta) && props.value(AdsWritePoint).toString().isEmpty()) {
            const auto command = props.value(QStringLiteral("adsCommand")).toObject();
            const auto p = checkPoint(props.value(QStringLiteral("commandTargetId")).toString(), command);
            if (!p)
                return false;
            if (!p->isWritable())
                return fail(error, tr("倍福 ADS 只读点位不支持写入"));
            if (const auto problem = writeValueProblem(props, *p, type); !problem.isEmpty())
                return fail(error, problem);
        }
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                const auto curve = chartCurveBinding(props, i);
                if (curve.value(QStringLiteral("parseMode")).toString() == ParseMode::Ads) {
                    const auto p = checkPoint(curve.value(QStringLiteral("sourceCardId")).toString(),
                                              curve.value(QStringLiteral("ads")).toObject());
                    if (!p)
                        return false;
                    if (!p->isReadable())
                        return fail(error, tr("倍福 ADS 只写点位不支持读取绑定"));
                }
            }
        }
        return true;
    });
}

} // namespace fhmi::Ads
