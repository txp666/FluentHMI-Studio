#include "core/can_frame.h"

#include "core/hex_utils.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QRegularExpression>
#include <QtCore/QStringList>

#include <algorithm>
#include <chrono>

namespace fhmi {

double Can::estimatedFrameSeconds(const CanFrame &frame, double nominalBitrate, double dataBitrate)
{
    if (frame.error || frame.tpPackets > 0 || nominalBitrate <= 0)
        return 0;
    const int dataBits = frame.rtr ? 0 : int(frame.data.size()) * 8;
    if (!frame.fd) {
        const int stuffedRegion = (frame.extended ? 54 : 34) + dataBits;
        return (stuffedRegion + (stuffedRegion - 1) / 4 + 13) / nominalBitrate;
    }
    const int arbitration = frame.extended ? 36 : 17;
    const int crc = frame.data.size() > 16 ? 21 : 17;
    const int dataRegion = 5 + dataBits;
    const int dataPhase = dataRegion + (dataRegion + 3) / 4 + crc + 4 + 1 + (crc + 3) / 4;
    const double rate = frame.brs && dataBitrate > 0 ? dataBitrate : nominalBitrate;
    return (arbitration + (arbitration - 1) / 4 + 13) / nominalBitrate + dataPhase / rate;
}

qint64 Can::monotonicMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

namespace {

bool fail(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
    return false;
}

bool isHexDigit(QChar c)
{
    return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f') || (c >= u'A' && c <= u'F');
}

// Hex bytes with optional dots or spaces between them, as cansend writes them: whole bytes only.
std::optional<QByteArray> sendData(QStringView text)
{
    QString digits;
    for (const QChar c : text) {
        if (c == u'.' || c.isSpace()) {
            continue;
        }
        if (!isHexDigit(c)) {
            return std::nullopt;
        }
        digits += c;
    }
    if (digits.size() % 2 != 0) {
        return std::nullopt;
    }
    return QByteArray::fromHex(digits.toLatin1());
}

} // namespace

namespace Can {

std::optional<CanId> parseId(QStringView text, QString *error)
{
    QStringView digits = text.trimmed();
    const auto invalid = [&]() {
        fail(error, QCoreApplication::translate("fhmi", "CAN ID 无效: %1（十六进制，如 102 或 18FF50E5）")
                        .arg(text.trimmed().toString()));
        return std::nullopt;
    };
    if (digits.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        digits = digits.mid(2);
    }
    if (digits.isEmpty() || digits.size() > 8) {
        return invalid();
    }
    for (const QChar c : digits) {
        if (!isHexDigit(c)) {
            return invalid();
        }
    }
    bool ok = false;
    const quint32 value = digits.toUInt(&ok, 16);
    if (!ok || value > MaxExtendedId) {
        return invalid();
    }
    return CanId{value, value > MaxStandardId || digits.size() == 8};
}

QString idText(quint32 id, bool extended)
{
    return QStringLiteral("0x") + QStringLiteral("%1").arg(id, extended ? 8 : 3, 16, QLatin1Char('0')).toUpper();
}

bool isValidFdLength(int length)
{
    return (length >= 0 && length <= 8) || length == 12 || length == 16 || length == 20 || length == 24 ||
           length == 32 || length == 48 || length == 64;
}

int fdPaddedLength(int length)
{
    static constexpr int lengths[] = {12, 16, 20, 24, 32, 48, 64};
    if (length < 0) {
        return -1;
    }
    if (length <= 8) {
        return length;
    }
    for (const int valid : lengths) {
        if (length <= valid) {
            return valid;
        }
    }
    return -1;
}

bool padFdPayload(QByteArray &data)
{
    const int padded = fdPaddedLength(int(data.size()));
    if (padded < 0) {
        return false;
    }
    data.append(QByteArray(padded - data.size(), '\0'));
    return true;
}

int dlcToLength(int dlc)
{
    static constexpr int lengths[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64};
    return lengths[std::clamp(dlc, 0, 15)];
}

int lengthToDlc(int length)
{
    for (int dlc = 0; dlc < 16; ++dlc) {
        if (dlcToLength(dlc) >= length) {
            return dlc;
        }
    }
    return 15;
}

QString frameLine(const CanFrame &frame)
{
    QStringList parts{idText(frame.id, frame.extended)};
    if (frame.error) {
        parts << QStringLiteral("[ERR]");
    }
    if (frame.fd) {
        parts << QStringLiteral("[FD]");
    }
    if (frame.brs) {
        parts << QStringLiteral("[BRS]");
    }
    if (frame.extended) {
        parts << QStringLiteral("[EXT]");
    }
    if (frame.rtr) {
        parts << QStringLiteral("[RTR]");
    }
    if (frame.tpPackets > 0) {
        parts << QStringLiteral("[TP]");
    }
    parts << QStringLiteral("[%1]").arg(frame.data.size());
    if (!frame.data.isEmpty() && !frame.rtr) {
        parts << toHexString(frame.data);
    }
    return parts.join(QLatin1Char(' '));
}

std::optional<CanFrame> parseSendText(const QString &text, QString *error, bool padFd, bool allowTransport)
{
    const QString input = text.trimmed();
    const auto invalid = [error]() {
        fail(error, QCoreApplication::translate("fhmi", "CAN 链路请按 ID#数据 格式输入"));
        return std::nullopt;
    };
    const qsizetype hash = input.indexOf(QLatin1Char('#'));
    if (hash <= 0) {
        return invalid();
    }
    const auto id = parseId(QStringView(input).left(hash), error);
    if (!id) {
        return std::nullopt;
    }
    CanFrame frame;
    frame.id = id->id;
    frame.extended = id->extended;
    const auto transportTooLong = [error, allowTransport](qsizetype size) {
        if (!allowTransport || size <= MaxSignalBytes)
            return false;
        fail(error, QCoreApplication::translate("fhmi", "CAN 多帧输入最多 4096 字节"));
        return true;
    };
    QStringView rest = QStringView(input).mid(hash + 1);
    if (rest.startsWith(u'#')) {
        // ##<flags><data>: one hex nibble of flags, then the payload.
        if (rest.size() < 2 || !isHexDigit(rest.at(1))) {
            return invalid();
        }
        const int flags = QString(rest.at(1)).toInt(nullptr, 16);
        const auto data = sendData(rest.mid(2));
        if (!data) {
            return invalid();
        }
        frame.fd = true;
        frame.brs = flags & 0x1;
        frame.data = *data;
        if (transportTooLong(frame.data.size()))
            return std::nullopt;
        if (!allowTransport && frame.data.size() > 64) {
            fail(error, QCoreApplication::translate("fhmi", "CAN FD 数据最多 64 字节"));
            return std::nullopt;
        }
        if (padFd && frame.data.size() <= 64)
            padFdPayload(frame.data);
        return frame;
    }
    if (rest.startsWith(u'R') || rest.startsWith(u'r')) {
        // A remote frame asks for `len` bytes; its data field stays empty.
        const QStringView length = rest.mid(1).trimmed();
        bool ok = length.isEmpty();
        const int requested = length.isEmpty() ? 0 : length.toInt(&ok);
        if (!ok || requested < 0 || requested > 8) {
            return invalid();
        }
        frame.rtr = true;
        frame.data = QByteArray(requested, '\0');
        return frame;
    }
    const auto data = sendData(rest);
    if (!data) {
        return invalid();
    }
    if (transportTooLong(data->size()))
        return std::nullopt;
    if (!allowTransport && data->size() > 8) {
        fail(error, QCoreApplication::translate("fhmi", "CAN 数据最多 8 字节，CAN FD 请用 ID##标志数据"));
        return std::nullopt;
    }
    frame.data = *data;
    return frame;
}

FrameSample parseFrameSample(const QString &text)
{
    const auto tr = [](const char *source) { return QCoreApplication::translate("fhmi", source); };
    const QString input = text.trimmed();
    FrameSample sample;
    bool dataFrame = true;
    bool tp = false;
    qsizetype declaredSize = -1;
    if (input.contains(u'#')) {
        const auto frame = parseSendText(input, &sample.error, false, true);
        if (!frame)
            return sample;
        sample.id = CanId{frame->id, frame->extended};
        sample.fd = frame->fd;
        sample.bytes = frame->data;
        dataFrame = !frame->rtr && !frame->error;
    } else {
        static const QRegularExpression line(
            QStringLiteral(R"(^(\S+)\s+((?:\[(?:ERR|FD|BRS|EXT|RTR|TP)\]\s*)*)\[(\d{1,4})\]\s*(.*)$)"));
        const auto match = line.match(input);
        if (match.hasMatch()) {
            sample.id = parseId(match.capturedView(1), &sample.error);
            if (!sample.id)
                return sample;
            const auto flags = match.capturedView(2);
            if (flags.contains(QLatin1String("[EXT]")))
                sample.id->extended = true;
            sample.fd = flags.contains(QLatin1String("[FD]"));
            tp = flags.contains(QLatin1String("[TP]"));
            dataFrame = !flags.contains(QLatin1String("[RTR]")) && !flags.contains(QLatin1String("[ERR]"));
            declaredSize = match.capturedView(3).toInt();
        }
        const auto bytes = sendData(match.hasMatch() ? match.capturedView(4) : QStringView(input));
        if (!bytes || bytes->size() > MaxSignalBytes) {
            sample.error = tr("请输入完整的 HEX 字节，最多 4096 字节");
            return sample;
        }
        sample.bytes = *bytes;
    }
    const auto length = sample.bytes.size();
    if (!dataFrame)
        sample.error = tr("远程帧或错误帧没有可解析的数据");
    else if (declaredSize >= 0 && declaredSize != length)
        sample.error = tr("样例报文的字节数与标记不符");
    else if (sample.id && !sample.fd && !tp && length > 8 && length <= 64)
        sample.error = tr("CAN 数据最多 8 字节，CAN FD 请用 ID##标志数据");
    else if (sample.fd && !tp && length <= 64 && !isValidFdLength(int(length)))
        sample.error = tr("CAN FD 样例长度应为 0–8、12、16、20、24、32、48 或 64 字节");
    else if (sample.fd && !tp && declaredSize >= 0 && length > 64)
        sample.error = tr("CAN FD 数据最多 64 字节");
    return sample;
}

} // namespace Can

std::optional<CanFilter> CanFilter::parse(const QString &text, QString *error)
{
    CanFilter filter;
    QString normalized = text;
    normalized.replace(QStringLiteral("，"), QStringLiteral(",")); // i18n: ignore
    for (QString part : normalized.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts)) {
        const qsizetype dash = part.indexOf(QLatin1Char('-'));
        const auto first = Can::parseId(dash < 0 ? QStringView(part) : QStringView(part).left(dash), error);
        const auto last = dash < 0 ? first : Can::parseId(QStringView(part).mid(dash + 1), error);
        if (!first || !last) {
            return std::nullopt;
        }
        if (last->id < first->id) {
            fail(error, QCoreApplication::translate("fhmi", "CAN 过滤范围无效: %1").arg(part));
            return std::nullopt;
        }
        filter.m_ranges.append({first->id, last->id, first->extended || last->extended});
    }
    return filter;
}

bool CanFilter::accepts(quint32 id, bool extended) const
{
    if (m_ranges.isEmpty()) {
        return true;
    }
    for (const Range &range : m_ranges) {
        if (range.extended == extended && id >= range.first && id <= range.last) {
            return true;
        }
    }
    return false;
}

} // namespace fhmi
