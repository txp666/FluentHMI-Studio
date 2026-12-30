#include "studio/preview_page.h"

#include "core/project.h"
#include "core/runtime_policy.h"
#include "core/test_sequence.h"
#include "runtime/access_control.h"
#include "runtime/audit_log_view.h"
#include "runtime/comm_diagnostics_view.h"
#include "runtime/data_recorder.h"
#include "runtime/data_recorder_view.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/fault_recorder.h"
#include "runtime/fault_recorder_view.h"
#include "runtime/point_simulator.h"
#include "runtime/project_data_view.h"
#include "runtime/periodic_task_view.h"
#include "runtime/recipe_manager.h"
#include "runtime/recipe_manager_view.h"
#include "runtime/runtime_context.h"
#include "runtime/runtime_surface.h"
#include "runtime/test_sequencer.h"
#include "runtime/test_sequencer_view.h"
#include "runtime/ui_helpers.h"
#include "studio/point_simulator_view.h"

#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/StyleSheet.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/InfoBar.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>

#include <QtCore/QFileInfo>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {

namespace {

bool projectHasVisionWidgets(const QJsonArray &widgets)
{
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        return widget.value(QStringLiteral("type")).toString() != QLatin1String("VisionView");
    });
}

} // namespace

void showInfoBar(QWidget *parent, const QString &title, const QString &content, const QString &type, int durationMs)
{
    using FluentQt::InfoBar;
    using FluentQt::InfoBarPosition;
    const int duration = durationMs > 0 ? durationMs : 2000;
    if (type == NotifyType::Success) {
        InfoBar::success(title, content, Qt::Horizontal, true, duration, InfoBarPosition::TopRight, parent);
    } else if (type == NotifyType::Warning) {
        InfoBar::warning(title, content, Qt::Horizontal, true, duration, InfoBarPosition::TopRight, parent);
    } else if (type == NotifyType::Error) {
        InfoBar::error(title, content, Qt::Horizontal, true, duration, InfoBarPosition::TopRight, parent);
    } else {
        InfoBar::info(title, content, Qt::Horizontal, true, duration, InfoBarPosition::TopRight, parent);
    }
}

