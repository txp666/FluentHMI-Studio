#include "comm/ads/ads_client.h"

#include "core/data_source.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QTimer>
#include <QtCore/QtEndian>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpSocket>

#include <algorithm>
#include <deque>
#include <limits>
#include <map>

namespace fhmi {

namespace {

constexpr qsizetype kMaxRxBufferBytes = Ads::MaxFramePayloadBytes + 64;
constexpr qsizetype kMaxCachedSymHandles = 256;

bool isStaleHandleError(quint32 code)
{
    return code == 0x070E || code == 0x0710 || code == 0x0711;
}

bool isServiceUnsupportedError(quint32 code)
{
    return code == 0x0700 || code == 0x0701 || code == 0x0702;
}

std::optional<Ads::Point> adsPointFromNeed(const PointNeed &need)
{
    QJsonObject obj = need.extra;
    if (!obj.contains(QStringLiteral("address")) && !need.address.isEmpty())
        obj.insert(QStringLiteral("address"), need.address);
    if (!obj.contains(QStringLiteral("dataType")) && !need.dataType.isEmpty())
        obj.insert(QStringLiteral("dataType"), need.dataType);
    if ((!obj.contains(QStringLiteral("periodMs")) || obj.value(QStringLiteral("periodMs")).toInt(0) <= 0) &&
        need.periodMs > 0)
        obj.insert(QStringLiteral("periodMs"), need.periodMs);
    return Ads::point(obj);
}

std::optional<Ads::Point> adsPointFromWrite(const PointWriteCommand &command, QString *error)
{
    QJsonObject obj = command.extra;
    if (!obj.contains(QStringLiteral("address")) && !command.address.isEmpty())
        obj.insert(QStringLiteral("address"), command.address);
    if (!obj.contains(QStringLiteral("dataType")) && !command.dataType.isEmpty())
        obj.insert(QStringLiteral("dataType"), command.dataType);
    return Ads::point(obj, error);
}

bool isAutoNetId(const QString &value)
{
    const QString trimmed = value.trimmed();
    return trimmed.isEmpty() || trimmed.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0;
}

Ads::NetId netIdFromHostAddress(const QHostAddress &addr, quint8 fifth, quint8 sixth, const Ads::NetId &fallback)
{
    bool ok = false;
    const quint32 ipv4 = addr.toIPv4Address(&ok);
    if (ok && ipv4 != 0) {
        return Ads::NetId{quint8((ipv4 >> 24) & 0xFFu), quint8((ipv4 >> 16) & 0xFFu), quint8((ipv4 >> 8) & 0xFFu),
                          quint8(ipv4 & 0xFFu), fifth, sixth};
    }
    return fallback;
}

QString formatDeviceSummary(const QString &deviceName, bool hasState, quint16 adsState, bool hasVersion, quint8 major,
                            quint8 minor, quint16 build)
{
    QStringList parts;
    if (!deviceName.trimmed().isEmpty())
        parts.append(deviceName.trimmed());
    if (hasState)
        parts.append(Ads::adsStateName(adsState).toUpper());
    if (hasVersion)
        parts.append(QStringLiteral("v%1.%2.%3").arg(major).arg(minor).arg(build));
    return parts.join(QStringLiteral(" · "));
}

} // namespace

struct AdsClient::Impl
{
    enum class InFlightKind
    {
        None,
        ProbeDeviceInfo,
        ProbeState,
        PollResolveSymHandle,
        ReadSumUp,
        ReadSingle,
        WriteResolveSymHandle,
        WriteDirect,
        ByteBitRmwRead,
        ByteBitRmwWrite,
    };

    struct PointSchedule
    {
        Ads::Point point;
        qint64 nextDueMs = 0;
        int resolveFailStreak = 0;
    };

    struct PendingWrite
    {
        PointWriteCommand command;
        Ads::Point point;
        QByteArray wireBytes;
        bool bitValue = false;
        quint64 sessionGen = 0;
        bool retriedAfterEvict = false;
    };

    struct InFlight
    {
        InFlightKind kind = InFlightKind::None;
        quint32 invokeId = 0;
        qint64 sentAtMs = 0;
        int configuredPeriodMs = 0;
        QString symbolName;
        QList<Ads::Point> readPoints;
        QList<Ads::SumUpReadItem> sumUpItems;
        PendingWrite write;
    };

    struct Session
    {
        QString id;
        Ads::Config config;
        QPointer<QTcpSocket> socket;
        QPointer<QTimer> pollTimer;
        QPointer<QTimer> timeoutTimer;
        QPointer<QTimer> reconnectTimer;
        QByteArray rxBuffer;
        QList<PointSchedule> points;
        QHash<QString, quint32> symHandles;
        QSet<quint32> pendingReleaseInvokeIds;
        std::deque<PendingWrite> writeQueue;
        InFlight inFlight;
        Ads::NetId targetNetId{};
        Ads::NetId sourceNetId{};
        quint32 nextInvokeId = 1;
        quint64 sessionGen = 0;
        bool wantOpen = false;
        bool connected = false;
        bool pointsInitialized = false;
        bool sumUpSupported = true;
        bool preferReadNext = false;
        bool needProbeDeviceInfo = false;
        bool needProbeState = false;
        bool hasDeviceVersion = false;
        bool hasDeviceState = false;
        QString deviceName;
        quint8 majorVersion = 0;
        quint8 minorVersion = 0;
        quint16 buildVersion = 0;
        quint16 adsState = 0;
        QString deviceSummary;

        QString endpoint() const { return networkEndpoint(config.host, quint16(config.port)); }
    };

    explicit Impl(AdsClient *owner) : q(owner) { clock.start(); }

    bool isLiveSession(const std::shared_ptr<Session> &s) const
    {
        if (!s)
            return false;
        const auto it = sessions.find(s->id);
        return it != sessions.end() && it->second == s;
    }

    int effectivePeriod(const Session &s, const Ads::Point &pt) const
    {
        return std::max(10, pt.periodMs > 0 ? pt.periodMs : s.config.periodMs);
    }

    void resolveNetIds(const std::shared_ptr<Session> &s)
    {
        if (isAutoNetId(s->config.targetNetId)) {
            const Ads::NetId fromConfig = Ads::deriveNetIdFromIpv4(s->config.host, 1, 1);
            QHostAddress directIp;
            if (directIp.setAddress(s->config.host.trimmed()) && directIp.protocol() == QAbstractSocket::IPv4Protocol) {
                s->targetNetId = fromConfig;
            } else if (s->socket) {
                s->targetNetId = netIdFromHostAddress(s->socket->peerAddress(), 1, 1, fromConfig);
            } else {
                s->targetNetId = fromConfig;
            }
        } else {
            Ads::NetId parsed{};
            if (Ads::parseNetId(s->config.targetNetId, &parsed))
                s->targetNetId = parsed;
            else
                s->targetNetId = Ads::deriveNetIdFromIpv4(s->config.host, 1, 1);
        }

        const Ads::NetId fallbackSource{127, 0, 0, 1, 1, 254};
        if (isAutoNetId(s->config.sourceNetId)) {
            if (s->socket)
                s->sourceNetId = netIdFromHostAddress(s->socket->localAddress(), 1, 1, fallbackSource);
            else
                s->sourceNetId = fallbackSource;
        } else {
            Ads::NetId parsed{};
            if (Ads::parseNetId(s->config.sourceNetId, &parsed))
                s->sourceNetId = parsed;
            else
                s->sourceNetId = fallbackSource;
        }
    }

