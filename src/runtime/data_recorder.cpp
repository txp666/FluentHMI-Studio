#include "runtime/data_recorder.h"

#include "core/binding.h"
#include "core/expression.h"
#include "core/project_logic.h"
#include "runtime/history_store.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QSet>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimeZone>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fhmi {
namespace {

constexpr int kMinIntervalMs = 50;
constexpr int kMaxIntervalMs = 86400000;
constexpr int kMinRowsPerFile = 1;
constexpr int kMaxRowsPerFile = 5000000;
constexpr int kMinSizeMb = 1;
constexpr int kMaxSizeMb = 2048;
constexpr int kMinDurationMinutes = 1;
constexpr int kMaxDurationMinutes = 10080;
constexpr int kCsvFlushRowInterval = 10;
constexpr qint64 kCsvFlushMsInterval = 1000;

QString modeToKey(DataRecorder::Mode mode)
{
    switch (mode) {
    case DataRecorder::Mode::Periodic: return QStringLiteral("periodic");
    case DataRecorder::Mode::OnChange: return QStringLiteral("onChange");
    case DataRecorder::Mode::Condition: return QStringLiteral("condition");
    }
    return QStringLiteral("periodic");
}

DataRecorder::Mode modeFromJsonValue(const QJsonValue &val)
{
    if (val.isDouble()) {
        const int idx = val.toInt(0);
        if (idx >= int(DataRecorder::Mode::Periodic) && idx <= int(DataRecorder::Mode::Condition)) {
            return static_cast<DataRecorder::Mode>(idx);
        }
        return DataRecorder::Mode::Periodic;
    }
    const QString key = val.toString();
    if (key == QLatin1String("onChange")) {
        return DataRecorder::Mode::OnChange;
    }
    if (key == QLatin1String("condition")) {
        return DataRecorder::Mode::Condition;
    }
    return DataRecorder::Mode::Periodic;
}

QString rotationToKey(DataRecorder::RotationPolicy policy)
{
    switch (policy) {
    case DataRecorder::RotationPolicy::ByRows: return QStringLiteral("byRows");
    case DataRecorder::RotationPolicy::BySizeMb: return QStringLiteral("bySizeMb");
    case DataRecorder::RotationPolicy::ByDurationMinutes: return QStringLiteral("byDurationMinutes");
    }
    return QStringLiteral("byRows");
}

DataRecorder::RotationPolicy rotationFromJsonValue(const QJsonValue &val)
{
    if (val.isDouble()) {
        const int idx = val.toInt(0);
        if (idx >= int(DataRecorder::RotationPolicy::ByRows) &&
            idx <= int(DataRecorder::RotationPolicy::ByDurationMinutes)) {
            return static_cast<DataRecorder::RotationPolicy>(idx);
        }
        return DataRecorder::RotationPolicy::ByRows;
    }
    const QString key = val.toString();
    if (key == QLatin1String("bySizeMb")) {
        return DataRecorder::RotationPolicy::BySizeMb;
    }
    if (key == QLatin1String("byDurationMinutes")) {
        return DataRecorder::RotationPolicy::ByDurationMinutes;
    }
    return DataRecorder::RotationPolicy::ByRows;
}

QString sanitizePrefix(const QString &raw)
{
    QString out = raw.trimmed();
    for (QChar &ch : out) {
        if (ch.unicode() < 0x20 || ch == QLatin1Char('/') || ch == QLatin1Char('\\') || ch == QLatin1Char(':') ||
            ch == QLatin1Char('*') || ch == QLatin1Char('?') || ch == QLatin1Char('"') || ch == QLatin1Char('<') ||
            ch == QLatin1Char('>') || ch == QLatin1Char('|')) {
            ch = QLatin1Char('_');
        }
    }
    return out.isEmpty() ? QStringLiteral("record") : out;
}

QString escapeCsvField(const QString &field)
{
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

QString formatTimestamp(qint64 timestampMs)
{
    if (timestampMs <= 0) {
        return {};
    }
    return QDateTime::fromMSecsSinceEpoch(timestampMs, QTimeZone::systemTimeZone())
        .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

QString uniqueCsvSessionBase(const QString &dirPath, const QString &prefix, qint64 startedAtMs)
{
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(startedAtMs, QTimeZone::systemTimeZone());
    const QString stamp = dt.toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QDir dir(dirPath);
    const QString candidate = QStringLiteral("%1_%2").arg(prefix, stamp);
    if (!QFileInfo::exists(dir.filePath(candidate + QStringLiteral("_part001.csv")))) {
        return candidate;
    }
    const QString withMs =
        QStringLiteral("%1_%2_%3").arg(prefix, stamp).arg(std::abs(startedAtMs % 1000), 3, 10, QLatin1Char('0'));
    if (!QFileInfo::exists(dir.filePath(withMs + QStringLiteral("_part001.csv")))) {
        return withMs;
    }
    for (int seq = 2; seq < 10000; ++seq) {
        const QString alt = QStringLiteral("%1_%2").arg(withMs).arg(seq);
        if (!QFileInfo::exists(dir.filePath(alt + QStringLiteral("_part001.csv")))) {
            return alt;
        }
    }
    return withMs;
}

} // namespace

QJsonObject DataRecorder::Config::toJson() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("recordAllPoints"), recordAllPoints);
    obj.insert(QStringLiteral("selectedPoints"), QJsonArray::fromStringList(selectedPoints));
    obj.insert(QStringLiteral("mode"), modeToKey(mode));
    obj.insert(QStringLiteral("intervalMs"), intervalMs);
    obj.insert(QStringLiteral("changeDeadband"), changeDeadband);
    obj.insert(QStringLiteral("triggerCondition"), triggerCondition);
    obj.insert(QStringLiteral("enableSqlite"), enableSqlite);
    obj.insert(QStringLiteral("enableCsv"), enableCsv);
    obj.insert(QStringLiteral("outputDir"), outputDir);
    obj.insert(QStringLiteral("filePrefix"), filePrefix);
    obj.insert(QStringLiteral("rotation"), rotationToKey(rotation));
    obj.insert(QStringLiteral("maxRowsPerFile"), maxRowsPerFile);
    obj.insert(QStringLiteral("maxSizeMb"), maxSizeMb);
    obj.insert(QStringLiteral("maxDurationMinutes"), maxDurationMinutes);
    return obj;
}

