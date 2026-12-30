#include "core/project_logic.h"
#include "core/binding.h"
#include "core/chart_limits.h"
#include "core/command_encoder.h"
#include "core/expression.h"
#include "core/frame_templates.h"
#include "core/i18n.h"
#include "core/project.h"
#include "core/project_diagnostics.h"
#include "core/test_sequence.h"
#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QSet>
#include <algorithm>
#include <cmath>

namespace fhmi {
namespace {
QString tr(const char *s) { return QCoreApplication::translate("fhmi", s); }
bool hasOption(const QList<AutomationOption> &options, const QString &key)
{
    return std::any_of(options.cbegin(), options.cend(), [&](const auto &option) { return option.key == key; });
}

bool targetsPoint(const QJsonObject &action)
{
    const auto kind = action.value(QStringLiteral("kind")).toString();
    return kind == AutomationActionKind::SetParameter || kind == AutomationActionKind::WritePoint;
}

void renameRuleReferences(QJsonObject &logic, const QString &previous, const QString &current, bool point)
{
    if (!logic.contains(QStringLiteral("rules")))
        return;
    const auto renameExpression = [&](QJsonObject &object, const QString &key) {
        if (object.contains(key))
            object.insert(key, Expression::renameReference(object.value(key).toString(), previous, current));
    };
    auto rules = logic.value(QStringLiteral("rules")).toArray();
    for (auto entry : rules) {
        auto rule = entry.toObject();
        if (point) {
            renameExpression(rule, QStringLiteral("condition"));
        } else {
            if (rule.value(QStringLiteral("tabWidgetId")).toString() == previous)
                rule.insert(QStringLiteral("tabWidgetId"), current);
            if (rule.value(QStringLiteral("timerWidgetId")).toString() == previous)
                rule.insert(QStringLiteral("timerWidgetId"), current);
        }
        auto actions = rule.value(QStringLiteral("actions")).toArray();
        for (auto row : actions) {
            auto action = row.toObject();
            if (point)
                renameExpression(action, QStringLiteral("expression"));
            const QString kind = action.value(QStringLiteral("kind")).toString();
            const bool renameTarget = point ? targetsPoint(action)
                                            : kind == AutomationActionKind::TriggerButton;
            if (renameTarget && action.value(QStringLiteral("target")).toString() == previous)
                action.insert(QStringLiteral("target"), current);
            if (!point && kind == AutomationActionKind::SendCommand &&
                action.value(QStringLiteral("commandSpec")).isObject()) {
                auto spec = action.value(QStringLiteral("commandSpec")).toObject();
                if (spec.value(QStringLiteral("commandTargetId")).toString() == previous) {
                    spec.insert(QStringLiteral("commandTargetId"), current);
                    action.insert(QStringLiteral("commandSpec"), spec);
                }
            }
            row = action;
        }
        rule.insert(QStringLiteral("actions"), actions);
        entry = rule;
    }
    logic.insert(QStringLiteral("rules"), rules);
}
constexpr QLatin1String LegacyPointPrefix("@data:");
constexpr QLatin1String PointPrefix("@point:");
constexpr QLatin1String WidgetPrefix("@widget:");

QJsonObject pointsByName(const QJsonObject &logic)
{
    QJsonObject points;
    for (const auto &p : logic.value(QStringLiteral("points")).toArray())
        points.insert(p.toObject().value(QStringLiteral("name")).toString(), p);
    return points;
}

QString expressionProblem(const QString &expression, const QSet<QString> &names)
{
    bool valid = false, usesValue = false;
    const auto refs = Expression::references(expression, &valid, &usesValue);
    if (usesValue)
        return tr("工程表达式请用 T[\"名称\"] 引用数据点；value 仅用于单点绑定转换");
    if (!valid)
        return tr("表达式语法无效：%1").arg(expression);
    for (const auto &name : refs)
        if (!names.contains(name))
            return tr("表达式引用的数据点不存在：%1").arg(name);
    return {};
}

void renamePollParameters(QJsonObject &fields, const QString &previous, const QString &current,
                          const QString &prefix = {})
{
    for (const auto &field : {ModbusPoll::EnableParameter, ModbusPoll::PeriodParameter}) {
        const auto key = prefix + field;
        if (fields.value(key).toString() == previous)
            fields.insert(key, current);
    }
}

QJsonArray renameWidgetReferences(QJsonArray widgets, const QString &previous, const QString &current,
                                 bool ambiguousLegacyInput)
{
    const auto renamesInput = [&](const QString &id) {
        return pointNameForInput(id) == previous && !(ambiguousLegacyInput && isLegacyPointInput(id));
    };
    for (qsizetype i = 0; i < widgets.size(); ++i) {
        auto widget = widgets[i].toObject();
        auto binding = widget.value(QStringLiteral("binding")).toObject();
        renamePollParameters(binding, previous, current);
        if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::DataPoint &&
            binding.value(QStringLiteral("key")).toString() == previous) {
            binding.insert(QStringLiteral("key"), current);
        }
        if (binding != widget.value(QStringLiteral("binding")).toObject())
            widget.insert(QStringLiteral("binding"), binding);
        auto props = widget.value(QStringLiteral("properties")).toObject();
        const QString type = widget.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("RealtimeChart") || isTimingChart(type)) {
            const int limit = isTimingChart(type) ? MaxTimingChannels : MaxRealtimeCurves;
            for (int curve = 0; curve < limit; ++curve) {
                const QString prefix = QStringLiteral("_curve_%1_").arg(curve);
                if (props.value(prefix + QStringLiteral("parseMode")).toString() == ParseMode::DataPoint &&
                    props.value(prefix + QStringLiteral("key")).toString() == previous)
                    props.insert(prefix + QStringLiteral("key"), current);
                renamePollParameters(props, previous, current, prefix);
            }
        }
        if ((type == u"LineEdit" || type == u"ToggleSwitch") &&
            props.value(QStringLiteral("parameterName")).toString() == previous)
            props.insert(QStringLiteral("parameterName"), current);
        if (type == QLatin1String("PushButton"))
            CommandEncoder::mapInputIds(props, [&](const QString &id) { return renamesInput(id) ? pointInputId(current) : id; });
        for (const auto &key : {S7WritePoint, OpcUaWritePoint, McWritePoint, ScpiWritePoint, PluginWritePoint,
                                AdsWritePoint, ModbusWritePoint})
            if (props.value(key).toString() == previous)
                props.insert(key, current);
        if (type == QLatin1String("DcPowerSupply")) {
            for (const auto *field : {"voltagePoint", "currentPoint", "modePoint"})
                if (props.value(QLatin1String(field)).toString() == previous)
                    props.insert(QLatin1String(field), current);
        } else if (type == QLatin1String("BmsCellMatrix") && props.contains(QStringLiteral("cellPoints"))) {
            auto cells = props.value(QStringLiteral("cellPoints")).toArray();
            bool changed = false;
            for (qsizetype index = 0; index < cells.size(); ++index) {
                if (cells.at(index).toString() == previous) {
                    cells[index] = current;
                    changed = true;
                }
            }
            if (changed)
                props.insert(QStringLiteral("cellPoints"), cells);
        } else if (type == QLatin1String("VisionView")) {
            for (const auto *field : {"resultPoint", "snPoint", "scorePoint",
                                      "roiXPoint", "roiYPoint", "roiWPoint", "roiHPoint"}) {
                if (props.value(QLatin1String(field)).toString().trimmed() == previous) {
                    props.insert(QLatin1String(field), current);
                }
            }
        } else if (type == QLatin1String("Timer")) {
            for (const auto *field : {"durationPoint", "triggerPoint", "resetPoint"}) {
                if (props.value(QLatin1String(field)).toString().trimmed() == previous) {
                    props.insert(QLatin1String(field), current);
                }
            }
        }
        if (type == QLatin1String("DataTable") &&
            props.value(QStringLiteral("recordSource")).toString() == QLatin1String("points")) {
            if (props.value(QStringLiteral("recordTriggerPoint")).toString() == previous)
                props.insert(QStringLiteral("recordTriggerPoint"), current);
            auto columns = props.value(QStringLiteral("recordColumns")).toArray();
            for (qsizetype index = 0; index < columns.size(); ++index) {
                auto column = columns.at(index).toObject();
                if (column.value(QStringLiteral("field")).toString() == previous) {
                    column.insert(QStringLiteral("field"), current);
                    columns[index] = column;
                }
            }
            if (props.contains(QStringLiteral("recordColumns")))
                props.insert(QStringLiteral("recordColumns"), columns);
        }
        if (props != widget.value(QStringLiteral("properties")).toObject())
            widget.insert(QStringLiteral("properties"), props);
        if (widget.contains(QStringLiteral("children")))
            widget.insert(QStringLiteral("children"),
                          renameWidgetReferences(widget.value(QStringLiteral("children")).toArray(), previous, current,
                                                 ambiguousLegacyInput));
        widgets[i] = widget;
    }
    return widgets;
}
} // namespace

