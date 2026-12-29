#include "runtime/vision_stream.h"

#include <QtCore/QBuffer>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRandomGenerator>
#include <QtCore/QUrl>
#include <QtCore/QtEndian>
#include <QtGui/QImageReader>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QRadialGradient>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QtNetwork/QTcpSocket>

#include <algorithm>
#include <array>
#include <cmath>

namespace fhmi {
namespace {

constexpr std::array<int, 5> kBackoffStepsMs = {500, 1000, 2000, 5000, 10000};
constexpr qsizetype kMaxWsHandshakeBytes = 64 * 1024;
constexpr qsizetype kMaxMjpegPartHeaderBytes = 16 * 1024;
constexpr int kSyntheticIntervalMs = 100; // ~10 FPS
constexpr int kMaxRasterDimension = 4096;
constexpr qint64 kMaxRasterPixels = 16LL * 1024LL * 1024LL;

bool isAllowedRasterFormat(const QByteArray &fmt)
{
    const QByteArray lower = fmt.trimmed().toLower();
    return lower == "jpeg" || lower == "jpg" || lower == "png" || lower == "bmp" || lower == "webp";
}

QByteArray extractMultipartBoundary(const QByteArray &contentTypeHeader)
{
    const QByteArray trimmed = contentTypeHeader.trimmed();
    if (!trimmed.toLower().startsWith("multipart/")) {
        return {};
    }
    const QList<QByteArray> params = trimmed.split(';');
    for (qsizetype i = 1; i < params.size(); ++i) {
        const QByteArray param = params.at(i).trimmed();
        const qsizetype eq = param.indexOf('=');
        if (eq <= 0) {
            continue;
        }
        if (param.left(eq).trimmed().toLower() != "boundary") {
            continue;
        }
        QByteArray val = param.mid(eq + 1).trimmed();
        if (val.size() >= 2 && val.startsWith('"') && val.endsWith('"')) {
            val = val.mid(1, val.size() - 2);
        }
        if (val.isEmpty()) {
            return {};
        }
        return val.startsWith("--") ? val : (QByteArrayLiteral("--") + val);
    }
    return {};
}

QByteArray generateWsKey()
{
    QByteArray raw(16, Qt::Uninitialized);
    auto *rng = QRandomGenerator::system();
    for (int i = 0; i < 16; i += 4) {
        const quint32 v = rng->generate();
        qToBigEndian(v, reinterpret_cast<uchar *>(raw.data() + i));
    }
    return raw.toBase64();
}

QByteArray computeWsAccept(const QByteArray &key)
{
    static const QByteArray kGuid = QByteArrayLiteral("258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
    return QCryptographicHash::hash(key + kGuid, QCryptographicHash::Sha1).toBase64();
}

} // namespace

QImage decodeSafeRasterImage(const QByteArray &bytes, const QByteArray &forcedFormat)
{
    if (bytes.isEmpty() || bytes.size() > VisionStreamClient::kMaxBufferBytes) {
        return {};
    }
    const QByteArray normalizedForced = forcedFormat.trimmed().toLower();
    if (!normalizedForced.isEmpty() && !isAllowedRasterFormat(normalizedForced)) {
        return {};
    }

    QBuffer buf;
    buf.setData(bytes);
    if (!buf.open(QIODevice::ReadOnly)) {
        return {};
    }

    QImageReader reader(&buf, normalizedForced);
    reader.setAutoDetectImageFormat(normalizedForced.isEmpty());
    reader.setDecideFormatFromContent(normalizedForced.isEmpty());

    const QByteArray fmt = normalizedForced.isEmpty() ? reader.format().trimmed().toLower() : normalizedForced;
    if (!isAllowedRasterFormat(fmt)) {
        return {};
    }

    const QSize sz = reader.size();
    if (!sz.isValid() || sz.width() <= 0 || sz.height() <= 0) {
        return {};
    }
    if (sz.width() > kMaxRasterDimension || sz.height() > kMaxRasterDimension) {
        return {};
    }
    if (qint64(sz.width()) * qint64(sz.height()) > kMaxRasterPixels) {
        return {};
    }

    QImage img = reader.read();
    if (img.isNull()) {
        return {};
    }
    if (img.width() <= 0 || img.height() <= 0 || img.width() > kMaxRasterDimension ||
        img.height() > kMaxRasterDimension || qint64(img.width()) * qint64(img.height()) > kMaxRasterPixels) {
        return {};
    }
    return img;
}

bool isUncOrNetworkPath(const QString &path)
{
    const QString trimmed = path.trimmed();
    if (trimmed.size() < 2) {
        return false;
    }
    const QChar c0 = trimmed.at(0);
    const QChar c1 = trimmed.at(1);
    if ((c0 == QLatin1Char('\\') || c0 == QLatin1Char('/')) &&
        (c1 == QLatin1Char('\\') || c1 == QLatin1Char('/'))) {
        return true;
    }
    if (trimmed.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        const QUrl url(trimmed);
        const QString host = url.host().trimmed();
        if (!host.isEmpty() && host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) != 0) {
            return true;
        }
    }
    return false;
}

QImage loadSafeLocalRasterImage(const QString &sourcePath, const QString &assetBaseDir, bool restrictToBaseDir)
{
    const QString trimmed = sourcePath.trimmed();
    if (trimmed.isEmpty() || isUncOrNetworkPath(trimmed)) {
        return {};
    }
    if (restrictToBaseDir) {
        const QString normalized = QDir::fromNativeSeparators(trimmed);
        const QStringList segments = normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (segments.contains(QStringLiteral(".."))) {
            return {};
        }
    }

    const QString base = assetBaseDir.trimmed().isEmpty() ? QDir::currentPath() : assetBaseDir.trimmed();
    QString resolved = trimmed;
    if (QFileInfo(resolved).isRelative()) {
        resolved = QDir(base).filePath(resolved);
    }
    if (isUncOrNetworkPath(resolved)) {
        return {};
    }

    if (restrictToBaseDir) {
        const QDir baseDir(base);
        QString baseCanon = baseDir.canonicalPath();
        if (baseCanon.isEmpty()) {
            baseCanon = QDir::cleanPath(baseDir.absolutePath());
        }
        baseCanon = QDir::fromNativeSeparators(baseCanon);
        if (!baseCanon.endsWith(QLatin1Char('/'))) {
            baseCanon.append(QLatin1Char('/'));
        }
        const QFileInfo fi(resolved);
        QString targetCanon = fi.canonicalFilePath();
        if (targetCanon.isEmpty()) {
            targetCanon = QDir::cleanPath(fi.absoluteFilePath());
        }
        targetCanon = QDir::fromNativeSeparators(targetCanon);
#ifdef Q_OS_WIN
        constexpr Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
        constexpr Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
        if (!targetCanon.startsWith(baseCanon, cs)) {
            return {};
        }
    }

    QFile file(resolved);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    if (file.size() > VisionStreamClient::kMaxBufferBytes) {
        return {};
    }
    const QByteArray bytes = file.read(VisionStreamClient::kMaxBufferBytes + 1);
    if (bytes.isEmpty() || bytes.size() > VisionStreamClient::kMaxBufferBytes) {
        return {};
    }
    return decodeSafeRasterImage(bytes);
}

VisionStreamClient::VisionStreamClient(QObject *parent) : QObject(parent)
{
    m_pollTimer.setSingleShot(false);
    connect(&m_pollTimer, &QTimer::timeout, this, &VisionStreamClient::requestSnapshot);

    m_requestTimeoutTimer.setSingleShot(true);
    connect(&m_requestTimeoutTimer, &QTimer::timeout, this, &VisionStreamClient::onSnapshotTimeout);

    m_mjpegStallTimer.setSingleShot(true);
    connect(&m_mjpegStallTimer, &QTimer::timeout, this, &VisionStreamClient::onMjpegStallTimeout);

    m_wsHandshakeTimer.setSingleShot(true);
    connect(&m_wsHandshakeTimer, &QTimer::timeout, this, &VisionStreamClient::onWsHandshakeTimeout);

    m_reconnectTimer.setSingleShot(true);
    connect(&m_reconnectTimer, &QTimer::timeout, this, [this]() {
        if (!m_running) {
            return;
        }
        if (m_mode == Mode::HttpMjpeg) {
            startMjpeg();
        } else if (m_mode == Mode::WebSocket) {
            startWebSocket();
        }
    });

    m_syntheticTimer.setSingleShot(false);
    m_syntheticTimer.setInterval(kSyntheticIntervalMs);
    connect(&m_syntheticTimer, &QTimer::timeout, this, &VisionStreamClient::emitSyntheticFrame);
}

VisionStreamClient::~VisionStreamClient()
{
    stop();
}

VisionStreamClient::Mode VisionStreamClient::parseMode(const QString &modeText)
{
    const QString trimmed = modeText.trimmed();
    if (trimmed == QLatin1String("HTTP MJPEG")) {
        return Mode::HttpMjpeg;
    }
    if (trimmed == QStringLiteral("HTTP 快照轮询")) { // i18n: value
        return Mode::HttpSnapshotPoll;
    }
    if (trimmed == QStringLiteral("WebSocket 帧流")) { // i18n: value
        return Mode::WebSocket;
    }
    return Mode::LocalOrSynthetic;
}

int VisionStreamClient::backoffDelayMs(int attempt)
{
    const int idx = std::clamp(attempt, 0, int(kBackoffStepsMs.size()) - 1);
    return kBackoffStepsMs[size_t(idx)];
}

void VisionStreamClient::configure(const Config &config)
{
    const bool wasRunning = m_running;
    const bool same = m_config.sourceMode == config.sourceMode && m_config.sourceUrl == config.sourceUrl &&
                      m_config.assetBaseDir == config.assetBaseDir &&
                      m_config.restrictLocalToBaseDir == config.restrictLocalToBaseDir &&
                      std::clamp(m_config.pollIntervalMs, kMinPollIntervalMs, kMaxPollIntervalMs) ==
                          std::clamp(config.pollIntervalMs, kMinPollIntervalMs, kMaxPollIntervalMs);
    m_config = config;
    m_config.pollIntervalMs = std::clamp(m_config.pollIntervalMs, kMinPollIntervalMs, kMaxPollIntervalMs);
    m_mode = parseMode(m_config.sourceMode);
    if (wasRunning && !same) {
        stop();
        start();
    }
}

void VisionStreamClient::setSyntheticDefect(bool defect)
{
    if (m_syntheticDefect == defect) {
        return;
    }
    m_syntheticDefect = defect;
    if (m_running && m_mode == Mode::LocalOrSynthetic && m_syntheticTimer.isActive()) {
        emitSyntheticFrame();
    }
}

void VisionStreamClient::start()
{
    stop();
    m_running = true;
    m_reconnectAttempt = 0;
    m_mode = parseMode(m_config.sourceMode);

    switch (m_mode) {
    case Mode::LocalOrSynthetic: startLocalOrSynthetic(); break;
    case Mode::HttpMjpeg: startMjpeg(); break;
    case Mode::HttpSnapshotPoll: startSnapshotPolling(); break;
    case Mode::WebSocket: startWebSocket(); break;
    }
}

void VisionStreamClient::stop()
{
    m_running = false;
    m_pollTimer.stop();
    m_requestTimeoutTimer.stop();
    m_mjpegStallTimer.stop();
    m_wsHandshakeTimer.stop();
    m_reconnectTimer.stop();
    m_syntheticTimer.stop();
    resetTransport();
    m_reconnectAttempt = 0;
    setStatus(tr("已停止"), false, {});
}

void VisionStreamClient::resetTransport()
{
    m_mjpegStallTimer.stop();
    m_wsHandshakeTimer.stop();
    if (m_reply) {
        QNetworkReply *reply = m_reply.data();
        m_reply.clear();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (m_wsSocket) {
        QTcpSocket *socket = m_wsSocket.data();
        m_wsSocket.clear();
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
    m_mjpegBuffer.clear();
    m_mjpegBoundary.clear();
    m_mjpegMetaChecked = false;
    m_snapshotBuffer.clear();
    m_snapshotOverflow = false;
    m_wsReadBuffer.clear();
    m_wsFragmentBuffer.clear();
    m_wsHandshakeDone = false;
    m_wsFragmentOpcode = 0;
}

void VisionStreamClient::ensureNetworkManager()
{
    if (!m_nam) {
        m_nam = new QNetworkAccessManager(this);
    }
}

void VisionStreamClient::setStatus(const QString &status, bool connected, const QString &error)
{
    if (m_statusText == status && m_connected == connected && m_lastError == error) {
        return;
    }
    m_statusText = status;
    m_connected = connected;
    m_lastError = error;
    emit statusChanged(m_statusText, m_connected, m_lastError);
}

void VisionStreamClient::scheduleReconnect(const QString &error)
{
    if (!m_running) {
        return;
    }
    const int delayMs = backoffDelayMs(m_reconnectAttempt);
    ++m_reconnectAttempt;
    setStatus(tr("重连中 (%1s)").arg(QString::number(double(delayMs) / 1000.0, 'g', 3)), false, error);
    m_reconnectTimer.start(delayMs);
}

// ---------------------------------------------------------------------------
// Mode 1: HTTP MJPEG
// ---------------------------------------------------------------------------

void VisionStreamClient::startMjpeg()
{
    resetTransport();
    const QUrl url(m_config.sourceUrl.trimmed());
    const QString scheme = url.scheme().toLower();
    const int defaultPort = (scheme == QLatin1String("https")) ? 443 : 80;
    const int port = url.port(defaultPort);
    if (!url.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https")) ||
        url.host().isEmpty() || port <= 0 || port > 65535) {
        setStatus(tr("地址无效"), false, tr("HTTP MJPEG 地址须为有效的 http:// 或 https:// URL"));
        return;
    }

    ensureNetworkManager();
    setStatus(tr("连接中"), false, {});

    QNetworkRequest req(url);
    req.setRawHeader("Accept", "multipart/x-mixed-replace, image/jpeg, */*");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    QNetworkReply *reply = m_nam->get(req);
    reply->setReadBufferSize(kMaxBufferBytes);
    m_reply = reply;
    m_mjpegStallTimer.start(kMjpegStallTimeoutMs);
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply]() { onMjpegMetaDataChanged(reply); });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() { onMjpegReadyRead(reply); });
    connect(reply, &QNetworkReply::finished, this, [this, reply]() { onMjpegFinished(reply); });
}

