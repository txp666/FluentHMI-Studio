#include "designer/modbus_point_import_dialog.h"

#include "core/binding.h"
#include "core/command_encoder.h"
#include "core/modbus_map.h"
#include "core/project_logic.h"
#include "core/project_route_migration.h"
#include "core/protocol_parser.h"
#include "core/tcp_targets.h"
#include "core/xlsx_reader.h"
#include "designer/reference_impact_dialog.h"
#include "runtime/app_dialog.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QSignalBlocker>
#include <QtCore/QUuid>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHeaderView>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <tuple>
#include <utility>

namespace fhmi {
namespace {
using FluentQt::BodyLabel;
using FluentQt::ComboBox;
using FluentQt::PushButton;
using Action = ModbusSyncAction;

ComboBox *combo(QWidget *parent, const char *name)
{
    auto *box = new ComboBox(parent);
    box->setObjectName(name);
    return box;
}

PushButton *button(QWidget *parent, const char *name, const QString &text)
{
    auto *action = new PushButton(text, parent);
    action->setObjectName(name);
    return action;
}

void notice(QWidget *parent, const QString &title, const QString &message)
{
    AppDialog dialog(title, parent);
    dialog.setObjectName("modbusMapNotice");
    dialog.setPreferredSize({480, 240});
    auto *label = new BodyLabel(message, dialog.widget());
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    dialog.viewLayout()->addWidget(label);
    dialog.cancelButton()->hide();
    dialog.exec();
}

QString saveMap(const ModbusMap &map, const QString &directory, QWidget *parent, bool allowCsv)
{
    const auto title = allowCsv ? QObject::tr("导出 Modbus 点表…") : QObject::tr("另存为标准点表 (.mbmap.json)…");
    const auto csvFilter = QObject::tr("CSV 点表 (*.csv)");
    auto filter = QObject::tr("FluentHMI Modbus 点表 (*.mbmap.json)");
    const auto filters = allowCsv ? filter + QStringLiteral(";;") + csvFilter : filter;
    const auto chosen = QFileDialog::getSaveFileName(parent, title, directory, filters, &filter);
    if (chosen.isEmpty())
        return {};
    auto path = chosen;
    const bool jsonSuffix = path.endsWith(u".json", Qt::CaseInsensitive);
    const bool csv = allowCsv && (path.endsWith(u".csv", Qt::CaseInsensitive) || (!jsonSuffix && filter == csvFilter));
    const auto suffix = csv ? QStringLiteral(".csv") : QStringLiteral(".mbmap.json");
    if (!path.endsWith(suffix, Qt::CaseInsensitive)) {
        if (!csv && jsonSuffix)
            path.chop(5);
        path += suffix;
    }
    // The native picker only confirmed overwriting its original filename.
    if (path != chosen && QFileInfo::exists(path)) {
        AppDialog replace(QObject::tr("覆盖现有文件？"), parent);
        replace.setPreferredSize({480, 240});
        auto *label = new BodyLabel(QDir::toNativeSeparators(path), replace.widget());
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        replace.viewLayout()->addWidget(label);
        if (replace.exec() != QDialog::Accepted)
            return {};
    }
    QString error;
    const bool saved = csv ? map.saveCsv(path, &error) : map.save(path, &error);
    if (!saved)
        notice(parent, title, error);
    return saved ? path : QString();
}

bool associateMap(Project &project, const QJsonObject &card, const DataRoute &route, const QString &file)
{
    const auto props = card.value("properties").toObject();
    auto field = QStringLiteral("modbusMapFile");
    QJsonValue replacement(QDir(project.assetBaseDir()).relativeFilePath(file));
    if (!route.endpoint.isEmpty()) {
        field = QStringLiteral("tcpTargets");
        const auto targets = clientTcpTargets(props);
        const auto it = std::find_if(targets.cbegin(), targets.cend(),
                                     [&](const TcpTarget &target) { return target.endpoint() == route.endpoint; });
        if (it == targets.cend())
            return false;
        const auto i = it - targets.cbegin();
        auto rows = props.value(field).toArray();
        auto row = rows.at(i).toObject();
        row.insert("modbusMapFile", replacement);
        rows[i] = row;
        replacement = rows;
    }
    return replaceCardProperty(project.widgets, route.connectionId, card.value("type").toString(), field,
                               props.value(field), replacement);
}

bool configureColumns(QWidget *parent, const QList<QStringList> &rows, ModbusTableOptions &options)
{
    AppDialog dialog(QObject::tr("列映射"), parent);
    dialog.setObjectName("modbusColumnMapDialog");
    dialog.setPreferredSize({840, 610});
    auto *body = dialog.widget();
    auto *start = new QHBoxLayout;
    auto *first = new FluentQt::SpinBox(body);
    first->setObjectName("modbusFirstDataRow");
    constexpr int maxInt = std::numeric_limits<int>::max();
    first->setRange(1, static_cast<int>(std::min<qsizetype>(rows.size(), maxInt - 1)) + 1);
    const auto header = ModbusTable::headerRow(rows);
    const qsizetype suggested = header >= 0 ? header + 1 : (rows.size() > 1 ? 1 : 0);
    first->setValue(static_cast<int>(std::min<qsizetype>(options.firstDataRow.value_or(suggested), maxInt - 1)) + 1);
    start->addWidget(new BodyLabel(QObject::tr("数据起始行"), body));
    start->addWidget(first);
    start->addStretch();
    dialog.viewLayout()->addLayout(start);

    auto *scroll = new FluentQt::ScrollArea(body);
    scroll->enableTransparentBackground();
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *panel = new QWidget(scroll);
    auto *grid = new QGridLayout(panel);
    grid->setContentsMargins(0, 0, 12, 0);
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(3, 1);
    scroll->setWidget(panel);
    dialog.viewLayout()->addWidget(scroll, 1);

    static constexpr struct
    {
        const char *key, *label;
    } fields[] = {{"name", QT_TR_NOOP("源名称")},
                  {"address", QT_TR_NOOP("地址")},
                  {"key", QT_TR_NOOP("标识")},
                  {"area", QT_TR_NOOP("寄存器区域")},
                  {"dataType", QT_TR_NOOP("数据类型")},
                  {"bit", QT_TR_NOOP("位号")},
                  {"regOrder", QT_TR_NOOP("寄存器序")},
                  {"access", QT_TR_NOOP("读写")},
                  {"scale", QT_TR_NOOP("缩放系数")},
                  {"offset", QT_TR_NOOP("偏移量")},
                  {"unit", QT_TR_NOOP("单位")},
                  {"group", QT_TR_NOOP("分类")},
                  {"enum", QT_TR_NOOP("行内枚举")},
                  {"enumTable", QT_TR_NOOP("枚举表")},
                  {"description", QT_TR_NOOP("说明")},
                  {"writeFunction", QT_TR_NOOP("写入功能码")},
                  {"decimals", QT_TR_NOOP("小数位数")},
                  {"pollMs", QT_TR_NOOP("采集周期")},
                  {"defaultValue", QT_TR_NOOP("默认值")},
                  {"min", QT_TR_NOOP("最小值")},
                  {"max", QT_TR_NOOP("最大值")},
                  {"deviceName", QT_TR_NOOP("设备名称")},
                  {"vendor", QT_TR_NOOP("厂商")},
                  {"defaultSlave", QT_TR_NOOP("默认从站")},
                  {"defaultRegOrder", QT_TR_NOOP("默认寄存器序")},
                  {"defaultPollMs", QT_TR_NOOP("默认采集周期")},
                  {"maxGapRegisters", QT_TR_NOOP("最大寄存器间隔")},
                  {"enumDefinitions", QT_TR_NOOP("共享枚举定义")}};
    qsizetype width = 0;
    for (const auto &row : rows)
        width = std::max(width, row.size());
    QHash<QString, ComboBox *> editors;
    int index = 0;
    for (const auto &[key, label] : fields) {
        auto *edit = new ComboBox(panel);
        edit->setObjectName(QStringLiteral("modbusColumn_") + QLatin1String(key));
        edit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        edit->setMinimumWidth(120);
        edit->addItem(QObject::tr("自动识别"), {}, -2);
        edit->addItem(QObject::tr("不使用"), {}, -1);
        for (int column = 0; column < std::min<qsizetype>(width, maxInt - 2); ++column)
            edit->addItem({}, {}, column);
        edit->setCurrentIndex(edit->findData(options.columns.value(key, -2)));
        grid->addWidget(new BodyLabel(QObject::tr(label), panel), index / 2, index % 2 * 2);
        grid->addWidget(edit, index / 2, index % 2 * 2 + 1);
        editors.insert(key, edit);
        ++index;
    }
    const auto showHeadings = [&] {
        // For a headerless table the first data row provides sample values.
        const auto labels = rows.value(std::max(0, first->value() - 2));
        for (auto *edit : std::as_const(editors))
            for (int i = 2; i < edit->count(); ++i)
                edit->setItemText(i, QObject::tr("第 %1 列: %2").arg(i - 1).arg(labels.value(i - 2).simplified()));
    };
    showHeadings();
    QObject::connect(first, &QSpinBox::valueChanged, &dialog, showHeadings);
    if (dialog.exec() != QDialog::Accepted)
        return false;
    options.firstDataRow = first->value() - 1;
    options.columns.clear();
    for (auto it = editors.cbegin(); it != editors.cend(); ++it) {
        const int column = it.value()->currentData().toInt();
        if (column != -2)
            options.columns.insert(it.key(), column);
    }
    return true;
}

QString scalingText(const ModbusMapPoint &point)
{
    QString math;
    if (point.scale != 1)
        math = QStringLiteral("×") + QString::number(point.scale, 'g', 12);
    if (point.offset != 0) {
        if (!math.isEmpty())
            math += u' ';
        math += point.offset < 0 ? u'−' : u'+';
        math += QString::number(std::abs(point.offset), 'g', 12);
    }
    QStringList parts;
    if (!math.isEmpty())
        parts.append(math);
    if (!point.unit.isEmpty())
        parts.append(point.unit);
    if (!point.enumTable.isEmpty())
        parts.append(QObject::tr("枚举: %1").arg(point.enumTable));
    return parts.join(QStringLiteral(" · "));
}

class ImportDialog : public AppDialog
{
  public:
    ImportDialog(const ProjectEdits &edits, const DataRoute &preferred, QWidget *parent)
        : AppDialog(tr("导入 Modbus 点表"), parent), m_edits(edits), m_project(edits.read())
    {
        setObjectName("modbusPointImportDialog");
        setPreferredSize({1220, 800});
        buildSource();
        buildOptions();
        buildPreview();
        buildFooter();
        setCards(preferred);
        yesButton()->setText(tr("导入所选数据点"));
        setValidator([this] { return commit(); });
    }

