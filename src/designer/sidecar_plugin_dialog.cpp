#include "designer/sidecar_plugin_dialog.h"

#include "core/i18n.h"
#include "core/project.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Dialogs/Dialog.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/CardWidget.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/InfoBar.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QItemSelectionModel>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {

namespace {

QString localizedPluginName(const SidecarPluginInfo &info)
{
    if (language() == kLanguageEnglish && !info.nameEn.isEmpty())
        return info.nameEn;
    return info.name.isEmpty() ? info.pluginId : info.name;
}

QString tierDisplayName(const QString &tier)
{
    if (tier == QLatin1String("project"))
        return SidecarPluginDialog::tr("工程内置");
    if (tier == QLatin1String("bundled"))
        return SidecarPluginDialog::tr("应用自带");
    if (tier == QLatin1String("user"))
        return SidecarPluginDialog::tr("用户目录");
    return SidecarPluginDialog::tr("外部目录");
}

void showToast(QWidget *parent, const QString &title, const QString &content, bool error, bool warning = false)
{
    using FluentQt::InfoBar;
    using FluentQt::InfoBarPosition;
    if (error) {
        InfoBar::error(title, content, Qt::Horizontal, true, 4500, InfoBarPosition::TopRight, parent);
    } else if (warning) {
        InfoBar::warning(title, content, Qt::Horizontal, true, 3500, InfoBarPosition::TopRight, parent);
    } else {
        InfoBar::success(title, content, Qt::Horizontal, true, 2500, InfoBarPosition::TopRight, parent);
    }
}

} // namespace

