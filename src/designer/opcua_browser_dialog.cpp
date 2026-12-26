#include "designer/opcua_browser_dialog.h"

#include "comm/opcua/opcua_client.h"
#include "core/binding.h"
#include "core/project_logic.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/Selection.h>

#include <QtCore/QDateTime>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QTreeWidgetItem>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {
namespace {

constexpr int RoleNodeId = Qt::UserRole;
constexpr int RoleLoaded = Qt::UserRole + 1;
constexpr int RoleLoading = Qt::UserRole + 2;
constexpr int RolePlaceholder = Qt::UserRole + 3;
constexpr int RoleNodeClass = Qt::UserRole + 4;
constexpr int RoleItemToken = Qt::UserRole + 5;

enum BatchColumn
{
    BatchSelect = 0,
    BatchDisplayName,
    BatchPointName,
    BatchNodeId,
    BatchDataType,
    BatchAccess,
    BatchValue,
    BatchColumnCount,
};

enum PickColumn
{
    PickDisplayName = 0,
    PickNodeId,
    PickDataType,
    PickAccess,
    PickValue,
    PickColumnCount,
};

QString canonicalNodeIdString(const QString &raw)
{
    OpcUa::NodeId parsed;
    if (OpcUa::parseNodeId(raw, &parsed))
        return parsed.canonical;
    return raw.trimmed();
}

OpcUa::BrowseNode normalizeBrowseNode(OpcUa::BrowseNode node)
{
    node.nodeId = canonicalNodeIdString(node.nodeId);
    return node;
}

QString mapOpcUaDataType(const QString &raw)
{
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty())
        return QStringLiteral("Auto");

    const QStringList supported = OpcUa::dataTypes();
    for (const QString &candidate : supported) {
        if (candidate.compare(trimmed, Qt::CaseInsensitive) == 0)
            return candidate;
    }

    const QString lower = trimmed.toLower();
    if (lower == QLatin1String("bool"))
        return QStringLiteral("Boolean");
    if (lower == QLatin1String("int8"))
        return QStringLiteral("SByte");
    if (lower == QLatin1String("uint8"))
        return QStringLiteral("Byte");
    if (lower == QLatin1String("single") || lower == QLatin1String("float32"))
        return QStringLiteral("Float");
    if (lower == QLatin1String("float64"))
        return QStringLiteral("Double");
    return QStringLiteral("Auto");
}

QString nodeDisplayLabel(const OpcUa::BrowseNode &node)
{
    if (!node.displayName.trimmed().isEmpty())
        return node.displayName.trimmed();
    if (!node.browseName.trimmed().isEmpty())
        return node.browseName.trimmed();
    return node.nodeId;
}

QString suggestedPointName(const OpcUa::BrowseNode &node)
{
    if (!node.displayName.trimmed().isEmpty())
        return node.displayName.trimmed();
    const QString browse = node.browseName.trimmed();
    if (!browse.isEmpty()) {
        const qsizetype colon = browse.indexOf(QLatin1Char(':'));
        if (colon >= 0 && colon + 1 < browse.size()) {
            const QString stripped = browse.mid(colon + 1).trimmed();
            if (!stripped.isEmpty())
                return stripped;
        }
        return browse;
    }
    if (!node.nodeId.trimmed().isEmpty())
        return node.nodeId.trimmed();
    return QStringLiteral("OpcUaPoint");
}

QString deduplicatedName(const QString &base, const QSet<QString> &used)
{
    const QString clean = base.trimmed().isEmpty() ? QStringLiteral("OpcUaPoint") : base.trimmed();
    if (!used.contains(clean))
        return clean;
    for (int suffix = 2;; ++suffix) {
        const QString candidate = clean + QLatin1Char('_') + QString::number(suffix);
        if (!used.contains(candidate))
            return candidate;
    }
}

OpcUa::Point buildOpcUaPoint(const OpcUa::BrowseNode &node)
{
    OpcUa::Point pt;
    if (!OpcUa::parseNodeId(node.nodeId, &pt.nodeId))
        pt.nodeId.canonical = node.nodeId.trimmed();
    pt.dataType = mapOpcUaDataType(node.dataType);
    pt.samplingMs = 0;
    pt.access = node.writable ? QStringLiteral("RW") : QStringLiteral("R");
    return pt;
}

QString formatBrowseValue(const QVariant &value)
{
    if (!value.isValid() || value.isNull())
        return QStringLiteral("—");
    switch (value.typeId()) {
    case QMetaType::Bool:
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    case QMetaType::Float:
    case QMetaType::Double:
        return QString::number(value.toDouble(), 'g', 10);
    case QMetaType::QByteArray:
        return QString::fromLatin1(value.toByteArray().toHex(' '));
    case QMetaType::QDateTime:
        return value.toDateTime().toString(Qt::ISODate);
    default:
        return value.toString();
    }
}

OpcUa::Config configFromCardProperties(const QJsonObject &props)
{
    if (const auto parsed = OpcUa::config(props))
        return *parsed;
    OpcUa::Config fallback;
    const QString url = props.value(QStringLiteral("endpointUrl")).toString().trimmed();
    if (!url.isEmpty())
        fallback.endpointUrl = url;
    const QString policy = props.value(QStringLiteral("securityPolicy")).toString();
    if (!policy.isEmpty())
        fallback.securityPolicy = policy;
    const QString mode = props.value(QStringLiteral("securityMode")).toString();
    if (!mode.isEmpty())
        fallback.securityMode = mode;
    const QString auth = props.value(QStringLiteral("authMode")).toString();
    if (!auth.isEmpty())
        fallback.authMode = auth;
    fallback.username = props.value(QStringLiteral("username")).toString();
    fallback.trustAnyServerCertificate = props.value(QStringLiteral("trustAnyServerCertificate")).toBool(false);
    return fallback;
}

