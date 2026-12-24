#include "core/can_signal.h"

#include "core/binding.h"
#include "core/command_encoder.h"
#include "core/dbc.h"
#include "core/isotp.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QLocale>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QtNumeric>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <limits>

namespace fhmi {

namespace {

bool fail(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
    return false;
}

quint64 mask(int length)
{
    return length >= 64 ? ~quint64(0) : (quint64(1) << length) - 1;
}

// The bit positions of a signal, MSB first for Motorola and LSB first for Intel, as the DBC numbers them:
// byte = position / 8, bit = position % 8 (bit 0 the least significant of the byte).
template <typename Visit> void forEachBit(const CanSignalDef &signal, Visit visit)
{
    if (!signal.motorola) {
        for (int i = 0; i < signal.length; ++i) {
            visit(signal.start + i, i);
        }
        return;
    }
    // Motorola "sawtooth": from the MSB down through its byte, then on at bit 7 of the next byte.
    int position = signal.start;
    for (int i = 0; i < signal.length; ++i) {
        visit(position, signal.length - 1 - i);
        position = position % 8 == 0 ? position + 15 : position - 1;
    }
}

bool integral(double value)
{
    return std::isfinite(value) && std::floor(value) == value && std::fabs(value) < 9.0e18;
}

// The raw value as a signed integer when the signal is signed (two's complement), else as it is.
qint64 signedRaw(const CanSignalDef &signal, quint64 bits)
{
    if (signal.isSigned && signal.length < 64 && ((bits >> (signal.length - 1)) & 1)) {
        bits |= ~mask(signal.length);
    }
    return qint64(bits);
}

QString outOfRange(const CanSignalDef &signal, const QString &value)
{
    return QCoreApplication::translate("fhmi", "信号 %1 的值 %2 超出范围").arg(signal.name, value);
}

// Raw bits for a whole raw value, or nullopt when it is outside the signal's bit range.
std::optional<quint64> integerBits(const CanSignalDef &signal, qint64 raw, bool rawIsUnsigned)
{
    if (signal.isSigned) {
        if (rawIsUnsigned && quint64(raw) > quint64(std::numeric_limits<qint64>::max())) {
            return std::nullopt;
        }
        if (signal.length < 64) {
            const qint64 high = (qint64(1) << (signal.length - 1)) - 1;
            if (raw < -high - 1 || raw > high) {
                return std::nullopt;
            }
        }
        return quint64(raw) & mask(signal.length);
    }
    if (!rawIsUnsigned && raw < 0) {
        return std::nullopt;
    }
    if (quint64(raw) > mask(signal.length)) {
        return std::nullopt;
    }
    return quint64(raw);
}

// The body of an SG_ line, shared by DBC files and canSignals:
// <Name> [M|m<n>] : <start>|<length>@<0|1><+|-> [(<factor>,<offset>)] [[<min>|<max>]] ["<unit>"] [receivers]
const QRegularExpression &signalPattern()
{
    static const QRegularExpression pattern(QStringLiteral(
        "^([A-Za-z_][A-Za-z0-9_]*)\\s*(M|m\\d+M?)?\\s*:\\s*(\\d+)\\s*\\|\\s*(\\d+)\\s*@\\s*([01])\\s*([+fda-])"
        "\\s*(?:\\(\\s*([^,()]*?)\\s*,\\s*([^,()]*?)\\s*\\))?"
        "\\s*(?:\\[\\s*([^|\\]]*?)\\s*\\|\\s*([^\\]]*?)\\s*\\])?"
        "\\s*(?:\"((?:[^\"\\\\]|\\\\.)*)\")?\\s*(.*)$"));
    return pattern;
}

} // namespace

// ---------------------------------------------------------------------------
// CanSignalDef
// ---------------------------------------------------------------------------

bool CanSignalDef::fits(qsizetype dataLength) const
{
    return start >= 0 && start <= J1939::MaxSignalBit && length >= 1 &&
           length <= (valueType == ValueType::Ascii ? MaxAsciiBits : 64) && bytesNeeded() <= dataLength;
}

int CanSignalDef::bytesNeeded() const
{
    const int first = motorola ? 7 - start % 8 : start % 8;
    return start / 8 + (first + length + 7) / 8;
}

QList<int> CanSignalDef::bitPositions() const
{
    QList<int> bits;
    bits.reserve(length);
    forEachBit(*this, [&](int position, int) { bits.append(position); });
    return bits;
}

quint64 CanSignalDef::rawBits(const QByteArray &data) const
{
    Q_ASSERT(valueType != ValueType::Ascii);
    quint64 bits = 0;
    const auto *bytes = reinterpret_cast<const quint8 *>(data.constData());
    forEachBit(*this, [&](int position, int index) {
        if ((bytes[position / 8] >> (position % 8)) & 1) {
            bits |= quint64(1) << index;
        }
    });
    return bits;
}

void CanSignalDef::putRawBits(QByteArray &data, quint64 bits) const
{
    Q_ASSERT(valueType != ValueType::Ascii);
    char *bytes = data.data();
    forEachBit(*this, [&](int position, int index) {
        const char bit = char(1 << (position % 8));
        if ((bits >> index) & 1) {
            bytes[position / 8] = char(bytes[position / 8] | bit);
        } else {
            bytes[position / 8] = char(bytes[position / 8] & ~bit);
        }
    });
}

QVariant CanSignalDef::decode(const QByteArray &data) const
{
    if (!fits(data.size())) {
        return QVariant();
    }
    if (valueType == ValueType::Ascii) {
        QByteArray text = data.mid(start / 8, length / 8);
        if (const qsizetype end = text.indexOf('\0'); end >= 0)
            text.truncate(end);
        while (!text.isEmpty() && (quint8(text.back()) == 0xFF || text.back() == ' '))
            text.chop(1);
        return QString::fromLatin1(text);
    }
    const quint64 bits = rawBits(data);
    if (valueType == ValueType::Float32) {
        const quint32 word = quint32(bits);
        float value = 0;
        std::memcpy(&value, &word, sizeof value);
        return double(value) * factor + offset;
    }
    if (valueType == ValueType::Double) {
        double value = 0;
        std::memcpy(&value, &bits, sizeof value);
        return value * factor + offset;
    }
    const bool hugeUnsigned = !isSigned && bits > quint64(std::numeric_limits<qint64>::max());
    if (hugeUnsigned) {
        return double(bits) * factor + offset;
    }
    const qint64 raw = signedRaw(*this, bits);
    if (integral(factor) && integral(offset)) {
        qint64 scaled = 0;
        qint64 result = 0;
        if (!qMulOverflow(raw, qint64(factor), &scaled) && !qAddOverflow(scaled, qint64(offset), &result)) {
            return qlonglong(result);
        }
    }
    return double(raw) * factor + offset;
}

QString CanSignalDef::valueText(const QByteArray &data) const
{
    if (valueDescriptions.isEmpty() || valueType != ValueType::Integer || !fits(data.size())) {
        return QString();
    }
    return valueDescriptions.value(signedRaw(*this, rawBits(data)));
}

std::optional<quint64> CanSignalDef::encode(const QString &value, QString *error) const
{
    if (valueType == ValueType::Ascii) {
        fail(error, QCoreApplication::translate("fhmi", "信号 %1 需要按 ASCII 字节写入").arg(name));
        return std::nullopt;
    }
    const QString text = value.trimmed();
    if (text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        // 0x…: the raw bits, taken as they are. Factor, offset and the physical limits are for decimal values; a
        // hex value is what a tester reads off the bus, so it must not be scaled behind their back.
        bool ok = false;
        const quint64 bits = text.mid(2).toULongLong(&ok, 16);
        // toULongLong accepts a sign and spaces, which a bit pattern has no use for.
        const bool digitsOnly = ok && text.size() > 2 && text.at(2).isLetterOrNumber();
        if (!digitsOnly) {
            fail(error, QCoreApplication::translate("fhmi", "信号 %1 的值无效: %2").arg(name, text));
            return std::nullopt;
        }
        if (bits > mask(length)) {
            fail(error, outOfRange(*this, text));
            return std::nullopt;
        }
        return bits;
    }
    if (valueType == ValueType::Integer && factor == 1 && integral(offset)) {
        // Whole numbers are worked exactly, so 64-bit raw values do not go through a double.
        bool ok = false;
        const qlonglong number = text.toLongLong(&ok);
        if (ok) {
            qint64 raw = 0;
            if (qSubOverflow(qint64(number), qint64(offset), &raw)) {
                fail(error, outOfRange(*this, text));
                return std::nullopt;
            }
            const auto bits = integerBits(*this, raw, false);
            if (!bits) {
                fail(error, outOfRange(*this, text));
            }
            return bits;
        }
        const qulonglong big = text.toULongLong(&ok);
        if (ok && offset == 0) {
            const auto bits = integerBits(*this, qint64(big), true);
            if (!bits) {
                fail(error, outOfRange(*this, text));
            }
            return bits;
        }
    }
    bool ok = false;
    const double number = text.toDouble(&ok);
    if (ok) {
        return encode(number, error);
    }
    if (valueType == ValueType::Integer) {
        for (auto it = valueDescriptions.constBegin(); it != valueDescriptions.constEnd(); ++it) {
            if (it.value() == text) {
                const auto bits = integerBits(*this, it.key(), false);
                if (!bits) {
                    fail(error, outOfRange(*this, text));
                }
                return bits;
            }
        }
    }
    fail(error, QCoreApplication::translate("fhmi", "信号 %1 的值无效: %2").arg(name, text));
    return std::nullopt;
}

std::optional<quint64> CanSignalDef::encode(double physical, QString *error) const
{
    if (valueType == ValueType::Ascii) {
        fail(error, QCoreApplication::translate("fhmi", "信号 %1 需要按 ASCII 字节写入").arg(name));
        return std::nullopt;
    }
    const QString shown = QString::number(physical, 'g', 15);
    if (!std::isfinite(physical) || factor == 0) {
        fail(error, QCoreApplication::translate("fhmi", "信号 %1 的值无效: %2").arg(name, shown));
        return std::nullopt;
    }
    const double scaled = (physical - offset) / factor;
    if (valueType == ValueType::Float32) {
        if (!std::isfinite(scaled) || std::fabs(scaled) > double(FLT_MAX)) {
            fail(error, outOfRange(*this, shown));
            return std::nullopt;
        }
        const float value = float(scaled);
        quint32 word = 0;
        std::memcpy(&word, &value, sizeof word);
        return quint64(word);
    }
    if (valueType == ValueType::Double) {
        if (!std::isfinite(scaled)) {
            fail(error, outOfRange(*this, shown));
            return std::nullopt;
        }
        quint64 bits = 0;
        std::memcpy(&bits, &scaled, sizeof bits);
        return bits;
    }
    const double raw = std::round(scaled); // half away from zero
    const double span = std::ldexp(1.0, length); // 2^length
    if (isSigned) {
        if (!(raw >= -span / 2 && raw < span / 2)) {
            fail(error, outOfRange(*this, shown));
            return std::nullopt;
        }
        return quint64(qint64(raw)) & mask(length);
    }
    if (!(raw >= 0 && raw < span)) {
        fail(error, outOfRange(*this, shown));
        return std::nullopt;
    }
    return quint64(raw);
}

bool CanSignalDef::encode(const QVariant &value, QByteArray &payload, QByteArray &written, QString *error) const
{
    if (!validate(error))
        return false;
    if (!fits(std::min(payload.size(), written.size())))
        return fail(error, QCoreApplication::translate("fhmi", "信号 %1 超出载荷长度").arg(name));
    if (valueType == ValueType::Ascii) {
        const int count = length / 8;
        const QByteArray text = value.toString().toLatin1();
        if (text.size() > count)
            return fail(error, QCoreApplication::translate("fhmi", "ASCII 信号 %1 最多可写入 %2 字节")
                                   .arg(name).arg(count));
        payload.replace(start / 8, count, text.leftJustified(count, char(0xFF)));
        written.replace(start / 8, count, QByteArray(count, char(0xFF)));
        return true;
    }
    const auto bits = encode(value.toString(), error);
    if (!bits)
        return false;
    putRawBits(payload, *bits);
    putRawBits(written, std::numeric_limits<quint64>::max());
    return true;
}

quint64 CanSignalDef::initialBits() const
{
    if (!startValue || valueType != ValueType::Integer || !std::isfinite(*startValue)) {
        return 0;
    }
    const double raw = std::round(*startValue);
    if (std::fabs(raw) >= 9.0e18) {
        return 0;
    }
    const auto bits = integerBits(*this, qint64(raw), false);
    return bits ? *bits : 0;
}

bool CanSignalDef::validate(QString *error) const
{
    if (valueType == ValueType::Ascii) {
        if (length < 8 || length > MaxAsciiBits || length % 8 || start % 8 != (motorola ? 7 : 0))
            return fail(error, QCoreApplication::translate("fhmi", "ASCII 信号 %1 需要字节对齐，长度为 1–255 字节")
                                   .arg(name));
    } else if (length < 1 || length > 64) {
        return fail(error, QCoreApplication::translate("fhmi", "信号 %1 的长度必须在 1–64 位之间").arg(name));
    }
    if (valueType == ValueType::Float32 && length != 32) {
        return fail(error, QCoreApplication::translate("fhmi", "信号 %1 是 float，长度必须是 32 位").arg(name));
    }
    if (valueType == ValueType::Double && length != 64) {
        return fail(error, QCoreApplication::translate("fhmi", "信号 %1 是 double，长度必须是 64 位").arg(name));
    }
    if (!fits(Can::MaxSignalBytes)) {
        return fail(error, QCoreApplication::translate("fhmi", "信号 %1 的位置超出 4096 字节").arg(name));
    }
    return true;
}

std::optional<int> motorolaMsbStart(int lsbStart, int length)
{
    if (lsbStart < 0 || lsbStart > J1939::MaxSignalBit || length < 1 || length > CanSignalDef::MaxAsciiBits) {
        return std::nullopt;
    }
    int position = lsbStart;
    for (int i = 1; i < length; ++i) {
        position = position % 8 == 7 ? position - 15 : position + 1;
        if (position < 0) {
            // Checked at every step: C++'s % of a negative position would walk it back into byte 0.
            return std::nullopt;
        }
    }
    return position;
}

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------

// Shared with the DBC parser: fills `signal` from an SG_ body; `mux` gets the multiplexer marker and `rest`
// what follows the unit (the receivers).
bool parseSignalBody(const QString &body, CanSignalDef *signal, QString *mux, QString *rest, QString *error, bool dbc)
{
    const QRegularExpressionMatch match = signalPattern().match(body.trimmed());
    if (!match.hasMatch()) {
        return fail(error, QCoreApplication::translate("fhmi", "信号格式错误"));
    }
    CanSignalDef parsed;
    parsed.name = match.captured(1);
    *mux = match.captured(2);
    *rest = match.captured(12).trimmed();
    bool positionOk = false;
    bool lengthOk = false;
    parsed.start = match.capturedView(3).toInt(&positionOk);
    parsed.length = match.capturedView(4).toInt(&lengthOk);
    if (!positionOk || !lengthOk)
        return fail(error, QCoreApplication::translate("fhmi", "信号格式错误"));
    parsed.motorola = match.captured(5) == QLatin1String("0");
    parsed.isSigned = match.captured(6) == QLatin1String("-");
    const auto number = [&match](int group, double fallback, bool *ok) {
        if (match.captured(group).isNull()) {
            return fallback;
        }
        bool good = false;
        const double value = match.captured(group).toDouble(&good);
        *ok = *ok && good && std::isfinite(value);
        return value;
    };
    bool ok = true;
    parsed.factor = number(7, 1, &ok);
    parsed.offset = number(8, 0, &ok);
    parsed.minimum = number(9, 0, &ok);
    parsed.maximum = number(10, 0, &ok);
    if (!ok || parsed.factor == 0) {
        return fail(error, QCoreApplication::translate("fhmi", "信号 %1 的因子、偏移或范围不是数字").arg(parsed.name));
    }
    parsed.unit = match.captured(11);
    const auto suffix = match.capturedView(6);
    if (suffix == u"a" || (dbc && (parsed.length > 64 || parsed.unit.compare(u"ASCII", Qt::CaseInsensitive) == 0 ||
                                  parsed.unit.compare(u"STRING", Qt::CaseInsensitive) == 0))) {
        parsed.valueType = CanSignalDef::ValueType::Ascii;
        parsed.isSigned = false;
    } else if (suffix == u"f") {
        parsed.valueType = CanSignalDef::ValueType::Float32;
    } else if (suffix == u"d") {
        parsed.valueType = CanSignalDef::ValueType::Double;
    }
    if (!parsed.validate(error)) {
        return false;
    }
    *signal = parsed;
    return true;
}

std::optional<QList<InlineSignal>> parseInlineSignals(const QString &text, QString *error)
{
    QList<InlineSignal> out;
    const QStringList lines = text.split(QLatin1Char('\n'));
    static const QRegularExpression head(QStringLiteral("^(\\S+)\\s+(?:SG_\\s+)?(.*)$"));
    for (int i = 0; i < lines.size(); ++i) {
        const QString line = lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1String("//"))) {
            continue;
        }
        const auto bad = [&](const QString &why) {
            fail(error, QCoreApplication::translate("fhmi", "CAN 信号第 %1 行: %2").arg(i + 1).arg(why));
            return std::nullopt;
        };
        const QRegularExpressionMatch match = head.match(line);
        if (!match.hasMatch()) {
            return bad(QCoreApplication::translate("fhmi", "信号格式错误"));
        }
        QString why;
        const auto id = Can::parseId(match.captured(1), &why);
        if (!id) {
            return bad(why);
        }
        InlineSignal entry{*id, {}, i};
        QString mux;
        QString rest;
        if (!parseSignalBody(match.captured(2), &entry.signal, &mux, &rest, &why)) {
            return bad(why);
        }
        if (!mux.isEmpty() || !rest.isEmpty()) {
            return bad(QCoreApplication::translate("fhmi", "信号格式错误"));
        }
        out.append(entry);
    }
    return out;
}

