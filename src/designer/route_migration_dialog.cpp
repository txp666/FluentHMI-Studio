#include "designer/route_migration_dialog.h"

#include "core/binding.h"
#include "core/project_logic.h"
#include "core/project_route_migration.h"
#include "runtime/app_dialog.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <QtCore/QSignalBlocker>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHeaderView>

namespace fhmi {
namespace {

QString routeText(const DataRoute &route)
{
    return (route.connectionId.isEmpty() ? QObject::tr("自动匹配连接") : route.connectionId) + QStringLiteral(" / ") +
           (route.endpoint.isEmpty() ? QObject::tr("未指定子通道") : route.endpoint);
}

QString category(const RouteChange &change)
{
    switch (change.kind) {
    case RouteUseKind::DevicePoint:
        return QObject::tr("设备数据点");
    case RouteUseKind::WidgetBinding:
        return QObject::tr("控件绑定");
    case RouteUseKind::ChartCurve:
        return QObject::tr("曲线 %1").arg(change.curve + 1);
    case RouteUseKind::Observer:
        return QObject::tr("监听路由");
    case RouteUseKind::Command:
        return QObject::tr("直接发送");
    }
    return {};
}

using CommitPlan = std::function<QString(const RouteMigrationPlan &)>;

class MigrationDialog : public AppDialog
{
  public:
    MigrationDialog(const Project &before, const Project &staged, const std::optional<RouteMigrationSpec> &cardSpec,
                    const QStringList &names, const QStringList &sourceNode, const QStringList &targetNode,
                    const CommitPlan &commit, QWidget *parent)
        : AppDialog(tr("批量迁移连接与子通道"), parent), m_before(before), m_staged(staged), m_cardSpec(cardSpec)
    {
        setObjectName(cardSpec ? "cardRouteMigrationDialog" : "routeMigrationDialog");
        setPreferredSize({1090, 800});
        const QSet<QString> requested(names.begin(), names.end());
        for (const auto &entry : before.logic.value("points").toArray()) {
            const auto point = entry.toObject();
            const auto name = point.value("name").toString();
            if (!requested.contains(name) || !isDeviceDataPoint(point))
                continue;
            m_points.insert(name);
            const auto binding = point.value("binding").toObject();
            DataRoute route{binding.value("sourceCardId").toString(), binding.value("sourceEndpoint").toString()};
            if (route.connectionId.isEmpty()) {
                const auto filter = bindingRouteTransport(binding.value("parseMode").toString());
                const auto resolved =
                    resolveProjectRoute(before.widgets, before.parserType(), filter, route, RoutePurpose::DataPoint,
                                        nullptr, ModbusParserChoice::OnConnect);
                if (resolved)
                    route.connectionId = resolved->connectionId;
            }
            if (!m_selectedRoutes.contains(route))
                m_selectedRoutes.append(route);
        }
        auto *grid = new QGridLayout;
        grid->setColumnStretch(1, 1);
        grid->setColumnStretch(3, 1);
        viewLayout()->addLayout(grid);
        auto *body = widget();
        const auto combo = [&](const char *id) {
            auto *box = new FluentQt::ComboBox(body);
            box->setObjectName(id);
            return box;
        };
        m_mode = combo("routeMatchMode");
        m_mode->addItems({tr("按选中设备点（%1 项）").arg(m_points.size()), tr("按原连接/通道匹配")});
        m_mode->setItemEnabled(0, !m_points.isEmpty());
        m_mode->setCurrentIndex(m_points.isEmpty() || !sourceNode.isEmpty() ? 1 : 0);
        m_source = combo("routeSourceCard");
        m_sourceEndpoint = combo("routeSourceEndpoint");
        m_target = combo("routeTargetCard");
        m_targetEndpoint = combo("routeTargetEndpoint");
        auto addCard = [](FluentQt::ComboBox *box, const QString &id) { box->addItem(id, {}, id); };
        visitWidgets(before.widgets, [&](const QJsonObject &card) {
            if (isConnectionCard(card.value("type").toString())) {
                const auto id = card.value("id").toString();
                addCard(m_source, id);
                addCard(m_target, id);
            }
            return true;
        });
        m_usedRoutes = usedProjectRoutes(before);
        for (const auto &route : std::as_const(m_usedRoutes))
            if (!route.connectionId.isEmpty() && !route.isBroadcast() && m_source->findData(route.connectionId) < 0)
                addCard(m_source, route.connectionId);
        m_source->addItem(tr("自动匹配连接"), {}, QString());
        const auto initial = m_selectedRoutes.value(0);
        if (!sourceNode.isEmpty() || !m_selectedRoutes.isEmpty())
            selectValue(m_source, sourceNode.isEmpty() ? initial.connectionId : sourceNode.value(1));
        const auto targetId = targetNode.isEmpty() ? selectedValue(m_source) : targetNode.value(1);
        selectValue(m_target, targetId);
        if (m_cardSpec) {
            const auto cardId = m_cardSpec->mappings.first().from.connectionId;
            selectValue(m_target, cardId);
            m_target->setEnabled(false);
            m_mode->hide();
            m_source->hide();
            m_sourceEndpoint->hide();
            auto *hint =
                new FluentQt::BodyLabel(tr("新卡片配置会影响以下路由。请选择目标子通道并核对要迁移的对象。"), body);
            hint->setWordWrap(true);
            grid->addWidget(hint, 0, 0, 1, 4);
        } else {
            grid->addWidget(new FluentQt::BodyLabel(tr("迁移范围"), body), 0, 0);
            grid->addWidget(m_mode, 0, 1, 1, 3);
            grid->addWidget(new FluentQt::BodyLabel(tr("原连接卡"), body), 1, 0);
            grid->addWidget(m_source, 1, 1);
            grid->addWidget(new FluentQt::BodyLabel(tr("原子通道"), body), 1, 2);
            grid->addWidget(m_sourceEndpoint, 1, 3);
        }
        grid->addWidget(new FluentQt::BodyLabel(tr("目标连接"), body), 2, 0);
        grid->addWidget(m_target, 2, 1);
        grid->addWidget(new FluentQt::BodyLabel(tr("目标子通道"), body), 2, 2);
        grid->addWidget(m_targetEndpoint, 2, 3);
        m_canvas = new FluentQt::CheckBox(tr("同时迁移使用相同原通道的画布控件收发路由"), body);
        m_canvas->setObjectName("routeIncludeCanvas");
        m_canvas->setChecked(m_cardSpec || m_mode->currentIndex() == 1);
        m_canvas->setVisible(!m_cardSpec);
        viewLayout()->addWidget(m_canvas);
        m_table = new FluentQt::TableWidget(body);
        m_table->setObjectName("routeMigrationPreview");
        configureTablePanel(m_table, 36);
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setColumnCount(5);
        m_table->setHorizontalHeaderLabels({tr("对象"), tr("类别"), tr("原路由"), tr("新路由"), tr("兼容性")});
        auto *header = m_table->horizontalHeader();
        header->setSectionResizeMode(QHeaderView::Interactive);
        header->setSectionResizeMode(0, QHeaderView::Stretch);
        m_table->setColumnWidth(1, 112);
        m_table->setColumnWidth(2, 185);
        m_table->setColumnWidth(3, 185);
        m_table->setColumnWidth(4, 232);
        viewLayout()->addWidget(m_table, 1);
        m_summary = new FluentQt::BodyLabel(body);
        m_summary->setWordWrap(true);
        viewLayout()->addWidget(m_summary);
        yesButton()->setText(tr("迁移并应用"));
        setValidator([this, commit] {
            const auto problem = commit(selectedPlan());
            if (!problem.isEmpty())
                m_summary->setText(problem);
            return problem.isEmpty();
        });
        if (m_cardSpec) {
            auto *later = new FluentQt::PushButton(tr("仅改卡片，稍后处理"), buttonGroup());
            later->setObjectName("applyCardOnly");
            initExtraDialogButton(later);
            buttonLayout()->insertWidget(1, later, 1, Qt::AlignVCenter);
            connect(later, &QPushButton::clicked, this, [this, commit] {
                const auto problem = commit({});
                if (problem.isEmpty())
                    accept();
                else
                    m_summary->setText(problem);
            });
        }
        fillEndpoints(false);
        fillEndpoints(true);
        if (sourceNode.size() == 3 || (!m_selectedRoutes.isEmpty() && sourceNode.isEmpty()))
            selectValue(m_sourceEndpoint, sourceNode.size() == 3 ? sourceNode.last() : initial.endpoint);
        if (targetNode.size() == 3)
            selectValue(m_targetEndpoint, targetNode.last());
        connect(m_mode, &FluentQt::ComboBox::currentIndexChanged, this, [this] { refresh(); });
        connect(m_source, &FluentQt::ComboBox::currentIndexChanged, this, [this] {
            fillEndpoints(false);
            refresh();
        });
        connect(m_target, &FluentQt::ComboBox::currentIndexChanged, this, [this] {
            fillEndpoints(true);
            refresh();
        });
        for (auto *box : {m_sourceEndpoint, m_targetEndpoint})
            connect(box, &FluentQt::ComboBox::currentIndexChanged, this, [this] { refresh(); });
        connect(m_canvas, &QCheckBox::toggled, this, [this] { refresh(); });
        connect(m_table, &QTableWidget::itemChanged, this, [this] { updateSelection(); });
        refresh();
    }

