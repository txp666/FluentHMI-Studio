#include "designer/widget_pack_dialog.h"

#include "core/i18n.h"
#include "core/project.h"
#include "core/widget_meta.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Dialogs/Dialog.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/CardWidget.h>
#include <FluentQtWidgets/Widgets/InfoBar.h>
#include <FluentQtWidgets/Widgets/Label.h>

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QItemSelectionModel>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {

namespace {

QString localizedPackName(const WidgetPackInfo &info)
{
    if (language() == kLanguageEnglish && !info.nameEn.isEmpty()) {
        return info.nameEn;
    }
    return info.name.isEmpty() ? info.packId : info.name;
}

QString tierDisplayName(const QString &tier)
{
    if (tier == QLatin1String("project")) {
        return WidgetPackDialog::tr("工程目录");
    }
    if (tier == QLatin1String("bundled")) {
        return WidgetPackDialog::tr("内置");
    }
    if (tier == QLatin1String("user")) {
        return WidgetPackDialog::tr("用户库");
    }
    return WidgetPackDialog::tr("外部文件");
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

bool copyFileAtomically(const QString &srcPath, const QString &dstPath, QString *error)
{
    QFile src(srcPath);
    if (!src.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = WidgetPackDialog::tr("无法读取控件包 %1：%2")
                         .arg(QDir::toNativeSeparators(srcPath), src.errorString());
        }
        return false;
    }
    const QByteArray bytes = src.readAll();
    src.close();

    const QString dstDir = QFileInfo(dstPath).absolutePath();
    if (!QDir().mkpath(dstDir)) {
        if (error) {
            *error = WidgetPackDialog::tr("无法创建目录：%1").arg(QDir::toNativeSeparators(dstDir));
        }
        return false;
    }
    QSaveFile dst(dstPath);
    if (!dst.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) {
            *error = WidgetPackDialog::tr("无法写入控件包 %1：%2")
                         .arg(QDir::toNativeSeparators(dstPath), dst.errorString());
        }
        return false;
    }
    if (dst.write(bytes) != bytes.size() || !dst.commit()) {
        if (error) {
            *error = WidgetPackDialog::tr("保存控件包失败：%1").arg(dst.errorString());
        }
        return false;
    }
    return true;
}

} // namespace

