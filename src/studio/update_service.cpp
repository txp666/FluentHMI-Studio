#include "studio/update_service.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <utility>

namespace fhmi {

namespace {

constexpr int CheckTimeoutMs = 15000;
constexpr int CosCheckTimeoutMs = 8000;
// Downloads may be slow; this is how long no data may arrive, not the whole transfer.
constexpr int DownloadStallMs = 60000;

} // namespace

UpdateService::UpdateService(QObject *parent)
    : QObject(parent), m_network(new QNetworkAccessManager(this)), m_releaseUrl(defaultReleaseUrl()),
      m_cosUrl(qEnvironmentVariableIsEmpty("FHMI_UPDATE_URL") ? UpdateRelease::cosManifestUrl() : QUrl()),
      m_cosKey(UpdateRelease::cosPublicKey()),
      m_packageSuffix(UpdateRelease::packageSuffix())
{
    qRegisterMetaType<fhmi::ReleaseInfo>();
}

UpdateService::~UpdateService() { abort(); }

QUrl UpdateService::defaultReleaseUrl()
{
    const QString overridden = qEnvironmentVariable("FHMI_UPDATE_URL");
    return QUrl(overridden.isEmpty()
                    ? QStringLiteral("https://api.github.com/repos/txp666/FluentHMI-Studio/releases/latest")
                    : overridden);
}

QNetworkReply *UpdateService::get(const QUrl &url, int timeoutMs, bool sameOrigin)
{
    QNetworkRequest request(url);
    if (sameOrigin) {
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    } else {
        request.setRawHeader("Accept", "application/vnd.github+json");
    }
    // GitHub refuses API requests without one.
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("FluentHMI-Studio/" FHMI_VERSION));
    request.setTransferTimeout(timeoutMs);
    QNetworkReply *reply = m_network->get(request);
    m_reply = reply;
    return reply;
}

QString UpdateService::replyError(QNetworkReply *reply) const
{
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 404) {
        return tr("没有找到已发布的版本");
    }
    if (status == 403 && reply->rawHeader("x-ratelimit-remaining") == "0") {
        return tr("GitHub 请求次数已达上限，请稍后再试");
    }
    if (status >= 400) {
        return tr("服务器返回 HTTP %1").arg(status);
    }
    if (reply->error() == QNetworkReply::OperationCanceledError || reply->error() == QNetworkReply::TimeoutError) {
        return tr("连接超时");
    }
    return tr("网络错误: %1").arg(reply->errorString());
}

void UpdateService::check()
{
    abort();
    fetchRelease(!m_cosUrl.isEmpty());
}

void UpdateService::fetchRelease(bool cos)
{
    QNetworkReply *reply = get(cos ? m_cosUrl : m_releaseUrl, cos ? CosCheckTimeoutMs : CheckTimeoutMs, cos);
    if (cos) {
        reply->setReadBufferSize(UpdateRelease::MaxCosManifestBytes + 1);
        connect(reply, &QNetworkReply::readyRead, this, [reply]() {
            if (reply->bytesAvailable() > UpdateRelease::MaxCosManifestBytes) {
                reply->abort();
            }
        });
    }
    connect(reply, &QNetworkReply::finished, this, [this, reply, cos]() {
        m_reply.clear();
        reply->deleteLater();
        ReleaseInfo release;
        if (cos) {
            if (reply->error() == QNetworkReply::NoError &&
                UpdateRelease::parseSigned(reply->readAll(), m_packageSuffix, m_cosUrl, m_cosKey, &release)) {
                emit checked(release);
            } else {
                fetchRelease(false);
            }
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            emit failed(replyError(reply));
            return;
        }
        QString error;
        if (!UpdateRelease::parse(reply->readAll(), m_packageSuffix, &release, &error)) {
            emit failed(error);
            return;
        }
        emit checked(release);
    });
}

