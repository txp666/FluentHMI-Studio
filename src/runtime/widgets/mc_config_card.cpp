#include "runtime/widgets/mc_config_card.h"

#include "comm/mc/mc_client.h"
#include "core/mc_protocol.h"
#include "runtime/access_control.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/display_widgets.h"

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

#include <algorithm>

namespace fhmi {

McConfigCardWidget::McConfigCardWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    m_layout = new QGridLayout(this);
    m_layout->setContentsMargins(12, 8, 12, 8);
    m_layout->setSpacing(4);
    m_layout->setSizeConstraint(QLayout::SetNoConstraint);

    m_title = new FluentQt::StrongBodyLabel(this);

    m_stationBadge = new FluentQt::CaptionLabel(this);
    m_stationBadge->setObjectName(QStringLiteral("mcStationBadge"));
    m_stationBadge->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    fluentToolTip(m_stationBadge);

    m_hostLabel = new FluentQt::CaptionLabel(tr("地址"), this);
    m_host = new FluentQt::LineEdit(this);
    m_host->setObjectName(QStringLiteral("mcHost"));

    m_portLabel = new FluentQt::CaptionLabel(tr("端口"), this);
    m_port = new FluentQt::SpinBox(this);
    m_port->setRange(1, 65535);
    m_port->setObjectName(QStringLiteral("mcPort"));

    m_frameLabel = new FluentQt::CaptionLabel(tr("帧格式"), this);
    m_frameType = new FluentQt::ComboBox(this);
    m_frameType->setObjectName(QStringLiteral("mcFrameType"));
    m_frameType->addItems(Mc::frameTypes());

    m_status = new FluentQt::CaptionLabel(tr("三菱 MC 未连接"), this);
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_status->setWordWrap(false);
    m_status->setObjectName(QStringLiteral("mcStatus"));
    fluentToolTip(m_status);

    m_button = new FluentQt::PrimaryPushButton(tr("连接"), this);
    m_button->setMinimumWidth(96);
    m_button->setObjectName(QStringLiteral("mcConnectButton"));
    connect(m_button, &QPushButton::clicked, this, &McConfigCardWidget::toggle);

    refresh();
    updateMinimumHeight();
}

McConfigCardWidget::~McConfigCardWidget()
{
    detach();
}

void McConfigCardWidget::apply()
{
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
    const QSignalBlocker blockFrame(m_frameType);

    m_title->setText(text("title"));
    m_host->setText(text("host"));
    m_port->setValue(std::clamp(integer("port"), 1, 65535));
    const int frameIdx = m_frameType->findText(text("frameType"));
    m_frameType->setCurrentIndex(frameIdx >= 0 ? frameIdx : 0);

    const QString badge = QStringLiteral("NET %1 · PC %2 · ST %3")
                              .arg(integer("networkNo"))
                              .arg(integer("pcNo"))
                              .arg(integer("stationNo"));
    m_stationBadge->setText(badge);
    m_stationBadge->setToolTip(tr("网络号 %1 · PC 号 %2 · 站号 %3 · %4")
                                   .arg(integer("networkNo"))
                                   .arg(integer("pcNo"))
                                   .arg(integer("stationNo"))
                                   .arg(text("plcSeries")));
    refresh();
}

bool McConfigCardWidget::isConfigLocked() const
{
    return context() && context()->accessController() && context()->accessController()->isConnectionConfigLocked();
}

void McConfigCardWidget::loadEndpointOverride()
{
    if (!context() || !context()->runtimePolicy().deployment.persistLocalEndpoints)
        return;
    const QJsonObject ov = EndpointOverrides::loadCardOverride(EndpointOverrides::deploymentKey(context()), id());
    if (ov.isEmpty())
        return;
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
    const QSignalBlocker blockFrame(m_frameType);
    if (ov.contains(QStringLiteral("host")))
        m_host->setText(ov.value(QStringLiteral("host")).toString().trimmed());
    if (ov.contains(QStringLiteral("port"))) {
        const int port = ov.value(QStringLiteral("port")).toInt(m_port->value());
        if (port >= 1 && port <= 65535)
            m_port->setValue(port);
    }
    if (ov.contains(QStringLiteral("frameType"))) {
        const int idx = m_frameType->findText(ov.value(QStringLiteral("frameType")).toString());
        if (idx >= 0)
            m_frameType->setCurrentIndex(idx);
    }
}