WidgetPackDialog::WidgetPackDialog(const QString &projectFilePath, const QJsonArray &projectWidgets, QWidget *parent)
    : AppDialog(tr("控件包管理"), parent), m_projectFilePath(projectFilePath), m_projectWidgets(projectWidgets)
{
    setObjectName(QStringLiteral("widgetPackDialog"));
    setPreferredSize(QSize(800, 600));
    hideCancelButton();
    yesButton()->setText(tr("关闭"));

    auto *intro = new FluentQt::CaptionLabel(
        tr("管理声明式 SVG 扩展控件包（.fhmipack）。支持用户库导入、嵌入当前工程目录以随 Git 共享，以及导出示例模板。"),
        widget());
    intro->setWordWrap(true);
    viewLayout()->addWidget(intro);

    // Top action bar
    auto *actions = new QHBoxLayout;
    actions->setContentsMargins(0, 2, 0, 2);
    actions->setSpacing(8);

    m_importButton =
        new FluentQt::PrimaryPushButton(FluentQt::icon(FluentQt::FluentIcon::Add), tr("导入控件包 (.fhmipack)..."), widget());
    m_importButton->setObjectName(QStringLiteral("importWidgetPackButton"));

    m_embedButton =
        new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Folder), tr("嵌入当前工程目录"), widget());
    m_embedButton->setObjectName(QStringLiteral("embedProjectPacksButton"));

    m_templateButton =
        new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::SaveAs), tr("导出示例模板..."), widget());
    m_templateButton->setObjectName(QStringLiteral("exportPackTemplateButton"));

    m_removeButton = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Delete), tr("移除用户包"), widget());
    m_removeButton->setObjectName(QStringLiteral("removeWidgetPackButton"));

    actions->addWidget(m_importButton);
    actions->addWidget(m_embedButton);
    actions->addWidget(m_templateButton);
    actions->addStretch();
    actions->addWidget(m_removeButton);
    viewLayout()->addLayout(actions);

    // Installed packs table
    m_table = new FluentQt::TableWidget(widget());
    m_table->setObjectName(QStringLiteral("widgetPackTable"));
    configureTablePanel(m_table, 36);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setColumnCount(6);
    m_table->setHorizontalHeaderLabels(
        {tr("控件包名称"), tr("包标识 (Pack ID)"), tr("版本"), tr("控件数"), tr("来源"), tr("文件路径")});
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
    m_table->setColumnWidth(0, 150);
    m_table->setColumnWidth(1, 125);
    m_table->setColumnWidth(2, 68);
    m_table->setColumnWidth(3, 64);
    m_table->setColumnWidth(4, 96);
    viewLayout()->addWidget(m_table, 3);

    // Detail preview card
    auto *detailCard = new FluentQt::CardWidget(widget());
    detailCard->setObjectName(QStringLiteral("widgetPackDetailCard"));
    auto *detailLayout = new QVBoxLayout(detailCard);
    detailLayout->setContentsMargins(14, 10, 14, 10);
    detailLayout->setSpacing(6);

    m_detailTitle = new FluentQt::StrongBodyLabel(tr("包含控件"), detailCard);
    m_detailMeta = new FluentQt::CaptionLabel(detailCard);
    m_detailMeta->setWordWrap(true);
    m_detailMeta->setTextColor(QColor(0x60, 0x60, 0x60), QColor(0xB0, 0xB0, 0xB0));

    m_widgetList = new FluentQt::TableWidget(detailCard);
    m_widgetList->setObjectName(QStringLiteral("widgetPackWidgetsTable"));
    configureTablePanel(m_widgetList, 32);
    m_widgetList->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_widgetList->setSelectionMode(QAbstractItemView::NoSelection);
    m_widgetList->setColumnCount(4);
    m_widgetList->setHorizontalHeaderLabels({tr("显示名称"), tr("控件类型"), tr("分类"), tr("数据模式")});
    m_widgetList->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_widgetList->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_widgetList->setColumnWidth(0, 140);
    m_widgetList->setColumnWidth(2, 110);
    m_widgetList->setColumnWidth(3, 90);
    m_widgetList->setMinimumHeight(130);

    detailLayout->addWidget(m_detailTitle);
    detailLayout->addWidget(m_detailMeta);
    detailLayout->addWidget(m_widgetList, 1);
    viewLayout()->addWidget(detailCard, 2);

    connect(m_importButton, &QPushButton::clicked, this, &WidgetPackDialog::importPack);
    connect(m_embedButton, &QPushButton::clicked, this, &WidgetPackDialog::embedProjectPacks);
    connect(m_templateButton, &QPushButton::clicked, this, &WidgetPackDialog::exportStarterTemplate);
    connect(m_removeButton, &QPushButton::clicked, this, &WidgetPackDialog::removeSelectedPack);
    connect(m_table, &QTableWidget::currentCellChanged, this, [this]() { updateSelectionDetails(); });
    connect(m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this]() { updateSelectionDetails(); });

    refreshPacks();
}

void WidgetPackDialog::refreshPacks(const QString &selectPackId)
{
    QString keepId = selectPackId;
    if (keepId.isEmpty()) {
        const int cur = m_table->currentRow();
        if (cur >= 0 && cur < m_packs.size()) {
            keepId = m_packs.at(cur).packId;
        }
    }

    m_packs = SvgWidgetPackRegistry::instance().installedPacks();
    m_table->setRowCount(int(m_packs.size()));

    int rowToSelect = m_packs.isEmpty() ? -1 : 0;
    for (int i = 0; i < m_packs.size(); ++i) {
        const WidgetPackInfo &info = m_packs.at(i);
        if (!keepId.isEmpty() && info.packId == keepId) {
            rowToSelect = i;
        }
        const QString nativePath = QDir::toNativeSeparators(info.filePath);
        auto *nameItem = new QTableWidgetItem(localizedPackName(info));
        auto *idItem = new QTableWidgetItem(info.packId);
        auto *verItem = new QTableWidgetItem(info.version);
        auto *countItem = new QTableWidgetItem(QString::number(info.widgetTypes.size()));
        countItem->setTextAlignment(Qt::AlignCenter);
        auto *tierItem = new QTableWidgetItem(tierDisplayName(info.sourceTier));
        tierItem->setTextAlignment(Qt::AlignCenter);
        auto *pathItem = new QTableWidgetItem(nativePath);
        pathItem->setToolTip(nativePath);

        m_table->setItem(i, 0, nameItem);
        m_table->setItem(i, 1, idItem);
        m_table->setItem(i, 2, verItem);
        m_table->setItem(i, 3, countItem);
        m_table->setItem(i, 4, tierItem);
        m_table->setItem(i, 5, pathItem);
    }

    if (rowToSelect >= 0) {
        m_table->selectRow(rowToSelect);
    }
    updateSelectionDetails();
    updateEmbedButtonState();
}

