#include "studio/main_window.h"

#include "core/sealed_project.h"
#include "core/widget_pack.h"
#include "designer/canvas_item.h"
#include "designer/design_scene.h"
#include "designer/project_logic_workspace.h"
#include "designer/property_editor.h"
#include "designer/sealed_export_dialog.h"
#include "designer/template_gallery_dialog.h"
#include "designer/widget_outline.h"
#include "designer/widget_pack_dialog.h"
#include "designer/widget_palette.h"
#include "runtime/field_help.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"
#include "studio/designer_page.h"
#include "studio/project_data_page.h"
#include "studio/export_service.h"
#include "studio/preview_page.h"
#include "studio/settings_page.h"
#include "studio/update_controller.h"

#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/Dialogs/Dialog.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Navigation/NavigationInterface.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/ProgressBar.h>

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QMimeData>
#include <QtCore/QPointer>
#include <QtCore/QSettings>
#include <QtCore/QSignalBlocker>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QAction>
#include <QtGui/QCloseEvent>
#include <QtGui/QDesktopServices>
#include <QtGui/QDragEnterEvent>
#include <QtGui/QDropEvent>
#include <QtGui/QGuiApplication>
#include <QtGui/QScreen>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {

void showInfoBar(QWidget *parent, const QString &title, const QString &content, const QString &type, int durationMs);

namespace {

const QString LastExportDirKey = QStringLiteral("studio/lastExportDir");

QString firstProjectUrl(const QMimeData *mime)
{
    if (!mime || !mime->hasUrls()) {
        return {};
    }
    for (const QUrl &url : mime->urls()) {
        if (!url.isLocalFile()) {
            continue;
        }
        const QString file = url.toLocalFile();
        if ((file.endsWith(QLatin1String(".uidp"), Qt::CaseInsensitive) ||
             file.endsWith(QLatin1String(".uidpk"), Qt::CaseInsensitive)) &&
            QFileInfo(file).isFile()) {
            return file;
        }
    }
    return {};
}

class ExportProgressDialog : public FluentQt::MessageBoxBase
{
  public:
    ExportProgressDialog(const QString &appName, QWidget *parent) : FluentQt::MessageBoxBase(parent)
    {
        setClosableOnMaskClicked(false);
        auto *title = new FluentQt::SubtitleLabel(tr("正在导出应用"), this);
        auto *detail = new FluentQt::BodyLabel(tr("正在打包“%1”，请稍候…").arg(appName), this);
        detail->setWordWrap(true);
        auto *bar = new FluentQt::IndeterminateProgressBar(this);
        bar->setMinimumWidth(360);
        bar->start();
        viewLayout()->addWidget(title);
        viewLayout()->addWidget(detail);
        viewLayout()->addWidget(bar);
        buttonGroup()->hide();
    }

    void allowClose() { m_allowClose = true; }

  protected:
    void closeEvent(QCloseEvent *event) override
    {
        if (!m_allowClose) {
            event->ignore();
            return;
        }
        FluentQt::MessageBoxBase::closeEvent(event);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (!m_allowClose && event->key() == Qt::Key_Escape) {
            event->accept();
            return;
        }
        FluentQt::MessageBoxBase::keyPressEvent(event);
    }