const QList<AutomationOption> &AutomationTrigger::options()
{
    static const QList<AutomationOption> options{
        {Startup, QT_TR_NOOP("工程启动")}, {Shutdown, QT_TR_NOOP("工程停止")},
        {PageEnter, QT_TR_NOOP("进入页签")}, {PageLeave, QT_TR_NOOP("离开页签")},
        {ConditionRising, QT_TR_NOOP("条件成立")}, {ConditionFalling, QT_TR_NOOP("条件恢复")},
        {Periodic, QT_TR_NOOP("定时循环")}, {TimerExpired, QT_TR_NOOP("定时器到期")}};
    return options;
}

bool AutomationTrigger::isPage(const QString &trigger) { return trigger == PageEnter || trigger == PageLeave; }
bool AutomationTrigger::isEdge(const QString &trigger) { return trigger == ConditionRising || trigger == ConditionFalling; }

const QList<AutomationOption> &AutomationActionKind::options()
{
    static const QList<AutomationOption> options{{SetParameter, QT_TR_NOOP("设置工程参数")},
        {WritePoint, QT_TR_NOOP("写入设备数据点")}, {TriggerButton, QT_TR_NOOP("触发按钮指令")},
        {SendCommand, QT_TR_NOOP("发送设备指令")}};
    return options;
}

