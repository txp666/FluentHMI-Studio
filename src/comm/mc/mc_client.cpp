#include "comm/mc/mc_client.h"

#include "core/data_source.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QQueue>
#include <QtCore/QTimer>
#include <QtNetwork/QTcpSocket>

#include <algorithm>
#include <limits>
#include <map>

namespace fhmi {

namespace {

QString mcEndCodeError(quint16 endCode)
{
    const QString hex =
        QStringLiteral("0x%1").arg(QString::number(endCode, 16).toUpper().rightJustified(4, QLatin1Char('0')));
    return QCoreApplication::translate("fhmi", "三菱 MC 响应异常结束码 %1").arg(hex);
}

std::optional<Mc::Point> mcPointFromNeed(const PointNeed &need)
{
    QJsonObject obj = need.extra;
    if (!obj.contains(QStringLiteral("address")) && !need.address.isEmpty())
        obj.insert(QStringLiteral("address"), need.address);
    if (!obj.contains(QStringLiteral("dataType")) && !need.dataType.isEmpty())
        obj.insert(QStringLiteral("dataType"), need.dataType);
    if ((!obj.contains(QStringLiteral("periodMs")) || obj.value(QStringLiteral("periodMs")).toInt(0) <= 0) &&
        need.periodMs > 0)
        obj.insert(QStringLiteral("periodMs"), need.periodMs);
    return Mc::point(obj);
}

std::optional<Mc::Point> mcPointFromWrite(const PointWriteCommand &command, QString *error)
{
    QJsonObject obj = command.extra;
    if (!obj.contains(QStringLiteral("address")) && !command.address.isEmpty())
        obj.insert(QStringLiteral("address"), command.address);
    if (!obj.contains(QStringLiteral("dataType")) && !command.dataType.isEmpty())
        obj.insert(QStringLiteral("dataType"), command.dataType);
    return Mc::point(obj, error);
}

} // namespace

struct McClient::Impl
{
    enum class InFlightKind
    {
        None,
        ReadBlock,
        WriteDirect,
        WordBitRmwRead,
        WordBitRmwWrite,
    };

    struct PendingWrite
    {
        PointWriteCommand command;
        Mc::Point point;
        bool bitValue = false;
        QList<quint16> words;
        quint64 sessionGen = 0;
    };

    struct BlockSchedule
    {
        Mc::ReadBlock block;
        qint64 nextDueMs = 0;
    };

    struct InFlight
    {
        InFlightKind kind = InFlightKind::None;
        qint64 sentAtMs = 0;
        Mc::ReadBlock block;
        int configuredPeriodMs = 0;
        PendingWrite write;
    };

    struct Session
    {
        QString id;
        Mc::Config config;
        QPointer<QTcpSocket> socket;
        QPointer<QTimer> pollTimer;
        QPointer<QTimer> timeoutTimer;
        QPointer<QTimer> reconnectTimer;
        QByteArray rxBuffer;
        QList<Mc::Point> points;
        QList<BlockSchedule> blocks;
        QQueue<PendingWrite> writeQueue;
        InFlight inFlight;
        quint64 sessionGen = 0;
        bool wantOpen = false;
        bool connected = false;
        bool pointsInitialized = false;

        QString endpoint() const { return networkEndpoint(config.host, quint16(config.port)); }
    };

    explicit Impl(McClient *owner) : q(owner) { clock.start(); }

    bool isLiveSession(const std::shared_ptr<Session> &s) const
    {
        if (!s)
            return false;
        const auto it = sessions.find(s->id);
        return it != sessions.end() && it->second == s;
    }

    void rebuildBlocks(const std::shared_ptr<Session> &s)
    {
        s->blocks.clear();
        if (s->points.isEmpty())
            return;
        const QList<Mc::ReadBlock> planned = Mc::planReadBlocks(s->points);
        s->blocks.reserve(planned.size());
        for (const Mc::ReadBlock &blk : planned) {
            BlockSchedule sched;
            sched.block = blk;
            sched.nextDueMs = 0;
            s->blocks.append(std::move(sched));
        }
    }

