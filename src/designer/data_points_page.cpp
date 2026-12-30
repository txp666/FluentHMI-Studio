#include "designer/data_points_page.h"
#include "core/binding.h"
#include "core/project_logic.h"
#include "core/project_route_migration.h"
#include "designer/point_details.h"
#include "designer/dbc_point_import_dialog.h"
#include "designer/modbus_point_import_dialog.h"
#include "designer/opcua_browser_dialog.h"
#include "designer/route_migration_dialog.h"
#include "designer/point_table_model.h"
#include "designer/reference_impact_dialog.h"
#include "runtime/app_dialog.h"
#include "runtime/ui_helpers.h"
#include <FluentQtWidgets/StyleSheet.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Layout/FlowLayout.h>
#include <FluentQtWidgets/Widgets/Menu.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/InfoBadge.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <QtCore/QJsonDocument>
#include <QtCore/QMimeData>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSignalBlocker>
#include <QtGui/QDragEnterEvent>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {
namespace {
QPushButton *button(QLayout *bar, const QString &text, const QString &name)
{
    auto *b = new FluentQt::PushButton(text);
    b->setObjectName(name);
    bar->addWidget(b);
    return b;
}
class GroupTree : public FluentQt::TreeWidget
{
  public:
    using TreeWidget::TreeWidget;
    std::function<void(const QStringList &, const QString &)> assign;

    std::function<void(const QStringList &, const QStringList &, const QStringList &)> migrate;
    static constexpr auto ChannelMime = "application/x-fluenthmi-topology-channel";

  protected:
    QStringList mimeTypes() const override { return {ChannelMime, PointTableModel::MimeType}; }
    QMimeData *mimeData(const QList<QTreeWidgetItem *> &items) const override
    {
        const auto node = items.isEmpty() ? QStringList{} : items.first()->data(0, Qt::UserRole).toStringList();
        if (node.size() != 3 || node.first() != u"card")
            return nullptr;
        auto *mime = new QMimeData;
        mime->setData(ChannelMime, QJsonDocument(QJsonArray::fromStringList(node)).toJson(QJsonDocument::Compact));
        return mime;
    }
    Qt::DropActions supportedDropActions() const override { return Qt::CopyAction; }
    void dragEnterEvent(QDragEnterEvent *e) override
    {
        if (e->mimeData()->hasFormat(PointTableModel::MimeType) || e->mimeData()->hasFormat(ChannelMime))
            e->acceptProposedAction();
    }
    void dragMoveEvent(QDragMoveEvent *e) override
    {
        auto *item = itemAt(e->position().toPoint());
        const auto kind = item ? item->data(0, Qt::UserRole).toStringList().value(0) : QString();
        if ((kind == u"group" && e->mimeData()->hasFormat(PointTableModel::MimeType)) ||
            (kind == u"card" && (e->mimeData()->hasFormat(PointTableModel::MimeType) || e->mimeData()->hasFormat(ChannelMime))))
            e->acceptProposedAction();
        else
            e->ignore();
    }
    void dropEvent(QDropEvent *e) override
    {
        auto *item = itemAt(e->position().toPoint());
        const auto node = item ? item->data(0, Qt::UserRole).toStringList() : QStringList{};
        const auto *mime = e->mimeData();
        const bool points = mime->hasFormat(PointTableModel::MimeType);
        if ((!points && !mime->hasFormat(ChannelMime)) || (node.value(0) != u"card" && !(points && node.value(0) == u"group")))
            return;
        const auto payload = QJsonDocument::fromJson(mime->data(points ? PointTableModel::MimeType : ChannelMime)).array();
        QStringList ids;
        for (const auto &value : payload)
            ids.append(value.toString());
        if (ids.isEmpty())
            return;
        e->acceptProposedAction();
        if (node.first() == u"group")
            assign(ids, node.value(1));
        else if (points)
            migrate(ids, {}, node);
        else if (ids.size() == 3 && ids.first() == u"card" && ids != node)
            migrate({}, ids, node);
    }
};
std::optional<QString> requestGroup(QWidget *parent, const QString &title, const QStringList &groups,
                                    const QString &initial, bool allowEmpty)
{
    AppDialog dialog(title, parent->window());
    dialog.setPreferredSize({440, 240});
    auto *edit = new FluentQt::EditableComboBox(&dialog);
    edit->setObjectName("groupDialogValue");
    edit->addItem({});
    edit->addItems(groups);
    edit->setCurrentText(initial);
    edit->setPlaceholderText(allowEmpty ? QObject::tr("未分类") : QObject::tr("分类名称"));
    dialog.viewLayout()->addWidget(edit);
    dialog.setValidator([&] { return allowEmpty || !edit->currentText().trimmed().isEmpty(); });
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return edit->currentText().trimmed();
}
QString kindTitle(ProjectOwnerKind kind)
{
    switch (kind) {
    case ProjectOwnerKind::DataPoint:
        return QObject::tr("数据点");
    case ProjectOwnerKind::Widget:
        return QObject::tr("画布控件");
    case ProjectOwnerKind::Alarm:
        return QObject::tr("报警");
    case ProjectOwnerKind::Rule:
        return QObject::tr("联动规则");
    case ProjectOwnerKind::TestSequence:
        return QObject::tr("测试序列");
    }
    return {};
}
} // namespace
DataPointsPage::DataPointsPage(ProjectEdits edits, QWidget *parent)
    : QWidget(parent), m_edits(std::move(edits)), m_model(new PointTableModel(this)), m_proxy(new PointFilter(m_model))
{
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    buildOverview(box);
    auto *split = new QSplitter(this);
    split->setChildrenCollapsible(false);
    split->addWidget(buildNavigation());
    split->addWidget(buildTable());
    m_details = new PointDetails(m_edits, split);
    split->addWidget(m_details);
    split->setStretchFactor(1, 1);
    split->setSizes({240, 836, 330});
    box->addWidget(split, 1);
    connect(m_details, &PointDetails::migrateRequested, this, [this] {
        migratePointRoutes(m_edits, selection(), {}, {}, window());
    });
    connect(m_details, &PointDetails::navigate, this, &DataPointsPage::navigate);
    connect(m_details, &PointDetails::workspaceRequested, this, &DataPointsPage::workspaceRequested);
    connect(m_details, &PointDetails::renamed, this, [this](const QString &name) { selectNames({name}, true); });
}

