#include "comm/ads/ads_client.h"
#include "comm/comm_hub.h"
#include "comm/plugin/provider_host.h"
#include "comm/scpi/scpi_client.h"
#include "core/ads_protocol.h"
#include "core/binding.h"
#include "core/command_encoder.h"
#include "core/frame_templates.h"
#include "core/project.h"
#include "core/project_diagnostics.h"
#include "core/project_logic.h"
#include "core/scpi.h"
#include "core/sidecar_plugin.h"
#include "core/test_sequence.h"
#include "designer/automation_rule_editor.h"
#include "designer/project_edits.h"
#include "designer/sidecar_plugin_dialog.h"
#include "designer/test_sequence_page.h"
#include "player/player_window.h"
#include "runtime/access_control.h"
#include "runtime/app_dialog.h"
#include "runtime/audit_store.h"
#include "runtime/automation_engine.h"
#include "runtime/comm_diagnostics.h"
#include "runtime/fault_recorder.h"
#include "runtime/history_store.h"
#include "runtime/project_data.h"
#include "runtime/runtime_context.h"
#include "runtime/runtime_surface.h"
#include "runtime/test_sequencer.h"
#include "runtime/test_sequencer_view.h"
#include "runtime/widgets/basic_widgets.h"
#include "runtime/widgets/timer_widget.h"
#include "studio/preview_page.h"

#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QIODevice>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QScopeGuard>
#include <QtCore/QSet>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtCore/QtEndian>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <QtTest/QtTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTableWidget>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <io.h>
#include <objbase.h>
#endif

using namespace fhmi;

namespace {

QString examplePath(const QString &relative)
{
    return QDir(QStringLiteral(FHMI_EXAMPLES_DIR)).filePath(relative);
}

void appendLe16(QByteArray &buf, quint16 v)
{
    char b[2];
    qToLittleEndian(v, b);
    buf.append(b, 2);
}

void appendLe32(QByteArray &buf, quint32 v)
{
    char b[4];
    qToLittleEndian(v, b);
    buf.append(b, 4);
}

QByteArray packFloat32(float v)
{
    quint32 bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    QByteArray out;
    appendLe32(out, bits);
    return out;
}

QByteArray packInt16(qint16 v)
{
    QByteArray out;
    appendLe16(out, static_cast<quint16>(v));
    return out;
}

QByteArray packAdsString(const QString &text, int stringLen)
{
    QByteArray bytes = text.toUtf8();
    if (bytes.size() > stringLen)
        bytes.truncate(stringLen);
    bytes.resize(stringLen + 1, '\0');
    return bytes;
}

// ---------------------------------------------------------------------------
// In-process Mock Beckhoff ADS/AMS TCP Server
// ---------------------------------------------------------------------------
class MockAdsServer : public QObject
{
    Q_OBJECT

  public:
    explicit MockAdsServer(QObject *parent = nullptr) : QObject(parent)
    {
        connect(&m_server, &QTcpServer::newConnection, this, &MockAdsServer::onNewConnection);
    }
    ~MockAdsServer() override
    {
        m_server.close();
        const auto sockets = m_buffers.keys();
        m_buffers.clear();
        for (QTcpSocket *s : sockets) {
            s->disconnect(this);
            s->abort();
        }
    }

    bool start() { return m_server.listen(QHostAddress::LocalHost, 0); }
    quint16 port() const { return m_server.serverPort(); }
    int acceptedConnections() const { return m_acceptedConnections; }
    int sumUpReadCount() const { return m_sumUpReadCount; }
    int singleReadCount() const { return m_singleReadCount; }
    int resolveHandleCount() const { return m_resolveHandleCount; }
    int releaseHandleCount() const { return m_releaseHandleCount; }
    int writeRequestCount() const { return m_writeRequestCount; }

    void setWriteDelayMs(int ms) { m_writeDelayMs = std::max(0, ms); }
    void setResolveDelayMs(int ms) { m_resolveDelayMs = std::max(0, ms); }
    void setScriptedWriteResults(const QList<quint32> &results) { m_scriptedWriteResults = results; }

    void setSumUpUnsupported(bool unsupported, quint32 errorCode = 0x0702)
    {
        m_sumUpUnsupported = unsupported;
        m_sumUpUnsupportedCode = errorCode;
    }
    void setCompactSumUpErrors(bool compact) { m_compactSumUpErrors = compact; }
    void setTransientBusySymbol(const QString &name, int count) { m_transientBusySymbols.insert(name, count); }
    void setSymbolBytes(const QString &name, const QByteArray &bytes) { m_symbols.insert(name, bytes); }
    QByteArray symbolBytes(const QString &name) const { return m_symbols.value(name); }

    void setDirectBytes(quint32 indexGroup, quint32 offset, const QByteArray &bytes)
    {
        auto &mem = m_directMem[indexGroup];
        for (qsizetype i = 0; i < bytes.size(); ++i)
            mem[offset + quint32(i)] = static_cast<quint8>(bytes.at(i));
    }

    QByteArray directBytes(quint32 indexGroup, quint32 offset, quint32 len) const
    {
        QByteArray out(qsizetype(len), '\0');
        const auto it = m_directMem.constFind(indexGroup);
        if (it == m_directMem.constEnd())
            return out;
        for (quint32 i = 0; i < len; ++i)
            out[qsizetype(i)] = static_cast<char>(it->value(offset + i, 0));
        return out;
    }

    void setDirectBit(quint32 bitGroup, quint32 bitOffset, bool val)
    {
        m_directMem[bitGroup][bitOffset] = val ? 1 : 0;
    }

    bool directBit(quint32 bitGroup, quint32 bitOffset) const
    {
        return m_directMem.value(bitGroup).value(bitOffset, 0) != 0;
    }

    // Simulates TwinCAT online download invalidating all previously issued symbol handles.
    void invalidateHandles()
    {
        m_handleToSymbol.clear();
        m_symbolToHandle.clear();
    }

    // Simulates invalidating a single symbol handle (e.g. partial SumUp error).
    void invalidateSymbolHandle(const QString &sym)
    {
        const quint32 hnd = m_symbolToHandle.take(sym);
        if (hnd != 0)
            m_handleToSymbol.remove(hnd);
    }

  private slots:
    void onNewConnection()
    {
        while (QTcpSocket *sock = m_server.nextPendingConnection()) {
            ++m_acceptedConnections;
            m_buffers.insert(sock, {});
            connect(sock, &QTcpSocket::readyRead, this, [this, sock]() { handleData(sock); });
            connect(sock, &QTcpSocket::disconnected, this, [this, sock]() {
                m_buffers.remove(sock);
                sock->deleteLater();
            });
        }
    }

  private:
    void sendResponse(QTcpSocket *sock, const Ads::AmsHeader &reqHdr, const QByteArray &respData)
    {
        if (!sock || sock->state() != QAbstractSocket::ConnectedState)
            return;
        Ads::AmsHeader resp = reqHdr;
        resp.targetNetId = reqHdr.sourceNetId;
        resp.targetPort = reqHdr.sourcePort;
        resp.sourceNetId = reqHdr.targetNetId;
        resp.sourcePort = reqHdr.targetPort;
        resp.stateFlags = Ads::StateFlagResponse;
        resp.errorCode = 0;
        const QByteArray frame = Ads::encodeAmsTcpFrame(resp, respData);
        sock->write(frame);
        sock->flush();
    }

    quint32 readMemory(quint32 idxGrp, quint32 idxOff, quint32 readLen, QByteArray *out)
    {
        if (idxGrp == Ads::IdxGrpSymValByHnd) {
            const auto it = m_handleToSymbol.constFind(idxOff);
            if (it == m_handleToSymbol.constEnd())
                return 0x070E; // stale handle after PLC online change
            const auto busyIt = m_transientBusySymbols.find(it.value());
            if (busyIt != m_transientBusySymbols.end() && busyIt.value() > 0) {
                busyIt.value() -= 1;
                if (busyIt.value() <= 0)
                    m_transientBusySymbols.erase(busyIt);
                return 0x0708; // ADSERR_DEVICE_BUSY (transient, must NOT evict handle)
            }
            QByteArray raw = m_symbols.value(it.value());
            if (raw.size() < qsizetype(readLen))
                raw.resize(qsizetype(readLen), '\0');
            else if (raw.size() > qsizetype(readLen))
                raw.truncate(qsizetype(readLen));
            *out = raw;
            return 0;
        }
        *out = directBytes(idxGrp, idxOff, readLen);
        return 0;
    }

    quint32 writeMemory(quint32 idxGrp, quint32 idxOff, const QByteArray &data)
    {
        if (idxGrp == Ads::IdxGrpSymValByHnd) {
            const auto it = m_handleToSymbol.constFind(idxOff);
            if (it == m_handleToSymbol.constEnd())
                return 0x070E;
            m_symbols.insert(it.value(), data);
            return 0;
        }
        if (idxGrp == Ads::IdxGrpSymReleaseHnd) {
            ++m_releaseHandleCount;
            if (data.size() >= 4) {
                const quint32 hnd = qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(data.constData()));
                const QString sym = m_handleToSymbol.take(hnd);
                if (!sym.isEmpty())
                    m_symbolToHandle.remove(sym);
            }
            return 0;
        }
        setDirectBytes(idxGrp, idxOff, data);
        return 0;
    }

    void handleData(QTcpSocket *sock)
    {
        if (!sock || !m_buffers.contains(sock))
            return;
        QPointer<QTcpSocket> sockGuard(sock);
        QByteArray buf = m_buffers.take(sock);
        buf.append(sock->readAll());

        auto restoreBuf = qScopeGuard([&]() {
            if (sockGuard && sockGuard->state() == QAbstractSocket::ConnectedState)
                m_buffers.insert(sockGuard.data(), std::move(buf));
        });

        while (!buf.isEmpty()) {
            if (!sockGuard || sockGuard->state() != QAbstractSocket::ConnectedState)
                return;
            Ads::ParsedFrame frame;
            const Ads::FrameStatus st = Ads::inspectAmsTcpFrame(buf, &frame);
            if (st == Ads::FrameStatus::Incomplete)
                break;
            if (st == Ads::FrameStatus::Malformed) {
                buf.clear();
                sockGuard->disconnectFromHost();
                return;
            }
            buf.remove(0, frame.consumedBytes);

            const Ads::AmsHeader &hdr = frame.header;
            const uchar *raw = reinterpret_cast<const uchar *>(frame.data.constData());

            if (hdr.commandId == Ads::CmdReadDeviceInfo) {
                QByteArray resp;
                appendLe32(resp, 0); // adsResult = OK
                resp.append(char(3));
                resp.append(char(1));
                appendLe16(resp, 4024);
                QByteArray name("TwinCAT PLC");
                name.resize(16, '\0');
                resp.append(name);
                sendResponse(sock, hdr, resp);
                continue;
            }

            if (hdr.commandId == Ads::CmdReadState) {
                QByteArray resp;
                appendLe32(resp, 0); // adsResult = OK
                appendLe16(resp, 5); // ADSSTATE_RUN
                appendLe16(resp, 0);
                sendResponse(sock, hdr, resp);
                continue;
            }

            if (hdr.commandId == Ads::CmdRead) {
                if (frame.data.size() < 12)
                    continue;
                ++m_singleReadCount;
                const quint32 idxGrp = qFromLittleEndian<quint32>(raw);
                const quint32 idxOff = qFromLittleEndian<quint32>(raw + 4);
                const quint32 readLen = qFromLittleEndian<quint32>(raw + 8);
                QByteArray payload;
                const quint32 res = readMemory(idxGrp, idxOff, readLen, &payload);
                QByteArray resp;
                appendLe32(resp, res);
                appendLe32(resp, res == 0 ? quint32(payload.size()) : 0u);
                if (res == 0)
                    resp.append(payload);
                sendResponse(sock, hdr, resp);
                continue;
            }

            if (hdr.commandId == Ads::CmdWrite) {
                if (frame.data.size() < 12)
                    continue;
                const quint32 idxGrp = qFromLittleEndian<quint32>(raw);
                const quint32 idxOff = qFromLittleEndian<quint32>(raw + 4);
                const quint32 writeLen = qFromLittleEndian<quint32>(raw + 8);
                const QByteArray payload = frame.data.mid(12, qsizetype(writeLen));
                quint32 res = 0;
                if (idxGrp != Ads::IdxGrpSymReleaseHnd) {
                    ++m_writeRequestCount;
                    if (!m_scriptedWriteResults.isEmpty()) {
                        res = m_scriptedWriteResults.takeFirst();
                        if (res == 0)
                            res = writeMemory(idxGrp, idxOff, payload);
                    } else {
                        res = writeMemory(idxGrp, idxOff, payload);
                    }
                } else {
                    res = writeMemory(idxGrp, idxOff, payload);
                }
                QByteArray resp;
                appendLe32(resp, res);
                if (idxGrp != Ads::IdxGrpSymReleaseHnd && m_writeDelayMs > 0) {
                    const Ads::AmsHeader hdrCopy = hdr;
                    QTimer::singleShot(m_writeDelayMs, this, [this, sockGuard, hdrCopy, resp]() {
                        if (sockGuard)
                            sendResponse(sockGuard.data(), hdrCopy, resp);
                    });
                } else {
                    sendResponse(sock, hdr, resp);
                }
                continue;
            }

            if (hdr.commandId == Ads::CmdReadWrite) {
                if (frame.data.size() < 16)
                    continue;
                const quint32 idxGrp = qFromLittleEndian<quint32>(raw);
                const quint32 idxOff = qFromLittleEndian<quint32>(raw + 4);
                const quint32 readLen = qFromLittleEndian<quint32>(raw + 8);
                const quint32 writeLen = qFromLittleEndian<quint32>(raw + 12);
                const QByteArray writeData = frame.data.mid(16, qsizetype(writeLen));
                Q_UNUSED(readLen);

                if (idxGrp == Ads::IdxGrpSymHndByName) {
                    ++m_resolveHandleCount;
                    QByteArray symBytes = writeData;
                    const qsizetype nul = symBytes.indexOf('\0');
                    if (nul >= 0)
                        symBytes.truncate(nul);
                    const QString symName = QString::fromUtf8(symBytes);
                    if (!m_symbols.contains(symName)) {
                        QByteArray resp;
                        appendLe32(resp, 0x0710); // symbol not found
                        appendLe32(resp, 0);
                        if (m_resolveDelayMs > 0) {
                            const Ads::AmsHeader hdrCopy = hdr;
                            QTimer::singleShot(m_resolveDelayMs, this, [this, sockGuard, hdrCopy, resp]() {
                                if (sockGuard)
                                    sendResponse(sockGuard.data(), hdrCopy, resp);
                            });
                        } else {
                            sendResponse(sock, hdr, resp);
                        }
                        continue;
                    }
                    quint32 hnd = m_symbolToHandle.value(symName, 0);
                    if (hnd == 0) {
                        hnd = m_nextHandle++;
                        m_symbolToHandle.insert(symName, hnd);
                        m_handleToSymbol.insert(hnd, symName);
                    }
                    QByteArray resp;
                    appendLe32(resp, 0);
                    appendLe32(resp, 4);
                    appendLe32(resp, hnd);
                    sendResponse(sock, hdr, resp);
                    continue;
                }

                if (idxGrp == Ads::IdxGrpSumUpRead) {
                    ++m_sumUpReadCount;
                    if (m_sumUpUnsupported) {
                        QByteArray resp;
                        appendLe32(resp, m_sumUpUnsupportedCode); // triggers fallback to CmdRead
                        appendLe32(resp, 0);
                        sendResponse(sock, hdr, resp);
                        continue;
                    }
                    const quint32 itemCount = idxOff;
                    QByteArray resultsHdr;
                    QByteArray dataConcat;
                    const uchar *wraw = reinterpret_cast<const uchar *>(writeData.constData());
                    for (quint32 i = 0; i < itemCount && qsizetype((i + 1) * 12) <= writeData.size(); ++i) {
                        const quint32 g = qFromLittleEndian<quint32>(wraw + i * 12);
                        const quint32 o = qFromLittleEndian<quint32>(wraw + i * 12 + 4);
                        const quint32 l = qFromLittleEndian<quint32>(wraw + i * 12 + 8);
                        QByteArray itemData;
                        const quint32 itemRes = readMemory(g, o, l, &itemData);
                        appendLe32(resultsHdr, itemRes);
                        if (itemRes == 0) {
                            dataConcat.append(itemData);
                        } else if (!m_compactSumUpErrors) {
                            dataConcat.append(QByteArray(qsizetype(l), '\0'));
                        }
                    }
                    const QByteArray combined = resultsHdr + dataConcat;
                    QByteArray resp;
                    appendLe32(resp, 0);
                    appendLe32(resp, quint32(combined.size()));
                    resp.append(combined);
                    sendResponse(sock, hdr, resp);
                    continue;
                }

                QByteArray resp;
                appendLe32(resp, 0x0701);
                appendLe32(resp, 0);
                sendResponse(sock, hdr, resp);
            }
        }
    }

    QHash<QTcpSocket *, QByteArray> m_buffers;
    QHash<QString, QByteArray> m_symbols;
    QHash<quint32, QString> m_handleToSymbol;
    QHash<QString, quint32> m_symbolToHandle;
    QHash<quint32, QHash<quint32, quint8>> m_directMem;
    QHash<QString, int> m_transientBusySymbols;
    quint32 m_nextHandle = 0x1001;
    int m_acceptedConnections = 0;
    int m_sumUpReadCount = 0;
    int m_singleReadCount = 0;
    int m_resolveHandleCount = 0;
    int m_releaseHandleCount = 0;
    int m_writeRequestCount = 0;
    int m_writeDelayMs = 0;
    int m_resolveDelayMs = 0;
    QList<quint32> m_scriptedWriteResults;
    bool m_sumUpUnsupported = false;
    quint32 m_sumUpUnsupportedCode = 0x0702;
    bool m_compactSumUpErrors = false;
    QTcpServer m_server;
};

// ---------------------------------------------------------------------------
// Minimal In-Process Mock SCPI Server (for P2 #2 scaled write verification)
// ---------------------------------------------------------------------------
class MockScpiServer : public QObject
{
    Q_OBJECT

  public:
    explicit MockScpiServer(QObject *parent = nullptr) : QObject(parent)
    {
        connect(&m_server, &QTcpServer::newConnection, this, &MockScpiServer::onNewConnection);
    }
    ~MockScpiServer() override
    {
        m_server.close();
        const auto sockets = m_buffers.keys();
        m_buffers.clear();
        for (QTcpSocket *s : sockets) {
            s->disconnect(this);
            s->abort();
        }
    }

    bool start() { return m_server.listen(QHostAddress::LocalHost, 0); }
    quint16 port() const { return m_server.serverPort(); }
    QStringList receivedCommands() const { return m_receivedCommands; }
    double wireVoltage() const { return m_wireVoltage; }

  private slots:
    void onNewConnection()
    {
        while (QTcpSocket *sock = m_server.nextPendingConnection()) {
            m_buffers.insert(sock, {});
            connect(sock, &QTcpSocket::readyRead, this, [this, sock]() {
                if (!sock || !m_buffers.contains(sock))
                    return;
                QPointer<QTcpSocket> sockGuard(sock);
                QByteArray buf = m_buffers.take(sock);
                buf.append(sock->readAll());
                auto restoreBuf = qScopeGuard([&]() {
                    if (sockGuard && sockGuard->state() == QAbstractSocket::ConnectedState)
                        m_buffers.insert(sockGuard.data(), std::move(buf));
                });
                while (sockGuard && sockGuard->state() == QAbstractSocket::ConnectedState) {
                    const qsizetype nl = buf.indexOf('\n');
                    if (nl < 0)
                        break;
                    const QString line = QString::fromUtf8(buf.left(nl)).trimmed();
                    buf.remove(0, nl + 1);
                    if (line.isEmpty())
                        continue;
                    m_receivedCommands.append(line);
                    if (line == QLatin1String("*IDN?")) {
                        sockGuard->write("MOCK,PSU-500,SN001,1.0\n");
                        sockGuard->flush();
                    } else if (line == QLatin1String("SYST:ERR?")) {
                        sockGuard->write("+0,\"No error\"\n");
                        sockGuard->flush();
                    } else if (line == QLatin1String(":MEAS:VOLT?")) {
                        sockGuard->write(QByteArray::number(m_wireVoltage, 'g', 12) + "\n");
                        sockGuard->flush();
                    } else if (line.startsWith(QLatin1String(":SOUR:VOLT "))) {
                        bool ok = false;
                        const double v = line.mid(11).trimmed().toDouble(&ok);
                        if (ok)
                            m_wireVoltage = v;
                    }
                }
            });
            connect(sock, &QTcpSocket::disconnected, this, [this, sock]() {
                m_buffers.remove(sock);
                sock->deleteLater();
            });
        }
    }

  private:
    QHash<QTcpSocket *, QByteArray> m_buffers;
    QStringList m_receivedCommands;
    double m_wireVoltage = 1.0;
    QTcpServer m_server;
};

class TimerFakeLink : public Link
{
  public:
    using Link::Link;
    QString description() const override { return QStringLiteral("timer-fake"); }
    bool isConnected() const override { return m_connected; }
    bool canSend() const override { return m_connected && m_sendable; }
    void close() override {}
    QList<QByteArray> sent;
    bool rejectWrite = false;

