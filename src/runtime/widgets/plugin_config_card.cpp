#include "runtime/widgets/plugin_config_card.h"

#include "comm/plugin/provider_host.h"
#include "core/sidecar_plugin.h"
#include "runtime/access_control.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/display_widgets.h"

#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QScopedValueRollback>
#include <QtGui/QPainter>
#include <QtGui/QResizeEvent>
#include <QtWidgets/QGridLayout>

namespace fhmi {

PluginConfigCardWidget::PluginConfigCardWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    m_layout = new QGridLayout(this);
    m_layout->setContentsMargins(12, 8, 12, 8);
    m_layout->setSpacing(4);
    m_layout->setSizeConstraint(QLayout::SetNoConstraint);

    m_title = new FluentQt::StrongBodyLabel(this);

    m_pluginBadge = new FluentQt::CaptionLabel(this);
    m_pluginBadge->setObjectName(QStringLiteral("pluginBadge"));
    m_pluginBadge->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_pluginBadge->setWordWrap(false);
    fluentToolTip(m_pluginBadge);

    m_stateBadge = new FluentQt::CaptionLabel(tr("未连接"), this);
    m_stateBadge->setObjectName(QStringLiteral("pluginStateBadge"));
    m_stateBadge->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    fluentToolTip(m_stateBadge);

    m_endpointLabel = new FluentQt::CaptionLabel(tr("设备端点"), this);
    m_endpoint = new FluentQt::LineEdit(this);
    m_endpoint->setObjectName(QStringLiteral("pluginEndpoint"));

    m_status = new FluentQt::CaptionLabel(tr("协议插件未连接"), this);
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_status->setWordWrap(false);
    m_status->setObjectName(QStringLiteral("pluginStatus"));
    fluentToolTip(m_status);

    m_button = new FluentQt::PrimaryPushButton(tr("连接"), this);
    m_button->setMinimumWidth(96);
    m_button->setObjectName(QStringLiteral("pluginConnectButton"));
    connect(m_button, &QPushButton::clicked, this, &PluginConfigCardWidget::toggle);

    refresh();
    updateMinimumHeight();
}

PluginConfigCardWidget::~PluginConfigCardWidget()
{
    detach();
}

void PluginConfigCardWidget::updatePluginBadge()
{
    const QString pluginId = text("pluginId").trimmed();
    if (pluginId.isEmpty()) {
        m_pluginBadge->setText(tr("未选择插件"));
        m_pluginBadge->setToolTip(QString());
        return;
    }
    const auto info = SidecarPluginRegistry::instance().findPlugin(pluginId);
    if (info) {
        QString tierTag;
        if (info->sourceTier == QLatin1String("project"))
            tierTag = tr("[工程插件]");
        else if (info->sourceTier == QLatin1String("bundled"))
            tierTag = tr("[内置]");
        else if (info->sourceTier == QLatin1String("user"))
            tierTag = tr("[用户]");
        QString label = info->name.isEmpty() ? pluginId : (info->name + QStringLiteral(" (") + pluginId + QLatin1Char(')'));
        if (!tierTag.isEmpty())
            label = tierTag + QLatin1Char(' ') + label;
        m_pluginBadge->setText(label);
        m_pluginBadge->setToolTip(label);
    } else {
        const QString label = tr("缺失插件 · %1").arg(pluginId);
        m_pluginBadge->setText(label);
        m_pluginBadge->setToolTip(label);
    }
}

void PluginConfigCardWidget::updateStateBadge(const QString &state, const QString &detail)
{
    QString textLabel = tr("未连接");
    if (state == QLatin1String("connected"))
        textLabel = tr("已连接");
    else if (state == QLatin1String("connecting"))
        textLabel = tr("连接中");
    else if (state == QLatin1String("missing_plugin"))
        textLabel = tr("缺失插件");
    else if (state == QLatin1String("crashed"))
        textLabel = tr("进程异常");
    else if (state == QLatin1String("circuit_open"))
        textLabel = tr("已熔断");

    m_stateBadge->setText(textLabel);
    m_stateBadge->setToolTip(detail);
    if (state == QLatin1String("circuit_open") || state == QLatin1String("missing_plugin")) {
        m_open = false;
        refresh();
    }
}

