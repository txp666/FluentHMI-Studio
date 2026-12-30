#include "core/project_diagnostics.h"

#include "core/ads_protocol.h"
#include "core/binding.h"
#include "core/can_channels.h"
#include "core/command_encoder.h"
#include "core/expression.h"
#include "core/frame_templates.h"
#include "core/industrial_catalog.h"
#include "core/mc_protocol.h"
#include "core/project.h"
#include "core/project_logic.h"
#include "core/runtime_policy.h"
#include "core/scpi.h"
#include "core/sidecar_plugin.h"
#include "core/tcp_targets.h"
#include "core/test_sequence.h"
#include "core/value_text.h"
#include "core/widget_meta.h"
#include "core/widget_pack.h"
#include "core/widget_rules.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>

#include <algorithm>
#include <cmath>

namespace fhmi {
namespace {
QString tr(const char *source) { return QCoreApplication::translate("fhmi", source); }
using Owner = ProjectOwnerKind;

QString routeTarget(const DataRoute &route)
{
    return route.endpoint.isEmpty() ? route.connectionId : route.endpoint;
}

// Each field is visited in document order. The references-only query skips route resolution
// and graph analysis, and uses the same slots as the corresponding diagnostic.
class Inspector
{
  public:
    Inspector(const Project &project, bool collectDiagnostics, bool collectReferences, const QString &filter = {})
        : project(project), collectDiagnostics(collectDiagnostics), collectReferences(collectReferences), filter(filter),
          parser(project.parserType()),
          accessControlEnabled(RuntimePolicy::fromJson(project.runtimePolicy).accessControl.enabled)
    {
        const auto definitions = project.logic.value("points").toArray();
        for (const auto &entry : definitions)
            points.insert(entry.toObject().value("name").toString(), entry.toObject());
        visitWidgets(project.widgets, [&](const QJsonObject &widget) {
            widgets.insert(widget.value("id").toString(), widget);
            return true;
        });
        for (const auto &entry : definitions)
            inspectPoint(entry.toObject());
        if (collectDiagnostics)
            reportCycles(definitions);
        for (const auto &entry : project.logic.value("alarms").toArray()) {
            const auto alarm = entry.toObject();
            owner = Owner::Alarm;
            key = alarm.value("id").toString();
            expression("condition", alarm.value("condition").toString(), tr("报警 %1").arg(key));
            if (!alarm.value("clearCondition").toString().trimmed().isEmpty())
                expression("clearCondition", alarm.value("clearCondition").toString(), tr("报警 %1").arg(key));
            for (const char *slot : {"raiseDelayMs", "clearDelayMs"}) {
                const auto v = alarm.value(QLatin1String(slot));
                if (!v.isUndefined()) {
                    const double d = v.toDouble();
                    if (!v.isDouble() || !std::isfinite(d) || d != std::floor(d) || d < 0 || d > 3600000)
                        issue("alarm.delay", QLatin1String(slot), {}, tr("报警延时必须为 0 到 3600000 毫秒的整数"));
                }
            }
            const int level = alarm.value("level").toInt(2);
            if (level < 1 || level > 3)
                issue("alarm.level", "level", {}, tr("报警级别必须为 1、2 或 3，3 级最高"));
        }
        for (const auto &entry : project.logic.value("rules").toArray())
            inspectRule(entry.toObject());
        for (const auto &entry : project.logic.value("testSequences").toArray())
            inspectTestSequence(entry.toObject());
        visitWidgets(project.widgets, [&](const QJsonObject &widget) {
            inspectWidget(widget);
            return true;
        });
    }

    QList<ProjectReference> references;
    QList<ProjectIssue> issues;

  private:
    bool activeDiagnose() const { return collectDiagnostics && !suppressDiagnostics; }

    void issue(const QString &code, const QString &slot, const QString &target, const QString &problem,
               bool includesOwner = false)
    {
        if (!activeDiagnose() || problem.isEmpty())
            return;
        const QStringList identity{QString::number(int(owner)), key, slot, target, code};
        if (!seen.contains(identity)) {
            seen.insert(identity);
            issues.append({code, owner, key, slot, target, includesOwner ? problem : tr("%1 · %2").arg(key, problem)});
        }
    }

    void reference(const QString &slot, const QString &target, const QString &summary, const QString &missingMessage = {})
    {
        if (target.isEmpty())
            return;
        if (collectReferences && (filter.isEmpty() || target == filter))
            references.append({owner, key, slot, target, summary});
        if (activeDiagnose() && !points.contains(target)) {
            issue("point.missing", slot, target, missingMessage.isEmpty()
                ? tr("%1 引用的数据点不存在：%2").arg(summary, target) : missingMessage, true);
        }
    }

    void inspectControlParameter(const QString &slot, const QString &target, const QString &summary, bool period = false)
    {
        reference(slot, target, summary);
        if (points.contains(target))
            issue("point.controlParameter", slot, target, localControlParameterProblem(points.value(target), target, period));
    }

    void inspectPollParameters(const QJsonObject &binding, const QString &slot, const QString &summary)
    {
        const auto enable = ModbusPoll::EnableParameter;
        const auto period = ModbusPoll::PeriodParameter;
        inspectControlParameter(slot + u'.' + enable, binding.value(enable).toString(), summary);
        inspectControlParameter(slot + u'.' + period, binding.value(period).toString(), summary, true);
    }

    QStringList expression(const QString &slot, const QString &text, const QString &summary)
    {
        bool valid = false, usesValue = false;
        const auto refs = Expression::references(text, &valid, &usesValue);
        if (!valid)
            issue("expression.syntax", slot, {}, tr("表达式语法无效：%1").arg(text));
        else if (usesValue)
            issue("expression.value", slot, {}, tr("工程表达式请用 T[\"名称\"] 引用数据点；value 仅用于单点绑定转换"));
        for (const auto &ref : refs)
            reference(slot, ref, summary);
        return valid && !usesValue ? refs : QStringList{};
    }

