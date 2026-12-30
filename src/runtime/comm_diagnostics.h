#pragma once

#include "comm/comm_hub.h"
#include "comm/opcua/opcua_client.h"
#include "comm/point_session_client.h"
#include "comm/s7/s7_client.h"
#include "runtime/modbus_poller.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <deque>
#include <functional>

class QTimer;

namespace fhmi {

class CommDiagnostics : public QObject
{
    Q_OBJECT

  public:
    enum class Health
    {
        Disconnected,
        Healthy,
        Slow,
        Degraded,
    };

    struct BlockMetrics
    {
        QString key;
        int configuredPeriodMs = 0;
        double actualPeriodMs = 0.0;
        double avgRttMs = 0.0;
        qint64 maxRttMs = 0;
        quint64 requests = 0;
        quint64 failures = 0;
        int consecutiveFailures = 0;
        QString lastError;
    };

    struct ConnectionMetrics
    {
        QString connectionId;
        QString protocol;
        QString endpoint;
        bool connected = false;
        bool isPolled = false;
        int configuredPeriodMs = 0;
        double actualPeriodMs = 0.0;
        double avgRttMs = 0.0;
        qint64 maxRttMs = 0;
        quint64 totalRequests = 0;
        quint64 failedRequests = 0;
        int consecutiveFailures = 0;
        double errorRatePct = 0.0;
        double rxFramesPerSec = 0.0;
        double txFramesPerSec = 0.0;
        double rxBytesPerSec = 0.0;
        double txBytesPerSec = 0.0;
        quint64 rxTotalFrames = 0;
        quint64 txTotalFrames = 0;
        quint64 rxTotalBytes = 0;
        quint64 txTotalBytes = 0;
        quint64 rejectedFrames = 0;
        qint64 lastInterPacketMs = -1;
        QString lastError;
        Health health = Health::Disconnected;
        QList<BlockMetrics> blocks;
    };

    struct UiJitterMetrics
    {
        double p50Ms = 0.0;
        double p95Ms = 0.0;
        double maxMs = 0.0;
        int sampleCount = 0;
    };

    explicit CommDiagnostics(CommHub *hub, ModbusPoller *poller, S7Client *s7, QObject *parent = nullptr,
                             OpcUaClient *opcua = nullptr);

    void registerPointSession(IPointSession *session);
    void setConfiguredCards(const QJsonArray &connectionCards, const QString &projectParser);
    void reset();
    void setPaused(bool paused);
    bool isPaused() const { return m_paused; }
    void setUiJitterSamplingEnabled(bool enabled);
    bool isUiJitterSamplingEnabled() const;
    void recordUiJitterSampleForTest(double jitterMs);
    void setClock(std::function<qint64()> clock);
    void tickRates();
    QList<ConnectionMetrics> snapshot() const;
    UiJitterMetrics uiJitter() const;
    QString exportCsvText() const;
    bool saveCsv(const QString &path, QString *error = nullptr) const;

  signals:
    void updated();

  private:
    struct BlockEntry
    {
        BlockMetrics metrics;
        double rttSumMs = 0.0;
        quint64 rttSamples = 0;
        qint64 lastSampleAtMs = -1;
        quint64 actualPeriodSamples = 0;
    };

    struct ConnectionEntry
    {
        ConnectionMetrics metrics;
        bool fromHubLink = false;
        bool isS7 = false;
        bool isOpcUa = false;
        QString pointSessionProtocol;
        double rttSumMs = 0.0;
        quint64 rttSamples = 0;
        qint64 lastRxAtMs = -1;
        quint64 bucketRxFrames = 0;
        quint64 bucketTxFrames = 0;
        quint64 bucketRxBytes = 0;
        quint64 bucketTxBytes = 0;
        QHash<QString, BlockEntry> blocks;
        QStringList blockOrder;
    };

    qint64 nowMs() const;
    ConnectionEntry &ensureEntry(const QString &connectionId);
    void syncLiveConnections();
    void recordPolledSample(const QString &connectionId, const QString &defaultProtocol, const QString &endpoint,
                            const QString &blockKey, int configuredPeriodMs, qint64 rttMs, bool ok,
                            const QString &error);
    void recordJitterSample(double jitterMs);
    static Health classifyHealth(const ConnectionMetrics &metrics);

    QPointer<CommHub> m_hub;
    QPointer<ModbusPoller> m_poller;
    QPointer<S7Client> m_s7;
    QPointer<OpcUaClient> m_opcua;
    QHash<QString, QPointer<IPointSession>> m_pointSessions;
    QTimer *m_rateTimer = nullptr;
    QTimer *m_jitterTimer = nullptr;
    QElapsedTimer m_steady;
    QElapsedTimer m_jitterElapsed;
    std::function<qint64()> m_clock;
    qint64 m_lastRateTickMs = 0;
    bool m_paused = false;
    bool m_jitterEnabled = false;
    QHash<QString, ConnectionEntry> m_entries;
    QStringList m_order;
    std::deque<double> m_jitterSamples;
};

} // namespace fhmi