void DataPointsPage::buildOverview(QVBoxLayout *box)
{
    auto *bar = new QHBoxLayout;
    for (const auto &title :
         {tr("总点数"), modeTitle(DevicePoint), modeTitle(FormulaPoint), modeTitle(ParameterPoint)}) {
        bar->addWidget(new FluentQt::BodyLabel(title, this));
        auto *badge = FluentQt::InfoBadge::info(0, this);
        badge->setAccessibleName(title);
        bar->addWidget(badge);
        m_badges.append(badge);
        bar->addSpacing(6);
    }
    bar->addStretch();
    m_issueToggle = button(bar, {}, "projectIssuesToggle");
    m_issueToggle->setCheckable(true);
    box->addLayout(bar);
    m_issuePanel = new QWidget(this);
    m_issuePanel->setObjectName("projectIssuesPanel");
    auto *layout = new QVBoxLayout(m_issuePanel);
    layout->setContentsMargins(0, 0, 0, 0);
    m_issueList = new FluentQt::TreeWidget(m_issuePanel);
    m_issueList->setObjectName("projectIssues");
    m_issueList->setHeaderLabels({tr("对象"), tr("待处理异常")});
    m_issueList->setColumnWidth(0, 180);
    m_issueList->header()->setStretchLastSection(true);
    m_issueList->setRootIsDecorated(false);
    m_issueList->setMaximumHeight(148);
    layout->addWidget(m_issueList);
    auto *actions = new QHBoxLayout;
    m_goTo = button(actions, tr("定位到画布控件"), "revealIssueWidget");
    m_repair = button(actions, tr("以此名称补建数据点"), "createMissingPoint");
    actions->addStretch();
    layout->addLayout(actions);
    box->addWidget(m_issuePanel);
    m_issuePanel->hide();
    connect(m_issueToggle, &QPushButton::toggled, m_issuePanel, &QWidget::setVisible);
    connect(m_goTo, &QPushButton::clicked, this, [this] { issueAction(false); });
    connect(m_repair, &QPushButton::clicked, this, [this] { issueAction(true); });
    connect(m_issueList, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        const bool widget =
            item && m_issues.value(m_issueList->indexOfTopLevelItem(item)).ownerKind == ProjectOwnerKind::Widget;
        m_goTo->setVisible(widget);
        m_repair->setVisible(widget && m_issues.value(m_issueList->indexOfTopLevelItem(item)).code == u"point.missing");
    });
    const auto follow = [this](QTreeWidgetItem *item) {
        const auto issue = m_issues.value(m_issueList->indexOfTopLevelItem(item));
        if (issue.ownerKind != ProjectOwnerKind::Widget)
            emit navigate(issue.ownerKind, issue.ownerKey, issue.slot);
    };
    connect(m_issueList, &QTreeWidget::itemClicked, this, follow);
    connect(m_issueList, &QTreeWidget::itemActivated, this, follow);
}

