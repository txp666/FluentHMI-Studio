#include "core/command_encoder.h"
#include "core/dbc.h"
#include "core/manual_command.h"
#include "core/protocol_parser.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtTest/QtTest>

#include <cmath>
#include <limits>

using namespace fhmi;

class TestCommandEncoder : public QObject
{
    Q_OBJECT

  private slots:
    void buttonTriggersAndReleaseFraming()
    {
        using namespace CommandEncoder;
        QJsonObject props{{"command", "ON"}, {"releaseCommand", " OFF "}, {"commandTemplate", "JOG={value}"},
                          {"commandNewline", "\\n"}, {"commandTargetId", "tcp"}, {"commandEndpoint", "peer"},
                          {SendInterval, 20}, {"waitForReply", true}};
        QCOMPARE(buttonTriggerMode(props), ButtonTrigger::Click);
        props.insert("triggerMode", "");
        QCOMPARE(buttonTriggerMode(props), ButtonTrigger::Click);
        QCOMPARE(periodicSendInterval(props), 20);
        QVERIFY(!waitsForReply(props));
        props.insert("triggerMode", ButtonTrigger::Press);
        QCOMPARE(periodicSendInterval(props), 0);
        QVERIFY(waitsForReply(props));
        props.insert("triggerMode", ButtonTrigger::Momentary);
        QCOMPARE(periodicSendInterval(props), 0);
        QVERIFY(!supportsReplyWait(props) && !waitsForReply(props));
        auto release = buttonReleaseFromProperties(props);
        QVERIFY2(release.command, qPrintable(release.error));
        QCOMPARE(release.command->bytes, QByteArray("JOG=OFF\n"));
        QCOMPARE(release.command->route.connectionId, QStringLiteral("tcp"));
        QCOMPARE(release.command->route.endpoint, QStringLiteral("peer"));
        const QJsonObject templates{{"line", FrameTemplates::Entry{"line", {"line", {{"terminator", ";"}}}, {}}.toJson()}};
        props.insert(FrameTemplates::SendId, "line");
        release = buttonReleaseFromProperties(props, nullptr, templates);
        QVERIFY(release.command);
        QCOMPARE(release.command->bytes, QByteArray("JOG=OFF;"));

        props = {{"commandMode", "JSON"}, {"commandTemplate", R"({"run":{value}})"},
                 {"commandJsonNewline", "\\n"}, {"releaseCommand", "false"}};
        release = buttonReleaseFromProperties(props);
        QVERIFY(release.command);
        QCOMPARE(release.command->bytes, QByteArray("{\"run\":false}\n"));
        props = {{"commandMode", "HEX"}, {"releaseCommand", "00 01"}, {"frameHeader", "AA"}, {"frameTail", "55"}};
        BinaryFrameLayout layout;
        release = buttonReleaseFromProperties(props, &layout);
        QVERIFY(release.command);
        QCOMPARE(release.command->bytes, QByteArray::fromHex("aa000155"));
        props.insert("releaseCommand", "zz");
        release = buttonReleaseFromProperties(props);
        QVERIFY(!release.command && !release.error.isEmpty());

        props = {{"commandMode", "CAN"}, {"triggerMode", ButtonTrigger::Momentary}, {"canId", "123"},
                 {"commandTargetId", "bus"}, {"commandEndpoint", "CAN1"}, {"canFd", true},
                 {"canCycle", 25}, {"command", "ff"}, {"releaseCommand", "00 01"}};
        release = buttonReleaseFromProperties(props);
        QVERIFY(release.command);
        QCOMPARE(release.command->kind, EncodedCommand::Kind::Can);
        QCOMPARE(release.command->can.target, QStringLiteral("123"));
        QCOMPARE(release.command->route.endpoint, QStringLiteral("CAN1"));
        QVERIFY(release.command->can.fd && release.command->can.payload && release.command->can.cycleMs == 0);
        QCOMPARE(*release.command->can.payload, QByteArray::fromHex("0001"));
        const auto press = buttonFromProperties(props);
        QVERIFY(press.command && press.command->can.cycleMs == 0);

        for (const auto *mode : {"文本", "HEX", "JSON", "CAN", "Modbus", "S7"}) {
            const auto empty = buttonReleaseFromProperties({{"commandMode", mode}, {"releaseCommand", " \t"}});
            QVERIFY(!empty.command && empty.error.isEmpty());
        }
    }

    void momentaryPlcWrites()
    {
        using namespace CommandEncoder;
        QJsonObject props{{"commandMode", "Modbus"}, {"commandTargetId", "plc"}, {"commandEndpoint", "line"},
                          {"mbSlave", 7}, {"mbAddress", 42}, {"mbValue", "1"}, {"releaseCommand", "0"}};
        auto encodeRelease = [&](int function) {
            props.insert("mbFunc", functionOptions({function}).first());
            return buttonReleaseFromProperties(props);
        };
        for (int fn : {1, 2, 3, 4}) {
            const auto read = encodeRelease(fn);
            QVERIFY(!read.command && read.error.isEmpty());
        }
        for (int fn : {5, 6}) {
            const auto release = encodeRelease(fn);
            QVERIFY2(release.command, qPrintable(release.error));
            QCOMPARE(release.command->modbus.func, fn);
            QCOMPARE(release.command->modbus.slave, 7);
            QCOMPARE(release.command->modbus.address, 42);
            QCOMPARE(release.command->modbus.value, 0);
            QCOMPARE(release.command->route.connectionId, QStringLiteral("plc"));
            QCOMPARE(release.command->route.endpoint, QStringLiteral("line"));
        }
        props.insert("mbBit", 5);
        props.insert("mbBitAction", "置位");
        props.remove("releaseCommand");
        auto release = encodeRelease(6);
        QVERIFY(release.command && release.command->modbus.writesBit());
        QCOMPARE(release.command->modbus.withBit(0x1234), quint16(0x1214));
        props.insert("releaseMbBitAction", "取反");
        release = encodeRelease(6);
        QVERIFY(release.command);
        QCOMPARE(release.command->modbus.bitAction, ModbusBitAction::Toggle);
        props.remove("mbBit");
        props.insert("mbRegOrder", "小端(CD AB)");
        props.insert("mbDataType", "uint32");
        props.insert("releaseCommand", "19088743");
        release = encodeRelease(16);
        QVERIFY(release.command);
        QCOMPARE(release.command->modbus.registers, QList<quint16>({0x4567, 0x0123}));
        props.insert("mbDataType", "uint64");
        props.insert("releaseCommand", "81985529216486895");
        release = encodeRelease(16);
        QVERIFY(release.command);
        QCOMPARE(release.command->modbus.registers, QList<quint16>({0xcdef, 0x89ab, 0x4567, 0x0123}));

        props = {{"commandMode", "S7"}, {"commandTargetId", "plc"},
                 {"s7Command", QJsonObject{{"address", "DB1.DBW4"}, {"dataType", "INT"}, {"value", "123"}}},
                 {"releaseCommand", "-2"}};
        release = buttonReleaseFromProperties(props);
        QVERIFY2(release.command, qPrintable(release.error));
        QCOMPARE(release.command->s7.targetId, QStringLiteral("plc"));
        QCOMPARE(release.command->s7.point.address.canonical, QStringLiteral("DB1.DBW4"));
        QCOMPARE(release.command->s7.bytes, QByteArray::fromHex("fffe"));
    }

    void replyWaitOnlySupportsSingleShotCommands()
    {
        using namespace CommandEncoder;
        const QStringList supported{QString(), QStringLiteral("文本"), QStringLiteral("JSON"), QStringLiteral("HEX"),
                                    QStringLiteral("CAN")};
        const QStringList unsupported{QStringLiteral("Modbus"), QStringLiteral("S7"),
                                      QStringLiteral("unknown")};
        for (const auto &mode : supported + unsupported) {
            const bool expected = supported.contains(mode);
            QJsonObject properties{{"commandMode", mode}};
            QCOMPARE(supportsReplyWait(mode), expected);
            QCOMPARE(supportsReplyWait(properties), expected);
            QVERIFY(!waitsForReply(properties));
            properties.insert("waitForReply", false);
            QVERIFY(!waitsForReply(properties));
            properties.insert("waitForReply", true);
            QCOMPARE(waitsForReply(properties), expected);
            properties.insert("sendIntervalMs", 50);
            QVERIFY(!supportsReplyWait(properties));
            QVERIFY(!waitsForReply(properties));
        }
        QVERIFY(!supportsReplyWait(QJsonObject{{"commandMode", "CAN"}, {"canCycle", 10}}));
        QVERIFY(!waitsForReply({{"commandMode", "CAN"}, {"canCycle", "50"}, {"waitForReply", true}}));
        QVERIFY(waitsForReply({{"commandMode", "CAN"}, {"canCycle", 0}, {"waitForReply", true}}));
    }

