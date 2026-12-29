#include "runtime/history_store.h"

#include "runtime/project_data.h"
#include "runtime/vision_stream.h"
#include "runtime/widgets/vision_widget.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimeZone>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtGui/QImage>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlError>
#include <QtSql/QSqlQuery>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fhmi {
namespace {

constexpr int kFlushIntervalMs = 250;
constexpr qsizetype kBatchThreshold = 500;
constexpr qsizetype kMaxPendingSamples = 100000;
constexpr qsizetype kMaxKeyframeBlobBytes = 2 * 1024 * 1024;
constexpr qint64 kMaxTotalKeyframesBytes = 32LL * 1024LL * 1024LL;

QString uniqueConnectionName()
{
    return QStringLiteral("fhmi_hist_") + QUuid::createUuid().toString(QUuid::WithoutBraces);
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

bool ensureSchema(QSqlDatabase &db, QString *error)
{
    const QStringList statements = {
        QStringLiteral("PRAGMA journal_mode=WAL;"),
        QStringLiteral("PRAGMA synchronous=NORMAL;"),
        QStringLiteral("PRAGMA busy_timeout=5000;"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS sessions ("
                       "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                       "project_name TEXT, "
                       "started_at_ms INTEGER, "
                       "ended_at_ms INTEGER, "
                       "mode TEXT, "
                       "note TEXT)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS samples ("
                       "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                       "session_id INTEGER NOT NULL, "
                       "ts_ms INTEGER NOT NULL, "
                       "point_name TEXT NOT NULL, "
                       "num_value REAL, "
                       "text_value TEXT, "
                       "quality INTEGER NOT NULL)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_samples_session_point_ts "
                       "ON samples(session_id, point_name, ts_ms)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_samples_session_ts "
                       "ON samples(session_id, ts_ms)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS fault_records ("
                       "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                       "session_id INTEGER NOT NULL, "
                       "project_name TEXT, "
                       "trigger_at_ms INTEGER NOT NULL, "
                       "start_at_ms INTEGER NOT NULL, "
                       "end_at_ms INTEGER NOT NULL, "
                       "trigger_source TEXT, "
                       "trigger_summary TEXT, "
                       "point_count INTEGER NOT NULL DEFAULT 0, "
                       "sample_count INTEGER NOT NULL DEFAULT 0, "
                       "event_count INTEGER NOT NULL DEFAULT 0)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_fault_records_trigger "
                       "ON fault_records(trigger_at_ms DESC)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS fault_events ("
                       "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                       "fault_id INTEGER NOT NULL, "
                       "ts_ms INTEGER NOT NULL, "
                       "kind INTEGER NOT NULL, "
                       "source TEXT, "
                       "summary TEXT, "
                       "detail TEXT)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_fault_events_fault_ts "
                       "ON fault_events(fault_id, ts_ms)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS fault_keyframes ("
                       "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                       "fault_id INTEGER NOT NULL, "
                       "camera_id TEXT NOT NULL, "
                       "camera_title TEXT NOT NULL, "
                       "timestamp_ms INTEGER NOT NULL, "
                       "role_tag TEXT NOT NULL, "
                       "width INTEGER NOT NULL, "
                       "height INTEGER NOT NULL, "
                       "jpeg_blob BLOB NOT NULL, "
                       "overlay_json TEXT NOT NULL)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_fault_keyframes_fault "
                       "ON fault_keyframes(fault_id, timestamp_ms)"),
    };
    for (const QString &stmt : statements) {
        if (!execSimple(db, stmt, error)) {
            return false;
        }
    }
    return true;
}

bool openReadDatabase(const QString &connName, const QString &dbPath, QSqlDatabase &db, QString *error)
{
    db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
    db.setDatabaseName(dbPath);
    if (!db.open()) {
        if (error) {
            *error = QCoreApplication::translate("fhmi", "无法打开历史数据库：%1").arg(formatSqlError(db.lastError()));
        }
        return false;
    }
    if (!execSimple(db, QStringLiteral("PRAGMA busy_timeout=5000;"), error)) {
        return false;
    }
    if (!execSimple(db, QStringLiteral("PRAGMA query_only=ON;"), error)) {
        return false;
    }
    return true;
}

bool hasHistoryTables(QSqlDatabase &db, QString *error)
{
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral(
            "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name IN ('sessions', 'samples')"))) {
        if (error) {
            *error = formatSqlError(q.lastError());
        }
        return false;
    }
    return q.next() && q.value(0).toInt() == 2;
}

bool hasFaultTables(QSqlDatabase &db, QString *error)
{
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral(
            "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name IN ('fault_records', 'fault_events')"))) {
        if (error) {
            *error = formatSqlError(q.lastError());
        }
        return false;
    }
    return q.next() && q.value(0).toInt() == 2;
}

bool hasFaultKeyframesTable(QSqlDatabase &db, QString *error = nullptr)
{
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral(
            "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='fault_keyframes'"))) {
        if (error) {
            *error = formatSqlError(q.lastError());
        }
        return false;
    }
    return q.next() && q.value(0).toInt() == 1;
}

FaultEventKind faultEventKindFromInt(int value)
{
    if (value >= int(FaultEventKind::Alarm) && value <= int(FaultEventKind::Trigger)) {
        return static_cast<FaultEventKind>(value);
    }
    return FaultEventKind::Alarm;
}

QString faultEventKindCsvLabel(FaultEventKind kind)
{
    switch (kind) {
    case FaultEventKind::Alarm: return QCoreApplication::translate("fhmi", "报警");
    case FaultEventKind::PacketRx: return QCoreApplication::translate("fhmi", "接收报文");
    case FaultEventKind::PacketTx: return QCoreApplication::translate("fhmi", "发送报文");
    case FaultEventKind::Operation: return QCoreApplication::translate("fhmi", "操作记录");
    case FaultEventKind::Trigger: return QCoreApplication::translate("fhmi", "故障触发");
    }
    return QCoreApplication::translate("fhmi", "报警");
}

FaultRecordSummary readFaultRecordSummaryRow(const QSqlQuery &q, bool hasKeyframeCount)
{
    FaultRecordSummary rec;
    rec.id = q.value(0).toLongLong();
    rec.sessionId = q.value(1).toLongLong();
    rec.projectName = q.value(2).toString();
    rec.triggerAtMs = q.value(3).toLongLong();
    rec.startAtMs = q.value(4).toLongLong();
    rec.endAtMs = q.value(5).toLongLong();
    rec.triggerSource = q.value(6).toString();
    rec.triggerSummary = q.value(7).toString();
    rec.pointCount = q.value(8).toInt();
    rec.sampleCount = q.value(9).toLongLong();
    rec.eventCount = q.value(10).toLongLong();
    rec.keyframeCount = hasKeyframeCount ? q.value(11).toInt() : 0;
    return rec;
}

QString sanitizeBundleToken(const QString &input, const QString &fallback)
{
    QString out;
    out.reserve(input.size() + 4);
    bool lastUnderscore = false;
    for (QChar ch : input.trimmed()) {
        if (ch == QLatin1Char('+')) {
            out.append(QLatin1Char('p'));
            lastUnderscore = false;
        } else if (ch == QLatin1Char('-')) {
            out.append(QLatin1Char('m'));
            lastUnderscore = false;
        } else if ((ch >= QLatin1Char('a') && ch <= QLatin1Char('z')) ||
                   (ch >= QLatin1Char('A') && ch <= QLatin1Char('Z')) ||
                   (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))) {
            out.append(ch);
            lastUnderscore = false;
        } else {
            if (!lastUnderscore && !out.isEmpty()) {
                out.append(QLatin1Char('_'));
                lastUnderscore = true;
            }
        }
        if (out.size() >= 48) {
            break;
        }
    }
    while (out.endsWith(QLatin1Char('_'))) {
        out.chop(1);
    }
    return out.isEmpty() ? fallback : out;
}

struct ExactPointSnapshot
{
    QString pointName;
    std::optional<double> preValue;
    std::optional<double> zeroValue;
    std::optional<double> postValue;
    double minValue = 0.0;
    double maxValue = 0.0;
    double avgValue = 0.0;
    bool hasNumeric = false;
};

std::optional<double> queryNearestRawNumeric(QSqlDatabase &db, qint64 sessionId, const QString &pointName,
                                             qint64 targetMs, bool *okOut, QString *error)
{
    *okOut = true;
    bool hasBefore = false;
    qint64 beforeTs = 0;
    double beforeVal = 0.0;
    {
        QSqlQuery q(db);
        q.setForwardOnly(true);
        q.prepare(QStringLiteral(
            "SELECT ts_ms, num_value FROM samples "
            "WHERE session_id = ? AND point_name = ? AND num_value IS NOT NULL AND ts_ms <= ? "
            "ORDER BY ts_ms DESC, id DESC LIMIT 1"));
        q.addBindValue(sessionId);
        q.addBindValue(pointName);
        q.addBindValue(targetMs);
        if (!q.exec()) {
            *okOut = false;
            if (error) {
                *error = formatSqlError(q.lastError());
            }
            return std::nullopt;
        }
        if (q.next()) {
            hasBefore = true;
            beforeTs = q.value(0).toLongLong();
            beforeVal = q.value(1).toDouble();
        }
        if (q.lastError().isValid()) {
            *okOut = false;
            if (error) {
                *error = formatSqlError(q.lastError());
            }
            return std::nullopt;
        }
    }

    bool hasAfter = false;
    qint64 afterTs = 0;
    double afterVal = 0.0;
    {
        QSqlQuery q(db);
        q.setForwardOnly(true);
        q.prepare(QStringLiteral(
            "SELECT ts_ms, num_value FROM samples "
            "WHERE session_id = ? AND point_name = ? AND num_value IS NOT NULL AND ts_ms >= ? "
            "ORDER BY ts_ms ASC, id ASC LIMIT 1"));
        q.addBindValue(sessionId);
        q.addBindValue(pointName);
        q.addBindValue(targetMs);
        if (!q.exec()) {
            *okOut = false;
            if (error) {
                *error = formatSqlError(q.lastError());
            }
            return std::nullopt;
        }
        if (q.next()) {
            hasAfter = true;
            afterTs = q.value(0).toLongLong();
            afterVal = q.value(1).toDouble();
        }
        if (q.lastError().isValid()) {
            *okOut = false;
            if (error) {
                *error = formatSqlError(q.lastError());
            }
            return std::nullopt;
        }
    }

    if (hasBefore && hasAfter) {
        return (targetMs - beforeTs <= afterTs - targetMs) ? std::optional<double>(beforeVal)
                                                           : std::optional<double>(afterVal);
    }
    if (hasBefore) {
        return beforeVal;
    }
    if (hasAfter) {
        return afterVal;
    }
    return std::nullopt;
}

