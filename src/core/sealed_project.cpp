#include "core/sealed_project.h"

#include "core/sidecar_plugin.h"
#include "core/widget_pack.h"

#include "monocypher-ed25519.h"
#include "monocypher.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>
#include <QtCore/QRandomGenerator>
#include <QtCore/QSaveFile>
#include <QtCore/QScopeGuard>
#include <QtCore/QSet>
#include <QtCore/QtEndian>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace fhmi::SealedProject {

namespace {

inline constexpr const char *kKeyFileFormatId = "fhmi.ed25519-key.v1";
inline constexpr const char *kRawPayloadEncoding = "raw";
inline constexpr qint64 kMaxKeyFileBytes = 64 * 1024;
inline constexpr uint8_t kSealedAeadDomainKey[32] = {
    'F', 'H', 'M', 'I', '-', 'U', 'I', 'D', 'P', 'K', '-', 'S', 'E', 'A', 'L', '-',
    'A', 'E', 'A', 'D', '-', 'K', 'E', 'Y', '-', 'V', '1', 0,   0,   0,   0,   0,
};

#if defined(Q_OS_WIN)
constexpr Qt::CaseSensitivity kFsCase = Qt::CaseInsensitive;
#else
constexpr Qt::CaseSensitivity kFsCase = Qt::CaseSensitive;
#endif

bool fail(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
    return false;
}

QString tr(const char *msg)
{
    return QCoreApplication::translate("fhmi", msg);
}

void wipeByteArray(QByteArray &buf)
{
    if (!buf.isEmpty()) {
        if (buf.isDetached()) {
            crypto_wipe(buf.data(), size_t(buf.size()));
        }
        buf.clear();
    }
}

void wipeString(QString &str)
{
    if (!str.isEmpty()) {
        if (str.isDetached()) {
            crypto_wipe(str.data(), size_t(str.size()) * sizeof(QChar));
        }
        str.clear();
    }
}

QString normalizedAssetCollisionKey(const QString &relPath)
{
    return relPath.normalized(QString::NormalizationForm_C).toCaseFolded();
}

void fillRandomBytes(uint8_t *dst, size_t len)
{
    size_t offset = 0;
    while (offset < len) {
        const quint32 word = QRandomGenerator::system()->generate();
        const size_t chunk = std::min(sizeof(word), len - offset);
        std::memcpy(dst + offset, &word, chunk);
        offset += chunk;
    }
}

bool isStrictInt(const QJsonValue &value, qint64 *out = nullptr)
{
    if (!value.isDouble()) {
        return false;
    }
    const double d = value.toDouble();
    if (!std::isfinite(d) || d != std::floor(d) || d < -9007199254740992.0 || d > 9007199254740992.0) {
        return false;
    }
    if (out) {
        *out = static_cast<qint64>(d);
    }
    return true;
}

std::optional<QByteArray> decodeStrictBase64(const QJsonValue &val, qsizetype expectedBytes = -1)
{
    if (!val.isString()) {
        return std::nullopt;
    }
    const QString text = val.toString();
    if (text.isEmpty() && expectedBytes > 0) {
        return std::nullopt;
    }
    const auto decoded = QByteArray::fromBase64Encoding(text.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) {
        return std::nullopt;
    }
    if (expectedBytes >= 0 && decoded.decoded.size() != expectedBytes) {
        return std::nullopt;
    }
    return decoded.decoded;
}

bool deriveAndVerifyPublicKey(const QByteArray &secretKey, QByteArray *publicKeyOut)
{
    if (secretKey.size() != 64) {
        return false;
    }
    uint8_t seed[32]{};
    uint8_t derivedSk[64]{};
    uint8_t derivedPk[32]{};
    const auto wipeGuard = qScopeGuard([&]() {
        crypto_wipe(seed, sizeof(seed));
        crypto_wipe(derivedSk, sizeof(derivedSk));
    });
    std::memcpy(seed, secretKey.constData(), 32);
    crypto_ed25519_key_pair(derivedSk, derivedPk, seed);
    crypto_wipe(seed, sizeof(seed));

    if (crypto_verify32(derivedPk, reinterpret_cast<const uint8_t *>(secretKey.constData() + 32)) != 0) {
        return false;
    }
    if (publicKeyOut) {
        *publicKeyOut = QByteArray(reinterpret_cast<const char *>(derivedPk), 32);
    }
    return true;
}

void appendU32Le(QByteArray &out, quint32 value)
{
    char buf[4];
    qToLittleEndian(value, buf);
    out.append(buf, 4);
}

void appendU64Le(QByteArray &out, quint64 value)
{
    char buf[8];
    qToLittleEndian(value, buf);
    out.append(buf, 8);
}

void appendLenPrefixed(QByteArray &out, const QByteArray &chunk)
{
    appendU32Le(out, static_cast<quint32>(chunk.size()));
    out.append(chunk);
}

bool deriveArgon2Key(const QString &passphrase, const uint8_t salt[16], int nbBlocks, int nbIterations,
                     uint8_t outKey[32], QString *error)
{
    if (nbBlocks < MinKdfBlocks || nbBlocks > MaxKdfBlocks) {
        return fail(error, tr("KDF 内存块数超出允许范围"));
    }
    if (nbIterations < MinKdfIterations || nbIterations > MaxKdfIterations) {
        return fail(error, tr("KDF 迭代次数超出允许范围"));
    }
    QByteArray passUtf8 = passphrase.toUtf8();
    const auto passWipe = qScopeGuard([&]() { wipeByteArray(passUtf8); });

    const size_t wordCount = size_t(nbBlocks) * 128; // 128 * 8 = 1024 bytes per block
    std::vector<uint64_t> workArea(wordCount, 0);
    const auto workWipe = qScopeGuard([&]() { crypto_wipe(workArea.data(), workArea.size() * sizeof(uint64_t)); });

    crypto_argon2_config cfg{};
    cfg.algorithm = CRYPTO_ARGON2_ID;
    cfg.nb_blocks = static_cast<uint32_t>(nbBlocks);
    cfg.nb_passes = static_cast<uint32_t>(nbIterations);
    cfg.nb_lanes = 1;

    crypto_argon2_inputs inputs{};
    inputs.pass = reinterpret_cast<const uint8_t *>(passUtf8.constData());
    inputs.pass_size = static_cast<uint32_t>(passUtf8.size());
    inputs.salt = salt;
    inputs.salt_size = 16;

    crypto_argon2(outKey, 32, workArea.data(), cfg, inputs, crypto_argon2_no_extras);
    return true;
}

QByteArray buildKeyFileAad(const QByteArray &publicKey, int nbBlocks, int nbIterations, const QByteArray &salt,
                           const QByteArray &nonce)
{
    QByteArray aad;
    aad.append("FHMI-KEY-V1\0", 12);
    appendLenPrefixed(aad, publicKey);
    appendU32Le(aad, static_cast<quint32>(nbBlocks));
    appendU32Le(aad, static_cast<quint32>(nbIterations));
    appendLenPrefixed(aad, salt);
    appendLenPrefixed(aad, nonce);
    return aad;
}

QByteArray buildHeaderAad(Protection protection, const QString &publisher, const QString &sealedAtUtc,
                          const QString &appName, const QJsonObject &policyObj, const QByteArray &publicKey,
                          const QString &kdfAlg, int kdfBlocks, int kdfIterations, const QByteArray &kdfSalt,
                          const QString &aeadAlg, const QByteArray &aeadNonce, const QByteArray &aeadSealSeed,
                          const QString &encoding, qint64 uncompressedBytes)
{
    QByteArray aad;
    aad.append("FHMI-UIDPK-V1\0", 14);
    appendLenPrefixed(aad, protectionToId(protection).toUtf8());
    appendLenPrefixed(aad, publisher.toUtf8());
    appendLenPrefixed(aad, sealedAtUtc.toUtf8());
    appendLenPrefixed(aad, appName.toUtf8());
    appendLenPrefixed(aad, QJsonDocument(policyObj).toJson(QJsonDocument::Compact));
    appendLenPrefixed(aad, publicKey);
    appendLenPrefixed(aad, kdfAlg.toUtf8());
    appendU32Le(aad, static_cast<quint32>(kdfBlocks));
    appendU32Le(aad, static_cast<quint32>(kdfIterations));
    appendLenPrefixed(aad, kdfSalt);
    appendLenPrefixed(aad, aeadAlg.toUtf8());
    appendLenPrefixed(aad, aeadNonce);
    appendLenPrefixed(aad, aeadSealSeed);
    appendLenPrefixed(aad, encoding.toUtf8());
    appendU64Le(aad, static_cast<quint64>(uncompressedBytes));
    return aad;
}

QByteArray buildSigningMessage(const QByteArray &headerAad, const QByteArray &aeadMac, const QByteArray &payloadBytes)
{
    QByteArray msg;
    msg.reserve(12 + headerAad.size() + aeadMac.size() + payloadBytes.size());
    appendLenPrefixed(msg, headerAad);
    appendLenPrefixed(msg, aeadMac);
    appendLenPrefixed(msg, payloadBytes);
    return msg;
}

bool isSymLinkOrJunction(const QFileInfo &fi)
{
    return fi.isSymLink() || fi.isJunction();
}

bool isCanonicalInsideRoot(const QString &canonicalRoot, const QString &candidateCanonical)
{
    if (canonicalRoot.isEmpty() || candidateCanonical.isEmpty()) {
        return false;
    }
    if (candidateCanonical.compare(canonicalRoot, kFsCase) == 0) {
        return true;
    }
    const QString prefix =
        canonicalRoot.endsWith(QLatin1Char('/')) ? canonicalRoot : (canonicalRoot + QLatin1Char('/'));
    return candidateCanonical.startsWith(prefix, kFsCase);
}

bool isWindowsReservedStem(const QString &segment)
{
    const qsizetype dot = segment.indexOf(QLatin1Char('.'));
    const QString stem = (dot >= 0 ? segment.left(dot) : segment).toUpper();
    if (stem == QLatin1String("CON") || stem == QLatin1String("PRN") || stem == QLatin1String("AUX") ||
        stem == QLatin1String("NUL")) {
        return true;
    }
    if (stem.size() == 4 &&
        (stem.startsWith(QLatin1String("COM")) || stem.startsWith(QLatin1String("LPT"))) &&
        stem.at(3) >= QLatin1Char('1') && stem.at(3) <= QLatin1Char('9')) {
        return true;
    }
    return false;
}

bool isSafeRelativeAssetPath(const QString &relPath)
{
    if (relPath.isEmpty() || relPath.size() > 260) {
        return false;
    }
    if (QDir::isAbsolutePath(relPath) || relPath.startsWith(QLatin1Char('/')) || relPath.endsWith(QLatin1Char('/')) ||
        relPath.contains(QLatin1Char('\\')) || relPath.contains(QLatin1Char(':'))) {
        return false;
    }
    for (const QChar ch : relPath) {
        if (ch.unicode() < 0x20 || ch == QChar(0x7F)) {
            return false;
        }
    }
    const QStringList parts = relPath.split(QLatin1Char('/'));
    if (parts.isEmpty()) {
        return false;
    }
    for (const QString &part : parts) {
        if (part.isEmpty() || part == QLatin1String(".") || part == QLatin1String("..") ||
            part.endsWith(QLatin1Char('.')) || part.endsWith(QLatin1Char(' ')) || isWindowsReservedStem(part)) {
            return false;
        }
    }
    return true;
}

struct AssetFieldSpec
{
    const char *type;
    const char *property;
    const char *rows = nullptr;
};

constexpr AssetFieldSpec kAssetFieldSpecs[] = {
    {"ImageDisplay", "imagePath"},
    {"VisionView", "sourceUrl"},
    {"CanConfigCard", "dbcFile", "canChannels"},
    {"SerialConfigCard", "modbusMapFile"},
    {"TcpConfigCard", "modbusMapFile", "tcpTargets"},
    {"UdpConfigCard", "modbusMapFile"},
    {"MqttConfigCard", "modbusMapFile"},
};

bool collectProjectAssetPaths(const Project &project, QStringList *outPaths)
{
    QSet<QString> seen;
    const auto addCandidate = [&](const QString &rawPath) {
        const QString p = rawPath.trimmed();
        if (p.isEmpty() || p.contains(QLatin1String("://"))) {
            return;
        }
        if (!seen.contains(p)) {
            seen.insert(p);
            outPaths->append(p);
        }
    };

    addCandidate(project.icon);
    visitWidgets(project.widgets, [&](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const QJsonObject props = widget.value(QStringLiteral("properties")).toObject();
        for (const auto &spec : kAssetFieldSpecs) {
            if (type != QLatin1String(spec.type)) {
                continue;
            }
            if (type == QLatin1String("VisionView")) {
                const QString mode = props.value(QStringLiteral("sourceMode"))
                                         .toString(QStringLiteral("本地图像/测试源")) // i18n: value
                                         .trimmed();
                const QString url = props.value(QStringLiteral("sourceUrl")).toString().trimmed();
                if (mode != QStringLiteral("本地图像/测试源") || url.isEmpty() || // i18n: value
                    url.compare(QLatin1String("sim://inspection"), Qt::CaseInsensitive) == 0) {
                    continue;
                }
            }
            const QLatin1String propKey(spec.property);
            addCandidate(props.value(propKey).toString());
            if (spec.rows) {
                const QJsonArray rows = props.value(QLatin1String(spec.rows)).toArray();
                for (const QJsonValue &rowVal : rows) {
                    addCandidate(rowVal.toObject().value(propKey).toString());
                }
            }
        }
        return true;
    });
    return true;
}

bool buildEmbeddedFiles(const Project &project, QJsonObject *embeddedOut, QString *error)
{
    QStringList referenced;
    collectProjectAssetPaths(project, &referenced);
    if (referenced.isEmpty()) {
        return true;
    }

    const QString baseDir = project.assetBaseDir();
    const QString canonicalBase = QFileInfo(baseDir).canonicalFilePath();
    if (canonicalBase.isEmpty() || !QFileInfo(canonicalBase).isDir()) {
        return fail(error, tr("资源基准目录不存在：%1").arg(QDir::toNativeSeparators(baseDir)));
    }

    QSet<QString> seenFolded;
    qint64 totalEmbeddedBytes = 0;
    for (const QString &rawRel : std::as_const(referenced)) {
        if (!isSafeRelativeAssetPath(rawRel)) {
            return fail(error, tr("嵌入资源路径不允许为绝对路径或越界路径：%1").arg(rawRel));
        }
        const QString collisionKey = normalizedAssetCollisionKey(rawRel);
        if (seenFolded.contains(collisionKey)) {
            return fail(error, tr("嵌入资源存在大小写或规范化冲突路径：%1").arg(rawRel));
        }
        seenFolded.insert(collisionKey);
        const QString fullPath = QDir(canonicalBase).filePath(rawRel);
        const QFileInfo fi(fullPath);
        if (!fi.exists() || !fi.isFile() || !fi.isReadable()) {
            return fail(error, tr("嵌入资源不存在或不可读：%1").arg(rawRel));
        }
        const QString canonicalTarget = fi.canonicalFilePath();
        if (canonicalTarget.isEmpty() || !isCanonicalInsideRoot(canonicalBase, canonicalTarget)) {
            return fail(error, tr("嵌入资源路径越界或指向外部符号链接：%1").arg(rawRel));
        }
        if (fi.size() > MaxEmbeddedFileBytes) {
            return fail(error, tr("嵌入资源超过单文件大小上限 (8 MiB)：%1").arg(rawRel));
        }
        totalEmbeddedBytes += fi.size();
        if (totalEmbeddedBytes > MaxUncompressedPayloadBytes) {
            return fail(error, tr("嵌入资源总大小超过运行包上限 (32 MiB)"));
        }

        QFile file(canonicalTarget);
        if (!file.open(QIODevice::ReadOnly)) {
            return fail(error, tr("无法读取嵌入资源 %1：%2").arg(rawRel, file.errorString()));
        }
        const QByteArray content = file.read(MaxEmbeddedFileBytes + 1);
        if (content.size() > MaxEmbeddedFileBytes) {
            return fail(error, tr("嵌入资源超过单文件大小上限 (8 MiB)：%1").arg(rawRel));
        }
        embeddedOut->insert(rawRel, QString::fromLatin1(content.toBase64()));
    }
    return true;
}

bool extractEmbeddedFiles(const QJsonObject &embeddedFiles, std::shared_ptr<QTemporaryDir> *dirOut, QString *error)
{
    if (embeddedFiles.isEmpty()) {
        return true;
    }

    auto tempDir = std::make_shared<QTemporaryDir>();
    if (!tempDir->isValid()) {
        return fail(error, tr("无法创建运行包临时资源目录"));
    }
    const QString canonicalRoot = QFileInfo(tempDir->path()).canonicalFilePath();
    if (canonicalRoot.isEmpty()) {
        return fail(error, tr("无法解析运行包临时资源目录"));
    }

    QSet<QString> seenFolded;
    qint64 totalExtracted = 0;
    for (auto it = embeddedFiles.constBegin(); it != embeddedFiles.constEnd(); ++it) {
        const QString relPath = it.key();
        if (!isSafeRelativeAssetPath(relPath)) {
            return fail(error, tr("运行包包含非法的嵌入资源路径：%1").arg(relPath));
        }
        const QString collisionKey = normalizedAssetCollisionKey(relPath);
        if (seenFolded.contains(collisionKey)) {
            return fail(error, tr("运行包包含大小写或规范化冲突的嵌入资源路径：%1").arg(relPath));
        }
        seenFolded.insert(collisionKey);
        const auto decoded = decodeStrictBase64(it.value());
        if (!decoded) {
            return fail(error, tr("运行包嵌入资源编码无效：%1").arg(relPath));
        }
        if (decoded->size() > MaxEmbeddedFileBytes) {
            return fail(error, tr("运行包嵌入资源超过单文件大小上限：%1").arg(relPath));
        }
        totalExtracted += decoded->size();
        if (totalExtracted > MaxUncompressedPayloadBytes) {
            return fail(error, tr("运行包嵌入资源总大小超过上限"));
        }

        const QString destPath = QDir(canonicalRoot).filePath(relPath);
        const QString parentPath = QFileInfo(destPath).absolutePath();
        if (!QDir().mkpath(parentPath)) {
            return fail(error, tr("无法创建运行包资源子目录：%1").arg(relPath));
        }
        const QString canonicalParent = QFileInfo(parentPath).canonicalFilePath();
        if (canonicalParent.isEmpty() || !isCanonicalInsideRoot(canonicalRoot, canonicalParent)) {
            return fail(error, tr("运行包嵌入资源目录越界：%1").arg(relPath));
        }
        const QFileInfo existing(destPath);
        if (existing.exists() && isSymLinkOrJunction(existing)) {
            return fail(error, tr("运行包嵌入资源目标为符号链接：%1").arg(relPath));
        }
        QFile outFile(destPath);
        if (!outFile.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            return fail(error, tr("无法解包运行包资源 %1：%2").arg(relPath, outFile.errorString()));
        }
        if (!decoded->isEmpty() && outFile.write(*decoded) != decoded->size()) {
            return fail(error, tr("写入运行包资源失败：%1").arg(relPath));
        }
        outFile.close();
        const QString canonicalDest = QFileInfo(destPath).canonicalFilePath();
        if (canonicalDest.isEmpty() || !isCanonicalInsideRoot(canonicalRoot, canonicalDest)) {
            return fail(error, tr("运行包嵌入资源落盘路径越界：%1").arg(relPath));
        }
    }

    *dirOut = std::move(tempDir);
    return true;
}

struct ParsedEnvelope
{
    HeaderInfo header;
    QJsonObject rawPolicyObj;
    QString encoding;
    QString kdfAlg;
    QByteArray kdfSalt;
    QString aeadAlg;
    QByteArray aeadNonce;
    QByteArray aeadMac;
    QByteArray aeadSealSeed;
    QByteArray payloadBytes;
    QByteArray signatureBytes;
};

bool parseEnvelopeBytes(const QByteArray &bytes, bool requirePayloadAndSig, ParsedEnvelope *out, QString *error)
{
    if (bytes.isEmpty()) {
        return fail(error, tr("运行包文件内容为空"));
    }
    if (bytes.size() > MaxEnvelopeFileBytes) {
        return fail(error, tr("运行包文件超过最大允许体积 (48 MiB)"));
    }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return fail(error, tr("运行包 JSON 格式无效：%1")
                               .arg(parseError.error != QJsonParseError::NoError ? parseError.errorString()
                                                                                 : tr("根节点不是对象")));
    }
    const QJsonObject root = doc.object();

