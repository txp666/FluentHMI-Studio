#include "core/binding.h"
#include "core/expression.h"
#include "core/value_text.h"

#include <QtTest/QtTest>

#include <limits>

using namespace fhmi;

namespace {

QJsonObject widget(const QString &type, const QJsonObject &binding, const QJsonObject &props = {})
{
    return QJsonObject{{"id", "w1"}, {"type", type}, {"properties", props}, {"binding", binding}};
}

} // namespace

class TestBinding : public QObject
{
    Q_OBJECT

  private slots:
    void projectLogicDoesNotMaskKnownFaultsWithMissingInputs()
    {
        const auto resolve = [](const QString &name) -> QVariant {
            if (name == QLatin1String("fault")) return 1;
            if (name == QLatin1String("ok")) return 0;
            return {};
        };
        for (const QString &condition : {QStringLiteral("T['missing'] or T['fault']"),
                                         QStringLiteral("T['fault'] or T['missing']"),
                                         QStringLiteral("T['missing'] > 80 or T['fault']"),
                                         QStringLiteral("not T['missing'] or T['fault']")})
            QCOMPARE(Expression::evaluate(condition, {}, resolve), QVariant(true));
        for (const QString &condition : {QStringLiteral("T['missing'] and T['ok']"),
                                         QStringLiteral("T['ok'] and T['missing']")})
            QCOMPARE(Expression::evaluate(condition, {}, resolve), QVariant(false));
        for (const QString &condition : {QStringLiteral("T['missing'] or T['ok']"),
                                         QStringLiteral("T['ok'] or T['missing']"),
                                         QStringLiteral("T['missing'] and T['fault']"),
                                         QStringLiteral("T['missing'] + T['fault']"),
                                         QStringLiteral("1 / 0 or T['fault']")})
            QVERIFY(!Expression::evaluate(condition, {}, resolve).isValid());
    }

    void chartSamplesRequireFiniteSources()
    {
        BindingEntry entry;
        const QList<QVariant> invalid{QVariant(),
                                      QString(),
                                      QStringLiteral("bad"),
                                      QStringLiteral("nan"),
                                      QStringLiteral("inf"),
                                      std::numeric_limits<double>::infinity(),
                                      std::numeric_limits<double>::quiet_NaN()};
        for (const QString &expression : {QString(), QStringLiteral("42"), QStringLiteral("value * 2")}) {
            entry.expression = expression;
            for (const auto &raw : invalid) {
                QVERIFY(!entry.chartSample(raw));
            }
        }
        for (const QString &expression : {QString(), QStringLiteral(" ")}) {
            entry.expression = expression;
            QCOMPARE(entry.chartSample(QStringLiteral("12.5")), std::optional<double>(12.5));
        }
        // Broken conversion expressions must not silently plot raw unscaled readings.
        for (const QString &expression : {QStringLiteral("value / 0"), QStringLiteral("unknown(value)"),
                                          QStringLiteral("'bad'"), QStringLiteral("1e308 * 1e308")}) {
            entry.expression = expression;
            QVERIFY(!entry.chartSample(QStringLiteral("12.5")));
        }
        entry.expression = "value * 2 + 1";
        QCOMPARE(entry.chartSample(QStringLiteral("12.5")), std::optional<double>(26.0));
        entry.expression = "42";
        QCOMPARE(entry.chartSample(12.5), std::optional<double>(42.0));
    }

    void canPrefixDisambiguatesDidsOnTheSameId()
    {
        QJsonObject props{{"parseMode", ParseMode::CanSignal}, {"canId", "7E8"}, {"canStartBit", 24},
                          {"canPrefix", "62 F1 90"}, {"canBitLength", 136}, {"canValueType", "ASCII"}};
        const auto vin = BindingEntry::fromWidget(widget("Label", props));
        QVERIFY(vin);
        QCOMPARE(vin->canPrefix, QByteArray::fromHex("62F190"));
        const QJsonObject chart{{"_curve_0_parseMode", ParseMode::CanSignal}, {"_curve_0_canId", "7E8"},
                                {"_curve_0_canPrefix", "620100"}, {"_curve_0_canStartBit", 24},
                                {"_curve_0_canBitLength", 16}};
        const auto voltage = BindingEntry::fromWidget(widget("RealtimeChart", chartCurveBinding(chart, 0)));
        QVERIFY(voltage);
        CanFrame response;
        response.id = 0x7E8;
        response.tpPackets = 3;
        response.isoTp = true;
        response.data = QByteArray::fromHex("62F190") + "LSVAA4187N2123456";
        QCOMPARE(vin->extractFromCan(response).toString(), QStringLiteral("LSVAA4187N2123456"));
        QVERIFY(!voltage->extractFromCan(response).isValid());
        response.tpPackets = 1;
        response.data = QByteArray::fromHex("6201003412");
        QCOMPARE(voltage->extractFromCan(response).toInt(), 0x1234);
        QVERIFY(!vin->extractFromCan(response).isValid());
        response.tpPackets = 0;
        QVERIFY(!voltage->extractFromCan(response).isValid()); // ISO-TP wire frames aren't binding samples.

        for (const auto &invalid : {QStringLiteral("62 G1"), QStringLiteral("620"), QString(34, u'A')}) {
            props.insert("canPrefix", invalid);
            const auto problem = canSignalProblem(props);
            QVERIFY(problem.contains("HEX") && problem.contains("16"));
            QVERIFY(!BindingEntry::fromWidget(widget("Label", props)));
        }
        props.insert("canPrefix", "");
        props.insert("canId", "18DAF1F4");
        const auto extended = BindingEntry::fromWidget(widget("Label", props));
        QVERIFY(extended);
        response.extended = true;
        response.tpPackets = 3;
        response.id = 0x18DAF1F4;
        QVERIFY(extended->matchesCanId(response));
        response.id = 0x1CDAF1F4;
        QVERIFY(!extended->matchesCanId(response)); // ISO-TP bit bindings match the full ID.
        response.isoTp = false;
        QVERIFY(extended->matchesCanId(response)); // Preserve J1939 transport matching.
    }

