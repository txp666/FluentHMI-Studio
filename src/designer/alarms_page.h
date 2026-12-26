#pragma once
#include "core/project_diagnostics.h"
#include "designer/project_edits.h"
#include <QtWidgets/QWidget>

class QLabel;
class QLineEdit;
class QCheckBox;
class QSpinBox;
class QListWidget;
class QTableWidget;
namespace FluentQt {
class ComboBox;
class LineEdit;
}
namespace fhmi {
class ExpressionTrial;
class AlarmsPage : public QWidget
{
    Q_OBJECT
  public:
    AlarmsPage(ProjectEdits edits, QWidget *parent);
    void refresh(const Project &project, const QList<ProjectIssue> &issues);
    void selectAlarm(const QString &id, const QString &slot = {});
  signals:
    void pointRequested(const QString &key);

  private:
    void filter();
    void details();
    void write(const QString &field, const QJsonValue &value, bool merge);
    ProjectEdits m_edits;
    Project m_view;
    QHash<QString, QStringList> m_problems;
    QString m_key;
    bool m_initialized = false;
    bool m_loading = false;
    QWidget *m_detail;
    QTableWidget *m_table;
    FluentQt::LineEdit *m_search;
    QLineEdit *m_name, *m_condition, *m_clearCondition, *m_text;
    FluentQt::ComboBox *m_filterLevel, *m_filterAck;
    QCheckBox *m_filterIssues, *m_ack, *m_sound;
    QSpinBox *m_level, *m_raiseDelay, *m_clearDelay;
    QLabel *m_problem;
    QListWidget *m_links;
    ExpressionTrial *m_trial;
};
} // namespace fhmi