void WidgetPackDialog::updateSelectionDetails()
{
    const int row = m_table->currentRow();
    if (row < 0 || row >= m_packs.size()) {
        m_detailTitle->setText(tr("包含控件"));
        m_detailMeta->setText(
            m_packs.isEmpty()
                ? tr("暂无已安装的扩展控件包，可点击“导入控件包 (.fhmipack)...”或“导出示例模板...”开始。")
                : tr("在上方列表中选择一个控件包以查看其控件明细。"));
        m_widgetList->setRowCount(0);
        m_removeButton->setEnabled(false);
        return;
    }

    const WidgetPackInfo &info = m_packs.at(row);
    m_detailTitle->setText(
        QStringLiteral("%1 (%2 v%3)").arg(localizedPackName(info), info.packId, info.version));
    QStringList metaParts;
    if (!info.author.isEmpty()) {
        metaParts.append(tr("作者：%1").arg(info.author));
    }
    metaParts.append(tr("来源：%1").arg(tierDisplayName(info.sourceTier)));
    if (!info.description.isEmpty()) {
        metaParts.append(info.description);
    }
    m_detailMeta->setText(metaParts.join(QStringLiteral("  ·  ")));

    const auto &packRegistry = SvgWidgetPackRegistry::instance();
    const auto &widgetRegistry = WidgetRegistry::instance();
    m_widgetList->setRowCount(int(info.widgetTypes.size()));
    for (int i = 0; i < info.widgetTypes.size(); ++i) {
        const QString &typeName = info.widgetTypes.at(i);
        const WidgetMeta *meta = widgetRegistry.find(typeName);
        const QJsonObject def = packRegistry.widgetDefinition(typeName);

        const QString fallbackName =
            (language() == kLanguageEnglish && !def.value(QStringLiteral("en")).toString().trimmed().isEmpty())
                ? def.value(QStringLiteral("en")).toString().trimmed()
                : def.value(QStringLiteral("name")).toString(localWidgetTypeFromType(typeName));
        const QString display = meta ? meta->localizedDisplayName() : fallbackName;
        const QString category = meta ? categoryTitle(meta->category) : def.value(QStringLiteral("group")).toString();
        const QString mode = def.value(QStringLiteral("mode")).toString();

        m_widgetList->setItem(i, 0, new QTableWidgetItem(display));
        m_widgetList->setItem(i, 1, new QTableWidgetItem(typeName));
        m_widgetList->setItem(i, 2, new QTableWidgetItem(category));
        m_widgetList->setItem(i, 3, new QTableWidgetItem(mode));
    }

    m_removeButton->setEnabled(info.sourceTier == QLatin1String("user"));
}

QStringList WidgetPackDialog::referencedProjectPackIds() const
{
    QSet<QString> ids;
    visitWidgets(m_projectWidgets, [&ids](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        if (isExtensionPackWidgetType(type)) {
            const QString packId = packIdFromWidgetType(type);
            if (!packId.isEmpty()) {
                ids.insert(packId);
            }
        }
        return true;
    });
    QStringList sorted(ids.cbegin(), ids.cend());
    sorted.sort();
    return sorted;
}

void WidgetPackDialog::updateEmbedButtonState()
{
    if (m_projectFilePath.trimmed().isEmpty()) {
        m_embedButton->setEnabled(false);
        m_embedButton->setToolTip(tr("请先保存当前工程文件，再将引用的控件包嵌入工程目录。"));
        return;
    }
    const QStringList refs = referencedProjectPackIds();
    if (refs.isEmpty()) {
        m_embedButton->setEnabled(false);
        m_embedButton->setToolTip(tr("当前工程未使用任何扩展控件包控件。"));
        return;
    }
    const auto &registry = SvgWidgetPackRegistry::instance();
    bool hasEmbeddable = false;
    for (const QString &packId : refs) {
        const auto info = registry.findPack(packId);
        if (info && info->sourceTier != QLatin1String("project") && !info->filePath.isEmpty()) {
            hasEmbeddable = true;
            break;
        }
    }
    m_embedButton->setEnabled(hasEmbeddable);
    m_embedButton->setToolTip(
        hasEmbeddable ? tr("将当前工程引用的扩展控件包复制到 <工程目录>/widget-packs/，便于团队通过 Git 共享工程。")
                      : tr("当前工程引用的所有控件包均已位于工程目录的 widget-packs/ 中。"));
}

