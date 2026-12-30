#include "runtime/widgets/opcua_config_card.h"

#include "comm/opcua/opcua_client.h"
#include "core/opcua.h"
#include "runtime/access_control.h"
#include "runtime/app_dialog.h"
#include "runtime/audit_store.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/display_widgets.h"

#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>

#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSignalBlocker>
#include <QtCore/QUrl>
#include <QtGui/QPainter>
#include <QtGui/QResizeEvent>
#include <QtWidgets/QDialog>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <utility>

namespace fhmi {
namespace {

bool endpointUrlContainsCredentials(const QString &rawUrl)
{
    const QUrl url(rawUrl.trimmed());
    return !url.userInfo().isEmpty() || !url.userName().isEmpty() || !url.password().isEmpty();
}

} // namespace

OpcUaConfigCardWidget::OpcUaConfigCardWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    m_layout = new QGridLayout(this);
    m_layout->setContentsMargins(12, 8, 12, 8);
    m_layout->setSpacing(4);
    m_layout->setSizeConstraint(QLayout::SetNoConstraint);

    m_title = new FluentQt::StrongBodyLabel(this);

    m_endpointLabel = new FluentQt::CaptionLabel(tr("端点地址"), this);
    m_endpoint = new FluentQt::LineEdit(this);
    m_endpoint->setObjectName(QStringLiteral("opcuaEndpoint"));
    m_endpoint->setPlaceholderText(QStringLiteral("opc.tcp://127.0.0.1:4840"));

    m_securityLabel = new FluentQt::CaptionLabel(tr("安全模式"), this);
    m_security = new FluentQt::ComboBox(this);
    m_security->setObjectName(QStringLiteral("opcuaSecurity"));
    m_security->addItems({tr("无加密 (None)"), tr("Basic256Sha256 · 签名"), tr("Basic256Sha256 · 加密")});

    m_authLabel = new FluentQt::CaptionLabel(tr("认证方式"), this);
    m_auth = new FluentQt::ComboBox(this);
    m_auth->setObjectName(QStringLiteral("opcuaAuth"));
    m_auth->addItems({tr("匿名"), tr("用户名密码")});

    m_usernameLabel = new FluentQt::CaptionLabel(tr("用户名"), this);
    m_username = new FluentQt::LineEdit(this);
    m_username->setObjectName(QStringLiteral("opcuaUsername"));

    m_passwordLabel = new FluentQt::CaptionLabel(tr("密码"), this);
    m_password = new FluentQt::PasswordLineEdit(this);
    m_password->setObjectName(QStringLiteral("opcuaPassword"));
    m_password->setPlaceholderText(tr("运行期输入"));

    m_status = new FluentQt::CaptionLabel(tr("OPC UA 未连接"), this);
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_status->setWordWrap(false);
    m_status->setObjectName(QStringLiteral("opcuaStatus"));
    fluentToolTip(m_status);

    m_button = new FluentQt::PrimaryPushButton(tr("连接"), this);
    m_button->setMinimumWidth(96);
    m_button->setObjectName(QStringLiteral("opcuaConnectButton"));

    connect(m_button, &QPushButton::clicked, this, &OpcUaConfigCardWidget::toggle);
    connect(m_auth, &FluentQt::ComboBox::currentIndexChanged, this, [this](int) {
        refresh();
        updateMinimumHeight();
    });

    refresh();
    updateMinimumHeight();
}

OpcUaConfigCardWidget::~OpcUaConfigCardWidget()
{
    if (m_certDialog) {
        m_certDialog->reject();
        m_certDialog.clear();
    }
    detach();
}

bool OpcUaConfigCardWidget::isUsernameAuth() const { return m_auth->currentIndex() == 1; }

std::pair<QString, QString> OpcUaConfigCardWidget::selectedSecurity() const
{
    switch (m_security->currentIndex()) {
    case 1: return {QStringLiteral("Basic256Sha256"), QStringLiteral("Sign")};
    case 2: return {QStringLiteral("Basic256Sha256"), QStringLiteral("SignAndEncrypt")};
    default: return {QStringLiteral("None"), QStringLiteral("None")};
    }
}

QString OpcUaConfigCardWidget::selectedAuth() const
{
    return isUsernameAuth() ? QStringLiteral("Username") : QStringLiteral("Anonymous");
}

