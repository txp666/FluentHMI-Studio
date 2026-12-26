#include "core/opcua.h"

#include "core/binding.h"
#include "core/project.h"
#include "core/project_logic.h"
#include "core/widget_meta.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QLocale>
#include <QtCore/QSet>
#include <QtCore/QUrl>

#include <cmath>
#include <limits>

namespace fhmi::OpcUa {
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

bool bindsOpcUa(const QJsonObject &widget, const WidgetMeta *meta)
{
    return meta && !meta->bindProperty().isEmpty() &&
           widgetReadsStoredBinding(*meta, widget.value(QStringLiteral("properties")).toObject()) &&
           widget.value(QStringLiteral("binding")).toObject().value(QStringLiteral("parseMode")).toString() ==
               ParseMode::OpcUa;
}

bool sendsOpcUa(const QJsonObject &props, const WidgetMeta *meta)
{
    return meta && meta->prop(QStringLiteral("commandMode")) && widgetSendsCommands(meta->typeName, props) &&
           props.value(QStringLiteral("commandMode")).toString() == ParseMode::OpcUa;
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
    constexpr double kMaxExactDoubleInt = 9007199254740992.0; // 2^53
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
    constexpr double kMaxExactDoubleInt = 9007199254740992.0; // 2^53
    if (ok && std::isfinite(d) && std::trunc(d) == d && d >= 0.0 && d <= kMaxExactDoubleInt) {
        const quint64 v = static_cast<quint64>(d);
        if (v <= hi) {
            *out = v;
            return true;
        }
    }
    return false;
}

} // namespace

QStringList dataTypes()
{
    return {QStringLiteral("Auto"),   QStringLiteral("Boolean"), QStringLiteral("SByte"),
            QStringLiteral("Byte"),   QStringLiteral("Int16"),   QStringLiteral("UInt16"),
            QStringLiteral("Int32"),  QStringLiteral("UInt32"),  QStringLiteral("Int64"),
            QStringLiteral("UInt64"), QStringLiteral("Float"),   QStringLiteral("Double"),
            QStringLiteral("String")};
}

QStringList securityPolicies() { return {QStringLiteral("None"), QStringLiteral("Basic256Sha256")}; }

QStringList securityModes()
{
    return {QStringLiteral("None"), QStringLiteral("Sign"), QStringLiteral("SignAndEncrypt")};
}

QStringList authModes() { return {QStringLiteral("Anonymous"), QStringLiteral("Username")}; }

QStringList accessModes() { return {QStringLiteral("RW"), QStringLiteral("R")}; }

int integerBitWidth(QStringView dataType)
{
    if (dataType == u"SByte" || dataType == u"Byte")
        return 8;
    if (dataType == u"Int16" || dataType == u"UInt16")
        return 16;
    if (dataType == u"Int32" || dataType == u"UInt32")
        return 32;
    if (dataType == u"Int64" || dataType == u"UInt64")
        return 64;
    return 0;
}

