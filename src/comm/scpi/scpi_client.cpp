#include "comm/scpi/scpi_client.h"

#include "core/data_source.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QQueue>
#include <QtCore/QTimer>
#include <QtNetwork/QTcpSocket>
#include <QtSerialPort/QSerialPort>

#include <algorithm>
#include <limits>
#include <map>

namespace fhmi {

namespace {

std::optional<Scpi::Point> scpiPointFromNeed(const PointNeed &need)
{
    QJsonObject obj = need.extra;
    if (!obj.contains(QStringLiteral("command")) && !need.address.isEmpty())
        obj.insert(QStringLiteral("command"), need.address);
    if (!obj.contains(QStringLiteral("dataType")) && !need.dataType.isEmpty())
        obj.insert(QStringLiteral("dataType"), need.dataType);
    if ((!obj.contains(QStringLiteral("periodMs")) || obj.value(QStringLiteral("periodMs")).toInt(0) <= 0) &&
        need.periodMs > 0)
        obj.insert(QStringLiteral("periodMs"), need.periodMs);
    return Scpi::point(obj);
}

bool containsControlChars(QStringView text)
{
    for (QChar ch : text) {
        const char16_t u = ch.unicode();
        if (u < 0x20 || u == 0x7F)
            return true;
    }
    return false;
}

bool isSystErrZero(const QString &responseText)
{
    const QString trimmed = responseText.trimmed();
    if (trimmed.isEmpty())
        return false;
    const qsizetype comma = trimmed.indexOf(QLatin1Char(','));
    const QString codePart = (comma >= 0 ? trimmed.left(comma) : trimmed).trimmed();
    bool ok = false;
    const int code = codePart.toInt(&ok);
    return ok && code == 0;
}

bool configureSerialPort(QSerialPort *port, const Scpi::Config &cfg, QString *error)
{
    if (cfg.portName.trimmed().isEmpty()) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "请选择 SCPI 串口");
        return false;
    }
    port->setPortName(cfg.portName.trimmed());
    port->setBaudRate(cfg.baudRate);
    switch (cfg.dataBits) {
    case 5: port->setDataBits(QSerialPort::Data5); break;
    case 6: port->setDataBits(QSerialPort::Data6); break;
    case 7: port->setDataBits(QSerialPort::Data7); break;
    default: port->setDataBits(QSerialPort::Data8); break;
    }
    if (cfg.parity == QLatin1String("Even"))
        port->setParity(QSerialPort::EvenParity);
    else if (cfg.parity == QLatin1String("Odd"))
        port->setParity(QSerialPort::OddParity);
    else if (cfg.parity == QLatin1String("Mark"))
        port->setParity(QSerialPort::MarkParity);
    else if (cfg.parity == QLatin1String("Space"))
        port->setParity(QSerialPort::SpaceParity);
    else
        port->setParity(QSerialPort::NoParity);

    if (cfg.stopBits == QLatin1String("1.5"))
        port->setStopBits(QSerialPort::OneAndHalfStop);
    else if (cfg.stopBits == QLatin1String("2"))
        port->setStopBits(QSerialPort::TwoStop);
    else
        port->setStopBits(QSerialPort::OneStop);

    if (cfg.flowControl == QLatin1String("RTS/CTS"))
        port->setFlowControl(QSerialPort::HardwareControl);
    else if (cfg.flowControl == QLatin1String("XON/XOFF"))
        port->setFlowControl(QSerialPort::SoftwareControl);
    else
        port->setFlowControl(QSerialPort::NoFlowControl);

    if (!port->open(QIODevice::ReadWrite)) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "无法打开 SCPI 串口 %1：%2")
                         .arg(cfg.portName, port->errorString());
        return false;
    }
    if (cfg.flowControl == QLatin1String("DTR/DSR"))
        port->setDataTerminalReady(true);
    return true;
}

} // namespace

struct ScpiClient::Impl
{
    enum class InFlightKind
    {
        None,
        IdnQuery,
        PollPoint,
        WriteSystErr,
        WriteDrain,
        SerialResync,
    };

    struct PendingWrite
    {
        PointWriteCommand command;
        QString formattedCommand;
        quint64 sessionGen = 0;
    };

    struct PointSchedule
    {
        Scpi::Point point;
        qint64 nextDueMs = 0;
    };

    struct InFlight
    {
        InFlightKind kind = InFlightKind::None;
        qint64 sentAtMs = 0;
        Scpi::Point point;
        int configuredPeriodMs = 0;
        PendingWrite write;
        bool fromIdnTimeout = false;
    };

    struct Session
    {
        QString id;
        Scpi::Config config;
        QPointer<QTcpSocket> tcp;
        QPointer<QSerialPort> serial;
        QPointer<QIODevice> testSerialDevice;
        QPointer<QTimer> pollTimer;
        QPointer<QTimer> timeoutTimer;
        QPointer<QTimer> resyncTimer;
        QPointer<QTimer> reconnectTimer;
        QByteArray rxBuffer;
        QString identity;
        QList<Scpi::Point> points;
        QList<PointSchedule> schedule;
        QQueue<PendingWrite> writeQueue;
        InFlight inFlight;
        int resyncQuietMs = 0;
        quint64 sessionGen = 0;
        bool wantOpen = false;
        bool connected = false;
        bool idnPending = false;
        bool skipIdnOnNextConnect = false;
        bool pointsInitialized = false;

        bool isSerial() const { return config.transport == Scpi::TransportSerial; }
        QIODevice *device() const
        {
            if (isSerial())
                return testSerialDevice ? testSerialDevice.data() : static_cast<QIODevice *>(serial.data());
            return tcp.data();
        }
        QString endpoint() const
        {
            if (isSerial())
                return config.portName.isEmpty()
                           ? QString::number(config.baudRate)
                           : (config.portName + QStringLiteral(" @ ") + QString::number(config.baudRate));
            return networkEndpoint(config.host, quint16(config.port));
        }
    };

    explicit Impl(ScpiClient *owner) : q(owner) { clock.start(); }

