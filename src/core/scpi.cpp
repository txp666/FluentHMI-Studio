#include "core/scpi.h"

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

namespace fhmi::Scpi {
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

bool containsControlChars(QStringView text)
{
    for (QChar ch : text) {
        const char16_t u = ch.unicode();
        if (u < 0x20 || u == 0x7F)
            return true;
    }
    return false;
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

bool bindsScpi(const QJsonObject &widget, const WidgetMeta *meta)
{
    return meta && !meta->bindProperty().isEmpty() &&
           widgetReadsStoredBinding(*meta, widget.value(QStringLiteral("properties")).toObject()) &&
           widget.value(QStringLiteral("binding")).toObject().value(QStringLiteral("parseMode")).toString() ==
               ParseMode::Scpi;
}

bool sendsScpi(const QJsonObject &props, const WidgetMeta *meta)
{
    return meta && meta->prop(QStringLiteral("commandMode")) && widgetSendsCommands(meta->typeName, props) &&
           props.value(QStringLiteral("commandMode")).toString() == ParseMode::Scpi;
}

bool isScpiOverload(double value)
{
    return std::isfinite(value) && std::abs(value) >= 9.9e36;
}

} // namespace

QStringList transports() { return {TransportTcpRaw, TransportSerial}; }

QStringList terminators() { return {TerminatorLf, TerminatorCrLf, TerminatorCr}; }

QStringList dataTypes()
{
    return {QStringLiteral("float64"), QStringLiteral("int64"),     QStringLiteral("bool"),
            QStringLiteral("string"),  QStringLiteral("csv_index"), QStringLiteral("ieee488_block")};
}

QStringList blockElements()
{
    return {QStringLiteral("uint8"),      QStringLiteral("int8"),       QStringLiteral("int16_le"),
            QStringLiteral("int16_be"),   QStringLiteral("float32_le"), QStringLiteral("float32_be"),
            QStringLiteral("float64_le")};
}

QStringList blockMetrics()
{
    return {QStringLiteral("peak_to_peak"), QStringLiteral("rms"),   QStringLiteral("mean"), QStringLiteral("min"),
            QStringLiteral("max"),          QStringLiteral("first"), QStringLiteral("count")};
}

QStringList accessModes() { return {QStringLiteral("R"), QStringLiteral("RW"), QStringLiteral("W")}; }

int integerBitWidth(QStringView dataType)
{
    if (dataType == u"int64")
        return 64;
    return 0;
}

QByteArray terminatorBytes(QStringView terminator)
{
    if (terminator == TerminatorCrLf || terminator == u"CRLF" || terminator == u"\\r\\n")
        return QByteArrayLiteral("\r\n");
    if (terminator == TerminatorCr || terminator == u"CR" || terminator == u"\\r")
        return QByteArrayLiteral("\r");
    return QByteArrayLiteral("\n");
}

QString Point::key() const
{
    return sampleAddress() + QLatin1Char('|') + dataType + QLatin1Char('|') + QString::number(periodMs);
}

QString Point::sampleAddress() const
{
    QString base = command;
    if (dataType == QLatin1String("csv_index"))
        base = command + QStringLiteral("#csv:") + QString::number(fieldIndex);
    else if (dataType == QLatin1String("ieee488_block"))
        base = command + QLatin1Char('#') + blockElement + QLatin1Char(':') + blockMetric;
    if (scale != 1.0 || offset != 0.0) {
        const double normOffset = (offset == 0.0) ? 0.0 : offset;
        base += QStringLiteral("|s:") + QString::number(scale, 'g', 15) + QStringLiteral("|o:") +
                QString::number(normOffset, 'g', 15);
    }
    return base;
}

FrameStatus inspectResponse(const QByteArray &buffer, const QString &terminator, ParsedFrame *out, QString *error,
                            bool expectBinaryBlock)
{
    if (out)
        *out = {};
    if (buffer.isEmpty())
        return FrameStatus::Incomplete;

    const QByteArray term = terminatorBytes(terminator);

    if (expectBinaryBlock && buffer.at(0) == '#') {
        if (buffer.size() < 2)
            return FrameStatus::Incomplete;

        const char countDigit = buffer.at(1);
        if (countDigit >= '1' && countDigit <= '9') {
            const int nDigits = countDigit - '0';
            if (buffer.size() < 2 + nDigits)
                return FrameStatus::Incomplete;

            qint64 payloadLen = 0;
            for (int i = 0; i < nDigits; ++i) {
                const char c = buffer.at(2 + i);
                if (c < '0' || c > '9') {
                    fail(error, tr("IEEE 488.2 二进制块长度字段包含非数字字符"));
                    return FrameStatus::Malformed;
                }
                payloadLen = payloadLen * 10 + (c - '0');
                if (payloadLen > MaxBlockBytes) {
                    fail(error, tr("IEEE 488.2 二进制块超过上限（4 MiB）"));
                    return FrameStatus::Malformed;
                }
            }

            const qsizetype dataStart = 2 + nDigits;
            const qsizetype dataEnd = dataStart + qsizetype(payloadLen);
            if (buffer.size() < dataEnd + 1)
                return FrameStatus::Incomplete;

            qsizetype consumed = 0;
            const char tail0 = buffer.at(dataEnd);
            if (term == "\r\n") {
                if (tail0 == '\r') {
                    if (buffer.size() < dataEnd + 2)
                        return FrameStatus::Incomplete;
                    consumed = (buffer.at(dataEnd + 1) == '\n') ? (dataEnd + 2) : (dataEnd + 1);
                } else if (tail0 == '\n') {
                    consumed = dataEnd + 1;
                } else {
                    fail(error, tr("IEEE 488.2 二进制块末尾缺少终止符"));
                    return FrameStatus::Malformed;
                }
            } else if (term == "\r") {
                if (tail0 == '\r') {
                    consumed = (dataEnd + 1 < buffer.size() && buffer.at(dataEnd + 1) == '\n') ? (dataEnd + 2)
                                                                                               : (dataEnd + 1);
                } else if (tail0 == '\n') {
                    consumed = dataEnd + 1;
                } else {
                    fail(error, tr("IEEE 488.2 二进制块末尾缺少终止符"));
                    return FrameStatus::Malformed;
                }
            } else {
                if (tail0 == '\n') {
                    consumed = dataEnd + 1;
                } else if (tail0 == '\r') {
                    if (buffer.size() < dataEnd + 2)
                        return FrameStatus::Incomplete;
                    if (buffer.at(dataEnd + 1) == '\n') {
                        consumed = dataEnd + 2;
                    } else {
                        fail(error, tr("IEEE 488.2 二进制块末尾终止符无效"));
                        return FrameStatus::Malformed;
                    }
                } else {
                    fail(error, tr("IEEE 488.2 二进制块末尾缺少终止符"));
                    return FrameStatus::Malformed;
                }
            }

            if (out) {
                out->isBinaryBlock = true;
                out->payload = buffer.mid(dataStart, qsizetype(payloadLen));
                out->consumedBytes = consumed;
            }
            return FrameStatus::Complete;
        }

        if (countDigit == '0') {
            if (term == "\r") {
                const qsizetype cr = buffer.indexOf('\r', 2);
                if (cr < 0) {
                    if (buffer.size() - 2 > MaxBlockBytes) {
                        fail(error, tr("IEEE 488.2 不定长二进制块超过上限（4 MiB）"));
                        return FrameStatus::Malformed;
                    }
                    return FrameStatus::Incomplete;
                }
                const qsizetype payloadLen = cr - 2;
                if (payloadLen > MaxBlockBytes) {
                    fail(error, tr("IEEE 488.2 不定长二进制块超过上限（4 MiB）"));
                    return FrameStatus::Malformed;
                }
                qsizetype consumed = cr + 1;
                if (consumed < buffer.size() && buffer.at(consumed) == '\n')
                    ++consumed;
                if (out) {
                    out->isBinaryBlock = true;
                    out->payload = buffer.mid(2, payloadLen);
                    out->consumedBytes = consumed;
                }
                return FrameStatus::Complete;
            }

            const qsizetype nl = buffer.indexOf('\n', 2);
            if (nl < 0) {
                if (buffer.size() - 2 > MaxBlockBytes) {
                    fail(error, tr("IEEE 488.2 不定长二进制块超过上限（4 MiB）"));
                    return FrameStatus::Malformed;
                }
                return FrameStatus::Incomplete;
            }
            const qsizetype payloadEnd = (term == "\r\n" && nl > 2 && buffer.at(nl - 1) == '\r') ? (nl - 1) : nl;
            const qsizetype payloadLen = payloadEnd - 2;
            if (payloadLen > MaxBlockBytes) {
                fail(error, tr("IEEE 488.2 不定长二进制块超过上限（4 MiB）"));
                return FrameStatus::Malformed;
            }
            if (out) {
                out->isBinaryBlock = true;
                out->payload = buffer.mid(2, payloadLen);
                out->consumedBytes = nl + 1;
            }
            return FrameStatus::Complete;
        }

        fail(error, tr("IEEE 488.2 二进制块头部格式无效"));
        return FrameStatus::Malformed;
    }

    // Text line response
    const char sep = (term == "\r") ? '\r' : '\n';
    const qsizetype pos = buffer.indexOf(sep);
    if (pos < 0) {
        if (buffer.size() > MaxTextLineBytes) {
            fail(error, tr("SCPI 文本响应长度超过上限（256 KiB）"));
            return FrameStatus::Malformed;
        }
        return FrameStatus::Incomplete;
    }
    if (pos > MaxTextLineBytes) {
        fail(error, tr("SCPI 文本响应长度超过上限（256 KiB）"));
        return FrameStatus::Malformed;
    }

    qsizetype consumed = pos + 1;
    if (term == "\r" && consumed < buffer.size() && buffer.at(consumed) == '\n')
        ++consumed;

    QByteArray line = buffer.left(pos);
    while (line.endsWith('\r'))
        line.chop(1);
    if (out) {
        out->isBinaryBlock = false;
        out->payload = line.trimmed();
        out->consumedBytes = consumed;
    }
    return FrameStatus::Complete;
}

bool decodeResponse(const Point &point, const ParsedFrame &frame, DecodedValue *out, QString *error)
{
    if (out)
        *out = {};
    DecodedValue decoded;

    if (point.dataType == QLatin1String("ieee488_block")) {
        if (!frame.isBinaryBlock)
            return fail(error, tr("仪器返回了文本响应而非 IEEE 488.2 二进制块"));

        int elemSize = 0;
        bool isFloatElem = false;
        if (point.blockElement == QLatin1String("uint8") || point.blockElement == QLatin1String("int8")) {
            elemSize = 1;
        } else if (point.blockElement == QLatin1String("int16_le") || point.blockElement == QLatin1String("int16_be")) {
            elemSize = 2;
        } else if (point.blockElement == QLatin1String("float32_le") ||
                   point.blockElement == QLatin1String("float32_be")) {
            elemSize = 4;
            isFloatElem = true;
        } else if (point.blockElement == QLatin1String("float64_le")) {
            elemSize = 8;
            isFloatElem = true;
        } else {
            return fail(error, tr("不支持的二进制块元素类型：%1").arg(point.blockElement));
        }

        if (frame.payload.size() < elemSize || (frame.payload.size() % elemSize) != 0)
            return fail(error, tr("IEEE 488.2 二进制块字节长度与元素类型不匹配"));

        const qsizetype count = frame.payload.size() / elemSize;
        decoded.waveform.reserve(count);
        double minVal = std::numeric_limits<double>::infinity();
        double maxVal = -std::numeric_limits<double>::infinity();
        double meanVal = 0.0;
        double maxAbs = 0.0;
        const uchar *raw = reinterpret_cast<const uchar *>(frame.payload.constData());

        for (qsizetype i = 0; i < count; ++i) {
            const uchar *ptr = raw + i * elemSize;
            double sample = 0.0;
            if (point.blockElement == QLatin1String("uint8")) {
                sample = double(ptr[0]);
            } else if (point.blockElement == QLatin1String("int8")) {
                sample = double(static_cast<qint8>(ptr[0]));
            } else if (point.blockElement == QLatin1String("int16_le")) {
                sample = double(qFromLittleEndian<qint16>(ptr));
            } else if (point.blockElement == QLatin1String("int16_be")) {
                sample = double(qFromBigEndian<qint16>(ptr));
            } else if (point.blockElement == QLatin1String("float32_le")) {
                const quint32 bits = qFromLittleEndian<quint32>(ptr);
                float f = 0.0f;
                std::memcpy(&f, &bits, sizeof(f));
                sample = double(f);
            } else if (point.blockElement == QLatin1String("float32_be")) {
                const quint32 bits = qFromBigEndian<quint32>(ptr);
                float f = 0.0f;
                std::memcpy(&f, &bits, sizeof(f));
                sample = double(f);
            } else if (point.blockElement == QLatin1String("float64_le")) {
                const quint64 bits = qFromLittleEndian<quint64>(ptr);
                double d = 0.0;
                std::memcpy(&d, &bits, sizeof(d));
                sample = d;
            }
            if (!std::isfinite(sample))
                return fail(error, tr("IEEE 488.2 二进制块包含非有限浮点样本"));
            if (isFloatElem && isScpiOverload(sample)) {
                decoded.overload = true;
                decoded.detail = tr("SCPI 过载/无效值 (9.91E37)");
                decoded.waveform.clear();
                if (out)
                    *out = std::move(decoded);
                return true;
            }
            const double scaled = sample * point.scale + point.offset;
            if (!std::isfinite(scaled))
                return fail(error, tr("IEEE 488.2 二进制块缩放结果溢出"));
            decoded.waveform.append(scaled);
            minVal = std::min(minVal, scaled);
            maxVal = std::max(maxVal, scaled);
            meanVal += (scaled - meanVal) / double(i + 1);
            maxAbs = std::max(maxAbs, std::abs(scaled));
        }

        double metric = 0.0;
        if (point.blockMetric == QLatin1String("peak_to_peak")) {
            metric = maxVal - minVal;
        } else if (point.blockMetric == QLatin1String("rms")) {
            if (maxAbs == 0.0) {
                metric = 0.0;
            } else {
                double sumNormalizedSq = 0.0;
                for (double v : std::as_const(decoded.waveform)) {
                    const double norm = v / maxAbs;
                    sumNormalizedSq += norm * norm;
                }
                metric = maxAbs * std::sqrt(sumNormalizedSq / double(count));
            }
        } else if (point.blockMetric == QLatin1String("mean")) {
            metric = meanVal;
        } else if (point.blockMetric == QLatin1String("min")) {
            metric = minVal;
        } else if (point.blockMetric == QLatin1String("max")) {
            metric = maxVal;
        } else if (point.blockMetric == QLatin1String("first")) {
            metric = decoded.waveform.first();
        } else if (point.blockMetric == QLatin1String("count")) {
            metric = double(count);
        } else {
            return fail(error, tr("不支持的二进制块统计指标：%1").arg(point.blockMetric));
        }

        if (!std::isfinite(metric))
            return fail(error, tr("IEEE 488.2 二进制块统计结果溢出"));

        decoded.value = QVariant(metric);
        if (out)
            *out = std::move(decoded);
        return true;
    }

    const QString text = QString::fromUtf8(frame.payload).trimmed();

    if (point.dataType == QLatin1String("string")) {
        decoded.value = QVariant(text);
        if (out)
            *out = std::move(decoded);
        return true;
    }

    if (point.dataType == QLatin1String("bool")) {
        const QString upper = text.toUpper();
        if (upper == QLatin1String("1") || upper == QLatin1String("ON") || upper == QLatin1String("TRUE")) {
            decoded.value = QVariant(true);
        } else if (upper == QLatin1String("0") || upper == QLatin1String("OFF") || upper == QLatin1String("FALSE")) {
            decoded.value = QVariant(false);
        } else {
            bool ok = false;
            const double num = QLocale::c().toDouble(text, &ok);
            if (!ok || !std::isfinite(num))
                return fail(error, tr("SCPI 布尔响应解析失败：%1").arg(text));
            if (isScpiOverload(num)) {
                decoded.overload = true;
                decoded.detail = tr("SCPI 过载/无效值 (9.91E37)");
            } else {
                decoded.value = QVariant(num != 0.0);
            }
        }
        if (out)
            *out = std::move(decoded);
        return true;
    }

    if (point.dataType == QLatin1String("int64")) {
        bool ok = false;
        const qint64 integer = QLocale::c().toLongLong(text, &ok);
        if (ok) {
            if (point.scale == 1.0 && point.offset == 0.0) {
                decoded.value = QVariant(qlonglong(integer));
            } else {
                const double scaled = double(integer) * point.scale + point.offset;
                if (!std::isfinite(scaled))
                    return fail(error, tr("SCPI 数值缩放结果溢出"));
                decoded.value = QVariant(scaled);
            }
            if (out)
                *out = std::move(decoded);
            return true;
        }
        const double num = QLocale::c().toDouble(text, &ok);
        if (!ok || !std::isfinite(num))
            return fail(error, tr("SCPI 整数响应解析失败：%1").arg(text));
        if (isScpiOverload(num)) {
            decoded.overload = true;
            decoded.detail = tr("SCPI 过载/无效值 (9.91E37)");
        } else if (point.scale == 1.0 && point.offset == 0.0) {
            if (num < -9223372036854775808.0 || num >= 9223372036854775808.0)
                return fail(error, tr("SCPI 整数响应超出 int64 范围：%1").arg(text));
            decoded.value = QVariant(qlonglong(std::llround(num)));
        } else {
            const double scaled = num * point.scale + point.offset;
            if (!std::isfinite(scaled))
                return fail(error, tr("SCPI 数值缩放结果溢出"));
            decoded.value = QVariant(scaled);
        }
        if (out)
            *out = std::move(decoded);
        return true;
    }

    if (point.dataType == QLatin1String("csv_index")) {
        const QStringList parts = text.split(QLatin1Char(','));
        if (point.fieldIndex < 0 || point.fieldIndex >= parts.size())
            return fail(error, tr("SCPI CSV 响应字段索引 %1 超出范围（共 %2 项）")
                                   .arg(point.fieldIndex)
                                   .arg(parts.size()));
        const QString token = parts.at(point.fieldIndex).trimmed();
        bool ok = false;
        const double num = QLocale::c().toDouble(token, &ok);
        if (!ok || !std::isfinite(num))
            return fail(error, tr("SCPI CSV 数值解析失败：%1").arg(token));
        if (isScpiOverload(num)) {
            decoded.overload = true;
            decoded.detail = tr("SCPI 过载/无效值 (9.91E37)");
        } else {
            const double scaled = num * point.scale + point.offset;
            if (!std::isfinite(scaled))
                return fail(error, tr("SCPI CSV 数值缩放结果溢出"));
            decoded.value = QVariant(scaled);
        }
        if (out)
            *out = std::move(decoded);
        return true;
    }

    if (point.dataType == QLatin1String("float64")) {
        bool ok = false;
        const double num = QLocale::c().toDouble(text, &ok);
        if (!ok || !std::isfinite(num))
            return fail(error, tr("SCPI 浮点响应解析失败：%1").arg(text));
        if (isScpiOverload(num)) {
            decoded.overload = true;
            decoded.detail = tr("SCPI 过载/无效值 (9.91E37)");
        } else {
            const double scaled = num * point.scale + point.offset;
            if (!std::isfinite(scaled))
                return fail(error, tr("SCPI 浮点数值缩放结果溢出"));
            decoded.value = QVariant(scaled);
        }
        if (out)
            *out = std::move(decoded);
        return true;
    }

    return fail(error, tr("不支持的 SCPI 数据类型：%1").arg(point.dataType));
}

bool invertNumericWriteScaling(const Point &point, const QVariant &engValue, QVariant *wireValueOut, QString *error)
{
    const bool numericType = (point.dataType == QLatin1String("float64") || point.dataType == QLatin1String("int64") ||
                              point.dataType == QLatin1String("csv_index"));
    if (!numericType || (point.scale == 1.0 && point.offset == 0.0)) {
        if (wireValueOut)
            *wireValueOut = engValue;
        return true;
    }
    if (!std::isfinite(point.scale) || std::abs(point.scale) <= 1e-15 || !std::isfinite(point.offset))
        return fail(error, tr("SCPI 缩放系数或偏移量无效"));

    const auto eng = bindingFloat(engValue);
    if (!eng)
        return fail(error, tr("SCPI 写入值必须为有限数值"));

    const double wireNum = (*eng - point.offset) / point.scale;
    if (!std::isfinite(wireNum))
        return fail(error, tr("SCPI 逆缩放计算结果溢出"));

    if (point.dataType == QLatin1String("int64")) {
        const double roundedD = std::round(wireNum);
        if (!std::isfinite(roundedD) || roundedD < -9223372036854775808.0 || roundedD >= 9223372036854775808.0)
            return fail(error, tr("SCPI 逆缩放结果超出 int64 范围"));
        const qint64 rounded = static_cast<qint64>(std::llround(wireNum));
        if (wireValueOut)
            *wireValueOut = QVariant(qlonglong(rounded));
        return true;
    }

    if (wireValueOut)
        *wireValueOut = QVariant(wireNum);
    return true;
}

bool formatWriteCommand(const QString &writeTemplate, const QVariant &value, QString *out, QString *error)
{
    if (containsControlChars(writeTemplate))
        return fail(error, tr("SCPI 写入命令模板不能包含控制字符或换行符"));
    const QString templ = writeTemplate.trimmed();
    if (templ.isEmpty())
        return fail(error, tr("SCPI 写入命令模板不能为空"));

    QString formattedVal;
    if (value.isValid() && !value.isNull()) {
        if (value.typeId() == QMetaType::Bool) {
            formattedVal = value.toBool() ? QStringLiteral("1") : QStringLiteral("0");
        } else if (value.typeId() == QMetaType::Double || value.typeId() == QMetaType::Float) {
            const double d = value.toDouble();
            if (!std::isfinite(d))
                return fail(error, tr("SCPI 写入数值无效"));
            formattedVal = QLocale::c().toString(d, 'g', 12);
        } else {
            formattedVal = value.toString();
        }
    }

    QString result = templ;
    if (result.contains(QLatin1String("{value}"))) {
        if (formattedVal.isEmpty())
            return fail(error, tr("SCPI 写入值不能为空"));
        if (formattedVal.contains(QLatin1Char(';')))
            return fail(error, tr("SCPI 写入值不能包含分号 ';'"));
        if (containsControlChars(formattedVal))
            return fail(error, tr("SCPI 写入值不能包含控制字符或换行符"));
        result.replace(QLatin1String("{value}"), formattedVal);
    }
    if (containsControlChars(result))
        return fail(error, tr("SCPI 写入命令不能包含控制字符或换行符"));

    if (out)
        *out = result;
    return true;
}

std::optional<Config> config(const QJsonObject &props, QString *error)
{
    Config out;
    const auto bad = [&](const QString &msg) -> std::optional<Config> {
        fail(error, msg);
        return std::nullopt;
    };

    for (const char *key : {"transport", "host", "portName", "parity", "stopBits", "flowControl", "terminator"}) {
        if (props.contains(QLatin1String(key)) && !props.value(QLatin1String(key)).isString())
            return bad(tr("SCPI 连接参数类型无效"));
    }

    out.transport = props.value(QStringLiteral("transport")).toString(out.transport);
    if (!transports().contains(out.transport))
        return bad(tr("不支持的 SCPI 传输方式：%1").arg(out.transport));

    out.host = props.value(QStringLiteral("host")).toString(out.host).trimmed();
    if (out.transport == TransportTcpRaw && !isValidHost(out.host))
        return bad(tr("SCPI 主机地址无效"));

    out.portName = props.value(QStringLiteral("portName")).toString().trimmed();
    out.parity = props.value(QStringLiteral("parity")).toString(out.parity);
    static const QStringList parities{QStringLiteral("None"), QStringLiteral("Even"), QStringLiteral("Odd"),
                                      QStringLiteral("Mark"), QStringLiteral("Space")};
    if (!parities.contains(out.parity))
        return bad(tr("SCPI 串口校验位无效：%1").arg(out.parity));

    out.stopBits = props.value(QStringLiteral("stopBits")).toString(out.stopBits);
    static const QStringList stops{QStringLiteral("1"), QStringLiteral("1.5"), QStringLiteral("2")};
    if (!stops.contains(out.stopBits))
        return bad(tr("SCPI 串口停止位无效：%1").arg(out.stopBits));

    out.flowControl = props.value(QStringLiteral("flowControl")).toString(out.flowControl);
    static const QStringList flows{QStringLiteral("无"), QStringLiteral("RTS/CTS"), QStringLiteral("XON/XOFF"), // i18n: value
                                   QStringLiteral("DTR/DSR")};
    if (!flows.contains(out.flowControl))
        return bad(tr("SCPI 串口流控制无效：%1").arg(out.flowControl));

    out.terminator = props.value(QStringLiteral("terminator")).toString(out.terminator);
    if (!terminators().contains(out.terminator))
        return bad(tr("不支持的 SCPI 终止符：%1").arg(out.terminator));

    if (!integerField(props, "port", 5025, 1, 65535, &out.port) ||
        !integerField(props, "baudRate", 115200, 300, 4000000, &out.baudRate) ||
        !integerField(props, "dataBits", 8, 5, 8, &out.dataBits) ||
        !integerField(props, "periodMs", 500, 10, 60000, &out.periodMs) ||
        !integerField(props, "timeoutMs", 1500, 50, 60000, &out.timeoutMs) ||
        !integerField(props, "reconnectIntervalMs", 2000, 200, 60000, &out.reconnectIntervalMs))
        return bad(tr("SCPI 端口、波特率或周期参数超出允许范围"));

    for (const char *key : {"queryIdnOnConnect", "checkSystErr", "autoConnect", "autoReconnect"}) {
        if (props.contains(QLatin1String(key)) && !props.value(QLatin1String(key)).isBool())
            return bad(tr("SCPI 布尔配置项类型无效"));
    }
    out.queryIdnOnConnect = props.value(QStringLiteral("queryIdnOnConnect")).toBool(true);
    out.checkSystErr = props.value(QStringLiteral("checkSystErr")).toBool(false);
    out.autoConnect = props.value(QStringLiteral("autoConnect")).toBool(false);
    out.autoReconnect = props.value(QStringLiteral("autoReconnect")).toBool(true);
    return out;
}

std::optional<Point> point(const QJsonObject &object, QString *error)
{
    Point out;
    const auto accessVal = object.value(QStringLiteral("access"));
    if (!accessVal.isUndefined() && !accessVal.isString()) {
        fail(error, tr("SCPI 读写权限必须是文本"));
        return std::nullopt;
    }
    out.access = accessVal.toString(QStringLiteral("R"));
    if (out.access.isEmpty())
        out.access = QStringLiteral("R");
    if (!accessModes().contains(out.access)) {
        fail(error, tr("SCPI 读写权限只能为 R、RW 或 W"));
        return std::nullopt;
    }

    const auto cmdVal = object.value(QStringLiteral("command"));
    if (!cmdVal.isUndefined() && !cmdVal.isString()) {
        fail(error, tr("SCPI 查询命令必须是文本"));
        return std::nullopt;
    }
    const QString rawCmd = cmdVal.toString();
    if (containsControlChars(rawCmd)) {
        fail(error, tr("SCPI 命令不能包含控制字符或换行符"));
        return std::nullopt;
    }
    out.command = rawCmd.trimmed();

    const auto writeVal = object.value(QStringLiteral("writeTemplate"));
    if (!writeVal.isUndefined() && !writeVal.isString()) {
        fail(error, tr("SCPI 写入模板必须是文本"));
        return std::nullopt;
    }
    const QString rawWriteTemplate = writeVal.toString();
    if (containsControlChars(rawWriteTemplate)) {
        fail(error, tr("SCPI 写入模板不能包含控制字符或换行符"));
        return std::nullopt;
    }
    out.writeTemplate = rawWriteTemplate.trimmed();

    if (out.command.isEmpty() && out.access == QLatin1String("W"))
        out.command = out.writeTemplate;

    if (out.command.isEmpty()) {
        fail(error, tr("请填写 SCPI 命令（如 MEAS:VOLT:DC?）"));
        return std::nullopt;
    }
    if (out.isReadable() && !out.command.contains(QLatin1Char('?'))) {
        fail(error, tr("SCPI 可读点位的查询命令必须包含 '?'（如 :MEAS:VOLT:DC? 或 *IDN?）"));
        return std::nullopt;
    }

    const auto typeVal = object.value(QStringLiteral("dataType"));
    if (!typeVal.isUndefined() && !typeVal.isString()) {
        fail(error, tr("SCPI 数据类型必须是文本"));
        return std::nullopt;
    }
    out.dataType = typeVal.toString(QStringLiteral("float64"));
    if (out.dataType.isEmpty())
        out.dataType = QStringLiteral("float64");
    if (!dataTypes().contains(out.dataType)) {
        fail(error, tr("不支持的 SCPI 数据类型：%1").arg(out.dataType));
        return std::nullopt;
    }

    if (!integerField(object, "fieldIndex", 0, 0, 63, &out.fieldIndex)) {
        fail(error, tr("SCPI CSV 字段索引须为 0–63 的整数"));
        return std::nullopt;
    }

    const auto elemVal = object.value(QStringLiteral("blockElement"));
    if (!elemVal.isUndefined() && !elemVal.isString()) {
        fail(error, tr("SCPI 二进制块元素类型必须是文本"));
        return std::nullopt;
    }
    out.blockElement = elemVal.toString(QStringLiteral("float32_le"));
    if (out.blockElement.isEmpty())
        out.blockElement = QStringLiteral("float32_le");
    if (!blockElements().contains(out.blockElement)) {
        fail(error, tr("不支持的二进制块元素类型：%1").arg(out.blockElement));
        return std::nullopt;
    }

    const auto metricVal = object.value(QStringLiteral("blockMetric"));
    if (!metricVal.isUndefined() && !metricVal.isString()) {
        fail(error, tr("SCPI 二进制块指标必须是文本"));
        return std::nullopt;
    }
    out.blockMetric = metricVal.toString(QStringLiteral("peak_to_peak"));
    if (out.blockMetric.isEmpty())
        out.blockMetric = QStringLiteral("peak_to_peak");
    if (!blockMetrics().contains(out.blockMetric)) {
        fail(error, tr("不支持的二进制块统计指标：%1").arg(out.blockMetric));
        return std::nullopt;
    }

    const auto scaleVal = object.value(QStringLiteral("scale"));
    if (!scaleVal.isUndefined() && !scaleVal.isNull()) {
        if (!scaleVal.isDouble() || !std::isfinite(scaleVal.toDouble()) || std::abs(scaleVal.toDouble()) <= 1e-15) {
            fail(error, tr("SCPI 缩放系数必须为有限非零数值"));
            return std::nullopt;
        }
        out.scale = scaleVal.toDouble();
    }
    const auto offsetVal = object.value(QStringLiteral("offset"));
    if (!offsetVal.isUndefined() && !offsetVal.isNull()) {
        if (!offsetVal.isDouble() || !std::isfinite(offsetVal.toDouble())) {
            fail(error, tr("SCPI 偏移量必须为有限数值"));
            return std::nullopt;
        }
        out.offset = offsetVal.toDouble();
    }

    if (!integerField(object, "periodMs", 0, 0, 60000, &out.periodMs)) {
        fail(error, tr("SCPI 采集周期须为 0–60000 毫秒"));
        return std::nullopt;
    }

    return out;
}

QJsonObject pointJson(const Point &p)
{
    QJsonObject obj{
        {QStringLiteral("command"), p.command},
        {QStringLiteral("dataType"), p.dataType},
        {QStringLiteral("periodMs"), p.periodMs},
        {QStringLiteral("access"), p.access},
    };
    if (!p.writeTemplate.isEmpty())
        obj.insert(QStringLiteral("writeTemplate"), p.writeTemplate);
    if (p.dataType == QLatin1String("csv_index"))
        obj.insert(QStringLiteral("fieldIndex"), p.fieldIndex);
    if (p.dataType == QLatin1String("ieee488_block")) {
        obj.insert(QStringLiteral("blockElement"), p.blockElement);
        obj.insert(QStringLiteral("blockMetric"), p.blockMetric);
    }
    if (p.scale != 1.0)
        obj.insert(QStringLiteral("scale"), p.scale);
    if (p.offset != 0.0)
        obj.insert(QStringLiteral("offset"), p.offset);
    return obj;
}

QString writeValueProblem(const QJsonObject &properties, const Point &pt, QStringView widgetType)
{
    const auto command = properties.value(QStringLiteral("scpiCommand")).toObject();
    QString templ = pt.writeTemplate.trimmed();
    if (templ.isEmpty()) {
        if (pt.isReadable() || pt.command.contains(QLatin1Char('?')))
            return tr("可读写 SCPI 点位缺少写入命令模板 (writeTemplate)");
        templ = pt.command.trimmed();
    }
    QStringList fields;
    if (widgetType == u"PushButton" && properties.value(QStringLiteral("scpiInputId")).toString().isEmpty())
        fields = {QStringLiteral("value")};
    else if (widgetType == u"ToggleSwitch")
        fields = {QStringLiteral("onValue"), QStringLiteral("offValue")};
    for (const auto &field : fields) {
        const auto value = command.value(field);
        if (value.isUndefined() && !templ.contains(QLatin1String("{value}")))
            continue;
        const QVariant rawVal = value.isUndefined() ? QVariant(QStringLiteral("1")) : value.toVariant();
        QVariant wireVal = rawVal;
        QString formatted;
        QString error;
        if (templ.contains(QLatin1String("{value}")) && !invertNumericWriteScaling(pt, rawVal, &wireVal, &error))
            return error;
        if (!formatWriteCommand(templ, wireVal, &formatted, &error))
            return error;
    }
    return {};
}

bool usesScpi(const QJsonArray &widgets, const QJsonObject &logic)
{
    for (const auto &entry : logic.value(QStringLiteral("points")).toArray()) {
        const auto binding = entry.toObject().value(QStringLiteral("binding")).toObject();
        if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Scpi)
            return true;
    }
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const auto *meta = WidgetRegistry::instance().find(type);
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        if (type == QLatin1String("ScpiConfigCard") || bindsScpi(widget, meta) || sendsScpi(props, meta))
            return false;
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                if (props.value(QStringLiteral("_curve_%1_parseMode").arg(i)).toString() == ParseMode::Scpi)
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
            if (widget.value(QStringLiteral("type")).toString() != QLatin1String("ScpiConfigCard"))
                return true;
            const QString id = widget.value(QStringLiteral("id")).toString();
            if (id.isEmpty() || cards.contains(id))
                return fail(error, tr("SCPI 连接卡片需要唯一的控件 ID"));
            cards.insert(id);
            return config(widget.value(QStringLiteral("properties")).toObject(), error).has_value();
        }))
        return false;

    const auto checkPoint = [&](const QString &id, const QJsonObject &settings) -> std::optional<Point> {
        if (id.isEmpty() || (!allowExternalReferences && !cards.contains(id))) {
            fail(error, tr("SCPI 连接引用不存在或不是 SCPI 卡片：%1").arg(id));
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
        if (bindsScpi(widget, meta)) {
            const auto p = checkPoint(binding.value(QStringLiteral("sourceCardId")).toString(),
                                      binding.value(QStringLiteral("scpi")).toObject());
            if (!p)
                return false;
            if (!p->isReadable())
                return fail(error, tr("SCPI 只写点位不支持读取绑定"));
        }
        if (sendsScpi(props, meta) && props.value(ScpiWritePoint).toString().isEmpty()) {
            QJsonObject command = props.value(QStringLiteral("scpiCommand")).toObject();
            if (!command.contains(QStringLiteral("access")))
                command.insert(QStringLiteral("access"), QStringLiteral("W"));
            const auto p = checkPoint(props.value(QStringLiteral("commandTargetId")).toString(), command);
            if (!p)
                return false;
            if (!p->isWritable())
                return fail(error, tr("SCPI 只读点不支持写入"));
            if (const auto problem = writeValueProblem(props, *p, type); !problem.isEmpty())
                return fail(error, problem);
        }
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                const auto curve = chartCurveBinding(props, i);
                if (curve.value(QStringLiteral("parseMode")).toString() == ParseMode::Scpi) {
                    const auto p = checkPoint(curve.value(QStringLiteral("sourceCardId")).toString(),
                                              curve.value(QStringLiteral("scpi")).toObject());
                    if (!p)
                        return false;
                    if (!p->isReadable())
                        return fail(error, tr("SCPI 只写点位不支持读取绑定"));
                }
            }
        }
        return true;
    });
}

} // namespace fhmi::Scpi