    QStringList imported;

  private:
    enum Column
    {
        SourceName,
        ResolvedAddress,
        DataType,
        Scaling,
        Access,
        PointName,
        Group,
        Status,
        Columns
    };
    DataRoute route() const { return {selectedValue(m_card), selectedValue(m_endpoint)}; }

    void buildSource()
    {
        auto *body = widget();
        auto *grid = new QGridLayout;
        grid->setColumnStretch(1, 1);
        grid->setColumnStretch(3, 1);
        m_card = combo(body, "modbusImportCard");
        m_endpoint = combo(body, "modbusImportEndpoint");
        grid->addWidget(new BodyLabel(tr("Modbus 连接"), body), 0, 0);
        grid->addWidget(m_card, 0, 1);
        grid->addWidget(new BodyLabel(tr("目标端点"), body), 0, 2);
        grid->addWidget(m_endpoint, 0, 3);

        auto *source = new QHBoxLayout;
        auto *browse = button(body, "browseModbusMap", tr("选择点表文件…"));
        auto *paste = button(body, "pasteModbusClipboard", tr("从剪贴板粘贴"));
        source->addWidget(browse);
        source->addWidget(paste);
        m_sourceLabel = new BodyLabel(tr("尚未选择点表"), body);
        m_sourceLabel->setObjectName("modbusImportSourceLabel");
        m_sourceLabel->setTextFormat(Qt::PlainText);
        m_sourceLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_sourceLabel->setWordWrap(true);
        source->addWidget(m_sourceLabel, 1);
        m_sheetLabel = new BodyLabel(tr("工作表"), body);
        m_sheet = combo(body, "modbusImportSheet");
        source->addWidget(m_sheetLabel);
        source->addWidget(m_sheet);
        m_sheetLabel->hide();
        m_sheet->hide();
        grid->addLayout(source, 1, 0, 1, 4);
        viewLayout()->addLayout(grid);
        connect(browse, &QPushButton::clicked, this, [this] {
            const auto path = QFileDialog::getOpenFileName(
                this, tr("选择点表文件…"), m_project.assetBaseDir(),
                tr("Modbus 点表 (*.mbmap.json *.csv *.tsv *.xlsx);;JSON 点表 (*.mbmap.json *.json);;表格文件 (*.csv *.tsv *.xlsx)"));
            if (!path.isEmpty())
                loadSource(path);
        });
        connect(paste, &QPushButton::clicked, this, [this] { loadSource({}); });
        connect(m_card, &ComboBox::currentIndexChanged, this, [this] { setEndpoints({}); });
        connect(m_endpoint, &ComboBox::currentIndexChanged, this, [this] {
            resetEdits();
            loadConfiguredMap();
        });
        connect(m_sheet, &ComboBox::currentIndexChanged, this, [this](int index) {
            if (index >= 0) {
                m_rows = m_sheets.at(index).rows;
                resetMapping();
                parseRows();
            }
        });
    }