    bool isLiveSession(const std::shared_ptr<Session> &s) const
    {
        if (!s)
            return false;
        const auto it = sessions.find(s->id);
        return it != sessions.end() && it->second == s;
    }

    void rebuildSchedule(const std::shared_ptr<Session> &s)
    {
        s->schedule.clear();
        for (const Scpi::Point &pt : std::as_const(s->points)) {
            if (!pt.isReadable())
                continue;
            s->schedule.append(PointSchedule{pt, 0});
        }
    }

    void applyNeedsToSession(const std::shared_ptr<Session> &s)
    {
        QList<Scpi::Point> next;
        QHash<QString, qsizetype> indexByKey;
        const int defaultPeriodMs = std::max(10, s->config.periodMs);
        auto effectivePeriod = [defaultPeriodMs](int periodMs) {
            return periodMs > 0 ? periodMs : defaultPeriodMs;
        };
        for (const PointNeed &need : std::as_const(allNeeds)) {
            if (need.sourceCardId != s->id)
                continue;
            if (!need.protocolId.isEmpty() && need.protocolId != QLatin1String("scpi"))
                continue;
            const auto pt = scpiPointFromNeed(need);
            if (!pt || !pt->isReadable())
                continue;
            const QString dedupKey = pt->sampleAddress() + QLatin1Char('|') + pt->dataType;
            const auto it = indexByKey.constFind(dedupKey);
            if (it != indexByKey.constEnd()) {
                Scpi::Point &existing = next[*it];
                const int existingEff = effectivePeriod(existing.periodMs);
                const int incomingEff = effectivePeriod(pt->periodMs);
                if (incomingEff < existingEff)
                    existing.periodMs = incomingEff;
                continue;
            }
            indexByKey.insert(dedupKey, next.size());
            next.append(*pt);
        }
        if (s->pointsInitialized && s->points == next)
            return;
        s->pointsInitialized = true;
        s->points = std::move(next);
        rebuildSchedule(s);
        if (s->connected && s->inFlight.kind == InFlightKind::None)
            schedulePump(s, 0);
    }

    void schedulePump(const std::shared_ptr<Session> &s, int delayMs)
    {
        if (!isLiveSession(s) || !s->pollTimer || !s->connected)
            return;
        s->pollTimer->start(std::max(0, delayMs));
    }

    void emitAllDisconnectedSamples(const std::shared_ptr<Session> &s)
    {
        if (s->points.isEmpty())
            return;
        const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
        QList<PointSample> batch;
        batch.reserve(s->points.size());
        for (const Scpi::Point &pt : std::as_const(s->points)) {
            batch.append(PointSample{QStringLiteral("scpi"), s->id, pt.sampleAddress(), pt.dataType, {},
                                     QStringLiteral("disconnected"), QString(), nowUtc, s->sessionGen});
        }
        emit q->samplesReceived(batch);
    }

    void failPendingWrites(const std::shared_ptr<Session> &s, const QString &reason)
    {
        if (s->inFlight.kind == InFlightKind::WriteSystErr || s->inFlight.kind == InFlightKind::WriteDrain) {
            const PendingWrite pw = s->inFlight.write;
            s->inFlight = {};
            emit q->writeFinished(s->id, pw.sessionGen, false, reason);
        }
        while (!s->writeQueue.isEmpty()) {
            const PendingWrite pw = s->writeQueue.dequeue();
            emit q->writeFinished(s->id, pw.sessionGen, false, reason);
        }
    }

    void resetTransport(const std::shared_ptr<Session> &s)
    {
        if (s->pollTimer)
            s->pollTimer->stop();
        if (s->timeoutTimer)
            s->timeoutTimer->stop();
        if (s->resyncTimer)
            s->resyncTimer->stop();
        s->resyncQuietMs = 0;
        s->rxBuffer.clear();
        if (s->tcp) {
            s->tcp->disconnect(q);
            s->tcp->abort();
            s->tcp->deleteLater();
            s->tcp.clear();
        }
        if (s->serial) {
            s->serial->disconnect(q);
            if (s->serial->isOpen())
                s->serial->close();
            s->serial->deleteLater();
            s->serial.clear();
        }
        if (s->testSerialDevice) {
            s->testSerialDevice->disconnect(q);
            if (s->testSerialDevice->isOpen())
                s->testSerialDevice->close();
            s->testSerialDevice->deleteLater();
            s->testSerialDevice.clear();
        }
    }

    void handleTransportLost(const std::shared_ptr<Session> &s, const QString &reason, bool isError)
    {
        if (!s)
            return;
        const bool wasConnected = s->connected;
        s->connected = false;
        s->idnPending = false;
        if (!s->identity.isEmpty()) {
            s->identity.clear();
            emit q->identityChanged(s->id, QString());
        }
        if (s->pollTimer)
            s->pollTimer->stop();
        if (s->timeoutTimer)
            s->timeoutTimer->stop();
        if (s->resyncTimer)
            s->resyncTimer->stop();
        s->resyncQuietMs = 0;

        if (s->inFlight.kind == InFlightKind::PollPoint) {
            const qint64 rtt = std::max<qint64>(0, clock.elapsed() - s->inFlight.sentAtMs);
            const QString cmd = s->inFlight.point.command;
            const int periodMs = s->inFlight.configuredPeriodMs;
            s->inFlight = {};
            emit q->readSampled(PointReadTelemetry{QStringLiteral("scpi"), s->id, s->endpoint(), cmd, periodMs, rtt,
                                                   false, reason});
        }

        failPendingWrites(s, reason);
        s->inFlight = {};
        resetTransport(s);
        if (wasConnected && isLiveSession(s))
            emitAllDisconnectedSamples(s);

        if (!isLiveSession(s))
            return;
        emit q->statusChanged(s->id, false, reason);
        if (!isLiveSession(s))
            return;
        emit q->logMessage(s->id + QStringLiteral(": ") + reason);
        if (isError && isLiveSession(s))
            emit q->errorOccurred(s->id, reason);

        if (isLiveSession(s) && s->wantOpen && s->config.autoReconnect && !isolated && s->reconnectTimer) {
            s->reconnectTimer->start(std::clamp(s->config.reconnectIntervalMs, 200, 60000));
        }
    }

