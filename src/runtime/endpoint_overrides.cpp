#include "runtime/endpoint_overrides.h"

#include "core/runtime_policy.h"
#include "runtime/data_recorder.h"
#include "runtime/runtime_context.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QLockFile>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>

namespace fhmi {

namespace {

QString &testBaseDirStorage()
{
    static QString dir;
    return dir;
}

bool isSecretKey(const QString &key)
{
    const QString lower = key.toLower();
    return lower.contains(QLatin1String("password")) || lower.contains(QLatin1String("passwd")) ||
           lower.contains(QLatin1String("pwd")) || lower.contains(QLatin1String("secret")) ||
           lower.contains(QLatin1String("token")) || lower.contains(QLatin1String("passphrase")) ||
           lower.contains(QLatin1String("apikey")) || lower.contains(QLatin1String("api_key")) ||
           lower.contains(QLatin1String("privatekey")) || lower.contains(QLatin1String("private_key")) ||
           lower == QLatin1String("pin") || lower.endsWith(QLatin1String("_pin")) ||
           lower.startsWith(QLatin1String("pin_")) || key.endsWith(QLatin1String("Pin"), Qt::CaseSensitive) ||
           key.endsWith(QLatin1String("PIN"), Qt::CaseSensitive);
}

QString sanitizeUrlString(const QString &value)
{
    if (!value.contains(QLatin1String("://"))) {
        return value;
    }
    QUrl url(value);
    if (!url.isValid() || url.scheme().isEmpty()) {
        return value;
    }
    bool modified = false;
    if (!url.userInfo().isEmpty() || !url.userName().isEmpty() || !url.password().isEmpty()) {
        url.setUserInfo(QString());
        modified = true;
    }
    if (url.hasQuery()) {
        QUrlQuery query(url);
        const auto items = query.queryItems(QUrl::FullyDecoded);
        QUrlQuery cleaned;
        bool queryModified = false;
        for (const auto &item : items) {
            const QString k = item.first.toLower();
            if (isSecretKey(item.first) || k == QLatin1String("key") || k == QLatin1String("auth") ||
                k == QLatin1String("sig") || k == QLatin1String("signature")) {
                queryModified = true;
                continue;
            }
            cleaned.addQueryItem(item.first, item.second);
        }
        if (queryModified) {
            url.setQuery(cleaned);
            modified = true;
        }
    }
    return modified ? url.toString(QUrl::FullyEncoded) : value;
}

QJsonValue stripSecretsValue(const QJsonValue &value)
{
    if (value.isObject()) {
        return EndpointOverrides::stripSecrets(value.toObject());
    }
    if (value.isArray()) {
        QJsonArray out;
        for (const QJsonValue &entry : value.toArray()) {
            out.append(stripSecretsValue(entry));
        }
        return out;
    }
    if (value.isString()) {
        return sanitizeUrlString(value.toString());
    }
    return value;
}

QString hashPrefix16(const QString &seed)
{
    return QString::fromLatin1(QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
}

QJsonObject readRootObject(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    return doc.isObject() ? doc.object() : QJsonObject{};
}

} // namespace

void EndpointOverrides::setBaseDirForTest(const QString &dir)
{
    testBaseDirStorage() = dir.trimmed();
}

QString EndpointOverrides::baseDir()
{
    if (!testBaseDirStorage().isEmpty()) {
        return testBaseDirStorage();
    }
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty()) {
        base = QDir::tempPath() + QStringLiteral("/FluentHMIStudio");
    }
    return base;
}

QString EndpointOverrides::safeDeploymentId(const QString &deploymentKey)
{
    const QString trimmed = deploymentKey.trimmed();
    const QString seed = trimmed.isEmpty() ? QStringLiteral("default") : trimmed;
    return QStringLiteral("dep_") + hashPrefix16(seed);
}

QString EndpointOverrides::deploymentDataDir(const QString &deploymentKey)
{
    return QDir(baseDir()).filePath(QStringLiteral("deployments/") + safeDeploymentId(deploymentKey));
}

QString EndpointOverrides::filePath(const QString &deploymentKey)
{
    return QDir(deploymentDataDir(deploymentKey)).filePath(QStringLiteral("endpoints.local.json"));
}

QString EndpointOverrides::readDeploymentIdFromDir(const QString &deploymentJsonDir)
{
    if (deploymentJsonDir.trimmed().isEmpty()) {
        return {};
    }
    const QString manifestPath = QDir(deploymentJsonDir).filePath(QStringLiteral("deployment.json"));
    const QJsonObject root = readRootObject(manifestPath);
    const QString direct = root.value(QStringLiteral("deploymentId")).toString().trimmed();
    if (!direct.isEmpty()) {
        return direct;
    }
    const QJsonObject depObj = root.value(QStringLiteral("deployment")).toObject();
    return depObj.value(QStringLiteral("deploymentId")).toString().trimmed();
}

QString EndpointOverrides::storageIdentityKey(const Project &project, const QString &deploymentDir)
{
    if (const QString logicId = project.logic.value(QStringLiteral("id")).toString().trimmed(); !logicId.isEmpty()) {
        return logicId;
    }
    if (const QString fromManifest = readDeploymentIdFromDir(deploymentDir); !fromManifest.isEmpty()) {
        return fromManifest;
    }
    const RuntimePolicy policy = RuntimePolicy::fromJson(project.runtimePolicy);
    if (const QString explicitId = policy.deployment.deploymentId.trimmed(); !explicitId.isEmpty()) {
        return explicitId;
    }
    if (project.filePath.isEmpty()) {
        return {};
    }
    const QString canonicalPath = QFileInfo(project.filePath).canonicalFilePath();
    return !canonicalPath.isEmpty() ? canonicalPath : project.filePath.trimmed();
}

QString EndpointOverrides::deploymentKey(const Project &project, const QString &deploymentJsonDir)
{
    if (const QString fromManifest = readDeploymentIdFromDir(deploymentJsonDir); !fromManifest.isEmpty()) {
        return fromManifest;
    }
    const RuntimePolicy policy = RuntimePolicy::fromJson(project.runtimePolicy);
    if (const QString explicitId = policy.deployment.deploymentId.trimmed(); !explicitId.isEmpty()) {
        return explicitId;
    }
    if (const QString logicId = project.logic.value(QStringLiteral("id")).toString().trimmed(); !logicId.isEmpty()) {
        return logicId;
    }
    const QString canonicalPath =
        project.filePath.isEmpty() ? QString() : QFileInfo(project.filePath).canonicalFilePath();
    const QString seed = !canonicalPath.isEmpty() ? canonicalPath : project.filePath.trimmed();
    return seed.isEmpty() ? QString() : hashPrefix16(seed);
}

QString EndpointOverrides::deploymentKey(const RuntimeContext *context)
{
    if (!context) {
        return {};
    }
    if (const QString fromManifest = readDeploymentIdFromDir(context->deploymentDir()); !fromManifest.isEmpty()) {
        return fromManifest;
    }
    if (const QString explicitId = context->runtimePolicy().deployment.deploymentId.trimmed(); !explicitId.isEmpty()) {
        return explicitId;
    }
    if (const QString propKey = context->property("fhmiDeploymentKey").toString().trimmed(); !propKey.isEmpty()) {
        return propKey;
    }
    if (const QString projKey = context->property("fhmiProjectDeploymentKey").toString().trimmed(); !projKey.isEmpty()) {
        return projKey;
    }
    return {};
}

QJsonObject EndpointOverrides::stripSecrets(const QJsonObject &obj)
{
    QJsonObject clean;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
        if (isSecretKey(it.key())) {
            continue;
        }
        clean.insert(it.key(), stripSecretsValue(it.value()));
    }
    return clean;
}