QTreeWidgetItem *makePlaceholderItem(QTreeWidgetItem *parent, const QString &text)
{
    auto *placeholder = new QTreeWidgetItem(parent);
    placeholder->setText(0, text);
    placeholder->setData(0, RolePlaceholder, true);
    placeholder->setFlags(Qt::ItemIsEnabled);
    return placeholder;
}

} // namespace

OpcUaBrowserDialog::OpcUaBrowserDialog(const Project &project, Mode mode, QWidget *parent,
                                       const QString &preferredCardId)
    : AppDialog(mode == Mode::BatchImportPoints ? tr("OPC UA 在线浏览并批量导入数据点") : tr("选择 OPC UA 节点"),
                parent),
      m_project(project), m_mode(mode)
{
    setObjectName(QStringLiteral("opcuaBrowserDialog"));
    setMinimumSize(980, 580);
    setPreferredSize(QSize(1160, 640));

    buildUi();
    loadProjectCards(preferredCardId);
    updateActionState();
}

OpcUaBrowserDialog::~OpcUaBrowserDialog() { ++m_browseGen; }

void OpcUaBrowserDialog::setPkiDirForTest(const QString &dir) { m_pkiDir = dir; }

void OpcUaBrowserDialog::buildUi()
{
    auto *body = widget();

    // Top Connection Bar
    auto *connBox = new QVBoxLayout;
    connBox->setContentsMargins(0, 0, 0, 0);
    connBox->setSpacing(8);

    auto *connRow1 = new QHBoxLayout;
    connRow1->setContentsMargins(0, 0, 0, 0);
    connRow1->setSpacing(8);

    connRow1->addWidget(new FluentQt::StrongBodyLabel(tr("连接卡片"), body));
    m_cardCombo = new FluentQt::ComboBox(body);
    m_cardCombo->setObjectName(QStringLiteral("opcuaBrowseCardCombo"));
    m_cardCombo->setMinimumWidth(180);
    connRow1->addWidget(m_cardCombo);

    connRow1->addWidget(new FluentQt::StrongBodyLabel(tr("端点地址"), body));
    m_endpointEdit = new FluentQt::LineEdit(body);
    m_endpointEdit->setObjectName(QStringLiteral("opcuaBrowseEndpoint"));
    m_endpointEdit->setPlaceholderText(tr("opc.tcp://127.0.0.1:4840"));
    m_endpointEdit->setClearButtonEnabled(true);
    connRow1->addWidget(m_endpointEdit, 1);

    m_connectButton = new FluentQt::PrimaryPushButton(tr("连接并浏览"), body);
    m_connectButton->setObjectName(QStringLiteral("opcuaBrowseConnectButton"));
    connRow1->addWidget(m_connectButton);
    connBox->addLayout(connRow1);

    auto *connRow2 = new QHBoxLayout;
    connRow2->setContentsMargins(0, 0, 0, 0);
    connRow2->setSpacing(8);

    connRow2->addWidget(new FluentQt::CaptionLabel(tr("安全策略"), body));
    m_securityCombo = new FluentQt::ComboBox(body);
    m_securityCombo->setObjectName(QStringLiteral("opcuaBrowseSecurityCombo"));
    m_securityCombo->addItem(tr("None"), {}, QStringLiteral("None|None"));
    m_securityCombo->addItem(tr("Basic256Sha256 · 签名"), {}, QStringLiteral("Basic256Sha256|Sign"));
    m_securityCombo->addItem(tr("Basic256Sha256 · 加密"), {}, QStringLiteral("Basic256Sha256|SignAndEncrypt"));
    m_securityCombo->setMinimumWidth(170);
    connRow2->addWidget(m_securityCombo);

    connRow2->addWidget(new FluentQt::CaptionLabel(tr("认证方式"), body));
    m_authCombo = new FluentQt::ComboBox(body);
    m_authCombo->setObjectName(QStringLiteral("opcuaBrowseAuthCombo"));
    m_authCombo->addItem(tr("匿名"), {}, QStringLiteral("Anonymous"));
    m_authCombo->addItem(tr("用户名密码"), {}, QStringLiteral("Username"));
    m_authCombo->setMinimumWidth(112);
    connRow2->addWidget(m_authCombo);

    m_credentialsWidget = new QWidget(body);
    auto *credLayout = new QHBoxLayout(m_credentialsWidget);
    credLayout->setContentsMargins(0, 0, 0, 0);
    credLayout->setSpacing(6);
    credLayout->addWidget(new FluentQt::CaptionLabel(tr("用户名"), m_credentialsWidget));
    m_usernameEdit = new FluentQt::LineEdit(m_credentialsWidget);
    m_usernameEdit->setObjectName(QStringLiteral("opcuaBrowseUsername"));
    m_usernameEdit->setPlaceholderText(tr("用户名"));
    m_usernameEdit->setMinimumWidth(110);
    credLayout->addWidget(m_usernameEdit);
    credLayout->addWidget(new FluentQt::CaptionLabel(tr("密码"), m_credentialsWidget));
    m_passwordEdit = new FluentQt::PasswordLineEdit(m_credentialsWidget);
    m_passwordEdit->setObjectName(QStringLiteral("opcuaBrowsePassword"));
    m_passwordEdit->setPlaceholderText(tr("密码"));
    m_passwordEdit->setMinimumWidth(120);
    credLayout->addWidget(m_passwordEdit);
    connRow2->addWidget(m_credentialsWidget);

    m_trustCertCheck = new FluentQt::CheckBox(tr("信任服务端证书"), body);
    m_trustCertCheck->setObjectName(QStringLiteral("opcuaBrowseTrustCertCheck"));
    m_trustCertCheck->setChecked(true);
    connRow2->addWidget(m_trustCertCheck);
    connRow2->addStretch(1);
    connBox->addLayout(connRow2);

    m_statusLabel = new FluentQt::CaptionLabel(tr("请选择或输入 OPC UA 端点，点击“连接并浏览”加载地址空间"), body);
    m_statusLabel->setObjectName(QStringLiteral("opcuaBrowseStatus"));
    m_statusLabel->setWordWrap(true);
    connBox->addWidget(m_statusLabel);

    viewLayout()->addLayout(connBox);

    // Main Split View
    auto *splitter = new QSplitter(Qt::Horizontal, body);
    splitter->setChildrenCollapsible(false);

    // Left pane: Address Space Tree
    auto *leftPane = new QWidget(splitter);
    auto *leftLayout = new QVBoxLayout(leftPane);
    leftLayout->setContentsMargins(0, 0, 4, 0);
    leftLayout->setSpacing(6);
    leftLayout->addWidget(new FluentQt::StrongBodyLabel(tr("地址空间"), leftPane));

    m_tree = new FluentQt::TreeWidget(leftPane);
    m_tree->setObjectName(QStringLiteral("opcuaAddressTree"));
    m_tree->setBorderVisible(true);
    m_tree->setBorderRadius(6);
    m_tree->setHeaderHidden(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setAnimated(false);
    m_tree->header()->setStretchLastSection(true);
    leftLayout->addWidget(m_tree, 1);

    // Right pane: Discovered Variables Table
    auto *rightPane = new QWidget(splitter);
    auto *rightLayout = new QVBoxLayout(rightPane);
    rightLayout->setContentsMargins(4, 0, 0, 0);
    rightLayout->setSpacing(6);

    auto *rightHeader = new QHBoxLayout;
    rightHeader->setContentsMargins(0, 0, 0, 0);
    rightHeader->setSpacing(8);
    rightHeader->addWidget(new FluentQt::StrongBodyLabel(tr("发现的变量"), rightPane));
    rightHeader->addStretch(1);
    if (m_mode == Mode::BatchImportPoints) {
        rightHeader->addWidget(new FluentQt::CaptionLabel(tr("业务分类"), rightPane));
        m_groupCombo = new FluentQt::EditableComboBox(rightPane);
        m_groupCombo->setObjectName(QStringLiteral("opcuaImportGroupCombo"));
        m_groupCombo->addItem(QString());
        m_groupCombo->addItems(dataPointGroups(m_project.logic));
        m_groupCombo->setPlaceholderText(tr("目标分类（可留空）"));
        m_groupCombo->setClearButtonEnabled(true);
        m_groupCombo->setMinimumWidth(160);
        rightHeader->addWidget(m_groupCombo);
    }
    rightLayout->addLayout(rightHeader);

    auto *filterBar = new QHBoxLayout;
    filterBar->setContentsMargins(0, 0, 0, 0);
    filterBar->setSpacing(6);

    m_searchEdit = new FluentQt::LineEdit(rightPane);
    m_searchEdit->setObjectName(QStringLiteral("opcuaVariableSearch"));
    m_searchEdit->setPlaceholderText(tr("筛选变量名、NodeId 或类型"));
    m_searchEdit->setClearButtonEnabled(true);
    filterBar->addWidget(m_searchEdit, 1);

    if (m_mode == Mode::BatchImportPoints) {
        m_selectAllButton = new FluentQt::PushButton(tr("全选"), rightPane);
        m_selectAllButton->setObjectName(QStringLiteral("opcuaSelectAllButton"));
        m_clearSelectionButton = new FluentQt::PushButton(tr("清空"), rightPane);
        m_clearSelectionButton->setObjectName(QStringLiteral("opcuaClearSelectionButton"));
        filterBar->addWidget(m_selectAllButton);
        filterBar->addWidget(m_clearSelectionButton);
    }
    rightLayout->addLayout(filterBar);

    m_table = new FluentQt::TableWidget(rightPane);
    m_table->setObjectName(QStringLiteral("opcuaVariableTable"));
    configureTablePanel(m_table, 36);
    m_table->setWordWrap(false);
    m_table->setTextElideMode(Qt::ElideMiddle);
    m_table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_table->verticalHeader()->setDefaultSectionSize(36);
    auto *header = m_table->horizontalHeader();
    header->setStretchLastSection(true);
    header->setSectionResizeMode(QHeaderView::Interactive);
    if (m_mode == Mode::BatchImportPoints) {
        m_table->setColumnCount(BatchColumnCount);
        m_table->setHorizontalHeaderLabels(
            {tr("选择"), tr("显示名称"), tr("工程数据点名"), tr("NodeId"), tr("数据类型"), tr("权限"), tr("当前值")});
        m_table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
        m_table->setColumnWidth(BatchSelect, 52);
        m_table->setColumnWidth(BatchDisplayName, 148);
        m_table->setColumnWidth(BatchPointName, 148);
        m_table->setColumnWidth(BatchNodeId, 200);
        m_table->setColumnWidth(BatchDataType, 92);
        m_table->setColumnWidth(BatchAccess, 64);
        m_table->setColumnWidth(BatchValue, 96);
    } else {
        m_table->setColumnCount(PickColumnCount);
        m_table->setHorizontalHeaderLabels({tr("显示名称"), tr("NodeId"), tr("数据类型"), tr("权限"), tr("当前值")});
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setColumnWidth(PickDisplayName, 145);
        m_table->setColumnWidth(PickNodeId, 240);
        m_table->setColumnWidth(PickDataType, 88);
        m_table->setColumnWidth(PickAccess, 56);
        m_table->setColumnWidth(PickValue, 110);
    }
    enableHorizontalWheelScroll(m_table);
    rightLayout->addWidget(m_table, 1);

    splitter->addWidget(leftPane);
    splitter->addWidget(rightPane);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 4);
    splitter->setSizes({230, 880});
    viewLayout()->addWidget(splitter, 1);

    // Bottom Summary & Action Bar (uses AppDialog's native PrimaryPushButton yesButton + cancelButton)
    m_summaryLabel = new FluentQt::CaptionLabel(body);
    m_summaryLabel->setObjectName(QStringLiteral("opcuaBrowseSummary"));
    m_summaryLabel->setWordWrap(true);
    viewLayout()->addWidget(m_summaryLabel);

    yesButton()->setObjectName(QStringLiteral("opcuaBrowseAcceptButton"));
    yesButton()->setText(m_mode == Mode::BatchImportPoints ? tr("导入所选数据点") : tr("选择此节点"));
    yesButton()->setDefault(false);
    yesButton()->setAutoDefault(false);
    yesButton()->setEnabled(false);
    cancelButton()->setText(tr("取消"));
    cancelButton()->setAutoDefault(false);

    setValidator([this] {
        return m_mode == Mode::BatchImportPoints ? !m_checkedOrder.isEmpty() : pickedNode().has_value();
    });

    // Signal wiring
    connect(m_cardCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this](int) { applySelectedCard(); });
    connect(m_authCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this](int) { updateAuthFieldsVisibility(); });
    connect(m_connectButton, &QPushButton::clicked, this, &OpcUaBrowserDialog::connectAndBrowse);
    connect(m_endpointEdit, &QLineEdit::returnPressed, this, &OpcUaBrowserDialog::connectAndBrowse);
    connect(m_usernameEdit, &QLineEdit::returnPressed, this, &OpcUaBrowserDialog::connectAndBrowse);
    connect(m_passwordEdit, &QLineEdit::returnPressed, this, &OpcUaBrowserDialog::connectAndBrowse);

    connect(m_tree, &QTreeWidget::itemExpanded, this, &OpcUaBrowserDialog::onTreeItemExpanded);
    connect(m_tree, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem *current, QTreeWidgetItem *) { onTreeItemActivated(current); });
    connect(m_tree, &QTreeWidget::itemClicked, this,
            [this](QTreeWidgetItem *item, int) { onTreeItemActivated(item); });

    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &) { applyVariableFilter(); });

    if (m_mode == Mode::BatchImportPoints) {
        connect(m_selectAllButton, &QPushButton::clicked, this, [this] { setVisibleRowsChecked(true); });
        connect(m_clearSelectionButton, &QPushButton::clicked, this, &OpcUaBrowserDialog::clearAllSelections);
        connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *cell) {
            if (!cell)
                return;
            const int row = cell->row();
            auto *selectItem = m_table->item(row, BatchSelect);
            if (!selectItem)
                return;
            const QString nodeId = selectItem->data(Qt::UserRole).toString();
            if (nodeId.isEmpty())
                return;

            if (cell->column() == BatchSelect) {
                if (cell->checkState() == Qt::Checked) {
                    const auto nodeIt = m_nodeById.constFind(nodeId);
                    if (nodeIt != m_nodeById.cend()) {
                        auto *nameItem = m_table->item(row, BatchPointName);
                        const QString name = nameItem ? nameItem->text().trimmed() : QString();
                        CheckedVariable checked;
                        checked.node = nodeIt.value();
                        checked.customName = name;
                        m_checkedVars.insert(nodeId, checked);
                        if (!m_checkedOrder.contains(nodeId))
                            m_checkedOrder.append(nodeId);
                    }
                } else {
                    m_checkedVars.remove(nodeId);
                    m_checkedOrder.removeAll(nodeId);
                }
                updateActionState();
            } else if (cell->column() == BatchPointName) {
                const QString trimmed = cell->text().trimmed();
                m_editedNames.insert(nodeId, trimmed);
                auto it = m_checkedVars.find(nodeId);
                if (it != m_checkedVars.end())
                    it.value().customName = trimmed;
            }
        });
    } else {
        connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] { updateActionState(); });
        connect(m_table, &QTableWidget::currentCellChanged, this,
                [this](int, int, int, int) { updateActionState(); });
        connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
            if (row >= 0 && row < m_table->rowCount() && !m_table->isRowHidden(row)) {
                m_table->selectRow(row);
                updateActionState();
                if (yesButton()->isEnabled())
                    yesButton()->click();
            }
        });
    }
}