    void onConnectedCommon(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s))
            return;
        if (s->timeoutTimer)
            s->timeoutTimer->stop();
        if (s->resyncTimer)
            s->resyncTimer->stop();
        s->resyncQuietMs = 0;
        s->connected = true;
        s->sessionGen = ++nextSessionGen;
        s->rxBuffer.clear();
        s->inFlight = {};
        s->idnPending = s->config.queryIdnOnConnect && !s->skipIdnOnNextConnect;
        s->skipIdnOnNextConnect = false;
        for (PointSchedule &sched : s->schedule)
            sched.nextDueMs = 0;
        const QString msg = tr("SCPI 已连接 (%1)").arg(s->endpoint());
        emit q->statusChanged(s->id, true, msg);
        if (!isLiveSession(s) || !s->connected)
            return;
        emit q->logMessage(s->id + QStringLiteral(": ") + msg);
        schedulePump(s, 0);
    }

    void startConnect(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || isolated || !s->wantOpen)
            return;
        if (s->reconnectTimer)
            s->reconnectTimer->stop();
        resetTransport(s);
        s->connected = false;
        const QString id = s->id;

        if (s->isSerial()) {
            if (serialDeviceFactoryForTest) {
                QString err;
                QIODevice *dev = serialDeviceFactoryForTest(s->config, q, &err);
                if (!dev || !dev->isOpen()) {
                    if (dev)
                        dev->deleteLater();
                    handleTransportLost(
                        s,
                        err.isEmpty() ? tr("无法打开 SCPI 串口 %1：%2").arg(s->config.portName, QString()) : err,
                        true);
                    return;
                }
                s->testSerialDevice = dev;
                QObject::connect(dev, &QIODevice::readyRead, q, [this, id, dev]() {
                    auto it = sessions.find(id);
                    if (it == sessions.end() || it->second->testSerialDevice != dev)
                        return;
                    const std::shared_ptr<Session> sess = it->second;
                    onReadyRead(sess);
                });
                QObject::connect(dev, &QIODevice::bytesWritten, q, [this, id, dev](qint64) {
                    auto it = sessions.find(id);
                    if (it == sessions.end() || it->second->testSerialDevice != dev)
                        return;
                    const std::shared_ptr<Session> sess = it->second;
                    onBytesWritten(sess);
                });
                onConnectedCommon(s);
                return;
            }

            auto *port = new QSerialPort(q);
            port->setReadBufferSize(Scpi::MaxBlockBytes + 65536);
            s->serial = port;
            QString err;
            if (!configureSerialPort(port, s->config, &err)) {
                handleTransportLost(s, err, true);
                return;
            }
            QObject::connect(port, &QSerialPort::readyRead, q, [this, id, port]() {
                auto it = sessions.find(id);
                if (it == sessions.end() || it->second->serial != port)
                    return;
                const std::shared_ptr<Session> sess = it->second;
                onReadyRead(sess);
            });
            QObject::connect(port, &QIODevice::bytesWritten, q, [this, id, port](qint64) {
                auto it = sessions.find(id);
                if (it == sessions.end() || it->second->serial != port)
                    return;
                const std::shared_ptr<Session> sess = it->second;
                onBytesWritten(sess);
            });
            QObject::connect(port, &QSerialPort::errorOccurred, q,
                             [this, id, port](QSerialPort::SerialPortError code) {
                                 if (code == QSerialPort::NoError)
                                     return;
                                 auto it = sessions.find(id);
                                 if (it == sessions.end() || it->second->serial != port)
                                     return;
                                 const std::shared_ptr<Session> sess = it->second;
                                 if (!sess->wantOpen)
                                     return;
                                 handleTransportLost(sess, tr("SCPI 串口错误：%1").arg(port->errorString()), true);
                             });
            onConnectedCommon(s);
            return;
        }

        auto *sock = new QTcpSocket(q);
        sock->setReadBufferSize(Scpi::MaxBlockBytes + 65536);
        QPointer<QTcpSocket> sockGuard(sock);
        s->tcp = sock;
        QObject::connect(sock, &QTcpSocket::connected, q, [this, id, sock]() {
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->tcp != sock)
                return;
            const std::shared_ptr<Session> sess = it->second;
            onConnectedCommon(sess);
        });
        QObject::connect(sock, &QTcpSocket::readyRead, q, [this, id, sock]() {
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->tcp != sock)
                return;
            const std::shared_ptr<Session> sess = it->second;
            onReadyRead(sess);
        });
        QObject::connect(sock, &QIODevice::bytesWritten, q, [this, id, sock](qint64) {
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->tcp != sock)
                return;
            const std::shared_ptr<Session> sess = it->second;
            onBytesWritten(sess);
        });
        QObject::connect(sock, &QTcpSocket::disconnected, q, [this, id, sock]() {
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->tcp != sock)
                return;
            const std::shared_ptr<Session> sess = it->second;
            if (!sess->wantOpen)
                return;
            handleTransportLost(sess, tr("SCPI 连接已断开"), true);
        });
        QObject::connect(sock, &QTcpSocket::errorOccurred, q,
                         [this, id, sock](QAbstractSocket::SocketError) {
                             auto it = sessions.find(id);
                             if (it == sessions.end() || it->second->tcp != sock)
                                 return;
                             const std::shared_ptr<Session> sess = it->second;
                             if (!sess->wantOpen)
                                 return;
                             handleTransportLost(sess, tr("SCPI 通信错误：%1").arg(sock->errorString()), true);
                         });

        const QString connectingMsg = tr("正在连接 SCPI (%1)…").arg(s->endpoint());
        emit q->statusChanged(id, false, connectingMsg);
        if (!isLiveSession(s) || !sockGuard || s->tcp != sockGuard || !s->wantOpen)
            return;
        emit q->logMessage(id + QStringLiteral(": ") + connectingMsg);
        if (!isLiveSession(s) || !sockGuard || s->tcp != sockGuard || !s->wantOpen)
            return;
        if (s->timeoutTimer)
            s->timeoutTimer->start(std::clamp(s->config.timeoutMs, 50, 60000));
        sockGuard->connectToHost(s->config.host, quint16(s->config.port));
    }

    bool writeCommandLine(const std::shared_ptr<Session> &s, const QString &commandLine, QString *error)
    {
        QIODevice *dev = s->device();
        if (!dev || !dev->isOpen()) {
            if (error)
                *error = tr("SCPI 未连接，发送失败");
            return false;
        }
        const QByteArray payload = commandLine.toUtf8() + Scpi::terminatorBytes(s->config.terminator);
        const qint64 written = dev->write(payload);
        if (written != payload.size()) {
            if (error)
                *error = tr("SCPI 发送失败：%1").arg(dev->errorString());
            return false;
        }
        return true;
    }

    void pump(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->connected || !s->device() || s->inFlight.kind != InFlightKind::None)
            return;

        // Step 0: optional *IDN? handshake on connect.
        if (s->idnPending) {
            s->idnPending = false;
            QString err;
            if (!writeCommandLine(s, QStringLiteral("*IDN?"), &err)) {
                handleTransportLost(s, err, true);
                return;
            }
            s->inFlight = {};
            s->inFlight.kind = InFlightKind::IdnQuery;
            s->inFlight.sentAtMs = clock.elapsed();
            if (s->timeoutTimer)
                s->timeoutTimer->start(std::clamp(s->config.timeoutMs, 50, 60000));
            return;
        }

        // Priority 1: queued writes take precedence over polling.
        if (!s->writeQueue.isEmpty()) {
            PendingWrite pw = s->writeQueue.dequeue();
            if (pw.sessionGen != s->sessionGen) {
                emit q->writeFinished(s->id, pw.sessionGen, false, tr("SCPI 会话已变更，写入已取消"));
                schedulePump(s, 0);
                return;
            }
            QString err;
            if (!writeCommandLine(s, pw.formattedCommand, &err)) {
                emit q->writeFinished(s->id, pw.sessionGen, false, err);
                if (isLiveSession(s))
                    handleTransportLost(s, err, true);
                return;
            }
            if (s->config.checkSystErr) {
                if (!writeCommandLine(s, QStringLiteral("SYST:ERR?"), &err)) {
                    emit q->writeFinished(s->id, pw.sessionGen, false, err);
                    if (isLiveSession(s))
                        handleTransportLost(s, err, true);
                    return;
                }
                s->inFlight = {};
                s->inFlight.kind = InFlightKind::WriteSystErr;
                s->inFlight.sentAtMs = clock.elapsed();
                s->inFlight.write = std::move(pw);
                if (s->timeoutTimer)
                    s->timeoutTimer->start(std::clamp(s->config.timeoutMs, 50, 60000));
                return;
            }
            QIODevice *dev = s->device();
            if (dev && dev->bytesToWrite() > 0) {
                s->inFlight = {};
                s->inFlight.kind = InFlightKind::WriteDrain;
                s->inFlight.sentAtMs = clock.elapsed();
                s->inFlight.write = std::move(pw);
                if (s->timeoutTimer)
                    s->timeoutTimer->start(std::clamp(s->config.timeoutMs, 50, 60000));
                return;
            }
            emit q->writeFinished(s->id, pw.sessionGen, true, QString());
            schedulePump(s, 0);
            return;
        }

        // Priority 2: periodic SCPI queries (strict half-duplex, 1 in-flight).
        if (s->schedule.isEmpty())
            return;
        const qint64 now = clock.elapsed();
        int bestIdx = -1;
        qint64 earliestDue = std::numeric_limits<qint64>::max();
        for (int i = 0; i < s->schedule.size(); ++i) {
            if (s->schedule.at(i).nextDueMs < earliestDue) {
                earliestDue = s->schedule.at(i).nextDueMs;
                bestIdx = i;
            }
        }
        if (bestIdx < 0)
            return;
        if (earliestDue > now) {
            schedulePump(s, int(std::min<qint64>(earliestDue - now, 60000)));
            return;
        }

        PointSchedule &sched = s->schedule[bestIdx];
        const int periodMs = sched.point.periodMs > 0 ? sched.point.periodMs : s->config.periodMs;
        sched.nextDueMs = now + std::max(10, periodMs);

        QString err;
        if (!writeCommandLine(s, sched.point.command, &err)) {
            handleTransportLost(s, err, true);
            return;
        }
        s->inFlight = {};
        s->inFlight.kind = InFlightKind::PollPoint;
        s->inFlight.sentAtMs = now;
        s->inFlight.point = sched.point;
        s->inFlight.configuredPeriodMs = periodMs;
        if (s->timeoutTimer)
            s->timeoutTimer->start(std::clamp(s->config.timeoutMs, 50, 60000));
    }

    void onBytesWritten(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->connected || s->inFlight.kind != InFlightKind::WriteDrain)
            return;
        QIODevice *dev = s->device();
        if (!dev || dev->bytesToWrite() > 0)
            return;
        if (s->timeoutTimer)
            s->timeoutTimer->stop();
        const PendingWrite pw = s->inFlight.write;
        s->inFlight = {};
        emit q->writeFinished(s->id, pw.sessionGen, true, QString());
        if (isLiveSession(s) && s->connected)
            schedulePump(s, 0);
    }

    void startSerialResync(const std::shared_ptr<Session> &s, bool fromIdnTimeout)
    {
        if (!isLiveSession(s) || !s->connected || !s->isSerial())
            return;
        if (s->pollTimer)
            s->pollTimer->stop();
        if (s->timeoutTimer)
            s->timeoutTimer->stop();
        if (s->resyncTimer)
            s->resyncTimer->stop();

        s->rxBuffer.clear();
        if (s->serial && s->serial->isOpen()) {
            s->serial->clear(QSerialPort::Input);
        } else if (s->testSerialDevice && s->testSerialDevice->isOpen()) {
            qint64 drained = 0;
            constexpr qint64 kMaxInitialDrain = Scpi::MaxBlockBytes + 65536;
            while (s->testSerialDevice->bytesAvailable() > 0 && drained < kMaxInitialDrain) {
                const QByteArray chunk =
                    s->testSerialDevice->read(std::min<qint64>(4096, kMaxInitialDrain - drained));
                if (chunk.isEmpty())
                    break;
                drained += chunk.size();
            }
        }

        const int timeoutMs = std::clamp(s->config.timeoutMs, 50, 60000);
        const int quietMs = std::clamp(timeoutMs / 2, 40, 400);
        const int maxDrainMs = std::clamp(timeoutMs * 2, std::max(quietMs * 3, 250), 5000);

        s->inFlight = {};
        s->inFlight.kind = InFlightKind::SerialResync;
        s->inFlight.sentAtMs = clock.elapsed();
        s->inFlight.fromIdnTimeout = fromIdnTimeout;
        s->resyncQuietMs = quietMs;

        if (s->resyncTimer)
            s->resyncTimer->start(quietMs);
        if (s->timeoutTimer)
            s->timeoutTimer->start(maxDrainMs);
    }

    void onSerialResyncQuiet(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->connected || s->inFlight.kind != InFlightKind::SerialResync)
            return;
        if (s->device() && s->device()->bytesAvailable() > 0) {
            onReadyRead(s);
            return;
        }
        if (s->timeoutTimer)
            s->timeoutTimer->stop();
        s->rxBuffer.clear();
        if (s->serial && s->serial->isOpen())
            s->serial->clear(QSerialPort::Input);
        s->inFlight = {};
        s->resyncQuietMs = 0;
        schedulePump(s, 0);
    }

    void onReadyRead(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->device())
            return;

        if (s->inFlight.kind == InFlightKind::SerialResync) {
            // Drain and discard any late-arriving bytes until the serial line remains silent for resyncQuietMs.
            bool drainedAny = false;
            qint64 drainedBytes = 0;
            constexpr qint64 kMaxDrainPerCall = Scpi::MaxBlockBytes + 65536;
            while (isLiveSession(s) && s->connected && s->device() && s->device()->bytesAvailable() > 0 &&
                   drainedBytes < kMaxDrainPerCall) {
                const QByteArray discarded =
                    s->device()->read(std::min<qint64>(4096, kMaxDrainPerCall - drainedBytes));
                if (discarded.isEmpty())
                    break;
                drainedAny = true;
                drainedBytes += discarded.size();
            }
            s->rxBuffer.clear();
            if (!isLiveSession(s) || !s->connected)
                return;
            if (s->device() && s->device()->bytesAvailable() > 0) {
                if (s->resyncTimer)
                    s->resyncTimer->stop();
                const bool fromIdn = s->inFlight.fromIdnTimeout;
                s->inFlight = {};
                s->resyncQuietMs = 0;
                if (fromIdn)
                    s->skipIdnOnNextConnect = true;
                handleTransportLost(s, tr("串口响应持续滞后，正在重新连接同步"), true);
                return;
            }
            if (drainedAny && s->resyncTimer && s->resyncQuietMs > 0)
                s->resyncTimer->start(s->resyncQuietMs);
            return;
        }

        while (isLiveSession(s) && s->connected && s->device() && s->device()->bytesAvailable() > 0) {
            const bool expectBinaryForRead = (s->inFlight.kind == InFlightKind::PollPoint &&
                                              s->inFlight.point.dataType == QLatin1String("ieee488_block"));
            const qint64 maxAllowed =
                expectBinaryForRead ? (Scpi::MaxBlockBytes + 64) : (Scpi::MaxTextLineBytes + 64);
            const qint64 remaining = maxAllowed - qint64(s->rxBuffer.size());
            if (remaining <= 0) {
                const QString err = tr("SCPI 接收缓冲区超过上限");
                if (s->inFlight.kind == InFlightKind::PollPoint) {
                    const qint64 rtt = std::max<qint64>(0, clock.elapsed() - s->inFlight.sentAtMs);
                    const Scpi::Point pt = s->inFlight.point;
                    const int periodMs = s->inFlight.configuredPeriodMs;
                    s->inFlight = {};
                    emit q->readSampled(PointReadTelemetry{QStringLiteral("scpi"), s->id, s->endpoint(), pt.command,
                                                           periodMs, rtt, false, err});
                    if (!isLiveSession(s))
                        return;
                    emit q->samplesReceived({PointSample{QStringLiteral("scpi"), s->id, pt.sampleAddress(), pt.dataType,
                                                         {}, QStringLiteral("bad"), err,
                                                         QDateTime::currentDateTimeUtc(), s->sessionGen}});
                    if (!isLiveSession(s))
                        return;
                }
                handleTransportLost(s, err, true);
                return;
            }

            const QByteArray chunk = s->device()->read(remaining + 1);
            if (chunk.isEmpty())
                break;

            if (qint64(s->rxBuffer.size()) + qint64(chunk.size()) > maxAllowed) {
                const QString err = tr("SCPI 接收缓冲区超过上限");
                if (s->inFlight.kind == InFlightKind::PollPoint) {
                    const qint64 rtt = std::max<qint64>(0, clock.elapsed() - s->inFlight.sentAtMs);
                    const Scpi::Point pt = s->inFlight.point;
                    const int periodMs = s->inFlight.configuredPeriodMs;
                    s->inFlight = {};
                    emit q->readSampled(PointReadTelemetry{QStringLiteral("scpi"), s->id, s->endpoint(), pt.command,
                                                           periodMs, rtt, false, err});
                    if (!isLiveSession(s))
                        return;
                    emit q->samplesReceived({PointSample{QStringLiteral("scpi"), s->id, pt.sampleAddress(), pt.dataType,
                                                         {}, QStringLiteral("bad"), err,
                                                         QDateTime::currentDateTimeUtc(), s->sessionGen}});
                    if (!isLiveSession(s))
                        return;
                }
                handleTransportLost(s, err, true);
                return;
            }
            s->rxBuffer.append(chunk);

            while (!s->rxBuffer.isEmpty() && isLiveSession(s) && s->connected) {
                const bool expectBinary = (s->inFlight.kind == InFlightKind::PollPoint &&
                                           s->inFlight.point.dataType == QLatin1String("ieee488_block"));
                Scpi::ParsedFrame frame;
                QString inspectErr;
                const Scpi::FrameStatus status =
                    Scpi::inspectResponse(s->rxBuffer, s->config.terminator, &frame, &inspectErr, expectBinary);
                if (status == Scpi::FrameStatus::Incomplete)
                    break;
                if (status == Scpi::FrameStatus::Malformed) {
                    const QString err = inspectErr.isEmpty() ? tr("SCPI 响应帧格式错误") : inspectErr;
                    if (s->inFlight.kind == InFlightKind::PollPoint) {
                        const qint64 rtt = std::max<qint64>(0, clock.elapsed() - s->inFlight.sentAtMs);
                        const Scpi::Point pt = s->inFlight.point;
                        const int periodMs = s->inFlight.configuredPeriodMs;
                        s->inFlight = {};
                        emit q->readSampled(PointReadTelemetry{QStringLiteral("scpi"), s->id, s->endpoint(), pt.command,
                                                               periodMs, rtt, false, err});
                        if (!isLiveSession(s))
                            return;
                        emit q->samplesReceived({PointSample{QStringLiteral("scpi"), s->id, pt.sampleAddress(),
                                                             pt.dataType, {}, QStringLiteral("bad"), err,
                                                             QDateTime::currentDateTimeUtc(), s->sessionGen}});
                        if (!isLiveSession(s))
                            return;
                    }
                    handleTransportLost(s, err, true);
                    return;
                }

                s->rxBuffer.remove(0, frame.consumedBytes);
                if (s->inFlight.kind == InFlightKind::None || s->inFlight.kind == InFlightKind::WriteDrain) {
                    emit q->logMessage(s->id + QStringLiteral(": ") + tr("忽略未请求的 SCPI 响应"));
                    continue;
                }

                if (s->timeoutTimer)
                    s->timeoutTimer->stop();
                const qint64 rtt = std::max<qint64>(0, clock.elapsed() - s->inFlight.sentAtMs);
                const InFlight current = s->inFlight;
                s->inFlight = {};

                if (current.kind == InFlightKind::IdnQuery) {
                    const QString idn = QString::fromUtf8(frame.payload).trimmed();
                    s->identity = idn;
                    emit q->identityChanged(s->id, idn);
                    if (!isLiveSession(s))
                        return;
                    emit q->logMessage(s->id + QStringLiteral(" *IDN?: ") + idn);
                    schedulePump(s, 0);
                    continue;
                }

                if (current.kind == InFlightKind::WriteSystErr) {
                    const QString errText = QString::fromUtf8(frame.payload).trimmed();
                    if (isSystErrZero(errText)) {
                        emit q->writeFinished(s->id, current.write.sessionGen, true, QString());
                    } else {
                        const QString msg = tr("SCPI 仪器错误：%1").arg(errText);
                        emit q->errorOccurred(s->id, msg);
                        if (!isLiveSession(s))
                            return;
                        emit q->writeFinished(s->id, current.write.sessionGen, false, msg);
                    }
                    schedulePump(s, 0);
                    continue;
                }

                if (current.kind == InFlightKind::PollPoint) {
                    Scpi::DecodedValue decoded;
                    QString decodeErr;
                    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
                    if (!Scpi::decodeResponse(current.point, frame, &decoded, &decodeErr)) {
                        emit q->errorOccurred(s->id, decodeErr);
                        if (!isLiveSession(s))
                            return;
                        emit q->readSampled(PointReadTelemetry{QStringLiteral("scpi"), s->id, s->endpoint(),
                                                               current.point.command, current.configuredPeriodMs, rtt,
                                                               false, decodeErr});
                        if (!isLiveSession(s))
                            return;
                        emit q->samplesReceived({PointSample{QStringLiteral("scpi"), s->id,
                                                             current.point.sampleAddress(), current.point.dataType, {},
                                                             QStringLiteral("bad"), decodeErr, nowUtc, s->sessionGen}});
                    } else if (decoded.overload) {
                        emit q->readSampled(PointReadTelemetry{QStringLiteral("scpi"), s->id, s->endpoint(),
                                                               current.point.command, current.configuredPeriodMs, rtt,
                                                               true, decoded.detail});
                        if (!isLiveSession(s))
                            return;
                        emit q->samplesReceived({PointSample{QStringLiteral("scpi"), s->id,
                                                             current.point.sampleAddress(), current.point.dataType, {},
                                                             QStringLiteral("invalid"), decoded.detail, nowUtc,
                                                             s->sessionGen}});
                    } else {
                        emit q->readSampled(PointReadTelemetry{QStringLiteral("scpi"), s->id, s->endpoint(),
                                                               current.point.command, current.configuredPeriodMs, rtt,
                                                               true, QString()});
                        if (!isLiveSession(s))
                            return;
                        emit q->samplesReceived({PointSample{QStringLiteral("scpi"), s->id,
                                                             current.point.sampleAddress(), current.point.dataType,
                                                             decoded.value, QStringLiteral("good"), QString(), nowUtc,
                                                             s->sessionGen}});
                    }
                    schedulePump(s, 0);
                    continue;
                }
            }
        }
    }

    void onTimeout(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s))
            return;
        if (!s->connected) {
            if (s->wantOpen && s->tcp)
                handleTransportLost(s, tr("连接超时"), true);
            return;
        }
        if (s->inFlight.kind == InFlightKind::None)
            return;
        if (s->inFlight.kind == InFlightKind::SerialResync) {
            if (s->resyncTimer)
                s->resyncTimer->stop();
            const bool fromIdn = s->inFlight.fromIdnTimeout;
            s->inFlight = {};
            s->resyncQuietMs = 0;
            if (fromIdn)
                s->skipIdnOnNextConnect = true;
            handleTransportLost(s, tr("串口响应持续滞后，正在重新连接同步"), true);
            return;
        }
        const InFlight current = s->inFlight;
        s->inFlight = {};
        const qint64 rtt = std::max<qint64>(0, clock.elapsed() - current.sentAtMs);
        const QString err = tr("SCPI 响应超时 (%1 ms)").arg(s->config.timeoutMs);

        if (current.kind == InFlightKind::IdnQuery) {
            emit q->logMessage(s->id + QStringLiteral(": ") + tr("*IDN? 查询超时，跳过仪器标识识别"));
            if (!isLiveSession(s))
                return;
            if (s->isSerial()) {
                startSerialResync(s, true);
            } else {
                // Reconnect TCP once without *IDN? so a late *IDN? reply cannot desync the next query.
                s->skipIdnOnNextConnect = true;
                handleTransportLost(s, tr("SCPI *IDN? 查询超时，正在重连以同步会话"), false);
            }
            return;
        }

        if (current.kind == InFlightKind::WriteSystErr || current.kind == InFlightKind::WriteDrain) {
            emit q->errorOccurred(s->id, err);
            if (!isLiveSession(s))
                return;
            emit q->writeFinished(s->id, current.write.sessionGen, false, err);
            if (!isLiveSession(s))
                return;
            if (current.kind == InFlightKind::WriteDrain) {
                handleTransportLost(s, err, false);
                return;
            }
        } else if (current.kind == InFlightKind::PollPoint) {
            emit q->readSampled(PointReadTelemetry{QStringLiteral("scpi"), s->id, s->endpoint(), current.point.command,
                                                   current.configuredPeriodMs, rtt, false, err});
            if (!isLiveSession(s))
                return;
            emit q->samplesReceived({PointSample{QStringLiteral("scpi"), s->id, current.point.sampleAddress(),
                                                 current.point.dataType, {}, QStringLiteral("bad"), err,
                                                 QDateTime::currentDateTimeUtc(), s->sessionGen}});
            if (!isLiveSession(s))
                return;
            emit q->errorOccurred(s->id, err);
            if (!isLiveSession(s))
                return;
        }

        if (s->isSerial()) {
            startSerialResync(s, false);
        } else {
            // Reconnect TCP on timeout so late responses never desynchronize subsequent queries.
            handleTransportLost(s, err, false);
        }
    }

    ScpiClient *q = nullptr;
    QElapsedTimer clock;
    std::map<QString, std::shared_ptr<Session>> sessions;
    QList<PointNeed> allNeeds;
    SerialDeviceFactory serialDeviceFactoryForTest;
    quint64 nextSessionGen = 0;
    bool isolated = false;
};