    Ads::AmsHeader makeHeader(const std::shared_ptr<Session> &s, quint32 *invokeIdOut = nullptr)
    {
        quint32 inv = s->nextInvokeId++;
        if (inv == 0)
            inv = s->nextInvokeId++;
        if (invokeIdOut)
            *invokeIdOut = inv;
        Ads::AmsHeader hdr;
        hdr.targetNetId = s->targetNetId;
        hdr.targetPort = quint16(std::clamp(s->config.amsPort, 1, 65535));
        hdr.sourceNetId = s->sourceNetId;
        hdr.sourcePort = quint16(std::clamp(s->config.sourcePort, 1, 65535));
        hdr.invokeId = inv;
        return hdr;
    }

    void updateDeviceSummary(const std::shared_ptr<Session> &s)
    {
        const QString next = formatDeviceSummary(s->deviceName, s->hasDeviceState, s->adsState, s->hasDeviceVersion,
                                                 s->majorVersion, s->minorVersion, s->buildVersion);
        if (s->deviceSummary == next)
            return;
        s->deviceSummary = next;
        if (isLiveSession(s))
            emit q->deviceInfoChanged(s->id, s->deviceSummary);
    }

    void clearDeviceSummary(const std::shared_ptr<Session> &s)
    {
        s->hasDeviceVersion = false;
        s->hasDeviceState = false;
        s->deviceName.clear();
        s->majorVersion = 0;
        s->minorVersion = 0;
        s->buildVersion = 0;
        s->adsState = 0;
        if (!s->deviceSummary.isEmpty()) {
            s->deviceSummary.clear();
            if (isLiveSession(s))
                emit q->deviceInfoChanged(s->id, QString());
        }
    }

    void applyNeedsToSession(const std::shared_ptr<Session> &s)
    {
        QList<Ads::Point> nextPoints;
        QHash<QString, qsizetype> indexByKey;
        const int defaultPeriodMs = std::max(10, s->config.periodMs);
        auto effPeriod = [defaultPeriodMs](int periodMs) {
            return std::max(10, periodMs > 0 ? periodMs : defaultPeriodMs);
        };

        for (const PointNeed &need : std::as_const(allNeeds)) {
            if (need.sourceCardId != s->id)
                continue;
            if (!need.protocolId.isEmpty() && need.protocolId != QLatin1String("ads"))
                continue;
            const auto pt = adsPointFromNeed(need);
            if (!pt || !pt->isReadable())
                continue;
            const QString dedupKey = pt->sampleAddress() + QLatin1Char('|') + pt->dataType;
            const auto it = indexByKey.constFind(dedupKey);
            if (it != indexByKey.constEnd()) {
                Ads::Point &existing = nextPoints[*it];
                const int existingEff = effPeriod(existing.periodMs);
                const int incomingEff = effPeriod(pt->periodMs);
                if (incomingEff < existingEff)
                    existing.periodMs = incomingEff;
                continue;
            }
            indexByKey.insert(dedupKey, nextPoints.size());
            nextPoints.append(*pt);
        }

        bool unchanged = s->pointsInitialized && s->points.size() == nextPoints.size();
        if (unchanged) {
            for (qsizetype i = 0; i < nextPoints.size(); ++i) {
                if (s->points.at(i).point != nextPoints.at(i)) {
                    unchanged = false;
                    break;
                }
            }
        }
        if (unchanged)
            return;

        s->pointsInitialized = true;
        QHash<QString, qint64> prevDue;
        QHash<QString, int> prevFailStreak;
        for (const PointSchedule &ps : std::as_const(s->points)) {
            const QString key = ps.point.sampleAddress() + QLatin1Char('|') + ps.point.dataType;
            prevDue.insert(key, ps.nextDueMs);
            prevFailStreak.insert(key, ps.resolveFailStreak);
        }

        const qint64 now = clock.elapsed();
        s->points.clear();
        s->points.reserve(nextPoints.size());
        for (const Ads::Point &pt : std::as_const(nextPoints)) {
            PointSchedule ps;
            ps.point = pt;
            const QString key = pt.sampleAddress() + QLatin1Char('|') + pt.dataType;
            ps.resolveFailStreak = prevFailStreak.value(key, 0);
            const auto dueIt = prevDue.constFind(key);
            if (dueIt != prevDue.constEnd()) {
                const int maxClamp = ps.resolveFailStreak > 0 ? std::max(5000, effectivePeriod(*s, pt))
                                                              : effectivePeriod(*s, pt);
                ps.nextDueMs = std::min(dueIt.value(), now + maxClamp);
            } else {
                ps.nextDueMs = 0;
            }
            s->points.append(std::move(ps));
        }

        pruneUnreferencedSymHandles(s);

        if (s->connected && s->inFlight.kind == InFlightKind::None)
            schedulePump(s, 0);
    }

    void schedulePump(const std::shared_ptr<Session> &s, int delayMs)
    {
        if (!isLiveSession(s) || !s->pollTimer || !s->connected)
            return;
        s->pollTimer->start(std::max(0, delayMs));
    }

