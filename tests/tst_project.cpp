#include "core/binding.h"
#include "core/project.h"
#include "core/runtime_policy.h"
#include "core/project_diagnostics.h"
#include "core/project_route_migration.h"
#include "core/command_encoder.h"
#include "core/project_logic.h"
#include "core/expression.h"
#include "core/frame_templates.h"
#include "core/isotp.h"
#include "core/widget_meta.h"
#include "core/widget_pack.h"

#include <QtCore/QDirIterator>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QScopeGuard>
#include <QtCore/QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>

using namespace fhmi;

namespace {
Project automationProject()
{
    Project project;
    project.widgets = {QJsonObject{{"type", "TcpConfigCard"}, {"id", "plc"},
                                   {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}}}},
                       QJsonObject{{"type", "S7ConfigCard"}, {"id", "s7"}},
                       QJsonObject{{"type", "TabWidget"}, {"id", "tabs"},
                                   {"properties", QJsonObject{{"tabNames", "Manual\nAuto"}}},
                                   {"children", QJsonArray{QJsonObject{{"type", "PushButton"}, {"id", "button"}}}}}};
    const auto modbus = [](const char *name, const char *area) {
        return QJsonObject{{"name", name}, {"binding", QJsonObject{{"parseMode", "Modbus"}, {"sourceCardId", "plc"},
            {"mbArea", area}, {"mbRegIndex", 4}}}};
    };
    const auto s7 = [](const char *name, const char *address) {
        return QJsonObject{{"name", name}, {"binding", QJsonObject{{"parseMode", "S7"}, {"sourceCardId", "s7"},
            {"s7", QJsonObject{{"address", address}, {"dataType", "BOOL"}}}}}};
    };
    project.logic = {{"points", QJsonArray{QJsonObject{{"name", "p"}, {"initialValue", 0}},
        modbus("coil", "线圈"), modbus("input", "输入寄存器"), s7("output", "DB1.DBX0.1"), s7("sensor", "I0.0")}}};
    return project;
}

QJsonObject automationAction(QString kind = "setParameter", QString target = "p", QString expression = "1")
{
    return {{"kind", kind}, {"target", target}, {"expression", expression}};
}

QJsonObject automationRule(QString trigger = "startup")
{
    return {{"name", "rule"}, {"trigger", trigger}, {"actions", QJsonArray{automationAction()}}};
}
} // namespace

class TestProject : public QObject
{
    Q_OBJECT

  private slots:

    void migrateStagedCanRoutesAndFollowers()
    {
        const QJsonObject card{{"type", "CanConfigCard"}, {"id", "can"}};
        const QJsonObject binding{{"sourceCardId", "can"}, {"parseMode", ParseMode::CanField}, {"key", "Drive.Speed"}};
        const QJsonObject pointBinding{{"parseMode", ParseMode::DataPoint}, {"key", "Double"}};
        const QJsonObject inherited{{"commandMode", "Modbus"}, {"mbWritePoint", "Speed"}};
        const QJsonArray children{
            QJsonObject{{"type", "NumericDisplay"}, {"id", "speed"}, {"binding", binding}},
            QJsonObject{{"type", "NumericDisplay"}, {"id", "computed"}, {"binding", pointBinding}},
            QJsonObject{{"type", "RealtimeChart"}, {"id", "chart"}, {"properties", QJsonObject{
                {"_curve_0_parseMode", ParseMode::CanField}, {"_curve_0_key", "Drive.Speed"}, {"_curve_0_sourceCardId", "can"},
                {"_curve_1_sourceCardId", "can"}, {"_curve_1_sourceEndpoint", "disabled"}}}},
            QJsonObject{{"type", "PushButton"}, {"id", "send"}, {"properties", QJsonObject{
                {"commandMode", "CAN"}, {"commandTargetId", "can"}, {"canId", "100"}, {"command", "01"}}}},
            QJsonObject{{"type", "CanMonitor"}, {"id", "monitor"}, {"properties", QJsonObject{{"sourceCardId", "can"}}}},
            QJsonObject{{"type", "PushButton"}, {"id", "inherited"}, {"properties", inherited}}};
        Project before;
        before.widgets = {card, QJsonObject{{"type", "TabWidget"}, {"id", "tabs"}, {"children", children}}};
        before.logic = {{"points", QJsonArray{QJsonObject{{"name", "Speed"}, {"binding", binding}},
            QJsonObject{{"name", "Double"}, {"expression", "T['Speed'] * 2"}}}}};
        const auto original = before.toJson();
        auto next = card;
        next.insert("properties", QJsonObject{{"canChannels", QJsonArray{QJsonObject{{"id", "CAN0"}}, QJsonObject{{"id", "CAN1"}}}}});
        auto staged = before;
        staged.widgets[0] = next;
        const auto spec = cardRouteMigrationSpec(before, card, next);
        const auto plan = planRouteMigration(before, spec, &staged);
        QCOMPARE(plan.changes.size(), 4);
        QSet<QString> followers;
        for (const auto &follow : plan.followers) {
            QCOMPARE(follow.origins, QStringList{"Speed"});
            followers.insert(follow.owner);
        }
        QCOMPARE(followers, QSet<QString>({"Double", "computed", "inherited"}));
        QString error;
        QVERIFY(!applyRouteMigration(before, plan, &error)); // The new channel is only valid on the staged card.
        QCOMPARE(before.toJson(), original);
        QVERIFY2(applyRouteMigration(staged, plan, &error), qPrintable(error));
        const auto migrated = staged.widgets[1].toObject().value("children").toArray();
        QCOMPARE(findDataPoint(staged.logic, "Speed").value("binding").toObject().value("sourceEndpoint").toString(), "CAN0");
        QCOMPARE(migrated[0].toObject().value("binding").toObject().value("sourceEndpoint").toString(), "CAN0");
        QCOMPARE(migrated[1], children[1]);
        QCOMPARE(migrated[2].toObject().value("properties").toObject().value("_curve_0_sourceEndpoint").toString(), "CAN0");
        QCOMPARE(migrated[2].toObject().value("properties").toObject().value("_curve_1_sourceEndpoint").toString(), "disabled");
        QCOMPARE(migrated[3].toObject().value("properties").toObject().value("commandEndpoint").toString(), "CAN0");
        QCOMPARE(migrated[4], children[4]);
        QCOMPARE(migrated[5], children[5]);

        auto single = staged;
        single.widgets[0] = card;
        const auto clear = planRouteMigration(staged, cardRouteMigrationSpec(staged, next, card), &single);
        QVERIFY2(applyRouteMigration(single, clear, &error), qPrintable(error));
        QCOMPARE(single.toJson(), original);
    }

    void swapAndRemoveCanChannelsAtomically()
    {
        const auto card = [](const QString &id, const QStringList &endpoints) {
            QJsonArray channels;
            for (const auto &endpoint : endpoints)
                channels.append(QJsonObject{{"id", endpoint}});
            return QJsonObject{{"id", id}, {"type", "CanConfigCard"}, {"properties", QJsonObject{{"canChannels", channels}}}};
        };
        const auto point = [](const char *name, const char *endpoint) {
            return QJsonObject{{"name", name}, {"binding", QJsonObject{{"sourceCardId", "A"}, {"sourceEndpoint", endpoint},
                                                                        {"parseMode", ParseMode::CanField}, {"key", "Bus.X"}}}};
        };
        Project p;
        p.widgets = {card("A", {"CAN0", "CAN1"}), card("B", {"CAN0"}),
            QJsonObject{{"id", "observe"}, {"type", "CanMonitor"}, {"properties", QJsonObject{{"sourceCardId", "A"}, {"sourceEndpoint", "CAN1"}}}},
            QJsonObject{{"id", "all"}, {"type", "CanMonitor"}, {"properties", QJsonObject{{"sourceCardId", "A"}}}},
            QJsonObject{{"id", "tcp"}, {"type", "TcpConfigCard"}},
            QJsonObject{{"id", "send"}, {"type", "PushButton"}, {"properties", QJsonObject{{"commandMode", "CAN"}, {"commandTargetId", "A"}, {"commandEndpoint", "CAN0"}}}}};
        p.logic = {{"points", QJsonArray{point("one", "CAN0"), point("two", "CAN1")}}};
        RouteMigrationSpec spec;
        spec.mappings = {{{"A", "CAN0"}, {"A", "CAN1"}}, {{"A", "CAN1"}, {"A", "CAN0"}}};
        const auto swap = planRouteMigration(p, spec);
        QCOMPARE(swap.changes.size(), 4);
        QString problem;
        auto stale = p;
        stale.logic.insert("points", QJsonArray{point("one", "CAN0"), point("one", "CAN0")});
        const auto staleSnapshot = stale.toJson();
        QVERIFY(!applyRouteMigration(stale, swap, &problem));
        QCOMPARE(stale.toJson(), staleSnapshot);
        QVERIFY2(applyRouteMigration(p, swap, &problem), qPrintable(problem));
        const auto endpoint = [&](const char *name) { return findDataPoint(p.logic, name).value("binding").toObject().value("sourceEndpoint").toString(); };
        QCOMPARE(endpoint("one"), "CAN1");
        QCOMPARE(endpoint("two"), "CAN0");
        QCOMPARE(p.widgets[2].toObject().value("properties").toObject().value("sourceEndpoint").toString(), "CAN0");
        QCOMPARE(p.widgets[5].toObject().value("properties").toObject().value("commandEndpoint").toString(), "CAN1");
        const auto alreadySwapped = p.toJson();
        QVERIFY(!applyRouteMigration(p, swap, &problem));
        QCOMPARE(p.toJson(), alreadySwapped);
        spec.mappings = {{{"A", {}}, {"tcp", {}}, true}};
        const auto incompatible = planRouteMigration(p, spec);
        QVERIFY(std::any_of(incompatible.changes.cbegin(), incompatible.changes.cend(), [](const RouteChange &c) {
            return c.kind == RouteUseKind::Command && !c.problem.isEmpty();
        }));
        QVERIFY(!applyRouteMigration(p, incompatible, &problem));
        QCOMPARE(p.toJson(), alreadySwapped);
        auto fewer = p;
        fewer.widgets[0] = card("A", {"CAN1"});
        const auto repair = planRouteMigration(p, cardRouteMigrationSpec(p, p.widgets[0].toObject(), fewer.widgets[0].toObject()), &fewer);
        QCOMPARE(repair.changes.size(), 2);
        QVERIFY2(applyRouteMigration(fewer, repair, &problem), qPrintable(problem));
        spec.mappings = {{{"A", {}}, {"B", "CAN0"}, true}};
        const auto group = planRouteMigration(fewer, spec);
        QCOMPARE(group.changes.size(), 5); // Includes the whole-card observer on a card replacement.
        QVERIFY2(applyRouteMigration(fewer, group, &problem), qPrintable(problem));
        QCOMPARE(fewer.widgets[3].toObject().value("properties").toObject().value("sourceCardId").toString(), "B");
    }

    void migrateTcpTargetsAndInheritedWrites()
    {
        Project p = automationProject();
        const auto originalCard = p.widgets.first().toObject();
        const QJsonObject button{{"commandMode", "Modbus"}, {"mbFunc", "05 写单线圈"}, {ModbusWritePoint, "coil"}};
        p.widgets.append(QJsonObject{{"type", "PushButton"}, {"id", "write"}, {"properties", button}});
        p.logic.insert("rules", QJsonArray{automationRule("startup")});
        auto rules = p.logic.value("rules").toArray();
        auto rule = rules.first().toObject();
        rule.insert("actions", QJsonArray{automationAction("writePoint", "coil")});
        p.logic.insert("rules", QJsonArray{rule});
        auto staged = p;
        auto card = originalCard;
        auto props = card.value("properties").toObject();
        props.insert("tcpTargets", QJsonArray{QJsonObject{{"host", "2001:db8::2"}, {"port", 502}},
                                               QJsonObject{{"host", "Example.NET"}, {"port", 1502}}});
        card.insert("properties", props);
        staged.widgets[0] = card;
        auto spec = cardRouteMigrationSpec(p, originalCard, card);
        auto plan = planRouteMigration(p, spec, &staged);
        QCOMPARE(plan.changes.size(), 2);
        QCOMPARE(plan.followers.size(), 2);
        QString problem;
        QVERIFY2(applyRouteMigration(staged, plan, &problem), qPrintable(problem));
        const auto write = resolvePointWrite(button, staged.logic, staged.widgets, staged.parserType(), &problem);
        QVERIFY2(write, qPrintable(problem));
        QCOMPARE(write->value("commandEndpoint").toString(), "[2001:db8::2]:502");
        QCOMPARE(staged.widgets.last().toObject().value("properties").toObject(), button);
        QCOMPARE(staged.logic.value("rules"), p.logic.value("rules"));
        auto fewer = staged;
        auto endpoints = props.value("tcpTargets").toArray();
        endpoints.removeFirst();
        props.insert("tcpTargets", endpoints);
        auto remaining = card;
        remaining.insert("properties", props);
        fewer.widgets[0] = remaining;
        plan = planRouteMigration(staged, cardRouteMigrationSpec(staged, card, remaining), &fewer);
        QVERIFY2(applyRouteMigration(fewer, plan, &problem), qPrintable(problem));
        QCOMPARE(findDataPoint(fewer.logic, "coil").value("binding").toObject().value("sourceEndpoint").toString(), "example.net:1502");
        const auto effective = resolvePointWrite(automationWriteProperties(findDataPoint(fewer.logic, "coil")), fewer.logic,
                                                 fewer.widgets, fewer.parserType(), &problem);
        QVERIFY2(effective, qPrintable(problem));
        QCOMPARE(effective->value("commandEndpoint").toString(), "example.net:1502");
    }

    void convergingDependenciesListEachFollowerOnce()
    {
        Project p;
        p.widgets = {QJsonObject{{"id", "left"}, {"type", "TcpConfigCard"}},
                     QJsonObject{{"id", "right"}, {"type", "TcpConfigCard"}},
                     QJsonObject{{"id", "display"}, {"type", "NumericDisplay"},
                                 {"binding", QJsonObject{{"parseMode", ParseMode::DataPoint}, {"key", "sum"}}}}};
        const QJsonObject binding{{"sourceCardId", "left"}, {"key", "x"}};
        p.logic = {{"points", QJsonArray{QJsonObject{{"name", "a"}, {"binding", binding}},
            QJsonObject{{"name", "b"}, {"binding", binding}}, QJsonObject{{"name", "sum"}, {"expression", "T['a'] + T['b']"}}}}};
        RouteMigrationSpec spec;
        spec.mappings = {{{"left", {}}, {"right", {}}}};
        const auto plan = planRouteMigration(p, spec);
        QCOMPARE(plan.changes.size(), 2);
        QCOMPARE(plan.followers.size(), 2);
        for (const auto &follower : plan.followers)
            QCOMPARE(follower.origins, QStringList({"a", "b"}));
    }

    void migrationKeepsS7WriteAddressesInherited()
    {
        Project p = automationProject();
        p.widgets.append(QJsonObject{{"id", "standby"}, {"type", "S7ConfigCard"}});
        const QJsonObject button{{"commandMode", "S7"}, {S7WritePoint, "output"}};
        p.widgets.append(QJsonObject{{"id", "valve"}, {"type", "PushButton"}, {"properties", button}});
        auto rule = automationRule();
        rule.insert("actions", QJsonArray{automationAction("writePoint", "output")});
        p.logic.insert("rules", QJsonArray{rule});
        RouteMigrationSpec spec;
        spec.pointNames = QSet<QString>{"output"};
        spec.mappings = {{{"s7", {}}, {"standby", {}}}};
        const auto plan = planRouteMigration(p, spec);
        QCOMPARE(plan.changes.size(), 1);
        QCOMPARE(plan.followers.size(), 2);
        QString problem;
        QVERIFY2(applyRouteMigration(p, plan, &problem), qPrintable(problem));
        for (const auto &props : {button, automationWriteProperties(findDataPoint(p.logic, "output"))}) {
            const auto write = resolvePointWrite(props, p.logic, p.widgets, p.parserType(), &problem);
            QVERIFY2(write, qPrintable(problem));
            QCOMPARE(write->value("commandTargetId").toString(), "standby");
            QCOMPARE(write->value("s7Command").toObject().value("address").toString(), "DB1.DBX0.1");
        }
        QCOMPARE(p.widgets.last().toObject().value("properties").toObject(), button);
        QCOMPARE(p.logic.value("rules").toArray().first().toObject(), rule);
        QCOMPARE(findDataPoint(p.logic, "sensor").value("binding").toObject().value("sourceCardId").toString(), "s7");
    }

    void cardChangeMatchesAutomaticRoutesBeforeStaging()
    {
        const QJsonObject can{{"id", "can"}, {"type", "CanConfigCard"}};
        const QJsonObject tcp{{"id", "tcp"}, {"type", "TcpConfigCard"}};
        Project before;
        before.widgets = {can, tcp};
        before.logic = {{"points", QJsonArray{
            QJsonObject{{"name", "auto"}, {"binding", QJsonObject{{"parseMode", ParseMode::CanField}, {"key", "Drive.Speed"}}}},
            QJsonObject{{"name", "bytes"}, {"binding", QJsonObject{{"parseMode", ParseMode::HexBytes}}}}}}};
        auto staged = before;
        auto next = can;
        next.insert("properties", QJsonObject{{"canChannels", QJsonArray{QJsonObject{{"id", "CAN0"}}, QJsonObject{{"id", "CAN1"}}}}});
        staged.widgets[0] = next;
        const auto plan = planRouteMigration(before, cardRouteMigrationSpec(before, can, next), &staged);
        QCOMPARE(plan.changes.size(), 1);
        QCOMPARE(plan.changes.first().owner, "auto");
        QVERIFY(plan.changes.first().before.connectionId.isEmpty());
        QVERIFY(applyRouteMigration(staged, plan));
        QCOMPARE(findDataPoint(staged.logic, "auto").value("binding").toObject().value("sourceCardId").toString(), "can");
        QCOMPARE(findDataPoint(staged.logic, "bytes"), findDataPoint(before.logic, "bytes"));
    }

    void tcpObserversAndLocalSlaveKeepWholeCardScope()
    {
        const QJsonObject oldProps{{"defaultParser", "modbus_tcp"}, {"modbusRole", "从站"}};
        const QJsonObject card{{"id", "plc"}, {"type", "TcpConfigCard"}, {"properties", oldProps}};
        Project before;
        before.widgets = {card, QJsonObject{{"id", "log"}, {"type", "LogBox"}, {"properties", QJsonObject{{"sourceCardId", "plc"}}}}};
        before.logic = {{"points", QJsonArray{QJsonObject{{"name", "slave"}, {"binding", QJsonObject{
            {"parseMode", ParseMode::Modbus}, {"sourceCardId", "plc"}, {"mbRegIndex", 0}}}}}}};
        auto staged = before;
        auto props = oldProps;
        props.insert("tcpTargets", QJsonArray{QJsonObject{{"host", "localhost"}, {"port", 502}},
                                              QJsonObject{{"host", "::1"}, {"port", 1502}}});
        auto next = card;
        next.insert("properties", props);
        staged.widgets[0] = next;
        QVERIFY(planRouteMigration(before, cardRouteMigrationSpec(before, card, next), &staged).changes.isEmpty());
        auto observer = resolveProjectRoute(staged.widgets, staged.parserType(), RouteTransport::Any, {"plc", {}}, RoutePurpose::Observe);
        QVERIFY(observer && observer->endpoint.isEmpty());
    }

    void tcpInteractiveSenderUsesItsLiveValue()
    {
        const QJsonObject card{{"id", "tcp"}, {"type", "TcpConfigCard"}};
        const auto slider = [](const QString &id, bool active) {
            return QJsonObject{{"type", "Slider"}, {"id", id}, {"properties", QJsonObject{{"sendOnChange", active}}}};
        };
        Project before;
        before.widgets = {card, slider("speed", true), slider("display", false)};
        auto next = card;
        next.insert("properties", QJsonObject{{"tcpTargets", QJsonArray{
            QJsonObject{{"name", "Primary"}, {"host", "127.0.0.1"}, {"port", 8100}},
            QJsonObject{{"host", "127.0.0.1"}, {"port", 8200}}}}});
        auto staged = before;
        staged.widgets[0] = next;
        QHash<QString, QString> labels;
        const auto endpoints = cardRouteEndpoints(next, &labels);
        QCOMPARE(labels.value(endpoints.first()), QStringLiteral("Primary · 127.0.0.1:8100"));
        const auto plan = planRouteMigration(before, cardRouteMigrationSpec(before, card, next), &staged);
        QCOMPARE(plan.changes.size(), 1);
        QCOMPARE(plan.changes.first().kind, RouteUseKind::Command);
        QVERIFY(applyRouteMigration(staged, plan));
        const auto props = staged.widgets[1].toObject().value("properties").toObject();
        QCOMPARE(props.value("commandEndpoint").toString(), endpoints.first());
        QCOMPARE(staged.widgets[2], before.widgets[2]);
    }

    void pointGroupRoundTripAndRename()
    {
        Project source;
        source.widgets = {QJsonObject{{"id", "port"}, {"type", "SerialConfigCard"}}};
        source.logic = {{"points", QJsonArray{
            QJsonObject{{"name", "V"}, {"group", "  BMS  "}, {"binding", QJsonObject{{"key", "V"}}}},
            QJsonObject{{"name", "sum"}, {"group", "calculated"}, {"expression", "T['V']"}},
            QJsonObject{{"name", "limit"}, {"group", "BMS"}, {"initialValue", 3.7}},
            QJsonObject{{"name", "old"}, {"initialValue", true}},
            QJsonObject{{"name", "blank"}, {"group", "  "}, {"initialValue", ""}}}}};
        const auto raw = source.logic;
        auto doc = source.toJson();
        QCOMPARE(doc.value("version").toString(), QStringLiteral("1.3"));
        QVERIFY(!findDataPoint(doc.value("logic").toObject(), "blank").contains("group"));
        doc.insert("logic", raw); // Exercise input normalization independently of toJson().
        Project loaded;
        QString error;
        QVERIFY2(Project::fromJson(doc, &loaded, &error), qPrintable(error));
        QCOMPARE(findDataPoint(loaded.logic, "V").value("group").toString(), QStringLiteral("BMS"));
        QVERIFY(!findDataPoint(loaded.logic, "blank").contains("group"));
        QVERIFY(!findDataPoint(loaded.logic, "old").contains("group"));
        QCOMPARE(loaded.toJson(), source.toJson());
        QCOMPARE(dataPointGroups(loaded.logic), QStringList({"BMS", "calculated"}));
        renameDataPointGroup(&loaded, " bms ", "other");
        QCOMPARE(dataPointGroups(loaded.logic), QStringList({"BMS", "calculated"}));
        renameDataPointGroup(&loaded, " BMS", " battery ");
        QCOMPARE(dataPointGroup(findDataPoint(loaded.logic, "limit")), QStringLiteral("battery"));
        renameDataPointGroup(&loaded, "calculated", "battery");
        QCOMPARE(dataPointGroups(loaded.logic), QStringList({"battery"}));
        renameDataPointGroup(&loaded, "battery", " ");
        for (const auto &point : loaded.logic.value("points").toArray())
            QVERIFY(!point.toObject().contains("group"));
        source.logic.insert("rules", QJsonArray{automationRule()});
        QCOMPARE(source.toJson().value("version").toString(), QStringLiteral("1.4"));
        Project empty;
        renameDataPointGroup(&empty, "", "test");
        QVERIFY(dataPointGroups(empty.logic).isEmpty());
        QCOMPARE(empty.toJson().value("version").toString(), QStringLiteral("1.0"));
    }

    void invalidPointGroupIsAStructuralError()
    {
        for (const auto &invalid : QJsonArray{3, false, QJsonArray{}, QJsonObject{}, QJsonValue::Null}) {
            Project p, loaded;
            p.logic = {{"points", QJsonArray{QJsonObject{{"name", "Cell.A"}, {"initialValue", 3}, {"group", invalid}}}}};
            const auto document = p.toJson();
            QString error;
            QVERIFY(!Project::validate(document, &error));
            QVERIFY(error.contains("Cell.A") && error.contains("group"));
            QVERIFY(!Project::fromJson(document, &loaded, &error));
            QVERIFY(!Project::fromJsonForEditing(document, &loaded, &error));
            QVERIFY(error.contains("Cell.A") && error.contains("group"));
        }
    }