bool VisionStreamClient::checkMjpegMetaData(QNetworkReply *reply)
{
    if (!reply || reply != m_reply.data()) {
        return false;
    }
    const QVariant statusAttr = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    if (statusAttr.isValid()) {
        const int httpStatus = statusAttr.toInt();
        if (httpStatus >= 400) {
            resetTransport();
            scheduleReconnect(tr("HTTP 状态异常 (%1)").arg(httpStatus));
            return false;
        }
    }
    if (!m_mjpegMetaChecked) {
        QByteArray ct = reply->rawHeader("Content-Type");
        if (ct.isEmpty()) {
            ct = reply->header(QNetworkRequest::ContentTypeHeader).toString().toLatin1();
        }
        if (!ct.isEmpty()) {
            m_mjpegBoundary = extractMultipartBoundary(ct);
            m_mjpegMetaChecked = true;
        }
    }
    return true;
}

void VisionStreamClient::onMjpegMetaDataChanged(QNetworkReply *reply)
{
    if (!m_running || !reply || reply != m_reply.data()) {
        return;
    }
    checkMjpegMetaData(reply);
}

void VisionStreamClient::onMjpegStallTimeout()
{
    if (!m_running || m_mode != Mode::HttpMjpeg || !m_reply) {
        return;
    }
    resetTransport();
    scheduleReconnect(tr("请求超时"));
}

