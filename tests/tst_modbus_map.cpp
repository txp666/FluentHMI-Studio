#include "core/binding.h"
#include "core/command_encoder.h"
#include "core/modbus_map.h"
#include "core/project.h"
#include "core/project_logic.h"
#include "core/xlsx_reader.h"

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QTemporaryDir>
#include <QtCore/QtEndian>
#include <QtTest/QtTest>

#include <algorithm>
#include <limits>

using namespace fhmi;

namespace {
ModbusMapPoint point(QString key, QString name, int address)
{
    ModbusMapPoint p;
    p.key = key;
    p.name = name;
    p.address = address;
    return p;
}

QString fixture(const QString &name) { return QStringLiteral(FHMI_TEST_DATA_DIR "/modbus-map-") + name + ".xlsx"; }
} // namespace

class TestModbusMap : public QObject
{
    Q_OBJECT
  private slots:
    void workbook_data()
    {
        QTest::addColumn<QString>("compression");
        QTest::newRow("ZIP stored") << QStringLiteral("stored");
        // The workbook, shared strings and worksheets use RFC 1951 BTYPE 00, 01 and 10 respectively.
        QTest::newRow("ZIP raw deflate") << QStringLiteral("deflated");
    }

    void workbook()
    {
        QFETCH(QString, compression);
        QString error;
        const auto sheets = XlsxReader::load(fixture(compression), &error);
        QVERIFY2(sheets, qPrintable(error));
        QCOMPARE(sheets->size(), 2);
        const auto &first = sheets->first();
        QCOMPARE(first.name, QStringLiteral("温控仪"));
        QCOMPARE(first.rows.size(), 5);
        QCOMPARE(first.rows.at(0), (QStringList{"名称", "", "泵温度"}));
        QCOMPARE(first.rows.at(1).size(), 28);
        QCOMPARE(first.rows.at(1).at(4), QStringLiteral("水泵"));
        QCOMPARE(first.rows.at(1).at(26), QStringLiteral("TRUE"));
        QCOMPARE(first.rows.at(1).at(27), QStringLiteral("ok"));
        QVERIFY(first.rows.at(2).isEmpty());
        QCOMPARE(first.rows.at(4), (QStringList{"", "", "-12.5"}));
        QCOMPARE(sheets->last().name, QStringLiteral("Points"));
        const auto map = ModbusTable::load(fixture(compression), {}, &error, 1);
        QVERIFY2(map, qPrintable(error));
        QCOMPARE(map->points.size(), 1);
        QCOMPARE(map->points.first().name, QStringLiteral("泵温度"));
        QCOMPARE(map->points.first().address, 0);
        QVERIFY(!ModbusTable::load(fixture(compression), {}, &error, 2));
    }

    void workbookRejectsDamagedParts()
    {
        for (const auto &name : QStringList{"stored", "deflated"}) {
            QFile file(fixture(name));
            QVERIFY(file.open(QIODevice::ReadOnly));
            const auto bytes = file.readAll();
            auto changed = bytes;
            const auto central =
                changed.indexOf(QByteArray::fromHex("504b0102"), changed.indexOf(QByteArray::fromHex("504b0102")) + 1);
            QVERIFY(central >= 0);
            const auto pos = bytes.indexOf("xl/workbook.xml", central) - 46;
            QVERIFY(pos > central);
            const auto local = qFromLittleEndian<quint32>(bytes.constData() + pos + 42);
            const auto payload = local + 30 + QByteArray("xl/workbook.xml").size();
            changed[payload + 12] ^= 1;
            QString error;
            QVERIFY(!XlsxReader::parse(changed, &error));
            QVERIFY(!error.isEmpty());
            changed = bytes;
            qToLittleEndian<quint32>(64 * 1024 * 1024 + 1, changed.data() + pos + 24);
            qToLittleEndian<quint32>(64 * 1024 * 1024 + 1, changed.data() + local + 22);
            QVERIFY(!XlsxReader::parse(changed));
            changed = bytes;
            qToLittleEndian<quint32>(0xfffffff0, changed.data() + pos + 42);
            QVERIFY(!XlsxReader::parse(changed));
            QVERIFY(!XlsxReader::parse(bytes.chopped(3)));
        }
    }

