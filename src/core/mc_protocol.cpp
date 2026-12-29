#include "core/mc_protocol.h"

#include "core/binding.h"
#include "core/project.h"
#include "core/project_logic.h"
#include "core/widget_meta.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QLocale>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace fhmi::Mc {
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

bool parseStrictDigits(QStringView text, int base, quint64 *out)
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

bool parseHexAsciiUint(QByteArrayView view, quint32 *out)
{
    if (view.isEmpty() || view.size() > 8)
        return false;
    quint32 value = 0;
    for (char c : view) {
        int digit = -1;
        if (c >= '0' && c <= '9')
            digit = c - '0';
        else if (c >= 'A' && c <= 'F')
            digit = 10 + (c - 'A');
        else if (c >= 'a' && c <= 'f')
            digit = 10 + (c - 'a');
        else
            return false;
        value = (value << 4) | quint32(digit);
    }
    if (out)
        *out = value;
    return true;
}

void appendLe16(QByteArray &buf, quint16 value)
{
    buf.append(static_cast<char>(value & 0xFF));
    buf.append(static_cast<char>((value >> 8) & 0xFF));
}

void appendLe24(QByteArray &buf, quint32 value)
{
    buf.append(static_cast<char>(value & 0xFF));
    buf.append(static_cast<char>((value >> 8) & 0xFF));
    buf.append(static_cast<char>((value >> 16) & 0xFF));
}

quint16 readLe16(const char *ptr)
{
    return quint16(static_cast<quint8>(ptr[0])) | (quint16(static_cast<quint8>(ptr[1])) << 8);
}

QByteArray hexAscii(quint32 value, int width)
{
    return QByteArray::number(value, 16).toUpper().rightJustified(width, '0');
}

QByteArray decAscii(quint32 value, int width)
{
    return QByteArray::number(value, 10).rightJustified(width, '0');
}

quint16 monitoringTimerUnits(int timeoutMs)
{
    const int units = std::clamp((timeoutMs + 249) / 250, 1, 0xFFFF);
    return static_cast<quint16>(units);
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
    default: break;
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
    default: break;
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

bool bindsMc(const QJsonObject &widget, const WidgetMeta *meta)
{
    return meta && !meta->bindProperty().isEmpty() &&
           widgetReadsStoredBinding(*meta, widget.value(QStringLiteral("properties")).toObject()) &&
           widget.value(QStringLiteral("binding")).toObject().value(QStringLiteral("parseMode")).toString() ==
               ParseMode::Mc;
}

bool sendsMc(const QJsonObject &props, const WidgetMeta *meta)
{
    return meta && meta->prop(QStringLiteral("commandMode")) && widgetSendsCommands(meta->typeName, props) &&
           props.value(QStringLiteral("commandMode")).toString() == ParseMode::Mc;
}

} // namespace

QStringList frameTypes() { return {Frame3EBinary, Frame3EAscii}; }

QStringList plcSeriesList() { return {QStringLiteral("iQ-R / Q / L"), QStringLiteral("iQ-F (FX5U)")}; }

QStringList dataTypes()
{
    return {QStringLiteral("bool"),   QStringLiteral("int16"),   QStringLiteral("uint16"),
            QStringLiteral("int32"),  QStringLiteral("uint32"),  QStringLiteral("float32"),
            QStringLiteral("float64"), QStringLiteral("string")};
}

QStringList wordOrders() { return {WordOrderLowFirst, WordOrderHighFirst}; }

QStringList accessModes() { return {QStringLiteral("RW"), QStringLiteral("R")}; }

int integerBitWidth(QStringView dataType)
{
    if (dataType == u"int16" || dataType == u"uint16")
        return 16;
    if (dataType == u"int32" || dataType == u"uint32")
        return 32;
    return 0;
}

const QList<DeviceSpec> &deviceSpecs()
{
    // Ordered with 2-character prefixes before 1-character prefixes so prefix matching is unambiguous.
    static const QList<DeviceSpec> specs{
        // Decimal Word
        {QStringLiteral("SD"), 0xA9, QStringLiteral("SD"), false, false, 999999},
        {QStringLiteral("TN"), 0xC2, QStringLiteral("TN"), false, false, 999999},
        {QStringLiteral("CN"), 0xC5, QStringLiteral("CN"), false, false, 999999},
        // Hex Word (per MELSEC QnA 3E MC specification SH(NA)-080008, ZR uses hex addressing)
        {QStringLiteral("ZR"), 0xB0, QStringLiteral("ZR"), false, true, 0xFFFFFF},
        {QStringLiteral("SW"), 0xB5, QStringLiteral("SW"), false, true, 0xFFFFFF},
        // Decimal Bit
        {QStringLiteral("SM"), 0x91, QStringLiteral("SM"), true, false, 999999},
        {QStringLiteral("TS"), 0xC1, QStringLiteral("TS"), true, false, 999999},
        {QStringLiteral("CS"), 0xC4, QStringLiteral("CS"), true, false, 999999},
        // Hex Bit
        {QStringLiteral("SB"), 0xA1, QStringLiteral("SB"), true, true, 0xFFFFFF},
        // Single-char Decimal Word
        {QStringLiteral("D"), 0xA8, QStringLiteral("D*"), false, false, 999999},
        {QStringLiteral("R"), 0xAF, QStringLiteral("R*"), false, false, 999999},
        // Single-char Hex Word
        {QStringLiteral("W"), 0xB4, QStringLiteral("W*"), false, true, 0xFFFFFF},
        // Single-char Decimal Bit
        {QStringLiteral("M"), 0x90, QStringLiteral("M*"), true, false, 999999},
        {QStringLiteral("L"), 0x92, QStringLiteral("L*"), true, false, 999999},
        {QStringLiteral("F"), 0x93, QStringLiteral("F*"), true, false, 999999},
        // Single-char Hex Bit
        {QStringLiteral("X"), 0x9C, QStringLiteral("X*"), true, true, 0xFFFFFF},
        {QStringLiteral("Y"), 0x9D, QStringLiteral("Y*"), true, true, 0xFFFFFF},
        {QStringLiteral("B"), 0xA0, QStringLiteral("B*"), true, true, 0xFFFFFF},
    };
    return specs;
}