    void buildOptions()
    {
        m_optionsBar = new QWidget(widget());
        m_optionsBar->setObjectName("modbusTableOptionsBar");
        auto *bar = new QGridLayout(m_optionsBar);
        bar->setContentsMargins(0, 0, 0, 0);
        bar->setVerticalSpacing(4);
        bar->setHorizontalSpacing(12);
        bar->setColumnStretch(0, 3);
        bar->setColumnStretch(1, 2);
        bar->setColumnStretch(2, 3);
        auto *base = combo(m_optionsBar, "modbusAddressBase");
        base->addItems(
            {tr("自动识别"), tr("0 起算线地址 (0-based)"), tr("1 起算偏移 (1-based)"), tr("Modicon 5/6 位 (40001)")});
        auto *scale = combo(m_optionsBar, "modbusScaleMode");
        scale->addItems({tr("乘以系数 (×)"), tr("除以倍率 (÷)")});
        m_order = combo(m_optionsBar, "modbusDefaultOrder");
        addValueItems(m_order, CommandEncoder::registerOrders());
        bar->addWidget(new BodyLabel(tr("地址基准"), m_optionsBar), 0, 0);
        bar->addWidget(base, 1, 0);
        bar->addWidget(new BodyLabel(tr("比例解释"), m_optionsBar), 0, 1);
        bar->addWidget(scale, 1, 1);
        bar->addWidget(new BodyLabel(tr("默认寄存器序"), m_optionsBar), 0, 2);
        bar->addWidget(m_order, 1, 2);
        auto *columns = button(m_optionsBar, "configureModbusColumns", tr("列映射…"));
        bar->addWidget(columns, 1, 3);
        viewLayout()->addWidget(m_optionsBar);
        m_optionsBar->hide();
        connect(base, &ComboBox::currentIndexChanged, this, [this](int index) {
            m_options.addressBase = static_cast<ModbusAddressBase>(index);
            parseRows();
        });
        connect(scale, &ComboBox::currentIndexChanged, this, [this](int index) {
            m_options.scaleMode = index == 1 ? ModbusScaleMode::Divide : ModbusScaleMode::Multiply;
            parseRows();
        });
        connect(m_order, &ComboBox::currentIndexChanged, this, [this] {
            m_options.defaultRegOrder = selectedValue(m_order);
            parseRows();
        });
        connect(columns, &QPushButton::clicked, this, [this] {
            if (configureColumns(this, m_rows, m_options)) {
                resetEdits();
                parseRows();
            }
        });
    }

