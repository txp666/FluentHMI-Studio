// Metadata of every designable widget. Shared widgets use the same .uidp keys and values as PyQt UI Designer.
#include "core/widget_meta.h"
#include "core/industrial_catalog.h"

#include "core/ads_protocol.h"
#include "core/binding.h"
#include "core/can_settings.h"
#include "core/chart_limits.h"
#include "core/command_encoder.h"
#include "core/isotp.h"
#include "core/manual_command.h"
#include "core/mc_protocol.h"
#include "core/project_logic.h"
#include "core/scpi.h"
#include "core/sidecar_plugin.h"

#include <algorithm>

namespace fhmi {

namespace {

PropDef str(const QString &name, const QString &label, const QString &def, bool bindable = false)
{
    PropDef p{name, label, PropType::String, def, {}, std::nullopt, std::nullopt, bindable, {}};
    return p;
}

PropDef text(const QString &name, const QString &label, const QString &def)
{
    return PropDef{name, label, PropType::Text, def, {}, std::nullopt, std::nullopt, false, {}};
}

PropDef color(const QString &name, const QString &label, const QString &def)
{
    return PropDef{name, label, PropType::Color, def, {}, std::nullopt, std::nullopt, false, {}};
}

PropDef command(const QString &name, const QString &label)
{
    return PropDef{name, label, PropType::Command, QString(), {}, std::nullopt, std::nullopt, false, {}};
}

PropDef integer(const QString &name, const QString &label, int def, double lo, double hi, bool bindable = false)
{
    return PropDef{name, label, PropType::Int, def, {}, lo, hi, bindable, {}};
}

PropDef real(const QString &name, const QString &label, double def, double lo, double hi, bool bindable = false)
{
    return PropDef{name, label, PropType::Float, def, {}, lo, hi, bindable, {}};
}

// A number the panel edits as text, so it is not rounded to spin-box decimals and has no range.
PropDef unranged(const QString &name, const QString &label, double def)
{
    return PropDef{name, label, PropType::Float, def, {}, std::nullopt, std::nullopt, false, {}};
}

PropDef boolean(const QString &name, const QString &label, bool def, bool bindable = false)
{
    return PropDef{name, label, PropType::Bool, def, {}, std::nullopt, std::nullopt, bindable, {}};
}

PropDef choice(const QString &name, const QString &label, const QString &def, const QStringList &options)
{
    return PropDef{name, label, PropType::Enum, def, options, std::nullopt, std::nullopt, false, {}};
}

PropDef described(PropDef def, const QString &description)
{
    def.description = description;
    return def;
}

PropDef rows(const QString &name, const QString &label, const QJsonArray &defaults,
             const QList<QPair<QString, QString>> &columns)
{
    PropDef def{name, label, PropType::Object, defaults, {}, std::nullopt, std::nullopt, false, {}};
    def.columns = columns;
    return def;
}

PropDef colorRanges()
{
    return rows(QStringLiteral("colorRanges"), QT_TR_NOOP("区间颜色"), {},
                {{QStringLiteral("min"), QT_TR_NOOP("下限（含）")}, {QStringLiteral("color"), QT_TR_NOOP("颜色")}})
        .withHelp("display.ranges");
}

// A link card's own frame format: the keys of the project's serial.parserConfig.
PropDef parserConfig()
{
    return PropDef{
        QStringLiteral("parserConfig"),
        QT_TR_NOOP("帧格式"),
        PropType::Object,
        QJsonObject(),
        {},
        std::nullopt,
        std::nullopt,
        false,
        // Descriptions are for the widget reference (docs/uidp-widgets.md) only, which is Chinese.
        QStringLiteral(
            "帧格式设置，键同工程的 serial.parserConfig；默认解析模式不是「项目设置」时生效，" // i18n: ignore
            "空对象表示沿用工程设置（模式相同时）或默认值")};                                  // i18n: ignore
}

const QStringList &kCommandModes()
{
    static const QStringList list = {QStringLiteral("文本"), // i18n: value
                                     QStringLiteral("HEX"), QStringLiteral("JSON"), QStringLiteral("Modbus"),
                                     QStringLiteral("CAN"), QStringLiteral("S7"), ParseMode::OpcUa,
                                     ParseMode::Mc, ParseMode::Scpi, ParseMode::Plugin, ParseMode::Ads};
    return list;
}
const QStringList &kHexTypes()
{
    static const QStringList list = CommandEncoder::hexDataTypes();
    return list;
}
const QStringList &kNumericTypes()
{
    static const QStringList list = {QStringLiteral("uint8"),  QStringLiteral("int8"),  QStringLiteral("uint16"),
                                     QStringLiteral("int16"),  QStringLiteral("uint32"), QStringLiteral("int32"),
                                     QStringLiteral("float32")};
    return list;
}
const QStringList &kByteOrders()
{
    static const QStringList list = {QStringLiteral("大端(BE)"), QStringLiteral("小端(LE)")}; // i18n: value
    return list;
}
const QStringList &kNewlines()
{
    static const QStringList list = {QStringLiteral("无"), QStringLiteral("\\r\\n"), QStringLiteral("\\n"), // i18n: value
                                     QStringLiteral("\\r")};
    return list;
}
const QStringList &kAllFunctions()
{
    static const QStringList list = CommandEncoder::functionOptions();
    return list;
}
const QStringList &kInputFunctions()
{
    static const QStringList list = CommandEncoder::functionOptions({0x03, 0x04, 0x05, 0x06, 0x10});
    return list;
}
const QStringList &kWriteFunctions()
{
    static const QStringList list = CommandEncoder::functionOptions({0x05, 0x06, 0x10});
    return list;
}
const QStringList &kNotifyTypes()
{
    static const QStringList list = {QStringLiteral("成功"), QStringLiteral("信息"), QStringLiteral("警告"), // i18n: value
                                     QStringLiteral("错误")};                                                // i18n: value
    return list;
}
const QStringList &kDisplayFormats()
{
    static const QStringList list = {QStringLiteral("自动"), QStringLiteral("十进制"),                    // i18n: value
                                     QStringLiteral("十六进制(HEX)"), QStringLiteral("二进制(BIN)")};     // i18n: value
    return list;
}
const QStringList &kDecimals()
{
    static const QStringList list = {QStringLiteral("自动"), QStringLiteral("0"), QStringLiteral("1"), // i18n: value
                                     QStringLiteral("2"),    QStringLiteral("3"), QStringLiteral("4"),
                                     QStringLiteral("5"),    QStringLiteral("6")};
    return list;
}
const QStringList &kLinkParsers()
{
    static const QStringList list = {
        LinkParser::Inherit,     QStringLiteral("line"),       QStringLiteral("hex"),
        QStringLiteral("modbus"), QStringLiteral("modbus_tcp"), QStringLiteral("modbus_ascii")};
    return list;
}

QList<PropDef> autoConnectProperties()
{
    return {
        boolean(QStringLiteral("autoConnect"), QT_TR_NOOP("自动连接"), false),
        boolean(QStringLiteral("autoReconnect"), QT_TR_NOOP("自动重连"), false),
        integer(QStringLiteral("reconnectIntervalMs"), QT_TR_NOOP("重连间隔(ms)"), 2000, 200, 60000)
            .visibleWhen("autoReconnect", {true}),
    };
}

// A link card's parser: its mode; what it hands the Modbus poller while its link is connected and parses
// Modbus (including a mode inherited from the project); its frame format. A serial,
// TCP or UDP card can also be a Modbus slave (`slave`): its role, how it answers and its data table.
QList<PropDef> linkParsing(bool slave)
{
    QList<PropDef> props{choice(QStringLiteral("defaultParser"), QT_TR_NOOP("默认解析模式"),
                                LinkParser::Inherit,
                                kLinkParsers()).withHelp("receive.framing")};
    if (slave) {
        props.append(described(choice(QStringLiteral("modbusRole"), QT_TR_NOOP("Modbus 角色"),
                                      QStringLiteral("主站"),                                            // i18n: value
                                      {QStringLiteral("主站"), QStringLiteral("从站")}).withHelp("modbus.addressing"),                 // i18n: value
                               QStringLiteral("从站：解析模式为 modbus 或 modbus_tcp 时应答外部主站"))); // i18n: ignore
    }
    props += {described(str(QStringLiteral("modbusMapFile"), QT_TR_NOOP("Modbus 点表"), QString()),
                        QT_TR_NOOP("关联 .mbmap.json 点表，供选点、轮询分块、从站初始化与导出打包使用")),
              integer(QStringLiteral("modbusPeriod"), QT_TR_NOOP("默认轮询(ms)"), 500, 10, 60000),
              integer(QStringLiteral("modbusTimeout"), QT_TR_NOOP("响应超时(ms)"), 1000, 10, 60000),
              integer(QStringLiteral("modbusSlave"), QT_TR_NOOP("默认从站"), 1, 1, 247)};
    if (slave) {
        props += {integer(QStringLiteral("modbusDelay"), QT_TR_NOOP("响应延时(ms)"), 0, 0, 5000),
                  described(boolean(QStringLiteral("modbusExceptions"), QT_TR_NOOP("异常响应"), true),
                            QStringLiteral("关掉后出错的请求不应答"))}; // i18n: ignore
        struct Table
        {
            const char *name;
            const char *start;
            const char *count;
        };
        static constexpr Table tables[] = {{"Co", QT_TR_NOOP("线圈起始"), QT_TR_NOOP("线圈数量")},
                                           {"Di", QT_TR_NOOP("离散输入起始"), QT_TR_NOOP("离散输入数量")},
                                           {"Hr", QT_TR_NOOP("保持寄存器起始"), QT_TR_NOOP("保持寄存器数量")},
                                           {"Ir", QT_TR_NOOP("输入寄存器起始"), QT_TR_NOOP("输入寄存器数量")}};
        for (const Table &table : tables) {
            const QString name = QLatin1String(table.name);
            props += {integer(QStringLiteral("slave%1Start").arg(name), QString::fromUtf8(table.start), 0, 0, 65535),
                      integer(QStringLiteral("slave%1Count").arg(name), QString::fromUtf8(table.count), 100, 0, 10000)};
        }
        props.append(described(text(QStringLiteral("slaveInit"), QT_TR_NOOP("初始值"), QString()),
                               QStringLiteral("每行一条 `区地址=值`，如 `hr100=1234`、`co3=1`；" // i18n: ignore
                                              "寄存器 −32768–65535，线圈、离散输入 0 或 1")));   // i18n: ignore
    }
    props.append(parserConfig());
    props += autoConnectProperties();
    return props;
}

// The framing fields every command-sending widget shares, between the mode and Modbus.
QList<PropDef> hexFraming(const QStringList &dataTypes, const QString &dataTypeDefault, bool newlineFirst)
{
    QList<PropDef> out{str(QStringLiteral("frameHeader"), QT_TR_NOOP("帧头(HEX)"), QString()),
                       str(QStringLiteral("frameTail"), QT_TR_NOOP("帧尾(HEX)"), QString())};
    const PropDef newline =
        choice(QStringLiteral("commandNewline"), QT_TR_NOOP("换行符"), QStringLiteral("\\r\\n"), kNewlines());
    if (newlineFirst) {
        out.append(newline);
    }
    out.append(choice(QStringLiteral("dataType"), QT_TR_NOOP("数据类型"), dataTypeDefault, dataTypes));
    out.append(choice(QStringLiteral("byteOrder"), QT_TR_NOOP("字节序"),
                      QStringLiteral("大端(BE)"), // i18n: value
                      kByteOrders()));
    if (!newlineFirst) {
        out.append(newline);
    }
    return out;
}

// CAN mode: the message a command sets (a DBC message's name, or an ID) and how it goes out. Only FluentHMI Studio
// sends CAN.
QList<PropDef> canCommand()
{
    return {described(str(QStringLiteral("canId"), QT_TR_NOOP("CAN 报文"), QString()).withHelp("can.signal-command"),
                      QStringLiteral("DBC 报文名，或十六进制 ID（如 `102`、`18FF50E5`）；有信号的报文发送模板写 " // i18n: ignore
                                     "`信号=值`（十进制物理值，`0x` 开头为原始值），原始 ID 按 HEX 模式组字节")),                                // i18n: ignore
            described(boolean(QStringLiteral("canFd"), QT_TR_NOOP("CAN FD 帧"), false),
                      QStringLiteral("只用于原始 ID；DBC 报文是否 FD 由 DBC 决定")), // i18n: ignore
            described(integer(QStringLiteral("canCycle"), QT_TR_NOOP("循环周期(ms)"), 0, 0, 60000).withHelp("can.signal-command"),
                      QStringLiteral("大于 0 时连接期间按此周期重发；0 时用 DBC 的 GenMsgCycleTime，没有则只发一次"))}; // i18n: ignore
}

QList<PropDef> s7Command()
{
    return {str(QStringLiteral("commandTargetId"), QT_TR_NOOP("发送连接"), QString()),
            PropDef{QStringLiteral("s7Command"), QT_TR_NOOP("S7 写入"), PropType::Object,
                    QJsonObject{{QStringLiteral("address"),QStringLiteral("DB1.DBD4")},
                                {QStringLiteral("dataType"),QStringLiteral("REAL")},
                                {QStringLiteral("value"),QStringLiteral("1")},
                                {QStringLiteral("onValue"),QStringLiteral("1")},
                                {QStringLiteral("offValue"),QStringLiteral("0")}}, {}, std::nullopt, std::nullopt, false, {}},
            PropDef{QStringLiteral("opcuaCommand"), QT_TR_NOOP("OPC UA 写入"), PropType::Object,
                    QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("ns=2;s=Demo.Setpoint")},
                                {QStringLiteral("dataType"), QStringLiteral("Auto")},
                                {QStringLiteral("value"), QStringLiteral("1")},
                                {QStringLiteral("onValue"), QStringLiteral("true")},
                                {QStringLiteral("offValue"), QStringLiteral("false")}},
                    {}, std::nullopt, std::nullopt, false, {}},
            PropDef{QStringLiteral("mcCommand"), QT_TR_NOOP("三菱 MC 写入"), PropType::Object,
                    QJsonObject{{QStringLiteral("address"), QStringLiteral("D100")},
                                {QStringLiteral("dataType"), QStringLiteral("uint16")},
                                {QStringLiteral("wordOrder"), Mc::WordOrderLowFirst},
                                {QStringLiteral("value"), QStringLiteral("1")},
                                {QStringLiteral("onValue"), QStringLiteral("1")},
                                {QStringLiteral("offValue"), QStringLiteral("0")}},
                    {}, std::nullopt, std::nullopt, false, {}},
            PropDef{QStringLiteral("scpiCommand"), QT_TR_NOOP("SCPI 写入"), PropType::Object,
                    QJsonObject{{QStringLiteral("command"), QStringLiteral(":SOUR:VOLT {value}")},
                                {QStringLiteral("writeTemplate"), QStringLiteral(":SOUR:VOLT {value}")},
                                {QStringLiteral("dataType"), QStringLiteral("float64")},
                                {QStringLiteral("value"), QStringLiteral("5.0")},
                                {QStringLiteral("onValue"), QStringLiteral("ON")},
                                {QStringLiteral("offValue"), QStringLiteral("OFF")}},
                    {}, std::nullopt, std::nullopt, false, {}},
            PropDef{QStringLiteral("pluginCommand"), QT_TR_NOOP("协议插件写入"), PropType::Object,
                    QJsonObject{{QStringLiteral("address"), QStringLiteral("setpoint.ch1")},
                                {QStringLiteral("dataType"), QStringLiteral("float64")},
                                {QStringLiteral("value"), QStringLiteral("1")},
                                {QStringLiteral("onValue"), QStringLiteral("1")},
                                {QStringLiteral("offValue"), QStringLiteral("0")}},
                    {}, std::nullopt, std::nullopt, false, {}},
            PropDef{QStringLiteral("adsCommand"), QT_TR_NOOP("倍福 ADS 写入"), PropType::Object,
                    QJsonObject{{QStringLiteral("address"), QStringLiteral("MAIN.fSetpoint")},
                                {QStringLiteral("dataType"), QStringLiteral("float32")},
                                {QStringLiteral("value"), QStringLiteral("1")},
                                {QStringLiteral("onValue"), QStringLiteral("1")},
                                {QStringLiteral("offValue"), QStringLiteral("0")}},
                    {}, std::nullopt, std::nullopt, false, {}}};
}