std::optional<DeviceSpec> findDeviceSpec(QStringView device)
{
    const QString upper = device.trimmed().toString().toUpper();
    for (const DeviceSpec &spec : deviceSpecs()) {
        if (spec.name == upper)
            return spec;
    }
    return std::nullopt;
}

bool parseAddress(const QString &raw, Address *out, QString *error)
{
    const QString text = raw.trimmed().toUpper();
    if (text.isEmpty())
        return fail(error, tr("请填写三菱 MC 软元件地址（如 D100、M10、X1F、D100.5）"));

    const DeviceSpec *matched = nullptr;
    for (const DeviceSpec &spec : deviceSpecs()) {
        if (text.startsWith(spec.name)) {
            matched = &spec;
            break;
        }
    }
    if (!matched)
        return fail(error, tr("不支持的三菱 MC 软元件类型：%1").arg(raw.trimmed()));

    QString rest = text.mid(matched->name.size());
    int wordBit = -1;
    const qsizetype dot = rest.indexOf(QLatin1Char('.'));
    if (dot >= 0) {
        if (matched->isBit)
            return fail(error, tr("位软元件 %1 不支持位偏移后缀：%2").arg(matched->name, raw.trimmed()));
        const QString bitPart = rest.mid(dot + 1);
        rest = rest.left(dot);
        if (bitPart.isEmpty())
            return fail(error, tr("三菱 MC 字内位偏移无效：%1").arg(raw.trimmed()));
        if (bitPart.size() == 1 && bitPart.at(0) >= QLatin1Char('A') && bitPart.at(0) <= QLatin1Char('F')) {
            wordBit = 10 + (bitPart.at(0).unicode() - 'A');
        } else {
            quint64 b = 0;
            if (!parseStrictDigits(bitPart, 10, &b) || b > 15)
                return fail(error, tr("三菱 MC 字内位偏移须为 0–15 或 A–F：%1").arg(raw.trimmed()));
            wordBit = static_cast<int>(b);
        }
    }

    quint64 number = 0;
    const int base = matched->isHexAddress ? 16 : 10;
    if (!parseStrictDigits(rest, base, &number) || number > matched->maxAddress)
        return fail(error, tr("三菱 MC 软元件编号无效或超出范围：%1").arg(raw.trimmed()));

    Address parsed;
    parsed.device = matched->name;
    parsed.binaryCode = matched->code;
    parsed.asciiCode = matched->asciiCode;
    parsed.number = static_cast<quint32>(number);
    parsed.isBit = matched->isBit;
    parsed.isHex = matched->isHexAddress;
    parsed.wordBit = wordBit;
    parsed.canonical = matched->name +
                       (matched->isHexAddress ? QString::number(parsed.number, 16).toUpper()
                                              : QString::number(parsed.number));
    if (wordBit >= 0)
        parsed.canonical += QLatin1Char('.') + QString::number(wordBit);

    if (out)
        *out = std::move(parsed);
    return true;
}

int Point::wordCount() const
{
    if (address.isBit)
        return 1;
    if (address.wordBit >= 0)
        return 1;
    if (dataType == QLatin1String("bool") || dataType == QLatin1String("int16") ||
        dataType == QLatin1String("uint16"))
        return 1;
    if (dataType == QLatin1String("int32") || dataType == QLatin1String("uint32") ||
        dataType == QLatin1String("float32"))
        return 2;
    if (dataType == QLatin1String("float64"))
        return 4;
    if (dataType == QLatin1String("string"))
        return (std::clamp(stringLen, 1, 128) + 1) / 2;
    return 1;
}

QString Point::key() const
{
    return address.canonical + QLatin1Char('|') + dataType + QLatin1Char('|') + wordOrder + QLatin1Char('|') +
           QString::number(stringLen) + QLatin1Char('|') + QString::number(periodMs);
}

QString Point::sampleAddress() const
{
    if (dataType == QLatin1String("string"))
        return address.canonical + QStringLiteral("|len:") + QString::number(std::clamp(stringLen, 1, 128));
    if (wordCount() > 1 && wordOrder == WordOrderHighFirst)
        return address.canonical + QStringLiteral("|ho");
    return address.canonical;
}

QString ReadBlock::blockKey() const
{
    const QString addrStr = isHex ? QString::number(startAddress, 16).toUpper() : QString::number(startAddress);
    return QStringLiteral("%1%2[%3]").arg(device, addrStr).arg(count);
}

