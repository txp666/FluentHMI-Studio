#pragma once
#include "core/project.h"
#include "core/project_diagnostics.h"
#include <QtCore/QAbstractTableModel>
#include <QtCore/QSortFilterProxyModel>

namespace fhmi {
enum PointMode
{
    DevicePoint,
    FormulaPoint,
    ParameterPoint
};
PointMode pointMode(const QJsonObject &point);
QString modeTitle(PointMode mode);

struct PointRow
{
    QString name, group, card, endpoint, resolvedCard, source, unit, search;
    QStringList problems;
    QJsonObject rawPoint;
    int references = 0;
    PointMode mode;
    bool badRoute = false;
    bool intrinsicBadRoute = false;
    bool matches(const QStringList &node) const;
};

class PointTableModel : public QAbstractTableModel
{
  public:
    using QAbstractTableModel::QAbstractTableModel;
    enum Column
    {
        Status,
        Name,
        Group,
        Mode,
        Route,
        Source,
        Unit,
        References,
        Columns
    };
    static constexpr auto MimeType = "application/x-fluenthmi-point-names";
    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : static_cast<int>(rows.size());
    }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : Columns; }
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    QStringList mimeTypes() const override { return {QString::fromLatin1(MimeType)}; }
    QMimeData *mimeData(const QModelIndexList &indexes) const override;
    QList<PointRow> rows;
    // Returns true when a structural reset requires restoring the selection by name.
    bool update(const Project &project, const QList<ProjectIssue> &issues, const QList<ProjectReference> &references);

  private:
    QJsonArray m_lastWidgets;
    QString m_lastParser;
};

class PointFilter : public QSortFilterProxyModel
{
  public:
    explicit PointFilter(PointTableModel *model);
    void filter(const QStringList &node, const QString &query, bool problems);

  protected:
    bool filterAcceptsRow(int row, const QModelIndex &) const override;

  private:
    PointTableModel *m_points;
    QStringList m_node;
    QString m_query;
    bool m_problems = false;
};
} // namespace fhmi