    void addressNotation()
    {
        using Base = ModbusAddressBase;
        struct Example
        {
            QString text, area;
            int address, bit;
            Base base = Base::Auto;
        };
        const QList<Example> examples = {{"40001", "hr", 0, -1},
                                         {"400101", "hr", 100, -1},
                                         {"30002", "ir", 1, -1},
                                         {"00005", "co", 4, -1},
                                         {"10003", "di", 2, -1},
                                         {"000001", "co", 0, -1},
                                         {"100001", "di", 0, -1},
                                         {"300001", "ir", 0, -1},
                                         {"465536", "hr", 65535, -1, Base::Modicon},
                                         {"0x0064", "hr", 100, -1},
                                         {"0064H", "hr", 100, -1},
                                         {"HR100", "hr", 100, -1},
                                         {"4x0100", "hr", 99, -1},
                                         {"IR20", "ir", 20, -1},
                                         {"CO3", "co", 3, -1},
                                         {"DI5", "di", 5, -1},
                                         {"40011.3", "hr", 10, 3},
                                         {"HR10.3", "hr", 10, 3},
                                         {"100:5", "hr", 100, 5},
                                         {"100.bit2", "hr", 100, 2},
                                         {"100", "hr", 99, -1, Base::OneBased},
                                         {"40001", "hr", 40001, -1, Base::ZeroBased},
                                         {"40001", "hr", 40000, -1, Base::OneBased}};
        for (const auto &ex : examples) {
            const auto result = parseModbusMapAddress(ex.text, {}, ex.base);
            QVERIFY2(result, qPrintable(ex.text));
            QCOMPARE(result->area, ex.area);
            QCOMPARE(result->address, ex.address);
            QCOMPARE(result->bit, ex.bit);
        }
        QCOMPARE(parseModbusMapAddress("0x0064")->preview(), QStringLiteral("HR 100 (0x0064)"));
        QCOMPARE(parseModbusMapAddress("40011.2")->preview(), QStringLiteral("HR 10.2"));
        QVERIFY(!parseModbusMapAddress("0", {}, Base::OneBased));
        QVERIFY(!parseModbusMapAddress("465537"));
        QVERIFY(!parseModbusMapAddress("CO2.0"));
        QVERIFY(!parseModbusMapAddress("HR5.16"));
        QVERIFY(!parseModbusMapAddress("30001", "hr"));
        QVERIFY(!parseModbusMapAddress("65536"));
        QVERIFY(!parseModbusMapAddress("-1"));
    }

    void textTables()
    {
        QString error;
        const auto tsv =
            QStringLiteral("\n变频器点表\n\n参数名称\t寄存器地址\t功能码\tFormat\t精度\tOffset\t读写\t状态映射\t说明\n"
                           "电机\t40001\tFC03\tuint16\t10\t-40\tR/W\t0:OFF, 1:ON\t\"drive, rev \"\"B\"\"\nline 2\"\n")
                .toUtf8();
        ModbusTableOptions options;
        for (const auto mode : {ModbusScaleMode::Multiply, ModbusScaleMode::Divide}) {
            options.scaleMode = mode;
            const auto map = ModbusTable::parse(tsv, options, &error);
            QVERIFY2(map, qPrintable(error));
            const auto &p = map->points.first();
            QCOMPARE(p.key, QStringLiteral("电机"));
            QCOMPARE(p.scale, mode == ModbusScaleMode::Multiply ? 10.0 : 0.1);
            QCOMPARE(p.offset, -40.0);
            QCOMPARE(p.access, ModbusAccess::ReadWrite);
            QCOMPARE(map->enums.value(p.enumTable), QStringLiteral("0=OFF\n1=ON"));
            QCOMPARE(p.description, QStringLiteral("drive, rev \"B\"\nline 2"));
        }
        const auto csv =
            ModbusTable::parse("Tag;Offset;Bias;Enum\r\nval;100;-3;\"0=停机; 1=运行; 2=故障\"\r\n", {}, &error);
        QVERIFY2(csv, qPrintable(error));
        QCOMPARE(csv->points.first().address, 100);
        QCOMPARE(csv->points.first().offset, -3.0);
        QCOMPARE(csv->enums.value(csv->points.first().enumTable), QStringLiteral("0=停机\n1=运行\n2=故障"));
        // GBK: 名称,地址 / 温度,40001.
        const auto gbk =
            ModbusTable::parse(QByteArray::fromHex("c3fbb3c62cb5d8d6b70d0acec2b6c82c34303030310d0a"), {}, &error);
        QVERIFY2(gbk, qPrintable(error));
        QCOMPARE(gbk->points.first().name, QStringLiteral("温度"));

        options.columns = {{"name", 2}, {"address", 0}};
        options.firstDataRow = 0;
        const auto mapped = ModbusTable::parse("0064H\tignored\tvalue", options, &error);
        QVERIFY2(mapped, qPrintable(error));
        QCOMPARE(mapped->points.first().name, QStringLiteral("value"));
        QCOMPARE(mapped->points.first().address, 100);
        const auto banners = QByteArray("Vendor\n\n").repeated(9);
        QVERIFY(ModbusTable::parse(banners + "Tag,Reg\nA,0"));
        QVERIFY(!ModbusTable::parse("Vendor\n" + banners + "Tag,Reg\nA,0"));
        QVERIFY(!ModbusTable::parse("Tag,Reg\n\"unterminated,42"));
        QVERIFY(!ModbusTable::parse("Name,Reg,Scale\nX,0,0", {}));
    }

