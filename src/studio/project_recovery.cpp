#include "studio/project_recovery.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QLockFile>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QUuid>

#include <algorithm>

namespace fhmi {

namespace {

constexpr int kRecoverySchemaVersion = 1;
const QString kRecoverySuffix = QStringLiteral(".recovery.json");

QString defaultRecoveryDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
           QStringLiteral("/FluentHMI/recovery");
}

} // namespace

ProjectRecoveryStore::ProjectRecoveryStore(const QString &directory)
    : m_directory(directory.isEmpty() ? defaultRecoveryDirectory() : directory),
      m_sessionId(QUuid::createUuid().toString(QUuid::Id128))
{
}

ProjectRecoveryStore::~ProjectRecoveryStore()
{
    if (m_lock) {
        m_lock->unlock();
        m_lock.reset();
    }
}

void ProjectRecoveryStore::setDirectory(const QString &directory)
{
    const QString target = directory.isEmpty() ? defaultRecoveryDirectory() : directory;
    if (target == m_directory)
        return;
    clearCurrent();
    m_directory = target;
}

QString ProjectRecoveryStore::snapshotFilePath() const
{
    return QDir(m_directory).filePath(m_sessionId + kRecoverySuffix);
}

QString ProjectRecoveryStore::lockFilePath() const
{
    return QDir(m_directory).filePath(m_sessionId + QStringLiteral(".lock"));
}

bool ProjectRecoveryStore::ensureLocked(QString *error)
{
    if (!QDir().mkpath(m_directory)) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "无法创建自动恢复目录");
        return false;
    }
    if (m_lock && m_lock->isLocked())
        return true;
    auto lock = std::make_unique<QLockFile>(lockFilePath());
    lock->setStaleLockTime(0);
    if (!lock->tryLock(0)) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "无法锁定自动恢复会话");
        return false;
    }
    m_lock = std::move(lock);
    return true;
}

bool ProjectRecoveryStore::saveSnapshot(const Project &project, const QJsonObject &projectJson, QString *error)
{
    if (!ensureLocked(error))
        return false;

    qint64 sourceModifiedMs = 0;
    if (!project.filePath.isEmpty()) {
        const QFileInfo info(project.filePath);
        if (info.exists())
            sourceModifiedMs = info.lastModified().toMSecsSinceEpoch();
    }

    const QJsonObject envelope{
        {QStringLiteral("schemaVersion"), kRecoverySchemaVersion},
        {QStringLiteral("sessionId"), m_sessionId},
        {QStringLiteral("savedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {QStringLiteral("appName"), project.appName},
        {QStringLiteral("sourceFilePath"), project.filePath},
        {QStringLiteral("assetBaseDirOverride"), project.assetBaseDirOverride()},
        {QStringLiteral("sourceLastModifiedMs"), sourceModifiedMs},
        {QStringLiteral("project"), projectJson},
    };

    const QByteArray bytes = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
    QSaveFile file(snapshotFilePath());
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

void ProjectRecoveryStore::clearCurrent()
{
    QFile::remove(snapshotFilePath());
    if (m_lock) {
        m_lock->unlock();
        m_lock.reset();
    }
    QFile::remove(lockFilePath());
}

QList<ProjectRecoveryStore::RecoveryEntry> ProjectRecoveryStore::scanOrphaned() const
{
    QList<RecoveryEntry> entries;
    const QDir dir(m_directory);
    if (!dir.exists())
        return entries;

    const QStringList files = dir.entryList({QStringLiteral("*") + kRecoverySuffix}, QDir::Files);
    for (const QString &name : files) {
        if (!name.endsWith(kRecoverySuffix))
            continue;
        const QString sid = name.left(name.size() - kRecoverySuffix.size());
        if (sid.isEmpty() || sid == m_sessionId)
            continue;

        const QString lockPath = dir.filePath(sid + QStringLiteral(".lock"));
        if (QFileInfo::exists(lockPath)) {
            QLockFile probe(lockPath);
            probe.setStaleLockTime(0);
            if (!probe.tryLock(0))
                continue; // Live Studio instance owns this snapshot.
            probe.unlock();
        }

        const QString filePath = dir.filePath(name);
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly))
            continue;
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject())
            continue;
        const QJsonObject obj = doc.object();
        if (obj.value(QStringLiteral("schemaVersion")).toInt() != kRecoverySchemaVersion ||
            !obj.value(QStringLiteral("project")).isObject()) {
            continue;
        }

        RecoveryEntry entry;
        entry.sessionId = sid;
        entry.filePath = filePath;
        entry.lockPath = lockPath;
        entry.appName = obj.value(QStringLiteral("appName")).toString();
        entry.sourceFilePath = obj.value(QStringLiteral("sourceFilePath")).toString();
        entry.sourceLastModifiedMs = obj.value(QStringLiteral("sourceLastModifiedMs")).toInteger();
        entry.savedAt = QDateTime::fromString(obj.value(QStringLiteral("savedAt")).toString(), Qt::ISODateWithMs);
        if (!entry.savedAt.isValid())
            entry.savedAt = QFileInfo(filePath).lastModified().toUTC();
        entries.append(entry);
    }

    std::sort(entries.begin(), entries.end(), [](const RecoveryEntry &a, const RecoveryEntry &b) {
        return a.savedAt > b.savedAt;
    });
    return entries;
}

bool ProjectRecoveryStore::loadProject(const RecoveryEntry &entry, Project *out, QString *error)
{
    if (!out)
        return false;
    QFile file(entry.filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error)
            *error = parseError.errorString();
        return false;
    }
    const QJsonObject obj = doc.object();
    const QJsonValue projVal = obj.value(QStringLiteral("project"));
    if (!projVal.isObject()) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "恢复文件缺少工程内容");
        return false;
    }
    Project loaded;
    if (!Project::fromJsonForEditing(projVal.toObject(), &loaded, error))
        return false;
    loaded.filePath = entry.sourceFilePath;
    const QString assetBaseDirOverride = obj.value(QStringLiteral("assetBaseDirOverride")).toString();
    if (!assetBaseDirOverride.isEmpty())
        loaded.setAssetBaseDir(assetBaseDirOverride);
    *out = std::move(loaded);
    return true;
}

void ProjectRecoveryStore::removeEntry(const RecoveryEntry &entry)
{
    if (!entry.filePath.isEmpty())
        QFile::remove(entry.filePath);
    if (!entry.lockPath.isEmpty() && QFileInfo::exists(entry.lockPath)) {
        QLockFile probe(entry.lockPath);
        probe.setStaleLockTime(0);
        if (probe.tryLock(0))
            probe.unlock();
        QFile::remove(entry.lockPath);
    }
}

} // namespace fhmi