QWidget *DataPointsPage::buildNavigation()
{
    auto *pane = new QWidget(this);
    auto *box = new QVBoxLayout(pane);
    box->setContentsMargins(0, 0, 0, 0);
    auto *modes = new FluentQt::ComboBox(pane);
    modes->setObjectName("pointNavigationMode");
    modes->addItems({tr("按业务分类"), tr("按通信拓扑")});
    box->addWidget(modes);
    auto *tree = new GroupTree(pane);
    m_tree = tree;
    tree->setObjectName("pointGroups");
    tree->setHeaderHidden(true);
    tree->header()->setStretchLastSection(false);
    tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    tree->setTextElideMode(Qt::ElideNone);
    tree->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    tree->setAcceptDrops(true);
    tree->setDragDropMode(QAbstractItemView::DragDrop);
    tree->setDefaultDropAction(Qt::CopyAction);
    tree->migrate = [this](const QStringList &names, const QStringList &from, const QStringList &to) {
        if (!names.isEmpty() && std::none_of(names.cbegin(), names.cend(), [&](const auto &name) {
                return isDeviceDataPoint(findDataPoint(m_view.logic, name));
            }))
            return;
        migratePointRoutes(m_edits, names, from, to, window());
    };
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tree, &QWidget::customContextMenuRequested, this, [this, tree](const QPoint &pos) {
        auto *item = tree->itemAt(pos);
        const auto node = item ? item->data(0, Qt::UserRole).toStringList() : QStringList{};
        if (node.value(0) != u"card")
            return;
        tree->setCurrentItem(item);
        auto *menu = new FluentQt::RoundMenu(tree);
        menu->setObjectName("topologyRouteMenu");
        menu->setAttribute(Qt::WA_DeleteOnClose);
        auto *action = menu->addAction(tr("整组迁移连接/子通道…"));
        connect(action, &QAction::triggered, this, [this, node] { migratePointRoutes(m_edits, {}, node, {}, window()); });
        menu->exec(tree->viewport()->mapToGlobal(pos), true);
    });
    tree->assign = [this](const QStringList &names, const QString &group) { assignGroup(names, group); };
    box->addWidget(tree, 1);
    m_groupActions = new QWidget(pane);
    auto *actions = new QHBoxLayout(m_groupActions);
    actions->setContentsMargins(0, 0, 0, 0);
    auto *add = button(actions, tr("新建"), "newPointGroup");
    m_renameGroup = button(actions, tr("改名 / 合并"), "renamePointGroup");
    m_removeGroup = button(actions, tr("删除"), "deletePointGroup");
    box->addWidget(m_groupActions);
    connect(add, &QPushButton::clicked, this, [this] { manageGroup(false); });
    connect(m_renameGroup, &QPushButton::clicked, this, [this] { manageGroup(true); });
    connect(m_removeGroup, &QPushButton::clicked, this, [this] {
        const auto name = m_node.value(1);
        m_edits.change([&](Project &p) { renameDataPointGroup(&p, name, {}); });
    });
    connect(tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (!item)
            return;
        m_node = item->data(0, Qt::UserRole).toStringList();
        updateFilter();
    });
    connect(modes, &FluentQt::ComboBox::currentIndexChanged, this, [this](int mode) {
        m_topology = mode == 1;
        m_groupActions->setVisible(!m_topology);
        m_node.clear();
        updateTree();
        updateFilter();
    });
    return pane;
}