    void applyNeedsToSession(const std::shared_ptr<Session> &s)
    {
        QList<Mc::Point> next;
        QHash<QString, qsizetype> indexByKey;
        const int defaultPeriodMs = std::max(10, s->config.periodMs);
        auto effectivePeriod = [defaultPeriodMs](int periodMs) {
            return periodMs > 0 ? periodMs : defaultPeriodMs;
        };
        for (const PointNeed &need : std::as_const(allNeeds)) {
            if (need.sourceCardId != s->id)
                continue;
            if (!need.protocolId.isEmpty() && need.protocolId != QLatin1String("mc"))
                continue;
            const auto pt = mcPointFromNeed(need);
            if (!pt)
                continue;
            const QString dedupKey = pt->address.canonical + QLatin1Char('|') + pt->dataType + QLatin1Char('|') +
                                     pt->wordOrder + QLatin1Char('|') + QString::number(pt->stringLen);
            const auto it = indexByKey.constFind(dedupKey);
            if (it != indexByKey.constEnd()) {
                Mc::Point &existing = next[*it];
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
        rebuildBlocks(s);
        if (s->connected && s->inFlight.kind == InFlightKind::None)
            schedulePump(s, 0);
    }

    void schedulePump(const std::shared_ptr<Session> &s, int delayMs)
    {
        if (!isLiveSession(s) || !s->pollTimer || !s->connected)
            return;
        s->pollTimer->start(std::max(0, delayMs));
    }

    void emitBlockBadSamples(const std::shared_ptr<Session> &s, const Mc::ReadBlock &block, const QString &quality,
                             const QString &detail)
    {
        if (block.points.isEmpty())
            return;
        const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
        QList<PointSample> batch;
        batch.reserve(block.points.size());
        for (const Mc::Point &pt : block.points) {
            batch.append(PointSample{QStringLiteral("mc"), s->id, pt.sampleAddress(), pt.dataType, {}, quality,
                                     detail, nowUtc, s->sessionGen});
        }
        emit q->samplesReceived(batch);
    }

    void emitAllDisconnectedSamples(const std::shared_ptr<Session> &s)
    {
        if (s->points.isEmpty())
            return;
        const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
        QList<PointSample> batch;
        batch.reserve(s->points.size());
        for (const Mc::Point &pt : std::as_const(s->points)) {
            batch.append(PointSample{QStringLiteral("mc"), s->id, pt.sampleAddress(), pt.dataType, {},
                                     QStringLiteral("disconnected"), QString(), nowUtc, s->sessionGen});
        }
        emit q->samplesReceived(batch);
    }

    void failPendingWrites(const std::shared_ptr<Session> &s, const QString &reason)
    {
        if (s->inFlight.kind == InFlightKind::WriteDirect || s->inFlight.kind == InFlightKind::WordBitRmwRead ||
            s->inFlight.kind == InFlightKind::WordBitRmwWrite) {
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
        s->rxBuffer.clear();
        if (s->socket) {
            s->socket->disconnect(q);
            s->socket->abort();
            s->socket->deleteLater();
            s->socket.clear();
        }
    }

    void handleTransportLost(const std::shared_ptr<Session> &s, const QString &reason, bool isError)
    {
        if (!s)
            return;
        const bool wasConnected = s->connected;
        s->connected = false;
        if (s->pollTimer)
            s->pollTimer->stop();
        if (s->timeoutTimer)
            s->timeoutTimer->stop();

        if (s->inFlight.kind == InFlightKind::ReadBlock) {
            const qint64 rtt = std::max<qint64>(0, clock.elapsed() - s->inFlight.sentAtMs);
            const QString blockKey = s->inFlight.block.blockKey();
            const int periodMs = s->inFlight.configuredPeriodMs;
            s->inFlight = {};
            emit q->readSampled(PointReadTelemetry{QStringLiteral("mc"), s->id, s->endpoint(), blockKey, periodMs, rtt,
                                                   false, reason});
        }

        failPendingWrites(s, reason);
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

    void startConnect(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || isolated || !s->wantOpen)
            return;
        if (s->reconnectTimer)
            s->reconnectTimer->stop();
        resetTransport(s);
        s->connected = false;

        auto *sock = new QTcpSocket(q);
        sock->setReadBufferSize(Mc::MaxResponseBytes * 2);
        QPointer<QTcpSocket> sockGuard(sock);
        s->socket = sock;
        const QString id = s->id;

        QObject::connect(sock, &QTcpSocket::connected, q, [this, id, sock]() {
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->socket != sock)
                return;
            const std::shared_ptr<Session> sess = it->second;
            if (sess->timeoutTimer)
                sess->timeoutTimer->stop();
            sess->connected = true;
            sess->sessionGen = ++nextSessionGen;
            sess->rxBuffer.clear();
            sess->inFlight = {};
            for (BlockSchedule &blk : sess->blocks)
                blk.nextDueMs = 0;
            const QString msg = tr("三菱 MC 已连接 (%1)").arg(sess->endpoint());
            emit q->statusChanged(id, true, msg);
            if (!isLiveSession(sess) || !sess->connected)
                return;
            emit q->logMessage(id + QStringLiteral(": ") + msg);
            schedulePump(sess, 0);
        });

        QObject::connect(sock, &QTcpSocket::readyRead, q, [this, id, sock]() {
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->socket != sock)
                return;
            const std::shared_ptr<Session> sess = it->second;
            onReadyRead(sess);
        });

        QObject::connect(sock, &QTcpSocket::disconnected, q, [this, id, sock]() {
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->socket != sock)
                return;
            const std::shared_ptr<Session> sess = it->second;
            if (!sess->wantOpen)
                return;
            handleTransportLost(sess, tr("三菱 MC 连接已断开"), true);
        });

        QObject::connect(sock, &QTcpSocket::errorOccurred, q,
                         [this, id, sock](QAbstractSocket::SocketError) {
                             auto it = sessions.find(id);
                             if (it == sessions.end() || it->second->socket != sock)
                                 return;
                             const std::shared_ptr<Session> sess = it->second;
                             if (!sess->wantOpen)
                                 return;
                             const QString err = tr("三菱 MC 通信错误：%1").arg(sock->errorString());
                             handleTransportLost(sess, err, true);
                         });

        const QString connectingMsg = tr("正在连接三菱 MC (%1)…").arg(s->endpoint());
        emit q->statusChanged(id, false, connectingMsg);
        if (!isLiveSession(s) || !sockGuard || s->socket != sockGuard || !s->wantOpen)
            return;
        emit q->logMessage(id + QStringLiteral(": ") + connectingMsg);
        if (!isLiveSession(s) || !sockGuard || s->socket != sockGuard || !s->wantOpen)
            return;
        if (s->timeoutTimer)
            s->timeoutTimer->start(std::clamp(s->config.timeoutMs, 50, 60000));
        sockGuard->connectToHost(s->config.host, quint16(s->config.port));
    }

