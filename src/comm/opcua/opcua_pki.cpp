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

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509.h>
#include <mbedtls/x509_crt.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileDevice>
#include <QtCore/QFileInfo>
#include <QtCore/QLockFile>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QUuid>

#ifndef Q_OS_WIN
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <cstring>

namespace fhmi::OpcUaPki {
namespace {

QString tr(const char *source) { return QCoreApplication::translate("fhmi", source); }

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

void silentUaLog(void * /*logContext*/, UA_LogLevel /*level*/, UA_LogCategory /*category*/,
                 const char * /*msg*/, va_list /*args*/)
{
}

UA_String uaStringView(const QByteArray &bytes)
{
    UA_String out;
    out.length = static_cast<size_t>(bytes.size());
    out.data = reinterpret_cast<UA_Byte *>(const_cast<char *>(bytes.constData()));
    return out;
}

UA_QualifiedName makeQualifiedName(UA_UInt16 ns, const char *text)
{
    UA_QualifiedName qn;
    qn.namespaceIndex = ns;
    qn.name.length = std::strlen(text);
    qn.name.data = reinterpret_cast<UA_Byte *>(const_cast<char *>(text));
    return qn;
}

QString resolvePkiDir(const QString &pkiDir)
{
    const QString trimmed = pkiDir.trimmed();
    return trimmed.isEmpty() ? defaultPkiDir() : trimmed;
}

bool readAllNonEmpty(const QString &path, QByteArray *out)
{
    QFile file(path);
    if (!file.exists() || !file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray data = file.readAll();
    if (data.isEmpty())
        return false;
    if (out)
        *out = data;
    return true;
}

bool validateClientKeypair(const QByteArray &certDer, const QByteArray &keyDer)
{
    if (certDer.isEmpty() || keyDer.isEmpty())
        return false;

    mbedtls_x509_crt crt;
    mbedtls_pk_context pk;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctrDrbg;
    mbedtls_x509_crt_init(&crt);
    mbedtls_pk_init(&pk);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&ctrDrbg);

    bool ok = false;
    const char *pers = "fhmi_opcua_pki_validate";
    if (mbedtls_ctr_drbg_seed(&ctrDrbg, mbedtls_entropy_func, &entropy,
                              reinterpret_cast<const unsigned char *>(pers), std::strlen(pers)) == 0) {
        const int crtRc = mbedtls_x509_crt_parse_der(
            &crt, reinterpret_cast<const unsigned char *>(certDer.constData()),
            static_cast<size_t>(certDer.size()));
        const int keyRc = mbedtls_pk_parse_key(
            &pk, reinterpret_cast<const unsigned char *>(keyDer.constData()),
            static_cast<size_t>(keyDer.size()), nullptr, 0, mbedtls_ctr_drbg_random, &ctrDrbg);
        if (crtRc == 0 && keyRc == 0 &&
            mbedtls_pk_check_pair(&crt.pk, &pk, mbedtls_ctr_drbg_random, &ctrDrbg) == 0) {
            ok = true;
        }
    }

    mbedtls_ctr_drbg_free(&ctrDrbg);
    mbedtls_entropy_free(&entropy);
    mbedtls_pk_free(&pk);
    mbedtls_x509_crt_free(&crt);
    return ok;
}

bool writeFileAtomic(const QString &path, const QByteArray &data, bool ownerOnlyPermissions, QString *error)
{
#ifndef Q_OS_WIN
    if (ownerOnlyPermissions) {
        const QFileInfo fi(path);
        const QString tmpPath =
            fi.dir().filePath(fi.fileName() + QStringLiteral(".tmp.") +
                              QUuid::createUuid().toString(QUuid::Id128));
        const QByteArray tmpNative = QFile::encodeName(tmpPath);
        const int fd = ::open(tmpNative.constData(), O_WRONLY | O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
        if (fd < 0)
            return fail(error, tr("无法创建 OPC UA 私钥临时文件 %1").arg(path));
        if (::fchmod(fd, S_IRUSR | S_IWUSR) != 0) {
            ::close(fd);
            ::unlink(tmpNative.constData());
            return fail(error, tr("无法设置 OPC UA 私钥文件权限 %1").arg(path));
        }
        const char *ptr = data.constData();
        qsizetype remaining = data.size();
        while (remaining > 0) {
            const ssize_t written = ::write(fd, ptr, static_cast<size_t>(remaining));
            if (written < 0) {
                if (errno == EINTR)
                    continue;
                ::close(fd);
                ::unlink(tmpNative.constData());
                return fail(error, tr("写入 OPC UA 证书文件失败 %1").arg(path));
            }
            ptr += written;
            remaining -= written;
        }
        if (::fsync(fd) != 0 || ::close(fd) != 0) {
            ::unlink(tmpNative.constData());
            return fail(error, tr("提交 OPC UA 证书文件失败 %1").arg(path));
        }
        const QByteArray dstNative = QFile::encodeName(path);
        if (::rename(tmpNative.constData(), dstNative.constData()) != 0) {
            ::unlink(tmpNative.constData());
            return fail(error, tr("提交 OPC UA 证书文件失败 %1").arg(path));
        }
        return true;
    }
#else
    Q_UNUSED(ownerOnlyPermissions);
#endif
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return fail(error, tr("无法写入 OPC UA 证书文件 %1：%2").arg(path, file.errorString()));
    if (file.write(data) != data.size()) {
        file.cancelWriting();
        return fail(error, tr("写入 OPC UA 证书文件失败 %1：%2").arg(path, file.errorString()));
    }
    if (!file.commit())
        return fail(error, tr("提交 OPC UA 证书文件失败 %1：%2").arg(path, file.errorString()));
    return true;
}

} // namespace

QString defaultPkiDir()
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty())
        base = QDir(QDir::tempPath()).filePath(QStringLiteral("FluentHMIStudio"));
    return QDir(base).filePath(QStringLiteral("opcua/pki"));
}