QWidget *DataPointsPage::buildTable()
{
    auto *pane = new QWidget(this);
    auto *box = new QVBoxLayout(pane);
    box->setContentsMargins(0, 0, 0, 0);
    auto *filter = new QHBoxLayout;
    m_search = new FluentQt::LineEdit(pane);
    m_search->setObjectName("pointSearch");
    m_search->setPlaceholderText(tr("搜索名称、连接、来源或单位"));
    m_search->setClearButtonEnabled(true);
    m_onlyIssues = new FluentQt::CheckBox(tr("仅看异常"), pane);
    m_onlyIssues->setObjectName("pointsOnlyIssues");
    const auto padding = QStringLiteral("QCheckBox { padding-right: 10px; }");
    FluentQt::FluentStyleSheet::setCustomStyleSheet(m_onlyIssues, padding, padding);
    filter->addWidget(m_search, 1);
    filter->addWidget(m_onlyIssues);
    box->addLayout(filter);
    auto *table = new FluentQt::TableView(pane);
    m_table = table;
    table->setObjectName("projectDataPoints");
    table->setModel(m_proxy);
    table->setSelectionBehavior(QTableView::SelectRows);
    table->setSelectionMode(QTableView::ExtendedSelection);
    table->setEditTriggers(QTableView::NoEditTriggers);
    table->setDragEnabled(true);
    table->setDragDropMode(QTableView::DragOnly);
    table->setDefaultDropAction(Qt::CopyAction);
    table->setBorderVisible(true);
    table->setShowGrid(false);
    table->verticalHeader()->hide();
    auto *header = table->horizontalHeader();
    header->setMinimumSectionSize(56);
    header->setSectionResizeMode(QHeaderView::Interactive);
    header->setSectionResizeMode(PointTableModel::Source, QHeaderView::Stretch);
    table->setColumnWidth(PointTableModel::Status, 68);
    table->setColumnWidth(PointTableModel::Name, 114);
    table->setColumnWidth(PointTableModel::Group, 74);
    table->setColumnWidth(PointTableModel::Mode, 112);
    table->setColumnWidth(PointTableModel::Route, 132);
    table->setColumnWidth(PointTableModel::Unit, 58);
    table->setColumnWidth(PointTableModel::References, 64);
    enableTableWordWrap(table, 32, TableWrapScope::VisibleRows);
    box->addWidget(table, 1);
    m_count = new FluentQt::CaptionLabel(pane);
    box->addWidget(m_count);
    auto *bar = new FluentQt::FlowLayout(0, 6, 4);
    bar->setObjectName("pointActions");
    auto *add = button(bar, tr("添加"), "addPoint");
    m_clone = button(bar, tr("复制所选"), "clonePoints");
    m_delete = button(bar, tr("删除所选"), "deletePoints");
    m_regroup = button(bar, tr("批量改分类…"), "assignPointGroup");
    auto *migrate = button(bar, tr("批量迁移通道…"), "migratePointRoutes");
    auto *import = button(bar, tr("从 DBC 批量导入…"), "importDbcPoints");
    connect(migrate, &QPushButton::clicked, this, [this] {
        const auto names = selection();
        const auto from = names.isEmpty() && m_node.value(0) == u"card" ? m_node : QStringList{};
        migratePointRoutes(m_edits, names, from, {}, window());
    });
    connect(import, &QPushButton::clicked, this, [this] {
        const auto preferred = m_node.value(0) == u"card" ? DataRoute{m_node.value(1), m_node.value(2)} : DataRoute{};
        const auto created = importDbcPoints(m_edits, preferred, window());
        if (!created.isEmpty())
            selectNames(created, true);
    });
    const auto preferredRoute = [this] {
        return m_node.value(0) == u"card" ? DataRoute{m_node.value(1), m_node.value(2)} : DataRoute{};
    };
    auto *importMap = button(bar, tr("导入 Modbus 点表…"), "importModbusPoints");
    connect(importMap, &QPushButton::clicked, this, [this, preferredRoute] {
        const auto names = importModbusPoints(m_edits, preferredRoute(), window());
        if (!names.isEmpty())
            selectNames(names, true);
    });
    auto *importOpcUa = button(bar, tr("从 OPC UA 浏览导入…"), "importOpcUaPoints");
    connect(importOpcUa, &QPushButton::clicked, this, [this, preferredRoute] {
        const QString preferredCard = preferredRoute().connectionId;
        auto *dialog = new OpcUaBrowserDialog(m_view, OpcUaBrowserDialog::Mode::BatchImportPoints, window(), preferredCard);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        QPointer<DataPointsPage> self(this);
        QPointer<OpcUaBrowserDialog> guard(dialog);
        if (dialog->exec() != QDialog::Accepted || !self || !guard)
            return;
        const QList<QJsonObject> imported = guard->selectedPointObjects();
        const QString group = guard->selectedGroup();
        if (imported.isEmpty())
            return;
        QStringList created;
        m_edits.change([&](Project &p) {
            if (!group.isEmpty())
                addDataPointGroup(p, group);
            auto points = p.logic.value("points").toArray();
            auto used = dataPointNames(p.logic);
            for (QJsonObject pt : imported) {
                QString name = pt.value("name").toString().trimmed();
                if (name.isEmpty())
                    name = QStringLiteral("OpcUaPoint");
                if (used.contains(name))
                    name = nextPointName(name, used);
                pt.insert("name", name);
                points.append(pt);
                used.append(name);
                created.append(name);
            }
            p.logic.insert("points", points);
        });
        if (!created.isEmpty())
            selectNames(created, true);
    });
    auto *exportMap = button(bar, tr("导出 Modbus 点表…"), "exportModbusPoints");
    connect(exportMap, &QPushButton::clicked, this, [this, preferredRoute] {
        exportModbusPoints(m_view, preferredRoute(), window());
    });
    box->addLayout(bar);
    connect(add, &QPushButton::clicked, this, [this] { addPoint(); });
    connect(m_clone, &QPushButton::clicked, this, &DataPointsPage::clonePoints);
    connect(m_delete, &QPushButton::clicked, this, &DataPointsPage::deletePoints);
    connect(m_regroup, &QPushButton::clicked, this, [this] {
        const auto names = selection();
        const auto group = requestGroup(this, tr("批量改分类…"), dataPointGroups(m_view.logic), {}, true);
        if (group)
            assignGroup(names, *group);
    });
    connect(m_search, &QLineEdit::textChanged, this, &DataPointsPage::updateFilter);
    connect(m_onlyIssues, &QCheckBox::toggled, this, &DataPointsPage::updateFilter);
    connect(table->selectionModel(), &QItemSelectionModel::selectionChanged, this, &DataPointsPage::selectionChanged);
    return pane;
}