void VisionStreamClient::onMjpegReadyRead(QNetworkReply *reply)
{
    QPointer<VisionStreamClient> self(this);
    if (!m_running || !reply || reply != m_reply.data()) {
        return;
    }
    if (!checkMjpegMetaData(reply) || !self || !m_running || m_reply.data() != reply) {
        return;
    }

    while (self && m_running && m_reply.data() == reply && reply->bytesAvailable() > 0) {
        const qsizetype remaining = kMaxBufferBytes - m_mjpegBuffer.size();
        if (remaining <= 0) {
            resetTransport();
            scheduleReconnect(tr("MJPEG 缓冲超过 8 MiB 上限，已安全中断"));
            return;
        }
        const QByteArray chunk = reply->read(remaining + 1);
        if (chunk.isEmpty()) {
            break;
        }
        m_mjpegStallTimer.start(kMjpegStallTimeoutMs);

        if (m_mjpegBuffer.size() + chunk.size() > kMaxBufferBytes) {
            resetTransport();
            scheduleReconnect(tr("MJPEG 缓冲超过 8 MiB 上限，已安全中断"));
            return;
        }
        m_mjpegBuffer.append(chunk);
        processMjpegBuffer(reply);
        if (!self || !m_running || m_reply.data() != reply) {
            return;
        }
    }
}

void VisionStreamClient::processMjpegBuffer(QNetworkReply *reply)
{
    QPointer<VisionStreamClient> self(this);

    if (!m_mjpegBoundary.isEmpty()) {
        while (self && m_running && m_reply.data() == reply) {
            const qsizetype bIdx = m_mjpegBuffer.indexOf(m_mjpegBoundary);
            if (bIdx < 0) {
                const qsizetype keep = std::min(m_mjpegBuffer.size(), m_mjpegBoundary.size());
                if (m_mjpegBuffer.size() > keep) {
                    m_mjpegBuffer = m_mjpegBuffer.right(keep);
                }
                break;
            }
            if (bIdx > 0) {
                m_mjpegBuffer.remove(0, bIdx);
            }

            const qsizetype afterBoundary = m_mjpegBoundary.size();
            if (m_mjpegBuffer.size() < afterBoundary + 2) {
                break;
            }
            if (m_mjpegBuffer.mid(afterBoundary, 2) == "--") {
                m_mjpegBuffer.remove(0, afterBoundary + 2);
                break;
            }
            const qsizetype lineEnd = m_mjpegBuffer.indexOf('\n', afterBoundary);
            if (lineEnd < 0) {
                if (m_mjpegBuffer.size() > kMaxMjpegPartHeaderBytes) {
                    resetTransport();
                    scheduleReconnect(tr("MJPEG 缓冲超过 8 MiB 上限，已安全中断"));
                }
                break;
            }

            const qsizetype hdrStart = lineEnd + 1;
            if (hdrStart >= m_mjpegBuffer.size()) {
                break;
            }

            qsizetype hdrEnd = -1;
            qsizetype sepLen = 0;
            if (m_mjpegBuffer.mid(hdrStart, 2) == "\r\n") {
                hdrEnd = hdrStart;
                sepLen = 2;
            } else if (m_mjpegBuffer.at(hdrStart) == '\n') {
                hdrEnd = hdrStart;
                sepLen = 1;
            } else {
                const qsizetype crlfEnd = m_mjpegBuffer.indexOf("\r\n\r\n", hdrStart);
                const qsizetype lfEnd = m_mjpegBuffer.indexOf("\n\n", hdrStart);
                if (crlfEnd >= 0 && (lfEnd < 0 || crlfEnd <= lfEnd)) {
                    hdrEnd = crlfEnd;
                    sepLen = 4;
                } else if (lfEnd >= 0) {
                    hdrEnd = lfEnd;
                    sepLen = 2;
                }
            }

            if (hdrEnd < 0) {
                if (m_mjpegBuffer.size() - hdrStart > kMaxMjpegPartHeaderBytes) {
                    resetTransport();
                    scheduleReconnect(tr("MJPEG 缓冲超过 8 MiB 上限，已安全中断"));
                }
                break;
            }

            qint64 contentLength = -1;
            QByteArray partFormat;
            bool rejectedPartType = false;
            const QList<QByteArray> hdrLines = m_mjpegBuffer.mid(hdrStart, hdrEnd - hdrStart).split('\n');
            for (const QByteArray &rawLine : hdrLines) {
                const QByteArray line = rawLine.trimmed();
                const qsizetype colon = line.indexOf(':');
                if (colon <= 0) {
                    continue;
                }
                const QByteArray name = line.left(colon).trimmed().toLower();
                const QByteArray val = line.mid(colon + 1).trimmed();
                if (name == "content-length") {
                    bool ok = false;
                    const qint64 parsed = val.toLongLong(&ok);
                    if (ok && parsed > kMaxBufferBytes) {
                        resetTransport();
                        scheduleReconnect(tr("MJPEG 单帧超过 8 MiB 上限，已安全中断"));
                        return;
                    }
                    if (ok && parsed >= 0) {
                        contentLength = parsed;
                    }
                } else if (name == "content-type") {
                    const QByteArray mime = val.split(';').first().trimmed().toLower();
                    if (mime == "image/jpeg" || mime == "image/jpg") {
                        partFormat = QByteArrayLiteral("jpeg");
                    } else if (mime == "image/png") {
                        partFormat = QByteArrayLiteral("png");
                    } else if (mime == "image/bmp") {
                        partFormat = QByteArrayLiteral("bmp");
                    } else if (mime == "image/webp") {
                        partFormat = QByteArrayLiteral("webp");
                    } else if (mime.contains("svg")) {
                        rejectedPartType = true;
                    }
                }
            }

            const qsizetype bodyStart = hdrEnd + sepLen;
            QByteArray frameBytes;
            if (contentLength >= 0) {
                if (m_mjpegBuffer.size() < bodyStart + qsizetype(contentLength)) {
                    break;
                }
                frameBytes = m_mjpegBuffer.mid(bodyStart, qsizetype(contentLength));
                m_mjpegBuffer.remove(0, bodyStart + qsizetype(contentLength));
            } else {
                const qsizetype nextBoundary = m_mjpegBuffer.indexOf(m_mjpegBoundary, bodyStart);
                if (nextBoundary < 0) {
                    if (m_mjpegBuffer.size() > kMaxBufferBytes) {
                        resetTransport();
                        scheduleReconnect(tr("MJPEG 单帧超过 8 MiB 上限，已安全中断"));
                    }
                    break;
                }
                frameBytes = m_mjpegBuffer.mid(bodyStart, nextBoundary - bodyStart);
                if (frameBytes.endsWith("\r\n")) {
                    frameBytes.chop(2);
                } else if (frameBytes.endsWith('\n')) {
                    frameBytes.chop(1);
                }
                m_mjpegBuffer.remove(0, nextBoundary);
            }

            if (rejectedPartType || frameBytes.isEmpty()) {
                continue;
            }
            const QImage frame = decodeSafeRasterImage(frameBytes, partFormat);
            if (!frame.isNull()) {
                m_reconnectAttempt = 0;
                m_mjpegStallTimer.start(kMjpegStallTimeoutMs);
                setStatus(tr("已连接"), true, {});
                if (!self || !m_running || m_reply.data() != reply) {
                    return;
                }
                emit frameReady(frame, QDateTime::currentMSecsSinceEpoch());
                if (!self || !m_running || m_reply.data() != reply) {
                    return;
                }
            }
        }
        return;
    }

    // Fallback when server omits multipart boundary: scan raw JPEG SOI/EOI markers.
    static const QByteArray kSoi("\xFF\xD8", 2);
    static const QByteArray kEoi("\xFF\xD9", 2);

    while (self && m_running && m_reply.data() == reply) {
        const qsizetype soi = m_mjpegBuffer.indexOf(kSoi);
        if (soi < 0) {
            if (!m_mjpegBuffer.isEmpty() && static_cast<uchar>(m_mjpegBuffer.back()) == 0xFF) {
                m_mjpegBuffer = m_mjpegBuffer.right(1);
            } else {
                m_mjpegBuffer.clear();
            }
            break;
        }
        if (soi > 0) {
            m_mjpegBuffer.remove(0, soi);
        }

        const qsizetype eoi = m_mjpegBuffer.indexOf(kEoi, 2);
        if (eoi < 0) {
            if (m_mjpegBuffer.size() > kMaxBufferBytes) {
                resetTransport();
                scheduleReconnect(tr("MJPEG 单帧超过 8 MiB 上限，已安全中断"));
            }
            break;
        }

        const QByteArray jpegBytes = m_mjpegBuffer.left(eoi + 2);
        m_mjpegBuffer.remove(0, eoi + 2);

        const QImage frame = decodeSafeRasterImage(jpegBytes, QByteArrayLiteral("jpeg"));
        if (!frame.isNull()) {
            m_reconnectAttempt = 0;
            m_mjpegStallTimer.start(kMjpegStallTimeoutMs);
            setStatus(tr("已连接"), true, {});
            if (!self || !m_running || m_reply.data() != reply) {
                return;
            }
            emit frameReady(frame, QDateTime::currentMSecsSinceEpoch());
            if (!self || !m_running || m_reply.data() != reply) {
                return;
            }
        }
    }
}

