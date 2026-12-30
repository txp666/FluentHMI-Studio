#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QStringView>
#include <QtCore/QVariant>

#include <array>
#include <optional>

namespace fhmi::Ads {

inline constexpr qsizetype MaxFramePayloadBytes = 256 * 1024;
inline constexpr int MaxSumUpPoints = 64;
inline constexpr quint16 DefaultTcpPort = 48898;
inline constexpr quint16 DefaultAmsPort = 851;
inline constexpr quint16 DefaultSourcePort = 32905;

// ADS Command IDs
inline constexpr quint16 CmdReadDeviceInfo = 0x0001;
inline constexpr quint16 CmdRead = 0x0002;
inline constexpr quint16 CmdWrite = 0x0003;
inline constexpr quint16 CmdReadState = 0x0004;
inline constexpr quint16 CmdReadWrite = 0x0009;

// ADS State Flags
inline constexpr quint16 StateFlagRequest = 0x0004;
inline constexpr quint16 StateFlagResponse = 0x0005;

// ADS IndexGroups
inline constexpr quint32 IdxGrpSymHndByName = 0xF003;
inline constexpr quint32 IdxGrpSymValByHnd = 0xF005;
inline constexpr quint32 IdxGrpSymReleaseHnd = 0xF006;
inline constexpr quint32 IdxGrpSumUpRead = 0xF080;
inline constexpr quint32 IdxGrpPlcMemory = 0x4020;
inline constexpr quint32 IdxGrpPlcMemoryBit = 0x4021;
inline constexpr quint32 IdxGrpInput = 0xF020;
inline constexpr quint32 IdxGrpInputBit = 0xF021;
inline constexpr quint32 IdxGrpOutput = 0xF030;
inline constexpr quint32 IdxGrpOutputBit = 0xF031;

using NetId = std::array<quint8, 6>;

bool parseNetId(QStringView text, NetId *out = nullptr, QString *error = nullptr);
QString formatNetId(const NetId &netId);
NetId deriveNetIdFromIpv4(const QString &hostOrIp, quint8 fifth = 1, quint8 sixth = 1);

struct Config
{
    QString host = QStringLiteral("127.0.0.1");
    int port = DefaultTcpPort;
    QString targetNetId = QStringLiteral("auto");
    int amsPort = DefaultAmsPort;
    QString sourceNetId = QStringLiteral("auto");
    int sourcePort = DefaultSourcePort;
    int periodMs = 250;
    int timeoutMs = 1500;
    int reconnectIntervalMs = 2000;
    bool autoConnect = false;
    bool autoReconnect = true;
};

struct Address
{
    bool isSymbolic = true;
    QString symbolName;
    quint32 indexGroup = 0;
    quint32 indexOffset = 0;
    bool isBit = false;
    int bitIndex = -1; // 0..7 if .bit suffix on direct byte address; -1 otherwise
    QString canonical;

    bool operator==(const Address &other) const
    {
        if (isSymbolic != other.isSymbolic)
            return false;
        if (isSymbolic)
            return symbolName == other.symbolName && canonical == other.canonical;
        return indexGroup == other.indexGroup && indexOffset == other.indexOffset && isBit == other.isBit &&
               bitIndex == other.bitIndex && canonical == other.canonical;
    }
    bool operator!=(const Address &other) const { return !(*this == other); }
};

struct Point
{
    Address address;
    QString dataType = QStringLiteral("float32");
    int stringLen = 80; // 1..255; wire bytes = stringLen + 1 including NUL terminator
    double scale = 1.0;
    double offset = 0.0;
    int periodMs = 0;
    QString access = QStringLiteral("RW");

    bool isWritable() const { return access != QLatin1String("R"); }
    bool isReadable() const { return access != QLatin1String("W"); }
    quint32 wireByteSize() const;
    QString key() const;
    QString sampleAddress() const;

