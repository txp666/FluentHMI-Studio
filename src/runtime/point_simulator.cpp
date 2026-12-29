#include "runtime/point_simulator.h"

#include "core/project_logic.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRandomGenerator>
#include <QtCore/QSettings>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fhmi {
namespace {

constexpr int kTickIntervalMs = 50;
constexpr double kPi = 3.14159265358979323846;

double roundToDecimals(double value, int decimals)
{
    if (!std::isfinite(value)) {
        return 0.0;
    }
    const int d = std::clamp(decimals, 0, 6);
    if (d == 0) {
        const double rounded = std::round(value);
        return rounded == 0.0 ? 0.0 : rounded;
    }
    const double factor = std::pow(10.0, d);
    const double rounded = std::round(value * factor) / factor;
    return rounded == 0.0 ? 0.0 : rounded;
}

qint64 nonNegativeMod(qint64 value, qint64 period)
{
    const qint64 rem = value % period;
    return rem < 0 ? rem + period : rem;
}

QVariant parseEnumToken(const QString &token)
{
    const QString trimmed = token.trimmed();
    bool intOk = false;
    const qlonglong intVal = trimmed.toLongLong(&intOk);
    if (intOk) {
        if (intVal >= std::numeric_limits<int>::min() && intVal <= std::numeric_limits<int>::max()) {
            return QVariant(int(intVal));
        }
        return QVariant::fromValue(intVal);
    }
    bool dblOk = false;
    const double dblVal = trimmed.toDouble(&dblOk);
    if (dblOk && std::isfinite(dblVal)) {
        return QVariant(dblVal);
    }
    return QVariant(trimmed);
}

QString modeToKey(PointSimulator::Mode mode)
{
    switch (mode) {
    case PointSimulator::Mode::Off: return QStringLiteral("off");
    case PointSimulator::Mode::Manual: return QStringLiteral("manual");
    case PointSimulator::Mode::Sine: return QStringLiteral("sine");
    case PointSimulator::Mode::Ramp: return QStringLiteral("ramp");
    case PointSimulator::Mode::Square: return QStringLiteral("square");
    case PointSimulator::Mode::Random: return QStringLiteral("random");
    case PointSimulator::Mode::EnumCycle: return QStringLiteral("enumCycle");
    }
    return QStringLiteral("off");
}

PointSimulator::Mode modeFromJsonValue(const QJsonValue &val)
{
    if (val.isDouble()) {
        const int idx = val.toInt(0);
        if (idx >= int(PointSimulator::Mode::Off) && idx <= int(PointSimulator::Mode::EnumCycle)) {
            return static_cast<PointSimulator::Mode>(idx);
        }
        return PointSimulator::Mode::Off;
    }
    const QString key = val.toString();
    if (key == QLatin1String("manual")) return PointSimulator::Mode::Manual;
    if (key == QLatin1String("sine")) return PointSimulator::Mode::Sine;
    if (key == QLatin1String("ramp")) return PointSimulator::Mode::Ramp;
    if (key == QLatin1String("square")) return PointSimulator::Mode::Square;
    if (key == QLatin1String("random")) return PointSimulator::Mode::Random;
    if (key == QLatin1String("enumCycle")) return PointSimulator::Mode::EnumCycle;
    return PointSimulator::Mode::Off;
}

QString qualityToKey(DataQuality quality)
{
    switch (quality) {
    case DataQuality::Waiting: return QStringLiteral("waiting");
    case DataQuality::Current: return QStringLiteral("current");
    case DataQuality::Old: return QStringLiteral("old");
    case DataQuality::Invalid: return QStringLiteral("invalid");
    case DataQuality::ConversionFailed: return QStringLiteral("conversionFailed");
    case DataQuality::Ambiguous: return QStringLiteral("ambiguous");
    case DataQuality::ConfigurationError: return QStringLiteral("configurationError");
    }
    return QStringLiteral("current");
}

DataQuality qualityFromJsonValue(const QJsonValue &val)
{
    const QString key = val.toString();
    if (key == QLatin1String("waiting")) return DataQuality::Waiting;
    if (key == QLatin1String("old")) return DataQuality::Old;
    if (key == QLatin1String("invalid")) return DataQuality::Invalid;
    if (key == QLatin1String("conversionFailed")) return DataQuality::ConversionFailed;
    if (key == QLatin1String("ambiguous")) return DataQuality::Ambiguous;
    if (key == QLatin1String("configurationError")) return DataQuality::ConfigurationError;
    return DataQuality::Current;
}

bool sameVariantExact(const QVariant &a, const QVariant &b)
{
    return a.metaType() == b.metaType() && a == b;
}

} // namespace