  protected:
    qint64 writeBytes(const QByteArray &bytes) override
    {
        if (rejectWrite)
            return -1;
        sent.append(bytes);
        return bytes.size();
    }

  private:
    bool m_connected = true;
    bool m_sendable = true;
};

} // namespace

class TestV018AdsSequencer : public QObject
{
    Q_OBJECT

  private slots:
    // =========================================================================
    // 1. ADS Address Parsing, NetId, Codec, Scaling, Framing & Disambiguation
    // =========================================================================
    void adsAddressAndCodecValidation()
    {
        // NetId parsing
        Ads::NetId nid{};
        QString err;
        QVERIFY(Ads::parseNetId(u"192.168.1.10.1.1", &nid, &err));
        QCOMPARE(Ads::formatNetId(nid), QStringLiteral("192.168.1.10.1.1"));
        QCOMPARE(nid[0], quint8(192));
        QCOMPARE(nid[3], quint8(10));
        QCOMPARE(nid[5], quint8(1));

        QVERIFY(!Ads::parseNetId(u"1.2.3.4", &nid, &err));
        QVERIFY(!Ads::parseNetId(u"256.0.0.1.1.1", &nid, &err));
        QVERIFY(!Ads::parseNetId(u"a.b.c.d.e.f", &nid, &err));
        QVERIFY(!Ads::parseNetId(u"", &nid, &err));

        const Ads::NetId derived = Ads::deriveNetIdFromIpv4(QStringLiteral("10.20.30.40"));
        QCOMPARE(Ads::formatNetId(derived), QStringLiteral("10.20.30.40.1.1"));

        // Address parsing: symbolic
        Ads::Address addr;
        QVERIFY(Ads::parseAddress(u"MAIN.fSpeed", &addr, &err));
        QVERIFY(addr.isSymbolic);
        QCOMPARE(addr.symbolName, QStringLiteral("MAIN.fSpeed"));

        QVERIFY(Ads::parseAddress(u"GVL.aAxis[0].nPos", &addr, &err));
        QVERIFY(addr.isSymbolic);
        QCOMPARE(addr.symbolName, QStringLiteral("GVL.aAxis[0].nPos"));

        QVERIFY(Ads::parseAddress(u".bGlobalRun", &addr, &err));
        QVERIFY(addr.isSymbolic);
        QCOMPARE(addr.symbolName, QStringLiteral(".bGlobalRun"));

        // Direct hex/dec & bit suffix
        QVERIFY(Ads::parseAddress(u"0x4020:0x0010", &addr, &err));
        QVERIFY(!addr.isSymbolic);
        QCOMPARE(addr.indexGroup, quint32(0x4020));
        QCOMPARE(addr.indexOffset, quint32(0x0010));
        QVERIFY(!addr.isBit);
        QCOMPARE(addr.bitIndex, -1);

        QVERIFY(Ads::parseAddress(u"0x4020:16.3", &addr, &err));
        QVERIFY(!addr.isSymbolic);
        QCOMPARE(addr.indexGroup, quint32(0x4020));
        QCOMPARE(addr.indexOffset, quint32(16));
        QVERIFY(addr.isBit);
        QCOMPARE(addr.bitIndex, 3);

        // IEC shorthands (Beckhoff TwinCAT 3 spec: %MBn -> n, %MWn -> n*2, %MDn -> n*4)
        QVERIFY(Ads::parseAddress(u"%MB100", &addr, &err));
        QCOMPARE(addr.indexGroup, Ads::IdxGrpPlcMemory);
        QCOMPARE(addr.indexOffset, quint32(100));
        QVERIFY(!addr.isBit);
        QCOMPARE(addr.canonical, QStringLiteral("%MB100"));

        QVERIFY(Ads::parseAddress(u"%MW100", &addr, &err));
        QCOMPARE(addr.indexGroup, Ads::IdxGrpPlcMemory);
        QCOMPARE(addr.indexOffset, quint32(200));
        QCOMPARE(addr.canonical, QStringLiteral("%MW100"));

        QVERIFY(Ads::parseAddress(u"%MW10", &addr, &err));
        QCOMPARE(addr.indexGroup, Ads::IdxGrpPlcMemory);
        QCOMPARE(addr.indexOffset, quint32(20));
        QCOMPARE(addr.canonical, QStringLiteral("%MW10"));

        QVERIFY(Ads::parseAddress(u"%MD10", &addr, &err));
        QCOMPARE(addr.indexGroup, Ads::IdxGrpPlcMemory);
        QCOMPARE(addr.indexOffset, quint32(40));
        QCOMPARE(addr.canonical, QStringLiteral("%MD10"));

        QVERIFY(Ads::parseAddress(u"%MD100", &addr, &err));
        QCOMPARE(addr.indexGroup, Ads::IdxGrpPlcMemory);
        QCOMPARE(addr.indexOffset, quint32(400));
        QCOMPARE(addr.canonical, QStringLiteral("%MD100"));

        QVERIFY(Ads::parseAddress(u"%MX10.3", &addr, &err));
        QCOMPARE(addr.indexGroup, Ads::IdxGrpPlcMemoryBit);
        QCOMPARE(addr.indexOffset, quint32(10 * 8 + 3));
        QVERIFY(addr.isBit);
        QCOMPARE(addr.canonical, QStringLiteral("%MX10.3"));

        QVERIFY(Ads::parseAddress(u"%IB0", &addr, &err));
        QCOMPARE(addr.indexGroup, Ads::IdxGrpInput);
        QCOMPARE(addr.indexOffset, quint32(0));

        QVERIFY(Ads::parseAddress(u"%IX2.5", &addr, &err));
        QCOMPARE(addr.indexGroup, Ads::IdxGrpInputBit);
        QCOMPARE(addr.indexOffset, quint32(2 * 8 + 5));
        QVERIFY(addr.isBit);

        QVERIFY(Ads::parseAddress(u"%QW4", &addr, &err));
        QCOMPARE(addr.indexGroup, Ads::IdxGrpOutput);
        QCOMPARE(addr.indexOffset, quint32(8));

        QVERIFY(Ads::parseAddress(u"%QX1.7", &addr, &err));
        QCOMPARE(addr.indexGroup, Ads::IdxGrpOutputBit);
        QCOMPARE(addr.indexOffset, quint32(1 * 8 + 7));
        QVERIFY(addr.isBit);

        // Reject invalid addresses
        QVERIFY(!Ads::parseAddress(u"", &addr, &err));
        QVERIFY(!Ads::parseAddress(u"MAIN.fSpeed\nBAD", &addr, &err));
        QVERIFY(!Ads::parseAddress(u"0x4020:16.8", &addr, &err));
        QVERIFY(!Ads::parseAddress(u"%MX10.8", &addr, &err));

        // Codec & scaling round-trip across types
        const auto checkRoundTrip = [&](const QString &dtype, const QVariant &val, double scale = 1.0,
                                        double offset = 0.0, int strLen = 32) {
            Ads::Point pt;
            QVERIFY(Ads::parseAddress(u"MAIN.v", &pt.address));
            pt.dataType = dtype;
            pt.scale = scale;
            pt.offset = offset;
            pt.stringLen = strLen;

            QByteArray wire;
            QString e;
            QVERIFY2(Ads::encodeValue(pt, val, &wire, &e), qPrintable(e));
            QCOMPARE(quint32(wire.size()), pt.wireByteSize());

            QVariant decoded;
            QVERIFY2(Ads::decodeBytes(pt, wire, &decoded, &e), qPrintable(e));
            if (dtype == QLatin1String("bool"))
                QCOMPARE(decoded.toBool(), val.toBool());
            else if (dtype == QLatin1String("string"))
                QCOMPARE(decoded.toString(), val.toString());
            else if (dtype == QLatin1String("float32"))
                QVERIFY(std::abs(decoded.toDouble() - val.toDouble()) < 1e-4);
            else
                QVERIFY(std::abs(decoded.toDouble() - val.toDouble()) < 1e-9);
        };

        checkRoundTrip(QStringLiteral("bool"), true);
        checkRoundTrip(QStringLiteral("int16"), -12345);
        checkRoundTrip(QStringLiteral("uint32"), 3000000000u);
        checkRoundTrip(QStringLiteral("int64"), qlonglong(-900000000000LL));
        checkRoundTrip(QStringLiteral("float32"), 123.456);
        checkRoundTrip(QStringLiteral("float64"), -98765.432109);
        checkRoundTrip(QStringLiteral("string"), QStringLiteral("TwinCAT-OK"), 1.0, 0.0, 24);

        // Forward & inverse scale/offset: scale = 0.1, offset = -40.0 -> raw 650 <-> eng 25.0
        {
            Ads::Point scaledPt;
            QVERIFY(Ads::parseAddress(u"MAIN.nTempRaw", &scaledPt.address));
            scaledPt.dataType = QStringLiteral("int16");
            scaledPt.scale = 0.1;
            scaledPt.offset = -40.0;

            QVariant decoded;
            QVERIFY(Ads::decodeBytes(scaledPt, packInt16(650), &decoded, &err));
            QVERIFY(std::abs(decoded.toDouble() - 25.0) < 1e-9);

            QByteArray wire;
            QVERIFY(Ads::encodeValue(scaledPt, 25.0, &wire, &err));
            QCOMPARE(wire.size(), 2);
            const qint16 rawOut = qFromLittleEndian<qint16>(reinterpret_cast<const uchar *>(wire.constData()));
            QCOMPARE(rawOut, qint16(650));
        }

        // Frame inspection rejects reserved != 0, length < 32, and length > MaxFramePayloadBytes
        {
            Ads::ParsedFrame parsed;
            QByteArray badReserved(38, '\0');
            badReserved[0] = 1; // reserved != 0
            qToLittleEndian<quint32>(32, badReserved.data() + 2);
            QCOMPARE(Ads::inspectAmsTcpFrame(badReserved, &parsed, &err), Ads::FrameStatus::Malformed);

            QByteArray tooShort(38, '\0');
            qToLittleEndian<quint32>(16, tooShort.data() + 2); // length < 32
            QCOMPARE(Ads::inspectAmsTcpFrame(tooShort, &parsed, &err), Ads::FrameStatus::Malformed);

            QByteArray tooHuge(38, '\0');
            qToLittleEndian<quint32>(quint32(Ads::MaxFramePayloadBytes + 1), tooHuge.data() + 2);
            QCOMPARE(Ads::inspectAmsTcpFrame(tooHuge, &parsed, &err), Ads::FrameStatus::Malformed);
        }

        // Point::sampleAddress disambiguates same symbol with different dataType or scale
        {
            Ads::Point p1;
            QVERIFY(Ads::parseAddress(u"MAIN.raw", &p1.address));
            p1.dataType = QStringLiteral("int16");
            p1.scale = 1.0;

            Ads::Point p2 = p1;
            p2.dataType = QStringLiteral("uint16");

            Ads::Point p3 = p1;
            p3.scale = 0.1;

            QVERIFY(p1.sampleAddress() != p2.sampleAddress());
            QVERIFY(p1.sampleAddress() != p3.sampleAddress());
            QVERIFY(p2.sampleAddress() != p3.sampleAddress());
        }
    }