void OpcUaBrowserDialog::loadProjectCards(const QString &preferredCardId)
{
    m_cards.clear();
    visitWidgets(m_project.widgets, [&](const QJsonObject &widget) {
        if (widget.value(QStringLiteral("type")).toString() != QLatin1String("OpcUaConfigCard"))
            return true;
        const QString id = widget.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            return true;
        const QJsonObject props = widget.value(QStringLiteral("properties")).toObject();
        CardEntry entry;
        entry.id = id;
        entry.title = props.value(QStringLiteral("title")).toString().trimmed();
        entry.config = configFromCardProperties(props);
        m_cards.append(entry);
        return true;
    });

    {
        const QSignalBlocker block(m_cardCombo);
        m_cardCombo->clear();
        for (const CardEntry &card : m_cards) {
            const QString label = (!card.title.isEmpty() && card.title != card.id)
                                      ? QStringLiteral("%1 · %2").arg(card.id, card.title)
                                      : card.id;
            m_cardCombo->addItem(label, {}, card.id);
        }
        m_cardCombo->addItem(tr("自定义端点"), {}, QString());

        int initialIndex = 0;
        if (!preferredCardId.isEmpty()) {
            const int found = m_cardCombo->findData(preferredCardId);
            if (found >= 0)
                initialIndex = found;
        }
        m_cardCombo->setCurrentIndex(initialIndex);
    }
    applySelectedCard();
}

