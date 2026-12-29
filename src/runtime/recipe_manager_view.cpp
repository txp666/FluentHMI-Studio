#include "runtime/recipe_manager_view.h"

#include "core/runtime_policy.h"
#include "runtime/access_control.h"
#include "runtime/app_dialog.h"
#include "runtime/audit_store.h"
#include "runtime/project_data.h"
#include "runtime/recipe_manager.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Color.h>
#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/CardWidget.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/InfoBadge.h>
#include <FluentQtWidgets/Widgets/InfoBar.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <FluentQtWidgets/Window/FluentTitleBar.h>
#include <FluentQtWidgets/Window/FluentWindow.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>
#include <QtGui/QBrush>
#include <QtGui/QCloseEvent>
#include <QtGui/QGuiApplication>
#include <QtGui/QHideEvent>
#include <QtGui/QIcon>
#include <QtGui/QScreen>
#include <QtGui/QShowEvent>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QListWidgetItem>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <utility>

namespace fhmi {
namespace {

constexpr int kLiveRefreshThrottleMs = 150;

enum KindFilterOption {
    KindAll = 0,
    KindDeviceOnly = 1,
    KindParamOnly = 2
};

QHash<RecipeManager *, QPointer<QWidget>> &openDialogs()
{
    static QHash<RecipeManager *, QPointer<QWidget>> dialogs;
    return dialogs;
}

class HostCloseWatcher : public QObject
{
  public:
    HostCloseWatcher(QWidget *host, QWidget *target) : QObject(target), m_host(host), m_target(target)
    {
        if (m_host) {
            m_host->installEventFilter(this);
            connect(m_host, &QObject::destroyed, target, &QWidget::close);
        }
    }

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_host && event->type() == QEvent::Close && m_target) {
            m_target->close();
        }
        return false;
    }

  private:
    QPointer<QWidget> m_host;
    QPointer<QWidget> m_target;
};

QString formatUpdatedTime(qint64 epochMs)
{
    if (epochMs <= 0)
        return QStringLiteral("—");
    return QDateTime::fromMSecsSinceEpoch(epochMs).toString(QStringLiteral("MM-dd HH:mm:ss"));
}

QColor mutedStatusColor()
{
    const bool dark = FluentQt::ThemeManager::instance()->effectiveTheme() == FluentQt::Theme::Dark;
    return dark ? QColor(0xA0, 0xA0, 0xA0) : QColor(0x66, 0x66, 0x66);
}

QColor diffStatusColor(RecipeManager::DiffStatus status)
{
    using FluentQt::FluentSystemColor;
    switch (status) {
    case RecipeManager::DiffStatus::Equal:
        return mutedStatusColor();
    case RecipeManager::DiffStatus::Different:
        return FluentQt::color(FluentSystemColor::CautionForeground);
    case RecipeManager::DiffStatus::CurrentUnavailable:
        return mutedStatusColor();
    case RecipeManager::DiffStatus::InvalidTarget:
        return FluentQt::color(FluentSystemColor::CriticalForeground);
    }
    return {};
}

QColor execStateColor(RecipeManager::ItemExecState state)
{
    using FluentQt::FluentSystemColor;
    switch (state) {
    case RecipeManager::ItemExecState::Verified:
    case RecipeManager::ItemExecState::WrittenUnverified:
        return FluentQt::color(FluentSystemColor::SuccessForeground);
    case RecipeManager::ItemExecState::Failed:
        return FluentQt::color(FluentSystemColor::CriticalForeground);
    case RecipeManager::ItemExecState::SkippedAborted:
        return FluentQt::color(FluentSystemColor::CautionForeground);
    case RecipeManager::ItemExecState::Writing:
    case RecipeManager::ItemExecState::WaitingReadback:
        return FluentQt::themeColor();
    case RecipeManager::ItemExecState::Idle:
    case RecipeManager::ItemExecState::Pending:
        return mutedStatusColor();
    }
    return {};
}

QString formatDiffStatusCell(const RecipeManager::DiffRow &row)
{
    QString text = RecipeManager::diffStatusLabel(row.status);
    if (row.status == RecipeManager::DiffStatus::Different && !row.deltaText.isEmpty()) {
        text += QStringLiteral(" (%1)").arg(row.deltaText);
    } else if (row.status == RecipeManager::DiffStatus::CurrentUnavailable) {
        text += QStringLiteral(" · %1").arg(dataQualityText(row.currentQuality));
    }
    return text;
}

QString formatExecStatusCell(const RecipeManager::ItemExecResult &res)
{
    QString text = RecipeManager::execStateLabel(res.state);
    if (!res.message.isEmpty() && res.state != RecipeManager::ItemExecState::Pending) {
        if (res.state == RecipeManager::ItemExecState::Verified && !res.readbackText.isEmpty()) {
            text = QCoreApplication::translate("fhmi", "已校验通过 (%1)").arg(res.readbackText);
        } else if (res.state == RecipeManager::ItemExecState::Failed ||
                   res.state == RecipeManager::ItemExecState::SkippedAborted) {
            text = QStringLiteral("%1 · %2").arg(text, res.message);
        }
    }
    return text;
}

class RecipeManagerWindow final : public FluentQt::FluentWidget
{
  public:
    RecipeManagerWindow(const QJsonObject &logic, RecipeManager *manager, QWidget *host)
        : FluentQt::FluentWidget(nullptr), m_manager(manager)
    {
        Q_UNUSED(logic);
        setObjectName(QStringLiteral("recipeManagerWindow"));
        setAttribute(Qt::WA_DeleteOnClose);
        setMicaEffectEnabled(FluentQt::FluentConfig::instance()->isMicaEnabled());
        setWindowTitle(tr("参数配方管理"));
        setWindowIcon(host && !host->windowIcon().isNull() ? host->windowIcon()
                                                           : QIcon(QStringLiteral(":/fluenthmi/logo.png")));
        titleBar()->raise();

        m_liveRefreshTimer = new QTimer(this);
        m_liveRefreshTimer->setSingleShot(true);
        m_liveRefreshTimer->setInterval(kLiveRefreshThrottleMs);
        connect(m_liveRefreshTimer, &QTimer::timeout, this, &RecipeManagerWindow::refreshLiveDiffValues);

        buildUi();
        populateGroupFilter();
        reloadRecipeList(true);
        updateControlStates();
        updateStatusBanner();

        if (m_manager) {
            connect(m_manager, &RecipeManager::recipesChanged, this, [this]() {
                if (m_selfSaving)
                    return;
                reloadRecipeList(false);
            });
            connect(m_manager, &RecipeManager::executionStateChanged, this, [this]() {
                m_showExecOverlay = true;
                updateControlStates();
                refreshLiveDiffValues();
                updateStatusBanner();
            });
            connect(m_manager, &RecipeManager::executionFinished, this, [this](bool allSucceeded) {
                m_showExecOverlay = true;
                updateControlStates();
                refreshLiveDiffValues();
                updateStatusBanner();
                if (!isVisible() || !m_manager)
                    return;
                const auto summary = m_manager->executionSummary();
                if (allSucceeded) {
                    FluentQt::InfoBar::success(tr("配方下发完成"), summary.statusMessage, Qt::Horizontal, true, 3500,
                                               FluentQt::InfoBarPosition::TopRight, this);
                } else if (summary.cancelled) {
                    FluentQt::InfoBar::warning(tr("已中止配方下发"), summary.statusMessage, Qt::Horizontal, true, 3500,
                                               FluentQt::InfoBarPosition::TopRight, this);
                } else {
                    FluentQt::InfoBar::error(tr("配方下发未全部成功"), summary.statusMessage, Qt::Horizontal, true,
                                             4500, FluentQt::InfoBarPosition::TopRight, this);
                }
            });
            connect(m_manager, &RecipeManager::projectConfigured, this, &QWidget::close);
            if (ProjectData *data = m_manager->projectData()) {
                connect(data, &ProjectData::valuesChanged, this, [this](const fhmi::Message &) {
                    scheduleLiveRefresh();
                });
            }
            RecipeManager *rawManager = m_manager.data();
            connect(m_manager, &QObject::destroyed, this, [this, rawManager]() {
                auto &dialogs = openDialogs();
                if (dialogs.value(rawManager) == this)
                    dialogs.remove(rawManager);
                m_manager.clear();
                close();
            });
        }

        connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
                [this](FluentQt::Theme) {
                    refreshStatusColumnColors();
                    updateStatusBanner();
                });

        if (host)
            new HostCloseWatcher(host, this);

