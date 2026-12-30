#include "core/project.h"
#include "core/widget_rules.h"
#include "core/bit_profile.h"
#include "core/project_logic.h"
#include "core/project_diagnostics.h"
#include "core/ads_protocol.h"
#include "core/mc_protocol.h"
#include "core/opcua.h"
#include "core/s7.h"
#include "core/scpi.h"
#include "core/sidecar_plugin.h"
#include "core/tcp_targets.h"
#include "core/value_text.h"

#include "core/binding.h"
#include "core/can_channels.h"
#include "core/chart_limits.h"
#include "core/command_encoder.h"
#include "core/data_source.h"
#include "core/expression.h"
#include "core/frame_templates.h"
#include "core/industrial_catalog.h"
#include "core/isotp.h"
#include "core/manual_command.h"
#include "core/protocol_parser.h"
#include "core/runtime_policy.h"
#include "core/sealed_project.h"
#include "core/test_sequence.h"
#include "core/widget_meta.h"
#include "core/widget_pack.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>

#include <algorithm>
#include <cmath>

namespace fhmi {

namespace {

int formatMinorVersion(QStringView version)
{
    if (version == u"1.0")
        return 0;
    if (version == u"1.1")
        return 1;
    if (version == u"1.2")
        return 2;
    if (version == u"1.3")
        return 3;
    if (version == u"1.4")
        return 4;
    if (version == u"1.5")
        return 5;
    if (version == u"1.6")
        return 6;
    return -1;
}

bool fail(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
    return false;
}

bool isStrictInt(const QJsonValue &value)
{
    if (!value.isDouble()) {
        return false;
    }
    const double d = value.toDouble();
    return std::isfinite(d) && d == std::floor(d);
}

// A link card's own frame format, checked as the card would build its parser: with its own
// mode, or the project's when it uses the project settings.
bool validateCardParser(const QJsonObject &item, const Project &project, QString *error)
{
    const QJsonObject props = item.value(QStringLiteral("properties")).toObject();
    const auto group = props.value(FrameTemplates::ReceiveIds);
    const bool grouped = !group.isUndefined() && group != QJsonValue(QJsonArray{});
    const bool bytes = supportsRouteTransport(item.value(QStringLiteral("type")).toString(), RouteTransport::Bytes);
    if (!bytes)
        return !grouped || fail(error, QCoreApplication::translate("fhmi", "只有字节连接卡可以选择接收模板组"));
    const QJsonValue config = props.value(QStringLiteral("parserConfig"));
    const QString id = item.value(QStringLiteral("id")).toString();
    if (!config.isUndefined() && !config.isObject()) {
        return fail(error, QCoreApplication::translate("fhmi", "卡片 %1 的 parserConfig 必须是对象").arg(id));
    }
    if (grouped) {
        if (!props.value(FrameTemplates::ReceiveId).toString().isEmpty())
            return fail(error, QCoreApplication::translate("fhmi", "卡片 %1 同时设置了单个接收模板和接收模板组").arg(id));
        const auto problem = FrameTemplates::receiveGroupProblem(project.frameTemplates, group);
        if (!problem.isEmpty())
            return fail(error, QCoreApplication::translate("fhmi", "卡片 %1: %2").arg(id, problem));
        return true;
    }
    const auto format = project.linkReceiveFormat(props);
    QString parserError;
    if (!createParser(format.type, format.settings, &parserError)) {
        return fail(error, QCoreApplication::translate("fhmi", "卡片 %1: %2").arg(id, parserError));
    }
    return true;
}

QJsonArray modbusRegisterInputs(const QJsonObject &props)
{
    if (CommandEncoder::inputListMode(props) != CommandEncoder::InputListMode::Registers)
        return {};
    const auto rows = props.value(QStringLiteral("commandInputs"));
    return rows.isUndefined() ? props.value(QStringLiteral("mbWriteInputs")).toArray() : rows.toArray();
}

bool validateChoice(const QJsonObject &fields, const QString &key, const QStringList &options,
                    const QString &id, QString *error)
{
    const auto value = fields.value(key);
    return value.isUndefined() || value.isNull() || options.contains(value.toString()) ||
           fail(error, QCoreApplication::translate("fhmi", "控件 %1 的 %2 只能是 %3")
                           .arg(id, key, options.join(QCoreApplication::translate("fhmi", "、"))));
}

bool validModbusMapBinding(const QJsonObject &binding, const QString &owner, QString *error)
{
    for (const auto &key : {ModbusPoll::EnableParameter, ModbusPoll::PeriodParameter}) {
        const auto parameter = binding.value(key);
        if (!parameter.isUndefined() && !parameter.isString())
            return fail(error, QCoreApplication::translate("fhmi", "%1 的字段 %2 类型错误").arg(owner, key));
    }
    const auto scale = binding.value("mbScale"), offset = binding.value("mbOffset");
    if (!scale.isUndefined() && (!scale.isDouble() || !std::isfinite(scale.toDouble()) || scale.toDouble() == 0))
        return fail(error, owner + QStringLiteral(" · ") + QCoreApplication::translate("fhmi", "缩放系数必须为有限非零数值"));
    if (!offset.isUndefined() && (!offset.isDouble() || !std::isfinite(offset.toDouble())))
        return fail(error, owner + QStringLiteral(" · ") + QCoreApplication::translate("fhmi", "偏移量必须为有限数值"));
    const auto access = binding.value("mbAccess");
    if (!access.isUndefined() && (access.toString() != u"R" && access.toString() != u"RW" && access.toString() != u"W"))
        return fail(error, owner + QStringLiteral(" · ") + QCoreApplication::translate("fhmi", "无效的 Modbus 访问权限"));
    if (binding.contains("mbMapKey") && !binding.value("mbMapKey").isString())
        return fail(error, QCoreApplication::translate("fhmi", "%1 的字段 %2 类型错误").arg(owner, QStringLiteral("mbMapKey")));
    const auto fn = binding.value("mbWriteFunc");
    if (!fn.isUndefined() && fn.toInt() != 5 && fn.toInt() != 6 && fn.toInt() != 16)
        return fail(error, QCoreApplication::translate("fhmi", "%1 的 mbWriteFunc 必须为 5、6 或 16").arg(owner));
    if (binding.value("parseMode").toString() == ParseMode::Modbus && (!access.isUndefined() || !fn.isUndefined())) {
        const auto area = ModbusArea::prefix(binding.value("mbArea").toString(ModbusArea::HoldingRegisters));
        if ((area == u"di" || area == u"ir") && (access.toString() == u"RW" || access.toString() == u"W"))
            return fail(error, owner + QStringLiteral(" · ") + QCoreApplication::translate("fhmi", "输入寄存器和离散输入只允许读取"));
        if (!fn.isUndefined() && !CommandEncoder::acceptsPointWriteFunction(area, binding.value("mbBit").toInt(-1),
                binding.value("mbDataType").toString(QStringLiteral("uint16")), fn.toInt()))
            return fail(error, owner + QStringLiteral(" · ") + QCoreApplication::translate("fhmi", "写入功能码与区域或寄存器宽度不匹配"));
    }
    return true;
}

bool validateModbus(const QJsonObject &item, QString *error)
{
    const QString id = item.value(QStringLiteral("id")).toString();
    const QStringList areas = ModbusArea::options();
    const auto badArea = [&areas](const QJsonValue &area) {
        return !area.isUndefined() && !area.isNull() && !areas.contains(area.toString());
    };
    const auto badPeriod = [](const QJsonValue &period) {
        return !period.isUndefined() && !period.isNull() &&
               (!isStrictInt(period) || period.toDouble() < 0 || period.toDouble() > 60000);
    };
    const auto badBit = [](const QJsonValue &bit, int minimum) {
        return !bit.isUndefined() && !bit.isNull() &&
               (!isStrictInt(bit) || bit.toDouble() < minimum || bit.toDouble() > 15);
    };
    static const QStringList types = CommandEncoder::dataTypes();
    static const QStringList orders = CommandEncoder::registerOrders();
    const auto validTypeAndOrder = [&](const QJsonObject &fields, const QString &prefix = QString()) {
        return validateChoice(fields, prefix + QStringLiteral("mbDataType"), types, id, error) &&
               validateChoice(fields, prefix + QStringLiteral("mbRegOrder"), orders, id, error);
    };
    const QString onlyAreas = areas.join(QCoreApplication::translate("fhmi", "、"));
    const QJsonObject binding = item.value(QStringLiteral("binding")).toObject();
    if (!validModbusMapBinding(binding, id, error))
        return false;
    if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Modbus) {
        if (badArea(binding.value(QStringLiteral("mbArea"))))
            return fail(error, QCoreApplication::translate("fhmi", "控件 %1 的 mbArea 只能是 %2").arg(id, onlyAreas));
        const auto period = binding.value(QStringLiteral("mbPeriod"));
        if (binding.contains("mbMapKey") && !period.isUndefined() && (!isStrictInt(period) || period.toInt(-1) < 0))
            return fail(error, QCoreApplication::translate("fhmi", "数据点 %1 的采集周期必须为非负整数").arg(id));
        if (!binding.contains("mbMapKey") && badPeriod(period))
            return fail(error, QCoreApplication::translate("fhmi", "控件 %1 的 mbPeriod 必须是 0–60000 的整数").arg(id));
        if (badBit(binding.value(QStringLiteral("mbBit")), CommandEncoder::WholeRegister))
            return fail(error, QCoreApplication::translate("fhmi", "控件 %1 的 mbBit 必须是 -1–15 的整数").arg(id));
        if (!validTypeAndOrder(binding))
            return false;
    }
    const QString type = item.value(QStringLiteral("type")).toString();
    const QJsonObject props = item.value(QStringLiteral("properties")).toObject();
    if (props.value(QStringLiteral("commandMode")).toString() == QLatin1String("Modbus")) {
        if (type == QLatin1String("ToggleSwitch")) {
            if (props.value(QStringLiteral("mbArea")).toString() == ModbusArea::HoldingRegisterBit &&
                badBit(props.value(QStringLiteral("mbBit")), 0))
                return fail(error, QCoreApplication::translate("fhmi", "控件 %1 的 mbBit 必须是 0–15 的整数").arg(id));
        } else if (badBit(props.value(QStringLiteral("mbBit")), CommandEncoder::WholeRegister)) {
            return fail(error, QCoreApplication::translate("fhmi", "控件 %1 的 mbBit 必须是 -1–15 的整数").arg(id));
        }
        const auto action = props.value(QStringLiteral("mbBitAction"));
        const QStringList actions = CommandEncoder::bitActions();
        if (!action.isUndefined() && !action.isNull() && !actions.contains(action.toString())) {
            return fail(error, QCoreApplication::translate("fhmi", "控件 %1 的 mbBitAction 只能是 %2")
                                   .arg(id, actions.join(QCoreApplication::translate("fhmi", "、"))));
        }
        if (!validTypeAndOrder(props))
            return false;
        const auto rows = modbusRegisterInputs(props);
        for (qsizetype i = 0; i < rows.size(); ++i) {
            const auto dataType = rows.at(i).toObject().value(QStringLiteral("dataType"));
            if (!dataType.isUndefined() && !dataType.isNull() && !types.contains(dataType.toString()))
                return fail(error, QCoreApplication::translate("fhmi", "第 %1 行的数据类型不适用于 FC16，请选择寄存器数据类型")
                                       .arg(i + 1));
        }
    }
    if (usesChartSeries(type, props)) {
        const int count = chartCurveCount(type, props);
        for (int curve = 0; curve < count; ++curve) {
            const QString prefix = QStringLiteral("_curve_%1_").arg(curve);
            const QString area = prefix + QStringLiteral("mbArea");
            if (props.value(prefix + QStringLiteral("parseMode")).toString() != ParseMode::Modbus)
                continue;
            if (!validModbusMapBinding(chartCurveBinding(props, curve), id, error))
                return false;
            if (badArea(props.value(area))) {
                return fail(error,
                            QCoreApplication::translate("fhmi", "控件 %1 的 %2 只能是 %3").arg(id, area, onlyAreas));
            }
            if (badPeriod(props.value(prefix + QStringLiteral("mbPeriod"))))
                return fail(error, QCoreApplication::translate("fhmi", "控件 %1 的 mbPeriod 必须是 0–60000 的整数").arg(id));
            if (badBit(props.value(prefix + QStringLiteral("mbBit")), CommandEncoder::WholeRegister))
                return fail(error, QCoreApplication::translate("fhmi", "控件 %1 的 mbBit 必须是 -1–15 的整数").arg(id));
            if (!validTypeAndOrder(props, prefix))
                return false;
        }
    }
    return true;
}

bool validateTemplateReference(const QJsonValue &value, const QJsonObject &library, const QString &owner, QString *error)
{
    if (value.isUndefined() || (value.isString() && (value.toString().isEmpty() || library.contains(value.toString()))))
        return true;
    return fail(error, QCoreApplication::translate("fhmi", "%1 引用的帧格式模板不存在：%2").arg(owner, value.toString()));
}

// Optional fields keep their historical defaults. Unknown extension keys are opaque.
bool fieldsHaveType(const QJsonObject &object, QJsonValue::Type type, std::initializer_list<const char *> keys,
                    const QString &owner, QString *error)
{
    for (const auto key : keys) {
        const auto value = object.value(QLatin1String(key));
        if (!value.isUndefined() && value.type() != type)
            return fail(error, QCoreApplication::translate("fhmi", "%1 的字段 %2 类型错误").arg(owner, QLatin1String(key)));
    }
    return true;
}

bool bindingFieldTypes(const QJsonObject &binding, const QString &owner, QString *error)
{
    if (!validModbusMapBinding(binding, owner, error))
        return false;
    // PyQt UIDP files use null for an absent single-binding conversion.
    const auto expression = binding.value(QStringLiteral("expression"));
    if (!expression.isNull() && !fieldsHaveType(binding, QJsonValue::String, {"expression"}, owner, error))
        return false;
    return fieldsHaveType(binding, QJsonValue::String, {"parseMode", "key", "jsonPath", "sourceCardId",
        "sourceEndpoint", "dataType", "byteOrder", "frameHeader", "frameTail", "mbArea", "mbDataType",
        "mbRegOrder", "canId", "canPrefix", "canByteOrder", "canValueType"}, owner, error) &&
        fieldsHaveType(binding, QJsonValue::Double, {"byteOffset", "mbPeriod", "mbBit", "mbRegIndex", "mbSlaveFilter",
        "mbFcFilter", "canStartBit", "canBitLength", "canFactor", "canOffset"}, owner, error) &&
        fieldsHaveType(binding, QJsonValue::Bool, {"canSigned"}, owner, error) &&
        fieldsHaveType(binding, QJsonValue::Object, {"s7", "opcua", "mc", "scpi", "plugin", "ads"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("s7")).toObject(), QJsonValue::String, {"address", "dataType"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("s7")).toObject(), QJsonValue::Double, {"period"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("opcua")).toObject(), QJsonValue::String, {"nodeId", "dataType", "access"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("opcua")).toObject(), QJsonValue::Double, {"samplingMs"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("mc")).toObject(), QJsonValue::String, {"address", "dataType", "wordOrder", "access"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("mc")).toObject(), QJsonValue::Double, {"stringLen", "periodMs"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("scpi")).toObject(), QJsonValue::String, {"command", "dataType", "writeTemplate", "blockElement", "blockMetric", "access"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("scpi")).toObject(), QJsonValue::Double, {"fieldIndex", "scale", "offset", "periodMs"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("plugin")).toObject(), QJsonValue::String, {"pluginId", "address", "dataType", "access"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("plugin")).toObject(), QJsonValue::Double, {"periodMs"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("ads")).toObject(), QJsonValue::String, {"address", "dataType", "access"}, owner, error) &&
        fieldsHaveType(binding.value(QStringLiteral("ads")).toObject(), QJsonValue::Double, {"stringLen", "scale", "offset", "periodMs"}, owner, error);
}

bool objectRows(const QJsonObject &object, const QString &key, std::initializer_list<const char *> textFields,
                const QString &owner, QString *error)
{
    const auto value = object.value(key);
    if (value.isUndefined())
        return true;
    if (!value.isArray())
        return fail(error, QCoreApplication::translate("fhmi", "%1 的字段 %2 类型错误").arg(owner, key));
    for (const auto &row : value.toArray()) {
        if (!row.isObject())
            return fail(error, QCoreApplication::translate("fhmi", "%1 的字段 %2 必须是对象列表").arg(owner, key));
        if (!fieldsHaveType(row.toObject(), QJsonValue::String, textFields, owner, error))
            return false;
    }
    return true;
}

bool editingLogicStructure(const QJsonObject &logic, QString *error)
{
    if (!fieldsHaveType(logic, QJsonValue::Array, {"points", "alarms", "rules", "testSequences"}, QStringLiteral("logic"), error) ||
        !fieldsHaveType(logic, QJsonValue::String, {"id"}, QStringLiteral("logic"), error) ||
        !fieldsHaveType(logic, QJsonValue::Bool, {"soundEnabled"}, QStringLiteral("logic"), error))
        return false;
    for (const auto &key : {QStringLiteral("points"), QStringLiteral("alarms"), QStringLiteral("rules")}) {
        QSet<QString> names;
        for (const auto &entry : logic.value(key).toArray()) {
            const auto obj = entry.toObject();
            const auto name = obj.value(key == u"alarms" ? QStringLiteral("id") : QStringLiteral("name")).toString();
            if (name.trimmed().isEmpty() || names.contains(name.trimmed())) {
                if (key == u"points")
                    return fail(error, QCoreApplication::translate("fhmi", "数据点名称不能为空或重复"));
                if (key == u"alarms")
                    return fail(error, QCoreApplication::translate("fhmi", "报警名称不能为空或重复"));
                return fail(error, QCoreApplication::translate("fhmi", "联动规则名称不能为空或重复"));
            }
            names.insert(name.trimmed());
            if (key == u"points") {
                if (obj.contains(QStringLiteral("group")) && !obj.value(QStringLiteral("group")).isString())
                    return fail(error, QCoreApplication::translate("fhmi", "数据点 %1 的分类 group 必须是字符串").arg(name));
                if (!fieldsHaveType(obj, QJsonValue::String, {"unit", "expression"}, name, error) ||
                    !fieldsHaveType(obj, QJsonValue::Object, {"binding"}, name, error) ||
                    !fieldsHaveType(obj, QJsonValue::Double, {"staleAfterMs"}, name, error) ||
                    !bindingFieldTypes(obj.value(QStringLiteral("binding")).toObject(), name, error))
                    return false;
                const auto initial = obj.value(QStringLiteral("initialValue"));
                if (!initial.isUndefined() && !initial.isString() && !initial.isBool() &&
                    !(initial.isDouble() && std::isfinite(initial.toDouble())))
                    return fail(error, QCoreApplication::translate("fhmi", "工程参数 %1 的初始值无效").arg(name));
            } else if (key == u"alarms") {
                if (!fieldsHaveType(obj, QJsonValue::String, {"condition", "clearCondition", "text"}, name, error) ||
                    !fieldsHaveType(obj, QJsonValue::Double, {"level", "raiseDelayMs", "clearDelayMs"}, name, error) ||
                    !fieldsHaveType(obj, QJsonValue::Bool, {"ackRequired"}, name, error))
                    return false;
            } else if (!fieldsHaveType(obj, QJsonValue::String, {"id", "trigger", "condition", "tabWidgetId", "timerWidgetId"}, name, error) ||
                       !fieldsHaveType(obj, QJsonValue::Double, {"tabIndex", "intervalMs"}, name, error) ||
                       !fieldsHaveType(obj, QJsonValue::Bool, {"enabled"}, name, error) ||
                       !objectRows(obj, QStringLiteral("actions"), {"kind", "target", "expression"}, name, error)) {
                return false;
            } else {
                for (const auto &actionVal : obj.value(QStringLiteral("actions")).toArray()) {
                    if (!fieldsHaveType(actionVal.toObject(), QJsonValue::Object, {"commandSpec"}, name, error))
                        return false;
                }
            }
        }
    }
    return true;
}

bool editingWidgetFields(const QJsonObject &item, const WidgetMeta &meta, const QString &id, QString *error)
{
    const auto props = item.value(QStringLiteral("properties")).toObject();
    for (const auto &prop : meta.properties) {
        const auto value = props.value(prop.name);
        // Earlier writers emitted these numerical field values as JSON numbers.
        if (value.isDouble() && (prop.name == u"mbValue" || prop.name == u"onValue" || prop.name == u"offValue" ||
                                 prop.name == u"decimals" || prop.name == u"value" ||
                                 (prop.type == PropType::Bool && (value.toDouble() == 0 || value.toDouble() == 1))))
            continue;
        if (!value.isUndefined() && !prop.defaultValue.isNull() && !prop.defaultValue.isUndefined() &&
            value.type() != prop.defaultValue.type())
            return fail(error, QCoreApplication::translate("fhmi", "%1 的字段 %2 类型错误").arg(id, prop.name));
    }
    if (!fieldsHaveType(props, QJsonValue::Array, {"receiveFrameTemplateIds", "colorRanges", "stateMap", "cellPoints"}, id, error))
        return false;
    for (const auto &value : props.value(FrameTemplates::ReceiveIds).toArray())
        if (!value.isString())
            return fail(error, QCoreApplication::translate("fhmi", "%1 的字段 %2 类型错误").arg(id, FrameTemplates::ReceiveIds));
    for (const auto &value : props.value(QStringLiteral("cellPoints")).toArray())
        if (!value.isString())
            return fail(error, QCoreApplication::translate("fhmi", "%1 的字段 %2 类型错误").arg(id, QStringLiteral("cellPoints")));
    if (!objectRows(props, QStringLiteral("stateMap"), {"match", "label", "color"}, id, error))
        return false;
    for (const auto &rule : props.value(QStringLiteral("stateMap")).toArray()) {
        const auto state = rule.toObject().value(QStringLiteral("state"));
        if (!state.isUndefined() && !state.isDouble())
            return fail(error, QCoreApplication::translate("fhmi", "%1 的字段 %2 类型错误").arg(id, QStringLiteral("stateMap.state")));
    }
    if (!objectRows(props, QStringLiteral("colorRanges"), {"color"}, id, error))
        return false;
    for (const auto &range : props.value(QStringLiteral("colorRanges")).toArray()) {
        const auto min = range.toObject().value(QStringLiteral("min"));
        if (!min.isUndefined() && !min.isNull() && !min.isString() && !min.isDouble())
            return fail(error, QCoreApplication::translate("fhmi", "%1 的字段 %2 类型错误").arg(id, QStringLiteral("colorRanges.min")));
    }
    if (props.contains(QStringLiteral("requiredRole"))) {
        const QJsonValue roleVal = props.value(QStringLiteral("requiredRole"));
        static const QStringList roles = {QString(), QStringLiteral("operator"), QStringLiteral("engineer"),
                                          QStringLiteral("admin")};
        if (!roleVal.isString() || !roles.contains(roleVal.toString()))
            return fail(error, QCoreApplication::translate("fhmi", "控件 %1 的 requiredRole 只能是留空、operator、engineer 或 admin").arg(id));
    }
    if (!bindingFieldTypes(item.value(QStringLiteral("binding")).toObject(), id, error) ||
        !fieldsHaveType(props, QJsonValue::String, {"commandTargetId", "commandEndpoint", "sourceCardId", "sourceEndpoint",
            "mbWritePoint", "s7WritePoint", "s7InputId", "opcuaWritePoint", "opcuaInputId",
            "mcWritePoint", "mcInputId", "scpiWritePoint", "scpiInputId", "pluginWritePoint", "pluginInputId",
            "adsWritePoint", "adsInputId", "mbInputId", "parameterName",
            "durationPoint", "triggerPoint", "resetPoint",
            "recordTriggerPoint", "enumTable", "sendFrameTemplateId", "receiveFrameTemplateId", "sendValueExpression"}, id, error) ||
        !fieldsHaveType(props.value(QStringLiteral("s7Command")).toObject(), QJsonValue::String, {"address", "dataType"}, id, error) ||
        !fieldsHaveType(props.value(QStringLiteral("opcuaCommand")).toObject(), QJsonValue::String, {"nodeId", "dataType"}, id, error) ||
        !fieldsHaveType(props.value(QStringLiteral("mcCommand")).toObject(), QJsonValue::String, {"address", "dataType", "wordOrder"}, id, error) ||
        !fieldsHaveType(props.value(QStringLiteral("scpiCommand")).toObject(), QJsonValue::String, {"command", "writeTemplate", "dataType"}, id, error) ||
        !fieldsHaveType(props.value(QStringLiteral("pluginCommand")).toObject(), QJsonValue::String, {"pluginId", "address", "dataType"}, id, error) ||
        !fieldsHaveType(props.value(QStringLiteral("adsCommand")).toObject(), QJsonValue::String, {"address", "dataType"}, id, error) ||
        !fieldsHaveType(props, QJsonValue::Object, {"sendConfiguration"}, id, error) ||
        !fieldsHaveType(props.value(QStringLiteral("sendConfiguration")).toObject(), QJsonValue::String,
                       {"commandMode", "commandTargetId", "commandEndpoint", "onCommand", "offCommand"}, id, error))
        return false;
    for (const auto &key : {QStringLiteral("commandInputs"), QStringLiteral("mbWriteInputs"), FrameTemplates::SendBindings})
        if (!objectRows(props, key, {"inputId", "dataType", "variable", "valueExpression"}, id, error))
            return false;
    if (!objectRows(props, QStringLiteral("recordColumns"), {"field", "label"}, id, error) ||
        !objectRows(props, QStringLiteral("tcpTargets"), {"name", "host", "modbusMapFile"}, id, error) ||
        !objectRows(props, QStringLiteral("canChannels"), {"id", "name", "channel", "bitrate", "dataBitrate",
            "dbcFile", "canTransport", "canLocalAddress", "canIsoTpRole"}, id, error) ||
        !objectRows(props, FrameTemplates::SendSequence, {"sendFrameTemplateId"}, id, error))
        return false;
    for (const auto &row : props.value(QStringLiteral("tcpTargets")).toArray())
        if (!fieldsHaveType(row.toObject(), QJsonValue::Double, {"port"}, id, error))
            return false;
    QSet<QString> channelIds;
    for (const auto &row : props.value(QStringLiteral("canChannels")).toArray()) {
        const auto channel = row.toObject();
        if (!fieldsHaveType(channel, QJsonValue::Double, {"zlgChannel"}, id, error) ||
            !fieldsHaveType(channel, QJsonValue::Bool, {"canFd"}, id, error))
            return false;
        auto name = channel.value(QStringLiteral("id")).toString().trimmed().toUpper();
        if (name.isEmpty())
            name = QStringLiteral("CAN%1").arg(channelIds.size());
        if (channelIds.contains(name))
            return fail(error, QCoreApplication::translate("fhmi", "重复的 CAN 子通道 %1").arg(name));
        channelIds.insert(name);
    }
    for (const auto &frame : props.value(FrameTemplates::SendSequence).toArray())
        if (!objectRows(frame.toObject(), FrameTemplates::SendBindings, {"inputId", "valueExpression"}, id, error))
            return false;
    if (meta.typeName == u"RealtimeChart" || isTimingChart(meta.typeName)) {
        const int limit = isTimingChart(meta.typeName) ? MaxTimingChannels : MaxRealtimeCurves;
        for (int curve = 0; curve < limit; ++curve)
            if (!bindingFieldTypes(chartCurveBinding(props, curve), id, error))
                return false;
    }
    return true;
}

bool validateWidgets(const QJsonValue &items, int depth, QSet<QString> &ids, const Project &project,
                     QString *error, bool editing = false)
{
    if (!items.isArray() || depth > 64) {
        return fail(error, QCoreApplication::translate("fhmi", "无效控件树"));
    }
    for (const QJsonValue &value : items.toArray()) {
        if (!value.isObject() || !value.toObject().value(QStringLiteral("type")).isString()) {
            return fail(error, QCoreApplication::translate("fhmi", "控件缺少有效类型"));
        }
        const QJsonObject item = value.toObject();
        const QString type = item.value(QStringLiteral("type")).toString();
        const QString idText = item.value(QStringLiteral("id")).toString();
        const WidgetMeta *meta = nullptr;
        if (isExtensionPackWidgetType(type)) {
            if (SvgWidgetPackRegistry::instance().hasWidgetType(type)) {
                meta = WidgetRegistry::instance().find(type);
            } else if (editing) {
                meta = WidgetRegistry::mutableInstance().internMissingPackPlaceholder(type);
            } else {
                const QString packId = packIdFromWidgetType(type);
                return fail(error,
                            QCoreApplication::translate("fhmi", "缺少控件扩展包 %1：控件 %2（类型 %3）未安装，请先导入对应的 .fhmipack 扩展包")
                                .arg(packId, idText.isEmpty() ? QStringLiteral("(unnamed)") : idText, type));
            }
        } else {
            meta = WidgetRegistry::instance().find(type);
        }
        if (!meta) {
            return fail(error, QCoreApplication::translate("fhmi", "未知控件类型: %1").arg(type));
        }
        const QJsonValue id = item.value(QStringLiteral("id"));
        if (editing && id.toString().trimmed().isEmpty())
            return fail(error, QCoreApplication::translate("fhmi", "控件 ID 无效或重复"));
        if (!id.isUndefined() && !id.isNull()) {
            const QString identity = editing ? id.toString().trimmed() : id.toString();
            if (!id.isString() || identity.isEmpty() || identity == DataRoute::Broadcast || ids.contains(identity)) {
                return fail(error, QCoreApplication::translate("fhmi", "控件 ID 无效或重复"));
            }
            ids.insert(identity);
        }
        const QJsonValue props = item.value(QStringLiteral("properties"));
        if (!props.isUndefined() && !props.isObject()) {
            return fail(error, QCoreApplication::translate("fhmi", "控件属性必须是对象"));
        }
        if (editing) {
            if (!editingWidgetFields(item, *meta, id.toString(), error))
                return false;
        } else {
            const auto problems = widgetProtocolIssues(item, project);
            if (!problems.isEmpty())
                return fail(error, problems.first().message);
        }
        const QJsonValue binding = item.value(QStringLiteral("binding"));
        if (!binding.isUndefined() && !binding.isNull() && !binding.isObject()) {
            return fail(error, QCoreApplication::translate("fhmi", "控件绑定必须是对象"));
        }
        const QJsonValue geometry = item.value(QStringLiteral("geometry"));
        if (!geometry.isUndefined() && !geometry.isObject()) {
            return fail(error, QCoreApplication::translate("fhmi", "控件位置必须是对象"));
        }
        const QJsonObject geo = geometry.toObject();
        for (const char *key : {"x", "y", "w", "h"}) {
            const QJsonValue v = geo.value(QLatin1String(key));
            if (v.isUndefined()) {
                continue;
            }
            if (!v.isDouble() || !std::isfinite(v.toDouble())) {
                return fail(error, QCoreApplication::translate("fhmi", "控件位置必须是有限数值"));
            }
            if ((key[0] == 'w' || key[0] == 'h') && v.toDouble() <= 0) {
                return fail(error, QCoreApplication::translate("fhmi", "控件尺寸必须大于零"));
            }
        }
        const QJsonValue tab = item.value(QStringLiteral("tabIndex"));
        if (!tab.isUndefined() && (!isStrictInt(tab) || tab.toDouble() < 0)) {
            return fail(error, QCoreApplication::translate("fhmi", "无效选项卡索引"));
        }
        const QJsonValue children = item.value(QStringLiteral("children"));
        if (!children.isUndefined() && !validateWidgets(children, depth + 1, ids, project, error, editing)) {
            return false;
        }
    }
    return true;
}

bool usesModbusBitWrite(const QString &type, const QJsonObject &props)
{
    if (props.value(QStringLiteral("commandMode")).toString() != QLatin1String("Modbus"))
        return false;
    if (type == QLatin1String("ToggleSwitch"))
        return props.value(QStringLiteral("mbArea")).toString() == ModbusArea::HoldingRegisterBit;
    return CommandEncoder::functionCode(props.value(QStringLiteral("mbFunc")).toString()) == 0x06 &&
           CommandEncoder::modbusBit(props) != CommandEncoder::WholeRegister;
}

bool hasCanPrefix(const QJsonObject &binding)
{
    return !binding.value(QStringLiteral("canPrefix")).toString().trimmed().isEmpty();
}

bool isV14ModbusTypeOrOrder(QStringView type, QStringView order)
{
    return CommandEncoder::registerCount(type) == 4 ||
           order == QStringLiteral("大端字节交换(BA DC)") || order == QStringLiteral("小端字节交换(DC BA)"); // i18n: value
}

bool usesV14ModbusFields(const QJsonObject &fields)
{
    return isV14ModbusTypeOrOrder(fields.value(QStringLiteral("mbDataType")).toString(),
                                  fields.value(QStringLiteral("mbRegOrder")).toString());
}

bool usesV14ModbusBinding(const QJsonObject &binding)
{
    for (const auto *key : {"mbScale", "mbOffset", "mbAccess", "mbWriteFunc", "mbMapKey"})
        if (binding.contains(QLatin1String(key)))
            return true;
    return binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Modbus && usesV14ModbusFields(binding);
}

bool usesPollParameters(const QJsonObject &binding)
{
    return !binding.value(ModbusPoll::EnableParameter).toString().isEmpty() ||
           !binding.value(ModbusPoll::PeriodParameter).toString().isEmpty();
}

template <typename Visitor>
bool visitSendExpressions(const QJsonObject &props, Visitor visit)
{
    const auto direct = props.value(CommandEncoder::SendValueExpression);
    if (!direct.isUndefined() && !visit(CommandEncoder::SendValueExpression, direct))
        return false;
    const auto rows = [&](const QJsonObject &object, const QString &key, const QString &prefix = {}) {
        const auto entries = object.value(key).toArray();
        for (qsizetype i = 0; i < entries.size(); ++i) {
            const auto expression = entries.at(i).toObject().value(CommandEncoder::ValueExpression);
            if (!expression.isUndefined() &&
                !visit(prefix + key + QStringLiteral("[%1].").arg(i) + CommandEncoder::ValueExpression, expression))
                return false;
        }
        return true;
    };
    if (!rows(props, QStringLiteral("commandInputs")) || !rows(props, FrameTemplates::SendBindings))
        return false;
    const auto frames = props.value(FrameTemplates::SendSequence).toArray();
    for (qsizetype i = 0; i < frames.size(); ++i) {
        const auto prefix = FrameTemplates::SendSequence + QStringLiteral("[%1].").arg(i);
        if (!rows(frames.at(i).toObject(), FrameTemplates::SendBindings, prefix))
            return false;
    }
    return true;
}

// Earlier readers accept unfamiliar widget properties, so new input and wire semantics
// must explicitly select a format that those readers will reject.
bool usesV15Features(const QJsonArray &widgets, const QJsonObject &logic)
{
    if (OpcUa::usesOpcUa(widgets, logic))
        return true;
    for (const auto &point : logic.value(QStringLiteral("points")).toArray()) {
        if (usesPollParameters(point.toObject().value(QStringLiteral("binding")).toObject()))
            return true;
    }
    for (const auto &entry : logic.value(QStringLiteral("alarms")).toArray()) {
        const auto alarm = entry.toObject();
        if (alarm.value(QStringLiteral("raiseDelayMs")).toDouble(0) > 0 ||
            alarm.value(QStringLiteral("clearDelayMs")).toDouble(0) > 0 ||
            !alarm.value(QStringLiteral("clearCondition")).toString().trimmed().isEmpty())
            return true;
    }
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        const auto type = widget.value(QStringLiteral("type")).toString();
        if (type == u"LineEdit") {
            const auto inputType = props.value(QStringLiteral("inputType")).toString();
            if (inputType == u"integer" || inputType == u"decimal" ||
                !props.value(QStringLiteral("inputHint")).toString().isEmpty())
                return false;
        }
        if ((type == u"ToggleSwitch" && !props.value(QStringLiteral("parameterName")).toString().isEmpty()) ||
            usesPollParameters(widget.value(QStringLiteral("binding")).toObject()) ||
            !visitSendExpressions(props, [](const QString &, const QJsonValue &expression) {
                return expression.toString().trimmed().isEmpty();
            }))
            return false;
        if (!props.value(QStringLiteral("stateMap")).toArray().isEmpty() ||
            props.value(QStringLiteral("valueFormat")).toString() == QStringLiteral("编码与状态") || // i18n: value
            props.value(QStringLiteral("bitOffset")).toInt(0) != 0 ||
            props.value(QStringLiteral("maskHighBits")).toBool(false) ||
            props.value(QStringLiteral("activeLevel")).toString() == QStringLiteral("低电平有效") || // i18n: value
            props.value(QStringLiteral("segmentMode")).toString() == QStringLiteral("十六进制数字(0-F)") || // i18n: value
            usesIndustrialPointInputs(type, props) ||
            !props.value(QStringLiteral("voltagePoint")).toString().isEmpty() ||
            !props.value(QStringLiteral("currentPoint")).toString().isEmpty() ||
            !props.value(QStringLiteral("modePoint")).toString().isEmpty() ||
            !props.value(QStringLiteral("cellPoints")).toArray().isEmpty() ||
            props.value(QStringLiteral("cellUnit")).toString() == QLatin1String("mV") ||
            (type == u"BmsCellMatrix" && props.value(QStringLiteral("showLimits")).toBool(false)) ||
            (!props.value(QStringLiteral("graphicRotation")).toString().isEmpty() &&
             props.value(QStringLiteral("graphicRotation")).toString() != QStringLiteral("0°")) ||
            props.value(QStringLiteral("graphicMirror")).toBool(false) ||
            props.value(QStringLiteral("colorConvention")).toString() == QStringLiteral("电力继保(红合/绿分)") || // i18n: value
            !props.value(QStringLiteral("mediumColor")).toString().trimmed().isEmpty() ||
            (props.contains(QStringLiteral("animate")) && !props.value(QStringLiteral("animate")).toBool(true)) ||
            props.value(QStringLiteral("blinkActive")).toBool(false))
            return false;
        if (type == u"RealtimeChart") {
            const auto xAxisMode = props.value(QStringLiteral("xAxisMode")).toString();
            if (!xAxisMode.isEmpty() && xAxisMode != QStringLiteral("采样序号")) // i18n: value
                return false;
        }
        const int curves = isTimingChart(type) ? MaxTimingChannels : type == u"RealtimeChart" ? MaxRealtimeCurves : 0;
        for (int i = 0; i < curves; ++i) {
            if (usesPollParameters(chartCurveBinding(props, i)))
                return false;
        }
        return true;
    });
}

