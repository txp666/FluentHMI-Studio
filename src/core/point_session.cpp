#include "core/point_session.h"

namespace fhmi {

QString pointSessionMatchKey(QStringView protocolId, QStringView sourceCardId, QStringView address,
                             QStringView dataType)
{
    return protocolId.trimmed().toString() + QLatin1Char('|') + sourceCardId.trimmed().toString() + QLatin1Char('|') +
           address.trimmed().toString() + QLatin1Char('|') + dataType.trimmed().toString();
}

QString PointNeed::matchKey() const
{
    return pointSessionMatchKey(protocolId, sourceCardId, address, dataType);
}

bool PointNeed::operator==(const PointNeed &other) const
{
    return protocolId == other.protocolId && sourceCardId == other.sourceCardId && address == other.address &&
           dataType == other.dataType && periodMs == other.periodMs && extra == other.extra;
}

bool PointWriteCommand::operator==(const PointWriteCommand &other) const
{
    return protocolId == other.protocolId && targetId == other.targetId && address == other.address &&
           dataType == other.dataType && value == other.value && extra == other.extra;
}

QString PointSample::matchKey() const
{
    return pointSessionMatchKey(protocolId, sourceCardId, address, dataType);
}

} // namespace fhmi