    void emitBadSamples(const std::shared_ptr<Session> &s, const QList<Ads::Point> &pts, const QString &quality,
                        const QString &detail)
    {
        if (pts.isEmpty())
            return;
        const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
        QList<PointSample> batch;
        batch.reserve(pts.size());
        for (const Ads::Point &pt : pts) {
            batch.append(PointSample{QStringLiteral("ads"), s->id, pt.sampleAddress(), pt.dataType, {}, quality, detail,
                                     nowUtc, s->sessionGen});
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
        for (const PointSchedule &ps : std::as_const(s->points)) {
            batch.append(PointSample{QStringLiteral("ads"), s->id, ps.point.sampleAddress(), ps.point.dataType, {},
                                     QStringLiteral("disconnected"), QString(), nowUtc, s->sessionGen});
        }
        emit q->samplesReceived(batch);
    }

    QList<PendingWrite> takePendingWrites(const std::shared_ptr<Session> &s)
    {
        QList<PendingWrite> pending;
        if (s->inFlight.kind == InFlightKind::WriteResolveSymHandle ||
            s->inFlight.kind == InFlightKind::WriteDirect ||
            s->inFlight.kind == InFlightKind::ByteBitRmwRead ||
            s->inFlight.kind == InFlightKind::ByteBitRmwWrite) {
            pending.append(s->inFlight.write);
        }
        while (!s->writeQueue.empty()) {
            pending.append(std::move(s->writeQueue.front()));
            s->writeQueue.pop_front();
        }
        return pending;
    }

    QSet<QString> referencedSymbols(const Session &s) const
    {
        QSet<QString> refs;
        for (const PointSchedule &ps : s.points) {
            if (ps.point.address.isSymbolic)
                refs.insert(ps.point.address.symbolName);
        }
        for (const PendingWrite &pw : s.writeQueue) {
            if (pw.point.address.isSymbolic)
                refs.insert(pw.point.address.symbolName);
        }
        if (s.inFlight.kind != InFlightKind::None) {
            if (!s.inFlight.symbolName.isEmpty())
                refs.insert(s.inFlight.symbolName);
            if (s.inFlight.write.point.address.isSymbolic && !s.inFlight.write.point.address.symbolName.isEmpty())
                refs.insert(s.inFlight.write.point.address.symbolName);
        }
        return refs;
    }

    void releaseHandlesListBestEffort(const std::shared_ptr<Session> &s, const QList<quint32> &handles,
                                      bool trackInvokeIds)
    {
        if (!s || handles.isEmpty())
            return;
        if (s->socket && s->socket->state() == QAbstractSocket::ConnectedState) {
            for (const quint32 h : handles) {
                quint32 inv = 0;
                const QByteArray frame = Ads::encodeReleaseSymHandleRequest(makeHeader(s, &inv), h);
                if (!frame.isEmpty()) {
                    if (trackInvokeIds) {
                        if (s->pendingReleaseInvokeIds.size() >= 64)
                            s->pendingReleaseInvokeIds.clear();
                        s->pendingReleaseInvokeIds.insert(inv);
                    }
                    s->socket->write(frame);
                }
            }
        }
    }

    void pruneUnreferencedSymHandles(const std::shared_ptr<Session> &s, const QString &keepSymbol = {})
    {
        if (!s || s->symHandles.isEmpty())
            return;
        const QSet<QString> refs = referencedSymbols(*s);
        QList<quint32> released;
        for (auto it = s->symHandles.begin(); it != s->symHandles.end();) {
            if (!refs.contains(it.key()) && (keepSymbol.isEmpty() || it.key() != keepSymbol)) {
                released.append(it.value());
                it = s->symHandles.erase(it);
            } else {
                ++it;
            }
        }
        if (s->connected)
            releaseHandlesListBestEffort(s, released, true);
    }

    void releaseHandlesBestEffort(const std::shared_ptr<Session> &s)
    {
        if (!s || s->symHandles.isEmpty())
            return;
        const QList<quint32> handles = s->symHandles.values();
        s->symHandles.clear();
        if (s->socket && s->socket->state() == QAbstractSocket::ConnectedState) {
            releaseHandlesListBestEffort(s, handles, false);
            s->socket->flush();
        }
    }

    void resetTransport(const std::shared_ptr<Session> &s, bool graceful = false)
    {
        if (s->pollTimer)
            s->pollTimer->stop();
        if (s->timeoutTimer)
            s->timeoutTimer->stop();
        s->rxBuffer.clear();
        s->symHandles.clear();
        s->pendingReleaseInvokeIds.clear();
        s->preferReadNext = false;
        for (PointSchedule &ps : s->points)
            ps.resolveFailStreak = 0;
        if (s->socket) {
            s->socket->disconnect(q);
            if (graceful && s->socket->state() == QAbstractSocket::ConnectedState)
                s->socket->disconnectFromHost();
            else
                s->socket->abort();
            s->socket->deleteLater();
            s->socket.clear();
        }
    }

    QString readBlockKey(const InFlight &flight) const
    {
        if (flight.kind == InFlightKind::ReadSumUp)
            return QStringLiteral("SumUp(%1)").arg(flight.readPoints.size());
        if (!flight.readPoints.isEmpty())
            return flight.readPoints.first().address.canonical;
        if (!flight.symbolName.isEmpty())
            return flight.symbolName;
        return QStringLiteral("ADS");
    }

    void handleTransportLost(const std::shared_ptr<Session> &s, const QString &reason, bool isError)
    {
        if (!s)
            return;
        const bool wasConnected = s->connected;
        const quint64 lostGen = s->sessionGen;
        const QString endpoint = s->endpoint();
        s->connected = false;
        if (s->pollTimer)
            s->pollTimer->stop();
        if (s->timeoutTimer)
            s->timeoutTimer->stop();

        std::optional<PointReadTelemetry> failedRead;
        if (s->inFlight.kind == InFlightKind::ReadSumUp || s->inFlight.kind == InFlightKind::ReadSingle ||
            s->inFlight.kind == InFlightKind::PollResolveSymHandle) {
            const qint64 rtt = std::max<qint64>(0, clock.elapsed() - s->inFlight.sentAtMs);
            failedRead = PointReadTelemetry{QStringLiteral("ads"), s->id, endpoint, readBlockKey(s->inFlight),
                                            s->inFlight.configuredPeriodMs, rtt, false, reason};
        }
        const QList<PendingWrite> failedWrites = takePendingWrites(s);
        s->inFlight = {};

        resetTransport(s, false);
        clearDeviceSummary(s);

        if (failedRead && isLiveSession(s))
            emit q->readSampled(*failedRead);
        for (const PendingWrite &pw : failedWrites)
            emit q->writeFinished(s->id, pw.sessionGen, false, reason);

        if (wasConnected && isLiveSession(s) && !s->connected && !s->socket && s->sessionGen == lostGen)
            emitAllDisconnectedSamples(s);

        if (!isLiveSession(s) || s->connected || s->socket || s->sessionGen != lostGen)
            return;
        emit q->statusChanged(s->id, false, reason);
        if (!isLiveSession(s) || s->connected || s->socket || s->sessionGen != lostGen)
            return;
        emit q->logMessage(s->id + QStringLiteral(": ") + reason);
        if (isError && isLiveSession(s) && !s->connected && !s->socket && s->sessionGen == lostGen)
            emit q->errorOccurred(s->id, reason);

        if (isLiveSession(s) && !s->connected && !s->socket && s->sessionGen == lostGen && s->wantOpen &&
            s->config.autoReconnect && !isolated && s->reconnectTimer) {
            s->reconnectTimer->start(std::clamp(s->config.reconnectIntervalMs, 200, 60000));
        }
    }

    void startConnect(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || isolated || !s->wantOpen)
            return;
        if (s->reconnectTimer)
            s->reconnectTimer->stop();
        resetTransport(s, false);
        s->connected = false;

        auto *sock = new QTcpSocket(q);
        sock->setReadBufferSize(Ads::MaxFramePayloadBytes * 2);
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
            sess->symHandles.clear();
            sess->inFlight = {};
            sess->sumUpSupported = true;
            sess->preferReadNext = false;
            sess->needProbeDeviceInfo = true;
            sess->needProbeState = true;
            clearDeviceSummary(sess);
            resolveNetIds(sess);
            for (PointSchedule &ps : sess->points) {
                ps.nextDueMs = 0;
                ps.resolveFailStreak = 0;
            }

            const QString msg = tr("倍福 ADS 已连接 (%1)").arg(sess->endpoint());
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
            handleTransportLost(sess, tr("倍福 ADS 连接已断开"), true);
        });