bool usesV14Features(const QJsonArray &widgets, const QJsonObject &logic)
{
    if (!logic.value(QStringLiteral("rules")).toArray().isEmpty())
        return true;
    QSet<QString> canCards;
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        if (widget.value(QStringLiteral("type")).toString() == u"CanConfigCard")
            canCards.insert(widget.value(QStringLiteral("id")).toString());
        return true;
    });
    const auto usesCanEndpoint = [&](const QJsonObject &binding) {
        return !binding.value(QStringLiteral("sourceEndpoint")).toString().isEmpty() &&
               (bindingRouteTransport(binding.value(QStringLiteral("parseMode")).toString()) == RouteTransport::Can ||
                canCards.contains(binding.value(QStringLiteral("sourceCardId")).toString()));
    };
    const auto conditional = [](const QJsonObject &fields) {
        return Expression::usesConditional(fields.value(QStringLiteral("expression")).toString());
    };
    for (const auto &point : logic.value(QStringLiteral("points")).toArray()) {
        const auto fields = point.toObject();
        const auto binding = fields.value(QStringLiteral("binding")).toObject();
        if (conditional(fields) || conditional(binding) || hasCanPrefix(binding) || usesCanEndpoint(binding) || usesV14ModbusBinding(binding))
            return true;
    }
    for (const auto &alarm : logic.value(QStringLiteral("alarms")).toArray())
        if (Expression::usesConditional(alarm.toObject().value(QStringLiteral("condition")).toString()))
            return true;
    return !visitWidgets(widgets, [&](const QJsonObject &widget) {
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        const auto type = widget.value(QStringLiteral("type")).toString();
        // A TCP target list already requires 1.4, including lists with a per-target map override.
        if (supportsRouteTransport(type, RouteTransport::Modbus) && !props.value("modbusMapFile").toString().trimmed().isEmpty())
            return false;
        if (type == u"PushButton") {
            const auto bitAction = props.value(QStringLiteral("releaseMbBitAction")).toString();
            if (CommandEncoder::buttonTriggerMode(props) != ButtonTrigger::Click ||
                !props.value(QStringLiteral("releaseCommand")).toString().trimmed().isEmpty() ||
                (!bitAction.isEmpty() && bitAction != QStringLiteral("复位"))) // i18n: value
                return false;
        }
        if (type == u"ToggleSwitch") {
            const auto style = props.value(QStringLiteral("switchStyle")).toString();
            if (style == QStringLiteral("自锁按钮") || style == QStringLiteral("胶囊自锁") || // i18n: value
                !props.value(QStringLiteral("checkedLabel")).toString().trimmed().isEmpty())
                return false;
        }
        const auto usesExtendedCanBits = [&](const QJsonObject &binding) {
            return hasCanPrefix(binding) || usesCanEndpoint(binding) ||
                   (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::CanSignal &&
                   (binding.value(QStringLiteral("canStartBit")).toInt() > 511 ||
                    binding.value(QStringLiteral("canBitLength")).toInt() > 64 ||
                    !binding.value(QStringLiteral("canValueType")).toString().isEmpty()));
        };
        const QString transport = props.value(QStringLiteral("canTransport")).toString();
        const auto binding = widget.value(QStringLiteral("binding")).toObject();
        if ((type == u"CanConfigCard" && ((!transport.isEmpty() && transport != CanTransportMode::Off) ||
                                        !props.value(QStringLiteral("canChannels")).toArray().isEmpty())) ||
            (!props.value(QStringLiteral("sourceEndpoint")).toString().isEmpty() &&
             (type == u"CanMonitor" || canCards.contains(props.value(QStringLiteral("sourceCardId")).toString()))) ||
            (!props.value(QStringLiteral("commandEndpoint")).toString().isEmpty() &&
             (props.value(QStringLiteral("commandMode")).toString() == u"CAN" ||
              canCards.contains(props.value(QStringLiteral("commandTargetId")).toString()))) ||
            conditional(binding) || usesExtendedCanBits(binding) || usesV14ModbusBinding(binding))
            return false;
        if (props.value(QStringLiteral("commandMode")).toString() == u"Modbus") {
            if (usesV14ModbusFields(props))
                return false;
            const auto order = props.value(QStringLiteral("mbRegOrder")).toString();
            for (const auto &row : modbusRegisterInputs(props)) {
                if (isV14ModbusTypeOrOrder(row.toObject().value(QStringLiteral("dataType")).toString(), order))
                    return false;
            }
        }
        const int limit = isTimingChart(type) ? MaxTimingChannels : type == u"RealtimeChart" ? MaxRealtimeCurves : 0;
        for (int i = 0; i < limit; ++i) {
            const auto curve = chartCurveBinding(props, i);
            if (conditional(curve) || usesExtendedCanBits(curve) || usesV14ModbusBinding(curve))
                return false;
        }
        return props.value(QStringLiteral("colorRanges")).toArray().isEmpty() &&
               props.value(QStringLiteral("enumTable")).toString().isEmpty() &&
               !props.value(QStringLiteral("waitForReply")).toBool() &&
               props.value(QStringLiteral("replyCanId")).toString().trimmed().isEmpty() &&
               !(type == u"LEDIndicator" && usesMultiStateLed(props)) &&
               !(type == u"TcpConfigCard" && !props.value(QStringLiteral("tcpTargets")).toArray().isEmpty());
    });
}