    const QString format = root.value(QStringLiteral("format")).toString();
    if (format != QLatin1String(FormatId)) {
        return fail(error, tr("不支持的运行包格式标识：%1").arg(format));
    }

    const QJsonValue protVal = root.value(QStringLiteral("protection"));
    const auto prot = protVal.isString() ? protectionFromId(protVal.toString()) : std::nullopt;
    if (!prot.has_value()) {
        return fail(error, tr("无效的运行包保护模式"));
    }

    const QJsonValue pubVal = root.value(QStringLiteral("publisher"));
    const QJsonValue sealedAtVal = root.value(QStringLiteral("sealedAtUtc"));
    const QJsonValue appNameVal = root.value(QStringLiteral("appName"));
    if ((!pubVal.isUndefined() && !pubVal.isString()) || (!sealedAtVal.isUndefined() && !sealedAtVal.isString()) ||
        !appNameVal.isString()) {
        return fail(error, tr("运行包头部元数据字段类型无效"));
    }

    const QJsonValue policyVal = root.value(QStringLiteral("runtimePolicy"));
    if (!policyVal.isObject()) {
        return fail(error, tr("运行包头部缺少有效的 runtimePolicy 对象"));
    }
    const QJsonObject rawPolicyObj = policyVal.toObject();
    if (const QString policyErr = runtimePolicyProblem(rawPolicyObj); !policyErr.isEmpty()) {
        return fail(error, policyErr);
    }

