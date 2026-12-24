#include "comm/comm_hub.h"
#include "comm/link.h"
#include "comm/modbus_master.h"
#include "comm/modbus_slave.h"
#include "core/hex_utils.h"
#include "core/modbus_map.h"
#include "core/project_logic.h"
#include "core/tcp_targets.h"
#include "core/project.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtTest/QtTest>

#include <cmath>
#include <limits>

using namespace fhmi;

Q_DECLARE_METATYPE(fhmi::ModbusBlock)

namespace QTest {
template <> char *toString(const fhmi::ModbusBlock &block)
{
    return qstrdup(QStringLiteral("[%1,%2,%3,%4,%5]")
                       .arg(block.slave)
                       .arg(block.fc)
                       .arg(block.start)
                       .arg(block.count)
                       .arg(block.period)
                       .toUtf8()
                       .constData());
}
} // namespace QTest

namespace {

// A link that records what is sent and injects what a device would answer.
class FakeLink : public Link
{
  public:
    using Link::Link;
    QString description() const override { return QStringLiteral("fake"); }
    bool isConnected() const override { return m_connected; }
    void close() override { setConnected(false); }
    void setConnected(bool connected)
    {
        if (connected != m_connected) {
            m_connected = connected;
            emit connectedChanged(connected);
        }
    }
    void inject(const QByteArray &bytes) { deliver(defaultParser(), bytes); }
    QList<QByteArray> sent;

  protected:
    qint64 writeBytes(const QByteArray &bytes) override
    {
        sent.append(bytes);
        return bytes.size();
    }

  private:
    bool m_connected = true;
};

QByteArray rtu(const QByteArray &hex)
{
    const QByteArray body = QByteArray::fromHex(hex);
    return body + modbusCrc(body);
}

ModbusRequest request(int slave, int func, int address, int value)
{
    return *CommandEncoder::modbusRequest(slave, func, address, value);
}

// Collects what each request ended with, in order.
struct Results
{
    QList<ModbusResult> list;
    ModbusMaster::Done done()
    {
        return [this](const ModbusResult &result) { list.append(result); };
    }
};

} // namespace

class TestModbus : public QObject
{
    Q_OBJECT

  private slots:
    void attachmentSchemaAndTargetFallback()
    {
        for (const auto *type : {"SerialConfigCard", "TcpConfigCard", "UdpConfigCard", "MqttConfigCard"}) {
            Project project;
            project.widgets = {QJsonObject{{"type", type}, {"id", "device"}, {"properties", QJsonObject{{"modbusMapFile", "device.mbmap.json"}}}}};
            auto json = project.toJson();
            QCOMPARE(json.value("version").toString(), "1.4");
            QString error;
            Project loaded;
            QVERIFY2(Project::fromJson(json, &loaded, &error), qPrintable(error));
            json.insert("version", "1.3");
            QVERIFY(!Project::fromJson(json, &loaded, &error));
        }
        QJsonObject first{{"host", "localhost"}, {"port", 502}};
        auto second = first;
        second.insert("port", 503);
        second.insert("modbusMapFile", "drive.mbmap.json");
        QJsonObject props{{"modbusMapFile", "base.mbmap.json"}, {"tcpTargets", QJsonArray{first, second}}};
        QCOMPARE(modbusMapFileForEndpoint(props, "localhost:502"), "base.mbmap.json");
        QCOMPARE(modbusMapFileForEndpoint(props, "localhost:503"), "drive.mbmap.json");
        second.insert("modbusMapFile", 42);
        props.insert("tcpTargets", QJsonArray{second});
        Project project;
        project.widgets = {QJsonObject{{"type", "TcpConfigCard"}, {"id", "device"}, {"properties", props}}};
        QString error;
        Project loaded;
        QVERIFY(!Project::fromJson(project.toJson(), &loaded, &error));
        QVERIFY(error.contains("modbusMapFile"));
    }

    void mapInitializesWordsAndBounds()
    {
        QString error;
        auto map = ModbusMap::load(QStringLiteral(FHMI_TEST_DATA_DIR "/device.mbmap.json"), &error);
        QVERIFY2(map, qPrintable(error));
        const auto props = ModbusSlaveStore::propertiesForMap(*map, &error);
        QVERIFY2(props && error.isEmpty(), qPrintable(error));
        QCOMPARE(props->value("modbusSlave").toInt(), 7);
        QCOMPARE(props->value("slaveInit").toString(), "co3=1\ndi12=0\nhr100=653\nhr105=10\nir65534=0\nir65535=16712");
        const auto store = ModbusSlaveStore::fromProperties(*props);
        QCOMPARE(store.area("hr").start, 100);
        QCOMPARE(store.area("hr").count, 6);
        QCOMPARE(store.area("ir").start, 65534);
        QCOMPARE(store.area("ir").count, 2);
        QCOMPARE(store.area("co").count, 1);
        QCOMPARE(store.area("di").count, 1);
        map->points[0].address = 65535;
        const auto sparse = ModbusSlaveStore::propertiesForMap(*map, &error);
        QVERIFY(sparse && !error.isEmpty());
        QCOMPARE(sparse->value("slaveHrCount").toInt(), 10000);
        map->points[0].defaultValue = 1e30;
        QVERIFY(!ModbusSlaveStore::propertiesForMap(*map, &error));
        QVERIFY(error.contains(map->points.first().name));

        ModbusMap status;
        ModbusMapPoint word, low, high;
        word.key = "word"; word.name = "Word"; word.address = 10; word.defaultValue = 0xFFFF;
        low.key = "b0"; low.name = "Bit0"; low.address = 10; low.bit = 0; low.dataType = "bool"; low.defaultValue = 0;
        high.key = "b1"; high.name = "Bit1"; high.address = 10; high.bit = 1; high.dataType = "bool"; high.defaultValue = 1;
        status.points = {low, word, high};
        QCOMPARE(ModbusSlaveStore::propertiesForMap(status)->value("slaveInit").toString(), "hr10=65534");
        status.points = {word, high, low};
        QCOMPARE(ModbusSlaveStore::propertiesForMap(status)->value("slaveInit").toString(), "hr10=65534");
    }

