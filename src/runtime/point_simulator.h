#pragma once

#include "runtime/project_data.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QVariant>

#include <functional>
#include <optional>

namespace fhmi {

class PointSimulator : public QObject
{
    Q_OBJECT
  public:
    enum class Mode { Off, Manual, Sine, Ramp, Square, Random, EnumCycle };

    struct ChannelConfig
    {
        Mode mode = Mode::Off;
        QVariant manualValue = 0.0;
        double center = 50.0;
        double amplitude = 25.0;
        double minValue = 0.0;
        double maxValue = 100.0;
        int periodMs = 4000;
        double phaseDeg = 0.0;
        double dutyPct = 50.0;
        int decimals = 2;
        QStringList enumValues;
        int stepIntervalMs = 1000;
        DataQuality faultQuality = DataQuality::Current;
        QString faultDetail;

        QJsonObject toJson() const;
        static ChannelConfig fromJson(const QJsonObject &json);
    };

    explicit PointSimulator(ProjectData *data, QObject *parent = nullptr);

    ProjectData *projectData() const { return m_data.data(); }

    void configureProject(const QJsonObject &logic, const QString &storageKey = {});
    void setRunning(bool running);
    bool isRunning() const { return m_running; }

    void setWriteIsolationEnabled(bool enabled);
    void setTransientWriteIsolationOverride(std::optional<bool> overrideValue);
    bool isWriteIsolationEnabled() const { return m_transientWriteIsolationOverride.value_or(m_writeIsolation); }
    void setLoopbackWritesToManualPoints(bool enabled);
    bool loopbackWritesToManualPoints() const { return m_loopbackWrites; }

    bool hasActiveSimulations() const;
    int activeSimulationCount() const;
    bool shouldIsolateHardwareWrites() const { return m_running && isWriteIsolationEnabled() && hasActiveSimulations(); }

    ChannelConfig channel(const QString &pointName) const;
    void setChannel(const QString &pointName, const ChannelConfig &config);
    void stopChannel(const QString &pointName);
    void stopAll();

    void injectQualityFault(const QString &pointName, DataQuality quality, const QString &detail = {});
    void clearQualityFault(const QString &pointName);
    void injectSpike(const QString &pointName, const QVariant &spikeValue, int durationMs = 500);

    bool handleIsolatedPointWrite(const QString &pointName, const QVariant &value);

    void setClock(std::function<qint64()> clock);
    qint64 nowMs() const;
    void stepSimulation();

    void saveToSettings() const;
    void loadFromSettings();

    static QString modeLabel(Mode mode);

  signals:
    void projectConfigured();
    void stateChanged();

  private:
    struct ActiveSpike
    {
        QVariant value;
        qint64 endMs = 0;
        bool createdTemporaryOverride = false;
    };

    struct ChannelRuntime
    {
        QVariant lastPushedValue;
        DataQuality lastPushedQuality = DataQuality::Waiting;
        QString lastPushedDetail;
        bool hasPushed = false;
        double lastRandomValue = 0.0;
        qint64 lastRandomMs = 0;
        bool hasRandomValue = false;
    };

    static bool isChannelActive(const ChannelConfig &config);
    static ChannelConfig sanitizeConfig(ChannelConfig config);

    QVariant evaluateChannel(const QString &pointName, const ChannelConfig &config, qint64 tMs);
    void applyChannel(const QString &pointName, qint64 tMs, bool forcePush);
    void updateTimerState();
    QString settingsKey() const;

    QPointer<ProjectData> m_data;
    QTimer m_timer;
    QElapsedTimer m_elapsedTimer;
    std::function<qint64()> m_clock;

    QString m_storageKey;
    bool m_hasProjectSchema = false;
    QSet<QString> m_knownPoints;
    QHash<QString, QVariant> m_pointInitialValues;

    QHash<QString, ChannelConfig> m_channels;
    QHash<QString, ChannelRuntime> m_runtime;
    QHash<QString, ActiveSpike> m_spikes;

    bool m_running = false;
    bool m_writeIsolation = true;
    std::optional<bool> m_transientWriteIsolationOverride;
    bool m_loopbackWrites = true;
};

} // namespace fhmi