SidecarPluginDialog::SidecarPluginDialog(const QString &projectFilePath, const QJsonArray &projectWidgets,
                                         QWidget *parent)
    : AppDialog(tr("协议插件管理"), parent), m_projectFilePath(projectFilePath), m_projectWidgets(projectWidgets)
{
    setObjectName(QStringLiteral("sidecarPluginDialog"));
    setPreferredSize(QSize(980, 720));
    hideCancelButton();
    yesButton()->setText(tr("关闭"));

    auto *intro = new FluentQt::CaptionLabel(
        tr("管理外置协议插件（.fhmiplugin，基于 NDJSON-RPC 2.0 标准输入输出进程通信）。支持导入本地插件目录、创建示例模板以及一键导入插件声明的数据点。"),
        widget());
    intro->setWordWrap(true);
    viewLayout()->addWidget(intro);

    // Top action bar
    auto *actions = new QHBoxLayout;
    actions->setContentsMargins(0, 2, 0, 2);
    actions->setSpacing(8);

    m_importButton =
        new FluentQt::PrimaryPushButton(FluentQt::icon(FluentQt::FluentIcon::Add), tr("导入协议插件目录..."), widget());
    m_importButton->setObjectName(QStringLiteral("importSidecarPluginButton"));

    m_templateButton =
        new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::SaveAs), tr("创建示例插件模板..."), widget());
    m_templateButton->setObjectName(QStringLiteral("createPluginTemplateButton"));

    m_importPointsButton =
        new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Download), tr("一键导入声明点到工程数据点"), widget());
    m_importPointsButton->setObjectName(QStringLiteral("importPluginPointsButton"));

    m_removeButton = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Delete), tr("移除插件"), widget());
    m_removeButton->setObjectName(QStringLiteral("removeSidecarPluginButton"));

    actions->addWidget(m_importButton);
    actions->addWidget(m_templateButton);
    actions->addWidget(m_importPointsButton);
    actions->addStretch();
    actions->addWidget(m_removeButton);
    viewLayout()->addLayout(actions);

    // Main vertical split (matching WidgetPackDialog): full-width plugin table on top,
    // full-width details card & declared point catalog below so neither table clips or wraps.
    auto *splitter = new QSplitter(Qt::Vertical, widget());
    splitter->setChildrenCollapsible(false);

    m_table = new FluentQt::TableWidget(splitter);
    m_table->setObjectName(QStringLiteral("sidecarPluginTable"));
    configureTablePanel(m_table, 36);
    m_table->setWordWrap(false);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setColumnCount(7);
    m_table->setHorizontalHeaderLabels(
        {tr("名称"), tr("插件 ID"), tr("版本"), tr("入口类型"), tr("来源"), tr("声明点数"), tr("说明")});
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->horizontalHeader()->setSectionResizeMode(6, QHeaderView::Stretch);
    m_table->setColumnWidth(0, 146);
    m_table->setColumnWidth(1, 172);
    m_table->setColumnWidth(2, 66);
    m_table->setColumnWidth(3, 84);
    m_table->setColumnWidth(4, 96);
    m_table->setColumnWidth(5, 72);

    auto *detailCard = new FluentQt::CardWidget(splitter);
    detailCard->setObjectName(QStringLiteral("sidecarPluginDetailCard"));
    auto *detailLayout = new QVBoxLayout(detailCard);
    detailLayout->setContentsMargins(14, 12, 14, 12);
    detailLayout->setSpacing(6);

    m_detailTitle = new FluentQt::StrongBodyLabel(tr("插件详情与声明点位"), detailCard);
    m_detailTitle->setWordWrap(true);
    m_detailMeta = new FluentQt::CaptionLabel(detailCard);
    m_detailMeta->setWordWrap(true);
    m_detailMeta->setTextColor(QColor(0x60, 0x60, 0x60), QColor(0xB0, 0xB0, 0xB0));

    m_detailEntry = new FluentQt::CaptionLabel(detailCard);
    m_detailEntry->setWordWrap(true);
    m_detailEntry->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_pointsTable = new FluentQt::TableWidget(detailCard);
    m_pointsTable->setObjectName(QStringLiteral("sidecarPluginPointsTable"));
    configureTablePanel(m_pointsTable, 32);
    m_pointsTable->setWordWrap(false);
    m_pointsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_pointsTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_pointsTable->setColumnCount(5);
    m_pointsTable->setHorizontalHeaderLabels({tr("点位地址"), tr("名称"), tr("数据类型"), tr("权限"), tr("单位")});
    m_pointsTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_pointsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_pointsTable->setColumnWidth(1, 180);
    m_pointsTable->setColumnWidth(2, 110);
    m_pointsTable->setColumnWidth(3, 84);
    m_pointsTable->setColumnWidth(4, 96);

    detailLayout->addWidget(m_detailTitle);
    detailLayout->addWidget(m_detailMeta);
    detailLayout->addWidget(m_detailEntry);
    detailLayout->addWidget(m_pointsTable, 1);

    splitter->addWidget(m_table);
    splitter->addWidget(detailCard);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 5);
    splitter->setSizes({166, 396});
    viewLayout()->addWidget(splitter, 1);

    connect(m_importButton, &QPushButton::clicked, this, &SidecarPluginDialog::importPluginDir);
    connect(m_templateButton, &QPushButton::clicked, this, &SidecarPluginDialog::createStarterTemplate);
    connect(m_importPointsButton, &QPushButton::clicked, this, &SidecarPluginDialog::importDeclaredPoints);
    connect(m_removeButton, &QPushButton::clicked, this, &SidecarPluginDialog::removeSelectedPlugin);
    connect(m_table, &QTableWidget::currentCellChanged, this, [this]() { updateSelectionDetails(); });
    connect(m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this]() { updateSelectionDetails(); });

    refreshPlugins();
}

void SidecarPluginDialog::refreshPlugins(const QString &selectPluginId)
{
    QString keepId = selectPluginId;
    if (keepId.isEmpty()) {
        const int cur = m_table->currentRow();
        if (cur >= 0 && cur < m_plugins.size())
            keepId = m_plugins.at(cur).pluginId;
    }

    m_plugins = SidecarPluginRegistry::instance().installedPlugins();
    m_table->setRowCount(int(m_plugins.size()));

    int rowToSelect = m_plugins.isEmpty() ? -1 : 0;
    for (int i = 0; i < m_plugins.size(); ++i) {
        const SidecarPluginInfo &info = m_plugins.at(i);
        if (!keepId.isEmpty() && info.pluginId == keepId)
            rowToSelect = i;

        auto *nameItem = new QTableWidgetItem(localizedPluginName(info));
        auto *idItem = new QTableWidgetItem(info.pluginId);
        auto *verItem = new QTableWidgetItem(info.version);
        auto *entryItem = new QTableWidgetItem(info.entryType);
        entryItem->setTextAlignment(Qt::AlignCenter);
        auto *tierItem = new QTableWidgetItem(tierDisplayName(info.sourceTier));
        tierItem->setTextAlignment(Qt::AlignCenter);
        auto *ptsItem = new QTableWidgetItem(QString::number(info.points.size()));
        ptsItem->setTextAlignment(Qt::AlignCenter);
        auto *descItem = new QTableWidgetItem(info.description);
        descItem->setToolTip(info.description);

        m_table->setItem(i, 0, nameItem);
        m_table->setItem(i, 1, idItem);
        m_table->setItem(i, 2, verItem);
        m_table->setItem(i, 3, entryItem);
        m_table->setItem(i, 4, tierItem);
        m_table->setItem(i, 5, ptsItem);
        m_table->setItem(i, 6, descItem);
    }

    if (rowToSelect >= 0)
        m_table->selectRow(rowToSelect);
    updateSelectionDetails();
}