    void diagnosticsLocateIndependentIssues()
    {
        Project project;
        const QJsonObject binding{{"parseMode", ParseMode::DataPoint}, {"key", "HMI.B4b4"}};
        const QJsonObject channel{{"parseMode", ParseMode::CanField}, {"key", "m.x"}, {"sourceCardId", "can"}};
        const QJsonArray channels{QJsonObject{{"id", "CAN0"}}, QJsonObject{{"id", "CAN1"}}};
        project.widgets = {
            QJsonObject{{"type", "CanConfigCard"}, {"id", "can"}, {"properties", QJsonObject{{"canChannels", channels}}}},
            QJsonObject{{"type", "TabWidget"}, {"id", "tabs"}, {"children", QJsonArray{
                QJsonObject{{"type", "ToggleSwitch"}, {"id", "toggleSwitch1"}, {"binding", binding}}}}},
            QJsonObject{{"type", "RealtimeChart"}, {"id", "plot"}, {"properties", QJsonObject{
                {"curveCount", 1}, {"_curve_0_parseMode", ParseMode::DataPoint}, {"_curve_0_key", "HMI.B4b4"},
                {"_curve_1_parseMode", ParseMode::DataPoint}, {"_curve_1_key", "inactive"}}}},
            QJsonObject{{"type", "PushButton"}, {"id", "send"}, {"properties", QJsonObject{
                {"commandMode", "HEX"}, {"commandTargetId", "removedPort"},
                {"commandInputs", QJsonArray{QJsonObject{{"inputId", "@point:HMI.B4b4"}}}}}}},
            QJsonObject{{"type", "LineEdit"}, {"id", "edit"}, {"properties", QJsonObject{{"parameterName", "raw"}}}},
            QJsonObject{{"type", "DataTable"}, {"id", "log"}, {"properties", QJsonObject{{"recordSource", "points"},
                {"recordTriggerPoint", "HMI.B4b4"}, {"recordColumns", QJsonArray{QJsonObject{{"field", "@time"}},
                    QJsonObject{{"field", "HMI.B4b4"}}, QJsonObject{{"field", "HMI.B4b4"}}}}}}},
            QJsonObject{{"type", "PushButton"}, {"id", "write"}, {"properties", QJsonObject{
                {"commandMode", "S7"}, {"s7WritePoint", "raw"}}}},
            QJsonObject{{"type", "NumericDisplay"}, {"id", "direct"}, {"binding", channel}}};
        auto converted = channel;
        converted.insert("expression", "T['raw']");
        project.logic = {{"points", QJsonArray{
            QJsonObject{{"name", "raw"}, {"binding", converted}, {"staleAfterMs", -1}},
            QJsonObject{{"name", "formula"}, {"expression", "T['missing1'] + T['missing2']"}},
            QJsonObject{{"name", "A"}, {"expression", "T['B']"}},
            QJsonObject{{"name", "B"}, {"expression", "T['A'] + T['missing3']"}},
            QJsonObject{{"name", "downstream"}, {"expression", "T['A']"}},
            QJsonObject{{"name", "self"}, {"expression", "T['self']"}},
            QJsonObject{{"name", "syntax"}, {"expression", "T["}},
            QJsonObject{{"name", "unbound"}, {"binding", QJsonObject{}}}}},
            {"alarms", QJsonArray{QJsonObject{{"id", "alarm"}, {"condition", "T['missing1']"}}}},
            {"rules", QJsonArray{QJsonObject{{"name", "rule"}, {"trigger", "pageEnter"}, {"tabWidgetId", "tabs"},
                {"tabIndex", 99}, {"condition", "T['missing2']"}, {"actions", QJsonArray{
                    automationAction("triggerButton", "deleted"), automationAction("setParameter", "absent", "T['missing2']"),
                    automationAction("writePoint", "raw", "T[")}}}}}};
        QString error;
        Project restored;
        QVERIFY2(Project::fromJsonForEditing(project.toJson(), &restored, &error), qPrintable(error));
        QVERIFY(!Project::validate(restored.toJson(), &error));
        const auto issues = collectProjectIssues(restored);
        QSet<QStringList> found;
        for (const auto &issue : issues) {
            QVERIFY(!issue.message.isEmpty());
            const QStringList identity{QString::number(int(issue.ownerKind)), issue.ownerKey, issue.code, issue.slot, issue.target};
            QVERIFY(!found.contains(identity));
            found.insert(identity);
        }
        const auto has = [&](ProjectOwnerKind kind, const QString &key, const QString &code, const QString &slot, const QString &target) {
            return found.contains({QString::number(int(kind)), key, code, slot, target});
        };
        using K = ProjectOwnerKind;
        QVERIFY(has(K::Widget, "toggleSwitch1", "point.missing", "binding", "HMI.B4b4"));
        QVERIFY(has(K::Widget, "plot", "point.missing", "_curve_0", "HMI.B4b4"));
        QVERIFY(has(K::Widget, "log", "point.missing", "recordColumns[2].field", "HMI.B4b4"));
        QVERIFY(has(K::Widget, "edit", "widget.parameter", "parameterName", "raw"));
        QVERIFY(has(K::Widget, "write", "widget.writePoint", "s7WritePoint", "raw"));
        QVERIFY(has(K::Widget, "direct", "widget.bindingRoute", "binding", "can"));
        QVERIFY(has(K::Widget, "send", "widget.sendRoute", "commandTargetId", "removedPort"));
        QVERIFY(has(K::DataPoint, "raw", "point.source", "binding", "can"));
        QVERIFY(has(K::DataPoint, "raw", "binding.conversion", "binding.expression", {}));
        QVERIFY(has(K::DataPoint, "raw", "point.staleAfterMs", "staleAfterMs", {}));
        QVERIFY(has(K::DataPoint, "unbound", "point.source", "binding", {}));
        QVERIFY(has(K::DataPoint, "syntax", "expression.syntax", "expression", {}));
        for (const auto &missing : {"missing1", "missing2"})
            QVERIFY(has(K::DataPoint, "formula", "point.missing", "expression", missing));
        for (const auto &member : {"A", "B", "self"})
            QVERIFY(has(K::DataPoint, member, "point.cycle", "expression", member));
        QCOMPARE(std::count_if(issues.cbegin(), issues.cend(), [](const auto &i) { return i.code == "point.cycle"; }), 3);
        QVERIFY(has(K::Alarm, "alarm", "point.missing", "condition", "missing1"));
        QVERIFY(has(K::Rule, "rule", "rule.tabIndex", "tabIndex", "tabs"));
        QVERIFY(has(K::Rule, "rule", "rule.button", "actions[0].target", "deleted"));
        QVERIFY(has(K::Rule, "rule", "point.missing", "actions[1].target", "absent"));
        QVERIFY(has(K::Rule, "rule", "rule.writePoint", "actions[2].target", "raw"));
        QVERIFY(has(K::Rule, "rule", "expression.syntax", "actions[2].expression", {}));

        const auto references = collectDataPointReferences(restored, "HMI.B4b4");
        QCOMPARE(references.size(), 6);
        QCOMPARE(references.first().ownerKind, K::Widget);
        QCOMPARE(references.first().ownerKey, QStringLiteral("toggleSwitch1"));
        QCOMPARE(references.first().summary, QStringLiteral("toggleSwitch1 · 控件绑定"));
        for (const auto &ref : references)
            QVERIFY(has(ref.ownerKind, ref.ownerKey, "point.missing", ref.slot, ref.target));
        QVERIFY(collectDataPointReferences(restored, "@time").isEmpty());
        QVERIFY(collectDataPointReferences(restored, "inactive").isEmpty());
        QVERIFY(collectDataPointReferences(restored).size() > references.size());
    }

    void mappedSendReferencesKeepTheirFrameAndRow()
    {
        Project p;
        const QJsonObject field{{"inputId", "@point:absent"}};
        const QJsonObject first{{FrameTemplates::SendBindings, QJsonArray{QJsonObject{{"value", 1}}, field}}};
        const QJsonObject second{{FrameTemplates::SendBindings, QJsonArray{field}}};
        const QJsonObject props{{"commandMode", "HEX"}, {FrameTemplates::SendSequence, QJsonArray{first, second}}};
        p.widgets = {QJsonObject{{"type", "PushButton"}, {"id", "send"}, {"properties", props}}};
        const auto refs = collectDataPointReferences(p, "absent");
        QCOMPARE(refs.size(), 2);
        QCOMPARE(refs.at(0).slot, QStringLiteral("sendFrameSequence[0].sendFrameFieldBindings[1].inputId"));
        QCOMPARE(refs.at(1).slot, QStringLiteral("sendFrameSequence[1].sendFrameFieldBindings[0].inputId"));
        QCOMPARE(dataPointReferences(p, "absent"), QStringList({refs.first().summary}));
        const auto issues = collectProjectIssues(p);
        for (const auto &ref : refs)
            QVERIFY(std::any_of(issues.begin(), issues.end(), [&](const auto &i) {
                return i.slot == ref.slot && i.ownerKey == ref.ownerKey && i.target == ref.target;
            }));
    }

    void editingRejectsCorruptStructuresWithoutReplacingProject()
    {
        Project loaded;
        loaded.appName = "keep";
        QString error;
        const auto rejects = [&](const QJsonObject &doc) {
            return !Project::fromJsonForEditing(doc, &loaded, &error) && !error.isEmpty() && loaded.appName == "keep";
        };
        QVERIFY(rejects({{"version", "2.0"}}));
        const auto widget = [](QJsonValue id) { return QJsonObject{{"type", "Label"}, {"id", id}}; };
        for (const auto &id : QJsonArray{"", "  ", QJsonValue::Null, 42})
            QVERIFY(rejects({{"widgets", QJsonArray{widget(id)}}}));
        QVERIFY(rejects({{"widgets", QJsonArray{widget("duplicate"), widget("duplicate")}}}));
        QVERIFY(rejects({{"widgets", QJsonArray{QJsonObject{{"type", "bad"}, {"id", "a"}}}}}));
        auto tree = widget("leaf");
        for (int i = 0; i < 66; ++i)
            tree = {{"type", "GroupBox"}, {"id", QString::number(i)}, {"children", QJsonArray{tree}}};
        QVERIFY(rejects({{"widgets", QJsonArray{tree}}}));
        for (const auto &field : {"points", "alarms", "rules"}) {
            const QString nameKey = QString(field) == "alarms" ? "id" : "name";
            for (const auto &entries : {QJsonArray{QJsonObject{{nameKey, ""}}},
                                       QJsonArray{QJsonObject{{nameKey, "same"}}, QJsonObject{{nameKey, " same "}}}})
                QVERIFY(rejects({{"version", "1.4"}, {"logic", QJsonObject{{field, entries}}}}));
        }
        for (const auto &bad : {QJsonObject{{"expression", 7}}, QJsonObject{{"staleAfterMs", "50"}},
                 QJsonObject{{"binding", QJsonObject{{"sourceEndpoint", 3}}}}}) {
            auto point = bad;
            point.insert("name", "p");
            QVERIFY(rejects({{"version", "1.4"}, {"logic", QJsonObject{{"points", QJsonArray{point}}}}}));
        }
        QTemporaryDir dir;
        const auto path = dir.filePath("draft.uidp");
        for (const auto &bytes : {QByteArray("["), QByteArray("[]")}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(file.write(bytes), bytes.size());
            file.close();
            QVERIFY(!Project::loadForEditing(path, &loaded, &error));
            QCOMPARE(loaded.appName, QStringLiteral("keep"));
        }
    }

    void editingSavePreservesExistingFileOnStructuralError()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("untouched.uidp");
        Project p;
        p.logic = {{"points", QJsonArray{QJsonObject{{"name", "p"}, {"initialValue", 7}, {"group", "A"}}}}};
        QString error;
        QVERIFY2(p.saveForEditing(path, &error), qPrintable(error));
        const auto before = p.toJson();
        p.logic.insert("points", QJsonArray{QJsonObject{{"name", "p"}, {"initialValue", 7}, {"group", QJsonValue::Null}}});
        QVERIFY(!p.saveForEditing(path, &error));
        QVERIFY(error.contains("p") && error.contains("group"));
        Project loaded;
        QVERIFY2(Project::loadForEditing(path, &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.toJson(), before);
        QVERIFY(collectProjectIssues(loaded).isEmpty());
    }

