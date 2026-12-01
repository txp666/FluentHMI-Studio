#pragma once

#include "core/can_settings.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>

namespace fhmi {

struct CanChannelTarget
{
    QString id;
    QString name;
    QString channel;
    std::optional<int> zlgChannel;
    QString bitrate;
    std::optional<bool> canFd;
    QString dataBitrate;
    QString dbcFile;
    QString canTransport;
    QString canLocalAddress;
    QString canIsoTpRole;

    bool operator==(const CanChannelTarget &other) const;
};

bool isCanChannelId(QStringView id);
QList<CanChannelTarget> parseCanChannels(const QJsonValue &value, QString *error = nullptr,
                                       const QJsonObject &cardProperties = {});
QString normalizeCanChannels(QList<CanChannelTarget> &channels, const QJsonObject &cardProperties = {});
QJsonArray toJson(const QList<CanChannelTarget> &channels);
QList<CanChannelTarget> configuredCanChannels(const QJsonObject &properties);

CanSettings resolveCanChannelSettings(const CanSettings &cardSettings, const QJsonObject &cardProperties,
                                      const CanChannelTarget &target, int row,
                                      const QList<CanChannel> &detectedChannels = {});
QString effectiveCanChannelDbc(const QJsonObject &cardProperties, const CanChannelTarget &target);
bool effectiveCanChannelFd(const QJsonObject &cardProperties, const CanChannelTarget &target);
QString canChannelLabel(const CanChannelTarget &target);

} // namespace fhmi