QString formatInlineSignal(const InlineSignal &entry)
{
    const auto &signal = entry.signal;
    const auto number = [](double value) { return QString::number(value, 'g', QLocale::FloatingPointShortest); };
    QChar suffix = signal.isSigned ? u'-' : u'+';
    switch (signal.valueType) {
    case CanSignalDef::ValueType::Integer: break;
    case CanSignalDef::ValueType::Float32: suffix = u'f'; break;
    case CanSignalDef::ValueType::Double: suffix = u'd'; break;
    case CanSignalDef::ValueType::Ascii: suffix = u'a'; break;
    }
    return QStringLiteral("%1 %2 : %3|%4@%5%6 (%7,%8) [%9|%10] \"%11\"")
        .arg(Can::idText(entry.id.id, entry.id.extended), signal.name)
        .arg(signal.start).arg(signal.length)
        .arg(signal.motorola ? 0 : 1).arg(suffix)
        .arg(number(signal.factor), number(signal.offset), number(signal.minimum), number(signal.maximum), signal.unit);
}

QString inlineSignalKey(const CanId &id, const QString &name)
{
    return Can::idText(id.id, id.extended) + QLatin1Char('.') + name;
}

std::optional<QList<QPair<QString, QString>>> parseAssignments(const QString &text, QString *error)
{
    QList<QPair<QString, QString>> out;
    static const QRegularExpression separators(QStringLiteral("[,;\\n]"));
    for (const QString &part : text.split(separators)) {
        const QString item = part.trimmed();
        if (item.isEmpty()) {
            continue;
        }
        const qsizetype equals = item.indexOf(QLatin1Char('='));
        const QString name = equals < 0 ? QString() : item.left(equals).trimmed();
        const QString value = equals < 0 ? QString() : item.mid(equals + 1).trimmed();
        if (name.isEmpty() || value.isEmpty()) {
            fail(error, QCoreApplication::translate("fhmi", "CAN 命令应写成 信号=值，用逗号分隔: %1").arg(item));
            return std::nullopt;
        }
        out.append({name, value});
    }
    if (out.isEmpty()) {
        fail(error, QCoreApplication::translate("fhmi", "CAN 命令应写成 信号=值，用逗号分隔: %1").arg(text));
        return std::nullopt;
    }
    return out;
}

