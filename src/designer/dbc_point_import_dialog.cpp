#include "designer/dbc_point_import_dialog.h"

#include "core/binding.h"
#include "core/can_channels.h"
#include "core/dbc.h"
#include "core/project_logic.h"
#include "designer/can_signal_editor.h"
#include "runtime/app_dialog.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <QtCore/QDir>
#include <QtCore/QSignalBlocker>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHeaderView>

namespace fhmi {
namespace {

QSet<QString> importedKeys(const Project &project, const DataRoute &route)
{
    QSet<QString> keys;
    for (const auto &value : project.logic.value("points").toArray()) {
        const auto point = value.toObject();
        const auto binding = point.value("binding").toObject();
        if (isDeviceDataPoint(point) && binding.value("parseMode").toString() == ParseMode::CanField &&
            binding.value("sourceCardId").toString() == route.connectionId &&
            binding.value("sourceEndpoint").toString() == route.endpoint)
            keys.insert(binding.value("key").toString());
    }
    return keys;
}

bool associateFile(Project &project, const DataRoute &route, const QString &path)
{
    QJsonObject props;
    visitWidgets(project.widgets, [&](const QJsonObject &w) {
        if (w.value("id").toString() != route.connectionId)
            return true;
        props = w.value("properties").toObject();
        return false;
    });
    QString field = QStringLiteral("dbcFile");
    QJsonValue value(path);
    if (!route.endpoint.isEmpty()) {
        field = QStringLiteral("canChannels");
        auto rows = props.value(field).toArray();
        const auto channels = configuredCanChannels(props);
        const auto it =
            std::find_if(channels.cbegin(), channels.cend(), [&](const auto &c) { return c.id == route.endpoint; });
        if (it == channels.cend())
            return false;
        const auto index = it - channels.cbegin();
        auto row = rows.at(index).toObject();
        row.insert("dbcFile", path);
        rows[index] = row;
        value = rows;
    }
    return replaceCardProperty(project.widgets, route.connectionId, "CanConfigCard", field, props.value(field), value);
}

class ImportDialog : public AppDialog
{
  public:
    ImportDialog(const ProjectEdits &edits, const DataRoute &preferred, QWidget *parent)
        : AppDialog(tr("从 DBC 批量导入数据点"), parent), m_edits(edits), m_project(edits.read())
    {
        setObjectName("dbcPointImportDialog");
        setPreferredSize({1160, 770});
        auto *body = widget();
        auto *grid = new QGridLayout;
        grid->setColumnStretch(1, 1);
        grid->setColumnStretch(3, 1);
        m_card = new FluentQt::ComboBox(body);
        m_card->setObjectName("dbcImportCard");
        m_channel = new FluentQt::ComboBox(body);
        m_channel->setObjectName("dbcImportEndpoint");
        grid->addWidget(new FluentQt::BodyLabel(tr("CAN 连接卡"), body), 0, 0);
        grid->addWidget(m_card, 0, 1);
        grid->addWidget(new FluentQt::BodyLabel(tr("逻辑子通道"), body), 0, 2);
        grid->addWidget(m_channel, 0, 3);
        auto *browse = new FluentQt::PushButton(tr("选择 DBC 文件…"), body);
        browse->setObjectName("browseImportDbc");
        grid->addWidget(browse, 1, 0);
        m_file = new FluentQt::BodyLabel(body);
        m_file->setWordWrap(true);
        grid->addWidget(m_file, 1, 1, 1, 3);
        viewLayout()->addLayout(grid);

        auto *tools = new QHBoxLayout;
        m_search = new FluentQt::LineEdit(body);
        m_search->setObjectName("dbcImportSearch");
        m_search->setPlaceholderText(tr("搜索报文、信号或完整键"));
        m_search->setClearButtonEnabled(true);
        m_message = new FluentQt::ComboBox(body);
        m_message->setObjectName("dbcMessageFilter");
        auto *all = new FluentQt::PushButton(tr("全选可见"), body);
        all->setObjectName("dbcSelectVisible");
        auto *none = new FluentQt::PushButton(tr("清空选择"), body);
        none->setObjectName("dbcClearSelection");
        tools->addWidget(m_search, 1);
        tools->addWidget(m_message);
        tools->addWidget(all);
        tools->addWidget(none);
        viewLayout()->addLayout(tools);

        m_table = new FluentQt::TableWidget(body);
        m_table->setObjectName("dbcImportSignals");
        configureTablePanel(m_table, 36);
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setColumnCount(Columns);
        m_table->setHorizontalHeaderLabels({tr("报文"), tr("信号名称"), tr("完整键"), tr("单位"), tr("起始位 / 位长"),
                                            tr("新点名称"), tr("分类"), tr("导入状态")});
        auto *header = m_table->horizontalHeader();
        header->setSectionResizeMode(QHeaderView::Interactive);
        header->setSectionResizeMode(Key, QHeaderView::Stretch);
        m_table->setColumnWidth(Message, 168);
        m_table->setColumnWidth(Signal, 136);
        m_table->setColumnWidth(Unit, 66);
        m_table->setColumnWidth(Bits, 108);
        m_table->setColumnWidth(Name, 146);
        m_table->setColumnWidth(Group, 144);
        m_table->setColumnWidth(Status, 132);
        viewLayout()->addWidget(m_table, 1);

        auto *groups = new QHBoxLayout;
        m_autoGroup = new FluentQt::CheckBox(tr("按报文名称自动设置分类"), body);
        m_autoGroup->setChecked(true);
        m_autoGroup->setObjectName("dbcAutoGroup");
        m_group = new FluentQt::EditableComboBox(body);
        m_group->setObjectName("dbcImportGroup");
        m_group->addItem({});
        m_group->addItems(dataPointGroups(m_project.logic));
        m_group->setPlaceholderText(tr("统一分类（可留空）"));
        m_group->setEnabled(false);
        groups->addWidget(m_autoGroup);
        groups->addWidget(m_group, 1);
        viewLayout()->addLayout(groups);
        m_summary = new FluentQt::BodyLabel(body);
        m_summary->setWordWrap(true);
        viewLayout()->addWidget(m_summary);
        yesButton()->setText(tr("导入所选数据点"));

        for (const auto &source : designerCanSources(m_project.widgets))
            if (m_card->findData(source.route.connectionId) < 0)
                m_card->addItem(source.route.connectionId, {}, source.route.connectionId);
        selectValue(m_card, preferred.connectionId);
        browse->setEnabled(m_card->count() > 0);
        setChannels(preferred.endpoint);
        connect(m_card, &FluentQt::ComboBox::currentIndexChanged, this, [this] { setChannels({}); });
        connect(m_channel, &FluentQt::ComboBox::currentIndexChanged, this, [this] { loadSource(); });
        connect(browse, &QPushButton::clicked, this, [this] {
            const auto path = QFileDialog::getOpenFileName(this, tr("选择 DBC 文件"), m_project.assetBaseDir(),
                                                           tr("DBC 文件 (*.dbc)"));
            if (path.isEmpty())
                return;
            const auto relative = QDir(m_project.assetBaseDir()).relativeFilePath(path);
            m_override = !m_project.filePath.isEmpty() && !relative.startsWith("../") ? relative : path;
            populate();
        });
        connect(m_search, &QLineEdit::textChanged, this, [this] { filter(); });
        connect(m_message, &FluentQt::ComboBox::currentIndexChanged, this, [this] { filter(); });
        connect(all, &QPushButton::clicked, this, [this] { checkRows(true); });
        connect(none, &QPushButton::clicked, this, [this] { checkRows(false); });
        connect(m_autoGroup, &QCheckBox::toggled, this, [this](bool automatic) {
            m_group->setEnabled(!automatic);
            updateGroups();
        });
        connect(m_group, &FluentQt::EditableComboBox::currentTextChanged, this, [this] { updateGroups(); });
        connect(m_table, &QTableWidget::itemChanged, this, [this] { updateCount(); });
        setValidator([this] { return commit(); });
    }