PreviewPage::PreviewPage(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("previewPage"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 8, 16, 16);
    layout->setSpacing(10);

    auto *bar = new QHBoxLayout;
    m_run = new FluentQt::PrimaryPushButton(this);
    m_run->setIcon(FluentQt::icon(FluentQt::FluentIcon::Play));
    m_run->setText(tr("运行预览"));
    fluentToolTip(m_run, tr("启动或停止当前工程的原生运行时预览"));
    m_export = new FluentQt::PushButton(this);
    m_export->setIcon(FluentQt::icon(FluentQt::FluentIcon::Application));
    m_export->setText(tr("导出应用"));
    fluentToolTip(m_export, tr("导出独立桌面应用程序或 .uidpk 加密签封只读运行包"));
    m_status = new FluentQt::CaptionLabel(tr("已停止"), this);
    m_dataMonitor = new FluentQt::PushButton(tr("工程数据监视"), this);
    m_dataMonitor->setObjectName(QStringLiteral("openProjectDataMonitor"));
    fluentToolTip(m_dataMonitor, tr("实时查看工程数据点的最新有效值、质量状态与来源"));
    m_dataMonitor->hide();
    m_recorderBtn = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::History), tr("数据记录"), this);
    m_recorderBtn->setObjectName(QStringLiteral("openDataRecorder"));
    fluentToolTip(m_recorderBtn, tr("配置 SQLite WAL 与分卷 CSV 后台记录并回看历史曲线"));
    m_recorderBtn->hide();
    m_faultRecorderBtn = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Ringer), tr("故障录波"), this);
    m_faultRecorderBtn->setObjectName(QStringLiteral("openFaultRecorder"));
    fluentToolTip(m_faultRecorderBtn, tr("开启故障前后窗环形缓存并在 0.0s 锚点进行 4D 多源同步回放"));
    m_faultRecorderBtn->hide();
    m_recipeBtn = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Document), tr("参数配方"), this);
    m_recipeBtn->setObjectName(QStringLiteral("openRecipeManager"));
    fluentToolTip(m_recipeBtn, tr("对比现场值与目标配方差异，支持失败即停与自动回读校验"));
    m_recipeBtn->hide();
    m_testSequencerBtn = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Completed), tr("自动测试"), this);
    m_testSequencerBtn->setObjectName(QStringLiteral("openTestSequencer"));
    fluentToolTip(m_testSequencerBtn, tr("运行自动工步测试序列并导出离线 HTML/CSV/JSON 质检报告"));
    m_testSequencerBtn->hide();
    m_commDiag = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::SpeedHigh), tr("通信诊断"), this);
    m_commDiag->setObjectName(QStringLiteral("openCommDiagnostics"));
    fluentToolTip(m_commDiag, tr("监控各连接与轮询块 RTT、超时率及界面主线程抖动"));
    m_auditBtn = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::QuickNote), tr("操作审计"), this);
    m_auditBtn->setObjectName(QStringLiteral("openAuditLog"));
    fluentToolTip(m_auditBtn, tr("查阅 Ed25519 哈希链签名的本地操作审计账本并离线验签"));
    m_roleBtn = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::People), tr("角色"), this);
    m_roleBtn->setObjectName(QStringLiteral("switchAccessRole"));
    fluentToolTip(m_roleBtn, tr("切换操作员、工程师或管理员角色以解锁受保护控制"));
    m_roleBtn->hide();
    m_simulatorBtn = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::DeveloperTools), tr("数据模拟"), this);
    m_simulatorBtn->setObjectName(QStringLiteral("openPointSimulator"));
    fluentToolTip(m_simulatorBtn, tr("无硬件注入波形与异常以验证界面和逻辑（默认隔离真实硬件写入）"));
    m_simulatorBtn->hide();
    bar->addWidget(m_run);
    bar->addWidget(m_export);
    bar->addWidget(m_dataMonitor);
    bar->addWidget(m_recorderBtn);
    bar->addWidget(m_faultRecorderBtn);
    bar->addWidget(m_recipeBtn);
    bar->addWidget(m_testSequencerBtn);
    bar->addWidget(m_commDiag);
    bar->addWidget(m_auditBtn);
    bar->addWidget(m_simulatorBtn);

    auto *scroll = new FluentQt::ScrollArea(this);
    scroll->setWidgetResizable(false);
    scroll->setAlignment(Qt::AlignCenter);
    scroll->setFrameShape(QFrame::NoFrame);
    m_surface = new RuntimeSurface;
    bar->addWidget(createPeriodicTasksButton(m_surface->context()->periodicSender(), this));
    bar->addWidget(m_roleBtn);
    bar->addSpacing(12);
    bar->addWidget(m_status);
    bar->addStretch();
    scroll->setWidget(m_surface);
    scroll->enableTransparentBackground();

    m_simBanner = new QFrame(this);
    m_simBanner->setObjectName(QStringLiteral("simulationIsolationBanner"));
    auto *bannerLayout = new QHBoxLayout(m_simBanner);
    bannerLayout->setContentsMargins(12, 6, 12, 6);
    bannerLayout->setSpacing(8);
    m_simBannerLabel = new FluentQt::BodyLabel(m_simBanner);
    m_simBannerLabel->setWordWrap(true);
    bannerLayout->addWidget(m_simBannerLabel, 1);
    m_simEnableIsolationBtn = new FluentQt::PushButton(tr("开启写入隔离"), m_simBanner);
    m_simEnableIsolationBtn->setObjectName(QStringLiteral("simBannerEnableIsolation"));
    m_simEnableIsolationBtn->hide();
    auto *openSimBtn = new FluentQt::PushButton(tr("打开模拟器"), m_simBanner);
    openSimBtn->setObjectName(QStringLiteral("simBannerOpenSimulator"));
    auto *stopSimBtn = new FluentQt::PushButton(tr("停止模拟"), m_simBanner);
    stopSimBtn->setObjectName(QStringLiteral("simBannerStopAll"));
    bannerLayout->addWidget(m_simEnableIsolationBtn);
    bannerLayout->addWidget(openSimBtn);
    bannerLayout->addWidget(stopSimBtn);
    m_simBanner->hide();

    layout->addLayout(bar);
    layout->addWidget(m_simBanner);
    layout->addWidget(scroll, 1);

    connect(m_run, &QPushButton::clicked, this, [this]() { m_running ? stop() : start(); });
    connect(m_export, &QPushButton::clicked, this, &PreviewPage::exportRequested);
    connect(m_dataMonitor, &QPushButton::clicked, this, [this] {
        openProjectDataMonitor(m_project.logic, m_surface->context()->projectData(), window());
    });
    connect(m_recorderBtn, &QPushButton::clicked, this, [this] {
        openDataRecorderDialog(m_project.logic, m_surface->context()->dataRecorder(), window());
    });
    connect(m_faultRecorderBtn, &QPushButton::clicked, this, [this] {
        openFaultRecorderDialog(m_project.logic, m_surface->context()->faultRecorder(), window());
    });
    connect(m_recipeBtn, &QPushButton::clicked, this, [this] {
        openRecipeManagerDialog(m_project.logic, m_surface->context()->recipeManager(), window());
    });
    connect(m_testSequencerBtn, &QPushButton::clicked, this, [this] {
        openTestSequencerDialog(m_project, m_surface->context(), window());
    });
    connect(m_commDiag, &QPushButton::clicked, this, [this] {
        openCommDiagnosticsDialog(m_surface->context()->commDiagnostics(), window());
    });
    connect(m_auditBtn, &QPushButton::clicked, this, [this] {
        openAuditLogDialog(m_surface->context()->auditStore(), window());
    });
    connect(m_roleBtn, &QPushButton::clicked, this, [this] {
        if (auto *ac = m_surface->context()->accessController())
            ac->showRoleSwitchDialog(window());
    });
    if (auto *ac = m_surface->context()->accessController()) {
        connect(ac, &AccessController::roleChanged, this, [this](AccessRole) { updateAccessRoleUi(); });
        connect(ac, &AccessController::policyChanged, this, &PreviewPage::updateAccessRoleUi);
    }
    connect(m_simulatorBtn, &QPushButton::clicked, this, [this] {
        openPointSimulatorDialog(m_project.logic, m_surface->context()->pointSimulator(), window());
    });
    connect(openSimBtn, &QPushButton::clicked, this, [this] {
        openPointSimulatorDialog(m_project.logic, m_surface->context()->pointSimulator(), window());
    });
    connect(m_simEnableIsolationBtn, &QPushButton::clicked, this, [this] {
        m_surface->context()->pointSimulator()->setWriteIsolationEnabled(true);
    });
    connect(stopSimBtn, &QPushButton::clicked, this, [this] {
        m_surface->context()->pointSimulator()->stopAll();
    });
    connect(m_surface->context()->pointSimulator(), &PointSimulator::stateChanged, this, &PreviewPage::updateSimulatorUi);
    connect(m_surface->context()->dataRecorder(), &DataRecorder::stateChanged, this, &PreviewPage::updateRecorderUi);
    connect(m_surface->context()->faultRecorder(), &FaultRecorder::stateChanged, this, &PreviewPage::updateFaultRecorderUi);
    connect(m_surface->context()->recipeManager(), &RecipeManager::executionStateChanged, this, &PreviewPage::updateRecipeUi);
    connect(m_surface->context()->testSequencer(), &TestSequencer::stateChanged, this,
            [this](TestSequencer::State, TestSequencer::Verdict) { updateTestSequencerUi(); });
    connect(m_surface, &RuntimeSurface::notificationRequested, this, &PreviewPage::showNotification);
    connect(m_surface->context(), &RuntimeContext::receivePointRequested, this, &PreviewPage::receivePointRequested);
    auto *hub = m_surface->context()->hub();
    connect(hub, &CommHub::wireReceived, this, [this](const QByteArray &, const DataSource &source) {
        if (!source.endpoint.isEmpty())
            emit endpointObserved(source.connectionId, source.endpoint);
    });
    connect(hub, &CommHub::messageReceived, this, [this, hub](const Message &message, const DataSource &source) {
        if (source.canText || source.slaveData || source.modbus || source.connectionId.isEmpty())
            return;
        if (const auto *link = hub->sourceLink(source); link && link->parserType() == u"line")
            emit textSampleObserved(source.connectionId, message);
    });
    connect(hub, &CommHub::linksChanged, this, [this, hub] {
        for (const auto *link : hub->connectedLinks())
            for (const auto &endpoint : link->sendEndpoints())
                if (!endpoint.isEmpty())
                    emit endpointObserved(link->connectionId(), endpoint);
    });
}