    void validationAtImportBoundary()
    {
        const QJsonObject defaults{{"schema", "fluenthmi.modbus-map/v1"}};
        for (const auto &fields : QList<QJsonObject>{{{"address", 1.5}},
                                                     {{"address", "001"}},
                                                     {{"bit", 16}},
                                                     {{"bit", 0}, {"dataType", "uint16"}},
                                                     {{"area", "co"}, {"bit", 0}},
                                                     {{"area", "cc"}},
                                                     {{"area", "ir"}, {"access", "RW"}},
                                                     {{"dataType", "int64"}, {"address", 65535}},
                                                     {{"scale", 0}},
                                                     {{"regOrder", "XY"}},
                                                     {{"access", "other"}},
                                                     {{"defaultValue", "25.3"}},
                                                     {{"min", 5}, {"max", -1}},
                                                     {{"decimals", 7}},
                                                     {{"enumTable", "missing"}},
                                                     {{"pollMs", -1}}}) {
            QJsonObject p{{"key", "temp"}, {"name", "Temp"}, {"address", 0}};
            for (auto it = fields.begin(); it != fields.end(); ++it)
                p.insert(it.key(), it.value());
            auto doc = defaults;
            doc.insert("points", QJsonArray{p});
            QString error;
            QVERIFY(!ModbusMap::fromJson(doc, &error));
            QVERIFY(!error.isEmpty());
        }
        ModbusMap empty;
        empty.enums.insert("spare", "1=On");
        const auto csv = ModbusTable::parse(empty.toCsv());
        QVERIFY(csv);
        QCOMPARE(csv->toJson(), empty.toJson());
        ModbusTableOptions division;
        division.scaleMode = ModbusScaleMode::Divide;
        QVERIFY(!ModbusTable::parse("Name,Reg,Scale\nx,4,0", division));
    }

    void serialization()
    {
        QString error;
        ModbusMap map;
        map.device = {"Drive", "ACME", 7, "LE", 200, 12};
        auto p = point("Motor", "电机", 40001);
        p.regOrder = "BA DC";
        p.group = " Motors ";
        p.dataType = "int32";
        p.access = ModbusAccess::ReadWrite;
        p.writeFunction = 16;
        p.scale = 0.03125;
        p.offset = -40;
        p.unit = "°C";
        p.pollMs = 70;
        p.decimals = 2;
        p.enumTable = "state";
        p.defaultValue = 12.5;
        p.min = -40;
        p.max = 100;
        p.description = "first \"line\", pressure;\r\nsecond line";
        map.points = {p, point("Other", "Other", 65535)};
        map.enums = {{"state", "0=停机|#808080\n1=运行|#008040"}, {"unused", "9=Other"}};
        auto json = map.toJson();
        QCOMPARE(json.value("schema").toString(), QStringLiteral("fluenthmi.modbus-map/v1"));
        QCOMPARE(json.value("device").toObject().value("defaultRegOrder").toString(), QStringLiteral("CD AB"));
        const auto csv = map.toCsv();
        QVERIFY(csv.startsWith(QByteArray::fromHex("efbbbf")));
        const auto pasted = ModbusTable::parse(csv, {}, &error);
        QVERIFY2(pasted, qPrintable(error));
        QCOMPARE(pasted->toJson(), json);
        QTemporaryDir dir;
        const auto file = dir.filePath("drive.mbmap.json"), csvFile = dir.filePath("drive.csv");
        QVERIFY2(map.save(file, &error), qPrintable(error));
        QVERIFY2(map.saveCsv(csvFile, &error), qPrintable(error));
        const auto savedMap = ModbusMap::load(file, &error);
        QVERIFY2(savedMap, qPrintable(error));
        QCOMPARE(savedMap->toJson(), json);
        const auto savedCsv = ModbusTable::load(csvFile, {}, &error);
        QVERIFY2(savedCsv, qPrintable(error));
        QCOMPARE(savedCsv->toJson(), json);
        auto tables = json.value("enums").toObject();
        tables.insert("state", QJsonObject{{"0", "停机|#808080"}, {"1", "运行|#008040"}});
        json.insert("enums", tables);
        const auto objectEnums = ModbusMap::fromJson(json, &error);
        QVERIFY2(objectEnums, qPrintable(error));
        QCOMPARE(objectEnums->enums, map.enums);
        const auto orders = CommandEncoder::registerOrders();
        const QStringList codes{"AB CD", "CD AB", "BA DC", "DC BA"};
        for (int i = 0; i < orders.size(); ++i) {
            QCOMPARE(modbusMapRegOrder(codes[i]), orders[i]);
            QCOMPARE(modbusMapOrderCode(orders[i]), codes[i]);
        }
        QCOMPARE(modbusMapRegOrder(u"BE"), orders[0]);
        json.insert("schema", "unknown");
        QVERIFY(!ModbusMap::fromJson(json));
    }

