#include "comm/plugin/provider_host.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QProcessEnvironment>
#include <QtCore/QQueue>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace fhmi {

namespace {

bool isInvalidPythonCandidate(const QString &path)
{
    if (path.trimmed().isEmpty())
        return true;
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile() || !fi.isExecutable())
        return true;
#if defined(Q_OS_WIN)
    if (fi.size() <= 0)
        return true;
    const QString normalized = QDir::fromNativeSeparators(fi.absoluteFilePath());
    if (normalized.contains(QLatin1String("/WindowsApps/"), Qt::CaseInsensitive) ||
        normalized.contains(QLatin1String("Microsoft/WindowsApps"), Qt::CaseInsensitive))
        return true;
#endif
    return false;
}

QJsonObject parseOptionsObject(const QString &optionsJson)
{
    const QString trimmed = optionsJson.trimmed();
    if (trimmed.isEmpty())
        return {};
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &pe);
    if (pe.error == QJsonParseError::NoError && doc.isObject())
        return doc.object();
    return {};
}

QJsonArray needsToJsonArray(const QList<PointNeed> &needs, int defaultPeriodMs)
{
    QJsonArray arr;
    for (const PointNeed &n : needs) {
        arr.append(QJsonObject{
            {QStringLiteral("address"), n.address},
            {QStringLiteral("dataType"), n.dataType},
            {QStringLiteral("periodMs"), n.periodMs > 0 ? n.periodMs : defaultPeriodMs},
        });
    }
    return arr;
}

QString normalizeQuality(const QString &raw)
{
    const QString q = raw.trimmed().toLower();
    if (q.isEmpty() || q == QLatin1String("good"))
        return QStringLiteral("good");
    if (q == QLatin1String("invalid"))
        return QStringLiteral("invalid");
    if (q == QLatin1String("config_error"))
        return QStringLiteral("config_error");
    if (q == QLatin1String("disconnected"))
        return QStringLiteral("disconnected");
    return QStringLiteral("bad");
}

} // namespace

QString ProviderHost::resolvePython3Executable(QString *error)
{
    const QStringList candidates = {QStringLiteral("python3"), QStringLiteral("python")};

#if defined(Q_OS_WIN)
    // Walk PATH entries explicitly so a WindowsApps 0-byte store alias does not mask a real python.exe later in PATH.
    const QString envPath = qEnvironmentVariable("PATH");
    const QStringList dirs = envPath.split(QDir::listSeparator(), Qt::SkipEmptyParts);
    for (const QString &name : candidates) {
        const QString direct = QStandardPaths::findExecutable(name);
        if (!isInvalidPythonCandidate(direct))
            return direct;
        for (QString dir : dirs) {
            dir = dir.trimmed();
            while (dir.startsWith(QLatin1Char('"')))
                dir.remove(0, 1);
            while (dir.endsWith(QLatin1Char('"')))
                dir.chop(1);
            if (dir.isEmpty())
                continue;
            const QString found = QStandardPaths::findExecutable(name, {dir});
            if (!isInvalidPythonCandidate(found))
                return found;
        }
    }
#else
    for (const QString &name : candidates) {
        const QString found = QStandardPaths::findExecutable(name);
        if (!isInvalidPythonCandidate(found))
            return found;
    }
#endif

    if (error)
        *error = QCoreApplication::translate("fhmi", "未找到可用的 Python 3 解释器（python3 / python）");
    return {};
}

struct ProviderHost::Impl
{
    struct PendingWrite
    {
        PointWriteCommand command;
        quint64 sessionGen = 0;
    };

    struct PendingRpc
    {
        qint64 rpcId = 0;
        QString method;
        qint64 sentAtMs = 0;
        QPointer<QTimer> timeoutTimer;
        PendingWrite write;
        QList<PointNeed> polledNeeds;
        int configuredPeriodMs = 0;
    };

    struct Session
    {
        QString id;
        SidecarPlugin::Config config;
        std::optional<SidecarPluginInfo> pluginInfo;
        QPointer<QProcess> process;
        QPointer<QTimer> pollTimer;
        QPointer<QTimer> reconnectTimer;
        QPointer<QTimer> writePumpTimer;
        QByteArray stdoutBuf;
        QByteArray stderrRing;
        QList<PointNeed> needs;
        QQueue<PendingWrite> queuedWrites;
        QHash<qint64, PendingRpc> pendingRpcs;
        QList<qint64> crashTimestampsMs;
        qint64 nextRpcId = 1;
        quint64 sessionGen = 0;
        int backoffStep = 0;
        QString state = QStringLiteral("disconnected");
        QString missingReason;
        bool wantOpen = false;
        bool connected = false;
        bool handshakeDone = false;
        bool stopping = false;
        bool missingPlugin = false;
        bool circuitOpen = false;
        bool needsInitialized = false;
        bool hasCapabilities = false;
        bool capPush = false;
        bool capPoll = true;
        bool capWrite = true;
        bool usesReadMethod = false;
        bool pingSupported = true;
        bool pollInFlight = false;
        bool pingInFlight = false;
        bool writeInFlight = false;

        QString endpointLabel() const
        {
            if (config.endpoint.isEmpty())
                return config.pluginId;
            return config.pluginId + QStringLiteral(" · ") + config.endpoint;
        }
    };

    explicit Impl(ProviderHost *owner) : q(owner) { clock.start(); }

    bool isLiveSession(const std::shared_ptr<Session> &s) const
    {
        if (!s)
            return false;
        const auto it = sessions.find(s->id);
        return it != sessions.end() && it->second == s;
    }

    void setState(const std::shared_ptr<Session> &s, const QString &state, const QString &detail = {})
    {
        if (!s)
            return;
        s->state = state;
        emit q->runtimeStateChanged(s->id, state, detail);
    }

    void emitConfigErrorSamples(const std::shared_ptr<Session> &s)
    {
        if (!s || s->needs.isEmpty())
            return;
        const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
        const QString detail =
            s->missingReason.isEmpty() ? tr("插件未安装: %1").arg(s->config.pluginId) : s->missingReason;
        QList<PointSample> batch;
        batch.reserve(s->needs.size());
        for (const PointNeed &n : std::as_const(s->needs)) {
            batch.append(PointSample{QStringLiteral("plugin"), s->id, n.address, n.dataType, {},
                                     QStringLiteral("config_error"), detail, nowUtc, s->sessionGen});
        }
        emit q->samplesReceived(batch);
    }