    void canReplyExpectationMatchesPrefixesAndUdsResponsePending()
    {
        using namespace CommandEncoder;
        QJsonObject props{{"commandMode", "CAN"}, {"replyCanId", " 0x7E8 "}, {"replySuccess", "62 F1 90"},
                          {"replyFailure", "7F 22"}};
        QString error;
        auto expectation = replyExpectation(props, &error);
        QVERIFY2(expectation, qPrintable(error));
        QVERIFY(expectation->canMode && expectation->hexMode);
        QCOMPARE(expectation->replyCanId, (std::optional<CanId>{{0x7E8, false}}));
        const auto payload = [](const char *hex) { return QByteArray::fromHex(hex); };
        bool pending78 = false;
        QCOMPARE(expectation->matchCanPayload(payload("7F2278"), &pending78), ReplyMatch::Pending);
        QVERIFY(pending78);
        QCOMPARE(expectation->matchCanPayload(payload("62F1904C5356"), &pending78), ReplyMatch::Success);
        QVERIFY(!pending78);
        QCOMPARE(expectation->matchCanPayload(payload("0062F190")), ReplyMatch::Pending);
        QCOMPARE(expectation->matchCanPayload(payload("62F187")), ReplyMatch::Pending);
        QCOMPARE(expectation->matchCanPayload(payload("7F2233")), ReplyMatch::Failure);

        props.insert("replyFailure", "7F 22 78");
        QCOMPARE(replyExpectation(props)->matchCanPayload(payload("7F2278"), &pending78), ReplyMatch::Failure);
        QVERIFY(!pending78);
        props.insert("replyFailure", "7F 2E");
        props.insert("replySuccess", "7F 22");
        QCOMPARE(replyExpectation(props)->matchCanPayload(payload("7F2278"), &pending78), ReplyMatch::Success);
        QVERIFY(!pending78);
        const auto noPatterns = replyExpectation({{"commandMode", "CAN"}});
        QCOMPARE(noPatterns->matchCanPayload(payload("7F2278"), &pending78), ReplyMatch::Pending);
        QVERIFY(pending78);
        QCOMPARE(noPatterns->matchCanPayload(payload("62F190")), ReplyMatch::Success);
        props.insert("replyCanId", "000007E8");
        QVERIFY(replyExpectation(props)->replyCanId->extended);
        for (const auto *id : {"zz", "20000000", "7E8-7EF"}) {
            props.insert("replyCanId", id);
            QVERIFY(!replyExpectation(props, &error));
            QVERIFY(error.contains("CAN ID"));
        }
        props.remove("replyCanId");
        props.insert("replySuccess", "success");
        QVERIFY(!replyExpectation(props, &error));
        QVERIFY(error.contains("HEX"));
    }

    void replyExpectationDefaultsAndClampsTimeout()
    {
        using namespace CommandEncoder;
        const auto defaults = replyExpectation({});
        QVERIFY(defaults);
        QCOMPARE(defaults->timeoutMs, 1000);
        QCOMPARE(defaults->successText, QStringLiteral("设置成功"));
        QCOMPARE(defaults->failureText, QStringLiteral("设置失败"));
        QCOMPARE(defaults->match({}, "utf-8"), ReplyMatch::Pending);
        QCOMPARE(defaults->match(QByteArray(1, '\0'), "utf-8"), ReplyMatch::Success);

        const auto shortWait = replyExpectation({{"replyTimeoutMs", 1}, {"replySuccessText", "  Applied "},
                                                 {"replyFailureText", " \t"}});
        QVERIFY(shortWait);
        QCOMPARE(shortWait->timeoutMs, 10);
        QCOMPARE(shortWait->successText, QStringLiteral("Applied"));
        QCOMPARE(shortWait->failureText, defaults->failureText);
        const auto longWait = replyExpectation({{"replyTimeoutMs", 1.0e10}, {"replyFailureText", "  Rejected  "}});
        QVERIFY(longWait);
        QCOMPARE(longWait->timeoutMs, 60000);
        QCOMPARE(longWait->failureText, QStringLiteral("Rejected"));
    }

    void textReplyMatchingChecksFailureFirstAndUsesTheReceiveEncoding()
    {
        using namespace CommandEncoder;
        const auto reply = replyExpectation({{"commandMode", "JSON"}, {"replySuccess", "OK"}, {"replyFailure", "NOT_OK"}});
        QVERIFY(reply);
        QCOMPARE(reply->match("O", "utf-8"), ReplyMatch::Pending);
        QCOMPARE(reply->match("OK\r\n", "utf-8"), ReplyMatch::Success);
        QCOMPARE(reply->match("NOT_OK", "utf-8"), ReplyMatch::Failure);
        QCOMPARE(reply->match("ok", "utf-8"), ReplyMatch::Pending);

        const auto gbk = replyExpectation({{"replySuccess", " 成功 "}});
        QVERIFY(gbk);
        const auto bytes = QByteArray::fromHex("20B3C9B9A620");
        QCOMPARE(gbk->match(bytes.left(2), "gbk"), ReplyMatch::Pending);
        QCOMPARE(gbk->match(bytes, "gbk"), ReplyMatch::Success);
        QCOMPARE(gbk->match(bytes.trimmed(), "gbk"), ReplyMatch::Pending);
        QCOMPARE(gbk->match(bytes, "utf-8"), ReplyMatch::Pending);

        const auto failureOnly = replyExpectation({{"replyFailure", "ERR"}});
        QVERIFY(failureOnly);
        QCOMPARE(failureOnly->match("OK", "utf-8"), ReplyMatch::Pending);
        QCOMPARE(failureOnly->match("ERR", "utf-8"), ReplyMatch::Failure);
    }

    void hexReplyMatchingValidatesBothConditions()
    {
        using namespace CommandEncoder;
        QJsonObject properties{{"commandMode", "HEX"}, {"replySuccess", "AA 55 00"}, {"replyFailure", "AA 55 FF"}};
        QString error;
        const auto reply = replyExpectation(properties, &error);
        QVERIFY2(reply, qPrintable(error));
        QVERIFY(reply->hexMode);
        QCOMPARE(reply->successBytes, QByteArray::fromHex("AA5500"));
        QCOMPARE(reply->failureBytes, QByteArray::fromHex("AA55FF"));
        QCOMPARE(reply->match(QByteArray::fromHex("00AA55"), {}), ReplyMatch::Pending);
        QCOMPARE(reply->match(QByteArray::fromHex("00AA5500FF"), {}), ReplyMatch::Success);
        QCOMPARE(reply->match(QByteArray::fromHex("AA5500AA55FF"), {}), ReplyMatch::Failure);

        properties.insert("replySuccess", "AA GG");
        QVERIFY(!replyExpectation(properties, &error));
        QCOMPARE(error, QStringLiteral("成功条件不是有效的 HEX 字节"));
        properties.insert("replySuccess", " \t");
        properties.insert("replyFailure", "ZZ");
        QVERIFY(!replyExpectation(properties, &error));
        QCOMPARE(error, QStringLiteral("失败条件不是有效的 HEX 字节"));
        properties.insert("replyFailure", QString());
        const auto any = replyExpectation(properties);
        QVERIFY(any);
        QCOMPARE(any->match({}, {}), ReplyMatch::Pending);
        QCOMPARE(any->match(QByteArray(1, '\0'), {}), ReplyMatch::Success);
    }