void VisionStreamClient::onMjpegFinished(QNetworkReply *reply)
{
    if (!reply) {
        return;
    }
    const bool active = (reply == m_reply.data());
    const QNetworkReply::NetworkError errCode = reply->error();
    const QString errStr = reply->errorString();
    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (active) {
        m_mjpegStallTimer.stop();
        m_reply.clear();
    }
    reply->deleteLater();

    if (!active || !m_running) {
        return;
    }
    m_mjpegBuffer.clear();
    m_mjpegBoundary.clear();
    m_mjpegMetaChecked = false;
    QString reason;
    if (httpStatus >= 400) {
        reason = tr("HTTP 状态异常 (%1)").arg(httpStatus);
    } else if (errCode != QNetworkReply::NoError) {
        reason = errStr;
    } else {
        reason = tr("视频流连接已结束");
    }
    scheduleReconnect(reason);
}

// ---------------------------------------------------------------------------
// Mode 2: HTTP Snapshot Polling
// ---------------------------------------------------------------------------

void VisionStreamClient::startSnapshotPolling()
{
    resetTransport();
    const QUrl url(m_config.sourceUrl.trimmed());
    const QString scheme = url.scheme().toLower();
    const int defaultPort = (scheme == QLatin1String("https")) ? 443 : 80;
    const int port = url.port(defaultPort);
    if (!url.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https")) ||
        url.host().isEmpty() || port <= 0 || port > 65535) {
        setStatus(tr("地址无效"), false, tr("HTTP 快照地址须为有效的 http:// 或 https:// URL"));
        return;
    }

    ensureNetworkManager();
    setStatus(tr("轮询中"), false, {});
    m_pollTimer.start(std::clamp(m_config.pollIntervalMs, kMinPollIntervalMs, kMaxPollIntervalMs));
    requestSnapshot();
}

void VisionStreamClient::requestSnapshot()
{
    if (!m_running || m_mode != Mode::HttpSnapshotPoll || m_reply) {
        return;
    }
    const QUrl url(m_config.sourceUrl.trimmed());
    if (!url.isValid()) {
        return;
    }

    ensureNetworkManager();
    m_snapshotBuffer.clear();
    m_snapshotOverflow = false;

    QNetworkRequest req(url);
    req.setRawHeader("Accept", "image/jpeg, image/png, */*");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(kHttpRequestTimeoutMs);

    QNetworkReply *reply = m_nam->get(req);
    reply->setReadBufferSize(kMaxBufferBytes);
    m_reply = reply;
    m_requestTimeoutTimer.start(kHttpRequestTimeoutMs);
    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() { onSnapshotReadyRead(reply); });
    connect(reply, &QNetworkReply::finished, this, [this, reply]() { onSnapshotFinished(reply); });
}

void VisionStreamClient::onSnapshotReadyRead(QNetworkReply *reply)
{
    if (!m_running || !reply || reply != m_reply.data()) {
        return;
    }
    const qsizetype remaining = kMaxBufferBytes - m_snapshotBuffer.size();
    if (remaining <= 0) {
        m_snapshotOverflow = true;
        m_snapshotBuffer.clear();
        m_requestTimeoutTimer.stop();
        m_reply.clear();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
        setStatus(tr("响应过大"), false, tr("快照响应超过 8 MiB 上限"));
        return;
    }
    const QByteArray chunk = reply->read(remaining + 1);
    if (chunk.isEmpty()) {
        return;
    }
    if (m_snapshotBuffer.size() + chunk.size() > kMaxBufferBytes) {
        m_snapshotOverflow = true;
        m_snapshotBuffer.clear();
        m_requestTimeoutTimer.stop();
        m_reply.clear();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
        setStatus(tr("响应过大"), false, tr("快照响应超过 8 MiB 上限"));
        return;
    }
    m_snapshotBuffer.append(chunk);
}

void VisionStreamClient::onSnapshotTimeout()
{
    if (!m_reply) {
        return;
    }
    QNetworkReply *reply = m_reply.data();
    m_reply.clear();
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
    m_snapshotBuffer.clear();
    setStatus(tr("请求超时"), false, tr("HTTP 快照请求超时 (3000 ms)"));
}