namespace {

bool isStrictIntValue(const QJsonValue &value)
{
    if (!value.isDouble())
        return false;
    const double d = value.toDouble();
    return std::isfinite(d) && d == std::floor(d);
}

QString automationCommandSpecProblemImpl(const QJsonObject &commandSpec, const QJsonObject &frameTemplates,
                                         bool checkFrameTemplates, CommandResult *encodedOut = nullptr)
{
    if (commandSpec.isEmpty())
        return tr("请配置要发送的设备指令");
    const auto modeVal = commandSpec.value(QStringLiteral("commandMode"));
    const QString modeText = modeVal.isString() ? modeVal.toString() : QString();
    const auto mode = CommandEncoder::commandMode(modeText);
    if (!modeVal.isString() || modeText.isEmpty() || mode == CommandEncoder::Mode::Unknown)
        return tr("请选择有效的发送模式");
    for (const char *textKey : {"commandTargetId", "commandEndpoint", "sendFrameTemplateId"}) {
        const auto v = commandSpec.value(QLatin1String(textKey));
        if (!v.isUndefined() && !v.isString())
            return tr("设备指令字段 %1 必须是文本").arg(QLatin1String(textKey));
    }
    if (commandSpec.value(CommandEncoder::SendInterval).toInt(0) > 0 ||
        CommandEncoder::periodicSendInterval(commandSpec) > 0)
        return tr("联动发送指令不支持周期循环发送");
    if (CommandEncoder::usesMomentaryRelease(commandSpec) ||
        !commandSpec.value(QStringLiteral("releaseCommand")).toString().trimmed().isEmpty())
        return tr("联动发送指令不支持按住点动模式");
    if (!CommandEncoder::commandInputIds(commandSpec).isEmpty())
        return tr("联动发送指令不支持绑定界面输入框或动态输入列表");
    for (const char *singleInputKey : {"mbInputId", "s7InputId", "opcuaInputId", "mcInputId",
                                       "scpiInputId", "pluginInputId", "adsInputId"}) {
        if (!commandSpec.value(QLatin1String(singleInputKey)).toString().trimmed().isEmpty())
            return tr("联动发送指令不支持绑定界面输入框或动态输入列表");
    }
    for (const char *listKey : {"commandInputs", "mbWriteInputs"}) {
        const auto v = commandSpec.value(QLatin1String(listKey));
        if (!v.isUndefined() && (!v.isArray() || !v.toArray().isEmpty()))
            return tr("联动发送指令不支持绑定界面输入框或动态输入列表");
    }
    const auto seqVal = commandSpec.value(FrameTemplates::SendSequence);
    if (CommandEncoder::usesFrameSequence(commandSpec) ||
        (!seqVal.isUndefined() && (!seqVal.isArray() || !seqVal.toArray().isEmpty())))
        return tr("联动发送指令不支持多模板混发序列");
    if (commandSpec.value(QStringLiteral("waitForReply")).toBool())
        return tr("联动发送指令不支持等待设备回复");
    if (commandSpec.value(QStringLiteral("canCycle")).toInt(0) > 0)
        return tr("联动发送指令不支持 CAN 周期重发");

    const QString tplId = commandSpec.value(FrameTemplates::SendId).toString();
    if (!tplId.isEmpty() && (checkFrameTemplates || !frameTemplates.isEmpty())) {
        const auto entry = FrameTemplates::find(frameTemplates, tplId);
        if (!entry)
            return tr("引用的帧格式模板不存在：%1").arg(tplId);
        const QString expectedParser = FrameTemplates::sendParser(modeText);
        if (expectedParser.isEmpty() || entry->format.type != expectedParser)
            return tr("帧格式模板 %1 与发送模式 %2 不兼容")
                .arg(entry->name.isEmpty() ? tplId : entry->name, translated(modeText));
    }

    const bool frameFields = CommandEncoder::usesFrameFields(commandSpec);
    switch (mode) {
    case CommandEncoder::Mode::Text:
    case CommandEncoder::Mode::Hex:
    case CommandEncoder::Mode::Json:
        if (frameFields) {
            if (tplId.isEmpty())
                return tr("请选择包含字段的 HEX 帧模板");
        } else if (commandSpec.value(QStringLiteral("command")).toString().trimmed().isEmpty()) {
            return tr("请填写要发送的指令内容");
        }
        if (mode == CommandEncoder::Mode::Hex) {
            if (const QString exprErr =
                    CommandEncoder::valueExpressionProblem(commandSpec.value(CommandEncoder::SendValueExpression));
                !exprErr.isEmpty())
                return exprErr;
        }
        break;
    case CommandEncoder::Mode::Modbus: {
        const auto fnVal = commandSpec.value(QStringLiteral("mbFunc"));
        if (!fnVal.isString() || !CommandEncoder::functionOptions().contains(fnVal.toString()))
            return tr("请选择有效的 Modbus 功能码");
        const auto slaveVal = commandSpec.value(QStringLiteral("mbSlave"));
        if (!slaveVal.isUndefined() && (!isStrictIntValue(slaveVal) || slaveVal.toDouble() < 1 || slaveVal.toDouble() > 247))
            return tr("Modbus 从站地址或寄存器地址超出范围");
        const auto addrVal = commandSpec.value(QStringLiteral("mbAddress"));
        if (addrVal.isUndefined() || !isStrictIntValue(addrVal) || addrVal.toDouble() < 0 || addrVal.toDouble() > 65535)
            return tr("Modbus 从站地址或寄存器地址超出范围");
        const auto bitVal = commandSpec.value(QStringLiteral("mbBit"));
        if (!bitVal.isUndefined() &&
            (!isStrictIntValue(bitVal) || bitVal.toDouble() < CommandEncoder::WholeRegister || bitVal.toDouble() > 15))
            return tr("Modbus 位号必须是 -1–15 的整数");
        const auto bitActionVal = commandSpec.value(QStringLiteral("mbBitAction"));
        if (!bitActionVal.isUndefined() &&
            (!bitActionVal.isString() || !CommandEncoder::bitActions().contains(bitActionVal.toString())))
            return tr("Modbus 位操作选项无效");
        const auto dataTypeVal = commandSpec.value(QStringLiteral("mbDataType"));
        if (!dataTypeVal.isUndefined() &&
            (!dataTypeVal.isString() || !CommandEncoder::dataTypes().contains(dataTypeVal.toString())))
            return tr("未知的 Modbus 数据类型: %1").arg(dataTypeVal.toString());
        const auto regOrderVal = commandSpec.value(QStringLiteral("mbRegOrder"));
        if (!regOrderVal.isUndefined() &&
            (!regOrderVal.isString() || !CommandEncoder::registerOrders().contains(regOrderVal.toString())))
            return tr("未知的 Modbus 寄存器序: %1").arg(regOrderVal.toString());
        break;
    }
    case CommandEncoder::Mode::Can:
        if (commandSpec.value(QStringLiteral("canId")).toString().trimmed().isEmpty())
            return tr("CAN 模式请填写报文名或 CAN ID");
        if (frameFields) {
            if (tplId.isEmpty())
                return tr("请选择包含字段的 HEX 帧模板");
        } else if (commandSpec.value(QStringLiteral("command")).toString().trimmed().isEmpty()) {
            return tr("请填写要发送的指令内容");
        }
        break;
    case CommandEncoder::Mode::S7:
        if (!commandSpec.value(QStringLiteral("s7Command")).isObject() ||
            commandSpec.value(QStringLiteral("s7Command")).toObject().value(QStringLiteral("address")).toString().trimmed().isEmpty())
            return tr("请填写 S7 写入地址");
        break;
    case CommandEncoder::Mode::OpcUa:
        if (!commandSpec.value(QStringLiteral("opcuaCommand")).isObject() ||
            commandSpec.value(QStringLiteral("opcuaCommand")).toObject().value(QStringLiteral("nodeId")).toString().trimmed().isEmpty())
            return tr("请填写 OPC UA 节点 ID");
        break;
    case CommandEncoder::Mode::Mc:
        if (!commandSpec.value(QStringLiteral("mcCommand")).isObject() ||
            commandSpec.value(QStringLiteral("mcCommand")).toObject().value(QStringLiteral("address")).toString().trimmed().isEmpty())
            return tr("请填写三菱 MC 软元件地址");
        break;
    case CommandEncoder::Mode::Scpi: {
        const auto scpiObj = commandSpec.value(QStringLiteral("scpiCommand")).toObject();
        if (!commandSpec.value(QStringLiteral("scpiCommand")).isObject() ||
            (scpiObj.value(QStringLiteral("command")).toString().trimmed().isEmpty() &&
             scpiObj.value(QStringLiteral("writeTemplate")).toString().trimmed().isEmpty()))
            return tr("请填写 SCPI 写入命令");
        break;
    }
    case CommandEncoder::Mode::Plugin:
        if (!commandSpec.value(QStringLiteral("pluginCommand")).isObject() ||
            commandSpec.value(QStringLiteral("pluginCommand")).toObject().value(QStringLiteral("address")).toString().trimmed().isEmpty())
            return tr("请填写协议插件写入地址");
        break;
    case CommandEncoder::Mode::Ads:
        if (!commandSpec.value(QStringLiteral("adsCommand")).isObject() ||
            commandSpec.value(QStringLiteral("adsCommand")).toObject().value(QStringLiteral("address")).toString().trimmed().isEmpty())
            return tr("请填写倍福 ADS 写入地址");
        break;
    case CommandEncoder::Mode::Unknown:
        return tr("请选择有效的发送模式");
    }

    if (frameFields && !checkFrameTemplates && frameTemplates.isEmpty())
        return {};

    QJsonObject normalizedSpec = commandSpec;
    const QString ending = normalizedSpec.value(QStringLiteral("commandNewline")).toString();
    if (ending == u"\n" || ending == u"\r" || ending == u"\r\n") {
        normalizedSpec.insert(QStringLiteral("commandNewline"),
                              QString(ending).replace(u'\r', QStringLiteral("\\r")).replace(u'\n', QStringLiteral("\\n")));
    }
    CommandResult encoded = CommandEncoder::buttonFromProperties(normalizedSpec, {}, nullptr, frameTemplates);
    if (!encoded.command)
        return encoded.error.isEmpty() ? tr("请填写要发送的指令内容") : encoded.error;
    if (encoded.command->kind == EncodedCommand::Kind::Can)
        encoded.command->can.cycleMs = 0;
    if (encodedOut)
        *encodedOut = std::move(encoded);
    return {};
}

} // namespace

QString automationCommandSpecProblem(const QJsonObject &commandSpec, const QJsonObject &frameTemplates)
{
    return automationCommandSpecProblemImpl(commandSpec, frameTemplates, !frameTemplates.isEmpty(), nullptr);
}

CommandResult encodeAutomationCommandSpec(const QJsonObject &commandSpec, const QJsonObject &frameTemplates)
{
    CommandResult result;
    const QString problem = automationCommandSpecProblemImpl(commandSpec, frameTemplates, true, &result);
    if (!problem.isEmpty())
        return CommandResult::failure(problem);
    if (!result.command)
        return CommandResult::failure(tr("请填写要发送的指令内容"));
    return result;
}

QString automationCommandSpecRouteProblem(const QJsonObject &commandSpec, const QJsonArray &widgets,
                                          const QString &projectParser, const QJsonObject &frameTemplates)
{
    if (const QString problem = automationCommandSpecProblemImpl(commandSpec, frameTemplates, true, nullptr);
        !problem.isEmpty())
        return problem;
    const QString targetId = commandSpec.value(QStringLiteral("commandTargetId")).toString();
    const QString endpoint = commandSpec.value(QStringLiteral("commandEndpoint")).toString();
    const DataRoute requested{targetId, endpoint};
    if (!requested.connectionId.isEmpty() && !requested.isBroadcast()) {
        bool exists = false;
        visitWidgets(widgets, [&](const QJsonObject &widget) {
            if (widget.value(QStringLiteral("id")).toString() == requested.connectionId) {
                exists = true;
                return false;
            }
            return true;
        });
        if (!exists)
            return tr("连接引用不存在：%1").arg(requested.connectionId);
    }
    const RouteFilter filter = CommandEncoder::sendRouteFilter(commandSpec, u"PushButton");
    QString problem;
    const auto resolved = resolveProjectRoute(widgets, projectParser, filter, requested, RoutePurpose::Send, &problem,
                                              ModbusParserChoice::OnConnect);
    if (!resolved)
        return problem;
    if (filter.transport == RouteTransport::Can && resolved->connectionId.isEmpty())
        return tr("请选择目标连接");
    return {};
}