    bool operator==(const Point &other) const
    {
        return address == other.address && dataType == other.dataType && stringLen == other.stringLen &&
               scale == other.scale && offset == other.offset && periodMs == other.periodMs && access == other.access;
    }
    bool operator!=(const Point &other) const { return !(*this == other); }
};

struct AmsHeader
{
    NetId targetNetId{};
    quint16 targetPort = DefaultAmsPort;
    NetId sourceNetId{};
    quint16 sourcePort = DefaultSourcePort;
    quint16 commandId = 0;
    quint16 stateFlags = 0;
    quint32 errorCode = 0;
    quint32 invokeId = 0;
};

enum class FrameStatus
{
    Incomplete,
    Complete,
    Malformed,
};

struct ParsedFrame
{
    AmsHeader header;
    QByteArray data;
    qsizetype consumedBytes = 0;
};

struct SumUpReadItem
{
    quint32 indexGroup = 0;
    quint32 indexOffset = 0;
    quint32 readLength = 0;
};

struct SumUpReadResultItem
{
    quint32 adsResult = 0;
    QByteArray data;
};

QStringList dataTypes();
QStringList accessModes();
int integerBitWidth(QStringView dataType);

bool parseAddress(QStringView raw, Address *out = nullptr, QString *error = nullptr);

std::optional<Config> config(const QJsonObject &props, QString *error = nullptr);
std::optional<Point> point(const QJsonObject &obj, QString *error = nullptr);
QJsonObject pointJson(const Point &pt);
QString pointSummary(const Point &pt);
QString writeValueProblem(const QJsonObject &settings, const Point &pt, QStringView widgetType = {});

bool decodeBytes(const Point &pt, const QByteArray &rawBytes, QVariant *out, QString *error = nullptr);
bool encodeValue(const Point &pt, const QVariant &engValue, QByteArray *wireBytesOut, QString *error = nullptr);

FrameStatus inspectAmsTcpFrame(const QByteArray &buf, ParsedFrame *out, QString *error = nullptr);
QByteArray encodeAmsTcpFrame(const AmsHeader &header, const QByteArray &payload);
QByteArray encodeReadDeviceInfoRequest(const AmsHeader &hdr);
QByteArray encodeReadStateRequest(const AmsHeader &hdr);
QByteArray encodeReadRequest(const AmsHeader &hdr, quint32 indexGroup, quint32 indexOffset, quint32 readLength);
QByteArray encodeWriteRequest(const AmsHeader &hdr, quint32 indexGroup, quint32 indexOffset,
                              const QByteArray &writeData);
QByteArray encodeReadWriteRequest(const AmsHeader &hdr, quint32 indexGroup, quint32 indexOffset, quint32 readLength,
                                  const QByteArray &writeData);
QByteArray encodeGetSymHandleRequest(const AmsHeader &hdr, const QString &symbolName);
QByteArray encodeReleaseSymHandleRequest(const AmsHeader &hdr, quint32 handle);
QByteArray encodeSumUpReadRequest(const AmsHeader &hdr, const QList<SumUpReadItem> &items);

bool decodeReadDeviceInfoResponse(const QByteArray &data, quint32 *adsResult, QString *deviceName, quint8 *major,
                                  quint8 *minor, quint16 *build, QString *error = nullptr);
bool decodeReadStateResponse(const QByteArray &data, quint32 *adsResult, quint16 *adsState, quint16 *deviceState,
                             QString *error = nullptr);
bool decodeReadResponse(const QByteArray &data, quint32 *adsResult, QByteArray *payload, QString *error = nullptr);
bool decodeWriteResponse(const QByteArray &data, quint32 *adsResult, QString *error = nullptr);
bool decodeReadWriteResponse(const QByteArray &data, quint32 *adsResult, QByteArray *payload, QString *error = nullptr);
bool decodeSumUpReadResponse(const QByteArray &data, const QList<SumUpReadItem> &requested, quint32 *topAdsResult,
                             QList<SumUpReadResultItem> *resultsOut, QString *error = nullptr);

QString adsErrorString(quint32 code);
QString adsStateName(quint16 adsState);

bool usesAds(const QJsonArray &widgets, const QJsonObject &logic = {});
bool validateWidgets(const QJsonArray &widgets, QString *error = nullptr, bool allowExternalReferences = false);

} // namespace fhmi::Ads
