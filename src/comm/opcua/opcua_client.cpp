#include "comm/opcua/opcua_client.h"

#include "comm/opcua/opcua_pki.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include "open62541.h"

#include <mbedtls/aes.h>
#include <mbedtls/sha256.h>
#include <mbedtls/sha512.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QMetaObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QPointer>
#include <QtCore/QQueue>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimeZone>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtCore/QWaitCondition>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace fhmi {
namespace {

constexpr const char *kClientApplicationUri = "urn:fluenthmi:client";
constexpr const char *kPolicyUriNone = "http://opcfoundation.org/UA/SecurityPolicy#None";
constexpr const char *kPolicyUriBasic256Sha256 = "http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256";

// Warm up mbedTLS lazy static CPUID/table probes once on the calling thread before worker threads run.
void ensureMbedTlsInitialized()
{
    static std::once_flag s_once;
    std::call_once(s_once, [] {
        mbedtls_aes_context aes;
        mbedtls_aes_init(&aes);
        const unsigned char key[32] = {};
        unsigned char in[16] = {};
        unsigned char out[16] = {};
        if (mbedtls_aes_setkey_enc(&aes, key, 256) == 0)
            mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, in, out);
        mbedtls_aes_free(&aes);

        unsigned char digest32[32] = {};
        unsigned char digest64[64] = {};
        mbedtls_sha256(in, sizeof(in), digest32, 0);
        mbedtls_sha512(in, sizeof(in), digest64, 0);
    });
}

UA_StatusCode rejectEncryptedPrivateKey(UA_ClientConfig * /*cc*/, UA_ByteString * /*password*/)
{
    return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
}

struct CapturedServerCert
{
    QByteArray der;
    UA_StatusCode lastStatus = UA_STATUSCODE_GOOD;
};

struct CertVerifyWrapper
{
    UA_CertificateVerification inner{};
    std::shared_ptr<CapturedServerCert> captured;
};

UA_StatusCode wrappedVerifyCertificate(const UA_CertificateVerification *cv, const UA_ByteString *certificate)
{
    auto *w = static_cast<CertVerifyWrapper *>(cv ? cv->context : nullptr);
    if (!w)
        return UA_STATUSCODE_BADINTERNALERROR;
    const UA_StatusCode rc =
        w->inner.verifyCertificate ? w->inner.verifyCertificate(&w->inner, certificate) : UA_STATUSCODE_BADINTERNALERROR;
    if (rc != UA_STATUSCODE_GOOD && w->captured && certificate && certificate->data && certificate->length > 0) {
        w->captured->der =
            QByteArray(reinterpret_cast<const char *>(certificate->data), static_cast<qsizetype>(certificate->length));
        w->captured->lastStatus = rc;
    }
    return rc;
}

UA_StatusCode wrappedVerifyApplicationURI(const UA_CertificateVerification *cv, const UA_ByteString *certificate,
                                          const UA_String *applicationURI)
{
    auto *w = static_cast<CertVerifyWrapper *>(cv ? cv->context : nullptr);
    if (!w || !w->inner.verifyApplicationURI)
        return UA_STATUSCODE_GOOD;
    return w->inner.verifyApplicationURI(&w->inner, certificate, applicationURI);
}

UA_StatusCode wrappedGetExpirationDate(UA_DateTime *expiryDateTime, UA_ByteString *certificate)
{
    // Delegate is not needed by open62541 client handshake when inner is preserved on wrapper,
    // but we copy inner.getExpirationDate directly onto cc.certificateVerification below.
    Q_UNUSED(expiryDateTime);
    Q_UNUSED(certificate);
    return UA_STATUSCODE_BADNOTIMPLEMENTED;
}

void wrappedClearCertVerify(UA_CertificateVerification *cv)
{
    if (!cv || !cv->context)
        return;
    auto *w = static_cast<CertVerifyWrapper *>(cv->context);
    if (w->inner.clear)
        w->inner.clear(&w->inner);
    delete w;
    cv->context = nullptr;
}

void silentUaLog(void * /*logContext*/, UA_LogLevel /*level*/, UA_LogCategory /*category*/,
                 const char * /*msg*/, va_list /*args*/)
{
}

void clearSilentLogger(UA_Logger *logger) { UA_free(logger); }

UA_Logger *createSilentLogger()
{
    auto *logger = static_cast<UA_Logger *>(UA_calloc(1, sizeof(UA_Logger)));
    if (logger) {
        logger->log = &silentUaLog;
        logger->context = nullptr;
        logger->clear = &clearSilentLogger;
    }
    return logger;
}

UA_String uaStringView(const QByteArray &bytes)
{
    UA_String out;
    out.length = static_cast<size_t>(bytes.size());
    out.data = reinterpret_cast<UA_Byte *>(const_cast<char *>(bytes.constData()));
    return out;
}

QString uaStringToQString(const UA_String &str)
{
    if (!str.data || str.length == 0)
        return {};
    return QString::fromUtf8(reinterpret_cast<const char *>(str.data), static_cast<qsizetype>(str.length));
}

QString statusText(UA_StatusCode code)
{
    return QStringLiteral("%1 (0x%2)")
        .arg(QString::fromLatin1(UA_StatusCode_name(code)))
        .arg(static_cast<quint32>(code), 8, 16, QLatin1Char('0'));
}

UA_NodeId toUaNodeId(const OpcUa::NodeId &id)
{
    UA_NodeId out;
    UA_NodeId_init(&out);
    out.namespaceIndex = id.ns;
    switch (id.idType) {
    case OpcUa::NodeId::IdType::Numeric:
        out.identifierType = UA_NODEIDTYPE_NUMERIC;
        out.identifier.numeric = id.numericId;
        break;
    case OpcUa::NodeId::IdType::String: {
        const QByteArray utf8 = id.stringId.toUtf8();
        out.identifierType = UA_NODEIDTYPE_STRING;
        if (UA_ByteString_allocBuffer(&out.identifier.string, static_cast<size_t>(utf8.size())) ==
                UA_STATUSCODE_GOOD &&
            out.identifier.string.data && !utf8.isEmpty()) {
            std::memcpy(out.identifier.string.data, utf8.constData(), static_cast<size_t>(utf8.size()));
        }
        break;
    }
    case OpcUa::NodeId::IdType::Guid:
        out.identifierType = UA_NODEIDTYPE_GUID;
        out.identifier.guid.data1 = id.guidId.data1;
        out.identifier.guid.data2 = id.guidId.data2;
        out.identifier.guid.data3 = id.guidId.data3;
        std::memcpy(out.identifier.guid.data4, id.guidId.data4, 8);
        break;
    case OpcUa::NodeId::IdType::ByteString:
        out.identifierType = UA_NODEIDTYPE_BYTESTRING;
        if (UA_ByteString_allocBuffer(&out.identifier.byteString, static_cast<size_t>(id.byteStringId.size())) ==
                UA_STATUSCODE_GOOD &&
            out.identifier.byteString.data && !id.byteStringId.isEmpty()) {
            std::memcpy(out.identifier.byteString.data, id.byteStringId.constData(),
                        static_cast<size_t>(id.byteStringId.size()));
        }
        break;
    }
    return out;
}

QString uaNodeIdToCanonical(const UA_NodeId &id)
{
    switch (id.identifierType) {
    case UA_NODEIDTYPE_NUMERIC:
        return QStringLiteral("ns=%1;i=%2").arg(id.namespaceIndex).arg(id.identifier.numeric);
    case UA_NODEIDTYPE_STRING:
        return QStringLiteral("ns=%1;s=%2").arg(id.namespaceIndex).arg(uaStringToQString(id.identifier.string));
    case UA_NODEIDTYPE_GUID: {
        const UA_Guid &g = id.identifier.guid;
        const QUuid uuid(g.data1, g.data2, g.data3, g.data4[0], g.data4[1], g.data4[2], g.data4[3], g.data4[4],
                         g.data4[5], g.data4[6], g.data4[7]);
        return QStringLiteral("ns=%1;g=%2").arg(id.namespaceIndex).arg(uuid.toString(QUuid::WithoutBraces));
    }
    case UA_NODEIDTYPE_BYTESTRING: {
        const UA_ByteString &bs = id.identifier.byteString;
        const QByteArray raw = (bs.data && bs.length > 0)
                                   ? QByteArray(reinterpret_cast<const char *>(bs.data),
                                                static_cast<qsizetype>(bs.length))
                                   : QByteArray();
        return QStringLiteral("ns=%1;b=%2").arg(id.namespaceIndex).arg(QString::fromLatin1(raw.toBase64()));
    }
    default:
        break;
    }
    UA_String printed = UA_STRING_NULL;
    UA_NodeId_print(&id, &printed);
    const QString text = uaStringToQString(printed);
    UA_String_clear(&printed);
    return text;
}

QDateTime uaDateTimeToUtc(UA_DateTime dt)
{
    if (dt == 0)
        return {};
    const qint64 unixMs =
        (static_cast<qint64>(dt) - static_cast<qint64>(UA_DATETIME_UNIX_EPOCH)) / static_cast<qint64>(UA_DATETIME_MSEC);
    const QDateTime parsed = QDateTime::fromMSecsSinceEpoch(unixMs, QTimeZone::utc());
    return (parsed.isValid() && parsed.date().year() >= 1970) ? parsed : QDateTime();
}

QString uaDataTypeNodeIdToName(const UA_NodeId &dtId)
{
    if (dtId.namespaceIndex == 0 && dtId.identifierType == UA_NODEIDTYPE_NUMERIC) {
        switch (dtId.identifier.numeric) {
        case UA_NS0ID_BOOLEAN: return QStringLiteral("Boolean");
        case UA_NS0ID_SBYTE: return QStringLiteral("SByte");
        case UA_NS0ID_BYTE: return QStringLiteral("Byte");
        case UA_NS0ID_INT16: return QStringLiteral("Int16");
        case UA_NS0ID_UINT16: return QStringLiteral("UInt16");
        case UA_NS0ID_INT32: return QStringLiteral("Int32");
        case UA_NS0ID_UINT32: return QStringLiteral("UInt32");
        case UA_NS0ID_INT64: return QStringLiteral("Int64");
        case UA_NS0ID_UINT64: return QStringLiteral("UInt64");
        case UA_NS0ID_FLOAT: return QStringLiteral("Float");
        case UA_NS0ID_DOUBLE: return QStringLiteral("Double");
        case UA_NS0ID_STRING: return QStringLiteral("String");
        case UA_NS0ID_DATETIME: return QStringLiteral("DateTime");
        case UA_NS0ID_GUID: return QStringLiteral("Guid");
        case UA_NS0ID_BYTESTRING: return QStringLiteral("ByteString");
        case UA_NS0ID_NODEID: return QStringLiteral("NodeId");
        case UA_NS0ID_STATUSCODE: return QStringLiteral("StatusCode");
        case UA_NS0ID_QUALIFIEDNAME: return QStringLiteral("QualifiedName");
        case UA_NS0ID_LOCALIZEDTEXT: return QStringLiteral("LocalizedText");
        default: break;
        }
    }
    return uaNodeIdToCanonical(dtId);
}

QString uaNodeClassToString(UA_NodeClass nodeClass)
{
    switch (nodeClass) {
    case UA_NODECLASS_OBJECT: return QStringLiteral("Object");
    case UA_NODECLASS_VARIABLE: return QStringLiteral("Variable");
    case UA_NODECLASS_METHOD: return QStringLiteral("Method");
    case UA_NODECLASS_OBJECTTYPE: return QStringLiteral("ObjectType");
    case UA_NODECLASS_VARIABLETYPE: return QStringLiteral("VariableType");
    case UA_NODECLASS_REFERENCETYPE: return QStringLiteral("ReferenceType");
    case UA_NODECLASS_DATATYPE: return QStringLiteral("DataType");
    case UA_NODECLASS_VIEW: return QStringLiteral("View");
    default: return QStringLiteral("Unspecified");
    }
}

bool isWritableScalarDataType(const QString &typeName)
{
    return typeName != QLatin1String("Auto") && OpcUa::dataTypes().contains(typeName);
}

