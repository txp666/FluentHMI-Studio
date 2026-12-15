#pragma once

#include "core/project.h"

#include <QtCore/QDateTime>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>

#include <memory>

class QLockFile;

namespace fhmi {

// Per-session atomic recovery snapshots for DesignerPage. Each running Studio instance owns a
// unique session ID and lock file so parallel instances never collide, and orphaned snapshots from
// abnormal exits can be detected and restored on next launch.
class ProjectRecoveryStore
{
  public:
    struct RecoveryEntry
    {
        QString sessionId;
        QString filePath;
        QString lockPath;
        QString appName;
        QString sourceFilePath;
        qint64 sourceLastModifiedMs = 0;
        QDateTime savedAt;
    };

    explicit ProjectRecoveryStore(const QString &directory = {});
    ~ProjectRecoveryStore();

    ProjectRecoveryStore(const ProjectRecoveryStore &) = delete;
    ProjectRecoveryStore &operator=(const ProjectRecoveryStore &) = delete;

    void setDirectory(const QString &directory);
    QString directory() const { return m_directory; }
    QString sessionId() const { return m_sessionId; }

    bool saveSnapshot(const Project &project, const QJsonObject &projectJson, QString *error = nullptr);
    void clearCurrent();

    QList<RecoveryEntry> scanOrphaned() const;
    static bool loadProject(const RecoveryEntry &entry, Project *out, QString *error = nullptr);
    static void removeEntry(const RecoveryEntry &entry);

  private:
    QString snapshotFilePath() const;
    QString lockFilePath() const;
    bool ensureLocked(QString *error);

    QString m_directory;
    QString m_sessionId;
    std::unique_ptr<QLockFile> m_lock;
};

} // namespace fhmi