bool usesV13Features(const QJsonArray &widgets)
{
    const auto versionedBinding = [](const QJsonObject &binding) {
        const QString mode = binding.value(QStringLiteral("parseMode")).toString();
        return mode == ParseMode::DataPoint || mode == ParseMode::CanField ||
               (mode == ParseMode::Modbus &&
                binding.value(QStringLiteral("mbBit")).toInt(CommandEncoder::WholeRegister) >= 0);
    };
    bool used = false;
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        if (!FrameTemplates::receiveIds(props).isEmpty() ||
            !FrameTemplates::sendIds(props).isEmpty() ||
            props.value(FrameTemplates::SendFieldsEnabled).toBool() ||
            !props.value(FrameTemplates::SendBindings).toArray().isEmpty() ||
            !props.value(FrameTemplates::SendValueField).toString().isEmpty()) {
            used = true;
            return false;
        }
        const QString type = widget.value(QStringLiteral("type")).toString();
        used |= type.startsWith(QLatin1String("Alarm")) ||
                (isTimingChart(type) && TimingSource::usesChannels(props)) ||
                versionedBinding(widget.value(QStringLiteral("binding")).toObject()) ||
                usesModbusBitWrite(type, props) ||
                props.value(QStringLiteral("displayFormat")).toString() == QStringLiteral("枚举") || // i18n: value
                (type == QLatin1String("SpinBox") &&
                 props.value(QStringLiteral("numberMode")).toString() == QStringLiteral("小数")) || // i18n: value
                (type == QLatin1String("LineEdit") &&
                 (props.value(QStringLiteral("inputOnly")).toBool() ||
                  !props.value(QStringLiteral("title")).toString().trimmed().isEmpty())) ||
                (type == QLatin1String("PushButton") &&
                 (!props.value(QStringLiteral("commandInputs")).toArray().isEmpty() ||
                  !props.value(QStringLiteral("mbWriteInputs")).toArray().isEmpty() ||
                  !props.value(QStringLiteral("s7InputId")).toString().isEmpty() ||
                  !props.value(QStringLiteral("mbInputId")).toString().isEmpty())) ||
                !props.value(QStringLiteral("txFrame")).toObject().isEmpty() ||
                (type == QLatin1String("DataSendCard") && ManualCommand::hasFraming(props)) ||
                CommandEncoder::periodicSendInterval(props) > 0 ||
                props.value(QStringLiteral("chargeColors")).toBool() ||
                (props.value(QStringLiteral("autoSave")).toBool() && props.contains(QStringLiteral("autoSaveRows"))) ||
                props.value(QStringLiteral("confirmBeforeSend")).toBool() ||
                props.value(QStringLiteral("autoRecover")).toBool();
        const int limit = isTimingChart(type) ? MaxTimingChannels : type == QLatin1String("RealtimeChart") ? MaxRealtimeCurves : 0;
        for (int i = 0; i < limit; ++i)
            used |= versionedBinding(chartCurveBinding(props, i));
        return true;
    });
    return used;
}

