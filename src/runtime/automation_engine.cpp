#include "runtime/automation_engine.h"

#include "core/command_encoder.h"
#include "core/expression.h"
#include "core/project_logic.h"
#include "runtime/audit_store.h"
#include "runtime/point_simulator.h"
#include "runtime/runtime_context.h"
#include "runtime/widgets/basic_widgets.h"
#include "runtime/widgets/container_widgets.h"
#include "runtime/widgets/timer_widget.h"

#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QTimer>
#include <algorithm>
#include <utility>

namespace fhmi {

AutomationEngine::AutomationEngine(RuntimeContext *context) : QObject(context), m_context(context)
{
    connect(context->projectData(), &ProjectData::valuesChanged, this, [this](const Message &changed) {
        if (m_state != State::Stopped)
            checkEdges(&changed);
    });
}

void AutomationEngine::configure(const Project &project)
{
    ++m_runGeneration;
    stop();
    for (const auto &rule : std::as_const(m_rules))
        delete rule.timer;
    m_rules.clear();
    m_tabIds.clear();
    m_logic = project.logic;
    bool usesPages = false;
    for (const auto &entry : m_logic.value(QStringLiteral("rules")).toArray()) {
        const auto object = entry.toObject();
        if (!object.value(QStringLiteral("enabled")).toBool(true))
            continue;
        Rule rule;
        rule.trigger = object.value(QStringLiteral("trigger")).toString();
        rule.timerWidgetId = object.value(QStringLiteral("timerWidgetId")).toString().trimmed();
        rule.condition = object.value(QStringLiteral("condition")).toString().trimmed();
        if (AutomationTrigger::isEdge(rule.trigger))
            rule.inputs = Expression::references(rule.condition);
        rule.page = {object.value(QStringLiteral("tabWidgetId")).toString(),
                     object.value(QStringLiteral("tabIndex")).toInt()};
        rule.actions = object.value(QStringLiteral("actions")).toArray();
        if (rule.trigger == AutomationTrigger::Periodic) {
            rule.timer = new QTimer(this);
            rule.timer->setInterval(object.value(QStringLiteral("intervalMs")).toInt(1000));
            connect(rule.timer, &QTimer::timeout, this, [this, index = m_rules.size()] {
                const auto &rule = m_rules.at(index);
                if (m_state == State::Running && (rule.page.first.isEmpty() || m_pages.contains(rule.page)) && conditionMet(rule))
                    execute(rule);
            });
        }
        usesPages |= AutomationTrigger::isPage(rule.trigger) || (rule.timer && !rule.page.first.isEmpty());
        m_rules.append(rule);
    }
    if (usesPages) {
        visitWidgets(project.widgets, [this](const QJsonObject &widget) {
            if (widget.value(QStringLiteral("type")).toString() == u"TabWidget")
                m_tabIds.append(widget.value(QStringLiteral("id")).toString());
            return true;
        });
    }
}

void AutomationEngine::start()
{
    if (m_state != State::Stopped || m_rules.isEmpty())
        return;
    ++m_runGeneration;
    m_state = State::Running;
    for (auto &rule : m_rules)
        rule.lastKnownTruth.reset();
    checkEdges();
    fire(AutomationTrigger::Startup);
    pagesChanged();
}

void AutomationEngine::stop()
{
    if (m_state != State::Running)
        return;
    ++m_runGeneration;
    // Final actions can still trigger synchronous edges. Timers and navigation are already disarmed.
    m_state = State::Stopping;
    for (const auto &rule : std::as_const(m_rules))
        if (rule.timer)
            rule.timer->stop();
    if (m_context && m_context->isSelfCheck()) {
        m_pages.clear();
        m_state = State::Stopped;
        return;
    }
    for (const auto &page : std::as_const(m_pages))
        fire(AutomationTrigger::PageLeave, page);
    m_pages.clear();
    fire(AutomationTrigger::Shutdown);
    m_state = State::Stopped;
}

QList<AutomationEngine::Page> AutomationEngine::activePages() const
{
    QList<Page> pages;
    for (const auto &id : m_tabIds) {
        auto *tab = m_context->registeredWidget(id);
        if (!tab || !tab->isLive() || tab->currentPage() < 0)
            continue;
        // QWidget visibility also depends on whether the preview window has been shown.
        // Only the selected page at each ancestor determines the rule's scope.
        bool active = true;
        for (auto *parent = tab->parentWidget(); parent; parent = parent->parentWidget()) {
            if (auto *ancestor = dynamic_cast<TabContainerWidget *>(parent)) {
                auto *page = ancestor->childHost(ancestor->currentPage());
                if (!page || !page->isAncestorOf(tab)) {
                    active = false;
                    break;
                }
            }
        }
        if (active)
            pages.append({id, tab->currentPage()});
    }
    return pages;
}

void AutomationEngine::pagesChanged()
{
    if (m_state != State::Running)
        return;
    const auto previous = std::exchange(m_pages, activePages());
    for (const auto &page : previous)
        if (!m_pages.contains(page))
            fire(AutomationTrigger::PageLeave, page);
    for (const auto &page : std::as_const(m_pages))
        if (!previous.contains(page))
            fire(AutomationTrigger::PageEnter, page);
    for (const auto &rule : std::as_const(m_rules)) {
        if (!rule.timer)
            continue;
        const bool active = rule.page.first.isEmpty() || m_pages.contains(rule.page);
        if (active && !rule.timer->isActive())
            rule.timer->start();
        else if (!active)
            rule.timer->stop();
    }
}

void AutomationEngine::checkEdges(const Message *changed)
{
    // Record every transition in this sample before an action can synchronously publish another sample.
    QList<qsizetype> triggered;
    for (qsizetype i = 0; i < m_rules.size(); ++i) {
        auto &rule = m_rules[i];
        if (!AutomationTrigger::isEdge(rule.trigger))
            continue;
        if (changed && std::none_of(rule.inputs.cbegin(), rule.inputs.cend(),
                                    [&](const QString &name) { return changed->contains(name); }))
            continue;
        const auto truth = bindingBoolean(m_context->projectData()->evaluateExpression(rule.condition));
        if (!truth)
            continue;
        const auto previous = std::exchange(rule.lastKnownTruth, truth);
        if (rule.trigger == AutomationTrigger::ConditionRising ? *truth && previous != true
                                                               : !*truth && previous == true)
            triggered.append(i);
    }
    for (const auto index : triggered)
        execute(m_rules.at(index));
}

bool AutomationEngine::conditionMet(const Rule &rule) const
{
    return rule.condition.isEmpty() ||
           bindingBoolean(m_context->projectData()->evaluateExpression(rule.condition)) == true;
}

void AutomationEngine::fire(const QString &trigger, const Page &page)
{
    for (const auto &rule : m_rules)
        if (rule.trigger == trigger && (!AutomationTrigger::isPage(trigger) || rule.page == page) && conditionMet(rule))
            execute(rule);
}

bool AutomationEngine::fireTimerExpired(const QString &timerWidgetId, QString *firstErrorOut)
{
    if (!m_context)
        return false;
    if (m_state == State::Stopping)
        return true;
    if (m_executionDepth >= 8) {
        const QString err = tr("联动递归层数超出上限");
        if (firstErrorOut)
            *firstErrorOut = err;
        m_context->recordAuditEvent(QStringLiteral("timer.fault"), timerWidgetId, {}, {}, WriteOutcome::Failed, err,
                                    QStringLiteral("Automation"), QStringLiteral("system"));
        return false;
    }

    QList<Rule> matching;
    if (m_state == State::Running) {
        for (const auto &rule : std::as_const(m_rules)) {
            if (rule.trigger == AutomationTrigger::TimerExpired && rule.timerWidgetId == timerWidgetId &&
                conditionMet(rule)) {
                matching.append(rule);
            }
        }
    }

    m_context->recordAuditEvent(
        QStringLiteral("timer.expired"), timerWidgetId, {}, {}, WriteOutcome::Acknowledged,
        matching.isEmpty() ? tr("定时器到期（无匹配联动规则）")
                           : tr("定时器到期，匹配 %1 条联动规则").arg(matching.size()),
        QStringLiteral("Automation"), QStringLiteral("system"));

    if (matching.isEmpty())
        return true;

    const QScopedValueRollback<int> depth(m_executionDepth, m_executionDepth + 1);
    QPointer<RuntimeContext> ctx(m_context);
    QPointer<TimerWidget> timerObj = qobject_cast<TimerWidget *>(ctx->registeredWidget(timerWidgetId));
    const quint64 initialTimerRunId = timerObj ? timerObj->runId() : 0;
    const quint64 runGen = m_runGeneration;
    auto *data = ctx->projectData();
    bool allOk = true;
    QString firstError;

    const auto recordActionAudit = [ctx, &timerWidgetId](const QString &kind, const QString &targetDesc,
                                                         const QString &valueText, WriteOutcome outcome,
                                                         const QString &detail) {
        if (!ctx)
            return;
        const QString auditTarget = targetDesc.isEmpty() ? timerWidgetId : timerWidgetId + QStringLiteral(" -> ") + targetDesc;
        ctx->recordAuditEvent(QStringLiteral("timer.action"), auditTarget, kind, valueText, outcome, detail,
                              QStringLiteral("Automation"), QStringLiteral("system"));
    };

    const auto trackAsyncWrite = [ctx, timerObj, initialTimerRunId]() {
        if (ctx && timerObj && ctx->lastWriteWasAsync() && !ctx->lastWriteOperationId().isEmpty()) {
            ctx->registerPendingTimerAction(ctx->lastWriteOperationId(), timerObj, initialTimerRunId);
        }
    };

    for (const auto &rule : std::as_const(matching)) {
        if (!ctx || !ctx->isActive() || m_runGeneration != runGen)
            return false;
        for (const auto &entry : rule.actions) {
            if (!ctx || !ctx->isActive() || m_runGeneration != runGen)
                return false;
            ctx->clearLastWriteIsolated();

            const auto action = entry.toObject();
            const auto kind = action.value(QStringLiteral("kind")).toString();
            const auto target = action.value(QStringLiteral("target")).toString().trimmed();

            auto failAction = [&](const QString &targetDesc, const QString &err) {
                recordActionAudit(kind, targetDesc, {}, WriteOutcome::Failed, err);
                if (allOk) {
                    allOk = false;
                    firstError = err;
                }
            };

            if (kind == AutomationActionKind::SetParameter || kind == AutomationActionKind::WritePoint) {
                const QString expr = action.value(QStringLiteral("expression")).toString();
                const auto value = data->evaluateExpression(expr);
                if (!value.isValid()) {
                    failAction(target, tr("目标 %1 的表达式无效：%2").arg(target, expr));
                    break;
                }
                QString err;
                const bool ok = ctx->writeDataPointFromAutomation(target, value, &err);
                if (!ctx || !ctx->isActive() || m_runGeneration != runGen)
                    return false;
                const bool isolated = !ok && ctx->lastWriteIsolated();
                const QString valText = value.typeId() == QMetaType::Bool
                                            ? (value.toBool() ? QStringLiteral("true") : QStringLiteral("false"))
                                            : dataPointCommandText(value);
                if (!ok && !isolated) {
                    failAction(target, err.isEmpty() ? tr("写入目标 %1 失败").arg(target) : err);
                    break;
                }
                if (ok)
                    trackAsyncWrite();
                recordActionAudit(kind, target, valText,
                                  isolated ? WriteOutcome::Isolated : WriteOutcome::Acknowledged,
                                  isolated ? tr("模拟隔离已拦截真实设备写入") : QString());
            } else if (kind == AutomationActionKind::TriggerButton) {
                auto *btn = dynamic_cast<PushButtonWidget *>(ctx->registeredWidget(target));
                if (!btn) {
                    failAction(target, tr("找不到目标按钮 %1").arg(target));
                    break;
                }
                if (CommandEncoder::usesMomentaryRelease(btn->properties())) {
                    failAction(target, tr("目标按钮 %1 为按住点动模式，不支持定时触发").arg(target));
                    break;
                }
                QString err;
                ctx->clearLastWriteIsolated();
                const bool ok = btn->triggerProgrammatically(&err);
                if (!ctx || !ctx->isActive() || m_runGeneration != runGen)
                    return false;
                const bool isolated = !ok && ctx->lastWriteIsolated();
                if (!ok && !isolated) {
                    failAction(target, err.isEmpty() ? tr("触发按钮 %1 失败").arg(target) : err);
                    break;
                }
                if (ok)
                    trackAsyncWrite();
                recordActionAudit(kind, target, {},
                                  isolated ? WriteOutcome::Isolated : WriteOutcome::Acknowledged,
                                  isolated ? tr("模拟隔离已拦截按钮发送") : QString());
            } else if (kind == AutomationActionKind::SendCommand) {
                const QJsonObject spec = action.value(QStringLiteral("commandSpec")).toObject();
                const QString mode = spec.value(QStringLiteral("commandMode")).toString();
                const CommandResult cmd = encodeAutomationCommandSpec(spec, ctx->frameTemplates());
                if (!cmd.command || !cmd.error.isEmpty()) {
                    failAction(mode, cmd.error.isEmpty() ? tr("发送指令配置无效") : cmd.error);
                    break;
                }
                QString err;
                const bool ok = ctx->sendFromAutomation(cmd, &err);
                if (!ctx || !ctx->isActive() || m_runGeneration != runGen)
                    return false;
                const bool isolated = !ok && ctx->lastWriteIsolated();
                if (!ok && !isolated) {
                    failAction(mode, err.isEmpty() ? tr("发送设备指令失败") : err);
                    break;
                }
                if (ok)
                    trackAsyncWrite();
                recordActionAudit(kind, mode, CommandEncoder::describe(*cmd.command, mode),
                                  isolated ? WriteOutcome::Isolated : WriteOutcome::Acknowledged,
                                  isolated ? tr("模拟隔离已拦截指令发送") : QString());
            } else {
                failAction(target, tr("未知的联动动作类型：%1").arg(kind));
                break;
            }
            if (!ctx || !ctx->isActive() || m_runGeneration != runGen)
                return false;
        }
        if (!allOk)
            break;
    }

    if (!allOk) {
        if (firstErrorOut)
            *firstErrorOut = firstError;
        if (ctx) {
            ctx->recordAuditEvent(QStringLiteral("timer.fault"), timerWidgetId, {}, {}, WriteOutcome::Failed,
                                  firstError, QStringLiteral("Automation"), QStringLiteral("system"));
        }
    }
    return allOk;
}

void AutomationEngine::execute(const Rule &rule)
{
    if (m_executionDepth >= 8)
        return;
    const QScopedValueRollback<int> depth(m_executionDepth, m_executionDepth + 1);
    auto *data = m_context->projectData();
    for (const auto &entry : rule.actions) {
        const auto action = entry.toObject();
        const auto kind = action.value(QStringLiteral("kind")).toString();
        const auto target = action.value(QStringLiteral("target")).toString();
        if (kind == AutomationActionKind::TriggerButton) {
            if (auto *button = dynamic_cast<PushButtonWidget *>(m_context->registeredWidget(target)))
                button->triggerProgrammatically();
            continue;
        }
        if (kind == AutomationActionKind::SendCommand) {
            const auto cmd = encodeAutomationCommandSpec(action.value(QStringLiteral("commandSpec")).toObject(),
                                                         m_context->frameTemplates());
            if (!cmd.command || !cmd.error.isEmpty()) {
                if (!m_context->isSelfCheck() && !cmd.error.isEmpty())
                    m_context->notify(tr("联动规则"), cmd.error, NotifyType::Warning);
                continue;
            }
            QString err;
            if (!m_context->sendFromAutomation(cmd, &err) && !err.isEmpty() && !m_context->lastWriteIsolated() &&
                !m_context->isSelfCheck()) {
                m_context->notify(tr("联动规则"), err, NotifyType::Warning);
            }
            continue;
        }
        const auto value = data->evaluateExpression(action.value(QStringLiteral("expression")).toString());
        if (!value.isValid())
            continue;
        if (kind == AutomationActionKind::SetParameter) {
            m_context->writeDataPointFromAutomation(target, value, nullptr);
        } else if (kind == AutomationActionKind::WritePoint)
            writePoint(target, value);
    }
}

void AutomationEngine::writePoint(const QString &target, const QVariant &value)
{
    const auto props = automationWriteProperties(findDataPoint(m_logic, target));
    if (props.isEmpty())
        return;
    QString error;
    if (!m_context->writeDataPointFromAutomation(target, value, &error) && !error.isEmpty()) {
        // When simulation write isolation is active, interceptWriteIfIsolated() already emits a throttled toast.
        if (!m_context->isSelfCheck() &&
            (!m_context->pointSimulator() || !m_context->pointSimulator()->shouldIsolateHardwareWrites()))
            m_context->notify(tr("联动规则"), error, NotifyType::Warning);
    }
}
} // namespace fhmi