void OpcUaConfigCardWidget::apply()
{
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
    const QSignalBlocker blockSecurity(m_security);
    const QSignalBlocker blockAuth(m_auth);

    m_title->setText(text("title"));
    m_endpoint->setText(text("endpointUrl"));

    const QString policy = text("securityPolicy");
    const QString mode = text("securityMode");
    if (policy == QLatin1String("Basic256Sha256") && mode == QLatin1String("Sign"))
        m_security->setCurrentIndex(1);
    else if (policy == QLatin1String("Basic256Sha256") && mode == QLatin1String("SignAndEncrypt"))
        m_security->setCurrentIndex(2);
    else
        m_security->setCurrentIndex(0);

    m_auth->setCurrentIndex(text("authMode") == QLatin1String("Username") ? 1 : 0);
    m_username->setText(text("username"));

    refresh();
    updateMinimumHeight();
}

bool OpcUaConfigCardWidget::isConfigLocked() const
{
    return context() && context()->accessController() && context()->accessController()->isConnectionConfigLocked();
}

void OpcUaConfigCardWidget::loadEndpointOverride()
{
    if (!context() || !context()->runtimePolicy().deployment.persistLocalEndpoints)
        return;
    const QJsonObject ov = EndpointOverrides::loadCardOverride(EndpointOverrides::deploymentKey(context()), id());
    if (ov.isEmpty())
        return;
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
    const QSignalBlocker blockSecurity(m_security);
    const QSignalBlocker blockAuth(m_auth);
    if (ov.contains(QStringLiteral("endpointUrl"))) {
        const QString urlText = ov.value(QStringLiteral("endpointUrl")).toString().trimmed();
        if (!endpointUrlContainsCredentials(urlText)) {
            m_endpoint->setText(urlText);
        }
    }
    if (ov.contains(QStringLiteral("securityPolicy")) || ov.contains(QStringLiteral("securityMode"))) {
        const QString policy = ov.value(QStringLiteral("securityPolicy")).toString();
        const QString mode = ov.value(QStringLiteral("securityMode")).toString();
        if (policy == QLatin1String("Basic256Sha256") && mode == QLatin1String("Sign"))
            m_security->setCurrentIndex(1);
        else if (policy == QLatin1String("Basic256Sha256") && mode == QLatin1String("SignAndEncrypt"))
            m_security->setCurrentIndex(2);
        else
            m_security->setCurrentIndex(0);
    }
    if (ov.contains(QStringLiteral("authMode")))
        m_auth->setCurrentIndex(ov.value(QStringLiteral("authMode")).toString() == QLatin1String("Username") ? 1 : 0);
    if (ov.contains(QStringLiteral("username")))
        m_username->setText(ov.value(QStringLiteral("username")).toString());
    // Never load or store password from local overrides.
}

void OpcUaConfigCardWidget::saveEndpointOverride()
{
    if (m_applyingOverride || isConfigLocked() || !context() || !context()->isActive() || context()->isSelfCheck() ||
        !context()->runtimePolicy().deployment.persistLocalEndpoints)
        return;
    const QString endpointText = m_endpoint->text().trimmed();
    if (endpointUrlContainsCredentials(endpointText)) {
        return;
    }
    const QJsonObject props = effectiveProperties(false);
    if (!OpcUa::config(props)) {
        return;
    }
    const auto [policy, mode] = selectedSecurity();
    const QString auth = selectedAuth();
    const QString defaultPolicy = text("securityPolicy");
    const QString defaultMode = text("securityMode");
    const QString defaultAuth = text("authMode") == QLatin1String("Username") ? QStringLiteral("Username")
                                                                              : QStringLiteral("Anonymous");
    // Never persist password! Only persist fields that differ from project defaults.
    QJsonObject diff;
    if (endpointText != text("endpointUrl").trimmed()) {
        diff.insert(QStringLiteral("endpointUrl"), endpointText);
    }
    if (policy != defaultPolicy || mode != defaultMode) {
        diff.insert(QStringLiteral("securityPolicy"), policy);
        diff.insert(QStringLiteral("securityMode"), mode);
    }
    if (auth != defaultAuth) {
        diff.insert(QStringLiteral("authMode"), auth);
    }
    if (auth == QLatin1String("Username") && m_username->text() != text("username")) {
        diff.insert(QStringLiteral("username"), m_username->text());
    }
    const QString key = EndpointOverrides::deploymentKey(context());
    if (diff.isEmpty() && EndpointOverrides::loadCardOverride(key, id()).isEmpty()) {
        return;
    }
    EndpointOverrides::saveCardOverride(key, id(), diff);
}