QList<ReadBlock> planReadBlocks(const QList<Point> &points, int maxWordSpan, int maxWordGap, int maxBitSpan,
                                int maxBitGap)
{
    const int wordSpanLimit = std::max(1, maxWordSpan);
    const int wordGapLimit = std::max(0, maxWordGap);
    const int bitSpanLimit = std::max(1, maxBitSpan);
    const int bitGapLimit = std::max(0, maxBitGap);

    QList<Point> sorted = points;
    std::sort(sorted.begin(), sorted.end(), [](const Point &a, const Point &b) {
        if (a.address.binaryCode != b.address.binaryCode)
            return a.address.binaryCode < b.address.binaryCode;
        if (a.address.isBit != b.address.isBit)
            return a.address.isBit < b.address.isBit;
        if (a.periodMs != b.periodMs)
            return a.periodMs < b.periodMs;
        if (a.address.number != b.address.number)
            return a.address.number < b.address.number;
        return a.address.wordBit < b.address.wordBit;
    });

    QList<ReadBlock> blocks;
    for (const Point &pt : sorted) {
        const quint64 ptStart = pt.address.number;
        const quint64 ptCount = pt.address.isBit ? 1ULL : quint64(std::max(1, pt.wordCount()));
        const quint64 ptEnd = ptStart + ptCount;
        const int spanLimit = pt.address.isBit ? bitSpanLimit : wordSpanLimit;
        const int gapLimit = pt.address.isBit ? bitGapLimit : wordGapLimit;

        if (!blocks.isEmpty()) {
            ReadBlock &cur = blocks.last();
            if (cur.deviceCode == pt.address.binaryCode && cur.isBit == pt.address.isBit &&
                cur.periodMs == pt.periodMs) {
                const quint64 curStart = cur.startAddress;
                const quint64 curEnd = curStart + quint64(cur.count);
                const quint64 newEnd = std::max(curEnd, ptEnd);
                const quint64 gap = ptStart > curEnd ? (ptStart - curEnd) : 0ULL;
                if (gap <= quint64(gapLimit) && (newEnd - curStart) <= quint64(spanLimit)) {
                    cur.count = static_cast<int>(newEnd - curStart);
                    cur.points.append(pt);
                    continue;
                }
            }
        }

        ReadBlock block;
        block.device = pt.address.device;
        block.deviceCode = pt.address.binaryCode;
        block.asciiCode = pt.address.asciiCode;
        block.isBit = pt.address.isBit;
        block.isHex = pt.address.isHex;
        block.startAddress = pt.address.number;
        block.count = static_cast<int>(ptCount);
        block.periodMs = pt.periodMs;
        block.points.append(pt);
        blocks.append(std::move(block));
    }

    return blocks;
}

QList<ReadBlock> planReadBlocks(const QList<Need> &needs, int maxWordSpan, int maxWordGap, int maxBitSpan,
                                int maxBitGap)
{
    QList<Point> points;
    points.reserve(needs.size());
    for (const Need &n : needs)
        points.append(n.point);
    return planReadBlocks(points, maxWordSpan, maxWordGap, maxBitSpan, maxBitGap);
}

QByteArray encodeBatchReadRequest(const Config &cfg, const ReadBlock &block)
{
    const int maxCount = block.isBit ? MaxBatchBits : MaxBatchWords;
    if (block.count <= 0 || block.count > maxCount)
        return {};
    const quint16 timer = monitoringTimerUnits(cfg.timeoutMs);
    const quint16 cmd = 0x0401;
    const quint16 subcmd = block.isBit ? 0x0001 : 0x0000;
    const quint16 count = static_cast<quint16>(block.count);

    if (cfg.frameType == Frame3EAscii) {
        QByteArray body;
        body.append(hexAscii(timer, 4));
        body.append(hexAscii(cmd, 4));
        body.append(hexAscii(subcmd, 4));
        body.append(block.asciiCode.toLatin1().leftJustified(2, '*').left(2));
        body.append(block.isHex ? hexAscii(block.startAddress, 6) : decAscii(block.startAddress, 6));
        body.append(hexAscii(count, 4));

        QByteArray frame;
        frame.reserve(18 + body.size());
        frame.append("5000", 4);
        frame.append(hexAscii(quint32(cfg.networkNo & 0xFF), 2));
        frame.append(hexAscii(quint32(cfg.pcNo & 0xFF), 2));
        frame.append(hexAscii(quint32(cfg.ioNo & 0xFFFF), 4));
        frame.append(hexAscii(quint32(cfg.stationNo & 0xFF), 2));
        frame.append(hexAscii(quint32(body.size()), 4));
        frame.append(body);
        return frame;
    }

    // 3E Binary
    QByteArray body;
    body.reserve(12);
    appendLe16(body, timer);
    appendLe16(body, cmd);
    appendLe16(body, subcmd);
    appendLe24(body, block.startAddress);
    body.append(static_cast<char>(block.deviceCode));
    appendLe16(body, count);

    QByteArray frame;
    frame.reserve(9 + body.size());
    frame.append(static_cast<char>(0x50));
    frame.append(static_cast<char>(0x00));
    frame.append(static_cast<char>(cfg.networkNo & 0xFF));
    frame.append(static_cast<char>(cfg.pcNo & 0xFF));
    appendLe16(frame, static_cast<quint16>(cfg.ioNo & 0xFFFF));
    frame.append(static_cast<char>(cfg.stationNo & 0xFF));
    appendLe16(frame, static_cast<quint16>(body.size()));
    frame.append(body);
    return frame;
}