    void emitAllDisconnectedSamples(const std::shared_ptr<Session> &s, const QString &detail = {})
    {
        if (!s || s->needs.isEmpty())
            return;
        const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
        QList<PointSample> batch;
        batch.reserve(s->needs.size());
        for (const PointNeed &n : std::as_const(s->needs)) {
            batch.append(PointSample{QStringLiteral("plugin"), s->id, n.address, n.dataType, {},
                                     QStringLiteral("disconnected"), detail, nowUtc, s->sessionGen});
        }
        emit q->samplesReceived(batch);
    }

    void clearPendingRpcs(const std::shared_ptr<Session> &s, const QString &reason)
    {
        const auto keys = s->pendingRpcs.keys();
        for (qint64 rpcId : keys) {
            PendingRpc rpc = s->pendingRpcs.take(rpcId);
            if (rpc.timeoutTimer) {
                rpc.timeoutTimer->stop();
                rpc.timeoutTimer->deleteLater();
            }
            if (rpc.method == QLatin1String("write")) {
                emit q->writeFinished(s->id, rpc.write.sessionGen, false, reason);
            } else if (rpc.method == QLatin1String("poll") || rpc.method == QLatin1String("read")) {
                const qint64 rtt = std::max<qint64>(0, clock.elapsed() - rpc.sentAtMs);
                emit q->readSampled(PointReadTelemetry{QStringLiteral("plugin"), s->id, s->endpointLabel(), rpc.method,
                                                       rpc.configuredPeriodMs, rtt, false, reason});
            }
        }
        s->pollInFlight = false;
        s->pingInFlight = false;
        s->writeInFlight = false;
        while (!s->queuedWrites.isEmpty()) {
            const PendingWrite pw = s->queuedWrites.dequeue();
            emit q->writeFinished(s->id, pw.sessionGen, false, reason);
        }
    }

    void stopProcess(const std::shared_ptr<Session> &s)
    {
        if (!s)
            return;
        s->stopping = true;
        if (s->pollTimer)
            s->pollTimer->stop();
        if (s->writePumpTimer)
            s->writePumpTimer->stop();
        if (s->reconnectTimer)
            s->reconnectTimer->stop();
        s->stdoutBuf.clear();

        if (QProcess *proc = s->process.data()) {
            s->process.clear();
            proc->disconnect(q);
            if (proc->state() == QProcess::Starting)
                proc->waitForStarted(200);
            if (proc->state() != QProcess::NotRunning) {
                if (proc->isWritable()) {
                    const QJsonObject req{
                        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                        {QStringLiteral("id"), s->nextRpcId++},
                        {QStringLiteral("method"), QStringLiteral("shutdown")},
                        {QStringLiteral("params"), QJsonObject{}},
                    };
                    QByteArray line = QJsonDocument(req).toJson(QJsonDocument::Compact);
                    line.append('\n');
                    proc->write(line);
                    proc->waitForBytesWritten(100);
                }
                proc->closeWriteChannel();
                if (!proc->waitForFinished(250)) {
                    proc->terminate();
                    if (!proc->waitForFinished(150)) {
                        proc->kill();
                        proc->waitForFinished(250);
                    }
                }
            }
            if (processSignalDepth == 0)
                delete proc;
            else
                proc->deleteLater();
        }
        s->stopping = false;
    }

    int effectivePollIntervalMs(const Session *s) const
    {
        int period = std::max(10, s->config.periodMs);
        for (const PointNeed &n : s->needs) {
            if (n.periodMs > 0)
                period = std::min(period, std::max(10, n.periodMs));
        }
        return period;
    }