// ---------------------------------------------------------------------------
// CanSignalSet
// ---------------------------------------------------------------------------

std::optional<CanSignalSet> CanSignalSet::build(std::shared_ptr<const CanDatabase> dbc, const QString &inlineText,
                                                QString *error)
{
    const auto lines = parseInlineSignals(inlineText, error);
    if (!lines) {
        return std::nullopt;
    }
    CanSignalSet set;
    set.m_dbc = std::move(dbc);
    if (set.m_dbc) {
        for (const auto &message : set.m_dbc->messages) {
            if (message.id.extended)
                set.m_extendedIds.add(message.id.id);
        }
    }
    QSet<QString> names;
    for (const InlineSignal &line : *lines) {
        const auto twice = [&]() {
            fail(error, QCoreApplication::translate("fhmi", "CAN 信号 %1 定义了两次").arg(line.signal.name));
            return std::nullopt;
        };
        if (names.contains(line.signal.name)) {
            return twice();
        }
        names.insert(line.signal.name);
        if (const CanMessageDef *message = set.m_dbc ? set.m_dbc->findExact(line.id) : nullptr) {
            for (const CanSignalDef &signal : message->signalDefs) {
                if (signal.name == line.signal.name) {
                    return twice();
                }
            }
        }
        auto it = set.m_inline.find(line.id.key());
        if (it == set.m_inline.end()) {
            set.m_inlineOrder.append(line.id);
            if (line.id.extended)
                set.m_extendedIds.add(line.id.id);
            it = set.m_inline.insert(line.id.key(), {});
        }
        it->append(line.signal);
    }
    return set;
}