    void mapGapCountsUnreadAddresses()
    {
        const QList<ModbusNeed> needs{{"a", 1, "hr", 0, 4, 0, true, {}}, {"b", 1, "hr", 3, 2, 0, true, {}},
                                      {"c", 1, "hr", 5, 1, 0, true, {}}, {"d", 1, "hr", 14, 1, 0, true, {}},
                                      {"e", 1, "hr", 24, 1, 0, true, {}}};
        QCOMPARE(planBlocks(needs, 500, 0), (QList<ModbusBlock>{{1,3,0,6,500}, {1,3,14,1,500}, {1,3,24,1,500}}));
        QCOMPARE(planBlocks(needs, 500, 8), (QList<ModbusBlock>{{1,3,0,15,500}, {1,3,24,1,500}}));
        const QList<ModbusNeed> coils{{"a", 1, "co", 0, 1, 0, true, {}}, {"b", 1, "co", 64, 1, 0, true, {}}};
        QCOMPARE(planBlocks(coils, 500).size(), 1);
        QCOMPARE(planBlocks(coils, 500, 0).size(), 2);
    }

    void scaledPointMasterAndSlaveFrames()
    {
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus"), {}));
        auto *master = link.modbusMaster();
        ModbusSlave slave({1}, ModbusSlaveStore({{QStringLiteral("hr"), {0, 16}}}, {}));
        const auto binding = BindingEntry::fromWidget({{"type", "NumericDisplay"}, {"binding", QJsonObject{
            {"parseMode", "Modbus"}, {"mbRegIndex", 10}, {"mbScale", 0.1}, {"mbOffset", -40}}}});
        QVERIFY(binding);
        auto writeOnly = *binding;
        writeOnly.mbAccess = "W";
        QVERIFY(!modbusNeed(writeOnly));
        for (int fn : {6, 16}) {
            QVERIFY(slave.write("hr", 10, {0}));
            const auto command = CommandEncoder::modbusFromProperties({{"mbAddress", 10}, {"mbValue", "25.3"},
                {"mbScale", 0.1}, {"mbOffset", -40}, {"mbFunc", CommandEncoder::functionOptions({fn}).first()}});
            QVERIFY2(command.command, qPrintable(command.error));
            Results results;
            master->enqueue(command.command->modbus, 1000, ModbusMaster::Priority::Write, results.done());
            const auto frame = link.sent.last();
            QCOMPARE(frame, fn == 6 ? rtu("0106000a028d") : rtu("0110000a000102028d"));
            link.inject(slave.request(ModbusFraming::Rtu, frame).reply);
            QCOMPARE(slave.store().value("hr", 10), quint16(653));
            master->enqueue(request(1, 3, 10, 1), 1000, ModbusMaster::Priority::Read, results.done());
            link.inject(slave.request(ModbusFraming::Rtu, link.sent.last()).reply);
            QCOMPARE(results.list.size(), 2);
            QVERIFY(results.list.first().ok && results.list.last().ok);
            QCOMPARE(binding->extractFromParsed(results.list.last().message).toDouble(), 25.3);
        }
    }