  private:
    void fillEndpoints(bool target)
    {
        auto *box = target ? m_targetEndpoint : m_sourceEndpoint;
        const QSignalBlocker block(box);
        box->clear();
        const auto id = selectedValue(target ? m_target : m_source);
        if (!target)
            box->addItem(tr("全部子通道"));
        box->addItem(tr("未指定子通道"), {}, QString());
        QStringList endpoints;
        QHash<QString, QString> labels;
        visitWidgets((target ? m_staged : m_before).widgets, [&](const QJsonObject &w) {
            if (w.value("id").toString() != id)
                return true;
            endpoints = cardRouteEndpoints(w, &labels);
            return false;
        });
        if (!target)
            for (const auto &route : std::as_const(m_usedRoutes))
                if (route.connectionId == id && !route.endpoint.isEmpty() && !endpoints.contains(route.endpoint))
                    endpoints.append(route.endpoint);
        for (const auto &value : endpoints)
            box->addItem(labels.value(value, value), {}, value);
        box->setCurrentIndex(target && !endpoints.isEmpty() ? 1 : 0);
    }

    void refresh()
    {
        const bool selection = !m_cardSpec && m_mode->currentIndex() == 0;
        m_source->setEnabled(!selection);
        m_sourceEndpoint->setEnabled(!selection);
        RouteMigrationSpec spec;
        const DataRoute target{selectedValue(m_target), selectedValue(m_targetEndpoint)};
        if (m_cardSpec) {
            spec = *m_cardSpec;
            for (auto &mapping : spec.mappings)
                mapping.to = target;
        } else if (selection) {
            spec.pointNames = m_points;
            for (const auto &route : std::as_const(m_selectedRoutes))
                spec.mappings.append({route, target});
        } else {
            spec.mappings.append({{selectedValue(m_source), selectedValue(m_sourceEndpoint)},
                                  target,
                                  m_sourceEndpoint->currentIndex() == 0});
        }
        spec.includeCanvas = m_canvas->isChecked();
        m_plan = planRouteMigration(m_before, spec, &m_staged);
        const QSignalBlocker block(m_table);
        m_table->clearContents();
        m_table->setRowCount(int(m_plan.changes.size() + m_plan.followers.size()));
        int row = 0;
        const auto append = [&](const QStringList &cells, bool direct) {
            m_table->setRowHidden(row, false);
            for (int i = 0; i < cells.size(); ++i) {
                auto *cell = new QTableWidgetItem(cells.at(i));
                cell->setToolTip(cell->text());
                if (direct && i == 0)
                    cell->setCheckState(Qt::Checked);
                m_table->setItem(row, i, cell);
            }
            ++row;
        };
        for (const auto &change : std::as_const(m_plan.changes))
            append({change.owner, category(change), routeText(change.before), routeText(change.after),
                    change.problem.isEmpty() ? tr("兼容") : tr("不兼容 · %1").arg(change.problem)},
                   true);
        for (const auto &follow : std::as_const(m_plan.followers))
            append({follow.summary, tr("间接跟随"), {}, {}, {}}, false);
        updateSelection();
    }