    QStringList created;

  private:
    enum Column
    {
        Message,
        Signal,
        Key,
        Unit,
        Bits,
        Name,
        Group,
        Status,
        Columns
    };
    DataRoute route() const { return {selectedValue(m_card), selectedValue(m_channel)}; }
    QString file() const { return m_override.isEmpty() ? m_configuredFile : m_override; }

    void setChannels(const QString &preferred)
    {
        const QSignalBlocker block(m_channel);
        m_channel->clear();
        for (const auto &source : designerCanSources(m_project.widgets, {selectedValue(m_card), {}}))
            m_channel->addItem(source.route.endpoint.isEmpty() ? tr("单通道") : source.channelLabel, {},
                               source.route.endpoint);
        selectValue(m_channel, preferred);
        loadSource();
    }

    void loadSource()
    {
        m_override.clear();
        const auto sources = designerCanSources(m_project.widgets, route());
        m_configuredFile = sources.value(0).properties.value("dbcFile").toString();
        populate();
    }

    void populate()
    {
        QString problem;
        m_database = designerCanDatabase(&m_project, file(), &problem);
        m_file->setText(file().isEmpty() ? tr("此通道尚未关联 DBC 文件") : file());
        m_file->setToolTip(m_file->text());
        const QSignalBlocker tableBlock(m_table), messageBlock(m_message);
        m_message->clear();
        m_message->addItem(tr("全部报文"));
        m_table->setRowCount(0);
        auto existing = importedKeys(m_project, route());
        const auto names = dataPointNames(m_project.logic);
        QSet<QString> reserved(names.begin(), names.end());
        if (m_database) {
            for (const auto &message : m_database->messages) {
                if (message.signalDefs.isEmpty())
                    continue;
                if (m_message->findData(message.name) < 0)
                    m_message->addItem(message.name, {}, message.name);
                for (const auto &signal : message.signalDefs) {
                    const auto key = message.name + u'.' + signal.name;
                    const bool skip = existing.contains(key);
                    existing.insert(key);
                    auto name = signal.name;
                    if (!skip && reserved.contains(name)) {
                        const auto base = message.name + u'_' + signal.name;
                        name = base;
                        for (int suffix = 2; reserved.contains(name); ++suffix)
                            name = base + u'_' + QString::number(suffix);
                    }
                    if (!skip)
                        reserved.insert(name);
                    const QStringList values{message.name,
                                             signal.name,
                                             key,
                                             signal.unit,
                                             QStringLiteral("%1 / %2").arg(signal.start).arg(signal.length),
                                             skip ? QString() : name,
                                             skip ? QString() : groupFor(message.name),
                                             skip                  ? tr("已存在（跳过）")
                                             : name == signal.name ? tr("待导入")
                                                                   : tr("已调整点名")};
                    const auto row = m_table->rowCount();
                    m_table->insertRow(row);
                    for (int i = 0; i < Columns; ++i) {
                        auto *cell = new QTableWidgetItem(values.at(i));
                        cell->setToolTip(cell->text());
                        if (i == Message) {
                            cell->setCheckState(skip ? Qt::Unchecked : Qt::Checked);
                            if (skip)
                                cell->setFlags(cell->flags() & ~Qt::ItemIsUserCheckable);
                        }
                        m_table->setItem(row, i, cell);
                    }
                }
            }
        }
        m_problem = problem;
        if (m_card->count() == 0)
            m_problem = tr("请先在画布添加 CAN 连接卡");
        filter();
    }