QJsonObject EndpointOverrides::loadCardOverride(const QString &deploymentKey, const QString &cardId)
{
    if (deploymentKey.trimmed().isEmpty() || cardId.trimmed().isEmpty()) {
        return {};
    }
    const QJsonObject root = readRootObject(filePath(deploymentKey));
    const QJsonObject cards = root.value(QStringLiteral("cards")).toObject();
    const QJsonValue entry = cards.value(cardId);
    return entry.isObject() ? stripSecrets(entry.toObject()) : QJsonObject{};
}

bool EndpointOverrides::saveCardOverride(const QString &deploymentKey, const QString &cardId,
                                         const QJsonObject &overrideObj)
{
    if (deploymentKey.trimmed().isEmpty() || cardId.trimmed().isEmpty()) {
        return false;
    }
    const QString path = filePath(deploymentKey);
    const QString dirPath = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(dirPath)) {
        return false;
    }
    QLockFile lock(QDir(dirPath).filePath(QStringLiteral("endpoints.local.lock")));
    lock.setStaleLockTime(10000);
    if (!lock.tryLock(3000)) {
        return false;
    }

    const QJsonObject existingRoot = readRootObject(path);
    const QJsonObject rawCards = existingRoot.value(QStringLiteral("cards")).toObject();
    QJsonObject cards;
    for (auto it = rawCards.constBegin(); it != rawCards.constEnd(); ++it) {
        if (it.value().isObject()) {
            const QJsonObject cleaned = stripSecrets(it.value().toObject());
            if (!cleaned.isEmpty()) {
                cards.insert(it.key(), cleaned);
            }
        }
    }
    const QJsonObject sanitized = stripSecrets(overrideObj);
    if (sanitized.isEmpty()) {
        cards.remove(cardId);
    } else {
        cards.insert(cardId, sanitized);
    }

    const QJsonObject root{
        {QStringLiteral("version"), 1},
        {QStringLiteral("deploymentId"), deploymentKey.trimmed()},
        {QStringLiteral("cards"), cards},
    };

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

bool EndpointOverrides::clearAll(const QString &deploymentKey)
{
    if (deploymentKey.trimmed().isEmpty()) {
        return false;
    }
    const QString path = filePath(deploymentKey);
    if (!QFileInfo::exists(path)) {
        return true;
    }
    const QString dirPath = QFileInfo(path).absolutePath();
    QLockFile lock(QDir(dirPath).filePath(QStringLiteral("endpoints.local.lock")));
    lock.setStaleLockTime(10000);
    if (!lock.tryLock(3000)) {
        return false;
    }
    return QFile::remove(path);
}

} // namespace fhmi