bool parseNodeId(const QString &raw, NodeId *out, QString *error)
{
    const QString text = raw.trimmed();
    if (text.isEmpty())
        return fail(error, tr("请填写 OPC UA 节点 ID（如 ns=2;s=Motor.Speed 或 i=2258）"));

    auto isStrictAsciiDigits = [](QStringView sv) -> bool {
        if (sv.isEmpty())
            return false;
        for (QChar ch : sv) {
            if (ch < QLatin1Char('0') || ch > QLatin1Char('9'))
                return false;
        }
        return true;
    };

    NodeId parsed;
    QString rest = text;
    if (rest.startsWith(QLatin1String("ns="))) {
        const qsizetype semi = rest.indexOf(QLatin1Char(';'));
        if (semi < 4)
            return fail(error, tr("OPC UA 节点 ID 命名空间格式无效：%1").arg(text));
        const QString nsText = rest.mid(3, semi - 3);
        bool nsOk = false;
        const ulong nsVal = isStrictAsciiDigits(nsText) ? QLocale::c().toULong(nsText, &nsOk) : 0UL;
        if (!nsOk || nsVal > 65535UL)
            return fail(error, tr("OPC UA 命名空间索引须为 0–65535 的整数：%1").arg(text));
        parsed.ns = static_cast<quint16>(nsVal);
        rest = rest.mid(semi + 1);
    }

    if (rest.startsWith(QLatin1String("i="))) {
        const QString numText = rest.mid(2);
        bool ok = false;
        const quint64 val = isStrictAsciiDigits(numText) ? QLocale::c().toULongLong(numText, &ok) : 0ULL;
        if (!ok || val > std::numeric_limits<quint32>::max() || (parsed.ns == 0 && val == 0))
            return fail(error, tr("OPC UA 数值节点 ID 无效：%1").arg(text));
        parsed.idType = NodeId::IdType::Numeric;
        parsed.numericId = static_cast<quint32>(val);
        parsed.canonical = QStringLiteral("ns=%1;i=%2").arg(parsed.ns).arg(parsed.numericId);
    } else if (rest.startsWith(QLatin1String("s="))) {
        const QString ident = rest.mid(2);
        if (ident.isEmpty())
            return fail(error, tr("OPC UA 字符串节点 ID 不能为空：%1").arg(text));
        parsed.idType = NodeId::IdType::String;
        parsed.stringId = ident;
        parsed.canonical = QStringLiteral("ns=%1;s=%2").arg(parsed.ns).arg(ident);
    } else if (rest.startsWith(QLatin1String("g="))) {
        const QString guidText = rest.mid(2).trimmed();
        const QUuid uuid = QUuid::fromString(guidText);
        if (uuid.isNull())
            return fail(error, tr("OPC UA GUID 节点 ID 无效：%1").arg(text));
        parsed.idType = NodeId::IdType::Guid;
        parsed.guidId = uuid;
        parsed.canonical = QStringLiteral("ns=%1;g=%2").arg(parsed.ns).arg(uuid.toString(QUuid::WithoutBraces));
    } else if (rest.startsWith(QLatin1String("b="))) {
        const QByteArray b64 = rest.mid(2).trimmed().toLatin1();
        if (b64.isEmpty())
            return fail(error, tr("OPC UA 字节节点 ID 不能为空：%1").arg(text));
        const auto decoded = QByteArray::fromBase64Encoding(b64, QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded)
            return fail(error, tr("OPC UA 字节节点 ID 不是有效的 Base64：%1").arg(text));
        parsed.idType = NodeId::IdType::ByteString;
        parsed.byteStringId = decoded.decoded;
        parsed.canonical =
            QStringLiteral("ns=%1;b=%2").arg(parsed.ns).arg(QString::fromLatin1(decoded.decoded.toBase64()));
    } else {
        return fail(error, tr("OPC UA 节点 ID 须以 i=、s=、g= 或 b= 开头：%1").arg(text));
    }

    if (out)
        *out = std::move(parsed);
    return true;
}