void UpdateService::download(const ReleaseInfo &release, const QString &dir)
{
    abort();
    m_release = release;
    m_target = QDir(dir).filePath(release.package.name);
    if (!release.hasPackage()) {
        emit failed(tr("这个版本没有适用于本平台的安装包"));
        return;
    }
    if (!release.signedDigest.isEmpty()) {
        fetchPackage(release.package.url, release.signedDigest, true);
        return;
    }
    // The checksum first: it is small, and without it the package cannot be trusted.
    QNetworkReply *reply = get(release.checksum.url, CheckTimeoutMs);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        m_reply.clear();
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            emit failed(replyError(reply));
            return;
        }
        const QByteArray digest = UpdateRelease::checksumFor(reply->readAll(), m_release.package.name);
        if (digest.isEmpty()) {
            emit failed(tr("校验文件中没有 %1 的 SHA-256").arg(m_release.package.name));
            return;
        }
        fetchPackage(m_release.package.url, digest);
    });
}

void UpdateService::fetchPackage(const QUrl &url, const QByteArray &expectedDigest, bool sameOrigin)
{
    QDir().mkpath(QFileInfo(m_target).absolutePath());
    m_partial.setFileName(m_target + QStringLiteral(".part"));
    if (!m_partial.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        emit failed(tr("无法写入 %1").arg(QDir::toNativeSeparators(m_partial.fileName())));
        return;
    }
    m_hash.reset();
    QNetworkReply *reply = get(url, DownloadStallMs, sameOrigin);
    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty()) {
            return;
        }
        m_hash.addData(chunk);
        if (m_partial.write(chunk) != chunk.size()) {
            const QString err = tr("写入 %1 失败: %2")
                                    .arg(QDir::toNativeSeparators(m_partial.fileName()), m_partial.errorString());
            abort();
            emit failed(err);
        }
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        emit progress(received, total > 0 ? total : m_release.package.size);
    });
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, expectedDigest]() { finishPackage(reply, expectedDigest); });
}

void UpdateService::finishPackage(QNetworkReply *reply, const QByteArray &expectedDigest)
{
    m_reply.clear();
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) {
        packageFailed(replyError(reply), expectedDigest);
        return;
    }
    const QByteArray rest = reply->readAll();
    if (!rest.isEmpty()) {
        m_hash.addData(rest);
        if (m_partial.write(rest) != rest.size()) {
            const QString err = tr("写入 %1 失败: %2")
                                    .arg(QDir::toNativeSeparators(m_partial.fileName()), m_partial.errorString());
            discardPartial();
            emit failed(err);
            return;
        }
    }
    if (!m_partial.flush()) {
        const QString err = tr("写入 %1 失败: %2")
                                .arg(QDir::toNativeSeparators(m_partial.fileName()), m_partial.errorString());
        discardPartial();
        emit failed(err);
        return;
    }
    const qint64 size = m_partial.size();
    m_partial.close();
    if (m_release.package.size > 0 && size != m_release.package.size) {
        packageFailed(tr("下载不完整（%1 / %2 字节）").arg(size).arg(m_release.package.size), expectedDigest);
        return;
    }
    if (m_hash.result().toHex() != expectedDigest) {
        packageFailed(tr("安装包校验失败：SHA-256 与发布的校验文件不一致"), expectedDigest);
        return;
    }
    QFile::remove(m_target);
    if (!m_partial.rename(m_target)) {
        discardPartial();
        emit failed(tr("无法写入 %1").arg(QDir::toNativeSeparators(m_target)));
        return;
    }
    emit downloaded(m_target);
}

void UpdateService::packageFailed(const QString &message, const QByteArray &expectedDigest)
{
    discardPartial();
    const QUrl fallback = std::exchange(m_release.fallbackPackage, QUrl());
    if (fallback.isEmpty()) {
        emit failed(message);
        return;
    }
    fetchPackage(fallback, expectedDigest);
}

void UpdateService::discardPartial()
{
    m_partial.close();
    m_partial.remove();
}

void UpdateService::abort()
{
    if (QNetworkReply *reply = m_reply.data()) {
        m_reply.clear();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (m_partial.isOpen()) {
        discardPartial();
    }
}

} // namespace fhmi
