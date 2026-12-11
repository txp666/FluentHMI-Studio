#pragma once
#include "core/project_diagnostics.h"
#include "designer/project_edits.h"
#include <QtWidgets/QWidget>

class QLabel;
class QFormLayout;
class QPushButton;
class QLineEdit;
class QCheckBox;
class QSpinBox;
class QListWidget;
class QStackedWidget;
namespace FluentQt {
class ComboBox;
class EditableComboBox;
}
namespace fhmi {
class DevicePointForm;
class ExpressionTrial;
class PointDetails : public QWidget
{
    Q_OBJECT
  public:
    PointDetails(ProjectEdits edits, QWidget *parent);
    void display(const Project &project, const QStringList &names, const QList<ProjectReference> &references);
    void focusField(const QString &slot);
  signals:
    void navigate(ProjectOwnerKind kind, const QString &key, const QString &slot);
    void migrateRequested();
    void renamed(const QString &key);
    void workspaceRequested(const QString &tab, const QString &id);

  private:
    QWidget *singlePanel();
    QWidget *batchPanel();
    void write(const QString &field, const QJsonValue &value, bool merge = true);
    void rename();
    void applyBatch();
    void showLinks(const Project &project, const QJsonObject &point, const QList<ProjectReference> &references);
    ProjectEdits m_edits;
    QStringList m_names, m_groups;
    bool m_loading = false;
    QLabel *m_heading, *m_problem;
    QFormLayout *m_detailsForm;
    QStackedWidget *m_panels, *m_types;
    QLineEdit *m_name, *m_unit, *m_formula, *m_initial, *m_batchUnit;
    FluentQt::EditableComboBox *m_group, *m_batchGroup;
    FluentQt::ComboBox *m_mode, *m_type, *m_decimals;
    QCheckBox *m_applyGroup, *m_applyUnit, *m_applyStale;
    QPushButton *m_batchRoute;
    QSpinBox *m_batchStale;
    DevicePointForm *m_device;
    ExpressionTrial *m_trial;
    QListWidget *m_links;
};
} // namespace fhmi