  private:
    bool m_allowClose = false;
};

class RecoveryDialog : public FluentQt::MessageBoxBase
{
  public:
    RecoveryDialog(const QList<ProjectRecoveryStore::RecoveryEntry> &entries, QWidget *parent)
        : FluentQt::MessageBoxBase(parent), m_entries(entries)
    {
        setObjectName(QStringLiteral("projectRecoveryDialog"));
        auto *title = new FluentQt::SubtitleLabel(tr("检测到未保存的工程"), this);
        auto *intro = new FluentQt::BodyLabel(tr("上次退出时存在尚未保存的工程修改，是否恢复？"), this);
        intro->setWordWrap(true);
        viewLayout()->addWidget(title);
        viewLayout()->addWidget(intro);

        if (m_entries.size() > 1) {
            m_selector = new FluentQt::ComboBox(this);
            m_selector->setObjectName(QStringLiteral("recoveryEntrySelector"));
            for (const auto &entry : m_entries) {
                const QString name = entry.appName.isEmpty() ? tr("未命名") : entry.appName;
                const QString when = entry.savedAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
                m_selector->addItem(QStringLiteral("%1 (%2)").arg(name, when));
            }
            viewLayout()->addWidget(m_selector);
            connect(m_selector, &FluentQt::ComboBox::currentIndexChanged, this,
                    [this](int index) { updateDetail(index); });
        }

        m_detail = new FluentQt::CaptionLabel(this);
        m_detail->setObjectName(QStringLiteral("recoveryDetailLabel"));
        m_detail->setWordWrap(true);
        viewLayout()->addWidget(m_detail);
        updateDetail(0);

        yesButton()->setText(tr("恢复工程"));
        yesButton()->setObjectName(QStringLiteral("recoveryAcceptButton"));
        cancelButton()->setText(tr("稍后"));

        auto *discard = new FluentQt::PushButton(tr("放弃恢复"), buttonGroup());
        discard->setObjectName(QStringLiteral("recoveryDiscardButton"));
        initExtraDialogButton(discard);
        buttonLayout()->insertWidget(1, discard, 1, Qt::AlignVCenter);
        connect(discard, &QPushButton::clicked, this, [this] {
            m_discarded = true;
            reject();
        });
    }

    int selectedIndex() const { return m_selector ? std::max(0, m_selector->currentIndex()) : 0; }
    bool discarded() const { return m_discarded; }

  private:
    void updateDetail(int index)
    {
        if (index < 0 || index >= m_entries.size())
            return;
        const auto &entry = m_entries.at(index);
        const QString name = entry.appName.isEmpty() ? tr("未命名") : entry.appName;
        const QString when = entry.savedAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        const QString path =
            entry.sourceFilePath.isEmpty() ? tr("未命名工程") : QDir::toNativeSeparators(entry.sourceFilePath);
        QStringList lines{
            tr("工程名称：%1").arg(name),
            tr("自动保存时间：%1").arg(when),
            tr("原工程路径：%1").arg(path),
        };
        if (!entry.sourceFilePath.isEmpty() && entry.sourceLastModifiedMs > 0) {
            const QFileInfo info(entry.sourceFilePath);
            if (info.exists() && info.lastModified().toMSecsSinceEpoch() > entry.sourceLastModifiedMs)
                lines.append(tr("注意：原工程文件在自动保存后有更新"));
        }
        m_detail->setText(lines.join(QLatin1Char('\n')));
    }

    QList<ProjectRecoveryStore::RecoveryEntry> m_entries;
    FluentQt::ComboBox *m_selector = nullptr;
    FluentQt::CaptionLabel *m_detail = nullptr;
    bool m_discarded = false;
};

} // namespace