    const auto publicKey = decodeStrictBase64(root.value(QStringLiteral("publicKey")), 32);
    if (!publicKey) {
        return fail(error, tr("运行包公钥无效"));
    }
    const QString expectedFp = publicKeyFingerprint(*publicKey);
    const QJsonValue fpVal = root.value(QStringLiteral("keyFingerprint"));
    if (!fpVal.isString() || fpVal.toString() != expectedFp) {
        return fail(error, tr("运行包公钥指纹与公钥不匹配"));
    }

    const QString encoding = root.value(QStringLiteral("encoding")).toString();
    if (encoding != QLatin1String(kRawPayloadEncoding)) {
        return fail(error, tr("不支持的运行包载荷编码：%1").arg(encoding));
    }

    qint64 uncompressedBytes = 0;
    if (!isStrictInt(root.value(QStringLiteral("uncompressedBytes")), &uncompressedBytes) || uncompressedBytes <= 0 ||
        uncompressedBytes > MaxUncompressedPayloadBytes) {
        return fail(error, tr("运行包声明的载荷体积无效或超出上限"));
    }

    ParsedEnvelope parsed;
    parsed.header.format = format;
    parsed.header.protection = *prot;
    parsed.header.publisher = pubVal.toString();
    parsed.header.sealedAtUtc = sealedAtVal.toString();
    parsed.header.appName = appNameVal.toString();
    parsed.header.runtimePolicy = RuntimePolicy::fromJson(rawPolicyObj);
    parsed.header.publicKey = *publicKey;
    parsed.header.keyFingerprint = expectedFp;
    parsed.header.uncompressedBytes = uncompressedBytes;
    parsed.rawPolicyObj = rawPolicyObj;
    parsed.encoding = encoding;