QList<PropDef> notification(const QString &event, const QString &content, const QString &type)
{
    return {boolean(QStringLiteral("notify"), event, false),
            str(QStringLiteral("notifyTitle"), QT_TR_NOOP("通知标题"), QT_TR_NOOP("提示")),
            str(QStringLiteral("notifyContent"), QT_TR_NOOP("通知内容"), content),
            choice(QStringLiteral("notifyType"), QT_TR_NOOP("通知类型"), type, kNotifyTypes()),
            integer(QStringLiteral("notifyDuration"), QT_TR_NOOP("通知时长(ms)"), 3000, 500, 30000)};
}

WidgetMeta meta(const QString &type, const QString &display, WidgetCategory category, const QString &icon, int w,
                int h, QList<PropDef> props, int minW = 30, int minH = 20, bool container = false)
{
    WidgetMeta m;
    m.typeName = type;
    m.displayName = display;
    m.category = category;
    m.icon = icon;
    m.defaultWidth = w;
    m.defaultHeight = h;
    m.properties = std::move(props);
    m.minWidth = minW;
    m.minHeight = minH;
    m.container = container;
    return m;
}

QList<WidgetMeta> basicWidgets()
{
    const PropDef mode =
        choice(QStringLiteral("commandMode"), QT_TR_NOOP("发送模式"), QStringLiteral("文本"), // i18n: value
               kCommandModes()).withHelp("command.templates");
    const PropDef tpl = str(QStringLiteral("commandTemplate"), QT_TR_NOOP("发送模板"), QStringLiteral("{value}")).withHelp("can.signal-command");
    // JSON mode's own line ending, so that it defaults to none while 文本 keeps CR LF.
    const PropDef jsonNewline = choice(QStringLiteral("commandJsonNewline"), QT_TR_NOOP("换行符"),
                                       QStringLiteral("无"), // i18n: value
                                       kNewlines());
    const PropDef slave = integer(QStringLiteral("mbSlave"), QT_TR_NOOP("从站地址"), 1, 1, 247);
    const PropDef address = integer(QStringLiteral("mbAddress"), QT_TR_NOOP("寄存器地址"), 0, 0, 65535).withHelp("modbus.addressing");
    // A count for reads, or a value as text to preserve the full range of the selected type.
    const PropDef mbValue = str(QStringLiteral("mbValue"), QT_TR_NOOP("Modbus 参数"), QStringLiteral("1"));
    // How a written value fills registers: FC 06 takes a 16-bit type, FC 16 any of them.
    const PropDef dataType = choice(QStringLiteral("mbDataType"), QT_TR_NOOP("数据类型"), QStringLiteral("uint16"),
                                    CommandEncoder::dataTypes());
    const PropDef regOrder = choice(QStringLiteral("mbRegOrder"), QT_TR_NOOP("寄存器序"),
                                    CommandEncoder::registerOrders().first(), CommandEncoder::registerOrders());

    QList<PropDef> button{str(QStringLiteral("text"), QT_TR_NOOP("文本"), QT_TR_NOOP("按钮")),
                          choice(QStringLiteral("buttonStyle"), QT_TR_NOOP("按钮风格"),
                                 QStringLiteral("标准"), // i18n: value
                                 {QStringLiteral("标准"), QStringLiteral("强调"), // i18n: value
                                  QStringLiteral("轻量"), QStringLiteral("描边")}).withHelp("widget.appearance"), // i18n: value
                          boolean(QStringLiteral("enabled"), QT_TR_NOOP("启用"), true),
                          choice(QStringLiteral("triggerMode"), QT_TR_NOOP("触发方式"), ButtonTrigger::Click, ButtonTrigger::options()),
                          mode,
                          rows(QStringLiteral("commandInputs"), QT_TR_NOOP("输入列表"), {},
                               {{QStringLiteral("inputId"), QT_TR_NOOP("输入框")},
                                {QStringLiteral("dataType"), QT_TR_NOOP("数据类型")},
                                {QStringLiteral("variable"), QT_TR_NOOP("模板变量")},
                                {CommandEncoder::ValueExpression, QT_TR_NOOP("发送数值换算")}}),
                          command(QStringLiteral("command"), QT_TR_NOOP("发送内容")),
                          command(QStringLiteral("releaseCommand"), QT_TR_NOOP("松开发送内容")), tpl, jsonNewline};
    button += hexFraming(kHexTypes(), QStringLiteral("HEX字符串"), false); // i18n: value
    button += {slave,
               choice(QStringLiteral("mbFunc"), QT_TR_NOOP("功能码"), QStringLiteral("03 读保持寄存器"), // i18n: value
                      kAllFunctions()),
               address,
               integer(QStringLiteral("mbBit"), QT_TR_NOOP("位号"), CommandEncoder::WholeRegister, -1, 15),
               choice(QStringLiteral("mbBitAction"), QT_TR_NOOP("位操作"), CommandEncoder::bitActions().first(),
                      CommandEncoder::bitActions()),
               choice(QStringLiteral("releaseMbBitAction"), QT_TR_NOOP("松开位操作"), QStringLiteral("复位"), // i18n: value
                      CommandEncoder::bitActions()),
               dataType,
               regOrder,
               mbValue};
    button += canCommand();
    button += s7Command();
    button += notification(QT_TR_NOOP("按下通知"), QT_TR_NOOP("按钮已按下"), QStringLiteral("成功")); // i18n: value

    QList<PropDef> label{
        str(QStringLiteral("text"), QT_TR_NOOP("文本"), QT_TR_NOOP("标签"), true),
        integer(QStringLiteral("fontSize"), QT_TR_NOOP("字号"), 14, 8, 72),
        boolean(QStringLiteral("bold"), QT_TR_NOOP("加粗"), false),
        choice(QStringLiteral("alignment"), QT_TR_NOOP("对齐"), QStringLiteral("Left"),
               {QStringLiteral("Left"), QStringLiteral("Center"), QStringLiteral("Right")}),
        choice(QStringLiteral("displayFormat"), QT_TR_NOOP("显示格式"), QStringLiteral("自动"), // i18n: value
               kDisplayFormats()),
        choice(QStringLiteral("decimals"), QT_TR_NOOP("小数位数"), QStringLiteral("自动"), // i18n: value
               kDecimals())};

    const QList<QJsonValue> numericInputs{QStringLiteral("integer"), QStringLiteral("decimal")};
    QList<PropDef> lineEdit{str(QStringLiteral("title"), QT_TR_NOOP("标题"), QString()),
                            str(QStringLiteral("placeholderText"), QT_TR_NOOP("占位文本"), QT_TR_NOOP("请输入...")),
                            choice(QStringLiteral("inputType"), QT_TR_NOOP("输入类型"), QStringLiteral("text"),
                                   {QStringLiteral("text"), QStringLiteral("integer"), QStringLiteral("decimal")})
                                .withHelp("input.limits"),
                            str(QStringLiteral("inputMin"), QT_TR_NOOP("输入下限"), QString())
                                .visibleWhen("inputType", numericInputs),
                            str(QStringLiteral("inputMax"), QT_TR_NOOP("输入上限"), QString())
                                .visibleWhen("inputType", numericInputs),
                            choice(QStringLiteral("outOfRange"), QT_TR_NOOP("超范围处理"), QStringLiteral("reject"),
                                   {QStringLiteral("reject"), QStringLiteral("clamp")})
                                .visibleWhen("inputType", numericInputs).withHelp("input.limits"),
                            str(QStringLiteral("inputHint"), QT_TR_NOOP("输入提示"), QString()),
                            str(QStringLiteral("parameterName"), QT_TR_NOOP("工程参数"), QString()).withHelp("project.logic"),
                            str(QStringLiteral("text"), QT_TR_NOOP("默认值"), QString()),
                            boolean(QStringLiteral("inputOnly"), QT_TR_NOOP("仅输入"), false),
                            mode,
                            tpl,
                            jsonNewline};
    lineEdit += hexFraming(kHexTypes(), QStringLiteral("HEX字符串"), false); // i18n: value
    lineEdit.append(str(CommandEncoder::SendValueExpression, QT_TR_NOOP("发送数值换算"), QString())
                       .withHelp("command.hex-conversion"));
    lineEdit += {slave,
                 choice(QStringLiteral("mbFunc"), QT_TR_NOOP("功能码"), QStringLiteral("06 写单寄存器"), // i18n: value
                        kInputFunctions()),
                 address, dataType, regOrder};
    lineEdit += canCommand();
    lineEdit += s7Command();

    QList<PropDef> combo{choice(QStringLiteral("selectionStyle"), QT_TR_NOOP("选择样式"),
                                QStringLiteral("下拉框"), // i18n: value
                                {QStringLiteral("下拉框"), QStringLiteral("分段"), QStringLiteral("单选组")}).withHelp("widget.selection"), // i18n: value
                         str(QStringLiteral("enumTable"), QT_TR_NOOP("工程枚举表"), QString()),
                         rows(QStringLiteral("options"), QT_TR_NOOP("选项与发送值"),
                              QJsonArray{QJsonObject{{"label", QT_TR_NOOP("选项1")}, {"value", ""}},
                                         QJsonObject{{"label", QT_TR_NOOP("选项2")}, {"value", ""}},
                                         QJsonObject{{"label", QT_TR_NOOP("选项3")}, {"value", ""}}},
                              {{QStringLiteral("label"), QT_TR_NOOP("选项名称")},
                               {QStringLiteral("value"), QT_TR_NOOP("发送值")}}),
                         integer(QStringLiteral("currentIndex"), QT_TR_NOOP("默认选项"), 0, 0, 99),
                         boolean(QStringLiteral("sendOnSelect"), QT_TR_NOOP("选中发送"), false),
                         mode,
                         tpl,
                         jsonNewline};
    combo += hexFraming(kHexTypes(), QStringLiteral("HEX字符串"), false); // i18n: value
    combo += {slave,
              choice(QStringLiteral("mbFunc"), QT_TR_NOOP("功能码"), QStringLiteral("06 写单寄存器"), // i18n: value
                     kInputFunctions()),
              address,
              dataType,
              regOrder};
    combo += canCommand();
    combo += s7Command();

    QList<PropDef> toggle{choice(QStringLiteral("switchStyle"), QT_TR_NOOP("开关样式"),
                                 QStringLiteral("开关"), // i18n: value
                                 {QStringLiteral("开关"), QStringLiteral("复选框"), // i18n: value
                                  QStringLiteral("自锁按钮"), QStringLiteral("胶囊自锁")}).withHelp("widget.selection"), // i18n: value
                          str(QStringLiteral("label"), QT_TR_NOOP("标签"), QT_TR_NOOP("开关")),
                          str(QStringLiteral("checkedLabel"), QT_TR_NOOP("开启文本"), QString())
                              .visibleWhen("switchStyle", {QStringLiteral("自锁按钮"), QStringLiteral("胶囊自锁")}), // i18n: value
                          str(QStringLiteral("parameterName"), QT_TR_NOOP("布尔工程参数"), QString()).withHelp("project.logic"),
                          boolean(QStringLiteral("checked"), QT_TR_NOOP("默认开启"), false),
                          choice(QStringLiteral("onCondition"), QT_TR_NOOP("状态判定"),
                                 QStringLiteral("非零为开"),                                  // i18n: value
                                 {QStringLiteral("非零为开"), QStringLiteral("等于指定值")}), // i18n: value
                          str(QStringLiteral("onValue"), QT_TR_NOOP("开启判定值"), QStringLiteral("1")),
                          str(QStringLiteral("offFeedbackValue"), QT_TR_NOOP("关闭判定值"), QString()),
                          mode,
                          command(QStringLiteral("onCommand"), QT_TR_NOOP("开启命令")),
                          command(QStringLiteral("offCommand"), QT_TR_NOOP("关闭命令")),
                          tpl,
                          jsonNewline};
    toggle += hexFraming(kHexTypes(), QStringLiteral("HEX字符串"), false); // i18n: value
    toggle += {slave,
               choice(QStringLiteral("mbArea"), QT_TR_NOOP("写入区"), QStringLiteral("线圈"), // i18n: value
                      {QStringLiteral("线圈"), ModbusArea::HoldingRegisters, ModbusArea::HoldingRegisterBit}), // i18n: value
               integer(QStringLiteral("mbAddress"), QT_TR_NOOP("写入地址"), 0, 0, 65535).withHelp("modbus.addressing"),
               integer(QStringLiteral("mbBit"), QT_TR_NOOP("位号"), 0, 0, 15)};
    toggle += canCommand();
    toggle += s7Command();
    toggle += notification(QT_TR_NOOP("切换通知"), QT_TR_NOOP("开关已切换"), QStringLiteral("信息")); // i18n: value

    const auto ranged = [&](int value, bool suffix) {
        QList<PropDef> props{integer(QStringLiteral("minimum"), QT_TR_NOOP("最小值"), 0, -99999, 99999),
                             integer(QStringLiteral("maximum"), QT_TR_NOOP("最大值"), 100, -99999, 99999),
                             integer(QStringLiteral("value"), QT_TR_NOOP("默认值"), value, -99999, 99999)};
        if (suffix) {
            props.append(str(QStringLiteral("suffix"), QT_TR_NOOP("后缀"), QString()));
        }
        props += {boolean(QStringLiteral("sendOnChange"), QT_TR_NOOP("变化时向设备下发"), false), mode, tpl, jsonNewline};
        props += hexFraming(kNumericTypes(), QStringLiteral("uint16"), true);
        props += {slave,
                  choice(QStringLiteral("mbFunc"), QT_TR_NOOP("功能码"), QStringLiteral("06 写单寄存器"), // i18n: value
                         kWriteFunctions()),
                  address, dataType, regOrder};
        props += canCommand();
    props += s7Command();
        return props;
    };

    // Only the slider can show its limits: they sit at the ends of its row, which a spin box has no use for.
    QList<PropDef> sliderProps = ranged(50, false);
    sliderProps.insert(3, described(boolean(QStringLiteral("showRange"), QT_TR_NOOP("显示上下限"), false),
                                    QStringLiteral("在滑块两端显示最小值和最大值"))); // i18n: ignore

    QList<PropDef> spinProps = ranged(0, true);
    for (int i = 0; i < 3; ++i)
        spinProps[i].type = PropType::Float;
    spinProps.prepend(integer(QStringLiteral("decimals"), QT_TR_NOOP("小数位数"), 2, 0, 6));
    spinProps.prepend(choice(QStringLiteral("numberMode"), QT_TR_NOOP("数值模式"),
                             QStringLiteral("整数"), // i18n: value
                             {QStringLiteral("整数"), QStringLiteral("小数")}).withHelp("input.number")); // i18n: value
    spinProps.insert(5, real(QStringLiteral("singleStep"), QT_TR_NOOP("步长"), 1, 0.000001, 99999));

    return {meta(QStringLiteral("PushButton"), QT_TR_NOOP("按钮"), WidgetCategory::Basic, QStringLiteral("button"), 120,
                 36, button),
            meta(QStringLiteral("Label"), QT_TR_NOOP("标签"), WidgetCategory::Basic, QStringLiteral("font"), 120, 30,
                 label),
            meta(QStringLiteral("LineEdit"), QT_TR_NOOP("输入框"), WidgetCategory::Basic, QStringLiteral("text_field"),
                 200, 36, lineEdit),
            meta(QStringLiteral("ComboBox"), QT_TR_NOOP("下拉框"), WidgetCategory::Basic, QStringLiteral("dropdown"),
                 160, 36, combo),
            meta(QStringLiteral("ToggleSwitch"), QT_TR_NOOP("开关"), WidgetCategory::Basic, QStringLiteral("toggle"),
                 140, 30, toggle),
            meta(QStringLiteral("Slider"), QT_TR_NOOP("滑块"), WidgetCategory::Basic, QStringLiteral("slider"), 200, 30,
                 sliderProps),
            meta(QStringLiteral("SpinBox"), QT_TR_NOOP("数值框"), WidgetCategory::Basic, QStringLiteral("spin_box"),
                 140, 36, spinProps)};
}

