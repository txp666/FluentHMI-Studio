#include "designer/automation_rule_editor.h"

#include "core/ads_protocol.h"
#include "core/binding.h"
#include "core/command_encoder.h"
#include "core/frame_templates.h"
#include "core/i18n.h"
#include "core/mc_protocol.h"
#include "core/opcua.h"
#include "core/project_logic.h"
#include "core/s7.h"
#include "core/scpi.h"
#include "core/sidecar_plugin.h"
#include "core/widget_rules.h"
#include "designer/connection_source_edit.h"
#include "designer/project_logic_dialog.h"
#include "runtime/app_dialog.h"
#include "runtime/field_help.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <QtCore/QCoreApplication>
#include <QtCore/QJsonDocument>
#include <QtCore/QLocale>
#include <QtCore/QPersistentModelIndex>
#include <QtCore/QTimer>
#include <QtWidgets/QSplitter>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QUuid>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QStyle>
#include <algorithm>
#include <utility>

namespace fhmi {
namespace {
QString tr(const char *text) { return QCoreApplication::translate("fhmi", text); }

QString optionLabel(const QList<AutomationOption> &options, const QString &key)
{
    for (const auto &option : options)
        if (option.key == key)
            return tr(option.label);
    return key;
}

QPushButton *barButton(QHBoxLayout *bar, const QString &label, const QString &name)
{
    auto *button = new FluentQt::PushButton(label);
    button->setObjectName(name);
    bar->addWidget(button);
    return button;
}

struct PageChoice
{
    QJsonObject scope;
    QString label;
};

QList<PageChoice> pageChoices(const Project &project)
{
    QList<PageChoice> choices;
    visitWidgets(project.widgets, [&](const QJsonObject &widget) {
        if (widget.value(QStringLiteral("type")).toString() == u"TabWidget") {
            const auto id = widget.value(QStringLiteral("id")).toString();
            const auto props = widget.value(QStringLiteral("properties")).toObject();
            const auto names = tabNames(props.value(QStringLiteral("tabNames")).toString());
            for (int index = 0; index < names.size(); ++index)
                choices.append({{{QStringLiteral("tabWidgetId"), id}, {QStringLiteral("tabIndex"), index}},
                                tr("%1 · %2 (第 %3 页)").arg(id, names.at(index)).arg(index + 1)});
        }
        return true;
    });
    return choices;
}

QJsonObject ruleScope(const QJsonObject &rule)
{
    if (rule.value(QStringLiteral("tabWidgetId")).toString().isEmpty())
        return {};
    return {{QStringLiteral("tabWidgetId"), rule.value(QStringLiteral("tabWidgetId"))},
            {QStringLiteral("tabIndex"), rule.value(QStringLiteral("tabIndex"))}};
}

QString missingPage(const QJsonObject &scope)
{
    const auto id = scope.value(QStringLiteral("tabWidgetId")).toString();
    const int index = scope.value(QStringLiteral("tabIndex")).toInt(-1);
    return index < 0 ? tr("%1 · 页面已删除").arg(id) : tr("%1 · 第 %2 页（不存在）").arg(id).arg(index + 1);
}

QStringList oneShotCommandModes()
{
    static const QStringList modes = {
        QStringLiteral("文本"), // i18n: value
        QStringLiteral("HEX"),
        QStringLiteral("JSON"),
        QStringLiteral("Modbus"),
        QStringLiteral("CAN"),
        QStringLiteral("S7"),
        ParseMode::OpcUa,
        ParseMode::Mc,
        ParseMode::Scpi,
        ParseMode::Plugin,
        ParseMode::Ads,
    };
    return modes;
}

QStringList newlineOptions()
{
    static const QStringList opts = {
        QStringLiteral("无"), // i18n: value
        QStringLiteral("\\r\\n"),
        QStringLiteral("\\n"),
        QStringLiteral("\\r"),
    };
    return opts;
}

QString compactPayload(const QString &text, int maxLen = 44)
{
    QString clean = text;
    clean.replace(u'\r', QStringLiteral("\\r")).replace(u'\n', QStringLiteral("\\n"));
    if (clean.size() > maxLen)
        return clean.left(maxLen - 1) + QChar(0x2026);
    return clean;
}

QString jsonScalarText(const QJsonValue &value, const QString &fallback = {})
{
    if (value.isString())
        return value.toString();
    if (value.isBool())
        return value.toBool() ? QStringLiteral("1") : QStringLiteral("0");
    if (value.isDouble())
        return QString::number(value.toDouble(), 'g', QLocale::FloatingPointShortest);
    return fallback;
}

class CommandSpecDialog : public AppDialog
{
  public:
    CommandSpecDialog(const QJsonObject &initialSpec, const Project &draft, QWidget *parent);
    QJsonObject spec() const;

  private:
    void refreshTemplates();
    void refreshSources();
    void refreshVisibility();
    bool validateSpec();

