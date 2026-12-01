#pragma once

#include "comm/can/can_backend.h"

#include <QtCore/QTimer>

#include <functional>

namespace fhmi {

// Runs on the link thread. The wire sender may deliver adapter confirmations and peer frames synchronously.
class IsoTpTransport final : public QObject
{
    Q_OBJECT

  public:
    using WireSender = std::function<bool(const CanFrame &, QString *error)>;
    using Clock = std::function<qint64()>;

    explicit IsoTpTransport(WireSender send, Clock now = Can::monotonicMs, QObject *parent = nullptr);

    bool configure(const CanSettings &settings, QString *error = nullptr);
    void reset();
    void cancel(const QString &reason);
    const IsoTp::Rules &rules() const { return m_rules; }
    bool managesFrame(const CanFrame &frame) const;
    bool managesTransmit(const CanFrame &frame) const;
    bool canTransmit(const CanFrame &frame, QString *error = nullptr) const;
    bool startTransmit(const CanFrame &frame, QString *error = nullptr);
    std::optional<CanFrame> receive(const CanFrame &wire);
    void wireSent(const CanFrame &wire);
    bool wireFailed(const CanFrame &wire, const QString &reason);
    void processTimers();

  signals:
    void transmitFinished(const fhmi::CanFrame &frame, const QString &error);
    void responseFailed(const QString &error);

  private:
    struct RxSession
    {
        QByteArray buffer;
        int totalBytes = 0;
        int txDl = 0;
        quint8 expectedSn = 1;
        quint16 packets = 1;
        bool fd = false;
        bool active = false;
        qint64 deadline = 0;
    };

    enum class TxState
    {
        WaitingForFc,
        Holding,
        Sending
    };
    struct TxSession
    {
        CanFrame frame;
        std::optional<quint64> fcKey;
        TxState state = TxState::Sending;
        int txDl = 8;
        qsizetype offset = 0;
        quint8 nextSn = 1;
        quint16 packets = 0;
        int blockRemaining = 0; // zero means unlimited while sending
        int waitCount = 0;
        int peerStMinMs = 0;
        std::optional<qint64> lastCfAt;
        quint64 pendingToken = 0;
        qint64 deadline = 0;
    };

    void receiveFirstFrame(const CanFrame &wire, const IsoTp::Pci &pci, quint64 key);
    std::optional<CanFrame> receiveConsecutiveFrame(const CanFrame &wire, const IsoTp::Pci &pci, quint64 key);
    void receiveFlowControl(const CanId &id, const IsoTp::Pci &pci);
    void refreshReceive(RxSession &session, qint64 now);
    void sendFlowControl(const CanFrame &wire, const CanId &id, IsoTp::FlowStatus status);
    bool sendPacket(quint64 key, QByteArray data, bool first, QString *error);
    void scheduleConsecutiveFrame(TxSession &session, qint64 now);
    void sendConsecutiveFrame(quint64 key);
    void finishTransmit(quint64 key, const QString &reason = {});
    void wakeAt(qint64 deadline);

    WireSender m_send;
    Clock m_now;
    QTimer *m_timer;
    qint64 m_wakeAt = 0;
    IsoTp::Rules m_rules;
    QString m_role;
    std::optional<quint8> m_padding;
    std::optional<quint8> m_localAddress;
    bool m_enabled = false;
    bool m_listenOnly = false;
    bool m_fdEnabled = false;
    int m_stMinMs = 0;
    QHash<quint64, RxSession> m_rx;
    QHash<quint64, TxSession> m_tx;
    QHash<quint64, quint64> m_txByFc;
    quint64 m_nextToken = 0;
    quint64 m_generation = 0;
};

} // namespace fhmi
