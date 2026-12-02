#pragma once
#include "core/project_diagnostics.h"
#include "designer/project_edits.h"
#include <QtWidgets/QWidget>

class QLabel;
class QVBoxLayout;
class QPushButton;
class QCheckBox;
class QTreeWidget;
class QTreeWidgetItem;
class QTableView;
namespace FluentQt { class LineEdit; }
namespace fhmi {
class PointDetails;
class PointTableModel;
class PointFilter;
class DataPointsPage : public QWidget
{
    Q_OBJECT
  public:
    explicit DataPointsPage(ProjectEdits edits, QWidget *parent);
    void refresh(const Project &project, const QList<ProjectIssue> &issues, const QList<ProjectReference> &refs);
    void selectPoint(const QString &key, const QString &slot = {});
  signals:
    void navigate(ProjectOwnerKind kind, const QString &key, const QString &slot);
    void workspaceRequested(const QString &tab, const QString &id);

  private:
    void buildOverview(QVBoxLayout *layout);
    QWidget *buildNavigation();
    QWidget *buildTable();
    void updateTree();
    void updateFilter();
    void selectionChanged();
    QStringList selection() const;
    void selectNames(const QStringList &names, bool reveal);
    void addPoint(const QString &missing = {}, const QString &slot = {});
    void clonePoints();
    void deletePoints();
    void assignGroup(const QStringList &names, const QString &group);
    void manageGroup(bool rename);
    void updateIssues(const QList<ProjectIssue> &issues);
    void issueAction(bool create);
    ProjectEdits m_edits;
    Project m_view;
    QList<ProjectReference> m_refs;
    QList<ProjectIssue> m_issues;
    PointTableModel *m_model;
    PointFilter *m_proxy;
    PointDetails *m_details;
    QList<QLabel *> m_badges;
    QLabel *m_count;
    FluentQt::LineEdit *m_search;
    QCheckBox *m_onlyIssues;
    QPushButton *m_issueToggle, *m_goTo, *m_repair, *m_renameGroup, *m_removeGroup, *m_clone, *m_delete, *m_regroup;
    QWidget *m_issuePanel, *m_groupActions;
    QTreeWidget *m_tree, *m_issueList;
    QTableView *m_table;
    QStringList m_node;
    bool m_topology = false;
    bool m_refreshing = false;
};
} // namespace fhmi