QJsonObject PointSimulator::ChannelConfig::toJson() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("mode"), modeToKey(mode));
    obj.insert(QStringLiteral("manualValue"), QJsonValue::fromVariant(manualValue));
    obj.insert(QStringLiteral("center"), center);
    obj.insert(QStringLiteral("amplitude"), amplitude);
    obj.insert(QStringLiteral("minValue"), minValue);
    obj.insert(QStringLiteral("maxValue"), maxValue);
    obj.insert(QStringLiteral("periodMs"), periodMs);
    obj.insert(QStringLiteral("phaseDeg"), phaseDeg);
    obj.insert(QStringLiteral("dutyPct"), dutyPct);
    obj.insert(QStringLiteral("decimals"), decimals);
    obj.insert(QStringLiteral("enumValues"), QJsonArray::fromStringList(enumValues));
    obj.insert(QStringLiteral("stepIntervalMs"), stepIntervalMs);
    obj.insert(QStringLiteral("faultQuality"), qualityToKey(faultQuality));
    obj.insert(QStringLiteral("faultDetail"), faultDetail);
    return obj;
}

PointSimulator::ChannelConfig PointSimulator::ChannelConfig::fromJson(const QJsonObject &json)
{
    ChannelConfig cfg;
    cfg.mode = modeFromJsonValue(json.value(QStringLiteral("mode")));
    const QJsonValue manual = json.value(QStringLiteral("manualValue"));
    if (!manual.isUndefined() && !manual.isNull()) {
        cfg.manualValue = manual.toVariant();
    }
    cfg.center = json.value(QStringLiteral("center")).toDouble(cfg.center);
    cfg.amplitude = json.value(QStringLiteral("amplitude")).toDouble(cfg.amplitude);
    cfg.minValue = json.value(QStringLiteral("minValue")).toDouble(cfg.minValue);
    cfg.maxValue = json.value(QStringLiteral("maxValue")).toDouble(cfg.maxValue);
    cfg.periodMs = json.value(QStringLiteral("periodMs")).toInt(cfg.periodMs);
    cfg.phaseDeg = json.value(QStringLiteral("phaseDeg")).toDouble(cfg.phaseDeg);
    cfg.dutyPct = json.value(QStringLiteral("dutyPct")).toDouble(cfg.dutyPct);
    cfg.decimals = json.value(QStringLiteral("decimals")).toInt(cfg.decimals);
    const QJsonArray enums = json.value(QStringLiteral("enumValues")).toArray();
    for (const QJsonValue &entry : enums) {
        cfg.enumValues.append(entry.toString());
    }
    cfg.stepIntervalMs = json.value(QStringLiteral("stepIntervalMs")).toInt(cfg.stepIntervalMs);
    cfg.faultQuality = qualityFromJsonValue(json.value(QStringLiteral("faultQuality")));
    cfg.faultDetail = json.value(QStringLiteral("faultDetail")).toString();
    return sanitizeConfig(std::move(cfg));
}

PointSimulator::PointSimulator(ProjectData *data, QObject *parent)
    : QObject(parent), m_data(data)
{
    m_elapsedTimer.start();
    m_timer.setInterval(kTickIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &PointSimulator::stepSimulation);
}

void PointSimulator::configureProject(const QJsonObject &logic, const QString &storageKey)
{
    m_timer.stop();
    m_running = false;
    m_spikes.clear();
    m_runtime.clear();
    m_channels.clear();
    m_knownPoints.clear();
    m_pointInitialValues.clear();
    m_storageKey = storageKey;
    m_hasProjectSchema = true;
    m_writeIsolation = true;
    m_loopbackWrites = true;

    const QJsonArray points = logic.value(QStringLiteral("points")).toArray();
    for (const QJsonValue &item : points) {
        const QJsonObject point = item.toObject();
        const QString name = point.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) {
            continue;
        }
        m_knownPoints.insert(name);
        if (isProjectParameter(point)) {
            m_pointInitialValues.insert(name, point.value(QStringLiteral("initialValue")).toVariant());
        }
    }

    if (!m_storageKey.isEmpty()) {
        loadFromSettings();
    }
    emit projectConfigured();
    emit stateChanged();
}