bool queryExactFaultPointSnapshots(const QString &dbPath, qint64 sessionId, qint64 triggerAtMs,
                                   QList<ExactPointSnapshot> *outSnapshots, QString *error)
{
    outSnapshots->clear();
    if (dbPath.trimmed().isEmpty() || sessionId <= 0 || !QFileInfo::exists(dbPath)) {
        return true;
    }

    bool ok = false;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db;
        if (openReadDatabase(connName, dbPath, db, error)) {
            QString histErr;
            if (!hasHistoryTables(db, &histErr)) {
                if (!histErr.isEmpty()) {
                    if (error) {
                        *error = histErr;
                    }
                } else {
                    ok = true;
                }
            } else {
                QStringList pointNames;
                {
                    QSqlQuery ptQ(db);
                    ptQ.setForwardOnly(true);
                    ptQ.prepare(QStringLiteral(
                        "SELECT DISTINCT point_name FROM samples WHERE session_id = ? ORDER BY point_name ASC"));
                    ptQ.addBindValue(sessionId);
                    if (!ptQ.exec()) {
                        if (error) {
                            *error = formatSqlError(ptQ.lastError());
                        }
                    } else {
                        while (ptQ.next()) {
                            pointNames.append(ptQ.value(0).toString());
                        }
                        if (ptQ.lastError().isValid()) {
                            if (error) {
                                *error = formatSqlError(ptQ.lastError());
                            }
                        } else {
                            ok = true;
                        }
                    }
                }

                if (ok) {
                    outSnapshots->reserve(pointNames.size());
                    for (const QString &pt : std::as_const(pointNames)) {
                        ExactPointSnapshot snap;
                        snap.pointName = pt;
                        {
                            QSqlQuery statsQ(db);
                            statsQ.setForwardOnly(true);
                            statsQ.prepare(QStringLiteral(
                                "SELECT MIN(num_value), MAX(num_value), AVG(num_value), COUNT(num_value) "
                                "FROM samples WHERE session_id = ? AND point_name = ?"));
                            statsQ.addBindValue(sessionId);
                            statsQ.addBindValue(pt);
                            if (!statsQ.exec()) {
                                if (error) {
                                    *error = formatSqlError(statsQ.lastError());
                                }
                                ok = false;
                                break;
                            }
                            if (statsQ.next() && statsQ.value(3).toLongLong() > 0 && !statsQ.value(0).isNull()) {
                                snap.hasNumeric = true;
                                snap.minValue = statsQ.value(0).toDouble();
                                snap.maxValue = statsQ.value(1).toDouble();
                                snap.avgValue = statsQ.value(2).toDouble();
                            }
                            if (statsQ.lastError().isValid()) {
                                if (error) {
                                    *error = formatSqlError(statsQ.lastError());
                                }
                                ok = false;
                                break;
                            }
                        }
                        if (snap.hasNumeric) {
                            bool qOk = true;
                            snap.preValue =
                                queryNearestRawNumeric(db, sessionId, pt, triggerAtMs - 1000LL, &qOk, error);
                            if (!qOk) {
                                ok = false;
                                break;
                            }
                            snap.zeroValue = queryNearestRawNumeric(db, sessionId, pt, triggerAtMs, &qOk, error);
                            if (!qOk) {
                                ok = false;
                                break;
                            }
                            snap.postValue =
                                queryNearestRawNumeric(db, sessionId, pt, triggerAtMs + 1000LL, &qOk, error);
                            if (!qOk) {
                                ok = false;
                                break;
                            }
                        }
                        outSnapshots->append(std::move(snap));
                    }
                }
            }
        }
        if (db.isOpen()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    if (!ok) {
        outSnapshots->clear();
    }
    return ok;
}

bool isPlainFiniteNumber(const QString &s)
{
    if (s.isEmpty() || s.front().isSpace() || s.back().isSpace()) {
        return false;
    }
    bool ok = false;
    const double v = s.toDouble(&ok);
    return ok && std::isfinite(v);
}

QString formatOptionalMetric(const std::optional<double> &value)
{
    if (!value.has_value() || !std::isfinite(*value)) {
        return QStringLiteral("—");
    }
    return QString::number(*value, 'g', 6);
}

bool appendManifestEntry(const QDir &rootDir, const QString &relPath, QJsonArray &filesArray, QString *error)
{
    const QString absPath = rootDir.filePath(relPath);
    QFile f(absPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QCoreApplication::translate("fhmi", "无法读取已导出文件以计算校验和：%1").arg(relPath);
        }
        return false;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&f)) {
        if (error) {
            *error = QCoreApplication::translate("fhmi", "计算文件 SHA-256 失败：%1").arg(relPath);
        }
        return false;
    }
    QJsonObject entry;
    entry.insert(QStringLiteral("path"), relPath);
    entry.insert(QStringLiteral("bytes"), f.size());
    entry.insert(QStringLiteral("sha256"), QString::fromLatin1(hash.result().toHex()));
    filesArray.append(entry);
    return true;
}

QString formatDisplayValue(const QVariant &numVariant, const QString &textValue)
{
    if (!textValue.isEmpty()) {
        return textValue;
    }
    if (!numVariant.isNull() && numVariant.isValid()) {
        return QString::number(numVariant.toDouble(), 'g', 12);
    }
    return {};
}

QString formatQualityCsv(int quality)
{
    if (quality >= int(DataQuality::Waiting) && quality <= int(DataQuality::ConfigurationError)) {
        return dataQualityText(static_cast<DataQuality>(quality));
    }
    return QString::number(quality);
}

QString formatTimestampCsv(qint64 tsMs)
{
    if (tsMs <= 0) {
        return {};
    }
    return QDateTime::fromMSecsSinceEpoch(tsMs, QTimeZone::systemTimeZone())
        .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

QString escapeCsvField(const QString &field)
{
    QString safe = field;
    if (!safe.isEmpty()) {
        const QChar lead = safe.front();
        const bool dangerousLead =
            (lead == QLatin1Char('=') || lead == QLatin1Char('+') || lead == QLatin1Char('-') ||
             lead == QLatin1Char('@') || lead == QLatin1Char('\t') || lead == QLatin1Char('\r'));
        if (dangerousLead && !isPlainFiniteNumber(safe)) {
            safe.prepend(QLatin1Char('\''));
        }
    }
    bool needsQuote = false;
    for (QChar ch : safe) {
        if (ch == QLatin1Char(',') || ch == QLatin1Char('"') || ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) {
            needsQuote = true;
            break;
        }
    }
    if (!needsQuote) {
        return safe;
    }
    safe.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + safe + QLatin1Char('"');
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

void appendTimeFilters(QString &sql, QVariantList &binds, qint64 fromMs, qint64 toMs)
{
    if (fromMs > 0) {
        sql += QStringLiteral(" AND ts_ms >= ?");
        binds.append(fromMs);
    }
    if (toMs > 0) {
        sql += QStringLiteral(" AND ts_ms <= ?");
        binds.append(toMs);
    }
}

void appendPointNameFilter(QString &sql, QVariantList &binds, const QStringList &pointNames)
{
    if (pointNames.isEmpty()) {
        return;
    }
    QStringList placeholders;
    placeholders.reserve(pointNames.size());
    for (const QString &name : pointNames) {
        placeholders.append(QStringLiteral("?"));
        binds.append(name);
    }
    sql += QStringLiteral(" AND point_name IN (") + placeholders.join(QLatin1Char(',')) + QLatin1Char(')');
}

} // namespace

struct HistoryStore::SharedQueueState
{
    QMutex mutex;
    QList<HistorySample> pending;
    std::atomic<bool> flushScheduled{false};
    std::atomic<int> inFlightCount{0};
    std::atomic<bool> accepting{false};
};

class HistoryStoreWorker : public QObject
{
    Q_OBJECT
  public:
    HistoryStoreWorker(std::shared_ptr<HistoryStore::SharedQueueState> queue,
                       std::shared_ptr<std::atomic<quint64>> writtenSamples,
                       std::shared_ptr<std::atomic<quint64>> droppedSamples,
                       std::shared_ptr<std::atomic<int>> pendingQueueDepth,
                       std::shared_ptr<std::atomic<qint64>> maxCommitLatencyMs,
                       std::shared_ptr<std::atomic<qsizetype>> maxPendingSamples)
        : m_queue(std::move(queue)), m_writtenSamples(std::move(writtenSamples)),
          m_droppedSamples(std::move(droppedSamples)), m_pendingQueueDepth(std::move(pendingQueueDepth)),
          m_maxCommitLatencyMs(std::move(maxCommitLatencyMs)), m_maxPendingSamples(std::move(maxPendingSamples))
    {
    }

    ~HistoryStoreWorker() override { closeInternal(0, false); }

    bool open(const QString &dbPath, const QString &projectName, const QString &modeLabel, qint64 startedAtMs,
              const QString &note, qint64 *outSessionId, QString *outError)
    {
        closeInternal(0, false);

        const QString parentDir = QFileInfo(dbPath).absolutePath();
        if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
            if (outError) {
                *outError = tr("无法创建历史数据库目录：%1").arg(parentDir);
            }
            return false;
        }

        m_connName = uniqueConnectionName();
        m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connName);
        m_db.setDatabaseName(dbPath);
        if (!m_db.open()) {
            if (outError) {
                *outError = tr("无法打开历史数据库：%1").arg(formatSqlError(m_db.lastError()));
            }
            cleanupConnection();
            return false;
        }

        QString schemaErr;
        if (!ensureSchema(m_db, &schemaErr)) {
            if (outError) {
                *outError = tr("初始化历史数据库表结构失败：%1").arg(schemaErr);
            }
            cleanupConnection();
            return false;
        }

        bool sessionInserted = false;
        {
            QSqlQuery insertSession(m_db);
            insertSession.prepare(
                QStringLiteral("INSERT INTO sessions(project_name, started_at_ms, ended_at_ms, mode, note) "
                               "VALUES(?, ?, ?, ?, ?)"));
            insertSession.addBindValue(projectName);
            insertSession.addBindValue(startedAtMs);
            insertSession.addBindValue(0);
            insertSession.addBindValue(modeLabel);
            insertSession.addBindValue(note);
            if (!insertSession.exec()) {
                if (outError) {
                    *outError = tr("创建历史记录会话失败：%1").arg(formatSqlError(insertSession.lastError()));
                }
            } else {
                m_sessionId = insertSession.lastInsertId().toLongLong();
                sessionInserted = true;
            }
        }
        if (!sessionInserted) {
            cleanupConnection();
            return false;
        }

        if (!m_flushTimer) {
            m_flushTimer = new QTimer(this);
            m_flushTimer->setSingleShot(true);
            connect(m_flushTimer, &QTimer::timeout, this, [this]() { flushNow(false); });
        }

        m_open = true;
        if (outSessionId) {
            *outSessionId = m_sessionId;
        }
        return true;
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
        if (m_inBackoff) {
            if (m_flushTimer && !m_flushTimer->isActive()) {
                m_flushTimer->start(backoffIntervalMs());
            }
            return;
        }
        if (pendingCount >= kBatchThreshold) {
            flushNow(false);
        } else if (m_flushTimer && !m_flushTimer->isActive()) {
            m_flushTimer->start(kFlushIntervalMs);
        }
    }

    void flushNow(bool drainAll = true)
    {
        if (m_flushTimer) {
            m_flushTimer->stop();
        }
        if (!m_open) {
            return;
        }

        while (true) {
            QList<HistorySample> batch;
            {
                QMutexLocker lock(&m_queue->mutex);
                if (m_queue->pending.isEmpty()) {
                    m_queue->inFlightCount.store(0);
                    m_pendingQueueDepth->store(0);
                    break;
                }
                batch.swap(m_queue->pending);
                m_queue->inFlightCount.store(int(batch.size()));
                m_pendingQueueDepth->store(int(batch.size()));
            }

            const auto handleFailure = [&](const QString &message) {
                {
                    QMutexLocker lock(&m_queue->mutex);
                    if (!batch.isEmpty()) {
                        if (m_queue->pending.isEmpty()) {
                            m_queue->pending = std::move(batch);
                        } else {
                            QList<HistorySample> combined;
                            combined.reserve(batch.size() + m_queue->pending.size());
                            for (HistorySample &s : batch) {
                                combined.append(std::move(s));
                            }
                            for (HistorySample &s : m_queue->pending) {
                                combined.append(std::move(s));
                            }
                            m_queue->pending = std::move(combined);
                        }
                        const qsizetype limit = std::max<qsizetype>(1, m_maxPendingSamples->load());
                        if (m_queue->pending.size() > limit) {
                            const qsizetype dropped = m_queue->pending.size() - limit;
                            m_queue->pending.erase(m_queue->pending.begin(), m_queue->pending.begin() + dropped);
                            m_droppedSamples->fetch_add(quint64(dropped));
                        }
                    }
                    m_queue->inFlightCount.store(0);
                    m_pendingQueueDepth->store(int(m_queue->pending.size()));
                }
                ++m_consecutiveFailures;
                m_inBackoff = true;
                if (m_open && m_flushTimer && !m_flushTimer->isActive()) {
                    m_flushTimer->start(backoffIntervalMs());
                }
                if (message != m_lastReportedError) {
                    m_lastReportedError = message;
                    emit storageError(message);
                }
            };

            QElapsedTimer commitTimer;
            commitTimer.start();

            QString err;
            if (!execSimple(m_db, QStringLiteral("BEGIN IMMEDIATE"), &err)) {
                handleFailure(tr("历史数据事务启动失败：%1").arg(err));
                return;
            }

            bool ok = true;
            {
                QSqlQuery insertSample(m_db);
                if (!insertSample.prepare(
                        QStringLiteral("INSERT INTO samples(session_id, ts_ms, point_name, num_value, text_value, quality) "
                                       "VALUES(?, ?, ?, ?, ?, ?)"))) {
                    err = formatSqlError(insertSample.lastError());
                    ok = false;
                } else {
                    const QVariant nullDouble = QVariant(QMetaType::fromType<double>());
                    for (const HistorySample &sample : std::as_const(batch)) {
                        insertSample.bindValue(0, m_sessionId);
                        insertSample.bindValue(1, sample.timestampMs);
                        insertSample.bindValue(2, sample.pointName);
                        if (sample.numValue.has_value() && std::isfinite(*sample.numValue)) {
                            insertSample.bindValue(3, *sample.numValue);
                        } else {
                            insertSample.bindValue(3, nullDouble);
                        }
                        insertSample.bindValue(4, sample.textValue);
                        insertSample.bindValue(5, sample.quality);
                        if (!insertSample.exec()) {
                            err = formatSqlError(insertSample.lastError());
                            ok = false;
                            break;
                        }
                    }
                }
            }

            if (!ok) {
                execSimple(m_db, QStringLiteral("ROLLBACK"));
                handleFailure(tr("写入历史采样数据失败：%1").arg(err));
                return;
            }

            if (!execSimple(m_db, QStringLiteral("COMMIT"), &err)) {
                execSimple(m_db, QStringLiteral("ROLLBACK"));
                handleFailure(tr("提交历史采样事务失败：%1").arg(err));
                return;
            }

            const qint64 elapsedMs = commitTimer.elapsed();
            qint64 prevMaxMs = m_maxCommitLatencyMs->load();
            while (elapsedMs > prevMaxMs && !m_maxCommitLatencyMs->compare_exchange_weak(prevMaxMs, elapsedMs)) {
            }

            qsizetype remainingPending = 0;
            {
                QMutexLocker lock(&m_queue->mutex);
                m_queue->inFlightCount.store(0);
                remainingPending = m_queue->pending.size();
                m_pendingQueueDepth->store(int(remainingPending));
            }

            m_consecutiveFailures = 0;
            m_inBackoff = false;
            m_lastReportedError.clear();
            const quint64 total = m_writtenSamples->fetch_add(quint64(batch.size())) + quint64(batch.size());
            emit batchCommitted(total);

            if (!drainAll) {
                if (remainingPending >= kBatchThreshold) {
                    continue;
                }
                if (remainingPending > 0 && m_flushTimer && !m_flushTimer->isActive()) {
                    m_flushTimer->start(kFlushIntervalMs);
                }
                break;
            }
        }
    }

    void close(qint64 endedAtMs) { closeInternal(endedAtMs, true); }

  signals:
    void storageError(const QString &message);
    void batchCommitted(quint64 totalWritten);

  private:
    int backoffIntervalMs() const
    {
        const int shift = std::clamp(m_consecutiveFailures - 1, 0, 6);
        return std::min(10000, kFlushIntervalMs * (1 << shift));
    }

    void closeInternal(qint64 endedAtMs, bool updateEndTime)
    {
        if (m_flushTimer) {
            m_flushTimer->stop();
        }
        if (m_open) {
            flushNow(true);
            if (m_flushTimer) {
                m_flushTimer->stop();
            }
            if (updateEndTime && m_sessionId > 0) {
                QSqlQuery updateEnd(m_db);
                updateEnd.prepare(QStringLiteral("UPDATE sessions SET ended_at_ms = ? WHERE id = ?"));
                updateEnd.addBindValue(endedAtMs);
                updateEnd.addBindValue(m_sessionId);
                if (!updateEnd.exec()) {
                    emit storageError(tr("更新历史会话结束时间失败：%1").arg(formatSqlError(updateEnd.lastError())));
                }
            }
            m_open = false;
        }
        m_inBackoff = false;
        m_consecutiveFailures = 0;
        m_lastReportedError.clear();
        {
            QMutexLocker lock(&m_queue->mutex);
            if (!m_queue->pending.isEmpty()) {
                m_droppedSamples->fetch_add(quint64(m_queue->pending.size()));
                m_queue->pending.clear();
            }
            m_queue->inFlightCount.store(0);
            m_queue->flushScheduled.store(false);
        }
        m_pendingQueueDepth->store(0);
        m_sessionId = 0;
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

    std::shared_ptr<HistoryStore::SharedQueueState> m_queue;
    std::shared_ptr<std::atomic<quint64>> m_writtenSamples;
    std::shared_ptr<std::atomic<quint64>> m_droppedSamples;
    std::shared_ptr<std::atomic<int>> m_pendingQueueDepth;
    std::shared_ptr<std::atomic<qint64>> m_maxCommitLatencyMs;
    std::shared_ptr<std::atomic<qsizetype>> m_maxPendingSamples;
    QTimer *m_flushTimer = nullptr;
    int m_consecutiveFailures = 0;
    bool m_inBackoff = false;
    QString m_lastReportedError;
    QSqlDatabase m_db;
    QString m_connName;
    qint64 m_sessionId = 0;
    bool m_open = false;
};