QByteArray encodeBatchWriteWordsRequest(const Config &cfg, const Address &address, const QList<quint16> &words)
{
    const qsizetype count = words.size();
    if (count <= 0 || count > MaxBatchWords)
        return {};
    const quint16 timer = monitoringTimerUnits(cfg.timeoutMs);
    const quint16 cmd = 0x1401;
    const quint16 subcmd = 0x0000;
    const quint16 count16 = static_cast<quint16>(count);

    if (cfg.frameType == Frame3EAscii) {
        QByteArray body;
        body.reserve(24 + count * 4);
        body.append(hexAscii(timer, 4));
        body.append(hexAscii(cmd, 4));
        body.append(hexAscii(subcmd, 4));
        body.append(address.asciiCode.toLatin1().leftJustified(2, '*').left(2));
        body.append(address.isHex ? hexAscii(address.number, 6) : decAscii(address.number, 6));
        body.append(hexAscii(count16, 4));
        for (qsizetype i = 0; i < count; ++i)
            body.append(hexAscii(words.at(i), 4));

        QByteArray frame;
        frame.reserve(18 + body.size());
        frame.append("5000", 4);
        frame.append(hexAscii(quint32(cfg.networkNo & 0xFF), 2));
        frame.append(hexAscii(quint32(cfg.pcNo & 0xFF), 2));
        frame.append(hexAscii(quint32(cfg.ioNo & 0xFFFF), 4));
        frame.append(hexAscii(quint32(cfg.stationNo & 0xFF), 2));
        frame.append(hexAscii(quint32(body.size()), 4));
        frame.append(body);
        return frame;
    }

    // 3E Binary
    QByteArray body;
    body.reserve(12 + count * 2);
    appendLe16(body, timer);
    appendLe16(body, cmd);
    appendLe16(body, subcmd);
    appendLe24(body, address.number);
    body.append(static_cast<char>(address.binaryCode));
    appendLe16(body, count16);
    for (qsizetype i = 0; i < count; ++i)
        appendLe16(body, words.at(i));

    QByteArray frame;
    frame.reserve(9 + body.size());
    frame.append(static_cast<char>(0x50));
    frame.append(static_cast<char>(0x00));
    frame.append(static_cast<char>(cfg.networkNo & 0xFF));
    frame.append(static_cast<char>(cfg.pcNo & 0xFF));
    appendLe16(frame, static_cast<quint16>(cfg.ioNo & 0xFFFF));
    frame.append(static_cast<char>(cfg.stationNo & 0xFF));
    appendLe16(frame, static_cast<quint16>(body.size()));
    frame.append(body);
    return frame;
}

QByteArray encodeBatchWriteBitsRequest(const Config &cfg, const Address &address, const QList<bool> &bits)
{
    const qsizetype count = bits.size();
    if (count <= 0 || count > MaxBatchBits)
        return {};
    const quint16 timer = monitoringTimerUnits(cfg.timeoutMs);
    const quint16 cmd = 0x1401;
    const quint16 subcmd = 0x0001;
    const quint16 count16 = static_cast<quint16>(count);

    if (cfg.frameType == Frame3EAscii) {
        QByteArray body;
        body.reserve(24 + count);
        body.append(hexAscii(timer, 4));
        body.append(hexAscii(cmd, 4));
        body.append(hexAscii(subcmd, 4));
        body.append(address.asciiCode.toLatin1().leftJustified(2, '*').left(2));
        body.append(address.isHex ? hexAscii(address.number, 6) : decAscii(address.number, 6));
        body.append(hexAscii(count16, 4));
        for (qsizetype i = 0; i < count; ++i)
            body.append(bits.at(i) ? '1' : '0');

        QByteArray frame;
        frame.reserve(18 + body.size());
        frame.append("5000", 4);
        frame.append(hexAscii(quint32(cfg.networkNo & 0xFF), 2));
        frame.append(hexAscii(quint32(cfg.pcNo & 0xFF), 2));
        frame.append(hexAscii(quint32(cfg.ioNo & 0xFFFF), 4));
        frame.append(hexAscii(quint32(cfg.stationNo & 0xFF), 2));
        frame.append(hexAscii(quint32(body.size()), 4));
        frame.append(body);
        return frame;
    }

    // 3E Binary: 2 bits packed per byte (high nibble 0x10 for first point, low nibble 0x01 for second point).
    QByteArray body;
    body.reserve(12 + (count + 1) / 2);
    appendLe16(body, timer);
    appendLe16(body, cmd);
    appendLe16(body, subcmd);
    appendLe24(body, address.number);
    body.append(static_cast<char>(address.binaryCode));
    appendLe16(body, count16);
    for (qsizetype i = 0; i < count; i += 2) {
        quint8 packed = bits.at(i) ? 0x10 : 0x00;
        if (i + 1 < count && bits.at(i + 1))
            packed |= 0x01;
        body.append(static_cast<char>(packed));
    }

    QByteArray frame;
    frame.reserve(9 + body.size());
    frame.append(static_cast<char>(0x50));
    frame.append(static_cast<char>(0x00));
    frame.append(static_cast<char>(cfg.networkNo & 0xFF));
    frame.append(static_cast<char>(cfg.pcNo & 0xFF));
    appendLe16(frame, static_cast<quint16>(cfg.ioNo & 0xFFFF));
    frame.append(static_cast<char>(cfg.stationNo & 0xFF));
    appendLe16(frame, static_cast<quint16>(body.size()));
    frame.append(body);
    return frame;
}