    void typedRegisterWritesUseFc06OrFc16()
    {
        struct Case
        {
            int func, address;
            QString value, type, order;
            QByteArray pdu;
        };
        const QString ab = QStringLiteral("大端(AB CD)"), cd = QStringLiteral("小端(CD AB)");
        const QList<Case> cases = {
            {16, 100, "25.3", "float32", ab, QByteArray::fromHex("0110006400020441ca6666")},
            {16, 100, "25.3", "float32", cd, QByteArray::fromHex("01100064000204666641ca")},
            {16, 0, "-2", "int32", ab, QByteArray::fromHex("01100000000204fffffffe")},
            {16, 0, "70000", "uint32", ab, QByteArray::fromHex("01100000000204000111 70")},
            {16, 5, "42", "uint16", ab, QByteArray::fromHex("011000050001 02002a")},
            {6, 7, "-1", "int16", ab, QByteArray::fromHex("01060007ffff")},
        };
        for (const Case &c : cases) {
            QString error;
            const auto request = CommandEncoder::modbusRequest(1, c.func, c.address, c.value, c.type, c.order, &error);
            QVERIFY2(request, qPrintable(error));
            QCOMPARE(CommandEncoder::rtuFrame(*request), c.pdu + modbusCrc(c.pdu));
        }
        const auto request = CommandEncoder::modbusRequest(1, 16, 100, QStringLiteral("25.3"), "float32", ab);
        QCOMPARE(CommandEncoder::tcpFrame(*request, 0x1234).toHex(), QByteArray("12340000000b0110006400020441ca6666"));
        QCOMPARE(CommandEncoder::asciiFrame(*request), QByteArray(":0110006400020441CA6666AE\r\n"));
        const QList<std::tuple<int, int, QString, QString>> rejected = {
            {6, 7, "1", "float32"}, {16, 65535, "1", "uint32"}, {16, 0, "1e39", "float32"},
            {16, 0, "nan", "float32"}, {16, 0, "40000", "int16"}, {16, 0, "1.5", "int32"}, {16, 0, "1", "double"}};
        for (const auto &[func, address, value, type] : rejected) {
            QVERIFY2(!CommandEncoder::modbusRequest(1, func, address, value, type, ab), qPrintable(value + type));
        }
        // Widgets take the type and order from their properties.
        const CommandResult fromWidget = CommandEncoder::encode(
            {{"commandMode", "Modbus"}, {"mbSlave", 1}, {"mbFunc", "16 写多个寄存器"}, {"mbAddress", 100},
             {"mbDataType", "float32"}},
            QStringLiteral("25"));
        QVERIFY(fromWidget.command);
        QCOMPARE(CommandEncoder::rtuFrame(fromWidget.command->modbus).toHex(),
                 QByteArray("0110006400020441c8000061b6"));

        const auto fc06 = CommandEncoder::modbusFunctionSpec(0x06);
        QCOMPARE(fc06.dataTypes, QStringList({"uint16", "int16"}));
        QCOMPARE(CommandEncoder::modbusValueRange(QStringLiteral("uint32"))->maximum, 4294967295.0);
        const auto button = CommandEncoder::buttonFromProperties({{"commandMode", "Modbus"},
            {"mbFunc", "16 写多个寄存器"}, {"mbAddress", 100}, {"mbDataType", "float32"}, {"mbValue", "25.3"}});
        QVERIFY(button.command);
        QCOMPARE(CommandEncoder::rtuFrame(button.command->modbus), CommandEncoder::rtuFrame(*request));

        const QJsonObject fromPoint{{"commandMode", "Modbus"}, {"mbFunc", "16 写多个寄存器"},
            {"commandInputs", QJsonArray{QJsonObject{{"inputId", "@point:rpm"}, {"dataType", "uint16"}}}}};
        const auto withValue = [&](const QVariant &value) {
            return CommandEncoder::buttonFromProperties(fromPoint, [&](const QString &) {
                return std::optional{CommandEncoder::InputValue{value, QStringLiteral("rpm")}};
            });
        };
        const auto integral = withValue(1500.0);
        QVERIFY2(integral.command, qPrintable(integral.error));
        QCOMPARE(integral.command->modbus.registers, QList<quint16>{1500});
        QVERIFY(!withValue(1500.5).command);
        QVERIFY(!withValue(QStringLiteral("1500.0")).command);
    }

    void wideRegisterValues_data()
    {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QString>("input");
        QTest::addColumn<QList<quint16>>("expected");
        const auto row = [](const char *name, const char *type, const char *input, QList<quint16> words = {}) {
            QTest::newRow(name) << QString::fromLatin1(type) << QString::fromLatin1(input) << words;
        };
        row("uint64 zero", "uint64", "0", {0, 0, 0, 0});
        row("uint64 signed max", "uint64", "9223372036854775807", {0x7fff, 0xffff, 0xffff, 0xffff});
        row("uint64 first unsigned", "uint64", "9223372036854775808", {0x8000, 0, 0, 0});
        row("uint64 max", "uint64", "  +18446744073709551615  ", {0xffff, 0xffff, 0xffff, 0xffff});
        row("uint64 overflow", "uint64", "18446744073709551616");
        row("uint64 negative", "uint64", "-1");
        row("uint64 negative zero", "uint64", "-0");
        row("int64 min", "int64", "-9223372036854775808", {0x8000, 0, 0, 0});
        row("int64 minus one", "int64", "-1", {0xffff, 0xffff, 0xffff, 0xffff});
        row("int64 max", "int64", "9223372036854775807", {0x7fff, 0xffff, 0xffff, 0xffff});
        row("int64 overflow", "int64", "9223372036854775808");
        row("int64 underflow", "int64", "-9223372036854775809");
        row("float64 pi", "float64", "-3.141592653589793", {0xc009, 0x21fb, 0x5444, 0x2d18});
        row("float64 max", "float64", "1.7976931348623157e+308", {0x7fef, 0xffff, 0xffff, 0xffff});
        row("float64 overflow", "float64", "1.8e308");
        row("float64 infinity", "float64", "inf");
        row("float64 NaN", "float64", "nan");
    }

    void wideRegisterValues()
    {
        using namespace CommandEncoder;
        QFETCH(QString, type);
        QFETCH(QString, input);
        QFETCH(QList<quint16>, expected);
        QString error;
        const auto words = modbusRegisters(input, type, {}, &error);
        const auto request = modbusRequest(1, 0x10, 65532, input, type, {}, &error);
        if (expected.isEmpty()) {
            QVERIFY(!words);
            QVERIFY(!request);
            QVERIFY(error.contains(type));
            return;
        }
        QVERIFY2(words && request, qPrintable(error));
        QCOMPARE(*words, expected);
        QCOMPARE(request->registers, expected);
        QCOMPARE(request->value, 4);
        QVERIFY(!modbusRequest(1, 0x10, 65533, input, type, {}, &error));
        QCOMPARE(error, QStringLiteral("Modbus 从站地址或寄存器地址超出范围"));
    }

    void modbusRegisterOrders()
    {
        using namespace CommandEncoder;
        QCOMPARE(dataTypes(), QStringList({"uint16", "int16", "uint32", "int32", "float32", "uint64", "int64", "float64"}));
        QCOMPARE(modbusFunctionSpec(0x10).dataTypes, dataTypes());
        QCOMPARE(registerCount(u"uint16"), 1);
        QCOMPARE(registerCount(u"float32"), 2);
        QCOMPARE(registerCount(u"float64"), 4);
        QCOMPARE(registerCount(u"double"), 0);
        QCOMPARE(modbusValueRange(u"int64")->minimum, -0x1p63);
        QCOMPARE(modbusValueRange(u"int64")->maximum, std::nextafter(0x1p63, 0.0));
        QCOMPARE(modbusValueRange(u"uint64")->minimum, 0.0);
        QCOMPARE(modbusValueRange(u"uint64")->maximum, std::nextafter(0x1p64, 0.0));
        QCOMPARE(modbusValueRange(u"float64")->minimum, -std::numeric_limits<double>::max());
        QCOMPARE(modbusValueRange(u"float64")->maximum, std::numeric_limits<double>::max());

        const auto orders = registerOrders();
        QCOMPARE(orders, QStringList({"大端(AB CD)", "小端(CD AB)", "大端字节交换(BA DC)", "小端字节交换(DC BA)"}));
        const QList<QByteArray> bytes32{"01234567", "45670123", "23016745", "67452301"};
        const QList<QByteArray> bytes64{"0123456789abcdef", "cdef89ab45670123", "23016745ab89efcd", "efcdab8967452301"};
        for (qsizetype i = 0; i < orders.size(); ++i) {
            const auto narrow = modbusRequest(1, 0x10, 0, "19088743", "uint32", orders.at(i));
            const auto wide = modbusRequest(1, 0x10, 0, "81985529216486895", "uint64", orders.at(i));
            QVERIFY(narrow && wide);
            QCOMPARE(rtuFrame(*narrow).mid(7, 4).toHex(), bytes32.at(i));
            QCOMPARE(rtuFrame(*wide).mid(7, 8).toHex(), bytes64.at(i));
        }
        QString error;
        QVERIFY(!modbusRegisters("1", "uint64", "unknown", &error));
        QCOMPARE(error, QStringLiteral("未知的 Modbus 寄存器序: unknown"));
        for (const QString &type : dataTypes().sliced(5)) {
            QVERIFY(!modbusRequest(1, 0x06, 0, "1", type, {}, &error));
            QCOMPARE(error, QStringLiteral("64 位数据占四个寄存器，请用 16 写多个寄存器"));
        }
        QVERIFY(!modbusRequest(1, 0x06, 0, "1", "int32", {}, &error));
        QCOMPARE(error, QStringLiteral("32 位数据占两个寄存器，请用 16 写多个寄存器"));
    }

