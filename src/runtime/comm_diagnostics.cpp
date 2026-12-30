#include "runtime/comm_diagnostics.h"

#include "comm/can/can_link.h"
#include "comm/modbus_slave.h"
#include "core/can_frame.h"
#include "core/data_source.h"
#include "core/protocol_parser.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QTimer>

#include <algorithm>
#include <cmath>
#include <vector>

namespace fhmi {

namespace {

constexpr int kRateIntervalMs = 1000;
constexpr int kJitterIntervalMs = 50;
constexpr size_t kMaxJitterSamples = 60;
constexpr double kPeriodEmaAlpha = 0.25;

QString parserLabel(const QString &parser)
{
    if (parser == QLatin1String("modbus"))
        return QStringLiteral("Modbus RTU");
    if (parser == QLatin1String("modbus_tcp"))
        return QStringLiteral("Modbus TCP");
    if (parser == QLatin1String("modbus_ascii"))
        return QStringLiteral("Modbus ASCII");
    if (parser == QLatin1String("hex") || parser == LinkParser::HexGroup)
        return QStringLiteral("HEX");
    if (parser == QLatin1String("line"))
        return QStringLiteral("Line");
    return parser;
}

QString linkProtocolLabel(const Link *link)
{
    if (!link)
        return {};
    if (link->isCan()) {
        if (const auto *can = qobject_cast<const CanLink *>(link))
            return can->settings().fd ? QStringLiteral("CAN FD") : QStringLiteral("CAN");
        return QStringLiteral("CAN");
    }
    const QString parser = parserLabel(link->parserType());
    if (link->answersModbus())
        return parser + QStringLiteral(" (Slave)");
    return parser;
}

QString frameNoticeText(const FrameNotice &notice)
{
    switch (notice.reason) {
    case FrameNotice::Reason::Length:
        return QCoreApplication::translate("fhmi", "帧长度异常（收到 %1 字节，期望 %2 字节）")
            .arg(notice.received)
            .arg(notice.expected);
    case FrameNotice::Reason::Timeout:
        return QCoreApplication::translate("fhmi", "帧接收超时（已收 %1 字节）").arg(notice.received);
    case FrameNotice::Reason::Checksum:
        return QCoreApplication::translate("fhmi", "帧校验失败（%1 字节）").arg(notice.received);
    case FrameNotice::Reason::Footer:
        return QCoreApplication::translate("fhmi", "帧尾不匹配（%1 字节）").arg(notice.received);
    }
    return {};
}

QString healthLabel(CommDiagnostics::Health health)
{
    switch (health) {
    case CommDiagnostics::Health::Disconnected:
        return QCoreApplication::translate("fhmi", "未连接");
    case CommDiagnostics::Health::Healthy:
        return QCoreApplication::translate("fhmi", "正常");
    case CommDiagnostics::Health::Slow:
        return QCoreApplication::translate("fhmi", "偏慢");
    case CommDiagnostics::Health::Degraded:
        return QCoreApplication::translate("fhmi", "异常");
    }
    return {};
}

QString csvCell(const QString &value)
{
    bool needsQuotes = false;
    for (const QChar ch : value) {
        if (ch == QLatin1Char(',') || ch == QLatin1Char('"') || ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) {
            needsQuotes = true;
            break;
        }
    }
    if (!needsQuotes)
        return value;
    QString escaped = value;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QString csvRow(const QStringList &cells)
{
    QStringList out;
    out.reserve(cells.size());
    for (const QString &cell : cells)
        out.append(csvCell(cell));
    return out.join(QLatin1Char(','));
}

QString formatDecimal(double value, int decimals = 1)
{
    return QString::number(value, 'f', decimals);
}

QString pointSessionProtocolLabel(const QString &protocolId)
{
    if (protocolId == QLatin1String("mc"))
        return QStringLiteral("MC 3E");
    if (protocolId == QLatin1String("scpi"))
        return QStringLiteral("SCPI");
    if (protocolId == QLatin1String("plugin"))
        return QStringLiteral("Plugin");
    if (protocolId == QLatin1String("ads"))
        return QStringLiteral("ADS");
    return protocolId;
}

} // namespace

CommDiagnostics::CommDiagnostics(CommHub *hub, ModbusPoller *poller, S7Client *s7, QObject *parent, OpcUaClient *opcua)
    : QObject(parent), m_hub(hub), m_poller(poller), m_s7(s7), m_opcua(opcua), m_rateTimer(new QTimer(this)),
      m_jitterTimer(new QTimer(this))
{
    m_steady.start();
    m_lastRateTickMs = nowMs();

    m_rateTimer->setInterval(kRateIntervalMs);
    connect(m_rateTimer, &QTimer::timeout, this, [this]() {
        if (m_paused)
            return;
        if (m_clock && nowMs() <= m_lastRateTickMs)
            return;
        tickRates();
    });
    m_rateTimer->start();

    m_jitterTimer->setTimerType(Qt::PreciseTimer);
    m_jitterTimer->setInterval(kJitterIntervalMs);
    connect(m_jitterTimer, &QTimer::timeout, this, [this]() {
        if (!m_jitterEnabled)
            return;
        if (m_paused) {
            m_jitterElapsed.restart();
            return;
        }
        const qint64 elapsed = m_jitterElapsed.isValid() ? m_jitterElapsed.restart() : kJitterIntervalMs;
        recordJitterSample(std::max(0.0, double(elapsed - kJitterIntervalMs)));
    });

    if (m_hub) {
        connect(m_hub, &CommHub::linkConnected, this, [this](const QString &description, const DataSource &source) {
            auto &entry = ensureEntry(source.connectionId);
            entry.fromHubLink = true;
            entry.metrics.connected = true;
            if (!description.isEmpty())
                entry.metrics.endpoint = description;
            if (const Link *link = m_hub->sourceLink(source)) {
                if (entry.metrics.protocol.isEmpty())
                    entry.metrics.protocol = linkProtocolLabel(link);
            } else {
                for (const Link *candidate : m_hub->connectedLinks()) {
                    if (candidate && candidate->connectionId() == source.connectionId) {
                        if (entry.metrics.protocol.isEmpty())
                            entry.metrics.protocol = linkProtocolLabel(candidate);
                        break;
                    }
                }
            }
            if (!m_paused) {
                entry.metrics.consecutiveFailures = 0;
                entry.metrics.lastError.clear();
            }
            entry.metrics.health = classifyHealth(entry.metrics);
            if (!m_paused)
                emit updated();
        });

        connect(m_hub, &CommHub::linkDisconnected, this, [this](const QString &description, const DataSource &source) {
            auto &entry = ensureEntry(source.connectionId);
            entry.metrics.connected = false;
            if (entry.metrics.endpoint.isEmpty() && !description.isEmpty())
                entry.metrics.endpoint = description;
            entry.metrics.rxFramesPerSec = 0.0;
            entry.metrics.txFramesPerSec = 0.0;
            entry.metrics.rxBytesPerSec = 0.0;
            entry.metrics.txBytesPerSec = 0.0;
            entry.metrics.health = classifyHealth(entry.metrics);
            if (!m_paused)
                emit updated();
        });

        connect(m_hub, &CommHub::linksChanged, this, [this]() {
            syncLiveConnections();
            if (!m_paused)
                emit updated();
        });

        connect(m_hub, &CommHub::wireReceived, this, [this](const QByteArray &bytes, const DataSource &source) {
            if (m_paused || bytes.isEmpty())
                return;
            auto &entry = ensureEntry(source.connectionId);
            entry.metrics.rxTotalBytes += quint64(bytes.size());
            entry.bucketRxBytes += quint64(bytes.size());
            emit updated();
        });

        connect(m_hub, &CommHub::unitReceived, this,
                [this](const QByteArray &bytes, const Message &message, const DataSource &source) {
                    if (m_paused || source.canText || bytes.isEmpty())
                        return;
                    if (message.isEmpty()) {
                        if (const Link *link = m_hub->sourceLink(source);
                            link && link->parserType() == QLatin1String("line") && !link->answersModbus())
                            return;
                    }
                    auto &entry = ensureEntry(source.connectionId);
                    const qint64 now = nowMs();
                    if (entry.lastRxAtMs >= 0)
                        entry.metrics.lastInterPacketMs = std::max<qint64>(0, now - entry.lastRxAtMs);
                    entry.lastRxAtMs = now;
                    entry.metrics.rxTotalFrames += 1;
                    entry.bucketRxFrames += 1;
                    emit updated();
                });

        connect(m_hub, &CommHub::bytesSent, this, [this](const QByteArray &bytes, const DataSource &source) {
            if (m_paused || source.canText || bytes.isEmpty())
                return;
            auto &entry = ensureEntry(source.connectionId);
            entry.metrics.txTotalFrames += 1;
            entry.metrics.txTotalBytes += quint64(bytes.size());
            entry.bucketTxFrames += 1;
            entry.bucketTxBytes += quint64(bytes.size());
            emit updated();
        });

        connect(m_hub, &CommHub::canFrames, this,
                [this](CanLink *link, const QList<CanFrame> &frames, bool sent, const DataSource &source) {
                    if (m_paused || frames.isEmpty())
                        return;
                    const QString id =
                        !source.connectionId.isEmpty() ? source.connectionId : (link ? link->connectionId() : QString());
                    auto &entry = ensureEntry(id);
                    if (entry.metrics.protocol.isEmpty())
                        entry.metrics.protocol =
                            (link && link->settings().fd) ? QStringLiteral("CAN FD") : QStringLiteral("CAN");
                    if (entry.metrics.endpoint.isEmpty() && link)
                        entry.metrics.endpoint = link->description();
                    quint64 totalBytes = 0;
                    for (const CanFrame &frame : frames)
                        totalBytes += quint64(frame.data.size());
                    const quint64 count = quint64(frames.size());
                    if (sent) {
                        entry.metrics.txTotalFrames += count;
                        entry.metrics.txTotalBytes += totalBytes;
                        entry.bucketTxFrames += count;
                        entry.bucketTxBytes += totalBytes;
                    } else {
                        const qint64 now = nowMs();
                        if (entry.lastRxAtMs >= 0)
                            entry.metrics.lastInterPacketMs = std::max<qint64>(0, now - entry.lastRxAtMs);
                        entry.lastRxAtMs = now;
                        entry.metrics.rxTotalFrames += count;
                        entry.metrics.rxTotalBytes += totalBytes;
                        entry.bucketRxFrames += count;
                        entry.bucketRxBytes += totalBytes;
                    }
                    emit updated();
                });

        connect(m_hub, &CommHub::frameRejected, this, [this](const FrameNotice &notice, const DataSource &source) {
            if (m_paused)
                return;
            auto &entry = ensureEntry(source.connectionId);
            entry.metrics.rejectedFrames += 1;
            const QString reason = frameNoticeText(notice);
            if (!reason.isEmpty())
                entry.metrics.lastError = reason;
            entry.metrics.health = classifyHealth(entry.metrics);
            emit updated();
        });

        connect(m_hub, &CommHub::linkError, this, [this](const QString &message, const DataSource &source) {
            if (m_paused || message.isEmpty())
                return;
            auto &entry = ensureEntry(source.connectionId);
            entry.metrics.lastError = message;
            entry.metrics.health = classifyHealth(entry.metrics);
            emit updated();
        });

        connect(m_hub, &CommHub::linkWarning, this, [this](const QString &message, const DataSource &source) {
            if (m_paused || message.isEmpty())
                return;
            auto &entry = ensureEntry(source.connectionId);
            entry.metrics.lastError = message;
            entry.metrics.health = classifyHealth(entry.metrics);
            emit updated();
        });
    }

    if (m_poller) {
        connect(m_poller, &ModbusPoller::blockSampled, this, [this](const ModbusPoller::BlockSample &sample) {
            const int endAddr = sample.block.start + std::max(1, sample.block.count) - 1;
            QString key = tr("从站 %1 · FC%2 · %3–%4")
                              .arg(sample.block.slave)
                              .arg(sample.block.fc)
                              .arg(sample.block.start)
                              .arg(endAddr);
            if (!sample.endpoint.isEmpty())
                key = sample.endpoint + QStringLiteral(" · ") + key;
            recordPolledSample(sample.connectionId, QStringLiteral("Modbus"), sample.endpoint, key,
                               sample.configuredPeriodMs, sample.rttMs, sample.ok, sample.error);
        });
    }

    if (m_s7) {
        connect(m_s7, &S7Client::statusChanged, this, [this](const QString &id, bool connected, const QString &) {
            auto &entry = ensureEntry(id);
            entry.isS7 = true;
            entry.metrics.isPolled = true;
            if (entry.metrics.protocol.isEmpty())
                entry.metrics.protocol = QStringLiteral("S7");
            entry.metrics.connected = connected;
            if (connected && !m_paused) {
                entry.metrics.consecutiveFailures = 0;
                entry.metrics.lastError.clear();
            }
            entry.metrics.health = classifyHealth(entry.metrics);
            if (!m_paused)
                emit updated();
        });

        connect(m_s7, &S7Client::errorOccurred, this, [this](const QString &id, const QString &message) {
            if (m_paused || message.isEmpty())
                return;
            auto &entry = ensureEntry(id);
            entry.isS7 = true;
            entry.metrics.isPolled = true;
            if (entry.metrics.protocol.isEmpty())
                entry.metrics.protocol = QStringLiteral("S7");
            entry.metrics.lastError = message;
            entry.metrics.health = classifyHealth(entry.metrics);
            emit updated();
        });

        connect(m_s7, &S7Client::readSampled, this, [this](const S7Client::ReadTelemetry &sample) {
            auto &entry = ensureEntry(sample.connectionId);
            entry.isS7 = true;
            recordPolledSample(sample.connectionId, QStringLiteral("S7"), QString(), sample.address,
                               sample.configuredPeriodMs, sample.rttMs, sample.ok, sample.error);
        });
    }

    if (m_opcua) {
        connect(m_opcua, &OpcUaClient::statusChanged, this, [this](const QString &id, bool connected, const QString &) {
            auto &entry = ensureEntry(id);
            entry.isOpcUa = true;
            if (entry.metrics.protocol.isEmpty())
                entry.metrics.protocol = QStringLiteral("OPC UA");
            entry.metrics.connected = connected;
            if (connected && !m_paused) {
                entry.metrics.consecutiveFailures = 0;
                entry.metrics.lastError.clear();
            }
            entry.metrics.health = classifyHealth(entry.metrics);
            if (!m_paused)
                emit updated();
        });

        connect(m_opcua, &OpcUaClient::errorOccurred, this, [this](const QString &id, const QString &message) {
            if (m_paused || message.isEmpty())
                return;
            auto &entry = ensureEntry(id);
            entry.isOpcUa = true;
            if (entry.metrics.protocol.isEmpty())
                entry.metrics.protocol = QStringLiteral("OPC UA");
            entry.metrics.lastError = message;
            entry.metrics.health = classifyHealth(entry.metrics);
            emit updated();
        });

        connect(m_opcua, &OpcUaClient::readSampled, this, [this](const OpcUaClient::ReadTelemetry &sample) {
            auto &entry = ensureEntry(sample.connectionId);
            entry.isOpcUa = true;
            recordPolledSample(sample.connectionId, QStringLiteral("OPC UA"), QString(), sample.nodeId,
                               sample.configuredPeriodMs, sample.rttMs, sample.ok, sample.error);
        });
    }

    syncLiveConnections();
}

void CommDiagnostics::registerPointSession(IPointSession *session)
{
    if (!session)
        return;
    const QString proto = session->protocolId();
    if (proto.isEmpty() || m_pointSessions.value(proto) == session)
        return;
    m_pointSessions.insert(proto, session);
    const QString label = pointSessionProtocolLabel(proto);

    connect(session, &IPointSession::statusChanged, this,
            [this, proto, label](const QString &id, bool connected, const QString &) {
                auto &entry = ensureEntry(id);
                entry.pointSessionProtocol = proto;
                entry.metrics.isPolled = true;
                if (entry.metrics.protocol.isEmpty())
                    entry.metrics.protocol = label;
                entry.metrics.connected = connected;
                if (connected && !m_paused) {
                    entry.metrics.consecutiveFailures = 0;
                    entry.metrics.lastError.clear();
                }
                entry.metrics.health = classifyHealth(entry.metrics);
                if (!m_paused)
                    emit updated();
            });

    connect(session, &IPointSession::errorOccurred, this,
            [this, proto, label](const QString &id, const QString &message) {
                if (m_paused || message.isEmpty())
                    return;
                auto &entry = ensureEntry(id);
                entry.pointSessionProtocol = proto;
                entry.metrics.isPolled = true;
                if (entry.metrics.protocol.isEmpty())
                    entry.metrics.protocol = label;
                entry.metrics.lastError = message;
                entry.metrics.health = classifyHealth(entry.metrics);
                emit updated();
            });

    connect(session, &IPointSession::readSampled, this,
            [this, proto, label](const PointReadTelemetry &sample) {
                auto &entry = ensureEntry(sample.connectionId);
                entry.pointSessionProtocol = proto;
                recordPolledSample(sample.connectionId, label, sample.endpoint, sample.blockKey,
                                   sample.configuredPeriodMs, sample.rttMs, sample.ok, sample.error);
            });

    syncLiveConnections();
}

qint64 CommDiagnostics::nowMs() const
{
    return m_clock ? m_clock() : m_steady.elapsed();
}

CommDiagnostics::ConnectionEntry &CommDiagnostics::ensureEntry(const QString &connectionId)
{
    auto it = m_entries.find(connectionId);
    if (it != m_entries.end())
        return it.value();
    ConnectionEntry entry;
    entry.metrics.connectionId = connectionId;
    m_order.append(connectionId);
    return m_entries.insert(connectionId, std::move(entry)).value();
}

void CommDiagnostics::setConfiguredCards(const QJsonArray &connectionCards, const QString &projectParser)
{
    m_entries.clear();
    m_order.clear();

    for (const QJsonValue &value : connectionCards) {
        const QJsonObject card = value.toObject();
        const QString id = card.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            continue;
        const QString type = card.value(QStringLiteral("type")).toString();
        const QJsonObject props = card.value(QStringLiteral("properties")).toObject();

        auto &entry = ensureEntry(id);
        const QString effectiveParser =
            LinkParser::effectiveType(props.value(QStringLiteral("defaultParser")).toString(), projectParser);
        const bool isModbusMaster = isModbusParser(effectiveParser) &&
                                    props.value(QStringLiteral("modbusRole")).toString() != ModbusRole::Slave;

        if (type == QLatin1String("SerialConfigCard")) {
            entry.metrics.protocol = QStringLiteral("Serial / ") + parserLabel(effectiveParser);
            const QString port = props.value(QStringLiteral("defaultPortName")).toString().trimmed();
            const QString baud = props.value(QStringLiteral("defaultBaud")).toString(QStringLiteral("115200")).trimmed();
            entry.metrics.endpoint = port.isEmpty() ? baud : (port + QStringLiteral(" @ ") + baud);
            if (isModbusMaster) {
                entry.metrics.isPolled = true;
                entry.metrics.configuredPeriodMs = std::max(0, props.value(QStringLiteral("modbusPeriod")).toInt(500));
            }
        } else if (type == QLatin1String("TcpConfigCard")) {
            entry.metrics.protocol = QStringLiteral("TCP / ") + parserLabel(effectiveParser);
            const QJsonArray targets = props.value(QStringLiteral("tcpTargets")).toArray();
            if (!targets.isEmpty()) {
                const QJsonObject first = targets.first().toObject();
                const QString host = first.value(QStringLiteral("host")).toString(QStringLiteral("127.0.0.1"));
                const quint16 port = quint16(std::clamp(first.value(QStringLiteral("port")).toInt(8080), 1, 65535));
                entry.metrics.endpoint = networkEndpoint(host, port);
                if (targets.size() > 1)
                    entry.metrics.endpoint += tr(" 等 %1 台").arg(targets.size());
            } else {
                const QString host = props.value(QStringLiteral("defaultHost")).toString(QStringLiteral("127.0.0.1"));
                const quint16 port =
                    quint16(std::clamp(props.value(QStringLiteral("defaultPort")).toInt(8080), 1, 65535));
                entry.metrics.endpoint = networkEndpoint(host, port);
            }
            if (isModbusMaster) {
                entry.metrics.isPolled = true;
                entry.metrics.configuredPeriodMs = std::max(0, props.value(QStringLiteral("modbusPeriod")).toInt(500));
            }
        } else if (type == QLatin1String("UdpConfigCard")) {
            entry.metrics.protocol = QStringLiteral("UDP / ") + parserLabel(effectiveParser);
            const QString host = props.value(QStringLiteral("defaultHost")).toString(QStringLiteral("127.0.0.1"));
            const quint16 port = quint16(std::clamp(props.value(QStringLiteral("defaultPort")).toInt(8080), 1, 65535));
            entry.metrics.endpoint = host.isEmpty()
                                         ? QStringLiteral(":%1").arg(props.value(QStringLiteral("defaultLocalPort")).toInt(0))
                                         : networkEndpoint(host, port);
            if (isModbusMaster) {
                entry.metrics.isPolled = true;
                entry.metrics.configuredPeriodMs = std::max(0, props.value(QStringLiteral("modbusPeriod")).toInt(500));
            }
        } else if (type == QLatin1String("MqttConfigCard")) {
            entry.metrics.protocol = QStringLiteral("MQTT / ") + parserLabel(effectiveParser);
            const QString host = props.value(QStringLiteral("defaultHost")).toString(QStringLiteral("127.0.0.1"));
            const quint16 port = quint16(std::clamp(props.value(QStringLiteral("defaultPort")).toInt(1883), 1, 65535));
            entry.metrics.endpoint = networkEndpoint(host, port);
            if (isModbusMaster) {
                entry.metrics.isPolled = true;
                entry.metrics.configuredPeriodMs = std::max(0, props.value(QStringLiteral("modbusPeriod")).toInt(500));
            }
        } else if (type == QLatin1String("CanConfigCard")) {
            const bool fd = props.value(QStringLiteral("canFd")).toBool(false);
            entry.metrics.protocol = fd ? QStringLiteral("CAN FD") : QStringLiteral("CAN");
            const QString adapter = props.value(QStringLiteral("defaultAdapter")).toString(QStringLiteral("PCAN"));
            const QString bitrate = props.value(QStringLiteral("defaultBitrate")).toString(QStringLiteral("500k"));
            entry.metrics.endpoint = adapter + QStringLiteral(" · ") + bitrate;
        } else if (type == QLatin1String("S7ConfigCard")) {
            entry.isS7 = true;
            entry.metrics.protocol = QStringLiteral("S7");
            entry.metrics.isPolled = true;
            entry.metrics.configuredPeriodMs = std::max(0, props.value(QStringLiteral("period")).toInt(500));
            const QString host = props.value(QStringLiteral("host")).toString(QStringLiteral("127.0.0.1"));
            const quint16 port = quint16(std::clamp(props.value(QStringLiteral("port")).toInt(102), 1, 65535));
            const int rack = props.value(QStringLiteral("rack")).toInt(0);
            const int slot = props.value(QStringLiteral("slot")).toInt(1);
            entry.metrics.endpoint = QStringLiteral("%1 (R%2/S%3)").arg(networkEndpoint(host, port)).arg(rack).arg(slot);
        } else if (type == QLatin1String("OpcUaConfigCard")) {
            entry.isOpcUa = true;
            entry.metrics.protocol = QStringLiteral("OPC UA");
            entry.metrics.configuredPeriodMs =
                std::max(0, props.value(QStringLiteral("publishingIntervalMs")).toInt(250));
            entry.metrics.endpoint =
                props.value(QStringLiteral("endpointUrl")).toString(QStringLiteral("opc.tcp://127.0.0.1:4840"));
        } else if (type == QLatin1String("McConfigCard")) {
            entry.pointSessionProtocol = QStringLiteral("mc");
            entry.metrics.protocol = QStringLiteral("MC 3E");
            entry.metrics.isPolled = true;
            entry.metrics.configuredPeriodMs = std::max(0, props.value(QStringLiteral("periodMs")).toInt(250));
            const QString host = props.value(QStringLiteral("host")).toString(QStringLiteral("127.0.0.1"));
            const quint16 port = quint16(std::clamp(props.value(QStringLiteral("port")).toInt(5000), 1, 65535));
            const QString frame = props.value(QStringLiteral("frameType")).toString(QStringLiteral("3E Binary"));
            entry.metrics.endpoint = QStringLiteral("%1 (%2)").arg(networkEndpoint(host, port), frame);
        } else if (type == QLatin1String("AdsConfigCard")) {
            entry.pointSessionProtocol = QStringLiteral("ads");
            entry.metrics.protocol = QStringLiteral("ADS");
            entry.metrics.isPolled = true;
            entry.metrics.configuredPeriodMs = std::max(0, props.value(QStringLiteral("periodMs")).toInt(250));
            const QString host = props.value(QStringLiteral("host")).toString(QStringLiteral("127.0.0.1"));
            const quint16 port = quint16(std::clamp(props.value(QStringLiteral("port")).toInt(48898), 1, 65535));
            const int amsPort = std::clamp(props.value(QStringLiteral("amsPort")).toInt(851), 1, 65535);
            entry.metrics.endpoint = QStringLiteral("%1 (AMS :%2)").arg(networkEndpoint(host, port)).arg(amsPort);
        } else if (type == QLatin1String("ScpiConfigCard")) {
            entry.pointSessionProtocol = QStringLiteral("scpi");
            entry.metrics.protocol = QStringLiteral("SCPI");
            entry.metrics.isPolled = true;
            entry.metrics.configuredPeriodMs = std::max(0, props.value(QStringLiteral("periodMs")).toInt(500));
            const QString transport = props.value(QStringLiteral("transport")).toString(QStringLiteral("TCP Raw"));
            if (transport == QLatin1String("Serial")) {
                const QString portName = props.value(QStringLiteral("portName")).toString().trimmed();
                const int baud = props.value(QStringLiteral("baudRate")).toInt(115200);
                entry.metrics.endpoint =
                    portName.isEmpty() ? QString::number(baud) : (portName + QStringLiteral(" @ ") + QString::number(baud));
            } else {
                const QString host = props.value(QStringLiteral("host")).toString(QStringLiteral("127.0.0.1"));
                const quint16 port = quint16(std::clamp(props.value(QStringLiteral("port")).toInt(5025), 1, 65535));
                entry.metrics.endpoint = networkEndpoint(host, port);
            }
        } else if (type == QLatin1String("PluginConfigCard")) {
            entry.pointSessionProtocol = QStringLiteral("plugin");
            entry.metrics.protocol = QStringLiteral("Plugin");
            entry.metrics.isPolled = true;
            entry.metrics.configuredPeriodMs = std::max(0, props.value(QStringLiteral("periodMs")).toInt(250));
            const QString pluginId = props.value(QStringLiteral("pluginId")).toString().trimmed();
            const QString ep = props.value(QStringLiteral("endpoint")).toString().trimmed();
            entry.metrics.endpoint = ep.isEmpty() ? pluginId : (pluginId + QStringLiteral(" · ") + ep);
        } else {
            entry.metrics.protocol = type;
        }
        entry.metrics.health = classifyHealth(entry.metrics);
    }

    m_lastRateTickMs = nowMs();
    syncLiveConnections();
    emit updated();
}

void CommDiagnostics::syncLiveConnections()
{
    QSet<QString> connectedHubIds;
    if (m_hub) {
        for (Link *link : m_hub->connectedLinks()) {
            if (!link)
                continue;
            const QString id = link->connectionId();
            connectedHubIds.insert(id);
            auto &entry = ensureEntry(id);
            entry.fromHubLink = true;
            entry.metrics.connected = true;
            const QString desc = link->description();
            if (!desc.isEmpty())
                entry.metrics.endpoint = desc;
            if (entry.metrics.protocol.isEmpty())
                entry.metrics.protocol = linkProtocolLabel(link);
            if (link->parsesModbus())
                entry.metrics.isPolled = true;
            entry.metrics.health = classifyHealth(entry.metrics);
        }
    }

    for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
        auto &entry = it.value();
        if (entry.isS7 && m_s7) {
            if (m_s7->connected(it.key()))
                entry.metrics.connected = true;
        } else if (entry.isOpcUa && m_opcua) {
            if (m_opcua->connected(it.key()))
                entry.metrics.connected = true;
        } else if (!entry.pointSessionProtocol.isEmpty()) {
            if (auto *session = m_pointSessions.value(entry.pointSessionProtocol).data();
                session && session->connected(it.key()))
                entry.metrics.connected = true;
        } else if (entry.fromHubLink && !connectedHubIds.contains(it.key())) {
            entry.metrics.connected = false;
            entry.metrics.rxFramesPerSec = 0.0;
            entry.metrics.txFramesPerSec = 0.0;
            entry.metrics.rxBytesPerSec = 0.0;
            entry.metrics.txBytesPerSec = 0.0;
        }
        entry.metrics.health = classifyHealth(entry.metrics);
    }
}

void CommDiagnostics::recordPolledSample(const QString &connectionId, const QString &defaultProtocol,
                                         const QString &endpoint, const QString &blockKey, int configuredPeriodMs,
                                         qint64 rttMs, bool ok, const QString &error)
{
    if (m_paused)
        return;

    auto &entry = ensureEntry(connectionId);
    if (!entry.isOpcUa || configuredPeriodMs > 0)
        entry.metrics.isPolled = true;
    if (ok)
        entry.metrics.connected = true;
    if (entry.metrics.protocol.isEmpty())
        entry.metrics.protocol = defaultProtocol;
    if (entry.metrics.endpoint.isEmpty() && !endpoint.isEmpty())
        entry.metrics.endpoint = endpoint;

    const qint64 now = nowMs();
    const bool hasRtt = rttMs >= 0;
    const qint64 rtt = hasRtt ? rttMs : 0;

    auto blockIt = entry.blocks.find(blockKey);
    if (blockIt == entry.blocks.end()) {
        BlockEntry fresh;
        fresh.metrics.key = blockKey;
        fresh.metrics.configuredPeriodMs = std::max(0, configuredPeriodMs);
        entry.blockOrder.append(blockKey);
        blockIt = entry.blocks.insert(blockKey, std::move(fresh));
    }
    auto &blk = blockIt.value();
    if (configuredPeriodMs > 0)
        blk.metrics.configuredPeriodMs = configuredPeriodMs;
    if (!entry.isOpcUa || configuredPeriodMs > 0) {
        if (blk.lastSampleAtMs >= 0) {
            const double dt = double(std::max<qint64>(0, now - blk.lastSampleAtMs));
            if (blk.actualPeriodSamples == 0)
                blk.metrics.actualPeriodMs = dt;
            else
                blk.metrics.actualPeriodMs = kPeriodEmaAlpha * dt + (1.0 - kPeriodEmaAlpha) * blk.metrics.actualPeriodMs;
            ++blk.actualPeriodSamples;
        }
        blk.lastSampleAtMs = now;
    }
    ++blk.metrics.requests;
    if (hasRtt) {
        blk.rttSumMs += double(rtt);
        ++blk.rttSamples;
        blk.metrics.avgRttMs = blk.rttSumMs / double(blk.rttSamples);
        blk.metrics.maxRttMs = std::max(blk.metrics.maxRttMs, rtt);
    }
    if (ok) {
        blk.metrics.consecutiveFailures = 0;
    } else {
        ++blk.metrics.failures;
        ++blk.metrics.consecutiveFailures;
        if (!error.isEmpty())
            blk.metrics.lastError = error;
    }

    ++entry.metrics.totalRequests;
    if (hasRtt) {
        entry.rttSumMs += double(rtt);
        ++entry.rttSamples;
        entry.metrics.avgRttMs = entry.rttSumMs / double(entry.rttSamples);
        entry.metrics.maxRttMs = std::max(entry.metrics.maxRttMs, rtt);
    }
    if (ok) {
        entry.metrics.consecutiveFailures = 0;
    } else {
        ++entry.metrics.failedRequests;
        ++entry.metrics.consecutiveFailures;
        if (!error.isEmpty())
            entry.metrics.lastError = error;
    }
    entry.metrics.errorRatePct = 100.0 * double(entry.metrics.failedRequests) / double(entry.metrics.totalRequests);

    // Pick the bottleneck block (highest actual/configured ratio) so multi-period connections
    // neither falsely alert on a slower-configured block nor hide a congested fast block.
    bool hasRatio = false;
    double worstRatio = -1.0;
    int worstConfigured = 0;
    double worstActual = 0.0;
    double maxActualOnly = 0.0;
    int minConfigured = 0;
    for (const QString &key : std::as_const(entry.blockOrder)) {
        const auto &b = entry.blocks.value(key);
        if (b.metrics.configuredPeriodMs > 0) {
            minConfigured = minConfigured == 0 ? b.metrics.configuredPeriodMs
                                               : std::min(minConfigured, b.metrics.configuredPeriodMs);
        }
        if (b.actualPeriodSamples > 0) {
            maxActualOnly = std::max(maxActualOnly, b.metrics.actualPeriodMs);
            if (b.metrics.configuredPeriodMs > 0) {
                const double ratio = b.metrics.actualPeriodMs / double(b.metrics.configuredPeriodMs);
                if (!hasRatio || ratio > worstRatio) {
                    hasRatio = true;
                    worstRatio = ratio;
                    worstConfigured = b.metrics.configuredPeriodMs;
                    worstActual = b.metrics.actualPeriodMs;
                }
            }
        }
    }
    if (hasRatio) {
        entry.metrics.configuredPeriodMs = worstConfigured;
        entry.metrics.actualPeriodMs = worstActual;
    } else {
        if (minConfigured > 0)
            entry.metrics.configuredPeriodMs = minConfigured;
        if (maxActualOnly > 0.0)
            entry.metrics.actualPeriodMs = maxActualOnly;
    }

    entry.metrics.health = classifyHealth(entry.metrics);
    emit updated();
}

void CommDiagnostics::reset()
{
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
        auto &entry = it.value();
        entry.metrics.actualPeriodMs = 0.0;
        entry.metrics.avgRttMs = 0.0;
        entry.metrics.maxRttMs = 0;
        entry.metrics.totalRequests = 0;
        entry.metrics.failedRequests = 0;
        entry.metrics.consecutiveFailures = 0;
        entry.metrics.errorRatePct = 0.0;
        entry.metrics.rxFramesPerSec = 0.0;
        entry.metrics.txFramesPerSec = 0.0;
        entry.metrics.rxBytesPerSec = 0.0;
        entry.metrics.txBytesPerSec = 0.0;
        entry.metrics.rxTotalFrames = 0;
        entry.metrics.txTotalFrames = 0;
        entry.metrics.rxTotalBytes = 0;
        entry.metrics.txTotalBytes = 0;
        entry.metrics.rejectedFrames = 0;
        entry.metrics.lastInterPacketMs = -1;
        entry.metrics.lastError.clear();
        entry.metrics.blocks.clear();
        entry.rttSumMs = 0.0;
        entry.rttSamples = 0;
        entry.lastRxAtMs = -1;
        entry.bucketRxFrames = 0;
        entry.bucketTxFrames = 0;
        entry.bucketRxBytes = 0;
        entry.bucketTxBytes = 0;
        entry.blocks.clear();
        entry.blockOrder.clear();
        entry.metrics.health = classifyHealth(entry.metrics);
    }
    m_jitterSamples.clear();
    m_lastRateTickMs = nowMs();
    if (m_jitterEnabled)
        m_jitterElapsed.restart();
    syncLiveConnections();
    emit updated();
}

