#pragma once

#include "comm/can/can_backend.h"

#include <QtCore/QBitArray>
#include <QtCore/QTimer>

#include <functional>

namespace fhmi {

// Operates on the link's thread. Wire sends are acknowledged through wireSent / wireFailed,
// including when the adapter delivers its result synchronously from the send callback.
class J1939Transport final : public QObject
{
    Q_OBJECT

  public:
    using WireSender = std::function<bool(const CanFrame &, QString *error)>;
    using IdResolver = std::function<quint32(quint8 priority, quint32 pgn, quint8 da, quint8 sa)>;
    using Clock = std::function<qint64()>;

    J1939Transport(WireSender send, IdResolver resolveId = {}, Clock now = Can::monotonicMs, QObject *parent = nullptr);

    void configure(const CanSettings &settings);
    void reset();
    void cancel(const QString &reason);
    bool canTransmit(const CanFrame &frame, QString *error) const;
    bool startTransmit(const CanFrame &frame, QString *error = nullptr);
    std::optional<CanFrame> receive(const CanFrame &frame);
    void wireSent(const CanFrame &frame);
    bool wireFailed(const CanFrame &frame, const QString &reason);
    quint8 transmitSource(quint32 id) const;

    // Also callable with an injected monotonic clock to test deadlines without sleeping.
    void processTimers();

  signals:
    void transmitFinished(const fhmi::CanFrame &frame, const QString &error);
    void responseFailed(const QString &error);

  private:
    struct RxSession
    {
        quint32 pgn = 0;
        quint8 priority = 0;
        int totalBytes = 0;
        int totalPackets = 0;
        int expectedSeq = 1;
        int maxPacketsPerCts = 0;
        int windowRemaining = 0;
        int receivedCount = 0;
        QByteArray buffer;
        QBitArray received;
        qint64 deadline = 0;
    };
    enum class TxState { WaitingForCts, Holding, Sending, WaitingForAck };
    struct TxSession
    {
        CanFrame frame;
        quint32 pgn = 0;
        int totalPackets = 0;
        int nextSeq = 1;
        int windowRemaining = 0;
        int sentCount = 0;
        QBitArray sent;
        bool endAck = false;
        TxState state = TxState::WaitingForCts;
        quint64 pendingToken = 0;
        qint64 deadline = 0;
        qint64 nextPacketAt = 0;
    };

    bool respondsTo(quint8 sa, quint8 da) const;
    void receiveCm(const J1939::Identifier &id, const QByteArray &data);
    void beginReceive(const J1939::Identifier &id, const QByteArray &data, quint32 pgn, bool bam);
    std::optional<CanFrame> receiveDt(const J1939::Identifier &id, const CanFrame &frame);
    void refreshReceive(quint16 key, RxSession &session);
    void sendCts(quint16 key, quint32 pgn, int count, int nextSeq);
    void sendResponse(const CanFrame &frame);

    void receiveCts(quint16 key, const QByteArray &data, quint32 pgn);
    void receiveAck(quint16 key, const QByteArray &data, quint32 pgn);
    bool sendPacket(quint16 key, CanFrame wire, QString *error);
    void scheduleTransmit(quint16 key);
    void sendNextPacket(quint16 key);
    void finishTransmit(quint16 key, const QString &reason = {}, quint8 abortReason = 0);
    void wakeAt(qint64 deadline);

    WireSender m_send;
    IdResolver m_resolveId;
    Clock m_now;
    QTimer *m_timer;
    qint64 m_wakeAt = 0;
    bool m_enabled = false;
    bool m_listenOnly = false;
    int m_intervalMs = 50;
    std::optional<quint8> m_localAddress;
    QHash<quint16, RxSession> m_rx;
    QHash<quint16, TxSession> m_tx;
    quint64 m_nextToken = 0;
    quint64 m_generation = 0;
};

} // namespace fhmi