bool hasNewCanConfiguration(const QJsonArray &widgets)
{
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        if (widget.value(QStringLiteral("type")).toString() != QLatin1String("CanConfigCard"))
            return true;
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        const QString sample = props.value(QStringLiteral("zlgSamplePoint")).toString();
        return props.value(QStringLiteral("canTxInitialState")).toString().trimmed().isEmpty() &&
               props.value(QStringLiteral("zlgCustomTiming")).toString().trimmed().isEmpty() &&
               (sample.isEmpty() || sample == QStringLiteral("设备标准")); // i18n: value
    });
}

bool usesStructuredRows(const QJsonArray &widgets)
{
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        return !(type == QLatin1String("ComboBox") && props.value(QStringLiteral("options")).isArray()) &&
               !(type == QLatin1String("DataTable") && props.value(QStringLiteral("recordColumns")).isArray());
    });
}

// Before UIDP 1.2 the card IDs below belonged to S7 only, even if the old editor
// kept the fields after a mode change. Keep references to other connection types
// so a new route declared with the wrong file version is still rejected.
QJsonArray migrateOldS7Fields(const QJsonArray &widgets, const QSet<QString> &otherCards)
{
    auto migrated = widgets;
    const auto removeUnusedS7 = [&otherCards](QJsonObject &object, const QString &modeKey, const QString &idKey) {
        if (object.value(modeKey).toString() != QLatin1String("S7") &&
            !otherCards.contains(object.value(idKey).toString()))
            object.remove(idKey);
    };
    for (qsizetype i = 0; i < widgets.size(); ++i) {
        auto widget = widgets.at(i).toObject();
        const QString type = widget.value(QStringLiteral("type")).toString();
        auto props = widget.value(QStringLiteral("properties")).toObject();
        if (widget.value(QStringLiteral("binding")).isObject()) {
            auto binding = widget.value(QStringLiteral("binding")).toObject();
            removeUnusedS7(binding, QStringLiteral("parseMode"), QStringLiteral("sourceCardId"));
            widget.insert(QStringLiteral("binding"), binding);
        }
        removeUnusedS7(props, QStringLiteral("commandMode"), QStringLiteral("commandTargetId"));
        if (type == QLatin1String("RealtimeChart") || isTimingChart(type)) {
            const int limit = isTimingChart(type) ? MaxTimingChannels : MaxRealtimeCurves;
            for (int curve = 0; curve < limit; ++curve) {
                const QString prefix = QStringLiteral("_curve_%1_").arg(curve);
                removeUnusedS7(props, prefix + QStringLiteral("parseMode"), prefix + QStringLiteral("sourceCardId"));
            }
        }
        if (props != widget.value(QStringLiteral("properties")).toObject())
            widget.insert(QStringLiteral("properties"), props);
        if (widget.value(QStringLiteral("children")).isArray())
            widget.insert(QStringLiteral("children"),
                          migrateOldS7Fields(widget.value(QStringLiteral("children")).toArray(), otherCards));
        migrated[i] = widget;
    }
    return migrated;
}

// Routing is a format capability: an older runtime must reject it instead of silently broadcasting.
bool usesRouting(const QJsonArray &widgets)
{
    const auto routed = [](const QJsonObject &object, const QString &mode, const QString &id, const QString &endpoint) {
        // The connection ID is already part of the S7 format. Endpoints were introduced with routing.
        return !object.value(endpoint).toString().isEmpty() ||
               (object.value(mode).toString() != QLatin1String("S7") && !object.value(id).toString().isEmpty());
    };
    return !visitWidgets(widgets, [&](const QJsonObject &widget) {
        const auto binding = widget.value(QStringLiteral("binding")).toObject();
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        if (routed(binding, QStringLiteral("parseMode"), QStringLiteral("sourceCardId"), QStringLiteral("sourceEndpoint")) ||
            !props.value(QStringLiteral("sourceCardId")).toString().isEmpty() ||
            !props.value(QStringLiteral("sourceEndpoint")).toString().isEmpty() ||
            props.value(QStringLiteral("autoSave")).toBool() ||
            routed(props, QStringLiteral("commandMode"), QStringLiteral("commandTargetId"), QStringLiteral("commandEndpoint")))
            return false;
        const auto type = widget.value(QStringLiteral("type")).toString();
        const int limit = isTimingChart(type) ? MaxTimingChannels : type == QLatin1String("RealtimeChart") ? MaxRealtimeCurves : 0;
        for (int i = 0; i < limit; ++i) {
            const QString prefix = QStringLiteral("_curve_%1_").arg(i);
            if (routed(props, prefix + QStringLiteral("parseMode"), prefix + QStringLiteral("sourceCardId"),
                       prefix + QStringLiteral("sourceEndpoint")))
                return false;
        }
        return true;
    });
}

bool routeCardSupports(const QJsonObject &widget, const RouteFilter &filter, bool needsEndpoint,
                       const QString &projectParser)
{
    const QString type = widget.value(QStringLiteral("type")).toString();
    const auto transport = filter.transport;
    if (!supportsRouteTransport(type, transport) || (needsEndpoint && !supportsRouteEndpoint(type)))
        return false;
    if (transport != RouteTransport::ModbusSlave && transport != RouteTransport::Modbus)
        return true;
    const auto props = widget.value(QStringLiteral("properties")).toObject();
    const QString parser = LinkParser::effectiveType(props.value(QStringLiteral("defaultParser")).toString(), projectParser);
    if (!FrameTemplates::receiveIds(props).isEmpty() || !isModbusParser(parser))
        return false;
    const bool local = supportsRouteTransport(type, RouteTransport::ModbusSlave) &&
        LinkParser::supportsModbusSlave(parser) &&
        props.value(QStringLiteral("modbusRole")).toString() == QStringLiteral("从站"); // i18n: value
    if (transport == RouteTransport::ModbusSlave)
        return local;
    const int slave = std::clamp(props.value(QStringLiteral("modbusSlave")).toInt(1), 1, 247);
    return !local || (!needsEndpoint && (!filter.modbus || filter.modbus->acceptsLocalSlave(slave)));
}

bool validateRoutes(const QJsonArray &widgets, const QString &projectParser, const QJsonObject &logic,
                    QString *error, bool allowExternal, bool checkSendTargets)
{
    QHash<QString, QJsonObject> cards;
    QHash<QString, QString> inputs;
    bool hasCanChannels = false;
    const auto projectPoints = dataPointNames(logic);
    const auto parameters = dataPointNames(logic, true);
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        if (isConnectionCard(type))
            cards.insert(widget.value(QStringLiteral("id")).toString(), widget);
        if (type == u"CanConfigCard" &&
            !widget.value(QStringLiteral("properties")).toObject().value(QStringLiteral("canChannels")).toArray().isEmpty())
            hasCanChannels = true;
        if (type == u"LineEdit" || type == u"ComboBox")
            inputs.insert(widget.value(QStringLiteral("id")).toString(), type);
        return true;
    });
    const auto check = [&](const QJsonObject &object, const QString &idKey, const QString &endpointKey,
                           RouteTransport transport) {
        for (const auto &key : {idKey, endpointKey}) {
            const auto value = object.value(key);
            if (!value.isUndefined() && !value.isString())
                return fail(error, QCoreApplication::translate("fhmi", "连接和子通道必须是文本"));
        }
        const bool hasEndpoint = !object.value(endpointKey).toString().isEmpty();
        if (hasEndpoint && !allowsRouteEndpoint(transport))
            return fail(error, QCoreApplication::translate("fhmi", "当前模式不支持子通道"));
        const QString id = object.value(idKey).toString();
        if (id == DataRoute::Broadcast && transport != RouteTransport::S7 && transport != RouteTransport::OpcUa &&
            transport != RouteTransport::Mc && transport != RouteTransport::Scpi &&
            transport != RouteTransport::Plugin && transport != RouteTransport::Ads &&
            transport != RouteTransport::ModbusSlave)
            return true;
        if (id.isEmpty() || (allowExternal && !cards.contains(id)))
            return true;
        const auto card = cards.constFind(id);
        if (card == cards.constEnd())
            return fail(error, QCoreApplication::translate("fhmi", "连接引用不存在：%1").arg(id));
        const auto allowed = transport == RouteTransport::Modbus ? RouteTransport::Bytes : transport;
        if (!routeCardSupports(*card, allowed, hasEndpoint, projectParser)) {
            if (transport == RouteTransport::Modbus)
                return fail(error, QCoreApplication::translate("fhmi", "连接 %1 未启用 Modbus 解析").arg(id));
            return fail(error, QCoreApplication::translate("fhmi", "连接 %1 与收发模式不匹配").arg(id));
        }
        return true;
    };
    const auto checkCanRoute = [&](RouteTransport transport, const QString &id, const QString &endpoint, RoutePurpose purpose) {
        if (allowExternal && (id.isEmpty() || !cards.contains(id)))
            return true;
        const bool canCard = cards.value(id).value(QStringLiteral("type")).toString() == u"CanConfigCard";
        const bool automaticCan = id.isEmpty() && transport == RouteTransport::Can &&
                                  (!endpoint.isEmpty() || (purpose != RoutePurpose::Observe && hasCanChannels));
        return (!canCard && !automaticCan) ||
               resolveProjectRoute(widgets, projectParser, transport, {id, endpoint}, purpose, error).has_value();
    };
    const auto checkParameter = [&](const QString &owner, const QString &name, bool period = false) {
        if (allowExternal || !checkSendTargets || name.isEmpty())
            return true;
        const auto problem = localControlParameterProblem(findDataPoint(logic, name), name, period);
        return problem.isEmpty() || fail(error, owner + QStringLiteral(" · ") + problem);
    };
    const auto checkBinding = [&](const QJsonObject &object, QStringView mode, const QString &owner) {
        if (mode == ParseMode::Modbus &&
            (!checkParameter(owner, object.value(ModbusPoll::EnableParameter).toString()) ||
             !checkParameter(owner, object.value(ModbusPoll::PeriodParameter).toString(), true)))
            return false;
        const auto transport = bindingRouteTransport(mode);
        const auto id = object.value(QStringLiteral("sourceCardId")).toString();
        const auto endpoint = object.value(QStringLiteral("sourceEndpoint")).toString();
        if (!check(object, QStringLiteral("sourceCardId"), QStringLiteral("sourceEndpoint"), transport) ||
            !checkCanRoute(transport, id, endpoint, RoutePurpose::Binding))
            return false;
        return transport != RouteTransport::Modbus || allowExternal || !checkSendTargets ||
               resolveProjectRoute(widgets, projectParser, transport, {id, endpoint}, RoutePurpose::Binding, error,
                                   ModbusParserChoice::OnConnect).has_value();
    };
    return visitWidgets(widgets, [&](const QJsonObject &widget) {
        const auto binding = widget.value(QStringLiteral("binding")).toObject();
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        const QString type = widget.value(QStringLiteral("type")).toString();
        const auto owner = widget.value(QStringLiteral("id")).toString();
        if (type == u"ToggleSwitch" && !widgetSendsCommands(type, props))
            return checkParameter(owner, props.value(QStringLiteral("parameterName")).toString());
        const QString receiveMode = binding.value(QStringLiteral("parseMode")).toString();
        if (!(isTimingChart(type) && TimingSource::usesChannels(props)) &&
            !(type == u"Timer" && props.value(QStringLiteral("timerMode")).toString(TimerMode::Countdown) != TimerMode::ExternalRemaining) &&
            receiveMode != ParseMode::DataPoint && BindingEntry::fromWidget(widget) &&
            !checkBinding(binding, receiveMode, owner))
            return false;
        const auto observeTransport = widgetReceiveTransport(type);
        if (!check(props, QStringLiteral("sourceCardId"), QStringLiteral("sourceEndpoint"), observeTransport) ||
            !checkCanRoute(observeTransport, props.value(QStringLiteral("sourceCardId")).toString(),
                           props.value(QStringLiteral("sourceEndpoint")).toString(), RoutePurpose::Observe))
            return false;
        const QString sendMode = props.value(QStringLiteral("commandMode")).toString();
        if (widgetSendsCommands(type, props)) {
            auto command = props;
            const auto point = props.value(writePointKey(sendMode)).toString();
            const bool referenced = !point.isEmpty();
            if (referenced && checkSendTargets && !allowExternal) {
                QString problem;
                const auto resolved = resolvePointWrite(props, logic, widgets, projectParser, &problem, type,
                                                        ModbusParserChoice::OnConnect);
                if (resolved && sendMode == ParseMode::S7) {
                    const auto s7 = S7::point(resolved->value(QStringLiteral("s7Command")).toObject(), &problem);
                    if (s7)
                        problem = S7::writeValueProblem(*resolved, s7->type, type);
                } else if (resolved && sendMode == ParseMode::OpcUa) {
                    const auto ua = OpcUa::point(resolved->value(QStringLiteral("opcuaCommand")).toObject(), &problem);
                    if (ua)
                        problem = OpcUa::writeValueProblem(*resolved, ua->dataType, type);
                } else if (resolved && sendMode == ParseMode::Mc) {
                    const auto mc = Mc::point(resolved->value(QStringLiteral("mcCommand")).toObject(), &problem);
                    if (mc)
                        problem = Mc::writeValueProblem(*resolved, *mc, type);
                } else if (resolved && sendMode == ParseMode::Scpi) {
                    auto scpiObj = resolved->value(QStringLiteral("scpiCommand")).toObject();
                    if (!scpiObj.contains(QStringLiteral("access")))
                        scpiObj.insert(QStringLiteral("access"), QStringLiteral("W"));
                    const auto scpi = Scpi::point(scpiObj, &problem);
                    if (scpi)
                        problem = Scpi::writeValueProblem(*resolved, *scpi, type);
                } else if (resolved && sendMode == ParseMode::Plugin) {
                    const auto plugin = SidecarPlugin::point(resolved->value(QStringLiteral("pluginCommand")).toObject(), &problem);
                    if (plugin)
                        problem = SidecarPlugin::writeValueProblem(*resolved, plugin->dataType, type);
                } else if (resolved && sendMode == ParseMode::Ads) {
                    const auto ads = Ads::point(resolved->value(QStringLiteral("adsCommand")).toObject(), &problem);
                    if (ads)
                        problem = Ads::writeValueProblem(*resolved, *ads, type);
                }
                if (!resolved || !problem.isEmpty())
                    return fail(error, QCoreApplication::translate("fhmi", "%1 · %2").arg(
                        widget.value(QStringLiteral("id")).toString(), problem));
                command = *resolved;
            }
            const auto filter = CommandEncoder::sendRouteFilter(command, type);
            // Older manual send cards accepted a CAN destination before the data format was a property.
            const bool oldManualCard = !checkSendTargets && type == QLatin1String("DataSendCard") &&
                !props.contains(QStringLiteral("commandMode"));
            if ((!referenced || (checkSendTargets && !allowExternal)) &&
                !check(command, QStringLiteral("commandTargetId"), QStringLiteral("commandEndpoint"),
                       oldManualCard ? RouteTransport::Any : filter.transport))
                return false;
            const QString target = command.value(QStringLiteral("commandTargetId")).toString();
            if (!referenced && !checkCanRoute(oldManualCard ? RouteTransport::Any : filter.transport, target,
                                             command.value(QStringLiteral("commandEndpoint")).toString(), RoutePurpose::Send))
                return false;
            if (checkSendTargets && !allowExternal && (filter.modbus || (target.isEmpty() && type == u"PushButton"))) {
                const auto authored = referenced || CommandEncoder::usesFrameFields(props) || CommandEncoder::usesFrameSequence(props) ||
                    !CommandEncoder::commandInputIds(props).isEmpty() || sendMode == QLatin1String("Modbus") ||
                    (sendMode == QLatin1String("S7") &&
                     !props.value(QStringLiteral("s7Command")).toObject().value(QStringLiteral("address")).toString().isEmpty()) ||
                    (sendMode == ParseMode::OpcUa &&
                     !props.value(QStringLiteral("opcuaCommand")).toObject().value(QStringLiteral("nodeId")).toString().isEmpty()) ||
                    (sendMode == ParseMode::Mc &&
                     !props.value(QStringLiteral("mcCommand")).toObject().value(QStringLiteral("address")).toString().isEmpty()) ||
                    (sendMode == ParseMode::Scpi &&
                     (!props.value(QStringLiteral("scpiCommand")).toObject().value(QStringLiteral("writeTemplate")).toString().isEmpty() ||
                      !props.value(QStringLiteral("scpiCommand")).toObject().value(QStringLiteral("command")).toString().isEmpty())) ||
                    (sendMode == ParseMode::Plugin &&
                     !props.value(QStringLiteral("pluginCommand")).toObject().value(QStringLiteral("address")).toString().isEmpty()) ||
                    (sendMode == ParseMode::Ads &&
                     !props.value(QStringLiteral("adsCommand")).toObject().value(QStringLiteral("address")).toString().isEmpty()) ||
                    !props.value(QStringLiteral("command")).toString().trimmed().isEmpty() ||
                    !props.value(QStringLiteral("releaseCommand")).toString().trimmed().isEmpty();
                if (authored) {
                    QString problem;
                    if (!resolveProjectRoute(widgets, projectParser, filter,
                                             {target, command.value(QStringLiteral("commandEndpoint")).toString()},
                                             RoutePurpose::Send, &problem, ModbusParserChoice::OnConnect))
                        return fail(error, QCoreApplication::translate("fhmi", "%1 · %2").arg(
                            widget.value(QStringLiteral("id")).toString(), problem));
                }
            }
        }
        if (!allowExternal && type == QLatin1String("PushButton")) {
            const auto entries = CommandEncoder::commandInputIds(props);
            for (qsizetype row = 0; row < entries.size(); ++row) {
                const QString &id = entries.at(row);
                const auto point = pointNameForInput(id);
                if (checkSendTargets && isLegacyPointInput(id) && inputs.value(id) == u"LineEdit")
                    return fail(error, QCoreApplication::translate("fhmi", "%1 的发送来源 %2 有歧义，请重新选择")
                                          .arg(widget.value(QStringLiteral("id")).toString(), id));
                if (point.isEmpty() ? !inputs.contains(widgetIdForInput(id)) : !projectPoints.contains(point))
                    return fail(error, QCoreApplication::translate("fhmi", "%1 的发送配置第 %2 行来源不存在：%3")
                                          .arg(widget.value(QStringLiteral("id")).toString()).arg(row + 1)
                                          .arg(point.isEmpty() ? id : point));
            }
        }
        if (!allowExternal && type == QLatin1String("LineEdit")) {
            const auto parameter = props.value(QStringLiteral("parameterName")).toString();
            if (!parameter.isEmpty() && !parameters.contains(parameter))
                return fail(error, QCoreApplication::translate("fhmi", "工程参数不存在：%1").arg(parameter));
        }
        if (!allowExternal && type == QLatin1String("Timer")) {
            const QString timerMode = props.value(QStringLiteral("timerMode")).toString(TimerMode::Countdown);
            const bool usesDuration = timerMode == TimerMode::Countdown || timerMode == TimerMode::CountUp;
            const bool usesControl = timerMode != TimerMode::ExternalRemaining;
            if (usesDuration) {
                const QString durationPt = props.value(QStringLiteral("durationPoint")).toString().trimmed();
                if (!durationPt.isEmpty() && !projectPoints.contains(durationPt))
                    return fail(error, QCoreApplication::translate("fhmi", "%1 绑定的数据点不存在：%2").arg(owner, durationPt));
            }
            if (usesControl) {
                for (const auto *field : {"triggerPoint", "resetPoint"}) {
                    const QString pt = props.value(QLatin1String(field)).toString().trimmed();
                    if (!pt.isEmpty() && !projectPoints.contains(pt))
                        return fail(error, QCoreApplication::translate("fhmi", "%1 绑定的数据点不存在：%2").arg(owner, pt));
                }
            }
        }
        if (!allowExternal && type == QLatin1String("DataTable") &&
            props.value(QStringLiteral("recordSource")).toString() == QLatin1String("points")) {
            const auto trigger = props.value(QStringLiteral("recordTriggerPoint")).toString();
            if (!trigger.isEmpty() && !projectPoints.contains(trigger))
                return fail(error, QCoreApplication::translate("fhmi", "记录触发点不存在：%1").arg(trigger));
            for (const auto &entry : props.value(QStringLiteral("recordColumns")).toArray()) {
                const auto field = entry.toObject().value(QStringLiteral("field")).toString();
                if (!field.isEmpty() && field != QLatin1String("@time") && !projectPoints.contains(field))
                    return fail(error, QCoreApplication::translate("fhmi", "记录数据点不存在：%1").arg(field));
            }
        }
        if (usesChartSeries(type, props) && (checkSendTargets || !isTimingChart(type))) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                const auto curve = chartCurveBinding(props, i);
                const QString mode = curve.value(QStringLiteral("parseMode")).toString();
                const QJsonObject source{{QStringLiteral("type"), type}, {QStringLiteral("binding"), curve}};
                if (mode != ParseMode::DataPoint && BindingEntry::fromWidget(source) &&
                    !checkBinding(curve, mode, QCoreApplication::translate("fhmi", "%1 的曲线 %2").arg(owner).arg(i + 1)))
                    return false;
            }
        }
        return true;
    });
}

} // namespace

