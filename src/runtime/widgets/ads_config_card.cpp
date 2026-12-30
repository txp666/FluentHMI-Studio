#include "runtime/widgets/ads_config_card.h"

#include "comm/ads/ads_client.h"
#include "core/ads_protocol.h"
#include "runtime/access_control.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/display_widgets.h"

#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>

#include <QtCore/QScopedValueRollback>
#include <QtGui/QPainter>
#include <QtGui/QResizeEvent>
#include <QtWidgets/QGridLayout>

#include <algorithm>

namespace fhmi {

AdsConfigCardWidget::AdsConfigCardWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    m_layout = new QGridLayout(this);
    m_layout->setContentsMargins(12, 8, 12, 8);
    m_layout->setSpacing(4);
    m_layout->setSizeConstraint(QLayout::SetNoConstraint);

    m_title = new FluentQt::StrongBodyLabel(this);

    m_deviceBadge = new FluentQt::CaptionLabel(this);
    m_deviceBadge->setObjectName(QStringLiteral("adsDeviceBadge"));
    m_deviceBadge->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_deviceBadge->setWordWrap(false);
    m_deviceBadge->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    fluentToolTip(m_deviceBadge);

    m_hostLabel = new FluentQt::CaptionLabel(tr("地址"), this);
    m_host = new FluentQt::LineEdit(this);
    m_host->setObjectName(QStringLiteral("adsHost"));

    m_portLabel = new FluentQt::CaptionLabel(tr("TCP 端口"), this);
    m_port = new FluentQt::SpinBox(this);
    m_port->setRange(1, 65535);
    m_port->setValue(Ads::DefaultTcpPort);
    m_port->setObjectName(QStringLiteral("adsPort"));

    m_netIdLabel = new FluentQt::CaptionLabel(tr("目标 NetId"), this);
    m_targetNetId = new FluentQt::LineEdit(this);
    m_targetNetId->setPlaceholderText(QStringLiteral("auto"));
    m_targetNetId->setObjectName(QStringLiteral("adsTargetNetId"));

    m_amsPortLabel = new FluentQt::CaptionLabel(tr("AMS 端口"), this);
    m_amsPort = new FluentQt::SpinBox(this);
    m_amsPort->setRange(1, 65535);
    m_amsPort->setValue(Ads::DefaultAmsPort);
    m_amsPort->setObjectName(QStringLiteral("adsAmsPort"));

    m_status = new FluentQt::CaptionLabel(tr("倍福 ADS 未连接"), this);
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_status->setWordWrap(false);
    m_status->setObjectName(QStringLiteral("adsStatus"));
    fluentToolTip(m_status);

    m_button = new FluentQt::PrimaryPushButton(tr("连接"), this);
    m_button->setMinimumWidth(96);
    m_button->setObjectName(QStringLiteral("adsConnectButton"));
    connect(m_button, &QPushButton::clicked, this, &AdsConfigCardWidget::toggle);

    refresh();
    updateMinimumHeight();
}

AdsConfigCardWidget::~AdsConfigCardWidget()
{
    detach();
}

void AdsConfigCardWidget::apply()
{
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);

    m_title->setText(text("title"));
    m_host->setText(text("host"));
    m_port->setValue(std::clamp(integer("port"), 1, 65535));
    m_targetNetId->setText(text("targetNetId"));
    m_amsPort->setValue(std::clamp(integer("amsPort"), 1, 65535));

    updateDeviceBadge();
    refresh();
}

bool AdsConfigCardWidget::isConfigLocked() const
{
    return context() && context()->accessController() && context()->accessController()->isConnectionConfigLocked();
}

void AdsConfigCardWidget::loadEndpointOverride()
{
    if (!context() || !context()->runtimePolicy().deployment.persistLocalEndpoints)
        return;
    const QJsonObject ov = EndpointOverrides::loadCardOverride(EndpointOverrides::deploymentKey(context()), id());
    if (ov.isEmpty())
        return;
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
    if (ov.contains(QStringLiteral("host")))
        m_host->setText(ov.value(QStringLiteral("host")).toString().trimmed());
    if (ov.contains(QStringLiteral("port"))) {
        const int port = ov.value(QStringLiteral("port")).toInt(m_port->value());
        if (port >= 1 && port <= 65535)
            m_port->setValue(port);
    }
    if (ov.contains(QStringLiteral("targetNetId")))
        m_targetNetId->setText(ov.value(QStringLiteral("targetNetId")).toString().trimmed());
    if (ov.contains(QStringLiteral("amsPort"))) {
        const int amsPort = ov.value(QStringLiteral("amsPort")).toInt(m_amsPort->value());
        if (amsPort >= 1 && amsPort <= 65535)
            m_amsPort->setValue(amsPort);
    }
}

