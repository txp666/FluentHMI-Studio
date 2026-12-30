#include "player/player_window.h"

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
#include "runtime/periodic_task_view.h"
#include "runtime/point_simulator.h"
#include "runtime/project_data_view.h"
#include "runtime/recipe_manager.h"
#include "runtime/recipe_manager_view.h"
#include "runtime/runtime_context.h"
#include "runtime/runtime_surface.h"
#include "runtime/test_sequencer.h"
#include "runtime/test_sequencer_view.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/Dialogs/Dialog.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/InfoBar.h>
#include <FluentQtWidgets/Window/FluentTitleBar.h>

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QSettings>
#include <QtGui/QCloseEvent>
#include <QtGui/QGuiApplication>
#include <QtGui/QPainter>
#include <QtGui/QScreen>
#include <QtGui/QTransform>
#include <QtWidgets/QApplication>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QGraphicsView>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>

namespace fhmi {

namespace {

// The canvas is scaled, but its menus, dialogs and help bubbles stay ordinary windows.
// Set the flag when a child gets its parent, before Qt embeds it in the scene.
class CanvasPopupFilter : public QObject
{
  public:
    explicit CanvasPopupFilter(QWidget *canvas) : QObject(canvas), m_canvas(canvas) { qApp->installEventFilter(this); }

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::ParentChange || event->type() == QEvent::Polish) {
            auto *widget = qobject_cast<QWidget *>(watched);
            if (widget && widget != m_canvas && widget->isWindow() &&
                !widget->windowFlags().testFlag(Qt::BypassGraphicsProxyWidget)) {
                // QWidget::isAncestorOf stops at window boundaries, which popups introduce.
                for (QWidget *owner = widget->parentWidget(); owner; owner = owner->parentWidget()) {
                    if (owner == m_canvas) {
                        widget->setWindowFlag(Qt::BypassGraphicsProxyWidget);
                        break;
                    }
                }
            }
        }
        return false;
    }

  private:
    QWidget *m_canvas;
};

// Keep the design coordinates intact; the view scales painting and input together.
class CanvasView : public QGraphicsView
{
  public:
    CanvasView(QWidget *canvas, QWidget *parent) : QGraphicsView(parent), m_canvas(canvas)
    {
        setObjectName(QStringLiteral("canvasView"));
        auto *scene = new QGraphicsScene(this);
        setScene(scene);
        new CanvasPopupFilter(canvas);
        scene->addWidget(canvas);
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setAlignment(Qt::AlignCenter);
        setViewportUpdateMode(QGraphicsView::SmartViewportUpdate);
        setOptimizationFlag(QGraphicsView::DontSavePainterState);
        setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
        setStyleSheet(QStringLiteral("QGraphicsView { background: transparent; border: none; }"));
    }

  protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QGraphicsView::resizeEvent(event);
        if (viewport()->width() <= 0 || viewport()->height() <= 0) {
            return;
        }
        const QRectF canvasRect(m_canvas->rect());
        setSceneRect(canvasRect);
        const qreal factor =
            std::min(viewport()->width() / canvasRect.width(), viewport()->height() / canvasRect.height());
        setTransform(QTransform::fromScale(factor, factor));
        centerOn(canvasRect.center());
    }

  private:
    QWidget *m_canvas;
};

QJsonObject readJsonObjectFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    return doc.isObject() ? doc.object() : QJsonObject{};
}

bool writeJsonObjectAtomic(const QString &path, const QJsonObject &obj)
{
    const QString dirPath = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(dirPath)) {
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

bool projectHasVisionWidgets(const QJsonArray &widgets)
{
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        return widget.value(QStringLiteral("type")).toString() != QLatin1String("VisionView");
    });
}

} // namespace