int chartCurveCount(QStringView type, const QJsonObject &properties)
{
    const int limit = isTimingChart(type) ? MaxTimingChannels : MaxRealtimeCurves;
    return std::clamp(properties.value(QStringLiteral("curveCount")).toInt(1), 1, limit);
}

QList<ProjectIssue> widgetProtocolIssues(const QJsonObject &item, const Project &project)
{
    const auto type = item.value(QStringLiteral("type")).toString();
    const auto id = item.value(QStringLiteral("id")).toString();
    const auto props = item.value(QStringLiteral("properties")).toObject();
    QList<ProjectIssue> result;
    const auto add = [&](const QString &code, const QString &slot, const QString &problem, const QString &target = {}) {
        if (!problem.isEmpty())
            result.append({code, ProjectOwnerKind::Widget, id, slot, target, problem});
    };
    const auto tr = [](const char *message) { return QCoreApplication::translate("fhmi", message); };
    if (props.contains(QStringLiteral("requiredRole"))) {
        const QJsonValue roleVal = props.value(QStringLiteral("requiredRole"));
        static const QStringList roles = {QString(), QStringLiteral("operator"), QStringLiteral("engineer"),
                                          QStringLiteral("admin")};
        if (!roleVal.isString() || !roles.contains(roleVal.toString())) {
            add("widget.requiredRole", "requiredRole",
                tr("控件 %1 的 requiredRole 只能是留空、operator、engineer 或 admin").arg(id));
        }
    }
    if (props.value(QStringLiteral("commandMode")).toString() == u"HEX") {
        visitSendExpressions(props, [&](const QString &field, const QJsonValue &expression) {
            add("widget.sendExpression", field, CommandEncoder::valueExpressionProblem(expression));
            return true;
        });
    }
    if (type == u"ToggleSwitch") {
        const auto parameter = props.value(QStringLiteral("parameterName"));
        if (!parameter.isUndefined() && !parameter.isString())
            add("widget.parameter", "parameterName", tr("%1 的字段 %2 类型错误").arg(id, QStringLiteral("parameterName")));
        if (!widgetSendsCommands(type, props))
            return result;
    }
    if (type == u"RotaryEncoder") {
        const auto ppr = props.value(QStringLiteral("pulsesPerTurn"));
        if (!ppr.isUndefined() && (!isStrictInt(ppr) || ppr.toDouble() < 1 || ppr.toDouble() > 9007199254740991.0))
            add("widget.pulsesPerTurn", "pulsesPerTurn", tr("每圈脉冲必须是正的安全整数"));
    }
    if (type == u"PushButton") {
        QString problem;
        if (!validateChoice(props, QStringLiteral("triggerMode"), ButtonTrigger::options(), id, &problem))
            add("widget.triggerMode", "triggerMode", problem);
        if (!validateChoice(props, QStringLiteral("releaseMbBitAction"), CommandEncoder::bitActions(), id, &problem))
            add("widget.releaseBitAction", "releaseMbBitAction", problem);
    }
    if (type == u"CanConfigCard") {
        const auto address = props.value(QStringLiteral("canLocalAddress"));
        if (!address.isUndefined() && !address.isString())
            add("widget.canAddress", "canLocalAddress", tr("本地节点地址必须是十六进制文本"));
        QString problem;
        const auto local = J1939::parseNodeAddress(address.toString(), &problem);
        if (!problem.isEmpty()) {
            add("widget.canAddress", "canLocalAddress", tr("%1 · %2").arg(id, problem));
        } else if (props.value(QStringLiteral("canTransport")).toString() == CanTransportMode::IsoTp) {
            const auto pairs = props.value(QStringLiteral("canIsoTpPairs")).toString(IsoTp::DefaultPairs);
            if (const auto rules = IsoTp::Rules::parse(pairs, &problem))
                problem = rules->configurationProblem(props.value(QStringLiteral("canIsoTpRole")).toString(IsoTpRole::Tester),
                                                      local, props.value(QStringLiteral("listenOnly")).toBool());
            if (!problem.isEmpty())
                add("widget.isoTp", "canIsoTpPairs", tr("%1 · %2").arg(id, problem));
        }
    }
    for (const auto &key : {FrameTemplates::ReceiveId, FrameTemplates::SendId}) {
        QString problem;
        if (!validateTemplateReference(props.value(key), project.frameTemplates, id, &problem))
            add("widget.template", key, problem, props.value(key).toString());
    }
    const auto sequence = props.value(FrameTemplates::SendSequence);
    if (!sequence.isUndefined()) {
        if (type != u"PushButton" || !sequence.isArray())
            add("widget.sendSequence", FrameTemplates::SendSequence, tr("多模板混发只能配置在按钮上"));
        const auto frames = sequence.toArray();
        for (qsizetype i = 0; i < frames.size(); ++i) {
            const auto frame = frames.at(i).toObject();
            const auto target = frame.value(FrameTemplates::SendId).toString();
            const auto slot = FrameTemplates::SendSequence + QStringLiteral("[%1].").arg(i);
            const auto entry = FrameTemplates::find(project.frameTemplates, target);
            if (!entry || entry->format.type != u"hex")
                add("widget.template", slot + FrameTemplates::SendId, tr("%1 的混发序列引用了无效的 HEX 模板").arg(id), target);
            if (frame.contains(FrameTemplates::SendBindings) && !frame.value(FrameTemplates::SendBindings).isArray())
                add("widget.frameFields", slot + FrameTemplates::SendBindings, tr("混发模板的字段配置必须是数组"));
        }
    }
    QString problem;
    if (!validateCardParser(item, project, &problem))
        add("widget.parser", props.contains(FrameTemplates::ReceiveIds) ? FrameTemplates::ReceiveIds : QStringLiteral("parserConfig"), problem);
    add("widget.modbus", "properties", modbusConfigurationProblem(item));
    return result;
}

QString modbusConfigurationProblem(const QJsonObject &widget)
{
    QString problem;
    validateModbus(widget, &problem);
    return problem;
}

QList<QPair<QString, QString>> routeConnections(const QJsonArray &widgets, const RouteFilter &filter, bool needsEndpoint,
                                              const QString &projectParser)
{
    QList<QPair<QString, QString>> connections;
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        const QString id = widget.value(QStringLiteral("id")).toString();
        if (!id.isEmpty() && routeCardSupports(widget, filter, needsEndpoint, projectParser))
            connections.append({id, widget.value(QStringLiteral("type")).toString()});
        return true;
    });
    return connections;
}