    QString groupFor(const QString &message) const
    {
        return m_autoGroup->isChecked() ? message : m_group->currentText().trimmed();
    }
    void updateGroups()
    {
        const QSignalBlocker block(m_table);
        for (int row = 0; row < m_table->rowCount(); ++row)
            if (!m_table->item(row, Name)->text().isEmpty()) {
                auto *cell = m_table->item(row, Group);
                cell->setText(groupFor(m_table->item(row, Message)->text()));
                cell->setToolTip(cell->text());
            }
    }

    void filter()
    {
        const auto query = m_search->text().trimmed();
        const auto message = selectedValue(m_message);
        for (int row = 0; row < m_table->rowCount(); ++row)
            m_table->setRowHidden(row, (!message.isEmpty() && message != m_table->item(row, Message)->text()) ||
                                           !m_table->item(row, Key)->text().contains(query, Qt::CaseInsensitive));
        updateCount();
    }
    void checkRows(bool visible)
    {
        const QSignalBlocker block(m_table);
        for (int row = 0; row < m_table->rowCount(); ++row) {
            auto *cell = m_table->item(row, Message);
            if (cell->flags().testFlag(Qt::ItemIsUserCheckable) && (!visible || !m_table->isRowHidden(row)))
                cell->setCheckState(visible ? Qt::Checked : Qt::Unchecked);
        }
        updateCount();
    }
    void updateCount()
    {
        int checked = 0, visible = 0;
        for (int row = 0; row < m_table->rowCount(); ++row) {
            checked += m_table->item(row, Message)->checkState() == Qt::Checked;
            visible += !m_table->isRowHidden(row);
        }
        m_summary->setText(
            m_problem.isEmpty()
                ? tr("可见 %1 / 共 %2 个信号，已选 %3 项").arg(visible).arg(m_table->rowCount()).arg(checked)
                : m_problem);
        yesButton()->setEnabled(checked > 0 && m_problem.isEmpty());
    }