void PointSimulator::setRunning(bool running)
{
    if (m_running == running) {
        if (m_running) {
            updateTimerState();
        }
        return;
    }

    m_running = running;
    if (m_running) {
        m_runtime.clear();
        if (m_data) {
            const qint64 now = nowMs();
            const QStringList names = m_channels.keys();
            for (const QString &name : names) {
                if (!m_running)
                    break;
                const auto it = m_channels.constFind(name);
                if (it != m_channels.constEnd() && isChannelActive(it.value())) {
                    applyChannel(name, now, true);
                }
            }
        }
        updateTimerState();
    } else {
        m_timer.stop();
        m_spikes.clear();
        m_runtime.clear();
        if (m_data) {
            m_data->clearAllSimulations();
        }
    }
    emit stateChanged();
}

void PointSimulator::setWriteIsolationEnabled(bool enabled)
{
    if (m_writeIsolation == enabled) {
        return;
    }
    m_writeIsolation = enabled;
    saveToSettings();
    emit stateChanged();
}

void PointSimulator::setTransientWriteIsolationOverride(std::optional<bool> overrideValue)
{
    if (m_transientWriteIsolationOverride == overrideValue) {
        return;
    }
    const bool wasEffective = isWriteIsolationEnabled();
    m_transientWriteIsolationOverride = overrideValue;
    if (isWriteIsolationEnabled() != wasEffective) {
        emit stateChanged();
    }
}

void PointSimulator::setLoopbackWritesToManualPoints(bool enabled)
{
    if (m_loopbackWrites == enabled) {
        return;
    }
    m_loopbackWrites = enabled;
    saveToSettings();
    emit stateChanged();
}

bool PointSimulator::hasActiveSimulations() const
{
    return activeSimulationCount() > 0;
}

int PointSimulator::activeSimulationCount() const
{
    QSet<QString> active;
    for (auto it = m_channels.constBegin(); it != m_channels.constEnd(); ++it) {
        if (isChannelActive(it.value())) {
            active.insert(it.key());
        }
    }
    for (auto it = m_spikes.constBegin(); it != m_spikes.constEnd(); ++it) {
        active.insert(it.key());
    }
    return int(active.size());
}

PointSimulator::ChannelConfig PointSimulator::channel(const QString &pointName) const
{
    const auto it = m_channels.constFind(pointName);
    return it == m_channels.cend() ? ChannelConfig{} : it.value();
}

void PointSimulator::setChannel(const QString &pointName, const ChannelConfig &config)
{
    if (pointName.isEmpty()) {
        return;
    }
    const ChannelConfig clean = sanitizeConfig(config);
    m_channels.insert(pointName, clean);
    m_runtime.remove(pointName);

    if (m_running && m_data && !m_spikes.contains(pointName)) {
        if (isChannelActive(clean)) {
            applyChannel(pointName, nowMs(), true);
        } else {
            m_data->clearSimulatedPoint(pointName);
        }
    }

    updateTimerState();
    saveToSettings();
    emit stateChanged();
}

void PointSimulator::stopChannel(const QString &pointName)
{
    if (pointName.isEmpty()) {
        return;
    }
    const bool hadChannel = m_channels.remove(pointName) > 0;
    const bool hadSpike = m_spikes.remove(pointName) > 0;
    m_runtime.remove(pointName);

    if (m_running && m_data) {
        m_data->clearSimulatedPoint(pointName);
    }

    updateTimerState();
    if (hadChannel) {
        saveToSettings();
    }
    if (hadChannel || hadSpike) {
        emit stateChanged();
    }
}

void PointSimulator::stopAll()
{
    const bool hadAny = !m_channels.isEmpty() || !m_spikes.isEmpty();
    m_timer.stop();
    m_channels.clear();
    m_runtime.clear();
    m_spikes.clear();

    if (m_data) {
        m_data->clearAllSimulations();
    }
    saveToSettings();
    if (hadAny) {
        emit stateChanged();
    }
}