void DataPointsPage::updateTree()
{
    const QSignalBlocker block(m_tree);
    QMap<QStringList, QTreeWidgetItem *> old;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        old.insert((*it)->data(0, Qt::UserRole).toStringList(), *it);
    QMap<QStringList, QPair<int, int>> counts;
    const auto count = [&](const QStringList &node, const PointRow &r) {
        auto &totals = counts[node];
        ++totals.first;
        totals.second += r.problems.size();
    };
    for (const auto &r : m_model->rows) {
        count({"all"}, r);
        count({"group", r.group}, r);
        if (r.mode == DevicePoint) {
            const auto card = r.card.isEmpty() ? r.resolvedCard : r.card;
            count({"card", card}, r);
            count({"card", card, r.endpoint}, r);
            if (r.badRoute)
                count({"unassigned"}, r);
            else if (r.card.isEmpty())
                count({"automatic"}, r);
        } else {
            count({r.mode == FormulaPoint ? "formula" : "parameter"}, r);
        }
    }
    QTreeWidgetItem *current = nullptr;
    QHash<QTreeWidgetItem *, int> nextIndex;
    const auto add = [&](QStringList node, QString title, QTreeWidgetItem *parent = nullptr) {
        if (!parent)
            parent = m_tree->invisibleRootItem();
        const int index = nextIndex[parent]++;
        auto *item = old.take(node);
        if (!item) {
            item = new QTreeWidgetItem;
            parent->insertChild(index, item);
            item->setData(0, Qt::UserRole, node);
            item->setExpanded(true);
        } else if (parent->indexOfChild(item) != index) {
            const bool expanded = item->isExpanded();
            parent->takeChild(parent->indexOfChild(item));
            parent->insertChild(index, item);
            item->setExpanded(expanded);
        }
        const auto total = counts.value(node);
        title += QStringLiteral(" (%1)").arg(total.first);
        if (total.second > 0)
            title += tr(" · %1 异常").arg(total.second);
        if (item->text(0) != title) {
            item->setText(0, title);
            item->setToolTip(0, title);
        }
        if (node == m_node)
            current = item;
        return item;
    };
    auto *all = add({"all"}, tr("全部"));
    if (!m_topology) {
        for (const auto &group : dataPointGroups(m_view.logic))
            add({"group", group}, group);
        add({"group", {}}, tr("未分类"));
    } else {
        visitWidgets(m_view.widgets, [&](const QJsonObject &widget) {
            const auto type = widget.value("type").toString();
            if (!isConnectionCard(type))
                return true;
            const auto id = widget.value("id").toString();
            auto *card = add({"card", id}, widgetLabel(widget));
            QHash<QString, QString> labels;
            for (const auto &endpoint : cardRouteEndpoints(widget, &labels))
                add({"card", id, endpoint}, labels.value(endpoint), card);
            // Keep unassigned and deleted endpoints reachable for a later group repair.
            for (auto it = counts.lowerBound({"card", id, {}}); it != counts.end(); ++it) {
                const auto &node = it.key();
                if (node.size() != 3 || node.at(1) != id || node.first() != u"card")
                    break;
                bool found = false;
                for (int i = 0; i < nextIndex.value(card); ++i)
                    found |= card->child(i)->data(0, Qt::UserRole).toStringList() == node;
                if (!found)
                    add(node, node.last().isEmpty() ? tr("未指定子通道") : node.last(), card);
            }
            return true;
        });
        add({"automatic"}, tr("自动匹配连接"));
        add({"unassigned"}, tr("待分配/异常连接"));
        add({"formula"}, modeTitle(FormulaPoint));
        add({"parameter"}, modeTitle(ParameterPoint));
    }
    // Remove children before parents; the tree owns both.
    while (!old.isEmpty()) {
        auto last = std::prev(old.end());
        delete last.value();
        old.erase(last);
    }
    auto *target = current ? current : all;
    if (m_tree->currentItem() != target)
        m_tree->setCurrentItem(target);
    m_node = m_tree->currentItem()->data(0, Qt::UserRole).toStringList();
}