        QObject::connect(sock, &QTcpSocket::errorOccurred, q, [this, id, sock](QAbstractSocket::SocketError) {
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->socket != sock)
                return;
            const std::shared_ptr<Session> sess = it->second;
            if (!sess->wantOpen)
                return;
            const QString err = tr("倍福 ADS 通信错误：%1").arg(sock->errorString());
            handleTransportLost(sess, err, true);
        });

        const QString connectingMsg = tr("正在连接倍福 ADS (%1)…").arg(s->endpoint());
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
            handleTransportLost(s, tr("倍福 ADS 请求帧编码失败"), true);
            return;
        }
        if (!s->socket || s->socket->state() != QAbstractSocket::ConnectedState) {
            handleTransportLost(s, tr("倍福 ADS 未连接，发送失败"), true);
            return;
        }
        const qint64 written = s->socket->write(frame);
        if (written != frame.size()) {
            handleTransportLost(s, tr("倍福 ADS 发送失败：%1").arg(s->socket->errorString()), true);
            return;
        }
        if (s->timeoutTimer)
            s->timeoutTimer->start(std::clamp(s->config.timeoutMs, 50, 60000));
    }

    void sendWriteWithResolvedAddress(const std::shared_ptr<Session> &s, const PendingWrite &pw)
    {
        quint32 inv = 0;
        const Ads::AmsHeader hdr = makeHeader(s, &inv);
        s->inFlight = {};
        s->inFlight.invokeId = inv;
        s->inFlight.sentAtMs = clock.elapsed();
        s->inFlight.write = pw;

        if (!pw.point.address.isSymbolic && pw.point.address.bitIndex >= 0) {
            // Read-modify-write for direct byte-bit addresses (e.g. 0x4020:10.3) so sibling bits stay intact.
            s->inFlight.kind = InFlightKind::ByteBitRmwRead;
            sendFrame(s, Ads::encodeReadRequest(hdr, pw.point.address.indexGroup, pw.point.address.indexOffset, 1));
            return;
        }

        quint32 grp = pw.point.address.indexGroup;
        quint32 off = pw.point.address.indexOffset;
        if (pw.point.address.isSymbolic) {
            grp = Ads::IdxGrpSymValByHnd;
            off = s->symHandles.value(pw.point.address.symbolName, 0);
        }
        s->inFlight.kind = InFlightKind::WriteDirect;
        sendFrame(s, Ads::encodeWriteRequest(hdr, grp, off, pw.wireBytes));
    }

    void pump(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->connected || !s->socket || s->inFlight.kind != InFlightKind::None)
            return;

        // Priority 0: initial device info & state handshake probes on TCP connect.
        if (s->needProbeDeviceInfo) {
            quint32 inv = 0;
            const Ads::AmsHeader hdr = makeHeader(s, &inv);
            s->inFlight = {};
            s->inFlight.kind = InFlightKind::ProbeDeviceInfo;
            s->inFlight.invokeId = inv;
            s->inFlight.sentAtMs = clock.elapsed();
            sendFrame(s, Ads::encodeReadDeviceInfoRequest(hdr));
            return;
        }
        if (s->needProbeState) {
            quint32 inv = 0;
            const Ads::AmsHeader hdr = makeHeader(s, &inv);
            s->inFlight = {};
            s->inFlight.kind = InFlightKind::ProbeState;
            s->inFlight.invokeId = inv;
            s->inFlight.sentAtMs = clock.elapsed();
            sendFrame(s, Ads::encodeReadStateRequest(hdr));
            return;
        }

        // Priority 1: serialized writes always preempt periodic polling.
        if (!s->writeQueue.empty()) {
            PendingWrite pw = std::move(s->writeQueue.front());
            s->writeQueue.pop_front();
            if (pw.sessionGen != s->sessionGen) {
                emit q->writeFinished(s->id, pw.sessionGen, false, tr("倍福 ADS 会话已变更，写入已取消"));
                schedulePump(s, 0);
                return;
            }
            if (pw.point.address.isSymbolic && !s->symHandles.contains(pw.point.address.symbolName)) {
                quint32 inv = 0;
                const Ads::AmsHeader hdr = makeHeader(s, &inv);
                s->inFlight = {};
                s->inFlight.kind = InFlightKind::WriteResolveSymHandle;
                s->inFlight.invokeId = inv;
                s->inFlight.sentAtMs = clock.elapsed();
                s->inFlight.symbolName = pw.point.address.symbolName;
                s->inFlight.write = std::move(pw);
                sendFrame(s, Ads::encodeGetSymHandleRequest(hdr, s->inFlight.symbolName));
                return;
            }
            sendWriteWithResolvedAddress(s, pw);
            return;
        }

        // Priority 2: periodic polling (symbol handle resolution -> SumUp batch or single read).
        if (s->points.isEmpty())
            return;

        const qint64 now = clock.elapsed();
        qint64 earliestDue = std::numeric_limits<qint64>::max();
        QList<int> dueIndices;
        for (int i = 0; i < s->points.size(); ++i) {
            const qint64 due = s->points.at(i).nextDueMs;
            if (due < earliestDue)
                earliestDue = due;
            if (due <= now)
                dueIndices.append(i);
        }

        if (dueIndices.isEmpty()) {
            schedulePump(s, int(std::min<qint64>(std::max<qint64>(1, earliestDue - now), 60000)));
            return;
        }

        std::stable_sort(dueIndices.begin(), dueIndices.end(),
                         [&s](int a, int b) { return s->points.at(a).nextDueMs < s->points.at(b).nextDueMs; });

        // Partition due points into ready-to-read vs unresolved symbols so missing symbols can never starve reads.
        QList<int> dueReadyIndices;
        QList<int> dueUnresolvedIndices;
        dueReadyIndices.reserve(dueIndices.size());
        for (const int idx : dueIndices) {
            const Ads::Point &pt = s->points.at(idx).point;
            if (pt.address.isSymbolic && !s->symHandles.contains(pt.address.symbolName))
                dueUnresolvedIndices.append(idx);
            else
                dueReadyIndices.append(idx);
        }

        const bool runResolve =
            !dueUnresolvedIndices.isEmpty() &&
            (dueReadyIndices.isEmpty() ||
             (!s->preferReadNext &&
              s->points.at(dueUnresolvedIndices.first()).nextDueMs < s->points.at(dueReadyIndices.first()).nextDueMs));

        if (runResolve) {
            s->preferReadNext = true;
            const Ads::Point &pt = s->points.at(dueUnresolvedIndices.first()).point;
            quint32 inv = 0;
            const Ads::AmsHeader hdr = makeHeader(s, &inv);
            s->inFlight = {};
            s->inFlight.kind = InFlightKind::PollResolveSymHandle;
            s->inFlight.invokeId = inv;
            s->inFlight.sentAtMs = now;
            s->inFlight.symbolName = pt.address.symbolName;
            s->inFlight.configuredPeriodMs = effectivePeriod(*s, pt);
            for (int j = 0; j < s->points.size(); ++j) {
                const Ads::Point &cand = s->points.at(j).point;
                if (cand.address.isSymbolic && cand.address.symbolName == pt.address.symbolName) {
                    s->inFlight.readPoints.append(cand);
                    s->inFlight.configuredPeriodMs =
                        std::min(s->inFlight.configuredPeriodMs, effectivePeriod(*s, cand));
                }
            }
            sendFrame(s, Ads::encodeGetSymHandleRequest(hdr, pt.address.symbolName));
            return;
        }

        s->preferReadNext = false;

        // Build ready read batch up to Ads::MaxSumUpPoints.
        QList<int> batchIndices;
        QList<Ads::Point> batchPoints;
        QList<Ads::SumUpReadItem> sumUpItems;
        quint64 sumUpReadBytes = 0;
        int minPeriodMs = std::numeric_limits<int>::max();

        const int maxCount = s->sumUpSupported ? Ads::MaxSumUpPoints : 1;
        for (const int idx : dueReadyIndices) {
            if (batchIndices.size() >= maxCount)
                break;
            const Ads::Point &pt = s->points.at(idx).point;
            const quint32 readLen = pt.wireByteSize();
            if (!batchIndices.isEmpty() && sumUpReadBytes + 4ULL + quint64(readLen) > quint64(Ads::MaxFramePayloadBytes - 64))
                break;

            Ads::SumUpReadItem item;
            if (pt.address.isSymbolic) {
                item.indexGroup = Ads::IdxGrpSymValByHnd;
                item.indexOffset = s->symHandles.value(pt.address.symbolName);
            } else {
                item.indexGroup = pt.address.indexGroup;
                item.indexOffset = pt.address.indexOffset;
            }
            item.readLength = readLen;

            batchIndices.append(idx);
            batchPoints.append(pt);
            sumUpItems.append(item);
            sumUpReadBytes += 4ULL + quint64(readLen);
            minPeriodMs = std::min(minPeriodMs, effectivePeriod(*s, pt));
        }

        if (batchIndices.isEmpty())
            return;

        for (const int idx : batchIndices) {
            PointSchedule &ps = s->points[idx];
            ps.nextDueMs = now + effectivePeriod(*s, ps.point);
        }

        quint32 inv = 0;
        const Ads::AmsHeader hdr = makeHeader(s, &inv);
        s->inFlight = {};
        s->inFlight.invokeId = inv;
        s->inFlight.sentAtMs = now;
        s->inFlight.configuredPeriodMs = minPeriodMs;
        s->inFlight.readPoints = batchPoints;

        if (s->sumUpSupported && sumUpItems.size() >= 2) {
            s->inFlight.kind = InFlightKind::ReadSumUp;
            s->inFlight.sumUpItems = sumUpItems;
            sendFrame(s, Ads::encodeSumUpReadRequest(hdr, sumUpItems));
        } else {
            s->inFlight.kind = InFlightKind::ReadSingle;
            const Ads::SumUpReadItem &item = sumUpItems.first();
            sendFrame(s, Ads::encodeReadRequest(hdr, item.indexGroup, item.indexOffset, item.readLength));
        }
    }

    void onReadyRead(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->socket)
            return;

        while (isLiveSession(s) && s->connected && s->socket && s->socket->bytesAvailable() > 0) {
            const qsizetype remaining = kMaxRxBufferBytes - s->rxBuffer.size();
            if (remaining <= 0) {
                handleTransportLost(s, tr("倍福 ADS 接收缓冲区超过上限"), true);
                return;
            }
            const QByteArray chunk = s->socket->read(remaining + 1);
            if (chunk.isEmpty())
                break;
            if (s->rxBuffer.size() + chunk.size() > kMaxRxBufferBytes) {
                handleTransportLost(s, tr("倍福 ADS 接收缓冲区超过上限"), true);
                return;
            }
            s->rxBuffer.append(chunk);

            while (!s->rxBuffer.isEmpty() && isLiveSession(s) && s->connected) {
                Ads::ParsedFrame frame;
                QString inspectErr;
                const Ads::FrameStatus status = Ads::inspectAmsTcpFrame(s->rxBuffer, &frame, &inspectErr);
                if (status == Ads::FrameStatus::Incomplete)
                    break;
                if (status == Ads::FrameStatus::Malformed) {
                    handleTransportLost(s, inspectErr.isEmpty() ? tr("倍福 ADS 响应帧格式错误") : inspectErr, true);
                    return;
                }

                s->rxBuffer.remove(0, frame.consumedBytes);

                const bool isResponse = (frame.header.stateFlags & 0x0001u) != 0;
                if (isResponse && s->pendingReleaseInvokeIds.remove(frame.header.invokeId))
                    continue;
                if (!isResponse || s->inFlight.kind == InFlightKind::None ||
                    frame.header.invokeId != s->inFlight.invokeId) {
                    emit q->logMessage(s->id + QStringLiteral(": ") + tr("忽略未匹配的倍福 ADS 响应帧"));
                    continue;
                }

                if (s->timeoutTimer)
                    s->timeoutTimer->stop();
                const qint64 rtt = std::max<qint64>(0, clock.elapsed() - s->inFlight.sentAtMs);
                const InFlight current = s->inFlight;
                s->inFlight = {};

                handleResponseFrame(s, current, frame, rtt);
                if (!isLiveSession(s) || !s->connected)
                    return;
            }
        }
    }

    void handleResponseFrame(const std::shared_ptr<Session> &s, const InFlight &current, const Ads::ParsedFrame &frame,
                             qint64 rtt)
    {
        const quint32 amsErr = frame.header.errorCode;

        if (current.kind == InFlightKind::ProbeDeviceInfo) {
            s->needProbeDeviceInfo = false;
            if (amsErr == 0) {
                quint32 adsRes = 0;
                QString name;
                quint8 major = 0;
                quint8 minor = 0;
                quint16 build = 0;
                if (Ads::decodeReadDeviceInfoResponse(frame.data, &adsRes, &name, &major, &minor, &build) &&
                    adsRes == 0) {
                    s->deviceName = name;
                    s->majorVersion = major;
                    s->minorVersion = minor;
                    s->buildVersion = build;
                    s->hasDeviceVersion = true;
                    updateDeviceSummary(s);
                }
            }
            schedulePump(s, 0);
            return;
        }

        if (current.kind == InFlightKind::ProbeState) {
            s->needProbeState = false;
            if (amsErr == 0) {
                quint32 adsRes = 0;
                quint16 adsState = 0;
                quint16 devState = 0;
                if (Ads::decodeReadStateResponse(frame.data, &adsRes, &adsState, &devState) && adsRes == 0) {
                    s->adsState = adsState;
                    s->hasDeviceState = true;
                    updateDeviceSummary(s);
                }
            }
            schedulePump(s, 0);
            return;
        }

        if (current.kind == InFlightKind::PollResolveSymHandle) {
            quint32 adsRes = 0;
            QByteArray payload;
            QString decodeErr;
            const bool decoded = (amsErr == 0) && Ads::decodeReadWriteResponse(frame.data, &adsRes, &payload, &decodeErr);
            const quint32 errCode = amsErr != 0 ? amsErr : adsRes;

            if (decoded && errCode == 0 && payload.size() >= 4) {
                const quint32 handle = qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(payload.constData()));
                s->symHandles.insert(current.symbolName, handle);
                for (PointSchedule &ps : s->points) {
                    if (ps.point.address.isSymbolic && ps.point.address.symbolName == current.symbolName)
                        ps.resolveFailStreak = 0;
                }
                schedulePump(s, 0);
                return;
            }

            const QString errMsg =
                errCode != 0 ? Ads::adsErrorString(errCode)
                             : (decodeErr.isEmpty() ? tr("获取倍福 ADS 符号句柄失败：%1").arg(current.symbolName)
                                                    : decodeErr);
            const qint64 now = clock.elapsed();
            for (PointSchedule &ps : s->points) {
                if (ps.point.address.isSymbolic && ps.point.address.symbolName == current.symbolName) {
                    ps.resolveFailStreak = std::min(ps.resolveFailStreak + 1, 16);
                    const int basePeriod = effectivePeriod(*s, ps.point);
                    const int backoffCap = std::max(5000, basePeriod);
                    const int stepBase = std::max(basePeriod, 200);
                    const int shift = std::min(ps.resolveFailStreak - 1, 5);
                    const int backoffMs =
                        int(std::min<qint64>(backoffCap, qint64(stepBase) * (1LL << shift)));
                    ps.nextDueMs = now + backoffMs;
                }
            }
            emit q->errorOccurred(s->id, errMsg);
            if (!isLiveSession(s))
                return;
            emit q->readSampled(PointReadTelemetry{QStringLiteral("ads"), s->id, s->endpoint(), current.symbolName,
                                                   current.configuredPeriodMs, rtt, false, errMsg});
            if (!isLiveSession(s))
                return;
            emitBadSamples(s, current.readPoints, QStringLiteral("bad"), errMsg);
            schedulePump(s, 0);
            return;
        }

        if (current.kind == InFlightKind::ReadSumUp) {
            quint32 topAdsRes = 0;
            QList<Ads::SumUpReadResultItem> results;
            QString decodeErr;
            const bool decoded =
                (amsErr == 0) && Ads::decodeSumUpReadResponse(frame.data, current.sumUpItems, &topAdsRes, &results, &decodeErr);
            const quint32 topErr = amsErr != 0 ? amsErr : topAdsRes;

            if (topErr != 0 && isServiceUnsupportedError(topErr)) {
                s->sumUpSupported = false;
                QSet<QString> batchKeys;
                batchKeys.reserve(current.readPoints.size());
                for (const Ads::Point &pt : current.readPoints)
                    batchKeys.insert(pt.sampleAddress() + QLatin1Char('|') + pt.dataType);
                for (PointSchedule &ps : s->points) {
                    if (batchKeys.contains(ps.point.sampleAddress() + QLatin1Char('|') + ps.point.dataType))
                        ps.nextDueMs = 0;
                }
                emit q->logMessage(s->id + QStringLiteral(": ") +
                                   tr("设备不支持 SumUpRead (0xF080)，已自动回退单点读取"));
                schedulePump(s, 0);
                return;
            }

            const QString blkKey = readBlockKey(current);
            if (!decoded || topErr != 0) {
                const QString errMsg = topErr != 0 ? Ads::adsErrorString(topErr) : decodeErr;
                emit q->errorOccurred(s->id, errMsg);
                if (!isLiveSession(s))
                    return;
                emit q->readSampled(PointReadTelemetry{QStringLiteral("ads"), s->id, s->endpoint(), blkKey,
                                                       current.configuredPeriodMs, rtt, false, errMsg});
                if (!isLiveSession(s))
                    return;
                emitBadSamples(s, current.readPoints, QStringLiteral("bad"), errMsg);
                schedulePump(s, 0);
                return;
            }

            const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
            QList<PointSample> sampleBatch;
            sampleBatch.reserve(current.readPoints.size());
            QString firstItemErr;
            for (qsizetype i = 0; i < current.readPoints.size() && i < results.size(); ++i) {
                const Ads::Point &pt = current.readPoints.at(i);
                const Ads::SumUpReadResultItem &item = results.at(i);
                if (item.adsResult != 0) {
                    if (pt.address.isSymbolic && isStaleHandleError(item.adsResult))
                        s->symHandles.remove(pt.address.symbolName);
                    const QString itemErr = Ads::adsErrorString(item.adsResult);
                    if (firstItemErr.isEmpty())
                        firstItemErr = itemErr;
                    sampleBatch.append(PointSample{QStringLiteral("ads"), s->id, pt.sampleAddress(), pt.dataType, {},
                                                   QStringLiteral("bad"), itemErr, nowUtc, s->sessionGen});
                    continue;
                }
                QVariant val;
                QString decErr;
                if (Ads::decodeBytes(pt, item.data, &val, &decErr)) {
                    sampleBatch.append(PointSample{QStringLiteral("ads"), s->id, pt.sampleAddress(), pt.dataType, val,
                                                   QStringLiteral("good"), QString(), nowUtc, s->sessionGen});
                } else {
                    if (firstItemErr.isEmpty())
                        firstItemErr = decErr;
                    sampleBatch.append(PointSample{QStringLiteral("ads"), s->id, pt.sampleAddress(), pt.dataType, {},
                                                   QStringLiteral("bad"), decErr, nowUtc, s->sessionGen});
                }
            }

            emit q->readSampled(PointReadTelemetry{QStringLiteral("ads"), s->id, s->endpoint(), blkKey,
                                                   current.configuredPeriodMs, rtt, firstItemErr.isEmpty(),
                                                   firstItemErr});
            if (!isLiveSession(s))
                return;
            if (!sampleBatch.isEmpty())
                emit q->samplesReceived(sampleBatch);
            schedulePump(s, 0);
            return;
        }

        if (current.kind == InFlightKind::ReadSingle) {
            const Ads::Point &pt = current.readPoints.first();
            const QString blkKey = pt.address.canonical;
            quint32 adsRes = 0;
            QByteArray payload;
            QString decodeErr;
            const bool decoded = (amsErr == 0) && Ads::decodeReadResponse(frame.data, &adsRes, &payload, &decodeErr);
            const quint32 errCode = amsErr != 0 ? amsErr : adsRes;

            if (!decoded || errCode != 0) {
                if (errCode != 0 && pt.address.isSymbolic && isStaleHandleError(errCode))
                    s->symHandles.remove(pt.address.symbolName);
                const QString errMsg = errCode != 0 ? Ads::adsErrorString(errCode) : decodeErr;
                emit q->errorOccurred(s->id, errMsg);
                if (!isLiveSession(s))
                    return;
                emit q->readSampled(PointReadTelemetry{QStringLiteral("ads"), s->id, s->endpoint(), blkKey,
                                                       current.configuredPeriodMs, rtt, false, errMsg});
                if (!isLiveSession(s))
                    return;
                emitBadSamples(s, current.readPoints, QStringLiteral("bad"), errMsg);
                schedulePump(s, 0);
                return;
            }

            QVariant val;
            QString decErr;
            const bool valOk = Ads::decodeBytes(pt, payload, &val, &decErr);
            emit q->readSampled(PointReadTelemetry{QStringLiteral("ads"), s->id, s->endpoint(), blkKey,
                                                   current.configuredPeriodMs, rtt, valOk, decErr});
            if (!isLiveSession(s))
                return;
            const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
            emit q->samplesReceived({PointSample{QStringLiteral("ads"), s->id, pt.sampleAddress(), pt.dataType,
                                                 valOk ? val : QVariant(),
                                                 valOk ? QStringLiteral("good") : QStringLiteral("bad"),
                                                 valOk ? QString() : decErr, nowUtc, s->sessionGen}});
            schedulePump(s, 0);
            return;
        }

        if (current.kind == InFlightKind::WriteResolveSymHandle) {
            quint32 adsRes = 0;
            QByteArray payload;
            QString decodeErr;
            const bool decoded = (amsErr == 0) && Ads::decodeReadWriteResponse(frame.data, &adsRes, &payload, &decodeErr);
            const quint32 errCode = amsErr != 0 ? amsErr : adsRes;

            if (decoded && errCode == 0 && payload.size() >= 4) {
                const quint32 handle = qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(payload.constData()));
                if (s->symHandles.size() >= kMaxCachedSymHandles && !s->symHandles.contains(current.symbolName))
                    pruneUnreferencedSymHandles(s, current.symbolName);
                s->symHandles.insert(current.symbolName, handle);
                for (PointSchedule &ps : s->points) {
                    if (ps.point.address.isSymbolic && ps.point.address.symbolName == current.symbolName)
                        ps.resolveFailStreak = 0;
                }
                sendWriteWithResolvedAddress(s, current.write);
                return;
            }

            const QString errMsg =
                errCode != 0 ? Ads::adsErrorString(errCode)
                             : (decodeErr.isEmpty() ? tr("获取倍福 ADS 符号句柄失败：%1").arg(current.symbolName)
                                                    : decodeErr);
            emit q->errorOccurred(s->id, errMsg);
            if (!isLiveSession(s))
                return;
            emit q->writeFinished(s->id, current.write.sessionGen, false, errMsg);
            schedulePump(s, 0);
            return;
        }

        if (current.kind == InFlightKind::ByteBitRmwRead) {
            quint32 adsRes = 0;
            QByteArray payload;
            QString decodeErr;
            const bool decoded = (amsErr == 0) && Ads::decodeReadResponse(frame.data, &adsRes, &payload, &decodeErr);
            const quint32 errCode = amsErr != 0 ? amsErr : adsRes;

            if (!decoded || errCode != 0 || payload.isEmpty()) {
                const QString errMsg = errCode != 0 ? Ads::adsErrorString(errCode)
                                                    : (decodeErr.isEmpty() ? tr("倍福 ADS 位写前回读失败") : decodeErr);
                emit q->errorOccurred(s->id, errMsg);
                if (!isLiveSession(s))
                    return;
                emit q->writeFinished(s->id, current.write.sessionGen, false, errMsg);
                schedulePump(s, 0);
                return;
            }

            quint8 updated = static_cast<quint8>(payload.at(0));
            const quint8 mask = static_cast<quint8>(1u << current.write.point.address.bitIndex);
            if (current.write.bitValue)
                updated = static_cast<quint8>(updated | mask);
            else
                updated = static_cast<quint8>(updated & ~mask);

            quint32 inv = 0;
            const Ads::AmsHeader hdr = makeHeader(s, &inv);
            s->inFlight = {};
            s->inFlight.kind = InFlightKind::ByteBitRmwWrite;
            s->inFlight.invokeId = inv;
            s->inFlight.sentAtMs = clock.elapsed();
            s->inFlight.write = current.write;
            sendFrame(s, Ads::encodeWriteRequest(hdr, current.write.point.address.indexGroup,
                                                 current.write.point.address.indexOffset,
                                                 QByteArray(1, static_cast<char>(updated))));
            return;
        }

        if (current.kind == InFlightKind::WriteDirect || current.kind == InFlightKind::ByteBitRmwWrite) {
            quint32 adsRes = 0;
            QString decodeErr;
            const bool decoded = (amsErr == 0) && Ads::decodeWriteResponse(frame.data, &adsRes, &decodeErr);
            const quint32 errCode = amsErr != 0 ? amsErr : adsRes;

            if (errCode != 0 && current.write.point.address.isSymbolic && isStaleHandleError(errCode)) {
                s->symHandles.remove(current.write.point.address.symbolName);
                if (!current.write.retriedAfterEvict) {
                    PendingWrite retryWrite = current.write;
                    retryWrite.retriedAfterEvict = true;
                    s->writeQueue.push_front(std::move(retryWrite));
                    schedulePump(s, 0);
                    return;
                }
            }

            if (!decoded || errCode != 0) {
                const QString errMsg = errCode != 0 ? Ads::adsErrorString(errCode) : decodeErr;
                emit q->errorOccurred(s->id, errMsg);
                if (!isLiveSession(s))
                    return;
                emit q->writeFinished(s->id, current.write.sessionGen, false, errMsg);
            } else {
                emit q->writeFinished(s->id, current.write.sessionGen, true, QString());
            }
            schedulePump(s, 0);
            return;
        }
    }

    void onTimeout(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s))
            return;
        if (!s->connected) {
            if (s->wantOpen && s->socket)
                handleTransportLost(s, tr("倍福 ADS 连接超时"), true);
            return;
        }
        if (s->inFlight.kind == InFlightKind::None)
            return;

        const quint64 gen = s->sessionGen;
        const QString err = tr("倍福 ADS 响应超时 (%1 ms)").arg(s->config.timeoutMs);
        if (s->inFlight.kind == InFlightKind::ReadSumUp || s->inFlight.kind == InFlightKind::ReadSingle ||
            s->inFlight.kind == InFlightKind::PollResolveSymHandle) {
            const qint64 rtt = std::max<qint64>(0, clock.elapsed() - s->inFlight.sentAtMs);
            const QString key = readBlockKey(s->inFlight);
            const int periodMs = s->inFlight.configuredPeriodMs;
            const QList<Ads::Point> pts = s->inFlight.readPoints;
            s->inFlight = {};
            emit q->readSampled(PointReadTelemetry{QStringLiteral("ads"), s->id, s->endpoint(), key, periodMs, rtt,
                                                   false, err});
            if (!isLiveSession(s) || !s->connected || s->sessionGen != gen)
                return;
            emitBadSamples(s, pts, QStringLiteral("bad"), err);
            if (!isLiveSession(s) || !s->connected || s->sessionGen != gen)
                return;
        }
        handleTransportLost(s, err, true);
    }

    AdsClient *q = nullptr;
    QElapsedTimer clock;
    std::map<QString, std::shared_ptr<Session>> sessions;
    QList<PointNeed> allNeeds;
    quint64 nextSessionGen = 0;
    bool isolated = false;
};

