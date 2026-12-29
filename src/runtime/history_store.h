#pragma once

#include <QtCore/QByteArray>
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

enum class FaultEventKind
{
    Alarm = 0,
    PacketRx = 1,
    PacketTx = 2,
    Operation = 3,
    Trigger = 4,
};

struct FaultRecordSummary
{
    qint64 id = 0;
    qint64 sessionId = 0;
    QString projectName;
    qint64 triggerAtMs = 0;
    qint64 startAtMs = 0;
    qint64 endAtMs = 0;
    QString triggerSource;
    QString triggerSummary;
    int pointCount = 0;
    qint64 sampleCount = 0;
    qint64 eventCount = 0;
    int keyframeCount = 0;
};

struct FaultKeyframeRow
{
    qint64 id = 0;
    qint64 faultId = 0;
    QString cameraId;
    QString cameraTitle;
    qint64 timestampMs = 0;
    QString roleTag;
    int width = 0;
    int height = 0;
    QByteArray jpegBytes;
    QString overlayJson;
};

struct FaultEventRow
{
    qint64 id = 0;
    qint64 faultId = 0;
    qint64 timestampMs = 0;
    FaultEventKind kind = FaultEventKind::Alarm;
    QString source;
    QString summary;
    QString detail;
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
    quint64 enqueuedSamples() const;
    quint64 droppedSamples() const;
    int pendingQueueDepth() const;
    qint64 maxCommitLatencyMs() const;
    void resetStats();
    void setMaxPendingSamplesForTest(qsizetype limit);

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

    // Fault recorder persistence APIs (each opens & closes a unique SQLite connection cleanly).
    static qint64 saveFaultCapture(const QString &dbPath, const FaultRecordSummary &meta,
                                   const QList<HistorySample> &samples, const QList<FaultEventRow> &events,
                                   QString *error = nullptr, const QList<FaultKeyframeRow> &keyframes = {});
    static qint64 saveFaultCapture(const QString &dbPath, const FaultRecordSummary &meta,
                                   const QList<HistorySample> &samples, const QList<FaultEventRow> &events,
                                   const QList<FaultKeyframeRow> &keyframes, QString *error = nullptr);
    static QList<FaultRecordSummary> listFaultRecords(const QString &dbPath, QString *error = nullptr);
    static std::optional<FaultRecordSummary> getFaultRecord(const QString &dbPath, qint64 faultId,
                                                            QString *error = nullptr);
    static QList<FaultEventRow> queryFaultEvents(const QString &dbPath, qint64 faultId, QString *error = nullptr);
    static QList<FaultKeyframeRow> queryFaultKeyframes(const QString &dbPath, qint64 faultId,
                                                       QString *error = nullptr);
    static bool deleteFaultRecord(const QString &dbPath, qint64 faultId, QString *error = nullptr);
    static bool exportFaultToCsv(const QString &dbPath, qint64 faultId, const QString &waveformCsvPath,
                                 const QString &eventsCsvPath, QString *error = nullptr);
    static bool exportFaultEvidenceBundle(const QString &dbPath, qint64 faultId, const QString &outputDir,
                                          QString *error = nullptr);

  signals:
    void storageError(const QString &message);
    void batchCommitted(quint64 totalWritten);

  private:
    friend class HistoryStoreWorker;
    struct SharedQueueState;

    QThread *m_thread = nullptr;
    HistoryStoreWorker *m_worker = nullptr;
    std::shared_ptr<SharedQueueState> m_queue;
    std::shared_ptr<std::atomic<quint64>> m_writtenSamples;
    std::shared_ptr<std::atomic<quint64>> m_enqueuedSamples;
    std::shared_ptr<std::atomic<quint64>> m_droppedSamples;
    std::shared_ptr<std::atomic<int>> m_pendingQueueDepth;
    std::shared_ptr<std::atomic<qint64>> m_maxCommitLatencyMs;
    std::shared_ptr<std::atomic<qsizetype>> m_maxPendingSamples;
    quint64 m_sessionGeneration = 0;
    qint64 m_activeSessionId = 0;
    QString m_activeDbPath;
    bool m_open = false;
};

} // namespace fhmi