DataRecorder::Config DataRecorder::Config::fromJson(const QJsonObject &json)
{
    Config cfg;
    cfg.recordAllPoints = json.value(QStringLiteral("recordAllPoints")).toBool(cfg.recordAllPoints);
    const QJsonArray selected = json.value(QStringLiteral("selectedPoints")).toArray();
    for (const QJsonValue &entry : selected) {
        const QString name = entry.toString();
        if (!name.isEmpty()) {
            cfg.selectedPoints.append(name);
        }
    }
    cfg.mode = modeFromJsonValue(json.value(QStringLiteral("mode")));
    cfg.intervalMs = json.value(QStringLiteral("intervalMs")).toInt(cfg.intervalMs);
    cfg.changeDeadband = json.value(QStringLiteral("changeDeadband")).toDouble(cfg.changeDeadband);
    cfg.triggerCondition = json.value(QStringLiteral("triggerCondition")).toString();
    cfg.enableSqlite = json.value(QStringLiteral("enableSqlite")).toBool(cfg.enableSqlite);
    cfg.enableCsv = json.value(QStringLiteral("enableCsv")).toBool(cfg.enableCsv);
    cfg.outputDir = json.value(QStringLiteral("outputDir")).toString();
    cfg.filePrefix = json.value(QStringLiteral("filePrefix")).toString(cfg.filePrefix);
    cfg.rotation = rotationFromJsonValue(json.value(QStringLiteral("rotation")));
    cfg.maxRowsPerFile = json.value(QStringLiteral("maxRowsPerFile")).toInt(cfg.maxRowsPerFile);
    cfg.maxSizeMb = json.value(QStringLiteral("maxSizeMb")).toInt(cfg.maxSizeMb);
    cfg.maxDurationMinutes = json.value(QStringLiteral("maxDurationMinutes")).toInt(cfg.maxDurationMinutes);
    return sanitizeConfig(std::move(cfg));
}