void VisionStreamClient::onSnapshotFinished(QNetworkReply *reply)
{
    if (!reply) {
        return;
    }
    const bool active = (reply == m_reply.data());
    if (active) {
        m_requestTimeoutTimer.stop();
        m_reply.clear();
    }

    const QNetworkReply::NetworkError errCode = reply->error();
    const QString errStr = reply->errorString();
    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QByteArray tail;
    if (active && !m_snapshotOverflow) {
        const qsizetype remaining = kMaxBufferBytes - m_snapshotBuffer.size();
        if (remaining >= 0) {
            tail = reply->read(remaining + 1);
        } else {
            m_snapshotOverflow = true;
        }
    }
    reply->deleteLater();

    if (!active || !m_running) {
        return;
    }
    if (m_snapshotOverflow) {
        m_snapshotOverflow = false;
        m_snapshotBuffer.clear();
        return;
    }

    if (m_snapshotBuffer.size() + tail.size() > kMaxBufferBytes) {
        m_snapshotBuffer.clear();
        setStatus(tr("响应过大"), false, tr("快照响应超过 8 MiB 上限"));
        return;
    }
    m_snapshotBuffer.append(tail);

    if (errCode != QNetworkReply::NoError || (httpStatus >= 400)) {
        m_snapshotBuffer.clear();
        const QString msg = errCode != QNetworkReply::NoError ? errStr : tr("HTTP 状态异常 (%1)").arg(httpStatus);
        setStatus(tr("轮询异常"), false, msg);
        return;
    }

    const QImage frame = decodeSafeRasterImage(m_snapshotBuffer);
    m_snapshotBuffer.clear();
    if (frame.isNull()) {
        setStatus(tr("解码失败"), false, tr("HTTP 快照返回的图像数据无法解码"));
        return;
    }

    QPointer<VisionStreamClient> self(this);
    setStatus(tr("已连接"), true, {});
    if (self && m_running) {
        emit frameReady(frame, QDateTime::currentMSecsSinceEpoch());
    }
}

// ---------------------------------------------------------------------------
// Mode 3: Lightweight RFC 6455 WebSocket over QTcpSocket
// ---------------------------------------------------------------------------

void VisionStreamClient::startWebSocket()
{
    resetTransport();
    const QUrl url(m_config.sourceUrl.trimmed());
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || url.host().isEmpty()) {
        setStatus(tr("地址无效"), false, tr("WebSocket 地址无效，请使用 ws://host:port/path"));
        return;
    }
    if (scheme != QLatin1String("ws")) {
        setStatus(tr("协议不支持"), false, tr("内置轻量 WebSocket 客户端仅支持 ws:// 明文帧流"));
        return;
    }

    const int port = url.port(80);
    if (port <= 0 || port > 65535) {
        setStatus(tr("地址无效"), false, tr("WebSocket 地址无效，请使用 ws://host:port/path"));
        return;
    }

    QString path = url.path(QUrl::FullyEncoded);
    if (path.isEmpty()) {
        path = QStringLiteral("/");
    }
    if (url.hasQuery()) {
        path += QLatin1Char('?') + url.query(QUrl::FullyEncoded);
    }
    m_wsRequestPath = path;
    const QString host = url.host();
    const QString hostForHeader =
        (host.contains(QLatin1Char(':')) && !host.startsWith(QLatin1Char('['))) ? QStringLiteral("[%1]").arg(host)
                                                                                : host;
    m_wsHostHeader = (port == 80) ? hostForHeader : QStringLiteral("%1:%2").arg(hostForHeader).arg(port);

    const QByteArray keyBytes = generateWsKey();
    m_wsKey = QString::fromLatin1(keyBytes);
    m_wsExpectedAccept = computeWsAccept(keyBytes);
    m_wsHandshakeDone = false;
    m_wsFragmentOpcode = 0;

    setStatus(tr("连接中"), false, {});

    auto *socket = new QTcpSocket(this);
    socket->setReadBufferSize(kMaxBufferBytes);
    m_wsSocket = socket;
    connect(socket, &QTcpSocket::connected, this, [this, socket]() { onWsConnected(socket); });
    connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { onWsReadyRead(socket); });
    connect(socket, &QTcpSocket::disconnected, this, [this, socket]() { onWsDisconnected(socket); });
    connect(socket, &QTcpSocket::errorOccurred, this, [this, socket](QAbstractSocket::SocketError) {
        onWsError(socket);
    });
    m_wsHandshakeTimer.start(kWsHandshakeTimeoutMs);
    socket->connectToHost(host, quint16(port));
}

void VisionStreamClient::onWsHandshakeTimeout()
{
    if (!m_running || m_mode != Mode::WebSocket || m_wsHandshakeDone || !m_wsSocket) {
        return;
    }
    resetTransport();
    scheduleReconnect(tr("请求超时"));
}

void VisionStreamClient::onWsConnected(QTcpSocket *socket)
{
    if (!m_running || !socket || socket != m_wsSocket.data()) {
        return;
    }

    QByteArray req;
    req.append("GET ");
    req.append(m_wsRequestPath.toLatin1());
    req.append(" HTTP/1.1\r\n");
    req.append("Host: ");
    req.append(m_wsHostHeader.toLatin1());
    req.append("\r\n");
    req.append("Upgrade: websocket\r\n");
    req.append("Connection: Upgrade\r\n");
    req.append("Sec-WebSocket-Key: ");
    req.append(m_wsKey.toLatin1());
    req.append("\r\n");
    req.append("Sec-WebSocket-Version: 13\r\n\r\n");
    socket->write(req);
}

void VisionStreamClient::onWsReadyRead(QTcpSocket *socket)
{
    QPointer<VisionStreamClient> self(this);
    if (!m_running || !socket || socket != m_wsSocket.data()) {
        return;
    }
    constexpr qsizetype kWsReadCap = kMaxBufferBytes + 65536;

    while (self && m_running && m_wsSocket.data() == socket && socket->bytesAvailable() > 0) {
        const qsizetype remaining = kWsReadCap - m_wsReadBuffer.size();
        if (remaining <= 0) {
            resetTransport();
            scheduleReconnect(tr("WebSocket 接收缓冲超过 8 MiB 上限"));
            return;
        }
        const QByteArray chunk = socket->read(remaining + 1);
        if (chunk.isEmpty()) {
            break;
        }

        if (m_wsReadBuffer.size() + chunk.size() > kWsReadCap) {
            resetTransport();
            scheduleReconnect(tr("WebSocket 接收缓冲超过 8 MiB 上限"));
            return;
        }
        m_wsReadBuffer.append(chunk);

        if (!m_wsHandshakeDone) {
            if (!processWsHandshake(socket)) {
                return;
            }
        }
        if (self && m_running && m_wsHandshakeDone && m_wsSocket.data() == socket) {
            processWsFrames(socket);
        }
    }
}