void CommDiagnostics::setPaused(bool paused)
{
    if (m_paused == paused)
        return;
    m_paused = paused;
    if (!m_paused) {
        m_lastRateTickMs = nowMs();
        for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
            it->lastRxAtMs = -1;
            it->bucketRxFrames = 0;
            it->bucketTxFrames = 0;
            it->bucketRxBytes = 0;
            it->bucketTxBytes = 0;
            for (auto bit = it->blocks.begin(); bit != it->blocks.end(); ++bit)
                bit->lastSampleAtMs = -1;
        }
        if (m_jitterEnabled)
            m_jitterElapsed.restart();
        syncLiveConnections();
        emit updated();
    }
}

void CommDiagnostics::setUiJitterSamplingEnabled(bool enabled)
{
    if (m_jitterEnabled == enabled)
        return;
    m_jitterEnabled = enabled;
    if (enabled) {
        m_jitterElapsed.start();
        m_jitterTimer->start(kJitterIntervalMs);
    } else {
        m_jitterTimer->stop();
        m_jitterElapsed.invalidate();
    }
}

bool CommDiagnostics::isUiJitterSamplingEnabled() const
{
    return m_jitterEnabled;
}

void CommDiagnostics::recordJitterSample(double jitterMs)
{
    const double clamped = std::max(0.0, jitterMs);
    if (m_jitterSamples.size() >= kMaxJitterSamples)
        m_jitterSamples.pop_front();
    m_jitterSamples.push_back(clamped);
    emit updated();
}