QList<WidgetMeta> layoutWidgets()
{
    const PropDef spacing = integer(QStringLiteral("spacing"), QT_TR_NOOP("间距"), 8, 0, 100);
    return {
        meta(QStringLiteral("HBoxLayout"), QT_TR_NOOP("水平布局"), WidgetCategory::Layout, QStringLiteral("columns"),
             300, 80, {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("水平布局")), spacing}, 60, 40,
             true),
        meta(QStringLiteral("VBoxLayout"), QT_TR_NOOP("垂直布局"), WidgetCategory::Layout, QStringLiteral("rows"), 200,
             200, {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("垂直布局")), spacing}, 60, 40, true),
        meta(QStringLiteral("FlexLayout"), QT_TR_NOOP("弹性布局"), WidgetCategory::Layout, QStringLiteral("layout"),
             400, 200,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("弹性布局")),
              choice(QStringLiteral("direction"), QT_TR_NOOP("方向"), QStringLiteral("row"),
                     {QStringLiteral("row"), QStringLiteral("column")}),
              spacing},
             100, 60, true),
        meta(QStringLiteral("GroupBox"), QT_TR_NOOP("分组框"), WidgetCategory::Layout, QStringLiteral("group_box"), 280,
             180, {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("分组"))}, 80, 60, true),
        meta(QStringLiteral("TabWidget"), QT_TR_NOOP("分页容器"), WidgetCategory::Layout, QStringLiteral("tabs"), 350,
             250,
             {choice(QStringLiteral("navigationStyle"), QT_TR_NOOP("导航风格"),
                     QStringLiteral("经典选项卡"), // i18n: value
                     {QStringLiteral("经典选项卡"), QStringLiteral("下划线导航"), // i18n: value
                      QStringLiteral("分段导航"), QStringLiteral("文档页签")}).withHelp("layout.pages"), // i18n: value
              text(QStringLiteral("tabNames"), QT_TR_NOOP("标签名称"), QT_TR_NOOP("标签1\n标签2\n标签3")),
              integer(QStringLiteral("currentTab"), QT_TR_NOOP("运行时启动页"), 0, 0, 9999),
              choice(QStringLiteral("tabLayout"), QT_TR_NOOP("当前页布局"), QStringLiteral("自由"), // i18n: value
                     {QStringLiteral("自由"), QStringLiteral("垂直"), QStringLiteral("水平"),       // i18n: value
                      QStringLiteral("弹性(Flex)")})},                                              // i18n: value
             150, 80, true),
        meta(QStringLiteral("Separator"), QT_TR_NOOP("分割线"), WidgetCategory::Layout, QStringLiteral("remove"), 200,
             2,
             {choice(QStringLiteral("orientation"), QT_TR_NOOP("方向"), QStringLiteral("horizontal"),
                     {QStringLiteral("horizontal"), QStringLiteral("vertical")})},
             20, 2),
        meta(QStringLiteral("CardContainer"), QT_TR_NOOP("卡片容器"), WidgetCategory::Layout, QStringLiteral("card"),
             300, 200,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QString()),
              choice(QStringLiteral("cardStyle"), QT_TR_NOOP("卡片风格"), QStringLiteral("标准"), // i18n: value
                     {QStringLiteral("标准"), QStringLiteral("透明"), QStringLiteral("描边")}).withHelp("widget.appearance"), // i18n: value
              choice(QStringLiteral("layout"), QT_TR_NOOP("布局"), QStringLiteral("自由"),      // i18n: value
                     {QStringLiteral("自由"), QStringLiteral("垂直"), QStringLiteral("水平")}), // i18n: value
              spacing.visibleWhen("layout", {QStringLiteral("自由")}, true)}, // i18n: value
             80, 60, true),
    };
}