    // The golden vectors both programs plan by.
    void planMatchesTheGoldenVectors()
    {
        QFile file(QStringLiteral(FHMI_TEST_DATA_DIR "/poll_plan_vectors.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonArray cases = QJsonDocument::fromJson(file.readAll()).array();
        QCOMPARE(cases.size(), 17);
        for (const QJsonValue &value : cases) {
            const QJsonObject test = value.toObject();
            QList<ModbusNeed> needs;
            for (const QJsonValue &item : test.value("needs").toArray()) {
                const QJsonObject need = item.toObject();
                ModbusNeed n;
                n.slave = need.value("slave").toInt();
                n.table = need.value("table").toString();
                n.address = need.value("address").toInt();
                n.count = need.value("count").toInt();
                n.period = need.value("period").toInt();
                needs.append(n);
            }
            QJsonArray planned;
            for (const ModbusBlock &block : planBlocks(needs, test.value("defaultPeriod").toInt())) {
                planned.append(QJsonArray{block.slave, block.fc, block.start, block.count, block.period});
            }
            QVERIFY2(planned == test.value("blocks").toArray(),
                     qPrintable(test.value("name").toString() + QStringLiteral(": ") +
                                QString::fromUtf8(QJsonDocument(planned).toJson(QJsonDocument::Compact))));
        }
    }

    // The golden vectors both programs answer as a Modbus slave by: replies, log lines, slave messages and the
    // table after each request; framing; the messages at start.
    void slaveMatchesTheGoldenVectors()
    {
        QFile file(QStringLiteral(FHMI_TEST_DATA_DIR "/modbus_slave_vectors.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject vectors = QJsonDocument::fromJson(file.readAll()).object();
        const auto store = [](const QJsonObject &test) {
            QHash<QString, ModbusSlaveStore::Area> areas;
            const QJsonObject wanted = test.value("areas").toObject();
            for (auto it = wanted.begin(); it != wanted.end(); ++it) {
                areas.insert(it.key(), {it.value()[0].toInt(), it.value()[1].toInt()});
            }
            return ModbusSlaveStore(areas, test.value("init").toString());
        };
        const auto messages = [](const QList<Message> &list) {
            QJsonArray out;
            for (const Message &message : list) {
                out.append(QJsonObject::fromVariantMap(message.toVariantMap()));
            }
            return out;
        };
        const auto bytes = [](const QString &hex) { return QByteArray::fromHex(hex.toLatin1()); };

        const QJsonArray requests = vectors.value("requests").toArray();
        QCOMPARE(requests.size(), 27);
        for (const QJsonValue &value : requests) {
            const QJsonObject test = value.toObject();
            const QString name = test.value("name").toString();
            ModbusSlaveStore table = store(test);
            const ModbusFraming framing =
                test.value("framing").toString() == QLatin1String("tcp") ? ModbusFraming::Tcp : ModbusFraming::Rtu;
            int number = 0;
            for (const QJsonValue &item : test.value("steps").toArray()) {
                const QJsonObject step = item.toObject();
                const QString where = QStringLiteral("%1, step %2").arg(name).arg(++number);
                const ModbusSlaveAnswer answer =
                    answerModbusRequest(table, framing, test.value("slave").toInt(), test.value("exceptions").toBool(),
                                        bytes(step.value("in").toString()));
                const QJsonValue out = answer.reply.isEmpty() ? QJsonValue() : QJsonValue(toHexString(answer.reply));
                QVERIFY2(out == step.value("out"), qPrintable(where + QStringLiteral(": ") + out.toString()));
                QJsonArray log;
                for (const auto &[text, level] : answer.log) {
                    log.append(QJsonArray{text, level});
                }
                if (!answer.reply.isEmpty()) {
                    log.append(QJsonArray{answer.replyLog.first, answer.replyLog.second});
                }
                QVERIFY2(log == step.value("log").toArray(),
                         qPrintable(where + QStringLiteral(": ") +
                                    QString::fromUtf8(QJsonDocument(log).toJson(QJsonDocument::Compact))));
                QVERIFY2(messages(answer.emits) == step.value("emit").toArray(), qPrintable(where));
            }
            const QJsonObject after = test.value("after").toObject();
            for (auto it = after.begin(); it != after.end(); ++it) {
                QVERIFY2(table.value(it.key().left(2), it.key().mid(2).toInt()) == it.value().toInt(),
                         qPrintable(name + QStringLiteral(": ") + it.key()));
            }
        }

        const QJsonArray streams = vectors.value("streams").toArray();
        QCOMPARE(streams.size(), 12);
        for (const QJsonValue &value : streams) {
            const QJsonObject test = value.toObject();
            ModbusRtuRequestFramer rtuFramer;
            ModbusTcpRequestFramer tcpFramer;
            Parser &framer = test.value("framing").toString() == QLatin1String("tcp")
                                 ? static_cast<Parser &>(tcpFramer)
                                 : static_cast<Parser &>(rtuFramer);
            QJsonArray frames;
            for (const QJsonValue &chunk : test.value("chunks").toArray()) {
                const QList<QByteArray> found =
                    chunk.toString() == QLatin1String("idle") ? framer.flush() : framer.frames(bytes(chunk.toString()));
                for (const QByteArray &frame : found) {
                    frames.append(toHexString(frame));
                }
            }
            QVERIFY2(frames == test.value("frames").toArray(), qPrintable(test.value("name").toString()));
        }

        const QJsonArray starts = vectors.value("start").toArray();
        QCOMPARE(starts.size(), 2);
        for (const QJsonValue &value : starts) {
            const QJsonObject test = value.toObject();
            QVERIFY2(messages(store(test).startMessages(test.value("slave").toInt())) == test.value("emit").toArray(),
                     qPrintable(test.value("name").toString()));
        }
    }

    // A Modbus binding needs the address in its register table (holding registers when it names none) and the
    // registers its type takes; an area that is no table, or another parse mode, needs nothing.
    void bindingsNeedTheirRegisters()
    {
        const auto need = [](const QJsonObject &binding) {
            return modbusNeed(
                *BindingEntry::fromWidget(QJsonObject{{"id", "w"}, {"type", "NumericDisplay"}, {"binding", binding}}));
        };
        const auto wide = need({{"parseMode", "Modbus"},
                                {"mbArea", "输入寄存器"},
                                {"mbRegIndex", 7},
                                {"mbDataType", "float32"},
                                {"mbSlaveFilter", 3},
                                {"mbPeriod", 250}});
        QVERIFY(wide);
        QCOMPARE(wide->widgetId, QStringLiteral("w"));
        QCOMPARE(wide->table, QStringLiteral("ir"));
        QCOMPARE(wide->address, 7);
        QCOMPARE(wide->count, 2);
        QCOMPARE(wide->slave, 3);
        QCOMPARE(wide->period, 250);
        const auto coil = need({{"parseMode", "Modbus"}, {"mbArea", "线圈"}, {"mbDataType", "uint32"}});
        QVERIFY(coil);
        QCOMPARE(coil->count, 1);
        QCOMPARE(coil->slave, -1); // the poller's fallback slave
        const auto holding = need({{"parseMode", "Modbus"}, {"mbRegIndex", 2}});
        QVERIFY(holding);
        QCOMPARE(holding->table, QStringLiteral("hr"));
        QCOMPARE(holding->address, 2);
        // A register bit binding always needs 1 register, even if a wide mbDataType was left over.
        const auto bitNeed = need({{"parseMode", "Modbus"}, {"mbArea", "保持寄存器"}, {"mbRegIndex", 10},
                                   {"mbBit", 4}, {"mbDataType", "float32"}});
        QVERIFY(bitNeed);
        QCOMPARE(bitNeed->table, QStringLiteral("hr"));
        QCOMPARE(bitNeed->address, 10);
        QCOMPARE(bitNeed->count, 1);
        QVERIFY(!need({{"parseMode", "Modbus"}, {"mbArea", "响应内序号"}, {"mbRegIndex", 2}}));
        QVERIFY(!need({{"parseMode", "键值匹配"}, {"key", "t"}}));
    }

    void wideBindingsPlanFourRegisters()
    {
        BindingEntry binding;
        binding.parseMode = ParseMode::Modbus;
        binding.mbSlaveFilter = 7;
        binding.mbRegIndex = 65532;
        for (const auto *type : {"uint64", "int64", "float64"}) {
            binding.mbDataType = QString::fromLatin1(type);
            const auto need = modbusNeed(binding);
            QVERIFY(need);
            QCOMPARE(need->count, 4);
            QCOMPARE(planBlocks({*need}, 500), (QList<ModbusBlock>{{7, 3, 65532, 4, 500}}));
        }
        binding.mbBit = 11;
        QCOMPARE(modbusNeed(binding)->count, 1);
        binding.mbArea = QStringLiteral("线圈");
        binding.mbBit = -1;
        QCOMPARE(modbusNeed(binding)->count, 1);
    }

    void slaveRoundTrips64BitRegisters()
    {
        constexpr double maximum = std::numeric_limits<double>::max();
        const struct
        {
            QString type, order;
            double localValue;
            QByteArray localWords;
            QString commandValue;
            QByteArray commandWords;
        } cases[] = {
            {"uint64", "小端字节交换(DC BA)", maximum, "ffffffffffffffff", "9223372036854775809", "0100000000000080"},
            {"uint64", "大端(AB CD)", -1.0, "0000000000000000", "18446744073709551615", "ffffffffffffffff"},
            {"uint64", "大端(AB CD)", std::nextafter(0x1p64, 0.0), "fffffffffffff800", "1", "0000000000000001"},
            {"int64", "大端字节交换(BA DC)", -maximum, "0080000000000000", "9223372036854775807", "ff7fffffffffffff"},
            {"int64", "小端(CD AB)", maximum, "ffffffffffff7fff", "-9223372036854775808", "0000000000008000"},
            {"int64", "大端(AB CD)", std::nextafter(0x1p63, 0.0), "7ffffffffffffc00", "-1", "ffffffffffffffff"},
            {"float64", "大端字节交换(BA DC)", -3.141592653589793, "09c0fb214454182d",
                "1.7976931348623157e+308", "ef7fffffffffffff"},
        };
        const auto hr = QStringLiteral("hr");
        ModbusSlave slave({1}, ModbusSlaveStore({{hr, {65532, 4}}}, {}));
        const auto read = [&] { return slave.request(ModbusFraming::Rtu, rtu("0103fffc0004")).reply; };
        for (const auto &test : cases) {
            QVERIFY(slave.writeValue(hr, 65532, test.localValue, test.type, test.order));
            QCOMPARE(read(), rtu(QByteArray("010308") + test.localWords));
            QVERIFY(!slave.writeValue(hr, 65533, test.localValue, test.type, test.order));
            QCOMPARE(read(), rtu(QByteArray("010308") + test.localWords));
            const auto write = CommandEncoder::modbusRequest(1, 0x10, 65532, test.commandValue, test.type, test.order);
            QVERIFY(write);
            const auto ack = slave.request(ModbusFraming::Rtu, CommandEncoder::rtuFrame(*write));
            QCOMPARE(ack.reply, rtu("0110fffc0004"));
            QCOMPARE(read(), rtu(QByteArray("010308") + test.commandWords));
        }
        QVERIFY(!slave.writeValue(hr, 65532, std::numeric_limits<double>::infinity(), "float64", "大端(AB CD)"));
    }

    // The two Modbus tutorials set no polling settings on their link cards: their bindings and chart curves
    // plan, on the poller's defaults (slave 1, 500 ms), to the blocks they describe. 02 reads holding
    // registers 0–3 for its displays and 4–5 (float32) and 1 for its curves: one block. 10 reads the coils,
    // the live values and the settings.
    void tutorialsPlanTheirBlocks_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QList<ModbusBlock>>("blocks");
        QTest::newRow("02") << QStringLiteral("02-温控仪监控.uidp") << QList<ModbusBlock>{{1, 3, 0, 6, 500}};
        QTest::newRow("10") << QStringLiteral("10-PLC恒压供水.uidp")
                            << QList<ModbusBlock>{{1, 1, 0, 4, 500}, {1, 3, 100, 6, 500}, {1, 3, 200, 2, 500}};
    }

    void tutorialsPlanTheirBlocks()
    {
        QFETCH(QString, file);
        QFETCH(QList<ModbusBlock>, blocks);
        Project project;
        QString error;
        QVERIFY2(Project::load(QStringLiteral(FHMI_EXAMPLES_DIR "/tutorials/") + file, &project, &error),
                 qPrintable(error));
        QList<ModbusNeed> needs;
        const auto add = [&needs](const QJsonObject &widget) {
            if (const auto binding = BindingEntry::fromWidget(widget)) {
                if (auto need = modbusNeed(*binding)) {
                    needs.append(*need);
                }
            }
        };
        visitWidgets(project.widgets, [&](const QJsonObject &widget) {
            const QString type = widget.value("type").toString();
            add(widget);
            if (type == QLatin1String("RealtimeChart")) { // its curves, keyed as the chart reads them
                const QJsonObject props = widget.value("properties").toObject();
                for (int i = 0; i < props.value("curveCount").toInt(1); ++i) {
                    const auto field = [&props, i](const char *name) {
                        return props.value(QStringLiteral("_curve_%1_%2").arg(i).arg(QLatin1String(name)));
                    };
                    QJsonObject binding{{"parseMode", field("parseMode")}, {"mbRegIndex", field("regIndex")}};
                    for (const char *key : {"mbArea", "mbDataType", "mbSlaveFilter"}) {
                        if (!field(key).isUndefined()) {
                            binding.insert(QLatin1String(key), field(key));
                        }
                    }
                    add(QJsonObject{{"type", type}, {"binding", binding}});
                }
            }
            return true;
        });
        for (const QJsonValue &entry : project.logic.value(QStringLiteral("points")).toArray()) {
            const QJsonObject point = entry.toObject();
            if (isDeviceDataPoint(point)) {
                add(QJsonObject{{"type", "NumericDisplay"}, {"binding", point.value(QStringLiteral("binding"))}});
            }
        }
        for (ModbusNeed &need : needs) {
            if (need.slave <= 0) {
                need.slave = 1; // the poller's fallback slave: a link card's default modbusSlave
            }
        }
        QCOMPARE(planBlocks(needs, 500), blocks);
    }

    // One request on the line at a time: reads wait at the back, writes go ahead of every queued read
    // in the order they were made, and the next request goes out as soon as a reply arrives.
    void writesGoAheadOfQueuedReads()
    {
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus"), {}));
        ModbusMaster *master = link.modbusMaster();
        Results results;
        const auto read = ModbusMaster::Priority::Read;
        const auto write = ModbusMaster::Priority::Write;
        QCOMPARE(master->enqueue(request(1, 3, 0, 2), 1000, read, results.done()), rtu("010300000002"));
        master->enqueue(request(1, 3, 10, 1), 1000, read, results.done());
        master->enqueue(request(1, 6, 5, 7), 1000, write, results.done());
        master->enqueue(request(1, 5, 1, 0xFF00), 1000, write, results.done());
        QVERIFY(master->busy());
        QCOMPARE(master->pending(), 3);
        QCOMPARE(link.sent, QList<QByteArray>{rtu("010300000002")});

        link.inject(rtu("0103040001000a"));
        QCOMPARE(link.sent.last(), rtu("010600050007")); // the first write, ahead of the read
        link.inject(rtu("010600050007"));
        QCOMPARE(link.sent.last(), rtu("01050001ff00"));
        link.inject(rtu("01050001ff00"));
        QCOMPARE(link.sent.last(), rtu("0103000a0001"));
        link.inject(rtu("01030200ff"));
        QVERIFY(!master->busy());
        QCOMPARE(master->pending(), 0);
        QCOMPARE(results.list.size(), 4);
        for (const ModbusResult &result : std::as_const(results.list)) {
            QVERIFY(result.ok);
            QVERIFY(result.problem.isEmpty());
            QCOMPARE(result.master.data(), master);
        }
        QCOMPARE(results.list.at(0).message.value("hr1").toInt(), 10);
    }

    // A reply belongs to the request on the line by slave, function code and start (or echoed) address;
    // an exception names the device's code; anything else is left alone.
    void repliesPairBySlaveFunctionAndAddress()
    {
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus_tcp"), {}));
        ModbusMaster *master = link.modbusMaster();
        Results results;
        const QByteArray adu =
            master->enqueue(request(2, 3, 100, 2), 1000, ModbusMaster::Priority::Read, results.done());
        QCOMPARE(adu.mid(6), QByteArray::fromHex("0203006400 02"));
        const QByteArray tid = adu.left(2);
        const auto reply = [&tid](const char *pdu) {
            const QByteArray body = QByteArray::fromHex(pdu);
            return tid + QByteArray::fromHex("0000") + char(0) + char(body.size()) + body;
        };
        link.inject(reply("0103040001 0002")); // another slave
        link.inject(reply("0204040001 0002")); // another function code
        QVERIFY(results.list.isEmpty());
        link.inject(reply("0283 02"));
        QCOMPARE(results.list.size(), 1);
        QVERIFY(!results.list.at(0).ok);
        QVERIFY(!results.list.at(0).timedOut);
        QCOMPARE(results.list.at(0).problem, QStringLiteral("设备返回异常 02 非法数据地址"));
        QCOMPARE(modbusException(results.list.at(0).message), QStringLiteral("异常 02 非法数据地址"));

        // RTU names no transaction: the start address tells two reads apart, and a reply of another size
        // (no start) answers some other request.
        FakeLink serial;
        QVERIFY(serial.setParser(QStringLiteral("modbus"), {}));
        Results more;
        serial.modbusMaster()->enqueue(request(1, 1, 0, 3), 1000, ModbusMaster::Priority::Read, more.done());
        serial.inject(rtu("01010201ff")); // two bytes of coils for a read of three
        QVERIFY(more.list.isEmpty());
        serial.inject(rtu("018102")); // an exception names no address and still answers it
        QCOMPARE(more.list.size(), 1);
        QCOMPARE(more.list.at(0).problem, QStringLiteral("设备返回异常 02 非法数据地址"));
        const auto fc16 = CommandEncoder::modbusRequest(1, 16, 40, QStringLiteral("1"), QStringLiteral("uint16"),
                                                        CommandEncoder::registerOrders().first());
        QVERIFY(fc16);
        serial.modbusMaster()->enqueue(*fc16, 1000, ModbusMaster::Priority::Write, more.done());
        QCOMPARE(serial.sent.last(), rtu("0110002800010200 01"));
        serial.inject(rtu("011000290001")); // the echo of a write to 41
        QCOMPARE(more.list.size(), 1);
        serial.inject(rtu("011000280001"));
        QCOMPARE(more.list.size(), 2);
        QVERIFY(more.list.at(1).ok);
    }

    // A request without a reply times out and the next one goes out; a link going down ends every
    // request, the queued ones too, as timed out.
    void timeoutsAndDisconnects()
    {
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus"), {}));
        ModbusMaster *master = link.modbusMaster();
        Results results;
        master->enqueue(request(1, 3, 0, 1), 30, ModbusMaster::Priority::Read, results.done());
        master->enqueue(request(1, 3, 1, 1), 1000, ModbusMaster::Priority::Read, results.done());
        QTRY_COMPARE(results.list.size(), 1);
        QVERIFY(results.list.at(0).timedOut);
        QVERIFY(!results.list.at(0).cancelled);
        QCOMPARE(results.list.at(0).problem, QStringLiteral("无响应（30 ms 超时）"));
        QCOMPARE(link.sent.last(), rtu("010300010001"));

        master->enqueue(request(1, 3, 2, 1), 500, ModbusMaster::Priority::Read, results.done());
        QCOMPARE(master->pending(), 1);
        link.setConnected(false);
        QCOMPARE(results.list.size(), 3);
        for (int i = 1; i < 3; ++i) {
            QVERIFY(results.list.at(i).timedOut);
            QVERIFY(results.list.at(i).cancelled);
        }
        QCOMPARE(results.list.at(2).problem, QStringLiteral("无响应（500 ms 超时）"));
        QVERIFY(!master->busy());
        QCOMPARE(master->pending(), 0);
        QVERIFY(master->enqueue(request(1, 3, 0, 1), 1000, ModbusMaster::Priority::Read).isEmpty());
    }

    // The hub queues a Modbus command on links that parse Modbus and sends links that do not the RTU
    // frame right away; a queued command counts as accepted.
    void hubRoutesWritesAndUsesEachLinksFraming()
    {
        CommHub hub;
        FakeLink plc;
        QVERIFY(plc.setParser(QStringLiteral("modbus"), {}));
        FakeLink lines; // parses lines
        hub.addLink(&plc, QStringLiteral("PLC"));
        hub.addLink(&lines, QStringLiteral("Lines"));
        plc.modbusMaster()->enqueue(request(1, 3, 0, 1), 1000, ModbusMaster::Priority::Read);
        QList<QByteArray> sent;
        QCOMPARE(hub.sendModbus(request(1, 6, 2, 9), &sent), 2);
        QCOMPARE(sent, (QList<QByteArray>{rtu("010600020009"), rtu("010600020009")}));
        QCOMPARE(lines.sent, QList<QByteArray>{rtu("010600020009")});
        QCOMPARE(plc.sent, QList<QByteArray>{rtu("010300000001")}); // waits for the read's reply
        QCOMPARE(plc.modbusMaster()->pending(), 1);
        plc.inject(rtu("010302002a"));
        QCOMPARE(plc.sent.last(), rtu("010600020009"));

        QCOMPARE(hub.sendModbus(request(1, 3, 0, 1), nullptr, {QStringLiteral("PLC"), {}}), 1);
        QCOMPARE(plc.modbusMaster()->pending(), 1);
        QCOMPARE(lines.sent.size(), 1);
        hub.removeLink(&plc);
        hub.removeLink(&lines);
    }

    // Register bit writes execute FC03 read then FC06 write in place so queued writes to the same register
    // serialize without clobbering each other's bits, and errors abort before writing.
    void bitWritesReadModifyWriteSequentially()
    {
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus"), {}));
        ModbusMaster *master = link.modbusMaster();
        Results results;

        const ModbusRequest set0{1, 0x06, 10, 0, {}, 0, ModbusBitAction::Set};
        const ModbusRequest set2{1, 0x06, 10, 0, {}, 2, ModbusBitAction::Set};
        const ModbusRequest clear1{1, 0x06, 10, 0, {}, 1, ModbusBitAction::Clear};
        const ModbusRequest toggle3{1, 0x06, 10, 0, {}, 3, ModbusBitAction::Toggle};

        // Queue all 4 back-to-back while the first read is on the line.
        QCOMPARE(master->enqueue(set0, 1000, ModbusMaster::Priority::Write, results.done()), rtu("0103000a0001"));
        QVERIFY(!master->enqueue(set2, 1000, ModbusMaster::Priority::Write, results.done()).isEmpty());
        QVERIFY(!master->enqueue(clear1, 1000, ModbusMaster::Priority::Write, results.done()).isEmpty());
        QVERIFY(!master->enqueue(toggle3, 1000, ModbusMaster::Priority::Write, results.done()).isEmpty());
        QCOMPARE(link.sent.size(), 1);

        // Initial register value on device is 0x000A (bits 1 and 3 set).
        // 1. set bit 0 -> 0x000B
        link.inject(rtu("010302000a"));
        QCOMPARE(link.sent.last(), rtu("0106000a000b"));
        QCOMPARE(results.list.size(), 0); // not finished until FC06 echo
        link.inject(rtu("0106000a000b"));
        QCOMPARE(results.list.size(), 1);
        QVERIFY(results.list.last().ok);

        // 2. set bit 2 -> reads 0x000B, writes 0x000F
        QCOMPARE(link.sent.last(), rtu("0103000a0001"));
        link.inject(rtu("010302000b"));
        QCOMPARE(link.sent.last(), rtu("0106000a000f"));
        link.inject(rtu("0106000a000f"));
        QCOMPARE(results.list.size(), 2);
        QVERIFY(results.list.last().ok);

        // 3. clear bit 1 -> reads 0x000F, writes 0x000D
        QCOMPARE(link.sent.last(), rtu("0103000a0001"));
        link.inject(rtu("010302000f"));
        QCOMPARE(link.sent.last(), rtu("0106000a000d"));
        link.inject(rtu("0106000a000d"));
        QCOMPARE(results.list.size(), 3);
        QVERIFY(results.list.last().ok);

        // 4. toggle bit 3 -> reads 0x000D, writes 0x0005
        QCOMPARE(link.sent.last(), rtu("0103000a0001"));
        link.inject(rtu("010302000d"));
        QCOMPARE(link.sent.last(), rtu("0106000a0005"));
        link.inject(rtu("0106000a0005"));
        QCOMPARE(results.list.size(), 4);
        QVERIFY(results.list.last().ok);
        QVERIFY(!master->busy());

        // Exception during phase 1 (FC03) aborts without sending FC06, and next queued write still runs.
        master->enqueue(set0, 1000, ModbusMaster::Priority::Write, results.done());
        master->enqueue(request(1, 6, 11, 42), 1000, ModbusMaster::Priority::Write, results.done());
        QCOMPARE(link.sent.last(), rtu("0103000a0001"));
        link.inject(rtu("018302"));
        QCOMPARE(results.list.size(), 5);
        QVERIFY(!results.list.at(4).ok);
        QCOMPARE(results.list.at(4).problem, QStringLiteral("设备返回异常 02 非法数据地址"));
        QCOMPARE(link.sent.last(), rtu("0106000b002a"));
        link.inject(rtu("0106000b002a"));
        QCOMPARE(results.list.size(), 6);
        QVERIFY(results.list.at(5).ok);

        // Modbus TCP read-modify-write frames both FC03 and FC06 with distinct MBAP transaction IDs.
        FakeLink tcp;
        QVERIFY(tcp.setParser(QStringLiteral("modbus_tcp"), {}));
        Results tcpResults;
        const QByteArray readAdu =
            tcp.modbusMaster()->enqueue(ModbusRequest{1, 0x06, 10, 0, {}, 2, ModbusBitAction::Toggle},
                                        1000, ModbusMaster::Priority::Write, tcpResults.done());
        QCOMPARE(readAdu.mid(6), QByteArray::fromHex("0103000a0001"));
        const QByteArray tid1 = readAdu.left(2);
        tcp.inject(tid1 + QByteArray::fromHex("000000050103020001")); // hr10 = 0x0001 -> toggle bit 2 -> 0x0005
        const QByteArray writeAdu = tcp.sent.last();
        QCOMPARE(writeAdu.mid(6), QByteArray::fromHex("0106000a0005"));
        const QByteArray tid2 = writeAdu.left(2);
        QVERIFY(tid2 != tid1);
        tcp.inject(tid2 + QByteArray::fromHex("000000060106000a0005"));
        QCOMPARE(tcpResults.list.size(), 1);
        QVERIFY(tcpResults.list.first().ok);
    }

    // CommHub rejects register bit writes on non-Modbus links, delivers confirmed hr<addr> on FC06 ack,
    // and local ModbusSlave executes bit writes without clobbering other bits.
    void bitWritesOnHubAndLocalSlave()
    {
        CommHub hub;
        FakeLink plc;
        QVERIFY(plc.setParser(QStringLiteral("modbus"), {}));
        FakeLink lines;
        hub.addLink(&plc, QStringLiteral("PLC"));
        hub.addLink(&lines, QStringLiteral("Lines"));
        QSignalSpy units(&hub, &CommHub::unitReceived);
        QSignalSpy errors(&hub, &CommHub::linkError);

        const ModbusRequest set4{1, 0x06, 10, 0, {}, 4, ModbusBitAction::Set};
        QCOMPARE(hub.sendModbus(set4, nullptr, {QStringLiteral("Lines"), {}}), 0);
        QCOMPARE(errors.size(), 1);
        QVERIFY(lines.sent.isEmpty());

        QCOMPARE(hub.sendModbus(set4, nullptr, {QStringLiteral("PLC"), {}}), 1);
        QCOMPARE(plc.sent.last(), rtu("0103000a0001"));
        plc.inject(rtu("0103020001"));
        QCOMPARE(plc.sent.last(), rtu("0106000a0011"));
        plc.inject(rtu("0106000a0011"));
        bool sawConfirmed = false;
        for (const auto &call : units) {
            const auto msg = call.at(1).value<Message>();
            if (msg.value("fc").toInt() == 6 && msg.value("hr10").toInt() == 0x0011)
                sawConfirmed = true;
        }
        QVERIFY(sawConfirmed);

        ModbusSlave slave({1}, ModbusSlaveStore({{QStringLiteral("hr"), {0, 20}}}, QStringLiteral("hr10=5")));
        QVERIFY(slave.execute(ModbusRequest{1, 0x06, 10, 0, {}, 1, ModbusBitAction::Set}));
        QCOMPARE(slave.store().value(QStringLiteral("hr"), 10), quint16(7));
        QVERIFY(slave.execute(ModbusRequest{1, 0x06, 10, 0, {}, 2, ModbusBitAction::Toggle}));
        QCOMPARE(slave.store().value(QStringLiteral("hr"), 10), quint16(3));
        QVERIFY(slave.execute(ModbusRequest{1, 0x06, 10, 0, {}, 0, ModbusBitAction::Clear}));
        QCOMPARE(slave.store().value(QStringLiteral("hr"), 10), quint16(2));

        hub.removeLink(&plc);
        hub.removeLink(&lines);
    }

    // Timed-out RTU reads expire their pending slot so late replies cannot attach to a stale request,
    // and continuous noise does not grow the RTU slave request buffer without bound.
    void rtuTimeoutExpiresPendingAndSlaveNoiseIsBounded()
    {
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus"), {}));
        ModbusMaster master(&link);
        Results results;
        QVERIFY(!master.enqueue(request(1, 3, 100, 1), 30, ModbusMaster::Priority::Read, results.done()).isEmpty());
        QTRY_COMPARE(results.list.size(), 1);
        QVERIFY(results.list.first().timedOut);

        QSignalSpy messages(&link, &Link::messageReceived);
        link.inject(rtu("0103021234"));
        QCOMPARE(messages.size(), 1);
        QVERIFY(!messages.first().first().value<Message>().contains(QStringLiteral("hr100")));

        ModbusRtuRequestFramer framer;
        const QByteArray noise(4096, char(0xFF));
        QVERIFY(framer.frames(noise).isEmpty());
        const QByteArray validRead = rtu("0103000a0001");
        const auto decoded = framer.frames(validRead);
        QCOMPARE(decoded.size(), 1);
        QCOMPARE(decoded.first(), validRead);
    }
};

QTEST_GUILESS_MAIN(TestModbus)
#include "tst_modbus.moc"