    void diagnostics()
    {
        auto a = point("a", "A", 16), b = point("b", "B", 16);
        a.bit = 0;
        b.bit = 15;
        a.dataType = b.dataType = "bool";
        ModbusMap map;
        map.points = {a, b};
        QVERIFY(map.validate());
        map.points[1].bit = 0;
        QVERIFY(!map.validate());
        a = point("a", "A", 16);
        b.bit = -1;
        b.address = 13;
        b.dataType = "uint64";
        map.points = {a, b};
        QVERIFY(!map.validate());
        std::reverse(map.points.begin(), map.points.end());
        QVERIFY(!map.validate());
        map.points[1].area = "ir";
        QVERIFY(map.validate());
        b.address = 65533;
        map.points = {b};
        QVERIFY(!map.validate());
        b.address = 0;
        for (const auto &area : QStringList{"ir", "di"}) {
            b.area = area;
            b.dataType = area == u"di" ? "bool" : "uint16";
            b.access = ModbusAccess::ReadWrite;
            map.points = {b};
            QVERIFY(!map.validate());
        }
        b = point("b", "B", 0);
        b.writeFunction = 5;
        map.points = {b};
        QVERIFY(!map.validate());
        b.writeFunction = 6;
        b.dataType = "int32";
        map.points = {b};
        QVERIFY(!map.validate());
        b.writeFunction = 16;
        map.points = {b};
        QVERIFY(map.validate());
        for (double scale : {0., std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
            map.points[0].scale = scale;
            QVERIFY(!map.validate());
        }
        map.points = {b, b};
        const auto issues = map.diagnose();
        QSet<QString> fields;
        for (const auto &issue : issues) {
            QCOMPARE(issue.pointIndex, 1);
            fields.insert(issue.field);
        }
        QCOMPARE(fields, (QSet<QString>{"key", "name", "address"}));
        map.points.clear();
        map.device.defaultSlave = 248;
        map.device.defaultPollMs = 19;
        map.device.maxGapRegisters = 121;
        QCOMPARE(map.diagnose().size(), 3);
    }

    void identityIsReservedBeforeAdoptingLegacyPoints()
    {
        ModbusMap map;
        map.points = {point("first", "Legacy", 0), point("second", "Second", 1)};
        Project project;
        const DataRoute route{"link", "peer"};
        QVERIFY(applyModbusPointSync(project, map, route));
        // A new point takes both the old name and location of a point that moved later in the import.
        map.points = {point("new", "Legacy", 0), point("first", "Moved", 4), point("second", "Second", 1)};
        auto plan = planModbusPointSync(project, map, route);
        QVERIFY(plan);
        QCOMPARE(plan->changes[0].action, ModbusSyncAction::Create);
        QCOMPARE(plan->changes[1].projectIndex, 0);
        QCOMPARE(plan->changes[1].point.value("name").toString(), QStringLiteral("Legacy"));
        QCOMPARE(plan->changes[2].action, ModbusSyncAction::SkipUnchanged);
        QVERIFY(applyModbusPointSync(project, map, route));
        const DataRoute peer{"link", "other"};
        QVERIFY(applyModbusPointSync(project, map, peer));
        QCOMPARE(project.logic.value("points").toArray().size(), 6);
        plan = planModbusPointSync(project, map, peer);
        for (const auto &change : plan->changes)
            QCOMPARE(change.action, ModbusSyncAction::SkipUnchanged);
        QCOMPARE(extractModbusMapFromProject(project, route)->points.size(), 3);
    }

    void mbmapRegisterMap()
    {
        const auto doc = QJsonDocument::fromJson(R"({
            "mbmap": 2, "vendor": "Example Corp", "model": "EM-100", "unit_id": 3,
            "byte_order": "big", "word_order": "big", "address_base": 0,
            "enums": {"relay": {"0": "Open", "1": "Closed"}},
            "registers": [
                {"name": "Voltage", "group": "Measurements", "area": "input", "address": 0,
                 "type": "float32", "unit": "V", "description": "RMS voltage"},
                {"name": "Frequency", "area": "input", "address": 70, "type": "uint16",
                 "scale": 0.01, "offset": 1.5, "unit": "Hz"},
                {"name": "Energy", "area": "holding", "address": 256, "type": "uint32",
                 "word_order": "little", "access": "RW", "write_min": 0, "write_max": 100},
                {"name": "Relay", "area": "holding", "address": 512, "type": "bool", "bit": 3,
                 "enum": "relay"},
                {"name": "Mode", "area": "holding", "address": 600, "type": "uint16",
                 "enum": {"0": "Off", "1": "On"}},
                {"name": "Reset", "area": "coil", "address": 0, "type": "bool", "access": "W"},
                {"name": "Door", "area": "discrete", "address": 2, "type": "bool"}
            ]})");
        QString error;
        const auto map = ModbusMap::fromJson(doc.object(), &error);
        QVERIFY2(map, qPrintable(error));
        QCOMPARE(map->device.name, QStringLiteral("EM-100"));
        QCOMPARE(map->device.vendor, QStringLiteral("Example Corp"));
        QCOMPARE(map->device.defaultSlave, 3);
        QCOMPARE(modbusMapOrderCode(map->device.defaultRegOrder), QStringLiteral("AB CD"));
        QCOMPARE(map->points.size(), 7);

        const auto &voltage = map->points[0];
        QCOMPARE(voltage.key, QStringLiteral("voltage"));
        QCOMPARE(voltage.area, QStringLiteral("ir"));
        QCOMPARE(voltage.dataType, QStringLiteral("float32"));
        QCOMPARE(voltage.unit, QStringLiteral("V"));
        QCOMPARE(voltage.group, QStringLiteral("Measurements"));
        QCOMPARE(map->points[1].scale, 0.01);
        QCOMPARE(map->points[1].offset, 1.5);

        const auto &energy = map->points[2];
        QCOMPARE(energy.access, ModbusAccess::ReadWrite);
        QCOMPARE(modbusMapOrderCode(energy.regOrder), QStringLiteral("CD AB"));
        QCOMPARE(*energy.min, 0.0);
        QCOMPARE(*energy.max, 100.0);

        const auto &relay = map->points[3];
        QCOMPARE(relay.bit, 3);
        QCOMPARE(relay.dataType, QStringLiteral("bool"));
        QCOMPARE(relay.enumTable, QStringLiteral("relay"));
        QCOMPARE(map->enums.value("relay"), QStringLiteral("0=Open\n1=Closed"));
        QCOMPARE(map->points[4].enumTable, QStringLiteral("Mode"));
        QCOMPARE(map->enums.value("Mode"), QStringLiteral("0=Off\n1=On"));
        QCOMPARE(map->points[5].area, QStringLiteral("co"));
        QCOMPARE(map->points[5].access, ModbusAccess::WriteOnly);
        QCOMPARE(map->points[6].area, QStringLiteral("di"));
        QVERIFY(map->validate(&error));
    }