QList<WidgetMeta> displayWidgets()
{
    return {
        meta(QStringLiteral("LEDIndicator"), QT_TR_NOOP("LED指示灯"), WidgetCategory::Display, QStringLiteral("led"),
             140, 30,
             {str(QStringLiteral("label"), QT_TR_NOOP("标签"), QT_TR_NOOP("状态")),
              choice(QStringLiteral("stateMode"), QT_TR_NOOP("状态显示"), QStringLiteral("开关量"), // i18n: value
                     {QStringLiteral("开关量"), QStringLiteral("多状态")}).withHelp("display.enum"), // i18n: value
              text(QStringLiteral("textList"), QT_TR_NOOP("枚举映射"), QString()).withHelp("display.enum"),
              str(QStringLiteral("enumTable"), QT_TR_NOOP("工程枚举表"), QString()),
              PropDef{QStringLiteral("ledEffects"), QT_TR_NOOP("灯效"), PropType::Object, QJsonObject(), {}, {}, {}, false, {}},
              str(QStringLiteral("stateValue"), QT_TR_NOOP("预览值"), QStringLiteral("0")),
              choice(QStringLiteral("color"), QT_TR_NOOP("颜色"), QStringLiteral("green"),
                     {QStringLiteral("green"), QStringLiteral("red"), QStringLiteral("yellow"), QStringLiteral("blue"),
                      QStringLiteral("orange"), QStringLiteral("cyan"), QStringLiteral("purple"),
                      QStringLiteral("white"), QStringLiteral("gray")}),
              choice(QStringLiteral("ledShape"), QT_TR_NOOP("形状"), QStringLiteral("圆形"), // i18n: value
                     {QStringLiteral("圆形"), QStringLiteral("圆角方形"), QStringLiteral("方形"), QStringLiteral("胶囊灯牌")}), // i18n: value
              choice(QStringLiteral("ledSize"), QT_TR_NOOP("灯珠尺寸"), QStringLiteral("随控件缩放"), // i18n: value
                     {QStringLiteral("随控件缩放"), QStringLiteral("小"), QStringLiteral("标准"), QStringLiteral("大"), QStringLiteral("超大")}), // i18n: value
              choice(QStringLiteral("labelPosition"), QT_TR_NOOP("标签位置"), QStringLiteral("右侧"), // i18n: value
                     {QStringLiteral("右侧"), QStringLiteral("底部"), QStringLiteral("内部居中"), QStringLiteral("隐藏")}), // i18n: value
              integer(QStringLiteral("fontSize"), QT_TR_NOOP("字号"), 14, 10, 64),
              boolean(QStringLiteral("blink"), QT_TR_NOOP("点亮闪烁"), false),
              boolean(QStringLiteral("on"), QT_TR_NOOP("点亮"), true, true),
              str(QStringLiteral("onValue"), QT_TR_NOOP("亮值"), QStringLiteral("1")),
              str(QStringLiteral("offValue"), QT_TR_NOOP("灭值"), QStringLiteral("0"))}),
        meta(QStringLiteral("AlarmBanner"), QT_TR_NOOP("报警栏"), WidgetCategory::Display, QStringLiteral("info"), 650,
             65, {}, 320, 50),
        meta(QStringLiteral("AlarmList"), QT_TR_NOOP("报警列表"), WidgetCategory::Display, QStringLiteral("info"), 800,
             320, {}, 480, 160),
        meta(QStringLiteral("NumericDisplay"), QT_TR_NOOP("数值显示"), WidgetCategory::Display,
             QStringLiteral("seven_segment"), 160, 90,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("温度")),
              choice(QStringLiteral("displayStyle"), QT_TR_NOOP("显示样式"), QStringLiteral("数值"), // i18n: value
                     {QStringLiteral("数值"), QStringLiteral("状态徽标")}).withHelp("display.enum"), // i18n: value
              choice(QStringLiteral("cardStyle"), QT_TR_NOOP("卡片风格"), QStringLiteral("标准"), // i18n: value
                     {QStringLiteral("标准"), QStringLiteral("透明"), QStringLiteral("描边")}).withHelp("widget.appearance"), // i18n: value
              str(QStringLiteral("value"), QT_TR_NOOP("数值"), QStringLiteral("0.00"), true),
              str(QStringLiteral("unit"), QT_TR_NOOP("单位"), QStringLiteral("°C")),
              integer(QStringLiteral("fontSize"), QT_TR_NOOP("字号"), 28, 12, 72),
              choice(QStringLiteral("displayFormat"), QT_TR_NOOP("显示格式"), QStringLiteral("自动"), // i18n: value
                     kDisplayFormats() + QStringList{QStringLiteral("枚举")}),                          // i18n: value
              text(QStringLiteral("textList"), QT_TR_NOOP("枚举映射"), QString()).withHelp("display.enum"),
              str(QStringLiteral("unknownText"), QT_TR_NOOP("未匹配文字"), QString()),
              str(QStringLiteral("enumTable"), QT_TR_NOOP("工程枚举表"), QString()),
              color(QStringLiteral("unknownColor"), QT_TR_NOOP("未匹配颜色"), QStringLiteral("#d13438")),
              choice(QStringLiteral("decimals"), QT_TR_NOOP("小数位数"),
                     QStringLiteral("自动"), // i18n: value
                     kDecimals()),
              colorRanges().visibleWhen("displayFormat", {QStringLiteral("枚举")}, true)}), // i18n: value
        meta(QStringLiteral("ProgressBar"), QT_TR_NOOP("进度条"), WidgetCategory::Display,
             QStringLiteral("progress_bar"), 250, 20,
             {integer(QStringLiteral("value"), QT_TR_NOOP("当前值"), 50, 0, 99999, true),
              integer(QStringLiteral("maximum"), QT_TR_NOOP("最大值"), 100, 1, 99999), colorRanges()},
             30, 10),
        meta(QStringLiteral("ProgressRingDisplay"), QT_TR_NOOP("进度环"), WidgetCategory::Display,
             QStringLiteral("progress_ring"), 120, 130,
             {str(QStringLiteral("label"), QT_TR_NOOP("标签"), QT_TR_NOOP("进度")),
              integer(QStringLiteral("value"), QT_TR_NOOP("当前值"), 0, 0, 99999, true),
              integer(QStringLiteral("maximum"), QT_TR_NOOP("最大值"), 100, 1, 99999)},
             80, 80),
        meta(QStringLiteral("ImageDisplay"), QT_TR_NOOP("图片显示"), WidgetCategory::Display, QStringLiteral("photo"),
             200, 150,
             {str(QStringLiteral("imagePath"), QT_TR_NOOP("图片路径"), QString()),
              described(choice(QStringLiteral("scaleMode"), QT_TR_NOOP("缩放方式"),
                               QStringLiteral("适应"),                               // i18n: value
                               {QStringLiteral("适应"), QStringLiteral("拉伸"),      // i18n: value
                                QStringLiteral("原始大小")}),                        // i18n: value
                        QStringLiteral("适应：保持比例放到最大；拉伸：铺满控件框；"  // i18n: ignore
                                       "原始大小：按图片的像素大小，放不下时缩小")), // i18n: ignore
              described(integer(QStringLiteral("rotation"), QT_TR_NOOP("旋转(°)"), 0, 0, 359),
                        QStringLiteral("顺时针，绕中心转；控件框不动，整张图片缩小到放得进框里")), // i18n: ignore
              described(boolean(QStringLiteral("mirrorH"), QT_TR_NOOP("水平镜像"), false),
                        QStringLiteral("左右翻转，在旋转之前")), // i18n: ignore
              described(boolean(QStringLiteral("mirrorV"), QT_TR_NOOP("垂直镜像"), false),
                        QStringLiteral("上下翻转，在旋转之前"))}), // i18n: ignore
        meta(QStringLiteral("VisionView"), QT_TR_NOOP("视觉画面"), WidgetCategory::Display, QStringLiteral("camera"),
             420, 280,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("视觉画面")),
              choice(QStringLiteral("sourceMode"), QT_TR_NOOP("视频源模式"),
                     QStringLiteral("本地图像/测试源"), // i18n: value
                     {QStringLiteral("本地图像/测试源"), QStringLiteral("HTTP MJPEG"), // i18n: value
                      QStringLiteral("HTTP 快照轮询"), QStringLiteral("WebSocket 帧流")}), // i18n: value
              str(QStringLiteral("sourceUrl"), QT_TR_NOOP("图像源地址"), QString()),
              integer(QStringLiteral("pollIntervalMs"), QT_TR_NOOP("轮询间隔(ms)"), 250, 100, 10000)
                  .visibleWhen("sourceMode", {QStringLiteral("HTTP 快照轮询")}), // i18n: value
              choice(QStringLiteral("aspectMode"), QT_TR_NOOP("缩放模式"),
                     QStringLiteral("保持比例"), // i18n: value
                     {QStringLiteral("保持比例"), QStringLiteral("铺满裁剪")}), // i18n: value
              str(QStringLiteral("verdict"), QT_TR_NOOP("判定结果"), QString(), true),
              str(QStringLiteral("resultPoint"), QT_TR_NOOP("判定结果数据点"), QString()),
              str(QStringLiteral("snPoint"), QT_TR_NOOP("条码/SN数据点"), QString()),
              str(QStringLiteral("scorePoint"), QT_TR_NOOP("置信度数据点"), QString()),
              boolean(QStringLiteral("showHud"), QT_TR_NOOP("显示信息浮层"), true),
              boolean(QStringLiteral("showCrosshair"), QT_TR_NOOP("显示十字准星"), true),
              boolean(QStringLiteral("roiEnabled"), QT_TR_NOOP("显示 ROI 框"), true),
              str(QStringLiteral("roiLabel"), QT_TR_NOOP("ROI 标签"), QStringLiteral("ROI-1")),
              real(QStringLiteral("roiX"), QT_TR_NOOP("ROI X"), 0.22, 0.0, 1.0),
              real(QStringLiteral("roiY"), QT_TR_NOOP("ROI Y"), 0.22, 0.0, 1.0),
              real(QStringLiteral("roiW"), QT_TR_NOOP("ROI 宽度"), 0.56, 0.0, 1.0),
              real(QStringLiteral("roiH"), QT_TR_NOOP("ROI 高度"), 0.56, 0.0, 1.0),
              str(QStringLiteral("roiXPoint"), QT_TR_NOOP("ROI X 数据点"), QString()),
              str(QStringLiteral("roiYPoint"), QT_TR_NOOP("ROI Y 数据点"), QString()),
              str(QStringLiteral("roiWPoint"), QT_TR_NOOP("ROI 宽度数据点"), QString()),
              str(QStringLiteral("roiHPoint"), QT_TR_NOOP("ROI 高度数据点"), QString()),
              boolean(QStringLiteral("recordToFault"), QT_TR_NOOP("NG 时关联故障录波"), true)},
             180, 120),
        []() {
            QList<PropDef> props{
                str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("倒计时")),
                choice(QStringLiteral("cardStyle"), QT_TR_NOOP("卡片风格"), QStringLiteral("标准"), // i18n: value
                       {QStringLiteral("标准"), QStringLiteral("透明"), QStringLiteral("描边")}) // i18n: value
                    .withHelp("widget.appearance"),
                choice(QStringLiteral("timerMode"), QT_TR_NOOP("计时模式"), TimerMode::Countdown,
                       TimerMode::options()),
                integer(QStringLiteral("durationSeconds"), QT_TR_NOOP("设定时长(秒)"), 60, 1, 35999999)
                    .visibleWhen("timerMode", {TimerMode::Countdown, TimerMode::CountUp}),
                str(QStringLiteral("durationPoint"), QT_TR_NOOP("时长数据点"), QString())
                    .visibleWhen("timerMode", {TimerMode::Countdown, TimerMode::CountUp}),
                str(QStringLiteral("triggerPoint"), QT_TR_NOOP("启停控制点"), QString())
                    .visibleWhen("timerMode", {TimerMode::ExternalRemaining}, true),
                str(QStringLiteral("resetPoint"), QT_TR_NOOP("复位控制点"), QString())
                    .visibleWhen("timerMode", {TimerMode::ExternalRemaining}, true),
                real(QStringLiteral("remainingSeconds"), QT_TR_NOOP("外部剩余秒数"), 60, 0, 35999999, true)
                    .visibleWhen("timerMode", {TimerMode::ExternalRemaining}),
                integer(QStringLiteral("sourceTimeoutMs"), QT_TR_NOOP("外部数据超时(ms)"), 5000, 100, 86400000)
                    .visibleWhen("timerMode", {TimerMode::ExternalRemaining}),
                choice(QStringLiteral("timeFormat"), QT_TR_NOOP("时间格式"), QStringLiteral("HH:mm:ss"),
                       {QStringLiteral("HH:mm:ss"), QStringLiteral("mm:ss"), QStringLiteral("自动")}), // i18n: value
                integer(QStringLiteral("warningSeconds"), QT_TR_NOOP("到期预警(秒)"), 10, 0, 86400)
                    .visibleWhen("timerMode", {TimerMode::Countdown, TimerMode::ExternalRemaining}),
                choice(QStringLiteral("expiredSemantic"), QT_TR_NOOP("到期状态色"), QStringLiteral("完成(绿)"), // i18n: value
                       {QStringLiteral("完成(绿)"), QStringLiteral("警示(红)")}) // i18n: value
                    .visibleWhen("timerMode", {TimerMode::Stopwatch}, true),
                integer(QStringLiteral("fontSize"), QT_TR_NOOP("数字字号"), 28, 12, 72),
                boolean(QStringLiteral("showControls"), QT_TR_NOOP("显示控制按钮"), true)
                    .visibleWhen("timerMode", {TimerMode::ExternalRemaining}, true),
                boolean(QStringLiteral("showProgress"), QT_TR_NOOP("显示进度条"), true)
                    .visibleWhen("timerMode", {TimerMode::Stopwatch}, true),
                boolean(QStringLiteral("editableInRuntime"), QT_TR_NOOP("运行时可改时长"), true)
                    .visibleWhen("timerMode", {TimerMode::Countdown, TimerMode::CountUp}),
                boolean(QStringLiteral("confirmControl"), QT_TR_NOOP("操作前二次确认"), false)
                    .visibleWhen("timerMode", {TimerMode::ExternalRemaining}, true),
                boolean(QStringLiteral("autoStart"), QT_TR_NOOP("运行时自动开始"), false)
                    .visibleWhen("timerMode", {TimerMode::ExternalRemaining}, true),
                boolean(QStringLiteral("autoRepeat"), QT_TR_NOOP("到期自动循环"), false)
                    .visibleWhen("timerMode", {TimerMode::Countdown, TimerMode::CountUp}),
                choice(QStringLiteral("requiredRole"), QT_TR_NOOP("操作权限"), QString(),
                       {QString(), QStringLiteral("operator"), QStringLiteral("engineer"),
                        QStringLiteral("admin")}),
            };
            props += notification(QT_TR_NOOP("到期通知"), QT_TR_NOOP("计时已到期"), QStringLiteral("成功")); // i18n: value
            WidgetMeta m = meta(QStringLiteral("Timer"), QT_TR_NOOP("定时/倒计时"), WidgetCategory::Display,
                                QStringLiteral("stop_watch"), 248, 132, std::move(props), 128, 56);
            m.displayNameEn = QStringLiteral("Timer / Countdown");
            return m;
        }(),
    };
}

