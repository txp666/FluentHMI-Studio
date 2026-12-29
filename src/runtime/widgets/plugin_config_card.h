#pragma once

#include "runtime/hmi_widget.h"
#include "runtime/ui_helpers.h"

class QGridLayout;

namespace FluentQt {
class CaptionLabel;
class LineEdit;
class PrimaryPushButton;
class StrongBodyLabel;
} // namespace FluentQt

namespace fhmi {

class PluginConfigCardWidget final : public HmiWidget
{
  public:
    PluginConfigCardWidget(const WidgetMeta &meta, QWidget *parent);
    ~PluginConfigCardWidget() override;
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
    void updatePluginBadge();
    void updateStateBadge(const QString &state, const QString &detail = {});
    void showFailure(const QString &reason);
    bool isConfigLocked() const;
    void loadEndpointOverride();
    void saveEndpointOverride();
    QJsonObject effectiveProperties(bool forToggle) const;
    QString id() const { return property("fhmiWidgetId").toString(); }

    FluentQt::StrongBodyLabel *m_title = nullptr;
    FluentQt::CaptionLabel *m_pluginBadge = nullptr;
    FluentQt::CaptionLabel *m_stateBadge = nullptr;
    FluentQt::CaptionLabel *m_endpointLabel = nullptr;
    FluentQt::LineEdit *m_endpoint = nullptr;
    FluentQt::CaptionLabel *m_status = nullptr;
    FluentQt::PrimaryPushButton *m_button = nullptr;
    QGridLayout *m_layout = nullptr;
    bool m_open = false;
    bool m_applyingOverride = false;
    ConnectionErrorNotice m_errorNotice;
};

} // namespace fhmi
