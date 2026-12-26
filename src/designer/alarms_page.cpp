#include "designer/alarms_page.h"
#include "core/expression.h"
#include "core/project_logic.h"
#include "designer/expression_trial.h"
#include "designer/project_logic_dialog.h"
#include "runtime/ui_helpers.h"
#include <FluentQtWidgets/StyleSheet.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <QtCore/QScopedValueRollback>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {
AlarmsPage::AlarmsPage(ProjectEdits edits, QWidget *parent) : QWidget(parent), m_edits(std::move(edits))
{
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    auto *bar = new QHBoxLayout;
    m_search = new FluentQt::LineEdit(this);
    m_search->setObjectName("alarmSearch");
    m_search->setPlaceholderText(tr("搜索报警名称、条件或文字"));
    m_search->setClearButtonEnabled(true);
    m_filterLevel = new FluentQt::ComboBox(this);
    m_filterLevel->setObjectName("alarmFilterLevel");
    m_filterLevel->addItems({tr("全部级别"), tr("级别 1"), tr("级别 2"), tr("级别 3")});
    m_filterAck = new FluentQt::ComboBox(this);
    m_filterAck->setObjectName("alarmFilterAck");
    m_filterAck->addItems({tr("全部确认方式"), tr("需要确认"), tr("无需确认")});
    m_filterIssues = new FluentQt::CheckBox(tr("仅看异常"), this);
    m_filterIssues->setObjectName("alarmsOnlyIssues");
    const auto padding = QStringLiteral("QCheckBox { padding-right: 10px; }");
    FluentQt::FluentStyleSheet::setCustomStyleSheet(m_filterIssues, padding, padding);
    bar->addWidget(m_search, 1);
    bar->addWidget(m_filterLevel);
    bar->addWidget(m_filterAck);
    bar->addWidget(m_filterIssues);
    box->addLayout(bar);
    auto *split = new QSplitter(this);
    auto *left = new QWidget(split);
    auto *list = new QVBoxLayout(left);
    list->setContentsMargins(0, 0, 0, 0);
    auto *table = new FluentQt::TableWidget(left);
    m_table = table;
    table->setObjectName("projectAlarms");
    configureTablePanel(table, 34);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setColumnCount(5);
    table->setHorizontalHeaderLabels({tr("名称"), tr("触发条件"), tr("级别"), tr("需要确认"), tr("报警文字")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    table->setColumnWidth(0, 140);
    table->setColumnWidth(1, 240);
    table->setColumnWidth(2, 68);
    table->setColumnWidth(3, 88);
    list->addWidget(table, 1);
    auto *actions = new QHBoxLayout;
    auto *add = new FluentQt::PushButton(tr("添加"), left);
    add->setObjectName("addAlarm");
    auto *remove = new FluentQt::PushButton(tr("删除所选"), left);
    remove->setObjectName("removeAlarm");
    actions->addWidget(add);
    actions->addWidget(remove);
    actions->addStretch();
    list->addLayout(actions);
    split->addWidget(left);
    auto *scroll = new FluentQt::ScrollArea(split);
    scroll->enableTransparentBackground();
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    m_detail = new QWidget(scroll);
    scroll->setWidget(m_detail);
    auto *right = new QVBoxLayout(m_detail);
    auto *form = new QFormLayout;
    m_name = new FluentQt::LineEdit(m_detail);
    m_name->setObjectName("alarmId");
    m_condition = new FluentQt::LineEdit(m_detail);
    m_condition->setObjectName("alarmCondition");
    m_clearCondition = new FluentQt::LineEdit(m_detail);
    m_clearCondition->setObjectName("alarmClearCondition");
    m_clearCondition->setPlaceholderText(tr("留空则触发条件不成立即恢复"));
    m_raiseDelay = new FluentQt::SpinBox(m_detail);
    m_raiseDelay->setObjectName("alarmRaiseDelay");
    m_raiseDelay->setRange(0, 3600000);
    m_raiseDelay->setSingleStep(100);
    m_raiseDelay->setSuffix(QStringLiteral(" ms"));
    m_clearDelay = new FluentQt::SpinBox(m_detail);
    m_clearDelay->setObjectName("alarmClearDelay");
    m_clearDelay->setRange(0, 3600000);
    m_clearDelay->setSingleStep(100);
    m_clearDelay->setSuffix(QStringLiteral(" ms"));
    m_level = new FluentQt::SpinBox(m_detail);
    m_level->setObjectName("alarmLevel");
    m_level->setRange(1, 3);
    m_ack = new FluentQt::CheckBox(tr("需要确认"), m_detail);
    m_text = new FluentQt::LineEdit(m_detail);
    m_text->setObjectName("alarmText");
    form->addRow(tr("名称"), m_name);
    form->addRow(tr("触发条件"), m_condition);
    form->addRow(tr("恢复条件"), m_clearCondition);
    auto *threshold = new FluentQt::PushButton(tr("按阈值生成条件"), m_detail);
    form->addRow(threshold);
    form->addRow(tr("触发延时"), m_raiseDelay);
    form->addRow(tr("恢复延时"), m_clearDelay);
    form->addRow(tr("级别"), m_level);
    form->addRow(m_ack);
    form->addRow(tr("报警文字"), m_text);
    right->addLayout(form);
    m_problem = new FluentQt::CaptionLabel(m_detail);
    m_problem->setWordWrap(true);
    right->addWidget(m_problem);
    m_trial = new ExpressionTrial(m_detail);
    m_trial->setObjectName("alarmExpressionTrial");
    right->addWidget(m_trial);
    right->addWidget(new FluentQt::StrongBodyLabel(tr("引用的数据点"), m_detail));
    m_links = new FluentQt::ListWidget(m_detail);
    right->addWidget(m_links, 1);
    split->addWidget(scroll);
    split->setSizes({620, 400});
    box->addWidget(split, 1);
    m_sound = new FluentQt::CheckBox(tr("活动报警声音提醒（确认或消音后停止）"), this);
    m_sound->setObjectName("alarmSound");
    box->addWidget(m_sound);

    connect(m_search, &QLineEdit::textChanged, this, &AlarmsPage::filter);
    for (auto *combo : {m_filterAck, m_filterLevel})
        connect(combo, &FluentQt::ComboBox::currentIndexChanged, this, &AlarmsPage::filter);
    connect(m_filterIssues, &QCheckBox::toggled, this, &AlarmsPage::filter);
    connect(table, &QTableWidget::itemSelectionChanged, this, &AlarmsPage::details);
    connect(add, &QPushButton::clicked, this, [this] {
        QString id;
        m_edits.change([&](Project &p) {
            auto alarms = p.logic.value("alarms").toArray();
            QStringList used;
            for (const auto &value : alarms)
                used << value.toObject().value("id").toString();
            id = nextPointName("Alarm", used);
            alarms.append(QJsonObject{{"id", id}, {"condition", "False"}, {"level", 2}, {"ackRequired", true}});
            p.logic.insert("alarms", alarms);
        });
        selectAlarm(id, "id");
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        m_edits.change([&](Project &p) {
            auto alarms = p.logic.value("alarms").toArray();
            const int row = logicRow(alarms, "id", m_key);
            if (row >= 0) {
                alarms.removeAt(row);
                p.logic.insert("alarms", alarms);
            }
        });
    });
    connect(m_name, &QLineEdit::editingFinished, this, [this] {
        if (m_loading || m_key.isEmpty())
            return;
        const auto name = m_name->text().trimmed();
        if (name == m_key)
            return;
        if (name.isEmpty() || logicRow(m_view.logic.value("alarms").toArray(), "id", name) >= 0) {
            m_name->setText(m_key);
            m_problem->setText(tr("报警名称不能为空或重复"));
            return;
        }
        write("id", name, false);
        selectAlarm(name);
    });
    connect(m_condition, &QLineEdit::textChanged, this, [this](const QString &v) { write("condition", v, true); });
    connect(m_clearCondition, &QLineEdit::textChanged, this, [this](const QString &v) {
        write("clearCondition", v.trimmed().isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(v), true);
    });
    connect(m_raiseDelay, &QSpinBox::valueChanged, this, [this](int v) {
        write("raiseDelayMs", v > 0 ? QJsonValue(v) : QJsonValue(QJsonValue::Undefined), true);
    });
    connect(m_clearDelay, &QSpinBox::valueChanged, this, [this](int v) {
        write("clearDelayMs", v > 0 ? QJsonValue(v) : QJsonValue(QJsonValue::Undefined), true);
    });
    connect(m_text, &QLineEdit::textChanged, this, [this](const QString &v) { write("text", v, true); });
    connect(m_level, &QSpinBox::valueChanged, this, [this](int v) { write("level", v, true); });
    connect(m_ack, &QCheckBox::toggled, this, [this](bool on) { write("ackRequired", on, false); });
    connect(m_sound, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_loading)
            m_edits.change([&](Project &p) { p.logic.insert("soundEnabled", on); });
    });
    connect(threshold, &QPushButton::clicked, this, [this] {
        const auto result = editThresholdAlarmConditions(dataPointNames(m_view.logic), window());
        if (!result.accepted || m_key.isEmpty())
            return;
        m_edits.change([&](Project &p) {
            editLogicEntry(p, "alarms", "id", m_key, [&](QJsonObject &a) {
                a.insert("condition", result.condition);
                if (result.clearCondition.trimmed().isEmpty())
                    a.remove("clearCondition");
                else
                    a.insert("clearCondition", result.clearCondition);
            });
        });
    });
    const auto follow = [this](QListWidgetItem *item) { emit pointRequested(item->text()); };
    connect(m_links, &QListWidget::itemClicked, this, follow);
    connect(m_links, &QListWidget::itemActivated, this, follow);
}