QJsonObject OpcUaConfigCardWidget::effectiveProperties(bool forToggle) const
{
    QJsonObject props = meta().defaultProperties();
    for (auto it = properties().begin(); it != properties().end(); ++it)
        props.insert(it.key(), it.value());

    const auto [policy, mode] = selectedSecurity();
    const QString auth = selectedAuth();
    props.insert(QStringLiteral("endpointUrl"), m_endpoint->text().trimmed());
    props.insert(QStringLiteral("securityPolicy"), policy);
    props.insert(QStringLiteral("securityMode"), mode);
    props.insert(QStringLiteral("authMode"), auth);
    if (auth == QLatin1String("Username")) {
        props.insert(QStringLiteral("username"), m_username->text());
        if (!m_password->text().isEmpty() || forToggle)
            props.insert(QStringLiteral("password"), m_password->text());
    } else {
        props.insert(QStringLiteral("username"), QString());
        props.remove(QStringLiteral("password"));
    }
    if (forToggle)
        props.insert(QStringLiteral("autoConnect"), false);
    return props;
}

void OpcUaConfigCardWidget::refresh()
{
    const bool editable = !m_open && !isConfigLocked();
    const bool showCredentials = isUsernameAuth();

    m_endpoint->setEnabled(editable);
    m_security->setEnabled(editable);
    m_auth->setEnabled(editable);

    m_usernameLabel->setVisible(showCredentials);
    m_username->setVisible(showCredentials);
    m_passwordLabel->setVisible(showCredentials);
    m_password->setVisible(showCredentials);
    m_username->setEnabled(editable && showCredentials);
    m_password->setEnabled(editable && showCredentials);

    m_button->setText(m_open ? tr("断开") : tr("连接"));
    m_button->setEnabled(isLive());
}

void OpcUaConfigCardWidget::resizeEvent(QResizeEvent *event)
{
    HmiWidget::resizeEvent(event);
    updateMinimumHeight();
}

void OpcUaConfigCardWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool dark = isDarkTheme();
    painter.setPen(dark ? QColor(255, 255, 255, 20) : QColor(0, 0, 0, 18));
    painter.setBrush(dark ? QColor(255, 255, 255, 13) : QColor(255, 255, 255, 200));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
}

void OpcUaConfigCardWidget::arrangeForWidth(int width)
{
    while (auto *item = m_layout->takeAt(0))
        delete item;
    for (int i = 0; i < 8; ++i) {
        m_layout->setColumnStretch(i, 0);
        m_layout->setRowStretch(i, 0);
    }

    const bool wide = width >= 760;
    const bool showCredentials = isUsernameAuth();
    m_usernameLabel->setVisible(showCredentials);
    m_username->setVisible(showCredentials);
    m_passwordLabel->setVisible(showCredentials);
    m_password->setVisible(showCredentials);

    if (wide) {
        m_layout->addWidget(m_title, 0, 0);
        m_layout->addWidget(m_status, 0, 1, 1, 3);

        m_layout->addWidget(m_endpointLabel, 1, 0);
        m_layout->addWidget(m_securityLabel, 1, 1);
        m_layout->addWidget(m_authLabel, 1, 2);

        m_layout->addWidget(m_endpoint, 2, 0);
        m_layout->addWidget(m_security, 2, 1);
        m_layout->addWidget(m_auth, 2, 2);
        m_layout->addWidget(m_button, 2, 3);

        int stretchRow = 3;
        if (showCredentials) {
            m_layout->addWidget(m_usernameLabel, 3, 0);
            m_layout->addWidget(m_passwordLabel, 3, 1, 1, 3);
            m_layout->addWidget(m_username, 4, 0);
            m_layout->addWidget(m_password, 4, 1, 1, 3);
            stretchRow = 5;
        }
        m_layout->setColumnStretch(0, 1);
        m_layout->setRowStretch(stretchRow, 1);
    } else {
        m_layout->addWidget(m_title, 0, 0, 1, 3);

        m_layout->addWidget(m_endpointLabel, 1, 0);
        m_layout->addWidget(m_endpoint, 1, 1, 1, 2);

        m_layout->addWidget(m_securityLabel, 2, 0);
        m_layout->addWidget(m_security, 2, 1, 1, 2);

        m_layout->addWidget(m_authLabel, 3, 0);
        m_layout->addWidget(m_auth, 3, 1, 1, 2);

        int row = 4;
        if (showCredentials) {
            m_layout->addWidget(m_usernameLabel, row, 0);
            m_layout->addWidget(m_username, row, 1, 1, 2);
            ++row;
            m_layout->addWidget(m_passwordLabel, row, 0);
            m_layout->addWidget(m_password, row, 1, 1, 2);
            ++row;
        }
        m_layout->addWidget(m_status, row, 0, 1, 2);
        m_layout->addWidget(m_button, row, 2);

        m_layout->setColumnStretch(1, 1);
        m_layout->setRowStretch(row + 1, 1);
    }
}