void SidecarPluginDialog::updateSelectionDetails()
{
    const int row = m_table->currentRow();
    if (row < 0 || row >= m_plugins.size()) {
        m_detailTitle->setText(tr("插件详情与声明点位"));
        m_detailMeta->setText(
            m_plugins.isEmpty()
                ? tr("暂无已发现的协议插件，可点击“导入协议插件目录...”或“创建示例插件模板...”开始。")
                : tr("在左侧列表中选择一个协议插件以查看其声明点位和入口命令。"));
        m_detailEntry->clear();
        m_pointsTable->setRowCount(0);
        m_importPointsButton->setEnabled(false);
        m_removeButton->setEnabled(false);
        return;
    }

    const SidecarPluginInfo &info = m_plugins.at(row);
    m_detailTitle->setText(
        QStringLiteral("%1 (%2 v%3)").arg(localizedPluginName(info), info.pluginId, info.version));

    QStringList metaParts;
    if (!info.author.isEmpty())
        metaParts.append(tr("作者：%1").arg(info.author));
    metaParts.append(tr("来源：%1").arg(tierDisplayName(info.sourceTier)));
    if (!info.defaultEndpoint.isEmpty())
        metaParts.append(tr("默认端点：%1").arg(info.defaultEndpoint));
    metaParts.append(tr("默认周期：%1 ms").arg(info.defaultPeriodMs));
    if (!info.description.isEmpty())
        metaParts.append(info.description);
    m_detailMeta->setText(metaParts.join(QStringLiteral("  ·  ")));

    QString resolvedEntry;
    QString resolveErr;
    const QString entryPath = SidecarPluginRegistry::resolveEntryExecutablePath(info, &resolvedEntry, &resolveErr)
                                  ? QDir::toNativeSeparators(resolvedEntry)
                                  : info.entryCommand;
    m_detailEntry->setText(tr("入口命令（%1）：%2").arg(info.entryType, entryPath));

    m_pointsTable->setRowCount(int(info.points.size()));
    for (int i = 0; i < info.points.size(); ++i) {
        const SidecarPointDecl &pt = info.points.at(i);
        auto *addrItem = new QTableWidgetItem(pt.address);
        addrItem->setToolTip(pt.address);
        auto *labelItem = new QTableWidgetItem(pt.label);
        auto *typeItem = new QTableWidgetItem(pt.dataType);
        typeItem->setTextAlignment(Qt::AlignCenter);
        auto *accItem = new QTableWidgetItem(pt.access);
        accItem->setTextAlignment(Qt::AlignCenter);
        auto *unitItem = new QTableWidgetItem(pt.unit);
        unitItem->setTextAlignment(Qt::AlignCenter);

        m_pointsTable->setItem(i, 0, addrItem);
        m_pointsTable->setItem(i, 1, labelItem);
        m_pointsTable->setItem(i, 2, typeItem);
        m_pointsTable->setItem(i, 3, accItem);
        m_pointsTable->setItem(i, 4, unitItem);
    }

    m_importPointsButton->setEnabled(!info.points.isEmpty());
    const bool removable =
        info.sourceTier == QLatin1String("user") || info.sourceTier == QLatin1String("project");
    m_removeButton->setEnabled(removable);
    m_removeButton->setToolTip(removable ? tr("从对应目录移除此协议插件")
                                         : tr("应用自带协议插件为只读，无法移除"));
}

