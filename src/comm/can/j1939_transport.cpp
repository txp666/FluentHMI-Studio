#include "comm/can/j1939_transport.h"

#include <QtCore/QPointer>

#include <algorithm>
#include <utility>

namespace fhmi {
namespace {

constexpr int PassiveTimeoutMs = 1500;
constexpr int T1Ms = 750;
constexpr int T3Ms = 1250;
constexpr int T4Ms = 1050;
constexpr quint8 TimeoutReason = 0x03;
constexpr quint8 SequenceReason = 0x04;

quint16 sessionKey(quint8 sa, quint8 da) { return (quint16(sa) << 8) | da; }
quint8 source(quint16 key) { return quint8(key >> 8); }
quint8 destination(quint16 key) { return quint8(key); }

int bytesAnnounced(const QByteArray &data) { return quint8(data[1]) | (int(quint8(data[2])) << 8); }
int packetCount(int bytes) { return (bytes + 6) / 7; }

CanFrame wireFrame(quint32 pgn, quint8 sa, quint8 da)
{
    CanFrame frame;
    frame.id = J1939::makeId(7, pgn, da, sa);
    frame.extended = true;
    frame.data = QByteArray(8, char(0xFF));
    return frame;
}

CanFrame controlFrame(quint8 control, quint8 sa, quint8 da, quint32 pgn)
{
    CanFrame frame = wireFrame(J1939::TpCmPgn, sa, da);
    frame.data[0] = char(control);
    J1939::writePgn(frame.data.data() + 5, pgn);
    return frame;
}

CanFrame announceFrame(quint8 control, quint8 sa, quint8 da, quint32 pgn, int bytes, int packets)
{
    CanFrame frame = controlFrame(control, sa, da, pgn);
    frame.data[1] = char(bytes & 0xFF);
    frame.data[2] = char(bytes >> 8);
    frame.data[3] = char(packets);
    return frame;
}

CanFrame abortFrame(quint8 sa, quint8 da, quint32 pgn, quint8 reason)
{
    CanFrame frame = controlFrame(J1939::CmAbort, sa, da, pgn);
    frame.data[1] = char(reason);
    return frame;
}

} // namespace

J1939Transport::J1939Transport(WireSender send, IdResolver resolveId, Clock now, QObject *parent)
    : QObject(parent), m_send(std::move(send)), m_resolveId(std::move(resolveId)), m_now(std::move(now)),
      m_timer(new QTimer(this))
{
    m_timer->setSingleShot(true);
    m_timer->setTimerType(Qt::PreciseTimer);
    connect(m_timer, &QTimer::timeout, this, &J1939Transport::processTimers);
}

void J1939Transport::configure(const CanSettings &settings)
{
    reset();
    m_enabled = settings.isJ1939Tp();
    m_listenOnly = settings.listenOnly;
    m_intervalMs = std::clamp(settings.effectiveTpIntervalMs(), 0, 200);
    m_localAddress = J1939::parseNodeAddress(settings.localAddress);
}

void J1939Transport::reset()
{
    ++m_generation;
    m_timer->stop();
    m_rx.clear();
    m_tx.clear();
}

void J1939Transport::cancel(const QString &reason)
{
    const auto sessions = std::exchange(m_tx, {});
    reset();
    const QPointer<J1939Transport> alive(this);
    const auto generation = m_generation;
    for (const auto &session : sessions) {
        emit transmitFinished(session.frame, reason);
        if (!alive || m_generation != generation)
            return;
    }
}

quint8 J1939Transport::transmitSource(quint32 id) const
{
    const quint8 sa = J1939::unpack(id).sa;
    return sa == J1939::NullAddress ? m_localAddress.value_or(sa) : sa;
}

bool J1939Transport::canTransmit(const CanFrame &frame, QString *error) const
{
    const auto reject = [error](const QString &reason) {
        if (error)
            *error = reason;
        return false;
    };
    if (!m_enabled)
        return reject(tr("经典 CAN 单帧最多 8 字节；请勾选 CAN FD 或在 CAN 卡片中启用 J1939 / GB/T 27930 多帧传输"));
    if (!frame.extended || frame.id > Can::MaxExtendedId)
        return reject(tr("J1939 / GB/T 27930 多帧报文必须使用 29 位扩展帧 ID"));
    if (frame.data.size() > J1939::MaxTpBytes)
        return reject(tr("J1939 / GB/T 27930 多帧报文最大支持 1785 字节"));
    if (m_listenOnly)
        return reject(tr("当前为只听模式，无法发送多帧报文"));
    if (frame.fd || frame.rtr || frame.error || frame.data.size() < J1939::MinTpBytes)
        return reject(tr("多帧传输需要至少 9 字节的经典 CAN 数据报文"));
    if (transmitSource(frame.id) >= J1939::NullAddress)
        return reject(tr("多帧发送需要有效的源地址（00–FD），源地址 FE 可使用配置的本地节点地址"));
    return true;
}

bool J1939Transport::startTransmit(const CanFrame &frame, QString *error)
{
    if (!canTransmit(frame, error))
        return false;
    const auto id = J1939::unpack(frame.id);
    const quint8 sa = transmitSource(frame.id);
    const auto key = sessionKey(sa, id.da);
    if (m_tx.contains(key)) {
        if (error)
            *error = tr("此源地址和目的地址之间已有正在发送的多帧报文");
        return false;
    }
    const bool bam = id.da == J1939::GlobalAddress;
    TxSession session;
    session.frame = frame;
    session.pgn = id.pgn;
    const int bytes = int(frame.data.size());
    session.totalPackets = packetCount(bytes);
    session.sent.resize(session.totalPackets + 1);
    if (bam) {
        session.state = TxState::Sending;
        session.windowRemaining = session.totalPackets;
    }
    m_tx.insert(key, session);
    const auto wire = announceFrame(bam ? J1939::CmBam : J1939::CmRts, sa, id.da, id.pgn,
                                    bytes, session.totalPackets);
    const QPointer<J1939Transport> alive(this);
    const auto generation = m_generation;
    if (sendPacket(key, wire, error))
        return true;
    if (alive && m_generation == generation)
        m_tx.remove(key);
    return false;
}

bool J1939Transport::respondsTo(quint8 sa, quint8 da) const
{
    return !m_listenOnly && m_localAddress && da == *m_localAddress && sa != da && sa < J1939::NullAddress;
}

std::optional<CanFrame> J1939Transport::receive(const CanFrame &frame)
{
    if (!m_enabled || !frame.extended || frame.fd || frame.rtr || frame.error || frame.tpPackets ||
        frame.data.size() != 8) {
        return std::nullopt;
    }
    const auto id = J1939::unpack(frame.id);
    if (id.pgn == J1939::TpDtPgn)
        return receiveDt(id, frame);
    if (id.pgn == J1939::TpCmPgn)
        receiveCm(id, frame.data);
    return std::nullopt;
}

void J1939Transport::receiveCm(const J1939::Identifier &id, const QByteArray &data)
{
    const quint8 control = quint8(data[0]);
    const quint32 pgn = J1939::readPgn(data.constData() + 5);
    const auto direct = sessionKey(id.sa, id.da);
    const auto reverse = sessionKey(id.da, id.sa);
    const auto removeRx = [&](quint16 key) {
        const auto it = m_rx.find(key);
        if (it != m_rx.end() && it->pgn == pgn)
            m_rx.erase(it);
    };
    switch (control) {
    case J1939::CmBam:
        if (id.da == J1939::GlobalAddress)
            beginReceive(id, data, pgn, true);
        break;
    case J1939::CmRts:
        if (id.da != J1939::GlobalAddress)
            beginReceive(id, data, pgn, false);
        break;
    case J1939::CmCts:
        if (!respondsTo(id.da, id.sa)) {
            const auto it = m_rx.find(reverse);
            if (it != m_rx.end() && destination(reverse) != J1939::GlobalAddress && it->pgn == pgn) {
                if (it->deadline <= m_now()) {
                    m_rx.erase(it);
                } else {
                    const int nextSeq = quint8(data[2]);
                    if (quint8(data[1]) > 0 && nextSeq >= 1 && nextSeq <= it->totalPackets)
                        it->expectedSeq = nextSeq;
                    refreshReceive(reverse, *it);
                }
            }
        }
        receiveCts(reverse, data, pgn);
        break;
    case J1939::CmEndOfMsgAck:
        removeRx(reverse);
        receiveAck(reverse, data, pgn);
        break;
    case J1939::CmAbort: {
        removeRx(direct);
        removeRx(reverse);
        const QPointer<J1939Transport> alive(this);
        const auto generation = m_generation;
        for (quint16 key : {direct, reverse}) {
            const auto it = m_tx.constFind(key);
            if (it != m_tx.cend() && destination(key) != J1939::GlobalAddress && it->pgn == pgn) {
                finishTransmit(key, tr("TP 连接中止（原因 %1）").arg(quint8(data[1])));
                if (!alive || m_generation != generation)
                    return;
            }
        }
        break;
    }
    default:
        break;
    }
}

void J1939Transport::beginReceive(const J1939::Identifier &id, const QByteArray &data, quint32 pgn, bool bam)
{
    const auto key = sessionKey(id.sa, id.da);
    const auto tx = m_tx.constFind(key);
    if (!bam && tx != m_tx.cend() && tx->pgn == pgn)
        return; // The adapter may echo our own RTS.
    const int bytes = bytesAnnounced(data);
    const int packets = quint8(data[3]);
    const bool active = !bam && respondsTo(id.sa, id.da);
    if (pgn > 0x3FFFFu || bytes < J1939::MinTpBytes || bytes > J1939::MaxTpBytes || packets != packetCount(bytes)) {
        m_rx.remove(key);
        if (active)
            sendResponse(abortFrame(id.da, id.sa, pgn, TimeoutReason));
        return;
    }
    RxSession session;
    session.pgn = pgn;
    session.priority = id.priority;
    session.totalBytes = bytes;
    session.totalPackets = packets;
    session.maxPacketsPerCts = std::max(1, int(quint8(data[4])));
    session.windowRemaining = std::min(packets, session.maxPacketsPerCts);
    session.buffer = QByteArray(packets * 7, char(0xFF));
    session.received.resize(packets + 1);
    refreshReceive(key, *m_rx.insert(key, session));
    if (active)
        sendCts(key, pgn, session.windowRemaining, 1);
}

std::optional<CanFrame> J1939Transport::receiveDt(const J1939::Identifier &id, const CanFrame &wire)
{
    const auto key = sessionKey(id.sa, id.da);
    const auto it = m_rx.find(key);
    if (it == m_rx.end())
        return std::nullopt;
    const bool active = respondsTo(id.sa, id.da);
    const quint32 pgn = it->pgn;
    const int seq = quint8(wire.data[0]);
    const bool timedOut = it->deadline <= m_now();
    if (timedOut || seq < 1 || seq > it->totalPackets || seq != it->expectedSeq) {
        m_rx.erase(it);
        if (active)
            sendResponse(abortFrame(id.da, id.sa, pgn, timedOut ? TimeoutReason : SequenceReason));
        return std::nullopt;
    }
    std::copy_n(wire.data.constData() + 1, 7, it->buffer.data() + (seq - 1) * 7);
    if (!it->received.testBit(seq)) {
        it->received.setBit(seq);
        ++it->receivedCount;
    }
    it->expectedSeq = seq + 1;
    if (it->receivedCount == it->totalPackets) {
        CanFrame frame;
        frame.id = m_resolveId ? m_resolveId(it->priority, pgn, id.da, id.sa)
                               : J1939::makeId(it->priority, pgn, id.da, id.sa);
        frame.extended = true;
        const int bytes = it->totalBytes;
        frame.data = it->buffer.left(bytes);
        frame.tpPackets = it->totalPackets;
        frame.timestampMs = wire.timestampMs;
        frame.receivedAtMs = wire.receivedAtMs;
        m_rx.erase(it);
        if (active)
            sendResponse(announceFrame(J1939::CmEndOfMsgAck, id.da, id.sa, pgn, bytes, frame.tpPackets));
        return frame;
    }
    refreshReceive(key, *it);
    if (active && --it->windowRemaining == 0) {
        const int nextWindow = std::min(it->maxPacketsPerCts, it->totalPackets - seq);
        it->windowRemaining = nextWindow;
        sendCts(key, pgn, nextWindow, seq + 1);
    }
    return std::nullopt;
}

void J1939Transport::refreshReceive(quint16 key, RxSession &session)
{
    session.deadline = m_now() + (respondsTo(source(key), destination(key)) ? T1Ms : PassiveTimeoutMs);
    wakeAt(session.deadline);
}

void J1939Transport::sendCts(quint16 key, quint32 pgn, int count, int nextSeq)
{
    auto frame = controlFrame(J1939::CmCts, destination(key), source(key), pgn);
    frame.data[1] = char(count);
    frame.data[2] = char(nextSeq);
    sendResponse(frame);
}

void J1939Transport::sendResponse(const CanFrame &frame)
{
    const QPointer<J1939Transport> alive(this);
    const auto generation = m_generation;
    const auto send = m_send;
    QString error;
    if (!send(frame, &error) && alive && m_generation == generation)
        emit responseFailed(error);
}

void J1939Transport::receiveCts(quint16 key, const QByteArray &data, quint32 pgn)
{
    const auto it = m_tx.find(key);
    if (it == m_tx.end() || it->pgn != pgn || destination(key) == J1939::GlobalAddress)
        return;
    const int count = quint8(data[1]);
    if (!count) {
        it->state = TxState::Holding;
        it->deadline = m_now() + T4Ms;
        wakeAt(it->deadline);
        return;
    }
    const int nextSeq = quint8(data[2]);
    if (nextSeq < 1 || nextSeq > it->totalPackets) {
        finishTransmit(key, tr("对端 CTS 请求的多帧包序号无效：%1").arg(nextSeq), SequenceReason);
        return;
    }
    it->state = TxState::Sending;
    it->nextSeq = nextSeq;
    it->windowRemaining = std::min(count, it->totalPackets - nextSeq + 1);
    scheduleTransmit(key);
}

void J1939Transport::receiveAck(quint16 key, const QByteArray &data, quint32 pgn)
{
    const auto it = m_tx.find(key);
    if (it == m_tx.end() || it->pgn != pgn || destination(key) == J1939::GlobalAddress ||
        bytesAnnounced(data) != it->frame.data.size() || quint8(data[3]) != it->totalPackets) {
        return;
    }
    // A peer may respond before the adapter's confirmation of the last TP.DT reaches the link.
    if (it->sentCount == it->totalPackets ||
        (it->pendingToken && !it->windowRemaining && it->sentCount + 1 == it->totalPackets)) {
        it->endAck = true;
        scheduleTransmit(key);
    }
}

bool J1939Transport::sendPacket(quint16 key, CanFrame wire, QString *error)
{
    const auto it = m_tx.find(key);
    wire.tpWireToken = ++m_nextToken;
    wire.requireAdapterReply = it->frame.requireAdapterReply;
    it->pendingToken = wire.tpWireToken;
    it->deadline = m_now() + T3Ms;
    wakeAt(it->deadline);
    const auto send = m_send;
    return send(wire, error);
}

void J1939Transport::wireSent(const CanFrame &wire)
{
    const auto id = J1939::unpack(wire.id);
    const auto key = sessionKey(id.sa, id.da);
    const auto it = m_tx.find(key);
    if (!wire.tpWireToken || it == m_tx.end() || it->pendingToken != wire.tpWireToken)
        return;
    it->pendingToken = 0;
    if (id.pgn == J1939::TpDtPgn) {
        const int seq = quint8(wire.data[0]);
        if (!it->sent.testBit(seq)) {
            it->sent.setBit(seq);
            ++it->sentCount;
        }
        it->nextPacketAt = m_now() + m_intervalMs;
    } else if (id.da == J1939::GlobalAddress) {
        it->nextPacketAt = m_now() + m_intervalMs;
    }
    scheduleTransmit(key);
}

bool J1939Transport::wireFailed(const CanFrame &wire, const QString &reason)
{
    const auto id = J1939::unpack(wire.id);
    const auto key = sessionKey(id.sa, id.da);
    const auto it = m_tx.constFind(key);
    if (!wire.tpWireToken || it == m_tx.cend() || it->pendingToken != wire.tpWireToken)
        return false;
    finishTransmit(key, reason.isEmpty() ? tr("多帧数据包发送失败") : reason);
    return true;
}

void J1939Transport::scheduleTransmit(quint16 key)
{
    const auto it = m_tx.find(key);
    if (it->pendingToken)
        return;
    if (it->sentCount == it->totalPackets && (destination(key) == J1939::GlobalAddress || it->endAck)) {
        finishTransmit(key);
        return;
    }
    if (it->state == TxState::Holding)
        return;
    if (it->state == TxState::Sending && !it->windowRemaining)
        it->state = it->sentCount == it->totalPackets ? TxState::WaitingForAck : TxState::WaitingForCts;
    const qint64 now = m_now();
    it->deadline = it->state == TxState::Sending ? std::max(now, it->nextPacketAt) : now + T3Ms;
    wakeAt(it->deadline);
}

void J1939Transport::sendNextPacket(quint16 key)
{
    const auto it = m_tx.find(key);
    const int seq = it->nextSeq++;
    --it->windowRemaining;
    const int offset = (seq - 1) * 7;
    auto wire = wireFrame(J1939::TpDtPgn, source(key), destination(key));
    wire.data[0] = char(seq);
    std::copy_n(it->frame.data.constData() + offset, std::min<qsizetype>(7, it->frame.data.size() - offset),
                wire.data.data() + 1);
    const QPointer<J1939Transport> alive(this);
    const auto generation = m_generation;
    QString error;
    if (!sendPacket(key, wire, &error) && alive && m_generation == generation)
        finishTransmit(key, error.isEmpty() ? tr("多帧数据包发送失败") : error);
}

void J1939Transport::finishTransmit(quint16 key, const QString &reason, quint8 abortReason)
{
    auto session = m_tx.take(key);
    if (reason.isEmpty())
        session.frame.tpPackets = session.totalPackets;
    const QPointer<J1939Transport> alive(this);
    const auto generation = m_generation;
    if (abortReason && destination(key) != J1939::GlobalAddress)
        sendResponse(abortFrame(source(key), destination(key), session.pgn, abortReason));
    if (alive && m_generation == generation)
        emit transmitFinished(session.frame, reason);
}

void J1939Transport::wakeAt(qint64 deadline)
{
    if (m_timer->isActive() && deadline >= m_wakeAt)
        return;
    m_wakeAt = deadline;
    m_timer->start(int(std::max<qint64>(0, deadline - m_now())));
}

void J1939Transport::processTimers()
{
    m_timer->stop();
    const qint64 now = m_now();
    const QPointer<J1939Transport> alive(this);
    const auto generation = m_generation;
    for (quint16 key : m_rx.keys()) {
        const auto it = m_rx.find(key);
        if (it == m_rx.end())
            continue;
        if (it->deadline > now) {
            wakeAt(it->deadline);
            continue;
        }
        const quint32 pgn = it->pgn;
        m_rx.erase(it);
        if (respondsTo(source(key), destination(key)))
            sendResponse(abortFrame(destination(key), source(key), pgn, TimeoutReason));
        if (!alive || m_generation != generation)
            return;
    }
    for (quint16 key : m_tx.keys()) {
        const auto it = m_tx.constFind(key);
        if (it == m_tx.cend())
            continue;
        if (it->deadline > now) {
            wakeAt(it->deadline);
            continue;
        }
        if (it->pendingToken) {
            finishTransmit(key, tr("等待 CAN 适配器确认多帧数据包超时"), TimeoutReason);
        } else if (it->state == TxState::Sending) {
            sendNextPacket(key);
        } else {
            const QString reason = it->state == TxState::WaitingForAck ? tr("等待 EndOfMsgACK 应答超时")
                                                                    : tr("等待对端 CTS 流控超时");
            finishTransmit(key, reason, TimeoutReason);
        }
        if (!alive || m_generation != generation)
            return;
    }
}

} // namespace fhmi