    void automationRulesValidateAndRoundTrip()
    {
        auto project = automationProject();
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.3"));
        project.logic.insert("rules", QJsonArray{});
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.3"));
        QJsonArray rules;
        for (const auto &trigger : AutomationTrigger::options()) {
            if (trigger.key == AutomationTrigger::TimerExpired)
                continue;
            auto rule = automationRule(trigger.key);
            rule.insert("name", trigger.key);
            if (AutomationTrigger::isPage(trigger.key)) {
                rule.insert("tabWidgetId", "tabs");
                rule.insert("tabIndex", 1);
            }
            if (AutomationTrigger::isEdge(trigger.key))
                rule.insert("condition", "T['p'] > 0");
            rule.insert("actions", QJsonArray{automationAction(), automationAction("writePoint", "coil", "T['p']"),
                                              automationAction("writePoint", "output"), QJsonObject{{"kind", "triggerButton"}, {"target", "button"}}});
            rules.append(rule);
        }
        project.logic.insert("rules", rules);
        auto doc = project.toJson();
        QCOMPARE(doc.value("version").toString(), QStringLiteral("1.4"));
        QString error;
        Project loaded;
        QVERIFY2(Project::validate(doc, &error, false, &loaded), qPrintable(error));
        QCOMPARE(loaded.toJson().value("logic").toObject().value("rules").toArray(), rules);
        doc.insert("version", "1.3");
        QVERIFY(!Project::fromJson(doc, &loaded, &error));
        for (int ms : {50, 86400000}) {
            auto rule = automationRule("periodic");
            rule.insert("intervalMs", ms);
            rule.insert("tabWidgetId", "tabs");
            rule.insert("tabIndex", 0);
            rule.insert("condition", "T['p'] == 0");
            project.logic.insert("rules", QJsonArray{rule});
            QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));
        }

        // UIDP 1.6: TimerExpired + SendCommand round-trip & requiredFeatures
        project.widgets.append(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("timer1")},
            {QStringLiteral("type"), QStringLiteral("Timer")},
            {QStringLiteral("properties"), QJsonObject{{QStringLiteral("timerMode"), TimerMode::Countdown},
                                                       {QStringLiteral("durationSeconds"), 30}}}});
        const QJsonObject sendCmdSpec{
            {QStringLiteral("commandMode"), QStringLiteral("文本")},
            {QStringLiteral("command"), QStringLiteral("STOP")},
            {QStringLiteral("commandTargetId"), QStringLiteral("plc")}};
        auto timerRule = automationRule(AutomationTrigger::TimerExpired);
        timerRule.insert(QStringLiteral("name"), QStringLiteral("onTimerDone"));
        timerRule.insert(QStringLiteral("timerWidgetId"), QStringLiteral("timer1"));
        timerRule.insert(QStringLiteral("actions"),
                         QJsonArray{QJsonObject{{QStringLiteral("kind"), AutomationActionKind::SendCommand},
                                                {QStringLiteral("commandSpec"), sendCmdSpec}}});
        project.logic.insert(QStringLiteral("rules"), QJsonArray{timerRule});
        const QJsonObject v16Doc = project.toJson();
        QCOMPARE(v16Doc.value(QStringLiteral("version")).toString(), QStringLiteral("1.6"));
        const QJsonArray v16Features = v16Doc.value(QStringLiteral("requiredFeatures")).toArray();
        QVERIFY(v16Features.contains(QLatin1String(RequiredFeatures::TimerWidget)));
        QVERIFY(v16Features.contains(QLatin1String(RequiredFeatures::AutomationCommand)));
        Project loaded16;
        QVERIFY2(Project::validate(v16Doc, &error, false, &loaded16), qPrintable(error));
        QCOMPARE(loaded16.toJson().value(QStringLiteral("logic")).toObject().value(QStringLiteral("rules")).toArray(),
                 QJsonArray{timerRule});
    }

    void automationRulesRejectInvalidDefinitions_data()
    {
        QTest::addColumn<QJsonValue>("rules");
        QTest::addColumn<bool>("needsWidgets");
        const auto reject = [](const char *test, const QJsonObject &rule, bool widgets = false) {
            QTest::newRow(test) << QJsonValue(QJsonArray{rule}) << widgets;
        };
        const auto field = [&](const char *test, QString key, QJsonValue value, QString trigger = "startup") {
            auto rule = automationRule(trigger);
            rule.insert(key, value);
            reject(test, rule);
        };
        QTest::newRow("rules not array") << QJsonValue(QJsonObject{}) << false;
        QTest::newRow("rule not object") << QJsonValue(QJsonArray{7}) << false;
        auto duplicate = automationRule();
        duplicate.insert("name", " rule ");
        QTest::newRow("duplicate trimmed name") << QJsonValue(QJsonArray{automationRule(), duplicate}) << false;
        field("empty name", "name", " ");
        field("enabled not boolean", "enabled", 1);
        field("unknown trigger", "trigger", "click");
        field("missing rising condition", "condition", " ", "conditionRising");
        field("missing falling condition", "condition", "", "conditionFalling");
        field("condition not text", "condition", true);
        field("optional condition syntax", "condition", "T[");
        field("optional condition uses value", "condition", "value > 1");
        field("condition unknown point", "condition", "T['typo']");
        field("period too short", "intervalMs", 49, "periodic");
        field("period too long", "intervalMs", 86400001, "periodic");
        field("fractional period", "intervalMs", 50.5, "periodic");
        field("string period", "intervalMs", "100", "periodic");
        field("no page scope", "tabWidgetId", "", "pageEnter");
        field("no page index", "tabWidgetId", "tabs", "pageLeave");
        for (const auto &trigger : {"pageEnter", "pageLeave", "periodic"}) {
            auto rule = automationRule(trigger);
            rule.insert("tabWidgetId", "button");
            rule.insert("tabIndex", 0);
            reject(qPrintable(QString(trigger) + "-not-a-tab"), rule, true);
            rule.insert("tabWidgetId", "tabs");
            rule.insert("tabIndex", 2);
            reject(qPrintable(QString(trigger) + "-out-of-range"), rule, true);
            rule.insert("tabIndex", 0.5);
            reject(qPrintable(QString(trigger) + "-fractional-index"), rule);
        }
        field("empty actions", "actions", QJsonArray{});
        field("actions not array", "actions", QJsonObject{});
        field("non-object action", "actions", QJsonArray{1});
        const auto action = [&](const char *test, const QJsonObject &item, bool widgets = false) {
            auto rule = automationRule();
            rule.insert("actions", QJsonArray{item});
            reject(test, rule, widgets);
        };
        action("bad action kind", automationAction("send"));
        action("set device as parameter", automationAction("setParameter", "coil"));
        action("set absent parameter", automationAction("setParameter", "missing"));
        action("write parameter", automationAction("writePoint", "p"));
        action("write input register", automationAction("writePoint", "input"));
        action("write S7 input", automationAction("writePoint", "sensor"));
        for (const auto &kind : {"setParameter", "writePoint"}) {
            for (const auto &expr : {"", "T[", "T['missing']", "value"}) {
                action(qPrintable(QString("%1-expression-%2").arg(kind, expr)),
                       automationAction(kind, QString(kind) == "writePoint" ? "coil" : "p", expr));
            }
        }
        action("empty button target", automationAction("triggerButton", " "));
        action("missing button", automationAction("triggerButton", "noButton"), true);
        action("target not button", automationAction("triggerButton", "tabs"), true);
    }

    void automationRulesRejectInvalidDefinitions()
    {
        QFETCH(QJsonValue, rules);
        QFETCH(bool, needsWidgets);
        auto project = automationProject();
        project.logic.insert("rules", rules);
        QCOMPARE(projectLogicProblem(project.logic).isEmpty(), needsWidgets);
        QString error;
        QVERIFY(!Project::validate(project.toJson(), &error));
        QVERIFY(!error.isEmpty());
        Project loaded;
        QVERIFY(!Project::fromJson(project.toJson(), &loaded, &error));
    }

    void automationRuleReferencesFollowRenames()
    {
        auto project = automationProject();
        auto rule = automationRule("conditionRising");
        rule.insert("condition", "T[\"p\"] > T['coil']");
        rule.insert("actions", QJsonArray{automationAction("setParameter", "p", "T['coil'] + T['p']"),
            automationAction("writePoint", "coil", "T['p']"), automationAction("triggerButton", "p")});
        project.logic.insert("rules", QJsonArray{rule});
        const auto references = dataPointReferences(project, "p");
        QCOMPARE(references.size(), 1);
        QVERIFY(references.first().contains("rule"));
        renameDataPoint(&project, "p", "newP");
        renameDataPoint(&project, "coil", "newCoil");
        const auto changed = project.logic.value("rules").toArray().first().toObject();
        QVERIFY(dataPointReferences(project, "p").isEmpty());
        QVERIFY(dataPointReferences(project, "coil").isEmpty());
        QCOMPARE(dataPointReferences(project, "newP"), references);
        QCOMPARE(dataPointReferences(project, "newCoil"), references);
        const auto actions = changed.value("actions").toArray();
        QCOMPARE(Expression::references(changed.value("condition").toString()).size(), 2);
        QVERIFY(Expression::references(changed.value("condition").toString()).contains("newCoil"));
        QVERIFY(Expression::references(changed.value("condition").toString()).contains("newP"));
        QCOMPARE(actions.at(0).toObject().value("target").toString(), QStringLiteral("newP"));
        QVERIFY(Expression::references(actions.at(0).toObject().value("expression").toString()).contains("newCoil"));
        QCOMPARE(actions.at(1).toObject().value("target").toString(), QStringLiteral("newCoil"));
        QVERIFY(Expression::references(actions.at(1).toObject().value("expression").toString()).contains("newP"));
        QCOMPARE(actions.at(2).toObject().value("target").toString(), QStringLiteral("p"));
    }

    void buttonAndConditionalVersions_data()
    {
        QTest::addColumn<QJsonObject>("widget");
        QTest::addColumn<QJsonObject>("logic");
        QTest::addColumn<QString>("version");
        const auto button = [](const QJsonObject &props) {
            return QJsonObject{{"type", "PushButton"}, {"properties", props}};
        };
        const auto toggle = [](const QJsonObject &props) {
            return QJsonObject{{"type", "ToggleSwitch"}, {"properties", props}};
        };
        const auto row = [](const char *name, QJsonObject widget, QJsonObject logic = {}, QString version = "1.4") {
            QTest::newRow(name) << widget << logic << version;
        };
        row("legacy click", button({{"triggerMode", ButtonTrigger::Click}, {"releaseCommand", ""},
                                    {"releaseMbBitAction", "复位"}}), {}, "1.0");
        row("legacy checkbox", toggle({{"switchStyle", "复选框"}, {"checkedLabel", ""}}), {}, "1.0");
        row("legacy S7", {{"type", "S7ConfigCard"}, {"id", "plc"}}, {}, "1.1");
        row("legacy route", button({{"commandTargetId", "serial"}}), {}, "1.2");
        row("legacy confirm", button({{"confirmBeforeSend", true}}), {}, "1.3");
        row("jog", button({{"triggerMode", ButtonTrigger::Momentary}}));
        row("press", button({{"triggerMode", ButtonTrigger::Press}}));
        row("release only", button({{"releaseCommand", "STOP"}}));
        row("release bit action", button({{"releaseMbBitAction", "取反"}}));
        row("latch", toggle({{"switchStyle", "自锁按钮"}}));
        row("pill", toggle({{"switchStyle", "胶囊自锁"}}));
        row("on caption", toggle({{"checkedLabel", "Running"}}));
        const QJsonObject binding{{"parseMode", "键值匹配"}, {"key", "x"}, {"expression", "value if value > 0 else 0"}};
        row("binding", {{"type", "Label"}, {"binding", binding}});
        row("chart curve", {{"type", "RealtimeChart"}, {"properties", QJsonObject{{"_curve_1_expression", "ifelse(value, 1, 2)"}}}});
        const QJsonObject source{{"name", "if else"}, {"initialValue", 1}};
        row("keyword in point name", {}, {{"points", QJsonArray{source,
            QJsonObject{{"name", "copy"}, {"expression", "T['if else']"}}}}}, "1.3");
        row("calculated point", {}, {{"points", QJsonArray{source,
            QJsonObject{{"name", "output"}, {"expression", "2 if T['if else'] else 1"}}}}});
        row("point binding", {}, {{"points", QJsonArray{QJsonObject{{"name", "scaled"}, {"binding", binding}}}}});
        row("alarm", {}, {{"points", QJsonArray{source}}, {"alarms", QJsonArray{
            QJsonObject{{"id", "high"}, {"condition", "ifelse(T['if else'], True, False)"}}}}});
    }

    void buttonAndConditionalVersions()
    {
        QFETCH(QJsonObject, widget);
        QFETCH(QJsonObject, logic);
        QFETCH(QString, version);
        Project project;
        project.widgets = {QJsonObject{{"id", "serial"}, {"type", "SerialConfigCard"}}};
        if (!widget.isEmpty())
            project.widgets.append(widget);
        project.logic = logic;
        auto document = project.toJson();
        QCOMPARE(document.value("version").toString(), version);
        Project loaded;
        QString error;
        QVERIFY2(Project::fromJson(document, &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.toJson(), document);
        if (version == u"1.4") {
            document.insert("version", "1.3");
            QVERIFY(!Project::validate(document, &error));
            QVERIFY2(error.contains("UIDP 1.4"), qPrintable(error));
        }
    }

    void numericInputAndConversionUseUidp15()
    {
        Project p;
        const auto line = [](const QJsonObject &props) {
            return QJsonObject{{"id", "input"}, {"type", "LineEdit"}, {"properties", props}};
        };
        p.widgets = {line({{"inputType", "text"}, {"outOfRange", "reject"}, {"inputHint", ""}})};
        QCOMPARE(p.toJson().value("version").toString(), QStringLiteral("1.0"));
        const QJsonObject formula{{CommandEncoder::ValueExpression, "round(value * 10)"}};
        const QJsonArray rows{formula};
        const QJsonObject frame{{FrameTemplates::SendBindings, rows}};
        const QJsonObject poll{{ModbusPoll::EnableParameter, "run"}};
        const QList<QJsonObject> widgets{
            line({{"inputType", "integer"}, {"inputMin", "1"}, {"inputMax", "255"}}),
            line({{"inputType", "decimal"}}), line({{"inputHint", "rpm"}}),
            line({{"commandMode", "HEX"}, {"dataType", "uint16"}, {CommandEncoder::SendValueExpression, "value * 10"}}),
            {{"id", "gate"}, {"type", "ToggleSwitch"}, {"properties", QJsonObject{{"parameterName", "run"}}}},
            {{"id", "display"}, {"type", "NumericDisplay"}, {"binding", poll}},
            {{"id", "chart"}, {"type", "RealtimeChart"}, {"properties", QJsonObject{{"_curve_0_mbPollPeriodParameter", "ms"}}}},
            {{"id", "button"}, {"type", "PushButton"}, {"properties", QJsonObject{{"commandInputs", rows}}}},
            {{"id", "button"}, {"type", "PushButton"}, {"properties", frame}},
            {{"id", "button"}, {"type", "PushButton"}, {"properties", QJsonObject{{FrameTemplates::SendSequence, QJsonArray{frame}}}}}};
        for (const auto &widget : widgets) {
            p.widgets = {widget};
            auto doc = p.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.5"));
            // An author may have an unfinished mapping. The designer must keep it across a save.
            Project draft;
            QString error;
            QVERIFY2(Project::fromJsonForEditing(doc, &draft, &error), qPrintable(error));
            QCOMPARE(draft.toJson(), doc);
            doc.insert("version", "1.4");
            QVERIFY(!Project::fromJsonForEditing(doc, &draft, &error));
            QVERIFY2(error.contains("UIDP 1.5"), qPrintable(error));
        }
        p.widgets = {line({{"inputType", "decimal"}, {"inputMax", "25.5"}})};
        auto doc = p.toJson();
        Project loaded;
        QString error;
        QVERIFY2(Project::fromJson(doc, &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.toJson(), doc);
        doc.insert("version", "1.4");
        QVERIFY(!Project::fromJson(doc, &loaded, &error));
        QVERIFY2(error.contains("UIDP 1.5"), qPrintable(error));

        // A point-only project needs the new reader too, even if no widget references the point.
        p.widgets = {};
        p.logic = {{"points", QJsonArray{QJsonObject{{"name", "card"}, {"binding", poll}}}}};
        QCOMPARE(p.toJson().value("version").toString(), QStringLiteral("1.5"));
    }

    void malformedSendFormulaIsEditableButCannotRun()
    {
        Project p;
        const QJsonObject props{{"commandMode", "HEX"}, {"dataType", "uint16"},
                                {CommandEncoder::SendValueExpression, "value +"}};
        p.widgets = {QJsonObject{{"id", "edit"}, {"type", "LineEdit"}, {"properties", props}}};
        auto doc = p.toJson();
        Project draft;
        QString error;
        QVERIFY2(Project::fromJsonForEditing(doc, &draft, &error), qPrintable(error));
        QVERIFY(!Project::validate(doc, &error));
        QVERIFY2(error.contains(QStringLiteral("表达式")), qPrintable(error));
        const QJsonObject badRow{{"field", "speed"}, {CommandEncoder::ValueExpression, "T['other']"}};
        const QJsonObject badFrame{{FrameTemplates::SendBindings, QJsonArray{badRow}}};
        const QJsonObject button{{"id", "send"}, {"type", "PushButton"}, {"properties", QJsonObject{
            {"commandMode", "HEX"}, {FrameTemplates::SendSequence, QJsonArray{badFrame}}}}};
        const auto issues = widgetProtocolIssues(button, p);
        QVERIFY(std::any_of(issues.cbegin(), issues.cend(), [](const ProjectIssue &issue) {
            return issue.code == u"widget.sendExpression" && issue.slot == u"sendFrameSequence[0].sendFrameFieldBindings[0].valueExpression";
        }));
    }

    void validatesButtonTriggersAndReleaseOnlyTargets()
    {
        const auto button = [](const QJsonObject &props) {
            return QJsonObject{{"type", "PushButton"}, {"id", "jog"}, {"properties", props}};
        };
        Project project;
        QString error;
        for (const QString &key : {QStringLiteral("triggerMode"), QStringLiteral("releaseMbBitAction")}) {
            for (const auto &bad : {QJsonValue(""), QJsonValue("unknown"), QJsonValue(2)}) {
                project.widgets = {button({{key, bad}})};
                QVERIFY(!Project::validate(project.toJson(), &error));
                QVERIFY2(error.contains(key), qPrintable(error));
            }
            project.widgets = {button({{key, QJsonValue::Null}})};
            QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));
        }
        project.widgets = {QJsonObject{{"type", "SerialConfigCard"}, {"id", "a"}},
                           QJsonObject{{"type", "SerialConfigCard"}, {"id", "b"}},
                           button({{"triggerMode", ButtonTrigger::Momentary}, {"releaseCommand", "STOP"}})};
        QVERIFY(!Project::validate(project.toJson(), &error));
        QVERIFY2(error.contains("jog"), qPrintable(error));
    }

    void canChannelsRequireUidp14AndResolveEndpoints()
    {
        const auto card = [](const QJsonArray &channels) {
            return QJsonObject{{"type", "CanConfigCard"}, {"id", "can"},
                               {"properties", QJsonObject{{"canChannels", channels}}}};
        };
        const QJsonArray dual{QJsonObject{{"id", "can0"}}, QJsonObject{{"id", "CAN1"}}};
        Project project;
        project.widgets = {card({})};
        QVERIFY(project.toJson().value("version").toString() != u"1.4");
        project.widgets = {card(dual)};
        auto json = project.toJson();
        QCOMPARE(json.value("version").toString(), QStringLiteral("1.4"));
        QString error;
        QVERIFY2(Project::validate(json, &error), qPrintable(error));
        json.insert("version", "1.3");
        QVERIFY(!Project::validate(json, &error));
        QVERIFY(error.contains("UIDP 1.4"));

        const auto resolve = [&](RoutePurpose purpose, const QString &endpoint = {}, const QString &connection = "can") {
            return resolveProjectRoute(project.widgets, project.parserType(), RouteTransport::Can,
                                       {connection, endpoint}, purpose, &error);
        };
        for (auto purpose : {RoutePurpose::Binding, RoutePurpose::DataPoint, RoutePurpose::Send}) {
            QVERIFY(!resolve(purpose));
            QVERIFY(error.contains(QStringLiteral("请选择子通道")));
            const auto chosen = resolve(purpose, QStringLiteral("CAN1"));
            QVERIFY(chosen);
            QCOMPARE(chosen->endpoint, QStringLiteral("CAN1"));
        }
        QVERIFY(!resolve(RoutePurpose::Send, {}, {})); // Auto-selection finds the card, with two endpoints.
        const auto observe = resolve(RoutePurpose::Observe);
        QVERIFY(observe && observe->endpoint.isEmpty());
        QVERIFY(!resolve(RoutePurpose::Observe, QStringLiteral("CAN9")));
        QVERIFY(error.contains("CAN9"));
        project.widgets = {card({QJsonObject{{"id", "CAN3"}}})};
        const auto automatic = resolve(RoutePurpose::Send);
        QVERIFY(automatic);
        QCOMPARE(automatic->endpoint, QStringLiteral("CAN3"));
        QVERIFY(resolve(RoutePurpose::Observe)->endpoint.isEmpty());

        project.widgets = {card({})};
        QVERIFY(!resolve(RoutePurpose::Send, QStringLiteral("CAN0")));
        QVERIFY(error.contains(QStringLiteral("未启用多通道")));
        QVERIFY(resolve(RoutePurpose::Send));

        project.widgets = {card({QJsonObject{{"id", "can0"}}, QJsonObject{{"id", "CAN0"}}})};
        Project loaded;
        QVERIFY(!Project::fromJson(project.toJson(), &loaded, &error));
        QVERIFY(error.contains(QStringLiteral("重复的 CAN 子通道")));
    }

    void projectValidatesCanBindingCommandAndObserverEndpoints()
    {
        const QJsonObject card{{"type", "CanConfigCard"}, {"id", "can"},
            {"properties", QJsonObject{{"canChannels", QJsonArray{QJsonObject(), QJsonObject()}}}}};
        const auto widget = [](const char *type, const QJsonObject &properties, const QJsonObject &binding = {}) {
            return QJsonObject{{"type", type}, {"id", "widget"}, {"properties", properties}, {"binding", binding}};
        };
        const auto observer = [&](const char *type, const QString &endpoint) {
            return widget(type, {{"sourceCardId", "can"}, {"sourceEndpoint", endpoint}});
        };
        const auto pointBinding = [](const QString &endpoint) {
            return QJsonObject{{"parseMode", ParseMode::CanSignal}, {"canId", "100"}, {"canStartBit", 0},
                               {"canBitLength", 8}, {"sourceCardId", "can"}, {"sourceEndpoint", endpoint}};
        };
        Project project, loaded;
        QString error;
        for (const auto *type : {"CanMonitor", "LogBox", "DataRecvCard", "DataTable"}) {
            for (const auto &endpoint : {QString(), QStringLiteral("CAN1")}) {
                project.widgets = {card, observer(type, endpoint)};
                QVERIFY2(Project::fromJson(project.toJson(), &loaded, &error), qPrintable(error));
            }
            project.widgets = {card, observer(type, QStringLiteral("CAN9"))};
            QVERIFY(!Project::fromJson(project.toJson(), &loaded, &error));
            QVERIFY(error.contains("CAN9"));
        }
        for (const auto &endpoint : {QString(), QStringLiteral("CAN1")}) {
            const bool valid = !endpoint.isEmpty();
            project.widgets = {card, widget("NumericDisplay", {}, pointBinding(endpoint))};
            QCOMPARE(Project::validate(project.toJson(), &error), valid);
            project.widgets = {card, widget("RealtimeChart", {{"_curve_0_parseMode", ParseMode::CanField},
                {"_curve_0_key", "Speed"}, {"_curve_0_sourceCardId", "can"}, {"_curve_0_sourceEndpoint", endpoint}})};
            QCOMPARE(Project::validate(project.toJson(), &error), valid);
            project.widgets = {card, widget("PushButton", {{"commandMode", "CAN"}, {"command", "01"},
                {"canId", "100"}, {"commandTargetId", "can"}, {"commandEndpoint", endpoint}})};
            QCOMPARE(Project::validate(project.toJson(), &error), valid);
            project.widgets = {card};
            project.logic = {{"points", QJsonArray{QJsonObject{{"name", "reading"}, {"binding", pointBinding(endpoint)}}}}};
            QCOMPARE(Project::validate(project.toJson(), &error), valid);
            project.logic = {};
        }
        // The endpoint itself also requires 1.4 in a fragment referencing a card outside the document.
        project.widgets = {observer("CanMonitor", QStringLiteral("CAN0"))};
        auto json = project.toJson();
        QCOMPARE(json.value("version").toString(), QStringLiteral("1.4"));
        QVERIFY2(Project::fromJson(json, &loaded, &error, true), qPrintable(error));
        json.insert("version", "1.3");
        QVERIFY(!Project::fromJson(json, &loaded, &error, true));
    }

    void canMultiFrameRequiresUidp14()
    {
        Project project;
        const auto can = [](const QString &mode, const QString &address = {}) {
            return QJsonObject{{"id", "can"}, {"type", "CanConfigCard"},
                {"properties", QJsonObject{{"canTransport", mode}, {"canLocalAddress", address}}}};
        };
        project.widgets = {can(CanTransportMode::Off)};
        QVERIFY(project.toJson().value("version").toString() != "1.4");
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath("can.uidp");
        QString error;
        for (const QString &mode : {CanTransportMode::J1939, CanTransportMode::Gb27930, CanTransportMode::IsoTp}) {
            auto card = can(mode, QStringLiteral("0xF4"));
            auto properties = card.value("properties").toObject();
            properties.insert("canTpIntervalMs", CanTransportMode::defaultIntervalMs(mode));
            card.insert("properties", properties);
            project.widgets = {card};
            auto json = project.toJson();
            QCOMPARE(json.value("version").toString(), QStringLiteral("1.4"));
            QVERIFY2(project.save(path, &error), qPrintable(error));
            Project loaded;
            QVERIFY2(Project::load(path, &loaded, &error), qPrintable(error));
            QCOMPARE(loaded.toJson(), json);
            json.insert("version", "1.3");
            QVERIFY(!Project::validate(json, &error));
            QVERIFY(error.contains("UIDP 1.4"));
        }
        for (const QString &invalid : {QStringLiteral("FF"), QStringLiteral("GG")}) {
            project.widgets = {can(CanTransportMode::Gb27930, invalid)};
            QVERIFY(!Project::validate(project.toJson(), &error));
            QVERIFY(error.contains(invalid));
        }

        const auto bitWidget = [](int start, int length, const QString &type = {}) {
            return QJsonObject{{"id", "meter"}, {"type", "NumericDisplay"},
                {"binding", QJsonObject{{"parseMode", ParseMode::CanSignal}, {"sourceCardId", "can"},
                    {"canId", "1C1556F4"}, {"canStartBit", start}, {"canBitLength", length}, {"canValueType", type}}}};
        };
        project.widgets = {can(CanTransportMode::Off), bitWidget(511, 1)};
        QVERIFY(project.toJson().value("version").toString() != "1.4");
        for (const auto &widget : {bitWidget(512, 8), bitWidget(192, 136, QStringLiteral("ASCII"))}) {
            project.widgets = {can(CanTransportMode::Off), widget};
            const auto json = project.toJson();
            QCOMPARE(json.value("version").toString(), QStringLiteral("1.4"));
            Project loaded;
            QVERIFY2(Project::fromJson(json, &loaded, &error), qPrintable(error));
            QCOMPARE(loaded.toJson(), json);
        }
        project.widgets = {can(CanTransportMode::Off),
            QJsonObject{{"type", "RealtimeChart"}, {"properties", QJsonObject{
                {"_curve_0_parseMode", ParseMode::CanSignal}, {"_curve_0_sourceCardId", "can"},
                {"_curve_0_canId", "1C1556F4"}, {"_curve_0_canStartBit", 1024}, {"_curve_0_canBitLength", 16}}}}};
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.4"));
        QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));
    }

    void isoTpPairingPrefixesAndCanReplyWaitRequireUidp14()
    {
        Project project;
        QString error;
        const auto checkV14 = [&] {
            const auto current = project.toJson();
            QCOMPARE(current.value("version").toString(), QStringLiteral("1.4"));
            Project loaded;
            QVERIFY2(Project::fromJson(current, &loaded, &error), qPrintable(error));
            QCOMPARE(loaded.toJson(), current);
            auto older = current;
            older.insert("version", "1.3");
            QVERIFY(!Project::validate(older, &error));
            QVERIFY(error.contains("UIDP 1.4"));
        };
        const auto card = [](const QJsonObject &props) {
            return QJsonObject{{"id", "can"}, {"type", "CanConfigCard"}, {"properties", props}};
        };
        QJsonObject link{{"canTransport", CanTransportMode::IsoTp}};
        project.widgets = {card(link)};
        checkV14();
        for (const auto *invalid : {"", "  # cleared", "7E0:7E0"}) {
            link.insert("canIsoTpPairs", invalid);
            project.widgets = {card(link)};
            QVERIFY(!Project::validate(project.toJson(), &error));
            QVERIFY(error.contains(QStringLiteral("通道配对")));
        }
        link.insert("canIsoTpPairs", "18DA");
        link.insert("canIsoTpRole", IsoTpRole::Ecu);
        project.widgets = {card(link)};
        QVERIFY(!Project::validate(project.toJson(), &error));
        QVERIFY(error.contains(QStringLiteral("本地节点地址")));
        link.insert("canLocalAddress", "F4");
        project.widgets = {card(link)};
        checkV14();

        QJsonObject binding{{"parseMode", ParseMode::CanSignal}, {"sourceCardId", "can"}, {"canId", "7E8"},
                            {"canStartBit", 24}, {"canBitLength", 16}, {"canPrefix", "62 01 00"}};
        QJsonObject label{{"id", "voltage"}, {"type", "Label"}, {"binding", binding}};
        project.widgets = {card({}), label};
        checkV14();
        project.widgets = {card({})};
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "batteryVoltage"}, {"binding", binding}}}}};
        checkV14();
        project.logic = {};
        binding.insert("canPrefix", "g1");
        label.insert("binding", binding);
        project.widgets = {card({}), label};
        QVERIFY(!Project::validate(project.toJson(), &error));
        QVERIFY(error.contains("HEX"));

        const QJsonObject chart{{"curveCount", 1}, {"_curve_0_parseMode", ParseMode::CanSignal},
                                {"_curve_0_canId", "7E8"}, {"_curve_0_canBitLength", 1},
                                {"_curve_0_canPrefix", "62 01 00"}, {"_curve_0_sourceCardId", "can"}};
        for (const auto *type : {"RealtimeChart", "DigitalTimingChart"}) {
            project.widgets = {card({}), QJsonObject{{"id", "chart"}, {"type", type}, {"properties", chart}}};
            checkV14();
        }
        QJsonObject command{{"commandMode", "CAN"}, {"canId", "7E0"}, {"commandTargetId", "can"},
                            {"waitForReply", true}, {"replySuccess", "62 F1 90"}};
        const auto button = [&] {
            return QJsonObject{{"id", "send"}, {"type", "PushButton"}, {"properties", command}};
        };
        project.widgets = {card({}), button()};
        checkV14();
        command.insert("replyCanId", "7DF-7EF");
        project.widgets = {card({}), button()};
        QVERIFY(!Project::validate(project.toJson(), &error));
        QVERIFY(error.contains("CAN ID"));
        command.insert("replyCanId", "7E8");
        command.remove("waitForReply");
        project.widgets = {card({}), button()};
        checkV14();
    }

    void dataPointRenameFollowsReferencesWithoutChangingDeviceFields()
    {
        const QString renamed = QStringLiteral("新点'\"\\名");
        Project project;
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "L1"}, {"binding", QJsonObject{{"key", "L1"}}}},
                                               QJsonObject{{"name", "L10"}, {"binding", QJsonObject{{"key", "L10"}}}},
                                               QJsonObject{{"name", "total"}, {"expression", "T [ 'L1' ] + T[\"L1\"] + T['L10']"}}}},
                         {"alarms", QJsonArray{QJsonObject{{"id", "L1"}, {"text", "L1"}, {"condition", "T['L1'] > 0"}}}}};
        const QJsonObject binding{{"parseMode", "工程数据点"}, {"key", "L1"}};
        const QJsonObject raw{{"type", "NumericDisplay"}, {"binding", QJsonObject{{"key", "L1"}}}};
        project.widgets = {QJsonObject{{"type", "GroupBox"}, {"children", QJsonArray{
            QJsonObject{{"type", "NumericDisplay"}, {"binding", binding}, {"properties", QJsonObject{{"title", "L1"}}}},
            QJsonObject{{"type", "RealtimeChart"}, {"properties", QJsonObject{
                {"_curve_0_parseMode", "工程数据点"}, {"_curve_0_key", "L1"},
                {"_curve_1_key", "L1"}, {"_curve_7_parseMode", "工程数据点"}, {"_curve_7_key", "L1"}}}}, raw}}}};
        renameDataPoint(&project, "L1", renamed);
        const auto points = project.logic.value("points").toArray();
        QCOMPARE(points[0].toObject().value("name").toString(), renamed);
        QCOMPARE(points[0].toObject().value("binding").toObject().value("key").toString(), QStringLiteral("L1"));
        const auto formula = points[2].toObject().value("expression").toString();
        QCOMPARE(Expression::references(formula), QStringList({renamed, "L10"}));
        QCOMPARE(Expression::evaluate(formula, {}, [&](const QString &name) { return name == renamed ? 2 : 3; }).toInt(), 7);
        const auto alarm = project.logic.value("alarms").toArray()[0].toObject();
        QCOMPARE(Expression::references(alarm.value("condition").toString()), QStringList({renamed}));
        QCOMPARE(alarm.value("id").toString(), QStringLiteral("L1"));
        QCOMPARE(alarm.value("text").toString(), QStringLiteral("L1"));
        const auto children = project.widgets[0].toObject().value("children").toArray();
        QCOMPARE(children[0].toObject().value("binding").toObject().value("key").toString(), renamed);
        QCOMPARE(children[0].toObject().value("properties").toObject().value("title").toString(), QStringLiteral("L1"));
        const auto props = children[1].toObject().value("properties").toObject();
        QCOMPARE(props.value("_curve_0_key").toString(), renamed);
        QCOMPARE(props.value("_curve_7_key").toString(), renamed); // retain references in temporarily hidden curves
        QCOMPARE(props.value("_curve_1_key").toString(), QStringLiteral("L1"));
        QCOMPARE(children[2].toObject(), raw);
    }

    void projectDataRoundTripsAndRejectsBrokenDependencies()
    {
        Project project;
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.0"));
        project.widgets = {QJsonObject{{"id", "A"}, {"type", "TcpConfigCard"}},
                           QJsonObject{{"type", "NumericDisplay"},
                                       {"binding", QJsonObject{{"parseMode", "工程数据点"}, {"key", "total"}}}}};
        project.logic = {
            {"points", QJsonArray{QJsonObject{{"name", "input"},
                                              {"binding", QJsonObject{{"key", "value"}, {"sourceCardId", "A"}}}},
                                  QJsonObject{{"name", "total"}, {"expression", "T[\"input\"] * 2"}}}}};
        auto json = project.toJson();
        QCOMPARE(json.value("version").toString(), QStringLiteral("1.3"));
        Project loaded;
        QString error;
        QVERIFY2(Project::fromJson(json, &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.toJson(), json);
        json.insert("version", "1.2");
        QVERIFY(!Project::validate(json, &error));
        auto points = project.logic.value("points").toArray();
        points[0] = QJsonObject{{"name", "input"}, {"expression", "T[\"total\"]"}};
        project.logic.insert("points", points);
        QVERIFY(!Project::validate(project.toJson(), &error));
        QVERIFY(error.contains(QStringLiteral("循环")));
        points[0] = QJsonObject{{"name", "input"}, {"expression", "T[\"missing\"]"}};
        project.logic.insert("points", points);
        QVERIFY(!Project::validate(project.toJson(), &error));
    }

    void enumTablesRoundTripAndRequireCapableRuntime()
    {
        Project project;
        const QJsonObject binary{{"id", "lamp"}, {"type", "LEDIndicator"},
                                 {"properties", QJsonObject{{"onValue", "RUN"}, {"offValue", "STOP"}}}};
        project.widgets = {binary};
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.0"));
        project.widgets.append(QJsonObject{{"type", "NumericDisplay"},
            {"properties", QJsonObject{{"displayFormat", "枚举"}, {"textList", "1=Running|#008040"}}}});
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.3"));

        project.enumTables = {{"Pump", "1=Running|#008040\n2=Warning|#e0a000"}};
        QJsonObject props{{"stateMode", "多状态"}, {"enumTable", "Pump"}, {"ledEffects", QJsonObject{{"2.0", "slow"}}}};
        project.widgets[0] = QJsonObject{{"type", "LEDIndicator"}, {"properties", props}};
        auto json = project.toJson();
        QCOMPARE(json.value("version").toString(), QStringLiteral("1.4"));
        QString error;
        Project loaded;
        QVERIFY2(Project::fromJson(json, &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.toJson(), json);
        json.insert("version", "1.3");
        QVERIFY(!Project::validate(json, &error));
        json = project.toJson();
        json.remove("enumTables");
        QVERIFY(!Project::validate(json, &error));
        json.insert("enumTables", QJsonObject{{"Pump", "1=Running\n1.0=Warning"}});
        QVERIFY(!Project::validate(json, &error));
        props.insert("ledEffects", QJsonObject{{"2", "slow"}, {"2.0", "fast"}});
        project.widgets[0] = QJsonObject{{"type", "LEDIndicator"}, {"properties", props}};
        QVERIFY(!Project::validate(project.toJson(), &error));
    }

    void enumSelectionSendsTheDeviceCodeAndRequestedTerminator()
    {
        const QJsonObject tables{{"modes", "10=Manual\n42=Auto\n90=Service"}};
        const auto options = CommandEncoder::selectionOptions({}, QStringLiteral("modes"), tables);
        QCOMPARE(options.size(), 3);
        const auto props = normalizedWidgetProperties(QStringLiteral("ComboBox"),
            {{"commandMode", "文本"}, {"commandTemplate", "MODE={value}"}, {"commandNewline", "\n"}});
        const auto result = CommandEncoder::selectionFromProperties(props, options[1]);
        QVERIFY2(result.command, qPrintable(result.error));
        QCOMPARE(result.command->bytes, QByteArray("MODE=42\n"));
    }

    void colorRangesRequireCapableRuntime()
    {
        Project project;
        QJsonObject gauge{{"type", "GaugeMeter"}, {"id", "gauge"}};
        const QJsonArray ranges{QJsonObject{{"color", "#008040"}}, QJsonObject{{"min", 8}, {"color", "#e0a000"}}};
        project.widgets = {gauge};
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.0"));
        gauge.insert("properties", QJsonObject{{"colorRanges", ranges}});
        project.widgets[0] = gauge;
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.4"));
        QString error;
        QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));
        auto older = project.toJson();
        older.insert("version", "1.3");
        QVERIFY(!Project::validate(older, &error));
        auto invalid = ranges;
        invalid.append(QJsonObject{{"min", 7.99}, {"color", "#ffffff"}});
        gauge.insert("properties", QJsonObject{{"colorRanges", invalid}});
        project.widgets[0] = gauge;
        QVERIFY(!Project::validate(project.toJson(), &error));
    }

    void waitingForAReplyRequiresUidp14WhenEnabled()
    {
        Project project;
        const auto setButton = [&project](bool wait, bool confirm) {
            project.widgets = {QJsonObject{{"type", "PushButton"}, {"id", "send"},
                {"properties", QJsonObject{{"waitForReply", wait}, {"replySuccess", "OK"}, {"confirmBeforeSend", confirm}}}}};
        };
        QString error;
        Project loaded;
        for (bool confirm : {false, true}) {
            setButton(false, confirm);
            const auto legacy = project.toJson();
            QCOMPARE(legacy.value("version").toString(), confirm ? QStringLiteral("1.3") : QStringLiteral("1.0"));
            QVERIFY2(Project::fromJson(legacy, &loaded, &error), qPrintable(error));
            QCOMPARE(loaded.toJson(), legacy);
        }

        setButton(true, false);
        const auto current = project.toJson();
        QCOMPARE(current.value("version").toString(), QStringLiteral("1.4"));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("reply.uidp"));
        QVERIFY2(project.save(path, &error), qPrintable(error));
        QVERIFY2(Project::load(path, &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.toJson(), current);
        for (const auto &version : {QStringLiteral("1.0"), QStringLiteral("1.2"), QStringLiteral("1.3")}) {
            auto older = current;
            older.insert("version", version);
            QVERIFY(!Project::validate(older, &error));
            QCOMPARE(error, QStringLiteral("此工程需要使用 UIDP 1.4 格式"));
            QVERIFY(!Project::fromJson(older, &loaded, &error));
        }
    }

    void explicitRoutesRoundTripAndRequireCapableRuntime()
    {
        Project project;
        project.widgets={QJsonObject{{"id","link"},{"type","CanConfigCard"}},QJsonObject{{"id","switch"},{"type","ToggleSwitch"},{"properties",QJsonObject{{"commandMode","CAN"},{"commandTargetId","link"}}}}};
        const auto json=project.toJson(); QCOMPARE(json.value("version").toString(),QStringLiteral("1.2"));
        QString error; Project loaded; QVERIFY2(Project::fromJson(json,&loaded,&error),qPrintable(error)); QCOMPARE(loaded.toJson(),json);
        auto older=json; older.insert("version","1.1"); QVERIFY(!Project::validate(older,&error));
        auto missing=json; auto widgets=missing.value("widgets").toArray(); widgets.removeAt(0); missing.insert("widgets",widgets);
        QVERIFY(!Project::validate(missing,&error)); QVERIFY(Project::validate(missing,&error,true)); // clipboard reference

        project.widgets = {
            QJsonObject{{"id", "*"}, {"type", "CanConfigCard"}},
            QJsonObject{{"id", "switch"}, {"type", "ToggleSwitch"},
                        {"properties", QJsonObject{{"commandMode", "CAN"}, {"commandTargetId", "*"}}}},
        };
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.2"));
        QVERIFY2(Project::fromJson(project.toJson(), &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.widgets, project.widgets);

        project.widgets = {QJsonObject{{"id", "publish"}, {"type", "PushButton"},
                                        {"properties", QJsonObject{{"commandMode", "文本"}, {"commandEndpoint", "*"}}}}};
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.2"));

        project.widgets = {QJsonObject{{"id", "can"}, {"type", "CanConfigCard"}},
            QJsonObject{{"id", "send"}, {"type", "DataSendCard"}, {"properties", QJsonObject{{"commandTargetId", "can"}}}}};
        auto oldCanSendCard = project.toJson();
        oldCanSendCard.insert("version", "1.3");
        QVERIFY2(Project::fromJson(oldCanSendCard, &loaded, &error), qPrintable(error));
        QVERIFY(!Project::validate(loaded.toJson(), &error)); // Choose the CAN format before saving the new configuration.
    }

    void registryHasEveryDesignerWidget()
    {

        const WidgetMeta *button = WidgetRegistry::instance().find("PushButton");
        QVERIFY(button);
        QCOMPARE(button->defaultProperties().value("text").toString(), QStringLiteral("按钮"));
        QVERIFY(WidgetRegistry::instance().find("TabWidget")->container);
    }

    void examplesLoadAndRoundTrip_data()
    {
        QTest::addColumn<QString>("path");
        QDirIterator it(QStringLiteral(FHMI_EXAMPLES_DIR), {QStringLiteral("*.uidp")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            QTest::newRow(qPrintable(QFileInfo(path).fileName())) << path;
        }
    }

    void s7VersionAndReferences()
    {
        Project project;
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.0"));
        const QJsonObject card{{"type", "S7ConfigCard"}, {"id", "plc"}};
        const QJsonObject display{{"type", "NumericDisplay"}, {"id", "value"},
                                 {"binding", QJsonObject{{"parseMode", "S7"}, {"sourceCardId", "plc"},
                                                         {"s7", QJsonObject{{"address", "DB1.DBD4"}, {"dataType", "REAL"}}}}}};
        project.widgets = {card, display};
        auto document = project.toJson();
        QCOMPARE(document.value("version").toString(), QStringLiteral("1.1"));
        QString error;
        QVERIFY2(Project::validate(document, &error), qPrintable(error));
        document.insert("version", "1.0");
        QVERIFY(!Project::validate(document, &error));
        document.insert("version", "1.1");
        document.insert("widgets", QJsonArray{display});
        QVERIFY(!Project::validate(document, &error));
        // A selection can retain a connection outside that selection; a full project cannot.
        QVERIFY2(Project::validate(document, &error, true), qPrintable(error));
        project.widgets = {QJsonObject{{"type", "PushButton"}, {"id", "button"},
                                      {"properties", QJsonObject{{"commandMode", "文本"},
                                                                  {"s7Command", QJsonObject{{"address", "DB1.DBD4"}, {"dataType", "REAL"}}}}}}};
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.0"));

        // v0.7 kept the last S7 card ID even after a non-S7 mode was selected.
        const QJsonObject legacy{{"version", "1.1"}, {
            "widgets", QJsonArray{card, display, QJsonObject{
                {"type", "PushButton"}, {"id", "text"},
                {"binding", QJsonObject{{"parseMode", "键值匹配"}, {"sourceCardId", "plc"}, {"key", "speed"}}},
                {"properties", QJsonObject{{"commandMode", "文本"}, {"commandTargetId", "plc"}}}}}}};
        Project restored;
        QVERIFY2(Project::fromJson(legacy, &restored, &error), qPrintable(error));
        QCOMPARE(restored.widgets.at(1).toObject(), display);
        const auto migrated = restored.widgets.at(2).toObject();
        QVERIFY(!migrated.value("properties").toObject().contains("commandTargetId"));
        QVERIFY(!migrated.value("binding").toObject().contains("sourceCardId"));
        QCOMPARE(restored.toJson().value("version").toString(), QStringLiteral("1.1"));

        QJsonObject draftSlider{{"type", "Slider"}, {"id", "slider"}};
        QJsonObject sliderProps{{"sendOnChange", false}, {"commandMode", "S7"}, {"commandTargetId", "deleted"}};
        draftSlider.insert("properties", sliderProps);
        const QJsonObject chart{{"type", "RealtimeChart"}, {"id", "chart"},
            {"properties", QJsonObject{{"curveCount", 1}, {"_curve_1_parseMode", "S7"},
                {"_curve_1_sourceCardId", "deleted"}}}};
        project.widgets = {draftSlider, chart};
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.0"));
        QVERIFY2(Project::fromJson(project.toJson(), &restored, &error), qPrintable(error));
        QCOMPARE(restored.widgets, project.widgets);

        sliderProps.insert("sendOnChange", true);
        draftSlider.insert("properties", sliderProps);
        project.widgets = {draftSlider, chart};
        QVERIFY(!Project::validate(project.toJson(), &error));
    }

    void canOutputConfigurationNeedsCapableRuntime()
    {
        QJsonObject can{{"type", "CanConfigCard"}, {"id", "can"}};
        for (const auto &props : {
                 QJsonObject{{"canTxInitialState", "HMI=IO"}},
                 QJsonObject{{"defaultAdapter", "ZLG"}, {"zlgCustomTiming", "00,1C"}},
                 QJsonObject{{"defaultAdapter", "ZLG"}, {"zlgSamplePoint", "87.5%"}},
             }) {
            can.insert("properties", props);
            Project project;
            project.widgets = {can};
            auto saved = project.toJson();
            QString error;
            QCOMPARE(saved.value("version").toString(), QStringLiteral("1.3"));
            QVERIFY2(Project::validate(saved, &error), qPrintable(error));
            saved.insert("version", "1.0");
            QVERIFY(!Project::validate(saved, &error));
        }

        // The generic fields were already used by PCAN. A legacy file retains them.
        const QJsonObject oldTiming{{"defaultAdapter", "ZLG"}, {"defaultSamplePoint", "87.5%"},
                                    {"customTiming", "1,13,2,1"}};
        can.insert("properties", oldTiming);
        Project loaded;
        QString error;
        QVERIFY2(Project::fromJson(QJsonObject{{"version", "1.0"}, {"widgets", QJsonArray{can}}}, &loaded, &error),
                 qPrintable(error));
        QCOMPARE(loaded.widgets.first().toObject().value("properties").toObject(), oldTiming);
        QCOMPARE(loaded.toJson().value("version").toString(), QStringLiteral("1.0"));
    }

    void examplesLoadAndRoundTrip()
    {
        QFETCH(QString, path);
        const auto resetPacks = qScopeGuard([] { SvgWidgetPackRegistry::instance().discoverPacksForProjectDir({}); });
        Project project;
        QString error;
        QVERIFY2(Project::load(path, &project, &error), qPrintable(error));
        QVERIFY(!project.widgets.isEmpty());
        Project editable;
        QVERIFY2(Project::loadForEditing(path, &editable, &error), qPrintable(error));
        QCOMPARE(editable.toJson(), project.toJson());

        QTemporaryDir dir;
        // Preserve project-local widget-packs/ alongside the copied .uidp when present.
        const QDir srcPackDir(QFileInfo(path).dir().filePath(QStringLiteral("widget-packs")));
        if (srcPackDir.exists()) {
            const QString dstPackDir = dir.filePath(QStringLiteral("widget-packs"));
            QVERIFY(QDir().mkpath(dstPackDir));
            const QFileInfoList packFiles =
                srcPackDir.entryInfoList({QStringLiteral("*.fhmipack")}, QDir::Files | QDir::Readable);
            for (const QFileInfo &pf : packFiles) {
                QVERIFY(QFile::copy(pf.absoluteFilePath(), QDir(dstPackDir).filePath(pf.fileName())));
            }
        }
        const QString copy = dir.filePath("copy.uidp");
        QVERIFY2(project.save(copy, &error), qPrintable(error));
        Project reloaded;
        QVERIFY2(Project::load(copy, &reloaded, &error), qPrintable(error));
        QCOMPARE(reloaded.toJson(), project.toJson());
    }

    void allExamplesOperateViaDataPoints()
    {
        QDirIterator it(QStringLiteral(FHMI_EXAMPLES_DIR), {QStringLiteral("*.uidp")}, QDir::Files,
                        QDirIterator::Subdirectories);
        int count = 0;
        QStringList allErrors;
        while (it.hasNext()) {
            const QString path = it.next();
            ++count;
            Project project;
            QString error;
            if (!Project::load(path, &project, &error)) {
                allErrors.append(path + u": load failed: " + error);
                continue;
            }
            const QJsonArray points = project.logic.value(QStringLiteral("points")).toArray();
            if (points.isEmpty())
                allErrors.append(path + QStringLiteral(": has no engineering data points"));
            const auto report = inspectProject(project);
            for (const auto &issue : report.issues) {
                // Tutorial 16 intentionally omits a link card so the "压力过高" alarm demonstrates a waiting state.
                if (path.endsWith(QStringLiteral("16-输入与状态筛选.uidp")) && issue.code == u"point.source")
                    continue;
                allErrors.append(path + u": diagnostic " + issue.code + u":" + issue.slot + u":" + issue.message);
            }
            visitWidgets(project.widgets, [&](const QJsonObject &widget) {
                const QString id = widget.value(QStringLiteral("id")).toString();
                const QString type = widget.value(QStringLiteral("type")).toString();
                const QJsonObject props = widget.value(QStringLiteral("properties")).toObject();
                const QJsonObject binding = widget.value(QStringLiteral("binding")).toObject();
                const QString mode = binding.value(QStringLiteral("parseMode")).toString();
                if (!mode.isEmpty() && mode != ParseMode::None && mode != ParseMode::DataPoint) {
                    allErrors.append(path + QStringLiteral(": widget %1 uses direct parseMode %2").arg(id, mode));
                }
                if (type == QLatin1String("RealtimeChart") ||
                    (type == QLatin1String("DigitalTimingChart") && TimingSource::usesChannels(props))) {
                    const int curves = chartCurveCount(type, props);
                    for (int i = 0; i < curves; ++i) {
                        const QJsonObject curve = chartCurveBinding(props, i);
                        const QString curveMode = curve.value(QStringLiteral("parseMode")).toString();
                        if (!curveMode.isEmpty() && curveMode != ParseMode::None && curveMode != ParseMode::DataPoint) {
                            allErrors.append(
                                path + QStringLiteral(": chart %1 curve %2 uses direct parseMode %3").arg(id).arg(i).arg(curveMode));
                        }
                    }
                }
                return true;
            });
        }
        QVERIFY2(allErrors.isEmpty(), qPrintable(allErrors.join(QLatin1Char('\n'))));
        QVERIFY2(count >= 37, qPrintable(QStringLiteral("Expected at least 37 examples, found %1").arg(count)));
    }

    void rejectsInvalidDocuments_data()
    {
        QTest::addColumn<QByteArray>("json");
        QTest::newRow("version") << QByteArray(R"({"version":"2.0"})");
        QTest::newRow("canvas") << QByteArray(R"({"canvas":{"width":0}})");
        QTest::newRow("unknown type") << QByteArray(R"({"widgets":[{"type":"Nope"}]})");
        QTest::newRow("duplicate id") << QByteArray(R"({"widgets":[{"type":"Label","id":"a"},{"type":"Label","id":"a"}]})");
        QTest::newRow("zero size") << QByteArray(R"({"widgets":[{"type":"Label","geometry":{"w":0}}]})");
        QTest::newRow("parser") << QByteArray(R"({"serial":{"parser":"xml"}})");
        QTest::newRow("tab index") << QByteArray(R"({"widgets":[{"type":"Label","tabIndex":-1}]})");
        QTest::newRow("nested") << QByteArray(R"({"widgets":[{"type":"TabWidget","children":[{"type":"Bad"}]}]})");
        QTest::newRow("period")
            << QByteArray(R"({"widgets":[{"type":"Label","binding":{"parseMode":"Modbus","mbPeriod":60001}}]})");
    }

    void rejectsInvalidDocuments()
    {
        QFETCH(QByteArray, json);
        QString error;
        Project project;
        QVERIFY(!Project::fromJson(QJsonDocument::fromJson(json).object(), &project, &error));
        QVERIFY(!error.isEmpty());
    }

    // A link card's own frame format is checked as the card would build its parser.
    void checksCardFrameFormats_data()
    {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<QString>("error");
        QTest::newRow("not an object")
            << QByteArray(
                   R"json({"widgets":[{"type":"SerialConfigCard","id":"uart","properties":{"parserConfig":[]}}]})json")
            << QStringLiteral("卡片 uart 的 parserConfig 必须是对象");
        QTest::newRow("own mode")
            << QByteArray(R"json({"widgets":[{"type":"TcpConfigCard","id":"tcp","properties":{"defaultParser":"hex",
                "parserConfig":{"checksum":"CRC32"}}}]})json")
            << QStringLiteral("卡片 tcp: HEX 校验设置无效");
        QTest::newRow("inherited format ignores dormant override")
            << QByteArray(R"json({"serial":{"parser":"hex","parserConfig":{}},"widgets":[{"type":"MqttConfigCard",
                "id":"mqtt","properties":{"parserConfig":{"footer":""}}}]})json")
            << QString();
        QTest::newRow("line")
            << QByteArray(R"json({"widgets":[{"type":"VBoxLayout","children":[{"type":"SerialConfigCard","id":"s",
                "properties":{"defaultParser":"line","parserConfig":{"separator":""}}}]}]})json")
            << QStringLiteral("卡片 s: 行分隔符不能为空");
        QTest::newRow("line encoding")
            << QByteArray(R"json({"widgets":[{"type":"TcpConfigCard","id":"t","properties":{"defaultParser":"line",
                "parserConfig":{"encoding":"latin-1"}}}]})json")
            << QStringLiteral("卡片 t: 编码只能是 utf-8、gbk 或 ascii");
        QTest::newRow("project line keys")
            << QByteArray(R"json({"serial":{"parser":"line","parserConfig":{"kvSeparator":"=>"}}})json")
            << QStringLiteral("键值分隔符只能是 = 或 :");
        QTest::newRow("project terminator")
            << QByteArray(R"json({"serial":{"parser":"line","parserConfig":{"terminator":""}}})json")
            << QStringLiteral("行结束符不能为空");
        QTest::newRow("modbus ascii")
            << QByteArray(R"json({"serial":{"parser":"modbus_ascii"},"widgets":[{"type":"SerialConfigCard","id":"a",
                "properties":{"defaultParser":"modbus_ascii","parserConfig":{}}},
                {"type":"MqttConfigCard","id":"m","properties":{"defaultParser":"line",
                "parserConfig":{"terminator":";","kvSeparator":":","encoding":"GBK"}}}]})json")
            << QString();
        QTest::newRow("valid")
            << QByteArray(R"json({"widgets":[{"type":"SerialConfigCard","id":"a","properties":{"defaultParser":"hex",
                "parserConfig":{"header":"7E","footer":"","idleTimeout":20}}},
                {"type":"TcpConfigCard","id":"b","properties":{"parserConfig":{}}}]})json")
            << QString();
    }

    void checksCardFrameFormats()
    {
        QFETCH(QByteArray, json);
        QFETCH(QString, error);
        QString message;
        Project project;
        QCOMPARE(Project::fromJson(QJsonDocument::fromJson(json).object(), &project, &message), error.isEmpty());
        QCOMPARE(message, error);
    }

    void modbusPollParameterReferencesSurviveRenameAndValidation()
    {
        const QJsonObject binding{{"parseMode", ParseMode::Modbus}, {"sourceCardId", "plc"},
                                  {ModbusPoll::EnableParameter, "autoRead"}, {ModbusPoll::PeriodParameter, "pollMs"}};
        Project project;
        project.widgets = {
            QJsonObject{{"type", "TcpConfigCard"}, {"id", "plc"}, {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}}}},
            QJsonObject{{"type", "NumericDisplay"}, {"id", "value"}, {"binding", binding}},
            QJsonObject{{"type", "RealtimeChart"}, {"id", "trend"}, {"properties", QJsonObject{
                {"_curve_0_parseMode", ParseMode::Modbus}, {"_curve_0_sourceCardId", "plc"},
                {"_curve_0_mbPollEnableParameter", "autoRead"}, {"_curve_0_mbPollPeriodParameter", "pollMs"}}}},
            QJsonObject{{"type", "ToggleSwitch"}, {"id", "switch"}, {"properties", QJsonObject{
                {"parameterName", "autoRead"}, {"commandMode", "Modbus"}, {"commandTargetId", "previousCard"}}},
                {"binding", QJsonObject{{"parseMode", ParseMode::DataPoint}, {"key", "previousPoint"}}}}};
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "autoRead"}, {"initialValue", false}},
            QJsonObject{{"name", "pollMs"}, {"initialValue", 0}}, QJsonObject{{"name", "sensor"}, {"binding", binding}}}}};

        QString error;
        Project roundTrip;
        QVERIFY2(Project::validate(project.toJson(), &error, false, &roundTrip), qPrintable(error));
        QCOMPARE(collectDataPointReferences(roundTrip, "autoRead").size(), 4);
        QCOMPARE(collectDataPointReferences(roundTrip, "pollMs").size(), 3);
        renameDataPoint(&roundTrip, "autoRead", "enabled");
        renameDataPoint(&roundTrip, "pollMs", "period");
        QVERIFY(collectDataPointReferences(roundTrip, "autoRead").isEmpty());
        QVERIFY(collectDataPointReferences(roundTrip, "pollMs").isEmpty());
        QCOMPARE(collectDataPointReferences(roundTrip, "enabled").size(), 4);
        QCOMPARE(collectDataPointReferences(roundTrip, "period").size(), 3);
        QVERIFY2(Project::validate(roundTrip.toJson(), &error), qPrintable(error));

        auto points = roundTrip.logic.value("points").toArray();
        auto interval = points.at(1).toObject();
        interval.insert("initialValue", 1.5);
        points.replace(1, interval);
        roundTrip.logic.insert("points", points);
        QVERIFY(!Project::validate(roundTrip.toJson(), &error));
        QVERIFY(error.contains(QStringLiteral("0–60000")));
        QVERIFY2(Project::fromJson(roundTrip.toJson(), &project, &error), qPrintable(error));
        const auto issues = collectProjectIssues(project);
        QVERIFY(std::any_of(issues.cbegin(), issues.cend(), [](const auto &issue) {
            return issue.ownerKind == ProjectOwnerKind::DataPoint && issue.ownerKey == u"sensor" &&
                   issue.slot == u"binding.mbPollPeriodParameter";
        }));
    }

    // There is no Modbus card any more: a project with one is refused as any unknown type is, with no
    // upgrade, wherever it sits. A Modbus binding or chart curve names a register table; 响应内序号 is an
    // error. Other parse modes ignore mbArea.
    void checksModbusKeys_data()
    {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<QString>("error");
        QTest::newRow("Modbus card")
            << QByteArray(R"json({"widgets":[{"type":"ModbusConfigCard","id":"bus","properties":{"defaultPoll":500,
                "timeout":1000}}]})json")
            << QStringLiteral("未知控件类型: ModbusConfigCard");
        QTest::newRow("Modbus card in a group")
            << QByteArray(R"json({"widgets":[{"type":"GroupBox","id":"box","children":[
                {"type":"ModbusConfigCard","id":"bus"}]}]})json")
            << QStringLiteral("未知控件类型: ModbusConfigCard");
        QTest::newRow("in response")
            << QByteArray(R"json({"widgets":[{"type":"NumericDisplay","id":"pv",
                "binding":{"parseMode":"Modbus","mbArea":"响应内序号","mbRegIndex":0}}]})json")
            << QStringLiteral("控件 pv 的 mbArea 只能是 保持寄存器、输入寄存器、线圈、离散输入");
        QTest::newRow("not Modbus")
            << QByteArray(R"json({"widgets":[{"type":"NumericDisplay","id":"pv",
                "binding":{"parseMode":"键值匹配","key":"t","mbArea":"响应内序号","mbDataType":"unknown",
                           "mbRegOrder":"unknown"}}]})json")
            << QString();
        QTest::newRow("Modbus defaults")
            << QByteArray(R"json({"widgets":[{"type":"NumericDisplay","id":"pv",
                "binding":{"parseMode":"Modbus","mbDataType":null,"mbRegOrder":null}}]})json")
            << QString();
        QTest::newRow("curve")
            << QByteArray(R"json({"widgets":[{"type":"RealtimeChart","id":"trend","properties":{"curveCount":2,
                "_curve_0_parseMode":"Modbus","_curve_0_mbArea":"线圈",
                "_curve_1_parseMode":"Modbus","_curve_1_mbArea":"响应内序号"}}]})json")
            << QStringLiteral("控件 trend 的 _curve_1_mbArea 只能是 保持寄存器、输入寄存器、线圈、离散输入");
        QTest::newRow("period")
            << QByteArray(R"json({"widgets":[{"type":"NumericDisplay","id":"pv",
                "binding":{"parseMode":"Modbus","mbArea":"保持寄存器","mbPeriod":250}}]})json")
            << QString();
        QTest::newRow("valid binding bit")
            << QByteArray(R"json({"version":"1.3","widgets":[{"type":"LEDIndicator","id":"led",
                "binding":{"parseMode":"Modbus","mbArea":"保持寄存器","mbRegIndex":10,"mbBit":7}}]})json")
            << QString();
        QTest::newRow("invalid binding bit")
            << QByteArray(R"json({"widgets":[{"type":"LEDIndicator","id":"led",
                "binding":{"parseMode":"Modbus","mbArea":"保持寄存器","mbRegIndex":10,"mbBit":16}}]})json")
            << QStringLiteral("控件 led 的 mbBit 必须是 -1–15 的整数");
        QTest::newRow("invalid toggle bit")
            << QByteArray(R"json({"widgets":[{"type":"ToggleSwitch","id":"sw",
                "properties":{"commandMode":"Modbus","mbArea":"保持寄存器位","mbAddress":10,"mbBit":-1}}]})json")
            << QStringLiteral("控件 sw 的 mbBit 必须是 0–15 的整数");
        QTest::newRow("invalid button bit")
            << QByteArray(R"json({"widgets":[{"type":"PushButton","id":"btn",
                "properties":{"commandMode":"Modbus","mbFunc":"06 写单寄存器","mbAddress":10,"mbBit":20}}]})json")
            << QStringLiteral("控件 btn 的 mbBit 必须是 -1–15 的整数");
        QTest::newRow("invalid bit action")
            << QByteArray(R"json({"version":"1.3","widgets":[{"type":"PushButton","id":"btn",
                "properties":{"commandMode":"Modbus","mbFunc":"06 写单寄存器","mbAddress":10,"mbBit":2,"mbBitAction":"清零"}}]})json")
            << QStringLiteral("控件 btn 的 mbBitAction 只能是 置位、复位、取反");
    }

    void checksModbusKeys()
    {
        QFETCH(QByteArray, json);
        QFETCH(QString, error);
        const QJsonObject document = QJsonDocument::fromJson(json).object();
        QString message;
        Project project;
        QCOMPARE(Project::fromJson(document, &project, &message), error.isEmpty());
        QCOMPARE(message, error);
        if (error.isEmpty()) { // loaded as written
            QCOMPARE(project.widgets, document.value("widgets").toArray());
        }
        QVERIFY(!WidgetRegistry::instance().find("ModbusConfigCard"));
    }

    void extendedModbusFieldsRequireUidp14()
    {
        const auto projectFor = [](QStringView location, const QJsonValue &type, const QJsonValue &order) {
            Project project;
            project.widgets.append(QJsonObject{{"id", "plc"}, {"type", "TcpConfigCard"},
                {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}}}});
            const QJsonObject binding{{"parseMode", "Modbus"}, {"mbDataType", type}, {"mbRegOrder", order}};
            if (location == u"point") {
                project.logic.insert("points", QJsonArray{QJsonObject{{"name", "Register"}, {"binding", binding}}});
            } else if (location == u"binding") {
                project.widgets.append(QJsonObject{{"id", "pv"}, {"type", "NumericDisplay"}, {"binding", binding}});
            } else if (location == u"curve") {
                project.widgets.append(QJsonObject{{"id", "chart"}, {"type", "RealtimeChart"},
                    {"properties", QJsonObject{{"curveCount", 2}, {"_curve_1_parseMode", "Modbus"},
                                               {"_curve_1_mbDataType", type}, {"_curve_1_mbRegOrder", order}}}});
            } else {
                QJsonObject props{{"commandMode", "Modbus"}, {"mbFunc", "16 写多个寄存器"}, {"mbRegOrder", order}};
                if (location == u"row" || location == u"legacy row") {
                    project.widgets.append(QJsonObject{{"id", "input"}, {"type", "LineEdit"}});
                    props.insert(location == u"row" ? QStringLiteral("commandInputs") : QStringLiteral("mbWriteInputs"),
                                 QJsonArray{QJsonObject{{"inputId", "input"}, {"dataType", type}}});
                } else {
                    props.insert("mbDataType", type);
                }
                project.widgets.append(QJsonObject{{"id", "write"}, {"type", "PushButton"}, {"properties", props}});
            }
            return project;
        };
        for (const QString &location : QStringList{"binding", "point", "curve", "command", "row", "legacy row"}) {
            const auto legacy = projectFor(location, "float32", "小端(CD AB)").toJson();
            const bool v13 = location == u"point" || location == u"row" || location == u"legacy row";
            QCOMPARE(legacy.value("version").toString(), v13 ? QStringLiteral("1.3") : QStringLiteral("1.0"));
            QString error;
            QVERIFY2(Project::validate(legacy, &error), qPrintable(location + u' ' + error));

            const QList<QPair<QString, QString>> extended{
                {"uint64", "大端(AB CD)"}, {"int64", "小端(CD AB)"}, {"float64", "大端(AB CD)"},
                {"float32", "大端字节交换(BA DC)"}, {"uint32", "小端字节交换(DC BA)"}};
            for (const auto &[type, order] : extended) {
                auto document = projectFor(location, type, order).toJson();
                QCOMPARE(document.value("version").toString(), QStringLiteral("1.4"));
                Project loaded;
                QVERIFY2(Project::fromJson(document, &loaded, &error), qPrintable(location + u' ' + error));
                QCOMPARE(loaded.toJson().value("version").toString(), QStringLiteral("1.4"));
                QVERIFY2(Project::validate(document, &error), qPrintable(location + u' ' + error));
                document.insert("version", "1.3");
                QVERIFY(!Project::validate(document, &error));
                QVERIFY(error.contains("UIDP 1.4"));
            }
            QVERIFY(!Project::validate(projectFor(location, "double", "大端(AB CD)").toJson(), &error));
            QVERIFY2(error.contains("mbDataType") || error.contains("FC16"), qPrintable(error));
            QVERIFY(!Project::validate(projectFor(location, "float32", "ABCD").toJson(), &error));
            QVERIFY2(error.contains("mbRegOrder"), qPrintable(error));
        }

        auto routed = projectFor(u"binding", "uint32", "小端(CD AB)");
        routed.widgets.append(QJsonObject{{"id", "s7"}, {"type", "S7ConfigCard"}});
        QCOMPARE(routed.toJson().value("version").toString(), QStringLiteral("1.1"));
        auto display = routed.widgets.at(1).toObject();
        auto binding = display.value("binding").toObject();
        binding.insert("sourceCardId", "plc");
        display.insert("binding", binding);
        routed.widgets[1] = display;
        QCOMPARE(routed.toJson().value("version").toString(), QStringLiteral("1.2"));
    }

    void modbusMapBindingFields()
    {
        Project project;
        project.widgets = {QJsonObject{{"id", "plc"}, {"type", "TcpConfigCard"},
            {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}}}}};
        const auto setBinding = [&](const QJsonObject &fields) {
            auto binding = fields;
            binding.insert("parseMode", "Modbus"); binding.insert("sourceCardId", "plc");
            project.logic.insert("points", QJsonArray{QJsonObject{{"name", "Setpoint"}, {"binding", binding}}});
        };
        const QJsonObject fields{{"mbScale", 1.0}, {"mbOffset", 0}, {"mbAccess", "W"}, {"mbWriteFunc", 16}, {"mbMapKey", "temp"}};
        QString error;
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            setBinding({{it.key(), it.value()}});
            auto doc = project.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.4"));
            QVERIFY2(Project::validate(doc, &error), qPrintable(error));
            doc["version"] = "1.3";
            QVERIFY(!Project::validate(doc, &error));
        }
        for (const QJsonObject &bad : QList<QJsonObject>{{{"mbScale", 0}}, {{"mbScale", "2"}},
                {{"mbOffset", false}}, {{"mbAccess", "RO"}}, {{"mbMapKey", 3}}, {{"mbAccess", QJsonValue()}},
                {{"mbWriteFunc", 16.5}}, {{"mbWriteFunc", "16"}}, {{"mbWriteFunc", 0}}, {{"mbWriteFunc", 15}},
                {{"mbWriteFunc", 5}}, {{"mbWriteFunc", 6}, {"mbDataType", "int32"}}, {{"mbAccess", "W"}, {"mbArea", "输入寄存器"}}}) {
            setBinding(bad);
            QVERIFY(!Project::validate(project.toJson(), &error));
        }

        const QJsonObject props{{"commandMode", "Modbus"}, {"mbWritePoint", "Setpoint"}};
        setBinding({{"mbAccess", "R"}});
        QVERIFY(automationWriteProperties(findDataPoint(project.logic, "Setpoint")).isEmpty());
        QVERIFY(!resolvePointWrite(props, project.logic, project.widgets, project.parserType(), &error));
        QVERIFY(error.contains(QStringLiteral("该数据点为只读")));
        setBinding({{"mbAccess", "RW"}, {"mbWriteFunc", 16}, {"mbScale", 0.1}, {"mbOffset", -40}});
        QCOMPARE(automationWriteProperties(findDataPoint(project.logic, "Setpoint")).value("mbFunc").toString(),
                 QStringLiteral("16 写多个寄存器"));
        for (int fn : {0, 6, 16}) {
            auto settings = props;
            if (fn)
                settings.insert("mbFunc", CommandEncoder::functionOptions({fn}).first());
            const auto resolved = resolvePointWrite(settings, project.logic, project.widgets, project.parserType(), &error);
            QVERIFY2(resolved, qPrintable(error));
            QCOMPARE(CommandEncoder::functionCode(resolved->value("mbFunc").toString()), fn ? fn : 16);
            QCOMPARE(resolved->value("mbScale").toDouble(), 0.1);
            QCOMPARE(resolved->value("mbOffset").toDouble(), -40.0);
        }
    }

    void modbus64BitPointWriteResolution()
    {
        const QJsonArray widgets{QJsonObject{{"id", "plc"}, {"type", "TcpConfigCard"},
            {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}, {"modbusSlave", 7}}}}};
        const QString order = QStringLiteral("小端字节交换(DC BA)");
        const QJsonObject props{{"commandMode", "Modbus"}, {"mbFunc", "16 写多个寄存器"}, {"mbWritePoint", "Setpoint"}};
        for (const QString &type : QStringList{"uint64", "int64", "float64"}) {
            const QJsonObject binding{{"parseMode", "Modbus"}, {"sourceCardId", "plc"}, {"mbRegIndex", 65532},
                                      {"mbDataType", type}, {"mbRegOrder", order}};
            const QJsonObject logic{{"points", QJsonArray{QJsonObject{{"name", "Setpoint"}, {"binding", binding}}}}};
            QString error;
            const auto resolved = resolvePointWrite(props, logic, widgets, QStringLiteral("line"), &error, u"PushButton");
            QVERIFY2(resolved, qPrintable(error));
            QCOMPARE(resolved->value("commandTargetId").toString(), QStringLiteral("plc"));
            QCOMPARE(resolved->value("mbAddress").toInt(), 65532);
            QCOMPARE(resolved->value("mbSlave").toInt(), 7);
            QCOMPARE(resolved->value("mbDataType").toString(), type);
            QCOMPARE(resolved->value("mbRegOrder").toString(), order);
            auto fc06 = props;
            fc06.insert("mbFunc", "06 写单寄存器");
            QVERIFY(!resolvePointWrite(fc06, logic, widgets, QStringLiteral("line"), &error, u"PushButton"));
        }
    }

    void modbusSlaveRoutesUseEffectiveParser()
    {
        const QJsonObject explicitAscii{{"type", "SerialConfigCard"}, {"id", "ascii"},
            {"properties", QJsonObject{{"defaultParser", "modbus_ascii"}, {"modbusRole", "从站"}}}};
        const QJsonObject inherited{{"type", "TcpConfigCard"}, {"id", "inherited"},
            {"properties", QJsonObject{{"modbusRole", "从站"}}}};
        Project project;
        project.serial.insert("parser", "modbus_tcp");
        project.widgets = {explicitAscii, inherited};
        auto framed = inherited;
        framed.insert("properties", QJsonObject{{"defaultParser", "modbus_tcp"}, {FrameTemplates::ReceiveId, "hex"}});
        project.frameTemplates.insert("hex", FrameTemplates::Entry{"Frame", {"hex", {}}, {}}.toJson());
        QCOMPARE(modbusRouteDescription(framed, project), QStringLiteral("连接时选择 Modbus 解析"));
        QString error;
        QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));
        const auto sources = routeConnections(project.widgets, RouteTransport::ModbusSlave, false, project.parserType());
        QCOMPARE(sources.size(), 1);
        QCOMPARE(sources.front().first, QStringLiteral("inherited"));
        QVERIFY(routeConnections(project.widgets, RouteTransport::ModbusSlave, false,
                                 QStringLiteral("modbus_ascii")).isEmpty());

        const auto table = [](const QString &source) {
            return QJsonObject{{"type", "ModbusSlaveTable"}, {"id", "table"},
                {"properties", QJsonObject{{"sourceCardId", source}}}};
        };
        project.widgets.append(table(QStringLiteral("inherited")));
        QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));
        project.widgets.replace(2, table(QStringLiteral("ascii")));
        QVERIFY(!Project::validate(project.toJson(), &error));
    }

    void newWriteTargetKeepsLegacySenderInactive()
    {
        Project project;
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "setpoint"}, {"binding", QJsonObject{
            {"parseMode", "Modbus"}, {"sourceCardId", "device"}, {"mbRegIndex", 100}}}}}}};
        const QJsonObject properties{{"commandMode", "Modbus"}, {"mbWritePoint", "setpoint"},
                                     {"commandTargetId", "previous"}, {"mbAddress", 1}, {"mbValue", "1500"},
                                     {"mbFunc", "06 写单寄存器"}};
        project.widgets = {QJsonObject{{"id", "device"}, {"type", "TcpConfigCard"},
                                      {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}}}},
                           QJsonObject{{"id", "write"}, {"type", "PushButton"}, {"properties", properties}}};
        const auto serialized = project.toJson();
        QCOMPARE(serialized.value("version").toString(), QStringLiteral("1.3"));
        const auto raw = serialized.value("widgets").toArray().last().toObject().value("properties").toObject();
        QCOMPARE(raw.value("commandMode").toString(), QStringLiteral("requiresSendConfiguration"));
        QVERIFY(!raw.contains("commandTargetId"));
        QVERIFY(!CommandEncoder::buttonFromProperties(raw, {}).command);
        Project restored;
        QString error;
        QVERIFY2(Project::fromJson(serialized, &restored, &error), qPrintable(error));
        const auto loaded = restored.widgets.last().toObject().value("properties").toObject();
        QCOMPARE(loaded, properties);
        const auto target = resolvePointWrite(loaded, restored.logic, restored.widgets, restored.parserType(), &error);
        QVERIFY2(target, qPrintable(error));
        QCOMPARE(target->value("commandTargetId").toString(), QStringLiteral("device"));
        QCOMPARE(target->value("mbAddress").toInt(), 100);

        restored.widgets.replace(0, QJsonObject{{"id", "device"}, {"type", "MqttConfigCard"},
            {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}, {"defaultPublish", "device/request"}}}});
        auto points = restored.logic.value("points").toArray();
        auto point = points.at(0).toObject();
        auto binding = point.value("binding").toObject();
        binding.insert("sourceEndpoint", "device/reply");
        point.insert("binding", binding);
        points[0] = point;
        restored.logic.insert("points", points);
        const auto mqtt = resolvePointWrite(loaded, restored.logic, restored.widgets, restored.parserType(), &error);
        QVERIFY2(mqtt, qPrintable(error));
        QCOMPARE(mqtt->value("commandTargetId").toString(), QStringLiteral("device"));
        QVERIFY(mqtt->value("commandEndpoint").toString().isEmpty()); // Uses the card's publish topic.

        binding.insert("mbSlaveFilter", 0);
        point.insert("binding", binding);
        points[0] = point;
        restored.logic.insert("points", points);
        QVERIFY(!resolvePointWrite(loaded, restored.logic, restored.widgets, restored.parserType()));

        binding.insert("mbSlaveFilter", 1);
        point.insert("binding", binding);
        point.insert("expression", "1 + 2");
        points[0] = point;
        restored.logic.insert("points", points);
        QVERIFY(!resolvePointWrite(loaded, restored.logic, restored.widgets, restored.parserType()));
    }

    void legacyInputSourcesResolveWithoutGuessing()
    {
        const QJsonObject button{{"type", "PushButton"}, {"id", "send"}, {"properties", QJsonObject{
            {"commandTemplate", "{gain}"}, {"commandInputs", QJsonArray{QJsonObject{{"inputId", "@data:gain"}}}}}}};
        const QJsonObject input{{"type", "LineEdit"}, {"id", "@data:gain"}};
        const auto binding = [](const Project &p) {
            return CommandEncoder::commandInputIds(p.widgets.first().toObject().value("properties").toObject()).value(0);
        };
        Project source, loaded;
        QString error;
        source.widgets = {button, input};
        QVERIFY2(Project::fromJson(source.toJson(), &loaded, &error), qPrintable(error));
        QCOMPARE(binding(loaded), widgetInputId("@data:gain"));
        source.logic = {{"points", QJsonArray{QJsonObject{{"name", "gain"}, {"initialValue", 1500}}}}};
        QVERIFY2(Project::fromJson(source.toJson(), &loaded, &error), qPrintable(error));
        QCOMPARE(binding(loaded), QStringLiteral("@data:gain"));
        source.widgets.removeLast();
        QVERIFY2(Project::fromJson(source.toJson(), &loaded, &error), qPrintable(error));
        QCOMPARE(binding(loaded), pointInputId("gain"));
    }

    // Each link card carries the Modbus poller's settings right after its parser mode and before its frame
    // format, as PyQt UI Designer does: key, label, default and range. A serial, TCP or UDP card has its Modbus role
    // first and its slave settings after them.
    void linkCardsCarryPollingSettings_data()
    {
        QTest::addColumn<QString>("type");
        for (const char *type : {"SerialConfigCard", "TcpConfigCard", "MqttConfigCard", "UdpConfigCard"}) {
            QTest::newRow(type) << QString::fromLatin1(type);
        }
    }

    void linkCardsCarryPollingSettings()
    {
        QFETCH(QString, type);
        const WidgetMeta *meta = WidgetRegistry::instance().find(type);
        QVERIFY(meta);
        QStringList names;
        for (const PropDef &def : meta->properties) {
            names.append(def.name);
        }
        const qsizetype parser = names.indexOf(QStringLiteral("defaultParser"));
        QVERIFY(parser >= 0);
        const QStringList modbus =
            type == QLatin1String("MqttConfigCard")
                ? QStringList{"defaultParser", "modbusMapFile", "modbusPeriod", "modbusTimeout", "modbusSlave", "parserConfig"}
                : QStringList{"defaultParser", "modbusRole", "modbusMapFile", "modbusPeriod", "modbusTimeout", "modbusSlave",
                              "modbusDelay",   "modbusExceptions", "slaveCoStart", "slaveCoCount",  "slaveDiStart",
                              "slaveDiCount",  "slaveHrStart",     "slaveHrCount", "slaveIrStart",  "slaveIrCount",
                              "slaveInit",     "parserConfig"};
        QCOMPARE(names.mid(parser, modbus.size()), modbus);
        const struct
        {
            const char *name;
            const char *label;
            int value;
            double lo;
            double hi;
        } expected[] = {{"modbusPeriod", "默认轮询(ms)", 500, 10, 60000},
                        {"modbusTimeout", "响应超时(ms)", 1000, 10, 60000},
                        {"modbusSlave", "默认从站", 1, 1, 247}};
        for (const auto &want : expected) {
            const PropDef *def = meta->prop(QLatin1String(want.name));
            QVERIFY(def);
            QCOMPARE(def->label, QString::fromUtf8(want.label));
            QVERIFY(def->type == PropType::Int);
            QCOMPARE(def->defaultValue, QJsonValue(want.value));
            QCOMPARE(def->minimum.value_or(-1), want.lo);
            QCOMPARE(def->maximum.value_or(-1), want.hi);
        }
    }

    void defaultsFillMissingFields()
    {
        Project project;
        QString error;
        QVERIFY(Project::fromJson(QJsonObject{{"serial", QJsonObject{{"baudRate", 9600}}}}, &project, &error));
        QCOMPARE(project.serial.value("baudRate").toInt(), 9600);
        QCOMPARE(project.parserType(), QStringLiteral("line"));
        QCOMPARE(project.canvasWidth, 1200);
    }

    void rangeNormalization()
    {
        QJsonObject props{{"minimum", 10}, {"maximum", 5}, {"value", 50}};
        QJsonObject out = normalizedWidgetProperties("Slider", props, "maximum");
        QCOMPARE(out.value("minimum").toInt(), 5);
        QCOMPARE(out.value("value").toInt(), 5);
        out = normalizedWidgetProperties("Slider", props, "minimum");
        QCOMPARE(out.value("maximum").toInt(), 10);
        QCOMPARE(normalizedWidgetProperties("Label", props), props);
        QJsonObject numeric{{"minimum", 0.001}, {"maximum", 12.345678}, {"value", 1.234567}};
        QCOMPARE(normalizedWidgetProperties("SpinBox", numeric).value("value").toInt(), 1);
        numeric.insert("numberMode", QStringLiteral("小数"));
        const auto decimal = normalizedWidgetProperties("SpinBox", numeric);
        QCOMPARE(decimal.value("minimum").toDouble(), 0.001);
        QCOMPARE(decimal.value("maximum").toDouble(), 12.345678);
        QCOMPARE(decimal.value("value").toDouble(), 1.234567);
        Project decimalProject;
        decimalProject.widgets = QJsonArray{QJsonObject{{"id", "setpoint"}, {"type", "SpinBox"}, {"properties", decimal}}};
        const auto savedDecimal = decimalProject.toJson();
        QCOMPARE(savedDecimal.value("version").toString(), QStringLiteral("1.3"));
        Project restored;
        QString error;
        QVERIFY2(Project::fromJson(savedDecimal, &restored, &error), qPrintable(error));
        QCOMPARE(restored.widgets, decimalProject.widgets);
        auto oldDeclaration = savedDecimal;
        oldDeclaration.insert("version", "1.0");
        QVERIFY(!Project::validate(oldDeclaration, &error));
        numeric.remove("numberMode");
        QCOMPARE(Project::formatVersion(QJsonArray{QJsonObject{{"type", "SpinBox"}, {"properties", numeric}}}),
                 QStringLiteral("1.0"));
        auto legacy = normalizedWidgetProperties("CanMonitor", {{"maxMessages", 1234}, {"autoSave", true}});
        QCOMPARE(legacy.value("autoSaveRows").toInt(), 1234);
        legacy.insert("maxMessages", 20);
        QCOMPARE(normalizedWidgetProperties("CanMonitor", legacy).value("autoSaveRows").toInt(), 1234);
        const auto fresh = WidgetRegistry::instance().find("CanMonitor")->newWidgetProperties();
        QCOMPARE(normalizedWidgetProperties("CanMonitor", fresh).value("autoSaveRows").toInt(), 100000);
    }

    void modbusBitDataPointWriteResolution()
    {
        const QJsonArray widgets{QJsonObject{{"id", "plc"}, {"type", "SerialConfigCard"},
                                             {"properties", QJsonObject{{"defaultParser", "modbus"}, {"modbusSlave", 2}}}}};
        const QJsonObject hrBit{{"parseMode", "Modbus"}, {"sourceCardId", "plc"}, {"mbArea", "保持寄存器"},
                                {"mbRegIndex", 10}, {"mbBit", 3}, {"mbDataType", "float32"}};
        const QJsonObject irBit{{"parseMode", "Modbus"}, {"sourceCardId", "plc"}, {"mbArea", "输入寄存器"},
                                {"mbRegIndex", 10}, {"mbBit", 1}};
        const QJsonObject logic{{"points", QJsonArray{
            QJsonObject{{"name", "Relay3"}, {"binding", hrBit}},
            QJsonObject{{"name", "Input1"}, {"binding", irBit}}}}};

        QVERIFY(dataPointSourceText(hrBit).contains(QStringLiteral("保持寄存器 10.3")));
        QVERIFY(!dataPointSourceText(hrBit).contains(QStringLiteral("float32")));

        QString error;
        const auto sw = resolvePointWrite(
            QJsonObject{{"commandMode", "Modbus"}, {"mbWritePoint", "Relay3"}},
            logic, widgets, QStringLiteral("line"), &error, u"ToggleSwitch");
        QVERIFY2(sw.has_value(), qPrintable(error));
        QCOMPARE(sw->value("mbArea").toString(), ModbusArea::HoldingRegisterBit);
        QCOMPARE(sw->value("mbAddress").toInt(), 10);
        QCOMPARE(sw->value("mbBit").toInt(), 3);
        QCOMPARE(sw->value("mbSlave").toInt(), 2);

        const auto btn = resolvePointWrite(
            QJsonObject{{"commandMode", "Modbus"}, {"mbFunc", "06 写单寄存器"},
                        {"mbWritePoint", "Relay3"}, {"mbBitAction", "取反"}},
            logic, widgets, QStringLiteral("line"), &error, u"PushButton");
        QVERIFY2(btn.has_value(), qPrintable(error));
        QCOMPARE(btn->value("mbBit").toInt(), 3);
        QCOMPARE(btn->value("mbBitAction").toString(), QStringLiteral("取反"));

        // FC 16 cannot target a single bit data point; input register bits are read-only.
        QVERIFY(!resolvePointWrite(
            QJsonObject{{"commandMode", "Modbus"}, {"mbFunc", "16 写多个寄存器"}, {"mbWritePoint", "Relay3"}},
            logic, widgets, QStringLiteral("line"), &error, u"PushButton"));
        QCOMPARE(error, QStringLiteral("数据点 Relay3 · 寄存器位数据点请使用 06 写单寄存器"));
        QVERIFY(!resolvePointWrite(
            QJsonObject{{"commandMode", "Modbus"}, {"mbWritePoint", "Input1"}},
            logic, widgets, QStringLiteral("line"), &error, u"ToggleSwitch"));

        // Manual bit writes save as UIDP 1.3 with sendConfiguration so older versions cannot mis-send them.
        Project bitProject;
        bitProject.widgets = QJsonArray{
            QJsonObject{{"id", "plc"}, {"type", "SerialConfigCard"},
                        {"properties", QJsonObject{{"defaultParser", "modbus"}}}},
            QJsonObject{{"id", "sw"}, {"type", "ToggleSwitch"},
                        {"properties", QJsonObject{{"commandMode", "Modbus"}, {"commandTargetId", "plc"},
                                                   {"mbArea", "保持寄存器位"}, {"mbAddress", 10}, {"mbBit", 3}}}},
            QJsonObject{{"id", "btn"}, {"type", "PushButton"},
                        {"properties", QJsonObject{{"commandMode", "Modbus"}, {"commandTargetId", "plc"},
                                                   {"mbFunc", "06 写单寄存器"}, {"mbAddress", 10},
                                                   {"mbBit", 4}, {"mbBitAction", "取反"}}}}};
        const QJsonObject saved = bitProject.toJson();
        QCOMPARE(saved.value("version").toString(), QStringLiteral("1.3"));
        for (int index : {1, 2}) {
            const QJsonObject savedProps = saved.value("widgets").toArray().at(index).toObject()
                                               .value("properties").toObject();
            QCOMPARE(savedProps.value("commandMode").toString(), QStringLiteral("requiresSendConfiguration"));
            QVERIFY(savedProps.value("sendConfiguration").isObject());
        }
        Project restored;
        QVERIFY2(Project::fromJson(saved, &restored, &error), qPrintable(error));
        QCOMPARE(restored.widgets, bitProject.widgets);
    }

    void inspectProjectMatchesSeparateQueries()
    {
        // Exercise all 4 semantic forks between issue diagnostics and reference collection:
        // 1) TriggerButton rule action with a dormant "expression" referencing a missing/bad expression
        // 2) Multi-channel DigitalTimingChart with a dormant top-level "binding" referencing a point
        // 3) Missing point reference in alarm/formula/widget
        // 4) Ambiguous legacy "@data:gain" input where both point "gain" and LineEdit "@data:gain" exist
        Project project;
        project.widgets = QJsonArray{
            QJsonObject{{"id", "plc"}, {"type", "TcpConfigCard"},
                        {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}}}},
            QJsonObject{{"id", "btn1"}, {"type", "PushButton"},
                        {"properties", QJsonObject{
                            {"commandTemplate", "{gain}"},
                            {"commandInputs", QJsonArray{QJsonObject{{"inputId", "@data:gain"}}}}}}},
            QJsonObject{{"id", "@data:gain"}, {"type", "LineEdit"}},
            QJsonObject{{"id", "timing"}, {"type", "DigitalTimingChart"},
                        {"binding", QJsonObject{{"parseMode", ParseMode::DataPoint}, {"key", "DormantPt"}}},
                        {"properties", QJsonObject{
                            {TimingSource::Property, TimingSource::Channels},
                            {"curveCount", 1},
                            {"_curve_0_parseMode", ParseMode::DataPoint},
                            {"_curve_0_key", "Voltage"}}}},
            QJsonObject{{"id", "disp"}, {"type", "NumericDisplay"},
                        {"binding", QJsonObject{{"parseMode", ParseMode::DataPoint}, {"key", "MissingPt"}}}},
        };
        project.logic = QJsonObject{
            {"points", QJsonArray{
                QJsonObject{{"name", "Voltage"}, {"binding", QJsonObject{
                    {"parseMode", ParseMode::Modbus}, {"sourceCardId", "plc"}, {"mbRegIndex", 10}}}},
                QJsonObject{{"name", "gain"}, {"initialValue", 1.5}},
                QJsonObject{{"name", "Calc"}, {"expression", QStringLiteral("T[\"Voltage\"] + T[\"MissingCalc\"]")}},
            }},
            {"alarms", QJsonArray{
                QJsonObject{{"id", "Alm1"}, {"condition", QStringLiteral("T[\"Voltage\"] > 100")}, {"level", 2}},
            }},
            {"rules", QJsonArray{
                QJsonObject{{"id", "r1"}, {"name", "Rule1"}, {"trigger", AutomationTrigger::Startup},
                            {"actions", QJsonArray{
                                QJsonObject{{"kind", AutomationActionKind::TriggerButton},
                                            {"target", "btn1"},
                                            {"expression", QStringLiteral("T[\"DormantRulePt\"] + value")}}}}},
            }},
        };

        const auto separateIssues = collectProjectIssues(project);
        const auto separateRefs = collectDataPointReferences(project);
        const auto combined = inspectProject(project);

        QCOMPARE(combined.issues.size(), separateIssues.size());
        for (qsizetype i = 0; i < separateIssues.size(); ++i) {
            QCOMPARE(combined.issues.at(i).code, separateIssues.at(i).code);
            QCOMPARE(combined.issues.at(i).ownerKind, separateIssues.at(i).ownerKind);
            QCOMPARE(combined.issues.at(i).ownerKey, separateIssues.at(i).ownerKey);
            QCOMPARE(combined.issues.at(i).slot, separateIssues.at(i).slot);
            QCOMPARE(combined.issues.at(i).target, separateIssues.at(i).target);
            QCOMPARE(combined.issues.at(i).message, separateIssues.at(i).message);
        }

        QCOMPARE(combined.references.size(), separateRefs.size());
        for (qsizetype i = 0; i < separateRefs.size(); ++i) {
            QCOMPARE(combined.references.at(i).ownerKind, separateRefs.at(i).ownerKind);
            QCOMPARE(combined.references.at(i).ownerKey, separateRefs.at(i).ownerKey);
            QCOMPARE(combined.references.at(i).slot, separateRefs.at(i).slot);
            QCOMPARE(combined.references.at(i).target, separateRefs.at(i).target);
            QCOMPARE(combined.references.at(i).summary, separateRefs.at(i).summary);
        }

        // Verify all 4 forks actually exercised non-trivial entries
        QVERIFY(std::any_of(combined.issues.cbegin(), combined.issues.cend(), [](const auto &issue) {
            return issue.code == u"widget.inputAmbiguous";
        }));
        QVERIFY(std::any_of(combined.references.cbegin(), combined.references.cend(), [](const auto &ref) {
            return ref.target == u"gain" && ref.ownerKey == u"btn1";
        }));
        QVERIFY(std::any_of(combined.references.cbegin(), combined.references.cend(), [](const auto &ref) {
            return ref.target == u"DormantRulePt";
        }));
        QVERIFY(std::none_of(combined.issues.cbegin(), combined.issues.cend(), [](const auto &issue) {
            return issue.target == u"DormantRulePt" || issue.code == u"expression.value";
        }));
        QVERIFY(std::any_of(combined.references.cbegin(), combined.references.cend(), [](const auto &ref) {
            return ref.target == u"DormantPt";
        }));
        QVERIFY(std::none_of(combined.issues.cbegin(), combined.issues.cend(), [](const auto &issue) {
            return issue.target == u"DormantPt";
        }));
    }

    void uidp16AlarmDebounceAndHysteresisVersioning()
    {
        const auto singleArray = [](const QJsonValue &value) {
            QJsonArray array;
            array.append(value);
            return array;
        };
        const QJsonObject tempPoint{{"name", "temp"}, {"initialValue", 25.0}};
        const QJsonObject decimalInput{{"type", "LineEdit"}, {"id", "setpoint"},
                                       {"properties", QJsonObject{{"inputType", "decimal"}}}};

        // Alarms without debounce/hysteresis (or with explicit zero/empty defaults) stay on 1.3 (or 1.5 with v1.5 widgets).
        const QList<QJsonObject> legacyAlarms{
            QJsonObject{{"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2}},
            QJsonObject{{"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2},
                        {"raiseDelayMs", 0}, {"clearDelayMs", 0}, {"clearCondition", ""}},
            QJsonObject{{"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2},
                        {"raiseDelayMs", 0}, {"clearDelayMs", 0}, {"clearCondition", "   "}},
        };
        for (const auto &alarm : legacyAlarms) {
            Project project;
            project.logic = QJsonObject{{"points", singleArray(tempPoint)}, {"alarms", singleArray(alarm)}};
            QString error;
            const auto doc13 = project.toJson();
            QCOMPARE(doc13.value("version").toString(), QStringLiteral("1.3"));
            QVERIFY2(Project::validate(doc13, &error), qPrintable(error));

            project.widgets = singleArray(decimalInput);
            const auto doc15 = project.toJson();
            QCOMPARE(doc15.value("version").toString(), QStringLiteral("1.5"));
            QVERIFY2(Project::validate(doc15, &error), qPrintable(error));
        }

        // Any positive raiseDelayMs, positive clearDelayMs, or non-empty clearCondition stays on UIDP 1.5.
        const QList<QJsonObject> v15Alarms{
            QJsonObject{{"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2}, {"raiseDelayMs", 500}},
            QJsonObject{{"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2}, {"clearDelayMs", 1000}},
            QJsonObject{{"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2},
                        {"clearCondition", "T[\"temp\"] <= 75"}},
            QJsonObject{{"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2},
                        {"raiseDelayMs", 500}, {"clearDelayMs", 1000}, {"clearCondition", "T[\"temp\"] <= 75"}},
        };
        for (const auto &alarm : v15Alarms) {
            Project project;
            project.logic = QJsonObject{{"points", singleArray(tempPoint)}, {"alarms", singleArray(alarm)}};
            const auto doc = project.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.5"));

            Project loaded, draft;
            QString error;
            QVERIFY2(Project::fromJson(doc, &loaded, &error), qPrintable(error));
            QCOMPARE(loaded.toJson(), doc);
            QVERIFY2(Project::fromJsonForEditing(doc, &draft, &error), qPrintable(error));
            QCOMPARE(draft.toJson(), doc);

            auto downgraded = doc;
            downgraded.insert("version", "1.4");
            error.clear();
            QVERIFY(!Project::fromJson(downgraded, &loaded, &error));
            QVERIFY2(error.contains(QStringLiteral("UIDP 1.5")), qPrintable(error));
            error.clear();
            QVERIFY(!Project::fromJsonForEditing(downgraded, &draft, &error));
            QVERIFY2(error.contains(QStringLiteral("UIDP 1.5")), qPrintable(error));
        }

        // A UIDP 1.5 project combining v1.4 (enumTables, rules), v1.5 (decimal LineEdit) and alarm debounce validates cleanly.
        Project combined;
        combined.enumTables = QJsonObject{{"mode", QStringLiteral("0=停止\n1=运行")}};
        combined.widgets = singleArray(QJsonObject{
            {"type", "LineEdit"},
            {"id", "setpoint"},
            {"properties", QJsonObject{{"inputType", "decimal"}, {"inputMin", "0"}, {"inputMax", "200.5"}}},
        });
        const QJsonObject startupRule{
            {"name", "initTemp"},
            {"trigger", "startup"},
            {"actions", singleArray(automationAction("setParameter", "temp", "30"))},
        };
        const QJsonObject fullAlarm{
            {"id", "overTemp"},
            {"condition", "T[\"temp\"] > 80"},
            {"clearCondition", "T[\"temp\"] <= 75"},
            {"raiseDelayMs", 500},
            {"clearDelayMs", 1000},
            {"level", 3},
        };
        combined.logic = QJsonObject{
            {"points", singleArray(tempPoint)},
            {"rules", singleArray(startupRule)},
            {"alarms", singleArray(fullAlarm)},
        };
        const auto combinedDoc = combined.toJson();
        QCOMPARE(combinedDoc.value("version").toString(), QStringLiteral("1.5"));
        Project validated, loaded, draft;
        QString error;
        QVERIFY2(Project::validate(combinedDoc, &error, false, &validated), qPrintable(error));
        QCOMPARE(validated.toJson(), combinedDoc);
        QVERIFY2(Project::fromJson(combinedDoc, &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.toJson(), combinedDoc);
        QVERIFY2(Project::fromJsonForEditing(combinedDoc, &draft, &error), qPrintable(error));
        QCOMPARE(draft.toJson(), combinedDoc);
        QVERIFY(collectProjectIssues(loaded).isEmpty());
    }

    void alarmDebounceValidationDiagnosticsAndRename()
    {
        const auto singleArray = [](const QJsonValue &value) {
            QJsonArray array;
            array.append(value);
            return array;
        };
        const auto makeProject = [&](const QJsonObject &alarm) {
            Project project;
            QJsonArray points;
            points.append(QJsonObject{{"name", "temp"}, {"initialValue", 25.0}});
            project.logic = QJsonObject{{"points", points}, {"alarms", singleArray(alarm)}};
            return project;
        };
        const auto hasIssue = [](const QList<ProjectIssue> &issues, const QString &ownerKey, const QString &code,
                                 const QString &slot, const QString &target = {}) {
            return std::any_of(issues.cbegin(), issues.cend(), [&](const ProjectIssue &issue) {
                return issue.ownerKind == ProjectOwnerKind::Alarm && issue.ownerKey == ownerKey &&
                       issue.code == code && issue.slot == slot && issue.target == target;
            });
        };

        // Boundary valid delays (0 and 3600000 ms) pass validation cleanly.
        {
            const Project validBoundary = makeProject(QJsonObject{
                {"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2},
                {"raiseDelayMs", 0}, {"clearDelayMs", 3600000}});
            QVERIFY(projectLogicProblem(validBoundary.logic).isEmpty());
            QString error;
            QVERIFY2(Project::validate(validBoundary.toJson(), &error), qPrintable(error));
            QVERIFY(collectProjectIssues(validBoundary).isEmpty());
        }

        // Negative, out-of-range, and non-integer delays fail validation and report alarm.delay diagnostics.
        const auto checkBadDelay = [&](const QString &field, const QJsonValue &value) {
            QJsonObject alarm{{"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2}};
            alarm.insert(field, value);
            const Project project = makeProject(alarm);
            QVERIFY(!projectLogicProblem(project.logic).isEmpty());
            QString error;
            QVERIFY(!Project::validate(project.toJson(), &error));
            QVERIFY(!error.isEmpty());
            const auto issues = collectProjectIssues(project);
            QVERIFY(hasIssue(issues, QStringLiteral("overTemp"), QStringLiteral("alarm.delay"), field));
        };
        checkBadDelay(QStringLiteral("raiseDelayMs"), -1);
        checkBadDelay(QStringLiteral("clearDelayMs"), 3600001);
        checkBadDelay(QStringLiteral("raiseDelayMs"), 12.5);

        // Non-string clearCondition is rejected structurally by projectLogicProblem, Project::validate, and editing load.
        {
            const Project project = makeProject(QJsonObject{
                {"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2}, {"clearCondition", 123}});
            QVERIFY(!projectLogicProblem(project.logic).isEmpty());
            QString error;
            const auto doc = project.toJson();
            QVERIFY(!Project::validate(doc, &error));
            QVERIFY(!error.isEmpty());
            Project draft;
            QVERIFY(!Project::fromJsonForEditing(doc, &draft, &error));
            QVERIFY(!error.isEmpty());
        }

        // Syntax error and missing data point in clearCondition stay editable drafts but fail validation & diagnostics.
        {
            const Project syntaxProject = makeProject(QJsonObject{
                {"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2},
                {"clearCondition", "T[\"temp\"] <="}});
            const auto doc = syntaxProject.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.5"));
            Project draft;
            QString error;
            QVERIFY2(Project::fromJsonForEditing(doc, &draft, &error), qPrintable(error));
            QVERIFY(!projectLogicProblem(draft.logic).isEmpty());
            QVERIFY(!Project::validate(doc, &error));
            QVERIFY(!error.isEmpty());
            const auto issues = collectProjectIssues(draft);
            QVERIFY(hasIssue(issues, QStringLiteral("overTemp"), QStringLiteral("expression.syntax"),
                             QStringLiteral("clearCondition")));
        }
        {
            const Project missingProject = makeProject(QJsonObject{
                {"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"level", 2},
                {"clearCondition", "T[\"missing\"] < 10"}});
            const auto doc = missingProject.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.5"));
            Project draft;
            QString error;
            QVERIFY2(Project::fromJsonForEditing(doc, &draft, &error), qPrintable(error));
            QVERIFY(!projectLogicProblem(draft.logic).isEmpty());
            QVERIFY(!Project::validate(doc, &error));
            QVERIFY(!error.isEmpty());
            const auto issues = collectProjectIssues(draft);
            QVERIFY(hasIssue(issues, QStringLiteral("overTemp"), QStringLiteral("point.missing"),
                             QStringLiteral("clearCondition"), QStringLiteral("missing")));
        }

        // References include alarms referencing a point only in clearCondition; renameDataPoint updates both fields.
        Project project;
        QJsonArray points;
        points.append(QJsonObject{{"name", "temp"}, {"initialValue", 25.0}});
        points.append(QJsonObject{{"name", "coolant"}, {"initialValue", 20.0}});
        QJsonArray alarms;
        alarms.append(QJsonObject{
            {"id", "overTemp"}, {"condition", "T[\"temp\"] > 80"}, {"clearCondition", "T[\"temp\"] <= 75"},
            {"raiseDelayMs", 500}, {"clearDelayMs", 1000}, {"level", 2}});
        alarms.append(QJsonObject{
            {"id", "coolantGuard"}, {"condition", "T[\"temp\"] > 90"}, {"clearCondition", "T[\"coolant\"] < 30"},
            {"level", 2}});
        alarms.append(QJsonObject{
            {"id", "simple"}, {"condition", "T[\"temp\"] > 100"}, {"level", 1}});
        project.logic = QJsonObject{{"points", points}, {"alarms", alarms}};

        const auto coolantRefs = collectDataPointReferences(project, QStringLiteral("coolant"));
        QCOMPARE(coolantRefs.size(), 1);
        QCOMPARE(coolantRefs.first().ownerKind, ProjectOwnerKind::Alarm);
        QCOMPARE(coolantRefs.first().ownerKey, QStringLiteral("coolantGuard"));
        QCOMPARE(coolantRefs.first().slot, QStringLiteral("clearCondition"));
        QCOMPARE(coolantRefs.first().target, QStringLiteral("coolant"));
        const auto coolantSummaries = dataPointReferences(project, QStringLiteral("coolant"));
        QCOMPARE(coolantSummaries.size(), 1);
        QCOMPARE(coolantSummaries.first(), coolantRefs.first().summary);
        QVERIFY(coolantSummaries.first().contains(QStringLiteral("coolantGuard")));

        renameDataPoint(&project, QStringLiteral("temp"), QStringLiteral("motorTemp"));
        const auto updatedAlarms = project.logic.value("alarms").toArray();
        QCOMPARE(updatedAlarms.size(), 3);
        const auto updatedOverTemp = updatedAlarms.at(0).toObject();
        QCOMPARE(updatedOverTemp.value("condition").toString(), QStringLiteral("T[\"motorTemp\"] > 80"));
        QCOMPARE(updatedOverTemp.value("clearCondition").toString(), QStringLiteral("T[\"motorTemp\"] <= 75"));
        const auto updatedCoolant = updatedAlarms.at(1).toObject();
        QCOMPARE(updatedCoolant.value("condition").toString(), QStringLiteral("T[\"motorTemp\"] > 90"));
        QCOMPARE(updatedCoolant.value("clearCondition").toString(), QStringLiteral("T[\"coolant\"] < 30"));
        const auto updatedSimple = updatedAlarms.at(2).toObject();
        QCOMPARE(updatedSimple.value("condition").toString(), QStringLiteral("T[\"motorTemp\"] > 100"));
        QVERIFY(!updatedSimple.contains("clearCondition"));

        QVERIFY(collectDataPointReferences(project, QStringLiteral("temp")).isEmpty());
        QVERIFY(dataPointReferences(project, QStringLiteral("temp")).isEmpty());
        const auto motorRefs = collectDataPointReferences(project, QStringLiteral("motorTemp"));
        QCOMPARE(motorRefs.size(), 4);
        QVERIFY(std::any_of(motorRefs.cbegin(), motorRefs.cend(), [](const ProjectReference &ref) {
            return ref.ownerKind == ProjectOwnerKind::Alarm && ref.ownerKey == u"overTemp" &&
                   ref.slot == u"condition" && ref.target == u"motorTemp";
        }));
        QVERIFY(std::any_of(motorRefs.cbegin(), motorRefs.cend(), [](const ProjectReference &ref) {
            return ref.ownerKind == ProjectOwnerKind::Alarm && ref.ownerKey == u"overTemp" &&
                   ref.slot == u"clearCondition" && ref.target == u"motorTemp";
        }));

        QString error;
        QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));
        QVERIFY(collectProjectIssues(project).isEmpty());
    }

    void realtimeChartXAxisModeMetadataAndUidp15Gating()
    {
        QCOMPARE(QString::fromLatin1(Project::FormatVersion), QStringLiteral("1.6"));

        const WidgetMeta *meta = WidgetRegistry::instance().find(QStringLiteral("RealtimeChart"));
        QVERIFY(meta);
        const PropDef *axisProp = meta->prop(QStringLiteral("xAxisMode"));
        QVERIFY(axisProp);
        QVERIFY(axisProp->type == PropType::Enum);
        QCOMPARE(axisProp->defaultValue, QJsonValue(QStringLiteral("采样序号")));
        QCOMPARE(axisProp->options,
                 QStringList({QStringLiteral("采样序号"), QStringLiteral("相对时间"), QStringLiteral("真实时间")}));

        const auto makeChart = [](const QJsonObject &props) {
            return QJsonObject{{"id", "chart"}, {"type", "RealtimeChart"}, {"properties", props}};
        };

        // Omitted, empty, or default "采样序号" keeps saved formatVersion at "1.0" (never bumps to "1.5").
        const QList<QJsonObject> defaultProps{
            QJsonObject{{"title", QStringLiteral("实时曲线")}, {"displayPoints", 200}},
            QJsonObject{{"xAxisMode", QStringLiteral("")}},
            QJsonObject{{"xAxisMode", QStringLiteral("采样序号")}},
        };
        for (const auto &props : defaultProps) {
            Project project;
            project.widgets = QJsonArray{makeChart(props)};
            const QJsonObject doc = project.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.0"));
            QCOMPARE(Project::formatVersion(project.widgets), QStringLiteral("1.0"));

            Project loaded, draft;
            QString error;
            QVERIFY2(Project::validate(doc, &error), qPrintable(error));
            QVERIFY2(Project::fromJson(doc, &loaded, &error), qPrintable(error));
            QCOMPARE(loaded.toJson(), doc);
            QVERIFY2(Project::fromJsonForEditing(doc, &draft, &error), qPrintable(error));
            QCOMPARE(draft.toJson(), doc);
        }

        // Timed modes ("相对时间" and "真实时间") gate on UIDP "1.5" (not "1.6"), top-level and nested.
        for (const QString &mode : {QStringLiteral("相对时间"), QStringLiteral("真实时间")}) {
            const QJsonObject chart = makeChart(QJsonObject{{"xAxisMode", mode}});
            const QJsonObject nested{
                {"id", "group"},
                {"type", "GroupBox"},
                {"children", QJsonArray{chart}},
            };
            for (const QJsonObject &rootWidget : {chart, nested}) {
                Project project;
                project.widgets = QJsonArray{rootWidget};
                const QJsonObject doc = project.toJson();
                QCOMPARE(doc.value("version").toString(), QStringLiteral("1.5"));
                QCOMPARE(Project::formatVersion(project.widgets), QStringLiteral("1.5"));

                Project validated, loaded, draft;
                QString error;
                QVERIFY2(Project::validate(doc, &error, false, &validated), qPrintable(error));
                QCOMPARE(validated.toJson(), doc);
                QVERIFY2(Project::fromJson(doc, &loaded, &error), qPrintable(error));
                QCOMPARE(loaded.toJson(), doc);
                QVERIFY2(Project::fromJsonForEditing(doc, &draft, &error), qPrintable(error));
                QCOMPARE(draft.toJson(), doc);

                const QJsonObject loadedChart =
                    loaded.widgets.first().toObject().value("type").toString() == QLatin1String("GroupBox")
                        ? loaded.widgets.first().toObject().value("children").toArray().first().toObject()
                        : loaded.widgets.first().toObject();
                QCOMPARE(loadedChart.value("properties").toObject().value("xAxisMode").toString(), mode);

                for (const char *older : {"1.4", "1.0"}) {
                    QJsonObject downgraded = doc;
                    downgraded.insert("version", QLatin1String(older));

                    error.clear();
                    QVERIFY(!Project::fromJson(downgraded, &loaded, &error));
                    QVERIFY2(error.contains(QStringLiteral("UIDP 1.5")), qPrintable(error));

                    error.clear();
                    QVERIFY(!Project::validate(downgraded, &error));
                    QVERIFY2(error.contains(QStringLiteral("UIDP 1.5")), qPrintable(error));

                    error.clear();
                    QVERIFY(!Project::fromJsonForEditing(downgraded, &draft, &error));
                    QVERIFY2(error.contains(QStringLiteral("UIDP 1.5")), qPrintable(error));
                }
            }
        }

        // Non-string xAxisMode is rejected structurally when loading for editing.
        for (const auto &bad : QJsonArray{123, true, QJsonValue::Null, QJsonArray{}, QJsonObject{}}) {
            Project project;
            project.widgets = QJsonArray{makeChart(QJsonObject{{"xAxisMode", bad}})};
            Project draft;
            QString error;
            QVERIFY(!Project::fromJsonForEditing(project.toJson(), &draft, &error));
            QVERIFY2(error.contains(QStringLiteral("xAxisMode")), qPrintable(error));
        }

        // Unknown non-empty string xAxisMode is treated as a v1.5 value (rejected on 1.4, round-trips on 1.5).
        {
            Project project;
            project.widgets = QJsonArray{makeChart(QJsonObject{{"xAxisMode", QStringLiteral("绝对时间")}})};
            QJsonObject doc = project.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.5"));
            Project loaded;
            QString error;
            QVERIFY2(Project::fromJson(doc, &loaded, &error), qPrintable(error));
            QCOMPARE(loaded.toJson(), doc);
            doc.insert("version", "1.4");
            error.clear();
            QVERIFY(!Project::fromJson(doc, &loaded, &error));
            QVERIFY2(error.contains(QStringLiteral("UIDP 1.5")), qPrintable(error));
        }
    }

    void runtimePolicyPinHashingAndValidation()
    {
        // Role helpers.
        QCOMPARE(roleToId(AccessRole::Observer), QStringLiteral("observer"));
        QCOMPARE(roleToId(AccessRole::Operator), QStringLiteral("operator"));
        QCOMPARE(roleToId(AccessRole::Engineer), QStringLiteral("engineer"));
        QCOMPARE(roleToId(AccessRole::Admin), QStringLiteral("admin"));

        QCOMPARE(roleFromId(u"observer"), std::optional<AccessRole>(AccessRole::Observer));
        QCOMPARE(roleFromId(u"operator"), std::optional<AccessRole>(AccessRole::Operator));
        QCOMPARE(roleFromId(u"engineer"), std::optional<AccessRole>(AccessRole::Engineer));
        QCOMPARE(roleFromId(u"admin"), std::optional<AccessRole>(AccessRole::Admin));
        QCOMPARE(roleFromId(u""), std::nullopt);
        QCOMPARE(roleFromId(u"superuser"), std::nullopt);
        QCOMPARE(roleFromId(u"Admin"), std::nullopt);

        QCOMPARE(roleRank(AccessRole::Observer), 0);
        QCOMPARE(roleRank(AccessRole::Operator), 1);
        QCOMPARE(roleRank(AccessRole::Engineer), 2);
        QCOMPARE(roleRank(AccessRole::Admin), 3);

        QCOMPARE(roleDisplayName(AccessRole::Observer), QStringLiteral("观察员"));
        QCOMPARE(roleDisplayName(AccessRole::Operator), QStringLiteral("操作员"));
        QCOMPARE(roleDisplayName(AccessRole::Engineer), QStringLiteral("工程师"));
        QCOMPARE(roleDisplayName(AccessRole::Admin), QStringLiteral("管理员"));

        // PBKDF2-HMAC-SHA256 salted PIN hashing & constant-time verification.
        QVERIFY(!PinCredential{}.isConfigured());
        QVERIFY(!hashPin(QString()).isConfigured());

        const PinCredential cred1 = hashPin(QStringLiteral("2468"), 12000);
        const PinCredential cred2 = hashPin(QStringLiteral("2468"), 12000);
        QVERIFY(cred1.isConfigured());
        QVERIFY(cred2.isConfigured());
        QCOMPARE(cred1.saltHex.size(), 32);
        QCOMPARE(cred1.hashHex.size(), 64);
        QCOMPARE(cred1.iterations, 12000);
        QVERIFY(cred1.saltHex != cred2.saltHex);
        QVERIFY(cred1.hashHex != cred2.hashHex);
        QVERIFY(verifyPin(QStringLiteral("2468"), cred1));
        QVERIFY(verifyPin(QStringLiteral("2468"), cred2));
        QVERIFY(!verifyPin(QStringLiteral("2469"), cred1));
        QVERIFY(!verifyPin(QString(), cred1));

        // Independent RFC 2898 / NIST SP 800-132 PBKDF2-HMAC-SHA256 reference vector (10000 iterations, dkLen=32).
        const PinCredential rfcVector{
            QStringLiteral("00112233445566778899aabbccddeeff"),
            QStringLiteral("12ec9b9b239028150d4d9adefb731c31e9701a79afbfb1aa0b9a44070145fb0b"),
            10000,
        };
        QVERIFY(rfcVector.isConfigured());
        QVERIFY(verifyPin(QStringLiteral("password"), rfcVector));
        QVERIFY(!verifyPin(QStringLiteral("Password"), rfcVector));

        // Iterations clamping (MinIterations = 10000).
        const PinCredential lowIter = hashPin(QStringLiteral("1111"), 10);
        QCOMPARE(lowIter.iterations, PinCredential::MinIterations);
        QCOMPARE(lowIter.iterations, 10000);
        QVERIFY(verifyPin(QStringLiteral("1111"), lowIter));
        const PinCredential defaultIter = hashPin(QStringLiteral("1234"));
        QCOMPARE(defaultIter.iterations, 100000);
        QVERIFY(verifyPin(QStringLiteral("1234"), defaultIter));

        // Tampered / malformed credentials fail verification.
        PinCredential tampered = cred1;
        tampered.hashHex[0] = (tampered.hashHex[0] == QLatin1Char('0')) ? QLatin1Char('1') : QLatin1Char('0');
        QVERIFY(!verifyPin(QStringLiteral("2468"), tampered));
        PinCredential badHex = cred1;
        badHex.saltHex[0] = QLatin1Char('z');
        QVERIFY(!badHex.isConfigured());
        QVERIFY(!verifyPin(QStringLiteral("2468"), badHex));

        // RuntimePolicy defaults, serialization round-trip, and requiresAccessControlFeature.
        const RuntimePolicy defaults;
        QVERIFY(defaults.isDefault());
        QVERIFY(!requiresAccessControlFeature(defaults));
        QCOMPARE(RuntimePolicy::fromJson(QJsonObject{}), defaults);
        QCOMPARE(RuntimePolicy::fromJson(defaults.toJson()), defaults);
        QVERIFY(runtimePolicyProblem(QJsonObject{}).isEmpty());
        QVERIFY(runtimePolicyProblem(defaults.toJson()).isEmpty());

        // Non-gating policy tweaks do not require access control feature.
        {
            RuntimePolicy nonGating;
            nonGating.deployment.deploymentId = QStringLiteral("line-01");
            nonGating.deployment.persistLocalEndpoints = false;
            nonGating.kiosk.singleInstance = false;
            nonGating.accessControl.autoLockMinutes = 15;
            QVERIFY(!nonGating.isDefault());
            QVERIFY(!requiresAccessControlFeature(nonGating));
        }

        // Each of the 6 gating booleans triggers requiresAccessControlFeature.
        {
            RuntimePolicy p;
            p.accessControl.enabled = true;
            QVERIFY(requiresAccessControlFeature(p));
        }
        {
            RuntimePolicy p;
            p.kiosk.fullscreen = true;
            QVERIFY(requiresAccessControlFeature(p));
        }
        {
            RuntimePolicy p;
            p.kiosk.requirePinToExit = true;
            QVERIFY(requiresAccessControlFeature(p));
        }
        {
            RuntimePolicy p;
            p.kiosk.lockExternalProjectArg = true;
            QVERIFY(requiresAccessControlFeature(p));
        }
        {
            RuntimePolicy p;
            p.deployment.autoStartDataRecorder = true;
            QVERIFY(requiresAccessControlFeature(p));
        }
        {
            RuntimePolicy p;
            p.deployment.autoArmFaultRecorder = true;
            QVERIFY(requiresAccessControlFeature(p));
        }

        // Full round-trip with PIN credentials.
        RuntimePolicy full;
        full.accessControl.enabled = true;
        full.accessControl.defaultRole = AccessRole::Observer;
        full.accessControl.autoLockMinutes = 30;
        full.accessControl.lockConnectionConfig = false;
        full.accessControl.rolePins.insert(AccessRole::Engineer, cred1);
        full.accessControl.rolePins.insert(AccessRole::Admin, lowIter);
        full.kiosk.fullscreen = true;
        full.kiosk.requirePinToExit = true;
        full.kiosk.lockExternalProjectArg = true;
        full.kiosk.singleInstance = false;
        full.deployment.deploymentId = QStringLiteral("cell-test-bay-3");
        full.deployment.persistLocalEndpoints = false;
        full.deployment.autoStartDataRecorder = true;
        full.deployment.autoArmFaultRecorder = true;

        const QJsonObject fullJson = full.toJson();
        QVERIFY2(runtimePolicyProblem(fullJson).isEmpty(), qPrintable(runtimePolicyProblem(fullJson)));
        const QJsonObject engPinJson = fullJson.value(QStringLiteral("accessControl"))
                                           .toObject()
                                           .value(QStringLiteral("rolePins"))
                                           .toObject()
                                           .value(QStringLiteral("engineer"))
                                           .toObject();
        QCOMPARE(engPinJson.value(QStringLiteral("algorithm")).toString(), QStringLiteral("pbkdf2-sha256"));
        QCOMPARE(engPinJson.value(QStringLiteral("salt")).toString(), cred1.saltHex);
        QCOMPARE(engPinJson.value(QStringLiteral("hash")).toString(), cred1.hashHex);
        QCOMPARE(engPinJson.value(QStringLiteral("iterations")).toInt(), 12000);
        const RuntimePolicy restored = RuntimePolicy::fromJson(fullJson);
        QCOMPARE(restored, full);
        QVERIFY(verifyPin(QStringLiteral("2468"), restored.accessControl.rolePins.value(AccessRole::Engineer)));
        QVERIFY(verifyPin(QStringLiteral("1111"), restored.accessControl.rolePins.value(AccessRole::Admin)));

        // Plaintext secret rejection (at any nesting depth or casing).
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"pin", "1234"}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"password", "secret"}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"passphrase", "open-sesame"}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"deployment", QJsonObject{{"token", "tok-1234"}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{
            {"accessControl", QJsonObject{
                {"rolePins", QJsonObject{{"admin", QJsonObject{{"PIN", "9999"}}}}}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{
            {"deployment", QJsonObject{{"Password", "abc"}}}}).isEmpty());

        // Range, role, algorithm, and kiosk dependency validation.
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"autoLockMinutes", -1}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"autoLockMinutes", 481}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"autoLockMinutes", 1.5}}}}).isEmpty());
        QVERIFY(runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"autoLockMinutes", 0}}}}).isEmpty());
        QVERIFY(runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"autoLockMinutes", 480}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"defaultRole", "root"}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"defaultRole", ""}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"defaultRole", "engineer"}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"defaultRole", "admin"}}}}).isEmpty());
        QVERIFY(runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"defaultRole", "observer"}}}}).isEmpty());
        QVERIFY(runtimePolicyProblem(QJsonObject{{"accessControl", QJsonObject{{"defaultRole", "operator"}}}}).isEmpty());

        // requirePinToExit requires accessControl.enabled == true AND Engineer or Admin PIN.
        QVERIFY(!runtimePolicyProblem(QJsonObject{
            {"accessControl", QJsonObject{{"enabled", false}}},
            {"kiosk", QJsonObject{{"requirePinToExit", true}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{
            {"accessControl", QJsonObject{
                {"enabled", false},
                {"rolePins", QJsonObject{{"engineer", QJsonObject{
                    {"algorithm", "pbkdf2-sha256"}, {"salt", cred1.saltHex}, {"hash", cred1.hashHex}, {"iterations", 10000}}}}}}},
            {"kiosk", QJsonObject{{"requirePinToExit", true}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{
            {"accessControl", QJsonObject{
                {"enabled", true},
                {"rolePins", QJsonObject{{"operator", QJsonObject{
                    {"algorithm", "pbkdf2-sha256"}, {"salt", cred1.saltHex}, {"hash", cred1.hashHex}, {"iterations", 10000}}}}}}},
            {"kiosk", QJsonObject{{"requirePinToExit", true}}}}).isEmpty());
        QVERIFY(runtimePolicyProblem(QJsonObject{
            {"accessControl", QJsonObject{
                {"enabled", true},
                {"rolePins", QJsonObject{{"engineer", QJsonObject{
                    {"algorithm", "pbkdf2-sha256"}, {"salt", cred1.saltHex}, {"hash", cred1.hashHex}, {"iterations", 10000}}}}}}},
            {"kiosk", QJsonObject{{"requirePinToExit", true}}}}).isEmpty());

        QVERIFY(!runtimePolicyProblem(QJsonObject{
            {"accessControl", QJsonObject{
                {"rolePins", QJsonObject{{"ghost", QJsonObject{
                    {"algorithm", "pbkdf2-sha256"}, {"salt", cred1.saltHex}, {"hash", cred1.hashHex}, {"iterations", 10000}}}}}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{
            {"accessControl", QJsonObject{
                {"rolePins", QJsonObject{{"admin", QJsonObject{
                    {"algorithm", "sha256"}, {"salt", cred1.saltHex}, {"hash", cred1.hashHex}, {"iterations", 10000}}}}}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{
            {"accessControl", QJsonObject{
                {"rolePins", QJsonObject{{"admin", QJsonObject{
                    {"algorithm", "pbkdf2-sha256"}, {"salt", "abcd"}, {"hash", cred1.hashHex}, {"iterations", 10000}}}}}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{
            {"accessControl", QJsonObject{
                {"rolePins", QJsonObject{{"admin", QJsonObject{
                    {"algorithm", "pbkdf2-sha256"}, {"salt", cred1.saltHex}, {"hash", "deadbeef"}, {"iterations", 10000}}}}}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{
            {"accessControl", QJsonObject{
                {"rolePins", QJsonObject{{"admin", QJsonObject{
                    {"algorithm", "pbkdf2-sha256"}, {"salt", cred1.saltHex}, {"hash", cred1.hashHex}, {"iterations", 9999}}}}}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{
            {"accessControl", QJsonObject{
                {"rolePins", QJsonObject{{"admin", QJsonObject{
                    {"algorithm", "pbkdf2-sha256"}, {"salt", cred1.saltHex}, {"hash", cred1.hashHex}, {"iterations", 2000000}}}}}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"kiosk", QJsonObject{{"fullscreen", "yes"}}}}).isEmpty());
        QVERIFY(!runtimePolicyProblem(QJsonObject{{"deployment", QJsonObject{{"deploymentId", 42}}}}).isEmpty());
    }

    void uidp16RequiredFeaturesAndVersionOrdering()
    {
        // Existing 1.0..1.5 projects keep their exact minimum format versions and never emit requiredFeatures.
        {
            Project v10;
            v10.widgets = QJsonArray{QJsonObject{{"id", "lbl"}, {"type", "Label"}}};
            const QJsonObject doc = v10.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.0"));
            QVERIFY(!doc.contains("requiredFeatures"));
            QVERIFY(!doc.contains("runtimePolicy"));
        }
        {
            Project v11;
            v11.widgets = QJsonArray{QJsonObject{{"id", "plc"}, {"type", "S7ConfigCard"}}};
            const QJsonObject doc = v11.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.1"));
            QVERIFY(!doc.contains("requiredFeatures"));
        }
        {
            Project v12;
            v12.widgets = QJsonArray{
                QJsonObject{{"id", "com1"}, {"type", "SerialConfigCard"}},
                QJsonObject{{"id", "btn"}, {"type", "PushButton"},
                            {"properties", QJsonObject{{"commandTargetId", "com1"}, {"command", "PING"}}}},
            };
            const QJsonObject doc = v12.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.2"));
            QVERIFY(!doc.contains("requiredFeatures"));
        }
        {
            Project v13;
            v13.logic = QJsonObject{{"points", QJsonArray{QJsonObject{{"name", "temp"}, {"initialValue", 20.0}}}}};
            const QJsonObject doc = v13.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.3"));
            QVERIFY(!doc.contains("requiredFeatures"));
        }
        {
            Project v14;
            v14.enumTables = QJsonObject{{"mode", "0=Off\n1=On"}};
            const QJsonObject doc = v14.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.4"));
            QVERIFY(!doc.contains("requiredFeatures"));
        }
        {
            Project v15;
            v15.widgets = QJsonArray{
                QJsonObject{{"id", "chart"}, {"type", "RealtimeChart"},
                            {"properties", QJsonObject{{"xAxisMode", QStringLiteral("相对时间")}}}},
            };
            const QJsonObject doc = v15.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.5"));
            QVERIFY(!doc.contains("requiredFeatures"));
        }

        // Default RuntimePolicy does not emit runtimePolicy or bump version to 1.6.
        {
            Project p;
            p.runtimePolicy = RuntimePolicy{}.toJson();
            const QJsonObject doc = p.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.0"));
            QVERIFY(!doc.contains("runtimePolicy"));
            QVERIFY(!doc.contains("requiredFeatures"));
        }

        // AccessControl policy emits 1.6 + runtime.accessControl.v1 + runtimePolicy, and round-trips everywhere.
        {
            RuntimePolicy policy;
            policy.accessControl.enabled = true;
            policy.accessControl.defaultRole = AccessRole::Observer;
            policy.accessControl.rolePins.insert(AccessRole::Admin, hashPin(QStringLiteral("4321"), 10000));

            Project p;
            p.runtimePolicy = policy.toJson();
            const QJsonObject doc = p.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.6"));
            QCOMPARE(doc.value("requiredFeatures").toArray(),
                     QJsonArray{QLatin1String(RequiredFeatures::AccessControl)});
            QVERIFY(doc.contains("runtimePolicy"));

            Project validated, loaded, draft;
            QString error;
            QVERIFY2(Project::validate(doc, &error, false, &validated), qPrintable(error));
            QCOMPARE(RuntimePolicy::fromJson(validated.runtimePolicy), policy);
            QVERIFY2(Project::fromJson(doc, &loaded, &error), qPrintable(error));
            QCOMPARE(RuntimePolicy::fromJson(loaded.runtimePolicy), policy);
            QVERIFY2(Project::fromJsonForEditing(doc, &draft, &error), qPrintable(error));
            QCOMPARE(RuntimePolicy::fromJson(draft.runtimePolicy), policy);
            QCOMPARE(Project::fromTrustedJson(doc).runtimePolicy, doc.value("runtimePolicy").toObject());

            // Downgrading to 1.5 fails.
            QJsonObject downgraded = doc;
            downgraded.insert("version", "1.5");
            error.clear();
            QVERIFY(!Project::validate(downgraded, &error));
            QVERIFY2(error.contains(QStringLiteral("UIDP 1.6")), qPrintable(error));
            error.clear();
            QVERIFY(!Project::fromJson(downgraded, &loaded, &error));
            QVERIFY2(error.contains(QStringLiteral("UIDP 1.6")), qPrintable(error));
            error.clear();
            QVERIFY(!Project::fromJsonForEditing(downgraded, &draft, &error));
            QVERIFY2(error.contains(QStringLiteral("UIDP 1.6")), qPrintable(error));
        }

        // Widget requiredRole (nested) triggers runtime.accessControl.v1.
        {
            Project p;
            p.widgets = QJsonArray{QJsonObject{
                {"id", "group"}, {"type", "GroupBox"},
                {"children", QJsonArray{QJsonObject{
                    {"id", "btn"}, {"type", "PushButton"},
                    {"properties", QJsonObject{{"requiredRole", "engineer"}}}}}}}};
            const QJsonObject doc = p.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.6"));
            QCOMPARE(doc.value("requiredFeatures").toArray(),
                     QJsonArray{QLatin1String(RequiredFeatures::AccessControl)});
            QString error;
            QVERIFY2(Project::validate(doc, &error), qPrintable(error));
        }

        // RealtimeChart multiAxis (yAxisLayout, _curve_i_yAxis, and legacy _curve_i_curveYAxis bounded by curveCount).
        for (const QJsonObject &chartProps : {
                 QJsonObject{{"yAxisLayout", QStringLiteral("左右双轴")}},
                 QJsonObject{{"yAxisLayout", QStringLiteral("独立分栏")}},
                 QJsonObject{{"curveCount", 2}, {"_curve_1_yAxis", QStringLiteral("右轴")}},
                 QJsonObject{{"curveCount", 2}, {"_curve_1_curveYAxis", QStringLiteral("右轴")}},
             }) {
            Project p;
            p.widgets = QJsonArray{QJsonObject{
                {"id", "box"}, {"type", "CardContainer"},
                {"children", QJsonArray{QJsonObject{
                    {"id", "chart"}, {"type", "RealtimeChart"}, {"properties", chartProps}}}}}};
            const QJsonObject doc = p.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.6"));
            QCOMPARE(doc.value("requiredFeatures").toArray(),
                     QJsonArray{QLatin1String(RequiredFeatures::MultiAxisChart)});
            QString error;
            QVERIFY2(Project::validate(doc, &error), qPrintable(error));
        }

        // Dormant _curve_1_yAxis beyond chartCurveCount (default 1) must NOT trigger MultiAxisChart or bump to 1.6.
        {
            Project p;
            p.widgets = QJsonArray{QJsonObject{
                {"id", "chart"}, {"type", "RealtimeChart"},
                {"properties", QJsonObject{{"curveCount", 1}, {"_curve_1_yAxis", QStringLiteral("右轴")}}}}};
            const QJsonObject doc = p.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.0"));
            QVERIFY(!doc.contains("requiredFeatures"));
            QString error;
            QVERIFY2(Project::validate(doc, &error), qPrintable(error));
        }

        // Reject ToggleSwitch with parameterName + requiredRole: "observer".
        {
            Project p;
            p.logic = QJsonObject{{"points", QJsonArray{QJsonObject{
                {"name", "PumpEnable"}, {"kind", QStringLiteral("参数")}, {"initialValue", false}}}}};
            p.widgets = QJsonArray{QJsonObject{
                {"id", "sw1"}, {"type", "ToggleSwitch"},
                {"properties", QJsonObject{{"parameterName", "PumpEnable"}, {"requiredRole", "observer"}}}}};
            const QJsonObject doc = p.toJson();
            QString error;
            QVERIFY(!Project::validate(doc, &error));
            QVERIFY2(error.contains(QStringLiteral("requiredRole")), qPrintable(error));
            Project loaded;
            QVERIFY(!Project::fromJson(doc, &loaded, &error));
        }

        {
            Project p;
            p.widgets = QJsonArray{QJsonObject{
                {"id", "chart"}, {"type", "RealtimeChart"},
                {"properties", QJsonObject{{"plotMode", QStringLiteral("X-Y 轨迹")}}}}};
            const QJsonObject doc = p.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.6"));
            QCOMPARE(doc.value("requiredFeatures").toArray(),
                     QJsonArray{QLatin1String(RequiredFeatures::XyPlotChart)});
            QString error;
            QVERIFY2(Project::validate(doc, &error), qPrintable(error));
        }

        // Combined v1.4 + v1.5 + v1.6 features validate cleanly under UIDP 1.6 (version ordering check).
        {
            RuntimePolicy policy;
            policy.kiosk.fullscreen = true;
            Project p;
            p.enumTables = QJsonObject{{"state", "0=Idle\n1=Run"}};
            p.runtimePolicy = policy.toJson();
            p.widgets = QJsonArray{
                QJsonObject{{"id", "edit"}, {"type", "LineEdit"},
                            {"properties", QJsonObject{{"inputType", "integer"}, {"inputOnly", true},
                                                       {"requiredRole", "operator"}}}},
                QJsonObject{{"id", "chart1"}, {"type", "RealtimeChart"},
                            {"properties", QJsonObject{{"xAxisMode", QStringLiteral("相对时间")},
                                                       {"yAxisLayout", QStringLiteral("左右双轴")}}}},
                QJsonObject{{"id", "chart2"}, {"type", "RealtimeChart"},
                            {"properties", QJsonObject{{"plotMode", QStringLiteral("X-Y 轨迹")}}}},
            };
            const QJsonObject doc = p.toJson();
            QCOMPARE(doc.value("version").toString(), QStringLiteral("1.6"));
            QCOMPARE(doc.value("requiredFeatures").toArray(),
                     QJsonArray({QLatin1String(RequiredFeatures::MultiAxisChart),
                                 QLatin1String(RequiredFeatures::XyPlotChart),
                                 QLatin1String(RequiredFeatures::AccessControl)}));

            Project loaded, draft;
            QString error;
            QVERIFY2(Project::validate(doc, &error), qPrintable(error));
            QVERIFY2(Project::fromJson(doc, &loaded, &error), qPrintable(error));
            QCOMPARE(loaded.toJson(), doc);
            QVERIFY2(Project::fromJsonForEditing(doc, &draft, &error), qPrintable(error));
            QCOMPARE(draft.toJson(), doc);

            // UIDP 1.6 requiredFeatures subset consistency: omitting requiredFeatures or missing any computed capability fails.
            {
                QJsonObject missingArray = doc;
                missingArray.remove(QStringLiteral("requiredFeatures"));
                error.clear();
                QVERIFY(!Project::validate(missingArray, &error));
                QVERIFY2(error.contains(QStringLiteral("requiredFeatures")), qPrintable(error));
                QVERIFY(!Project::fromJson(missingArray, &loaded, &error));
            }
            {
                QJsonObject incomplete = doc;
                incomplete.insert(QStringLiteral("requiredFeatures"),
                                  QJsonArray{QLatin1String(RequiredFeatures::AccessControl)});
                error.clear();
                QVERIFY(!Project::validate(incomplete, &error));
                QVERIFY2(error.contains(QStringLiteral("requiredFeatures")), qPrintable(error));
                QVERIFY(!Project::fromJson(incomplete, &loaded, &error));
            }
        }

        // Fail-closed rejection for unknown requiredFeatures.
        {
            Project base;
            QJsonObject doc = base.toJson();
            doc.insert("version", "1.6");
            doc.insert("requiredFeatures", QJsonArray{"future.capability.v99"});
            Project loaded, draft;
            QString error;
            QVERIFY(!Project::validate(doc, &error));
            QVERIFY2(error.contains(QStringLiteral("future.capability.v99")), qPrintable(error));
            error.clear();
            QVERIFY(!Project::fromJson(doc, &loaded, &error));
            QVERIFY2(error.contains(QStringLiteral("future.capability.v99")), qPrintable(error));
            error.clear();
            QVERIFY(!Project::fromJsonForEditing(doc, &draft, &error));
            QVERIFY2(error.contains(QStringLiteral("future.capability.v99")), qPrintable(error));
        }

        // Plaintext PIN inside project.runtimePolicy is rejected by validate/fromJson/fromJsonForEditing.
        {
            Project base;
            QJsonObject doc = base.toJson();
            doc.insert("version", "1.6");
            doc.insert("runtimePolicy", QJsonObject{{"accessControl", QJsonObject{{"enabled", true}, {"pin", "1234"}}}});
            Project loaded, draft;
            QString error;
            QVERIFY(!Project::validate(doc, &error));
            QVERIFY2(error.contains(QStringLiteral("pin")), qPrintable(error));
            QVERIFY(!Project::fromJson(doc, &loaded, &error));
            QVERIFY(!Project::fromJsonForEditing(doc, &draft, &error));
        }
    }

    void v015WidgetMetadataContracts()
    {
        const auto &reg = WidgetRegistry::instance();

        // Connection cards autoConnect / autoReconnect / reconnectIntervalMs.
        for (const char *type : {"SerialConfigCard", "TcpConfigCard", "UdpConfigCard", "MqttConfigCard", "CanConfigCard"}) {
            const WidgetMeta *meta = reg.find(QLatin1String(type));
            QVERIFY2(meta, type);
            const PropDef *ac = meta->prop(QStringLiteral("autoConnect"));
            const PropDef *ar = meta->prop(QStringLiteral("autoReconnect"));
            const PropDef *ri = meta->prop(QStringLiteral("reconnectIntervalMs"));
            QVERIFY2(ac && ac->type == PropType::Bool && ac->defaultValue == QJsonValue(false), type);
            QVERIFY2(ar && ar->type == PropType::Bool && ar->defaultValue == QJsonValue(false), type);
            QVERIFY2(ri && ri->type == PropType::Int && ri->defaultValue == QJsonValue(2000), type);
            QCOMPARE(ri->minimum, std::optional<double>(200));
            QCOMPARE(ri->maximum, std::optional<double>(60000));
            QCOMPARE(ri->visibilityProperty, QStringLiteral("autoReconnect"));
        }

        // Interactive command widgets + DataSendCard requiredRole.
        const QStringList expectedRoleOptions{QString(), QStringLiteral("operator"), QStringLiteral("engineer"),
                                              QStringLiteral("admin")};
        for (const char *type : {"PushButton", "LineEdit", "ComboBox", "ToggleSwitch", "Slider", "SpinBox", "DataSendCard"}) {
            const WidgetMeta *meta = reg.find(QLatin1String(type));
            QVERIFY2(meta, type);
            const PropDef *rr = meta->prop(QStringLiteral("requiredRole"));
            QVERIFY2(rr && rr->type == PropType::Enum && rr->defaultValue == QJsonValue(QString()), type);
            QCOMPARE(rr->options, expectedRoleOptions);
        }

        // RealtimeChart v0.15 properties.
        const WidgetMeta *chart = reg.find(QStringLiteral("RealtimeChart"));
        QVERIFY(chart);
        const PropDef *plotMode = chart->prop(QStringLiteral("plotMode"));
        QVERIFY(plotMode && plotMode->type == PropType::Enum);
        QCOMPARE(plotMode->defaultValue, QJsonValue(QStringLiteral("时序曲线")));
        QCOMPARE(plotMode->options, QStringList({QStringLiteral("时序曲线"), QStringLiteral("X-Y 轨迹")}));

        const PropDef *yLayout = chart->prop(QStringLiteral("yAxisLayout"));
        QVERIFY(yLayout && yLayout->type == PropType::Enum);
        QCOMPARE(yLayout->defaultValue, QJsonValue(QStringLiteral("单轴")));
        QCOMPARE(yLayout->options, QStringList({QStringLiteral("单轴"), QStringLiteral("左右双轴"), QStringLiteral("独立分栏")}));
        QCOMPARE(yLayout->visibilityProperty, QStringLiteral("plotMode"));

        const PropDef *envEnabled = chart->prop(QStringLiteral("xyEnvelopeEnabled"));
        QVERIFY(envEnabled && envEnabled->type == PropType::Bool && envEnabled->defaultValue == QJsonValue(false));
        QCOMPARE(envEnabled->visibilityProperty, QStringLiteral("plotMode"));

        for (const char *bound : {"xyEnvelopeXMin", "xyEnvelopeXMax", "xyEnvelopeYMin", "xyEnvelopeYMax"}) {
            const PropDef *p = chart->prop(QLatin1String(bound));
            QVERIFY2(p && p->type == PropType::Float && !p->minimum.has_value() && !p->maximum.has_value(), bound);
            QCOMPARE(p->visibilityProperty, QStringLiteral("xyEnvelopeEnabled"));
        }

        const PropDef *curveYAxis = chart->prop(QStringLiteral("curveYAxis"));
        QVERIFY(curveYAxis && curveYAxis->type == PropType::Enum);
        QCOMPARE(curveYAxis->defaultValue, QJsonValue(QStringLiteral("左轴")));
        QCOMPARE(curveYAxis->options, QStringList({QStringLiteral("左轴"), QStringLiteral("右轴")}));

        // DigitalTimingChart must NOT get curveYAxis.
        const WidgetMeta *timing = reg.find(QStringLiteral("DigitalTimingChart"));
        QVERIFY(timing);
        QVERIFY(!timing->prop(QStringLiteral("curveYAxis")));
    }

    void v016RequiredFeaturesAndBackwardCompat()
    {
        auto &packs = SvgWidgetPackRegistry::instance();
        QTemporaryDir isolatedUserDir;
        QVERIFY(isolatedUserDir.isValid());
        const auto cleanup = qScopeGuard([&packs] {
            packs.clearDynamicPacksForTest();
            packs.clearUserPackDirForTest();
        });
        packs.setUserPackDirForTest(isolatedUserDir.path());

        // 1. VisionView emits widget.visionView.v1 under UIDP 1.6.
        {
            Project p;
            p.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("cam1")},
                            {QStringLiteral("type"), QStringLiteral("VisionView")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                     {QStringLiteral("y"), 10},
                                                                     {QStringLiteral("w"), 420},
                                                                     {QStringLiteral("h"), 280}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("sourceMode"), QStringLiteral("本地图像/测试源")},
                                         {QStringLiteral("sourceUrl"), QStringLiteral("sim://inspection")}}}}};
            const QJsonObject doc = p.toJson();
            QCOMPARE(doc.value(QStringLiteral("version")).toString(), QStringLiteral("1.6"));
            QCOMPARE(doc.value(QStringLiteral("requiredFeatures")).toArray(),
                     QJsonArray{QLatin1String(RequiredFeatures::VisionView)});
            QString err;
            QVERIFY2(Project::validate(doc, &err), qPrintable(err));
            Project loaded;
            QVERIFY2(Project::fromJson(doc, &loaded, &err), qPrintable(err));
            QCOMPARE(loaded.toJson(), doc);
        }

        // 2. .fhmipack widget emits widget.svgPack.v1 under UIDP 1.6.
        {
            const QString packPath =
                QDir(QStringLiteral(FHMI_EXAMPLES_DIR)).filePath(QStringLiteral("widget-packs/smart-vision-station.fhmipack"));
            QString err;
            QVERIFY2(packs.loadPackFile(packPath, QStringLiteral("file"), &err), qPrintable(err));

            Project p;
            p.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("ring1")},
                            {QStringLiteral("type"), QStringLiteral("fhmi.vision.RingLight")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                     {QStringLiteral("y"), 10},
                                                                     {QStringLiteral("w"), 160},
                                                                     {QStringLiteral("h"), 140}}},
                            {QStringLiteral("properties"), QJsonObject{{QStringLiteral("title"), QStringLiteral("Ring")}}}}};
            const QJsonObject doc = p.toJson();
            QCOMPARE(doc.value(QStringLiteral("version")).toString(), QStringLiteral("1.6"));
            QCOMPARE(doc.value(QStringLiteral("requiredFeatures")).toArray(),
                     QJsonArray{QLatin1String(RequiredFeatures::SvgWidgetPack)});
            QVERIFY2(Project::validate(doc, &err), qPrintable(err));
            Project loaded;
            QVERIFY2(Project::fromJson(doc, &loaded, &err), qPrintable(err));
            QCOMPARE(loaded.toJson(), doc);
        }

        // 3. Projects without VisionView / pack widgets preserve 1.0 - 1.5 versions and emit no requiredFeatures.
        {
            Project v10;
            v10.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("lbl")},
                            {QStringLiteral("type"), QStringLiteral("Label")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 0},
                                                                     {QStringLiteral("y"), 0},
                                                                     {QStringLiteral("w"), 120},
                                                                     {QStringLiteral("h"), 30}}}}};
            const QJsonObject doc10 = v10.toJson();
            QCOMPARE(doc10.value(QStringLiteral("version")).toString(), QStringLiteral("1.0"));
            QVERIFY(!doc10.contains(QStringLiteral("requiredFeatures")));

            Project v15;
            v15.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("edit")},
                            {QStringLiteral("type"), QStringLiteral("LineEdit")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 0},
                                                                     {QStringLiteral("y"), 0},
                                                                     {QStringLiteral("w"), 180},
                                                                     {QStringLiteral("h"), 36}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("inputType"), QStringLiteral("integer")},
                                         {QStringLiteral("inputMin"), 1},
                                         {QStringLiteral("inputMax"), 100}}}}};
            const QJsonObject doc15 = v15.toJson();
            QCOMPARE(doc15.value(QStringLiteral("version")).toString(), QStringLiteral("1.5"));
            QVERIFY(!doc15.contains(QStringLiteral("requiredFeatures")));
        }

        // 4. Unknown required feature is rejected strictly across validate, fromJson, and fromJsonForEditing.
        {
            Project base;
            QJsonObject doc = base.toJson();
            doc.insert(QStringLiteral("version"), QStringLiteral("1.6"));
            doc.insert(QStringLiteral("requiredFeatures"), QJsonArray{QStringLiteral("widget.futureHologram.v9")});
            Project loaded, editable;
            QString err;
            QVERIFY(!Project::validate(doc, &err));
            QVERIFY2(err.contains(QStringLiteral("widget.futureHologram.v9")), qPrintable(err));
            err.clear();
            QVERIFY(!Project::fromJson(doc, &loaded, &err));
            QVERIFY2(err.contains(QStringLiteral("widget.futureHologram.v9")), qPrintable(err));
            err.clear();
            QVERIFY(!Project::fromJsonForEditing(doc, &editable, &err));
            QVERIFY2(err.contains(QStringLiteral("widget.futureHologram.v9")), qPrintable(err));
        }
    }

    void v016SvgWidgetPackValidationAndPointerStability()
    {
        auto &packs = SvgWidgetPackRegistry::instance();
        auto &registry = WidgetRegistry::instance();
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const auto cleanup = qScopeGuard([&packs] {
            packs.clearDynamicPacksForTest();
            packs.clearUserPackDirForTest();
        });
        packs.setUserPackDirForTest(tempDir.filePath(QStringLiteral("user-packs")));

        // 1. Official smart-vision-station.fhmipack and vision-forensics-demo.uidp load cleanly under strict Project::load.
        const QString officialPackPath =
            QDir(QStringLiteral(FHMI_EXAMPLES_DIR)).filePath(QStringLiteral("widget-packs/smart-vision-station.fhmipack"));
        const QString demoProjectPath =
            QDir(QStringLiteral(FHMI_EXAMPLES_DIR)).filePath(QStringLiteral("vision-forensics-demo.uidp"));
        QString err;
        QVERIFY2(packs.loadPackFile(officialPackPath, QStringLiteral("file"), &err), qPrintable(err));
        QVERIFY(packs.hasWidgetType(QStringLiteral("fhmi.vision.RingLight")));
        QVERIFY(packs.hasWidgetType(QStringLiteral("fhmi.vision.ConveyorStopper")));
        QVERIFY(packs.hasWidgetType(QStringLiteral("fhmi.vision.RejectPusher")));

        Project demo;
        QVERIFY2(Project::load(demoProjectPath, &demo, &err), qPrintable(err));
        QVERIFY(!demo.widgets.isEmpty());

        // 2. Pointer stability (std::deque backing): pointers to PushButton & fhmi.vision.RingLight remain identical
        //    even after registering many additional dynamic packs.
        const WidgetMeta *pushPtrBefore = registry.find(QStringLiteral("PushButton"));
        const WidgetMeta *packPtrBefore = registry.find(QStringLiteral("fhmi.vision.RingLight"));
        QVERIFY(pushPtrBefore != nullptr);
        QVERIFY(packPtrBefore != nullptr);

        const QString validSvg = QStringLiteral(
            "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">"
            "<rect x=\"10\" y=\"10\" width=\"80\" height=\"80\" fill=\"{{body}}\" stroke=\"{{edge}}\"/></svg>");
        for (int i = 0; i < 16; ++i) {
            const QString packId = QStringLiteral("acme.dyn%1").arg(i);
            QJsonArray widgets;
            for (int j = 0; j < 4; ++j) {
                widgets.append(QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("Unit%1").arg(j)},
                    {QStringLiteral("name"), QStringLiteral("Unit %1").arg(j)},
                    {QStringLiteral("group"), QStringLiteral("equipment")},
                    {QStringLiteral("mode"), QStringLiteral("number")},
                    {QStringLiteral("svg"), validSvg},
                });
            }
            const QJsonObject manifest{
                {QStringLiteral("formatVersion"), 1},
                {QStringLiteral("packId"), packId},
                {QStringLiteral("name"), QStringLiteral("Dynamic Pack %1").arg(i)},
                {QStringLiteral("version"), QStringLiteral("1.0.0")},
                {QStringLiteral("widgets"), widgets},
            };
            const QString filePath = tempDir.filePath(QStringLiteral("%1.fhmipack").arg(packId));
            QFile out(filePath);
            QVERIFY(out.open(QIODevice::WriteOnly));
            out.write(QJsonDocument(manifest).toJson(QJsonDocument::Compact));
            out.close();
            QVERIFY2(packs.loadPackFile(filePath, QStringLiteral("file"), &err), qPrintable(err));
        }

        QCOMPARE(registry.find(QStringLiteral("PushButton")), pushPtrBefore);
        QCOMPARE(registry.find(QStringLiteral("fhmi.vision.RingLight")), packPtrBefore);

        // 3. Malicious & oversize SVG rejection in both validatePackSvg() and loadPackFile().
        const auto checkRejectedSvg = [&](const char *label, const QString &badSvg) {
            QString svgErr;
            QVERIFY2(!validatePackSvg(badSvg, &svgErr), label);
            QVERIFY2(!svgErr.isEmpty(), label);

            const QJsonObject badManifest{
                {QStringLiteral("formatVersion"), 1},
                {QStringLiteral("packId"), QStringLiteral("evil.pack")},
                {QStringLiteral("name"), QStringLiteral("Evil Pack")},
                {QStringLiteral("widgets"),
                 QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("BadWidget")},
                                        {QStringLiteral("name"), QStringLiteral("Bad")},
                                        {QStringLiteral("group"), QStringLiteral("equipment")},
                                        {QStringLiteral("mode"), QStringLiteral("number")},
                                        {QStringLiteral("svg"), badSvg}}}}};
            const QString badPath = tempDir.filePath(QStringLiteral("bad_%1.fhmipack").arg(QLatin1String(label)));
            QFile f(badPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QJsonDocument(badManifest).toJson(QJsonDocument::Compact));
            f.close();
            QString loadErr;
            QVERIFY2(!packs.loadPackFile(badPath, QStringLiteral("file"), &loadErr), label);
            QVERIFY2(!loadErr.isEmpty(), label);
        };

        checkRejectedSvg(
            "script",
            QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><script>alert(1)</script><rect width=\"10\" height=\"10\"/></svg>"));
        checkRejectedSvg(
            "doctype_entity",
            QStringLiteral("<!DOCTYPE svg [<!ENTITY xxe \"boom\">]><svg xmlns=\"http://www.w3.org/2000/svg\"><text>&xxe;</text></svg>"));
        checkRejectedSvg(
            "onload",
            QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" onload=\"alert(1)\"><rect width=\"10\" height=\"10\"/></svg>"));
        checkRejectedSvg(
            "external_href",
            QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><image href=\"https://evil.example/a.png\" width=\"10\" height=\"10\"/></svg>"));
        checkRejectedSvg(
            "schemeless_image_href",
            QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><image href=\"/etc/passwd\" width=\"10\" height=\"10\"/></svg>"));
        checkRejectedSvg(
            "xml_stylesheet_pi",
            QStringLiteral("<?xml-stylesheet href=\"http://evil\"?><svg xmlns=\"http://www.w3.org/2000/svg\"><rect width=\"10\" height=\"10\"/></svg>"));
        checkRejectedSvg(
            "style_import",
            QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><style>@import url(http://evil/x.css);</style><rect width=\"10\" height=\"10\"/></svg>"));
        checkRejectedSvg(
            "oversize",
            QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\"><rect width=\"10\" height=\"10\"/><desc>") +
                QString(SvgWidgetPackRegistry::MaxSvgBytes + 64, QLatin1Char('A')) +
                QStringLiteral("</desc></svg>"));

        // Windows reserved device name in packId (e.g. con.demo) must be rejected.
        QVERIFY(!isValidPackId(QStringLiteral("con.demo")));
        {
            const QJsonObject reservedManifest{
                {QStringLiteral("formatVersion"), 1},
                {QStringLiteral("packId"), QStringLiteral("con.demo")},
                {QStringLiteral("name"), QStringLiteral("Reserved Pack")},
                {QStringLiteral("widgets"),
                 QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("Box")},
                                        {QStringLiteral("name"), QStringLiteral("Box")},
                                        {QStringLiteral("group"), QStringLiteral("equipment")},
                                        {QStringLiteral("mode"), QStringLiteral("number")},
                                        {QStringLiteral("svg"), validSvg}}}}};
            QString reservedErr;
            QVERIFY(!packs.loadPackJson(reservedManifest, QString(), QStringLiteral("file"), &reservedErr));
            QVERIFY(!reservedErr.isEmpty());
        }

        // Failed Project::load must NOT wipe an already-loaded project's discovered packs.
        {
            packs.clearDynamicPacksForTest();
            Project loadedDemo;
            QString demoErr;
            QVERIFY2(Project::load(demoProjectPath, &loadedDemo, &demoErr), qPrintable(demoErr));
            QVERIFY(packs.hasWidgetType(QStringLiteral("fhmi.vision.RingLight")));

            const QString bogusPath = tempDir.filePath(QStringLiteral("broken_project.uidp"));
            QFile broken(bogusPath);
            QVERIFY(broken.open(QIODevice::WriteOnly));
            broken.write("{not valid json");
            broken.close();

            Project failedProj;
            QString failErr;
            QVERIFY(!Project::load(bogusPath, &failedProj, &failErr));
            QVERIFY2(packs.hasWidgetType(QStringLiteral("fhmi.vision.RingLight")),
                     "Failed Project::load must not clear previously discovered project packs");
        }

        // 4. Missing pack behavior: strict Project::fromJson rejects naming packId;
        //    Project::fromJsonForEditing preserves properties & bindings losslessly and reports widget.missingPack.
        const QJsonObject missingPackWidget{
            {QStringLiteral("id"), QStringLiteral("valveX")},
            {QStringLiteral("type"), QStringLiteral("acme.missing.CustomValve")},
            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 20},
                                                     {QStringLiteral("y"), 30},
                                                     {QStringLiteral("w"), 150},
                                                     {QStringLiteral("h"), 140}}},
            {QStringLiteral("properties"),
             QJsonObject{{QStringLiteral("title"), QStringLiteral("Custom Valve")},
                         {QStringLiteral("customGain"), 2.5},
                         {QStringLiteral("value"), 42}}},
            {QStringLiteral("binding"),
             QJsonObject{{QStringLiteral("parseMode"), QStringLiteral("工程数据点")},
                         {QStringLiteral("key"), QStringLiteral("ValvePos")}}}};
        const QJsonObject missingDoc{
            {QStringLiteral("version"), QStringLiteral("1.6")},
            {QStringLiteral("requiredFeatures"), QJsonArray{QLatin1String(RequiredFeatures::SvgWidgetPack)}},
            {QStringLiteral("appName"), QStringLiteral("MissingPackProject")},
            {QStringLiteral("logic"),
             QJsonObject{{QStringLiteral("points"),
                          QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("ValvePos")},
                                                 {QStringLiteral("initialValue"), 42}}}}}},
            {QStringLiteral("widgets"), QJsonArray{missingPackWidget}},
        };

        Project strictProj;
        QString strictErr;
        QVERIFY(!Project::fromJson(missingDoc, &strictProj, &strictErr));
        QVERIFY2(strictErr.contains(QStringLiteral("acme.missing")), qPrintable(strictErr));

        Project editableProj;
        QString editErr;
        QVERIFY2(Project::fromJsonForEditing(missingDoc, &editableProj, &editErr), qPrintable(editErr));
        const QJsonObject roundTripped = editableProj.toJson();
        QCOMPARE(roundTripped.value(QStringLiteral("version")).toString(), QStringLiteral("1.6"));
        QCOMPARE(roundTripped.value(QStringLiteral("requiredFeatures")).toArray(),
                 QJsonArray{QLatin1String(RequiredFeatures::SvgWidgetPack)});
        const QJsonObject rtWidget = roundTripped.value(QStringLiteral("widgets")).toArray().first().toObject();
        QCOMPARE(rtWidget.value(QStringLiteral("type")).toString(), QStringLiteral("acme.missing.CustomValve"));
        QCOMPARE(rtWidget.value(QStringLiteral("properties")).toObject().value(QStringLiteral("customGain")).toDouble(),
                 2.5);
        QCOMPARE(rtWidget.value(QStringLiteral("binding")).toObject().value(QStringLiteral("key")).toString(),
                 QStringLiteral("ValvePos"));

        const auto report = inspectProject(editableProj);
        bool sawMissingPackDiag = false;
        for (const auto &issue : report.issues) {
            if (issue.code == QLatin1String("widget.missingPack") &&
                issue.message.contains(QStringLiteral("acme.missing"))) {
                sawMissingPackDiag = true;
                break;
            }
        }
        QVERIFY2(sawMissingPackDiag, "Expected widget.missingPack diagnostic naming acme.missing");
    }

    void timerWidgetAndAutomationCommandV16()
    {
        // 1. Timer metadata, bindProperty, widgetReadsStoredBinding
        const WidgetMeta *timerMeta = WidgetRegistry::instance().find(QStringLiteral("Timer"));
        QVERIFY(timerMeta);
        QCOMPARE(timerMeta->category, WidgetCategory::Display);
        QCOMPARE(timerMeta->displayNameEn, QStringLiteral("Timer / Countdown"));
        QCOMPARE(timerMeta->icon, QStringLiteral("stop_watch"));
        QCOMPARE(timerMeta->defaultWidth, 248);
        QCOMPARE(timerMeta->defaultHeight, 132);
        QCOMPARE(timerMeta->minWidth, 128);
        QCOMPARE(timerMeta->minHeight, 56);
        QVERIFY(!timerMeta->prop(QStringLiteral("commandMode")));
        QVERIFY(timerMeta->prop(QStringLiteral("requiredRole")));
        QCOMPARE(timerMeta->bindProperty(), QStringLiteral("remainingSeconds"));
        QVERIFY(!widgetReadsStoredBinding(*timerMeta, QJsonObject{{QStringLiteral("timerMode"), TimerMode::Countdown}}));
        QVERIFY(!widgetReadsStoredBinding(*timerMeta, QJsonObject{{QStringLiteral("timerMode"), TimerMode::CountUp}}));
        QVERIFY(!widgetReadsStoredBinding(*timerMeta, QJsonObject{{QStringLiteral("timerMode"), TimerMode::Stopwatch}}));
        QVERIFY(widgetReadsStoredBinding(*timerMeta, QJsonObject{{QStringLiteral("timerMode"), TimerMode::ExternalRemaining}}));

        // 2. Nested Timer emits widget.timer.v1
        Project nestedProj;
        nestedProj.widgets = QJsonArray{QJsonObject{
            {QStringLiteral("id"), QStringLiteral("box1")},
            {QStringLiteral("type"), QStringLiteral("GroupBox")},
            {QStringLiteral("children"), QJsonArray{QJsonObject{
                {QStringLiteral("id"), QStringLiteral("t_nested")},
                {QStringLiteral("type"), QStringLiteral("Timer")}}}}}};
        const QStringList nestedFeatures = Project::requiredFeatures(nestedProj.widgets, nestedProj.logic);
        QVERIFY(nestedFeatures.contains(QLatin1String(RequiredFeatures::TimerWidget)));
        QCOMPARE(nestedProj.toJson().value(QStringLiteral("version")).toString(), QStringLiteral("1.6"));

        // 3. encodeAutomationCommandSpec & automationCommandSpecProblem
        {
            const auto textRes = encodeAutomationCommandSpec(
                {{QStringLiteral("commandMode"), QStringLiteral("文本")},
                 {QStringLiteral("command"), QStringLiteral("STOP")}});
            QVERIFY2(textRes.command.has_value(), qPrintable(textRes.error));
            QCOMPARE(textRes.command->bytes, QByteArray("STOP\r\n"));

            const auto hexRes = encodeAutomationCommandSpec(
                {{QStringLiteral("commandMode"), QStringLiteral("HEX")},
                 {QStringLiteral("command"), QStringLiteral("AA 55 01")}});
            QVERIFY2(hexRes.command.has_value(), qPrintable(hexRes.error));
            QCOMPARE(hexRes.command->bytes, QByteArray::fromHex("AA5501"));

            const auto jsonRes = encodeAutomationCommandSpec(
                {{QStringLiteral("commandMode"), QStringLiteral("JSON")},
                 {QStringLiteral("command"), QStringLiteral("{\"stop\":true}")}});
            QVERIFY2(jsonRes.command.has_value(), qPrintable(jsonRes.error));
            QCOMPARE(jsonRes.command->bytes, QByteArray("{\"stop\":true}"));

            const auto mbRes = encodeAutomationCommandSpec(
                {{QStringLiteral("commandMode"), QStringLiteral("Modbus")},
                 {QStringLiteral("mbFunc"), QStringLiteral("06 写单寄存器")},
                 {QStringLiteral("mbSlave"), 1},
                 {QStringLiteral("mbAddress"), 10},
                 {QStringLiteral("mbValue"), QStringLiteral("0")}});
            QVERIFY2(mbRes.command.has_value(), qPrintable(mbRes.error));
            QCOMPARE(mbRes.command->modbus.func, 6);
            QCOMPARE(mbRes.command->modbus.address, 10);

            const auto canRes = encodeAutomationCommandSpec(
                {{QStringLiteral("commandMode"), QStringLiteral("CAN")},
                 {QStringLiteral("canId"), QStringLiteral("102")},
                 {QStringLiteral("command"), QStringLiteral("01 02 03")}});
            QVERIFY2(canRes.command.has_value(), qPrintable(canRes.error));
            QCOMPARE(canRes.command->kind, EncodedCommand::Kind::Can);
            QVERIFY(canRes.command->can.cycleMs.has_value());
            QCOMPARE(*canRes.command->can.cycleMs, 0);

            // Reject invalid specs
            QVERIFY(!automationCommandSpecProblem({}).isEmpty());
            QVERIFY(!automationCommandSpecProblem({{QStringLiteral("commandMode"), QStringLiteral("Unknown")}}).isEmpty());
            QVERIFY(!automationCommandSpecProblem({{QStringLiteral("commandMode"), QStringLiteral("文本")},
                                                   {QStringLiteral("command"), QStringLiteral(" ")}})
                         .isEmpty());
            QVERIFY(!automationCommandSpecProblem({{QStringLiteral("commandMode"), QStringLiteral("文本")},
                                                   {QStringLiteral("command"), QStringLiteral("GO")},
                                                   {QStringLiteral("sendIntervalMs"), 500}})
                         .isEmpty());
            QVERIFY(!automationCommandSpecProblem({{QStringLiteral("commandMode"), QStringLiteral("文本")},
                                                   {QStringLiteral("command"), QStringLiteral("GO")},
                                                   {QStringLiteral("triggerMode"), ButtonTrigger::Momentary}})
                         .isEmpty());
            QVERIFY(!automationCommandSpecProblem({{QStringLiteral("commandMode"), QStringLiteral("文本")},
                                                   {QStringLiteral("command"), QStringLiteral("GO")},
                                                   {QStringLiteral("waitForReply"), true}})
                         .isEmpty());
            QVERIFY(!automationCommandSpecProblem({{QStringLiteral("commandMode"), QStringLiteral("文本")},
                                                   {QStringLiteral("command"), QStringLiteral("GO")},
                                                   {QStringLiteral("commandInputs"),
                                                    QJsonArray{QJsonObject{{QStringLiteral("inputId"), QStringLiteral("le1")}}}}})
                         .isEmpty());
            QVERIFY(!automationCommandSpecProblem({{QStringLiteral("commandMode"), QStringLiteral("CAN")},
                                                   {QStringLiteral("canId"), QStringLiteral("102")},
                                                   {QStringLiteral("command"), QStringLiteral("01")},
                                                   {QStringLiteral("canCycle"), 100}})
                         .isEmpty());
            QVERIFY(!automationCommandSpecProblem({{QStringLiteral("commandMode"), QStringLiteral("Modbus")},
                                                   {QStringLiteral("mbFunc"), QStringLiteral("06 写单寄存器")},
                                                   {QStringLiteral("mbSlave"), 1}})
                         .isEmpty()); // missing mbAddress
            QVERIFY(!automationCommandSpecProblem({{QStringLiteral("commandMode"), QStringLiteral("S7")},
                                                   {QStringLiteral("commandTargetId"), QStringLiteral("s7_1")},
                                                   {QStringLiteral("s7Command"), QJsonObject{{QStringLiteral("address"), QString()}}}})
                         .isEmpty());
        }

        // 4. Route ambiguity check & non-existent card check
        {
            const QJsonArray twoCards{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("ser1")}, {QStringLiteral("type"), QStringLiteral("SerialConfigCard")}},
                QJsonObject{{QStringLiteral("id"), QStringLiteral("tcp1")}, {QStringLiteral("type"), QStringLiteral("TcpConfigCard")}},
            };
            const QJsonObject noTargetSpec{{QStringLiteral("commandMode"), QStringLiteral("文本")},
                                           {QStringLiteral("command"), QStringLiteral("STOP")}};
            QVERIFY(!automationCommandSpecRouteProblem(noTargetSpec, twoCards, QStringLiteral("line")).isEmpty());

            const QJsonObject explicitSpec{{QStringLiteral("commandMode"), QStringLiteral("文本")},
                                           {QStringLiteral("command"), QStringLiteral("STOP")},
                                           {QStringLiteral("commandTargetId"), QStringLiteral("ser1")}};
            QVERIFY2(automationCommandSpecRouteProblem(explicitSpec, twoCards, QStringLiteral("line")).isEmpty(),
                     qPrintable(automationCommandSpecRouteProblem(explicitSpec, twoCards, QStringLiteral("line"))));

            const QJsonObject badCardSpec{{QStringLiteral("commandMode"), QStringLiteral("文本")},
                                          {QStringLiteral("command"), QStringLiteral("STOP")},
                                          {QStringLiteral("commandTargetId"), QStringLiteral("missing_card")}};
            QVERIFY(!automationCommandSpecRouteProblem(badCardSpec, QJsonArray{}, QStringLiteral("line")).isEmpty());
        }

        // 5. Direct feedback loop & momentary button rejection on TimerExpired
        {
            Project p = automationProject();
            p.logic.insert(QStringLiteral("points"), QJsonArray{
                QJsonObject{{QStringLiteral("name"), QStringLiteral("durPt")}, {QStringLiteral("initialValue"), 60}},
                QJsonObject{{QStringLiteral("name"), QStringLiteral("trigPt")}, {QStringLiteral("initialValue"), false}},
                QJsonObject{{QStringLiteral("name"), QStringLiteral("rstPt")}, {QStringLiteral("initialValue"), false}},
                QJsonObject{{QStringLiteral("name"), QStringLiteral("otherPt")}, {QStringLiteral("initialValue"), 0}},
            });
            p.widgets.append(QJsonObject{
                {QStringLiteral("id"), QStringLiteral("t1")},
                {QStringLiteral("type"), QStringLiteral("Timer")},
                {QStringLiteral("properties"), QJsonObject{
                    {QStringLiteral("timerMode"), TimerMode::Countdown},
                    {QStringLiteral("durationPoint"), QStringLiteral("durPt")},
                    {QStringLiteral("triggerPoint"), QStringLiteral("trigPt")},
                    {QStringLiteral("resetPoint"), QStringLiteral("rstPt")}}}});
            p.widgets.append(QJsonObject{
                {QStringLiteral("id"), QStringLiteral("jogBtn")},
                {QStringLiteral("type"), QStringLiteral("PushButton")},
                {QStringLiteral("properties"), QJsonObject{
                    {QStringLiteral("triggerMode"), ButtonTrigger::Momentary},
                    {QStringLiteral("command"), QStringLiteral("A")},
                    {QStringLiteral("releaseCommand"), QStringLiteral("B")}}}});

            QString err;
            // Direct write back to triggerPoint -> rejected
            auto loopRule = automationRule(AutomationTrigger::TimerExpired);
            loopRule.insert(QStringLiteral("timerWidgetId"), QStringLiteral("t1"));
            loopRule.insert(QStringLiteral("actions"), QJsonArray{automationAction("setParameter", "trigPt", "0")});
            p.logic.insert(QStringLiteral("rules"), QJsonArray{loopRule});
            QVERIFY(!Project::validate(p.toJson(), &err));
            QVERIFY(!collectProjectIssues(p).isEmpty());

            // Momentary button -> rejected
            auto jogRule = automationRule(AutomationTrigger::TimerExpired);
            jogRule.insert(QStringLiteral("timerWidgetId"), QStringLiteral("t1"));
            jogRule.insert(QStringLiteral("actions"), QJsonArray{automationAction("triggerButton", "jogBtn")});
            p.logic.insert(QStringLiteral("rules"), QJsonArray{jogRule});
            QVERIFY(!Project::validate(p.toJson(), &err));
            QVERIFY(!collectProjectIssues(p).isEmpty());

            // Valid action + point rename & widget rename
            auto okRule = automationRule(AutomationTrigger::TimerExpired);
            okRule.insert(QStringLiteral("timerWidgetId"), QStringLiteral("t1"));
            okRule.insert(QStringLiteral("actions"), QJsonArray{
                automationAction("setParameter", "otherPt", "1"),
                QJsonObject{{QStringLiteral("kind"), AutomationActionKind::SendCommand},
                            {QStringLiteral("commandSpec"), QJsonObject{
                                {QStringLiteral("commandMode"), QStringLiteral("文本")},
                                {QStringLiteral("command"), QStringLiteral("DONE")},
                                {QStringLiteral("commandTargetId"), QStringLiteral("plc")}}}}});
            p.logic.insert(QStringLiteral("rules"), QJsonArray{okRule});
            QVERIFY2(Project::validate(p.toJson(), &err), qPrintable(err));

            renameDataPoint(&p, QStringLiteral("durPt"), QStringLiteral("durPt2"));
            renameDataPoint(&p, QStringLiteral("trigPt"), QStringLiteral("trigPt2"));
            renameDataPoint(&p, QStringLiteral("rstPt"), QStringLiteral("rstPt2"));
            renameAutomationWidget(p.logic, QStringLiteral("t1"), QStringLiteral("t1_renamed"));
            renameAutomationWidget(p.logic, QStringLiteral("plc"), QStringLiteral("plc2"));
            const auto renamedRule = p.logic.value(QStringLiteral("rules")).toArray().first().toObject();
            QCOMPARE(renamedRule.value(QStringLiteral("timerWidgetId")).toString(), QStringLiteral("t1_renamed"));
            QCOMPARE(renamedRule.value(QStringLiteral("actions")).toArray().at(1).toObject()
                         .value(QStringLiteral("commandSpec")).toObject()
                         .value(QStringLiteral("commandTargetId")).toString(),
                     QStringLiteral("plc2"));
            bool sawRenamedPoints = false;
            visitWidgets(p.widgets, [&](const QJsonObject &w) {
                if (w.value(QStringLiteral("id")).toString() == QStringLiteral("t1")) {
                    const auto props = w.value(QStringLiteral("properties")).toObject();
                    sawRenamedPoints =
                        props.value(QStringLiteral("durationPoint")).toString() == QStringLiteral("durPt2") &&
                        props.value(QStringLiteral("triggerPoint")).toString() == QStringLiteral("trigPt2") &&
                        props.value(QStringLiteral("resetPoint")).toString() == QStringLiteral("rstPt2");
                }
                return true;
            });
            QVERIFY(sawRenamedPoints);
        }

        // 6. ExternalRemaining missing binding diagnostic + self clock loop rejection
        {
            Project extProj;
            extProj.logic.insert(QStringLiteral("points"), QJsonArray{
                QJsonObject{{QStringLiteral("name"), QStringLiteral("remPt")}, {QStringLiteral("initialValue"), 30}}});
            extProj.widgets = QJsonArray{QJsonObject{
                {QStringLiteral("id"), QStringLiteral("t_ext")},
                {QStringLiteral("type"), QStringLiteral("Timer")},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("timerMode"), TimerMode::ExternalRemaining}}}}};
            const auto missingIssues = collectProjectIssues(extProj);
            bool sawTimerBindingIssue = false;
            for (const auto &iss : missingIssues) {
                if (iss.code == QLatin1String("widget.timerBinding"))
                    sawTimerBindingIssue = true;
            }
            QVERIFY(sawTimerBindingIssue);

            // Now bind to remPt and add rule writing back to remPt -> rejected
            auto extWidget = extProj.widgets.at(0).toObject();
            extWidget.insert(QStringLiteral("binding"), QJsonObject{
                {QStringLiteral("parseMode"), ParseMode::DataPoint},
                {QStringLiteral("key"), QStringLiteral("remPt")}});
            extProj.widgets[0] = extWidget;
            auto extRule = automationRule(AutomationTrigger::TimerExpired);
            extRule.insert(QStringLiteral("timerWidgetId"), QStringLiteral("t_ext"));
            extRule.insert(QStringLiteral("actions"), QJsonArray{automationAction("setParameter", "remPt", "60")});
            extProj.logic.insert(QStringLiteral("rules"), QJsonArray{extRule});
            QString err;
            QVERIFY(!Project::validate(extProj.toJson(), &err));
        }
    }
};

QTEST_APPLESS_MAIN(TestProject)
#include "tst_project.moc"