void PointSimulator::injectQualityFault(const QString &pointName, DataQuality quality, const QString &detail)
{
    if (pointName.isEmpty()) {
        return;
    }
    if (quality == DataQuality::Current) {
        clearQualityFault(pointName);
        return;
    }

    ChannelConfig cfg = channel(pointName);
    cfg.faultQuality = quality;
    cfg.faultDetail = detail;
    m_channels.insert(pointName, sanitizeConfig(cfg));

    if (m_running && m_data) {
        if (const auto spikeIt = m_spikes.constFind(pointName); spikeIt != m_spikes.cend()) {
            m_data->setSimulatedPoint(pointName, spikeIt->value, quality, detail);
        } else {
            applyChannel(pointName, nowMs(), true);
        }
    }

    updateTimerState();
    saveToSettings();
    emit stateChanged();
}

void PointSimulator::clearQualityFault(const QString &pointName)
{
    if (pointName.isEmpty()) {
        return;
    }
    auto it = m_channels.find(pointName);
    if (it == m_channels.end()) {
        return;
    }

    it->faultQuality = DataQuality::Current;
    it->faultDetail.clear();
    const bool active = isChannelActive(*it);

    if (m_running && m_data) {
        if (const auto spikeIt = m_spikes.constFind(pointName); spikeIt != m_spikes.cend()) {
            m_data->setSimulatedPoint(pointName, spikeIt->value, DataQuality::Current, {});
        } else if (active) {
            applyChannel(pointName, nowMs(), true);
        } else {
            m_runtime.remove(pointName);
            m_data->clearSimulatedPoint(pointName);
        }
    }

    updateTimerState();
    saveToSettings();
    emit stateChanged();
}

void PointSimulator::injectSpike(const QString &pointName, const QVariant &spikeValue, int durationMs)
{
    if (!m_running || pointName.isEmpty()) {
        return;
    }

    const ChannelConfig cfg = channel(pointName);
    const qint64 now = nowMs();
    ActiveSpike spike;
    spike.value = spikeValue;
    spike.endMs = now + std::max(1, durationMs);
    spike.createdTemporaryOverride = !isChannelActive(cfg);
    m_spikes.insert(pointName, spike);

    if (m_data) {
        m_data->setSimulatedPoint(pointName, spikeValue, cfg.faultQuality, cfg.faultDetail);
    }

    updateTimerState();
    emit stateChanged();
}

bool PointSimulator::handleIsolatedPointWrite(const QString &pointName, const QVariant &value)
{
    if (!m_loopbackWrites || pointName.isEmpty()) {
        return false;
    }
    auto it = m_channels.find(pointName);
    if (it == m_channels.end() || it->mode != Mode::Manual) {
        return false;
    }

    it->manualValue = value;
    const DataQuality faultQuality = it->faultQuality;
    const QString faultDetail = it->faultDetail;
    m_runtime.remove(pointName);
    if (m_data && !m_spikes.contains(pointName)) {
        {
            ChannelRuntime &rt = m_runtime[pointName];
            rt.lastPushedValue = value;
            rt.lastPushedQuality = faultQuality;
            rt.lastPushedDetail = faultDetail;
            rt.hasPushed = true;
        }
        m_data->setSimulatedPoint(pointName, value, faultQuality, faultDetail);
    }
    saveToSettings();
    emit stateChanged();
    return true;
}

void PointSimulator::setClock(std::function<qint64()> clock)
{
    m_clock = std::move(clock);
}

qint64 PointSimulator::nowMs() const
{
    return m_clock ? m_clock() : m_elapsedTimer.elapsed();
}