QString inferWriteTypeFromVariant(const QVariant &value)
{
    switch (value.typeId()) {
    case QMetaType::Bool: return QStringLiteral("Boolean");
    case QMetaType::SChar: return QStringLiteral("SByte");
    case QMetaType::UChar: return QStringLiteral("Byte");
    case QMetaType::Short: return QStringLiteral("Int16");
    case QMetaType::UShort: return QStringLiteral("UInt16");
    case QMetaType::Int:
    case QMetaType::Long: return QStringLiteral("Int32");
    case QMetaType::UInt:
    case QMetaType::ULong: return QStringLiteral("UInt32");
    case QMetaType::LongLong: return QStringLiteral("Int64");
    case QMetaType::ULongLong: return QStringLiteral("UInt64");
    case QMetaType::Float: return QStringLiteral("Float");
    case QMetaType::Double: return QStringLiteral("Double");
    default: return QStringLiteral("String");
    }
}

struct DecodedVariant
{
    QVariant value;
    QString dataType;
};

DecodedVariant decodeUaVariant(const UA_Variant *variant)
{
    DecodedVariant out;
    if (!variant || !variant->type || !variant->data)
        return out;

    if (!UA_Variant_isScalar(variant)) {
        out.dataType = uaDataTypeNodeIdToName(variant->type->typeId);
        if (variant->arrayLength > 0) {
            out.value = QStringLiteral("[%1 %2]").arg(static_cast<qulonglong>(variant->arrayLength)).arg(out.dataType);
        }
        return out;
    }

    const UA_DataType *t = variant->type;
    if (t == &UA_TYPES[UA_TYPES_BOOLEAN]) {
        out.dataType = QStringLiteral("Boolean");
        out.value = QVariant(static_cast<bool>(*static_cast<const UA_Boolean *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_SBYTE]) {
        out.dataType = QStringLiteral("SByte");
        out.value = QVariant::fromValue(static_cast<qint64>(*static_cast<const UA_SByte *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_BYTE]) {
        out.dataType = QStringLiteral("Byte");
        out.value = QVariant::fromValue(static_cast<quint64>(*static_cast<const UA_Byte *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_INT16]) {
        out.dataType = QStringLiteral("Int16");
        out.value = QVariant::fromValue(static_cast<qint64>(*static_cast<const UA_Int16 *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_UINT16]) {
        out.dataType = QStringLiteral("UInt16");
        out.value = QVariant::fromValue(static_cast<quint64>(*static_cast<const UA_UInt16 *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_INT32]) {
        out.dataType = QStringLiteral("Int32");
        out.value = QVariant::fromValue(static_cast<qint64>(*static_cast<const UA_Int32 *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_UINT32]) {
        out.dataType = QStringLiteral("UInt32");
        out.value = QVariant::fromValue(static_cast<quint64>(*static_cast<const UA_UInt32 *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_INT64]) {
        out.dataType = QStringLiteral("Int64");
        out.value = QVariant::fromValue(static_cast<qint64>(*static_cast<const UA_Int64 *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_UINT64]) {
        out.dataType = QStringLiteral("UInt64");
        out.value = QVariant::fromValue(static_cast<quint64>(*static_cast<const UA_UInt64 *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_FLOAT]) {
        out.dataType = QStringLiteral("Float");
        out.value = QVariant(static_cast<double>(*static_cast<const UA_Float *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_DOUBLE]) {
        out.dataType = QStringLiteral("Double");
        out.value = QVariant(static_cast<double>(*static_cast<const UA_Double *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_STRING]) {
        out.dataType = QStringLiteral("String");
        out.value = QVariant(uaStringToQString(*static_cast<const UA_String *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_DATETIME]) {
        out.dataType = QStringLiteral("DateTime");
        const UA_DateTime dt = *static_cast<const UA_DateTime *>(variant->data);
        const QDateTime utc = uaDateTimeToUtc(dt);
        out.value = utc.isValid() ? QVariant(utc.toString(Qt::ISODateWithMs)) : QVariant(QString());
    } else if (t == &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]) {
        out.dataType = QStringLiteral("LocalizedText");
        const auto *lt = static_cast<const UA_LocalizedText *>(variant->data);
        out.value = QVariant(uaStringToQString(lt->text));
    } else if (t == &UA_TYPES[UA_TYPES_QUALIFIEDNAME]) {
        out.dataType = QStringLiteral("QualifiedName");
        const auto *qn = static_cast<const UA_QualifiedName *>(variant->data);
        out.value = QVariant(uaStringToQString(qn->name));
    } else if (t == &UA_TYPES[UA_TYPES_STATUSCODE]) {
        out.dataType = QStringLiteral("StatusCode");
        out.value = QVariant::fromValue(static_cast<quint32>(*static_cast<const UA_StatusCode *>(variant->data)));
    } else if (t == &UA_TYPES[UA_TYPES_GUID]) {
        out.dataType = QStringLiteral("Guid");
        const auto *g = static_cast<const UA_Guid *>(variant->data);
        const QUuid uuid(g->data1, g->data2, g->data3, g->data4[0], g->data4[1], g->data4[2], g->data4[3], g->data4[4],
                         g->data4[5], g->data4[6], g->data4[7]);
        out.value = QVariant(uuid.toString(QUuid::WithoutBraces));
    } else if (t == &UA_TYPES[UA_TYPES_BYTESTRING]) {
        out.dataType = QStringLiteral("ByteString");
        const auto *bs = static_cast<const UA_ByteString *>(variant->data);
        const QByteArray raw = (bs->data && bs->length > 0)
                                   ? QByteArray(reinterpret_cast<const char *>(bs->data),
                                                static_cast<qsizetype>(bs->length))
                                   : QByteArray();
        out.value = QVariant(QString::fromLatin1(raw.toHex()));
    } else if (t == &UA_TYPES[UA_TYPES_NODEID]) {
        out.dataType = QStringLiteral("NodeId");
        out.value = QVariant(uaNodeIdToCanonical(*static_cast<const UA_NodeId *>(variant->data)));
    } else {
        out.dataType = uaDataTypeNodeIdToName(t->typeId);
    }
    return out;
}

bool encodeUaVariant(const QVariant &rawValue, const QString &targetType, UA_Variant *outVariant, QString *error)
{
    UA_Variant_init(outVariant);
    QVariant parsed;
    if (!OpcUa::parseValueForType(rawValue, targetType, &parsed, error))
        return false;

    UA_StatusCode rc = UA_STATUSCODE_BADINVALIDARGUMENT;
    if (targetType == QLatin1String("Boolean")) {
        const UA_Boolean v = parsed.toBool() ? UA_TRUE : UA_FALSE;
        rc = UA_Variant_setScalarCopy(outVariant, &v, &UA_TYPES[UA_TYPES_BOOLEAN]);
    } else if (targetType == QLatin1String("SByte")) {
        const UA_SByte v = static_cast<UA_SByte>(parsed.toInt());
        rc = UA_Variant_setScalarCopy(outVariant, &v, &UA_TYPES[UA_TYPES_SBYTE]);
    } else if (targetType == QLatin1String("Byte")) {
        const UA_Byte v = static_cast<UA_Byte>(parsed.toUInt());
        rc = UA_Variant_setScalarCopy(outVariant, &v, &UA_TYPES[UA_TYPES_BYTE]);
    } else if (targetType == QLatin1String("Int16")) {
        const UA_Int16 v = static_cast<UA_Int16>(parsed.toInt());
        rc = UA_Variant_setScalarCopy(outVariant, &v, &UA_TYPES[UA_TYPES_INT16]);
    } else if (targetType == QLatin1String("UInt16")) {
        const UA_UInt16 v = static_cast<UA_UInt16>(parsed.toUInt());
        rc = UA_Variant_setScalarCopy(outVariant, &v, &UA_TYPES[UA_TYPES_UINT16]);
    } else if (targetType == QLatin1String("Int32")) {
        const UA_Int32 v = static_cast<UA_Int32>(parsed.toInt());
        rc = UA_Variant_setScalarCopy(outVariant, &v, &UA_TYPES[UA_TYPES_INT32]);
    } else if (targetType == QLatin1String("UInt32")) {
        const UA_UInt32 v = static_cast<UA_UInt32>(parsed.toUInt());
        rc = UA_Variant_setScalarCopy(outVariant, &v, &UA_TYPES[UA_TYPES_UINT32]);
    } else if (targetType == QLatin1String("Int64")) {
        const UA_Int64 v = static_cast<UA_Int64>(parsed.toLongLong());
        rc = UA_Variant_setScalarCopy(outVariant, &v, &UA_TYPES[UA_TYPES_INT64]);
    } else if (targetType == QLatin1String("UInt64")) {
        const UA_UInt64 v = static_cast<UA_UInt64>(parsed.toULongLong());
        rc = UA_Variant_setScalarCopy(outVariant, &v, &UA_TYPES[UA_TYPES_UINT64]);
    } else if (targetType == QLatin1String("Float")) {
        const UA_Float v = parsed.toFloat();
        rc = UA_Variant_setScalarCopy(outVariant, &v, &UA_TYPES[UA_TYPES_FLOAT]);
    } else if (targetType == QLatin1String("Double")) {
        const UA_Double v = parsed.toDouble();
        rc = UA_Variant_setScalarCopy(outVariant, &v, &UA_TYPES[UA_TYPES_DOUBLE]);
    } else if (targetType == QLatin1String("String")) {
        const QByteArray utf8 = parsed.toString().toUtf8();
        const UA_String s = uaStringView(utf8);
        rc = UA_Variant_setScalarCopy(outVariant, &s, &UA_TYPES[UA_TYPES_STRING]);
    } else {
        if (error)
            *error = QCoreApplication::translate("fhmi", "不支持写入的 OPC UA 数据类型：%1").arg(targetType);
        return false;
    }

    if (rc != UA_STATUSCODE_GOOD) {
        UA_Variant_clear(outVariant);
        if (error)
            *error = QCoreApplication::translate("fhmi", "编码 OPC UA 写入值失败：%1").arg(statusText(rc));
        return false;
    }
    return true;
}

UA_Client *createConfiguredClient(const OpcUa::Config &cfg, const QString &pkiDir, QString *error,
                                  std::shared_ptr<CapturedServerCert> capturedCert = {})
{
    ensureMbedTlsInitialized();

    UA_ClientConfig cc;
    std::memset(&cc, 0, sizeof(cc));
    cc.logging = createSilentLogger();
    cc.timeout = static_cast<UA_UInt32>(std::clamp(cfg.timeoutMs, 100, 60000));
    cc.privateKeyPasswordCallback = &rejectEncryptedPrivateKey;

    UA_StatusCode rc = UA_STATUSCODE_GOOD;
    if (cfg.securityPolicy == QLatin1String("Basic256Sha256")) {
        QByteArray certDer;
        QByteArray keyDer;
        QString pkiError;
        if (!OpcUaPki::ensureClientCertificate(pkiDir, &certDer, &keyDer, &pkiError,
                                               QString::fromLatin1(kClientApplicationUri))) {
            UA_ClientConfig_clear(&cc);
            if (error)
                *error = pkiError;
            return nullptr;
        }

        const QList<QByteArray> trustedList =
            cfg.trustAnyServerCertificate ? QList<QByteArray>() : OpcUaPki::loadTrustedCertificates(pkiDir);
        std::vector<UA_ByteString> trustViews;
        trustViews.reserve(static_cast<size_t>(trustedList.size()));
        for (const QByteArray &der : trustedList)
            trustViews.push_back(uaStringView(der));

        const UA_ByteString uaCert = uaStringView(certDer);
        const UA_ByteString uaKey = uaStringView(keyDer);
        rc = UA_ClientConfig_setDefaultEncryption(&cc, uaCert, uaKey, trustViews.empty() ? nullptr : trustViews.data(),
                                                  trustViews.size(), nullptr, 0);
        if (rc != UA_STATUSCODE_GOOD) {
            UA_ClientConfig_clear(&cc);
            if (error)
                *error = QCoreApplication::translate("fhmi", "初始化 OPC UA 加密配置失败：%1").arg(statusText(rc));
            return nullptr;
        }

        cc.securityMode = (cfg.securityMode == QLatin1String("Sign")) ? UA_MESSAGESECURITYMODE_SIGN
                                                                      : UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
        UA_String_clear(&cc.securityPolicyUri);
        cc.securityPolicyUri = UA_STRING_ALLOC(kPolicyUriBasic256Sha256);
        if (cfg.trustAnyServerCertificate) {
            UA_CertificateVerification_AcceptAll(&cc.certificateVerification);
        } else if (capturedCert) {
            auto *wrapper = new CertVerifyWrapper;
            wrapper->inner = cc.certificateVerification;
            wrapper->captured = std::move(capturedCert);
            cc.certificateVerification.context = wrapper;
            cc.certificateVerification.verifyCertificate = &wrappedVerifyCertificate;
            cc.certificateVerification.verifyApplicationURI = &wrappedVerifyApplicationURI;
            cc.certificateVerification.clear = &wrappedClearCertVerify;
            if (!cc.certificateVerification.getExpirationDate)
                cc.certificateVerification.getExpirationDate = &wrappedGetExpirationDate;
        }
    } else {
        rc = UA_ClientConfig_setDefault(&cc);
        if (rc != UA_STATUSCODE_GOOD) {
            UA_ClientConfig_clear(&cc);
            if (error)
                *error = QCoreApplication::translate("fhmi", "初始化 OPC UA 客户端配置失败：%1").arg(statusText(rc));
            return nullptr;
        }
        cc.securityMode = UA_MESSAGESECURITYMODE_NONE;
        UA_String_clear(&cc.securityPolicyUri);
        cc.securityPolicyUri = UA_STRING_ALLOC(kPolicyUriNone);
    }

    UA_String_clear(&cc.clientDescription.applicationUri);
    cc.clientDescription.applicationUri = UA_STRING_ALLOC(kClientApplicationUri);
    cc.clientDescription.applicationType = UA_APPLICATIONTYPE_CLIENT;
    UA_LocalizedText_clear(&cc.clientDescription.applicationName);
    cc.clientDescription.applicationName = UA_LOCALIZEDTEXT_ALLOC("en", "FluentHMI Studio");

    UA_Client *client = UA_Client_newWithConfig(&cc);
    if (!client) {
        UA_ClientConfig_clear(&cc);
        if (error)
            *error = QCoreApplication::translate("fhmi", "创建 OPC UA 客户端实例失败");
        return nullptr;
    }
    return client;
}

UA_StatusCode connectClient(UA_Client *client, const OpcUa::Config &cfg)
{
    const QByteArray endpointUtf8 = cfg.endpointUrl.toUtf8();
    if (cfg.authMode == QLatin1String("Username")) {
        const QByteArray userUtf8 = cfg.username.toUtf8();
        const QByteArray passUtf8 = cfg.password.toUtf8();
        return UA_Client_connectUsername(client, endpointUtf8.constData(), userUtf8.constData(), passUtf8.constData());
    }
    return UA_Client_connect(client, endpointUtf8.constData());
}

QByteArray fetchServerCertificateDer(const OpcUa::Config &cfg)
{
    UA_ClientConfig cc;
    std::memset(&cc, 0, sizeof(cc));
    cc.logging = createSilentLogger();
    cc.timeout = static_cast<UA_UInt32>(std::clamp(cfg.timeoutMs, 100, 60000));
    if (UA_ClientConfig_setDefault(&cc) != UA_STATUSCODE_GOOD) {
        UA_ClientConfig_clear(&cc);
        return {};
    }
    UA_String_clear(&cc.clientDescription.applicationUri);
    cc.clientDescription.applicationUri = UA_STRING_ALLOC(kClientApplicationUri);

    UA_Client *probe = UA_Client_newWithConfig(&cc);
    if (!probe) {
        UA_ClientConfig_clear(&cc);
        return {};
    }

    size_t endpointsSize = 0;
    UA_EndpointDescription *endpoints = nullptr;
    const QByteArray endpointUtf8 = cfg.endpointUrl.toUtf8();
    const UA_StatusCode rc = UA_Client_getEndpoints(probe, endpointUtf8.constData(), &endpointsSize, &endpoints);

    QByteArray firstNonEmpty;
    QByteArray matchingPolicyCert;
    if (rc == UA_STATUSCODE_GOOD && endpoints) {
        for (size_t i = 0; i < endpointsSize; ++i) {
            const UA_ByteString &cert = endpoints[i].serverCertificate;
            if (!cert.data || cert.length == 0)
                continue;
            const QByteArray der(reinterpret_cast<const char *>(cert.data), static_cast<qsizetype>(cert.length));
            if (firstNonEmpty.isEmpty())
                firstNonEmpty = der;
            const QString policyUri = uaStringToQString(endpoints[i].securityPolicyUri);
            if (matchingPolicyCert.isEmpty() && cfg.securityPolicy == QLatin1String("Basic256Sha256") &&
                policyUri == QLatin1String(kPolicyUriBasic256Sha256)) {
                matchingPolicyCert = der;
            }
        }
    }
    if (endpoints)
        UA_Array_delete(endpoints, endpointsSize, &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    UA_Client_delete(probe);
    return matchingPolicyCert.isEmpty() ? firstNonEmpty : matchingPolicyCert;
}

bool isSessionLost(UA_Client *client, UA_StatusCode rc)
{
    if (!client)
        return true;
    switch (rc) {
    case UA_STATUSCODE_BADCONNECTIONCLOSED:
    case UA_STATUSCODE_BADSECURECHANNELCLOSED:
    case UA_STATUSCODE_BADSESSIONCLOSED:
    case UA_STATUSCODE_BADSESSIONIDINVALID:
    case UA_STATUSCODE_BADNOTCONNECTED:
    case UA_STATUSCODE_BADSHUTDOWN:
        return true;
    default:
        break;
    }
    UA_SecureChannelState channelState = UA_SECURECHANNELSTATE_CLOSED;
    UA_SessionState sessionState = UA_SESSIONSTATE_CLOSED;
    UA_StatusCode connectStatus = UA_STATUSCODE_GOOD;
    UA_Client_getState(client, &channelState, &sessionState, &connectStatus);
    return channelState != UA_SECURECHANNELSTATE_OPEN || sessionState != UA_SESSIONSTATE_ACTIVATED ||
           connectStatus != UA_STATUSCODE_GOOD;
}

} // namespace

class OpcUaWorker final : public QObject
{
    Q_OBJECT

  public:
    explicit OpcUaWorker(std::shared_ptr<std::atomic<bool>> shutdownFlag)
        : m_shutdownFlag(std::move(shutdownFlag))
    {
        m_clock.start();
        m_timer = new QTimer(this);
        m_timer->setSingleShot(true);
        connect(m_timer, &QTimer::timeout, this, &OpcUaWorker::step);
    }

    ~OpcUaWorker() override { shutdownAll(); }

    void configureSession(const QString &id, const OpcUa::Config &config,
                          std::shared_ptr<std::atomic<quint64>> activeLife)
    {
        removeSession(id);
        auto session = std::make_unique<WorkerSession>();
        session->worker = this;
        session->id = id;
        session->config = config;
        session->activeLife = std::move(activeLife);
        m_sessions.emplace(id, std::move(session));
    }

    void startSession(const QString &id, const OpcUa::Config &config, const QList<OpcUa::Point> &points,
                      quint64 life, const QString &pkiDir)
    {
        const auto it = m_sessions.find(id);
        if (it == m_sessions.end())
            return;
        WorkerSession &session = *it->second;
        disconnectNative(session);
        session.writes.clear();
        session.config = config;
        session.pkiDir = pkiDir;
        session.life = life;
        session.epoch = life << 32;
        session.active = true;
        session.attempted = false;
        session.retryAt = 0;
        session.nextPollAt = 0;
        session.lastLivenessEmitAt = 0;
        setSessionPoints(session, points);
        scheduleNow();
    }

    void stopSession(const QString &id)
    {
        const auto it = m_sessions.find(id);
        if (it == m_sessions.end())
            return;
        WorkerSession &session = *it->second;
        session.active = false;
        session.writes.clear();
        disconnectNative(session);
    }

    void removeSession(const QString &id)
    {
        const auto it = m_sessions.find(id);
        if (it == m_sessions.end())
            return;
        WorkerSession &session = *it->second;
        session.active = false;
        session.writes.clear();
        disconnectNative(session);
        m_sessions.erase(it);
    }

    void updateNeeds(const QString &id, const QList<OpcUa::Point> &points)
    {
        const auto it = m_sessions.find(id);
        if (it == m_sessions.end())
            return;
        WorkerSession &session = *it->second;
        setSessionPoints(session, points);
        if (session.active)
            scheduleNow();
    }

    void enqueueWrite(const QString &id, const OpcUa::Command &command, quint64 life, quint64 epoch)
    {
        const auto it = m_sessions.find(id);
        if (it == m_sessions.end()) {
            emit written(id, life, epoch, false, tr("OPC UA 未连接，写入未发送"));
            return;
        }
        WorkerSession &session = *it->second;
        if (life != session.life || epoch != session.epoch || !session.connected || session.cancelled()) {
            emit written(id, life, epoch, false, tr("OPC UA 未连接，写入未发送"));
            return;
        }
        session.writes.enqueue(PendingWrite{command, life, epoch});
        scheduleNow();
    }

    void nudgeReconnect(const QString &id, const QString &pkiDir)
    {
        const auto it = m_sessions.find(id);
        if (it == m_sessions.end())
            return;
        WorkerSession &session = *it->second;
        if (!pkiDir.isEmpty())
            session.pkiDir = pkiDir;
        if (session.active && !session.connected && !session.cancelled()) {
            session.retryAt = 0;
            session.attempted = false;
            scheduleNow();
        }
    }

    void shutdownAll()
    {
        if (m_timer)
            m_timer->stop();
        for (auto &entry : m_sessions) {
            entry.second->active = false;
            entry.second->writes.clear();
            disconnectNative(*entry.second);
        }
        m_sessions.clear();
    }

  signals:
    void state(const QString &id, quint64 life, quint64 epoch, bool connected, const QString &message,
               bool error = false);
    void sample(const QString &id, quint64 life, const fhmi::OpcUa::Sample &sample);
    void liveness(const QString &id, quint64 life, quint64 epoch, const QStringList &nodeIds);
    void written(const QString &id, quint64 life, quint64 epoch, bool success, const QString &error);
    void readProblem(const QString &id, quint64 life, const QString &message);
    void readTelemetry(const QString &id, quint64 life, const QString &nodeId, int configuredPeriodMs, qint64 rttMs,
                       bool ok, const QString &error);
    void untrustedCert(const QString &id, quint64 life, const QString &thumbprint, const QString &subject,
                       const QByteArray &derBytes);

  private:
    struct WorkerSession;

    struct MonitoredEntry
    {
        WorkerSession *session = nullptr;
        OpcUa::Point point;
        UA_UInt32 monId = 0;
        int effectiveSamplingMs = 0;
        bool lastStatusGood = false;
        bool tombstoned = false;
    };

    struct PendingWrite
    {
        OpcUa::Command command;
        quint64 life = 0;
        quint64 epoch = 0;
    };

    struct WorkerSession
    {
        OpcUaWorker *worker = nullptr;
        QString id;
        OpcUa::Config config;
        QString pkiDir;
        UA_Client *client = nullptr;
        UA_UInt32 subscriptionId = 0;
        bool pollingFallback = false;
        bool destroyingClient = false;
        bool needsDirty = false;
        QHash<QString, OpcUa::Point> desiredPoints;
        std::map<QString, std::unique_ptr<MonitoredEntry>> monitored;
        std::vector<std::unique_ptr<MonitoredEntry>> retiredMonitored;
        QHash<QString, QString> cachedDataTypes;
        QQueue<PendingWrite> writes;
        std::shared_ptr<std::atomic<quint64>> activeLife;
        quint64 life = 0;
        quint64 epoch = 0;
        qint64 retryAt = 0;
        qint64 nextPollAt = 0;
        qint64 lastLivenessEmitAt = 0;
        bool active = false;
        bool connected = false;
        bool attempted = false;

        bool cancelled() const
        {
            return !activeLife || activeLife->load() != life ||
                   (worker && worker->m_shutdownFlag && worker->m_shutdownFlag->load());
        }
    };

    void scheduleNow()
    {
        if (m_timer && (!m_shutdownFlag || !m_shutdownFlag->load()))
            m_timer->start(0);
    }

    void setSessionPoints(WorkerSession &session, const QList<OpcUa::Point> &points)
    {
        // Deduplicate per canonical NodeId: pick the fastest positive samplingMs and prefer explicit non-Auto dataType.
        QHash<QString, OpcUa::Point> next;
        for (const OpcUa::Point &pt : points) {
            const QString key = pt.nodeId.canonical;
            auto it = next.find(key);
            if (it == next.end()) {
                next.insert(key, pt);
            } else {
                if (pt.samplingMs > 0 && (it->samplingMs <= 0 || pt.samplingMs < it->samplingMs))
                    it->samplingMs = pt.samplingMs;
                if ((it->dataType.isEmpty() || it->dataType == QLatin1String("Auto")) && !pt.dataType.isEmpty() &&
                    pt.dataType != QLatin1String("Auto")) {
                    it->dataType = pt.dataType;
                }
            }
        }
        session.desiredPoints = std::move(next);
        session.needsDirty = true;
    }

    void disconnectNative(WorkerSession &session)
    {
        if (session.client) {
            session.destroyingClient = true;
            UA_Client_disconnect(session.client);
            UA_Client_delete(session.client);
            session.client = nullptr;
            session.destroyingClient = false;
        }
        // Clear monitored entries strictly AFTER UA_Client_delete so no open62541 callback can see a dangling pointer.
        session.monitored.clear();
        session.retiredMonitored.clear();
        session.cachedDataTypes.clear();
        session.subscriptionId = 0;
        session.pollingFallback = false;
        session.connected = false;
        session.lastLivenessEmitAt = 0;
    }

    void publishSample(WorkerSession &session, const OpcUa::Point &point, const QVariant &value,
                       const QString &resolvedType, const QString &quality, quint32 statusCode,
                       const QDateTime &timestamp)
    {
        if (session.cancelled())
            return;
        const QString typeName =
            (point.dataType != QLatin1String("Auto") && !point.dataType.isEmpty())
                ? point.dataType
                : (resolvedType.isEmpty() ? QStringLiteral("Auto") : resolvedType);
        const QDateTime ts = timestamp.isValid() ? timestamp : QDateTime::currentDateTimeUtc();
        emit sample(session.id, session.life,
                    OpcUa::Sample{session.id, point.nodeId.canonical, typeName, value, quality, statusCode, ts,
                                  session.epoch});
    }

    bool handleDataValue(WorkerSession &session, const OpcUa::Point &point, const UA_DataValue *dv, qint64 rttMs,
                         int effectivePeriodMs)
    {
        if (session.cancelled() || session.destroyingClient)
            return false;

        const UA_StatusCode st =
            !dv ? UA_STATUSCODE_BADNODATA : (dv->hasStatus ? dv->status : UA_STATUSCODE_GOOD);
        const bool good = UA_StatusCode_isGood(st);

        DecodedVariant decoded;
        if (dv && dv->hasValue)
            decoded = decodeUaVariant(&dv->value);

        if (good && !decoded.dataType.isEmpty() && isWritableScalarDataType(decoded.dataType) &&
            !session.cachedDataTypes.contains(point.nodeId.canonical)) {
            session.cachedDataTypes.insert(point.nodeId.canonical, decoded.dataType);
        }

        // Use local UTC receipt time so constant PLC tags with old sourceTimestamp or clock skew do not
        // prematurely trigger client-side staleAfterMs expiration.
        const QDateTime ts = QDateTime::currentDateTimeUtc();

        publishSample(session, point, good ? decoded.value : QVariant(), decoded.dataType,
                      good ? QStringLiteral("good") : QStringLiteral("bad"), static_cast<quint32>(st), ts);
        emit readTelemetry(session.id, session.life, point.nodeId.canonical, effectivePeriodMs, rttMs, good,
                           good ? QString() : statusText(st));
        return good;
    }

    static void onSubscriptionDeleted(UA_Client * /*client*/, UA_UInt32 subId, void *subContext)
    {
        auto *session = static_cast<WorkerSession *>(subContext);
        if (!session || session->destroyingClient)
            return;
        if (session->subscriptionId == subId) {
            session->subscriptionId = 0;
            for (auto &kv : session->monitored) {
                if (kv.second)
                    kv.second->lastStatusGood = false;
            }
        }
    }

    static void onDataChange(UA_Client * /*client*/, UA_UInt32 /*subId*/, void * /*subContext*/,
                             UA_UInt32 /*monId*/, void *monContext, UA_DataValue *value)
    {
        auto *entry = static_cast<MonitoredEntry *>(monContext);
        if (!entry || entry->tombstoned || !entry->session || !entry->session->worker ||
            entry->session->destroyingClient || entry->session->cancelled()) {
            return;
        }
        // Pass rttMs = -1 for push subscription notifications so CommDiagnostics does not dilute RPC RTT averages.
        entry->lastStatusGood =
            entry->session->worker->handleDataValue(*entry->session, entry->point, value, -1, 0);
    }

    void lost(WorkerSession &session, const QString &reason)
    {
        disconnectNative(session);
        while (!session.writes.isEmpty()) {
            const PendingWrite pw = session.writes.dequeue();
            emit written(session.id, pw.life, pw.epoch, false, tr("OPC UA 连接断开，写入未完成"));
        }
        session.retryAt = m_clock.elapsed() + session.config.reconnectIntervalMs;
        if (session.cancelled())
            return;
        emit state(session.id, session.life, session.epoch, false, tr("OPC UA 连接断开：%1").arg(reason), true);
        for (const OpcUa::Point &pt : std::as_const(session.desiredPoints)) {
            publishSample(session, pt, QVariant(), pt.dataType, QStringLiteral("disconnected"), 0,
                          QDateTime::currentDateTimeUtc());
        }
    }

    void maybeEmitUntrustedCert(WorkerSession &session, UA_StatusCode connectRc,
                                const std::shared_ptr<CapturedServerCert> &captured)
    {
        if (session.config.trustAnyServerCertificate || session.config.securityPolicy == QLatin1String("None"))
            return;

        const UA_StatusCode verifyRc =
            (captured && captured->lastStatus != UA_STATUSCODE_GOOD) ? captured->lastStatus : connectRc;

        if (verifyRc == UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE) {
            emit readProblem(session.id, session.life,
                             tr("OPC UA 服务端证书链不完整，请将颁发者 CA 证书导入 PKI 信任目录"));
            return;
        }

        const bool isUntrusted = verifyRc == UA_STATUSCODE_BADCERTIFICATEUNTRUSTED ||
                                 connectRc == UA_STATUSCODE_BADCERTIFICATEUNTRUSTED ||
                                 connectRc == UA_STATUSCODE_BADSECURITYCHECKSFAILED;
        if (!isUntrusted)
            return;

        // Prefer the exact server DER certificate captured directly from the failed handshake (no unencrypted MITM probe).
        QByteArray der = captured ? captured->der : QByteArray();
        if (der.isEmpty() && connectRc == UA_STATUSCODE_BADCERTIFICATEUNTRUSTED)
            der = fetchServerCertificateDer(session.config);
        if (der.isEmpty() || session.cancelled())
            return;

        const QString thumbprint = OpcUaPki::certificateThumbprintSha256(der);
        if (verifyRc != UA_STATUSCODE_BADCERTIFICATEUNTRUSTED) {
            const QList<QByteArray> trusted = OpcUaPki::loadTrustedCertificates(session.pkiDir);
            for (const QByteArray &item : trusted) {
                if (item == der || OpcUaPki::certificateThumbprintSha256(item) == thumbprint)
                    return;
            }
        }
        const QString subject = OpcUaPki::certificateSubjectSummary(der);
        emit untrustedCert(session.id, session.life, thumbprint, subject, der);
    }

    void connectSession(WorkerSession &session)
    {
        session.attempted = true;
        emit state(session.id, session.life, session.epoch, false, tr("正在连接 OPC UA…"), false);

        auto capturedCert = std::make_shared<CapturedServerCert>();
        QString cfgErr;
        UA_Client *client = createConfiguredClient(session.config, session.pkiDir, &cfgErr, capturedCert);
        if (session.cancelled()) {
            if (client)
                UA_Client_delete(client);
            return;
        }
        if (!client) {
            lost(session, cfgErr);
            return;
        }

        const UA_StatusCode rc = connectClient(client, session.config);
        if (session.cancelled()) {
            UA_Client_disconnect(client);
            UA_Client_delete(client);
            return;
        }
        if (rc != UA_STATUSCODE_GOOD) {
            UA_Client_delete(client);
            maybeEmitUntrustedCert(session, rc, capturedCert);
            lost(session, statusText(rc));
            return;
        }

        // Disable internal silent reconnect after initial handshake so disconnect/reconnect stays under our epoch logic.
        UA_ClientConfig *liveCfg = UA_Client_getConfig(client);
        liveCfg->noReconnect = UA_TRUE;
        liveCfg->noNewSession = UA_TRUE;

        session.client = client;
        session.connected = true;
        ++session.epoch;
        session.needsDirty = true;
        session.nextPollAt = 0;

        // Create subscription (with automatic fallback to batched Read polling if unsupported).
        UA_CreateSubscriptionRequest subReq = UA_CreateSubscriptionRequest_default();
        subReq.requestedPublishingInterval = static_cast<UA_Double>(session.config.publishingIntervalMs);
        subReq.requestedMaxKeepAliveCount = 10;
        subReq.requestedLifetimeCount = 100;

        UA_CreateSubscriptionResponse subResp = UA_Client_Subscriptions_create(
            session.client, subReq, &session, nullptr, &OpcUaWorker::onSubscriptionDeleted);
        const UA_StatusCode subRc = subResp.responseHeader.serviceResult;
        const UA_UInt32 subId = subResp.subscriptionId;
        UA_CreateSubscriptionResponse_clear(&subResp);

        if (session.cancelled()) {
            disconnectNative(session);
            return;
        }

        if (subRc == UA_STATUSCODE_GOOD) {
            session.subscriptionId = subId;
            session.pollingFallback = false;
        } else if (isSessionLost(session.client, subRc)) {
            lost(session, statusText(subRc));
            return;
        } else {
            session.subscriptionId = 0;
            session.pollingFallback = true;
            if (subRc == UA_STATUSCODE_BADSERVICEUNSUPPORTED) {
                emit readProblem(session.id, session.life,
                                 tr("OPC UA 服务器不支持订阅服务，已自动切换为定时批量读取"));
            } else {
                emit readProblem(session.id, session.life,
                                 tr("OPC UA 创建订阅失败（%1），已切换为定时批量读取").arg(statusText(subRc)));
            }
        }

        emit state(session.id, session.life, session.epoch, true, tr("OPC UA 已连接"), false);

        if (!session.pollingFallback) {
            syncMonitoredItems(session);
            if (session.connected && session.client)
                UA_Client_run_iterate(session.client, 10);
        }
    }

    void syncMonitoredItems(WorkerSession &session)
    {
        if (!session.connected || !session.client || session.pollingFallback || session.subscriptionId == 0) {
            session.needsDirty = false;
            return;
        }
        session.needsDirty = false;

        // 1. Delete monitored items that are no longer in desiredPoints.
        QStringList toRemove;
        for (const auto &entry : session.monitored) {
            if (!session.desiredPoints.contains(entry.first))
                toRemove.append(entry.first);
        }
        for (const QString &key : toRemove) {
            const auto it = session.monitored.find(key);
            if (it == session.monitored.end())
                continue;
            const UA_UInt32 monId = it->second->monId;
            if (monId != 0) {
                const UA_StatusCode delRc =
                    UA_Client_MonitoredItems_deleteSingle(session.client, session.subscriptionId, monId);
                if (delRc == UA_STATUSCODE_GOOD || delRc == UA_STATUSCODE_BADMONITOREDITEMIDINVALID) {
                    session.monitored.erase(it);
                } else {
                    // open62541 retains mon->context on non-Good delete errors: tombstone and defer free until UA_Client_delete.
                    it->second->tombstoned = true;
                    session.retiredMonitored.push_back(std::move(it->second));
                    session.monitored.erase(it);
                    if (isSessionLost(session.client, delRc)) {
                        lost(session, statusText(delRc));
                        return;
                    }
                }
            } else {
                session.monitored.erase(it);
            }
        }

        // 2. Create or modify monitored items for desiredPoints.
        for (auto it = session.desiredPoints.constBegin(); it != session.desiredPoints.constEnd(); ++it) {
            const QString &key = it.key();
            const OpcUa::Point &pt = it.value();
            const int samplingMs = pt.samplingMs > 0 ? pt.samplingMs : session.config.samplingIntervalMs;

            if (const auto existingIt = session.monitored.find(key); existingIt != session.monitored.end()) {
                MonitoredEntry &existing = *existingIt->second;
                existing.point = pt;
                if (existing.monId != 0 && existing.effectiveSamplingMs != samplingMs) {
                    UA_ModifyMonitoredItemsRequest modReq;
                    UA_ModifyMonitoredItemsRequest_init(&modReq);
                    modReq.subscriptionId = session.subscriptionId;
                    modReq.timestampsToReturn = UA_TIMESTAMPSTORETURN_BOTH;
                    modReq.itemsToModify = UA_MonitoredItemModifyRequest_new();
                    if (modReq.itemsToModify) {
                        modReq.itemsToModifySize = 1;
                        modReq.itemsToModify[0].monitoredItemId = existing.monId;
                        modReq.itemsToModify[0].requestedParameters.samplingInterval =
                            static_cast<UA_Double>(samplingMs);
                        modReq.itemsToModify[0].requestedParameters.queueSize = 1;
                        modReq.itemsToModify[0].requestedParameters.discardOldest = UA_TRUE;

                        UA_ModifyMonitoredItemsResponse modResp =
                            UA_Client_MonitoredItems_modify(session.client, modReq);
                        UA_ModifyMonitoredItemsRequest_clear(&modReq);

                        const UA_StatusCode serviceRc = modResp.responseHeader.serviceResult;
                        const UA_StatusCode itemRc = (modResp.resultsSize > 0 && modResp.results)
                                                         ? modResp.results[0].statusCode
                                                         : serviceRc;
                        UA_ModifyMonitoredItemsResponse_clear(&modResp);

                        if (session.cancelled())
                            return;
                        if (serviceRc == UA_STATUSCODE_GOOD && UA_StatusCode_isGood(itemRc)) {
                            existing.effectiveSamplingMs = samplingMs;
                        } else {
                            const UA_StatusCode errRc = (serviceRc != UA_STATUSCODE_GOOD) ? serviceRc : itemRc;
                            if (isSessionLost(session.client, errRc)) {
                                lost(session, statusText(errRc));
                                return;
                            }
                            emit readProblem(session.id, session.life,
                                             tr("OPC UA 更新节点 %1 采样周期失败：%2")
                                                 .arg(pt.nodeId.canonical, statusText(errRc)));
                        }
                    } else {
                        UA_ModifyMonitoredItemsRequest_clear(&modReq);
                    }
                }
                continue;
            }

            auto entry = std::make_unique<MonitoredEntry>();
            entry->session = &session;
            entry->point = pt;
            entry->effectiveSamplingMs = samplingMs;

            UA_MonitoredItemCreateRequest monReq = UA_MonitoredItemCreateRequest_default(toUaNodeId(pt.nodeId));
            monReq.requestedParameters.samplingInterval = static_cast<UA_Double>(samplingMs);
            monReq.requestedParameters.queueSize = 1;
            monReq.requestedParameters.discardOldest = UA_TRUE;

            UA_MonitoredItemCreateResult monRes = UA_Client_MonitoredItems_createDataChange(
                session.client, session.subscriptionId, UA_TIMESTAMPSTORETURN_BOTH, monReq, entry.get(),
                &OpcUaWorker::onDataChange, nullptr);
            UA_MonitoredItemCreateRequest_clear(&monReq);

            const UA_StatusCode monRc = monRes.statusCode;
            const UA_UInt32 monId = monRes.monitoredItemId;
            UA_MonitoredItemCreateResult_clear(&monRes);

            // open62541 registers entry.get() into the client subscription iff monRc == UA_STATUSCODE_GOOD.
            // Transfer ownership into session.monitored BEFORE checking session.cancelled() to avoid UAF on teardown!
            if (monRc == UA_STATUSCODE_GOOD) {
                entry->monId = monId;
                session.monitored.emplace(key, std::move(entry));
                if (session.cancelled())
                    return;
            } else {
                if (session.cancelled())
                    return;
                if (isSessionLost(session.client, monRc)) {
                    lost(session, statusText(monRc));
                    return;
                }
                // Record failed item (monId == 0) so we do not tight-loop retry until needs change or reconnect.
                entry->monId = 0;
                session.monitored.emplace(key, std::move(entry));
                const QString err = statusText(monRc);
                emit readProblem(session.id, session.life,
                                 tr("OPC UA 监控节点 %1 失败：%2").arg(pt.nodeId.canonical, err));
                publishSample(session, pt, QVariant(), pt.dataType, QStringLiteral("bad"),
                              static_cast<quint32>(monRc), QDateTime::currentDateTimeUtc());
                emit readTelemetry(session.id, session.life, pt.nodeId.canonical, 0, -1, false, err);
            }
        }
    }

    void pollSession(WorkerSession &session)
    {
        if (!session.connected || !session.client || session.desiredPoints.isEmpty())
            return;

        QList<OpcUa::Point> batchPoints;
        batchPoints.reserve(session.desiredPoints.size());
        for (const OpcUa::Point &pt : std::as_const(session.desiredPoints))
            batchPoints.append(pt);

        UA_ReadRequest req;
        UA_ReadRequest_init(&req);
        req.timestampsToReturn = UA_TIMESTAMPSTORETURN_BOTH;
        req.nodesToReadSize = static_cast<size_t>(batchPoints.size());
        req.nodesToRead =
            static_cast<UA_ReadValueId *>(UA_Array_new(req.nodesToReadSize, &UA_TYPES[UA_TYPES_READVALUEID]));
        if (!req.nodesToRead)
            return;

        for (qsizetype i = 0; i < batchPoints.size(); ++i) {
            req.nodesToRead[i].nodeId = toUaNodeId(batchPoints[i].nodeId);
            req.nodesToRead[i].attributeId = UA_ATTRIBUTEID_VALUE;
        }

        const qint64 t0 = m_clock.elapsed();
        UA_ReadResponse resp = UA_Client_Service_read(session.client, req);
        const qint64 rtt = std::max<qint64>(0, m_clock.elapsed() - t0);
        UA_ReadRequest_clear(&req);

        if (session.cancelled()) {
            UA_ReadResponse_clear(&resp);
            return;
        }

        const UA_StatusCode serviceRc = resp.responseHeader.serviceResult;
        if (serviceRc != UA_STATUSCODE_GOOD) {
            const QString err = statusText(serviceRc);
            UA_ReadResponse_clear(&resp);
            for (const OpcUa::Point &pt : batchPoints) {
                publishSample(session, pt, QVariant(), pt.dataType, QStringLiteral("bad"),
                              static_cast<quint32>(serviceRc), QDateTime::currentDateTimeUtc());
                emit readTelemetry(session.id, session.life, pt.nodeId.canonical,
                                   session.config.publishingIntervalMs, rtt, false, err);
            }
            if (isSessionLost(session.client, serviceRc))
                lost(session, err);
            return;
        }

        const size_t count = std::min(resp.resultsSize, static_cast<size_t>(batchPoints.size()));
        for (size_t i = 0; i < count; ++i) {
            handleDataValue(session, batchPoints[static_cast<qsizetype>(i)], &resp.results[i], rtt,
                            session.config.publishingIntervalMs);
        }
        UA_ReadResponse_clear(&resp);
    }

    void processOneWrite(WorkerSession &session)
    {
        const PendingWrite pw = session.writes.dequeue();
        if (pw.life != session.life || pw.epoch != session.epoch || !session.connected || !session.client ||
            session.cancelled()) {
            emit written(session.id, pw.life, pw.epoch, false, tr("OPC UA 未连接，写入未发送"));
            return;
        }

        const OpcUa::Command &cmd = pw.command;
        const QString writeBlockKey = QStringLiteral("write:") + cmd.point.nodeId.canonical;
        UA_NodeId uaNodeId = toUaNodeId(cmd.point.nodeId);

        QString targetType = cmd.point.dataType;
        if (targetType.isEmpty() || targetType == QLatin1String("Auto")) {
            const auto cached = session.cachedDataTypes.constFind(cmd.point.nodeId.canonical);
            if (cached != session.cachedDataTypes.constEnd()) {
                targetType = cached.value();
            } else {
                UA_NodeId dtNodeId;
                UA_NodeId_init(&dtNodeId);
                const UA_StatusCode dtRc = UA_Client_readDataTypeAttribute(session.client, uaNodeId, &dtNodeId);
                if (dtRc == UA_STATUSCODE_GOOD) {
                    const QString resolved = uaDataTypeNodeIdToName(dtNodeId);
                    if (isWritableScalarDataType(resolved)) {
                        targetType = resolved;
                        session.cachedDataTypes.insert(cmd.point.nodeId.canonical, resolved);
                    }
                }
                UA_NodeId_clear(&dtNodeId);
                if (session.cancelled()) {
                    UA_NodeId_clear(&uaNodeId);
                    return;
                }
                if (dtRc != UA_STATUSCODE_GOOD && isSessionLost(session.client, dtRc)) {
                    UA_NodeId_clear(&uaNodeId);
                    const QString err = statusText(dtRc);
                    emit readTelemetry(session.id, session.life, writeBlockKey, 0, -1, false, err);
                    emit written(session.id, pw.life, pw.epoch, false, tr("OPC UA 写入失败：%1").arg(err));
                    lost(session, err);
                    return;
                }
                // Fallback for subtypes (Duration, custom enums, abstract Number): inspect current Value variant type.
                if (!isWritableScalarDataType(targetType)) {
                    UA_Variant curVal;
                    UA_Variant_init(&curVal);
                    const UA_StatusCode vRc = UA_Client_readValueAttribute(session.client, uaNodeId, &curVal);
                    if (vRc == UA_STATUSCODE_GOOD) {
                        const DecodedVariant dec = decodeUaVariant(&curVal);
                        if (isWritableScalarDataType(dec.dataType)) {
                            targetType = dec.dataType;
                            session.cachedDataTypes.insert(cmd.point.nodeId.canonical, dec.dataType);
                        }
                    }
                    UA_Variant_clear(&curVal);
                    if (session.cancelled()) {
                        UA_NodeId_clear(&uaNodeId);
                        return;
                    }
                }
            }
            if (!isWritableScalarDataType(targetType))
                targetType = inferWriteTypeFromVariant(cmd.value);
        }

        UA_Variant variant;
        UA_Variant_init(&variant);
        QString encodeErr;
        if (!encodeUaVariant(cmd.value, targetType, &variant, &encodeErr)) {
            UA_Variant_clear(&variant);
            UA_NodeId_clear(&uaNodeId);
            emit readTelemetry(session.id, session.life, writeBlockKey, 0, -1, false, encodeErr);
            emit written(session.id, pw.life, pw.epoch, false, encodeErr);
            return;
        }

        const qint64 t0 = m_clock.elapsed();
        const UA_StatusCode rc = UA_Client_writeValueAttribute(session.client, uaNodeId, &variant);
        const qint64 rtt = std::max<qint64>(0, m_clock.elapsed() - t0);
        UA_Variant_clear(&variant);
        UA_NodeId_clear(&uaNodeId);

        if (session.cancelled())
            return;

        const bool ok = UA_StatusCode_isGood(rc);
        const QString err = ok ? QString() : statusText(rc);
        emit readTelemetry(session.id, session.life, writeBlockKey, 0, rtt, ok, err);
        emit written(session.id, pw.life, pw.epoch, ok, ok ? QString() : tr("OPC UA 写入失败：%1").arg(err));
        if (!ok && isSessionLost(session.client, rc))
            lost(session, err);
    }

    void step()
    {
        if (m_shutdownFlag && m_shutdownFlag->load())
            return;

        int connectedCount = 0;
        for (const auto &entry : m_sessions) {
            if (entry.second->active && entry.second->connected && entry.second->client && !entry.second->cancelled())
                ++connectedCount;
        }
        const UA_UInt32 iterateBudgetMs =
            connectedCount <= 1 ? 10U : static_cast<UA_UInt32>(std::max(1, 10 / connectedCount));

        bool hasImmediateWork = false;
        bool hasConnected = false;
        qint64 minReconnectWait = -1;

        for (auto &entry : m_sessions) {
            if (m_shutdownFlag && m_shutdownFlag->load())
                return;
            WorkerSession &session = *entry.second;
            if (!session.active || session.cancelled())
                continue;

            const qint64 now = m_clock.elapsed();
            if (!session.connected) {
                if (session.attempted && !session.config.autoReconnect)
                    continue;
                const qint64 remaining = session.retryAt - now;
                if (remaining > 0) {
                    minReconnectWait =
                        (minReconnectWait < 0) ? remaining : std::min(minReconnectWait, remaining);
                    continue;
                }
                connectSession(session);
                if (!session.active || session.cancelled())
                    continue;
                if (!session.connected) {
                    if (session.config.autoReconnect) {
                        const qint64 rem = std::max<qint64>(1, session.retryAt - m_clock.elapsed());
                        minReconnectWait = (minReconnectWait < 0) ? rem : std::min(minReconnectWait, rem);
                    }
                    continue;
                }
            }

            // Connected session servicing
            if (!session.writes.isEmpty()) {
                processOneWrite(session);
                if (!session.connected || session.cancelled()) {
                    if (session.active && !session.cancelled() && session.config.autoReconnect) {
                        const qint64 rem = std::max<qint64>(1, session.retryAt - m_clock.elapsed());
                        minReconnectWait = (minReconnectWait < 0) ? rem : std::min(minReconnectWait, rem);
                    }
                    continue;
                }
            }

            if (session.needsDirty && !session.pollingFallback) {
                syncMonitoredItems(session);
                if (!session.connected || session.cancelled()) {
                    if (session.active && !session.cancelled() && session.config.autoReconnect) {
                        const qint64 rem = std::max<qint64>(1, session.retryAt - m_clock.elapsed());
                        minReconnectWait = (minReconnectWait < 0) ? rem : std::min(minReconnectWait, rem);
                    }
                    continue;
                }
            }

            if (session.pollingFallback && m_clock.elapsed() >= session.nextPollAt) {
                session.nextPollAt = m_clock.elapsed() + session.config.publishingIntervalMs;
                pollSession(session);
                if (!session.connected || session.cancelled()) {
                    if (session.active && !session.cancelled() && session.config.autoReconnect) {
                        const qint64 rem = std::max<qint64>(1, session.retryAt - m_clock.elapsed());
                        minReconnectWait = (minReconnectWait < 0) ? rem : std::min(minReconnectWait, rem);
                    }
                    continue;
                }
            }

            const UA_StatusCode iterRc = UA_Client_run_iterate(session.client, iterateBudgetMs);
            if (session.cancelled())
                continue;
            if (isSessionLost(session.client, iterRc)) {
                lost(session, statusText(iterRc));
                if (session.active && !session.cancelled() && session.config.autoReconnect) {
                    const qint64 rem = std::max<qint64>(1, session.retryAt - m_clock.elapsed());
                    minReconnectWait = (minReconnectWait < 0) ? rem : std::min(minReconnectWait, rem);
                }
                continue;
            }

            if (session.connected && !session.pollingFallback && session.subscriptionId != 0 &&
                !session.monitored.empty()) {
                const qint64 nowMs = m_clock.elapsed();
                if (session.lastLivenessEmitAt == 0 || nowMs - session.lastLivenessEmitAt >= 100) {
                    QStringList aliveNodes;
                    aliveNodes.reserve(static_cast<qsizetype>(session.monitored.size()));
                    for (const auto &kv : session.monitored) {
                        if (kv.second && !kv.second->tombstoned && kv.second->monId != 0 &&
                            kv.second->lastStatusGood) {
                            aliveNodes.append(kv.first);
                        }
                    }
                    session.lastLivenessEmitAt = nowMs;
                    if (!aliveNodes.isEmpty())
                        emit liveness(session.id, session.life, session.epoch, aliveNodes);
                }
            }

            hasConnected = true;
            if (!session.writes.isEmpty() || (session.needsDirty && !session.pollingFallback))
                hasImmediateWork = true;
        }

        if (m_shutdownFlag && m_shutdownFlag->load())
            return;

        if (hasImmediateWork) {
            m_timer->start(1);
        } else if (hasConnected) {
            int delay = 10;
            if (minReconnectWait >= 0)
                delay = std::min(delay, static_cast<int>(std::max<qint64>(1, minReconnectWait)));
            m_timer->start(delay);
        } else if (minReconnectWait >= 0) {
            m_timer->start(static_cast<int>(std::clamp<qint64>(minReconnectWait, 1, 200)));
        }
    }

    std::shared_ptr<std::atomic<bool>> m_shutdownFlag;
    QTimer *m_timer = nullptr;
    QElapsedTimer m_clock;
    std::map<QString, std::unique_ptr<WorkerSession>> m_sessions;
};

struct OpcUaClient::Impl
{
    struct Session
    {
        OpcUa::Config config;
        QList<OpcUa::Point> points;
        bool pointsInitialized = false;
        int pendingWrites = 0;
        std::shared_ptr<std::atomic<quint64>> activeLife = std::make_shared<std::atomic<quint64>>(0);
        std::shared_ptr<std::atomic<bool>> shutdownFlag = std::make_shared<std::atomic<bool>>(false);
        QThread *workerThread = nullptr;
        OpcUaWorker *worker = nullptr;
        quint64 life = 0;
        quint64 epoch = 0;
        bool connected = false;

        void stopWorker()
        {
            shutdownFlag->store(true);
            activeLife->store(0);
            if (worker && workerThread && workerThread->isRunning()) {
                OpcUaWorker *w = worker;
                QThread *t = workerThread;
                QMetaObject::invokeMethod(
                    w,
                    [w, t] {
                        w->shutdownAll();
                        t->quit();
                    },
                    Qt::QueuedConnection);
                workerThread->wait();
            }
            delete worker;
            worker = nullptr;
            delete workerThread;
            workerThread = nullptr;
        }

        ~Session() { stopWorker(); }
    };

    QString pkiDirOverride;
    std::map<QString, std::unique_ptr<Session>> sessions;
    quint64 nextLife = 0;
    bool stopped = false;

    void stopAllWorkers(QObject *owner)
    {
        if (stopped)
            return;
        stopped = true;
        // First mark all sessions cancelled so concurrent workers wind down in parallel.
        for (auto &entry : sessions) {
            entry.second->shutdownFlag->store(true);
            entry.second->activeLife->store(0);
            if (entry.second->worker && owner)
                entry.second->worker->disconnect(owner);
        }
        sessions.clear();
    }

    ~Impl() { stopAllWorkers(nullptr); }
};

OpcUaClient::OpcUaClient(QObject *parent) : QObject(parent), d(std::make_unique<Impl>())
{
    ensureMbedTlsInitialized();
    qRegisterMetaType<OpcUa::Sample>();
    qRegisterMetaType<OpcUa::BrowseNode>();
    qRegisterMetaType<OpcUaClient::ReadTelemetry>();

    if (qApp) {
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { d->stopAllWorkers(this); });
    }
}

OpcUaClient::~OpcUaClient() { d->stopAllWorkers(this); }

void OpcUaClient::setPkiDirForTest(const QString &dir) { d->pkiDirOverride = dir.trimmed(); }

QString OpcUaClient::pkiDir() const
{
    return d->pkiDirOverride.isEmpty() ? OpcUaPki::defaultPkiDir() : d->pkiDirOverride;
}

void OpcUaClient::configure(const QString &id, const QJsonObject &properties)
{
    if (d->stopped)
        return;
    if (d->sessions.count(id))
        remove(id);

    QString error;
    const auto cfg = OpcUa::config(properties, &error);
    if (!cfg) {
        emit statusChanged(id, false, error);
        emit errorOccurred(id, error);
        return;
    }

    auto session = std::make_unique<Impl::Session>();
    session->config = *cfg;
    session->workerThread = new QThread;
    session->worker = new OpcUaWorker(session->shutdownFlag);
    session->worker->moveToThread(session->workerThread);

    OpcUaWorker *w = session->worker;
    connect(
        w, &OpcUaWorker::state, this,
        [this](const QString &sid, quint64 life, quint64 epoch, bool isConnected, const QString &message,
               bool isError) {
            const auto it = d->sessions.find(sid);
            if (it == d->sessions.end() || life != it->second->life)
                return;
            auto *s = it->second.get();
            if (!isConnected || s->epoch != epoch)
                s->pendingWrites = 0;
            s->epoch = epoch;
            s->connected = isConnected;
            emit statusChanged(sid, isConnected, message);
            emit logMessage(sid + QStringLiteral(": ") + message);
            if (isError)
                emit errorOccurred(sid, message);
        },
        Qt::QueuedConnection);

    connect(
        w, &OpcUaWorker::sample, this,
        [this](const QString &sid, quint64 life, const OpcUa::Sample &sample) {
            const auto it = d->sessions.find(sid);
            if (it != d->sessions.end() && life == it->second->life &&
                sample.sessionGeneration == it->second->epoch) {
                emit sampleReceived(sample);
            }
        },
        Qt::QueuedConnection);

    connect(
        w, &OpcUaWorker::liveness, this,
        [this](const QString &sid, quint64 life, quint64 epoch, const QStringList &nodeIds) {
            const auto it = d->sessions.find(sid);
            if (it != d->sessions.end() && life == it->second->life && epoch == it->second->epoch &&
                it->second->connected && !nodeIds.isEmpty()) {
                emit subscriptionLiveness(sid, nodeIds);
            }
        },
        Qt::QueuedConnection);

    connect(
        w, &OpcUaWorker::written, this,
        [this](const QString &sid, quint64 life, quint64 epoch, bool ok, const QString &errMsg) {
            const auto it = d->sessions.find(sid);
            if (it == d->sessions.end() || life != it->second->life)
                return;
            if (epoch == it->second->epoch && it->second->pendingWrites > 0)
                --it->second->pendingWrites;
            emit writeFinished(sid, ok, errMsg);
        },
        Qt::QueuedConnection);

    connect(
        w, &OpcUaWorker::readProblem, this,
        [this](const QString &sid, quint64 life, const QString &message) {
            const auto it = d->sessions.find(sid);
            if (it != d->sessions.end() && life == it->second->life)
                emit logMessage(sid + QStringLiteral(": ") + message);
        },
        Qt::QueuedConnection);

    connect(
        w, &OpcUaWorker::readTelemetry, this,
        [this](const QString &sid, quint64 life, const QString &nodeId, int period, qint64 rtt, bool ok,
               const QString &errMsg) {
            const auto it = d->sessions.find(sid);
            if (it != d->sessions.end() && life == it->second->life)
                emit readSampled(ReadTelemetry{sid, nodeId, period, rtt, ok, errMsg});
        },
        Qt::QueuedConnection);

    connect(
        w, &OpcUaWorker::untrustedCert, this,
        [this](const QString &sid, quint64 life, const QString &thumbprint, const QString &subject,
               const QByteArray &derBytes) {
            const auto it = d->sessions.find(sid);
            if (it != d->sessions.end() && life == it->second->life)
                emit untrustedCertificate(sid, thumbprint, subject, derBytes);
        },
        Qt::QueuedConnection);

    session->workerThread->start();

    const auto activeLife = session->activeLife;
    d->sessions.emplace(id, std::move(session));

    const OpcUa::Config copyCfg = *cfg;
    QMetaObject::invokeMethod(
        w, [w, id, copyCfg, activeLife] { w->configureSession(id, copyCfg, activeLife); }, Qt::QueuedConnection);

    if (cfg->autoConnect)
        open(id);
}

void OpcUaClient::open(const QString &id)
{
    if (d->stopped)
        return;
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end() || !it->second->worker)
        return;

    auto *s = it->second.get();
    s->life = ++d->nextLife;
    s->activeLife->store(s->life);
    s->connected = false;
    s->pendingWrites = 0;

    OpcUaWorker *w = s->worker;
    const OpcUa::Config cfg = s->config;
    const QList<OpcUa::Point> points = s->points;
    const quint64 life = s->life;
    const QString resolvedPki = pkiDir();
    QMetaObject::invokeMethod(
        w, [w, id, cfg, points, life, resolvedPki] { w->startSession(id, cfg, points, life, resolvedPki); },
        Qt::QueuedConnection);
}

void OpcUaClient::close(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;

    auto *s = it->second.get();
    s->life = ++d->nextLife;
    s->activeLife->store(s->life);
    s->connected = false;
    s->pendingWrites = 0;
    s->epoch = s->life << 32;

    if (!d->stopped && s->worker) {
        OpcUaWorker *w = s->worker;
        QMetaObject::invokeMethod(w, [w, id] { w->stopSession(id); }, Qt::QueuedConnection);
    }

    for (const OpcUa::Point &pt : std::as_const(s->points)) {
        emit sampleReceived(OpcUa::Sample{id, pt.nodeId.canonical, pt.dataType, QVariant(),
                                          QStringLiteral("disconnected"), 0, QDateTime::currentDateTimeUtc(),
                                          s->epoch});
    }
    emit statusChanged(id, false, tr("OPC UA 未连接"));
}

void OpcUaClient::remove(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    it->second->activeLife->store(0);
    if (it->second->worker)
        it->second->worker->disconnect(this);
    d->sessions.erase(it);
}

void OpcUaClient::clear()
{
    while (!d->sessions.empty())
        remove(d->sessions.begin()->first);
}

bool OpcUaClient::connected(const QString &id) const { return sendSession(id) != 0; }

quint64 OpcUaClient::sendSession(const QString &id) const
{
    const auto it = d->sessions.find(id);
    return (it != d->sessions.end() && it->second->connected) ? it->second->epoch : 0;
}

bool OpcUaClient::hasPendingWrites(const QString &id, quint64 session) const
{
    const auto it = d->sessions.find(id);
    return it != d->sessions.end() && it->second->connected && it->second->epoch == session &&
           it->second->pendingWrites > 0;
}

void OpcUaClient::setNeeds(const QList<OpcUa::Need> &needs)
{
    if (d->stopped)
        return;

    for (const auto &entry : d->sessions) {
        QList<OpcUa::Point> points;
        for (const OpcUa::Need &need : needs) {
            if (need.sourceCardId == entry.first)
                points.append(need.point);
        }
        auto *s = entry.second.get();
        if (!s->worker || (s->pointsInitialized && s->points == points))
            continue;
        s->pointsInitialized = true;
        s->points = points;

        OpcUaWorker *w = s->worker;
        const QString id = entry.first;
        QMetaObject::invokeMethod(w, [w, id, points] { w->updateNeeds(id, points); }, Qt::QueuedConnection);
    }
}

bool OpcUaClient::write(const OpcUa::Command &command, QString *error)
{
    if (!command.point.isWritable()) {
        if (error)
            *error = tr("OPC UA 只读节点不支持写入");
        return false;
    }

    const auto it = d->sessions.find(command.targetId);
    if (d->stopped || it == d->sessions.end() || !it->second->worker || !it->second->connected) {
        if (error)
            *error = tr("OPC UA 未连接，写入未发送");
        return false;
    }

    if (command.point.dataType != QLatin1String("Auto") && !command.point.dataType.isEmpty()) {
        QVariant validated;
        if (!OpcUa::parseValueForType(command.value, command.point.dataType, &validated, error))
            return false;
    } else if (!command.value.isValid() || command.value.isNull()) {
        if (error)
            *error = tr("OPC UA 写入值不能为空");
        return false;
    }

    auto *s = it->second.get();
    ++s->pendingWrites;

    OpcUaWorker *w = s->worker;
    const QString targetId = command.targetId;
    const quint64 life = s->life;
    const quint64 epoch = s->epoch;
    QMetaObject::invokeMethod(
        w, [w, targetId, command, life, epoch] { w->enqueueWrite(targetId, command, life, epoch); },
        Qt::QueuedConnection);
    return true;
}

bool OpcUaClient::trustServerCertificate(const QString &id, const QByteArray &derBytes, QString *error)
{
    const QString resolvedPki = pkiDir();
    if (!OpcUaPki::saveTrustedCertificate(resolvedPki, derBytes, error))
        return false;

    const QString thumbprint = OpcUaPki::certificateThumbprintSha256(derBytes);
    emit logMessage(id + QStringLiteral(": ") + tr("已信任 OPC UA 服务器证书（SHA-256: %1）").arg(thumbprint));

    const auto it = d->sessions.find(id);
    if (!d->stopped && it != d->sessions.end() && it->second->worker) {
        OpcUaWorker *w = it->second->worker;
        QMetaObject::invokeMethod(
            w, [w, id, resolvedPki] { w->nudgeReconnect(id, resolvedPki); }, Qt::QueuedConnection);
    }
    return true;
}

namespace {

struct BrowseJob
{
    OpcUa::Config config;
    OpcUa::NodeId parsedParent;
    bool hasExplicitParent = false;
    QString resolvedPkiDir;
    std::function<void(QList<OpcUa::BrowseNode>, QString)> deliver;
};

class OpcUaBrowseRunner final : public QThread
{
  public:
    OpcUaBrowseRunner() = default;
    ~OpcUaBrowseRunner() override { stopAndWait(); }

    void enqueue(BrowseJob job)
    {
        QMutexLocker lock(&m_mutex);
        if (m_stopping)
            return;
        if (!m_started) {
            m_started = true;
            if (QCoreApplication *app = QCoreApplication::instance()) {
                QObject::connect(app, &QCoreApplication::aboutToQuit, app, [this] { stopAndWait(); });
            }
            start();
        }
        m_queue.push_back(std::move(job));
        m_cond.wakeOne();
    }

    void stopAndWait()
    {
        {
            QMutexLocker lock(&m_mutex);
            if (m_stopping)
                return;
            m_stopping = true;
            m_queue.clear();
            m_cond.wakeAll();
        }
        if (isRunning())
            wait();
    }

  protected:
    void run() override
    {
        while (true) {
            BrowseJob job;
            {
                QMutexLocker lock(&m_mutex);
                while (!m_stopping && m_queue.empty())
                    m_cond.wait(&m_mutex);
                if (m_stopping)
                    return;
                job = std::move(m_queue.front());
                m_queue.pop_front();
            }
            executeJob(std::move(job));
        }
    }

  private:
    bool isStopping() const
    {
        QMutexLocker lock(&m_mutex);
        return m_stopping;
    }

    void executeJob(BrowseJob job)
    {
        QList<OpcUa::BrowseNode> nodes;
        QString error;

        if (isStopping())
            return;

        UA_Client *client = createConfiguredClient(job.config, job.resolvedPkiDir, &error);
        if (!client) {
            if (!isStopping())
                job.deliver(std::move(nodes), std::move(error));
            return;
        }

        const UA_StatusCode connRc = connectClient(client, job.config);
        if (connRc != UA_STATUSCODE_GOOD) {
            UA_Client_delete(client);
            error = QCoreApplication::translate("fhmi", "连接 OPC UA 服务器失败：%1").arg(statusText(connRc));
            if (!isStopping())
                job.deliver(std::move(nodes), std::move(error));
            return;
        }

        std::vector<UA_NodeId> discoveredUaIds;
        QSet<QString> seenNodeIds;

        auto appendReferences = [&](const UA_BrowseResult &res) {
            for (size_t i = 0; i < res.referencesSize; ++i) {
                const UA_ReferenceDescription &ref = res.references[i];
                if (ref.nodeId.serverIndex != 0)
                    continue;
                const QString canonical = uaNodeIdToCanonical(ref.nodeId.nodeId);
                if (seenNodeIds.contains(canonical))
                    continue;
                seenNodeIds.insert(canonical);

                OpcUa::BrowseNode bn;
                bn.nodeId = canonical;
                bn.browseName = uaStringToQString(ref.browseName.name);
                bn.displayName = uaStringToQString(ref.displayName.text);
                if (bn.displayName.isEmpty())
                    bn.displayName = bn.browseName;
                bn.nodeClass = uaNodeClassToString(ref.nodeClass);
                nodes.append(bn);

                UA_NodeId copyId;
                UA_NodeId_init(&copyId);
                UA_NodeId_copy(&ref.nodeId.nodeId, &copyId);
                discoveredUaIds.push_back(copyId);
            }
        };

        // 1. Browse parentNodeId (default ObjectsFolder ns=0;i=85).
        UA_BrowseRequest bReq;
        UA_BrowseRequest_init(&bReq);
        bReq.requestedMaxReferencesPerNode = 0;
        bReq.nodesToBrowse = UA_BrowseDescription_new();
        UA_ByteString continuationPoint = UA_BYTESTRING_NULL;
        if (!bReq.nodesToBrowse) {
            error = QCoreApplication::translate("fhmi", "浏览 OPC UA 地址空间失败：内存不足");
        } else {
            bReq.nodesToBrowseSize = 1;
            bReq.nodesToBrowse[0].nodeId =
                job.hasExplicitParent ? toUaNodeId(job.parsedParent) : UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
            bReq.nodesToBrowse[0].browseDirection = UA_BROWSEDIRECTION_FORWARD;
            bReq.nodesToBrowse[0].referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
            bReq.nodesToBrowse[0].includeSubtypes = UA_TRUE;
            bReq.nodesToBrowse[0].nodeClassMask = UA_NODECLASS_OBJECT | UA_NODECLASS_VARIABLE | UA_NODECLASS_VIEW;
            bReq.nodesToBrowse[0].resultMask = UA_BROWSERESULTMASK_ALL;

            UA_BrowseResponse bResp = UA_Client_Service_browse(client, bReq);
            UA_BrowseRequest_clear(&bReq);

            if (bResp.responseHeader.serviceResult != UA_STATUSCODE_GOOD) {
                error = QCoreApplication::translate("fhmi", "浏览 OPC UA 地址空间失败：%1")
                            .arg(statusText(bResp.responseHeader.serviceResult));
            } else if (bResp.resultsSize > 0) {
                const UA_BrowseResult &firstRes = bResp.results[0];
                if (!UA_StatusCode_isGood(firstRes.statusCode)) {
                    error = QCoreApplication::translate("fhmi", "浏览 OPC UA 节点失败：%1")
                                .arg(statusText(firstRes.statusCode));
                } else {
                    appendReferences(firstRes);
                    if (firstRes.continuationPoint.length > 0)
                        UA_ByteString_copy(&firstRes.continuationPoint, &continuationPoint);
                }
            }
            UA_BrowseResponse_clear(&bResp);
        }

        // 2. Follow continuationPoint via BrowseNext, propagating errors cleanly.
        constexpr int kMaxContinuationPages = 128;
        int page = 0;
        while (error.isEmpty() && !isStopping() && continuationPoint.length > 0 && page < kMaxContinuationPages) {
            ++page;
            UA_BrowseNextRequest bnReq;
            UA_BrowseNextRequest_init(&bnReq);
            bnReq.releaseContinuationPoints = UA_FALSE;
            bnReq.continuationPoints = UA_ByteString_new();
            if (!bnReq.continuationPoints) {
                error = QCoreApplication::translate("fhmi", "浏览 OPC UA 地址空间失败：内存不足");
                break;
            }
            bnReq.continuationPointsSize = 1;
            *bnReq.continuationPoints = continuationPoint;
            continuationPoint = UA_BYTESTRING_NULL;

            UA_BrowseNextResponse bnResp = UA_Client_Service_browseNext(client, bnReq);
            UA_BrowseNextRequest_clear(&bnReq);

            if (bnResp.responseHeader.serviceResult != UA_STATUSCODE_GOOD) {
                error = QCoreApplication::translate("fhmi", "分页浏览 OPC UA 节点失败：%1")
                            .arg(statusText(bnResp.responseHeader.serviceResult));
            } else if (bnResp.resultsSize > 0) {
                if (!UA_StatusCode_isGood(bnResp.results[0].statusCode)) {
                    error = QCoreApplication::translate("fhmi", "分页浏览 OPC UA 节点失败：%1")
                                .arg(statusText(bnResp.results[0].statusCode));
                } else {
                    appendReferences(bnResp.results[0]);
                    if (bnResp.results[0].continuationPoint.length > 0)
                        UA_ByteString_copy(&bnResp.results[0].continuationPoint, &continuationPoint);
                }
            }
            UA_BrowseNextResponse_clear(&bnResp);
        }

        // Release any leftover continuation point cleanly on the server.
        if (continuationPoint.length > 0) {
            UA_BrowseNextRequest relReq;
            UA_BrowseNextRequest_init(&relReq);
            relReq.releaseContinuationPoints = UA_TRUE;
            relReq.continuationPoints = UA_ByteString_new();
            if (relReq.continuationPoints) {
                relReq.continuationPointsSize = 1;
                *relReq.continuationPoints = continuationPoint;
                continuationPoint = UA_BYTESTRING_NULL;
                UA_BrowseNextResponse relResp = UA_Client_Service_browseNext(client, relReq);
                UA_BrowseNextResponse_clear(&relResp);
            }
            UA_BrowseNextRequest_clear(&relReq);
            UA_ByteString_clear(&continuationPoint);
        }

        // 3. Chunked batch-read DataType, UserAccessLevel, and Value for Variable nodes (respecting PLC OperationLimits).
        if (error.isEmpty() && !isStopping() && !discoveredUaIds.empty()) {
            std::vector<qsizetype> varIndices;
            varIndices.reserve(discoveredUaIds.size());
            for (qsizetype i = 0; i < nodes.size(); ++i) {
                if (nodes[i].nodeClass == QLatin1String("Variable"))
                    varIndices.push_back(i);
            }

            constexpr size_t kMaxVarsPerRead = 80; // 240 attributes per request
            for (size_t offset = 0; offset < varIndices.size() && !isStopping(); offset += kMaxVarsPerRead) {
                const size_t chunkVars = std::min(kMaxVarsPerRead, varIndices.size() - offset);
                const size_t totalReads = chunkVars * 3;
                UA_ReadRequest rReq;
                UA_ReadRequest_init(&rReq);
                rReq.timestampsToReturn = UA_TIMESTAMPSTORETURN_NEITHER;
                rReq.nodesToRead =
                    static_cast<UA_ReadValueId *>(UA_Array_new(totalReads, &UA_TYPES[UA_TYPES_READVALUEID]));

                if (rReq.nodesToRead) {
                    rReq.nodesToReadSize = totalReads;
                    for (size_t k = 0; k < chunkVars; ++k) {
                        const UA_NodeId &nid = discoveredUaIds[static_cast<size_t>(varIndices[offset + k])];
                        UA_NodeId_copy(&nid, &rReq.nodesToRead[3 * k + 0].nodeId);
                        rReq.nodesToRead[3 * k + 0].attributeId = UA_ATTRIBUTEID_DATATYPE;
                        UA_NodeId_copy(&nid, &rReq.nodesToRead[3 * k + 1].nodeId);
                        rReq.nodesToRead[3 * k + 1].attributeId = UA_ATTRIBUTEID_USERACCESSLEVEL;
                        UA_NodeId_copy(&nid, &rReq.nodesToRead[3 * k + 2].nodeId);
                        rReq.nodesToRead[3 * k + 2].attributeId = UA_ATTRIBUTEID_VALUE;
                    }

                    UA_ReadResponse rResp = UA_Client_Service_read(client, rReq);
                    UA_ReadRequest_clear(&rReq);

                    if (rResp.responseHeader.serviceResult == UA_STATUSCODE_GOOD && rResp.resultsSize == totalReads) {
                        for (size_t k = 0; k < chunkVars; ++k) {
                            OpcUa::BrowseNode &node = nodes[varIndices[offset + k]];
                            const UA_DataValue &dtDv = rResp.results[3 * k + 0];
                            const UA_DataValue &alDv = rResp.results[3 * k + 1];
                            const UA_DataValue &valDv = rResp.results[3 * k + 2];

                            if (dtDv.hasValue && (!dtDv.hasStatus || UA_StatusCode_isGood(dtDv.status)) &&
                                UA_Variant_hasScalarType(&dtDv.value, &UA_TYPES[UA_TYPES_NODEID])) {
                                node.dataType =
                                    uaDataTypeNodeIdToName(*static_cast<const UA_NodeId *>(dtDv.value.data));
                            }
                            if (alDv.hasValue && (!alDv.hasStatus || UA_StatusCode_isGood(alDv.status)) &&
                                UA_Variant_hasScalarType(&alDv.value, &UA_TYPES[UA_TYPES_BYTE])) {
                                const UA_Byte access = *static_cast<const UA_Byte *>(alDv.value.data);
                                node.writable = (access & UA_ACCESSLEVELMASK_WRITE) != 0;
                            }
                            if (valDv.hasValue && (!valDv.hasStatus || UA_StatusCode_isGood(valDv.status))) {
                                const DecodedVariant decoded = decodeUaVariant(&valDv.value);
                                node.value = decoded.value;
                                if (node.dataType.isEmpty())
                                    node.dataType = decoded.dataType;
                            }
                        }
                    }
                    UA_ReadResponse_clear(&rResp);
                } else {
                    UA_ReadRequest_clear(&rReq);
                    break;
                }
            }

            // 4. Chunked child-existence Browse check (respecting PLC OperationLimits).
            constexpr size_t kMaxNodesPerChildBrowse = 100;
            for (size_t offset = 0; offset < discoveredUaIds.size() && !isStopping();
                 offset += kMaxNodesPerChildBrowse) {
                const size_t chunkNodes = std::min(kMaxNodesPerChildBrowse, discoveredUaIds.size() - offset);
                UA_BrowseRequest cReq;
                UA_BrowseRequest_init(&cReq);
                cReq.requestedMaxReferencesPerNode = 1;
                cReq.nodesToBrowse = static_cast<UA_BrowseDescription *>(
                    UA_Array_new(chunkNodes, &UA_TYPES[UA_TYPES_BROWSEDESCRIPTION]));

                if (cReq.nodesToBrowse) {
                    cReq.nodesToBrowseSize = chunkNodes;
                    for (size_t i = 0; i < chunkNodes; ++i) {
                        UA_NodeId_copy(&discoveredUaIds[offset + i], &cReq.nodesToBrowse[i].nodeId);
                        cReq.nodesToBrowse[i].browseDirection = UA_BROWSEDIRECTION_FORWARD;
                        cReq.nodesToBrowse[i].referenceTypeId =
                            UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
                        cReq.nodesToBrowse[i].includeSubtypes = UA_TRUE;
                        cReq.nodesToBrowse[i].nodeClassMask =
                            UA_NODECLASS_OBJECT | UA_NODECLASS_VARIABLE | UA_NODECLASS_VIEW;
                        cReq.nodesToBrowse[i].resultMask = UA_BROWSERESULTMASK_NONE;
                    }

                    UA_BrowseResponse cResp = UA_Client_Service_browse(client, cReq);
                    UA_BrowseRequest_clear(&cReq);

                    std::vector<UA_ByteString> cpsToRelease;
                    if (cResp.responseHeader.serviceResult == UA_STATUSCODE_GOOD) {
                        const size_t n = std::min(cResp.resultsSize, chunkNodes);
                        for (size_t i = 0; i < n; ++i) {
                            nodes[static_cast<qsizetype>(offset + i)].hasChildren =
                                (cResp.results[i].referencesSize > 0);
                            if (cResp.results[i].continuationPoint.length > 0) {
                                UA_ByteString cpCopy = UA_BYTESTRING_NULL;
                                if (UA_ByteString_copy(&cResp.results[i].continuationPoint, &cpCopy) ==
                                    UA_STATUSCODE_GOOD) {
                                    cpsToRelease.push_back(cpCopy);
                                }
                            }
                        }
                    }
                    UA_BrowseResponse_clear(&cResp);

                    if (!cpsToRelease.empty()) {
                        UA_BrowseNextRequest relReq;
                        UA_BrowseNextRequest_init(&relReq);
                        relReq.releaseContinuationPoints = UA_TRUE;
                        relReq.continuationPoints = static_cast<UA_ByteString *>(
                            UA_Array_new(cpsToRelease.size(), &UA_TYPES[UA_TYPES_BYTESTRING]));
                        if (relReq.continuationPoints) {
                            relReq.continuationPointsSize = cpsToRelease.size();
                            for (size_t i = 0; i < cpsToRelease.size(); ++i)
                                relReq.continuationPoints[i] = cpsToRelease[i];
                            UA_BrowseNextResponse relResp = UA_Client_Service_browseNext(client, relReq);
                            UA_BrowseNextResponse_clear(&relResp);
                            UA_BrowseNextRequest_clear(&relReq);
                        } else {
                            for (UA_ByteString &cp : cpsToRelease)
                                UA_ByteString_clear(&cp);
                            UA_BrowseNextRequest_clear(&relReq);
                        }
                    }
                } else {
                    UA_BrowseRequest_clear(&cReq);
                    break;
                }
            }
        }

        for (UA_NodeId &nid : discoveredUaIds)
            UA_NodeId_clear(&nid);
        discoveredUaIds.clear();

        UA_Client_disconnect(client);
        UA_Client_delete(client);

        if (!isStopping())
            job.deliver(std::move(nodes), std::move(error));
    }

    mutable QMutex m_mutex;
    QWaitCondition m_cond;
    std::deque<BrowseJob> m_queue;
    bool m_started = false;
    bool m_stopping = false;
};

OpcUaBrowseRunner &sharedBrowseRunner()
{
    static OpcUaBrowseRunner s_runner;
    return s_runner;
}

} // namespace

void OpcUaClient::browseEndpointAsync(
    const OpcUa::Config &config, const QString &parentNodeId, QObject *context,
    std::function<void(QList<OpcUa::BrowseNode> nodes, QString error)> callback, const QString &pkiDir)
{
    if (!callback)
        return;

    ensureMbedTlsInitialized();

    const QPointer<QObject> guard(context);
    const bool hasContext = (context != nullptr);

    // Post back to QCoreApplication::instance() (guaranteed alive on the GUI/main thread) and ONLY
    // dereference QPointer<QObject> guard on the main thread, avoiding cross-thread QPointer UAF.
    auto deliver = [guard, hasContext, cb = std::move(callback)](QList<OpcUa::BrowseNode> nodes,
                                                                 QString error) mutable {
        if (!cb)
            return;
        if (!hasContext) {
            cb(std::move(nodes), std::move(error));
            return;
        }
        QCoreApplication *app = QCoreApplication::instance();
        if (!app)
            return;
        QMetaObject::invokeMethod(
            app,
            [guard, cb = std::move(cb), nodes = std::move(nodes), error = std::move(error)]() mutable {
                if (guard && cb)
                    cb(std::move(nodes), std::move(error));
            },
            Qt::QueuedConnection);
    };

    const QString trimmedParent = parentNodeId.trimmed();
    OpcUa::NodeId parsedParent;
    const bool hasExplicitParent = !trimmedParent.isEmpty();
    if (hasExplicitParent) {
        QString parseErr;
        if (!OpcUa::parseNodeId(trimmedParent, &parsedParent, &parseErr)) {
            deliver(QList<OpcUa::BrowseNode>(), parseErr);
            return;
        }
    }

    const QString resolvedPkiDir = pkiDir.trimmed().isEmpty() ? OpcUaPki::defaultPkiDir() : pkiDir.trimmed();
    sharedBrowseRunner().enqueue(BrowseJob{config, parsedParent, hasExplicitParent, resolvedPkiDir, std::move(deliver)});
}

} // namespace fhmi

#include "opcua_client.moc"
