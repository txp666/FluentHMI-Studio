#include "runtime/widgets/can_widgets.h"
#include "runtime/receive_frame_preview.h"
#include "comm/can/can_discovery.h"
#include "runtime/access_control.h"
#include "runtime/app_dialog.h"
#include "runtime/can_channels_view.h"
#include "runtime/can_recorder.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/widgets/can_timing_dialog.h"
#include <QtCore/QCoreApplication>
#include <QtCore/QThread>

#include "comm/can/can_diagnostics.h"
#include "comm/can/can_link.h"
#include "comm/can/pcan_api.h"
#include "comm/can/zlg_timing.h"
#include "core/can_timing.h"
#include "core/hex_utils.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"
#include "runtime/field_help.h"

#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Layout/FlowLayout.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/Menu.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>

#include <QtCore/QAbstractTableModel>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QLocale>
#include <QtCore/QSaveFile>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSignalBlocker>
#include <QtCore/QSortFilterProxyModel>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
#include <QtCore/QTimeZone>
#include <QtCore/QUrl>
#include <QtGui/QDesktopServices>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <array>
#include <deque>
#include <memory>
#include <tuple>
#include <utility>

namespace fhmi {

namespace {

FluentQt::ComboBox *comboOf(QWidget *parent, const QStringList &values)
{
    auto *combo = new FluentQt::ComboBox(parent);
    addValueItems(combo, values);
    return combo;
}

QStringList enumOptions(const WidgetMeta &meta, const char *name)
{
    const PropDef *def = meta.prop(QLatin1String(name));
    return def ? def->options : QStringList();
}

QStringList numbers(int last)
{
    QStringList out;
    for (int i = 0; i <= last; ++i) {
        out << QString::number(i);
    }
    return out;
}

// Counters with thousands separators, the same in every language.
QString count(quint64 value)
{
    return QLocale(QLocale::English, QLocale::UnitedStates).toString(qulonglong(value));
}

QString shortCanChannel(const CanLink *link, const DataSource &source)
{
    if (!source.endpoint.isEmpty())
        return source.endpoint;
    if (!link)
        return source.connectionId;

    const CanSettings &s = link->settings();
    if (s.adapter == CanAdapter::Zlg) {
        return s.deviceIndex > 0 ? QStringLiteral("#%1 CAN%2").arg(s.deviceIndex).arg(s.channelIndex)
                                 : QStringLiteral("CAN%1").arg(s.channelIndex);
    }
    const QString channel = s.channel.trimmed();
    if (s.adapter == CanAdapter::Pcan) {
        if (channel.startsWith(u"0x", Qt::CaseInsensitive)) {
            const uint handle = channel.toUInt(nullptr, 16);
            if (handle >= pcan::PCAN_USBBUS1 && handle <= pcan::PCAN_USBBUS8)
                return QStringLiteral("USB%1").arg(1 + handle - pcan::PCAN_USBBUS1);
            if (handle >= pcan::PCAN_USBBUS9 && handle <= pcan::PCAN_USBBUS16)
                return QStringLiteral("USB%1").arg(9 + handle - pcan::PCAN_USBBUS9);
        }
        return channel.isEmpty() ? CanAdapter::Pcan : channel;
    }
    if (s.adapter == CanAdapter::Virtual) {
        const bool loopback = channel.isEmpty() || channel.compare(u"loopback", Qt::CaseInsensitive) == 0;
        return loopback ? QStringLiteral("vcan") : channel;
    }
    return channel.isEmpty() ? link->description() : channel;
}

constexpr int kStatusRefreshMs = 250;
constexpr int kMonitorRefreshMs = 100;
constexpr int kMonitorFullLayoutLimit = 256;

} // namespace

// ---------------------------------------------------------------------------
// CanConfigCard
// ---------------------------------------------------------------------------

CanConfigCardWidget::CanConfigCardWidget(const WidgetMeta &meta, QWidget *parent) : LinkCardBase(meta, parent)
{
    m_parser->hide(); // a CAN link parses no bytes
    m_adapter = comboOf(this, enumOptions(meta, "defaultAdapter"));

    m_channel = new FluentQt::EditableComboBox(this);
    m_channel->setPlaceholderText(tr("选择或输入通道"));
    m_refresh = new FluentQt::ToolButton(this);
    m_refresh->setIcon(FluentQt::icon(FluentQt::FluentIcon::Sync));
    fluentToolTip(m_refresh, tr("搜索通道"));
    keepSquareBeside(m_refresh, m_channel);
    m_channelRow = row({{m_channel, 1}, {m_refresh, 0}});

    m_zlgModel = comboOf(this, enumOptions(meta, "zlgModel"));
    m_device = comboOf(this, numbers(15));
    m_zlgChannel = comboOf(this, numbers(7));
    m_zlgChannel->setObjectName(QStringLiteral("canZlgChannel"));
    // A ZLG model sits beside the adapter, its device index and channel in the channel row: in one row the three
    // would not fit a 380 px card.
    for (FluentQt::ComboBox *combo : {m_adapter, m_zlgModel}) {
        combo->setSizePolicy(QSizePolicy::Ignored, combo->sizePolicy().verticalPolicy());
    }
    m_detect = new FluentQt::ToolButton(this);
    m_detect->setIcon(FluentQt::icon(FluentQt::FluentIcon::Search));
    fluentToolTip(m_detect, tr("识别已连接设备"));
    connect(m_detect, &QToolButton::clicked, this, [this] { refreshChannels(true); });
    m_adapterRow = row({{m_adapter, 1}, {m_zlgModel, 2}, {m_detect, 0}});
    m_zlgChannelCaption = new FluentQt::CaptionLabel(QStringLiteral("CAN"), this);
    m_zlgRow = row({{new FluentQt::CaptionLabel(tr("设备"), this), 0},
                    {m_device, 1},
                    {m_zlgChannelCaption, 0},
                    {m_zlgChannel, 1}});
    // One grid row for both, so switching adapters never changes the card's height.
    m_targetRow = new QWidget(this);
    auto *targetLayout = new QHBoxLayout(m_targetRow);
    targetLayout->setContentsMargins(0, 0, 0, 0);
    m_channelRow->setParent(m_targetRow);
    m_zlgRow->setParent(m_targetRow);
    targetLayout->addWidget(m_channelRow);
    targetLayout->addWidget(m_zlgRow);
    m_targetRow->hide();

    m_bitrate = comboOf(this, enumOptions(meta, "defaultBitrate"));
    m_samplePoint = comboOf(this, enumOptions(meta, "defaultSamplePoint"));
    m_adapter->setObjectName(QStringLiteral("canAdapter"));
    m_zlgModel->setObjectName(QStringLiteral("canZlgModel"));
    m_bitrate->setObjectName(QStringLiteral("canBitrate"));
    m_samplePoint->setObjectName(QStringLiteral("canSamplePoint"));
    m_sampleCaption = new FluentQt::CaptionLabel(tr("采样点"), this);
    m_bitrateRow = row({{m_bitrate, 1}, {m_sampleCaption, 0}, {m_samplePoint, 1}});

    m_fd = new FluentQt::CheckBox(QStringLiteral("FD"), this);
    m_fd->setObjectName(QStringLiteral("canFd"));
    m_dataBitrate = comboOf(this, enumOptions(meta, "defaultDataBitrate"));
    m_dataBitrate->setObjectName(QStringLiteral("canDataBitrate"));
    m_dataSamplePoint = comboOf(this, enumOptions(meta, "defaultDataSamplePoint"));
    m_dataSamplePoint->setObjectName(QStringLiteral("canDataSamplePoint"));
    m_dataSampleCaption = new FluentQt::CaptionLabel(tr("采样点"), this);
    m_fdRow = row({{m_fd, 0}, {m_dataBitrate, 1}, {m_dataSampleCaption, 0}, {m_dataSamplePoint, 1}});
    fluentToolTip(m_connect);

    m_transport = comboOf(this, CanTransportMode::options());
    m_transport->setObjectName(QStringLiteral("canTransport"));
    m_isoTpRole = comboOf(this, IsoTpRole::options());
    m_isoTpRole->setObjectName(QStringLiteral("canIsoTpRole"));
    m_isoTpRole->setAccessibleName(tr("ISO-TP 角色"));
    m_isoTpRole->setSizePolicy(QSizePolicy::Ignored, m_isoTpRole->sizePolicy().verticalPolicy());
    m_localAddress = new FluentQt::EditableComboBox(this);
    m_localAddress->setObjectName(QStringLiteral("canLocalAddress"));
    m_localAddress->setPlaceholderText(tr("仅监听"));
    m_localAddress->setAccessibleName(tr("本地节点地址"));
    fluentToolTip(m_localAddress, tr("本地节点地址"));
    const auto nodeHex = [](quint8 address) { return QString::number(address, 16).toUpper(); };
    m_localAddress->addItem(tr("仅监听"), {}, QString());
    m_localAddress->addItem(tr("56（充电机）"), {}, nodeHex(J1939::GbChargerAddress));
    m_localAddress->addItem(tr("F4（BMS）"), {}, nodeHex(J1939::GbBmsAddress));
    m_localAddress->setSizePolicy(QSizePolicy::Ignored, m_localAddress->sizePolicy().verticalPolicy());
    connect(m_localAddress, &FluentQt::EditableComboBox::currentIndexChanged, m_localAddress,
            [addr = m_localAddress] { addr->setCursorPosition(0); });
    auto *tpHelp = createFieldHelpButton(FieldHelpTopic::CanMultiFrame, this);
    m_tpRow = row({{m_transport, 4}, {m_localAddress, 5}, {m_isoTpRole, 5}, {tpHelp, 0}});

    m_customTiming = new FluentQt::LineEdit(this);
    m_customTiming->setObjectName(QStringLiteral("canCustomTiming"));
    m_customTiming->setClearButtonEnabled(true);
    m_customTiming->setMaxLength(512);
    m_customTiming->setMinimumWidth(0);
    fluentToolTip(m_customTiming);
    m_calculate = new FluentQt::PushButton(tr("计算"), this);
    m_calculate->setObjectName(QStringLiteral("canTimingCalculatorButton"));
    auto *timingHelp = createFieldHelpButton(FieldHelpTopic::CanTiming, this);
    timingHelp->setObjectName(QStringLiteral("canTimingHelp"));
    m_customRow = row({{m_customTiming, 1}, {m_calculate, 0}, {timingHelp, 0}});

    m_hint = new FluentQt::CaptionLabel(this);
    m_hint->setObjectName(QStringLiteral("canTimingHint"));
    m_hint->setWordWrap(true);
    m_hint->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_hint->hide();

    // Only the live counters belong below the fields; error details use a notification.
    m_counters = new FluentQt::CaptionLabel(this);
    m_counters->setObjectName(QStringLiteral("canCounters"));
    m_counters->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_counters->hide();
    auto *cardLayout = static_cast<QVBoxLayout *>(layout());
    cardLayout->insertWidget(2, m_counters);

    m_channelOverview = new QWidget(this);
    m_channelOverview->setObjectName(QStringLiteral("canChannelOverview"));
    m_channelOverviewLayout = new QVBoxLayout(m_channelOverview);
    m_channelOverviewLayout->setContentsMargins(0, 0, 0, 0);
    m_channelOverviewLayout->setSpacing(4);
    m_channelOverview->hide();
    cardLayout->insertWidget(3, m_channelOverview);

    m_channelActions = new QWidget(this);
    auto *actions = new QHBoxLayout(m_channelActions);
    actions->setContentsMargins(0, 0, 0, 0);
    actions->addStretch();
    m_manage = new FluentQt::PushButton(tr("通道管理…"), m_channelActions);
    m_manage->setObjectName(QStringLiteral("canManageChannels"));
    actions->addWidget(m_manage);
    m_channelActions->hide();
    cardLayout->insertWidget(4, m_channelActions);
    m_singleButtonWidth = m_connect->minimumWidth();
    const QString singleText = m_connect->text();
    for (const auto &text : {tr("全部连接"), tr("全部断开")}) {
        m_connect->setText(text);
        m_groupButtonWidth = std::max(m_groupButtonWidth, m_connect->sizeHint().width());
    }
    m_connect->setText(singleText);

    m_statusTimer = new QTimer(this);
    m_statusTimer->setInterval(kStatusRefreshMs);
    connect(m_statusTimer, &QTimer::timeout, this, [this] {
        if (isMultiChannel())
            showChannels();
        else
            showConnection();
    });
    connect(m_adapter, &FluentQt::ComboBox::currentIndexChanged, this, [this]() {
        resetAdapterOptions(false);
        resetSamplePointOptions();
        updateAdapterUi();
        if (isLive()) {
            refreshChannels();
        }
    });
    connect(m_zlgModel, &FluentQt::ComboBox::currentIndexChanged, this, [this]() {
        resetAdapterOptions(false);
        updateAdapterUi();
    });
    connect(m_customTiming, &QLineEdit::textChanged, this, &CanConfigCardWidget::updateAdapterUi);
    connect(m_calculate, &QPushButton::clicked, this, &CanConfigCardWidget::showTimingCalculator);
    connect(m_fd, &QCheckBox::toggled, this, &CanConfigCardWidget::updateAdapterUi);
    connect(m_transport, &FluentQt::ComboBox::currentIndexChanged, this, &CanConfigCardWidget::updateAdapterUi);
    for (FluentQt::ComboBox *combo : {m_bitrate, m_samplePoint, m_dataBitrate, m_dataSamplePoint}) {
        connect(combo, &FluentQt::ComboBox::currentIndexChanged, this, &CanConfigCardWidget::updateAdapterUi);
    }
    connect(m_channel, &FluentQt::EditableComboBox::currentTextChanged, this, &CanConfigCardWidget::updateAdapterUi);
    connect(m_refresh, &QToolButton::clicked, this, [this]() { refreshChannels(true); });
}

CanConfigCardWidget::~CanConfigCardWidget()
{
    detach();
}

QWidget *CanConfigCardWidget::row(std::initializer_list<QPair<QWidget *, int>> widgets)
{
    auto *container = new QWidget(this);
    auto *layout = new QHBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    for (const auto &entry : widgets) {
        entry.first->setParent(container);
        layout->addWidget(entry.first, entry.second);
    }
    container->hide();
    return container;
}

void CanConfigCardWidget::apply()
{
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
    syncAutoConnectProperties();
    const auto configured = configuredCanChannels(properties());
    const bool changed = configured != m_configuredChannels;
    if (changed) {
        closeChannelManager();
        dropLinks();
        m_configuredChannels = configured;
        m_channels = configured;
        rebuildChannelOverview();
    }
    const QSignalBlocker adapterBlock(m_adapter), modelBlock(m_zlgModel), tpBlock(m_transport);
    m_title->setText(text("title"));
    selectValue(m_adapter, text("defaultAdapter"));
    selectValue(m_zlgModel, text("zlgModel"));
    selectValue(m_device, QString::number(std::clamp(integer("defaultDeviceIndex"), 0, 15)));
    resetAdapterOptions(true);
    resetSamplePointOptions();
    m_fd->setChecked(flag("canFd"));
    selectValue(m_dataSamplePoint, text("defaultDataSamplePoint"));
    const QString transport = text("canTransport");
    selectValue(m_transport, transport.isEmpty() ? CanTransportMode::Off : transport);
    selectValue(m_isoTpRole, text("canIsoTpRole"));
    const QString rawAddress = text("canLocalAddress").trimmed();
    const auto parsedAddress = J1939::parseNodeAddress(rawAddress);
    const int presetIndex = parsedAddress
        ? m_localAddress->findData(QString::number(*parsedAddress, 16).toUpper())
        : -1;
    if (presetIndex >= 0)
        m_localAddress->setCurrentIndex(presetIndex);
    else
        m_localAddress->setCurrentText(rawAddress);
    m_localAddress->setCursorPosition(0);
    m_customTiming->setText(text("zlgCustomTiming"));
    if (changed && isLive()) {
        createLinks();
        refreshChannels();
    }
    updatePolling();

    clearFields();
    addField(tr("适配器"), m_adapterRow);
    addField(tr("波特率"), m_bitrateRow);
    m_bitrateCaption = m_fieldLabels.last();
    addField(tr("数据域"), m_fdRow);
    m_fdCaption = m_fieldLabels.last();
    addField(tr("多帧"), m_tpRow);
    m_tpCaption = m_fieldLabels.last();
    addField(tr("自定义"), m_customRow);
    m_customTimingCaption = m_fieldLabels.last();
    // SocketCAN's command: shown only for that adapter (updateAdapterUi()).
    addField(QStringLiteral("ip link"), m_hint, true);
    m_hintCaption = m_fieldLabels.last();
    // The channel comes last so that 连接 ends its row, as on the other cards, whichever adapter hides which rows.
    addField(tr("通道"), m_targetRow);
    m_targetCaption = m_fieldLabels.last();
    m_connect->setFixedWidth(isMultiChannel() ? m_groupButtonWidth : m_singleButtonWidth);
    m_channelActions->setVisible(isMultiChannel());
    if (isMultiChannel()) {
        auto *actions = static_cast<QHBoxLayout *>(m_channelActions->layout());
        if (actions->indexOf(m_connect) < 0)
            actions->insertWidget(1, m_connect);
        m_connect->show();
    } else {
        finishFields();
        if (changed) {
            m_connect->setEnabled(true);
            setConnectedUi(false, tr("未连接"));
        }
    }
    updateAdapterUi();
}

CanSettings CanConfigCardWidget::settings() const
{
    CanSettings s;
    s.adapter = selectedValue(m_adapter);
    const QString typed = m_channel->currentText().trimmed();
    // A listed channel stores its id as data (a PCAN handle); a typed one (a pty, vcan0) is itself.
    const int index = m_channel->findText(typed);
    s.channel = index >= 0 && m_channel->itemData(index).isValid() ? m_channel->itemData(index).toString() : typed;
    // The hidden physical-channel field can still hold the last hardware selection.
    if (s.adapter == CanAdapter::Virtual && !isMultiChannel())
        s.channel.clear();
    s.zlgModel = selectedValue(m_zlgModel);
    const auto caps = CanAdapter::caps(s.adapter, s.zlgModel);
    s.deviceIndex = selectedValue(m_device).toInt();
    s.channelIndex = selectedValue(m_zlgChannel).toInt();
    s.bitrate = CanBitTiming::bitrateValue(selectedValue(m_bitrate));
    const QString sample = selectedValue(m_samplePoint);
    s.standardZlgTiming = s.adapter == CanAdapter::Zlg && sample == QStringLiteral("设备标准"); // i18n: value
    if (!s.standardZlgTiming)
        s.samplePoint = CanBitTiming::samplePointValue(sample);
    s.fd = caps.fdEnabled(m_fd->isChecked());
    s.dataBitrate = CanBitTiming::bitrateValue(selectedValue(m_dataBitrate));
    s.dataSamplePoint = CanBitTiming::samplePointValue(selectedValue(m_dataSamplePoint));
    s.brs = flag("canBrs");
    if (caps.customTiming)
        s.customTiming = (s.adapter == CanAdapter::Zlg ? m_customTiming->text() : text("customTiming")).trimmed();
    s.listenOnly = caps.listenOnly && flag("listenOnly");
    s.termination = caps.termination && flag("termination");
    s.autoRecover = caps.autoRecover && flag("autoRecover");
    s.txInitialState = text("canTxInitialState");
    s.txInitialMaxAgeMs = integer("canTxInitialMaxAge");
    s.transport = selectedValue(m_transport);
    s.isoTpPairs = text("canIsoTpPairs");
    s.isoTpRole = selectedValue(m_isoTpRole);
    s.isoTpPadding = text("canIsoTpPadding");
    if (s.isIsoTp()) {
        s.localAddress = text("canLocalAddress").trimmed();
    } else if (s.isJ1939Tp()) {
        const QString address = m_localAddress->currentText().trimmed();
        const int preset = m_localAddress->findText(address);
        s.localAddress = preset >= 0 ? m_localAddress->itemData(preset).toString() : address;
    }
    const QString configuredMode = text("canTransport");
    const int defaultInterval = CanTransportMode::defaultIntervalMs(configuredMode);
    const int interval = properties().value(QStringLiteral("canTpIntervalMs")).toInt(defaultInterval);
    s.tpIntervalMs = s.transport != configuredMode && interval == defaultInterval
        ? CanTransportMode::defaultIntervalMs(s.transport) : interval;
    return s;
}

void CanConfigCardWidget::resetAdapterOptions(bool restoreDefaults)
{
    const auto caps = CanAdapter::caps(selectedValue(m_adapter), selectedValue(m_zlgModel));
    const auto replace = [restoreDefaults](FluentQt::ComboBox *combo, const QStringList &options,
                                           const QString &configured, const QString &fallback) {
        const QString current = restoreDefaults ? configured : selectedValue(combo);
        const QSignalBlocker blocker(combo);
        combo->clear();
        addValueItems(combo, options);
        if (!selectValue(combo, current))
            selectValue(combo, fallback);
    };
    replace(m_zlgChannel, numbers(caps.channelCount > 0 ? caps.channelCount - 1 : 7),
            QString::number(integer("defaultChannel")), QStringLiteral("0"));
    replace(m_bitrate, caps.nominalBitrates.isEmpty() ? enumOptions(meta(), "defaultBitrate") : caps.nominalBitrates,
            text("defaultBitrate"), QStringLiteral("500k"));
    replace(m_dataBitrate, caps.dataBitrates.isEmpty() ? enumOptions(meta(), "defaultDataBitrate") : caps.dataBitrates,
            text("defaultDataBitrate"), QStringLiteral("2M"));
}

void CanConfigCardWidget::resetSamplePointOptions()
{
    const QSignalBlocker blocker(m_samplePoint);
    const char *field = selectedValue(m_adapter) == CanAdapter::Zlg ? "zlgSamplePoint" : "defaultSamplePoint";
    m_samplePoint->clear();
    addValueItems(m_samplePoint, enumOptions(meta(), field));
    selectValue(m_samplePoint, text(field));
}

void CanConfigCardWidget::updateAdapterUi()
{
    const CanSettings configured = settings();
    const QString &adapter = configured.adapter;
    const CanAdapterCaps caps = CanAdapter::caps(adapter, configured.zlgModel);
    const auto timing = CanAdapter::timingOverrides(adapter, configured.customTiming);
    const bool zlg = adapter == CanAdapter::Zlg;
    const bool multi = isMultiChannel();
    const bool compact = text("displayMode") == QStringLiteral("简洁"); // i18n: value
    m_channelRow->setVisible(!multi && !zlg && caps.channelList);
    if (m_targetCaption)
        m_targetCaption->setVisible(zlg || (!multi && caps.channelList));
    m_targetRow->setVisible(!multi || zlg);
    m_zlgRow->setVisible(zlg);
    m_zlgChannel->setVisible(!multi);
    m_zlgChannelCaption->setVisible(!multi);
    m_zlgModel->setVisible(zlg);
    m_detect->setVisible(zlg || (multi && adapter == CanAdapter::Pcan));
    const bool editable = !hasActiveChannel() && !isConfigLocked(); // shared settings are locked while any channel is active or config locked
    const auto showRow = [](QWidget *row, QWidget *caption, bool visible) {
        row->setVisible(visible);
        if (caption)
            caption->setVisible(visible);
    };
    const bool nominal = caps.bitrate && !timing.nominal;
    const bool data = caps.bitrate && configured.fd && !timing.data;
    showRow(m_bitrateRow, m_bitrateCaption, nominal);
    showRow(m_fdRow, m_fdCaption, caps.fd && !compact);
    showRow(m_tpRow, m_tpCaption, !compact || configured.transportEnabled());
    m_localAddress->setVisible(configured.isJ1939Tp());
    m_isoTpRole->setVisible(configured.isIsoTp());
    m_samplePoint->setVisible(caps.samplePoint);
    m_sampleCaption->setVisible(caps.samplePoint);
    m_dataBitrate->setVisible(data);
    m_dataSamplePoint->setVisible(data && caps.dataSamplePoint);
    m_dataSampleCaption->setVisible(data && caps.dataSamplePoint);
    m_refresh->setEnabled(editable && caps.channelList && !m_scanning);
    m_detect->setEnabled(editable && !m_scanning);
    for (QWidget *w : QList<QWidget *>{m_channel, m_adapter, m_zlgModel, m_device, m_zlgChannel, m_bitrate,
                                      m_samplePoint, m_fd, m_dataBitrate, m_dataSamplePoint, m_customTiming,
                                      m_transport, m_localAddress, m_isoTpRole}) {
        w->setEnabled(editable);
    }
    showRow(m_customRow, m_customTimingCaption, zlg && caps.customTiming);
    const bool socketCan = adapter == CanAdapter::SocketCan;
    QString summary;
    bool calculator = false;
    if (socketCan && !multi) {
        // The operating system uses the designer's presets through this command.
        CanSettings s = configured;
        s.bitrate = CanBitTiming::bitrateValue(text("defaultBitrate"));
        s.samplePoint = CanBitTiming::samplePointValue(text("defaultSamplePoint"));
        s.dataBitrate = CanBitTiming::bitrateValue(text("defaultDataBitrate"));
        s.dataSamplePoint = CanBitTiming::samplePointValue(text("defaultDataSamplePoint"));
        summary = CanAdapter::socketCanCommand(s.channel, s);
    } else if (zlg) {
        const QByteArray name = configured.zlgModel.toLatin1();
        if (const zlg::Model *model = zlg::findModel(name.constData(), name.size())) {
            calculator = model->family == zlg::Family::Sja1000;
            m_customTiming->setPlaceholderText(zlg::customTimingPlaceholder(*model));
            QString error;
            const auto calculated = zlg::channelTiming(*model, configured, &error);
            m_customTiming->setError(!calculated && timing.nominal);
            m_customTiming->setToolTip(error);
            if (calculator || timing.nominal || (compact && configured.fd))
                summary = calculated ? calculated->description : tr("位时序无效");
        }
    } else if (timing.nominal) {
        if (const auto custom = CanBitTiming::parseCustom(configured.customTiming)) {
            const quint32 clock = configured.fd ? 80000000 : 8000000;
            summary = QStringLiteral("%1 · %2%")
                          .arg(CanAdapter::bitrateText(custom->nominal.bitrate(clock)))
                          .arg(custom->nominal.samplePoint() * 100, 0, 'g', 5);
            if (configured.fd)
                summary += QStringLiteral(" / ") + CanAdapter::bitrateText(
                    custom->data ? custom->data->bitrate(clock) : configured.dataBitrate);
        } else {
            summary = tr("位时序无效");
        }
    }
    if (compact && configured.fd && !socketCan) {
        if (summary.isEmpty() && caps.bitrate)
            summary = CanAdapter::bitrateText(configured.bitrate) + QLatin1Char('/') +
                      CanAdapter::bitrateText(configured.dataBitrate);
        summary = summary.isEmpty() ? QStringLiteral("CAN FD") : QStringLiteral("CAN FD · ") + summary;
    }
    m_calculate->setVisible(calculator);
    m_calculate->setEnabled(editable && calculator);
    m_hint->setText(summary);
    showRow(m_hint, m_hintCaption, !summary.isEmpty());
    if (m_hintCaption) {
        if (auto *label = qobject_cast<QLabel *>(m_hintCaption.data())) {
            label->setText(socketCan ? QStringLiteral("ip link") : tr("时序"));
        }
    }
    if (!caps.supported && editable) {
        m_connect->setToolTip(tr("此系统不支持 %1 适配器").arg(adapter));
    } else {
        m_connect->setToolTip(QString());
    }
    m_channelOverview->setVisible(multi && !compact);
    if (multi)
        showChannels();
    updateMinimumHeight();
}

void CanConfigCardWidget::refreshChannels(bool announce)
{
    const QString adapter = selectedValue(m_adapter);
    if (!isMultiChannel() && hasActiveChannel())
        return;
    if (adapter == CanAdapter::Zlg && !announce)
        return; // saved device choices stay stable
    if (adapter == CanAdapter::Virtual)
        return;
    const QString current = m_channel->currentText();
    const int listed = m_channel->findText(current);
    const bool wasListed = listed >= 0 && m_channel->itemData(listed).isValid();
    const int generation = ++m_scanGeneration;
    struct Result
    {
        QList<CanChannel> channels;
        QStringList models;
        QString error;
    };
    auto result = std::make_shared<Result>();
    auto *worker = QThread::create([adapter, result] {
        if (adapter == CanAdapter::Zlg)
            result->models = CanAdapter::detectedZlgModels(&result->error);
        else
            result->channels = CanAdapter::channels(adapter, &result->error);
    });
    m_scanning = true;
    m_detect->setEnabled(false);
    m_refresh->setEnabled(false);
    if (isMultiChannel())
        showChannels();
    connect(qApp, &QCoreApplication::aboutToQuit, worker, [worker] { worker->wait(); });
    connect(worker, &QThread::finished, this, [this, adapter, current, wasListed, generation, announce, result] {
        if (generation != m_scanGeneration)
            return;
        m_scanning = false;
        if (adapter == selectedValue(m_adapter))
            m_detectedChannels = result->channels;
        updateAdapterUi();
        if (adapter != selectedValue(m_adapter) || (!isMultiChannel() && hasActiveChannel()))
            return;
        if (adapter == CanAdapter::Zlg) {
            if (!hasActiveChannel() && !result->models.isEmpty()) {
                QString model = result->models.first();
                if (result->models.size() > 1) {
                    AppDialog dialog(tr("选择 CAN 设备"), visibleWindow(this));
                    dialog.setObjectName(QStringLiteral("canDevicePicker"));
                    dialog.setPreferredSize(QSize(440, 280));
                    dialog.viewLayout()->addWidget(new FluentQt::BodyLabel(tr("检测到的型号"), &dialog));
                    auto *models = new FluentQt::ComboBox(&dialog);
                    models->addItems(result->models);
                    dialog.viewLayout()->addWidget(models);
                    model = dialog.exec() == QDialog::Accepted ? models->currentText() : QString();
                }
                if (!model.isEmpty()) {
                    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
                    selectValue(m_zlgModel, model);
                }
            }
        } else if (!isMultiChannel()) {
            const QScopedValueRollback<bool> guard(m_applyingOverride, true);
            m_channel->clear();
            for (const auto &channel : result->channels)
                m_channel->addItem(channel.label, QIcon(), channel.id);
            if (!current.isEmpty() && (!wasListed || m_channel->findText(current) >= 0))
                m_channel->setCurrentText(current);
            else
                m_channel->setCurrentText(result->channels.isEmpty() ? QString() : result->channels.first().label);
        }
        if (announce && isLive()) {
            const QString message = !result->error.isEmpty() ? result->error
                                    : adapter == CanAdapter::Zlg
                                        ? result->models.isEmpty()
                                              ? tr("未识别出具体型号，请手动选择；兼容卡可能没有型号信息")
                                              : tr("已识别型号；同型号多台设备请核对设备序号")
                                    : result->channels.isEmpty() ? tr("没有找到 %1 通道").arg(adapter)
                                                                 : QString();
            if (!message.isEmpty())
                context()->notify(tr("CAN 设备"), message, NotifyType::Info, 4000);
        }
        if (std::exchange(m_pendingAutoConnect, false) && m_attached && context() && context()->isActive() &&
            !context()->isSelfCheck() && !m_manualDisconnect) {
            attemptReconnectWithScan(false);
        }
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

void CanConfigCardWidget::showTimingCalculator()
{
    if (isConfigLocked()) {
        return;
    }
    const CanSettings current = settings();
    const QByteArray name = current.zlgModel.toLatin1();
    const auto *model = zlg::findModel(name.constData(), name.size());
    if (current.adapter != CanAdapter::Zlg || !model || model->family != zlg::Family::Sja1000 ||
        hasActiveChannel()) {
        return;
    }
    auto *dialog = new CanTimingDialog(current, visibleWindow(this));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(this, &QObject::destroyed, dialog, &QObject::deleteLater);
    connect(dialog, &QDialog::accepted, this, [this, dialog, current]() {
        if (!isConfigLocked() && selectedValue(m_adapter) == CanAdapter::Zlg &&
            selectedValue(m_zlgModel) == current.zlgModel && !hasActiveChannel()) {
            m_customTiming->setText(dialog->selectedTiming());
        }
    });
    dialog->open();
}

void CanConfigCardWidget::loadEndpointOverride()
{
    const QJsonObject ov = loadLocalEndpointOverride();
    if (ov.isEmpty()) {
        return;
    }
    const QScopedValueRollback<bool> guard(m_applyingOverride, true);
    const QSignalBlocker adapterBlock(m_adapter), modelBlock(m_zlgModel), tpBlock(m_transport);
    if (const QString adapter = ov.value(QStringLiteral("adapter")).toString(); !adapter.isEmpty()) {
        selectValue(m_adapter, adapter);
    }
    if (const QString model = ov.value(QStringLiteral("zlgModel")).toString(); !model.isEmpty()) {
        selectValue(m_zlgModel, model);
    }
    resetAdapterOptions(false);
    resetSamplePointOptions();
    if (ov.contains(QStringLiteral("deviceIndex"))) {
        selectValue(m_device, QString::number(std::clamp(ov.value(QStringLiteral("deviceIndex")).toInt(0), 0, 15)));
    }
    if (isMultiChannel()) {
        const QJsonArray arr = ov.value(QStringLiteral("channels")).toArray();
        if (!arr.isEmpty()) {
            auto edited = m_channels;
            for (const QJsonValue &entry : arr) {
                const QJsonObject item = entry.toObject();
                const QString id = item.value(QStringLiteral("id")).toString();
                for (auto &ch : edited) {
                    if (ch.id == id) {
                        if (item.contains(QStringLiteral("channel"))) {
                            ch.channel = item.value(QStringLiteral("channel")).toString();
                        }
                        if (item.contains(QStringLiteral("zlgChannel")) &&
                            !item.value(QStringLiteral("zlgChannel")).isNull()) {
                            ch.zlgChannel = item.value(QStringLiteral("zlgChannel")).toInt(ch.zlgChannel.value_or(0));
                        }
                        if (item.contains(QStringLiteral("bitrate"))) {
                            ch.bitrate = item.value(QStringLiteral("bitrate")).toString();
                        }
                        if (item.contains(QStringLiteral("canFd")) && !item.value(QStringLiteral("canFd")).isNull()) {
                            ch.canFd = item.value(QStringLiteral("canFd")).toBool(ch.canFd.value_or(false));
                        }
                        if (item.contains(QStringLiteral("dataBitrate"))) {
                            ch.dataBitrate = item.value(QStringLiteral("dataBitrate")).toString();
                        }
                        break;
                    }
                }
            }
            auto cardProperties = properties();
            cardProperties.insert(QStringLiteral("defaultAdapter"), selectedValue(m_adapter));
            cardProperties.insert(QStringLiteral("zlgModel"), selectedValue(m_zlgModel));
            if (normalizeCanChannels(edited, cardProperties).isEmpty()) {
                m_channels = std::move(edited);
            }
        }
        updateAdapterUi();
        return;
    }
    if (ov.contains(QStringLiteral("channel"))) {
        const QString ch = ov.value(QStringLiteral("channel")).toString().trimmed();
        if (!ch.isEmpty()) {
            m_channel->setCurrentText(ch);
        }
    }
    if (ov.contains(QStringLiteral("zlgChannel"))) {
        selectValue(m_zlgChannel, QString::number(std::clamp(ov.value(QStringLiteral("zlgChannel")).toInt(0), 0, 7)));
    }
    if (const QString bitrate = ov.value(QStringLiteral("bitrate")).toString(); !bitrate.isEmpty()) {
        selectValue(m_bitrate, bitrate);
    }
    if (const QString samplePoint = ov.value(QStringLiteral("samplePoint")).toString(); !samplePoint.isEmpty()) {
        selectValue(m_samplePoint, samplePoint);
    }
    if (ov.contains(QStringLiteral("fd"))) {
        m_fd->setChecked(ov.value(QStringLiteral("fd")).toBool(m_fd->isChecked()));
    }
    if (const QString dataBitrate = ov.value(QStringLiteral("dataBitrate")).toString(); !dataBitrate.isEmpty()) {
        selectValue(m_dataBitrate, dataBitrate);
    }
    if (const QString dataSamplePoint = ov.value(QStringLiteral("dataSamplePoint")).toString();
        !dataSamplePoint.isEmpty()) {
        selectValue(m_dataSamplePoint, dataSamplePoint);
    }
    if (ov.contains(QStringLiteral("customTiming"))) {
        m_customTiming->setText(ov.value(QStringLiteral("customTiming")).toString());
    }
    if (const QString transport = ov.value(QStringLiteral("transport")).toString(); !transport.isEmpty()) {
        selectValue(m_transport, transport);
    }
    if (const QString role = ov.value(QStringLiteral("isoTpRole")).toString(); !role.isEmpty()) {
        selectValue(m_isoTpRole, role);
    }
    if (ov.contains(QStringLiteral("localAddress"))) {
        m_localAddress->setCurrentText(ov.value(QStringLiteral("localAddress")).toString());
    }
    updateAdapterUi();
}

void CanConfigCardWidget::saveEndpointOverride()
{
    if (m_applyingOverride || isConfigLocked()) {
        return;
    }
    const QString adapter = selectedValue(m_adapter);
    const QString defaultAdapter = text("defaultAdapter");
    const QString defaultTransport = text("canTransport").isEmpty() ? CanTransportMode::Off : text("canTransport");
    QJsonObject current{
        {QStringLiteral("adapter"), adapter},
        {QStringLiteral("zlgModel"), selectedValue(m_zlgModel)},
        {QStringLiteral("deviceIndex"), selectedValue(m_device).toInt()},
    };
    QJsonObject defaults{
        {QStringLiteral("adapter"), defaultAdapter},
        {QStringLiteral("zlgModel"), text("zlgModel")},
        {QStringLiteral("deviceIndex"), std::clamp(integer("defaultDeviceIndex"), 0, 15)},
    };
    if (isMultiChannel()) {
        const auto channelsToJson = [](const QList<CanChannelTarget> &list) {
            QJsonArray arr;
            for (const auto &ch : list) {
                QJsonObject chObj{
                    {QStringLiteral("id"), ch.id},
                    {QStringLiteral("channel"), ch.channel},
                    {QStringLiteral("bitrate"), ch.bitrate},
                    {QStringLiteral("dataBitrate"), ch.dataBitrate},
                };
                if (ch.zlgChannel.has_value()) {
                    chObj.insert(QStringLiteral("zlgChannel"), *ch.zlgChannel);
                }
                if (ch.canFd.has_value()) {
                    chObj.insert(QStringLiteral("canFd"), *ch.canFd);
                }
                arr.append(chObj);
            }
            return arr;
        };
        current.insert(QStringLiteral("channels"), channelsToJson(m_channels));
        defaults.insert(QStringLiteral("channels"), channelsToJson(m_configuredChannels));
    } else {
        const char *sampleField = adapter == CanAdapter::Zlg ? "zlgSamplePoint" : "defaultSamplePoint";
        current.insert(QStringLiteral("channel"), m_channel->currentText().trimmed());
        current.insert(QStringLiteral("zlgChannel"), selectedValue(m_zlgChannel).toInt());
        current.insert(QStringLiteral("bitrate"), selectedValue(m_bitrate));
        current.insert(QStringLiteral("samplePoint"), selectedValue(m_samplePoint));
        current.insert(QStringLiteral("fd"), m_fd->isChecked());
        current.insert(QStringLiteral("dataBitrate"), selectedValue(m_dataBitrate));
        current.insert(QStringLiteral("dataSamplePoint"), selectedValue(m_dataSamplePoint));
        current.insert(QStringLiteral("customTiming"), m_customTiming->text().trimmed());
        current.insert(QStringLiteral("transport"), selectedValue(m_transport));
        current.insert(QStringLiteral("isoTpRole"), selectedValue(m_isoTpRole));
        current.insert(QStringLiteral("localAddress"), m_localAddress->currentText().trimmed());

        defaults.insert(QStringLiteral("channel"), QString());
        defaults.insert(QStringLiteral("zlgChannel"), integer("defaultChannel"));
        defaults.insert(QStringLiteral("bitrate"), text("defaultBitrate"));
        defaults.insert(QStringLiteral("samplePoint"), text(sampleField));
        defaults.insert(QStringLiteral("fd"), flag("canFd"));
        defaults.insert(QStringLiteral("dataBitrate"), text("defaultDataBitrate"));
        defaults.insert(QStringLiteral("dataSamplePoint"), text("defaultDataSamplePoint"));
        defaults.insert(QStringLiteral("customTiming"), text("zlgCustomTiming").trimmed());
        defaults.insert(QStringLiteral("transport"), defaultTransport);
        defaults.insert(QStringLiteral("isoTpRole"), text("canIsoTpRole"));
        defaults.insert(QStringLiteral("localAddress"), text("canLocalAddress").trimmed());
    }
    saveLocalEndpointOverride(diffEndpointOverrides(current, defaults));
}

void CanConfigCardWidget::onAttached()
{
    createLinks();
    live(connect(m_connect, &QPushButton::clicked, this, &CanConfigCardWidget::toggleConnection));
    live(connect(m_manage, &QPushButton::clicked, this, [this] {
        if (!m_channelManager)
            m_channelManager = openCanChannelsDialog(this);
    }));
    live(connect(m_adapter, &FluentQt::ComboBox::currentIndexChanged, this, &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_zlgModel, &FluentQt::ComboBox::currentIndexChanged, this,
                 &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_device, &FluentQt::ComboBox::currentIndexChanged, this, &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_zlgChannel, &FluentQt::ComboBox::currentIndexChanged, this,
                 &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_channel, &FluentQt::EditableComboBox::currentTextChanged, this,
                 &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_bitrate, &FluentQt::ComboBox::currentIndexChanged, this, &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_samplePoint, &FluentQt::ComboBox::currentIndexChanged, this,
                 &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_fd, &QCheckBox::toggled, this, &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_dataBitrate, &FluentQt::ComboBox::currentIndexChanged, this,
                 &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_dataSamplePoint, &FluentQt::ComboBox::currentIndexChanged, this,
                 &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_customTiming, &QLineEdit::textChanged, this, &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_transport, &FluentQt::ComboBox::currentIndexChanged, this,
                 &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_isoTpRole, &FluentQt::ComboBox::currentIndexChanged, this,
                 &CanConfigCardWidget::saveEndpointOverride));
    live(connect(m_localAddress, &FluentQt::EditableComboBox::currentTextChanged, this,
                 &CanConfigCardWidget::saveEndpointOverride));
    LinkCardBase::onAttached();
    loadEndpointOverride();
    if (!context()->isSelfCheck()) {
        refreshChannels();
    }
    if (isMultiChannel())
        showChannels();
}

void CanConfigCardWidget::createLinks()
{
    auto *hub = context()->hub();
    const auto id = property("fhmiWidgetId").toString();
    if (isMultiChannel()) {
        for (int row = 0; row < m_channels.size(); ++row) {
            auto *link = new CanLink(this, m_channels.at(row).id);
            m_sessions.append(ChannelSession{link, {}, false, false});
            hub->addLink(link, id);
            connect(link, &CanLink::lifecycleChanged, this, [this, link, row] {
                if (!link->isBusy() && !link->isConnected() && m_attached && !m_manualDisconnect &&
                    row < m_sessions.size() && m_sessions.at(row).desiredConnected &&
                    !m_sessions.at(row).manualDisconnect && m_autoReconnect && context() && context()->isActive()) {
                    scheduleReconnect();
                }
                updateAdapterUi();
            });
            connect(link, &CanLink::busStateChanged, this, &CanConfigCardWidget::showChannels);
            connect(link, &Link::errorOccurred, this, [this, link, row](const QString &message) {
                if (!link->isConnected()) {
                    if (row < m_sessions.size()) {
                        m_sessions[row].error = message;
                        if (!link->isBusy() && m_attached && !m_manualDisconnect &&
                            m_sessions.at(row).desiredConnected && !m_sessions.at(row).manualDisconnect &&
                            m_autoReconnect && context() && context()->isActive()) {
                            scheduleReconnect();
                        }
                    }
                    showChannels();
                }
                notifyError(tr("CAN 错误"), canChannelLabel(m_channels.at(row)) + QStringLiteral(" · ") + message);
            });
        }
        return;
    }

    m_link = new CanLink(this);
    hub->addLink(m_link, id);
    connect(m_link, &Link::connectedChanged, this, [this](bool connected) {
        setFieldsEnabled(!connected);
        if (connected) {
            cancelReconnect();
            m_statusTimer->start();
        } else {
            m_statusTimer->stop();
            if (m_attached && !m_manualDisconnect && m_autoReconnect && context() && context()->isActive()) {
                scheduleReconnect();
            }
            if (isReconnectPending()) {
                setConnectedUi(false, tr("重连中..."), m_connectionError);
                m_connect->setText(tr("取消"));
            } else {
                setConnectedUi(false, tr("未连接"));
            }
            showCounters(QString());
        }
        showConnection();
    });
    connect(m_link, &CanLink::lifecycleChanged, this, [this] {
        updateAdapterUi();
        m_connect->setEnabled(!m_link->isBusy());
        if (m_link->isBusy()) {
            setConnectedUi(false, m_link->isClosing() ? tr("正在断开") : tr("正在连接"));
        } else if (!m_link->isConnected()) {
            if (m_attached && !m_manualDisconnect && m_autoReconnect && context() && context()->isActive()) {
                scheduleReconnect();
            }
            if (isReconnectPending()) {
                setConnectedUi(false, tr("重连中..."), m_connectionError);
                m_connect->setText(tr("取消"));
            } else if (m_connectionError.isEmpty()) {
                setConnectedUi(false, tr("未连接"));
            } else {
                showFailure(m_connectionError);
            }
        }
    });
    connect(m_link, &CanLink::busStateChanged, this, &CanConfigCardWidget::showConnection);
    connect(m_link, &Link::errorOccurred, this, [this](const QString &message) {
        // Keep a concise connection state; the flyout carries the full driver error.
        if (!m_link->isConnected()) {
            showFailure(message);
            if (!m_link->isBusy() && m_attached && !m_manualDisconnect && m_autoReconnect && context() &&
                context()->isActive()) {
                scheduleReconnect();
            }
        }
        notifyError(tr("CAN 错误"), message);
    });
}

void CanConfigCardWidget::dropLinks()
{
    m_statusTimer->stop();
    const auto drop = [this](CanLink *link) {
        link->disconnect(this);
        link->close();
        context()->hub()->removeLink(link);
        delete link;
    };
    for (const auto &session : std::as_const(m_sessions))
        drop(session.link);
    m_sessions.clear();
    if (m_link) {
        drop(m_link);
        m_link = nullptr;
    }
    m_connectionError.clear();
    showCounters(QString());
}

void CanConfigCardWidget::hideEvent(QHideEvent *event)
{
    LinkCardBase::hideEvent(event);
    closeChannelManager();
}

void CanConfigCardWidget::closeChannelManager()
{
    if (m_channelManager)
        m_channelManager->reject();
}

Link *CanConfigCardWidget::currentLink() const
{
    return m_link;
}

void CanConfigCardWidget::attemptAutoConnect()
{
    if (!context() || context()->isSelfCheck()) {
        return;
    }
    if (isMultiChannel()) {
        for (int row = 0; row < m_sessions.size(); ++row) {
            if (!m_sessions.at(row).manualDisconnect) {
                m_sessions[row].desiredConnected = true;
            }
        }
    }
    attemptReconnect();
}

void CanConfigCardWidget::attemptReconnect()
{
    attemptReconnectWithScan(true);
}

void CanConfigCardWidget::attemptReconnectWithScan(bool allowRescan)
{
    if (!context() || context()->isSelfCheck()) {
        return;
    }
    const QString adapter = selectedValue(m_adapter);
    const bool usesDiscovery = adapter == CanAdapter::Pcan || adapter == CanAdapter::SocketCan;
    if (isMultiChannel()) {
        bool needsDiscovery = false;
        QList<int> readyRows;
        for (int row = 0; row < m_sessions.size(); ++row) {
            const auto &session = m_sessions.at(row);
            if (!session.desiredConnected || session.manualDisconnect ||
                session.link->isConnected() || session.link->isBusy()) {
                continue;
            }
            const bool unresolvedChannel = usesDiscovery && channelSettings(row).channel.trimmed().isEmpty();
            if (canConnectChannel(row) && !unresolvedChannel) {
                readyRows.append(row);
            } else {
                needsDiscovery = true;
            }
        }
        for (const int row : readyRows) {
            connectChannel(row);
        }
        if (needsDiscovery && usesDiscovery) {
            if (m_scanning) {
                m_pendingAutoConnect = true;
            } else if (allowRescan) {
                m_pendingAutoConnect = true;
                refreshChannels(false);
            } else if (m_autoReconnect && !m_manualDisconnect) {
                scheduleReconnect();
            }
        }
        return;
    }
    if (m_link && !m_link->isConnected() && !m_link->isBusy() && !m_manualDisconnect) {
        if (usesDiscovery && m_channel->currentText().trimmed().isEmpty()) {
            if (m_scanning) {
                m_pendingAutoConnect = true;
                return;
            }
            if (allowRescan) {
                m_pendingAutoConnect = true;
                refreshChannels(false);
                return;
            }
            if (m_autoReconnect && !m_manualDisconnect) {
                scheduleReconnect();
            }
            return;
        }
        openSingleConnection();
    }
}

void CanConfigCardWidget::onConfigLockChanged()
{
    updateAdapterUi();
}

void CanConfigCardWidget::onReconnectStateChanged()
{
    if (isMultiChannel()) {
        showChannels();
        return;
    }
    if (m_link && !m_link->isConnected() && !m_link->isBusy()) {
        if (isReconnectPending()) {
            setConnectedUi(false, tr("重连中..."), m_connectionError);
            m_connect->setText(tr("取消"));
        } else if (m_connectionError.isEmpty()) {
            setConnectedUi(false, tr("未连接"));
        } else {
            showFailure(m_connectionError);
        }
    }
}

void CanConfigCardWidget::onDetached()
{
    m_attached = false;
    m_pendingAutoConnect = false;
    ++m_scanGeneration;
    m_scanning = false;
    cancelReconnect();
    closeChannelManager();
    dropLinks();
    if (isMultiChannel()) {
        m_detectedChannels.clear();
        m_channels = m_configuredChannels;
    }
    LinkCardBase::onDetached();
    setFieldsEnabled(true);
}

void CanConfigCardWidget::setFieldsEnabled(bool)
{
    updateAdapterUi(); // reads whether the link is connected
}

void CanConfigCardWidget::toggleConnection()
{
    if (isMultiChannel()) {
        const bool allConnected = std::all_of(m_sessions.cbegin(), m_sessions.cend(),
                                              [](const ChannelSession &session) { return session.link->isConnected(); });
        if (allConnected || isReconnectPending() || m_pendingAutoConnect) {
            m_manualDisconnect = true;
            m_pendingAutoConnect = false;
            cancelReconnect();
            for (int row = 0; row < m_sessions.size(); ++row) {
                disconnectChannel(row);
            }
        } else {
            m_manualDisconnect = false;
            m_pendingAutoConnect = false;
            cancelReconnect();
            for (int row = 0; row < m_sessions.size(); ++row) {
                connectChannel(row);
            }
        }
        return;
    }
    if ((m_link && (m_link->isConnected() || m_link->isBusy())) || isReconnectPending() || m_pendingAutoConnect) {
        m_manualDisconnect = true;
        m_pendingAutoConnect = false;
        cancelReconnect();
        if (m_link && (m_link->isConnected() || m_link->isBusy())) {
            m_link->close();
        }
        if (m_link && !m_link->isConnected() && !m_link->isBusy()) {
            setConnectedUi(false, tr("未连接"));
        }
        return;
    }
    m_manualDisconnect = false;
    m_pendingAutoConnect = false;
    cancelReconnect();
    openSingleConnection();
}

void CanConfigCardWidget::openSingleConnection()
{
    if (!m_link || m_link->isConnected() || m_link->isBusy() || !context() || context()->isSelfCheck()) {
        return;
    }
    m_connectionError.clear();
    saveEndpointOverride();
    const auto dbc = absoluteDbcPath(text("dbcFile").trimmed());
    QString error;
    if (!m_link->openAsync(settings(), dbc, text("canSignals"), text("canFilter"), &error)) {
        showFailure(error); // the link has logged it and toasted it too
        if (m_attached && !m_manualDisconnect && m_autoReconnect && context() && context()->isActive()) {
            scheduleReconnect();
        }
    }
}

QString CanConfigCardWidget::absoluteDbcPath(const QString &dbc) const
{
    if (!dbc.isEmpty() && QDir::isRelativePath(dbc) && !assetBaseDir().isEmpty())
        return QDir(assetBaseDir()).absoluteFilePath(dbc);
    return dbc;
}

bool CanConfigCardWidget::hasActiveChannel() const
{
    const auto active = [](const CanLink *link) { return link->isConnected() || link->isBusy(); };
    return (m_link && active(m_link)) ||
           std::any_of(m_sessions.cbegin(), m_sessions.cend(), [&](const ChannelSession &session) {
               return active(session.link);
           });
}

CanSettings CanConfigCardWidget::channelSettings(int row) const
{
    if (row < m_sessions.size() && m_sessions.at(row).link->isConnected())
        return m_sessions.at(row).link->settings();
    return resolveCanChannelSettings(settings(), properties(), m_channels.at(row), row, m_detectedChannels);
}

CanConfigCardWidget::ChannelState CanConfigCardWidget::channelState(int row) const
{
    if (row >= m_sessions.size())
        return ChannelState::Disconnected;
    const auto &session = m_sessions.at(row);
    if (session.link->isConnected())
        return ChannelState::Connected;
    if (session.link->isBusy())
        return session.link->isClosing() ? ChannelState::Disconnecting : ChannelState::Connecting;
    return session.error.isEmpty() ? ChannelState::Disconnected : ChannelState::Failed;
}

QString CanConfigCardWidget::channelError(int row) const
{
    return row < m_sessions.size() ? m_sessions.at(row).error : QString();
}

QString CanConfigCardWidget::channelStatusText(int row, bool includeLoad) const
{
    switch (channelState(row)) {
    case ChannelState::Disconnected: return tr("未连接");
    case ChannelState::Connecting: return tr("正在连接");
    case ChannelState::Disconnecting: return tr("正在断开");
    case ChannelState::Failed: return tr("连接失败");
    case ChannelState::Connected: break;
    }
    auto *link = m_sessions.at(row).link;
    QString status = tr("收 %1").arg(count(link->receivedCount())) + QStringLiteral(" · ") +
                     tr("发 %1").arg(count(link->sentCount()));
    if (link->busState() != CanBusState::Normal)
        status += QStringLiteral(" · ") + canBusStateText(link->busState());
    if (includeLoad) {
        if (const auto load = link->busLoadPercent())
            status += tr(" · 估算负载 %1%").arg(*load, 0, 'f', 1);
    }
    return status;
}

bool CanConfigCardWidget::canConnectChannel(int row) const
{
    if (row < 0 || row >= m_sessions.size())
        return false;
    if (m_scanning && selectedValue(m_adapter) == CanAdapter::Pcan &&
        std::any_of(m_channels.cbegin(), m_channels.cend(), [](const CanChannelTarget &target) {
            return target.channel.isEmpty();
        }))
        return false;
    const auto state = channelState(row);
    return state == ChannelState::Disconnected || state == ChannelState::Failed;
}

void CanConfigCardWidget::connectChannel(int row)
{
    if (!context() || context()->isSelfCheck() || !canConnectChannel(row))
        return;
    m_manualDisconnect = false;
    auto &session = m_sessions[row];
    session.manualDisconnect = false;
    session.desiredConnected = true;
    session.error.clear();
    const auto dbc = absoluteDbcPath(effectiveCanChannelDbc(properties(), m_channels.at(row)));
    session.link->openAsync(channelSettings(row), dbc, text("canSignals"), text("canFilter"), nullptr);
}

void CanConfigCardWidget::disconnectChannel(int row)
{
    if (row >= 0 && row < m_sessions.size()) {
        m_sessions[row].manualDisconnect = true;
        m_sessions[row].desiredConnected = false;
        const auto state = channelState(row);
        if (state == ChannelState::Connected || state == ChannelState::Connecting)
            m_sessions.at(row).link->close();
    }
}

QString CanConfigCardWidget::setChannelParameters(int row, const CanChannelTarget &target)
{
    if (isConfigLocked())
        return tr("当前角色无权修改连接配置");
    if (row < 0 || row >= m_sessions.size())
        return tr("通道配置已更改");
    const auto state = channelState(row);
    if (state != ChannelState::Disconnected && state != ChannelState::Failed)
        return tr("请先断开要修改的连接。");
    auto channels = m_channels;
    auto &edit = channels[row];
    edit.channel = target.channel;
    edit.zlgChannel = target.zlgChannel;
    edit.bitrate = target.bitrate;
    edit.canFd = target.canFd;
    edit.dataBitrate = target.dataBitrate;
    auto cardProperties = properties();
    cardProperties.insert(QStringLiteral("defaultAdapter"), selectedValue(m_adapter));
    cardProperties.insert(QStringLiteral("zlgModel"), selectedValue(m_zlgModel));
    if (const auto error = normalizeCanChannels(channels, cardProperties); !error.isEmpty())
        return error;
    m_channels = std::move(channels);
    m_sessions[row].error.clear();
    saveEndpointOverride();
    showChannels();
    return {};
}

void CanConfigCardWidget::rebuildChannelOverview()
{
    while (auto *item = m_channelOverviewLayout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    m_channelLabels.clear();
    for (const auto &target : m_channels) {
        auto *label = new FluentQt::CaptionLabel(m_channelOverview);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        auto *status = new FluentQt::CaptionLabel(m_channelOverview);
        auto *line = row({{label, 1}, {status, 0}});
        line->setObjectName(target.id);
        m_channelOverviewLayout->addWidget(line);
        line->show();
        m_channelLabels.append(qMakePair(label, status));
    }
}

void CanConfigCardWidget::showChannels()
{
    int connected = 0;
    bool connecting = false, disconnecting = false, canConnect = false;
    QStringList errors;
    QStringList warnings;
    for (int row = 0; row < m_channels.size(); ++row) {
        const auto state = channelState(row);
        if (state == ChannelState::Connected) {
            ++connected;
            const auto bus = m_sessions.at(row).link->busState();
            if (bus != CanBusState::Normal)
                warnings.append(m_channels.at(row).id + QLatin1Char(' ') + canBusStateText(bus));
        }
        connecting |= state == ChannelState::Connecting;
        disconnecting |= state == ChannelState::Disconnecting;
        canConnect |= canConnectChannel(row);
        const auto &target = m_channels.at(row);
        const auto error = channelError(row);
        if (!error.isEmpty())
            errors.append(canChannelLabel(target) + QStringLiteral(" · ") + error);

        const auto [label, status] = m_channelLabels.at(row);
        const auto summary = canChannelLabel(target) + QStringLiteral(" · ") + canChannelRateText(channelSettings(row));
        label->setText(summary);
        label->setToolTip(summary);
        status->setText(channelStatusText(row, false));
        status->setToolTip(error);
    }
    const bool busy = connecting || disconnecting;
    QString status = tr("未连接");
    if (busy)
        status = disconnecting ? tr("正在断开") : tr("正在连接");
    else if (connected > 0)
        status = tr("已连接 %1/%2").arg(connected).arg(m_channels.size());
    else if (!errors.isEmpty())
        status = tr("连接失败");
    if (!warnings.isEmpty())
        status += QStringLiteral(" · ") + warnings.join(QStringLiteral(" · "));
    const auto tooltip = errors.isEmpty() ? status : errors.join(u'\n');
    if (m_status->text() != status || m_status->toolTip() != tooltip)
        setConnectedUi(connected > 0, status, tooltip);
    const bool allConnected = connected == m_channels.size();
    m_connect->setText(allConnected ? tr("全部断开") : tr("全部连接"));
    m_connect->setEnabled(!isLive() || (!busy && (allConnected || canConnect)));
    if (connected > 0 && !m_statusTimer->isActive())
        m_statusTimer->start();
    else if (connected == 0)
        m_statusTimer->stop();
    emit channelsChanged();
}

void CanConfigCardWidget::showFailure(const QString &reason)
{
    m_connectionError = reason;
    setConnectedUi(false, tr("连接失败"), reason);
    showCounters(QString());
}

void CanConfigCardWidget::showCounters(const QString &text)
{
    m_counters->setText(text);
    const bool visible = !text.isEmpty();
    if (visible != !m_counters->isHidden()) {
        m_counters->setVisible(visible);
        updateMinimumHeight();
    }
}

void CanConfigCardWidget::showConnection()
{
    if (!m_link || !m_link->isConnected()) {
        return;
    }
    // Connection state is in the header and live counts sit below the fields.
    QString state = tr("已连接");
    if (m_link->busState() != CanBusState::Normal) {
        state += QStringLiteral(" · ") + canBusStateText(m_link->busState());
    }
    QString counters = QStringLiteral("%1 · %2").arg(tr("收 %1").arg(count(m_link->receivedCount())),
                                                     tr("发 %1").arg(count(m_link->sentCount())));
    if (const auto load = m_link->busLoadPercent())
        counters += tr(" · 估算负载 %1%").arg(*load, 0, 'f', 1);
    if (m_status->text() != state)
        setConnectedUi(true, state);
    if (m_counters->text() != counters)
        showCounters(counters);
}

// ---------------------------------------------------------------------------
// CanMonitor
// ---------------------------------------------------------------------------

// Live search query for the monitor table: comma/space-separated terms (OR). Valid "first-last" hex ranges
// match numerically; other terms match substring against the formatted ID (e.g. "18FF" -> "0x18FF50E5"), exact
// parsed ID, or DBC/inline message name (case-insensitive).
struct MonitorQuery
{
    struct Term
    {
        std::optional<CanFilter> range;
        std::optional<CanId> exactId;
        QString text;
    };

    QList<Term> terms;

    static MonitorQuery parse(const QString &input, QString *error = nullptr)
    {
        MonitorQuery query;
        QString normalized = input;
        normalized.replace(QStringLiteral("，"), QStringLiteral(",")); // i18n: ignore
        for (const QString &part : normalized.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts)) {
            Term term;
            term.text = part;
            const qsizetype dash = part.indexOf(QLatin1Char('-'));
            if (dash > 0 && dash + 1 < part.size()) {
                const auto first = Can::parseId(QStringView(part).left(dash));
                const auto last = Can::parseId(QStringView(part).mid(dash + 1));
                if (first && last) {
                    QString rangeError;
                    if (const auto parsed = CanFilter::parse(part, &rangeError)) {
                        term.range = *parsed;
                    } else {
                        if (error && error->isEmpty())
                            *error = rangeError;
                        term.text.clear();
                    }
                }
            } else {
                term.exactId = Can::parseId(part);
            }
            query.terms.append(std::move(term));
        }
        return query;
    }

    bool accepts(const CanId &id, const QString &name) const
    {
        if (terms.isEmpty())
            return true;
        const QString idText = Can::idText(id);
        for (const Term &term : terms) {
            if (term.range) {
                if (term.range->accepts(id.id, id.extended))
                    return true;
                continue;
            }
            if (term.exactId && term.exactId->id == id.id && term.exactId->extended == id.extended)
                return true;
            if (!term.text.isEmpty() &&
                (idText.contains(term.text, Qt::CaseInsensitive) || name.contains(term.text, Qt::CaseInsensitive)))
                return true;
        }
        return false;
    }
};

// The rows of the monitor. Frames only update the rows' data; the view hears of it in refresh(), at most every
// 100 ms, so a busy bus costs a hash lookup per frame and no relayout.
class CanMonitorModel : public QAbstractTableModel
{
  public:
    enum Column
    {
        Sequence,
        Time,
        Id,
        Direction,
        Type,
        Length,
        Data,
        Period,
        Count,
        Name,
        Connection,
        Signals,
    };
    // What a header click sorts by (the numbers as numbers), and how many lines a row's data takes.
    static constexpr int SortRole = Qt::UserRole;
    static constexpr int LinesRole = Qt::UserRole + 1;
    static constexpr int BytesPerLine = 8;
    static constexpr int MaxDataLines = 12;
    // The type choices of the filter row; FD takes FD BRS frames too.
    enum class TypeFilter
    {
        All,
        Data,
        Rtr,
        Fd,
        Tp,
    };

    using QAbstractTableModel::QAbstractTableModel;

    void inspect(int row, QWidget *parent, SaveReceivedBinding save) const
    {
        if (row >= 0 && row < m_rows.size()) {
            const auto &record = m_rows.at(row);
            openCanPacketPreview(record.frame, record.signalSet, record.source, parent, std::move(save));
        }
    }

    // Whether row `row` passes the filter row; an empty query takes every row.
    bool matches(int row, const MonitorQuery &query, TypeFilter type) const
    {
        if (row < 0 || row >= m_rows.size()) {
            return false;
        }
        const Row &r = m_rows.at(row);
        if (!query.accepts(r.id, r.name)) {
            return false;
        }
        switch (type) {
        case TypeFilter::Data:
            return !r.frame.rtr && !r.frame.fd && !r.frame.tpPackets;
        case TypeFilter::Rtr:
            return r.frame.rtr;
        case TypeFilter::Fd:
            return r.frame.fd;
        case TypeFilter::Tp:
            return r.frame.tpPackets > 0;
        case TypeFilter::All:
            break;
        }
        return true;
    }

    void setShowSignals(bool show)
    {
        if (show == m_showSignals) {
            return;
        }
        beginResetModel();
        m_showSignals = show;
        for (Row &row : m_rows) {
            finishRow(row);
        }
        endResetModel();
    }

    void clear()
    {
        beginResetModel();
        m_rows.clear();
        m_index.clear();
        m_pending.clear();
        m_pendingLog.clear();
        m_sequence = 0;
        m_dirty = false;
        endResetModel();
    }

    void setMaximumRows(int maximum)
    {
        m_maxRows = std::clamp(maximum, 1, 50000);
        while (int(m_pendingLog.size()) > m_maxRows) {
            m_pendingLog.pop_front();
        }
        refresh();
        if (m_rows.size() > m_maxRows) {
            beginResetModel();
            keepNewest(m_rows);
            rebuildIndex();
            endResetModel();
        }
    }

    void setScrolling(bool scrolling)
    {
        if (m_scrolling == scrolling) {
            return;
        }
        refresh();
        beginResetModel();
        m_scrolling = scrolling;
        if (scrolling) {
            std::sort(m_rows.begin(), m_rows.end(), [](const Row &a, const Row &b) { return a.sequence < b.sequence; });
            for (Row &row : m_rows) {
                row.count = 1;
                row.intervalCount = 0;
                row.next = 0;
            }
        } else {
            QHash<QPair<quint64, quint64>, Row> grouped;
            for (const Row &row : std::as_const(m_rows)) {
                auto it = grouped.find(row.key());
                if (it == grouped.end()) {
                    grouped.insert(row.key(), row);
                } else {
                    updateRow(it.value(), row.frame, row.signalSet);
                    it->sequence = row.sequence;
                }
            }
            m_rows = grouped.values();
            std::sort(m_rows.begin(), m_rows.end(), [](const Row &a, const Row &b) { return a.order() < b.order(); });
            for (Row &row : m_rows) {
                finishRow(row);
            }
        }
        rebuildIndex();
        endResetModel();
    }

    QStringList csvHeaders() const
    {
        QStringList fields{QStringLiteral("sequence"),  QStringLiteral("time"), QStringLiteral("id"),
                           QStringLiteral("direction"), QStringLiteral("type"), QStringLiteral("length"),
                           QStringLiteral("data")};
        if (!m_scrolling) {
            fields << QStringLiteral("period_ms") << QStringLiteral("count");
        }
        fields << QStringLiteral("name");
        if (m_showSignals) {
            fields << QStringLiteral("signals");
        }
        fields << QStringLiteral("timestamp_ms") << QStringLiteral("connection_id") << QStringLiteral("channel");
        return fields;
    }

    QStringList csvRow(int at) const
    {
        const Row &row = m_rows.at(at);
        // Include the date, milliseconds and UTC offset. ISO text also avoids spreadsheet apps
        // interpreting the Unix-millisecond integer as an ordinary decimal or a date serial.
        const QString time = canCsvTime(row.frame.timestampMs);
        QStringList fields{QString::number(row.sequence),
                           time,
                           Can::idText(row.id),
                           row.sent ? QStringLiteral("TX") : QStringLiteral("RX"),
                           data(index(at, Type), Qt::DisplayRole).toString(),
                           QString::number(row.frame.data.size()),
                           row.frame.rtr ? QString() : toHexString(row.frame.data)};
        if (!m_scrolling) {
            fields << (row.intervalCount > 0 ? QString::number(row.meanInterval(), 'f', 1) : QString())
                   << QString::number(row.count);
        }
        fields << row.name;
        if (m_showSignals) {
            fields << row.signalText;
        }
        fields << QString::number(row.frame.timestampMs) << row.source.connectionId << canCsvChannel(row.source, row.channel);
        return fields;
    }

    void add(CanLink *link, const QList<CanFrame> &frames, bool sent, const DataSource &source)
    {
#ifdef FHMI_CAN_DIAGNOSTICS
        CanDiagnostics::record("monitor_received", {{"monitor", QString::number(quintptr(this), 16)},
                                                      {"count", frames.size()}, {"sent", sent}});
#endif
        std::shared_ptr<const CanSignalSet> signalSet = link ? link->signalSet() : nullptr;
        for (const CanFrame &frame : frames) {
            const CanId id{frame.id, frame.extended};
            if (m_scrolling) {
                Row fresh(link, source, id, sent);
                updateRow(fresh, frame, signalSet);
                fresh.sequence = ++m_sequence;
                m_pendingLog.push_back(std::move(fresh));
                if (int(m_pendingLog.size()) > m_maxRows) {
                    m_pendingLog.pop_front();
                }
                m_dirty = true;
                continue;
            }
            const auto key = Row::keyFor(source.stream, id, sent, frame.tpPackets > 0);
            auto it = m_index.find(key);
            Row *row = nullptr;
            if (it != m_index.end()) {
                row = &m_rows[*it];
            } else {
                auto pending = m_pending.find(key);
                if (pending == m_pending.end()) {
                    pending = m_pending.insert(key, Row(link, source, id, sent));
                }
                row = &*pending;
            }
            updateRow(*row, frame, signalSet);
            row->sequence = ++m_sequence;
            if (m_pending.size() > m_maxRows) {
                const auto oldest =
                    std::min_element(m_pending.begin(), m_pending.end(),
                                     [](const Row &a, const Row &b) { return a.sequence < b.sequence; });
                m_pending.erase(oldest);
            }
            m_dirty = true;
        }
    }

    int pendingLogEvictions() const
    {
        return std::max(0, int(m_rows.size() + m_pendingLog.size()) - m_maxRows);
    }

    // Keep this model on screen so the reader retains the exact row heights, selection and scroll position.
    CanMonitorModel *continueLog(QObject *parent)
    {
        auto *live = new CanMonitorModel(parent);
        live->m_rows = m_rows;
        live->m_pendingLog.swap(m_pendingLog);
        live->m_maxRows = m_maxRows;
        live->m_sequence = m_sequence;
        live->m_scrolling = m_scrolling;
        live->m_showSignals = m_showSignals;
        live->m_dirty = std::exchange(m_dirty, false);
        return live;
    }

    // New rows go in at their place in ID order (the view sorts them as it is asked to); the rest repaint once.
    bool refresh()
    {
        if (!m_dirty) {
            return false;
        }
        m_dirty = false;
        if (m_scrolling) {
            const int remove = pendingLogEvictions();
            if (remove > 0) {
                beginRemoveRows(QModelIndex(), 0, remove - 1);
                m_rows.remove(0, remove);
                endRemoveRows();
            }
            if (!m_pendingLog.empty()) {
                const int at = int(m_rows.size());
                beginInsertRows(QModelIndex(), at, at + int(m_pendingLog.size()) - 1);
                for (Row &row : m_pendingLog) {
                    finishRow(row);
                    m_rows.append(std::move(row));
                }
                m_pendingLog.clear();
                endInsertRows();
            }
            return true;
        }
        if (m_rows.size() + m_pending.size() > m_maxRows) {
            beginResetModel();
            m_rows.append(m_pending.values());
            m_pending.clear();
            keepNewest(m_rows);
            for (Row &row : m_rows) {
                finishRow(row);
            }
            rebuildIndex();
            endResetModel();
            return true;
        }
        for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
            const auto place = std::lower_bound(m_rows.begin(), m_rows.end(), it.value(),
                                                [](const Row &a, const Row &b) { return a.order() < b.order(); });
            const int at = int(place - m_rows.begin());
            beginInsertRows(QModelIndex(), at, at);
            m_rows.insert(at, it.value());
            endInsertRows();
        }
        if (!m_pending.isEmpty()) {
            m_pending.clear();
            m_index.clear();
            for (int i = 0; i < m_rows.size(); ++i) {
                m_index.insert(m_rows.at(i).key(), i);
            }
        }
        int first = -1;
        int last = -1;
        for (int i = 0; i < m_rows.size(); ++i) {
            Row &row = m_rows[i];
            if (!row.dirty) {
                continue;
            }
            finishRow(row);
            first = first < 0 ? i : first;
            last = i;
        }
        if (first >= 0) {
            emit dataChanged(index(first, 0), index(last, columnCount() - 1), {Qt::DisplayRole, SortRole, LinesRole});
        }
        return true;
    }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : int(m_rows.size());
    }

    int columnCount(const QModelIndex &parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : (m_showSignals ? Signals + 1 : Signals);
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || index.row() >= m_rows.size()) {
            return QVariant();
        }
        const Row &row = m_rows.at(index.row());
        if (role == Qt::TextAlignmentRole) {
            return QVariant(Qt::AlignLeft | Qt::AlignVCenter);
        }
        if (role == LinesRole) {
            return row.lines();
        }
        if (role == Qt::ToolTipRole) {
            if (index.column() == Connection) {
                QString provenance = row.source.connectionId;
                if (!row.source.endpoint.isEmpty())
                    provenance += QStringLiteral(" · ") + row.source.endpoint;
                if (row.channel.isEmpty())
                    return provenance;
                return provenance.isEmpty() ? row.channel : provenance + QStringLiteral(" / ") + row.channel;
            }
            if (index.column() == Data && row.frame.data.size() > BytesPerLine * MaxDataLines)
                return CanLink::tr("双击查看完整报文（%1 字节）").arg(row.frame.data.size());
            if (index.column() == Signals && !row.signalText.isEmpty())
                return row.signalText;
        }
        if (role == SortRole) {
            switch (index.column()) {
            case Sequence:
                return row.sequence;
            case Time:
                return row.frame.timestampMs;
            case Id:
                return row.sortKey();
            case Direction:
                return row.sent;
            case Length:
                return int(row.frame.data.size());
            case Period:
                return row.intervalCount > 0 ? row.meanInterval() : -1.0;
            case Count:
                return row.count;
            default:
                break; // the text sorts as text
            }
            return data(index, Qt::DisplayRole);
        }
        if (role != Qt::DisplayRole) {
            return QVariant();
        }
        switch (index.column()) {
        case Sequence:
            return QString::number(row.sequence);
        case Time:
            return row.frame.timestampMs > 0
                       ? QDateTime::fromMSecsSinceEpoch(row.frame.timestampMs).toString(QStringLiteral("HH:mm:ss.zzz"))
                       : QString();
        case Id:
            return Can::idText(row.id);
        case Direction:
            return row.sent ? CanLink::tr("发") : CanLink::tr("收");
        case Type:
            // Not translated: these are the names the bus tools use.
            return canCsvType(row.frame);
        case Connection:
            return row.shortChannel;
        case Name:
            return row.name;
        case Length:
            return int(row.frame.data.size());
        case Data:
            return row.dataText();
        case Period:
            return row.intervalCount > 0 ? QString::number(row.meanInterval(), 'f', 1) : QString();
        case Count:
            return count(row.count);
        case Signals:
            return row.signalText;
        }
        return QVariant();
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
            return QVariant();
        }
        switch (section) {
        case Sequence:
            return CanLink::tr("序号");
        case Time:
            return CanLink::tr("时间");
        case Id:
            return QStringLiteral("ID");
        case Direction:
            return CanLink::tr("方向");
        case Type:
            return CanLink::tr("类型");
        case Connection:
            return CanLink::tr("通道");
        case Name:
            return CanLink::tr("名称");
        case Length:
            return CanLink::tr("长度");
        case Data:
            return CanLink::tr("数据");
        case Period:
            return CanLink::tr("周期(ms)");
        case Count:
            return CanLink::tr("次数");
        case Signals:
            return CanLink::tr("信号");
        }
        return QVariant();
    }

