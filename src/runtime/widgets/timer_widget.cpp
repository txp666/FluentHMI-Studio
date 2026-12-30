#include "runtime/widgets/timer_widget.h"

#include "core/project_logic.h"
#include "runtime/access_control.h"
#include "runtime/app_dialog.h"
#include "runtime/audit_store.h"
#include "runtime/automation_engine.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/display_widgets.h"

#include <FluentQtWidgets/Dialogs/Dialog.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/StyleSheet.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/InfoBadge.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>

#include <QtCore/QEvent>
#include <QtCore/QPointer>
#include <QtGui/QFontMetrics>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fhmi {

namespace {

constexpr int kMinDurationSec = 1;
constexpr int kMaxDurationSec = 35999999; // 9999:59:59

QFont makeTabularFont(const QFont &base, int pixelSize, bool bold)
{
    QFont font = base;
    font.setBold(bold);
    font.setStyleHint(QFont::Monospace);
    font.setFeature(QFont::Tag("tnum"), 1);
    font.setPixelSize(std::max(8, pixelSize));
    return font;
}

QColor blendColors(const QColor &base, const QColor &overlay, double amount)
{
    const double t = std::clamp(amount, 0.0, 1.0);
    return QColor(qRound(base.red() * (1.0 - t) + overlay.red() * t),
                  qRound(base.green() * (1.0 - t) + overlay.green() * t),
                  qRound(base.blue() * (1.0 - t) + overlay.blue() * t),
                  base.alpha());
}

void styleCompactToolButton(FluentQt::ToolButton *button)
{
    button->setStyleSheet(QStringLiteral(
        "QToolButton { padding: 0px; min-width: 0px; min-height: 0px; }"));
}

} // namespace

TimerWidget::TimerWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    m_title = new FluentQt::CaptionLabel(this);
    m_title->setObjectName(QStringLiteral("timerTitleLabel"));
    m_title->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_title->setTextColor(QColor(QStringLiteral("#606060")), QColor(QStringLiteral("#b3b3b3")));

    m_statusBadge = new FluentQt::InfoBadge(this);
    m_statusBadge->setObjectName(QStringLiteral("timerStatusBadge"));
    m_statusBadge->setMargin(3);
    m_statusBadge->setMinimumHeight(18);

    m_readout = new FluentQt::BodyLabel(this);
    m_readout->setObjectName(QStringLiteral("timerReadoutLabel"));
    m_readout->setAlignment(Qt::AlignCenter);
    m_readout->installEventFilter(this);

    m_targetCaption = new FluentQt::CaptionLabel(this);
    m_targetCaption->setObjectName(QStringLiteral("timerTargetCaption"));
    m_targetCaption->setAlignment(Qt::AlignCenter);
    m_targetCaption->setTextColor(QColor(QStringLiteral("#707070")), QColor(QStringLiteral("#9c9c9c")));

    m_primaryBtn = new FluentQt::PushButton(this);
    m_primaryBtn->setObjectName(QStringLiteral("timerPrimaryButton"));
    m_primaryBtn->setFocusPolicy(Qt::NoFocus);

    m_resetBtn = new FluentQt::PushButton(this);
    m_resetBtn->setObjectName(QStringLiteral("timerResetButton"));
    m_resetBtn->setText(tr("复位"));
    m_resetBtn->setIcon(FluentQt::icon(FluentQt::FluentIcon::Sync));
    m_resetBtn->setIconSize(QSize(13, 13));
    m_resetBtn->setFocusPolicy(Qt::NoFocus);

    m_compactPrimaryBtn = new FluentQt::ToolButton(this);
    m_compactPrimaryBtn->setObjectName(QStringLiteral("timerCompactPrimaryButton"));
    m_compactPrimaryBtn->setIconSize(QSize(12, 12));
    m_compactPrimaryBtn->setFocusPolicy(Qt::NoFocus);
    styleCompactToolButton(m_compactPrimaryBtn);

    m_compactResetBtn = new FluentQt::ToolButton(this);
    m_compactResetBtn->setObjectName(QStringLiteral("timerCompactResetButton"));
    m_compactResetBtn->setIcon(FluentQt::icon(FluentQt::FluentIcon::Sync));
    m_compactResetBtn->setIconSize(QSize(12, 12));
    m_compactResetBtn->setFocusPolicy(Qt::NoFocus);
    m_compactResetBtn->setToolTip(tr("复位"));
    styleCompactToolButton(m_compactResetBtn);

    const auto onPrimaryClicked = [this]() {
        if (!isLive())
            return;
        if (m_phase == Phase::Running) {
            pause(true);
        } else {
            start(true);
        }
    };
    const auto onResetClicked = [this]() {
        if (!isLive())
            return;
        reset(true);
    };

    connect(m_primaryBtn, &QAbstractButton::clicked, this, onPrimaryClicked);
    connect(m_compactPrimaryBtn, &QAbstractButton::clicked, this, onPrimaryClicked);
    connect(m_resetBtn, &QAbstractButton::clicked, this, onResetClicked);
    connect(m_compactResetBtn, &QAbstractButton::clicked, this, onResetClicked);

    const auto onThemeChanged = [this]() {
        updateVisuals();
        update();
    };
    connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this, onThemeChanged);
    connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::accentColorChanged, this, onThemeChanged);

    fluentToolTip(this);
}