AdsClient::AdsClient(QObject *parent) : IPointSession(parent), d(std::make_unique<Impl>(this))
{
    qRegisterMetaType<PointNeed>();
    qRegisterMetaType<PointWriteCommand>();
    qRegisterMetaType<PointSample>();
    qRegisterMetaType<PointReadTelemetry>();
}

AdsClient::~AdsClient()
{
    clear();
}

void AdsClient::configure(const QString &id, const QJsonObject &properties)
{
    if (d->sessions.count(id))
        remove(id);
    QString error;
    const auto cfg = Ads::config(properties, &error);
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

void AdsClient::open(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    const std::shared_ptr<Impl::Session> s = it->second;
    if (d->isolated) {
        s->wantOpen = false;
        emit statusChanged(id, false, tr("自检模式已隔离倍福 ADS 连接"));
        return;
    }
    s->wantOpen = true;
    d->startConnect(s);
}

void AdsClient::close(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    const std::shared_ptr<Impl::Session> s = it->second;
    const quint64 closedGen = s->sessionGen;
    s->wantOpen = false;
    if (s->reconnectTimer)
        s->reconnectTimer->stop();
    const bool wasConnected = s->connected;
    s->connected = false;

    const QString closeReason = tr("倍福 ADS 连接已关闭");
    const QList<Impl::PendingWrite> failedWrites = d->takePendingWrites(s);
    s->inFlight = {};

    d->releaseHandlesBestEffort(s);
    d->resetTransport(s, true);
    d->clearDeviceSummary(s);

    for (const Impl::PendingWrite &pw : failedWrites)
        emit writeFinished(s->id, pw.sessionGen, false, closeReason);

    if (wasConnected && d->isLiveSession(s) && !s->connected && !s->socket && s->sessionGen == closedGen)
        d->emitAllDisconnectedSamples(s);
    if (d->isLiveSession(s) && !s->connected && !s->socket && s->sessionGen == closedGen)
        emit statusChanged(id, false, tr("倍福 ADS 未连接"));
}

void AdsClient::remove(const QString &id)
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
    const QList<Impl::PendingWrite> failedWrites = d->takePendingWrites(s);
    s->inFlight = {};
    d->releaseHandlesBestEffort(s);
    d->resetTransport(s, true);
    const QString removeReason = tr("倍福 ADS 会话已移除");
    for (const Impl::PendingWrite &pw : failedWrites)
        emit writeFinished(s->id, pw.sessionGen, false, removeReason);
}