void OpcUaBrowserDialog::resetBrowseState()
{
    ++m_browseGen;
    m_itemsByToken.clear();
    m_nodeById.clear();
    m_childrenByParentId.clear();
    m_currentVars.clear();
    m_checkedVars.clear();
    m_checkedOrder.clear();
    m_editedNames.clear();

    if (m_tree) {
        const QSignalBlocker treeBlock(m_tree);
        m_tree->clear();
    }
    if (m_table) {
        const QSignalBlocker tableBlock(m_table);
        m_table->setRowCount(0);
    }
    updateActionState();
}

void OpcUaBrowserDialog::applySelectedCard()
{
    const QString cardId = selectedCardId();
    if (m_hasAppliedCard && cardId != m_lastAppliedCardKey)
        resetBrowseState();
    m_hasAppliedCard = true;
    m_lastAppliedCardKey = cardId;

    const CardEntry *selected = nullptr;
    for (const CardEntry &card : m_cards) {
        if (card.id == cardId) {
            selected = &card;
            break;
        }
    }

    if (selected) {
        m_endpointEdit->setText(selected->config.endpointUrl);
        QString secKey = QStringLiteral("None|None");
        if (selected->config.securityPolicy == QLatin1String("Basic256Sha256") &&
            selected->config.securityMode == QLatin1String("Sign")) {
            secKey = QStringLiteral("Basic256Sha256|Sign");
        } else if (selected->config.securityPolicy == QLatin1String("Basic256Sha256") &&
                   selected->config.securityMode == QLatin1String("SignAndEncrypt")) {
            secKey = QStringLiteral("Basic256Sha256|SignAndEncrypt");
        }
        const int secIdx = m_securityCombo->findData(secKey);
        m_securityCombo->setCurrentIndex(secIdx >= 0 ? secIdx : 0);

        const int authIdx = m_authCombo->findData(selected->config.authMode);
        m_authCombo->setCurrentIndex(authIdx >= 0 ? authIdx : 0);
        m_usernameEdit->setText(selected->config.username);
        m_passwordEdit->setText(selected->config.password);
        m_trustCertCheck->setChecked(selected->config.trustAnyServerCertificate);
    } else {
        if (m_endpointEdit->text().trimmed().isEmpty())
            m_endpointEdit->setText(QStringLiteral("opc.tcp://127.0.0.1:4840"));
        m_trustCertCheck->setChecked(true);
    }
    updateAuthFieldsVisibility();
    updateCustomEndpointStatusHint();
}