QList<PropDef> chartSeriesProperties(bool timing)
{
    const int limit = timing ? MaxTimingChannels : MaxRealtimeCurves;
    const QStringList modes = timing
        ? QStringList{ParseMode::None, ParseMode::CanField, ParseMode::CanSignal, ParseMode::DataPoint}
        : QStringList{ParseMode::None, ParseMode::DataPoint, ParseMode::KeyValue, ParseMode::JsonPath,
                      ParseMode::HexBytes, ParseMode::Modbus, ParseMode::CanField, ParseMode::CanSignal,
                      ParseMode::S7, ParseMode::OpcUa, ParseMode::Mc, ParseMode::Scpi, ParseMode::Plugin,
                      ParseMode::Ads};
    QList<PropDef> properties{
        integer(QStringLiteral("curveCount"), timing ? QT_TR_NOOP("通道数量") : QT_TR_NOOP("曲线数量"), 1, 1, limit),
        integer(QStringLiteral("currentCurve"), timing ? QT_TR_NOOP("当前编辑通道") : QT_TR_NOOP("当前编辑曲线"), 0, 0, limit - 1),
        str(QStringLiteral("curveName"), timing ? QT_TR_NOOP("通道名称") : QT_TR_NOOP("曲线名称"),
            timing ? QString() : QStringLiteral("曲线1")), // i18n: value
        choice(QStringLiteral("curveParseMode"), timing ? QT_TR_NOOP("信号来源") : QT_TR_NOOP("解析模式"),
               timing ? ParseMode::None : ParseMode::KeyValue, modes).withHelp("data.binding"),
        str(QStringLiteral("curveSourceCardId"), QT_TR_NOOP("来源连接"), QString()).withHelp("data.routing"),
        str(QStringLiteral("curveSourceEndpoint"), QT_TR_NOOP("来源子通道"), QString()),
    };
    if (!timing) {
        const QJsonObject s7Defaults{{QStringLiteral("address"), QStringLiteral("DB1.DBD4")},
                                     {QStringLiteral("dataType"), QStringLiteral("REAL")},
                                     {QStringLiteral("period"), 0}};
        properties.append({QStringLiteral("curveS7"), QT_TR_NOOP("S7 采集"), PropType::Object, s7Defaults,
                           {}, std::nullopt, std::nullopt, false, {}});
        const QJsonObject opcuaDefaults{{QStringLiteral("nodeId"), QStringLiteral("ns=2;s=Demo.Value")},
                                        {QStringLiteral("dataType"), QStringLiteral("Auto")},
                                        {QStringLiteral("samplingMs"), 0}};
        properties.append({QStringLiteral("curveOpcUa"), QT_TR_NOOP("OPC UA 采集"), PropType::Object, opcuaDefaults,
                           {}, std::nullopt, std::nullopt, false, {}});
        const QJsonObject mcDefaults{{QStringLiteral("address"), QStringLiteral("D100")},
                                     {QStringLiteral("dataType"), QStringLiteral("uint16")},
                                     {QStringLiteral("wordOrder"), Mc::WordOrderLowFirst},
                                     {QStringLiteral("periodMs"), 0}};
        properties.append({QStringLiteral("curveMc"), QT_TR_NOOP("三菱 MC 采集"), PropType::Object, mcDefaults,
                           {}, std::nullopt, std::nullopt, false, {}});
        const QJsonObject scpiDefaults{{QStringLiteral("command"), QStringLiteral(":MEAS:VOLT:DC?")},
                                       {QStringLiteral("dataType"), QStringLiteral("float64")},
                                       {QStringLiteral("periodMs"), 0}};
        properties.append({QStringLiteral("curveScpi"), QT_TR_NOOP("SCPI 采集"), PropType::Object, scpiDefaults,
                           {}, std::nullopt, std::nullopt, false, {}});
        const QJsonObject pluginDefaults{{QStringLiteral("address"), QStringLiteral("ch1")},
                                         {QStringLiteral("dataType"), QStringLiteral("float64")},
                                         {QStringLiteral("periodMs"), 0}};
        properties.append({QStringLiteral("curvePlugin"), QT_TR_NOOP("协议插件采集"), PropType::Object, pluginDefaults,
                           {}, std::nullopt, std::nullopt, false, {}});
        const QJsonObject adsDefaults{{QStringLiteral("address"), QStringLiteral("MAIN.fValue")},
                                      {QStringLiteral("dataType"), QStringLiteral("float32")},
                                      {QStringLiteral("periodMs"), 0}};
        properties.append({QStringLiteral("curveAds"), QT_TR_NOOP("倍福 ADS 采集"), PropType::Object, adsDefaults,
                           {}, std::nullopt, std::nullopt, false, {}});
    }
    properties.append(str(QStringLiteral("curveKey"), timing ? QT_TR_NOOP("绑定字段") : QT_TR_NOOP("匹配键"), QString()));
    if (!timing) {
        properties += QList<PropDef>{
            str(QStringLiteral("curveJsonPath"), QT_TR_NOOP("JSON路径"), QString()),
            integer(QStringLiteral("curveByteOffset"), QT_TR_NOOP("字节偏移"), 0, 0, 9999),
            choice(QStringLiteral("curveDataType"), QT_TR_NOOP("数据类型(HEX)"), QStringLiteral("float32"),
                   kNumericTypes()),
            choice(QStringLiteral("curveByteOrder"), QT_TR_NOOP("字节序(HEX)"),
                   QStringLiteral("大端(BE)"), // i18n: value
                   kByteOrders()),
            str(QStringLiteral("curveFrameHeader"), QT_TR_NOOP("帧头(HEX)"), QString()),
            str(QStringLiteral("curveFrameTail"), QT_TR_NOOP("帧尾(HEX)"), QString()),
            choice(QStringLiteral("curveMbArea"), QT_TR_NOOP("寄存器区"), ModbusArea::HoldingRegisters,
                   ModbusArea::options()),
            integer(QStringLiteral("curveRegIndex"), QT_TR_NOOP("寄存器地址"), 0, 0, 65535).withHelp("modbus.addressing"),
            integer(QStringLiteral("curveMbBit"), QT_TR_NOOP("位号"), CommandEncoder::WholeRegister, -1, 15),
            choice(QStringLiteral("curveMbDataType"), QT_TR_NOOP("数据类型(MB)"), QStringLiteral("uint16"),
                   CommandEncoder::dataTypes()),
            choice(QStringLiteral("curveMbRegOrder"), QT_TR_NOOP("寄存器序(MB)"),
                   CommandEncoder::registerOrders().first(), CommandEncoder::registerOrders()),
            integer(QStringLiteral("curveMbFcFilter"), QT_TR_NOOP("功能码过滤"), -1, -1, 255),
            integer(QStringLiteral("curveMbSlaveFilter"), QT_TR_NOOP("从站过滤"), -1, -1, 255),
            integer(QStringLiteral("curveMbPeriod"), QT_TR_NOOP("采集周期(ms)"), 0, 0, 60000),
            str(QStringLiteral("curveMbPollEnableParameter"), QT_TR_NOOP("自动读取开关参数"), QString()),
            str(QStringLiteral("curveMbPollPeriodParameter"), QT_TR_NOOP("采集周期参数"), QString()),
        };
    }
    properties += QList<PropDef>{
        // CAN信号, as a control's binding. The panel edits factor and offset as text, so none is rounded and empty
        // keeps the default.
        str(QStringLiteral("curveCanId"), QT_TR_NOOP("CAN ID"), QString()),
        str(QStringLiteral("curveCanPrefix"), QT_TR_NOOP("匹配前缀(HEX)"), QString()),
        integer(QStringLiteral("curveCanStartBit"), QT_TR_NOOP("起始位"), 0, 0, J1939::MaxSignalBit),
        integer(QStringLiteral("curveCanBitLength"), QT_TR_NOOP("长度"), 8, 1, CanSignalDef::MaxAsciiBits),
        choice(QStringLiteral("curveCanByteOrder"), QT_TR_NOOP("字节序(CAN)"), CanByteOrder::Intel,
               CanByteOrder::options()),
        boolean(QStringLiteral("curveCanSigned"), QT_TR_NOOP("有符号"), false),
        str(QStringLiteral("curveCanValueType"), QT_TR_NOOP("数据类型"), QString()),
        unranged(QStringLiteral("curveCanFactor"), QT_TR_NOOP("因子"), 1),
        unranged(QStringLiteral("curveCanOffset"), QT_TR_NOOP("偏移"), 0),
        str(QStringLiteral("curveExpression"), QT_TR_NOOP("转换表达式"), QString()).withHelp("data.expression"),
    };
    if (!timing) {
        properties.append(choice(QStringLiteral("curveYAxis"), QT_TR_NOOP("所属纵轴"), QStringLiteral("左轴"), // i18n: value
                                 {QStringLiteral("左轴"), QStringLiteral("右轴")})); // i18n: value
    }
    return properties;
}

QList<WidgetMeta> chartWidgets()
{
    return {
        meta(QStringLiteral("RealtimeChart"), QT_TR_NOOP("实时曲线"), WidgetCategory::Chart, QStringLiteral("market"),
             400, 280,
             QList<PropDef>{str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("实时曲线")),
                            integer(QStringLiteral("displayPoints"), QT_TR_NOOP("显示点数"), 200, 10, 10000),
                            choice(QStringLiteral("xAxisMode"), QT_TR_NOOP("时间轴模式"), QStringLiteral("采样序号"), // i18n: value
                                   {QStringLiteral("采样序号"), QStringLiteral("相对时间"), QStringLiteral("真实时间")}), // i18n: value
                            choice(QStringLiteral("plotMode"), QT_TR_NOOP("绘图模式"), QStringLiteral("时序曲线"), // i18n: value
                                   {QStringLiteral("时序曲线"), QStringLiteral("X-Y 轨迹")}), // i18n: value
                            choice(QStringLiteral("yAxisLayout"), QT_TR_NOOP("纵轴布局"), QStringLiteral("单轴"), // i18n: value
                                   {QStringLiteral("单轴"), QStringLiteral("左右双轴"), QStringLiteral("独立分栏")}) // i18n: value
                                .visibleWhen("plotMode", {QStringLiteral("时序曲线")}), // i18n: value
                            boolean(QStringLiteral("xyEnvelopeEnabled"), QT_TR_NOOP("启用合格包络框"), false)
                                .visibleWhen("plotMode", {QStringLiteral("X-Y 轨迹")}), // i18n: value
                            unranged(QStringLiteral("xyEnvelopeXMin"), QT_TR_NOOP("包络 X 下限"), 0.0)
                                .visibleWhen("xyEnvelopeEnabled", {true}),
                            unranged(QStringLiteral("xyEnvelopeXMax"), QT_TR_NOOP("包络 X 上限"), 100.0)
                                .visibleWhen("xyEnvelopeEnabled", {true}),
                            unranged(QStringLiteral("xyEnvelopeYMin"), QT_TR_NOOP("包络 Y 下限"), 0.0)
                                .visibleWhen("xyEnvelopeEnabled", {true}),
                            unranged(QStringLiteral("xyEnvelopeYMax"), QT_TR_NOOP("包络 Y 上限"), 100.0)
                                .visibleWhen("xyEnvelopeEnabled", {true})} +
                 chartSeriesProperties(false),
             200, 150),
        meta(QStringLiteral("GaugeMeter"), QT_TR_NOOP("仪表盘"), WidgetCategory::Chart, QStringLiteral("speed_high"),
             180, 180,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("仪表")),
              str(QStringLiteral("unit"), QT_TR_NOOP("单位"), QString()),
              real(QStringLiteral("value"), QT_TR_NOOP("当前值"), 0.0, -99999, 99999, true),
              real(QStringLiteral("minimum"), QT_TR_NOOP("最小值"), 0.0, -99999, 99999),
              real(QStringLiteral("maximum"), QT_TR_NOOP("最大值"), 100.0, -99999, 99999), colorRanges()},
             80, 80),
        // The Python designer files the data table under charts as well.
        meta(QStringLiteral("DataTable"), QT_TR_NOOP("数据表格"), WidgetCategory::Chart, QStringLiteral("table"), 350,
             250,
             {rows(QStringLiteral("recordColumns"), QT_TR_NOOP("记录列"), {},
                   {{QStringLiteral("field"), QT_TR_NOOP("来源字段")},
                    {QStringLiteral("label"), QT_TR_NOOP("列标题")}})
                  .visibleWhen("recordMode", {QStringLiteral("逐行记录")}), // i18n: value
              choice(QStringLiteral("recordMode"), QT_TR_NOOP("记录方式"), QStringLiteral("最新一帧"), // i18n: value
                     {QStringLiteral("最新一帧"), QStringLiteral("逐行记录")}).withHelp("data.recording"), // i18n: value
              choice(QStringLiteral("recordSource"), QT_TR_NOOP("记录来源"), QStringLiteral("messages"),
                     {QStringLiteral("messages"), QStringLiteral("points")}),
              integer(QStringLiteral("recordIntervalMs"), QT_TR_NOOP("记录间隔(ms)"), 0, 0, 86400000),
              str(QStringLiteral("recordTriggerPoint"), QT_TR_NOOP("触发点"), QString()),
              integer(QStringLiteral("maxRows"), QT_TR_NOOP("最大行数"), 500, 10, 50000)
                  .visibleWhen("recordMode", {QStringLiteral("逐行记录")})}, // i18n: value
             200, 100),
    };
}