bool CanSignalSet::isEmpty() const
{
    return m_inline.isEmpty() && (!m_dbc || m_dbc->messages.isEmpty());
}

CanId CanSignalSet::definitionId(const CanId &id) const
{
    return id.extended ? CanId{m_extendedIds.find(id.id).value_or(id.id), true} : id;
}

quint32 CanSignalSet::resolveJ1939Id(quint8 wirePriority, quint32 pgn, quint8 da, quint8 sa) const
{
    const quint32 wireId = J1939::makeId(wirePriority, pgn, da, sa);
    const auto match = m_extendedIds.find(wireId);
    return match ? J1939::makeId(J1939::unpack(*match).priority, pgn, da, sa) : wireId;
}

Message CanSignalSet::decode(const CanFrame &frame) const
{
    Message out;
    if (frame.error || frame.rtr || (frame.isoTp && !frame.tpPackets)) {
        return out;
    }
    const CanId id = definitionId({frame.id, frame.extended});
    const auto *message = m_dbc ? m_dbc->findExact(id) : nullptr;
    const QString messageName = message ? message->name : Can::idText(id);
    static const QRegularExpression indexed(QStringLiteral(R"(^(.+)_(\d+)$)"));
    QMap<QString, QMap<quint64, QVariant>> arrays;
    QSet<QString> explicitKeys;
    const auto add = [&](const CanSignalDef &signal, const QString &qualified, bool descriptions) {
        explicitKeys.insert(signal.name);
        explicitKeys.insert(qualified);
        const QVariant value = signal.decode(frame.data);
        if (!value.isValid())
            return;
        out.insert(qualified, value);
        out.insert(signal.name, value);
        if (descriptions) {
            const QString text = signal.valueText(frame.data);
            if (!text.isEmpty()) {
                out.insert(qualified + QLatin1String(".text"), text);
                out.insert(signal.name + QLatin1String(".text"), text);
            }
        }
        if (signal.valueType != CanSignalDef::ValueType::Ascii) {
            const auto match = indexed.match(signal.name);
            bool ok = false;
            const quint64 index = match.capturedView(2).toULongLong(&ok);
            if (ok)
                arrays[match.captured(1)].insert(index, value);
        }
    };
    if (message) {
        const QString prefix = messageName + u'.';
        for (const auto &signal : message->signalDefs)
            add(signal, prefix + signal.name, true);
    }
    const auto it = m_inline.constFind(id.key());
    if (it != m_inline.constEnd()) {
        for (const auto &signal : *it)
            add(signal, inlineSignalKey(id, signal.name), false);
    }
    for (auto array = arrays.cbegin(); array != arrays.cend(); ++array) {
        if (array->size() < 2)
            continue;
        const QVariantList values = array->values();
        const QString qualified = messageName + u'.' + array.key();
        if (!explicitKeys.contains(array.key()))
            out.insert(array.key(), values);
        if (!explicitKeys.contains(qualified))
            out.insert(qualified, values);
    }
    return out;
}