  private:
    struct Row
    {
        Row(const CanLink *link, const DataSource &source, const CanId &id, bool sent)
            : source(source), channel(link ? link->description() : QString()), shortChannel(shortCanChannel(link, source)),
              sent(sent), id(id)
        {
        }

        DataSource source;
        QString channel;
        QString shortChannel;
        bool sent = false;
        CanId id;
        QString name;
        CanFrame frame; // the last one
        std::shared_ptr<const CanSignalSet> signalSet;
        QString signalText;
        quint64 count = 0;
        quint64 sequence = 0;
        qint64 lastMs = 0;
        std::array<double, 10> intervals{};
        int next = 0;
        int intervalCount = 0;
        bool dirty = false;

        static QPair<quint64, quint64> keyFor(quint64 stream, const CanId &id, bool sent, bool tp)
        {
            return {stream, (id.key() << 2) | (quint64(sent) << 1) | quint64(tp)};
        }
        QPair<quint64, quint64> key() const { return keyFor(source.stream, id, sent, frame.tpPackets > 0); }
        // ID order; a standard ID before the extended one of the same value, received before sent.
        std::tuple<quint32, bool, bool, bool, QString, quint64> order() const
        {
            return {id.id, id.extended, sent, frame.tpPackets > 0, source.connectionId, source.stream};
        }
        quint64 sortKey() const
        {
            return (quint64(id.id) << 3) | (quint64(id.extended) << 2) | (quint64(sent) << 1) |
                   quint64(frame.tpPackets > 0);
        }
        // Hex bytes, BytesPerLine to a line; nothing for a remote frame, which has no data.
        QString dataText() const
        {
            QStringList lines;
            if (!frame.rtr) {
                const bool abbreviated = frame.data.size() > BytesPerLine * MaxDataLines;
                const auto shown = abbreviated ? (MaxDataLines - 1) * BytesPerLine : frame.data.size();
                for (qsizetype at = 0; at < shown; at += BytesPerLine) {
                    lines << toHexString(frame.data.mid(at, BytesPerLine));
                }
                if (abbreviated)
                    lines << QStringLiteral("…");
            }
            return lines.join(QLatin1Char('\n'));
        }
        int lines() const
        {
            return frame.rtr ? 1 : std::clamp(int((frame.data.size() + BytesPerLine - 1) / BytesPerLine), 1, MaxDataLines);
        }
        double meanInterval() const
        {
            double sum = 0;
            for (int i = 0; i < intervalCount; ++i) {
                sum += intervals[i];
            }
            return intervalCount > 0 ? sum / intervalCount : 0;
        }
    };

