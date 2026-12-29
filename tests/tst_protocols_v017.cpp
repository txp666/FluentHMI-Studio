#include "comm/mc/mc_client.h"
#include "comm/plugin/provider_host.h"
#include "comm/scpi/scpi_client.h"
#include "core/binding.h"
#include "core/command_encoder.h"
#include "core/industrial_catalog.h"
#include "core/mc_protocol.h"
#include "core/project.h"
#include "core/project_logic.h"
#include "core/scpi.h"
#include "core/sidecar_plugin.h"
#include "core/widget_meta.h"
#include "core/widget_pack.h"
#include "player/player_window.h"
#include "runtime/audit_store.h"
#include "runtime/comm_diagnostics.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/fault_recorder.h"
#include "runtime/project_data.h"
#include "runtime/runtime_context.h"
#include "runtime/runtime_surface.h"
#include "runtime/widgets/display_widgets.h"
#include "runtime/widgets/industrial_widget.h"
#include "runtime/widgets/vision_widget.h"
#include "studio/designer_page.h"
#include "studio/export_service.h"
#include "studio/preview_page.h"
#include "studio/update_controller.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QIODevice>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QScopeGuard>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtCore/QtEndian>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <QtTest/QtTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>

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

bool widgetHasLabelContaining(const QWidget *w, const QString &needle)
{
    if (!w)
        return false;
    for (const QLabel *lbl : w->findChildren<QLabel *>()) {
        if (lbl->text().contains(needle))
            return true;
    }
    return false;
}

bool writeTextFile(const QString &path, const QByteArray &content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(content) == content.size();
}

bool copyDirRecursive(const QString &srcDir, const QString &dstDir)
{
    QDir src(srcDir);
    if (!src.exists())
        return false;
    QDir dst(dstDir);
    if (!dst.exists() && !dst.mkpath(QStringLiteral(".")))
        return false;
    for (const QFileInfo &fi : src.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (fi.fileName() == QLatin1String("__pycache__"))
            continue;
        const QString target = dst.filePath(fi.fileName());
        if (fi.isDir()) {
            if (!copyDirRecursive(fi.absoluteFilePath(), target))
                return false;
        } else {
            QFile::remove(target);
            if (!QFile::copy(fi.absoluteFilePath(), target))
                return false;
            QFile::setPermissions(target, fi.permissions());
        }
    }
    return true;
}

quint16 readLe16(const char *p)
{
    return quint16(static_cast<quint8>(p[0])) | (quint16(static_cast<quint8>(p[1])) << 8);
}

quint32 readLe24(const char *p)
{
    return quint32(static_cast<quint8>(p[0])) | (quint32(static_cast<quint8>(p[1])) << 8) |
           (quint32(static_cast<quint8>(p[2])) << 16);
}

void appendLe16(QByteArray &buf, quint16 v)
{
    buf.append(static_cast<char>(v & 0xFF));
    buf.append(static_cast<char>((v >> 8) & 0xFF));
}

QByteArray hexAscii(quint32 v, int width)
{
    return QByteArray::number(v, 16).toUpper().rightJustified(width, '0');
}

// ---------------------------------------------------------------------------
// In-process mock Mitsubishi MELSEC 3E PLC server (supports BOTH 3E Binary & 3E ASCII)
// ---------------------------------------------------------------------------
class MockMelsecServer : public QObject
{
    Q_OBJECT

  public:
    explicit MockMelsecServer(bool asciiMode, QObject *parent = nullptr) : QObject(parent), m_ascii(asciiMode)
    {
        connect(&m_server, &QTcpServer::newConnection, this, &MockMelsecServer::onNewConnection);
    }

    bool start() { return m_server.listen(QHostAddress::LocalHost, 0); }
    quint16 port() const { return m_server.serverPort(); }
    int acceptedConnections() const { return m_acceptedConnections; }

    void setWord(quint8 devCode, quint32 addr, quint16 val) { m_words[{devCode, addr}] = val; }
    quint16 word(quint8 devCode, quint32 addr) const { return m_words.value({devCode, addr}, 0); }

    void setBit(quint8 devCode, quint32 addr, bool val) { m_bits[{devCode, addr}] = val; }
    bool bit(quint8 devCode, quint32 addr) const { return m_bits.value({devCode, addr}, false); }

    void setForcedEndCode(quint16 code) { m_forcedEndCode = code; }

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
    static quint8 asciiCodeToBinary(const QByteArray &ascii2, bool *isHexOut)
    {
        const QString s = QString::fromLatin1(ascii2);
        for (const Mc::DeviceSpec &spec : Mc::deviceSpecs()) {
            if (spec.asciiCode == s) {
                if (isHexOut)
                    *isHexOut = spec.isHexAddress;
                return spec.code;
            }
        }
        return 0;
    }

    void handleData(QTcpSocket *sock)
    {
        QByteArray &buf = m_buffers[sock];
        buf.append(sock->readAll());
        while (true) {
            if (m_ascii) {
                if (buf.size() < 18)
                    return;
                Q_ASSERT(buf.left(4) == "5000");
                bool ok = false;
                const int dataLen = buf.mid(14, 4).toInt(&ok, 16);
                if (!ok || buf.size() < 18 + dataLen)
                    return;
                const QByteArray frame = buf.left(18 + dataLen);
                buf.remove(0, 18 + dataLen);
                processAsciiFrame(sock, frame);
            } else {
                if (buf.size() < 9)
                    return;
                Q_ASSERT(static_cast<quint8>(buf.at(0)) == 0x50 && static_cast<quint8>(buf.at(1)) == 0x00);
                const quint16 dataLen = readLe16(buf.constData() + 7);
                if (buf.size() < 9 + dataLen)
                    return;
                const QByteArray frame = buf.left(9 + dataLen);
                buf.remove(0, 9 + dataLen);
                processBinaryFrame(sock, frame);
            }
        }
    }

    void processBinaryFrame(QTcpSocket *sock, const QByteArray &frame)
    {
        // Header: 9 bytes. Body starts at offset 9:
        // timer(2) cmd(2) subcmd(2) addr(3) devCode(1) count(2) [payload...]
        const quint16 cmd = readLe16(frame.constData() + 11);
        const quint16 subcmd = readLe16(frame.constData() + 13);
        const quint32 startAddr = readLe24(frame.constData() + 15);
        const quint8 devCode = static_cast<quint8>(frame.at(18));
        const quint16 count = readLe16(frame.constData() + 19);

        QByteArray respPayload;
        quint16 endCode = m_forcedEndCode;
        if (endCode == 0) {
            if (cmd == 0x0401 && subcmd == 0x0000) {
                for (quint16 i = 0; i < count; ++i)
                    appendLe16(respPayload, word(devCode, startAddr + i));
            } else if (cmd == 0x0401 && subcmd == 0x0001) {
                for (quint16 i = 0; i < count; i += 2) {
                    quint8 b = bit(devCode, startAddr + i) ? 0x10 : 0x00;
                    if (i + 1 < count && bit(devCode, startAddr + i + 1))
                        b |= 0x01;
                    respPayload.append(static_cast<char>(b));
                }
            } else if (cmd == 0x1401 && subcmd == 0x0000) {
                const char *data = frame.constData() + 21;
                for (quint16 i = 0; i < count; ++i)
                    setWord(devCode, startAddr + i, readLe16(data + i * 2));
            } else if (cmd == 0x1401 && subcmd == 0x0001) {
                const char *data = frame.constData() + 21;
                for (quint16 i = 0; i < count; ++i) {
                    const quint8 b = static_cast<quint8>(data[i / 2]);
                    const bool v = ((i % 2 == 0) ? ((b >> 4) & 0x0F) : (b & 0x0F)) != 0;
                    setBit(devCode, startAddr + i, v);
                }
            } else {
                endCode = 0xC059;
            }
        }

        QByteArray resp;
        resp.append(static_cast<char>(0xD0));
        resp.append(static_cast<char>(0x00));
        resp.append(frame.mid(2, 5)); // net, pc, io(2), station
        appendLe16(resp, quint16(2 + respPayload.size()));
        appendLe16(resp, endCode);
        resp.append(respPayload);
        sock->write(resp);
        sock->flush();
    }

    void processAsciiFrame(QTcpSocket *sock, const QByteArray &frame)
    {
        // Header: 18 chars. Body starts at 18:
        // timer(4) cmd(4) subcmd(4) devCode(2) addr(6) count(4) [payload...]
        const quint16 cmd = quint16(frame.mid(22, 4).toUInt(nullptr, 16));
        const quint16 subcmd = quint16(frame.mid(26, 4).toUInt(nullptr, 16));
        bool isHex = false;
        const quint8 devCode = asciiCodeToBinary(frame.mid(30, 2), &isHex);
        const quint32 startAddr = frame.mid(32, 6).toUInt(nullptr, isHex ? 16 : 10);
        const quint16 count = quint16(frame.mid(38, 4).toUInt(nullptr, 16));

        QByteArray respPayload;
        quint16 endCode = m_forcedEndCode;
        if (endCode == 0) {
            if (cmd == 0x0401 && subcmd == 0x0000) {
                for (quint16 i = 0; i < count; ++i)
                    respPayload.append(hexAscii(word(devCode, startAddr + i), 4));
            } else if (cmd == 0x0401 && subcmd == 0x0001) {
                for (quint16 i = 0; i < count; ++i)
                    respPayload.append(bit(devCode, startAddr + i) ? '1' : '0');
            } else if (cmd == 0x1401 && subcmd == 0x0000) {
                const QByteArray payload = frame.mid(42);
                for (quint16 i = 0; i < count; ++i)
                    setWord(devCode, startAddr + i, quint16(payload.mid(i * 4, 4).toUInt(nullptr, 16)));
            } else if (cmd == 0x1401 && subcmd == 0x0001) {
                const QByteArray payload = frame.mid(42);
                for (quint16 i = 0; i < count; ++i)
                    setBit(devCode, startAddr + i, payload.at(i) == '1');
            } else {
                endCode = 0xC059;
            }
        }

        QByteArray resp;
        resp.append("D000", 4);
        resp.append(frame.mid(4, 10)); // net(2) pc(2) io(4) station(2)
        resp.append(hexAscii(quint32(4 + respPayload.size()), 4));
        resp.append(hexAscii(endCode, 4));
        resp.append(respPayload);
        sock->write(resp);
        sock->flush();
    }

    QHash<QTcpSocket *, QByteArray> m_buffers;
    QHash<QPair<quint8, quint32>, quint16> m_words;
    QHash<QPair<quint8, quint32>, bool> m_bits;
    QTcpServer m_server;
    bool m_ascii = false;
    int m_acceptedConnections = 0;
    quint16 m_forcedEndCode = 0;
};

// ---------------------------------------------------------------------------
// In-process mock Zero-VISA SCPI TCP instrument
// ---------------------------------------------------------------------------
class MockScpiInstrument : public QObject
{
    Q_OBJECT

  public:
    explicit MockScpiInstrument(QObject *parent = nullptr) : QObject(parent)
    {
        connect(&m_server, &QTcpServer::newConnection, this, &MockScpiInstrument::onNewConnection);
    }

    bool start() { return m_server.listen(QHostAddress::LocalHost, 0); }
    quint16 port() const { return m_server.serverPort(); }
    int acceptedConnections() const { return m_acceptedConnections; }

    QString idnReply = QStringLiteral("Keysight,DSOX1204G,MY12345678,02.12");
    QByteArray voltReply = QByteArrayLiteral("12.345");
    QByteArray wavBlockPayload; // raw 2000-byte binary payload
    QByteArray nextSystErr = QByteArrayLiteral("+0,\"No error\"");
    QStringList receivedCommands;
    double lastSetVoltage = 0.0;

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
    void handleData(QTcpSocket *sock)
    {
        QByteArray &buf = m_buffers[sock];
        buf.append(sock->readAll());
        while (true) {
            const qsizetype nl = buf.indexOf('\n');
            if (nl < 0)
                return;
            QByteArray line = buf.left(nl);
            buf.remove(0, nl + 1);
            while (line.endsWith('\r'))
                line.chop(1);
            const QString cmd = QString::fromUtf8(line).trimmed();
            if (cmd.isEmpty())
                continue;
            receivedCommands.append(cmd);

            if (cmd == QLatin1String("*IDN?")) {
                sock->write(idnReply.toUtf8() + '\n');
            } else if (cmd == QLatin1String(":MEAS:VOLT:DC?")) {
                sock->write(voltReply + '\n');
            } else if (cmd == QLatin1String(":WAV:DATA?")) {
                const QByteArray lenStr = QByteArray::number(wavBlockPayload.size());
                QByteArray resp;
                resp.append('#');
                resp.append(QByteArray::number(lenStr.size()));
                resp.append(lenStr);
                resp.append(wavBlockPayload);
                resp.append('\n');
                sock->write(resp);
            } else if (cmd == QLatin1String("SYST:ERR?")) {
                sock->write(nextSystErr + '\n');
            } else if (cmd.startsWith(QLatin1String(":SOUR:VOLT "))) {
                bool ok = false;
                const double v = cmd.mid(11).trimmed().toDouble(&ok);
                if (ok) {
                    lastSetVoltage = v;
                    if (v < 0.0 || v > 30.0) {
                        nextSystErr = QByteArrayLiteral("-222,\"Data out of range\"");
                    } else {
                        voltReply = QByteArray::number(v, 'f', 3);
                        nextSystErr = QByteArrayLiteral("+0,\"No error\"");
                    }
                }
            }
            sock->flush();
        }
    }

    QHash<QTcpSocket *, QByteArray> m_buffers;
    QTcpServer m_server;
    int m_acceptedConnections = 0;
};

// ---------------------------------------------------------------------------
// In-process mock serial QIODevice for deterministic cross-platform SCPI Serial tests
// ---------------------------------------------------------------------------
class MockSerialScpiDevice : public QIODevice
{
    Q_OBJECT

  public:
    explicit MockSerialScpiDevice(QObject *parent = nullptr) : QIODevice(parent)
    {
        open(QIODevice::ReadWrite);
    }

    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return m_rxBuf.size() + QIODevice::bytesAvailable(); }
    qint64 bytesToWrite() const override { return m_pendingTxBytes + QIODevice::bytesToWrite(); }

    void injectRx(const QByteArray &data)
    {
        if (!isOpen() || data.isEmpty())
            return;
        m_rxBuf.append(data);
        emit readyRead();
    }

    void flushTxDrain()
    {
        if (m_pendingTxBytes <= 0)
            return;
        const qint64 flushed = m_pendingTxBytes;
        m_pendingTxBytes = 0;
        emit bytesWritten(flushed);
    }

    bool deferTxDrain = false;
    std::function<void(const QString &cmd, MockSerialScpiDevice *dev)> onCommand;
    QStringList receivedCommands;

  protected:
    qint64 readData(char *data, qint64 maxSize) override
    {
        if (m_rxBuf.isEmpty() || maxSize <= 0)
            return 0;
        const qint64 n = std::min<qint64>(maxSize, m_rxBuf.size());
        std::memcpy(data, m_rxBuf.constData(), size_t(n));
        m_rxBuf.remove(0, qsizetype(n));
        return n;
    }

    qint64 writeData(const char *data, qint64 maxSize) override
    {
        if (deferTxDrain && maxSize > 0)
            m_pendingTxBytes += maxSize;
        m_txBuf.append(data, qsizetype(maxSize));
        while (true) {
            const qsizetype nl = m_txBuf.indexOf('\n');
            if (nl < 0)
                break;
            QByteArray line = m_txBuf.left(nl);
            m_txBuf.remove(0, nl + 1);
            while (line.endsWith('\r'))
                line.chop(1);
            const QString cmd = QString::fromUtf8(line).trimmed();
            if (cmd.isEmpty())
                continue;
            receivedCommands.append(cmd);
            if (onCommand)
                onCommand(cmd, this);
        }
        return maxSize;
    }

  private:
    QByteArray m_rxBuf;
    QByteArray m_txBuf;
    qint64 m_pendingTxBytes = 0;
};

} // namespace

class TestProtocolsV017 : public QObject
{
    Q_OBJECT

