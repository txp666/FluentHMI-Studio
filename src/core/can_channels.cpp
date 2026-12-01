#include "core/can_channels.h"

#include "core/can_timing.h"
#include "core/zlg_models.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QSet>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace fhmi {
namespace {

QString tr(const char *message) { return QCoreApplication::translate("fhmi", message); }

struct StringProperty
{
    const char *key;
    QString CanChannelTarget::*member;
};

constexpr StringProperty stringProperties[]{
    {"id", &CanChannelTarget::id},
    {"name", &CanChannelTarget::name},
    {"channel", &CanChannelTarget::channel},
    {"bitrate", &CanChannelTarget::bitrate},
    {"dataBitrate", &CanChannelTarget::dataBitrate},
    {"dbcFile", &CanChannelTarget::dbcFile},
    {"canTransport", &CanChannelTarget::canTransport},
    {"canLocalAddress", &CanChannelTarget::canLocalAddress},
    {"canIsoTpRole", &CanChannelTarget::canIsoTpRole},
};

QString rowProblem(qsizetype row, const QString &key)
{
    return tr("第 %1 行的 %2 无效").arg(row + 1).arg(key);
}

CanAdapterCaps cardCaps(const QJsonObject &properties)
{
    return CanAdapter::caps(properties.value(QStringLiteral("defaultAdapter")).toString(CanAdapter::Pcan),
                            properties.value(QStringLiteral("zlgModel")).toString(QStringLiteral("USBCANFD-200U")));
}

bool normalizeBitrate(QString &rate, const QStringList &presets)
{
    if (rate.isEmpty())
        return true;
    const auto match = std::find_if(presets.cbegin(), presets.cend(), [&](const QString &preset) {
        return rate.compare(preset, Qt::CaseInsensitive) == 0;
    });
    if (match == presets.cend())
        return false;
    rate = *match;
    return true;
}

} // namespace

bool CanChannelTarget::operator==(const CanChannelTarget &other) const
{
    return std::tie(id, name, channel, zlgChannel, bitrate, canFd, dataBitrate, dbcFile, canTransport,
                    canLocalAddress, canIsoTpRole) ==
           std::tie(other.id, other.name, other.channel, other.zlgChannel, other.bitrate, other.canFd,
                    other.dataBitrate, other.dbcFile, other.canTransport, other.canLocalAddress, other.canIsoTpRole);
}

bool isCanChannelId(QStringView id)
{
    return id.size() == 4 && id.startsWith(QLatin1String("CAN")) && id.back() >= u'0' && id.back() <= u'7';
}

QString normalizeCanChannels(QList<CanChannelTarget> &channels, const QJsonObject &cardProperties)
{
    if (channels.size() > 8)
        return tr("每张 CAN 连接卡最多配置 8 个通道");

    const auto nominalRates = CanAdapter::nominalBitratePresets();
    auto dataRates = CanAdapter::dataBitratePresets();
    for (quint32 rate : zlg::kFdDataRates)
        dataRates.append(CanAdapter::bitrateText(rate));
    const int channelCount = cardCaps(cardProperties).channelCount;
    QSet<QString> ids;
    QSet<int> indices;
    for (qsizetype row = 0; row < channels.size(); ++row) {
        auto &target = channels[row];
        for (const auto &property : stringProperties)
            target.*property.member = (target.*property.member).trimmed();
        target.id = target.id.isEmpty() ? QStringLiteral("CAN%1").arg(row) : target.id.toUpper();
        if (!isCanChannelId(target.id))
            return rowProblem(row, QStringLiteral("id"));
        if (ids.contains(target.id))
            return tr("重复的 CAN 子通道 %1").arg(target.id);
        ids.insert(target.id);

        const int index = target.zlgChannel.value_or(int(row));
        if (index < 0 || index > 7)
            return rowProblem(row, QStringLiteral("zlgChannel"));
        if (channelCount > 0 && index >= channelCount)
            return tr("%1 的 ZLG 通道索引必须在 0–%2 之间").arg(target.id).arg(channelCount - 1);
        if (indices.contains(index))
            return tr("重复的 ZLG 通道索引 %1").arg(index);
        indices.insert(index);

        if (!normalizeBitrate(target.bitrate, nominalRates))
            return rowProblem(row, QStringLiteral("bitrate"));
        if (!normalizeBitrate(target.dataBitrate, dataRates))
            return rowProblem(row, QStringLiteral("dataBitrate"));
        if (!target.canTransport.isEmpty() && !CanTransportMode::options().contains(target.canTransport))
            return rowProblem(row, QStringLiteral("canTransport"));
        if (!target.canIsoTpRole.isEmpty() && !IsoTpRole::options().contains(target.canIsoTpRole))
            return rowProblem(row, QStringLiteral("canIsoTpRole"));
    }
    return {};
}