        QSize size(1080, 700);
        if (QScreen *screen = host && host->screen() ? host->screen() : QGuiApplication::primaryScreen()) {
            const QRect avail = screen->availableGeometry();
            size = size.boundedTo(avail.size() * 0.92);
            resize(size);
            const QPoint center = host ? host->frameGeometry().center() : avail.center();
            const QPoint topLeft(
                std::clamp(center.x() - size.width() / 2, avail.left(), avail.right() - size.width()),
                std::clamp(center.y() - size.height() / 2, avail.top(), avail.bottom() - size.height()));
            move(topLeft);
        } else {
            resize(size);
        }
    }

    ~RecipeManagerWindow() override
    {
        if (m_liveRefreshTimer)
            m_liveRefreshTimer->stop();
    }

  protected:
    void showEvent(QShowEvent *event) override
    {
        FluentQt::FluentWidget::showEvent(event);
        refreshLiveDiffValues();
        updateStatusBanner();
    }

    void hideEvent(QHideEvent *event) override
    {
        if (m_liveRefreshTimer)
            m_liveRefreshTimer->stop();
        FluentQt::FluentWidget::hideEvent(event);
    }

    void closeEvent(QCloseEvent *event) override
    {
        if (m_liveRefreshTimer)
            m_liveRefreshTimer->stop();
        if (m_manager) {
            auto &dialogs = openDialogs();
            if (dialogs.value(m_manager) == this)
                dialogs.remove(m_manager);
        }
        FluentQt::FluentWidget::closeEvent(event);
    }

  private:
    struct CachedRow
    {
        QString pointName;
        QString group;
        RecipeManager::PointKind kind = RecipeManager::PointKind::Parameter;
        QString sourceSummary;
        RecipeManager::DiffStatus status = RecipeManager::DiffStatus::CurrentUnavailable;
        QString deltaText;
        DataQuality currentQuality = DataQuality::Waiting;
    };

    void buildUi()
    {
        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(20, titleBar()->height() + 10, 20, 16);
        root->setSpacing(12);

        auto *splitter = new QSplitter(Qt::Horizontal, this);
        splitter->setChildrenCollapsible(false);

        // Left sidebar (~250 px)
        auto *sidebarCard = new FluentQt::SimpleCardWidget(splitter);
        sidebarCard->setMinimumWidth(240);
        sidebarCard->setMaximumWidth(320);
        auto *sideLayout = new QVBoxLayout(sidebarCard);
        sideLayout->setContentsMargins(12, 12, 12, 12);
        sideLayout->setSpacing(8);

        auto *sideTitle = new FluentQt::StrongBodyLabel(tr("配方列表"), sidebarCard);
        sideLayout->addWidget(sideTitle);

        m_recipeList = new FluentQt::ListWidget(sidebarCard);
        m_recipeList->setObjectName(QStringLiteral("recipeList"));
        m_recipeList->setBorderVisible(true);
        sideLayout->addWidget(m_recipeList, 1);

        m_createButton = new FluentQt::PrimaryPushButton(FluentQt::icon(FluentQt::FluentIcon::Add),
                                                         tr("新建（读当前值）"), sidebarCard);
        m_createButton->setObjectName(QStringLiteral("recipeCreateButton"));
        sideLayout->addWidget(m_createButton);

        auto *editRow = new QHBoxLayout;
        editRow->setContentsMargins(0, 0, 0, 0);
        editRow->setSpacing(6);
        m_duplicateButton = new FluentQt::PushButton(tr("复制"), sidebarCard);
        m_duplicateButton->setObjectName(QStringLiteral("recipeDuplicateButton"));
        m_renameButton = new FluentQt::PushButton(tr("重命名"), sidebarCard);
        m_renameButton->setObjectName(QStringLiteral("recipeRenameButton"));
        m_deleteButton = new FluentQt::PushButton(tr("删除"), sidebarCard);
        m_deleteButton->setObjectName(QStringLiteral("recipeDeleteButton"));
        editRow->addWidget(m_duplicateButton, 1);
        editRow->addWidget(m_renameButton, 1);
        editRow->addWidget(m_deleteButton, 1);
        sideLayout->addLayout(editRow);

        auto *ioRow = new QHBoxLayout;
        ioRow->setContentsMargins(0, 0, 0, 0);
        ioRow->setSpacing(6);
        m_importButton = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Folder), tr("导入..."), sidebarCard);
        m_importButton->setObjectName(QStringLiteral("recipeImportButton"));
        m_exportButton = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::SaveAs), tr("导出..."), sidebarCard);
        m_exportButton->setObjectName(QStringLiteral("recipeExportButton"));
        ioRow->addWidget(m_importButton, 1);
        ioRow->addWidget(m_exportButton, 1);
        sideLayout->addLayout(ioRow);

        auto *descLabel = new FluentQt::CaptionLabel(tr("配方说明"), sidebarCard);
        sideLayout->addWidget(descLabel);

        m_descriptionEdit = new FluentQt::LineEdit(sidebarCard);
        m_descriptionEdit->setObjectName(QStringLiteral("recipeDescriptionEdit"));
        m_descriptionEdit->setPlaceholderText(tr("输入配方用途或工艺说明"));
        m_descriptionEdit->setClearButtonEnabled(true);
        sideLayout->addWidget(m_descriptionEdit);

        // Right main pane
        auto *rightPane = new QWidget(splitter);
        auto *rightLayout = new QVBoxLayout(rightPane);
        rightLayout->setContentsMargins(0, 0, 0, 0);
        rightLayout->setSpacing(10);

        // Top filter & selection card
        auto *filterCard = new FluentQt::SimpleCardWidget(rightPane);
        auto *filterCardLayout = new QVBoxLayout(filterCard);
        filterCardLayout->setContentsMargins(14, 10, 14, 10);
        filterCardLayout->setSpacing(8);

        auto *filterRow1 = new QHBoxLayout;
        filterRow1->setContentsMargins(0, 0, 0, 0);
        filterRow1->setSpacing(8);

        m_refreshButton = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Sync), tr("刷新当前值"), filterCard);
        m_refreshButton->setObjectName(QStringLiteral("recipeRefreshButton"));

        m_groupFilter = new FluentQt::ComboBox(filterCard);
        m_groupFilter->setObjectName(QStringLiteral("recipeGroupFilter"));
        m_groupFilter->setMinimumWidth(110);

        m_kindFilter = new FluentQt::ComboBox(filterCard);
        m_kindFilter->setObjectName(QStringLiteral("recipeKindFilter"));
        m_kindFilter->addItem(tr("全部可写参数"), QIcon(), int(KindAll));
        m_kindFilter->addItem(tr("仅设备参数"), QIcon(), int(KindDeviceOnly));
        m_kindFilter->addItem(tr("仅工程参数"), QIcon(), int(KindParamOnly));
        m_kindFilter->setCurrentIndex(0);

        m_onlyDiffCheck = new FluentQt::CheckBox(tr("仅显示差异项"), filterCard);
        m_onlyDiffCheck->setObjectName(QStringLiteral("recipeOnlyDiffCheck"));

        m_searchEdit = new FluentQt::LineEdit(filterCard);
        m_searchEdit->setObjectName(QStringLiteral("recipeSearchEdit"));
        m_searchEdit->setPlaceholderText(tr("搜索参数名称、分组或来源"));
        m_searchEdit->setClearButtonEnabled(true);

        filterRow1->addWidget(m_refreshButton);
        filterRow1->addWidget(m_groupFilter);
        filterRow1->addWidget(m_kindFilter);
        filterRow1->addWidget(m_onlyDiffCheck);
        filterRow1->addWidget(m_searchEdit, 1);
        filterCardLayout->addLayout(filterRow1);

        auto *filterRow2 = new QHBoxLayout;
        filterRow2->setContentsMargins(0, 0, 0, 0);
        filterRow2->setSpacing(8);

        m_countsCaption = new FluentQt::CaptionLabel(filterCard);
        m_countsCaption->setObjectName(QStringLiteral("recipeCountsCaption"));
        m_countsCaption->setTextFormat(Qt::PlainText);

        m_selectDiffButton = new FluentQt::PushButton(tr("仅勾选差异项"), filterCard);
        m_selectDiffButton->setObjectName(QStringLiteral("recipeSelectDiffButton"));
        m_selectAllButton = new FluentQt::PushButton(tr("全选"), filterCard);
        m_selectAllButton->setObjectName(QStringLiteral("recipeSelectAllButton"));
        m_selectNoneButton = new FluentQt::PushButton(tr("全不选"), filterCard);
        m_selectNoneButton->setObjectName(QStringLiteral("recipeSelectNoneButton"));

        filterRow2->addWidget(m_countsCaption, 1);
        filterRow2->addWidget(m_selectDiffButton);
        filterRow2->addWidget(m_selectAllButton);
        filterRow2->addWidget(m_selectNoneButton);
        filterCardLayout->addLayout(filterRow2);

        rightLayout->addWidget(filterCard);

        // Center diff & edit table (7 columns)
        m_diffTable = new FluentQt::TableWidget(rightPane);
        m_diffTable->setObjectName(QStringLiteral("recipeDiffTable"));
        configureTablePanel(m_diffTable, 36);
        enableHorizontalWheelScroll(m_diffTable);
        m_diffTable->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                                     QAbstractItemView::SelectedClicked);
        m_diffTable->setColumnCount(7);
        m_diffTable->setHorizontalHeaderLabels({tr("勾选"), tr("参数名称"), tr("分组"), tr("来源/地址"),
                                                tr("当前设备值"), tr("目标配方值"), tr("差异 / 校验状态")});
        auto *header = m_diffTable->horizontalHeader();
        header->setStretchLastSection(false);
        header->setSectionResizeMode(QHeaderView::Interactive);
        header->setSectionResizeMode(6, QHeaderView::Stretch);
        m_diffTable->setColumnWidth(0, 56);
        m_diffTable->setColumnWidth(1, 140);
        m_diffTable->setColumnWidth(2, 92);
        m_diffTable->setColumnWidth(3, 155);
        m_diffTable->setColumnWidth(4, 108);
        m_diffTable->setColumnWidth(5, 118);
        rightLayout->addWidget(m_diffTable, 1);

        // Bottom execution CardWidget
        auto *execCard = new FluentQt::SimpleCardWidget(rightPane);
        auto *execLayout = new QVBoxLayout(execCard);
        execLayout->setContentsMargins(14, 10, 14, 10);
        execLayout->setSpacing(10);

        auto *optionsRow1 = new QHBoxLayout;
        optionsRow1->setContentsMargins(0, 0, 0, 0);
        optionsRow1->setSpacing(10);

        optionsRow1->addWidget(new FluentQt::CaptionLabel(tr("写入间隔 (ms)"), execCard));
        m_stepIntervalSpin = new FluentQt::SpinBox(execCard);
        m_stepIntervalSpin->setObjectName(QStringLiteral("recipeStepIntervalSpin"));
        m_stepIntervalSpin->setRange(0, 60000);
        m_stepIntervalSpin->setSingleStep(10);
        m_stepIntervalSpin->setValue(50);
        m_stepIntervalSpin->setMinimumWidth(120);
        optionsRow1->addWidget(m_stepIntervalSpin);

        optionsRow1->addSpacing(6);
        optionsRow1->addWidget(new FluentQt::CaptionLabel(tr("回读超时 (ms)"), execCard));
        m_verifyTimeoutSpin = new FluentQt::SpinBox(execCard);
        m_verifyTimeoutSpin->setObjectName(QStringLiteral("recipeVerifyTimeoutSpin"));
        m_verifyTimeoutSpin->setRange(100, 60000);
        m_verifyTimeoutSpin->setSingleStep(100);
        m_verifyTimeoutSpin->setValue(1500);
        m_verifyTimeoutSpin->setMinimumWidth(128);
        optionsRow1->addWidget(m_verifyTimeoutSpin);

        optionsRow1->addSpacing(6);
        optionsRow1->addWidget(new FluentQt::CaptionLabel(tr("浮点容差"), execCard));
        m_toleranceSpin = new FluentQt::DoubleSpinBox(execCard);
        m_toleranceSpin->setObjectName(QStringLiteral("recipeToleranceSpin"));
        m_toleranceSpin->setRange(0.0, 1e6);
        m_toleranceSpin->setDecimals(4);
        m_toleranceSpin->setSingleStep(0.001);
        m_toleranceSpin->setValue(0.001);
        m_toleranceSpin->setMinimumWidth(132);
        optionsRow1->addWidget(m_toleranceSpin);
        optionsRow1->addStretch(1);
        execLayout->addLayout(optionsRow1);

        auto *optionsRow2 = new QHBoxLayout;
        optionsRow2->setContentsMargins(0, 0, 0, 0);
        optionsRow2->setSpacing(18);

        m_verifyCheck = new FluentQt::CheckBox(tr("自动回读校验"), execCard);
        m_verifyCheck->setObjectName(QStringLiteral("recipeVerifyCheck"));
        m_verifyCheck->setChecked(true);
        optionsRow2->addWidget(m_verifyCheck);

        m_stopOnErrorCheck = new FluentQt::CheckBox(tr("失败即停保护"), execCard);
        m_stopOnErrorCheck->setObjectName(QStringLiteral("recipeStopOnErrorCheck"));
        m_stopOnErrorCheck->setChecked(true);
        optionsRow2->addWidget(m_stopOnErrorCheck);
        optionsRow2->addStretch(1);
        execLayout->addLayout(optionsRow2);

        auto *actionRow = new QHBoxLayout;
        actionRow->setContentsMargins(0, 0, 0, 0);
        actionRow->setSpacing(8);

        m_statusBadge = FluentQt::InfoBadge::info(tr("就绪"), execCard);
        m_statusLabel = new FluentQt::StrongBodyLabel(tr("请选择或新建配方"), execCard);
        m_statusLabel->setObjectName(QStringLiteral("recipeStatusLabel"));
        m_statusLabel->setTextFormat(Qt::PlainText);

        m_overwriteButton = new FluentQt::PushButton(tr("将当前值覆盖到配方"), execCard);
        m_overwriteButton->setObjectName(QStringLiteral("recipeOverwriteCurrentButton"));
        m_applyButton =
            new FluentQt::PrimaryPushButton(FluentQt::icon(FluentQt::FluentIcon::Send), tr("写入所选参数"), execCard);
        m_applyButton->setObjectName(QStringLiteral("recipeApplyButton"));
        m_cancelButton =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Cancel), tr("中止写入"), execCard);
        m_cancelButton->setObjectName(QStringLiteral("recipeCancelButton"));

        actionRow->addWidget(m_statusBadge, 0, Qt::AlignVCenter);
        actionRow->addWidget(m_statusLabel, 1, Qt::AlignVCenter);
        actionRow->addWidget(m_overwriteButton);
        actionRow->addWidget(m_applyButton);
        actionRow->addWidget(m_cancelButton);
        execLayout->addLayout(actionRow);

        rightLayout->addWidget(execCard);

        splitter->addWidget(sidebarCard);
        splitter->addWidget(rightPane);
        splitter->setSizes({250, 810});
        splitter->setStretchFactor(0, 0);
        splitter->setStretchFactor(1, 1);
        root->addWidget(splitter, 1);

        // Wire signals
        connect(m_recipeList, &QListWidget::currentRowChanged, this, &RecipeManagerWindow::onRecipeSelectionChanged);
        connect(m_createButton, &QPushButton::clicked, this, &RecipeManagerWindow::onCreateRecipe);
        connect(m_duplicateButton, &QPushButton::clicked, this, &RecipeManagerWindow::onDuplicateRecipe);
        connect(m_renameButton, &QPushButton::clicked, this, &RecipeManagerWindow::onRenameRecipe);
        connect(m_deleteButton, &QPushButton::clicked, this, &RecipeManagerWindow::onDeleteRecipe);
        connect(m_importButton, &QPushButton::clicked, this, &RecipeManagerWindow::onImportRecipes);
        connect(m_exportButton, &QPushButton::clicked, this, &RecipeManagerWindow::onExportRecipe);
        connect(m_descriptionEdit, &QLineEdit::editingFinished, this, &RecipeManagerWindow::onDescriptionEdited);

        connect(m_refreshButton, &QPushButton::clicked, this, [this]() {
            if (!m_manager || !m_manager->isApplying())
                m_showExecOverlay = false;
            refreshLiveDiffValues();
            updateStatusBanner();
        });
        connect(m_groupFilter, &FluentQt::ComboBox::currentIndexChanged, this,
                [this](int) { applyTableFilters(); });
        connect(m_kindFilter, &FluentQt::ComboBox::currentIndexChanged, this,
                [this](int) { applyTableFilters(); });
        connect(m_onlyDiffCheck, &QCheckBox::toggled, this, [this](bool) { applyTableFilters(); });
        connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &) { applyTableFilters(); });

        connect(m_selectDiffButton, &QPushButton::clicked, this, &RecipeManagerWindow::onSelectDiffOnly);
        connect(m_selectAllButton, &QPushButton::clicked, this, [this]() { setVisibleRowsChecked(true); });
        connect(m_selectNoneButton, &QPushButton::clicked, this, [this]() { setVisibleRowsChecked(false); });
        connect(m_diffTable, &QTableWidget::itemChanged, this, &RecipeManagerWindow::onDiffTableItemChanged);

        connect(m_verifyCheck, &QCheckBox::toggled, this, [this](bool checked) {
            if (m_verifyTimeoutSpin)
                m_verifyTimeoutSpin->setEnabled(checked && (!m_manager || !m_manager->isApplying()));
        });
        connect(m_toleranceSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double) { refreshLiveDiffValues(); });

        connect(m_overwriteButton, &QPushButton::clicked, this, &RecipeManagerWindow::onOverwriteFromCurrent);
        connect(m_applyButton, &QPushButton::clicked, this, &RecipeManagerWindow::onApplySelected);
        connect(m_cancelButton, &QPushButton::clicked, this, [this]() {
            if (m_manager)
                m_manager->cancelApply();
        });
    }

    double currentTolerance() const { return m_toleranceSpin ? m_toleranceSpin->value() : 0.001; }

    RuntimeContext *runtimeContext() const
    {
        return m_manager ? qobject_cast<RuntimeContext *>(m_manager->parent()) : nullptr;
    }

    void recordRecipeAudit(const QString &actionKind, const QString &target, const QString &oldValue,
                           const QString &newValue, WriteOutcome outcome, const QString &detail) const
    {
        RuntimeContext *ctx = runtimeContext();
        AuditStore *audit = ctx ? ctx->auditStore() : nullptr;
        if (!audit) {
            return;
        }
        AccessController *access = ctx->accessController();
        AuditLogEntry entry;
        entry.operationId = audit->nextOperationId();
        entry.actorRole = access ? roleToId(access->currentRole()) : roleToId(AccessRole::Operator);
        entry.actorSource = QStringLiteral("Recipe");
        entry.actionKind = actionKind;
        entry.target = target;
        entry.oldValue = oldValue;
        entry.newValue = newValue;
        entry.outcome = outcome;
        entry.detail = detail;
        audit->record(entry);
    }

    bool isAuthorizedNow(AccessRole required) const
    {
        RuntimeContext *ctx = runtimeContext();
        AccessController *access = ctx ? ctx->accessController() : nullptr;
        if (!access || !access->isEnabled()) {
            return true;
        }
        access->checkInactivityTimeout();
        return access->isAuthorized(required);
    }

    bool verifyAuthorizedAtCommit(AccessRole required, const QString &actionKind, const QString &target,
                                  const QString &actionSummary)
    {
        if (isAuthorizedNow(required)) {
            return true;
        }
        recordRecipeAudit(actionKind, target, {}, {}, WriteOutcome::Denied,
                          tr("权限不足：%1").arg(actionSummary));
        FluentQt::InfoBar::warning(tr("权限不足"), tr("该操作需要 %1 或更高权限").arg(roleDisplayName(required)),
                                   Qt::Horizontal, true, 3000, FluentQt::InfoBarPosition::TopRight, this);
        return false;
    }

    bool ensureRecipeRole(AccessRole required, const QString &actionKind, const QString &target,
                          const QString &actionSummary)
    {
        RuntimeContext *ctx = runtimeContext();
        AccessController *access = ctx ? ctx->accessController() : nullptr;
        if (!access || !access->isEnabled()) {
            return true;
        }
        QPointer<RecipeManagerWindow> self(this);
        if (access->ensureAuthorized(required, actionSummary, this)) {
            return !self.isNull() && isAuthorizedNow(required);
        }
        if (!self) {
            return false;
        }
        recordRecipeAudit(actionKind, target, {}, {}, WriteOutcome::Denied,
                          tr("权限不足：%1").arg(actionSummary));
        FluentQt::InfoBar::warning(tr("权限不足"), tr("该操作需要 %1 或更高权限").arg(roleDisplayName(required)),
                                   Qt::Horizontal, true, 3000, FluentQt::InfoBarPosition::TopRight, this);
        return false;
    }

    void populateGroupFilter()
    {
        if (!m_groupFilter)
            return;
        const QSignalBlocker blocker(m_groupFilter);
        m_groupFilter->clear();
        m_groupFilter->addItem(tr("全部分组"), QIcon(), QStringLiteral("__all__"));
        if (!m_manager)
            return;

        QStringList groups;
        QSet<QString> seen;
        bool hasUngrouped = false;
        const auto points = m_manager->writablePoints();
        for (const auto &pt : points) {
            if (pt.group.isEmpty()) {
                hasUngrouped = true;
            } else if (!seen.contains(pt.group)) {
                seen.insert(pt.group);
                groups.append(pt.group);
            }
        }
        if (hasUngrouped && !groups.isEmpty())
            m_groupFilter->addItem(tr("未分组"), QIcon(), QString());
        for (const QString &group : std::as_const(groups))
            m_groupFilter->addItem(group, QIcon(), group);
        m_groupFilter->setCurrentIndex(0);
        m_groupFilter->setVisible(!groups.isEmpty());
    }

    void reloadRecipeList(bool selectFirstIfEmpty)
    {
        if (!m_recipeList || !m_manager)
            return;

        const QString prevId = m_activeRecipeId;
        const auto recipes = m_manager->recipes();
        int targetRow = -1;

        {
            const QSignalBlocker blocker(m_recipeList);
            m_recipeList->clear();
            for (int i = 0; i < recipes.size(); ++i) {
                const auto &rec = recipes.at(i);
                const QString label = tr("%1（%2 项）").arg(rec.name).arg(rec.items.size());
                auto *item = new QListWidgetItem(label);
                item->setData(Qt::UserRole, rec.id);
                QString tip = tr("%1 · %2 项 · 更新于 %3")
                                  .arg(rec.name)
                                  .arg(rec.items.size())
                                  .arg(formatUpdatedTime(rec.updatedAtMs));
                if (!rec.description.isEmpty())
                    tip += QLatin1Char('\n') + rec.description;
                item->setToolTip(tip);
                m_recipeList->addItem(item);
                if (rec.id == prevId)
                    targetRow = i;
            }
            if (targetRow < 0 && !recipes.isEmpty() && (selectFirstIfEmpty || !prevId.isEmpty()))
                targetRow = 0;
            if (targetRow >= 0)
                m_recipeList->setCurrentRow(targetRow);
        }

        const QString nextId = targetRow >= 0 ? recipes.at(targetRow).id : QString();
        const bool recipeChanged = (nextId != m_activeRecipeId);
        m_activeRecipeId = nextId;
        if (recipeChanged && (!m_manager->isApplying()))
            m_showExecOverlay = false;

        syncDescriptionEdit();
        rebuildDiffTable();
        updateControlStates();
        updateStatusBanner();
    }

    void selectRecipeById(const QString &recipeId)
    {
        if (!m_recipeList)
            return;
        for (int i = 0; i < m_recipeList->count(); ++i) {
            if (m_recipeList->item(i)->data(Qt::UserRole).toString() == recipeId) {
                m_recipeList->setCurrentRow(i);
                return;
            }
        }
    }

    void onRecipeSelectionChanged(int row)
    {
        QString nextId;
        if (m_recipeList && row >= 0 && row < m_recipeList->count())
            nextId = m_recipeList->item(row)->data(Qt::UserRole).toString();
        if (nextId == m_activeRecipeId)
            return;
        m_activeRecipeId = nextId;
        if (!m_manager || !m_manager->isApplying())
            m_showExecOverlay = false;
        syncDescriptionEdit();
        rebuildDiffTable();
        updateControlStates();
        updateStatusBanner();
    }

    void syncDescriptionEdit()
    {
        if (!m_descriptionEdit)
            return;
        const QSignalBlocker blocker(m_descriptionEdit);
        if (!m_manager || m_activeRecipeId.isEmpty()) {
            m_descriptionEdit->clear();
            return;
        }
        const auto rec = m_manager->recipeById(m_activeRecipeId);
        m_descriptionEdit->setText(rec ? rec->description : QString());
    }

    QHash<QString, RecipeManager::ItemExecResult> activeExecOverlayMap() const
    {
        QHash<QString, RecipeManager::ItemExecResult> map;
        if (!m_manager || !m_showExecOverlay || m_activeRecipeId.isEmpty())
            return map;
        const auto summary = m_manager->executionSummary();
        if (summary.recipeId != m_activeRecipeId || summary.items.isEmpty())
            return map;
        map.reserve(summary.items.size());
        for (const auto &item : summary.items)
            map.insert(item.pointName, item);
        return map;
    }

    void rebuildDiffTable()
    {
        if (!m_diffTable)
            return;

        m_populatingTable = true;
        const QSignalBlocker blocker(m_diffTable);
        m_cachedRows.clear();

        if (!m_manager || m_activeRecipeId.isEmpty()) {
            m_diffTable->setRowCount(0);
            m_populatingTable = false;
            updateCountsCaption();
            return;
        }

        const auto diffRows = m_manager->compareRecipe(m_activeRecipeId, currentTolerance());
        const auto execMap = activeExecOverlayMap();
        const bool applying = m_manager->isApplying();

        m_diffTable->setRowCount(int(diffRows.size()));
        m_cachedRows.reserve(diffRows.size());

        for (int r = 0; r < diffRows.size(); ++r) {
            const auto &row = diffRows.at(r);
            CachedRow cached;
            cached.pointName = row.point.name;
            cached.group = row.point.group;
            cached.kind = row.point.kind;
            cached.sourceSummary = row.point.sourceSummary;
            cached.status = row.status;
            cached.deltaText = row.deltaText;
            cached.currentQuality = row.currentQuality;
            m_cachedRows.append(std::move(cached));

            auto *checkItem = new QTableWidgetItem;
            Qt::ItemFlags checkFlags = Qt::ItemIsSelectable | Qt::ItemIsUserCheckable;
            if (!applying)
                checkFlags |= Qt::ItemIsEnabled;
            checkItem->setFlags(checkFlags);
            checkItem->setCheckState(row.selected ? Qt::Checked : Qt::Unchecked);
            m_diffTable->setItem(r, 0, checkItem);

            const QString displayName =
                row.point.unit.isEmpty() ? row.point.name : QStringLiteral("%1 (%2)").arg(row.point.name, row.point.unit);
            auto *nameItem = new QTableWidgetItem(displayName);
            nameItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            nameItem->setData(Qt::UserRole, row.point.name);
            nameItem->setToolTip(displayName);
            m_diffTable->setItem(r, 1, nameItem);

            auto *groupItem = new QTableWidgetItem(row.point.group);
            groupItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            groupItem->setToolTip(row.point.group);
            m_diffTable->setItem(r, 2, groupItem);

            auto *srcItem = new QTableWidgetItem(row.point.sourceSummary);
            srcItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            srcItem->setToolTip(row.point.sourceSummary);
            m_diffTable->setItem(r, 3, srcItem);

            auto *curItem = new QTableWidgetItem(row.currentText);
            curItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            curItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            curItem->setToolTip(row.point.unit.isEmpty()
                                    ? row.currentText
                                    : QStringLiteral("%1 %2").arg(row.currentText, row.point.unit));
            m_diffTable->setItem(r, 4, curItem);

            auto *targetItem = new QTableWidgetItem(row.targetText);
            Qt::ItemFlags targetFlags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
            if (!applying)
                targetFlags |= Qt::ItemIsEditable;
            targetItem->setFlags(targetFlags);
            targetItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            targetItem->setToolTip(tr("双击编辑目标配方值"));
            m_diffTable->setItem(r, 5, targetItem);

            auto *statusItem = new QTableWidgetItem;
            statusItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            applyStatusToItem(statusItem, row, execMap);
            m_diffTable->setItem(r, 6, statusItem);
        }

        m_populatingTable = false;
        applyTableFilters();
        updateCountsCaption();
    }

    void applyStatusToItem(QTableWidgetItem *statusItem, const RecipeManager::DiffRow &row,
                           const QHash<QString, RecipeManager::ItemExecResult> &execMap) const
    {
        if (!statusItem)
            return;
        const auto execIt = execMap.constFind(row.point.name);
        if (execIt != execMap.constEnd() && execIt->state != RecipeManager::ItemExecState::Idle) {
            const QString text = formatExecStatusCell(execIt.value());
            statusItem->setText(text);
            statusItem->setToolTip(execIt->message.isEmpty() ? text : execIt->message);
            const QColor col = execStateColor(execIt->state);
            statusItem->setForeground(col.isValid() ? QBrush(col) : QBrush());
            return;
        }
        const QString text = formatDiffStatusCell(row);
        statusItem->setText(text);
        statusItem->setToolTip(text);
        const QColor col = diffStatusColor(row.status);
        statusItem->setForeground(col.isValid() ? QBrush(col) : QBrush());
    }

    void scheduleLiveRefresh()
    {
        if (!isVisible() || !m_liveRefreshTimer)
            return;
        if (!m_liveRefreshTimer->isActive())
            m_liveRefreshTimer->start();
    }

    void refreshLiveDiffValues()
    {
        if (!m_manager || !m_diffTable || m_activeRecipeId.isEmpty())
            return;

        const auto isTableEditing = [this]() {
            QWidget *fw = QApplication::focusWidget();
            return fw && m_diffTable && m_diffTable->viewport() && m_diffTable->viewport()->isAncestorOf(fw);
        };
        const auto diffRows = m_manager->compareRecipe(m_activeRecipeId, currentTolerance());
        if (diffRows.size() != m_diffTable->rowCount()) {
            if (!isTableEditing())
                rebuildDiffTable();
            return;
        }

        QHash<QString, RecipeManager::DiffRow> diffByName;
        diffByName.reserve(diffRows.size());
        for (const auto &row : diffRows)
            diffByName.insert(row.point.name, row);

        const auto execMap = activeExecOverlayMap();
        const bool isEditing = isTableEditing();

        m_populatingTable = true;
        {
            const QSignalBlocker blocker(m_diffTable);
            for (int r = 0; r < m_diffTable->rowCount() && r < m_cachedRows.size(); ++r) {
                const QString &pointName = m_cachedRows.at(r).pointName;
                const auto it = diffByName.constFind(pointName);
                if (it == diffByName.constEnd())
                    continue;
                const auto &row = it.value();
                m_cachedRows[r].status = row.status;
                m_cachedRows[r].deltaText = row.deltaText;
                m_cachedRows[r].currentQuality = row.currentQuality;

                if (auto *curItem = m_diffTable->item(r, 4)) {
                    if (curItem->text() != row.currentText) {
                        curItem->setText(row.currentText);
                        curItem->setToolTip(row.point.unit.isEmpty()
                                                ? row.currentText
                                                : QStringLiteral("%1 %2").arg(row.currentText, row.point.unit));
                    }
                }
                if (auto *statusItem = m_diffTable->item(r, 6)) {
                    applyStatusToItem(statusItem, row, execMap);
                }
            }
        }
        m_populatingTable = false;

        if (!isEditing)
            applyTableFilters();
        updateCountsCaption();
    }

    void refreshStatusColumnColors()
    {
        refreshLiveDiffValues();
    }

    void applyTableFilters()
    {
        if (!m_diffTable)
            return;
        const QString groupData = m_groupFilter ? m_groupFilter->currentData().toString() : QStringLiteral("__all__");
        const int kindVal = m_kindFilter ? m_kindFilter->currentData().toInt() : int(KindAll);
        const bool onlyDiff = m_onlyDiffCheck && m_onlyDiffCheck->isChecked();
        const QString term = m_searchEdit ? m_searchEdit->text().trimmed() : QString();

        for (int r = 0; r < m_diffTable->rowCount() && r < m_cachedRows.size(); ++r) {
            const auto &meta = m_cachedRows.at(r);
            const bool groupOk = (groupData == QLatin1String("__all__")) || (meta.group == groupData);
            const bool kindOk = (kindVal == int(KindAll)) ||
                                (kindVal == int(KindDeviceOnly) && meta.kind == RecipeManager::PointKind::DevicePoint) ||
                                (kindVal == int(KindParamOnly) && meta.kind == RecipeManager::PointKind::Parameter);
            const bool diffOk = !onlyDiff || (meta.status == RecipeManager::DiffStatus::Different);
            const bool textOk = term.isEmpty() || meta.pointName.contains(term, Qt::CaseInsensitive) ||
                                meta.group.contains(term, Qt::CaseInsensitive) ||
                                meta.sourceSummary.contains(term, Qt::CaseInsensitive);
            m_diffTable->setRowHidden(r, !(groupOk && kindOk && diffOk && textOk));
        }
        updateCountsCaption();
    }

    void updateCountsCaption()
    {
        if (!m_countsCaption || !m_diffTable)
            return;
        int total = m_diffTable->rowCount();
        int diffCount = 0;
        int checkedCount = 0;
        for (int r = 0; r < total && r < m_cachedRows.size(); ++r) {
            if (m_cachedRows.at(r).status == RecipeManager::DiffStatus::Different)
                ++diffCount;
            if (const auto *chk = m_diffTable->item(r, 0); chk && chk->checkState() == Qt::Checked)
                ++checkedCount;
        }
        m_countsCaption->setText(tr("共 %1 项 · 差异 %2 项 · 已勾选 %3 项").arg(total).arg(diffCount).arg(checkedCount));
        if (m_applyButton && m_manager) {
            m_applyButton->setEnabled(!m_manager->isApplying() && !m_activeRecipeId.isEmpty() && checkedCount > 0);
        }
    }

    void onDiffTableItemChanged(QTableWidgetItem *item)
    {
        if (m_populatingTable || !item || !m_manager || m_activeRecipeId.isEmpty() || m_manager->isApplying())
            return;
        const int row = item->row();
        if (row < 0 || row >= m_cachedRows.size())
            return;
        const QString &pointName = m_cachedRows.at(row).pointName;

        auto recOpt = m_manager->recipeById(m_activeRecipeId);
        if (!recOpt)
            return;
        RecipeManager::Recipe rec = std::move(*recOpt);

        if (item->column() == 0) {
            // Only persist selection changes back to the saved recipe when Engineer+ is authorized;
            // lower roles still adjust in-memory selection for the current apply run.
            if (isAuthorizedNow(AccessRole::Engineer)) {
                const bool checked = (item->checkState() == Qt::Checked);
                for (auto &ri : rec.items) {
                    if (ri.pointName == pointName) {
                        ri.selected = checked;
                        break;
                    }
                }
                m_selfSaving = true;
                m_manager->saveRecipe(rec);
                m_selfSaving = false;
            }
            updateCountsCaption();
        } else if (item->column() == 5) {
            const QString newTarget = item->text().trimmed();
            const QString recipeId = m_activeRecipeId;
            const QString recipeName = rec.name;
            QPointer<RecipeManagerWindow> self(this);
            if (!ensureRecipeRole(AccessRole::Engineer, QStringLiteral("recipe_update"), recipeName,
                                  tr("编辑配方参数：%1").arg(pointName))) {
                if (self)
                    rebuildDiffTable();
                return;
            }
            if (!self || !m_manager || m_manager->isApplying())
                return;
            auto freshRecOpt = m_manager->recipeById(recipeId);
            if (!freshRecOpt)
                return;
            RecipeManager::Recipe freshRec = std::move(*freshRecOpt);
            QString oldTarget;
            bool found = false;
            for (auto &ri : freshRec.items) {
                if (ri.pointName == pointName) {
                    oldTarget = ri.targetValue;
                    ri.targetValue = newTarget;
                    found = true;
                    break;
                }
            }
            if (!found) {
                RecipeManager::RecipeItem added;
                added.pointName = pointName;
                added.targetValue = newTarget;
                added.selected = true;
                freshRec.items.append(std::move(added));
            }
            m_showExecOverlay = false;
            m_selfSaving = true;
            QString saveErr;
            const bool saved = m_manager->saveRecipe(freshRec, &saveErr);
            m_selfSaving = false;
            if (saved) {
                recordRecipeAudit(QStringLiteral("recipe_update"),
                                  QStringLiteral("%1.%2").arg(freshRec.name, pointName), oldTarget, newTarget,
                                  WriteOutcome::Acknowledged, tr("修改配方目标值"));
            } else if (!saveErr.isEmpty()) {
                FluentQt::InfoBar::error(tr("保存配方失败"), saveErr, Qt::Horizontal, true, 3500,
                                         FluentQt::InfoBarPosition::TopRight, this);
            }
            refreshLiveDiffValues();
            updateStatusBanner();
        }
    }

    void persistTableCheckStates()
    {
        if (!m_manager || m_activeRecipeId.isEmpty() || !m_diffTable)
            return;
        if (!isAuthorizedNow(AccessRole::Engineer)) {
            updateCountsCaption();
            return;
        }
        auto recOpt = m_manager->recipeById(m_activeRecipeId);
        if (!recOpt)
            return;
        RecipeManager::Recipe rec = std::move(*recOpt);
        QHash<QString, bool> checkedMap;
        for (int r = 0; r < m_diffTable->rowCount() && r < m_cachedRows.size(); ++r) {
            const auto *chk = m_diffTable->item(r, 0);
            checkedMap.insert(m_cachedRows.at(r).pointName, chk && chk->checkState() == Qt::Checked);
        }
        for (auto &ri : rec.items) {
            const auto it = checkedMap.constFind(ri.pointName);
            if (it != checkedMap.constEnd())
                ri.selected = it.value();
        }
        m_selfSaving = true;
        m_manager->saveRecipe(rec);
        m_selfSaving = false;
        updateCountsCaption();
    }

    void setVisibleRowsChecked(bool checked)
    {
        if (!m_diffTable || (m_manager && m_manager->isApplying()))
            return;
        m_populatingTable = true;
        {
            const QSignalBlocker blocker(m_diffTable);
            for (int r = 0; r < m_diffTable->rowCount(); ++r) {
                if (m_diffTable->isRowHidden(r))
                    continue;
                if (auto *chk = m_diffTable->item(r, 0))
                    chk->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
            }
        }
        m_populatingTable = false;
        persistTableCheckStates();
    }

    void onSelectDiffOnly()
    {
        if (!m_diffTable || (m_manager && m_manager->isApplying()))
            return;
        m_populatingTable = true;
        {
            const QSignalBlocker blocker(m_diffTable);
            for (int r = 0; r < m_diffTable->rowCount() && r < m_cachedRows.size(); ++r) {
                if (auto *chk = m_diffTable->item(r, 0)) {
                    const bool check =
                        !m_diffTable->isRowHidden(r) && m_cachedRows.at(r).status == RecipeManager::DiffStatus::Different;
                    chk->setCheckState(check ? Qt::Checked : Qt::Unchecked);
                }
            }
        }
        m_populatingTable = false;
        persistTableCheckStates();
    }

    void onCreateRecipe()
    {
        if (!m_manager || m_manager->isApplying())
            return;
        if (!ensureRecipeRole(AccessRole::Engineer, QStringLiteral("recipe_create"), QStringLiteral("recipe"),
                              tr("新建配方")))
            return;

        QPointer<RecipeManagerWindow> self(this);
        auto *dialog = new AppDialog(tr("新建配方"), this);
        QPointer<AppDialog> dlgGuard(dialog);
        dialog->setPreferredSize(QSize(460, 290));
        auto *form = new QFormLayout;
        dialog->viewLayout()->addLayout(form);

        auto *nameEdit = new FluentQt::LineEdit(dialog);
        nameEdit->setObjectName(QStringLiteral("recipeCreateNameEdit"));
        nameEdit->setText(tr("配方 %1").arg(m_manager->recipes().size() + 1));
        nameEdit->selectAll();

        auto *descEdit = new FluentQt::LineEdit(dialog);
        descEdit->setObjectName(QStringLiteral("recipeCreateDescEdit"));
        descEdit->setPlaceholderText(tr("可选：输入配方用途或工艺说明"));

        auto *onlyValidCheck = new FluentQt::CheckBox(tr("仅包含当前有效的参数值"), dialog);
        onlyValidCheck->setChecked(false);

        auto *errorLabel = new FluentQt::CaptionLabel(dialog);
        errorLabel->setTextColor(FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Light),
                                 FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Dark));

        form->addRow(tr("配方名称"), nameEdit);
        form->addRow(tr("配方说明"), descEdit);
        form->addRow(QString(), onlyValidCheck);
        form->addRow(errorLabel);

        dialog->setValidator([nameEdit, errorLabel]() {
            if (nameEdit->text().trimmed().isEmpty()) {
                errorLabel->setText(tr("配方名称不能为空"));
                return false;
            }
            errorLabel->clear();
            return true;
        });

        const int rc = dialog->exec();
        const QString nameText = dlgGuard ? nameEdit->text().trimmed() : QString();
        const QString descText = dlgGuard ? descEdit->text().trimmed() : QString();
        const bool onlyValid = dlgGuard && onlyValidCheck->isChecked();
        if (dlgGuard)
            dlgGuard->deleteLater();
        if (!self || !m_manager || m_manager->isApplying() || rc != QDialog::Accepted)
            return;
        if (!verifyAuthorizedAtCommit(AccessRole::Engineer, QStringLiteral("recipe_create"), nameText,
                                      tr("新建配方")))
            return;

        const QString newId = m_manager->createRecipeFromCurrent(nameText, descText, onlyValid);
        if (!newId.isEmpty()) {
            recordRecipeAudit(QStringLiteral("recipe_create"), nameText, {}, descText, WriteOutcome::Acknowledged,
                              tr("新建配方"));
            selectRecipeById(newId);
        }
    }

    void onDuplicateRecipe()
    {
        if (!m_manager || m_activeRecipeId.isEmpty() || m_manager->isApplying())
            return;
        const auto recOpt = m_manager->recipeById(m_activeRecipeId);
        const QString sourceName = recOpt ? recOpt->name : m_activeRecipeId;
        const QString targetId = m_activeRecipeId;
        QPointer<RecipeManagerWindow> self(this);
        if (!ensureRecipeRole(AccessRole::Engineer, QStringLiteral("recipe_duplicate"), sourceName,
                              tr("复制配方：%1").arg(sourceName)))
            return;
        if (!self || !m_manager || m_manager->isApplying())
            return;
        if (!verifyAuthorizedAtCommit(AccessRole::Engineer, QStringLiteral("recipe_duplicate"), sourceName,
                                      tr("复制配方：%1").arg(sourceName)))
            return;
        const QString newId = m_manager->duplicateRecipe(targetId);
        if (!newId.isEmpty()) {
            const auto created = m_manager->recipeById(newId);
            recordRecipeAudit(QStringLiteral("recipe_duplicate"), created ? created->name : newId, sourceName,
                              created ? created->name : newId, WriteOutcome::Acknowledged, tr("复制配方"));
            selectRecipeById(newId);
        }
    }

    void onRenameRecipe()
    {
        if (!m_manager || m_activeRecipeId.isEmpty() || m_manager->isApplying())
            return;
        const auto recOpt = m_manager->recipeById(m_activeRecipeId);
        if (!recOpt)
            return;
        const QString oldName = recOpt->name;
        const QString oldDesc = recOpt->description;
        const QString targetId = m_activeRecipeId;
        QPointer<RecipeManagerWindow> self(this);
        if (!ensureRecipeRole(AccessRole::Engineer, QStringLiteral("recipe_rename"), oldName,
                              tr("重命名配方：%1").arg(oldName)))
            return;
        if (!self || !m_manager || m_manager->isApplying())
            return;

        auto *dialog = new AppDialog(tr("重命名配方"), this);
        QPointer<AppDialog> dlgGuard(dialog);
        dialog->setPreferredSize(QSize(460, 260));
        auto *form = new QFormLayout;
        dialog->viewLayout()->addLayout(form);

        auto *nameEdit = new FluentQt::LineEdit(dialog);
        nameEdit->setText(oldName);
        nameEdit->selectAll();
        auto *descEdit = new FluentQt::LineEdit(dialog);
        descEdit->setText(oldDesc);
        auto *errorLabel = new FluentQt::CaptionLabel(dialog);
        errorLabel->setTextColor(FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Light),
                                 FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Dark));

        form->addRow(tr("配方名称"), nameEdit);
        form->addRow(tr("配方说明"), descEdit);
        form->addRow(errorLabel);

        dialog->setValidator([nameEdit, errorLabel]() {
            if (nameEdit->text().trimmed().isEmpty()) {
                errorLabel->setText(tr("配方名称不能为空"));
                return false;
            }
            errorLabel->clear();
            return true;
        });

        const int rc = dialog->exec();
        const QString newName = dlgGuard ? nameEdit->text().trimmed() : QString();
        const QString newDesc = dlgGuard ? descEdit->text().trimmed() : QString();
        if (dlgGuard)
            dlgGuard->deleteLater();
        if (!self || !m_manager || m_manager->isApplying() || rc != QDialog::Accepted)
            return;
        if (!verifyAuthorizedAtCommit(AccessRole::Engineer, QStringLiteral("recipe_rename"), oldName,
                                      tr("重命名配方：%1").arg(oldName)))
            return;

        QString err;
        if (!m_manager->renameRecipe(targetId, newName, newDesc, &err)) {
            FluentQt::InfoBar::error(tr("重命名失败"), err, Qt::Horizontal, true, 3500,
                                     FluentQt::InfoBarPosition::TopRight, this);
        } else {
            recordRecipeAudit(QStringLiteral("recipe_rename"), newName, oldName, newName,
                              WriteOutcome::Acknowledged, tr("重命名配方"));
        }
    }

    void onDeleteRecipe()
    {
        if (!m_manager || m_activeRecipeId.isEmpty() || m_manager->isApplying())
            return;
        const auto recOpt = m_manager->recipeById(m_activeRecipeId);
        if (!recOpt)
            return;
        const QString targetName = recOpt->name;
        const QString targetId = m_activeRecipeId;
        QPointer<RecipeManagerWindow> self(this);
        if (!ensureRecipeRole(AccessRole::Engineer, QStringLiteral("recipe_delete"), targetName,
                              tr("删除配方：%1").arg(targetName)))
            return;
        if (!self || !m_manager || m_manager->isApplying())
            return;

        auto *dialog = new AppDialog(tr("删除配方"), this);
        QPointer<AppDialog> dlgGuard(dialog);
        dialog->setPreferredSize(QSize(420, 200));
        auto *msg = new FluentQt::BodyLabel(tr("确定要删除配方“%1”吗？此操作无法撤销。").arg(targetName), dialog);
        msg->setWordWrap(true);
        dialog->viewLayout()->addWidget(msg);

        const int rc = dialog->exec();
        if (dlgGuard)
            dlgGuard->deleteLater();
        if (!self || !m_manager || m_manager->isApplying() || rc != QDialog::Accepted)
            return;
        if (!verifyAuthorizedAtCommit(AccessRole::Engineer, QStringLiteral("recipe_delete"), targetName,
                                      tr("删除配方：%1").arg(targetName)))
            return;

        QString err;
        if (!m_manager->deleteRecipe(targetId, &err)) {
            FluentQt::InfoBar::error(tr("删除失败"), err, Qt::Horizontal, true, 3500,
                                     FluentQt::InfoBarPosition::TopRight, this);
        } else {
            recordRecipeAudit(QStringLiteral("recipe_delete"), targetName, targetName, {},
                              WriteOutcome::Acknowledged, tr("删除配方"));
        }
    }

    void onDescriptionEdited()
    {
        if (!m_manager || m_activeRecipeId.isEmpty() || m_manager->isApplying() || !m_descriptionEdit)
            return;
        const auto recOpt = m_manager->recipeById(m_activeRecipeId);
        if (!recOpt)
            return;
        const QString newDesc = m_descriptionEdit->text().trimmed();
        if (newDesc == recOpt->description)
            return;
        const QString targetId = m_activeRecipeId;
        const QString recName = recOpt->name;
        const QString oldDesc = recOpt->description;
        QPointer<RecipeManagerWindow> self(this);
        if (!ensureRecipeRole(AccessRole::Engineer, QStringLiteral("recipe_update"), recName,
                              tr("更新配方说明：%1").arg(recName))) {
            if (self)
                syncDescriptionEdit();
            return;
        }
        if (!self || !m_manager || m_manager->isApplying())
            return;
        if (!verifyAuthorizedAtCommit(AccessRole::Engineer, QStringLiteral("recipe_update"), recName,
                                      tr("更新配方说明：%1").arg(recName))) {
            syncDescriptionEdit();
            return;
        }
        QString err;
        m_selfSaving = true;
        const bool ok = m_manager->renameRecipe(targetId, recName, newDesc, &err);
        m_selfSaving = false;
        if (!ok && !err.isEmpty()) {
            FluentQt::InfoBar::error(tr("更新配方说明失败"), err, Qt::Horizontal, true, 3500,
                                     FluentQt::InfoBarPosition::TopRight, this);
        } else if (ok) {
            recordRecipeAudit(QStringLiteral("recipe_update"), recName, oldDesc, newDesc,
                              WriteOutcome::Acknowledged, tr("更新配方说明"));
        }
    }

    void onImportRecipes()
    {
        if (!m_manager || m_manager->isApplying())
            return;
        QPointer<RecipeManagerWindow> self(this);
        if (!ensureRecipeRole(AccessRole::Engineer, QStringLiteral("recipe_import"), QStringLiteral("recipe"),
                              tr("导入配方")))
            return;
        if (!self || !m_manager || m_manager->isApplying())
            return;
        const QString path = QFileDialog::getOpenFileName(
            this, tr("导入配方文件"), QString(), tr("配方文件 (*.json *.csv);;JSON 文件 (*.json);;CSV 文件 (*.csv)"));
        if (!self || !m_manager || m_manager->isApplying() || path.isEmpty())
            return;
        if (!verifyAuthorizedAtCommit(AccessRole::Engineer, QStringLiteral("recipe_import"), path, tr("导入配方")))
            return;

        QString err;
        int count = 0;
        if (m_manager->importRecipesFromFile(path, &err, &count)) {
            const auto all = m_manager->recipes();
            if (!all.isEmpty())
                selectRecipeById(all.last().id);
            recordRecipeAudit(QStringLiteral("recipe_import"), path, {}, QString::number(count),
                              WriteOutcome::Acknowledged, tr("已成功导入 %1 个配方").arg(count));
            FluentQt::InfoBar::success(tr("导入配方成功"), tr("已成功导入 %1 个配方").arg(count), Qt::Horizontal, true,
                                       3500, FluentQt::InfoBarPosition::TopRight, this);
        } else {
            FluentQt::InfoBar::error(tr("导入配方失败"), err.isEmpty() ? tr("无法解析所选文件") : err, Qt::Horizontal,
                                     true, 4000, FluentQt::InfoBarPosition::TopRight, this);
        }
    }

    void onExportRecipe()
    {
        if (!m_manager || m_activeRecipeId.isEmpty())
            return;
        const auto recOpt = m_manager->recipeById(m_activeRecipeId);
        if (!recOpt)
            return;

        QString safeName = recOpt->name;
        for (QChar &ch : safeName) {
            if (ch == QLatin1Char('/') || ch == QLatin1Char('\\') || ch == QLatin1Char(':') || ch == QLatin1Char('*') ||
                ch == QLatin1Char('?') || ch == QLatin1Char('"') || ch == QLatin1Char('<') || ch == QLatin1Char('>') ||
                ch == QLatin1Char('|')) {
                ch = QLatin1Char('_');
            }
        }
        const QString targetId = m_activeRecipeId;
        const QString defaultFile = safeName.isEmpty() ? QStringLiteral("recipe.json") : safeName + QStringLiteral(".json");
        QPointer<RecipeManagerWindow> self(this);
        const QString path = QFileDialog::getSaveFileName(
            this, tr("导出配方文件"), defaultFile, tr("JSON 文件 (*.json);;CSV 文件 (*.csv)"));
        if (!self || !m_manager || path.isEmpty())
            return;

        QString err;
        if (m_manager->exportRecipeToFile(targetId, path, &err)) {
            FluentQt::InfoBar::success(tr("导出配方成功"), tr("已保存到 %1").arg(path), Qt::Horizontal, true, 3500,
                                       FluentQt::InfoBarPosition::TopRight, this);
        } else {
            FluentQt::InfoBar::error(tr("导出配方失败"), err.isEmpty() ? tr("无法写入导出文件") : err, Qt::Horizontal,
                                     true, 4000, FluentQt::InfoBarPosition::TopRight, this);
        }
    }

    void onOverwriteFromCurrent()
    {
        if (!m_manager || m_activeRecipeId.isEmpty() || m_manager->isApplying())
            return;
        const auto recOpt = m_manager->recipeById(m_activeRecipeId);
        const QString recName = recOpt ? recOpt->name : m_activeRecipeId;
        const QString targetId = m_activeRecipeId;
        QPointer<RecipeManagerWindow> self(this);
        if (!ensureRecipeRole(AccessRole::Engineer, QStringLiteral("recipe_update"), recName,
                              tr("覆盖更新配方：%1").arg(recName)))
            return;
        if (!self || !m_manager || m_manager->isApplying())
            return;
        if (!verifyAuthorizedAtCommit(AccessRole::Engineer, QStringLiteral("recipe_update"), recName,
                                      tr("覆盖更新配方：%1").arg(recName)))
            return;
        m_showExecOverlay = false;
        QString err;
        if (m_manager->updateRecipeFromCurrent(targetId, true, &err)) {
            recordRecipeAudit(QStringLiteral("recipe_update"), recName, {}, {}, WriteOutcome::Acknowledged,
                              tr("已将当前有效参数值覆盖到配方"));
            FluentQt::InfoBar::success(tr("已更新配方"), tr("已将当前有效参数值覆盖到配方"), Qt::Horizontal, true, 3000,
                                       FluentQt::InfoBarPosition::TopRight, this);
        } else {
            FluentQt::InfoBar::error(tr("更新配方失败"), err, Qt::Horizontal, true, 3500,
                                     FluentQt::InfoBarPosition::TopRight, this);
        }
    }

    void onApplySelected()
    {
        if (!m_manager || m_activeRecipeId.isEmpty() || m_manager->isApplying() || !m_diffTable)
            return;

        const auto recOpt = m_manager->recipeById(m_activeRecipeId);
        const QString recName = recOpt ? recOpt->name : m_activeRecipeId;
        const QString targetId = m_activeRecipeId;
        QPointer<RecipeManagerWindow> self(this);
        if (!ensureRecipeRole(AccessRole::Operator, QStringLiteral("recipe_apply"), recName,
                              tr("下发配方：%1").arg(recName)))
            return;
        if (!self || !m_manager || m_manager->isApplying() || !m_diffTable)
            return;
        if (!verifyAuthorizedAtCommit(AccessRole::Operator, QStringLiteral("recipe_apply"), recName,
                                      tr("下发配方：%1").arg(recName)))
            return;

        QStringList selectedPoints;
        for (int r = 0; r < m_diffTable->rowCount() && r < m_cachedRows.size(); ++r) {
            const auto *chk = m_diffTable->item(r, 0);
            if (chk && chk->checkState() == Qt::Checked)
                selectedPoints.append(m_cachedRows.at(r).pointName);
        }
        if (selectedPoints.isEmpty()) {
            FluentQt::InfoBar::warning(tr("无法下发配方"), tr("请至少勾选一个要写入的参数"), Qt::Horizontal, true,
                                       3000, FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        RecipeManager::ExecutionOptions opts;
        opts.stepIntervalMs = m_stepIntervalSpin ? m_stepIntervalSpin->value() : 50;
        opts.verifyReadback = m_verifyCheck ? m_verifyCheck->isChecked() : true;
        opts.verifyTimeoutMs = m_verifyTimeoutSpin ? m_verifyTimeoutSpin->value() : 1500;
        opts.tolerance = currentTolerance();
        opts.stopOnError = m_stopOnErrorCheck ? m_stopOnErrorCheck->isChecked() : true;

        m_showExecOverlay = true;
        QString err;
        if (!m_manager->startApply(targetId, selectedPoints, opts, &err)) {
            m_showExecOverlay = false;
            FluentQt::InfoBar::warning(tr("无法下发配方"), err.isEmpty() ? tr("启动配方写入失败") : err,
                                       Qt::Horizontal, true, 4000, FluentQt::InfoBarPosition::TopRight, this);
        }
    }

    void updateControlStates()
    {
        const bool applying = m_manager && m_manager->isApplying();
        const bool hasRecipe = !m_activeRecipeId.isEmpty();

        if (m_recipeList)
            m_recipeList->setEnabled(!applying);
        if (m_createButton)
            m_createButton->setEnabled(!applying);
        if (m_duplicateButton)
            m_duplicateButton->setEnabled(!applying && hasRecipe);
        if (m_renameButton)
            m_renameButton->setEnabled(!applying && hasRecipe);
        if (m_deleteButton)
            m_deleteButton->setEnabled(!applying && hasRecipe);
        if (m_importButton)
            m_importButton->setEnabled(!applying);
        if (m_exportButton)
            m_exportButton->setEnabled(hasRecipe);
        if (m_descriptionEdit)
            m_descriptionEdit->setEnabled(!applying && hasRecipe);

        if (m_selectDiffButton)
            m_selectDiffButton->setEnabled(!applying && hasRecipe);
        if (m_selectAllButton)
            m_selectAllButton->setEnabled(!applying && hasRecipe);
        if (m_selectNoneButton)
            m_selectNoneButton->setEnabled(!applying && hasRecipe);

        if (m_stepIntervalSpin)
            m_stepIntervalSpin->setEnabled(!applying);
        if (m_verifyCheck)
            m_verifyCheck->setEnabled(!applying);
        if (m_verifyTimeoutSpin)
            m_verifyTimeoutSpin->setEnabled(!applying && m_verifyCheck && m_verifyCheck->isChecked());
        if (m_toleranceSpin)
            m_toleranceSpin->setEnabled(!applying);
        if (m_stopOnErrorCheck)
            m_stopOnErrorCheck->setEnabled(!applying);

        if (m_overwriteButton)
            m_overwriteButton->setEnabled(!applying && hasRecipe);
        if (m_cancelButton)
            m_cancelButton->setEnabled(applying);

        if (m_diffTable) {
            m_populatingTable = true;
            const QSignalBlocker blocker(m_diffTable);
            for (int r = 0; r < m_diffTable->rowCount(); ++r) {
                if (auto *chk = m_diffTable->item(r, 0)) {
                    Qt::ItemFlags flags = Qt::ItemIsSelectable | Qt::ItemIsUserCheckable;
                    if (!applying)
                        flags |= Qt::ItemIsEnabled;
                    chk->setFlags(flags);
                }
                if (auto *target = m_diffTable->item(r, 5)) {
                    Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
                    if (!applying)
                        flags |= Qt::ItemIsEditable;
                    target->setFlags(flags);
                }
            }
            m_populatingTable = false;
        }
        updateCountsCaption();
    }

    void updateStatusBanner()
    {
        if (!m_statusBadge || !m_statusLabel)
            return;

        using FluentQt::FluentSystemColor;
        using FluentQt::Theme;

        if (!m_manager) {
            m_statusBadge->setText(tr("未就绪"));
            m_statusBadge->setLevel(FluentQt::InfoLevel::Info);
            m_statusLabel->setText(tr("未连接到配方引擎"));
            return;
        }

        const auto summary = m_manager->executionSummary();
        if (summary.running) {
            m_statusBadge->setText(tr("下发中"));
            m_statusBadge->setLevel(FluentQt::InfoLevel::Attention);
            m_statusLabel->setText(summary.statusMessage.isEmpty()
                                       ? tr("正在下发（%1/%2）").arg(summary.completedCount).arg(summary.totalCount)
                                       : summary.statusMessage);
            m_statusLabel->setTextColor(FluentQt::themeColor(), FluentQt::themeColor());
            return;
        }

        if (m_showExecOverlay && summary.recipeId == m_activeRecipeId && summary.totalCount > 0) {
            if (summary.cancelled) {
                m_statusBadge->setText(tr("已中止"));
                m_statusBadge->setLevel(FluentQt::InfoLevel::Warning);
                m_statusLabel->setText(summary.statusMessage);
                m_statusLabel->setTextColor(FluentQt::color(FluentSystemColor::CautionForeground, Theme::Light),
                                            FluentQt::color(FluentSystemColor::CautionForeground, Theme::Dark));
            } else if (summary.failedCount > 0 || summary.abortedByStopOnError) {
                m_statusBadge->setText(tr("失败"));
                m_statusBadge->setLevel(FluentQt::InfoLevel::Error);
                m_statusLabel->setText(summary.statusMessage);
                m_statusLabel->setTextColor(FluentQt::color(FluentSystemColor::CriticalForeground, Theme::Light),
                                            FluentQt::color(FluentSystemColor::CriticalForeground, Theme::Dark));
            } else {
                m_statusBadge->setText(tr("完成"));
                m_statusBadge->setLevel(FluentQt::InfoLevel::Success);
                m_statusLabel->setText(summary.statusMessage);
                m_statusLabel->setTextColor(FluentQt::color(FluentSystemColor::SuccessForeground, Theme::Light),
                                            FluentQt::color(FluentSystemColor::SuccessForeground, Theme::Dark));
            }
            return;
        }

        m_statusBadge->setText(tr("就绪"));
        m_statusBadge->setLevel(FluentQt::InfoLevel::Info);
        m_statusLabel->setTextColor(QColor(0x54, 0x54, 0x54), QColor(0xC4, 0xC4, 0xC4));
        if (m_activeRecipeId.isEmpty()) {
            const int writableCount = int(m_manager->writablePoints().size());
            m_statusLabel->setText(writableCount > 0 ? tr("工程共有 %1 个可写参数，请新建或导入配方").arg(writableCount)
                                                     : tr("当前工程暂无可写设备点或工程参数"));
        } else {
            const auto rec = m_manager->recipeById(m_activeRecipeId);
            m_statusLabel->setText(rec ? tr("当前配方：%1 · 更新于 %2")
                                             .arg(rec->name, formatUpdatedTime(rec->updatedAtMs))
                                       : tr("请选择或新建配方"));
        }
    }

    QPointer<RecipeManager> m_manager;
    QTimer *m_liveRefreshTimer = nullptr;
    QString m_activeRecipeId;
    QList<CachedRow> m_cachedRows;
    bool m_populatingTable = false;
    bool m_selfSaving = false;
    bool m_showExecOverlay = false;

    // Left sidebar
    FluentQt::ListWidget *m_recipeList = nullptr;
    FluentQt::PrimaryPushButton *m_createButton = nullptr;
    FluentQt::PushButton *m_duplicateButton = nullptr;
    FluentQt::PushButton *m_renameButton = nullptr;
    FluentQt::PushButton *m_deleteButton = nullptr;
    FluentQt::PushButton *m_importButton = nullptr;
    FluentQt::PushButton *m_exportButton = nullptr;
    FluentQt::LineEdit *m_descriptionEdit = nullptr;

    // Right main pane
    FluentQt::PushButton *m_refreshButton = nullptr;
    FluentQt::ComboBox *m_groupFilter = nullptr;
    FluentQt::ComboBox *m_kindFilter = nullptr;
    FluentQt::CheckBox *m_onlyDiffCheck = nullptr;
    FluentQt::LineEdit *m_searchEdit = nullptr;
    FluentQt::CaptionLabel *m_countsCaption = nullptr;
    FluentQt::PushButton *m_selectDiffButton = nullptr;
    FluentQt::PushButton *m_selectAllButton = nullptr;
    FluentQt::PushButton *m_selectNoneButton = nullptr;
    FluentQt::TableWidget *m_diffTable = nullptr;

    // Bottom execution card
    FluentQt::SpinBox *m_stepIntervalSpin = nullptr;
    FluentQt::CheckBox *m_verifyCheck = nullptr;
    FluentQt::SpinBox *m_verifyTimeoutSpin = nullptr;
    FluentQt::DoubleSpinBox *m_toleranceSpin = nullptr;
    FluentQt::CheckBox *m_stopOnErrorCheck = nullptr;
    FluentQt::InfoBadge *m_statusBadge = nullptr;
    FluentQt::StrongBodyLabel *m_statusLabel = nullptr;
    FluentQt::PushButton *m_overwriteButton = nullptr;
    FluentQt::PrimaryPushButton *m_applyButton = nullptr;
    FluentQt::PushButton *m_cancelButton = nullptr;
};

} // namespace

void openRecipeManagerDialog(const QJsonObject &logic, RecipeManager *manager, QWidget *parent)
{
    if (!manager)
        return;

    auto &dialogs = openDialogs();
    if (QWidget *existing = dialogs.value(manager)) {
        if (existing->isMinimized())
            existing->showNormal();
        existing->show();
        existing->raise();
        existing->activateWindow();
        return;
    }

    QWidget *host = visibleWindow(parent);
    auto *window = new RecipeManagerWindow(logic, manager, host);
    dialogs.insert(manager, window);
    QObject::connect(window, &QObject::destroyed, [manager, window]() {
        auto &map = openDialogs();
        if (map.value(manager) == window)
            map.remove(manager);
    });
    window->show();
    window->raise();
    window->activateWindow();
}

} // namespace fhmi