    void chartCurveExpressions()
    {
        QJsonObject props{{"_curve_0_key", "temperature"},
                          {"_curve_0_expression", "value * 2 + 1"},
                          {"_curve_1_key", "temperature"},
                          {"_curve_1_expression", "value - 3"}};
        const auto entryFor = [&](int curve) {
            return BindingEntry::fromWidget(widget("RealtimeChart", chartCurveBinding(props, curve)));
        };
        auto entry = entryFor(0);
        QVERIFY(entry);
        QCOMPARE(entry->evaluate(entry->extractFromParsed({{"temperature", 10LL}})).toDouble(), 21.0);
        QCOMPARE(entryFor(1)->evaluate(10).toDouble(), 7.0);
        props.remove("_curve_0_expression");
        QCOMPARE(entryFor(0)->evaluate(10).toInt(), 10);
        for (const QString &expression :
             {QString(), QStringLiteral(" "), QStringLiteral("value / 0"), QStringLiteral("unknown(value)")}) {
            props.insert("_curve_0_expression", expression);
            QCOMPARE(entryFor(0)->evaluate(10).toInt(), 10);
        }
        props.insert("_curve_0_expression", "value * 2 + 1");
        props.insert("_curve_0_parseMode", ParseMode::JsonPath);
        props.insert("_curve_0_jsonPath", "temperature");
        entry = entryFor(0);
        QVERIFY(entry);
        QCOMPARE(entry->evaluate(entry->extractFromParsed({{"temperature", 10LL}})).toDouble(), 21.0);
        props.insert("_curve_0_parseMode", ParseMode::Modbus);
        entry = entryFor(0);
        QVERIFY(entry);
        QCOMPARE(entry->evaluate(entry->extractFromParsed({{"hr0", 10LL}})).toDouble(), 21.0);
        props.insert("_curve_0_parseMode", ParseMode::HexBytes);
        props.insert("_curve_0_dataType", "uint16");
        entry = entryFor(0);
        QVERIFY(entry);
        const auto values = entry->extractAllFromRaw(QByteArray::fromHex("000a"));
        QCOMPARE(values.size(), 1);
        QCOMPARE(entry->evaluate(values.first()).toDouble(), 21.0);
        props.insert("_curve_0_parseMode", ParseMode::CanSignal);
        props.insert("_curve_0_canId", "0x123");
        props.insert("_curve_0_canFactor", 2);
        props.insert("_curve_0_canOffset", 3);
        entry = entryFor(0);
        QVERIFY(entry);
        CanFrame frame;
        frame.id = 0x123;
        frame.data = QByteArray::fromHex("0a");
        QCOMPARE(entry->evaluate(entry->extractFromCan(frame)).toDouble(), 47.0);
    }

    // A binding reads its register table by address, holding registers when it names none. The keys that
    // count within a response (reg0, coil0) name nothing a binding reads, and 响应内序号 is no table.
    void modbusAreasReadByRegisterAddress()
    {
        const Message registers{{"slave", 1LL}, {"fc", 3LL}, {"reg0", 0x41CALL}, {"reg1", 0x6666LL},
                                {"start", 100LL}, {"hr100", 0x41CALL}, {"hr101", 0x6666LL}};
        const Message coils{{"slave", 1LL}, {"fc", 1LL}, {"coil0", 1LL}, {"start", 9LL}, {"co9", 1LL}};
        const auto read = [&](const QJsonObject &binding) {
            const auto entry = BindingEntry::fromWidget(widget("Label", binding));
            QVariantList out;
            for (const Message &message : {registers, coils}) {
                const QVariant value = entry->extractFromParsed(message);
                if (value.isValid()) {
                    out.append(value);
                }
            }
            return out;
        };
        const QJsonObject modbus{{"parseMode", "Modbus"}};
        const auto with = [&modbus](const QJsonObject &extra) {
            QJsonObject out = modbus;
            for (auto it = extra.begin(); it != extra.end(); ++it) {
                out.insert(it.key(), it.value());
            }
            return out;
        };
        QVERIFY(read(with({{"mbRegIndex", 1}})).isEmpty());
        QCOMPARE(read(with({{"mbRegIndex", 101}})), (QVariantList{0x6666LL}));
        QVERIFY(read(with({{"mbArea", "响应内序号"}, {"mbRegIndex", 1}})).isEmpty());
        QCOMPARE(read(with({{"mbArea", "保持寄存器"}, {"mbRegIndex", 100}, {"mbDataType", "float32"}})).value(0).toFloat(),
                 25.3f);
        QCOMPARE(read(with({{"mbArea", "保持寄存器"}, {"mbRegIndex", 101}})), (QVariantList{0x6666LL}));
        QVERIFY(read(with({{"mbArea", "保持寄存器"}, {"mbRegIndex", 101}, {"mbDataType", "float32"}})).isEmpty());
        QVERIFY(read(with({{"mbArea", "保持寄存器"}, {"mbRegIndex", 1}})).isEmpty());
        QVERIFY(read(with({{"mbArea", "输入寄存器"}, {"mbRegIndex", 100}})).isEmpty());
        QCOMPARE(read(with({{"mbArea", "线圈"}, {"mbRegIndex", 9}})), (QVariantList{1LL}));
        QVERIFY(read(with({{"mbArea", "保持寄存器"}, {"mbRegIndex", 100}, {"mbSlaveFilter", 2}})).isEmpty());

        // Reading individual bits (0–15) from holding and input registers; mbBit overrides wide data types,
        // and coils/discrete inputs ignore mbBit.
        const auto bitEntry = BindingEntry::fromWidget(
            widget("LEDIndicator", {{"parseMode", "Modbus"}, {"mbArea", "保持寄存器"},
                                    {"mbRegIndex", 10}, {"mbBit", 3}, {"mbDataType", "float32"}}));
        QVERIFY(bitEntry);
        QCOMPARE(bitEntry->extractFromParsed(Message{{"slave", 1LL}, {"fc", 3LL}, {"hr10", 0x0008LL}}), QVariant(1LL));
        QCOMPARE(bitEntry->extractFromParsed(Message{{"slave", 1LL}, {"fc", 3LL}, {"hr10", 0xFFF7LL}}), QVariant(0LL));
        const auto irBit = BindingEntry::fromWidget(
            widget("LEDIndicator", {{"parseMode", "Modbus"}, {"mbArea", "输入寄存器"}, {"mbRegIndex", 2}, {"mbBit", 15}}));
        QVERIFY(irBit);
        QCOMPARE(irBit->extractFromParsed(Message{{"slave", 1LL}, {"fc", 4LL}, {"ir2", 0x8000LL}}), QVariant(1LL));
        QCOMPARE(irBit->extractFromParsed(Message{{"slave", 1LL}, {"fc", 4LL}, {"ir2", 0x7FFFLL}}), QVariant(0LL));
        const auto wholeReg = BindingEntry::fromWidget(
            widget("NumericDisplay", {{"parseMode", "Modbus"}, {"mbArea", "保持寄存器"}, {"mbRegIndex", 10}, {"mbBit", -1}}));
        QVERIFY(wholeReg);
        QCOMPARE(wholeReg->extractFromParsed(Message{{"slave", 1LL}, {"fc", 3LL}, {"hr10", 0x0008LL}}), QVariant(8LL));
        const auto coilWithBit = BindingEntry::fromWidget(
            widget("LEDIndicator", {{"parseMode", "Modbus"}, {"mbArea", "线圈"}, {"mbRegIndex", 9}, {"mbBit", 3}}));
        QVERIFY(coilWithBit);
        QCOMPARE(coilWithBit->extractFromParsed(Message{{"slave", 1LL}, {"fc", 1LL}, {"co9", 1LL}}), QVariant(1LL));
    }

