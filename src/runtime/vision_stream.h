#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSize>
#include <QtCore/QString>
#include <QtCore/QTimer>
#include <QtGui/QImage>

class QNetworkAccessManager;
class QNetworkReply;
class QTcpSocket;

namespace fhmi {

// Decodes ONLY allowlisted raster formats (jpeg, jpg, png, bmp, webp; never SVG) with dimension/pixel caps
// (<= 4096 per side, <= 16M pixels) checked via QImageReader::size() before allocating pixel buffers.
QImage decodeSafeRasterImage(const QByteArray &bytes, const QByteArray &forcedFormat = {});

// Returns true if path is a Windows UNC / network share path (\\... or //...) or remote file:// URL.
bool isUncOrNetworkPath(const QString &path);

// Safely loads a local raster image (blocking UNC/network paths, enforcing <= 8 MiB file size,
// optional base-directory containment without '..' traversal, and raster-only decoding).
QImage loadSafeLocalRasterImage(const QString &sourcePath, const QString &assetBaseDir,
                                bool restrictToBaseDir = false);

class VisionStreamClient : public QObject
{
    Q_OBJECT

  public:
    static constexpr qsizetype kMaxBufferBytes = 8 * 1024 * 1024;
    static constexpr int kMinPollIntervalMs = 100;
    static constexpr int kMaxPollIntervalMs = 10000;
    static constexpr int kHttpRequestTimeoutMs = 3000;
    static constexpr int kMjpegStallTimeoutMs = 10000;
    static constexpr int kWsHandshakeTimeoutMs = 5000;

    struct Config
    {
        QString sourceMode;
        QString sourceUrl;
        QString assetBaseDir;
        int pollIntervalMs = 250;
        bool restrictLocalToBaseDir = false;
    };

    explicit VisionStreamClient(QObject *parent = nullptr);
    ~VisionStreamClient() override;

    void configure(const Config &config);
    Config config() const { return m_config; }

    void setSyntheticDefect(bool defect);
    bool syntheticDefect() const { return m_syntheticDefect; }

    void start();
    void stop();

    bool isRunning() const { return m_running; }
    bool isConnected() const { return m_connected; }
    QString statusText() const { return m_statusText; }
    QString lastError() const { return m_lastError; }

    // Procedural industrial AOI camera feed (640x400 default), also used for static Designer/SelfCheck previews.
    static QImage renderSyntheticInspectionFrame(quint64 frameIndex, qint64 timestampMs, bool defect,
                                                 const QSize &size = QSize(640, 400));

  signals:
    void frameReady(const QImage &frame, qint64 timestampMs);
    void statusChanged(const QString &status, bool connected, const QString &error);

  private:
    enum class Mode
    {
        LocalOrSynthetic,
        HttpMjpeg,
        HttpSnapshotPoll,
        WebSocket,
    };

    static Mode parseMode(const QString &modeText);
    static int backoffDelayMs(int attempt);

    void setStatus(const QString &status, bool connected, const QString &error = {});
    void scheduleReconnect(const QString &error);
    void resetTransport();
    void ensureNetworkManager();

    // Mode 1: HTTP MJPEG
    void startMjpeg();
    bool checkMjpegMetaData(QNetworkReply *reply);
    void onMjpegMetaDataChanged(QNetworkReply *reply);
    void onMjpegReadyRead(QNetworkReply *reply);
    void processMjpegBuffer(QNetworkReply *reply);
    void onMjpegFinished(QNetworkReply *reply);
    void onMjpegStallTimeout();

    // Mode 2: HTTP Snapshot Polling
    void startSnapshotPolling();
    void requestSnapshot();
    void onSnapshotReadyRead(QNetworkReply *reply);
    void onSnapshotFinished(QNetworkReply *reply);
    void onSnapshotTimeout();

    // Mode 3: Lightweight RFC 6455 WebSocket over QTcpSocket
    void startWebSocket();
    void onWsConnected(QTcpSocket *socket);
    void onWsReadyRead(QTcpSocket *socket);
    void onWsDisconnected(QTcpSocket *socket);
    void onWsError(QTcpSocket *socket);
    void onWsHandshakeTimeout();
    bool processWsHandshake(QTcpSocket *socket);
    void processWsFrames(QTcpSocket *socket);
    void handleWsMessage(quint8 opcode, const QByteArray &payload);
    void sendWsMaskedFrame(QTcpSocket *socket, quint8 opcode, const QByteArray &payload);

    // Mode 4: Local static image or synthetic AOI feed
    void startLocalOrSynthetic();
    void emitSyntheticFrame();

    Config m_config;
    Mode m_mode = Mode::LocalOrSynthetic;
    bool m_running = false;
    bool m_connected = false;
    bool m_syntheticDefect = false;
    QString m_statusText;
    QString m_lastError;

    QNetworkAccessManager *m_nam = nullptr;
    QPointer<QNetworkReply> m_reply;
    QPointer<QTcpSocket> m_wsSocket;

    QTimer m_pollTimer;
    QTimer m_requestTimeoutTimer;
    QTimer m_mjpegStallTimer;
    QTimer m_wsHandshakeTimer;
    QTimer m_reconnectTimer;
    QTimer m_syntheticTimer;

    QByteArray m_mjpegBuffer;
    QByteArray m_mjpegBoundary;
    bool m_mjpegMetaChecked = false;
    QByteArray m_snapshotBuffer;
    bool m_snapshotOverflow = false;

    QByteArray m_wsReadBuffer;
    QByteArray m_wsFragmentBuffer;
    QString m_wsKey;
    QByteArray m_wsExpectedAccept;
    QString m_wsRequestPath;
    QString m_wsHostHeader;
    bool m_wsHandshakeDone = false;
    quint8 m_wsFragmentOpcode = 0;

    int m_reconnectAttempt = 0;
    quint64 m_syntheticFrameIndex = 0;
};

using VisionStream = VisionStreamClient;

} // namespace fhmi