void CommDiagnostics::recordUiJitterSampleForTest(double jitterMs)
{
    recordJitterSample(jitterMs);
}

void CommDiagnostics::setClock(std::function<qint64()> clock)
{
    m_clock = std::move(clock);
    m_lastRateTickMs = nowMs();
}

void CommDiagnostics::tickRates()
{
    if (m_paused)
        return;
    const qint64 now = nowMs();
    const qint64 elapsedMs = now - m_lastRateTickMs;
    const double elapsedSec = elapsedMs > 0 ? double(elapsedMs) / 1000.0 : 1.0;
    m_lastRateTickMs = now;

    bool changed = false;
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
        auto &entry = it.value();
        const double rxFps = double(entry.bucketRxFrames) / elapsedSec;
        const double txFps = double(entry.bucketTxFrames) / elapsedSec;
        const double rxBps = double(entry.bucketRxBytes) / elapsedSec;
        const double txBps = double(entry.bucketTxBytes) / elapsedSec;
        if (entry.metrics.rxFramesPerSec != rxFps || entry.metrics.txFramesPerSec != txFps ||
            entry.metrics.rxBytesPerSec != rxBps || entry.metrics.txBytesPerSec != txBps) {
            changed = true;
        }
        entry.metrics.rxFramesPerSec = rxFps;
        entry.metrics.txFramesPerSec = txFps;
        entry.metrics.rxBytesPerSec = rxBps;
        entry.metrics.txBytesPerSec = txBps;
        entry.bucketRxFrames = 0;
        entry.bucketTxFrames = 0;
        entry.bucketRxBytes = 0;
        entry.bucketTxBytes = 0;
    }
    if (changed)
        emit updated();
}