    void sendFrame(const std::shared_ptr<Session> &s, const QByteArray &frame)
    {
        if (!isLiveSession(s))
            return;
        if (frame.isEmpty()) {
            handleTransportLost(s, tr("三菱 MC 请求帧编码失败"), true);
            return;
        }
        if (!s->socket || s->socket->state() != QAbstractSocket::ConnectedState) {
            handleTransportLost(s, tr("三菱 MC 未连接，发送失败"), true);
            return;
        }
        const qint64 written = s->socket->write(frame);
        if (written != frame.size()) {
            handleTransportLost(s, tr("三菱 MC 发送失败：%1").arg(s->socket->errorString()), true);
            return;
        }
        if (s->timeoutTimer)
            s->timeoutTimer->start(std::clamp(s->config.timeoutMs, 50, 60000));
    }

    void pump(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->connected || !s->socket || s->inFlight.kind != InFlightKind::None)
            return;

        // Priority 1: queued writes always preempt periodic block reads.
        if (!s->writeQueue.isEmpty()) {
            PendingWrite pw = s->writeQueue.dequeue();
            if (pw.sessionGen != s->sessionGen) {
                emit q->writeFinished(s->id, pw.sessionGen, false, tr("三菱 MC 会话已变更，写入已取消"));
                schedulePump(s, 0);
                return;
            }
            s->inFlight = {};
            s->inFlight.sentAtMs = clock.elapsed();
            s->inFlight.write = pw;

            if (pw.point.address.wordBit >= 0) {
                // Host-side Read-Modify-Write for word-bit writes (e.g. D100.5): read 1 word first.
                Mc::ReadBlock rmwBlock;
                rmwBlock.device = pw.point.address.device;
                rmwBlock.deviceCode = pw.point.address.binaryCode;
                rmwBlock.asciiCode = pw.point.address.asciiCode;
                rmwBlock.isBit = false;
                rmwBlock.isHex = pw.point.address.isHex;
                rmwBlock.startAddress = pw.point.address.number;
                rmwBlock.count = 1;
                s->inFlight.kind = InFlightKind::WordBitRmwRead;
                s->inFlight.block = rmwBlock;
                sendFrame(s, Mc::encodeBatchReadRequest(s->config, rmwBlock));
                return;
            }

            s->inFlight.kind = InFlightKind::WriteDirect;
            if (pw.point.address.isBit) {
                sendFrame(s, Mc::encodeBatchWriteBitsRequest(s->config, pw.point.address, {pw.bitValue}));
            } else {
                sendFrame(s, Mc::encodeBatchWriteWordsRequest(s->config, pw.point.address, pw.words));
            }
            return;
        }