HistoryStore::HistoryStore(QObject *parent)
    : QObject(parent), m_queue(std::make_shared<SharedQueueState>()),
      m_writtenSamples(std::make_shared<std::atomic<quint64>>(0)),
      m_enqueuedSamples(std::make_shared<std::atomic<quint64>>(0)),
      m_droppedSamples(std::make_shared<std::atomic<quint64>>(0)),
      m_pendingQueueDepth(std::make_shared<std::atomic<int>>(0)),
      m_maxCommitLatencyMs(std::make_shared<std::atomic<qint64>>(0)),
      m_maxPendingSamples(std::make_shared<std::atomic<qsizetype>>(kMaxPendingSamples))
{
}

HistoryStore::~HistoryStore()
{
    if (m_open) {
        closeSession(QDateTime::currentMSecsSinceEpoch());
    }
}

bool HistoryStore::openSession(const QString &dbPath, const QString &projectName, const QString &modeLabel,
                               qint64 startedAtMs, const QString &note, QString *error)
{
    if (error) {
        error->clear();
    }
    if (m_open) {
        closeSession(QDateTime::currentMSecsSinceEpoch());
    }
    if (dbPath.trimmed().isEmpty()) {
        if (error) {
            *error = tr("历史数据库路径不能为空");
        }
        return false;
    }

    ++m_sessionGeneration;
    m_writtenSamples->store(0);
    m_enqueuedSamples->store(0);
    m_droppedSamples->store(0);
    m_pendingQueueDepth->store(0);
    m_maxCommitLatencyMs->store(0);
    m_queue = std::make_shared<SharedQueueState>();
    m_thread = new QThread;
    m_worker = new HistoryStoreWorker(m_queue, m_writtenSamples, m_droppedSamples, m_pendingQueueDepth,
                                      m_maxCommitLatencyMs, m_maxPendingSamples);
    m_worker->moveToThread(m_thread);
    const quint64 gen = m_sessionGeneration;
    connect(
        m_worker, &HistoryStoreWorker::storageError, this,
        [this, gen](const QString &message) {
            if (m_sessionGeneration == gen) {
                emit storageError(message);
            }
        },
        Qt::QueuedConnection);
    connect(
        m_worker, &HistoryStoreWorker::batchCommitted, this,
        [this, gen](quint64 totalWritten) {
            if (m_sessionGeneration == gen) {
                emit batchCommitted(totalWritten);
            }
        },
        Qt::QueuedConnection);
    m_thread->start();

    bool opened = false;
    qint64 sessionId = 0;
    QString openErr;
    QMetaObject::invokeMethod(
        m_worker,
        [worker = m_worker, dbPath, projectName, modeLabel, startedAtMs, note, &opened, &sessionId, &openErr] {
            opened = worker->open(dbPath, projectName, modeLabel, startedAtMs, note, &sessionId, &openErr);
        },
        Qt::BlockingQueuedConnection);

    if (!opened) {
        m_thread->quit();
        m_thread->wait();
        delete m_worker;
        m_worker = nullptr;
        delete m_thread;
        m_thread = nullptr;
        if (error) {
            *error = openErr;
        }
        return false;
    }

    m_queue->accepting.store(true);
    m_activeSessionId = sessionId;
    m_activeDbPath = dbPath;
    m_open = true;
    return true;
}

void HistoryStore::enqueueSamples(QList<HistorySample> samples)
{
    if (!m_open || !m_worker || !m_queue || samples.isEmpty()) {
        return;
    }
    const qsizetype count = samples.size();
    {
        QMutexLocker lock(&m_queue->mutex);
        if (!m_queue->accepting.load()) {
            return;
        }
        if (m_queue->pending.isEmpty()) {
            m_queue->pending = std::move(samples);
        } else {
            m_queue->pending.reserve(m_queue->pending.size() + samples.size());
            for (HistorySample &sample : samples) {
                m_queue->pending.append(std::move(sample));
            }
        }
        const qsizetype limit = std::max<qsizetype>(1, m_maxPendingSamples->load());
        if (m_queue->pending.size() > limit) {
            const qsizetype dropped = m_queue->pending.size() - limit;
            m_queue->pending.erase(m_queue->pending.begin(), m_queue->pending.begin() + dropped);
            m_droppedSamples->fetch_add(quint64(dropped));
        }
        m_pendingQueueDepth->store(int(m_queue->pending.size()) + m_queue->inFlightCount.load());
    }
    m_enqueuedSamples->fetch_add(quint64(count));
    if (!m_queue->flushScheduled.exchange(true)) {
        QMetaObject::invokeMethod(
            m_worker, [worker = m_worker]() { worker->onProducerWake(); }, Qt::QueuedConnection);
    }
}

void HistoryStore::flush()
{
    if (!m_open || !m_worker) {
        return;
    }
    QMetaObject::invokeMethod(m_worker, [worker = m_worker] { worker->flushNow(true); }, Qt::BlockingQueuedConnection);
}

void HistoryStore::closeSession(qint64 endedAtMs)
{
    if (m_queue) {
        m_queue->accepting.store(false);
    }
    if (!m_worker || !m_thread) {
        m_open = false;
        m_activeSessionId = 0;
        m_activeDbPath.clear();
        return;
    }

    m_open = false;
    QMetaObject::invokeMethod(
        m_worker, [worker = m_worker, endedAtMs] { worker->close(endedAtMs); }, Qt::BlockingQueuedConnection);

    m_thread->quit();
    m_thread->wait();
    delete m_worker;
    m_worker = nullptr;
    delete m_thread;
    m_thread = nullptr;

    m_activeSessionId = 0;
    m_activeDbPath.clear();
}

void HistoryStore::resetStats()
{
    ++m_sessionGeneration;
    m_writtenSamples->store(0);
    m_enqueuedSamples->store(0);
    m_droppedSamples->store(0);
    m_pendingQueueDepth->store(0);
    m_maxCommitLatencyMs->store(0);
}

bool HistoryStore::isOpen() const { return m_open; }

qint64 HistoryStore::activeSessionId() const { return m_activeSessionId; }

QString HistoryStore::activeDbPath() const { return m_activeDbPath; }

quint64 HistoryStore::writtenSamples() const { return m_writtenSamples ? m_writtenSamples->load() : 0; }

quint64 HistoryStore::enqueuedSamples() const { return m_enqueuedSamples ? m_enqueuedSamples->load() : 0; }

quint64 HistoryStore::droppedSamples() const { return m_droppedSamples ? m_droppedSamples->load() : 0; }

int HistoryStore::pendingQueueDepth() const { return m_pendingQueueDepth ? m_pendingQueueDepth->load() : 0; }

qint64 HistoryStore::maxCommitLatencyMs() const { return m_maxCommitLatencyMs ? m_maxCommitLatencyMs->load() : 0; }

void HistoryStore::setMaxPendingSamplesForTest(qsizetype limit)
{
    if (m_maxPendingSamples) {
        m_maxPendingSamples->store(std::max<qsizetype>(1, limit));
    }
}