PlayerWindow::PlayerWindow(const Project &project, QWidget *parent, bool startRuntime, bool kioskMode,
                           bool forceWriteIsolation, RuntimeContext::RuntimeMode runtimeMode)
    : FluentQt::FluentWidget(parent)
{
    const bool selfCheck = runtimeMode == RuntimeContext::RuntimeMode::SelfCheck;
    const RuntimePolicy policy = RuntimePolicy::fromJson(project.runtimePolicy);
    m_kioskMode = !selfCheck && (kioskMode || policy.kiosk.fullscreen);
    // FluentWidget enables Windows 11 Mica by default; follow the studio setting (default off)
    // so DWM transparent compositing does not stall QGraphicsView + dialog repaints.
    setMicaEffectEnabled(FluentQt::FluentConfig::instance()->isMicaEnabled());
#ifdef FHMI_CAN_DIAGNOSTICS
    setWindowTitle(project.appName + QStringLiteral(" [CAN diagnostics]"));
#else
    setWindowTitle(project.appName);
#endif
    const QIcon icon = iconFromFile(project.iconPath());
    setWindowIcon(icon.isNull() ? QIcon(QStringLiteral(":/fluenthmi/logo.png")) : icon);
    titleBar()->raise();

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, titleBar()->height(), 0, 0);
    m_surface = new RuntimeSurface;
    layout->addWidget(new CanvasView(m_surface, this), 1);

    // Place runtime utility buttons in the title bar beside window controls so they never steal space
    // from the scaled canvas or trigger a canvas rescale when periodic tasks start/stop.
    if (auto *barLayout = qobject_cast<QHBoxLayout *>(titleBar()->layout())) {
        auto *tools = new QWidget(titleBar());
        auto *toolsLayout = new QHBoxLayout(tools);
        toolsLayout->setContentsMargins(0, 0, 6, 0);
        toolsLayout->setSpacing(4);
        const bool hasPoints = !project.logic.value(QStringLiteral("points")).toArray().isEmpty();
        const bool hasVision = projectHasVisionWidgets(project.widgets);
        const QJsonObject logic = project.logic;
        if (hasPoints) {
            auto *monitor = new FluentQt::TransparentPushButton(FluentQt::icon(FluentQt::FluentIcon::View),
                                                                tr("工程数据监视"), tools);
            monitor->setObjectName(QStringLiteral("playerDataMonitorButton"));
            monitor->setFixedHeight(26);
            fluentToolTip(monitor, tr("实时查看工程数据点的最新有效值、质量状态与来源"));
            connect(monitor, &QPushButton::clicked, this, [this, logic]() {
                openProjectDataMonitor(logic, m_surface->context()->projectData(), this);
            });
            toolsLayout->addWidget(monitor);

            auto *recorderBtn = new FluentQt::TransparentPushButton(FluentQt::icon(FluentQt::FluentIcon::History),
                                                                    tr("数据记录"), tools);
            recorderBtn->setObjectName(QStringLiteral("playerDataRecorderButton"));
            recorderBtn->setFixedHeight(26);
            fluentToolTip(recorderBtn, tr("配置 SQLite WAL 与分卷 CSV 后台记录并回看历史曲线"));
            auto *recorder = m_surface->context()->dataRecorder();
            connect(recorderBtn, &QPushButton::clicked, this, [this, logic, recorder]() {
                openDataRecorderDialog(logic, recorder, this);
            });
            connect(recorder, &DataRecorder::stateChanged, recorderBtn, [recorder, recorderBtn]() {
                recorderBtn->setText(recorder->isRecording() ? PlayerWindow::tr("记录中")
                                                             : PlayerWindow::tr("数据记录"));
            });
            toolsLayout->addWidget(recorderBtn);
        }
        if (hasPoints || hasVision) {
            auto *faultBtn = new FluentQt::TransparentPushButton(FluentQt::icon(FluentQt::FluentIcon::Ringer),
                                                                 tr("故障录波"), tools);
            faultBtn->setObjectName(QStringLiteral("playerFaultRecorderButton"));
            faultBtn->setFixedHeight(26);
            fluentToolTip(faultBtn, tr("开启故障前后窗环形缓存并在 0.0s 锚点进行 4D 多源同步回放"));
            auto *fault = m_surface->context()->faultRecorder();
            connect(faultBtn, &QPushButton::clicked, this, [this, logic, fault]() {
                openFaultRecorderDialog(logic, fault, this);
            });
            connect(fault, &FaultRecorder::stateChanged, faultBtn, [fault, faultBtn]() {
                if (fault->isCapturingPost())
                    faultBtn->setText(PlayerWindow::tr("故障录波 (采集中)"));
                else if (fault->isArmed())
                    faultBtn->setText(PlayerWindow::tr("故障录波 (监测中)"));
                else
                    faultBtn->setText(PlayerWindow::tr("故障录波"));
            });
            toolsLayout->addWidget(faultBtn);
        }
        if (hasPoints) {
            auto *recipeBtn = new FluentQt::TransparentPushButton(FluentQt::icon(FluentQt::FluentIcon::Document),
                                                                  tr("参数配方"), tools);
            recipeBtn->setObjectName(QStringLiteral("playerRecipeManagerButton"));
            recipeBtn->setFixedHeight(26);
            fluentToolTip(recipeBtn, tr("对比现场值与目标配方差异，支持失败即停与自动回读校验"));
            auto *recipe = m_surface->context()->recipeManager();
            connect(recipeBtn, &QPushButton::clicked, this, [this, logic, recipe]() {
                openRecipeManagerDialog(logic, recipe, this);
            });
            connect(recipe, &RecipeManager::executionStateChanged, recipeBtn, [recipe, recipeBtn]() {
                recipeBtn->setText(recipe->isApplying() ? PlayerWindow::tr("参数配方 (写入中)")
                                                        : PlayerWindow::tr("参数配方"));
            });
            toolsLayout->addWidget(recipeBtn);
        }
        if (hasTestSequences(project.logic)) {
            auto *testSeqBtn = new FluentQt::TransparentPushButton(FluentQt::icon(FluentQt::FluentIcon::Completed),
                                                                   tr("自动测试"), tools);
            testSeqBtn->setObjectName(QStringLiteral("playerTestSequencerButton"));
            testSeqBtn->setFixedHeight(26);
            fluentToolTip(testSeqBtn, tr("运行自动工步测试序列并导出离线 HTML/CSV/JSON 质检报告"));
            auto *sequencer = m_surface->context()->testSequencer();
            connect(testSeqBtn, &QPushButton::clicked, this, [this, project]() {
                openTestSequencerDialog(project, m_surface->context(), this);
            });
            connect(sequencer, &TestSequencer::stateChanged, testSeqBtn,
                    [sequencer, testSeqBtn](TestSequencer::State, TestSequencer::Verdict) {
                        testSeqBtn->setText(sequencer->isRunning() ? PlayerWindow::tr("自动测试 (执行中)")
                                                                   : PlayerWindow::tr("自动测试"));
                    });
            toolsLayout->addWidget(testSeqBtn);
        }
        auto *commDiag = new FluentQt::TransparentPushButton(FluentQt::icon(FluentQt::FluentIcon::SpeedHigh),
                                                             tr("通信诊断"), tools);
        commDiag->setObjectName(QStringLiteral("playerCommDiagnosticsButton"));
        commDiag->setFixedHeight(26);
        fluentToolTip(commDiag, tr("监控各连接与轮询块 RTT、超时率及界面主线程抖动"));
        connect(commDiag, &QPushButton::clicked, this, [this]() {
            openCommDiagnosticsDialog(m_surface->context()->commDiagnostics(), this);
        });
        toolsLayout->addWidget(commDiag);

        auto *auditBtn = new FluentQt::TransparentPushButton(FluentQt::icon(FluentQt::FluentIcon::QuickNote),
                                                             tr("操作审计"), tools);
        auditBtn->setObjectName(QStringLiteral("playerAuditLogButton"));
        auditBtn->setFixedHeight(26);
        fluentToolTip(auditBtn, tr("查阅 Ed25519 哈希链签名的本地操作审计账本并离线验签"));
        connect(auditBtn, &QPushButton::clicked, this, [this]() {
            openAuditLogDialog(m_surface->context()->auditStore(), this);
        });
        toolsLayout->addWidget(auditBtn);

        QPushButton *periodic = createPeriodicTasksButton(m_surface->context()->periodicSender(), tools);
        periodic->setFixedHeight(26);
        toolsLayout->addWidget(periodic);

        auto *roleBtn = new FluentQt::TransparentPushButton(FluentQt::icon(FluentQt::FluentIcon::People),
                                                            tr("角色"), tools);
        roleBtn->setObjectName(QStringLiteral("playerAccessRoleButton"));
        roleBtn->setFixedHeight(26);
        fluentToolTip(roleBtn, tr("切换操作员、工程师或管理员角色以解锁受保护控制"));
        roleBtn->hide();
        connect(roleBtn, &QPushButton::clicked, this, [this]() {
            if (auto *ac = m_surface->context()->accessController()) {
                ac->showRoleSwitchDialog(this);
            }
        });
        toolsLayout->addWidget(roleBtn);
        m_roleButton = roleBtn;

        const int insertAt = std::max(0, barLayout->count() - 1);
        barLayout->insertWidget(insertAt, tools, 0, Qt::AlignVCenter);
    }

    if (auto *ac = m_surface->context()->accessController()) {
        connect(ac, &AccessController::roleChanged, this, [this](AccessRole) { updateAccessRoleUi(); });
        connect(ac, &AccessController::policyChanged, this, &PlayerWindow::updateAccessRoleUi);
    }

    connect(m_surface, &RuntimeSurface::notificationRequested, this,
            [this](const QString &title, const QString &content, const QString &type, int duration) {
                using FluentQt::InfoBar;
                using FluentQt::InfoBarPosition;
                const auto show = type == NotifyType::Success   ? &InfoBar::success
                                  : type == NotifyType::Warning ? &InfoBar::warning
                                  : type == NotifyType::Error   ? &InfoBar::error
                                                                : &InfoBar::info;
                show(title, content, Qt::Horizontal, true, duration > 0 ? duration : 2000, InfoBarPosition::TopRight,
                     this);
            });

    const QString deploymentDir =
        (!selfCheck && !project.filePath.isEmpty()) ? QFileInfo(project.filePath).absolutePath() : QString();
    const QString deploymentKey = selfCheck ? QString() : EndpointOverrides::deploymentKey(project, deploymentDir);
    m_surface->context()->setRuntimeMode(runtimeMode);
    m_surface->context()->setDeploymentDir(deploymentDir);
    m_surface->context()->setProperty("fhmiDeploymentKey", deploymentKey);
    if (forceWriteIsolation || selfCheck) {
        m_surface->context()->pointSimulator()->setTransientWriteIsolationOverride(true);
    }

    m_surface->build(project, startRuntime);

    if (startRuntime && !selfCheck) {
        hydrateDeploymentSeeds(project, deploymentDir, deploymentKey);
        if (policy.deployment.autoStartDataRecorder) {
            auto *recorder = m_surface->context()->dataRecorder();
            if (recorder && !recorder->allPointNames().isEmpty()) {
                QString err;
                recorder->start(&err);
            }
        }
        auto *faultRecorder = m_surface->context()->faultRecorder();
        if (faultRecorder && (policy.deployment.autoArmFaultRecorder || faultRecorder->config().autoArmOnStart)) {
            QString err;
            faultRecorder->setArmed(true, &err);
        }
    }
    updateAccessRoleUi();

    QSize size(project.canvasWidth + 24, project.canvasHeight + titleBar()->height() + 24);
    if (QScreen *screen = QGuiApplication::primaryScreen()) {
        size = size.boundedTo(screen->availableGeometry().size() * 0.95);
    }
    resize(size);
}