        // Priority 2: periodic block reads.
        if (s->blocks.isEmpty())
            return;

        const qint64 now = clock.elapsed();
        int bestIdx = -1;
        qint64 earliestDue = std::numeric_limits<qint64>::max();
        for (int i = 0; i < s->blocks.size(); ++i) {
            if (s->blocks.at(i).nextDueMs < earliestDue) {
                earliestDue = s->blocks.at(i).nextDueMs;
                bestIdx = i;
            }
        }
        if (bestIdx < 0)
            return;
        if (earliestDue > now) {
            schedulePump(s, int(std::min<qint64>(earliestDue - now, 60000)));
            return;
        }

        BlockSchedule &sched = s->blocks[bestIdx];
        const int periodMs = sched.block.periodMs > 0 ? sched.block.periodMs : s->config.periodMs;
        sched.nextDueMs = now + std::max(10, periodMs);

        s->inFlight = {};
        s->inFlight.kind = InFlightKind::ReadBlock;
        s->inFlight.sentAtMs = now;
        s->inFlight.block = sched.block;
        s->inFlight.configuredPeriodMs = periodMs;
        sendFrame(s, Mc::encodeBatchReadRequest(s->config, sched.block));
    }

    void onReadyRead(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->socket)
            return;

        while (isLiveSession(s) && s->connected && s->socket && s->socket->bytesAvailable() > 0) {
            const qsizetype remaining = Mc::MaxResponseBytes - s->rxBuffer.size();
            if (remaining <= 0) {
                handleTransportLost(s, tr("三菱 MC 接收缓冲区超过上限（64 KiB）"), true);
                return;
            }
            const QByteArray chunk = s->socket->read(remaining + 1);
            if (chunk.isEmpty())
                break;
            if (s->rxBuffer.size() + chunk.size() > Mc::MaxResponseBytes) {
                handleTransportLost(s, tr("三菱 MC 接收缓冲区超过上限（64 KiB）"), true);
                return;
            }
            s->rxBuffer.append(chunk);

            while (!s->rxBuffer.isEmpty() && isLiveSession(s) && s->connected) {
                qsizetype frameLen = 0;
                QString inspectErr;
                const Mc::FrameStatus status =
                    Mc::inspectResponse(s->config.frameType, s->rxBuffer, &frameLen, &inspectErr);
                if (status == Mc::FrameStatus::Incomplete)
                    break;
                if (status == Mc::FrameStatus::Malformed) {
                    handleTransportLost(s, inspectErr.isEmpty() ? tr("三菱 MC 响应帧格式错误") : inspectErr, true);
                    return;
                }

                const QByteArray rawFrame = s->rxBuffer.left(frameLen);
                s->rxBuffer.remove(0, frameLen);
                if (s->inFlight.kind == InFlightKind::None) {
                    emit q->logMessage(s->id + QStringLiteral(": ") + tr("忽略未请求的三菱 MC 响应帧"));
                    continue;
                }

                if (s->timeoutTimer)
                    s->timeoutTimer->stop();
                const qint64 rtt = std::max<qint64>(0, clock.elapsed() - s->inFlight.sentAtMs);

                Mc::ResponseFrame resp;
                QString decodeErr;
                const bool decodedOk = Mc::decodeResponse(s->config.frameType, rawFrame, &resp, &decodeErr);

                const InFlight current = s->inFlight;
                if (current.kind == InFlightKind::ReadBlock) {
                    s->inFlight = {};
                    if (!decodedOk) {
                        emit q->errorOccurred(s->id, decodeErr);
                        if (!isLiveSession(s))
                            return;
                        emit q->readSampled(PointReadTelemetry{QStringLiteral("mc"), s->id, s->endpoint(),
                                                               current.block.blockKey(), current.configuredPeriodMs,
                                                               rtt, false, decodeErr});
                        if (!isLiveSession(s))
                            return;
                        emitBlockBadSamples(s, current.block, QStringLiteral("bad"), decodeErr);
                    } else if (resp.endCode != 0) {
                        const QString errMsg = mcEndCodeError(resp.endCode);
                        emit q->errorOccurred(s->id, errMsg);
                        if (!isLiveSession(s))
                            return;
                        emit q->readSampled(PointReadTelemetry{QStringLiteral("mc"), s->id, s->endpoint(),
                                                               current.block.blockKey(), current.configuredPeriodMs,
                                                               rtt, false, errMsg});
                        if (!isLiveSession(s))
                            return;
                        emitBlockBadSamples(s, current.block, QStringLiteral("bad"), errMsg);
                    } else if (current.block.isBit) {
                        QList<bool> bits;
                        if (!Mc::decodeBitsFromResponse(s->config.frameType, resp.data, current.block.count, &bits,
                                                        &decodeErr)) {
                            emit q->errorOccurred(s->id, decodeErr);
                            if (!isLiveSession(s))
                                return;
                            emit q->readSampled(PointReadTelemetry{QStringLiteral("mc"), s->id, s->endpoint(),
                                                                   current.block.blockKey(),
                                                                   current.configuredPeriodMs, rtt, false, decodeErr});
                            if (!isLiveSession(s))
                                return;
                            emitBlockBadSamples(s, current.block, QStringLiteral("bad"), decodeErr);
                        } else {
                            emit q->readSampled(PointReadTelemetry{QStringLiteral("mc"), s->id, s->endpoint(),
                                                                   current.block.blockKey(),
                                                                   current.configuredPeriodMs, rtt, true, QString()});
                            if (!isLiveSession(s))
                                return;
                            const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
                            QList<PointSample> batch;
                            batch.reserve(current.block.points.size());
                            for (const Mc::Point &pt : current.block.points) {
                                const int offset = int(pt.address.number - current.block.startAddress);
                                const QVariant val = Mc::decodePointFromBits(pt, bits, offset);
                                batch.append(PointSample{QStringLiteral("mc"), s->id, pt.sampleAddress(), pt.dataType,
                                                         val,
                                                         val.isValid() ? QStringLiteral("good") : QStringLiteral("bad"),
                                                         QString(), nowUtc, s->sessionGen});
                            }
                            if (!batch.isEmpty())
                                emit q->samplesReceived(batch);
                        }
                    } else {
                        QList<quint16> words;
                        if (!Mc::decodeWordsFromResponse(s->config.frameType, resp.data, current.block.count, &words,
                                                         &decodeErr)) {
                            emit q->errorOccurred(s->id, decodeErr);
                            if (!isLiveSession(s))
                                return;
                            emit q->readSampled(PointReadTelemetry{QStringLiteral("mc"), s->id, s->endpoint(),
                                                                   current.block.blockKey(),
                                                                   current.configuredPeriodMs, rtt, false, decodeErr});
                            if (!isLiveSession(s))
                                return;
                            emitBlockBadSamples(s, current.block, QStringLiteral("bad"), decodeErr);
                        } else {
                            emit q->readSampled(PointReadTelemetry{QStringLiteral("mc"), s->id, s->endpoint(),
                                                                   current.block.blockKey(),
                                                                   current.configuredPeriodMs, rtt, true, QString()});
                            if (!isLiveSession(s))
                                return;
                            const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
                            QList<PointSample> batch;
                            batch.reserve(current.block.points.size());
                            for (const Mc::Point &pt : current.block.points) {
                                const int offset = int(pt.address.number - current.block.startAddress);
                                const QVariant val = Mc::decodePointFromWords(pt, words, offset);
                                batch.append(PointSample{QStringLiteral("mc"), s->id, pt.sampleAddress(), pt.dataType,
                                                         val,
                                                         val.isValid() ? QStringLiteral("good") : QStringLiteral("bad"),
                                                         QString(), nowUtc, s->sessionGen});
                            }
                            if (!batch.isEmpty())
                                emit q->samplesReceived(batch);
                        }
                    }
                    schedulePump(s, 0);
                    continue;
                }

                if (current.kind == InFlightKind::WordBitRmwRead) {
                    if (!decodedOk) {
                        s->inFlight = {};
                        emit q->errorOccurred(s->id, decodeErr);
                        if (!isLiveSession(s))
                            return;
                        emit q->writeFinished(s->id, current.write.sessionGen, false, decodeErr);
                        schedulePump(s, 0);
                        continue;
                    }
                    if (resp.endCode != 0) {
                        const QString errMsg = mcEndCodeError(resp.endCode);
                        s->inFlight = {};
                        emit q->errorOccurred(s->id, errMsg);
                        if (!isLiveSession(s))
                            return;
                        emit q->writeFinished(s->id, current.write.sessionGen, false, errMsg);
                        schedulePump(s, 0);
                        continue;
                    }
                    QList<quint16> words;
                    if (!Mc::decodeWordsFromResponse(s->config.frameType, resp.data, 1, &words, &decodeErr) ||
                        words.isEmpty()) {
                        s->inFlight = {};
                        emit q->errorOccurred(s->id, decodeErr);
                        if (!isLiveSession(s))
                            return;
                        emit q->writeFinished(s->id, current.write.sessionGen, false, decodeErr);
                        schedulePump(s, 0);
                        continue;
                    }
                    quint16 updated = words.first();
                    const quint16 mask = quint16(1u << current.write.point.address.wordBit);
                    if (current.write.bitValue)
                        updated = quint16(updated | mask);
                    else
                        updated = quint16(updated & ~mask);

                    // Stage 2: write modified word back without disturbing sibling bits.
                    s->inFlight.kind = InFlightKind::WordBitRmwWrite;
                    s->inFlight.sentAtMs = clock.elapsed();
                    sendFrame(s, Mc::encodeBatchWriteWordsRequest(s->config, current.write.point.address, {updated}));
                    continue;
                }

                if (current.kind == InFlightKind::WriteDirect || current.kind == InFlightKind::WordBitRmwWrite) {
                    s->inFlight = {};
                    if (!decodedOk) {
                        emit q->errorOccurred(s->id, decodeErr);
                        if (!isLiveSession(s))
                            return;
                        emit q->writeFinished(s->id, current.write.sessionGen, false, decodeErr);
                    } else if (resp.endCode != 0) {
                        const QString errMsg = mcEndCodeError(resp.endCode);
                        emit q->errorOccurred(s->id, errMsg);
                        if (!isLiveSession(s))
                            return;
                        emit q->writeFinished(s->id, current.write.sessionGen, false, errMsg);
                    } else {
                        emit q->writeFinished(s->id, current.write.sessionGen, true, QString());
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
            if (s->wantOpen && s->socket)
                handleTransportLost(s, tr("连接超时"), true);
            return;
        }
        if (s->inFlight.kind == InFlightKind::None)
            return;
        const QString err = tr("三菱 MC 响应超时 (%1 ms)").arg(s->config.timeoutMs);
        if (s->inFlight.kind == InFlightKind::ReadBlock) {
            const qint64 rtt = std::max<qint64>(0, clock.elapsed() - s->inFlight.sentAtMs);
            const Mc::ReadBlock blk = s->inFlight.block;
            const int periodMs = s->inFlight.configuredPeriodMs;
            s->inFlight = {};
            emit q->readSampled(PointReadTelemetry{QStringLiteral("mc"), s->id, s->endpoint(), blk.blockKey(), periodMs,
                                                   rtt, false, err});
            if (!isLiveSession(s))
                return;
            emitBlockBadSamples(s, blk, QStringLiteral("bad"), err);
            if (!isLiveSession(s))
                return;
        }
        // Close and reconnect on TCP timeout to avoid late responses desynchronizing the stream.
        handleTransportLost(s, err, true);
    }

    McClient *q = nullptr;
    QElapsedTimer clock;
    std::map<QString, std::shared_ptr<Session>> sessions;
    QList<PointNeed> allNeeds;
    quint64 nextSessionGen = 0;
    bool isolated = false;
};

McClient::McClient(QObject *parent) : IPointSession(parent), d(std::make_unique<Impl>(this))
{
    qRegisterMetaType<PointNeed>();
    qRegisterMetaType<PointWriteCommand>();
    qRegisterMetaType<PointSample>();
    qRegisterMetaType<PointReadTelemetry>();
}

McClient::~McClient()
{
    clear();
}

void McClient::configure(const QString &id, const QJsonObject &properties)
{
    if (d->sessions.count(id))
        remove(id);
    QString error;
    const auto cfg = Mc::config(properties, &error);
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

void McClient::open(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    const std::shared_ptr<Impl::Session> s = it->second;
    if (d->isolated) {
        s->wantOpen = false;
        emit statusChanged(id, false, tr("自检模式已隔离三菱 MC 连接"));
        return;
    }
    s->wantOpen = true;
    d->startConnect(s);
}

void McClient::close(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    const std::shared_ptr<Impl::Session> s = it->second;
    s->wantOpen = false;
    if (s->reconnectTimer)
        s->reconnectTimer->stop();
    const bool wasConnected = s->connected;
    s->connected = false;
    d->failPendingWrites(s, tr("三菱 MC 连接已关闭"));
    s->inFlight = {};
    d->resetTransport(s);
    if (wasConnected && d->isLiveSession(s))
        d->emitAllDisconnectedSamples(s);
    if (d->isLiveSession(s))
        emit statusChanged(id, false, tr("三菱 MC 未连接"));
}

void McClient::remove(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    const std::shared_ptr<Impl::Session> s = it->second;
    d->sessions.erase(it);
    s->wantOpen = false;
    s->connected = false;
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
    d->resetTransport(s);
    d->failPendingWrites(s, tr("三菱 MC 会话已移除"));
    s->inFlight = {};
}

void McClient::clear()
{
    while (!d->sessions.empty())
        remove(d->sessions.begin()->first);
    d->allNeeds.clear();
}

bool McClient::connected(const QString &id) const
{
    const auto it = d->sessions.find(id);
    return it != d->sessions.end() && it->second->connected;
}

quint64 McClient::sendSession(const QString &id) const
{
    const auto it = d->sessions.find(id);
    return (it != d->sessions.end() && it->second->connected) ? it->second->sessionGen : 0;
}

bool McClient::hasPendingWrites(const QString &id, quint64 session) const
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return false;
    const Impl::Session *s = it->second.get();
    if (!s->connected || s->sessionGen != session)
        return false;
    if ((s->inFlight.kind == Impl::InFlightKind::WriteDirect ||
         s->inFlight.kind == Impl::InFlightKind::WordBitRmwRead ||
         s->inFlight.kind == Impl::InFlightKind::WordBitRmwWrite) &&
        s->inFlight.write.sessionGen == session)
        return true;
    for (const auto &pw : s->writeQueue) {
        if (pw.sessionGen == session)
            return true;
    }
    return false;
}

void McClient::setNeeds(const QList<PointNeed> &needs)
{
    d->allNeeds = needs;
    QList<std::shared_ptr<Impl::Session>> snapshot;
    snapshot.reserve(qsizetype(d->sessions.size()));
    for (const auto &entry : d->sessions)
        snapshot.append(entry.second);
    for (const auto &s : snapshot)
        d->applyNeedsToSession(s);
}

bool McClient::write(const PointWriteCommand &command, QString *error)
{
    if (d->isolated) {
        if (error)
            *error = tr("自检模式已隔离三菱 MC 写入");
        return false;
    }
    const auto it = d->sessions.find(command.targetId);
    if (it == d->sessions.end() || !it->second->connected) {
        if (error)
            *error = tr("三菱 MC 未连接，写入未发送");
        return false;
    }
    const std::shared_ptr<Impl::Session> s = it->second;
    const auto pt = mcPointFromWrite(command, error);
    if (!pt)
        return false;
    if (!pt->isWritable()) {
        if (error)
            *error = tr("三菱 MC 只读软元件不支持写入");
        return false;
    }

    Impl::PendingWrite pw;
    pw.command = command;
    pw.point = *pt;
    pw.sessionGen = s->sessionGen;
    if (pt->isBitAccess()) {
        if (!Mc::encodePointToBool(command.value, &pw.bitValue, error))
            return false;
    } else {
        if (!Mc::encodePointToWords(*pt, command.value, &pw.words, error))
            return false;
    }

    s->writeQueue.enqueue(std::move(pw));
    d->schedulePump(s, 0);
    return true;
}

void McClient::setIsolatedMode(bool isolated)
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

} // namespace fhmi