FrameStatus inspectResponse(QStringView frameType, const QByteArray &buffer, qsizetype *frameLength, QString *error)
{
    if (frameLength)
        *frameLength = 0;
    if (buffer.isEmpty())
        return FrameStatus::Incomplete;

    if (frameType == Frame3EAscii) {
        if (buffer.size() < 4) {
            if (!QByteArrayView("D000", 4).startsWith(buffer)) {
                fail(error, tr("三菱 MC 3E ASCII 响应帧头无效"));
                return FrameStatus::Malformed;
            }
            return FrameStatus::Incomplete;
        }
        if (buffer.left(4) != "D000") {
            fail(error, tr("三菱 MC 3E ASCII 响应帧头无效"));
            return FrameStatus::Malformed;
        }
        if (buffer.size() < 18)
            return FrameStatus::Incomplete;
        quint32 dataLen = 0;
        if (!parseHexAsciiUint(QByteArrayView(buffer).mid(14, 4), &dataLen) || dataLen < 4) {
            fail(error, tr("三菱 MC 3E ASCII 响应长度字段无效"));
            return FrameStatus::Malformed;
        }
        const qsizetype totalLen = 18 + qsizetype(dataLen);
        if (totalLen > MaxResponseBytes) {
            fail(error, tr("三菱 MC 3E ASCII 响应帧长度超过上限（64 KiB）"));
            return FrameStatus::Malformed;
        }
        if (buffer.size() < totalLen)
            return FrameStatus::Incomplete;
        if (frameLength)
            *frameLength = totalLen;
        return FrameStatus::Complete;
    }

    // 3E Binary
    if (static_cast<quint8>(buffer.at(0)) != 0xD0) {
        fail(error, tr("三菱 MC 3E Binary 响应帧头无效"));
        return FrameStatus::Malformed;
    }
    if (buffer.size() < 2)
        return FrameStatus::Incomplete;
    if (static_cast<quint8>(buffer.at(1)) != 0x00) {
        fail(error, tr("三菱 MC 3E Binary 响应帧头无效"));
        return FrameStatus::Malformed;
    }
    if (buffer.size() < 9)
        return FrameStatus::Incomplete;

    const quint16 dataLen = readLe16(buffer.constData() + 7);
    if (dataLen < 2) {
        fail(error, tr("三菱 MC 3E Binary 响应长度字段无效"));
        return FrameStatus::Malformed;
    }
    const qsizetype totalLen = 9 + qsizetype(dataLen);
    if (totalLen > MaxResponseBytes) {
        fail(error, tr("三菱 MC 3E Binary 响应帧长度超过上限（64 KiB）"));
        return FrameStatus::Malformed;
    }
    if (buffer.size() < totalLen)
        return FrameStatus::Incomplete;
    if (frameLength)
        *frameLength = totalLen;
    return FrameStatus::Complete;
}

bool decodeResponse(QStringView frameType, const QByteArray &rawFrame, ResponseFrame *out, QString *error)
{
    qsizetype frameLen = 0;
    const FrameStatus status = inspectResponse(frameType, rawFrame, &frameLen, error);
    if (status != FrameStatus::Complete) {
        if (status == FrameStatus::Incomplete)
            fail(error, tr("三菱 MC 响应帧不完整"));
        return false;
    }

    ResponseFrame parsed;
    if (frameType == Frame3EAscii) {
        quint32 endCode = 0;
        if (!parseHexAsciiUint(QByteArrayView(rawFrame).mid(18, 4), &endCode))
            return fail(error, tr("三菱 MC 3E ASCII 响应结束码无效"));
        parsed.endCode = static_cast<quint16>(endCode);
        parsed.data = rawFrame.mid(22, frameLen - 22);
    } else {
        parsed.endCode = readLe16(rawFrame.constData() + 9);
        parsed.data = rawFrame.mid(11, frameLen - 11);
    }

    if (out)
        *out = std::move(parsed);
    return true;
}

bool decodeWordsFromResponse(QStringView frameType, const QByteArray &responseData, int expectedCount,
                             QList<quint16> *words, QString *error)
{
    if (expectedCount < 0)
        return fail(error, tr("期望的字数量无效"));
    QList<quint16> result;
    result.reserve(expectedCount);
    if (frameType == Frame3EAscii) {
        if (responseData.size() < qsizetype(expectedCount) * 4)
            return fail(error, tr("三菱 MC 3E ASCII 字响应数据长度不足"));
        for (int i = 0; i < expectedCount; ++i) {
            quint32 w = 0;
            if (!parseHexAsciiUint(QByteArrayView(responseData).mid(qsizetype(i) * 4, 4), &w))
                return fail(error, tr("三菱 MC 3E ASCII 字响应包含非十六进制字符"));
            result.append(static_cast<quint16>(w));
        }
    } else {
        if (responseData.size() < qsizetype(expectedCount) * 2)
            return fail(error, tr("三菱 MC 3E Binary 字响应数据长度不足"));
        for (int i = 0; i < expectedCount; ++i)
            result.append(readLe16(responseData.constData() + qsizetype(i) * 2));
    }
    if (words)
        *words = std::move(result);
    return true;
}

bool decodeBitsFromResponse(QStringView frameType, const QByteArray &responseData, int expectedCount,
                            QList<bool> *bits, QString *error)
{
    if (expectedCount < 0)
        return fail(error, tr("期望的位数量无效"));
    QList<bool> result;
    result.reserve(expectedCount);
    if (frameType == Frame3EAscii) {
        if (responseData.size() < expectedCount)
            return fail(error, tr("三菱 MC 3E ASCII 位响应数据长度不足"));
        for (int i = 0; i < expectedCount; ++i) {
            const char c = responseData.at(i);
            if (c != '0' && c != '1')
                return fail(error, tr("三菱 MC 3E ASCII 位响应包含无效字符"));
            result.append(c == '1');
        }
    } else {
        const qsizetype neededBytes = (expectedCount + 1) / 2;
        if (responseData.size() < neededBytes)
            return fail(error, tr("三菱 MC 3E Binary 位响应数据长度不足"));
        for (int i = 0; i < expectedCount; ++i) {
            const quint8 b = static_cast<quint8>(responseData.at(i / 2));
            const quint8 nibble = (i % 2 == 0) ? ((b >> 4) & 0x0F) : (b & 0x0F);
            result.append(nibble != 0);
        }
    }
    if (bits)
        *bits = std::move(result);
    return true;
}