void OpcUaBrowserDialog::updateAuthFieldsVisibility()
{
    const bool useUsername = m_authCombo->currentData().toString() == QLatin1String("Username");
    m_credentialsWidget->setVisible(useUsername);
}

void OpcUaBrowserDialog::updateCustomEndpointStatusHint()
{
    if (selectedCardId().isEmpty()) {
        m_statusLabel->setText(tr("当前使用自定义端点浏览，导入后请在工程中关联或新建 OPC UA 连接卡片"));
    } else if (m_tree->topLevelItemCount() == 0) {
        m_statusLabel->setText(tr("已载入卡片 %1 配置，点击“连接并浏览”加载地址空间").arg(selectedCardId()));
    }
}

QString OpcUaBrowserDialog::selectedCardId() const
{
    return m_cardCombo ? m_cardCombo->currentData().toString() : QString();
}

OpcUa::Config OpcUaBrowserDialog::currentConfig() const
{
    OpcUa::Config cfg;
    const QString cardId = selectedCardId();
    for (const CardEntry &card : m_cards) {
        if (card.id == cardId) {
            cfg = card.config;
            break;
        }
    }
    cfg.endpointUrl = m_endpointEdit->text().trimmed();

    const QString sec = m_securityCombo->currentData().toString();
    if (sec == QLatin1String("Basic256Sha256|Sign")) {
        cfg.securityPolicy = QStringLiteral("Basic256Sha256");
        cfg.securityMode = QStringLiteral("Sign");
    } else if (sec == QLatin1String("Basic256Sha256|SignAndEncrypt")) {
        cfg.securityPolicy = QStringLiteral("Basic256Sha256");
        cfg.securityMode = QStringLiteral("SignAndEncrypt");
    } else {
        cfg.securityPolicy = QStringLiteral("None");
        cfg.securityMode = QStringLiteral("None");
    }

    const QString auth = m_authCombo->currentData().toString();
    cfg.authMode = auth.isEmpty() ? QStringLiteral("Anonymous") : auth;
    if (cfg.authMode == QLatin1String("Username")) {
        cfg.username = m_usernameEdit->text();
        cfg.password = m_passwordEdit->text();
    } else {
        cfg.username.clear();
        cfg.password.clear();
    }
    cfg.trustAnyServerCertificate = m_trustCertCheck->isChecked();
    return cfg;
}

