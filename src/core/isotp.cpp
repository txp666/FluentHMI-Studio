#include "core/isotp.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QtEndian>

#include <algorithm>

namespace fhmi::IsoTpPadding {

std::optional<quint8> padByte(const QString &option)
{
    if (option == PadCC)
        return 0xCC;
    if (option == PadFF)
        return 0xFF;
    if (option == Pad00)
        return 0;
    if (option == PadAA)
        return 0xAA;
    return std::nullopt;
}

} // namespace fhmi::IsoTpPadding

namespace fhmi::IsoTp {
namespace {

constexpr quint8 PhysicalPf = 0xDA;
constexpr quint8 FunctionalPf = 0xDB;
constexpr quint8 TesterAddress = 0xF1;
constexpr quint8 FirstReservedAddress = 0xFE;
constexpr quint32 PriorityMask = 0x1C000000u;
constexpr quint32 DefaultPriority = 6u << 26;
constexpr quint32 PhysicalBase = DefaultPriority | (quint32(PhysicalPf) << 16);
constexpr quint32 FirstObdResponse = 0x7E8;
constexpr quint32 LastObdResponse = 0x7EF;
constexpr quint32 ObdPairOffset = 8;

quint8 sourceAddress(const CanId &id) { return quint8(id.id); }
quint8 targetAddress(const CanId &id) { return quint8(id.id >> 8); }
bool hasPf(const CanId &id, quint8 pf)
{
    return id.extended && id.id <= Can::MaxExtendedId && quint8(id.id >> 16) == pf;
}

QString tr(const char *message) { return QCoreApplication::translate("fhmi", message); }

} // namespace

std::optional<Rules> Rules::parse(const QString &text, QString *error)
{
    static const QRegularExpression comment(QStringLiteral(R"((?:#|//)[^\r\n]*)"));
    static const QRegularExpression spacing(QStringLiteral(R"(\s*(->|[:=-])\s*)"));
    static const QRegularExpression delimiter(QStringLiteral(R"([,;\s]+)"));
    static const QRegularExpression pair(QStringLiteral(R"(^(.+?)(?:->|:|=)([^-]+)(?:-(.+))?$)"));
    QString normalized = text;
    normalized.remove(comment);
    normalized.replace(spacing, QStringLiteral("\\1"));
    Rules rules;
    const auto invalid = [error](const QString &entry) -> std::optional<Rules> {
        if (error)
            *error = tr("ISO-TP 通道配对规则无效：%1").arg(entry);
        return std::nullopt;
    };

    for (const auto &entry : normalized.split(delimiter, Qt::SkipEmptyParts)) {
        if (entry.compare(QLatin1String("18DA"), Qt::CaseInsensitive) == 0 ||
            entry.compare(QLatin1String("18DA/18DB"), Qt::CaseInsensitive) == 0) {
            rules.m_normalFixed = true;
            continue;
        }
        const auto match = pair.match(entry);
        if (!match.hasMatch())
            return invalid(entry);
        const auto req = Can::parseId(match.capturedView(1));
        const auto resp = Can::parseId(match.capturedView(2));
        if (!req || !resp || req->extended != resp->extended || *req == *resp)
            return invalid(entry);
        if (match.hasCaptured(3)) {
            const auto end = Can::parseId(match.capturedView(3));
            if (!end || end->extended != resp->extended || end->id < resp->id)
                return invalid(entry);
            rules.m_functional.append({*req, *resp, end->id});
        } else {
            if (rules.m_responses.value(req->key(), *resp) != *resp ||
                rules.m_requests.value(resp->key(), *req) != *req)
                return invalid(entry);
            rules.m_responses.insert(req->key(), *resp);
            rules.m_requests.insert(resp->key(), *req);
        }
    }

    for (const auto &range : rules.m_functional) {
        const auto &req = range.request;
        if (rules.inResponseRange(req) || rules.m_responses.contains(req.key()) || rules.m_requests.contains(req.key()))
            return invalid(Can::idText(req));
    }
    if (rules.m_normalFixed) {
        for (auto it = rules.m_responses.cbegin(); it != rules.m_responses.cend(); ++it) {
            const CanId req{quint32(it.key()), bool(it.key() >> 32)};
            if (hasPf(req, FunctionalPf) || hasPf(it.value(), FunctionalPf))
                return invalid(Can::idText(req));
        }
    }
    return rules;
}

QString Rules::configurationProblem(const QString &role, std::optional<quint8> localAddr, bool listenOnly) const
{
    const bool hasExplicitRules = !m_responses.isEmpty() || !m_functional.isEmpty();
    if (!hasExplicitRules && !m_normalFixed)
        return tr("启用 ISO-TP 时请配置至少一条通道配对规则（如 7E0:7E8 或 18DA）");
    if (!listenOnly && role == IsoTpRole::Ecu && !localAddr && !hasExplicitRules)
        return tr("ISO-TP 模拟节点使用 18DA 通道时请配置本地节点地址");
    return {};
}

bool Rules::inResponseRange(const CanId &id) const
{
    return std::any_of(m_functional.cbegin(), m_functional.cend(),
                       [&id](const auto &range) { return range.contains(id); });
}

bool Rules::isFunctionalId(const CanId &id) const
{
    return (m_normalFixed && hasPf(id, FunctionalPf)) ||
           std::any_of(m_functional.cbegin(), m_functional.cend(),
                       [&id](const auto &range) { return range.request == id; });
}

std::optional<CanId> Rules::responseForRequest(const CanId &id) const
{
    const auto response = m_responses.constFind(id.key());
    if (response != m_responses.cend())
        return *response;
    if (!id.extended && id.id >= FirstObdResponse - ObdPairOffset && id.id <= LastObdResponse - ObdPairOffset &&
        !isFunctionalId(id)) {
        const CanId implicit{id.id + ObdPairOffset, false};
        if (!m_requests.contains(implicit.key()) && inResponseRange(implicit))
            return implicit;
    }
    return std::nullopt;
}

std::optional<CanId> Rules::requestForResponse(const CanId &id) const
{
    const auto request = m_requests.constFind(id.key());
    if (request != m_requests.cend())
        return *request;
    if (!id.extended && id.id >= FirstObdResponse && id.id <= LastObdResponse && inResponseRange(id)) {
        const CanId implicit{id.id - ObdPairOffset, false};
        if (!m_responses.contains(implicit.key()) && !isFunctionalId(implicit))
            return implicit;
    }
    return std::nullopt;
}

std::optional<CanId> Rules::normalFixedPeer(const CanId &id) const
{
    if (!m_normalFixed || !hasPf(id, PhysicalPf))
        return std::nullopt;
    const auto sa = sourceAddress(id);
    const auto ta = targetAddress(id);
    if (sa == ta || sa >= FirstReservedAddress || ta >= FirstReservedAddress)
        return std::nullopt;
    return CanId{(id.id & 0x1FFF0000u) | (quint32(sa) << 8) | ta, true};
}

bool Rules::managesFrame(const CanId &id) const
{
    return isFunctionalId(id) || responseForRequest(id) || requestForResponse(id) || inResponseRange(id) ||
           (m_normalFixed && hasPf(id, PhysicalPf));
}

std::optional<CanId> Rules::flowControlTxIdForRx(const CanId &rxId, const QString &role,
                                                 std::optional<quint8> localAddr) const
{
    if (isFunctionalId(rxId))
        return std::nullopt;
    if (role == IsoTpRole::Tester) {
        if (const auto req = requestForResponse(rxId))
            return req;
        if (!localAddr)
            localAddr = TesterAddress;
    } else if (role == IsoTpRole::Ecu) {
        if (const auto resp = responseForRequest(rxId))
            return resp;
    } else {
        return std::nullopt;
    }
    // An explicit physical pair defines both sides, including the side we only observe.
    if (m_responses.contains(rxId.key()) || m_requests.contains(rxId.key()) || !localAddr ||
        targetAddress(rxId) != *localAddr)
        return std::nullopt;
    const auto peer = normalFixedPeer(rxId);
    if (!peer)
        return std::nullopt;
    return CanId{(peer->id & ~PriorityMask) | DefaultPriority, true};
}

std::optional<CanId> Rules::flowControlRxIdForTx(const CanId &txId) const
{
    if (isFunctionalId(txId))
        return std::nullopt;
    if (const auto resp = responseForRequest(txId))
        return resp;
    if (const auto req = requestForResponse(txId))
        return req;
    return normalFixedPeer(txId);
}

std::optional<CanId> Rules::peerDataIdForFc(const CanId &fcId) const
{
    if (isFunctionalId(fcId))
        return std::nullopt;
    if (const auto req = requestForResponse(fcId))
        return req;
    if (const auto resp = responseForRequest(fcId))
        return resp;
    return normalFixedPeer(fcId);
}

quint64 Rules::flowControlKey(const CanId &id) const
{
    if (normalFixedPeer(id) && !m_responses.contains(id.key()) && !m_requests.contains(id.key()))
        return (quint64(1) << 63) | (id.key() & ~quint64(PriorityMask));
    return id.key();
}

QList<CanId> Rules::expectedReplyIds(const CanId &txId) const
{
    if (!isFunctionalId(txId)) {
        const auto peer = flowControlRxIdForTx(txId);
        return peer ? QList<CanId>{*peer} : QList<CanId>{};
    }
    QList<CanId> ids;
    QSet<quint64> seen;
    const auto append = [&](const CanId &id) {
        if (!seen.contains(id.key())) {
            seen.insert(id.key());
            ids.append(id);
        }
    };
    for (const auto &range : m_functional) {
        if (range.request == txId)
            for (quint32 id = range.first.id; id <= range.last; ++id)
                append({id, range.first.extended});
    }
    if (m_normalFixed && hasPf(txId, FunctionalPf) && sourceAddress(txId) < FirstReservedAddress) {
        const quint8 local = sourceAddress(txId);
        for (quint32 peer = 0; peer < FirstReservedAddress; ++peer)
            if (peer != local)
                append({PhysicalBase | (quint32(local) << 8) | peer, true});
    }
    return ids;
}

std::optional<bool> Rules::matchesExpectedReplyId(const CanId &txId, const CanId &replyId) const
{
    if (!isFunctionalId(txId)) {
        const auto peer = flowControlRxIdForTx(txId);
        return peer ? std::optional<bool>(*peer == replyId) : std::nullopt;
    }
    if (m_normalFixed && hasPf(txId, FunctionalPf) && normalFixedPeer(replyId) &&
        targetAddress(replyId) == sourceAddress(txId))
        return true;
    return std::any_of(m_functional.cbegin(), m_functional.cend(),
                       [&](const auto &range) { return range.request == txId && range.contains(replyId); });
}

std::optional<Pci> decodePci(const CanFrame &wire)
{
    const auto &data = wire.data;
    const qsizetype size = data.size();
    if (!size || (wire.fd ? size > 64 || !Can::isValidFdLength(int(size)) : size > 8))
        return std::nullopt;
    const quint8 first = quint8(data[0]);
    const quint8 low = first & 0x0F;
    switch (first >> 4) {
    case 0: {
        if (size <= 8)
            return low >= 1 && low <= 7 && low + 1 <= size ? std::optional<Pci>(Pci{PciType::Sf, data.mid(1, low)})
                                                           : std::nullopt;
        const quint8 length = quint8(data[1]);
        return first == 0 && length >= 8 && length <= 62 && length + 2 <= size
                   ? std::optional<Pci>(Pci{PciType::Sf, data.mid(2, length)})
                   : std::nullopt;
    }
    case 1: {
        if (size < 8)
            return std::nullopt;
        const quint32 shortLength = (quint32(low) << 8) | quint8(data[1]);
        if (shortLength)
            return shortLength > (size == 8 ? 7 : size - 2)
                       ? std::optional<Pci>(Pci{PciType::Ff, data.mid(2), shortLength})
                       : std::nullopt;
        const quint32 length = qFromBigEndian<quint32>(data.constData() + 2);
        if (length < 4096)
            return std::nullopt;
        if (length > MaxPayloadBytes)
            return Pci{PciType::OverflowFf, {}, length};
        return Pci{PciType::Ff, data.mid(6), length};
    }
    case 2:
        return Pci{PciType::Cf, data.mid(1), 0, low};
    case 3:
        if (size >= 3 && low <= quint8(FlowStatus::Overflow))
            return Pci{PciType::Fc, {}, 0, 0, FlowStatus(low), quint8(data[1]), quint8(data[2])};
        break;
    }
    return std::nullopt;
}

QByteArray encodeSf(const QByteArray &payload, bool fd)
{
    if (payload.isEmpty() || payload.size() > (fd ? 62 : 7))
        return {};
    QByteArray data;
    if (payload.size() > 7)
        data.append(char(0));
    data.append(char(payload.size()));
    data.append(payload);
    return data;
}

QByteArray encodeFf(const QByteArray &payload, int txDl)
{
    const auto size = payload.size();
    if (txDl < 8 || !Can::isValidFdLength(txDl) || size > MaxPayloadBytes || size <= (txDl == 8 ? 7 : txDl - 2))
        return {};
    QByteArray data(2, char(0));
    if (size <= 4095) {
        data[0] = char(0x10 | (size >> 8));
        data[1] = char(size & 0xFF);
    } else {
        data[0] = char(0x10);
        data.resize(6);
        qToBigEndian(quint32(size), data.data() + 2);
    }
    data.append(payload.constData(), txDl - data.size());
    return data;
}

QByteArray encodeCf(quint8 sn, const QByteArray &payload)
{
    QByteArray data(1, char(0x20 | (sn & 0x0F)));
    data.append(payload);
    return data;
}

QByteArray encodeFc(FlowStatus fs, quint8 bs, quint8 stMin)
{
    const char bytes[] = {char(0x30 | quint8(fs)), char(bs), char(stMin)};
    return QByteArray(bytes, sizeof bytes);
}

void padFrame(QByteArray &data, bool fd, std::optional<quint8> pad)
{
    const qsizetype size = data.size();
    const auto padded = size <= 8 ? (pad ? 8 : size) : fd ? Can::fdPaddedLength(int(size)) : size;
    if (padded > size)
        data.append(QByteArray(padded - size, char(pad.value_or(0xCC))));
}

int stMinMs(quint8 raw) { return raw <= 0x7F ? int(raw) : raw >= 0xF1 && raw <= 0xF9 ? 1 : 127; }

} // namespace fhmi::IsoTp
