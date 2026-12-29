#pragma once

#include "runtime/project_data.h"

#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimer>

#include <functional>
#include <optional>

namespace fhmi {

class HistoryStore;
class ProjectData;

class DataRecorder : public QObject
{
    Q_OBJECT
  public:
    enum class Mode { Periodic, OnChange, Condition };
    enum class RotationPolicy { ByRows, BySizeMb, ByDurationMinutes };

    struct Config
    {
        bool recordAllPoints = true;
        QStringList selectedPoints;
        Mode mode = Mode::Periodic;
        int intervalMs = 1000;             // 50..86400000
        double changeDeadband = 0.0;       // for OnChange numeric points
        QString triggerCondition;          // T["point"] expression for Condition mode
        bool enableSqlite = true;
        bool enableCsv = true;
        QString outputDir;                 // empty => default AppLocalDataLocation/recordings/<key>
        QString filePrefix = QStringLiteral("record");
        RotationPolicy rotation = RotationPolicy::ByRows;
        int maxRowsPerFile = 50000;        // 100..5000000
        int maxSizeMb = 20;                // 1..2048
        int maxDurationMinutes = 60;       // 1..10080

        QJsonObject toJson() const;
        static Config fromJson(const QJsonObject &json);
    };

    struct Status
    {
        bool recording = false;
        qint64 sessionId = 0;
        quint64 recordedRows = 0;
        quint64 recordedSamples = 0;
        quint64 writtenSamples = 0;
        quint64 droppedSamples = 0;
        int pendingQueueDepth = 0;
        qint64 maxCommitLatencyMs = 0;
        int csvVolumeIndex = 0;
        QString currentSqlitePath;
        QString currentCsvPath;
        QString lastError;
    };

    explicit DataRecorder(ProjectData *data, QObject *parent = nullptr);
    ~DataRecorder() override;

    void configureProject(const QJsonObject &logic, const QString &projectName, const QString &storageKey = {});
    Config config() const { return m_config; }
    void setConfig(const Config &config);

    bool start(QString *error = nullptr);
    void stop();
    bool isRecording() const { return m_status.recording; }
    Status status() const;

    QString defaultOutputDir() const;
    QString effectiveOutputDir() const;
    QString effectiveSqlitePath() const;
    QStringList allPointNames() const { return m_allPoints; }

    // Deterministic test hooks (0-sleep tests!)
    void setClock(std::function<qint64()> clock);
    qint64 nowEpochMs() const;
    void recordNow(); // captures a row immediately if recording (respecting Condition mode if applicable)
    void flush();     // flushes both SQLite & CSV buffers to disk
    void setMaxCsvBytesForTest(qint64 bytes);

    static QString modeLabel(Mode mode);
    static QString rotationLabel(RotationPolicy policy);

    void saveToSettings() const;
    void loadFromSettings();

  signals:
    void projectConfigured();
    void stateChanged();
    void statsUpdated();
    void errorOccurred(const QString &message);

  private:
    struct LastPointState
    {
        QVariant rawValue;
        std::optional<double> numValue;
        QString textValue;
        DataQuality quality = DataQuality::Waiting;
    };

    static Config sanitizeConfig(Config config);
    QStringList resolveTargetPoints() const;
    QString settingsKey() const;
    bool evaluateTriggerCondition() const;
    void onValuesChanged();
    void onTimerTick();
    void captureRow(qint64 timestampMs);
    bool openNextCsvVolume(qint64 timestampMs, QString *error);
    void closeCsvVolume();
    bool writeCsvRow(qint64 timestampMs, const QStringList &values, QString *error);
    void flushPendingCsv();
    void reportError(const QString &message);

    QPointer<ProjectData> m_data;
    HistoryStore *m_store = nullptr;
    QTimer m_timer;
    QTimer m_csvFlushTimer;
    std::function<qint64()> m_clock;

    QString m_projectName;
    QString m_storageKey;
    bool m_hasProjectSchema = false;
    QStringList m_allPoints;
    QStringList m_activePoints;

    Config m_config;
    Config m_activeConfig;
    Status m_status;
    bool m_csvFailed = false;
    quint64 m_sessionGeneration = 0;
    quint64 m_csvWrittenSamples = 0;
    bool m_hasSqliteSession = false;

    QHash<QString, LastPointState> m_lastRecorded;
    bool m_lastConditionActive = false;

    QFile m_csvFile;
    QString m_csvOutputDir;
    QString m_csvSessionBase;
    qint64 m_csvRowsInVolume = 0;
    qint64 m_csvBytesInVolume = 0;
    qint64 m_csvVolumeStartedAtMs = 0;
    qint64 m_lastCsvFlushMs = 0;
    int m_csvRowsSinceFlush = 0;
    qint64 m_maxCsvBytesForTest = 0;
};

} // namespace fhmi