    void inspectPoint(const QJsonObject &point)
    {
        owner = Owner::DataPoint;
        key = point.value("name").toString();
        const auto timeout = point.value("staleAfterMs");
        if (!timeout.isUndefined() && (timeout.toInt(-1) < 0 || timeout.toInt() > 86400000))
            issue("point.staleAfterMs", "staleAfterMs", {}, tr("数据点 %1 的有效时间无效").arg(key), true);
        if (isProjectParameter(point)) {
            const auto initial = point.value("initialValue");
            if ((!initial.isString() && !initial.isBool() && !(initial.isDouble() && std::isfinite(initial.toDouble()))) ||
                point.contains("binding") || point.contains("expression"))
                issue("parameter.initialValue", "initialValue", {}, tr("工程参数 %1 的初始值无效").arg(key), true);
        } else if (point.contains("expression") &&
                   (!point.contains("binding") || !point.value("expression").toString().trimmed().isEmpty())) {
            const auto refs = expression("expression", point.value("expression").toString(), tr("计算点 %1").arg(key));
            if (activeDiagnose())
                dependencies.insert(key, refs);
        } else {
            const auto binding = point.value("binding").toObject();
            if (binding.value("parseMode").toString() == ParseMode::Modbus)
                inspectPollParameters(binding, QStringLiteral("binding"), tr("数据点 %1").arg(key));
            if (!activeDiagnose())
                return;
            const DataRoute route{binding.value("sourceCardId").toString(), binding.value("sourceEndpoint").toString()};
            DataRoute resolved;
            auto problem = dataPointSourceProblem(binding, project.widgets, parser, ModbusParserChoice::OnConnect, &resolved);
            if (!route.connectionId.isEmpty() && !route.isBroadcast() && !widgets.contains(route.connectionId))
                problem = tr("连接引用不存在：%1").arg(route.connectionId);
            else if (problem.isEmpty() && resolved.connectionId.isEmpty())
                problem = tr("请选择来源连接");
            issue("point.source", "binding", routeTarget(route), problem);
            if (binding.value("parseMode").toString() == ParseMode::CanSignal) {
                QString prefixProblem;
                canBindingPrefix(binding, &prefixProblem);
                issue("binding.canPrefix", "binding.canPrefix", {}, prefixProblem);
            } else if (binding.value("parseMode").toString() == ParseMode::Modbus) {
                const QJsonObject source{{"type", "NumericDisplay"}, {"id", key}, {"binding", binding}};
                issue("binding.modbus", "binding", {}, modbusConfigurationProblem(source), true);
            }
            checkConversion(binding, "binding.expression");
        }
    }

    // Tarjan's strongly connected components. Missing names and dependents outside a
    // cyclic component are distinct diagnostics, even when several cycles overlap.
    void reportCycles(const QJsonArray &definitions)
    {
        QHash<QString, int> number, low;
        QList<QString> stack;
        QSet<QString> onStack, cyclic;
        int next = 0;
        const auto visit = [&](auto &&self, const QString &name) -> void {
            number.insert(name, next);
            low.insert(name, next++);
            stack.append(name);
            onStack.insert(name);
            const auto refs = dependencies.value(name);
            for (const auto &ref : refs) {
                if (!dependencies.contains(ref))
                    continue;
                if (!number.contains(ref)) {
                    self(self, ref);
                    low[name] = std::min(low.value(name), low.value(ref));
                } else if (onStack.contains(ref)) {
                    low[name] = std::min(low.value(name), number.value(ref));
                }
            }
            if (low.value(name) != number.value(name))
                return;
            const bool isCycle = stack.last() != name || refs.contains(name);
            QString member;
            do {
                member = stack.takeLast();
                onStack.remove(member);
                if (isCycle)
                    cyclic.insert(member);
            } while (member != name);
        };
        for (auto it = dependencies.cbegin(); it != dependencies.cend(); ++it)
            if (!number.contains(it.key()))
                visit(visit, it.key());
        for (const auto &entry : definitions) {
            key = entry.toObject().value("name").toString();
            if (cyclic.contains(key))
                issue("point.cycle", "expression", key, tr("数据点表达式存在循环引用"));
        }
    }

