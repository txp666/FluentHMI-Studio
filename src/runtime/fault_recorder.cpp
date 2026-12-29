#include "runtime/fault_recorder.h"

#include "comm/comm_hub.h"
#include "core/binding.h"
#include "core/expression.h"
#include "core/project_logic.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QMetaObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fhmi {

class FaultSaveWorker : public QObject
{
  public:
    struct SaveResult
    {
        quint64 generation = 0;
        qint64 faultId = 0;
        QString error;
    };

    explicit FaultSaveWorker(QObject *parent = nullptr) : QObject(parent) {}

    void saveCapture(quint64 generation, const QString &dbPath, const FaultRecordSummary &meta,
                     const QList<HistorySample> &samples, const QList<FaultEventRow> &events,
                     const QList<FaultKeyframeRow> &keyframes, const QPointer<FaultRecorder> &owner)
    {
        QString saveErr;
        const qint64 faultId = HistoryStore::saveFaultCapture(dbPath, meta, samples, events, &saveErr, keyframes);
        {
            QMutexLocker lock(&m_mutex);
            m_completed.append(SaveResult{generation, faultId, saveErr});
        }
        if (owner) {
            QMetaObject::invokeMethod(
                owner,
                [owner]() {
                    if (owner) {
                        owner->drainCompletedSaves();
                    }
                },
                Qt::QueuedConnection);
        }
    }

    QList<SaveResult> takeCompleted()
    {
        QMutexLocker lock(&m_mutex);
        QList<SaveResult> out;
        out.swap(m_completed);
        return out;
    }

  private:
    QMutex m_mutex;
    QList<SaveResult> m_completed;
};

namespace {

constexpr int kMinPreTriggerSec = 1;
constexpr int kMaxPreTriggerSec = 600;
constexpr int kMinPostTriggerSec = 1;
constexpr int kMaxPostTriggerSec = 600;
constexpr int kMinSampleIntervalMs = 20;
constexpr int kMaxSampleIntervalMs = 5000;
constexpr int kMinAlarmLevel = 1;
constexpr int kMaxAlarmLevel = 3;
constexpr qsizetype kMaxRingFrames = 12000;
constexpr qsizetype kMaxRingEvents = 6000;
constexpr qsizetype kMaxVisionRingFramesPerCamera = 30;
constexpr qsizetype kMaxVisionFrameBytes = 512 * 1024;
constexpr qint64 kMaxTotalVisionRingBytes = 16LL * 1024LL * 1024LL;
constexpr int kMaxVisionCameras = 8;
constexpr int kMaxPendingSaves = 8;
constexpr qsizetype kMaxActiveCaptureEvents = 30000;
constexpr qint64 kPreTriggerGraceMs = 500;
constexpr qint64 kMinMaxPostWindowMs = 120000;
constexpr qsizetype kMaxHexPreviewBytes = 96;

QStringList dedupeStrings(const QStringList &items)
{
    QStringList out;
    QSet<QString> seen;
    out.reserve(items.size());
    for (const QString &item : items) {
        if (!item.isEmpty() && !seen.contains(item)) {
            seen.insert(item);
            out.append(item);
        }
    }
    return out;
}

} // namespace

QJsonObject FaultRecorder::Config::toJson() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("autoArmOnStart"), autoArmOnStart);
    obj.insert(QStringLiteral("preTriggerSec"), preTriggerSec);
    obj.insert(QStringLiteral("postTriggerSec"), postTriggerSec);
    obj.insert(QStringLiteral("sampleIntervalMs"), sampleIntervalMs);
    obj.insert(QStringLiteral("recordAllPoints"), recordAllPoints);
    obj.insert(QStringLiteral("selectedPoints"), QJsonArray::fromStringList(selectedPoints));
    obj.insert(QStringLiteral("capturePackets"), capturePackets);
    obj.insert(QStringLiteral("captureAlarms"), captureAlarms);
    obj.insert(QStringLiteral("captureOperations"), captureOperations);
    obj.insert(QStringLiteral("captureVision"), captureVision);
    obj.insert(QStringLiteral("triggerOnAlarm"), triggerOnAlarm);
    obj.insert(QStringLiteral("minAlarmLevel"), minAlarmLevel);
    obj.insert(QStringLiteral("selectedAlarmIds"), QJsonArray::fromStringList(selectedAlarmIds));
    obj.insert(QStringLiteral("triggerCondition"), triggerCondition);
    obj.insert(QStringLiteral("outputDir"), outputDir);
    return obj;
}

FaultRecorder::Config FaultRecorder::Config::fromJson(const QJsonObject &json)
{
    Config cfg;
    cfg.autoArmOnStart = json.value(QStringLiteral("autoArmOnStart")).toBool(cfg.autoArmOnStart);
    cfg.preTriggerSec = json.value(QStringLiteral("preTriggerSec")).toInt(cfg.preTriggerSec);
    cfg.postTriggerSec = json.value(QStringLiteral("postTriggerSec")).toInt(cfg.postTriggerSec);
    cfg.sampleIntervalMs = json.value(QStringLiteral("sampleIntervalMs")).toInt(cfg.sampleIntervalMs);
    cfg.recordAllPoints = json.value(QStringLiteral("recordAllPoints")).toBool(cfg.recordAllPoints);
    for (const QJsonValue &entry : json.value(QStringLiteral("selectedPoints")).toArray()) {
        const QString name = entry.toString();
        if (!name.isEmpty()) {
            cfg.selectedPoints.append(name);
        }
    }
    cfg.capturePackets = json.value(QStringLiteral("capturePackets")).toBool(cfg.capturePackets);
    cfg.captureAlarms = json.value(QStringLiteral("captureAlarms")).toBool(cfg.captureAlarms);
    cfg.captureOperations = json.value(QStringLiteral("captureOperations")).toBool(cfg.captureOperations);
    cfg.captureVision = json.value(QStringLiteral("captureVision")).toBool(cfg.captureVision);
    cfg.triggerOnAlarm = json.value(QStringLiteral("triggerOnAlarm")).toBool(cfg.triggerOnAlarm);
    cfg.minAlarmLevel = json.value(QStringLiteral("minAlarmLevel")).toInt(cfg.minAlarmLevel);
    for (const QJsonValue &entry : json.value(QStringLiteral("selectedAlarmIds")).toArray()) {
        const QString id = entry.toString();
        if (!id.isEmpty()) {
            cfg.selectedAlarmIds.append(id);
        }
    }
    cfg.triggerCondition = json.value(QStringLiteral("triggerCondition")).toString();
    cfg.outputDir = json.value(QStringLiteral("outputDir")).toString();
    return sanitizeConfig(std::move(cfg));
}

