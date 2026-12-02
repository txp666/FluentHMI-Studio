#include "runtime/automation_engine.h"

#include "core/expression.h"
#include "core/project_logic.h"
#include "runtime/runtime_context.h"
#include "runtime/widgets/basic_widgets.h"
#include "runtime/widgets/container_widgets.h"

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
    // Final actions can still trigger synchronous edges. Timers and navigation are already disarmed.
    m_state = State::Stopping;
    for (const auto &rule : std::as_const(m_rules))
        if (rule.timer)
            rule.timer->stop();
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
        const auto value = data->evaluateExpression(action.value(QStringLiteral("expression")).toString());
        if (!value.isValid())
            continue;
        if (kind == AutomationActionKind::SetParameter) {
            const auto text = value.typeId() == QMetaType::Bool
                                  ? (value.toBool() ? QStringLiteral("true") : QStringLiteral("false"))
                                  : dataPointCommandText(value);
            data->setParameter(target, text);
        } else if (kind == AutomationActionKind::WritePoint)
            writePoint(target, value);
    }
}

void AutomationEngine::writePoint(const QString &target, const QVariant &value)
{
    const auto props = automationWriteProperties(findDataPoint(m_logic, target));
    if (props.isEmpty())
        return;
    const bool s7 = props.contains(S7WritePoint);
    QString error;
    auto resolved = m_context->pointWriteProperties(props, s7 ? u"LineEdit" : u"PushButton", &error);
    if (!resolved) {
        m_context->notify(tr("联动规则"), error, NotifyType::Warning);
        return;
    }
    std::optional<QString> argument = dataPointCommandText(value);
    if (s7) {
        m_context->send(CommandEncoder::s7FromProperties(*resolved, argument));
        return;
    }
    const bool bit = CommandEncoder::modbusBit(*resolved) >= 0;
    if (bit || CommandEncoder::functionCode(resolved->value(QStringLiteral("mbFunc")).toString()) == 5) {
        const auto truth = bindingBoolean(value);
        if (!truth)
            return;
        if (bit) {
            resolved->insert(QStringLiteral("mbBitAction"),
                             *truth ? QStringLiteral("置位") : QStringLiteral("复位")); // i18n: value
            argument.reset(); // The bit action controls the read/modify/write operation.
        } else
            argument = QString::number(*truth);
    }
    m_context->send(CommandEncoder::modbusFromProperties(*resolved, argument));
}
} // namespace fhmi
