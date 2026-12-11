#include "studio/update_release.h"

#include "monocypher-ed25519.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>

namespace fhmi::UpdateRelease {

namespace {

const QString GithubReleases = QStringLiteral("https://github.com/txp666/FluentHMI-Studio/releases/");

} // namespace

QString packageSuffix()
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("-macos-universal.zip");
#elif defined(Q_OS_WIN) && defined(Q_PROCESSOR_X86_64)
    return QStringLiteral("-windows-x64.zip");
#elif defined(Q_OS_LINUX) && defined(Q_PROCESSOR_X86_64)
    return QStringLiteral("-linux-x64.deb");
#elif defined(Q_OS_LINUX) && defined(Q_PROCESSOR_ARM_64)
    return QStringLiteral("-linux-arm64.deb");
#else
    return QString();
#endif
}

bool parse(const QByteArray &json, const QString &packageSuffix, ReleaseInfo *release, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error) {
            *error = message;
        }
        return false;
    };
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (!document.isObject()) {
        return fail(QCoreApplication::translate("fhmi", "发布信息不是有效的 JSON: %1").arg(parseError.errorString()));
    }
    const QJsonObject root = document.object();
    ReleaseInfo info;
    info.tag = root.value(QStringLiteral("tag_name")).toString();
    QString number = info.tag;
    if (number.startsWith(QLatin1Char('v')) || number.startsWith(QLatin1Char('V'))) {
        number.remove(0, 1);
    }
    qsizetype parsedUpTo = 0;
    info.version = QVersionNumber::fromString(number, &parsedUpTo);
    if (info.version.isNull() || parsedUpTo != number.size()) {
        return fail(QCoreApplication::translate("fhmi", "无法识别的版本号: %1").arg(info.tag));
    }
    info.notes = root.value(QStringLiteral("body")).toString();
    info.page = QUrl(root.value(QStringLiteral("html_url")).toString());

    const QJsonArray assets = root.value(QStringLiteral("assets")).toArray();
    const auto assetAt = [](const QJsonObject &object) {
        ReleaseAsset asset;
        asset.name = object.value(QStringLiteral("name")).toString();
        asset.url = QUrl(object.value(QStringLiteral("browser_download_url")).toString());
        asset.size = object.value(QStringLiteral("size")).toInteger();
        return asset;
    };
    if (!packageSuffix.isEmpty()) {
        for (const QJsonValue &value : assets) {
            const ReleaseAsset asset = assetAt(value.toObject());
            if (asset.name.endsWith(packageSuffix) && asset.url.isValid()) {
                info.package = asset;
                break;
            }
        }
    }
    if (!info.package.name.isEmpty()) {
        for (const QJsonValue &value : assets) {
            const ReleaseAsset asset = assetAt(value.toObject());
            if (asset.name == info.package.name + QStringLiteral(".sha256") && asset.url.isValid()) {
                info.checksum = asset;
                break;
            }
        }
    }
    *release = info;
    return true;
}

QUrl cosManifestUrl()
{
    return QUrl(QStringLiteral(FHMI_COS_BASE "/latest.json"));
}

QByteArray cosPublicKey()
{
    return QByteArray::fromHex(QByteArrayLiteral(FHMI_OTA_PUBLIC_KEY));
}

bool parseSigned(const QByteArray &json, const QString &packageSuffix, const QUrl &manifestUrl,
                 const QByteArray &publicKey, ReleaseInfo *release)
{
    if (json.size() > MaxCosManifestBytes || publicKey.size() != 32) {
        return false;
    }
    const QJsonObject envelope = QJsonDocument::fromJson(json).object();
    const auto decode = [&envelope](const QString &key) {
        return QByteArray::fromBase64Encoding(envelope.value(key).toString().toLatin1(),
                                              QByteArray::AbortOnBase64DecodingErrors);
    };
    const auto payload = decode(QStringLiteral("payload"));
    const auto signature = decode(QStringLiteral("signature"));
    if (!payload || !signature || signature.decoded.size() != 64 ||
        crypto_ed25519_check(reinterpret_cast<const uint8_t *>(signature.decoded.constData()),
                             reinterpret_cast<const uint8_t *>(publicKey.constData()),
                             reinterpret_cast<const uint8_t *>(payload.decoded.constData()),
                             size_t(payload.decoded.size())) != 0) {
        return false;
    }

    const QJsonObject root = QJsonDocument::fromJson(payload.decoded).object();
    static const QRegularExpression tagPattern(QStringLiteral(R"(\Av\d+\.\d+(?:\.\d+)?\z)"));
    const QString tag = root.value(QStringLiteral("tag_name")).toString();
    if (root.value(QStringLiteral("product")).toString() != QLatin1String("FluentHMI-Studio") ||
        !tagPattern.match(tag).hasMatch()) {
        return false;
    }

    ReleaseInfo info;
    info.tag = tag;
    qsizetype parsedUpTo = 0;
    info.version = QVersionNumber::fromString(tag.sliced(1), &parsedUpTo);
    if (info.version.isNull() || parsedUpTo != tag.size() - 1) {
        return false;
    }
    info.notes = root.value(QStringLiteral("body")).toString();
    info.page = QUrl(GithubReleases + QStringLiteral("tag/") + tag);
    if (!packageSuffix.isEmpty()) {
        const QString expected = QStringLiteral("FluentHMI-Studio-") + tag + packageSuffix;
        const QJsonArray assets = root.value(QStringLiteral("assets")).toArray();
        static const QRegularExpression shaPattern(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
        for (const auto &value : assets) {
            const auto asset = value.toObject();
            if (asset.value(QStringLiteral("name")).toString() != expected) {
                continue;
            }
            const auto sha = asset.value(QStringLiteral("sha256")).toString();
            const auto size = asset.value(QStringLiteral("size")).toInteger();
            if (info.hasPackage() || size <= 0 || !shaPattern.match(sha).hasMatch()) {
                return false;
            }
            const QString path = tag + QLatin1Char('/') + expected;
            info.package = {expected, manifestUrl.resolved(QUrl(QStringLiteral("releases/") + path)), size};
            info.fallbackPackage = QUrl(GithubReleases + QStringLiteral("download/") + path);
            info.signedDigest = sha.toLatin1();
        }
        if (!info.hasPackage()) {
            return false;
        }
    }
    *release = info;
    return true;
}

QString notesFor(const QString &notes, bool english)
{
    const QStringList lines = notes.split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (lines.at(i).trimmed() == QLatin1String("## English")) {
            const QStringList part = english ? lines.mid(i + 1) : lines.mid(0, i);
            return part.join(QLatin1Char('\n')).trimmed();
        }
    }
    return notes;
}

bool isNewer(const ReleaseInfo &release, const QString &current)
{
    return QVersionNumber::compare(release.version, QVersionNumber::fromString(current)) > 0;
}

QByteArray checksumFor(const QByteArray &checksumFile, const QString &fileName)
{
    // "<64 hex digits>  <name>", or "<hex> *<name>" for the binary marker some tools write.
    static const QRegularExpression line(QStringLiteral("^([0-9A-Fa-f]{64}) [ *](.+)$"));
    const QStringList lines = QString::fromUtf8(checksumFile).split(QLatin1Char('\n'));
    for (const QString &text : lines) {
        const QRegularExpressionMatch match = line.match(text.trimmed());
        if (match.hasMatch() && match.captured(2).trimmed() == fileName) {
            return match.captured(1).toLower().toLatin1();
        }
    }
    return QByteArray();
}

} // namespace fhmi::UpdateRelease