QList<QPair<QString, QString>> SidecarPluginDialog::matchingPluginCards(const QString &pluginId) const
{
    QList<QPair<QString, QString>> exact;
    visitWidgets(m_projectWidgets, [&](const QJsonObject &widget) {
        if (widget.value(QStringLiteral("type")).toString() != QLatin1String("PluginConfigCard"))
            return true;
        const QString id = widget.value(QStringLiteral("id")).toString();
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        const QString title = props.value(QStringLiteral("title")).toString(id);
        const QString pid = props.value(QStringLiteral("pluginId")).toString().trimmed();
        if (pid == pluginId) {
            const QString label = title == id ? id : QStringLiteral("%1 (%2)").arg(title, id);
            exact.append({id, label});
        }
        return true;
    });
    return exact;
}

void SidecarPluginDialog::importPluginDir()
{
    const QString srcDir = QFileDialog::getExistingDirectory(this, tr("选择协议插件目录 (.fhmiplugin)"));
    if (srcDir.isEmpty())
        return;

    SidecarPluginInfo validated;
    QString error;
    if (!SidecarPluginRegistry::validatePluginDir(srcDir, QStringLiteral("explicit"), &validated, &error)) {
        showToast(this, tr("协议插件校验失败"), error, true);
        return;
    }

    auto &registry = SidecarPluginRegistry::instance();
    QString targetDir = registry.userPluginDir();

    if (!m_projectFilePath.trimmed().isEmpty()) {
        const QString projectDir = registry.projectPluginDir(m_projectFilePath);
        if (!projectDir.isEmpty()) {
            FluentQt::MessageBox choice(
                tr("选择协议插件安装位置"),
                tr("已校验协议插件“%1”（%2 v%3）。请选择安装到用户目录（所有工程共享），还是嵌入当前工程目录 plugins/（随工程携带）：")
                    .arg(localizedPluginName(validated), validated.pluginId, validated.version),
                this);
            choice.yesButton()->setText(tr("嵌入当前工程目录"));
            choice.cancelButton()->setText(tr("取消"));
            auto *userBtn = new FluentQt::PushButton(choice.buttonGroup());
            userBtn->setText(tr("安装到用户目录"));
            initExtraDialogButton(userBtn);
            choice.buttonLayout()->insertWidget(1, userBtn, 1, Qt::AlignVCenter);
            bool chooseUser = false;
            connect(userBtn, &QPushButton::clicked, &choice, [&choice, &chooseUser]() {
                chooseUser = true;
                choice.reject();
            });
            const int res = choice.exec();
            if (res == QDialog::Accepted) {
                targetDir = projectDir;
            } else if (!chooseUser) {
                return;
            }
        }
    }

    QString installedDir;
    if (!registry.installPluginDir(srcDir, targetDir, &installedDir, &error)) {
        showToast(this, tr("导入协议插件失败"), error, true);
        return;
    }

    refreshPlugins(validated.pluginId);
    emit pluginsChanged();
    showToast(this, tr("协议插件已导入"), QDir::toNativeSeparators(installedDir), false);
}