    static void updateRow(Row &row, const CanFrame &frame, const std::shared_ptr<const CanSignalSet> &signalSet)
    {
        if (row.lastMs > 0 && frame.timestampMs >= row.lastMs) {
            row.intervals[row.next] = double(frame.timestampMs - row.lastMs);
            row.next = (row.next + 1) % int(row.intervals.size());
            row.intervalCount = std::min(row.intervalCount + 1, int(row.intervals.size()));
        }
        row.lastMs = frame.timestampMs;
        row.frame = frame;
        row.signalSet = signalSet;
        row.name = signalSet ? signalSet->messageName(row.id) : QString();
        ++row.count;
        row.dirty = true;
    }

    void finishRow(Row &row) const
    {
        row.dirty = false;
        row.signalText = m_showSignals && row.signalSet ? row.signalSet->signalsText(row.frame) : QString();
    }

    void keepNewest(QList<Row> &rows) const
    {
        std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.sequence < b.sequence; });
        if (rows.size() > m_maxRows) {
            rows.remove(0, rows.size() - m_maxRows);
        }
        if (!m_scrolling) {
            std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.order() < b.order(); });
        }
    }

    void rebuildIndex()
    {
        m_index.clear();
        if (!m_scrolling) {
            for (int i = 0; i < m_rows.size(); ++i) {
                m_index.insert(m_rows.at(i).key(), i);
            }
        }
    }

    QList<Row> m_rows;
    QHash<QPair<quint64, quint64>, int> m_index;  // key -> row
    QHash<QPair<quint64, quint64>, Row> m_pending; // seen since the last refresh, not in m_rows yet
    std::deque<Row> m_pendingLog;
    int m_maxRows = 1000;
    quint64 m_sequence = 0;
    bool m_scrolling = false;
    bool m_showSignals = false;
    bool m_dirty = false;
};