CommDiagnostics::Health CommDiagnostics::classifyHealth(const ConnectionMetrics &metrics)
{
    if (!metrics.connected)
        return Health::Disconnected;
    if (metrics.consecutiveFailures >= 3 || metrics.errorRatePct >= 10.0)
        return Health::Degraded;
    if ((metrics.isPolled && metrics.configuredPeriodMs > 0 &&
         metrics.actualPeriodMs > double(metrics.configuredPeriodMs) * 1.35 &&
         metrics.actualPeriodMs - double(metrics.configuredPeriodMs) > 15.0) ||
        metrics.errorRatePct > 0.0 || metrics.rejectedFrames > 0) {
        return Health::Slow;
    }
    return Health::Healthy;
}

QList<CommDiagnostics::ConnectionMetrics> CommDiagnostics::snapshot() const
{
    QList<ConnectionMetrics> out;
    out.reserve(m_order.size());
    for (const QString &id : m_order) {
        const auto it = m_entries.constFind(id);
        if (it == m_entries.cend())
            continue;
        ConnectionMetrics copy = it.value().metrics;
        copy.blocks.clear();
        copy.blocks.reserve(it.value().blockOrder.size());
        for (const QString &blockKey : it.value().blockOrder) {
            const auto blkIt = it.value().blocks.constFind(blockKey);
            if (blkIt != it.value().blocks.cend())
                copy.blocks.append(blkIt.value().metrics);
        }
        out.append(std::move(copy));
    }
    return out;
}