bool parseValueForType(const QVariant &raw, const QString &dataType, QVariant *out, QString *error)
{
    if (!raw.isValid() || raw.isNull())
        return fail(error, tr("OPC UA 写入值不能为空"));
    const QString type = dataType.isEmpty() ? QStringLiteral("Auto") : dataType;
    if (!dataTypes().contains(type))
        return fail(error, tr("不支持的 OPC UA 数据类型：%1").arg(type));

    if (type == QLatin1String("String")) {
        if (out)
            *out = QVariant(raw.toString());
        return true;
    }
    if (type == QLatin1String("Boolean")) {
        const auto truth = bindingBoolean(raw);
        if (!truth)
            return fail(error, tr("OPC UA 布尔值需要 true/false 或 1/0"));
        if (out)
            *out = QVariant(*truth);
        return true;
    }
    if (type == QLatin1String("SByte")) {
        qint64 v = 0;
        if (!parseSignedInteger(raw, -128, 127, &v))
            return fail(error, tr("OPC UA 写入值超出 SByte 范围 (-128–127)"));
        if (out)
            *out = QVariant::fromValue(static_cast<qint8>(v));
        return true;
    }
    if (type == QLatin1String("Byte")) {
        quint64 v = 0;
        if (!parseUnsignedInteger(raw, 255, &v))
            return fail(error, tr("OPC UA 写入值超出 Byte 范围 (0–255)"));
        if (out)
            *out = QVariant::fromValue(static_cast<quint8>(v));
        return true;
    }
    if (type == QLatin1String("Int16")) {
        qint64 v = 0;
        if (!parseSignedInteger(raw, -32768, 32767, &v))
            return fail(error, tr("OPC UA 写入值超出 Int16 范围 (-32768–32767)"));
        if (out)
            *out = QVariant::fromValue(static_cast<qint16>(v));
        return true;
    }
    if (type == QLatin1String("UInt16")) {
        quint64 v = 0;
        if (!parseUnsignedInteger(raw, 65535, &v))
            return fail(error, tr("OPC UA 写入值超出 UInt16 范围 (0–65535)"));
        if (out)
            *out = QVariant::fromValue(static_cast<quint16>(v));
        return true;
    }
    if (type == QLatin1String("Int32")) {
        qint64 v = 0;
        if (!parseSignedInteger(raw, std::numeric_limits<qint32>::min(), std::numeric_limits<qint32>::max(), &v))
            return fail(error, tr("OPC UA 写入值超出 Int32 范围"));
        if (out)
            *out = QVariant::fromValue(static_cast<qint32>(v));
        return true;
    }
    if (type == QLatin1String("UInt32")) {
        quint64 v = 0;
        if (!parseUnsignedInteger(raw, std::numeric_limits<quint32>::max(), &v))
            return fail(error, tr("OPC UA 写入值超出 UInt32 范围"));
        if (out)
            *out = QVariant::fromValue(static_cast<quint32>(v));
        return true;
    }
    if (type == QLatin1String("Int64")) {
        qint64 v = 0;
        if (!parseSignedInteger(raw, std::numeric_limits<qint64>::min(), std::numeric_limits<qint64>::max(), &v))
            return fail(error, tr("OPC UA 写入值超出 Int64 范围"));
        if (out)
            *out = QVariant::fromValue(v);
        return true;
    }
    if (type == QLatin1String("UInt64")) {
        quint64 v = 0;
        if (!parseUnsignedInteger(raw, std::numeric_limits<quint64>::max(), &v))
            return fail(error, tr("OPC UA 写入值超出 UInt64 范围"));
        if (out)
            *out = QVariant::fromValue(v);
        return true;
    }
    if (type == QLatin1String("Float") || type == QLatin1String("Double")) {
        const auto num = bindingFloat(raw);
        if (!num || !std::isfinite(*num))
            return fail(error, tr("OPC UA 浮点写入值无效"));
        if (type == QLatin1String("Float")) {
            if (std::abs(*num) > static_cast<double>(std::numeric_limits<float>::max()))
                return fail(error, tr("OPC UA 写入值超出 Float 范围"));
            if (out)
                *out = QVariant::fromValue(static_cast<float>(*num));
        } else {
            if (out)
                *out = QVariant(*num);
        }
        return true;
    }

    // Auto: preserve native scalar QVariant types cleanly (exact int64/uint64, bool, double, or string).
    if (raw.typeId() == QMetaType::Bool || raw.typeId() == QMetaType::LongLong ||
        raw.typeId() == QMetaType::ULongLong || raw.typeId() == QMetaType::Int || raw.typeId() == QMetaType::UInt ||
        raw.typeId() == QMetaType::Double || raw.typeId() == QMetaType::Float) {
        if (out)
            *out = raw;
        return true;
    }
    if (out)
        *out = QVariant(raw.toString());
    return true;
}