QList<HistorySession> HistoryStore::listSessions(const QString &dbPath, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || !QFileInfo::exists(dbPath)) {
        return {};
    }

    QList<HistorySession> result;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db;
        if (openReadDatabase(connName, dbPath, db, error) && hasHistoryTables(db, error)) {
            QSqlQuery q(db);
            const QString sql = QStringLiteral(
                "SELECT s.id, s.project_name, s.started_at_ms, s.ended_at_ms, s.mode, s.note, "
                "(SELECT COUNT(*) FROM samples sp WHERE sp.session_id = s.id) AS sample_count "
                "FROM sessions s "
                "ORDER BY s.started_at_ms DESC, s.id DESC");
            if (q.exec(sql)) {
                while (q.next()) {
                    HistorySession session;
                    session.id = q.value(0).toLongLong();
                    session.projectName = q.value(1).toString();
                    session.startedAtMs = q.value(2).toLongLong();
                    session.endedAtMs = q.value(3).toLongLong();
                    session.mode = q.value(4).toString();
                    session.note = q.value(5).toString();
                    session.sampleCount = q.value(6).toLongLong();
                    result.append(std::move(session));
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

QStringList HistoryStore::listSessionPoints(const QString &dbPath, qint64 sessionId, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || sessionId <= 0 || !QFileInfo::exists(dbPath)) {
        return {};
    }

    QStringList points;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db;
        if (openReadDatabase(connName, dbPath, db, error) && hasHistoryTables(db, error)) {
            QSqlQuery q(db);
            q.prepare(QStringLiteral(
                "SELECT DISTINCT point_name FROM samples WHERE session_id = ? ORDER BY point_name ASC"));
            q.addBindValue(sessionId);
            if (q.exec()) {
                while (q.next()) {
                    points.append(q.value(0).toString());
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
    return points;
}

QPair<qint64, qint64> HistoryStore::sessionTimeBounds(const QString &dbPath, qint64 sessionId, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || sessionId <= 0 || !QFileInfo::exists(dbPath)) {
        return {0, 0};
    }

    QPair<qint64, qint64> bounds{0, 0};
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db;
        if (openReadDatabase(connName, dbPath, db, error) && hasHistoryTables(db, error)) {
            QSqlQuery q(db);
            q.prepare(QStringLiteral("SELECT MIN(ts_ms), MAX(ts_ms) FROM samples WHERE session_id = ?"));
            q.addBindValue(sessionId);
            if (q.exec()) {
                if (q.next() && !q.value(0).isNull() && !q.value(1).isNull()) {
                    bounds.first = q.value(0).toLongLong();
                    bounds.second = q.value(1).toLongLong();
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
    return bounds;
}

QList<HistoryPointSeries> HistoryStore::querySeries(const QString &dbPath, qint64 sessionId,
                                                    const QStringList &pointNames, qint64 fromMs, qint64 toMs,
                                                    int maxBuckets, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || sessionId <= 0 || !QFileInfo::exists(dbPath)) {
        return {};
    }

    QList<HistoryPointSeries> result;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db;
        if (openReadDatabase(connName, dbPath, db, error) && hasHistoryTables(db, error)) {
            QStringList targetPoints = pointNames;
            if (targetPoints.isEmpty()) {
                QSqlQuery ptQuery(db);
                ptQuery.prepare(QStringLiteral(
                    "SELECT DISTINCT point_name FROM samples WHERE session_id = ? ORDER BY point_name ASC"));
                ptQuery.addBindValue(sessionId);
                if (ptQuery.exec()) {
                    while (ptQuery.next()) {
                        targetPoints.append(ptQuery.value(0).toString());
                    }
                } else if (error) {
                    *error = formatSqlError(ptQuery.lastError());
                }
            }

            result.reserve(targetPoints.size());
            for (const QString &pointName : std::as_const(targetPoints)) {
                HistoryPointSeries series;
                series.pointName = pointName;

                QString statsSql = QStringLiteral(
                    "SELECT MIN(num_value), MAX(num_value), AVG(num_value), COUNT(num_value), COUNT(*), "
                    "MIN(CASE WHEN num_value IS NOT NULL THEN ts_ms END), "
                    "MAX(CASE WHEN num_value IS NOT NULL THEN ts_ms END) "
                    "FROM samples "
                    "WHERE session_id = ? AND point_name = ?");
                QVariantList statsBinds;
                statsBinds.append(sessionId);
                statsBinds.append(pointName);
                appendTimeFilters(statsSql, statsBinds, fromMs, toMs);

                qint64 numCount = 0;
                qint64 dataMinTs = 0;
                qint64 dataMaxTs = 0;
                {
                    QSqlQuery statsQ(db);
                    statsQ.prepare(statsSql);
                    for (const QVariant &v : std::as_const(statsBinds)) {
                        statsQ.addBindValue(v);
                    }
                    if (!statsQ.exec()) {
                        if (error) {
                            *error = formatSqlError(statsQ.lastError());
                        }
                        break;
                    }
                    if (statsQ.next()) {
                        numCount = statsQ.value(3).toLongLong();
                        series.totalSamples = statsQ.value(4).toLongLong();
                        if (numCount > 0 && !statsQ.value(0).isNull()) {
                            series.hasNumeric = true;
                            series.minValue = statsQ.value(0).toDouble();
                            series.maxValue = statsQ.value(1).toDouble();
                            series.avgValue = statsQ.value(2).toDouble();
                            dataMinTs = statsQ.value(5).toLongLong();
                            dataMaxTs = statsQ.value(6).toLongLong();
                        }
                    }
                }

                if (!series.hasNumeric || numCount <= 0) {
                    result.append(std::move(series));
                    continue;
                }

                QString dataSql = QStringLiteral(
                    "SELECT ts_ms, num_value FROM samples "
                    "WHERE session_id = ? AND point_name = ? AND num_value IS NOT NULL");
                QVariantList dataBinds;
                dataBinds.append(sessionId);
                dataBinds.append(pointName);
                appendTimeFilters(dataSql, dataBinds, fromMs, toMs);
                dataSql += QStringLiteral(" ORDER BY ts_ms ASC, id ASC");

                QSqlQuery dataQ(db);
                dataQ.setForwardOnly(true);
                dataQ.prepare(dataSql);
                for (const QVariant &v : std::as_const(dataBinds)) {
                    dataQ.addBindValue(v);
                }
                if (!dataQ.exec()) {
                    if (error) {
                        *error = formatSqlError(dataQ.lastError());
                    }
                    break;
                }

                if (maxBuckets <= 0 || numCount <= qint64(maxBuckets) * 2) {
                    series.points.reserve(qsizetype(numCount));
                    while (dataQ.next()) {
                        series.points.append({dataQ.value(0).toLongLong(), dataQ.value(1).toDouble()});
                    }
                } else {
                    const qint64 span = dataMaxTs - dataMinTs;
                    series.points.reserve(qsizetype(maxBuckets) * 2);

                    int currentBucket = -1;
                    bool bucketHasData = false;
                    qint64 minTs = 0;
                    double minVal = 0.0;
                    qint64 minSeq = 0;
                    qint64 maxTs = 0;
                    double maxVal = 0.0;
                    qint64 maxSeq = 0;
                    qint64 seq = 0;

                    const auto flushBucket = [&]() {
                        if (!bucketHasData) {
                            return;
                        }
                        if (minSeq == maxSeq) {
                            series.points.append({minTs, minVal});
                        } else if (minTs < maxTs || (minTs == maxTs && minSeq < maxSeq)) {
                            series.points.append({minTs, minVal});
                            series.points.append({maxTs, maxVal});
                        } else {
                            series.points.append({maxTs, maxVal});
                            series.points.append({minTs, minVal});
                        }
                        bucketHasData = false;
                    };

                    while (dataQ.next()) {
                        const qint64 ts = dataQ.value(0).toLongLong();
                        const double val = dataQ.value(1).toDouble();
                        const int bucket =
                            span <= 0
                                ? 0
                                : std::clamp<int>(
                                      int((double(ts - dataMinTs) / double(span)) * double(maxBuckets)), 0,
                                      maxBuckets - 1);

                        if (bucket != currentBucket) {
                            flushBucket();
                            currentBucket = bucket;
                            bucketHasData = true;
                            minTs = maxTs = ts;
                            minVal = maxVal = val;
                            minSeq = maxSeq = seq;
                        } else {
                            if (val < minVal) {
                                minVal = val;
                                minTs = ts;
                                minSeq = seq;
                            }
                            if (val > maxVal) {
                                maxVal = val;
                                maxTs = ts;
                                maxSeq = seq;
                            }
                        }
                        ++seq;
                    }
                    flushBucket();
                }

                if (dataQ.lastError().isValid()) {
                    if (error) {
                        *error = formatSqlError(dataQ.lastError());
                    }
                    result.clear();
                    break;
                }

                result.append(std::move(series));
            }
        }
        if (db.isOpen()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    return result;
}

QList<HistoryTableRow> HistoryStore::queryTableRows(const QString &dbPath, qint64 sessionId,
                                                    const QStringList &pointNames, qint64 fromMs, qint64 toMs,
                                                    int limit, int offset, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || sessionId <= 0 || !QFileInfo::exists(dbPath)) {
        return {};
    }

    QList<HistoryTableRow> rows;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db;
        if (openReadDatabase(connName, dbPath, db, error) && hasHistoryTables(db, error)) {
            QString sql = QStringLiteral(
                "SELECT ts_ms, point_name, num_value, text_value, quality FROM samples WHERE session_id = ?");
            QVariantList binds;
            binds.append(sessionId);
            appendPointNameFilter(sql, binds, pointNames);
            appendTimeFilters(sql, binds, fromMs, toMs);
            sql += QStringLiteral(" ORDER BY ts_ms ASC, id ASC");
            if (limit > 0) {
                sql += QStringLiteral(" LIMIT ? OFFSET ?");
                binds.append(limit);
                binds.append(std::max(0, offset));
            } else if (offset > 0) {
                sql += QStringLiteral(" LIMIT -1 OFFSET ?");
                binds.append(offset);
            }

            QSqlQuery q(db);
            q.setForwardOnly(true);
            q.prepare(sql);
            for (const QVariant &v : std::as_const(binds)) {
                q.addBindValue(v);
            }
            if (q.exec()) {
                while (q.next()) {
                    HistoryTableRow row;
                    row.timestampMs = q.value(0).toLongLong();
                    row.pointName = q.value(1).toString();
                    row.displayValue = formatDisplayValue(q.value(2), q.value(3).toString());
                    row.quality = q.value(4).toInt();
                    rows.append(std::move(row));
                }
                if (q.lastError().isValid()) {
                    if (error) {
                        *error = formatSqlError(q.lastError());
                    }
                    rows.clear();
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
    return rows;
}

bool HistoryStore::exportQueryToCsv(const QString &dbPath, qint64 sessionId, const QStringList &pointNames,
                                    qint64 fromMs, qint64 toMs, const QString &csvPath, QString *error)
{
    if (error) {
        error->clear();
    }
    if (sessionId <= 0) {
        if (error) {
            *error = tr("无效的历史记录会话");
        }
        return false;
    }
    if (dbPath.trimmed().isEmpty() || !QFileInfo::exists(dbPath)) {
        if (error) {
            *error = tr("历史数据库文件不存在");
        }
        return false;
    }
    if (csvPath.trimmed().isEmpty()) {
        if (error) {
            *error = tr("导出 CSV 路径不能为空");
        }
        return false;
    }

    const QString parentDir = QFileInfo(csvPath).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        if (error) {
            *error = tr("无法创建导出目录：%1").arg(parentDir);
        }
        return false;
    }

    bool ok = false;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db;
        if (openReadDatabase(connName, dbPath, db, error)) {
            if (!hasHistoryTables(db, error)) {
                if (error && error->isEmpty()) {
                    *error = tr("历史数据库缺少数据表");
                }
            } else {
                QString sql = QStringLiteral(
                    "SELECT ts_ms, point_name, num_value, text_value, quality FROM samples WHERE session_id = ?");
                QVariantList binds;
                binds.append(sessionId);
                appendPointNameFilter(sql, binds, pointNames);
                appendTimeFilters(sql, binds, fromMs, toMs);
                sql += QStringLiteral(" ORDER BY ts_ms ASC, id ASC");

                QSqlQuery q(db);
                q.setForwardOnly(true);
                q.prepare(sql);
                for (const QVariant &v : std::as_const(binds)) {
                    q.addBindValue(v);
                }
                if (!q.exec()) {
                    if (error) {
                        *error = formatSqlError(q.lastError());
                    }
                } else {
                    QSaveFile file(csvPath);
                    if (!file.open(QIODevice::WriteOnly)) {
                        if (error) {
                            *error = tr("无法打开导出文件：%1").arg(file.errorString());
                        }
                    } else {
                        const QByteArray bom = QByteArray::fromHex("efbbbf");
                        const QStringList header = {
                            tr("时间"),
                            tr("数据点"),
                            tr("数值"),
                            tr("质量"),
                        };
                        const QByteArray headerBytes = bom + encodeCsvRow(header);
                        bool writeOk = file.write(headerBytes) == headerBytes.size();
                        while (writeOk && q.next()) {
                            const QStringList fields = {
                                formatTimestampCsv(q.value(0).toLongLong()),
                                q.value(1).toString(),
                                formatDisplayValue(q.value(2), q.value(3).toString()),
                                formatQualityCsv(q.value(4).toInt()),
                            };
                            const QByteArray line = encodeCsvRow(fields);
                            if (file.write(line) != line.size()) {
                                writeOk = false;
                            }
                        }
                        if (writeOk && q.lastError().isValid()) {
                            if (error) {
                                *error = formatSqlError(q.lastError());
                            }
                            file.cancelWriting();
                        } else if (!writeOk) {
                            if (error) {
                                *error = tr("写入导出文件失败：%1").arg(file.errorString());
                            }
                            file.cancelWriting();
                        } else if (!file.commit()) {
                            if (error) {
                                *error = tr("提交导出文件失败：%1").arg(file.errorString());
                            }
                        } else {
                            ok = true;
                        }
                    }
                }
            }
        }
        if (db.isOpen()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    return ok;
}

qint64 HistoryStore::saveFaultCapture(const QString &dbPath, const FaultRecordSummary &meta,
                                      const QList<HistorySample> &samples, const QList<FaultEventRow> &events,
                                      const QList<FaultKeyframeRow> &keyframes, QString *error)
{
    return saveFaultCapture(dbPath, meta, samples, events, error, keyframes);
}

qint64 HistoryStore::saveFaultCapture(const QString &dbPath, const FaultRecordSummary &meta,
                                      const QList<HistorySample> &samples, const QList<FaultEventRow> &events,
                                      QString *error, const QList<FaultKeyframeRow> &keyframes)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty()) {
        if (error) {
            *error = tr("历史数据库路径不能为空");
        }
        return 0;
    }

    const QString parentDir = QFileInfo(dbPath).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        if (error) {
            *error = tr("无法创建历史数据库目录：%1").arg(parentDir);
        }
        return 0;
    }

    qint64 faultId = 0;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
        db.setDatabaseName(dbPath);
        if (!db.open()) {
            if (error) {
                *error = tr("无法打开历史数据库：%1").arg(formatSqlError(db.lastError()));
            }
        } else if (!ensureSchema(db, error)) {
            if (error && error->isEmpty()) {
                *error = tr("初始化历史数据库表结构失败");
            }
        } else if (!execSimple(db, QStringLiteral("BEGIN IMMEDIATE"), error)) {
            if (error && error->isEmpty()) {
                *error = tr("历史数据事务启动失败");
            }
        } else {
            bool ok = true;
            qint64 sessionId = 0;

            const qint64 startedAtMs = meta.startAtMs > 0 ? meta.startAtMs : meta.triggerAtMs;
            const qint64 endedAtMs = meta.endAtMs >= startedAtMs ? meta.endAtMs : meta.triggerAtMs;

            // 1. Insert backing session row.
            {
                QSqlQuery insertSession(db);
                insertSession.prepare(
                    QStringLiteral("INSERT INTO sessions(project_name, started_at_ms, ended_at_ms, mode, note) "
                                   "VALUES(?, ?, ?, ?, ?)"));
                insertSession.addBindValue(meta.projectName);
                insertSession.addBindValue(startedAtMs);
                insertSession.addBindValue(endedAtMs);
                insertSession.addBindValue(QStringLiteral("故障录波")); // i18n: value
                insertSession.addBindValue(meta.triggerSummary);
                if (!insertSession.exec()) {
                    if (error) {
                        *error = formatSqlError(insertSession.lastError());
                    }
                    ok = false;
                } else {
                    sessionId = insertSession.lastInsertId().toLongLong();
                }
            }

            // 2. Insert all point samples tied to session_id.
            QSet<QString> uniquePoints;
            if (ok && !samples.isEmpty()) {
                QSqlQuery insertSample(db);
                if (!insertSample.prepare(QStringLiteral(
                        "INSERT INTO samples(session_id, ts_ms, point_name, num_value, text_value, quality) "
                        "VALUES(?, ?, ?, ?, ?, ?)"))) {
                    if (error) {
                        *error = formatSqlError(insertSample.lastError());
                    }
                    ok = false;
                } else {
                    const QVariant nullDouble = QVariant(QMetaType::fromType<double>());
                    for (const HistorySample &sample : samples) {
                        uniquePoints.insert(sample.pointName);
                        insertSample.bindValue(0, sessionId);
                        insertSample.bindValue(1, sample.timestampMs);
                        insertSample.bindValue(2, sample.pointName);
                        if (sample.numValue.has_value() && std::isfinite(*sample.numValue)) {
                            insertSample.bindValue(3, *sample.numValue);
                        } else {
                            insertSample.bindValue(3, nullDouble);
                        }
                        insertSample.bindValue(4, sample.textValue);
                        insertSample.bindValue(5, sample.quality);
                        if (!insertSample.exec()) {
                            if (error) {
                                *error = formatSqlError(insertSample.lastError());
                            }
                            ok = false;
                            break;
                        }
                    }
                }
            }

            // 3. Insert fault_records metadata row.
            qint64 insertedFaultId = 0;
            if (ok) {
                const int pointCount = meta.pointCount > 0 ? meta.pointCount : int(uniquePoints.size());
                const qint64 sampleCount = qint64(samples.size());
                const qint64 eventCount = qint64(events.size());

                QSqlQuery insertFault(db);
                insertFault.prepare(QStringLiteral(
                    "INSERT INTO fault_records(session_id, project_name, trigger_at_ms, start_at_ms, end_at_ms, "
                    "trigger_source, trigger_summary, point_count, sample_count, event_count) "
                    "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
                insertFault.addBindValue(sessionId);
                insertFault.addBindValue(meta.projectName);
                insertFault.addBindValue(meta.triggerAtMs);
                insertFault.addBindValue(startedAtMs);
                insertFault.addBindValue(endedAtMs);
                insertFault.addBindValue(meta.triggerSource);
                insertFault.addBindValue(meta.triggerSummary);
                insertFault.addBindValue(pointCount);
                insertFault.addBindValue(sampleCount);
                insertFault.addBindValue(eventCount);
                if (!insertFault.exec()) {
                    if (error) {
                        *error = formatSqlError(insertFault.lastError());
                    }
                    ok = false;
                } else {
                    insertedFaultId = insertFault.lastInsertId().toLongLong();
                }
            }

            // 4. Insert all fault_events rows.
            if (ok && !events.isEmpty()) {
                QSqlQuery insertEvent(db);
                if (!insertEvent.prepare(QStringLiteral(
                        "INSERT INTO fault_events(fault_id, ts_ms, kind, source, summary, detail) "
                        "VALUES(?, ?, ?, ?, ?, ?)"))) {
                    if (error) {
                        *error = formatSqlError(insertEvent.lastError());
                    }
                    ok = false;
                } else {
                    for (const FaultEventRow &ev : events) {
                        insertEvent.bindValue(0, insertedFaultId);
                        insertEvent.bindValue(1, ev.timestampMs);
                        insertEvent.bindValue(2, static_cast<int>(ev.kind));
                        insertEvent.bindValue(3, ev.source);
                        insertEvent.bindValue(4, ev.summary);
                        insertEvent.bindValue(5, ev.detail);
                        if (!insertEvent.exec()) {
                            if (error) {
                                *error = formatSqlError(insertEvent.lastError());
                            }
                            ok = false;
                            break;
                        }
                    }
                }
            }

            // 5. Insert all fault_keyframes rows in the same transaction.
            if (ok && !keyframes.isEmpty()) {
                QSqlQuery insertKeyframe(db);
                if (!insertKeyframe.prepare(QStringLiteral(
                        "INSERT INTO fault_keyframes(fault_id, camera_id, camera_title, timestamp_ms, role_tag, "
                        "width, height, jpeg_blob, overlay_json) "
                        "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?)"))) {
                    if (error) {
                        *error = formatSqlError(insertKeyframe.lastError());
                    }
                    ok = false;
                } else {
                    for (const FaultKeyframeRow &kf : keyframes) {
                        insertKeyframe.bindValue(0, insertedFaultId);
                        insertKeyframe.bindValue(1, kf.cameraId);
                        insertKeyframe.bindValue(2, kf.cameraTitle);
                        insertKeyframe.bindValue(3, kf.timestampMs);
                        insertKeyframe.bindValue(4, kf.roleTag);
                        insertKeyframe.bindValue(5, kf.width);
                        insertKeyframe.bindValue(6, kf.height);
                        insertKeyframe.bindValue(7, kf.jpegBytes);
                        insertKeyframe.bindValue(8, kf.overlayJson);
                        if (!insertKeyframe.exec()) {
                            if (error) {
                                *error = formatSqlError(insertKeyframe.lastError());
                            }
                            ok = false;
                            break;
                        }
                    }
                }
            }

            if (ok) {
                if (execSimple(db, QStringLiteral("COMMIT"), error)) {
                    faultId = insertedFaultId;
                } else {
                    execSimple(db, QStringLiteral("ROLLBACK"));
                }
            } else {
                execSimple(db, QStringLiteral("ROLLBACK"));
            }
        }
        if (db.isOpen()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    return faultId;
}

QList<FaultRecordSummary> HistoryStore::listFaultRecords(const QString &dbPath, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || !QFileInfo::exists(dbPath)) {
        return {};
    }

    QList<FaultRecordSummary> result;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db;
        if (openReadDatabase(connName, dbPath, db, error) && hasFaultTables(db, error)) {
            QString kfCheckErr;
            const bool hasKf = hasFaultKeyframesTable(db, &kfCheckErr);
            if (!kfCheckErr.isEmpty()) {
                if (error) {
                    *error = kfCheckErr;
                }
            } else {
                QSqlQuery q(db);
                const QString sql =
                    hasKf ? QStringLiteral(
                                "SELECT id, session_id, project_name, trigger_at_ms, start_at_ms, end_at_ms, "
                                "trigger_source, trigger_summary, point_count, sample_count, event_count, "
                                "(SELECT COUNT(*) FROM fault_keyframes fk WHERE fk.fault_id = fault_records.id) "
                                "FROM fault_records "
                                "ORDER BY trigger_at_ms DESC, id DESC")
                          : QStringLiteral(
                                "SELECT id, session_id, project_name, trigger_at_ms, start_at_ms, end_at_ms, "
                                "trigger_source, trigger_summary, point_count, sample_count, event_count "
                                "FROM fault_records "
                                "ORDER BY trigger_at_ms DESC, id DESC");
                if (q.exec(sql)) {
                    while (q.next()) {
                        result.append(readFaultRecordSummaryRow(q, hasKf));
                    }
                    if (q.lastError().isValid()) {
                        if (error) {
                            *error = formatSqlError(q.lastError());
                        }
                        result.clear();
                    }
                } else if (error) {
                    *error = formatSqlError(q.lastError());
                }
            }
        }
        if (db.isOpen()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    return result;
}

std::optional<FaultRecordSummary> HistoryStore::getFaultRecord(const QString &dbPath, qint64 faultId, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || faultId <= 0 || !QFileInfo::exists(dbPath)) {
        return std::nullopt;
    }

    std::optional<FaultRecordSummary> result;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db;
        if (openReadDatabase(connName, dbPath, db, error) && hasFaultTables(db, error)) {
            QString kfCheckErr;
            const bool hasKf = hasFaultKeyframesTable(db, &kfCheckErr);
            if (!kfCheckErr.isEmpty()) {
                if (error) {
                    *error = kfCheckErr;
                }
            } else {
                QSqlQuery q(db);
                q.prepare(
                    hasKf ? QStringLiteral(
                                "SELECT id, session_id, project_name, trigger_at_ms, start_at_ms, end_at_ms, "
                                "trigger_source, trigger_summary, point_count, sample_count, event_count, "
                                "(SELECT COUNT(*) FROM fault_keyframes fk WHERE fk.fault_id = fault_records.id) "
                                "FROM fault_records WHERE id = ?")
                          : QStringLiteral(
                                "SELECT id, session_id, project_name, trigger_at_ms, start_at_ms, end_at_ms, "
                                "trigger_source, trigger_summary, point_count, sample_count, event_count "
                                "FROM fault_records WHERE id = ?"));
                q.addBindValue(faultId);
                if (q.exec()) {
                    if (q.next()) {
                        result = readFaultRecordSummaryRow(q, hasKf);
                    }
                } else if (error) {
                    *error = formatSqlError(q.lastError());
                }
            }
        }
        if (db.isOpen()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    return result;
}

QList<FaultEventRow> HistoryStore::queryFaultEvents(const QString &dbPath, qint64 faultId, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || faultId <= 0 || !QFileInfo::exists(dbPath)) {
        return {};
    }

    QList<FaultEventRow> result;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db;
        if (openReadDatabase(connName, dbPath, db, error) && hasFaultTables(db, error)) {
            QSqlQuery q(db);
            q.setForwardOnly(true);
            q.prepare(QStringLiteral(
                "SELECT id, fault_id, ts_ms, kind, source, summary, detail "
                "FROM fault_events WHERE fault_id = ? "
                "ORDER BY ts_ms ASC, id ASC"));
            q.addBindValue(faultId);
            if (q.exec()) {
                while (q.next()) {
                    FaultEventRow row;
                    row.id = q.value(0).toLongLong();
                    row.faultId = q.value(1).toLongLong();
                    row.timestampMs = q.value(2).toLongLong();
                    row.kind = faultEventKindFromInt(q.value(3).toInt());
                    row.source = q.value(4).toString();
                    row.summary = q.value(5).toString();
                    row.detail = q.value(6).toString();
                    result.append(std::move(row));
                }
                if (q.lastError().isValid()) {
                    if (error) {
                        *error = formatSqlError(q.lastError());
                    }
                    result.clear();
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

QList<FaultKeyframeRow> HistoryStore::queryFaultKeyframes(const QString &dbPath, qint64 faultId, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || faultId <= 0 || !QFileInfo::exists(dbPath)) {
        return {};
    }

    QList<FaultKeyframeRow> result;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db;
        if (openReadDatabase(connName, dbPath, db, error) && hasFaultKeyframesTable(db, error)) {
            QSqlQuery q(db);
            q.setForwardOnly(true);
            q.prepare(QStringLiteral(
                "SELECT id, fault_id, camera_id, camera_title, timestamp_ms, role_tag, width, height, "
                "LENGTH(jpeg_blob), CASE WHEN LENGTH(jpeg_blob) <= ? THEN jpeg_blob ELSE NULL END, overlay_json "
                "FROM fault_keyframes WHERE fault_id = ? "
                "ORDER BY timestamp_ms ASC, id ASC"));
            q.addBindValue(qint64(kMaxKeyframeBlobBytes));
            q.addBindValue(faultId);
            if (q.exec()) {
                qint64 totalBlobBytes = 0;
                while (q.next()) {
                    const qint64 blobLen = q.value(8).toLongLong();
                    if (blobLen <= 0 || blobLen > qint64(kMaxKeyframeBlobBytes)) {
                        continue;
                    }
                    if (totalBlobBytes + blobLen > kMaxTotalKeyframesBytes) {
                        break;
                    }
                    const QByteArray blob = q.value(9).toByteArray();
                    if (blob.isEmpty() || blob.size() > kMaxKeyframeBlobBytes ||
                        totalBlobBytes + qint64(blob.size()) > kMaxTotalKeyframesBytes) {
                        continue;
                    }
                    totalBlobBytes += qint64(blob.size());

                    FaultKeyframeRow row;
                    row.id = q.value(0).toLongLong();
                    row.faultId = q.value(1).toLongLong();
                    row.cameraId = q.value(2).toString();
                    row.cameraTitle = q.value(3).toString();
                    row.timestampMs = q.value(4).toLongLong();
                    row.roleTag = q.value(5).toString();
                    row.width = q.value(6).toInt();
                    row.height = q.value(7).toInt();
                    row.jpegBytes = blob;
                    row.overlayJson = q.value(10).toString();
                    result.append(std::move(row));
                }
                if (q.lastError().isValid()) {
                    if (error) {
                        *error = formatSqlError(q.lastError());
                    }
                    result.clear();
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

bool HistoryStore::deleteFaultRecord(const QString &dbPath, qint64 faultId, QString *error)
{
    if (error) {
        error->clear();
    }
    if (dbPath.trimmed().isEmpty() || faultId <= 0 || !QFileInfo::exists(dbPath)) {
        if (error) {
            *error = tr("无效的故障录波记录或数据库文件不存在");
        }
        return false;
    }

    bool ok = false;
    const QString connName = uniqueConnectionName();
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
        db.setDatabaseName(dbPath);
        if (!db.open()) {
            if (error) {
                *error = tr("无法打开历史数据库：%1").arg(formatSqlError(db.lastError()));
            }
        } else if (!execSimple(db, QStringLiteral("PRAGMA busy_timeout=5000;"), error)) {
            // error already set
        } else if (!hasFaultTables(db, error)) {
            if (error && error->isEmpty()) {
                *error = tr("历史数据库缺少故障录波表");
            }
        } else if (!execSimple(db, QStringLiteral("BEGIN IMMEDIATE"), error)) {
            // error already set
        } else {
            bool txOk = true;
            qint64 sessionId = 0;
            bool found = false;
            {
                QSqlQuery findQ(db);
                findQ.prepare(QStringLiteral("SELECT session_id FROM fault_records WHERE id = ?"));
                findQ.addBindValue(faultId);
                if (!findQ.exec()) {
                    if (error) {
                        *error = formatSqlError(findQ.lastError());
                    }
                    txOk = false;
                } else if (findQ.next()) {
                    sessionId = findQ.value(0).toLongLong();
                    found = true;
                }
            }

            if (txOk && !found) {
                if (error) {
                    *error = tr("未找到指定的故障录波记录");
                }
                txOk = false;
            }

            if (txOk) {
                QSqlQuery delEvents(db);
                delEvents.prepare(QStringLiteral("DELETE FROM fault_events WHERE fault_id = ?"));
                delEvents.addBindValue(faultId);
                if (!delEvents.exec()) {
                    if (error) {
                        *error = formatSqlError(delEvents.lastError());
                    }
                    txOk = false;
                }
            }

            if (txOk) {
                QString kfCheckErr;
                const bool hasKfTable = hasFaultKeyframesTable(db, &kfCheckErr);
                if (!kfCheckErr.isEmpty()) {
                    if (error) {
                        *error = kfCheckErr;
                    }
                    txOk = false;
                } else if (hasKfTable) {
                    QSqlQuery delKeyframes(db);
                    delKeyframes.prepare(QStringLiteral("DELETE FROM fault_keyframes WHERE fault_id = ?"));
                    delKeyframes.addBindValue(faultId);
                    if (!delKeyframes.exec()) {
                        if (error) {
                            *error = formatSqlError(delKeyframes.lastError());
                        }
                        txOk = false;
                    }
                }
            }

            if (txOk && sessionId > 0) {
                QSqlQuery delSamples(db);
                delSamples.prepare(QStringLiteral("DELETE FROM samples WHERE session_id = ?"));
                delSamples.addBindValue(sessionId);
                if (!delSamples.exec()) {
                    if (error) {
                        *error = formatSqlError(delSamples.lastError());
                    }
                    txOk = false;
                }
            }

            if (txOk && sessionId > 0) {
                QSqlQuery delSession(db);
                delSession.prepare(QStringLiteral("DELETE FROM sessions WHERE id = ?"));
                delSession.addBindValue(sessionId);
                if (!delSession.exec()) {
                    if (error) {
                        *error = formatSqlError(delSession.lastError());
                    }
                    txOk = false;
                }
            }

            if (txOk) {
                QSqlQuery delFault(db);
                delFault.prepare(QStringLiteral("DELETE FROM fault_records WHERE id = ?"));
                delFault.addBindValue(faultId);
                if (!delFault.exec()) {
                    if (error) {
                        *error = formatSqlError(delFault.lastError());
                    }
                    txOk = false;
                }
            }

            if (txOk) {
                if (execSimple(db, QStringLiteral("COMMIT"), error)) {
                    ok = true;
                } else {
                    execSimple(db, QStringLiteral("ROLLBACK"));
                }
            } else {
                execSimple(db, QStringLiteral("ROLLBACK"));
            }
        }
        if (db.isOpen()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    return ok;
}

bool HistoryStore::exportFaultToCsv(const QString &dbPath, qint64 faultId, const QString &waveformCsvPath,
                                    const QString &eventsCsvPath, QString *error)
{
    if (error) {
        error->clear();
    }
    if (faultId <= 0) {
        if (error) {
            *error = tr("无效的故障录波记录");
        }
        return false;
    }
    if (waveformCsvPath.trimmed().isEmpty() || eventsCsvPath.trimmed().isEmpty()) {
        if (error) {
            *error = tr("导出 CSV 路径不能为空");
        }
        return false;
    }

    QString recErr;
    const std::optional<FaultRecordSummary> rec = getFaultRecord(dbPath, faultId, &recErr);
    if (!rec.has_value()) {
        if (error) {
            *error = recErr.isEmpty() ? tr("未找到指定的故障录波记录") : recErr;
        }
        return false;
    }

    if (!exportQueryToCsv(dbPath, rec->sessionId, {}, 0, 0, waveformCsvPath, error)) {
        return false;
    }

    QString evErr;
    const QList<FaultEventRow> events = queryFaultEvents(dbPath, faultId, &evErr);
    if (!evErr.isEmpty()) {
        if (error) {
            *error = evErr;
        }
        return false;
    }

    const QString parentDir = QFileInfo(eventsCsvPath).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        if (error) {
            *error = tr("无法创建导出目录：%1").arg(parentDir);
        }
        return false;
    }

    QSaveFile file(eventsCsvPath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = tr("无法打开导出文件：%1").arg(file.errorString());
        }
        return false;
    }

    const QByteArray bom = QByteArray::fromHex("efbbbf");
    const QStringList header = {
        QStringLiteral("RelativeMs"),
        QStringLiteral("Timestamp"),
        QStringLiteral("Kind"),
        QStringLiteral("Source"),
        QStringLiteral("Summary"),
        QStringLiteral("Detail"),
    };
    const QByteArray headerBytes = bom + encodeCsvRow(header);
    bool writeOk = file.write(headerBytes) == headerBytes.size();
    for (const FaultEventRow &ev : events) {
        if (!writeOk) {
            break;
        }
        const QStringList fields = {
            QString::number(ev.timestampMs - rec->triggerAtMs),
            formatTimestampCsv(ev.timestampMs),
            faultEventKindCsvLabel(ev.kind),
            ev.source,
            ev.summary,
            ev.detail,
        };
        const QByteArray line = encodeCsvRow(fields);
        if (file.write(line) != line.size()) {
            writeOk = false;
        }
    }

    if (!writeOk) {
        if (error) {
            *error = tr("写入导出文件失败：%1").arg(file.errorString());
        }
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error) {
            *error = tr("提交导出文件失败：%1").arg(file.errorString());
        }
        return false;
    }
    return true;
}

bool HistoryStore::exportFaultEvidenceBundle(const QString &dbPath, qint64 faultId, const QString &outputDir,
                                             QString *error)
{
    if (error) {
        error->clear();
    }
    if (faultId <= 0) {
        if (error) {
            *error = tr("无效的故障录波记录");
        }
        return false;
    }
    const QString trimmedDir = outputDir.trimmed();
    if (trimmedDir.isEmpty()) {
        if (error) {
            *error = tr("取证包输出目录不能为空");
        }
        return false;
    }

    const QFileInfo targetInfo(QDir::cleanPath(trimmedDir));
    const QString targetAbs = targetInfo.absoluteFilePath();
    const QString parentPath = targetInfo.absolutePath();
    if (targetAbs.isEmpty() || parentPath.isEmpty() || QDir(targetAbs).isRoot()) {
        if (error) {
            *error = tr("无法创建取证包输出目录：%1").arg(trimmedDir);
        }
        return false;
    }
    if (targetInfo.exists() && !targetInfo.isDir()) {
        if (error) {
            *error = tr("无法创建取证包输出目录：%1").arg(trimmedDir);
        }
        return false;
    }
    if (!QDir().mkpath(parentPath)) {
        if (error) {
            *error = tr("无法创建取证包输出目录：%1").arg(trimmedDir);
        }
        return false;
    }

    QString recErr;
    const std::optional<FaultRecordSummary> rec = getFaultRecord(dbPath, faultId, &recErr);
    if (!rec.has_value()) {
        if (error) {
            *error = recErr.isEmpty() ? tr("未找到指定的故障录波记录") : recErr;
        }
        return false;
    }

    QString evErr;
    const QList<FaultEventRow> events = queryFaultEvents(dbPath, faultId, &evErr);
    if (!evErr.isEmpty()) {
        if (error) {
            *error = evErr;
        }
        return false;
    }

    QString kfErr;
    const QList<FaultKeyframeRow> keyframes = queryFaultKeyframes(dbPath, faultId, &kfErr);
    if (!kfErr.isEmpty()) {
        if (error) {
            *error = kfErr;
        }
        return false;
    }
    if (keyframes.size() != rec->keyframeCount) {
        if (error) {
            *error = tr("关键帧数据不完整或已损坏（预期 %1 帧，实际可读 %2 帧）")
                         .arg(rec->keyframeCount)
                         .arg(keyframes.size());
        }
        return false;
    }

    // Stage the entire bundle inside a fresh sibling temporary directory so partial failures never
    // leave stale or half-written files in the target directory.
    const QString stagePath =
        QDir(parentPath)
            .filePath(QStringLiteral(".tmp_fhmi_bundle_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    if (!QDir().mkpath(stagePath)) {
        if (error) {
            *error = tr("无法创建取证包输出目录：%1").arg(trimmedDir);
        }
        return false;
    }
    struct StageCleanupGuard
    {
        QString path;
        bool active = true;
        ~StageCleanupGuard()
        {
            if (active && !path.isEmpty()) {
                QDir(path).removeRecursively();
            }
        }
    } stageGuard{stagePath, true};

    const QDir rootDir(stagePath);
    QJsonArray manifestFiles;

    // 1. waveforms.csv
    const QString waveRel = QStringLiteral("waveforms.csv");
    if (!exportQueryToCsv(dbPath, rec->sessionId, {}, 0, 0, rootDir.filePath(waveRel), error)) {
        return false;
    }
    if (!appendManifestEntry(rootDir, waveRel, manifestFiles, error)) {
        return false;
    }

    // 2. events.csv (timestamp, relative_sec, kind, source, summary, detail)
    const QString eventsRel = QStringLiteral("events.csv");
    {
        QSaveFile file(rootDir.filePath(eventsRel));
        if (!file.open(QIODevice::WriteOnly)) {
            if (error) {
                *error = tr("无法打开导出文件：%1").arg(file.errorString());
            }
            return false;
        }
        const QByteArray bom = QByteArray::fromHex("efbbbf");
        const QStringList header = {
            QStringLiteral("timestamp"),
            QStringLiteral("relative_sec"),
            QStringLiteral("kind"),
            QStringLiteral("source"),
            QStringLiteral("summary"),
            QStringLiteral("detail"),
        };
        const QByteArray headerBytes = bom + encodeCsvRow(header);
        bool writeOk = file.write(headerBytes) == headerBytes.size();
        for (const FaultEventRow &ev : events) {
            if (!writeOk) {
                break;
            }
            const double relSec = double(ev.timestampMs - rec->triggerAtMs) / 1000.0;
            const QStringList fields = {
                formatTimestampCsv(ev.timestampMs),
                QString::number(relSec, 'f', 3),
                faultEventKindCsvLabel(ev.kind),
                ev.source,
                ev.summary,
                ev.detail,
            };
            const QByteArray line = encodeCsvRow(fields);
            if (file.write(line) != line.size()) {
                writeOk = false;
            }
        }
        if (!writeOk) {
            if (error) {
                *error = tr("写入事件 CSV 失败：%1").arg(file.errorString());
            }
            file.cancelWriting();
            return false;
        }
        if (!file.commit()) {
            if (error) {
                *error = tr("提交事件 CSV 失败：%1").arg(file.errorString());
            }
            return false;
        }
    }
    if (!appendManifestEntry(rootDir, eventsRel, manifestFiles, error)) {
        return false;
    }

    // 3. keyframes/<safeCameraId>_<safeRoleTag>_<idx>.jpg & _annotated.png
    struct ExportedKeyframe
    {
        FaultKeyframeRow row;
        QString rawRelPath;
        QString annotatedRelPath;
        QString verdict;
        QString sn;
        QString scoreText;
    };
    QList<ExportedKeyframe> exportedKeyframes;
    if (!keyframes.isEmpty()) {
        if (!rootDir.mkpath(QStringLiteral("keyframes"))) {
            if (error) {
                *error = tr("无法创建关键帧输出目录");
            }
            return false;
        }
        exportedKeyframes.reserve(keyframes.size());
        for (int idx = 0; idx < keyframes.size(); ++idx) {
            const FaultKeyframeRow &kf = keyframes.at(idx);
            const QString safeCam = sanitizeBundleToken(kf.cameraId, QStringLiteral("cam"));
            const QString safeRole = sanitizeBundleToken(kf.roleTag, QStringLiteral("frame"));
            const QString base = QStringLiteral("keyframes/%1_%2_%3").arg(safeCam, safeRole).arg(idx);
            const QString rawRel = base + QStringLiteral(".jpg");
            const QString annRel = base + QStringLiteral("_annotated.png");

            {
                QSaveFile rawFile(rootDir.filePath(rawRel));
                if (!rawFile.open(QIODevice::WriteOnly)) {
                    if (error) {
                        *error = tr("无法写入关键帧原图：%1").arg(rawFile.errorString());
                    }
                    return false;
                }
                if (rawFile.write(kf.jpegBytes) != kf.jpegBytes.size() || !rawFile.commit()) {
                    rawFile.cancelWriting();
                    if (error) {
                        *error = tr("保存关键帧原图失败：%1").arg(rawFile.errorString());
                    }
                    return false;
                }
            }
            if (!appendManifestEntry(rootDir, rawRel, manifestFiles, error)) {
                return false;
            }

            QJsonObject overlayObj = QJsonDocument::fromJson(kf.overlayJson.toUtf8()).object();
            if (overlayObj.value(QStringLiteral("title")).toString().trimmed().isEmpty()) {
                overlayObj.insert(QStringLiteral("title"), kf.cameraTitle.isEmpty() ? kf.cameraId : kf.cameraTitle);
            }
            if (overlayObj.value(QStringLiteral("timestampMs")).toVariant().toLongLong() <= 0) {
                overlayObj.insert(QStringLiteral("timestampMs"), kf.timestampMs);
            }
            const QImage rawImg = decodeSafeRasterImage(kf.jpegBytes, QByteArrayLiteral("jpeg"));
            if (rawImg.isNull()) {
                if (error) {
                    *error = tr("关键帧图像已损坏或无法解码（%1 · %2）").arg(kf.cameraId, kf.roleTag);
                }
                return false;
            }
            const QImage annotatedImg = VisionViewWidget::renderAnnotatedImage(rawImg, overlayObj);
            {
                QSaveFile annFile(rootDir.filePath(annRel));
                if (!annFile.open(QIODevice::WriteOnly)) {
                    if (error) {
                        *error = tr("无法写入关键帧标注图：%1").arg(annFile.errorString());
                    }
                    return false;
                }
                if (!annotatedImg.save(&annFile, "PNG") || !annFile.commit()) {
                    annFile.cancelWriting();
                    if (error) {
                        *error = tr("保存关键帧标注图失败：%1").arg(annFile.errorString());
                    }
                    return false;
                }
            }
            if (!appendManifestEntry(rootDir, annRel, manifestFiles, error)) {
                return false;
            }

            ExportedKeyframe ek;
            ek.row = kf;
            ek.rawRelPath = rawRel;
            ek.annotatedRelPath = annRel;
            ek.verdict = overlayObj.value(QStringLiteral("verdictText")).toString();
            if (ek.verdict.isEmpty()) {
                ek.verdict = overlayObj.value(QStringLiteral("verdict")).toString();
            }
            ek.sn = overlayObj.value(QStringLiteral("sn")).toString();
            ek.scoreText = overlayObj.value(QStringLiteral("scoreText")).toString();
            exportedKeyframes.append(std::move(ek));
        }
    }

    // 4. Query exact nearest raw samples around trigger (-1.0s, 0.0s, +1.0s) for offline HTML report summary.
    QList<ExactPointSnapshot> pointSnapshots;
    if (!queryExactFaultPointSnapshots(dbPath, rec->sessionId, rec->triggerAtMs, &pointSnapshots, error)) {
        return false;
    }

    // 5. report.html (100% offline zero-CDN Fluent-inspired light report)
    const QString reportRel = QStringLiteral("report.html");
    {
        QString html;
        html.reserve(16384);
        const QString reportTitle = tr("故障取证报告 #%1").arg(rec->id);
        const double windowSec = std::max(0.0, double(rec->endAtMs - rec->startAtMs) / 1000.0);

        html += QStringLiteral(
            "<!DOCTYPE html>\n<html lang=\"zh-CN\">\n<head>\n<meta charset=\"utf-8\">\n"
            "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
            "<title>") +
            reportTitle.toHtmlEscaped() +
            QStringLiteral(
                "</title>\n<style>\n"
                "body{margin:0;padding:24px;background:#f3f4f6;color:#1f2937;"
                "font-family:'Segoe UI','PingFang SC','Microsoft YaHei',system-ui,-apple-system,sans-serif;line-height:1.5;}\n"
                ".wrap{max-width:1180px;margin:0 auto;display:flex;flex-direction:column;gap:16px;}\n"
                ".card{background:#ffffff;border:1px solid #e5e7eb;border-radius:10px;padding:18px 20px;"
                "box-shadow:0 1px 2px rgba(0,0,0,0.04);}\n"
                ".hero{display:flex;justify-content:space-between;align-items:flex-start;gap:16px;flex-wrap:wrap;}\n"
                "h1{margin:0 0 6px;font-size:20px;font-weight:600;color:#111827;}\n"
                "h2{margin:0 0 12px;font-size:15px;font-weight:600;color:#111827;}\n"
                ".sub{font-size:13px;color:#4b5563;}\n"
                ".pills{display:flex;gap:8px;flex-wrap:wrap;}\n"
                ".pill{display:inline-block;padding:3px 10px;border-radius:999px;font-size:12px;font-weight:600;"
                "background:#eff6ff;color:#1d4ed8;border:1px solid #dbeafe;}\n"
                ".pill-ng{background:#fef2f2;color:#b91c1c;border-color:#fecaca;}\n"
                ".pill-ok{background:#ecfdf5;color:#047857;border-color:#a7f3d0;}\n"
                "table{width:100%;border-collapse:collapse;font-size:13px;}\n"
                "th,td{text-align:left;padding:8px 10px;border-bottom:1px solid #e5e7eb;vertical-align:top;}\n"
                "th{background:#f9fafb;color:#374151;font-weight:600;white-space:nowrap;}\n"
                ".num{text-align:right;font-variant-numeric:tabular-nums;white-space:nowrap;}\n"
                ".mono{font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;font-size:12px;}\n"
                ".kf-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(300px,1fr));gap:14px;}\n"
                ".kf-card{border:1px solid #e5e7eb;border-radius:8px;overflow:hidden;background:#f9fafb;}\n"
                ".kf-card img{display:block;width:100%;height:auto;background:#0f172a;}\n"
                ".kf-meta{padding:10px 12px;font-size:12px;color:#374151;display:flex;flex-direction:column;gap:4px;}\n"
                ".kf-head{display:flex;justify-content:space-between;align-items:center;gap:8px;font-weight:600;}\n"
                "a{color:#2563eb;text-decoration:none;}\n"
                "a:hover{text-decoration:underline;}\n"
                "</style>\n</head>\n<body>\n<div class=\"wrap\">\n");

        // Header & Metadata Card
        html += QStringLiteral("<section class=\"card\"><div class=\"hero\"><div><h1>") + reportTitle.toHtmlEscaped() +
                QStringLiteral("</h1><div class=\"sub\">") +
                tr("工程：%1 · 触发源：%2 · 触发时间：%3")
                    .arg(rec->projectName.isEmpty() ? QStringLiteral("—") : rec->projectName,
                         rec->triggerSource.isEmpty() ? QStringLiteral("—") : rec->triggerSource,
                         formatTimestampCsv(rec->triggerAtMs))
                    .toHtmlEscaped() +
                QStringLiteral("</div></div><div class=\"pills\">") +
                QStringLiteral("<span class=\"pill\">") + tr("数据点 %1").arg(rec->pointCount).toHtmlEscaped() +
                QStringLiteral("</span><span class=\"pill\">") + tr("采样 %1").arg(rec->sampleCount).toHtmlEscaped() +
                QStringLiteral("</span><span class=\"pill\">") + tr("事件 %1").arg(events.size()).toHtmlEscaped() +
                QStringLiteral("</span><span class=\"pill\">") +
                tr("视觉关键帧 %1").arg(exportedKeyframes.size()).toHtmlEscaped() +
                QStringLiteral("</span></div></div>\n<table style=\"margin-top:12px;\"><tbody>\n");

        const auto addMetaRow = [&](const QString &k, const QString &v) {
            html += QStringLiteral("<tr><th style=\"width:180px;\">") + k.toHtmlEscaped() + QStringLiteral("</th><td>") +
                    v.toHtmlEscaped() + QStringLiteral("</td></tr>\n");
        };
        addMetaRow(tr("故障记录 ID"), QStringLiteral("#%1").arg(rec->id));
        addMetaRow(tr("触发摘要"), rec->triggerSummary.isEmpty() ? QStringLiteral("—") : rec->triggerSummary);
        addMetaRow(tr("触发时间 (0.0s)"), formatTimestampCsv(rec->triggerAtMs));
        addMetaRow(tr("录波时间窗口"), QStringLiteral("%1 ~ %2 (%3 s)")
                                          .arg(formatTimestampCsv(rec->startAtMs), formatTimestampCsv(rec->endAtMs),
                                               QString::number(windowSec, 'f', 2)));
        addMetaRow(tr("证据文件"), QStringLiteral("waveforms.csv · events.csv · manifest.json"));
        html += QStringLiteral("</tbody></table></section>\n");

        // Visual Forensics Section
        if (!exportedKeyframes.isEmpty()) {
            html += QStringLiteral("<section class=\"card\"><h2>") + tr("现场视觉取证").toHtmlEscaped() +
                    QStringLiteral("</h2><div class=\"kf-grid\">\n");
            for (const ExportedKeyframe &ek : exportedKeyframes) {
                const double relSec = double(ek.row.timestampMs - rec->triggerAtMs) / 1000.0;
                const QString deltaStr =
                    (relSec > 0.0 ? QStringLiteral("+") : QString()) + QString::number(relSec, 'f', 3) + QStringLiteral("s");
                const QString camName = ek.row.cameraTitle.isEmpty() ? ek.row.cameraId : ek.row.cameraTitle;
                const QString verdictClass =
                    ek.verdict.compare(QStringLiteral("NG"), Qt::CaseInsensitive) == 0
                        ? QStringLiteral("pill pill-ng")
                        : (ek.verdict.compare(QStringLiteral("OK"), Qt::CaseInsensitive) == 0
                               ? QStringLiteral("pill pill-ok")
                               : QStringLiteral("pill"));

                html += QStringLiteral("<div class=\"kf-card\"><img src=\"") + ek.annotatedRelPath.toHtmlEscaped() +
                        QStringLiteral("\" alt=\"") + camName.toHtmlEscaped() +
                        QStringLiteral("\"><div class=\"kf-meta\"><div class=\"kf-head\"><span>") +
                        camName.toHtmlEscaped() + QStringLiteral(" · ") + ek.row.roleTag.toHtmlEscaped() +
                        QStringLiteral("</span>");
                if (!ek.verdict.isEmpty()) {
                    html += QStringLiteral("<span class=\"") + verdictClass + QStringLiteral("\">") +
                            ek.verdict.toHtmlEscaped() + QStringLiteral("</span>");
                }
                html += QStringLiteral("</div><div class=\"mono\">Δt=") + deltaStr.toHtmlEscaped() +
                        QStringLiteral(" · ") + formatTimestampCsv(ek.row.timestampMs).toHtmlEscaped() +
                        QStringLiteral(" · %1×%2</div>").arg(ek.row.width).arg(ek.row.height);
                if (!ek.sn.isEmpty() || !ek.scoreText.isEmpty()) {
                    QStringList extra;
                    if (!ek.sn.isEmpty()) {
                        extra.append(QStringLiteral("SN: ") + ek.sn);
                    }
                    if (!ek.scoreText.isEmpty()) {
                        extra.append(tr("置信度: %1").arg(ek.scoreText));
                    }
                    html += QStringLiteral("<div>") + extra.join(QStringLiteral(" · ")).toHtmlEscaped() +
                            QStringLiteral("</div>");
                }
                html += QStringLiteral("<div><a href=\"") + ek.rawRelPath.toHtmlEscaped() + QStringLiteral("\">") +
                        tr("查看原始 JPEG").toHtmlEscaped() + QStringLiteral("</a></div></div></div>\n");
            }
            html += QStringLiteral("</div></section>\n");
        }

        // Key Point Values Around Trigger
        if (!pointSnapshots.isEmpty()) {
            html += QStringLiteral("<section class=\"card\"><h2>") + tr("触发时刻关键数据点快照").toHtmlEscaped() +
                    QStringLiteral("</h2><table><thead><tr><th>") + tr("数据点").toHtmlEscaped() +
                    QStringLiteral("</th><th class=\"num\">-1.0s</th><th class=\"num\">0.0s</th>"
                                   "<th class=\"num\">+1.0s</th><th class=\"num\">") +
                    tr("最小值").toHtmlEscaped() + QStringLiteral("</th><th class=\"num\">") +
                    tr("最大值").toHtmlEscaped() + QStringLiteral("</th><th class=\"num\">") +
                    tr("平均值").toHtmlEscaped() + QStringLiteral("</th></tr></thead><tbody>\n");
            for (const ExactPointSnapshot &s : std::as_const(pointSnapshots)) {
                html += QStringLiteral("<tr><td>") + s.pointName.toHtmlEscaped() +
                        QStringLiteral("</td><td class=\"num mono\">") +
                        formatOptionalMetric(s.preValue).toHtmlEscaped() +
                        QStringLiteral("</td><td class=\"num mono\"><strong>") +
                        formatOptionalMetric(s.zeroValue).toHtmlEscaped() +
                        QStringLiteral("</strong></td><td class=\"num mono\">") +
                        formatOptionalMetric(s.postValue).toHtmlEscaped() +
                        QStringLiteral("</td><td class=\"num mono\">") +
                        (s.hasNumeric ? QString::number(s.minValue, 'g', 6) : QStringLiteral("—")).toHtmlEscaped() +
                        QStringLiteral("</td><td class=\"num mono\">") +
                        (s.hasNumeric ? QString::number(s.maxValue, 'g', 6) : QStringLiteral("—")).toHtmlEscaped() +
                        QStringLiteral("</td><td class=\"num mono\">") +
                        (s.hasNumeric ? QString::number(s.avgValue, 'g', 6) : QStringLiteral("—")).toHtmlEscaped() +
                        QStringLiteral("</td></tr>\n");
            }
            html += QStringLiteral("</tbody></table></section>\n");
        }

        // Multi-source Event Timeline Table
        html += QStringLiteral("<section class=\"card\"><h2>") + tr("多源同步事件时间轴").toHtmlEscaped() +
                QStringLiteral("</h2><table><thead><tr><th class=\"num\">Δt (s)</th><th>") +
                tr("时间").toHtmlEscaped() + QStringLiteral("</th><th>") + tr("类型").toHtmlEscaped() +
                QStringLiteral("</th><th>") + tr("来源").toHtmlEscaped() + QStringLiteral("</th><th>") +
                tr("摘要与详情").toHtmlEscaped() + QStringLiteral("</th></tr></thead><tbody>\n");
        constexpr qsizetype kMaxHtmlEvents = 2000;
        const qsizetype shownEvents = std::min(events.size(), kMaxHtmlEvents);
        for (qsizetype i = 0; i < shownEvents; ++i) {
            const FaultEventRow &ev = events.at(i);
            const double relSec = double(ev.timestampMs - rec->triggerAtMs) / 1000.0;
            const QString dtStr =
                (relSec > 0.0 ? QStringLiteral("+") : QString()) + QString::number(relSec, 'f', 3);
            const QString fullText =
                ev.detail.isEmpty() ? ev.summary
                                    : (ev.summary.isEmpty() ? ev.detail
                                                            : QStringLiteral("%1 — %2").arg(ev.summary, ev.detail));
            html += QStringLiteral("<tr><td class=\"num mono\">") + dtStr.toHtmlEscaped() +
                    QStringLiteral("</td><td class=\"mono\">") + formatTimestampCsv(ev.timestampMs).toHtmlEscaped() +
                    QStringLiteral("</td><td>") + faultEventKindCsvLabel(ev.kind).toHtmlEscaped() +
                    QStringLiteral("</td><td>") + ev.source.toHtmlEscaped() + QStringLiteral("</td><td>") +
                    fullText.toHtmlEscaped() + QStringLiteral("</td></tr>\n");
        }
        if (events.size() > shownEvents) {
            html += QStringLiteral("<tr><td colspan=\"5\" class=\"sub\">") +
                    tr("仅展示前 %1 条事件（共 %2 条），完整记录请查看 events.csv")
                        .arg(shownEvents)
                        .arg(events.size())
                        .toHtmlEscaped() +
                    QStringLiteral("</td></tr>\n");
        }
        html += QStringLiteral("</tbody></table></section>\n</div>\n</body>\n</html>\n");

        QSaveFile reportFile(rootDir.filePath(reportRel));
        if (!reportFile.open(QIODevice::WriteOnly)) {
            if (error) {
                *error = tr("无法写入 HTML 报告：%1").arg(reportFile.errorString());
            }
            return false;
        }
        const QByteArray bytes = html.toUtf8();
        if (reportFile.write(bytes) != bytes.size() || !reportFile.commit()) {
            reportFile.cancelWriting();
            if (error) {
                *error = tr("保存 HTML 报告失败：%1").arg(reportFile.errorString());
            }
            return false;
        }
    }
    if (!appendManifestEntry(rootDir, reportRel, manifestFiles, error)) {
        return false;
    }

    // 6. manifest.json (version 1 + fault metadata + SHA-256 for every exported file)
    {
        QJsonObject faultObj;
        faultObj.insert(QStringLiteral("id"), rec->id);
        faultObj.insert(QStringLiteral("sessionId"), rec->sessionId);
        faultObj.insert(QStringLiteral("projectName"), rec->projectName);
        faultObj.insert(QStringLiteral("triggerAtMs"), rec->triggerAtMs);
        faultObj.insert(QStringLiteral("startAtMs"), rec->startAtMs);
        faultObj.insert(QStringLiteral("endAtMs"), rec->endAtMs);
        faultObj.insert(QStringLiteral("triggerSource"), rec->triggerSource);
        faultObj.insert(QStringLiteral("triggerSummary"), rec->triggerSummary);
        faultObj.insert(QStringLiteral("pointCount"), rec->pointCount);
        faultObj.insert(QStringLiteral("sampleCount"), rec->sampleCount);
        faultObj.insert(QStringLiteral("eventCount"), qint64(events.size()));
        faultObj.insert(QStringLiteral("keyframeCount"), int(exportedKeyframes.size()));

        QJsonObject manifest;
        manifest.insert(QStringLiteral("version"), 1);
        manifest.insert(QStringLiteral("generatedAtUtc"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        manifest.insert(QStringLiteral("fault"), faultObj);
        manifest.insert(QStringLiteral("files"), manifestFiles);

        QSaveFile mf(rootDir.filePath(QStringLiteral("manifest.json")));
        if (!mf.open(QIODevice::WriteOnly)) {
            if (error) {
                *error = tr("无法写入 manifest.json：%1").arg(mf.errorString());
            }
            return false;
        }
        const QByteArray jsonBytes = QJsonDocument(manifest).toJson(QJsonDocument::Indented);
        if (mf.write(jsonBytes) != jsonBytes.size() || !mf.commit()) {
            mf.cancelWriting();
            if (error) {
                *error = tr("保存 manifest.json 失败：%1").arg(mf.errorString());
            }
            return false;
        }
    }

    // 7. Atomically publish the staged directory into targetAbs (replacing any older capture cleanly).
    if (QFileInfo::exists(targetAbs)) {
        const QString backupPath =
            QDir(parentPath)
                .filePath(QStringLiteral(".tmp_fhmi_bundle_old_%1")
                              .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        if (!QDir().rename(targetAbs, backupPath)) {
            if (error) {
                *error = tr("无法创建取证包输出目录：%1").arg(trimmedDir);
            }
            return false;
        }
        if (!QDir().rename(stagePath, targetAbs)) {
            QDir().rename(backupPath, targetAbs);
            if (error) {
                *error = tr("无法创建取证包输出目录：%1").arg(trimmedDir);
            }
            return false;
        }
        stageGuard.active = false;
        QDir(backupPath).removeRecursively();
    } else {
        if (!QDir().rename(stagePath, targetAbs)) {
            if (error) {
                *error = tr("无法创建取证包输出目录：%1").arg(trimmedDir);
            }
            return false;
        }
        stageGuard.active = false;
    }

    return true;
}

} // namespace fhmi

#include "history_store.moc"