void AdsClient::clear()
{
    while (!d->sessions.empty())
        remove(d->sessions.begin()->first);
    d->allNeeds.clear();
}

bool AdsClient::connected(const QString &id) const
{
    const auto it = d->sessions.find(id);
    return it != d->sessions.end() && it->second->connected;
}

quint64 AdsClient::sendSession(const QString &id) const
{
    const auto it = d->sessions.find(id);
    return (it != d->sessions.end() && it->second->connected) ? it->second->sessionGen : 0;
}

bool AdsClient::hasPendingWrites(const QString &id, quint64 session) const
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return false;
    const Impl::Session *s = it->second.get();
    if (!s->connected || s->sessionGen != session)
        return false;
    if ((s->inFlight.kind == Impl::InFlightKind::WriteResolveSymHandle ||
         s->inFlight.kind == Impl::InFlightKind::WriteDirect ||
         s->inFlight.kind == Impl::InFlightKind::ByteBitRmwRead ||
         s->inFlight.kind == Impl::InFlightKind::ByteBitRmwWrite) &&
        s->inFlight.write.sessionGen == session)
        return true;
    for (const auto &pw : s->writeQueue) {
        if (pw.sessionGen == session)
            return true;
    }
    return false;
}

void AdsClient::setNeeds(const QList<PointNeed> &needs)
{
    d->allNeeds = needs;
    QList<std::shared_ptr<Impl::Session>> snapshot;
    snapshot.reserve(qsizetype(d->sessions.size()));
    for (const auto &entry : d->sessions)
        snapshot.append(entry.second);
    for (const auto &s : snapshot)
        d->applyNeedsToSession(s);
}