ScpiClient::ScpiClient(QObject *parent) : IPointSession(parent), d(std::make_unique<Impl>(this))
{
    qRegisterMetaType<PointNeed>();
    qRegisterMetaType<PointWriteCommand>();
    qRegisterMetaType<PointSample>();
    qRegisterMetaType<PointReadTelemetry>();
}

ScpiClient::~ScpiClient()
{
    clear();
}

void ScpiClient::configure(const QString &id, const QJsonObject &properties)
{
    if (d->sessions.count(id))
        remove(id);
    QString error;
    const auto cfg = Scpi::config(properties, &error);
    if (!cfg) {
        emit statusChanged(id, false, error);
        emit errorOccurred(id, error);
        return;
    }

    auto session = std::make_shared<Impl::Session>();
    session->id = id;
    session->config = *cfg;

    session->pollTimer = new QTimer(this);
    session->pollTimer->setSingleShot(true);
    connect(session->pollTimer, &QTimer::timeout, this, [this, id]() {
        const auto it = d->sessions.find(id);
        if (it != d->sessions.end()) {
            const std::shared_ptr<Impl::Session> sess = it->second;
            d->pump(sess);
        }
    });

    session->timeoutTimer = new QTimer(this);
    session->timeoutTimer->setSingleShot(true);
    connect(session->timeoutTimer, &QTimer::timeout, this, [this, id]() {
        const auto it = d->sessions.find(id);
        if (it != d->sessions.end()) {
            const std::shared_ptr<Impl::Session> sess = it->second;
            d->onTimeout(sess);
        }
    });

    session->resyncTimer = new QTimer(this);
    session->resyncTimer->setSingleShot(true);
    connect(session->resyncTimer, &QTimer::timeout, this, [this, id]() {
        const auto it = d->sessions.find(id);
        if (it != d->sessions.end()) {
            const std::shared_ptr<Impl::Session> sess = it->second;
            d->onSerialResyncQuiet(sess);
        }
    });

    session->reconnectTimer = new QTimer(this);
    session->reconnectTimer->setSingleShot(true);
    connect(session->reconnectTimer, &QTimer::timeout, this, [this, id]() {
        const auto it = d->sessions.find(id);
        if (it != d->sessions.end()) {
            const std::shared_ptr<Impl::Session> sess = it->second;
            d->startConnect(sess);
        }
    });

    d->sessions.emplace(id, session);
    d->applyNeedsToSession(session);

    if (cfg->autoConnect && !d->isolated)
        open(id);
}