void DataPointsPage::updateFilter()
{
    const bool group = m_node.value(0) == u"group" && !m_node.value(1).isEmpty();
    m_renameGroup->setEnabled(group);
    m_removeGroup->setEnabled(group);
    m_proxy->filter(m_node, m_search->text().trimmed(), m_onlyIssues->isChecked());
    selectionChanged();
}

QStringList DataPointsPage::selection() const
{
    QStringList names;
    auto rows = m_table->selectionModel()->selectedRows();
    std::sort(rows.begin(), rows.end(), [](const QModelIndex &a, const QModelIndex &b) { return a.row() < b.row(); });
    for (const auto &idx : rows)
        names << idx.data(Qt::UserRole).toString();
    return names;
}

void DataPointsPage::selectionChanged()
{
    if (m_refreshing)
        return;
    const auto names = selection();
    m_count->setText(
        tr("显示 %1 / 共 %2 项（已选 %3 项）").arg(m_proxy->rowCount()).arg(m_model->rowCount()).arg(names.size()));
    for (auto *b : {m_clone, m_delete, m_regroup})
        b->setEnabled(!names.isEmpty());
    m_details->display(m_view, names, m_refs);
}

void DataPointsPage::selectNames(const QStringList &names, bool reveal)
{
    QSet<QString> wanted(names.begin(), names.end());
    if (reveal) {
        for (const auto &r : m_model->rows) {
            if (wanted.contains(r.name) && (!r.matches(m_node) || (m_onlyIssues->isChecked() && r.problems.isEmpty()) ||
                                            !r.search.contains(m_search->text().trimmed(), Qt::CaseInsensitive))) {
                m_tree->setCurrentItem(m_tree->topLevelItem(0));
                m_search->clear();
                m_onlyIssues->setChecked(false);
                break;
            }
        }
    }
    QItemSelection selected;
    QModelIndex first;
    for (int i = 0; i < m_proxy->rowCount(); ++i) {
        const auto index = m_proxy->index(i, 0);
        if (wanted.contains(index.data(Qt::UserRole).toString())) {
            selected.select(index, m_proxy->index(i, PointTableModel::Columns - 1));
            if (!first.isValid())
                first = index;
        }
    }
    m_table->selectionModel()->select(selected, QItemSelectionModel::ClearAndSelect);
    m_table->selectionModel()->setCurrentIndex(first, QItemSelectionModel::NoUpdate);
    if (reveal && first.isValid())
        m_table->scrollTo(first);
    selectionChanged();
}
void DataPointsPage::selectPoint(const QString &key, const QString &slot)
{
    selectNames({key}, true);
    if (!slot.isEmpty() && selection().contains(key))
        m_details->focusField(slot);
}

