#include "core/can_settings.h"

#include "core/zlg_models.h"

namespace fhmi::CanAdapter {

namespace {

CanAdapterCaps zlgCaps(const QString &zlgModel)
{
    CanAdapterCaps caps;
    caps.channelList = false; // no device listing: the model, device index and channel are chosen
    const auto *found = zlg::findModel(zlgModel);
    const zlg::Family family = found ? found->family : zlg::Family::CanFd;
    caps.samplePoint = family == zlg::Family::Sja1000;
    caps.dataSamplePoint = false;
    caps.customTiming = found != nullptr;
    caps.fd = family == zlg::Family::CanFd;
    caps.autoRecover = true;
    caps.termination = found && found->termination;
    if (found) {
        caps.channelCount = found->channels;
        const auto options = [](const auto &rates) {
            QStringList result;
            for (quint32 rate : rates)
                result.prepend(bitrateText(rate));
            return result;
        };
        if (caps.fd) {
            caps.nominalBitrates = options(zlg::kFdArbitrationRates);
            caps.dataBitrates = options(zlg::kFdDataRates);
        } else {
            caps.nominalBitrates = options(zlg::kClassicRates);
        }
    }
#ifndef Q_OS_WIN
    caps.supported = false;
#endif
    return caps;
}

} // namespace

CanAdapterCaps caps(const QString &adapter, const QString &zlgModel)
{
    CanAdapterCaps caps;
    if (adapter == Pcan) {
        caps.autoRecover = true;
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
        caps.supported = false;
#endif
        return caps;
    }
    if (adapter == Zlg) {
        return zlgCaps(zlgModel);
    }
    if (adapter == SocketCan || adapter == Virtual) {
        const bool systemChannel = adapter == SocketCan;
        caps.channelList = systemChannel;
        caps.autoRecover = systemChannel;
#ifndef Q_OS_LINUX
        caps.supported = !systemChannel;
#endif
        caps.bitrate = false;
        caps.samplePoint = false;
        caps.dataSamplePoint = false;
        caps.listenOnly = false;
        caps.customTiming = false;
        return caps;
    }
    // slcan: S0–S8 only.
    caps.samplePoint = false;
    caps.fd = false;
    caps.dataSamplePoint = false;
    caps.customTiming = false;
    return caps;
}

QStringList nominalBitratePresets()
{
    return {QStringLiteral("10k"), QStringLiteral("20k"), QStringLiteral("50k"), QStringLiteral("100k"),
            QStringLiteral("125k"), QStringLiteral("250k"), QStringLiteral("500k"), QStringLiteral("800k"),
            QStringLiteral("1M")};
}

QStringList dataBitratePresets()
{
    return {QStringLiteral("1M"), QStringLiteral("2M"), QStringLiteral("4M"), QStringLiteral("5M"),
            QStringLiteral("8M")};
}

QString bitrateText(quint32 bitrate)
{
    if (bitrate >= 1000000 && bitrate % 100000 == 0) {
        return QString::number(bitrate / 1e6) + QLatin1Char('M');
    }
    if (bitrate >= 1000) {
        return QString::number(bitrate / 1e3) + QLatin1Char('k');
    }
    return QString::number(bitrate);
}

} // namespace fhmi::CanAdapter