    bool sendRpc(const std::shared_ptr<Session> &s, const QString &method, const QJsonObject &params, int timeoutMs,
                 PendingRpc *templateRpc = nullptr)
    {
        if (!isLiveSession(s) || !s->process || s->process->state() != QProcess::Running)
            return false;
        const qint64 rpcId = s->nextRpcId++;
        const QJsonObject msg{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), rpcId},
            {QStringLiteral("method"), method},
            {QStringLiteral("params"), params},
        };
        QByteArray line = QJsonDocument(msg).toJson(QJsonDocument::Compact);
        line.append('\n');
        const qint64 written = s->process->write(line);
        if (written != line.size())
            return false;

        PendingRpc rpc = templateRpc ? *templateRpc : PendingRpc{};
        rpc.rpcId = rpcId;
        rpc.method = method;
        rpc.sentAtMs = clock.elapsed();

        auto *timer = new QTimer(q);
        timer->setSingleShot(true);
        rpc.timeoutTimer = timer;
        const QString id = s->id;
        QObject::connect(timer, &QTimer::timeout, q, [this, id, rpcId]() {
            auto it = sessions.find(id);
            if (it != sessions.end()) {
                const std::shared_ptr<Session> sess = it->second;
                onRpcTimeout(sess, rpcId);
            }
        });
        timer->start(std::clamp(timeoutMs, 100, 60000));
        s->pendingRpcs.insert(rpcId, std::move(rpc));
        return true;
    }

    void sendSetNeeds(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->connected || !s->handshakeDone)
            return;
        const QJsonObject params{{QStringLiteral("points"), needsToJsonArray(s->needs, s->config.periodMs)}};
        sendRpc(s, QStringLiteral("set_needs"), params, s->config.timeoutMs);
    }

    void applyNeedsToSession(const std::shared_ptr<Session> &s)
    {
        QList<PointNeed> next;
        QHash<QString, qsizetype> indexByKey;
        const int defaultPeriodMs = std::max(10, s->config.periodMs);
        auto effectivePeriod = [defaultPeriodMs](int periodMs) {
            return periodMs > 0 ? periodMs : defaultPeriodMs;
        };
        for (const PointNeed &need : std::as_const(allNeeds)) {
            if (need.sourceCardId != s->id)
                continue;
            if (!need.protocolId.isEmpty() && need.protocolId != QLatin1String("plugin"))
                continue;
            if (need.extra.value(QStringLiteral("access")).toString() == QLatin1String("W"))
                continue;
            const QString key = need.matchKey();
            const auto it = indexByKey.constFind(key);
            if (it != indexByKey.constEnd()) {
                PointNeed &existing = next[*it];
                const int existingEff = effectivePeriod(existing.periodMs);
                const int incomingEff = effectivePeriod(need.periodMs);
                if (incomingEff < existingEff)
                    existing.periodMs = incomingEff;
                continue;
            }
            indexByKey.insert(key, next.size());
            next.append(need);
        }
        const bool changed = !s->needsInitialized || s->needs != next;
        s->needsInitialized = true;
        s->needs = std::move(next);

        if (s->missingPlugin) {
            emitConfigErrorSamples(s);
            return;
        }
        if (changed && s->connected && s->handshakeDone) {
            sendSetNeeds(s);
            schedulePollTimer(s, 0);
        }
    }

    void schedulePollTimer(const std::shared_ptr<Session> &s, int delayMs)
    {
        if (!isLiveSession(s) || !s->pollTimer || !s->connected || !s->handshakeDone)
            return;
        s->pollTimer->start(std::max(0, delayMs));
    }

    void pumpWrites(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->connected || !s->handshakeDone || s->writeInFlight)
            return;
        while (isLiveSession(s) && s->connected && s->handshakeDone && !s->writeInFlight &&
               !s->queuedWrites.isEmpty()) {
            PendingWrite pw = s->queuedWrites.dequeue();
            if (pw.sessionGen != s->sessionGen) {
                emit q->writeFinished(s->id, pw.sessionGen, false, tr("插件会话已变更，写入已取消"));
                continue;
            }
            const QJsonObject params{
                {QStringLiteral("address"), pw.command.address},
                {QStringLiteral("dataType"), pw.command.dataType},
                {QStringLiteral("value"), QJsonValue::fromVariant(pw.command.value)},
            };
            PendingRpc tmpl;
            tmpl.write = pw;
            if (!sendRpc(s, QStringLiteral("write"), params, s->config.timeoutMs, &tmpl)) {
                emit q->writeFinished(s->id, pw.sessionGen, false, tr("无法向协议插件进程发送写入请求"));
                continue;
            }
            // Strictly serialize writes one-at-a-time per connection so audit order stays deterministic.
            s->writeInFlight = true;
            return;
        }
    }

    void onPollTick(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->connected || !s->handshakeDone)
            return;
        if (s->capPoll) {
            if (!s->needs.isEmpty() && !s->pollInFlight) {
                const int period = effectivePollIntervalMs(s.get());
                const QString method = s->usesReadMethod ? QStringLiteral("read") : QStringLiteral("poll");
                const QJsonObject params{{QStringLiteral("points"), needsToJsonArray(s->needs, s->config.periodMs)}};
                PendingRpc tmpl;
                tmpl.polledNeeds = s->needs;
                tmpl.configuredPeriodMs = period;
                if (sendRpc(s, method, params, s->config.timeoutMs, &tmpl))
                    s->pollInFlight = true;
            }
            schedulePollTimer(s, effectivePollIntervalMs(s.get()));
            return;
        }
        if (s->capPush && s->pingSupported) {
            const int pingInterval = std::max(1000, s->config.periodMs);
            if (!s->pingInFlight) {
                PendingRpc tmpl;
                tmpl.configuredPeriodMs = pingInterval;
                if (sendRpc(s, QStringLiteral("ping"), QJsonObject{}, s->config.timeoutMs, &tmpl))
                    s->pingInFlight = true;
            }
            schedulePollTimer(s, pingInterval);
        }
    }

    void publishSamplesArray(const std::shared_ptr<Session> &s, const QJsonArray &arr)
    {
        if (!isLiveSession(s) || arr.isEmpty())
            return;
        const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
        QList<PointSample> batch;
        batch.reserve(arr.size());
        for (const QJsonValue &v : arr) {
            if (!v.isObject())
                continue;
            const QJsonObject obj = v.toObject();
            const QString addr = obj.value(QStringLiteral("address")).toString().trimmed();
            if (addr.isEmpty())
                continue;
            const QString quality = normalizeQuality(obj.value(QStringLiteral("quality")).toString());
            const QString detail = obj.value(QStringLiteral("detail")).toString();
            const QVariant rawVal = obj.value(QStringLiteral("value")).toVariant();
            const QString explicitType = obj.value(QStringLiteral("dataType")).toString().trimmed();

            QStringList targetTypes;
            if (!explicitType.isEmpty()) {
                targetTypes.append(explicitType);
            } else {
                for (const PointNeed &n : std::as_const(s->needs)) {
                    if (n.address == addr && !targetTypes.contains(n.dataType))
                        targetTypes.append(n.dataType);
                }
                if (targetTypes.isEmpty())
                    targetTypes.append(QStringLiteral("float64"));
            }

            QDateTime ts = nowUtc;
            const QString tsText = obj.value(QStringLiteral("timestamp")).toString().trimmed();
            if (!tsText.isEmpty()) {
                const QDateTime parsedTs = QDateTime::fromString(tsText, Qt::ISODateWithMs);
                if (parsedTs.isValid())
                    ts = parsedTs;
            } else {
                const QJsonValue tsMsVal = obj.value(QStringLiteral("timestampMs"));
                if (tsMsVal.isDouble() && std::isfinite(tsMsVal.toDouble())) {
                    const qint64 ms = static_cast<qint64>(tsMsVal.toDouble());
                    if (ms > 0) {
                        const QDateTime parsedTs = QDateTime::fromMSecsSinceEpoch(ms).toUTC();
                        if (parsedTs.isValid())
                            ts = parsedTs;
                    }
                }
            }

            for (const QString &dt : targetTypes) {
                QVariant finalVal = rawVal;
                QString sampleQuality = quality;
                QString sampleDetail = detail;
                if (quality == QLatin1String("good")) {
                    QVariant typed;
                    QString parseErr;
                    if (!rawVal.isValid() || rawVal.isNull() ||
                        !SidecarPlugin::parseValueForType(rawVal, dt, &typed, &parseErr)) {
                        sampleQuality = QStringLiteral("bad");
                        finalVal = {};
                        if (sampleDetail.isEmpty())
                            sampleDetail = parseErr.isEmpty() ? tr("协议插件返回了无效采样值") : parseErr;
                    } else {
                        finalVal = typed;
                    }
                }
                batch.append(PointSample{QStringLiteral("plugin"), s->id, addr, dt, finalVal, sampleQuality,
                                         sampleDetail, ts, s->sessionGen});
            }
        }
        if (!batch.isEmpty())
            emit q->samplesReceived(batch);
    }

    void handleJsonMessage(const std::shared_ptr<Session> &s, const QJsonObject &obj)
    {
        if (!isLiveSession(s))
            return;
        // Async notification (no "id" or null "id").
        const QJsonValue idVal = obj.value(QStringLiteral("id"));
        if (idVal.isUndefined() || idVal.isNull()) {
            const QString method = obj.value(QStringLiteral("method")).toString();
            if (method == QLatin1String("samples")) {
                const QJsonValue paramsVal = obj.value(QStringLiteral("params"));
                if (paramsVal.isArray())
                    publishSamplesArray(s, paramsVal.toArray());
                else if (paramsVal.isObject())
                    publishSamplesArray(s, paramsVal.toObject().value(QStringLiteral("samples")).toArray());
            } else if (method == QLatin1String("log")) {
                const QString msg =
                    obj.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toString();
                if (!msg.isEmpty())
                    emit q->logMessage(s->id + QStringLiteral(": ") + msg);
            }
            return;
        }

        const qint64 rpcId = idVal.toInteger(-1);
        auto it = s->pendingRpcs.find(rpcId);
        if (it == s->pendingRpcs.end())
            return;
        PendingRpc rpc = it.value();
        s->pendingRpcs.erase(it);
        if (rpc.timeoutTimer) {
            rpc.timeoutTimer->stop();
            rpc.timeoutTimer->deleteLater();
        }
        const qint64 rtt = std::max<qint64>(0, clock.elapsed() - rpc.sentAtMs);

        const bool hasError = obj.contains(QStringLiteral("error")) && !obj.value(QStringLiteral("error")).isNull();
        const QJsonObject errObj = obj.value(QStringLiteral("error")).toObject();
        const int errCode = errObj.value(QStringLiteral("code")).toInt(0);
        const QString errMsg = errObj.value(QStringLiteral("message")).toString(tr("插件返回未知错误"));
        const QJsonObject resultObj = obj.value(QStringLiteral("result")).toObject();

        if (rpc.method == QLatin1String("hello")) {
            if (hasError) {
                const QString msg = tr("插件握手失败：%1").arg(errMsg);
                handleUnexpectedExit(s, msg);
                return;
            }
            const QJsonValue pvVal = resultObj.value(QStringLiteral("protocolVersion"));
            if (!pvVal.isUndefined() && !pvVal.isNull()) {
                if (!pvVal.isString() || pvVal.toString().trimmed() != QLatin1String("1.0")) {
                    const QString msg =
                        tr("插件返回不支持的通信协议版本：%1").arg(pvVal.toVariant().toString());
                    handleUnexpectedExit(s, msg);
                    return;
                }
            }
            s->handshakeDone = true;
            s->connected = true;
            s->sessionGen = ++nextSessionGen;
            s->backoffStep = 0;

            const QJsonValue capsVal = resultObj.value(QStringLiteral("capabilities"));
            if (capsVal.isArray() && !capsVal.toArray().isEmpty()) {
                s->hasCapabilities = true;
                QSet<QString> caps;
                for (const QJsonValue &c : capsVal.toArray())
                    caps.insert(c.toString().trimmed().toLower());
                s->capPush = caps.contains(QStringLiteral("push"));
                s->capPoll = caps.contains(QStringLiteral("poll")) || caps.contains(QStringLiteral("read"));
                s->usesReadMethod = caps.contains(QStringLiteral("read")) && !caps.contains(QStringLiteral("poll"));
                s->capWrite = caps.contains(QStringLiteral("write"));
            } else {
                s->hasCapabilities = false;
                s->capPush = false;
                s->capPoll = true;
                s->usesReadMethod = false;
                s->capWrite = true;
            }

            const QString displayName =
                (s->pluginInfo && !s->pluginInfo->name.isEmpty()) ? s->pluginInfo->name : s->config.pluginId;
            const QString statusMsg = tr("插件已连接: %1").arg(displayName);
            setState(s, QStringLiteral("connected"), statusMsg);
            if (!isLiveSession(s) || !s->connected)
                return;
            emit q->statusChanged(s->id, true, statusMsg);
            if (!isLiveSession(s) || !s->connected)
                return;
            emit q->logMessage(s->id + QStringLiteral(": ") + statusMsg);
            if (!isLiveSession(s) || !s->connected)
                return;

            if (!s->needs.isEmpty())
                sendSetNeeds(s);
            schedulePollTimer(s, 0);
            if (!s->queuedWrites.isEmpty())
                pumpWrites(s);
            return;
        }

        if (rpc.method == QLatin1String("set_needs")) {
            if (hasError && errCode != -32601)
                emit q->logMessage(s->id + QStringLiteral(": set_needs: ") + errMsg);
            return;
        }

        if (rpc.method == QLatin1String("poll") || rpc.method == QLatin1String("read")) {
            s->pollInFlight = false;
            if (hasError && errCode == -32601 && rpc.method == QLatin1String("poll") && !s->usesReadMethod) {
                s->usesReadMethod = true;
                schedulePollTimer(s, 0);
                return;
            }
            if (hasError) {
                emit q->readSampled(PointReadTelemetry{QStringLiteral("plugin"), s->id, s->endpointLabel(), rpc.method,
                                                       rpc.configuredPeriodMs, rtt, false, errMsg});
                if (!isLiveSession(s))
                    return;
                emit q->errorOccurred(s->id, errMsg);
                if (!isLiveSession(s))
                    return;
                const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
                QList<PointSample> badBatch;
                badBatch.reserve(rpc.polledNeeds.size());
                for (const PointNeed &n : rpc.polledNeeds) {
                    badBatch.append(PointSample{QStringLiteral("plugin"), s->id, n.address, n.dataType, {},
                                                QStringLiteral("bad"), errMsg, nowUtc, s->sessionGen});
                }
                if (!badBatch.isEmpty())
                    emit q->samplesReceived(badBatch);
                return;
            }
            emit q->readSampled(PointReadTelemetry{QStringLiteral("plugin"), s->id, s->endpointLabel(), rpc.method,
                                                   rpc.configuredPeriodMs, rtt, true, QString()});
            if (!isLiveSession(s))
                return;
            publishSamplesArray(s, resultObj.value(QStringLiteral("samples")).toArray());
            return;
        }

        if (rpc.method == QLatin1String("ping")) {
            s->pingInFlight = false;
            if (hasError && errCode == -32601) {
                s->pingSupported = false;
                return;
            }
            emit q->readSampled(PointReadTelemetry{QStringLiteral("plugin"), s->id, s->endpointLabel(),
                                                   QStringLiteral("ping"), rpc.configuredPeriodMs, rtt, !hasError,
                                                   hasError ? errMsg : QString()});
            return;
        }

        if (rpc.method == QLatin1String("write")) {
            s->writeInFlight = false;
            if (hasError) {
                emit q->errorOccurred(s->id, errMsg);
                if (isLiveSession(s))
                    emit q->writeFinished(s->id, rpc.write.sessionGen, false, errMsg);
            } else {
                const QJsonValue okVal = resultObj.value(QStringLiteral("ok"));
                if (!okVal.isBool() || !okVal.toBool()) {
                    const QString msg = resultObj.value(QStringLiteral("error")).toString(
                        okVal.isBool() ? tr("插件写入被拒绝") : tr("插件写入响应缺少有效的 ok: true 确认"));
                    emit q->errorOccurred(s->id, msg);
                    if (isLiveSession(s))
                        emit q->writeFinished(s->id, rpc.write.sessionGen, false, msg);
                } else {
                    emit q->writeFinished(s->id, rpc.write.sessionGen, true, QString());
                }
            }
            if (isLiveSession(s) && s->connected && s->handshakeDone && !s->queuedWrites.isEmpty())
                pumpWrites(s);
            return;
        }
    }

    void onRpcTimeout(const std::shared_ptr<Session> &s, qint64 rpcId)
    {
        if (!isLiveSession(s))
            return;
        auto it = s->pendingRpcs.find(rpcId);
        if (it == s->pendingRpcs.end())
            return;
        PendingRpc rpc = it.value();
        s->pendingRpcs.erase(it);
        if (rpc.timeoutTimer) {
            rpc.timeoutTimer->stop();
            rpc.timeoutTimer->deleteLater();
        }
        const qint64 rtt = std::max<qint64>(0, clock.elapsed() - rpc.sentAtMs);
        const QString err = tr("协议插件请求 %1 超时 (%2 ms)").arg(rpc.method).arg(s->config.timeoutMs);

        if (rpc.method == QLatin1String("hello")) {
            handleUnexpectedExit(s, err);
            return;
        }
        if (rpc.method == QLatin1String("poll") || rpc.method == QLatin1String("read")) {
            s->pollInFlight = false;
            emit q->readSampled(PointReadTelemetry{QStringLiteral("plugin"), s->id, s->endpointLabel(), rpc.method,
                                                   rpc.configuredPeriodMs, rtt, false, err});
            if (!isLiveSession(s))
                return;
            emit q->errorOccurred(s->id, err);
            if (!isLiveSession(s))
                return;
            const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
            QList<PointSample> badBatch;
            for (const PointNeed &n : rpc.polledNeeds) {
                badBatch.append(PointSample{QStringLiteral("plugin"), s->id, n.address, n.dataType, {},
                                            QStringLiteral("bad"), err, nowUtc, s->sessionGen});
            }
            if (!badBatch.isEmpty())
                emit q->samplesReceived(badBatch);
            return;
        }
        if (rpc.method == QLatin1String("ping")) {
            s->pingInFlight = false;
            const QString pingErr = tr("协议插件心跳超时 (%1 ms)").arg(s->config.timeoutMs);
            emit q->readSampled(PointReadTelemetry{QStringLiteral("plugin"), s->id, s->endpointLabel(),
                                                   QStringLiteral("ping"), rpc.configuredPeriodMs, rtt, false,
                                                   pingErr});
            if (!isLiveSession(s))
                return;
            handleUnexpectedExit(s, pingErr);
            return;
        }
        if (rpc.method == QLatin1String("write")) {
            s->writeInFlight = false;
            emit q->errorOccurred(s->id, err);
            if (isLiveSession(s))
                emit q->writeFinished(s->id, rpc.write.sessionGen, false, err);
            if (isLiveSession(s) && s->connected && s->handshakeDone && !s->queuedWrites.isEmpty())
                pumpWrites(s);
            return;
        }
    }

    void onStdoutReady(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->process)
            return;
        QPointer<QProcess> proc = s->process;
        while (isLiveSession(s) && proc && s->process == proc) {
            proc->setReadChannel(QProcess::StandardOutput);
            const QByteArray chunk = proc->read(MaxStdoutLineBytes + 1);
            if (chunk.isEmpty())
                break;
            s->stdoutBuf.append(chunk);

            qsizetype offset = 0;
            bool aborted = false;
            while (offset < s->stdoutBuf.size()) {
                const qsizetype nl = s->stdoutBuf.indexOf('\n', offset);
                if (nl < 0) {
                    if (s->stdoutBuf.size() - offset > MaxStdoutLineBytes) {
                        s->stdoutBuf.clear();
                        const QString err = tr("协议插件 stdout 单行超过 1 MiB 上限，已强制终止进程");
                        handleUnexpectedExit(s, err);
                        aborted = true;
                    }
                    break;
                }
                const qsizetype lineLen = nl - offset;
                if (lineLen > MaxStdoutLineBytes) {
                    s->stdoutBuf.clear();
                    const QString err = tr("协议插件 stdout 单行超过 1 MiB 上限，已强制终止进程");
                    handleUnexpectedExit(s, err);
                    aborted = true;
                    break;
                }
                QByteArray line = s->stdoutBuf.mid(offset, lineLen);
                offset = nl + 1;
                if (line.endsWith('\r'))
                    line.chop(1);
                line = line.trimmed();
                if (line.isEmpty())
                    continue;

                QJsonParseError pe{};
                const QJsonDocument doc = QJsonDocument::fromJson(line, &pe);
                if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
                    emit q->logMessage(s->id + QStringLiteral(": ") +
                                       tr("忽略无效 JSON-RPC 输出：%1").arg(pe.errorString()));
                    if (!isLiveSession(s) || !proc || s->process != proc) {
                        aborted = true;
                        break;
                    }
                    continue;
                }
                handleJsonMessage(s, doc.object());
                if (!isLiveSession(s) || !proc || s->process != proc) {
                    aborted = true;
                    break;
                }
            }
            if (aborted)
                return;
            if (offset > 0)
                s->stdoutBuf.remove(0, offset);
        }
    }

    void onStderrReady(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || !s->process)
            return;
        QPointer<QProcess> proc = s->process;
        QByteArray tail;
        bool truncated = false;
        while (isLiveSession(s) && proc && s->process == proc) {
            proc->setReadChannel(QProcess::StandardError);
            const QByteArray chunk = proc->read(MaxStderrRingBytes);
            if (chunk.isEmpty())
                break;
            s->stderrRing.append(chunk);
            if (s->stderrRing.size() > MaxStderrRingBytes) {
                s->stderrRing.remove(0, s->stderrRing.size() - MaxStderrRingBytes);
                truncated = true;
            }
            tail.append(chunk);
            if (tail.size() > MaxStderrRingBytes) {
                tail.remove(0, tail.size() - MaxStderrRingBytes);
                truncated = true;
            }
        }
        if (!isLiveSession(s))
            return;
        const QString text = QString::fromUtf8(tail).trimmed();
        if (!text.isEmpty()) {
            const QString prefix = truncated ? QStringLiteral("…") : QString();
            emit q->logMessage(s->id + QStringLiteral(" [stderr]: ") + prefix + text);
        }
    }

    void handleUnexpectedExit(const std::shared_ptr<Session> &s, const QString &reason)
    {
        if (!s || s->stopping)
            return;
        const bool wasOpen = s->wantOpen;
        s->connected = false;
        s->handshakeDone = false;
        clearPendingRpcs(s, reason);
        stopProcess(s);
        if (isLiveSession(s))
            emitAllDisconnectedSamples(s, reason);
        if (!isLiveSession(s))
            return;

        if (!wasOpen) {
            setState(s, QStringLiteral("disconnected"), tr("协议插件未连接"));
            if (isLiveSession(s))
                emit q->statusChanged(s->id, false, tr("协议插件未连接"));
            return;
        }

        const qint64 now = clock.elapsed();
        s->crashTimestampsMs.removeIf([now](qint64 ts) { return (now - ts) > CircuitBreakerWindowMs; });
        s->crashTimestampsMs.append(now);

        if (s->crashTimestampsMs.size() >= CircuitBreakerCrashLimit) {
            s->circuitOpen = true;
            s->wantOpen = false;
            const QString breakerMsg = tr("插件连续崩溃已熔断，请检查后手动重连");
            setState(s, QStringLiteral("circuit_open"), breakerMsg);
            if (!isLiveSession(s))
                return;
            emit q->statusChanged(s->id, false, breakerMsg);
            if (!isLiveSession(s))
                return;
            emit q->errorOccurred(s->id, breakerMsg);
            if (!isLiveSession(s))
                return;
            emit q->logMessage(s->id + QStringLiteral(": ") + breakerMsg);
            return;
        }

        static constexpr std::array<int, 4> kBackoffs{500, 1000, 2000, 5000};
        const int delayMs = kBackoffs[size_t(std::min(s->backoffStep, 3))];
        s->backoffStep = std::min(s->backoffStep + 1, 3);

        setState(s, QStringLiteral("crashed"), reason);
        if (!isLiveSession(s))
            return;
        emit q->errorOccurred(s->id, reason);
        if (!isLiveSession(s))
            return;
        emit q->logMessage(s->id + QStringLiteral(": ") + reason);
        if (!isLiveSession(s))
            return;

        if (s->config.autoReconnect && !isolated && s->reconnectTimer) {
            const QString retryMsg = tr("插件进程异常退出，%1 ms 后重连").arg(delayMs);
            emit q->statusChanged(s->id, false, retryMsg);
            if (isLiveSession(s) && s->wantOpen && !isolated && s->reconnectTimer)
                s->reconnectTimer->start(delayMs);
        } else {
            s->wantOpen = false;
            emit q->statusChanged(s->id, false, reason);
        }
    }

    bool resolveAndValidatePlugin(const std::shared_ptr<Session> &s, QString *entryPathOut)
    {
        auto &registry = SidecarPluginRegistry::instance();
        auto info = registry.findPlugin(s->config.pluginId);
        if (!info) {
            registry.discoverDefaultPlugins();
            info = registry.findPlugin(s->config.pluginId);
        }
        if (!info) {
            s->pluginInfo.reset();
            s->missingPlugin = true;
            s->missingReason = tr("插件未安装: %1").arg(s->config.pluginId);
            return false;
        }
        QString resolvedPath;
        QString resolveErr;
        if (!SidecarPluginRegistry::resolveEntryExecutablePath(*info, &resolvedPath, &resolveErr)) {
            s->pluginInfo = *info;
            s->missingPlugin = true;
            s->missingReason = resolveErr.isEmpty() ? tr("插件入口无效: %1").arg(s->config.pluginId) : resolveErr;
            return false;
        }
        s->pluginInfo = *info;
        s->missingPlugin = false;
        s->missingReason.clear();
        if (entryPathOut)
            *entryPathOut = resolvedPath;
        return true;
    }

    void startPluginProcess(const std::shared_ptr<Session> &s)
    {
        if (!isLiveSession(s) || isolated || !s->wantOpen)
            return;
        if (s->reconnectTimer)
            s->reconnectTimer->stop();
        stopProcess(s);
        s->connected = false;
        s->handshakeDone = false;
        s->writeInFlight = false;
        s->stderrRing.clear();

        QString entryPath;
        if (!resolveAndValidatePlugin(s, &entryPath)) {
            s->wantOpen = false;
            setState(s, QStringLiteral("missing_plugin"), s->missingReason);
            if (!isLiveSession(s))
                return;
            emit q->statusChanged(s->id, false, s->missingReason);
            if (!isLiveSession(s))
                return;
            emit q->errorOccurred(s->id, s->missingReason);
            if (!isLiveSession(s))
                return;
            emit q->logMessage(s->id + QStringLiteral(": ") + s->missingReason);
            if (!isLiveSession(s))
                return;
            emitConfigErrorSamples(s);
            return;
        }

        const SidecarPluginInfo info = *s->pluginInfo;
        QString program;
        QStringList args;
        if (info.entryType == QLatin1String("python3")) {
            QString pyErr;
            program = ProviderHost::resolvePython3Executable(&pyErr);
            if (program.isEmpty()) {
                s->wantOpen = false;
                s->missingPlugin = true;
                s->missingReason = pyErr;
                setState(s, QStringLiteral("missing_plugin"), pyErr);
                if (!isLiveSession(s))
                    return;
                emit q->statusChanged(s->id, false, pyErr);
                if (!isLiveSession(s))
                    return;
                emit q->errorOccurred(s->id, pyErr);
                if (!isLiveSession(s))
                    return;
                emit q->logMessage(s->id + QStringLiteral(": ") + pyErr);
                if (!isLiveSession(s))
                    return;
                emitConfigErrorSamples(s);
                return;
            }
            args << QStringLiteral("-B") << QStringLiteral("-u") << entryPath;
            args.append(info.entryArgs);
        } else {
            program = entryPath;
            args = info.entryArgs;
        }

        auto *proc = new QProcess(q);
        proc->setWorkingDirectory(info.pluginDir);
        proc->setProgram(program);
        proc->setArguments(args);
        if (info.entryType == QLatin1String("python3")) {
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
            env.insert(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
            proc->setProcessEnvironment(env);
        }
        QPointer<QProcess> procGuard(proc);
        s->process = proc;
        const QString id = s->id;

        QObject::connect(proc, &QProcess::started, q, [this, id, proc]() {
            const QScopedValueRollback<int> depthGuard(processSignalDepth, processSignalDepth + 1);
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->process != proc)
                return;
            const std::shared_ptr<Session> sess = it->second;
            const QJsonObject helloParams{
                {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
                {QStringLiteral("connectionId"), sess->id},
                {QStringLiteral("endpoint"), sess->config.endpoint},
                {QStringLiteral("options"), parseOptionsObject(sess->config.optionsJson)},
            };
            if (!sendRpc(sess, QStringLiteral("hello"), helloParams, sess->config.timeoutMs)) {
                handleUnexpectedExit(sess, tr("无法发送插件握手请求"));
            }
        });

        QObject::connect(proc, &QProcess::readyReadStandardOutput, q, [this, id, proc]() {
            const QScopedValueRollback<int> depthGuard(processSignalDepth, processSignalDepth + 1);
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->process != proc)
                return;
            const std::shared_ptr<Session> sess = it->second;
            onStdoutReady(sess);
        });

        QObject::connect(proc, &QProcess::readyReadStandardError, q, [this, id, proc]() {
            const QScopedValueRollback<int> depthGuard(processSignalDepth, processSignalDepth + 1);
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->process != proc)
                return;
            const std::shared_ptr<Session> sess = it->second;
            onStderrReady(sess);
        });

        QObject::connect(proc, &QProcess::errorOccurred, q, [this, id, proc](QProcess::ProcessError procErr) {
            const QScopedValueRollback<int> depthGuard(processSignalDepth, processSignalDepth + 1);
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second->process != proc)
                return;
            const std::shared_ptr<Session> sess = it->second;
            if (sess->stopping)
                return;
            if (procErr == QProcess::FailedToStart) {
                handleUnexpectedExit(sess, tr("无法启动协议插件进程：%1").arg(proc->errorString()));
            }
        });

        QObject::connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), q,
                         [this, id, proc](int exitCode, QProcess::ExitStatus exitStatus) {
                             const QScopedValueRollback<int> depthGuard(processSignalDepth, processSignalDepth + 1);
                             auto it = sessions.find(id);
                             if (it == sessions.end() || it->second->process != proc)
                                 return;
                             const std::shared_ptr<Session> sess = it->second;
                             if (sess->stopping)
                                 return;
                             QString detail = exitStatus == QProcess::CrashExit
                                                  ? tr("协议插件进程崩溃（退出码 %1）").arg(exitCode)
                                                  : tr("协议插件进程意外退出（退出码 %1）").arg(exitCode);
                             const QString stderrText = QString::fromUtf8(sess->stderrRing).trimmed();
                             if (!stderrText.isEmpty()) {
                                 const QString tail = stderrText.right(200);
                                 detail += QStringLiteral(" · ") + tail;
                             }
                             handleUnexpectedExit(sess, detail);
                         });

        const QString connectingMsg = tr("正在启动协议插件 %1…").arg(info.name);
        setState(s, QStringLiteral("connecting"), connectingMsg);
        if (!isLiveSession(s) || !procGuard || s->process != procGuard || !s->wantOpen)
            return;
        emit q->statusChanged(id, false, connectingMsg);
        if (!isLiveSession(s) || !procGuard || s->process != procGuard || !s->wantOpen)
            return;
        emit q->logMessage(id + QStringLiteral(": ") + connectingMsg);
        if (!isLiveSession(s) || !procGuard || s->process != procGuard || !s->wantOpen)
            return;
        procGuard->start(QIODevice::ReadWrite);
    }

    ProviderHost *q = nullptr;
    QElapsedTimer clock;
    std::map<QString, std::shared_ptr<Session>> sessions;
    QList<PointNeed> allNeeds;
    quint64 nextSessionGen = 0;
    int processSignalDepth = 0;
    bool isolated = false;
};