PlayerWindow::~PlayerWindow()
{
    if (m_surface) {
        m_surface->disconnect(this);
        if (auto *ctx = m_surface->context()) {
            ctx->disconnect(this);
            if (auto *ac = ctx->accessController()) {
                ac->disconnect(this);
            }
        }
    }
}

void PlayerWindow::hydrateDeploymentSeeds(const Project &project, const QString &deploymentDir,
                                          const QString &deploymentKey)
{
    if (deploymentDir.isEmpty()) {
        return;
    }
    const QDir defaultsDir(QDir(deploymentDir).filePath(QStringLiteral("defaults")));
    if (!defaultsDir.exists()) {
        return;
    }

    const QString markerPath =
        QDir(EndpointOverrides::deploymentDataDir(deploymentKey)).filePath(QStringLiteral("seed_state.json"));
    QJsonObject state = readJsonObjectFile(markerPath);
    bool stateChanged = false;

    // 1. First-run recipes seed
    const QString seedRecipesPath = defaultsDir.filePath(QStringLiteral("recipes.json"));
    if (QFileInfo(seedRecipesPath).isFile()) {
        if (auto *recipes = m_surface->context()->recipeManager()) {
            const QString localStore = recipes->storageFilePath();
            const bool alreadySeeded =
                !localStore.isEmpty() && state.value(QStringLiteral("recipes")).toString() == localStore;
            if (!alreadySeeded) {
                bool seededOk = !localStore.isEmpty() && QFileInfo::exists(localStore);
                if (!seededOk) {
                    QString err;
                    seededOk = recipes->importRecipesFromFile(seedRecipesPath, &err);
                }
                if (seededOk && !localStore.isEmpty()) {
                    state.insert(QStringLiteral("recipes"), localStore);
                    stateChanged = true;
                }
            }
        }
    }

    // Compute exact QSettings digest used by DataRecorder / FaultRecorder so we never overwrite saved field edits.
    const QString simKey = EndpointOverrides::storageIdentityKey(project, deploymentDir);
    const QString digestStr =
        simKey.isEmpty()
            ? QString()
            : QString::fromLatin1(QCryptographicHash::hash(simKey.toUtf8(), QCryptographicHash::Sha256).toHex());
    QSettings settings;

    // 2. First-run DataRecorder config seed
    const QString seedRecorderPath = defaultsDir.filePath(QStringLiteral("recorder.json"));
    if (QFileInfo(seedRecorderPath).isFile()) {
        if (auto *recorder = m_surface->context()->dataRecorder()) {
            const bool alreadySeeded =
                !digestStr.isEmpty() && state.value(QStringLiteral("recorder")).toString() == digestStr;
            if (!alreadySeeded) {
                const bool hasExisting =
                    !digestStr.isEmpty() &&
                    !settings.value(QStringLiteral("dataRecorder/") + digestStr).toString().isEmpty();
                bool seededOk = hasExisting;
                if (!hasExisting) {
                    QJsonObject obj = readJsonObjectFile(seedRecorderPath);
                    if (!obj.isEmpty()) {
                        obj.insert(QStringLiteral("outputDir"), QString());
                        recorder->setConfig(DataRecorder::Config::fromJson(obj));
                        seededOk = true;
                    }
                }
                if (seededOk && !digestStr.isEmpty()) {
                    state.insert(QStringLiteral("recorder"), digestStr);
                    stateChanged = true;
                }
            }
        }
    }

    // 3. First-run FaultRecorder config seed
    const QString seedFaultPath = defaultsDir.filePath(QStringLiteral("fault-recorder.json"));
    if (QFileInfo(seedFaultPath).isFile()) {
        if (auto *faultRecorder = m_surface->context()->faultRecorder()) {
            const bool alreadySeeded =
                !digestStr.isEmpty() && state.value(QStringLiteral("faultRecorder")).toString() == digestStr;
            if (!alreadySeeded) {
                const bool hasExisting =
                    !digestStr.isEmpty() &&
                    !settings.value(QStringLiteral("faultRecorder/") + digestStr).toString().isEmpty();
                bool seededOk = hasExisting;
                if (!hasExisting) {
                    QJsonObject obj = readJsonObjectFile(seedFaultPath);
                    if (!obj.isEmpty()) {
                        obj.insert(QStringLiteral("outputDir"), QString());
                        faultRecorder->setConfig(FaultRecorder::Config::fromJson(obj));
                        seededOk = true;
                    }
                }
                if (seededOk && !digestStr.isEmpty()) {
                    state.insert(QStringLiteral("faultRecorder"), digestStr);
                    stateChanged = true;
                }
            }
        }
    }

    if (stateChanged) {
        writeJsonObjectAtomic(markerPath, state);
    }
}