// Sorts the rows and hides those the filter row rules out. It is a dynamic sort/filter proxy, so a row that
// arrives or changes its frame type is judged again as it comes, and nothing else has to know about the filter.
class CanMonitorProxy : public QSortFilterProxyModel
{
  public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

    void setFilter(const MonitorQuery &query, CanMonitorModel::TypeFilter type)
    {
        beginFilterChange();
        m_query = query;
        m_type = type;
        endFilterChange();
    }

    bool accepts(const CanMonitorModel &model, int row) const { return model.matches(row, m_query, m_type); }

  protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override
    {
        if (sourceParent.isValid()) {
            return false;
        }
        return accepts(*static_cast<const CanMonitorModel *>(sourceModel()), sourceRow);
    }

  private:
    MonitorQuery m_query; // empty: every row
    CanMonitorModel::TypeFilter m_type = CanMonitorModel::TypeFilter::All;
};

CanMonitorWidget::CanMonitorWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    m_filterRow = new QWidget(this);
    auto *filterLayout = new QHBoxLayout(m_filterRow);
    filterLayout->setContentsMargins(0, 0, 0, 0);
    m_idFilter = new FluentQt::LineEdit(m_filterRow);
    m_idFilter->setObjectName(QStringLiteral("canIdFilter"));
    m_idFilter->setPlaceholderText(tr("筛选 ID / 范围 / 名称，如 18FF, 100-1FF, Motor"));
    m_idFilter->setClearButtonEnabled(true);
    fluentToolTip(m_idFilter);
    m_typeFilter = new FluentQt::ComboBox(m_filterRow);
    m_typeFilter->setObjectName(QStringLiteral("canTypeFilter"));
    // Not translated: these are the names of the type column.
    m_typeFilter->addItems({tr("全部类型"), QStringLiteral("Data"), QStringLiteral("RTR"), QStringLiteral("FD"),
                           QStringLiteral("TP")});
    filterLayout->addWidget(m_idFilter, 1);
    filterLayout->addWidget(m_typeFilter);
    layout->addWidget(m_filterRow);
    m_model = new CanMonitorModel(this);
    m_sorted = new CanMonitorProxy(this);
    m_sorted->setSourceModel(m_model);
    m_sorted->setSortRole(CanMonitorModel::SortRole);
    // Rows are updated ten times a second; with this the proxy keeps the sort as they change.
    m_sorted->setDynamicSortFilter(true);
    m_view = new FluentQt::TableView(this);
    m_view->setObjectName(QStringLiteral("canMessages"));
    m_view->setModel(m_sorted);
    m_view->setSortingEnabled(true);
    m_view->sortByColumn(CanMonitorModel::Id, Qt::AscendingOrder);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->verticalHeader()->setVisible(false);
    m_view->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    installWrappingTableDelegate(m_view);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_view->horizontalHeader(), &QHeaderView::sectionResized, this, [this](int column, int, int) {
        if (!m_updatingColumns && column >= 0 && column < int(m_userResizedColumns.size()))
            m_userResizedColumns[size_t(column)] = true;
        scheduleViewLayout();
    });
    enableHorizontalWheelScroll(m_view);
    layout->addWidget(m_view, 1);

    auto *toolbar = new FluentQt::FlowLayout(0, 6, 4);
    toolbar->setVerticalAlignment(Qt::AlignVCenter);
    m_displayMode = comboOf(this, enumOptions(meta, "displayMode"));
    m_displayMode->setObjectName(QStringLiteral("canDisplayMode"));
    toolbar->addWidget(m_displayMode);
    auto *modeHelp = createFieldHelpButton(FieldHelpTopic::CanMonitorModes, this);
    modeHelp->setObjectName(QStringLiteral("canMonitorHelp"));
    toolbar->addWidget(modeHelp);
    auto *limit = new QWidget(this);
    auto *limitLayout = new QHBoxLayout(limit);
    limitLayout->setContentsMargins(0, 0, 0, 0);
    limitLayout->addWidget(new FluentQt::CaptionLabel(tr("显示行数"), limit));
    m_maxMessages = new FluentQt::SpinBox(limit);
    m_maxMessages->setObjectName(QStringLiteral("canMaxMessages"));
    m_maxMessages->setRange(1, 50000);
    m_maxMessages->setKeyboardTracking(false);
    m_maxMessages->setValue(1000);
    m_maxMessages->setFixedWidth(160);
    limitLayout->addWidget(m_maxMessages);
    toolbar->addWidget(limit);
    m_autoScroll = new FluentQt::CheckBox(tr("自动滚动"), this);
    m_autoScroll->setObjectName(QStringLiteral("canAutoScroll"));
    toolbar->addWidget(m_autoScroll);
    m_pause = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Pause), this);
    m_pause->setObjectName(QStringLiteral("canPause"));
    m_pause->setCheckable(true);
    fluentToolTip(m_pause, tr("暂停显示"));
    toolbar->addWidget(m_pause);
    connect(m_pause, &QToolButton::toggled, this, [this](bool paused) {
        m_paused = paused;
        m_pause->setIcon(FluentQt::icon(paused ? FluentQt::FluentIcon::Play : FluentQt::FluentIcon::Pause));
        m_pause->setToolTip(paused ? tr("恢复显示") : tr("暂停显示"));
    });
    auto *clearBtn = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Delete), this);
    clearBtn->setObjectName(QStringLiteral("canClear"));
    fluentToolTip(clearBtn, tr("清空报文"));
    toolbar->addWidget(clearBtn);
    connect(clearBtn, &QToolButton::clicked, this, &CanMonitorWidget::clearRows);
    auto *inspect = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Search), this);
    inspect->setObjectName(QStringLiteral("inspectCanPacket"));
    fluentToolTip(inspect, tr("试解析所选"));
    inspect->setEnabled(false);
    toolbar->addWidget(inspect);
    const auto inspectRow = [this](const QModelIndex &index) {
        const auto *displayed = static_cast<const CanMonitorModel *>(m_sorted->sourceModel());
        displayed->inspect(m_sorted->mapToSource(index).row(), visibleWindow(this),
                           context() ? context()->receivePointAction() : SaveReceivedBinding{});
    };
    connect(inspect, &QToolButton::clicked, this, [this, inspectRow] { inspectRow(m_view->currentIndex()); });
    connect(m_view, &QTableView::doubleClicked, this, inspectRow);
    connect(m_view->selectionModel(), &QItemSelectionModel::currentChanged, inspect,
            [inspect](const QModelIndex &index) { inspect->setEnabled(index.isValid()); });
    auto *save = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Save), this);
    save->setObjectName(QStringLiteral("canExportCsv"));
    fluentToolTip(save, tr("导出当前筛选后的报文 (CSV)"));
    toolbar->addWidget(save);
    m_autoSave = new FluentQt::CheckBox(tr("自动保存"), this);
    m_autoSave->setObjectName(QStringLiteral("canAutoSave"));
    toolbar->addWidget(m_autoSave);
    m_captureFolder = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Folder), this);
    m_captureFolder->setObjectName(QStringLiteral("canCaptureFolder"));
    m_captureFolder->setAccessibleName(tr("自动保存目录"));
    fluentToolTip(m_captureFolder);
    toolbar->addWidget(m_captureFolder);
    connect(m_captureFolder, &QToolButton::clicked, this, &CanMonitorWidget::showRecordingDirectoryMenu);
    m_fileRowsRow = new QWidget(this);
    auto *fileRowsLayout = new QHBoxLayout(m_fileRowsRow);
    fileRowsLayout->setContentsMargins(0, 0, 0, 0);
    fileRowsLayout->addWidget(new FluentQt::CaptionLabel(tr("每文件行数"), m_fileRowsRow));
    m_autoSaveRows = new FluentQt::SpinBox(m_fileRowsRow);
    m_autoSaveRows->setObjectName(QStringLiteral("canAutoSaveRows"));
    m_autoSaveRows->setRange(1, 1000000);
    m_autoSaveRows->setKeyboardTracking(false);
    m_autoSaveRows->setFixedWidth(160);
    fileRowsLayout->addWidget(m_autoSaveRows);
    toolbar->addWidget(m_fileRowsRow);
    m_recorder = new CanRecorder(this);
    connect(m_autoSave, &QCheckBox::toggled, this, [this](bool enabled) {
        updateRecordingControls();
        if (enabled)
            chooseRecordingDirectory();
        updateRecording();
    });
    connect(m_autoSaveRows, qOverload<int>(&QSpinBox::valueChanged), this, [this] {
        if (m_recorder->isRecording())
            updateRecording();
    });
    connect(m_recorder, &CanRecorder::failed, this, [this](const QString &reason, quint64 unsaved, bool current) {
        if (current)
            m_autoSave->setChecked(false);
        if (context())
            context()->notify(current ? tr("CAN 自动保存已停止") : tr("上一段 CAN 自动保存失败"),
                              tr("%1；%2 帧未确认保存").arg(reason).arg(unsaved), NotifyType::Error, 6000);
    });
    layout->addLayout(toolbar);
    connect(save, &QToolButton::clicked, this, [this]() { chooseExportFile(); });
    connect(m_displayMode, &FluentQt::ComboBox::currentIndexChanged, this, [this]() { updateDisplayMode(); });
    connect(m_maxMessages, qOverload<int>(&QSpinBox::valueChanged), this, [this](int maximum) {
        const QScopedValueRollback<bool> layingOut(m_viewLayoutRunning, true);
        showLiveLog();
        m_model->setMaximumRows(maximum);
    });
    connect(m_autoScroll, &QCheckBox::toggled, this, [this](bool enabled) {
        if (enabled)
            m_followLogTail = true;
        scheduleViewLayout();
    });
    connect(m_view, &QWidget::customContextMenuRequested, this, [this](const QPoint &position) {
        auto *menu = new FluentQt::RoundMenu(this);
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        connect(menu->addAction(FluentQt::FluentIcon::Delete, tr("清空")), &QAction::triggered, this,
                &CanMonitorWidget::clearRows);
        connect(menu->addAction(FluentQt::FluentIcon::Save, tr("导出报文")), &QAction::triggered, this,
                [this]() { chooseExportFile(); });
        menu->exec(m_view->viewport()->mapToGlobal(position), true);
    });
    connect(m_idFilter, &FluentQt::LineEdit::textChanged, this, [this]() { updateFilter(); });
    connect(m_typeFilter, &FluentQt::ComboBox::currentIndexChanged, this, [this]() { updateFilter(); });
    m_refresh = new QTimer(this);
    m_refresh->setInterval(kMonitorRefreshMs);
    connect(m_refresh, &QTimer::timeout, this, &CanMonitorWidget::refreshRows);
    auto *scroll = m_view->verticalScrollBar();
    connect(scroll, &QScrollBar::valueChanged, this, [this, scroll](int value) {
        if (!m_viewLayoutRunning) {
            m_followLogTail = value == scroll->maximum();
            if (m_reviewLog && m_followLogTail && m_autoScroll->isChecked())
                scheduleViewLayout();
        }
        // Only large captures have unmeasured rows entering the viewport on scroll.
        if (m_sorted->rowCount() > kMonitorFullLayoutLimit)
            scheduleViewLayout();
    });
    connect(scroll, &QScrollBar::rangeChanged, this, &CanMonitorWidget::scheduleViewLayout);
    // Whatever moves or changes a row (a new one, a longer frame, a sort) can change which height it needs.
    for (auto signal : {&QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved}) {
        connect(m_sorted, signal, this, &CanMonitorWidget::scheduleViewLayout);
    }
    connect(m_sorted, &QAbstractItemModel::dataChanged, this, &CanMonitorWidget::scheduleViewLayout);
    connect(m_sorted, &QAbstractItemModel::layoutChanged, this, &CanMonitorWidget::scheduleViewLayout);
    connect(m_sorted, &QAbstractItemModel::modelReset, this, &CanMonitorWidget::scheduleViewLayout);
}