bool VisionStreamClient::processWsHandshake(QTcpSocket *socket)
{
    const qsizetype headerEnd = m_wsReadBuffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
        if (m_wsReadBuffer.size() > kMaxWsHandshakeBytes) {
            resetTransport();
            scheduleReconnect(tr("WebSocket 握手响应头过大"));
        }
        return false;
    }
    if (headerEnd > kMaxWsHandshakeBytes) {
        resetTransport();
        scheduleReconnect(tr("WebSocket 握手响应头过大"));
        return false;
    }

    const QByteArray headerBlock = m_wsReadBuffer.left(headerEnd);
    m_wsReadBuffer.remove(0, headerEnd + 4);

    const QList<QByteArray> lines = headerBlock.split('\n');
    if (lines.isEmpty()) {
        resetTransport();
        scheduleReconnect(tr("WebSocket 握手响应为空"));
        return false;
    }

    const QByteArray statusLine = lines.first().trimmed();
    const QList<QByteArray> statusTokens = statusLine.split(' ');
    const bool validStatus = statusTokens.size() >= 2 && statusTokens.at(0) == "HTTP/1.1" && statusTokens.at(1) == "101";
    if (!validStatus) {
        resetTransport();
        scheduleReconnect(tr("WebSocket 握手失败：%1").arg(QString::fromLatin1(statusLine)));
        return false;
    }

    QByteArray acceptVal;
    bool hasUpgradeWebsocket = false;
    bool hasConnectionUpgrade = false;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const qsizetype colon = line.indexOf(':');
        if (colon <= 0) {
            continue;
        }
        const QByteArray name = line.left(colon).trimmed().toLower();
        const QByteArray val = line.mid(colon + 1).trimmed();
        if (name == "sec-websocket-accept") {
            acceptVal = val;
        } else if (name == "upgrade") {
            if (val.toLower() == "websocket") {
                hasUpgradeWebsocket = true;
            }
        } else if (name == "connection") {
            const QList<QByteArray> tokens = val.split(',');
            for (const QByteArray &tok : tokens) {
                if (tok.trimmed().toLower() == "upgrade") {
                    hasConnectionUpgrade = true;
                    break;
                }
            }
        }
    }

    if (!hasUpgradeWebsocket || !hasConnectionUpgrade) {
        resetTransport();
        scheduleReconnect(tr("WebSocket 握手失败：%1").arg(QStringLiteral("Upgrade/Connection")));
        return false;
    }

    if (acceptVal != m_wsExpectedAccept) {
        resetTransport();
        scheduleReconnect(tr("WebSocket Sec-WebSocket-Accept 校验失败"));
        return false;
    }

    m_wsHandshakeTimer.stop();
    m_wsHandshakeDone = true;
    m_reconnectAttempt = 0;
    QPointer<VisionStreamClient> self(this);
    setStatus(tr("已连接"), true, {});
    return self && m_running && m_wsSocket.data() == socket;
}

void VisionStreamClient::processWsFrames(QTcpSocket *socket)
{
    QPointer<VisionStreamClient> self(this);
    while (self && m_running && m_wsSocket.data() == socket) {
        const qsizetype avail = m_wsReadBuffer.size();
        if (avail < 2) {
            return;
        }

        const uchar b0 = static_cast<uchar>(m_wsReadBuffer.at(0));
        const uchar b1 = static_cast<uchar>(m_wsReadBuffer.at(1));
        const bool fin = (b0 & 0x80) != 0;
        const uchar rsv = b0 & 0x70;
        const quint8 opcode = b0 & 0x0F;
        const bool masked = (b1 & 0x80) != 0;
        quint64 payloadLen = b1 & 0x7F;

        if (rsv != 0) {
            resetTransport();
            scheduleReconnect(tr("WebSocket 协议错误：非零 RSV 位"));
            return;
        }
        // RFC 6455 §5.1: server-to-client frames MUST NOT be masked.
        if (masked) {
            resetTransport();
            scheduleReconnect(tr("WebSocket 协议错误：非法帧长度"));
            return;
        }
        // RFC 6455 §5.5: control frames MUST NOT be fragmented and MUST have payload length <= 125.
        const bool isControl = (opcode & 0x08) != 0;
        if (isControl && (!fin || payloadLen > 125)) {
            resetTransport();
            scheduleReconnect(tr("WebSocket 协议错误：非法帧长度"));
            return;
        }

        qsizetype offset = 2;
        if (payloadLen == 126) {
            if (avail < offset + 2) {
                return;
            }
            payloadLen = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(m_wsReadBuffer.constData() + offset));
            offset += 2;
        } else if (payloadLen == 127) {
            if (avail < offset + 8) {
                return;
            }
            payloadLen = qFromBigEndian<quint64>(reinterpret_cast<const uchar *>(m_wsReadBuffer.constData() + offset));
            if ((payloadLen & (quint64(1) << 63)) != 0) {
                resetTransport();
                scheduleReconnect(tr("WebSocket 协议错误：非法帧长度"));
                return;
            }
            offset += 8;
        }

        if (payloadLen > quint64(kMaxBufferBytes)) {
            resetTransport();
            scheduleReconnect(tr("WebSocket 单帧超过 8 MiB 上限，已断开"));
            return;
        }

        const qsizetype totalLen = offset + qsizetype(payloadLen);
        if (avail < totalLen) {
            return;
        }

        QByteArray payload = m_wsReadBuffer.mid(offset, qsizetype(payloadLen));
        m_wsReadBuffer.remove(0, totalLen);

        // Control frames (0x8..0xA)
        if (opcode == 0x9) {
            // Ping -> masked Pong
            sendWsMaskedFrame(socket, 0xA, payload.left(125));
            continue;
        }
        if (opcode == 0xA) {
            // Pong
            continue;
        }
        if (opcode == 0x8) {
            // Close
            sendWsMaskedFrame(socket, 0x8, {});
            resetTransport();
            scheduleReconnect(tr("WebSocket 服务端已关闭连接"));
            return;
        }

        // Data frames: Text (0x1), Binary (0x2), Continuation (0x0)
        if (opcode == 0x1 || opcode == 0x2) {
            if (m_wsFragmentOpcode != 0) {
                resetTransport();
                scheduleReconnect(tr("WebSocket 分片顺序异常"));
                return;
            }
            if (fin) {
                handleWsMessage(opcode, payload);
                if (!self || !m_running || m_wsSocket.data() != socket) {
                    return;
                }
            } else {
                m_wsFragmentOpcode = opcode;
                m_wsFragmentBuffer = std::move(payload);
            }
        } else if (opcode == 0x0) {
            if (m_wsFragmentOpcode == 0) {
                resetTransport();
                scheduleReconnect(tr("WebSocket 收到意外续传帧"));
                return;
            }
            if (m_wsFragmentBuffer.size() + payload.size() > kMaxBufferBytes) {
                resetTransport();
                scheduleReconnect(tr("WebSocket 重组消息超过 8 MiB 上限，已断开"));
                return;
            }
            m_wsFragmentBuffer.append(payload);
            if (fin) {
                const quint8 finalOpcode = m_wsFragmentOpcode;
                QByteArray complete = std::move(m_wsFragmentBuffer);
                m_wsFragmentOpcode = 0;
                m_wsFragmentBuffer.clear();
                handleWsMessage(finalOpcode, complete);
                if (!self || !m_running || m_wsSocket.data() != socket) {
                    return;
                }
            }
        } else {
            resetTransport();
            scheduleReconnect(tr("WebSocket 不支持的操作码 0x%1").arg(QString::number(opcode, 16)));
            return;
        }
    }
}

void VisionStreamClient::handleWsMessage(quint8 opcode, const QByteArray &payload)
{
    if (payload.isEmpty()) {
        return;
    }

    QImage frame;
    if (opcode == 0x2) {
        frame = decodeSafeRasterImage(payload);
    } else if (opcode == 0x1) {
        const QJsonDocument doc = QJsonDocument::fromJson(payload);
        if (!doc.isObject()) {
            return;
        }
        const QJsonObject obj = doc.object();
        QString b64 = obj.value(QStringLiteral("image")).toString().trimmed();
        if (b64.isEmpty()) {
            b64 = obj.value(QStringLiteral("frame")).toString().trimmed();
        }
        if (b64.isEmpty()) {
            b64 = obj.value(QStringLiteral("data")).toString().trimmed();
        }
        if (b64.isEmpty()) {
            return;
        }
        if (b64.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)) {
            const qsizetype comma = b64.indexOf(QLatin1String(";base64,"), 0, Qt::CaseInsensitive);
            if (comma >= 0) {
                b64 = b64.mid(comma + 8);
            }
        }
        constexpr qsizetype kMaxBase64Chars = ((kMaxBufferBytes + 2) / 3) * 4 + 64;
        if (b64.size() > kMaxBase64Chars) {
            resetTransport();
            scheduleReconnect(tr("WebSocket Base64 图像超过 8 MiB 上限"));
            return;
        }
        const QByteArray decoded = QByteArray::fromBase64(b64.toLatin1());
        if (decoded.size() > kMaxBufferBytes) {
            resetTransport();
            scheduleReconnect(tr("WebSocket Base64 图像超过 8 MiB 上限"));
            return;
        }
        frame = decodeSafeRasterImage(decoded);
    }

    if (!frame.isNull()) {
        QPointer<VisionStreamClient> self(this);
        m_reconnectAttempt = 0;
        setStatus(tr("已连接"), true, {});
        if (self && m_running) {
            emit frameReady(frame, QDateTime::currentMSecsSinceEpoch());
        }
    }
}

