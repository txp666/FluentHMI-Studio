#pragma once

#include "core/can_frame.h"
#include "core/data_source.h"
#include "runtime/history_store.h"
#include "runtime/project_data.h"

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimer>

#include <deque>
#include <functional>

class QThread;

namespace fhmi {

class CanLink;
class CommHub;
class FaultSaveWorker;

class FaultRecorder : public QObject
{
    Q_OBJECT
    friend class FaultSaveWorker;
  public:
    enum class State
    {
        Disarmed,
        Armed,
        CapturingPost,
    };

    struct Config
    {
        bool autoArmOnStart = false;
        int preTriggerSec = 30;       // 1..600
        int postTriggerSec = 10;      // 1..600
        int sampleIntervalMs = 100;   // 20..5000
        bool recordAllPoints = true;
        QStringList selectedPoints;
        bool capturePackets = true;
        bool captureAlarms = true;
        bool captureOperations = true;
        bool captureVision = true;
        bool triggerOnAlarm = true;
        int minAlarmLevel = 1;        // 1..3
        QStringList selectedAlarmIds; // empty => all alarms >= minAlarmLevel
        QString triggerCondition;     // optional T["point"] expression validated via Expression::references
        QString outputDir;            // empty => default AppLocalDataLocation/recordings/<hash>

        QJsonObject toJson() const;
        static Config fromJson(const QJsonObject &json);
    };

    struct Status
    {
        State state = State::Disarmed;
        qint64 bufferedSpanMs = 0;
        int bufferedFrameCount = 0;
        int bufferedSampleCount = 0;
        int bufferedEventCount = 0;
        qint64 activeTriggerAtMs = 0;
        qint64 activeCaptureEndMs = 0;
        QString activeTriggerSummary;
        quint64 capturedFaultCount = 0;
        qint64 lastFaultId = 0;
        QString effectiveDbPath;
        QString lastError;
    };

    FaultRecorder(ProjectData *data, CommHub *hub, QObject *parent = nullptr);
    ~FaultRecorder() override;

    void configureProject(const QJsonObject &logic, const QString &projectName, const QString &storageKey = {});
    Config config() const { return m_config; }
    void setConfig(const Config &config);

    bool setArmed(bool armed, QString *error = nullptr);
    void stop();
    bool triggerManual(const QString &reason = {}, QString *error = nullptr);
    bool finalizeActiveCapture(QString *error = nullptr);
    void flush();
    bool hasPendingSaves() const { return m_pendingSaves > 0; }
    void recordOperation(const QString &source, const QString &summary, const QString &detail = {});
    void pushVisionFrame(const QString &cameraId, const QString &cameraTitle, qint64 timestampMs,
                         const QByteArray &jpegBytes, int width, int height, const QString &overlayJson);

    State state() const { return m_state; }
    bool isArmed() const { return m_state != State::Disarmed; }
    bool isCapturingPost() const { return m_state == State::CapturingPost; }
    Status status() const;

    QString defaultOutputDir() const;
    QString effectiveOutputDir() const;
    QString effectiveSqlitePath() const;
    QStringList allPointNames() const { return m_allPoints; }

    // Deterministic test hooks (0-sleep)
    void setClock(std::function<qint64()> clock);
    qint64 nowEpochMs() const;
    void sampleNow();
    void stepCapture();
    void setCaptureSampleLimitsForTest(qsizetype maxPreSamples, qsizetype maxPostSamples);

    void saveToSettings() const;
    void loadFromSettings();

    static QString eventKindLabel(FaultEventKind kind);

  signals:
    void projectConfigured();
    void stateChanged();
    void statsUpdated();
    void faultCaptured(qint64 faultId);
    void errorOccurred(const QString &message);

  private:
    struct RingFrame
    {
        qint64 timestampMs = 0;
        QList<HistorySample> samples;
    };

    struct VisionRingFrame
    {
        QString cameraId;
        QString cameraTitle;
        qint64 timestampMs = 0;
        int width = 0;
        int height = 0;
        QByteArray jpegBytes;
        QString overlayJson;
    };

    struct ActiveCapture
    {
        qint64 triggerAtMs = 0;
        qint64 startAtMs = 0;
        qint64 endAtMs = 0;
        QString triggerSource;
        QString triggerSummary;
        QList<HistorySample> samples;
        QList<FaultEventRow> events;
        QList<FaultKeyframeRow> keyframes;
        QSet<QString> capturedPostCameras;
        QHash<QString, VisionRingFrame> fallbackPostFrames;
        qsizetype postSampleCount = 0;
        bool postTruncated = false;
    };

    static Config sanitizeConfig(Config config);
    static QString formatSourceLabel(const DataSource &source, const QString &fallback);
    static QString formatCompactHex(const QByteArray &bytes);
    static FaultKeyframeRow toKeyframeRow(const VisionRingFrame &frame, const QString &roleTag);
    qint64 visionRingWindowMs() const;
    void pruneVisionRingForCamera(const QString &cameraId, qint64 anchorMs);
    void enforceVisionRingByteCap();
    void pruneVisionRings(qint64 nowMs);
    void clearVisionRings();

    QString settingsKey() const;
    QStringList resolveTargetPoints(const Config &cfg) const;
    bool evaluateTriggerCondition() const;
    bool matchesAlarmTrigger(const AlarmState &alarm) const;

    void onSampleTick();
    void onValuesChanged();
    void onAlarmRaised(const AlarmState &alarm);
    void onAlarmsChanged();
    void onRawReceived(const QByteArray &bytes, const DataSource &source);
    void onBytesSent(const QByteArray &bytes, const DataSource &source);
    void onCanFrames(CanLink *link, const QList<CanFrame> &frames, bool sent, const DataSource &source);

    void capturePointFrame(qint64 timestampMs);
    void appendEvent(qint64 timestampMs, FaultEventKind kind, const QString &source, const QString &summary,
                     const QString &detail = {});
    void pruneRingBuffers(qint64 nowMs);
    void beginOrExtendCapture(qint64 triggerMs, const QString &triggerSource, const QString &triggerSummary,
                              const QString &triggerDetail = {});
    void syncAlarmSnapshot();
    void reportError(const QString &message);
    void ensureSaveWorker();
    void drainCompletedSaves();

    QPointer<ProjectData> m_data;
    QPointer<CommHub> m_hub;
    QTimer m_timer;
    std::function<qint64()> m_clock;
    QThread *m_saveThread = nullptr;
    FaultSaveWorker *m_saveWorker = nullptr;
    int m_pendingSaves = 0;
    quint64 m_projectGeneration = 0;
    bool m_lastSaveSucceeded = true;
    bool m_destroying = false;
    qsizetype m_maxPreCaptureSamples = 600000;
    qsizetype m_maxPostCaptureSamples = 600000;

    QString m_projectName;
    QString m_storageKey;
    bool m_hasProjectSchema = false;
    QStringList m_allPoints;
    QStringList m_activePoints;

    Config m_config;
    Config m_activeConfig;
    State m_state = State::Disarmed;

    std::deque<RingFrame> m_pointRing;
    qint64 m_ringSampleCount = 0;
    std::deque<FaultEventRow> m_eventRing;
    QHash<QString, std::deque<VisionRingFrame>> m_visionRings;
    qint64 m_visionRingTotalBytes = 0;
    qint64 m_lastPointCaptureMs = 0;
    bool m_lastConditionActive = false;

    QHash<QString, AlarmState> m_activeAlarms;
    ActiveCapture m_activeCapture;

    quint64 m_capturedFaultCount = 0;
    qint64 m_lastFaultId = 0;
    QString m_lastError;
};

} // namespace fhmi
