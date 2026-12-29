#include "runtime/widgets/scpi_config_card.h"

#include "comm/scpi/scpi_client.h"
#include "comm/serial_link.h"
#include "core/scpi.h"
#include "runtime/access_control.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/display_widgets.h"

#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>

#include <QtCore/QScopedValueRollback>
#include <QtCore/QSignalBlocker>
#include <QtGui/QPainter>
#include <QtGui/QResizeEvent>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>

#include <algorithm>

namespace fhmi {

ScpiConfigCardWidget::ScpiConfigCardWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    m_layout = new QGridLayout(this);
    m_layout->setContentsMargins(12, 8, 12, 8);
    m_layout->setSpacing(4);
    m_layout->setSizeConstraint(QLayout::SetNoConstraint);

    m_title = new FluentQt::StrongBodyLabel(this);

    m_idnBadge = new FluentQt::CaptionLabel(this);
    m_idnBadge->setObjectName(QStringLiteral("scpiIdnBadge"));
    m_idnBadge->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_idnBadge->setWordWrap(false);
    m_idnBadge->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    fluentToolTip(m_idnBadge);

    m_transportLabel = new FluentQt::CaptionLabel(tr("传输方式"), this);
    m_transport = new FluentQt::ComboBox(this);
    m_transport->setObjectName(QStringLiteral("scpiTransport"));
    m_transport->addItems(Scpi::transports());

    m_hostLabel = new FluentQt::CaptionLabel(tr("地址"), this);
    m_host = new FluentQt::LineEdit(this);
    m_host->setObjectName(QStringLiteral("scpiHost"));

    m_portLabel = new FluentQt::CaptionLabel(tr("端口"), this);
    m_port = new FluentQt::SpinBox(this);
    m_port->setRange(1, 65535);
    m_port->setObjectName(QStringLiteral("scpiPort"));

    m_serialLabel = new FluentQt::CaptionLabel(tr("串口名"), this);
    m_serialRow = new QWidget(this);
    auto *serialLayout = new QHBoxLayout(m_serialRow);
    serialLayout->setContentsMargins(0, 0, 0, 0);
    serialLayout->setSpacing(4);
    m_serialPort = new FluentQt::ComboBox(m_serialRow);
    m_serialPort->setObjectName(QStringLiteral("scpiSerialPort"));
    m_serialPort->setPlaceholderText(tr("选择串口"));
    m_refreshPorts = new FluentQt::ToolButton(m_serialRow);
    m_refreshPorts->setIcon(FluentQt::icon(FluentQt::FluentIcon::Sync));
    fluentToolTip(m_refreshPorts, tr("搜索串口"));
    keepSquareBeside(m_refreshPorts, m_serialPort);
    serialLayout->addWidget(m_serialPort, 1);
    serialLayout->addWidget(m_refreshPorts);

    m_baudLabel = new FluentQt::CaptionLabel(tr("波特率"), this);
    m_baudRate = new FluentQt::SpinBox(this);
    m_baudRate->setRange(300, 4000000);
    m_baudRate->setObjectName(QStringLiteral("scpiBaudRate"));

    m_status = new FluentQt::CaptionLabel(tr("SCPI 未连接"), this);
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_status->setWordWrap(false);
    m_status->setObjectName(QStringLiteral("scpiStatus"));
    fluentToolTip(m_status);

    m_button = new FluentQt::PrimaryPushButton(tr("连接"), this);
    m_button->setMinimumWidth(96);
    m_button->setObjectName(QStringLiteral("scpiConnectButton"));

    connect(m_button, &QPushButton::clicked, this, &ScpiConfigCardWidget::toggle);
    connect(m_refreshPorts, &QToolButton::clicked, this, &ScpiConfigCardWidget::refreshSerialPorts);
    connect(m_transport, &FluentQt::ComboBox::currentIndexChanged, this, [this](int) {
        refresh();
        arrangeForWidth(width());
        updateMinimumHeight();
    });

    refreshSerialPorts();
    refresh();
    updateMinimumHeight();
}

ScpiConfigCardWidget::~ScpiConfigCardWidget()
{
    detach();
}

bool ScpiConfigCardWidget::isSerialTransport() const
{
    return m_transport->currentText() == Scpi::TransportSerial;
}

