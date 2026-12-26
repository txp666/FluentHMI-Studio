#pragma once

#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPair>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <atomic>
#include <memory>
#include <optional>

class QThread;

namespace fhmi {

class HistoryStoreWorker;

struct HistorySession
{
    qint64 id = 0;
    QString projectName;
    qint64 startedAtMs = 0;
    qint64 endedAtMs = 0;
    QString mode;
    QString note;
    qint64 sampleCount = 0;
};

struct HistorySample
{
    qint64 timestampMs = 0;
    QString pointName;
    std::optional<double> numValue;
    QString textValue;
    int quality = 0; // static_cast<int>(DataQuality)
};

struct HistoryPointSeries
{
    QString pointName;
    QList<QPair<qint64, double>> points; // (tsMs, numValue); downsampled via min/max buckets when dense
    double minValue = 0.0;
    double maxValue = 0.0;
    double avgValue = 0.0;
    qint64 totalSamples = 0;
    bool hasNumeric = false;
};

struct HistoryTableRow
{
    qint64 timestampMs = 0;
    QString pointName;
    QString displayValue;
    int quality = 0;
};

class HistoryStore : public QObject
{
    Q_OBJECT
  public:
    explicit HistoryStore(QObject *parent = nullptr);
    ~HistoryStore() override;

    // Async background SQLite writer session (dedicated QThread, WAL mode, batched BEGIN IMMEDIATE ... COMMIT).
    bool openSession(const QString &dbPath, const QString &projectName, const QString &modeLabel,
                     qint64 startedAtMs, const QString &note = {}, QString *error = nullptr);
    void enqueueSamples(QList<HistorySample> samples);
    void flush(); // synchronously flushes queued batches to SQLite (safe for unit tests & shutdown)
    void closeSession(qint64 endedAtMs);
    bool isOpen() const;
    qint64 activeSessionId() const;
    QString activeDbPath() const;
    quint64 writtenSamples() const;

    // Static read-only query APIs (each opens & closes a unique connection name cleanly via QSqlDatabase::removeDatabase).
    static QList<HistorySession> listSessions(const QString &dbPath, QString *error = nullptr);
    static QStringList listSessionPoints(const QString &dbPath, qint64 sessionId, QString *error = nullptr);
    static QPair<qint64, qint64> sessionTimeBounds(const QString &dbPath, qint64 sessionId, QString *error = nullptr);
    static QList<HistoryPointSeries> querySeries(const QString &dbPath, qint64 sessionId,
                                                 const QStringList &pointNames, qint64 fromMs, qint64 toMs,
                                                 int maxBuckets = 1000, QString *error = nullptr);
    static QList<HistoryTableRow> queryTableRows(const QString &dbPath, qint64 sessionId,
                                                 const QStringList &pointNames, qint64 fromMs, qint64 toMs,
                                                 int limit = 2000, int offset = 0, QString *error = nullptr);
    static bool exportQueryToCsv(const QString &dbPath, qint64 sessionId, const QStringList &pointNames,
                                 qint64 fromMs, qint64 toMs, const QString &csvPath, QString *error = nullptr);

  signals:
    void storageError(const QString &message);
    void batchCommitted(quint64 totalWritten);

  private:
    QThread *m_thread = nullptr;
    HistoryStoreWorker *m_worker = nullptr;
    std::shared_ptr<std::atomic<quint64>> m_writtenSamples;
    qint64 m_activeSessionId = 0;
    QString m_activeDbPath;
    bool m_open = false;
};

} // namespace fhmi
