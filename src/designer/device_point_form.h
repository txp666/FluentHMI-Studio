#pragma once
#include "core/project.h"
#include <QtWidgets/QWidget>

class QSpinBox;
namespace fhmi {
class CanvasItem;
class PropertyEditor;

class DevicePointForm : public QWidget
{
    Q_OBJECT
  public:
    explicit DevicePointForm(QWidget *parent);
    void setPoint(const Project &project, const QJsonObject &point);
    void routeFrameRequests();
    QJsonObject binding() const;
    void focusBinding(const QString &slot);
  signals:
    void edited(const fhmi::Project &before, const fhmi::Project &after, const QString &field);
    void workspaceRequested(const QString &tab, const QString &id);

  private:
    void publish(const QString &field);
    Project m_context;
    Project m_previous;
    QString m_name;
    CanvasItem *m_source;
    PropertyEditor *m_editor;
    QSpinBox *m_period;
};
} // namespace fhmi
