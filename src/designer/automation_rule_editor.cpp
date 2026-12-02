#include "designer/automation_rule_editor.h"

#include "core/project_logic.h"
#include "core/widget_rules.h"
#include "designer/project_logic_dialog.h"
#include "runtime/app_dialog.h"
#include "runtime/field_help.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <QtCore/QCoreApplication>
#include <QtCore/QPersistentModelIndex>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QUuid>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QStyle>
#include <algorithm>
#include <utility>

namespace fhmi {
namespace {
QString tr(const char *text) { return QCoreApplication::translate("fhmi", text); }

QString optionLabel(const QList<AutomationOption> &options, const QString &key)
{
    for (const auto &option : options)
        if (option.key == key)
            return tr(option.label);
    return key;
}

QPushButton *barButton(QHBoxLayout *bar, const QString &label, const QString &name)
{
    auto *button = new FluentQt::PushButton(label);
    button->setObjectName(name);
    bar->addWidget(button);
    return button;
}

struct PageChoice
{
    QJsonObject scope;
    QString label;
};

QList<PageChoice> pageChoices(const Project &project)
{
    QList<PageChoice> choices;
    visitWidgets(project.widgets, [&](const QJsonObject &widget) {
        if (widget.value(QStringLiteral("type")).toString() == u"TabWidget") {
            const auto id = widget.value(QStringLiteral("id")).toString();
            const auto props = widget.value(QStringLiteral("properties")).toObject();
            const auto names = tabNames(props.value(QStringLiteral("tabNames")).toString());
            for (int index = 0; index < names.size(); ++index)
                choices.append({{{QStringLiteral("tabWidgetId"), id}, {QStringLiteral("tabIndex"), index}},
                                tr("%1 · %2 (第 %3 页)").arg(id, names.at(index)).arg(index + 1)});
        }
        return true;
    });
    return choices;
}

QJsonObject ruleScope(const QJsonObject &rule)
{
    if (rule.value(QStringLiteral("tabWidgetId")).toString().isEmpty())
        return {};
    return {{QStringLiteral("tabWidgetId"), rule.value(QStringLiteral("tabWidgetId"))},
            {QStringLiteral("tabIndex"), rule.value(QStringLiteral("tabIndex"))}};
}

QString missingPage(const QJsonObject &scope)
{
    const auto id = scope.value(QStringLiteral("tabWidgetId")).toString();
    const int index = scope.value(QStringLiteral("tabIndex")).toInt(-1);
    return index < 0 ? tr("%1 · 页面已删除").arg(id) : tr("%1 · 第 %2 页（不存在）").arg(id).arg(index + 1);
}

class RuleDialog : public AppDialog
{
  public:
    RuleDialog(const Project &draft, int row, QWidget *parent);
    QJsonObject definition() const;

