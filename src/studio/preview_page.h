#pragma once

#include "core/project.h"

#include <QtWidgets/QWidget>

namespace FluentQt {
class BodyLabel;
class CaptionLabel;
class PrimaryPushButton;
class PushButton;
} // namespace FluentQt

namespace fhmi {

class RuntimeSurface;

// Runs the current design against real devices, with the same runtime that exported
// applications use.
class PreviewPage : public QWidget
{
    Q_OBJECT

  public:
    explicit PreviewPage(QWidget *parent = nullptr);
    ~PreviewPage() override;

    void setProject(const Project &project);
    // The design changed: stop a preview that would otherwise run the old one.
    void invalidate();
    bool isRunning() const { return m_running; }

  signals:
    void previewStarting();
    void exportRequested();
    void endpointObserved(const QString &connectionId, const QString &endpoint);
    void textSampleObserved(const QString &connectionId, const fhmi::Message &message);
    void receivePointRequested(const QJsonObject &binding, const QString &name);

  private:
    void start();
    void stop();
    void updateSimulatorUi();
    void updateRecorderUi();
    void updateFaultRecorderUi();
    void updateRecipeUi();
    void updateTestSequencerUi();
    void updateAccessRoleUi();
    void showNotification(const QString &title, const QString &content, const QString &type, int durationMs);

    Project m_project;
    bool m_running = false;
    RuntimeSurface *m_surface = nullptr;
    FluentQt::PrimaryPushButton *m_run = nullptr;
    FluentQt::PushButton *m_export = nullptr;
    FluentQt::PushButton *m_dataMonitor = nullptr;
    FluentQt::PushButton *m_recorderBtn = nullptr;
    FluentQt::PushButton *m_faultRecorderBtn = nullptr;
    FluentQt::PushButton *m_recipeBtn = nullptr;
    FluentQt::PushButton *m_testSequencerBtn = nullptr;
    FluentQt::PushButton *m_commDiag = nullptr;
    FluentQt::PushButton *m_auditBtn = nullptr;
    FluentQt::PushButton *m_roleBtn = nullptr;
    FluentQt::PushButton *m_simulatorBtn = nullptr;
    FluentQt::CaptionLabel *m_status = nullptr;
    QWidget *m_simBanner = nullptr;
    FluentQt::BodyLabel *m_simBannerLabel = nullptr;
    FluentQt::PushButton *m_simEnableIsolationBtn = nullptr;
};

} // namespace fhmi