    void mbmapAddressBaseOrderAndDuplicates()
    {
        const auto doc = QJsonDocument::fromJson(R"({
            "mbmap": 2, "address_base": 1, "byte_order": "little", "word_order": "little",
            "registers": [
                {"name": "Value", "area": "holding", "address": 1, "type": "int32"},
                {"name": "Value", "area": "holding", "address": 3, "type": "int32", "byte_order": "big",
                 "word_order": "big"}
            ]})");
        const auto map = ModbusMap::fromJson(doc.object());
        QVERIFY(map);
        QCOMPARE(modbusMapOrderCode(map->device.defaultRegOrder), QStringLiteral("DC BA"));
        QCOMPARE(map->points[0].address, 0);
        QCOMPARE(map->points[0].regOrder, QString());
        QCOMPARE(modbusMapOrderCode(map->points[1].regOrder), QStringLiteral("AB CD"));
        QCOMPARE(map->points[1].address, 2);
        QCOMPARE(map->points[1].name, QStringLiteral("Value (3)"));
        QCOMPARE(map->points[1].key, QStringLiteral("value_3"));
    }

    void mbmapWhatHasNoEquivalent()
    {
        const auto doc = QJsonDocument::fromJson(R"({
            "mbmap": 2,
            "enums": {"bad": {"0": "a|b"}},
            "registers": [
                {"name": "Text", "area": "holding", "address": 0, "type": "string", "length": 8},
                {"name": "Field", "area": "holding", "address": 10, "type": "uint16", "bit": 4, "bits": 4},
                {"name": "Power", "area": "holding", "address": 11, "type": "int16", "scale_factor": "W_SF"},
                {"name": "Swapped", "area": "holding", "address": 12, "type": "uint16", "byte_order": "little"},
                {"name": "Label", "area": "holding", "address": 13, "type": "uint16", "enum": "bad"},
                {"name": "Good", "area": "input", "address": 20, "type": "uint16"}
            ]})");

        // Loading an attachment leaves them out.
        const auto strict = ModbusMap::fromJson(doc.object());
        QVERIFY(strict);
        QCOMPARE(strict->points.size(), 1);
        QCOMPARE(strict->points[0].name, QStringLiteral("Good"));

        // The preview keeps the rows, so its row numbers match the source.
        QList<ModbusMapIssue> issues;
        const auto preview = ModbusMap::fromJson(doc.object(), nullptr, &issues);
        QVERIFY(preview);
        QCOMPARE(preview->points.size(), 6);
        QCOMPARE(issues.size(), 5);
        QCOMPARE(issues[0].pointIndex, qsizetype(0));
        QCOMPARE(issues[4].pointIndex, qsizetype(4));
        for (const auto &issue : issues)
            QVERIFY(issue.unsupported);
        QCOMPARE(preview->diagnose(issues).size(), 5);
    }

    void mbmapMalformedFilesFailInsteadOfLosingRows()
    {
        const auto load = [](const char *registers, QList<ModbusMapIssue> *issues = nullptr, QString *error = nullptr) {
            const auto text = QByteArray(R"({"mbmap": 2, "registers": [)") + registers + "]}";
            return ModbusMap::fromJson(QJsonDocument::fromJson(text).object(), error, issues);
        };
        const char *bad[] = {
            R"(5)",
            R"({"name": "", "area": "holding", "address": 0, "type": "uint16"})",
            R"({"name": "A", "area": "nope", "address": 0, "type": "uint16"})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "nope"})",
            R"({"name": "A", "area": "holding", "address": 1.5, "type": "uint16"})",
            R"({"name": "A", "area": "holding", "address": 70000, "type": "uint16"})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "access": "X"})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "scale": 0})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "write_min": 5, "write_max": 1})",
            R"({"name": "A", "area": "input", "address": 0, "type": "uint16", "access": "RW"})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "byte_order": "middle"})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint32", "bit": 1})",
            R"({"name": "A", "area": "coil", "address": 0, "type": "uint16"})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "bit": 0, "bits": 0})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "bits": 4})",
            R"({"name": "A", "area": "coil", "address": 0, "type": "bool", "bit": 1})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "bit": 0, "bits": 2, "scale": 0})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "string"})",
            R"({"name": "A", "area": "holding", "address": 65530, "type": "string", "length": 8})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "scale_factor": 5})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "byte_order": "little", "access": "X"})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "enum": "missing"})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "enum": {}})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "enum": {"1": "a", "0x1": "b"}})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "enum": 3})",
            R"({"name": "A", "area": "holding", "address": 0, "type": "uint16", "unit": 5})",
        };
        for (const auto *registers : bad) {
            QString error;
            QVERIFY2(!load(registers, nullptr, &error), registers);
            QVERIFY(!error.isEmpty());
            QList<ModbusMapIssue> issues;
            QVERIFY2(load(registers, &issues), registers); // The preview keeps the row and names the problem.
            QCOMPARE(issues.size(), 1);
            QVERIFY2(!issues[0].unsupported, registers);
        }
        QVERIFY(!ModbusMap::fromJson(QJsonDocument::fromJson(R"({"mbmap": 2, "address_base": "1", "registers": []})").object()));
        QVERIFY(!ModbusMap::fromJson(QJsonDocument::fromJson(R"({"mbmap": 2, "address_base": 2, "registers": []})").object()));
        QVERIFY(!ModbusMap::fromJson(QJsonDocument::fromJson(R"({"mbmap": 2, "word_order": "x", "registers": []})").object()));
        QVERIFY(!ModbusMap::fromJson(QJsonDocument::fromJson(R"({"mbmap": 2, "enums": [], "registers": []})").object()));
    }

    void mbmapHexIntegersAndEnumKeys()
    {
        const auto doc = QJsonDocument::fromJson(R"({
            "mbmap": 2, "address_base": 1,
            "enums": {"status": {"0x10": "Run", "0xFFFFFFFFFFFFFFFF": "Unimplemented", "-1": "Fault"}},
            "registers": [
                {"name": "Status", "area": "holding", "address": "0x0100", "type": "uint16", "enum": "status"},
                {"name": "Mode", "area": "holding", "address": 258, "type": "uint16", "enum": {"0x1": "On"}}
            ]})");
        QString error;
        const auto map = ModbusMap::fromJson(doc.object(), &error);
        QVERIFY2(map, qPrintable(error));
        QCOMPARE(map->points[0].address, 255);
        QCOMPARE(map->points[1].address, 257);
        const auto status = map->enums.value("status");
        QVERIFY(status.contains(QStringLiteral("16=Run")));
        QVERIFY(status.contains(QStringLiteral("18446744073709551615=Unimplemented")));
        QVERIFY(status.contains(QStringLiteral("-1=Fault")));
        QCOMPARE(map->enums.value("Mode"), QStringLiteral("1=On"));
    }

    void mbmapWholeRegisterAndItsBitsCoexist()
    {
        const auto doc = QJsonDocument::fromJson(R"({
            "mbmap": 2,
            "registers": [
                {"name": "Status word", "area": "holding", "address": 0, "type": "uint16"},
                {"name": "Running", "area": "holding", "address": 0, "type": "bool", "bit": 0},
                {"name": "Fault", "area": "holding", "address": 0, "type": "bool", "bit": 1},
                {"name": "Running again", "area": "holding", "address": 0, "type": "bool", "bit": 0}
            ]})");
        QList<ModbusMapIssue> issues;
        const auto preview = ModbusMap::fromJson(doc.object(), nullptr, &issues);
        QVERIFY(preview);
        QVERIFY(issues.isEmpty());
        const auto problems = preview->diagnose();
        QCOMPARE(problems.size(), 1); // Only the second point on bit 0 overlaps.
        QCOMPARE(problems[0].pointIndex, qsizetype(3));
    }

    void mbmapNamesAreTrimmedAndRowsWithProblemsClaimNothing()
    {
        const auto doc = QJsonDocument::fromJson(R"({
            "mbmap": 2,
            "registers": [
                {"name": "Text", "area": "holding", "address": 0, "type": "string", "length": 4},
                {"name": "Text", "area": "holding", "address": 8, "type": "uint16"},
                {"name": "Level ", "area": "holding", "address": 9, "type": "uint16"},
                {"name": "Level", "area": "holding", "address": 10, "type": "uint16"}
            ]})");
        const auto map = ModbusMap::fromJson(doc.object());
        QVERIFY(map);
        QCOMPARE(map->points.size(), 3);
        QCOMPARE(map->points[0].name, QStringLiteral("Text")); // Not "Text (8)": the string row claimed nothing.
        QCOMPARE(map->points[1].name, QStringLiteral("Level"));
        QCOMPARE(map->points[2].name, QStringLiteral("Level (10)"));
    }

    void mbmapRefusesOtherVersionsAndLeavesFluentHmiFilesAlone()
    {
        QString error;
        QVERIFY(!ModbusMap::fromJson(QJsonDocument::fromJson(R"({"mbmap": 1, "registers": []})").object(), &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!ModbusMap::fromJson(QJsonDocument::fromJson(R"({"mbmap": 2})").object(), &error));

        ModbusMap own;
        own.points.append(point("temperature", "Temperature", 10));
        const auto reread = ModbusMap::fromJson(own.toJson(), &error);
        QVERIFY2(reread, qPrintable(error));
        QCOMPARE(reread->points.size(), 1);
    }

    void incrementalSync()
    {
        const DataRoute route{"plc", {}};
        ModbusMap map;
        auto p = point("drive.temp", "Temperature", 10);
        p.access = ModbusAccess::ReadWrite;
        p.scale = 0.1;
        p.offset = -40;
        p.enumTable = "state";
        map.points = {p};
        map.enums = {{"state", "0=Idle"}};
        Project project;
        project.widgets = {QJsonObject{{"id", "plc"},
                                       {"type", "TcpConfigCard"},
                                       {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}}}},
                           QJsonObject{{"id", "label"},
                                       {"type", "Label"},
                                       {"binding", QJsonObject{{"parseMode", ParseMode::DataPoint}, {"key", p.name}}}}};
        const auto alarms = QJsonArray{QJsonObject{{"id", "Hot"}, {"condition", "T['Temperature'] > 50"}}};
        const auto rules = QJsonArray{QJsonObject{
            {"name", "Reset"},
            {"trigger", "startup"},
            {"actions", QJsonArray{QJsonObject{{"kind", "writePoint"}, {"target", p.name}, {"expression", "25.3"}}}}}};
        project.logic = {{"alarms", alarms}, {"rules", rules}};
        const auto widgets = project.widgets;
        QString error;
        auto plan = planModbusPointSync(project, map, route, &error);
        QVERIFY2(plan, qPrintable(error));
        QCOMPARE(plan->changes.first().action, ModbusSyncAction::Create);
        QVERIFY(applyModbusPointSync(project, map, route, &error));
        auto existing = findDataPoint(project.logic, p.name);
        existing.insert("staleAfterMs", 1000);
        auto binding = existing.value("binding").toObject();
        binding.insert("mbFcFilter", 3);
        existing.insert("binding", binding);
        project.logic.insert("points", QJsonArray{existing});
        p.name = "Revised name";
        p.address = 12;
        p.unit = "°C";
        p.group = "Drive";
        p.pollMs = 75000;
        p.defaultValue = 20;
        p.description = "temperature";
        p.writeFunction = 16;
        map.points = {p, point("drive.other", "Other", 15)};
        map.enums["state"] = "0=Idle\n1=Running";
        plan = planModbusPointSync(project, map, route);
        QCOMPARE(plan->changes[0].action, ModbusSyncAction::Update);
        QCOMPARE(plan->changes[1].action, ModbusSyncAction::Create);
        QVERIFY(applyModbusPointSync(project, map, route));
        const auto updated = findDataPoint(project.logic, "Temperature");
        QCOMPARE(updated.value("binding").toObject().value("mbRegIndex").toInt(), 12);
        QCOMPARE(updated.value("binding").toObject().value("mbFcFilter").toInt(), 3);
        QCOMPARE(updated.value("staleAfterMs").toInt(), 1000);
        QCOMPARE(project.logic.value("alarms").toArray(), alarms);
        QCOMPARE(project.logic.value("rules").toArray(), rules);
        QCOMPARE(project.widgets, widgets);
        QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));
        auto stable = project.toJson();
        plan = planModbusPointSync(project, map, route);
        QVERIFY(plan->enumUpdates.isEmpty());
        for (const auto &change : plan->changes)
            QCOMPARE(change.action, ModbusSyncAction::SkipUnchanged);
        QVERIFY(applyModbusPointSync(project, map, route));
        QCOMPARE(project.toJson(), stable);
        project.enumTables.insert("unrelated", "1=Elsewhere");
        const auto extracted = extractModbusMapFromProject(project, route, &error);
        QVERIFY2(extracted, qPrintable(error));
        QCOMPARE(extracted->points[0].name, QStringLiteral("Temperature"));
        QCOMPARE(extracted->points[0].scale, p.scale);
        QCOMPARE(extracted->points[0].writeFunction, 16);
        QCOMPARE(extracted->points[0].pollMs, 75000);
        QCOMPARE(extracted->enums, map.enums);
        QCOMPARE(extractModbusMapFromProject(project, {"plc", "other"})->points.size(), 0);
        // Name and wire address also adopt existing legacy points with no corresponding map key.
        map.points[0].key = "new";
        map.points[0].name = "Temperature";
        map.points[0].address = 99;
        map.points[1].name = "New label";
        map.points[1].key = "other.key";
        plan = planModbusPointSync(project, map, route);
        QCOMPARE(plan->changes[0].projectIndex, 0);
        QCOMPARE(plan->changes[1].projectIndex, 1);
        QCOMPARE(plan->changes[1].point.value("name").toString(), QStringLiteral("Other"));
        stable = project.toJson();
        map.points[1].address = 99;
        QVERIFY(!applyModbusPointSync(project, map, route, &error));
        QCOMPARE(project.toJson(), stable);
    }
};

QTEST_APPLESS_MAIN(TestModbusMap)
#include "tst_modbus_map.moc"