void ScpiConfigCardWidget::refreshSerialPorts()
{
    const QSignalBlocker block(m_serialPort);
    const QString prevData = m_serialPort->currentData().toString().trimmed();
    const QString prev = prevData.isEmpty() ? m_serialPort->currentText().trimmed() : prevData;
    m_serialPort->clear();
    const QStringList ports = SerialLink::availablePorts();
    for (const QString &port : ports)
        m_serialPort->addItem(SerialLink::portLabel(port), QIcon(), port);
    if (!prev.isEmpty()) {
        int idx = m_serialPort->findData(prev);
        if (idx < 0)
            idx = m_serialPort->findText(prev);
        if (idx < 0) {
            m_serialPort->addItem(prev, QIcon(), prev);
            idx = m_serialPort->count() - 1;
        }
        m_serialPort->setCurrentIndex(idx);
    } else if (m_serialPort->count() > 0) {
        m_serialPort->setCurrentIndex(0);
    }
}

void ScpiConfigCardWidget::apply()
{
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
    const QSignalBlocker blockTransport(m_transport);
    const QSignalBlocker blockPort(m_serialPort);

    m_title->setText(text("title"));
    const int tIdx = m_transport->findText(text("transport"));
    m_transport->setCurrentIndex(tIdx >= 0 ? tIdx : 0);
    m_host->setText(text("host"));
    m_port->setValue(std::clamp(integer("port"), 1, 65535));
    m_baudRate->setValue(std::clamp(integer("baudRate"), 300, 4000000));

    const QString portName = text("portName").trimmed();
    if (!portName.isEmpty()) {
        int pIdx = m_serialPort->findData(portName);
        if (pIdx < 0) {
            m_serialPort->addItem(portName, QIcon(), portName);
            pIdx = m_serialPort->count() - 1;
        }
        m_serialPort->setCurrentIndex(pIdx);
    }

    refresh();
    arrangeForWidth(width());
    updateMinimumHeight();
}

bool ScpiConfigCardWidget::isConfigLocked() const
{
    return context() && context()->accessController() && context()->accessController()->isConnectionConfigLocked();
}

void ScpiConfigCardWidget::loadEndpointOverride()
{
    if (!context() || !context()->runtimePolicy().deployment.persistLocalEndpoints)
        return;
    const QJsonObject ov = EndpointOverrides::loadCardOverride(EndpointOverrides::deploymentKey(context()), id());
    if (ov.isEmpty())
        return;
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
    const QSignalBlocker blockTransport(m_transport);
    const QSignalBlocker blockPort(m_serialPort);

    if (ov.contains(QStringLiteral("transport"))) {
        const int idx = m_transport->findText(ov.value(QStringLiteral("transport")).toString());
        if (idx >= 0)
            m_transport->setCurrentIndex(idx);
    }
    if (ov.contains(QStringLiteral("host")))
        m_host->setText(ov.value(QStringLiteral("host")).toString().trimmed());
    if (ov.contains(QStringLiteral("port"))) {
        const int port = ov.value(QStringLiteral("port")).toInt(m_port->value());
        if (port >= 1 && port <= 65535)
            m_port->setValue(port);
    }
    if (ov.contains(QStringLiteral("portName"))) {
        const QString portName = ov.value(QStringLiteral("portName")).toString().trimmed();
        if (!portName.isEmpty()) {
            int pIdx = m_serialPort->findData(portName);
            if (pIdx < 0) {
                m_serialPort->addItem(portName, QIcon(), portName);
                pIdx = m_serialPort->count() - 1;
            }
            m_serialPort->setCurrentIndex(pIdx);
        }
    }
    if (ov.contains(QStringLiteral("baudRate")))
        m_baudRate->setValue(std::clamp(ov.value(QStringLiteral("baudRate")).toInt(m_baudRate->value()), 300, 4000000));
}