QVariant decodePointFromWords(const Point &point, const QList<quint16> &words, int offsetWords)
{
    const int count = point.wordCount();
    if (offsetWords < 0 || offsetWords + count > words.size())
        return {};

    if (point.address.wordBit >= 0) {
        const quint16 w = words.at(offsetWords);
        return QVariant(((w >> point.address.wordBit) & 1u) != 0);
    }
    if (point.dataType == QLatin1String("bool"))
        return QVariant(words.at(offsetWords) != 0);
    if (point.dataType == QLatin1String("uint16"))
        return QVariant(qlonglong(words.at(offsetWords)));
    if (point.dataType == QLatin1String("int16"))
        return QVariant(qlonglong(static_cast<qint16>(words.at(offsetWords))));

    const bool highFirst = (point.wordOrder == WordOrderHighFirst);
    if (point.dataType == QLatin1String("uint32") || point.dataType == QLatin1String("int32") ||
        point.dataType == QLatin1String("float32")) {
        const quint16 w0 = words.at(offsetWords);
        const quint16 w1 = words.at(offsetWords + 1);
        const quint32 raw32 = highFirst ? ((quint32(w0) << 16) | quint32(w1))
                                        : ((quint32(w1) << 16) | quint32(w0));
        if (point.dataType == QLatin1String("uint32"))
            return QVariant(qlonglong(raw32));
        if (point.dataType == QLatin1String("int32"))
            return QVariant(qlonglong(static_cast<qint32>(raw32)));
        float f = 0.0f;
        std::memcpy(&f, &raw32, sizeof(f));
        return std::isfinite(f) ? QVariant(double(f)) : QVariant();
    }
    if (point.dataType == QLatin1String("float64")) {
        quint64 raw64 = 0;
        if (highFirst) {
            raw64 = (quint64(words.at(offsetWords)) << 48) | (quint64(words.at(offsetWords + 1)) << 32) |
                    (quint64(words.at(offsetWords + 2)) << 16) | quint64(words.at(offsetWords + 3));
        } else {
            raw64 = quint64(words.at(offsetWords)) | (quint64(words.at(offsetWords + 1)) << 16) |
                    (quint64(words.at(offsetWords + 2)) << 32) | (quint64(words.at(offsetWords + 3)) << 48);
        }
        double d = 0.0;
        std::memcpy(&d, &raw64, sizeof(d));
        return std::isfinite(d) ? QVariant(d) : QVariant();
    }
    if (point.dataType == QLatin1String("string")) {
        const int maxChars = std::clamp(point.stringLen, 1, 128);
        QByteArray bytes;
        bytes.reserve(count * 2);
        for (int i = 0; i < count; ++i) {
            const quint16 w = words.at(offsetWords + i);
            bytes.append(static_cast<char>(w & 0xFF));
            bytes.append(static_cast<char>((w >> 8) & 0xFF));
        }
        bytes.truncate(maxChars);
        const qsizetype nul = bytes.indexOf('\0');
        if (nul >= 0)
            bytes.truncate(nul);
        return QVariant(QString::fromUtf8(bytes));
    }
    return {};
}

QVariant decodePointFromBits(const Point &point, const QList<bool> &bits, int offsetBits)
{
    Q_UNUSED(point);
    if (offsetBits < 0 || offsetBits >= bits.size())
        return {};
    return QVariant(bits.at(offsetBits));
}

bool encodePointToBool(const QVariant &value, bool *bit, QString *error)
{
    const auto truth = bindingBoolean(value);
    if (!truth)
        return fail(error, tr("三菱 MC 布尔值需要 true/false 或 1/0"));
    if (bit)
        *bit = *truth;
    return true;
}

bool encodePointToWords(const Point &point, const QVariant &value, QList<quint16> *words, QString *error)
{
    if (!value.isValid() || value.isNull())
        return fail(error, tr("三菱 MC 写入值不能为空"));
    QList<quint16> out;
    const bool highFirst = (point.wordOrder == WordOrderHighFirst);

    if (point.dataType == QLatin1String("bool")) {
        bool b = false;
        if (!encodePointToBool(value, &b, error))
            return false;
        out.append(b ? 1 : 0);
    } else if (point.dataType == QLatin1String("uint16")) {
        quint64 v = 0;
        if (!parseUnsignedInteger(value, 65535, &v))
            return fail(error, tr("三菱 MC 写入值超出 uint16 范围 (0–65535)"));
        out.append(static_cast<quint16>(v));
    } else if (point.dataType == QLatin1String("int16")) {
        qint64 v = 0;
        if (!parseSignedInteger(value, -32768, 32767, &v))
            return fail(error, tr("三菱 MC 写入值超出 int16 范围 (-32768–32767)"));
        out.append(static_cast<quint16>(static_cast<qint16>(v)));
    } else if (point.dataType == QLatin1String("uint32") || point.dataType == QLatin1String("int32") ||
               point.dataType == QLatin1String("float32")) {
        quint32 raw32 = 0;
        if (point.dataType == QLatin1String("uint32")) {
            quint64 v = 0;
            if (!parseUnsignedInteger(value, std::numeric_limits<quint32>::max(), &v))
                return fail(error, tr("三菱 MC 写入值超出 uint32 范围"));
            raw32 = static_cast<quint32>(v);
        } else if (point.dataType == QLatin1String("int32")) {
            qint64 v = 0;
            if (!parseSignedInteger(value, std::numeric_limits<qint32>::min(), std::numeric_limits<qint32>::max(), &v))
                return fail(error, tr("三菱 MC 写入值超出 int32 范围"));
            raw32 = static_cast<quint32>(static_cast<qint32>(v));
        } else {
            const auto num = bindingFloat(value);
            if (!num || !std::isfinite(*num) ||
                std::abs(*num) > static_cast<double>(std::numeric_limits<float>::max()))
                return fail(error, tr("三菱 MC float32 写入值无效或超出范围"));
            const float f = static_cast<float>(*num);
            std::memcpy(&raw32, &f, sizeof(raw32));
        }
        const quint16 lo = static_cast<quint16>(raw32 & 0xFFFF);
        const quint16 hi = static_cast<quint16>((raw32 >> 16) & 0xFFFF);
        if (highFirst) {
            out.append(hi);
            out.append(lo);
        } else {
            out.append(lo);
            out.append(hi);
        }
    } else if (point.dataType == QLatin1String("float64")) {
        const auto num = bindingFloat(value);
        if (!num || !std::isfinite(*num))
            return fail(error, tr("三菱 MC float64 写入值无效"));
        quint64 raw64 = 0;
        const double d = *num;
        std::memcpy(&raw64, &d, sizeof(raw64));
        const quint16 w0 = static_cast<quint16>(raw64 & 0xFFFF);
        const quint16 w1 = static_cast<quint16>((raw64 >> 16) & 0xFFFF);
        const quint16 w2 = static_cast<quint16>((raw64 >> 32) & 0xFFFF);
        const quint16 w3 = static_cast<quint16>((raw64 >> 48) & 0xFFFF);
        if (highFirst) {
            out = {w3, w2, w1, w0};
        } else {
            out = {w0, w1, w2, w3};
        }
    } else if (point.dataType == QLatin1String("string")) {
        const int maxChars = std::clamp(point.stringLen, 1, 128);
        const int wc = (maxChars + 1) / 2;
        QByteArray utf8 = value.toString().toUtf8();
        utf8.truncate(maxChars);
        utf8.resize(wc * 2, '\0');
        out.reserve(wc);
        for (int i = 0; i < wc; ++i) {
            const quint8 lo = static_cast<quint8>(utf8.at(i * 2));
            const quint8 hi = static_cast<quint8>(utf8.at(i * 2 + 1));
            out.append(quint16(lo) | (quint16(hi) << 8));
        }
    } else {
        return fail(error, tr("不支持的三菱 MC 数据类型：%1").arg(point.dataType));
    }

    if (words)
        *words = std::move(out);
    return true;
}