ProviderHost::ProviderHost(QObject *parent) : IPointSession(parent), d(std::make_unique<Impl>(this))
{
    qRegisterMetaType<PointNeed>();
    qRegisterMetaType<PointWriteCommand>();
    qRegisterMetaType<PointSample>();
    qRegisterMetaType<PointReadTelemetry>();
}

ProviderHost::~ProviderHost()
{
    clear();
}

void ProviderHost::configure(const QString &id, const QJsonObject &properties)
{
    if (d->sessions.count(id))
        remove(id);
    QString error;
    const auto cfg = SidecarPlugin::config(properties, &error);
    if (!cfg) {
        emit runtimeStateChanged(id, QStringLiteral("missing_plugin"), error);
        emit statusChanged(id, false, error);
        emit errorOccurred(id, error);
        return;
    }

    auto session = std::make_shared<Impl::Session>();
    session->id = id;
    session->config = *cfg;

    session->pollTimer = new QTimer(this);
    session->pollTimer->setSingleShot(true);
    connect(session->pollTimer, &QTimer::timeout, this, [this, id]() {
        const auto it = d->sessions.find(id);
        if (it != d->sessions.end()) {
            const std::shared_ptr<Impl::Session> sess = it->second;
            d->onPollTick(sess);
        }
    });

    session->reconnectTimer = new QTimer(this);
    session->reconnectTimer->setSingleShot(true);
    connect(session->reconnectTimer, &QTimer::timeout, this, [this, id]() {
        const auto it = d->sessions.find(id);
        if (it != d->sessions.end()) {
            const std::shared_ptr<Impl::Session> sess = it->second;
            d->startPluginProcess(sess);
        }
    });

    session->writePumpTimer = new QTimer(this);
    session->writePumpTimer->setSingleShot(true);
    connect(session->writePumpTimer, &QTimer::timeout, this, [this, id]() {
        const auto it = d->sessions.find(id);
        if (it != d->sessions.end()) {
            const std::shared_ptr<Impl::Session> sess = it->second;
            d->pumpWrites(sess);
        }
    });

    d->sessions.emplace(id, session);

    // Probe plugin availability without spawning any process.
    if (!d->resolveAndValidatePlugin(session, nullptr)) {
        d->setState(session, QStringLiteral("missing_plugin"), session->missingReason);
        if (!d->isLiveSession(session))
            return;
        emit statusChanged(id, false, session->missingReason);
        if (!d->isLiveSession(session))
            return;
        emit errorOccurred(id, session->missingReason);
        if (!d->isLiveSession(session))
            return;
    } else {
        d->setState(session, QStringLiteral("disconnected"), tr("协议插件未连接"));
        if (!d->isLiveSession(session))
            return;
    }

    d->applyNeedsToSession(session);

    if (d->isLiveSession(session) && cfg->autoConnect && !d->isolated && !session->missingPlugin)
        open(id);
}