void PluginConfigCardWidget::apply()
{
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
    m_title->setText(text("title"));
    m_endpoint->setText(text("endpoint"));
    updatePluginBadge();
    refresh();
}

bool PluginConfigCardWidget::isConfigLocked() const
{
    return context() && context()->accessController() && context()->accessController()->isConnectionConfigLocked();
}

void PluginConfigCardWidget::loadEndpointOverride()
{
    if (!context() || !context()->runtimePolicy().deployment.persistLocalEndpoints)
        return;
    const QJsonObject ov = EndpointOverrides::loadCardOverride(EndpointOverrides::deploymentKey(context()), id());
    if (ov.isEmpty())
        return;
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
    if (ov.contains(QStringLiteral("endpoint")))
        m_endpoint->setText(ov.value(QStringLiteral("endpoint")).toString().trimmed());
}

void PluginConfigCardWidget::saveEndpointOverride()
{
    if (m_applyingOverride || isConfigLocked() || !context() || !context()->isActive() || context()->isSelfCheck() ||
        !context()->runtimePolicy().deployment.persistLocalEndpoints)
        return;
    const QString endpointText = m_endpoint->text().trimmed();
    QJsonObject diff;
    if (endpointText != text("endpoint").trimmed())
        diff.insert(QStringLiteral("endpoint"), endpointText);
    const QString key = EndpointOverrides::deploymentKey(context());
    if (diff.isEmpty() && EndpointOverrides::loadCardOverride(key, id()).isEmpty())
        return;
    EndpointOverrides::saveCardOverride(key, id(), diff);
}

QJsonObject PluginConfigCardWidget::effectiveProperties(bool forToggle) const
{
    QJsonObject props = meta().defaultProperties();
    for (auto it = properties().begin(); it != properties().end(); ++it)
        props.insert(it.key(), it.value());
    props.insert(QStringLiteral("endpoint"), m_endpoint->text().trimmed());
    if (forToggle)
        props.insert(QStringLiteral("autoConnect"), false);
    return props;
}

void PluginConfigCardWidget::refresh()
{
    const bool editable = !m_open && !isConfigLocked();
    m_endpoint->setEnabled(editable);
    m_button->setText(m_open ? tr("断开") : tr("连接"));
    m_button->setEnabled(isLive());
}

void PluginConfigCardWidget::resizeEvent(QResizeEvent *event)
{
    HmiWidget::resizeEvent(event);
    updateMinimumHeight();
}

void PluginConfigCardWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool dark = isDarkTheme();
    painter.setPen(dark ? QColor(255, 255, 255, 20) : QColor(0, 0, 0, 18));
    painter.setBrush(dark ? QColor(255, 255, 255, 13) : QColor(255, 255, 255, 200));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
}

void PluginConfigCardWidget::arrangeForWidth(int width)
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
        m_layout->addWidget(m_pluginBadge, 0, 1);
        m_layout->addWidget(m_stateBadge, 0, 2);

        m_layout->addWidget(m_endpointLabel, 1, 0);
        m_layout->addWidget(m_status, 1, 1, 1, 2);

        m_layout->addWidget(m_endpoint, 2, 0, 1, 2);
        m_layout->addWidget(m_button, 2, 2);

        m_layout->setColumnStretch(1, 1);
        m_layout->setRowStretch(3, 1);
    } else {
        m_layout->addWidget(m_title, 0, 0, 1, 2);
        m_layout->addWidget(m_stateBadge, 0, 2);

        m_layout->addWidget(m_pluginBadge, 1, 0, 1, 3);

        m_layout->addWidget(m_endpointLabel, 2, 0);
        m_layout->addWidget(m_endpoint, 2, 1, 1, 2);

        m_layout->addWidget(m_status, 3, 0, 1, 2);
        m_layout->addWidget(m_button, 3, 2);

        m_layout->setColumnStretch(1, 1);
        m_layout->setRowStretch(4, 1);
    }
}