void ScpiConfigCardWidget::saveEndpointOverride()
{
    if (m_applyingOverride || isConfigLocked() || !context() || !context()->isActive() || context()->isSelfCheck() ||
        !context()->runtimePolicy().deployment.persistLocalEndpoints)
        return;
    const QString selectedPort =
        m_serialPort->currentData().toString().isEmpty() ? m_serialPort->currentText().trimmed()
                                                         : m_serialPort->currentData().toString().trimmed();
    const QJsonObject current{
        {QStringLiteral("transport"), m_transport->currentText()},
        {QStringLiteral("host"), m_host->text().trimmed()},
        {QStringLiteral("port"), m_port->value()},
        {QStringLiteral("portName"), selectedPort},
        {QStringLiteral("baudRate"), m_baudRate->value()},
    };
    const QJsonObject defaults{
        {QStringLiteral("transport"), text("transport")},
        {QStringLiteral("host"), text("host").trimmed()},
        {QStringLiteral("port"), integer("port")},
        {QStringLiteral("portName"), text("portName").trimmed()},
        {QStringLiteral("baudRate"), integer("baudRate")},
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

QJsonObject ScpiConfigCardWidget::effectiveProperties(bool forToggle) const
{
    QJsonObject props = meta().defaultProperties();
    for (auto it = properties().begin(); it != properties().end(); ++it)
        props.insert(it.key(), it.value());
    props.insert(QStringLiteral("transport"), m_transport->currentText());
    props.insert(QStringLiteral("host"), m_host->text().trimmed());
    props.insert(QStringLiteral("port"), m_port->value());
    const QString selectedPort =
        m_serialPort->currentData().toString().isEmpty() ? m_serialPort->currentText().trimmed()
                                                         : m_serialPort->currentData().toString().trimmed();
    props.insert(QStringLiteral("portName"), selectedPort);
    props.insert(QStringLiteral("baudRate"), m_baudRate->value());
    if (forToggle)
        props.insert(QStringLiteral("autoConnect"), false);
    return props;
}

void ScpiConfigCardWidget::refresh()
{
    const bool editable = !m_open && !isConfigLocked();
    const bool serial = isSerialTransport();

    m_transport->setEnabled(editable);

    m_hostLabel->setVisible(!serial);
    m_host->setVisible(!serial);
    m_portLabel->setVisible(!serial);
    m_port->setVisible(!serial);
    m_host->setEnabled(editable && !serial);
    m_port->setEnabled(editable && !serial);

    m_serialLabel->setVisible(serial);
    m_serialRow->setVisible(serial);
    m_baudLabel->setVisible(serial);
    m_baudRate->setVisible(serial);
    m_serialPort->setEnabled(editable && serial);
    m_refreshPorts->setEnabled(editable && serial);
    m_baudRate->setEnabled(editable && serial);

    m_button->setText(m_open ? tr("断开") : tr("连接"));
    m_button->setEnabled(isLive());
}

void ScpiConfigCardWidget::resizeEvent(QResizeEvent *event)
{
    HmiWidget::resizeEvent(event);
    updateMinimumHeight();
    updateIdnBadge();
}

void ScpiConfigCardWidget::updateIdnBadge()
{
    if (!m_idnBadge)
        return;
    if (m_fullIdentity.isEmpty()) {
        m_idnBadge->clear();
        m_idnBadge->setToolTip(QString());
        return;
    }
    const int avail = m_idnBadge->width() > 24 ? m_idnBadge->width() : std::max(120, width() - 160);
    m_idnBadge->setText(m_idnBadge->fontMetrics().elidedText(m_fullIdentity, Qt::ElideRight, avail));
    m_idnBadge->setToolTip(m_fullIdentity);
}

void ScpiConfigCardWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool dark = isDarkTheme();
    painter.setPen(dark ? QColor(255, 255, 255, 20) : QColor(0, 0, 0, 18));
    painter.setBrush(dark ? QColor(255, 255, 255, 13) : QColor(255, 255, 255, 200));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
}

void ScpiConfigCardWidget::arrangeForWidth(int width)
{
    while (auto *item = m_layout->takeAt(0))
        delete item;
    for (int i = 0; i < 6; ++i) {
        m_layout->setColumnStretch(i, 0);
        m_layout->setRowStretch(i, 0);
    }

    const bool wide = width >= 760;
    const bool serial = isSerialTransport();

    if (wide) {
        m_layout->addWidget(m_title, 0, 0);
        m_layout->addWidget(m_idnBadge, 0, 1, 1, 2);
        m_layout->addWidget(m_status, 0, 3);

        m_layout->addWidget(m_transportLabel, 1, 0);
        if (serial) {
            m_layout->addWidget(m_serialLabel, 1, 1);
            m_layout->addWidget(m_baudLabel, 1, 2);
            m_layout->addWidget(m_transport, 2, 0);
            m_layout->addWidget(m_serialRow, 2, 1);
            m_layout->addWidget(m_baudRate, 2, 2);
        } else {
            m_layout->addWidget(m_hostLabel, 1, 1);
            m_layout->addWidget(m_portLabel, 1, 2);
            m_layout->addWidget(m_transport, 2, 0);
            m_layout->addWidget(m_host, 2, 1);
            m_layout->addWidget(m_port, 2, 2);
        }
        m_layout->addWidget(m_button, 2, 3);

        m_layout->setColumnStretch(1, 1);
        m_layout->setRowStretch(3, 1);
    } else {
        m_layout->addWidget(m_title, 0, 0, 1, 2);
        m_layout->addWidget(m_idnBadge, 0, 2, 1, 2);

        m_layout->addWidget(m_transportLabel, 1, 0);
        m_layout->addWidget(m_transport, 1, 1, 1, 3);

        if (serial) {
            m_layout->addWidget(m_serialLabel, 2, 0);
            m_layout->addWidget(m_serialRow, 2, 1, 1, 3);
            m_layout->addWidget(m_baudLabel, 3, 0);
            m_layout->addWidget(m_baudRate, 3, 1, 1, 3);
        } else {
            m_layout->addWidget(m_hostLabel, 2, 0);
            m_layout->addWidget(m_host, 2, 1, 1, 3);
            m_layout->addWidget(m_portLabel, 3, 0);
            m_layout->addWidget(m_port, 3, 1, 1, 3);
        }

        m_layout->addWidget(m_status, 4, 0, 1, 3);
        m_layout->addWidget(m_button, 4, 3);

        m_layout->setColumnStretch(1, 1);
        m_layout->setColumnStretch(2, 2);
        m_layout->setColumnStretch(3, 1);
        m_layout->setRowStretch(5, 1);
    }
    updateIdnBadge();
}

void ScpiConfigCardWidget::onAttached()
{
    auto *client = context()->scpiClient();
    if (!client) {
        m_open = false;
        refresh();
        return;
    }

    if (auto *ac = context()->accessController()) {
        live(connect(ac, &AccessController::roleChanged, this, [this](AccessRole) { refresh(); }));
        live(connect(ac, &AccessController::policyChanged, this, [this]() { refresh(); }));
    }
    live(connect(m_transport, &FluentQt::ComboBox::currentIndexChanged, this,
                 &ScpiConfigCardWidget::saveEndpointOverride));
    live(connect(m_host, &QLineEdit::textChanged, this, &ScpiConfigCardWidget::saveEndpointOverride));
    live(connect(m_port, qOverload<int>(&QSpinBox::valueChanged), this, &ScpiConfigCardWidget::saveEndpointOverride));
    live(connect(m_serialPort, &FluentQt::ComboBox::currentIndexChanged, this,
                 &ScpiConfigCardWidget::saveEndpointOverride));
    live(connect(m_baudRate, qOverload<int>(&QSpinBox::valueChanged), this,
                 &ScpiConfigCardWidget::saveEndpointOverride));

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
                 [this](const QString &source, const QString &reason) {
                     if (source == id())
                         showFailure(reason);
                 }));
    live(connect(client, &ScpiClient::identityChanged, this,
                 [this](const QString &source, const QString &identity) {
                     if (source != id())
                         return;
                     m_fullIdentity = identity;
                     updateIdnBadge();
                 }));

    loadEndpointOverride();
    refresh();
    arrangeForWidth(width());
    updateMinimumHeight();

    if (context()->isSelfCheck()) {
        m_open = false;
        refresh();
        return;
    }
    const QJsonObject props = effectiveProperties(false);
    QString error;
    if (!Scpi::config(props, &error)) {
        m_open = false;
        showFailure(error);
        refresh();
        return;
    }
    m_open = flag("autoConnect");
    client->configure(id(), props);
    refresh();
}

void ScpiConfigCardWidget::onDetached()
{
    if (context() && context()->scpiClient())
        context()->scpiClient()->remove(id());
    m_open = false;
    m_fullIdentity.clear();
    updateIdnBadge();
    refresh();
}

void ScpiConfigCardWidget::toggle()
{
    if (!context() || context()->isSelfCheck() || !context()->scpiClient())
        return;
    auto *client = context()->scpiClient();
    if (m_open) {
        m_open = false;
        client->close(id());
    } else {
        const QJsonObject props = effectiveProperties(true);
        QString error;
        if (!Scpi::config(props, &error)) {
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

void ScpiConfigCardWidget::showFailure(const QString &reason)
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
