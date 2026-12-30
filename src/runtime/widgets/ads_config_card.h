#pragma once

#include "runtime/hmi_widget.h"
#include "runtime/ui_helpers.h"

class QGridLayout;

namespace FluentQt {
class CaptionLabel;
class LineEdit;
class PrimaryPushButton;
class SpinBox;
class StrongBodyLabel;
} // namespace FluentQt

namespace fhmi {

class AdsConfigCardWidget final : public HmiWidget
{
  public:
    AdsConfigCardWidget(const WidgetMeta &meta, QWidget *parent);
    ~AdsConfigCardWidget() override;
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
    void updateDeviceBadge();
    void showFailure(const QString &reason);
    bool isConfigLocked() const;
    void loadEndpointOverride();
    void saveEndpointOverride();
    QJsonObject effectiveProperties(bool forToggle) const;
    QString id() const { return property("fhmiWidgetId").toString(); }

    FluentQt::StrongBodyLabel *m_title = nullptr;
    FluentQt::CaptionLabel *m_deviceBadge = nullptr;
    FluentQt::CaptionLabel *m_status = nullptr;
    FluentQt::LineEdit *m_host = nullptr;
    FluentQt::SpinBox *m_port = nullptr;
    FluentQt::LineEdit *m_targetNetId = nullptr;
    FluentQt::SpinBox *m_amsPort = nullptr;
    FluentQt::PrimaryPushButton *m_button = nullptr;
    FluentQt::CaptionLabel *m_hostLabel = nullptr;
    FluentQt::CaptionLabel *m_portLabel = nullptr;
    FluentQt::CaptionLabel *m_netIdLabel = nullptr;
    FluentQt::CaptionLabel *m_amsPortLabel = nullptr;
    QGridLayout *m_layout = nullptr;
    bool m_open = false;
    bool m_applyingOverride = false;
    QString m_fullDeviceSummary;
    ConnectionErrorNotice m_errorNotice;
};

} // namespace fhmi