PreviewPage::~PreviewPage()
{
    if (m_surface) {
        m_surface->disconnect(this);
        if (auto *ctx = m_surface->context()) {
            ctx->disconnect(this);
            if (auto *hub = ctx->hub())
                hub->disconnect(this);
            if (auto *sim = ctx->pointSimulator())
                sim->disconnect(this);
            if (auto *rec = ctx->dataRecorder())
                rec->disconnect(this);
            if (auto *fault = ctx->faultRecorder())
                fault->disconnect(this);
            if (auto *recipe = ctx->recipeManager())
                recipe->disconnect(this);
            if (auto *seq = ctx->testSequencer())
                seq->disconnect(this);
            if (auto *ac = ctx->accessController())
                ac->disconnect(this);
        }
    }
}

void PreviewPage::setProject(const Project &project)
{
    m_project = project;
    if (!m_running) {
        m_surface->setFixedSize(project.canvasWidth, project.canvasHeight);
    }
}

void PreviewPage::invalidate()
{
    if (m_running) {
        stop();
        m_status->setText(tr("设计已修改，预览已停止"));
    }
}

void PreviewPage::start()
{
    emit previewStarting();
    const QString depDir = m_project.filePath.isEmpty() ? QString() : QFileInfo(m_project.filePath).absolutePath();
    m_surface->context()->setProperty("fhmiDeploymentKey", EndpointOverrides::deploymentKey(m_project, depDir));
    m_surface->build(m_project);
    m_running = true;
    m_run->setText(tr("停止预览"));
    m_run->setIcon(FluentQt::icon(FluentQt::FluentIcon::Pause));
    m_status->setText(tr("运行中 · 用链路卡片连接设备"));
    const bool hasPoints = !m_project.logic.value(QStringLiteral("points")).toArray().isEmpty();
    const bool hasVision = projectHasVisionWidgets(m_project.widgets);
    m_dataMonitor->setVisible(hasPoints);
    m_recorderBtn->setVisible(hasPoints);
    m_faultRecorderBtn->setVisible(hasPoints || hasVision);
    m_recipeBtn->setVisible(hasPoints);
    m_testSequencerBtn->setVisible(hasTestSequences(m_project.logic));
    m_simulatorBtn->setVisible(hasPoints);
    updateSimulatorUi();
    updateRecorderUi();
    updateFaultRecorderUi();
    updateRecipeUi();
    updateTestSequencerUi();
    updateAccessRoleUi();
}