QList<WidgetMeta> commWidgets()
{
    return {
        meta(QStringLiteral("AdsConfigCard"), QT_TR_NOOP("倍福 ADS 连接卡片"), WidgetCategory::Comm,
             QStringLiteral("globe"), 440, 260,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("倍福 ADS")),
              str(QStringLiteral("host"), QT_TR_NOOP("地址"), QStringLiteral("127.0.0.1")),
              integer(QStringLiteral("port"), QT_TR_NOOP("TCP 端口"), Ads::DefaultTcpPort, 1, 65535),
              str(QStringLiteral("targetNetId"), QT_TR_NOOP("目标 AmsNetId"), QStringLiteral("auto")),
              integer(QStringLiteral("amsPort"), QT_TR_NOOP("目标 AMS 端口"), Ads::DefaultAmsPort, 1, 65535),
              str(QStringLiteral("sourceNetId"), QT_TR_NOOP("本机 AmsNetId"), QStringLiteral("auto")),
              integer(QStringLiteral("periodMs"), QT_TR_NOOP("默认轮询(ms)"), 250, 10, 60000),
              integer(QStringLiteral("timeoutMs"), QT_TR_NOOP("响应超时(ms)"), 1500, 50, 60000),
              boolean(QStringLiteral("autoConnect"), QT_TR_NOOP("自动连接"), false),
              boolean(QStringLiteral("autoReconnect"), QT_TR_NOOP("自动重连"), true),
              integer(QStringLiteral("reconnectIntervalMs"), QT_TR_NOOP("重连间隔(ms)"), 2000, 200, 60000)
                  .visibleWhen("autoReconnect", {true})},
             380, 50),
        meta(QStringLiteral("McConfigCard"), QT_TR_NOOP("三菱 MC 连接卡片"), WidgetCategory::Comm,
             QStringLiteral("globe"), 440, 250,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("三菱 MC")),
              str(QStringLiteral("host"), QT_TR_NOOP("地址"), QStringLiteral("127.0.0.1")),
              integer(QStringLiteral("port"), QT_TR_NOOP("端口"), 5000, 1, 65535),
              choice(QStringLiteral("frameType"), QT_TR_NOOP("帧格式"), Mc::Frame3EBinary, Mc::frameTypes()),
              choice(QStringLiteral("plcSeries"), QT_TR_NOOP("PLC 系列"), QStringLiteral("iQ-R / Q / L"),
                     Mc::plcSeriesList()),
              integer(QStringLiteral("networkNo"), QT_TR_NOOP("网络号"), 0, 0, 239),
              integer(QStringLiteral("pcNo"), QT_TR_NOOP("PC 号"), 255, 0, 255),
              integer(QStringLiteral("ioNo"), QT_TR_NOOP("目标模块 I/O 号"), 0x03FF, 0, 65535),
              integer(QStringLiteral("stationNo"), QT_TR_NOOP("站号"), 0, 0, 31),
              integer(QStringLiteral("periodMs"), QT_TR_NOOP("默认轮询(ms)"), 250, 10, 60000),
              integer(QStringLiteral("timeoutMs"), QT_TR_NOOP("响应超时(ms)"), 1000, 50, 60000),
              boolean(QStringLiteral("autoConnect"), QT_TR_NOOP("自动连接"), false),
              boolean(QStringLiteral("autoReconnect"), QT_TR_NOOP("自动重连"), true),
              integer(QStringLiteral("reconnectIntervalMs"), QT_TR_NOOP("重连间隔(ms)"), 2000, 200, 60000)
                  .visibleWhen("autoReconnect", {true})},
             380, 50),
        meta(QStringLiteral("ScpiConfigCard"), QT_TR_NOOP("SCPI 仪器连接卡片"), WidgetCategory::Comm,
             QStringLiteral("globe"), 440, 260,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QStringLiteral("SCPI")),
              choice(QStringLiteral("transport"), QT_TR_NOOP("传输方式"), Scpi::TransportTcpRaw, Scpi::transports()),
              str(QStringLiteral("host"), QT_TR_NOOP("地址"), QStringLiteral("127.0.0.1"))
                  .visibleWhen("transport", {Scpi::TransportTcpRaw}),
              integer(QStringLiteral("port"), QT_TR_NOOP("端口"), 5025, 1, 65535)
                  .visibleWhen("transport", {Scpi::TransportTcpRaw}),
              str(QStringLiteral("portName"), QT_TR_NOOP("串口名"), QString())
                  .visibleWhen("transport", {Scpi::TransportSerial}),
              integer(QStringLiteral("baudRate"), QT_TR_NOOP("波特率"), 115200, 300, 4000000)
                  .visibleWhen("transport", {Scpi::TransportSerial}),
              integer(QStringLiteral("dataBits"), QT_TR_NOOP("数据位"), 8, 5, 8)
                  .visibleWhen("transport", {Scpi::TransportSerial}),
              choice(QStringLiteral("parity"), QT_TR_NOOP("校验位"), QStringLiteral("None"),
                     {QStringLiteral("None"), QStringLiteral("Even"), QStringLiteral("Odd"), QStringLiteral("Mark"),
                      QStringLiteral("Space")})
                  .visibleWhen("transport", {Scpi::TransportSerial}),
              choice(QStringLiteral("stopBits"), QT_TR_NOOP("停止位"), QStringLiteral("1"),
                     {QStringLiteral("1"), QStringLiteral("1.5"), QStringLiteral("2")})
                  .visibleWhen("transport", {Scpi::TransportSerial}),
              choice(QStringLiteral("flowControl"), QT_TR_NOOP("流控制"), QStringLiteral("无"), // i18n: value
                     {QStringLiteral("无"), QStringLiteral("RTS/CTS"), QStringLiteral("XON/XOFF"), // i18n: value
                      QStringLiteral("DTR/DSR")})
                  .visibleWhen("transport", {Scpi::TransportSerial}),
              choice(QStringLiteral("terminator"), QT_TR_NOOP("终止符"), Scpi::TerminatorLf, Scpi::terminators()),
              boolean(QStringLiteral("queryIdnOnConnect"), QT_TR_NOOP("连接时查询 *IDN?"), true),
              boolean(QStringLiteral("checkSystErr"), QT_TR_NOOP("轮询后检查 SYST:ERR?"), false),
              integer(QStringLiteral("periodMs"), QT_TR_NOOP("默认轮询(ms)"), 500, 10, 60000),
              integer(QStringLiteral("timeoutMs"), QT_TR_NOOP("响应超时(ms)"), 1500, 50, 60000),
              boolean(QStringLiteral("autoConnect"), QT_TR_NOOP("自动连接"), false),
              boolean(QStringLiteral("autoReconnect"), QT_TR_NOOP("自动重连"), true),
              integer(QStringLiteral("reconnectIntervalMs"), QT_TR_NOOP("重连间隔(ms)"), 2000, 200, 60000)
                  .visibleWhen("autoReconnect", {true})},
             380, 50),
        meta(QStringLiteral("PluginConfigCard"), QT_TR_NOOP("协议插件连接卡片"), WidgetCategory::Comm,
             QStringLiteral("globe"), 440, 250,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("协议插件")),
              str(QStringLiteral("pluginId"), QT_TR_NOOP("插件 ID"), QString()),
              str(QStringLiteral("endpoint"), QT_TR_NOOP("设备端点"), QString()),
              str(QStringLiteral("optionsJson"), QT_TR_NOOP("附加参数(JSON)"), QStringLiteral("{}")),
              integer(QStringLiteral("periodMs"), QT_TR_NOOP("默认轮询(ms)"), 250, 10, 60000),
              integer(QStringLiteral("timeoutMs"), QT_TR_NOOP("响应超时(ms)"), 2000, 100, 60000),
              boolean(QStringLiteral("autoConnect"), QT_TR_NOOP("自动连接"), false),
              boolean(QStringLiteral("autoReconnect"), QT_TR_NOOP("自动重连"), true),
              integer(QStringLiteral("reconnectIntervalMs"), QT_TR_NOOP("重连间隔(ms)"), 2000, 200, 60000)
                  .visibleWhen("autoReconnect", {true})},
             380, 50),
        meta(QStringLiteral("OpcUaConfigCard"), QT_TR_NOOP("OPC UA 连接卡片"), WidgetCategory::Comm,
             QStringLiteral("globe"), 440, 250,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QStringLiteral("OPC UA")),
              str(QStringLiteral("endpointUrl"), QT_TR_NOOP("端点地址"), QStringLiteral("opc.tcp://127.0.0.1:4840")),
              choice(QStringLiteral("securityPolicy"), QT_TR_NOOP("安全策略"), QStringLiteral("None"),
                     OpcUa::securityPolicies()),
              choice(QStringLiteral("securityMode"), QT_TR_NOOP("安全模式"), QStringLiteral("None"),
                     OpcUa::securityModes()),
              choice(QStringLiteral("authMode"), QT_TR_NOOP("认证方式"), QStringLiteral("Anonymous"),
                     OpcUa::authModes()),
              str(QStringLiteral("username"), QT_TR_NOOP("用户名"), QString())
                  .visibleWhen("authMode", {QStringLiteral("Username")}),
              boolean(QStringLiteral("trustAnyServerCertificate"), QT_TR_NOOP("信任服务端证书"), false),
              integer(QStringLiteral("publishingIntervalMs"), QT_TR_NOOP("订阅发布周期(ms)"), 250, 20, 60000),
              integer(QStringLiteral("samplingIntervalMs"), QT_TR_NOOP("默认采样周期(ms)"), 250, 0, 60000),
              integer(QStringLiteral("timeoutMs"), QT_TR_NOOP("响应超时(ms)"), 3000, 100, 60000),
              boolean(QStringLiteral("autoConnect"), QT_TR_NOOP("自动连接"), false),
              boolean(QStringLiteral("autoReconnect"), QT_TR_NOOP("自动重连"), true),
              integer(QStringLiteral("reconnectIntervalMs"), QT_TR_NOOP("重连间隔(ms)"), 2000, 200, 60000)
                  .visibleWhen("autoReconnect", {true})},
             380, 50),
        meta(QStringLiteral("S7ConfigCard"), QT_TR_NOOP("S7 连接卡片"), WidgetCategory::Comm, QStringLiteral("globe"),
             420, 240,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QStringLiteral("S7 PLC")),
              str(QStringLiteral("host"), QT_TR_NOOP("地址"), QStringLiteral("127.0.0.1")),
              integer(QStringLiteral("port"), QT_TR_NOOP("端口"), 102, 1, 65535),
              integer(QStringLiteral("rack"), QT_TR_NOOP("机架"), 0, 0, 7),
              integer(QStringLiteral("slot"), QT_TR_NOOP("插槽"), 1, 0, 31),
              integer(QStringLiteral("connectionType"), QT_TR_NOOP("连接类型（1 PG / 2 OP / 3 Basic）"), 1, 1, 3)
                  .withHelp("s7.addressing"),
              integer(QStringLiteral("period"), QT_TR_NOOP("默认轮询(ms)"), 500, 1, 60000),
              integer(QStringLiteral("timeout"), QT_TR_NOOP("响应超时(ms)"), 1000, 1, 60000),
              boolean(QStringLiteral("autoConnect"), QT_TR_NOOP("自动连接"), false),
              boolean(QStringLiteral("autoReconnect"), QT_TR_NOOP("自动重连"), true),
              integer(QStringLiteral("reconnectInterval"), QT_TR_NOOP("重连间隔(ms)"), 1000, 1, 60000)
                  .visibleWhen("autoReconnect", {true})},
             380, 50),
        meta(
            QStringLiteral("SerialConfigCard"), QT_TR_NOOP("串口配置卡片"), WidgetCategory::Comm,
            QStringLiteral("serial_port"), 360, 320,
            QList<PropDef>{
                str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("串口配置")),
                str(QStringLiteral("defaultPortName"), QT_TR_NOOP("默认串口"), QString()),
                choice(QStringLiteral("displayMode"), QT_TR_NOOP("显示模式"), QStringLiteral("完整"), // i18n: value
                       {QStringLiteral("完整"), QStringLiteral("简洁"), QStringLiteral("单行")})} +   // i18n: value
                linkParsing(true) +
                QList<PropDef>{
                    described(str(QStringLiteral("defaultBaud"), QT_TR_NOOP("默认波特率"), QStringLiteral("115200")),
                              QStringLiteral("可选择常用波特率或输入以 bps 为单位的正整数，如 `\"250000\"`")), // i18n: ignore
                    choice(QStringLiteral("defaultDatabits"), QT_TR_NOOP("默认数据位"), QStringLiteral("8"),
                           {QStringLiteral("5"), QStringLiteral("6"), QStringLiteral("7"), QStringLiteral("8")}),
                    choice(QStringLiteral("defaultParity"), QT_TR_NOOP("默认校验位"), QStringLiteral("None"),
                           {QStringLiteral("None"), QStringLiteral("Even"), QStringLiteral("Odd"),
                            QStringLiteral("Mark"), QStringLiteral("Space")}),
                    choice(QStringLiteral("defaultStopbits"), QT_TR_NOOP("默认停止位"), QStringLiteral("1"),
                           {QStringLiteral("1"), QStringLiteral("1.5"), QStringLiteral("2")}),
                    choice(QStringLiteral("defaultFlow"), QT_TR_NOOP("默认流控制"), QStringLiteral("无"), // i18n: value
                           {QStringLiteral("无"), QStringLiteral("RTS/CTS"), QStringLiteral("XON/XOFF"),  // i18n: value
                            QStringLiteral("DTR/DSR")})},
            200, 50),
        meta(QStringLiteral("TcpConfigCard"), QT_TR_NOOP("TCP 配置卡片"), WidgetCategory::Comm, QStringLiteral("globe"),
             360, 250,
             QList<PropDef>{
                 str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("TCP 配置")),
                 choice(QStringLiteral("displayMode"), QT_TR_NOOP("显示模式"), QStringLiteral("完整"),   // i18n: value
                        {QStringLiteral("完整"), QStringLiteral("简洁")}),                               // i18n: value
                 choice(QStringLiteral("defaultMode"), QT_TR_NOOP("默认模式"), QStringLiteral("客户端"), // i18n: value
                        {QStringLiteral("客户端"), QStringLiteral("服务端")}),                           // i18n: value
                 str(QStringLiteral("defaultHost"), QT_TR_NOOP("默认地址"), QStringLiteral("127.0.0.1")),
                 integer(QStringLiteral("defaultPort"), QT_TR_NOOP("默认端口"), 8080, 1, 65535),
                 rows(QStringLiteral("tcpTargets"), QT_TR_NOOP("目标设备"), {},
                      {{QStringLiteral("name"), QT_TR_NOOP("设备名称")},
                       {QStringLiteral("host"), QT_TR_NOOP("地址")},
                       {QStringLiteral("port"), QT_TR_NOOP("端口")},
                       {QStringLiteral("modbusMapFile"), QT_TR_NOOP("Modbus 点表")}})
                     .withHelp("tcp.targets")
                     .visibleWhen("defaultMode", {QStringLiteral("服务端")}, true)} + // i18n: value
                 linkParsing(true),
             240, 50),
        meta(QStringLiteral("UdpConfigCard"), QT_TR_NOOP("UDP 配置卡片"), WidgetCategory::Comm, QStringLiteral("wifi"),
             360, 220,
             QList<PropDef>{
                 str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("UDP 配置")),
                 choice(QStringLiteral("displayMode"), QT_TR_NOOP("显示模式"), QStringLiteral("完整"), // i18n: value
                        {QStringLiteral("完整"), QStringLiteral("简洁")}),                             // i18n: value
                 described(integer(QStringLiteral("defaultLocalPort"), QT_TR_NOOP("默认本地端口"), 0, 0, 65535),
                           QStringLiteral("0 表示由系统选一个空闲端口")), // i18n: ignore
                 described(str(QStringLiteral("defaultHost"), QT_TR_NOOP("默认远程地址"), QStringLiteral("127.0.0.1")),
                           QStringLiteral("留空则回复最后发送方")), // i18n: ignore
                 integer(QStringLiteral("defaultPort"), QT_TR_NOOP("默认远程端口"), 8080, 1, 65535)} +
                 linkParsing(true),
             240, 50),
        meta(QStringLiteral("MqttConfigCard"), QT_TR_NOOP("MQTT 配置卡片"), WidgetCategory::Comm,
             QStringLiteral("cloud"), 380, 390,
             QList<PropDef>{
                 str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("MQTT 配置")),
                 choice(QStringLiteral("displayMode"), QT_TR_NOOP("显示模式"), QStringLiteral("完整"), // i18n: value
                        {QStringLiteral("完整"), QStringLiteral("简洁")}),                             // i18n: value
                 str(QStringLiteral("defaultHost"), QT_TR_NOOP("默认服务器"), QStringLiteral("127.0.0.1")),
                 integer(QStringLiteral("defaultPort"), QT_TR_NOOP("默认端口"), 1883, 1, 65535),
                 str(QStringLiteral("defaultClientId"), QT_TR_NOOP("默认客户端ID"), QString()),
                 str(QStringLiteral("defaultUsername"), QT_TR_NOOP("默认用户名"), QString()),
                 str(QStringLiteral("defaultPassword"), QT_TR_NOOP("默认密码"), QString()),
                 str(QStringLiteral("defaultSubscribe"), QT_TR_NOOP("默认订阅主题"), QStringLiteral("device/data")),
                 str(QStringLiteral("defaultPublish"), QT_TR_NOOP("默认发布主题"), QStringLiteral("device/cmd")),
                 choice(QStringLiteral("defaultQos"), QT_TR_NOOP("默认 QoS"), QStringLiteral("0"),
                        {QStringLiteral("0"), QStringLiteral("1"), QStringLiteral("2")}),
                 boolean(QStringLiteral("defaultTls"), QT_TR_NOOP("默认启用 TLS"), false)} +
                 linkParsing(false),
             260, 50),
        // One or more channels of an adapter, decoding with DBC files and inline signals.
        meta(
            QStringLiteral("CanConfigCard"), QT_TR_NOOP("CAN 配置卡片"), WidgetCategory::Comm, QStringLiteral("car"),
            380, 270,
            QList<PropDef>{
                str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("CAN 连接")),
                choice(QStringLiteral("displayMode"), QT_TR_NOOP("显示模式"), QStringLiteral("完整"), // i18n: value
                       {QStringLiteral("完整"), QStringLiteral("简洁")}),                             // i18n: value
                described(choice(QStringLiteral("defaultAdapter"), QT_TR_NOOP("默认适配器"), QStringLiteral("PCAN"),
                                 {QStringLiteral("PCAN"), QStringLiteral("ZLG"), QStringLiteral("SocketCAN"),
                                  QStringLiteral("slcan"), QStringLiteral("虚拟 CAN")}), // i18n: value
                          QStringLiteral(
                              "PCAN：Windows、macOS；ZLG：Windows；SocketCAN：Linux；slcan：所有系统")), // i18n: ignore
                choice(QStringLiteral("zlgModel"), QT_TR_NOOP("ZLG 型号"), QStringLiteral("USBCANFD-200U"),
                       {QStringLiteral("USBCAN-I"), QStringLiteral("USBCAN-I+"), QStringLiteral("USBCAN-I-mini"),
                        QStringLiteral("USBCAN-II"), QStringLiteral("USBCAN-II+"), QStringLiteral("USBCAN-E-U"),
                        QStringLiteral("USBCAN-E-mini"), QStringLiteral("USBCAN-2E-U"), QStringLiteral("USBCAN-4E-U"),
                        QStringLiteral("USBCAN-8E-U"), QStringLiteral("USBCANFD-100U-mini"),
                        QStringLiteral("USBCANFD-100U"), QStringLiteral("USBCANFD-200U"),
                        QStringLiteral("USBCANFD-400U"), QStringLiteral("USBCANFD-800U")}),
                rows(QStringLiteral("canChannels"), QT_TR_NOOP("多通道配置"), {},
                     {{QStringLiteral("id"), QT_TR_NOOP("子通道")},
                      {QStringLiteral("name"), QT_TR_NOOP("名称")},
                      {QStringLiteral("channel"), QT_TR_NOOP("物理通道")},
                      {QStringLiteral("zlgChannel"), QT_TR_NOOP("ZLG 通道")},
                      {QStringLiteral("bitrate"), QT_TR_NOOP("波特率")},
                      {QStringLiteral("canFd"), QT_TR_NOOP("CAN FD")},
                      {QStringLiteral("dataBitrate"), QT_TR_NOOP("数据域波特率")},
                      {QStringLiteral("dbcFile"), QT_TR_NOOP("DBC 文件")},
                      {QStringLiteral("canTransport"), QT_TR_NOOP("多帧协议")},
                      {QStringLiteral("canLocalAddress"), QT_TR_NOOP("本地节点地址")},
                      {QStringLiteral("canIsoTpRole"), QT_TR_NOOP("ISO-TP 角色")}})
                    .withHelp("can.multichannel"),
                described(integer(QStringLiteral("defaultDeviceIndex"), QT_TR_NOOP("ZLG 设备索引"), 0, 0, 15),
                          QStringLiteral("同型号插了多个时的序号，从 0 开始")), // i18n: ignore
                described(integer(QStringLiteral("defaultChannel"), QT_TR_NOOP("ZLG 通道"), 0, 0, 7),
                          QStringLiteral("设备上的第几路 CAN，从 0 开始")), // i18n: ignore
                choice(QStringLiteral("defaultBitrate"), QT_TR_NOOP("默认波特率"), QStringLiteral("500k"),
                       CanAdapter::nominalBitratePresets()),
                choice(
                    QStringLiteral("defaultSamplePoint"), QT_TR_NOOP("默认采样点"), QStringLiteral("87.5%"),
                    {QStringLiteral("87.5%"), QStringLiteral("81.25%"), QStringLiteral("80%"), QStringLiteral("75%")})
                    .withHelp("can.timing"),
                choice(
                    QStringLiteral("zlgSamplePoint"), QT_TR_NOOP("ZLG 采样点"), QStringLiteral("设备标准"), // i18n: value
                    {QStringLiteral("设备标准"), QStringLiteral("87.5%"), QStringLiteral("81.25%"), // i18n: value
                     QStringLiteral("80%"), QStringLiteral("75%")})
                    .withHelp("can.timing"),
                boolean(QStringLiteral("canFd"), QT_TR_NOOP("CAN FD"), false),
                described(choice(QStringLiteral("canTransport"), QT_TR_NOOP("多帧协议"), CanTransportMode::Off,
                                 CanTransportMode::options()).withHelp("can.multiframe"),
                          QT_TR_NOOP("重组和发送 J1939、GB/T 27930 或 ISO-TP 报文")),
                text(QStringLiteral("canIsoTpPairs"), QT_TR_NOOP("ISO-TP 通道配对"), IsoTp::DefaultPairs)
                    .withHelp("can.multiframe"),
                choice(QStringLiteral("canIsoTpRole"), QT_TR_NOOP("ISO-TP 角色"), IsoTpRole::Tester, IsoTpRole::options())
                    .withHelp("can.multiframe"),
                choice(QStringLiteral("canIsoTpPadding"), QT_TR_NOOP("ISO-TP 填充字节"), IsoTpPadding::PadCC,
                       IsoTpPadding::options()).withHelp("can.multiframe"),
                described(str(QStringLiteral("canLocalAddress"), QT_TR_NOOP("本地节点地址"), QString())
                              .withHelp("can.multiframe"),
                          QT_TR_NOOP("十六进制节点地址。J1939 和 GB/T 27930 留空时旁路监听，ISO-TP 诊断仪的 18DA 地址默认为 F1")),
                described(integer(QStringLiteral("canTpIntervalMs"), QT_TR_NOOP("多帧包间隔(ms)"), 50, 0, 200)
                              .withHelp("can.multiframe"),
                          QT_TR_NOOP("J1939 的 TP.DT 间隔默认 50 ms，GB/T 27930 默认 10 ms。ISO-TP 的 FC STmin 默认 0 ms，上限 127 ms")),
                choice(QStringLiteral("defaultDataBitrate"), QT_TR_NOOP("数据域波特率"), QStringLiteral("2M"),
                       CanAdapter::dataBitratePresets()),
                choice(QStringLiteral("defaultDataSamplePoint"), QT_TR_NOOP("数据域采样点"), QStringLiteral("75%"),
                       {QStringLiteral("75%"), QStringLiteral("80%")})
                    .withHelp("can.timing"),
                described(boolean(QStringLiteral("canBrs"), QT_TR_NOOP("加速 (BRS)"), true),
                          QStringLiteral("CAN FD 报文的数据段用数据域波特率发送")), // i18n: ignore
                described(
                    str(QStringLiteral("customTiming"), QT_TR_NOOP("自定义位时序"), QString()).withHelp("can.timing"),
                    QStringLiteral("PCAN：`BRP,TSEG1,TSEG2,SJW`，FD 加 `;BRP,TSEG1,TSEG2,SJW`。"    // i18n: ignore
                                   "时钟为经典 CAN 8 MHz、FD 80 MHz")),                             // i18n: ignore
                described(str(QStringLiteral("zlgCustomTiming"), QT_TR_NOOP("ZLG 自定义位时序"), QString())
                              .withHelp("can.timing"),
                          QStringLiteral("USBCAN-I/II 填 `00,1C` 或 `1,13,2,1`。留空使用设备标准或所选采样点。" // i18n: ignore
                                         "其他型号粘贴对应的 ZCANPRO 完整结果。4E-U 填十进制 bps")),             // i18n: ignore
                boolean(QStringLiteral("listenOnly"), QT_TR_NOOP("只听模式"), false),
                boolean(QStringLiteral("autoRecover"), QT_TR_NOOP("总线关闭自动恢复"), false).withHelp("can.recovery"),
                described(boolean(QStringLiteral("termination"), QT_TR_NOOP("终端电阻"), false),
                          QStringLiteral("ZLG USBCANFD 系列可由软件开关，其他适配器忽略")), // i18n: ignore
                described(str(QStringLiteral("dbcFile"), QT_TR_NOOP("DBC 文件"), QString())
                              .withHelp("can.signal-definitions"),
                          QStringLiteral("相对 .uidp 所在文件夹的路径；导出时复制进应用")), // i18n: ignore
                described(
                    text(QStringLiteral("canSignals"), QT_TR_NOOP("CAN 信号"), QString())
                        .withHelp("can.signal-definitions"),
                    QStringLiteral(
                        "DBC 之外的信号，每行一个：`ID 名字 : 起始位|长度@1+ (因子,偏移) [最小|最大] "   // i18n: ignore
                        "\"单位\"`，ID 是十六进制，`@1` Intel、`@0` Motorola，`+` 无符号、`-` 有符号")), // i18n: ignore
                described(
                    str(QStringLiteral("canFilter"), QT_TR_NOOP("接收过滤"), QString()).withHelp("can.receive-filter"),
                    QStringLiteral("留空收全部；否则只收这些 ID，如 `100-1FF, 18FF50E5`")), // i18n: ignore
                described(
                    text(QStringLiteral("canTxInitialState"), QT_TR_NOOP("发送初值映射"), QString())
                        .withHelp("can.initial-state"),
                    QStringLiteral(
                        "每行 `目标报文=反馈报文` 按同名信号匹配，或 `控制报文.信号=状态报文.信号`。" // i18n: ignore
                        "未收到新鲜完整反馈则拒发；留空使用原有 DBC 初值。重连清空缓存")),            // i18n: ignore
                described(
                    integer(QStringLiteral("canTxInitialMaxAge"), QT_TR_NOOP("初值反馈最大间隔(ms)"), 2000, 1, 60000)
                        .withHelp("can.initial-state"),
                    QStringLiteral(
                        "只在目标报文首次发送前检查反馈新鲜度；后续保留本连接已发送的控制状态")) // i18n: ignore
            } + autoConnectProperties(),
            240, 50),
        meta(QStringLiteral("DataSendCard"), QT_TR_NOOP("数据发送卡片"), WidgetCategory::Comm, QStringLiteral("send"),
             350, 140,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("数据发送")),
              str(QStringLiteral("placeholder"), QT_TR_NOOP("提示文字"), QT_TR_NOOP("输入要发送的数据..."))
                  .visibleWhen("commandMode", {QStringLiteral("CAN")}, true),
              choice(QStringLiteral("commandMode"), QT_TR_NOOP("数据格式"), QStringLiteral("文本"), // i18n: value
                     ManualCommand::modes()),
              choice(QStringLiteral("commandNewline"), QT_TR_NOOP("换行符"), QStringLiteral("\\r\\n"),
                     ManualCommand::newlines())},
             240, 100),
        meta(QStringLiteral("DataRecvCard"), QT_TR_NOOP("数据接收卡片"), WidgetCategory::Comm,
             QStringLiteral("download"), 350, 250,
             {str(QStringLiteral("title"), QT_TR_NOOP("标题"), QT_TR_NOOP("数据接收")),
              integer(QStringLiteral("maxLines"), QT_TR_NOOP("最大行数"), 1000, 50, 50000)},
             240, 120),
        meta(QStringLiteral("LogBox"), QT_TR_NOOP("日志显示框"), WidgetCategory::Comm, QStringLiteral("document"), 400,
             200, {integer(QStringLiteral("maxLines"), QT_TR_NOOP("最大行数"), 500, 50, 50000)}, 200, 80),
        // Bounded CAN summary or chronological frame log.
        meta(QStringLiteral("CanMonitor"), QT_TR_NOOP("报文监视"), WidgetCategory::Comm, QStringLiteral("view"), 560,
             280,
             {choice(QStringLiteral("displayMode"), QT_TR_NOOP("显示模式"), QStringLiteral("按 ID 汇总"), // i18n: value
                     {QStringLiteral("按 ID 汇总"), QStringLiteral("滚动日志")}) // i18n: value
                  .withHelp("can.monitor-modes"), // i18n: value
              described(integer(QStringLiteral("maxMessages"), QT_TR_NOOP("显示行数"), 1000, 1, 50000),
                        QStringLiteral("超出上限时移除最早记录；汇总模式按最近更新的 ID 保留")), // i18n: ignore
              boolean(QStringLiteral("autoScroll"), QT_TR_NOOP("自动滚动"), true).withHelp("can.monitor-modes"),
              described(boolean(QStringLiteral("showSignals"), QT_TR_NOOP("显示信号"), false),
                        QStringLiteral("多一列，列出 DBC 和 canSignals 解出的信号值")), // i18n: ignore
              described(boolean(QStringLiteral("showFilter"), QT_TR_NOOP("显示筛选"), true),
                        QStringLiteral("在表格上方显示按 ID 和类型筛选"))}, // i18n: ignore
             240, 100),
        // The data table of the first link card whose modbusRole is 从站, one area of it.
        meta(QStringLiteral("ModbusSlaveTable"), QT_TR_NOOP("从站寄存器表"), WidgetCategory::Comm,
             QStringLiteral("table"), 260, 300,
             {choice(QStringLiteral("mbArea"), QT_TR_NOOP("区"), ModbusArea::HoldingRegisters, ModbusArea::options()),
              described(choice(QStringLiteral("displayFormat"), QT_TR_NOOP("显示格式"),
                               QStringLiteral("无符号"),                            // i18n: value
                               {QStringLiteral("无符号"), QStringLiteral("有符号"), // i18n: value
                                QStringLiteral("十六进制")}),                       // i18n: value
                        QStringLiteral("线圈和离散输入总是显示 0/1"))              // i18n: ignore
                  .visibleWhen("mbArea", {ModbusArea::HoldingRegisters, QStringLiteral("输入寄存器")})}, // i18n: value
             160, 120),
    };
}

} // namespace