DataRecorder::DataRecorder(ProjectData *data, QObject *parent)
    : QObject(parent), m_data(data), m_store(new HistoryStore(this))
{
    m_timer.setInterval(m_config.intervalMs);
    connect(&m_timer, &QTimer::timeout, this, &DataRecorder::onTimerTick);
    m_csvFlushTimer.setSingleShot(true);
    m_csvFlushTimer.setInterval(int(kCsvFlushMsInterval));
    connect(&m_csvFlushTimer, &QTimer::timeout, this, &DataRecorder::flushPendingCsv);
    connect(m_store, &HistoryStore::storageError, this, [this](const QString &message) {
        if (!m_hasSqliteSession || !m_activeConfig.enableSqlite || !m_store) {
            return;
        }
        reportError(message);
    });
    if (m_data) {
        connect(m_data, &ProjectData::valuesChanged, this, &DataRecorder::onValuesChanged);
    }
}

DataRecorder::~DataRecorder() { stop(); }

void DataRecorder::configureProject(const QJsonObject &logic, const QString &projectName, const QString &storageKey)
{
    stop();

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
    m_status = Status{};
    ++m_sessionGeneration;
    m_csvWrittenSamples = 0;
    m_hasSqliteSession = false;
    if (m_store) {
        m_store->resetStats();
    }
    if (!m_storageKey.isEmpty()) {
        loadFromSettings();
    }

    emit projectConfigured();
    emit stateChanged();
}

void DataRecorder::setConfig(const Config &config)
{
    m_config = sanitizeConfig(config);
    if (!m_status.recording) {
        m_timer.setInterval(m_config.intervalMs);
    }
    saveToSettings();
    emit stateChanged();
}

bool DataRecorder::start(QString *error)
{
    if (error) {
        error->clear();
    }
    if (m_status.recording) {
        stop();
    }

    const auto fail = [&](const QString &reason) {
        if (error) {
            *error = reason;
        }
        reportError(reason);
        return false;
    };

    m_activeConfig = sanitizeConfig(m_config);
    m_csvFailed = false;

    if (!m_activeConfig.enableSqlite && !m_activeConfig.enableCsv) {
        return fail(tr("请至少启用 SQLite 数据库或 CSV 文件中的一种存储方式"));
    }
    if (m_activeConfig.mode == Mode::Condition) {
        const QString expr = m_activeConfig.triggerCondition.trimmed();
        bool validExpr = false;
        if (!expr.isEmpty()) {
            Expression::references(expr, &validExpr);
        }
        if (!validExpr) {
            return fail(tr("条件触发模式需要填写有效的触发条件表达式"));
        }
    }

    const QStringList targets = resolveTargetPoints();
    if (targets.isEmpty()) {
        return fail(tr("请至少选择一个要记录的数据点"));
    }

    const QString outDir = m_activeConfig.outputDir.trimmed().isEmpty() ? defaultOutputDir() : m_activeConfig.outputDir.trimmed();
    if (outDir.isEmpty() || !QDir().mkpath(outDir)) {
        return fail(tr("无法创建数据记录输出目录：%1").arg(outDir));
    }

    const qint64 startedAtMs = nowEpochMs();
    m_activePoints = targets;
    m_lastRecorded.clear();
    m_lastConditionActive = false;

    m_status = Status{};
    ++m_sessionGeneration;
    m_csvWrittenSamples = 0;
    m_hasSqliteSession = false;
    if (m_store) {
        m_store->resetStats();
    }
    m_csvOutputDir = outDir;
    m_csvSessionBase = uniqueCsvSessionBase(outDir, sanitizePrefix(m_activeConfig.filePrefix), startedAtMs);
    m_csvRowsInVolume = 0;
    m_csvBytesInVolume = 0;
    m_csvVolumeStartedAtMs = startedAtMs;
    m_lastCsvFlushMs = startedAtMs;
    m_csvRowsSinceFlush = 0;

    if (m_activeConfig.enableSqlite) {
        const QString sqlitePath = QDir(outDir).filePath(QStringLiteral("history.sqlite"));
        QString storeErr;
        if (!m_store->openSession(sqlitePath, m_projectName, modeLabel(m_activeConfig.mode), startedAtMs, {}, &storeErr)) {
            return fail(storeErr.isEmpty() ? tr("无法启动 SQLite 历史记录会话") : storeErr);
        }
        m_hasSqliteSession = true;
        m_status.sessionId = m_store->activeSessionId();
        m_status.currentSqlitePath = sqlitePath;
    }

    if (m_activeConfig.enableCsv) {
        QString csvErr;
        if (!openNextCsvVolume(startedAtMs, &csvErr)) {
            if (m_store->isOpen()) {
                m_store->closeSession(startedAtMs);
            }
            m_hasSqliteSession = false;
            if (m_store) {
                m_store->resetStats();
            }
            m_status = Status{};
            return fail(csvErr);
        }
    }

    m_status.recording = true;
    m_timer.setInterval(m_activeConfig.intervalMs);
    if (m_activeConfig.mode == Mode::Periodic || m_activeConfig.mode == Mode::Condition) {
        m_timer.start();
    } else {
        m_timer.stop();
    }

    emit stateChanged();
    return true;
}

