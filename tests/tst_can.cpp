#include "comm/can/can_discovery.h"
#include "comm/can/can_link.h"
#include "comm/can/isotp_transport.h"
#include "comm/can/j1939_transport.h"
#include "comm/can/zlg_api.h"
// CAN: the DBC parser and the signal codec against the golden vectors cantools produced, the bit timing against
// the reference rule's vectors, and the small text formats users type (IDs, inline signals, cansend lines, slcan).
#include "comm/can/slcan_protocol.h"
#include "core/can_channels.h"
#include "core/can_frame.h"
#include "core/can_signal.h"
#include "core/can_timing.h"
#include "core/command_encoder.h"
#include "core/dbc.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtTest/QtTest>

#include <cmath>
#include <memory>

using namespace fhmi;

namespace {

QByteArray readData(const QString &name)
{
    QFile file(QStringLiteral(FHMI_TEST_DATA_DIR "/") + name);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QJsonObject vectors(const QString &name)
{
    return QJsonDocument::fromJson(readData(name)).object();
}

std::shared_ptr<const CanDatabase> database()
{
    QString error;
    auto db = Dbc::parse(readData(QStringLiteral("can_vectors.dbc")), &error);
    return db ? std::make_shared<const CanDatabase>(*db) : nullptr;
}

QByteArray hex(const QString &text)
{
    return QByteArray::fromHex(text.toLatin1());
}

CanFrame isoTpFrame(quint32 id, QByteArray data, bool fd = false)
{
    return {id, id > Can::MaxStandardId, fd, fd, false, false, std::move(data), 1700000000000LL, 4000};
}

struct IsoTpProbe
{
    qint64 now = 0;
    QList<CanFrame> writes;
    QList<CanFrame> received;
    QList<QPair<CanFrame, QString>> finished;
    bool confirm = true;
    bool reject = false;
    IsoTpTransport transport{[this](const CanFrame &frame, QString *error) {
        if (reject) {
            *error = QStringLiteral("adapter rejected");
            return false;
        }
        writes.append(frame);
        if (confirm)
            transport.wireSent(frame);
        return true;
    }, [this] { return now; }};

    IsoTpProbe()
    {
        QObject::connect(&transport, &IsoTpTransport::transmitFinished, &transport,
                         [this](const CanFrame &frame, const QString &error) { finished.append({frame, error}); });
    }

    void feed(const CanFrame &frame)
    {
        if (const auto payload = transport.receive(frame))
            received.append(*payload);
    }

    void advance(int ms)
    {
        now += ms;
        transport.processTimers();
    }
};

QList<CanFrame> isoTpMultiFrame(quint32 id, const QByteArray &payload, bool fd = false)
{
    const int dl = fd ? 64 : 8;
    const auto ff = IsoTp::encodeFf(payload, dl);
    QList<CanFrame> frames{isoTpFrame(id, ff, fd)};
    int sn = 1;
    for (qsizetype offset = dl - (payload.size() <= 4095 ? 2 : 6); offset < payload.size(); offset += dl - 1) {
        auto cf = IsoTp::encodeCf(sn++, payload.mid(offset, dl - 1));
        IsoTp::padFrame(cf, fd, 0xCC);
        frames.append(isoTpFrame(id, cf, fd));
    }
    return frames;
}

// Doubles within a relative 1e-12, as the vectors ask; whole numbers exactly.
bool sameNumber(const QVariant &actual, const QJsonValue &expected)
{
    bool ok = false;
    const double value = actual.toDouble(&ok);
    if (!ok) {
        return false;
    }
    const double want = expected.toDouble();
    if (actual.typeId() == QMetaType::LongLong && std::fabs(want) < 9007199254740992.0) {
        return actual.toLongLong() == qint64(want);
    }
    return std::fabs(value - want) <= 1e-12 * std::max(1.0, std::fabs(want));
}

constexpr quint32 Dm1Pgn = 0xFECA;
constexpr quint32 BrmPgn = 0x0200;
constexpr quint32 BcpPgn = 0x0600;
constexpr auto Charger = J1939::GbChargerAddress;
constexpr auto Bms = J1939::GbBmsAddress;
constexpr auto Global = J1939::GlobalAddress;

CanFrame cm(quint8 sa, quint8 da, quint32 pgn, const QByteArray &header)
{
    CanFrame frame;
    frame.extended = true;
    frame.id = J1939::makeId(7, J1939::TpCmPgn, da, sa);
    frame.data = header.leftJustified(8, char(0xFF));
    J1939::writePgn(frame.data.data() + 5, pgn);
    return frame;
}

CanFrame dt(quint8 sa, quint8 da, int seq, const QByteArray &payload)
{
    CanFrame frame;
    frame.extended = true;
    frame.id = J1939::makeId(7, J1939::TpDtPgn, da, sa);
    frame.data = QByteArray(1, char(seq)) + payload.mid((seq - 1) * 7, 7).leftJustified(7, char(0xFF));
    frame.timestampMs = 1700000000000LL + seq;
    frame.receivedAtMs = 1000 + seq;
    return frame;
}

QByteArray brmPayload()
{
    auto bytes = hex("01010003D204E40C4341544C").leftJustified(49, char(0xFF));
    bytes.replace(24, 17, "LSVAA4187N2123456");
    return bytes;
}

struct TransportProbe
{
    explicit TransportProbe(J1939Transport::IdResolver resolve = {})
        : transport([this](const CanFrame &wire, QString *) {
              writes.append(wire);
              if (confirm)
                  transport.wireSent(wire);
              return true;
          }, std::move(resolve), [this] { return now; })
    {
        QObject::connect(&transport, &J1939Transport::transmitFinished, &transport,
                         [this](const auto &frame, const auto &error) { finished.append({frame, error}); });
    }

    void feed(const CanFrame &frame)
    {
        if (auto result = transport.receive(frame))
            received.append(*result);
    }

    void advance(int ms)
    {
        now += ms;
        transport.processTimers();
    }

    qint64 now = 1000;
    bool confirm = true;
    QList<CanFrame> writes;
    QList<CanFrame> received;
    QList<QPair<CanFrame, QString>> finished;
    J1939Transport transport;
};

} // namespace

class TestCan : public QObject
{
    Q_OBJECT

  private slots:
    void parseAndResolveCanChannels()
    {
        const QJsonArray json{QJsonObject{{"id", " can0 "}, {"name", " Drive "}},
                              QJsonObject{{"channel", " vcan1 "}, {"bitrate", "250K"}, {"canFd", false},
                                          {"dataBitrate", "5m"}, {"dbcFile", " drive.dbc "},
                                          {"canTransport", CanTransportMode::IsoTp}, {"canLocalAddress", " A1 "},
                                          {"canIsoTpRole", IsoTpRole::Ecu}}};
        const QJsonObject props{{"defaultAdapter", CanAdapter::Virtual}, {"dbcFile", "shared.dbc"},
                                {"canFd", true}, {"canTransport", CanTransportMode::J1939},
                                {"canTpIntervalMs", 50}, {"canLocalAddress", "56"}};
        QString error;
        auto channels = parseCanChannels(json, &error, props);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(channels.size(), 2);
        QCOMPARE(canChannelLabel(channels.first()), QStringLiteral("CAN0 · Drive"));
        QCOMPARE(channels.last().id, QStringLiteral("CAN1"));
        QCOMPARE(channels.last().bitrate, QStringLiteral("250k"));
        QCOMPARE(channels.last().dataBitrate, QStringLiteral("5M"));
        QCOMPARE(parseCanChannels(toJson(channels)), channels);
        QVERIFY(configuredCanChannels(props).isEmpty());
        QVERIFY(parseCanChannels(QJsonArray(), &error).isEmpty());
        QVERIFY(error.isEmpty());

        CanSettings defaults;
        defaults.adapter = CanAdapter::Virtual;
        defaults.channel = QStringLiteral("ignored");
        defaults.fd = true;
        defaults.transport = CanTransportMode::J1939;
        defaults.localAddress = QStringLiteral("56");
        defaults.tpIntervalMs = 50;
        const auto inherited = resolveCanChannelSettings(defaults, props, channels.first(), 0);
        QCOMPARE(inherited.channel, QString());
        QCOMPARE(inherited.bitrate, 500000u);
        QCOMPARE(inherited.dataBitrate, 2000000u);
        QCOMPARE(inherited.fd, true);
        QCOMPARE(inherited.localAddress, QStringLiteral("56"));
        QCOMPARE(inherited.transport, CanTransportMode::J1939);
        QCOMPARE(inherited.effectiveTpIntervalMs(), 50);
        const auto override = resolveCanChannelSettings(defaults, props, channels.last(), 1);
        QCOMPARE(override.channel, QStringLiteral("vcan1"));
        QCOMPARE(override.bitrate, 250000u);
        QCOMPARE(override.dataBitrate, 5000000u);
        QCOMPARE(override.fd, false);
        QCOMPARE(override.transport, CanTransportMode::IsoTp);
        QCOMPARE(override.localAddress, QStringLiteral("A1"));
        QCOMPARE(override.isoTpRole, IsoTpRole::Ecu);
        QCOMPARE(override.effectiveTpIntervalMs(), 0);
        QCOMPARE(effectiveCanChannelDbc(props, channels.first()), QStringLiteral("shared.dbc"));
        QCOMPARE(effectiveCanChannelDbc(props, channels.last()), QStringLiteral("drive.dbc"));
        QVERIFY(effectiveCanChannelFd(props, channels.first()));
        QVERIFY(!effectiveCanChannelFd(props, channels.last()));

        defaults.tpIntervalMs = 12;
        QCOMPARE(resolveCanChannelSettings(defaults, props, channels.last(), 1).effectiveTpIntervalMs(), 12);
        auto off = channels.last();
        off.canTransport = CanTransportMode::Off;
        QVERIFY(resolveCanChannelSettings(defaults, props, off, 1).localAddress.isEmpty());
        off.canTransport = CanTransportMode::Gb27930;
        off.canLocalAddress.clear();
        CanSettings disabled;
        disabled.adapter = CanAdapter::Virtual;
        QCOMPARE(resolveCanChannelSettings(disabled, props, off, 1).localAddress, QStringLiteral("56"));

        defaults.adapter = CanAdapter::SocketCan;
        QCOMPARE(resolveCanChannelSettings(defaults, props, {}, 2).channel, QStringLiteral("can2"));
        defaults.adapter = CanAdapter::Pcan;
        const QList<CanChannel> detected{{"0x51", "USB 1"}, {"0x53", "USB 3"}};
        QCOMPARE(resolveCanChannelSettings(defaults, props, {}, 1, detected).channel, QStringLiteral("0x53"));
        QVERIFY(resolveCanChannelSettings(defaults, props, {}, 2, detected).channel.isEmpty());
        defaults.adapter = CanAdapter::Zlg;
        auto channel = channels.first();
        QCOMPARE(resolveCanChannelSettings(defaults, props, channel, 1).channelIndex, 1);
        channel.zlgChannel = 0;
        QCOMPARE(resolveCanChannelSettings(defaults, props, channel, 1).channelIndex, 0);
    }

