#pragma once
#include <QtCore/QPointer>
#include <QtWidgets/QWidget>

class QStackedLayout;
namespace FluentQt {
class FluentWidget;
}
namespace fhmi {
class DesignerPage;
class ProjectLogicWorkspace;

class ProjectDataPage : public QWidget
{
    Q_OBJECT
  public:
    ProjectDataPage(DesignerPage *designer, QWidget *parent);
    ~ProjectDataPage() override;
    void open(const QString &tab = {}, const QString &key = {});
    void detach();
    void dock();
    void shutdown();
    ProjectLogicWorkspace *workspace() const { return m_workspace; }
  signals:
    void showDesignRequested();
    void showDataRequested();

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    void showFloating();
    void moveWorkspace(QWidget *host);
    QPointer<DesignerPage> m_designer;
    QPointer<FluentQt::FluentWidget> m_floating;
    QStackedLayout *m_layout;
    ProjectLogicWorkspace *m_workspace;
    QWidget *m_placeholder;
};
} // namespace fhmi