void OpcUaBrowserDialog::connectAndBrowse()
{
    const OpcUa::Config cfg = currentConfig();
    if (cfg.endpointUrl.isEmpty()) {
        m_statusLabel->setText(tr("请输入 OPC UA 端点地址（如 opc.tcp://127.0.0.1:4840）"));
        return;
    }

    resetBrowseState();

    QTreeWidgetItem *root = nullptr;
    {
        const QSignalBlocker treeBlock(m_tree);
        m_tree->clear();
        root = new QTreeWidgetItem(m_tree);
        const quint64 token = ++m_nextItemToken;
        root->setText(0, QStringLiteral("Objects (ns=0;i=85)"));
        root->setToolTip(0, QStringLiteral("ns=0;i=85"));
        root->setData(0, RoleNodeId, QStringLiteral("ns=0;i=85"));
        root->setData(0, RoleNodeClass, QStringLiteral("Object"));
        root->setData(0, RoleLoaded, false);
        root->setData(0, RoleLoading, false);
        root->setData(0, RolePlaceholder, false);
        root->setData(0, RoleItemToken, QVariant::fromValue(token));
        m_itemsByToken.insert(token, root);
        makePlaceholderItem(root, tr("正在加载…"));
        m_tree->setCurrentItem(root);
        root->setExpanded(true);
    }

    m_statusLabel->setText(tr("正在连接并浏览 %1…").arg(cfg.endpointUrl));
    browseNode(root, true);
}

void OpcUaBrowserDialog::browseNode(QTreeWidgetItem *item, bool refreshVariablesOnFinish)
{
    if (!item || item->data(0, RolePlaceholder).toBool())
        return;
    if (item->data(0, RoleLoaded).toBool() || item->data(0, RoleLoading).toBool())
        return;

    const QString parentNodeId = item->data(0, RoleNodeId).toString();
    const quint64 token = item->data(0, RoleItemToken).toULongLong();
    if (parentNodeId.isEmpty() || token == 0)
        return;

    item->setData(0, RoleLoading, true);
    if (item->childCount() == 0)
        makePlaceholderItem(item, tr("正在加载…"));

    const quint64 gen = m_browseGen;
    const OpcUa::Config cfg = currentConfig();
    const QString browseTarget = (parentNodeId == QLatin1String("ns=0;i=85")) ? QString() : parentNodeId;

    OpcUaClient::browseEndpointAsync(
        cfg, browseTarget, this,
        [this, gen, token, parentNodeId, refreshVariablesOnFinish](QList<OpcUa::BrowseNode> nodes, QString error) {
            if (gen != m_browseGen)
                return;
            QTreeWidgetItem *target = m_itemsByToken.value(token, nullptr);
            if (!target)
                return;

            target->setData(0, RoleLoading, false);

            if (!error.isEmpty()) {
                {
                    const QSignalBlocker block(m_tree);
                    while (target->childCount() > 0)
                        delete target->takeChild(0);
                    if (parentNodeId != QLatin1String("ns=0;i=85")) {
                        makePlaceholderItem(target, tr("正在加载…"));
                        target->setExpanded(false);
                    }
                }
                m_statusLabel->setText(tr("浏览失败：%1").arg(error));
                return;
            }

            QList<OpcUa::BrowseNode> normalized;
            normalized.reserve(nodes.size());
            int variableCount = 0;
            for (const OpcUa::BrowseNode &rawNode : nodes) {
                const OpcUa::BrowseNode node = normalizeBrowseNode(rawNode);
                normalized.append(node);
                if (!node.nodeId.isEmpty())
                    m_nodeById.insert(node.nodeId, node);
                if (node.nodeClass == QLatin1String("Variable"))
                    ++variableCount;
            }
            m_childrenByParentId.insert(parentNodeId, normalized);
            target->setData(0, RoleLoaded, true);

            {
                const QSignalBlocker block(m_tree);
                while (target->childCount() > 0)
                    delete target->takeChild(0);

                for (const OpcUa::BrowseNode &node : normalized) {
                    auto *child = new QTreeWidgetItem(target);
                    const quint64 childToken = ++m_nextItemToken;
                    const QString label = nodeDisplayLabel(node);
                    child->setText(0, label);
                    child->setToolTip(0, QStringLiteral("%1 (%2)").arg(label, node.nodeId));
                    child->setData(0, RoleNodeId, node.nodeId);
                    child->setData(0, RoleNodeClass, node.nodeClass);
                    child->setData(0, RoleLoaded, !node.hasChildren);
                    child->setData(0, RoleLoading, false);
                    child->setData(0, RolePlaceholder, false);
                    child->setData(0, RoleItemToken, QVariant::fromValue(childToken));
                    m_itemsByToken.insert(childToken, child);
                    if (node.hasChildren)
                        makePlaceholderItem(child, tr("正在加载…"));
                }
                if (parentNodeId == QLatin1String("ns=0;i=85"))
                    target->setExpanded(true);
            }

            if (selectedCardId().isEmpty()) {
                m_statusLabel->setText(tr("已加载 %1 个子节点（含 %2 个变量） · 当前使用自定义端点，导入后请关联 OPC UA 连接卡片")
                                           .arg(normalized.size())
                                           .arg(variableCount));
            } else {
                m_statusLabel->setText(
                    tr("已加载 %1 个子节点（含 %2 个变量）").arg(normalized.size()).arg(variableCount));
            }

            if (refreshVariablesOnFinish || m_tree->currentItem() == target)
                populateVariablesForItem(target);
        },
        m_pkiDir);
}