QString TimerWidget::formatDurationSeconds(qint64 seconds, const QString &timeFormat, qint64 referenceDurationSec)
{
    const qint64 s = std::max<qint64>(0, seconds);
    const qint64 secs = s % 60;
    if (timeFormat == QStringLiteral("mm:ss")) {
        const qint64 totalMins = s / 60;
        return QStringLiteral("%1:%2")
            .arg(totalMins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'));
    }
    const bool useHours = (timeFormat != QStringLiteral("自动")) || // i18n: value
                          (std::max(s, std::max<qint64>(0, referenceDurationSec)) >= 3600);
    if (!useHours) {
        const qint64 mins = s / 60;
        return QStringLiteral("%1:%2")
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'));
    }
    const qint64 hours = s / 3600;
    const qint64 mins = (s / 60) % 60;
    return QStringLiteral("%1:%2:%3")
        .arg(hours, 2, 10, QLatin1Char('0'))
        .arg(mins, 2, 10, QLatin1Char('0'))
        .arg(secs, 2, 10, QLatin1Char('0'));
}

QString TimerWidget::widgetId() const { return property("fhmiWidgetId").toString().trimmed(); }

QString TimerWidget::displayTitle() const
{
    const QString t = text("title").trimmed();
    if (!t.isEmpty())
        return t;
    const QString id = widgetId();
    return id.isEmpty() ? tr("倒计时") : id;
}

QString TimerWidget::auditTarget() const
{
    const QString id = widgetId();
    return id.isEmpty() ? displayTitle() : id;
}

QString TimerWidget::actionSummary(const QString &actionLabel) const
{
    const QString title = displayTitle();
    return actionLabel.isEmpty() ? title : title + QStringLiteral(" · ") + actionLabel;
}

AccessRole TimerWidget::ownRequiredRole() const
{
    const QString roleId = text("requiredRole").trimmed();
    if (!roleId.isEmpty()) {
        if (const auto parsed = roleFromId(roleId))
            return *parsed;
    }
    return AccessRole::Operator;
}

qint64 TimerWidget::currentNowMs() const { return context() ? context()->now() : 0; }

int TimerWidget::configuredDurationSec() const
{
    return std::clamp(m_runtimeDurationOverrideSec.value_or(integer("durationSeconds")), kMinDurationSec,
                      kMaxDurationSec);
}

bool TimerWidget::isExternalRemaining() const { return text("timerMode") == TimerMode::ExternalRemaining; }

bool TimerWidget::isResetBlockingStart() const
{
    return !text("resetPoint").trimmed().isEmpty() && (!m_resetSampleValid || m_resetPointHigh);
}

std::optional<qint64> TimerWidget::readDurationPointMs() const
{
    const QString dp = text("durationPoint").trimmed();
    if (dp.isEmpty() || !context() || !context()->projectData())
        return std::nullopt;
    const auto sample = context()->projectData()->sample(dp);
    if (sample.quality != DataQuality::Current)
        return std::nullopt;
    const auto num = bindingFloat(sample.value);
    if (!num || !std::isfinite(*num) || *num < double(kMinDurationSec) || *num > double(kMaxDurationSec))
        return std::nullopt;
    return qint64(std::llround(*num * 1000.0));
}

qint64 TimerWidget::effectiveTargetDurationMs() const
{
    if (m_latchedDurationMs > 0)
        return m_latchedDurationMs;
    if (!isExternalRemaining() && !text("durationPoint").trimmed().isEmpty()) {
        if (const auto dpMs = readDurationPointMs())
            return *dpMs;
        return 0;
    }
    return qint64(configuredDurationSec()) * 1000;
}

qint64 TimerWidget::rawElapsedMs(qint64 nowMs) const
{
    if (m_phase == Phase::Running) {
        return m_accumulatedMs + std::max<qint64>(0, nowMs - m_startedAtMs);
    }
    return m_accumulatedMs;
}

qint64 TimerWidget::elapsedMs() const
{
    const QString mode = text("timerMode");
    if (mode == TimerMode::ExternalRemaining)
        return 0;
    if (m_phase == Phase::Idle)
        return 0;
    if (mode == TimerMode::Stopwatch)
        return rawElapsedMs(currentNowMs());
    if (m_phase == Phase::Expired)
        return m_latchedDurationMs;
    const qint64 raw = rawElapsedMs(currentNowMs());
    if (m_phase == Phase::Running && flag("autoRepeat") && m_latchedDurationMs > 0)
        return raw % m_latchedDurationMs;
    return m_latchedDurationMs > 0 ? std::min(raw, m_latchedDurationMs) : raw;
}

qint64 TimerWidget::remainingMs() const
{
    const QString mode = text("timerMode");
    if (mode == TimerMode::ExternalRemaining) {
        if (!m_externalValid)
            return 0;
        return std::max<qint64>(0, qint64(std::llround(m_externalRemainingSec * 1000.0)));
    }
    if (mode == TimerMode::Stopwatch)
        return 0;
    if (m_phase == Phase::Idle)
        return effectiveTargetDurationMs();
    if (m_phase == Phase::Expired)
        return 0;
    if (m_latchedDurationMs <= 0)
        return 0;
    return std::max<qint64>(0, m_latchedDurationMs - elapsedMs());
}

QString TimerWidget::formattedReadout() const
{
    const QString mode = text("timerMode");
    const QString fmt = text("timeFormat");

    if (mode == TimerMode::ExternalRemaining) {
        if (!isLive()) {
            const qint64 previewSec = std::max<qint64>(0, qint64(std::llround(real("remainingSeconds"))));
            return formatDurationSeconds(previewSec, fmt, previewSec);
        }
        if (!m_externalValid)
            return QStringLiteral("--:--:--");
        const qint64 remMs = remainingMs();
        const qint64 sec = remMs > 0 ? (remMs + 999) / 1000 : 0;
        const qint64 refSec = std::max<qint64>(sec, qint64(std::llround(std::max(0.0, m_externalReferenceSec))));
        return formatDurationSeconds(sec, fmt, refSec);
    }

    if (mode == TimerMode::Stopwatch) {
        const qint64 sec = isLive() ? (elapsedMs() / 1000) : 0;
        return formatDurationSeconds(sec, fmt, sec);
    }

    if (mode == TimerMode::CountUp) {
        const qint64 targetSec =
            (isLive() ? (m_latchedDurationMs > 0 ? m_latchedDurationMs : effectiveTargetDurationMs())
                      : qint64(configuredDurationSec()) * 1000) /
            1000;
        if (isLive() && m_phase == Phase::Idle && !text("durationPoint").trimmed().isEmpty() &&
            !readDurationPointMs().has_value()) {
            return QStringLiteral("--:--:--");
        }
        const qint64 sec = isLive() ? (elapsedMs() / 1000) : 0;
        return formatDurationSeconds(sec, fmt, targetSec);
    }

    // Countdown
    if (!isLive()) {
        const qint64 previewSec = configuredDurationSec();
        return formatDurationSeconds(previewSec, fmt, previewSec);
    }
    if (m_phase == Phase::Idle && !text("durationPoint").trimmed().isEmpty() && !readDurationPointMs().has_value())
        return QStringLiteral("--:--:--");
    const qint64 remMs = remainingMs();
    const qint64 sec = remMs > 0 ? (remMs + 999) / 1000 : 0;
    const qint64 refSec = (m_latchedDurationMs > 0 ? m_latchedDurationMs : effectiveTargetDurationMs()) / 1000;
    return formatDurationSeconds(sec, fmt, refSec);
}

bool TimerWidget::isWarningZone() const
{
    const QString mode = text("timerMode");
    if (mode != TimerMode::Countdown && mode != TimerMode::ExternalRemaining)
        return false;
    const int warnSec = integer("warningSeconds");
    if (warnSec <= 0)
        return false;
    if (mode == TimerMode::ExternalRemaining) {
        if (!isLive() || !m_externalValid || m_phase != Phase::Running)
            return false;
        const qint64 remMs = remainingMs();
        return remMs > 0 && ((remMs + 999) / 1000) <= warnSec;
    }
    if (m_phase != Phase::Running)
        return false;
    const qint64 remMs = remainingMs();
    return remMs > 0 && ((remMs + 999) / 1000) <= warnSec;
}

bool TimerWidget::canEditDurationInRuntime() const
{
    if (!isLive() || !context() || !context()->isActive() || context()->isSelfCheck())
        return false;
    if (!flag("editableInRuntime"))
        return false;
    if (!text("durationPoint").trimmed().isEmpty())
        return false;
    const QString mode = text("timerMode");
    if (mode != TimerMode::Countdown && mode != TimerMode::CountUp)
        return false;
    return m_phase == Phase::Idle || m_phase == Phase::Paused || m_phase == Phase::Expired;
}

double TimerWidget::progressRatio() const
{
    const QString mode = text("timerMode");
    if (mode == TimerMode::Stopwatch)
        return 0.0;
    if (mode == TimerMode::ExternalRemaining) {
        if (!isLive())
            return 0.65;
        if (!m_externalValid || m_externalReferenceSec <= 0.0)
            return 0.0;
        return std::clamp(m_externalRemainingSec / m_externalReferenceSec, 0.0, 1.0);
    }
    if (!isLive())
        return mode == TimerMode::Countdown ? 1.0 : 0.0;
    const qint64 target = m_latchedDurationMs > 0 ? m_latchedDurationMs : effectiveTargetDurationMs();
    if (target <= 0)
        return 0.0;
    if (mode == TimerMode::CountUp)
        return std::clamp(double(elapsedMs()) / double(target), 0.0, 1.0);
    // Countdown
    if (m_phase == Phase::Idle)
        return 1.0;
    return std::clamp(double(remainingMs()) / double(target), 0.0, 1.0);
}

QColor TimerWidget::semanticAccentColor() const
{
    const bool dark = isDarkTheme();
    switch (m_phase) {
    case Phase::Fault:
        return dark ? QColor(QStringLiteral("#f87171")) : QColor(QStringLiteral("#dc2626"));
    case Phase::Expired: {
        const bool warnRed = text("expiredSemantic") == QStringLiteral("警示(红)"); // i18n: value
        if (warnRed)
            return dark ? QColor(QStringLiteral("#f87171")) : QColor(QStringLiteral("#dc2626"));
        return dark ? QColor(QStringLiteral("#4ade80")) : QColor(QStringLiteral("#16a34a"));
    }
    case Phase::Inhibited:
        return dark ? QColor(QStringLiteral("#fbbf24")) : QColor(QStringLiteral("#d97706"));
    case Phase::Paused:
        return dark ? QColor(QStringLiteral("#fbbf24")) : QColor(QStringLiteral("#b45309"));
    case Phase::Running:
        if (isWarningZone())
            return dark ? QColor(QStringLiteral("#fbbf24")) : QColor(QStringLiteral("#d97706"));
        return accentColor();
    case Phase::Idle:
    default:
        return dark ? QColor(QStringLiteral("#a3a3a3")) : QColor(QStringLiteral("#64748b"));
    }
}

QString TimerWidget::phaseBadgeText() const
{
    switch (m_phase) {
    case Phase::Running:
        return isWarningZone() ? tr("即将到期") : tr("计时中");
    case Phase::Paused:
        return tr("已暂停");
    case Phase::Inhibited:
        return tr("受控等待");
    case Phase::Expired:
        return text("expiredSemantic") == QStringLiteral("警示(红)") ? tr("已到期") : tr("已完成"); // i18n: value
    case Phase::Fault:
        return tr("动作失败");
    case Phase::Idle:
    default:
        return tr("待命");
    }
}

void TimerWidget::setPhase(Phase phase)
{
    if (m_phase == phase)
        return;
    m_phase = phase;
    emit phaseChanged(m_phase);
}

void TimerWidget::setOnExpiredCallback(std::function<void()> callback) { m_onExpiredCallback = std::move(callback); }

bool TimerWidget::verifyManualAccessAndConfirm(const QString &actionKind, const QString &actionLabel,
                                               const QString &confirmQuestion)
{
    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    if (!ctx || !ctx->isActive() || ctx->isSelfCheck())
        return false;

    const quint64 beforeRunId = m_runId;
    const Phase beforePhase = m_phase;
    const AccessRole effectiveRole = ctx->effectiveTimerRequiredRole(widgetId(), ownRequiredRole());
    const QString summary = actionSummary(actionLabel);
    const QString target = auditTarget();

    if (ctx->accessController() && ctx->accessController()->isEnabled()) {
        ctx->accessController()->checkInactivityTimeout();
        if (!self || !ctx || self->context() != ctx || !ctx->isActive())
            return false;
        if (!ctx->authorizeWidgetAction(this, summary, this)) {
            if (ctx) {
                ctx->recordAuditEvent(actionKind, target, {}, {}, WriteOutcome::Denied,
                                      tr("权限不足：%1").arg(summary), QStringLiteral("UI"));
                ctx->notify(tr("权限不足"), tr("当前角色无权执行此操作"), NotifyType::Warning);
            }
            return false;
        }
        if (!self || !ctx || self->context() != ctx || !ctx->isActive())
            return false;
        if (!ctx->accessController()->isAuthorized(effectiveRole))
            return false;
        if (self->m_runId != beforeRunId || self->m_phase != beforePhase)
            return false;
    }

    if (flag("confirmControl")) {
        const quint64 confirmSessionGen = ctx->accessController() ? ctx->accessController()->sessionGeneration() : 0;
        const quint64 confirmRunId = self->m_runId;
        const Phase confirmPhase = self->m_phase;

        QWidget *host = visibleWindow(this);
        auto *box = new FluentQt::MessageBox(tr("确认操作"), confirmQuestion, host ? host : this);
        QPointer<FluentQt::MessageBox> boxGuard(box);
        box->yesButton()->setText(tr("确认"));
        box->cancelButton()->setText(tr("取消"));
        const bool accepted = box->exec() != 0;
        if (boxGuard)
            boxGuard->deleteLater();
        if (!boxGuard || !accepted || !self || !ctx || self->context() != ctx || !ctx->isActive())
            return false;
        if (ctx->accessController() && ctx->accessController()->isEnabled()) {
            ctx->accessController()->checkInactivityTimeout();
            if (ctx->accessController()->sessionGeneration() != confirmSessionGen)
                return false;
            if (!ctx->accessController()->isAuthorized(effectiveRole))
                return false;
        }
        if (self->m_runId != confirmRunId || self->m_phase != confirmPhase)
            return false;
    }

    return true;
}

bool TimerWidget::start(bool userInitiated)
{
    if (isExternalRemaining() || !isLive() || !context() || !context()->isActive() || context()->isSelfCheck())
        return false;
    if (userInitiated && !text("triggerPoint").trimmed().isEmpty())
        return false;
    if (isResetBlockingStart())
        return false;
    if (m_phase == Phase::Running || m_phase == Phase::Inhibited)
        return false;

    if (userInitiated) {
        const bool resuming = (m_phase == Phase::Paused);
        const QString actionKind = resuming ? QStringLiteral("timer.resume") : QStringLiteral("timer.start");
        const QString label = resuming ? tr("继续计时") : tr("开始计时");
        const QString question = resuming ? tr("确定继续运行定时器“%1”？").arg(displayTitle())
                                          : tr("确定启动定时器“%1”？").arg(displayTitle());
        if (!verifyManualAccessAndConfirm(actionKind, label, question))
            return false;
        if (isExternalRemaining() || isResetBlockingStart())
            return false;
        if (m_phase == Phase::Running || m_phase == Phase::Inhibited)
            return false;
    }
    return startInternal(currentNowMs(), userInitiated);
}

bool TimerWidget::startInternal(qint64 nowMs, bool userInitiated)
{
    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    if (isExternalRemaining() || !isLive() || !ctx || !ctx->isActive() || ctx->isSelfCheck())
        return false;
    if (isResetBlockingStart())
        return false;

    const QString actorSource = userInitiated ? QStringLiteral("UI") : QStringLiteral("Automation");
    const QString actorRole = userInitiated ? QString() : QStringLiteral("system");
    const QString target = auditTarget();

    if (m_phase == Phase::Paused) {
        const quint64 gen = m_runId;
        m_startedAtMs = nowMs;
        m_faultMessage.clear();
        setPhase(Phase::Running);
        if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
            return false;
        ctx->recordAuditEvent(QStringLiteral("timer.resume"), target, {}, self->formattedReadout(),
                              WriteOutcome::Acknowledged, tr("继续计时"), actorSource, actorRole);
        self->updateVisuals();
        return true;
    }

    const QString mode = text("timerMode");
    qint64 latchedMs = 0;
    if (mode == TimerMode::Countdown || mode == TimerMode::CountUp) {
        const QString dp = text("durationPoint").trimmed();
        if (!dp.isEmpty()) {
            const auto dpMs = readDurationPointMs();
            if (!dpMs) {
                if (!ctx->isSelfCheck()) {
                    ctx->notify(tr("无法启动定时器"),
                                tr("时长数据点 %1 当前无有效数值（需在 1 ~ 35999999 秒范围内）").arg(dp),
                                NotifyType::Warning, 3000);
                }
                return false;
            }
            latchedMs = *dpMs;
        } else {
            latchedMs = qint64(configuredDurationSec()) * 1000;
        }
    }

    ++m_runId;
    const quint64 gen = m_runId;
    m_latchedDurationMs = latchedMs;
    m_accumulatedMs = 0;
    m_startedAtMs = nowMs;
    m_lastFiredCycle = 0;
    m_faultMessage.clear();
    setPhase(Phase::Running);
    if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
        return false;

    const QString durText =
        latchedMs > 0 ? formatDurationSeconds(latchedMs / 1000, self->text("timeFormat"), latchedMs / 1000) : QString();
    ctx->recordAuditEvent(QStringLiteral("timer.start"), target, {}, durText, WriteOutcome::Acknowledged,
                          tr("开始计时"), actorSource, actorRole);
    self->updateVisuals();
    return true;
}

bool TimerWidget::pause(bool userInitiated)
{
    if (isExternalRemaining() || !isLive() || !context() || !context()->isActive() || context()->isSelfCheck())
        return false;
    if (m_phase != Phase::Running)
        return false;
    if (userInitiated && !text("triggerPoint").trimmed().isEmpty())
        return false;

    if (userInitiated) {
        if (!verifyManualAccessAndConfirm(QStringLiteral("timer.pause"), tr("暂停计时"),
                                          tr("确定暂停定时器“%1”？").arg(displayTitle()))) {
            return false;
        }
        if (m_phase != Phase::Running)
            return false;
    }
    return pauseInternal(currentNowMs(), userInitiated);
}

bool TimerWidget::pauseInternal(qint64 nowMs, bool userInitiated)
{
    if (m_phase != Phase::Running)
        return false;
    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    const quint64 gen = m_runId;
    const QString target = auditTarget();

    m_accumulatedMs += std::max<qint64>(0, nowMs - m_startedAtMs);
    if (flag("autoRepeat") && m_latchedDurationMs > 0) {
        m_accumulatedMs %= m_latchedDurationMs;
        m_lastFiredCycle = 0;
    }
    setPhase(Phase::Paused);
    if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
        return false;
    const QString actorSource = userInitiated ? QStringLiteral("UI") : QStringLiteral("Automation");
    const QString actorRole = userInitiated ? QString() : QStringLiteral("system");
    ctx->recordAuditEvent(QStringLiteral("timer.pause"), target, {}, self->formattedReadout(),
                          WriteOutcome::Acknowledged, tr("暂停计时"), actorSource, actorRole);
    self->updateVisuals();
    return true;
}

bool TimerWidget::reset(bool userInitiated)
{
    if (isExternalRemaining() || !isLive() || !context() || !context()->isActive() || context()->isSelfCheck())
        return false;
    if (userInitiated && !text("resetPoint").trimmed().isEmpty())
        return false;

    if (userInitiated) {
        if (!verifyManualAccessAndConfirm(QStringLiteral("timer.reset"), tr("复位定时器"),
                                          tr("确定复位定时器“%1”？").arg(displayTitle()))) {
            return false;
        }
    }
    return resetInternal(currentNowMs(), userInitiated);
}

bool TimerWidget::resetInternal(qint64 /*nowMs*/, bool userInitiated)
{
    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    const QString target = auditTarget();

    ++m_runId;
    const quint64 gen = m_runId;
    m_accumulatedMs = 0;
    m_startedAtMs = 0;
    m_latchedDurationMs = 0;
    m_lastFiredCycle = 0;
    m_faultMessage.clear();
    setPhase(Phase::Idle);
    if (!self || !ctx || self->m_runId != gen)
        return false;
    const QString actorSource = userInitiated ? QStringLiteral("UI") : QStringLiteral("Automation");
    const QString actorRole = userInitiated ? QString() : QStringLiteral("system");
    ctx->recordAuditEvent(QStringLiteral("timer.reset"), target, {}, self->formattedReadout(),
                          WriteOutcome::Acknowledged, tr("复位定时器"), actorSource, actorRole);
    self->updateVisuals();
    return true;
}

void TimerWidget::setRuntimeDurationSeconds(int seconds, bool userInitiated)
{
    const QString mode = text("timerMode");
    if (mode != TimerMode::Countdown && mode != TimerMode::CountUp)
        return;
    if (!text("durationPoint").trimmed().isEmpty())
        return;

    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    const int clamped = std::clamp(seconds, kMinDurationSec, kMaxDurationSec);
    const QString target = auditTarget();
    const QString summary = actionSummary(tr("修改定时时长"));
    if (userInitiated && ctx && ctx->accessController() && ctx->accessController()->isEnabled()) {
        if (!ctx->authorizeWidgetAction(this, summary, this)) {
            if (ctx) {
                ctx->recordAuditEvent(QStringLiteral("timer.duration_edit"), target, {},
                                      QString::number(clamped), WriteOutcome::Denied, tr("权限不足：%1").arg(summary),
                                      QStringLiteral("UI"));
                ctx->notify(tr("权限不足"), tr("当前角色无权执行此操作"), NotifyType::Warning);
            }
            return;
        }
        if (!self || !ctx || self->context() != ctx || !ctx->isActive())
            return;
    }

    const int oldSec = configuredDurationSec();
    m_runtimeDurationOverrideSec = clamped;

    if (m_phase == Phase::Paused) {
        m_latchedDurationMs = qint64(clamped) * 1000;
        if (flag("autoRepeat") && m_latchedDurationMs > 0) {
            m_accumulatedMs %= m_latchedDurationMs;
            m_lastFiredCycle = 0;
        } else if (m_accumulatedMs >= m_latchedDurationMs) {
            m_accumulatedMs = 0;
            m_lastFiredCycle = 0;
        }
    } else if (m_phase == Phase::Expired) {
        ++m_runId;
        const quint64 gen = m_runId;
        m_accumulatedMs = 0;
        m_latchedDurationMs = 0;
        m_lastFiredCycle = 0;
        setPhase(Phase::Idle);
        if (!self || !ctx || self->m_runId != gen)
            return;
    }

    if (userInitiated && ctx) {
        ctx->recordAuditEvent(QStringLiteral("timer.duration_edit"), target, QString::number(oldSec),
                              QString::number(clamped), WriteOutcome::Acknowledged,
                              tr("修改设定时长：%1 -> %2 秒").arg(oldSec).arg(clamped), QStringLiteral("UI"));
    }
    if (self)
        self->updateVisuals();
}

void TimerWidget::openDurationEditDialog()
{
    if (!canEditDurationInRuntime())
        return;

    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    const AccessRole effectiveRole = ctx->effectiveTimerRequiredRole(widgetId(), ownRequiredRole());
    const QString target = auditTarget();
    const QString summary = actionSummary(tr("修改定时时长"));
    if (ctx->accessController() && ctx->accessController()->isEnabled()) {
        ctx->accessController()->checkInactivityTimeout();
        if (!self || !ctx || self->context() != ctx || !ctx->isActive())
            return;
        if (!ctx->authorizeWidgetAction(this, summary, this)) {
            if (ctx) {
                ctx->recordAuditEvent(QStringLiteral("timer.duration_edit"), target, {}, {},
                                      WriteOutcome::Denied, tr("权限不足：%1").arg(summary), QStringLiteral("UI"));
                ctx->notify(tr("权限不足"), tr("当前角色无权执行此操作"), NotifyType::Warning);
            }
            return;
        }
        if (!self || !ctx || self->context() != ctx || !ctx->isActive() || !self->canEditDurationInRuntime())
            return;
    }

    const quint64 beforeSessionGen = ctx->accessController() ? ctx->accessController()->sessionGeneration() : 0;
    const quint64 beforeRunId = self->m_runId;
    const Phase beforePhase = self->m_phase;

    QWidget *host = visibleWindow(this);
    auto *dialog = new AppDialog(tr("修改定时时长"), host ? host : this);
    dialog->setObjectName(QStringLiteral("timerDurationEditDialog"));
    dialog->setPreferredSize(QSize(460, 320));

    auto *preview = new FluentQt::TitleLabel(dialog->widget());
    preview->setObjectName(QStringLiteral("timerEditPreviewLabel"));
    preview->setAlignment(Qt::AlignCenter);
    preview->setFont(makeTabularFont(preview->font(), 28, true));
    dialog->viewLayout()->addWidget(preview);

    auto *spinGrid = new QGridLayout();
    spinGrid->setHorizontalSpacing(12);
    spinGrid->setVerticalSpacing(6);

    auto *hoursLabel = new FluentQt::CaptionLabel(tr("时 (0–9999)"), dialog->widget());
    auto *minsLabel = new FluentQt::CaptionLabel(tr("分 (0–59)"), dialog->widget());
    auto *secsLabel = new FluentQt::CaptionLabel(tr("秒 (0–59)"), dialog->widget());

    auto *hoursSpin = new FluentQt::SpinBox(dialog->widget());
    hoursSpin->setObjectName(QStringLiteral("timerEditHoursSpin"));
    hoursSpin->setRange(0, 9999);
    auto *minsSpin = new FluentQt::SpinBox(dialog->widget());
    minsSpin->setObjectName(QStringLiteral("timerEditMinutesSpin"));
    minsSpin->setRange(0, 59);
    auto *secsSpin = new FluentQt::SpinBox(dialog->widget());
    secsSpin->setObjectName(QStringLiteral("timerEditSecondsSpin"));
    secsSpin->setRange(0, 59);

    const int initial = configuredDurationSec();
    hoursSpin->setValue(initial / 3600);
    minsSpin->setValue((initial / 60) % 60);
    secsSpin->setValue(initial % 60);

    spinGrid->addWidget(hoursLabel, 0, 0);
    spinGrid->addWidget(minsLabel, 0, 1);
    spinGrid->addWidget(secsLabel, 0, 2);
    spinGrid->addWidget(hoursSpin, 1, 0);
    spinGrid->addWidget(minsSpin, 1, 1);
    spinGrid->addWidget(secsSpin, 1, 2);
    dialog->viewLayout()->addLayout(spinGrid);

    auto *quickRow = new QHBoxLayout();
    quickRow->setSpacing(6);
    const auto computeTotal = [hoursSpin, minsSpin, secsSpin]() -> qint64 {
        return qint64(hoursSpin->value()) * 3600 + qint64(minsSpin->value()) * 60 + qint64(secsSpin->value());
    };
    const auto applyTotal = [hoursSpin, minsSpin, secsSpin](qint64 totalSec) {
        const qint64 clamped = std::clamp<qint64>(totalSec, kMinDurationSec, kMaxDurationSec);
        hoursSpin->setValue(int(clamped / 3600));
        minsSpin->setValue(int((clamped / 60) % 60));
        secsSpin->setValue(int(clamped % 60));
    };

    struct QuickPill
    {
        QString label;
        qint64 deltaOrReset;
        bool isReset;
    };
    const QList<QuickPill> pills = {
        {tr("+1分"), 60, false},
        {tr("+5分"), 300, false},
        {tr("+10分"), 600, false},
        {tr("+1小时"), 3600, false},
        {tr("重置1分"), 60, true},
    };
    for (const auto &pill : pills) {
        auto *btn = new FluentQt::PushButton(pill.label, dialog->widget());
        btn->setMinimumHeight(28);
        connect(btn, &QAbstractButton::clicked, dialog, [computeTotal, applyTotal, pill]() {
            applyTotal(pill.isReset ? pill.deltaOrReset : computeTotal() + pill.deltaOrReset);
        });
        quickRow->addWidget(btn);
    }
    dialog->viewLayout()->addLayout(quickRow);

    auto *hintLabel = new FluentQt::CaptionLabel(dialog->widget());
    hintLabel->setTextColor(QColor(QStringLiteral("#dc2626")), QColor(QStringLiteral("#f87171")));
    hintLabel->hide();
    dialog->viewLayout()->addWidget(hintLabel);

    const QString fmt = text("timeFormat");
    const auto refreshPreview = [preview, hintLabel, computeTotal, fmt]() {
        const qint64 total = computeTotal();
        preview->setText(formatDurationSeconds(total, fmt, total));
        if (total < kMinDurationSec) {
            hintLabel->setText(tr("设定时长至少为 1 秒"));
            hintLabel->show();
        } else {
            hintLabel->hide();
        }
    };
    connect(hoursSpin, &QSpinBox::valueChanged, dialog, refreshPreview);
    connect(minsSpin, &QSpinBox::valueChanged, dialog, refreshPreview);
    connect(secsSpin, &QSpinBox::valueChanged, dialog, refreshPreview);
    refreshPreview();

    dialog->setValidator([computeTotal, refreshPreview]() {
        refreshPreview();
        const qint64 total = computeTotal();
        return total >= kMinDurationSec && total <= kMaxDurationSec;
    });

    QPointer<AppDialog> dialogGuard(dialog);
    const int result = dialog->exec();
    if (!dialogGuard || !self || !ctx || self->context() != ctx || !ctx->isActive()) {
        if (dialogGuard)
            dialogGuard->deleteLater();
        return;
    }
    const qint64 chosenTotal = computeTotal();
    dialogGuard->deleteLater();

    if (result != QDialog::Accepted)
        return;
    if (!self->canEditDurationInRuntime() || self->m_runId != beforeRunId || self->m_phase != beforePhase)
        return;
    if (ctx->accessController() && ctx->accessController()->isEnabled()) {
        ctx->accessController()->checkInactivityTimeout();
        if (ctx->accessController()->sessionGeneration() != beforeSessionGen)
            return;
        if (!ctx->accessController()->isAuthorized(effectiveRole))
            return;
    }
    self->setRuntimeDurationSeconds(int(std::clamp<qint64>(chosenTotal, kMinDurationSec, kMaxDurationSec)), true);
}

void TimerWidget::onRuntimeArmed(qint64 nowMs)
{
    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    m_armed = true;
    ++m_runId;
    const quint64 gen = m_runId;
    m_accumulatedMs = 0;
    m_startedAtMs = 0;
    m_latchedDurationMs = 0;
    m_lastFiredCycle = 0;
    m_faultMessage.clear();
    m_externalValid = false;
    m_externalArmed = false;
    m_externalRemainingSec = 0.0;
    m_externalReferenceSec = 0.0;
    m_externalSourceKey.clear();
    m_externalSessionGen = 0;
    m_lastExternalSampleMs = 0;

    m_lastTriggerState.reset();
    m_lastResetState.reset();
    m_resetSampleValid = false;
    m_resetPointHigh = false;
    setPhase(Phase::Idle);
    if (!self || !ctx || self->m_runId != gen)
        return;

    const QString triggerPt = text("triggerPoint").trimmed();
    const QString resetPt = text("resetPoint").trimmed();
    if (isExternalRemaining()) {
        ctx->seedExternalTimerFromProjectData(this);
        if (self && ctx && self->m_runId == gen)
            self->updateVisuals();
        return;
    }
    if (auto *pd = ctx->projectData()) {
        if (!triggerPt.isEmpty()) {
            const auto sample = pd->sample(triggerPt);
            if (sample.quality == DataQuality::Current) {
                if (const auto b = bindingBoolean(sample.value))
                    m_lastTriggerState = *b;
            }
        }
        if (!resetPt.isEmpty()) {
            const auto sample = pd->sample(resetPt);
            if (sample.quality == DataQuality::Current) {
                if (const auto b = bindingBoolean(sample.value)) {
                    m_lastResetState = *b;
                    m_resetPointHigh = *b;
                    m_resetSampleValid = true;
                }
            }
        }
    }

    const bool resetSafe = resetPt.isEmpty() || (m_resetSampleValid && !m_resetPointHigh);
    if (triggerPt.isEmpty() && flag("autoStart") && resetSafe) {
        startInternal(nowMs, false);
    } else {
        updateVisuals();
    }
}

void TimerWidget::onRuntimeDisarmed()
{
    m_armed = false;
    ++m_runId;
    m_accumulatedMs = 0;
    m_startedAtMs = 0;
    m_latchedDurationMs = 0;
    m_lastFiredCycle = 0;
    m_faultMessage.clear();
    m_lastTriggerState.reset();
    m_lastResetState.reset();
    m_resetSampleValid = false;
    m_resetPointHigh = false;
    m_externalValid = false;
    m_externalArmed = false;
    m_externalRemainingSec = 0.0;
    m_externalReferenceSec = 0.0;
    m_externalSourceKey.clear();
    m_externalSessionGen = 0;
    m_lastExternalSampleMs = 0;
    setPhase(Phase::Idle);
    updateVisuals();
}

void TimerWidget::onSchedulerTick(qint64 nowMs)
{
    if (!m_armed || !context() || !context()->isActive() || context()->isSelfCheck())
        return;

    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    const quint64 gen = m_runId;
    const QString mode = text("timerMode");
    if (mode == TimerMode::ExternalRemaining) {
        if (m_externalValid && (nowMs - m_lastExternalSampleMs > integer("sourceTimeoutMs"))) {
            m_externalValid = false;
            m_externalArmed = false;
            if (m_phase == Phase::Running) {
                setPhase(Phase::Idle);
                if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
                    return;
            }
            self->updateVisuals();
        }
        return;
    }

    if (m_phase != Phase::Running)
        return;

    if (mode == TimerMode::Stopwatch) {
        updateVisuals();
        return;
    }

    const qint64 periodMs = m_latchedDurationMs;
    if (periodMs <= 0)
        return;

    const qint64 raw = m_accumulatedMs + std::max<qint64>(0, nowMs - m_startedAtMs);
    if (flag("autoRepeat")) {
        const qint64 cycle = raw / periodMs;
        if (cycle > m_lastFiredCycle) {
            const qint64 prevCycle = m_lastFiredCycle;
            const qint64 skipped = cycle - prevCycle - 1;
            m_lastFiredCycle = cycle;
            if (skipped > 0 && ctx) {
                ctx->recordAuditEvent(QStringLiteral("timer.cyclesSkipped"), auditTarget(),
                                      QString::number(prevCycle), QString::number(cycle),
                                      WriteOutcome::Acknowledged,
                                      tr("跳过 %1 个过期周期（单次防风暴触发）").arg(skipped),
                                      QStringLiteral("Automation"), QStringLiteral("system"));
            }
            handleExpired();
            return;
        }
        updateVisuals();
        return;
    }

    if (raw >= periodMs) {
        m_accumulatedMs = periodMs;
        setPhase(Phase::Expired);
        if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
            return;
        self->handleExpired();
        return;
    }
    updateVisuals();
}

void TimerWidget::onExternalSample(const QVariant &rawValue, DataQuality quality, const QString &sourceKey,
                                   quint64 sessionGen, qint64 nowMs)
{
    if (!isExternalRemaining())
        return;
    if (!m_armed || !context() || !context()->isActive() || context()->isSelfCheck())
        return;

    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    const quint64 gen = m_runId;

    if (quality != DataQuality::Current) {
        m_externalValid = false;
        m_externalArmed = false;
        if (m_phase == Phase::Running) {
            setPhase(Phase::Idle);
            if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
                return;
        }
        self->updateVisuals();
        return;
    }

    const auto num = bindingFloat(rawValue);
    if (!num || !std::isfinite(*num) || *num < 0.0) {
        m_externalValid = false;
        m_externalArmed = false;
        if (m_phase == Phase::Running) {
            setPhase(Phase::Idle);
            if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
                return;
        }
        self->updateVisuals();
        return;
    }

    const double v = *num;
    const bool sameSourceAndSession = (!m_externalSourceKey.isEmpty() && m_externalSourceKey == sourceKey &&
                                       m_externalSessionGen == sessionGen);
    const bool withinTimeout = m_externalValid && (nowMs - m_lastExternalSampleMs <= integer("sourceTimeoutMs"));
    const bool shouldFire = (v == 0.0 && m_externalArmed && sameSourceAndSession && withinTimeout);

    if (!sameSourceAndSession) {
        m_externalArmed = false;
        m_externalReferenceSec = 0.0;
    }

    m_externalSourceKey = sourceKey;
    m_externalSessionGen = sessionGen;
    m_lastExternalSampleMs = nowMs;
    m_externalValid = true;
    m_externalRemainingSec = v;
    if (v > m_externalReferenceSec)
        m_externalReferenceSec = v;

    if (v > 0.0) {
        m_externalArmed = true;
        m_faultMessage.clear();
        setPhase(Phase::Running);
        if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
            return;
        self->updateVisuals();
        return;
    }

    // v == 0.0
    m_externalArmed = false;
    if (shouldFire) {
        ++m_runId;
        const quint64 fireGen = m_runId;
        setPhase(Phase::Expired);
        if (!self || !ctx || !ctx->isActive() || self->m_runId != fireGen)
            return;
        self->handleExpired();
        return;
    }
    if (m_phase == Phase::Running) {
        setPhase(Phase::Idle);
        if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
            return;
    }
    self->updateVisuals();
}

void TimerWidget::applyBoundValue(const QVariant &value, const BindingEntry &binding)
{
    if (!isExternalRemaining())
        return;
    const DataQuality q = (bindingStatus() == BindingStatus::Live && value.isValid() && !value.isNull())
                              ? DataQuality::Current
                              : DataQuality::Invalid;
    const QString key = QStringLiteral("direct:%1:%2").arg(binding.parseMode, binding.key);
    onExternalSample(value, q, key, 0, currentNowMs());
}

void TimerWidget::handleControlPointsChanged(const Message &changed)
{
    if (!m_armed || !context() || !context()->isActive() || context()->isSelfCheck() || isExternalRemaining())
        return;
    auto *pd = context()->projectData();
    if (!pd)
        return;

    const QString durationPt = text("durationPoint").trimmed();
    if (!durationPt.isEmpty() && changed.contains(durationPt) && m_phase == Phase::Idle) {
        updateVisuals();
    }

    const QString triggerPt = text("triggerPoint").trimmed();
    const QString resetPt = text("resetPoint").trimmed();
    if (triggerPt.isEmpty() && resetPt.isEmpty())
        return;

    const bool triggerTouched = !triggerPt.isEmpty() && changed.contains(triggerPt);
    const bool resetTouched = !resetPt.isEmpty() && changed.contains(resetPt);
    if (!triggerTouched && !resetTouched)
        return;

    bool doReset = false;
    bool doPause = false;
    bool doStart = false;
    bool controlFault = false;

    const auto isControlFaultQuality = [](DataQuality q) {
        return q != DataQuality::Current && q != DataQuality::Waiting;
    };

    if (resetTouched) {
        const auto s = pd->sample(resetPt);
        if (s.quality == DataQuality::Current) {
            if (const auto b = bindingBoolean(s.value)) {
                const bool risingOrFirstHigh = *b && (!m_lastResetState.has_value() || !*m_lastResetState);
                if (risingOrFirstHigh && m_phase != Phase::Inhibited && m_phase != Phase::Idle)
                    doReset = true;
                m_lastResetState = *b;
                m_resetPointHigh = *b;
                m_resetSampleValid = true;
            } else {
                m_lastResetState.reset();
                m_resetSampleValid = false;
                controlFault = true;
            }
        } else if (isControlFaultQuality(s.quality)) {
            m_lastResetState.reset();
            m_resetSampleValid = false;
            controlFault = true;
        }
    }

    if (triggerTouched) {
        const auto s = pd->sample(triggerPt);
        if (s.quality == DataQuality::Current) {
            if (const auto b = bindingBoolean(s.value)) {
                if (m_phase != Phase::Inhibited && m_lastTriggerState.has_value()) {
                    if (!*m_lastTriggerState && *b)
                        doStart = true;
                    else if (*m_lastTriggerState && !*b)
                        doPause = true;
                }
                m_lastTriggerState = *b;
            } else {
                m_lastTriggerState.reset();
                controlFault = true;
            }
        } else if (isControlFaultQuality(s.quality)) {
            m_lastTriggerState.reset();
            controlFault = true;
        }
    }

    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    const quint64 gen = m_runId;

    // Check if we can leave Inhibited (all configured control points are Current again -> re-establish baseline).
    if (m_phase == Phase::Inhibited && !controlFault) {
        bool allValid = true;
        if (!triggerPt.isEmpty()) {
            const auto s = pd->sample(triggerPt);
            const auto b = (s.quality == DataQuality::Current) ? bindingBoolean(s.value) : std::nullopt;
            if (!b) {
                allValid = false;
            } else {
                m_lastTriggerState = *b;
            }
        }
        if (!resetPt.isEmpty()) {
            const auto s = pd->sample(resetPt);
            const auto b = (s.quality == DataQuality::Current) ? bindingBoolean(s.value) : std::nullopt;
            if (!b) {
                allValid = false;
            } else {
                m_lastResetState = *b;
                m_resetPointHigh = *b;
                m_resetSampleValid = true;
            }
        }
        if (allValid) {
            if (m_resetPointHigh && (m_latchedDurationMs > 0 || m_accumulatedMs > 0)) {
                resetInternal(currentNowMs(), false);
            } else {
                setPhase((m_latchedDurationMs > 0 || m_accumulatedMs > 0) ? Phase::Paused : Phase::Idle);
                if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
                    return;
                self->updateVisuals();
            }
        }
        return;
    }

    const qint64 nowMs = currentNowMs();
    // Priority: reset > inhibit > pause > start
    if (doReset) {
        resetInternal(nowMs, false);
        return;
    }
    if (controlFault) {
        if (m_phase == Phase::Running) {
            m_accumulatedMs += std::max<qint64>(0, nowMs - m_startedAtMs);
            if (flag("autoRepeat") && m_latchedDurationMs > 0) {
                m_accumulatedMs %= m_latchedDurationMs;
                m_lastFiredCycle = 0;
            }
            setPhase(Phase::Inhibited);
            if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
                return;
            self->updateVisuals();
        } else if (m_phase == Phase::Paused || m_phase == Phase::Idle) {
            setPhase(Phase::Inhibited);
            if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
                return;
            self->updateVisuals();
        }
        return;
    }
    if (doPause) {
        if (m_phase == Phase::Running)
            pauseInternal(nowMs, false);
        return;
    }
    if (doStart) {
        if (!isResetBlockingStart() &&
            (m_phase == Phase::Idle || m_phase == Phase::Paused || m_phase == Phase::Expired ||
             m_phase == Phase::Fault)) {
            startInternal(nowMs, false);
        }
        return;
    }
    updateVisuals();
}

void TimerWidget::handleExpired()
{
    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    const quint64 gen = m_runId;
    const QString id = widgetId();

    updateVisuals();

    emit expired();
    if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
        return;

    if (m_onExpiredCallback) {
        auto cb = m_onExpiredCallback;
        cb();
        if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
            return;
        if (self->m_phase == Phase::Paused || self->m_phase == Phase::Idle || self->m_phase == Phase::Inhibited)
            return;
    }

    QString firstError;
    bool actionsOk = true;
    if (ctx->automation()) {
        actionsOk = ctx->automation()->fireTimerExpired(id, &firstError);
        if (!self || !ctx || !ctx->isActive() || self->m_runId != gen)
            return;
    }

    if (!actionsOk) {
        m_faultMessage = firstError.isEmpty() ? tr("到期联动动作执行失败") : firstError;
        ++m_runId;
        setPhase(Phase::Fault);
        if (!self || !ctx || !ctx->isActive())
            return;
        self->updateVisuals();
        emit faultOccurred(m_faultMessage);
        if (!self || !ctx || !ctx->isActive())
            return;
        if (!ctx->isSelfCheck()) {
            ctx->notify(tr("定时器到期动作失败"), m_faultMessage, NotifyType::Error, 5000);
        }
        return;
    }

    if (flag("notify") && !ctx->isSelfCheck()) {
        const QString title = text("notifyTitle").trimmed().isEmpty() ? tr("到期通知") : text("notifyTitle");
        const QString content = text("notifyContent").trimmed().isEmpty() ? tr("计时已到期") : text("notifyContent");
        ctx->notify(title, content, text("notifyType"), integer("notifyDuration"));
    }
}

void TimerWidget::recordAsyncActionFault(const QString &error)
{
    QPointer<TimerWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    if (!ctx || !ctx->isActive() || ctx->isSelfCheck())
        return;
    const QString msg = error.isEmpty() ? tr("到期联动异步写入失败") : error;
    if (m_phase == Phase::Fault && m_faultMessage == msg)
        return;
    const QString target = auditTarget();
    m_faultMessage = msg;
    ++m_runId;
    setPhase(Phase::Fault);
    if (!self || !ctx || !ctx->isActive())
        return;
    self->updateVisuals();
    ctx->recordAuditEvent(QStringLiteral("timer.fault"), target, {}, {}, WriteOutcome::Failed, msg,
                          QStringLiteral("Automation"), QStringLiteral("system"));
    emit faultOccurred(msg);
    if (!self || !ctx || !ctx->isActive())
        return;
    ctx->notify(tr("定时器到期动作失败"), msg, NotifyType::Error, 5000);
}

void TimerWidget::apply()
{
    if (!isLive()) {
        m_runtimeDurationOverrideSec.reset();
        m_phase = Phase::Idle;
        m_faultMessage.clear();
    }
    updateVisuals();
}

void TimerWidget::onAttached()
{
    if (auto *ctx = context()) {
        ctx->registerTimerWidget(this);
        if (auto *pd = ctx->projectData()) {
            live(connect(pd, &ProjectData::valuesChanged, this, &TimerWidget::handleControlPointsChanged));
        }
    }
    updateVisuals();
}

void TimerWidget::onDetached()
{
    onRuntimeDisarmed();
    if (auto *ctx = context()) {
        ctx->unregisterTimerWidget(this);
    }
    m_runtimeDurationOverrideSec.reset();
}

void TimerWidget::bindingStatusChanged(BindingStatus status)
{
    if (isExternalRemaining() && (status == BindingStatus::Stale || status == BindingStatus::Waiting)) {
        m_externalValid = false;
        m_externalArmed = false;
        if (m_phase == Phase::Running)
            setPhase(Phase::Idle);
    }
    updateVisuals();
}

void TimerWidget::resizeEvent(QResizeEvent *event)
{
    HmiWidget::resizeEvent(event);
    updateResponsiveLayout();
}

bool TimerWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_readout && event && event->type() == QEvent::MouseButtonRelease) {
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() == Qt::LeftButton && canEditDurationInRuntime()) {
            openDurationEditDialog();
            return true;
        }
    }
    return HmiWidget::eventFilter(watched, event);
}

