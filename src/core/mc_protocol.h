#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QStringView>
#include <QtCore/QVariant>

#include <optional>

namespace fhmi::Mc {

inline constexpr qsizetype MaxResponseBytes = 64 * 1024;
inline constexpr int MaxBatchWords = 960;
inline constexpr int MaxBatchBits = 3584;

inline const QString Frame3EBinary = QStringLiteral("3E Binary");
inline const QString Frame3EAscii = QStringLiteral("3E ASCII");
inline const QString WordOrderLowFirst = QStringLiteral("低字在前(CD AB)");  // i18n: value
inline const QString WordOrderHighFirst = QStringLiteral("高字在前(AB CD)"); // i18n: value

struct Config
{
    QString host = QStringLiteral("127.0.0.1");
    int port = 5000;
    QString frameType = Frame3EBinary;
    QString plcSeries = QStringLiteral("iQ-R / Q / L");
    int networkNo = 0;
    int pcNo = 255;
    int ioNo = 0x03FF;
    int stationNo = 0;
    int periodMs = 250;
    int timeoutMs = 1000;
    int reconnectIntervalMs = 2000;
    bool autoConnect = false;
    bool autoReconnect = true;
};

struct DeviceSpec
{
    QString name;
    quint8 code = 0;
    QString asciiCode;
    bool isBit = false;
    bool isHexAddress = false;
    quint32 maxAddress = 999999;
};

struct Address
{
    QString device;
    quint8 binaryCode = 0;
    QString asciiCode;
    quint32 number = 0;
    bool isBit = false;
    bool isHex = false;
    int wordBit = -1; // -1 for whole word/bit device, 0..15 for D100.5 / D100.A
    QString canonical;

    bool operator==(const Address &other) const { return canonical == other.canonical; }
    bool operator!=(const Address &other) const { return !(*this == other); }
};

struct Point
{
    Address address;
    QString dataType = QStringLiteral("uint16");
    QString wordOrder = WordOrderLowFirst;
    int stringLen = 16; // 1..128 for "string"
    int periodMs = 0;
    QString access = QStringLiteral("RW");

    bool isWritable() const { return access != QLatin1String("R"); }
    bool isBitAccess() const { return address.isBit || address.wordBit >= 0; }
    int wordCount() const;
    QString key() const;
    QString sampleAddress() const;

    bool operator==(const Point &other) const
    {
        return address == other.address && dataType == other.dataType && wordOrder == other.wordOrder &&
               stringLen == other.stringLen && periodMs == other.periodMs && access == other.access;
    }
    bool operator!=(const Point &other) const { return !(*this == other); }
};

struct Need
{
    QString sourceCardId;
    Point point;
};

struct ReadBlock
{
    QString device;
    quint8 deviceCode = 0;
    QString asciiCode;
    bool isBit = false;
    bool isHex = false;
    quint32 startAddress = 0;
    int count = 0;
    int periodMs = 0;
    QList<Point> points;

    QString blockKey() const;
};

enum class FrameStatus
{
    Incomplete,
    Complete,
    Malformed,
};

struct ResponseFrame
{
    quint16 endCode = 0;
    QByteArray data;
};

QStringList frameTypes();
QStringList plcSeriesList();
QStringList dataTypes();
QStringList wordOrders();
QStringList accessModes();
int integerBitWidth(QStringView dataType);
const QList<DeviceSpec> &deviceSpecs();
std::optional<DeviceSpec> findDeviceSpec(QStringView device);

bool parseAddress(const QString &raw, Address *out, QString *error = nullptr);

QList<ReadBlock> planReadBlocks(const QList<Point> &points, int maxWordSpan = 960, int maxWordGap = 16,
                                int maxBitSpan = 3584, int maxBitGap = 64);
QList<ReadBlock> planReadBlocks(const QList<Need> &needs, int maxWordSpan = 960, int maxWordGap = 16,
                                int maxBitSpan = 3584, int maxBitGap = 64);

QByteArray encodeBatchReadRequest(const Config &cfg, const ReadBlock &block);
QByteArray encodeBatchWriteWordsRequest(const Config &cfg, const Address &address, const QList<quint16> &words);
QByteArray encodeBatchWriteBitsRequest(const Config &cfg, const Address &address, const QList<bool> &bits);

FrameStatus inspectResponse(QStringView frameType, const QByteArray &buffer, qsizetype *frameLength,
                            QString *error = nullptr);
bool decodeResponse(QStringView frameType, const QByteArray &rawFrame, ResponseFrame *out, QString *error = nullptr);
bool decodeWordsFromResponse(QStringView frameType, const QByteArray &responseData, int expectedCount,
                             QList<quint16> *words, QString *error = nullptr);
bool decodeBitsFromResponse(QStringView frameType, const QByteArray &responseData, int expectedCount,
                            QList<bool> *bits, QString *error = nullptr);

QVariant decodePointFromWords(const Point &point, const QList<quint16> &words, int offsetWords);
QVariant decodePointFromBits(const Point &point, const QList<bool> &bits, int offsetBits);
bool encodePointToWords(const Point &point, const QVariant &value, QList<quint16> *words, QString *error = nullptr);
bool encodePointToBool(const QVariant &value, bool *bit, QString *error = nullptr);

std::optional<Config> config(const QJsonObject &properties, QString *error = nullptr);
std::optional<Point> point(const QJsonObject &object, QString *error = nullptr);
QJsonObject pointJson(const Point &point);
QString writeValueProblem(const QJsonObject &properties, const Point &point, QStringView widgetType);

bool usesMc(const QJsonArray &widgets, const QJsonObject &logic = {});
bool validateWidgets(const QJsonArray &widgets, QString *error = nullptr, bool allowExternalReferences = false);

} // namespace fhmi::Mc