    RouteMigrationPlan selectedPlan() const
    {
        RouteMigrationPlan selected;
        for (int i = 0; i < m_plan.changes.size(); ++i)
            if (m_table->item(i, 0)->checkState() == Qt::Checked)
                selected.changes.append(m_plan.changes.at(i));
        return selected;
    }

    void updateSelection()
    {
        const QSignalBlocker block(m_table);
        const auto selected = selectedPlan();
        QHash<QString, const RouteChange *> origins;
        int problems = 0, followers = 0;
        for (const auto &change : selected.changes) {
            problems += !change.problem.isEmpty();
            if (change.kind == RouteUseKind::DevicePoint)
                origins.insert(change.owner, &change);
        }
        int row = int(m_plan.changes.size());
        for (const auto &follow : std::as_const(m_plan.followers)) {
            QStringList names, before, after;
            for (const auto &name : follow.origins) {
                const auto *change = origins.value(name);
                if (!change)
                    continue;
                names.append(name);
                const auto oldRoute = routeText(change->before);
                const auto newRoute = routeText(change->after);
                if (!before.contains(oldRoute))
                    before.append(oldRoute);
                if (!after.contains(newRoute))
                    after.append(newRoute);
            }
            m_table->setRowHidden(row, names.isEmpty());
            if (!names.isEmpty()) {
                ++followers;
                const auto status = names.size() == 1 ? tr("随数据点 %1 自动更新").arg(names.first())
                                                      : tr("随 %1 个数据点自动更新").arg(names.size());
                m_table->item(row, 2)->setText(before.join(u'\n'));
                m_table->item(row, 3)->setText(after.join(u'\n'));
                m_table->item(row, 4)->setText(status);
                m_table->item(row, 4)->setToolTip(names.join(u'\n'));
            }
            ++row;
        }
        m_summary->setText(problems ? tr("已选路由中有 %1 项不兼容。请更改目标或取消勾选这些项。").arg(problems)
                                    : tr("已选 %1 条路由，%2 项间接跟随").arg(selected.changes.size()).arg(followers));
        yesButton()->setEnabled(!problems && !selected.changes.isEmpty());
    }