void WidgetPackDialog::importPack()
{
    const QString srcPath = QFileDialog::getOpenFileName(
        this, tr("导入控件包"), QString(), tr("FluentHMI 控件包 (*.fhmipack);;所有文件 (*)"));
    if (srcPath.isEmpty()) {
        return;
    }

    auto &registry = SvgWidgetPackRegistry::instance();
    const QString targetDir = registry.userPackDir();
    QString installedPath;
    QString error;
    if (!registry.installPackFile(srcPath, targetDir, &installedPath, &error)) {
        showToast(this, tr("导入控件包失败"), error, true);
        return;
    }

    const QString installedId = QFileInfo(installedPath).completeBaseName();
    refreshPacks(installedId);
    emit packsChanged();
    showToast(this, tr("控件包已导入"), QDir::toNativeSeparators(installedPath), false);
}

void WidgetPackDialog::embedProjectPacks()
{
    if (m_projectFilePath.trimmed().isEmpty()) {
        showToast(this, tr("无法嵌入控件包"), tr("请先保存当前工程文件"), true);
        return;
    }
    const QStringList refs = referencedProjectPackIds();
    if (refs.isEmpty()) {
        showToast(this, tr("无需嵌入"), tr("当前工程未使用任何扩展控件包"), false, true);
        return;
    }

    auto &registry = SvgWidgetPackRegistry::instance();
    const QString projectPackDir = registry.projectPackDir(m_projectFilePath);
    if (projectPackDir.isEmpty()) {
        showToast(this, tr("无法嵌入控件包"), tr("无法确定工程目录的 widget-packs 路径"), true);
        return;
    }

    int embeddedCount = 0;
    QStringList missingIds;
    for (const QString &packId : refs) {
        const auto info = registry.findPack(packId);
        if (!info || info->filePath.isEmpty() || !QFileInfo(info->filePath).isFile()) {
            missingIds.append(packId);
            continue;
        }
        const QString destPath = QDir(projectPackDir).filePath(packId + QStringLiteral(".fhmipack"));
        if (QFileInfo(info->filePath).canonicalFilePath() == QFileInfo(destPath).canonicalFilePath() &&
            !QFileInfo(destPath).canonicalFilePath().isEmpty()) {
            continue;
        }
        QString copyError;
        if (!copyFileAtomically(info->filePath, destPath, &copyError)) {
            showToast(this, tr("嵌入控件包失败"), copyError, true);
            return;
        }
        ++embeddedCount;
    }

    registry.discoverPacksForProjectPath(m_projectFilePath);
    refreshPacks();
    if (embeddedCount > 0) {
        emit packsChanged();
    }

    if (!missingIds.isEmpty()) {
        showToast(this, tr("部分控件包缺失"),
                  tr("已嵌入 %1 个控件包；以下控件包未安装无法嵌入：%2").arg(embeddedCount).arg(missingIds.join(QStringLiteral(", "))),
                  false, true);
    } else if (embeddedCount > 0) {
        showToast(this, tr("已嵌入工程目录"),
                  tr("已将 %1 个控件包写入 %2").arg(embeddedCount).arg(QDir::toNativeSeparators(projectPackDir)),
                  false);
    } else {
        showToast(this, tr("已在工程目录中"), tr("所有引用的控件包均已存在于工程目录 widget-packs/ 中"), false);
    }
}

void WidgetPackDialog::exportStarterTemplate()
{
    QString path = QFileDialog::getSaveFileName(this, tr("导出控件包示例模板"), QStringLiteral("custom-vision.fhmipack"),
                                                tr("FluentHMI 控件包 (*.fhmipack)"));
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(QLatin1String(".fhmipack"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".fhmipack");
    }

    const QByteArray payload = SvgWidgetPackRegistry::starterPackTemplateJson().toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(payload) != payload.size() ||
        !file.commit()) {
        showToast(this, tr("导出模板失败"), file.errorString(), true);
        return;
    }
    showToast(this, tr("已导出示例模板"), QDir::toNativeSeparators(path), false);
}

void WidgetPackDialog::removeSelectedPack()
{
    const int row = m_table->currentRow();
    if (row < 0 || row >= m_packs.size()) {
        return;
    }
    const WidgetPackInfo info = m_packs.at(row);
    if (info.sourceTier != QLatin1String("user")) {
        return;
    }
    FluentQt::MessageBox confirm(
        tr("移除用户控件包？"),
        tr("将从用户库删除控件包“%1”（%2），不会影响工程目录中已嵌入的副本。").arg(localizedPackName(info), info.packId),
        this);
    confirm.yesButton()->setText(tr("移除"));
    confirm.cancelButton()->setText(tr("取消"));
    if (confirm.exec() != QDialog::Accepted) {
        return;
    }

    QString error;
    if (!SvgWidgetPackRegistry::instance().removePack(info.packId, true, &error)) {
        showToast(this, tr("移除失败"), error, true);
        return;
    }
    refreshPacks();
    emit packsChanged();
    showToast(this, tr("已移除控件包"), info.packId, false);
}

} // namespace fhmi
