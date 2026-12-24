#include "designer/point_table_model.h"
#include "core/binding.h"
#include "core/project_logic.h"
#include <QtCore/QJsonDocument>
#include <QtCore/QMimeData>
#include <QtWidgets/QApplication>
#include <QtWidgets/QStyle>

namespace fhmi {
PointMode pointMode(const QJsonObject &point)
{
    if (isProjectParameter(point))
        return ParameterPoint;
    return point.contains("expression") && !isDeviceDataPoint(point) ? FormulaPoint : DevicePoint;
}
QString modeTitle(PointMode mode)
{
    switch (mode) {
    case DevicePoint:
        return QObject::tr("设备数据");
    case FormulaPoint:
        return QObject::tr("计算表达式");
    case ParameterPoint:
        return QObject::tr("工程参数");
    }
    return {};
}
bool PointRow::matches(const QStringList &node) const
{
    const auto kind = node.value(0);
    if (kind == u"group")
        return group == node.value(1);
    if (kind == u"card")
        return mode == DevicePoint && (card.isEmpty() ? resolvedCard : card) == node.value(1) &&
               (node.size() < 3 || endpoint == node.at(2));
    if (kind == u"automatic")
        return mode == DevicePoint && card.isEmpty() && !badRoute;
    if (kind == u"unassigned")
        return mode == DevicePoint && badRoute;
    if (kind == u"formula")
        return mode == FormulaPoint;
    if (kind == u"parameter")
        return mode == ParameterPoint;
    return true;
}

QVariant PointTableModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};
    const auto &r = rows.at(index.row());
    if (role == Qt::UserRole)
        return r.name;
    if (role == Qt::ToolTipRole && !r.problems.isEmpty())
        return r.problems.join(u'\n');
    if (role == Qt::DecorationRole && index.column() == Status && !r.problems.isEmpty())
        return QApplication::style()->standardIcon(QStyle::SP_MessageBoxWarning);
    if (role != Qt::DisplayRole)
        return {};
    switch (index.column()) {
    case Status:
        return r.problems.isEmpty() ? tr("正常") : tr("异常");
    case Name:
        return r.name;
    case Group:
        return r.group;
    case Mode:
        return modeTitle(r.mode);
    case Route: {
        if (r.mode != DevicePoint)
            return {};
        auto route = r.card.isEmpty() ? tr("自动匹配连接") : r.card;
        if (r.card.isEmpty() && !r.resolvedCard.isEmpty())
            route += QStringLiteral(" · ") + r.resolvedCard;
        return r.endpoint.isEmpty() ? route : route + QStringLiteral(" / ") + r.endpoint;
    }
    case Source:
        return r.source;
    case Unit:
        return r.unit;
    case References:
        return r.references;
    }
    return {};
}

QVariant PointTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    const QStringList labels{tr("状态"),          tr("名称"),          tr("分类"), tr("取值方式"),
                             tr("连接 / 子通道"), tr("来源 / 表达式"), tr("单位"), tr("引用数")};
    return labels.value(section);
}