void ProviderHost::open(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    const std::shared_ptr<Impl::Session> s = it->second;
    if (d->isolated) {
        s->wantOpen = false;
        emit statusChanged(id, false, tr("自检模式已隔离协议插件进程"));
        return;
    }
    // Manual open resets the circuit breaker and backoff state.
    s->circuitOpen = false;
    s->crashTimestampsMs.clear();
    s->backoffStep = 0;
    s->wantOpen = true;
    d->startPluginProcess(s);
}

void ProviderHost::close(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    const std::shared_ptr<Impl::Session> s = it->second;
    s->wantOpen = false;
    const bool wasConnected = s->connected;
    s->connected = false;
    s->handshakeDone = false;
    d->clearPendingRpcs(s, tr("协议插件连接已关闭"));
    d->stopProcess(s);
    if (wasConnected && d->isLiveSession(s))
        d->emitAllDisconnectedSamples(s);
    if (!d->isLiveSession(s))
        return;
    d->setState(s, s->missingPlugin ? QStringLiteral("missing_plugin") : QStringLiteral("disconnected"),
                s->missingPlugin ? s->missingReason : tr("协议插件未连接"));
    if (d->isLiveSession(s))
        emit statusChanged(id, false, s->missingPlugin ? s->missingReason : tr("协议插件未连接"));
}