FaultRecorder::FaultRecorder(ProjectData *data, CommHub *hub, QObject *parent)
    : QObject(parent), m_data(data), m_hub(hub)
{
    m_timer.setInterval(m_config.sampleIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &FaultRecorder::onSampleTick);

    if (m_data) {
        connect(m_data, &ProjectData::valuesChanged, this, &FaultRecorder::onValuesChanged);
        connect(m_data, &ProjectData::alarmRaised, this, &FaultRecorder::onAlarmRaised);
        connect(m_data, &ProjectData::alarmsChanged, this, &FaultRecorder::onAlarmsChanged);
    }
    if (m_hub) {
        connect(m_hub, &CommHub::rawReceived, this, &FaultRecorder::onRawReceived);
        connect(m_hub, &CommHub::bytesSent, this, &FaultRecorder::onBytesSent);
        connect(m_hub, &CommHub::canFrames, this, &FaultRecorder::onCanFrames);
    }
}

FaultRecorder::~FaultRecorder()
{
    m_destroying = true;
    stop();
    if (m_saveThread) {
        m_saveThread->quit();
        m_saveThread->wait();
        delete m_saveWorker;
        m_saveWorker = nullptr;
        delete m_saveThread;
        m_saveThread = nullptr;
    }
}

void FaultRecorder::configureProject(const QJsonObject &logic, const QString &projectName, const QString &storageKey)
{
    stop();
    ++m_projectGeneration;

    m_projectName = projectName;
    m_storageKey = storageKey;
    m_hasProjectSchema = true;
    m_allPoints.clear();

    QSet<QString> seen;
    const QStringList names = dataPointNames(logic);
    for (const QString &name : names) {
        if (!name.isEmpty() && !seen.contains(name)) {
            seen.insert(name);
            m_allPoints.append(name);
        }
    }

    m_config = Config{};
    m_activeConfig = Config{};
    m_activePoints.clear();
    m_capturedFaultCount = 0;
    m_lastFaultId = 0;
    m_lastError.clear();
    m_activeAlarms.clear();
    clearVisionRings();

    if (!m_storageKey.isEmpty()) {
        loadFromSettings();
    }

    emit projectConfigured();
    emit stateChanged();
}

void FaultRecorder::setConfig(const Config &config)
{
    m_config = sanitizeConfig(config);
    if (m_state == State::Disarmed) {
        m_timer.setInterval(m_config.sampleIntervalMs);
    }
    saveToSettings();
    emit stateChanged();
}

bool FaultRecorder::setArmed(bool armed, QString *error)
{
    if (error) {
        error->clear();
    }
    if (!armed) {
        stop();
        return true;
    }
    if (m_state != State::Disarmed) {
        return true;
    }

    const auto fail = [&](const QString &reason) {
        if (error) {
            *error = reason;
        }
        reportError(reason);
        return false;
    };

    const Config sanitized = sanitizeConfig(m_config);
    const QString expr = sanitized.triggerCondition.trimmed();
    if (!expr.isEmpty()) {
        bool validExpr = false;
        Expression::references(expr, &validExpr);
        if (!validExpr) {
            return fail(tr("触发条件表达式无效，请检查语法"));
        }
    }

    const QStringList targets = resolveTargetPoints(sanitized);
    if (targets.isEmpty() && !sanitized.capturePackets && !sanitized.captureAlarms && !sanitized.captureOperations &&
        !sanitized.captureVision) {
        return fail(tr("请至少选择一个录波数据点或事件来源"));
    }

    const QString outDir = sanitized.outputDir.trimmed().isEmpty() ? defaultOutputDir() : sanitized.outputDir.trimmed();
    if (outDir.isEmpty() || !QDir().mkpath(outDir)) {
        return fail(tr("无法创建故障录波输出目录：%1").arg(outDir));
    }

    m_activeConfig = sanitized;
    m_activePoints = targets;
    m_pointRing.clear();
    m_ringSampleCount = 0;
    m_eventRing.clear();
    clearVisionRings();
    m_activeCapture = ActiveCapture{};
    m_lastPointCaptureMs = 0;
    m_lastError.clear();

    syncAlarmSnapshot();
    m_lastConditionActive = evaluateTriggerCondition();

    m_state = State::Armed;
    m_timer.setInterval(m_activeConfig.sampleIntervalMs);
    m_timer.start();

    capturePointFrame(nowEpochMs());
    emit stateChanged();
    emit statsUpdated();
    return true;
}

void FaultRecorder::stop()
{
    if (m_state == State::CapturingPost) {
        QString saveErr;
        finalizeActiveCapture(&saveErr);
    }

    flush();

    const bool wasArmed = (m_state != State::Disarmed);
    m_timer.stop();
    m_state = State::Disarmed;
    m_pointRing.clear();
    m_ringSampleCount = 0;
    m_eventRing.clear();
    clearVisionRings();
    m_activeCapture = ActiveCapture{};
    m_activePoints.clear();
    m_activeAlarms.clear();
    m_lastPointCaptureMs = 0;
    m_lastConditionActive = false;

    if (wasArmed && !m_destroying) {
        emit stateChanged();
        emit statsUpdated();
    }
}

bool FaultRecorder::triggerManual(const QString &reason, QString *error)
{
    if (error) {
        error->clear();
    }
    if (m_state == State::Disarmed) {
        if (!setArmed(true, error)) {
            return false;
        }
    }

    const qint64 nowMs = nowEpochMs();
    if (m_lastPointCaptureMs != nowMs) {
        capturePointFrame(nowMs);
    }

    const QString trimmedReason = reason.trimmed();
    const QString summary = trimmedReason.isEmpty() ? tr("手动触发故障录波") : trimmedReason;
    beginOrExtendCapture(nowMs, tr("手动触发"), summary, trimmedReason);
    return true;
}