    void fc16WideSingleAndMultipleInputs()
    {
        using namespace CommandEncoder;
        QJsonObject props{{"commandMode", "Modbus"}, {"mbFunc", "16 写多个寄存器"}, {"mbAddress", 65532},
                          {"mbDataType", "uint64"}, {"mbValue", "18446744073709551615"}, {"mbRegOrder", "小端字节交换(DC BA)"}};
        const auto single = buttonFromProperties(props);
        QVERIFY2(single.command, qPrintable(single.error));
        QCOMPARE(rtuFrame(single.command->modbus).left(15).toHex(), QByteArray("0110fffc000408ffffffffffffffff"));

        const QJsonObject u64{{"inputId", "@point:counter"}, {"dataType", "uint64"}};
        QJsonArray rows{u64, QJsonObject{{"inputId", "signed"}, {"dataType", "int64"}},
                       QJsonObject{{"inputId", "real"}, {"dataType", "float64"}},
                       QJsonObject{{"inputId", "flags"}, {"dataType", "uint16"}}};
        const QHash<QString, QVariant> values{{"@point:counter", std::numeric_limits<qulonglong>::max() - 1},
                                             {"signed", std::numeric_limits<qlonglong>::min()},
                                             {"real", -3.141592653589793}, {"flags", 42}};
        const auto read = [&](const QString &id) -> std::optional<InputValue> {
            return InputValue{values.value(id), id};
        };
        props.insert("commandInputs", rows);
        props.insert("mbAddress", 65523);
        const auto multi = buttonFromProperties(props, read);
        QVERIFY2(multi.command, qPrintable(multi.error));
        QCOMPARE(rtuFrame(multi.command->modbus).left(33).toHex(), QByteArray(
            "0110fff3000d1afeffffffffffffff0000000000000080182d4454fb2109c0002a"));
        QCOMPARE(multi.command->inputValues.at(0).address.value(), 65523);
        QCOMPARE(multi.command->inputValues.at(1).address.value(), 65527);
        QCOMPARE(multi.command->inputValues.at(2).address.value(), 65531);
        QCOMPARE(multi.command->inputValues.at(3).address.value(), 65535);
        props.insert("mbAddress", 65524);
        QVERIFY(!buttonFromProperties(props, read).command);

        rows = {};
        for (int i = 0; i < 30; ++i)
            rows.append(u64);
        props.insert("mbAddress", 0);
        props.insert("commandInputs", rows);
        QVERIFY(buttonFromProperties(props, read).command);
        rows.append(u64);
        props.insert("commandInputs", rows);
        const auto oversized = buttonFromProperties(props, read);
        QVERIFY(!oversized.command);
        QCOMPARE(oversized.error, QStringLiteral("FC16 每帧最多写入 123 个寄存器"));
    }

    void textUsesTemplateAndNewline()
    {
        const QJsonObject props{{"commandTemplate", "SET {value}"}, {"commandNewline", "\\n"}};
        const CommandResult r = CommandEncoder::encode(props, "42");
        QVERIFY(r.command);
        QCOMPARE(r.command->bytes, QByteArray("SET 42\n"));
    }

    void buttonTemplatesEncodeOneCommandFromCurrentInputs()
    {
        QJsonObject properties{
            {"commandInputs", QJsonArray{QJsonObject{{"inputId", "p"}, {"variable", "kp"}, {"dataType", "uint16"}},
                                         QJsonObject{{"inputId", "i"}, {"variable", "ki"}, {"dataType", "float32"}},
                                         QJsonObject{{"inputId", "d"}, {"variable", "extra"}, {"dataType", "HEX字符串"}}}},
            {"commandTargetId", "device"}, {"byteOrder", "小端(LE)"}, {"frameHeader", "F0"}, {"frameTail", "7F"}};
        QHash<QString, QString> values{{"p", "258"}, {"i", "0.25"}, {"d", " {kp} "}};
        QHash<QString, int> reads;
        const auto read = [&](const QString &id) -> std::optional<CommandEncoder::InputValue> {
            ++reads[id];
            return CommandEncoder::InputValue{values.value(id), {}};
        };

        properties.insert("commandMode", "文本");
        properties.insert("commandTemplate", "KP={kp},KI={ki},D={extra},KP={kp}");
        auto result = CommandEncoder::buttonFromProperties(properties, read);
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(result.command->bytes, QByteArray("KP=258,KI=0.25,D= {kp} ,KP=258\r\n"));
        QCOMPARE(result.command->route.connectionId, QStringLiteral("device"));
        QCOMPARE(reads.value("p"), 1);
        QCOMPARE(result.command->inputValues.size(), 3);

        values["d"] = "0A 0B";
        properties.insert("commandMode", "HEX");
        properties.insert("commandTemplate", "A5 {kp} {ki} {extra}");
        result = CommandEncoder::buttonFromProperties(properties, read);
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(result.command->bytes, QByteArray::fromHex("F0A502010000803E0A0B7F"));
        values["p"] = "70000";
        QVERIFY(!CommandEncoder::buttonFromProperties(properties, read).command);
        values["p"] = "258";

        properties.insert("commandMode", "CAN");
        properties.insert("canId", "0x123");
        properties.insert("canCycle", 30);
        properties.insert("commandTemplate", "{kp} {ki} {extra}");
        result = CommandEncoder::buttonFromProperties(properties, read);
        QVERIFY2(result.command, qPrintable(result.error));
        QString error;
        auto payload = CanSignalSet{}.preparePayload(result.command->can, &error);
        QVERIFY2(payload, qPrintable(error));
        QCOMPARE(payload->frame.data, QByteArray::fromHex("02010000803E0A0B"));
        QCOMPARE(payload->periodMs, 0);

        auto dbc = Dbc::parse("BO_ 291 PID: 3 Node\n SG_ Kp : 0|16@1+ (1,0) [0|65535] \"\" Node\n"
                              " SG_ Ki : 16|8@1+ (0.25,0) [0|63.75] \"\" Node\n"
                              "BA_ \"GenMsgCycleTime\" BO_ 291 50;\n");
        QVERIFY(dbc);
        const auto signalSet = CanSignalSet::build(std::make_shared<CanDatabase>(std::move(*dbc)), {});
        QVERIFY(signalSet);
        properties.insert("canId", "PID");
        properties.remove("canCycle");
        properties.insert("commandTemplate", "Kp={kp},Ki={ki}");
        result = CommandEncoder::buttonFromProperties(properties, read);
        QVERIFY2(result.command, qPrintable(result.error));
        payload = signalSet->preparePayload(result.command->can, &error);
        QVERIFY2(payload, qPrintable(error));
        QCOMPARE(payload->frame.data, QByteArray::fromHex("020101"));
        QCOMPARE(payload->periodMs, 0);
        QCOMPARE(CommandEncoder::inputValuesText(*result.command), QStringLiteral("p = 258\ni = 0.25"));
        const auto single = CommandEncoder::encode({{"commandMode", "CAN"}, {"canId", "PID"}}, "Kp=258");
        QVERIFY(single.command);
        const auto cyclic = signalSet->preparePayload(single.command->can, &error);
        QVERIFY2(cyclic, qPrintable(error));
        QCOMPARE(cyclic->periodMs, 50);

        values["p"] = "258,Ki=1";
        QVERIFY(!CommandEncoder::buttonFromProperties(properties, read).command);
        values["p"] = "258";
        properties.insert("commandTemplate", "Kp={typo}");
        result = CommandEncoder::buttonFromProperties(properties, read);
        QVERIFY(!result.command);
        QVERIFY(result.error.contains(QStringLiteral("{typo}")));

        properties.insert("commandMode", "JSON");
        properties.insert("command", "7");
        properties.insert("commandTemplate", "{\"legacy\":{value}}");
        result = CommandEncoder::buttonFromProperties(properties, read);
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(result.command->bytes, QByteArray("{\"legacy\":7}"));
        properties.insert("jsonUseInputs", true);
        properties.insert("commandTemplate", "{\"kp\":{kp},\"extra\":{extra},\"ki\":{ki}}");
        values["d"] = QStringLiteral("x\"y\n");
        result = CommandEncoder::buttonFromProperties(properties, read);
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(result.command->bytes, QByteArray("{\"kp\":258,\"extra\":\"x\\\"y\\n\",\"ki\":0.25}"));
        properties.insert("commandTemplate", "{\"kp\":\"{kp}\"}");
        QVERIFY(!CommandEncoder::buttonFromProperties(properties, read).command);
    }