QString CanSignalSet::signalsText(const CanFrame &frame) const
{
    if (frame.error || frame.rtr || (frame.isoTp && !frame.tpPackets)) {
        return QString();
    }
    QStringList parts;
    const auto add = [&](const CanSignalDef &signal) {
        const QVariant value = signal.decode(frame.data);
        if (!value.isValid()) {
            return;
        }
        const QString text = signal.valueText(frame.data);
        QString shown = text.isEmpty() ? displayString(value) : text;
        if (text.isEmpty() && !signal.unit.isEmpty()) {
            shown += QLatin1Char(' ') + signal.unit;
        }
        parts << signal.name + QLatin1Char('=') + shown;
    };
    const CanId id = definitionId({frame.id, frame.extended});
    if (const CanMessageDef *message = m_dbc ? m_dbc->findExact(id) : nullptr) {
        for (const CanSignalDef &signal : message->signalDefs) {
            add(signal);
        }
    }
    for (const CanSignalDef &signal : m_inline.value(id.key())) {
        add(signal);
    }
    return parts.join(QStringLiteral(", "));
}

QString CanSignalSet::messageName(const CanId &id) const
{
    const CanMessageDef *message = m_dbc ? m_dbc->findExact(definitionId(id)) : nullptr;
    return message ? message->name : QString();
}

