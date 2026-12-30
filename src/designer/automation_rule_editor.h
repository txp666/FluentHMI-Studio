#pragma once
#include "designer/project_edits.h"
#include <QtCore/QJsonObject>
#include <QtWidgets/QWidget>
#include <optional>

class QFormLayout;
class QLabel;
class QPushButton;
namespace FluentQt {
class LineEdit;
class TableWidget;
}
namespace fhmi {
QString summarizeAutomationCommandSpec(const QJsonObject &spec);
std::optional<QJsonObject> editAutomationCommandSpec(const QJsonObject &initialSpec, const Project &draft,
                                                     QWidget *parent = nullptr);

class AutomationRulesPage : public QWidget
{
  public:
    AutomationRulesPage(ProjectEdits edits, QWidget *parent);
    void refresh();
    void refresh(const Project &project);
    void selectRule(const QString &nameOrId, const QString &slot = {});
  private:
    void edit(const QString &key, const QString &slot = {});
    void move(int delta);
    QString selectedKey() const;
    void showDetails();
    ProjectEdits m_edits;
    FluentQt::LineEdit *m_search;
    FluentQt::TableWidget *m_table;
    QFormLayout *m_fields;
    QLabel *m_heading, *m_trigger, *m_scope, *m_actions, *m_problem;
    QPushButton *m_configure;
};
} // namespace fhmi