void ProviderHost::remove(const QString &id)
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return;
    const std::shared_ptr<Impl::Session> s = it->second;
    d->sessions.erase(it);
    s->wantOpen = false;
    s->connected = false;
    s->handshakeDone = false;
    d->clearPendingRpcs(s, tr("协议插件会话已移除"));
    d->stopProcess(s);
    if (s->pollTimer) {
        s->pollTimer->stop();
        s->pollTimer->deleteLater();
    }
    if (s->reconnectTimer) {
        s->reconnectTimer->stop();
        s->reconnectTimer->deleteLater();
    }
    if (s->writePumpTimer) {
        s->writePumpTimer->stop();
        s->writePumpTimer->deleteLater();
    }
}

void ProviderHost::clear()
{
    while (!d->sessions.empty())
        remove(d->sessions.begin()->first);
    d->allNeeds.clear();
}

bool ProviderHost::connected(const QString &id) const
{
    const auto it = d->sessions.find(id);
    return it != d->sessions.end() && it->second->connected;
}

quint64 ProviderHost::sendSession(const QString &id) const
{
    const auto it = d->sessions.find(id);
    return (it != d->sessions.end() && it->second->connected) ? it->second->sessionGen : 0;
}

bool ProviderHost::hasPendingWrites(const QString &id, quint64 session) const
{
    const auto it = d->sessions.find(id);
    if (it == d->sessions.end())
        return false;
    const Impl::Session *s = it->second.get();
    if (!s->connected || s->sessionGen != session)
        return false;
    for (const auto &pw : s->queuedWrites) {
        if (pw.sessionGen == session)
            return true;
    }
    for (auto rpcIt = s->pendingRpcs.constBegin(); rpcIt != s->pendingRpcs.constEnd(); ++rpcIt) {
        if (rpcIt->method == QLatin1String("write") && rpcIt->write.sessionGen == session)
            return true;
    }
    return false;
}