    const Project &m_draft;
    QJsonObject m_baseSpec;
    QString m_initialMode;
    QFormLayout *m_form = nullptr;
    ConnectionSourceEdit *m_target = nullptr;
    FluentQt::LineEdit *m_endpoint = nullptr;
    FluentQt::ComboBox *m_mode = nullptr;
    FluentQt::ComboBox *m_template = nullptr;
    FluentQt::LineEdit *m_command = nullptr;
    FluentQt::ComboBox *m_newline = nullptr;
    FluentQt::LineEdit *m_header = nullptr;
    FluentQt::LineEdit *m_tail = nullptr;
    FluentQt::SpinBox *m_mbSlave = nullptr;
    FluentQt::ComboBox *m_mbFunc = nullptr;
    FluentQt::SpinBox *m_mbAddress = nullptr;
    FluentQt::SpinBox *m_mbBit = nullptr;
    FluentQt::ComboBox *m_mbBitAction = nullptr;
    FluentQt::ComboBox *m_mbDataType = nullptr;
    FluentQt::ComboBox *m_mbRegOrder = nullptr;
    FluentQt::LineEdit *m_mbValue = nullptr;
    FluentQt::LineEdit *m_canId = nullptr;
    FluentQt::CheckBox *m_canFd = nullptr;
    FluentQt::CaptionLabel *m_canNote = nullptr;
    FluentQt::LineEdit *m_s7Address = nullptr;
    FluentQt::ComboBox *m_s7Type = nullptr;
    FluentQt::LineEdit *m_s7Value = nullptr;
    FluentQt::LineEdit *m_opcuaNodeId = nullptr;
    FluentQt::ComboBox *m_opcuaType = nullptr;
    FluentQt::LineEdit *m_opcuaValue = nullptr;
    FluentQt::LineEdit *m_mcAddress = nullptr;
    FluentQt::ComboBox *m_mcType = nullptr;
    FluentQt::ComboBox *m_mcWordOrder = nullptr;
    FluentQt::LineEdit *m_mcValue = nullptr;
    FluentQt::LineEdit *m_scpiCommand = nullptr;
    FluentQt::LineEdit *m_scpiValue = nullptr;
    FluentQt::LineEdit *m_pluginAddress = nullptr;
    FluentQt::ComboBox *m_pluginType = nullptr;
    FluentQt::LineEdit *m_pluginValue = nullptr;
    FluentQt::LineEdit *m_adsAddress = nullptr;
    FluentQt::ComboBox *m_adsType = nullptr;
    FluentQt::LineEdit *m_adsValue = nullptr;
    FluentQt::CaptionLabel *m_problem = nullptr;
    QString m_initialTarget;
    bool m_updating = false;
};

CommandSpecDialog::CommandSpecDialog(const QJsonObject &initialSpec, const Project &draft, QWidget *parent)
    : AppDialog(tr("配置发送设备指令"), parent), m_draft(draft), m_baseSpec(initialSpec)
{
    setObjectName(QStringLiteral("automationCommandSpecDialog"));
    setPreferredSize(QSize(560, 480));
    m_initialTarget = initialSpec.value(QStringLiteral("commandTargetId")).toString();
    m_initialMode = initialSpec.value(QStringLiteral("commandMode")).toString(QStringLiteral("文本")); // i18n: value

    auto *scroll = new FluentQt::ScrollArea(widget());
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *container = new QWidget(scroll);
    container->setObjectName(QStringLiteral("commandSpecScrollContainer"));
    container->setAutoFillBackground(false);
    container->setStyleSheet(QStringLiteral("QWidget#commandSpecScrollContainer { background: transparent; }"));
    m_form = new QFormLayout(container);
    m_form->setContentsMargins(0, 0, 8, 0);
    m_form->setVerticalSpacing(8);
    m_form->setHorizontalSpacing(12);
    scroll->setWidget(container);
    scroll->enableTransparentBackground();
    scroll->viewport()->setAutoFillBackground(false);
    scroll->viewport()->setStyleSheet(QStringLiteral("background: transparent;"));
    viewLayout()->addWidget(scroll, 1);

    m_mode = new FluentQt::ComboBox(container);
    m_mode->setObjectName(QStringLiteral("commandSpecMode"));
    for (const QString &mode : oneShotCommandModes())
        m_mode->addItem(translated(mode), {}, mode);
    const QString initMode = initialSpec.value(QStringLiteral("commandMode")).toString(QStringLiteral("文本")); // i18n: value
    const int modeIdx = m_mode->findData(initMode);
    m_mode->setCurrentIndex(modeIdx >= 0 ? modeIdx : 0);
    m_form->addRow(tr("发送模式"), m_mode);

    m_target = new ConnectionSourceEdit(container, ConnectionSourceEdit::Purpose::Send);
    m_target->setObjectName(QStringLiteral("commandSpecTarget"));
    m_form->addRow(tr("目标连接"), m_target);

    m_endpoint = new FluentQt::LineEdit(container);
    m_endpoint->setObjectName(QStringLiteral("commandSpecEndpoint"));
    m_endpoint->setText(initialSpec.value(QStringLiteral("commandEndpoint")).toString());
    m_target->bindEndpointEditor(m_endpoint);
    m_form->addRow(tr("目标子通道"), m_endpoint);

    m_template = new FluentQt::ComboBox(container);
    m_template->setObjectName(QStringLiteral("commandSpecTemplate"));
    refreshTemplates();
    m_form->addRow(tr("发送帧模板"), m_template);

    m_canId = new FluentQt::LineEdit(container);
    m_canId->setObjectName(QStringLiteral("commandSpecCanId"));
    m_canId->setPlaceholderText(tr("DBC 报文名或 0x123"));
    m_canId->setText(initialSpec.value(QStringLiteral("canId")).toString());
    m_form->addRow(tr("CAN 报文"), m_canId);

    m_command = new FluentQt::LineEdit(container);
    m_command->setObjectName(QStringLiteral("commandSpecCommand"));
    m_command->setPlaceholderText(tr("如 STOP 或 AA 55 01"));
    m_command->setText(initialSpec.value(QStringLiteral("command")).toString());
    m_form->addRow(tr("发送内容"), m_command);

    m_newline = new FluentQt::ComboBox(container);
    m_newline->setObjectName(QStringLiteral("commandSpecNewline"));
    for (const QString &nl : newlineOptions())
        m_newline->addItem(nl == QStringLiteral("无") ? tr("无") : nl, {}, nl); // i18n: value
    const bool isJson = initMode == QStringLiteral("JSON");
    QString initNl = isJson
        ? initialSpec.value(QStringLiteral("commandJsonNewline")).toString(QStringLiteral("无")) // i18n: value
        : initialSpec.value(QStringLiteral("commandNewline")).toString(QStringLiteral("\\r\\n"));
    initNl.replace(u'\r', QStringLiteral("\\r")).replace(u'\n', QStringLiteral("\\n"));
    selectValue(m_newline, initNl.isEmpty() ? QStringLiteral("无") : initNl); // i18n: value
    m_form->addRow(tr("换行符"), m_newline);

    m_header = new FluentQt::LineEdit(container);
    m_header->setObjectName(QStringLiteral("commandSpecHeader"));
    m_header->setPlaceholderText(tr("可选，如 AA 55"));
    m_header->setText(initialSpec.value(QStringLiteral("frameHeader")).toString());
    m_form->addRow(tr("帧头(HEX)"), m_header);

    m_tail = new FluentQt::LineEdit(container);
    m_tail->setObjectName(QStringLiteral("commandSpecTail"));
    m_tail->setPlaceholderText(tr("可选，如 0D 0A"));
    m_tail->setText(initialSpec.value(QStringLiteral("frameTail")).toString());
    m_form->addRow(tr("帧尾(HEX)"), m_tail);

    m_canFd = new FluentQt::CheckBox(tr("CAN FD 帧"), container);
    m_canFd->setObjectName(QStringLiteral("commandSpecCanFd"));
    m_canFd->setChecked(initialSpec.value(QStringLiteral("canFd")).toBool());
    m_form->addRow(QString(), m_canFd);

    m_canNote = new FluentQt::CaptionLabel(tr("到期动作强制单次发送（忽略 DBC 循环周期）"), container);
    m_canNote->setWordWrap(true);
    m_form->addRow(QString(), m_canNote);

    m_mbSlave = new FluentQt::SpinBox(container);
    m_mbSlave->setObjectName(QStringLiteral("commandSpecMbSlave"));
    m_mbSlave->setRange(1, 247);
    m_mbSlave->setValue(initialSpec.value(QStringLiteral("mbSlave")).toInt(1));
    m_form->addRow(tr("从站地址"), m_mbSlave);

    m_mbFunc = new FluentQt::ComboBox(container);
    m_mbFunc->setObjectName(QStringLiteral("commandSpecMbFunc"));
    const QString initFunc =
        initialSpec.value(QStringLiteral("mbFunc")).toString(CommandEncoder::functionOptions({0x06}).first());
    const QList<int> writeFuncs{0x05, 0x06, 0x0F, 0x10};
    for (const QString &opt : CommandEncoder::functionOptions(writeFuncs))
        m_mbFunc->addItem(translated(opt), {}, opt);
    if (m_mbFunc->findData(initFunc) < 0 && CommandEncoder::functionOptions().contains(initFunc))
        m_mbFunc->addItem(translated(initFunc), {}, initFunc);
    selectValue(m_mbFunc, initFunc);
    m_form->addRow(tr("功能码"), m_mbFunc);

    m_mbAddress = new FluentQt::SpinBox(container);
    m_mbAddress->setObjectName(QStringLiteral("commandSpecMbAddress"));
    m_mbAddress->setRange(0, 65535);
    m_mbAddress->setValue(initialSpec.value(QStringLiteral("mbAddress")).toInt(0));
    m_form->addRow(tr("寄存器地址"), m_mbAddress);

    m_mbBit = new FluentQt::SpinBox(container);
    m_mbBit->setObjectName(QStringLiteral("commandSpecMbBit"));
    m_mbBit->setRange(-1, 15);
    m_mbBit->setValue(initialSpec.value(QStringLiteral("mbBit")).toInt(CommandEncoder::WholeRegister));
    m_form->addRow(tr("位号"), m_mbBit);

    m_mbBitAction = new FluentQt::ComboBox(container);
    m_mbBitAction->setObjectName(QStringLiteral("commandSpecMbBitAction"));
    for (const QString &act : CommandEncoder::bitActions())
        m_mbBitAction->addItem(translated(act), {}, act);
    selectValue(m_mbBitAction,
                initialSpec.value(QStringLiteral("mbBitAction")).toString(CommandEncoder::bitActions().first()));
    m_form->addRow(tr("位操作"), m_mbBitAction);

    m_mbDataType = new FluentQt::ComboBox(container);
    m_mbDataType->setObjectName(QStringLiteral("commandSpecMbDataType"));
    for (const QString &dt : CommandEncoder::dataTypes())
        m_mbDataType->addItem(dt, {}, dt);
    selectValue(m_mbDataType, initialSpec.value(QStringLiteral("mbDataType")).toString(QStringLiteral("uint16")));
    m_form->addRow(tr("数据类型"), m_mbDataType);

    m_mbRegOrder = new FluentQt::ComboBox(container);
    m_mbRegOrder->setObjectName(QStringLiteral("commandSpecMbRegOrder"));
    for (const QString &ord : CommandEncoder::registerOrders())
        m_mbRegOrder->addItem(ord, {}, ord);
    selectValue(m_mbRegOrder,
                initialSpec.value(QStringLiteral("mbRegOrder")).toString(CommandEncoder::registerOrders().first()));
    m_form->addRow(tr("寄存器序"), m_mbRegOrder);

    m_mbValue = new FluentQt::LineEdit(container);
    m_mbValue->setObjectName(QStringLiteral("commandSpecMbValue"));
    m_mbValue->setText(jsonScalarText(initialSpec.value(QStringLiteral("mbValue")), QStringLiteral("1")));
    m_form->addRow(tr("写入值 / 参数"), m_mbValue);

    const auto s7Obj = initialSpec.value(QStringLiteral("s7Command")).toObject();
    m_s7Address = new FluentQt::LineEdit(container);
    m_s7Address->setObjectName(QStringLiteral("commandSpecS7Address"));
    m_s7Address->setPlaceholderText(QStringLiteral("DB1.DBX0.0 / DB1.DBD4"));
    m_s7Address->setText(s7Obj.value(QStringLiteral("address")).toString());
    m_form->addRow(tr("地址"), m_s7Address);

    m_s7Type = new FluentQt::ComboBox(container);
    m_s7Type->setObjectName(QStringLiteral("commandSpecS7Type"));
    for (const QString &dt : S7::dataTypes())
        m_s7Type->addItem(dt, {}, dt);
    selectValue(m_s7Type, s7Obj.value(QStringLiteral("dataType")).toString(QStringLiteral("BOOL")));
    m_form->addRow(tr("数据类型"), m_s7Type);

    m_s7Value = new FluentQt::LineEdit(container);
    m_s7Value->setObjectName(QStringLiteral("commandSpecS7Value"));
    m_s7Value->setText(s7Obj.value(QStringLiteral("value")).isUndefined()
                            ? QStringLiteral("0")
                            : s7Obj.value(QStringLiteral("value")).toVariant().toString());
    m_form->addRow(tr("写入值"), m_s7Value);

    const auto opcObj = initialSpec.value(QStringLiteral("opcuaCommand")).toObject();
    m_opcuaNodeId = new FluentQt::LineEdit(container);
    m_opcuaNodeId->setObjectName(QStringLiteral("commandSpecOpcUaNodeId"));
    m_opcuaNodeId->setPlaceholderText(QStringLiteral("ns=2;s=Motor.Stop"));
    m_opcuaNodeId->setText(opcObj.value(QStringLiteral("nodeId")).toString());
    m_form->addRow(QStringLiteral("NodeId"), m_opcuaNodeId);

    m_opcuaType = new FluentQt::ComboBox(container);
    m_opcuaType->setObjectName(QStringLiteral("commandSpecOpcUaType"));
    for (const QString &dt : OpcUa::dataTypes())
        m_opcuaType->addItem(dt, {}, dt);
    selectValue(m_opcuaType, opcObj.value(QStringLiteral("dataType")).toString(QStringLiteral("bool")));
    m_form->addRow(tr("数据类型"), m_opcuaType);

    m_opcuaValue = new FluentQt::LineEdit(container);
    m_opcuaValue->setObjectName(QStringLiteral("commandSpecOpcUaValue"));
    m_opcuaValue->setText(opcObj.value(QStringLiteral("value")).isUndefined()
                              ? QStringLiteral("0")
                              : opcObj.value(QStringLiteral("value")).toVariant().toString());
    m_form->addRow(tr("写入值"), m_opcuaValue);

    const auto mcObj = initialSpec.value(QStringLiteral("mcCommand")).toObject();
    m_mcAddress = new FluentQt::LineEdit(container);
    m_mcAddress->setObjectName(QStringLiteral("commandSpecMcAddress"));
    m_mcAddress->setPlaceholderText(QStringLiteral("D100 / M0"));
    m_mcAddress->setText(mcObj.value(QStringLiteral("address")).toString());
    m_form->addRow(tr("地址"), m_mcAddress);

    m_mcType = new FluentQt::ComboBox(container);
    m_mcType->setObjectName(QStringLiteral("commandSpecMcType"));
    for (const QString &dt : Mc::dataTypes())
        m_mcType->addItem(dt, {}, dt);
    selectValue(m_mcType, mcObj.value(QStringLiteral("dataType")).toString(QStringLiteral("uint16")));
    m_form->addRow(tr("数据类型"), m_mcType);

    m_mcWordOrder = new FluentQt::ComboBox(container);
    m_mcWordOrder->setObjectName(QStringLiteral("commandSpecMcWordOrder"));
    for (const QString &ord : Mc::wordOrders())
        m_mcWordOrder->addItem(ord, {}, ord);
    selectValue(m_mcWordOrder, mcObj.value(QStringLiteral("wordOrder")).toString(Mc::wordOrders().first()));
    m_form->addRow(tr("字序"), m_mcWordOrder);

    m_mcValue = new FluentQt::LineEdit(container);
    m_mcValue->setObjectName(QStringLiteral("commandSpecMcValue"));
    m_mcValue->setText(mcObj.value(QStringLiteral("value")).isUndefined()
                           ? QStringLiteral("0")
                           : mcObj.value(QStringLiteral("value")).toVariant().toString());
    m_form->addRow(tr("写入值"), m_mcValue);

    const auto scpiObj = initialSpec.value(QStringLiteral("scpiCommand")).toObject();
    m_scpiCommand = new FluentQt::LineEdit(container);
    m_scpiCommand->setObjectName(QStringLiteral("commandSpecScpiCommand"));
    m_scpiCommand->setPlaceholderText(QStringLiteral(":OUTP OFF"));
    const QString scpiTpl = scpiObj.value(QStringLiteral("writeTemplate")).toString();
    m_scpiCommand->setText(scpiTpl.isEmpty() ? scpiObj.value(QStringLiteral("command")).toString() : scpiTpl);
    m_form->addRow(tr("发送命令 / 模板"), m_scpiCommand);

    m_scpiValue = new FluentQt::LineEdit(container);
    m_scpiValue->setObjectName(QStringLiteral("commandSpecScpiValue"));
    m_scpiValue->setPlaceholderText(tr("含 {value} 占位符时填写"));
    m_scpiValue->setText(scpiObj.value(QStringLiteral("value")).isUndefined()
                             ? QString()
                             : scpiObj.value(QStringLiteral("value")).toVariant().toString());
    m_form->addRow(tr("写入值（可选）"), m_scpiValue);

    const auto pluginObj = initialSpec.value(QStringLiteral("pluginCommand")).toObject();
    m_pluginAddress = new FluentQt::LineEdit(container);
    m_pluginAddress->setObjectName(QStringLiteral("commandSpecPluginAddress"));
    m_pluginAddress->setText(pluginObj.value(QStringLiteral("address")).toString());
    m_form->addRow(tr("点位地址"), m_pluginAddress);

    m_pluginType = new FluentQt::ComboBox(container);
    m_pluginType->setObjectName(QStringLiteral("commandSpecPluginType"));
    for (const QString &dt : SidecarPlugin::dataTypes())
        m_pluginType->addItem(dt, {}, dt);
    selectValue(m_pluginType, pluginObj.value(QStringLiteral("dataType")).toString(QStringLiteral("int32")));
    m_form->addRow(tr("数据类型"), m_pluginType);

    m_pluginValue = new FluentQt::LineEdit(container);
    m_pluginValue->setObjectName(QStringLiteral("commandSpecPluginValue"));
    m_pluginValue->setText(pluginObj.value(QStringLiteral("value")).isUndefined()
                               ? QStringLiteral("0")
                               : pluginObj.value(QStringLiteral("value")).toVariant().toString());
    m_form->addRow(tr("写入值"), m_pluginValue);

    const auto adsObj = initialSpec.value(QStringLiteral("adsCommand")).toObject();
    m_adsAddress = new FluentQt::LineEdit(container);
    m_adsAddress->setObjectName(QStringLiteral("commandSpecAdsAddress"));
    m_adsAddress->setPlaceholderText(QStringLiteral("MAIN.bStop"));
    m_adsAddress->setText(adsObj.value(QStringLiteral("address")).toString());
    m_form->addRow(tr("符号 / 地址"), m_adsAddress);

    m_adsType = new FluentQt::ComboBox(container);
    m_adsType->setObjectName(QStringLiteral("commandSpecAdsType"));
    for (const QString &dt : Ads::dataTypes())
        m_adsType->addItem(dt, {}, dt);
    selectValue(m_adsType, adsObj.value(QStringLiteral("dataType")).toString(QStringLiteral("bool")));
    m_form->addRow(tr("数据类型"), m_adsType);

    m_adsValue = new FluentQt::LineEdit(container);
    m_adsValue->setObjectName(QStringLiteral("commandSpecAdsValue"));
    m_adsValue->setText(adsObj.value(QStringLiteral("value")).isUndefined()
                            ? QStringLiteral("0")
                            : adsObj.value(QStringLiteral("value")).toVariant().toString());
    m_form->addRow(tr("写入值"), m_adsValue);

    m_problem = new FluentQt::CaptionLabel(this);
    m_problem->setObjectName(QStringLiteral("commandSpecProblem"));
    m_problem->setTextFormat(Qt::PlainText);
    m_problem->setWordWrap(true);
    viewLayout()->addWidget(m_problem);

    refreshSources();
    refreshVisibility();

    const auto revalidate = [this] {
        if (!m_updating)
            validateSpec();
    };
    connect(m_mode, &FluentQt::ComboBox::currentIndexChanged, this, [this] {
        refreshTemplates();
        refreshSources();
        refreshVisibility();
        validateSpec();
    });
    connect(m_mbSlave, &QSpinBox::valueChanged, this, [this] {
        refreshSources();
        validateSpec();
    });
    connect(m_mbFunc, &FluentQt::ComboBox::currentIndexChanged, this, [this] {
        refreshSources();
        refreshVisibility();
        validateSpec();
    });
    connect(m_mbBit, &QSpinBox::valueChanged, this, [this] {
        refreshVisibility();
        validateSpec();
    });
    connect(m_mbDataType, &FluentQt::ComboBox::currentIndexChanged, this, [this] {
        refreshVisibility();
        validateSpec();
    });
    connect(m_target, &FluentQt::ComboBox::currentIndexChanged, this, [this] {
        m_initialTarget = selectedValue(m_target);
        refreshVisibility();
        validateSpec();
    });
    for (QLineEdit *edit : {m_endpoint, m_command, m_header, m_tail, m_mbValue, m_canId, m_s7Address, m_s7Value,
                            m_opcuaNodeId, m_opcuaValue, m_mcAddress, m_mcValue, m_scpiCommand, m_scpiValue,
                            m_pluginAddress, m_pluginValue, m_adsAddress, m_adsValue})
        connect(edit, &QLineEdit::textChanged, this, revalidate);
    for (FluentQt::ComboBox *combo : {m_template, m_newline, m_mbBitAction, m_mbRegOrder, m_s7Type, m_opcuaType,
                                      m_mcType, m_mcWordOrder, m_pluginType, m_adsType})
        connect(combo, &FluentQt::ComboBox::currentIndexChanged, this, revalidate);
    connect(m_mbAddress, &QSpinBox::valueChanged, this, revalidate);
    connect(m_canFd, &QCheckBox::toggled, this, revalidate);

    setValidator([this] { return validateSpec(); });
    validateSpec();
}

void CommandSpecDialog::refreshTemplates()
{
    const QString mode = selectedValue(m_mode);
    const QString requiredParser = FrameTemplates::sendParser(mode);
    const QString baseTpl = m_baseSpec.value(FrameTemplates::SendId).toString();
    const QString currentTpl = m_template->count() > 0 ? selectedValue(m_template) : baseTpl;
    const QSignalBlocker blocker(m_template);
    m_template->clear();
    m_template->addItem(tr("不使用模板"), {}, QString());
    if (!requiredParser.isEmpty()) {
        for (auto it = m_draft.frameTemplates.constBegin(); it != m_draft.frameTemplates.constEnd(); ++it) {
            const auto entry = FrameTemplates::find(m_draft.frameTemplates, it.key());
            if (!entry || entry->format.type != requiredParser)
                continue;
            m_template->addItem(entry->name.isEmpty() ? it.key() : entry->name, {}, it.key());
        }
    }
    if (!currentTpl.isEmpty() && m_template->findData(currentTpl) < 0 &&
        mode == m_initialMode && currentTpl == baseTpl) {
        if (const auto entry = FrameTemplates::find(m_draft.frameTemplates, currentTpl)) {
            const QString name = entry->name.isEmpty() ? currentTpl : entry->name;
            m_template->addItem(tr("%1（与当前模式不兼容）").arg(name), {}, currentTpl);
        } else {
            m_template->addItem(tr("%1（不存在）").arg(currentTpl), {}, currentTpl);
        }
    }
    if (m_template->findData(currentTpl) >= 0)
        selectValue(m_template, currentTpl);
    else
        m_template->setCurrentIndex(0);
}

void CommandSpecDialog::refreshSources()
{
    m_updating = true;
    const QString current = selectedValue(m_target).isEmpty() ? m_initialTarget : selectedValue(m_target);
    const auto filter = CommandEncoder::sendRouteFilter(spec(), u"PushButton");
    m_target->setSources(&m_draft, nullptr, filter, current);
    m_updating = false;
}

void CommandSpecDialog::refreshVisibility()
{
    const QString mode = selectedValue(m_mode);
    const bool isText = mode == QStringLiteral("文本"); // i18n: value
    const bool isHex = mode == QStringLiteral("HEX");
    const bool isJson = mode == QStringLiteral("JSON");
    const bool isMb = mode == QStringLiteral("Modbus");
    const bool isCan = mode == QStringLiteral("CAN");
    const bool isS7 = mode == QStringLiteral("S7");
    const bool isOpcUa = mode == ParseMode::OpcUa;
    const bool isMc = mode == ParseMode::Mc;
    const bool isScpi = mode == ParseMode::Scpi;
    const bool isPlugin = mode == ParseMode::Plugin;
    const bool isAds = mode == ParseMode::Ads;

    const bool showEndpoint =
        m_target->offersEndpoint() || !m_endpoint->text().trimmed().isEmpty();
    m_form->setRowVisible(m_endpoint, showEndpoint);
    m_form->setRowVisible(m_template, (isText || isHex || isJson || isCan) && m_template->count() > 1);
    m_form->setRowVisible(m_command, isText || isHex || isJson || isCan);
    m_form->setRowVisible(m_newline, isText || isJson);
    m_form->setRowVisible(m_header, isHex);
    m_form->setRowVisible(m_tail, isHex);
    m_form->setRowVisible(m_canId, isCan);
    m_form->setRowVisible(m_canFd, isCan);
    m_form->setRowVisible(m_canNote, isCan);

    const int fn = CommandEncoder::functionCode(selectedValue(m_mbFunc));
    const bool mbBitWrite = isMb && fn == 0x06 && m_mbBit->value() >= 0;
    m_form->setRowVisible(m_mbSlave, isMb);
    m_form->setRowVisible(m_mbFunc, isMb);
    m_form->setRowVisible(m_mbAddress, isMb);
    m_form->setRowVisible(m_mbBit, isMb && fn == 0x06);
    m_form->setRowVisible(m_mbBitAction, mbBitWrite);
    m_form->setRowVisible(m_mbDataType, isMb && (fn == 0x06 || fn == 0x10) && !mbBitWrite);
    m_form->setRowVisible(m_mbRegOrder, isMb && fn == 0x10 &&
                                            CommandEncoder::usesRegisterOrder(selectedValue(m_mbDataType)));
    m_form->setRowVisible(m_mbValue, isMb && !mbBitWrite);

    m_form->setRowVisible(m_s7Address, isS7);
    m_form->setRowVisible(m_s7Type, isS7);
    m_form->setRowVisible(m_s7Value, isS7);

    m_form->setRowVisible(m_opcuaNodeId, isOpcUa);
    m_form->setRowVisible(m_opcuaType, isOpcUa);
    m_form->setRowVisible(m_opcuaValue, isOpcUa);

    m_form->setRowVisible(m_mcAddress, isMc);
    m_form->setRowVisible(m_mcType, isMc);
    m_form->setRowVisible(m_mcWordOrder, isMc);
    m_form->setRowVisible(m_mcValue, isMc);

    m_form->setRowVisible(m_scpiCommand, isScpi);
    m_form->setRowVisible(m_scpiValue, isScpi);

    m_form->setRowVisible(m_pluginAddress, isPlugin);
    m_form->setRowVisible(m_pluginType, isPlugin);
    m_form->setRowVisible(m_pluginValue, isPlugin);

    m_form->setRowVisible(m_adsAddress, isAds);
    m_form->setRowVisible(m_adsType, isAds);
    m_form->setRowVisible(m_adsValue, isAds);
}

QJsonObject CommandSpecDialog::spec() const
{
    const QString mode = selectedValue(m_mode);
    const bool modeChanged = (mode != m_initialMode);
    QJsonObject out = m_baseSpec;
    if (modeChanged) {
        for (const char *key : {"command", "commandNewline", "commandJsonNewline", "frameHeader", "frameTail",
                                "sendFrameTemplateId", "sendUseTemplateFields", "sendFrameFieldBindings",
                                "sendFrameField", "sendFrameSequence", "sendValueExpression",
                                "sendFrameFields", "mbSlave", "mbFunc", "mbAddress", "mbBit", "mbBitAction",
                                "mbDataType", "mbRegOrder", "mbValue", "mbScale", "mbOffset", "mbInputId",
                                "mbWriteInputs", "canId", "canFd", "canCycle", "txFrame", "s7Command",
                                "opcuaCommand", "mcCommand", "scpiCommand", "pluginCommand", "adsCommand"}) {
            out.remove(QLatin1String(key));
        }
    }
    out.insert(QStringLiteral("commandMode"), mode);

    const QString target = selectedValue(m_target);
    if (target.isEmpty())
        out.remove(QStringLiteral("commandTargetId"));
    else
        out.insert(QStringLiteral("commandTargetId"), target);

    const QString endpoint = m_endpoint->text().trimmed();
    if (endpoint.isEmpty())
        out.remove(QStringLiteral("commandEndpoint"));
    else
        out.insert(QStringLiteral("commandEndpoint"), endpoint);

    const QString tplId = selectedValue(m_template);
    const auto syncTemplate = [&](bool allowed) {
        if (allowed && !tplId.isEmpty())
            out.insert(FrameTemplates::SendId, tplId);
        else
            out.remove(FrameTemplates::SendId);
    };

    if (mode == QStringLiteral("文本")) { // i18n: value
        syncTemplate(true);
        out.insert(QStringLiteral("command"), m_command->text());
        out.insert(QStringLiteral("commandNewline"), selectedValue(m_newline));
    } else if (mode == QStringLiteral("JSON")) {
        syncTemplate(true);
        out.insert(QStringLiteral("command"), m_command->text());
        out.insert(QStringLiteral("commandJsonNewline"), selectedValue(m_newline));
    } else if (mode == QStringLiteral("HEX")) {
        syncTemplate(true);
        const QString cmdText = m_command->text().trimmed();
        const bool usesFields = CommandEncoder::usesFrameFields(out) ||
                                out.value(QStringLiteral("sendFrameFields")).toBool();
        if (usesFields && cmdText.isEmpty())
            out.remove(QStringLiteral("command"));
        else
            out.insert(QStringLiteral("command"), cmdText);
        if (m_header->text().trimmed().isEmpty())
            out.remove(QStringLiteral("frameHeader"));
        else
            out.insert(QStringLiteral("frameHeader"), m_header->text().trimmed());
        if (m_tail->text().trimmed().isEmpty())
            out.remove(QStringLiteral("frameTail"));
        else
            out.insert(QStringLiteral("frameTail"), m_tail->text().trimmed());
    } else if (mode == QStringLiteral("Modbus")) {
        syncTemplate(false);
        const QString fnOpt = selectedValue(m_mbFunc);
        const int fn = CommandEncoder::functionCode(fnOpt);
        out.insert(QStringLiteral("mbSlave"), m_mbSlave->value());
        out.insert(QStringLiteral("mbFunc"), fnOpt);
        out.insert(QStringLiteral("mbAddress"), m_mbAddress->value());
        if (fn == 0x06) {
            out.insert(QStringLiteral("mbBit"), m_mbBit->value());
            if (m_mbBit->value() >= 0)
                out.insert(QStringLiteral("mbBitAction"), selectedValue(m_mbBitAction));
            else
                out.remove(QStringLiteral("mbBitAction"));
        } else {
            out.remove(QStringLiteral("mbBit"));
            out.remove(QStringLiteral("mbBitAction"));
        }
        out.insert(QStringLiteral("mbDataType"), selectedValue(m_mbDataType));
        out.insert(QStringLiteral("mbRegOrder"), selectedValue(m_mbRegOrder));
        out.insert(QStringLiteral("mbValue"), m_mbValue->text().trimmed());
    } else if (mode == QStringLiteral("CAN")) {
        syncTemplate(true);
        out.insert(QStringLiteral("canId"), m_canId->text().trimmed());
        out.insert(QStringLiteral("command"), m_command->text().trimmed());
        out.insert(QStringLiteral("canFd"), m_canFd->isChecked());
    } else if (mode == QStringLiteral("S7")) {
        QJsonObject obj = out.value(QStringLiteral("s7Command")).toObject();
        obj.insert(QStringLiteral("address"), m_s7Address->text().trimmed());
        obj.insert(QStringLiteral("dataType"), selectedValue(m_s7Type));
        obj.insert(QStringLiteral("value"), m_s7Value->text().trimmed());
        out.insert(QStringLiteral("s7Command"), obj);
    } else if (mode == ParseMode::OpcUa) {
        QJsonObject obj = out.value(QStringLiteral("opcuaCommand")).toObject();
        obj.insert(QStringLiteral("nodeId"), m_opcuaNodeId->text().trimmed());
        obj.insert(QStringLiteral("dataType"), selectedValue(m_opcuaType));
        obj.insert(QStringLiteral("value"), m_opcuaValue->text().trimmed());
        out.insert(QStringLiteral("opcuaCommand"), obj);
    } else if (mode == ParseMode::Mc) {
        QJsonObject obj = out.value(QStringLiteral("mcCommand")).toObject();
        obj.insert(QStringLiteral("address"), m_mcAddress->text().trimmed());
        obj.insert(QStringLiteral("dataType"), selectedValue(m_mcType));
        obj.insert(QStringLiteral("wordOrder"), selectedValue(m_mcWordOrder));
        obj.insert(QStringLiteral("value"), m_mcValue->text().trimmed());
        out.insert(QStringLiteral("mcCommand"), obj);
    } else if (mode == ParseMode::Scpi) {
        const QString cmdText = m_scpiCommand->text().trimmed();
        QJsonObject scpiObj = out.value(QStringLiteral("scpiCommand")).toObject();
        scpiObj.insert(QStringLiteral("command"), cmdText);
        scpiObj.insert(QStringLiteral("access"), QStringLiteral("W"));
        if (cmdText.contains(QStringLiteral("{value}")))
            scpiObj.insert(QStringLiteral("writeTemplate"), cmdText);
        else
            scpiObj.remove(QStringLiteral("writeTemplate"));
        if (m_scpiValue->text().trimmed().isEmpty())
            scpiObj.remove(QStringLiteral("value"));
        else
            scpiObj.insert(QStringLiteral("value"), m_scpiValue->text().trimmed());
        out.insert(QStringLiteral("scpiCommand"), scpiObj);
    } else if (mode == ParseMode::Plugin) {
        QJsonObject obj = out.value(QStringLiteral("pluginCommand")).toObject();
        obj.insert(QStringLiteral("address"), m_pluginAddress->text().trimmed());
        obj.insert(QStringLiteral("dataType"), selectedValue(m_pluginType));
        obj.insert(QStringLiteral("value"), m_pluginValue->text().trimmed());
        out.insert(QStringLiteral("pluginCommand"), obj);
    } else if (mode == ParseMode::Ads) {
        QJsonObject obj = out.value(QStringLiteral("adsCommand")).toObject();
        obj.insert(QStringLiteral("address"), m_adsAddress->text().trimmed());
        obj.insert(QStringLiteral("dataType"), selectedValue(m_adsType));
        obj.insert(QStringLiteral("value"), m_adsValue->text().trimmed());
        out.insert(QStringLiteral("adsCommand"), obj);
    }
    return out;
}

bool CommandSpecDialog::validateSpec()
{
    const QString problem =
        automationCommandSpecRouteProblem(spec(), m_draft.widgets, m_draft.parserType(), m_draft.frameTemplates);
    m_problem->setText(problem);
    yesButton()->setEnabled(problem.isEmpty());
    return problem.isEmpty();
}

class RuleDialog : public AppDialog
{
  public:
    RuleDialog(const Project &draft, int row, QWidget *parent);
    QJsonObject definition() const;