    void invalidCanChannels()
    {
        const QJsonObject zlg{{"defaultAdapter", CanAdapter::Zlg}, {"zlgModel", "USBCANFD-200U"}};
        const auto rejected = [](const QJsonValue &value, const QJsonObject &properties = {}) {
            QString error;
            const auto channels = parseCanChannels(value, &error, properties);
            return channels.isEmpty() && !error.isEmpty();
        };
        QVERIFY(rejected(QJsonObject()));
        QVERIFY(rejected(QJsonArray{0}));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"id", "CAN8"}}}));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"id", "can1"}}, QJsonObject{{"id", " CAN1 "}}}));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"id", "CAN1"}}, QJsonObject()}));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"zlgChannel", 1}}, QJsonObject()}, zlg));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"zlgChannel", 2}}}, zlg));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"zlgChannel", 1.5}}}));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"zlgChannel", 8}}}));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"bitrate", "7M"}}}));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"dataBitrate", "bogus"}}}));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"canFd", 1}}}));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"dbcFile", false}}}));
        QVERIFY(rejected(QJsonArray{QJsonObject{{"canTransport", "unknown"}}}));
        QJsonArray channels;
        for (int row = 0; row < 8; ++row)
            channels.append(QJsonObject());
        const auto full = parseCanChannels(channels);
        QCOMPARE(full.size(), 8);
        QCOMPARE(full.last().id, QStringLiteral("CAN7"));
        QVERIFY(rejected(channels, zlg));
        channels.append(QJsonObject());
        QVERIFY(rejected(channels));
    }

    void sharedVirtualBusDeliversToPeersOnly()
    {
        auto sender = CanBackend::create(CanAdapter::Virtual);
        auto peer = CanBackend::create(CanAdapter::Virtual);
        auto secondPeer = CanBackend::create(CanAdapter::Virtual);
        auto isolated = CanBackend::create(CanAdapter::Virtual);
        auto loopback = CanBackend::create(CanAdapter::Virtual);
        QVERIFY(sender && peer && secondPeer && isolated && loopback);
        QVERIFY(!CanAdapter::caps(CanAdapter::Virtual).channelList);
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        settings.channel = QStringLiteral(" VCAN0 ");
        QVERIFY(sender->open(settings, nullptr));
        settings.channel = QStringLiteral("vcan0");
        QVERIFY(peer->open(settings, nullptr));
        QVERIFY(secondPeer->open(settings, nullptr));
        settings.channel = QStringLiteral("vcan1");
        QVERIFY(isolated->open(settings, nullptr));
        settings.channel = QStringLiteral(" LoOpBaCk ");
        QVERIFY(loopback->open(settings, nullptr));
        QCOMPARE(sender->description(), QStringLiteral("虚拟 CAN vcan0"));
        QCOMPARE(loopback->description(), QStringLiteral("虚拟 CAN 回环"));
        QSignalSpy echoed(sender.get(), &CanBackend::framesReceived);
        QSignalSpy sent(sender.get(), &CanBackend::framesSent);
        QSignalSpy received(peer.get(), &CanBackend::framesReceived);
        QSignalSpy otherReceived(secondPeer.get(), &CanBackend::framesReceived);
        QSignalSpy isolatedReceived(isolated.get(), &CanBackend::framesReceived);
        QStringList loopbackOrder;
        connect(loopback.get(), &CanBackend::framesSent, this, [&] { loopbackOrder.append("sent"); });
        connect(loopback.get(), &CanBackend::framesReceived, this, [&] { loopbackOrder.append("received"); });
        CanFrame frame{0x100, false, false, false, false, false, hex("01 02")};
        frame.submissionId = 42;
        frame.tpWireToken = 7;
        QVERIFY(loopback->send(frame, nullptr));
        QCOMPARE(loopbackOrder, QStringList({"sent", "received"}));
        QVERIFY(sender->send(frame, nullptr));
        QCOMPARE(sent.size(), 1);
        QTRY_COMPARE(received.size(), 1);
        QTRY_COMPARE(otherReceived.size(), 1);
        const auto rx = received.first().first().value<QList<CanFrame>>().first();
        QCOMPARE(rx.data, frame.data);
        QCOMPARE(rx.id, frame.id);
        QCOMPARE(rx.submissionId, 0u);
        QCOMPARE(rx.tpWireToken, 0u);
        QVERIFY(rx.timestampMs > 0);
        QVERIFY(rx.receivedAtMs > 0);
        QVERIFY(echoed.isEmpty());
        QVERIFY(isolatedReceived.isEmpty());

        QVERIFY(sender->send(frame, nullptr));
        peer->close();
        settings.channel = QStringLiteral("vcan0");
        QVERIFY(peer->open(settings, nullptr));
        QTRY_COMPARE(otherReceived.size(), 2);
        QCOMPARE(received.size(), 1);
        QVERIFY(sender->send(frame, nullptr));
        QTRY_COMPARE(received.size(), 2);
        QCOMPARE(otherReceived.size(), 3);
    }

    void sharedVirtualBusCompletesTransport_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("ISO-TP FF-FC-CF") << CanTransportMode::IsoTp;
        QTest::newRow("J1939 RTS-CTS") << CanTransportMode::J1939;
    }

    void sharedVirtualBusCompletesTransport()
    {
        QFETCH(QString, mode);
        const bool isoTp = mode == CanTransportMode::IsoTp;
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        settings.channel = QStringLiteral("vcan0");
        settings.transport = mode;
        settings.localAddress = isoTp ? QString() : QStringLiteral("F4");
        settings.tpIntervalMs = 0;
        CanLink sender(nullptr, QStringLiteral("CAN0"));
        CanLink receiver(nullptr, QStringLiteral("CAN1"));
        QString error;
        QVERIFY2(sender.openAsync(settings, {}, {}, {}, &error), qPrintable(error));
        settings.isoTpRole = IsoTpRole::Ecu;
        settings.localAddress = isoTp ? QString() : QStringLiteral("56");
        QVERIFY2(receiver.open(settings, {}, {}, {}, &error), qPrintable(error));
        QTRY_VERIFY(sender.isConnected());
        QCOMPARE(sender.dataSource().endpoint, QStringLiteral("CAN0"));
        QVERIFY(sender.canSendTo(QStringLiteral("CAN0")));
        QVERIFY(!sender.canSendTo(QStringLiteral("CAN1")));

        QList<CanFrame> tx, responses, decoded;
        connect(&sender, &CanLink::canFrames, this, [&](const QList<CanFrame> &frames, bool sent) {
            if (sent)
                tx.append(frames);
        });
        connect(&receiver, &CanLink::canFrames, this, [&](const QList<CanFrame> &frames, bool sent) {
            if (sent)
                responses.append(frames);
        });
        connect(&receiver, &CanLink::frameDecoded, this, [&](const CanFrame &frame) {
            if (frame.tpPackets > 0)
                decoded.append(frame);
        });
        const auto payload = hex("2E F1 90") + QByteArrayLiteral("CAN VIRTUAL TEST");
        const quint32 id = isoTp ? 0x7E0 : J1939::makeId(7, BcpPgn, Charger, Bms);
        QVERIFY2(sender.sendFrame(isoTpFrame(id, payload), &error), qPrintable(error));
        QTRY_COMPARE(decoded.size(), 1);
        QTRY_VERIFY(!tx.isEmpty() && tx.last().tpPackets > 1);
        QVERIFY(!responses.isEmpty());
        QCOMPARE(decoded.first().id, id);
        QCOMPARE(decoded.first().data, payload);
        QCOMPARE(tx.last().data, payload);
        if (isoTp) {
            QCOMPARE(IsoTp::decodePci(tx.first())->type, IsoTp::PciType::Ff);
            QCOMPARE(IsoTp::decodePci(responses.first())->type, IsoTp::PciType::Fc);
            QCOMPARE(IsoTp::decodePci(tx.at(1))->type, IsoTp::PciType::Cf);
        } else {
            QCOMPARE(quint8(tx.first().data.at(0)), J1939::CmRts);
            QCOMPARE(quint8(responses.first().data.at(0)), J1939::CmCts);
            QCOMPARE(J1939::unpack(tx.at(1).id).pgn, J1939::TpDtPgn);
            QCOMPARE(quint8(responses.last().data.at(0)), J1939::CmEndOfMsgAck);
        }
        sender.close();
        QTRY_VERIFY(!sender.isBusy());
    }

    void j1939IdAndPgnCodec()
    {
        const QPair<quint32, quint32> ids[] = {
            {0x1C0256F4, BrmPgn}, {0x1C0656F4, BcpPgn}, {0x1C1156F4, 0x1100}, {0x1C1556F4, 0x1500},
            {0x1CEC56F4, J1939::TpCmPgn}, {0x1CEB56F4, J1939::TpDtPgn}, {0x18FECA00, Dm1Pgn},
        };
        for (const auto &[raw, pgn] : ids) {
            const auto id = J1939::unpack(raw);
            const bool pdu1 = pgn != Dm1Pgn;
            QCOMPARE(id.isPdu1, pdu1);
            QCOMPARE(id.priority, quint8(pdu1 ? 7 : 6));
            QCOMPARE(id.pgn, pgn);
            QCOMPARE(id.sa, quint8(pdu1 ? Bms : 0));
            QCOMPARE(id.da, quint8(pdu1 ? Charger : Global));
            QCOMPARE(id.ps, quint8(pdu1 ? Charger : 0xCA));
            QCOMPARE(J1939::makeId(id.priority, id.pgn, id.da, id.sa), raw);
            QCOMPARE(J1939::nonPriorityKey(raw), J1939::makeId(0, pgn, id.da, id.sa));
        }
        const auto paged = J1939::unpack(J1939::makeId(2, 0x3FECA, Charger, 1));
        QCOMPARE(paged.edp, 1);
        QCOMPARE(paged.dp, 1);
        QCOMPARE(paged.pgn, 0x3FECAu);
        QCOMPARE(paged.da, Global);
        char pgn[3];
        J1939::writePgn(pgn, paged.pgn);
        QCOMPARE(QByteArray(pgn, 3), hex("CAFE03"));
        QCOMPARE(J1939::readPgn(pgn), paged.pgn);

        QString error = QStringLiteral("old");
        QVERIFY(!J1939::parseNodeAddress(" \t", &error) && error.isEmpty());
        QCOMPARE(J1939::parseNodeAddress(" 0x56 "), std::optional<quint8>(Charger));
        QCOMPARE(J1939::parseNodeAddress("f4"), std::optional<quint8>(Bms));
        QCOMPARE(J1939::parseNodeAddress("00"), std::optional<quint8>(0));
        QCOMPARE(J1939::parseNodeAddress("FD"), std::optional<quint8>(0xFD));
        for (const auto *address : {"0xfe", "FF", "GG", "-1", "100"}) {
            QVERIFY(!J1939::parseNodeAddress(QString::fromLatin1(address), &error));
            QVERIFY(error.contains(QString::fromLatin1(address)));
        }

        CanFrame logical{0x18FECA00, true, false, false, false, false, QByteArray(J1939::MaxTpBytes, 'A')};
        logical.tpPackets = 255;
        QCOMPARE(Can::estimatedFrameSeconds(logical, 250000, 250000), 0.0);
        const auto bytes = QString::fromLatin1(logical.data.toHex());
        for (const auto &sample : {bytes, QStringLiteral("18FECA00#") + bytes, Can::frameLine(logical)}) {
            const auto parsed = Can::parseFrameSample(sample);
            QVERIFY2(parsed.error.isEmpty(), qPrintable(parsed.error));
            QCOMPARE(parsed.bytes, logical.data);
            QVERIFY(!parsed.fd);
        }
        QVERIFY(!Can::parseSendText(QStringLiteral("18FECA00##0") + bytes));
    }

    void isoTpPciAndChannelRules()
    {
        using namespace IsoTp;
        const auto decode = [](const QByteArray &bytes, bool fd = false) {
            return decodePci(isoTpFrame(0x7E8, bytes, fd));
        };
        const QByteArray request = hex("22 F1 90");
        QCOMPARE(encodeSf(request, false), hex("03 22 F1 90"));
        for (const bool fd : {false, true}) {
            for (const int length : {1, 7, 8, 24, 62}) {
                const QByteArray payload(length, char(0x62));
                auto data = encodeSf(payload, fd);
                if (!fd && length > 7) {
                    QVERIFY(data.isEmpty());
                    continue;
                }
                QCOMPARE(data.first(length <= 7 ? 1 : 2),
                         length <= 7 ? QByteArray(1, char(length)) : QByteArray(1, char(0)) + char(length));
                padFrame(data, fd, 0xCC);
                const auto pci = decode(data, fd);
                QVERIFY(pci);
                QCOMPARE(pci->type, PciType::Sf);
                QCOMPARE(pci->payload, payload);
            }
        }
        QVERIFY(encodeSf({}, false).isEmpty());
        QVERIFY(encodeSf(QByteArray(63, 'A'), true).isEmpty());
        QVERIFY(!decode(hex("00")));
        QVERIFY(!decode(hex("03 22 F1")));
        QVERIFY(!decode(QByteArray(8, char(0x08))));
        QVERIFY(!decode(hex("00 07").leftJustified(12, char(0xCC)), true));
        QVERIFY(!decode(hex("07 22").leftJustified(12, char(0xCC)), true));
        QVERIFY(!decode(hex("00 0B").leftJustified(12, char(0xCC)), true));
        QVERIFY(!decode(hex("00 08").leftJustified(10, char(0xCC)), true)); // invalid FD DLC

        for (const auto &entry : QList<QPair<int, QByteArray>>{{8, hex("10 08")}, {4095, hex("1F FF")},
                 {4096, hex("10 00 00 00 10 00")}, {MaxPayloadBytes, hex("10 00 00 00 40 00")}}) {
            const auto &[length, header] = entry;
            const QByteArray payload(length, char(0xFF));
            for (int txDl : {8, 64}) {
                if (length <= txDl - 2)
                    continue;
                const auto data = encodeFf(payload, txDl);
                QCOMPARE(data.size(), txDl);
                QVERIFY(data.startsWith(header));
                const auto pci = decode(data, txDl > 8);
                QVERIFY(pci);
                QCOMPARE(pci->type, PciType::Ff);
                QCOMPARE(pci->totalBytes, quint32(length));
                QCOMPARE(pci->payload, payload.first(txDl - header.size()));
            }
        }
        const auto overflow = decode(hex("10 00 00 00 40 01 00 00"));
        QVERIFY(overflow);
        QCOMPARE(overflow->type, PciType::OverflowFf);
        QCOMPARE(overflow->totalBytes, 16385u);
        QVERIFY(!decode(hex("10 00 00 00 0F FF 00 00")));
        QVERIFY(!decode(hex("10 06 00 00 00 00 00 00")));
        QVERIFY(!decode(hex("10 07 00 00 00 00 00 00")));
        QVERIFY(encodeFf(QByteArray(7, 'A'), 8).isEmpty());
        QVERIFY(!decode(hex("10 08 00 00 00 00 00")));
        QVERIFY(!decode(hex("10 3E").leftJustified(64, char(0)), true));
        for (int seq = 1; seq <= 35; ++seq) {
            const auto data = encodeCf(seq, request);
            QCOMPARE(quint8(data[0]), quint8(0x20 | (seq & 0x0F)));
            const auto cf = decode(data);
            QVERIFY(cf);
            QCOMPARE(cf->type, PciType::Cf);
            QCOMPARE(cf->sn, quint8(seq & 0x0F));
            QCOMPARE(cf->payload, request);
        }
        for (const auto status : {FlowStatus::Cts, FlowStatus::Wait, FlowStatus::Overflow}) {
            const auto fc = decode(encodeFc(status, 2, 0xF5));
            QVERIFY(fc);
            QCOMPARE(fc->type, PciType::Fc);
            QCOMPARE(fc->fs, status);
            QCOMPARE(fc->bs, 2);
            QCOMPARE(fc->stMin, 0xF5);
        }
        QVERIFY(!decode(hex("33 01 00")));
        QVERIFY(!decode(hex("30 00")));
        for (int raw = 0; raw <= 0xFF; ++raw)
            QCOMPARE(stMinMs(raw), raw <= 127 ? raw : raw >= 0xF1 && raw <= 0xF9 ? 1 : 127);
        const auto pads = IsoTpPadding::options();
        QCOMPARE(pads.size(), 5);
        const QList<std::optional<quint8>> padValues{0xCC, 0xFF, 0x00, 0xAA, std::nullopt};
        for (qsizetype i = 0; i < pads.size(); ++i) {
            const auto pad = IsoTpPadding::padByte(pads.at(i));
            QCOMPARE(pad, padValues.at(i));
            for (bool fd : {false, true}) {
                QByteArray data = request;
                padFrame(data, fd, pad);
                QCOMPARE(data, pad ? request.leftJustified(8, char(*pad)) : request);
            }
            int previous = 8;
            for (const int dl : {12, 16, 20, 24, 32, 48, 64}) {
                QByteArray data(previous + 1, 'A');
                const QByteArray expected = data.leftJustified(dl, char(pad.value_or(0xCC)));
                padFrame(data, true, pad);
                QCOMPARE(data, expected);
                previous = dl;
            }
        }

        QString error;
        const auto rules = Rules::parse("7E0:7E8, 0x7E1 -> 0x7E9;\n7DF = 7E8-7EF // OBD\n # comment\n18da/18DB",
                                        &error);
        QVERIFY2(rules, qPrintable(error));
        const CanId req{0x7E0, false}, resp{0x7E8, false}, func{0x7DF, false};
        const CanId req29{0x18DAF4F1, true}, resp29{0x18DAF1F4, true}, func29{0x18DB33F1, true};
        QVERIFY(rules->managesFrame(req) && rules->managesFrame(resp) && rules->managesFrame(func));
        QVERIFY(rules->managesFrame({0x7EF, false}) && !rules->managesFrame({0x7EF, true}));
        QVERIFY(rules->isFunctionalId(func) && rules->isFunctionalId(func29) && !rules->isFunctionalId(resp29));
        QCOMPARE(rules->flowControlTxIdForRx(resp, IsoTpRole::Tester, {}), std::optional(req));
        QVERIFY(!rules->flowControlTxIdForRx(req, IsoTpRole::Tester, {}));
        QCOMPARE(rules->flowControlTxIdForRx(req, IsoTpRole::Ecu, {}), std::optional(resp));
        QVERIFY(!rules->flowControlTxIdForRx(resp, IsoTpRole::Ecu, {}));
        QVERIFY(!rules->flowControlTxIdForRx(resp, IsoTpRole::Passive, {}));
        QCOMPARE(rules->flowControlTxIdForRx({0x7EA, false}, IsoTpRole::Tester, {}),
                 (std::optional<CanId>{{0x7E2, false}}));
        QVERIFY(!rules->flowControlRxIdForTx(func));
        const auto replyIds = rules->expectedReplyIds(func);
        QCOMPARE(replyIds.size(), 8);
        QCOMPARE(replyIds.front(), resp);
        QCOMPARE(replyIds.back().id, 0x7EFu);
        QCOMPARE(rules->expectedReplyIds(req), QList<CanId>{resp});
        QCOMPARE(rules->flowControlRxIdForTx(req29), std::optional(resp29));
        QCOMPARE(rules->peerDataIdForFc(resp29), std::optional(req29));
        QCOMPARE(rules->flowControlRxIdForTx({0x0CDAF4F1, true}), (std::optional<CanId>{{0x0CDAF1F4, true}}));
        QCOMPARE(rules->flowControlTxIdForRx({0x0CDAF1F4, true}, IsoTpRole::Tester, {}), std::optional(req29));
        QVERIFY(!rules->flowControlTxIdForRx(req29, IsoTpRole::Ecu, {}));
        QCOMPARE(rules->flowControlTxIdForRx(req29, IsoTpRole::Ecu, 0xF4), std::optional(resp29));
        QVERIFY(!rules->flowControlRxIdForTx({0x18DAFEF1, true}));
        QVERIFY(!rules->flowControlRxIdForTx({0x18DAF1F1, true}));
        QVERIFY(rules->expectedReplyIds(func29).contains(resp29));
        QCOMPARE(rules->matchesExpectedReplyId(func29, {0x0CDAF1A0, true}), std::optional(true));
        QCOMPARE(rules->matchesExpectedReplyId(func29, {0x18DAF0A0, true}), std::optional(false));
        QVERIFY(Rules::parse(""));
        QVERIFY(Rules::parse("18DAF4F1:18DAF1F4; 7E0:7E8 7E0:7E8"));
        for (const auto *entry : {"7E0", "7E0:7E0", "7E0:000007E8", "7E0:7E8 7E0:7E9", "7E0:7E8 7E1:7E8",
                                  "7DF:7EF-7E8", "7DF:7E8-18DAF1F4", "7DF:7DF-7EF", "7DF:7E8-7EF 7DF:7E0",
                                  "7DF:ZZZ", "7E0:20000000"}) {
            QVERIFY2(!Rules::parse(QString::fromLatin1(entry), &error), entry);
            QVERIFY(!error.isEmpty());
        }
    }

    void isoTpSamplesAndSignalRange()
    {
        static_assert(Can::MaxSignalBit == 32767);
        static_assert(J1939::MaxTpBytes == 1785);
        CanFrame logical = isoTpFrame(0x7E8, QByteArray(Can::MaxSignalBytes, char(0x80)), true);
        logical.tpPackets = 66;
        const QString bytes = QString::fromLatin1(logical.data.toHex());
        for (const auto &sample : {bytes, QStringLiteral("7E8#") + bytes, QStringLiteral("7E8##0") + bytes,
                                   Can::frameLine(logical)}) {
            const auto parsed = Can::parseFrameSample(sample);
            QVERIFY2(parsed.error.isEmpty(), qPrintable(parsed.error));
            QCOMPARE(parsed.bytes, logical.data);
        }
        QVERIFY(!Can::parseFrameSample(bytes + QStringLiteral("80")).error.isEmpty());
        QVERIFY(!Can::parseSendText(QStringLiteral("7E8#") + bytes + QStringLiteral("80"), nullptr, false, true));
        CanSignalDef lastBit;
        lastBit.start = Can::MaxSignalBit;
        lastBit.length = 1;
        QVERIFY(lastBit.validate(nullptr));
        QCOMPARE(lastBit.decode(logical.data).toInt(), 1);
        lastBit.length = 2;
        QVERIFY(!lastBit.validate(nullptr));
    }

    void isoTpPassiveAndActiveTransport()
    {
        using namespace IsoTp;
        const auto readVin = isoTpFrame(0x7E0, hex("03 22 F1 90 CC CC CC CC"));
        const QByteArray vin = "LSVAA4187N2123456";
        const auto response = hex("62 F1 90") + vin;
        const auto reply = isoTpMultiFrame(0x7E8, response);
        QCOMPARE(reply.size(), 3);
        CanSettings settings;
        settings.transport = CanTransportMode::IsoTp;
        settings.isoTpRole = IsoTpRole::Passive;
        IsoTpProbe probe;
        QVERIFY(probe.transport.configure(settings));
        probe.feed(readVin);
        probe.feed(reply.first());
        probe.advance(1400);
        probe.feed(isoTpFrame(0x7E0, hex("30 00 00")));
        probe.advance(1400); // Observed FC refreshes a passive receive session.
        probe.feed(reply.at(1));
        probe.feed(reply.at(2));
        QVERIFY(probe.writes.isEmpty());
        QCOMPARE(probe.received.size(), 2);
        QCOMPARE(probe.received.first().data, hex("22 F1 90"));
        QCOMPARE(probe.received.first().tpPackets, 1);
        QCOMPARE(probe.received.first().timestampMs, readVin.timestampMs);
        QCOMPARE(probe.received.first().receivedAtMs, readVin.receivedAtMs);
        QCOMPARE(probe.received.last().data, response);
        QCOMPARE(probe.received.last().tpPackets, 3);

        settings.isoTpRole = IsoTpRole::Tester;
        QVERIFY(probe.transport.configure(settings));
        probe.received.clear();
        const auto request = isoTpFrame(0x7E0, hex("22 F1 90"));
        QVERIFY(probe.transport.startTransmit(request));
        QCOMPARE(probe.writes.first().data, readVin.data);
        QCOMPARE(probe.finished.first().first.tpPackets, 1);
        probe.feed(probe.writes.first()); // SF echo can be unwrapped.
        QCOMPARE(probe.received.first().data, request.data);
        probe.feed(reply.first());
        QCOMPARE(probe.writes.last().id, 0x7E0u);
        QCOMPARE(probe.writes.last().data, hex("30 00 00 CC CC CC CC CC"));
        probe.feed(reply.at(1));
        QCOMPARE(probe.received.size(), 1);
        probe.feed(reply.at(2));
        QCOMPARE(probe.received.last().data, response);
        QCOMPARE(probe.received.last().tpPackets, 3);

        const QByteArray wrapped(134, char(0xAD));
        const auto longerReply = isoTpMultiFrame(0x7E8, wrapped);
        QCOMPARE(quint8(longerReply.at(15).data[0]), 0x2F);
        QCOMPARE(quint8(longerReply.at(16).data[0]), 0x20);
        QCOMPARE(quint8(longerReply.at(17).data[0]), 0x21);
        for (const auto &wire : longerReply)
            probe.feed(wire);
        QCOMPARE(probe.received.last().data, wrapped);
        QCOMPARE(probe.received.last().tpPackets, longerReply.size());

        const auto writeVin = isoTpFrame(0x7E0, hex("2E F1 90") + vin);
        probe.writes.clear();
        probe.finished.clear();
        probe.confirm = false;
        QVERIFY(probe.transport.startTransmit(writeVin));
        QCOMPARE(probe.writes.first().data, hex("10 14 2E F1 90 4C 53 56"));
        QVERIFY(!probe.transport.startTransmit(writeVin));
        probe.feed(probe.writes.first()); // Loopback FF during TX must not create an RX session.
        probe.feed(isoTpFrame(0x7E1, hex("30 00 00"))); // Wrong channel.
        probe.advance(0);
        QCOMPARE(probe.writes.size(), 1);
        probe.feed(isoTpFrame(0x7E8, hex("30 02 03"))); // CTS can arrive ahead of the wire confirmation.
        probe.advance(0);
        QCOMPARE(probe.writes.size(), 1);
        probe.transport.wireSent(probe.writes.first());
        probe.advance(0);
        QCOMPARE(probe.writes.at(1).data, hex("21 41 41 34 31 38 37 4E"));
        probe.transport.wireSent(probe.writes.at(1));
        probe.advance(2);
        QCOMPARE(probe.writes.size(), 2);
        probe.advance(1);
        QCOMPARE(probe.writes.at(2).data, hex("22 32 31 32 33 34 35 36"));
        QVERIFY(probe.finished.isEmpty());
        probe.transport.wireSent(probe.writes.at(2));
        QCOMPARE(probe.finished.first().first.data, writeVin.data);
        QCOMPARE(probe.finished.first().first.tpPackets, 3);
        const auto nReceived = probe.received.size();
        probe.feed(probe.writes.at(1));
        probe.feed(probe.writes.at(2));
        QCOMPARE(probe.received.size(), nReceived);

        probe.confirm = true;
        probe.writes.clear();
        probe.finished.clear();
        const auto longTx = isoTpFrame(0x7E0, wrapped);
        QVERIFY(probe.transport.startTransmit(longTx));
        const auto cts = isoTpFrame(0x7E8, hex("30 02 00"));
        const auto wt = isoTpFrame(0x7E8, hex("31 00 00"));
        probe.feed(cts);
        probe.advance(0);
        probe.advance(0);
        QCOMPARE(probe.writes.size(), 3);
        probe.advance(900);
        probe.feed(wt);
        probe.advance(900);
        QCOMPARE(probe.writes.size(), 3);
        QVERIFY(probe.finished.isEmpty());
        for (int packet = 3; packet < longerReply.size(); ++packet) {
            if (packet % 2 == 1)
                probe.feed(cts);
            probe.advance(0);
            QCOMPARE(probe.writes.size(), packet + 1);
            QCOMPARE(probe.writes.last().data, longerReply.at(packet).data);
        }
        QCOMPARE(probe.finished.size(), 1);
        QCOMPARE(probe.finished.last().first.data, wrapped);
        QCOMPARE(probe.finished.last().first.tpPackets, longerReply.size());
        QVERIFY(probe.finished.last().second.isEmpty());
        QVERIFY(probe.transport.startTransmit(longTx));
        probe.feed(cts);
        probe.advance(0);
        probe.advance(0);
        probe.feed(isoTpFrame(0x7E8, hex("32 00 00")));
        QVERIFY(probe.finished.last().second.contains("FC.OVFLW"));

        const auto functional = isoTpFrame(0x7DF, hex("3E 80"));
        QVERIFY(probe.transport.startTransmit(functional));
        QCOMPARE(probe.writes.last().data, hex("02 3E 80 CC CC CC CC CC"));
        QVERIFY(!probe.transport.startTransmit(isoTpFrame(0x7DF, wrapped)));
        const auto before = probe.writes.size();
        probe.feed(isoTpFrame(0x7DF, reply.first().data));
        probe.feed(isoTpFrame(0x7DF, reply.at(1).data));
        probe.feed(isoTpFrame(0x7DF, reply.at(2).data));
        QCOMPARE(probe.writes.size(), before);
        QCOMPARE(probe.received.size(), nReceived);

        const auto extended = isoTpFrame(0x18DAF4F1, writeVin.data);
        QVERIFY(probe.transport.startTransmit(extended));
        const auto index = probe.writes.size() - 1;
        probe.feed(isoTpFrame(0x0CDAF1F4, hex("30 00 00")));
        probe.advance(0);
        probe.advance(0);
        QCOMPARE(probe.writes.size(), index + 3);
        QCOMPARE(probe.finished.last().first.id, extended.id);
        for (const auto &wire : isoTpMultiFrame(0x18DAF1F4, response))
            probe.feed(wire);
        QCOMPARE(probe.writes.last().id, 0x18DAF4F1u);
        QCOMPARE(probe.received.last().id, 0x18DAF1F4u);
        QCOMPARE(probe.received.last().data, response);

        settings.isoTpPairs = QStringLiteral("18DA");
        settings.isoTpRole = IsoTpRole::Ecu;
        QVERIFY(!probe.transport.configure(settings));
        settings.localAddress = QStringLiteral("F4");
        QVERIFY(probe.transport.configure(settings));
        for (const auto &wire : isoTpMultiFrame(0x18DAF4F1, writeVin.data))
            probe.feed(wire);
        QCOMPARE(probe.writes.last().id, 0x18DAF1F4u);
        QCOMPARE(probe.received.last().data, writeVin.data);
    }

    void isoTpCanFdAndTransportFailures()
    {
        using namespace IsoTp;
        CanSettings settings;
        settings.transport = CanTransportMode::IsoTp;
        settings.fd = true;
        settings.tpIntervalMs = 200;
        IsoTpProbe tx, rx;
        QVERIFY(tx.transport.configure(settings));
        settings.isoTpRole = IsoTpRole::Ecu;
        QVERIFY(rx.transport.configure(settings));
        const auto sf = isoTpFrame(0x7E0, QByteArray(24, 'A'), true);
        QVERIFY(tx.transport.startTransmit(sf));
        const auto sfWire = tx.writes.last();
        QCOMPARE(sfWire.data, (hex("00 18") + sf.data).leftJustified(32, char(0xCC)));
        QCOMPARE(tx.finished.last().first.tpPackets, 1);
        rx.feed(sfWire);
        QCOMPARE(rx.received.last().data, sf.data);
        QVERIFY(rx.received.last().fd && rx.received.last().brs);

        for (int size : {200, MaxPayloadBytes}) {
            tx.writes.clear();
            const auto request = isoTpFrame(0x7E0, QByteArray(size, char(0xAF)), true);
            QVERIFY(tx.transport.startTransmit(request));
            QCOMPARE(tx.writes.size(), 1);
            QCOMPARE(tx.writes.first().data.size(), 64);
            rx.feed(tx.writes.first());
            QCOMPARE(rx.writes.last().id, 0x7E8u);
            QVERIFY(rx.writes.last().fd);
            QCOMPARE(rx.writes.last().data, hex("30 00 7F CC CC CC CC CC"));
            tx.feed(rx.writes.last());
            const auto expected = isoTpMultiFrame(0x7E0, request.data, true);
            for (qsizetype i = 1; i < expected.size(); ++i) {
                tx.advance(127);
                QCOMPARE(tx.writes.size(), i + 1);
                QCOMPARE(tx.writes.last().data, expected.at(i).data);
                QVERIFY(tx.writes.last().fd && tx.writes.last().brs);
                rx.feed(tx.writes.last());
            }
            if (size == 200) {
                QCOMPARE(expected.size(), 4);
                QCOMPARE(tx.writes.last().data.size(), 16);
            }
            QCOMPARE(tx.finished.last().first.data, request.data);
            QCOMPARE(tx.finished.last().first.tpPackets, expected.size());
            QCOMPARE(rx.received.last().data, request.data);
            QCOMPARE(rx.received.last().tpPackets, expected.size());
        }

        settings.isoTpRole = IsoTpRole::Tester;
        QVERIFY(rx.transport.configure(settings));
        rx.feed(isoTpFrame(0x7E8, hex("10 00 00 00 40 01 00 00")));
        QCOMPARE(rx.writes.last().data, hex("32 00 00 CC CC CC CC CC"));
        const auto response = isoTpMultiFrame(0x7E8, QByteArray(20, 'A'));
        const auto before = rx.received.size();
        rx.feed(response.first());
        rx.feed(response.at(2)); // Wrong sequence number aborts.
        rx.feed(response.at(1));
        rx.feed(response.at(2));
        QCOMPARE(rx.received.size(), before);
        rx.feed(response.first());
        rx.advance(1000);
        rx.feed(response.at(1));
        rx.feed(response.at(2));
        QCOMPARE(rx.received.size(), before);
        rx.feed(response.first());
        rx.feed(isoTpFrame(0x7E8, hex("03 7F 22 78")));
        rx.feed(response.at(1));
        rx.feed(response.at(2));
        QCOMPARE(rx.received.size(), before + 1);
        QCOMPARE(rx.received.last().data, hex("7F 22 78"));
        settings.listenOnly = true;
        QVERIFY(rx.transport.configure(settings));
        const auto written = rx.writes.size();
        for (const auto &wire : response)
            rx.feed(wire);
        QCOMPARE(rx.received.size(), before + 2);
        QCOMPARE(rx.writes.size(), written);
        QVERIFY(!rx.transport.startTransmit(sf));

        const auto request = isoTpFrame(0x7E0, QByteArray(20, 'A'));
        QVERIFY(tx.transport.startTransmit(request));
        for (int i = 0; i < 10; ++i)
            tx.feed(isoTpFrame(0x7E8, hex("31 00 00")));
        QVERIFY(tx.finished.last().second.isEmpty());
        tx.feed(isoTpFrame(0x7E8, hex("31 00 00")));
        QVERIFY(tx.finished.last().second.contains("FC.WT"));
        QVERIFY(tx.transport.startTransmit(request));
        tx.advance(1000);
        QVERIFY(tx.finished.last().second.contains(QStringLiteral("流控超时")));
        tx.confirm = false;
        QVERIFY(tx.transport.startTransmit(sf));
        const auto failed = tx.writes.last();
        QVERIFY(tx.transport.wireFailed(failed, QStringLiteral("from adapter")));
        QCOMPARE(tx.finished.last().second, QStringLiteral("from adapter"));
        QVERIFY(!tx.transport.wireFailed(failed, {}));
        QVERIFY(tx.transport.startTransmit(sf));
        tx.transport.wireSent(failed);
        tx.advance(1000);
        QVERIFY(tx.finished.last().second.contains(QStringLiteral("适配器确认")));
        tx.reject = true;
        QString error;
        QVERIFY(!tx.transport.startTransmit(sf, &error));
        QCOMPARE(error, QStringLiteral("adapter rejected"));
        tx.reject = false;
        tx.confirm = true;
        QVERIFY(tx.transport.startTransmit(sf));
        QVERIFY(tx.finished.last().second.isEmpty());
    }

    void dbcJ1939MultiFrameAndAsciiSignals()
    {
        QString error;
        const auto parsed = Dbc::parse(readData("can_j1939.dbc"), &error);
        QVERIFY2(parsed, qPrintable(error));
        QVERIFY(parsed->warnings.isEmpty());
        const auto dbc = std::make_shared<const CanDatabase>(*parsed);
        const QList<QPair<QString, int>> lengths{{"DM1", 22}, {"BRM", 49}, {"BMV", 512}};
        for (const auto &[name, length] : lengths) {
            const auto *definition = dbc->findByName(name);
            QVERIFY(definition && definition->j1939 && !definition->fd);
            QCOMPARE(definition->length, length);
        }
        QCOMPARE(dbc->find({0x1CFECA00, true})->name, QStringLiteral("DM1"));
        QCOMPARE(dbc->find({0x180256F4, true})->name, QStringLiteral("BRM"));
        const auto set = CanSignalSet::build(dbc, {});
        QVERIFY(set);
        QCOMPARE(set->resolveJ1939Id(7, Dm1Pgn, Global, 0), 0x18FECA00u);
        const auto bamId = set->resolveJ1939Id(6, BrmPgn, Global, Bms);
        QCOMPARE(bamId, 0x1C02FFF4u);
        QCOMPARE(set->messageName({bamId, true}), QStringLiteral("BRM"));
        auto target = set->target("180256F4");
        QVERIFY(target && target->j1939 && !target->fd && target->hasSignals);
        QCOMPARE(target->id.id, 0x180256F4u);
        QCOMPARE(set->target("1C02FFF4")->name, QStringLiteral("BRM"));

        CanFrame brm{bamId, true, false, false, false, false, brmPayload()};
        const auto values = set->decode(brm);
        QCOMPARE(values.value("BRM.Version").toInt(), 257);
        QCOMPARE(values.value("BatteryType").toInt(), 3);
        QCOMPARE(values.value("Capacity").toDouble(), 123.4);
        QCOMPARE(values.value("TotalVoltage").toDouble(), 330.0);
        QCOMPARE(values.value("Manufacturer").toString(), QStringLiteral("CATL"));
        QCOMPARE(values.value("BRM.VIN").toString(), QStringLiteral("LSVAA4187N2123456"));
        CanCommand command;
        command.target = QStringLiteral("BRM");
        command.assignments = QStringLiteral("Manufacturer=BYD, VIN=LSVAA4187N2123456");
        const auto payload = set->preparePayload(command, &error);
        QVERIFY2(payload && !payload->frame.fd, qPrintable(error));
        QCOMPARE(payload->frame.data.size(), 49);
        QCOMPARE(payload->frame.data.mid(8, 4), hex("425944FF"));
        QCOMPARE(payload->signalMask.mid(8, 4), QByteArray(4, char(0xFF)));
        QCOMPARE(set->decode(payload->frame).value("Manufacturer").toString(), QStringLiteral("BYD"));

        CanFrame bmv{0x181556F4u, true, false, false, false, false, hex("450146014701480149014A014B014C01")};
        bmv.data = bmv.data.leftJustified(512, '\0');
        bmv.data.replace(510, 2, hex("3412"));
        auto cells = set->decode(bmv);
        QCOMPARE(cells.value("Tail").toInt(), 0x1234);
        QCOMPARE(cells.value("BMV.CellVoltage").toList().size(), 8);
        bmv.data.truncate(12);
        cells = set->decode(bmv);
        QVERIFY(!cells.contains("Tail") && !cells.contains("CellVoltage_7"));
        const auto partial = cells.value("BMV.CellVoltage").toList();
        QCOMPARE(partial.size(), 6);
        QCOMPARE(partial, cells.value("CellVoltage").toList());
        for (int i = 0; i < partial.size(); ++i)
            QVERIFY(std::abs(partial.at(i).toDouble() - (3.25 + i * .01)) < 1e-9);

        const QString inlineText = QStringLiteral("180256F4 VIN : 192|136@1a (1,0) [0|0] \"\"\n"
                                                  "180256F4 Maker : 71|32@0a (1,0) [0|0] \"\"");
        const auto entries = parseInlineSignals(inlineText, &error);
        QVERIFY2(entries && entries->size() == 2, qPrintable(error));
        for (const auto &entry : *entries) {
            const auto again = parseInlineSignals(formatInlineSignal(entry), &error);
            QVERIFY2(again && again->first().signal.valueType == CanSignalDef::ValueType::Ascii, qPrintable(error));
            QCOMPARE(formatInlineSignal(again->first()), formatInlineSignal(entry));
        }
        const auto inlineSet = CanSignalSet::build(nullptr, inlineText);
        QVERIFY(inlineSet);
        QCOMPARE(inlineSet->resolveJ1939Id(7, BrmPgn, Charger, Bms), 0x180256F4u);
        auto maker = entries->at(1).signal;
        QByteArray bytes(16, 0x21), mask(16, '\0');
        QVERIFY(maker.encode("BYD", bytes, mask, &error));
        QCOMPARE(bytes.mid(8, 4), hex("425944FF"));
        QCOMPARE(mask.mid(7, 6), hex("00FFFFFFFF00"));
        QVERIFY(!maker.encode("TooLong", bytes, mask, &error));
        QCOMPARE(maker.decode(bytes).toString(), QStringLiteral("BYD"));
        bytes.replace(8, 4, hex("41200042"));
        QCOMPARE(maker.decode(bytes).toString(), QStringLiteral("A"));
        QVERIFY(!maker.decode(bytes.left(10)).isValid());
        maker.start = 70;
        QVERIFY(!maker.validate(&error));
        QVERIFY(!parseInlineSignals("1C0256F4 Bad : 14279|8@1a"));
        QVERIFY(!Dbc::parse("BO_ 256 Impossible: 65 ECU\n", &error));
        QVERIFY(error.contains("Impossible"));

        const auto other = Dbc::parse(R"DBC(
BO_ 2550290164 Packed: 22 BMS
 SG_ ShortText : 0|32@1+ (1,0) [0|0] "ASCII" Charger
 SG_ Numeric : 32|8@1+ (1,0) [0|255] "" Charger
 SG_ DeclaredText : 40|16@1+ (1,0) [0|0] "" Charger
BO_ 2617399028 Exact: 22 BMS
BO_ 2566848768 Fd: 64 ECU
BA_DEF_ BO_ "VFrameFormat" INT 0 15;
BA_ "VFrameFormat" BO_ 2550290164 3;
BA_ "VFrameFormat" BO_ 2566848768 15;
BA_ "ProtocolType" "J1939";
BA_DEF_ SG_ "SigType" ENUM "a","b","c","d","e","f","g","h","Number","ASCII";
BA_ "SigType" SG_ 2550290164 Numeric 8;
BA_ "SigType" SG_ 2550290164 DeclaredText 9;
)DBC", &error);
        QVERIFY2(other, qPrintable(error));
        QCOMPARE(other->find({0x1C0256F4, true})->name, QStringLiteral("Exact"));
        const auto *packed = other->find({0x140256F4, true});
        QVERIFY(packed && packed->j1939 && !packed->fd);
        QCOMPARE(packed->signalDefs.at(0).valueType, CanSignalDef::ValueType::Ascii);
        QCOMPARE(packed->signalDefs.at(1).valueType, CanSignalDef::ValueType::Integer);
        QCOMPARE(packed->signalDefs.at(2).valueType, CanSignalDef::ValueType::Ascii);
        QVERIFY(other->findByName("Exact")->j1939);
        QVERIFY(other->findByName("Fd")->fd && !other->findByName("Fd")->j1939);
        QVERIFY(!other->find({0x1C02FFF4, true})); // Two definitions make the broadcast fallback ambiguous.

        J1939::IdIndex wildcard;
        wildcard.add(0x1802FEF4);
        QCOMPARE(wildcard.find(0x1C0256F4), std::optional<quint32>(0x1802FEF4));
        wildcard.add(0x1802FFF4);
        QVERIFY(!wildcard.find(0x1C0256F4));
        QCOMPARE(wildcard.find(0x1C02FFF4), std::optional<quint32>(0x1802FFF4));
    }

    void j1939TransportPassiveSniffing()
    {
        const auto dbc = Dbc::parse(readData("can_j1939.dbc"));
        QVERIFY(dbc);
        const auto definitions = CanSignalSet::build(std::make_shared<const CanDatabase>(*dbc), {});
        QVERIFY(definitions);
        TransportProbe probe([&](quint8 priority, quint32 pgn, quint8 da, quint8 sa) {
            return definitions->resolveJ1939Id(priority, pgn, da, sa);
        });
        CanSettings settings;
        settings.transport = CanTransportMode::J1939;
        probe.transport.configure(settings);

        const auto brm = brmPayload();
        const auto dm1 = hex("112233445566778899AABBCCDDEEFF00123456789AFF");
        const auto reverse = hex("000102030405060708090A0B0C");
        probe.feed(cm(Bms, Charger, BrmPgn, hex("1031000703")));
        probe.feed(cm(0, Global, Dm1Pgn, hex("20160004")));
        probe.feed(cm(Charger, Bms, BcpPgn, hex("100D000202")));
        probe.feed(cm(Charger, Bms, BrmPgn, hex("110301")));
        probe.feed(cm(Bms, Charger, BcpPgn, hex("110201")));

        for (int seq = 1; seq <= 3; ++seq) {
            probe.feed(dt(Bms, Charger, seq, brm));
            probe.feed(dt(0, Global, seq, dm1));
            if (seq < 3)
                probe.feed(dt(Charger, Bms, seq, reverse));
        }
        QCOMPARE(probe.received.size(), 1);
        QCOMPARE(probe.received.at(0).id, J1939::makeId(7, BcpPgn, Bms, Charger));
        QCOMPARE(probe.received.at(0).data, reverse);
        QCOMPARE(probe.received.at(0).tpPackets, 2);
        probe.feed(dt(0, Global, 4, dm1));
        QCOMPARE(probe.received.size(), 2);
        const auto &dm1Frame = probe.received.at(1);
        QCOMPARE(dm1Frame.id, 0x18FECA00u);
        QCOMPARE(dm1Frame.data, dm1); // Final payload byte is FF, followed by six padding bytes.
        QCOMPARE(dm1Frame.tpPackets, 4);
        QCOMPARE(dm1Frame.timestampMs, 1700000000004LL);
        QCOMPARE(dm1Frame.receivedAtMs, 1004);
        QVERIFY(dm1Frame.extended && !dm1Frame.fd && !dm1Frame.brs && !dm1Frame.rtr && !dm1Frame.error);

        auto corrected = brm;
        corrected.replace(8, 4, "BYD\xFF");
        probe.feed(cm(Charger, Bms, BrmPgn, hex("110202"))); // Rewind and overwrite the affected slices.
        probe.feed(dt(Bms, Charger, 2, corrected));
        probe.feed(dt(Bms, Charger, 3, corrected));
        probe.feed(cm(Charger, Bms, BrmPgn, hex("110404")));
        for (int seq = 4; seq <= 7; ++seq)
            probe.feed(dt(Bms, Charger, seq, corrected));
        probe.feed(cm(Charger, Bms, BrmPgn, hex("13310007")));
        QCOMPARE(probe.received.size(), 3);
        const auto &brmFrame = probe.received.last();
        QCOMPARE(brmFrame.id, 0x1C0256F4u);
        QCOMPARE(brmFrame.tpPackets, 7);
        QCOMPARE(brmFrame.data, corrected);
        const auto values = definitions->decode(brmFrame);
        QCOMPARE(values.value("VIN").toString(), QStringLiteral("LSVAA4187N2123456"));
        QCOMPARE(values.value("Manufacturer").toString(), QStringLiteral("BYD"));
        QCOMPARE(values.value("Capacity").toDouble(), 123.4);

        const auto announce = cm(Bms, Charger, BcpPgn, hex("100D000202"));
        probe.feed(announce);
        probe.feed(dt(Bms, Charger, 1, reverse));
        probe.feed(cm(Charger, Bms, BcpPgn, hex("FF03")));
        probe.feed(dt(Bms, Charger, 2, reverse));
        probe.feed(announce);
        probe.feed(dt(Bms, Charger, 2, reverse)); // Gap discards the session.
        probe.feed(dt(Bms, Charger, 1, reverse));
        probe.feed(dt(Bms, Charger, 2, reverse));
        probe.feed(announce);
        probe.advance(1499);
        probe.feed(dt(Bms, Charger, 1, reverse));
        probe.advance(1500); // Timeout is measured from packet activity.
        probe.feed(dt(Bms, Charger, 2, reverse));
        probe.feed(announce);
        probe.feed(cm(Bms, Charger, BcpPgn, hex("100D000302"))); // Invalid packet count replaces the session.
        probe.feed(dt(Bms, Charger, 1, reverse));
        probe.feed(dt(Bms, Charger, 2, reverse));
        for (int variant = 0; variant < 4; ++variant) {
            auto malformed = announce;
            if (variant == 0)
                malformed.extended = false;
            if (variant == 1)
                malformed.rtr = true;
            if (variant == 2)
                malformed.error = true;
            if (variant == 3)
                malformed.data.chop(1);
            probe.feed(malformed);
            probe.feed(dt(Bms, Charger, 1, reverse));
            probe.feed(dt(Bms, Charger, 2, reverse));
        }
        QCOMPARE(probe.received.size(), 3);
        QVERIFY(probe.writes.isEmpty());
    }

    void j1939TransportActiveNodeAndSegmentation()
    {
        CanSettings settings;
        settings.transport = CanTransportMode::Gb27930;
        settings.localAddress = QStringLiteral("56");
        settings.tpIntervalMs = 10;
        TransportProbe probe;
        probe.transport.configure(settings);
        const auto bcp = hex("000102030405060708090A0B0C");
        const auto rts = cm(Bms, Charger, BcpPgn, hex("100D000202"));
        probe.feed(rts);
        QCOMPARE(probe.writes.size(), 1);
        QCOMPARE(probe.writes.first().id, 0x1CECF456u);
        QCOMPARE(probe.writes.first().data, hex("110201FFFF000600"));
        probe.feed(dt(Bms, Charger, 1, bcp));
        QCOMPARE(probe.writes.size(), 1);
        probe.feed(dt(Bms, Charger, 2, bcp));
        QCOMPARE(probe.received.size(), 1);
        QCOMPARE(probe.received.first().id, 0x1C0656F4u);
        QCOMPARE(probe.received.first().data, bcp);
        QCOMPARE(probe.received.first().tpPackets, 2);
        QCOMPARE(probe.writes.size(), 2);
        QCOMPARE(probe.writes.last().id, 0x1CECF456u);
        QCOMPARE(probe.writes.last().data, hex("130D0002FF000600"));

        probe.feed(cm(Bms, Charger, BcpPgn, hex("100D000201")));
        QCOMPARE(probe.writes.last().data, hex("110101FFFF000600"));
        probe.feed(dt(Bms, Charger, 1, bcp));
        QCOMPARE(probe.writes.last().data, hex("110102FFFF000600"));
        probe.advance(749);
        QCOMPARE(quint8(probe.writes.last().data[0]), J1939::CmCts);
        probe.advance(1);
        QCOMPARE(probe.writes.last().data, hex("FF03FFFFFF000600"));
        probe.feed(rts);
        probe.feed(dt(Bms, Charger, 2, bcp));
        QCOMPARE(probe.writes.last().data, hex("FF04FFFFFF000600"));
        probe.feed(cm(Bms, Charger, BcpPgn, hex("100D000302")));
        QCOMPARE(probe.writes.last().data, hex("FF03FFFFFF000600"));

        settings.listenOnly = true;
        probe.transport.configure(settings);
        probe.writes.clear();
        probe.feed(rts);
        probe.feed(dt(Bms, Charger, 1, bcp));
        probe.feed(dt(Bms, Charger, 2, bcp));
        QCOMPARE(probe.received.size(), 2);
        probe.feed(rts);
        probe.advance(1500);
        QVERIFY(probe.writes.isEmpty());
        CanFrame brm{0x1C0256F4, true, false, false, false, false, brmPayload()};
        QString error;
        QVERIFY(!probe.transport.startTransmit(brm, &error));
        QVERIFY(error.contains(QStringLiteral("只听")));

        settings.listenOnly = false;
        settings.localAddress.clear();
        probe.transport.configure(settings);
        probe.confirm = false;
        CanFrame dm1{0x18FECA00, true, false, false, false, false, bcp};
        QVERIFY2(probe.transport.startTransmit(dm1, &error), qPrintable(error));
        QCOMPARE(probe.writes.first().id, 0x1CECFF00u);
        QCOMPARE(probe.writes.first().data, hex("200D0002FFCAFE00"));
        QCOMPARE(probe.writes.first().submissionId, 0u);
        probe.advance(20);
        QCOMPARE(probe.writes.size(), 1); // Wait until the adapter has sent TP.CM.
        probe.transport.wireSent(probe.writes.first());
        probe.advance(9);
        QCOMPARE(probe.writes.size(), 1);
        probe.advance(1);
        QCOMPARE(probe.writes.last().id, 0x1CEBFF00u);
        QCOMPARE(probe.writes.last().data, hex("0100010203040506"));
        probe.transport.wireSent(probe.writes.last());
        probe.advance(10);
        QCOMPARE(probe.writes.last().data, hex("020708090A0B0CFF"));
        QVERIFY(probe.finished.isEmpty());
        probe.transport.wireSent(probe.writes.last());
        QCOMPARE(probe.finished.size(), 1);
        QCOMPARE(probe.finished.last().first.tpPackets, 2);
        QCOMPARE(probe.finished.last().first.data, bcp);
        QVERIFY(probe.finished.last().second.isEmpty());

        probe.confirm = true;
        probe.writes.clear();
        brm.submissionId = 42;
        QVERIFY2(probe.transport.startTransmit(brm, &error), qPrintable(error));
        QCOMPARE(probe.writes.first().id, 0x1CEC56F4u);
        QCOMPARE(probe.writes.first().data, hex("10310007FF000200"));
        QVERIFY(!probe.transport.startTransmit(brm, &error)); // Same address pair is busy.
        probe.feed(probe.writes.first()); // Echoed RTS is neither a response nor a second receive session.
        probe.feed(cm(Bms, Charger, BrmPgn, hex("110301"))); // Wrong direction.
        probe.advance(20);
        QCOMPARE(probe.writes.size(), 1);
        probe.feed(cm(Charger, Bms, BrmPgn, hex("110301")));
        probe.advance(0);
        probe.feed(cm(Charger, Bms, BrmPgn, hex("1100FF")));
        probe.advance(50);
        QCOMPARE(probe.writes.size(), 2); // Hold pauses an in-progress window.
        probe.feed(cm(Charger, Bms, BrmPgn, hex("110202")));
        probe.advance(0);
        probe.advance(10);
        probe.advance(10);
        QCOMPARE(probe.writes.size(), 4);
        probe.feed(cm(Charger, Bms, BrmPgn, hex("110404")));
        for (int i = 0; i < 4; ++i)
            probe.advance(10);
        QCOMPARE(probe.writes.size(), 8);
        for (int i = 1; i <= 7; ++i) {
            QCOMPARE(probe.writes.at(i).id, 0x1CEB56F4u);
            QCOMPARE(probe.writes.at(i).data, dt(Bms, Charger, i, brm.data).data);
        }
        QCOMPARE(probe.finished.size(), 1);
        probe.feed(cm(Charger, Bms, BrmPgn, hex("13310007")));
        QCOMPARE(probe.finished.size(), 2);
        QCOMPARE(probe.finished.last().first.submissionId, 42u);
        QCOMPARE(probe.finished.last().first.tpPackets, 7);
        QVERIFY(probe.finished.last().second.isEmpty());
    }

    void j1939TransportTransmitFailures()
    {
        CanSettings settings;
        settings.transport = CanTransportMode::J1939;
        settings.tpIntervalMs = 0;
        TransportProbe probe;
        probe.transport.configure(settings);
        const CanFrame bcp{0x1C0656F4, true, false, false, false, false, QByteArray(13, 'A')};
        QVERIFY(probe.transport.startTransmit(bcp));
        probe.advance(1249);
        QVERIFY(probe.finished.isEmpty());
        probe.advance(1);
        QCOMPARE(probe.finished.size(), 1);
        QVERIFY(probe.finished.last().second.contains("CTS"));
        QCOMPARE(probe.writes.last().data, hex("FF03FFFFFF000600"));

        QVERIFY(probe.transport.startTransmit(bcp));
        probe.feed(cm(Charger, Bms, BcpPgn, hex("1100FF")));
        probe.advance(1049);
        QCOMPARE(probe.finished.size(), 1);
        probe.advance(1);
        QCOMPARE(probe.finished.size(), 2);
        QVERIFY(probe.finished.last().second.contains("CTS"));

        QVERIFY(probe.transport.startTransmit(bcp));
        probe.feed(cm(Charger, Bms, BcpPgn, hex("130D0002"))); // A premature ACK doesn't confirm the frame.
        probe.feed(cm(Charger, Bms, BcpPgn, hex("110201")));
        probe.advance(0);
        probe.advance(0);
        QCOMPARE(probe.finished.size(), 2);
        probe.advance(1250);
        QVERIFY(probe.finished.last().second.contains("EndOfMsgACK"));
        QCOMPARE(probe.finished.size(), 3);

        QVERIFY(probe.transport.startTransmit(bcp));
        probe.feed(cm(Charger, Bms, BcpPgn, hex("FF04")));
        QVERIFY(probe.finished.last().second.contains(QStringLiteral("连接中止")));
        QCOMPARE(probe.finished.size(), 4);
        probe.confirm = false;
        QVERIFY(probe.transport.startTransmit(bcp));
        const auto rejected = probe.writes.last();
        QVERIFY(probe.transport.wireFailed(rejected, QStringLiteral("adapter rejected")));
        QCOMPARE(probe.finished.last().second, QStringLiteral("adapter rejected"));
        QVERIFY(probe.transport.startTransmit(bcp));
        QVERIFY(!probe.transport.wireFailed(rejected, QStringLiteral("stale result")));
        probe.transport.reset();
        const auto writes = probe.writes.size();
        probe.advance(2000);
        QCOMPARE(probe.writes.size(), writes);
        QCOMPARE(probe.finished.size(), 5);

        settings.localAddress = "F4";
        probe.transport.configure(settings);
        auto withoutSource = bcp;
        withoutSource.id = 0x1C0656FE;
        QVERIFY(probe.transport.startTransmit(withoutSource));
        QCOMPARE(probe.writes.last().id, 0x1CEC56F4u);
    }

    void j1939MaximumBamPayload()
    {
        CanSettings settings;
        settings.transport = CanTransportMode::J1939;
        settings.tpIntervalMs = 0;
        TransportProbe probe;
        probe.transport.configure(settings);
        CanFrame frame{0x1CFECA00, true, false, false, false, false, QByteArray(J1939::MaxTpBytes, '\0')};
        for (qsizetype i = 0; i < frame.data.size(); ++i)
            frame.data[i] = char(i % 251);
        QVERIFY(probe.transport.startTransmit(frame));
        QCOMPARE(probe.writes.first().data, hex("20F906FFFFCAFE00"));
        probe.feed(probe.writes.first());
        for (int seq = 1; seq <= J1939::MaxTpPackets; ++seq) {
            probe.advance(0);
            QCOMPARE(quint8(probe.writes.last().data[0]), seq);
            probe.feed(probe.writes.last());
        }
        QCOMPARE(probe.writes.size(), J1939::MaxTpPackets + 1);
        QCOMPARE(probe.finished.size(), 1);
        QCOMPARE(probe.finished.first().first.tpPackets, J1939::MaxTpPackets);
        QCOMPARE(probe.received.size(), 1);
        QCOMPARE(probe.received.first().data, frame.data);
        QCOMPARE(probe.received.first().tpPackets, J1939::MaxTpPackets);
    }

    void deviceDetectionDoesNotGuessAndLoadAccountsForFrameFormat()
    {
        QCOMPARE(CanAdapter::zlgModelsFromDescriptions({"ZLG USBCAN-II+ USB", "USB CAN Device", "USBCAN-E-mini"}),
                 QStringList({"USBCAN-II+", "USBCAN-E-mini"}));
        QVERIFY(CanAdapter::zlgModelsFromDescriptions({"USBCAN-II-unknown", "USB VID_0483&PID_5740"}).isEmpty());
        const auto *mini = zlg::findModel("USBCAN-E-mini", 13);
        QVERIFY(mini);
        QCOMPARE(mini->deviceType, zlg::ZCAN_USBCAN_E_U);
        CanFrame frame;
        frame.data = QByteArray(8, 0);
        const double standard = Can::estimatedFrameSeconds(frame, 500000, 2000000);
        QVERIFY(standard > 0.0002 && standard < 0.0003);
        frame.extended = true;
        QVERIFY(Can::estimatedFrameSeconds(frame, 500000, 2000000) > standard);
        frame.fd = true;
        frame.data = QByteArray(64, 0);
        const double slow = Can::estimatedFrameSeconds(frame, 500000, 2000000);
        frame.brs = true;
        QVERIFY(Can::estimatedFrameSeconds(frame, 500000, 2000000) < slow);
        frame.error = true;
        QCOMPARE(Can::estimatedFrameSeconds(frame, 500000, 2000000), 0.0);
    }
    void dbcMessages()
    {
        const auto db = database();
        QVERIFY(db);
        const QJsonArray messages = vectors(QStringLiteral("can_signal_vectors.json")).value("messages").toArray();
        QCOMPARE(db->messages.size(), messages.size());
        for (const QJsonValue &value : messages) {
            const QJsonObject expected = value.toObject();
            const QString name = expected.value("name").toString();
            const CanMessageDef *message = db->findByName(name);
            QVERIFY2(message, qPrintable(name));
            QCOMPARE(qint64(message->id.id), expected.value("id").toInteger());
            QCOMPARE(message->id.extended, expected.value("extended").toBool());
            QCOMPARE(message->fd, expected.value("fd").toBool());
            QCOMPARE(message->length, expected.value("length").toInt());
            QCOMPARE(message->cycleTime, expected.value("cycleTime").toInt());
            const QJsonArray signalList = expected.value("signals").toArray();
            QCOMPARE(message->signalDefs.size(), signalList.size());
            // cantools sorts signals by start bit; the parser keeps the file's order, so they are matched by name.
            for (const QJsonValue &item : signalList) {
                const QJsonObject want = item.toObject();
                const QString signalName = want.value("name").toString();
                const CanSignalDef *signal = nullptr;
                for (const CanSignalDef &candidate : message->signalDefs) {
                    signal = candidate.name == signalName ? &candidate : signal;
                }
                QVERIFY2(signal, qPrintable(name + "." + signalName));
                QCOMPARE(signal->start, want.value("start").toInt());
                QCOMPARE(signal->length, want.value("length").toInt());
                QCOMPARE(signal->motorola, want.value("byteOrder").toString() == QLatin1String("motorola"));
                QCOMPARE(signal->isSigned, want.value("signed").toBool());
                const QString type = want.value("valueType").toString();
                const CanSignalDef::ValueType valueType = type == QLatin1String("float")
                                                              ? CanSignalDef::ValueType::Float32
                                                          : type == QLatin1String("double")
                                                              ? CanSignalDef::ValueType::Double
                                                              : CanSignalDef::ValueType::Integer;
                QVERIFY(signal->valueType == valueType);
                QCOMPARE(signal->factor, want.value("factor").toDouble());
                QCOMPARE(signal->offset, want.value("offset").toDouble());
                QCOMPARE(signal->minimum, want.value("minimum").toDouble());
                QCOMPARE(signal->maximum, want.value("maximum").toDouble());
                QCOMPARE(signal->unit, want.value("unit").toString());
                const QJsonObject descriptions = want.value("values").toObject();
                QCOMPARE(signal->valueDescriptions.size(), descriptions.size());
                for (auto it = descriptions.begin(); it != descriptions.end(); ++it) {
                    QCOMPARE(signal->valueDescriptions.value(it.key().toLongLong()), it.value().toString());
                }
            }
        }
    }

    void decodeVectors()
    {
        const auto db = database();
        QVERIFY(db);
        const auto set = CanSignalSet::build(db, QString());
        QVERIFY(set);
        for (const QJsonValue &value : vectors(QStringLiteral("can_signal_vectors.json")).value("decode").toArray()) {
            const QJsonObject item = value.toObject();
            const QString name = item.value("message").toString();
            CanFrame frame;
            frame.id = quint32(item.value("id").toInteger());
            frame.extended = item.value("extended").toBool();
            frame.data = hex(item.value("data").toString());
            const Message message = set->decode(frame);
            const QJsonObject expect = item.value("expect").toObject();
            const QJsonObject texts = item.value("text").toObject();
            int textKeys = 0;
            for (auto it = message.begin(); it != message.end(); ++it) {
                textKeys += it.key().endsWith(QLatin1String(".text")) ? 1 : 0;
            }
            QCOMPARE(textKeys, 2 * texts.size()); // qualified and bare
            for (auto it = expect.begin(); it != expect.end(); ++it) {
                const QString qualified = name + QLatin1Char('.') + it.key();
                QVERIFY2(sameNumber(message.value(qualified), it.value()),
                         qPrintable(QStringLiteral("%1 = %2, expected %3")
                                        .arg(qualified, message.value(qualified).toString())
                                        .arg(it.value().toDouble(), 0, 'g', 17)));
                QVERIFY(sameNumber(message.value(it.key()), it.value()));
                if (texts.contains(it.key())) {
                    QCOMPARE(message.value(qualified + QLatin1String(".text")).toString(),
                             texts.value(it.key()).toString());
                    QCOMPARE(message.value(it.key() + QLatin1String(".text")).toString(),
                             texts.value(it.key()).toString());
                }
            }
        }
    }

    void encodeVectors()
    {
        const auto db = database();
        QVERIFY(db);
        for (const QJsonValue &value : vectors(QStringLiteral("can_signal_vectors.json")).value("encode").toArray()) {
            const QJsonObject item = value.toObject();
            const CanMessageDef *message = db->findByName(item.value("message").toString());
            QVERIFY(message);
            QByteArray data(message->length, '\0');
            const QJsonObject values = item.value("values").toObject();
            for (const CanSignalDef &signal : message->signalDefs) {
                const QJsonValue physical = values.value(signal.name);
                QVERIFY2(!physical.isUndefined(), qPrintable(signal.name));
                QString error;
                // Numbers go in as a command writes them, as text; value descriptions as their text.
                const QString text = physical.isString() ? physical.toString()
                                                         : QString::number(physical.toDouble(), 'g', 17);
                const auto bits = signal.encode(text, &error);
                QVERIFY2(bits, qPrintable(error));
                signal.putRawBits(data, *bits);
            }
            QCOMPARE(data.toHex(' ').toUpper(), item.value("data").toString().toLatin1());
        }
    }

    void encodeRefusesWhatDoesNotFit()
    {
        const auto db = database();
        QVERIFY(db);
        const CanMessageDef *message = db->findByName(QStringLiteral("EngineData"));
        QVERIFY(message);
        const CanSignalDef &temp = message->signalDefs.at(1); // EngTemp: 7 bits signed, factor 2
        QCOMPARE(temp.name, QStringLiteral("EngTemp"));
        QString error;
        QVERIFY(!temp.encode(QStringLiteral("200"), &error)); // raw 100 > 63
        QVERIFY(error.contains(QStringLiteral("EngTemp")));
        QVERIFY(!temp.encode(QStringLiteral("nan"), &error));
        QVERIFY(!temp.encode(QStringLiteral("Drive"), &error)); // no such description
        QVERIFY(temp.encode(QStringLiteral("-128"), &error));   // raw -64
        QVERIFY(!temp.encode(QStringLiteral("-130"), &error));  // raw -65
    }

    // A binding's Motorola LSB start counts from the signal's LSB; it becomes DBC's MSB start before decoding.
    // Cases checked by hand, the data as frame bytes in hex.
    void motorolaLsbStart()
    {
        struct Case
        {
            int lsbStart;
            int length;
            int msbStart;
            const char *data;
            qint64 value;
        };
        const Case cases[] = {{8, 16, 7, "1234", 0x1234}, {8, 12, 3, "0ABC", 0xABC}, {4, 4, 7, "A0", 0xA}};
        for (const Case &c : cases) {
            const auto msb = motorolaMsbStart(c.lsbStart, c.length);
            QVERIFY(msb);
            QCOMPARE(*msb, c.msbStart);
            CanSignalDef signal;
            signal.start = *msb;
            signal.length = c.length;
            signal.motorola = true;
            QVERIFY(signal.validate(nullptr));
            QCOMPARE(signal.decode(hex(QLatin1String(c.data))).toLongLong(), c.value);
        }
        QVERIFY(!motorolaMsbStart(0, 16)); // its MSB would be in byte -1
    }

    void timingVectors()
    {
        const QJsonObject data = vectors(QStringLiteral("can_timing_vectors.json"));
        const QJsonObject limits = data.value("limits").toObject();
        const auto limitsOf = [&limits](const QString &name) {
            const QJsonObject l = limits.value(name).toObject();
            const QJsonArray brp = l.value("brp").toArray();
            const QJsonArray tseg1 = l.value("tseg1").toArray();
            const QJsonArray tseg2 = l.value("tseg2").toArray();
            return CanTimingLimits{brp.at(0).toInt(),   brp.at(1).toInt(),   tseg1.at(0).toInt(),
                                   tseg1.at(1).toInt(), tseg2.at(0).toInt(), tseg2.at(1).toInt(),
                                   l.value("sjw").toInt(), l.value("minTq").toInt()};
        };
        // The adapters' own limits are the vectors'.
        const CanTimingLimits sja = limitsOf(QStringLiteral("sja1000"));
        QCOMPARE(sja.brpMax, CanBitTiming::Sja1000.brpMax);
        QCOMPARE(sja.tseg1Max, CanBitTiming::Sja1000.tseg1Max);
        QCOMPARE(sja.tseg2Max, CanBitTiming::Sja1000.tseg2Max);
        QCOMPARE(sja.sjwMax, CanBitTiming::Sja1000.sjwMax);
        const QJsonArray cases = data.value("cases").toArray();
        QVERIFY(!cases.isEmpty());
        for (const QJsonValue &value : cases) {
            const QJsonObject item = value.toObject();
            const CanTiming timing =
                CanBitTiming::compute(quint32(item.value("clock").toInteger()), quint32(item.value("bitrate").toInteger()),
                                      item.value("samplePoint").toDouble(),
                                      limitsOf(item.value("limits").toString()), item.value("preferredTq").toInt());
            const QString label = QString::fromUtf8(QJsonDocument(item).toJson(QJsonDocument::Compact));
            if (item.value("expect").isNull()) {
                QVERIFY2(!timing.isValid(), qPrintable(label));
                continue;
            }
            const QJsonObject expect = item.value("expect").toObject();
            QVERIFY2(timing.isValid(), qPrintable(label));
            QVERIFY2(timing.brp == expect.value("brp").toInt() && timing.tseg1 == expect.value("tseg1").toInt() &&
                         timing.tseg2 == expect.value("tseg2").toInt() && timing.sjw == expect.value("sjw").toInt(),
                     qPrintable(QStringLiteral("%1 -> %2,%3,%4,%5")
                                    .arg(label)
                                    .arg(timing.brp)
                                    .arg(timing.tseg1)
                                    .arg(timing.tseg2)
                                    .arg(timing.sjw)));
            QCOMPARE(timing.tq(), expect.value("tq").toInt());
            QCOMPARE(std::round(timing.samplePoint() * 10000) / 10000, expect.value("samplePoint").toDouble());
        }
        for (const QJsonValue &value : data.value("btr").toArray()) {
            const QJsonObject item = value.toObject();
            const CanTiming timing{item.value("brp").toInt(), item.value("tseg1").toInt(), item.value("tseg2").toInt(),
                                   item.value("sjw").toInt()};
            QCOMPARE(QStringLiteral("%1").arg(CanBitTiming::sja1000Btr(timing), 4, 16, QLatin1Char('0')).toUpper(),
                     item.value("btr0btr1").toString());
        }
    }

    void customTiming()
    {
        QString error;
        const auto both = CanBitTiming::parseCustom(QStringLiteral("10,13,2,1; 2,7,2,1"), &error);
        QVERIFY2(both, qPrintable(error));
        QCOMPARE(both->nominal.brp, 10);
        QVERIFY(both->data && both->data->tseg1 == 7);
        QVERIFY(!CanBitTiming::parseCustom(QStringLiteral("10,13,2"), &error));
        QVERIFY(!CanBitTiming::check({65, 13, 2, 1}, CanBitTiming::Sja1000, &error)); // BRP above 64
        QVERIFY(error.contains(QStringLiteral("BRP")));
    }

    void inlineSignals()
    {
        QString error;
        const auto lines = parseInlineSignals(QStringLiteral("# engine\n"
                                                             "102 EngSpeed : 16|16@1+ (1,0) [0|8000] \"rpm\"\n"
                                                             "\n"
                                                             "// a bare one\n"
                                                             "0x18FF50E5 SG_ Temp : 7|8@0- (0.5,-40)\n"
                                                             "00000123 Flag : 0|1@1+\n"),
                                              &error);
        QVERIFY2(lines, qPrintable(error));
        QCOMPARE(lines->size(), 3);
        QCOMPARE(lines->at(0).id, (CanId{0x102, false}));
        QCOMPARE(lines->at(0).signal.unit, QStringLiteral("rpm"));
        QCOMPARE(lines->at(0).signal.maximum, 8000.0);
        QCOMPARE(lines->at(1).id, (CanId{0x18FF50E5, true}));
        QVERIFY(lines->at(1).signal.motorola && lines->at(1).signal.isSigned);
        QCOMPARE(lines->at(1).signal.factor, 0.5);
        QCOMPARE(lines->at(1).signal.offset, -40.0);
        QCOMPARE(lines->at(2).id, (CanId{0x123, true}));
        InlineSignal crossByte = lines->at(1);
        crossByte.signal.start = 2;
        crossByte.signal.length = 5;
        QCOMPARE(crossByte.signal.bitPositions(), QList<int>({2, 1, 0, 15, 14}));
        const auto roundTrip = parseInlineSignals(formatInlineSignal(crossByte), &error);
        QVERIFY2(roundTrip, qPrintable(error));
        QCOMPARE(roundTrip->first().id, crossByte.id);
        QCOMPARE(roundTrip->first().signal.bitPositions(), crossByte.signal.bitPositions());
        QCOMPARE(roundTrip->first().signal.offset, crossByte.signal.offset);
        QCOMPARE(roundTrip->first().signal.factor, crossByte.signal.factor);

        QVERIFY(!parseInlineSignals(QStringLiteral("102 A : 0|8@1+\n102 B : 8|8@2+\n"), &error));
        QVERIFY2(error.contains(QStringLiteral("2")), qPrintable(error)); // names the line
        // A name twice is an error, against other inline lines and against the DBC's signals of that ID.
        QVERIFY(!CanSignalSet::build(nullptr, QStringLiteral("102 A : 0|8@1+\n103 A : 0|8@1+\n"), &error));
        QVERIFY(!CanSignalSet::build(database(), QStringLiteral("102 EngSpeed : 0|8@1+\n"), &error));
        const auto set = CanSignalSet::build(database(), QStringLiteral("102 Extra : 56|8@1+\n"), &error);
        QVERIFY2(set, qPrintable(error));
        CanFrame frame{0x102, false, false, false, false, false, hex(QStringLiteral("75 40 B8 0B 00 00 00 2A")), 0};
        const Message message = set->decode(frame);
        QCOMPARE(message.value(QStringLiteral("Extra")).toLongLong(), 42);
        QCOMPARE(message.value(QStringLiteral("0x102.Extra")).toLongLong(), 42);
        QVERIFY(set->definesSignal(CanId{0x102, false}, QStringLiteral("0x102.Extra")));
        QVERIFY(!set->definesSignal(CanId{0x102, true}, QStringLiteral("0x102.Extra")));
        QCOMPARE(message.keys().last(), QStringLiteral("Extra")); // DBC signals first, then inline ones
    }

    void idSyntax()
    {
        QCOMPARE(Can::parseId(u"102"), (CanId{0x102, false}));
        QCOMPARE(Can::parseId(u"0x7ff"), (CanId{0x7FF, false}));
        QCOMPARE(Can::parseId(u"800"), (CanId{0x800, true}));            // above 0x7FF
        QCOMPARE(Can::parseId(u"00000123"), (CanId{0x123, true}));       // 8 digits, as cansend
        QCOMPARE(Can::parseId(u"0x18ff50e5"), (CanId{0x18FF50E5, true})); // case-insensitive
        QVERIFY(!Can::parseId(u"20000000"));                              // above 0x1FFFFFFF
        QVERIFY(!Can::parseId(u"123456789"));
        QVERIFY(!Can::parseId(u"12G"));
        QVERIFY(!Can::parseId(u""));
        QCOMPARE(Can::idText(0xA8, false), QStringLiteral("0x0A8"));
        QCOMPARE(Can::idText(0x18FF50E5, true), QStringLiteral("0x18FF50E5"));
        QCOMPARE(Can::idText(0x123, true), QStringLiteral("0x00000123"));
    }

    void fdPadding()
    {
        QCOMPARE(Can::fdPaddedLength(8), 8);
        QCOMPARE(Can::fdPaddedLength(9), 12);
        QCOMPARE(Can::fdPaddedLength(33), 48);
        QCOMPARE(Can::fdPaddedLength(64), 64);
        QCOMPARE(Can::fdPaddedLength(65), -1);
        QByteArray data(13, '\x11');
        QVERIFY(Can::padFdPayload(data));
        QCOMPARE(data.size(), 16);
        QCOMPARE(data.right(3), QByteArray(3, '\0'));
        QVERIFY(Can::isValidFdLength(20) && !Can::isValidFdLength(21));
    }

    void slcanLines()
    {
        CanFrame frame{0x102, false, false, false, false, false, hex(QStringLiteral("75 40")), 0};
        QCOMPARE(Slcan::encodeFrame(frame), QByteArray("t10227540\r"));
        frame = {0x18FF50E5, true, false, false, false, false, hex(QStringLiteral("01")), 0};
        QCOMPARE(Slcan::encodeFrame(frame), QByteArray("T18FF50E5101\r"));
        frame = {0x7FF, false, false, false, true, false, QByteArray(3, '\0'), 0};
        QCOMPARE(Slcan::encodeFrame(frame), QByteArray("r7FF3\r"));
        frame.fd = true;
        QVERIFY(!Slcan::encodeFrame(frame)); // no FD on slcan

        auto decoded = Slcan::decodeFrame("t10021133");
        QVERIFY(decoded && decoded->id == 0x100 && !decoded->extended && decoded->data == hex("1133"));
        decoded = Slcan::decodeFrame("t100211334D67"); // with the time stamp
        QVERIFY(decoded && decoded->data == hex("1133"));
        decoded = Slcan::decodeFrame("T18FF50E58C1433ECE16001003");
        QVERIFY(decoded && decoded->extended && decoded->id == 0x18FF50E5 && decoded->data.size() == 8);
        decoded = Slcan::decodeFrame("R000001232");
        QVERIFY(decoded && decoded->rtr && decoded->extended && decoded->data.size() == 2);
        QVERIFY(!Slcan::decodeFrame("t1002113"));  // half a byte
        QVERIFY(!Slcan::decodeFrame("t800100"));   // 0x800 is no standard ID
        QVERIFY(!Slcan::decodeFrame("t1009"));     // 9 bytes
        QVERIFY(!Slcan::decodeFrame("z"));
        QCOMPARE(Slcan::decodeStatus("F24"), std::optional<quint8>(0x24));
        QCOMPARE(Slcan::bitrateCode(500000), 6);
        QCOMPARE(Slcan::bitrateCode(33333), -1);
    }

    void sendText()
    {
        auto frame = Can::parseSendText(QStringLiteral("123#DEADBEEF"));
        QVERIFY(frame && frame->id == 0x123 && !frame->extended && !frame->fd && frame->data == hex("DEADBEEF"));
        frame = Can::parseSendText(QStringLiteral("00000123#11.22.33"));
        QVERIFY(frame && frame->extended && frame->data == hex("112233"));
        frame = Can::parseSendText(QStringLiteral("5AA# 11 22"));
        QVERIFY(frame && frame->data == hex("1122"));
        frame = Can::parseSendText(QStringLiteral("123#R"));
        QVERIFY(frame && frame->rtr && frame->data.isEmpty());
        frame = Can::parseSendText(QStringLiteral("123#R3"));
        QVERIFY(frame && frame->rtr && frame->data.size() == 3);
        frame = Can::parseSendText(QStringLiteral("123##1112233445566778899"));
        QVERIFY(frame && frame->fd && frame->brs && frame->data.size() == 12);
        QCOMPARE(frame->data.left(9), hex("112233445566778899"));
        frame = Can::parseSendText(QStringLiteral("123##0"));
        QVERIFY(frame && frame->fd && !frame->brs && frame->data.isEmpty());
        QVERIFY(!Can::parseSendText(QStringLiteral("hello")));
        QVERIFY(!Can::parseSendText(QStringLiteral("123#123")));          // half a byte
        QVERIFY(!Can::parseSendText(QStringLiteral("123#112233445566778899"))); // 9 bytes classic
        QVERIFY(!Can::parseSendText(QStringLiteral("#11")));
    }

    void frameLines()
    {
        const CanFrame frame{0x102, false, false, false, false, false, hex(QStringLiteral("7540B80B00000000")), 0};
        QCOMPARE(Can::frameLine(frame), QStringLiteral("0x102 [8] 75 40 B8 0B 00 00 00 00"));
        const CanFrame fd{0x18FF50E5, true, true, true, false, false, hex(QStringLiteral("01")), 0};
        QCOMPARE(Can::frameLine(fd), QStringLiteral("0x18FF50E5 [FD] [BRS] [EXT] [1] 01"));
        const auto sample = Can::parseFrameSample(Can::frameLine(fd));
        QVERIFY(sample.error.isEmpty() && sample.id && sample.id->extended && sample.fd);
        QCOMPARE(sample.bytes, fd.data);
        const auto fdSample = Can::parseFrameSample(QStringLiteral("123##1000102030405060708090A0B"));
        QVERIFY(fdSample.error.isEmpty() && fdSample.fd);
        QCOMPARE(fdSample.bytes.size(), 12);
        for (const QString &invalid : {QStringLiteral("123 [9] 11 22 33 44 55 66 77 88 99"),
                                       QStringLiteral("123#112233445566778899"),
                                       QStringLiteral("123##1112233445566778899"),
                                       QStringLiteral("123 [FD] [9] 11 22 33 44 55 66 77 88 99"),
                                       QStringLiteral("123 [2] 11"), QStringLiteral("123 [RTR] [8]")})
            QVERIFY2(!Can::parseFrameSample(invalid).error.isEmpty(), qPrintable(invalid));
        QVERIFY(Can::parseFrameSample(QStringLiteral("11 22 33 44 55 66 77 88 99")).error.isEmpty());
    }

    void overlappingAssignmentsRejectDifferentValuesInEitherOrder()
    {
        const auto set = CanSignalSet::build({}, QStringLiteral("123 whole : 0|8@1+\n123 ready : 0|1@0+"));
        QVERIFY(set);
        CanCommand command;
        command.target = QStringLiteral("123");
        for (const QString &assignment : {QStringLiteral("whole=0, ready=1"), QStringLiteral("ready=1; whole=0")}) {
            command.assignments = assignment;
            QString error;
            QVERIFY(!set->preparePayload(command, &error));
            QVERIFY(error.contains(QStringLiteral("重叠位")));
        }
        command.assignments = QStringLiteral("whole=3, ready=1");
        const auto payload = set->preparePayload(command);
        QVERIFY(payload);
        QCOMPARE(payload->frame.data, hex("0300000000000000"));
        QCOMPARE(payload->signalMask, hex("FF00000000000000"));
    }

    void filter()
    {
        QString error;
        const auto filter = CanFilter::parse(QStringLiteral("100-1FF, 18FF50E5"), &error);
        QVERIFY2(filter, qPrintable(error));
        QVERIFY(filter->accepts(0x100, false) && filter->accepts(0x1FF, false) && !filter->accepts(0x200, false));
        QVERIFY(!filter->accepts(0x150, true));
        QVERIFY(filter->accepts(0x18FF50E5, true));
        QVERIFY(CanFilter::parse(QString())->accepts(0x7FF, false));
        QVERIFY(!CanFilter::parse(QStringLiteral("1FF-100"), &error));
    }
};

QTEST_GUILESS_MAIN(TestCan)
#include "tst_can.moc"