void renameAutomationWidget(QJsonObject &logic, const QString &previous, const QString &current)
{
    renameRuleReferences(logic, previous, current, false);
    renameTestSequenceWidget(logic, previous, current);
}

void replaceDataPointReferences(Project *project, const QString &previous, const QString &current)
{
    if (previous == current)
        return;
    renameRuleReferences(project->logic, previous, current, true);
    renameTestSequencePoint(project->logic, previous, current);
    auto points = project->logic.value(QStringLiteral("points")).toArray();
    for (qsizetype i = 0; i < points.size(); ++i) {
        auto point = points[i].toObject();
        if (point.contains(QStringLiteral("expression")))
            point.insert(QStringLiteral("expression"),
                         Expression::renameReference(point.value(QStringLiteral("expression")).toString(), previous, current));
        auto binding = point.value(QStringLiteral("binding")).toObject();
        renamePollParameters(binding, previous, current);
        if (binding != point.value(QStringLiteral("binding")).toObject())
            point.insert(QStringLiteral("binding"), binding);
        points[i] = point;
    }
    project->logic.insert(QStringLiteral("points"), points);
    auto alarms = project->logic.value(QStringLiteral("alarms")).toArray();
    for (qsizetype i = 0; i < alarms.size(); ++i) {
        auto alarm = alarms[i].toObject();
        alarm.insert(QStringLiteral("condition"),
                     Expression::renameReference(alarm.value(QStringLiteral("condition")).toString(), previous, current));
        if (alarm.contains(QStringLiteral("clearCondition")))
            alarm.insert(QStringLiteral("clearCondition"),
                         Expression::renameReference(alarm.value(QStringLiteral("clearCondition")).toString(), previous, current));
        alarms[i] = alarm;
    }
    if (project->logic.contains(QStringLiteral("alarms")))
        project->logic.insert(QStringLiteral("alarms"), alarms);
    const QString legacyInput = LegacyPointPrefix + previous;
    const bool ambiguousLegacyInput = !visitWidgets(project->widgets, [&](const QJsonObject &widget) {
        return widget.value(QStringLiteral("type")).toString() != QLatin1String("LineEdit") ||
               widget.value(QStringLiteral("id")).toString() != legacyInput;
    });
    project->widgets = renameWidgetReferences(project->widgets, previous, current, ambiguousLegacyInput);
}
void renameDataPoint(Project *project, const QString &previous, const QString &current)
{
    if (previous == current)
        return;
    replaceDataPointReferences(project, previous, current);
    auto points = project->logic.value("points").toArray();
    for (auto entry : points) {
        auto point = entry.toObject();
        if (point.value("name").toString() == previous) {
            point.insert("name", current);
            entry = point;
            break;
        }
    }
    project->logic.insert("points", points);
}

QStringList dataPointOrder(const QJsonObject &logic)
{
    const auto points = pointsByName(logic);
    QStringList result;
    QSet<QString> visiting;
    std::function<bool(const QString &)> visit = [&](const QString &name) {
        if (result.contains(name))
            return true;
        if (visiting.contains(name) || !points.contains(name))
            return false;
        visiting.insert(name);
        for (const auto &dependency :
             Expression::references(points[name].toObject().value(QStringLiteral("expression")).toString()))
            if (!visit(dependency))
                return false;
        visiting.remove(name);
        result.append(name);
        return true;
    };
    for (const auto &name : points.keys())
        if (!visit(name))
            return {};
    return result;
}

QStringList dataPointNames(const QJsonObject &logic, bool parametersOnly)
{
    QStringList names;
    for (const auto &entry : logic.value(QStringLiteral("points")).toArray()) {
        const auto point = entry.toObject();
        if (!parametersOnly || isProjectParameter(point))
            names.append(point.value(QStringLiteral("name")).toString());
    }
    return names;
}

QJsonObject findDataPoint(const QJsonObject &logic, const QString &name)
{
    for (const auto &entry : logic.value(QStringLiteral("points")).toArray()) {
        const auto point = entry.toObject();
        if (point.value(QStringLiteral("name")).toString() == name)
            return point;
    }
    return {};
}

int dataPointDecimals(const QJsonObject &point)
{
    if (isProjectParameter(point) && !point.value(QStringLiteral("initialValue")).isDouble())
        return -1;
    const int decimals = point.value(QStringLiteral("decimals")).toInt(-1);
    return decimals >= 0 && decimals <= 6 ? decimals : -1;
}

QString dataPointGroup(const QJsonObject &point)
{
    return point.value(QStringLiteral("group")).toString().trimmed();
}

QStringList dataPointGroups(const QJsonObject &logic)
{
    QStringList groups;
    QSet<QString> seen;
    for (const auto &value : logic.value("dataPointGroups").toArray()) {
        const auto group = value.toString().trimmed();
        if (!group.isEmpty() && !seen.contains(group)) {
            groups.append(group);
            seen.insert(group);
        }
    }
    for (const auto &entry : logic.value(QStringLiteral("points")).toArray()) {
        const auto group = dataPointGroup(entry.toObject());
        if (!group.isEmpty() && !seen.contains(group)) {
            groups.append(group);
            seen.insert(group);
        }
    }
    return groups;
}

void addDataPointGroup(Project &p, const QString &group)
{
    const auto name = group.trimmed();
    if (name.isEmpty())
        return;
    auto groups = p.logic.value("dataPointGroups").toArray();
    if (!groups.contains(name)) {
        groups.append(name);
        p.logic.insert("dataPointGroups", groups);
    }
}

void renameDataPointGroup(Project *project, const QString &previous, const QString &current)
{
    if (!project)
        return;
    const auto from = previous.trimmed();
    const auto to = current.trimmed();
    if (project->logic.contains("dataPointGroups")) {
        auto groups = project->logic.value("dataPointGroups").toArray().toVariantList();
        const auto index = groups.indexOf(from);
        if (index >= 0) {
            groups.removeAt(index);
            if (!to.isEmpty() && !groups.contains(to))
                groups.insert(index, to);
            project->logic.insert("dataPointGroups", groups.isEmpty() ? QJsonValue(QJsonValue::Undefined)
                                                                     : QJsonValue(QJsonArray::fromVariantList(groups)));
        }
    }
    if (!project->logic.contains("points"))
        return;
    auto points = project->logic.value(QStringLiteral("points")).toArray();
    for (auto entry : points) {
        auto point = entry.toObject();
        const auto group = point.value(QStringLiteral("group"));
        if (!entry.isObject() || (!group.isUndefined() && !group.isString()) || dataPointGroup(point) != from)
            continue;
        if (to.isEmpty())
            point.remove(QStringLiteral("group"));
        else
            point.insert(QStringLiteral("group"), to);
        entry = point;
    }
    project->logic.insert(QStringLiteral("points"), points);
}