void OpcUaConfigCardWidget::onAttached()
{
    auto *client = context()->opcuaClient();
    if (!client) {
        m_open = false;
        refresh();
        return;
    }

    if (auto *ac = context()->accessController()) {
        live(connect(ac, &AccessController::roleChanged, this, [this](AccessRole) { refresh(); }));
        live(connect(ac, &AccessController::policyChanged, this, [this]() { refresh(); }));
    }
    live(connect(m_endpoint, &QLineEdit::editingFinished, this, &OpcUaConfigCardWidget::saveEndpointOverride));
    live(connect(m_security, &FluentQt::ComboBox::currentIndexChanged, this,
                 &OpcUaConfigCardWidget::saveEndpointOverride));
    live(connect(m_auth, &FluentQt::ComboBox::currentIndexChanged, this,
                 &OpcUaConfigCardWidget::saveEndpointOverride));
    live(connect(m_username, &QLineEdit::editingFinished, this, &OpcUaConfigCardWidget::saveEndpointOverride));

    live(connect(client, &OpcUaClient::statusChanged, this,
                 [this](const QString &source, bool connected, const QString &status) {
                     if (source != id())
                         return;
                     m_status->setText(status);
                     m_status->setToolTip(QString());
                     refresh();
                     if (connected)
                         m_errorNotice.clear();
                 }));
    live(connect(client, &OpcUaClient::errorOccurred, this,
                 [this](const QString &source, const QString &reason) {
                     if (source == id())
                         showFailure(reason);
                 }));
    live(connect(client, &OpcUaClient::untrustedCertificate, this,
                 [this](const QString &source, const QString &thumbprint, const QString &subject,
                        const QByteArray &derBytes) {
                     if (source == id())
                         promptUntrustedCertificate(thumbprint, subject, derBytes);
                 }));

    loadEndpointOverride();
    if (context()->isSelfCheck()) {
        m_open = false;
        refresh();
        updateMinimumHeight();
        return;
    }
    if (endpointUrlContainsCredentials(m_endpoint->text())) {
        m_open = false;
        showFailure(tr("端点地址不能包含用户名或密码"));
        refresh();
        updateMinimumHeight();
        return;
    }
    const QJsonObject props = effectiveProperties(false);
    QString error;
    if (!OpcUa::config(props, &error)) {
        m_open = false;
        showFailure(error);
        refresh();
        return;
    }

    m_open = flag("autoConnect");
    client->configure(id(), props);
    refresh();
    updateMinimumHeight();
}

void OpcUaConfigCardWidget::onDetached()
{
    if (m_certDialog) {
        m_certDialog->reject();
        m_certDialog.clear();
    }
    if (context() && context()->opcuaClient())
        context()->opcuaClient()->remove(id());
    m_open = false;
    refresh();
}

void OpcUaConfigCardWidget::toggle()
{
    if (!context() || context()->isSelfCheck())
        return;
    auto *client = context()->opcuaClient();
    if (!client)
        return;

    if (m_open) {
        m_open = false;
        client->close(id());
    } else {
        if (endpointUrlContainsCredentials(m_endpoint->text())) {
            showFailure(tr("端点地址不能包含用户名或密码"));
            return;
        }
        const QJsonObject props = effectiveProperties(true);

        QString error;
        if (!OpcUa::config(props, &error)) {
            showFailure(error);
            return;
        }

        saveEndpointOverride();
        client->configure(id(), props);
        m_open = true;
        client->open(id());
    }
    refresh();
}