void AlarmsPage::write(const QString &field, const QJsonValue &value, bool merge)
{
    if (m_loading || m_key.isEmpty())
        return;
    m_edits.change(
        [&](Project &p) {
            editLogicEntry(p, "alarms", "id", m_key, [&](QJsonObject &a) {
                if (value.isUndefined())
                    a.remove(field);
                else
                    a.insert(field, value);
            });
        },
        merge ? QStringLiteral("alarm/%1/%2").arg(m_key, field) : QString());
}

void AlarmsPage::refresh(const Project &project, const QList<ProjectIssue> &issues)
{
    QHash<QString, QStringList> newProblems;
    for (const auto &issue : issues)
        if (issue.ownerKind == ProjectOwnerKind::Alarm)
            newProblems[issue.ownerKey] << issue.message;
    const bool alarmsChanged = !m_initialized || project.logic.value("alarms") != m_view.logic.value("alarms") ||
                               project.logic.value("soundEnabled") != m_view.logic.value("soundEnabled") ||
                               newProblems != m_problems;
    m_problems = std::move(newProblems);
    m_view = project;
    m_initialized = true;
    if (!alarmsChanged) {
        if (!m_key.isEmpty() && isVisible())
            m_trial->setExpression(m_condition->text(), m_view.logic);
        return;
    }
    {
        QScopedValueRollback guard(m_loading, true);
        m_sound->setChecked(project.logic.value("soundEnabled").toBool());
    }
    filter();
}