QString writePointKey(QStringView mode)
{
    if (mode == QLatin1String("S7"))
        return S7WritePoint;
    if (mode == ParseMode::OpcUa)
        return OpcUaWritePoint;
    if (mode == ParseMode::Mc)
        return McWritePoint;
    if (mode == ParseMode::Scpi)
        return ScpiWritePoint;
    if (mode == ParseMode::Plugin)
        return PluginWritePoint;
    if (mode == ParseMode::Ads)
        return AdsWritePoint;
    if (mode == QLatin1String("Modbus"))
        return ModbusWritePoint;
    return {};
}

static QString modbusPointWriteFunction(const BindingEntry &binding)
{
    const auto area = ModbusArea::prefix(binding.mbArea);
    if (area == u"co")
        return CommandEncoder::functionOptions({5}).first();
    if (area != u"hr")
        return {};
    const bool multiple = binding.mbBit < 0 && (binding.mbWriteFunc == 16 || CommandEncoder::registerCount(binding.mbDataType) > 1);
    return CommandEncoder::functionOptions({multiple ? 16 : 6}).first();
}

QJsonObject automationWriteProperties(const QJsonObject &point)
{
    if (!isDeviceDataPoint(point))
        return {};
    const auto binding = BindingEntry::fromWidget({{QStringLiteral("type"), QStringLiteral("NumericDisplay")},
                                                  {QStringLiteral("binding"), point.value(QStringLiteral("binding"))}});
    if (!binding)
        return {};
    const auto name = point.value(QStringLiteral("name"));
    if (binding->s7 && binding->s7->address.area != S7::MemoryArea::Input)
        return {{QStringLiteral("commandMode"), ParseMode::S7}, {S7WritePoint, name}};
    if (binding->opcua && binding->opcua->isWritable())
        return {{QStringLiteral("commandMode"), ParseMode::OpcUa}, {OpcUaWritePoint, name}};
    if (binding->mc && binding->mc->isWritable())
        return {{QStringLiteral("commandMode"), ParseMode::Mc}, {McWritePoint, name}};
    if (binding->scpi && binding->scpi->isWritable())
        return {{QStringLiteral("commandMode"), ParseMode::Scpi}, {ScpiWritePoint, name}};
    if (binding->plugin && binding->plugin->isWritable())
        return {{QStringLiteral("commandMode"), ParseMode::Plugin}, {PluginWritePoint, name}};
    if (binding->ads && binding->ads->isWritable())
        return {{QStringLiteral("commandMode"), ParseMode::Ads}, {AdsWritePoint, name}};
    if (binding->parseMode != ParseMode::Modbus || binding->mbAccess == u"R")
        return {};
    const auto function = modbusPointWriteFunction(*binding);
    if (function.isEmpty())
        return {};
    return {{QStringLiteral("commandMode"), ParseMode::Modbus}, {ModbusWritePoint, name},
            {QStringLiteral("mbFunc"), function}};
}