    const QJsonValue kdfVal = root.value(QStringLiteral("kdf"));
    const QJsonValue aeadVal = root.value(QStringLiteral("aead"));

    if (*prot == Protection::Signed) {
        if (!kdfVal.isUndefined() && !kdfVal.isNull()) {
            return fail(error, tr("签名模式运行包不应包含 kdf 字段"));
        }
        if (!aeadVal.isUndefined() && !aeadVal.isNull()) {
            return fail(error, tr("签名模式运行包不应包含 aead 字段"));
        }
    } else {
        if (!aeadVal.isObject()) {
            return fail(error, tr("加密运行包缺少有效的 aead 参数"));
        }
        const QJsonObject aeadObj = aeadVal.toObject();
        const QString aeadAlg = aeadObj.value(QStringLiteral("alg")).toString();
        if (aeadAlg != QLatin1String("xchacha20-poly1305")) {
            return fail(error, tr("不支持的 AEAD 算法：%1").arg(aeadAlg));
        }
        const auto nonce = decodeStrictBase64(aeadObj.value(QStringLiteral("nonce")), 24);
        const auto mac = decodeStrictBase64(aeadObj.value(QStringLiteral("mac")), 16);
        if (!nonce || !mac) {
            return fail(error, tr("运行包 AEAD nonce 或 mac 无效"));
        }
        parsed.aeadAlg = aeadAlg;
        parsed.aeadNonce = *nonce;
        parsed.aeadMac = *mac;

        if (*prot == Protection::SealedAead) {
            if (!kdfVal.isUndefined() && !kdfVal.isNull()) {
                return fail(error, tr("默认签封模式不应包含 kdf 字段"));
            }
            const auto sealSeed = decodeStrictBase64(aeadObj.value(QStringLiteral("sealSeed")), 32);
            if (!sealSeed) {
                return fail(error, tr("签封运行包缺少有效的 sealSeed"));
            }
            parsed.aeadSealSeed = *sealSeed;
        } else {
            // PassphraseAead
            const QJsonValue seedVal = aeadObj.value(QStringLiteral("sealSeed"));
            if (!seedVal.isUndefined() && !seedVal.isNull()) {
                return fail(error, tr("口令保护运行包不应包含 sealSeed"));
            }
            if (!kdfVal.isObject()) {
                return fail(error, tr("口令保护运行包缺少有效的 kdf 参数"));
            }
            const QJsonObject kdfObj = kdfVal.toObject();
            const QString kdfAlg = kdfObj.value(QStringLiteral("alg")).toString();
            if (kdfAlg != QLatin1String("argon2id")) {
                return fail(error, tr("不支持的 KDF 算法：%1").arg(kdfAlg));
            }
            qint64 nbBlocks = 0;
            qint64 nbIterations = 0;
            if (!isStrictInt(kdfObj.value(QStringLiteral("nbBlocks")), &nbBlocks) || nbBlocks < MinKdfBlocks ||
                nbBlocks > MaxKdfBlocks) {
                return fail(error, tr("KDF 内存块数超出允许范围"));
            }
            if (!isStrictInt(kdfObj.value(QStringLiteral("nbIterations")), &nbIterations) ||
                nbIterations < MinKdfIterations || nbIterations > MaxKdfIterations) {
                return fail(error, tr("KDF 迭代次数超出允许范围"));
            }
            const auto salt = decodeStrictBase64(kdfObj.value(QStringLiteral("salt")), 16);
            if (!salt) {
                return fail(error, tr("运行包 KDF 盐值无效"));
            }
            parsed.kdfAlg = kdfAlg;
            parsed.kdfSalt = *salt;
            parsed.header.kdfBlocks = static_cast<int>(nbBlocks);
            parsed.header.kdfIterations = static_cast<int>(nbIterations);
        }
    }

    if (requirePayloadAndSig) {
        const auto payload = decodeStrictBase64(root.value(QStringLiteral("payload")));
        if (!payload || payload->isEmpty()) {
            return fail(error, tr("运行包载荷数据缺失或编码无效"));
        }
        if (payload->size() > MaxUncompressedPayloadBytes || payload->size() != uncompressedBytes) {
            return fail(error, tr("运行包载荷长度与头部声明不匹配或超出上限"));
        }
        const auto sig = decodeStrictBase64(root.value(QStringLiteral("signature")), 64);
        if (!sig) {
            return fail(error, tr("运行包数字签名缺失或长度无效"));
        }
        parsed.payloadBytes = *payload;
        parsed.signatureBytes = *sig;
    }

    if (out) {
        *out = std::move(parsed);
    }
    return true;
}

bool verifyParsedEnvelope(const ParsedEnvelope &parsed, const QByteArray &expectedPublicKey, QByteArray *headerAadOut,
                          QString *error)
{
    if (!expectedPublicKey.isEmpty()) {
        if (expectedPublicKey.size() != 32 ||
            crypto_verify32(reinterpret_cast<const uint8_t *>(parsed.header.publicKey.constData()),
                            reinterpret_cast<const uint8_t *>(expectedPublicKey.constData())) != 0) {
            return fail(error, tr("运行包签名公钥与部署策略不匹配，拒绝加载"));
        }
    }

    const QByteArray headerAad = buildHeaderAad(
        parsed.header.protection, parsed.header.publisher, parsed.header.sealedAtUtc, parsed.header.appName,
        parsed.rawPolicyObj, parsed.header.publicKey, parsed.kdfAlg, parsed.header.kdfBlocks,
        parsed.header.kdfIterations, parsed.kdfSalt, parsed.aeadAlg, parsed.aeadNonce, parsed.aeadSealSeed,
        parsed.encoding, parsed.header.uncompressedBytes);
    const QByteArray signingMsg = buildSigningMessage(headerAad, parsed.aeadMac, parsed.payloadBytes);
    if (crypto_ed25519_check(reinterpret_cast<const uint8_t *>(parsed.signatureBytes.constData()),
                             reinterpret_cast<const uint8_t *>(parsed.header.publicKey.constData()),
                             reinterpret_cast<const uint8_t *>(signingMsg.constData()),
                             size_t(signingMsg.size())) != 0) {
        return fail(error, tr("运行包数字签名校验失败，文件可能已被篡改"));
    }

    if (headerAadOut) {
        *headerAadOut = headerAad;
    }
    return true;
}

bool readBoundedFile(const QString &path, qint64 maxBytes, QByteArray *out, QString *error)
{
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile()) {
        return fail(error, tr("文件不存在：%1").arg(QDir::toNativeSeparators(path)));
    }
    if (fi.size() > maxBytes) {
        return fail(error, tr("文件超过最大允许体积：%1").arg(QDir::toNativeSeparators(path)));
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(error, tr("无法读取 %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
    }
    const QByteArray data = file.read(maxBytes + 1);
    if (data.size() > maxBytes) {
        return fail(error, tr("文件超过最大允许体积：%1").arg(QDir::toNativeSeparators(path)));
    }
    *out = data;
    return true;
}

} // namespace

QString protectionToId(Protection protection)
{
    switch (protection) {
    case Protection::Signed:
        return QStringLiteral("signed");
    case Protection::SealedAead:
        return QStringLiteral("sealed-aead");
    case Protection::PassphraseAead:
        return QStringLiteral("passphrase-aead");
    }
    return QStringLiteral("sealed-aead");
}

std::optional<Protection> protectionFromId(QStringView id)
{
    if (id == u"signed") {
        return Protection::Signed;
    }
    if (id == u"sealed-aead") {
        return Protection::SealedAead;
    }
    if (id == u"passphrase-aead") {
        return Protection::PassphraseAead;
    }
    return std::nullopt;
}

KeyPair::KeyPair(const KeyPair &other)
    : secretKey(other.secretKey.isEmpty() ? QByteArray()
                                          : QByteArray(other.secretKey.constData(), other.secretKey.size())),
      publicKey(other.publicKey), fingerprint(other.fingerprint)
{
}