void DataPointsPage::refresh(const Project &project, const QList<ProjectIssue> &issues,
                             const QList<ProjectReference> &refs)
{
    {
        QScopedValueRollback guard(m_refreshing, true);
        const auto previous = selection();
        m_view = project;
        m_refs = refs;
        updateIssues(issues);
        const bool reset = m_model->update(project, issues, refs);
        updateTree();
        updateFilter();
        if (reset)
            selectNames(previous, false);
        int modes[3] = {};
        for (const auto &r : m_model->rows)
            ++modes[r.mode];
        m_badges.first()->setText(QString::number(m_model->rowCount()));
        for (int i = 0; i < 3; ++i)
            m_badges.at(i + 1)->setText(QString::number(modes[i]));
    }
    selectionChanged();
}

void DataPointsPage::updateIssues(const QList<ProjectIssue> &issues)
{
    m_issueToggle->setText(tr("待处理异常 (%1)").arg(issues.size()));
    auto *selected = m_issueList->currentItem();
    const auto previous = selected ? selected->data(0, Qt::UserRole).toStringList() : QStringList{};
    m_issues = issues;
    while (m_issueList->topLevelItemCount() > issues.size())
        delete m_issueList->takeTopLevelItem(m_issueList->topLevelItemCount() - 1);
    int row = 0;
    QTreeWidgetItem *current = nullptr;
    for (const auto &issue : issues) {
        auto *item = m_issueList->topLevelItem(row++);
        if (!item)
            item = new QTreeWidgetItem(m_issueList);
        const QStringList id{QString::number(int(issue.ownerKind)), issue.ownerKey, issue.code, issue.slot,
                             issue.target};
        item->setData(0, Qt::UserRole, id);
        item->setText(0, issue.ownerKey);
        item->setText(1, issue.message);
        item->setToolTip(1, issue.message);
        if (id == previous)
            current = item;
    }
    m_issueList->setCurrentItem(current ? current : m_issueList->topLevelItem(0));
    const auto selectedRow = m_issueList->indexOfTopLevelItem(m_issueList->currentItem());
    const bool widget = selectedRow >= 0 && issues.at(selectedRow).ownerKind == ProjectOwnerKind::Widget;
    m_goTo->setVisible(widget);
    m_repair->setVisible(widget && issues.at(selectedRow).code == u"point.missing");
}

void DataPointsPage::issueAction(bool create)
{
    const int row = m_issueList->indexOfTopLevelItem(m_issueList->currentItem());
    if (row < 0)
        return;
    const auto issue = m_issues.at(row);
    if (create && issue.code == u"point.missing")
        addPoint(issue.target, issue.slot);
    else
        emit navigate(issue.ownerKind, issue.ownerKey, issue.slot);
}

void DataPointsPage::addPoint(const QString &missing, const QString &slot)
{
    QString name;
    m_edits.change([&](Project &p) {
        auto points = p.logic.value("points").toArray();
        const auto names = dataPointNames(p.logic);
        name = missing.isEmpty() ? nextPointName("Point", names) : missing;
        if (names.contains(name))
            return;
        QJsonObject point{{"name", name}};
        const auto kind = m_node.value(0);
        QJsonObject binding;
        if (!missing.isEmpty()) {
            if (slot == S7WritePoint || slot == OpcUaWritePoint || slot == McWritePoint || slot == ScpiWritePoint ||
                slot == PluginWritePoint || slot == AdsWritePoint || slot == ModbusWritePoint) {
                const QString mode = slot == S7WritePoint       ? ParseMode::S7
                                     : slot == OpcUaWritePoint  ? ParseMode::OpcUa
                                     : slot == McWritePoint     ? ParseMode::Mc
                                     : slot == ScpiWritePoint   ? ParseMode::Scpi
                                     : slot == PluginWritePoint ? ParseMode::Plugin
                                     : slot == AdsWritePoint    ? ParseMode::Ads
                                                                : ParseMode::Modbus;
                binding.insert("parseMode", mode);
                point.insert("binding", binding);
            } else {
                point.insert("initialValue", 0);
            }
        } else if (kind == u"parameter") {
            point.insert("initialValue", 0);
        } else if (kind == u"formula") {
            point.insert("expression", QStringLiteral("0"));
        } else {
            if (kind == u"card") {
                binding.insert("sourceCardId", m_node.value(1));
                if (m_node.size() == 3)
                    binding.insert("sourceEndpoint", m_node.at(2));
                visitWidgets(p.widgets, [&](const QJsonObject &w) {
                    if (w.value("id").toString() != m_node.value(1))
                        return true;
                    const QString type = w.value("type").toString();
                    if (type == u"CanConfigCard")
                        binding.insert("parseMode", ParseMode::CanField);
                    else if (type == u"S7ConfigCard")
                        binding.insert("parseMode", ParseMode::S7);
                    else if (type == u"OpcUaConfigCard")
                        binding.insert("parseMode", ParseMode::OpcUa);
                    else if (type == u"McConfigCard")
                        binding.insert("parseMode", ParseMode::Mc);
                    else if (type == u"ScpiConfigCard")
                        binding.insert("parseMode", ParseMode::Scpi);
                    else if (type == u"PluginConfigCard")
                        binding.insert("parseMode", ParseMode::Plugin);
                    else if (type == u"AdsConfigCard")
                        binding.insert("parseMode", ParseMode::Ads);
                    return false;
                });
            }
            point.insert("binding", binding);
        }
        if (kind == u"group" && !m_node.value(1).isEmpty())
            point.insert("group", m_node.at(1));
        points.append(point);
        p.logic.insert("points", points);
    });
    selectPoint(name, "name");
}