void PreviewPage::stop()
{
    m_surface->clear();
    m_running = false;
    m_run->setText(tr("运行预览"));
    m_run->setIcon(FluentQt::icon(FluentQt::FluentIcon::Play));
    m_status->setText(tr("已停止"));
    m_dataMonitor->hide();
    m_recorderBtn->hide();
    m_faultRecorderBtn->hide();
    m_recipeBtn->hide();
    m_testSequencerBtn->hide();
    m_simulatorBtn->hide();
    m_roleBtn->hide();
    updateSimulatorUi();
    updateRecorderUi();
    updateFaultRecorderUi();
    updateRecipeUi();
    updateTestSequencerUi();
    updateAccessRoleUi();
}

void PreviewPage::updateSimulatorUi()
{
    auto *sim = m_surface ? m_surface->context()->pointSimulator() : nullptr;
    const int activeCount = (m_running && sim) ? sim->activeSimulationCount() : 0;
    m_simulatorBtn->setText(activeCount > 0 ? tr("数据模拟 (%1)").arg(activeCount) : tr("数据模拟"));
    const bool showBanner = m_running && activeCount > 0;
    m_simBanner->setVisible(showBanner);
    if (!showBanner)
        return;
    const bool isolated = sim->isWriteIsolationEnabled();
    m_simEnableIsolationBtn->setVisible(!isolated);
    m_simBannerLabel->setText(
        isolated ? tr("模拟模式运行中（%1 个点）· 真实设备写入已隔离").arg(activeCount)
                 : tr("模拟模式运行中（%1 个点）· 注意：真实设备写入未隔离").arg(activeCount));
    const QString lightStyle = isolated
        ? QStringLiteral("QFrame#simulationIsolationBanner { background-color: #FFF4CE; border: 1px solid #E0A000; border-radius: 6px; }")
        : QStringLiteral("QFrame#simulationIsolationBanner { background-color: #FDE7E9; border: 1px solid #D13438; border-radius: 6px; }");
    const QString darkStyle = isolated
        ? QStringLiteral("QFrame#simulationIsolationBanner { background-color: #433519; border: 1px solid #F7B500; border-radius: 6px; }")
        : QStringLiteral("QFrame#simulationIsolationBanner { background-color: #442726; border: 1px solid #FF6B6B; border-radius: 6px; }");
    FluentQt::FluentStyleSheet::setCustomStyleSheet(m_simBanner, lightStyle, darkStyle);
}

