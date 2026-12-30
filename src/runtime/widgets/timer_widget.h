#pragma once

#include "runtime/hmi_widget.h"
#include "runtime/project_data.h"

#include <functional>
#include <optional>

namespace FluentQt {
class BodyLabel;
class CaptionLabel;
class InfoBadge;
class PushButton;
class ToolButton;
} // namespace FluentQt

namespace fhmi {

class TimerWidget : public HmiWidget
{
    Q_OBJECT

  public:
    enum class Phase
    {
        Idle,
        Running,
        Paused,
        Expired,
        Inhibited,
        Fault,
    };
    Q_ENUM(Phase)

    TimerWidget(const WidgetMeta &meta, QWidget *parent = nullptr);

    static QString formatDurationSeconds(qint64 seconds, const QString &timeFormat, qint64 referenceDurationSec = 0);

    Phase phase() const { return m_phase; }
    bool isRunning() const { return m_phase == Phase::Running; }
    quint64 runId() const { return m_runId; }
    QString formattedReadout() const;
    QString faultMessage() const { return m_faultMessage; }

    qint64 elapsedMs() const;
    qint64 remainingMs() const;
    qint64 latchedDurationMs() const { return m_latchedDurationMs; }

    bool start(bool userInitiated = false);
    bool pause(bool userInitiated = false);
    bool reset(bool userInitiated = false);
    void setRuntimeDurationSeconds(int seconds, bool userInitiated = false);
    void openDurationEditDialog();

    void onSchedulerTick(qint64 nowMs);
    void onRuntimeArmed(qint64 nowMs);
    void onRuntimeDisarmed();
    void onExternalSample(const QVariant &rawValue, DataQuality quality, const QString &sourceKey, quint64 sessionGen,
                          qint64 nowMs);
    void setOnExpiredCallback(std::function<void()> callback);
    void recordAsyncActionFault(const QString &error);

    void applyBoundValue(const QVariant &value, const BindingEntry &binding) override;

  signals:
    void expired();
    void phaseChanged(Phase phase);
    void faultOccurred(const QString &error);

  protected:
    void apply() override;
    void onAttached() override;
    void onDetached() override;
    void bindingStatusChanged(BindingStatus status) override;
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    QString widgetId() const;
    QString displayTitle() const;
    QString auditTarget() const;
    QString actionSummary(const QString &actionLabel) const;
    AccessRole ownRequiredRole() const;
    qint64 currentNowMs() const;
    int configuredDurationSec() const;
    std::optional<qint64> readDurationPointMs() const;
    qint64 effectiveTargetDurationMs() const;
    qint64 rawElapsedMs(qint64 nowMs) const;
    bool isExternalRemaining() const;
    bool isResetBlockingStart() const;
    bool isWarningZone() const;
    bool canEditDurationInRuntime() const;
    double progressRatio() const;
    QColor semanticAccentColor() const;
    QString phaseBadgeText() const;

    void setPhase(Phase phase);
    bool verifyManualAccessAndConfirm(const QString &actionKind, const QString &actionLabel,
                                      const QString &confirmQuestion);
    bool startInternal(qint64 nowMs, bool userInitiated);
    bool pauseInternal(qint64 nowMs, bool userInitiated);
    bool resetInternal(qint64 nowMs, bool userInitiated);
    void handleControlPointsChanged(const Message &changed);
    void handleExpired();

    void updateVisuals();
    void updateResponsiveLayout();
    void fitReadoutFont(const QRect &availRect);
    void updateBadgeStyle(const QColor &color);

    Phase m_phase = Phase::Idle;
    bool m_armed = false;
    quint64 m_runId = 0;
    qint64 m_startedAtMs = 0;
    qint64 m_accumulatedMs = 0;
    qint64 m_latchedDurationMs = 0;
    qint64 m_lastFiredCycle = 0;
    std::optional<int> m_runtimeDurationOverrideSec;
    QString m_faultMessage;

    std::optional<bool> m_lastTriggerState;
    std::optional<bool> m_lastResetState;
    bool m_resetSampleValid = false;
    bool m_resetPointHigh = false;

    bool m_externalValid = false;
    bool m_externalArmed = false;
    double m_externalRemainingSec = 0.0;
    double m_externalReferenceSec = 0.0;
    QString m_externalSourceKey;
    quint64 m_externalSessionGen = 0;
    qint64 m_lastExternalSampleMs = 0;

    std::function<void()> m_onExpiredCallback;

    FluentQt::CaptionLabel *m_title = nullptr;
    FluentQt::InfoBadge *m_statusBadge = nullptr;
    FluentQt::BodyLabel *m_readout = nullptr;
    FluentQt::CaptionLabel *m_targetCaption = nullptr;
    FluentQt::PushButton *m_primaryBtn = nullptr;
    FluentQt::PushButton *m_resetBtn = nullptr;
    FluentQt::ToolButton *m_compactPrimaryBtn = nullptr;
    FluentQt::ToolButton *m_compactResetBtn = nullptr;
    QRect m_progressRect;
};

} // namespace fhmi
