#pragma once

#include "core/can_frame.h"

#include <QtCore/QHash>
#include <QtCore/QSet>
#include <QtCore/QStringList>

#include <optional>

namespace fhmi::CanTransportMode {

inline const QString Off = QStringLiteral("关闭"); // i18n: value
inline const QString J1939 = QStringLiteral("J1939");
inline const QString Gb27930 = QStringLiteral("GB/T 27930");
inline const QString IsoTp = QStringLiteral("ISO-TP");

inline QStringList options() { return {Off, J1939, Gb27930, IsoTp}; }
inline bool enabled(const QString &mode) { return mode == J1939 || mode == Gb27930 || mode == IsoTp; }
inline int defaultIntervalMs(const QString &mode) { return mode == Gb27930 ? 10 : mode == IsoTp ? 0 : 50; }

} // namespace fhmi::CanTransportMode

namespace fhmi::J1939 {

constexpr quint8 TpCmPf = 0xEC;
constexpr quint8 TpDtPf = 0xEB;
constexpr quint32 TpCmPgn = 0x00EC00;
constexpr quint32 TpDtPgn = 0x00EB00;
constexpr quint8 GlobalAddress = 0xFF;
constexpr quint8 NullAddress = 0xFE;
constexpr quint8 GbChargerAddress = 0x56;
constexpr quint8 GbBmsAddress = 0xF4;
constexpr quint8 CmRts = 0x10;
constexpr quint8 CmCts = 0x11;
constexpr quint8 CmEndOfMsgAck = 0x13;
constexpr quint8 CmBam = 0x20;
constexpr quint8 CmAbort = 0xFF;
constexpr int MinTpBytes = 9;
constexpr int MaxTpPackets = 255;
constexpr int MaxTpBytes = MaxTpPackets * 7;
constexpr int MaxSignalBit = Can::MaxSignalBit;

struct Identifier
{
    quint8 priority;
    quint8 edp;
    quint8 dp;
    quint8 pf;
    quint8 ps;
    quint8 sa;
    bool isPdu1;
    quint8 da;
    quint32 pgn;
};

Identifier unpack(quint32 rawId);
quint32 makeId(quint8 priority, quint32 pgn, quint8 da, quint8 sa);
constexpr quint32 nonPriorityKey(quint32 id) { return id & 0x03FFFFFFu; }
quint32 readPgn(const char *bytes);
void writePgn(char *bytes, quint32 pgn);
std::optional<quint8> parseNodeAddress(const QString &text, QString *error = nullptr);

// Extended IDs from message definitions, in definition order. A PDU1 destination fallback
// is allowed for a broadcast or a wildcard definition, provided only one definition qualifies.
class IdIndex
{
  public:
    void add(quint32 id);
    std::optional<quint32> find(quint32 id) const;

  private:
    QSet<quint32> m_exact;
    QHash<quint32, quint32> m_byPriorityKey;
    QHash<quint32, std::optional<quint32>> m_byPdu1;
    QHash<quint32, std::optional<quint32>> m_byWildcardPdu1;
};

} // namespace fhmi::J1939