void OpcUaBrowserDialog::onTreeItemExpanded(QTreeWidgetItem *item)
{
    if (!item || item->data(0, RolePlaceholder).toBool())
        return;
    if (!item->data(0, RoleLoaded).toBool() && !item->data(0, RoleLoading).toBool()) {
        m_statusLabel->setText(tr("正在加载节点 %1…").arg(item->text(0)));
        browseNode(item, m_tree->currentItem() == item);
    }
}

void OpcUaBrowserDialog::onTreeItemActivated(QTreeWidgetItem *item)
{
    if (!item || item->data(0, RolePlaceholder).toBool())
        return;

    const bool loaded = item->data(0, RoleLoaded).toBool();
    const bool loading = item->data(0, RoleLoading).toBool();
    if (!loaded && !loading) {
        if (item->data(0, RoleNodeClass).toString() == QLatin1String("Variable"))
            populateVariablesForItem(item);
        m_statusLabel->setText(tr("正在加载节点 %1…").arg(item->text(0)));
        browseNode(item, true);
        return;
    }
    populateVariablesForItem(item);
}

void OpcUaBrowserDialog::populateVariablesForItem(QTreeWidgetItem *item)
{
    m_currentVars.clear();
    QString selectedVariableNodeId;
    if (item && !item->data(0, RolePlaceholder).toBool()) {
        const QString nodeId = item->data(0, RoleNodeId).toString();
        QSet<QString> seen;
        const auto selfIt = m_nodeById.constFind(nodeId);
        if (selfIt != m_nodeById.cend() && selfIt.value().nodeClass == QLatin1String("Variable")) {
            m_currentVars.append(selfIt.value());
            seen.insert(nodeId);
            selectedVariableNodeId = nodeId;
        }
        const QList<OpcUa::BrowseNode> children = m_childrenByParentId.value(nodeId);
        for (const OpcUa::BrowseNode &child : children) {
            if (child.nodeClass == QLatin1String("Variable") && !seen.contains(child.nodeId)) {
                m_currentVars.append(child);
                seen.insert(child.nodeId);
            }
        }
    }

    const QStringList existingNames = dataPointNames(m_project.logic);
    QSet<QString> existingSet(existingNames.cbegin(), existingNames.cend());

    {
        const QSignalBlocker block(m_table);
        m_table->setRowCount(0);

        for (const OpcUa::BrowseNode &node : m_currentVars) {
            const int row = m_table->rowCount();
            m_table->insertRow(row);

            const QString display = nodeDisplayLabel(node);
            const QString dataType = mapOpcUaDataType(node.dataType);
            const QString access = node.writable ? QStringLiteral("RW") : QStringLiteral("R");
            const QString valueText = formatBrowseValue(node.value);

            if (m_mode == Mode::BatchImportPoints) {
                const bool isChecked = m_checkedVars.contains(node.nodeId);
                QString pointName;
                if (m_editedNames.contains(node.nodeId)) {
                    pointName = m_editedNames.value(node.nodeId);
                } else if (isChecked && !m_checkedVars.value(node.nodeId).customName.isEmpty()) {
                    pointName = m_checkedVars.value(node.nodeId).customName;
                } else {
                    pointName = deduplicatedName(suggestedPointName(node), existingSet);
                }
                existingSet.insert(pointName);

                auto *checkCell = new QTableWidgetItem();
                checkCell->setData(Qt::UserRole, node.nodeId);
                checkCell->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
                checkCell->setCheckState(isChecked ? Qt::Checked : Qt::Unchecked);
                m_table->setItem(row, BatchSelect, checkCell);

                const QStringList texts{display, pointName, node.nodeId, dataType, access, valueText};
                for (int col = BatchDisplayName; col < BatchColumnCount; ++col) {
                    const QString &text = texts.at(col - BatchDisplayName);
                    auto *cell = new QTableWidgetItem(text);
                    cell->setToolTip(text);
                    Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
                    if (col == BatchPointName)
                        flags |= Qt::ItemIsEditable;
                    cell->setFlags(flags);
                    m_table->setItem(row, col, cell);
                }
            } else {
                const QStringList texts{display, node.nodeId, dataType, access, valueText};
                for (int col = 0; col < PickColumnCount; ++col) {
                    auto *cell = new QTableWidgetItem(texts.at(col));
                    cell->setToolTip(texts.at(col));
                    cell->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                    if (col == PickDisplayName)
                        cell->setData(Qt::UserRole, node.nodeId);
                    m_table->setItem(row, col, cell);
                }
            }
        }

        if (!selectedVariableNodeId.isEmpty() && m_table->rowCount() > 0)
            m_table->selectRow(0);
    }

    applyVariableFilter();
    updateActionState();
}

void OpcUaBrowserDialog::applyVariableFilter()
{
    const QString query = m_searchEdit->text().trimmed();
    for (int row = 0; row < m_table->rowCount(); ++row) {
        bool matches = query.isEmpty();
        if (!matches) {
            const int startCol = (m_mode == Mode::BatchImportPoints) ? BatchDisplayName : PickDisplayName;
            const int endCol = (m_mode == Mode::BatchImportPoints) ? BatchDataType : PickDataType;
            for (int col = startCol; col <= endCol; ++col) {
                if (const auto *cell = m_table->item(row, col);
                    cell && cell->text().contains(query, Qt::CaseInsensitive)) {
                    matches = true;
                    break;
                }
            }
        }
        m_table->setRowHidden(row, !matches);
    }
    if (m_mode == Mode::PickSingleNode) {
        const auto selected = m_table->selectedItems();
        if (!selected.isEmpty() && m_table->isRowHidden(selected.first()->row()))
            m_table->clearSelection();
        updateActionState();
    }
}

