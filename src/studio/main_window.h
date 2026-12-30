#pragma once

#include <FluentQtWidgets/Window/FluentWindow.h>

namespace fhmi {

class DesignerPage;
class PreviewPage;
class ProjectDataPage;
class SettingsPage;
class UpdateController;

class MainWindow : public FluentQt::FluentWindow
{
    Q_OBJECT

  public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    DesignerPage *designer() const { return m_designer; }
    PreviewPage *preview() const { return m_preview; }
    void openProject(const QString &path);
    bool checkAutoRecovery(const QString &openingProjectPath = {});

  protected:
    void closeEvent(QCloseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

  private:
    void exportApplication();
    void openTemplateGallery();
    void openWidgetPackManager();
    void refreshWidgetPacks();
    void updateTitle();

    DesignerPage *m_designer = nullptr;
    ProjectDataPage *m_data = nullptr;
    PreviewPage *m_preview = nullptr;
    SettingsPage *m_settings = nullptr;
    UpdateController *m_updates = nullptr;
    QString m_loadedPackProjectPath;
    // Set while closing to restart into a downloaded update.
    bool m_restartForUpdate = false;
    bool m_exporting = false;
};

} // namespace fhmi