void DataPointsPage::clonePoints()
{
    const auto selected = selection();
    QStringList created;
    m_edits.change([&](Project &p) {
        auto points = p.logic.value("points").toArray();
        auto used = dataPointNames(p.logic);
        for (const auto &name : selected) {
            auto copy = findDataPoint(p.logic, name);
            if (copy.isEmpty())
                continue;
            const auto id = nextPointName(name, used);
            copy.insert("name", id);
            points.append(copy);
            used << id;
            created << id;
        }
        p.logic.insert("points", points);
    });
    selectNames(created, true);
}

void DataPointsPage::deletePoints()
{
    const auto names = selection();
    if (names.isEmpty())
        return;
    const auto latest = m_edits.read();
    auto targets = dataPointNames(latest.logic);
    for (const auto &name : names)
        targets.removeAll(name);
    QList<ReferenceRow> rows;
    for (const auto &ref : collectDataPointReferences(latest))
        if (names.contains(ref.target) &&
            !(ref.ownerKind == ProjectOwnerKind::DataPoint && names.contains(ref.ownerKey)))
            rows.append({kindTitle(ref.ownerKind), ref.target, ref.summary + QStringLiteral(" · ") + ref.slot});
    QString replacement;
    if (!rows.isEmpty()) {
        const auto decision = confirmPointDeletion(window(), rows, targets);
        if (!decision)
            return;
        replacement = *decision;
    }
    m_edits.change([&](Project &p) {
        if (!replacement.isEmpty() && findDataPoint(p.logic, replacement).isEmpty())
            return;
        auto points = p.logic.value("points").toArray();
        for (qsizetype i = points.size() - 1; i >= 0; --i)
            if (names.contains(points.at(i).toObject().value("name").toString()))
                points.removeAt(i);
        p.logic.insert("points", points);
        if (!replacement.isEmpty())
            for (const auto &name : names)
                replaceDataPointReferences(&p, name, replacement);
    });
}

void DataPointsPage::assignGroup(const QStringList &names, const QString &group)
{
    m_edits.change([&](Project &p) {
        addDataPointGroup(p, group);
        auto entries = p.logic.value("points").toArray();
        for (auto entry : entries) {
            auto point = entry.toObject();
            if (names.contains(point.value("name").toString())) {
                point.insert("group", group.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(group));
                entry = point;
            }
        }
        p.logic.insert("points", entries);
    });
}

void DataPointsPage::manageGroup(bool rename)
{
    const auto previous = rename ? m_node.value(1) : QString();
    const auto group = requestGroup(this, rename ? tr("重命名或合并分类") : tr("新建分类"),
                                    dataPointGroups(m_view.logic), previous, false);
    if (!group)
        return;
    m_node = {"group", *group};
    m_edits.change([&](Project &p) {
        if (rename)
            renameDataPointGroup(&p, previous, *group);
        addDataPointGroup(p, *group);
    });
    updateTree();
    updateFilter();
}
} // namespace fhmi