std::optional<QJsonObject> resolvePointWritePoint(const QJsonObject &props, const QJsonObject &point,
    const QJsonArray &widgets, const QString &projectParser, QString *error, QStringView widgetType,
    ModbusParserChoice parserChoice)
{
    const auto mode = props.value(QStringLiteral("commandMode")).toString();
    const auto key = writePointKey(mode);
    const auto name = key.isEmpty() ? QString() : props.value(key).toString();
    if (name.isEmpty())
        return props;
    const auto fail = [&](const QString &reason) -> std::optional<QJsonObject> {
        if (error)
            *error = tr("数据点 %1 · %2").arg(name, reason);
        return std::nullopt;
    };
    if (!isDeviceDataPoint(point))
        return fail(tr("请选择同一协议的可写设备数据点"));
    const auto binding = BindingEntry::fromWidget(
        {{QStringLiteral("type"), QStringLiteral("NumericDisplay")},
         {QStringLiteral("binding"), point.value(QStringLiteral("binding"))}});
    if (!binding || binding->parseMode != mode)
        return fail(tr("请选择同一协议的可写设备数据点"));
    if (mode == ParseMode::Modbus && binding->mbAccess == u"R")
        return fail(tr("该数据点为只读"));
    QString problem;
    const auto route = resolveProjectRoute(widgets, projectParser, bindingRouteTransport(mode), binding->route(),
                                           RoutePurpose::DataPoint, &problem, parserChoice);
    if (!route || route->connectionId.isEmpty())
        return fail(problem.isEmpty() ? tr("请选择来源连接") : problem);
    auto output = props;
    output.insert(QStringLiteral("commandTargetId"), route->connectionId);
    output.insert(QStringLiteral("commandEndpoint"), route->endpoint);
    if (mode == QLatin1String("S7")) {
        if (!binding->s7 || binding->s7->address.area == S7::MemoryArea::Input)
            return fail(tr("S7 输入区 I 只读，请选择 DB、M 或 Q 写入"));
        auto command = output.value(QStringLiteral("s7Command")).toObject();
        command.insert(QStringLiteral("address"), binding->s7->address.canonical);
        command.insert(QStringLiteral("dataType"), binding->s7->type.name);
        output.insert(QStringLiteral("s7Command"), command);
        return output;
    }
    if (mode == ParseMode::OpcUa) {
        if (!binding->opcua || !binding->opcua->isWritable())
            return fail(tr("该数据点为只读"));
        auto command = output.value(QStringLiteral("opcuaCommand")).toObject();
        command.insert(QStringLiteral("nodeId"), binding->opcua->nodeId.canonical);
        command.insert(QStringLiteral("dataType"), binding->opcua->dataType);
        command.insert(QStringLiteral("access"), binding->opcua->access);
        output.insert(QStringLiteral("opcuaCommand"), command);
        return output;
    }
    if (mode == ParseMode::Mc) {
        if (!binding->mc || !binding->mc->isWritable())
            return fail(tr("该数据点为只读"));
        auto command = output.value(QStringLiteral("mcCommand")).toObject();
        command.insert(QStringLiteral("address"), binding->mc->address.canonical);
        command.insert(QStringLiteral("dataType"), binding->mc->dataType);
        command.insert(QStringLiteral("wordOrder"), binding->mc->wordOrder);
        if (binding->mc->dataType == QLatin1String("string"))
            command.insert(QStringLiteral("stringLen"), binding->mc->stringLen);
        command.insert(QStringLiteral("access"), binding->mc->access);
        output.insert(QStringLiteral("mcCommand"), command);
        return output;
    }
    if (mode == ParseMode::Scpi) {
        if (!binding->scpi || !binding->scpi->isWritable())
            return fail(tr("该数据点为只读"));
        QString writeTempl = binding->scpi->writeTemplate.trimmed();
        if (writeTempl.isEmpty()) {
            if (binding->scpi->isReadable() || binding->scpi->command.contains(QLatin1Char('?')))
                return fail(tr("可读写 SCPI 点位缺少写入命令模板 (writeTemplate)"));
            writeTempl = binding->scpi->command.trimmed();
        }
        auto command = output.value(QStringLiteral("scpiCommand")).toObject();
        command.insert(QStringLiteral("command"), binding->scpi->command);
        command.insert(QStringLiteral("writeTemplate"), writeTempl);
        command.insert(QStringLiteral("dataType"), binding->scpi->dataType);
        command.insert(QStringLiteral("fieldIndex"), binding->scpi->fieldIndex);
        command.insert(QStringLiteral("blockElement"), binding->scpi->blockElement);
        command.insert(QStringLiteral("blockMetric"), binding->scpi->blockMetric);
        command.insert(QStringLiteral("scale"), binding->scpi->scale);
        command.insert(QStringLiteral("offset"), binding->scpi->offset);
        command.insert(QStringLiteral("access"), binding->scpi->access);
        output.insert(QStringLiteral("scpiCommand"), command);
        return output;
    }
    if (mode == ParseMode::Plugin) {
        if (!binding->plugin || !binding->plugin->isWritable())
            return fail(tr("该数据点为只读"));
        auto command = output.value(QStringLiteral("pluginCommand")).toObject();
        if (!binding->plugin->pluginId.isEmpty())
            command.insert(QStringLiteral("pluginId"), binding->plugin->pluginId);
        command.insert(QStringLiteral("address"), binding->plugin->address);
        command.insert(QStringLiteral("dataType"), binding->plugin->dataType);
        command.insert(QStringLiteral("access"), binding->plugin->access);
        output.insert(QStringLiteral("pluginCommand"), command);
        return output;
    }
    if (mode == ParseMode::Ads) {
        if (!binding->ads || !binding->ads->isWritable())
            return fail(tr("该数据点为只读"));
        auto command = output.value(QStringLiteral("adsCommand")).toObject();
        command.insert(QStringLiteral("address"), binding->ads->address.canonical);
        command.insert(QStringLiteral("dataType"), binding->ads->dataType);
        if (binding->ads->dataType == QLatin1String("string"))
            command.insert(QStringLiteral("stringLen"), binding->ads->stringLen);
        command.insert(QStringLiteral("scale"), binding->ads->scale);
        command.insert(QStringLiteral("offset"), binding->ads->offset);
        command.insert(QStringLiteral("access"), binding->ads->access);
        output.insert(QStringLiteral("adsCommand"), command);
        return output;
    }

    const auto area = ModbusArea::prefix(binding->mbArea);
    const bool isBit = (area == QLatin1String("hr") || area == QLatin1String("ir")) &&
                       binding->mbBit >= 0 && binding->mbBit <= 15;
    if (widgetType == u"ToggleSwitch") {
        if (area == QLatin1String("hr") && isBit) {
            output.insert(QStringLiteral("mbArea"), ModbusArea::HoldingRegisterBit);
            output.insert(QStringLiteral("mbBit"), binding->mbBit);
        } else {
            output.insert(QStringLiteral("mbArea"), binding->mbArea);
            output.remove(QStringLiteral("mbBit"));
        }
    }
    const bool inheritFunction = output.value("mbFunc").toString().isEmpty();
    if (inheritFunction)
        output.insert("mbFunc", modbusPointWriteFunction(*binding));
    const int function = CommandEncoder::sendRouteFilter(output, widgetType).modbus->function;
    if ((function == 5 && area != QLatin1String("co")) ||
        ((function == 6 || function == 16) && area != QLatin1String("hr")) ||
        (function != 5 && function != 6 && function != 16))
        return fail(tr("请选择与写入功能匹配的线圈或保持寄存器"));
    if (isBit && function != 6)
        return fail(tr("寄存器位数据点请使用 06 写单寄存器"));
    QJsonObject connection;
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        if (widget.value(QStringLiteral("id")).toString() != route->connectionId)
            return true;
        connection = widget.value(QStringLiteral("properties")).toObject();
        // A Modbus response topic identifies received data, not the publish destination.
        if (widget.value(QStringLiteral("type")).toString() == QLatin1String("MqttConfigCard"))
            output.remove(QStringLiteral("commandEndpoint"));
        return false;
    });
    if (binding->mbSlaveFilter < -1 || binding->mbSlaveFilter == 0 || binding->mbSlaveFilter > 247)
        return fail(tr("写入对象的从站地址须为 1–247，或跟随连接的默认从站"));
    const int slave = binding->mbSlaveFilter == -1
        ? std::clamp(connection.value(QStringLiteral("modbusSlave")).toInt(1), 1, 247) : binding->mbSlaveFilter;
    output.insert(QStringLiteral("mbSlave"), slave);
    output.insert(QStringLiteral("mbAddress"), binding->mbRegIndex);
    output.insert(QStringLiteral("mbDataType"), binding->mbDataType);
    output.insert(QStringLiteral("mbRegOrder"), binding->mbRegOrder);
    if (widgetType != u"ToggleSwitch")
        output.insert(QStringLiteral("mbBit"), isBit ? binding->mbBit : CommandEncoder::WholeRegister);
    if (function != 5 && !isBit && !CommandEncoder::modbusFunctionSpec(function).dataTypes.contains(binding->mbDataType))
        return fail(tr("数据点的类型需要使用写多个寄存器"));
    if (!isBit && function != 5) {
        output.insert("mbScale", binding->mbScale);
        output.insert("mbOffset", binding->mbOffset);
    }
    // A linked button can choose a single value source before its point supplies the function.
    // FC16 encodes input sources as typed rows, even for a single register.
    const auto rows = props.value(props.contains("commandInputs") ? "commandInputs" : "mbWriteInputs");
    if (inheritFunction && function == 16 && !props.value("mbInputId").toString().isEmpty() &&
        (rows.isUndefined() || (rows.isArray() && rows.toArray().isEmpty()))) {
        output.insert("commandInputs", QJsonArray{QJsonObject{{"inputId", props.value("mbInputId")},
                                                             {"dataType", binding->mbDataType}}});
    }
    const auto inputs = CommandEncoder::commandInputs(output);
    if (function == 16 && !inputs.isEmpty() && inputs.first().dataType != binding->mbDataType)
        return fail(tr("写入列表首项的数据类型应为 %1").arg(binding->mbDataType));
    return output;
}

std::optional<QJsonObject> resolvePointWrite(const QJsonObject &props, const QJsonObject &logic,
    const QJsonArray &widgets, const QString &projectParser, QString *error, QStringView widgetType,
    ModbusParserChoice parserChoice)
{
    const auto mode = props.value(QStringLiteral("commandMode")).toString();
    const auto key = writePointKey(mode);
    const auto name = key.isEmpty() ? QString() : props.value(key).toString();
    if (name.isEmpty())
        return props;
    return resolvePointWritePoint(props, findDataPoint(logic, name), widgets, projectParser, error, widgetType,
                                  parserChoice);
}

bool isProjectParameter(const QJsonObject &point) { return point.contains(QStringLiteral("initialValue")); }

QString localControlParameterProblem(const QJsonObject &point, const QString &name, bool period)
{
    if (name.isEmpty())
        return {};
    const auto initial = point.value(QStringLiteral("initialValue"));
    if (!period)
        return initial.isBool() ? QString() : tr("请选择布尔工程参数：%1").arg(name);
    if (!initial.isDouble())
        return tr("请选择数值工程参数：%1").arg(name);
    if (!ModbusPoll::parameterPeriod(initial.toVariant()))
        return tr("采集周期参数 %1 的初始值必须为 0–60000 毫秒的整数").arg(name);
    return {};
}

bool isDeviceDataPoint(const QJsonObject &point)
{
    return point.value(QStringLiteral("binding")).isObject() && !isProjectParameter(point) &&
           point.value(QStringLiteral("expression")).toString().trimmed().isEmpty();
}

QString dataPointCommandText(const QVariant &value)
{
    if (value.typeId() == QMetaType::Bool)
        return QString::number(value.toBool() ? 1 : 0);
    if (value.typeId() == QMetaType::LongLong)
        return QString::number(value.toLongLong());
    if (value.typeId() == QMetaType::ULongLong)
        return QString::number(value.toULongLong());
    if (value.typeId() == QMetaType::Double || value.typeId() == QMetaType::Float) {
        const double number = value.toDouble();
        constexpr double limit = 9223372036854775808.0; // 2^63, the exclusive upper bound for qint64
        if (number >= -limit && number < limit && std::trunc(number) == number)
            return QString::number(static_cast<qint64>(number));
    }
    return displayString(value);
}