CanMonitorWidget::~CanMonitorWidget() { m_recorder->stop(); }

QString CanMonitorWidget::recordingDirectory() const
{
    if (m_captureDirectory.isEmpty()) {
        return QString();
    }
    if (!QDir::isRelativePath(m_captureDirectory)) {
        return QDir::cleanPath(m_captureDirectory);
    }
    QString baseDir = assetBaseDir();
    const auto isInsideTempPath = [](const QString &dirPath) {
        if (dirPath.isEmpty()) {
            return false;
        }
        const auto canonicalOrAbs = [](const QString &p) {
            const QFileInfo fi(p);
            const QString c = fi.canonicalFilePath();
            return QDir::cleanPath(c.isEmpty() ? fi.absoluteFilePath() : c);
        };
        const QString cleanDir = canonicalOrAbs(dirPath);
        const QString cleanTemp = canonicalOrAbs(QDir::tempPath());
        if (cleanDir.isEmpty() || cleanTemp.isEmpty()) {
            return false;
        }
#if defined(Q_OS_WIN)
        constexpr Qt::CaseSensitivity fsCase = Qt::CaseInsensitive;
#else
        constexpr Qt::CaseSensitivity fsCase = Qt::CaseSensitive;
#endif
        const QString tempPrefix =
            cleanTemp.endsWith(QLatin1Char('/')) ? cleanTemp : (cleanTemp + QLatin1Char('/'));
        return cleanDir.compare(cleanTemp, fsCase) == 0 || cleanDir.startsWith(tempPrefix, fsCase);
    };
    if (baseDir.isEmpty() || isInsideTempPath(baseDir)) {
        if (context() && !context()->deploymentDir().isEmpty()) {
            baseDir = context()->deploymentDir();
        } else if (isInsideTempPath(baseDir)) {
            const QString writableDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
            if (!writableDir.isEmpty()) {
                baseDir = writableDir;
            }
        }
    }
    return QDir(baseDir).absoluteFilePath(m_captureDirectory);
}