std::optional<CanSignalSet::Target> CanSignalSet::target(const QString &canId, QString *error) const
{
    const QString text = canId.trimmed();
    Target target;
    const CanMessageDef *message = m_dbc ? m_dbc->findByName(text) : nullptr;
    if (message) {
        target.id = message->id;
        target.definitionId = message->id;
    } else {
        QString why;
        const auto id = Can::parseId(text, &why);
        if (!id) {
            fail(error, m_dbc ? QCoreApplication::translate("fhmi", "DBC 中没有报文 %1，它也不是有效的 CAN ID").arg(text)
                              : why);
            return std::nullopt;
        }
        target.id = *id;
        target.definitionId = definitionId(*id);
        message = m_dbc ? m_dbc->findExact(target.definitionId) : nullptr;
    }
    int needed = 0;
    bool longAscii = false;
    if (message) {
        target.name = message->name;
        target.fd = message->fd;
        target.j1939 = message->j1939;
        target.length = message->length;
        target.cycleTime = message->cycleTime;
        for (const CanSignalDef &signal : message->signalDefs) {
            target.signalDefs.append(&signal);
        }
    }
    const auto it = m_inline.constFind(target.definitionId.key());
    if (it != m_inline.constEnd()) {
        for (const CanSignalDef &signal : *it) {
            target.signalDefs.append(&signal);
            needed = std::max(needed, signal.bytesNeeded());
            longAscii |= signal.valueType == CanSignalDef::ValueType::Ascii && signal.bytesNeeded() > 8;
        }
    }
    target.hasSignals = !target.signalDefs.isEmpty();
    if (!message && target.hasSignals) {
        target.j1939 = target.id.extended && (needed > 64 || longAscii);
        target.fd = needed > 8 && !target.j1939;
        target.length = target.fd && needed <= 64 ? Can::fdPaddedLength(needed) : std::max(8, needed);
    }
    return target;
}