void ScpiClient::open(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    const std::shared_ptr<Impl::Session> s = it->second;
    if (d->isolated) {
        s->wantOpen = false;
        emit statusChanged(id, false, tr("自检模式已隔离 SCPI 连接"));
        return;
    }
    s->skipIdnOnNextConnect = false;
    s->wantOpen = true;
    d->startConnect(s);
}

void ScpiClient::close(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    const std::shared_ptr<Impl::Session> s = it->second;
    s->wantOpen = false;
    s->idnPending = false;
    s->skipIdnOnNextConnect = false;
    if (s->reconnectTimer)
        s->reconnectTimer->stop();
    const bool wasConnected = s->connected;
    s->connected = false;
    if (!s->identity.isEmpty()) {
        s->identity.clear();
        emit identityChanged(id, QString());
    }
    d->failPendingWrites(s, tr("SCPI 连接已关闭"));
    s->inFlight = {};
    d->resetTransport(s);
    if (wasConnected && d->isLiveSession(s))
        d->emitAllDisconnectedSamples(s);
    if (d->isLiveSession(s))
        emit statusChanged(id, false, tr("SCPI 未连接"));
}

void ScpiClient::remove(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    const std::shared_ptr<Impl::Session> s = it->second;
    d->sessions.erase(it);
    s->wantOpen = false;
    s->connected = false;
    s->idnPending = false;
    s->skipIdnOnNextConnect = false;
    if (s->reconnectTimer) {
        s->reconnectTimer->stop();
        s->reconnectTimer->deleteLater();
    }
    if (s->pollTimer) {
        s->pollTimer->stop();
        s->pollTimer->deleteLater();
    }
    if (s->timeoutTimer) {
        s->timeoutTimer->stop();
        s->timeoutTimer->deleteLater();
    }
    if (s->resyncTimer) {
        s->resyncTimer->stop();
        s->resyncTimer->deleteLater();
    }
    d->resetTransport(s);
    d->failPendingWrites(s, tr("SCPI 会话已移除"));
    s->inFlight = {};
}