    QTemporaryDir m_settings;

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::ShowToParent) {
            if (auto *dialog = qobject_cast<QDialog *>(watched); dialog && dialog->isModal())
                QTimer::singleShot(15000, dialog, &QDialog::reject);
        }
        return QObject::eventFilter(watched, event);
    }

  private slots:
    void initTestCase()
    {
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        std::setvbuf(stderr, nullptr, _IONBF, 0);
        qApp->installEventFilter(this);
        QCoreApplication::setOrganizationName(QStringLiteral("FluentHMI Tests"));
        QVERIFY(m_settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        EndpointOverrides::setBaseDirForTest(m_settings.path());
        QStandardPaths::setTestModeEnabled(true);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        UpdateController::setCheckAtStartup(false);
        Q_INIT_RESOURCE(fluentqtwidgets);
        Q_INIT_RESOURCE(app);
        Q_INIT_RESOURCE(widget_icons);
    }

    void cleanup()
    {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
    }
    // =======================================================================
    // 1. Mitsubishi MC 3E Tests
    // =======================================================================
    void mcAddressParsing()
    {
        Mc::Address addr;
        QString err;

        QVERIFY2(Mc::parseAddress(QStringLiteral("D100"), &addr, &err), qPrintable(err));
        QCOMPARE(addr.device, QStringLiteral("D"));
        QCOMPARE(addr.number, 100u);
        QCOMPARE(addr.isBit, false);
        QCOMPARE(addr.isHex, false);
        QCOMPARE(addr.wordBit, -1);
        QCOMPARE(addr.canonical, QStringLiteral("D100"));

        QVERIFY2(Mc::parseAddress(QStringLiteral("D100.5"), &addr, &err), qPrintable(err));
        QCOMPARE(addr.device, QStringLiteral("D"));
        QCOMPARE(addr.number, 100u);
        QCOMPARE(addr.wordBit, 5);
        QCOMPARE(addr.canonical, QStringLiteral("D100.5"));

        QVERIFY2(Mc::parseAddress(QStringLiteral("D100.A"), &addr, &err), qPrintable(err));
        QCOMPARE(addr.device, QStringLiteral("D"));
        QCOMPARE(addr.number, 100u);
        QCOMPARE(addr.wordBit, 10);
        QCOMPARE(addr.canonical, QStringLiteral("D100.10"));

        QVERIFY2(Mc::parseAddress(QStringLiteral("W1A0"), &addr, &err), qPrintable(err));
        QCOMPARE(addr.device, QStringLiteral("W"));
        QCOMPARE(addr.number, 0x1A0u);
        QCOMPARE(addr.isHex, true);
        QCOMPARE(addr.isBit, false);

        QVERIFY2(Mc::parseAddress(QStringLiteral("X1F"), &addr, &err), qPrintable(err));
        QCOMPARE(addr.device, QStringLiteral("X"));
        QCOMPARE(addr.number, 0x1Fu);
        QCOMPARE(addr.isHex, true);
        QCOMPARE(addr.isBit, true);

        QVERIFY2(Mc::parseAddress(QStringLiteral("ZR100"), &addr, &err), qPrintable(err));
        QCOMPARE(addr.device, QStringLiteral("ZR"));
        QCOMPARE(addr.number, 0x100u);
        QCOMPARE(addr.isHex, true);
        QCOMPARE(addr.isBit, false);
        QCOMPARE(addr.canonical, QStringLiteral("ZR100"));

        QVERIFY2(Mc::parseAddress(QStringLiteral("ZR10000"), &addr, &err), qPrintable(err));
        QCOMPARE(addr.device, QStringLiteral("ZR"));
        QCOMPARE(addr.number, 0x10000u);
        QCOMPARE(addr.isHex, true);
        QCOMPARE(addr.isBit, false);

        // Verify ZR100 encodes as hex 0x100 in both 3E Binary and 3E ASCII batch read requests
        {
            Mc::Point zrPt;
            QVERIFY(Mc::parseAddress(QStringLiteral("ZR100"), &zrPt.address));
            zrPt.dataType = QStringLiteral("uint16");
            const QList<Mc::ReadBlock> zrBlocks = Mc::planReadBlocks({zrPt});
            QCOMPARE(zrBlocks.size(), 1);
            QCOMPARE(zrBlocks.first().startAddress, 0x100u);
            QCOMPARE(zrBlocks.first().isHex, true);

            Mc::Config binCfg;
            binCfg.frameType = Mc::Frame3EBinary;
            const QByteArray binReq = Mc::encodeBatchReadRequest(binCfg, zrBlocks.first());
            QCOMPARE(binReq.size(), 21);
            QCOMPARE(readLe24(binReq.constData() + 15), 0x100u);
            QCOMPARE(static_cast<quint8>(binReq.at(18)), quint8(0xB0));

            Mc::Config ascCfg;
            ascCfg.frameType = Mc::Frame3EAscii;
            const QByteArray ascReq = Mc::encodeBatchReadRequest(ascCfg, zrBlocks.first());
            QCOMPARE(ascReq.size(), 42);
            QCOMPARE(ascReq.mid(30, 2), QByteArrayLiteral("ZR"));
            QCOMPARE(ascReq.mid(32, 6), QByteArrayLiteral("000100"));
        }

        // Verify encodeBatchWriteBitsRequest rejects > 3584 bits cleanly without wraparound/infinite loop
        {
            Mc::Address mAddr;
            QVERIFY(Mc::parseAddress(QStringLiteral("M0"), &mAddr));
            Mc::Config binCfg;
            binCfg.frameType = Mc::Frame3EBinary;
            Mc::Config ascCfg;
            ascCfg.frameType = Mc::Frame3EAscii;

            QVERIFY(Mc::encodeBatchWriteBitsRequest(binCfg, mAddr, {}).isEmpty());
            QVERIFY(Mc::encodeBatchWriteBitsRequest(binCfg, mAddr, QList<bool>(3585, true)).isEmpty());
            QVERIFY(Mc::encodeBatchWriteBitsRequest(ascCfg, mAddr, QList<bool>(3585, true)).isEmpty());
            QVERIFY(Mc::encodeBatchWriteBitsRequest(binCfg, mAddr, QList<bool>(65537, false)).isEmpty());
            QVERIFY(Mc::encodeBatchWriteBitsRequest(ascCfg, mAddr, QList<bool>(65537, false)).isEmpty());

            const QByteArray maxBin = Mc::encodeBatchWriteBitsRequest(binCfg, mAddr, QList<bool>(3584, true));
            const QByteArray maxAsc = Mc::encodeBatchWriteBitsRequest(ascCfg, mAddr, QList<bool>(3584, true));
            QCOMPARE(maxBin.size(), 21 + 3584 / 2);
            QCOMPARE(maxAsc.size(), 42 + 3584);
        }

        // Two MC bindings on D100 with different wordOrder (CD AB vs AB CD) have distinct sampleAddress() keys
        // and decode independently
        {
            Mc::Point pLow;
            QVERIFY(Mc::parseAddress(QStringLiteral("D100"), &pLow.address));
            pLow.dataType = QStringLiteral("uint32");
            pLow.wordOrder = Mc::WordOrderLowFirst;

            Mc::Point pHigh = pLow;
            pHigh.wordOrder = Mc::WordOrderHighFirst;

            QVERIFY(pLow.sampleAddress() != pHigh.sampleAddress());
            QCOMPARE(pLow.sampleAddress(), QStringLiteral("D100"));
            QCOMPARE(pHigh.sampleAddress(), QStringLiteral("D100|ho"));

            const QList<quint16> words{0x5678, 0x1234};
            QCOMPARE(Mc::decodePointFromWords(pLow, words, 0).toUInt(), 0x12345678u);
            QCOMPARE(Mc::decodePointFromWords(pHigh, words, 0).toUInt(), 0x56781234u);
        }

        // Invalid device / bit / range rejections
        QVERIFY(!Mc::parseAddress(QStringLiteral(""), &addr, &err));
        QVERIFY(!Mc::parseAddress(QStringLiteral("Q100"), &addr, &err));
        QVERIFY(!Mc::parseAddress(QStringLiteral("ZZ10"), &addr, &err));
        QVERIFY(!Mc::parseAddress(QStringLiteral("D100.16"), &addr, &err));
        QVERIFY(!Mc::parseAddress(QStringLiteral("D100.G"), &addr, &err));
        QVERIFY(!Mc::parseAddress(QStringLiteral("M10.1"), &addr, &err));
        QVERIFY(!Mc::parseAddress(QStringLiteral("D1000000"), &addr, &err));
        QVERIFY(!Mc::parseAddress(QStringLiteral("D-5"), &addr, &err));
        QVERIFY(!Mc::parseAddress(QStringLiteral("D10A"), &addr, &err));
    }

    void mcPlanReadBlocksCoalescingAnd960Split()
    {
        auto makePoint = [](const QString &rawAddr, const QString &dt = QStringLiteral("uint16")) {
            Mc::Point p;
            const bool ok = Mc::parseAddress(rawAddr, &p.address);
            Q_ASSERT(ok);
            p.dataType = dt;
            return p;
        };

        // Contiguous & small-gap (<=16) coalescing; large gap (>16) splits
        QList<Mc::Point> pts;
        pts << makePoint(QStringLiteral("D100"))
            << makePoint(QStringLiteral("D105"))
            << makePoint(QStringLiteral("D120"), QStringLiteral("float32")) // gap from 106 to 120 = 14 <= 16 -> coalesced
            << makePoint(QStringLiteral("D150"));                           // gap from 122 to 150 = 28 > 16 -> new block
        const QList<Mc::ReadBlock> blocks = Mc::planReadBlocks(pts);
        QCOMPARE(blocks.size(), 2);
        QCOMPARE(blocks.at(0).startAddress, 100u);
        QCOMPARE(blocks.at(0).count, 22); // D100..D121 inclusive
        QCOMPARE(blocks.at(1).startAddress, 150u);
        QCOMPARE(blocks.at(1).count, 1);

        // 960-word split verification
        QList<Mc::Point> bigPts;
        for (quint32 a = 0; a <= 1050; a += 10)
            bigPts << makePoint(QStringLiteral("D%1").arg(a));
        const QList<Mc::ReadBlock> bigBlocks = Mc::planReadBlocks(bigPts);
        QVERIFY(bigBlocks.size() >= 2);
        for (const Mc::ReadBlock &blk : bigBlocks)
            QVERIFY2(blk.count <= 960, qPrintable(QStringLiteral("block count %1 exceeded 960").arg(blk.count)));
        QCOMPARE(bigBlocks.first().startAddress, 0u);
        QVERIFY(bigBlocks.last().startAddress + quint32(bigBlocks.last().count) >= 1051u);
    }

    void mcEndToEndBinaryAndAscii_data()
    {
        QTest::addColumn<QString>("frameType");
        QTest::addColumn<bool>("asciiMode");
        QTest::newRow("3E Binary") << Mc::Frame3EBinary << false;
        QTest::newRow("3E ASCII") << Mc::Frame3EAscii << true;
    }

    void mcEndToEndBinaryAndAscii()
    {
        QFETCH(QString, frameType);
        QFETCH(bool, asciiMode);

        MockMelsecServer plc(asciiMode);
        QVERIFY(plc.start());

        const quint8 codeD = Mc::findDeviceSpec(u"D")->code;
        const quint8 codeM = Mc::findDeviceSpec(u"M")->code;
        const quint8 codeZR = Mc::findDeviceSpec(u"ZR")->code;

        // Seed hex-addressed ZR100 (= 0x100) to verify end-to-end 3E Binary & 3E ASCII hex addressing
        plc.setWord(codeZR, 0x100, 0x4567);

        // Seed word devices:
        // D100: word-bit target 0xA5A5 (bit 5 = 1, bit 10 = 0)
        plc.setWord(codeD, 100, 0xA5A5);
        // D101: int16 (-1234)
        plc.setWord(codeD, 101, static_cast<quint16>(qint16(-1234)));
        // D102: uint16 (54321)
        plc.setWord(codeD, 102, 54321);
        // D104..D105: int32 (-123456 = 0xFFFE1DC0) in LowFirst (CD AB): w0=0x1DC0, w1=0xFFFE
        plc.setWord(codeD, 104, 0x1DC0);
        plc.setWord(codeD, 105, 0xFFFE);
        // D106..D107: int32 (0x12345678) in HighFirst (AB CD): w0=0x1234, w1=0x5678
        plc.setWord(codeD, 106, 0x1234);
        plc.setWord(codeD, 107, 0x5678);
        // D108..D109: float32 (123.5f) in LowFirst (CD AB)
        const float fLow = 123.5f;
        quint32 fLowBits = 0;
        std::memcpy(&fLowBits, &fLow, 4);
        plc.setWord(codeD, 108, quint16(fLowBits & 0xFFFF));
        plc.setWord(codeD, 109, quint16((fLowBits >> 16) & 0xFFFF));
        // D110..D111: float32 (-42.25f) in HighFirst (AB CD)
        const float fHigh = -42.25f;
        quint32 fHighBits = 0;
        std::memcpy(&fHighBits, &fHigh, 4);
        plc.setWord(codeD, 110, quint16((fHighBits >> 16) & 0xFFFF));
        plc.setWord(codeD, 111, quint16(fHighBits & 0xFFFF));
        // D112..D115: string "MELSEC01" (little-endian pairs per word: 'M'|'E'<<8, etc.)
        plc.setWord(codeD, 112, quint16('M') | (quint16('E') << 8));
        plc.setWord(codeD, 113, quint16('L') | (quint16('S') << 8));
        plc.setWord(codeD, 114, quint16('E') | (quint16('C') << 8));
        plc.setWord(codeD, 115, quint16('0') | (quint16('1') << 8));

        // Seed bit devices M0..M15 (alternating pattern: even=true, odd=false, except M15=true)
        for (quint32 i = 0; i < 16; ++i)
            plc.setBit(codeM, i, (i % 2 == 0) || (i == 15));

        QHash<QString, PointSample> received;
        RuntimeContext ctx;
        McClient *mc = ctx.mcClient();
        CommDiagnostics *diag = ctx.commDiagnostics();

        const QString cardId = QStringLiteral("mc1");
        const QJsonObject cardProps{
            {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
            {QStringLiteral("port"), int(plc.port())},
            {QStringLiteral("frameType"), frameType},
            {QStringLiteral("periodMs"), 40},
            {QStringLiteral("timeoutMs"), 1000},
            {QStringLiteral("autoConnect"), false},
            {QStringLiteral("autoReconnect"), false},
        };
        diag->setConfiguredCards(QJsonArray{QJsonObject{{QStringLiteral("id"), cardId},
                                                        {QStringLiteral("type"), QStringLiteral("McConfigCard")},
                                                        {QStringLiteral("properties"), cardProps}}},
                                 QStringLiteral("line"));
        mc->configure(cardId, cardProps);

        connect(mc, &IPointSession::samplesReceived, mc, [&](const QList<PointSample> &samples) {
            for (const PointSample &s : samples)
                received.insert(s.address, s);
        });

        auto makeNeed = [&](const QString &addr, const QString &dt, const QString &wo = Mc::WordOrderLowFirst,
                            int strLen = 16) {
            PointNeed n;
            n.protocolId = QStringLiteral("mc");
            n.sourceCardId = cardId;
            n.address = addr;
            n.dataType = dt;
            n.periodMs = 40;
            n.extra = QJsonObject{
                {QStringLiteral("address"), addr},
                {QStringLiteral("dataType"), dt},
                {QStringLiteral("wordOrder"), wo},
                {QStringLiteral("stringLen"), strLen},
            };
            return n;
        };

        QList<PointNeed> needs;
        needs << makeNeed(QStringLiteral("ZR100"), QStringLiteral("uint16"))
              << makeNeed(QStringLiteral("D100"), QStringLiteral("uint32"), Mc::WordOrderLowFirst)
              << makeNeed(QStringLiteral("D100"), QStringLiteral("uint32"), Mc::WordOrderHighFirst)
              << makeNeed(QStringLiteral("D101"), QStringLiteral("int16"))
              << makeNeed(QStringLiteral("D102"), QStringLiteral("uint16"))
              << makeNeed(QStringLiteral("D104"), QStringLiteral("int32"), Mc::WordOrderLowFirst)
              << makeNeed(QStringLiteral("D106"), QStringLiteral("int32"), Mc::WordOrderHighFirst)
              << makeNeed(QStringLiteral("D108"), QStringLiteral("float32"), Mc::WordOrderLowFirst)
              << makeNeed(QStringLiteral("D110"), QStringLiteral("float32"), Mc::WordOrderHighFirst)
              << makeNeed(QStringLiteral("D112"), QStringLiteral("string"), Mc::WordOrderLowFirst, 8)
              << makeNeed(QStringLiteral("D100.5"), QStringLiteral("bool"))
              << makeNeed(QStringLiteral("D100.9"), QStringLiteral("bool"))
              << makeNeed(QStringLiteral("D100.A"), QStringLiteral("bool"));
        for (int i = 0; i < 16; ++i)
            needs << makeNeed(QStringLiteral("M%1").arg(i), QStringLiteral("bool"));
        mc->setNeeds(needs);

        mc->open(cardId);
        QTRY_VERIFY_WITH_TIMEOUT(mc->connected(cardId), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(received.size() >= needs.size(), 3000);

        QCOMPARE(received.value(QStringLiteral("ZR100")).value.toInt(), 0x4567);
        // D100=0xA5A5, D101=0xFB2E (-1234): verify CD AB and AB CD on same D100 decode independently
        QCOMPARE(received.value(QStringLiteral("D100")).value.toUInt(), 0xFB2EA5A5u);
        QCOMPARE(received.value(QStringLiteral("D100|ho")).value.toUInt(), 0xA5A5FB2Eu);
        QCOMPARE(received.value(QStringLiteral("D101")).value.toInt(), -1234);
        QCOMPARE(received.value(QStringLiteral("D102")).value.toInt(), 54321);
        QCOMPARE(received.value(QStringLiteral("D104")).value.toInt(), -123456);
        QCOMPARE(received.value(QStringLiteral("D106|ho")).value.toInt(), 0x12345678);
        QVERIFY(std::abs(received.value(QStringLiteral("D108")).value.toDouble() - 123.5) < 1e-4);
        QVERIFY(std::abs(received.value(QStringLiteral("D110|ho")).value.toDouble() - (-42.25)) < 1e-4);
        QCOMPARE(received.value(QStringLiteral("D112|len:8")).value.toString(), QStringLiteral("MELSEC01"));
        QVERIFY(received.contains(QStringLiteral("D100.5")));
        QVERIFY(received.contains(QStringLiteral("D100.9")));
        QVERIFY(received.contains(QStringLiteral("D100.10")));
        QCOMPARE(received.value(QStringLiteral("D100.5")).value.toBool(), true);
        QCOMPARE(received.value(QStringLiteral("D100.9")).value.toBool(), false);
        QCOMPARE(received.value(QStringLiteral("D100.10")).value.toBool(), true);
        for (int i = 0; i < 16; ++i)
            QCOMPARE(received.value(QStringLiteral("M%1").arg(i)).value.toBool(), (i % 2 == 0) || (i == 15));

        // Word-bit RMW write: clear D100.5 (0xA5A5 -> 0xA585), verifying all 15 sibling bits intact!
        QSignalSpy writeSpy(mc, &IPointSession::writeFinished);
        PointWriteCommand rmwClear;
        rmwClear.protocolId = QStringLiteral("mc");
        rmwClear.targetId = cardId;
        rmwClear.address = QStringLiteral("D100.5");
        rmwClear.dataType = QStringLiteral("bool");
        rmwClear.value = false;
        rmwClear.extra = QJsonObject{{QStringLiteral("address"), QStringLiteral("D100.5")},
                                     {QStringLiteral("dataType"), QStringLiteral("bool")}};
        QString writeErr;
        QVERIFY2(mc->write(rmwClear, &writeErr), qPrintable(writeErr));
        QTRY_COMPARE_WITH_TIMEOUT(writeSpy.count(), 1, 3000);
        QCOMPARE(writeSpy.at(0).at(2).toBool(), true);
        QCOMPARE(plc.word(codeD, 100), quint16(0xA585));

        // Word-bit RMW write: set D100.9 (0xA585 -> 0xA785) and clear D100.A (0xA785 -> 0xA385), sibling bits intact!
        PointWriteCommand rmwSet = rmwClear;
        rmwSet.address = QStringLiteral("D100.9");
        rmwSet.value = true;
        rmwSet.extra = QJsonObject{{QStringLiteral("address"), QStringLiteral("D100.9")},
                                   {QStringLiteral("dataType"), QStringLiteral("bool")}};
        QVERIFY2(mc->write(rmwSet, &writeErr), qPrintable(writeErr));
        QTRY_COMPARE_WITH_TIMEOUT(writeSpy.count(), 2, 3000);
        QCOMPARE(writeSpy.at(1).at(2).toBool(), true);
        QCOMPARE(plc.word(codeD, 100), quint16(0xA785));

        PointWriteCommand rmwClearA = rmwClear;
        rmwClearA.address = QStringLiteral("D100.A");
        rmwClearA.value = false;
        rmwClearA.extra = QJsonObject{{QStringLiteral("address"), QStringLiteral("D100.A")},
                                      {QStringLiteral("dataType"), QStringLiteral("bool")}};
        QVERIFY2(mc->write(rmwClearA, &writeErr), qPrintable(writeErr));
        QTRY_COMPARE_WITH_TIMEOUT(writeSpy.count(), 3, 3000);
        QCOMPARE(writeSpy.at(2).at(2).toBool(), true);
        QCOMPARE(plc.word(codeD, 100), quint16(0xA385));

        // Non-zero MELSEC end-code (0xC059) error propagation + CommDiagnostics telemetry
        QSignalSpy errSpy(mc, &IPointSession::errorOccurred);
        plc.setForcedEndCode(0xC059);
        QTRY_VERIFY_WITH_TIMEOUT(errSpy.count() >= 1, 3000);
        const QString errMsg = errSpy.last().at(1).toString();
        QVERIFY2(errMsg.contains(QStringLiteral("0xC059")), qPrintable(errMsg));

        bool foundDiagFailure = false;
        const auto metrics = diag->snapshot();
        for (const auto &m : metrics) {
            if (m.connectionId == cardId && m.failedRequests > 0 && m.lastError.contains(QStringLiteral("0xC059"))) {
                foundDiagFailure = true;
                break;
            }
        }
        QVERIFY2(foundDiagFailure, "CommDiagnostics should record failed MC read with 0xC059");

        mc->close(cardId);
    }

    // =======================================================================
    // 2. Zero-VISA SCPI Tests
    // =======================================================================
    void scpiBinaryBlockAndSecurityValidation()
    {
        // #9 > 4 MiB cap rejection without OOM (when expecting binary block)
        const QByteArray hugeHeader("#9005000000XXXX\n");
        Scpi::ParsedFrame parsed;
        QString err;
        QCOMPARE(Scpi::inspectResponse(hugeHeader, Scpi::TerminatorLf, &parsed, &err, true),
                 Scpi::FrameStatus::Malformed);
        QVERIFY(!err.isEmpty());

        // #0 indefinite block with CRLF strips \r cleanly without keeping trailing \r in payload
        {
            const QByteArray indefCrLf("#0ABCD\r\n");
            Scpi::ParsedFrame indefFrame;
            QString indefErr;
            QCOMPARE(Scpi::inspectResponse(indefCrLf, Scpi::TerminatorCrLf, &indefFrame, &indefErr, true),
                     Scpi::FrameStatus::Complete);
            QCOMPARE(indefFrame.isBinaryBlock, true);
            QCOMPARE(indefFrame.payload, QByteArrayLiteral("ABCD"));
            QCOMPARE(indefFrame.consumedBytes, indefCrLf.size());
        }

        // decodeResponse rejects textual error response for ieee488_block (requires frame.isBinaryBlock == true)
        {
            Scpi::ParsedFrame textFrame;
            QString decErr;
            QCOMPARE(Scpi::inspectResponse(QByteArrayLiteral("ERR:NO_DATA\n"), Scpi::TerminatorLf, &textFrame, &decErr,
                                           true),
                     Scpi::FrameStatus::Complete);
            QCOMPARE(textFrame.isBinaryBlock, false);

            Scpi::Point blkPt;
            blkPt.command = QStringLiteral(":WAV:DATA?");
            blkPt.dataType = QStringLiteral("ieee488_block");
            blkPt.blockElement = QStringLiteral("uint8");
            blkPt.blockMetric = QStringLiteral("mean");
            Scpi::DecodedValue dv;
            QVERIFY(!Scpi::decodeResponse(blkPt, textFrame, &dv, &decErr));
            QVERIFY(!decErr.isEmpty());
        }

        // \r / \n and ';' command-injection rejection
        QString cmdOut;
        QVERIFY(!Scpi::formatWriteCommand(QStringLiteral(":SOUR:VOLT {value}\n*RST"), 5.0, &cmdOut, &err));
        QVERIFY(!Scpi::formatWriteCommand(QStringLiteral(":SOUR:VOLT {value}"), QStringLiteral("5.0\r\n*RST"), &cmdOut,
                                          &err));
        QVERIFY(!Scpi::formatWriteCommand(QStringLiteral(":SOUR:VOLT {value}"), QStringLiteral("5.0;*RST"), &cmdOut,
                                          &err));
        QVERIFY2(Scpi::formatWriteCommand(QStringLiteral(":SOUR:VOLT {value}"), 5.0, &cmdOut, &err), qPrintable(err));
        QCOMPARE(cmdOut, QStringLiteral(":SOUR:VOLT 5"));

        // Scpi::point() rejects non-query readable command without '?' (R and RW), allows write-only (W)
        const auto noQueryRead = Scpi::point(QJsonObject{
            {QStringLiteral("command"), QStringLiteral(":SOUR:VOLT 5")},
            {QStringLiteral("dataType"), QStringLiteral("float64")},
            {QStringLiteral("access"), QStringLiteral("R")},
        }, &err);
        QVERIFY(!noQueryRead.has_value());
        const auto noQueryRw = Scpi::point(QJsonObject{
            {QStringLiteral("command"), QStringLiteral(":SOUR:VOLT 5")},
            {QStringLiteral("writeTemplate"), QStringLiteral(":SOUR:VOLT {value}")},
            {QStringLiteral("dataType"), QStringLiteral("float64")},
            {QStringLiteral("access"), QStringLiteral("RW")},
        }, &err);
        QVERIFY(!noQueryRw.has_value());
        const auto writeOnlyOk = Scpi::point(QJsonObject{
            {QStringLiteral("writeTemplate"), QStringLiteral(":SOUR:VOLT {value}")},
            {QStringLiteral("dataType"), QStringLiteral("float64")},
            {QStringLiteral("access"), QStringLiteral("W")},
        }, &err);
        QVERIFY2(writeOnlyOk.has_value(), qPrintable(err));

        const auto badPoint = Scpi::point(QJsonObject{
            {QStringLiteral("command"), QStringLiteral(":MEAS:VOLT?\n*IDN?")},
            {QStringLiteral("dataType"), QStringLiteral("float64")},
        }, &err);
        QVERIFY(!badPoint.has_value());
        const auto badWriteTpl = Scpi::point(QJsonObject{
            {QStringLiteral("command"), QStringLiteral(":MEAS:VOLT?")},
            {QStringLiteral("writeTemplate"), QStringLiteral(":SOUR:VOLT {value}\r:OUTP ON")},
            {QStringLiteral("dataType"), QStringLiteral("float64")},
            {QStringLiteral("access"), QStringLiteral("RW")},
        }, &err);
        QVERIFY(!badWriteTpl.has_value());
    }

    void scpiEndToEndTcpInstrument()
    {
        MockScpiInstrument inst;
        // Build 2000 binary bytes (500 float32_le samples) intentionally containing MULTIPLE 0x0A and 0x0D bytes!
        // Choose exact float32 values whose IEEE-754 little-endian byte representations embed 0x0A and 0x0D:
        //   0x400A0D0A -> ~2.1570458f (bytes: 0A, 0D, 0A, 40)
        //   0xC00D0A0D -> ~-2.2037385f (bytes: 0D, 0A, 0D, C0)
        constexpr quint32 kPatternPos = 0x400A0D0Au;
        constexpr quint32 kPatternNeg = 0xC00D0A0Du;
        float valPos = 0.0f;
        float valNeg = 0.0f;
        std::memcpy(&valPos, &kPatternPos, 4);
        std::memcpy(&valNeg, &kPatternNeg, 4);

        QByteArray raw2000;
        raw2000.reserve(2000);
        double sum = 0.0;
        double sumSq = 0.0;
        double minV = 1e30;
        double maxV = -1e30;
        int lfCount = 0;
        int crCount = 0;
        for (int i = 0; i < 500; ++i) {
            const quint32 bits = (i % 2 == 0) ? kPatternPos : kPatternNeg;
            const double d = (i % 2 == 0) ? double(valPos) : double(valNeg);
            char bytes[4];
            qToLittleEndian<quint32>(bits, bytes);
            for (char b : bytes) {
                if (b == '\n')
                    ++lfCount;
                if (b == '\r')
                    ++crCount;
            }
            raw2000.append(bytes, 4);
            sum += d;
            sumSq += d * d;
            minV = std::min(minV, d);
            maxV = std::max(maxV, d);
        }
        QCOMPARE(raw2000.size(), 2000);
        QVERIFY(lfCount >= 500);
        QVERIFY(crCount >= 500);
        inst.wavBlockPayload = raw2000;

        const double expectedP2P = maxV - minV;
        const double expectedRms = std::sqrt(sumSq / 500.0);
        const double expectedMean = sum / 500.0;

        QVERIFY(inst.start());

        // Also test direct IEEE 488.2 block decoding for all 3 required metrics (peak_to_peak, rms, mean)
        {
            const QByteArray wire = QByteArrayLiteral("#42000") + raw2000 + QByteArrayLiteral("\n");
            Scpi::ParsedFrame frame;
            QString err;
            QCOMPARE(Scpi::inspectResponse(wire, Scpi::TerminatorLf, &frame, &err, true), Scpi::FrameStatus::Complete);
            QCOMPARE(frame.isBinaryBlock, true);
            QCOMPARE(frame.payload.size(), 2000);
            QCOMPARE(frame.consumedBytes, wire.size());

            auto checkMetric = [&](const QString &metric, double expected) {
                Scpi::Point p;
                p.command = QStringLiteral(":WAV:DATA?");
                p.dataType = QStringLiteral("ieee488_block");
                p.blockElement = QStringLiteral("float32_le");
                p.blockMetric = metric;
                Scpi::DecodedValue dv;
                QVERIFY2(Scpi::decodeResponse(p, frame, &dv, &err), qPrintable(err));
                QCOMPARE(dv.waveform.size(), 500);
                QVERIFY2(std::abs(dv.value.toDouble() - expected) < 1e-5,
                         qPrintable(QStringLiteral("%1: got %2 expected %3").arg(metric).arg(dv.value.toDouble()).arg(expected)));
            };
            checkMetric(QStringLiteral("peak_to_peak"), expectedP2P);
            checkMetric(QStringLiteral("rms"), expectedRms);
            checkMetric(QStringLiteral("mean"), expectedMean);
        }

        // Full live RuntimeContext + ProjectData + ScpiClient integration
        Project project;
        project.appName = QStringLiteral("SCPI Test");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("scpi1")},
                {QStringLiteral("type"), QStringLiteral("ScpiConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"),
                 QJsonObject{
                     {QStringLiteral("transport"), Scpi::TransportTcpRaw},
                     {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                     {QStringLiteral("port"), int(inst.port())},
                     {QStringLiteral("terminator"), Scpi::TerminatorLf},
                     {QStringLiteral("queryIdnOnConnect"), true},
                     {QStringLiteral("checkSystErr"), true},
                     {QStringLiteral("periodMs"), 50},
                     {QStringLiteral("timeoutMs"), 1000},
                     {QStringLiteral("autoConnect"), false},
                     {QStringLiteral("autoReconnect"), false},
                 }},
            },
        };
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{
                 QJsonObject{
                     {QStringLiteral("name"), QStringLiteral("volt")},
                     {QStringLiteral("binding"),
                      QJsonObject{
                          {QStringLiteral("parseMode"), ParseMode::Scpi},
                          {QStringLiteral("sourceCardId"), QStringLiteral("scpi1")},
                          {QStringLiteral("scpi"),
                           QJsonObject{
                               {QStringLiteral("command"), QStringLiteral(":MEAS:VOLT:DC?")},
                               {QStringLiteral("writeTemplate"), QStringLiteral(":SOUR:VOLT {value}")},
                               {QStringLiteral("dataType"), QStringLiteral("float64")},
                               {QStringLiteral("periodMs"), 50},
                               {QStringLiteral("access"), QStringLiteral("RW")},
                           }},
                      }},
                 },
                 QJsonObject{
                     {QStringLiteral("name"), QStringLiteral("wav_p2p")},
                     {QStringLiteral("binding"),
                      QJsonObject{
                          {QStringLiteral("parseMode"), ParseMode::Scpi},
                          {QStringLiteral("sourceCardId"), QStringLiteral("scpi1")},
                          {QStringLiteral("scpi"),
                           QJsonObject{
                               {QStringLiteral("command"), QStringLiteral(":WAV:DATA?")},
                               {QStringLiteral("dataType"), QStringLiteral("ieee488_block")},
                               {QStringLiteral("blockElement"), QStringLiteral("float32_le")},
                               {QStringLiteral("blockMetric"), QStringLiteral("peak_to_peak")},
                               {QStringLiteral("periodMs"), 50},
                               {QStringLiteral("access"), QStringLiteral("R")},
                           }},
                      }},
                 },
                 QJsonObject{
                     {QStringLiteral("name"), QStringLiteral("wav_rms")},
                     {QStringLiteral("binding"),
                      QJsonObject{
                          {QStringLiteral("parseMode"), ParseMode::Scpi},
                          {QStringLiteral("sourceCardId"), QStringLiteral("scpi1")},
                          {QStringLiteral("scpi"),
                           QJsonObject{
                               {QStringLiteral("command"), QStringLiteral(":WAV:DATA?")},
                               {QStringLiteral("dataType"), QStringLiteral("ieee488_block")},
                               {QStringLiteral("blockElement"), QStringLiteral("float32_le")},
                               {QStringLiteral("blockMetric"), QStringLiteral("rms")},
                               {QStringLiteral("periodMs"), 50},
                               {QStringLiteral("access"), QStringLiteral("R")},
                           }},
                      }},
                 },
             }},
        };

        RuntimeSurface surface;
        surface.build(project, true);
        RuntimeContext *ctx = surface.context();
        ScpiClient *scpi = ctx->scpiClient();
        ProjectData *pd = ctx->projectData();

        QSignalSpy idnSpy(scpi, &ScpiClient::identityChanged);
        scpi->open(QStringLiteral("scpi1"));

        QTRY_VERIFY_WITH_TIMEOUT(scpi->connected(QStringLiteral("scpi1")), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(scpi->identity(QStringLiteral("scpi1")), inst.idnReply, 3000);
        QVERIFY(idnSpy.count() >= 1);

        QTRY_VERIFY_WITH_TIMEOUT(pd->sample(QStringLiteral("volt")).quality == DataQuality::Current, 3000);
        QVERIFY(std::abs(pd->sample(QStringLiteral("volt")).value.toDouble() - 12.345) < 1e-4);
        QTRY_VERIFY_WITH_TIMEOUT(pd->sample(QStringLiteral("wav_p2p")).quality == DataQuality::Current, 3000);
        QVERIFY(std::abs(pd->sample(QStringLiteral("wav_p2p")).value.toDouble() - expectedP2P) < 1e-5);
        QTRY_VERIFY_WITH_TIMEOUT(pd->sample(QStringLiteral("wav_rms")).quality == DataQuality::Current, 3000);
        QVERIFY(std::abs(pd->sample(QStringLiteral("wav_rms")).value.toDouble() - expectedRms) < 1e-5);

        // Overload sentinel (9.91E+37) -> DataQuality::Invalid
        inst.voltReply = QByteArrayLiteral("9.91E+37");
        QTRY_COMPARE_WITH_TIMEOUT(pd->sample(QStringLiteral("volt")).quality, DataQuality::Invalid, 3000);

        // Restore valid value, test :SOUR:VOLT {value} write + SYST:ERR? (+0,"No error")
        QSignalSpy writeSpy(scpi, &IPointSession::writeFinished);
        QString writeErr;
        QVERIFY2(ctx->writeDataPoint(QStringLiteral("volt"), 15.25, &writeErr), qPrintable(writeErr));
        QTRY_COMPARE_WITH_TIMEOUT(writeSpy.count(), 1, 3000);
        QCOMPARE(writeSpy.at(0).at(2).toBool(), true);
        QVERIFY(std::abs(inst.lastSetVoltage - 15.25) < 1e-6);
        QTRY_VERIFY_WITH_TIMEOUT(pd->sample(QStringLiteral("volt")).quality == DataQuality::Current &&
                                     std::abs(pd->sample(QStringLiteral("volt")).value.toDouble() - 15.25) < 1e-4,
                                 3000);

        // Out-of-range write -> instrument returns SYST:ERR? = -222,"Data out of range" -> write fails!
        QSignalSpy errSpy(scpi, &IPointSession::errorOccurred);
        QVERIFY2(ctx->writeDataPoint(QStringLiteral("volt"), 99.0, &writeErr), qPrintable(writeErr));
        QTRY_COMPARE_WITH_TIMEOUT(writeSpy.count(), 2, 3000);
        QCOMPARE(writeSpy.at(1).at(2).toBool(), false);
        QVERIFY(writeSpy.at(1).at(3).toString().contains(QStringLiteral("-222")));
        QVERIFY(errSpy.count() >= 1);

        surface.clear();
    }

    // =======================================================================
    // 3. Sidecar Plugin Manifest Validation
    // =======================================================================
    void sidecarManifestSecurityValidation()
    {
        // Reserved Windows device names & malformed IDs
        QVERIFY(!SidecarPluginRegistry::isValidPluginId(u"con.test"));
        QVERIFY(!SidecarPluginRegistry::isValidPluginId(u"acme.nul"));
        QVERIFY(!SidecarPluginRegistry::isValidPluginId(u"com1.driver"));
        QVERIFY(!SidecarPluginRegistry::isValidPluginId(u"acme.lpt9"));
        QVERIFY(!SidecarPluginRegistry::isValidPluginId(u"singleword"));
        QVERIFY(!SidecarPluginRegistry::isValidPluginId(u"Upper.Case"));
        QVERIFY(SidecarPluginRegistry::isValidPluginId(u"acme.beckhoff_ads"));

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        auto makeManifest = [](const QJsonObject &overrides = {}) {
            QJsonObject m{
                {QStringLiteral("formatVersion"), 1},
                {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
                {QStringLiteral("pluginId"), QStringLiteral("test.valid")},
                {QStringLiteral("name"), QStringLiteral("Test Plugin")},
                {QStringLiteral("entry"), QJsonObject{{QStringLiteral("type"), QStringLiteral("python3")},
                                                      {QStringLiteral("command"), QStringLiteral("main.py")}}},
            };
            for (auto it = overrides.begin(); it != overrides.end(); ++it)
                m.insert(it.key(), it.value());
            return QJsonDocument(m).toJson(QJsonDocument::Indented);
        };

        QString err;
        SidecarPluginInfo info;

        // 1. Reject ../ path traversal in entry.command
        {
            const QString dir = tmp.filePath(QStringLiteral("traversal.fhmiplugin"));
            QVERIFY(writeTextFile(dir + QStringLiteral("/plugin.json"),
                                  makeManifest({{QStringLiteral("entry"),
                                                 QJsonObject{{QStringLiteral("type"), QStringLiteral("python3")},
                                                             {QStringLiteral("command"), QStringLiteral("../evil.py")}}}})));
            QVERIFY(!SidecarPluginRegistry::validatePluginDir(dir, QStringLiteral("explicit"), &info, &err));
        }

        auto linkTarget = [](const QString &path) -> QString {
#ifdef Q_OS_WIN
            const QString canon = QFileInfo(path).canonicalFilePath();
            return canon.isEmpty() ? path : canon;
#else
            return path;
#endif
        };

        // 2. Reject symlink escaping plugin root
        {
            const QString outsideFile = tmp.filePath(QStringLiteral("outside_secret.py"));
            QVERIFY(writeTextFile(outsideFile, QByteArrayLiteral("print('outside')\n")));
            const QString dir = tmp.filePath(QStringLiteral("symlink.fhmiplugin"));
#ifdef Q_OS_WIN
            QVERIFY(writeTextFile(
                dir + QStringLiteral("/plugin.json"),
                makeManifest({{QStringLiteral("entry"),
                               QJsonObject{{QStringLiteral("type"), QStringLiteral("python3")},
                                           {QStringLiteral("command"), QStringLiteral("main.py.lnk")}}}})));
            QVERIFY(QFile::link(linkTarget(outsideFile), dir + QStringLiteral("/main.py.lnk")));
#else
            QVERIFY(writeTextFile(dir + QStringLiteral("/plugin.json"), makeManifest()));
            QVERIFY(QFile::link(outsideFile, dir + QStringLiteral("/main.py")));
#endif
            QVERIFY(!SidecarPluginRegistry::validatePluginDir(dir, QStringLiteral("explicit"), &info, &err));
        }

        // 3. Reject Windows reserved pluginId in manifest (con.test)
        {
            const QString dir = tmp.filePath(QStringLiteral("reserved_id_case.fhmiplugin"));
            QVERIFY(writeTextFile(dir + QStringLiteral("/plugin.json"),
                                  makeManifest({{QStringLiteral("pluginId"), QStringLiteral("con.test")}})));
            QVERIFY(writeTextFile(dir + QStringLiteral("/main.py"), QByteArrayLiteral("pass\n")));
            QVERIFY(!SidecarPluginRegistry::validatePluginDir(dir, QStringLiteral("explicit"), &info, &err));
        }

        // 4. Reject unknown entry.type
        {
            const QString dir = tmp.filePath(QStringLiteral("badtype.fhmiplugin"));
            QVERIFY(writeTextFile(dir + QStringLiteral("/plugin.json"),
                                  makeManifest({{QStringLiteral("entry"),
                                                 QJsonObject{{QStringLiteral("type"), QStringLiteral("node")},
                                                             {QStringLiteral("command"), QStringLiteral("main.js")}}}})));
            QVERIFY(writeTextFile(dir + QStringLiteral("/main.js"), QByteArrayLiteral("// js\n")));
            QVERIFY(!SidecarPluginRegistry::validatePluginDir(dir, QStringLiteral("explicit"), &info, &err));
        }

        // 5. Reject invalid formatVersion
        {
            const QString dir = tmp.filePath(QStringLiteral("badver.fhmiplugin"));
            QVERIFY(writeTextFile(dir + QStringLiteral("/plugin.json"),
                                  makeManifest({{QStringLiteral("formatVersion"), 2}})));
            QVERIFY(writeTextFile(dir + QStringLiteral("/main.py"), QByteArrayLiteral("pass\n")));
            QVERIFY(!SidecarPluginRegistry::validatePluginDir(dir, QStringLiteral("explicit"), &info, &err));
        }

        // 6. Reject symlinked plugin root directory AND internal symlinked file inside plugin dir
        {
            const QString realDir = tmp.filePath(QStringLiteral("real.valid.fhmiplugin"));
            QVERIFY(writeTextFile(realDir + QStringLiteral("/plugin.json"), makeManifest()));
            QVERIFY(writeTextFile(realDir + QStringLiteral("/main.py"), QByteArrayLiteral("pass\n")));
            QVERIFY2(SidecarPluginRegistry::validatePluginDir(realDir, QStringLiteral("explicit"), &info, &err),
                     qPrintable(err));

#ifdef Q_OS_WIN
            const QString symDir = tmp.filePath(QStringLiteral("linked.valid.fhmiplugin.lnk"));
#else
            const QString symDir = tmp.filePath(QStringLiteral("linked.valid.fhmiplugin"));
#endif
            QVERIFY(QFile::link(linkTarget(realDir), symDir));
            QVERIFY(!SidecarPluginRegistry::validatePluginDir(symDir, QStringLiteral("explicit"), &info, &err));

            // Even an intra-directory symlink inside the plugin dir must be rejected
#ifdef Q_OS_WIN
            QVERIFY(QFile::link(linkTarget(realDir + QStringLiteral("/main.py")),
                                realDir + QStringLiteral("/helper_link.py.lnk")));
#else
            QVERIFY(QFile::link(realDir + QStringLiteral("/main.py"), realDir + QStringLiteral("/helper_link.py")));
#endif
            QVERIFY(!SidecarPluginRegistry::validatePluginDir(realDir, QStringLiteral("explicit"), &info, &err));
        }

        // 7. installPluginDir preserves existing installed plugin when installing a bad update fails
        {
            auto &reg = SidecarPluginRegistry::instance();
            QTemporaryDir userDir;
            QVERIFY(userDir.isValid());
            auto guard = qScopeGuard([&]() {
                reg.clearDynamicPluginsForTest();
                reg.clearUserPluginDirForTest();
            });
            reg.setUserPluginDirForTest(userDir.path());

            const QString v1Src = tmp.filePath(QStringLiteral("preserve_v1"));
            QVERIFY(writeTextFile(
                v1Src + QStringLiteral("/plugin.json"),
                makeManifest({{QStringLiteral("pluginId"), QStringLiteral("test.preserve")},
                              {QStringLiteral("version"), QStringLiteral("1.0.0")}})));
            QVERIFY(writeTextFile(v1Src + QStringLiteral("/main.py"), QByteArrayLiteral("print('v1')\n")));

            QString installedDir;
            QVERIFY2(reg.installPluginDir(v1Src, userDir.path(), &installedDir, &err), qPrintable(err));
            QVERIFY(QFileInfo::exists(installedDir + QStringLiteral("/plugin.json")));
            const auto before = reg.findPlugin(QStringLiteral("test.preserve"));
            QVERIFY(before.has_value());
            QCOMPARE(before->version, QStringLiteral("1.0.0"));

            // Attempt to overwrite with an invalid plugin dir (same pluginId, contains symlink)
            const QString badV2Src = tmp.filePath(QStringLiteral("preserve_v2_bad"));
            QVERIFY(writeTextFile(
                badV2Src + QStringLiteral("/plugin.json"),
                makeManifest({{QStringLiteral("pluginId"), QStringLiteral("test.preserve")},
                              {QStringLiteral("version"), QStringLiteral("2.0.0")}})));
            QVERIFY(writeTextFile(badV2Src + QStringLiteral("/main.py"), QByteArrayLiteral("print('v2')\n")));
#ifdef Q_OS_WIN
            QVERIFY(QFile::link(linkTarget(badV2Src + QStringLiteral("/main.py")),
                                badV2Src + QStringLiteral("/bad_link.py.lnk")));
#else
            QVERIFY(QFile::link(badV2Src + QStringLiteral("/main.py"), badV2Src + QStringLiteral("/bad_link.py")));
#endif

            QVERIFY(!reg.installPluginDir(badV2Src, userDir.path(), nullptr, &err));

            // Verify v1 on disk and in registry is completely intact
            SidecarPluginInfo afterDisk;
            QVERIFY2(SidecarPluginRegistry::validatePluginDir(installedDir, QStringLiteral("user"), &afterDisk, &err),
                     qPrintable(err));
            QCOMPARE(afterDisk.version, QStringLiteral("1.0.0"));
            const auto afterReg = reg.findPlugin(QStringLiteral("test.preserve"));
            QVERIFY(afterReg.has_value());
            QCOMPARE(afterReg->version, QStringLiteral("1.0.0"));
        }

        // 8. Valid demo plugin passes cleanly
        QVERIFY2(SidecarPluginRegistry::validatePluginDir(
                     examplePath(QStringLiteral("plugins/demo.thermo.chamber.fhmiplugin")), QStringLiteral("explicit"),
                     &info, &err),
                 qPrintable(err));
        QCOMPARE(info.pluginId, QStringLiteral("demo.thermo.chamber"));
        QCOMPARE(info.entryType, QStringLiteral("python3"));
        QCOMPARE(info.points.size(), 5);
    }

    // =======================================================================
    // 4. Live QProcess Sidecar Round-Trip (demo.thermo.chamber) + O(1) Binding + AuditLog
    // =======================================================================
    void sidecarLiveRoundTripAndAudit()
    {
        auto &reg = SidecarPluginRegistry::instance();
        QTemporaryDir userDir;
        QTemporaryDir auditDir;
        QVERIFY(userDir.isValid());
        QVERIFY(auditDir.isValid());

        auto guard = qScopeGuard([&]() {
            reg.clearDynamicPluginsForTest();
            reg.clearUserPluginDirForTest();
        });
        reg.setUserPluginDirForTest(userDir.path());

        QString loadErr;
        QVERIFY2(reg.loadPluginDir(examplePath(QStringLiteral("plugins/demo.thermo.chamber.fhmiplugin")),
                                   QStringLiteral("explicit"), &loadErr),
                 qPrintable(loadErr));

        Project project;
        project.appName = QStringLiteral("Chamber Live RoundTrip");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("chamberCard")},
                {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 380}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"),
                 QJsonObject{
                     {QStringLiteral("pluginId"), QStringLiteral("demo.thermo.chamber")},
                     {QStringLiteral("endpoint"), QStringLiteral("127.0.0.1:9100")},
                     {QStringLiteral("periodMs"), 80},
                     {QStringLiteral("timeoutMs"), 2000},
                     {QStringLiteral("autoConnect"), false},
                     {QStringLiteral("autoReconnect"), false},
                 }},
            },
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("svDisplay")},
                {QStringLiteral("type"), QStringLiteral("NumericDisplay")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 410}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 180}, {QStringLiteral("h"), 90}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("title"), QStringLiteral("Target Temp")},
                             {QStringLiteral("decimals"), QStringLiteral("1")},
                             {QStringLiteral("unit"), QStringLiteral("°C")}}},
                {QStringLiteral("binding"), QJsonObject{{QStringLiteral("parseMode"), ParseMode::DataPoint},
                                                        {QStringLiteral("key"), QStringLiteral("chamber_sv")}}},
            },
        };
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{
                 QJsonObject{
                     {QStringLiteral("name"), QStringLiteral("chamber_pv")},
                     {QStringLiteral("binding"),
                      QJsonObject{
                          {QStringLiteral("parseMode"), ParseMode::Plugin},
                          {QStringLiteral("sourceCardId"), QStringLiteral("chamberCard")},
                          {QStringLiteral("plugin"),
                           QJsonObject{
                               {QStringLiteral("address"), QStringLiteral("chamber.temp_pv")},
                               {QStringLiteral("dataType"), QStringLiteral("float64")},
                               {QStringLiteral("periodMs"), 80},
                               {QStringLiteral("access"), QStringLiteral("R")},
                           }},
                      }},
                 },
                 QJsonObject{
                     {QStringLiteral("name"), QStringLiteral("chamber_sv")},
                     {QStringLiteral("binding"),
                      QJsonObject{
                          {QStringLiteral("parseMode"), ParseMode::Plugin},
                          {QStringLiteral("sourceCardId"), QStringLiteral("chamberCard")},
                          {QStringLiteral("plugin"),
                           QJsonObject{
                               {QStringLiteral("address"), QStringLiteral("chamber.temp_sv")},
                               {QStringLiteral("dataType"), QStringLiteral("float64")},
                               {QStringLiteral("periodMs"), 80},
                               {QStringLiteral("access"), QStringLiteral("RW")},
                           }},
                      }},
                 },
             }},
        };

        RuntimeSurface surface;
        surface.build(project, true);
        RuntimeContext *ctx = surface.context();
        const QString auditDb = auditDir.filePath(QStringLiteral("audit.sqlite"));
        ctx->auditStore()->configureProject(project.appName, QString(), auditDb);

        ProviderHost *host = ctx->providerHost();
        ProjectData *pd = ctx->projectData();
        auto *disp = dynamic_cast<NumericDisplayWidget *>(ctx->registeredWidget(QStringLiteral("svDisplay")));
        QVERIFY(disp != nullptr);

        host->open(QStringLiteral("chamberCard"));
        QTRY_VERIFY_WITH_TIMEOUT(host->connected(QStringLiteral("chamberCard")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(pd->sample(QStringLiteral("chamber_pv")).quality == DataQuality::Current &&
                                     pd->sample(QStringLiteral("chamber_sv")).quality == DataQuality::Current,
                                 5000);
        QVERIFY(std::abs(pd->sample(QStringLiteral("chamber_sv")).value.toDouble() - 60.0) < 0.05);
        QTRY_VERIFY_WITH_TIMEOUT(widgetHasLabelContaining(disp, QStringLiteral("60.0")), 3000);

        // Write chamber.temp_sv -> 85.0 via RuntimeContext::writeDataPoint -> sidecar ack + live readback + audit log!
        QSignalSpy writeSpy(host, &IPointSession::writeFinished);
        QString writeErr;
        QVERIFY2(ctx->writeDataPoint(QStringLiteral("chamber_sv"), 85.0, &writeErr, QStringLiteral("test_user")),
                 qPrintable(writeErr));
        QTRY_COMPARE_WITH_TIMEOUT(writeSpy.count(), 1, 5000);
        QCOMPARE(writeSpy.at(0).at(2).toBool(), true);
        QTRY_VERIFY_WITH_TIMEOUT(std::abs(pd->sample(QStringLiteral("chamber_sv")).value.toDouble() - 85.0) < 0.05,
                                 5000);
        QTRY_VERIFY_WITH_TIMEOUT(widgetHasLabelContaining(disp, QStringLiteral("85.0")), 3000);

        ctx->auditStore()->flush();
        QString queryErr;
        const auto logs = AuditStore::queryLogs(auditDb, {}, {}, {}, 100, &queryErr);
        QVERIFY2(queryErr.isEmpty(), qPrintable(queryErr));
        bool foundSubmitted = false;
        bool foundAck = false;
        for (const AuditLogEntry &e : logs) {
            if (e.target == QStringLiteral("chamber_sv") || e.target.contains(QStringLiteral("chamber.temp_sv"))) {
                if (e.outcome == WriteOutcome::Submitted)
                    foundSubmitted = true;
                if (e.outcome == WriteOutcome::Acknowledged)
                    foundAck = true;
            }
        }
        QVERIFY2(foundSubmitted && foundAck,
                 "AuditStore should contain Submitted and Acknowledged entries for chamber_sv write");

        surface.clear();
    }

    // =======================================================================
    // 5. Crash Isolation, Exponential Backoff, Circuit Breaker & Manual Reset
    // =======================================================================
    void sidecarCrashIsolationAndCircuitBreaker()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString pluginDir = tmp.filePath(QStringLiteral("test.crasher.fhmiplugin"));
        const QString crashFlag = tmp.filePath(QStringLiteral("always_crash.flag"));
        const QString spawnLog = tmp.filePath(QStringLiteral("spawns.log"));

        const QJsonObject manifest{
            {QStringLiteral("formatVersion"), 1},
            {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
            {QStringLiteral("pluginId"), QStringLiteral("test.crasher")},
            {QStringLiteral("name"), QStringLiteral("Crasher Plugin")},
            {QStringLiteral("defaultPeriodMs"), 50},
            {QStringLiteral("entry"), QJsonObject{{QStringLiteral("type"), QStringLiteral("python3")},
                                                  {QStringLiteral("command"), QStringLiteral("crasher.py")}}},
        };
        QVERIFY(writeTextFile(pluginDir + QStringLiteral("/plugin.json"),
                              QJsonDocument(manifest).toJson(QJsonDocument::Indented)));

        const QByteArray script = QStringLiteral(
            "import json, os, sys\n"
            "flag = %1\n"
            "logf = %2\n"
            "with open(logf, 'a', encoding='utf-8') as f:\n"
            "    f.write('spawn\\n')\n"
            "if os.path.exists(flag):\n"
            "    sys.stderr.write('simulated crash on startup\\n')\n"
            "    sys.stderr.flush()\n"
            "    os._exit(2)\n"
            "for line in sys.stdin:\n"
            "    line = line.strip()\n"
            "    if not line:\n"
            "        continue\n"
            "    req = json.loads(line)\n"
            "    rid = req.get('id')\n"
            "    m = req.get('method', '')\n"
            "    if m == 'hello':\n"
            "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'protocolVersion':'1.0','capabilities':['poll','write']}}) + '\\n')\n"
            "        sys.stdout.flush()\n"
            "    elif m == 'set_needs':\n"
            "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'ok':True}}) + '\\n')\n"
            "        sys.stdout.flush()\n"
            "    elif m in ('poll', 'read'):\n"
            "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'samples':[{'address':'x','value':42.0,'quality':'good'}]}}) + '\\n')\n"
            "        sys.stdout.flush()\n"
            "    elif m == 'write':\n"
            "        sys.stderr.write('crash on write command\\n')\n"
            "        sys.stderr.flush()\n"
            "        os._exit(3)\n"
            "    elif m == 'shutdown':\n"
            "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'ok':True}}) + '\\n')\n"
            "        sys.stdout.flush()\n"
            "        break\n")
                                      .arg(QString::fromUtf8(QJsonDocument(QJsonArray{crashFlag}).toJson(QJsonDocument::Compact)).mid(1).chopped(1),
                                           QString::fromUtf8(QJsonDocument(QJsonArray{spawnLog}).toJson(QJsonDocument::Compact)).mid(1).chopped(1))
                                      .toUtf8();
        QVERIFY(writeTextFile(pluginDir + QStringLiteral("/crasher.py"), script));

        auto &reg = SidecarPluginRegistry::instance();
        QTemporaryDir emptyUserDir;
        QVERIFY(emptyUserDir.isValid());
        auto guard = qScopeGuard([&]() {
            reg.clearDynamicPluginsForTest();
            reg.clearUserPluginDirForTest();
        });
        reg.setUserPluginDirForTest(emptyUserDir.path());
        QString err;
        QVERIFY2(reg.loadPluginDir(pluginDir, QStringLiteral("explicit"), &err), qPrintable(err));

        Project project;
        project.appName = QStringLiteral("Crash Isolation Test");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("crashCard")},
                {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"),
                 QJsonObject{
                     {QStringLiteral("pluginId"), QStringLiteral("test.crasher")},
                     {QStringLiteral("periodMs"), 50},
                     {QStringLiteral("timeoutMs"), 1000},
                     {QStringLiteral("autoConnect"), false},
                     {QStringLiteral("autoReconnect"), true},
                 }},
            },
        };
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{
                 QJsonObject{
                     {QStringLiteral("name"), QStringLiteral("pt_x")},
                     {QStringLiteral("binding"),
                      QJsonObject{
                          {QStringLiteral("parseMode"), ParseMode::Plugin},
                          {QStringLiteral("sourceCardId"), QStringLiteral("crashCard")},
                          {QStringLiteral("plugin"),
                           QJsonObject{
                               {QStringLiteral("address"), QStringLiteral("x")},
                               {QStringLiteral("dataType"), QStringLiteral("float64")},
                               {QStringLiteral("periodMs"), 50},
                               {QStringLiteral("access"), QStringLiteral("RW")},
                           }},
                      }},
                 },
             }},
        };

        RuntimeSurface surface;
        surface.build(project, true);
        RuntimeContext *ctx = surface.context();
        ProviderHost *host = ctx->providerHost();
        ProjectData *pd = ctx->projectData();

        host->open(QStringLiteral("crashCard"));
        QTRY_VERIFY_WITH_TIMEOUT(host->connected(QStringLiteral("crashCard")), 4000);
        QTRY_COMPARE_WITH_TIMEOUT(pd->sample(QStringLiteral("pt_x")).quality, DataQuality::Current, 4000);
        QCOMPARE(pd->sample(QStringLiteral("pt_x")).value.toDouble(), 42.0);

        // Now arm crashFlag so all subsequent restarts crash immediately (crashes #2, #3, #4, #5 after write-crash #1).
        // Backoffs: 500 + 1000 + 2000 + 5000 = 8.5s total -> 5th crash trips circuit_open!
        QVERIFY(writeTextFile(crashFlag, QByteArrayLiteral("1")));
        QString writeErr;
        QVERIFY2(ctx->writeDataPoint(QStringLiteral("pt_x"), 99.0, &writeErr), qPrintable(writeErr));

        // Immediately after crash #1: Runtime alive, point transitions out of Current (Disconnected/Stale/Bad)
        QTRY_VERIFY_WITH_TIMEOUT(!host->connected(QStringLiteral("crashCard")), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(pd->sample(QStringLiteral("pt_x")).quality != DataQuality::Current, 3000);

        // Wait for backoff retries and 5th crash -> circuit breaker trips!
        QTRY_COMPARE_WITH_TIMEOUT(host->runtimeState(QStringLiteral("crashCard")), QStringLiteral("circuit_open"), 15000);

        // Verify at least 5 spawns happened (1 initial + 4 backoff restarts)
        QFile sf(spawnLog);
        QVERIFY(sf.open(QIODevice::ReadOnly));
        const int spawnCount = QString::fromUtf8(sf.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts).size();
        QVERIFY2(spawnCount >= 5, qPrintable(QStringLiteral("expected >=5 spawns, got %1").arg(spawnCount)));

        // Remove crash flag and manually open() -> resets circuit breaker and recovers!
        QVERIFY(QFile::remove(crashFlag));
        host->open(QStringLiteral("crashCard"));
        QTRY_VERIFY_WITH_TIMEOUT(host->connected(QStringLiteral("crashCard")), 4000);
        QCOMPARE(host->runtimeState(QStringLiteral("crashCard")), QStringLiteral("connected"));
        QTRY_COMPARE_WITH_TIMEOUT(pd->sample(QStringLiteral("pt_x")).quality, DataQuality::Current, 4000);

        surface.clear();
    }

    // =======================================================================
    // 6. Missing-Plugin Fault Isolation (DataQuality::ConfigurationError)
    // =======================================================================
    void sidecarMissingPluginFaultIsolation()
    {
        auto &reg = SidecarPluginRegistry::instance();
        QTemporaryDir emptyUserDir;
        QVERIFY(emptyUserDir.isValid());
        auto guard = qScopeGuard([&]() {
            reg.clearDynamicPluginsForTest();
            reg.clearUserPluginDirForTest();
        });
        reg.setUserPluginDirForTest(emptyUserDir.path());

        Project project;
        project.appName = QStringLiteral("Missing Plugin Test");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("missingCard")},
                {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("nonexistent.missing.driver")},
                             {QStringLiteral("autoConnect"), true}}},
            },
        };
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{
                 QJsonObject{
                     {QStringLiteral("name"), QStringLiteral("orphan_pt")},
                     {QStringLiteral("binding"),
                      QJsonObject{
                          {QStringLiteral("parseMode"), ParseMode::Plugin},
                          {QStringLiteral("sourceCardId"), QStringLiteral("missingCard")},
                          {QStringLiteral("plugin"),
                           QJsonObject{{QStringLiteral("address"), QStringLiteral("a.b")},
                                       {QStringLiteral("dataType"), QStringLiteral("float64")}}},
                      }},
                 },
             }},
        };

        RuntimeSurface surface;
        surface.build(project, true);
        RuntimeContext *ctx = surface.context();
        QCOMPARE(ctx->providerHost()->runtimeState(QStringLiteral("missingCard")), QStringLiteral("missing_plugin"));
        QTRY_COMPARE_WITH_TIMEOUT(ctx->projectData()->sample(QStringLiteral("orphan_pt")).quality,
                                  DataQuality::ConfigurationError, 3000);
        surface.clear();
    }

    // =======================================================================
    // 7. SelfCheck Zero-Spawn & Zero-Socket Isolation
    // =======================================================================
    void selfCheckZeroSpawnAndZeroSocketIsolation()
    {
        MockMelsecServer plc(false);
        MockScpiInstrument inst;
        QVERIFY(plc.start());
        QVERIFY(inst.start());

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString pluginDir = tmp.filePath(QStringLiteral("test.canary.fhmiplugin"));
        const QString spawnedMarker = tmp.filePath(QStringLiteral("MUST_NOT_EXIST.txt"));
        const QJsonObject manifest{
            {QStringLiteral("formatVersion"), 1},
            {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
            {QStringLiteral("pluginId"), QStringLiteral("test.canary")},
            {QStringLiteral("name"), QStringLiteral("Canary")},
            {QStringLiteral("entry"), QJsonObject{{QStringLiteral("type"), QStringLiteral("python3")},
                                                  {QStringLiteral("command"), QStringLiteral("canary.py")}}},
        };
        QVERIFY(writeTextFile(pluginDir + QStringLiteral("/plugin.json"),
                              QJsonDocument(manifest).toJson(QJsonDocument::Indented)));
        const QByteArray py = QStringLiteral("open(%1, 'w').write('SPAWNED')\n")
                                  .arg(QString::fromUtf8(QJsonDocument(QJsonArray{spawnedMarker}).toJson(QJsonDocument::Compact)).mid(1).chopped(1))
                                  .toUtf8();
        QVERIFY(writeTextFile(pluginDir + QStringLiteral("/canary.py"), py));

        auto &reg = SidecarPluginRegistry::instance();
        QTemporaryDir emptyUserDir;
        QVERIFY(emptyUserDir.isValid());
        auto guard = qScopeGuard([&]() {
            reg.clearDynamicPluginsForTest();
            reg.clearUserPluginDirForTest();
        });
        reg.setUserPluginDirForTest(emptyUserDir.path());
        QVERIFY(reg.loadPluginDir(pluginDir, QStringLiteral("explicit")));

        Project project;
        project.appName = QStringLiteral("SelfCheck Isolation");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("mcIso")},
                {QStringLiteral("type"), QStringLiteral("McConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                             {QStringLiteral("port"), int(plc.port())},
                             {QStringLiteral("autoConnect"), true}}},
            },
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("scpiIso")},
                {QStringLiteral("type"), QStringLiteral("ScpiConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 390}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                             {QStringLiteral("port"), int(inst.port())},
                             {QStringLiteral("autoConnect"), true}}},
            },
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("plugIso")},
                {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 770}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("test.canary")},
                             {QStringLiteral("autoConnect"), true}}},
            },
        };

        RuntimeSurface surface;
        surface.context()->setRuntimeMode(RuntimeContext::RuntimeMode::SelfCheck);
        surface.build(project, true);

        // Attempt explicit open() calls as well
        surface.context()->mcClient()->open(QStringLiteral("mcIso"));
        surface.context()->scpiClient()->open(QStringLiteral("scpiIso"));
        surface.context()->providerHost()->open(QStringLiteral("plugIso"));
        QTest::qWait(250);

        QCOMPARE(plc.acceptedConnections(), 0);
        QCOMPARE(inst.acceptedConnections(), 0);
        QVERIFY(!QFileInfo::exists(spawnedMarker));
        QVERIFY(!surface.context()->mcClient()->connected(QStringLiteral("mcIso")));
        QVERIFY(!surface.context()->scpiClient()->connected(QStringLiteral("scpiIso")));
        QVERIFY(!surface.context()->providerHost()->connected(QStringLiteral("plugIso")));

        surface.clear();
    }

    // =======================================================================
    // 8. DesignerPage::saveTo() Preserves Project-Local plugins/<id>.fhmiplugin
    // =======================================================================
    void designerSaveToPreservesProjectLocalPlugins()
    {
        auto &reg = SidecarPluginRegistry::instance();
        QTemporaryDir emptyUserDir;
        QTemporaryDir tmp;
        QVERIFY(emptyUserDir.isValid());
        QVERIFY(tmp.isValid());
        auto guard = qScopeGuard([&]() {
            reg.clearDynamicPluginsForTest();
            reg.clearUserPluginDirForTest();
        });
        reg.setUserPluginDirForTest(emptyUserDir.path());

        const QString dirA = tmp.filePath(QStringLiteral("dirA"));
        const QString dirB = tmp.filePath(QStringLiteral("dirB"));
        QVERIFY(QDir().mkpath(dirA));
        QVERIFY(QDir().mkpath(dirB));
        QVERIFY(copyDirRecursive(examplePath(QStringLiteral("plugins/demo.thermo.chamber.fhmiplugin")),
                                 dirA + QStringLiteral("/plugins/demo.thermo.chamber.fhmiplugin")));

        Project project;
        project.appName = QStringLiteral("SaveAs Plugin Test");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("plug1")},
                {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 20}, {QStringLiteral("y"), 20},
                                                         {QStringLiteral("w"), 380}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("demo.thermo.chamber")}}},
            },
        };
        const QString projPathA = dirA + QStringLiteral("/project.uidp");
        QString saveErr;
        QVERIFY2(project.saveForEditing(projPathA, &saveErr), qPrintable(saveErr));

        DesignerPage designer;
        QVERIFY(designer.openProject(projPathA));
        const QString projPathB = dirB + QStringLiteral("/moved.uidp");
        QVERIFY(designer.saveTo(projPathB));

        const QString copiedPluginDir = dirB + QStringLiteral("/plugins/demo.thermo.chamber.fhmiplugin");
        QVERIFY(QFileInfo::exists(copiedPluginDir + QStringLiteral("/plugin.json")));
        QVERIFY(QFileInfo::exists(copiedPluginDir + QStringLiteral("/chamber_provider.py")));
        QString valErr;
        QVERIFY2(SidecarPluginRegistry::validatePluginDir(copiedPluginDir, QStringLiteral("project"), nullptr, &valErr),
                 qPrintable(valErr));

        // Save As into dirB2 that already contains an IDENTICAL copy of the plugin succeeds.
        const QString dirB2 = tmp.filePath(QStringLiteral("dirB2"));
        QVERIFY(QDir().mkpath(dirB2));
        QVERIFY(copyDirRecursive(examplePath(QStringLiteral("plugins/demo.thermo.chamber.fhmiplugin")),
                                 dirB2 + QStringLiteral("/plugins/demo.thermo.chamber.fhmiplugin")));
        const QString projPathB2 = dirB2 + QStringLiteral("/moved_same.uidp");
        QVERIFY(designer.saveTo(projPathB2));

        // Save As into dirC that already contains the SAME plugin.json but modified chamber_provider.py
        // must FAIL and leave dirC's existing chamber_provider.py untouched!
        const QString dirC = tmp.filePath(QStringLiteral("dirC"));
        QVERIFY(QDir().mkpath(dirC));
        const QString dirCPlugin = dirC + QStringLiteral("/plugins/demo.thermo.chamber.fhmiplugin");
        QVERIFY(copyDirRecursive(examplePath(QStringLiteral("plugins/demo.thermo.chamber.fhmiplugin")), dirCPlugin));
        const QString modifiedPyPath = dirCPlugin + QStringLiteral("/chamber_provider.py");
        QByteArray modifiedPyBytes;
        {
            QFile f(modifiedPyPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            modifiedPyBytes = f.readAll();
        }
        modifiedPyBytes.append("\n# local diverged modification\n");
        QVERIFY(writeTextFile(modifiedPyPath, modifiedPyBytes));

        const QString projPathC = dirC + QStringLiteral("/moved_diverged.uidp");
        QVERIFY(!designer.saveTo(projPathC));
        {
            QFile f(modifiedPyPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), modifiedPyBytes);
        }
    }

    // =======================================================================
    // 9. ExportService Fail-Closed Gate & Plugin Bundling
    // =======================================================================
    void exportServiceFailClosedGateAndBundling()
    {
        if (ExportService::runtimePath().isEmpty())
            QSKIP("Prebuilt FluentHMIRuntime not available in this environment");

        auto &reg = SidecarPluginRegistry::instance();
        QTemporaryDir emptyUserDir;
        QTemporaryDir tmp;
        QVERIFY(emptyUserDir.isValid());
        QVERIFY(tmp.isValid());
        auto guard = qScopeGuard([&]() {
            reg.clearDynamicPluginsForTest();
            reg.clearUserPluginDirForTest();
        });
        reg.setUserPluginDirForTest(emptyUserDir.path());

        // Case A: Missing plugin -> Fail-Closed Gate rejects export!
        {
            Project missingProj;
            missingProj.appName = QStringLiteral("MissingPluginExport");
            missingProj.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("plugMissing")},
                    {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 20}, {QStringLiteral("y"), 20},
                                                             {QStringLiteral("w"), 380}, {QStringLiteral("h"), 200}}},
                    {QStringLiteral("properties"),
                     QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("missing.export.plugin")}}},
                },
            };
            const QString projDir = tmp.filePath(QStringLiteral("projMissing"));
            QVERIFY(QDir().mkpath(projDir));
            const QString uidpPath = projDir + QStringLiteral("/p.uidp");
            QVERIFY(missingProj.saveForEditing(uidpPath));
            missingProj.filePath = uidpPath;

            QString exportErr;
            const QString outDir = tmp.filePath(QStringLiteral("outMissing"));
            QVERIFY(QDir().mkpath(outDir));
            const QString exported = ExportService::exportApplication(missingProj, outDir, &exportErr, true);
            QVERIFY(exported.isEmpty());
            QVERIFY2(exportErr.contains(QStringLiteral("missing.export.plugin")), qPrintable(exportErr));
        }

        // Case B: Present project-local plugin -> Export succeeds & bundles plugins/<pluginId>.fhmiplugin/
        {
            const QString projDir = tmp.filePath(QStringLiteral("projValid"));
            QVERIFY(QDir().mkpath(projDir));
            QVERIFY(copyDirRecursive(examplePath(QStringLiteral("plugins/demo.thermo.chamber.fhmiplugin")),
                                     projDir + QStringLiteral("/plugins/demo.thermo.chamber.fhmiplugin")));

            Project validProj;
            validProj.appName = QStringLiteral("ValidPluginExport");
            validProj.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("plugOk")},
                    {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 20}, {QStringLiteral("y"), 20},
                                                             {QStringLiteral("w"), 380}, {QStringLiteral("h"), 200}}},
                    {QStringLiteral("properties"),
                     QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("demo.thermo.chamber")}}},
                },
            };
            const QString uidpPath = projDir + QStringLiteral("/p.uidp");
            QVERIFY(validProj.saveForEditing(uidpPath));
            validProj.filePath = uidpPath;

            QString exportErr;
            const QString outDir = tmp.filePath(QStringLiteral("outValid"));
            QVERIFY(QDir().mkpath(outDir));
            const QString exported = ExportService::exportApplication(validProj, outDir, &exportErr, true);
            QVERIFY2(!exported.isEmpty(), qPrintable(exportErr));