CommDiagnostics::UiJitterMetrics CommDiagnostics::uiJitter() const
{
    UiJitterMetrics out;
    if (m_jitterSamples.empty())
        return out;
    std::vector<double> sorted(m_jitterSamples.begin(), m_jitterSamples.end());
    std::sort(sorted.begin(), sorted.end());
    const auto percentile = [&sorted](double p) {
        if (sorted.size() == 1)
            return sorted.front();
        const double pos = p * double(sorted.size() - 1);
        const auto lo = size_t(std::floor(pos));
        const auto hi = std::min(sorted.size() - 1, lo + 1);
        const double frac = pos - double(lo);
        return sorted[lo] + (sorted[hi] - sorted[lo]) * frac;
    };
    out.p50Ms = percentile(0.50);
    out.p95Ms = percentile(0.95);
    out.maxMs = sorted.back();
    out.sampleCount = int(sorted.size());
    return out;
}

QString CommDiagnostics::exportCsvText() const
{
    const auto connections = snapshot();
    const auto jitter = uiJitter();
    QStringList lines;

    lines.append(csvRow({tr("连接"), tr("协议"), tr("目标"), tr("状态"), tr("设定周期(ms)"), tr("实际周期(ms)"),
                         tr("平均响应(ms)"), tr("最大响应(ms)"), tr("总请求"), tr("失败数"), tr("错误率(%)"),
                         tr("连续失败"), tr("接收帧/s"), tr("发送帧/s"), tr("接收字节/s"), tr("发送字节/s"),
                         tr("总接收帧"), tr("总发送帧"), tr("总接收字节"), tr("总发送字节"), tr("拒收帧"),
                         tr("包间隔(ms)"), tr("最近错误")}));

    for (const auto &conn : connections) {
        const QString name = conn.connectionId.isEmpty() ? tr("默认连接") : conn.connectionId;
        lines.append(csvRow({
            name,
            conn.protocol,
            conn.endpoint,
            healthLabel(conn.health),
            conn.configuredPeriodMs > 0 ? QString::number(conn.configuredPeriodMs) : QString(),
            conn.actualPeriodMs > 0.0 ? formatDecimal(conn.actualPeriodMs) : QString(),
            conn.totalRequests > 0 ? formatDecimal(conn.avgRttMs) : QString(),
            conn.totalRequests > 0 ? QString::number(conn.maxRttMs) : QString(),
            QString::number(conn.totalRequests),
            QString::number(conn.failedRequests),
            formatDecimal(conn.errorRatePct),
            QString::number(conn.consecutiveFailures),
            formatDecimal(conn.rxFramesPerSec),
            formatDecimal(conn.txFramesPerSec),
            formatDecimal(conn.rxBytesPerSec),
            formatDecimal(conn.txBytesPerSec),
            QString::number(conn.rxTotalFrames),
            QString::number(conn.txTotalFrames),
            QString::number(conn.rxTotalBytes),
            QString::number(conn.txTotalBytes),
            QString::number(conn.rejectedFrames),
            conn.lastInterPacketMs >= 0 ? QString::number(conn.lastInterPacketMs) : QString(),
            conn.lastError,
        }));
    }

    lines.append(QString());
    lines.append(csvRow({tr("连接"), tr("轮询块/地址"), tr("设定周期(ms)"), tr("实际周期(ms)"), tr("平均响应(ms)"),
                         tr("最大响应(ms)"), tr("请求数"), tr("失败数"), tr("连续失败"), tr("最近错误")}));
    for (const auto &conn : connections) {
        const QString name = conn.connectionId.isEmpty() ? tr("默认连接") : conn.connectionId;
        for (const auto &blk : conn.blocks) {
            lines.append(csvRow({
                name,
                blk.key,
                blk.configuredPeriodMs > 0 ? QString::number(blk.configuredPeriodMs) : QString(),
                blk.actualPeriodMs > 0.0 ? formatDecimal(blk.actualPeriodMs) : QString(),
                blk.requests > 0 ? formatDecimal(blk.avgRttMs) : QString(),
                blk.requests > 0 ? QString::number(blk.maxRttMs) : QString(),
                QString::number(blk.requests),
                QString::number(blk.failures),
                QString::number(blk.consecutiveFailures),
                blk.lastError,
            }));
        }
    }

    lines.append(QString());
    lines.append(csvRow({tr("界面主线程抖动"), tr("P50(ms)"), tr("P95(ms)"), tr("最大(ms)"), tr("样本数")}));
    lines.append(csvRow({
        tr("UI 抖动"),
        formatDecimal(jitter.p50Ms),
        formatDecimal(jitter.p95Ms),
        formatDecimal(jitter.maxMs),
        QString::number(jitter.sampleCount),
    }));

    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

bool CommDiagnostics::saveCsv(const QString &path, QString *error) const
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    const QByteArray bom("\xEF\xBB\xBF", 3);
    const QByteArray payload = exportCsvText().toUtf8();
    if (file.write(bom) != bom.size() || file.write(payload) != payload.size()) {
        if (error)
            *error = file.errorString();
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

} // namespace fhmi