    void inspectRule(const QJsonObject &rule)
    {
        owner = Owner::Rule;
        key = rule.value("name").toString();
        const auto summary = tr("联动规则 %1").arg(key);
        const auto trigger = rule.value("trigger").toString();
        const auto &triggers = AutomationTrigger::options();
        if (std::none_of(triggers.begin(), triggers.end(), [&](const auto &entry) { return entry.key == trigger; }))
            issue("rule.trigger", "trigger", trigger, tr("请选择有效的触发时机"));
        const auto condition = rule.value("condition").toString();
        if (!condition.trimmed().isEmpty())
            expression("condition", condition, summary);
        else if (AutomationTrigger::isEdge(trigger))
            issue("rule.condition", "condition", {}, tr("请填写触发条件"));
        const auto tab = rule.value("tabWidgetId").toString();
        if (AutomationTrigger::isPage(trigger) || (trigger == AutomationTrigger::Periodic && !tab.isEmpty())) {
            const auto widget = widgets.value(tab);
            if (widget.value("type").toString() != u"TabWidget")
                issue("rule.tab", "tabWidgetId", tab, tr("找不到页签控件 %1").arg(tab));
            else {
                const auto pages = tabNames(widget.value("properties").toObject().value("tabNames").toString());
                const int index = rule.value("tabIndex").toInt(-1);
                if (index < 0 || index >= pages.size())
                    issue("rule.tabIndex", "tabIndex", tab, tr("控件 %1 的页签序号超出范围").arg(tab));
            }
        }
        if (trigger == AutomationTrigger::Periodic) {
            const auto interval = rule.value("intervalMs");
            if (!interval.isUndefined() && (interval.toInt(-1) < 50 || interval.toInt() > 86400000))
                issue("rule.interval", "intervalMs", {}, tr("执行周期必须为 50 到 86400000 毫秒的整数"));
        }
        QSet<QString> timerSelfPoints;
        if (trigger == AutomationTrigger::TimerExpired) {
            const QString timerId = rule.value("timerWidgetId").toString().trimmed();
            const auto timer = widgets.value(timerId);
            if (timerId.isEmpty()) {
                issue("rule.timer", "timerWidgetId", {}, tr("请选择定时器控件"));
            } else if (timer.value("type").toString() != u"Timer") {
                issue("rule.timer", "timerWidgetId", timerId, tr("找不到定时器控件 %1").arg(timerId));
            } else {
                const auto timerProps = timer.value("properties").toObject();
                const QString timerMode = timerProps.value("timerMode").toString(TimerMode::Countdown);
                if (timerMode != TimerMode::ExternalRemaining) {
                    for (const char *field : {"triggerPoint", "resetPoint"}) {
                        const QString pt = timerProps.value(QLatin1String(field)).toString().trimmed();
                        if (!pt.isEmpty())
                            timerSelfPoints.insert(pt);
                    }
                } else {
                    const auto binding = timer.value("binding").toObject();
                    if (binding.value("parseMode").toString() == ParseMode::DataPoint) {
                        const QString bindingKey = binding.value("key").toString().trimmed();
                        if (!bindingKey.isEmpty())
                            timerSelfPoints.insert(bindingKey);
                    }
                }
            }
        }
        const auto actions = rule.value("actions").toArray();
        if (actions.isEmpty())
            issue("rule.actions", "actions", {}, tr("请至少添加一个执行动作"));
        for (qsizetype i = 0; i < actions.size(); ++i) {
            const auto action = actions.at(i).toObject();
            const auto kind = action.value("kind").toString();
            const auto target = action.value("target").toString();
            const auto slot = QStringLiteral("actions[%1].").arg(i);
            if (kind == AutomationActionKind::TriggerButton) {
                const auto button = widgets.value(target);
                if (button.value("type").toString() != u"PushButton")
                    issue("rule.button", slot + "target", target, tr("找不到按钮控件 %1").arg(target));
                else if (trigger == AutomationTrigger::TimerExpired &&
                         CommandEncoder::usesMomentaryRelease(button.value("properties").toObject()))
                    issue("rule.momentaryButton", slot + "target", target,
                          tr("定时器到期动作不支持触发“按住点动”按钮 %1").arg(target));
            } else if (kind == AutomationActionKind::SetParameter || kind == AutomationActionKind::WritePoint) {
                reference(slot + "target", target, summary);
                if (activeDiagnose()) {
                    if (timerSelfPoints.contains(target))
                        issue("rule.timerLoop", slot + "target", target,
                              tr("定时器到期动作不能直接写回本定时器的控制点或外部时间源：%1").arg(target));
                    if (target.isEmpty() || points.contains(target)) {
                        const auto point = points.value(target);
                        if (kind == AutomationActionKind::SetParameter && !isProjectParameter(point))
                            issue("rule.parameter", slot + "target", target, tr("请选择已有的工程参数"));
                        if (kind == AutomationActionKind::WritePoint) {
                            const auto props = automationWriteProperties(point);
                            QString problem;
                            if (props.isEmpty())
                                problem = tr("请选择可写的 Modbus、S7 或 OPC UA 设备数据点");
                            else
                                resolvePointWritePoint(props, point, project.widgets, parser, &problem, u"PushButton",
                                                       ModbusParserChoice::OnConnect);
                            issue("rule.writePoint", slot + "target", target, problem);
                        }
                    }
                }
            } else if (kind == AutomationActionKind::SendCommand) {
                if (activeDiagnose()) {
                    const auto specVal = action.value("commandSpec");
                    if (!specVal.isObject()) {
                        issue("rule.commandSpec", slot + "commandSpec", {}, tr("请配置要发送的设备指令"));
                    } else {
                        const auto spec = specVal.toObject();
                        const QString problem = automationCommandSpecRouteProblem(
                            spec, project.widgets, parser, project.frameTemplates);
                        issue("rule.commandSpec", slot + "commandSpec",
                              spec.value("commandTargetId").toString(), problem);
                    }
                }
            } else {
                issue("rule.actionKind", slot + "kind", kind, tr("请选择有效的动作类型"));
            }
            if (kind != AutomationActionKind::TriggerButton && kind != AutomationActionKind::SendCommand) {
                expression(slot + "expression", action.value("expression").toString(), summary);
            } else if (collectReferences && action.contains("expression")) {
                const QScopedValueRollback<bool> quiet(suppressDiagnostics, true);
                expression(slot + "expression", action.value("expression").toString(), summary);
            }
        }
    }