KeyPair &KeyPair::operator=(const KeyPair &other)
{
    if (this != &other) {
        wipeSecret();
        if (!other.secretKey.isEmpty()) {
            secretKey = QByteArray(other.secretKey.constData(), other.secretKey.size());
        }
        publicKey = other.publicKey;
        fingerprint = other.fingerprint;
    }
    return *this;
}

KeyPair::KeyPair(KeyPair &&other) noexcept
    : secretKey(std::move(other.secretKey)), publicKey(std::move(other.publicKey)),
      fingerprint(std::move(other.fingerprint))
{
    other.secretKey.clear();
}

KeyPair &KeyPair::operator=(KeyPair &&other) noexcept
{
    if (this != &other) {
        wipeSecret();
        secretKey = std::move(other.secretKey);
        publicKey = std::move(other.publicKey);
        fingerprint = std::move(other.fingerprint);
        other.secretKey.clear();
    }
    return *this;
}

KeyPair::~KeyPair()
{
    wipeSecret();
}

bool KeyPair::isValid() const
{
    QByteArray derivedPk;
    if (!deriveAndVerifyPublicKey(secretKey, &derivedPk)) {
        return false;
    }
    if (publicKey.size() != 32 ||
        crypto_verify32(reinterpret_cast<const uint8_t *>(derivedPk.constData()),
                        reinterpret_cast<const uint8_t *>(publicKey.constData())) != 0) {
        return false;
    }
    return fingerprint == publicKeyFingerprint(publicKey);
}

void KeyPair::wipeSecret()
{
    wipeByteArray(secretKey);
}

SealOptions::SealOptions(const SealOptions &other)
    : protection(other.protection),
      publisher(other.publisher),
      passphrase(other.passphrase.isEmpty() ? QString()
                                            : QString(other.passphrase.constData(), other.passphrase.size())),
      signingSecretKey(other.signingSecretKey.isEmpty()
                           ? QByteArray()
                           : QByteArray(other.signingSecretKey.constData(), other.signingSecretKey.size())),
      embedRelativeAssets(other.embedRelativeAssets),
      kdfBlocks(other.kdfBlocks),
      kdfIterations(other.kdfIterations)
{
}

SealOptions &SealOptions::operator=(const SealOptions &other)
{
    if (this != &other) {
        wipe();
        protection = other.protection;
        publisher = other.publisher;
        if (!other.passphrase.isEmpty()) {
            passphrase = QString(other.passphrase.constData(), other.passphrase.size());
        }
        if (!other.signingSecretKey.isEmpty()) {
            signingSecretKey = QByteArray(other.signingSecretKey.constData(), other.signingSecretKey.size());
        }
        embedRelativeAssets = other.embedRelativeAssets;
        kdfBlocks = other.kdfBlocks;
        kdfIterations = other.kdfIterations;
    }
    return *this;
}

SealOptions::SealOptions(SealOptions &&other) noexcept
    : protection(other.protection),
      publisher(std::move(other.publisher)),
      passphrase(std::move(other.passphrase)),
      signingSecretKey(std::move(other.signingSecretKey)),
      embedRelativeAssets(other.embedRelativeAssets),
      kdfBlocks(other.kdfBlocks),
      kdfIterations(other.kdfIterations)
{
    other.passphrase.clear();
    other.signingSecretKey.clear();
}

SealOptions &SealOptions::operator=(SealOptions &&other) noexcept
{
    if (this != &other) {
        wipe();
        protection = other.protection;
        publisher = std::move(other.publisher);
        passphrase = std::move(other.passphrase);
        signingSecretKey = std::move(other.signingSecretKey);
        embedRelativeAssets = other.embedRelativeAssets;
        kdfBlocks = other.kdfBlocks;
        kdfIterations = other.kdfIterations;
        other.passphrase.clear();
        other.signingSecretKey.clear();
    }
    return *this;
}

SealOptions::~SealOptions()
{
    wipe();
}

void SealOptions::wipe()
{
    wipeString(passphrase);
    wipeByteArray(signingSecretKey);
}

KeyPair generateKeyPair()
{
    uint8_t seed[32]{};
    uint8_t sk[64]{};
    uint8_t pk[32]{};
    const auto wipeGuard = qScopeGuard([&]() {
        crypto_wipe(seed, sizeof(seed));
        crypto_wipe(sk, sizeof(sk));
    });
    fillRandomBytes(seed, sizeof(seed));
    crypto_ed25519_key_pair(sk, pk, seed);
    crypto_wipe(seed, sizeof(seed));

    KeyPair kp;
    kp.secretKey = QByteArray(reinterpret_cast<const char *>(sk), sizeof(sk));
    kp.publicKey = QByteArray(reinterpret_cast<const char *>(pk), sizeof(pk));
    kp.fingerprint = publicKeyFingerprint(kp.publicKey);
    return kp;
}

QString publicKeyFingerprint(const QByteArray &publicKey)
{
    if (publicKey.size() != 32) {
        return {};
    }
    uint8_t hash[32]{};
    crypto_blake2b(hash, sizeof(hash), reinterpret_cast<const uint8_t *>(publicKey.constData()),
                   size_t(publicKey.size()));
    return QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(hash), 8).toHex());
}

bool saveKeyPairFile(const QString &path, const KeyPair &kp, const QString &passphrase, QString *error, int kdfBlocks,
                     int kdfIterations)
{
    if (!kp.isValid()) {
        return fail(error, tr("无效的 Ed25519 密钥对"));
    }

    QJsonObject root{
        {QStringLiteral("format"), QLatin1String(kKeyFileFormatId)},
        {QStringLiteral("publicKey"), QString::fromLatin1(kp.publicKey.toBase64())},
        {QStringLiteral("keyFingerprint"), kp.fingerprint},
    };

    if (!passphrase.isEmpty()) {
        uint8_t salt[16]{};
        uint8_t nonce[24]{};
        uint8_t key[32]{};
        uint8_t mac[16]{};
        uint8_t ct[64]{};
        const auto wipeGuard = qScopeGuard([&]() {
            crypto_wipe(key, sizeof(key));
            crypto_wipe(ct, sizeof(ct));
        });
        fillRandomBytes(salt, sizeof(salt));
        fillRandomBytes(nonce, sizeof(nonce));
        if (!deriveArgon2Key(passphrase, salt, kdfBlocks, kdfIterations, key, error)) {
            return false;
        }
        const QByteArray saltBytes(reinterpret_cast<const char *>(salt), sizeof(salt));
        const QByteArray nonceBytes(reinterpret_cast<const char *>(nonce), sizeof(nonce));
        const QByteArray aad = buildKeyFileAad(kp.publicKey, kdfBlocks, kdfIterations, saltBytes, nonceBytes);
        crypto_aead_lock(ct, mac, key, nonce, reinterpret_cast<const uint8_t *>(aad.constData()), size_t(aad.size()),
                         reinterpret_cast<const uint8_t *>(kp.secretKey.constData()), size_t(kp.secretKey.size()));

        root.insert(QStringLiteral("encrypted"), true);
        root.insert(QStringLiteral("kdf"),
                    QJsonObject{
                        {QStringLiteral("alg"), QStringLiteral("argon2id")},
                        {QStringLiteral("nbBlocks"), kdfBlocks},
                        {QStringLiteral("nbIterations"), kdfIterations},
                        {QStringLiteral("salt"), QString::fromLatin1(saltBytes.toBase64())},
                    });
        root.insert(QStringLiteral("aead"),
                    QJsonObject{
                        {QStringLiteral("alg"), QStringLiteral("xchacha20-poly1305")},
                        {QStringLiteral("nonce"), QString::fromLatin1(nonceBytes.toBase64())},
                        {QStringLiteral("mac"),
                         QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(mac), sizeof(mac)).toBase64())},
                    });
        root.insert(QStringLiteral("secretKey"),
                    QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(ct), sizeof(ct)).toBase64()));
    } else {
        root.insert(QStringLiteral("encrypted"), false);
        root.insert(QStringLiteral("secretKey"), QString::fromLatin1(kp.secretKey.toBase64()));
    }

    const QString parentDir = QFileInfo(path).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        return fail(error, tr("无法创建密钥目录：%1").arg(QDir::toNativeSeparators(parentDir)));
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(error, tr("无法写入 %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
    }
#if !defined(Q_OS_WIN)
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    QByteArray jsonBytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    const auto jsonWipe = qScopeGuard([&]() { wipeByteArray(jsonBytes); });
    if (file.write(jsonBytes) != jsonBytes.size() || !file.commit()) {
        return fail(error, tr("保存密钥文件失败：%1").arg(file.errorString()));
    }
#if !defined(Q_OS_WIN)
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    return true;
}