    void unconfiguredBindingIsSkipped()
    {
        QVERIFY(!BindingEntry::fromWidget(widget("Label", {{"parseMode", "键值匹配"}, {"key", ""}})));
        QVERIFY(!BindingEntry::fromWidget(QJsonObject{{"id", "w"}, {"type", "Label"}}));
        QVERIFY(BindingEntry::fromWidget(widget("Label", {{"parseMode", "HEX字节提取"}})));
    }

    void bindPropertyFollowsWidgetType()
    {
        QCOMPARE(BindingEntry::fromWidget(widget("LEDIndicator", {{"key", "run"}}))->propName, QStringLiteral("on"));
        QCOMPARE(BindingEntry::fromWidget(widget("ToggleSwitch", {{"key", "k"}}))->propName,
                 QStringLiteral("checked"));
        QCOMPARE(BindingEntry::fromWidget(widget("NumericDisplay", {{"key", "k"}}))->propName,
                 QStringLiteral("value"));
    }

    void keyAndJsonPath()
    {
        auto key = BindingEntry::fromWidget(widget("Label", {{"key", "temp"}}));
        Message msg{{"temp", 21.5}};
        QCOMPARE(key->extractFromParsed(msg).toDouble(), 21.5);

        auto path = BindingEntry::fromWidget(widget("Label", {{"parseMode", "JSON路径"}, {"jsonPath", "a.list.-1.v"}}));
        QVariantMap inner{{"v", 7}};
        Message nested{{"a", QVariantMap{{"list", QVariantList{1, inner}}}}};
        QCOMPARE(path->extractFromParsed(nested).toInt(), 7);
        QVERIFY(!path->extractFromParsed(Message{{"a", 1}}).isValid());

        const Message dotted{{"motor.speed", 12}, {"motor", QVariantMap{{"speed", 5}}}};
        const auto dottedPath = BindingEntry::fromWidget(widget("Label", {{"parseMode", "JSON路径"}, {"jsonPath", "motor.speed"}}));
        QCOMPARE(dottedPath->extractFromParsed(dotted).toInt(), 5);
        QVector<int> keys, paths;
        for (const auto &field : textFieldValues(dotted)) {
            if (field.path != u"motor.speed")
                continue;
            if (field.nested)
                paths.append(field.value.toInt());
            else
                keys.append(field.value.toInt());
            QCOMPARE(field.supportsJsonPath(), field.nested);
        }
        QCOMPARE(keys, QVector<int>{12});
        QCOMPARE(paths, QVector<int>{5});
    }

    void modbusRegisters()
    {
        auto e = BindingEntry::fromWidget(widget(
            "NumericDisplay", {{"parseMode", "Modbus"}, {"mbRegIndex", 0}, {"mbDataType", "float32"}}));
        // 0x41200000 = 10.0, big-endian word order
        Message msg{{"slave", 1}, {"fc", 3}, {"hr0", 0x4120}, {"hr1", 0x0000}};
        QCOMPARE(e->extractFromParsed(msg).toDouble(), 10.0);

        e->mbRegOrder = QStringLiteral("小端(CD AB)");
        Message swapped{{"slave", 1}, {"fc", 3}, {"hr0", 0x0000}, {"hr1", 0x4120}};
        QCOMPARE(e->extractFromParsed(swapped).toDouble(), 10.0);

        e->mbDataType = QStringLiteral("int16");
        QCOMPARE(e->extractFromParsed(Message{{"fc", 3}, {"hr0", 0xFFFF}}).toLongLong(), -1);

        e->mbSlaveFilter = 2;
        QVERIFY(!e->extractFromParsed(Message{{"slave", 1}, {"fc", 3}, {"hr0", 1}}).isValid());
    }

    void modbusPhysicalValuesPrecedeExpressions()
    {
        for (const auto &area : {ModbusArea::HoldingRegisters, QStringLiteral("输入寄存器")}) {
            auto entry = BindingEntry::fromWidget(widget("NumericDisplay", {{"parseMode", "Modbus"}, {"mbArea", area},
                {"mbScale", 0.1}, {"mbOffset", -40}, {"expression", "value * 2"}, {"mbAccess", "RW"},
                {"mbMapKey", "temp"}, {"mbWriteFunc", 16}}));
            QVERIFY(entry);
            QCOMPARE(entry->mbAccess, QStringLiteral("RW"));
            QCOMPARE(entry->mbWriteFunc, 16);
            QCOMPARE(entry->mbMapKey, QStringLiteral("temp"));
            Message sample{{ModbusArea::prefix(area) + u'0', 653}};
            const auto value = entry->extractFromParsed(sample);
            QCOMPARE(value.typeId(), QMetaType::Double);
            QCOMPARE(value.toDouble(), 25.3);
            QCOMPARE(entry->evaluate(value).toDouble(), 50.6);
            entry->mbBit = 1;
            QCOMPARE(entry->extractFromParsed(sample), QVariant(0LL));
            entry->mbBit = -1; entry->mbArea = QStringLiteral("线圈");
            QCOMPARE(entry->extractFromParsed({{"co0", true}}), QVariant(true));
        }
    }

    void modbusExtendedRegisterOrders()
    {
        auto entry = BindingEntry::fromWidget(widget("NumericDisplay",
            {{"parseMode", "Modbus"}, {"mbDataType", "uint64"}, {"mbRegIndex", 65532}}));
        QVERIFY(entry);
        const QStringList orders{"大端(AB CD)", "小端(CD AB)", "大端字节交换(BA DC)", "小端字节交换(DC BA)"};
        const QList<QList<int>> wide{{0x8123, 0x4567, 0x89ab, 0xcdef}, {0xcdef, 0x89ab, 0x4567, 0x8123},
                                    {0x2381, 0x6745, 0xab89, 0xefcd}, {0xefcd, 0xab89, 0x6745, 0x2381}};
        const QList<QList<int>> narrow{{0x8123, 0x4567}, {0x4567, 0x8123}, {0x2381, 0x6745}, {0x6745, 0x2381}};
        for (qsizetype i = 0; i < orders.size(); ++i) {
            entry->mbRegOrder = orders.at(i);
            entry->mbDataType = QStringLiteral("uint64");
            const auto &words = wide.at(i);
            const Message frame{{"hr65532", words.at(0)}, {"hr65533", words.at(1)}, {"hr65534", words.at(2)},
                                {"hr65535", words.at(3)}};
            const auto value = entry->extractFromParsed(frame);
            QCOMPARE(value.typeId(), QMetaType::ULongLong);
            QCOMPARE(value.toULongLong(), 0x8123456789abcdefULL);
            for (const QString &address : frame.keys()) {
                Message incomplete;
                for (auto word = frame.constBegin(); word != frame.constEnd(); ++word) {
                    if (word.key() != address)
                        incomplete.insert(word.key(), word.value());
                }
                QVERIFY(!entry->extractFromParsed(incomplete).isValid());
            }
            const auto &pair = narrow.at(i);
            entry->mbDataType = QStringLiteral("uint32");
            QCOMPARE(entry->extractFromParsed({{"hr65532", pair.at(0)}, {"hr65533", pair.at(1)}}),
                     QVariant(0x81234567LL));
        }
        const Message outside{{"hr65533", 1}, {"hr65534", 2}, {"hr65535", 3}, {"hr65536", 4}};
        entry->mbDataType = QStringLiteral("uint64");
        entry->mbRegIndex = 65533;
        QVERIFY(!entry->extractFromParsed(outside).isValid());
        entry->mbRegIndex = -1;
        QVERIFY(!entry->extractFromParsed({{"hr-1", 0}, {"hr0", 1}, {"hr1", 2}, {"hr2", 3}}).isValid());
        entry->mbRegIndex = 0;
        const Message complete{{"hr0", 0}, {"hr1", 1}, {"hr2", 2}, {"hr3", 3}};
        entry->mbRegOrder = QStringLiteral("unknown");
        QVERIFY(!entry->extractFromParsed(complete).isValid());
        entry->mbRegOrder = orders.first();
        entry->mbDataType = QStringLiteral("unknown");
        QVERIFY(!entry->extractFromParsed(complete).isValid());
    }