    void binaryLengthAndChecksumsMatchTheReceiveRules()
    {
        QJsonObject layout{{"lengthOffset", 2}, {"lengthSize", 1}, {"checksum", "异或"}, {"checksumStart", 3}};
        QJsonObject properties{{"commandMode", "HEX"}, {"frameHeader", "AA 55"}, {"frameTail", "0D"}, {"txFrame", layout}};
        const QList<QPair<QString, QByteArray>> frames{
            {QStringLiteral("数据"), QByteArray::fromHex("AA5503102230020D")},
            {QStringLiteral("长度字段之后"), QByteArray::fromHex("AA5505102230020D")},
            {QStringLiteral("整帧"), QByteArray::fromHex("AA5508102230020D")}};
        for (const auto &[covers, expected] : frames) {
            layout.insert("lengthCovers", covers);
            properties.insert("txFrame", layout);
            const auto command = CommandEncoder::encode(properties, QStringLiteral("10 22 30"));
            QVERIFY2(command.command, qPrintable(command.error));
            QCOMPARE(command.command->bytes, expected);
            const auto manual = ManualCommand::encode(properties, QStringLiteral("10 22 30"));
            QVERIFY2(manual.command, qPrintable(manual.error));
            QCOMPARE(manual.command->bytes, expected);
            auto receive = layout;
            receive.insert("header", "AA 55");
            receive.insert("footer", "0D");
            QString error;
            const auto parser = createParser(QStringLiteral("hex"), receive, &error);
            QVERIFY2(parser, qPrintable(error));
            QCOMPARE(parser->frames(expected), QList<QByteArray>{expected});
        }
        const auto raw = ManualCommand::encode({{"commandMode", "HEX"}}, QStringLiteral("10 22 30"));
        QVERIFY(raw.command);
        QCOMPARE(raw.command->bytes, QByteArray::fromHex("102230"));
        const auto crc = buildHexFrame(QByteArray::fromHex("01030000000A"), {}, {},
                                       {{"checksum", "CRC16-Modbus"}, {"checksumEndian", "小端(LE)"}});
        QCOMPARE(crc, std::optional(QByteArray::fromHex("01030000000AC5CD")));
        HexFrameConfig crcReceive;
        crcReceive.header.clear();
        crcReceive.footer.clear();
        crcReceive.fixedLength = 8;
        crcReceive.checksum = HexChecksum::Crc16Modbus;
        crcReceive.checksumLittleEndian = true;
        QByteArray calculated;
        const HexFrameParser crcParser(crcReceive);
        QCOMPARE(crcParser.sampleIssue(QByteArray::fromHex("01030000000ACDC5"), &calculated), HexFrameParser::Issue::Checksum);
        QCOMPARE(calculated, QByteArray::fromHex("C5CD"));
        crcReceive.checksumStart = 7;
        QCOMPARE(HexFrameParser(crcReceive).sampleIssue(*crc, &calculated), HexFrameParser::Issue::ChecksumRange);
        QVERIFY(calculated.isEmpty());
        properties.insert("txFrame", QJsonObject{{"fixedLength", 6}});
        QVERIFY(CommandEncoder::encode(properties, QStringLiteral("10 22 30")).command);
        QVERIFY(!CommandEncoder::encode(properties, QStringLiteral("10 22")).command);
        QVERIFY(!buildHexFrame(QByteArray(256, '\0'), {}, {}, {{"lengthOffset", 0}, {"lengthSize", 1}}));
        const auto longFrame = buildHexFrame(QByteArray(258, '\0'), {}, {},
            {{"lengthOffset", 0}, {"lengthSize", 2}, {"lengthEndian", "小端(LE)"}});
        QVERIFY(longFrame);
        QCOMPARE(longFrame->left(2), QByteArray::fromHex("0201"));

        properties = {{"commandMode", "CAN"}, {"canId", "123"},
                      {"txFrame", QJsonObject{{"lengthOffset", 0}, {"checksum", "和校验"}, {"checksumStart", 1}}}};
        const auto can = CommandEncoder::encode(properties, QStringLiteral("10 22 30"));
        QVERIFY2(can.command, qPrintable(can.error));
        const auto payload = CanSignalSet{}.preparePayload(can.command->can);
        QVERIFY(payload);
        QCOMPARE(payload->frame.data, QByteArray::fromHex("0310223062"));
    }

    void namedTemplatesEncodeTextAndCanPayloads()
    {
        const QJsonObject templates{
            {"line", FrameTemplates::Entry{"Text", {"line", {{"encoding", "gbk"}, {"terminator", ";"}}}, {}}.toJson()},
            {"hex", FrameTemplates::Entry{"Binary", {"hex", {{"header", "AA55"}, {"footer", "0D"},
                {"lengthOffset", 2}, {"checksum", "异或"}, {"checksumStart", 3}}}, {}}.toJson()}};
        QJsonObject properties{{"commandMode", "JSON"}, {"commandTemplate", "{\"status\":{value}}"},
                               {FrameTemplates::SendId, "line"}};
        const auto text = CommandEncoder::encode(properties, QStringLiteral("开"), nullptr, templates);
        QVERIFY2(text.command, qPrintable(text.error));
        QCOMPARE(text.command->bytes, QByteArray::fromHex("7B22737461747573223A22BFAA227D3B"));
        QCOMPARE(CommandEncoder::describe(*text.command, "JSON"), QStringLiteral("{\"status\":\"开\"};"));

        properties = {{"commandMode", "文本"}, {FrameTemplates::SendId, "line"}, {"sendIntervalMs", 60}};
        QCOMPARE(CommandEncoder::periodicSendInterval(properties), 60);
        const auto line = CommandEncoder::encode(properties, QStringLiteral("开"), nullptr, templates);
        QVERIFY(line.command);
        QCOMPARE(line.command->bytes, QByteArray::fromHex("BFAA3B"));

        auto asciiTemplate = templates;
        asciiTemplate.insert("line", FrameTemplates::Entry{"ASCII", {"line", {{"encoding", "ascii"}, {"terminator", ";"}}}, {}}.toJson());
        const auto ascii = CommandEncoder::encode(properties, QStringLiteral("OK"), nullptr, asciiTemplate);
        QVERIFY(ascii.command);
        QCOMPARE(ascii.command->bytes, QByteArray("OK;"));
        QVERIFY(!CommandEncoder::encode(properties, QStringLiteral("开"), nullptr, asciiTemplate).command);
        properties.insert("commandMode", "JSON");
        QVERIFY(!CommandEncoder::encode(properties, QStringLiteral("开"), nullptr, asciiTemplate).command);

        properties = {{"commandMode", "CAN"}, {FrameTemplates::SendId, "hex"}};
        const auto can = ManualCommand::encode(properties, QStringLiteral("123##1010203040506070809"), templates);
        QVERIFY2(can.command, qPrintable(can.error));
        QCOMPARE(can.command->frame.data, QByteArray::fromHex("AA5509010203040506070809010D0000"));
    }