    void inspectTestSequence(const QJsonObject &seqObj)
    {
        owner = Owner::TestSequence;
        QString parseErr;
        const auto seq = TestSequenceDef::fromJson(seqObj, &parseErr);
        if (!seq) {
            key = seqObj.value("id").toString();
            issue("testSequence.invalid", {}, {}, parseErr, true);
            return;
        }
        key = seq->id.trimmed().isEmpty() ? seq->name.trimmed() : seq->id.trimmed();
        const QString seqLabel = seq->name.trimmed().isEmpty() ? key : seq->name.trimmed();
        if (activeDiagnose()) {
            if (!seq->serialPattern.isEmpty() && !QRegularExpression(seq->serialPattern).isValid())
                issue("testSequence.serialPattern", "serialPattern", {},
                      tr("条码正则表达式无效：%1").arg(seq->serialPattern));
            if (seq->steps.isEmpty() || seq->steps.size() > 256)
                issue("testSequence.steps", "steps", {}, tr("主步骤数量须为 1–256"));
            else if (std::none_of(seq->steps.cbegin(), seq->steps.cend(),
                                  [](const TestStepDef &s) { return s.enabled; }))
                issue("testSequence.steps", "steps", {}, tr("至少需要 1 个已启用的主步骤"));
            if (seq->cleanupSteps.size() > 256)
                issue("testSequence.cleanupSteps", "cleanupSteps", {}, tr("清理步骤数量不能超过 256"));
        }
        const auto inspectSteps = [&](const QList<TestStepDef> &steps, const QString &arrayKey) {
            for (qsizetype i = 0; i < steps.size(); ++i) {
                const TestStepDef &step = steps.at(i);
                const QString slotPrefix = QStringLiteral("%1[%2].").arg(arrayKey).arg(i);
                const QString stepLabel = step.name.trimmed().isEmpty() ? step.id : step.name.trimmed();
                const QString summary = tr("测试序列 %1 · %2").arg(seqLabel, stepLabel);
                const bool usesPoint = (step.kind == TestStepKind::WritePoint || step.kind == TestStepKind::CheckRange);
                const bool usesExpr =
                    (step.kind == TestStepKind::WaitCondition || step.kind == TestStepKind::CheckExpression);
                const QString ptName = step.pointName.trimmed();
                if (usesPoint && !ptName.isEmpty())
                    reference(slotPrefix + "pointName", ptName, summary);
                const QString expr = step.expression.trimmed();
                if (usesExpr && !expr.isEmpty())
                    expression(slotPrefix + "expression", expr, summary);
                if (!activeDiagnose())
                    continue;
                if (step.kind == TestStepKind::WritePoint) {
                    if (ptName.isEmpty())
                        issue("testSequence.point", slotPrefix + "pointName", {}, tr("请选择数据点"));
                    if (step.targetValue.trimmed().isEmpty())
                        issue("testSequence.targetValue", slotPrefix + "targetValue", {}, tr("请填写写入目标值"));
                } else if (step.kind == TestStepKind::CheckRange) {
                    if (ptName.isEmpty())
                        issue("testSequence.point", slotPrefix + "pointName", {}, tr("请选择数据点"));
                    if (!step.hasMinLimit && !step.hasMaxLimit && step.expectedText.trimmed().isEmpty())
                        issue("testSequence.limits", slotPrefix + "minLimit", {},
                              tr("范围判定至少需要配置下限、上限或期望文本之一"));
                    if (step.hasMinLimit && step.hasMaxLimit && step.minLimit > step.maxLimit)
                        issue("testSequence.limits", slotPrefix + "minLimit", {}, tr("下限不能大于上限"));
                } else if (step.kind == TestStepKind::WaitCondition) {
                    if (expr.isEmpty())
                        issue("testSequence.expression", slotPrefix + "expression", {}, tr("请填写判定表达式"));
                } else if (step.kind == TestStepKind::CheckExpression) {
                    if (expr.isEmpty())
                        issue("testSequence.expression", slotPrefix + "expression", {}, tr("请填写判定表达式"));
                    if (step.hasMinLimit && step.hasMaxLimit && step.minLimit > step.maxLimit)
                        issue("testSequence.limits", slotPrefix + "minLimit", {}, tr("下限不能大于上限"));
                } else if (step.kind == TestStepKind::Delay) {
                    if (step.durationMs < 1)
                        issue("testSequence.duration", slotPrefix + "durationMs", {},
                              tr("延时步骤的延时时间须为 1–600000 毫秒"));
                } else if (step.kind == TestStepKind::CaptureVision) {
                    const QString target = step.visionWidgetId.trimmed();
                    if (!target.isEmpty() && widgets.value(target).value("type").toString() != u"VisionView")
                        issue("testSequence.visionWidget", slotPrefix + "visionWidgetId", target,
                              tr("找不到视觉画面控件 %1").arg(target));
                }
            }
        };
        inspectSteps(seq->steps, QStringLiteral("steps"));
        inspectSteps(seq->cleanupSteps, QStringLiteral("cleanupSteps"));
    }

    void checkRoute(const QString &code, const QString &slot, const RouteFilter &filter, const DataRoute &route,
                    RoutePurpose purpose)
    {
        QString problem;
        if (!route.connectionId.isEmpty() && !route.isBroadcast() && !widgets.contains(route.connectionId))
            problem = tr("连接引用不存在：%1").arg(route.connectionId);
        else {
            const auto resolved = resolveProjectRoute(project.widgets, parser, filter, route, purpose, &problem,
                                                      ModbusParserChoice::OnConnect);
            if (resolved && resolved->connectionId.isEmpty() && purpose != RoutePurpose::Observe)
                problem = purpose == RoutePurpose::Send ? tr("请选择目标连接") : tr("请选择来源连接");
        }
        issue(code, slot, routeTarget(route), problem);
    }

    void checkConversion(const QJsonObject &binding, const QString &slot)
    {
        const auto conversion = binding.value("expression").toString().trimmed();
        if (conversion.isEmpty())
            return;
        bool valid = false;
        const auto refs = Expression::references(conversion, &valid);
        if (!valid || !refs.isEmpty())
            issue("binding.conversion", slot, {}, tr("换算表达式无效"));
    }