std::optional<DataRoute> resolveProjectRoute(const QJsonArray &widgets, const QString &projectParser,
                                             const RouteFilter &filter, DataRoute route, RoutePurpose purpose,
                                             QString *error, ModbusParserChoice parserChoice)
{
    const auto tr = [](const char *message) { return QCoreApplication::translate("fhmi", message); };
    const auto reject = [&](const QString &message) -> std::optional<DataRoute> {
        fail(error, message);
        return std::nullopt;
    };
    const auto transport = filter.transport;
    if (!route.endpoint.isEmpty() && !allowsRouteEndpoint(transport))
        return reject(tr("当前模式不支持子通道"));
    if (transport == RouteTransport::S7 && route.connectionId.isEmpty())
        return reject(tr("请选择 S7 连接"));
    if (transport == RouteTransport::OpcUa && route.connectionId.isEmpty())
        return reject(tr("请选择 OPC UA 连接"));
    if (transport == RouteTransport::Mc && route.connectionId.isEmpty())
        return reject(tr("请选择三菱 MC 连接"));
    if (transport == RouteTransport::Scpi && route.connectionId.isEmpty())
        return reject(tr("请选择 SCPI 连接"));
    if (transport == RouteTransport::Plugin && route.connectionId.isEmpty())
        return reject(tr("请选择协议插件连接"));
    if (transport == RouteTransport::Ads && route.connectionId.isEmpty())
        return reject(tr("请选择倍福 ADS 连接"));
    auto matches = routeConnections(widgets, filter, !route.endpoint.isEmpty(), projectParser);
    const bool explicitCard = !route.connectionId.isEmpty() && !route.isBroadcast();
    if (transport == RouteTransport::Modbus && parserChoice == ModbusParserChoice::OnConnect &&
        (explicitCard || matches.isEmpty())) {
        // Existing projects can choose Modbus on the connection card when they connect.
        // Prefer the configured Modbus candidates for automatic routing.
        visitWidgets(widgets, [&](const QJsonObject &card) {
            const auto id = card.value(QStringLiteral("id")).toString();
            if (id.isEmpty() || (explicitCard && id != route.connectionId))
                return true;
            if (routeCardSupports(card, RouteTransport::Bytes, !route.endpoint.isEmpty(), projectParser) &&
                !routeCardSupports(card, RouteTransport::Modbus, false, projectParser))
                matches.append({id, card.value(QStringLiteral("type")).toString()});
            return true;
        });
    }
    if (transport == RouteTransport::Modbus && (route.connectionId.isEmpty() || route.isBroadcast()) &&
        matches.isEmpty() && !widgets.isEmpty())
        return reject(tr("请选择启用 Modbus RTU、ASCII 或 TCP 的连接"));
    if (route.isBroadcast()) {
        if (purpose == RoutePurpose::DataPoint)
            return reject(tr("工程数据点需要唯一来源，可用计算点汇总多路数据"));
        if (transport == RouteTransport::S7 || transport == RouteTransport::OpcUa ||
            transport == RouteTransport::Mc || transport == RouteTransport::Scpi ||
            transport == RouteTransport::Plugin || transport == RouteTransport::Ads)
            return reject(tr("连接 %1 与收发模式不匹配").arg(route.connectionId));
        return route;
    }
    if (route.connectionId.isEmpty()) {
        if (purpose == RoutePurpose::Binding && matches.isEmpty() && !widgets.isEmpty())
            return reject(tr("没有与绑定模式匹配的连接"));
        if (matches.size() > 1)
            return reject(purpose == RoutePurpose::Send ? tr("有多个匹配的发送连接，请选择目标连接或明确启用广播")
                                                       : tr("有多个匹配的来源连接，请明确选择"));
        if (matches.size() == 1)
            route.connectionId = matches.first().first;
    } else if (!std::any_of(matches.cbegin(), matches.cend(), [&](const auto &card) { return card.first == route.connectionId; })) {
        if (widgets.isEmpty())
            return route;
        if (filter.modbus) {
            const auto local = routeConnections(widgets, RouteTransport::ModbusSlave, false, projectParser);
            if (std::any_of(local.cbegin(), local.cend(), [&](const auto &card) { return card.first == route.connectionId; }))
                return reject(tr("本机 Modbus 从站 %1 不匹配此功能码、从站地址或子通道").arg(route.connectionId));
        }
        if (transport == RouteTransport::Modbus)
            return reject(tr("连接 %1 未启用 Modbus 解析").arg(route.connectionId));
        return reject(tr("连接 %1 与收发模式不匹配").arg(route.connectionId));
    }

    QString targetProblem;
    if (!route.connectionId.isEmpty() && transport != RouteTransport::ModbusSlave) {
        visitWidgets(widgets, [&](const QJsonObject &widget) {
            if (widget.value(QStringLiteral("id")).toString() != route.connectionId)
                return true;
            const auto type = widget.value(QStringLiteral("type")).toString();
            const auto props = widget.value(QStringLiteral("properties")).toObject();
            if (type == u"CanConfigCard") {
                const auto channels = configuredCanChannels(props);
                if (channels.isEmpty()) {
                    if (!route.endpoint.isEmpty())
                        targetProblem = tr("CAN 连接 %1 未启用多通道，请清空子通道").arg(route.connectionId);
                } else if (route.endpoint.isEmpty()) {
                    if (purpose != RoutePurpose::Observe) {
                        if (channels.size() == 1)
                            route.endpoint = channels.first().id;
                        else
                            targetProblem = tr("CAN 连接 %1 配置了多个通道，请选择子通道").arg(route.connectionId);
                    }
                } else if (std::none_of(channels.cbegin(), channels.cend(), [&](const CanChannelTarget &channel) {
                               return channel.id == route.endpoint;
                           })) {
                    targetProblem = tr("CAN 连接 %1 中没有子通道 %2").arg(route.connectionId, route.endpoint);
                }
                return false;
            }
            if (type != u"TcpConfigCard")
                return false;
            const auto targets = clientTcpTargets(props);
            if (targets.isEmpty() || (purpose == RoutePurpose::Observe && route.endpoint.isEmpty()) ||
                (transport == RouteTransport::Modbus && route.endpoint.isEmpty() &&
                 routeCardSupports(widget, RouteTransport::ModbusSlave, false, projectParser)))
                return false;
            if (route.endpoint.isEmpty()) {
                if (targets.size() == 1)
                    route.endpoint = targets.first().endpoint();
                else
                    targetProblem = tr("TCP 连接 %1 配置了多台设备，请选择子通道").arg(route.connectionId);
            } else if (std::none_of(targets.cbegin(), targets.cend(), [&](const TcpTarget &target) {
                           return target.endpoint() == route.endpoint;
                       })) {
                targetProblem = tr("TCP 连接 %1 中没有子通道 %2").arg(route.connectionId, route.endpoint);
            }
            return false;
        });
    }
    if (!targetProblem.isEmpty())
        return reject(targetProblem);
    return route;
}

QString modbusRouteDescription(const QJsonObject &card, const Project &project)
{
    const auto tr = [](const char *message) { return QCoreApplication::translate("fhmi", message); };
    const auto props = card.value(QStringLiteral("properties")).toObject();
    const QString parser = project.linkReceiveFormat(props).type;
    if (!isModbusParser(parser))
        return tr("连接时选择 Modbus 解析");
    if (routeCardSupports(card, RouteTransport::ModbusSlave, false, project.parserType()))
        return tr("本机 Modbus 从站表");
    if (parser == QLatin1String("modbus_tcp"))
        return QStringLiteral("Modbus TCP");
    if (parser == QLatin1String("modbus_ascii"))
        return QStringLiteral("Modbus ASCII");
    if (card.value(QStringLiteral("type")).toString() == QLatin1String("TcpConfigCard"))
        return QStringLiteral("Modbus RTU over TCP");
    return QStringLiteral("Modbus RTU");
}

QString automationRuleWidgetProblem(const QJsonObject &rule, const QHash<QString, QJsonObject> &points,
                                    const QHash<QString, QJsonObject> &widgetsById, const QJsonArray &widgets,
                                    const QString &projectParser, const QJsonObject &frameTemplates)
{
    const auto find = [&](const QString &id, QStringView type) {
        const auto found = widgetsById.value(id);
        return found.value(QStringLiteral("type")).toString() == type ? found : QJsonObject{};
    };
    const auto trigger = rule.value(QStringLiteral("trigger")).toString();
    const auto tabId = rule.value(QStringLiteral("tabWidgetId")).toString();
    if (AutomationTrigger::isPage(trigger) || (trigger == AutomationTrigger::Periodic && !tabId.isEmpty())) {
        const auto tab = find(tabId, u"TabWidget");
        if (tab.isEmpty())
            return QCoreApplication::translate("fhmi", "找不到页签控件 %1").arg(tabId);
        const auto names = tabNames(tab.value(QStringLiteral("properties")).toObject().value(QStringLiteral("tabNames")).toString());
        const int index = rule.value(QStringLiteral("tabIndex")).toInt(-1);
        if (index < 0 || index >= names.size())
            return QCoreApplication::translate("fhmi", "控件 %1 的页签序号超出范围").arg(tabId);
    }
    QSet<QString> timerSelfPoints;
    if (trigger == AutomationTrigger::TimerExpired) {
        const QString timerId = rule.value(QStringLiteral("timerWidgetId")).toString().trimmed();
        const auto timer = find(timerId, u"Timer");
        if (timer.isEmpty())
            return QCoreApplication::translate("fhmi", "找不到定时器控件 %1").arg(timerId);
        const auto timerProps = timer.value(QStringLiteral("properties")).toObject();
        const QString timerMode = timerProps.value(QStringLiteral("timerMode")).toString(TimerMode::Countdown);
        if (timerMode != TimerMode::ExternalRemaining) {
            for (const char *field : {"triggerPoint", "resetPoint"}) {
                const QString pt = timerProps.value(QLatin1String(field)).toString().trimmed();
                if (!pt.isEmpty())
                    timerSelfPoints.insert(pt);
            }
        } else {
            const auto binding = timer.value(QStringLiteral("binding")).toObject();
            if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::DataPoint) {
                const QString bindingKey = binding.value(QStringLiteral("key")).toString().trimmed();
                if (!bindingKey.isEmpty())
                    timerSelfPoints.insert(bindingKey);
            }
        }
    }
    for (const auto &entry : rule.value(QStringLiteral("actions")).toArray()) {
        const auto action = entry.toObject();
        const auto kind = action.value(QStringLiteral("kind")).toString();
        const auto target = action.value(QStringLiteral("target")).toString();
        if (kind == AutomationActionKind::TriggerButton) {
            const auto button = find(target, u"PushButton");
            if (button.isEmpty())
                return QCoreApplication::translate("fhmi", "找不到按钮控件 %1").arg(target);
            if (trigger == AutomationTrigger::TimerExpired &&
                CommandEncoder::usesMomentaryRelease(button.value(QStringLiteral("properties")).toObject()))
                return QCoreApplication::translate("fhmi", "定时器到期动作不支持触发“按住点动”按钮 %1").arg(target);
        }
        if ((kind == AutomationActionKind::SetParameter || kind == AutomationActionKind::WritePoint) &&
            timerSelfPoints.contains(target)) {
            return QCoreApplication::translate("fhmi", "定时器到期动作不能直接写回本定时器的控制点或外部时间源：%1").arg(target);
        }
        if (kind == AutomationActionKind::WritePoint) {
            const auto point = points.value(target);
            const auto props = automationWriteProperties(point);
            QString error;
            if (!resolvePointWritePoint(props, point, widgets, projectParser, &error, u"PushButton",
                                        ModbusParserChoice::OnConnect))
                return error;
        }
        if (kind == AutomationActionKind::SendCommand) {
            const QString problem = automationCommandSpecRouteProblem(
                action.value(QStringLiteral("commandSpec")).toObject(), widgets, projectParser, frameTemplates);
            if (!problem.isEmpty())
                return problem;
        }
    }
    return {};
}

QString automationRuleWidgetProblem(const QJsonObject &rule, const QJsonObject &logic, const QJsonArray &widgets,
                                    const QString &projectParser, const QJsonObject &frameTemplates)
{
    QHash<QString, QJsonObject> points;
    for (const auto &entry : logic.value(QStringLiteral("points")).toArray()) {
        const auto point = entry.toObject();
        points.insert(point.value(QStringLiteral("name")).toString(), point);
    }
    QHash<QString, QJsonObject> widgetsById;
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        widgetsById.insert(widget.value(QStringLiteral("id")).toString(), widget);
        return true;
    });
    return automationRuleWidgetProblem(rule, points, widgetsById, widgets, projectParser, frameTemplates);
}

Project::Project()
{
    serial = QJsonObject{
        {QStringLiteral("baudRate"), 115200},
        {QStringLiteral("dataBits"), 8},
        {QStringLiteral("parity"), QStringLiteral("None")},
        {QStringLiteral("stopBits"), 1},
        {QStringLiteral("parser"), QStringLiteral("line")},
        {QStringLiteral("parserConfig"), QJsonObject{{QStringLiteral("separator"), QStringLiteral(",")}}},
    };
}

QStringList Project::requiredFeatures(const QJsonArray &widgets, const QJsonObject &logic,
                                      const QJsonObject &runtimePolicy)
{
    QSet<QString> features;
    if (requiresAccessControlFeature(RuntimePolicy::fromJson(runtimePolicy))) {
        features.insert(QLatin1String(RequiredFeatures::AccessControl));
    }
    if (Mc::usesMc(widgets, logic)) {
        features.insert(QLatin1String(RequiredFeatures::MitsubishiMc));
    }
    if (Scpi::usesScpi(widgets, logic)) {
        features.insert(QLatin1String(RequiredFeatures::Scpi));
    }
    if (SidecarPlugin::usesSidecarPlugin(widgets, logic)) {
        features.insert(QLatin1String(RequiredFeatures::SidecarPlugin));
    }
    if (Ads::usesAds(widgets, logic)) {
        features.insert(QLatin1String(RequiredFeatures::BeckhoffAds));
    }
    if (hasTestSequences(logic)) {
        features.insert(QLatin1String(RequiredFeatures::TestSequencer));
    }
    for (const auto &entry : logic.value(QStringLiteral("rules")).toArray()) {
        const auto rule = entry.toObject();
        if (rule.value(QStringLiteral("trigger")).toString() == AutomationTrigger::TimerExpired) {
            features.insert(QLatin1String(RequiredFeatures::TimerWidget));
        }
        for (const auto &actionVal : rule.value(QStringLiteral("actions")).toArray()) {
            if (actionVal.toObject().value(QStringLiteral("kind")).toString() == AutomationActionKind::SendCommand) {
                features.insert(QLatin1String(RequiredFeatures::AutomationCommand));
            }
        }
    }
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        const auto type = widget.value(QStringLiteral("type")).toString();
        if (!props.value(QStringLiteral("requiredRole")).toString().trimmed().isEmpty()) {
            features.insert(QLatin1String(RequiredFeatures::AccessControl));
        }
        if (type == u"VisionView") {
            features.insert(QLatin1String(RequiredFeatures::VisionView));
        }
        if (type == u"Timer") {
            features.insert(QLatin1String(RequiredFeatures::TimerWidget));
        }
        if (isExtensionPackWidgetType(type)) {
            features.insert(QLatin1String(RequiredFeatures::SvgWidgetPack));
        }
        if (type == u"RealtimeChart") {
            const QString yAxisLayout = props.value(QStringLiteral("yAxisLayout")).toString();
            if (yAxisLayout == QStringLiteral("左右双轴") || yAxisLayout == QStringLiteral("独立分栏")) { // i18n: value
                features.insert(QLatin1String(RequiredFeatures::MultiAxisChart));
            }
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                const QString axisKey = QStringLiteral("_curve_%1_yAxis").arg(i);
                const QString legacyAxisKey = QStringLiteral("_curve_%1_curveYAxis").arg(i);
                if (props.value(axisKey).toString() == QStringLiteral("右轴") || // i18n: value
                    props.value(legacyAxisKey).toString() == QStringLiteral("右轴")) { // i18n: value
                    features.insert(QLatin1String(RequiredFeatures::MultiAxisChart));
                    break;
                }
            }
            if (props.value(QStringLiteral("plotMode")).toString() == QStringLiteral("X-Y 轨迹")) { // i18n: value
                features.insert(QLatin1String(RequiredFeatures::XyPlotChart));
            }
        }
        return true;
    });
    QStringList sorted(features.cbegin(), features.cend());
    sorted.sort();
    return sorted;
}

QString Project::formatVersion(const QJsonArray &widgets, const QJsonObject &logic, const QJsonObject &frameTemplates,
                               const QJsonObject &enumTables, const QJsonObject &runtimePolicy)
{
    if (!requiredFeatures(widgets, logic, runtimePolicy).isEmpty())
        return QStringLiteral("1.6");
    if (usesV15Features(widgets, logic))
        return QStringLiteral("1.5");
    if (!enumTables.isEmpty() || usesV14Features(widgets, logic))
        return QStringLiteral("1.4");
    if (!frameTemplates.isEmpty() || !logic.isEmpty() || usesV13Features(widgets) ||
        hasNewCanConfiguration(widgets) || usesStructuredRows(widgets))
        return QStringLiteral("1.3");
    return usesRouting(widgets) ? QStringLiteral("1.2") : S7::usesS7(widgets) ? QStringLiteral("1.1") : QStringLiteral("1.0");
}