    void buildPreview()
    {
        auto *body = widget();
        auto *tools = new QHBoxLayout;
        m_search = new FluentQt::LineEdit(body);
        m_search->setObjectName("modbusImportSearch");
        m_search->setPlaceholderText(tr("搜索名称、标识、地址或分类"));
        m_search->setClearButtonEnabled(true);
        m_filter = combo(body, "modbusSyncFilter");
        m_filter->addItems({tr("全部条目"), tr("仅新增"), tr("仅变更"), tr("仅异常")});
        auto *all = button(body, "modbusSelectVisible", tr("全选可见"));
        auto *none = button(body, "modbusClearSelection", tr("清空选择"));
        tools->addWidget(m_search, 1);
        tools->addWidget(m_filter);
        tools->addWidget(all);
        tools->addWidget(none);
        viewLayout()->addLayout(tools);

        m_table = new FluentQt::TableWidget(body);
        m_table->setObjectName("modbusImportTable");
        configureTablePanel(m_table, 36);
        m_table->setColumnCount(Columns);
        m_table->setHorizontalHeaderLabels({tr("源名称"), tr("解析地址"), tr("类型 / 字节序"), tr("换算 / 单位"),
                                            tr("读写"), tr("工程点名"), tr("分类"), tr("状态")});
        auto *header = m_table->horizontalHeader();
        header->setStretchLastSection(false);
        header->setMinimumSectionSize(110);
        header->setSectionResizeMode(QHeaderView::Interactive);
        header->setSectionResizeMode(Scaling, QHeaderView::Stretch);
        m_table->setColumnWidth(SourceName, 178);
        m_table->setColumnWidth(ResolvedAddress, 150);
        m_table->setColumnWidth(DataType, 142);
        m_table->setColumnWidth(Access, 110);
        m_table->setColumnWidth(PointName, 156);
        m_table->setColumnWidth(Group, 130);
        m_table->setColumnWidth(Status, 150);
        m_table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
        viewLayout()->addWidget(m_table, 1);

        connect(m_search, &QLineEdit::textChanged, this, [this] { updateSelection(); });
        connect(m_filter, &ComboBox::currentIndexChanged, this, [this] { updateSelection(); });
        connect(all, &QPushButton::clicked, this, [this] { checkRows(true); });
        connect(none, &QPushButton::clicked, this, [this] { checkRows(false); });
        connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *cell) {
            if (cell->column() == SourceName)
                m_checks.insert(cell->row(), cell->checkState() == Qt::Checked);
            if (cell->column() == PointName)
                m_names.insert(cell->row(), cell->text());
            updateSelection();
        });
    }

    void buildFooter()
    {
        auto *body = widget();
        auto *groups = new QHBoxLayout;
        m_keepGroup = new FluentQt::CheckBox(tr("保留点表中的分类"), body);
        m_keepGroup->setObjectName("modbusKeepGroup");
        m_keepGroup->setChecked(true);
        m_group = new FluentQt::EditableComboBox(body);
        m_group->setObjectName("modbusImportGroup");
        m_group->addItem({});
        m_group->addItems(dataPointGroups(m_project.logic));
        m_group->setPlaceholderText(tr("统一分类（可留空）"));
        m_group->setEnabled(false);
        m_save = button(body, "saveAsModbusMap", tr("另存为标准点表 (.mbmap.json)…"));
        m_save->setEnabled(false);
        groups->addWidget(m_keepGroup);
        groups->addWidget(new BodyLabel(tr("统一分类"), body));
        groups->addWidget(m_group, 1);
        groups->addWidget(m_save);
        viewLayout()->addLayout(groups);
        m_summary = new BodyLabel(body);
        m_summary->setObjectName("modbusImportSummary");
        m_summary->setTextFormat(Qt::PlainText);
        m_summary->setWordWrap(true);
        viewLayout()->addWidget(m_summary);
        connect(m_keepGroup, &QCheckBox::toggled, this, [this](bool keep) {
            m_group->setEnabled(!keep);
            rebuild();
        });
        connect(m_group, &FluentQt::EditableComboBox::currentTextChanged, this, [this] { rebuild(); });
        connect(m_save, &QPushButton::clicked, this, [this] {
            const auto file = saveMap(*m_map, m_project.assetBaseDir(), this, false);
            if (file.isEmpty() || m_card->currentIndex() < 0)
                return;
            const auto target = route();
            auto &card = m_cards[m_card->currentIndex()];
            bool attached = false;
            m_edits.change([&](Project &project) {
                attached = associateMap(project, card, target, file);
            }, m_undoKey);
            if (attached) {
                associateMap(m_project, card, target, file);
                visitWidgets(m_project.widgets, [&](const QJsonObject &updated) {
                    if (updated.value("id").toString() != target.connectionId)
                        return true;
                    card = updated;
                    return false;
                });
                m_selectedFile.clear(); // Already associated. Preserve checked rows and edited point names.
                updateSelection();
            } else {
                refreshProject(target);
                m_summary->setText(tr("工程已变化，请重新核对预览"));
            }
        });
    }

    void refreshProject(const DataRoute &target)
    {
        const auto previousMap = configuredMapPath();
        m_project = m_edits.read();
        setCards(target, previousMap);
    }