    // =========================================================================
    // 2. Live AdsClient End-to-End Against MockAdsServer
    // =========================================================================
    void adsClientEndToEndWithMockServer()
    {
        MockAdsServer plc;
        QVERIFY(plc.start());

        // Populate symbolic memory
        plc.setSymbolBytes(QStringLiteral("MAIN.fSpeed"), packFloat32(42.5f));
        plc.setSymbolBytes(QStringLiteral("MAIN.bClamp"), QByteArray(1, '\x01'));
        plc.setSymbolBytes(QStringLiteral("MAIN.sLabel"), packAdsString(QStringLiteral("UNIT-A1"), 32));
        plc.setSymbolBytes(QStringLiteral("MAIN.nTempScaled"), packInt16(650)); // 650 * 0.1 - 40.0 = 25.0

        // Populate direct PLC memory: %MW10 (0x4020:20, word stride *2), %MX2.3 (0x4021:19), 0x4020:30 (byte 0xA5 -> bit 4 = 0)
        plc.setDirectBytes(Ads::IdxGrpPlcMemory, 20, packInt16(777));
        plc.setDirectBit(Ads::IdxGrpPlcMemoryBit, 2 * 8 + 3, true);
        plc.setDirectBytes(Ads::IdxGrpPlcMemory, 30, QByteArray(1, char(0xA5)));

        const auto makeProject = [&](quint16 tcpPort) {
            Project project;
            project.appName = QStringLiteral("ADS E2E Test");
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("adsCard")},
                    {QStringLiteral("type"), QStringLiteral("AdsConfigCard")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                             {QStringLiteral("w"), 400}, {QStringLiteral("h"), 200}}},
                    {QStringLiteral("properties"),
                     QJsonObject{
                         {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                         {QStringLiteral("port"), int(tcpPort)},
                         {QStringLiteral("targetNetId"), QStringLiteral("127.0.0.1.1.1")},
                         {QStringLiteral("amsPort"), 851},
                         {QStringLiteral("sourceNetId"), QStringLiteral("auto")},
                         {QStringLiteral("periodMs"), 60},
                         {QStringLiteral("timeoutMs"), 1500},
                         {QStringLiteral("autoConnect"), false},
                         {QStringLiteral("autoReconnect"), false},
                     }},
                },
            };

            const auto adsPt = [](const QString &name, const QString &address, const QString &dtype,
                                  double scale = 1.0, double offset = 0.0, int strLen = 32,
                                  const QString &access = QStringLiteral("RW")) {
                return QJsonObject{
                    {QStringLiteral("name"), name},
                    {QStringLiteral("binding"),
                     QJsonObject{
                         {QStringLiteral("parseMode"), ParseMode::Ads},
                         {QStringLiteral("sourceCardId"), QStringLiteral("adsCard")},
                         {QStringLiteral("ads"),
                          QJsonObject{
                              {QStringLiteral("address"), address},
                              {QStringLiteral("dataType"), dtype},
                              {QStringLiteral("stringLen"), strLen},
                              {QStringLiteral("scale"), scale},
                              {QStringLiteral("offset"), offset},
                              {QStringLiteral("periodMs"), 60},
                              {QStringLiteral("access"), access},
                          }},
                     }},
                };
            };

            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{
                     adsPt(QStringLiteral("pt_speed"), QStringLiteral("MAIN.fSpeed"), QStringLiteral("float32")),
                     adsPt(QStringLiteral("pt_clamp"), QStringLiteral("MAIN.bClamp"), QStringLiteral("bool")),
                     adsPt(QStringLiteral("pt_label"), QStringLiteral("MAIN.sLabel"), QStringLiteral("string"), 1.0,
                           0.0, 32),
                     adsPt(QStringLiteral("pt_temp"), QStringLiteral("MAIN.nTempScaled"), QStringLiteral("int16"), 0.1,
                           -40.0),
                     adsPt(QStringLiteral("pt_mw10"), QStringLiteral("%MW10"), QStringLiteral("int16")),
                     adsPt(QStringLiteral("pt_mx23"), QStringLiteral("%MX2.3"), QStringLiteral("bool")),
                     adsPt(QStringLiteral("pt_bit4"), QStringLiteral("0x4020:30.4"), QStringLiteral("bool")),
                 }},
            };
            return project;
        };

        // --- Part A: Full live SumUp read, scaled write, byte-bit RMW, handle invalidation recovery ---
        {
            RuntimeSurface surface;
            surface.build(makeProject(plc.port()));
            RuntimeContext *ctx = surface.context();
            ctx->setActive(true);
            AdsClient *ads = ctx->adsClient();
            ProjectData *pd = ctx->projectData();
            QVERIFY(ads && pd);

            ads->open(QStringLiteral("adsCard"));

            // 1. Device info & state summary populated
            QTRY_VERIFY_WITH_TIMEOUT(
                ads->deviceSummary(QStringLiteral("adsCard")).contains(QStringLiteral("TwinCAT PLC")) &&
                    ads->deviceSummary(QStringLiteral("adsCard")).contains(QStringLiteral("RUN")),
                3000);

            // 2. SumUp batch read (0xF080) populates all symbolic + direct points
            QElapsedTimer waitTimer;
            waitTimer.start();
            while (waitTimer.elapsed() < 3000) {
                if (pd->sample(QStringLiteral("pt_speed")).quality == DataQuality::Current &&
                    pd->sample(QStringLiteral("pt_clamp")).quality == DataQuality::Current &&
                    pd->sample(QStringLiteral("pt_label")).quality == DataQuality::Current &&
                    pd->sample(QStringLiteral("pt_temp")).quality == DataQuality::Current &&
                    pd->sample(QStringLiteral("pt_mw10")).quality == DataQuality::Current &&
                    pd->sample(QStringLiteral("pt_mx23")).quality == DataQuality::Current &&
                    pd->sample(QStringLiteral("pt_bit4")).quality == DataQuality::Current) {
                    break;
                }
                QTest::qWait(30);
            }
            for (const QString &name : {QStringLiteral("pt_speed"), QStringLiteral("pt_clamp"),
                                        QStringLiteral("pt_label"), QStringLiteral("pt_temp"),
                                        QStringLiteral("pt_mw10"), QStringLiteral("pt_mx23"),
                                        QStringLiteral("pt_bit4")}) {
                const auto smp = pd->sample(name);
                QVERIFY2(smp.quality == DataQuality::Current,
                         qPrintable(QStringLiteral("Point %1 quality=%2 detail=%3 sumUp=%4 single=%5 resolves=%6")
                                        .arg(name)
                                        .arg(int(smp.quality))
                                        .arg(smp.detail)
                                        .arg(plc.sumUpReadCount())
                                        .arg(plc.singleReadCount())
                                        .arg(plc.resolveHandleCount())));
            }

            QVERIFY(plc.sumUpReadCount() >= 1);
            QVERIFY(std::abs(pd->sample(QStringLiteral("pt_speed")).value.toDouble() - 42.5) < 1e-3);
            QCOMPARE(pd->sample(QStringLiteral("pt_clamp")).value.toBool(), true);
            QCOMPARE(pd->sample(QStringLiteral("pt_label")).value.toString(), QStringLiteral("UNIT-A1"));
            QVERIFY(std::abs(pd->sample(QStringLiteral("pt_temp")).value.toDouble() - 25.0) < 1e-6);
            QCOMPARE(pd->sample(QStringLiteral("pt_mw10")).value.toInt(), 777);
            QCOMPARE(pd->sample(QStringLiteral("pt_mx23")).value.toBool(), true);
            QCOMPARE(pd->sample(QStringLiteral("pt_bit4")).value.toBool(), false);
            bool foundAdsDiag = false;
            for (const auto &m : ctx->commDiagnostics()->snapshot()) {
                if (m.connectionId == QLatin1String("adsCard") && m.totalRequests >= 1)
                    foundAdsDiag = true;
            }
            QVERIFY(foundAdsDiag);

            // 3. Scaled symbolic write: write eng 35.0 -> raw (35 - (-40)) / 0.1 = 750
            QString writeErr;
            QVERIFY2(ctx->writeDataPoint(QStringLiteral("pt_temp"), 35.0, &writeErr), qPrintable(writeErr));
            QTRY_VERIFY_WITH_TIMEOUT(std::abs(pd->sample(QStringLiteral("pt_temp")).value.toDouble() - 35.0) < 1e-6,
                                     2000);
            const QByteArray writtenTemp = plc.symbolBytes(QStringLiteral("MAIN.nTempScaled"));
            QCOMPARE(writtenTemp.size(), 2);
            QCOMPARE(qFromLittleEndian<qint16>(reinterpret_cast<const uchar *>(writtenTemp.constData())), qint16(750));

            // 4. Direct byte-bit RMW write (0x4020:30.4): initial byte 0xA5 -> set bit 4 -> 0xB5 preserving sibling bits!
            QVERIFY2(ctx->writeDataPoint(QStringLiteral("pt_bit4"), true, &writeErr), qPrintable(writeErr));
            QTRY_COMPARE_WITH_TIMEOUT(pd->sample(QStringLiteral("pt_bit4")).value.toBool(), true, 2000);
            QCOMPARE(quint8(plc.directBytes(Ads::IdxGrpPlcMemory, 30, 1).at(0)), quint8(0xB5));

            QVERIFY2(ctx->writeDataPoint(QStringLiteral("pt_bit4"), false, &writeErr), qPrintable(writeErr));
            QTRY_COMPARE_WITH_TIMEOUT(pd->sample(QStringLiteral("pt_bit4")).value.toBool(), false, 2000);
            QCOMPARE(quint8(plc.directBytes(Ads::IdxGrpPlcMemory, 30, 1).at(0)), quint8(0xA5));

            // 5. TwinCAT compact partial-error SumUp layout: invalidate ONLY MAIN.fSpeed handle -> omits failed item's
            //    data bytes while valid sibling items (%MW10 updated to 888) STILL decode, AND stale handle re-resolves!
            {
                plc.setCompactSumUpErrors(true);
                const int resolvesBeforeCompact = plc.resolveHandleCount();
                plc.invalidateSymbolHandle(QStringLiteral("MAIN.fSpeed"));
                plc.setSymbolBytes(QStringLiteral("MAIN.fSpeed"), packFloat32(77.5f));
                plc.setDirectBytes(Ads::IdxGrpPlcMemory, 20, packInt16(888));
                QTRY_VERIFY_WITH_TIMEOUT(
                    pd->sample(QStringLiteral("pt_mw10")).value.toInt() == 888 &&
                        plc.resolveHandleCount() == resolvesBeforeCompact + 1 &&
                        pd->sample(QStringLiteral("pt_speed")).quality == DataQuality::Current &&
                        std::abs(pd->sample(QStringLiteral("pt_speed")).value.toDouble() - 77.5) < 1e-3,
                    3000);
                plc.setCompactSumUpErrors(false);
            }

            // 6. Transient 0x0708 (DEVICE_BUSY) must NOT evict cached symbol handles!
            {
                const int resolvesBeforeBusy = plc.resolveHandleCount();
                plc.setTransientBusySymbol(QStringLiteral("MAIN.fSpeed"), 1);
                plc.setSymbolBytes(QStringLiteral("MAIN.fSpeed"), packFloat32(88.25f));
                QTRY_VERIFY_WITH_TIMEOUT(
                    pd->sample(QStringLiteral("pt_speed")).quality == DataQuality::Current &&
                        std::abs(pd->sample(QStringLiteral("pt_speed")).value.toDouble() - 88.25) < 1e-3,
                    3000);
                QCOMPARE(plc.resolveHandleCount(), resolvesBeforeBusy);
            }

            // 7. Simulate full PLC online download invalidating all handles -> auto re-resolve & recover Current quality!
            const int resolvesBefore = plc.resolveHandleCount();
            plc.invalidateHandles();
            plc.setSymbolBytes(QStringLiteral("MAIN.fSpeed"), packFloat32(99.25f));
            QTRY_VERIFY_WITH_TIMEOUT(plc.resolveHandleCount() > resolvesBefore &&
                                         pd->sample(QStringLiteral("pt_speed")).quality == DataQuality::Current &&
                                         std::abs(pd->sample(QStringLiteral("pt_speed")).value.toDouble() - 99.25) <
                                             1e-3,
                                     3000);

            ads->close(QStringLiteral("adsCard"));
            surface.clear();
        }

        // --- Part B: sumUpUnsupported (0x0702 INVALIDGRP) fallback to individual CmdRead (0x0002) ---
        {
            plc.setSumUpUnsupported(true, 0x0702);
            const int singleBefore = plc.singleReadCount();
            RuntimeSurface surface;
            surface.build(makeProject(plc.port()));
            RuntimeContext *ctx = surface.context();
            ctx->setActive(true);
            ctx->adsClient()->open(QStringLiteral("adsCard"));

            QTRY_VERIFY_WITH_TIMEOUT(plc.singleReadCount() > singleBefore &&
                                         ctx->projectData()->sample(QStringLiteral("pt_speed")).quality ==
                                             DataQuality::Current &&
                                         ctx->projectData()->sample(QStringLiteral("pt_mw10")).quality ==
                                             DataQuality::Current,
                                     3000);
            QVERIFY(std::abs(ctx->projectData()->sample(QStringLiteral("pt_speed")).value.toDouble() - 99.25) < 1e-3);
            ctx->adsClient()->close(QStringLiteral("adsCard"));
            surface.clear();
            plc.setSumUpUnsupported(false);
        }

        // --- Part C: SelfCheck mode zero-socket isolation ---
        {
            const int connectionsBefore = plc.acceptedConnections();
            RuntimeSurface surface;
            surface.context()->setRuntimeMode(RuntimeContext::RuntimeMode::SelfCheck);
            surface.build(makeProject(plc.port()));
            surface.context()->setActive(true);
            surface.context()->adsClient()->open(QStringLiteral("adsCard"));
            QString err;
            QVERIFY(!surface.context()->writeDataPoint(QStringLiteral("pt_speed"), 10.0, &err));
            QTest::qWait(150);
            QCOMPARE(plc.acceptedConnections(), connectionsBefore);
            QVERIFY(!surface.context()->adsClient()->connected(QStringLiteral("adsCard")));
            surface.clear();
        }
    }

    // =========================================================================
    // 3. L2 EtherCAT CoE Reference Sidecar Plugin Round-Trip
    // =========================================================================
    void ethercatSidecarPluginRoundTrip()
    {
        const QString pluginDir = examplePath(QStringLiteral("plugins/demo.ethercat.slave.fhmiplugin"));
        SidecarPluginInfo info;
        QString err;
        QVERIFY2(SidecarPluginRegistry::validatePluginDir(pluginDir, QStringLiteral("explicit"), &info, &err),
                 qPrintable(err));
        QCOMPARE(info.pluginId, QStringLiteral("demo.ethercat.slave"));
        QVERIFY(info.points.size() >= 8);

        QTemporaryDir userDir;
        QVERIFY(userDir.isValid());
        auto &reg = SidecarPluginRegistry::instance();
        auto guard = qScopeGuard([&]() {
            reg.clearDynamicPluginsForTest();
            reg.clearUserPluginDirForTest();
        });
        reg.setUserPluginDirForTest(userDir.path());
        QVERIFY2(reg.loadPluginDir(pluginDir, QStringLiteral("explicit"), &err), qPrintable(err));

        Project project;
        project.appName = QStringLiteral("EtherCAT CoE Plugin Test");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("ecatCard")},
                {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 380}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"),
                 QJsonObject{
                     {QStringLiteral("pluginId"), QStringLiteral("demo.ethercat.slave")},
                     {QStringLiteral("endpoint"), QStringLiteral("ecat://eth0/slave0")},
                     {QStringLiteral("periodMs"), 80},
                     {QStringLiteral("timeoutMs"), 2500},
                     {QStringLiteral("autoConnect"), false},
                     {QStringLiteral("autoReconnect"), false},
                 }},
            },
        };

        const auto plugPt = [](const QString &name, const QString &addr, const QString &dtype,
                               const QString &access = QStringLiteral("R")) {
            return QJsonObject{
                {QStringLiteral("name"), name},
                {QStringLiteral("binding"),
                 QJsonObject{
                     {QStringLiteral("parseMode"), ParseMode::Plugin},
                     {QStringLiteral("sourceCardId"), QStringLiteral("ecatCard")},
                     {QStringLiteral("plugin"),
                      QJsonObject{
                          {QStringLiteral("address"), addr},
                          {QStringLiteral("dataType"), dtype},
                          {QStringLiteral("periodMs"), 80},
                          {QStringLiteral("access"), access},
                      }},
                 }},
            };
        };

        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{
                 plugPt(QStringLiteral("al_state"), QStringLiteral("ecat.al_state"), QStringLiteral("int64"),
                        QStringLiteral("RW")),
                 plugPt(QStringLiteral("wkc"), QStringLiteral("ecat.wkc"), QStringLiteral("int64")),
                 plugPt(QStringLiteral("di_ready"), QStringLiteral("pdo.di_ready"), QStringLiteral("bool")),
                 plugPt(QStringLiteral("target_pos"), QStringLiteral("sdo.0x607A.0"), QStringLiteral("float64"),
                        QStringLiteral("RW")),
                 plugPt(QStringLiteral("actual_pos"), QStringLiteral("sdo.0x6064.0"), QStringLiteral("float64")),
                 plugPt(QStringLiteral("torque"), QStringLiteral("sdo.0x6077.0"), QStringLiteral("float64")),
             }},
        };

        RuntimeSurface surface;
        surface.build(project);
        RuntimeContext *ctx = surface.context();
        ctx->setActive(true);
        ctx->providerHost()->open(QStringLiteral("ecatCard"));

        ProjectData *pd = ctx->projectData();
        QTRY_VERIFY_WITH_TIMEOUT(
            pd->sample(QStringLiteral("al_state")).quality == DataQuality::Current &&
                pd->sample(QStringLiteral("wkc")).quality == DataQuality::Current &&
                pd->sample(QStringLiteral("di_ready")).quality == DataQuality::Current,
            5000);

        QCOMPARE(pd->sample(QStringLiteral("al_state")).value.toInt(), 8);
        QCOMPARE(pd->sample(QStringLiteral("wkc")).value.toInt(), 3);
        QCOMPARE(pd->sample(QStringLiteral("di_ready")).value.toBool(), true);

        QString writeErr;
        QVERIFY2(ctx->writeDataPoint(QStringLiteral("target_pos"), 120.0, &writeErr), qPrintable(writeErr));

        QTRY_VERIFY_WITH_TIMEOUT(
            pd->sample(QStringLiteral("actual_pos")).quality == DataQuality::Current &&
                std::abs(pd->sample(QStringLiteral("actual_pos")).value.toDouble() - 120.0) <= 5.0 &&
                pd->sample(QStringLiteral("torque")).quality == DataQuality::Current &&
                pd->sample(QStringLiteral("torque")).value.toDouble() > 0.0,
            6000);

        ctx->providerHost()->close(QStringLiteral("ecatCard"));
        surface.clear();
    }

    // =========================================================================
    // 4. TestSequencer: All 6 Step Kinds, Reports, XSS/CSV/Path Hardening,
    //    Fail + FaultRecorder + Cleanup, and Abort Mid-Delay + Cleanup
    // =========================================================================
    void testSequencerPassFailAbortCleanupAndReports()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString reportDir = tempDir.filePath(QStringLiteral("reports"));
        const QString faultDir = tempDir.filePath(QStringLiteral("faults"));
        const QString auditDbPath = tempDir.filePath(QStringLiteral("audit.sqlite"));

        auto makeStep = [](const QString &id, const QString &name, TestStepKind kind) {
            TestStepDef s;
            s.id = id;
            s.name = name;
            s.kind = kind;
            s.enabled = true;
            return s;
        };

        // Sequence covering all 6 TestStepKind types + 2 cleanup steps
        TestSequenceDef seq;
        seq.id = QStringLiteral("seq_full");
        seq.name = QStringLiteral("EOL Servo Check");
        seq.requireSerialNumber = true;
        seq.serialPattern.clear();
        seq.stopOnFirstFail = true;
        seq.triggerFaultRecorderOnFail = true;
        seq.autoExportReport = true;

        TestStepDef s1 = makeStep(QStringLiteral("s1"), QStringLiteral("Enable Drive"), TestStepKind::WritePoint);
        s1.pointName = QStringLiteral("drive_en");
        s1.targetValue = QStringLiteral("true");
        s1.verifyReadback = true;
        s1.timeoutMs = 1500;

        TestStepDef s2 = makeStep(QStringLiteral("s2"), QStringLiteral("Wait Ready"), TestStepKind::WaitCondition);
        s2.expression = QStringLiteral("T[\"drive_en\"] == 1");
        s2.timeoutMs = 1500;

        TestStepDef s3 = makeStep(QStringLiteral("s3"), QStringLiteral("Check Voltage"), TestStepKind::CheckRange);
        s3.pointName = QStringLiteral("meas_volt");
        s3.hasMinLimit = true;
        s3.minLimit = 22.0;
        s3.hasMaxLimit = true;
        s3.maxLimit = 26.0;
        s3.settleMs = 20;

        TestStepDef s4 = makeStep(QStringLiteral("s4"), QStringLiteral("Hold Delay"), TestStepKind::Delay);
        s4.durationMs = 40;

        TestStepDef s5 = makeStep(QStringLiteral("s5"), QStringLiteral("Vision Capture"), TestStepKind::CaptureVision);
        s5.visionWidgetId = QStringLiteral("cam1");
        s5.requireLiveFrame = false;

        TestStepDef s6 = makeStep(QStringLiteral("s6"), QStringLiteral("Check Power Expr"), TestStepKind::CheckExpression);
        s6.expression = QStringLiteral("T[\"meas_volt\"] * 2.0 >= 44.0");

        seq.steps = {s1, s2, s3, s4, s5, s6};

        TestStepDef c1 = makeStep(QStringLiteral("c1"), QStringLiteral("Reset Setpoint"), TestStepKind::WritePoint);
        c1.pointName = QStringLiteral("setpoint");
        c1.targetValue = QStringLiteral("0");
        c1.verifyReadback = false;

        TestStepDef c2 = makeStep(QStringLiteral("c2"), QStringLiteral("Disable Drive"), TestStepKind::WritePoint);
        c2.pointName = QStringLiteral("drive_en");
        c2.targetValue = QStringLiteral("false");
        c2.verifyReadback = false;

        seq.cleanupSteps = {c1, c2};

        // Second sequence with strict serialPattern for regex rejection test
        TestSequenceDef strictSeq = seq;
        strictSeq.id = QStringLiteral("seq_regex");
        strictSeq.name = QStringLiteral("Regex SN Check");
        strictSeq.serialPattern = QStringLiteral("^SN-[0-9]{4}$");

        // Third sequence with a long Delay step for abort() mid-delay test
        TestSequenceDef abortSeq = seq;
        abortSeq.id = QStringLiteral("seq_abort");
        abortSeq.name = QStringLiteral("Abort Cleanup Check");
        TestStepDef longDelay = makeStep(QStringLiteral("d_long"), QStringLiteral("Long Hold"), TestStepKind::Delay);
        longDelay.durationMs = 10000;
        abortSeq.steps = {s1, longDelay};
        abortSeq.cleanupSteps = {c1, c2};

        Project project;
        project.appName = QStringLiteral("Sequencer E2E");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("cam1")},
                {QStringLiteral("type"), QStringLiteral("VisionView")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 320}, {QStringLiteral("h"), 220}}},
                {QStringLiteral("properties"),
                 QJsonObject{
                     {QStringLiteral("title"), QStringLiteral("EOL Camera")},
                     {QStringLiteral("sourceUrl"), QStringLiteral("sim://inspection")},
                     {QStringLiteral("autoConnect"), true},
                 }},
            },
        };
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{
                 QJsonObject{{QStringLiteral("name"), QStringLiteral("drive_en")},
                             {QStringLiteral("kind"), QStringLiteral("parameter")},
                             {QStringLiteral("valueType"), QStringLiteral("bool")},
                             {QStringLiteral("initialValue"), false}},
                 QJsonObject{{QStringLiteral("name"), QStringLiteral("setpoint")},
                             {QStringLiteral("kind"), QStringLiteral("parameter")},
                             {QStringLiteral("valueType"), QStringLiteral("number")},
                             {QStringLiteral("initialValue"), 100.0}},
                 QJsonObject{{QStringLiteral("name"), QStringLiteral("meas_volt")},
                             {QStringLiteral("kind"), QStringLiteral("parameter")},
                             {QStringLiteral("valueType"), QStringLiteral("number")},
                             {QStringLiteral("initialValue"), 24.0},
                             {QStringLiteral("unit"), QStringLiteral("V")}},
             }},
        };
        setTestSequencesInLogic(project.logic, {seq, strictSeq, abortSeq});

        RuntimeSurface surface;
        surface.build(project);
        RuntimeContext *ctx = surface.context();
        ctx->setActive(true);
        ctx->auditStore()->configureProject(project.appName, QStringLiteral("seq-test"), auditDbPath);

        TestSequencer *sequencer = ctx->testSequencer();
        QVERIFY(sequencer);
        sequencer->setReportOutputDirForTest(reportDir);

        // Give VisionView sim://inspection a moment to render its first frame
        QTest::qWait(250);

        // --- Regex SN rejection check ---
        {
            QString startErr;
            QVERIFY(!sequencer->start(QStringLiteral("seq_regex"), QStringLiteral("BAD_SN"), QStringLiteral("op"),
                                      &startErr));
            QVERIFY(!startErr.isEmpty());
        }

        // --- Case A: Full PASS + Hostile SN (XSS + CSV injection + path traversal) + Audit ---
        {
            QSignalSpy finishedSpy(sequencer, &TestSequencer::runFinished);
            const QString hostileSn = QStringLiteral("=CMD|'/C calc'!A0_<script>alert(1)</script>/../evil");
            QString startErr;
            QVERIFY2(sequencer->start(QStringLiteral("seq_full"), hostileSn, QStringLiteral("tester"), &startErr),
                     qPrintable(startErr));

            QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 1, 5000);
            const auto report = sequencer->currentReport();
            QCOMPARE(report.verdict, TestSequencer::Verdict::Pass);
            QCOMPARE(report.mainResults.size(), 6);
            QCOMPARE(report.cleanupResults.size(), 2);
            for (const auto &r : report.mainResults)
                QCOMPARE(r.status, TestSequencer::StepStatus::Pass);
            for (const auto &r : report.cleanupResults)
                QCOMPARE(r.status, TestSequencer::StepStatus::Pass);
            QCOMPARE(ctx->projectData()->sample(QStringLiteral("setpoint")).value.toDouble(), 0.0);
            QCOMPARE(ctx->projectData()->sample(QStringLiteral("drive_en")).value.toBool(), false);

            // Verify exported files stay strictly inside reportDir (zero path traversal)
            QVERIFY(!report.htmlReportPath.isEmpty());
            QVERIFY(!report.jsonReportPath.isEmpty());
            QVERIFY(!report.csvLogPath.isEmpty());
            const QString canonRoot = QFileInfo(reportDir).canonicalFilePath();
            QVERIFY(QFileInfo(report.htmlReportPath).canonicalFilePath().startsWith(canonRoot));
            QVERIFY(QFileInfo(report.jsonReportPath).canonicalFilePath().startsWith(canonRoot));
            QVERIFY(QFileInfo(report.csvLogPath).canonicalFilePath().startsWith(canonRoot));

            // HTML embeds PNG data URI and escapes <script>
            QFile hf(report.htmlReportPath);
            QVERIFY(hf.open(QIODevice::ReadOnly));
            const QString html = QString::fromUtf8(hf.readAll());
            QVERIFY(html.contains(QStringLiteral("data:image/png;base64,")));
            QVERIFY(html.contains(QStringLiteral("&lt;script&gt;alert(1)&lt;/script&gt;")));
            QVERIFY(!html.contains(QStringLiteral("<script>")));

            // JSON is valid and records Pass
            QFile jf(report.jsonReportPath);
            QVERIFY(jf.open(QIODevice::ReadOnly));
            const QJsonDocument jdoc = QJsonDocument::fromJson(jf.readAll());
            QVERIFY(jdoc.isObject());
            QCOMPARE(jdoc.object().value(QStringLiteral("verdict")).toString(), QStringLiteral("PASS"));

            // CSV escapes leading '=' formula injection safely
            QFile cf(report.csvLogPath);
            QVERIFY(cf.open(QIODevice::ReadOnly));
            const QString csv = QString::fromUtf8(cf.readAll());
            QVERIFY(csv.contains(QStringLiteral("'=CMD")));

            // AuditStore contains test_sequence.start and test_sequence.finish
            ctx->auditStore()->flush();
            const auto logs = AuditStore::queryLogs(auditDbPath);
            bool sawStart = false;
            bool sawFinish = false;
            for (const auto &entry : logs) {
                if (entry.actionKind == QLatin1String("test_sequence.start"))
                    sawStart = true;
                if (entry.actionKind == QLatin1String("test_sequence.finish"))
                    sawFinish = true;
            }
            QVERIFY(sawStart);
            QVERIFY(sawFinish);
        }

        // --- Case B: Step FAIL + FaultRecorder Trigger + Guaranteed Cleanup ---
        {
            FaultRecorder *fr = ctx->faultRecorder();
            QVERIFY(fr);
            FaultRecorder::Config fcfg = fr->config();
            fcfg.outputDir = faultDir;
            fcfg.preTriggerSec = 2;
            fcfg.postTriggerSec = 1;
            fcfg.sampleIntervalMs = 50;
            fr->setConfig(fcfg);
            QString armErr;
            QVERIFY2(fr->setArmed(true, &armErr), qPrintable(armErr));
            fr->sampleNow();

            // Set setpoint high and voltage out of [22, 26] range so CheckRange fails
            QVERIFY(ctx->writeDataPoint(QStringLiteral("setpoint"), 88.0));
            QVERIFY(ctx->writeDataPoint(QStringLiteral("meas_volt"), 99.0));

            QSignalSpy finishedSpy(sequencer, &TestSequencer::runFinished);
            QString startErr;
            QVERIFY2(sequencer->start(QStringLiteral("seq_full"), QStringLiteral("SN-FAIL-01"), QStringLiteral("op"),
                                      &startErr),
                     qPrintable(startErr));

            QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 1, 5000);
            const auto report = sequencer->currentReport();
            QCOMPARE(report.verdict, TestSequencer::Verdict::Fail);
            QCOMPARE(report.mainResults.at(2).status, TestSequencer::StepStatus::Fail);
            QCOMPARE(report.mainResults.at(3).status, TestSequencer::StepStatus::Skipped);
            QCOMPARE(report.mainResults.at(4).status, TestSequencer::StepStatus::Skipped);
            QCOMPARE(report.mainResults.at(5).status, TestSequencer::StepStatus::Skipped);

            // Cleanup MUST still have run and reset outputs
            QCOMPARE(report.cleanupResults.at(0).status, TestSequencer::StepStatus::Pass);
            QCOMPARE(report.cleanupResults.at(1).status, TestSequencer::StepStatus::Pass);
            QCOMPARE(ctx->projectData()->sample(QStringLiteral("setpoint")).value.toDouble(), 0.0);
            QCOMPARE(ctx->projectData()->sample(QStringLiteral("drive_en")).value.toBool(), false);

            // FaultRecorder was triggered and persists record
            QVERIFY(report.faultTriggered);
            if (fr->isCapturingPost()) {
                QString finErr;
                QVERIFY2(fr->finalizeActiveCapture(&finErr), qPrintable(finErr));
            }
            fr->flush();
            const auto faults = HistoryStore::listFaultRecords(fr->effectiveSqlitePath());
            QVERIFY(faults.size() >= 1);
            fr->stop();
        }

        // --- Case C: Operator abort() Mid-Delay Still Executes Safety Cleanup ---
        {
            QVERIFY(ctx->writeDataPoint(QStringLiteral("setpoint"), 77.0));
            QSignalSpy finishedSpy(sequencer, &TestSequencer::runFinished);
            QString startErr;
            QVERIFY2(sequencer->start(QStringLiteral("seq_abort"), QStringLiteral("SN-ABORT-01"), QStringLiteral("op"),
                                      &startErr),
                     qPrintable(startErr));

            // Wait until step 1 (Long Hold Delay) is Running
            QTRY_VERIFY_WITH_TIMEOUT(
                sequencer->currentReport().mainResults.size() >= 2 &&
                    sequencer->currentReport().mainResults.at(1).status == TestSequencer::StepStatus::Running,
                2000);

            sequencer->abort(QStringLiteral("operator_estop"));

            QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 1, 3000);
            const auto report = sequencer->currentReport();
            QCOMPARE(report.verdict, TestSequencer::Verdict::Aborted);
            QCOMPARE(report.cleanupResults.size(), 2);
            QCOMPARE(report.cleanupResults.at(0).status, TestSequencer::StepStatus::Pass);
            QCOMPARE(report.cleanupResults.at(1).status, TestSequencer::StepStatus::Pass);
            QCOMPARE(ctx->projectData()->sample(QStringLiteral("setpoint")).value.toDouble(), 0.0);
            QCOMPARE(ctx->projectData()->sample(QStringLiteral("drive_en")).value.toBool(), false);
        }

        surface.clear();
    }

    // =========================================================================
    // 5. Designer TestSequencePage, Rename Propagation, Preview & Player Entry
    // =========================================================================
    void designerTestSequencePageAndRenamePropagation()
    {
        Project project;
        project.appName = QStringLiteral("Designer Seq Test");
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{
                 QJsonObject{{QStringLiteral("name"), QStringLiteral("old_pt")},
                             {QStringLiteral("kind"), QStringLiteral("parameter")},
                             {QStringLiteral("valueType"), QStringLiteral("number")},
                             {QStringLiteral("initialValue"), 10.0}},
             }},
        };

        TestSequenceDef seq;
        seq.id = QStringLiteral("seq1");
        seq.name = QStringLiteral("Motor Burn-In");
        TestStepDef st1;
        st1.id = QStringLiteral("st1");
        st1.name = QStringLiteral("Write Speed");
        st1.kind = TestStepKind::WritePoint;
        st1.pointName = QStringLiteral("old_pt");
        st1.targetValue = QStringLiteral("50");
        TestStepDef st2;
        st2.id = QStringLiteral("st2");
        st2.name = QStringLiteral("Check Expr");
        st2.kind = TestStepKind::CheckExpression;
        st2.expression = QStringLiteral("T[\"old_pt\"] >= 40.0");
        seq.steps = {st1, st2};
        setTestSequencesInLogic(project.logic, {seq});

        // Rename propagation: pointName AND expression T["old_pt"] -> T["new_pt"]
        renameDataPoint(&project, QStringLiteral("old_pt"), QStringLiteral("new_pt"));
        const QList<TestSequenceDef> afterRename = testSequencesFromLogic(project.logic);
        QCOMPARE(afterRename.size(), 1);
        QCOMPARE(afterRename.at(0).steps.at(0).pointName, QStringLiteral("new_pt"));
        QVERIFY(afterRename.at(0).steps.at(1).expression.contains(QStringLiteral("T[\"new_pt\"]")));
        QVERIFY(!afterRename.at(0).steps.at(1).expression.contains(QStringLiteral("old_pt")));

        // Designer TestSequencePage renders sequences and steps
        ProjectEdits edits;
        edits.read = [&]() { return project; };
        edits.apply = [&](const std::function<void(Project &)> &fn, const QString &) { fn(project); };
        TestSequencePage page(edits);
        page.refresh(project, collectProjectIssues(project));

        auto *seqList = page.findChild<QListWidget *>();
        auto *stepTable = page.findChild<QTableWidget *>();
        QVERIFY(seqList && stepTable);
        QCOMPARE(seqList->count(), 1);
        QVERIFY(seqList->item(0)->text().contains(QStringLiteral("Motor Burn-In")));
        QCOMPARE(stepTable->rowCount(), 2);

        // PreviewPage shows openTestSequencer when running with testSequences, hides when empty
        PreviewPage preview;
        preview.setProject(project);
        auto *previewBtn = preview.findChild<QPushButton *>(QStringLiteral("openTestSequencer"));
        QVERIFY(previewBtn);
        // Find the Start Preview button (first QPushButton in PreviewPage's top bar)
        QPushButton *runBtn = nullptr;
        for (QPushButton *btn : preview.findChildren<QPushButton *>()) {
            if (btn->objectName().isEmpty() && !btn->text().isEmpty()) {
                runBtn = btn;
                break;
            }
        }
        QVERIFY(runBtn);
        runBtn->click();
        QVERIFY(preview.isRunning());
        QVERIFY(!previewBtn->isHidden());

        runBtn->click(); // stop preview
        QVERIFY(!preview.isRunning());
        QVERIFY(previewBtn->isHidden());

        Project emptySeqProject = project;
        setTestSequencesInLogic(emptySeqProject.logic, {});
        preview.setProject(emptySeqProject);
        runBtn->click();
        QVERIFY(preview.isRunning());
        QVERIFY(previewBtn->isHidden());
        runBtn->click();

        // PlayerWindow exposes playerTestSequencerButton when testSequences non-empty, omits when empty
        {
            PlayerWindow pwWithSeq(project, nullptr, false, false, false, RuntimeContext::RuntimeMode::SelfCheck);
            QVERIFY(pwWithSeq.findChild<QPushButton *>(QStringLiteral("playerTestSequencerButton")) != nullptr);
        }
        {
            PlayerWindow pwWithoutSeq(emptySeqProject, nullptr, false, false, false,
                                      RuntimeContext::RuntimeMode::SelfCheck);
            QVERIFY(pwWithoutSeq.findChild<QPushButton *>(QStringLiteral("playerTestSequencerButton")) == nullptr);
        }
    }

    // =========================================================================
    // 6. Flagship ATE EOL Workstation Demo Validation
    // =========================================================================
    void flagshipAteEolWorkstationDemo()
    {
        const QString demoPath = examplePath(QStringLiteral("ate-eol-workstation-demo.uidp"));
        QVERIFY2(QFileInfo::exists(demoPath), qPrintable(demoPath));

        QString err;
        Project demo;
        QVERIFY2(Project::load(demoPath, &demo, &err), qPrintable(err));

        QCOMPARE(Project::formatVersion(demo.widgets, demo.logic, demo.frameTemplates, demo.enumTables,
                                        demo.runtimePolicy),
                 QStringLiteral("1.6"));
        const QStringList features = Project::requiredFeatures(demo.widgets, demo.logic, demo.runtimePolicy);
        QVERIFY(features.contains(QStringLiteral("comm.beckhoffAds.v1")));
        QVERIFY(features.contains(QStringLiteral("comm.scpi.v1")));
        QVERIFY(features.contains(QStringLiteral("comm.sidecarPlugin.v1")));
        QVERIFY(features.contains(QStringLiteral("runtime.testSequencer.v1")));
        QVERIFY(features.contains(QStringLiteral("widget.visionView.v1")));

        // Verify 100% of display/chart/control widgets reference declared logic.points
        const QStringList pointNames = dataPointNames(demo.logic);
        const QSet<QString> declaredPoints(pointNames.cbegin(), pointNames.cend());
        QVERIFY(!declaredPoints.isEmpty());

        int checkedWidgetBindings = 0;
        for (const QJsonValue &wv : demo.widgets) {
            const QJsonObject w = wv.toObject();
            const QJsonObject binding = w.value(QStringLiteral("binding")).toObject();
            if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::DataPoint) {
                const QString key = binding.value(QStringLiteral("key")).toString();
                QVERIFY2(declaredPoints.contains(key),
                         qPrintable(QStringLiteral("Widget %1 references undeclared point %2")
                                        .arg(w.value(QStringLiteral("id")).toString(), key)));
                ++checkedWidgetBindings;
            }
            const QJsonObject props = w.value(QStringLiteral("properties")).toObject();
            for (const QString &writeKey : {AdsWritePoint, ScpiWritePoint, PluginWritePoint}) {
                const QString wp = props.value(writeKey).toString();
                if (!wp.isEmpty()) {
                    QVERIFY2(declaredPoints.contains(wp),
                             qPrintable(QStringLiteral("Widget %1 writes undeclared point %2")
                                            .arg(w.value(QStringLiteral("id")).toString(), wp)));
                    ++checkedWidgetBindings;
                }
            }
            if (w.value(QStringLiteral("type")).toString() == QLatin1String("RealtimeChart")) {
                for (int i = 0; i < 8; ++i) {
                    const QString modeKey = QStringLiteral("_curve_%1_parseMode").arg(i);
                    const QString keyProp = QStringLiteral("_curve_%1_key").arg(i);
                    if (props.value(modeKey).toString() == ParseMode::DataPoint) {
                        const QString k = props.value(keyProp).toString();
                        QVERIFY2(declaredPoints.contains(k),
                                 qPrintable(QStringLiteral("Chart curve %1 references undeclared point %2")
                                                .arg(i)
                                                .arg(k)));
                        ++checkedWidgetBindings;
                    }
                }
            }
        }
        QVERIFY(checkedWidgetBindings >= 6);

        QVERIFY2(testSequencesProblem(demo.logic).isEmpty(), qPrintable(testSequencesProblem(demo.logic)));
        const QStringList widgetIssues = testSequenceWidgetIssues(demo.logic, demo.widgets);
        QVERIFY2(widgetIssues.isEmpty(), qPrintable(widgetIssues.join(QStringLiteral("; "))));
        const auto allIssues = collectProjectIssues(demo);
        QVERIFY2(allIssues.isEmpty(),
                 qPrintable(allIssues.isEmpty() ? QString() : allIssues.first().message));
    }

    // =========================================================================
    // 7. PR #88 Minor P2 Regressions
    // =========================================================================
    void pr88MinorP2Regressions()
    {
        // --- P2 #1 (5091239254): ToggleSwitch with commandMode=Plugin and default pluginCommand ---
        for (const QString &dtype : {QStringLiteral("float64"), QStringLiteral("int64"), QStringLiteral("bool")}) {
            Project project;
            project.appName = QStringLiteral("Plugin Switch Regression");
            const QJsonObject switchProps{
                {QStringLiteral("label"), QStringLiteral("Relay")},
                {QStringLiteral("commandMode"), ParseMode::Plugin},
                {QStringLiteral("commandTargetId"), QStringLiteral("plugCard")},
                {QStringLiteral("pluginCommand"),
                 QJsonObject{
                     {QStringLiteral("address"), QStringLiteral("pdo.do_clamp")},
                     {QStringLiteral("dataType"), dtype},
                     {QStringLiteral("access"), QStringLiteral("RW")},
                 }},
            };
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("plugCard")},
                    {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                             {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                    {QStringLiteral("properties"),
                     QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("demo.ethercat.slave")}}},
                },
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("sw1")},
                    {QStringLiteral("type"), QStringLiteral("ToggleSwitch")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 220},
                                                             {QStringLiteral("w"), 160}, {QStringLiteral("h"), 36}}},
                    {QStringLiteral("properties"), switchProps},
                },
            };

            const auto inspection = inspectProject(project);
            QVERIFY2(inspection.issues.isEmpty(),
                     qPrintable(inspection.issues.isEmpty() ? QString() : inspection.issues.first().message));

            const CommandResult onCmd = CommandEncoder::switchFromProperties(switchProps, true);
            QVERIFY2(onCmd.command.has_value(), qPrintable(onCmd.error));
            const CommandResult offCmd = CommandEncoder::switchFromProperties(switchProps, false);
            QVERIFY2(offCmd.command.has_value(), qPrintable(offCmd.error));

            if (dtype == QLatin1String("bool")) {
                QCOMPARE(onCmd.command->pointWrite.value.toBool(), true);
                QCOMPARE(offCmd.command->pointWrite.value.toBool(), false);
            } else {
                QCOMPARE(onCmd.command->pointWrite.value.toDouble(), 1.0);
                QCOMPARE(offCmd.command->pointWrite.value.toDouble(), 0.0);
            }
        }

        // --- P2 #2 (5091239263): RW SCPI point with scale=1000.0, offset=-100.0 inverse scaling ---
        {
            // Unit check through CommandEncoder::scpiFromProperties: eng 4900 -> wire (4900 - (-100)) / 1000 = 5
            const QJsonObject scpiCmdProps{
                {QStringLiteral("commandMode"), ParseMode::Scpi},
                {QStringLiteral("commandTargetId"), QStringLiteral("psuCard")},
                {QStringLiteral("scpiCommand"),
                 QJsonObject{
                     {QStringLiteral("command"), QStringLiteral(":MEAS:VOLT?")},
                     {QStringLiteral("writeTemplate"), QStringLiteral(":SOUR:VOLT {value}")},
                     {QStringLiteral("dataType"), QStringLiteral("float64")},
                     {QStringLiteral("scale"), 1000.0},
                     {QStringLiteral("offset"), -100.0},
                     {QStringLiteral("access"), QStringLiteral("RW")},
                 }},
            };
            const CommandResult encoded = CommandEncoder::scpiFromProperties(scpiCmdProps, QStringLiteral("4900"));
            QVERIFY2(encoded.command.has_value(), qPrintable(encoded.error));
            QCOMPARE(encoded.command->pointWrite.extra.value(QStringLiteral("formattedCommand")).toString(),
                     QStringLiteral(":SOUR:VOLT 5"));

            // Live end-to-end check with MockScpiServer: both RuntimeContext::writeDataPoint AND direct ScpiClient::write
            MockScpiServer scpiSrv;
            QVERIFY(scpiSrv.start());

            Project project;
            project.appName = QStringLiteral("SCPI Inverse Scale Test");
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("psuCard")},
                    {QStringLiteral("type"), QStringLiteral("ScpiConfigCard")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                             {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                    {QStringLiteral("properties"),
                     QJsonObject{
                         {QStringLiteral("transport"), QStringLiteral("TCP Raw")},
                         {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                         {QStringLiteral("port"), int(scpiSrv.port())},
                         {QStringLiteral("terminator"), QStringLiteral("LF (\\n)")},
                         {QStringLiteral("queryIdnOnConnect"), false},
                         {QStringLiteral("checkSystErr"), true},
                         {QStringLiteral("periodMs"), 60},
                         {QStringLiteral("timeoutMs"), 1500},
                         {QStringLiteral("autoConnect"), false},
                         {QStringLiteral("autoReconnect"), false},
                     }},
                },
            };
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{
                     QJsonObject{
                         {QStringLiteral("name"), QStringLiteral("volt_mv")},
                         {QStringLiteral("binding"),
                          QJsonObject{
                              {QStringLiteral("parseMode"), ParseMode::Scpi},
                              {QStringLiteral("sourceCardId"), QStringLiteral("psuCard")},
                              {QStringLiteral("scpi"),
                               QJsonObject{
                                   {QStringLiteral("command"), QStringLiteral(":MEAS:VOLT?")},
                                   {QStringLiteral("writeTemplate"), QStringLiteral(":SOUR:VOLT {value}")},
                                   {QStringLiteral("dataType"), QStringLiteral("float64")},
                                   {QStringLiteral("scale"), 1000.0},
                                   {QStringLiteral("offset"), -100.0},
                                   {QStringLiteral("periodMs"), 60},
                                   {QStringLiteral("access"), QStringLiteral("RW")},
                               }},
                          }},
                     },
                 }},
            };

            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setActive(true);
            ctx->scpiClient()->open(QStringLiteral("psuCard"));
            QTRY_VERIFY_WITH_TIMEOUT(ctx->scpiClient()->connected(QStringLiteral("psuCard")), 2000);

            // 1) RuntimeContext::writeDataPoint -> 4900.0 -> wire 5 -> reads back 4900.0
            QString err;
            QVERIFY2(ctx->writeDataPoint(QStringLiteral("volt_mv"), 4900.0, &err), qPrintable(err));
            QTRY_VERIFY_WITH_TIMEOUT(
                std::abs(scpiSrv.wireVoltage() - 5.0) < 1e-6 &&
                    ctx->projectData()->sample(QStringLiteral("volt_mv")).quality == DataQuality::Current &&
                    std::abs(ctx->projectData()->sample(QStringLiteral("volt_mv")).value.toDouble() - 4900.0) < 1e-3,
                3000);
            QVERIFY(scpiSrv.receivedCommands().contains(QStringLiteral(":SOUR:VOLT 5")));

            // 2) Direct ScpiClient::write without pre-formattedCommand -> eng 6900.0 -> wire 7 -> reads back 6900.0
            PointWriteCommand directCmd;
            directCmd.protocolId = QStringLiteral("scpi");
            directCmd.targetId = QStringLiteral("psuCard");
            directCmd.address = QStringLiteral(":MEAS:VOLT?");
            directCmd.dataType = QStringLiteral("float64");
            directCmd.value = 6900.0;
            directCmd.extra = QJsonObject{
                {QStringLiteral("command"), QStringLiteral(":MEAS:VOLT?")},
                {QStringLiteral("writeTemplate"), QStringLiteral(":SOUR:VOLT {value}")},
                {QStringLiteral("dataType"), QStringLiteral("float64")},
                {QStringLiteral("scale"), 1000.0},
                {QStringLiteral("offset"), -100.0},
                {QStringLiteral("access"), QStringLiteral("RW")},
            };
            QVERIFY2(ctx->scpiClient()->write(directCmd, &err), qPrintable(err));
            QTRY_VERIFY_WITH_TIMEOUT(
                std::abs(scpiSrv.wireVoltage() - 7.0) < 1e-6 &&
                    std::abs(ctx->projectData()->sample(QStringLiteral("volt_mv")).value.toDouble() - 6900.0) < 1e-3,
                3000);
            QVERIFY(scpiSrv.receivedCommands().contains(QStringLiteral(":SOUR:VOLT 7")));

            // 3) Direct ScpiClient::write with empty extra["dataType"] and null scale/offset succeeds
            PointWriteCommand nullScaleCmd;
            nullScaleCmd.protocolId = QStringLiteral("scpi");
            nullScaleCmd.targetId = QStringLiteral("psuCard");
            nullScaleCmd.address = QStringLiteral(":MEAS:VOLT?");
            nullScaleCmd.dataType = QStringLiteral("float64");
            nullScaleCmd.value = 3.5;
            nullScaleCmd.extra = QJsonObject{
                {QStringLiteral("command"), QStringLiteral(":MEAS:VOLT?")},
                {QStringLiteral("writeTemplate"), QStringLiteral(":SOUR:VOLT {value}")},
                {QStringLiteral("dataType"), QString()},
                {QStringLiteral("scale"), QJsonValue::Null},
                {QStringLiteral("offset"), QJsonValue::Null},
                {QStringLiteral("access"), QStringLiteral("RW")},
            };
            QVERIFY2(ctx->scpiClient()->write(nullScaleCmd, &err), qPrintable(err));
            QTRY_VERIFY_WITH_TIMEOUT(std::abs(scpiSrv.wireVoltage() - 3.5) < 1e-6, 3000);
            QVERIFY(scpiSrv.receivedCommands().contains(QStringLiteral(":SOUR:VOLT 3.5")));

            // 4) Scpi::invertNumericWriteScaling handles csv_index
            {
                Scpi::Point csvPt;
                csvPt.command = QStringLiteral(":MEAS:ALL?");
                csvPt.writeTemplate = QStringLiteral(":SOUR:VOLT {value}");
                csvPt.dataType = QStringLiteral("csv_index");
                csvPt.fieldIndex = 1;
                csvPt.scale = 1000.0;
                csvPt.offset = -100.0;
                csvPt.access = QStringLiteral("RW");
                QVariant wireVal;
                QString invErr;
                QVERIFY2(Scpi::invertNumericWriteScaling(csvPt, 4900.0, &wireVal, &invErr), qPrintable(invErr));
                QVERIFY(std::abs(wireVal.toDouble() - 5.0) < 1e-9);
            }

            ctx->scpiClient()->close(QStringLiteral("psuCard"));
            surface.clear();
        }
    }

    // =========================================================================
    // 8. Stage 4 Three-Party Review Fix Regressions
    // =========================================================================
    void reviewFixRegressions()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString auditDbPath = tempDir.filePath(QStringLiteral("rbac_audit.sqlite"));

        // --- Regression #1: TestSequencer Observer RBAC denial & Operator actorSource == "TestSequencer" ---
        {
            RuntimePolicy policy;
            policy.accessControl.enabled = true;
            policy.accessControl.defaultRole = AccessRole::Observer;
            policy.accessControl.rolePins.insert(AccessRole::Operator, hashPin(QStringLiteral("1234"), 10000));

            TestSequenceDef seq;
            seq.id = QStringLiteral("seq_rbac");
            seq.name = QStringLiteral("RBAC Gate Seq");
            seq.requireSerialNumber = false;
            seq.autoExportReport = false;
            TestStepDef st;
            st.id = QStringLiteral("st_wr");
            st.name = QStringLiteral("Write Param");
            st.kind = TestStepKind::WritePoint;
            st.pointName = QStringLiteral("p_out");
            st.targetValue = QStringLiteral("42");
            st.verifyReadback = true;
            seq.steps = {st};

            // Also include a sequence with 0 enabled main steps for Regression #3
            TestSequenceDef disabledSeq = seq;
            disabledSeq.id = QStringLiteral("seq_none_enabled");
            disabledSeq.name = QStringLiteral("All Disabled");
            disabledSeq.steps[0].enabled = false;

            // And a sequence with expectedText="1" CheckRange for Regression #2
            TestSequenceDef textCheckSeq;
            textCheckSeq.id = QStringLiteral("seq_expected_text");
            textCheckSeq.name = QStringLiteral("Expected Text Strict");
            textCheckSeq.requireSerialNumber = false;
            textCheckSeq.autoExportReport = false;
            TestStepDef chk;
            chk.id = QStringLiteral("chk_one");
            chk.name = QStringLiteral("Expect Literal 1");
            chk.kind = TestStepKind::CheckRange;
            chk.pointName = QStringLiteral("p_mode");
            chk.hasMinLimit = false;
            chk.hasMaxLimit = false;
            chk.expectedText = QStringLiteral("1");
            textCheckSeq.steps = {chk};

            Project project;
            project.appName = QStringLiteral("RBAC & Review Regressions");
            project.runtimePolicy = policy.toJson();
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("p_out")},
                                 {QStringLiteral("kind"), QStringLiteral("parameter")},
                                 {QStringLiteral("valueType"), QStringLiteral("number")},
                                 {QStringLiteral("initialValue"), 0.0}},
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("p_mode")},
                                 {QStringLiteral("kind"), QStringLiteral("parameter")},
                                 {QStringLiteral("valueType"), QStringLiteral("number")},
                                 {QStringLiteral("initialValue"), 2.0}},
                 }},
            };

            // Regression #3 (schema validation): 0 enabled main steps rejected by testSequencesProblem()
            {
                QJsonObject badLogic = project.logic;
                setTestSequencesInLogic(badLogic, {disabledSeq});
                const QString prob = testSequencesProblem(badLogic);
                QVERIFY2(!prob.isEmpty(), "Expected testSequencesProblem to reject 0 enabled main steps");
            }

            setTestSequencesInLogic(project.logic, {seq, disabledSeq, textCheckSeq});

            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setActive(true);
            ctx->auditStore()->configureProject(project.appName, QStringLiteral("rbac-test"), auditDbPath);
            TestSequencer *sequencer = ctx->testSequencer();
            QVERIFY(sequencer);

            // Observer must be denied
            QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Observer);
            QString startErr;
            QVERIFY(!sequencer->start(QStringLiteral("seq_rbac"), QStringLiteral("SN-OBS"), {}, &startErr));
            QVERIFY(!startErr.isEmpty());

            ctx->auditStore()->flush();
            auto logs = AuditStore::queryLogs(auditDbPath);
            bool sawDenied = false;
            for (const auto &entry : logs) {
                if (entry.actionKind == QLatin1String("test_sequence.start") &&
                    entry.outcome == WriteOutcome::Denied) {
                    sawDenied = true;
                }
            }
            QVERIFY(sawDenied);

            // Login as Operator -> start() succeeds and logs actorSource == "TestSequencer"
            QString loginErr;
            QVERIFY2(ctx->accessController()->login(AccessRole::Operator, QStringLiteral("1234"), &loginErr),
                     qPrintable(loginErr));
            QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Operator);

            // Regression #3 (runtime): 0 enabled main steps rejected cleanly by start()
            QString disabledErr;
            QVERIFY(!sequencer->start(QStringLiteral("seq_none_enabled"), {}, {}, &disabledErr));
            QVERIFY(!disabledErr.isEmpty());

            // Run valid RBAC sequence as Operator
            {
                QSignalSpy doneSpy(sequencer, &TestSequencer::runFinished);
                QVERIFY2(sequencer->start(QStringLiteral("seq_rbac"), QStringLiteral("SN-OP"), {}, &startErr),
                         qPrintable(startErr));
                QTRY_COMPARE_WITH_TIMEOUT(doneSpy.count(), 1, 3000);
                QCOMPARE(sequencer->currentReport().verdict, TestSequencer::Verdict::Pass);
                QCOMPARE(ctx->projectData()->sample(QStringLiteral("p_out")).value.toDouble(), 42.0);

                ctx->auditStore()->flush();
                const auto opLogs = AuditStore::queryLogs(auditDbPath);
                bool sawSequencerActor = false;
                for (const auto &entry : opLogs) {
                    if (entry.actorSource == QLatin1String("TestSequencer") &&
                        entry.actionKind == QLatin1String("test_sequence.start") &&
                        entry.outcome == WriteOutcome::Submitted) {
                        sawSequencerActor = true;
                    }
                }
                QVERIFY(sawSequencerActor);
            }

            // --- Regression #2: expectedText = "1" must reject numeric 2 and 99 (never pass via bindingBoolean) ---
            for (const double badVal : {2.0, 99.0}) {
                QVERIFY(ctx->projectData()->setParameter(QStringLiteral("p_mode"), QString::number(badVal)));
                QSignalSpy doneSpy(sequencer, &TestSequencer::runFinished);
                QVERIFY2(sequencer->start(QStringLiteral("seq_expected_text"), {}, {}, &startErr),
                         qPrintable(startErr));
                QTRY_COMPARE_WITH_TIMEOUT(doneSpy.count(), 1, 3000);
                QCOMPARE(sequencer->currentReport().verdict, TestSequencer::Verdict::Fail);
            }
            // And passes when actually equal to 1
            {
                QVERIFY(ctx->projectData()->setParameter(QStringLiteral("p_mode"), QStringLiteral("1")));
                QSignalSpy doneSpy(sequencer, &TestSequencer::runFinished);
                QVERIFY2(sequencer->start(QStringLiteral("seq_expected_text"), {}, {}, &startErr),
                         qPrintable(startErr));
                QTRY_COMPARE_WITH_TIMEOUT(doneSpy.count(), 1, 3000);
                QCOMPARE(sequencer->currentReport().verdict, TestSequencer::Verdict::Pass);
            }

            surface.clear();
        }

        // --- Regression #4: renderHtmlReport preserves %7 / %10 literal text & sanitizeFileToken trailing dot ---
        {
            TestSequencer::SequenceRunReport rep;
            rep.runId = QStringLiteral("RUN01");
            rep.projectName = QStringLiteral("Duty %75 Project");
            rep.sequenceId = QStringLiteral("seq_pct");
            rep.sequenceName = QStringLiteral("PWM %75");
            rep.serialNumber = QStringLiteral("x %10");
            rep.operatorName = QStringLiteral("op %7");
            rep.verdict = TestSequencer::Verdict::Pass;
            rep.passedCount = 1;
            TestSequencer::StepRunResult step;
            step.stepId = QStringLiteral("s1");
            step.stepName = QStringLiteral("Check %75 / %10");
            step.kind = TestStepKind::CheckRange;
            step.status = TestSequencer::StepStatus::Pass;
            step.measuredText = QStringLiteral("PWM %75");
            step.detail = QStringLiteral("x %10");
            rep.mainResults.append(step);

            const QString html = TestSequencer::renderHtmlReport(rep);
            QVERIFY(html.contains(QStringLiteral("PWM %75")));
            QVERIFY(html.contains(QStringLiteral("x %10")));
            QVERIFY(html.contains(QStringLiteral("Check %75 / %10")));

            // sanitizeFileToken on 48-char reserved-stem inputs must leave NO trailing '.' and avoid bare reserved names
            const QString reservedLong = QStringLiteral("CON.") + QString(44, QLatin1Char('a')); // 48 chars
            const QString tok1 = TestSequencer::sanitizeFileToken(reservedLong);
            QVERIFY(!tok1.isEmpty());
            QVERIFY(!tok1.endsWith(QLatin1Char('.')));
            QVERIFY(!tok1.startsWith(QLatin1Char('.')));

            const QString trailingDot48 = QString(47, QLatin1Char('a')) + QStringLiteral("."); // 48 chars ending in '.'
            const QString tok2 = TestSequencer::sanitizeFileToken(trailingDot48);
            QVERIFY(!tok2.isEmpty());
            QVERIFY(!tok2.endsWith(QLatin1Char('.')));

            const QString reserved48Dot = QStringLiteral("COM1") + QString(43, QLatin1Char('x')) + QStringLiteral(".");
            const QString tok3 = TestSequencer::sanitizeFileToken(reserved48Dot);
            QVERIFY(!tok3.isEmpty());
            QVERIFY(!tok3.endsWith(QLatin1Char('.')));

            const QString bareReserved = TestSequencer::sanitizeFileToken(QStringLiteral("CON"));
            QVERIFY(bareReserved.compare(QLatin1String("CON"), Qt::CaseInsensitive) != 0);
            QVERIFY(!bareReserved.endsWith(QLatin1Char('.')));
        }
    }

    // =========================================================================
    // 9. PR #89 Codex Review P1/P2 Regressions
    // =========================================================================
    void pr89CodexP1P2Regressions()
    {
        // --- Finding 1 [P1]: Pre-existing pending write on IPointSession is drained before WritePoint dispatches ---
        {
            MockAdsServer plc;
            QVERIFY(plc.start());
            plc.setDirectBytes(Ads::IdxGrpPlcMemory, 40, packInt16(0)); // %MW20
            plc.setDirectBytes(Ads::IdxGrpPlcMemory, 44, packInt16(0)); // %MW22
            plc.setWriteDelayMs(90);

            TestSequenceDef seq;
            seq.id = QStringLiteral("seq_drain");
            seq.name = QStringLiteral("Write Drain Correlation");
            seq.requireSerialNumber = false;
            seq.autoExportReport = false;
            TestStepDef st;
            st.id = QStringLiteral("st_wr");
            st.name = QStringLiteral("Write Target");
            st.kind = TestStepKind::WritePoint;
            st.pointName = QStringLiteral("ads_target");
            st.targetValue = QStringLiteral("444");
            st.verifyReadback = false;
            st.timeoutMs = 2000;
            seq.steps = {st};

            Project project;
            project.appName = QStringLiteral("PR89 Drain Test");
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("adsCard")},
                    {QStringLiteral("type"), QStringLiteral("AdsConfigCard")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                             {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                    {QStringLiteral("properties"),
                     QJsonObject{
                         {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                         {QStringLiteral("port"), int(plc.port())},
                         {QStringLiteral("targetNetId"), QStringLiteral("127.0.0.1.1.1")},
                         {QStringLiteral("amsPort"), 851},
                         {QStringLiteral("periodMs"), 100},
                         {QStringLiteral("timeoutMs"), 1500},
                         {QStringLiteral("autoConnect"), false},
                         {QStringLiteral("autoReconnect"), false},
                     }},
                },
            };
            const auto makeDirectAdsPt = [](const QString &name, const QString &addr) {
                return QJsonObject{
                    {QStringLiteral("name"), name},
                    {QStringLiteral("binding"),
                     QJsonObject{
                         {QStringLiteral("parseMode"), ParseMode::Ads},
                         {QStringLiteral("sourceCardId"), QStringLiteral("adsCard")},
                         {QStringLiteral("ads"),
                          QJsonObject{
                              {QStringLiteral("address"), addr},
                              {QStringLiteral("dataType"), QStringLiteral("int16")},
                              {QStringLiteral("periodMs"), 100},
                              {QStringLiteral("access"), QStringLiteral("RW")},
                          }},
                     }},
                };
            };
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{makeDirectAdsPt(QStringLiteral("ads_other"), QStringLiteral("%MW20")),
                            makeDirectAdsPt(QStringLiteral("ads_target"), QStringLiteral("%MW22"))}},
            };
            setTestSequencesInLogic(project.logic, {seq});

            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setActive(true);
            ctx->adsClient()->open(QStringLiteral("adsCard"));
            QTRY_VERIFY_WITH_TIMEOUT(ctx->adsClient()->connected(QStringLiteral("adsCard")), 2000);
            // Wait for initial handshake + first sample so the connection is idle
            QTRY_VERIFY_WITH_TIMEOUT(
                ctx->projectData()->sample(QStringLiteral("ads_target")).quality == DataQuality::Current, 2000);

            const quint64 sess = ctx->adsClient()->sendSession(QStringLiteral("adsCard"));
            QVERIFY(sess > 0);
            TestSequencer *sequencer = ctx->testSequencer();
            QVERIFY(sequencer);

            // Case 1A: Earlier unrelated write succeeds (0), sequencer's own write fails (0x0701).
            // The earlier write's writeFinished(true) must NEVER falsely pass the sequencer step!
            {
                plc.setScriptedWriteResults({0u, 0x0701u});
                QString err;
                QVERIFY2(ctx->writeDataPoint(QStringLiteral("ads_other"), 111, &err), qPrintable(err));
                QVERIFY(ctx->adsClient()->hasPendingWrites(QStringLiteral("adsCard"), sess));

                QSignalSpy doneSpy(sequencer, &TestSequencer::runFinished);
                QVERIFY2(sequencer->start(QStringLiteral("seq_drain"), {}, {}, &err), qPrintable(err));
                QTRY_COMPARE_WITH_TIMEOUT(doneSpy.count(), 1, 3000);
                QCOMPARE(sequencer->currentReport().verdict, TestSequencer::Verdict::Fail);
                QCOMPARE(sequencer->currentReport().mainResults.at(0).status, TestSequencer::StepStatus::Fail);
                QVERIFY(plc.writeRequestCount() >= 2);
            }

            // Case 1B: Earlier unrelated write fails (0x0701), sequencer's own write succeeds (0).
            // The earlier write's writeFinished(false) must NEVER fail the sequencer step!
            {
                plc.setScriptedWriteResults({0x0701u, 0u});
                QString err;
                QVERIFY2(ctx->writeDataPoint(QStringLiteral("ads_other"), 222, &err), qPrintable(err));
                QVERIFY(ctx->adsClient()->hasPendingWrites(QStringLiteral("adsCard"), sess));

                QSignalSpy doneSpy(sequencer, &TestSequencer::runFinished);
                QVERIFY2(sequencer->start(QStringLiteral("seq_drain"), {}, {}, &err), qPrintable(err));
                QTRY_COMPARE_WITH_TIMEOUT(doneSpy.count(), 1, 3000);
                QCOMPARE(sequencer->currentReport().verdict, TestSequencer::Verdict::Pass);
                QCOMPARE(sequencer->currentReport().mainResults.at(0).status, TestSequencer::StepStatus::Pass);
                const QByteArray written = plc.directBytes(Ads::IdxGrpPlcMemory, 44, 2);
                const qint16 val = qFromLittleEndian<qint16>(reinterpret_cast<const uchar *>(written.constData()));
                QCOMPARE(val, qint16(444));
            }

            ctx->adsClient()->close(QStringLiteral("adsCard"));
            surface.clear();
        }

        // --- Finding 2 [P2]: TestSequencer writes UINT64_MAX (18446744073709551615) to ADS uint64 point ---
        {
            MockAdsServer plc;
            QVERIFY(plc.start());
            plc.setSymbolBytes(QStringLiteral("MAIN.nMask64"), QByteArray(8, '\0'));

            TestSequenceDef seq;
            seq.id = QStringLiteral("seq_u64");
            seq.name = QStringLiteral("Uint64 Max Write");
            seq.requireSerialNumber = false;
            seq.autoExportReport = false;
            TestStepDef st1;
            st1.id = QStringLiteral("st_u64_max");
            st1.name = QStringLiteral("Write UINT64_MAX");
            st1.kind = TestStepKind::WritePoint;
            st1.pointName = QStringLiteral("ads_u64");
            st1.targetValue = QStringLiteral("18446744073709551615");
            st1.verifyReadback = true;
            st1.readbackTolerance = 0.0;
            st1.timeoutMs = 2000;
            seq.steps = {st1};

            Project project;
            project.appName = QStringLiteral("PR89 Uint64 Test");
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("adsCard")},
                    {QStringLiteral("type"), QStringLiteral("AdsConfigCard")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                             {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                    {QStringLiteral("properties"),
                     QJsonObject{
                         {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                         {QStringLiteral("port"), int(plc.port())},
                         {QStringLiteral("targetNetId"), QStringLiteral("127.0.0.1.1.1")},
                         {QStringLiteral("amsPort"), 851},
                         {QStringLiteral("periodMs"), 40},
                         {QStringLiteral("timeoutMs"), 1500},
                         {QStringLiteral("autoConnect"), false},
                         {QStringLiteral("autoReconnect"), false},
                     }},
                },
            };
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{
                     QJsonObject{
                         {QStringLiteral("name"), QStringLiteral("ads_u64")},
                         {QStringLiteral("binding"),
                          QJsonObject{
                              {QStringLiteral("parseMode"), ParseMode::Ads},
                              {QStringLiteral("sourceCardId"), QStringLiteral("adsCard")},
                              {QStringLiteral("ads"),
                               QJsonObject{
                                   {QStringLiteral("address"), QStringLiteral("MAIN.nMask64")},
                                   {QStringLiteral("dataType"), QStringLiteral("uint64")},
                                   {QStringLiteral("periodMs"), 40},
                                   {QStringLiteral("access"), QStringLiteral("RW")},
                               }},
                          }},
                     },
                 }},
            };
            setTestSequencesInLogic(project.logic, {seq});

            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setActive(true);
            ctx->adsClient()->open(QStringLiteral("adsCard"));
            QTRY_VERIFY_WITH_TIMEOUT(ctx->adsClient()->connected(QStringLiteral("adsCard")), 2000);
            QTRY_VERIFY_WITH_TIMEOUT(
                ctx->projectData()->sample(QStringLiteral("ads_u64")).quality == DataQuality::Current, 2000);

            TestSequencer *sequencer = ctx->testSequencer();
            QSignalSpy doneSpy(sequencer, &TestSequencer::runFinished);
            QString err;
            QVERIFY2(sequencer->start(QStringLiteral("seq_u64"), {}, {}, &err), qPrintable(err));
            QTRY_COMPARE_WITH_TIMEOUT(doneSpy.count(), 1, 3000);
            QCOMPARE(sequencer->currentReport().verdict, TestSequencer::Verdict::Pass);

            const QByteArray wire = plc.symbolBytes(QStringLiteral("MAIN.nMask64"));
            QCOMPARE(wire.size(), 8);
            const quint64 wireVal = qFromLittleEndian<quint64>(reinterpret_cast<const uchar *>(wire.constData()));
            QCOMPARE(wireVal, std::numeric_limits<quint64>::max());
            QCOMPARE(sequencer->currentReport().mainResults.at(0).measuredText,
                     QStringLiteral("18446744073709551615"));

            ctx->adsClient()->close(QStringLiteral("adsCard"));
            surface.clear();
        }

        // --- Finding 3 [P2]: Two missing ADS symbols (10ms period) do NOT starve healthy %MW10 point ---
        {
            MockAdsServer plc;
            QVERIFY(plc.start());
            plc.setDirectBytes(Ads::IdxGrpPlcMemory, 20, packInt16(1234)); // %MW10
            plc.setResolveDelayMs(25);                                     // RTT (25ms) > period (10ms)

            AdsClient client;
            client.configure(QStringLiteral("adsCard"),
                             QJsonObject{
                                 {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                                 {QStringLiteral("port"), int(plc.port())},
                                 {QStringLiteral("targetNetId"), QStringLiteral("127.0.0.1.1.1")},
                                 {QStringLiteral("amsPort"), 851},
                                 {QStringLiteral("periodMs"), 10},
                                 {QStringLiteral("timeoutMs"), 1500},
                                 {QStringLiteral("autoConnect"), false},
                                 {QStringLiteral("autoReconnect"), false},
                             });

            auto makeNeed = [](const QString &addr, const QString &dtype) {
                PointNeed n;
                n.protocolId = QStringLiteral("ads");
                n.sourceCardId = QStringLiteral("adsCard");
                n.address = addr;
                n.dataType = dtype;
                n.periodMs = 10;
                n.extra = QJsonObject{{QStringLiteral("address"), addr},
                                      {QStringLiteral("dataType"), dtype},
                                      {QStringLiteral("periodMs"), 10}};
                return n;
            };
            client.setNeeds({makeNeed(QStringLiteral("MAIN.missing_a"), QStringLiteral("float32")),
                             makeNeed(QStringLiteral("MAIN.missing_b"), QStringLiteral("float32")),
                             makeNeed(QStringLiteral("%MW10"), QStringLiteral("int16"))});

            int healthyGoodReads = 0;
            qint64 lastHealthyVal = 0;
            QObject::connect(&client, &AdsClient::samplesReceived, &client,
                             [&](const QList<PointSample> &samples) {
                                 for (const PointSample &s : samples) {
                                     if (s.address.startsWith(QLatin1String("%MW10")) &&
                                         s.quality == QLatin1String("good")) {
                                         ++healthyGoodReads;
                                         lastHealthyVal = s.value.toLongLong();
                                     }
                                 }
                             });

            client.open(QStringLiteral("adsCard"));
            QTRY_VERIFY_WITH_TIMEOUT(client.connected(QStringLiteral("adsCard")), 2000);
            // Healthy %MW10 must accumulate multiple good reads despite 2 failing 10ms symbols with 25ms RTT!
            QTRY_VERIFY_WITH_TIMEOUT(healthyGoodReads >= 8, 1500);
            QCOMPARE(lastHealthyVal, qint64(1234));
            // Backoff keeps missing-symbol resolve attempts low instead of hammering every 10ms
            QVERIFY2(plc.resolveHandleCount() <= 8,
                     qPrintable(QStringLiteral("Too many resolveHandle attempts: %1").arg(plc.resolveHandleCount())));

            client.close(QStringLiteral("adsCard"));
        }

        // --- Finding 4 [P2]: Auto-export failure populates reportExportError & emits Error notification + banner ---
        {
            QTemporaryDir tempDir;
            QVERIFY(tempDir.isValid());
            const QString blockerPath = tempDir.filePath(QStringLiteral("not_a_directory.txt"));
            {
                QFile f(blockerPath);
                QVERIFY(f.open(QIODevice::WriteOnly));
                f.write("block");
            }

            TestSequenceDef seq;
            seq.id = QStringLiteral("seq_export_fail");
            seq.name = QStringLiteral("Export Failure Surfacing");
            seq.requireSerialNumber = false;
            seq.autoExportReport = true;
            TestStepDef st;
            st.id = QStringLiteral("st_delay");
            st.name = QStringLiteral("Quick Delay");
            st.kind = TestStepKind::Delay;
            st.durationMs = 10;
            seq.steps = {st};

            Project project;
            project.appName = QStringLiteral("PR89 Export Error Test");
            setTestSequencesInLogic(project.logic, {seq});

            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setActive(true);
            TestSequencer *sequencer = ctx->testSequencer();
            QVERIFY(sequencer);
            sequencer->setReportOutputDirForTest(blockerPath);

            TestSequencerDialog dialog(project, ctx);
            QSignalSpy notifySpy(ctx, &RuntimeContext::notificationRequested);
            QSignalSpy doneSpy(sequencer, &TestSequencer::runFinished);

            QString err;
            QVERIFY2(sequencer->start(QStringLiteral("seq_export_fail"), QStringLiteral("SN-EXP"), {}, &err),
                     qPrintable(err));
            QTRY_COMPARE_WITH_TIMEOUT(doneSpy.count(), 1, 3000);

            const TestSequencer::SequenceRunReport rep = sequencer->currentReport();
            QCOMPARE(rep.verdict, TestSequencer::Verdict::Pass);
            QVERIFY(rep.htmlReportPath.isEmpty());
            QVERIFY(!rep.reportExportError.isEmpty());

            bool sawErrorNotif = false;
            for (const QList<QVariant> &args : notifySpy) {
                if (args.size() >= 3 && args.at(2).toString() == NotifyType::Error &&
                    args.at(1).toString() == rep.reportExportError) {
                    sawErrorNotif = true;
                }
            }
            QVERIFY2(sawErrorNotif, "Expected RuntimeContext::notificationRequested with NotifyType::Error");

            bool sawBannerText = false;
            for (QLabel *lbl : dialog.findChildren<QLabel *>()) {
                if (!lbl->isHidden() && lbl->text().contains(rep.reportExportError)) {
                    sawBannerText = true;
                    break;
                }
            }
            QVERIFY2(sawBannerText, "Expected TestSequencerDialog to show visible export failure banner");

            surface.clear();
        }
    }

    // =========================================================================
    // 10. AppDialog Non-Clipping Layout Sizing & Exact 64-Bit CheckRange Tests
    // =========================================================================
    void appDialogSizingAndExactInt64Regressions()
    {
        auto verifyControlsNonOverlapping = [](QWidget *panel, const QList<QWidget *> &controls, int minHeight) {
            QList<QRect> rects;
            rects.reserve(controls.size());
            const QRect panelRect = panel->rect();
            for (QWidget *w : controls) {
                QVERIFY2(w != nullptr, "Expected non-null control");
                QVERIFY2(w->isVisible(), qPrintable(QStringLiteral("Control not visible: %1").arg(w->objectName())));
                QVERIFY2(w->height() >= minHeight,
                         qPrintable(QStringLiteral("Control %1 height %2 < %3")
                                        .arg(w->objectName())
                                        .arg(w->height())
                                        .arg(minHeight)));
                const QRect r(w->mapTo(panel, QPoint(0, 0)), w->size());
                QVERIFY2(panelRect.contains(r),
                         qPrintable(QStringLiteral("Control %1 rect (%2,%3 %4x%5) clipped outside panel (%6x%7)")
                                        .arg(w->objectName())
                                        .arg(r.x())
                                        .arg(r.y())
                                        .arg(r.width())
                                        .arg(r.height())
                                        .arg(panelRect.width())
                                        .arg(panelRect.height())));
                rects.append(r);
            }
            for (int i = 0; i < rects.size(); ++i) {
                for (int j = i + 1; j < rects.size(); ++j) {
                    QVERIFY2(!rects.at(i).intersects(rects.at(j)),
                             qPrintable(QStringLiteral("Controls %1 and %2 overlap")
                                            .arg(controls.at(i)->objectName(), controls.at(j)->objectName())));
                }
            }
        };

        // --- 1. SidecarPluginDialog::createStarterTemplate() layout geometry check ---
        {
            QWidget host;
            host.resize(1100, 780);
            host.show();
            QApplication::processEvents();

            SidecarPluginDialog dlg(QString(), QJsonArray(), &host);
            dlg.show();
            QApplication::processEvents();

            auto *templateBtn = dlg.findChild<QPushButton *>(QStringLiteral("createPluginTemplateButton"));
            QVERIFY(templateBtn != nullptr);

            bool inspected = false;
            QTimer::singleShot(0, &host, [&]() {
                QApplication::processEvents();
                auto *prompt = host.findChild<AppDialog *>(QStringLiteral("createSidecarTemplateDialog"));
                QVERIFY2(prompt != nullptr, "Expected createSidecarTemplateDialog to be open");
                QTRY_VERIFY_WITH_TIMEOUT(prompt->isVisible(), 1000);
                QApplication::processEvents();

                QFrame *panel = prompt->widget();
                QVERIFY(panel != nullptr);
                auto *idEdit = panel->findChild<QLineEdit *>(QStringLiteral("starterPluginIdEdit"));
                auto *dirEdit = panel->findChild<QLineEdit *>(QStringLiteral("starterPluginDirEdit"));
                QPushButton *acceptBtn = prompt->yesButton();
                QVERIFY(acceptBtn != nullptr);
                QCOMPARE(acceptBtn->objectName(), QStringLiteral("appDialogAccept"));

                QPushButton *browseBtn = nullptr;
                for (QPushButton *btn : panel->findChildren<QPushButton *>()) {
                    if (btn != prompt->yesButton() && btn != prompt->cancelButton() &&
                        btn->text().contains(QStringLiteral("选择目录"))) {
                        browseBtn = btn;
                        break;
                    }
                }
                QLabel *hintLabel = nullptr;
                for (QLabel *lbl : panel->findChildren<QLabel *>()) {
                    if (lbl->wordWrap() && lbl->text().contains(QStringLiteral(".fhmiplugin"))) {
                        hintLabel = lbl;
                        break;
                    }
                }

                QVERIFY(idEdit != nullptr);
                QVERIFY(dirEdit != nullptr);
                QVERIFY(browseBtn != nullptr);
                QVERIFY(hintLabel != nullptr);
                verifyControlsNonOverlapping(panel, {idEdit, dirEdit, browseBtn, hintLabel, acceptBtn}, 28);

                inspected = true;
                prompt->reject();
            });

            templateBtn->click();
            QVERIFY2(inspected, "Starter template dialog inspection callback did not run");
            dlg.hide();
            host.hide();
        }

        // --- 2. AppDialog stress test: undersized setPreferredSize + dynamic errorLabel growth ---
        {
            QWidget host;
            host.resize(1000, 750);
            host.show();
            QApplication::processEvents();

            AppDialog prompt(QStringLiteral("Compact Stress Test"), &host);
            prompt.setPreferredSize(QSize(320, 120));

            auto *form = new QFormLayout;
            form->setHorizontalSpacing(10);
            form->setVerticalSpacing(8);
            auto *e1 = new FluentQt::LineEdit(prompt.widget());
            e1->setObjectName(QStringLiteral("stressLine1"));
            auto *e2 = new FluentQt::LineEdit(prompt.widget());
            e2->setObjectName(QStringLiteral("stressLine2"));
            auto *e3 = new FluentQt::LineEdit(prompt.widget());
            e3->setObjectName(QStringLiteral("stressLine3"));
            form->addRow(QStringLiteral("字段一"), e1);
            form->addRow(QStringLiteral("字段二"), e2);
            form->addRow(QStringLiteral("字段三"), e3);
            prompt.viewLayout()->addLayout(form);

            auto *errorLabel = new FluentQt::CaptionLabel(prompt.widget());
            errorLabel->setObjectName(QStringLiteral("stressErrorLabel"));
            errorLabel->setWordWrap(true);
            errorLabel->hide();
            prompt.viewLayout()->addWidget(errorLabel);

            prompt.show();
            QApplication::processEvents();

            QFrame *panel = prompt.widget();
            QVERIFY(panel != nullptr);
            const int initialHeight = panel->height();
            QVERIFY2(initialHeight > 260,
                     qPrintable(QStringLiteral("Expected panel height > 260, got %1").arg(initialHeight)));
            verifyControlsNonOverlapping(panel, {e1, e2, e3, prompt.yesButton(), prompt.cancelButton()}, 30);

            errorLabel->setText(QStringLiteral(
                "第一行错误提示：输入格式不符合协议约束要求，请检查参数配置。\n"
                "第二行补充说明：修改完成后请重新点击确定以提交保存。"));
            errorLabel->show();
            QApplication::processEvents();
            QTRY_VERIFY_WITH_TIMEOUT(panel->height() > initialHeight, 1000);
            QApplication::processEvents();

            QVERIFY(errorLabel->isVisible());
            verifyControlsNonOverlapping(panel, {e1, e2, e3, errorLabel, prompt.yesButton(), prompt.cancelButton()},
                                         28);
            QVERIFY(e1->height() >= 30);
            QVERIFY(e2->height() >= 30);
            QVERIFY(e3->height() >= 30);

            prompt.hide();
            host.hide();
        }

        // --- 3. TestSequencer CheckRange expectedText exact 64-bit integer precision ---
        {
            TestSequenceDef seq;
            seq.id = QStringLiteral("seq_i64_exact");
            seq.name = QStringLiteral("Exact Int64 Check");
            seq.requireSerialNumber = false;
            seq.autoExportReport = false;
            TestStepDef chk;
            chk.id = QStringLiteral("chk_i64");
            chk.name = QStringLiteral("Check 2^53 + 1");
            chk.kind = TestStepKind::CheckRange;
            chk.pointName = QStringLiteral("p_i64");
            chk.hasMinLimit = false;
            chk.hasMaxLimit = false;
            chk.expectedText = QStringLiteral("9007199254740993");
            seq.steps = {chk};

            Project project;
            project.appName = QStringLiteral("Exact Int64 Check Test");
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{
                     QJsonObject{
                         {QStringLiteral("name"), QStringLiteral("p_i64")},
                         {QStringLiteral("binding"),
                          QJsonObject{
                              {QStringLiteral("parseMode"), ParseMode::Ads},
                              {QStringLiteral("sourceCardId"), QStringLiteral("adsCard")},
                              {QStringLiteral("ads"),
                               QJsonObject{
                                   {QStringLiteral("address"), QStringLiteral("MAIN.nBig")},
                                   {QStringLiteral("dataType"), QStringLiteral("int64")},
                                   {QStringLiteral("access"), QStringLiteral("R")},
                               }},
                          }},
                     },
                 }},
            };
            setTestSequencesInLogic(project.logic, {seq});

            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setActive(true);
            TestSequencer *sequencer = ctx->testSequencer();
            QVERIFY(sequencer);

            const auto runWithSample = [&](const QVariant &sampleValue, TestSequencer::Verdict expectedVerdict) {
                ctx->projectData()->setSample(QStringLiteral("p_i64"), sampleValue, DataSource{}, DataQuality::Current);
                ctx->projectData()->evaluate();
                QSignalSpy doneSpy(sequencer, &TestSequencer::runFinished);
                QString err;
                const bool started = sequencer->start(QStringLiteral("seq_i64_exact"), {}, {}, &err);
                QVERIFY2(started, qPrintable(err));
                QTRY_COMPARE_WITH_TIMEOUT(doneSpy.count(), 1, 3000);
                QCOMPARE(sequencer->currentReport().verdict, expectedVerdict);
            };

            runWithSample(QVariant(qlonglong(9007199254740992LL)), TestSequencer::Verdict::Fail);
            runWithSample(QVariant(double(9007199254740992.0)), TestSequencer::Verdict::Fail);
            runWithSample(QVariant(qlonglong(9007199254740993LL)), TestSequencer::Verdict::Pass);

            // Exact 64-bit matchesReadback boundary checks
            QVERIFY(!TestSequencer::matchesReadback(QVariant(double(9007199254740992.0)),
                                                    QVariant(qlonglong(9007199254740993LL)),
                                                    QStringLiteral("9007199254740993"), 0.01));
            QVERIFY(!TestSequencer::matchesReadback(QVariant(double(18446744073709551616.0)),
                                                    QVariant(qulonglong(UINT64_MAX)),
                                                    QString::number(UINT64_MAX), 0.01));
            QVERIFY(TestSequencer::matchesReadback(QVariant(QStringLiteral("9007199254740993")),
                                                   QVariant(qlonglong(9007199254740993LL)),
                                                   QStringLiteral("9007199254740993"), 0.0));

            // CheckRange expectedText vs fractional double and below-INT64_MIN literal
            {
                TestSequenceDef seqFrac;
                seqFrac.id = QStringLiteral("seq_frac_check");
                seqFrac.name = QStringLiteral("Fractional Check");
                seqFrac.requireSerialNumber = false;
                seqFrac.autoExportReport = false;
                TestStepDef c1;
                c1.id = QStringLiteral("chk_frac");
                c1.name = QStringLiteral("1e9 vs 1e9+0.1");
                c1.kind = TestStepKind::CheckRange;
                c1.pointName = QStringLiteral("p_i64");
                c1.expectedText = QStringLiteral("1000000000");
                seqFrac.steps = {c1};

                TestSequenceDef seqUnderflow;
                seqUnderflow.id = QStringLiteral("seq_i64_underflow");
                seqUnderflow.name = QStringLiteral("Underflow Check");
                seqUnderflow.requireSerialNumber = false;
                seqUnderflow.autoExportReport = false;
                TestStepDef c2;
                c2.id = QStringLiteral("chk_underflow");
                c2.name = QStringLiteral("-2^63-1 vs INT64_MIN");
                c2.kind = TestStepKind::CheckRange;
                c2.pointName = QStringLiteral("p_i64");
                c2.expectedText = QStringLiteral("-9223372036854775809");
                seqUnderflow.steps = {c2};

                setTestSequencesInLogic(project.logic, {seq, seqFrac, seqUnderflow});
                RuntimeSurface extraSurface;
                extraSurface.build(project);
                RuntimeContext *extraCtx = extraSurface.context();
                extraCtx->setActive(true);
                TestSequencer *extraSeq = extraCtx->testSequencer();
                QVERIFY(extraSeq);

                extraCtx->projectData()->setSample(QStringLiteral("p_i64"), QVariant(1000000000.1), DataSource{},
                                                   DataQuality::Current);
                extraCtx->projectData()->evaluate();
                QSignalSpy fracSpy(extraSeq, &TestSequencer::runFinished);
                QString err;
                QVERIFY2(extraSeq->start(QStringLiteral("seq_frac_check"), {}, {}, &err), qPrintable(err));
                QTRY_COMPARE_WITH_TIMEOUT(fracSpy.count(), 1, 3000);
                QCOMPARE(extraSeq->currentReport().verdict, TestSequencer::Verdict::Fail);

                extraCtx->projectData()->setSample(QStringLiteral("p_i64"),
                                                   QVariant(qlonglong(std::numeric_limits<qint64>::min())),
                                                   DataSource{}, DataQuality::Current);
                extraCtx->projectData()->evaluate();
                QSignalSpy underSpy(extraSeq, &TestSequencer::runFinished);
                QVERIFY2(extraSeq->start(QStringLiteral("seq_i64_underflow"), {}, {}, &err), qPrintable(err));
                QTRY_COMPARE_WITH_TIMEOUT(underSpy.count(), 1, 3000);
                QCOMPARE(extraSeq->currentReport().verdict, TestSequencer::Verdict::Fail);
                extraSurface.clear();
            }

            surface.clear();
        }
    }

    // =========================================================================
    // Plan A: TimerWidget + timerExpired + sendCommand Comprehensive Tests
    // =========================================================================
    void timerFormatDurationSeconds()
    {
        QCOMPARE(TimerWidget::formatDurationSeconds(0, QStringLiteral("HH:mm:ss")), QStringLiteral("00:00:00"));
        QCOMPARE(TimerWidget::formatDurationSeconds(59, QStringLiteral("HH:mm:ss")), QStringLiteral("00:00:59"));
        QCOMPARE(TimerWidget::formatDurationSeconds(60, QStringLiteral("HH:mm:ss")), QStringLiteral("00:01:00"));
        QCOMPARE(TimerWidget::formatDurationSeconds(3661, QStringLiteral("HH:mm:ss")), QStringLiteral("01:01:01"));
        QCOMPARE(TimerWidget::formatDurationSeconds(86400, QStringLiteral("HH:mm:ss")), QStringLiteral("24:00:00"));
        QCOMPARE(TimerWidget::formatDurationSeconds(259200, QStringLiteral("HH:mm:ss")), QStringLiteral("72:00:00"));
        QCOMPARE(TimerWidget::formatDurationSeconds(360000, QStringLiteral("HH:mm:ss")), QStringLiteral("100:00:00"));
        QCOMPARE(TimerWidget::formatDurationSeconds(35999999, QStringLiteral("HH:mm:ss")), QStringLiteral("9999:59:59"));

        QCOMPARE(TimerWidget::formatDurationSeconds(0, QStringLiteral("mm:ss")), QStringLiteral("00:00"));
        QCOMPARE(TimerWidget::formatDurationSeconds(59, QStringLiteral("mm:ss")), QStringLiteral("00:59"));
        QCOMPARE(TimerWidget::formatDurationSeconds(3661, QStringLiteral("mm:ss")), QStringLiteral("61:01"));

        QCOMPARE(TimerWidget::formatDurationSeconds(59, QStringLiteral("自动"), 120), QStringLiteral("00:59")); // i18n: value
        QCOMPARE(TimerWidget::formatDurationSeconds(59, QStringLiteral("自动"), 3600), QStringLiteral("00:00:59")); // i18n: value
        QCOMPARE(TimerWidget::formatDurationSeconds(3661, QStringLiteral("自动"), 3661), QStringLiteral("01:01:01")); // i18n: value
    }

    void timerModesVirtualClockAndAutoRepeat()
    {
        QTemporaryDir auditDir;
        QVERIFY(auditDir.isValid());
        qint64 nowMs = 1000;

        // 1. 72-hour countdown: 1 ms remaining -> 00:00:01, 0 ms -> 00:00:00 + fires once
        {
            Project project;
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("t72")},
                    {QStringLiteral("type"), QStringLiteral("Timer")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("title"), QStringLiteral("72h 老化")},
                        {QStringLiteral("timerMode"), TimerMode::Countdown},
                        {QStringLiteral("durationSeconds"), 259200},
                        {QStringLiteral("timeFormat"), QStringLiteral("HH:mm:ss")},
                    }},
                },
            };
            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setDeploymentDir(auditDir.path());
            ctx->setClock([&] { return nowMs; });
            ctx->setActive(true);
            auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t72")));
            QVERIFY(timer);
            QSignalSpy expSpy(timer, &TimerWidget::expired);
            QVERIFY(timer->start(false));
            QCOMPARE(timer->phase(), TimerWidget::Phase::Running);
            QCOMPARE(timer->formattedReadout(), QStringLiteral("72:00:00"));

            nowMs += 259200LL * 1000LL - 1;
            ctx->tickTimers();
            QCOMPARE(timer->remainingMs(), 1LL);
            QCOMPARE(timer->formattedReadout(), QStringLiteral("00:00:01"));
            QCOMPARE(expSpy.count(), 0);

            nowMs += 1;
            ctx->tickTimers();
            QCOMPARE(timer->remainingMs(), 0LL);
            QCOMPARE(timer->formattedReadout(), QStringLiteral("00:00:00"));
            QCOMPARE(timer->phase(), TimerWidget::Phase::Expired);
            QCOMPARE(expSpy.count(), 1);

            nowMs += 5000;
            ctx->tickTimers();
            QCOMPARE(expSpy.count(), 1);
            surface.clear();
        }

        // 2. CountUp floor rounding & expiration + pause/resume/reset
        {
            nowMs = 5000;
            Project project;
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("t_up")},
                    {QStringLiteral("type"), QStringLiteral("Timer")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("timerMode"), TimerMode::CountUp},
                        {QStringLiteral("durationSeconds"), 10},
                        {QStringLiteral("timeFormat"), QStringLiteral("HH:mm:ss")},
                    }},
                },
            };
            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setClock([&] { return nowMs; });
            ctx->setActive(true);
            auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_up")));
            QVERIFY(timer);
            QSignalSpy expSpy(timer, &TimerWidget::expired);
            QVERIFY(timer->start(false));
            nowMs += 2999;
            ctx->tickTimers();
            QCOMPARE(timer->formattedReadout(), QStringLiteral("00:00:02")); // floor rounding
            QVERIFY(timer->pause(false));
            QCOMPARE(timer->phase(), TimerWidget::Phase::Paused);
            nowMs += 10000; // time passes while paused
            ctx->tickTimers();
            QCOMPARE(timer->elapsedMs(), 2999LL);
            QVERIFY(timer->start(false));
            nowMs += 7001;
            ctx->tickTimers();
            QCOMPARE(timer->phase(), TimerWidget::Phase::Expired);
            QCOMPARE(timer->formattedReadout(), QStringLiteral("00:00:10"));
            QCOMPARE(expSpy.count(), 1);
            QVERIFY(timer->reset(false));
            QCOMPARE(timer->phase(), TimerWidget::Phase::Idle);
            QCOMPARE(timer->elapsedMs(), 0LL);
            surface.clear();
        }

        // 3. Stopwatch keeps counting past target with zero expiration
        {
            nowMs = 1000;
            Project project;
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("t_sw")},
                    {QStringLiteral("type"), QStringLiteral("Timer")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("timerMode"), TimerMode::Stopwatch},
                        {QStringLiteral("durationSeconds"), 5},
                    }},
                },
            };
            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setClock([&] { return nowMs; });
            ctx->setActive(true);
            auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_sw")));
            QVERIFY(timer);
            QSignalSpy expSpy(timer, &TimerWidget::expired);
            QVERIFY(timer->start(false));
            nowMs += 12300;
            ctx->tickTimers();
            QCOMPARE(timer->phase(), TimerWidget::Phase::Running);
            QCOMPARE(timer->formattedReadout(), QStringLiteral("00:00:12"));
            QCOMPARE(expSpy.count(), 0);
            surface.clear();
        }

        // 4. Hidden TabWidget page survival
        {
            nowMs = 1000;
            Project project;
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("tabs1")},
                    {QStringLiteral("type"), QStringLiteral("TabWidget")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 400}, {QStringLiteral("h"), 300},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("tabNames"), QStringLiteral("PageA\nPageB")},
                        {QStringLiteral("currentTab"), 0},
                    }},
                    {QStringLiteral("children"), QJsonArray{
                        QJsonObject{
                            {QStringLiteral("id"), QStringLiteral("t_hidden")},
                            {QStringLiteral("type"), QStringLiteral("Timer")},
                            {QStringLiteral("tabIndex"), 1},
                            {QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                            {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                            {QStringLiteral("properties"), QJsonObject{
                                {QStringLiteral("timerMode"), TimerMode::Countdown},
                                {QStringLiteral("durationSeconds"), 10},
                                {QStringLiteral("autoStart"), true},
                            }},
                        },
                    }},
                },
            };
            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setClock([&] { return nowMs; });
            ctx->setActive(true);
            auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_hidden")));
            QVERIFY(timer);
            QCOMPARE(timer->phase(), TimerWidget::Phase::Running);
            QSignalSpy expSpy(timer, &TimerWidget::expired);
            nowMs += 10000;
            ctx->tickTimers();
            QCOMPARE(timer->phase(), TimerWidget::Phase::Expired);
            QCOMPARE(expSpy.count(), 1);
            surface.clear();
        }

        // 5. autoRepeat: jump 3.12 periods in one tick -> fires ONCE, logs timer.cyclesSkipped, phase-locked
        {
            nowMs = 1000;
            Project project;
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("t_rep")},
                    {QStringLiteral("type"), QStringLiteral("Timer")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("timerMode"), TimerMode::Countdown},
                        {QStringLiteral("durationSeconds"), 10},
                        {QStringLiteral("autoRepeat"), true},
                    }},
                },
            };
            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setDeploymentDir(auditDir.path());
            ctx->setClock([&] { return nowMs; });
            ctx->setActive(true);
            auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_rep")));
            QVERIFY(timer);
            QSignalSpy expSpy(timer, &TimerWidget::expired);
            QVERIFY(timer->start(false));

            nowMs += 31200; // 3.12 * 10000 ms
            ctx->tickTimers();
            QCOMPARE(expSpy.count(), 1);
            QCOMPARE(timer->phase(), TimerWidget::Phase::Running);
            QCOMPARE(timer->remainingMs(), 8800LL); // 0.88 * period

            bool foundSkipped = false;
            if (ctx->auditStore()) {
                ctx->auditStore()->flush();
                for (const auto &rec : AuditStore::queryLogs(ctx->auditStore()->dbPath())) {
                    if (rec.actionKind == QLatin1String("timer.cyclesSkipped"))
                        foundSkipped = true;
                }
            }
            QVERIFY(foundSkipped);
            surface.clear();
        }
    }

    void timerControlPointsPrecedenceAndLatching()
    {
        qint64 nowMs = 1000;
        Project project;
        project.logic = QJsonObject{
            {QStringLiteral("points"), QJsonArray{
                QJsonObject{{QStringLiteral("name"), QStringLiteral("dur_pt")},
                            {QStringLiteral("binding"), QJsonObject{
                                {QStringLiteral("parseMode"), ParseMode::KeyValue},
                                {QStringLiteral("sourceCardId"), QStringLiteral("serial_ctrl")},
                                {QStringLiteral("key"), QStringLiteral("dur")},
                            }}},
                QJsonObject{{QStringLiteral("name"), QStringLiteral("trig_pt")},
                            {QStringLiteral("binding"), QJsonObject{
                                {QStringLiteral("parseMode"), ParseMode::KeyValue},
                                {QStringLiteral("sourceCardId"), QStringLiteral("serial_ctrl")},
                                {QStringLiteral("key"), QStringLiteral("trig")},
                            }}},
                QJsonObject{{QStringLiteral("name"), QStringLiteral("rst_pt")},
                            {QStringLiteral("binding"), QJsonObject{
                                {QStringLiteral("parseMode"), ParseMode::KeyValue},
                                {QStringLiteral("sourceCardId"), QStringLiteral("serial_ctrl")},
                                {QStringLiteral("key"), QStringLiteral("rst")},
                            }}},
            }},
        };
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("serial_ctrl")},
                {QStringLiteral("type"), QStringLiteral("SerialConfigCard")},
                {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 200}, {QStringLiteral("h"), 60},
                {QStringLiteral("properties"), QJsonObject{}},
            },
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("t_ctrl")},
                {QStringLiteral("type"), QStringLiteral("Timer")},
                {QStringLiteral("x"), 0}, {QStringLiteral("y"), 70}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                {QStringLiteral("properties"), QJsonObject{
                    {QStringLiteral("timerMode"), TimerMode::Countdown},
                    {QStringLiteral("durationSeconds"), 60},
                    {QStringLiteral("durationPoint"), QStringLiteral("dur_pt")},
                    {QStringLiteral("triggerPoint"), QStringLiteral("trig_pt")},
                    {QStringLiteral("resetPoint"), QStringLiteral("rst_pt")},
                }},
            },
        };
        RuntimeSurface surface;
        surface.build(project);
        RuntimeContext *ctx = surface.context();
        ctx->setClock([&] { return nowMs; });
        ctx->setActive(true);
        auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_ctrl")));
        QVERIFY(timer);
        auto *pd = ctx->projectData();
        QVERIFY(pd);

        // Initial high trig_pt establishes baseline without false startup edge
        pd->setSample(QStringLiteral("dur_pt"), 0, DataSource{}, DataQuality::Current);
        pd->setSample(QStringLiteral("trig_pt"), 1, DataSource{}, DataQuality::Current);
        pd->setSample(QStringLiteral("rst_pt"), 0, DataSource{}, DataQuality::Current);
        pd->evaluate();
        QCOMPARE(timer->phase(), TimerWidget::Phase::Idle);

        // durationPoint == 0 refuses start without falling back to durationSeconds (60)
        QVERIFY(!timer->start(false));
        QCOMPARE(timer->phase(), TimerWidget::Phase::Idle);

        // NaN also refuses start
        pd->setSample(QStringLiteral("dur_pt"), std::numeric_limits<double>::quiet_NaN(), DataSource{}, DataQuality::Current);
        pd->evaluate();
        QVERIFY(!timer->start(false));
        QCOMPARE(timer->phase(), TimerWidget::Phase::Idle);

        // Valid durationPoint latches at start; mid-run change applies only on next fresh cycle
        pd->setSample(QStringLiteral("dur_pt"), 20, DataSource{}, DataQuality::Current);
        pd->evaluate();
        // Reset baseline edge: trig_pt goes low then high
        pd->setSample(QStringLiteral("trig_pt"), 0, DataSource{}, DataQuality::Current);
        pd->evaluate();
        pd->setSample(QStringLiteral("trig_pt"), 1, DataSource{}, DataQuality::Current);
        pd->evaluate();
        QCOMPARE(timer->phase(), TimerWidget::Phase::Running);
        QCOMPARE(timer->latchedDurationMs(), 20000LL);

        // Mid-run change does not alter active latched duration
        pd->setSample(QStringLiteral("dur_pt"), 50, DataSource{}, DataQuality::Current);
        pd->evaluate();
        QCOMPARE(timer->latchedDurationMs(), 20000LL);

        nowMs += 5000;
        ctx->tickTimers();
        QCOMPARE(timer->elapsedMs(), 5000LL);

        // Stale/invalid triggerPoint inhibits & freezes elapsed time
        pd->setSample(QStringLiteral("trig_pt"), 1, DataSource{}, DataQuality::Invalid);
        pd->evaluate();
        QCOMPARE(timer->phase(), TimerWidget::Phase::Inhibited);
        nowMs += 7000;
        ctx->tickTimers();
        QCOMPARE(timer->elapsedMs(), 5000LL);

        // Falling triggerPoint pauses
        pd->setSample(QStringLiteral("trig_pt"), 0, DataSource{}, DataQuality::Current);
        pd->evaluate();
        QCOMPARE(timer->phase(), TimerWidget::Phase::Paused);

        // Same-batch reset > pause > start: reset high blocks start
        pd->setSample(QStringLiteral("rst_pt"), 1, DataSource{}, DataQuality::Current);
        pd->setSample(QStringLiteral("trig_pt"), 1, DataSource{}, DataQuality::Current);
        pd->evaluate();
        QCOMPARE(timer->phase(), TimerWidget::Phase::Idle);
        QVERIFY(!timer->start(false));

        // Lower resetPoint -> next start latches new durationPoint (50s)
        pd->setSample(QStringLiteral("rst_pt"), 0, DataSource{}, DataQuality::Current);
        pd->evaluate();
        QVERIFY(timer->start(false));
        QCOMPARE(timer->phase(), TimerWidget::Phase::Running);
        QCOMPARE(timer->latchedDurationMs(), 50000LL);
        surface.clear();

        // autoStart timer with resetPoint waits until resetPoint is valid low, and first valid high blocks/resets it
        {
            Project autoProj;
            autoProj.logic = QJsonObject{
                {QStringLiteral("points"), QJsonArray{
                    QJsonObject{{QStringLiteral("name"), QStringLiteral("rst_first")},
                                {QStringLiteral("binding"), QJsonObject{
                                    {QStringLiteral("parseMode"), ParseMode::Ads},
                                    {QStringLiteral("sourceCardId"), QStringLiteral("adsCard")},
                                    {QStringLiteral("ads"), QJsonObject{
                                        {QStringLiteral("address"), QStringLiteral("MAIN.bResetFirst")},
                                        {QStringLiteral("dataType"), QStringLiteral("bool")},
                                        {QStringLiteral("access"), QStringLiteral("R")},
                                    }},
                                }}},
                }},
            };
            autoProj.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("t_autostart_rst")},
                    {QStringLiteral("type"), QStringLiteral("Timer")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("timerMode"), TimerMode::Countdown},
                        {QStringLiteral("durationSeconds"), 10},
                        {QStringLiteral("autoStart"), true},
                        {QStringLiteral("resetPoint"), QStringLiteral("rst_first")},
                    }},
                },
            };
            RuntimeSurface autoSurface;
            autoSurface.build(autoProj);
            RuntimeContext *autoCtx = autoSurface.context();
            autoCtx->setClock([&] { return nowMs; });
            autoCtx->setActive(true);
            auto *autoTimer = dynamic_cast<TimerWidget *>(autoCtx->registeredWidget(QStringLiteral("t_autostart_rst")));
            QVERIFY(autoTimer);
            auto *autoPd = autoCtx->projectData();
            QVERIFY(autoPd);

            // Before any valid sample, autoStart must wait
            QCOMPARE(autoTimer->phase(), TimerWidget::Phase::Idle);

            // First valid frame is high -> must stay blocked in Idle and refuse manual start
            autoPd->setSample(QStringLiteral("rst_first"), true, DataSource{}, DataQuality::Current);
            autoPd->evaluate();
            QCOMPARE(autoTimer->phase(), TimerWidget::Phase::Idle);
            QVERIFY(!autoTimer->start(false));

            // Lowering resetPoint makes it safe to start
            autoPd->setSample(QStringLiteral("rst_first"), false, DataSource{}, DataQuality::Current);
            autoPd->evaluate();
            QVERIFY(autoTimer->start(false));
            QCOMPARE(autoTimer->phase(), TimerWidget::Phase::Running);

            // Verify first valid high on a fresh running timer resets it immediately
            RuntimeSurface autoSurface2;
            autoSurface2.build(autoProj);
            RuntimeContext *autoCtx2 = autoSurface2.context();
            autoCtx2->setClock([&] { return nowMs; });
            autoCtx2->setActive(true);
            auto *autoTimer2 = dynamic_cast<TimerWidget *>(autoCtx2->registeredWidget(QStringLiteral("t_autostart_rst")));
            QVERIFY(autoTimer2);
            auto *autoPd2 = autoCtx2->projectData();
            autoPd2->setSample(QStringLiteral("rst_first"), false, DataSource{}, DataQuality::Current);
            autoPd2->evaluate();
            QVERIFY(autoTimer2->start(false));
            QCOMPARE(autoTimer2->phase(), TimerWidget::Phase::Running);
            autoPd2->setSample(QStringLiteral("rst_first"), true, DataSource{}, DataQuality::Current);
            autoPd2->evaluate();
            QCOMPARE(autoTimer2->phase(), TimerWidget::Phase::Idle);
            autoSurface2.clear();
            autoSurface.clear();
        }
    }

    void timerExternalRemainingStateMachine()
    {
        qint64 nowMs = 1000;
        Project project;
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("t_ext")},
                {QStringLiteral("type"), QStringLiteral("Timer")},
                {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                {QStringLiteral("properties"), QJsonObject{
                    {QStringLiteral("timerMode"), TimerMode::ExternalRemaining},
                    {QStringLiteral("sourceTimeoutMs"), 5000},
                    {QStringLiteral("timeFormat"), QStringLiteral("HH:mm:ss")},
                }},
            },
        };
        RuntimeSurface surface;
        surface.build(project);
        RuntimeContext *ctx = surface.context();
        ctx->setClock([&] { return nowMs; });
        ctx->setActive(true);
        auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_ext")));
        QVERIFY(timer);
        QSignalSpy expSpy(timer, &TimerWidget::expired);

        // Before valid sample displays --:--:--
        QCOMPARE(timer->formattedReadout(), QStringLiteral("--:--:--"));

        // First sample 0 does NOT fire
        timer->onExternalSample(0, DataQuality::Current, QStringLiteral("s1"), 1, nowMs);
        QCOMPARE(expSpy.count(), 0);

        // 5 -> 1 -> 0 fires ONCE
        timer->onExternalSample(5, DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 100);
        timer->onExternalSample(1, DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 200);
        QCOMPARE(expSpy.count(), 0);
        timer->onExternalSample(0, DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 300);
        QCOMPARE(expSpy.count(), 1);

        // Repeated 0 -> 0 does NOT repeat
        timer->onExternalSample(0, DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 400);
        QCOMPARE(expSpy.count(), 1);

        // Invalid / NaN / negative disarms
        timer->onExternalSample(60, DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 500);
        timer->onExternalSample(std::numeric_limits<double>::quiet_NaN(), DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 600);
        timer->onExternalSample(0, DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 700);
        QCOMPARE(expSpy.count(), 1);

        timer->onExternalSample(60, DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 800);
        timer->onExternalSample(-1, DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 900);
        timer->onExternalSample(0, DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 1000);
        QCOMPARE(expSpy.count(), 1);

        // 0 -> 60 -> 0 re-arms and fires once
        timer->onExternalSample(60, DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 1100);
        timer->onExternalSample(0, DataQuality::Current, QStringLiteral("s1"), 1, nowMs + 1200);
        QCOMPARE(expSpy.count(), 2);
        surface.clear();
    }

    void timerExpirationCallbacksAndFaults()
    {
        QTemporaryDir auditDir;
        QVERIFY(auditDir.isValid());
        qint64 nowMs = 1000;

        // 1. No-point-table sendCommand serial text STOP\r\n delivered on FakeLink
        {
            Project project;
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("serial1")},
                    {QStringLiteral("type"), QStringLiteral("SerialConfigCard")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 200}, {QStringLiteral("h"), 80},
                    {QStringLiteral("properties"), QJsonObject{}},
                },
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("t_stop")},
                    {QStringLiteral("type"), QStringLiteral("Timer")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 90}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("timerMode"), TimerMode::Countdown},
                        {QStringLiteral("durationSeconds"), 2},
                    }},
                },
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("btn_done")},
                    {QStringLiteral("type"), QStringLiteral("PushButton")},
                    {QStringLiteral("x"), 260}, {QStringLiteral("y"), 90}, {QStringLiteral("w"), 100}, {QStringLiteral("h"), 40},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("text"), QStringLiteral("Done")},
                        {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: value
                        {QStringLiteral("commandTargetId"), QStringLiteral("serial1")},
                        {QStringLiteral("command"), QStringLiteral("BTN_OK")},
                        {QStringLiteral("commandNewline"), QStringLiteral("\\n")},
                    }},
                },
            };
            project.logic = QJsonObject{
                {QStringLiteral("points"), QJsonArray{
                    QJsonObject{{QStringLiteral("name"), QStringLiteral("done_flag")}, {QStringLiteral("initialValue"), 0}},
                }},
                {QStringLiteral("rules"), QJsonArray{
                    QJsonObject{
                        {QStringLiteral("id"), QStringLiteral("r_stop")},
                        {QStringLiteral("name"), QStringLiteral("Stop on expire")},
                        {QStringLiteral("trigger"), AutomationTrigger::TimerExpired},
                        {QStringLiteral("timerWidgetId"), QStringLiteral("t_stop")},
                        {QStringLiteral("actions"), QJsonArray{
                            QJsonObject{
                                {QStringLiteral("kind"), AutomationActionKind::SendCommand},
                                {QStringLiteral("commandSpec"), QJsonObject{
                                    {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: value
                                    {QStringLiteral("commandTargetId"), QStringLiteral("serial1")},
                                    {QStringLiteral("command"), QStringLiteral("STOP")},
                                    {QStringLiteral("commandNewline"), QStringLiteral("\\r\\n")},
                                }},
                            },
                            QJsonObject{
                                {QStringLiteral("kind"), AutomationActionKind::SetParameter},
                                {QStringLiteral("target"), QStringLiteral("done_flag")},
                                {QStringLiteral("expression"), QStringLiteral("1")},
                            },
                            QJsonObject{
                                {QStringLiteral("kind"), AutomationActionKind::TriggerButton},
                                {QStringLiteral("target"), QStringLiteral("btn_done")},
                            },
                        }},
                    },
                }},
            };

            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setDeploymentDir(auditDir.path());
            ctx->setClock([&] { return nowMs; });
            TimerFakeLink link;
            ctx->hub()->addLink(&link, QStringLiteral("serial1"));
            ctx->setActive(true);
            auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_stop")));
            QVERIFY(timer);
            QVERIFY(timer->start(false));
            nowMs += 2000;
            ctx->tickTimers();
            QCOMPARE(timer->phase(), TimerWidget::Phase::Expired);
            QVERIFY2(link.sent.contains(QByteArray("STOP\r\n")), qPrintable(QString::number(link.sent.size())));
            QVERIFY(link.sent.contains(QByteArray("BTN_OK\n")));
            QCOMPARE(ctx->projectData()->sample(QStringLiteral("done_flag")).value.toDouble(), 1.0);
            ctx->hub()->removeLink(&link);
            surface.clear();
        }

        // 2. Modbus FC06 sendCommand + CAN one-shot cycleMs == 0 forced
        {
            const QJsonObject mbSpec{
                {QStringLiteral("commandMode"), QStringLiteral("Modbus")},
                {QStringLiteral("commandTargetId"), QStringLiteral("tcp1")},
                {QStringLiteral("mbSlave"), 1},
                {QStringLiteral("mbFunc"), QStringLiteral("06 写单寄存器")}, // i18n: value
                {QStringLiteral("mbAddress"), 100},
                {QStringLiteral("mbDataType"), QStringLiteral("uint16")},
                {QStringLiteral("mbValue"), QStringLiteral("42")},
            };
            const CommandResult mbRes = encodeAutomationCommandSpec(mbSpec);
            QVERIFY2(mbRes.command.has_value(), qPrintable(mbRes.error));
            QCOMPARE(mbRes.command->kind, EncodedCommand::Kind::Modbus);
            QCOMPARE(mbRes.command->modbus.func, 0x06);
            QCOMPARE(mbRes.command->modbus.address, 100);
            QCOMPARE(mbRes.command->modbus.value, 42);

            const QJsonObject canSpec{
                {QStringLiteral("commandMode"), QStringLiteral("CAN")},
                {QStringLiteral("commandTargetId"), QStringLiteral("can1")},
                {QStringLiteral("canId"), QStringLiteral("0x123")},
                {QStringLiteral("command"), QStringLiteral("01 02 03")},
            };
            const CommandResult canRes = encodeAutomationCommandSpec(canSpec);
            QVERIFY2(canRes.command.has_value(), qPrintable(canRes.error));
            QCOMPARE(canRes.command->kind, EncodedCommand::Kind::Can);
            QCOMPARE(canRes.command->can.cycleMs, std::optional<int>(0));

            // Summary helper coverage
            QVERIFY(summarizeAutomationCommandSpec(mbSpec).contains(QStringLiteral("FC06 @ 100 = 42")));
            QVERIFY(summarizeAutomationCommandSpec(QJsonObject{
                {QStringLiteral("commandMode"), QStringLiteral("SCPI")},
                {QStringLiteral("commandTargetId"), QStringLiteral("psu1")},
                {QStringLiteral("scpiCommand"), QJsonObject{{QStringLiteral("command"), QStringLiteral(":OUTP OFF")}}},
            }).contains(QStringLiteral(":OUTP OFF")));

            // automationCommandSpecProblem rejects incompatible sendFrameTemplateId
            QJsonObject templates;
            templates.insert(QStringLiteral("hex_tpl"),
                             FrameTemplates::Entry{QStringLiteral("HexFrame"), {QStringLiteral("hex"), {}}, {}}.toJson());
            const QJsonObject incompatibleSpec{
                {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: value
                {QStringLiteral("commandTargetId"), QStringLiteral("serial1")},
                {QStringLiteral("command"), QStringLiteral("PING")},
                {QStringLiteral("sendFrameTemplateId"), QStringLiteral("hex_tpl")},
            };
            const QString compatProblem = automationCommandSpecProblem(incompatibleSpec, templates);
            QVERIFY2(!compatProblem.isEmpty(), "Expected incompatible frame template to be rejected");

            // CommandSpecDialog preserves lossless mbValue 0 and false (never turns into "1")
            const auto checkDialogMbValue = [](const QJsonValue &initialVal, const QString &expectedText) {
                Project draft;
                QJsonObject mbCard{
                    {QStringLiteral("id"), QStringLiteral("tcp1")},
                    {QStringLiteral("type"), QStringLiteral("TcpConfigCard")},
                    {QStringLiteral("properties"), QJsonObject{{QStringLiteral("title"), QStringLiteral("PLC")}}},
                };
                draft.widgets = QJsonArray{mbCard};
                const QJsonObject spec{
                    {QStringLiteral("commandMode"), QStringLiteral("Modbus")},
                    {QStringLiteral("commandTargetId"), QStringLiteral("tcp1")},
                    {QStringLiteral("mbSlave"), 1},
                    {QStringLiteral("mbFunc"), QStringLiteral("06 写单寄存器")}, // i18n: value
                    {QStringLiteral("mbAddress"), 100},
                    {QStringLiteral("mbDataType"), QStringLiteral("uint16")},
                    {QStringLiteral("mbValue"), initialVal},
                };
                QWidget host;
                host.resize(800, 600);
                host.show();
                QApplication::processEvents();
                QString observed;
                bool found = false;
                auto *closer = new QTimer(&host);
                closer->setInterval(20);
                int attempts = 0;
                QObject::connect(closer, &QTimer::timeout, &host, [&] {
                    auto *dlg = host.findChild<AppDialog *>(QStringLiteral("automationCommandSpecDialog"));
                    if (!dlg)
                        dlg = qobject_cast<AppDialog *>(QApplication::activeModalWidget());
                    if (!dlg) {
                        for (QWidget *w : QApplication::allWidgets()) {
                            if (w->objectName() == QLatin1String("automationCommandSpecDialog")) {
                                dlg = qobject_cast<AppDialog *>(w);
                                break;
                            }
                        }
                    }
                    if (!dlg && ++attempts < 100)
                        return;
                    closer->stop();
                    if (!dlg)
                        return;
                    found = true;
                    if (auto *edit = dlg->findChild<QLineEdit *>(QStringLiteral("commandSpecMbValue")))
                        observed = edit->text();
                    dlg->accept();
                });
                closer->start();
                const auto edited = editAutomationCommandSpec(spec, draft, &host);
                closer->stop();
                host.hide();
                QVERIFY(found);
                QCOMPARE(observed, expectedText);
                QVERIFY(edited.has_value());
                QCOMPARE(edited->value(QStringLiteral("mbValue")).toString(), expectedText);
            };
            checkDialogMbValue(0, QStringLiteral("0"));
            checkDialogMbValue(false, QStringLiteral("0"));
        }

        // 3. Action failure -> Phase::Fault, halts autoRepeat, logs timer.fault, emits faultOccurred
        {
            nowMs = 1000;
            Project project;
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("t_fault")},
                    {QStringLiteral("type"), QStringLiteral("Timer")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("timerMode"), TimerMode::Countdown},
                        {QStringLiteral("durationSeconds"), 2},
                        {QStringLiteral("autoRepeat"), true},
                    }},
                },
            };
            project.logic = QJsonObject{
                {QStringLiteral("rules"), QJsonArray{
                    QJsonObject{
                        {QStringLiteral("id"), QStringLiteral("r_bad")},
                        {QStringLiteral("name"), QStringLiteral("Bad target rule")},
                        {QStringLiteral("trigger"), AutomationTrigger::TimerExpired},
                        {QStringLiteral("timerWidgetId"), QStringLiteral("t_fault")},
                        {QStringLiteral("actions"), QJsonArray{
                            QJsonObject{
                                {QStringLiteral("kind"), AutomationActionKind::SendCommand},
                                {QStringLiteral("commandSpec"), QJsonObject{
                                    {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: value
                                    {QStringLiteral("commandTargetId"), QStringLiteral("missing_serial")},
                                    {QStringLiteral("command"), QStringLiteral("STOP")},
                                }},
                            },
                        }},
                    },
                }},
            };
            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setDeploymentDir(auditDir.path());
            ctx->setClock([&] { return nowMs; });
            ctx->setActive(true);
            auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_fault")));
            QVERIFY(timer);
            QSignalSpy faultSpy(timer, &TimerWidget::faultOccurred);
            QVERIFY(timer->start(false));
            nowMs += 2000;
            ctx->tickTimers();
            QCOMPARE(timer->phase(), TimerWidget::Phase::Fault);
            QVERIFY(faultSpy.count() >= 1);

            // autoRepeat halted: further ticks do not resume or fire again
            nowMs += 10000;
            ctx->tickTimers();
            QCOMPARE(timer->phase(), TimerWidget::Phase::Fault);

            bool foundFaultAudit = false;
            if (ctx->auditStore()) {
                ctx->auditStore()->flush();
                for (const auto &rec : AuditStore::queryLogs(ctx->auditStore()->dbPath())) {
                    if (rec.actionKind == QLatin1String("timer.fault"))
                        foundFaultAudit = true;
                }
            }
            QVERIFY(foundFaultAudit);
            surface.clear();
        }
    }

    void timerRbacElevationAndSelfCheckIsolation()
    {
        QTemporaryDir auditDir;
        QVERIFY(auditDir.isValid());
        qint64 nowMs = 1000;

        // 1. RBAC elevation-of-privilege defense
        {
            RuntimePolicy policy;
            policy.accessControl.enabled = true;
            policy.accessControl.defaultRole = AccessRole::Operator;
            policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("1234")));
            Project project;
            project.runtimePolicy = policy.toJson();
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("t_rbac")},
                    {QStringLiteral("type"), QStringLiteral("Timer")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("timerMode"), TimerMode::Countdown},
                        {QStringLiteral("durationSeconds"), 5},
                        {QStringLiteral("requiredRole"), QStringLiteral("operator")},
                    }},
                },
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("btn_eng")},
                    {QStringLiteral("type"), QStringLiteral("PushButton")},
                    {QStringLiteral("x"), 260}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 100}, {QStringLiteral("h"), 40},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("text"), QStringLiteral("HV Off")},
                        {QStringLiteral("requiredRole"), QStringLiteral("engineer")},
                    }},
                },
            };
            project.logic = QJsonObject{
                {QStringLiteral("rules"), QJsonArray{
                    QJsonObject{
                        {QStringLiteral("id"), QStringLiteral("r_priv")},
                        {QStringLiteral("name"), QStringLiteral("Trigger engineer button")},
                        {QStringLiteral("trigger"), AutomationTrigger::TimerExpired},
                        {QStringLiteral("timerWidgetId"), QStringLiteral("t_rbac")},
                        {QStringLiteral("actions"), QJsonArray{
                            QJsonObject{
                                {QStringLiteral("kind"), AutomationActionKind::TriggerButton},
                                {QStringLiteral("target"), QStringLiteral("btn_eng")},
                            },
                        }},
                    },
                }},
            };
            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setDeploymentDir(auditDir.path());
            ctx->setClock([&] { return nowMs; });
            ctx->setActive(true);
            QCOMPARE(ctx->effectiveTimerRequiredRole(QStringLiteral("t_rbac"), AccessRole::Operator),
                     AccessRole::Engineer);
            bool promptCalled = false;
            AccessRole promptedRole = AccessRole::Operator;
            ctx->accessController()->setPromptHandlerForTest([&](AccessRole required, const QString &) {
                promptCalled = true;
                promptedRole = required;
                return std::nullopt;
            });
            auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_rbac")));
            QVERIFY(timer);
            // User-initiated start as operator must trigger Engineer PIN check and deny when cancelled
            QVERIFY(!timer->start(true));
            QVERIFY(promptCalled);
            QCOMPARE(promptedRole, AccessRole::Engineer);
            QCOMPARE(timer->phase(), TimerWidget::Phase::Idle);
            surface.clear();
        }

        // 1b. RBAC elevation via setParameter action when timer has empty requiredRole
        {
            RuntimePolicy policy;
            policy.accessControl.enabled = true;
            policy.accessControl.defaultRole = AccessRole::Operator;
            policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("1234")));
            Project project;
            project.runtimePolicy = policy.toJson();
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("t_param_rbac")},
                    {QStringLiteral("type"), QStringLiteral("Timer")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("timerMode"), TimerMode::Countdown},
                        {QStringLiteral("durationSeconds"), 5},
                        {QStringLiteral("requiredRole"), QString()},
                    }},
                },
            };
            project.logic = QJsonObject{
                {QStringLiteral("points"), QJsonArray{
                    QJsonObject{{QStringLiteral("name"), QStringLiteral("setpoint")}, {QStringLiteral("initialValue"), 0}},
                }},
                {QStringLiteral("rules"), QJsonArray{
                    QJsonObject{
                        {QStringLiteral("id"), QStringLiteral("r_set_param")},
                        {QStringLiteral("name"), QStringLiteral("Set parameter on expire")},
                        {QStringLiteral("trigger"), AutomationTrigger::TimerExpired},
                        {QStringLiteral("timerWidgetId"), QStringLiteral("t_param_rbac")},
                        {QStringLiteral("actions"), QJsonArray{
                            QJsonObject{
                                {QStringLiteral("kind"), AutomationActionKind::SetParameter},
                                {QStringLiteral("target"), QStringLiteral("setpoint")},
                                {QStringLiteral("expression"), QStringLiteral("1")},
                            },
                        }},
                    },
                }},
            };
            RuntimeSurface surface;
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setDeploymentDir(auditDir.path());
            ctx->setClock([&] { return nowMs; });
            ctx->setActive(true);
            QCOMPARE(ctx->effectiveTimerRequiredRole(QStringLiteral("t_param_rbac"), AccessRole::Operator),
                     AccessRole::Engineer);
            bool promptCalled = false;
            AccessRole promptedRole = AccessRole::Operator;
            ctx->accessController()->setPromptHandlerForTest([&](AccessRole required, const QString &) {
                promptCalled = true;
                promptedRole = required;
                return std::nullopt;
            });
            auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_param_rbac")));
            QVERIFY(timer);
            QVERIFY(!timer->start(true));
            QVERIFY(promptCalled);
            QCOMPARE(promptedRole, AccessRole::Engineer);
            QCOMPARE(timer->phase(), TimerWidget::Phase::Idle);
            surface.clear();
        }

        // 2. SelfCheck isolation: autoStart = true timer must NOT tick or fire
        {
            Project project;
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("t_sc")},
                    {QStringLiteral("type"), QStringLiteral("Timer")},
                    {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                    {QStringLiteral("properties"), QJsonObject{
                        {QStringLiteral("timerMode"), TimerMode::Countdown},
                        {QStringLiteral("durationSeconds"), 1},
                        {QStringLiteral("autoStart"), true},
                    }},
                },
            };
            RuntimeSurface surface;
            surface.context()->setRuntimeMode(RuntimeContext::RuntimeMode::SelfCheck);
            surface.build(project);
            RuntimeContext *ctx = surface.context();
            ctx->setClock([&] { return nowMs; });
            ctx->setActive(true);
            auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_sc")));
            QVERIFY(timer);
            QSignalSpy expSpy(timer, &TimerWidget::expired);
            QCOMPARE(timer->phase(), TimerWidget::Phase::Idle);
            nowMs += 5000;
            ctx->tickTimers();
            QCOMPARE(timer->phase(), TimerWidget::Phase::Idle);
            QCOMPARE(expSpy.count(), 0);
            surface.clear();
        }
    }

    void timerResponsiveLayoutAndDurationDialogGeometry()
    {
        Project project;
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("t_geom")},
                {QStringLiteral("type"), QStringLiteral("Timer")},
                {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132},
                {QStringLiteral("properties"), QJsonObject{
                    {QStringLiteral("title"), QStringLiteral("老化计时")},
                    {QStringLiteral("timerMode"), TimerMode::Countdown},
                    {QStringLiteral("durationSeconds"), 3661},
                    {QStringLiteral("editableInRuntime"), true},
                    {QStringLiteral("showControls"), true},
                    {QStringLiteral("showProgress"), true},
                }},
            },
        };
        RuntimeSurface surface;
        surface.build(project);
        RuntimeContext *ctx = surface.context();
        ctx->setActive(true);
        auto *timer = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("t_geom")));
        QVERIFY(timer);
        QWidget host;
        host.resize(640, 480);
        timer->setParent(&host);
        host.show();
        timer->show();

        const QList<QSize> tiers = {QSize(248, 132), QSize(160, 80), QSize(128, 56)};
        for (const QSize &sz : tiers) {
            timer->resize(sz);
            QApplication::processEvents();
            const QRect bounds = timer->rect();
            for (QWidget *child : timer->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) {
                if (!child->isVisible())
                    continue;
                const QRect g = child->geometry();
                QVERIFY2(g.width() > 0 && g.height() > 0,
                         qPrintable(QStringLiteral("Non-positive geometry at %1x%2 for %3")
                                        .arg(sz.width()).arg(sz.height()).arg(child->objectName())));
                QVERIFY2(g.left() >= bounds.left() - 1 && g.top() >= bounds.top() - 1 &&
                             g.right() <= bounds.right() + 1 && g.bottom() <= bounds.bottom() + 1,
                         qPrintable(QStringLiteral("Clipped child %1 at %2x%3: %4,%5 %6x%7")
                                        .arg(child->objectName()).arg(sz.width()).arg(sz.height())
                                        .arg(g.x()).arg(g.y()).arg(g.width()).arg(g.height())));
            }
        }
        timer->resize(QSize(248, 132));
        QApplication::processEvents();

        // Verify timerDurationEditDialog layout (all 3 spinboxes, quick pills, accept button visible & non-overlapping)
        bool inspected = false;
        QString dialogErr;
        QTimer::singleShot(0, timer, [&] {
            QApplication::processEvents();
            AppDialog *dlg = host.findChild<AppDialog *>(QStringLiteral("timerDurationEditDialog"));
            if (!dlg)
                dlg = timer->findChild<AppDialog *>(QStringLiteral("timerDurationEditDialog"));
            if (!dlg)
                dlg = qobject_cast<AppDialog *>(QApplication::activeModalWidget());
            if (!dlg) {
                dialogErr = QStringLiteral("timerDurationEditDialog not found");
                return;
            }
            const auto closeGuard = qScopeGuard([dlg] { dlg->reject(); });
            inspected = true;
            auto *hSpin = dlg->findChild<QSpinBox *>(QStringLiteral("timerEditHoursSpin"));
            auto *mSpin = dlg->findChild<QSpinBox *>(QStringLiteral("timerEditMinutesSpin"));
            auto *sSpin = dlg->findChild<QSpinBox *>(QStringLiteral("timerEditSecondsSpin"));
            if (!hSpin || !mSpin || !sSpin) {
                dialogErr = QStringLiteral("Missing duration spinboxes");
                return;
            }
            const QRect hr = hSpin->geometry();
            const QRect mr = mSpin->geometry();
            const QRect sr = sSpin->geometry();
            if (!hSpin->isVisible() || !mSpin->isVisible() || !sSpin->isVisible()) {
                dialogErr = QStringLiteral("Duration spinbox not visible");
                return;
            }
            if (hr.intersects(mr) || mr.intersects(sr) || hr.intersects(sr)) {
                dialogErr = QStringLiteral("Duration spinboxes overlap");
                return;
            }
            if (QPushButton *yes = dlg->yesButton()) {
                if (!yes->isVisible()) {
                    dialogErr = QStringLiteral("Accept button not visible");
                    return;
                }
                const QRect yesRect(yes->mapTo(dlg, QPoint(0, 0)), yes->size());
                if (!dlg->rect().contains(yesRect)) {
                    dialogErr = QStringLiteral("Accept button clipped outside dialog");
                    return;
                }
            } else {
                dialogErr = QStringLiteral("Missing accept button");
                return;
            }
            if (dlg->findChildren<QPushButton *>().size() < 5)
                dialogErr = QStringLiteral("Expected at least 5 quick-adjust pills");
        });
        timer->openDurationEditDialog();
        QVERIFY2(inspected, qPrintable(dialogErr));
        QVERIFY2(dialogErr.isEmpty(), qPrintable(dialogErr));
        timer->setParent(nullptr);
        surface.clear();
    }
};