void ScpiClient::clear()
{
    while (!d->sessions.empty())
        remove(d->sessions.begin()->first);
    d->allNeeds.clear();
}

bool ScpiClient::connected(const QString &id) const
{
    const auto it = d->sessions.find(id);
    return it != d->sessions.end() && it->second->connected;
}

quint64 ScpiClient::sendSession(const QString &id) const
{
    const auto it = d->sessions.find(id);
    return (it != d->sessions.end() && it->second->connected) ? it->second->sessionGen : 0;
}

bool ScpiClient::hasPendingWrites(const QString &id, quint64 session) const
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return false;
    const Impl::Session *s = it->second.get();
    if (!s->connected || s->sessionGen != session)
        return false;
    if ((s->inFlight.kind == Impl::InFlightKind::WriteSystErr ||
         s->inFlight.kind == Impl::InFlightKind::WriteDrain) &&
        s->inFlight.write.sessionGen == session)
        return true;
    for (const auto &pw : s->writeQueue) {
        if (pw.sessionGen == session)
            return true;
    }
    return false;
}

void ScpiClient::setNeeds(const QList<PointNeed> &needs)
{
    d->allNeeds = needs;
    QList<std::shared_ptr<Impl::Session>> snapshot;
    snapshot.reserve(qsizetype(d->sessions.size()));
    for (const auto &entry : d->sessions)
        snapshot.append(entry.second);
    for (const auto &s : snapshot)
        d->applyNeedsToSession(s);
}

