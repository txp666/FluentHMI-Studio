#include "runtime/audit_store.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMetaObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtCore/QTimeZone>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlError>
#include <QtSql/QSqlQuery>

#include <algorithm>
#include <atomic>
#include <utility>

namespace fhmi {
namespace {

constexpr int kAuditFlushIntervalMs = 150;
constexpr qsizetype kAuditBatchThreshold = 64;
constexpr qsizetype kMaxPendingAuditEntries = 50000;

QString uniqueAuditConnectionName()
{
    return QStringLiteral("fhmi_audit_") + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString formatSqlError(const QSqlError &sqlError)
{
    const QString text = sqlError.text().trimmed();
    return text.isEmpty() ? QCoreApplication::translate("fhmi", "SQLite 未知错误") : text;
}

bool execSimple(QSqlDatabase &db, const QString &sql, QString *error = nullptr)
{
    QSqlQuery query(db);
    if (!query.exec(sql)) {
        if (error) {
            *error = formatSqlError(query.lastError());
        }
        return false;
    }
    return true;
}

bool ensureAuditSchema(QSqlDatabase &db, int busyTimeoutMs, QString *error)
{
    const QStringList statements = {
        QStringLiteral("PRAGMA journal_mode=WAL;"),
        QStringLiteral("PRAGMA synchronous=NORMAL;"),
        QStringLiteral("PRAGMA busy_timeout=%1;").arg(std::max(0, busyTimeoutMs)),
        QStringLiteral("CREATE TABLE IF NOT EXISTS audit_logs ("
                       "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                       "ts_ms INTEGER NOT NULL, "
                       "operation_id TEXT, "
                       "actor_role TEXT, "
                       "actor_source TEXT, "
                       "action_kind TEXT, "
                       "target TEXT, "
                       "old_value TEXT, "
                       "new_value TEXT, "
                       "outcome TEXT NOT NULL, "
                       "detail TEXT)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_audit_logs_ts "
                       "ON audit_logs(ts_ms DESC, id DESC)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_audit_logs_op "
                       "ON audit_logs(operation_id)"),
    };
    for (const QString &stmt : statements) {
        if (!execSimple(db, stmt, error)) {
            return false;
        }
    }
    return true;
}

WriteOutcome writeOutcomeFromString(QStringView text)
{
    if (text.compare(u"acknowledged", Qt::CaseInsensitive) == 0) {
        return WriteOutcome::Acknowledged;
    }
    if (text.compare(u"verified", Qt::CaseInsensitive) == 0) {
        return WriteOutcome::Verified;
    }
    if (text.compare(u"rejected", Qt::CaseInsensitive) == 0) {
        return WriteOutcome::Rejected;
    }
    if (text.compare(u"isolated", Qt::CaseInsensitive) == 0) {
        return WriteOutcome::Isolated;
    }
    if (text.compare(u"denied", Qt::CaseInsensitive) == 0) {
        return WriteOutcome::Denied;
    }
    if (text.compare(u"failed", Qt::CaseInsensitive) == 0) {
        return WriteOutcome::Failed;
    }
    if (text.compare(u"timeout_unknown", Qt::CaseInsensitive) == 0) {
        return WriteOutcome::TimeoutUnknown;
    }
    return WriteOutcome::Submitted;
}

QString formatTimestampCsv(qint64 tsMs)
{
    if (tsMs <= 0) {
        return {};
    }
    return QDateTime::fromMSecsSinceEpoch(tsMs, QTimeZone::systemTimeZone())
        .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

QString neutralizeCsvFormula(const QString &field)
{
    if (field.isEmpty()) {
        return field;
    }
    const QChar first = field.at(0);
    if (first == QLatin1Char('=') || first == QLatin1Char('+') || first == QLatin1Char('-') ||
        first == QLatin1Char('@') || first == QLatin1Char('\t') || first == QLatin1Char('\r')) {
        return QLatin1Char('\'') + field;
    }
    return field;
}

QString escapeCsvField(const QString &rawField)
{
    const QString field = neutralizeCsvFormula(rawField);
    bool needsQuote = false;
    for (QChar ch : field) {
        if (ch == QLatin1Char(',') || ch == QLatin1Char('"') || ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) {
            needsQuote = true;
            break;
        }
    }
    if (!needsQuote) {
        return field;
    }
    QString escaped = field;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QByteArray encodeCsvRow(const QStringList &fields)
{
    QStringList escaped;
    escaped.reserve(fields.size());
    for (const QString &field : fields) {
        escaped.append(escapeCsvField(field));
    }
    return (escaped.join(QLatin1Char(',')) + QStringLiteral("\r\n")).toUtf8();
}

void appendAuditFilters(QString &sql, QVariantList &binds, const QString &search, const QString &roleFilter,
                        const QString &outcomeFilter)
{
    const QString trimmedRole = roleFilter.trimmed();
    if (!trimmedRole.isEmpty()) {
        sql += QStringLiteral(" AND LOWER(actor_role) = LOWER(?)");
        binds.append(trimmedRole);
    }
    const QString trimmedOutcome = outcomeFilter.trimmed();
    if (!trimmedOutcome.isEmpty()) {
        sql += QStringLiteral(" AND LOWER(outcome) = LOWER(?)");
        binds.append(trimmedOutcome);
    }
    const QString trimmedSearch = search.trimmed();
    if (!trimmedSearch.isEmpty()) {
        sql += QStringLiteral(
            " AND (operation_id LIKE ? OR actor_role LIKE ? OR actor_source LIKE ? OR "
            "action_kind LIKE ? OR target LIKE ? OR old_value LIKE ? OR new_value LIKE ? OR "
            "detail LIKE ?)");
        const QString pattern = QLatin1Char('%') + trimmedSearch + QLatin1Char('%');
        for (int i = 0; i < 8; ++i) {
            binds.append(pattern);
        }
    }
}

bool hasAuditTable(QSqlDatabase &db, QString *error)
{
    QSqlQuery check(db);
    if (!check.exec(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='audit_logs'"))) {
        if (error) {
            *error = formatSqlError(check.lastError());
        }
        return false;
    }
    return check.next() && check.value(0).toInt() > 0;
}

} // namespace

struct AuditStore::SharedQueueState
{
    QMutex mutex;
    QList<AuditLogEntry> pending;
    std::atomic<bool> flushScheduled{false};
    std::atomic<bool> accepting{false};
};

class AuditStoreWorker : public QObject
{
    Q_OBJECT
  public:
    explicit AuditStoreWorker(std::shared_ptr<AuditStore::SharedQueueState> queue) : m_queue(std::move(queue)) {}

    ~AuditStoreWorker() override { closeInternal(); }

    bool open(const QString &dbPath, int busyTimeoutMs, QString *outError)
    {
        closeInternal();

        m_busyTimeoutMs = std::max(0, busyTimeoutMs);
        m_retryBackoffMs = 0;

        const QString parentDir = QFileInfo(dbPath).absolutePath();
        if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
            if (outError) {
                *outError = tr("无法创建审计数据库目录：%1").arg(parentDir);
            }
            return false;
        }

        m_connName = uniqueAuditConnectionName();
        m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connName);
        m_db.setDatabaseName(dbPath);
        if (!m_db.open()) {
            if (outError) {
                *outError = tr("无法打开审计数据库：%1").arg(formatSqlError(m_db.lastError()));
            }
            cleanupConnection();
            return false;
        }

        QString schemaErr;
        if (!ensureAuditSchema(m_db, m_busyTimeoutMs, &schemaErr)) {
            if (outError) {
                *outError = tr("初始化审计数据库表结构失败：%1").arg(schemaErr);
            }
            cleanupConnection();
            return false;
        }

        if (!m_flushTimer) {
            m_flushTimer = new QTimer(this);
            m_flushTimer->setSingleShot(true);
            connect(m_flushTimer, &QTimer::timeout, this, [this]() { flushNow(false, nullptr, false); });
        }

        m_open = true;
        return true;
    }

    void setBusyTimeoutMs(int ms)
    {
        m_busyTimeoutMs = std::max(0, ms);
        if (m_open && m_db.isValid() && m_db.isOpen()) {
            execSimple(m_db, QStringLiteral("PRAGMA busy_timeout=%1;").arg(m_busyTimeoutMs));
        }
    }

    void onProducerWake()
    {
        m_queue->flushScheduled.store(false);
        if (!m_open) {
            return;
        }
        qsizetype pendingCount = 0;
        {
            QMutexLocker lock(&m_queue->mutex);
            pendingCount = m_queue->pending.size();
        }
        if (pendingCount <= 0) {
            return;
        }
        if (pendingCount >= kAuditBatchThreshold && m_retryBackoffMs == 0) {
            flushNow(false, nullptr, false);
        } else if (m_flushTimer && !m_flushTimer->isActive()) {
            m_flushTimer->start(m_retryBackoffMs > 0 ? m_retryBackoffMs : kAuditFlushIntervalMs);
        }
    }

    void flushNow(bool checkpoint, QList<AuditLogEntry> *outPersisted, bool closing = false)
    {
        if (m_flushTimer) {
            m_flushTimer->stop();
        }
        if (!m_open) {
            return;
        }

        const auto retainFailedBatch = [&](QList<AuditLogEntry> &batch, const QString &errMsg) {
            for (AuditLogEntry &saved : batch) {
                saved.id = 0;
            }
            {
                QMutexLocker lock(&m_queue->mutex);
                if (!m_queue->pending.isEmpty()) {
                    batch.reserve(batch.size() + m_queue->pending.size());
                    for (AuditLogEntry &newer : m_queue->pending) {
                        batch.append(std::move(newer));
                    }
                }
                if (batch.size() > kMaxPendingAuditEntries) {
                    const qsizetype overflow = batch.size() - kMaxPendingAuditEntries;
                    batch.erase(batch.begin(), batch.begin() + overflow);
                }
                m_queue->pending.swap(batch);
            }
            emit storageError(tr("写入审计日志失败：%1").arg(errMsg));
            if (!closing && m_flushTimer) {
                m_retryBackoffMs = m_retryBackoffMs <= 0 ? 250 : std::min(m_retryBackoffMs * 2, 5000);
                m_flushTimer->start(m_retryBackoffMs);
            }
        };

        while (true) {
            QList<AuditLogEntry> batch;
            {
                QMutexLocker lock(&m_queue->mutex);
                if (m_queue->pending.isEmpty()) {
                    break;
                }
                batch.swap(m_queue->pending);
            }

            QString err;
            if (!execSimple(m_db, QStringLiteral("BEGIN IMMEDIATE"), &err)) {
                retainFailedBatch(batch, err);
                break;
            }

            bool ok = true;
            {
                QSqlQuery insert(m_db);
                if (!insert.prepare(QStringLiteral(
                        "INSERT INTO audit_logs(ts_ms, operation_id, actor_role, actor_source, action_kind, "
                        "target, old_value, new_value, outcome, detail) "
                        "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"))) {
                    err = formatSqlError(insert.lastError());
                    ok = false;
                } else {
                    for (AuditLogEntry &saved : batch) {
                        insert.bindValue(0, saved.timestampMs);
                        insert.bindValue(1, saved.operationId);
                        insert.bindValue(2, saved.actorRole);
                        insert.bindValue(3, saved.actorSource);
                        insert.bindValue(4, saved.actionKind);
                        insert.bindValue(5, saved.target);
                        insert.bindValue(6, saved.oldValue);
                        insert.bindValue(7, saved.newValue);
                        insert.bindValue(8, writeOutcomeToString(saved.outcome));
                        insert.bindValue(9, saved.detail);
                        if (!insert.exec()) {
                            err = formatSqlError(insert.lastError());
                            ok = false;
                            break;
                        }
                        saved.id = insert.lastInsertId().toLongLong();
                    }
                }
            }

            if (!ok) {
                execSimple(m_db, QStringLiteral("ROLLBACK"));
                retainFailedBatch(batch, err);
                break;
            }

            if (!execSimple(m_db, QStringLiteral("COMMIT"), &err)) {
                execSimple(m_db, QStringLiteral("ROLLBACK"));
                retainFailedBatch(batch, err);
                break;
            }

            m_retryBackoffMs = 0;

            if (outPersisted) {
                for (AuditLogEntry &saved : batch) {
                    outPersisted->append(std::move(saved));
                }
            } else {
                emit entriesPersisted(std::move(batch));
            }
        }

        if (checkpoint && m_db.isValid() && m_db.isOpen()) {
            execSimple(m_db, QStringLiteral("PRAGMA wal_checkpoint(PASSIVE);"));
        }
    }

    void close() { closeInternal(); }

  signals:
    void entriesPersisted(const QList<fhmi::AuditLogEntry> &entries);
    void storageError(const QString &message);

  private:
    void closeInternal()
    {
        if (m_flushTimer) {
            m_flushTimer->stop();
        }
        if (m_open) {
            flushNow(true, nullptr, true);
            if (m_flushTimer) {
                m_flushTimer->stop();
            }
            m_open = false;
        }
        m_retryBackoffMs = 0;
        {
            QMutexLocker lock(&m_queue->mutex);
            m_queue->pending.clear();
            m_queue->flushScheduled.store(false);
        }
        cleanupConnection();
    }

    void cleanupConnection()
    {
        if (m_db.isValid()) {
            if (m_db.isOpen()) {
                m_db.close();
            }
            m_db = QSqlDatabase();
        }
        if (!m_connName.isEmpty()) {
            QSqlDatabase::removeDatabase(m_connName);
            m_connName.clear();
        }
    }

    std::shared_ptr<AuditStore::SharedQueueState> m_queue;
    QTimer *m_flushTimer = nullptr;
    QSqlDatabase m_db;
    QString m_connName;
    int m_busyTimeoutMs = 5000;
    int m_retryBackoffMs = 0;
    bool m_open = false;
};

QString writeOutcomeToString(WriteOutcome outcome)
{
    switch (outcome) {
    case WriteOutcome::Submitted:
        return QStringLiteral("submitted");
    case WriteOutcome::Acknowledged:
        return QStringLiteral("acknowledged");
    case WriteOutcome::Verified:
        return QStringLiteral("verified");
    case WriteOutcome::Rejected:
        return QStringLiteral("rejected");
    case WriteOutcome::Isolated:
        return QStringLiteral("isolated");
    case WriteOutcome::Denied:
        return QStringLiteral("denied");
    case WriteOutcome::Failed:
        return QStringLiteral("failed");
    case WriteOutcome::TimeoutUnknown:
        return QStringLiteral("timeout_unknown");
    }
    return QStringLiteral("submitted");
}

QString writeOutcomeLabel(WriteOutcome outcome)
{
    switch (outcome) {
    case WriteOutcome::Submitted:
        return QCoreApplication::translate("fhmi", "已提交");
    case WriteOutcome::Acknowledged:
        return QCoreApplication::translate("fhmi", "已应答");
    case WriteOutcome::Verified:
        return QCoreApplication::translate("fhmi", "已校验");
    case WriteOutcome::Rejected:
        return QCoreApplication::translate("fhmi", "已拒绝");
    case WriteOutcome::Isolated:
        return QCoreApplication::translate("fhmi", "模拟隔离");
    case WriteOutcome::Denied:
        return QCoreApplication::translate("fhmi", "权限拒绝");
    case WriteOutcome::Failed:
        return QCoreApplication::translate("fhmi", "失败");
    case WriteOutcome::TimeoutUnknown:
        return QCoreApplication::translate("fhmi", "超时未知");
    }
    return QCoreApplication::translate("fhmi", "已提交");
}

AuditStore::AuditStore(QObject *parent)
    : QObject(parent), m_queue(std::make_shared<SharedQueueState>()),
      m_sessionToken(QUuid::createUuid().toString(QUuid::WithoutBraces).left(8))
{
    qRegisterMetaType<fhmi::AuditLogEntry>();
    qRegisterMetaType<QList<fhmi::AuditLogEntry>>();
}

AuditStore::~AuditStore() { closeWorker(); }

void AuditStore::configureProject(const QString &projectName, const QString &storageKey, const QString &dbPathOverride)
{
    closeWorker();
    ++m_storeGeneration;

    if (!dbPathOverride.trimmed().isEmpty()) {
        m_dbPath = dbPathOverride.trimmed();
    } else if (projectName.trimmed().isEmpty() && storageKey.trimmed().isEmpty()) {
        m_dbPath.clear();
        return;
    } else {
        QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (base.isEmpty()) {
            base = QDir::tempPath() + QStringLiteral("/FluentHMIStudio");
        }
        const QString seed = !storageKey.trimmed().isEmpty() ? storageKey.trimmed() : projectName.trimmed();
        const QString subDir =
            QString::fromLatin1(QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
        m_dbPath = QDir(base).filePath(QStringLiteral("audit/") + subDir + QStringLiteral("/audit.sqlite"));
    }

    m_queue = std::make_shared<SharedQueueState>();
    m_thread = new QThread;
    m_worker = new AuditStoreWorker(m_queue);
    m_worker->moveToThread(m_thread);
    const quint64 gen = m_storeGeneration;
    connect(
        m_worker, &AuditStoreWorker::entriesPersisted, this,
        [this, gen](const QList<fhmi::AuditLogEntry> &entries) {
            if (m_storeGeneration != gen) {
                return;
            }
            for (const AuditLogEntry &entry : entries) {
                emit entryRecorded(entry);
            }
        },
        Qt::QueuedConnection);
    connect(
        m_worker, &AuditStoreWorker::storageError, this,
        [this, gen](const QString &err) {
            if (m_storeGeneration == gen) {
                emit storageError(err);
            }
        },
        Qt::QueuedConnection);
    m_thread->start();

    bool opened = false;
    QString openErr;
    const int busyTimeoutMs = m_busyTimeoutMs;
    QMetaObject::invokeMethod(
        m_worker,
        [worker = m_worker, path = m_dbPath, busyTimeoutMs, &opened, &openErr]() {
            opened = worker->open(path, busyTimeoutMs, &openErr);
        },
        Qt::BlockingQueuedConnection);

    if (!opened) {
        m_thread->quit();
        m_thread->wait();
        delete m_worker;
        m_worker = nullptr;
        delete m_thread;
        m_thread = nullptr;
        if (!openErr.isEmpty()) {
            emit storageError(openErr);
        }
        return;
    }

    m_queue->accepting.store(true);
    m_open = true;
}

QString AuditStore::dbPath() const { return m_dbPath; }

QString AuditStore::nextOperationId()
{
    return QStringLiteral("op-%1-%2").arg(m_sessionToken).arg(++m_operationSeq);
}

void AuditStore::record(const AuditLogEntry &entry)
{
    if (!m_open || !m_worker || !m_queue || m_dbPath.isEmpty()) {
        return;
    }
    AuditLogEntry saved = entry;
    if (saved.timestampMs <= 0) {
        saved.timestampMs = nowEpochMs();
    }
    if (saved.operationId.trimmed().isEmpty()) {
        saved.operationId = nextOperationId();
    }

    {
        QMutexLocker lock(&m_queue->mutex);
        if (!m_queue->accepting.load()) {
            return;
        }
        m_queue->pending.append(std::move(saved));
        if (m_queue->pending.size() > kMaxPendingAuditEntries) {
            const qsizetype overflow = m_queue->pending.size() - kMaxPendingAuditEntries;
            m_queue->pending.erase(m_queue->pending.begin(), m_queue->pending.begin() + overflow);
        }
    }

    if (!m_queue->flushScheduled.exchange(true)) {
        QMetaObject::invokeMethod(
            m_worker, [worker = m_worker]() { worker->onProducerWake(); }, Qt::QueuedConnection);
    }
}

void AuditStore::flush()
{
    if (!m_open || !m_worker) {
        return;
    }
    QList<AuditLogEntry> persisted;
    QMetaObject::invokeMethod(
        m_worker, [worker = m_worker, &persisted]() { worker->flushNow(true, &persisted, false); },
        Qt::BlockingQueuedConnection);
    for (const AuditLogEntry &entry : std::as_const(persisted)) {
        emit entryRecorded(entry);
    }
}

void AuditStore::setClock(std::function<qint64()> clock) { m_clock = std::move(clock); }

void AuditStore::setBusyTimeoutMsForTest(int ms)
{
    m_busyTimeoutMs = std::max(0, ms);
    if (m_open && m_worker) {
        QMetaObject::invokeMethod(
            m_worker,
            [worker = m_worker, timeoutMs = m_busyTimeoutMs]() { worker->setBusyTimeoutMs(timeoutMs); },
            Qt::BlockingQueuedConnection);
    }
}

QList<AuditLogEntry> AuditStore::queryLogs(const QString &dbPath, const QString &search, const QString &roleFilter,
                                           const QString &outcomeFilter, int limit, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || !QFileInfo::exists(dbPath)) {
        return {};
    }

    QList<AuditLogEntry> result;
    const QString connName = uniqueAuditConnectionName();
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
        db.setDatabaseName(dbPath);
        if (!db.open()) {
            if (error) {
                *error = QCoreApplication::translate("fhmi", "无法打开审计数据库：%1")
                             .arg(formatSqlError(db.lastError()));
            }
        } else if (execSimple(db, QStringLiteral("PRAGMA busy_timeout=5000;"), error) &&
                   execSimple(db, QStringLiteral("PRAGMA query_only=ON;"), error) && hasAuditTable(db, error)) {
            QString sql = QStringLiteral(
                "SELECT id, ts_ms, operation_id, actor_role, actor_source, action_kind, target, "
                "old_value, new_value, outcome, detail "
                "FROM audit_logs WHERE 1=1");
            QVariantList binds;
            appendAuditFilters(sql, binds, search, roleFilter, outcomeFilter);
            const int effectiveLimit = std::clamp(limit <= 0 ? 1000 : limit, 1, 100000);
            sql += QStringLiteral(" ORDER BY ts_ms DESC, id DESC LIMIT ?");
            binds.append(effectiveLimit);

            QSqlQuery q(db);
            if (q.prepare(sql)) {
                for (const QVariant &bind : std::as_const(binds)) {
                    q.addBindValue(bind);
                }
                if (q.exec()) {
                    while (q.next()) {
                        AuditLogEntry row;
                        row.id = q.value(0).toLongLong();
                        row.timestampMs = q.value(1).toLongLong();
                        row.operationId = q.value(2).toString();
                        row.actorRole = q.value(3).toString();
                        row.actorSource = q.value(4).toString();
                        row.actionKind = q.value(5).toString();
                        row.target = q.value(6).toString();
                        row.oldValue = q.value(7).toString();
                        row.newValue = q.value(8).toString();
                        row.outcome = writeOutcomeFromString(q.value(9).toString());
                        row.detail = q.value(10).toString();
                        result.append(std::move(row));
                    }
                } else if (error) {
                    *error = formatSqlError(q.lastError());
                }
            } else if (error) {
                *error = formatSqlError(q.lastError());
            }
        }
        if (db.isOpen()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    return result;
}

qint64 AuditStore::countLogs(const QString &dbPath, const QString &search, const QString &roleFilter,
                             const QString &outcomeFilter, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || !QFileInfo::exists(dbPath)) {
        return 0;
    }

    qint64 total = 0;
    const QString connName = uniqueAuditConnectionName();
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
        db.setDatabaseName(dbPath);
        if (!db.open()) {
            if (error) {
                *error = QCoreApplication::translate("fhmi", "无法打开审计数据库：%1")
                             .arg(formatSqlError(db.lastError()));
            }
        } else if (execSimple(db, QStringLiteral("PRAGMA busy_timeout=5000;"), error) &&
                   execSimple(db, QStringLiteral("PRAGMA query_only=ON;"), error) && hasAuditTable(db, error)) {
            QString sql = QStringLiteral("SELECT COUNT(*) FROM audit_logs WHERE 1=1");
            QVariantList binds;
            appendAuditFilters(sql, binds, search, roleFilter, outcomeFilter);

            QSqlQuery q(db);
            if (q.prepare(sql)) {
                for (const QVariant &bind : std::as_const(binds)) {
                    q.addBindValue(bind);
                }
                if (q.exec() && q.next()) {
                    total = q.value(0).toLongLong();
                } else if (error) {
                    *error = formatSqlError(q.lastError());
                }
            } else if (error) {
                *error = formatSqlError(q.lastError());
            }
        }
        if (db.isOpen()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    return total;
}

bool AuditStore::exportCsv(const QString &dbPath, const QString &csvPath, const QString &search,
                           const QString &roleFilter, const QString &outcomeFilter, QString *error)
{
    if (error) {
        error->clear();
    }
    if (csvPath.trimmed().isEmpty()) {
        if (error) {
            *error = QCoreApplication::translate("fhmi", "导出文件路径不能为空");
        }
        return false;
    }

    const QString parentDir = QFileInfo(csvPath).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        if (error) {
            *error = QCoreApplication::translate("fhmi", "无法创建导出目录：%1").arg(parentDir);
        }
        return false;
    }

    QSaveFile file(csvPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) {
            *error = QCoreApplication::translate("fhmi", "无法打开导出文件：%1").arg(file.errorString());
        }
        return false;
    }

    const QStringList header = {
        QCoreApplication::translate("fhmi", "时间"),
        QCoreApplication::translate("fhmi", "操作 ID"),
        QCoreApplication::translate("fhmi", "角色"),
        QCoreApplication::translate("fhmi", "来源"),
        QCoreApplication::translate("fhmi", "动作"),
        QCoreApplication::translate("fhmi", "目标"),
        QCoreApplication::translate("fhmi", "旧值"),
        QCoreApplication::translate("fhmi", "新值"),
        QCoreApplication::translate("fhmi", "结果"),
        QCoreApplication::translate("fhmi", "详情"),
    };
    const QByteArray bom = QByteArray::fromHex("efbbbf");
    const QByteArray headerBytes = bom + encodeCsvRow(header);
    bool writeOk = file.write(headerBytes) == headerBytes.size();

    QString queryErr;
    if (writeOk && !dbPath.trimmed().isEmpty() && QFileInfo::exists(dbPath)) {
        const QString connName = uniqueAuditConnectionName();
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
            db.setDatabaseName(dbPath);
            if (!db.open()) {
                queryErr = QCoreApplication::translate("fhmi", "无法打开审计数据库：%1")
                               .arg(formatSqlError(db.lastError()));
            } else if (execSimple(db, QStringLiteral("PRAGMA busy_timeout=5000;"), &queryErr) &&
                       execSimple(db, QStringLiteral("PRAGMA query_only=ON;"), &queryErr) &&
                       hasAuditTable(db, &queryErr)) {
                QString sql = QStringLiteral(
                    "SELECT ts_ms, operation_id, actor_role, actor_source, action_kind, target, "
                    "old_value, new_value, outcome, detail "
                    "FROM audit_logs WHERE 1=1");
                QVariantList binds;
                appendAuditFilters(sql, binds, search, roleFilter, outcomeFilter);
                sql += QStringLiteral(" ORDER BY ts_ms DESC, id DESC");

                QSqlQuery q(db);
                q.setForwardOnly(true);
                if (q.prepare(sql)) {
                    for (const QVariant &bind : std::as_const(binds)) {
                        q.addBindValue(bind);
                    }
                    if (q.exec()) {
                        while (writeOk && q.next()) {
                            const QStringList fields = {
                                formatTimestampCsv(q.value(0).toLongLong()),
                                q.value(1).toString(),
                                q.value(2).toString(),
                                q.value(3).toString(),
                                q.value(4).toString(),
                                q.value(5).toString(),
                                q.value(6).toString(),
                                q.value(7).toString(),
                                writeOutcomeToString(writeOutcomeFromString(q.value(8).toString())),
                                q.value(9).toString(),
                            };
                            const QByteArray line = encodeCsvRow(fields);
                            if (file.write(line) != line.size()) {
                                writeOk = false;
                            }
                        }
                    } else {
                        queryErr = formatSqlError(q.lastError());
                    }
                } else {
                    queryErr = formatSqlError(q.lastError());
                }
            }
            if (db.isOpen()) {
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(connName);
    }

    if (!queryErr.isEmpty()) {
        if (error) {
            *error = queryErr;
        }
        file.cancelWriting();
        return false;
    }

    if (!writeOk) {
        if (error) {
            *error = QCoreApplication::translate("fhmi", "写入导出文件失败：%1").arg(file.errorString());
        }
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error) {
            *error = QCoreApplication::translate("fhmi", "提交导出文件失败：%1").arg(file.errorString());
        }
        return false;
    }
    return true;
}

qint64 AuditStore::nowEpochMs() const
{
    return m_clock ? m_clock() : QDateTime::currentMSecsSinceEpoch();
}

void AuditStore::closeWorker()
{
    if (m_queue) {
        m_queue->accepting.store(false);
    }
    if (!m_worker || !m_thread) {
        m_open = false;
        return;
    }

    m_open = false;
    QMetaObject::invokeMethod(m_worker, [worker = m_worker]() { worker->close(); }, Qt::BlockingQueuedConnection);
    m_thread->quit();
    m_thread->wait();
    delete m_worker;
    m_worker = nullptr;
    delete m_thread;
    m_thread = nullptr;
}

} // namespace fhmi

#include "audit_store.moc"