std::optional<Config> config(const QJsonObject &props, QString *error)
{
    Config out;
    const auto bad = [&](const QString &msg) -> std::optional<Config> {
        fail(error, msg);
        return std::nullopt;
    };

    const auto hostVal = props.value(QStringLiteral("host"));
    if (!hostVal.isUndefined() && !hostVal.isString())
        return bad(tr("三菱 MC 主机地址必须是文本"));
    out.host = hostVal.toString(out.host).trimmed();
    if (!isValidHost(out.host))
        return bad(tr("三菱 MC 主机地址无效"));

    for (const char *key : {"frameType", "plcSeries"}) {
        if (props.contains(QLatin1String(key)) && !props.value(QLatin1String(key)).isString())
            return bad(tr("三菱 MC 帧格式或 PLC 系列参数类型无效"));
    }
    out.frameType = props.value(QStringLiteral("frameType")).toString(out.frameType);
    if (!frameTypes().contains(out.frameType))
        return bad(tr("不支持的三菱 MC 帧格式：%1").arg(out.frameType));
    out.plcSeries = props.value(QStringLiteral("plcSeries")).toString(out.plcSeries);
    if (!plcSeriesList().contains(out.plcSeries))
        return bad(tr("不支持的三菱 PLC 系列：%1").arg(out.plcSeries));

    if (!integerField(props, "port", 5000, 1, 65535, &out.port) ||
        !integerField(props, "networkNo", 0, 0, 239, &out.networkNo) ||
        !integerField(props, "pcNo", 255, 0, 255, &out.pcNo) ||
        !integerField(props, "ioNo", 0x03FF, 0, 0xFFFF, &out.ioNo) ||
        !integerField(props, "stationNo", 0, 0, 31, &out.stationNo) ||
        !integerField(props, "periodMs", 250, 10, 60000, &out.periodMs) ||
        !integerField(props, "timeoutMs", 1000, 50, 60000, &out.timeoutMs) ||
        !integerField(props, "reconnectIntervalMs", 2000, 200, 60000, &out.reconnectIntervalMs))
        return bad(tr("三菱 MC 端口、站号或周期参数超出允许范围"));

    for (const char *key : {"autoConnect", "autoReconnect"}) {
        if (props.contains(QLatin1String(key)) && !props.value(QLatin1String(key)).isBool())
            return bad(tr("三菱 MC 布尔配置项类型无效"));
    }
    out.autoConnect = props.value(QStringLiteral("autoConnect")).toBool(false);
    out.autoReconnect = props.value(QStringLiteral("autoReconnect")).toBool(true);
    return out;
}