    void inspectBinding(const QJsonObject &binding, int curve = -1)
    {
        const auto mode = binding.value("parseMode").toString(ParseMode::KeyValue);
        const auto slot = curve < 0 ? QStringLiteral("binding") : QStringLiteral("_curve_%1").arg(curve);
        if (mode == ParseMode::DataPoint) {
            const auto target = binding.value("key").toString();
            const auto location = curve < 0 ? key : tr("%1 的曲线 %2").arg(key).arg(curve + 1);
            const auto summary = curve < 0 ? tr("%1 · 控件绑定").arg(key)
                : (isTimingChart(widgets.value(key).value("type").toString()) ? tr("%1 · 通道 %2") : tr("%1 · 曲线 %2"))
                      .arg(key).arg(curve + 1);
            reference(slot, target, summary, tr("%1 绑定的数据点不存在：%2").arg(location, target));
            return;
        }
        if (mode == ParseMode::Modbus)
            inspectPollParameters(binding, slot, curve < 0 ? key : tr("%1 的曲线 %2").arg(key).arg(curve + 1));
        if (!activeDiagnose() || mode == ParseMode::None)
            return;
        if (mode == ParseMode::CanSignal) {
            QString problem;
            canBindingPrefix(binding, &problem);
            issue("binding.canPrefix", slot + ".canPrefix", {}, problem);
        }
        const DataRoute route{binding.value("sourceCardId").toString(), binding.value("sourceEndpoint").toString()};
        const auto entry = BindingEntry::fromWidget({{"type", "NumericDisplay"}, {"binding", binding}});
        if (entry || !route.connectionId.isEmpty() || !route.endpoint.isEmpty() || mode == ParseMode::S7 ||
            mode == ParseMode::OpcUa || mode == ParseMode::Mc || mode == ParseMode::Scpi ||
            mode == ParseMode::Plugin || mode == ParseMode::Ads)
            checkRoute("widget.bindingRoute", slot, bindingRouteTransport(mode), route, RoutePurpose::Binding);
        if (!entry && (mode == ParseMode::S7 || mode == ParseMode::OpcUa || mode == ParseMode::Mc ||
                       mode == ParseMode::Scpi || mode == ParseMode::Plugin || mode == ParseMode::Ads ||
                       mode == ParseMode::CanSignal)) {
            QString problem;
            if (mode == ParseMode::S7)
                S7::point(binding.value("s7").toObject(), &problem);
            else if (mode == ParseMode::OpcUa)
                OpcUa::point(binding.value("opcua").toObject(), &problem);
            else if (mode == ParseMode::Mc)
                Mc::point(binding.value("mc").toObject(), &problem);
            else if (mode == ParseMode::Scpi)
                Scpi::point(binding.value("scpi").toObject(), &problem);
            else if (mode == ParseMode::Plugin)
                SidecarPlugin::point(binding.value("plugin").toObject(), &problem);
            else if (mode == ParseMode::Ads)
                Ads::point(binding.value("ads").toObject(), &problem);
            else
                problem = canSignalProblem(binding);
            issue("binding.invalid", slot, {}, problem);
        }
        checkConversion(binding, slot + ".expression");
    }

    void inspectInputs(const QJsonObject &props)
    {
        const auto input = [&](const QString &id, const QString &slot, qsizetype row) {
            const auto target = pointNameForInput(id);
            const auto inputType = widgets.value(widgetIdForInput(id)).value("type").toString();
            if (isLegacyPointInput(id) && inputType == u"LineEdit") {
                if (!points.contains(target))
                    return;
                issue("widget.inputAmbiguous", slot, id, tr("%1 的发送来源 %2 有歧义，请重新选择").arg(key, id), true);
                if (collectReferences && (filter.isEmpty() || target == filter))
                    references.append({owner, key, slot, target, tr("%1 · 发送输入第 %2 行").arg(key).arg(row + 1)});
                return;
            }
            if (!target.isEmpty()) {
                reference(slot, target, tr("%1 · 发送输入第 %2 行").arg(key).arg(row + 1));
            } else if (inputType != u"LineEdit" && inputType != u"ComboBox") {
                issue("widget.inputMissing", slot, id, tr("%1 的发送配置第 %2 行来源不存在：%3").arg(key).arg(row + 1).arg(id), true);
            }
        };
        const bool mapped = CommandEncoder::usesFrameSequence(props) || CommandEncoder::usesFrameFields(props);
        const auto entries = CommandEncoder::commandInputReferences(props);
        QHash<QString, qsizetype> summaryRows;
        for (qsizetype i = 0; i < entries.size(); ++i) {
            const auto &entry = entries.at(i);
            // Preserve the legacy summary numbering while locating every mapped field.
            if (mapped && !summaryRows.contains(entry.inputId))
                summaryRows.insert(entry.inputId, summaryRows.size());
            input(entry.inputId, entry.slot, mapped ? summaryRows.value(entry.inputId) : i);
        }
    }