    void mappedTemplateFieldsKeepAbsoluteOffsetsAndValidateValues()
    {
        const QJsonObject settings{{"header", "AA55"},
            {"footer", "0D"}, {"lengthOffset", 4}, {"lengthSize", 2}, {"lengthEndian", "小端(LE)"},
            {"checksum", "异或"}, {"checksumStart", 2},
            {FrameTemplates::SendDefaults, QJsonObject{{"cmd", "1"}, {"rpm", "1000"}}},
            {FrameTemplates::SendRequired, QJsonArray{"cmd", "rpm"}},
            {"fields", QJsonArray{QJsonArray{"cmd", 0, 1, "uint8"}, QJsonArray{"len", 2, 2, "uint16"},
                                  QJsonArray{"rpm", 4, 2, "uint16", "小端(LE)"}, QJsonArray{"alias", 5, 1, "uint8"}}}};
        const QJsonObject library{{"speed", FrameTemplates::Entry{"Speed", {"hex", settings}, {}}.toJson()}};
        QJsonArray rows{QJsonObject{{"field", "rpm"}, {"inputId", "speedInput"}}};
        QJsonObject props{{"commandMode", "HEX"}, {FrameTemplates::SendId, "speed"},
                          {FrameTemplates::SendFieldsEnabled, true}, {FrameTemplates::SendBindings, rows}};
        CommandEncoder::BinaryFrameLayout preview;
        QString speed = QStringLiteral("1500");
        const auto input = [&speed](const QString &id) -> std::optional<CommandEncoder::InputValue> {
            return id == QLatin1String("speedInput") ? std::optional(CommandEncoder::InputValue{speed, id}) : std::nullopt;
        };
        const auto result = CommandEncoder::buttonFromProperties(props, input, &preview, library);
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(result.command->bytes, QByteArray::fromHex("AA5501000200DC05DA0D"));
        QCOMPARE(preview.fields.size(), 2);
        QCOMPARE(preview.fields.at(1).offset, 6);
        QCOMPARE(result.command->inputValues.at(1).value, speed);
        QCOMPARE(FrameTemplates::sendFields(library, props).size(), 3); // The computed length is read-only.
        const auto manual = CommandEncoder::frameFromFieldValues(props, {{"rpm", speed}}, library);
        QVERIFY2(manual.command, qPrintable(manual.error));
        QCOMPARE(manual.command->bytes, result.command->bytes);
        QVERIFY(CommandEncoder::frameFieldConfigurationProblem(props, library).isEmpty());
        auto secondSettings = settings;
        secondSettings.insert("header", "A55A");
        auto sequenceLibrary = library;
        sequenceLibrary.insert("speed2", FrameTemplates::Entry{"Speed 2", {"hex", secondSettings}, {}}.toJson());
        auto sequence = props;
        sequence.insert(FrameTemplates::SendSequence, QJsonArray{
            QJsonObject{{FrameTemplates::SendId, "speed"}, {FrameTemplates::SendBindings, rows}},
            QJsonObject{{FrameTemplates::SendId, "speed2"}, {FrameTemplates::SendBindings, rows}}});
        int reads = 0;
        const auto mixed = CommandEncoder::buttonFromProperties(sequence, [&](const QString &id) {
            ++reads;
            return input(id);
        }, nullptr, sequenceLibrary);
        QVERIFY2(mixed.command, qPrintable(mixed.error));
        QCOMPARE(reads, 1);
        QCOMPARE(mixed.command->frames.size(), 2);
        QCOMPARE(mixed.command->bytes, QByteArray::fromHex("AA5501000200DC05DA0DA55A01000200DC05DA0D"));
        const auto missingMixed = CommandEncoder::buttonFromProperties(sequence, {}, nullptr, sequenceLibrary);
        QVERIFY(!missingMixed.command);
        QVERIFY(missingMixed.error.contains(QStringLiteral("第 1 帧")));
        QCOMPARE(CommandEncoder::commandInputIds(sequence), QStringList{QStringLiteral("speedInput")});
        const auto defaults = CommandEncoder::frameFromTemplateDefaults(settings);
        QVERIFY2(defaults.command, qPrintable(defaults.error));
        QCOMPARE(defaults.command->bytes, QByteArray::fromHex("AA5501000200E803E80D"));
        auto localOverride = props;
        auto localRows = rows;
        localRows.append(QJsonObject{{"field", "cmd"}, {"value", "2"}});
        localOverride.insert(FrameTemplates::SendBindings, localRows);
        const auto overridden = CommandEncoder::buttonFromProperties(localOverride, input, nullptr, library);
        QVERIFY2(overridden.command, qPrintable(overridden.error));
        QCOMPARE(overridden.command->bytes, QByteArray::fromHex("AA5502000200DC05D90D"));
        auto invalid = settings;
        invalid.insert(FrameTemplates::SendDefaults, QJsonObject{{"cmd", "256"}});
        QVERIFY(!FrameTemplates::defaultValuesProblem({"hex", invalid}).isEmpty());
        invalid.insert(FrameTemplates::SendDefaults, QJsonObject{{"len", "8"}});
        QVERIFY(!FrameTemplates::defaultValuesProblem({"hex", invalid}).isEmpty());
        invalid = settings;
        invalid.insert(FrameTemplates::SendRequired, QJsonArray{"len"});
        QVERIFY(FrameTemplates::sendFieldRulesProblem({"hex", invalid}).contains(QStringLiteral("len")));
        const auto missingSource = CommandEncoder::buttonFromProperties(props, {}, nullptr, library);
        QVERIFY(!missingSource.command);
        QVERIFY(missingSource.error.contains(QStringLiteral("必填字段 rpm")));
        speed = QStringLiteral("  ");
        const auto emptyOverride = CommandEncoder::buttonFromProperties(props, input, nullptr, library);
        QVERIFY(!emptyOverride.command);
        QVERIFY(emptyOverride.error.contains(QStringLiteral("必填字段 rpm")));
        auto missingSettings = settings;
        missingSettings.insert(FrameTemplates::SendDefaults, QJsonObject{{"cmd", "1"}});
        auto missingLibrary = library;
        missingLibrary.insert("speed", FrameTemplates::Entry{"Speed", {"hex", missingSettings}, {}}.toJson());
        auto noOverrides = props;
        noOverrides.remove(FrameTemplates::SendBindings);
        QVERIFY(FrameTemplates::sendFieldRulesProblem({"hex", missingSettings}).isEmpty());
        QVERIFY(CommandEncoder::frameFromTemplateDefaults(missingSettings).command);
        QVERIFY(CommandEncoder::frameFieldConfigurationProblem(noOverrides, missingLibrary).contains(QStringLiteral("必填字段 rpm")));
        const QJsonObject raw{{"commandMode", "HEX"}, {FrameTemplates::SendId, "speed"}};
        const auto shortBody = CommandEncoder::encode(raw, QStringLiteral("01 00"), nullptr, library);
        QVERIFY(!shortBody.command);
        QVERIFY(shortBody.error.contains(QStringLiteral("必填字段 rpm")));
        const auto completeBody = CommandEncoder::encode(raw, QStringLiteral("01 00 DC 05"), nullptr, library);
        QVERIFY2(completeBody.command, qPrintable(completeBody.error));
        QCOMPARE(completeBody.command->bytes, result.command->bytes);
        speed = QStringLiteral("65536");
        QVERIFY(!CommandEncoder::buttonFromProperties(props, input, nullptr, library).command);
        rows.append(QJsonObject{{"field", "alias"}, {"value", "2"}});
        props.insert(FrameTemplates::SendBindings, rows);
        QVERIFY(!CommandEncoder::frameFieldConfigurationProblem(props, library).isEmpty());
        props.insert(FrameTemplates::SendValueField, QStringLiteral("rpm"));
        const auto direct = CommandEncoder::encode(props, QStringLiteral("1500"), nullptr, library);
        QVERIFY2(direct.command, qPrintable(direct.error));
        QCOMPARE(direct.command->bytes, result.command->bytes);
        const auto emptyDirect = CommandEncoder::encode(props, QString(), nullptr, library);
        QVERIFY(!emptyDirect.command);
        QVERIFY(emptyDirect.error.contains(QStringLiteral("必填字段 rpm")));
        QVERIFY(CommandEncoder::encode(props, QStringLiteral("0"), nullptr, library).command);
        QVERIFY(!CommandEncoder::encode(props, QStringLiteral("1500")).command);

        QJsonObject shared{{"header", "A55A"}, {"footer", ""}, {"fixedLength", 6},
            {"matchOffset", 2}, {"matchBytes", "10"}, {"checksum", "CRC8"}, {"checksumStart", 2},
            {"fields", QJsonArray{QJsonValue(QJsonArray{"rpm", 1, 2, "uint16", "小端(LE)"})}}};
        const QJsonObject bidirectional{{"speed", FrameTemplates::Entry{"Speed", {"hex", shared}, {}}.toJson()}};
        auto named = raw;
        named.insert(FrameTemplates::SendValueField, "rpm");
        const auto generated = CommandEncoder::encode(named, "2300", nullptr, bidirectional);
        QVERIFY2(generated.command, qPrintable(generated.error));
        QCOMPARE(generated.command->bytes, QByteArray::fromHex("A55A10FC0872"));
        const auto supplied = CommandEncoder::encode(raw, "00 FC 08", nullptr, bidirectional);
        QVERIFY(supplied.command);
        QCOMPARE(supplied.command->bytes, QByteArray::fromHex("A55A00FC08D0"));
        QVERIFY(!supplied.command->framingNotice.isEmpty());
    }

    void singleInputUsesTheConfiguredProtocolValue()
    {
        const auto read = [](const QString &id) -> std::optional<CommandEncoder::InputValue> {
            if (id != QLatin1String("actual"))
                return std::nullopt;
            return CommandEncoder::InputValue{QStringLiteral("4"), QStringLiteral("设定值")};
        };
        auto result = CommandEncoder::buttonFromProperties({{"commandMode", "Modbus"}, {"mbInputId", "actual"},
            {"mbAddress", 100}, {"mbValue", "1"}}, read);
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(CommandEncoder::rtuFrame(result.command->modbus).left(6), QByteArray::fromHex("010300640004"));
        QCOMPARE(CommandEncoder::inputValuesText(*result.command), QStringLiteral("设定值 = 4"));
        result = CommandEncoder::buttonFromProperties({{"commandMode", "S7"}, {"s7InputId", "actual"},
            {"commandTargetId", "plc"}, {"s7Command", QJsonObject{{"address", "DB1.DBW0"}, {"dataType", "INT"},
             {"value", "1"}}}}, read);
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(result.command->s7.bytes, QByteArray::fromHex("0004"));
        QVERIFY(!CommandEncoder::buttonFromProperties({{"commandMode", "Modbus"}, {"mbInputId", "missing"}}, read).command);
    }

    void textTemplateWithoutPlaceholderIsSentAsIs()
    {
        const CommandResult r = CommandEncoder::encode({{"commandTemplate", "PING"}, {"commandNewline", "无"}}, "x");
        QCOMPARE(r.command->bytes, QByteArray("PING"));
    }

    void defaultNewlineIsCrLf()
    {
        QCOMPARE(CommandEncoder::encode({}, "RUN").command->bytes, QByteArray("RUN\r\n"));
    }

    void hexStringWithHeaderAndTail()
    {
        const QJsonObject props{{"commandMode", "HEX"}, {"frameHeader", "AA 55"}, {"frameTail", "D"}};
        const CommandResult r = CommandEncoder::encode(props, "01 02");
        QCOMPARE(r.command->bytes, QByteArray::fromHex("AA5501020D"));
    }

    void hexInvalidIsAnError()
    {
        const CommandResult r = CommandEncoder::encode({{"commandMode", "HEX"}}, "zz");
        QVERIFY(!r.command);
        QVERIFY(!r.error.isEmpty());
    }

    void hexValueExpressionConvertsBeforeTemplatedPacking()
    {
        using namespace CommandEncoder;
        QJsonObject props{{"commandMode", "HEX"}, {"dataType", "uint16"}, {"commandTemplate", "01 {value} 02"},
                          {"frameHeader", "AA"}, {"frameTail", "55"}, {SendValueExpression, "round(value * 100)"}};
        BinaryFrameLayout layout;
        auto result = encode(props, "12.34", &layout);
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(result.command->bytes.toHex(), QByteArray("aa0104d20255"));
        QCOMPARE(layout.partSizes, QList<qsizetype>({1, 2, 1}));
        QCOMPARE(result.command->inputValues.first().value, QStringLiteral("12.34"));
        QCOMPARE(result.command->inputValues.first().convertedValue, QStringLiteral("1234"));
        QVERIFY(inputValuesText(*result.command).contains(QStringLiteral("12.34 → 1234")));

        props.insert("byteOrder", "小端(LE)");
        result = encode(props, "12.34");
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(result.command->bytes.toHex(), QByteArray("aa01d2040255"));

        props.insert("dataType", "float32");
        props.insert(SendValueExpression, "(value - 2) / 2");
        result = encode(props, "5");
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(result.command->bytes.toHex(), QByteArray("aa010000c03f0255"));
    }