MainWindow::MainWindow(QWidget *parent) : FluentQt::FluentWindow(parent)
{
    setWindowIcon(QIcon(QStringLiteral(":/fluenthmi/logo.png")));
    setAcceptDrops(true);
    m_designer = new DesignerPage(this);
    m_data = new ProjectDataPage(m_designer, this);
    m_preview = new PreviewPage(this);
    m_settings = new SettingsPage(this);

    addSubInterface(m_designer, FluentQt::icon(FluentQt::FluentIcon::Edit), tr("界面设计"), QStringLiteral("design"));
    addSubInterface(m_data, FluentQt::icon(FluentQt::FluentIcon::Library), tr("工程数据"), QStringLiteral("data"));
    connect(m_designer, &DesignerPage::workspaceRequested, m_data, &ProjectDataPage::open);
    connect(m_designer, &DesignerPage::templateGalleryRequested, this, &MainWindow::openTemplateGallery);
    connect(m_data, &ProjectDataPage::showDesignRequested, this, [this] { switchTo("design"); });
    connect(m_data, &ProjectDataPage::showDataRequested, this, [this] { switchTo("data"); });
    addSubInterface(m_preview, FluentQt::icon(FluentQt::FluentIcon::Play), tr("预览运行"), QStringLiteral("preview"));
    auto *templatesAction = new QAction(tr("行业模板"), this);
    templatesAction->setObjectName(QStringLiteral("templateGalleryAction"));
    templatesAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
    addAction(templatesAction);
    connect(templatesAction, &QAction::triggered, this, &MainWindow::openTemplateGallery);
    if (auto *templatesNav = navigationInterface()->addItem(QStringLiteral("templates"),
                                                            FluentQt::icon(FluentQt::FluentIcon::BookShelf),
                                                            tr("行业模板"), FluentQt::NavigationItemPosition::Bottom,
                                                            QString(), false)) {
        templatesNav->setToolTip(QStringLiteral("%1 (%2)").arg(
            tr("行业模板"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N).toString(QKeySequence::NativeText)));
        templatesNav->setAccessibleName(tr("行业模板"));
        connect(templatesNav, &FluentQt::NavigationWidget::clicked, templatesAction, &QAction::trigger);
    }
    if (auto *recentNav = navigationInterface()->addItem(QStringLiteral("recent"),
                                                         FluentQt::icon(FluentQt::FluentIcon::History),
                                                         tr("最近打开"), FluentQt::NavigationItemPosition::Bottom,
                                                         QString(), false)) {
        recentNav->setToolTip(tr("最近打开"));
        connect(recentNav, &FluentQt::NavigationWidget::clicked, this, [this, recentNav]() {
            m_designer->showRecentProjectsMenu(recentNav->mapToGlobal(QPoint(recentNav->width() + 4, 0)));
        });
    }
    if (auto *exportNav = navigationInterface()->addItem(QStringLiteral("export"),
                                                         FluentQt::icon(FluentQt::FluentIcon::Application),
                                                         tr("导出应用"), FluentQt::NavigationItemPosition::Bottom,
                                                         QString(), false)) {
        exportNav->setToolTip(QStringLiteral("%1 (%2)").arg(
            tr("导出应用"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E).toString(QKeySequence::NativeText)));
        connect(exportNav, &FluentQt::NavigationWidget::clicked, this, &MainWindow::exportApplication);
    }
    auto *packsAction = new QAction(tr("控件包管理..."), this);
    packsAction->setObjectName(QStringLiteral("widgetPackManagerAction"));
    addAction(packsAction);
    connect(packsAction, &QAction::triggered, this, &MainWindow::openWidgetPackManager);
    if (auto *packsNav = navigationInterface()->addItem(QStringLiteral("widgetPacks"),
                                                        FluentQt::icon(FluentQt::FluentIcon::Tiles),
                                                        tr("控件包管理"), FluentQt::NavigationItemPosition::Bottom,
                                                        QString(), false)) {
        packsNav->setToolTip(tr("控件包管理..."));
        packsNav->setAccessibleName(tr("控件包管理..."));
        connect(packsNav, &FluentQt::NavigationWidget::clicked, packsAction, &QAction::trigger);
    }
    if (auto *palette = m_designer->findChild<WidgetPalette *>()) {
        connect(palette, &WidgetPalette::managePacksRequested, this, &MainWindow::openWidgetPackManager);
    }
    auto *helpAction = new QAction(tr("使用帮助"), this);
    helpAction->setShortcut(QKeySequence(Qt::Key_F1));
    addAction(helpAction);
    connect(helpAction, &QAction::triggered, this, [this] {
        showUserGuide(this, [this](const QString &sample) { openProject(sample); });
    });
    if (auto *helpNav = navigationInterface()->addItem(QStringLiteral("help"),
                                                       FluentQt::icon(FluentQt::FluentIcon::Question),
                                                       helpAction->text(), FluentQt::NavigationItemPosition::Bottom,
                                                       QString(), false)) {
        helpNav->setToolTip(QStringLiteral("%1 (F1)").arg(helpAction->text()));
        helpNav->setAccessibleName(helpAction->text());
        connect(helpNav, &FluentQt::NavigationWidget::clicked, helpAction, &QAction::trigger);
    }
    addSubInterface(m_settings, FluentQt::icon(FluentQt::FluentIcon::Setting), tr("设置"), QStringLiteral("settings"),
                    FluentQt::NavigationItemPosition::Bottom);
    // Mica (Windows 11 only) is a setting, switched on the settings page.
    setMicaEffectEnabled(FluentQt::FluentConfig::instance()->isMicaEnabled());
    connect(FluentQt::FluentConfig::instance(), &FluentQt::FluentConfig::micaEnabledChanged, this,
            &MainWindow::setMicaEffectEnabled);

    connect(m_designer, &DesignerPage::projectChanged, this, [this](bool keepPreview) {
        const Project snap = m_designer->snapshot();
        const QString packAnchor = snap.resourceAnchorDir();
        if (packAnchor != m_loadedPackProjectPath) {
            m_loadedPackProjectPath = packAnchor;
            const QString oldActiveDir = SvgWidgetPackRegistry::instance().activeProjectDir();
            const QString targetDir = packAnchor.trimmed().isEmpty()
                                          ? QString()
                                          : (QFileInfo(packAnchor).isDir() ? QFileInfo(packAnchor).absoluteFilePath()
                                                                           : QFileInfo(packAnchor).absolutePath());
            const bool projectDirChanged = targetDir != oldActiveDir;
            if (projectDirChanged) {
                if (auto *props = m_designer->findChild<PropertyEditor *>()) {
                    props->showItem(nullptr);
                }
            }
            SvgWidgetPackRegistry::instance().discoverPacksForProjectPath(packAnchor);
            if (projectDirChanged) {
                refreshWidgetPacks();
                return;
            }
            if (auto *palette = m_designer->findChild<WidgetPalette *>()) {
                palette->reload();
            }
        } else if (!keepPreview && !m_designer->isModified()) {
            if (auto *palette = m_designer->findChild<WidgetPalette *>()) {
                palette->reload();
            }
        }
        if (!keepPreview) {
            m_preview->invalidate();
        }
        m_preview->setProject(snap);
    });
    connect(m_designer, &DesignerPage::titleChanged, this, &MainWindow::updateTitle);
    connect(m_designer, &DesignerPage::notify, this, [this](const QString &title, const QString &content, bool error) {
        showInfoBar(this, title, content, error ? NotifyType::Error : NotifyType::Success, error ? 4000 : 1500);
    });
    connect(m_designer, &DesignerPage::warning, this, [this](const QString &title, const QString &content) {
        showInfoBar(this, title, content, NotifyType::Warning, 3000);
    });
    connect(m_preview, &PreviewPage::previewStarting, m_designer, &DesignerPage::flushRecoverySnapshot);
    connect(m_preview, &PreviewPage::exportRequested, this, &MainWindow::exportApplication);
    connect(m_preview, &PreviewPage::endpointObserved, m_designer, &DesignerPage::rememberEndpoint);
    connect(m_preview, &PreviewPage::textSampleObserved, m_designer, &DesignerPage::rememberTextSample);
    connect(m_preview, &PreviewPage::receivePointRequested, m_designer, &DesignerPage::addPointFromPreview,
            Qt::QueuedConnection);

    m_updates = new UpdateController(this);
    connect(m_settings, &SettingsPage::checkUpdateRequested, m_updates, &UpdateController::checkNow);
    connect(m_updates, &UpdateController::checkingChanged, m_settings, &SettingsPage::setUpdateChecking);
    connect(m_updates, &UpdateController::restartRequested, this, [this]() {
        m_restartForUpdate = true;
        close();
    });
    // Once the window is up, so a notice has somewhere to appear.
#ifndef FHMI_CAN_DIAGNOSTICS
    QTimer::singleShot(1500, m_updates, &UpdateController::startupCheck);
#endif

    auto *exportAction = new QAction(this);
    exportAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E));
    connect(exportAction, &QAction::triggered, this, &MainWindow::exportApplication);
    addAction(exportAction);

    if (QScreen *screen = QGuiApplication::primaryScreen()) {
        const QRect available = screen->availableGeometry();
        resize(QSize(1440, 900).boundedTo(available.size() * 0.92));
        move(available.center() - rect().center());
    }
    setMinimumSize(QSize(1000, 640).boundedTo(size()));
    m_preview->setProject(m_designer->snapshot());
    updateTitle();
}