    void inspectWidget(const QJsonObject &widget)
    {
        owner = Owner::Widget;
        key = widget.value("id").toString();
        const auto type = widget.value("type").toString();
        const auto props = widget.value("properties").toObject();
        if (isExtensionPackWidgetType(type) && !SvgWidgetPackRegistry::instance().hasWidgetType(type)) {
            const QString packId = packIdFromWidgetType(type);
            issue(QStringLiteral("widget.missingPack"), QStringLiteral("type"), packId,
                  tr("缺少控件扩展包 %1（控件类型 %2），请导入对应的 .fhmipack 文件").arg(packId, type));
        }
        const QString requiredRole = props.value(QStringLiteral("requiredRole")).toString().trimmed();
        if (!requiredRole.isEmpty() && !accessControlEnabled) {
            issue(QStringLiteral("widget.requiredRoleInactive"), QStringLiteral("requiredRole"), requiredRole,
                  tr("已设置操作权限（%1），但工程尚未启用运行时角色权限控制，运行时不会生效").arg(requiredRole));
        }
        if (type == u"ToggleSwitch" && !widgetSendsCommands(type, props)) {
            inspectControlParameter(QStringLiteral("parameterName"), props.value("parameterName").toString(), key);
            return;
        }
        if ((isTimingChart(type) && TimingSource::usesChannels(props)) || usesIndustrialPointInputs(type, props) ||
            (type == u"Timer" && props.value(QStringLiteral("timerMode")).toString(TimerMode::Countdown) != TimerMode::ExternalRemaining)) {
            if (collectReferences) {
                const QScopedValueRollback<bool> quiet(suppressDiagnostics, true);
                inspectBinding(widget.value("binding").toObject());
            }
        } else {
            inspectBinding(widget.value("binding").toObject());
        }
        if (type == u"DcPowerSupply") {
            const bool activePoints = usesIndustrialPointInputs(type, props);
            if (activePoints || collectReferences) {
                const QScopedValueRollback<bool> quiet(suppressDiagnostics, suppressDiagnostics || !activePoints);
                reference("voltagePoint", props.value("voltagePoint").toString(), tr("%1 · 电压数据点").arg(key));
                reference("currentPoint", props.value("currentPoint").toString(), tr("%1 · 电流数据点").arg(key));
                reference("modePoint", props.value("modePoint").toString(), tr("%1 · 稳压/恒流点").arg(key));
            }
        } else if (type == u"BmsCellMatrix") {
            const bool activePoints = usesIndustrialPointInputs(type, props);
            if (activePoints || collectReferences) {
                const QScopedValueRollback<bool> quiet(suppressDiagnostics, suppressDiagnostics || !activePoints);
                const auto cells = props.value("cellPoints").toArray();
                for (qsizetype i = 0; i < cells.size(); ++i)
                    reference(QStringLiteral("cellPoints[%1]").arg(i), cells.at(i).toString(),
                              tr("%1 · 单体 C%2").arg(key).arg(i + 1));
            }
        } else if (type == u"VisionView") {
            reference(QStringLiteral("resultPoint"), props.value(QStringLiteral("resultPoint")).toString().trimmed(),
                      tr("%1 · 判定结果数据点").arg(key));
            reference(QStringLiteral("snPoint"), props.value(QStringLiteral("snPoint")).toString().trimmed(),
                      tr("%1 · 条码/SN数据点").arg(key));
            reference(QStringLiteral("scorePoint"), props.value(QStringLiteral("scorePoint")).toString().trimmed(),
                      tr("%1 · 置信度数据点").arg(key));
            reference(QStringLiteral("roiXPoint"), props.value(QStringLiteral("roiXPoint")).toString().trimmed(),
                      tr("%1 · ROI X 数据点").arg(key));
            reference(QStringLiteral("roiYPoint"), props.value(QStringLiteral("roiYPoint")).toString().trimmed(),
                      tr("%1 · ROI Y 数据点").arg(key));
            reference(QStringLiteral("roiWPoint"), props.value(QStringLiteral("roiWPoint")).toString().trimmed(),
                      tr("%1 · ROI 宽度数据点").arg(key));
            reference(QStringLiteral("roiHPoint"), props.value(QStringLiteral("roiHPoint")).toString().trimmed(),
                      tr("%1 · ROI 高度数据点").arg(key));
        } else if (type == u"Timer") {
            const QString timerMode = props.value(QStringLiteral("timerMode")).toString(TimerMode::Countdown);
            const bool usesDuration = timerMode == TimerMode::Countdown || timerMode == TimerMode::CountUp;
            const bool usesControl = timerMode != TimerMode::ExternalRemaining;
            if (usesDuration || collectReferences) {
                const QScopedValueRollback<bool> quiet(suppressDiagnostics, suppressDiagnostics || !usesDuration);
                reference(QStringLiteral("durationPoint"),
                          props.value(QStringLiteral("durationPoint")).toString().trimmed(),
                          tr("%1 · 时长数据点").arg(key));
            }
            if (usesControl || collectReferences) {
                const QScopedValueRollback<bool> quiet(suppressDiagnostics, suppressDiagnostics || !usesControl);
                reference(QStringLiteral("triggerPoint"),
                          props.value(QStringLiteral("triggerPoint")).toString().trimmed(),
                          tr("%1 · 启停控制点").arg(key));
                reference(QStringLiteral("resetPoint"),
                          props.value(QStringLiteral("resetPoint")).toString().trimmed(),
                          tr("%1 · 复位控制点").arg(key));
            }
            if (timerMode == TimerMode::ExternalRemaining && activeDiagnose()) {
                const auto binding = widget.value(QStringLiteral("binding")).toObject();
                const QString parseMode = binding.value(QStringLiteral("parseMode")).toString(ParseMode::None);
                const bool missing =
                    binding.isEmpty() || parseMode == ParseMode::None ||
                    (parseMode == ParseMode::DataPoint && binding.value(QStringLiteral("key")).toString().trimmed().isEmpty()) ||
                    ((parseMode == ParseMode::KeyValue || parseMode == ParseMode::JsonPath ||
                      parseMode == ParseMode::HexBytes || parseMode == ParseMode::Modbus ||
                      parseMode == ParseMode::CanField) &&
                     !BindingEntry::fromWidget(widget).has_value());
                if (missing)
                    issue(QStringLiteral("widget.timerBinding"), QStringLiteral("binding"), {},
                          tr("外部剩余时间模式请配置接收数据绑定"));
            }
        }
        for (const auto &field : {S7WritePoint, OpcUaWritePoint, McWritePoint, ScpiWritePoint, PluginWritePoint,
                                  AdsWritePoint, ModbusWritePoint}) {
            const auto target = props.value(field).toString();
            if (target.isEmpty())
                continue;
            reference(field, target, tr("%1 · 写入地址").arg(key));
            if (activeDiagnose() && points.contains(target)) {
                auto command = props;
                const QString mode = field == S7WritePoint      ? ParseMode::S7
                                     : field == OpcUaWritePoint ? ParseMode::OpcUa
                                     : field == McWritePoint    ? ParseMode::Mc
                                     : field == ScpiWritePoint  ? ParseMode::Scpi
                                     : field == PluginWritePoint ? ParseMode::Plugin
                                     : field == AdsWritePoint    ? ParseMode::Ads
                                                                 : ParseMode::Modbus;
                command.insert("commandMode", mode);
                QString problem;
                resolvePointWritePoint(command, points.value(target), project.widgets, parser, &problem, type,
                                       ModbusParserChoice::OnConnect);
                issue("widget.writePoint", field, target, problem);
            }
        }
        if (usesChartSeries(type, props)) {
            for (int i = 0; i < chartCurveCount(type, props); ++i)
                inspectBinding(chartCurveBinding(props, i), i);
        } else if (type == u"LineEdit") {
            const auto target = props.value("parameterName").toString();
            reference("parameterName", target, tr("%1 · 参数输入").arg(key));
            if (points.contains(target) && !isProjectParameter(points.value(target)))
                issue("widget.parameter", "parameterName", target, tr("请选择已有的工程参数"));
        } else if (type == u"PushButton") {
            inspectInputs(props);
        } else if (type == u"DataTable" && props.value("recordSource").toString() == u"points") {
            reference("recordTriggerPoint", props.value("recordTriggerPoint").toString(), tr("%1 · 记录触发点").arg(key));
            const auto columns = props.value("recordColumns").toArray();
            for (qsizetype i = 0; i < columns.size(); ++i) {
                const auto field = columns.at(i).toObject().value("field").toString();
                if (field != u"@time")
                    reference(QStringLiteral("recordColumns[%1].field").arg(i), field, tr("%1 · 记录列").arg(key));
            }
        }
        if (!activeDiagnose())
            return;
        for (const auto &setting : widgetProtocolIssues(widget, project))
            issue(setting.code, setting.slot, setting.target, setting.message, true);
        for (const auto &setting : widgetConfigurationIssues(widget, project.enumTables))
            issue(setting.code, setting.slot, setting.target, setting.message, true);
        if (type == u"S7ConfigCard") {
            QString problem;
            S7::config(props, &problem);
            issue("widget.s7Config", "properties", {}, problem);
        } else if (type == u"OpcUaConfigCard") {
            QString problem;
            OpcUa::config(props, &problem);
            issue("widget.opcuaConfig", "properties", {}, problem);
        } else if (type == u"McConfigCard") {
            QString problem;
            Mc::config(props, &problem);
            issue("widget.mcConfig", "properties", {}, problem);
        } else if (type == u"ScpiConfigCard") {
            QString problem;
            Scpi::config(props, &problem);
            issue("widget.scpiConfig", "properties", {}, problem);
        } else if (type == u"PluginConfigCard") {
            QString problem;
            SidecarPlugin::config(props, &problem);
            issue("widget.pluginConfig", "properties", {}, problem);
        } else if (type == u"AdsConfigCard") {
            QString problem;
            Ads::config(props, &problem);
            issue("widget.adsConfig", "properties", {}, problem);
        }
        const DataRoute source{props.value("sourceCardId").toString(), props.value("sourceEndpoint").toString()};
        if (!source.connectionId.isEmpty() || !source.endpoint.isEmpty())
            checkRoute("widget.sourceRoute", "sourceCardId", widgetReceiveTransport(type), source, RoutePurpose::Observe);
        if (widgetSendsCommands(type, props)) {
            const auto mode = props.value("commandMode").toString();
            const DataRoute route{props.value("commandTargetId").toString(), props.value("commandEndpoint").toString()};
            if (props.value(writePointKey(mode)).toString().isEmpty() && CommandEncoder::hasConfiguredSendRoute(props, type))
                checkRoute("widget.sendRoute", "commandTargetId", CommandEncoder::sendRouteFilter(props, type), route, RoutePurpose::Send);
            if (mode == ParseMode::S7 && props.value(S7WritePoint).toString().isEmpty()) {
                QString problem;
                const auto point = S7::point(props.value("s7Command").toObject(), &problem);
                if (point)
                    problem = point->address.area == S7::MemoryArea::Input ? tr("S7 输入区 I 只读，请选择 DB、M 或 Q 写入")
                                                                           : S7::writeValueProblem(props, point->type, type);
                issue("widget.s7Command", "s7Command", {}, problem);
            } else if (mode == ParseMode::OpcUa && props.value(OpcUaWritePoint).toString().isEmpty()) {
                QString problem;
                const auto point = OpcUa::point(props.value("opcuaCommand").toObject(), &problem);
                if (point)
                    problem = !point->isWritable() ? tr("OPC UA 只读节点不支持写入")
                                                   : OpcUa::writeValueProblem(props, point->dataType, type);
                issue("widget.opcuaCommand", "opcuaCommand", {}, problem);
            } else if (mode == ParseMode::Mc && props.value(McWritePoint).toString().isEmpty()) {
                QString problem;
                const auto point = Mc::point(props.value("mcCommand").toObject(), &problem);
                if (point)
                    problem = !point->isWritable() ? tr("三菱 MC 只读软元件不支持写入")
                                                   : Mc::writeValueProblem(props, *point, type);
                issue("widget.mcCommand", "mcCommand", {}, problem);
            } else if (mode == ParseMode::Scpi && props.value(ScpiWritePoint).toString().isEmpty()) {
                QString problem;
                auto scpiObj = props.value("scpiCommand").toObject();
                if (!scpiObj.contains(QStringLiteral("access")))
                    scpiObj.insert(QStringLiteral("access"), QStringLiteral("W"));
                const auto point = Scpi::point(scpiObj, &problem);
                if (point)
                    problem = !point->isWritable() ? tr("SCPI 只读点不支持写入")
                                                   : Scpi::writeValueProblem(props, *point, type);
                issue("widget.scpiCommand", "scpiCommand", {}, problem);
            } else if (mode == ParseMode::Plugin && props.value(PluginWritePoint).toString().isEmpty()) {
                QString problem;
                const auto point = SidecarPlugin::point(props.value("pluginCommand").toObject(), &problem);
                if (point)
                    problem = !point->isWritable() ? tr("协议插件只读点位不支持写入")
                                                   : SidecarPlugin::writeValueProblem(props, point->dataType, type);
                issue("widget.pluginCommand", "pluginCommand", {}, problem);
            } else if (mode == ParseMode::Ads && props.value(AdsWritePoint).toString().isEmpty()) {
                QString problem;
                const auto point = Ads::point(props.value("adsCommand").toObject(), &problem);
                if (point)
                    problem = !point->isWritable() ? tr("倍福 ADS 只读点位不支持写入")
                                                   : Ads::writeValueProblem(props, *point, type);
                issue("widget.adsCommand", "adsCommand", {}, problem);
            }
        }
    }