bool AdsClient::write(const PointWriteCommand &command, QString *error)
{
    if (d->isolated) {
        if (error)
            *error = tr("自检模式已隔离倍福 ADS 写入");
        return false;
    }
    const auto it = d->sessions.find(command.targetId);
    if (it == d->sessions.end() || !it->second->connected) {
        if (error)
            *error = tr("倍福 ADS 未连接，写入未发送");
        return false;
    }
    const std::shared_ptr<Impl::Session> s = it->second;
    const auto pt = adsPointFromWrite(command, error);
    if (!pt)
        return false;
    if (!pt->isWritable()) {
        if (error)
            *error = tr("倍福 ADS 只读点位不支持写入");
        return false;
    }

    QByteArray wireBytes;
    if (!Ads::encodeValue(*pt, command.value, &wireBytes, error))
        return false;

    Impl::PendingWrite pw;
    pw.command = command;
    pw.point = *pt;
    pw.wireBytes = std::move(wireBytes);
    pw.bitValue = !pw.wireBytes.isEmpty() && pw.wireBytes.at(0) != 0;
    pw.sessionGen = s->sessionGen;

    s->writeQueue.push_back(std::move(pw));
    d->schedulePump(s, 0);
    return true;
}

void AdsClient::setIsolatedMode(bool isolated)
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

QString AdsClient::deviceSummary(const QString &connectionId) const
{
    const auto it = d->sessions.find(connectionId);
    return it != d->sessions.end() ? it->second->deviceSummary : QString();
}

} // namespace fhmi