    void setCards(const DataRoute &preferred, std::optional<QString> previousMap = {})
    {
        const QSignalBlocker block(m_card);
        m_card->clear();
        m_cards.clear();
        QString defaultCard;
        visitWidgets(m_project.widgets, [&](const QJsonObject &card) {
            const auto id = card.value("id").toString();
            if (!id.isEmpty() && supportsRouteTransport(card.value("type").toString(), RouteTransport::Modbus)) {
                m_cards.append(card);
                m_card->addItem(widgetLabel(card), {}, id);
                if (defaultCard.isEmpty() &&
                    isModbusParser(m_project.linkReceiveFormat(card.value("properties").toObject()).type))
                    defaultCard = id;
            }
            return true;
        });
        if (!selectValue(m_card, preferred.connectionId))
            selectValue(m_card, defaultCard);
        m_existingNames.clear();
        for (const auto &name : dataPointNames(m_project.logic))
            m_existingNames.insert(name.trimmed());
        const bool sameCard = selectedValue(m_card) == preferred.connectionId;
        setEndpoints(sameCard ? preferred.endpoint : QString(), sameCard ? previousMap : std::nullopt);
    }

    void setEndpoints(const QString &preferred, std::optional<QString> previousMap = {})
    {
        const QSignalBlocker block(m_endpoint);
        m_endpoint->clear();
        if (m_card->currentIndex() >= 0) {
            QHash<QString, QString> labels;
            const auto endpoints = cardRouteEndpoints(m_cards.at(m_card->currentIndex()), &labels);
            for (const auto &endpoint : endpoints)
                m_endpoint->addItem(labels.value(endpoint), {}, endpoint);
            if (endpoints.isEmpty())
                m_endpoint->addItem(tr("默认端点"), {}, QString());
            selectValue(m_endpoint, preferred);
        }
        if (previousMap && selectedValue(m_endpoint) == preferred && configuredMapPath() == *previousMap)
            rebuild();
        else
            loadConfiguredMap();
    }

    QString configuredMapPath() const
    {
        const auto props = m_cards.value(m_card->currentIndex()).value("properties").toObject();
        const auto path = modbusMapFileForEndpoint(props, route().endpoint);
        return path.isEmpty() ? QString() : QDir(m_project.assetBaseDir()).absoluteFilePath(path);
    }

    void loadConfiguredMap()
    {
        const auto path = configuredMapPath();
        if (!path.isEmpty()) {
            loadSource(path, false);
        } else {
            resetMapping();
            m_selectedFile.clear();
            m_rows.clear();
            m_sheets.clear();
            m_map.reset();
            m_loadError.clear();
            m_decodingIssues.clear();
            m_sourceLabel->setText(tr("尚未选择点表"));
            m_sourceLabel->setToolTip({});
            m_sheetLabel->hide();
            m_sheet->hide();
            m_optionsBar->hide();
            sourceParsed();
        }
    }

    void resetEdits()
    {
        m_names.clear();
        m_checks.clear();
    }

    void resetMapping()
    {
        resetEdits();
        m_options.columns.clear();
        m_options.firstDataRow.reset();
        m_options.defaultRegOrder.clear();
    }

    void loadSource(const QString &path, bool explicitlySelected = true)
    {
        const QSignalBlocker block(m_sheet);
        m_sheet->clear();
        m_rows.clear();
        m_sheets.clear();
        m_map.reset();
        m_loadError.clear();
        m_decodingIssues.clear();
        resetMapping();
        const bool clipboard = path.isEmpty();
        const bool tabular = !path.endsWith(u".json", Qt::CaseInsensitive);
        m_selectedFile = explicitlySelected && !tabular ? path : QString();
        if (clipboard) {
            const auto text = QGuiApplication::clipboard()->text();
            if (text.trimmed().isEmpty())
                m_loadError = tr("剪贴板中没有点表文本");
            else
                m_rows = ModbusTable::readRows(text.toUtf8());
        } else if (!tabular) {
            m_map = ModbusMap::load(path, &m_loadError, &m_decodingIssues);
        } else if (path.endsWith(u".xlsx", Qt::CaseInsensitive)) {
            if (auto sheets = XlsxReader::load(path, &m_loadError)) {
                m_sheets = std::move(*sheets);
                for (const auto &sheet : std::as_const(m_sheets))
                    m_sheet->addItem(sheet.name);
                if (!m_sheets.isEmpty())
                    m_rows = m_sheets.first().rows;
            }
        } else {
            QFile file(path);
            if (file.open(QIODevice::ReadOnly)) {
                m_rows = ModbusTable::readRows(file.readAll());
                if (file.error() != QFileDevice::NoError)
                    m_loadError = file.errorString();
            } else
                m_loadError = file.errorString();
        }
        m_sourceLabel->setText(clipboard ? tr("剪贴板（%1 行）").arg(m_rows.size()) : QFileInfo(path).fileName());
        m_sourceLabel->setToolTip(clipboard ? m_sourceLabel->text() : QDir::toNativeSeparators(path));
        m_sheetLabel->setVisible(m_sheets.size() > 1);
        m_sheet->setVisible(m_sheets.size() > 1);
        m_optionsBar->setVisible(tabular);
        if (tabular && m_loadError.isEmpty())
            parseRows();
        else
            sourceParsed();
    }

    void parseRows()
    {
        m_loadError.clear();
        m_decodingIssues.clear();
        m_map = ModbusTable::fromRows(m_rows, m_options, &m_loadError, &m_decodingIssues);
        if (m_options.defaultRegOrder.isEmpty()) {
            const QSignalBlocker block(m_order);
            if (!selectValue(m_order, m_map ? m_map->device.defaultRegOrder : ModbusMapDevice{}.defaultRegOrder))
                m_order->setCurrentIndex(-1);
        }
        sourceParsed();
    }