    bool commit()
    {
        bool accepted = false;
        m_edits.change([&](Project &project) {
            const auto target = route();
            const auto sources = designerCanSources(project.widgets, target);
            if (sources.size() != 1 || !(sources.first().route == target) ||
                sources.first().properties.value("dbcFile").toString() != m_configuredFile ||
                designerCanDatabase(&project, file()) != m_database)
                return;
            auto points = project.logic.value("points").toArray();
            auto keys = importedKeys(project, target);
            const auto names = dataPointNames(project.logic);
            const QSet<QString> used(names.begin(), names.end());
            QStringList added, groups;
            for (int row = 0; row < m_table->rowCount(); ++row) {
                if (m_table->item(row, Message)->checkState() != Qt::Checked)
                    continue;
                const auto key = m_table->item(row, Key)->text();
                if (keys.contains(key))
                    continue;
                const auto name = m_table->item(row, Name)->text();
                if (used.contains(name))
                    return;
                QJsonObject binding{{"parseMode", ParseMode::CanField},
                                    {"key", key},
                                    {"sourceCardId", target.connectionId},
                                    {"sourceEndpoint", target.endpoint}};
                QJsonObject point{{"name", name}, {"binding", binding}, {"unit", m_table->item(row, Unit)->text()}};
                const auto group = groupFor(m_table->item(row, Message)->text());
                if (!group.isEmpty()) {
                    point.insert("group", group);
                    if (!groups.contains(group))
                        groups.append(group);
                }
                points.append(point);
                keys.insert(key);
                added.append(name);
            }
            if (added.isEmpty() || (!m_override.isEmpty() && !associateFile(project, target, m_override)))
                return;
            project.logic.insert("points", points);
            for (const auto &group : groups)
                addDataPointGroup(project, group);
            created = added;
            accepted = true;
        });
        if (!accepted) {
            m_project = m_edits.read();
            loadSource();
            m_summary->setText(tr("工程或 DBC 已变化，请重新核对预览"));
        }
        return accepted;
    }

    ProjectEdits m_edits;
    Project m_project;
    FluentQt::ComboBox *m_card, *m_channel, *m_message;
    FluentQt::EditableComboBox *m_group;
    FluentQt::LineEdit *m_search;
    FluentQt::BodyLabel *m_file, *m_summary;
    FluentQt::CheckBox *m_autoGroup;
    FluentQt::TableWidget *m_table;
    std::shared_ptr<const CanDatabase> m_database;
    QString m_override, m_configuredFile, m_problem;
};

} // namespace
QStringList importDbcPoints(const ProjectEdits &edits, const DataRoute &preferred, QWidget *parent)
{
    ImportDialog dialog(edits, preferred, parent);
    return dialog.exec() == QDialog::Accepted ? dialog.created : QStringList{};
}
} // namespace fhmi
