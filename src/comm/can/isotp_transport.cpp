#include "comm/can/isotp_transport.h"

#include <QtCore/QPointer>

#include <algorithm>
#include <utility>

namespace fhmi {
namespace {

constexpr int NBsMs = 1000;
constexpr int NCrMs = 1000;
constexpr int PassiveTimeoutMs = 1500;
constexpr int MaxWaitFrames = 10;

CanId frameId(const CanFrame &frame) { return {frame.id, frame.extended}; }

CanFrame wireFrame(const CanId &id, bool fd, bool brs, QByteArray data, std::optional<quint8> pad)
{
    IsoTp::padFrame(data, fd, pad);
    CanFrame frame;
    frame.id = id.id;
    frame.extended = id.extended;
    frame.fd = fd;
    frame.brs = fd && brs;
    frame.data = std::move(data);
    frame.isoTp = true;
    return frame;
}

CanFrame logicalFrame(CanFrame frame, QByteArray data, quint16 packets)
{
    frame.data = std::move(data);
    frame.tpPackets = packets;
    frame.tpWireToken = 0;
    frame.isoTp = true;
    return frame;
}

} // namespace

IsoTpTransport::IsoTpTransport(WireSender send, Clock now, QObject *parent)
    : QObject(parent), m_send(std::move(send)), m_now(std::move(now)), m_timer(new QTimer(this))
{
    m_timer->setSingleShot(true);
    m_timer->setTimerType(Qt::PreciseTimer);
    connect(m_timer, &QTimer::timeout, this, &IsoTpTransport::processTimers);
}

bool IsoTpTransport::configure(const CanSettings &settings, QString *error)
{
    reset();
    m_enabled = false;
    m_rules = {};
    if (!settings.isIsoTp())
        return true;

    auto rules = IsoTp::Rules::parse(settings.isoTpPairs, error);
    if (!rules)
        return false;
    const auto address = J1939::parseNodeAddress(settings.localAddress, error);
    if (!address && !settings.localAddress.trimmed().isEmpty())
        return false;
    const QString problem = rules->configurationProblem(settings.isoTpRole, address, settings.listenOnly);
    if (!problem.isEmpty()) {
        if (error)
            *error = problem;
        return false;
    }
    m_rules = std::move(*rules);
    m_role = settings.isoTpRole;
    m_padding = IsoTpPadding::padByte(settings.isoTpPadding);
    m_localAddress = address;
    m_listenOnly = settings.listenOnly;
    m_fdEnabled = settings.fd;
    m_stMinMs = std::clamp(settings.effectiveTpIntervalMs(), 0, 127);
    m_enabled = true;
    return true;
}

void IsoTpTransport::reset()
{
    ++m_generation;
    m_timer->stop();
    m_rx.clear();
    m_tx.clear();
    m_txByFc.clear();
}

void IsoTpTransport::cancel(const QString &reason)
{
    const auto sessions = std::exchange(m_tx, {});
    reset();
    const QPointer<IsoTpTransport> alive(this);
    const auto generation = m_generation;
    for (const auto &session : sessions) {
        emit transmitFinished(session.frame, reason);
        if (!alive || m_generation != generation)
            return;
    }
}

bool IsoTpTransport::managesFrame(const CanFrame &frame) const { return !frame.tpPackets && managesTransmit(frame); }

bool IsoTpTransport::managesTransmit(const CanFrame &frame) const
{
    return m_enabled && !frame.rtr && !frame.error && m_rules.managesFrame(frameId(frame));
}

bool IsoTpTransport::canTransmit(const CanFrame &frame, QString *error) const
{
    const auto reject = [error](const QString &reason) {
        if (error)
            *error = reason;
        return false;
    };
    if (!managesTransmit(frame))
        return reject(tr("ISO-TP 未配置报文 ID %1 的通道").arg(Can::idText(frameId(frame))));
    if (frame.data.isEmpty())
        return reject(tr("ISO-TP 报文载荷不能为空"));
    if (frame.data.size() > IsoTp::MaxPayloadBytes)
        return reject(tr("ISO-TP 报文最大支持 16384 字节"));
    if (m_listenOnly)
        return reject(tr("当前为只听模式，无法发送报文"));
    if (frame.fd && !m_fdEnabled)
        return reject(tr("通道是经典 CAN，不能发送 CAN FD 报文（勾选 CAN FD 后重新连接）"));
    if (frame.data.size() > (frame.fd ? 62 : 7)) {
        const CanId id = frameId(frame);
        if (m_rules.isFunctionalId(id))
            return reject(tr("ISO-TP 功能寻址不支持发送多帧报文，请使用物理寻址 ID"));
        if (!m_rules.flowControlRxIdForTx(id))
            return reject(tr("ISO-TP 多帧发送需要为 ID %1 配置配对的流控响应 ID").arg(Can::idText(id)));
    }
    return true;
}

bool IsoTpTransport::startTransmit(const CanFrame &frame, QString *error)
{
    if (!canTransmit(frame, error))
        return false;
    const CanId id = frameId(frame);
    const quint64 key = m_rules.flowControlKey(id);
    TxSession session;
    session.frame = frame;
    session.txDl = frame.fd ? 64 : 8;
    QByteArray data = IsoTp::encodeSf(frame.data, frame.fd);
    if (data.isEmpty()) {
        const auto fcId = m_rules.flowControlRxIdForTx(id);
        session.fcKey = m_rules.flowControlKey(*fcId);
        data = IsoTp::encodeFf(frame.data, session.txDl);
        session.offset = session.txDl - (frame.data.size() <= 4095 ? 2 : 6);
        session.state = TxState::WaitingForFc;
    } else {
        session.offset = frame.data.size();
    }
    if (m_tx.contains(key) || (session.fcKey && m_txByFc.contains(*session.fcKey))) {
        if (error)
            *error = tr("此 ISO-TP 通道已有正在发送的报文");
        return false;
    }
    if (session.fcKey) {
        m_txByFc.insert(*session.fcKey, key);
        m_rx.remove(key);
    }
    m_tx.insert(key, std::move(session));
    return sendPacket(key, std::move(data), true, error);
}

std::optional<CanFrame> IsoTpTransport::receive(const CanFrame &wire)
{
    if (!managesFrame(wire))
        return std::nullopt;
    const auto pci = IsoTp::decodePci(wire);
    if (!pci)
        return std::nullopt;
    const CanId id = frameId(wire);
    const quint64 key = m_rules.flowControlKey(id);
    if (pci->type == IsoTp::PciType::Sf) {
        m_rx.remove(key);
        return logicalFrame(wire, pci->payload, 1);
    }
    if (m_rules.isFunctionalId(id))
        return std::nullopt;
    if (pci->type == IsoTp::PciType::Fc) {
        receiveFlowControl(id, *pci);
        return std::nullopt;
    }
    const auto tx = m_tx.constFind(key);
    if (tx != m_tx.cend() && tx->fcKey)
        return std::nullopt; // An adapter can echo our outgoing FF and CF.
    if (pci->type == IsoTp::PciType::Cf)
        return receiveConsecutiveFrame(wire, *pci, key);
    receiveFirstFrame(wire, *pci, key);
    return std::nullopt;
}

void IsoTpTransport::receiveFirstFrame(const CanFrame &wire, const IsoTp::Pci &pci, quint64 key)
{
    const auto fcId = m_listenOnly ? std::nullopt : m_rules.flowControlTxIdForRx(frameId(wire), m_role, m_localAddress);
    if (pci.type == IsoTp::PciType::OverflowFf) {
        m_rx.remove(key);
        if (fcId)
            sendFlowControl(wire, *fcId, IsoTp::FlowStatus::Overflow);
        return;
    }
    RxSession session;
    session.totalBytes = int(pci.totalBytes);
    session.txDl = int(wire.data.size());
    session.fd = wire.fd;
    session.active = fcId.has_value();
    session.buffer = pci.payload;
    refreshReceive(*m_rx.insert(key, std::move(session)), m_now());
    if (fcId)
        sendFlowControl(wire, *fcId, IsoTp::FlowStatus::Cts);
}

std::optional<CanFrame> IsoTpTransport::receiveConsecutiveFrame(const CanFrame &wire, const IsoTp::Pci &pci,
                                                                quint64 key)
{
    const auto it = m_rx.find(key);
    if (it == m_rx.end())
        return std::nullopt;
    const qint64 now = m_now();
    const qsizetype remaining = it->totalBytes - it->buffer.size();
    if (it->deadline <= now || pci.sn != it->expectedSn || wire.fd != it->fd || pci.payload.isEmpty() ||
        wire.data.size() > it->txDl || (wire.data.size() < it->txDl && pci.payload.size() < remaining)) {
        m_rx.erase(it);
        return std::nullopt;
    }
    it->buffer.append(pci.payload.constData(), std::min(pci.payload.size(), remaining));
    ++it->packets;
    it->expectedSn = (it->expectedSn + 1) & 0x0F;
    if (it->buffer.size() == it->totalBytes) {
        auto frame = logicalFrame(wire, std::move(it->buffer), it->packets);
        m_rx.erase(it);
        return frame;
    }
    refreshReceive(*it, now);
    return std::nullopt;
}

void IsoTpTransport::refreshReceive(RxSession &session, qint64 now)
{
    session.deadline = now + (session.active ? NCrMs : PassiveTimeoutMs);
    wakeAt(session.deadline);
}

void IsoTpTransport::receiveFlowControl(const CanId &id, const IsoTp::Pci &pci)
{
    const qint64 now = m_now();
    if (const auto peer = m_rules.peerDataIdForFc(id)) {
        const auto rx = m_rx.find(m_rules.flowControlKey(*peer));
        if (rx != m_rx.end() && !rx->active && rx->deadline > now)
            refreshReceive(*rx, now);
    }

    const auto dataKey = m_txByFc.constFind(m_rules.flowControlKey(id));
    if (dataKey == m_txByFc.cend())
        return;
    const quint64 key = *dataKey;
    const auto tx = m_tx.find(key);
    if (pci.fs == IsoTp::FlowStatus::Overflow) {
        finishTransmit(key, tr("ISO-TP 对端接收缓冲区溢出 (FC.OVFLW)"));
        return;
    }
    if (tx->state == TxState::Sending)
        return;
    if (tx->deadline <= now) {
        finishTransmit(key, tr("等待 ISO-TP 对端流控超时"));
        return;
    }
    if (pci.fs == IsoTp::FlowStatus::Wait) {
        if (++tx->waitCount > MaxWaitFrames) {
            finishTransmit(key, tr("ISO-TP 对端连续等待流控超过上限 (FC.WT)"));
            return;
        }
        tx->state = TxState::Holding;
        tx->deadline = now + NBsMs;
        wakeAt(tx->deadline);
        return;
    }
    tx->waitCount = 0;
    tx->state = TxState::Sending;
    tx->blockRemaining = pci.bs;
    tx->peerStMinMs = IsoTp::stMinMs(pci.stMin);
    if (!tx->pendingToken)
        scheduleConsecutiveFrame(*tx, now);
}

void IsoTpTransport::sendFlowControl(const CanFrame &wire, const CanId &id, IsoTp::FlowStatus status)
{
    const auto data = IsoTp::encodeFc(status, 0, status == IsoTp::FlowStatus::Cts ? m_stMinMs : 0);
    const auto frame = wireFrame(id, wire.fd && m_fdEnabled, wire.brs, data, m_padding);
    const QPointer<IsoTpTransport> alive(this);
    const auto generation = m_generation;
    const auto send = m_send;
    QString error;
    if (!send(frame, &error) && alive && m_generation == generation)
        emit responseFailed(error);
}

bool IsoTpTransport::sendPacket(quint64 key, QByteArray data, bool first, QString *error)
{
    const auto it = m_tx.find(key);
    auto wire = wireFrame(frameId(it->frame), it->frame.fd, it->frame.brs, std::move(data), m_padding);
    wire.requireAdapterReply = it->frame.requireAdapterReply;
    const quint64 token = ++m_nextToken;
    wire.tpWireToken = token;
    it->pendingToken = token;
    ++it->packets;
    it->deadline = m_now() + NBsMs;
    wakeAt(it->deadline);

    const QPointer<IsoTpTransport> alive(this);
    const auto generation = m_generation;
    const auto send = m_send;
    QString problem;
    if (send(wire, &problem))
        return true;
    if (problem.isEmpty())
        problem = tr("ISO-TP 数据包发送失败");
    if (error)
        *error = problem;
    if (!alive || m_generation != generation)
        return false;
    const auto failed = m_tx.find(key);
    if (failed == m_tx.end() || failed->pendingToken != token)
        return false;
    if (first) {
        if (failed->fcKey)
            m_txByFc.remove(*failed->fcKey);
        m_tx.erase(failed);
    } else {
        finishTransmit(key, problem);
    }
    return false;
}

void IsoTpTransport::wireSent(const CanFrame &wire)
{
    const quint64 key = m_rules.flowControlKey(frameId(wire));
    const auto it = m_tx.find(key);
    if (!wire.tpWireToken || it == m_tx.end() || it->pendingToken != wire.tpWireToken)
        return;
    it->pendingToken = 0;
    if (it->offset == it->frame.data.size()) {
        finishTransmit(key);
        return;
    }
    const qint64 now = m_now();
    if (it->packets > 1)
        it->lastCfAt = now;
    if (it->state == TxState::Sending) {
        scheduleConsecutiveFrame(*it, now);
    } else {
        it->deadline = now + NBsMs;
        wakeAt(it->deadline);
    }
}

bool IsoTpTransport::wireFailed(const CanFrame &wire, const QString &reason)
{
    const quint64 key = m_rules.flowControlKey(frameId(wire));
    const auto it = m_tx.constFind(key);
    if (!wire.tpWireToken || it == m_tx.cend() || it->pendingToken != wire.tpWireToken)
        return false;
    finishTransmit(key, reason.isEmpty() ? tr("ISO-TP 数据包发送失败") : reason);
    return true;
}

void IsoTpTransport::scheduleConsecutiveFrame(TxSession &session, qint64 now)
{
    session.deadline = session.lastCfAt ? std::max(now, *session.lastCfAt + session.peerStMinMs) : now;
    wakeAt(session.deadline);
}

void IsoTpTransport::sendConsecutiveFrame(quint64 key)
{
    const auto it = m_tx.find(key);
    const auto remaining = it->frame.data.size() - it->offset;
    const auto length = std::min<qsizetype>(remaining, it->txDl - 1);
    auto data = IsoTp::encodeCf(it->nextSn, it->frame.data.mid(it->offset, length));
    it->offset += length;
    it->nextSn = (it->nextSn + 1) & 0x0F;
    // A peer can return its next FC before the adapter acknowledges the last CF of the block.
    if (it->blockRemaining > 0 && --it->blockRemaining == 0 && it->offset < it->frame.data.size())
        it->state = TxState::WaitingForFc;
    sendPacket(key, std::move(data), false, nullptr);
}

void IsoTpTransport::finishTransmit(quint64 key, const QString &reason)
{
    const auto it = m_tx.find(key);
    if (it == m_tx.end())
        return;
    if (it->fcKey)
        m_txByFc.remove(*it->fcKey);
    CanFrame frame = std::move(it->frame);
    if (reason.isEmpty()) {
        frame.tpPackets = it->packets;
        frame.isoTp = true;
    }
    m_tx.erase(it);
    emit transmitFinished(frame, reason);
}

void IsoTpTransport::wakeAt(qint64 deadline)
{
    if (m_timer->isActive() && m_wakeAt <= deadline)
        return;
    m_wakeAt = deadline;
    m_timer->start(int(std::clamp<qint64>(deadline - m_now(), 0, PassiveTimeoutMs)));
}

void IsoTpTransport::processTimers()
{
    m_timer->stop();
    const auto now = m_now();
    for (auto it = m_rx.begin(); it != m_rx.end();) {
        if (it->deadline <= now) {
            it = m_rx.erase(it);
        } else {
            wakeAt(it->deadline);
            ++it;
        }
    }
    const QPointer<IsoTpTransport> alive(this);
    const auto generation = m_generation;
    for (const auto key : m_tx.keys()) {
        const auto it = m_tx.constFind(key);
        if (it == m_tx.cend())
            continue;
        if (it->deadline > now) {
            wakeAt(it->deadline);
        } else if (it->pendingToken) {
            finishTransmit(key, tr("等待 CAN 适配器确认 ISO-TP 数据包超时"));
        } else if (it->state == TxState::Sending) {
            sendConsecutiveFrame(key);
        } else {
            finishTransmit(key, tr("等待 ISO-TP 对端流控超时"));
        }
        if (!alive || m_generation != generation)
            return;
    }
}

} // namespace fhmi