namespace {

const auto SendConfiguration = QStringLiteral("sendConfiguration");
const auto CommandMode = QStringLiteral("commandMode");
const auto RequiresNewSender = QStringLiteral("requiresSendConfiguration");

// UIDP 1.3 readers ignore new properties. Keep the legacy sender inactive when
// the real action depends on a sequence or an inherited address it cannot read.
QJsonArray projectSendConfiguration(QJsonArray widgets, bool saving)
{
    const auto target = QStringLiteral("commandTargetId");
    const auto endpoint = QStringLiteral("commandEndpoint");
    const auto on = QStringLiteral("onCommand");
    const auto off = QStringLiteral("offCommand");
    for (qsizetype index = 0; index < widgets.size(); ++index) {
        auto widget = widgets.at(index).toObject();
        auto props = widget.value(QStringLiteral("properties")).toObject();
        const auto mode = props.value(CommandMode).toString();
        const auto type = widget.value(QStringLiteral("type")).toString();
        const auto pointKey = writePointKey(mode);
        if (saving && widgetSendsCommands(type, props) &&
            (CommandEncoder::usesFrameSequence(props) || usesModbusBitWrite(type, props) ||
             (!pointKey.isEmpty() && !props.value(pointKey).toString().isEmpty()))) {
            QJsonObject configuration;
            for (const auto &key : {CommandMode, target, endpoint, on, off}) {
                if (props.contains(key))
                    configuration.insert(key, props.take(key));
            }
            props.insert(CommandMode, RequiresNewSender);
            if (type == u"ToggleSwitch") {
                // A legacy switch with no command can write through its local slave binding.
                props.insert(on, RequiresNewSender);
                props.insert(off, RequiresNewSender);
            }
            props.insert(SendConfiguration, configuration);
            widget.insert(QStringLiteral("properties"), props);
        } else if (!saving && mode == RequiresNewSender && props.value(SendConfiguration).isObject()) {
            const auto configuration = props.take(SendConfiguration).toObject();
            for (const auto &key : {CommandMode, target, endpoint, on, off}) {
                if (configuration.contains(key))
                    props.insert(key, configuration.value(key));
                else if (key != CommandMode)
                    props.remove(key);
            }
            widget.insert(QStringLiteral("properties"), props);
        }
        const auto children = widget.value(QStringLiteral("children")).toArray();
        if (!children.isEmpty())
            widget.insert(QStringLiteral("children"), projectSendConfiguration(children, saving));
        if (widget != widgets.at(index).toObject())
            widgets[index] = widget;
    }
    return widgets;
}

QJsonObject normalizedGroups(QJsonObject logic)
{
    if (logic.value("dataPointGroups").isArray()) {
        auto groups = logic.value("dataPointGroups").toArray();
        for (auto group : groups)
            if (group.isString())
                group = group.toString().trimmed();
        logic.insert("dataPointGroups", groups);
    }
    const auto original = logic.value(QStringLiteral("points")).toArray();
    auto points = original;
    for (qsizetype i = 0; i < original.size(); ++i) {
        auto point = original.at(i).toObject();
        const auto value = point.value(QStringLiteral("group"));
        if (!value.isString())
            continue; // Leave invalid types visible to the validator.
        const auto group = dataPointGroup(point);
        if (group.isEmpty())
            point.remove(QStringLiteral("group"));
        else if (group != value.toString())
            point.insert(QStringLiteral("group"), group);
        else
            continue;
        points[i] = point;
    }
    if (points != original)
        logic.insert(QStringLiteral("points"), points);
    return logic;
}

QJsonArray stripTransientSecrets(QJsonArray widgets)
{
    for (qsizetype i = 0; i < widgets.size(); ++i) {
        QJsonObject widget = widgets.at(i).toObject();
        bool changed = false;
        const QString type = widget.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("OpcUaConfigCard")) {
            QJsonObject props = widget.value(QStringLiteral("properties")).toObject();
            if (props.contains(QStringLiteral("password"))) {
                props.remove(QStringLiteral("password"));
                widget.insert(QStringLiteral("properties"), props);
                changed = true;
            }
        } else if (type == QLatin1String("MqttConfigCard")) {
            QJsonObject props = widget.value(QStringLiteral("properties")).toObject();
            if (props.contains(QStringLiteral("defaultPassword"))) {
                props.remove(QStringLiteral("defaultPassword"));
                widget.insert(QStringLiteral("properties"), props);
                changed = true;
            }
        }
        const auto childrenVal = widget.value(QStringLiteral("children"));
        if (childrenVal.isArray()) {
            const QJsonArray children = childrenVal.toArray();
            const QJsonArray stripped = stripTransientSecrets(children);
            if (stripped != children) {
                widget.insert(QStringLiteral("children"), stripped);
                changed = true;
            }
        }
        if (changed)
            widgets[i] = widget;
    }
    return widgets;
}

} // namespace

QJsonObject Project::toJson() const
{
    const QStringList features = requiredFeatures(widgets, logic, runtimePolicy);
    QJsonObject document{
        {QStringLiteral("version"), formatVersion(widgets, logic, frameTemplates, enumTables, runtimePolicy)},
        {QStringLiteral("appName"), appName},
        {QStringLiteral("canvas"), QJsonObject{{QStringLiteral("width"), canvasWidth},
                                               {QStringLiteral("height"), canvasHeight},
                                               {QStringLiteral("gridSize"), gridSize}}},
        {QStringLiteral("widgets"), stripTransientSecrets(projectSendConfiguration(widgets, true))},
        {QStringLiteral("serial"), serial},
    };
    if (!features.isEmpty()) {
        QJsonArray featureArray;
        for (const QString &feature : features) {
            featureArray.append(feature);
        }
        document.insert(QStringLiteral("requiredFeatures"), featureArray);
    }
    if (!runtimePolicy.isEmpty() && !RuntimePolicy::fromJson(runtimePolicy).isDefault()) {
        document.insert(QStringLiteral("runtimePolicy"), runtimePolicy);
    }
    if (!logic.isEmpty())
        document.insert(QStringLiteral("logic"), normalizedGroups(logic));
    if (!frameTemplates.isEmpty())
        document.insert(QStringLiteral("frameTemplates"), frameTemplates);
    if (!enumTables.isEmpty())
        document.insert(QStringLiteral("enumTables"), enumTables);
    if (!bitProfiles.isEmpty()) document.insert(QStringLiteral("bitProfiles"), bitProfiles);
    if (!icon.isEmpty()) {
        document.insert(QStringLiteral("icon"), icon);
    }
    return document;
}

namespace {

QJsonArray migrateLegacyInputIds(QJsonArray widgets, const QSet<QString> &inputWidgets, const QSet<QString> &points)
{
    for (qsizetype i = 0; i < widgets.size(); ++i) {
        auto widget = widgets.at(i).toObject();
        if (widget.value(QStringLiteral("type")).toString() == QLatin1String("PushButton")) {
            const auto original = widget.value(QStringLiteral("properties")).toObject();
            auto props = original;
            CommandEncoder::mapInputIds(props, [&](const QString &id) {
                if (!isLegacyPointInput(id))
                    return id;
                const auto name = pointNameForInput(id);
                const bool isPoint = points.contains(name);
                const bool isWidget = inputWidgets.contains(id);
                if (isPoint == isWidget)
                    return id;
                return isPoint ? pointInputId(name) : widgetInputId(id);
            });
            if (props != original)
                widget.insert(QStringLiteral("properties"), props);
        }
        const auto children = widget.value(QStringLiteral("children")).toArray();
        const auto migrated = migrateLegacyInputIds(children, inputWidgets, points);
        if (migrated != children)
            widget.insert(QStringLiteral("children"), migrated);
        if (widget != widgets.at(i).toObject())
            widgets[i] = widget;
    }
    return widgets;
}

enum class ValidationMode { Load, Validate, Editing };

bool prepareProject(QJsonObject &data, QString *error, bool allowExternalReferences, ValidationMode mode)
{
    const bool editing = mode == ValidationMode::Editing;
    const bool checkUniqueRoutes = mode == ValidationMode::Validate;
    if (editing && !fieldsHaveType(data, QJsonValue::String, {"version", "icon"}, QStringLiteral("UIDP"), error))
        return false;
    const QString version = data.value(QStringLiteral("version")).toString(QStringLiteral("1.0"));
    const int minor = formatMinorVersion(version);
    if (minor < 0) {
        return fail(error, QCoreApplication::translate("fhmi", "不支持的项目版本"));
    }
    const QJsonValue requiredFeaturesVal = data.value(QStringLiteral("requiredFeatures"));
    QStringList declaredFeatures;
    if (!requiredFeaturesVal.isUndefined()) {
        if (!requiredFeaturesVal.isArray()) {
            return fail(error, QCoreApplication::translate("fhmi", "requiredFeatures 必须是字符串列表"));
        }
        const QStringList supported = supportedRequiredFeatures();
        for (const QJsonValue &entry : requiredFeaturesVal.toArray()) {
            if (!entry.isString()) {
                return fail(error, QCoreApplication::translate("fhmi", "requiredFeatures 必须是字符串列表"));
            }
            const QString feature = entry.toString();
            if (!supported.contains(feature)) {
                return fail(error, QCoreApplication::translate("fhmi", "当前版本不支持此工程所需的能力：%1").arg(feature));
            }
            declaredFeatures.append(feature);
        }
    }
    const QJsonValue runtimePolicyVal = data.value(QStringLiteral("runtimePolicy"));
    QJsonObject runtimePolicyObj;
    if (!runtimePolicyVal.isUndefined()) {
        if (!runtimePolicyVal.isObject()) {
            return fail(error, QCoreApplication::translate("fhmi", "runtimePolicy 必须是对象"));
        }
        runtimePolicyObj = runtimePolicyVal.toObject();
        if (const QString policyProblem = runtimePolicyProblem(runtimePolicyObj); !policyProblem.isEmpty()) {
            return fail(error, policyProblem);
        }
    }
    const QJsonValue appName = data.value(QStringLiteral("appName"));
    if (!appName.isUndefined() && !appName.isString()) {
        return fail(error, QCoreApplication::translate("fhmi", "应用名称必须是文本"));
    }
    const auto profiles = data.value(QStringLiteral("bitProfiles"));
    if (!profiles.isUndefined() && !profiles.isObject()) return fail(error, QCoreApplication::translate("fhmi", "bitProfiles 必须是对象"));
    const auto problem = bitProfilesProblem(profiles.toObject());
    if (!problem.isEmpty()) return fail(error, problem);
    const QJsonValue canvasValue = data.value(QStringLiteral("canvas"));
    if (!canvasValue.isUndefined() && !canvasValue.isObject()) {
        return fail(error, QCoreApplication::translate("fhmi", "画布配置必须是对象"));
    }
    const QJsonObject canvas = canvasValue.toObject();
    const struct
    {
        const char *name;
        int fallback;
        int limit;
    } limits[] = {{"width", 1200, 9999}, {"height", 800, 9999}, {"gridSize", 10, 1000}};
    for (const auto &limit : limits) {
        const QJsonValue v = canvas.value(QLatin1String(limit.name));
        if (v.isUndefined()) {
            continue;
        }
        if (!isStrictInt(v) || v.toDouble() < 1 || v.toDouble() > limit.limit) {
            return fail(error, QCoreApplication::translate("fhmi", "无效画布参数: %1").arg(QLatin1String(limit.name)));
        }
    }
    const QJsonValue serialValue = data.value(QStringLiteral("serial"));
    if (!serialValue.isUndefined() && !serialValue.isObject()) {
        return fail(error, QCoreApplication::translate("fhmi", "串口配置必须是对象"));
    }
    if (editing && (!fieldsHaveType(serialValue.toObject(), QJsonValue::String, {"parity", "parser"}, QStringLiteral("serial"), error) ||
                    !fieldsHaveType(serialValue.toObject(), QJsonValue::Double, {"baudRate", "dataBits", "stopBits"}, QStringLiteral("serial"), error) ||
                    !fieldsHaveType(serialValue.toObject(), QJsonValue::Object, {"parserConfig"}, QStringLiteral("serial"), error)))
        return false;
    const auto templates = data.value(QStringLiteral("frameTemplates"));
    if (!templates.isUndefined() && !templates.isObject())
        return fail(error, QCoreApplication::translate("fhmi", "帧格式模板列表必须是对象"));
    Project protocol;
    protocol.frameTemplates = templates.toObject();
    protocol.serial = serialValue.toObject();
    const auto templateProblem = FrameTemplates::problem(protocol.frameTemplates);
    if (!templateProblem.isEmpty())
        return fail(error, templateProblem);
    if (!validateTemplateReference(protocol.serial.value(FrameTemplates::ReceiveId), protocol.frameTemplates,
                                   QCoreApplication::translate("fhmi", "工程默认"), error))
        return false;
    const auto projectFormat = protocol.receiveFormat();
    const QString parser = projectFormat.type;
    QString parserError;
    if (!createParser(projectFormat.type, projectFormat.settings, &parserError)) {
        return fail(error, parserError);
    }
    QSet<QString> ids;
    QJsonValue widgetList = data.value(QStringLiteral("widgets"));
    if (editing && !widgetList.isUndefined() && !validateWidgets(widgetList, 0, ids, protocol, error, true))
        return false;
    if (widgetList.isArray())
        widgetList = projectSendConfiguration(widgetList.toArray(), false);
    if (!editing && !widgetList.isUndefined() && !validateWidgets(widgetList, 0, ids, protocol, error))
        return false;
    const bool legacy = minor < 2;
    QSet<QString> otherCards;
    if (legacy) {
        visitWidgets(widgetList.toArray(), [&](const QJsonObject &widget) {
            const QString type = widget.value(QStringLiteral("type")).toString();
            if (isConnectionCard(type) && type != QLatin1String("S7ConfigCard"))
                otherCards.insert(widget.value(QStringLiteral("id")).toString());
            return true;
        });
    }
    auto widgets = legacy ? migrateOldS7Fields(widgetList.toArray(), otherCards) : widgetList.toArray();
    if (S7::usesS7(widgets) && minor < 1)
        return fail(error, QCoreApplication::translate("fhmi", "S7 工程需要使用 1.1 格式"));
    if (usesRouting(widgets) && minor < 2)
        return fail(error, QCoreApplication::translate("fhmi", "多通道配置需要使用 1.2 格式"));
    const auto logic = data.value(QStringLiteral("logic"));
    const auto tablesValue = data.value(QStringLiteral("enumTables"));
    const auto tables = tablesValue.toObject();
    if (!tablesValue.isUndefined() && !tablesValue.isObject())
        return fail(error, QCoreApplication::translate("fhmi", "工程枚举表必须是对象"));
    const QStringList computedFeatures = Project::requiredFeatures(widgets, logic.toObject(), runtimePolicyObj);
    if (minor < 6 && (!computedFeatures.isEmpty() || !declaredFeatures.isEmpty()))
        return fail(error, QCoreApplication::translate("fhmi", "此工程需要使用 UIDP 1.6 格式"));
    if (minor >= 6 && !computedFeatures.isEmpty()) {
        if (requiredFeaturesVal.isUndefined()) {
            return fail(error, QCoreApplication::translate("fhmi", "UIDP 1.6 工程缺少必需的能力声明 requiredFeatures：%1").arg(computedFeatures.join(QStringLiteral(", "))));
        }
        for (const QString &feature : computedFeatures) {
            if (!declaredFeatures.contains(feature)) {
                return fail(error, QCoreApplication::translate("fhmi", "UIDP 1.6 工程的 requiredFeatures 缺少必需能力：%1").arg(feature));
            }
        }
    }
    if (minor < 5 && usesV15Features(widgets, logic.toObject()))
        return fail(error, QCoreApplication::translate("fhmi", "此工程需要使用 UIDP 1.5 格式"));
    if (minor < 4 && (!tables.isEmpty() || usesV14Features(widgets, logic.toObject())))
        return fail(error, QCoreApplication::translate("fhmi", "此工程需要使用 UIDP 1.4 格式"));
    for (auto it = tables.begin(); it != tables.end(); ++it) {
        if (it.key().isEmpty() || it.key() != it.key().trimmed() || !it.value().isString())
            return fail(error, QCoreApplication::translate("fhmi", "枚举表需要有效的名称和映射文本"));
        QString problem;
        parseValueText(it.value().toString(), &problem);
        if (!problem.isEmpty())
            return fail(error, it.key() + QStringLiteral(" · ") + problem);
    }
    if (!logic.isUndefined() && !logic.isObject())
        return fail(error, QCoreApplication::translate("fhmi", "工程数据与报警配置必须是对象"));
    if (minor < 3 && (!logic.toObject().isEmpty() || !protocol.frameTemplates.isEmpty() || usesV13Features(widgets)))
        return fail(error, QCoreApplication::translate("fhmi", "此工程需要使用 UIDP 1.3 格式"));
    if (minor < 3 && hasNewCanConfiguration(widgets))
        return fail(error, QCoreApplication::translate("fhmi", "CAN 发送初值或 ZLG 自定义时序需要使用 1.3 格式"));
    const auto groups = logic.toObject().value("dataPointGroups");
    if (!groups.isUndefined()) {
        if (!groups.isArray())
            return fail(error, QCoreApplication::translate("fhmi", "工程分类名单必须是字符串列表"));
        QSet<QString> seen;
        for (const auto &group : groups.toArray()) {
            const auto name = group.toString().trimmed();
            if (name.isEmpty() || seen.contains(name))
                return fail(error, QCoreApplication::translate("fhmi", "分类名称不能为空或重复"));
            seen.insert(name);
        }
    }
    if (editing) {
        if (!editingLogicStructure(logic.toObject(), error))
            return false;
    } else if (const auto problem = projectLogicProblem(logic.toObject()); !problem.isEmpty()) {
        return fail(error, problem);
    }
    const auto names = dataPointNames(logic.toObject());
    const QSet<QString> pointNames(names.cbegin(), names.cend());
    if (!editing && !allowExternalReferences) {
        for (const auto &entry : logic.toObject().value(QStringLiteral("rules")).toArray()) {
            const auto rule = entry.toObject();
            const auto problem = automationRuleWidgetProblem(rule, logic.toObject(), widgets, parser, protocol.frameTemplates);
            if (!problem.isEmpty())
                return fail(error, QCoreApplication::translate("fhmi", "联动规则 %1 · %2")
                                       .arg(rule.value(QStringLiteral("name")).toString(), problem));
        }
        const auto seqWidgetProblems = testSequenceWidgetIssues(logic.toObject(), widgets);
        if (!seqWidgetProblems.isEmpty())
            return fail(error, seqWidgetProblems.first());
    }
    if (!allowExternalReferences) {
        // Only text inputs could use a legacy @data: widget ID.
        QSet<QString> inputWidgets;
        visitWidgets(widgets, [&](const QJsonObject &widget) {
            if (widget.value(QStringLiteral("type")).toString() == QLatin1String("LineEdit"))
                inputWidgets.insert(widget.value(QStringLiteral("id")).toString());
            return true;
        });
        widgets = migrateLegacyInputIds(widgets, inputWidgets, pointNames);
    }
    if (editing) {
        if (widgets != data.value(QStringLiteral("widgets")).toArray())
            data.insert(QStringLiteral("widgets"), widgets);
        return true;
    }
    QJsonArray withPoints = widgets;
    const auto checkCanPrefix = [error](const QJsonObject &binding, const QString &location) {
        QString problem;
        return binding.value(QStringLiteral("parseMode")).toString() != ParseMode::CanSignal ||
               canBindingPrefix(binding, &problem).has_value() ||
               fail(error, location + QStringLiteral(" · ") + problem);
    };
    for (const auto &p : logic.toObject().value(QStringLiteral("points")).toArray()) {
        const auto point = p.toObject();
        if (!isProjectParameter(point) && point.value(QStringLiteral("expression")).toString().trimmed().isEmpty()) {
            const auto binding = point.value(QStringLiteral("binding")).toObject();
            if (!checkCanPrefix(binding, point.value(QStringLiteral("name")).toString()))
                return false;
            if (checkUniqueRoutes && !allowExternalReferences) {
                const auto problem = dataPointSourceProblem(binding, widgets, parser, ModbusParserChoice::OnConnect);
                if (!problem.isEmpty())
                    return fail(error, QCoreApplication::translate("fhmi", "数据点 %1 · %2").arg(
                        point.value(QStringLiteral("name")).toString(), problem));
            }
            const QJsonObject pointItem{
                {QStringLiteral("id"), pointInputId(point.value(QStringLiteral("name")).toString())},
                {QStringLiteral("type"), QStringLiteral("NumericDisplay")},
                {QStringLiteral("binding"), binding}};
            if (!validateModbus(pointItem, error))
                return false;
            withPoints.append(pointItem);
        }
    }
    if (!visitWidgets(widgets, [&](const QJsonObject &widget) {
            const auto props = widget.value(QStringLiteral("properties")).toObject();
            const auto type = widget.value(QStringLiteral("type")).toString();
            const QString widgetId = widget.value(QStringLiteral("id")).toString();
            const auto settings = widgetConfigurationIssues(widget, tables);
            if (!settings.isEmpty())
                return fail(error, settings.first().message);
            const auto checkPoint = [&](const QJsonObject &binding, int curve = -1) {
                if (!checkCanPrefix(binding, widgetId))
                    return false;
                const QString key = binding.value(QStringLiteral("key")).toString();
                if (binding.value(QStringLiteral("parseMode")).toString() != ParseMode::DataPoint || key.isEmpty() ||
                    pointNames.contains(key) || allowExternalReferences)
                    return true;
                const auto location = curve < 0 ? widgetId : QCoreApplication::translate("fhmi", "%1 的曲线 %2").arg(widgetId).arg(curve + 1);
                return fail(error, QCoreApplication::translate("fhmi", "%1 绑定的数据点不存在：%2").arg(location, key));
            };
            if (!(type == u"ToggleSwitch" && !widgetSendsCommands(type, props)) &&
                !(isTimingChart(type) && TimingSource::usesChannels(props)) &&
                !(type == u"Timer" && props.value(QStringLiteral("timerMode")).toString(TimerMode::Countdown) != TimerMode::ExternalRemaining) &&
                !usesIndustrialPointInputs(type, props) &&
                !checkPoint(widget.value(QStringLiteral("binding")).toObject()))
                return false;
            if (usesIndustrialPointInputs(type, props) && !allowExternalReferences) {
                if (type == u"DcPowerSupply") {
                    for (const auto *field : {"voltagePoint", "currentPoint", "modePoint"}) {
                        const QString target = props.value(QLatin1String(field)).toString();
                        if (!target.isEmpty() && !pointNames.contains(target))
                            return fail(error, QCoreApplication::translate("fhmi", "%1 绑定的数据点不存在：%2").arg(widgetId, target));
                    }
                } else if (type == u"BmsCellMatrix") {
                    for (const auto &entry : props.value(QStringLiteral("cellPoints")).toArray()) {
                        const QString target = entry.toString();
                        if (!target.isEmpty() && !pointNames.contains(target))
                            return fail(error, QCoreApplication::translate("fhmi", "%1 绑定的数据点不存在：%2").arg(widgetId, target));
                    }
                }
            }
            if (usesChartSeries(type, props) && (checkUniqueRoutes || !isTimingChart(type))) {
                const int count = chartCurveCount(type, props);
                for (int i = 0; i < count; ++i)
                    if (!checkPoint(chartCurveBinding(props, i), i))
                        return false;
            }
            return true;
        }))
        return false;
    if (!validateRoutes(withPoints, parser, logic.toObject(), error, allowExternalReferences, checkUniqueRoutes) ||
        !S7::validateWidgets(withPoints, error, allowExternalReferences) ||
        !OpcUa::validateWidgets(withPoints, error, allowExternalReferences) ||
        !Mc::validateWidgets(withPoints, error, allowExternalReferences) ||
        !Scpi::validateWidgets(withPoints, error, allowExternalReferences) ||
        !SidecarPlugin::validateWidgets(withPoints, error, allowExternalReferences) ||
        !Ads::validateWidgets(withPoints, error, allowExternalReferences))
        return false;
    if (widgets != data.value(QStringLiteral("widgets")).toArray())
        data.insert(QStringLiteral("widgets"), widgets);
    return true;
}
} // namespace