void CanMonitorWidget::showRecordingDirectoryMenu()
{
    const QString directory = recordingDirectory();
    auto *menu = new FluentQt::RoundMenu(this);
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    auto *open = menu->addAction(FluentQt::FluentIcon::Folder, tr("打开保存目录"));
    open->setEnabled(!directory.isEmpty());
    connect(open, &QAction::triggered, this, [this, directory] {
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(directory)) && context())
            context()->notify(tr("无法打开保存目录"), directory, NotifyType::Error);
    });
    connect(menu->addAction(FluentQt::FluentIcon::Edit, tr("更换保存目录…")), &QAction::triggered, this,
            [this] { chooseRecordingDirectory(true); });
    menu->exec(m_captureFolder->mapToGlobal(QPoint(0, m_captureFolder->height())), true);
}

void CanMonitorWidget::chooseRecordingDirectory(bool change)
{
    if (!context() || !m_autoSave->isChecked() || m_captureDialog || (!change && !m_captureDirectory.isEmpty()))
        return;
    auto *dialog = new QFileDialog(visibleWindow(this), tr("选择 CAN 自动保存目录"), recordingDirectory());
    m_captureDialog = dialog;
    connect(this, &QObject::destroyed, dialog, &QObject::deleteLater);
    dialog->setFileMode(QFileDialog::Directory);
    dialog->setOption(QFileDialog::ShowDirsOnly);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
        m_captureDialog.clear();
        if (result == QDialog::Accepted) {
            const QString directory = dialog->selectedFiles().value(0);
            if (directory != recordingDirectory()) {
                m_captureDirectory = directory;
                updateRecordingControls();
                updateRecording();
            }
        }
        if (m_captureDirectory.isEmpty()) {
            m_autoSave->setChecked(false);
        }
    });
    dialog->open();
}

