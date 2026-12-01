#include "comm/can/can_discovery.h"
#include "comm/can/j1939_transport.h"
#include "comm/can/zlg_api.h"
// CAN: the DBC parser and the signal codec against the golden vectors cantools produced, the bit timing against
// the reference rule's vectors, and the small text formats users type (IDs, inline signals, cansend lines, slcan).
#include "comm/can/slcan_protocol.h"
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
        QVERIFY(!Can::parseFrameSample(QStringLiteral("18FECA00##0") + bytes).error.isEmpty());
        QVERIFY(!Can::parseFrameSample(bytes + QStringLiteral("FF")).error.isEmpty());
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
