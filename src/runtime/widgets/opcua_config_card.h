#pragma once

#include "runtime/hmi_widget.h"
#include "runtime/ui_helpers.h"

#include <QtCore/QByteArray>
#include <QtCore/QPointer>

#include <utility>

class QGridLayout;

namespace FluentQt {
class CaptionLabel;
class ComboBox;
class LineEdit;
class PasswordLineEdit;
class PrimaryPushButton;
class StrongBodyLabel;
} // namespace FluentQt

namespace fhmi {

class AppDialog;

class OpcUaConfigCardWidget final : public HmiWidget
{
  public:
    OpcUaConfigCardWidget(const WidgetMeta &meta, QWidget *parent);
    ~OpcUaConfigCardWidget() override;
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
    void showFailure(const QString &reason);
    void promptUntrustedCertificate(const QString &thumbprint, const QString &subject, const QByteArray &derBytes);
    bool isConfigLocked() const;
    void loadEndpointOverride();
    void saveEndpointOverride();
    QJsonObject effectiveProperties(bool forToggle) const;
    bool isUsernameAuth() const;
    std::pair<QString, QString> selectedSecurity() const;
    QString selectedAuth() const;
    QString id() const { return property("fhmiWidgetId").toString(); }

    FluentQt::StrongBodyLabel *m_title = nullptr;
    FluentQt::CaptionLabel *m_status = nullptr;
    FluentQt::LineEdit *m_endpoint = nullptr;
    FluentQt::ComboBox *m_security = nullptr;
    FluentQt::ComboBox *m_auth = nullptr;
    FluentQt::LineEdit *m_username = nullptr;
    FluentQt::PasswordLineEdit *m_password = nullptr;
    FluentQt::PrimaryPushButton *m_button = nullptr;
    FluentQt::CaptionLabel *m_endpointLabel = nullptr;
    FluentQt::CaptionLabel *m_securityLabel = nullptr;
    FluentQt::CaptionLabel *m_authLabel = nullptr;
    FluentQt::CaptionLabel *m_usernameLabel = nullptr;
    FluentQt::CaptionLabel *m_passwordLabel = nullptr;
    QGridLayout *m_layout = nullptr;
    QPointer<AppDialog> m_certDialog;
    bool m_open = false;
    bool m_applyingOverride = false;
    ConnectionErrorNotice m_errorNotice;
};

} // namespace fhmi