QString pointInputId(const QString &name) { return PointPrefix + name; }

bool isLegacyPointInput(const QString &id) { return id.startsWith(LegacyPointPrefix); }

QString pointNameForInput(const QString &id)
{
    if (id.startsWith(PointPrefix))
        return id.mid(PointPrefix.size());
    return isLegacyPointInput(id) ? id.mid(LegacyPointPrefix.size()) : QString();
}

QString widgetInputId(const QString &id)
{
    if (id.startsWith(WidgetPrefix) || id.startsWith(PointPrefix) || isLegacyPointInput(id))
        return WidgetPrefix + id;
    return id;
}

QString widgetIdForInput(const QString &id)
{
    return id.startsWith(WidgetPrefix) ? id.mid(WidgetPrefix.size()) : id;
}

QString dataPointSourceProblem(const QJsonObject &binding, const QJsonArray &widgets, const QString &projectParser,
                              ModbusParserChoice parserChoice, DataRoute *resolved)
{
    const auto entry = BindingEntry::fromWidget(
        {{QStringLiteral("type"), QStringLiteral("NumericDisplay")}, {QStringLiteral("binding"), binding}});
    if (!entry || entry->parseMode == ParseMode::DataPoint)
        return tr("来源绑定不完整");
    QString problem;
    const auto route = resolveProjectRoute(widgets, projectParser, bindingRouteTransport(entry->parseMode), entry->route(),
                                           RoutePurpose::DataPoint, &problem, parserChoice);
    if (route && resolved)
        *resolved = *route;
    return problem;
}

QString dataPointSourceText(const QJsonObject &binding)
{
    const auto entry = BindingEntry::fromWidget(
        {{QStringLiteral("type"), QStringLiteral("NumericDisplay")}, {QStringLiteral("binding"), binding}});
    if (!entry)
        return tr("未配置");
    QStringList parts{entry->sourceCardId.isEmpty() ? tr("自动匹配唯一连接") : entry->sourceCardId};
    if (!entry->sourceEndpoint.isEmpty())
        parts.append(entry->sourceEndpoint);
    if (entry->parseMode == ParseMode::Modbus) {
        parts.append(QStringLiteral("Modbus"));
        const QString table = ModbusArea::prefix(entry->mbArea);
        const bool isReg = table == QLatin1String("hr") || table == QLatin1String("ir");
        const bool isBit = isReg && entry->mbBit >= 0 && entry->mbBit <= 15;
        parts.append(isBit ? QStringLiteral("%1 %2.%3").arg(translated(entry->mbArea)).arg(entry->mbRegIndex).arg(entry->mbBit)
                           : QStringLiteral("%1 %2").arg(translated(entry->mbArea)).arg(entry->mbRegIndex));
        if (isReg && !isBit)
            parts.append(entry->mbDataType);
        if (entry->mbSlaveFilter >= 0)
            parts.append(tr("从站 %1").arg(entry->mbSlaveFilter));
    } else if (entry->s7) {
        parts.append(QStringLiteral("S7"));
        parts.append(entry->s7->address.canonical);
        parts.append(entry->s7->type.name);
    } else if (entry->opcua) {
        parts.append(QStringLiteral("OPC UA"));
        parts.append(entry->opcua->nodeId.canonical);
        parts.append(entry->opcua->dataType);
    } else if (entry->mc) {
        parts.append(QStringLiteral("MC"));
        parts.append(entry->mc->address.canonical);
        parts.append(entry->mc->dataType);
    } else if (entry->scpi) {
        parts.append(QStringLiteral("SCPI"));
        parts.append(entry->scpi->command);
        parts.append(entry->scpi->dataType);
    } else if (entry->plugin) {
        parts.append(QStringLiteral("Plugin"));
        parts.append(entry->plugin->address);
        parts.append(entry->plugin->dataType);
    } else if (entry->ads) {
        parts.append(QStringLiteral("ADS"));
        parts.append(entry->ads->address.canonical);
        parts.append(entry->ads->dataType);
    } else if (entry->parseMode == ParseMode::HexBytes) {
        parts.append(tr("字节 %1").arg(entry->byteOffset));
        parts.append(entry->dataType);
    } else if (entry->parseMode == ParseMode::CanSignal) {
        parts.append(Can::idText(entry->canId));
        parts.append(tr("起始位 %1 · %2 位").arg(binding.value(QStringLiteral("canStartBit")).toInt())
                         .arg(entry->canSignal.length));
    } else {
        parts.append(entry->parseMode == ParseMode::JsonPath ? entry->jsonPath : entry->key);
    }
    return parts.join(QStringLiteral(" · "));
}

QStringList dataPointReferences(const Project &project, const QString &name)
{
    QStringList references;
    if (!name.isEmpty()) {
        for (const auto &reference : collectDataPointReferences(project, name))
            references.append(reference.summary);
        references.removeDuplicates(); // The original view lists one entry per rule or record table.
    }
    return references;
}

static QString ruleProblem(const QJsonObject &rule, const QHash<QString, QJsonObject> &points,
                           const QSet<QString> &names)
{
    const auto trigger = rule.value(QStringLiteral("trigger")).toString();
    const auto condition = rule.value(QStringLiteral("condition"));
    const auto tab = rule.value(QStringLiteral("tabWidgetId"));
    if (rule.value(QStringLiteral("name")).toString().trimmed().isEmpty())
        return tr("联动规则名称不能为空或重复");
    if (rule.contains(QStringLiteral("enabled")) && !rule.value(QStringLiteral("enabled")).isBool())
        return tr("启用状态必须为布尔值");
    if (!hasOption(AutomationTrigger::options(), trigger))
        return tr("请选择有效的触发时机");
    if (!condition.isUndefined() && !condition.isString())
        return tr("触发条件必须是表达式文本");
    if (condition.toString().trimmed().isEmpty()) {
        if (AutomationTrigger::isEdge(trigger))
            return tr("请填写触发条件");
    } else if (const auto problem = expressionProblem(condition.toString(), names); !problem.isEmpty())
        return problem;
    if (AutomationTrigger::isPage(trigger) || trigger == AutomationTrigger::Periodic) {
        if ((!tab.isUndefined() && !tab.isString()) || (AutomationTrigger::isPage(trigger) && tab.toString().trimmed().isEmpty()))
            return tr("请选择页签范围");
        if (!tab.toString().isEmpty() && rule.value(QStringLiteral("tabIndex")).toInt(-1) < 0)
            return tr("页签序号必须为非负整数");
    }
    if (trigger == AutomationTrigger::Periodic) {
        const auto interval = rule.value(QStringLiteral("intervalMs"));
        if (!interval.isUndefined() && (interval.toInt(-1) < 50 || interval.toInt(-1) > 86400000))
            return tr("执行周期必须为 50 到 86400000 毫秒的整数");
    }
    if (trigger == AutomationTrigger::TimerExpired) {
        const auto timerId = rule.value(QStringLiteral("timerWidgetId"));
        if (!timerId.isString() || timerId.toString().trimmed().isEmpty())
            return tr("请选择定时器控件");
    }
    const auto actions = rule.value(QStringLiteral("actions")).toArray();
    if (actions.isEmpty())
        return tr("请至少添加一个执行动作");
    for (qsizetype i = 0; i < actions.size(); ++i) {
        const auto action = actions.at(i).toObject();
        const auto kind = action.value(QStringLiteral("kind")).toString();
        const auto target = action.value(QStringLiteral("target")).toString();
        const auto point = points.value(target);
        QString problem;
        if (!hasOption(AutomationActionKind::options(), kind))
            problem = tr("请选择有效的动作类型");
        else if (kind == AutomationActionKind::SetParameter && !isProjectParameter(point))
            problem = tr("请选择已有的工程参数");
        else if (kind == AutomationActionKind::WritePoint && automationWriteProperties(point).isEmpty())
            problem = tr("请选择可写的 Modbus、S7 或 OPC UA 设备数据点");
        else if (kind == AutomationActionKind::TriggerButton && target.trimmed().isEmpty())
            problem = tr("请选择要触发的按钮");
        else if (kind == AutomationActionKind::SendCommand) {
            const auto spec = action.value(QStringLiteral("commandSpec"));
            if (!spec.isObject())
                problem = tr("请配置要发送的设备指令");
            else
                problem = automationCommandSpecProblem(spec.toObject());
        } else if (kind != AutomationActionKind::TriggerButton) {
            const auto expression = action.value(QStringLiteral("expression")).toString().trimmed();
            problem = expression.isEmpty() ? tr("请填写动作表达式") : expressionProblem(expression, names);
        }
        if (!problem.isEmpty())
            return tr("动作 %1 · %2").arg(i + 1).arg(problem);
    }
    return {};
}

