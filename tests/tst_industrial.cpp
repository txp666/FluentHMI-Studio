#include "core/i18n.h"
#include "core/industrial_catalog.h"
#include "core/project.h"
#include "core/project_diagnostics.h"
#include "core/project_logic.h"
#include "designer/canvas_item.h"
#include "designer/design_scene.h"
#include "designer/property_editor.h"
#include "designer/widget_palette.h"
#include "runtime/hmi_widget.h"
#include "runtime/runtime_context.h"
#include "runtime/runtime_surface.h"
#include "runtime/widgets/digital_timing_widget.h"
#include "runtime/modbus_poller.h"
#include "runtime/widgets/industrial_widget.h"
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QTemporaryDir>
#include <QtTest/QtTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QTreeWidget>

using namespace fhmi;

class TestIndustrial : public QObject
{
    Q_OBJECT
  private slots:

    void batteryThresholdsAndTextLockPreserveLegacyDefaults()
    {
        std::unique_ptr<HmiWidget> base(createHmiWidget("TractionBattery", {}));
        auto *battery = dynamic_cast<IndustrialWidget *>(base.get());
        BindingEntry binding;
        battery->applyBoundValue(10, binding);
        QVERIFY(battery->renderedSvg().contains("#3dbd84"));
        auto props = battery->properties();
        props.insert("chargeColors", true);
        battery->setProperties(props);
        battery->applyBoundValue(20, binding);
        QVERIFY(battery->renderedSvg().contains("#e55252"));
        battery->applyBoundValue(40, binding);
        QVERIFY(battery->renderedSvg().contains("#e8b643"));
        battery->applyBoundValue(41, binding);
        QVERIFY(battery->renderedSvg().contains("#3dbd84"));
        CanvasItem item("TractionBattery",
                        {{"textLayout", "中心偏移"}, {"valueOffsetX", 17}, {"textPositionLocked", true}}, "battery");
        PropertyEditor editor;
        editor.showItem(&item);
        editor.show();
        bool locked = false;
        for (auto *spin : editor.findChildren<QSpinBox *>())
            if (spin->value() == 17)
                locked = !spin->isEnabled();
        QVERIFY(locked);
        QCOMPARE(item.propertyValue("valueOffsetX").toInt(), 17);
    }
    void initTestCase() { Q_INIT_RESOURCE(fluentqtwidgets); }
    void designerIntegration()
    {
        WidgetPalette palette;
        auto *tree = palette.findChild<QTreeWidget *>();
        QVERIFY(tree);
        QMap<QString, int> groups;
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            auto *group = tree->topLevelItem(i);
            groups.insert(group->text(0), group->childCount());
        }
        QCOMPARE(groups.value(QStringLiteral("工业设备")), 25);
        QCOMPARE(groups.value(QStringLiteral("工业仪表")), 12);
        QCOMPARE(groups.value(QStringLiteral("汽车电子")), 13);
        QCOMPARE(groups.value(QStringLiteral("电子 DIY")), 14);
        QCOMPARE(groups.value(QStringLiteral("嵌入式")), 14);
        for (const auto &definition : industrialCatalog()) {
            const auto type = definition.toObject().value("type").toString();
            DesignScene scene;
            QString error;
            QVERIFY2(
                scene.loadWidgets(QJsonArray{QJsonObject{
                                      {"type", type}, {"id", "device"}, {"binding", QJsonObject{{"key", "reading"}}}}},
                                  &error),
                qPrintable(error));
            PropertyEditor editor;
            editor.setScene(&scene);
            editor.showItem(scene.findItem("device"));
            const bool acceptsExpression = !industrialCapabilities(type).structuredInput;
            bool expressionFound = false;
            for (auto *form : editor.findChildren<QFormLayout *>()) {
                for (int row = 0; row < form->rowCount(); ++row) {
                    auto *caption = form->itemAt(row, QFormLayout::LabelRole);
                    auto *label = caption ? qobject_cast<QLabel *>(caption->widget()) : nullptr;
                    if (!label && caption && caption->widget()) {
                        label = caption->widget()->findChild<QLabel *>(); // label with an adjacent help button
                    }
                    if (label && label->text() == QStringLiteral("转换表达式")) {
                        auto *edit = qobject_cast<QLineEdit *>(form->itemAt(row, QFormLayout::FieldRole)->widget());
                        QVERIFY(edit);
                        QCOMPARE(edit->isHidden(), !acceptsExpression);
                        if (acceptsExpression)
                            edit->setText("value * 2");
                        expressionFound = true;
                    }
                }
            }
            QVERIFY(expressionFound);
            if (acceptsExpression)
                QCOMPARE(scene.widgetsJson().first().toObject().value("binding").toObject().value("expression").toString(),
                         QStringLiteral("value * 2"));
        }
    }
    void englishNames()
    {
        applyLanguage(qApp, kLanguageEnglish);
        QCOMPARE(categoryTitle(WidgetCategory::IndustrialEquipment), QStringLiteral("Industrial equipment"));
        for (const auto &item : industrialCatalog()) {
            const auto object = item.toObject();
            const auto *meta = WidgetRegistry::instance().find(object.value("type").toString());
            QCOMPARE(translated(meta->displayName), object.value("en").toString());
            QCOMPARE(meta->newWidgetProperties().value("title").toString(), object.value("en").toString());
        }
        for (auto *translator : qApp->findChildren<TableTranslator *>()) {
            qApp->removeTranslator(translator);
            delete translator;
        }
        applyLanguage(qApp, kLanguageChinese);
    }
    void semanticControls()
    {
        BindingEntry binding;
        std::unique_ptr<HmiWidget> flowBase(
            createHmiWidget("FlowMeter", {{"minimum", -100}, {"maximum", 100}, {"value", 50}}));
        auto *flow = dynamic_cast<IndustrialWidget *>(flowBase.get());
        QVERIFY(flow);
        QVERIFY(flow->readingText().contains(QStringLiteral("正向")));
        flow->applyBoundValue(-100, binding);
        QVERIFY(flow->readingText().contains(QStringLiteral("反向")));
        flow->applyBoundValue(0, binding);
        QVERIFY(flow->readingText().contains(QStringLiteral("零流量")));
        std::unique_ptr<HmiWidget> powerBase(createHmiWidget("PowerMeter", {}));
        auto *power = dynamic_cast<IndustrialWidget *>(powerBase.get());
        power->applyBoundValue(-1, binding);
        QVERIFY(power->readingText().contains(QStringLiteral("输出")));
        std::unique_ptr<HmiWidget> motorBase(createHmiWidget("Motor", {{"feedbackMode", "运行位"}}));
        auto *motor = dynamic_cast<IndustrialWidget *>(motorBase.get());
        motor->applyBoundValue(2, binding);
        QVERIFY(!motor->reading());
        QVERIFY(motor->readingText().contains(QStringLiteral("数据异常")));
        motor->applyBoundValue(1, binding);
        QCOMPARE(motor->readingText(), QStringLiteral("运行"));
        std::unique_ptr<HmiWidget> cylinderBase(createHmiWidget("Cylinder", {{"feedbackMode", "端位状态"}}));
        auto *cylinder = dynamic_cast<IndustrialWidget *>(cylinderBase.get());
        cylinder->applyBoundValue(0, binding);
        QVERIFY(cylinder->reading());
        QVERIFY(cylinder->readingText().contains(QStringLiteral("两端未到位")));
        cylinder->applyBoundValue(3, binding);
        QVERIFY(!cylinder->reading());
        cylinder->applyBoundValue(1, binding);
        QVERIFY(cylinder->reading());
    }
    void adjustableLimits()
    {
        for (const auto &type : {"PressureGauge", "Tank", "Voltmeter", "Ammeter"}) {
            std::unique_ptr<HmiWidget> base(createHmiWidget(
                type, {{"minimum", 0}, {"maximum", 100}, {"showLimits", true}, {"lowLimit", 20}, {"highLimit", 80}}));
            auto *widget = dynamic_cast<IndustrialWidget *>(base.get());
            BindingEntry binding;
            widget->applyBoundValue(20, binding);
            QVERIFY(widget->readingText().contains(QStringLiteral("低于限值")));
            widget->applyBoundValue(QStringLiteral("nan"), binding);
            QVERIFY(!widget->reading());
            widget->applyBoundValue(50, binding);
            QVERIFY(widget->reading());
        }
    }
    void closedSourceLeavesAStaleReadingAndStopsMotion()
    {
        RuntimeContext context;
        std::unique_ptr<HmiWidget> base(createHmiWidget("Pump", {}));
        auto *pump = static_cast<IndustrialWidget *>(base.get());
        pump->attach(&context);
        pump->show();
        context.registerWidget("pump", pump);
        const auto binding = BindingEntry::fromWidget(
            {{"id", "pump"}, {"type", "Pump"}, {"binding", QJsonObject{{"key", "state"}, {"sourceCardId", "plant"}}}});
        QVERIFY(binding);
        context.addBinding(*binding);
        context.setActive(true);

        const DataSource plant{"plant", 1, "plc"};
        emit context.hub()->unitReceived({}, Message{{"state", 1}}, plant);
        QVERIFY(pump->animationRunning());
        emit context.hub()->streamClosed(DataSource{"plant", 2, "other-peer"});
        QVERIFY(pump->animationRunning());

        emit context.hub()->streamClosed(plant);
        QCOMPARE(pump->bindingStatus(), HmiWidget::BindingStatus::Stale);
        QCOMPARE(pump->reading(), std::optional<double>(1));
        QVERIFY(pump->readingText().startsWith(QStringLiteral("旧值")));
        QVERIFY(!pump->animationRunning());

        emit context.hub()->unitReceived({}, Message{{"state", 1}}, DataSource{"plant", 3, "plc"});
        QCOMPARE(pump->bindingStatus(), HmiWidget::BindingStatus::Live);
        QVERIFY(pump->animationRunning());
    }

    void allTypes_data()
    {
        QTest::addColumn<QString>("type");
        QCOMPARE(industrialCatalog().size(), 78);
        for (const auto &item : industrialCatalog()) {
            const auto type = item.toObject().value("type").toString();
            QTest::newRow(qPrintable(type)) << type;
        }
    }
    void allTypes()
    {
        QFETCH(QString, type);
        const auto definition = industrialDefinition(type);
        const auto *meta = WidgetRegistry::instance().find(type);
        QVERIFY(meta);
        QVERIFY(isIndustrialCategory(meta->category));
        QCOMPARE(meta->bindProperty(), QStringLiteral("value"));
        for (const char *name : {"title", "showTitle", "showValue"})
            QVERIFY2(meta->prop(QLatin1String(name)), name);
        std::unique_ptr<HmiWidget> created(createHmiWidget(type, {}));
        if (type == QLatin1String("DigitalTimingChart")) {
            QVERIFY(dynamic_cast<DigitalTimingChartWidget *>(created.get()));
            QVERIFY(meta->prop(QStringLiteral("bitProfile")));
            QVERIFY(!meta->prop(QStringLiteral("textLayout")));
            return; // the state word and chart interactions are exercised through RuntimeSurface
        }
        for (const char *name : {"textLayout", "titleOffsetX", "titleOffsetY", "valueOffsetX", "valueOffsetY",
                                 "showToolTip"}) {
            QVERIFY2(meta->prop(QLatin1String(name)), name);
        }
        if (type != "BmsCellMatrix" && type != "DcPowerSupply") {
            QVERIFY(meta->prop("value"));
        }
        auto *widget = dynamic_cast<IndustrialWidget *>(created.get());
        QVERIFY(widget);
        QVERIFY(widget->reading());
        RuntimeContext context;
        widget->attach(&context);
        context.registerWidget("device", widget);
        const QJsonObject binding{{"parseMode", ParseMode::KeyValue}, {"key", "reading"}, {"expression", "value + 1"}};
        const QJsonObject serialized{
            {"id", "device"}, {"type", type}, {"properties", widget->properties()}, {"binding", binding}};
        const auto entry = BindingEntry::fromWidget(serialized);
        QVERIFY(entry);
        context.addBinding(*entry);
        context.setActive(true);
        if (type == "BmsCellMatrix" || type == "DcPowerSupply") {
            const QVariant payload = definition.value("value").toVariant();
            emit context.hub()->unitReceived({}, Message{{"reading", payload}});
            QVERIFY(widget->reading());
            return;
        }

        QVERIFY(!widget->reading());
        QVERIFY(widget->readingText().contains(QStringLiteral("待数据")));
        emit context.hub()->unitReceived({}, Message{{"unrelated", 99LL}});
        QVERIFY(!widget->reading());
        emit context.hub()->unitReceived({}, Message{{"reading", 0LL}});
        QCOMPARE(widget->reading(), std::optional<double>(1));
        QCOMPARE(widget->properties().value("value"), serialized.value("properties").toObject().value("value"));
        emit context.hub()->unitReceived({}, Message{{"reading", QStringLiteral("invalid")}});
        QVERIFY(!widget->reading());
        QVERIFY(widget->readingText().contains(QStringLiteral("数据异常")));
        emit context.hub()->unitReceived({}, Message{{"reading", 0LL}});
        QCOMPARE(widget->reading(), std::optional<double>(1));
        if (definition.value("mode").toString() != "number" && definition.value("mode").toString() != "word" &&
            definition.value("mode").toString() != "encoder") {
            widget->applyBoundValue(0.5, *entry);
            QVERIFY(!widget->reading());
            if (definition.value("mode").toString() == "byte") {
                const int maximum = definition.value("maximum").toInt(255);
                widget->applyBoundValue(maximum, *entry);
                QCOMPARE(widget->readingText(), QStringLiteral("0x%1").arg(QString::number(maximum, 16).toUpper()));
                widget->applyBoundValue(0, *entry);
                QCOMPARE(widget->readingText(), QStringLiteral("0x00"));
            }
            if (definition.value("mode").toString() == "flags") {
                widget->applyBoundValue(5, *entry);
                const auto labels = definition.value("flags").toArray();
                QCOMPARE(widget->readingText(),
                         labels.at(0).toString() + QString::fromUtf8("、") + labels.at(2).toString());
            }
            const auto mode = definition.value("mode").toString();
            widget->applyBoundValue(mode == "byte" || mode == "flags" ? definition.value("maximum").toInt() + 1 : 99,
                                    *entry);
            QVERIFY(!widget->reading());
        }
        QJsonObject mb = serialized;
        mb.insert("binding", QJsonObject{{"parseMode", ParseMode::Modbus}, {"mbRegIndex", 100}});
        const auto modbus = BindingEntry::fromWidget(mb);
        QVERIFY(modbus);
        QVERIFY(modbusNeed(*modbus));
        QCOMPARE(modbus->evaluate(modbus->extractFromParsed({{"hr100", 1LL}})).toDouble(), 1.0);
        context.addBinding(*modbus);
        QCOMPARE(context.modbusNeeds().size(), 1);
        DataSource slave;
        slave.slaveData = true;
        emit context.hub()->unitReceived({}, Message{{"hr100", 1LL}}, slave);
        QCOMPARE(widget->reading(), std::optional<double>(1));
        const auto addBinding = [&](const QJsonObject &fields) {
            QJsonObject data = serialized;
            data.insert("binding", fields);
            auto entry = BindingEntry::fromWidget(data);
            QVERIFY(entry);
            context.addBinding(*entry);
        };
        addBinding({{"parseMode", ParseMode::JsonPath}, {"jsonPath", "payload.value"}, {"expression", "value + 1"}});
        emit context.hub()->unitReceived({}, Message{{"payload", QVariantMap{{"value", 0}}}});
        QCOMPARE(widget->reading(), std::optional<double>(1));
        addBinding({{"parseMode", ParseMode::HexBytes}, {"dataType", "uint16"}, {"expression", "value + 1"}});
        emit context.hub()->unitReceived(QByteArray::fromHex("0000"), {});
        QCOMPARE(widget->reading(), std::optional<double>(1));
        addBinding({{"parseMode", ParseMode::CanSignal},
                    {"canId", "0x123"},
                    {"canBitLength", 8},
                    {"expression", "value + 1"}});
        CanFrame frame;
        frame.id = 0x123;
        frame.data = QByteArray::fromHex("00");
        emit context.hub()->canFrames(nullptr, {frame}, false);
        QCOMPARE(widget->reading(), std::optional<double>(1));

        Project project;
        project.widgets = QJsonArray{serialized};
        QTemporaryDir dir;
        QString error;
        QVERIFY2(project.save(dir.filePath("industrial.uidp"), &error), qPrintable(error));
        Project loaded;
        QVERIFY2(Project::load(dir.filePath("industrial.uidp"), &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.widgets, project.widgets);
    }

    void selfDocumentingEditorsAndContractSummary()
    {
        // SteeringAngle and ServoPosition now expose scale (minimum/maximum)
        QVERIFY(industrialCapabilities(QStringLiteral("SteeringAngle")).scale);
        QVERIFY(industrialCapabilities(QStringLiteral("ServoPosition")).scale);
        QVERIFY(WidgetRegistry::instance().find(QStringLiteral("SteeringAngle"))->prop(QStringLiteral("minimum")));
        QVERIFY(WidgetRegistry::instance().find(QStringLiteral("ServoPosition"))->prop(QStringLiteral("maximum")));

        // ChargeState numbered state ComboBox + contract summary
        {
            CanvasItem item(QStringLiteral("ChargeState"), {{QStringLiteral("value"), 2}}, QStringLiteral("charge"));
            PropertyEditor editor;
            editor.showItem(&item);
            auto *combo = editor.findChild<FluentQt::ComboBox *>(QStringLiteral("industrialStateValueCombo"));
            QVERIFY(combo);
            QCOMPARE(combo->count(), 5);
            QCOMPARE(combo->itemText(0), QStringLiteral("0 · 未连接"));
            QCOMPARE(combo->itemText(2), QStringLiteral("2 · 充电中"));
            QCOMPARE(combo->itemText(4), QStringLiteral("4 · 充电故障"));
            combo->setCurrentIndex(3);
            QCOMPARE(item.propertyValue(QStringLiteral("value")).toInt(), 3);

            auto *contract = editor.findChild<QLabel *>(QStringLiteral("industrialInputContractLabel"));
            QVERIFY(contract);
            QVERIFY(contract->text().contains(QStringLiteral("0=未连接")));
            QVERIFY(contract->text().contains(QStringLiteral("2=充电中")));
        }

        // DoorStatus bit checkboxes + HEX badge bidirectional sync
        {
            CanvasItem item(QStringLiteral("DoorStatus"), {{QStringLiteral("value"), 0}}, QStringLiteral("doors"));
            PropertyEditor editor;
            editor.showItem(&item);
            auto *b0 = editor.findChild<QCheckBox *>(QStringLiteral("industrialBitCheck_0"));
            auto *b3 = editor.findChild<QCheckBox *>(QStringLiteral("industrialBitCheck_3"));
            auto *badge = editor.findChild<QLabel *>(QStringLiteral("industrialBitHexBadge"));
            QVERIFY(b0 && b3 && badge);
            b0->setChecked(true);
            b3->setChecked(true);
            QCOMPARE(item.propertyValue(QStringLiteral("value")).toInt(), 9);
            QCOMPARE(badge->text(), QStringLiteral("0x09"));
        }
    }

    void stateMapAdaptsDeviceCodesAndFormatsLabels()
    {
        QJsonArray rules;
        rules.append(QJsonObject{{QStringLiteral("match"), QStringLiteral("0x10")}, {QStringLiteral("state"), 2}});
        rules.append(QJsonObject{{QStringLiteral("match"), QStringLiteral("100..105")}, {QStringLiteral("state"), 3}});
        rules.append(QJsonObject{{QStringLiteral("match"), QStringLiteral("&0x80")},
                                 {QStringLiteral("state"), 4},
                                 {QStringLiteral("label"), QStringLiteral("BMS急停")},
                                 {QStringLiteral("color"), QStringLiteral("#ff3355")}});
        rules.append(QJsonObject{{QStringLiteral("match"), QStringLiteral("IDLE")}, {QStringLiteral("state"), 0}});
        QVERIFY(validateIndustrialStateMap(rules, 4).isEmpty());
        QVERIFY(!validateIndustrialStateMap(QJsonArray{QJsonObject{{QStringLiteral("match"), QStringLiteral("10..5")},
                                                                   {QStringLiteral("state"), 1}}},
                                            4)
                     .isEmpty());

        std::unique_ptr<HmiWidget> base(createHmiWidget(
            QStringLiteral("ChargeState"),
            {{QStringLiteral("stateMap"), rules}, {QStringLiteral("valueFormat"), QStringLiteral("编码与状态")}}));
        auto *charge = dynamic_cast<IndustrialWidget *>(base.get());
        QVERIFY(charge);
        BindingEntry binding;

        charge->applyBoundValue(16, binding);
        QCOMPARE(charge->reading(), std::optional<double>(2));
        QCOMPARE(charge->readingText(), QStringLiteral("16 · 充电中"));

        charge->applyBoundValue(102, binding);
        QCOMPARE(charge->reading(), std::optional<double>(3));
        QCOMPARE(charge->readingText(), QStringLiteral("102 · 已充满"));

        charge->applyBoundValue(0x84, binding);
        QCOMPARE(charge->reading(), std::optional<double>(4));
        QCOMPARE(charge->readingText(), QStringLiteral("132 · BMS急停"));
        QVERIFY(charge->renderedSvg().contains("#ff3355"));

        charge->applyBoundValue(QStringLiteral("idle"), binding);
        QCOMPARE(charge->reading(), std::optional<double>(0));
        QCOMPARE(charge->readingText(), QStringLiteral("idle · 未连接"));

        charge->applyBoundValue(99, binding);
        QVERIFY(!charge->reading());
        QVERIFY(charge->readingText().contains(QStringLiteral("数据异常")));
        QVERIFY(charge->readingText().contains(QStringLiteral("99")));
    }

    void bitAdaptationAndSevenSegmentHexMode()
    {
        BindingEntry binding;
        // DoorStatus with bitOffset=4, maskHighBits=true, activeLevel=低电平有效
        {
            std::unique_ptr<HmiWidget> base(createHmiWidget(
                QStringLiteral("DoorStatus"),
                {{QStringLiteral("bitOffset"), 4},
                 {QStringLiteral("maskHighBits"), true},
                 {QStringLiteral("activeLevel"), QStringLiteral("低电平有效")}}));
            auto *doors = dynamic_cast<IndustrialWidget *>(base.get());
            QVERIFY(doors);
            // High nibble 0x6 (0110) shifted >> 4 -> 0x6, active-low inverted -> 0x9 (bits 0 & 3: 左前门、右后门)
            doors->applyBoundValue(0xF60, binding);
            QCOMPARE(doors->reading(), std::optional<double>(9));
            QCOMPARE(doors->readingText(), QStringLiteral("左前门、右后门"));
        }
        // I2cAddress shifting right by 1 to strip R/W bit
        {
            std::unique_ptr<HmiWidget> base(
                createHmiWidget(QStringLiteral("I2cAddress"), {{QStringLiteral("bitOffset"), 1}}));
            auto *i2c = dynamic_cast<IndustrialWidget *>(base.get());
            QVERIFY(i2c);
            i2c->applyBoundValue(0x78, binding); // 0x3C << 1
            QCOMPARE(i2c->reading(), std::optional<double>(0x3C));
            QCOMPARE(i2c->readingText(), QStringLiteral("0x3C"));
        }
        // SevenSegmentDisplay Hex digit mode (0..15 -> 0..F segments)
        {
            std::unique_ptr<HmiWidget> base(createHmiWidget(
                QStringLiteral("SevenSegmentDisplay"),
                {{QStringLiteral("segmentMode"), QStringLiteral("十六进制数字(0-F)")}}));
            auto *seg = dynamic_cast<IndustrialWidget *>(base.get());
            QVERIFY(seg);
            seg->applyBoundValue(10, binding);
            QCOMPARE(seg->reading(), std::optional<double>(0x77));
            QCOMPARE(seg->readingText(), QStringLiteral("A (0x77)"));
            seg->applyBoundValue(16, binding);
            QVERIFY(!seg->reading());
        }
    }

    void pidRotationColorConventionMediumAndMotionOptions()
    {
        BindingEntry binding;
        // FlowPipe rotation + mediumColor
        {
            std::unique_ptr<HmiWidget> base(createHmiWidget(
                QStringLiteral("FlowPipe"),
                {{QStringLiteral("pipeShape"), QStringLiteral("直管")},
                 {QStringLiteral("graphicRotation"), QStringLiteral("90°")},
                 {QStringLiteral("graphicMirror"), true},
                 {QStringLiteral("mediumColor"), QStringLiteral("#14b8a6")}}));
            auto *pipe = dynamic_cast<IndustrialWidget *>(base.get());
            QVERIFY(pipe);
            pipe->resize(160, 140);
            pipe->applyBoundValue(40, binding);
            QVERIFY(pipe->renderedSvg().contains("#14b8a6"));
            const QPixmap pm = pipe->grab();
            QVERIFY(!pm.isNull());
        }
        // CircuitBreaker power-relay convention (红合/绿分)
        {
            std::unique_ptr<HmiWidget> base(createHmiWidget(
                QStringLiteral("CircuitBreaker"),
                {{QStringLiteral("colorConvention"), QStringLiteral("电力继保(红合/绿分)")}}));
            auto *cb = dynamic_cast<IndustrialWidget *>(base.get());
            QVERIFY(cb);
            cb->applyBoundValue(1, binding);
            QVERIFY(cb->renderedSvg().contains("#e55252"));
            QVERIFY(cb->renderedSvg().contains("#3dbd84"));
        }
        // Pump animate=false disables motion timer; ChargeState blinkActive=true enables pulse timer
        {
            RuntimeContext ctx;
            std::unique_ptr<HmiWidget> pumpBase(createHmiWidget(QStringLiteral("Pump"), {{QStringLiteral("animate"), false}}));
            auto *pump = dynamic_cast<IndustrialWidget *>(pumpBase.get());
            pump->attach(&ctx);
            pump->show();
            ctx.setActive(true);
            pump->applyBoundValue(1, binding);
            QCOMPARE(pump->animationRate(), 0.0);
            QVERIFY(!pump->animationRunning());

            std::unique_ptr<HmiWidget> chargeBase(
                createHmiWidget(QStringLiteral("ChargeState"), {{QStringLiteral("blinkActive"), true}}));
            auto *charge = dynamic_cast<IndustrialWidget *>(chargeBase.get());
            charge->attach(&ctx);
            charge->show();
            charge->applyBoundValue(2, binding);
            QVERIFY(charge->animationRunning());
        }
    }

    void multiPointBmsAndPowerSupplyRuntimeAndProjectLifecycle()
    {
        Project project;
        project.canvasWidth = 600;
        project.canvasHeight = 400;

        QJsonArray points;
        auto addDevPoint = [&](const QString &name, const QString &key) {
            points.append(QJsonObject{
                {QStringLiteral("name"), name},
                {QStringLiteral("binding"), QJsonObject{{QStringLiteral("parseMode"), ParseMode::KeyValue},
                                                        {QStringLiteral("key"), key},
                                                        {QStringLiteral("sourceCardId"), QStringLiteral("bus")}}}});
        };
        addDevPoint(QStringLiteral("PSU_V"), QStringLiteral("v"));
        addDevPoint(QStringLiteral("PSU_I"), QStringLiteral("i"));
        addDevPoint(QStringLiteral("PSU_CC"), QStringLiteral("cc"));
        addDevPoint(QStringLiteral("Cell_1"), QStringLiteral("c1"));
        addDevPoint(QStringLiteral("Cell_2"), QStringLiteral("c2"));
        addDevPoint(QStringLiteral("Cell_3"), QStringLiteral("c3"));
        project.logic = QJsonObject{{QStringLiteral("points"), points}};

        QJsonArray cellPointNames;
        cellPointNames.append(QStringLiteral("Cell_1"));
        cellPointNames.append(QStringLiteral("Cell_2"));
        cellPointNames.append(QStringLiteral("Cell_3"));

        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("bus")},
                        {QStringLiteral("type"), QStringLiteral("SerialConfigCard")}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("psu")},
                        {QStringLiteral("type"), QStringLiteral("DcPowerSupply")},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("inputSource"), QStringLiteral("工程数据点")},
                                     {QStringLiteral("voltagePoint"), QStringLiteral("PSU_V")},
                                     {QStringLiteral("currentPoint"), QStringLiteral("PSU_I")},
                                     {QStringLiteral("modePoint"), QStringLiteral("PSU_CC")},
                                     {QStringLiteral("ccModeRule"), QStringLiteral("非零为CC(恒流)")}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("bms")},
                        {QStringLiteral("type"), QStringLiteral("BmsCellMatrix")},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("inputSource"), QStringLiteral("工程数据点")},
                                     {QStringLiteral("cellPoints"), cellPointNames},
                                     {QStringLiteral("cellUnit"), QStringLiteral("mV")},
                                     {QStringLiteral("showLimits"), true},
                                     {QStringLiteral("lowLimit"), 2.8},
                                     {QStringLiteral("highLimit"), 4.2}}}}};

        // Must stay on UIDP 1.5 (NOT 1.6)
        QCOMPARE(project.toJson().value(QStringLiteral("version")).toString(), QStringLiteral("1.5"));

        // Diagnostics & reference parity
        const auto inspection = inspectProject(project);
        QVERIFY(inspection.issues.isEmpty());
        QCOMPARE(inspection.issues.size(), collectProjectIssues(project).size());
        QCOMPARE(inspection.references.size(), collectDataPointReferences(project).size());

        // RuntimeSurface multi-point live updates + streamClosed stale quality propagation
        RuntimeSurface surface;
        surface.build(project);
        auto *psu = dynamic_cast<IndustrialWidget *>(surface.context()->registeredWidget(QStringLiteral("psu")));
        auto *bms = dynamic_cast<IndustrialWidget *>(surface.context()->registeredWidget(QStringLiteral("bms")));
        QVERIFY(psu && bms);
        QVERIFY(!psu->reading());
        QVERIFY(!bms->reading());

        const DataSource src{QStringLiteral("bus"), 7, {}};
        emit surface.context()->hub()->unitReceived(
            {}, Message{{QStringLiteral("v"), 24.05}, {QStringLiteral("i"), 2.5}, {QStringLiteral("cc"), 1},
                        {QStringLiteral("c1"), 3692}, {QStringLiteral("c2"), 4230}, {QStringLiteral("c3"), 3688}},
            src);
        QVERIFY(psu->reading());
        QCOMPARE(psu->readingText(), QStringLiteral("24.05 V · 2.500 A · CC"));
        QCOMPARE(bms->cellValues(), QList<double>({3.692, 4.230, 3.688}));
        QVERIFY(bms->renderedSvg().contains("#e55252")); // C2 >= 4.2 V red OV border

        emit surface.context()->hub()->streamClosed(src);
        QCOMPARE(psu->bindingStatus(), HmiWidget::BindingStatus::Stale);
        QCOMPARE(bms->bindingStatus(), HmiWidget::BindingStatus::Stale);

        // Point rename updates voltagePoint & cellPoints cleanly
        renameDataPoint(&project, QStringLiteral("PSU_V"), QStringLiteral("PSU_Volt"));
        renameDataPoint(&project, QStringLiteral("Cell_2"), QStringLiteral("Cell_2_Renamed"));
        QCOMPARE(project.widgets.at(1).toObject().value(QStringLiteral("properties")).toObject().value(QStringLiteral("voltagePoint")).toString(),
                 QStringLiteral("PSU_Volt"));
        QCOMPARE(project.widgets.at(2).toObject().value(QStringLiteral("properties")).toObject().value(QStringLiteral("cellPoints")).toArray().at(1).toString(),
                 QStringLiteral("Cell_2_Renamed"));
        QVERIFY(inspectProject(project).issues.isEmpty());

        // Save & reload roundtrip under UIDP 1.5
        QTemporaryDir dir;
        QString error;
        const QString file = dir.filePath(QStringLiteral("multipoint.uidp"));
        QVERIFY2(project.save(file, &error), qPrintable(error));
        Project reloaded;
        QVERIFY2(Project::load(file, &reloaded, &error), qPrintable(error));
        QCOMPARE(reloaded.widgets, project.widgets);
    }

    void digitalTimingTruthyBitmaskExpression()
    {
        Project project;
        project.canvasWidth = 600;
        project.canvasHeight = 400;
        QJsonArray pts;
        pts.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral("Flags")},
            {QStringLiteral("binding"), QJsonObject{{QStringLiteral("parseMode"), ParseMode::KeyValue},
                                                    {QStringLiteral("key"), QStringLiteral("flags")},
                                                    {QStringLiteral("sourceCardId"), QStringLiteral("bus")}}}});
        project.logic = QJsonObject{{QStringLiteral("points"), pts}};
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("bus")},
                        {QStringLiteral("type"), QStringLiteral("SerialConfigCard")}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("timing")},
                        {QStringLiteral("type"), QStringLiteral("DigitalTimingChart")},
                        {QStringLiteral("properties"),
                         QJsonObject{{TimingSource::Property, TimingSource::Channels},
                                     {QStringLiteral("curveCount"), 1},
                                     {QStringLiteral("_curve_0_name"), QStringLiteral("Bit2")},
                                     {QStringLiteral("_curve_0_parseMode"), ParseMode::DataPoint},
                                     {QStringLiteral("_curve_0_key"), QStringLiteral("Flags")},
                                     {QStringLiteral("_curve_0_expression"), QStringLiteral("value & 4")}}}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        auto *timing = dynamic_cast<DigitalTimingChartWidget *>(surface.context()->registeredWidget(QStringLiteral("timing")));
        QVERIFY(timing);
        const DataSource src{QStringLiteral("bus"), 1, {}};
        emit surface.context()->hub()->unitReceived({}, Message{{QStringLiteral("flags"), 4}}, src);
        QTRY_VERIFY(timing->accessibleDescription().contains(QStringLiteral("Bit2 1")));
        emit surface.context()->hub()->unitReceived({}, Message{{QStringLiteral("flags"), 0}}, src);
        QTRY_VERIFY(timing->accessibleDescription().contains(QStringLiteral("Bit2 0")));
    }

    void packagedIndustrialDemosLoadAndReplayCleanly()
    {
        const QDir examples(QStringLiteral(FHMI_EXAMPLES_DIR));
        const QStringList demoPaths{
            QStringLiteral("industrial/动态控件全景.uidp"),
            QStringLiteral("industrial/工业控件回放.uidp"),
            QStringLiteral("industrial/电子控件回放.uidp"),
            QStringLiteral("industrial/恒压供水泵站.uidp"),
            QStringLiteral("industrial/冷却站温控联调.uidp"),
            QStringLiteral("tutorials/18-CAN多帧传输与UDS诊断.uidp"),
        };
        for (const QString &rel : demoPaths) {
            const QString fullPath = examples.filePath(rel);
            QFile file(fullPath);
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(fullPath));
            const auto doc = QJsonDocument::fromJson(file.readAll());
            QVERIFY2(doc.isObject(), qPrintable(fullPath));

            Project loaded, editing;
            QString error;
            QVERIFY2(Project::load(fullPath, &loaded, &error), qPrintable(rel + QStringLiteral(": ") + error));
            QVERIFY2(Project::fromJsonForEditing(doc.object(), &editing, &error),
                     qPrintable(rel + QStringLiteral(": ") + error));
            const auto inspection = inspectProject(loaded);
            QVERIFY2(inspection.issues.isEmpty(),
                     qPrintable(rel + QStringLiteral(": ") +
                                (inspection.issues.isEmpty() ? QString() : inspection.issues.first().message)));
            QCOMPARE(inspection.issues.size(), collectProjectIssues(loaded).size());
            QCOMPARE(inspection.references.size(), collectDataPointReferences(loaded).size());
        }

        const auto loadJsonl = [&](const QString &rel) {
            QFile f(examples.filePath(rel));
            QList<Message> frames;
            if (!f.open(QIODevice::ReadOnly))
                return frames;
            for (const auto &line : f.readAll().split('\n')) {
                const auto trimmed = line.trimmed();
                if (trimmed.isEmpty())
                    continue;
                const auto parsed = QJsonDocument::fromJson(trimmed);
                if (parsed.isObject()) {
                    Message msg;
                    const auto obj = parsed.object();
                    for (auto it = obj.begin(); it != obj.end(); ++it)
                        msg.insert(it.key(), it.value().toVariant());
                    frames.append(std::move(msg));
                }
            }
            return frames;
        };

        // 1. Replay 动态控件全景.uidp + 动态反馈.jsonl
        {
            Project gallery;
            QString error;
            QVERIFY2(Project::load(examples.filePath(QStringLiteral("industrial/动态控件全景.uidp")), &gallery, &error),
                     qPrintable(error));
            QCOMPARE(gallery.toJson().value(QStringLiteral("version")).toString(), QStringLiteral("1.5"));
            RuntimeSurface surface;
            surface.build(gallery);
            surface.show();
            auto *charge = dynamic_cast<IndustrialWidget *>(
                surface.context()->registeredWidget(QStringLiteral("bms_charge_mapped")));
            auto *doors = dynamic_cast<IndustrialWidget *>(
                surface.context()->registeredWidget(QStringLiteral("bcm_doors_adapted")));
            auto *seg = dynamic_cast<IndustrialWidget *>(
                surface.context()->registeredWidget(QStringLiteral("hex_counter_seg")));
            auto *bms = dynamic_cast<IndustrialWidget *>(
                surface.context()->registeredWidget(QStringLiteral("bms_point_cells")));
            auto *psu = dynamic_cast<IndustrialWidget *>(
                surface.context()->registeredWidget(QStringLiteral("psu_point_panel")));
            QVERIFY(charge && doors && seg && bms && psu);

            const auto frames = loadJsonl(QStringLiteral("industrial/动态反馈.jsonl"));
            QVERIFY(frames.size() >= 18);
            const DataSource src{QStringLiteral("replay_link"), 1, {}};
            // Step 3 (index 2): bms_raw_state=0x10 -> charging, psu CC
            emit surface.context()->hub()->unitReceived({}, frames.at(2), src);
            QCOMPARE(charge->readingText(), QStringLiteral("16 · 充电中"));
            QVERIFY(psu->readingText().endsWith(QStringLiteral("CC")));
            QCOMPARE(bms->cellValues().size(), 4);

            // Step 6 (index 5): bms_raw_state=0x84 -> BMS急停, cell_mv_3=4230 mV -> red OV outline
            emit surface.context()->hub()->unitReceived({}, frames.at(5), src);
            QCOMPARE(charge->readingText(), QStringLiteral("132 · BMS急停"));
            QVERIFY(bms->renderedSvg().contains("#e55252"));

            // Second-to-last frame: invalid feedback
            emit surface.context()->hub()->unitReceived({}, frames.at(frames.size() - 2), src);
            QVERIFY(!charge->reading());
            QVERIFY(charge->readingText().contains(QStringLiteral("数据异常")));
            QVERIFY(!bms->reading());
            QVERIFY(!psu->reading());

            // Final frame: full recovery
            emit surface.context()->hub()->unitReceived({}, frames.last(), src);
            QCOMPARE(charge->readingText(), QStringLiteral("16 · 充电中"));
            QCOMPARE(doors->readingText(), QStringLiteral("左前门、右后门"));
            QCOMPARE(seg->readingText(), QStringLiteral("A (0x77)"));
            QCOMPARE(bms->cellValues().size(), 4);
            QCOMPARE(psu->readingText(), QStringLiteral("12.00 V · 0.425 A · CV"));
        }

        // 2. Replay 工业控件回放.uidp + 反馈回放.jsonl
        {
            Project ind;
            QString error;
            QVERIFY2(Project::load(examples.filePath(QStringLiteral("industrial/工业控件回放.uidp")), &ind, &error),
                     qPrintable(error));
            RuntimeSurface surface;
            surface.build(ind);
            auto *pump = dynamic_cast<IndustrialWidget *>(
                surface.context()->registeredWidget(QStringLiteral("plc_pump_mapped")));
            auto *cb = dynamic_cast<IndustrialWidget *>(
                surface.context()->registeredWidget(QStringLiteral("relay_cb")));
            QVERIFY(pump && cb);
            const auto frames = loadJsonl(QStringLiteral("industrial/反馈回放.jsonl"));
            QCOMPARE(frames.size(), 7);
            const DataSource src{QStringLiteral("replay_link"), 2, {}};
            emit surface.context()->hub()->unitReceived({}, frames.at(0), src);
            QCOMPARE(pump->readingText(), QStringLiteral("10 · 运行"));
            QVERIFY(cb->renderedSvg().contains("#e55252"));
            emit surface.context()->hub()->unitReceived({}, frames.at(4), src);
            QCOMPARE(pump->readingText(), QStringLiteral("130 · 过载故障"));
            emit surface.context()->hub()->unitReceived({}, frames.at(5), src);
            QVERIFY(!pump->reading());
            emit surface.context()->hub()->unitReceived({}, frames.at(6), src);
            QCOMPARE(pump->readingText(), QStringLiteral("10 · 运行"));
        }

        // 3. Replay 电子控件回放.uidp + 电子反馈.jsonl
        {
            Project elec;
            QString error;
            QVERIFY2(Project::load(examples.filePath(QStringLiteral("industrial/电子控件回放.uidp")), &elec, &error),
                     qPrintable(error));
            RuntimeSurface surface;
            surface.build(elec);
            auto *charge = dynamic_cast<IndustrialWidget *>(
                surface.context()->registeredWidget(QStringLiteral("bms_charge_proto")));
            auto *i2c = dynamic_cast<IndustrialWidget *>(
                surface.context()->registeredWidget(QStringLiteral("i2c_raw_byte")));
            auto *bms = dynamic_cast<IndustrialWidget *>(
                surface.context()->registeredWidget(QStringLiteral("bms_cells_points")));
            auto *psu = dynamic_cast<IndustrialWidget *>(
                surface.context()->registeredWidget(QStringLiteral("psu_points")));
            QVERIFY(charge && i2c && bms && psu);
            const auto frames = loadJsonl(QStringLiteral("industrial/电子反馈.jsonl"));
            QCOMPARE(frames.size(), 5);
            const DataSource src{QStringLiteral("replay_link"), 3, {}};
            emit surface.context()->hub()->unitReceived({}, frames.at(1), src);
            QCOMPARE(charge->readingText(), QStringLiteral("16 · 充电中"));
            QCOMPARE(i2c->readingText(), QStringLiteral("0x3C"));
            QCOMPARE(bms->cellValues().size(), 4);
            QCOMPARE(psu->readingText(), QStringLiteral("11.80 V · 1.500 A · CC"));
            emit surface.context()->hub()->unitReceived({}, frames.at(3), src);
            QCOMPARE(charge->readingText(), QStringLiteral("132 · 绝缘故障"));
            QVERIFY(bms->renderedSvg().contains("#e55252"));
        }
    }
};
QTEST_MAIN(TestIndustrial)
#include "tst_industrial.moc"