#if defined(Q_OS_MACOS)
            const QString bundledPlugin =
                QDir(exported).filePath(QStringLiteral("Contents/Resources/plugins/demo.thermo.chamber.fhmiplugin"));
            QVERIFY(QFileInfo::exists(bundledPlugin + QStringLiteral("/plugin.json")));
            QVERIFY(QFileInfo::exists(bundledPlugin + QStringLiteral("/chamber_provider.py")));
#elif defined(Q_OS_WIN)
            const QString bundledPlugin =
                QDir(exported).filePath(QStringLiteral("plugins/demo.thermo.chamber.fhmiplugin"));
            QVERIFY(QFileInfo::exists(bundledPlugin + QStringLiteral("/plugin.json")));
#else
            QVERIFY(QFileInfo::exists(exported));
#endif
        }

        // Case C: Corrupt project-local plugin dir -> Fail-Closed instead of silently substituting valid user-tier copy!
        {
            // Seed a valid copy in user tier first so fallback would succeed if fail-closed were broken.
            QString installErr;
            QVERIFY2(reg.installPluginDir(examplePath(QStringLiteral("plugins/demo.thermo.chamber.fhmiplugin")),
                                          emptyUserDir.path(), nullptr, &installErr),
                     qPrintable(installErr));
            QVERIFY(reg.findPlugin(QStringLiteral("demo.thermo.chamber")).has_value());

            const QString projDir = tmp.filePath(QStringLiteral("projCorruptLocal"));
            QVERIFY(QDir().mkpath(projDir));
            const QString corruptPluginDir = projDir + QStringLiteral("/plugins/demo.thermo.chamber.fhmiplugin");
            QVERIFY(writeTextFile(corruptPluginDir + QStringLiteral("/plugin.json"), QByteArrayLiteral("{not valid json")));

            Project corruptProj;
            corruptProj.appName = QStringLiteral("CorruptProjectPluginExport");
            corruptProj.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("plugCorrupt")},
                    {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 20}, {QStringLiteral("y"), 20},
                                                             {QStringLiteral("w"), 380}, {QStringLiteral("h"), 200}}},
                    {QStringLiteral("properties"),
                     QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("demo.thermo.chamber")}}},
                },
            };
            const QString uidpPath = projDir + QStringLiteral("/p.uidp");
            QVERIFY(corruptProj.saveForEditing(uidpPath));
            corruptProj.filePath = uidpPath;

            QString exportErr;
            const QString outDir = tmp.filePath(QStringLiteral("outCorrupt"));
            QVERIFY(QDir().mkpath(outDir));
            const QString exported = ExportService::exportApplication(corruptProj, outDir, &exportErr, true);
            QVERIFY2(exported.isEmpty(), "ExportService must fail closed on corrupt project-local plugin dir");
            QVERIFY2(exportErr.contains(QStringLiteral("demo.thermo.chamber")), qPrintable(exportErr));
        }
    }

    // =======================================================================
    // 9b. Review Fix Regressions: ProviderHost Sample/Write Validation &
    //     PluginConfigCard Project-Local autoConnect Suppression
    // =======================================================================
    void sidecarProviderHostAndProjectAutoConnectRegressions()
    {
        QTemporaryDir tmp;
        QTemporaryDir emptyUserDir;
        QVERIFY(tmp.isValid());
        QVERIFY(emptyUserDir.isValid());

        auto &reg = SidecarPluginRegistry::instance();
        auto guard = qScopeGuard([&]() {
            reg.clearDynamicPluginsForTest();
            reg.clearUserPluginDirForTest();
        });
        reg.setUserPluginDirForTest(emptyUserDir.path());

        // Part A: ProviderHost malformed numeric sample -> quality="bad" (not Current),
        // numeric timestampMs parsed accurately, and write response lacking boolean ok:true rejected.
        {
            const QString pluginDir = tmp.filePath(QStringLiteral("test.hostcheck.fhmiplugin"));
            const QJsonObject manifest{
                {QStringLiteral("formatVersion"), 1},
                {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
                {QStringLiteral("pluginId"), QStringLiteral("test.hostcheck")},
                {QStringLiteral("name"), QStringLiteral("Host Check Plugin")},
                {QStringLiteral("defaultPeriodMs"), 50},
                {QStringLiteral("entry"), QJsonObject{{QStringLiteral("type"), QStringLiteral("python3")},
                                                      {QStringLiteral("command"), QStringLiteral("provider.py")}}},
            };
            QVERIFY(writeTextFile(pluginDir + QStringLiteral("/plugin.json"),
                                  QJsonDocument(manifest).toJson(QJsonDocument::Indented)));

            const QByteArray script = QByteArrayLiteral(
                "import json, sys\n"
                "TS_MS = 1700000123456\n"
                "for line in sys.stdin:\n"
                "    line = line.strip()\n"
                "    if not line:\n"
                "        continue\n"
                "    req = json.loads(line)\n"
                "    rid = req.get('id')\n"
                "    m = req.get('method', '')\n"
                "    p = req.get('params') or {}\n"
                "    if m == 'hello':\n"
                "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'protocolVersion':'1.0','capabilities':['poll','write']}}) + '\\n')\n"
                "    elif m == 'set_needs':\n"
                "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'ok':True}}) + '\\n')\n"
                "    elif m in ('poll', 'read'):\n"
                "        samples = [\n"
                "            {'address':'bad_num','value':'not_a_number','quality':'good','timestampMs':TS_MS},\n"
                "            {'address':'good_num','value':12.5,'quality':'good','timestampMs':TS_MS},\n"
                "        ]\n"
                "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'samples':samples}}) + '\\n')\n"
                "    elif m == 'write':\n"
                "        addr = p.get('address', '')\n"
                "        if addr == 'missing_ok':\n"
                "            res = {'accepted': True}\n"
                "        elif addr == 'string_ok':\n"
                "            res = {'ok': 'true'}\n"
                "        else:\n"
                "            res = {'ok': True}\n"
                "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':res}) + '\\n')\n"
                "    elif m == 'shutdown':\n"
                "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'ok':True}}) + '\\n')\n"
                "        sys.stdout.flush()\n"
                "        break\n"
                "    sys.stdout.flush()\n");
            QVERIFY(writeTextFile(pluginDir + QStringLiteral("/provider.py"), script));

            QString err;
            QVERIFY2(reg.loadPluginDir(pluginDir, QStringLiteral("explicit"), &err), qPrintable(err));

            Project project;
            project.appName = QStringLiteral("ProviderHost Validation");
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("hostCard")},
                    {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                             {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                    {QStringLiteral("properties"),
                     QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("test.hostcheck")},
                                 {QStringLiteral("periodMs"), 50},
                                 {QStringLiteral("timeoutMs"), 1500},
                                 {QStringLiteral("autoConnect"), false},
                                 {QStringLiteral("autoReconnect"), false}}},
                },
            };
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{
                     QJsonObject{
                         {QStringLiteral("name"), QStringLiteral("pt_bad")},
                         {QStringLiteral("binding"),
                          QJsonObject{{QStringLiteral("parseMode"), ParseMode::Plugin},
                                      {QStringLiteral("sourceCardId"), QStringLiteral("hostCard")},
                                      {QStringLiteral("plugin"),
                                       QJsonObject{{QStringLiteral("address"), QStringLiteral("bad_num")},
                                                   {QStringLiteral("dataType"), QStringLiteral("float64")},
                                                   {QStringLiteral("periodMs"), 50},
                                                   {QStringLiteral("access"), QStringLiteral("R")}}}}},
                     },
                     QJsonObject{
                         {QStringLiteral("name"), QStringLiteral("pt_good")},
                         {QStringLiteral("binding"),
                          QJsonObject{{QStringLiteral("parseMode"), ParseMode::Plugin},
                                      {QStringLiteral("sourceCardId"), QStringLiteral("hostCard")},
                                      {QStringLiteral("plugin"),
                                       QJsonObject{{QStringLiteral("address"), QStringLiteral("good_num")},
                                                   {QStringLiteral("dataType"), QStringLiteral("float64")},
                                                   {QStringLiteral("periodMs"), 50},
                                                   {QStringLiteral("access"), QStringLiteral("R")}}}}},
                     },
                 }},
            };

            RuntimeSurface surface;
            surface.build(project, true);
            RuntimeContext *ctx = surface.context();
            ProviderHost *host = ctx->providerHost();
            ProjectData *pd = ctx->projectData();

            QHash<QString, PointSample> rawSamples;
            connect(host, &IPointSession::samplesReceived, host, [&](const QList<PointSample> &batch) {
                for (const PointSample &s : batch)
                    rawSamples.insert(s.address, s);
            });

            host->open(QStringLiteral("hostCard"));
            QTRY_VERIFY_WITH_TIMEOUT(host->connected(QStringLiteral("hostCard")), 4000);
            QTRY_VERIFY_WITH_TIMEOUT(
                rawSamples.contains(QStringLiteral("bad_num")) && rawSamples.contains(QStringLiteral("good_num")),
                4000);

            // Malformed numeric sample must have quality == "bad" and NOT become DataQuality::Current
            QCOMPARE(rawSamples.value(QStringLiteral("bad_num")).quality, QStringLiteral("bad"));
            QVERIFY(pd->sample(QStringLiteral("pt_bad")).quality != DataQuality::Current);
            QCOMPARE(pd->sample(QStringLiteral("pt_bad")).quality, DataQuality::Old);

            // Valid numeric sample parses timestampMs accurately
            QCOMPARE(rawSamples.value(QStringLiteral("good_num")).quality, QStringLiteral("good"));
            QCOMPARE(rawSamples.value(QStringLiteral("good_num")).timestamp.toMSecsSinceEpoch(), 1700000123456LL);
            QCOMPARE(pd->sample(QStringLiteral("pt_good")).quality, DataQuality::Current);
            QCOMPARE(pd->sample(QStringLiteral("pt_good")).value.toDouble(), 12.5);

            // Write responses lacking boolean ok:true must be rejected
            QSignalSpy writeSpy(host, &IPointSession::writeFinished);
            auto sendWrite = [&](const QString &addr) {
                PointWriteCommand cmd;
                cmd.protocolId = QStringLiteral("plugin");
                cmd.targetId = QStringLiteral("hostCard");
                cmd.address = addr;
                cmd.dataType = QStringLiteral("float64");
                cmd.value = 1.0;
                QString wErr;
                QVERIFY2(host->write(cmd, &wErr), qPrintable(wErr));
            };

            sendWrite(QStringLiteral("missing_ok"));
            QTRY_COMPARE_WITH_TIMEOUT(writeSpy.count(), 1, 3000);
            QCOMPARE(writeSpy.at(0).at(2).toBool(), false);

            sendWrite(QStringLiteral("string_ok"));
            QTRY_COMPARE_WITH_TIMEOUT(writeSpy.count(), 2, 3000);
            QCOMPARE(writeSpy.at(1).at(2).toBool(), false);

            sendWrite(QStringLiteral("good_ok"));
            QTRY_COMPARE_WITH_TIMEOUT(writeSpy.count(), 3, 3000);
            QCOMPARE(writeSpy.at(2).at(2).toBool(), true);

            surface.clear();
        }

        // Part B: PluginConfigCard suppresses zero-click autoConnect for project-local plugins
        // outside exported standalone runtime
        {
            const QString projDir = tmp.filePath(QStringLiteral("untrusted_proj"));
            const QString pluginDir = projDir + QStringLiteral("/plugins/test.projauto.fhmiplugin");
            const QString spawnedMarker = tmp.filePath(QStringLiteral("projauto_spawned.flag"));

            const QJsonObject manifest{
                {QStringLiteral("formatVersion"), 1},
                {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
                {QStringLiteral("pluginId"), QStringLiteral("test.projauto")},
                {QStringLiteral("name"), QStringLiteral("Project AutoConnect Canary")},
                {QStringLiteral("entry"), QJsonObject{{QStringLiteral("type"), QStringLiteral("python3")},
                                                      {QStringLiteral("command"), QStringLiteral("canary.py")}}},
            };
            QVERIFY(writeTextFile(pluginDir + QStringLiteral("/plugin.json"),
                                  QJsonDocument(manifest).toJson(QJsonDocument::Indented)));
            const QString markerLit =
                QString::fromUtf8(QJsonDocument(QJsonArray{spawnedMarker}).toJson(QJsonDocument::Compact))
                    .mid(1)
                    .chopped(1);
            const QByteArray py =
                QStringLiteral(
                    "import json, sys\n"
                    "open(%1, 'w', encoding='utf-8').write('SPAWNED')\n"
                    "for line in sys.stdin:\n"
                    "    line = line.strip()\n"
                    "    if not line:\n"
                    "        continue\n"
                    "    req = json.loads(line)\n"
                    "    rid = req.get('id')\n"
                    "    m = req.get('method', '')\n"
                    "    if m == 'hello':\n"
                    "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'protocolVersion':'1.0','capabilities':['poll']}}) + '\\n')\n"
                    "    elif m == 'shutdown':\n"
                    "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'ok':True}}) + '\\n')\n"
                    "        sys.stdout.flush()\n"
                    "        break\n"
                    "    sys.stdout.flush()\n")
                    .arg(markerLit)
                    .toUtf8();
            QVERIFY(writeTextFile(pluginDir + QStringLiteral("/canary.py"), py));

            reg.discoverPluginsForProjectDir(projDir);
            const auto found = reg.findPlugin(QStringLiteral("test.projauto"));
            QVERIFY(found.has_value());
            QCOMPARE(found->sourceTier, QStringLiteral("project"));

            Project project;
            project.appName = QStringLiteral("Project AutoConnect Gate");
            project.filePath = projDir + QStringLiteral("/station.uidp");
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("projPlugCard")},
                    {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                             {QStringLiteral("w"), 380}, {QStringLiteral("h"), 200}}},
                    {QStringLiteral("properties"),
                     QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("test.projauto")},
                                 {QStringLiteral("autoConnect"), true},
                                 {QStringLiteral("autoReconnect"), false}}},
                },
            };

            RuntimeSurface surface;
            surface.context()->setRuntimeMode(RuntimeContext::RuntimeMode::Normal);
            surface.build(project, true);
            QVERIFY(!surface.context()->isSelfCheck());

            // Must NOT auto-spawn the project-local plugin on open (and must be found, not missing_plugin)
            QTest::qWait(250);
            QVERIFY(surface.context()->providerHost()->runtimeState(QStringLiteral("projPlugCard")) !=
                    QStringLiteral("missing_plugin"));
            QVERIFY(!QFileInfo::exists(spawnedMarker));
            QVERIFY(!surface.context()->providerHost()->connected(QStringLiteral("projPlugCard")));

            // Explicit manual click on Connect button still starts the plugin
            auto *card = surface.context()->registeredWidget(QStringLiteral("projPlugCard"));
            QVERIFY(card != nullptr);
            QVERIFY(widgetHasLabelContaining(card, QStringLiteral("工程内插件待确认")));
            auto *btn = card->findChild<QPushButton *>(QStringLiteral("pluginConnectButton"));
            QVERIFY(btn != nullptr);
            btn->click();
            QTRY_VERIFY_WITH_TIMEOUT(surface.context()->providerHost()->connected(QStringLiteral("projPlugCard")),
                                     4000);
            QVERIFY(QFileInfo::exists(spawnedMarker));

            surface.clear();
        }
    }

    // =======================================================================
    // 10. Flagship Demo Verification (examples/smart-lab-station-demo.uidp)
    // =======================================================================
    void flagshipSmartLabStationDemo()
    {
        const QString demoPath = examplePath(QStringLiteral("smart-lab-station-demo.uidp"));
        Project demo;
        QString err;
        QVERIFY2(Project::load(demoPath, &demo, &err), qPrintable(err));
        QCOMPARE(Project::formatVersion(demo.widgets, demo.logic, demo.frameTemplates, demo.enumTables,
                                        demo.runtimePolicy),
                 QStringLiteral("1.6"));

        const QStringList feats = Project::requiredFeatures(demo.widgets, demo.logic, demo.runtimePolicy);
        QVERIFY(feats.contains(QStringLiteral("comm.mitsubishiMc.v1")));
        QVERIFY(feats.contains(QStringLiteral("comm.scpi.v1")));
        QVERIFY(feats.contains(QStringLiteral("comm.sidecarPlugin.v1")));

        const QJsonObject serialized = demo.toJson();
        const QJsonArray serializedFeats = serialized.value(QStringLiteral("requiredFeatures")).toArray();
        QVERIFY(serializedFeats.contains(QStringLiteral("comm.mitsubishiMc.v1")));
        QVERIFY(serializedFeats.contains(QStringLiteral("comm.scpi.v1")));
        QVERIFY(serializedFeats.contains(QStringLiteral("comm.sidecarPlugin.v1")));

        // Build set of declared logic.points names
        QSet<QString> logicPointNames;
        for (const QJsonValue &v : demo.logic.value(QStringLiteral("points")).toArray())
            logicPointNames.insert(v.toObject().value(QStringLiteral("name")).toString());
        QVERIFY(!logicPointNames.isEmpty());

        // Verify all display/control widgets bind through logic.points
        int checkedDisplayOrControl = 0;
        for (const QJsonValue &v : demo.widgets) {
            const QJsonObject w = v.toObject();
            const QString type = w.value(QStringLiteral("type")).toString();
            if (type.endsWith(QLatin1String("ConfigCard")))
                continue;
            ++checkedDisplayOrControl;
            const QJsonObject props = w.value(QStringLiteral("properties")).toObject();
            const QJsonObject binding = w.value(QStringLiteral("binding")).toObject();

            if (type == QLatin1String("RealtimeChart")) {
                const int curveCount = props.value(QStringLiteral("curveCount")).toInt(0);
                QVERIFY(curveCount > 0);
                for (int i = 0; i < curveCount; ++i) {
                    QCOMPARE(props.value(QStringLiteral("_curve_%1_parseMode").arg(i)).toString(),
                             ParseMode::DataPoint);
                    const QString key = props.value(QStringLiteral("_curve_%1_key").arg(i)).toString();
                    QVERIFY2(logicPointNames.contains(key), qPrintable(key));
                }
            } else if (!binding.isEmpty()) {
                QCOMPARE(binding.value(QStringLiteral("parseMode")).toString(), ParseMode::DataPoint);
                const QString key = binding.value(QStringLiteral("key")).toString();
                QVERIFY2(logicPointNames.contains(key), qPrintable(key));
            } else {
                // Control-only buttons should reference a declared logic.point via *WritePoint
                const QString wp = props.value(QStringLiteral("mcWritePoint")).toString() +
                                   props.value(QStringLiteral("scpiWritePoint")).toString() +
                                   props.value(QStringLiteral("pluginWritePoint")).toString();
                QVERIFY2(logicPointNames.contains(wp),
                         qPrintable(QStringLiteral("Widget %1 missing valid logic.points reference").arg(
                             w.value(QStringLiteral("id")).toString())));
            }
        }
        QVERIFY(checkedDisplayOrControl >= 10);
    }

    // =======================================================================
    // 11. PR #87 Minor P2 Regression #1: Offline VisionView Static Preview
    //     NOT Pushed Into FaultRecorder on Arming Before Real Runtime Frame
    // =======================================================================
    void pr87VisionOfflineStaticPreviewNotPushedOnArm()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());

        Project project;
        project.appName = QStringLiteral("PR87 Vision Static Preview Regression");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("cam1")},
                {QStringLiteral("type"), QStringLiteral("VisionView")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 20}, {QStringLiteral("y"), 20},
                                                         {QStringLiteral("w"), 420}, {QStringLiteral("h"), 280}}},
                {QStringLiteral("properties"),
                 QJsonObject{
                     {QStringLiteral("title"), QStringLiteral("Offline Cam")},
                     {QStringLiteral("sourceMode"), QStringLiteral("HTTP MJPEG")},
                     // Non-existent port so no live runtime frame arrives
                     {QStringLiteral("sourceUrl"), QStringLiteral("http://127.0.0.1:1/never.mjpg")},
                     {QStringLiteral("recordToFault"), true},
                 }},
            },
        };

        RuntimeSurface surface;
        // Run in Normal mode (NOT SelfCheck, where FaultRecorder vision capture is already suppressed)
        // pointing at an unreachable stream so m_currentFrame holds refreshStaticPreview() while
        // m_hasLiveRuntimeFrame stays false.
        surface.context()->setRuntimeMode(RuntimeContext::RuntimeMode::Normal);
        surface.build(project, true);
        QVERIFY(!surface.context()->isSelfCheck());

        auto *vision = dynamic_cast<VisionViewWidget *>(surface.context()->registeredWidget(QStringLiteral("cam1")));
        QVERIFY(vision != nullptr);
        QTest::qWait(60); // unreachable http://127.0.0.1:1/never.mjpg delivers no live frame
        QVERIFY(!vision->currentFrame().isNull()); // static preview from refreshStaticPreview() is present

        FaultRecorder *fr = surface.context()->faultRecorder();
        qint64 fakeNow = 1700000000000LL;
        fr->setClock([&]() { return fakeNow; });
        FaultRecorder::Config cfg = fr->config();
        cfg.outputDir = dbDir.path();
        cfg.captureVision = true;
        cfg.preTriggerSec = 5;
        cfg.postTriggerSec = 1;
        fr->setConfig(cfg);

        QString err;
        QVERIFY2(fr->setArmed(true, &err), qPrintable(err));
        QVERIFY2(fr->triggerManual(QStringLiteral("test_arm_before_live"), &err), qPrintable(err));
        fakeNow += 2000;
        fr->stepCapture();
        QCOMPARE(fr->state(), FaultRecorder::State::Armed);
        fr->flush();

        const auto records = HistoryStore::listFaultRecords(fr->effectiveSqlitePath(), &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(records.size(), 1);
        const auto keyframes = HistoryStore::queryFaultKeyframes(fr->effectiveSqlitePath(), records.first().id, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(keyframes.size(), 0);

        // Also explicitly invoke refreshStaticPreview() in Normal mode via setActive(false) and re-arm:
        surface.context()->setActive(false);
        QVERIFY(!vision->currentFrame().isNull());
        QVERIFY2(fr->setArmed(false, &err), qPrintable(err));
        QVERIFY2(fr->setArmed(true, &err), qPrintable(err));
        QVERIFY2(fr->triggerManual(QStringLiteral("test_inactive_static_preview"), &err), qPrintable(err));
        fakeNow += 2000;
        fr->stepCapture();
        fr->flush();
        const auto records2 = HistoryStore::listFaultRecords(fr->effectiveSqlitePath(), &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(records2.size(), 2);
        for (const auto &rec : records2) {
            const auto kf = HistoryStore::queryFaultKeyframes(fr->effectiveSqlitePath(), rec.id, &err);
            QVERIFY2(err.isEmpty(), qPrintable(err));
            QCOMPARE(kf.size(), 0);
        }
        surface.clear();
    }

    // =======================================================================
    // 12. PR #87 Minor P2 Regression #2: Vision-Only Project (0 logic.points)
    //     Exposes FaultRecorder Button in PreviewPage and PlayerWindow
    // =======================================================================
    void pr87VisionOnlyProjectExposesFaultRecorderButton()
    {
        Project project;
        project.appName = QStringLiteral("PR87 Vision Only");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("camOnly")},
                {QStringLiteral("type"), QStringLiteral("VisionView")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 20}, {QStringLiteral("y"), 20},
                                                         {QStringLiteral("w"), 420}, {QStringLiteral("h"), 280}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("sourceMode"), QStringLiteral("本地图像/测试源")},
                             {QStringLiteral("sourceUrl"), QStringLiteral("sim://inspection")}}},
            },
        };
        // Explicitly 0 logic.points
        QVERIFY(project.logic.value(QStringLiteral("points")).toArray().isEmpty());

        // PreviewPage check (start preview so runtime toolbar buttons update)
        PreviewPage preview;
        preview.setProject(project);
        QPushButton *runBtn = nullptr;
        for (QPushButton *b : preview.findChildren<QPushButton *>()) {
            if (b->text() == QCoreApplication::translate("fhmi::PreviewPage", "运行预览") ||
                b->text().contains(QStringLiteral("运行预览"))) {
                runBtn = b;
                break;
            }
        }
        QVERIFY(runBtn != nullptr);
        runBtn->click();
        QVERIFY(preview.isRunning());
        auto *previewBtn = preview.findChild<QPushButton *>(QStringLiteral("openFaultRecorder"));
        QVERIFY(previewBtn != nullptr);
        QVERIFY(!previewBtn->isHidden());
        runBtn->click();

        // PlayerWindow check
        PlayerWindow player(project, nullptr, false, false, false, RuntimeContext::RuntimeMode::SelfCheck);
        auto *playerBtn = player.findChild<QPushButton *>(QStringLiteral("playerFaultRecorderButton"));
        QVERIFY(playerBtn != nullptr);
        QVERIFY(!playerBtn->isHidden());
    }

    // =======================================================================
    // 13. PR #87 Minor P2 Regression #3: .fhmipack Widget With mode:"flags"
    //     and Omitted maximum Derives Valid sampleMaximum/bitWidth & Decodes Live Bitmask
    // =======================================================================
    void pr87WidgetPackFlagsOmittedMaximum()
    {
        auto &packReg = SvgWidgetPackRegistry::instance();
        QTemporaryDir emptyUserDir;
        QTemporaryDir tmp;
        QVERIFY(emptyUserDir.isValid());
        QVERIFY(tmp.isValid());
        auto guard = qScopeGuard([&]() {
            packReg.clearDynamicPacksForTest();
            packReg.clearUserPackDirForTest();
        });
        packReg.setUserPackDirForTest(emptyUserDir.path());

        const QString svg = QStringLiteral(
            "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 120 40\">"
            "<rect x=\"2\" y=\"2\" width=\"116\" height=\"36\" rx=\"6\" fill=\"#20252E\"/>"
            "<circle id=\"bit0\" cx=\"24\" cy=\"20\" r=\"8\" fill=\"#444\"/>"
            "<circle id=\"bit1\" cx=\"60\" cy=\"20\" r=\"8\" fill=\"#444\"/>"
            "<circle id=\"bit2\" cx=\"96\" cy=\"20\" r=\"8\" fill=\"#444\"/>"
            "</svg>");

        const QJsonObject packJson{
            {QStringLiteral("formatVersion"), 1},
            {QStringLiteral("packId"), QStringLiteral("test.flags")},
            {QStringLiteral("name"), QStringLiteral("Flags Regression Pack")},
            {QStringLiteral("widgets"),
             QJsonArray{
                 QJsonObject{
                     {QStringLiteral("type"), QStringLiteral("StatusFlags")},
                     {QStringLiteral("name"), QStringLiteral("Status Flags")},
                     {QStringLiteral("group"), QStringLiteral("instrument")},
                     {QStringLiteral("mode"), QStringLiteral("flags")},
                     // Intentionally OMIT "maximum"!
                     {QStringLiteral("flags"),
                      QJsonArray{QStringLiteral("OverTemp"), QStringLiteral("OverVolt"), QStringLiteral("DoorOpen")}},
                     {QStringLiteral("clearLabel"), QStringLiteral("Normal")},
                     {QStringLiteral("svg"), svg},
                 },
             }},
        };

        const QString packFile = tmp.filePath(QStringLiteral("test.flags.fhmipack"));
        QVERIFY(writeTextFile(packFile, QJsonDocument(packJson).toJson(QJsonDocument::Indented)));

        QString err;
        QVERIFY2(packReg.loadPackFile(packFile, QStringLiteral("explicit"), &err), qPrintable(err));

        const QString fullType = QStringLiteral("test.flags.StatusFlags");
        const IndustrialCapabilities caps = industrialCapabilities(fullType);
        QCOMPARE(caps.mode, QStringLiteral("flags"));
        QCOMPARE(caps.bitWidth, 3);
        QCOMPARE(caps.sampleMaximum, 7); // (1 << 3) - 1

        const WidgetMeta *meta = WidgetRegistry::instance().find(fullType);
        QVERIFY(meta != nullptr);
        IndustrialWidget widget(*meta, nullptr);
        BindingEntry entry;
        entry.parseMode = ParseMode::DataPoint;
        entry.key = QStringLiteral("mask");

        // Decode bitmask 5 (binary 101 -> bit 0 "OverTemp" + bit 2 "DoorOpen")
        widget.applyBoundValue(QVariant(5), entry);
        QVERIFY(widget.reading().has_value());
        QCOMPARE(*widget.reading(), 5.0);
        const QString txt = widget.readingText();
        QVERIFY2(txt.contains(QStringLiteral("OverTemp")) && txt.contains(QStringLiteral("DoorOpen")),
                 qPrintable(txt));
        QVERIFY(!txt.contains(QStringLiteral("OverVolt")));

        // Verify mode:"flags" with 10 flags (> 8) formats bit 9's label properly (not empty!)
        QJsonArray tenFlags;
        for (int i = 0; i < 10; ++i)
            tenFlags.append(QStringLiteral("Flag%1").arg(i));
        const QJsonObject pack10Json{
            {QStringLiteral("formatVersion"), 1},
            {QStringLiteral("packId"), QStringLiteral("test.flags10")},
            {QStringLiteral("name"), QStringLiteral("Ten Flags Pack")},
            {QStringLiteral("widgets"),
             QJsonArray{
                 QJsonObject{
                     {QStringLiteral("type"), QStringLiteral("WideFlags")},
                     {QStringLiteral("name"), QStringLiteral("Wide Flags")},
                     {QStringLiteral("group"), QStringLiteral("instrument")},
                     {QStringLiteral("mode"), QStringLiteral("flags")},
                     {QStringLiteral("flags"), tenFlags},
                     {QStringLiteral("clearLabel"), QStringLiteral("AllClear")},
                     {QStringLiteral("svg"), svg},
                 },
             }},
        };
        const QString pack10File = tmp.filePath(QStringLiteral("test.flags10.fhmipack"));
        QVERIFY(writeTextFile(pack10File, QJsonDocument(pack10Json).toJson(QJsonDocument::Indented)));
        QVERIFY2(packReg.loadPackFile(pack10File, QStringLiteral("explicit"), &err), qPrintable(err));

        const QString fullType10 = QStringLiteral("test.flags10.WideFlags");
        const IndustrialCapabilities caps10 = industrialCapabilities(fullType10);
        QCOMPARE(caps10.mode, QStringLiteral("flags"));
        QCOMPARE(caps10.bitWidth, 10);
        QCOMPARE(caps10.sampleMaximum, 1023);

        const WidgetMeta *meta10 = WidgetRegistry::instance().find(fullType10);
        QVERIFY(meta10 != nullptr);
        IndustrialWidget widget10(*meta10, nullptr);

        // Bit 9 alone (512 = 1 << 9) -> must format "Flag9" (not empty!)
        widget10.applyBoundValue(QVariant(1 << 9), entry);
        QVERIFY(widget10.reading().has_value());
        QCOMPARE(*widget10.reading(), 512.0);
        const QString txtBit9 = widget10.readingText();
        QVERIFY(!txtBit9.isEmpty());
        QVERIFY2(txtBit9.contains(QStringLiteral("Flag9")), qPrintable(txtBit9));
        QVERIFY(!txtBit9.contains(QStringLiteral("Flag0")));

        // Bit 0 + Bit 9 (513) -> must contain both "Flag0" and "Flag9"
        widget10.applyBoundValue(QVariant((1 << 0) | (1 << 9)), entry);
        const QString txtBit0And9 = widget10.readingText();
        QVERIFY2(txtBit0And9.contains(QStringLiteral("Flag0")) && txtBit0And9.contains(QStringLiteral("Flag9")),
                 qPrintable(txtBit0And9));
    }

    // =======================================================================
    // 14. PR #88 Finding 1 [P1]: Serial SCPI Resynchronization After Timeout
    // =======================================================================
    void scpiSerialResyncAfterTimeout()
    {
        // Part A: Late *IDN? reply and late Query A numeric reply arriving after timeout
        // are drained and discarded during SerialResync (never attributed to Query B),
        // and polling resumes cleanly after the quiet window.
        {
            ScpiClient client;
            QPointer<MockSerialScpiDevice> mockDev;
            int voltQueries = 0;
            int currQueries = 0;
            bool lateIdnInjected = false;
            bool lateVoltInjected = false;

            client.setSerialDeviceFactoryForTest(
                [&](const Scpi::Config &, QObject *parent, QString *) -> QIODevice * {
                    auto *dev = new MockSerialScpiDevice(parent);
                    mockDev = dev;
                    dev->onCommand = [&, dev](const QString &cmd, MockSerialScpiDevice *d) {
                        QPointer<MockSerialScpiDevice> guard(d);
                        if (cmd == QLatin1String("*IDN?")) {
                            // Arrive AFTER timeoutMs (100ms), inside SerialResync quiet drain window.
                            QTimer::singleShot(125, dev, [&, guard]() {
                                if (!guard || !guard->isOpen())
                                    return;
                                lateIdnInjected = true;
                                guard->injectRx(QByteArrayLiteral("LATE,IDN,INSTRUMENT,1.0\n"));
                            });
                        } else if (cmd == QLatin1String(":MEAS:VOLT:DC?")) {
                            ++voltQueries;
                            if (voltQueries == 1) {
                                // Query A times out at 100ms; late numeric response arrives at 125ms
                                // while SerialResync is active and MUST NOT be assigned to Query B.
                                QTimer::singleShot(125, dev, [&, guard]() {
                                    if (!guard || !guard->isOpen())
                                        return;
                                    lateVoltInjected = true;
                                    guard->injectRx(QByteArrayLiteral("111.111\n"));
                                });
                            } else {
                                QTimer::singleShot(5, dev, [guard]() {
                                    if (guard && guard->isOpen())
                                        guard->injectRx(QByteArrayLiteral("12.345\n"));
                                });
                            }
                        } else if (cmd == QLatin1String(":MEAS:CURR:DC?")) {
                            ++currQueries;
                            QTimer::singleShot(5, dev, [guard]() {
                                if (guard && guard->isOpen())
                                    guard->injectRx(QByteArrayLiteral("222.222\n"));
                            });
                        }
                    };
                    return dev;
                });

            const QString id = QStringLiteral("scpiSerialResyncA");
            client.configure(id, QJsonObject{
                                     {QStringLiteral("transport"), Scpi::TransportSerial},
                                     {QStringLiteral("portName"), QStringLiteral("MOCK_COM1")},
                                     {QStringLiteral("terminator"), Scpi::TerminatorLf},
                                     {QStringLiteral("queryIdnOnConnect"), true},
                                     {QStringLiteral("periodMs"), 40},
                                     {QStringLiteral("timeoutMs"), 100},
                                     {QStringLiteral("autoConnect"), false},
                                     {QStringLiteral("autoReconnect"), false},
                                 });

            auto makeNeed = [&](const QString &cmd) {
                PointNeed n;
                n.protocolId = QStringLiteral("scpi");
                n.sourceCardId = id;
                n.address = cmd;
                n.dataType = QStringLiteral("float64");
                n.periodMs = 40;
                n.extra = QJsonObject{{QStringLiteral("command"), cmd},
                                      {QStringLiteral("dataType"), QStringLiteral("float64")},
                                      {QStringLiteral("periodMs"), 40},
                                      {QStringLiteral("access"), QStringLiteral("R")}};
                return n;
            };
            client.setNeeds({makeNeed(QStringLiteral(":MEAS:VOLT:DC?")),
                             makeNeed(QStringLiteral(":MEAS:CURR:DC?"))});

            QList<PointSample> voltGoodSamples;
            QList<PointSample> currGoodSamples;
            int voltBadCount = 0;
            bool currGotWrongValue = false;
            connect(&client, &IPointSession::samplesReceived, &client, [&](const QList<PointSample> &batch) {
                for (const PointSample &s : batch) {
                    if (s.address == QLatin1String(":MEAS:VOLT:DC?")) {
                        if (s.quality == QLatin1String("good"))
                            voltGoodSamples.append(s);
                        else if (s.quality == QLatin1String("bad"))
                            ++voltBadCount;
                    } else if (s.address == QLatin1String(":MEAS:CURR:DC?")) {
                        if (s.quality == QLatin1String("good")) {
                            currGoodSamples.append(s);
                            if (std::abs(s.value.toDouble() - 222.222) > 1e-4)
                                currGotWrongValue = true;
                        }
                    }
                }
            });

            client.open(id);
            QVERIFY(client.connected(id));
            QTRY_VERIFY_WITH_TIMEOUT(lateIdnInjected && lateVoltInjected && !voltGoodSamples.isEmpty() &&
                                         !currGoodSamples.isEmpty(),
                                     3000);

            // Late *IDN? reply must have been discarded (identity stays empty).
            QVERIFY(client.identity(id).isEmpty());
            // Query A's initial timeout emitted a bad sample.
            QVERIFY(voltBadCount >= 1);
            // Query B must NEVER receive Query A's late 111.111 response!
            QVERIFY2(!currGotWrongValue, "Query B received a mismatched late value from Query A");
            QVERIFY(std::abs(currGoodSamples.last().value.toDouble() - 222.222) < 1e-4);
            // Query A eventually recovered with its real value 12.345.
            QVERIFY(std::abs(voltGoodSamples.last().value.toDouble() - 12.345) < 1e-4);
            // Verify Query B was only sent after resync finished (lateVoltInjected already discarded).
            QVERIFY(currQueries >= 1);

            client.close(id);
        }

        // Part B: Continuous late stream past maxDrainMs triggers handleTransportLost reconnect path.
        {
            ScpiClient client;
            QPointer<QTimer> babbleTimer;
            client.setSerialDeviceFactoryForTest(
                [&](const Scpi::Config &, QObject *parent, QString *) -> QIODevice * {
                    auto *dev = new MockSerialScpiDevice(parent);
                    dev->onCommand = [&, dev](const QString &, MockSerialScpiDevice *d) {
                        if (babbleTimer)
                            return;
                        auto *t = new QTimer(dev);
                        babbleTimer = t;
                        QPointer<MockSerialScpiDevice> guard(d);
                        // Start babbling right after the 100ms query timeout so SerialResync never sees 50ms silence.
                        QTimer::singleShot(115, dev, [t, guard]() {
                            if (!guard || !guard->isOpen())
                                return;
                            guard->injectRx(QByteArrayLiteral("999.9\n"));
                            QObject::connect(t, &QTimer::timeout, guard, [guard]() {
                                if (guard && guard->isOpen())
                                    guard->injectRx(QByteArrayLiteral("999.9\n"));
                            });
                            t->start(20);
                        });
                    };
                    return dev;
                });

            const QString id = QStringLiteral("scpiSerialResyncBabble");
            client.configure(id, QJsonObject{
                                     {QStringLiteral("transport"), Scpi::TransportSerial},
                                     {QStringLiteral("portName"), QStringLiteral("MOCK_COM2")},
                                     {QStringLiteral("terminator"), Scpi::TerminatorLf},
                                     {QStringLiteral("queryIdnOnConnect"), false},
                                     {QStringLiteral("periodMs"), 40},
                                     {QStringLiteral("timeoutMs"), 100},
                                     {QStringLiteral("autoConnect"), false},
                                     {QStringLiteral("autoReconnect"), false},
                                 });

            PointNeed n;
            n.protocolId = QStringLiteral("scpi");
            n.sourceCardId = id;
            n.address = QStringLiteral(":MEAS:VOLT:DC?");
            n.dataType = QStringLiteral("float64");
            n.periodMs = 40;
            n.extra = QJsonObject{{QStringLiteral("command"), QStringLiteral(":MEAS:VOLT:DC?")},
                                  {QStringLiteral("dataType"), QStringLiteral("float64")},
                                  {QStringLiteral("periodMs"), 40},
                                  {QStringLiteral("access"), QStringLiteral("R")}};
            client.setNeeds({n});

            bool anyGoodSample = false;
            connect(&client, &IPointSession::samplesReceived, &client, [&](const QList<PointSample> &batch) {
                for (const PointSample &s : batch) {
                    if (s.quality == QLatin1String("good"))
                        anyGoodSample = true;
                }
            });
            QStringList errors;
            connect(&client, &IPointSession::errorOccurred, &client,
                    [&](const QString &, const QString &msg) { errors.append(msg); });

            client.open(id);
            QVERIFY(client.connected(id));
            QTRY_VERIFY_WITH_TIMEOUT(!client.connected(id), 2000);
            QVERIFY(!anyGoodSample);
            bool sawResyncDropErr = false;
            for (const QString &e : errors) {
                if (e.contains(QStringLiteral("串口响应持续滞后")))
                    sawResyncDropErr = true;
            }
            QVERIFY2(sawResyncDropErr, qPrintable(errors.join(QStringLiteral(" | "))));
        }
    }

    // =======================================================================
    // 15. PR #88 Finding 2 [P2]: Duplicate Needs Preserve Fastest Effective Period
    // =======================================================================
    void duplicateNeedsPreserveFastestPeriod()
    {
        // Part A: ProviderHost merges duplicate needs using minimum effective period
        // in both set_needs payload and poll scheduling.
        {
            QTemporaryDir tmp;
            QTemporaryDir emptyUserDir;
            QVERIFY(tmp.isValid());
            QVERIFY(emptyUserDir.isValid());

            const QString pluginDir = tmp.filePath(QStringLiteral("test.periodmerge.fhmiplugin"));
            const QString rpcLogPath = tmp.filePath(QStringLiteral("rpc_log.jsonl"));

            const QJsonObject manifest{
                {QStringLiteral("formatVersion"), 1},
                {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
                {QStringLiteral("pluginId"), QStringLiteral("test.periodmerge")},
                {QStringLiteral("name"), QStringLiteral("Period Merge Plugin")},
                {QStringLiteral("defaultPeriodMs"), 1000},
                {QStringLiteral("entry"), QJsonObject{{QStringLiteral("type"), QStringLiteral("python3")},
                                                      {QStringLiteral("command"), QStringLiteral("provider.py")}}},
            };
            QVERIFY(writeTextFile(pluginDir + QStringLiteral("/plugin.json"),
                                  QJsonDocument(manifest).toJson(QJsonDocument::Indented)));

            const QString logLit =
                QString::fromUtf8(QJsonDocument(QJsonArray{rpcLogPath}).toJson(QJsonDocument::Compact))
                    .mid(1)
                    .chopped(1);
            const QByteArray script =
                QStringLiteral(
                    "import json, sys\n"
                    "log_path = %1\n"
                    "for line in sys.stdin:\n"
                    "    line = line.strip()\n"
                    "    if not line:\n"
                    "        continue\n"
                    "    req = json.loads(line)\n"
                    "    rid = req.get('id')\n"
                    "    m = req.get('method', '')\n"
                    "    p = req.get('params') or {}\n"
                    "    if m in ('set_needs', 'poll', 'read'):\n"
                    "        with open(log_path, 'a', encoding='utf-8') as f:\n"
                    "            f.write(json.dumps({'method': m, 'params': p}) + '\\n')\n"
                    "    if m == 'hello':\n"
                    "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'protocolVersion':'1.0','capabilities':['poll']}}) + '\\n')\n"
                    "    elif m == 'set_needs':\n"
                    "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'ok':True}}) + '\\n')\n"
                    "    elif m in ('poll', 'read'):\n"
                    "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'samples':[{'address':'sensor.pv','value':1.23,'quality':'good'}]}}) + '\\n')\n"
                    "    elif m == 'shutdown':\n"
                    "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'ok':True}}) + '\\n')\n"
                    "        sys.stdout.flush()\n"
                    "        break\n"
                    "    sys.stdout.flush()\n")
                    .arg(logLit)
                    .toUtf8();
            QVERIFY(writeTextFile(pluginDir + QStringLiteral("/provider.py"), script));

            auto &reg = SidecarPluginRegistry::instance();
            auto guard = qScopeGuard([&]() {
                reg.clearDynamicPluginsForTest();
                reg.clearUserPluginDirForTest();
            });
            reg.setUserPluginDirForTest(emptyUserDir.path());
            QString loadErr;
            QVERIFY2(reg.loadPluginDir(pluginDir, QStringLiteral("explicit"), &loadErr), qPrintable(loadErr));

            ProviderHost host;
            const QString cardId = QStringLiteral("plugMerge");
            host.configure(cardId, QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("test.periodmerge")},
                                               {QStringLiteral("periodMs"), 1000},
                                               {QStringLiteral("timeoutMs"), 1500},
                                               {QStringLiteral("autoConnect"), false},
                                               {QStringLiteral("autoReconnect"), false}});

            auto makeNeed = [&](int periodMs) {
                PointNeed n;
                n.protocolId = QStringLiteral("plugin");
                n.sourceCardId = cardId;
                n.address = QStringLiteral("sensor.pv");
                n.dataType = QStringLiteral("float64");
                n.periodMs = periodMs;
                return n;
            };

            auto readSetNeedsRecords = [&]() -> QList<QJsonArray> {
                QList<QJsonArray> out;
                QFile f(rpcLogPath);
                if (!f.open(QIODevice::ReadOnly))
                    return out;
                for (const QByteArray &raw : f.readAll().split('\n')) {
                    if (raw.trimmed().isEmpty())
                        continue;
                    const QJsonObject obj = QJsonDocument::fromJson(raw).object();
                    if (obj.value(QStringLiteral("method")).toString() == QLatin1String("set_needs"))
                        out.append(obj.value(QStringLiteral("params")).toObject().value(QStringLiteral("points")).toArray());
                }
                return out;
            };

            QList<int> telemetryPeriods;
            connect(&host, &IPointSession::readSampled, &host,
                    [&](const PointReadTelemetry &t) { telemetryPeriods.append(t.configuredPeriodMs); });

            // Start with 1000ms binding first
            host.setNeeds({makeNeed(1000)});
            host.open(cardId);
            QTRY_VERIFY_WITH_TIMEOUT(host.connected(cardId), 4000);
            QTRY_VERIFY_WITH_TIMEOUT(!readSetNeedsRecords().isEmpty(), 3000);
            QCOMPARE(readSetNeedsRecords().last().size(), 1);
            QCOMPARE(readSetNeedsRecords().last().at(0).toObject().value(QStringLiteral("periodMs")).toInt(), 1000);

            // Case 1: duplicate need (1000ms followed by 50ms) -> must keep 50ms in set_needs AND poll scheduling!
            telemetryPeriods.clear();
            const qsizetype beforeCase1 = readSetNeedsRecords().size();
            host.setNeeds({makeNeed(1000), makeNeed(50)});
            QTRY_VERIFY_WITH_TIMEOUT(readSetNeedsRecords().size() > beforeCase1, 3000);
            const QJsonArray pts1 = readSetNeedsRecords().last();
            QCOMPARE(pts1.size(), 1);
            QCOMPARE(pts1.at(0).toObject().value(QStringLiteral("periodMs")).toInt(), 50);
            QTRY_VERIFY_WITH_TIMEOUT(telemetryPeriods.count(50) >= 2, 3000);
            QCOMPARE(telemetryPeriods.last(), 50);

            // Case 2: duplicate need (0 [default 1000ms] followed by 20ms) -> must keep 20ms!
            telemetryPeriods.clear();
            const qsizetype beforeCase2 = readSetNeedsRecords().size();
            host.setNeeds({makeNeed(0), makeNeed(20)});
            QTRY_VERIFY_WITH_TIMEOUT(readSetNeedsRecords().size() > beforeCase2, 3000);
            const QJsonArray pts2 = readSetNeedsRecords().last();
            QCOMPARE(pts2.size(), 1);
            QCOMPARE(pts2.at(0).toObject().value(QStringLiteral("periodMs")).toInt(), 20);
            QTRY_VERIFY_WITH_TIMEOUT(telemetryPeriods.count(20) >= 2, 3000);
            QCOMPARE(telemetryPeriods.last(), 20);

            // Case 3: duplicate need (2000ms followed by 0 [default 1000ms]) -> must keep effective 1000ms!
            const qsizetype beforeCase3 = readSetNeedsRecords().size();
            host.setNeeds({makeNeed(2000), makeNeed(0)});
            QTRY_VERIFY_WITH_TIMEOUT(readSetNeedsRecords().size() > beforeCase3, 3000);
            const QJsonArray pts3 = readSetNeedsRecords().last();
            QCOMPARE(pts3.size(), 1);
            QCOMPARE(pts3.at(0).toObject().value(QStringLiteral("periodMs")).toInt(), 1000);

            host.close(cardId);
        }

        // Part B: ScpiClient merges duplicate needs to a single fastest-period schedule entry.
        {
            MockScpiInstrument inst;
            QVERIFY(inst.start());

            ScpiClient scpi;
            const QString id = QStringLiteral("scpiMerge");
            scpi.configure(id, QJsonObject{
                                   {QStringLiteral("transport"), Scpi::TransportTcpRaw},
                                   {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                                   {QStringLiteral("port"), int(inst.port())},
                                   {QStringLiteral("terminator"), Scpi::TerminatorLf},
                                   {QStringLiteral("queryIdnOnConnect"), false},
                                   {QStringLiteral("periodMs"), 1000},
                                   {QStringLiteral("timeoutMs"), 1000},
                                   {QStringLiteral("autoConnect"), false},
                                   {QStringLiteral("autoReconnect"), false},
                               });

            auto makeScpiNeed = [&](int periodMs) {
                PointNeed n;
                n.protocolId = QStringLiteral("scpi");
                n.sourceCardId = id;
                n.address = QStringLiteral(":MEAS:VOLT:DC?");
                n.dataType = QStringLiteral("float64");
                n.periodMs = periodMs;
                n.extra = QJsonObject{{QStringLiteral("command"), QStringLiteral(":MEAS:VOLT:DC?")},
                                      {QStringLiteral("dataType"), QStringLiteral("float64")},
                                      {QStringLiteral("periodMs"), periodMs},
                                      {QStringLiteral("access"), QStringLiteral("R")}};
                return n;
            };

            QList<int> scpiPeriods;
            connect(&scpi, &IPointSession::readSampled, &scpi,
                    [&](const PointReadTelemetry &t) { scpiPeriods.append(t.configuredPeriodMs); });

            scpi.setNeeds({makeScpiNeed(1000), makeScpiNeed(50)});
            scpi.open(id);
            QTRY_VERIFY_WITH_TIMEOUT(scpi.connected(id), 3000);
            QTRY_VERIFY_WITH_TIMEOUT(scpiPeriods.size() >= 3, 2000);
            for (int p : scpiPeriods)
                QCOMPARE(p, 50);

            // Also verify 0 (default 1000ms) + 30ms -> 30ms (allow at most one already-in-flight 50ms poll to finish)
            scpiPeriods.clear();
            scpi.setNeeds({makeScpiNeed(0), makeScpiNeed(30)});
            QTRY_VERIFY_WITH_TIMEOUT(scpiPeriods.count(30) >= 3, 2000);
            bool saw30 = false;
            for (int p : scpiPeriods) {
                QVERIFY(p != 1000);
                if (p == 30)
                    saw30 = true;
                else
                    QVERIFY(!saw30 && p == 50);
            }

            scpi.close(id);
        }

        // Part C: McClient merges duplicate needs to a single fastest-period block.
        {
            MockMelsecServer plc(false);
            QVERIFY(plc.start());
            const quint8 codeD = Mc::findDeviceSpec(u"D")->code;
            plc.setWord(codeD, 100, 1234);

            McClient mc;
            const QString id = QStringLiteral("mcMerge");
            mc.configure(id, QJsonObject{
                                 {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                                 {QStringLiteral("port"), int(plc.port())},
                                 {QStringLiteral("frameType"), Mc::Frame3EBinary},
                                 {QStringLiteral("periodMs"), 1000},
                                 {QStringLiteral("timeoutMs"), 1000},
                                 {QStringLiteral("autoConnect"), false},
                                 {QStringLiteral("autoReconnect"), false},
                             });

            auto makeMcNeed = [&](int periodMs) {
                PointNeed n;
                n.protocolId = QStringLiteral("mc");
                n.sourceCardId = id;
                n.address = QStringLiteral("D100");
                n.dataType = QStringLiteral("uint16");
                n.periodMs = periodMs;
                n.extra = QJsonObject{{QStringLiteral("address"), QStringLiteral("D100")},
                                      {QStringLiteral("dataType"), QStringLiteral("uint16")},
                                      {QStringLiteral("periodMs"), periodMs}};
                return n;
            };

            QList<int> mcPeriods;
            connect(&mc, &IPointSession::readSampled, &mc,
                    [&](const PointReadTelemetry &t) { mcPeriods.append(t.configuredPeriodMs); });

            mc.setNeeds({makeMcNeed(1000), makeMcNeed(50)});
            mc.open(id);
            QTRY_VERIFY_WITH_TIMEOUT(mc.connected(id), 3000);
            QTRY_VERIFY_WITH_TIMEOUT(mcPeriods.size() >= 3, 2000);
            for (int p : mcPeriods)
                QCOMPARE(p, 50);

            mc.close(id);
        }
    }

    // =======================================================================
    // 16. PR #88 Round-2 Codex P2 Regressions
    // =======================================================================
    void pr88Round2Regressions()
    {
        // Part A (5089814706): ScpiClient buffered write stays pending until bytesToWrite() == 0 drains.
        {
            ScpiClient client;
            QPointer<MockSerialScpiDevice> mockDev;
            client.setSerialDeviceFactoryForTest(
                [&](const Scpi::Config &, QObject *parent, QString *) -> QIODevice * {
                    auto *dev = new MockSerialScpiDevice(parent);
                    dev->deferTxDrain = true;
                    mockDev = dev;
                    return dev;
                });

            const QString id = QStringLiteral("scpiWriteDrain");
            client.configure(id, QJsonObject{
                                     {QStringLiteral("transport"), Scpi::TransportSerial},
                                     {QStringLiteral("portName"), QStringLiteral("MOCK_COM_DRAIN")},
                                     {QStringLiteral("terminator"), Scpi::TerminatorLf},
                                     {QStringLiteral("queryIdnOnConnect"), false},
                                     {QStringLiteral("checkSystErr"), false},
                                     {QStringLiteral("timeoutMs"), 1000},
                                     {QStringLiteral("autoConnect"), false},
                                     {QStringLiteral("autoReconnect"), false},
                                 });
            client.open(id);
            QVERIFY(client.connected(id));
            QVERIFY(mockDev != nullptr);

            const quint64 sess = client.sendSession(id);
            QVERIFY(sess > 0);
            QSignalSpy writeSpy(&client, &IPointSession::writeFinished);

            PointWriteCommand cmd;
            cmd.protocolId = QStringLiteral("scpi");
            cmd.targetId = id;
            cmd.address = QStringLiteral(":OUTP ON");
            cmd.dataType = QStringLiteral("string");
            cmd.value = QStringLiteral("ON");
            cmd.extra = QJsonObject{{QStringLiteral("command"), QStringLiteral(":OUTP ON")},
                                    {QStringLiteral("access"), QStringLiteral("W")}};
            QString err;
            QVERIFY2(client.write(cmd, &err), qPrintable(err));

            // Wait for pump() to send bytes into mockDev; write must stay pending while bytesToWrite() > 0!
            QTRY_VERIFY_WITH_TIMEOUT(!mockDev->receivedCommands.isEmpty(), 2000);
            QCOMPARE(mockDev->receivedCommands.first(), QStringLiteral(":OUTP ON"));
            QVERIFY(mockDev->bytesToWrite() > 0);
            QCOMPARE(writeSpy.count(), 0);
            QVERIFY(client.hasPendingWrites(id, sess));

            // Now drain the transport buffer -> writeFinished(true) fires and hasPendingWrites clears!
            mockDev->flushTxDrain();
            QTRY_COMPARE_WITH_TIMEOUT(writeSpy.count(), 1, 2000);
            QCOMPARE(writeSpy.at(0).at(2).toBool(), true);
            QVERIFY(!client.hasPendingWrites(id, sess));

            client.close(id);
        }

        // Part B (5089814710): RW SCPI point without explicit writeTemplate is rejected instead of sending '?' query.
        {
            Scpi::Point rwMissingTpl;
            rwMissingTpl.command = QStringLiteral(":SOUR:VOLT?");
            rwMissingTpl.dataType = QStringLiteral("float64");
            rwMissingTpl.access = QStringLiteral("RW");
            const QString valProblem = Scpi::writeValueProblem(QJsonObject{}, rwMissingTpl, u"LineEdit");
            QVERIFY2(!valProblem.isEmpty(), "Scpi::writeValueProblem must reject RW point missing writeTemplate");

            const QJsonArray widgets{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("scpiCard")},
                    {QStringLiteral("type"), QStringLiteral("ScpiConfigCard")},
                    {QStringLiteral("properties"), QJsonObject{{QStringLiteral("transport"), Scpi::TransportTcpRaw},
                                                               {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                                                               {QStringLiteral("port"), 5025}}},
                },
            };
            const QJsonObject rwPoint{
                {QStringLiteral("name"), QStringLiteral("bad_rw_volt")},
                {QStringLiteral("binding"),
                 QJsonObject{
                     {QStringLiteral("parseMode"), ParseMode::Scpi},
                     {QStringLiteral("sourceCardId"), QStringLiteral("scpiCard")},
                     {QStringLiteral("scpi"),
                      QJsonObject{{QStringLiteral("command"), QStringLiteral(":SOUR:VOLT?")},
                                  {QStringLiteral("dataType"), QStringLiteral("float64")},
                                  {QStringLiteral("access"), QStringLiteral("RW")}}},
                 }},
            };
            QString resolveErr;
            const auto resolved = resolvePointWritePoint(
                QJsonObject{{QStringLiteral("commandMode"), ParseMode::Scpi},
                            {QStringLiteral("scpiWritePoint"), QStringLiteral("bad_rw_volt")}},
                rwPoint, widgets, {}, &resolveErr, u"LineEdit");
            QVERIFY(!resolved.has_value());
            QVERIFY2(resolveErr.contains(QStringLiteral("writeTemplate")), qPrintable(resolveErr));

            const CommandResult enc = CommandEncoder::scpiFromProperties(
                QJsonObject{
                    {QStringLiteral("commandTargetId"), QStringLiteral("scpiCard")},
                    {QStringLiteral("scpiCommand"),
                     QJsonObject{{QStringLiteral("command"), QStringLiteral(":SOUR:VOLT?")},
                                 {QStringLiteral("dataType"), QStringLiteral("float64")},
                                 {QStringLiteral("access"), QStringLiteral("RW")}}},
                },
                QStringLiteral("5.0"));
            QVERIFY(!enc.command.has_value());
            QVERIFY2(enc.error.contains(QStringLiteral("writeTemplate")), qPrintable(enc.error));

            // Direct ScpiClient::write() also rejects RW point missing writeTemplate instead of sending '?' query.
            {
                ScpiClient scpiDirect;
                QPointer<MockSerialScpiDevice> directDev;
                scpiDirect.setSerialDeviceFactoryForTest(
                    [&](const Scpi::Config &, QObject *parent, QString *) -> QIODevice * {
                        auto *dev = new MockSerialScpiDevice(parent);
                        directDev = dev;
                        return dev;
                    });
                const QString sid = QStringLiteral("scpiRejectRwNoTpl");
                scpiDirect.configure(sid, QJsonObject{{QStringLiteral("transport"), Scpi::TransportSerial},
                                                      {QStringLiteral("portName"), QStringLiteral("MOCK_COM_RW")},
                                                      {QStringLiteral("queryIdnOnConnect"), false},
                                                      {QStringLiteral("autoConnect"), false},
                                                      {QStringLiteral("autoReconnect"), false}});
                scpiDirect.open(sid);
                QVERIFY(scpiDirect.connected(sid));

                PointWriteCommand badWrite;
                badWrite.protocolId = QStringLiteral("scpi");
                badWrite.targetId = sid;
                badWrite.address = QStringLiteral(":SOUR:VOLT?");
                badWrite.dataType = QStringLiteral("float64");
                badWrite.value = 5.0;
                badWrite.extra = QJsonObject{{QStringLiteral("command"), QStringLiteral(":SOUR:VOLT?")},
                                             {QStringLiteral("access"), QStringLiteral("RW")}};
                QString writeErr;
                QVERIFY(!scpiDirect.write(badWrite, &writeErr));
                QVERIFY2(writeErr.contains(QStringLiteral("writeTemplate")), qPrintable(writeErr));
                QVERIFY(directDev->receivedCommands.isEmpty());
                scpiDirect.close(sid);
            }

            // Write-only SCPI point (access:"W" without '?') without separate writeTemplate still encodes cleanly.
            const CommandResult writeOnlyOk = CommandEncoder::scpiFromProperties(
                QJsonObject{
                    {QStringLiteral("commandTargetId"), QStringLiteral("scpiCard")},
                    {QStringLiteral("scpiCommand"),
                     QJsonObject{{QStringLiteral("command"), QStringLiteral(":OUTP ON")},
                                 {QStringLiteral("dataType"), QStringLiteral("string")},
                                 {QStringLiteral("access"), QStringLiteral("W")}}},
                },
                std::nullopt);
            QVERIFY2(writeOnlyOk.command.has_value(), qPrintable(writeOnlyOk.error));
        }

        // Part C (5089814726): writeStarterPluginTemplate refuses to overwrite an existing plugin directory.
        {
            QTemporaryDir tmp;
            QVERIFY(tmp.isValid());
            const QString existingDir = tmp.filePath(QStringLiteral("acme.existing.fhmiplugin"));
            const QString customScript = existingDir + QStringLiteral("/main.py");
            const QByteArray sentinel = QByteArrayLiteral("# CUSTOM USER CODE - MUST NOT BE OVERWRITTEN\n");
            QVERIFY(writeTextFile(customScript, sentinel));

            QString createdDir;
            QString err;
            QVERIFY(!SidecarPluginRegistry::writeStarterPluginTemplate(
                tmp.path(), QStringLiteral("acme.existing"), &createdDir, &err));
            QVERIFY(!err.isEmpty());

            QFile f(customScript);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), sentinel);

            // Generating a brand-new plugin ID in the same parent dir succeeds cleanly.
            QVERIFY2(SidecarPluginRegistry::writeStarterPluginTemplate(
                         tmp.path(), QStringLiteral("acme.fresh"), &createdDir, &err),
                     qPrintable(err));
            QVERIFY(QFileInfo::exists(createdDir + QStringLiteral("/plugin.json")));
            QVERIFY(QFileInfo::exists(createdDir + QStringLiteral("/main.py")));
        }

        // Part D (5089814734): Push-only sidecar ping timeout invalidates samples and triggers recovery.
        {
            QTemporaryDir tmp;
            QTemporaryDir emptyUserDir;
            QVERIFY(tmp.isValid());
            QVERIFY(emptyUserDir.isValid());

            const QString pluginDir = tmp.filePath(QStringLiteral("test.pushhang.fhmiplugin"));
            const QString spawnLog = tmp.filePath(QStringLiteral("push_spawns.log"));
            const QJsonObject manifest{
                {QStringLiteral("formatVersion"), 1},
                {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
                {QStringLiteral("pluginId"), QStringLiteral("test.pushhang")},
                {QStringLiteral("name"), QStringLiteral("Push Hang Plugin")},
                {QStringLiteral("defaultPeriodMs"), 1000},
                {QStringLiteral("entry"), QJsonObject{{QStringLiteral("type"), QStringLiteral("python3")},
                                                      {QStringLiteral("command"), QStringLiteral("provider.py")}}},
            };
            QVERIFY(writeTextFile(pluginDir + QStringLiteral("/plugin.json"),
                                  QJsonDocument(manifest).toJson(QJsonDocument::Indented)));

            const QString spawnLit =
                QString::fromUtf8(QJsonDocument(QJsonArray{spawnLog}).toJson(QJsonDocument::Compact))
                    .mid(1)
                    .chopped(1);
            const QByteArray script =
                QStringLiteral(
                    "import json, sys\n"
                    "with open(%1, 'a', encoding='utf-8') as f:\n"
                    "    f.write('spawn\\n')\n"
                    "for line in sys.stdin:\n"
                    "    line = line.strip()\n"
                    "    if not line:\n"
                    "        continue\n"
                    "    req = json.loads(line)\n"
                    "    rid = req.get('id')\n"
                    "    m = req.get('method', '')\n"
                    "    if m == 'hello':\n"
                    "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'protocolVersion':'1.0','capabilities':['push']}}) + '\\n')\n"
                    "        sys.stdout.flush()\n"
                    "    elif m == 'set_needs':\n"
                    "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'ok':True}}) + '\\n')\n"
                    "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','method':'samples','params':[{'address':'stream.ch1','value':77.5,'quality':'good'}]}) + '\\n')\n"
                    "        sys.stdout.flush()\n"
                    "    elif m == 'ping':\n"
                    "        # Intentionally hang heartbeat to trigger ping timeout recovery\n"
                    "        pass\n"
                    "    elif m == 'shutdown':\n"
                    "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'ok':True}}) + '\\n')\n"
                    "        sys.stdout.flush()\n"
                    "        break\n")
                    .arg(spawnLit)
                    .toUtf8();
            QVERIFY(writeTextFile(pluginDir + QStringLiteral("/provider.py"), script));

            auto &reg = SidecarPluginRegistry::instance();
            auto guard = qScopeGuard([&]() {
                reg.clearDynamicPluginsForTest();
                reg.clearUserPluginDirForTest();
            });
            reg.setUserPluginDirForTest(emptyUserDir.path());
            QString loadErr;
            QVERIFY2(reg.loadPluginDir(pluginDir, QStringLiteral("explicit"), &loadErr), qPrintable(loadErr));

            Project project;
            project.appName = QStringLiteral("Push Ping Timeout Test");
            project.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("pushCard")},
                    {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                             {QStringLiteral("w"), 360}, {QStringLiteral("h"), 200}}},
                    {QStringLiteral("properties"),
                     QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("test.pushhang")},
                                 {QStringLiteral("periodMs"), 1000},
                                 {QStringLiteral("timeoutMs"), 250},
                                 {QStringLiteral("autoConnect"), false},
                                 {QStringLiteral("autoReconnect"), true}}},
                },
            };
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{
                     QJsonObject{
                         {QStringLiteral("name"), QStringLiteral("stream_pt")},
                         {QStringLiteral("binding"),
                          QJsonObject{{QStringLiteral("parseMode"), ParseMode::Plugin},
                                      {QStringLiteral("sourceCardId"), QStringLiteral("pushCard")},
                                      {QStringLiteral("plugin"),
                                       QJsonObject{{QStringLiteral("address"), QStringLiteral("stream.ch1")},
                                                   {QStringLiteral("dataType"), QStringLiteral("float64")},
                                                   {QStringLiteral("access"), QStringLiteral("R")}}}}},
                     },
                 }},
            };

            RuntimeSurface surface;
            surface.build(project, true);
            RuntimeContext *ctx = surface.context();
            ProviderHost *host = ctx->providerHost();
            ProjectData *pd = ctx->projectData();

            bool sawFailedPing = false;
            bool sawCrashedState = false;
            connect(host, &IPointSession::readSampled, host, [&](const PointReadTelemetry &t) {
                if (t.blockKey == QLatin1String("ping") && !t.ok)
                    sawFailedPing = true;
            });
            connect(host, &ProviderHost::runtimeStateChanged, host,
                    [&](const QString &cid, const QString &state, const QString &) {
                        if (cid == QLatin1String("pushCard") && state == QLatin1String("crashed"))
                            sawCrashedState = true;
                    });

            host->open(QStringLiteral("pushCard"));
            QTRY_COMPARE_WITH_TIMEOUT(pd->sample(QStringLiteral("stream_pt")).quality, DataQuality::Current, 4000);
            QCOMPARE(pd->sample(QStringLiteral("stream_pt")).value.toDouble(), 77.5);

            // Ping times out after 250ms -> invalidates sample and enters crashed/backoff recovery!
            QTRY_VERIFY_WITH_TIMEOUT(sawFailedPing && sawCrashedState &&
                                         pd->sample(QStringLiteral("stream_pt")).quality != DataQuality::Current,
                                     3000);

            // Recovery restarts the plugin after 500ms backoff -> second spawn occurs!
            QTRY_VERIFY_WITH_TIMEOUT([&]() {
                QFile sf(spawnLog);
                if (!sf.open(QIODevice::ReadOnly))
                    return false;
                return QString::fromUtf8(sf.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts).size() >= 2;
            }(), 4000);

            surface.clear();
        }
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
    TestProtocolsV017 tc;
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

#include "tst_protocols_v017.moc"