void DataRecorder::stop()
{
    const bool wasRecording = m_status.recording;
    m_timer.stop();
    m_status.recording = false;

    closeCsvVolume();
    if (m_store && m_store->isOpen()) {
        m_store->closeSession(nowEpochMs());
    }

    m_lastRecorded.clear();
    m_lastConditionActive = false;

    if (wasRecording) {
        emit stateChanged();
    }
}

DataRecorder::Status DataRecorder::status() const
{
    Status out = m_status;
    if (m_hasSqliteSession && m_store) {
        out.writtenSamples = m_store->writtenSamples();
        out.droppedSamples = m_store->droppedSamples();
        out.pendingQueueDepth = m_store->pendingQueueDepth();
        out.maxCommitLatencyMs = m_store->maxCommitLatencyMs();
    } else if (m_activeConfig.enableCsv) {
        out.writtenSamples = m_csvWrittenSamples;
        out.droppedSamples = 0;
        out.pendingQueueDepth = 0;
        out.maxCommitLatencyMs = 0;
    }
    return out;
}

QString DataRecorder::defaultOutputDir() const
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty()) {
        base = QDir::tempPath() + QStringLiteral("/FluentHMIStudio");
    }
    const QString keySeed = !m_storageKey.isEmpty() ? m_storageKey : m_projectName;
    const QString subDir =
        keySeed.isEmpty()
            ? QStringLiteral("default")
            : QString::fromLatin1(QCryptographicHash::hash(keySeed.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
    return QDir(base).filePath(QStringLiteral("recordings/") + subDir);
}

QString DataRecorder::effectiveOutputDir() const
{
    const QString custom = m_config.outputDir.trimmed();
    return custom.isEmpty() ? defaultOutputDir() : custom;
}

QString DataRecorder::effectiveSqlitePath() const
{
    return QDir(effectiveOutputDir()).filePath(QStringLiteral("history.sqlite"));
}

void DataRecorder::setClock(std::function<qint64()> clock) { m_clock = std::move(clock); }

qint64 DataRecorder::nowEpochMs() const
{
    return m_clock ? m_clock() : QDateTime::currentMSecsSinceEpoch();
}

void DataRecorder::recordNow()
{
    if (!m_status.recording) {
        return;
    }
    if (m_activeConfig.mode == Mode::Condition) {
        const bool active = evaluateTriggerCondition();
        m_lastConditionActive = active;
        if (!active) {
            return;
        }
    }
    captureRow(nowEpochMs());
}

void DataRecorder::flush()
{
    m_csvFlushTimer.stop();
    if (m_csvFile.isOpen()) {
        if (!m_csvFile.flush()) {
            reportError(tr("刷新 CSV 记录失败：%1").arg(m_csvFile.errorString()));
        }
        m_csvRowsSinceFlush = 0;
        m_lastCsvFlushMs = nowEpochMs();
    }
    if (m_store && m_store->isOpen()) {
        m_store->flush();
    }
}

void DataRecorder::setMaxCsvBytesForTest(qint64 bytes) { m_maxCsvBytesForTest = bytes; }

QString DataRecorder::modeLabel(Mode mode)
{
    switch (mode) {
    case Mode::Periodic: return QCoreApplication::translate("fhmi", "周期记录");
    case Mode::OnChange: return QCoreApplication::translate("fhmi", "变化触发");
    case Mode::Condition: return QCoreApplication::translate("fhmi", "条件触发");
    }
    return {};
}

QString DataRecorder::rotationLabel(RotationPolicy policy)
{
    switch (policy) {
    case RotationPolicy::ByRows: return QCoreApplication::translate("fhmi", "按行数切分");
    case RotationPolicy::BySizeMb: return QCoreApplication::translate("fhmi", "按大小切分");
    case RotationPolicy::ByDurationMinutes: return QCoreApplication::translate("fhmi", "按时长切分");
    }
    return {};
}

void DataRecorder::saveToSettings() const
{
    const QString key = settingsKey();
    if (key.isEmpty()) {
        return;
    }
    const QByteArray payload = QJsonDocument(m_config.toJson()).toJson(QJsonDocument::Compact);
    QSettings().setValue(key, QString::fromUtf8(payload));
}

void DataRecorder::loadFromSettings()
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

DataRecorder::Config DataRecorder::sanitizeConfig(Config config)
{
    config.intervalMs = std::clamp(config.intervalMs, kMinIntervalMs, kMaxIntervalMs);
    if (!std::isfinite(config.changeDeadband) || config.changeDeadband < 0.0) {
        config.changeDeadband = 0.0;
    }
    config.outputDir = config.outputDir.trimmed();
    config.filePrefix = config.filePrefix.trimmed();
    if (config.filePrefix.isEmpty()) {
        config.filePrefix = QStringLiteral("record");
    }
    config.maxRowsPerFile = std::clamp(config.maxRowsPerFile, kMinRowsPerFile, kMaxRowsPerFile);
    config.maxSizeMb = std::clamp(config.maxSizeMb, kMinSizeMb, kMaxSizeMb);
    config.maxDurationMinutes = std::clamp(config.maxDurationMinutes, kMinDurationMinutes, kMaxDurationMinutes);

    QStringList deduped;
    QSet<QString> seen;
    for (const QString &name : std::as_const(config.selectedPoints)) {
        if (!name.isEmpty() && !seen.contains(name)) {
            seen.insert(name);
            deduped.append(name);
        }
    }
    config.selectedPoints = std::move(deduped);
    return config;
}

QStringList DataRecorder::resolveTargetPoints() const
{
    if (m_activeConfig.recordAllPoints) {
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
    return m_activeConfig.selectedPoints;
}

QString DataRecorder::settingsKey() const
{
    if (m_storageKey.isEmpty()) {
        return {};
    }
    const QByteArray digest = QCryptographicHash::hash(m_storageKey.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("dataRecorder/") + QString::fromLatin1(digest);
}

bool DataRecorder::evaluateTriggerCondition() const
{
    if (!m_data || m_activeConfig.triggerCondition.trimmed().isEmpty()) {
        return false;
    }
    return bindingBoolean(m_data->evaluateExpression(m_activeConfig.triggerCondition)).value_or(false);
}

void DataRecorder::onValuesChanged()
{
    if (!m_status.recording) {
        return;
    }

    if (m_activeConfig.mode == Mode::OnChange) {
        bool changed = false;
        for (const QString &pointName : std::as_const(m_activePoints)) {
            const DataPointSample sample = m_data ? m_data->sample(pointName) : DataPointSample{};
            const std::optional<double> numVal =
                (sample.value.isValid() && !sample.value.isNull()) ? bindingFloat(sample.value) : std::nullopt;
            const QString textVal =
                (sample.value.isValid() && !sample.value.isNull()) ? displayString(sample.value) : QString();

            const auto it = m_lastRecorded.constFind(pointName);
            if (it == m_lastRecorded.constEnd()) {
                changed = true;
                break;
            }
            const LastPointState &prev = it.value();
            if (sample.quality != prev.quality || numVal.has_value() != prev.numValue.has_value()) {
                changed = true;
                break;
            }
            if (numVal.has_value()) {
                const auto isExactInt = [](const QVariant &v) {
                    const int tid = v.typeId();
                    return tid == QMetaType::LongLong || tid == QMetaType::ULongLong || tid == QMetaType::Int ||
                           tid == QMetaType::UInt || tid == QMetaType::Short || tid == QMetaType::UShort ||
                           tid == QMetaType::Char || tid == QMetaType::SChar || tid == QMetaType::UChar;
                };
                if (isExactInt(sample.value) && isExactInt(prev.rawValue)) {
                    const auto isUnsigned = [](const QVariant &v) {
                        const int tid = v.typeId();
                        return tid == QMetaType::ULongLong || tid == QMetaType::UInt ||
                               tid == QMetaType::UShort || tid == QMetaType::UChar;
                    };
                    const bool curU = isUnsigned(sample.value);
                    const bool prevU = isUnsigned(prev.rawValue);
                    quint64 absDiff = 0;
                    bool overflowDiff = false;
                    if (curU && prevU) {
                        const quint64 a = sample.value.toULongLong();
                        const quint64 b = prev.rawValue.toULongLong();
                        absDiff = a >= b ? (a - b) : (b - a);
                    } else if (!curU && !prevU) {
                        const qint64 a = sample.value.toLongLong();
                        const qint64 b = prev.rawValue.toLongLong();
                        absDiff = a >= b ? (quint64(a) - quint64(b)) : (quint64(b) - quint64(a));
                    } else {
                        const quint64 u = curU ? sample.value.toULongLong() : prev.rawValue.toULongLong();
                        const qint64 s = curU ? prev.rawValue.toLongLong() : sample.value.toLongLong();
                        if (s < 0) {
                            const quint64 negMag = quint64(0) - quint64(s);
                            if (u > std::numeric_limits<quint64>::max() - negMag)
                                overflowDiff = true;
                            else
                                absDiff = u + negMag;
                        } else {
                            const quint64 su = quint64(s);
                            absDiff = u >= su ? (u - su) : (su - u);
                        }
                    }
                    const double db = m_activeConfig.changeDeadband;
                    const bool exceeds = overflowDiff || (db <= 0.0 ? absDiff > 0
                                                                    : (double(absDiff) > db ||
                                                                       (absDiff >= (quint64(1) << 53) &&
                                                                        db < double(quint64(1) << 53))));
                    if (exceeds) {
                        changed = true;
                        break;
                    }
                } else if (std::abs(*numVal - *prev.numValue) > m_activeConfig.changeDeadband) {
                    changed = true;
                    break;
                }
            } else if (textVal != prev.textValue) {
                changed = true;
                break;
            }
        }
        if (changed) {
            captureRow(nowEpochMs());
        }
        return;
    }

    if (m_activeConfig.mode == Mode::Condition) {
        const bool active = evaluateTriggerCondition();
        const bool risingEdge = active && !m_lastConditionActive;
        m_lastConditionActive = active;
        if (risingEdge) {
            captureRow(nowEpochMs());
        }
    }
}

void DataRecorder::onTimerTick() { recordNow(); }

void DataRecorder::captureRow(qint64 timestampMs)
{
    if (!m_status.recording || m_activePoints.isEmpty()) {
        return;
    }

    QList<HistorySample> sqlBatch;
    if (m_activeConfig.enableSqlite) {
        sqlBatch.reserve(m_activePoints.size());
    }
    QStringList csvValues;
    if (m_activeConfig.enableCsv && !m_csvFailed) {
        csvValues.reserve(m_activePoints.size());
    }

    for (const QString &pointName : std::as_const(m_activePoints)) {
        const DataPointSample sample = m_data ? m_data->sample(pointName) : DataPointSample{};
        const bool hasValue = sample.value.isValid() && !sample.value.isNull();
        const std::optional<double> numVal = hasValue ? bindingFloat(sample.value) : std::nullopt;
        const QString textVal = hasValue ? displayString(sample.value) : QString();

        LastPointState state;
        state.rawValue = sample.value;
        state.numValue = numVal;
        state.textValue = textVal;
        state.quality = sample.quality;
        m_lastRecorded.insert(pointName, std::move(state));

        if (m_activeConfig.enableSqlite) {
            HistorySample hs;
            hs.timestampMs = timestampMs;
            hs.pointName = pointName;
            hs.numValue = numVal;
            hs.textValue = textVal;
            hs.quality = static_cast<int>(sample.quality);
            sqlBatch.append(std::move(hs));
        }
        if (m_activeConfig.enableCsv && !m_csvFailed) {
            csvValues.append(textVal);
        }
    }

    bool sqlOk = false;
    if (m_activeConfig.enableSqlite && m_store && m_store->isOpen() && !sqlBatch.isEmpty()) {
        m_store->enqueueSamples(std::move(sqlBatch));
        sqlOk = true;
    }

    bool csvOk = false;
    if (m_activeConfig.enableCsv && !m_csvFailed) {
        QString csvErr;
        if (writeCsvRow(timestampMs, csvValues, &csvErr)) {
            csvOk = true;
            m_csvWrittenSamples += quint64(m_activePoints.size());
        } else {
            m_csvFailed = true;
            closeCsvVolume();
            if (!sqlOk) {
                m_timer.stop();
                m_status.recording = false;
                m_lastRecorded.clear();
                m_lastConditionActive = false;
            }
            reportError(csvErr);
        }
    }

    if (!sqlOk && !csvOk) {
        return;
    }

    ++m_status.recordedRows;
    m_status.recordedSamples += quint64(m_activePoints.size());
    emit statsUpdated();
}

bool DataRecorder::openNextCsvVolume(qint64 timestampMs, QString *error)
{
    closeCsvVolume();

    if (!QDir().mkpath(m_csvOutputDir)) {
        if (error) {
            *error = tr("无法创建 CSV 输出目录：%1").arg(m_csvOutputDir);
        }
        return false;
    }

    const int nextVolume = m_status.csvVolumeIndex + 1;
    const QString fileName =
        QStringLiteral("%1_part%2.csv").arg(m_csvSessionBase).arg(nextVolume, 3, 10, QLatin1Char('0'));
    const QString fullPath = QDir(m_csvOutputDir).filePath(fileName);

    m_csvFile.setFileName(fullPath);
    if (!m_csvFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) {
            *error = tr("无法创建 CSV 记录文件：%1").arg(m_csvFile.errorString());
        }
        return false;
    }

    QStringList header;
    header.reserve(m_activePoints.size() + 1);
    header.append(tr("时间"));
    for (const QString &pointName : std::as_const(m_activePoints)) {
        header.append(pointName);
    }

    const QByteArray headerBytes = QByteArray::fromHex("efbbbf") + encodeCsvRow(header);
    if (m_csvFile.write(headerBytes) != headerBytes.size() || !m_csvFile.flush()) {
        if (error) {
            *error = tr("写入 CSV 表头失败：%1").arg(m_csvFile.errorString());
        }
        m_csvFile.close();
        return false;
    }

    m_status.csvVolumeIndex = nextVolume;
    m_status.currentCsvPath = fullPath;
    m_csvRowsInVolume = 0;
    m_csvBytesInVolume = headerBytes.size();
    m_csvVolumeStartedAtMs = timestampMs;
    m_lastCsvFlushMs = timestampMs;
    m_csvRowsSinceFlush = 0;
    return true;
}

void DataRecorder::closeCsvVolume()
{
    m_csvFlushTimer.stop();
    if (m_csvFile.isOpen()) {
        m_csvFile.flush();
        m_csvFile.close();
    }
    m_csvRowsSinceFlush = 0;
}

bool DataRecorder::writeCsvRow(qint64 timestampMs, const QStringList &values, QString *error)
{
    QStringList fields;
    fields.reserve(values.size() + 1);
    fields.append(formatTimestamp(timestampMs));
    for (const QString &val : values) {
        fields.append(val);
    }
    const QByteArray line = encodeCsvRow(fields);

    if (timestampMs < m_csvVolumeStartedAtMs) {
        m_csvVolumeStartedAtMs = timestampMs;
    }
    if (timestampMs < m_lastCsvFlushMs) {
        m_lastCsvFlushMs = timestampMs;
    }

    bool needRotate = !m_csvFile.isOpen();
    if (!needRotate) {
        switch (m_activeConfig.rotation) {
        case RotationPolicy::ByRows:
            needRotate = m_csvRowsInVolume >= qint64(std::max(1, m_activeConfig.maxRowsPerFile));
            break;
        case RotationPolicy::BySizeMb: {
            const qint64 maxBytes = m_maxCsvBytesForTest > 0
                                        ? m_maxCsvBytesForTest
                                        : qint64(std::max(1, m_activeConfig.maxSizeMb)) * 1024LL * 1024LL;
            needRotate = m_csvRowsInVolume > 0 && (m_csvBytesInVolume + line.size()) > maxBytes;
            break;
        }
        case RotationPolicy::ByDurationMinutes: {
            const qint64 maxDurationMs = qint64(std::max(1, m_activeConfig.maxDurationMinutes)) * 60000LL;
            needRotate = m_csvRowsInVolume > 0 && (timestampMs - m_csvVolumeStartedAtMs) >= maxDurationMs;
            break;
        }
        }
    }

    if (needRotate) {
        if (!openNextCsvVolume(timestampMs, error)) {
            return false;
        }
    }

    if (m_csvFile.write(line) != line.size()) {
        if (error) {
            *error = tr("写入 CSV 记录失败：%1").arg(m_csvFile.errorString());
        }
        return false;
    }

    ++m_csvRowsInVolume;
    m_csvBytesInVolume += line.size();
    ++m_csvRowsSinceFlush;

    if (m_csvRowsSinceFlush >= kCsvFlushRowInterval || (timestampMs - m_lastCsvFlushMs) >= kCsvFlushMsInterval) {
        m_csvFlushTimer.stop();
        if (!m_csvFile.flush()) {
            if (error) {
                *error = tr("刷新 CSV 记录失败：%1").arg(m_csvFile.errorString());
            }
            return false;
        }
        m_csvRowsSinceFlush = 0;
        m_lastCsvFlushMs = timestampMs;
    } else if (!m_csvFlushTimer.isActive()) {
        m_csvFlushTimer.start();
    }
    return true;
}

void DataRecorder::flushPendingCsv()
{
    if (!m_status.recording || !m_csvFile.isOpen() || m_csvRowsSinceFlush <= 0) {
        return;
    }
    if (!m_csvFile.flush()) {
        const QString err = tr("刷新 CSV 记录失败：%1").arg(m_csvFile.errorString());
        m_csvFailed = true;
        closeCsvVolume();
        if (!m_activeConfig.enableSqlite || !m_store || !m_store->isOpen()) {
            m_timer.stop();
            m_status.recording = false;
            m_lastRecorded.clear();
            m_lastConditionActive = false;
        }
        reportError(err);
        return;
    }
    m_csvRowsSinceFlush = 0;
    m_lastCsvFlushMs = nowEpochMs();
}

void DataRecorder::reportError(const QString &message)
{
    m_status.lastError = message;
    emit errorOccurred(message);
    emit stateChanged();
}

} // namespace fhmi