    // A file whose only problems are registers with no equivalent here (string, wide bit fields, ...) still works as
    // the attached map, which leaves those registers out. A malformed file does not.
    bool canAttachFile() const
    {
        if (m_selectedFile.isEmpty() || !m_map)
            return false;
        if (m_decodingIssues.isEmpty())
            return m_save->isEnabled();
        const bool onlyUnsupported = std::all_of(m_decodingIssues.cbegin(), m_decodingIssues.cend(),
                                                 [](const ModbusMapIssue &issue) { return issue.unsupported; });
        return onlyUnsupported && m_map->diagnose(m_decodingIssues).size() == m_decodingIssues.size();
    }

    void sourceParsed()
    {
        if (m_map && m_map->points.size() > std::numeric_limits<int>::max()) {
            m_map.reset();
            m_loadError = tr("点表行数超出预览范围");
        }
        m_optionsBar->setEnabled(!m_rows.isEmpty());
        m_save->setEnabled(m_map && m_decodingIssues.isEmpty() && m_map->validate());
        rebuild();
    }

    void rebuild()
    {
        const QSignalBlocker block(m_table);
        m_table->setRowCount(0);
        m_plan.reset();
        m_rowProblems.clear();
        m_problem = m_loadError;
        if (m_map) {
            // Group overrides participate in the diff, including otherwise unchanged points.
            auto effective = *m_map;
            if (!m_keepGroup->isChecked()) {
                const auto group = m_group->currentText().trimmed();
                for (auto &point : effective.points)
                    point.group = group;
            }
            auto issues = m_decodingIssues;
            m_plan = planModbusPointSync(m_project, effective, route(), &m_problem, &issues);
            for (const auto &issue : std::as_const(issues))
                if (issue.pointIndex >= 0 && !m_rowProblems.contains(issue.pointIndex))
                    m_rowProblems.insert(issue.pointIndex, issue.message);
            m_table->setRowCount(static_cast<int>(effective.points.size()));
            for (int row = 0; row < m_table->rowCount(); ++row)
                showRow(row, effective.points.at(row));
        }
        if (m_card->count() == 0)
            m_problem = tr("请先在画布添加串口、TCP、UDP 或 MQTT 连接卡");
        updateSelection();
    }

    Action actionAt(int row) const { return m_plan ? m_plan->changes.at(row).action : Action::Invalid; }

    void showRow(int row, const ModbusMapPoint &p)
    {
        const auto action = actionAt(row);
        const bool create = action == Action::Create;
        const bool checkable = (create || action == Action::Update) && m_card->count() > 0;
        const auto plannedName = m_plan ? m_plan->changes.at(row).point.value("name").toString() : QString();
        const auto address = p.address < 0 ? QString() : ModbusMapAddress{p.area, p.address, p.bit}.preview();
        auto type = p.dataType;
        if (CommandEncoder::usesRegisterOrder(p.dataType))
            type += QStringLiteral(" · ") +
                    modbusMapOrderCode(p.regOrder.isEmpty() ? m_map->device.defaultRegOrder : p.regOrder);
        auto access = modbusAccessCode(p.access);
        if (p.writeFunction)
            access += QStringLiteral(" · FC%1").arg(p.writeFunction);
        const QStringList values{p.name,         address, type,
                                 scalingText(p), access,  create ? m_names.value(row, plannedName) : plannedName,
                                 p.group,        {}};
        for (int col = 0; col < Columns; ++col) {
            auto *cell = new QTableWidgetItem(values.at(col));
            auto flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
            if (col == SourceName) {
                cell->setCheckState(checkable && m_checks.value(row, true) ? Qt::Checked : Qt::Unchecked);
                if (checkable)
                    flags |= Qt::ItemIsUserCheckable;
                cell->setToolTip(p.description.isEmpty() ? p.key : p.key + u'\n' + p.description);
            } else {
                if (col == PointName && create)
                    flags |= Qt::ItemIsEditable;
                cell->setToolTip(cell->text());
            }
            cell->setFlags(flags);
            m_table->setItem(row, col, cell);
        }
    }

    void checkRows(bool visible)
    {
        const QSignalBlocker block(m_table);
        for (int row = 0; row < m_table->rowCount(); ++row) {
            auto *cell = m_table->item(row, SourceName);
            if (cell->flags().testFlag(Qt::ItemIsUserCheckable) && (!visible || !m_table->isRowHidden(row))) {
                cell->setCheckState(visible ? Qt::Checked : Qt::Unchecked);
                m_checks.insert(row, visible);
            }
        }
        updateSelection();
    }

    bool checked(int row) const { return m_table->item(row, SourceName)->checkState() == Qt::Checked; }