    const Project &m_before, &m_staged;
    std::optional<RouteMigrationSpec> m_cardSpec;
    QSet<QString> m_points;
    QList<DataRoute> m_selectedRoutes, m_usedRoutes;
    RouteMigrationPlan m_plan;
    FluentQt::ComboBox *m_mode, *m_source, *m_sourceEndpoint, *m_target, *m_targetEndpoint;
    FluentQt::CheckBox *m_canvas;
    FluentQt::TableWidget *m_table;
    FluentQt::BodyLabel *m_summary;
};

} // namespace

void migratePointRoutes(const ProjectEdits &edits, const QStringList &pointNames, const QStringList &sourceNode,
                        const QStringList &targetNode, QWidget *parent)
{
    const auto before = edits.read();
    MigrationDialog dialog(
        before, before, std::nullopt, pointNames, sourceNode, targetNode,
        [&](const RouteMigrationPlan &plan) {
            QString problem;
            edits.change([&](Project &latest) { applyRouteMigration(latest, plan, &problem); });
            return problem;
        },
        parent);
    dialog.exec();
}

bool editCardRoutes(const ProjectEdits &edits, const QJsonObject &card, const QString &field,
                    const QJsonArray &replacement, QWidget *parent)
{
    const auto before = edits.read();
    auto props = card.value("properties").toObject();
    const auto old = props.value(field);
    const auto stage = [&](Project &p) {
        return replaceCardProperty(p.widgets, card.value("id").toString(), card.value("type").toString(), field, old,
                                   replacement);
    };
    auto staged = before;
    if (!stage(staged))
        return false;
    auto next = card;
    props.insert(field, replacement);
    next.insert("properties", props);
    const auto spec = cardRouteMigrationSpec(before, card, next);
    const auto commit = [&](const RouteMigrationPlan &plan) {
        QString problem;
        edits.change([&](Project &latest) {
            auto candidate = latest;
            if (!stage(candidate))
                problem = QObject::tr("连接配置已变化，请重新预览");
            else if (applyRouteMigration(candidate, plan, &problem))
                latest = std::move(candidate);
        });
        return problem;
    };
    if (planRouteMigration(before, spec, &staged).changes.isEmpty())
        return commit({}).isEmpty();
    MigrationDialog dialog(before, staged, spec, {}, {}, {}, commit, parent);
    return dialog.exec() == QDialog::Accepted;
}

} // namespace fhmi