    void modbus64BitValuesKeepTheirTypeAndDigits()
    {
        auto entry = BindingEntry::fromWidget(widget("NumericDisplay", {{"parseMode", "Modbus"}, {"mbDataType", "uint64"}}));
        QVERIFY(entry);
        const Message allOnes{{"hr0", 0xffff}, {"hr1", 0xffff}, {"hr2", 0xffff}, {"hr3", 0xffff}};
        const Message signedMax{{"hr0", 0x7fff}, {"hr1", 0xffff}, {"hr2", 0xffff}, {"hr3", 0xffff}};
        const Message signedMin{{"hr0", 0x8000}, {"hr1", 0}, {"hr2", 0}, {"hr3", 0}};
        const auto max = entry->extractFromParsed(allOnes);
        const auto low = entry->extractFromParsed(signedMax);
        const auto high = entry->extractFromParsed(signedMin);
        QCOMPARE(low.typeId(), QMetaType::LongLong);
        QCOMPARE(low.toLongLong(), std::numeric_limits<qlonglong>::max());
        QCOMPARE(high.typeId(), QMetaType::ULongLong);
        QCOMPARE(high.toULongLong(), 1ULL << 63);
        QCOMPARE(max.typeId(), QMetaType::ULongLong);
        QCOMPARE(max.toULongLong(), std::numeric_limits<qulonglong>::max());
        const auto format = [&](const QString &mode, const QString &places = QStringLiteral("自动")) {
            return displayString(formatDisplayValue(max, mode, places));
        };
        const QString digits = QStringLiteral("18446744073709551615");
        QCOMPARE(displayString(max), digits);
        QCOMPARE(bindingDecimals(max, QStringLiteral("自动")).typeId(), QMetaType::ULongLong);
        QCOMPARE(format(QStringLiteral("自动")), digits);
        QCOMPARE(format(QStringLiteral("自动"), "0"), digits);
        QCOMPARE(format(QStringLiteral("自动"), "6"), digits + QStringLiteral(".000000"));
        QCOMPARE(format(QStringLiteral("十进制")), digits);
        QCOMPARE(format(QStringLiteral("十六进制(HEX)")), QStringLiteral("0xFFFFFFFFFFFFFFFF"));
        QCOMPARE(format(QStringLiteral("二进制(BIN)")), QStringLiteral("0b") + QString(64, u'1'));
        entry->expression = QStringLiteral("value * 0.001");
        const auto scaled = entry->evaluateStrict(max);
        QCOMPARE(scaled.typeId(), QMetaType::Double);
        QCOMPARE(scaled.toDouble(), double(std::numeric_limits<qulonglong>::max()) * 0.001);

        entry->mbDataType = QStringLiteral("int64");
        const auto minimum = entry->extractFromParsed(signedMin);
        const auto maximum = entry->extractFromParsed(signedMax);
        QCOMPARE(minimum.typeId(), QMetaType::LongLong);
        QCOMPARE(minimum.toLongLong(), std::numeric_limits<qlonglong>::min());
        QCOMPARE(maximum.toLongLong(), std::numeric_limits<qlonglong>::max());
        QCOMPARE(displayString(bindingDecimals(minimum, "0")), QStringLiteral("-9223372036854775808"));
        QCOMPARE(displayString(bindingDecimals(maximum, "2")), QStringLiteral("9223372036854775807.00"));
        QCOMPARE(formatDisplayValue(minimum, QStringLiteral("十六进制(HEX)"), {}).toString(),
                 QStringLiteral("-0x8000000000000000"));

        entry->mbDataType = QStringLiteral("float64");
        entry->mbRegOrder = QStringLiteral("大端字节交换(BA DC)");
        QCOMPARE(entry->extractFromParsed({{"hr0", 0x09c0}, {"hr1", 0xfb21}, {"hr2", 0x4454}, {"hr3", 0x182d}}),
                 QVariant(-3.141592653589793));
        entry->mbRegOrder = QStringLiteral("大端(AB CD)");
        const auto realMax = entry->extractFromParsed({{"hr0", 0x7fef}, {"hr1", 0xffff}, {"hr2", 0xffff}, {"hr3", 0xffff}});
        QCOMPARE(realMax.toDouble(), std::numeric_limits<double>::max());
        QCOMPARE(bindingDecimals(realMax, QStringLiteral("自动")).toDouble(), realMax.toDouble());
    }