std::optional<Config> config(const QJsonObject &props, QString *error)
{
    Config out;
    const auto bad = [&](const QString &msg) -> std::optional<Config> {
        fail(error, msg);
        return std::nullopt;
    };

    const auto urlVal = props.value(QStringLiteral("endpointUrl"));
    if (!urlVal.isUndefined() && !urlVal.isString())
        return bad(tr("OPC UA 端点地址必须是文本"));
    out.endpointUrl = urlVal.toString(out.endpointUrl).trimmed();
    const QUrl parsedUrl(out.endpointUrl);
    if (!parsedUrl.isValid() || parsedUrl.scheme().compare(QLatin1String("opc.tcp"), Qt::CaseInsensitive) != 0 ||
        parsedUrl.host().trimmed().isEmpty() || !parsedUrl.userInfo().isEmpty() ||
        parsedUrl.port(4840) < 1 || parsedUrl.port(4840) > 65535)
        return bad(tr("OPC UA 端点地址无效，请使用 opc.tcp://host:port 格式"));

    for (const char *key : {"securityPolicy", "securityMode", "authMode", "username", "password"}) {
        if (props.contains(QLatin1String(key)) && !props.value(QLatin1String(key)).isString())
            return bad(tr("OPC UA 连接参数类型无效"));
    }
    out.securityPolicy = props.value(QStringLiteral("securityPolicy")).toString(out.securityPolicy);
    out.securityMode = props.value(QStringLiteral("securityMode")).toString(out.securityMode);
    out.authMode = props.value(QStringLiteral("authMode")).toString(out.authMode);
    out.username = props.value(QStringLiteral("username")).toString();
    out.password = props.value(QStringLiteral("password")).toString();

    if (!securityPolicies().contains(out.securityPolicy))
        return bad(tr("不支持的 OPC UA 安全策略：%1").arg(out.securityPolicy));
    if (!securityModes().contains(out.securityMode))
        return bad(tr("不支持的 OPC UA 安全模式：%1").arg(out.securityMode));
    if (out.securityPolicy == QLatin1String("None") && out.securityMode != QLatin1String("None"))
        return bad(tr("安全策略为 None 时安全模式必须为 None"));
    if (out.securityPolicy != QLatin1String("None") && out.securityMode == QLatin1String("None"))
        return bad(tr("启用加密策略时请选择 Sign 或 SignAndEncrypt 安全模式"));
    if (!authModes().contains(out.authMode))
        return bad(tr("不支持的 OPC UA 认证方式：%1").arg(out.authMode));

    for (const char *key : {"trustAnyServerCertificate", "autoConnect", "autoReconnect"}) {
        if (props.contains(QLatin1String(key)) && !props.value(QLatin1String(key)).isBool())
            return bad(tr("OPC UA 布尔配置项类型无效"));
    }
    out.trustAnyServerCertificate = props.value(QStringLiteral("trustAnyServerCertificate")).toBool(false);
    out.autoConnect = props.value(QStringLiteral("autoConnect")).toBool(false);
    out.autoReconnect = props.value(QStringLiteral("autoReconnect")).toBool(true);

    if (!integerField(props, "publishingIntervalMs", 250, 20, 60000, &out.publishingIntervalMs) ||
        !integerField(props, "samplingIntervalMs", 250, 0, 60000, &out.samplingIntervalMs) ||
        !integerField(props, "timeoutMs", 3000, 100, 60000, &out.timeoutMs) ||
        !integerField(props, "reconnectIntervalMs", 2000, 200, 60000, &out.reconnectIntervalMs))
        return bad(tr("OPC UA 周期或超时参数超出允许范围"));

    return out;
}

std::optional<Point> point(const QJsonObject &object, QString *error)
{
    Point out;
    const auto nodeVal = object.value(QStringLiteral("nodeId"));
    if (!nodeVal.isString() || !parseNodeId(nodeVal.toString(), &out.nodeId, error)) {
        if (error && error->isEmpty())
            *error = tr("请填写有效的 OPC UA 节点 ID");
        return std::nullopt;
    }

    const auto typeVal = object.value(QStringLiteral("dataType"));
    if (!typeVal.isUndefined() && !typeVal.isString()) {
        fail(error, tr("OPC UA 数据类型必须是文本"));
        return std::nullopt;
    }
    out.dataType = typeVal.toString(QStringLiteral("Auto"));
    if (out.dataType.isEmpty())
        out.dataType = QStringLiteral("Auto");
    if (!dataTypes().contains(out.dataType)) {
        fail(error, tr("不支持的 OPC UA 数据类型：%1").arg(out.dataType));
        return std::nullopt;
    }

    if (!integerField(object, "samplingMs", 0, 0, 60000, &out.samplingMs)) {
        fail(error, tr("OPC UA 采样周期须为 0–60000 毫秒"));
        return std::nullopt;
    }

    const auto accessVal = object.value(QStringLiteral("access"));
    if (!accessVal.isUndefined() && !accessVal.isString()) {
        fail(error, tr("OPC UA 读写权限必须是文本"));
        return std::nullopt;
    }
    out.access = accessVal.toString(QStringLiteral("RW"));
    if (out.access.isEmpty())
        out.access = QStringLiteral("RW");
    if (!accessModes().contains(out.access)) {
        fail(error, tr("OPC UA 读写权限只能为 RW 或 R"));
        return std::nullopt;
    }
    return out;
}

