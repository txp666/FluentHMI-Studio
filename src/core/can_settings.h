#pragma once

#include "core/isotp.h"
#include "core/j1939.h"

#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <optional>

namespace fhmi {

// What a CAN card connects with: the card's fields at the moment 连接 is clicked.
struct CanSettings
{
    QString adapter;      // CanAdapter::Pcan, Zlg, SocketCan, Slcan or Virtual
    QString channel;      // PCAN: the channel handle ("0x51"); SocketCAN: the interface; slcan: the serial port; Virtual: a named bus
    QString zlgModel;     // ZLG only
    int deviceIndex = 0;  // ZLG only
    int channelIndex = 0; // ZLG only
    quint32 bitrate = 500000;
    double samplePoint = 0.875;
    bool fd = false;
    quint32 dataBitrate = 2000000;
    double dataSamplePoint = 0.75;
    bool brs = true;
    QString customTiming; // PCAN: BRP,TSEG1,TSEG2,SJW[;...]; ZLG: SJA BTR/BRP, or model-specific ZCANPRO result
    bool autoRecover = false; // Opt-in; old projects retain manual recovery.
    bool listenOnly = false;
    bool termination = false;
    QString txInitialState; // explicit target=feedback mappings for first signal-based transmission only
    int txInitialMaxAgeMs = 2000;
    bool standardZlgTiming = false; // classic ZLG vendor presets instead of computed sample point
    QString transport; // CanTransportMode; empty also disables TP
    QString localAddress;
    std::optional<int> tpIntervalMs;
    QString isoTpPairs = IsoTp::DefaultPairs;
    QString isoTpRole = IsoTpRole::Tester;
    QString isoTpPadding = IsoTpPadding::PadCC;

    bool transportEnabled() const { return CanTransportMode::enabled(transport); }
    bool isIsoTp() const { return transport == CanTransportMode::IsoTp; }
    bool isJ1939Tp() const { return transport == CanTransportMode::J1939 || transport == CanTransportMode::Gb27930; }
    int effectiveTpIntervalMs() const { return tpIntervalMs.value_or(CanTransportMode::defaultIntervalMs(transport)); }
};

// A channel the card offers for an adapter: the value stored in CanSettings::channel, and what the user sees.
struct CanChannel
{
    QString id;
    QString label;
};

// Capabilities used by the designer, connection card and effective connection settings.
struct CanAdapterCaps
{
    bool autoRecover = false;
    bool supported = true; // built into this program on this OS
    bool channelList = true;
    bool bitrate = true;
    bool samplePoint = true;
    bool fd = true;
    bool dataSamplePoint = true;
    bool listenOnly = true;
    bool termination = false;
    bool customTiming = true;
    int channelCount = 0; // model-specific count, or 0 when unknown
    QStringList nominalBitrates; // empty: use the usual presets
    QStringList dataBitrates;
    bool fdEnabled(bool requested) const { return fd && requested; }
};

namespace CanAdapter {
inline const QString Pcan = QStringLiteral("PCAN");
inline const QString Zlg = QStringLiteral("ZLG");
inline const QString SocketCan = QStringLiteral("SocketCAN");
inline const QString Slcan = QStringLiteral("slcan");
inline const QString Virtual = QStringLiteral("虚拟 CAN"); // i18n: value

CanAdapterCaps caps(const QString &adapter, const QString &zlgModel = QString());
QStringList nominalBitratePresets();
QStringList dataBitratePresets();
// "500k", "1M": a bitrate as the card writes it.
QString bitrateText(quint32 bitrate);
} // namespace CanAdapter

} // namespace fhmi