bool Project::validate(const QJsonObject &document, QString *error, bool allowExternalReferences, Project *validated)
{
    auto data = document;
    if (!prepareProject(data, error, allowExternalReferences, ValidationMode::Validate))
        return false;
    if (validated)
        *validated = fromTrustedJson(data);
    return true;
}

bool Project::fromJson(const QJsonObject &document, Project *out, QString *error, bool allowExternalReferences)
{
    auto data = document;
    if (!prepareProject(data, error, allowExternalReferences, ValidationMode::Load))
        return false;
    *out = fromTrustedJson(data);
    return true;
}

bool Project::fromJsonForEditing(const QJsonObject &document, Project *out, QString *error)
{
    auto data = document;
    if (!prepareProject(data, error, false, ValidationMode::Editing))
        return false;
    if (out)
        *out = fromTrustedJson(data);
    return true;
}

Project Project::fromTrustedJson(const QJsonObject &data)
{
    Project project;
    project.appName = data.value(QStringLiteral("appName")).toString(QStringLiteral("上位机")); // i18n: value
    project.icon = data.value(QStringLiteral("icon")).toString();
    const QJsonObject canvas = data.value(QStringLiteral("canvas")).toObject();
    project.canvasWidth = canvas.value(QStringLiteral("width")).toInt(1200);
    project.canvasHeight = canvas.value(QStringLiteral("height")).toInt(800);
    project.gridSize = canvas.value(QStringLiteral("gridSize")).toInt(10);
    project.widgets = projectSendConfiguration(data.value(QStringLiteral("widgets")).toArray(), false);
    project.logic = normalizedGroups(data.value(QStringLiteral("logic")).toObject());
    project.bitProfiles = data.value(QStringLiteral("bitProfiles")).toObject();
    project.frameTemplates = data.value(QStringLiteral("frameTemplates")).toObject();
    project.enumTables = data.value(QStringLiteral("enumTables")).toObject();
    project.runtimePolicy = data.value(QStringLiteral("runtimePolicy")).toObject();
    const QJsonObject serialObject = data.value(QStringLiteral("serial")).toObject();
    for (auto it = serialObject.begin(); it != serialObject.end(); ++it) {
        project.serial.insert(it.key(), it.value());
    }
    return project;
}

namespace {
bool readProject(const QString &path, Project *out, QString *error, bool editing)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(error, QCoreApplication::translate("fhmi", "无法读取 %1: %2")
                               .arg(QDir::toNativeSeparators(path), file.errorString()));
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(error, QCoreApplication::translate("fhmi", "JSON 格式错误: %1").arg(parseError.errorString()));
    }
    if (!doc.isObject()) {
        return fail(error, QCoreApplication::translate("fhmi", "项目根节点必须是对象"));
    }
    const QString previousProjectDir = SvgWidgetPackRegistry::instance().activeProjectDir();
    const QString previousPluginProjectDir = SidecarPluginRegistry::instance().activeProjectDir();
    SvgWidgetPackRegistry::instance().discoverPacksForProjectPath(path);
    SidecarPluginRegistry::instance().discoverPluginsForProjectPath(path);
    Project project;
    if (!(editing ? Project::fromJsonForEditing(doc.object(), &project, error) : Project::fromJson(doc.object(), &project, error))) {
        SvgWidgetPackRegistry::instance().discoverPacksForProjectDir(previousProjectDir);
        SidecarPluginRegistry::instance().discoverPluginsForProjectDir(previousPluginProjectDir);
        return false;
    }
    project.filePath = QFileInfo(path).absoluteFilePath();
    *out = project;
    return true;
}

bool writeProject(const QString &path, const QJsonObject &document, QString *error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(error, QCoreApplication::translate("fhmi", "无法写入 %1: %2")
                               .arg(QDir::toNativeSeparators(path), file.errorString()));
    }
    const auto bytes = QJsonDocument(document).toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        return fail(error, QCoreApplication::translate("fhmi", "保存失败: %1").arg(file.errorString()));
    }
    return true;
}

} // namespace

bool Project::load(const QString &path, Project *out, QString *error)
{
    return readProject(path, out, error, false);
}

bool Project::loadForEditing(const QString &path, Project *out, QString *error)
{
    if (SealedProject::isSealedProjectPath(path)) {
        const QString msg = QCoreApplication::translate("fhmi", "“%1”为已签封的只读运行包 (.uidpk)，仅可在 FluentHMI Runtime 中运行，不支持在 Studio 中编辑或反编译。");
        return fail(error, msg.arg(QFileInfo(path).fileName()));
    }
    return readProject(path, out, error, true);
}

bool Project::save(const QString &path, QString *error) const
{
    const auto document = toJson();
    return validate(document, error) && writeProject(path, document, error);
}

bool Project::saveForEditing(const QString &path, QString *error) const
{
    const auto document = toJson();
    return fromJsonForEditing(document, nullptr, error) && writeProject(path, document, error);
}

QString Project::assetBaseDir() const
{
    if (!m_assetBaseDirOverride.isEmpty()) {
        return m_assetBaseDirOverride;
    }
    return filePath.isEmpty() ? QDir::currentPath() : QFileInfo(filePath).absolutePath();
}

void Project::setAssetBaseDir(const QString &dir)
{
    m_assetBaseDirOverride = dir.trimmed();
}

QString Project::resourceAnchorDir() const
{
    return !filePath.trimmed().isEmpty() ? QFileInfo(filePath).absolutePath() : m_assetBaseDirOverride;
}

QString Project::iconPath() const
{
    if (icon.isEmpty()) {
        return QString();
    }
    return QDir::isRelativePath(icon) ? QDir(assetBaseDir()).absoluteFilePath(icon) : icon;
}

QString Project::parserType() const
{
    return receiveFormat().type;
}

QJsonObject Project::parserConfig() const
{
    return receiveFormat().settings;
}

LinkParser::Format Project::receiveFormat() const
{
    if (const auto entry = FrameTemplates::find(frameTemplates, serial.value(FrameTemplates::ReceiveId).toString()))
        return entry->format;
    return {serial.value(QStringLiteral("parser")).toString(QStringLiteral("line")),
            serial.value(QStringLiteral("parserConfig")).toObject()};
}

LinkParser::Format Project::linkReceiveFormat(const QJsonObject &properties) const
{
    return FrameTemplates::linkFormat(frameTemplates, FrameTemplates::receiveIds(properties),
        properties.value(QStringLiteral("defaultParser")).toString(),
        properties.value(QStringLiteral("parserConfig")).toObject(), receiveFormat());
}

QStringList Project::linkReceiveTemplateIds(const QJsonObject &properties) const
{
    auto ids = FrameTemplates::receiveIds(properties);
    if (!ids.isEmpty())
        return ids;
    const QString selection = properties.value(QStringLiteral("defaultParser")).toString();
    if (LinkParser::inheritsProject(selection) ||
        (selection == parserType() && properties.value(QStringLiteral("parserConfig")).toObject().isEmpty())) {
        const auto id = serial.value(FrameTemplates::ReceiveId).toString();
        if (!id.isEmpty())
            ids.append(id);
    }
    return ids;
}

QString Project::linkReceiveTemplateId(const QJsonObject &properties) const
{
    const auto ids = linkReceiveTemplateIds(properties);
    return ids.size() == 1 ? ids.first() : QString();
}

} // namespace fhmi