std::optional<CanSignalSet::Payload> CanSignalSet::preparePayload(const CanCommand &command, QString *error,
                                                                bool j1939Tp, const IsoTp::Rules *isoTpRules) const
{
    const auto resolved = target(command.target, error);
    if (!resolved)
        return std::nullopt;
    const auto rejected = [error](const QString &message) -> std::optional<Payload> {
        fail(error, message);
        return std::nullopt;
    };

    Payload payload;
    CanFrame &frame = payload.frame;
    frame.id = resolved->id.id;
    frame.extended = resolved->id.extended;
    const bool isoTp = isoTpRules && isoTpRules->managesFrame(resolved->id);
    payload.targetName = resolved->name.isEmpty() ? Can::idText(resolved->id) : resolved->name;
    payload.periodMs = command.cycleMs.value_or(resolved->cycleTime);
    const auto checkLength = [&](qsizetype length) -> QString {
        if (isoTp) {
            if (length > IsoTp::MaxPayloadBytes)
                return QCoreApplication::translate("fhmi", "ISO-TP 报文最大支持 16384 字节");
            return {};
        }
        if (frame.fd && length > 64)
            return QCoreApplication::translate("fhmi", "CAN FD 数据最多 64 字节");
        if (!frame.fd && length > J1939::MaxTpBytes)
            return QCoreApplication::translate("fhmi", "J1939 / GB/T 27930 多帧报文最大支持 1785 字节");
        if (!frame.fd && length > 8 && !frame.extended)
            return QCoreApplication::translate("fhmi", "J1939 / GB/T 27930 多帧报文必须使用 29 位扩展帧 ID");
        return {};
    };

    if (!resolved->hasSignals) {
        if (!command.payload)
            return rejected(command.payloadError);
        frame.fd = command.fd;
        frame.data = *command.payload;
        if (const QString problem = checkLength(frame.data.size()); !problem.isEmpty())
            return rejected(problem);
        if (frame.fd && !isoTp)
            Can::padFdPayload(frame.data);
        return payload;
    }

    if (command.rawOnly)
        return rejected(QCoreApplication::translate("fhmi", "报文 %1 使用 CAN 信号定义，无法按 HEX 模板字段发送").arg(payload.targetName));
    const auto assignments = parseAssignments(command.assignments, error);
    if (!assignments)
        return std::nullopt;
    // A DBC sets its own format. For inline signals, an explicit FD selection overrides channel TP.
    int length = resolved->length;
    frame.fd = resolved->fd;
    if (resolved->name.isEmpty()) {
        if (isoTp) {
            frame.fd = command.fd;
            length = 0;
            for (const auto *signal : resolved->signalDefs)
                length = std::max(length, signal->bytesNeeded());
        } else if (command.fd) {
            frame.fd = true;
        } else if (frame.extended && j1939Tp && frame.fd) {
            frame.fd = false;
            length = 8;
            for (const auto *signal : resolved->signalDefs)
                length = std::max(length, signal->bytesNeeded());
        }
    }
    if (const QString problem = checkLength(length); !problem.isEmpty())
        return rejected(problem);
    const int definedLength = length;
    if (frame.fd && !isoTp)
        length = Can::fdPaddedLength(length);
    payload.initialData = QByteArray(length, '\0');
    for (const CanSignalDef *signal : resolved->signalDefs) {
        if (signal->valueType != CanSignalDef::ValueType::Ascii && signal->fits(definedLength))
            signal->putRawBits(payload.initialData, signal->initialBits());
    }
    payload.signalMask = QByteArray(length, '\0');
    frame.data = QByteArray(length, '\0');
    for (const auto &[name, value] : *assignments) {
        const CanSignalDef *signal = nullptr;
        for (const CanSignalDef *candidate : resolved->signalDefs)
            signal = candidate->name == name ? candidate : signal;
        if (!signal)
            return rejected(QCoreApplication::translate("fhmi", "报文 %1 没有信号 %2").arg(payload.targetName, name));
        if (!signal->fits(definedLength)) {
            return rejected(QCoreApplication::translate("fhmi", "信号 %1 超出报文 %2 的 %3 字节")
                                .arg(name, payload.targetName).arg(definedLength));
        }
        QByteArray data(length, '\0');
        QByteArray written(length, '\0');
        if (!signal->encode(value, data, written, error))
            return std::nullopt;
        for (int i = signal->start / 8; i < signal->bytesNeeded(); ++i) {
            const quint8 mask = quint8(written.at(i));
            const quint8 bits = quint8(data.at(i));
            const quint8 existing = quint8(frame.data.at(i));
            if ((existing ^ bits) & mask & quint8(payload.signalMask.at(i))) {
                return rejected(QCoreApplication::translate("fhmi", "报文 %1 的信号 %2 与同帧其他赋值在重叠位上冲突")
                                    .arg(payload.targetName, name));
            }
            frame.data[i] = char((existing & ~mask) | bits);
            payload.signalMask[i] = char(quint8(payload.signalMask.at(i)) | mask);
        }
    }
    return payload;
}