void AdsConfigCardWidget::saveEndpointOverride()
{
    if (m_applyingOverride || isConfigLocked() || !context() || !context()->isActive() || context()->isSelfCheck() ||
        !context()->runtimePolicy().deployment.persistLocalEndpoints)
        return;
    const QJsonObject current{
        {QStringLiteral("host"), m_host->text().trimmed()},
        {QStringLiteral("port"), m_port->value()},
        {QStringLiteral("targetNetId"), m_targetNetId->text().trimmed()},
        {QStringLiteral("amsPort"), m_amsPort->value()},
    };
    const QJsonObject defaults{
        {QStringLiteral("host"), text("host").trimmed()},
        {QStringLiteral("port"), integer("port")},
        {QStringLiteral("targetNetId"), text("targetNetId").trimmed()},
        {QStringLiteral("amsPort"), integer("amsPort")},
    };
    QJsonObject diff;
    for (auto it = current.constBegin(); it != current.constEnd(); ++it) {
        if (defaults.value(it.key()) != it.value())
            diff.insert(it.key(), it.value());
    }
    const QString key = EndpointOverrides::deploymentKey(context());
    if (diff.isEmpty() && EndpointOverrides::loadCardOverride(key, id()).isEmpty())
        return;
    EndpointOverrides::saveCardOverride(key, id(), diff);
}

QJsonObject AdsConfigCardWidget::effectiveProperties(bool forToggle) const
{
    QJsonObject props = meta().defaultProperties();
    for (auto it = properties().begin(); it != properties().end(); ++it)
        props.insert(it.key(), it.value());
    props.insert(QStringLiteral("host"), m_host->text().trimmed());
    props.insert(QStringLiteral("port"), m_port->value());
    const QString netId = m_targetNetId->text().trimmed();
    props.insert(QStringLiteral("targetNetId"), netId.isEmpty() ? QStringLiteral("auto") : netId);
    props.insert(QStringLiteral("amsPort"), m_amsPort->value());
    if (forToggle)
        props.insert(QStringLiteral("autoConnect"), false);
    return props;
}

void AdsConfigCardWidget::refresh()
{
    const bool editable = !m_open && !isConfigLocked();
    m_host->setEnabled(editable);
    m_port->setEnabled(editable);
    m_targetNetId->setEnabled(editable);
    m_amsPort->setEnabled(editable);
    m_button->setText(m_open ? tr("断开") : tr("连接"));
    m_button->setEnabled(isLive());
}

void AdsConfigCardWidget::updateDeviceBadge()
{
    if (!m_deviceBadge)
        return;
    const QString textToDisplay =
        !m_fullDeviceSummary.isEmpty()
            ? m_fullDeviceSummary
            : QStringLiteral("AMS :%1").arg(m_amsPort ? m_amsPort->value() : Ads::DefaultAmsPort);
    const int avail = m_deviceBadge->width() > 24 ? m_deviceBadge->width() : std::max(120, width() - 180);
    m_deviceBadge->setText(m_deviceBadge->fontMetrics().elidedText(textToDisplay, Qt::ElideRight, avail));
    m_deviceBadge->setToolTip(textToDisplay);
}

void AdsConfigCardWidget::resizeEvent(QResizeEvent *event)
{
    HmiWidget::resizeEvent(event);
    updateMinimumHeight();
    updateDeviceBadge();
}

void AdsConfigCardWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool dark = isDarkTheme();
    painter.setPen(dark ? QColor(255, 255, 255, 20) : QColor(0, 0, 0, 18));
    painter.setBrush(dark ? QColor(255, 255, 255, 13) : QColor(255, 255, 255, 200));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
}