  private:
    void addAction(const QJsonObject &action);
    void showScope(const QJsonObject &scope);
    bool validateRule();
    const Project &m_draft;
    const int m_row;
    QJsonObject m_original;
    QList<PageChoice> m_pages;
    QHash<QString, QList<QPair<QString, QString>>> m_targets; // kind -> (ID, display label)
    QFormLayout *m_form;
    FluentQt::LineEdit *m_name;
    FluentQt::ComboBox *m_trigger;
    FluentQt::ComboBox *m_scope;
    FluentQt::SpinBox *m_interval;
    QLabel *m_conditionLabel;
    FluentQt::LineEdit *m_condition;
    FluentQt::TableWidget *m_actions;
    FluentQt::CaptionLabel *m_problem;
};

RuleDialog::RuleDialog(const Project &draft, int row, QWidget *parent)
    : AppDialog(tr("联动规则"), parent), m_draft(draft), m_row(row), m_pages(pageChoices(draft))
{
    setObjectName(QStringLiteral("automationRuleDialog"));
    setPreferredSize(QSize(760, 575));
    const auto rules = draft.logic.value(QStringLiteral("rules")).toArray();
    if (row >= 0) {
        m_original = rules.at(row).toObject();
    } else {
        QSet<QString> names;
        for (const auto &entry : rules)
            names.insert(entry.toObject().value(QStringLiteral("name")).toString().trimmed());
        int suffix = 1;
        QString name;
        do {
            name = tr("规则 %1").arg(suffix++);
        } while (names.contains(name));
        m_original = {
            {QStringLiteral("id"), QStringLiteral("rule_") + QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {QStringLiteral("name"), name},
            {QStringLiteral("trigger"), AutomationTrigger::Startup}};
    }
    for (const auto &entry : draft.logic.value(QStringLiteral("points")).toArray()) {
        const auto point = entry.toObject();
        const auto name = point.value(QStringLiteral("name")).toString();
        if (isProjectParameter(point))
            m_targets[AutomationActionKind::SetParameter].append({name, name});
        const auto props = automationWriteProperties(point);
        if (!props.isEmpty() && resolvePointWrite(props, draft.logic, draft.widgets, draft.parserType(), nullptr,
                                                  u"PushButton", ModbusParserChoice::OnConnect))
            m_targets[AutomationActionKind::WritePoint].append({name, name});
    }
    visitWidgets(draft.widgets, [&](const QJsonObject &widget) {
        if (widget.value(QStringLiteral("type")).toString() == u"PushButton") {
            const auto id = widget.value(QStringLiteral("id")).toString();
            const auto props = widget.value(QStringLiteral("properties")).toObject();
            const auto title =
                props.value(QStringLiteral("text")).toString(props.value(QStringLiteral("title")).toString());
            m_targets[AutomationActionKind::TriggerButton].append(
                {id, title.isEmpty() ? id : id + QStringLiteral(" · ") + title});
        }
        return true;
    });

    m_form = new QFormLayout;
    viewLayout()->addLayout(m_form);
    m_name = new FluentQt::LineEdit(this);
    m_name->setObjectName(QStringLiteral("automationRuleName"));
    m_name->setText(m_original.value(QStringLiteral("name")).toString());
    m_form->addRow(tr("名称"), m_name);
    m_trigger = new FluentQt::ComboBox(this);
    m_trigger->setObjectName(QStringLiteral("automationRuleTrigger"));
    for (const auto &option : AutomationTrigger::options())
        m_trigger->addItem(tr(option.label), {}, option.key);
    m_trigger->setCurrentIndex(m_trigger->findData(m_original.value(QStringLiteral("trigger")).toString()));
    m_form->addRow(tr("触发时机"), m_trigger);
    m_scope = new FluentQt::ComboBox(this);
    m_scope->setObjectName(QStringLiteral("automationRuleScope"));
    m_form->addRow(tr("页签范围"), m_scope);
    m_interval = new FluentQt::SpinBox(this);
    m_interval->setObjectName(QStringLiteral("automationRuleInterval"));
    m_interval->setRange(50, 86400000);
    m_interval->setValue(m_original.value(QStringLiteral("intervalMs")).toInt(1000));
    m_form->addRow(tr("执行周期(ms)"), m_interval);
    auto *conditionRow = new QHBoxLayout;
    m_condition = new FluentQt::LineEdit(this);
    m_condition->setObjectName(QStringLiteral("automationRuleCondition"));
    m_condition->setPlaceholderText(tr("如 T[\"温度\"] >= 55"));
    m_condition->setText(m_original.value(QStringLiteral("condition")).toString());
    conditionRow->addWidget(m_condition, 1);
    const auto names = dataPointNames(draft.logic);
    if (!names.isEmpty()) {
        auto *threshold = barButton(conditionRow, tr("按阈值生成…"), QStringLiteral("automationRuleThreshold"));
        connect(threshold, &QPushButton::clicked, this, [this, names] {
            const auto text = editThresholdCondition(names, this);
            if (!text.isEmpty())
                m_condition->setText(text);
        });
    }
    m_conditionLabel = new QLabel(this);
    m_form->addRow(m_conditionLabel, conditionRow);
    auto *heading = new QHBoxLayout;
    heading->addWidget(new FluentQt::BodyLabel(tr("执行动作"), this));
    heading->addStretch();
    heading->addWidget(createFieldHelpButton(FieldHelpTopic::AutomationRules, this));
    viewLayout()->addLayout(heading);
    m_actions = new FluentQt::TableWidget(this);
    m_actions->setObjectName(QStringLiteral("automationRuleActions"));
    configureTablePanel(m_actions, 42);
    m_actions->setColumnCount(3);
    m_actions->setHorizontalHeaderLabels({tr("动作类型"), tr("目标"), tr("表达式 / 参数")});
    m_actions->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    viewLayout()->addWidget(m_actions, 1);
    auto *bar = new QHBoxLayout;
    auto *add = barButton(bar, tr("添加动作"), QStringLiteral("addRuleAction"));
    auto *remove = barButton(bar, tr("删除动作"), QStringLiteral("removeRuleAction"));
    bar->addStretch();
    viewLayout()->addLayout(bar);
    m_problem = new FluentQt::CaptionLabel(this);
    m_problem->setObjectName(QStringLiteral("automationRuleProblem"));
    m_problem->setTextFormat(Qt::PlainText);
    m_problem->setWordWrap(true);
    viewLayout()->addWidget(m_problem);
    showScope(ruleScope(m_original));
    for (const auto &entry : m_original.value(QStringLiteral("actions")).toArray())
        addAction(entry.toObject());
    if (row < 0)
        addAction({});
    connect(add, &QPushButton::clicked, this, [this] {
        addAction({});
        validateRule();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        m_actions->removeRow(m_actions->currentRow());
        validateRule();
    });
    connect(m_name, &QLineEdit::textChanged, this, &RuleDialog::validateRule);
    connect(m_condition, &QLineEdit::textChanged, this, &RuleDialog::validateRule);
    connect(m_scope, &FluentQt::ComboBox::currentIndexChanged, this, &RuleDialog::validateRule);
    connect(m_trigger, &FluentQt::ComboBox::currentIndexChanged, this, [this] {
        showScope(m_scope->currentData().toJsonObject());
        validateRule();
    });
    connect(m_interval, &QSpinBox::valueChanged, this, &RuleDialog::validateRule);
    setValidator([this] { return validateRule(); });
    validateRule();
}

void RuleDialog::showScope(const QJsonObject &scope)
{
    const auto trigger = m_trigger->currentData().toString();
    const bool periodic = trigger == AutomationTrigger::Periodic;
    m_form->setRowVisible(m_scope, periodic || AutomationTrigger::isPage(trigger));
    m_form->setRowVisible(m_interval, periodic);
    m_conditionLabel->setText(AutomationTrigger::isEdge(trigger) ? tr("触发条件（必填）") : tr("触发条件（可选）"));
    const QSignalBlocker blocker(m_scope);
    m_scope->clear();
    if (!periodic && !AutomationTrigger::isPage(trigger))
        return;
    if (periodic)
        m_scope->addItem(tr("全部页面"), {}, QJsonObject{});
    for (const auto &page : m_pages)
        m_scope->addItem(page.label, {}, page.scope);
    if (!scope.isEmpty() && m_scope->findData(scope) < 0)
        m_scope->addItem(missingPage(scope), {}, scope);
    m_scope->setCurrentIndex(scope.isEmpty() ? 0 : m_scope->findData(scope));
}

void RuleDialog::addAction(const QJsonObject &action)
{
    const int row = m_actions->rowCount();
    m_actions->insertRow(row);
    auto *kind = new FluentQt::ComboBox(m_actions);
    kind->setAccessibleName(tr("动作类型"));
    QString defaultKind;
    for (const auto &option : AutomationActionKind::options()) {
        kind->addItem(tr(option.label), {}, option.key);
        if (defaultKind.isEmpty() && !m_targets.value(option.key).isEmpty())
            defaultKind = option.key;
    }
    kind->setCurrentIndex(std::max(0, kind->findData(action.value(QStringLiteral("kind")).toString(defaultKind))));
    auto *target = new FluentQt::ComboBox(m_actions);
    auto *expression = new FluentQt::LineEdit(m_actions);
    target->setAccessibleName(tr("目标"));
    expression->setAccessibleName(tr("表达式 / 参数"));
    setEditorTableCell(m_actions, row, 0, kind);
    setEditorTableCell(m_actions, row, 1, target);
    setEditorTableCell(m_actions, row, 2, expression);
    const auto populate = [this, kind, target, expression](const QString &selected, const QString &text) {
        const QSignalBlocker targetBlock(target), expressionBlock(expression);
        const auto key = kind->currentData().toString();
        target->clear();
        const auto choices = m_targets.value(key);
        for (const auto &choice : choices)
            target->addItem(choice.second, {}, choice.first);
        if (!selected.isEmpty() && target->findData(selected) < 0)
            target->addItem(tr("%1（不可用）").arg(selected), {}, selected);
        target->setCurrentIndex(selected.isEmpty() ? 0 : target->findData(selected));
        const bool takesValue = key != AutomationActionKind::TriggerButton;
        expression->setEnabled(takesValue);
        expression->setPlaceholderText(takesValue ? QStringLiteral("1") : QStringLiteral("—"));
        expression->setText(takesValue ? text : QString());
    };
    populate(action.value(QStringLiteral("target")).toString(),
             action.value(QStringLiteral("expression")).toString(QStringLiteral("1")));
    const QPersistentModelIndex index = m_actions->model()->index(row, 0);
    const auto edited = [this, index](int column) {
        if (index.isValid()) {
            m_actions->setCurrentCell(index.row(), column);
            validateRule();
        }
    };
    connect(kind, &FluentQt::ComboBox::currentIndexChanged, this, [populate, expression, edited] {
        populate({}, expression->text().isEmpty() ? QStringLiteral("1") : expression->text());
        edited(0);
    });
    connect(target, &FluentQt::ComboBox::currentIndexChanged, this, [edited] { edited(1); });
    connect(expression, &QLineEdit::textChanged, this, [edited] { edited(2); });
    m_actions->setCurrentCell(row, 0);
}

QJsonObject RuleDialog::definition() const
{
    auto rule = m_original;
    rule.insert(QStringLiteral("name"), m_name->text().trimmed());
    rule.insert(QStringLiteral("enabled"), rule.value(QStringLiteral("enabled")).toBool(true));
    const auto trigger = m_trigger->currentData().toString();
    rule.insert(QStringLiteral("trigger"), trigger);
    rule.insert(QStringLiteral("condition"), m_condition->text().trimmed());
    const auto scope = AutomationTrigger::isPage(trigger) || trigger == AutomationTrigger::Periodic
                           ? m_scope->currentData().toJsonObject()
                           : QJsonObject{};
    rule.insert(QStringLiteral("tabWidgetId"), scope.value(QStringLiteral("tabWidgetId")).toString());
    rule.insert(QStringLiteral("tabIndex"), scope.value(QStringLiteral("tabIndex")).toInt());
    rule.insert(QStringLiteral("intervalMs"), m_interval->value());
    QJsonArray actions;
    for (int row = 0; row < m_actions->rowCount(); ++row) {
        const auto kind =
            static_cast<FluentQt::ComboBox *>(editorTableCell(m_actions, row, 0))->currentData().toString();
        const auto target =
            static_cast<FluentQt::ComboBox *>(editorTableCell(m_actions, row, 1))->currentData().toString();
        QJsonObject action{{QStringLiteral("kind"), kind}, {QStringLiteral("target"), target}};
        if (kind != AutomationActionKind::TriggerButton)
            action.insert(QStringLiteral("expression"),
                          static_cast<QLineEdit *>(editorTableCell(m_actions, row, 2))->text().trimmed());
        actions.append(action);
    }
    rule.insert(QStringLiteral("actions"), actions);
    return rule;
}

bool RuleDialog::validateRule()
{
    const auto rule = definition();
    const auto rules = m_draft.logic.value(QStringLiteral("rules")).toArray();
    auto problem = automationRuleProblem(rule, m_draft.logic);
    for (qsizetype i = 0; problem.isEmpty() && i < rules.size(); ++i)
        if (i != m_row &&
            rules.at(i).toObject().value(QStringLiteral("name")).toString().trimmed() == m_name->text().trimmed())
            problem = tr("联动规则名称不能为空或重复");
    if (problem.isEmpty())
        problem = automationRuleWidgetProblem(rule, m_draft.logic, m_draft.widgets, m_draft.parserType());
    m_problem->setText(problem);
    yesButton()->setEnabled(problem.isEmpty());
    return problem.isEmpty();
}
} // namespace

AutomationRulesPage::AutomationRulesPage(Project *draft, std::function<void()> syncDraft, QWidget *parent)
    : QWidget(parent), m_draft(draft), m_syncDraft(std::move(syncDraft)), m_table(new FluentQt::TableWidget(this))
{
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    m_table->setObjectName(QStringLiteral("projectAutomationRules"));
    m_table->setColumnCount(6);
    m_table->setHorizontalHeaderLabels(
        {tr("启用"), tr("名称"), tr("触发时机"), tr("触发条件 / 范围"), tr("执行动作"), tr("配置")});
    configureTablePanel(m_table, 42);
    auto *header = m_table->horizontalHeader();
    header->setMinimumSectionSize(56);
    header->setSectionResizeMode(QHeaderView::Interactive);
    header->setSectionResizeMode(4, QHeaderView::Stretch);
    header->resizeSection(0, 62);
    header->resizeSection(1, 136);
    header->resizeSection(2, 118);
    header->resizeSection(3, 250);
    header->resizeSection(5, 92);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    box->addWidget(m_table, 1);
    auto *bar = new QHBoxLayout;
    auto *add = barButton(bar, tr("添加规则"), QStringLiteral("addAutomationRule"));
    auto *remove = barButton(bar, tr("删除规则"), QStringLiteral("removeAutomationRule"));
    bar->addStretch();
    box->addLayout(bar);
    connect(add, &QPushButton::clicked, this, [this] { edit(-1); });
    connect(remove, &QPushButton::clicked, this, [this] {
        const int row = m_table->currentRow();
        if (row < 0)
            return;
        auto rules = m_draft->logic.value(QStringLiteral("rules")).toArray();
        rules.removeAt(row);
        m_draft->logic.insert(QStringLiteral("rules"), rules);
        refresh();
    });
    refresh();
}

void AutomationRulesPage::refresh()
{
    const auto rules = m_draft->logic.value(QStringLiteral("rules")).toArray();
    const auto pages = pageChoices(*m_draft);
    m_table->setRowCount(0);
    m_table->setRowCount(rules.size());
    for (int row = 0; row < rules.size(); ++row) {
        const auto rule = rules.at(row).toObject();
        const auto trigger = rule.value(QStringLiteral("trigger")).toString();
        auto *enabled = new FluentQt::CheckBox(m_table);
        enabled->setAccessibleName(tr("启用"));
        enabled->setChecked(rule.value(QStringLiteral("enabled")).toBool(true));
        setEditorTableCell(m_table, row, 0, enabled, Qt::AlignCenter);
        connect(enabled, &QCheckBox::toggled, this, [this, row](bool checked) {
            auto rules = m_draft->logic.value(QStringLiteral("rules")).toArray();
            auto rule = rules.at(row).toObject();
            rule.insert(QStringLiteral("enabled"), checked);
            rules[row] = rule;
            m_draft->logic.insert(QStringLiteral("rules"), rules);
        });
        QStringList scope;
        if (trigger == AutomationTrigger::Periodic)
            scope << tr("%1 ms").arg(rule.value(QStringLiteral("intervalMs")).toInt(1000));
        if (AutomationTrigger::isPage(trigger) || trigger == AutomationTrigger::Periodic) {
            const auto selected = ruleScope(rule);
            QString label = selected.isEmpty() ? tr("全部页面") : missingPage(selected);
            for (const auto &page : pages)
                if (page.scope == selected)
                    label = page.label;
            scope << label;
        }
        const auto condition = rule.value(QStringLiteral("condition")).toString();
        if (!condition.isEmpty())
            scope << condition;
        QStringList actions;
        for (const auto &entry : rule.value(QStringLiteral("actions")).toArray()) {
            const auto action = entry.toObject();
            actions << optionLabel(AutomationActionKind::options(), action.value(QStringLiteral("kind")).toString()) +
                           u' ' + action.value(QStringLiteral("target")).toString();
        }
        const QStringList cells{rule.value(QStringLiteral("name")).toString(),
                                optionLabel(AutomationTrigger::options(), trigger), scope.join(QStringLiteral(" · ")),
                                actions.join(QStringLiteral(" → "))};
        for (int i = 0; i < cells.size(); ++i) {
            auto *item = new QTableWidgetItem(cells.at(i));
            item->setToolTip(item->text());
            m_table->setItem(row, i + 1, item);
        }
        auto problem = automationRuleProblem(rule, m_draft->logic);
        if (problem.isEmpty())
            problem = automationRuleWidgetProblem(rule, m_draft->logic, m_draft->widgets, m_draft->parserType());
        if (!problem.isEmpty()) {
            auto *name = m_table->item(row, 1);
            name->setIcon(style()->standardIcon(QStyle::SP_MessageBoxWarning));
            name->setToolTip(problem);
        }
        auto *configure = new FluentQt::PushButton(tr("配置…"), m_table);
        setEditorTableCell(m_table, row, 5, configure);
        connect(configure, &QPushButton::clicked, this, [this, row] { edit(row); });
    }
}

void AutomationRulesPage::edit(int row)
{
    m_syncDraft();
    RuleDialog dialog(*m_draft, row, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    auto rules = m_draft->logic.value(QStringLiteral("rules")).toArray();
    if (row < 0) {
        row = rules.size();
        rules.append(dialog.definition());
    } else {
        rules[row] = dialog.definition();
    }
    m_draft->logic.insert(QStringLiteral("rules"), rules);
    refresh();
    m_table->setCurrentCell(row, 1);
}
} // namespace fhmi