bool loadKeyPairFile(const QString &path, const QString &passphrase, KeyPair *out, QString *error)
{
    QByteArray raw;
    if (!readBoundedFile(path, kMaxKeyFileBytes, &raw, error)) {
        return false;
    }
    const auto rawWipe = qScopeGuard([&]() { wipeByteArray(raw); });

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return fail(error, tr("密钥文件 JSON 格式无效"));
    }
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("format")).toString() != QLatin1String(kKeyFileFormatId)) {
        return fail(error, tr("不支持的密钥文件格式"));
    }
    const auto publicKey = decodeStrictBase64(root.value(QStringLiteral("publicKey")), 32);
    if (!publicKey) {
        return fail(error, tr("密钥文件中的公钥无效"));
    }
    const QString fp = publicKeyFingerprint(*publicKey);
    if (root.value(QStringLiteral("keyFingerprint")).toString() != fp) {
        return fail(error, tr("密钥文件指纹与公钥不匹配"));
    }
    const QJsonValue encVal = root.value(QStringLiteral("encrypted"));
    if (!encVal.isBool()) {
        return fail(error, tr("密钥文件缺少有效的 encrypted 标记"));
    }
    const bool encrypted = encVal.toBool();
    auto storedSecret = decodeStrictBase64(root.value(QStringLiteral("secretKey")), 64);
    if (!storedSecret) {
        return fail(error, tr("密钥文件中的私钥数据无效"));
    }
    const auto storedWipe = qScopeGuard([&]() { wipeByteArray(*storedSecret); });

    QByteArray secretBytes(64, Qt::Uninitialized);
    const auto secretWipe = qScopeGuard([&]() { wipeByteArray(secretBytes); });

    if (encrypted) {
        if (passphrase.isEmpty()) {
            return fail(error, tr("密钥文件受口令保护，请输入解锁口令"));
        }
        const QJsonObject kdfObj = root.value(QStringLiteral("kdf")).toObject();
        const QJsonObject aeadObj = root.value(QStringLiteral("aead")).toObject();
        if (kdfObj.value(QStringLiteral("alg")).toString() != QLatin1String("argon2id") ||
            aeadObj.value(QStringLiteral("alg")).toString() != QLatin1String("xchacha20-poly1305")) {
            return fail(error, tr("密钥文件加密参数无效"));
        }
        qint64 nbBlocks = 0;
        qint64 nbIterations = 0;
        if (!isStrictInt(kdfObj.value(QStringLiteral("nbBlocks")), &nbBlocks) || nbBlocks < MinKdfBlocks ||
            nbBlocks > MaxKdfBlocks || !isStrictInt(kdfObj.value(QStringLiteral("nbIterations")), &nbIterations) ||
            nbIterations < MinKdfIterations || nbIterations > MaxKdfIterations) {
            return fail(error, tr("密钥文件 KDF 参数超出允许范围"));
        }
        const auto salt = decodeStrictBase64(kdfObj.value(QStringLiteral("salt")), 16);
        const auto nonce = decodeStrictBase64(aeadObj.value(QStringLiteral("nonce")), 24);
        const auto mac = decodeStrictBase64(aeadObj.value(QStringLiteral("mac")), 16);
        if (!salt || !nonce || !mac) {
            return fail(error, tr("密钥文件加密盐值、nonce 或 mac 无效"));
        }

        uint8_t key[32]{};
        const auto keyWipe = qScopeGuard([&]() { crypto_wipe(key, sizeof(key)); });
        if (!deriveArgon2Key(passphrase, reinterpret_cast<const uint8_t *>(salt->constData()),
                             static_cast<int>(nbBlocks), static_cast<int>(nbIterations), key, error)) {
            return false;
        }
        const QByteArray aad =
            buildKeyFileAad(*publicKey, static_cast<int>(nbBlocks), static_cast<int>(nbIterations), *salt, *nonce);
        if (crypto_aead_unlock(reinterpret_cast<uint8_t *>(secretBytes.data()),
                               reinterpret_cast<const uint8_t *>(mac->constData()), key,
                               reinterpret_cast<const uint8_t *>(nonce->constData()),
                               reinterpret_cast<const uint8_t *>(aad.constData()), size_t(aad.size()),
                               reinterpret_cast<const uint8_t *>(storedSecret->constData()),
                               size_t(storedSecret->size())) != 0) {
            return fail(error, tr("密钥口令错误或密钥文件已损坏"));
        }
    } else {
        std::memcpy(secretBytes.data(), storedSecret->constData(), 64);
    }

    QByteArray derivedPk;
    if (!deriveAndVerifyPublicKey(secretBytes, &derivedPk) ||
        crypto_verify32(reinterpret_cast<const uint8_t *>(derivedPk.constData()),
                        reinterpret_cast<const uint8_t *>(publicKey->constData())) != 0) {
        return fail(error, tr("私钥派生的公钥与密钥文件不匹配"));
    }

    if (out) {
        KeyPair kp;
        kp.secretKey = QByteArray(secretBytes.constData(), secretBytes.size());
        kp.publicKey = *publicKey;
        kp.fingerprint = fp;
        *out = std::move(kp);
    }
    return true;
}