void AdsConfigCardWidget::arrangeForWidth(int width)
{
    while (auto *item = m_layout->takeAt(0))
        delete item;
    for (int i = 0; i < 6; ++i) {
        m_layout->setColumnStretch(i, 0);
        m_layout->setRowStretch(i, 0);
    }

    const bool wide = width >= 760;
    if (wide) {
        m_layout->addWidget(m_title, 0, 0);
        m_layout->addWidget(m_deviceBadge, 0, 1, 1, 2);
        m_layout->addWidget(m_status, 0, 3, 1, 2);

        m_layout->addWidget(m_hostLabel, 1, 0);
        m_layout->addWidget(m_portLabel, 1, 1);
        m_layout->addWidget(m_netIdLabel, 1, 2);
        m_layout->addWidget(m_amsPortLabel, 1, 3);

        m_layout->addWidget(m_host, 2, 0);
        m_layout->addWidget(m_port, 2, 1);
        m_layout->addWidget(m_targetNetId, 2, 2);
        m_layout->addWidget(m_amsPort, 2, 3);
        m_layout->addWidget(m_button, 2, 4);

        m_layout->setColumnStretch(0, 2);
        m_layout->setColumnStretch(2, 2);
        m_layout->setRowStretch(3, 1);
    } else {
        m_layout->addWidget(m_title, 0, 0, 1, 2);
        m_layout->addWidget(m_deviceBadge, 0, 2, 1, 2);

        m_layout->addWidget(m_hostLabel, 1, 0);
        m_layout->addWidget(m_host, 1, 1);
        m_layout->addWidget(m_portLabel, 1, 2);
        m_layout->addWidget(m_port, 1, 3);

        m_layout->addWidget(m_netIdLabel, 2, 0);
        m_layout->addWidget(m_targetNetId, 2, 1);
        m_layout->addWidget(m_amsPortLabel, 2, 2);
        m_layout->addWidget(m_amsPort, 2, 3);

        m_layout->addWidget(m_status, 3, 0, 1, 3);
        m_layout->addWidget(m_button, 3, 3);

        m_layout->setColumnStretch(1, 2);
        m_layout->setColumnStretch(3, 1);
        m_layout->setRowStretch(4, 1);
    }
    updateDeviceBadge();
}

void AdsConfigCardWidget::onAttached()
{
    auto *client = context()->adsClient();
    if (!client) {
        m_open = false;
        refresh();
        return;
    }

    if (auto *ac = context()->accessController()) {
        live(connect(ac, &AccessController::roleChanged, this, [this](AccessRole) { refresh(); }));
        live(connect(ac, &AccessController::policyChanged, this, [this]() { refresh(); }));
    }
    live(connect(m_host, &QLineEdit::textChanged, this, &AdsConfigCardWidget::saveEndpointOverride));
    live(connect(m_port, qOverload<int>(&QSpinBox::valueChanged), this, &AdsConfigCardWidget::saveEndpointOverride));
    live(connect(m_targetNetId, &QLineEdit::textChanged, this, &AdsConfigCardWidget::saveEndpointOverride));
    live(connect(m_amsPort, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
        saveEndpointOverride();
        updateDeviceBadge();
    }));

    live(connect(client, &IPointSession::statusChanged, this,
                 [this](const QString &source, bool connected, const QString &status) {
                     if (source != id())
                         return;
                     m_status->setText(status);
                     m_status->setToolTip(status);
                     refresh();
                     if (connected)
                         m_errorNotice.clear();
                 }));
    live(connect(client, &IPointSession::errorOccurred, this,
                 [this, client](const QString &source, const QString &reason) {
                     if (source != id())
                         return;
                     if (client->connected(id())) {
                         if (context() && m_errorNotice.shouldShow(reason, 4000))
                             context()->notify(text("title"), reason, NotifyType::Error, 4000);
                         return;
                     }
                     showFailure(reason);
                 }));
    live(connect(client, &AdsClient::deviceInfoChanged, this,
                 [this](const QString &source, const QString &summary) {
                     if (source != id())
                         return;
                     m_fullDeviceSummary = summary;
                     updateDeviceBadge();
                 }));

    loadEndpointOverride();
    updateDeviceBadge();
    if (context()->isSelfCheck()) {
        m_open = false;
        refresh();
        return;
    }
    const QJsonObject props = effectiveProperties(false);
    QString error;
    if (!Ads::config(props, &error)) {
        m_open = false;
        showFailure(error);
        refresh();
        return;
    }
    m_open = flag("autoConnect");
    client->configure(id(), props);
    refresh();
}

void AdsConfigCardWidget::onDetached()
{
    if (context() && context()->adsClient())
        context()->adsClient()->remove(id());
    m_open = false;
    m_fullDeviceSummary.clear();
    updateDeviceBadge();
    refresh();
}

void AdsConfigCardWidget::toggle()
{
    if (!context() || context()->isSelfCheck() || !context()->adsClient())
        return;
    auto *client = context()->adsClient();
    if (m_open) {
        m_open = false;
        client->close(id());
    } else {
        const QJsonObject props = effectiveProperties(true);
        QString error;
        if (!Ads::config(props, &error)) {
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

void AdsConfigCardWidget::showFailure(const QString &reason)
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

} // namespace fhmi