void TimerWidget::updateBadgeStyle(const QColor &color)
{
    const bool dark = isDarkTheme();
    const QColor lightBg = blendColors(QColor(Qt::white), color, 0.14);
    const QColor darkBg = blendColors(QColor(43, 43, 43), color, 0.24);
    m_statusBadge->setCustomBackgroundColor(lightBg, darkBg);
    const QString foreground = QStringLiteral("QLabel[fqw=\"InfoBadge\"] { color: %1; font-size: 11px; }");
    const QColor darkText = dark ? color.lighter(115) : color;
    FluentQt::FluentStyleSheet::setCustomStyleSheet(m_statusBadge, foreground.arg(color.name()),
                                                    foreground.arg(darkText.name()));
}

void TimerWidget::updateVisuals()
{
    const QColor semantic = semanticAccentColor();
    const QString mode = text("timerMode");
    const QString readout = formattedReadout();

    m_title->setText(text("title"));
    m_statusBadge->setText(phaseBadgeText());
    updateBadgeStyle(semantic);

    m_readout->setText(readout);
    const QColor readoutColor = (m_phase == Phase::Idle && !isLive())
                                    ? accentColor()
                                    : (m_phase == Phase::Idle
                                           ? (isDarkTheme() ? QColor(QStringLiteral("#e5e7eb"))
                                                            : QColor(QStringLiteral("#1f2937")))
                                           : semantic);
    m_readout->setTextColor(readoutColor, readoutColor);

    const bool editable = canEditDurationInRuntime();
    m_readout->setCursor(editable ? Qt::PointingHandCursor : Qt::ArrowCursor);
    m_readout->setToolTip(editable ? tr("点击修改定时时长") : QString());

    // Target caption / fault info
    QString captionText;
    if (m_phase == Phase::Fault && !m_faultMessage.isEmpty()) {
        captionText = m_faultMessage;
        m_targetCaption->setTextColor(QColor(QStringLiteral("#dc2626")), QColor(QStringLiteral("#f87171")));
    } else {
        m_targetCaption->setTextColor(QColor(QStringLiteral("#707070")), QColor(QStringLiteral("#9c9c9c")));
        if (mode == TimerMode::Countdown || mode == TimerMode::CountUp) {
            const qint64 targetMs = isLive() ? (m_latchedDurationMs > 0 ? m_latchedDurationMs : effectiveTargetDurationMs())
                                             : qint64(configuredDurationSec()) * 1000;
            if (targetMs > 0) {
                const qint64 targetSec = targetMs / 1000;
                captionText = QStringLiteral("/ ") + formatDurationSeconds(targetSec, text("timeFormat"), targetSec);
            }
        } else if (mode == TimerMode::ExternalRemaining && m_externalReferenceSec > 0.0) {
            const qint64 refSec = qint64(std::llround(m_externalReferenceSec));
            captionText = QStringLiteral("/ ") + formatDurationSeconds(refSec, text("timeFormat"), refSec);
        }
    }
    m_targetCaption->setText(captionText);

    // Primary / Reset buttons
    const bool running = (m_phase == Phase::Running);
    const bool paused = (m_phase == Phase::Paused);
    const QString primaryText = running ? tr("暂停") : (paused ? tr("继续") : tr("开始"));
    const QIcon primaryIcon = FluentQt::icon(running ? FluentQt::FluentIcon::Pause : FluentQt::FluentIcon::Play);
    m_primaryBtn->setText(primaryText);
    m_primaryBtn->setIcon(primaryIcon);
    m_primaryBtn->setIconSize(QSize(13, 13));
    m_compactPrimaryBtn->setIcon(primaryIcon);
    m_compactPrimaryBtn->setToolTip(primaryText);

    const bool hasTriggerPt = !text("triggerPoint").trimmed().isEmpty();
    const bool hasResetPt = !text("resetPoint").trimmed().isEmpty();
    const bool primaryEnabled =
        !isLive() || (!hasTriggerPt && m_phase != Phase::Inhibited && (running || !isResetBlockingStart()));
    const bool resetEnabled = !isLive() || !hasResetPt;

    m_primaryBtn->setEnabled(primaryEnabled);
    m_compactPrimaryBtn->setEnabled(primaryEnabled);
    m_resetBtn->setEnabled(resetEnabled);
    m_compactResetBtn->setEnabled(resetEnabled);

    // Rich tooltip for Compact & Micro tiers (and fault visibility)
    QStringList tipParts;
    tipParts << displayTitle() << phaseBadgeText() << readout;
    if (!captionText.isEmpty())
        tipParts << captionText;
    if (editable)
        tipParts << tr("点击时间可修改时长");
    setToolTip(tipParts.join(QStringLiteral(" · ")));

    updateResponsiveLayout();
    update();
}

