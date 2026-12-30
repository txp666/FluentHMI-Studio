#include "designer/project_logic_workspace.h"
#include "designer/alarms_page.h"
#include "designer/automation_rule_editor.h"
#include "designer/data_points_page.h"
#include "designer/project_frame_templates.h"
#include "designer/runtime_policy_dialog.h"
#include "designer/test_sequence_page.h"
#include "runtime/field_help.h"
#include "runtime/ui_helpers.h"
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Navigation/SegmentedWidget.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {
ProjectLogicWorkspace::ProjectLogicWorkspace(ProjectEdits edits, QWidget *parent)
    : QWidget(parent), m_edits(std::move(edits))
{
    setObjectName("projectLogicWorkspace");
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(16, 12, 16, 14);
    box->setSpacing(10);
    auto *bar = new QHBoxLayout;
    m_tabs = new FluentQt::SegmentedWidget(this);
    m_tabs->setObjectName("projectLogicTabs");
    m_tabs->addItem("points", tr("数据点"));
    m_tabs->addItem("alarms", tr("报警"));
    m_tabs->addItem("frames", tr("帧格式模板"));
    m_tabs->addItem("rules", tr("联动规则"));
    m_tabs->addItem("sequences", tr("测试序列"));
    bar->addWidget(m_tabs);
    bar->addStretch();
    bar->addWidget(createFieldHelpButton(FieldHelpTopic::ProjectLogic, this));
    m_policy = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Certificate), tr("交付与权限"), this);
    m_policy->setObjectName(QStringLiteral("openRuntimePolicyDialog"));
    bar->addWidget(m_policy);
    m_float = new FluentQt::PushButton(this);
    m_float->setObjectName("toggleProjectLogicWindow");
    setFloating(false);
    bar->addWidget(m_float);
    box->addLayout(bar);
    m_stack = new QStackedWidget(this);
    m_points = new DataPointsPage(m_edits, m_stack);
    m_alarms = new AlarmsPage(m_edits, m_stack);
    m_frames = createFrameTemplateLibrary(m_edits, m_stack);
    m_rules = new AutomationRulesPage(m_edits, m_stack);
    m_sequences = new TestSequencePage(m_edits, m_stack);
    m_stack->addWidget(m_points);
    m_stack->addWidget(m_alarms);
    m_stack->addWidget(m_frames);
    m_stack->addWidget(m_rules);
    m_stack->addWidget(m_sequences);
    box->addWidget(m_stack, 1);
    connect(m_policy, &QPushButton::clicked, this, &ProjectLogicWorkspace::openRuntimePolicyDialog);
    connect(m_float, &QPushButton::clicked, this, &ProjectLogicWorkspace::floatRequested);
    connect(m_points, &DataPointsPage::navigate, this, &ProjectLogicWorkspace::navigate);
    connect(m_points, &DataPointsPage::workspaceRequested, this, &ProjectLogicWorkspace::open);
    connect(m_alarms, &AlarmsPage::pointRequested, this, [this](const QString &id) { open("points", id); });
    connect(m_sequences, &TestSequencePage::pointRequested, this, [this](const QString &id) { open("points", id); });
    connect(m_sequences, &TestSequencePage::widgetRequested, this, &ProjectLogicWorkspace::canvasRequested);
    connect(m_tabs, &FluentQt::SegmentedWidget::currentItemChanged, this, [this](const QString &key) {
        const QStringList keys{"points", "alarms", "frames", "rules", "sequences"};
        m_stack->setCurrentIndex(int(keys.indexOf(key)));
        if (m_stack->currentWidget() == m_rules && m_rulesDirty) {
            m_rulesDirty = false;
            m_rules->refresh(m_view);
        }
    });
    m_tabs->setCurrentItem("points");
    refresh();
}
void ProjectLogicWorkspace::refresh()
{
    const auto project = m_edits.read();
    const bool widgets = !m_initialized || project.widgets != m_view.widgets;
    const bool logic = !m_initialized || project.logic != m_view.logic;
    const bool frames = !m_initialized || project.frameTemplates != m_view.frameTemplates;
    const bool rules = !m_initialized || project.logic.value("rules") != m_view.logic.value("rules") ||
                       project.logic.value("points") != m_view.logic.value("points") || project.serial != m_view.serial;
    const bool context = widgets || logic || frames || project.serial != m_view.serial ||
                         project.filePath != m_view.filePath || project.enumTables != m_view.enumTables;
    m_view = project;
    m_initialized = true;
    if (context) {
        const auto inspection = inspectProject(project);
        m_points->refresh(project, inspection.issues, inspection.references);
        m_alarms->refresh(project, inspection.issues);
        m_sequences->refresh(project, inspection.issues);
    }
    if (frames)
        m_frames->refresh();
    if (rules || widgets) {
        if (m_stack->currentWidget() == m_rules) {
            m_rulesDirty = false;
            m_rules->refresh(m_view);
        } else {
            m_rulesDirty = true;
        }
    }
}
void ProjectLogicWorkspace::navigate(ProjectOwnerKind kind, const QString &key, const QString &slot)
{
    switch (kind) {
    case ProjectOwnerKind::Widget:
        emit canvasRequested(key);
        break;
    case ProjectOwnerKind::DataPoint:
        m_tabs->setCurrentItem("points");
        m_points->selectPoint(key, slot);
        break;
    case ProjectOwnerKind::Alarm:
        m_tabs->setCurrentItem("alarms");
        m_alarms->selectAlarm(key, slot);
        break;
    case ProjectOwnerKind::Rule:
        m_tabs->setCurrentItem("rules");
        m_rules->selectRule(key, slot);
        break;
    case ProjectOwnerKind::TestSequence:
        m_tabs->setCurrentItem("sequences");
        m_sequences->selectSequence(key);
        break;
    }
}
void ProjectLogicWorkspace::open(const QString &tab, const QString &key)
{
    if (tab.isEmpty())
        return;
    m_tabs->setCurrentItem(tab);
    if (key.isEmpty())
        return;
    if (tab == u"points")
        m_points->selectPoint(key);
    if (tab == u"alarms")
        m_alarms->selectAlarm(key);
    if (tab == u"rules")
        m_rules->selectRule(key);
    if (tab == u"frames")
        m_frames->refresh(key);
    if (tab == u"sequences")
        m_sequences->selectSequence(key);
}
void ProjectLogicWorkspace::setFloating(bool floating)
{
    m_float->setText(floating ? tr("收回主窗口") : tr("独立窗口打开"));
}
void ProjectLogicWorkspace::openRuntimePolicyDialog()
{
    commitPendingField();
    const RuntimePolicy current = RuntimePolicy::fromJson(m_edits.read().runtimePolicy);
    RuntimePolicyDialog dialog(current, visibleWindow(this));
    if (dialog.exec() != QDialog::Accepted)
        return;
    const RuntimePolicy edited = dialog.policy();
    const QJsonObject json = edited.isDefault() ? QJsonObject{} : edited.toJson();
    m_edits.change([json](Project &project) { project.runtimePolicy = json; });
}
void ProjectLogicWorkspace::commitPendingField()
{
    auto *field = qobject_cast<QLineEdit *>(QApplication::focusWidget());
    if (field && isAncestorOf(field) &&
        (field->objectName() == u"pointName" || field->objectName() == u"alarmId" ||
         field->objectName() == u"pointGroup"))
        emit field->editingFinished();
    if (m_sequences)
        m_sequences->commitPendingField();
}
} // namespace fhmi