bool FaultRecorder::finalizeActiveCapture(QString *error)
{
    if (error) {
        error->clear();
    }
    if (m_state != State::CapturingPost) {
        return false;
    }

    const qint64 nowMs = nowEpochMs();
    if (m_lastPointCaptureMs != nowMs) {
        capturePointFrame(nowMs);
    }

    ActiveCapture finished = std::move(m_activeCapture);
    m_activeCapture = ActiveCapture{};

    // Finalize any fallback +1.0s post-trigger vision keyframes for cameras that did not reach triggerAtMs + 1000.
    if (m_activeConfig.captureVision && !finished.fallbackPostFrames.isEmpty()) {
        QStringList camIds = finished.fallbackPostFrames.keys();
        camIds.sort();
        for (const QString &camId : std::as_const(camIds)) {
            if (!finished.capturedPostCameras.contains(camId)) {
                finished.keyframes.append(toKeyframeRow(finished.fallbackPostFrames.value(camId), QStringLiteral("+1.0s")));
            }
        }
    }
    std::stable_sort(finished.keyframes.begin(), finished.keyframes.end(),
                     [](const FaultKeyframeRow &a, const FaultKeyframeRow &b) {
                         if (a.timestampMs != b.timestampMs) {
                             return a.timestampMs < b.timestampMs;
                         }
                         return a.cameraId < b.cameraId;
                     });

    qint64 startMs = finished.startAtMs;
    qint64 endMs = std::max(finished.triggerAtMs, nowMs);
    for (const HistorySample &s : std::as_const(finished.samples)) {
        startMs = startMs > 0 ? std::min(startMs, s.timestampMs) : s.timestampMs;
        endMs = std::max(endMs, s.timestampMs);
    }
    for (const FaultEventRow &ev : std::as_const(finished.events)) {
        startMs = startMs > 0 ? std::min(startMs, ev.timestampMs) : ev.timestampMs;
        endMs = std::max(endMs, ev.timestampMs);
    }
    for (const FaultKeyframeRow &kf : std::as_const(finished.keyframes)) {
        if (kf.timestampMs > 0) {
            startMs = startMs > 0 ? std::min(startMs, kf.timestampMs) : kf.timestampMs;
            endMs = std::max(endMs, kf.timestampMs);
        }
    }
    if (startMs <= 0) {
        startMs = finished.triggerAtMs;
    }

    QSet<QString> uniquePoints;
    for (const HistorySample &s : std::as_const(finished.samples)) {
        uniquePoints.insert(s.pointName);
    }

    FaultRecordSummary meta;
    meta.projectName = m_projectName;
    meta.triggerAtMs = finished.triggerAtMs;
    meta.startAtMs = startMs;
    meta.endAtMs = endMs;
    meta.triggerSource = finished.triggerSource;
    meta.triggerSummary = finished.triggerSummary;
    meta.pointCount = int(uniquePoints.size());
    meta.sampleCount = qint64(finished.samples.size());
    meta.eventCount = qint64(finished.events.size());
    meta.keyframeCount = int(finished.keyframes.size());

    const QString outDir = m_activeConfig.outputDir.trimmed().isEmpty()
                               ? defaultOutputDir()
                               : m_activeConfig.outputDir.trimmed();
    const QString dbPath = QDir(outDir).filePath(QStringLiteral("history.sqlite"));

    // Return to Armed state immediately while keeping recent ring-buffer continuity.
    m_state = State::Armed;
    pruneRingBuffers(nowMs);

    drainCompletedSaves();
    if (m_pendingSaves >= kMaxPendingSaves) {
        const QString msg = tr("保存故障录波数据失败") +
                            QStringLiteral(" (pending queue full: %1/%2)").arg(m_pendingSaves).arg(kMaxPendingSaves);
        m_lastSaveSucceeded = false;
        if (error) {
            *error = msg;
        }
        reportError(msg);
        if (!m_destroying) {
            emit stateChanged();
            emit statsUpdated();
        }
        return false;
    }

    ensureSaveWorker();
    ++m_pendingSaves;
    const quint64 generation = m_projectGeneration;
    QPointer<FaultRecorder> owner(this);
    QMetaObject::invokeMethod(
        m_saveWorker,
        [worker = m_saveWorker, generation, dbPath, meta, samples = std::move(finished.samples),
         events = std::move(finished.events), keyframes = std::move(finished.keyframes), owner]() {
            worker->saveCapture(generation, dbPath, meta, samples, events, keyframes, owner);
        },
        Qt::QueuedConnection);

    if (m_clock) {
        flush();
        if (!m_lastSaveSucceeded) {
            if (error) {
                *error = m_lastError;
            }
            return false;
        }
        return true;
    }

    if (!m_destroying) {
        emit stateChanged();
        emit statsUpdated();
    }
    return true;
}

void FaultRecorder::flush()
{
    if (m_saveWorker && m_saveThread && m_saveThread->isRunning() && m_pendingSaves > 0) {
        QMetaObject::invokeMethod(m_saveWorker, []() {}, Qt::BlockingQueuedConnection);
    }
    drainCompletedSaves();
}

void FaultRecorder::recordOperation(const QString &source, const QString &summary, const QString &detail)
{
    if (m_state == State::Disarmed || !m_activeConfig.captureOperations) {
        return;
    }
    const QString src = source.trimmed().isEmpty() ? tr("用户操作") : source.trimmed();
    const QString sum = summary.trimmed().isEmpty() ? tr("操作事件") : summary.trimmed();
    appendEvent(nowEpochMs(), FaultEventKind::Operation, src, sum, detail);
}

