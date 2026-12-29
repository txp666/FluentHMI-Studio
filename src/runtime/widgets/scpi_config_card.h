#pragma once

#include "runtime/hmi_widget.h"
#include "runtime/ui_helpers.h"

class QGridLayout;

namespace FluentQt {
class CaptionLabel;
class ComboBox;
class LineEdit;
class PrimaryPushButton;
class SpinBox;
class StrongBodyLabel;
class ToolButton;
} // namespace FluentQt

namespace fhmi {

class ScpiConfigCardWidget final : public HmiWidget
{
  public:
    ScpiConfigCardWidget(const WidgetMeta &meta, QWidget *parent);
    ~ScpiConfigCardWidget() override;
    bool fitsContentHeight() const override { return true; }

  protected:
    void apply() override;
    void onAttached() override;
    void onDetached() override;
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void arrangeForWidth(int width) override;

  private:
    void toggle();
    void refresh();
    void updateIdnBadge();
    void refreshSerialPorts();
    void showFailure(const QString &reason);
    bool isSerialTransport() const;
    bool isConfigLocked() const;
    void loadEndpointOverride();
    void saveEndpointOverride();
    QJsonObject effectiveProperties(bool forToggle) const;
    QString id() const { return property("fhmiWidgetId").toString(); }

    FluentQt::StrongBodyLabel *m_title = nullptr;
    FluentQt::CaptionLabel *m_idnBadge = nullptr;
    FluentQt::CaptionLabel *m_status = nullptr;
    FluentQt::ComboBox *m_transport = nullptr;
    FluentQt::LineEdit *m_host = nullptr;
    FluentQt::SpinBox *m_port = nullptr;
    QWidget *m_serialRow = nullptr;
    FluentQt::ComboBox *m_serialPort = nullptr;
    FluentQt::ToolButton *m_refreshPorts = nullptr;
    FluentQt::SpinBox *m_baudRate = nullptr;
    FluentQt::PrimaryPushButton *m_button = nullptr;
    FluentQt::CaptionLabel *m_transportLabel = nullptr;
    FluentQt::CaptionLabel *m_hostLabel = nullptr;
    FluentQt::CaptionLabel *m_portLabel = nullptr;
    FluentQt::CaptionLabel *m_serialLabel = nullptr;
    FluentQt::CaptionLabel *m_baudLabel = nullptr;
    QGridLayout *m_layout = nullptr;
    bool m_open = false;
    bool m_applyingOverride = false;
    QString m_fullIdentity;
    ConnectionErrorNotice m_errorNotice;
};

} // namespace fhmi
