#include "core/j1939.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QRegularExpression>

namespace fhmi::J1939 {

Identifier unpack(quint32 id)
{
    const quint8 priority = (id >> 26) & 0x7;
    const quint8 edp = (id >> 25) & 0x1;
    const quint8 dp = (id >> 24) & 0x1;
    const quint8 pf = (id >> 16) & 0xFF;
    const quint8 ps = (id >> 8) & 0xFF;
    const bool isPdu1 = pf < 240;
    const quint32 pgn = (id >> 8) & (isPdu1 ? 0x3FF00u : 0x3FFFFu);
    return {priority, edp, dp, pf, ps, quint8(id), isPdu1, isPdu1 ? ps : GlobalAddress, pgn};
}

quint32 makeId(quint8 priority, quint32 pgn, quint8 da, quint8 sa)
{
    const bool isPdu1 = ((pgn >> 8) & 0xFF) < 240;
    return (quint32(priority & 0x7) << 26) | ((pgn & (isPdu1 ? 0x3FF00u : 0x3FFFFu)) << 8) |
           (isPdu1 ? quint32(da) << 8 : 0) | sa;
}

quint32 readPgn(const char *bytes)
{
    return quint8(bytes[0]) | (quint32(quint8(bytes[1])) << 8) | (quint32(quint8(bytes[2])) << 16);
}

void writePgn(char *bytes, quint32 pgn)
{
    bytes[0] = char(pgn & 0xFF);
    bytes[1] = char((pgn >> 8) & 0xFF);
    bytes[2] = char((pgn >> 16) & 0xFF);
}

std::optional<quint8> parseNodeAddress(const QString &text, QString *error)
{
    if (error)
        error->clear();
    const QString address = text.trimmed();
    if (address.isEmpty())
        return std::nullopt;
    static const QRegularExpression pattern(QStringLiteral("^(?:0[xX])?([0-9A-Fa-f]{1,2})$"));
    const auto match = pattern.match(address);
    if (match.hasMatch()) {
        const uint value = match.capturedView(1).toUInt(nullptr, 16);
        if (value < NullAddress)
            return quint8(value);
    }
    if (error)
        *error = QCoreApplication::translate("fhmi", "本地节点地址无效：%1（请输入 00–FD 的十六进制地址，或留空仅监听）")
                     .arg(address);
    return std::nullopt;
}

namespace {

quint32 pdu1Key(quint32 id)
{
    return nonPriorityKey(id) & ~0xFF00u;
}

void insertUnique(QHash<quint32, std::optional<quint32>> &index, quint32 key, quint32 id)
{
    const auto it = index.find(key);
    if (it == index.end())
        index.insert(key, id);
    else
        it->reset();
}

} // namespace

void IdIndex::add(quint32 id)
{
    if (m_exact.contains(id))
        return;
    m_exact.insert(id);
    m_byPriorityKey.tryEmplace(nonPriorityKey(id), id);
    const auto fields = unpack(id);
    if (fields.isPdu1) {
        insertUnique(m_byPdu1, pdu1Key(id), id);
        if (fields.da >= NullAddress)
            insertUnique(m_byWildcardPdu1, pdu1Key(id), id);
    }
}

std::optional<quint32> IdIndex::find(quint32 id) const
{
    if (m_exact.contains(id))
        return id;
    const auto it = m_byPriorityKey.constFind(nonPriorityKey(id));
    if (it != m_byPriorityKey.cend())
        return *it;
    const auto fields = unpack(id);
    if (!fields.isPdu1)
        return std::nullopt;
    return (fields.da == GlobalAddress ? m_byPdu1 : m_byWildcardPdu1).value(pdu1Key(id));
}

} // namespace fhmi::J1939