void FaultRecorder::pushVisionFrame(const QString &cameraId, const QString &cameraTitle, qint64 timestampMs,
                                    const QByteArray &jpegBytes, int width, int height, const QString &overlayJson)
{
    if (m_state == State::Disarmed || !m_activeConfig.captureVision || jpegBytes.isEmpty() ||
        jpegBytes.size() > kMaxVisionFrameBytes) {
        return;
    }

    const qint64 nowMs = nowEpochMs();
    const qint64 tsMs = timestampMs > 0 ? timestampMs : nowMs;
    const QString camId = cameraId.trimmed().isEmpty() ? QStringLiteral("camera") : cameraId.trimmed();
    const QString camTitle = cameraTitle.trimmed().isEmpty() ? camId : cameraTitle.trimmed();

    if (!m_visionRings.contains(camId)) {
        for (auto it = m_visionRings.begin(); it != m_visionRings.end();) {
            if (it.value().empty()) {
                it = m_visionRings.erase(it);
            } else {
                ++it;
            }
        }
        if (m_visionRings.size() >= kMaxVisionCameras) {
            return;
        }
    }

    VisionRingFrame frame;
    frame.cameraId = camId;
    frame.cameraTitle = camTitle;
    frame.timestampMs = tsMs;
    frame.width = width;
    frame.height = height;
    frame.jpegBytes = jpegBytes;
    frame.overlayJson = overlayJson;

    auto &ring = m_visionRings[camId];
    m_visionRingTotalBytes += qint64(frame.jpegBytes.size());
    ring.push_back(frame);

    // Prune ONLY this camera ring against std::max(frameTs, nowEpochMs()) so a skewed camera
    // cannot evict frames belonging to another camera.
    pruneVisionRingForCamera(camId, std::max(tsMs, nowMs));
    enforceVisionRingByteCap();

    if (m_state == State::CapturingPost && !m_activeCapture.capturedPostCameras.contains(camId)) {
        if (tsMs >= m_activeCapture.triggerAtMs + 1000LL) {
            m_activeCapture.keyframes.append(toKeyframeRow(frame, QStringLiteral("+1.0s")));
            m_activeCapture.capturedPostCameras.insert(camId);
            m_activeCapture.fallbackPostFrames.remove(camId);
        } else if (tsMs > m_activeCapture.triggerAtMs) {
            m_activeCapture.fallbackPostFrames.insert(camId, frame);
        }
    }
}

FaultKeyframeRow FaultRecorder::toKeyframeRow(const VisionRingFrame &frame, const QString &roleTag)
{
    FaultKeyframeRow row;
    row.cameraId = frame.cameraId;
    row.cameraTitle = frame.cameraTitle;
    row.timestampMs = frame.timestampMs;
    row.roleTag = roleTag;
    row.width = frame.width;
    row.height = frame.height;
    row.jpegBytes = frame.jpegBytes;
    row.overlayJson = frame.overlayJson;
    return row;
}

qint64 FaultRecorder::visionRingWindowMs() const
{
    const qint64 preMs = qint64(m_activeConfig.preTriggerSec) * 1000LL;
    return std::max<qint64>(5000LL, std::min<qint64>(preMs, 10000LL));
}

void FaultRecorder::pruneVisionRingForCamera(const QString &cameraId, qint64 anchorMs)
{
    auto it = m_visionRings.find(cameraId);
    if (it == m_visionRings.end()) {
        return;
    }
    auto &ring = it.value();
    const qint64 cutoffMs = anchorMs - visionRingWindowMs();
    while (!ring.empty() &&
           (ring.front().timestampMs < cutoffMs || qsizetype(ring.size()) > kMaxVisionRingFramesPerCamera)) {
        m_visionRingTotalBytes -= qint64(ring.front().jpegBytes.size());
        ring.pop_front();
    }
    if (m_visionRingTotalBytes < 0) {
        m_visionRingTotalBytes = 0;
    }
    if (ring.empty()) {
        m_visionRings.erase(it);
    }
}

void FaultRecorder::enforceVisionRingByteCap()
{
    while (m_visionRingTotalBytes > kMaxTotalVisionRingBytes) {
        QString oldestCam;
        qint64 oldestTs = std::numeric_limits<qint64>::max();
        for (auto it = m_visionRings.cbegin(); it != m_visionRings.cend(); ++it) {
            if (it.value().empty()) {
                continue;
            }
            const qint64 frontTs = it.value().front().timestampMs;
            if (oldestCam.isEmpty() || frontTs < oldestTs || (frontTs == oldestTs && it.key() < oldestCam)) {
                oldestTs = frontTs;
                oldestCam = it.key();
            }
        }
        if (oldestCam.isEmpty()) {
            m_visionRingTotalBytes = 0;
            break;
        }
        auto it = m_visionRings.find(oldestCam);
        if (it == m_visionRings.end() || it.value().empty()) {
            break;
        }
        m_visionRingTotalBytes -= qint64(it.value().front().jpegBytes.size());
        it.value().pop_front();
        if (it.value().empty()) {
            m_visionRings.erase(it);
        }
    }
    if (m_visionRingTotalBytes < 0) {
        m_visionRingTotalBytes = 0;
    }
}

void FaultRecorder::pruneVisionRings(qint64 nowMs)
{
    const qint64 windowMs = visionRingWindowMs();
    const qint64 baseNowMs = std::max(nowMs, nowEpochMs());
    for (auto it = m_visionRings.begin(); it != m_visionRings.end();) {
        auto &ring = it.value();
        const qint64 camAnchorMs = ring.empty() ? baseNowMs : std::max(ring.back().timestampMs, baseNowMs);
        const qint64 cutoffMs = camAnchorMs - windowMs;
        while (!ring.empty() &&
               (ring.front().timestampMs < cutoffMs || qsizetype(ring.size()) > kMaxVisionRingFramesPerCamera)) {
            m_visionRingTotalBytes -= qint64(ring.front().jpegBytes.size());
            ring.pop_front();
        }
        if (ring.empty()) {
            it = m_visionRings.erase(it);
        } else {
            ++it;
        }
    }
    if (m_visionRingTotalBytes < 0) {
        m_visionRingTotalBytes = 0;
    }
    enforceVisionRingByteCap();
}

void FaultRecorder::clearVisionRings()
{
    m_visionRings.clear();
    m_visionRingTotalBytes = 0;
}

FaultRecorder::Status FaultRecorder::status() const
{
    Status st;
    st.state = m_state;
    st.bufferedFrameCount = int(m_pointRing.size());
    st.bufferedSampleCount = int(m_ringSampleCount);
    st.bufferedEventCount = int(m_eventRing.size());
    if (m_pointRing.size() >= 2) {
        st.bufferedSpanMs = std::max<qint64>(0, m_pointRing.back().timestampMs - m_pointRing.front().timestampMs);
    } else if (m_eventRing.size() >= 2) {
        st.bufferedSpanMs = std::max<qint64>(0, m_eventRing.back().timestampMs - m_eventRing.front().timestampMs);
    }
    if (m_state == State::CapturingPost) {
        st.activeTriggerAtMs = m_activeCapture.triggerAtMs;
        st.activeCaptureEndMs = m_activeCapture.endAtMs;
        st.activeTriggerSummary = m_activeCapture.triggerSummary;
    }
    st.capturedFaultCount = m_capturedFaultCount;
    st.lastFaultId = m_lastFaultId;
    st.effectiveDbPath = effectiveSqlitePath();
    st.lastError = m_lastError;
    return st;
}