void OpcUaConfigCardWidget::showFailure(const QString &reason)
{
    if (!flag("autoReconnect")) {
        m_open = false;
        refresh();
    }
    m_status->setText(tr("连接失败"));
    m_status->setToolTip(reason);
    if (context() && m_errorNotice.shouldShow(reason, 4000))
        context()->notify(text("title"), reason, NotifyType::Error, 4000);
}

void OpcUaConfigCardWidget::promptUntrustedCertificate(const QString &thumbprint, const QString &subject,
                                                       const QByteArray &derBytes)
{
    if (m_certDialog || !context() || !context()->opcuaClient())
        return;

    auto *dialog = new AppDialog(tr("服务端证书未受信任"), visibleWindow(this));
    dialog->setObjectName(QStringLiteral("opcuaCertTrustDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setPreferredSize(QSize(540, 405));

    auto *intro = new FluentQt::BodyLabel(tr("无法验证 OPC UA 服务端证书。请确认以下证书信息后再决定是否信任并重连："), dialog->widget());
    intro->setWordWrap(true);
    dialog->viewLayout()->addWidget(intro);

    const QString displaySubject = subject.trimmed().isEmpty() ? tr("（未提供主题）") : subject;
    auto *subjectLabel = new FluentQt::BodyLabel(tr("证书主题：%1").arg(displaySubject), dialog->widget());
    subjectLabel->setObjectName(QStringLiteral("opcuaCertSubject"));
    subjectLabel->setTextFormat(Qt::PlainText);
    subjectLabel->setWordWrap(true);
    subjectLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    dialog->viewLayout()->addWidget(subjectLabel);

    auto *thumbCaption = new FluentQt::CaptionLabel(tr("SHA-256 指纹"), dialog->widget());
    dialog->viewLayout()->addWidget(thumbCaption);

    auto *thumbView = new FluentQt::PlainTextEdit(dialog->widget());
    thumbView->setObjectName(QStringLiteral("opcuaCertThumbprint"));
    thumbView->setReadOnly(true);
    thumbView->setTabChangesFocus(true);
    thumbView->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    thumbView->setMaximumHeight(72);
    thumbView->setPlainText(thumbprint);
    dialog->viewLayout()->addWidget(thumbView);

    dialog->yesButton()->setText(tr("信任并重连"));
    dialog->yesButton()->setDefault(false);
    dialog->cancelButton()->setText(tr("取消"));
    dialog->cancelButton()->setAutoDefault(true);
    dialog->cancelButton()->setDefault(true);

    QPointer<OpcUaConfigCardWidget> self(this);
    QPointer<AppDialog> dlg(dialog);
    m_certDialog = dialog;

    const int rc = dialog->exec();
    if (dlg)
        dlg->deleteLater();
    if (!self)
        return;
    m_certDialog.clear();

    if (rc != QDialog::Accepted) {
        // Stop autoReconnect loop when the user declines an untrusted server certificate.
        m_open = false;
        if (context() && context()->opcuaClient())
            context()->opcuaClient()->close(id());
        refresh();
        return;
    }
    if (!context() || !context()->opcuaClient())
        return;

    if (context()->accessController() && context()->accessController()->isEnabled()) {
        if (!context()->authorizeRoleAction(AccessRole::Engineer, QStringLiteral("opcua_trust_cert"), id(),
                                            tr("信任 OPC UA 服务端证书：%1").arg(thumbprint.left(16)), this)) {
            if (self) {
                m_open = false;
                if (context() && context()->opcuaClient())
                    context()->opcuaClient()->close(id());
                refresh();
            }
            return;
        }
        if (!self || !context() || !context()->opcuaClient())
            return;
    }

    QString trustError;
    if (!context()->opcuaClient()->trustServerCertificate(id(), derBytes, &trustError)) {
        showFailure(trustError.isEmpty() ? tr("保存服务端证书失败") : trustError);
        return;
    }
    context()->recordAuditEvent(QStringLiteral("opcua_trust_cert"), id(), {}, thumbprint, WriteOutcome::Acknowledged,
                                tr("信任 OPC UA 服务端证书"));
    m_open = true;
    context()->opcuaClient()->open(id());
    refresh();
}

} // namespace fhmi