    void hexValueExpressionRejectsErrorsAndLeavesRawHexIntact()
    {
        using namespace CommandEncoder;
        QJsonObject props{{"commandMode", "HEX"}, {"dataType", "uint16"}};
        for (const auto *expression : {"value / 0", "value +", "value / 2", "value * 65536",
                                       "value * 1e308", "value > 0", "value if True else T['point']"}) {
            props.insert(SendValueExpression, expression);
            const auto result = encode(props, "3");
            QVERIFY2(!result.command && !result.error.isEmpty(), expression);
        }
        props.insert(SendValueExpression, 1);
        QVERIFY(!encode(props, "3").command);
        props.insert(SendValueExpression, "1");
        QVERIFY(!encode(props, "inf").command);
        QVERIFY(!encode(props, "invalid").command);

        props.insert(SendValueExpression, "value / 0");
        props.insert("commandTemplate", "A0");
        auto literal = encode(props, "3");
        QVERIFY2(literal.command, qPrintable(literal.error));
        QCOMPARE(literal.command->bytes.toHex(), QByteArray("a0"));
        props.insert("dataType", "HEX字符串");
        props.insert("commandTemplate", "A0 {value}");
        auto raw = encode(props, "A1 A2");
        QVERIFY2(raw.command, qPrintable(raw.error));
        QCOMPARE(raw.command->bytes.toHex(), QByteArray("a0a1a2"));
        QVERIFY(raw.command->inputValues.isEmpty());

        props.insert("commandMode", "文本");
        auto text = encode(props, "12.34");
        QVERIFY2(text.command, qPrintable(text.error));
        QCOMPARE(text.command->bytes, QByteArray("A0 12.34\r\n"));
    }

    void hexButtonTemplateConvertsOnlyNumericInputs()
    {
        using namespace CommandEncoder;
        const QJsonObject numeric{{"inputId", "setpoint"}, {"variable", "speed"}, {"dataType", "uint16"},
                                  {ValueExpression, "round(value * 100)"}};
        QJsonObject flags{{"inputId", "flags"}, {"variable", "flags"}, {"dataType", "HEX字符串"},
                          {ValueExpression, "value / 0"}};
        QJsonObject props{{"commandMode", "HEX"}, {"commandTemplate", "A5 {speed} {flags} {speed}"},
                          {"commandInputs", QJsonArray{numeric, flags}}};
        const auto read = [](const QString &id) -> std::optional<InputValue> {
            return InputValue{id == u"setpoint" ? QStringLiteral("12.34") : QStringLiteral("12"), id};
        };
        const auto command = buttonFromProperties(props, read);
        QVERIFY2(command.command, qPrintable(command.error));
        QCOMPARE(command.command->bytes.toHex(), QByteArray("a504d21204d2"));
        QCOMPARE(command.command->inputValues.first().convertedValue, QStringLiteral("1234"));
        QVERIFY(command.command->inputValues.at(1).convertedValue.isEmpty());

        flags.insert("dataType", "uint8");
        props.insert("commandInputs", QJsonArray{numeric, flags});
        const auto invalid = buttonFromProperties(props, read);
        QVERIFY(!invalid.command);
        QVERIFY(invalid.error.contains(QStringLiteral("flags")));
    }

    void hexNamedFieldConversionAndSequenceValidation()
    {
        using namespace CommandEncoder;
        const QJsonObject settings{{"header", "AABB"}, {"footer", "CC"}, {"fixedLength", 6},
            {FrameTemplates::SendDefaults, QJsonObject{{"flags", "01"}}},
            {FrameTemplates::SendRequired, QJsonArray{"speed"}},
            {"fields", QJsonArray{QJsonArray{"speed", 0, 2, "uint16", "小端(LE)"},
                                  QJsonArray{"flags", 2, 1, "HEX"}}}};
        const QJsonObject library{{"speed", FrameTemplates::Entry{"Speed", {"hex", settings}, {}}.toJson()}};
        const QJsonObject direct{{"commandMode", "HEX"}, {FrameTemplates::SendId, "speed"},
                                 {FrameTemplates::SendValueField, "speed"}, {SendValueExpression, "round(value * 100)"}};
        const auto lineEdit = encode(direct, "12.34", nullptr, library);
        QVERIFY2(lineEdit.command, qPrintable(lineEdit.error));
        QCOMPARE(lineEdit.command->bytes.toHex(), QByteArray("aabbd20401cc"));
        QCOMPARE(lineEdit.command->inputValues.last().convertedValue, QStringLiteral("1234"));

        QJsonObject mapping{{"field", "speed"}, {"inputId", "rpm"}, {ValueExpression, "round(value * 100)"}};
        const QJsonArray valid{mapping, QJsonObject{{"field", "flags"}, {"value", "01"}, {ValueExpression, "value / 0"}}};
        QJsonObject button{{"commandMode", "HEX"}, {FrameTemplates::SendId, "speed"},
                           {FrameTemplates::SendFieldsEnabled, true}, {FrameTemplates::SendBindings, valid}};
        const auto read = [](const QString &id) -> std::optional<InputValue> {
            return InputValue{QStringLiteral("12.34"), id};
        };
        const auto mapped = buttonFromProperties(button, read, nullptr, library);
        QVERIFY2(mapped.command, qPrintable(mapped.error));
        QCOMPARE(mapped.command->bytes, lineEdit.command->bytes);
        QVERIFY(frameFieldConfigurationProblem(button, library).isEmpty());

        const QJsonObject firstFrame{{FrameTemplates::SendId, "speed"}, {FrameTemplates::SendBindings, valid}};
        mapping.insert(ValueExpression, "value * 0 + 2");
        QJsonObject secondFrame{{FrameTemplates::SendId, "speed"}, {FrameTemplates::SendBindings, QJsonArray{mapping}}};
        button.insert(FrameTemplates::SendSequence, QJsonArray{firstFrame, secondFrame});
        const auto sequence = buttonFromProperties(button, read, nullptr, library);
        QVERIFY2(sequence.command, qPrintable(sequence.error));
        QCOMPARE(sequence.command->frames.size(), 2);
        QCOMPARE(sequence.command->bytes.toHex(), QByteArray("aabbd20401ccaabb020001cc"));

        mapping.insert(ValueExpression, "value / 0");
        secondFrame.insert(FrameTemplates::SendBindings, QJsonArray{mapping});
        button.insert(FrameTemplates::SendSequence, QJsonArray{firstFrame, secondFrame});
        const auto failed = buttonFromProperties(button, read, nullptr, library);
        QVERIFY(!failed.command);
        QVERIFY(failed.error.contains(QStringLiteral("第 2 帧")) && failed.error.contains(QStringLiteral("speed")));

        mapping.insert(ValueExpression, "value *");
        secondFrame.insert(FrameTemplates::SendBindings, QJsonArray{mapping});
        button.insert(FrameTemplates::SendSequence, QJsonArray{firstFrame, secondFrame});
        QVERIFY(!frameFieldConfigurationProblem(button, library).isEmpty());
    }

    void hexPackedNumbers()
    {
        QJsonObject props{{"commandMode", "HEX"}, {"dataType", "int16"}, {"commandTemplate", "01{value}"}};
        QCOMPARE(CommandEncoder::encode(props, "-2").command->bytes, QByteArray::fromHex("01FFFE"));
        props["byteOrder"] = "小端(LE)";
        QCOMPARE(CommandEncoder::encode(props, "-2").command->bytes, QByteArray::fromHex("01FEFF"));
        props["dataType"] = "uint8";
        QVERIFY(!CommandEncoder::encode(props, "256").command);
        props["dataType"] = "float32";
        props["byteOrder"] = "大端(BE)";
        QCOMPARE(CommandEncoder::encode(props, "10").command->bytes, QByteArray::fromHex("0141200000"));
    }

