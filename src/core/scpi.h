#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QStringView>
#include <QtCore/QVariant>
#include <QtCore/QVector>

#include <optional>

namespace fhmi::Scpi {

inline constexpr qint64 MaxBlockBytes = 4 * 1024 * 1024;
inline constexpr qint64 MaxTextLineBytes = 256 * 1024;

inline const QString TransportTcpRaw = QStringLiteral("TCP Raw");
inline const QString TransportSerial = QStringLiteral("Serial");
inline const QString TerminatorLf = QStringLiteral("LF (\\n)");
inline const QString TerminatorCrLf = QStringLiteral("CRLF (\\r\\n)");
inline const QString TerminatorCr = QStringLiteral("CR (\\r)");

struct Config
{
    QString transport = TransportTcpRaw;
    QString host = QStringLiteral("127.0.0.1");
    int port = 5025;
    QString portName;
    int baudRate = 115200;
    int dataBits = 8;
    QString parity = QStringLiteral("None");
    QString stopBits = QStringLiteral("1");
    QString flowControl = QStringLiteral("无"); // i18n: value
    QString terminator = TerminatorLf;
    bool queryIdnOnConnect = true;
    bool checkSystErr = false;
    int periodMs = 500;
    int timeoutMs = 1500;
    int reconnectIntervalMs = 2000;
    bool autoConnect = false;
    bool autoReconnect = true;
};

struct Point
{
    QString command;
    QString dataType = QStringLiteral("float64");
    QString writeTemplate;
    int fieldIndex = 0;
    QString blockElement = QStringLiteral("float32_le");
    QString blockMetric = QStringLiteral("peak_to_peak");
    double scale = 1.0;
    double offset = 0.0;
    int periodMs = 0;
    QString access = QStringLiteral("R");

    bool isReadable() const { return access != QLatin1String("W"); }
    bool isWritable() const { return access != QLatin1String("R"); }
    QString key() const;
    QString sampleAddress() const;

    bool operator==(const Point &other) const
    {
        return command == other.command && dataType == other.dataType && writeTemplate == other.writeTemplate &&
               fieldIndex == other.fieldIndex && blockElement == other.blockElement &&
               blockMetric == other.blockMetric && scale == other.scale && offset == other.offset &&
               periodMs == other.periodMs && access == other.access;
    }
    bool operator!=(const Point &other) const { return !(*this == other); }
};

enum class FrameStatus
{
    Incomplete,
    Complete,
    Malformed,
};

struct ParsedFrame
{
    bool isBinaryBlock = false;
    QByteArray payload;
    qsizetype consumedBytes = 0;
};

struct DecodedValue
{
    QVariant value;
    bool overload = false;
    QString detail;
    QVector<double> waveform;
};

QStringList transports();
QStringList terminators();
QStringList dataTypes();
QStringList blockElements();
QStringList blockMetrics();
QStringList accessModes();
int integerBitWidth(QStringView dataType);
QByteArray terminatorBytes(QStringView terminator);

FrameStatus inspectResponse(const QByteArray &buffer, const QString &terminator, ParsedFrame *out,
                            QString *error = nullptr, bool expectBinaryBlock = false);
bool decodeResponse(const Point &point, const ParsedFrame &frame, DecodedValue *out, QString *error = nullptr);
bool invertNumericWriteScaling(const Point &point, const QVariant &engValue, QVariant *wireValueOut,
                               QString *error = nullptr);
bool formatWriteCommand(const QString &writeTemplate, const QVariant &value, QString *out, QString *error = nullptr);

std::optional<Config> config(const QJsonObject &properties, QString *error = nullptr);
std::optional<Point> point(const QJsonObject &object, QString *error = nullptr);
QJsonObject pointJson(const Point &point);
QString writeValueProblem(const QJsonObject &properties, const Point &point, QStringView widgetType);

bool usesScpi(const QJsonArray &widgets, const QJsonObject &logic = {});
bool validateWidgets(const QJsonArray &widgets, QString *error = nullptr, bool allowExternalReferences = false);

} // namespace fhmi::Scpi