void VisionStreamClient::sendWsMaskedFrame(QTcpSocket *socket, quint8 opcode, const QByteArray &payload)
{
    if (!socket || socket->state() != QAbstractSocket::ConnectedState) {
        return;
    }
    const qsizetype len = std::min<qsizetype>(payload.size(), 65535);
    QByteArray out;
    out.reserve(len + 10);
    out.append(char(0x80 | (opcode & 0x0F)));
    if (len < 126) {
        out.append(char(0x80 | uchar(len)));
    } else {
        out.append(char(0x80 | 126));
        uchar lenBuf[2];
        qToBigEndian<quint16>(quint16(len), lenBuf);
        out.append(reinterpret_cast<const char *>(lenBuf), 2);
    }
    const quint32 maskWord = QRandomGenerator::system()->generate();
    uchar mask[4];
    qToBigEndian(maskWord, mask);
    out.append(reinterpret_cast<const char *>(mask), 4);
    for (qsizetype i = 0; i < len; ++i) {
        out.append(char(static_cast<uchar>(payload.at(i)) ^ mask[i & 3]));
    }
    socket->write(out);
}

void VisionStreamClient::onWsDisconnected(QTcpSocket *socket)
{
    if (!socket || socket != m_wsSocket.data()) {
        return;
    }
    resetTransport();
    if (m_running) {
        scheduleReconnect(tr("WebSocket 连接已断开"));
    }
}

void VisionStreamClient::onWsError(QTcpSocket *socket)
{
    if (!socket || socket != m_wsSocket.data()) {
        return;
    }
    const QString errStr = socket->errorString();
    resetTransport();
    if (m_running) {
        scheduleReconnect(errStr.isEmpty() ? tr("WebSocket 网络错误") : errStr);
    }
}

// ---------------------------------------------------------------------------
// Mode 4: Local static image or procedural AOI inspection camera feed
// ---------------------------------------------------------------------------

void VisionStreamClient::startLocalOrSynthetic()
{
    resetTransport();
    const QString trimmed = m_config.sourceUrl.trimmed();
    if (!trimmed.isEmpty() && trimmed.compare(QStringLiteral("sim://inspection"), Qt::CaseInsensitive) != 0) {
        const QImage img = loadSafeLocalRasterImage(trimmed, m_config.assetBaseDir, m_config.restrictLocalToBaseDir);
        if (img.isNull()) {
            setStatus(tr("加载失败"), false, tr("无法加载本地图像：%1").arg(trimmed));
            return;
        }
        QPointer<VisionStreamClient> self(this);
        setStatus(tr("本地图像"), true, {});
        if (self && m_running) {
            emit frameReady(img, QDateTime::currentMSecsSinceEpoch());
        }
        return;
    }

    QPointer<VisionStreamClient> self(this);
    setStatus(tr("AOI 模拟源"), true, {});
    if (self && m_running) {
        emitSyntheticFrame();
        if (self && m_running) {
            m_syntheticTimer.start(kSyntheticIntervalMs);
        }
    }
}

