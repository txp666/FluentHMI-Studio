#pragma once

#include "core/project.h"
#include "runtime/runtime_context.h"

#include <FluentQtWidgets/Window/FluentWindow.h>

class QCloseEvent;
class QPushButton;

namespace fhmi {

class RuntimeSurface;

// The window of an exported application: the project's surface under a Fluent title bar.
class PlayerWindow : public FluentQt::FluentWidget
{
    Q_OBJECT

  public:
    explicit PlayerWindow(const Project &project, QWidget *parent = nullptr, bool startRuntime = true,
                          bool kioskMode = false, bool forceWriteIsolation = false,
                          RuntimeContext::RuntimeMode runtimeMode = RuntimeContext::RuntimeMode::Normal);
    ~PlayerWindow() override;

    RuntimeSurface *surface() const { return m_surface; }
    bool isKioskMode() const { return m_kioskMode; }

  protected:
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

  private:
    void hydrateDeploymentSeeds(const Project &project, const QString &deploymentDir, const QString &deploymentKey);
    void updateAccessRoleUi();

    RuntimeSurface *m_surface = nullptr;
    QPushButton *m_roleButton = nullptr;
    bool m_kioskMode = false;
};

} // namespace fhmi