std::optional<Point> point(const QJsonObject &object, QString *error)
{
    Point out;
    const auto addrVal = object.value(QStringLiteral("address"));
    if (!addrVal.isString() || !parseAddress(addrVal.toString(), &out.address, error)) {
        if (error && error->isEmpty())
            *error = tr("请填写有效的三菱 MC 软元件地址");
        return std::nullopt;
    }

    const auto typeVal = object.value(QStringLiteral("dataType"));
    if (!typeVal.isUndefined() && !typeVal.isString()) {
        fail(error, tr("三菱 MC 数据类型必须是文本"));
        return std::nullopt;
    }
    const QString fallbackType = out.isBitAccess() ? QStringLiteral("bool") : QStringLiteral("uint16");
    out.dataType = typeVal.toString(fallbackType);
    if (out.dataType.isEmpty())
        out.dataType = fallbackType;
    if (!dataTypes().contains(out.dataType)) {
        fail(error, tr("不支持的三菱 MC 数据类型：%1").arg(out.dataType));
        return std::nullopt;
    }
    if (out.isBitAccess() && out.dataType != QLatin1String("bool")) {
        fail(error, tr("三菱 MC 位地址 %1 只能使用 bool 数据类型").arg(out.address.canonical));
        return std::nullopt;
    }

    const auto orderVal = object.value(QStringLiteral("wordOrder"));
    if (!orderVal.isUndefined() && !orderVal.isString()) {
        fail(error, tr("三菱 MC 字序必须是文本"));
        return std::nullopt;
    }
    out.wordOrder = orderVal.toString(WordOrderLowFirst);
    if (out.wordOrder.isEmpty())
        out.wordOrder = WordOrderLowFirst;
    if (!wordOrders().contains(out.wordOrder)) {
        fail(error, tr("不支持的三菱 MC 字序：%1").arg(out.wordOrder));
        return std::nullopt;
    }

    if (!integerField(object, "stringLen", 16, 1, 128, &out.stringLen)) {
        fail(error, tr("三菱 MC 字符串长度须为 1–128"));
        return std::nullopt;
    }
    if (!integerField(object, "periodMs", 0, 0, 60000, &out.periodMs)) {
        fail(error, tr("三菱 MC 采集周期须为 0–60000 毫秒"));
        return std::nullopt;
    }

    const auto accessVal = object.value(QStringLiteral("access"));
    if (!accessVal.isUndefined() && !accessVal.isString()) {
        fail(error, tr("三菱 MC 读写权限必须是文本"));
        return std::nullopt;
    }
    out.access = accessVal.toString(QStringLiteral("RW"));
    if (out.access.isEmpty())
        out.access = QStringLiteral("RW");
    if (!accessModes().contains(out.access)) {
        fail(error, tr("三菱 MC 读写权限只能为 RW 或 R"));
        return std::nullopt;
    }
    return out;
}

QJsonObject pointJson(const Point &p)
{
    QJsonObject obj{
        {QStringLiteral("address"), p.address.canonical},
        {QStringLiteral("dataType"), p.dataType},
        {QStringLiteral("wordOrder"), p.wordOrder},
        {QStringLiteral("periodMs"), p.periodMs},
    };
    if (p.dataType == QLatin1String("string"))
        obj.insert(QStringLiteral("stringLen"), p.stringLen);
    if (!p.isWritable())
        obj.insert(QStringLiteral("access"), QStringLiteral("R"));
    return obj;
}

QString writeValueProblem(const QJsonObject &properties, const Point &pt, QStringView widgetType)
{
    const auto command = properties.value(QStringLiteral("mcCommand")).toObject();
    QStringList fields;
    if (widgetType == u"PushButton" && properties.value(QStringLiteral("mcInputId")).toString().isEmpty())
        fields = {QStringLiteral("value")};
    else if (widgetType == u"ToggleSwitch")
        fields = {QStringLiteral("onValue"), QStringLiteral("offValue")};
    for (const auto &field : fields) {
        const auto value = command.value(field);
        if (value.isUndefined())
            continue;
        QString error;
        if (pt.isBitAccess()) {
            bool b = false;
            if (!encodePointToBool(value.toVariant(), &b, &error))
                return error;
        } else {
            QList<quint16> words;
            if (!encodePointToWords(pt, value.toVariant(), &words, &error))
                return error;
        }
    }
    return {};
}

bool usesMc(const QJsonArray &widgets, const QJsonObject &logic)
{
    for (const auto &entry : logic.value(QStringLiteral("points")).toArray()) {
        const auto binding = entry.toObject().value(QStringLiteral("binding")).toObject();
        if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Mc)
            return true;
    }
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const auto *meta = WidgetRegistry::instance().find(type);
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        if (type == QLatin1String("McConfigCard") || bindsMc(widget, meta) || sendsMc(props, meta))
            return false;
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                if (props.value(QStringLiteral("_curve_%1_parseMode").arg(i)).toString() == ParseMode::Mc)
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
            if (widget.value(QStringLiteral("type")).toString() != QLatin1String("McConfigCard"))
                return true;
            const QString id = widget.value(QStringLiteral("id")).toString();
            if (id.isEmpty() || cards.contains(id))
                return fail(error, tr("三菱 MC 连接卡片需要唯一的控件 ID"));
            cards.insert(id);
            return config(widget.value(QStringLiteral("properties")).toObject(), error).has_value();
        }))
        return false;

    const auto checkPoint = [&](const QString &id, const QJsonObject &settings) -> std::optional<Point> {
        if (id.isEmpty() || (!allowExternalReferences && !cards.contains(id))) {
            fail(error, tr("三菱 MC 连接引用不存在或不是三菱 MC 卡片：%1").arg(id));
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
        if (bindsMc(widget, meta) &&
            !checkPoint(binding.value(QStringLiteral("sourceCardId")).toString(),
                        binding.value(QStringLiteral("mc")).toObject()))
            return false;
        if (sendsMc(props, meta) && props.value(McWritePoint).toString().isEmpty()) {
            const auto command = props.value(QStringLiteral("mcCommand")).toObject();
            const auto p = checkPoint(props.value(QStringLiteral("commandTargetId")).toString(), command);
            if (!p)
                return false;
            if (!p->isWritable())
                return fail(error, tr("三菱 MC 只读软元件不支持写入"));
            if (const auto problem = writeValueProblem(props, *p, type); !problem.isEmpty())
                return fail(error, problem);
        }
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                const auto curve = chartCurveBinding(props, i);
                if (curve.value(QStringLiteral("parseMode")).toString() == ParseMode::Mc &&
                    !checkPoint(curve.value(QStringLiteral("sourceCardId")).toString(),
                                curve.value(QStringLiteral("mc")).toObject()))
                    return false;
            }
        }
        return true;
    });
}

} // namespace fhmi::Mc