void PreviewPage::updateRecorderUi()
{
    auto *rec = m_surface ? m_surface->context()->dataRecorder() : nullptr;
    const bool recording = m_running && rec && rec->isRecording();
    m_recorderBtn->setText(recording ? tr("记录中") : tr("数据记录"));
}

void PreviewPage::updateFaultRecorderUi()
{
    auto *fault = m_surface ? m_surface->context()->faultRecorder() : nullptr;
    if (m_running && fault && fault->isCapturingPost())
        m_faultRecorderBtn->setText(tr("故障录波 (采集中)"));
    else if (m_running && fault && fault->isArmed())
        m_faultRecorderBtn->setText(tr("故障录波 (监测中)"));
    else
        m_faultRecorderBtn->setText(tr("故障录波"));
}

void PreviewPage::updateRecipeUi()
{
    auto *recipe = m_surface ? m_surface->context()->recipeManager() : nullptr;
    const bool applying = m_running && recipe && recipe->isApplying();
    m_recipeBtn->setText(applying ? tr("参数配方 (写入中)") : tr("参数配方"));
}

void PreviewPage::updateTestSequencerUi()
{
    auto *seq = m_surface ? m_surface->context()->testSequencer() : nullptr;
    const bool active = m_running && seq && seq->isRunning();
    m_testSequencerBtn->setText(active ? tr("自动测试 (执行中)") : tr("自动测试"));
}

void PreviewPage::updateAccessRoleUi()
{
    auto *ac = m_surface ? m_surface->context()->accessController() : nullptr;
    const bool enabled = m_running && ac && ac->isEnabled();
    m_roleBtn->setVisible(enabled);
    if (enabled) {
        m_roleBtn->setText(tr("角色：%1").arg(roleDisplayName(ac->currentRole())));
    }
}

void PreviewPage::showNotification(const QString &title, const QString &content, const QString &type, int durationMs)
{
    showInfoBar(window(), title, content, type, durationMs);
}

} // namespace fhmi