QList<WidgetMeta> builtinWidgets()
{
    QList<WidgetMeta> all;
    all += basicWidgets();
    all += layoutWidgets();
    all += displayWidgets();
    all += chartWidgets();
    all += commWidgets();
    all += industrialWidgets();
    for (auto &widget : all) {
        if (isTimingChart(widget.typeName)) {
            widget.properties.append(choice(TimingSource::Property, QT_TR_NOOP("绑定方式"), TimingSource::StateWord,
                                            {TimingSource::StateWord, TimingSource::Channels}).withHelp("chart.timing"));
            widget.properties += chartSeriesProperties(true);
        }
        if (widget.prop(QStringLiteral("commandMode")) || widget.typeName == QLatin1String("DataSendCard")) {
            auto target = std::find_if(widget.properties.begin(), widget.properties.end(), [](const PropDef &p) {
                return p.name == QLatin1String("commandTargetId");
            });
            const auto endpoint = str(QStringLiteral("commandEndpoint"), QT_TR_NOOP("发送子通道"), QString());
            if (target == widget.properties.end()) {
                widget.properties.append(str(QStringLiteral("commandTargetId"), QT_TR_NOOP("发送连接"), QString())
                                             .withHelp("data.routing"));
                widget.properties.append(endpoint);
            } else {
                target->helpKey = QStringLiteral("data.routing");
                widget.properties.insert(target + 1, endpoint);
            }
            if (widget.typeName == QLatin1String("PushButton") || widget.typeName == QLatin1String("DataSendCard"))
                widget.properties.append(integer(CommandEncoder::SendInterval, QT_TR_NOOP("发送间隔"), 0, 0,
                                                 CommandEncoder::MaxSendInterval).withHelp("command.periodic"));
            widget.properties.append(boolean(QStringLiteral("confirmBeforeSend"), QT_TR_NOOP("下发前确认"), false));
            widget.properties.append(boolean(QStringLiteral("showSendConfirmationDetails"),
                                              QT_TR_NOOP("确认时显示详情"), false)
                                         .visibleWhen("confirmBeforeSend", {true}));
            widget.properties.append(choice(QStringLiteral("requiredRole"), QT_TR_NOOP("操作权限"), QString(),
                                            {QString(), QStringLiteral("operator"), QStringLiteral("engineer"),
                                             QStringLiteral("admin")}));
        }
        if (widget.prop(QStringLiteral("commandMode")) && widget.typeName != QLatin1String("DataSendCard")) {
            widget.properties.append(boolean(QStringLiteral("waitForReply"), QT_TR_NOOP("等待设备回复"), false)
                                         .withHelp("command.reply"));
            widget.properties.append(integer(QStringLiteral("replyTimeoutMs"), QT_TR_NOOP("回复超时(ms)"), 1000, 10, 60000));
            widget.properties.append(described(str(QStringLiteral("replyCanId"), QT_TR_NOOP("回复报文 ID"), QString()),
                QT_TR_NOOP("期望接收回复的十六进制 CAN ID（如 7E8）；ISO-TP 配对通道留空时自动匹配响应 ID")));
            widget.properties.append(str(QStringLiteral("replySuccess"), QT_TR_NOOP("成功条件"), QString()));
            widget.properties.append(str(QStringLiteral("replyFailure"), QT_TR_NOOP("失败条件"), QString()));
            widget.properties.append(str(QStringLiteral("replySuccessText"), QT_TR_NOOP("成功提示"), QT_TR_NOOP("设置成功")));
            widget.properties.append(str(QStringLiteral("replyFailureText"), QT_TR_NOOP("失败提示"), QT_TR_NOOP("设置失败")));
        }
        if (QStringList{QStringLiteral("DataTable"), QStringLiteral("DataRecvCard"), QStringLiteral("LogBox"), QStringLiteral("CanMonitor"), QStringLiteral("ModbusSlaveTable")}.contains(widget.typeName)) {
            if (widget.typeName != QLatin1String("ModbusSlaveTable"))
                widget.properties.prepend(str(QStringLiteral("sourceEndpoint"), QT_TR_NOOP("来源子通道"), QString()));
            widget.properties.prepend(str(QStringLiteral("sourceCardId"), QT_TR_NOOP("来源连接"), QString()).withHelp("data.routing"));
        }
        if (widget.typeName == QLatin1String("CanMonitor")) {
            widget.properties.append(boolean(QStringLiteral("autoSave"), QT_TR_NOOP("自动保存"), false).withHelp("can.monitor-modes"));
            widget.properties.append(integer(QStringLiteral("autoSaveRows"), QT_TR_NOOP("每文件行数"), 100000, 1, 1000000).withHelp("can.monitor-modes"));
            widget.properties.append(str(QStringLiteral("autoSaveDirectory"), QT_TR_NOOP("自动保存目录"), QString()).withHelp("can.monitor-modes"));
        }
    }
    return all;
}

} // namespace fhmi