QJsonObject pointJson(const Point &p)
{
    QJsonObject obj{{QStringLiteral("nodeId"), p.nodeId.canonical},
                    {QStringLiteral("dataType"), p.dataType},
                    {QStringLiteral("samplingMs"), p.samplingMs}};
    if (!p.isWritable())
        obj.insert(QStringLiteral("access"), QStringLiteral("R"));
    return obj;
}

QString writeValueProblem(const QJsonObject &properties, const QString &dataType, QStringView widgetType)
{
    const auto command = properties.value(QStringLiteral("opcuaCommand")).toObject();
    QStringList fields;
    if (widgetType == u"PushButton" && properties.value(QStringLiteral("opcuaInputId")).toString().isEmpty())
        fields = {QStringLiteral("value")};
    else if (widgetType == u"ToggleSwitch")
        fields = {QStringLiteral("onValue"), QStringLiteral("offValue")};
    for (const auto &field : fields) {
        const auto value = command.value(field);
        QVariant parsed;
        QString error;
        if (!value.isUndefined() && !parseValueForType(value.toVariant(), dataType, &parsed, &error))
            return error;
    }
    return {};
}

bool usesOpcUa(const QJsonArray &widgets, const QJsonObject &logic)
{
    for (const auto &entry : logic.value(QStringLiteral("points")).toArray()) {
        const auto binding = entry.toObject().value(QStringLiteral("binding")).toObject();
        if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::OpcUa)
            return true;
    }
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const auto *meta = WidgetRegistry::instance().find(type);
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        if (type == QLatin1String("OpcUaConfigCard") || bindsOpcUa(widget, meta) || sendsOpcUa(props, meta))
            return false;
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                if (props.value(QStringLiteral("_curve_%1_parseMode").arg(i)).toString() == ParseMode::OpcUa)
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
            if (widget.value(QStringLiteral("type")).toString() != QLatin1String("OpcUaConfigCard"))
                return true;
            const QString id = widget.value(QStringLiteral("id")).toString();
            if (id.isEmpty() || cards.contains(id))
                return fail(error, tr("OPC UA 连接卡片需要唯一的控件 ID"));
            cards.insert(id);
            return config(widget.value(QStringLiteral("properties")).toObject(), error).has_value();
        }))
        return false;

    const auto checkPoint = [&](const QString &id, const QJsonObject &settings) -> std::optional<Point> {
        if (id.isEmpty() || (!allowExternalReferences && !cards.contains(id))) {
            fail(error, tr("OPC UA 连接引用不存在或不是 OPC UA 卡片：%1").arg(id));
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
        if (bindsOpcUa(widget, meta) &&
            !checkPoint(binding.value(QStringLiteral("sourceCardId")).toString(),
                        binding.value(QStringLiteral("opcua")).toObject()))
            return false;
        if (sendsOpcUa(props, meta) && props.value(OpcUaWritePoint).toString().isEmpty()) {
            const auto command = props.value(QStringLiteral("opcuaCommand")).toObject();
            const auto p = checkPoint(props.value(QStringLiteral("commandTargetId")).toString(), command);
            if (!p)
                return false;
            if (!p->isWritable())
                return fail(error, tr("OPC UA 只读节点不支持写入"));
            if (const auto problem = writeValueProblem(props, p->dataType, type); !problem.isEmpty())
                return fail(error, problem);
        }
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                const auto curve = chartCurveBinding(props, i);
                if (curve.value(QStringLiteral("parseMode")).toString() == ParseMode::OpcUa &&
                    !checkPoint(curve.value(QStringLiteral("sourceCardId")).toString(),
                                curve.value(QStringLiteral("opcua")).toObject()))
                    return false;
            }
        }
        return true;
    });
}

} // namespace fhmi::OpcUa