void PlayerWindow::updateAccessRoleUi()
{
    if (!m_roleButton) {
        return;
    }
    auto *ac = m_surface ? m_surface->context()->accessController() : nullptr;
    const bool enabled = ac && ac->isEnabled();
    m_roleButton->setVisible(enabled);
    if (enabled) {
        m_roleButton->setText(tr("角色：%1").arg(roleDisplayName(ac->currentRole())));
    }
}

void PlayerWindow::resizeEvent(QResizeEvent *event)
{
    FluentQt::FluentWidget::resizeEvent(event);
    // FluentWidget::resizeEvent raises titleBar(); keep any active overlay dialog above it.
    for (auto *overlay : findChildren<FluentQt::MaskDialogBase *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (overlay->isVisible()) {
            overlay->raise();
        }
    }
}

void PlayerWindow::closeEvent(QCloseEvent *event)
{
    if (auto *ctx = m_surface ? m_surface->context() : nullptr) {
        const auto &policy = ctx->runtimePolicy();
        auto *ac = ctx->accessController();
        if (!ctx->isSelfCheck() && policy.kiosk.requirePinToExit && ac && ac->isEnabled()) {
            if (!ac->verifyPinForRole(AccessRole::Engineer, tr("退出运行器"), this)) {
                event->ignore();
                return;
            }
        }
    }
    FluentQt::FluentWidget::closeEvent(event);
}

} // namespace fhmi