bool isSealedProjectPath(const QString &path)
{
    if (path.trimmed().isEmpty()) {
        return false;
    }
    if (path.endsWith(QLatin1String(".uidpk"), Qt::CaseInsensitive)) {
        return true;
    }
    QByteArray bytes;
    if (!readBoundedFile(path, MaxEnvelopeFileBytes, &bytes, nullptr)) {
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    const QJsonObject root = doc.object();
    return root.value(QStringLiteral("format")).toString() == QLatin1String(FormatId) &&
           root.value(QStringLiteral("signature")).isString();
}

bool peekHeader(const QString &path, HeaderInfo *out, QString *error)
{
    QByteArray bytes;
    if (!readBoundedFile(path, MaxEnvelopeFileBytes, &bytes, error)) {
        return false;
    }
    return peekHeaderFromBytes(bytes, out, error);
}

bool peekHeaderFromBytes(const QByteArray &bytes, HeaderInfo *out, QString *error)
{
    ParsedEnvelope parsed;
    if (!parseEnvelopeBytes(bytes, false, &parsed, error)) {
        return false;
    }
    if (out) {
        *out = std::move(parsed.header);
    }
    return true;
}

bool verifyEnvelopeHeader(const QString &path, HeaderInfo *out, QString *error, const QByteArray &expectedPublicKey)
{
    QByteArray bytes;
    if (!readBoundedFile(path, MaxEnvelopeFileBytes, &bytes, error)) {
        return false;
    }
    return verifyEnvelopeHeaderFromBytes(bytes, out, error, expectedPublicKey);
}

bool verifyEnvelopeHeaderFromBytes(const QByteArray &bytes, HeaderInfo *out, QString *error,
                                   const QByteArray &expectedPublicKey)
{
    ParsedEnvelope parsed;
    if (!parseEnvelopeBytes(bytes, true, &parsed, error)) {
        return false;
    }
    if (!verifyParsedEnvelope(parsed, expectedPublicKey, nullptr, error)) {
        return false;
    }
    if (out) {
        *out = std::move(parsed.header);
    }
    return true;
}

bool sealProjectToBytes(const Project &project, const SealOptions &opts, QByteArray *outBytes, QString *error,
                        QByteArray *usedPublicKeyOut)
{
    if (!outBytes) {
        return fail(error, tr("输出缓冲区无效"));
    }

    const QJsonObject projectJson = project.toJson();
    if (!Project::validate(projectJson, error)) {
        return false;
    }

    if (opts.protection == Protection::PassphraseAead) {
        if (opts.passphrase.isEmpty()) {
            return fail(error, tr("口令保护模式需要提供非空解锁口令"));
        }
        if (opts.kdfBlocks < MinKdfBlocks || opts.kdfBlocks > MaxKdfBlocks) {
            return fail(error, tr("KDF 内存块数超出允许范围"));
        }
        if (opts.kdfIterations < MinKdfIterations || opts.kdfIterations > MaxKdfIterations) {
            return fail(error, tr("KDF 迭代次数超出允许范围"));
        }
    }

    KeyPair ephemeral;
    QByteArray signingSk;
    QByteArray publicKey;
    const auto skWipe = qScopeGuard([&]() { wipeByteArray(signingSk); });
    if (opts.signingSecretKey.isEmpty()) {
        ephemeral = generateKeyPair();
        signingSk = QByteArray(ephemeral.secretKey.constData(), ephemeral.secretKey.size());
        publicKey = ephemeral.publicKey;
    } else {
        if (!deriveAndVerifyPublicKey(opts.signingSecretKey, &publicKey)) {
            return fail(error, tr("无效的 Ed25519 签名私钥"));
        }
        signingSk = QByteArray(opts.signingSecretKey.constData(), opts.signingSecretKey.size());
    }

    QJsonObject embeddedFiles;
    if (opts.embedRelativeAssets && !project.assetBaseDir().isEmpty()) {
        if (!buildEmbeddedFiles(project, &embeddedFiles, error)) {
            return false;
        }
    }

    QJsonObject bundleObj{{QStringLiteral("project"), projectJson}};
    if (!embeddedFiles.isEmpty()) {
        bundleObj.insert(QStringLiteral("embeddedFiles"), embeddedFiles);
    }
    const QByteArray bundleBytes = QJsonDocument(bundleObj).toJson(QJsonDocument::Compact);
    if (bundleBytes.isEmpty() || bundleBytes.size() > MaxUncompressedPayloadBytes) {
        return fail(error, tr("运行包载荷数据超过允许上限 (32 MiB)"));
    }

    const RuntimePolicy normalizedPolicy = RuntimePolicy::fromJson(project.runtimePolicy);
    const QJsonObject policyJson = normalizedPolicy.toJson();
    const QString sealedAtUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    const QString keyFingerprint = publicKeyFingerprint(publicKey);
    const QString encoding = QLatin1String(kRawPayloadEncoding);

    QString kdfAlg;
    int kdfBlocks = 0;
    int kdfIterations = 0;
    QByteArray kdfSalt;
    QString aeadAlg;
    QByteArray aeadNonce;
    QByteArray aeadSealSeed;

    if (opts.protection == Protection::SealedAead) {
        aeadAlg = QStringLiteral("xchacha20-poly1305");
        aeadNonce.resize(24);
        aeadSealSeed.resize(32);
        fillRandomBytes(reinterpret_cast<uint8_t *>(aeadNonce.data()), 24);
        fillRandomBytes(reinterpret_cast<uint8_t *>(aeadSealSeed.data()), 32);
    } else if (opts.protection == Protection::PassphraseAead) {
        kdfAlg = QStringLiteral("argon2id");
        kdfBlocks = opts.kdfBlocks;
        kdfIterations = opts.kdfIterations;
        kdfSalt.resize(16);
        aeadAlg = QStringLiteral("xchacha20-poly1305");
        aeadNonce.resize(24);
        fillRandomBytes(reinterpret_cast<uint8_t *>(kdfSalt.data()), 16);
        fillRandomBytes(reinterpret_cast<uint8_t *>(aeadNonce.data()), 24);
    }

    const QByteArray headerAad =
        buildHeaderAad(opts.protection, opts.publisher, sealedAtUtc, project.appName, policyJson, publicKey, kdfAlg,
                       kdfBlocks, kdfIterations, kdfSalt, aeadAlg, aeadNonce, aeadSealSeed, encoding,
                       bundleBytes.size());

    QByteArray payloadBytes;
    QByteArray aeadMac;

    if (opts.protection == Protection::Signed) {
        payloadBytes = bundleBytes;
    } else {
        uint8_t aeadKey[32]{};
        const auto keyWipe = qScopeGuard([&]() { crypto_wipe(aeadKey, sizeof(aeadKey)); });

        if (opts.protection == Protection::SealedAead) {
            QByteArray kdfMsg;
            kdfMsg.reserve(aeadSealSeed.size() + publicKey.size() + headerAad.size());
            kdfMsg.append(aeadSealSeed);
            kdfMsg.append(publicKey);
            kdfMsg.append(headerAad);
            crypto_blake2b_keyed(aeadKey, sizeof(aeadKey), kSealedAeadDomainKey, sizeof(kSealedAeadDomainKey),
                                 reinterpret_cast<const uint8_t *>(kdfMsg.constData()), size_t(kdfMsg.size()));
        } else {
            if (!deriveArgon2Key(opts.passphrase, reinterpret_cast<const uint8_t *>(kdfSalt.constData()), kdfBlocks,
                                 kdfIterations, aeadKey, error)) {
                return false;
            }
        }

        payloadBytes.resize(bundleBytes.size());
        aeadMac.resize(16);
        crypto_aead_lock(reinterpret_cast<uint8_t *>(payloadBytes.data()),
                         reinterpret_cast<uint8_t *>(aeadMac.data()), aeadKey,
                         reinterpret_cast<const uint8_t *>(aeadNonce.constData()),
                         reinterpret_cast<const uint8_t *>(headerAad.constData()), size_t(headerAad.size()),
                         reinterpret_cast<const uint8_t *>(bundleBytes.constData()), size_t(bundleBytes.size()));
    }

    const QByteArray signingMsg = buildSigningMessage(headerAad, aeadMac, payloadBytes);
    uint8_t signature[64]{};
    crypto_ed25519_sign(signature, reinterpret_cast<const uint8_t *>(signingSk.constData()),
                        reinterpret_cast<const uint8_t *>(signingMsg.constData()), size_t(signingMsg.size()));

    QJsonObject envelope{
        {QStringLiteral("format"), QLatin1String(FormatId)},
        {QStringLiteral("protection"), protectionToId(opts.protection)},
        {QStringLiteral("publisher"), opts.publisher},
        {QStringLiteral("sealedAtUtc"), sealedAtUtc},
        {QStringLiteral("appName"), project.appName},
        {QStringLiteral("runtimePolicy"), policyJson},
        {QStringLiteral("publicKey"), QString::fromLatin1(publicKey.toBase64())},
        {QStringLiteral("keyFingerprint"), keyFingerprint},
        {QStringLiteral("encoding"), encoding},
        {QStringLiteral("uncompressedBytes"), bundleBytes.size()},
        {QStringLiteral("payload"), QString::fromLatin1(payloadBytes.toBase64())},
        {QStringLiteral("signature"),
         QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(signature), sizeof(signature)).toBase64())},
    };

    if (opts.protection == Protection::PassphraseAead) {
        envelope.insert(QStringLiteral("kdf"),
                        QJsonObject{
                            {QStringLiteral("alg"), kdfAlg},
                            {QStringLiteral("nbBlocks"), kdfBlocks},
                            {QStringLiteral("nbIterations"), kdfIterations},
                            {QStringLiteral("salt"), QString::fromLatin1(kdfSalt.toBase64())},
                        });
    }
    if (opts.protection != Protection::Signed) {
        QJsonObject aeadObj{
            {QStringLiteral("alg"), aeadAlg},
            {QStringLiteral("nonce"), QString::fromLatin1(aeadNonce.toBase64())},
            {QStringLiteral("mac"), QString::fromLatin1(aeadMac.toBase64())},
        };
        if (opts.protection == Protection::SealedAead) {
            aeadObj.insert(QStringLiteral("sealSeed"), QString::fromLatin1(aeadSealSeed.toBase64()));
        }
        envelope.insert(QStringLiteral("aead"), aeadObj);
    }

    const QByteArray encoded = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
    if (encoded.size() > MaxEnvelopeFileBytes) {
        return fail(error, tr("生成的运行包超过最大允许体积 (48 MiB)"));
    }

    *outBytes = encoded;
    if (usedPublicKeyOut) {
        *usedPublicKeyOut = publicKey;
    }
    return true;
}