void VisionStreamClient::emitSyntheticFrame()
{
    if (!m_running || m_mode != Mode::LocalOrSynthetic) {
        return;
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const QImage frame = renderSyntheticInspectionFrame(++m_syntheticFrameIndex, nowMs, m_syntheticDefect);
    emit frameReady(frame, nowMs);
}

QImage VisionStreamClient::renderSyntheticInspectionFrame(quint64 frameIndex, qint64 timestampMs, bool defect,
                                                          const QSize &size)
{
    const int w = std::max(160, size.width());
    const int h = std::max(100, size.height());
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(QColor(0x11, 0x15, 0x1C));

    QPainter p(&img);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);

    // 1. Dark anodized aluminum fixture backdrop with subtle radial illumination.
    QRadialGradient bgGrad(QPointF(w * 0.5, h * 0.46), std::max(w, h) * 0.7);
    bgGrad.setColorAt(0.0, QColor(0x23, 0x2A, 0x36));
    bgGrad.setColorAt(0.65, QColor(0x16, 0x1B, 0x24));
    bgGrad.setColorAt(1.0, QColor(0x0D, 0x10, 0x16));
    p.fillRect(0, 0, w, h, bgGrad);

    // Subtle calibration / exposure grid.
    p.setPen(QPen(QColor(148, 163, 184, 18), 1.0));
    const int gridStep = std::max(24, w / 20);
    for (int x = gridStep; x < w; x += gridStep) {
        p.drawLine(x, 0, x, h);
    }
    for (int y = gridStep; y < h; y += gridStep) {
        p.drawLine(0, y, w, y);
    }

    // Horizontal fixture rails & mounting bolts.
    const qreal railH = h * 0.085;
    QLinearGradient railGrad(0, 0, 0, railH);
    railGrad.setColorAt(0.0, QColor(0x2F, 0x37, 0x46));
    railGrad.setColorAt(1.0, QColor(0x1E, 0x24, 0x30));
    p.setPen(QPen(QColor(255, 255, 255, 24), 1.0));
    p.setBrush(railGrad);
    p.drawRect(QRectF(0, h * 0.08, w, railH));
    p.drawRect(QRectF(0, h * 0.835, w, railH));

    // Corner hex bolts on fixture rails.
    for (qreal bx : {w * 0.08, w * 0.92}) {
        for (qreal by : {h * 0.122, h * 0.878}) {
            p.setPen(QPen(QColor(0x94, 0xA3, 0xB8, 110), 1.2));
            p.setBrush(QColor(0x3B, 0x45, 0x56));
            p.drawEllipse(QPointF(bx, by), 7.0, 7.0);
            p.setBrush(QColor(0x16, 0x1B, 0x24));
            p.drawEllipse(QPointF(bx, by), 3.0, 3.0);
        }
    }

    // 2. Central PCB / battery-tab inspection workpiece.
    const QRectF boardRect(w * 0.19, h * 0.21, w * 0.62, h * 0.58);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 95));
    p.drawRoundedRect(boardRect.translated(3.0, 4.0), 8.0, 8.0);

    QLinearGradient pcbGrad(boardRect.topLeft(), boardRect.bottomRight());
    pcbGrad.setColorAt(0.0, QColor(0x15, 0x43, 0x36));
    pcbGrad.setColorAt(0.5, QColor(0x10, 0x36, 0x2B));
    pcbGrad.setColorAt(1.0, QColor(0x0C, 0x2A, 0x22));
    p.setPen(QPen(QColor(0x47, 0x8F, 0x76, 150), 1.4));
    p.setBrush(pcbGrad);
    p.drawRoundedRect(boardRect, 7.0, 7.0);

    // Copper trace accents under solder mask.
    p.setPen(QPen(QColor(0x2D, 0x7A, 0x61, 90), 2.0));
    for (int i = 0; i < 6; ++i) {
        const qreal ty = boardRect.top() + boardRect.height() * (0.18 + i * 0.13);
        p.drawLine(QPointF(boardRect.left() + 18.0, ty), QPointF(boardRect.right() - 18.0, ty));
    }

    // Metallic solder pads along top and bottom edges of the workpiece.
    const int padCount = 8;
    const qreal padW = boardRect.width() * 0.055;
    const qreal padH = boardRect.height() * 0.09;
    for (int i = 0; i < padCount; ++i) {
        const qreal px = boardRect.left() + boardRect.width() * (0.11 + i * 0.105);
        for (qreal py : {boardRect.top() + 12.0, boardRect.bottom() - 12.0 - padH}) {
            QLinearGradient padGrad(px, py, px, py + padH);
            padGrad.setColorAt(0.0, QColor(0xF1, 0xF5, 0xF9));
            padGrad.setColorAt(0.5, QColor(0xB8, 0xC4, 0xD4));
            padGrad.setColorAt(1.0, QColor(0x7C, 0x8B, 0x9E));
            p.setPen(QPen(QColor(0xE2, 0xE8, 0xF0, 180), 0.9));
            p.setBrush(padGrad);
            p.drawRoundedRect(QRectF(px, py, padW, padH), 2.5, 2.5);
        }
    }

    // Brushed metallic battery tab / laser weld seam across center.
    const QRectF tabRect(boardRect.left() + boardRect.width() * 0.16, boardRect.center().y() - boardRect.height() * 0.15,
                         boardRect.width() * 0.68, boardRect.height() * 0.30);
    p.save();
    if (defect) {
        // Visible misalignment tilt & offset when NG defect is active.
        p.translate(tabRect.center() + QPointF(9.0, -5.0));
        p.rotate(4.2);
        p.translate(-tabRect.center());
    }
    QLinearGradient tabGrad(tabRect.topLeft(), tabRect.bottomLeft());
    tabGrad.setColorAt(0.0, QColor(0xD8, 0xE0, 0xEA));
    tabGrad.setColorAt(0.45, QColor(0xA8, 0xB6, 0xC8));
    tabGrad.setColorAt(1.0, QColor(0x6D, 0x7C, 0x8F));
    p.setPen(QPen(QColor(0xF8, 0xFA, 0xFC, 185), 1.2));
    p.setBrush(tabGrad);
    p.drawRoundedRect(tabRect, 4.0, 4.0);

    // Laser weld bead spots along center of battery tab.
    for (int i = 0; i < 6; ++i) {
        const qreal wx = tabRect.left() + tabRect.width() * (0.14 + i * 0.145);
        const qreal wy = tabRect.center().y();
        p.setPen(QPen(QColor(0x47, 0x55, 0x69), 1.0));
        p.setBrush(QColor(0xE2, 0xE8, 0xF0));
        p.drawEllipse(QPointF(wx, wy), 5.0, 3.2);
    }
    p.restore();

    // Two gold fiducial crosshairs on the PCB corners.
    const auto drawFiducial = [&](const QPointF &center) {
        p.setPen(QPen(QColor(0xF5, 0xB7, 0x2F), 1.5));
        p.setBrush(QColor(0xF5, 0xB7, 0x2F, 45));
        p.drawEllipse(center, 9.0, 9.0);
        p.setBrush(QColor(0xF5, 0xB7, 0x2F));
        p.drawEllipse(center, 3.0, 3.0);
        p.drawLine(QPointF(center.x() - 13.0, center.y()), QPointF(center.x() + 13.0, center.y()));
        p.drawLine(QPointF(center.x(), center.y() - 13.0), QPointF(center.x(), center.y() + 13.0));
    };
    drawFiducial(QPointF(boardRect.left() + 26.0, boardRect.top() + 34.0));
    drawFiducial(QPointF(boardRect.right() - 26.0, boardRect.bottom() - 34.0));

    // 3. Visible AOI defect visual cue when syntheticDefect is true.
    if (defect) {
        const QPointF defectPt(boardRect.center().x() + boardRect.width() * 0.11,
                               boardRect.center().y() - boardRect.height() * 0.04);
        // Dark weld scorch / solder bridge anomaly.
        QRadialGradient scorch(defectPt, 22.0);
        scorch.setColorAt(0.0, QColor(0x1E, 0x0A, 0x0A, 235));
        scorch.setColorAt(0.45, QColor(0x7F, 0x1D, 0x1D, 175));
        scorch.setColorAt(1.0, QColor(0xEF, 0x44, 0x44, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(scorch);
        p.drawEllipse(defectPt, 22.0, 16.0);

        // Optical defect highlight ring + offset indicator.
        p.setPen(QPen(QColor(0xFF, 0x4D, 0x4F), 2.0, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(defectPt, 26.0, 26.0);
        p.setPen(QPen(QColor(0xFB, 0xBF, 0x24), 1.6));
        p.drawLine(QPointF(defectPt.x() - 10.0, defectPt.y() - 10.0), QPointF(defectPt.x() + 10.0, defectPt.y() + 10.0));
        p.drawLine(QPointF(defectPt.x() + 10.0, defectPt.y() - 10.0), QPointF(defectPt.x() - 10.0, defectPt.y() + 10.0));

        QFont tagFont(QStringLiteral("Monospace"));
        tagFont.setStyleHint(QFont::TypeWriter);
        tagFont.setPixelSize(11);
        tagFont.setBold(true);
        p.setFont(tagFont);
        const QRectF tagRect(defectPt.x() + 28.0, defectPt.y() - 11.0, 96.0, 20.0);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xDC, 0x26, 0x26, 220));
        p.drawRoundedRect(tagRect, 4.0, 4.0);
        p.setPen(Qt::white);
        p.drawText(tagRect, Qt::AlignCenter, QStringLiteral("SHIFT +1.8mm"));
    }

    // 4. Subtle animated AOI exposure scanline sweep.
    if (frameIndex > 0) {
        const qreal scanY = std::fmod(qreal(frameIndex) * 7.5, qreal(h));
        QLinearGradient scanGrad(0, scanY - 14.0, 0, scanY + 14.0);
        scanGrad.setColorAt(0.0, QColor(56, 189, 248, 0));
        scanGrad.setColorAt(0.5, QColor(56, 189, 248, 34));
        scanGrad.setColorAt(1.0, QColor(56, 189, 248, 0));
        p.fillRect(QRectF(0, scanY - 14.0, w, 28.0), scanGrad);
    }

    // 5. Crisp camera sensor telemetry line (bottom-left, stays clear of widget HUD).
    QFont monoFont(QStringLiteral("Monospace"));
    monoFont.setStyleHint(QFont::TypeWriter);
    monoFont.setPixelSize(11);
    p.setFont(monoFont);
    const QString tsText =
        timestampMs > 0 ? QDateTime::fromMSecsSinceEpoch(timestampMs).toString(QStringLiteral("HH:mm:ss.zzz"))
                        : QStringLiteral("00:00:00.000");
    const QString telemetry =
        QStringLiteral("CAM-AOI-01 | EXP 2.0ms | PART #%1 | %2")
            .arg(QString::number(1000 + (frameIndex / 10)).rightJustified(6, QLatin1Char('0')), tsText);
    p.setPen(QColor(203, 213, 225, 195));
    p.drawText(QRectF(12.0, h - 46.0, w - 24.0, 18.0), Qt::AlignLeft | Qt::AlignVCenter, telemetry);

    return img;
}

} // namespace fhmi