bool ensureClientCertificate(const QString &pkiDir, QByteArray *certDer, QByteArray *keyDer, QString *error,
                             const QString &appUri)
{
    static QMutex s_certMutex;
    QMutexLocker locker(&s_certMutex);

    const QString dirPath = resolvePkiDir(pkiDir);
    if (!QDir().mkpath(dirPath))
        return fail(error, tr("无法创建 OPC UA PKI 目录：%1").arg(dirPath));

    const QDir dir(dirPath);
    QLockFile lockFile(dir.filePath(QStringLiteral(".client_cert.lock")));
    lockFile.setStaleLockTime(30000);
    if (!lockFile.tryLock(10000))
        return fail(error, tr("等待 OPC UA 证书目录锁超时：%1").arg(dirPath));

    const QString certPath = dir.filePath(QStringLiteral("client_cert.der"));
    const QString keyPath = dir.filePath(QStringLiteral("client_key.der"));

    QByteArray existingCert;
    QByteArray existingKey;
    if (readAllNonEmpty(certPath, &existingCert) && readAllNonEmpty(keyPath, &existingKey) &&
        validateClientKeypair(existingCert, existingKey)) {
        if (certDer)
            *certDer = existingCert;
        if (keyDer)
            *keyDer = existingKey;
        return true;
    }

    UA_Logger logger{};
    logger.log = &silentUaLog;
    logger.context = nullptr;
    logger.clear = nullptr;

    const QByteArray subjCn("CN=FluentHMI Studio");
    const QByteArray subjO("O=FluentHMI");
    const UA_String subject[2] = {uaStringView(subjCn), uaStringView(subjO)};

    const QString effectiveUri = appUri.trimmed().isEmpty() ? QStringLiteral("urn:fluenthmi:client") : appUri.trimmed();
    // open62541's mbedtls UA_CreateCertificate calls strlen() on SAN values, so keep NUL-terminated QByteArrays alive.
    const QByteArray uriSan = QByteArray("URI:") + effectiveUri.toUtf8();
    const QByteArray dnsSan("DNS:localhost");
    const UA_String subjectAltName[2] = {uaStringView(uriSan), uaStringView(dnsSan)};

    UA_KeyValueMap params = UA_KEYVALUEMAP_NULL;
    UA_UInt16 keySizeBits = 2048;
    UA_UInt16 expiresInDays = 3650;
    UA_StatusCode paramRc = UA_KeyValueMap_setScalar(
        &params, makeQualifiedName(0, "key-size-bits"), &keySizeBits, &UA_TYPES[UA_TYPES_UINT16]);
    if (paramRc == UA_STATUSCODE_GOOD) {
        paramRc = UA_KeyValueMap_setScalar(&params, makeQualifiedName(0, "expires-in-days"), &expiresInDays,
                                           &UA_TYPES[UA_TYPES_UINT16]);
    }
    if (paramRc != UA_STATUSCODE_GOOD) {
        UA_KeyValueMap_clear(&params);
        return fail(error, tr("初始化 OPC UA 证书参数失败：%1")
                               .arg(QString::fromLatin1(UA_StatusCode_name(paramRc))));
    }

    UA_ByteString outKey = UA_BYTESTRING_NULL;
    UA_ByteString outCert = UA_BYTESTRING_NULL;
    const UA_StatusCode rc = UA_CreateCertificate(&logger, subject, 2, subjectAltName, 2, UA_CERTIFICATEFORMAT_DER,
                                                  &params, &outKey, &outCert);
    UA_KeyValueMap_clear(&params);

    if (rc != UA_STATUSCODE_GOOD || outCert.length == 0 || outKey.length == 0) {
        UA_ByteString_memZero(&outKey);
        UA_ByteString_clear(&outKey);
        UA_ByteString_clear(&outCert);
        return fail(error, tr("生成 OPC UA 客户端自签名证书失败：%1")
                               .arg(QString::fromLatin1(UA_StatusCode_name(rc))));
    }

    const QByteArray generatedCert(reinterpret_cast<const char *>(outCert.data),
                                   static_cast<qsizetype>(outCert.length));
    const QByteArray generatedKey(reinterpret_cast<const char *>(outKey.data),
                                  static_cast<qsizetype>(outKey.length));

    UA_ByteString_memZero(&outKey);
    UA_ByteString_clear(&outKey);
    UA_ByteString_clear(&outCert);

    if (!writeFileAtomic(certPath, generatedCert, false, error))
        return false;
    if (!writeFileAtomic(keyPath, generatedKey, true, error))
        return false;

    if (certDer)
        *certDer = generatedCert;
    if (keyDer)
        *keyDer = generatedKey;
    return true;
}