MainWindow::~MainWindow()
{
    // FluentWindow destroys the stacked pages together.
    disconnect(m_designer, nullptr, this, nullptr);
    if (m_data) {
        disconnect(m_data, nullptr, this, nullptr);
        m_data->shutdown();
    }
}

void MainWindow::openProject(const QString &path)
{
    m_loadedPackProjectPath.clear();
    m_designer->openProject(path);
}

void MainWindow::openTemplateGallery()
{
    TemplateGalleryDialog dialog(TemplateGalleryDialog::defaultTemplates(), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString selected = dialog.selectedTemplatePath();
    if (selected.isEmpty()) {
        return;
    }
    m_loadedPackProjectPath.clear();
    if (m_designer->openProjectAsTemplate(selected)) {
        switchTo(QStringLiteral("design"));
    }
}

void MainWindow::openWidgetPackManager()
{
    const Project current = m_designer->snapshot();
    WidgetPackDialog dialog(current.filePath, current.widgets, this);
    connect(&dialog, &WidgetPackDialog::packsChanged, this, &MainWindow::refreshWidgetPacks);
    dialog.exec();
}

void MainWindow::refreshWidgetPacks()
{
    auto *props = m_designer->findChild<PropertyEditor *>();
    if (props) {
        props->showItem(nullptr);
    }
    if (auto *palette = m_designer->findChild<WidgetPalette *>()) {
        palette->reload();
    }
    if (auto *scene = m_designer->findChild<DesignScene *>()) {
        bool hasExtensionWidget = false;
        QStringList selectedIds;
        for (const CanvasItem *item : scene->selectedCanvasItems()) {
            selectedIds.append(item->widgetId());
        }
        QHash<QString, int> tabPages;
        for (const CanvasItem *item : scene->allItems()) {
            if (isExtensionPackWidgetType(item->typeName())) {
                hasExtensionWidget = true;
            }
            if (item->typeName() == QLatin1String("TabWidget")) {
                tabPages.insert(item->widgetId(), item->editorPage());
            }
        }
        if (hasExtensionWidget) {
            const QJsonArray widgets = scene->widgetsJson();
            internMissingPackPlaceholders(widgets);
            QString reloadError;
            if (scene->loadWidgets(widgets, &reloadError)) {
                {
                    const QSignalBlocker blocker(scene);
                    for (CanvasItem *item : scene->allItems()) {
                        const auto it = tabPages.constFind(item->widgetId());
                        if (it != tabPages.constEnd()) {
                            item->setEditorPage(it.value());
                        }
                    }
                }
                scene->selectIds(selectedIds);
                if (auto *outline = m_designer->findChild<WidgetOutline *>()) {
                    outline->rebuild();
                }
            } else if (props && selectedIds.size() == 1) {
                props->showItem(scene->findItem(selectedIds.first()));
            }
        } else if (props && selectedIds.size() == 1) {
            props->showItem(scene->findItem(selectedIds.first()));
        }
    }
    m_preview->invalidate();
    m_preview->setProject(m_designer->snapshot());
    if (m_data && m_data->workspace()) {
        m_data->workspace()->refresh();
    }
}

bool MainWindow::checkAutoRecovery(const QString &openingProjectPath)
{
    QList<ProjectRecoveryStore::RecoveryEntry> entries = m_designer->orphanedRecoveries();
    if (entries.isEmpty())
        return false;

    if (!openingProjectPath.isEmpty()) {
        const QString target = QFileInfo(openingProjectPath).absoluteFilePath();
        QList<ProjectRecoveryStore::RecoveryEntry> matching;
        for (const auto &entry : entries) {
            if (!entry.sourceFilePath.isEmpty() &&
                QFileInfo(entry.sourceFilePath).absoluteFilePath() == target) {
                matching.append(entry);
            }
        }
        if (matching.isEmpty())
            return false;
        entries = matching;
    }

    RecoveryDialog dialog(entries, this);
    if (dialog.exec() == QDialog::Accepted) {
        const int idx = dialog.selectedIndex();
        return idx >= 0 && idx < entries.size() && m_designer->loadRecovered(entries.at(idx));
    }
    if (dialog.discarded()) {
        const int idx = dialog.selectedIndex();
        if (idx >= 0 && idx < entries.size())
            m_designer->discardRecovery(entries.at(idx));
    }
    return false;
}

void MainWindow::updateTitle()
{
#ifdef FHMI_CAN_DIAGNOSTICS
    setWindowTitle(QStringLiteral("%1 — FluentHMI Studio [CAN diagnostics]").arg(m_designer->displayName()));
#else
    setWindowTitle(QStringLiteral("%1 — FluentHMI Studio").arg(m_designer->displayName()));
#endif
}

void MainWindow::exportApplication()
{
    if (m_exporting) {
        return;
    }
    const Project project = m_designer->snapshot();
    SealedExportDialog exportDialog(this);
    if (exportDialog.exec() != QDialog::Accepted) {
        return;
    }

    ExportService::SealExportConfig sealConfig;
    sealConfig.enabled = exportDialog.sealEnabled();
    sealConfig.protection = exportDialog.protection();
    sealConfig.publisher = exportDialog.publisher();
    sealConfig.passphrase = exportDialog.passphrase();
    sealConfig.signingSecretKey = exportDialog.signingSecretKey();

    const QString remembered = QSettings().value(LastExportDirKey).toString();
    const QString start = !remembered.isEmpty() && QDir(remembered).exists()
                              ? remembered
                              : (project.filePath.isEmpty()
                                     ? QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)
                                     : QFileInfo(project.filePath).absolutePath());

    if (exportDialog.exportTarget() == SealedExportDialog::ExportTarget::SealedPackageOnly) {
        QFileDialog saveDialog(this, tr("导出只读运行包 (.uidpk)"), start, tr("FluentHMI 只读运行包 (*.uidpk)"));
        saveDialog.setAcceptMode(QFileDialog::AcceptSave);
        saveDialog.setDefaultSuffix(QStringLiteral("uidpk"));
        saveDialog.selectFile(ExportService::safeName(project.appName) + QStringLiteral(".uidpk"));
        if (saveDialog.exec() != QDialog::Accepted || saveDialog.selectedFiles().isEmpty()) {
            sealConfig.wipeSecrets();
            return;
        }
        QString file = saveDialog.selectedFiles().first();
        if (file.isEmpty()) {
            sealConfig.wipeSecrets();
            return;
        }
        const QString originalFile = file;
        if (!file.endsWith(QLatin1String(".uidpk"), Qt::CaseInsensitive)) {
            file += QStringLiteral(".uidpk");
        }
        if (file != originalFile && QFileInfo::exists(file)) {
            FluentQt::MessageBox confirm(tr("覆盖现有文件？"),
                                         tr("“%1”已存在，是否覆盖？").arg(QDir::toNativeSeparators(file)), this);
            confirm.yesButton()->setText(tr("覆盖"));
            confirm.cancelButton()->setText(tr("取消"));
            if (confirm.exec() != QDialog::Accepted) {
                sealConfig.wipeSecrets();
                return;
            }
        }
        const QString outDir = QFileInfo(file).absolutePath();
        QSettings().setValue(LastExportDirKey, outDir);

        m_exporting = true;
        auto *progress = new ExportProgressDialog(project.appName, this);
        progress->setAttribute(Qt::WA_DeleteOnClose);

        auto *thread = QThread::create([window = QPointer<MainWindow>(this),
                                        progress = QPointer<ExportProgressDialog>(progress), project, file, outDir,
                                        sealConfig = std::move(sealConfig)]() mutable {
            QString error;
            QString fingerprint;
            const bool ok = ExportService::exportSealedPackage(project, file, sealConfig, &error, &fingerprint);
            sealConfig.wipeSecrets();
            if (!window) {
                return;
            }
            QMetaObject::invokeMethod(
                window,
                [window, progress, file, outDir, ok, error, fingerprint]() {
                    if (progress) {
                        progress->allowClose();
                        progress->accept();
                    }
                    if (!window) {
                        return;
                    }
                    window->m_exporting = false;
                    if (!ok) {
                        showInfoBar(window, tr("导出失败"), error, NotifyType::Error, 5000);
                        return;
                    }
                    showInfoBar(window, tr("签封导出完成"),
                                tr("%1（签名指纹：%2）").arg(QDir::toNativeSeparators(file), fingerprint),
                                NotifyType::Success, 5000);
                    QDesktopServices::openUrl(QUrl::fromLocalFile(outDir));
                },
                Qt::QueuedConnection);
        });
        connect(thread, &QThread::finished, thread, &QObject::deleteLater);
        thread->start();
        progress->exec();
        return;
    }

    const QString dir = QFileDialog::getExistingDirectory(this, tr("选择导出目录"), start);
    if (dir.isEmpty()) {
        sealConfig.wipeSecrets();
        return;
    }
    QSettings().setValue(LastExportDirKey, dir);

    const QString target = ExportService::targetPath(project, dir);
    bool overwrite = false;
    if (QFileInfo::exists(target)) {
        FluentQt::MessageBox confirm(tr("覆盖已有应用？"),
                                     tr("“%1”已存在，是否覆盖？").arg(QDir::toNativeSeparators(target)), this);
        confirm.yesButton()->setText(tr("覆盖"));
        confirm.cancelButton()->setText(tr("取消"));
        if (confirm.exec() != QDialog::Accepted) {
            sealConfig.wipeSecrets();
            return;
        }
        overwrite = true;
    }

    // Ensure project-tier widget packs are discovered on the GUI thread before spawning the export worker.
    const QString packAnchor = project.resourceAnchorDir();
    if (!packAnchor.isEmpty()) {
        const QString projectDir =
            QFileInfo(packAnchor).isDir() ? QFileInfo(packAnchor).absoluteFilePath() : QFileInfo(packAnchor).absolutePath();
        if (SvgWidgetPackRegistry::instance().activeProjectDir() != projectDir) {
            SvgWidgetPackRegistry::instance().discoverPacksForProjectDir(projectDir);
            m_loadedPackProjectPath = packAnchor;
        }
    }

    m_exporting = true;
    const auto appearance = ExportService::currentAppearance();
    auto *progress = new ExportProgressDialog(project.appName, this);
    progress->setAttribute(Qt::WA_DeleteOnClose);

    auto *thread = QThread::create([window = QPointer<MainWindow>(this), progress = QPointer<ExportProgressDialog>(progress),
                                    project, dir, overwrite, appearance,
                                    sealConfig = std::move(sealConfig)]() mutable {
        QString error;
        const QString created =
            ExportService::exportApplication(project, dir, &error, overwrite, appearance, sealConfig);
        sealConfig.wipeSecrets();
        if (!window) {
            return;
        }
        QMetaObject::invokeMethod(
            window,
            [window, progress, dir, created, error]() {
                if (progress) {
                    progress->allowClose();
                    progress->accept();
                }
                if (!window) {
                    return;
                }
                window->m_exporting = false;
                if (created.isEmpty()) {
                    showInfoBar(window, tr("导出失败"), error, NotifyType::Error, 5000);
                    return;
                }
                showInfoBar(window, tr("导出完成"), QDir::toNativeSeparators(created), NotifyType::Success, 4000);
                QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
            },
            Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
    progress->exec();
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (!firstProjectUrl(event->mimeData()).isEmpty()) {
        event->acceptProposedAction();
        return;
    }
    FluentQt::FluentWindow::dragEnterEvent(event);
}

void MainWindow::dropEvent(QDropEvent *event)
{
    const QString file = firstProjectUrl(event->mimeData());
    if (!file.isEmpty()) {
        event->acceptProposedAction();
        if (SealedProject::isSealedProjectPath(file)) {
            const QString msg = tr("“%1”为已签封的只读运行包 (.uidpk)，仅可在 FluentHMI Runtime 中运行，不支持在 Studio 中编辑或反编译。");
            showInfoBar(this, tr("只读运行包"), msg.arg(QFileInfo(file).fileName()), NotifyType::Warning, 5000);
            return;
        }
        openProject(file);
        return;
    }
    FluentQt::FluentWindow::dropEvent(event);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_exporting) {
        event->ignore();
        return;
    }
    if (!m_designer->maybeSave()) {
        m_restartForUpdate = false;
        event->ignore();
        return;
    }
    // A downloaded update is installed whenever the studio exits; it restarts only when the
    // user asked to restart into it.
    QString error;
    if (!m_updates->finishOnExit(m_restartForUpdate, &error) && m_restartForUpdate) {
        m_restartForUpdate = false;
        showInfoBar(this, tr("无法安装更新"), error, NotifyType::Error, 6000);
        event->ignore();
        return;
    }
    m_preview->invalidate();
    FluentQt::FluentWindow::closeEvent(event);
    if (event->isAccepted()) {
        m_designer->clearRecovery();
        m_data->shutdown();
    }
}

} // namespace fhmi