void CanMonitorWidget::updateRecordingControls()
{
    const bool active = m_autoSave->isChecked();
    m_fileRowsRow->setVisible(active);
    m_captureFolder->setVisible(active);
    const QString directory = recordingDirectory();
    m_captureFolder->setToolTip(directory.isEmpty() ? tr("选择 CAN 自动保存目录") : directory);
}

void CanMonitorWidget::updateRecording()
{
    if (!context() || !m_autoSave->isChecked() || m_captureDirectory.isEmpty()) {
        m_recorder->stop();
        return;
    }
    m_recorder->start(recordingDirectory(), m_autoSaveRows->value());
}

void CanMonitorWidget::updateDisplayMode()
{
    const QScopedValueRollback<bool> layingOut(m_viewLayoutRunning, true);
    const bool scrolling = m_displayMode->currentIndex() == 1;
    const bool startsScrolling = scrolling && m_autoScroll->isHidden();
    showLiveLog();
    m_model->setScrolling(scrolling);
    m_view->setColumnHidden(CanMonitorModel::Period, scrolling);
    m_view->setColumnHidden(CanMonitorModel::Count, scrolling);
    m_view->setSortingEnabled(!scrolling);
    m_sorted->sort(scrolling ? -1 : CanMonitorModel::Id, Qt::AscendingOrder);
    m_autoScroll->setEnabled(scrolling);
    m_autoScroll->setVisible(scrolling);
    if (startsScrolling)
        m_followLogTail = true;
    scheduleViewLayout();
}