void ProviderHost::setNeeds(const QList<PointNeed> &needs)
{
    d->allNeeds = needs;
    QList<std::shared_ptr<Impl::Session>> snapshot;
    snapshot.reserve(qsizetype(d->sessions.size()));
    for (const auto &entry : d->sessions)
        snapshot.append(entry.second);
    for (const auto &s : snapshot)
        d->applyNeedsToSession(s);
}

bool ProviderHost::write(const PointWriteCommand &command, QString *error)
{
    if (d->isolated) {
        if (error)
            *error = tr("自检模式已隔离协议插件写入");
        return false;
    }
    if (command.extra.value(QStringLiteral("access")).toString() == QLatin1String("R")) {
        if (error)
            *error = tr("协议插件只读点位不支持写入");
        return false;
    }
    const auto it = d->sessions.find(command.targetId);
    if (it == d->sessions.end() || !it->second->connected || !it->second->handshakeDone) {
        if (error)
            *error = tr("协议插件未连接，写入未发送");
        return false;
    }
    const std::shared_ptr<Impl::Session> s = it->second;
    if (s->hasCapabilities && !s->capWrite) {
        if (error)
            *error = tr("该协议插件不支持写入操作");
        return false;
    }
    QVariant parsed;
    if (!SidecarPlugin::parseValueForType(command.value, command.dataType, &parsed, error))
        return false;

    Impl::PendingWrite pw;
    pw.command = command;
    pw.command.value = parsed;
    pw.sessionGen = s->sessionGen;
    s->queuedWrites.enqueue(std::move(pw));
    if (s->writePumpTimer && !s->writePumpTimer->isActive())
        s->writePumpTimer->start(0);
    return true;
}

void ProviderHost::setIsolatedMode(bool isolated)
{
    if (d->isolated == isolated)
        return;
    d->isolated = isolated;
    if (isolated) {
        QStringList ids;
        for (const auto &entry : d->sessions)
            ids.append(entry.first);
        for (const QString &id : ids)
            close(id);
    }
}

QString ProviderHost::runtimeState(const QString &id) const
{
    const auto it = d->sessions.find(id);
    return it != d->sessions.end() ? it->second->state : QStringLiteral("disconnected");
}

} // namespace fhmi