  private:
    void addAction(const QJsonObject &action);
    void showScope(const QJsonObject &scope);
    bool validateRule();
    const Project &m_draft;
    const int m_row;
    QJsonObject m_original;
    QList<PageChoice> m_pages;
    QList<QPair<QString, QString>> m_timerWidgets;
    QHash<QString, QList<QPair<QString, QString>>> m_targets; // kind -> (ID, display label)
    QFormLayout *m_form;
    FluentQt::LineEdit *m_name;
    FluentQt::ComboBox *m_trigger;
    FluentQt::ComboBox *m_timerBox;
    FluentQt::ComboBox *m_scope;
    FluentQt::SpinBox *m_interval;
    QLabel *m_conditionLabel;
    FluentQt::LineEdit *m_condition;
    FluentQt::TableWidget *m_actions;
    FluentQt::CaptionLabel *m_problem;
};

RuleDialog::RuleDialog(const Project &draft, int row, QWidget *parent)
    : AppDialog(tr("联动规则"), parent), m_draft(draft), m_row(row), m_pages(pageChoices(draft))
{
    setObjectName(QStringLiteral("automationRuleDialog"));
    setPreferredSize(QSize(760, 575));
    const auto rules = draft.logic.value(QStringLiteral("rules")).toArray();
    if (row >= 0) {
        m_original = rules.at(row).toObject();
    } else {
        QSet<QString> names;
        for (const auto &entry : rules)
            names.insert(entry.toObject().value(QStringLiteral("name")).toString().trimmed());
        int suffix = 1;
        QString name;
        do {
            name = tr("规则 %1").arg(suffix++);
        } while (names.contains(name));
        m_original = {
            {QStringLiteral("id"), QStringLiteral("rule_") + QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {QStringLiteral("name"), name},
            {QStringLiteral("trigger"), AutomationTrigger::Startup}};
    }
    for (const auto &entry : draft.logic.value(QStringLiteral("points")).toArray()) {
        const auto point = entry.toObject();
        const auto name = point.value(QStringLiteral("name")).toString();
        if (isProjectParameter(point))
            m_targets[AutomationActionKind::SetParameter].append({name, name});
        const auto props = automationWriteProperties(point);
        if (!props.isEmpty() && resolvePointWritePoint(props, point, draft.widgets, draft.parserType(), nullptr,
                                                       u"PushButton", ModbusParserChoice::OnConnect))
            m_targets[AutomationActionKind::WritePoint].append({name, name});
    }
    visitWidgets(draft.widgets, [&](const QJsonObject &widget) {
        const auto type = widget.value(QStringLiteral("type")).toString();
        const auto id = widget.value(QStringLiteral("id")).toString();
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        if (type == u"PushButton") {
            const auto title =
                props.value(QStringLiteral("text")).toString(props.value(QStringLiteral("title")).toString());
            m_targets[AutomationActionKind::TriggerButton].append(
                {id, title.isEmpty() ? id : id + QStringLiteral(" · ") + title});
        } else if (type == u"Timer") {
            const auto title = props.value(QStringLiteral("title")).toString();
            m_timerWidgets.append({id, title.isEmpty() ? id : id + QStringLiteral(" · ") + title});
        }
        return true;
    });

    m_form = new QFormLayout;
    viewLayout()->addLayout(m_form);
    m_name = new FluentQt::LineEdit(this);
    m_name->setObjectName(QStringLiteral("automationRuleName"));
    m_name->setText(m_original.value(QStringLiteral("name")).toString());
    m_form->addRow(tr("名称"), m_name);
    m_trigger = new FluentQt::ComboBox(this);
    m_trigger->setObjectName(QStringLiteral("automationRuleTrigger"));
    for (const auto &option : AutomationTrigger::options())
        m_trigger->addItem(tr(option.label), {}, option.key);
    m_trigger->setCurrentIndex(m_trigger->findData(m_original.value(QStringLiteral("trigger")).toString()));
    m_form->addRow(tr("触发时机"), m_trigger);
    m_timerBox = new FluentQt::ComboBox(this);
    m_timerBox->setObjectName(QStringLiteral("automationRuleTimerWidget"));
    for (const auto &item : m_timerWidgets)
        m_timerBox->addItem(item.second, {}, item.first);
    const QString initTimerId = m_original.value(QStringLiteral("timerWidgetId")).toString();
    if (!initTimerId.isEmpty() && m_timerBox->findData(initTimerId) < 0)
        m_timerBox->addItem(tr("%1（不存在）").arg(initTimerId), {}, initTimerId);
    if (!initTimerId.isEmpty())
        selectValue(m_timerBox, initTimerId);
    m_form->addRow(tr("定时器控件"), m_timerBox);
    m_scope = new FluentQt::ComboBox(this);
    m_scope->setObjectName(QStringLiteral("automationRuleScope"));
    m_form->addRow(tr("页签范围"), m_scope);
    m_interval = new FluentQt::SpinBox(this);
    m_interval->setObjectName(QStringLiteral("automationRuleInterval"));
    m_interval->setRange(50, 86400000);
    m_interval->setValue(m_original.value(QStringLiteral("intervalMs")).toInt(1000));
    m_form->addRow(tr("执行周期(ms)"), m_interval);
    auto *conditionRow = new QHBoxLayout;
    m_condition = new FluentQt::LineEdit(this);
    m_condition->setObjectName(QStringLiteral("automationRuleCondition"));
    m_condition->setPlaceholderText(tr("如 T[\"温度\"] >= 55"));
    m_condition->setText(m_original.value(QStringLiteral("condition")).toString());
    conditionRow->addWidget(m_condition, 1);
    const auto names = dataPointNames(draft.logic);
    if (!names.isEmpty()) {
        auto *threshold = barButton(conditionRow, tr("按阈值生成…"), QStringLiteral("automationRuleThreshold"));
        connect(threshold, &QPushButton::clicked, this, [this, names] {
            const auto text = editThresholdCondition(names, this);
            if (!text.isEmpty())
                m_condition->setText(text);
        });
    }
    m_conditionLabel = new QLabel(this);
    m_form->addRow(m_conditionLabel, conditionRow);
    auto *heading = new QHBoxLayout;
    heading->addWidget(new FluentQt::BodyLabel(tr("执行动作"), this));
    heading->addStretch();
    heading->addWidget(createFieldHelpButton(FieldHelpTopic::AutomationRules, this));
    viewLayout()->addLayout(heading);
    m_actions = new FluentQt::TableWidget(this);
    m_actions->setObjectName(QStringLiteral("automationRuleActions"));
    configureTablePanel(m_actions, 42);
    m_actions->setColumnCount(3);
    m_actions->setHorizontalHeaderLabels({tr("动作类型"), tr("目标"), tr("表达式 / 参数")});
    m_actions->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    viewLayout()->addWidget(m_actions, 1);
    auto *bar = new QHBoxLayout;
    auto *add = barButton(bar, tr("添加动作"), QStringLiteral("addRuleAction"));
    auto *remove = barButton(bar, tr("删除动作"), QStringLiteral("removeRuleAction"));
    bar->addStretch();
    viewLayout()->addLayout(bar);
    m_problem = new FluentQt::CaptionLabel(this);
    m_problem->setObjectName(QStringLiteral("automationRuleProblem"));
    m_problem->setTextFormat(Qt::PlainText);
    m_problem->setWordWrap(true);
    viewLayout()->addWidget(m_problem);
    showScope(ruleScope(m_original));
    for (const auto &entry : m_original.value(QStringLiteral("actions")).toArray())
        addAction(entry.toObject());
    if (row < 0)
        addAction({});
    connect(add, &QPushButton::clicked, this, [this] {
        addAction({});
        validateRule();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        m_actions->removeRow(m_actions->currentRow());
        validateRule();
    });
    connect(m_name, &QLineEdit::textChanged, this, &RuleDialog::validateRule);
    connect(m_condition, &QLineEdit::textChanged, this, &RuleDialog::validateRule);
    connect(m_timerBox, &FluentQt::ComboBox::currentIndexChanged, this, &RuleDialog::validateRule);
    connect(m_scope, &FluentQt::ComboBox::currentIndexChanged, this, &RuleDialog::validateRule);
    connect(m_trigger, &FluentQt::ComboBox::currentIndexChanged, this, [this] {
        showScope(m_scope->currentData().toJsonObject());
        validateRule();
    });
    connect(m_interval, &QSpinBox::valueChanged, this, &RuleDialog::validateRule);
    setValidator([this] { return validateRule(); });
    validateRule();
}

void RuleDialog::showScope(const QJsonObject &scope)
{
    const auto trigger = m_trigger->currentData().toString();
    const bool periodic = trigger == AutomationTrigger::Periodic;
    const bool timerExpired = trigger == AutomationTrigger::TimerExpired;
    m_form->setRowVisible(m_timerBox, timerExpired);
    m_form->setRowVisible(m_scope, periodic || AutomationTrigger::isPage(trigger));
    m_form->setRowVisible(m_interval, periodic);
    m_conditionLabel->setText(AutomationTrigger::isEdge(trigger) ? tr("触发条件（必填）") : tr("触发条件（可选）"));
    const QSignalBlocker blocker(m_scope);
    m_scope->clear();
    if (!periodic && !AutomationTrigger::isPage(trigger))
        return;
    if (periodic)
        m_scope->addItem(tr("全部页面"), {}, QJsonObject{});
    for (const auto &page : m_pages)
        m_scope->addItem(page.label, {}, page.scope);
    if (!scope.isEmpty() && m_scope->findData(scope) < 0)
        m_scope->addItem(missingPage(scope), {}, scope);
    m_scope->setCurrentIndex(scope.isEmpty() ? 0 : m_scope->findData(scope));
}

void RuleDialog::addAction(const QJsonObject &action)
{
    const int row = m_actions->rowCount();
    m_actions->insertRow(row);
    auto *kind = new FluentQt::ComboBox(m_actions);
    kind->setAccessibleName(tr("动作类型"));
    kind->setProperty("originalAction", action);
    kind->setProperty("commandSpec", action.value(QStringLiteral("commandSpec")).toObject());
    QString defaultKind;
    for (const auto &option : AutomationActionKind::options()) {
        kind->addItem(tr(option.label), {}, option.key);
        if (defaultKind.isEmpty() && !m_targets.value(option.key).isEmpty())
            defaultKind = option.key;
    }
    kind->setCurrentIndex(std::max(0, kind->findData(action.value(QStringLiteral("kind")).toString(defaultKind))));
    auto *target = new FluentQt::ComboBox(m_actions);
    target->setAccessibleName(tr("目标"));
    setEditorTableCell(m_actions, row, 0, kind);
    setEditorTableCell(m_actions, row, 1, target);

    const QPersistentModelIndex index = m_actions->model()->index(row, 0);
    const auto edited = [this, index](int column) {
        if (index.isValid()) {
            m_actions->setCurrentCell(index.row(), column);
            validateRule();
        }
    };

    const auto refreshCommandDisplay = [this, kind, target, index] {
        const auto spec = kind->property("commandSpec").toJsonObject();
        const QString summary = summarizeAutomationCommandSpec(spec);
        if (index.isValid()) {
            if (auto *cell = editorTableCell(m_actions, index.row(), 2)) {
                if (auto *cmdSummary = cell->findChild<QLabel *>(QStringLiteral("ruleActionCommandSummary"))) {
                    cmdSummary->setText(summary.isEmpty() ? tr("未配置指令") : summary);
                    cmdSummary->setToolTip(summary);
                }
            }
        }
        const QSignalBlocker targetBlock(target);
        target->clear();
        const QString targetId = spec.value(QStringLiteral("commandTargetId")).toString();
        target->addItem(targetId.isEmpty() ? tr("（指令目标）") : targetId, {}, targetId);
        target->setCurrentIndex(0);
        target->setEnabled(false);
    };

    const auto populate = [this, kind, target, index, edited, refreshCommandDisplay](
                              const QString &selected, const QString &text) {
        if (!index.isValid())
            return;
        const int r = index.row();
        const QSignalBlocker targetBlock(target);
        const auto key = kind->currentData().toString();
        const bool isSendCmd = key == AutomationActionKind::SendCommand;
        auto *rawCell = m_actions->cellWidget(r, 2);
        auto *existing = rawCell ? editorTableCell(m_actions, r, 2) : nullptr;
        if (isSendCmd) {
            if (!existing || existing->objectName() != QLatin1String("ruleActionCommandCell")) {
                auto *cmdCell = new QWidget(m_actions);
                cmdCell->setObjectName(QStringLiteral("ruleActionCommandCell"));
                auto *cmdLayout = new QHBoxLayout(cmdCell);
                cmdLayout->setContentsMargins(0, 0, 0, 0);
                cmdLayout->setSpacing(6);
                auto *cmdSummary = new FluentQt::CaptionLabel(cmdCell);
                cmdSummary->setObjectName(QStringLiteral("ruleActionCommandSummary"));
                cmdSummary->setTextFormat(Qt::PlainText);
                cmdSummary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                auto *cmdConfigBtn = new FluentQt::PushButton(tr("配置…"), cmdCell);
                cmdConfigBtn->setObjectName(QStringLiteral("ruleActionCommandConfigure"));
                cmdLayout->addWidget(cmdSummary, 1);
                cmdLayout->addWidget(cmdConfigBtn);
                setEditorTableCell(m_actions, r, 2, cmdCell);
                connect(cmdConfigBtn, &QPushButton::clicked, this, [this, kind, refreshCommandDisplay, edited] {
                    const auto current = kind->property("commandSpec").toJsonObject();
                    if (const auto updated = editAutomationCommandSpec(current, m_draft, this)) {
                        kind->setProperty("commandSpec", *updated);
                        refreshCommandDisplay();
                        edited(2);
                    }
                });
            }
            refreshCommandDisplay();
            return;
        }
        auto *expression = qobject_cast<FluentQt::LineEdit *>(existing);
        if (!expression) {
            expression = new FluentQt::LineEdit(m_actions);
            expression->setObjectName(QStringLiteral("ruleActionExpression"));
            expression->setAccessibleName(tr("表达式 / 参数"));
            setEditorTableCell(m_actions, r, 2, expression);
            connect(expression, &QLineEdit::textChanged, this, [edited] { edited(2); });
        }
        const QSignalBlocker expressionBlock(expression);
        target->setEnabled(true);
        target->clear();
        const auto choices = m_targets.value(key);
        for (const auto &choice : choices)
            target->addItem(choice.second, {}, choice.first);
        if (!selected.isEmpty() && target->findData(selected) < 0)
            target->addItem(tr("%1（不可用）").arg(selected), {}, selected);
        target->setCurrentIndex(selected.isEmpty() ? 0 : target->findData(selected));
        const bool takesValue = key != AutomationActionKind::TriggerButton;
        expression->setEnabled(takesValue);
        expression->setPlaceholderText(takesValue ? QStringLiteral("1") : QStringLiteral("—"));
        expression->setText(takesValue ? text : QString());
    };
    populate(action.value(QStringLiteral("target")).toString(),
             action.value(QStringLiteral("expression")).toString(QStringLiteral("1")));
    connect(kind, &FluentQt::ComboBox::currentIndexChanged, this, [this, populate, index, edited] {
        QString prevText = QStringLiteral("1");
        if (index.isValid()) {
            if (auto *expr = qobject_cast<QLineEdit *>(editorTableCell(m_actions, index.row(), 2));
                expr && !expr->text().isEmpty())
                prevText = expr->text();
        }
        populate({}, prevText);
        edited(0);
    });
    connect(target, &FluentQt::ComboBox::currentIndexChanged, this, [edited] { edited(1); });
    m_actions->setCurrentCell(row, 0);
}

QJsonObject RuleDialog::definition() const
{
    auto rule = m_original;
    rule.insert(QStringLiteral("name"), m_name->text().trimmed());
    rule.insert(QStringLiteral("enabled"), rule.value(QStringLiteral("enabled")).toBool(true));
    const auto trigger = m_trigger->currentData().toString();
    rule.insert(QStringLiteral("trigger"), trigger);
    rule.insert(QStringLiteral("condition"), m_condition->text().trimmed());
    if (trigger == AutomationTrigger::TimerExpired)
        rule.insert(QStringLiteral("timerWidgetId"), m_timerBox->currentData().toString());
    else
        rule.remove(QStringLiteral("timerWidgetId"));
    const auto scope = AutomationTrigger::isPage(trigger) || trigger == AutomationTrigger::Periodic
                           ? m_scope->currentData().toJsonObject()
                           : QJsonObject{};
    rule.insert(QStringLiteral("tabWidgetId"), scope.value(QStringLiteral("tabWidgetId")).toString());
    rule.insert(QStringLiteral("tabIndex"), scope.value(QStringLiteral("tabIndex")).toInt());
    rule.insert(QStringLiteral("intervalMs"), m_interval->value());
    QJsonArray actions;
    for (int row = 0; row < m_actions->rowCount(); ++row) {
        auto *kindCombo = static_cast<FluentQt::ComboBox *>(editorTableCell(m_actions, row, 0));
        const auto kind = kindCombo->currentData().toString();
        auto action = kindCombo->property("originalAction").toJsonObject();
        action.insert(QStringLiteral("kind"), kind);
        if (kind == AutomationActionKind::SendCommand) {
            action.remove(QStringLiteral("target"));
            action.remove(QStringLiteral("expression"));
            action.insert(QStringLiteral("commandSpec"), kindCombo->property("commandSpec").toJsonObject());
        } else {
            action.remove(QStringLiteral("commandSpec"));
            const auto target =
                static_cast<FluentQt::ComboBox *>(editorTableCell(m_actions, row, 1))->currentData().toString();
            action.insert(QStringLiteral("target"), target);
            if (kind != AutomationActionKind::TriggerButton) {
                const auto *expr = qobject_cast<QLineEdit *>(editorTableCell(m_actions, row, 2));
                action.insert(QStringLiteral("expression"), expr ? expr->text().trimmed() : QString());
            } else {
                action.remove(QStringLiteral("expression"));
            }
        }
        actions.append(action);
    }
    rule.insert(QStringLiteral("actions"), actions);
    return rule;
}

bool RuleDialog::validateRule()
{
    const auto rule = definition();
    const auto rules = m_draft.logic.value(QStringLiteral("rules")).toArray();
    auto problem = automationRuleProblem(rule, m_draft.logic);
    for (qsizetype i = 0; problem.isEmpty() && i < rules.size(); ++i)
        if (i != m_row &&
            rules.at(i).toObject().value(QStringLiteral("name")).toString().trimmed() == m_name->text().trimmed())
            problem = tr("联动规则名称不能为空或重复");
    if (problem.isEmpty())
        problem = automationRuleWidgetProblem(rule, m_draft.logic, m_draft.widgets, m_draft.parserType(),
                                              m_draft.frameTemplates);
    m_problem->setText(problem);
    yesButton()->setEnabled(problem.isEmpty());
    return problem.isEmpty();
}
} // namespace

QString summarizeAutomationCommandSpec(const QJsonObject &spec)
{
    if (spec.isEmpty())
        return {};
    const QString mode = spec.value(QStringLiteral("commandMode")).toString();
    if (mode.isEmpty())
        return {};
    const QString target = spec.value(QStringLiteral("commandTargetId")).toString();
    const QString endpoint = spec.value(QStringLiteral("commandEndpoint")).toString();
    QStringList parts;
    parts << translated(mode);
    if (!target.isEmpty())
        parts << (endpoint.isEmpty() ? target : target + u':' + endpoint);

    QString detail;
    if (mode == QStringLiteral("文本") || mode == QStringLiteral("JSON")) { // i18n: value
        const QString cmd = spec.value(QStringLiteral("command")).toString();
        const QString nl = mode == QStringLiteral("JSON")
            ? spec.value(QStringLiteral("commandJsonNewline")).toString(QStringLiteral("无")) // i18n: value
            : spec.value(QStringLiteral("commandNewline")).toString(QStringLiteral("\\r\\n"));
        const QString suffix = (nl.isEmpty() || nl == QStringLiteral("无")) ? QString() : nl; // i18n: value
        detail = QStringLiteral("\"%1\"").arg(compactPayload(cmd + suffix));
    } else if (mode == QStringLiteral("HEX")) {
        if (CommandEncoder::usesFrameFields(spec)) {
            detail = spec.value(FrameTemplates::SendId).toString();
        } else {
            const QString header = spec.value(QStringLiteral("frameHeader")).toString().trimmed();
            const QString cmd = spec.value(QStringLiteral("command")).toString().trimmed();
            const QString tail = spec.value(QStringLiteral("frameTail")).toString().trimmed();
            QStringList bytes;
            if (!header.isEmpty()) bytes << header;
            if (!cmd.isEmpty()) bytes << cmd;
            if (!tail.isEmpty()) bytes << tail;
            detail = compactPayload(bytes.join(u' '));
        }
    } else if (mode == QStringLiteral("Modbus")) {
        const int fn = CommandEncoder::functionCode(spec.value(QStringLiteral("mbFunc")).toString());
        const int addr = spec.value(QStringLiteral("mbAddress")).toInt(0);
        const int bit = spec.value(QStringLiteral("mbBit")).toInt(CommandEncoder::WholeRegister);
        detail = QStringLiteral("FC%1 @ %2").arg(fn, 2, 10, QLatin1Char('0')).arg(addr);
        if (fn == 0x06 && bit >= 0) {
            const QString act = spec.value(QStringLiteral("mbBitAction")).toString(CommandEncoder::bitActions().first());
            detail += QStringLiteral(".%1 %2").arg(bit).arg(act);
        } else {
            detail += QStringLiteral(" = %1").arg(compactPayload(spec.value(QStringLiteral("mbValue")).toString()));
        }
    } else if (mode == QStringLiteral("CAN")) {
        const QString id = spec.value(QStringLiteral("canId")).toString().trimmed();
        const QString cmd = spec.value(QStringLiteral("command")).toString().trimmed();
        detail = compactPayload(QStringLiteral("%1 %2").arg(id, cmd).trimmed());
        if (spec.value(QStringLiteral("canFd")).toBool())
            detail += QStringLiteral(" FD");
    } else if (mode == QStringLiteral("S7")) {
        const auto obj = spec.value(QStringLiteral("s7Command")).toObject();
        detail = QStringLiteral("%1 = %2").arg(obj.value(QStringLiteral("address")).toString(),
                                               obj.value(QStringLiteral("value")).toVariant().toString());
    } else if (mode == ParseMode::OpcUa) {
        const auto obj = spec.value(QStringLiteral("opcuaCommand")).toObject();
        detail = QStringLiteral("%1 = %2").arg(obj.value(QStringLiteral("nodeId")).toString(),
                                               obj.value(QStringLiteral("value")).toVariant().toString());
    } else if (mode == ParseMode::Mc) {
        const auto obj = spec.value(QStringLiteral("mcCommand")).toObject();
        detail = QStringLiteral("%1 = %2").arg(obj.value(QStringLiteral("address")).toString(),
                                               obj.value(QStringLiteral("value")).toVariant().toString());
    } else if (mode == ParseMode::Scpi) {
        const auto obj = spec.value(QStringLiteral("scpiCommand")).toObject();
        const QString cmd = obj.value(QStringLiteral("writeTemplate")).toString(obj.value(QStringLiteral("command")).toString());
        const QString val = obj.value(QStringLiteral("value")).toVariant().toString();
        detail = QStringLiteral("\"%1\"").arg(compactPayload(cmd));
        if (!val.isEmpty())
            detail += QStringLiteral(" = %1").arg(compactPayload(val));
    } else if (mode == ParseMode::Plugin) {
        const auto obj = spec.value(QStringLiteral("pluginCommand")).toObject();
        detail = QStringLiteral("%1 = %2").arg(obj.value(QStringLiteral("address")).toString(),
                                               obj.value(QStringLiteral("value")).toVariant().toString());
    } else if (mode == ParseMode::Ads) {
        const auto obj = spec.value(QStringLiteral("adsCommand")).toObject();
        detail = QStringLiteral("%1 = %2").arg(obj.value(QStringLiteral("address")).toString(),
                                               obj.value(QStringLiteral("value")).toVariant().toString());
    }
    if (!detail.isEmpty())
        parts << detail;
    return parts.join(QStringLiteral(" · "));
}

std::optional<QJsonObject> editAutomationCommandSpec(const QJsonObject &initialSpec, const Project &draft,
                                                     QWidget *parent)
{
    CommandSpecDialog dialog(initialSpec, draft, parent);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return dialog.spec();
}

AutomationRulesPage::AutomationRulesPage(ProjectEdits edits, QWidget *parent)
    : QWidget(parent), m_edits(std::move(edits)), m_table(new FluentQt::TableWidget(this))
{
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    m_search = new FluentQt::LineEdit(this);
    m_search->setObjectName("ruleSearch");
    m_search->setPlaceholderText(tr("搜索联动规则"));
    m_search->setClearButtonEnabled(true);
    box->addWidget(m_search);
    m_table->setObjectName(QStringLiteral("projectAutomationRules"));
    m_table->setColumnCount(6);
    m_table->setHorizontalHeaderLabels(
        {tr("启用"), tr("名称"), tr("触发时机"), tr("触发条件 / 范围"), tr("执行动作"), tr("配置")});
    configureTablePanel(m_table, 42);
    auto *header = m_table->horizontalHeader();
    header->setMinimumSectionSize(56);
    header->setSectionResizeMode(QHeaderView::Interactive);
    header->setSectionResizeMode(4, QHeaderView::Stretch);
    header->resizeSection(0, 62);
    header->resizeSection(1, 156);
    header->resizeSection(2, 118);
    header->resizeSection(3, 250);
    header->resizeSection(5, 92);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    auto *split = new QSplitter(this);
    split->addWidget(m_table);
    auto *scroll = new FluentQt::ScrollArea(split);
    scroll->enableTransparentBackground();
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *detail = new QWidget(scroll);
    scroll->setWidget(detail);
    auto *side = new QVBoxLayout(detail);
    side->setContentsMargins(14, 6, 6, 6);
    side->setSpacing(12);
    m_heading = new FluentQt::SubtitleLabel(detail);
    m_heading->setWordWrap(true);
    m_heading->setTextFormat(Qt::PlainText);
    side->addWidget(m_heading);
    m_fields = new QFormLayout;
    m_fields->setRowWrapPolicy(QFormLayout::WrapAllRows);
    m_fields->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_fields->setVerticalSpacing(8);
    const auto field = [&](const QString &title) {
        auto *label = new FluentQt::StrongBodyLabel(title, detail);
        auto *value = new FluentQt::BodyLabel(detail);
        value->setWordWrap(true);
        value->setTextFormat(Qt::PlainText);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        value->setAccessibleName(title);
        m_fields->addRow(label, value);
        return value;
    };
    m_trigger = field(tr("触发时机"));
    m_scope = field(tr("触发条件 / 范围"));
    m_actions = field(tr("执行动作"));
    m_problem = field(tr("待处理异常"));
    side->addLayout(m_fields);
    m_configure = new FluentQt::PushButton(tr("编辑规则…"), detail);
    side->addWidget(m_configure);
    side->addStretch();
    split->addWidget(scroll);
    split->setSizes({720, 275});
    box->addWidget(split, 1);
    connect(m_configure, &QPushButton::clicked, this, [this] { if (!selectedKey().isEmpty()) edit(selectedKey()); });
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &AutomationRulesPage::showDetails);
    auto *bar = new QHBoxLayout;
    auto *add = barButton(bar, tr("添加规则"), QStringLiteral("addAutomationRule"));
    auto *remove = barButton(bar, tr("删除规则"), QStringLiteral("removeAutomationRule"));
    auto *up = barButton(bar, tr("上移"), "moveRuleUp");
    auto *down = barButton(bar, tr("下移"), "moveRuleDown");
    bar->addStretch();
    box->addLayout(bar);
    connect(up, &QPushButton::clicked, this, [this] { move(-1); });
    connect(down, &QPushButton::clicked, this, [this] { move(1); });
    connect(add, &QPushButton::clicked, this, [this] { edit({}); });
    connect(remove, &QPushButton::clicked, this, [this] {
        const auto key = selectedKey();
        m_edits.change([&](Project &p) {
            auto rules = p.logic.value("rules").toArray();
            const int row = logicRow(rules, "name", key);
            if (row >= 0) {
                rules.removeAt(row);
                p.logic.insert("rules", rules);
            }
        });
    });
    connect(m_search, &QLineEdit::textChanged, this, [this] { refresh(); });
    refresh();
}

QString AutomationRulesPage::selectedKey() const
{
    auto *item = m_table->item(m_table->currentRow(), 1);
    return item && item->isSelected() ? item->data(Qt::UserRole).toString() : QString();
}

void AutomationRulesPage::showDetails()
{
    const int row = m_table->currentRow();
    const auto *name = m_table->item(row, 1);
    const bool selected = name && name->isSelected();
    m_heading->setText(selected ? name->text() : tr("选择联动规则以查看详情"));
    for (auto *value : {m_trigger, m_scope, m_actions})
        m_fields->setRowVisible(value, selected);
    const auto problem = selected ? name->data(Qt::UserRole + 2).toString() : QString();
    m_fields->setRowVisible(m_problem, !problem.isEmpty());
    m_configure->setVisible(selected);
    if (!selected)
        return;
    m_trigger->setText(m_table->item(row, 2)->text());
    const auto scope = m_table->item(row, 3)->toolTip();
    m_scope->setText(scope.isEmpty() ? tr("无附加条件") : scope);
    const auto actions = m_table->item(row, 4)->toolTip();
    m_actions->setText(actions.isEmpty() ? tr("未设置") : actions);
    m_problem->setText(problem);
}

void AutomationRulesPage::move(int delta)
{
    const auto key = selectedKey();
    m_edits.change([&](Project &p) {
        auto rules = p.logic.value("rules").toArray();
        const int row = logicRow(rules, "name", key);
        if (row >= 0 && row + delta >= 0 && row + delta < rules.size()) {
            rules.insert(row + delta, rules.takeAt(row));
            p.logic.insert("rules", rules);
        }
    });
}

void AutomationRulesPage::refresh()
{
    refresh(m_edits.read());
}

void AutomationRulesPage::refresh(const Project &project)
{
    const auto previous = selectedKey();
    const QSignalBlocker tableBlock(m_table);
    const auto rules = project.logic.value("rules").toArray();
    const auto pages = pageChoices(project);
    QHash<QString, QJsonObject> pointsByName;
    QSet<QString> pointNames;
    QHash<QString, QJsonObject> widgetsById;
    if (!rules.isEmpty()) {
        const auto points = project.logic.value(QStringLiteral("points")).toArray();
        pointsByName.reserve(points.size());
        pointNames.reserve(points.size());
        for (const auto &entry : points) {
            const auto point = entry.toObject();
            const auto name = point.value(QStringLiteral("name")).toString();
            pointsByName.insert(name, point);
            pointNames.insert(name);
        }
        visitWidgets(project.widgets, [&](const QJsonObject &widget) {
            widgetsById.insert(widget.value(QStringLiteral("id")).toString(), widget);
            return true;
        });
    }
    const QString parser = project.parserType();
    int row = 0;
    for (const auto &entry : rules) {
        const auto rule = entry.toObject();
        const auto key = rule.value("name").toString(); // UIDP guarantees a unique name, including in legacy rules without IDs.
        const auto trigger = rule.value("trigger").toString();
        QStringList scope;
        if (trigger == AutomationTrigger::TimerExpired) {
            const QString timerId = rule.value(QStringLiteral("timerWidgetId")).toString();
            if (!timerId.isEmpty()) {
                QString label = timerId;
                const auto it = widgetsById.constFind(timerId);
                if (it != widgetsById.cend()) {
                    const QString title = it->value(QStringLiteral("properties")).toObject()
                                              .value(QStringLiteral("title")).toString();
                    if (!title.isEmpty())
                        label = timerId + QStringLiteral(" · ") + title;
                }
                scope << label;
            }
        }
        if (trigger == AutomationTrigger::Periodic)
            scope << tr("%1 ms").arg(rule.value(QStringLiteral("intervalMs")).toInt(1000));
        if (AutomationTrigger::isPage(trigger) || trigger == AutomationTrigger::Periodic) {
            const auto selected = ruleScope(rule);
            QString label = selected.isEmpty() ? tr("全部页面") : missingPage(selected);
            for (const auto &page : pages)
                if (page.scope == selected)
                    label = page.label;
            scope << label;
        }
        const auto condition = rule.value(QStringLiteral("condition")).toString();
        if (!condition.isEmpty())
            scope << condition;
        QStringList actions, steps;
        for (const auto &entry : rule.value(QStringLiteral("actions")).toArray()) {
            const auto action = entry.toObject();
            const auto kind = action.value(QStringLiteral("kind")).toString();
            if (kind == AutomationActionKind::SendCommand) {
                const QString summary = summarizeAutomationCommandSpec(
                    action.value(QStringLiteral("commandSpec")).toObject());
                const QString actionText = optionLabel(AutomationActionKind::options(), kind) + u' ' +
                                           (summary.isEmpty() ? tr("未配置") : summary);
                actions << actionText;
                steps << QStringLiteral("%1. %2").arg(actions.size()).arg(actionText);
            } else {
                const auto actionText = optionLabel(AutomationActionKind::options(), kind) + u' ' +
                                        action.value(QStringLiteral("target")).toString();
                actions << actionText;
                auto step = QStringLiteral("%1. %2").arg(actions.size()).arg(actionText);
                const auto expression = action.value(QStringLiteral("expression")).toString();
                if (kind != AutomationActionKind::TriggerButton && !expression.isEmpty())
                    step += QStringLiteral(" ← ") + expression;
                steps << step;
            }
        }
        const QStringList cells{rule.value(QStringLiteral("name")).toString(),
                                optionLabel(AutomationTrigger::options(), trigger), scope.join(QStringLiteral(" · ")),
                                actions.join(QStringLiteral(" → "))};
        const auto searchable = cells.join(u'\n') + QString::fromUtf8(QJsonDocument(rule).toJson(QJsonDocument::Compact));
        if (!searchable.contains(m_search->text(), Qt::CaseInsensitive))
            continue;
        if (m_table->rowCount() == row)
            m_table->insertRow(row);
        const auto old = m_table->item(row, 1);
        if (!old || old->data(Qt::UserRole).toString() != key) {
            auto *enabled = new FluentQt::CheckBox(m_table);
            enabled->setAccessibleName(tr("启用"));
            setEditorTableCell(m_table, row, 0, enabled, Qt::AlignCenter);
            connect(enabled, &QCheckBox::toggled, this, [this, key](bool checked) {
                m_edits.change([&](Project &p) {
                    editLogicEntry(p, "rules", "name", key, [&](QJsonObject &rule) { rule.insert("enabled", checked); });
                });
            });
            auto *configure = new FluentQt::PushButton(tr("配置…"), m_table);
            setEditorTableCell(m_table, row, 5, configure);
            connect(configure, &QPushButton::clicked, this, [this, key] { edit(key); });
        }
        auto *enabled = static_cast<QCheckBox *>(editorTableCell(m_table, row, 0));
        const QSignalBlocker block(enabled);
        enabled->setChecked(rule.value("enabled").toBool(true));
        for (int i = 0; i < cells.size(); ++i) {
            auto *item = m_table->item(row, i + 1);
            if (!item) {
                item = new QTableWidgetItem;
                m_table->setItem(row, i + 1, item);
            }
            item->setText(cells.at(i));
            item->setToolTip(item->text());
        }
        auto problem = automationRuleProblem(rule, pointsByName, pointNames);
        if (problem.isEmpty())
            problem = automationRuleWidgetProblem(rule, pointsByName, widgetsById, project.widgets, parser,
                                                  project.frameTemplates);
        auto *name = m_table->item(row, 1);
        m_table->item(row, 3)->setToolTip(scope.join(u'\n'));
        m_table->item(row, 4)->setToolTip(steps.join(u'\n'));
        name->setIcon(problem.isEmpty() ? QIcon{} : style()->standardIcon(QStyle::SP_MessageBoxWarning));
        if (!problem.isEmpty())
            name->setToolTip(problem);
        name->setData(Qt::UserRole, key);
        name->setData(Qt::UserRole + 1, rule.value("id").toString());
        name->setData(Qt::UserRole + 2, problem);
        ++row;
    }
    m_table->setRowCount(row);
    int selected = -1;
    for (int i = 0; i < row; ++i)
        if (m_table->item(i, 1)->data(Qt::UserRole).toString() == previous)
            selected = i;
    m_table->setCurrentCell(selected, 1);
    showDetails();
}

void AutomationRulesPage::selectRule(const QString &nameOrId, const QString &slot)
{
    const auto find = [&] {
        for (int row = 0; row < m_table->rowCount(); ++row) {
            const auto *item = m_table->item(row, 1);
            if (item->text() == nameOrId || item->data(Qt::UserRole + 1).toString() == nameOrId)
                return row;
        }
        return -1;
    };
    int row = find();
    if (row < 0 && !m_search->text().isEmpty()) {
        m_search->clear();
        row = find();
    }
    if (row >= 0) {
        m_table->setCurrentCell(row, 1);
        if (!slot.isEmpty())
            edit(selectedKey(), slot);
    }
}

void AutomationRulesPage::edit(const QString &key, const QString &slot)
{
    const auto snapshot = m_edits.read();
    const int row = logicRow(snapshot.logic.value("rules").toArray(), "name", key);
    if (!key.isEmpty() && row < 0)
        return;
    RuleDialog dialog(snapshot, row, this);
    const auto initialForm = dialog.definition();
    if (!slot.isEmpty()) {
        const auto field = slot == u"condition" ? "automationRuleCondition" : slot == u"trigger" ? "automationRuleTrigger" :
            slot == u"timerWidgetId" ? "automationRuleTimerWidget" :
            slot.startsWith(u"tab") ? "automationRuleScope" : slot == u"intervalMs" ? "automationRuleInterval" : "automationRuleActions";
        QTimer::singleShot(0, &dialog, [&dialog, field, slot] {
            auto *control = dialog.findChild<QWidget *>(field);
            if (auto *table = qobject_cast<QTableWidget *>(control); table && slot.startsWith(u"actions[")) {
                int row = slot.section(u'[', 1).section(u']', 0, 0).toInt();
                const int column = slot.endsWith(u"target") ? 1 : (slot.endsWith(u"expression") || slot.contains(u"commandSpec")) ? 2 : 0;
                if (row >= 0 && row < table->rowCount()) {
                    table->setCurrentCell(row, column);
                    control = editorTableCell(static_cast<FluentQt::TableWidget *>(table), row, column);
                    if (column == 2 && control) {
                        if (auto *expr = control->findChild<QLineEdit *>(QStringLiteral("ruleActionExpression"));
                            expr && expr->isVisible())
                            control = expr;
                        else if (auto *btn = control->findChild<QPushButton *>(QStringLiteral("ruleActionCommandConfigure"));
                                 btn && btn->isVisible())
                            control = btn;
                    }
                }
            }
            if (control)
                control->setFocus();
        });
    }
    if (dialog.exec() != QDialog::Accepted)
        return;
    const auto definition = dialog.definition();
    m_edits.change([&](Project &p) {
        auto rules = p.logic.value("rules").toArray();
        const int index = logicRow(rules, "name", key);
        if (key.isEmpty())
            rules.append(definition);
        else if (index >= 0) {
            const auto current = rules.at(index).toObject();
            const auto original = snapshot.logic.value("rules").toArray().at(row).toObject();
            rules[index] = current == original ? definition : applyFieldChanges(current, initialForm, definition);
        }
        p.logic.insert("rules", rules);
    });
    selectRule(definition.value("name").toString());
}
} // namespace fhmi