    void enumKeysPreserveAdjacent64BitValues()
    {
        QString error;
        const auto entries = parseValueText(QStringLiteral("18446744073709551614=Near\n18446744073709551615=Max"
                                                           "\n-9223372036854775808=Min\n1e17=Exponent"), &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(entries.value(valueTextKey(std::numeric_limits<qulonglong>::max() - 1)).text, QStringLiteral("Near"));
        QCOMPARE(entries.value(valueTextKey(std::numeric_limits<qulonglong>::max())).text, QStringLiteral("Max"));
        QCOMPARE(entries.value(valueTextKey(std::numeric_limits<qlonglong>::min())).text, QStringLiteral("Min"));
        QCOMPARE(entries.value(valueTextKey(qlonglong(100000000000000000LL))).text, QStringLiteral("Exponent"));
    }

    void hexBytesWithFraming()
    {
        auto e = BindingEntry::fromWidget(widget("NumericDisplay", {{"parseMode", "HEX字节提取"},
                                                                    {"byteOffset", 1},
                                                                    {"dataType", "uint16"},
                                                                    {"byteOrder", "小端(LE)"},
                                                                    {"frameHeader", "AA"},
                                                                    {"frameTail", "55"}}));
        QList<QVariant> values = e->extractAllFromRaw(QByteArray::fromHex("AA00"));
        QVERIFY(values.isEmpty());
        values = e->extractAllFromRaw(QByteArray::fromHex("341255"));
        QCOMPARE(values.size(), 1);
        QCOMPARE(values.at(0).toLongLong(), 0x1234);
    }

    void hexPointSkipsUnrelatedFrameWithNoFooter()
    {
        auto entry = BindingEntry::fromWidget(widget("NumericDisplay", {{"parseMode", "HEX字节提取"},
            {"frameHeader", "AA 55 03 10"}, {"dataType", "uint16"}, {"byteOrder", "小端(LE)"}}));
        QVERIFY(entry);
        const auto valid = entry->extractAllFromRaw(QByteArray::fromHex("AA550310DC05C5"), 1, true);
        QCOMPARE(valid.size(), 1);
        QCOMPARE(valid.first().toLongLong(), 1500);
        QVERIFY(entry->extractAllFromRaw(QByteArray::fromHex("AA550330FF838C"), 1, true).isEmpty());
        const auto shortFrame = entry->extractAllFromRaw(QByteArray::fromHex("AA550310DC"), 1, true);
        QCOMPARE(shortFrame.size(), 1);
        QVERIFY(!shortFrame.first().isValid());
    }

    void formatting()
    {
        auto e = BindingEntry::fromWidget(widget("Label", {{"key", "k"}}, {{"displayFormat", "十六进制(HEX)"}}));
        QCOMPARE(e->formatValue(qlonglong(10)).toString(), QStringLiteral("0x0A"));
        QCOMPARE(e->formatValue(qlonglong(-255)).toString(), QStringLiteral("-0xFF"));
        QCOMPARE(e->formatValue(qlonglong(0x102)).toString(), QStringLiteral("0x0102"));
        QCOMPARE(e->formatValue(qlonglong(0x10002)).toString(), QStringLiteral("0x00010002"));
        QCOMPARE(e->formatValue(qulonglong(0x100000002ULL)).toString(), QStringLiteral("0x0000000100000002"));
        e->displayFormat = QStringLiteral("二进制(BIN)");
        QCOMPARE(e->formatValue(5.9).toString(), QStringLiteral("0b00000101"));
        QCOMPARE(e->formatValue(qlonglong(0x102)).toString(), QStringLiteral("0b0000000100000010"));
        e->displayFormat = QStringLiteral("自动");
        e->decimals = QStringLiteral("2");
        QCOMPARE(e->formatValue(3.14159).toString(), QStringLiteral("3.14"));
        QCOMPARE(e->formatValue(QStringLiteral("abc")).toString(), QStringLiteral("abc"));

        auto mb16 = BindingEntry::fromWidget(
            widget("Label", {{"parseMode", ParseMode::Modbus}, {"mbArea", "保持寄存器"}, {"mbDataType", "uint16"}},
                   {{"displayFormat", "十六进制(HEX)"}}));
        QVERIFY(mb16);
        QCOMPARE(mb16->displayBits, 16);
        QCOMPARE(mb16->formatValue(qlonglong(2)).toString(), QStringLiteral("0x0002"));
        mb16->displayFormat = QStringLiteral("二进制(BIN)");
        QCOMPARE(mb16->formatValue(qlonglong(2)).toString(), QStringLiteral("0b0000000000000010"));

        auto mb32 = BindingEntry::fromWidget(
            widget("Label", {{"parseMode", ParseMode::Modbus}, {"mbArea", "保持寄存器"}, {"mbDataType", "uint32"}},
                   {{"displayFormat", "十六进制(HEX)"}}));
        QVERIFY(mb32);
        QCOMPARE(mb32->displayBits, 32);
        QCOMPARE(mb32->formatValue(qlonglong(0x10002)).toString(), QStringLiteral("0x00010002"));
        QCOMPARE(mb32->formatValue(qlonglong(2)).toString(), QStringLiteral("0x00000002"));

        auto mb64 = BindingEntry::fromWidget(
            widget("Label", {{"parseMode", ParseMode::Modbus}, {"mbArea", "保持寄存器"}, {"mbDataType", "uint64"}},
                   {{"displayFormat", "十六进制(HEX)"}}));
        QVERIFY(mb64);
        QCOMPARE(mb64->displayBits, 64);
        QCOMPARE(mb64->formatValue(qlonglong(2)).toString(), QStringLiteral("0x0000000000000002"));

        auto mbScaled = BindingEntry::fromWidget(
            widget("Label", {{"parseMode", ParseMode::Modbus}, {"mbArea", "保持寄存器"}, {"mbDataType", "uint32"}, {"mbScale", 0.5}},
                   {{"displayFormat", "十六进制(HEX)"}}));
        QVERIFY(mbScaled);
        QCOMPARE(mbScaled->displayBits, 0);
        QCOMPARE(mbScaled->formatValue(qlonglong(2)).toString(), QStringLiteral("0x02"));

        auto hex8 = BindingEntry::fromWidget(
            widget("Label", {{"parseMode", ParseMode::HexBytes}, {"dataType", "uint8"}},
                   {{"displayFormat", "十六进制(HEX)"}}));
        auto hex16 = BindingEntry::fromWidget(
            widget("Label", {{"parseMode", ParseMode::HexBytes}, {"dataType", "uint16"}},
                   {{"displayFormat", "十六进制(HEX)"}}));
        auto hex32 = BindingEntry::fromWidget(
            widget("Label", {{"parseMode", ParseMode::HexBytes}, {"dataType", "uint32"}},
                   {{"displayFormat", "十六进制(HEX)"}}));
        QVERIFY(hex8 && hex16 && hex32);
        QCOMPARE(hex8->formatValue(qlonglong(2)).toString(), QStringLiteral("0x02"));
        QCOMPARE(hex16->formatValue(qlonglong(2)).toString(), QStringLiteral("0x0002"));
        QCOMPARE(hex32->formatValue(qlonglong(2)).toString(), QStringLiteral("0x00000002"));

        auto s7Word = BindingEntry::fromWidget(
            widget("Label", {{"parseMode", ParseMode::S7}, {"s7", QJsonObject{{"address", "DB1.DBW0"}, {"dataType", "WORD"}}}},
                   {{"displayFormat", "十六进制(HEX)"}}));
        auto s7Dword = BindingEntry::fromWidget(
            widget("Label", {{"parseMode", ParseMode::S7}, {"s7", QJsonObject{{"address", "DB1.DBD0"}, {"dataType", "DWORD"}}}},
                   {{"displayFormat", "十六进制(HEX)"}}));
        QVERIFY(s7Word && s7Dword);
        QCOMPARE(s7Word->formatValue(qlonglong(2)).toString(), QStringLiteral("0x0002"));
        QCOMPARE(s7Dword->formatValue(qlonglong(2)).toString(), QStringLiteral("0x00000002"));

        auto can12 = BindingEntry::fromWidget(
            widget("Label", {{"parseMode", ParseMode::CanSignal}, {"canId", "100"}, {"canStartBit", 0}, {"canBitLength", 12}},
                   {{"displayFormat", "十六进制(HEX)"}}));
        auto can32 = BindingEntry::fromWidget(
            widget("Label", {{"parseMode", ParseMode::CanSignal}, {"canId", "100"}, {"canStartBit", 0}, {"canBitLength", 32}},
                   {{"displayFormat", "十六进制(HEX)"}}));
        QVERIFY(can12 && can32);
        QCOMPARE(can12->formatValue(qlonglong(5)).toString(), QStringLiteral("0x005"));
        can12->displayFormat = QStringLiteral("二进制(BIN)");
        QCOMPARE(can12->formatValue(qlonglong(5)).toString(), QStringLiteral("0b000000000101"));
        QCOMPARE(can32->formatValue(qlonglong(0x10002)).toString(), QStringLiteral("0x00010002"));
    }

    void valueConversions()
    {
        QCOMPARE(displayString(25.0), QStringLiteral("25.0"));
        QCOMPARE(displayString(0.1), QStringLiteral("0.1"));
        QCOMPARE(displayString(true), QStringLiteral("True"));
        QCOMPARE(displayString(QVariantMap{{"code", 202}}), QStringLiteral("{\"code\":202}"));
        QCOMPARE(*bindingInteger(QStringLiteral(" 12 ")), 12);
        QVERIFY(!bindingInteger(QStringLiteral("1.5")));
        QVERIFY(!bindingInteger(qlonglong(1) << 40));
        QCOMPARE(*bindingInteger(7.9), 7);
        QVERIFY(!bindingFloat(QStringLiteral("nan")));
        QCOMPARE(*bindingBoolean(QStringLiteral("ON")), true);
        QCOMPARE(*bindingBoolean(QStringLiteral("0")), false);
        QVERIFY(!bindingBoolean(QStringLiteral("maybe")));
        QCOMPARE(*bindingLed(QStringLiteral("RUN"), QStringLiteral("RUN"), QStringLiteral("STOP")), true);
        QCOMPARE(*bindingLed(QStringLiteral("STOP"), QStringLiteral("RUN"), QStringLiteral("STOP")), false);
        QCOMPARE(*bindingLed(1.0, QStringLiteral("1"), QStringLiteral("0")), true);
    }

    // 自动 drops the noise of binary arithmetic (267 * 0.1) but keeps every digit a double holds.
    void autoFormatTrimsFloatNoise()
    {
        QCOMPARE(bindingDecimals(267 * 0.1, QStringLiteral("自动")).toDouble(), 26.7);
        QCOMPARE(displayString(bindingDecimals(267 * 0.1, QStringLiteral("自动"))), QStringLiteral("26.7"));
        QCOMPARE(displayString(bindingDecimals(0.1 + 0.2, QStringLiteral("自动"))), QStringLiteral("0.3"));
        QCOMPARE(displayString(bindingDecimals(60.0, QStringLiteral("自动"))), QStringLiteral("60.0"));
        QCOMPARE(displayString(bindingDecimals(25.299999237060547, QStringLiteral("自动"))),
                 QStringLiteral("25.2999992370605"));
        QCOMPARE(bindingDecimals(qlonglong(267), QStringLiteral("自动")), QVariant(qlonglong(267)));
        QCOMPARE(bindingDecimals(QStringLiteral("26.700000000000003"), QStringLiteral("自动")),
                 QVariant(QStringLiteral("26.700000000000003")));
        QCOMPARE(bindingDecimals(267 * 0.1, QStringLiteral("2")), QVariant(QStringLiteral("26.70")));
        auto scaled = BindingEntry::fromWidget(
            widget("NumericDisplay", {{"key", "t"}, {"expression", "value * 0.1"}}));
        QCOMPARE(displayString(scaled->formatValue(scaled->evaluate(qlonglong(267)))), QStringLiteral("26.7"));
    }

    // Results as Python's str() of eval's result shows them; "raw" where eval raises.
    void expressions()
    {
        const auto eval = [](const char *expression, const QVariant &value) {
            const QVariant result = Expression::evaluate(QString::fromUtf8(expression), value);
            return result.isValid() ? displayString(result) : QStringLiteral("raw");
        };
        QCOMPARE(eval("value * 0.1", 250), QStringLiteral("25.0"));
        QCOMPARE(eval("(value - 32) / 1.8", 212), QStringLiteral("100.0"));
        QCOMPARE(eval("-2 ** 2 + value % 3", 7), QStringLiteral("-3"));
        QCOMPARE(eval("1e3 + value", 1), QStringLiteral("1001.0"));
        QCOMPARE(eval("__import__('os')", 1), QStringLiteral("raw"));
        QCOMPARE(eval("value / 0", 1), QStringLiteral("raw"));
        QCOMPARE(eval("values", 1), QStringLiteral("raw"));

        // Bit tests and comparisons, as the ADC tutorial's lamps use them, with Python's rules.
        QCOMPARE(eval("value & 1", 35), QStringLiteral("1"));
        QCOMPARE(eval("(value >> 1) & 1", 35), QStringLiteral("1"));
        QCOMPARE(eval("(value >> 2) & 1", 35), QStringLiteral("0"));
        QCOMPARE(eval("value | 8 ^ 1", 35), QStringLiteral("43")); // ^ binds tighter than |
        QCOMPARE(eval("~value", 35), QStringLiteral("-36"));
        QCOMPARE(eval("1 + 2 << 1", 0), QStringLiteral("6"));         // + binds tighter than <<
        QCOMPARE(eval("value & 1 == 1", 35), QStringLiteral("True")); // & binds tighter than ==
        QCOMPARE(eval("value * 3.3 / 4095 < 1", 1000), QStringLiteral("True"));
        QCOMPARE(eval("value * 3.3 / 4095 < 1", 1987), QStringLiteral("False"));
        QCOMPARE(eval("0 < value < 40", 35), QStringLiteral("True"));
        QCOMPARE(eval("0 < value < 30", 35), QStringLiteral("False"));
        QCOMPARE(eval("value >= 35 and value != 36", 35), QStringLiteral("True"));
        QCOMPARE(eval("value and 7", 35), QStringLiteral("7")); // and / or give an operand back
        QCOMPARE(eval("0 or value", 35), QStringLiteral("35"));
        QCOMPARE(eval("0.0 or value > 1", 35), QStringLiteral("True"));
        QCOMPARE(eval("not value", 35), QStringLiteral("False"));
        QCOMPARE(eval("value / 2 & 1", 35), QStringLiteral("raw")); // 17.5 is a float
        QCOMPARE(eval("value << -1", 35), QStringLiteral("raw"));
        QCOMPARE(eval("value = 1", 35), QStringLiteral("raw"));
        QCOMPARE(eval("value andx 1", 1), QStringLiteral("raw"));
        QCOMPARE(eval("value > 1", 35), QStringLiteral("True"));
        QCOMPARE(eval("(value > 1) + 1", 35), QStringLiteral("2"));

        // Each value has Python's kind: int, float or bool, and each operator gives Python's.
        QCOMPARE(eval("value // 2", 7), QStringLiteral("3"));
        QCOMPARE(eval("value // 2", 7.0), QStringLiteral("3.0"));
        QCOMPARE(eval("-value // 2", 7), QStringLiteral("-4")); // rounded down
        QCOMPARE(eval("value % -3", 7), QStringLiteral("-2"));  // the divisor's sign
        QCOMPARE(eval("value / 2", 6), QStringLiteral("3.0"));
        QCOMPARE(eval("value ** 2", 3), QStringLiteral("9"));
        QCOMPARE(eval("value ** -1", 4), QStringLiteral("0.25"));
        QCOMPARE(eval("value + 1", 2.0), QStringLiteral("3.0"));
        QCOMPARE(eval("7.0 // 0.1", 0), QStringLiteral("69.0")); // CPython's float floor division
        QCOMPARE(eval("7.0 % 0.1", 0), QStringLiteral("0.09999999999999962"));
        QCOMPARE(eval("value & 0x0F", 35), QStringLiteral("3"));
        QCOMPARE(eval("value & 0b11", 35), QStringLiteral("3"));
        QCOMPARE(eval("0o17", 0), QStringLiteral("15"));
        QCOMPARE(eval("0XfF + 0B1 + 0O1 + 1_000", 0), QStringLiteral("1257"));
        QCOMPARE(eval("07", 0), QStringLiteral("raw")); // no leading zeros in Python
        QCOMPARE(eval("0b12", 0), QStringLiteral("raw"));
        QCOMPARE(eval("value & 1", 3.0), QStringLiteral("raw")); // Python's TypeError
        QCOMPARE(eval("~value", 4.0), QStringLiteral("raw"));
        QCOMPARE(eval("-True", 0), QStringLiteral("-1"));
        QCOMPARE(eval("(value > 1) & (value < 5)", 3), QStringLiteral("True"));
        QCOMPARE(eval("(value > 1) | 0", 3), QStringLiteral("1"));
        QCOMPARE(eval("True + value", 1), QStringLiteral("2"));
        QCOMPARE(eval("value", true), QStringLiteral("True"));
        QCOMPARE(eval("value * 2", true), QStringLiteral("2"));
        QCOMPARE(eval("value << 62", 1), QStringLiteral("4611686018427387904"));
        QCOMPARE(eval("value << 63", 1), QStringLiteral("raw")); // an int beyond 64 bits
        QCOMPARE(eval("value >> 100", -5), QStringLiteral("-1"));
        QCOMPARE(eval("9007199254740993 == 9007199254740992.0", 0), QStringLiteral("False")); // exact
        // An operand `and`, `or` or a comparison chain never reaches is not evaluated.
        QCOMPARE(eval("value and 1 / 0", 0), QStringLiteral("0"));
        QCOMPARE(eval("value or 1 / 0", 2), QStringLiteral("2"));
        QCOMPARE(eval("value > 5 > 1 / 0", 2), QStringLiteral("False"));
        QCOMPARE(eval("value > 1 > 1 / 0", 2), QStringLiteral("raw"));

        // Through a binding: the raw value's kind is `value`'s, and an error shows the raw value.
        const auto bound = [](const char *expression, const QVariant &raw) {
            const auto entry = BindingEntry::fromWidget(
                widget("Label", {{"key", "k"}, {"expression", QString::fromUtf8(expression)}}));
            return entry->evaluate(raw);
        };
        QCOMPARE(bound("value & 0x0F", qlonglong(35)), QVariant(qlonglong(3)));
        QCOMPARE(bound("value & 0b11", qlonglong(35)), QVariant(qlonglong(3)));
        QCOMPARE(bound("0o17", qlonglong(35)), QVariant(qlonglong(15)));
        QCOMPARE(bound("value & 1", 3.0).typeId(), int(QMetaType::Double));
        QCOMPARE(bound("value & 1", 3.0), QVariant(3.0));
        QCOMPARE(bound("~value", 4.0), QVariant(4.0));
        QCOMPARE(displayString(bound("(value>1) & (value<5)", qlonglong(3))), QStringLiteral("True"));
        QCOMPARE(bound("True + value", qlonglong(1)), QVariant(qlonglong(2)));
        QCOMPARE(displayString(bound("value // 2", qlonglong(7))), QStringLiteral("3"));
        QCOMPARE(displayString(bound("value / 2", qlonglong(7))), QStringLiteral("3.5"));
        QCOMPARE(displayString(bound("value * 0.1", qlonglong(250))), QStringLiteral("25.0"));
        QCOMPARE(displayString(bound("value + 1", QStringLiteral("2"))), QStringLiteral("3.0")); // text is a float
        QCOMPARE(displayString(bound("not value", false)), QStringLiteral("True"));

        // A comparison binds True / False as Python shows it; a lamp with onValue "1" still lights.
        auto lamp = BindingEntry::fromWidget(widget("LEDIndicator", {{"key", "k"}, {"expression", "value < 1"}}));
        QCOMPARE(lamp->evaluate(qlonglong(0)), QVariant(true));
        QCOMPARE(displayString(lamp->evaluate(qlonglong(0))), QStringLiteral("True"));
        QCOMPARE(*bindingLed(lamp->evaluate(qlonglong(0)), QStringLiteral("1"), QStringLiteral("0")), true);
        QCOMPARE(*bindingLed(lamp->evaluate(qlonglong(5)), QStringLiteral("1"), QStringLiteral("0")), false);

        auto e = BindingEntry::fromWidget(widget("Label", {{"key", "k"}, {"expression", "value * 2"}}));
        QCOMPARE(e->evaluate(qlonglong(21)).typeId(), int(QMetaType::LongLong));
        QCOMPARE(e->evaluate(qlonglong(21)).toLongLong(), 42);
        QCOMPARE(e->evaluate(QStringLiteral("text")).toString(), QStringLiteral("text"));
    }

    void conditionalExpressions()
    {
        const QString chain = "10 if value == 0 else 20 if value == 1 else 30";
        for (int i = 0; i < 3; ++i)
            QCOMPARE(Expression::evaluate(chain, i), QVariant(qlonglong(10 * (i + 1))));
        QCOMPARE(Expression::evaluate("1 or 2 if False else 3", 0), QVariant(qlonglong(3)));
        QCOMPARE(Expression::evaluate("1or 0", 0), QVariant(qlonglong(1))); // Existing numeric/operator adjacency.
        QCOMPARE(Expression::evaluate("ifelse(False, 1, 2) + 4 if True else 0", 0), QVariant(qlonglong(6)));
        QCOMPARE(Expression::evaluate("max(1, 10 if value else 3) * (ifelse(value, 2, 4))", 0).toInt(), 12);
        QCOMPARE(Expression::evaluate("ifelse(0 if value else 1, 2 if value else 3, 4)", 0).toInt(), 3);

        QStringList reads;
        int x = 0;
        const auto resolve = [&](const QString &name) -> QVariant {
            reads.append(name);
            return name == u"x" ? QVariant(x) : QVariant();
        };
        for (const QString &expr : {QStringLiteral("100 / T['x'] if T['x'] != 0 else 0"),
                                    QStringLiteral("ifelse(T['x'] != 0, 100 / T['x'], 0)")}) {
            reads.clear();
            x = 0;
            QCOMPARE(Expression::evaluate(expr, {}, resolve), QVariant(qlonglong(0)));
            QCOMPARE(reads, QStringList{"x"});
            x = 4;
            reads.clear();
            QCOMPARE(Expression::evaluate(expr, {}, resolve), QVariant(25.0));
            QCOMPARE(reads, QStringList({"x", "x"}));
        }
        for (const QString &expr : {QStringLiteral("T['yes'] if T['missing'] else T['no']"),
                                    QStringLiteral("ifelse(T['missing'], T['yes'], T['no'])")}) {
            reads.clear();
            QVERIFY(!Expression::evaluate(expr, {}, resolve).isValid());
            QCOMPARE(reads, QStringList{"missing"});
        }
        for (const QString &expr : {QStringLiteral("T['yes'] if T['cond'] else T['no']"),
                                    QStringLiteral("ifelse(T['cond'], T['yes'], T['no'])")}) {
            for (const bool selected : {false, true}) {
                reads.clear();
                const auto result = Expression::evaluate(expr, {}, [&](const QString &name) -> QVariant {
                    reads.append(name);
                    if (name == u"cond")
                        return selected;
                    return name == u"yes" ? 1 : 2;
                });
                QCOMPARE(result.toInt(), selected ? 1 : 2);
                QCOMPARE(reads, QStringList({"cond", selected ? "yes" : "no"}));
            }
        }
        reads.clear();
        QVERIFY(!Expression::evaluate("T['yes'] if 1 / 0 else T['no']", {}, resolve).isValid());
        QVERIFY(reads.isEmpty());
        for (const auto *invalid : {"1 if True else (2 +)", "abs() if False else 1", "ifelse(True, 1, min(2))",
                                    "ifelse(False, 1 +, 2)", "ifelse(1, 2)", "ifelse(1, 2, 3, 4)", "ifelse(,1,2)",
                                    "1 if True", "1if True else 2", "1 if 1else 0", "1 if_more else 2", "ifelseX(1,2,3)"}) {
            QVERIFY2(!Expression::evaluate(invalid, 0).isValid(), invalid);
            bool valid = true;
            Expression::references(invalid, &valid);
            QVERIFY2(!valid, invalid);
        }
    }

    void conditionalReferencesAndRenames()
    {
        const QString expr = R"( T [ 'p' ] if T["p"] else ifelse(T['if else'], value + T["p"], T['other']) )";
        bool valid = false, usesValue = false;
        QCOMPARE(Expression::references(expr, &valid, &usesValue), QStringList({"p", "if else", "other"}));
        QVERIFY(valid && usesValue);
        QCOMPARE(Expression::renameReference(expr, "p", "p'2"),
                 QStringLiteral(R"( T [ 'p\'2' ] if T["p'2"] else ifelse(T['if else'], value + T["p'2"], T['other']) )"));
        QVERIFY(Expression::usesConditional(expr));
        QVERIFY(Expression::usesConditional("abs(ifelse (True, 2, 3))"));
        QVERIFY(!Expression::usesConditional("T[\"if else ifelse(\"] + T['if']"));
        QVERIFY(!Expression::usesConditional("value * 2"));
        QVERIFY(!Expression::usesConditional("1 if True else"));
        Expression::references("ifelse(True, 1, 2)", &valid, &usesValue);
        QVERIFY(valid && !usesValue);
    }

    void expressionBuiltinFunctions()
    {
        const auto eval = [](const char *expression, const QVariant &value) {
            const QVariant result = Expression::evaluate(QString::fromUtf8(expression), value);
            return result.isValid() ? displayString(result) : QStringLiteral("raw");
        };
        QCOMPARE(eval("abs(-42)", 0), QStringLiteral("42"));
        QCOMPARE(eval("abs(-3.5)", 0), QStringLiteral("3.5"));
        QCOMPARE(eval("abs(value)", -7), QStringLiteral("7"));
        QCOMPARE(eval("min(5, 2, 9, -1)", 0), QStringLiteral("-1"));
        QCOMPARE(eval("max(5, 2, 9.5, -1)", 0), QStringLiteral("9.5"));
        QCOMPARE(eval("round(3.6)", 0), QStringLiteral("4"));
        QCOMPARE(eval("round(-3.6)", 0), QStringLiteral("-4"));
        QCOMPARE(eval("round(3.14159, 2)", 0), QStringLiteral("3.14"));
        QCOMPARE(eval("round(1234, -2)", 0), QStringLiteral("1200"));
        QCOMPARE(eval("clamp(value, 0, 100)", -5), QStringLiteral("0"));
        QCOMPARE(eval("clamp(value, 0, 100)", 45), QStringLiteral("45"));
        QCOMPARE(eval("clamp(value, 0, 100)", 150), QStringLiteral("100"));
        QCOMPARE(eval("clamp(5, 10, 0)", 0), QStringLiteral("raw")); // lo > hi is an error
        QCOMPARE(eval("abs()", 0), QStringLiteral("raw"));
        QCOMPARE(eval("min(1)", 0), QStringLiteral("raw"));
        QCOMPARE(eval("clamp(1, 2)", 0), QStringLiteral("raw"));
        QCOMPARE(eval("round(1.5, 1.5)", 0), QStringLiteral("raw"));

        bool valid = false;
        bool usesValue = false;
        const QStringList refs = Expression::references(
            QStringLiteral("clamp(abs(T['delta']) + min(T['a'], value), 0, max(T['hi'], 10))"), &valid, &usesValue);
        QVERIFY(valid);
        QVERIFY(usesValue);
        QCOMPARE(refs, (QStringList{QStringLiteral("delta"), QStringLiteral("a"), QStringLiteral("hi")}));
        QCOMPARE(Expression::renameReference(QStringLiteral("clamp(T['a'], 0, 10)"), QStringLiteral("a"),
                                             QStringLiteral("temp")),
                 QStringLiteral("clamp(T['temp'], 0, 10)"));

        bool badValid = true;
        Expression::references(QStringLiteral("abs(1, 2)"), &badValid);
        QVERIFY(!badValid);

        const QVariant resolved = Expression::evaluate(
            QStringLiteral("round(clamp(T['v'] - T['off'], 0, 100), 1)"), QVariant(),
            [](const QString &name) -> QVariant {
                if (name == QLatin1String("v"))
                    return 25.37;
                if (name == QLatin1String("off"))
                    return 0.1;
                return {};
            });
        QCOMPARE(resolved.toDouble(), 25.3);
    }
};

QTEST_APPLESS_MAIN(TestBinding)
#include "tst_binding.moc"