    void updateSelection()
    {
        const QSignalBlocker block(m_table);
        QHash<QString, int> newNames;
        for (int row = 0; row < m_table->rowCount(); ++row)
            if (checked(row) && actionAt(row) == Action::Create)
                ++newNames[m_table->item(row, PointName)->text().trimmed()];

        const auto query = m_search->text().trimmed();
        const auto base = m_optionsBar->isHidden() ? ModbusAddressBase::Auto : m_options.addressBase;
        const auto address = parseModbusMapAddress(query, {}, base);
        int added = 0, updated = 0, unchanged = 0, invalid = 0, selected = 0;
        bool validNames = true;
        for (int row = 0; row < m_table->rowCount(); ++row) {
            auto action = actionAt(row);
            auto *name = m_table->item(row, PointName);
            name->setToolTip(name->text());
            QString status;
            if (checked(row)) {
                ++selected;
                const auto value = name->text().trimmed();
                if (action == Action::Create &&
                    (value.isEmpty() || m_existingNames.contains(value) || newNames.value(value) > 1)) {
                    status = tr("数据点名称不能为空或重复");
                    action = Action::Invalid;
                    validNames = false;
                }
            }
            switch (action) {
            case Action::Create:
                ++added;
                status = tr("新增");
                break;
            case Action::Update:
                ++updated;
                status = tr("更新已有");
                break;
            case Action::SkipUnchanged:
                ++unchanged;
                status = tr("无变化（跳过）");
                break;
            case Action::Invalid:
                ++invalid;
                if (status.isEmpty())
                    status = m_rowProblems.value(row, m_problem);
                break;
            }
            auto *cell = m_table->item(row, Status);
            cell->setText(status);
            cell->setToolTip(status);
            const int filter = m_filter->currentIndex();
            const bool matchesAction = filter == 0 || (filter == 1 && action == Action::Create) ||
                                       (filter == 2 && action == Action::Update) ||
                                       (filter == 3 && action == Action::Invalid);
            const auto &p = m_map->points.at(row);
            const bool matchesAddress = address && p.area == address->area && p.address == address->address &&
                                        (address->bit < 0 || p.bit == address->bit);
            const bool matchesText = matchesAddress || p.name.contains(query, Qt::CaseInsensitive) ||
                                     p.key.contains(query, Qt::CaseInsensitive) ||
                                     name->text().contains(query, Qt::CaseInsensitive) ||
                                     m_table->item(row, ResolvedAddress)->text().contains(query, Qt::CaseInsensitive) ||
                                     m_table->item(row, Group)->text().contains(query, Qt::CaseInsensitive);
            m_table->setRowHidden(row, !matchesAction || !matchesText);
        }
        m_summary->setText(m_problem.isEmpty() ? tr("新增 %1 · 更新 %2 · 无变化 %3 · 异常 %4 · 已选 %5")
                                                     .arg(added)
                                                     .arg(updated)
                                                     .arg(unchanged)
                                                     .arg(invalid)
                                                     .arg(selected)
                                               : m_problem);
        // Registers the map cannot represent do not stop it from being attached; they are the rows left out.
        const bool attachOnly = unchanged > 0 && canAttachFile() &&
                                unchanged + m_decodingIssues.size() == m_table->rowCount();
        yesButton()->setEnabled((selected > 0 || attachOnly) && validNames && m_problem.isEmpty());
    }

    bool commit()
    {
        m_table->setFocus(); // Finish any in-place name edit before checking the selection.
        if (!m_map || !m_plan || !yesButton()->isEnabled())
            return false;
        const auto target = route();
        QString error;
        bool stale = false;
        bool attached = false;
        m_edits.change([&](Project &project) {
            // A modal dialog can run nested event loops. Never apply preview indices to a changed point list.
            const auto original = m_project.logic.value("points");
            if (project.logic.value("points") != original || project.enumTables != m_project.enumTables) {
                stale = true;
                return;
            }
            bool found = false;
            visitWidgets(project.widgets, [&](const QJsonObject &card) {
                if (card.value("id").toString() != target.connectionId)
                    return true;
                const auto endpoints = cardRouteEndpoints(card);
                found = supportsRouteTransport(card.value("type").toString(), RouteTransport::Modbus) &&
                        (endpoints.isEmpty() ? target.endpoint.isEmpty() : endpoints.contains(target.endpoint)) &&
                        card.value("properties").toObject().value("modbusSlave").toInt(1) ==
                            modbusRouteDefaultSlave(m_project, target) &&
                        modbusMapFileForEndpoint(card.value("properties").toObject(), target.endpoint) ==
                            modbusMapFileForEndpoint(m_cards.at(m_card->currentIndex()).value("properties").toObject(), target.endpoint);
                return false;
            });
            if (!found) {
                stale = true;
                return;
            }
            auto points = original.toArray();
            auto selectedMap = *m_map;
            selectedMap.points.clear();
            auto reserved = m_existingNames;
            QStringList names;
            QSet<qsizetype> uncheckedUpdates;
            for (int row = 0; row < m_table->rowCount(); ++row) {
                const auto &change = m_plan->changes.at(row);
                if (!checked(row)) {
                    if (change.action == Action::Update)
                        uncheckedUpdates.insert(change.projectIndex);
                    continue;
                }
                if (change.action != Action::Create && change.action != Action::Update)
                    continue;
                auto point = change.point;
                if (change.action == Action::Create) {
                    const auto name = m_table->item(row, PointName)->text().trimmed();
                    if (name.isEmpty() || reserved.contains(name)) {
                        error = tr("数据点名称不能为空或重复");
                        return;
                    }
                    point.insert("name", name);
                    reserved.insert(name);
                    points.append(point);
                } else
                    points.replace(change.projectIndex, point);
                auto source = m_map->points.at(row);
                source.name = point.value("name").toString();
                source.group = point.value("group").toString();
                names.append(source.name);
                selectedMap.points.append(std::move(source));
            }
            if (!names.isEmpty() && !selectedMap.validate(&error))
                return;
            // A partially valid file may supply selected points, but cannot serve as a runtime map.
            if (canAttachFile()) {
                attached = associateMap(project, m_cards.at(m_card->currentIndex()), target, m_selectedFile);
                if (!attached) {
                    stale = true;
                    return;
                }
            }
            if (names.isEmpty())
                return;
            project.logic.insert("points", points);
            for (const auto &point : std::as_const(selectedMap.points))
                addDataPointGroup(project, point.group);
            // An unchecked update alone cannot change a shared enum. Its definition can
            // still be needed by a selected row or another existing point.
            for (qsizetype i = 0; i < points.size(); ++i) {
                if (uncheckedUpdates.contains(i))
                    continue;
                const auto table = points.at(i).toObject().value("enumTable").toString();
                if (m_plan->enumUpdates.contains(table))
                    project.enumTables.insert(table, m_plan->enumUpdates.value(table));
            }
            imported = names;
        }, m_undoKey);
        if (stale) {
            refreshProject(target);
            if (m_problem.isEmpty())
                m_summary->setText(tr("工程已变化，请重新核对预览"));
        } else if (!error.isEmpty())
            m_summary->setText(error);
        return attached || !imported.isEmpty();
    }