void PointSimulator::stepSimulation()
{
    if (!m_data) {
        return;
    }
    const qint64 now = nowMs();

    bool spikesExpired = false;
    if (!m_spikes.isEmpty()) {
        QStringList expiredNames;
        for (auto it = m_spikes.constBegin(); it != m_spikes.constEnd(); ++it) {
            if (now >= it->endMs) {
                expiredNames.append(it.key());
            }
        }
        for (const QString &name : expiredNames) {
            m_spikes.remove(name);
            spikesExpired = true;
            const ChannelConfig cfg = channel(name);
            if (m_running && isChannelActive(cfg)) {
                if (cfg.mode == Mode::Off) {
                    m_runtime.remove(name);
                    m_data->clearSimulatedPoint(name);
                }
                applyChannel(name, now, true);
            } else {
                m_runtime.remove(name);
                m_data->clearSimulatedPoint(name);
            }
        }
    }

    if (m_running) {
        const QStringList names = m_channels.keys();
        for (const QString &name : names) {
            if (!m_running)
                break;
            const auto it = m_channels.constFind(name);
            if (it == m_channels.constEnd())
                continue;
            const ChannelConfig cfg = it.value();
            if (!isChannelActive(cfg) || m_spikes.contains(name)) {
                continue;
            }
            if (cfg.mode == Mode::Off || cfg.mode == Mode::Manual) {
                if (!m_data->isPointSimulated(name)) {
                    applyChannel(name, now, true);
                }
                continue;
            }
            applyChannel(name, now, false);
        }
    }

    if (spikesExpired) {
        updateTimerState();
        emit stateChanged();
    }
}

void PointSimulator::saveToSettings() const
{
    const QString key = settingsKey();
    if (key.isEmpty()) {
        return;
    }

    QJsonObject channelsObj;
    for (auto it = m_channels.constBegin(); it != m_channels.constEnd(); ++it) {
        channelsObj.insert(it.key(), it.value().toJson());
    }

    QJsonObject root;
    root.insert(QStringLiteral("writeIsolation"), m_writeIsolation);
    root.insert(QStringLiteral("loopbackWrites"), m_loopbackWrites);
    root.insert(QStringLiteral("channels"), channelsObj);

    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
    QSettings().setValue(key, QString::fromUtf8(payload));
}

void PointSimulator::loadFromSettings()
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

    const QJsonObject root = doc.object();
    m_writeIsolation = root.value(QStringLiteral("writeIsolation")).toBool(true);
    m_loopbackWrites = root.value(QStringLiteral("loopbackWrites")).toBool(true);
    m_channels.clear();
    m_runtime.clear();

    const QJsonObject channelsObj = root.value(QStringLiteral("channels")).toObject();
    for (auto it = channelsObj.constBegin(); it != channelsObj.constEnd(); ++it) {
        const QString &name = it.key();
        if (m_hasProjectSchema && !m_knownPoints.contains(name)) {
            continue;
        }
        if (it.value().isObject()) {
            m_channels.insert(name, ChannelConfig::fromJson(it.value().toObject()));
        }
    }
}

QString PointSimulator::modeLabel(Mode mode)
{
    switch (mode) {
    case Mode::Off: return QCoreApplication::translate("fhmi", "关闭（真实数据）");
    case Mode::Manual: return QCoreApplication::translate("fhmi", "手动固定值");
    case Mode::Sine: return QCoreApplication::translate("fhmi", "正弦波");
    case Mode::Ramp: return QCoreApplication::translate("fhmi", "斜坡（锯齿）");
    case Mode::Square: return QCoreApplication::translate("fhmi", "方波");
    case Mode::Random: return QCoreApplication::translate("fhmi", "随机噪声");
    case Mode::EnumCycle: return QCoreApplication::translate("fhmi", "枚举轮播");
    }
    return {};
}

bool PointSimulator::isChannelActive(const ChannelConfig &config)
{
    return config.mode != Mode::Off || config.faultQuality != DataQuality::Current;
}

PointSimulator::ChannelConfig PointSimulator::sanitizeConfig(ChannelConfig config)
{
    config.periodMs = std::max(100, config.periodMs);
    config.dutyPct = std::clamp(config.dutyPct, 0.0, 100.0);
    config.decimals = std::clamp(config.decimals, 0, 6);
    config.stepIntervalMs = std::max(50, config.stepIntervalMs);
    if (!std::isfinite(config.center)) config.center = 0.0;
    if (!std::isfinite(config.amplitude)) config.amplitude = 0.0;
    if (!std::isfinite(config.minValue)) config.minValue = 0.0;
    if (!std::isfinite(config.maxValue)) config.maxValue = 100.0;
    if (!std::isfinite(config.phaseDeg)) config.phaseDeg = 0.0;
    return config;
}