QStringList CanSignalSet::messageNames() const
{
    QStringList out;
    if (m_dbc) {
        for (const CanMessageDef &message : m_dbc->messages) {
            out << message.name;
        }
    }
    return out;
}

QStringList CanSignalSet::signalKeys() const
{
    QStringList out;
    QSet<QString> seen;
    const auto add = [&](const QString &key) {
        if (!seen.contains(key)) {
            seen.insert(key);
            out << key;
        }
    };
    if (m_dbc) {
        for (const CanMessageDef &message : m_dbc->messages) {
            for (const CanSignalDef &signal : message.signalDefs) {
                add(message.name + QLatin1Char('.') + signal.name);
                add(signal.name);
                if (!signal.valueDescriptions.isEmpty()) {
                    add(message.name + QLatin1Char('.') + signal.name + QLatin1String(".text"));
                    add(signal.name + QLatin1String(".text"));
                }
            }
        }
    }
    for (const CanId &id : m_inlineOrder) {
        for (const CanSignalDef &signal : m_inline.value(id.key())) {
            add(inlineSignalKey(id, signal.name));
            add(signal.name);
        }
    }
    return out;
}

bool CanSignalSet::definesSignal(const CanId &frameId, const QString &key) const
{
    const CanId id = definitionId(frameId);
    if (m_dbc) {
        if (const auto *message = m_dbc->findExact(id)) {
            for (const auto &signal : message->signalDefs) {
                if (key == signal.name || key == message->name + QLatin1Char('.') + signal.name)
                    return true;
            }
        }
    }
    const auto inlineSignals = m_inline.constFind(id.key());
    return inlineSignals != m_inline.constEnd() &&
           std::any_of(inlineSignals->cbegin(), inlineSignals->cend(),
                       [&](const CanSignalDef &signal) {
                           return signal.name == key || inlineSignalKey(id, signal.name) == key;
                       });
}

int CanSignalSet::signalBitWidth(const QString &key) const
{
    int matchedBits = 0;
    const auto consider = [&](const CanSignalDef &signal) -> bool {
        if (signal.valueType != CanSignalDef::ValueType::Integer || signal.factor != 1.0 || signal.offset != 0.0 ||
            signal.length <= 1) {
            return false;
        }
        if (matchedBits != 0 && matchedBits != signal.length)
            return false;
        matchedBits = signal.length;
        return true;
    };
    if (m_dbc) {
        for (const CanMessageDef &message : m_dbc->messages) {
            for (const CanSignalDef &signal : message.signalDefs) {
                if (key == signal.name || key == message.name + QLatin1Char('.') + signal.name) {
                    if (!consider(signal))
                        return 0;
                }
            }
        }
    }
    for (const CanId &id : m_inlineOrder) {
        for (const CanSignalDef &signal : m_inline.value(id.key())) {
            if (key == signal.name || key == inlineSignalKey(id, signal.name)) {
                if (!consider(signal))
                    return 0;
            }
        }
    }
    return matchedBits;
}

QStringList CanSignalSet::warnings() const
{
    return m_dbc ? m_dbc->warnings : QStringList();
}

} // namespace fhmi