Qt::ItemFlags PointTableModel::flags(const QModelIndex &index) const
{
    return index.isValid() ? QAbstractTableModel::flags(index) | Qt::ItemIsDragEnabled : Qt::NoItemFlags;
}
QMimeData *PointTableModel::mimeData(const QModelIndexList &indexes) const
{
    QStringList names;
    QSet<int> included;
    for (const auto &index : indexes)
        if (index.isValid() && !included.contains(index.row())) {
            included.insert(index.row());
            names << rows.at(index.row()).name;
        }
    auto *mime = new QMimeData;
    mime->setData(MimeType, QJsonDocument(QJsonArray::fromStringList(names)).toJson(QJsonDocument::Compact));
    return mime;
}
bool PointTableModel::update(const Project &project, const QList<ProjectIssue> &issues,
                             const QList<ProjectReference> &references)
{
    QHash<QString, QStringList> problems;
    QHash<QString, int> counts;
    QSet<QString> badSources;
    for (const auto &issue : issues)
        if (issue.ownerKind == ProjectOwnerKind::DataPoint) {
            problems[issue.ownerKey] << issue.message;
            if (issue.code == u"point.source")
                badSources.insert(issue.ownerKey);
        }
    for (const auto &ref : references)
        ++counts[ref.target];
    const QString parser = project.parserType();
    const bool canReuse = !rows.isEmpty() && m_lastWidgets == project.widgets && m_lastParser == parser;
    QHash<QString, int> prevByName;
    if (canReuse) {
        prevByName.reserve(rows.size());
        for (int i = 0; i < rows.size(); ++i)
            prevByName.insert(rows.at(i).name, i);
    }
    m_lastWidgets = project.widgets;
    m_lastParser = parser;
    const auto pointsArray = project.logic.value("points").toArray();
    QList<PointRow> updated;
    updated.reserve(pointsArray.size());
    for (const auto &value : pointsArray) {
        const auto point = value.toObject();
        const auto name = point.value("name").toString();
        PointRow row;
        bool reused = false;
        if (canReuse) {
            const auto it = prevByName.constFind(name);
            if (it != prevByName.cend() && rows.at(it.value()).rawPoint == point) {
                row = rows.at(it.value());
                reused = true;
            }
        }
        if (!reused) {
            row.name = name;
            row.group = dataPointGroup(point);
            row.unit = point.value("unit").toString();
            row.mode = pointMode(point);
            row.rawPoint = point;
            const auto binding = point.value("binding").toObject();
            if (row.mode == DevicePoint) {
                row.card = binding.value("sourceCardId").toString();
                row.endpoint = binding.value("sourceEndpoint").toString();
                row.source = dataPointSourceText(binding);
                DataRoute resolved;
                const auto problem = dataPointSourceProblem(binding, project.widgets, parser,
                                                            ModbusParserChoice::OnConnect, &resolved);
                row.resolvedCard = resolved.connectionId;
                if (row.endpoint.isEmpty())
                    row.endpoint = resolved.endpoint;
                row.intrinsicBadRoute = !problem.isEmpty() || row.resolvedCard.isEmpty();
            } else {
                row.source = row.mode == FormulaPoint ? point.value("expression").toString()
                                                      : displayString(point.value("initialValue").toVariant());
            }
            row.search = QStringList{row.name,     row.group,
                                     row.card,     row.resolvedCard,
                                     row.endpoint, row.source,
                                     row.unit,     QString::fromUtf8(QJsonDocument(binding).toJson(QJsonDocument::Compact))}
                             .join(u'\n');
        }
        row.references = counts.value(row.name);
        row.problems = problems.value(row.name);
        row.badRoute = (row.mode == DevicePoint) && (badSources.contains(row.name) || row.intrinsicBadRoute);
        updated.append(std::move(row));
    }
    int first = 0;
    int oldEnd = int(rows.size()), newEnd = int(updated.size());
    while (first < oldEnd && first < newEnd && rows.at(first).name == updated.at(first).name)
        ++first;
    while (oldEnd > first && newEnd > first && rows.at(oldEnd - 1).name == updated.at(newEnd - 1).name) {
        --oldEnd;
        --newEnd;
    }
    if (oldEnd == first && newEnd > first) {
        beginInsertRows({}, first, newEnd - 1);
        for (int i = first; i < newEnd; ++i)
            rows.insert(i, updated.at(i));
        endInsertRows();
    } else if (oldEnd > first && newEnd == first) {
        beginRemoveRows({}, first, oldEnd - 1);
        rows.remove(first, oldEnd - first);
        endRemoveRows();
    } else if (oldEnd != newEnd || oldEnd - first > 1) {
        // Multiple disjoint edits or a reordered project have no positional identity.
        beginResetModel();
        rows = std::move(updated);
        endResetModel();
        return true;
    }
    for (int i = 0; i < rows.size(); ++i) {
        const auto &a = rows.at(i);
        const auto &b = updated.at(i);
        if (a.search == b.search && a.references == b.references && a.problems == b.problems && a.mode == b.mode &&
            a.badRoute == b.badRoute) {
            rows[i].rawPoint = b.rawPoint;
            rows[i].intrinsicBadRoute = b.intrinsicBadRoute;
            continue;
        }
        rows[i] = b;
        emit dataChanged(index(i, 0), index(i, Columns - 1));
    }
    return false;
}

PointFilter::PointFilter(PointTableModel *model) : QSortFilterProxyModel(model), m_points(model)
{
    setSourceModel(model);
}
void PointFilter::filter(const QStringList &node, const QString &query, bool problems)
{
    if (m_node == node && m_query == query && m_problems == problems)
        return;
    beginFilterChange();
    m_node = node;
    m_query = query;
    m_problems = problems;
    endFilterChange(Direction::Rows);
}
bool PointFilter::filterAcceptsRow(int row, const QModelIndex &) const
{
    const auto &point = m_points->rows.at(row);
    return point.matches(m_node) && (!m_problems || !point.problems.isEmpty()) &&
           point.search.contains(m_query, Qt::CaseInsensitive);
}
} // namespace fhmi