    void modbusInverseScaling()
    {
        using namespace CommandEncoder;
        QString error;
        const auto words = [&](const QString &value, const QString &type, double scale, double offset) {
            return modbusRegisters(value, type, {}, &error, scale, offset);
        };
        QCOMPARE(*words("25.3", "uint16", 0.1, -40), QList<quint16>{653});
        QCOMPARE(*words("-2.5", "int16", 2, 0.5), QList<quint16>{0xfffe}); // -1.5 rounds away from zero
        QCOMPARE(*words("12.5", "uint16", -2, 17.5), QList<quint16>{3});
        QCOMPARE(*words("1", "float32", 2, 0), (QList<quint16>{0x3f00, 0}));
        QCOMPARE(*words("1", "float64", 2, 0), (QList<quint16>{0x3fe0, 0, 0, 0}));
        QCOMPARE(*words("-18446744073709551616", "int64", 2, 0), (QList<quint16>{0x8000, 0, 0, 0}));
        QCOMPARE(*words("18446744073709551616", "uint64", 2, 0), (QList<quint16>{0x8000, 0, 0, 0}));
        const QList<QPair<QString, QString>> outside{{"uint16", "-2"}, {"uint16", "131071"},
            {"int16", "-65538"}, {"int32", "4294967296"}, {"uint32", "8589934592"},
            {"int64", "18446744073709551616"}, {"uint64", "36893488147419103232"}, {"float32", "1e50"}};
        for (const auto &[type, value] : outside) {
            error.clear();
            QVERIFY(!words(value, type, 2, 0));
            QVERIFY(error.contains(type));
        }
        QVERIFY(!words("25.3junk", "uint16", 0.1, -40));
        QVERIFY(!words("25.3", "uint16", 0, -40));
        const QJsonObject props{{"commandMode", "Modbus"}, {"mbFunc", "16 写多个寄存器"}, {"mbScale", 0.1},
            {"mbOffset", -40}, {"commandInputs", QJsonArray{QJsonObject{{"inputId", "a"}, {"dataType", "uint16"}},
                                                          QJsonObject{{"inputId", "b"}, {"dataType", "uint16"}}}}};
        const auto result = buttonFromProperties(props, [](const QString &id) -> std::optional<InputValue> {
            return InputValue{id == u"a" ? QStringLiteral("25.3") : QStringLiteral("20"), id};
        });
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(result.command->modbus.registers, (QList<quint16>{653, 20}));
    }

    void modbusFromWidget()
    {
        const QJsonObject props{{"commandMode", "Modbus"}, {"mbSlave", 2}, {"mbFunc", "06 写单寄存器"},
                                {"mbAddress", 16}};
        const CommandResult r = CommandEncoder::encode(props, "300");
        QVERIFY(r.command);
        QCOMPARE(r.command->kind, EncodedCommand::Kind::Modbus);
        QCOMPARE(CommandEncoder::rtuFrame(r.command->modbus).left(6), QByteArray::fromHex("02060010012C"));
        QVERIFY(!CommandEncoder::encode(props, "70000").command);
        QVERIFY(!CommandEncoder::encode(props, "1.5").command);
    }

    void modbusReadsCheckQuantity()
    {
        QVERIFY(CommandEncoder::modbusRequest(1, 3, 0, 125));
        QVERIFY(!CommandEncoder::modbusRequest(1, 3, 0, 126));
        QVERIFY(!CommandEncoder::modbusRequest(0, 3, 0, 1));
        QVERIFY(!CommandEncoder::modbusRequest(1, 3, 65535, 2));
        QVERIFY(CommandEncoder::modbusRequest(1, 5, 0, 0xFF00));
        QVERIFY(!CommandEncoder::modbusRequest(1, 5, 0, 2));
        const auto coil = CommandEncoder::encode({{"commandMode", "Modbus"}, {"mbFunc", "05 写单线圈"}}, "1");
        QVERIFY(coil.command);
        QCOMPARE(coil.command->modbus.value, 0xFF00);
    }

    void modbusRegisterBitCommands()
    {
        // ToggleSwitch in HoldingRegisterBit mode writes only the selected bit; switching back to whole register ignores mbBit.
        const QJsonObject swBit{{"commandMode", "Modbus"}, {"mbSlave", 2}, {"mbArea", "保持寄存器位"},
                                {"mbAddress", 10}, {"mbBit", 3}};
        const auto on = CommandEncoder::switchFromProperties(swBit, true);
        const auto off = CommandEncoder::switchFromProperties(swBit, false);
        QVERIFY(on.command && off.command);
        QVERIFY(on.command->modbus.writesBit());
        QVERIFY(off.command->modbus.writesBit());
        QCOMPARE(on.command->modbus.slave, 2);
        QCOMPARE(on.command->modbus.func, 0x06);
        QCOMPARE(on.command->modbus.address, 10);
        QCOMPARE(on.command->modbus.bit, 3);
        QCOMPARE(on.command->modbus.bitAction, ModbusBitAction::Set);
        QCOMPARE(off.command->modbus.bitAction, ModbusBitAction::Clear);
        QCOMPARE(on.command->modbus.withBit(0x00F0), quint16(0x00F8));
        QCOMPARE(off.command->modbus.withBit(0x00F8), quint16(0x00F0));
        QCOMPARE(CommandEncoder::modbusValueText(on.command->modbus), QStringLiteral("位 3 = 1"));
        QCOMPARE(CommandEncoder::modbusValueText(off.command->modbus), QStringLiteral("位 3 = 0"));
        QVERIFY(CommandEncoder::describe(*on.command, QStringLiteral("Modbus")).contains(QStringLiteral("03")));

        QJsonObject swWhole = swBit;
        swWhole.insert(QStringLiteral("mbArea"), QStringLiteral("保持寄存器"));
        const auto wholeOn = CommandEncoder::switchFromProperties(swWhole, true);
        QVERIFY(wholeOn.command);
        QVERIFY(!wholeOn.command->modbus.writesBit());
        QCOMPARE(wholeOn.command->modbus.value, 1);

        // PushButton FC06 with mbBit supports 置位 / 复位 / 取反 and takes no input.
        const QJsonObject btnToggle{{"commandMode", "Modbus"}, {"mbSlave", 1}, {"mbFunc", "06 写单寄存器"},
                                    {"mbAddress", 20}, {"mbBit", 5}, {"mbBitAction", "取反"}, {"mbInputId", "spin1"}};
        QVERIFY(CommandEncoder::commandInputs(btnToggle).isEmpty());
        const auto toggled = CommandEncoder::buttonFromProperties(btnToggle);
        QVERIFY(toggled.command);
        QVERIFY(toggled.command->modbus.writesBit());
        QCOMPARE(toggled.command->modbus.bit, 5);
        QCOMPARE(toggled.command->modbus.bitAction, ModbusBitAction::Toggle);
        QCOMPARE(toggled.command->modbus.withBit(0x0000), quint16(0x0020));
        QCOMPARE(toggled.command->modbus.withBit(0x0021), quint16(0x0001));
        QCOMPARE(CommandEncoder::modbusValueText(toggled.command->modbus), QStringLiteral("位 5 取反"));

        // Direct encode with mbBit accepts 0 or 1 and rejects other numbers.
        const QJsonObject direct{{"commandMode", "Modbus"}, {"mbSlave", 1}, {"mbFunc", "06 写单寄存器"},
                                 {"mbAddress", 10}, {"mbBit", 1}};
        QCOMPARE(CommandEncoder::encode(direct, QStringLiteral("1")).command->modbus.bitAction, ModbusBitAction::Set);
        QCOMPARE(CommandEncoder::encode(direct, QStringLiteral("0")).command->modbus.bitAction, ModbusBitAction::Clear);
        QVERIFY(!CommandEncoder::encode(direct, QStringLiteral("2")).command);
    }

    void selectionMovesLabelWithCommand()
    {
        const auto options = CommandEncoder::selectionOptions({QJsonObject{{"label", "Run"}, {"value", "1"}},
            QJsonObject{{"label", "Stop"}, {"value", "0"}}, QJsonObject{{"label", "Clear"}}});
        QCOMPARE(options.at(1).label, QStringLiteral("Stop"));
        QCOMPARE(CommandEncoder::selectionFromProperties({}, options.at(1)).command->bytes, QByteArray("0\r\n"));
        QCOMPARE(CommandEncoder::selectionFromProperties({}, options.at(2)).command->bytes, QByteArray("Clear\r\n"));
    }

    // tests/data/json_command_vectors.json: JSON-mode commands shared with PyQt UI Designer, the exact text
    // each sends or the template error.
    void jsonGoldenVectors()
    {
        QFile file(QStringLiteral(FHMI_TEST_DATA_DIR "/json_command_vectors.json"));
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.errorString()));
        const QJsonArray cases = QJsonDocument::fromJson(file.readAll()).object().value("cases").toArray();
        QVERIFY(!cases.isEmpty());
        for (const QJsonValue &item : cases) {
            const QJsonObject c = item.toObject();
            const QByteArray name = c.value("name").toString().toUtf8();
            const CommandResult r = CommandEncoder::encode(c.value("props").toObject(), c.value("value").toString());
            if (c.contains("error")) {
                QVERIFY2(!r.command, name.constData());
                QCOMPARE(r.error, c.value("error").toString());
            } else {
                QVERIFY2(r.command, qPrintable(QString::fromUtf8(name) + QStringLiteral(": ") + r.error));
                QCOMPARE(r.command->bytes, c.value("out").toString().toUtf8());
            }
        }
    }

    void transactionsWrap()
    {
        const int first = CommandEncoder::nextTransaction();
        QCOMPARE(CommandEncoder::nextTransaction(), (first + 1) & 0xFFFF);
    }
};

QTEST_APPLESS_MAIN(TestCommandEncoder)
#include "tst_command_encoder.moc"