    const Project &project;
    bool collectDiagnostics;
    bool collectReferences;
    bool suppressDiagnostics = false;
    QString filter;
    QString parser;
    bool accessControlEnabled = false;
    Owner owner = Owner::DataPoint;
    QString key;
    QHash<QString, QJsonObject> points, widgets;
    QHash<QString, QStringList> dependencies;
    QSet<QStringList> seen;
};
} // namespace

QList<ProjectIssue> widgetConfigurationIssues(const QJsonObject &widget, const QJsonObject &enumTables)
{
    QList<ProjectIssue> result;
    const auto props = widget.value("properties").toObject();
    const auto type = widget.value("type").toString();
    const auto id = widget.value("id").toString();
    const auto add = [&](const QString &code, const QString &slot, const QString &message, const QString &target = {}) {
        if (!message.isEmpty())
            result.append({code, Owner::Widget, id, slot, target, message});
    };
    const auto local = [&](const QString &code, const QString &slot, const QString &problem) {
        if (!problem.isEmpty())
            add(code, slot, tr("%1 · %2").arg(id, problem));
    };
    if (props.value("commandMode").toString() == u"CAN" && CommandEncoder::waitsForReply(props)) {
        QString problem;
        if (!CommandEncoder::replyExpectation(props, &problem))
            local("widget.reply", "waitForReply", problem);
    }
    if (type == u"TcpConfigCard") {
        QString problem;
        parseTcpTargets(props.value("tcpTargets"), &problem);
        local("widget.tcpTargets", "tcpTargets", problem);
    } else if (type == u"CanConfigCard") {
        QString problem;
        parseCanChannels(props.value("canChannels"), &problem, props);
        local("widget.canChannels", "canChannels", problem);
    } else if (type == u"ProgressBar" || type == u"GaugeMeter" || type == u"NumericDisplay") {
        QString problem;
        parseColorRanges(props.value("colorRanges"), &problem);
        local("widget.colorRanges", "colorRanges", problem);
    } else if (type == u"LineEdit") {
        const LineInputRules rules(props);
        local("widget.lineInput", rules.problemField(), rules.problem());
    } else if (type == u"Timer") {
        const auto mode = props.value("timerMode");
        if (!mode.isUndefined() && (!mode.isString() || !TimerMode::options().contains(mode.toString())))
            local("widget.timerMode", "timerMode", tr("计时模式无效"));
    }
    const auto table = props.value("enumTable");
    if (!table.isUndefined() && (!table.isString() || (!table.toString().isEmpty() && !enumTables.contains(table.toString()))))
        add("widget.enumTable", "enumTable", tr("枚举表引用无效：%1").arg(table.toString()), table.toString());
    const bool led = type == u"LEDIndicator";
    if (led && props.contains("stateMode") && !usesMultiStateLed(props) &&
        props.value("stateMode").toString() != QStringLiteral("开关量")) // i18n: value
        add("widget.stateMode", "stateMode", tr("小灯状态模式无效"));
    if ((led && usesMultiStateLed(props)) || props.value("displayFormat").toString() == QStringLiteral("枚举")) { // i18n: value
        if (table.toString().isEmpty()) {
            const auto mapping = props.value("textList");
            QString problem;
            if (!mapping.isUndefined() && !mapping.isString())
                problem = tr("枚举映射必须是文本");
            else
                parseValueText(mapping.toString(), &problem);
            add("widget.enumMapping", "textList", problem);
        }
        if (led) {
            QString problem;
            parseLedEffects(props.value("ledEffects"), &problem);
            add("widget.ledEffects", "ledEffects", problem);
        }
    }
    if (props.value("chargeColors").toBool()) {
        const auto low = props.value("chargeLow").toDouble(20);
        const auto warning = props.value("chargeWarning").toDouble(40);
        if (!(low >= 0 && warning <= 100 && low <= warning))
            add("widget.chargeThreshold", "chargeLow", tr("电量阈值必须满足 0 ≤ 低电量 ≤ 预警 ≤ 100"));
    }
    if (props.contains("stateMap") && !props.value("stateMap").toArray().isEmpty()) {
        const auto caps = industrialCapabilities(type, props.value("feedbackMode").toString());
        if (caps.supportsStateMap) {
            const QString problem = validateIndustrialStateMap(props.value("stateMap"), caps.sampleMaximum);
            local("widget.stateMap", "stateMap", problem);
        }
    }
    return result;
}

ProjectInspection inspectProject(const Project &project)
{
    Inspector inspector(project, true, true);
    return {std::move(inspector.issues), std::move(inspector.references)};
}

QList<ProjectReference> collectDataPointReferences(const Project &project, const QString &pointName)
{
    return Inspector(project, false, true, pointName).references;
}

QList<ProjectIssue> collectProjectIssues(const Project &project)
{
    return Inspector(project, true, false).issues;
}
} // namespace fhmi