bool sealProjectToFile(const Project &project, const QString &path, const SealOptions &opts, QString *error,
                       QByteArray *usedPublicKeyOut)
{
    QByteArray encoded;
    if (!sealProjectToBytes(project, opts, &encoded, error, usedPublicKeyOut)) {
        return false;
    }
    const QString parentDir = QFileInfo(path).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        return fail(error, tr("无法创建输出目录：%1").arg(QDir::toNativeSeparators(parentDir)));
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(error, tr("无法写入 %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
    }
    if (file.write(encoded) != encoded.size() || !file.commit()) {
        return fail(error, tr("保存运行包失败：%1").arg(file.errorString()));
    }
    return true;
}

bool openSealedProject(const QString &path, const QString &passphrase, OpenedPackage *out, QString *error,
                       const QByteArray &expectedPublicKey)
{
    QByteArray bytes;
    if (!readBoundedFile(path, MaxEnvelopeFileBytes, &bytes, error)) {
        return false;
    }
    return openSealedProjectFromBytes(bytes, passphrase, out, error, expectedPublicKey, path);
}

bool openSealedProjectFromBytes(const QByteArray &bytes, const QString &passphrase, OpenedPackage *out, QString *error,
                                const QByteArray &expectedPublicKey, const QString &sourcePath)
{
    // Step 1: Parse & validate header and exact payload size bounds before any crypto or JSON parsing.
    ParsedEnvelope parsed;
    if (!parseEnvelopeBytes(bytes, true, &parsed, error)) {
        return false;
    }

    // Step 2 & 3: Check pinned expected public key and verify Ed25519 signature FIRST, before Argon2 or AEAD decrypt.
    QByteArray headerAad;
    if (!verifyParsedEnvelope(parsed, expectedPublicKey, &headerAad, error)) {
        return false;
    }

    // Step 4: Verify exact payload size bound before decrypting or parsing JSON (zero compression / zero zip-bomb risk).
    if (parsed.payloadBytes.size() != parsed.header.uncompressedBytes ||
        parsed.payloadBytes.size() > MaxUncompressedPayloadBytes) {
        return fail(error, tr("运行包载荷长度与头部声明不匹配或超出上限"));
    }

    // Decrypt AEAD payload (if protected), wiping derived keys immediately.
    QByteArray uncompressed;
    if (parsed.header.protection == Protection::Signed) {
        uncompressed = parsed.payloadBytes;
    } else {
        uint8_t aeadKey[32]{};
        const auto keyWipe = qScopeGuard([&]() { crypto_wipe(aeadKey, sizeof(aeadKey)); });

        if (parsed.header.protection == Protection::SealedAead) {
            QByteArray kdfMsg;
            kdfMsg.reserve(parsed.aeadSealSeed.size() + parsed.header.publicKey.size() + headerAad.size());
            kdfMsg.append(parsed.aeadSealSeed);
            kdfMsg.append(parsed.header.publicKey);
            kdfMsg.append(headerAad);
            crypto_blake2b_keyed(aeadKey, sizeof(aeadKey), kSealedAeadDomainKey, sizeof(kSealedAeadDomainKey),
                                 reinterpret_cast<const uint8_t *>(kdfMsg.constData()), size_t(kdfMsg.size()));
        } else {
            if (passphrase.isEmpty()) {
                return fail(error, tr("此运行包需要解锁口令"));
            }
            if (!deriveArgon2Key(passphrase, reinterpret_cast<const uint8_t *>(parsed.kdfSalt.constData()),
                                 parsed.header.kdfBlocks, parsed.header.kdfIterations, aeadKey, error)) {
                return false;
            }
        }

        uncompressed.resize(parsed.payloadBytes.size());
        if (crypto_aead_unlock(reinterpret_cast<uint8_t *>(uncompressed.data()),
                               reinterpret_cast<const uint8_t *>(parsed.aeadMac.constData()), aeadKey,
                               reinterpret_cast<const uint8_t *>(parsed.aeadNonce.constData()),
                               reinterpret_cast<const uint8_t *>(headerAad.constData()), size_t(headerAad.size()),
                               reinterpret_cast<const uint8_t *>(parsed.payloadBytes.constData()),
                               size_t(parsed.payloadBytes.size())) != 0) {
            return fail(error, parsed.header.protection == Protection::PassphraseAead
                                   ? tr("解锁口令错误或密文校验失败")
                                   : tr("运行包密文完整性校验失败"));
        }
    }

    if (uncompressed.isEmpty() || uncompressed.size() != parsed.header.uncompressedBytes) {
        return fail(error, tr("运行包载荷长度校验失败"));
    }

    // Step 6: Parse bundle JSON, validate Project, and strictly assert runtimePolicy matches header.
    QJsonParseError bundleErr{};
    const QJsonDocument bundleDoc = QJsonDocument::fromJson(uncompressed, &bundleErr);
    if (bundleErr.error != QJsonParseError::NoError || !bundleDoc.isObject()) {
        return fail(error, tr("运行包内部工程 JSON 格式无效"));
    }
    const QJsonObject bundleObj = bundleDoc.object();
    const QJsonValue projectVal = bundleObj.value(QStringLiteral("project"));
    if (!projectVal.isObject()) {
        return fail(error, tr("运行包缺少有效的工程对象"));
    }
    const QJsonValue embeddedVal = bundleObj.value(QStringLiteral("embeddedFiles"));
    if (!embeddedVal.isUndefined() && !embeddedVal.isNull() && !embeddedVal.isObject()) {
        return fail(error, tr("运行包嵌入资源表格式无效"));
    }

    const QString previousProjectDir = SvgWidgetPackRegistry::instance().activeProjectDir();
    const QString previousPluginProjectDir = SidecarPluginRegistry::instance().activeProjectDir();
    if (!sourcePath.isEmpty()) {
        SvgWidgetPackRegistry::instance().discoverPacksForProjectPath(sourcePath);
        SidecarPluginRegistry::instance().discoverPluginsForProjectPath(sourcePath);
    }
    const auto restoreRegistries = [&]() {
        if (!sourcePath.isEmpty()) {
            SvgWidgetPackRegistry::instance().discoverPacksForProjectDir(previousProjectDir);
            SidecarPluginRegistry::instance().discoverPluginsForProjectDir(previousPluginProjectDir);
        }
    };

    Project project;
    if (!Project::fromJson(projectVal.toObject(), &project, error)) {
        restoreRegistries();
        return false;
    }

    if (RuntimePolicy::fromJson(project.runtimePolicy) != parsed.header.runtimePolicy) {
        restoreRegistries();
        return fail(error, tr("运行包头部与正文运行策略不一致，拒绝加载"));
    }

    if (!sourcePath.isEmpty()) {
        project.filePath = QFileInfo(sourcePath).absoluteFilePath();
    }

    // Step 7: Safely extract embedded relative assets into an owned QTemporaryDir.
    std::shared_ptr<QTemporaryDir> extractedDir;
    if (embeddedVal.isObject() && !embeddedVal.toObject().isEmpty()) {
        if (!extractEmbeddedFiles(embeddedVal.toObject(), &extractedDir, error)) {
            restoreRegistries();
            return false;
        }
        project.setAssetBaseDir(extractedDir->path());
    }

    if (out) {
        out->header = std::move(parsed.header);
        out->project = std::move(project);
        out->extractedAssetsDir = std::move(extractedDir);
    }
    return true;
}

} // namespace fhmi::SealedProject