void AlarmsPage::filter()
{
    const auto alarms = m_view.logic.value("alarms").toArray();
    {
        QScopedValueRollback guard(m_loading, true);
        int row = 0, selected = -1;
        for (const auto &value : alarms) {
            const auto alarm = value.toObject();
            const auto id = alarm.value("id").toString();
            const auto condition = alarm.value("condition").toString();
            const auto clearCondition = alarm.value("clearCondition").toString();
            const auto text = alarm.value("text").toString();
            const int level = alarm.value("level").toInt(2);
            const bool ack = alarm.value("ackRequired").toBool(true);
            if ((m_filterIssues->isChecked() && !m_problems.contains(id)) ||
                (m_filterLevel->currentIndex() && level != m_filterLevel->currentIndex()) ||
                (m_filterAck->currentIndex() && ack != (m_filterAck->currentIndex() == 1)) ||
                !QStringList{id, condition, clearCondition, text}.join(u'\n').contains(m_search->text(), Qt::CaseInsensitive))
                continue;
            if (m_table->rowCount() <= row)
                m_table->insertRow(row);
            const QStringList cells{id, condition, QString::number(level), ack ? tr("是") : tr("否"), text};
            for (int col = 0; col < cells.size(); ++col) {
                auto *cell = m_table->item(row, col);
                if (!cell) {
                    cell = new QTableWidgetItem;
                    m_table->setItem(row, col, cell);
                }
                cell->setText(cells.at(col));
                cell->setToolTip(m_problems.value(id).join(u'\n'));
            }
            if (id == m_key)
                selected = row;
            ++row;
        }
        m_table->setRowCount(row);
        m_table->setCurrentCell(selected, 0);
    }
    details();
}