void McConfigCardWidget::saveEndpointOverride()
{
    if (m_applyingOverride || isConfigLocked() || !context() || !context()->isActive() || context()->isSelfCheck() ||
        !context()->runtimePolicy().deployment.persistLocalEndpoints)
        return;
    const QJsonObject current{
        {QStringLiteral("host"), m_host->text().trimmed()},
        {QStringLiteral("port"), m_port->value()},
        {QStringLiteral("frameType"), m_frameType->currentText()},
    };
    const QJsonObject defaults{
        {QStringLiteral("host"), text("host").trimmed()},
        {QStringLiteral("port"), integer("port")},
        {QStringLiteral("frameType"), text("frameType")},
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

QJsonObject McConfigCardWidget::effectiveProperties(bool forToggle) const
{
    QJsonObject props = meta().defaultProperties();
    for (auto it = properties().begin(); it != properties().end(); ++it)
        props.insert(it.key(), it.value());
    props.insert(QStringLiteral("host"), m_host->text().trimmed());
    props.insert(QStringLiteral("port"), m_port->value());
    props.insert(QStringLiteral("frameType"), m_frameType->currentText());
    if (forToggle)
        props.insert(QStringLiteral("autoConnect"), false);
    return props;
}

void McConfigCardWidget::refresh()
{
    const bool editable = !m_open && !isConfigLocked();
    m_host->setEnabled(editable);
    m_port->setEnabled(editable);
    m_frameType->setEnabled(editable);
    m_button->setText(m_open ? tr("断开") : tr("连接"));
    m_button->setEnabled(isLive());
}

void McConfigCardWidget::resizeEvent(QResizeEvent *event)
{
    HmiWidget::resizeEvent(event);
    updateMinimumHeight();
}

void McConfigCardWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool dark = isDarkTheme();
    painter.setPen(dark ? QColor(255, 255, 255, 20) : QColor(0, 0, 0, 18));
    painter.setBrush(dark ? QColor(255, 255, 255, 13) : QColor(255, 255, 255, 200));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
}

void McConfigCardWidget::arrangeForWidth(int width)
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
        m_layout->addWidget(m_stationBadge, 0, 1);
        m_layout->addWidget(m_status, 0, 2, 1, 2);

        m_layout->addWidget(m_hostLabel, 1, 0);
        m_layout->addWidget(m_portLabel, 1, 1);
        m_layout->addWidget(m_frameLabel, 1, 2);

        m_layout->addWidget(m_host, 2, 0);
        m_layout->addWidget(m_port, 2, 1);
        m_layout->addWidget(m_frameType, 2, 2);
        m_layout->addWidget(m_button, 2, 3);

        m_layout->setColumnStretch(0, 1);
        m_layout->setRowStretch(3, 1);
    } else {
        m_layout->addWidget(m_title, 0, 0, 1, 2);
        m_layout->addWidget(m_stationBadge, 0, 2, 1, 2);

        m_layout->addWidget(m_hostLabel, 1, 0);
        m_layout->addWidget(m_host, 1, 1, 1, 3);

        m_layout->addWidget(m_portLabel, 2, 0);
        m_layout->addWidget(m_port, 2, 1);
        m_layout->addWidget(m_frameLabel, 2, 2);
        m_layout->addWidget(m_frameType, 2, 3);

        m_layout->addWidget(m_status, 3, 0, 1, 3);
        m_layout->addWidget(m_button, 3, 3);

        m_layout->setColumnStretch(1, 1);
        m_layout->setColumnStretch(3, 1);
        m_layout->setRowStretch(4, 1);
    }
}

void McConfigCardWidget::onAttached()
{
    auto *client = context()->mcClient();
    if (!client) {
        m_open = false;
        refresh();
        return;
    }

    if (auto *ac = context()->accessController()) {
        live(connect(ac, &AccessController::roleChanged, this, [this](AccessRole) { refresh(); }));
        live(connect(ac, &AccessController::policyChanged, this, [this]() { refresh(); }));
    }
    live(connect(m_host, &QLineEdit::textChanged, this, &McConfigCardWidget::saveEndpointOverride));
    live(connect(m_port, qOverload<int>(&QSpinBox::valueChanged), this, &McConfigCardWidget::saveEndpointOverride));
    live(connect(m_frameType, &FluentQt::ComboBox::currentIndexChanged, this,
                 &McConfigCardWidget::saveEndpointOverride));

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

    loadEndpointOverride();
    if (context()->isSelfCheck()) {
        m_open = false;
        refresh();
        return;
    }
    const QJsonObject props = effectiveProperties(false);
    QString error;
    if (!Mc::config(props, &error)) {
        m_open = false;
        showFailure(error);
        refresh();
        return;
    }
    m_open = flag("autoConnect");
    client->configure(id(), props);
    refresh();
}

void McConfigCardWidget::onDetached()
{
    if (context() && context()->mcClient())
        context()->mcClient()->remove(id());
    m_open = false;
    refresh();
}

void McConfigCardWidget::toggle()
{
    if (!context() || context()->isSelfCheck() || !context()->mcClient())
        return;
    auto *client = context()->mcClient();
    if (m_open) {
        m_open = false;
        client->close(id());
    } else {
        const QJsonObject props = effectiveProperties(true);
        QString error;
        if (!Mc::config(props, &error)) {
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

void McConfigCardWidget::showFailure(const QString &reason)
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