int main(int argc, char *argv[])
{
#ifdef Q_OS_WIN
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto comGuard = qScopeGuard([comHr]() {
        if (SUCCEEDED(comHr))
            CoUninitialize();
    });
#endif

    QApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    TestV018AdsSequencer tc;
    QTEST_SET_MAIN_SOURCE_PATH

    QStringList args = QCoreApplication::arguments();
    bool hasOutputFlag = false;
    for (int i = 1; i < args.size(); ++i) {
        if (args.at(i) == QLatin1String("-o")) {
            hasOutputFlag = true;
            break;
        }
    }

    QTemporaryDir logDir;
    QString logFilePath;
    if (!hasOutputFlag && logDir.isValid()) {
        logFilePath = logDir.filePath(QStringLiteral("qtest.log"));
        args << QStringLiteral("-o") << (logFilePath + QStringLiteral(",txt"));
    }

    const int rc = QTest::qExec(&tc, args);

    if (!logFilePath.isEmpty()) {
        QFile logFile(logFilePath);
        if (logFile.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = logFile.readAll();
            if (!bytes.isEmpty()) {
                const size_t written = std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
                std::fflush(stdout);
#ifdef _WIN32
                if (written < size_t(bytes.size())) {
                    const char *ptr = bytes.constData() + written;
                    size_t rem = size_t(bytes.size()) - written;
                    while (rem > 0) {
                        const unsigned int chunk = static_cast<unsigned int>(std::min<size_t>(rem, 65536));
                        const int n = _write(_fileno(stdout), ptr, chunk);
                        if (n <= 0)
                            break;
                        ptr += n;
                        rem -= size_t(n);
                    }
                }
#else
                Q_UNUSED(written);
#endif
            }
        }
    }

    return rc;
}

#include "tst_v018_ads_sequencer.moc"
