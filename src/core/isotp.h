#pragma once

#include "core/can_frame.h"

#include <QtCore/QHash>
#include <QtCore/QStringList>

namespace fhmi::IsoTpRole {

inline const QString Passive = QStringLiteral("仅监听");         // i18n: value
inline const QString Tester = QStringLiteral("诊断仪 (Tester)"); // i18n: value
inline const QString Ecu = QStringLiteral("模拟节点 (ECU)");     // i18n: value
inline QStringList options() { return {Tester, Ecu, Passive}; }

} // namespace fhmi::IsoTpRole

namespace fhmi::IsoTpPadding {

inline const QString PadCC = QStringLiteral("0xCC");
inline const QString PadFF = QStringLiteral("0xFF");
inline const QString Pad00 = QStringLiteral("0x00");
inline const QString PadAA = QStringLiteral("0xAA");
inline const QString None = QStringLiteral("不填充"); // i18n: value
inline QStringList options() { return {PadCC, PadFF, Pad00, PadAA, None}; }
std::optional<quint8> padByte(const QString &option);

} // namespace fhmi::IsoTpPadding

namespace fhmi::IsoTp {

constexpr int MaxPayloadBytes = 16384;
inline const QString DefaultPairs = QStringLiteral("7E0:7E8\n7DF:7E8-7EF\n18DA");

class Rules
{
  public:
    static std::optional<Rules> parse(const QString &text, QString *error = nullptr);
    QString configurationProblem(const QString &role, std::optional<quint8> localAddr, bool listenOnly) const;

    bool managesFrame(const CanId &id) const;
    bool isFunctionalId(const CanId &id) const;
    std::optional<CanId> flowControlTxIdForRx(const CanId &rxId, const QString &role,
                                              std::optional<quint8> localAddr) const;
    std::optional<CanId> flowControlRxIdForTx(const CanId &txId) const;
    std::optional<CanId> peerDataIdForFc(const CanId &fcId) const;
    quint64 flowControlKey(const CanId &id) const;

    // Finite IDs for a physical pair or functional range. Normal-fixed wildcards use the default priority here.
    QList<CanId> expectedReplyIds(const CanId &txId) const;
    // nullopt means no reply rule. Checks ranges and normal-fixed wildcards without enumerating them.
    std::optional<bool> matchesExpectedReplyId(const CanId &txId, const CanId &replyId) const;

  private:
    struct FunctionalRange
    {
        CanId request;
        CanId first;
        quint32 last;

        bool contains(const CanId &id) const
        {
            return id.extended == first.extended && id.id >= first.id && id.id <= last;
        }
    };

    bool inResponseRange(const CanId &id) const;
    std::optional<CanId> responseForRequest(const CanId &id) const;
    std::optional<CanId> requestForResponse(const CanId &id) const;
    std::optional<CanId> normalFixedPeer(const CanId &id) const;

    QHash<quint64, CanId> m_responses;
    QHash<quint64, CanId> m_requests;
    QList<FunctionalRange> m_functional;
    bool m_normalFixed = false;
};

enum class PciType
{
    Sf,
    Ff,
    OverflowFf,
    Cf,
    Fc
};
enum class FlowStatus : quint8
{
    Cts,
    Wait,
    Overflow
};

struct Pci
{
    PciType type;
    QByteArray payload;     // SF/FF/CF, excluding the PCI
    quint32 totalBytes = 0; // FF, including a length that exceeds MaxPayloadBytes
    quint8 sn = 0;
    FlowStatus fs = FlowStatus::Cts;
    quint8 bs = 0;
    quint8 stMin = 0;
};

std::optional<Pci> decodePci(const CanFrame &wire);
QByteArray encodeSf(const QByteArray &payload, bool fd);
QByteArray encodeFf(const QByteArray &payload, int txDl);
QByteArray encodeCf(quint8 sn, const QByteArray &payload);
QByteArray encodeFc(FlowStatus fs, quint8 bs, quint8 stMin);
void padFrame(QByteArray &data, bool fd, std::optional<quint8> pad);
int stMinMs(quint8 raw);

} // namespace fhmi::IsoTp