void TimerWidget::fitReadoutFont(const QRect &availRect)
{
    constexpr int minSize = 9;
    const int maxSize = std::clamp(integer("fontSize"), 12, 72);
    const int availW = std::max(1, availRect.width() - 4);
    const int availH = std::max(1, availRect.height() - 2);
    const QString text = m_readout->text();

    QFont font = makeTabularFont(m_readout->font(), maxSize, true);
    int px = maxSize;
    while (px > minSize) {
        font.setPixelSize(px);
        const QFontMetrics fm(font, m_readout);
        if (fm.horizontalAdvance(text) <= availW && fm.height() <= availH)
            break;
        --px;
    }
    font.setPixelSize(std::max(minSize, px));
    if (m_readout->font() != font)
        m_readout->setFont(font);
}

void TimerWidget::updateResponsiveLayout()
{
    const int w = width();
    const int h = height();
    if (w <= 0 || h <= 0)
        return;

    const QString mode = text("timerMode");
    const bool controlsAllowed = flag("showControls") && mode != TimerMode::ExternalRemaining;
    const bool progressAllowed = flag("showProgress") && mode != TimerMode::Stopwatch;

    m_progressRect = QRect();

    // Tier 1: Standard (H >= 114 && W >= 185)
    if (h >= 114 && w >= 185) {
        const int padX = 12;
        const int padY = 8;
        const int innerW = std::max(1, w - 2 * padX);

        m_compactPrimaryBtn->hide();
        m_compactResetBtn->hide();

        // Header row
        m_statusBadge->show();
        m_statusBadge->adjustSize();
        const int badgeW = std::min(m_statusBadge->width(), innerW / 2);
        const int badgeH = std::min(20, std::max(18, m_statusBadge->height()));
        const int headerH = 22;
        m_statusBadge->setGeometry(w - padX - badgeW, padY + (headerH - badgeH) / 2, badgeW, badgeH);

        const int titleW = std::max(0, innerW - badgeW - 6);
        const bool showTitle = titleW >= 24;
        m_title->setVisible(showTitle);
        if (showTitle) {
            const QString elidedTitle = m_title->fontMetrics().elidedText(text("title"), Qt::ElideRight, titleW);
            m_title->setText(elidedTitle);
            m_title->setGeometry(padX, padY, titleW, headerH);
        }

        int bottomY = h - padY;
        if (controlsAllowed) {
            const int btnH = 28;
            const int gap = 6;
            const int btnW = std::max(1, (innerW - gap) / 2);
            const int btnY = bottomY - btnH;
            m_primaryBtn->setGeometry(padX, btnY, btnW, btnH);
            m_resetBtn->setGeometry(padX + btnW + gap, btnY, innerW - btnW - gap, btnH);
            m_primaryBtn->show();
            m_resetBtn->show();
            bottomY = btnY - 6;
        } else {
            m_primaryBtn->hide();
            m_resetBtn->hide();
        }

        if (progressAllowed) {
            const int barH = 4;
            m_progressRect = QRect(padX, bottomY - barH, innerW, barH);
            bottomY = m_progressRect.top() - 4;
        }

        const int contentTop = padY + headerH + 2;
        int contentBottom = bottomY;
        const bool hasCaption = !m_targetCaption->text().trimmed().isEmpty();
        if (hasCaption && (contentBottom - contentTop) >= 46) {
            const int capH = 15;
            const QString elidedCap =
                m_targetCaption->fontMetrics().elidedText(m_targetCaption->text(), Qt::ElideRight, innerW);
            m_targetCaption->setText(elidedCap);
            m_targetCaption->setGeometry(padX, contentBottom - capH, innerW, capH);
            m_targetCaption->show();
            contentBottom -= (capH + 2);
        } else {
            m_targetCaption->hide();
        }

        const QRect readoutRect(padX, contentTop, innerW, std::max(16, contentBottom - contentTop));
        m_readout->setAlignment(Qt::AlignCenter);
        m_readout->setGeometry(readoutRect);
        fitReadoutFont(readoutRect);
        m_readout->show();
        return;
    }

    // Tier 2: Compact (H >= 78 && (H < 114 || W < 185))
    if (h >= 78) {
        const int padX = 8;
        const int padY = 5;
        const int innerW = std::max(1, w - 2 * padX);

        m_primaryBtn->hide();
        m_resetBtn->hide();
        m_targetCaption->hide();

        const int headerH = 18;
        const bool showBadge = (w >= 150);
        int badgeW = 0;
        if (showBadge) {
            m_statusBadge->show();
            m_statusBadge->adjustSize();
            badgeW = std::min(m_statusBadge->width(), innerW / 2);
            const int badgeH = std::min(18, std::max(16, m_statusBadge->height()));
            m_statusBadge->setGeometry(w - padX - badgeW, padY + (headerH - badgeH) / 2, badgeW, badgeH);
        } else {
            m_statusBadge->hide();
        }

        const int titleW = std::max(0, innerW - (showBadge ? badgeW + 4 : 0));
        const bool showTitle = titleW >= 24;
        m_title->setVisible(showTitle);
        if (showTitle) {
            const QString elidedTitle = m_title->fontMetrics().elidedText(text("title"), Qt::ElideRight, titleW);
            m_title->setText(elidedTitle);
            m_title->setGeometry(padX, padY, titleW, headerH);
        }

        int bottomY = h - padY;
        if (progressAllowed) {
            const int barH = 3;
            m_progressRect = QRect(padX, bottomY - barH, innerW, barH);
            bottomY = m_progressRect.top() - 4;
        }

        const int midTop = padY + headerH + 2;
        const int midH = std::max(18, bottomY - midTop);
        int rightReserved = 0;
        if (controlsAllowed) {
            const int side = 26;
            const int gap = 4;
            const int btnY = midTop + std::max(0, (midH - side) / 2);
            if (w >= 148) {
                m_compactResetBtn->setGeometry(w - padX - side, btnY, side, side);
                m_compactPrimaryBtn->setGeometry(w - padX - side * 2 - gap, btnY, side, side);
                m_compactPrimaryBtn->show();
                m_compactResetBtn->show();
                rightReserved = side * 2 + gap + 6;
            } else {
                m_compactResetBtn->hide();
                m_compactPrimaryBtn->setGeometry(w - padX - side, btnY, side, side);
                m_compactPrimaryBtn->show();
                rightReserved = side + 6;
            }
        } else {
            m_compactPrimaryBtn->hide();
            m_compactResetBtn->hide();
        }

        const QRect readoutRect(padX, midTop, std::max(20, innerW - rightReserved), midH);
        m_readout->setAlignment(controlsAllowed ? (Qt::AlignLeft | Qt::AlignVCenter) : Qt::AlignCenter);
        m_readout->setGeometry(readoutRect);
        fitReadoutFont(readoutRect);
        m_readout->show();
        return;
    }

    // Tier 3: Micro (H < 78)
    const int padX = 6;
    const int padY = 4;
    const int innerW = std::max(1, w - 2 * padX);

    m_title->hide();
    m_statusBadge->hide();
    m_targetCaption->hide();
    m_primaryBtn->hide();
    m_resetBtn->hide();
    m_compactResetBtn->hide();

    int bottomY = h - padY;
    if (progressAllowed) {
        const int barH = 2;
        m_progressRect = QRect(padX, h - 3, innerW, barH);
        bottomY = m_progressRect.top() - 2;
    }

    const int midH = std::max(16, bottomY - padY);
    int rightReserved = 0;
    if (controlsAllowed && w >= 110) {
        const int side = std::min(24, midH);
        const int btnY = padY + std::max(0, (midH - side) / 2);
        m_compactPrimaryBtn->setGeometry(w - padX - side, btnY, side, side);
        m_compactPrimaryBtn->show();
        rightReserved = side + 4;
    } else {
        m_compactPrimaryBtn->hide();
    }

    const QRect readoutRect(padX, padY, std::max(20, innerW - rightReserved), midH);
    m_readout->setAlignment(rightReserved > 0 ? (Qt::AlignLeft | Qt::AlignVCenter) : Qt::AlignCenter);
    m_readout->setGeometry(readoutRect);
    fitReadoutFont(readoutRect);
    m_readout->show();
}