bool ScpiClient::write(const PointWriteCommand &command, QString *error)
{
    if (d->isolated) {
        if (error)
            *error = tr("自检模式已隔离 SCPI 写入");
        return false;
    }
    if (command.extra.value(QStringLiteral("access")).toString() == QLatin1String("R")) {
        if (error)
            *error = tr("SCPI 只读点不支持写入");
        return false;
    }
    const auto it = d->sessions.find(command.targetId);
    if (it == d->sessions.end() || !it->second->connected) {
        if (error)
            *error = tr("SCPI 未连接，写入未发送");
        return false;
    }
    const std::shared_ptr<Impl::Session> s = it->second;

    const QString rawFormatted = command.extra.value(QStringLiteral("formattedCommand")).toString();
    QString formatted = rawFormatted.trimmed();
    if (formatted.isEmpty()) {
        const QString access = command.extra.value(QStringLiteral("access")).toString();
        QString writeTemplate = command.extra.value(QStringLiteral("writeTemplate")).toString().trimmed();
        if (writeTemplate.isEmpty()) {
            const QString fallbackCmd = command.extra.value(QStringLiteral("command")).toString().trimmed();
            const QString candidate = fallbackCmd.isEmpty() ? command.address.trimmed() : fallbackCmd;
            if (access == QLatin1String("RW") || candidate.contains(QLatin1Char('?'))) {
                if (error)
                    *error = tr("可读写 SCPI 点位缺少写入命令模板 (writeTemplate)");
                return false;
            }
            writeTemplate = candidate;
        }
        QVariant wireVal = command.value;
        if (writeTemplate.contains(QLatin1String("{value}"))) {
            Scpi::Point pt;
            const QString extraType = command.extra.value(QStringLiteral("dataType")).toString().trimmed();
            pt.dataType = !extraType.isEmpty()
                              ? extraType
                              : (command.dataType.isEmpty() ? QStringLiteral("float64") : command.dataType);
            const auto scaleVal = command.extra.value(QStringLiteral("scale"));
            if (!scaleVal.isUndefined() && !scaleVal.isNull())
                pt.scale = scaleVal.isDouble() ? scaleVal.toDouble() : std::numeric_limits<double>::quiet_NaN();
            const auto offsetVal = command.extra.value(QStringLiteral("offset"));
            if (!offsetVal.isUndefined() && !offsetVal.isNull())
                pt.offset = offsetVal.isDouble() ? offsetVal.toDouble() : std::numeric_limits<double>::quiet_NaN();
            if (!Scpi::invertNumericWriteScaling(pt, command.value, &wireVal, error))
                return false;
        }
        if (!Scpi::formatWriteCommand(writeTemplate, wireVal, &formatted, error))
            return false;
    } else if (containsControlChars(rawFormatted)) {
        if (error)
            *error = tr("SCPI 写入命令不能包含控制字符或换行符");
        return false;
    }

    Impl::PendingWrite pw;
    pw.command = command;
    pw.formattedCommand = formatted;
    pw.sessionGen = s->sessionGen;
    s->writeQueue.enqueue(std::move(pw));
    d->schedulePump(s, 0);
    return true;
}

void ScpiClient::setIsolatedMode(bool isolated)
{
    if (d->isolated == isolated)
        return;
    d->isolated = isolated;
    if (isolated) {
        QStringList ids;
        for (const auto &entry : d->sessions)
            ids.append(entry.first);
        for (const QString &id : ids)
            close(id);
    }
}

QString ScpiClient::identity(const QString &id) const
{
    const auto it = d->sessions.find(id);
    return it != d->sessions.end() ? it->second->identity : QString();
}

void ScpiClient::setSerialDeviceFactoryForTest(SerialDeviceFactory factory)
{
    d->serialDeviceFactoryForTest = std::move(factory);
}

} // namespace fhmi