QList<CanChannelTarget> parseCanChannels(const QJsonValue &value, QString *error, const QJsonObject &cardProperties)
{
    const auto fail = [error](const QString &problem) {
        if (error)
            *error = problem;
        return QList<CanChannelTarget>();
    };
    if (error)
        error->clear();
    if (value.isUndefined())
        return {};
    if (!value.isArray())
        return fail(tr("CAN 通道必须是列表"));
    const auto array = value.toArray();
    if (array.size() > 8)
        return fail(tr("每张 CAN 连接卡最多配置 8 个通道"));

    QList<CanChannelTarget> channels;
    for (const auto &item : array) {
        const auto row = channels.size();
        if (!item.isObject())
            return fail(tr("第 %1 行必须是 CAN 通道对象").arg(row + 1));
        const auto object = item.toObject();
        CanChannelTarget target;
        for (const auto &property : stringProperties) {
            const auto field = object.value(QLatin1String(property.key));
            if (!field.isUndefined() && !field.isString())
                return fail(rowProblem(row, QString::fromLatin1(property.key)));
            target.*property.member = field.toString();
        }
        const auto zlgChannel = object.value(QStringLiteral("zlgChannel"));
        if (!zlgChannel.isUndefined()) {
            const double num = zlgChannel.toDouble(-1);
            if (!zlgChannel.isDouble() || !std::isfinite(num) || std::trunc(num) != num)
                return fail(rowProblem(row, QStringLiteral("zlgChannel")));
            target.zlgChannel = int(num);
        }
        const auto fd = object.value(QStringLiteral("canFd"));
        if (!fd.isUndefined()) {
            if (!fd.isBool())
                return fail(rowProblem(row, QStringLiteral("canFd")));
            target.canFd = fd.toBool();
        }
        channels.append(std::move(target));
    }
    if (const auto problem = normalizeCanChannels(channels, cardProperties); !problem.isEmpty())
        return fail(problem);
    return channels;
}

QJsonArray toJson(const QList<CanChannelTarget> &channels)
{
    QJsonArray array;
    for (const auto &target : channels) {
        QJsonObject object;
        for (const auto &property : stringProperties) {
            const auto &value = target.*property.member;
            if (!value.isEmpty())
                object.insert(QLatin1String(property.key), value);
        }
        if (target.zlgChannel)
            object.insert(QStringLiteral("zlgChannel"), *target.zlgChannel);
        if (target.canFd)
            object.insert(QStringLiteral("canFd"), *target.canFd);
        array.append(object);
    }
    return array;
}

QList<CanChannelTarget> configuredCanChannels(const QJsonObject &properties)
{
    return parseCanChannels(properties.value(QStringLiteral("canChannels")), nullptr, properties);
}

CanSettings resolveCanChannelSettings(const CanSettings &cardSettings, const QJsonObject &cardProperties,
                                      const CanChannelTarget &target, int row, const QList<CanChannel> &detectedChannels)
{
    auto settings = cardSettings;
    settings.channel = target.channel.trimmed();
    if (settings.adapter == CanAdapter::Zlg) {
        settings.channelIndex = target.zlgChannel.value_or(row);
    } else if (settings.channel.isEmpty()) {
        if (settings.adapter == CanAdapter::SocketCan)
            settings.channel = QStringLiteral("can%1").arg(row);
        else if (settings.adapter == CanAdapter::Pcan && row >= 0 && row < detectedChannels.size())
            settings.channel = detectedChannels.at(row).id;
    }

    if (!target.bitrate.isEmpty())
        settings.bitrate = CanBitTiming::bitrateValue(target.bitrate);
    if (!target.dataBitrate.isEmpty())
        settings.dataBitrate = CanBitTiming::bitrateValue(target.dataBitrate);
    settings.fd = CanAdapter::caps(settings.adapter, settings.zlgModel).fdEnabled(target.canFd.value_or(settings.fd));
    const QString configuredMode = cardProperties.value(QStringLiteral("canTransport")).toString(settings.transport);
    if (!target.canTransport.isEmpty() &&
        (target.canTransport != settings.transport || target.canTransport != configuredMode)) {
        const int configuredDefault = CanTransportMode::defaultIntervalMs(configuredMode);
        const int configuredInterval = cardProperties.value(QStringLiteral("canTpIntervalMs")).toInt(configuredDefault);
        const bool keptDefault = configuredInterval == configuredDefault &&
                                 (settings.effectiveTpIntervalMs() == CanTransportMode::defaultIntervalMs(settings.transport) ||
                                  settings.effectiveTpIntervalMs() == configuredDefault);
        settings.transport = target.canTransport;
        if (keptDefault)
            settings.tpIntervalMs = CanTransportMode::defaultIntervalMs(settings.transport);
        else if (!settings.tpIntervalMs)
            settings.tpIntervalMs = configuredInterval;
    }
    if (!settings.transportEnabled())
        settings.localAddress.clear();
    else if (!target.canLocalAddress.isEmpty())
        settings.localAddress = target.canLocalAddress;
    else if (!cardSettings.transportEnabled())
        settings.localAddress = cardProperties.value(QStringLiteral("canLocalAddress")).toString(settings.localAddress).trimmed();
    if (!target.canIsoTpRole.isEmpty())
        settings.isoTpRole = target.canIsoTpRole;
    return settings;
}

QString effectiveCanChannelDbc(const QJsonObject &cardProperties, const CanChannelTarget &target)
{
    return target.dbcFile.isEmpty() ? cardProperties.value(QStringLiteral("dbcFile")).toString().trimmed() : target.dbcFile;
}

bool effectiveCanChannelFd(const QJsonObject &cardProperties, const CanChannelTarget &target)
{
    return cardCaps(cardProperties).fdEnabled(target.canFd.value_or(cardProperties.value(QStringLiteral("canFd")).toBool()));
}

QString canChannelLabel(const CanChannelTarget &target)
{
    return target.name.isEmpty() ? target.id : target.id + QStringLiteral(" · ") + target.name;
}

} // namespace fhmi