void TimerWidget::paintEvent(QPaintEvent *)
{
    const QString style = text("cardStyle");
    const bool dark = isDarkTheme();
    const QColor semantic = semanticAccentColor();

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    if (style != QStringLiteral("透明")) { // i18n: value
        QColor borderColor = dark ? QColor(255, 255, 255, 22) : QColor(0, 0, 0, 20);
        if (m_phase == Phase::Running) {
            borderColor = QColor(semantic.red(), semantic.green(), semantic.blue(), dark ? 120 : 100);
        } else if (m_phase == Phase::Expired) {
            borderColor = QColor(semantic.red(), semantic.green(), semantic.blue(), dark ? 145 : 130);
        } else if (m_phase == Phase::Fault) {
            borderColor = QColor(semantic.red(), semantic.green(), semantic.blue(), dark ? 190 : 180);
        } else if (m_phase == Phase::Paused || m_phase == Phase::Inhibited) {
            borderColor = QColor(semantic.red(), semantic.green(), semantic.blue(), dark ? 115 : 95);
        }

        painter.setPen(QPen(borderColor, 1.0));
        if (style == QStringLiteral("描边")) { // i18n: value
            painter.setBrush(Qt::NoBrush);
        } else {
            painter.setBrush(dark ? QColor(255, 255, 255, 13) : QColor(255, 255, 255, 200));
        }
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);
    }

    if (m_progressRect.isValid() && m_progressRect.width() > 2 && m_progressRect.height() > 0) {
        const qreal radius = m_progressRect.height() / 2.0;
        painter.setPen(Qt::NoPen);
        painter.setBrush(dark ? QColor(255, 255, 255, 26) : QColor(0, 0, 0, 18));
        painter.drawRoundedRect(QRectF(m_progressRect), radius, radius);

        const double ratio = progressRatio();
        if (ratio > 0.0) {
            const qreal fillW = std::max(qreal(m_progressRect.height()), m_progressRect.width() * ratio);
            QRectF fillRect(m_progressRect.left(), m_progressRect.top(), std::min<qreal>(fillW, m_progressRect.width()),
                            m_progressRect.height());
            painter.setBrush(semantic);
            painter.drawRoundedRect(fillRect, radius, radius);
        }
    }
}

} // namespace fhmi