void PluginConfigCardWidget::onAttached()
{
    auto *host = context()->providerHost();
    if (!host) {
        m_open = false;
        refresh();
        return;
    }

    if (auto *ac = context()->accessController()) {
        live(connect(ac, &AccessController::roleChanged, this, [this](AccessRole) { refresh(); }));
        live(connect(ac, &AccessController::policyChanged, this, [this]() { refresh(); }));
    }
    live(connect(m_endpoint, &QLineEdit::editingFinished, this, &PluginConfigCardWidget::saveEndpointOverride));

    live(connect(host, &IPointSession::statusChanged, this,
                 [this](const QString &source, bool connected, const QString &status) {
                     if (source != id())
                         return;
                     m_status->setText(status);
                     m_status->setToolTip(status);
                     refresh();
                     if (connected)
                         m_errorNotice.clear();
                 }));
    live(connect(host, &IPointSession::errorOccurred, this,
                 [this](const QString &source, const QString &reason) {
                     if (source == id())
                         showFailure(reason);
                 }));
    live(connect(host, &ProviderHost::runtimeStateChanged, this,
                 [this](const QString &source, const QString &state, const QString &detail) {
                     if (source == id())
                         updateStateBadge(state, detail);
                 }));

    loadEndpointOverride();
    updatePluginBadge();
    if (context()->isSelfCheck()) {
        m_open = false;
        refresh();
        return;
    }

    QJsonObject props = effectiveProperties(false);
    QString error;
    if (!SidecarPlugin::config(props, &error)) {
        m_open = false;
        updateStateBadge(QStringLiteral("missing_plugin"), error);
        showFailure(error);
        refresh();
        return;
    }
    bool allowAutoConnect = flag("autoConnect");
    bool blockedProjectAutoConnect = false;
    if (allowAutoConnect) {
        const QString pluginId = props.value(QStringLiteral("pluginId")).toString().trimmed();
        const auto found = SidecarPluginRegistry::instance().findPlugin(pluginId);
        if (found && found->sourceTier == QLatin1String("project")) {
            const QString deployDir = context()->deploymentDir();
            const bool hasBundledProject =
                !deployDir.isEmpty() &&
                (QFileInfo(QDir(deployDir).filePath(QStringLiteral("project.uidpk"))).isFile() ||
                 QFileInfo(QDir(deployDir).filePath(QStringLiteral("project.uidp"))).isFile());
            const bool isExportedStandaloneRuntime =
                hasBundledProject &&
                QCoreApplication::applicationName() != QLatin1String("FluentHMI Studio");
            if (!isExportedStandaloneRuntime) {
                allowAutoConnect = false;
                blockedProjectAutoConnect = true;
                props.insert(QStringLiteral("autoConnect"), false);
            }
        }
    }
    m_open = allowAutoConnect;
    host->configure(id(), props);
    updateStateBadge(host->runtimeState(id()));
    if (blockedProjectAutoConnect && host->runtimeState(id()) != QLatin1String("missing_plugin")) {
        const QString msg = tr("工程内插件待确认 · 请点击连接手动启动");
        m_status->setText(msg);
        m_status->setToolTip(msg);
    }
    refresh();
}

void PluginConfigCardWidget::onDetached()
{
    if (context() && context()->providerHost())
        context()->providerHost()->remove(id());
    m_open = false;
    refresh();
}

void PluginConfigCardWidget::toggle()
{
    if (!context() || context()->isSelfCheck() || !context()->providerHost())
        return;
    auto *host = context()->providerHost();
    if (m_open) {
        m_open = false;
        host->close(id());
    } else {
        const QJsonObject props = effectiveProperties(true);
        QString error;
        if (!SidecarPlugin::config(props, &error)) {
            showFailure(error);
            return;
        }
        saveEndpointOverride();
        host->configure(id(), props);
        updatePluginBadge();
        m_open = true;
        host->open(id());
    }
    refresh();
}

void PluginConfigCardWidget::showFailure(const QString &reason)
{
    if (!flag("autoReconnect")) {
        m_open = false;
        refresh();
    }
    m_status->setText(reason.isEmpty() ? tr("连接失败") : reason);
    m_status->setToolTip(reason);
    if (context() && m_errorNotice.shouldShow(reason, 4000))
        context()->notify(text("title"), reason, NotifyType::Error, 4000);
}

} // namespace fhmi