QString automationRuleProblem(const QJsonObject &rule, const QHash<QString, QJsonObject> &points,
                              const QSet<QString> &names)
{
    return ruleProblem(rule, points, names);
}

QString automationRuleProblem(const QJsonObject &rule, const QJsonObject &logic)
{
    QHash<QString, QJsonObject> points;
    QSet<QString> names;
    const auto entries = logic.value(QStringLiteral("points")).toArray();
    points.reserve(entries.size());
    names.reserve(entries.size());
    for (const auto &entry : entries) {
        const auto point = entry.toObject();
        const auto name = point.value(QStringLiteral("name")).toString();
        points.insert(name, point);
        names.insert(name);
    }
    return ruleProblem(rule, points, names);
}

QString projectLogicProblem(const QJsonObject &logic)
{
    for (const char *key : {"points", "alarms"})
        if (logic.contains(QLatin1String(key)) && !logic.value(QLatin1String(key)).isArray())
            return tr("数据点和报警定义必须是列表");
    if (logic.contains(QStringLiteral("rules")) && !logic.value(QStringLiteral("rules")).isArray())
        return tr("联动规则必须是列表");
    QSet<QString> names;
    const auto points = logic.value(QStringLiteral("points")).toArray();
    for (const auto &p : points) {
        const auto point = p.toObject();
        const auto name = point.value(QStringLiteral("name")).toString().trimmed();
        if (name.isEmpty() || names.contains(name))
            return tr("数据点名称不能为空或重复");
        if (point.contains(QStringLiteral("group")) && !point.value(QStringLiteral("group")).isString())
            return tr("数据点 %1 的分类 group 必须是字符串").arg(name);
        names.insert(name);
        const auto timeout = point.value(QStringLiteral("staleAfterMs"));
        if (!timeout.isUndefined() && (!timeout.isDouble() || timeout.toDouble() != timeout.toInt() ||
                                      timeout.toInt() < 0 || timeout.toInt() > 86400000))
            return tr("数据点 %1 的有效时间无效").arg(name);
        if (isProjectParameter(point)) {
            const auto initial = point.value(QStringLiteral("initialValue"));
            if ((!initial.isString() && !initial.isBool() && !initial.isDouble()) ||
                point.contains(QStringLiteral("binding")) || point.contains(QStringLiteral("expression")))
                return tr("工程参数 %1 的初始值无效").arg(name);
            continue;
        }
        const QString expression = point.value(QStringLiteral("expression")).toString().trimmed();
        if (expression.isEmpty()) {
            const auto binding = point.value(QStringLiteral("binding")).toObject();
            if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::DataPoint ||
                !BindingEntry::fromWidget(
                    {{QStringLiteral("type"), QStringLiteral("NumericDisplay")}, {QStringLiteral("binding"), binding}}))
                return tr("数据点 %1 的来源绑定不完整").arg(name);
            bool valid = false;
            const QString conversion = binding.value(QStringLiteral("expression")).toString().trimmed();
            if (!conversion.isEmpty()) {
                const auto refs = Expression::references(conversion, &valid);
                if (!valid || !refs.isEmpty())
                    return tr("数据点 %1 的换算表达式无效").arg(name);
            }
        }
    }
    for (const auto &p : points) {
        const QString expression = p.toObject().value(QStringLiteral("expression")).toString().trimmed();
        if (!expression.isEmpty()) {
            const auto problem = expressionProblem(expression, names);
            if (!problem.isEmpty())
                return problem;
        }
    }
    if (dataPointOrder(logic).size() != points.size())
        return tr("数据点表达式存在循环引用");
    QSet<QString> ids;
    for (const auto &a : logic.value(QStringLiteral("alarms")).toArray()) {
        const auto alarm = a.toObject();
        const auto id = alarm.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty() || ids.contains(id))
            return tr("报警名称不能为空或重复");
        ids.insert(id);
        const int level = alarm.value(QStringLiteral("level")).toInt(2);
        if (level < 1 || level > 3)
            return tr("报警级别必须为 1、2 或 3，3 级最高");
        const auto problem = expressionProblem(alarm.value(QStringLiteral("condition")).toString(), names);
        if (!problem.isEmpty())
            return tr("报警 %1：%2").arg(id, problem);
        for (const char *delayKey : {"raiseDelayMs", "clearDelayMs"}) {
            const auto v = alarm.value(QLatin1String(delayKey));
            if (!v.isUndefined()) {
                const double d = v.toDouble();
                if (!v.isDouble() || !std::isfinite(d) || d != std::floor(d) || d < 0 || d > 3600000)
                    return tr("报警 %1：延时必须为 0 到 3600000 毫秒的整数").arg(id);
            }
        }
        const auto clearCondition = alarm.value(QStringLiteral("clearCondition"));
        if (!clearCondition.isUndefined()) {
            if (!clearCondition.isString())
                return tr("报警 %1：恢复条件必须是表达式文本").arg(id);
            const auto clearExpr = clearCondition.toString().trimmed();
            if (!clearExpr.isEmpty()) {
                const auto clearProblem = expressionProblem(clearExpr, names);
                if (!clearProblem.isEmpty())
                    return tr("报警 %1：%2").arg(id, clearProblem);
            }
        }
    }
    const auto rules = logic.value(QStringLiteral("rules")).toArray();
    if (!rules.isEmpty()) {
        QHash<QString, QJsonObject> byName;
        byName.reserve(points.size());
        for (const auto &entry : points) {
            const auto point = entry.toObject();
            byName.insert(point.value(QStringLiteral("name")).toString(), point);
        }
        QSet<QString> ruleNames;
        for (const auto &entry : rules) {
            const auto rule = entry.toObject();
            const auto name = rule.value(QStringLiteral("name")).toString().trimmed();
            if (name.isEmpty() || ruleNames.contains(name))
                return tr("联动规则名称不能为空或重复");
            ruleNames.insert(name);
            if (const auto problem = ruleProblem(rule, byName, names); !problem.isEmpty())
                return tr("联动规则 %1 · %2").arg(name, problem);
        }
    }
    if (const auto seqProblem = testSequencesProblem(logic); !seqProblem.isEmpty())
        return seqProblem;
    return {};
}
} // namespace fhmi