QList<QByteArray> loadTrustedCertificates(const QString &pkiDir)
{
    QList<QByteArray> result;
    const QDir trustedDir(QDir(resolvePkiDir(pkiDir)).filePath(QStringLiteral("trusted")));
    if (!trustedDir.exists())
        return result;

    const QStringList files =
        trustedDir.entryList({QStringLiteral("*.der")}, QDir::Files | QDir::Readable, QDir::Name);
    for (const QString &name : files) {
        QByteArray der;
        if (readAllNonEmpty(trustedDir.filePath(name), &der))
            result.append(der);
    }
    return result;
}

bool saveTrustedCertificate(const QString &pkiDir, const QByteArray &derBytes, QString *error)
{
    if (derBytes.isEmpty())
        return fail(error, tr("服务器证书内容为空，无法信任"));

    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    const int parseRc = mbedtls_x509_crt_parse_der(
        &crt, reinterpret_cast<const unsigned char *>(derBytes.constData()), static_cast<size_t>(derBytes.size()));
    mbedtls_x509_crt_free(&crt);
    if (parseRc != 0)
        return fail(error, tr("无效的 X.509 DER 证书格式，无法保存"));

    const QString trustedPath = QDir(resolvePkiDir(pkiDir)).filePath(QStringLiteral("trusted"));
    if (!QDir().mkpath(trustedPath))
        return fail(error, tr("无法创建 OPC UA 信任证书目录：%1").arg(trustedPath));

    const QString sha256Hex =
        QString::fromLatin1(QCryptographicHash::hash(derBytes, QCryptographicHash::Sha256).toHex());
    const QString targetPath = QDir(trustedPath).filePath(sha256Hex + QStringLiteral(".der"));
    return writeFileAtomic(targetPath, derBytes, false, error);
}

QString certificateThumbprintSha256(const QByteArray &derBytes)
{
    if (derBytes.isEmpty())
        return {};
    const QByteArray digest = QCryptographicHash::hash(derBytes, QCryptographicHash::Sha256);
    return QString::fromLatin1(digest.toHex(':')).toUpper();
}

QString certificateSubjectSummary(const QByteArray &derBytes)
{
    if (derBytes.isEmpty())
        return {};

    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    const int parseRc = mbedtls_x509_crt_parse_der(
        &crt, reinterpret_cast<const unsigned char *>(derBytes.constData()), static_cast<size_t>(derBytes.size()));

    QString summary;
    if (parseRc == 0) {
        char buf[512] = {};
        const int len = mbedtls_x509_dn_gets(buf, sizeof(buf), &crt.subject);
        if (len > 0)
            summary = QString::fromUtf8(buf, len);
    }
    mbedtls_x509_crt_free(&crt);
    return summary;
}

} // namespace fhmi::OpcUaPki
