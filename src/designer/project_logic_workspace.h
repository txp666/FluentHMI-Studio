#pragma once

#include "core/project_diagnostics.h"
#include "designer/project_edits.h"
#include <QtWidgets/QWidget>

class QPushButton;
class QStackedWidget;
namespace FluentQt {
class SegmentedWidget;
}
namespace fhmi {
class AlarmsPage;
class AutomationRulesPage;
class DataPointsPage;
class FrameTemplateLibrary;
class TestSequencePage;

class ProjectLogicWorkspace : public QWidget
{
    Q_OBJECT
  public:
    ProjectLogicWorkspace(ProjectEdits edits, QWidget *parent);
    void open(const QString &tab, const QString &key = {});
    void refresh();
    void setFloating(bool floating);
    void commitPendingField();
  signals:
    void floatRequested();
    void canvasRequested(const QString &id);

  private:
    void navigate(ProjectOwnerKind kind, const QString &key, const QString &slot);
    void openRuntimePolicyDialog();
    ProjectEdits m_edits;
    Project m_view;
    bool m_initialized = false;
    bool m_rulesDirty = false;
    FluentQt::SegmentedWidget *m_tabs;
    QPushButton *m_policy;
    QPushButton *m_float;
    QStackedWidget *m_stack;
    DataPointsPage *m_points;
    AlarmsPage *m_alarms;
    FrameTemplateLibrary *m_frames;
    AutomationRulesPage *m_rules;
    TestSequencePage *m_sequences;
};
} // namespace fhmi
