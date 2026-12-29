#pragma once

#include <QtCore/QList>
#include <QtCore/QMetaType>
#include <QtCore/QObject>
#include <QtCore/QString>

#include <functional>
#include <memory>

class QThread;

namespace fhmi {

class AuditStoreWorker;

enum class WriteOutcome
{
    Submitted,
    Acknowledged,
    Verified,
    Rejected,
    Isolated,
    Denied,
    Failed,
    TimeoutUnknown
};

QString writeOutcomeToString(WriteOutcome outcome);
QString writeOutcomeLabel(WriteOutcome outcome);

struct AuditLogEntry
{
    qint64 id = 0;
    qint64 timestampMs = 0;
    QString operationId;
    QString actorRole;
    QString actorSource; // "UI", "Recipe", "Automation", "Parameter", "Access", "Kiosk"
    QString actionKind;
    QString target;
    QString oldValue;
    QString newValue;
    WriteOutcome outcome = WriteOutcome::Submitted;
    QString detail;
};

class AuditStore : public QObject
{
    Q_OBJECT
  public:
    explicit AuditStore(QObject *parent = nullptr);
    ~AuditStore() override;

    void configureProject(const QString &projectName, const QString &storageKey = {},
                          const QString &dbPathOverride = {});
    QString dbPath() const;
    QString nextOperationId();
    void record(const AuditLogEntry &entry);
    void flush();
    void setClock(std::function<qint64()> clock);
    void setBusyTimeoutMsForTest(int ms);

    static QList<AuditLogEntry> queryLogs(const QString &dbPath, const QString &search = {},
                                          const QString &roleFilter = {}, const QString &outcomeFilter = {},
                                          int limit = 1000, QString *error = nullptr);
    static qint64 countLogs(const QString &dbPath, const QString &search = {}, const QString &roleFilter = {},
                            const QString &outcomeFilter = {}, QString *error = nullptr);
    static bool exportCsv(const QString &dbPath, const QString &csvPath, const QString &search = {},
                          const QString &roleFilter = {}, const QString &outcomeFilter = {},
                          QString *error = nullptr);

  signals:
    void entryRecorded(const fhmi::AuditLogEntry &entry);
    void storageError(const QString &message);

  private:
    friend class AuditStoreWorker;
    struct SharedQueueState;

    qint64 nowEpochMs() const;
    void closeWorker();

    QString m_dbPath;
    QThread *m_thread = nullptr;
    AuditStoreWorker *m_worker = nullptr;
    std::shared_ptr<SharedQueueState> m_queue;
    bool m_open = false;
    quint64 m_storeGeneration = 0;
    QString m_sessionToken;
    quint64 m_operationSeq = 0;
    int m_busyTimeoutMs = 5000;
    std::function<qint64()> m_clock;
};

} // namespace fhmi

Q_DECLARE_METATYPE(fhmi::AuditLogEntry)
Q_DECLARE_METATYPE(QList<fhmi::AuditLogEntry>)