void SidecarPluginDialog::createStarterTemplate()
{
    AppDialog prompt(tr("创建示例协议插件模板"), this);
    prompt.setObjectName(QStringLiteral("createSidecarTemplateDialog"));
    prompt.setPreferredSize(QSize(600, 330));

    auto *form = new QFormLayout;
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);

    auto *idEdit = new FluentQt::LineEdit(prompt.widget());
    idEdit->setObjectName(QStringLiteral("starterPluginIdEdit"));
    idEdit->setText(QStringLiteral("acme.demo_device"));
    idEdit->setPlaceholderText(tr("至少两段小写标识，如 acme.beckhoff"));

    auto *dirLayout = new QHBoxLayout;
    dirLayout->setContentsMargins(0, 0, 0, 0);
    dirLayout->setSpacing(6);
    auto *dirEdit = new FluentQt::LineEdit(prompt.widget());
    dirEdit->setObjectName(QStringLiteral("starterPluginDirEdit"));
    const QString defaultDir = !m_projectFilePath.trimmed().isEmpty()
                                   ? SidecarPluginRegistry::instance().projectPluginDir(m_projectFilePath)
                                   : SidecarPluginRegistry::instance().userPluginDir();
    dirEdit->setText(QDir::toNativeSeparators(defaultDir));
    dirEdit->setCursorPosition(0);
    auto *browseBtn = new FluentQt::PushButton(tr("选择目录..."), prompt.widget());
    dirLayout->addWidget(dirEdit, 1);
    dirLayout->addWidget(browseBtn);
    connect(browseBtn, &QPushButton::clicked, &prompt, [&prompt, dirEdit]() {
        const QString picked = QFileDialog::getExistingDirectory(&prompt, tr("选择保存示例插件的父目录"), dirEdit->text());
        if (!picked.isEmpty()) {
            dirEdit->setText(QDir::toNativeSeparators(picked));
            dirEdit->setCursorPosition(0);
        }
    });

    auto *hint = new FluentQt::CaptionLabel(
        tr("将在所选目录下生成 <pluginId>.fhmiplugin/，包含标准 plugin.json 清单与可运行的 Python 3 NDJSON-RPC 2.0 示例脚本。"),
        prompt.widget());
    hint->setWordWrap(true);

    form->addRow(tr("插件 ID"), idEdit);
    form->addRow(tr("输出目录"), dirLayout);
    prompt.viewLayout()->addLayout(form);
    prompt.viewLayout()->addWidget(hint);

    prompt.setValidator([idEdit, dirEdit]() {
        const bool okId = SidecarPluginRegistry::isValidPluginId(idEdit->text().trimmed());
        idEdit->setError(!okId);
        return okId && !dirEdit->text().trimmed().isEmpty();
    });

    if (prompt.exec() != QDialog::Accepted)
        return;

    const QString pluginId = idEdit->text().trimmed();
    const QString targetParent = dirEdit->text().trimmed();
    QString createdDir;
    QString error;
    if (!SidecarPluginRegistry::writeStarterPluginTemplate(targetParent, pluginId, &createdDir, &error)) {
        showToast(this, tr("创建示例插件模板失败"), error, true);
        return;
    }

    auto &registry = SidecarPluginRegistry::instance();
    registry.discoverDefaultPlugins();
    if (!m_projectFilePath.trimmed().isEmpty())
        registry.discoverPluginsForProjectPath(m_projectFilePath);
    refreshPlugins(pluginId);
    emit pluginsChanged();
    showToast(this, tr("已创建示例插件模板"), QDir::toNativeSeparators(createdDir), false);
}

void SidecarPluginDialog::importDeclaredPoints()
{
    const int row = m_table->currentRow();
    if (row < 0 || row >= m_plugins.size())
        return;
    const SidecarPluginInfo &info = m_plugins.at(row);
    if (info.points.isEmpty())
        return;

    const auto cards = matchingPluginCards(info.pluginId);
    if (cards.isEmpty()) {
        showToast(this, tr("未找到匹配的协议插件卡片"),
                  tr("请先在画布中添加或配置插件 ID 为 %1 的协议插件连接卡片，再导入声明点。").arg(info.pluginId),
                  false, true);
        return;
    }
    QString chosenCardId;
    if (cards.size() == 1) {
        chosenCardId = cards.first().first;
    } else if (cards.size() > 1) {
        AppDialog pick(tr("选择目标协议插件卡片"), this);
        pick.setPreferredSize(QSize(440, 240));
        auto *form = new QFormLayout;
        auto *box = new FluentQt::ComboBox(pick.widget());
        for (const auto &[id, label] : cards)
            box->addItem(label, {}, id);
        form->addRow(tr("目标卡片"), box);
        pick.viewLayout()->addLayout(form);
        if (pick.exec() != QDialog::Accepted)
            return;
        chosenCardId = selectedValue(box);
    }

    emit importPointsRequested(info.pluginId, chosenCardId, info.points);
}

void SidecarPluginDialog::removeSelectedPlugin()
{
    const int row = m_table->currentRow();
    if (row < 0 || row >= m_plugins.size())
        return;
    const SidecarPluginInfo info = m_plugins.at(row);
    if (info.sourceTier != QLatin1String("user") && info.sourceTier != QLatin1String("project"))
        return;

    FluentQt::MessageBox confirm(
        tr("移除协议插件？"),
        tr("将删除%1中的协议插件“%2”（%3）。")
            .arg(tierDisplayName(info.sourceTier), localizedPluginName(info), info.pluginId),
        this);
    confirm.yesButton()->setText(tr("移除"));
    confirm.cancelButton()->setText(tr("取消"));
    if (confirm.exec() != QDialog::Accepted)
        return;

    QString error;
    if (!SidecarPluginRegistry::instance().removePlugin(info.pluginId, true, &error)) {
        showToast(this, tr("移除失败"), error, true);
        return;
    }
    refreshPlugins();
    emit pluginsChanged();
    showToast(this, tr("已移除协议插件"), info.pluginId, false);
}

} // namespace fhmi