void OpcUaBrowserDialog::setVisibleRowsChecked(bool checked)
{
    if (m_mode != Mode::BatchImportPoints)
        return;

    {
        const QSignalBlocker block(m_table);
        for (int row = 0; row < m_table->rowCount(); ++row) {
            if (m_table->isRowHidden(row))
                continue;
            auto *selectItem = m_table->item(row, BatchSelect);
            if (!selectItem)
                continue;
            const QString nodeId = selectItem->data(Qt::UserRole).toString();
            selectItem->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
            if (checked) {
                const auto nodeIt = m_nodeById.constFind(nodeId);
                if (nodeIt != m_nodeById.cend()) {
                    auto *nameItem = m_table->item(row, BatchPointName);
                    CheckedVariable entry;
                    entry.node = nodeIt.value();
                    entry.customName = nameItem ? nameItem->text().trimmed() : QString();
                    m_checkedVars.insert(nodeId, entry);
                    if (!m_checkedOrder.contains(nodeId))
                        m_checkedOrder.append(nodeId);
                }
            } else {
                m_checkedVars.remove(nodeId);
                m_checkedOrder.removeAll(nodeId);
            }
        }
    }
    updateActionState();
}

void OpcUaBrowserDialog::clearAllSelections()
{
    if (m_mode != Mode::BatchImportPoints)
        return;

    m_checkedVars.clear();
    m_checkedOrder.clear();
    {
        const QSignalBlocker block(m_table);
        for (int row = 0; row < m_table->rowCount(); ++row) {
            if (auto *selectItem = m_table->item(row, BatchSelect))
                selectItem->setCheckState(Qt::Unchecked);
        }
    }
    updateActionState();
}

void OpcUaBrowserDialog::updateActionState()
{
    if (m_mode == Mode::BatchImportPoints) {
        const qsizetype count = m_checkedOrder.size();
        m_summaryLabel->setText(tr("已选 %1 个变量").arg(count));
        yesButton()->setEnabled(count > 0);
    } else {
        const auto picked = pickedNode();
        if (picked) {
            m_summaryLabel->setText(tr("已选节点：%1（%2 · %3）")
                                        .arg(picked->suggestedName, picked->point.nodeId.canonical,
                                             picked->point.dataType));
        } else {
            m_summaryLabel->setText(tr("请在右侧表格中选择一个变量节点"));
        }
        yesButton()->setEnabled(picked.has_value());
    }
}

QString OpcUaBrowserDialog::selectedGroup() const
{
    return m_groupCombo ? m_groupCombo->currentText().trimmed() : QString();
}

QList<QJsonObject> OpcUaBrowserDialog::selectedPointObjects() const
{
    QList<QJsonObject> result;
    if (m_mode != Mode::BatchImportPoints)
        return result;

    const QStringList existingNames = dataPointNames(m_project.logic);
    QSet<QString> usedNames(existingNames.cbegin(), existingNames.cend());
    const QString group = selectedGroup();
    const QString cardId = selectedCardId();

    for (const QString &nodeId : m_checkedOrder) {
        const auto it = m_checkedVars.constFind(nodeId);
        if (it == m_checkedVars.cend())
            continue;
        const CheckedVariable &entry = it.value();

        const QString desired = entry.customName.trimmed().isEmpty() ? suggestedPointName(entry.node)
                                                                     : entry.customName.trimmed();
        const QString uniqueName = deduplicatedName(desired, usedNames);
        usedNames.insert(uniqueName);

        const OpcUa::Point pt = buildOpcUaPoint(entry.node);
        QJsonObject opcuaObj;
        opcuaObj.insert(QStringLiteral("nodeId"), pt.nodeId.canonical);
        opcuaObj.insert(QStringLiteral("dataType"), pt.dataType);
        opcuaObj.insert(QStringLiteral("samplingMs"), pt.samplingMs);
        opcuaObj.insert(QStringLiteral("access"), pt.access);

        QJsonObject binding;
        binding.insert(QStringLiteral("parseMode"), ParseMode::OpcUa);
        if (!cardId.isEmpty())
            binding.insert(QStringLiteral("sourceCardId"), cardId);
        binding.insert(QStringLiteral("opcua"), opcuaObj);

        QJsonObject pointObj;
        pointObj.insert(QStringLiteral("name"), uniqueName);
        if (!group.isEmpty())
            pointObj.insert(QStringLiteral("group"), group);
        pointObj.insert(QStringLiteral("binding"), binding);
        result.append(pointObj);
    }
    return result;
}

std::optional<OpcUaBrowserDialog::PickedNode> OpcUaBrowserDialog::pickedNode() const
{
    if (m_mode != Mode::PickSingleNode || !m_table)
        return std::nullopt;

    const auto selected = m_table->selectedItems();
    if (selected.isEmpty())
        return std::nullopt;
    const int row = selected.first()->row();
    if (row < 0 || row >= m_table->rowCount() || m_table->isRowHidden(row))
        return std::nullopt;

    const auto *item = m_table->item(row, PickDisplayName);
    if (!item)
        return std::nullopt;
    const QString nodeId = item->data(Qt::UserRole).toString();
    const auto it = m_nodeById.constFind(nodeId);
    if (it == m_nodeById.cend())
        return std::nullopt;

    PickedNode result;
    result.sourceCardId = selectedCardId();
    result.point = buildOpcUaPoint(it.value());
    result.suggestedName = suggestedPointName(it.value());
    return result;
}

} // namespace fhmi