void AlarmsPage::details()
{
    if (m_loading)
        return;
    QScopedValueRollback guard(m_loading, true);
    const auto *cell = m_table->item(m_table->currentRow(), 0);
    const auto id = cell ? cell->text() : QString();
    const bool changed = id != m_key;
    m_key = id;
    m_detail->setEnabled(!id.isEmpty());
    const auto alarms = m_view.logic.value("alarms").toArray();
    const int row = logicRow(alarms, "id", id);
    const auto alarm = alarms.at(row).toObject();
    if ((changed || !m_name->hasFocus()) && m_name->text() != id)
        m_name->setText(id);
    const auto condition = alarm.value("condition").toString();
    const auto clearCondition = alarm.value("clearCondition").toString();
    const auto text = alarm.value("text").toString();
    if (m_condition->text() != condition)
        m_condition->setText(condition);
    if (m_clearCondition->text() != clearCondition)
        m_clearCondition->setText(clearCondition);
    if (m_text->text() != text)
        m_text->setText(text);
    m_raiseDelay->setValue(alarm.value("raiseDelayMs").toInt(0));
    m_clearDelay->setValue(alarm.value("clearDelayMs").toInt(0));
    m_level->setValue(alarm.value("level").toInt(2));
    m_ack->setChecked(alarm.value("ackRequired").toBool(true));
    m_problem->setText(m_problems.value(id).join(u'\n'));
    m_trial->setExpression(m_condition->text(), m_view.logic);
    auto dependencies = Expression::references(m_condition->text());
    if (!m_clearCondition->text().trimmed().isEmpty())
        dependencies.append(Expression::references(m_clearCondition->text()));
    dependencies.removeDuplicates();
    for (int i = 0; i < dependencies.size(); ++i) {
        if (auto *link = m_links->item(i))
            link->setText(dependencies.at(i));
        else
            m_links->addItem(dependencies.at(i));
    }
    while (m_links->count() > dependencies.size())
        delete m_links->takeItem(m_links->count() - 1);
}

void AlarmsPage::selectAlarm(const QString &id, const QString &slot)
{
    const auto find = [&] {
        for (int i = 0; i < m_table->rowCount(); ++i)
            if (m_table->item(i, 0)->text() == id)
                return i;
        return -1;
    };
    int row = find();
    if (row < 0) {
        m_search->clear();
        m_filterLevel->setCurrentIndex(0);
        m_filterAck->setCurrentIndex(0);
        m_filterIssues->setChecked(false);
        row = find();
    }
    if (row < 0)
        return;
    m_table->setCurrentCell(row, 0);
    if (!slot.isEmpty()) {
        QWidget *field = slot == u"id" ? m_name : m_condition;
        if (slot == u"clearCondition")
            field = m_clearCondition;
        else if (slot == u"raiseDelayMs")
            field = m_raiseDelay;
        else if (slot == u"clearDelayMs")
            field = m_clearDelay;
        else if (slot == u"level")
            field = m_level;
        else if (slot == u"ackRequired")
            field = m_ack;
        field->setFocus();
    }
}
} // namespace fhmi