    ProjectEdits m_edits;
    const QString m_undoKey = QUuid::createUuid().toString();
    QString m_selectedFile;
    Project m_project;
    QList<QJsonObject> m_cards;
    QSet<QString> m_existingNames;
    QList<XlsxSheet> m_sheets;
    QList<QStringList> m_rows;
    ModbusTableOptions m_options;
    std::optional<ModbusMap> m_map;
    QList<ModbusMapIssue> m_decodingIssues;
    std::optional<ModbusPointSyncPlan> m_plan;
    QHash<qsizetype, QString> m_rowProblems;
    QHash<int, QString> m_names;
    QHash<int, bool> m_checks;
    QString m_loadError, m_problem;
    ComboBox *m_card, *m_endpoint, *m_sheet, *m_order, *m_filter;
    BodyLabel *m_sourceLabel, *m_sheetLabel, *m_summary;
    QWidget *m_optionsBar;
    PushButton *m_save;
    FluentQt::LineEdit *m_search;
    FluentQt::EditableComboBox *m_group;
    FluentQt::CheckBox *m_keepGroup;
    FluentQt::TableWidget *m_table;
};
} // namespace

QStringList importModbusPoints(const ProjectEdits &edits, const DataRoute &preferred, QWidget *parent)
{
    ImportDialog dialog(edits, preferred, parent);
    return dialog.exec() == QDialog::Accepted ? dialog.imported : QStringList{};
}

bool exportModbusPoints(const Project &project, const DataRoute &preferred, QWidget *parent)
{
    // Keep the route choices and exported contents from the same workspace revision.
    const Project snapshot = project;
    using Source = std::tuple<QString, QString, int>;
    std::set<Source> sources;
    QHash<QString, int> defaults;
    const auto points = snapshot.logic.value("points").toArray();
    for (const auto &value : points) {
        const auto point = value.toObject();
        const auto binding = point.value("binding").toObject();
        if (!isDeviceDataPoint(point) || binding.value("parseMode").toString() != ParseMode::Modbus)
            continue;
        const DataRoute route{binding.value("sourceCardId").toString(), binding.value("sourceEndpoint").toString()};
        if (!defaults.contains(route.connectionId))
            defaults.insert(route.connectionId, modbusRouteDefaultSlave(snapshot, route));
        sources.emplace(route.connectionId, route.endpoint,
                        modbusPointSlave(binding, defaults.value(route.connectionId)));
    }
    if (sources.empty()) {
        notice(parent, QObject::tr("导出 Modbus 点表…"), QObject::tr("工程中还没有可导出的 Modbus 设备数据点。"));
        return false;
    }
    const QList<Source> choices(sources.begin(), sources.end());
    int index = 0;
    if (choices.size() > 1) {
        AppDialog dialog(QObject::tr("选择导出的连接与从站"), parent);
        dialog.setObjectName("modbusExportRouteDialog");
        dialog.setPreferredSize({560, 240});
        auto *routes = combo(dialog.widget(), "modbusExportRoute");
        int preferredCard = -1, preferredRoute = -1;
        for (const auto &[card, endpoint, slave] : choices) {
            if (card == preferred.connectionId) {
                if (preferredCard < 0)
                    preferredCard = routes->count();
                if (endpoint == preferred.endpoint && preferredRoute < 0)
                    preferredRoute = routes->count();
            }
            auto label = card.isEmpty() ? QObject::tr("自动连接") : card;
            if (!endpoint.isEmpty())
                label += QStringLiteral(" · ") + endpoint;
            routes->addItem(QObject::tr("%1 · 从站 %2").arg(label).arg(slave));
        }
        routes->setCurrentIndex(preferredRoute >= 0 ? preferredRoute : std::max(0, preferredCard));
        dialog.viewLayout()->addWidget(routes);
        if (dialog.exec() != QDialog::Accepted)
            return false;
        index = routes->currentIndex();
    }
    const auto &[card, endpoint, slave] = choices.at(index);
    QString error;
    const auto map = extractModbusMapFromProject(snapshot, {card, endpoint}, &error, slave);
    if (!map) {
        notice(parent, QObject::tr("导出 Modbus 点表…"), error);
        return false;
    }
    return !saveMap(*map, snapshot.assetBaseDir(), parent, true).isEmpty();
}
} // namespace fhmi