bool CanMonitorWidget::saveCsv(const QString &path, QString *error)
{
    // Include frames waiting for the next repaint; the proxy supplies the user's filter and sort order.
    refreshRows();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = file.errorString();
        }
        return false;
    }
    const auto writeRow = [&file](QStringList fields) {
        const auto line = canCsvLine(std::move(fields));
        return file.write(line) == line.size();
    };
    bool written = file.write("\xef\xbb\xbf", 3) == 3 && writeRow(m_model->csvHeaders());
    const int rows = m_reviewLog ? m_model->rowCount() : m_sorted->rowCount();
    for (int row = 0; written && row < rows; ++row) {
        // A held view is a chronological log. Export still reflects the current capture and filter.
        if (m_reviewLog && !m_sorted->accepts(*m_model, row))
            continue;
        const int sourceRow = m_reviewLog ? row : m_sorted->mapToSource(m_sorted->index(row, 0)).row();
        written = writeRow(m_model->csvRow(sourceRow));
    }
    if (!written || !file.commit()) {
        if (error) {
            *error = file.errorString();
        }
        return false;
    }
    return true;
}

void CanMonitorWidget::chooseExportFile()
{
    QString path = QFileDialog::getSaveFileName(visibleWindow(this), tr("导出报文"), QStringLiteral("can-messages.csv"),
                                                tr("CSV文件 (*.csv)"));
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".csv");
    }
    QString error;
    if (!saveCsv(path, &error) && context()) {
        context()->notify(tr("保存失败"), error, NotifyType::Error);
    }
}

void CanMonitorWidget::updateFilter()
{
    const QScopedValueRollback<bool> layingOut(m_viewLayoutRunning, true);
    QString error;
    const MonitorQuery query = MonitorQuery::parse(m_idFilter->text(), &error);
    m_idFilter->setError(!error.isEmpty());
    m_idFilter->setToolTip(error);
    showLiveLog();
    // Filtered rows change the set of row heights just like an insertion or removal.
    m_sorted->setFilter(query, CanMonitorModel::TypeFilter(m_typeFilter->currentIndex()));
}

void CanMonitorWidget::showEvent(QShowEvent *event)
{
    HmiWidget::showEvent(event);
    scheduleViewLayout();
}

void CanMonitorWidget::resizeEvent(QResizeEvent *event)
{
    HmiWidget::resizeEvent(event);
    scheduleViewLayout();
}

void CanMonitorWidget::refreshRows()
{
    const bool reading = !m_reviewLog && m_view->isVisible() && m_displayMode->currentIndex() == 1 &&
                         (!m_autoScroll->isChecked() || !m_followLogTail);
    const QPersistentModelIndex top = reading ? m_sorted->index(m_view->rowAt(0), 0) : QModelIndex();
    const int offset = logTopOffset(top);
    const QScopedValueRollback<bool> layingOut(m_viewLayoutRunning, true);
    if (top.isValid() && m_sorted->mapToSource(top).row() < m_model->pendingLogEvictions()) {
        m_reviewLog = m_model;
        m_model = m_reviewLog->continueLog(this);
    }
    const bool changed = m_model->refresh();
#ifdef FHMI_CAN_DIAGNOSTICS
    if (changed) {
        CanDiagnostics::record("monitor_updated", {{"monitor", QString::number(quintptr(m_model), 16)},
                                                     {"rows", m_model->rowCount()}});
    }
#endif
    if (!changed || m_reviewLog)
        return;
    restoreLogTop(top, offset);
    scheduleViewLayout();
}

void CanMonitorWidget::clearRows()
{
    const QScopedValueRollback<bool> layingOut(m_viewLayoutRunning, true);
    m_followLogTail = true;
    m_model->clear();
    showLiveLog();
}

void CanMonitorWidget::showLiveLog()
{
    if (!m_reviewLog)
        return;
    m_sorted->setSourceModel(m_model);
    delete std::exchange(m_reviewLog, nullptr);
}

int CanMonitorWidget::logTopOffset(const QModelIndex &top) const
{
    return top.isValid() && m_view->verticalScrollMode() == QAbstractItemView::ScrollPerPixel
        ? -m_view->visualRect(top).top() : 0;
}

void CanMonitorWidget::restoreLogTop(const QModelIndex &top, int offset)
{
    if (!top.isValid() || (top.row() == m_view->rowAt(0) && offset == logTopOffset(top)))
        return;
    m_view->scrollTo(top, QAbstractItemView::PositionAtTop);
    if (offset > 0) {
        auto *scroll = m_view->verticalScrollBar();
        scroll->setValue(scroll->value() + std::min(offset, m_view->rowHeight(top.row()) - 1));
    }
}

void CanMonitorWidget::scheduleViewLayout()
{
    if (!isVisible() || m_viewLayoutPending)
        return;
    m_viewLayoutPending = true;
    // Let the tab finish showing its children before touching the table. The model and recorder
    // still receive frames while the page is hidden.
    QTimer::singleShot(0, this, [this]() {
        if (m_view->isVisible()) {
            const QScopedValueRollback<bool> layingOut(m_viewLayoutRunning, true);
            const bool scrolling = m_displayMode->currentIndex() == 1;
            const bool follow = scrolling && m_autoScroll->isChecked() && m_followLogTail;
            const QModelIndex top = scrolling && !follow ? m_sorted->index(m_view->rowAt(0), 0) : QModelIndex();
            const int offset = logTopOffset(top);
            if (follow) {
                showLiveLog();
                m_view->scrollToBottom();
            }
            const bool resized = fitRowHeights();
            if (resized) {
                if (follow)
                    m_view->scrollToBottom();
                else
                    restoreLogTop(top, offset);
            }
        }
        // Resizing and scrolling can emit signals synchronously. They belong to this same update.
        m_viewLayoutPending = false;
    });
}

bool CanMonitorWidget::fitRowHeights()
{
    QHeaderView *header = m_view->verticalHeader();
    const int base = header->defaultSectionSize();
    QFont itemFont;
    itemFont.setFamilies(FluentQt::FluentConfig::instance()->fontFamilies());
    itemFont.setPixelSize(13);
    const QFontMetrics itemMetrics(itemFont);
    const int lineHeight = itemMetrics.lineSpacing();
    const int maxHeight = base + (CanMonitorModel::MaxDataLines - 1) * lineHeight;
    const int rowCount = m_sorted->rowCount();
    int first = 0;
    int last = rowCount - 1;
    if (rowCount > kMonitorFullLayoutLimit) {
        // Keep the next few rows ready without measuring an entire large capture.
        const int viewportHeight = m_view->viewport()->height();
        first = std::max(0, m_view->rowAt(0));
        const int bottom = m_view->rowAt(viewportHeight - 1);
        const int visibleLast = bottom >= 0 ? bottom : first + viewportHeight / std::max(1, base) + 1;
        last = std::min(rowCount - 1, visibleLast + 12);
    }
    QStyleOptionViewItem opt;
    opt.initFrom(m_view);
    opt.widget = m_view;
    opt.features |= QStyleOptionViewItem::WrapText;
    opt.textElideMode = Qt::ElideNone;
    const int wrapColumns[] = {CanMonitorModel::Data, CanMonitorModel::Name, CanMonitorModel::Connection,
                               CanMonitorModel::Signals};
    bool resized = false;
    for (int row = first; row <= last; ++row) {
        const int lines = m_sorted->index(row, 0).data(CanMonitorModel::LinesRole).toInt();
        int height = lines > 1 ? base + (lines - 1) * lineHeight : base;
        for (const int col : wrapColumns) {
            if (col >= m_sorted->columnCount() || m_view->isColumnHidden(col))
                continue;
            const int colWidth = m_view->columnWidth(col);
            if (colWidth <= 0)
                continue;
            const QModelIndex idx = m_sorted->index(row, col);
            const QString cellText = idx.data(Qt::DisplayRole).toString();
            if (cellText.isEmpty())
                continue;
            opt.rect = QRect(0, 0, colWidth, base);
            const int delegateHeight = m_view->itemDelegateForIndex(idx)->sizeHint(opt, idx).height();
            const int textWidth = std::max(20, colWidth - 36);
            const int metricsHeight =
                itemMetrics.boundingRect(QRect(0, 0, textWidth, 10000),
                                         Qt::TextWordWrap | Qt::TextWrapAnywhere, cellText).height() + 18;
            height = std::max({height, delegateHeight, metricsHeight});
        }
        height = std::min(height, maxHeight);
        if (header->sectionSize(row) != height) {
            header->resizeSection(row, height);
            resized = true;
        }
    }
    return resized;
}

void CanMonitorWidget::apply()
{
    const QSignalBlocker modeBlock(m_displayMode), maximumBlock(m_maxMessages), scrollBlock(m_autoScroll),
        saveBlock(m_autoSave), fileRowsBlock(m_autoSaveRows);
    showLiveLog();
    m_captureDirectory = text("autoSaveDirectory").trimmed();
    m_autoSave->setChecked(flag("autoSave"));
    m_autoSaveRows->setValue(integer("autoSaveRows"));
    updateRecordingControls();
    selectValue(m_displayMode, text("displayMode"));
    m_maxMessages->setValue(std::clamp(integer("maxMessages"), 1, 50000));
    m_autoScroll->setChecked(flag("autoScroll"));
    m_model->setMaximumRows(m_maxMessages->value());
    updateDisplayMode();
    m_model->setShowSignals(flag("showSignals"));
    const bool showFilter = flag("showFilter");
    m_filterRow->setVisible(showFilter);
    if (!showFilter) {
        // A filter nobody can see would leave the table looking empty for no reason.
        m_idFilter->clear();
        m_typeFilter->setCurrentIndex(0);
    }
    QHeaderView *header = m_view->horizontalHeader();
    header->setStretchLastSection(true);
    // Wide enough for the widest thing a column holds, and for its header with the sort arrow. The cells are painted
    // in FluentQtWidgets' item font (its families at 13 px), not in the view's own font, which can be smaller
    // (Windows' 9 pt Segoe UI is 12 px; the extended IDs and the data were cut off): measure with the larger.
    QFont itemFont;
    itemFont.setFamilies(FluentQt::FluentConfig::instance()->fontFamilies());
    itemFont.setPixelSize(13);
    const QFontMetrics item(itemFont);
    const QFontMetrics own = m_view->fontMetrics();
    const QFontMetrics head(header->font());
    const auto advance = [&](const QString &text) {
        return std::max(item.horizontalAdvance(text), own.horizontalAdvance(text));
    };
    // Allow the Fluent cell padding and font fallback rounding; headers also need room for the sort arrow.
    const int cellPad = 44;
    const int headPad = 36;
    const auto fit = [&](int column, int contentWidth) {
        const QString title = m_model->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString();
        const int titleWidth = std::max(head.horizontalAdvance(title), item.horizontalAdvance(title));
        return std::max(contentWidth + cellPad, titleWidth + headPad);
    };
    // Hex is measured with D, one of its widest digits (0x18FF50E5 is wider than 0x18FF1001); an extended ID starts
    // with 0 or 1.
    const int widths[] = {
        fit(CanMonitorModel::Sequence, advance(QStringLiteral("99999999"))),
        fit(CanMonitorModel::Time, advance(QStringLiteral("00:00:00.000"))),
        fit(CanMonitorModel::Id, advance(QStringLiteral("0x1DDDDDDD"))),
        fit(CanMonitorModel::Direction, advance(QStringLiteral("00"))),
        fit(CanMonitorModel::Type, advance(QStringLiteral("TP (255)"))),
        fit(CanMonitorModel::Length, advance(QStringLiteral("00000"))),
        fit(CanMonitorModel::Data, advance(QStringLiteral("DD DD DD DD DD DD DD DD"))),
        fit(CanMonitorModel::Period, advance(QStringLiteral("0000.0"))),
        fit(CanMonitorModel::Count, advance(QStringLiteral("0,000,000"))),
        fit(CanMonitorModel::Name, advance(QStringLiteral("MessageName_00"))),
        fit(CanMonitorModel::Connection, advance(QStringLiteral("#0 CAN0"))),
        fit(CanMonitorModel::Signals, advance(QStringLiteral("Signal_A=100.0 V, Signal_B=200.0 A"))),
    };
    m_updatingColumns = true;
    for (int column = 0; column < int(std::size(widths)) && column < m_model->columnCount(); ++column) {
        header->setSectionResizeMode(column, QHeaderView::Interactive);
        if (!m_userResizedColumns[size_t(column)])
            header->resizeSection(column, widths[column]);
    }
    if (CanMonitorModel::Signals < m_model->columnCount())
        header->setSectionResizeMode(CanMonitorModel::Signals, QHeaderView::Interactive);
    m_updatingColumns = false;
    scheduleViewLayout();
}

void CanMonitorWidget::onAttached()
{
    rememberViewOption(m_displayMode, QStringLiteral("displayMode"));
    rememberViewOption(m_maxMessages, QStringLiteral("maxMessages"));
    rememberViewOption(m_autoScroll, QStringLiteral("autoScroll"));
    // The first CAN link to connect starts afresh; a second card connecting keeps what the first one has shown.
    live(connect(context()->hub(), &CommHub::canLinkConnected, this, [this](CanLink *link) {
        if (!receiveRoute().accepts(link ? link->dataSource() : DataSource{})) return;
        const auto connected = context()->hub()->connectedCanLinks(receiveRoute());
        const bool others = std::any_of(connected.cbegin(), connected.cend(), [link](const CanLink *other) {
            return other != link;
        });
        if (!others) {
            clearRows();
        }
        if (!m_recorder->isRecording())
            updateRecording();
    }));
    live(
        connect(context()->hub(), &CommHub::canFrames, this,
                [this](CanLink *link, const QList<CanFrame> &frames, bool sent, const DataSource &source) {
                    if (!receiveRoute().accepts(source)) return;
                    m_recorder->append(frames, sent, source, link ? link->description() : QString(), link ? link->signalSet() : nullptr);
                    if (!m_paused)
                        m_model->add(link, frames, sent, source);
                }));
    live(connect(context()->hub(), &CommHub::linkDisconnected, this, [this] {
        if (context()->hub()->connectedCanLinks(receiveRoute()).isEmpty()) m_recorder->stop();
    }));
    chooseRecordingDirectory();
    updateRecording();
    m_refresh->start();
}

void CanMonitorWidget::onDetached()
{
    delete m_captureDialog.data();
    m_recorder->stop();
    m_refresh->stop();
    clearRows();
}

} // namespace fhmi