QVariant PointSimulator::evaluateChannel(const QString &pointName, const ChannelConfig &config, qint64 tMs)
{
    switch (config.mode) {
    case Mode::Off: {
        if (m_data) {
            const QVariant current = m_data->sample(pointName).value;
            if (current.isValid()) {
                return current;
            }
        }
        return m_pointInitialValues.value(pointName);
    }
    case Mode::Manual:
        return config.manualValue;
    case Mode::Sine: {
        const qint64 period = std::max(100, config.periodMs);
        const double frac = double(nonNegativeMod(tMs, period)) / double(period);
        const double rad = 2.0 * kPi * frac + config.phaseDeg * kPi / 180.0;
        const double val = config.center + config.amplitude * std::sin(rad);
        return roundToDecimals(val, config.decimals);
    }
    case Mode::Ramp: {
        const qint64 period = std::max(100, config.periodMs);
        const double frac = double(nonNegativeMod(tMs, period)) / double(period);
        const double val = config.minValue + (config.maxValue - config.minValue) * frac;
        return roundToDecimals(val, config.decimals);
    }
    case Mode::Square: {
        const qint64 period = std::max(100, config.periodMs);
        const double pct = (double(nonNegativeMod(tMs, period)) / double(period)) * 100.0;
        const double duty = std::clamp(config.dutyPct, 0.0, 100.0);
        return pct < duty ? config.maxValue : config.minValue;
    }
    case Mode::Random: {
        ChannelRuntime &rt = m_runtime[pointName];
        const qint64 interval = std::max(50, config.stepIntervalMs);
        if (!rt.hasRandomValue || tMs < rt.lastRandomMs || (tMs - rt.lastRandomMs) >= interval) {
            const double lo = std::min(config.minValue, config.maxValue);
            const double hi = std::max(config.minValue, config.maxValue);
            const double raw = lo + (hi - lo) * QRandomGenerator::global()->generateDouble();
            rt.lastRandomValue = roundToDecimals(raw, config.decimals);
            rt.lastRandomMs = tMs;
            rt.hasRandomValue = true;
        }
        return rt.lastRandomValue;
    }
    case Mode::EnumCycle: {
        const QStringList defaultEnums{QStringLiteral("0"), QStringLiteral("1")};
        const QStringList &values = config.enumValues.isEmpty() ? defaultEnums : config.enumValues;
        const qint64 stepMs = std::max(100, config.stepIntervalMs);
        const qint64 stepIndex = nonNegativeMod(tMs / stepMs, values.size());
        return parseEnumToken(values.at(int(stepIndex)));
    }
    }
    return {};
}

void PointSimulator::applyChannel(const QString &pointName, qint64 tMs, bool forcePush)
{
    if (!m_data) {
        return;
    }
    const ChannelConfig cfg = channel(pointName);
    const QVariant value = evaluateChannel(pointName, cfg, tMs);
    {
        ChannelRuntime &rt = m_runtime[pointName];
        const bool needsPush = forcePush || !rt.hasPushed || !sameVariantExact(rt.lastPushedValue, value) ||
                               rt.lastPushedQuality != cfg.faultQuality || rt.lastPushedDetail != cfg.faultDetail ||
                               !m_data->isPointSimulated(pointName);
        if (!needsPush) {
            return;
        }
        // Update cache before synchronous publication: setSimulatedPoint() emits valuesChanged(),
        // which may synchronously trigger automation rules and isolated loopback writes that rehash m_runtime.
        rt.lastPushedValue = value;
        rt.lastPushedQuality = cfg.faultQuality;
        rt.lastPushedDetail = cfg.faultDetail;
        rt.hasPushed = true;
    }
    m_data->setSimulatedPoint(pointName, value, cfg.faultQuality, cfg.faultDetail);
}

void PointSimulator::updateTimerState()
{
    const bool shouldRun = m_running && (hasActiveSimulations() || !m_spikes.isEmpty());
    if (shouldRun && !m_timer.isActive()) {
        m_timer.start();
    } else if (!shouldRun && m_timer.isActive()) {
        m_timer.stop();
    }
}

QString PointSimulator::settingsKey() const
{
    if (m_storageKey.isEmpty()) {
        return {};
    }
    const QByteArray digest = QCryptographicHash::hash(m_storageKey.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("pointSimulator/") + QString::fromLatin1(digest);
}

} // namespace fhmi