QString FaultRecorder::defaultOutputDir() const
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty()) {
        base = QDir::tempPath() + QStringLiteral("/FluentHMIStudio");
    }
    const QString keySeed = !m_storageKey.isEmpty() ? m_storageKey : m_projectName;
    const QString subDir =
        keySeed.isEmpty()
            ? QStringLiteral("default")
            : QString::fromLatin1(
                  QCryptographicHash::hash(keySeed.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
    return QDir(base).filePath(QStringLiteral("recordings/") + subDir);
}

QString FaultRecorder::effectiveOutputDir() const
{
    const QString custom =
        (m_state != State::Disarmed ? m_activeConfig.outputDir : m_config.outputDir).trimmed();
    return custom.isEmpty() ? defaultOutputDir() : custom;
}

QString FaultRecorder::effectiveSqlitePath() const
{
    return QDir(effectiveOutputDir()).filePath(QStringLiteral("history.sqlite"));
}

void FaultRecorder::setClock(std::function<qint64()> clock)
{
    m_clock = std::move(clock);
}

qint64 FaultRecorder::nowEpochMs() const
{
    return m_clock ? m_clock() : QDateTime::currentMSecsSinceEpoch();
}

void FaultRecorder::sampleNow()
{
    if (m_state == State::Disarmed) {
        return;
    }
    capturePointFrame(nowEpochMs());
    stepCapture();
}

void FaultRecorder::stepCapture()
{
    if (m_state != State::CapturingPost) {
        return;
    }
    if (nowEpochMs() >= m_activeCapture.endAtMs) {
        finalizeActiveCapture();
    }
}

void FaultRecorder::setCaptureSampleLimitsForTest(qsizetype maxPreSamples, qsizetype maxPostSamples)
{
    m_maxPreCaptureSamples = std::max<qsizetype>(1, maxPreSamples);
    m_maxPostCaptureSamples = std::max<qsizetype>(1, maxPostSamples);
}

void FaultRecorder::saveToSettings() const
{
    const QString key = settingsKey();
    if (key.isEmpty()) {
        return;
    }
    const QByteArray payload = QJsonDocument(m_config.toJson()).toJson(QJsonDocument::Compact);
    QSettings().setValue(key, QString::fromUtf8(payload));
}

void FaultRecorder::loadFromSettings()
{
    const QString key = settingsKey();
    if (key.isEmpty()) {
        return;
    }
    const QString raw = QSettings().value(key).toString();
    if (raw.isEmpty()) {
        return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
    if (!doc.isObject()) {
        return;
    }
    Config loaded = Config::fromJson(doc.object());
    if (m_hasProjectSchema) {
        const QSet<QString> known(m_allPoints.cbegin(), m_allPoints.cend());
        QStringList filtered;
        for (const QString &name : std::as_const(loaded.selectedPoints)) {
            if (known.contains(name) && !filtered.contains(name)) {
                filtered.append(name);
            }
        }
        loaded.selectedPoints = std::move(filtered);
    }
    m_config = sanitizeConfig(std::move(loaded));
}

QString FaultRecorder::eventKindLabel(FaultEventKind kind)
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

FaultRecorder::Config FaultRecorder::sanitizeConfig(Config config)
{
    config.preTriggerSec = std::clamp(config.preTriggerSec, kMinPreTriggerSec, kMaxPreTriggerSec);
    config.postTriggerSec = std::clamp(config.postTriggerSec, kMinPostTriggerSec, kMaxPostTriggerSec);
    config.sampleIntervalMs = std::clamp(config.sampleIntervalMs, kMinSampleIntervalMs, kMaxSampleIntervalMs);
    config.minAlarmLevel = std::clamp(config.minAlarmLevel, kMinAlarmLevel, kMaxAlarmLevel);
    config.selectedPoints = dedupeStrings(config.selectedPoints);
    config.selectedAlarmIds = dedupeStrings(config.selectedAlarmIds);
    config.triggerCondition = config.triggerCondition.trimmed();
    config.outputDir = config.outputDir.trimmed();
    return config;
}

QString FaultRecorder::formatSourceLabel(const DataSource &source, const QString &fallback)
{
    if (!source.connectionId.isEmpty() && !source.endpoint.isEmpty()) {
        return QStringLiteral("%1 (%2)").arg(source.connectionId, source.endpoint);
    }
    if (!source.connectionId.isEmpty()) {
        return source.connectionId;
    }
    if (!source.endpoint.isEmpty()) {
        return source.endpoint;
    }
    return fallback;
}

QString FaultRecorder::formatCompactHex(const QByteArray &bytes)
{
    const qsizetype total = bytes.size();
    const qsizetype shown = std::min(total, kMaxHexPreviewBytes);
    QString hex = QString::fromLatin1(bytes.left(shown).toHex(' ').toUpper());
    if (total > shown) {
        hex += QStringLiteral(" …");
    }
    return QStringLiteral("[%1 B] %2").arg(total).arg(hex);
}

QString FaultRecorder::settingsKey() const
{
    if (m_storageKey.isEmpty()) {
        return {};
    }
    const QByteArray digest = QCryptographicHash::hash(m_storageKey.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("faultRecorder/") + QString::fromLatin1(digest);
}

QStringList FaultRecorder::resolveTargetPoints(const Config &cfg) const
{
    if (cfg.recordAllPoints) {
        if (!m_allPoints.isEmpty()) {
            return m_allPoints;
        }
        if (m_data) {
            QStringList keys = m_data->values().keys();
            keys.sort();
            return keys;
        }
        return {};
    }
    return cfg.selectedPoints;
}

bool FaultRecorder::evaluateTriggerCondition() const
{
    if (!m_data || m_activeConfig.triggerCondition.trimmed().isEmpty()) {
        return false;
    }
    return bindingBoolean(m_data->evaluateExpression(m_activeConfig.triggerCondition)).value_or(false);
}

bool FaultRecorder::matchesAlarmTrigger(const AlarmState &alarm) const
{
    if (!m_activeConfig.triggerOnAlarm) {
        return false;
    }
    if (alarm.level < m_activeConfig.minAlarmLevel) {
        return false;
    }
    if (!m_activeConfig.selectedAlarmIds.isEmpty() && !m_activeConfig.selectedAlarmIds.contains(alarm.id)) {
        return false;
    }
    return true;
}

void FaultRecorder::onSampleTick()
{
    if (m_state == State::Disarmed) {
        return;
    }
    capturePointFrame(nowEpochMs());
    stepCapture();
}

void FaultRecorder::onValuesChanged()
{
    if (m_state == State::Disarmed) {
        return;
    }
    const qint64 nowMs = nowEpochMs();
    if (m_lastPointCaptureMs == 0 || nowMs < m_lastPointCaptureMs ||
        (nowMs - m_lastPointCaptureMs) >= m_activeConfig.sampleIntervalMs) {
        capturePointFrame(nowMs);
    }

    if (!m_activeConfig.triggerCondition.isEmpty()) {
        const bool active = evaluateTriggerCondition();
        const bool risingEdge = active && !m_lastConditionActive;
        m_lastConditionActive = active;
        if (risingEdge) {
            if (m_lastPointCaptureMs != nowMs) {
                capturePointFrame(nowMs);
            }
            const QString expr = m_activeConfig.triggerCondition;
            beginOrExtendCapture(nowMs, tr("条件触发"), tr("条件满足：%1").arg(expr), expr);
        }
    }

    stepCapture();
}

void FaultRecorder::onAlarmRaised(const AlarmState &alarm)
{
    if (m_state == State::Disarmed) {
        return;
    }
    const qint64 nowMs = nowEpochMs();
    m_activeAlarms.insert(alarm.id, alarm);

    const QString source = alarm.id.isEmpty() ? tr("报警") : alarm.id;
    const QString summary = alarm.text.isEmpty()
                                ? tr("%1 级报警触发：%2").arg(alarm.level).arg(source)
                                : tr("%1 级报警：%2").arg(alarm.level).arg(alarm.text);
    const QString detail = tr("报警 ID：%1 · 级别：%2 · 内容：%3").arg(source).arg(alarm.level).arg(alarm.text);

    if (m_activeConfig.captureAlarms) {
        appendEvent(nowMs, FaultEventKind::Alarm, source, summary, detail);
    }

    if (matchesAlarmTrigger(alarm)) {
        if (m_lastPointCaptureMs != nowMs) {
            capturePointFrame(nowMs);
        }
        beginOrExtendCapture(nowMs, source, summary, detail);
    }
}

void FaultRecorder::onAlarmsChanged()
{
    if (m_state == State::Disarmed || !m_data) {
        return;
    }
    const qint64 nowMs = nowEpochMs();
    const QList<AlarmState> currentAlarms = m_data->alarms();
    QHash<QString, AlarmState> nextActive;
    for (const AlarmState &st : currentAlarms) {
        if (st.active) {
            nextActive.insert(st.id, st);
        }
    }

    const QHash<QString, AlarmState> previousAlarms = std::exchange(m_activeAlarms, std::move(nextActive));
    if (m_activeConfig.captureAlarms) {
        for (auto it = previousAlarms.cbegin(); it != previousAlarms.cend(); ++it) {
            if (m_state == State::Disarmed) {
                break;
            }
            if (!m_activeAlarms.contains(it.key())) {
                const AlarmState &prev = it.value();
                const QString source = prev.id.isEmpty() ? tr("报警") : prev.id;
                const QString summary = prev.text.isEmpty()
                                            ? tr("报警恢复：%1").arg(source)
                                            : tr("报警恢复：%1").arg(prev.text);
                const QString detail = tr("报警 ID：%1 · 级别：%2 已恢复").arg(source).arg(prev.level);
                appendEvent(nowMs, FaultEventKind::Alarm, source, summary, detail);
            }
        }
    }
}

void FaultRecorder::onRawReceived(const QByteArray &bytes, const DataSource &source)
{
    if (m_state == State::Disarmed || !m_activeConfig.capturePackets || source.canText || bytes.isEmpty()) {
        return;
    }
    const QString src = formatSourceLabel(source, tr("接收通道"));
    const QString hex = formatCompactHex(bytes);
    appendEvent(nowEpochMs(), FaultEventKind::PacketRx, src, tr("接收 %1 字节").arg(bytes.size()), hex);
}

void FaultRecorder::onBytesSent(const QByteArray &bytes, const DataSource &source)
{
    if (m_state == State::Disarmed || !m_activeConfig.capturePackets || source.canText || bytes.isEmpty()) {
        return;
    }
    const QString src = formatSourceLabel(source, tr("发送通道"));
    const QString hex = formatCompactHex(bytes);
    appendEvent(nowEpochMs(), FaultEventKind::PacketTx, src, tr("发送 %1 字节").arg(bytes.size()), hex);
}

void FaultRecorder::onCanFrames(CanLink *, const QList<CanFrame> &frames, bool sent, const DataSource &source)
{
    if (m_state == State::Disarmed || !m_activeConfig.capturePackets || frames.isEmpty()) {
        return;
    }
    const qint64 fallbackMs = nowEpochMs();
    const QString src = formatSourceLabel(source, QStringLiteral("CAN"));
    const FaultEventKind kind = sent ? FaultEventKind::PacketTx : FaultEventKind::PacketRx;

    for (const CanFrame &frame : frames) {
        const qint64 tsMs = (m_clock || frame.timestampMs <= 0) ? fallbackMs : frame.timestampMs;
        const QString line = Can::frameLine(frame);
        const QString summary =
            sent ? tr("CAN TX %1").arg(Can::idText(frame.id, frame.extended))
                 : tr("CAN RX %1").arg(Can::idText(frame.id, frame.extended));
        appendEvent(tsMs, kind, src, summary, line);
    }
}

void FaultRecorder::capturePointFrame(qint64 timestampMs)
{
    if (m_state == State::Disarmed) {
        return;
    }
    if (m_activePoints.isEmpty() && m_activeConfig.recordAllPoints && m_data) {
        QStringList keys = m_data->values().keys();
        keys.sort();
        m_activePoints = std::move(keys);
    }
    if (m_activePoints.isEmpty()) {
        m_lastPointCaptureMs = timestampMs;
        pruneRingBuffers(timestampMs);
        return;
    }

    RingFrame frame;
    frame.timestampMs = timestampMs;
    frame.samples.reserve(m_activePoints.size());

    for (const QString &pointName : std::as_const(m_activePoints)) {
        const DataPointSample sample = m_data ? m_data->sample(pointName) : DataPointSample{};
        const bool hasValue = sample.value.isValid() && !sample.value.isNull();
        const std::optional<double> numVal = hasValue ? bindingFloat(sample.value) : std::nullopt;
        const QString textVal = hasValue ? displayString(sample.value) : QString();

        HistorySample hs;
        hs.timestampMs = timestampMs;
        hs.pointName = pointName;
        hs.numValue = numVal;
        hs.textValue = textVal;
        hs.quality = static_cast<int>(sample.quality);
        frame.samples.append(std::move(hs));
    }

    if (m_state == State::CapturingPost) {
        if (m_activeCapture.postSampleCount < m_maxPostCaptureSamples) {
            const qsizetype remaining = m_maxPostCaptureSamples - m_activeCapture.postSampleCount;
            const qsizetype toCopy = std::min(remaining, frame.samples.size());
            m_activeCapture.samples.reserve(m_activeCapture.samples.size() + toCopy);
            for (qsizetype i = 0; i < toCopy; ++i) {
                m_activeCapture.samples.append(frame.samples.at(i));
            }
            m_activeCapture.postSampleCount += toCopy;
            if (toCopy < frame.samples.size() && !m_activeCapture.postTruncated) {
                m_activeCapture.postTruncated = true;
                FaultEventRow truncEv;
                truncEv.timestampMs = timestampMs;
                truncEv.kind = FaultEventKind::Trigger;
                truncEv.source = tr("故障录波");
                truncEv.summary = tr("故障后采样点数已达上限，已截断后续波形采样");
                m_activeCapture.events.append(truncEv);
                m_eventRing.push_back(std::move(truncEv));
            }
        } else if (!m_activeCapture.postTruncated) {
            m_activeCapture.postTruncated = true;
            FaultEventRow truncEv;
            truncEv.timestampMs = timestampMs;
            truncEv.kind = FaultEventKind::Trigger;
            truncEv.source = tr("故障录波");
            truncEv.summary = tr("故障后采样点数已达上限，已截断后续波形采样");
            m_activeCapture.events.append(truncEv);
            m_eventRing.push_back(std::move(truncEv));
        }
    }

    m_ringSampleCount += qint64(frame.samples.size());
    m_pointRing.push_back(std::move(frame));
    m_lastPointCaptureMs = timestampMs;

    pruneRingBuffers(timestampMs);
    emit statsUpdated();
}

void FaultRecorder::appendEvent(qint64 timestampMs, FaultEventKind kind, const QString &source, const QString &summary,
                                const QString &detail)
{
    if (m_state == State::Disarmed) {
        return;
    }

    FaultEventRow ev;
    ev.timestampMs = timestampMs;
    ev.kind = kind;
    ev.source = source;
    ev.summary = summary;
    ev.detail = detail;

    if (m_state == State::CapturingPost) {
        if (m_activeCapture.events.size() < kMaxActiveCaptureEvents) {
            m_activeCapture.events.append(ev);
        }
    }

    m_eventRing.push_back(std::move(ev));
    pruneRingBuffers(timestampMs);
    emit statsUpdated();
}

void FaultRecorder::pruneRingBuffers(qint64 nowMs)
{
    const qint64 preWindowMs = qint64(m_activeConfig.preTriggerSec) * 1000LL + kPreTriggerGraceMs;
    const qint64 cutoffMs = nowMs - preWindowMs;

    while (!m_pointRing.empty() &&
           (m_pointRing.front().timestampMs < cutoffMs || qsizetype(m_pointRing.size()) > kMaxRingFrames)) {
        m_ringSampleCount -= qint64(m_pointRing.front().samples.size());
        m_pointRing.pop_front();
    }
    if (m_ringSampleCount < 0) {
        m_ringSampleCount = 0;
    }

    while (!m_eventRing.empty() &&
           (m_eventRing.front().timestampMs < cutoffMs || qsizetype(m_eventRing.size()) > kMaxRingEvents)) {
        m_eventRing.pop_front();
    }

    pruneVisionRings(nowMs);
}

void FaultRecorder::beginOrExtendCapture(qint64 triggerMs, const QString &triggerSource, const QString &triggerSummary,
                                         const QString &triggerDetail)
{
    const qint64 postMs = qint64(m_activeConfig.postTriggerSec) * 1000LL;

    if (m_state == State::CapturingPost) {
        const qint64 maxEndMs = m_activeCapture.triggerAtMs + std::max<qint64>(postMs * 3, kMinMaxPostWindowMs);
        m_activeCapture.endAtMs = std::min(maxEndMs, std::max(m_activeCapture.endAtMs, triggerMs + postMs));
        appendEvent(triggerMs, FaultEventKind::Trigger, triggerSource, triggerSummary, triggerDetail);
        emit stateChanged();
        return;
    }

    const qint64 preStartMs = triggerMs - qint64(m_activeConfig.preTriggerSec) * 1000LL;
    m_activeCapture = ActiveCapture{};
    m_activeCapture.triggerAtMs = triggerMs;
    m_activeCapture.startAtMs = preStartMs;
    m_activeCapture.endAtMs = triggerMs + postMs;
    m_activeCapture.triggerSource = triggerSource;
    m_activeCapture.triggerSummary = triggerSummary;

    // Copy pre-trigger point frames from ring buffer, keeping the most recent frames closest to triggerMs
    // within m_maxPreCaptureSamples so large pre-trigger windows never starve post-trigger capture.
    qint64 earliestTs = triggerMs;
    qsizetype preBudgetUsed = 0;
    size_t firstPreIdx = m_pointRing.size();
    for (size_t i = m_pointRing.size(); i > 0; --i) {
        const RingFrame &frame = m_pointRing.at(i - 1);
        if (frame.timestampMs < preStartMs) {
            break;
        }
        const qsizetype frameSamples = frame.samples.size();
        if (preBudgetUsed > 0 && preBudgetUsed + frameSamples > m_maxPreCaptureSamples) {
            break;
        }
        preBudgetUsed += frameSamples;
        firstPreIdx = i - 1;
        if (preBudgetUsed >= m_maxPreCaptureSamples) {
            break;
        }
    }
    if (firstPreIdx < m_pointRing.size()) {
        m_activeCapture.samples.reserve(std::min(preBudgetUsed, m_maxPreCaptureSamples));
        qsizetype copied = 0;
        for (size_t i = firstPreIdx; i < m_pointRing.size() && copied < m_maxPreCaptureSamples; ++i) {
            const RingFrame &frame = m_pointRing.at(i);
            earliestTs = std::min(earliestTs, frame.timestampMs);
            const qsizetype take = std::min(frame.samples.size(), m_maxPreCaptureSamples - copied);
            for (qsizetype j = 0; j < take; ++j) {
                m_activeCapture.samples.append(frame.samples.at(j));
            }
            copied += take;
        }
    }

    // Copy pre-trigger events from ring buffer, capping to the most recent half of the event budget so
    // post-trigger events always retain dedicated capacity.
    constexpr qsizetype kMaxPreEvents = kMaxActiveCaptureEvents / 2;
    size_t firstEventIdx = m_eventRing.size();
    qsizetype preEventsCount = 0;
    for (size_t i = m_eventRing.size(); i > 0; --i) {
        if (m_eventRing.at(i - 1).timestampMs < preStartMs) {
            break;
        }
        if (preEventsCount >= kMaxPreEvents) {
            break;
        }
        ++preEventsCount;
        firstEventIdx = i - 1;
    }
    for (size_t i = firstEventIdx; i < m_eventRing.size(); ++i) {
        const FaultEventRow &ev = m_eventRing.at(i);
        earliestTs = std::min(earliestTs, ev.timestampMs);
        m_activeCapture.events.append(ev);
    }

    // Prune stale vision frames before selecting -1.0s / 0.0s keyframes (important even for vision-only projects).
    pruneVisionRings(triggerMs);

    // Capture pre-trigger (-1.0s) and trigger (0.0s) vision keyframes per camera.
    if (m_activeConfig.captureVision && !m_visionRings.isEmpty()) {
        QStringList camIds = m_visionRings.keys();
        camIds.sort();
        const qint64 preTargetMs = triggerMs - 1000LL;
        for (const QString &camId : std::as_const(camIds)) {
            const auto &ring = m_visionRings.value(camId);
            if (ring.empty()) {
                continue;
            }
            size_t zeroIdx = 0;
            qint64 bestZeroDist = std::abs(ring.at(0).timestampMs - triggerMs);
            for (size_t i = 1; i < ring.size(); ++i) {
                const qint64 d = std::abs(ring.at(i).timestampMs - triggerMs);
                if (d <= bestZeroDist) {
                    bestZeroDist = d;
                    zeroIdx = i;
                }
            }

            size_t preIdx = zeroIdx;
            qint64 bestPreDist = std::numeric_limits<qint64>::max();
            bool foundPre = false;
            for (size_t i = 0; i < ring.size(); ++i) {
                if (ring.at(i).timestampMs > triggerMs) {
                    continue;
                }
                const qint64 d = std::abs(ring.at(i).timestampMs - preTargetMs);
                if (d < bestPreDist) {
                    bestPreDist = d;
                    preIdx = i;
                    foundPre = true;
                }
            }

            if (foundPre && preIdx != zeroIdx && ring.at(preIdx).timestampMs != ring.at(zeroIdx).timestampMs) {
                m_activeCapture.keyframes.append(toKeyframeRow(ring.at(preIdx), QStringLiteral("-1.0s")));
                earliestTs = std::min(earliestTs, ring.at(preIdx).timestampMs);
            }
            m_activeCapture.keyframes.append(toKeyframeRow(ring.at(zeroIdx), QStringLiteral("0.0s")));
            earliestTs = std::min(earliestTs, ring.at(zeroIdx).timestampMs);
        }
    }

    m_activeCapture.startAtMs = std::min(earliestTs, triggerMs);

    // Append explicit Trigger marker event at triggerMs.
    FaultEventRow trigEv;
    trigEv.timestampMs = triggerMs;
    trigEv.kind = FaultEventKind::Trigger;
    trigEv.source = triggerSource;
    trigEv.summary = triggerSummary;
    trigEv.detail = triggerDetail;
    m_activeCapture.events.append(trigEv);
    m_eventRing.push_back(std::move(trigEv));

    m_state = State::CapturingPost;
    pruneRingBuffers(triggerMs);
    emit stateChanged();
    emit statsUpdated();
}

void FaultRecorder::syncAlarmSnapshot()
{
    m_activeAlarms.clear();
    if (!m_data) {
        return;
    }
    const QList<AlarmState> alarms = m_data->alarms();
    for (const AlarmState &st : alarms) {
        if (st.active) {
            m_activeAlarms.insert(st.id, st);
        }
    }
}

void FaultRecorder::reportError(const QString &message)
{
    m_lastError = message;
    if (!m_destroying) {
        emit errorOccurred(message);
        emit statsUpdated();
    }
}

void FaultRecorder::ensureSaveWorker()
{
    if (m_saveWorker && m_saveThread && m_saveThread->isRunning()) {
        return;
    }
    m_saveThread = new QThread;
    m_saveThread->setObjectName(QStringLiteral("FaultSaveWorkerThread"));
    m_saveWorker = new FaultSaveWorker;
    m_saveWorker->moveToThread(m_saveThread);
    m_saveThread->start();
}

void FaultRecorder::drainCompletedSaves()
{
    if (!m_saveWorker) {
        return;
    }
    const QList<FaultSaveWorker::SaveResult> results = m_saveWorker->takeCompleted();
    if (results.isEmpty()) {
        return;
    }

    for (const FaultSaveWorker::SaveResult &res : results) {
        if (m_pendingSaves > 0) {
            --m_pendingSaves;
        }
        if (res.generation != m_projectGeneration) {
            continue;
        }
        if (res.faultId <= 0) {
            m_lastSaveSucceeded = false;
            const QString msg = res.error.isEmpty() ? tr("保存故障录波数据失败") : res.error;
            reportError(msg);
            if (!m_destroying) {
                emit stateChanged();
                emit statsUpdated();
            }
            continue;
        }
        m_lastSaveSucceeded = true;
        ++m_capturedFaultCount;
        m_lastFaultId = res.faultId;
        m_lastError.clear();
        if (!m_destroying) {
            emit faultCaptured(res.faultId);
            emit stateChanged();
            emit statsUpdated();
        }
    }
}

} // namespace fhmi
