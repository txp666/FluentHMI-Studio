#include "designer/property_editor.h"
#include "designer/automation_rule_editor.h"
#include "designer/route_migration_dialog.h"
#include "designer/can_signal_editor.h"
#include "designer/command_preview.h"
#include "designer/connection_source_edit.h"
#include "designer/enum_mapping_editor.h"
#include "designer/industrial_state_editor.h"
#include "designer/frame_template_editor.h"
#include "designer/modbus_point_import_dialog.h"
#include "designer/opcua_browser_dialog.h"
#include "designer/project_can_signals.h"
#include "designer/project_logic_dialog.h"
#include "designer/project_frame_templates.h"
#include "designer/receive_frame_editor.h"
#include "designer/receive_frame_fields.h"
#include "designer/transmit_frame_editor.h"

#include "comm/modbus_slave.h"
#include "comm/can/can_backend.h"
#include "comm/serial_link.h"
#include "core/ads_protocol.h"
#include "core/binding.h"
#include "core/chart_limits.h"
#include "core/bit_profile.h"
#include "core/command_encoder.h"
#include "core/industrial_catalog.h"
#include "core/frame_templates.h"
#include "core/i18n.h"
#include "core/mc_protocol.h"
#include "core/protocol_parser.h"
#include "core/project_logic.h"
#include "core/scpi.h"
#include "core/sidecar_plugin.h"
#include "core/tcp_targets.h"
#include "core/value_text.h"
#include "core/widget_rules.h"
#include "designer/canvas_item.h"
#include "designer/design_scene.h"
#include "runtime/app_dialog.h"
#include "runtime/hmi_widget.h"
#include "runtime/field_help.h"
#include "runtime/can_channels_view.h"
#include "runtime/receive_frame_preview.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/data_widgets.h"

#include <QtCore/QPointer>
#include <QtCore/QUuid>

#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/CardWidget.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/InfoBar.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/Menu.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <FluentQtWidgets/Widgets/SwitchButton.h>
#include <FluentQtWidgets/Views/ItemViews.h>

#include <QtCore/QJsonArray>
#include <QtCore/QLocale>
#include <QtCore/QMap>
#include <QtCore/QMetaMethod>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QStringListModel>
#include <QtCore/QTimer>
#include <QtCore/QtAlgorithms>
#include <QtGui/QActionEvent>
#include <QtGui/QStandardItemModel>
#include <QtGui/QPainter>
#include <QtGui/QAction>
#include <QtGui/QFocusEvent>
#include <QtGui/QDoubleValidator>
#include <QtGui/QRegularExpressionValidator>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCompleter>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fhmi {

struct FrameSource
{
    QString id;
    LinkParser::Format format;
    QString templateId;
    QString localTemplateId;
    QString error;
};

namespace {

class ModbusIntegerValidator : public QRegularExpressionValidator
{
  public:
    ModbusIntegerValidator(const QString &dataType, QObject *parent)
        : QRegularExpressionValidator(QRegularExpression(dataType == u"uint64" ? QStringLiteral("[+]?[0-9]*")
                                                                              : QStringLiteral("[+-]?[0-9]*")), parent),
          m_dataType(dataType)
    {
    }

    State validate(QString &input, int &position) const override
    {
        const State syntax = QRegularExpressionValidator::validate(input, position);
        if (syntax != Acceptable)
            return syntax;
        return CommandEncoder::modbusRegisters(input, m_dataType, {}) ? Acceptable : Intermediate;
    }

  private:
    QString m_dataType;
};

class CompactDoubleSpinBox : public FluentQt::DoubleSpinBox
{
  public:
    using FluentQt::DoubleSpinBox::DoubleSpinBox;

  protected:
    QString textFromValue(double value) const override
    {
        QString text = FluentQt::DoubleSpinBox::textFromValue(value);
        const QString decimal = locale().decimalPoint();
        if (text.contains(decimal)) {
            const QString zero = locale().zeroDigit();
            while (text.endsWith(zero))
                text.chop(zero.size());
            if (text.endsWith(decimal))
                text.chop(decimal.size());
        }
        return text;
    }
};

// The same searchable field is used by widget bindings and individual chart curves.
class BindingKeyEdit : public FluentQt::EditableComboBox
{
  public:
    explicit BindingKeyEdit(QWidget *parent) : FluentQt::EditableComboBox(parent), m_names(this)
    {
        auto *suggestions = new QCompleter(&m_names, this);
        suggestions->setCompletionRole(Qt::UserRole);
        suggestions->setCaseSensitivity(Qt::CaseInsensitive);
        suggestions->setFilterMode(Qt::MatchContains);
        suggestions->setMaxVisibleItems(12);
        setCompleter(suggestions);
        setMaxVisibleItems(12);
    }

    void setNames(const QStringList &names, const QString &placeholder, const QHash<QString, QString> &labels = {})
    {
        setPlaceholderText(placeholder);
        if (names == m_keys && labels == m_labels)
            return;
        const QSignalBlocker blocker(this);
        const QString current = text();
        clear();
        m_names.clear();
        m_keys = names;
        m_labels = labels;
        for (const auto &name : names) {
            addItem(name);
            auto *item = new QStandardItem(name);
            item->setData(labels.value(name, name), Qt::UserRole);
            m_names.appendRow(item);
        }
        setCurrentText(current);
    }

  protected:
    FluentQt::ComboBoxMenu *createComboMenu() override
    {
        auto *menu = FluentQt::EditableComboBox::createComboMenu();
        menu->installEventFilter(this);
        return menu;
    }

    FluentQt::CompleterMenu *createCompleterMenu() override
    {
        auto *menu = FluentQt::EditableComboBox::createCompleterMenu();
        menu->installEventFilter(this);
        return menu;
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        // Both Fluent menus select by their original row. Decorate only the visible action,
        // so even a point whose literal name resembles another row's label stays unambiguous.
        if (event->type() == QEvent::ActionAdded && qobject_cast<FluentQt::RoundMenu *>(watched)) {
            auto *action = static_cast<QActionEvent *>(event)->action();
            const auto label = m_labels.constFind(action->text());
            if (label != m_labels.cend())
                action->setText(*label);
        }
        return FluentQt::EditableComboBox::eventFilter(watched, event);
    }

  private:
    QStandardItemModel m_names;
    QStringList m_keys;
    QHash<QString, QString> m_labels;
};

QHash<QString, QString> pointChoiceLabels(const Project *project)
{
    QHash<QString, QString> labels;
    if (project) {
        for (const auto &entry : project->logic.value(QStringLiteral("points")).toArray()) {
            const auto point = entry.toObject();
            labels.insert(point.value(QStringLiteral("name")).toString(), pointChoiceLabel(point));
        }
    }
    return labels;
}

PointChoiceBox *controlParameterPicker(QWidget *parent, const Project *project, const QString &current,
                                       QJsonValue::Type type, const QString &emptyLabel)
{
    auto *box = new PointChoiceBox(parent);
    box->addItem(emptyLabel, {}, QString());
    if (project) {
        for (const auto &entry : project->logic.value(QStringLiteral("points")).toArray()) {
            const auto point = entry.toObject();
            if (point.value(QStringLiteral("initialValue")).type() == type)
                box->addItem(pointChoiceLabel(point), {}, point.value(QStringLiteral("name")).toString());
        }
    }
    if (!selectValue(box, current)) {
        box->addItem(current, {}, current);
        box->setCurrentIndex(box->count() - 1);
    }
    return box;
}

class RecordFieldDelegate : public FluentQt::TableItemDelegate
{
  public:
    RecordFieldDelegate(QStringList names, QHash<QString, QString> labels, FluentQt::TableWidget *table)
        : FluentQt::TableItemDelegate(table), m_names(std::move(names)), m_labels(std::move(labels)), m_rowDelegate(table->fluentItemDelegate()) {}

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        // The table tracks row hover and press state in its default delegate.
        m_rowDelegate->paint(painter, option, index);
    }

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        auto *edit = new BindingKeyEdit(parent);
        edit->setNames(m_names, {}, m_labels);
        return edit;
    }

    void setEditorData(QWidget *editor, const QModelIndex &index) const override
    {
        static_cast<BindingKeyEdit *>(editor)->setCurrentText(index.data(Qt::EditRole).toString());
    }

    void setModelData(QWidget *editor, QAbstractItemModel *model, const QModelIndex &index) const override
    {
        model->setData(index, static_cast<BindingKeyEdit *>(editor)->text().trimmed(), Qt::EditRole);
    }

  private:
    QStringList m_names;
    QHash<QString, QString> m_labels;
    FluentQt::TableItemDelegate *m_rowDelegate;
};

QStringList dataPointNames(const Project *project)
{
    return project ? fhmi::dataPointNames(project->logic) : QStringList{};
}

// Command fields shown for each send mode, as in PyQt UI Designer.
const QHash<QString, QSet<QString>> &modeVisibility()
{
    static const QHash<QString, QSet<QString>> table = {
        {QStringLiteral("文本"), // i18n: value
         {QStringLiteral("command"), QStringLiteral("onCommand"), QStringLiteral("offCommand"),
          QStringLiteral("commandNewline"), QStringLiteral("commandTemplate")}},
        {QStringLiteral("HEX"),
         {QStringLiteral("command"), QStringLiteral("onCommand"), QStringLiteral("offCommand"),
          QStringLiteral("commandTemplate"), QStringLiteral("frameHeader"), QStringLiteral("frameTail"),
          QStringLiteral("dataType"), QStringLiteral("byteOrder"), CommandEncoder::SendValueExpression}},
        {QStringLiteral("JSON"),
         {QStringLiteral("command"), QStringLiteral("onCommand"), QStringLiteral("offCommand"),
          QStringLiteral("commandTemplate"), QStringLiteral("commandJsonNewline")}},
        {QStringLiteral("S7"), {QStringLiteral("s7Command")}},
        {ParseMode::OpcUa, {QStringLiteral("opcuaCommand")}},
        {ParseMode::Mc, {QStringLiteral("mcCommand")}},
        {ParseMode::Scpi, {QStringLiteral("scpiCommand")}},
        {ParseMode::Plugin, {QStringLiteral("pluginCommand")}},
        {ParseMode::Ads, {QStringLiteral("adsCommand")}},
        {QStringLiteral("Modbus"),
         {QStringLiteral("mbSlave"), QStringLiteral("mbFunc"), QStringLiteral("mbAddress"), QStringLiteral("mbBit"),
          QStringLiteral("mbBitAction"), QStringLiteral("mbValue"), QStringLiteral("mbDataType"),
          QStringLiteral("mbRegOrder"), QStringLiteral("mbArea")}},
        // A message with signals takes Signal=value assignments in the template, a raw ID HEX mode's bytes.
        {QStringLiteral("CAN"),
         {QStringLiteral("command"), QStringLiteral("onCommand"), QStringLiteral("offCommand"),
          QStringLiteral("commandTemplate"), QStringLiteral("dataType"), QStringLiteral("byteOrder"),
          QStringLiteral("canId"), QStringLiteral("canFd"), QStringLiteral("canCycle")}},
    };
    return table;
}

const QSet<QString> &modeFields()
{
    static const QSet<QString> fields = [] {
        QSet<QString> result{QStringLiteral("releaseCommand"), QStringLiteral("releaseMbBitAction")};
        for (const auto &fields : modeVisibility())
            result.unite(fields);
        return result;
    }();
    return fields;
}

const QStringList replyFields{QStringLiteral("waitForReply"), QStringLiteral("replyTimeoutMs"),
                              QStringLiteral("replyCanId"),
                              QStringLiteral("replySuccess"), QStringLiteral("replyFailure"),
                              QStringLiteral("replySuccessText"), QStringLiteral("replyFailureText")};

// What the project's CAN cards decode with, for completions: the signal keys a binding can use and the message
// names a CAN command can name. Each card's DBC is read again only when the file changed.
struct CanNames
{
    QStringList keys;
    QStringList messages;
    QList<CanPreviewSource> sources;
};

QJsonObject widgetById(const QJsonArray &widgets, const QString &id)
{
    QJsonObject result;
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        if (widget.value(QStringLiteral("id")).toString() != id)
            return true;
        result = widget;
        return false;
    });
    return result;
}

LinkParser::Format frameFormat(const Project *project, const QJsonObject &properties = {})
{
    return project ? project->linkReceiveFormat(properties)
                   : LinkParser::effectiveFormat(properties.value(QStringLiteral("defaultParser")).toString(),
                       properties.value(QStringLiteral("parserConfig")).toObject(), {QStringLiteral("line"), {}});
}

FrameSource cardFrameSource(const Project &project, const QString &id, const QJsonObject &properties)
{
    return {id, project.linkReceiveFormat(properties), project.linkReceiveTemplateId(properties),
            properties.value(FrameTemplates::ReceiveId).toString(), {}};
}

FrameSource defaultFrameSource(const Project &project)
{
    const QString id = project.serial.value(FrameTemplates::ReceiveId).toString();
    return {{}, project.receiveFormat(), id, id, {}};
}

FrameSource frameSource(const Project *project, const QJsonArray &widgets, const QJsonObject &binding,
                        RouteTransport transport)
{
    DataRoute chosen{binding.value(QStringLiteral("sourceCardId")).toString(),
                     binding.value(QStringLiteral("sourceEndpoint")).toString()};
    const auto matches = routeConnections(widgets, transport, !chosen.endpoint.isEmpty(), project->parserType());
    if (chosen.isBroadcast() || (chosen.connectionId.isEmpty() && matches.size() > 1))
        return {{}, {}, {}, {}, PropertyEditor::tr("请先选定要编辑的来源连接")};
    if (chosen.connectionId.isEmpty() && matches.size() == 1)
        chosen.connectionId = matches.first().first;
    if (chosen.connectionId.isEmpty())
        return defaultFrameSource(*project);
    const auto card = widgetById(widgets, chosen.connectionId);
    if (!supportsRouteTransport(card.value(QStringLiteral("type")).toString(), RouteTransport::Bytes))
        return {chosen.connectionId, {}, {}, {}, {}};
    return cardFrameSource(*project, chosen.connectionId, card.value(QStringLiteral("properties")).toObject());
}

bool updateFrameProperties(QJsonArray &widgets, const QString &id, const QJsonObject &changes)
{
    for (qsizetype index = 0; index < widgets.size(); ++index) {
        auto widget = widgets.at(index).toObject();
        if (widget.value(QStringLiteral("id")).toString() == id) {
            auto props = widget.value(QStringLiteral("properties")).toObject();
            for (auto it = changes.begin(); it != changes.end(); ++it)
                props.insert(it.key(), it.value());
            widget.insert(QStringLiteral("properties"), props);
            widgets[index] = widget;
            return true;
        }
        auto children = widget.value(QStringLiteral("children")).toArray();
        if (updateFrameProperties(children, id, changes)) {
            widget.insert(QStringLiteral("children"), children);
            widgets[index] = widget;
            return true;
        }
    }
    return false;
}

bool usesFreeFrame(QStringView mode)
{
    return mode == ParseMode::KeyValue || mode == ParseMode::JsonPath || mode == ParseMode::HexBytes;
}

CommandInputSamples inputDefaults(const QJsonArray &widgets, const Project *project)
{
    CommandInputSamples inputs;
    visitWidgets(widgets, [&inputs, project](const QJsonObject &widget) {
        const QString id = widget.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            return true;
        const auto type = widget.value(QStringLiteral("type")).toString();
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        if (type == u"LineEdit") {
            const QString parameter = props.value(QStringLiteral("parameterName")).toString();
            const auto initial = project && !parameter.isEmpty()
                ? findDataPoint(project->logic, parameter).value(QStringLiteral("initialValue")) : QJsonValue();
            const QVariant value = initial.isUndefined() || initial.isNull()
                ? QVariant(props.value(QStringLiteral("text")).toString()) : initial.toVariant();
            CommandInputSample sample{{value, props.value(QStringLiteral("title")).toString().trimmed()}};
            LineInputRules rules(props);
            if (!rules.isText())
                sample.rules = std::move(rules);
            inputs.insert(widgetInputId(id), std::move(sample));
        } else if (type == u"ComboBox") {
            inputs.insert(widgetInputId(id), {{defaultDropdownValue(props, project ? project->enumTables : QJsonObject{}), {}}});
        }
        return true;
    });
    if (project) {
        for (const auto &value : project->logic.value(QStringLiteral("points")).toArray()) {
            const auto point = value.toObject();
            const auto name = point.value(QStringLiteral("name")).toString();
            const auto initial = point.value(QStringLiteral("initialValue"));
            inputs.insert(pointInputId(name), {{initial.toVariant(), name}});
        }
    }
    return inputs;
}

QString endpointProperty(const QString &connection)
{
    if (connection == QLatin1String("commandTargetId"))
        return QStringLiteral("commandEndpoint");
    if (connection == QLatin1String("curveSourceCardId"))
        return QStringLiteral("curveSourceEndpoint");
    if (connection == QLatin1String("sourceCardId"))
        return QStringLiteral("sourceEndpoint");
    return {};
}

bool hasCanCard(const QJsonArray &widgets)
{
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        return !supportsRouteTransport(widget.value(QStringLiteral("type")).toString(), RouteTransport::Can);
    });
}

CanNames canNames(const Project *project, const QJsonArray &widgets, const DataRoute &route)
{
    CanNames names;
    for (const auto &source : designerCanSources(widgets, route)) {
        const auto &card = source.properties;
        QString error;
        const auto dbc = designerCanDatabase(project, card.value(QStringLiteral("dbcFile")).toString(), &error);
        auto set = error.isEmpty() ? CanSignalSet::build(dbc, card.value(QStringLiteral("canSignals")).toString(), &error)
                                   : std::nullopt;
        if (set) {
            names.keys += set->signalKeys();
            names.messages += set->messageNames();
        }
        const auto transport = card.value(QStringLiteral("canTransport")).toString();
        std::optional<IsoTp::Rules> isoTpRules;
        if (set && transport == CanTransportMode::IsoTp) {
            isoTpRules = IsoTp::Rules::parse(card.value(QStringLiteral("canIsoTpPairs")).toString(IsoTp::DefaultPairs), &error);
            if (!isoTpRules)
                set.reset();
        }
        names.sources.append({source.route.connectionId, std::move(set), error,
                              card.value(QStringLiteral("canTxInitialState")).toString(), transport, std::move(isoTpRules),
                              source.route.endpoint, card.value(QStringLiteral("canFd")).toBool()});
    }
    names.keys.removeDuplicates();
    names.messages.removeDuplicates();
    return names;
}

QStringList receivedFieldNames(const Project *project, const QJsonArray &widgets, const DataRoute &route, bool jsonPaths = false)
{
    auto names = jsonPaths ? QStringList{} : canNames(project, widgets, route).keys;
    const auto addText = [&](const Message &message) {
        for (const auto &field : textFieldValues(message))
            if (jsonPaths ? field.supportsJsonPath() : !field.nested)
                names.append(field.path);
    };
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        if (!supportsRouteTransport(widget.value(QStringLiteral("type")).toString(), RouteTransport::Bytes) ||
            !route.acceptsConnection(widget.value(QStringLiteral("id")).toString()))
            return true;
        const auto properties = widget.value(QStringLiteral("properties")).toObject();
        const auto format = frameFormat(project, properties);
        if (!jsonPaths && format.type == LinkParser::HexGroup) {
            if (const auto variants = hexFrameVariants(format.settings))
                for (const auto &variant : *variants)
                    for (const auto &field : variant.frame.fields)
                        names.append(hexTemplateFieldKey(variant.id, field.name));
        } else if (!jsonPaths && format.type == QLatin1String("hex")) {
            if (const auto config = hexFrameConfig(format.settings))
                for (const auto &field : config->fields)
                    names.append(field.name);
        } else if (project && format.type == u"line") {
            addText(project->recentTextSamples.value(widget.value(QStringLiteral("id")).toString()));
            const auto entry = FrameTemplates::find(project->frameTemplates, project->linkReceiveTemplateId(properties));
            if (entry && !entry->sample.isEmpty()) {
                auto settings = format.settings;
                settings.insert(QStringLiteral("encoding"), QStringLiteral("utf-8"));
                if (const auto parser = createParser(format.type, settings)) {
                    auto bytes = entry->sample.toUtf8();
                    const auto terminator = lineTerminator(settings);
                    if (!bytes.endsWith(terminator))
                        bytes += terminator;
                    for (const auto &message : parser->feed(bytes))
                        addText(message);
                }
            }
        }
        return true;
    });
    names.removeDuplicates();
    return names;
}

QList<CanPreviewSource> commandCanSources(const Project *project, const QJsonArray &widgets, const QJsonObject &props)
{
    if (props.value(QStringLiteral("commandMode")).toString() != QLatin1String("CAN"))
        return {};
    return canNames(project, widgets, {props.value(QStringLiteral("commandTargetId")).toString(),
                                       props.value(QStringLiteral("commandEndpoint")).toString()}).sources;
}

// What a canId stands for on the project's CAN cards, resolved as CanLink::prepare does. A message with signals
// takes dataType and byteOrder from nowhere (its bytes come from the signals); a DBC message also takes its FD
// from the DBC, while an ID with inline signals still honours the command's canFd.
struct CanTargetKind
{
    bool usesRawEncoding = true;
    bool usesFdSetting = true;
};

CanTargetKind canTargetKind(const CanNames &names, const QString &canId)
{
    CanTargetKind kind;
    bool resolved = false;
    for (const auto &source : names.sources) {
        if (!source.signalSet)
            continue;
        if (const auto target = source.signalSet->target(canId)) {
            if (!resolved) {
                kind = {false, false};
                resolved = true;
            }
            kind.usesRawEncoding |= !target->hasSignals;
            kind.usesFdSetting |= !target->hasSignals || target->name.isEmpty();
        }
    }
    return kind;
}

void complete(FluentQt::LineEdit *edit, const QStringList &words)
{
    if (auto *completer = edit->completer()) {
        auto *names = static_cast<QStringListModel *>(completer->model());
        if (names->stringList() != words)
            names->setStringList(words);
        return;
    }
    if (words.isEmpty()) {
        return;
    }
    auto *names = new QStringListModel(words, edit);
    auto *completer = new QCompleter(names, edit);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    completer->setMaxVisibleItems(12);
    edit->setCompleter(completer);
    // Leaving the field (Tab, a click elsewhere) also closes the list, so it never outlives the edit.
    QObject::connect(edit, &QLineEdit::editingFinished, completer, [completer]() {
        if (QAbstractItemView *popup = completer->popup()) {
            popup->hide();
        }
    });
}

const QHash<QString, QSet<QString>> &chartParseVisibility()
{
    static const QHash<QString, QSet<QString>> table = {
        {ParseMode::KeyValue, {QStringLiteral("curveKey")}},
        {ParseMode::DataPoint, {QStringLiteral("curveKey")}},
        {ParseMode::JsonPath, {QStringLiteral("curveJsonPath")}},
        {ParseMode::HexBytes,
         {QStringLiteral("curveByteOffset"), QStringLiteral("curveDataType"), QStringLiteral("curveByteOrder"),
          QStringLiteral("curveFrameHeader"), QStringLiteral("curveFrameTail")}},
        {ParseMode::S7, {QStringLiteral("curveS7")}},
        {ParseMode::OpcUa, {QStringLiteral("curveOpcUa")}},
        {ParseMode::Mc, {QStringLiteral("curveMc")}},
        {ParseMode::Scpi, {QStringLiteral("curveScpi")}},
        {ParseMode::Plugin, {QStringLiteral("curvePlugin")}},
        {ParseMode::Ads, {QStringLiteral("curveAds")}},
        {ParseMode::Modbus,
         {QStringLiteral("curveMbArea"), QStringLiteral("curveRegIndex"), QStringLiteral("curveMbBit"),
          QStringLiteral("curveMbDataType"), QStringLiteral("curveMbRegOrder"), QStringLiteral("curveMbFcFilter"),
          QStringLiteral("curveMbSlaveFilter"), QStringLiteral("curveMbPeriod"), QStringLiteral("curveMbPollEnableParameter"),
          QStringLiteral("curveMbPollPeriodParameter")}},
    };
    return table;
}

// Virtual chart property -> per-curve storage suffix.
const QHash<QString, QString> &curveFields()
{
    static const QHash<QString, QString> table = {
        {QStringLiteral("curveName"), QStringLiteral("name")},
        {QStringLiteral("curveSourceCardId"),QStringLiteral("sourceCardId")},
        {QStringLiteral("curveSourceEndpoint"),QStringLiteral("sourceEndpoint")},
        {QStringLiteral("curveS7"),QStringLiteral("s7")},
        {QStringLiteral("curveOpcUa"), QStringLiteral("opcua")},
        {QStringLiteral("curveMc"), QStringLiteral("mc")},
        {QStringLiteral("curveScpi"), QStringLiteral("scpi")},
        {QStringLiteral("curvePlugin"), QStringLiteral("plugin")},
        {QStringLiteral("curveAds"), QStringLiteral("ads")},
        {QStringLiteral("curveExpression"), QStringLiteral("expression")},
        {QStringLiteral("curveParseMode"), QStringLiteral("parseMode")},
        {QStringLiteral("curveKey"), QStringLiteral("key")},
        {QStringLiteral("curveJsonPath"), QStringLiteral("jsonPath")},
        {QStringLiteral("curveByteOffset"), QStringLiteral("byteOffset")},
        {QStringLiteral("curveDataType"), QStringLiteral("dataType")},
        {QStringLiteral("curveByteOrder"), QStringLiteral("byteOrder")},
        {QStringLiteral("curveFrameHeader"), QStringLiteral("frameHeader")},
        {QStringLiteral("curveFrameTail"), QStringLiteral("frameTail")},
        {QStringLiteral("curveRegIndex"), QStringLiteral("regIndex")},
        {QStringLiteral("curveMbBit"), QStringLiteral("mbBit")},
        {QStringLiteral("curveMbDataType"), QStringLiteral("mbDataType")},
        {QStringLiteral("curveMbRegOrder"), QStringLiteral("mbRegOrder")},
        {QStringLiteral("curveMbPeriod"), QStringLiteral("mbPeriod")},
        {QStringLiteral("curveMbPollEnableParameter"), ModbusPoll::EnableParameter},
        {QStringLiteral("curveMbPollPeriodParameter"), ModbusPoll::PeriodParameter},
        {QStringLiteral("curveMbFcFilter"), QStringLiteral("mbFcFilter")},
        {QStringLiteral("curveMbSlaveFilter"), QStringLiteral("mbSlaveFilter")},
        {QStringLiteral("curveMbArea"), QStringLiteral("mbArea")},
        {QStringLiteral("curveCanId"), QStringLiteral("canId")},
        {QStringLiteral("curveCanPrefix"), QStringLiteral("canPrefix")},
        {QStringLiteral("curveCanStartBit"), QStringLiteral("canStartBit")},
        {QStringLiteral("curveCanBitLength"), QStringLiteral("canBitLength")},
        {QStringLiteral("curveCanByteOrder"), QStringLiteral("canByteOrder")},
        {QStringLiteral("curveCanSigned"), QStringLiteral("canSigned")},
        {QStringLiteral("curveCanValueType"), QStringLiteral("canValueType")},
        {QStringLiteral("curveCanFactor"), QStringLiteral("canFactor")},
        {QStringLiteral("curveCanOffset"), QStringLiteral("canOffset")},
        {QStringLiteral("curveYAxis"), QStringLiteral("yAxis")},
    };
    return table;
}

// What a factor or offset field accepts. Empty is the default, shown as the placeholder.
const QRegularExpression &numberPattern()
{
    static const QRegularExpression number(QStringLiteral("[-+]?(\\d+\\.?\\d*|\\.\\d+)([eE][-+]?\\d+)?"));
    return number;
}

// The red caption that says why a CAN信号 setup reads nothing; its text is set by updateVisibility. It fixes its own
// height to what its wrapped lines need at its width. Left to the form, a note that appears after an edit can be
// laid out at a wider width's height and lose lines: QFormLayout keeps one table of wrapped heights for two widths.
class ProblemLabel : public FluentQt::CaptionLabel
{
  public:
    explicit ProblemLabel(QWidget *parent) : FluentQt::CaptionLabel(parent)
    {
        setWordWrap(true);
        setTextColor(QColor(0xC4, 0x2B, 0x1C), QColor(0xFF, 0x99, 0xA4)); // Fluent's critical colours
    }

    void setProblem(const QString &problem)
    {
        setText(problem);
        fitHeight();
    }

  protected:
    void resizeEvent(QResizeEvent *event) override
    {
        FluentQt::CaptionLabel::resizeEvent(event);
        fitHeight();
    }

  private:
    // Measured from the font, not heightForWidth(), which never goes below the fixed height already set.
    void fitHeight()
    {
        if (text().isEmpty()) {
            return;
        }
        const QMargins margins = contentsMargins();
        const int extra = 2 * margin();
        const int textWidth = std::max(1, width() - margins.left() - margins.right() - extra);
        const QRect lines = fontMetrics().boundingRect(QRect(0, 0, textWidth, QWIDGETSIZE_MAX),
                                                       int(alignment() | Qt::TextWordWrap), text());
        setFixedHeight(lines.height() + margins.top() + margins.bottom() + extra);
    }
};

ProblemLabel *newProblemLabel(QWidget *parent) { return new ProblemLabel(parent); }

// Commits a complete list of lines when editing ends, not every keystroke: a tab page
// removed mid-edit would move its widgets to the last page for good.
class CommitOnFocusOutEdit : public FluentQt::PlainTextEdit
{
  public:
    using FluentQt::PlainTextEdit::PlainTextEdit;
    std::function<void()> onFinished;

  protected:
    void focusOutEvent(QFocusEvent *event) override
    {
        FluentQt::PlainTextEdit::focusOutEvent(event);
        if (onFinished) {
            onFinished();
        }
    }
};

QJsonValue numberValue(double value, bool integral)
{
    return integral ? QJsonValue(qint64(std::llround(value))) : QJsonValue(value);
}

bool usesByteOrder(QStringView type)
{
    return type != QLatin1String("uint8") && type != QLatin1String("int8") && type != QLatin1String("ASCII") &&
           type != QStringLiteral("HEX字符串"); // i18n: value
}

int editorCurve(const CanvasItem &item)
{
    return std::clamp(item.propertyValue(QStringLiteral("currentCurve")).toInt(), 0,
                      chartCurveCount(item.typeName(), item.properties()) - 1);
}

QString editorCurveChoice(const CanvasItem &item, int index)
{
    const auto name = chartCurveName(item.properties(), index);
    if (!isTimingChart(item.typeName()))
        return name;
    const auto number = QCoreApplication::translate("fhmi", "通道 %1").arg(index + 1);
    return name == number ? number : number + QStringLiteral(" · ") + name;
}

void replaceChoices(FluentQt::ComboBox *box, const QStringList &options, const QString &value)
{
    const QSignalBlocker blocker(box);
    bool changed = box->count() != options.size();
    for (qsizetype index = 0; !changed && index < options.size(); ++index)
        changed = box->itemData(int(index)).toString() != options.at(index);
    if (changed) {
        box->clear();
        addValueItems(box, options);
    }
    if (!selectValue(box, value))
        box->setCurrentIndex(options.isEmpty() ? -1 : 0);
}

int countNonEmptyLines(const QString &text)
{
    int count = 0;
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        if (!line.trimmed().isEmpty()) {
            ++count;
        }
    }
    return count;
}

int countSlaveInitEntries(const QString &text)
{
    int count = 0;
    const QStringList parts = text.split(QRegularExpression(QStringLiteral("[,;\\n]+")), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        if (!part.trimmed().isEmpty()) {
            ++count;
        }
    }
    return count;
}

QString s7ButtonSummary(const QString &areaKey, int dbNumber, int byteOffset, int bit, const S7::DataType &type)
{
    if (areaKey == QLatin1String("DB")) {
        if (type.isBool())
            return QStringLiteral("DB%1.DBX%2.%3").arg(dbNumber).arg(byteOffset).arg(bit);
        const QChar width = type.byteCount == 1 ? QLatin1Char('B') : type.byteCount == 2 ? QLatin1Char('W') : QLatin1Char('D');
        return QStringLiteral("DB%1.DB%2%3").arg(dbNumber).arg(width).arg(byteOffset);
    }
    if (type.isBool())
        return QStringLiteral("%1%2.%3").arg(areaKey).arg(byteOffset).arg(bit);
    const QChar width = type.byteCount == 1 ? QLatin1Char('B') : type.byteCount == 2 ? QLatin1Char('W') : QLatin1Char('D');
    return QStringLiteral("%1%2%3").arg(areaKey).arg(width).arg(byteOffset);
}

void openS7AddressBuilder(QWidget *parent, const QString &currentAddress, const QString &currentType, bool writeOnly,
                          const std::function<void(const QString &, const QString &)> &apply)
{
    AppDialog dialog(QCoreApplication::translate("fhmi", "S7 地址构建器"), parent);
    dialog.setObjectName(QStringLiteral("s7AddressBuilderDialog"));
    dialog.setPreferredSize({460, 425});
    auto *form = new QFormLayout;
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);

    auto *area = new FluentQt::ComboBox(dialog.widget());
    area->addItem(QCoreApplication::translate("fhmi", "DB · 数据块"), {}, QStringLiteral("DB"));
    area->addItem(QCoreApplication::translate("fhmi", "M · 标志位"), {}, QStringLiteral("M"));
    area->addItem(QCoreApplication::translate("fhmi", "Q · 输出区"), {}, QStringLiteral("Q"));
    if (!writeOnly) {
        area->addItem(QCoreApplication::translate("fhmi", "I · 输入区（只读）"), {}, QStringLiteral("I"));
    }

    auto *dbNum = new FluentQt::SpinBox(dialog.widget());
    dbNum->setRange(1, 65535);
    dbNum->setValue(1);

    auto *typeBox = new FluentQt::ComboBox(dialog.widget());
    for (const QString &t : S7::dataTypes()) {
        typeBox->addItem(t, {}, t);
    }
    selectValue(typeBox, currentType.isEmpty() ? QStringLiteral("REAL") : currentType);

    auto *byteOffset = new FluentQt::SpinBox(dialog.widget());
    byteOffset->setRange(0, 65535);
    byteOffset->setValue(0);

    auto *bitSpin = new FluentQt::SpinBox(dialog.widget());
    bitSpin->setRange(0, 7);
    bitSpin->setValue(0);

    S7::Address parsed;
    if (S7::parseAddress(currentAddress, &parsed)) {
        const QString key = parsed.areaKey();
        if (!selectValue(area, key)) {
            area->setCurrentIndex(0);
        }
        if (parsed.area == S7::MemoryArea::DataBlock && parsed.dbNumber > 0) {
            dbNum->setValue(parsed.dbNumber);
        }
        byteOffset->setValue(parsed.byteOffset);
        if (parsed.bit >= 0) {
            bitSpin->setValue(parsed.bit);
        }
    }

    auto *dbLabel = new FluentQt::BodyLabel(QCoreApplication::translate("fhmi", "DB 编号"), dialog.widget());
    auto *bitLabel = new FluentQt::BodyLabel(QCoreApplication::translate("fhmi", "位号 (0–7)"), dialog.widget());
    form->addRow(QCoreApplication::translate("fhmi", "存储区"), area);
    form->addRow(dbLabel, dbNum);
    form->addRow(QCoreApplication::translate("fhmi", "数据类型"), typeBox);
    form->addRow(QCoreApplication::translate("fhmi", "字节偏移"), byteOffset);
    form->addRow(bitLabel, bitSpin);
    dialog.viewLayout()->addLayout(form);

    auto *preview = new FluentQt::StrongBodyLabel(dialog.widget());
    preview->setWordWrap(true);
    dialog.viewLayout()->addWidget(preview);

    const auto currentResult = [&]() -> QPair<QString, QString> {
        const QString typeName = selectedValue(typeBox);
        S7::DataType dt;
        if (!S7::parseDataType(typeName, &dt)) {
            dt = {};
        }
        return {s7ButtonSummary(selectedValue(area), dbNum->value(), byteOffset->value(), bitSpin->value(), dt),
                dt.name};
    };
    const auto updatePreview = [&]() {
        const bool isDb = selectedValue(area) == QLatin1String("DB");
        dbLabel->setVisible(isDb);
        dbNum->setVisible(isDb);
        S7::DataType dt;
        S7::parseDataType(selectedValue(typeBox), &dt);
        bitLabel->setVisible(dt.isBool());
        bitSpin->setVisible(dt.isBool());
        const auto [addr, typeName] = currentResult();
        preview->setText(QCoreApplication::translate("fhmi", "地址预览：%1（%2 · %3 字节）")
                             .arg(addr, typeName)
                             .arg(dt.byteCount));
    };
    QObject::connect(area, &FluentQt::ComboBox::currentIndexChanged, &dialog, updatePreview);
    QObject::connect(typeBox, &FluentQt::ComboBox::currentIndexChanged, &dialog, updatePreview);
    QObject::connect(dbNum, qOverload<int>(&QSpinBox::valueChanged), &dialog, updatePreview);
    QObject::connect(byteOffset, qOverload<int>(&QSpinBox::valueChanged), &dialog, updatePreview);
    QObject::connect(bitSpin, qOverload<int>(&QSpinBox::valueChanged), &dialog, updatePreview);
    updatePreview();

    if (dialog.exec() == QDialog::Accepted) {
        const auto [addr, typeName] = currentResult();
        apply(addr, typeName);
    }
}

FluentQt::ComboBox *makeModbusFcCombo(QWidget *parent, int current)
{
    auto *box = new FluentQt::ComboBox(parent);
    const QList<QPair<int, QString>> choices = {
        {-1, QCoreApplication::translate("fhmi", "不限功能码")},
        {1, QCoreApplication::translate("fhmi", "01 读线圈")},
        {2, QCoreApplication::translate("fhmi", "02 读离散输入")},
        {3, QCoreApplication::translate("fhmi", "03 读保持寄存器")},
        {4, QCoreApplication::translate("fhmi", "04 读输入寄存器")},
    };
    int selected = -1;
    for (int i = 0; i < choices.size(); ++i) {
        box->addItem(choices.at(i).second, {}, choices.at(i).first);
        if (choices.at(i).first == current) {
            selected = i;
        }
    }
    if (selected < 0) {
        box->addItem(QCoreApplication::translate("fhmi", "功能码 %1").arg(current), {}, current);
        selected = box->count() - 1;
    }
    box->setCurrentIndex(selected);
    return box;
}

QString localizedSidecarPluginName(const SidecarPluginInfo &info)
{
    if (language() == kLanguageEnglish && !info.nameEn.isEmpty())
        return info.nameEn;
    return info.name.isEmpty() ? info.pluginId : info.name;
}

std::optional<SidecarPluginInfo> pluginInfoForCard(const QJsonArray &widgets, const QString &cardId)
{
    QString pluginId;
    QString solePluginId;
    int cardCount = 0;
    visitWidgets(widgets, [&](const QJsonObject &widget) {
        if (widget.value(QStringLiteral("type")).toString() != QLatin1String("PluginConfigCard"))
            return true;
        ++cardCount;
        const QString id = widget.value(QStringLiteral("id")).toString();
        const QString pid = widget.value(QStringLiteral("properties")).toObject().value(QStringLiteral("pluginId")).toString().trimmed();
        if (!cardId.isEmpty() && id == cardId) {
            pluginId = pid;
            return false;
        }
        if (cardCount == 1)
            solePluginId = pid;
        return true;
    });
    if (pluginId.isEmpty() && cardId.isEmpty() && cardCount == 1)
        pluginId = solePluginId;
    if (pluginId.isEmpty())
        return std::nullopt;
    return SidecarPluginRegistry::instance().findPlugin(pluginId);
}

void fillPluginPointChoices(BindingKeyEdit *edit, const std::optional<SidecarPluginInfo> &info, bool writableOnly,
                            const QString &placeholder)
{
    QStringList names;
    QHash<QString, QString> labels;
    if (info) {
        for (const SidecarPointDecl &decl : info->points) {
            if (writableOnly && decl.access == QLatin1String("R"))
                continue;
            names.append(decl.address);
            QString label = decl.address;
            if (!decl.label.isEmpty())
                label += QStringLiteral(" · ") + decl.label;
            label += QStringLiteral(" (%1, %2)").arg(decl.dataType, decl.access);
            if (!decl.unit.isEmpty())
                label += QStringLiteral(" [%1]").arg(decl.unit);
            labels.insert(decl.address, label);
        }
    }
    edit->setNames(names, placeholder, labels);
}

} // namespace

class PropertyEditor::InteractionScope
{
  public:
    explicit InteractionScope(PropertyEditor *editor) : m_editor(editor) { ++m_editor->m_interactionDepth; }

    ~InteractionScope()
    {
        if (--m_editor->m_interactionDepth == 0 && !m_editor->m_retiredContent.isEmpty())
            m_editor->scheduleRetireFlush();
    }

  private:
    Q_DISABLE_COPY(InteractionScope)
    PropertyEditor *m_editor;
};

PropertyEditor::PropertyEditor(QWidget *parent) : FluentQt::ScrollArea(parent)
{
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    rebuild();
}

PropertyEditor::~PropertyEditor()
{
    qDeleteAll(m_retiredContent);
    m_retiredContent.clear();
}

void PropertyEditor::setProject(Project *project)
{
    if (!project) {
        m_signalMap.reset();
        m_signalMapPath.clear();
        m_signalMapModified = {};
        m_signalMapSize = -1;
    }
    m_project = project;
    if (!m_item) {
        rebuild();
    }
}

void PropertyEditor::showItem(CanvasItem *item)
{
    if (m_item == item && item) {
        return;
    }
    if (m_item) {
        disconnect(m_item, nullptr, this, nullptr);
    }
    m_item = item;
    if (m_item) {
        connect(m_item, &QObject::destroyed, this, [this]() { QMetaObject::invokeMethod(this, [this]() { rebuild(); }, Qt::QueuedConnection); });
        connect(m_item, &CanvasItem::editorPageChanged, this, [this] {
            QMetaObject::invokeMethod(this, [this] { rebuild(); }, Qt::QueuedConnection);
        });
    }
    rebuild();
}

void PropertyEditor::focusBindingField(const QString &field)
{
    QWidget *control = m_bindingEditors.value(field);
    if (!control || !control->isVisible())
        control = m_bindingEditors.value("parseMode");
    if (control) {
        ensureWidgetVisible(control);
        control->setFocus();
    }
}

void PropertyEditor::refreshForm()
{
    // Preserve a binding editor's caret when undo or an edit in the other window changes its choices.
    QWidget *focus = QApplication::focusWidget();
    QString field;
    for (auto it = m_bindingEditors.cbegin(); focus && it != m_bindingEditors.cend(); ++it)
        if (it.value() == focus || it.value()->isAncestorOf(focus)) {
            field = it.key();
            break;
        }
    auto *line = qobject_cast<QLineEdit *>(focus);
    const int cursor = line ? line->cursorPosition() : -1;
    const int scroll = verticalScrollBar()->value();
    rebuild();
    if (!field.isEmpty()) {
        focusBindingField(field);
        if (auto *replacement = qobject_cast<QLineEdit *>(QApplication::focusWidget()); replacement && cursor >= 0)
            replacement->setCursorPosition(cursor);
    }
    verticalScrollBar()->setValue(scroll);
}

void PropertyEditor::clearContent()
{
    m_projectLogicButton = nullptr;
    m_rows.clear();
    m_helpButtons.clear();
    m_bindingEditors.clear();
    for (auto &spin : m_geometry) {
        spin = nullptr;
    }
    if (QWidget *old = takeWidget()) {
        retireContent(old);
    }
    m_content = new QWidget;
    m_content->setAttribute(Qt::WA_TranslucentBackground);
    m_layout = new QVBoxLayout(m_content);
    m_layout->setContentsMargins(4, 8, 8, 8);
    m_layout->setSpacing(8);
    setWidget(m_content);
    enableTransparentBackground();
}

void PropertyEditor::retireContent(QWidget *old)
{
    // A dialog's nested event loop can deliver DeferredDelete while a control in this form is still emitting signals.
    if (m_interactionDepth > 0 || QApplication::activeModalWidget() || QApplication::activePopupWidget()) {
        old->hide();
        old->setParent(nullptr);
        m_retiredContent.append(old);
        if (m_interactionDepth == 0)
            scheduleRetireFlush();
    } else {
        old->deleteLater();
    }
}

void PropertyEditor::scheduleRetireFlush()
{
    if (m_retireFlushPending || m_retiredContent.isEmpty())
        return;
    m_retireFlushPending = true;
    const bool canFlush =
        m_interactionDepth == 0 && !QApplication::activeModalWidget() && !QApplication::activePopupWidget();
    QTimer::singleShot(canFlush ? 0 : 16, this, &PropertyEditor::flushRetiredContent);
}

void PropertyEditor::flushRetiredContent()
{
    m_retireFlushPending = false;
    if (m_interactionDepth > 0)
        return;
    if (QApplication::activeModalWidget() || QApplication::activePopupWidget()) {
        scheduleRetireFlush();
        return;
    }
    const auto retired = std::exchange(m_retiredContent, {});
    for (const auto &widget : retired) {
        if (widget)
            widget->deleteLater();
    }
}

void PropertyEditor::rebuild()
{
    m_loading = true;
    clearContent();
    if (m_item) {
        if (m_bindingOnly)
            buildBindingForm(addSection(tr("接收与绑定")));
        else
            buildItemForm();
    } else {
        buildProjectForm();
    }
    m_layout->addStretch();
    updateVisibility();
    m_loading = false;
    // setText leaves the cursor at the end, which scrolls a text longer than its field to its tail ("…ssure pump station")
    for (QLineEdit *edit : m_content->findChildren<QLineEdit *>()) {
        edit->setCursorPosition(0);
    }
}

QFormLayout *PropertyEditor::addSection(const QString &title)
{
    auto *card = new FluentQt::SimpleCardWidget(m_content);
    auto *form = new QFormLayout(card);
    form->setContentsMargins(12, 10, 12, 10);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(6);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->addRow(new FluentQt::StrongBodyLabel(title, card));
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_layout->addWidget(card);
    return form;
}

void PropertyEditor::addRow(QFormLayout *form, const QString &key, const QString &label, QWidget *editor,
                           const QString &helpKey)
{
    auto *caption = new FluentQt::BodyLabel(label, m_content);
    if (!label.isEmpty()) {
        QWidget *input = editor->focusProxy() ? editor->focusProxy() : editor;
        if (input->focusPolicy() == Qt::NoFocus) {
            for (auto *child : input->findChildren<QWidget *>()) {
                if (child->focusPolicy() & Qt::TabFocus) {
                    input = child;
                    break;
                }
            }
        }
        caption->setBuddy(input);
        input->setAccessibleName(label);
    }
    // A long label (English "Transform expression") wraps instead of widening the panel past its dock
    caption->setWordWrap(true);
    QWidget *labelWidget = caption;
    if (const auto topic = fieldHelpTopic(helpKey)) {
        labelWidget = new QWidget(m_content);
        auto *layout = new QHBoxLayout(labelWidget);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(2);
        layout->addWidget(caption, 1);
        auto *help = createFieldHelpButton(*topic, labelWidget);
        help->setObjectName(QStringLiteral("propertyHelp_%1").arg(key));
        layout->addWidget(help, 0, Qt::AlignVCenter);
        m_helpButtons.insert(key, help);
    }
    form->addRow(labelWidget, editor);
    if (!key.isEmpty()) {
        m_rows.insert(key, {labelWidget, editor});
    }
    if (key.endsWith(QLatin1String("Endpoint"))) {
        addRow(form, key + QStringLiteral("Problem"), QString(), newProblemLabel(m_content));
        auto *configure = new FluentQt::TransparentPushButton(tr("配置 Modbus 连接…"), m_content);
        configure->setObjectName(QStringLiteral("configureModbusConnection"));
        addRow(form, key + QStringLiteral("Configure"), {}, configure);
        configure->hide();
        connect(configure, &QPushButton::clicked, this, [this, configure] {
            editModbusConnection(configure->property("preferredConnection").toString());
        });
    }
}

void PropertyEditor::setRowVisible(const QString &key, bool visible)
{
    const auto it = m_rows.constFind(key);
    if (it != m_rows.constEnd()) {
        it->first->setVisible(visible);
        it->second->setVisible(visible);
    }
}

void PropertyEditor::setModbusReadFields(const QJsonObject &binding, const QString &bitRow, const QString &typeRow,
                                         const QString &orderRow)
{
    const QString table = ModbusArea::prefix(binding.value(QStringLiteral("mbArea")).toString(ModbusArea::HoldingRegisters));
    const bool registers = table == QLatin1String("hr") || table == QLatin1String("ir");
    const int bit = binding.value(QStringLiteral("mbBit")).toInt(CommandEncoder::WholeRegister);
    const bool isBit = registers && bit >= 0 && bit <= 15;
    const QString dataType = binding.value(QStringLiteral("mbDataType")).toString(QStringLiteral("uint16"));
    setRowVisible(bitRow, registers);
    setRowVisible(typeRow, registers && !isBit);
    setRowVisible(orderRow, registers && !isBit && CommandEncoder::usesRegisterOrder(dataType));
}

void PropertyEditor::updateRouteEndpoint(const QString &connection, const QString &endpoint, bool active)
{
    auto *edit = qobject_cast<FluentQt::LineEdit *>(m_rows.value(endpoint).second);
    if (!edit)
        return;
    auto *select = static_cast<ConnectionSourceEdit *>(m_rows.value(connection).second);
    select->bindEndpointEditor(edit);
    const bool filled = !edit->text().isEmpty();
    const bool problem = active && filled && !select->supportsEndpoint();
    const bool ambiguous = active && select->ambiguous();
    const auto compatibility = active ? select->selectionProblem() : QString();
    const QString problemKey = endpoint + QStringLiteral("Problem");
    auto *message = static_cast<ProblemLabel *>(m_rows.value(problemKey).second);
    message->setProblem(problem ? tr("当前连接或模式不支持子通道。清空此项，或重新选择连接。")
                        : ambiguous ? tr("有多个匹配的连接，请明确选择。") : compatibility);
    edit->setError(problem);
    edit->setPlaceholderText(select->endpointPlaceholder());
    setRowVisible(endpoint, active && (select->offersEndpoint() || filled));
    setRowVisible(problemKey, problem || ambiguous || !compatibility.isEmpty());
    const auto configureKey = endpoint + QStringLiteral("Configure");
    if (auto *configure = m_rows.value(configureKey).second) {
        configure->setProperty("preferredConnection", selectedValue(select));
        setRowVisible(configureKey, m_project && select->usesModbus() && !compatibility.isEmpty() &&
            !routeConnections(currentWidgets(m_project, m_scene), RouteTransport::Bytes).isEmpty());
    }
}

void PropertyEditor::editModbusConnection(const QString &preferred)
{
    const InteractionScope scope(this);
    Project before = *m_project;
    before.widgets = currentWidgets(m_project, m_scene);
    AppDialog dialog(tr("配置 Modbus 连接"), window());
    dialog.setPreferredSize({490, 315});
    auto *form = new QFormLayout;
    auto *connection = new FluentQt::ComboBox(&dialog);
    const auto cards = routeConnections(before.widgets, RouteTransport::Bytes);
    for (const auto &[id, type] : cards) {
        const auto *meta = WidgetRegistry::instance().find(type);
        connection->addItem(id + QStringLiteral(" · ") + translated(meta->displayName), {}, id);
    }
    selectValue(connection, preferred);
    if (connection->currentIndex() < 0)
        connection->setCurrentIndex(0);
    auto *parser = new FluentQt::ComboBox(&dialog);
    parser->addItem(QStringLiteral("Modbus TCP"), {}, QStringLiteral("modbus_tcp"));
    parser->addItem(QStringLiteral("Modbus RTU"), {}, QStringLiteral("modbus"));
    parser->addItem(QStringLiteral("Modbus ASCII"), {}, QStringLiteral("modbus_ascii"));
    const auto preferredParser = [&] {
        const auto card = widgetById(before.widgets, selectedValue(connection));
        const auto format = before.linkReceiveFormat(card.value(QStringLiteral("properties")).toObject());
        const bool tcp = card.value(QStringLiteral("type")).toString() == QLatin1String("TcpConfigCard");
        selectValue(parser, isModbusParser(format.type) ? format.type
            : tcp ? QStringLiteral("modbus_tcp") : QStringLiteral("modbus"));
    };
    preferredParser();
    connect(connection, &FluentQt::ComboBox::currentIndexChanged, &dialog, preferredParser);
    form->addRow(tr("连接"), connection);
    form->addRow(tr("解析模式"), parser);
    dialog.viewLayout()->addLayout(form);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const auto id = selectedValue(connection);
    const auto mode = selectedValue(parser);
    Project draft = before;
    const auto props = widgetById(before.widgets, id).value(QStringLiteral("properties")).toObject();
    const auto previous = before.linkReceiveFormat(props);
    if (previous.type == mode)
        return;
    updateFrameProperties(draft.widgets, id, {{QStringLiteral("defaultParser"), mode},
        {QStringLiteral("parserConfig"), QJsonObject{}}, {FrameTemplates::ReceiveId, QString()},
        {FrameTemplates::ReceiveIds, QJsonArray{}}});
    if (!confirmReceiveTemplateSelection(before, draft, id, window()))
        return;
    applyProjectDraft(draft);
    emit projectSettingsChanged({});
    const int scroll = verticalScrollBar()->value();
    QMetaObject::invokeMethod(this, [this, scroll] {
        rebuild();
        verticalScrollBar()->setValue(scroll);
    }, Qt::QueuedConnection);
}

QWidget *PropertyEditor::createEditor(const PropDef &def, const QJsonValue &value, const Commit &commit)
{
    if (def.name == QLatin1String("defaultBaud")) {
        auto *editor = createSerialBaudEditor(m_content);
        editor->setCurrentText(value.toString());
        connect(editor, &FluentQt::EditableComboBox::currentTextChanged, this, [editor, commit](const QString &text) {
            if (editor->hasAcceptableInput())
                commit(text);
        });
        return editor;
    }
    if (def.name == QLatin1String("pluginId") && m_item && m_item->typeName() == QLatin1String("PluginConfigCard")) {
        auto *editor = new BindingKeyEdit(m_content);
        editor->setObjectName(QStringLiteral("pluginCardPluginId"));
        QStringList ids;
        QHash<QString, QString> labels;
        for (const SidecarPluginInfo &info : SidecarPluginRegistry::instance().installedPlugins()) {
            ids.append(info.pluginId);
            labels.insert(info.pluginId,
                          QStringLiteral("%1 · %2 (v%3)").arg(localizedSidecarPluginName(info), info.pluginId, info.version));
        }
        editor->setNames(ids, tr("选择已安装插件或手动输入 pluginId"), labels);
        editor->setCurrentText(value.toString());
        connect(editor, &FluentQt::EditableComboBox::currentTextChanged, this,
                [commit](const QString &text) { commit(text.trimmed()); });
        return editor;
    }
    if (def.name == QLatin1String("currentCurve") || def.name == QLatin1String("currentIndex")) {
        auto *box = new FluentQt::ComboBox(m_content);
        if (def.name == QLatin1String("currentCurve")) {
            const auto props = m_item->properties();
            for (int i = 0; i < chartCurveCount(m_item->typeName(), props); ++i)
                box->addItem(editorCurveChoice(*m_item, i), QIcon(), i);
        } else {
            const auto options = CommandEncoder::selectionOptions(m_item->propertyValue(QStringLiteral("options")).toArray(),
                m_item->propertyValue(QStringLiteral("enumTable")).toString(), m_project ? m_project->enumTables : QJsonObject{});
            for (const auto &option : options)
                box->addItem(option.label);
        }
        if (box->count() > 0)
            box->setCurrentIndex(std::clamp(value.toInt(), 0, box->count() - 1));
        connect(box, &FluentQt::ComboBox::currentIndexChanged, this, [commit](int index) { commit(index); });
        return box;
    }
    if (def.name == QLatin1String("mbValue")) {
        using CommandEncoder::ModbusArgument;
        auto settings = m_item->properties();
        if (m_project && !settings.value(ModbusWritePoint).toString().isEmpty()) {
            settings = resolvePointWrite(settings, m_project->logic, currentWidgets(m_project, m_scene),
                m_project->parserType(), nullptr, m_item->typeName(), ModbusParserChoice::OnConnect).value_or(settings);
        }
        const auto spec = CommandEncoder::modbusFunctionSpec(CommandEncoder::functionCode(
            settings.value("mbFunc").toString(m_item->propertyValue(QStringLiteral("mbFunc")).toString())));
        const QString stored = value.toVariant().toString();
        if (spec.argument == ModbusArgument::ReadCount) {
            auto *count = new FluentQt::SpinBox(m_content);
            count->setRange(1, spec.maximumCount);
            count->setValue(stored.toInt());
            count->setKeyboardTracking(false);
            connect(count, qOverload<int>(&QSpinBox::valueChanged), this,
                    [commit](int number) { commit(QString::number(number)); });
            return count;
        }
        if (spec.argument == ModbusArgument::Coil) {
            auto *box = new FluentQt::ComboBox(m_content);
            box->addItem(tr("关"), QIcon(), QStringLiteral("0"));
            box->addItem(tr("开"), QIcon(), QStringLiteral("1"));
            box->setCurrentIndex(stored == QLatin1String("0") ? 0 : 1);
            connect(box, &FluentQt::ComboBox::currentIndexChanged, this,
                    [box, commit] { commit(selectedValue(box)); });
            return box;
        }
        auto *edit = new FluentQt::LineEdit(m_content);
        edit->setText(stored);
        const QString type = settings.value("mbDataType").toString(m_item->propertyValue(QStringLiteral("mbDataType")).toString());
        if (settings.value("mbScale").toDouble(1) != 1 || settings.value("mbOffset").toDouble() != 0) {
            auto *validator = new QDoubleValidator(edit);
            validator->setLocale(QLocale::c());
            edit->setValidator(validator);
        } else if (type == u"uint64" || type == u"int64") {
            edit->setValidator(new ModbusIntegerValidator(type, edit));
        } else if (const auto range = CommandEncoder::modbusValueRange(type)) {
            const int decimals = type == u"float64" ? -1 : type == u"float32" ? 15 : 0;
            auto *validator = new QDoubleValidator(range->minimum, range->maximum, decimals, edit);
            validator->setLocale(QLocale::c());
            if (decimals == 0)
                validator->setNotation(QDoubleValidator::StandardNotation);
            edit->setValidator(validator);
        }
        connect(edit, &QLineEdit::textChanged, this, [edit, commit](const QString &text) {
            edit->setError(!edit->hasAcceptableInput());
            commit(text);
        });
        return edit;
    }
    if (def.name == QLatin1String("value") && m_item && isIndustrialCategory(m_item->meta().category)) {
        const auto caps = industrialCapabilities(m_item->typeName(),
                          m_item->propertyValue(QStringLiteral("feedbackMode")).toString());
        if (caps.supportsStateMap || caps.supportsBitAdapt) {
            if (auto *editor = createIndustrialValueEditor(m_item->typeName(), caps, m_item->properties(), value,
                                                           m_content, commit)) {
                return editor;
            }
        }
        if (!caps.states.isEmpty()) {
            auto *box = new FluentQt::ComboBox(m_content);
            box->addItems(caps.states);
            box->setCurrentIndex(std::clamp(value.toInt(), 0, int(caps.states.size()) - 1));
            connect(box, &FluentQt::ComboBox::currentIndexChanged, this, [commit](int index) { commit(index); });
            return box;
        }
    }
    if (def.name == QLatin1String("voltagePoint") || def.name == QLatin1String("currentPoint") ||
        def.name == QLatin1String("modePoint")) {
        auto *box = new PointChoiceBox(m_content);
        box->addItem(def.name == QLatin1String("modePoint") ? tr("固定 CV（不绑定）") : tr("未选择"), {}, QString());
        if (m_project) {
            for (const auto &entry : m_project->logic.value(QStringLiteral("points")).toArray()) {
                const auto point = entry.toObject();
                box->addItem(pointChoiceLabel(point), {}, point.value(QStringLiteral("name")).toString());
            }
        }
        const QString saved = value.toString();
        if (!saved.isEmpty() && !selectValue(box, saved)) {
            box->addItem(saved, {}, saved);
            box->setCurrentIndex(box->count() - 1);
        }
        connect(box, &FluentQt::ComboBox::currentIndexChanged, this, [box, commit] { commit(selectedValue(box)); });
        return box;
    }
    if (def.name == u"curveKey" || def.name == u"curveJsonPath") {
        auto *edit = new BindingKeyEdit(m_content);
        edit->setCurrentText(value.toString());
        connect(edit, &FluentQt::EditableComboBox::currentTextChanged, this,
                [commit](const QString &text) { commit(text); });
        return edit;
    }
    if (def.name == QLatin1String("commandTargetId") || def.name == QLatin1String("curveSourceCardId") ||
        def.name == QLatin1String("sourceCardId")) {
        const QString type = m_item->typeName();
        RouteFilter filter = widgetReceiveTransport(type);
        if (def.name == QLatin1String("commandTargetId")) {
            filter = CommandEncoder::sendRouteFilter(m_item->properties(), type);
        } else if (def.name == QLatin1String("curveSourceCardId")) {
            filter = bindingRouteTransport(m_item->properties().value(storageKey(QStringLiteral("curveParseMode"))).toString());
        }
        const auto purpose = def.name == QLatin1String("commandTargetId") ? ConnectionSourceEdit::Purpose::Send
                             : def.name == QLatin1String("sourceCardId") ? ConnectionSourceEdit::Purpose::Observe
                                                                        : ConnectionSourceEdit::Purpose::Binding;
        auto *box = new ConnectionSourceEdit(m_content, purpose);
        box->setSources(m_project, m_scene, filter, value.toString());
        connect(box, &FluentQt::ComboBox::currentIndexChanged, this, [box, commit] { commit(selectedValue(box)); });
        return box;
    }
    if (def.name == QLatin1String("defaultPortName")) {
        auto *box = new FluentQt::ComboBox(m_content);
        box->addItem(tr("运行时选择"), {}, QString());
        for (const auto &port : SerialLink::selectablePorts())
            box->addItem(SerialLink::portLabel(port), {}, port);
        const QString saved = value.toString();
        if (!selectValue(box, saved)) {
            box->addItem(SerialLink::portLabel(saved), {}, saved);
            box->setCurrentIndex(box->count() - 1);
        }
        connect(box, &FluentQt::ComboBox::currentIndexChanged, this, [box, commit] { commit(selectedValue(box)); });
        return box;
    }
    const bool localSwitchPicker = def.name == u"parameterName" && m_item && m_item->typeName() == u"ToggleSwitch";
    const bool curvePeriodPicker = def.name == u"curveMbPollPeriodParameter";
    if (localSwitchPicker || curvePeriodPicker || def.name == u"curveMbPollEnableParameter") {
        const auto emptyLabel = localSwitchPicker ? tr("设备反馈与命令")
                              : curvePeriodPicker ? tr("沿用采集周期") : tr("始终自动读取");
        auto *box = controlParameterPicker(m_content, m_project, value.toString(),
                                           curvePeriodPicker ? QJsonValue::Double : QJsonValue::Bool, emptyLabel);
        if (curvePeriodPicker)
            fluentToolTip(box, tr("填写 0–60000 毫秒的整数。0 沿用采集周期，无效值会暂停自动读取。"));
        connect(box, &FluentQt::ComboBox::currentIndexChanged, this, [box, commit] { commit(selectedValue(box)); });
        return box;
    }
    if (def.name == QLatin1String("parameterName") || def.name == QLatin1String("recordTriggerPoint")) {
        const bool parameter = def.name == QLatin1String("parameterName");
        auto *box = new PointChoiceBox(m_content);
        box->addItem(parameter ? tr("独立输入") : tr("任一记录点收到有效值"), {}, QString());
        if (m_project) {
            for (const auto &entry : m_project->logic.value(QStringLiteral("points")).toArray()) {
                const auto point = entry.toObject();
                if (!parameter || isProjectParameter(point))
                    box->addItem(pointChoiceLabel(point), {}, point.value(QStringLiteral("name")).toString());
            }
        }
        if (!selectValue(box, value.toString())) {
            box->addItem(value.toString(), {}, value.toString());
            box->setCurrentIndex(box->count() - 1);
        }
        connect(box, &FluentQt::ComboBox::currentIndexChanged, this, [box, commit] { commit(selectedValue(box)); });
        return box;
    }

    if(def.name==QLatin1String("pulsesPerTurn")) {
        auto *edit=new FluentQt::LineEdit(m_content);edit->setText(QString::number(value.toDouble(1024),'f',0));
        auto *validator = new QDoubleValidator(1, 9007199254740991.0, 0, edit);
        validator->setLocale(QLocale::c());
        validator->setNotation(QDoubleValidator::StandardNotation);
        edit->setValidator(validator);
        connect(edit, &QLineEdit::textChanged, this, [edit] { edit->setError(!edit->hasAcceptableInput()); });
        connect(edit, &QLineEdit::editingFinished, this, [commit, edit] { commit(edit->text().toDouble()); });
        return edit;
    }
    switch (def.type) {
    case PropType::Int:
    case PropType::Float: {
        if (def.name == QLatin1String("curveCanFactor") || def.name == QLatin1String("curveCanOffset")) {
            // A spin box rounds to its decimals, and a DBC's factor can be 0.0001 or finer: a text field keeps
            // what is typed. Empty is the default, which is not stored.
            auto *edit = new FluentQt::LineEdit(m_content);
            edit->setText(QString::number(value.toDouble(), 'g', QLocale::FloatingPointShortest));
            edit->setPlaceholderText(QString::number(def.defaultValue.toDouble()));
            edit->setValidator(new QRegularExpressionValidator(numberPattern(), edit));
            connect(edit, &QLineEdit::textChanged, this, [commit](const QString &text) {
                bool ok = false;
                const double number = text.toDouble(&ok);
                commit(ok ? QJsonValue(number) : QJsonValue(QJsonValue::Undefined));
            });
            return edit;
        }
        const bool spinParameter = m_item && m_item->meta().typeName == QLatin1String("SpinBox") &&
                                   (def.name == QLatin1String("minimum") || def.name == QLatin1String("maximum") ||
                                    def.name == QLatin1String("value") || def.name == QLatin1String("singleStep"));
        const bool decimalInput = spinParameter &&
                                  m_item->propertyValue(QStringLiteral("numberMode")).toString() == QStringLiteral("小数"); // i18n: value
        const bool integral = def.type == PropType::Int || (spinParameter && !decimalInput);
        QAbstractSpinBox *box = nullptr;
        if (integral) {
            auto *spin = new FluentQt::SpinBox(m_content);
            spin->setRange(int(std::ceil(def.minimum.value_or(-999999))), int(def.maximum.value_or(999999)));
            spin->setValue(value.isString() ? value.toString().toInt() : value.toInt());
            if (def.name == QLatin1String("curveMbPeriod"))
                spin->setSpecialValueText(tr("默认周期"));
            if ((def.name == QLatin1String("mbBit") && def.minimum && *def.minimum < 0) ||
                def.name == QLatin1String("curveMbBit"))
                spin->setSpecialValueText(tr("整个寄存器"));
            if (def.name == CommandEncoder::SendInterval) {
                spin->setSpecialValueText(tr("单次发送"));
                spin->setSuffix(QStringLiteral(" ms"));
            }
            if (def.name == QLatin1String("canCycle"))
                spin->setSpecialValueText(tr("沿用 DBC 周期"));
            connect(spin, qOverload<int>(&QSpinBox::valueChanged), this,
                    [commit](int v) { commit(QJsonValue(v)); });
            box = spin;
        } else {
            auto *spin = new CompactDoubleSpinBox(m_content);
            spin->setDecimals(decimalInput ? m_item->propertyValue(QStringLiteral("decimals")).toInt(2)
                                          : m_item && isIndustrialCategory(m_item->meta().category) ? 6 : 3);
            spin->setRange(def.minimum.value_or(-999999), def.maximum.value_or(999999));
            if (decimalInput) {
                const double unit = std::pow(10., -spin->decimals());
                spin->setSingleStep(unit);
                if (def.name == QLatin1String("singleStep"))
                    spin->setMinimum(unit);
            }
            spin->setValue(value.toDouble());
            connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                    [commit](double v) { commit(numberValue(v, false)); });
            box = spin;
        }
        box->setKeyboardTracking(false);
        return box;
    }
    case PropType::Bool: {
        auto *toggle = new FluentQt::SwitchButton(m_content);
        toggle->setOnText(tr("开"));
        toggle->setOffText(tr("关"));
        toggle->setChecked(value.isBool() ? value.toBool() : value.toDouble() != 0);
        connect(toggle, &FluentQt::SwitchButton::checkedChanged, this, [commit](bool on) { commit(on); });
        return toggle;
    }
    case PropType::Enum: {
        auto *combo = new FluentQt::ComboBox(m_content);
        QStringList options = def.options;
        if (def.name == QLatin1String("curveParseMode") && !hasCanCard(currentWidgets(m_project, m_scene))) {
            for (const auto &mode : {ParseMode::CanSignal, ParseMode::CanField})
                if (value.toString() != mode)
                    options.removeAll(mode);
        }
        if (def.name == QLatin1String("inputType")) {
            combo->addItem(tr("文本"), {}, QStringLiteral("text"));
            combo->addItem(tr("整数"), {}, QStringLiteral("integer"));
            combo->addItem(tr("小数"), {}, QStringLiteral("decimal"));
        } else if (def.name == QLatin1String("outOfRange")) {
            combo->addItem(tr("拒绝输入"), {}, QStringLiteral("reject"));
            combo->addItem(tr("调整至边界值"), {}, QStringLiteral("clamp"));
        } else if (def.name == QLatin1String("recordSource")) {
            combo->addItem(tr("接收报文"), {}, QStringLiteral("messages"));
            combo->addItem(tr("工程数据点"), {}, QStringLiteral("points"));
        } else if (def.name == QLatin1String("curveParseMode")) {
            for (const auto &mode : options)
                combo->addItem(mode == ParseMode::CanSignal ? tr("CAN 按位取值") : translated(mode), {}, mode);
        } else {
            addValueItems(combo, options);
        }
        if (def.name == QLatin1String("defaultParser") && m_project)
            showInheritedParser(combo, m_project->parserType());
        if (!selectValue(combo, value.toVariant().toString())) {
            combo->setCurrentIndex(0);
        }
        connect(combo, &FluentQt::ComboBox::currentIndexChanged, this,
                [combo, commit]() { commit(selectedValue(combo)); });
        return combo;
    }
    case PropType::Text: {
        auto *edit = new CommitOnFocusOutEdit(m_content);
        edit->setPlainText(value.toString());
        edit->setFixedHeight(84);
        if (def.name == QLatin1String("tabNames")) {
            edit->onFinished = [edit, commit]() { commit(edit->toPlainText()); };
        } else {
            connect(edit, &QPlainTextEdit::textChanged, this, [edit, commit]() { commit(edit->toPlainText()); });
        }
        return edit;
    }
    case PropType::Color: {
        auto *row = new QWidget(m_content);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(4);
        auto *edit = new FluentQt::LineEdit(row);
        edit->setText(value.toString());
        auto *pick = new FluentQt::ToolButton(row);
        pick->setAccessibleName(tr("选择颜色"));
        fluentToolTip(pick, tr("选择颜色"));
        keepSquareBeside(pick, edit);
        layout->addWidget(edit, 1);
        layout->addWidget(pick);
        const auto swatch = [pick](const QString &text) {
            QPixmap image(24, 24);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            const QColor color(text);
            painter.setPen(QColor("#808080"));
            painter.setBrush(color.isValid() ? color : Qt::transparent);
            painter.drawRoundedRect(QRectF(2, 2, 19, 19), 3, 3);
            painter.end();
            pick->setIcon(QIcon(image));
        };
        swatch(edit->text());
        connect(edit, &QLineEdit::textChanged, this, [commit, swatch](const QString &text) {
            swatch(text);
            commit(text);
        });
        connect(pick, &QToolButton::clicked, this, [this, edit] {
            const QColor color = chooseColor(QColor(edit->text()), tr("选择颜色"), this);
            if (color.isValid())
                edit->setText(color.name());
        });
        return row;
    }
    case PropType::String:
    case PropType::Command:
    case PropType::Object: // not reached: an object has a section of its own
        break;
    }

    FluentQt::LineEdit *edit = def.name == QLatin1String("defaultPassword") ?
        static_cast<FluentQt::LineEdit *>(new FluentQt::PasswordLineEdit(m_content)) : new FluentQt::LineEdit(m_content);
    edit->setText(value.toVariant().toString());
    if (def.name == u"inputMin" || def.name == u"inputMax")
        edit->setPlaceholderText(tr("留空时不限"));
    if (def.name == u"inputHint")
        edit->setPlaceholderText(tr("可填写允许范围或输入说明"));
    if (def.name == CommandEncoder::SendValueExpression) {
        edit->setObjectName(def.name);
        edit->setPlaceholderText(tr("如 round(value * 100)"));
        const auto updateError = [edit](const QString &text) {
            const auto problem = CommandEncoder::valueExpressionProblem(text);
            edit->setError(!problem.isEmpty());
            edit->setToolTip(problem);
        };
        updateError(edit->text());
        connect(edit, &QLineEdit::textChanged, this, updateError);
    }
    if (m_item && m_item->typeName() == QLatin1String("ToggleSwitch") &&
        (def.name == QLatin1String("onValue") || def.name == QLatin1String("offFeedbackValue"))) {
        edit->setValidator(new QRegularExpressionValidator(numberPattern(), edit));
        edit->setPlaceholderText(tr("输入数字"));
    }
    if (def.name == QLatin1String("offFeedbackValue")) {
        edit->setPlaceholderText(tr("留空时其余值为关"));
    }
    connect(edit, &QLineEdit::textChanged, this, [commit](const QString &t) { commit(t); });
    const bool dbc = def.name == QLatin1String("dbcFile");
    const bool map = def.name == u"modbusMapFile";
    if (def.name != QLatin1String("imagePath") && !dbc && !map) {
        return edit;
    }
    if (map) {
        edit->setObjectName(QStringLiteral("modbusMapFile"));
        edit->setClearButtonEnabled(true);
    }
    auto *row = new QWidget(m_content);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto *browse = new FluentQt::ToolButton(row);
    browse->setIcon(FluentQt::icon(FluentQt::FluentIcon::Folder));
    keepSquareBeside(browse, edit);
    layout->addWidget(edit, 1);
    layout->addWidget(browse);
    connect(browse, &QToolButton::clicked, this, [this, edit, dbc, map]() {
        const QDir base(m_project ? m_project->assetBaseDir() : QString());
        const QString path =
            map ? QFileDialog::getOpenFileName(this, tr("选择点表文件…"), base.absoluteFilePath(edit->text()),
                                               tr("JSON 点表 (*.mbmap.json *.json)"))
                : dbc ? QFileDialog::getOpenFileName(this, tr("选择 DBC 文件"), QString(), tr("DBC 文件 (*.dbc)"))
                : QFileDialog::getOpenFileName(this, tr("选择图片"), QString(),
                                               tr("图片 (*.png *.jpg *.jpeg *.bmp *.gif *.svg)"));
        if (path.isEmpty()) {
            return;
        }
        // Relative to a saved project, so the project folder can move as a whole.
        QString stored = path;
        if (map && m_project) {
            stored = base.relativeFilePath(path);
        } else if (m_project && !m_project->filePath.isEmpty()) {
            const QString relative = QDir(m_project->assetBaseDir()).relativeFilePath(path);
            if (!relative.startsWith(QLatin1String(".."))) {
                stored = relative;
            }
        }
        edit->setText(stored);
    });
    return row;
}

// ---------------------------------------------------------------------------
// Project settings
// ---------------------------------------------------------------------------

void PropertyEditor::buildBitProfilesForm()
{
    if (!m_project)
        return;
    if (m_item)
        m_bitProfileName = m_item->propertyValue(QStringLiteral("bitProfile")).toString(QStringLiteral("default"));
    auto *form = addSection(tr("共享位配置"));
    auto *selector = new FluentQt::ComboBox(m_content);
    QStringList names = m_project->bitProfiles.keys();
    if (!names.contains(QStringLiteral("default")))
        names.prepend(QStringLiteral("default"));
    if (!names.contains(m_bitProfileName))
        names.append(m_bitProfileName);
    selector->addItems(names);
    selector->setCurrentText(m_bitProfileName);
    addRow(form, QStringLiteral("profile.select"), tr("配置名"), selector);
    connect(selector, &FluentQt::ComboBox::currentTextChanged, this, [this](const QString &name) {
        m_bitProfileName = name;
        if (m_item) {
            commitProperty(QStringLiteral("bitProfile"), name);
        } else {
            QMetaObject::invokeMethod(this, [this] { rebuild(); }, Qt::QueuedConnection);
        }
    });
    const auto publish = [this](const QString &key) {
        if (m_scene)
            m_scene->setBitProfiles(m_project->bitProfiles);
        emit projectSettingsChanged(QStringLiteral("bitProfiles:") + m_bitProfileName + QLatin1Char(':') + key);
    };
    auto *name = new FluentQt::LineEdit(m_content);
    name->setText(m_bitProfileName);
    addRow(form, QStringLiteral("profile.name"), tr("新配置名"), name);
    auto *layout = new QHBoxLayout;
    layout->setContentsMargins(0, 0, 0, 0);
    auto *create = new FluentQt::PushButton(tr("新建配置"), m_content);
    auto *rename = new FluentQt::PushButton(tr("重命名配置"), m_content);
    layout->addWidget(create);
    layout->addWidget(rename);
    form->addRow(layout);
    connect(create, &QPushButton::clicked, this, [this, name, publish] {
        const QString target = name->text().trimmed();
        if (target.isEmpty() || m_project->bitProfiles.contains(target))
            return;
        m_project->bitProfiles.insert(target, effectiveBitProfile({}, QStringLiteral("default")));
        m_bitProfileName = target;
        if (m_item) {
            const QSignalBlocker blocker(m_scene);
            m_item->setPropertyValue(QStringLiteral("bitProfile"), target);
        }
        publish(QStringLiteral("create"));
        QMetaObject::invokeMethod(this, [this] { rebuild(); }, Qt::QueuedConnection);
    });
    connect(rename, &QPushButton::clicked, this, [this, name, publish] {
        const QString target = name->text().trimmed(), old = m_bitProfileName;
        if (target.isEmpty() || target == old || m_project->bitProfiles.contains(target))
            return;
        auto profile = m_project->bitProfiles.value(old).toObject();
        if (profile.isEmpty())
            profile = effectiveBitProfile({}, QStringLiteral("default"));
        m_project->bitProfiles.remove(old);
        m_project->bitProfiles.insert(target, profile);
        std::function<QJsonArray(QJsonArray)> rewrite = [&](QJsonArray widgets) {
            for (int i = 0; i < widgets.size(); ++i) {
                auto data = widgets.at(i).toObject();
                const QString type = data.value(QStringLiteral("type")).toString();
                auto props = data.value(QStringLiteral("properties")).toObject();
                if ((type == QLatin1String("StatusWordPanel") || type == QLatin1String("DigitalTimingChart")) &&
                    props.value(QStringLiteral("bitProfile")).toString(QStringLiteral("default")) == old) {
                    props.insert(QStringLiteral("bitProfile"), target);
                    data.insert(QStringLiteral("properties"), props);
                }
                if (data.contains(QStringLiteral("children")))
                    data.insert(QStringLiteral("children"), rewrite(data.value(QStringLiteral("children")).toArray()));
                widgets[i] = data;
            }
            return widgets;
        };
        m_project->widgets = rewrite(m_project->widgets);
        if (m_scene) {
            const QSignalBlocker blocker(m_scene);
            for (auto *item : m_scene->allItems())
                if (item->meta().prop(QStringLiteral("bitProfile")) &&
                    item->propertyValue(QStringLiteral("bitProfile")).toString() == old)
                    item->setPropertyValue(QStringLiteral("bitProfile"), target);
        }
        m_bitProfileName = target;
        publish(QStringLiteral("rename"));
        QMetaObject::invokeMethod(this, [this] { rebuild(); }, Qt::QueuedConnection);
    });
    const auto profile = effectiveBitProfile(m_project->bitProfiles, m_bitProfileName);
    auto *width = new FluentQt::ComboBox(m_content);
    width->addItems({QStringLiteral("8"), QStringLiteral("16")});
    width->setCurrentText(QString::number(profile.value(QStringLiteral("width")).toInt()));
    addRow(form, QStringLiteral("profile.width"), tr("位宽"), width);
    connect(width, &FluentQt::ComboBox::currentTextChanged, this, [this, publish](const QString &value) {
        auto data = m_project->bitProfiles.value(m_bitProfileName).toObject();
        data.insert(QStringLiteral("width"), value.toInt());
        m_project->bitProfiles.insert(m_bitProfileName, data);
        publish(QStringLiteral("width"));
        QMetaObject::invokeMethod(this, [this] { rebuild(); }, Qt::QueuedConnection);
    });
    const auto bits = profile.value(QStringLiteral("bits")).toArray();
    for (int i = 0; i < bits.size(); ++i) {
        auto *row = new QWidget(m_content);
        auto *h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        auto *label = new FluentQt::LineEdit(row);
        auto *color = new FluentQt::LineEdit(row);
        auto *pick = new FluentQt::ToolButton(row);
        pick->setIcon(FluentQt::icon(FluentQt::FluentIcon::Palette));
        label->setText(bits.at(i).toObject().value(QStringLiteral("name")).toString());
        color->setText(bits.at(i).toObject().value(QStringLiteral("color")).toString());
        color->setMaximumWidth(92);
        h->addWidget(label, 1);
        h->addWidget(color);
        h->addWidget(pick);
        addRow(form, QStringLiteral("profile.bit%1").arg(i), QStringLiteral("B%1").arg(i), row);
        const auto commit = [this, publish, i, label, color] {
            auto data = m_project->bitProfiles.value(m_bitProfileName).toObject();
            auto values = data.value(QStringLiteral("bits")).toArray();
            const auto defaults = effectiveBitProfile(m_project->bitProfiles, m_bitProfileName);
            const auto defaultBits = defaults.value(QStringLiteral("bits")).toArray();
            while (values.size() < defaultBits.size())
                values.append(defaultBits.at(values.size()));
            auto bit = values.at(i).toObject();
            bit.insert(QStringLiteral("name"), label->text());
            bit.insert(QStringLiteral("color"), color->text());
            values[i] = bit;
            data.insert(QStringLiteral("width"), defaults.value(QStringLiteral("width")));
            data.insert(QStringLiteral("bits"), values);
            m_project->bitProfiles.insert(m_bitProfileName, data);
            publish(QStringLiteral("bit%1").arg(i));
        };
        connect(label, &QLineEdit::textChanged, this, [commit] { commit(); });
        connect(color, &QLineEdit::textChanged, this, [commit] { commit(); });
        connect(pick, &QToolButton::clicked, this, [this, color] {
            const auto picked = chooseColor(QColor(color->text()), tr("点亮颜色"), this);
            if (picked.isValid())
                color->setText(picked.name());
        });
    }
}
void PropertyEditor::buildProjectForm()
{
    if (!m_project) {
        return;
    }
    QFormLayout *general = addSection(tr("项目"));
    auto *name = new FluentQt::LineEdit(m_content);
    name->setText(m_project->appName);
    connect(name, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_project->appName = text;
        emit projectSettingsChanged(QStringLiteral("appName"));
    });
    addRow(general, QString(), tr("应用名称"), createIconButton(name));

    const auto spin = [this](const char *key, int lo, int hi, int value, const std::function<void(int)> &apply) {
        auto *box = new FluentQt::SpinBox(m_content);
        box->setRange(lo, hi);
        box->setValue(value);
        box->setKeyboardTracking(false);
        connect(box, qOverload<int>(&QSpinBox::valueChanged), this, [this, apply, key](int v) {
            apply(v);
            emit projectSettingsChanged(QLatin1String(key));
        });
        return box;
    };
    addRow(general, QString(), tr("画布宽度"),
           spin("canvasWidth", 100, 9999, m_project->canvasWidth, [this](int v) { m_project->canvasWidth = v; }));
    addRow(general, QString(), tr("画布高度"),
           spin("canvasHeight", 100, 9999, m_project->canvasHeight, [this](int v) { m_project->canvasHeight = v; }));
    addRow(general, QString(), tr("网格大小"),
           spin("gridSize", 1, 100, m_project->gridSize, [this](int v) { m_project->gridSize = v; }));

    const int pointCount = int(m_project->logic.value(QStringLiteral("points")).toArray().size());
    const int alarmCount = int(m_project->logic.value(QStringLiteral("alarms")).toArray().size());
    const QString logicLabel = (pointCount > 0 || alarmCount > 0)
                                   ? tr("工程数据与报警（%1 点 · %2 报警）…").arg(pointCount).arg(alarmCount)
                                   : tr("工程数据与报警…");
    auto *logicLayout = new QHBoxLayout;
    logicLayout->setContentsMargins(0, 0, 0, 0);
    auto *logic = new FluentQt::PushButton(logicLabel, m_content);
    m_projectLogicButton = logic;
    logic->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    fluentToolTip(logic, logicLabel);
    logicLayout->addWidget(logic, 1);
    auto *logicHelp = createFieldHelpButton(FieldHelpTopic::ProjectLogic, m_content);
    logicHelp->setObjectName(QStringLiteral("propertyHelp_logic"));
    logicLayout->addWidget(logicHelp);
    general->addRow(logicLayout);
    connect(logic, &QPushButton::clicked, this, &PropertyEditor::editProjectLogic);
    buildBitProfilesForm();
    QFormLayout *frame = addSection(tr("默认帧格式"));
    auto *hint = new FluentQt::CaptionLabel(tr("链路卡片选择“项目设置”时使用"), m_content);
    hint->setWordWrap(true);
    frame->addRow(hint);
    addReceiveTemplateRow(frame, QStringLiteral("project.receiveTemplate"), ReceiveTarget::Defaults);
    auto *parser = new FluentQt::ComboBox(m_content);
    parser->addItems({QStringLiteral("line"), QStringLiteral("hex"), QStringLiteral("modbus"),
                      QStringLiteral("modbus_tcp"), QStringLiteral("modbus_ascii")});
    parser->setCurrentIndex(std::max(0, parser->findText(m_project->parserType())));
    addRow(frame, QStringLiteral("parser"), tr("解析模式"), parser, QStringLiteral("receive.framing"));

    connect(parser, &FluentQt::ComboBox::currentTextChanged, this, [this](const QString &type) {
        m_project->serial.insert(QStringLiteral("parser"), type);
        updateVisibility();
        emit projectSettingsChanged(QStringLiteral("parser"));
    });
    addFrameRows(
        frame, QString(), [this]() { return m_project->parserConfig(); },
        [this](const QJsonObject &config, const QString &key) {
            m_project->serial.insert(QStringLiteral("parserConfig"), config);
            updateVisibility();
            emit projectSettingsChanged(QStringLiteral("parserConfig.") + key);
        });

    auto *tip = new FluentQt::CaptionLabel(
        tr("操作提示：从左侧拖拽或双击控件添加到画布，选中后在此编辑属性、数据绑定与到期回调；也可点击工具栏「行业模板」（%1）从标杆工位起步，或按 F1 打开离线使用帮助。")
            .arg(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N).toString(QKeySequence::NativeText)),
        m_content);
    tip->setWordWrap(true);
    m_layout->addWidget(tip);
}

void PropertyEditor::editProjectLogic()
{
    const InteractionScope scope(this);
    emit workspaceRequested({}, {});
}

void PropertyEditor::updateProjectLogicSummary()
{
    if (!m_project || !m_projectLogicButton)
        return;
    const int pointCount = int(m_project->logic.value(QStringLiteral("points")).toArray().size());
    const int alarmCount = int(m_project->logic.value(QStringLiteral("alarms")).toArray().size());
    const QString logicLabel = (pointCount > 0 || alarmCount > 0)
                                   ? tr("工程数据与报警（%1 点 · %2 报警）…").arg(pointCount).arg(alarmCount)
                                   : tr("工程数据与报警…");
    if (m_projectLogicButton->text() != logicLabel) {
        m_projectLogicButton->setText(logicLabel);
        fluentToolTip(m_projectLogicButton, logicLabel);
    }
}

void PropertyEditor::applyProjectDraft(const Project &draft, bool syncSceneWidgets)
{
    const bool syncWidgets = syncSceneWidgets && m_scene && draft.widgets != m_scene->widgetsJson();
    m_project->logic = draft.logic;
    m_project->serial = draft.serial;
    m_project->widgets = draft.widgets;
    m_project->frameTemplates = draft.frameTemplates;
    m_project->runtimePolicy = draft.runtimePolicy;
    if (!syncWidgets)
        return;
    const QSignalBlocker blocker(m_scene);
    visitWidgets(draft.widgets, [this](const QJsonObject &widget) {
        if (auto *item = m_scene->findItem(widget.value(QStringLiteral("id")).toString())) {
            const auto binding = widget.value(QStringLiteral("binding")).toObject();
            if (item->binding() != binding)
                item->setBinding(binding);
            const auto props = widget.value(QStringLiteral("properties")).toObject();
            const auto old = item->properties();
            for (auto it = old.begin(); it != old.end(); ++it)
                if (!props.contains(it.key()))
                    item->setPropertyValue(it.key(), QJsonValue::Undefined);
            for (auto it = props.begin(); it != props.end(); ++it)
                if (old.value(it.key()) != it.value())
                    item->setPropertyValue(it.key(), it.value());
        }
        return true;
    });
}

QWidget *PropertyEditor::createIconButton(QWidget *nameField)
{
    auto *row = new QWidget(m_content);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto *button = new FluentQt::ToolButton(row);
    fluentToolTip(button, tr("应用图标"));
    button->setIconSize(QSize(20, 20));
    // The studio's own logo stands for the default icon, which is what an exported application gets.
    const QIcon icon = iconFromFile(m_project->iconPath());
    button->setIcon(icon.isNull() ? QIcon(QStringLiteral(":/fluenthmi/logo.png")) : icon);
    keepSquareBeside(button, nameField);
    nameField->setParent(row);
    layout->addWidget(button);
    layout->addWidget(nameField, 1);

    const auto setIcon = [this](const QString &icon) {
        m_project->icon = icon;
        emit projectSettingsChanged(QString());
        QMetaObject::invokeMethod(this, [this]() { rebuild(); }, Qt::QueuedConnection);
    };
    const auto choose = [this, setIcon]() {
        const QString file =
            QFileDialog::getOpenFileName(this, tr("选择应用图标"), QString(), tr("图片 (*.png *.jpg *.jpeg *.ico)"));
        if (file.isEmpty() || !m_project) {
            return;
        }
        // Stored like an image path: relative to a saved project when inside its folder.
        QString stored = file;
        if (!m_project->filePath.isEmpty()) {
            const QString relative = QDir(m_project->assetBaseDir()).relativeFilePath(file);
            if (!relative.startsWith(QLatin1String(".."))) {
                stored = relative;
            }
        }
        setIcon(stored);
    };
    connect(button, &QToolButton::clicked, this, [this, button, setIcon, choose]() {
        auto *menu = new FluentQt::RoundMenu(this);
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        // The dialog runs an event loop of its own, which may delete the menu: open it once the menu is done.
        connect(menu->addAction(tr("选择图标…")), &QAction::triggered, this,
                [this, choose]() { QMetaObject::invokeMethod(this, choose, Qt::QueuedConnection); });
        QAction *reset = menu->addAction(tr("使用默认图标"));
        reset->setEnabled(!m_project->icon.isEmpty());
        connect(reset, &QAction::triggered, this, [setIcon]() { setIcon(QString()); });
        menu->exec(button->mapToGlobal(QPoint(0, button->height())), true);
    });
    return row;
}

void PropertyEditor::addFrameRows(QFormLayout *form, const QString &prefix, const ConfigRead &read,
                                  const ConfigWrite &write)
{
    addReceiveFrameFields(m_content, read, write,
        [this, form, prefix](const QString &key, const QString &label, QWidget *editor, const QString &help) {
            addRow(form, prefix + key, label, editor, help);
        }, true);
    addReceivePreviewRow(form, prefix + QStringLiteral("preview"));
}

void PropertyEditor::addReceivePreviewRow(QFormLayout *form, const QString &key)
{
    auto *row = new QWidget(m_content);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *edit = new FluentQt::PushButton(tr("编辑帧格式…"), row);
    edit->setObjectName(QStringLiteral("editReceiveFrameFormat"));
    layout->addWidget(edit, 1);
    auto *preview = new FluentQt::PushButton(tr("解析预览…"), row);
    preview->setObjectName(QStringLiteral("previewReceiveFrame"));
    layout->addWidget(preview, 1);
    addRow(form, key, tr("示例报文"), row);
    connect(edit, &QPushButton::clicked, this, [this, edit] {
        openReceiveEditor(m_item ? ReceiveTarget::Connection : ReceiveTarget::Defaults, edit);
    });
    connect(preview, &QPushButton::clicked, this, [this] {
        const auto source = m_project ? receiveSource(m_item ? ReceiveTarget::Connection : ReceiveTarget::Defaults)
            : FrameSource{{}, frameFormat(nullptr, m_item ? m_item->properties() : QJsonObject()), {}, {}, {}};
        const auto &format = source.format;
        const bool grouped = format.type == LinkParser::HexGroup;
        const auto editor = QPointer<PropertyEditor>(this);
        SaveReceivedField save;
        if (m_project)
            save = [editor, sourceId = source.id, grouped](const QString &field, bool json) {
                if (editor)
                    editor->addDataPoint({{QStringLiteral("parseMode"), json ? ParseMode::JsonPath : ParseMode::KeyValue},
                                          {QStringLiteral("sourceCardId"), sourceId},
                                          {json ? QStringLiteral("jsonPath") : QStringLiteral("key"), field}},
                                         grouped ? field.section(u'.', 1) : field);
            };
        const auto entry = m_project ? FrameTemplates::find(m_project->frameTemplates, source.templateId) : std::nullopt;
        if (grouped) {
            openReceiveGroupPreview(format.settings, window(), std::move(save));
        } else if (format.type == QLatin1String("hex")) {
            const auto sample = entry ? parseHex(entry->sample).value_or(QByteArray{}) : QByteArray();
            openReceiveFramePreview(format.settings, window(), sample, std::move(save), entry ? entry->name : QString());
        } else {
            openReceiveTextPreview(format.settings, window(), entry ? entry->sample : QString(), std::move(save));
        }
    });
}

void PropertyEditor::addReceiveEditorRow(QFormLayout *form, const QString &key, ReceiveTarget target)
{
    const bool binds = target == ReceiveTarget::Binding || target == ReceiveTarget::Curve;
    if (binds) {
        auto *fields = new FluentQt::ComboBox(m_content);
        fields->setObjectName(target == ReceiveTarget::Curve ? QStringLiteral("curveTemplateField")
                                                            : QStringLiteral("bindingTemplateField"));
        addRow(form, key + QStringLiteral(".field"), tr("模板字段"), fields);
        connect(fields, &FluentQt::ComboBox::currentIndexChanged, this, [this, fields, target] {
            const QString field = selectedValue(fields);
            if (field.isEmpty() || m_loading)
                return;
            bindReceiveField(target, ReceivedField{field}, receiveSource(target).id);
            emit modified({});
            const int scroll = verticalScrollBar()->value();
            QMetaObject::invokeMethod(this, [this, scroll] {
                rebuild();
                verticalScrollBar()->setValue(scroll);
            }, Qt::QueuedConnection);
        });
    }
    auto *edit = new FluentQt::PushButton(binds ? tr("可视化取值…") : tr("可视化编辑帧格式…"), m_content);
    edit->setObjectName(QStringLiteral("editReceiveFrameFormat"));
    addRow(form, key, binds ? tr("取值与帧格式") : tr("接收帧格式"), edit);
    connect(edit, &QPushButton::clicked, this, [this, target, edit] { openReceiveEditor(target, edit); });
    if (m_project) {
        auto *change = new FluentQt::PushButton(tr("更改来源连接模板…"), m_content);
        change->setObjectName(QStringLiteral("editSourceReceiveTemplates"));
        addRow(form, key + QStringLiteral(".template"), tr("连接帧模板"), change);
        connect(change, &QPushButton::clicked, this, [this, target] {
            const auto source = receiveSource(target);
            if (source.id.isEmpty())
                return;
            const auto card = widgetById(currentWidgets(m_project, m_scene), source.id);
            const auto selected = FrameTemplates::receiveIds(card.value(QStringLiteral("properties")).toObject());
            editReceiveTemplateSelection(m_project->frameTemplates, selected, window(),
                [this, target](const QStringList &ids) { return setReceiveTemplates(target, ids); }, source.id);
        });
    }
}

void PropertyEditor::addTemplateChoiceRow(QFormLayout *form, const QString &key, const QString &label,
                                          const std::function<void(const QString &)> &choose,
                                          const std::function<void()> &manage, const std::function<void()> &chooseGroup)
{
    auto *row = new QWidget(m_content);
    auto *choice = new FluentQt::ComboBox(row);
    choice->setObjectName(key);
    choice->setAccessibleName(label);
    choice->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto *button = new FluentQt::PushButton(tr("管理…"), row);
    button->setObjectName(key + QStringLiteral(".manage"));
    auto *layout = new QHBoxLayout;
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    if (chooseGroup) {
        auto *column = new QVBoxLayout(row);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(6);
        column->addWidget(choice);
        column->addLayout(layout);
        auto *multiple = new FluentQt::PushButton(tr("多选…"), row);
        multiple->setObjectName(QStringLiteral("chooseReceiveTemplateGroup"));
        multiple->setAccessibleName(tr("选择接收模板组"));
        layout->addWidget(multiple);
        connect(multiple, &QPushButton::clicked, this, chooseGroup);
    } else {
        row->setLayout(layout);
        layout->addWidget(choice, 1);
    }
    layout->addWidget(button);
    addRow(form, key, label, row);
    connect(choice, &FluentQt::ComboBox::currentIndexChanged, this, [choice, choose] { choose(selectedValue(choice)); });
    connect(button, &QPushButton::clicked, this, manage);
}

FrameSource PropertyEditor::receiveSource(ReceiveTarget target) const
{
    if (!m_project)
        return {};
    if (target == ReceiveTarget::Defaults)
        return defaultFrameSource(*m_project);
    if (target == ReceiveTarget::Connection)
        return cardFrameSource(*m_project, m_item->widgetId(), m_item->properties());
    const auto binding = target == ReceiveTarget::Curve ? chartCurveBinding(m_item->properties(), editorCurve(*m_item))
        : target == ReceiveTarget::Observer ? m_item->properties() : m_item->binding();
    const auto transport = target == ReceiveTarget::Observer ? widgetReceiveTransport(m_item->typeName())
        : bindingRouteTransport(binding.value(QStringLiteral("parseMode")).toString(ParseMode::KeyValue));
    return frameSource(m_project, currentWidgets(m_project, m_scene), binding, transport);
}

void PropertyEditor::manageFrameTemplates(const LinkParser::Format &seed, const QString &selected)
{
    if (isSignalConnected(QMetaMethod::fromSignal(&PropertyEditor::workspaceRequested))) {
        emit workspaceRequested(QStringLiteral("frames"), selected);
        return;
    }
    Project draft = *m_project;
    draft.widgets = currentWidgets(m_project, m_scene);
    if (!editFrameTemplateLibrary(&draft, window(), seed, selected))
        return;
    applyProjectDraft(draft);
    emit projectSettingsChanged({});
    const int scroll = verticalScrollBar()->value();
    QMetaObject::invokeMethod(this, [this, scroll] {
        rebuild();
        verticalScrollBar()->setValue(scroll);
    }, Qt::QueuedConnection);
}

void PropertyEditor::addReceiveTemplateRow(QFormLayout *form, const QString &key, ReceiveTarget target)
{
    if (!m_project)
        return;
    std::function<void()> chooseGroup;
    if (target != ReceiveTarget::Defaults && hasMultipleHexTemplates(m_project->frameTemplates)) {
        chooseGroup = [this, target] {
            const auto selected = m_project->linkReceiveTemplateIds(m_item->properties());
            editReceiveTemplateSelection(m_project->frameTemplates, selected, window(),
                [this, target](const QStringList &ids) { return setReceiveTemplates(target, ids); });
        };
    }
    addTemplateChoiceRow(form, key, tr("接收帧模板"), [this, target](const QString &id) {
        setReceiveTemplate(target, id);
    }, [this, target] {
        const auto source = receiveSource(target);
        manageFrameTemplates(source.format, source.templateId);
    }, chooseGroup);
}

bool PropertyEditor::updateReceiveTemplateRow(const QString &key, ReceiveTarget target, bool active)
{
    const auto source = active ? receiveSource(target) : FrameSource{};
    const bool resolved = !source.format.type.isEmpty();
    const bool editable = LinkParser::hasEditableFraming(source.format.type) || source.format.type == LinkParser::HexGroup;
    auto *row = m_rows.value(key).second;
    if (qobject_cast<QPushButton *>(row)) {
        setRowVisible(key, resolved && !source.id.isEmpty() && !m_project->frameTemplates.isEmpty());
        return editable;
    }
    const bool visible = resolved || !source.error.isEmpty();
    setRowVisible(key, visible);
    if (visible && row) {
        auto *choice = row->findChild<FluentQt::ComboBox *>();
        const auto inherited = source.localTemplateId.isEmpty() && !source.templateId.isEmpty()
            ? FrameTemplates::find(m_project->frameTemplates, source.templateId) : std::nullopt;
        const QString automatic = !resolved ? tr("请先选择来源连接")
            : inherited ? tr("跟随工程（%1）").arg(inherited->name)
            : tr("独立配置");
        fillFrameTemplates(choice, m_project->frameTemplates, source.localTemplateId, automatic);
        if (source.format.type == LinkParser::HexGroup) {
            const QSignalBlocker blocker(choice);
            const auto count = source.format.settings.value(LinkParser::GroupTemplates).toArray().size();
            choice->addItem(tr("接收模板组 · %1 个").arg(count), {}, QString());
            choice->setCurrentIndex(choice->count() - 1);
            choice->setItemEnabled(choice->currentIndex(), false);
        }
        choice->setEnabled(resolved && !m_project->frameTemplates.isEmpty());
        choice->setToolTip(source.id.isEmpty() ? QString() : tr("此选择应用到来源连接 %1").arg(source.id));
        if (auto *multiple = row->findChild<FluentQt::PushButton *>(QStringLiteral("chooseReceiveTemplateGroup")))
            multiple->setVisible(resolved && !source.id.isEmpty() && hasMultipleHexTemplates(m_project->frameTemplates));
    }
    return editable;
}

bool PropertyEditor::updateTemplateFieldPicker(const QString &row, ReceiveTarget target, FluentQt::ComboBox *mode,
                                              const QString &parseMode, const QString &currentField)
{
    const auto source = usesFreeFrame(parseMode) ? receiveSource(target) : FrameSource{};
    const bool group = source.format.type == LinkParser::HexGroup;
    const bool usesTemplate = group || (!source.templateId.isEmpty() && source.format.type == QLatin1String("hex"));
    if (mode) {
        const QSignalBlocker blocker(mode);
        const auto setText = [mode](const QString &value, const QString &text) {
            const auto index = mode->findData(value);
            if (index >= 0 && mode->itemText(index) != text)
                mode->setItemText(index, text);
        };
        setText(ParseMode::KeyValue, usesTemplate ? tr("按模板字段取值") : translated(ParseMode::KeyValue));
        setText(ParseMode::HexBytes, usesTemplate ? tr("手动按字节取值") : translated(ParseMode::HexBytes));
    }

    const bool byTemplate = usesTemplate && parseMode == ParseMode::KeyValue;
    const bool byBytes = usesTemplate && parseMode == ParseMode::HexBytes;
    QList<QPair<QString, QString>> names;
    if (byTemplate || byBytes) {
        if (group) {
            if (const auto variants = hexFrameVariants(source.format.settings))
                for (const auto &variant : *variants)
                    for (const auto &field : variant.frame.fields) {
                        const auto label = QStringLiteral("%1 · %2").arg(variant.name, field.name);
                        names.append({hexTemplateFieldKey(variant.id, field.name), label});
                        if (field.name == currentField && variant.unqualifiedFields.contains(field.name))
                            names.append({field.name, label});
                    }
        } else if (const auto config = hexFrameConfig(source.format.settings)) {
            for (const auto &field : config->fields)
                if (!field.name.isEmpty())
                    names.append({field.name, field.name});
        }
    }
    const bool visible = byTemplate || (byBytes && !names.isEmpty());
    setRowVisible(row, visible);
    if (visible) {
        auto *fields = static_cast<FluentQt::ComboBox *>(m_rows.value(row).second);
        const QSignalBlocker blocker(fields);
        fields->clear();
        fields->addItem(names.isEmpty() ? tr("模板尚未定义字段") : tr("选择模板字段"), {}, QString());
        fields->setItemEnabled(0, false);
        for (const auto &[key, label] : names)
            if (fields->findData(key) < 0)
                fields->addItem(label, {}, key);
        if (byTemplate && !currentField.isEmpty() && !selectValue(fields, currentField)) {
            fields->addItem(tr("%1（字段不可用）").arg(currentField), {}, currentField);
            fields->setCurrentIndex(fields->count() - 1);
            fields->setItemEnabled(fields->currentIndex(), false);
        }
        fields->setEnabled(!names.isEmpty());
    }
    return byTemplate;
}

void PropertyEditor::setReceiveTemplate(ReceiveTarget target, const QString &id)
{
    setReceiveTemplates(target, id.isEmpty() ? QStringList{} : QStringList{id});
}

bool PropertyEditor::setReceiveTemplates(ReceiveTarget target, const QStringList &ids)
{
    const auto source = receiveSource(target);
    if (source.format.type.isEmpty())
        return false;
    const auto id = ids.size() == 1 ? ids.first() : QString();
    const bool group = ids.size() > 1;
    if (!group && source.format.type != LinkParser::HexGroup && source.localTemplateId == id)
        return true;
    Project before = *m_project;
    before.widgets = currentWidgets(m_project, m_scene);
    Project draft = before;
    QJsonObject changes;
    bool staged = false;
    if (source.id.isEmpty()) {
        draft.serial.insert(FrameTemplates::ReceiveId, id);
    } else {
        const auto props = target == ReceiveTarget::Connection ? m_item->properties()
            : widgetById(before.widgets, source.id).value(QStringLiteral("properties")).toObject();
        const auto selected = FrameTemplates::receiveIds(props);
        if (QSet<QString>(selected.cbegin(), selected.cend()) == QSet<QString>(ids.cbegin(), ids.cend()))
            return true;
        changes = {{FrameTemplates::ReceiveId, id},
                   {FrameTemplates::ReceiveIds, group ? QJsonArray::fromStringList(ids) : QJsonArray{}}};
        staged = updateFrameProperties(draft.widgets, source.id, changes);
        if (!staged && target != ReceiveTarget::Connection)
            return false;
    }
    if (!confirmReceiveTemplateSelection(before, draft, source.id, window())) {
        updateVisibility();
        return false;
    }
    applyProjectDraft(draft);
    if (target == ReceiveTarget::Connection && (!m_scene || !staged))
        for (auto it = changes.cbegin(); it != changes.cend(); ++it)
            m_item->setPropertyValue(it.key(), it.value());
    emit projectSettingsChanged({});
    if (target != ReceiveTarget::Connection && target != ReceiveTarget::Defaults) {
        updateVisibility();
        return true;
    }
    const int scroll = verticalScrollBar()->value();
    QMetaObject::invokeMethod(this, [this, scroll] {
        rebuild();
        verticalScrollBar()->setValue(scroll);
    }, Qt::QueuedConnection);
    return true;
}

void PropertyEditor::openReceiveEditor(ReceiveTarget target, QWidget *anchor)
{
    if (!m_project)
        return;
    const bool curve = target == ReceiveTarget::Curve;
    const bool binds = curve || target == ReceiveTarget::Binding;
    const QPointer<CanvasItem> item = m_item;
    const int curveIndex = curve ? editorCurve(*item) : 0;
    auto values = binds ? std::optional<ReceiveValueSettings>{{
        curve ? chartCurveBinding(item->properties(), curveIndex) : item->binding(), item->typeName(), m_bindingOnly}}
        : std::nullopt;

    Project draft = *m_project;
    draft.widgets = currentWidgets(m_project, m_scene);
    auto source = receiveSource(target);
    if (!source.error.isEmpty()) {
        emit message(tr("接收帧格式"), source.error, true);
        return;
    }
    const bool group = source.format.type == LinkParser::HexGroup;
    if (group) {
        const auto key = values ? values->binding.value(QStringLiteral("key")).toString() : QString();
        source.templateId = chooseReceiveTemplate(source.format.settings, key, anchor);
        if (source.templateId.isEmpty())
            return;
        source.format = FrameTemplates::find(draft.frameTemplates, source.templateId)->format;
        const auto prefix = hexTemplateFieldKey(source.templateId, {});
        if (values && key.startsWith(prefix))
            values->binding.insert(QStringLiteral("key"), key.mid(prefix.size()));
    }
    if (!LinkParser::hasEditableFraming(source.format.type))
        return;
    const auto entry = FrameTemplates::find(draft.frameTemplates, source.templateId);
    const QString scope = entry ? tr("模板 %1 · 引用它的接收和发送共用").arg(entry->name) : source.id.isEmpty()
        ? tr("编辑工程默认帧格式 · 使用项目设置的连接共用")
        : tr("编辑连接 %1 的帧格式 · 该连接上的数据点、控件和曲线共用").arg(source.id);
    const auto updated = entry
        ? editProjectFrameTemplate(draft, source.templateId, source.format, scope, values, window())
        : editReceiveFrameFormat(source.format, scope, values, window());
    if (!updated)
        return;
    const auto &format = updated->format;
    const bool changed = source.format.type != format.type || source.format.settings != format.settings ||
        (entry && (updated->sample != entry->sample || updated->templateName != entry->name));
    auto patch = updated->bindingChanges;
    if (group && patch.contains(QStringLiteral("key")))
        patch.insert(QStringLiteral("key"), hexTemplateFieldKey(source.templateId, patch.value(QStringLiteral("key")).toString()));
    if (!changed && patch.isEmpty())
        return;
    if (changed && !entry) {
        if (source.id.isEmpty()) {
            draft.serial.insert(QStringLiteral("parser"), format.type);
            draft.serial.insert(QStringLiteral("parserConfig"), format.settings);
        } else if (!updateFrameProperties(draft.widgets, source.id,
                       {{QStringLiteral("defaultParser"), format.type}, {QStringLiteral("parserConfig"), format.settings}}) &&
                   target == ReceiveTarget::Connection) {
            item->setPropertyValue(QStringLiteral("defaultParser"), format.type);
            item->setPropertyValue(QStringLiteral("parserConfig"), format.settings);
        }
    }
    applyProjectDraft(draft);
    if (item && !patch.isEmpty()) {
        const QString modeKey = QStringLiteral("parseMode");
        const auto mode = patch.value(modeKey).toString(values->binding.value(modeKey).toString(ParseMode::KeyValue));
        const auto field = mode == ParseMode::JsonPath ? QStringLiteral("jsonPath") : QStringLiteral("key");
        if (!source.id.isEmpty() && (patch.contains(modeKey) || (mode != ParseMode::HexBytes && patch.contains(field))))
            patch.insert(QStringLiteral("sourceCardId"), source.id);
        if (curve) {
            const auto prefix = QStringLiteral("_curve_%1_").arg(curveIndex);
            for (auto it = patch.cbegin(); it != patch.cend(); ++it)
                item->setPropertyValue(prefix + it.key(), it.value());
        } else {
            auto binding = item->binding();
            for (auto it = patch.cbegin(); it != patch.cend(); ++it)
                binding.insert(it.key(), it.value());
            item->setBinding(binding);
        }
    }
    emit projectSettingsChanged({});
    const int scroll = verticalScrollBar()->value();
    QMetaObject::invokeMethod(this, [this, scroll] {
        rebuild();
        verticalScrollBar()->setValue(scroll);
    }, Qt::QueuedConnection);
}

void PropertyEditor::bindReceiveField(ReceiveTarget target, const ReceivedField &field, const QString &sourceId)
{
    const QString mode = field.jsonPath ? ParseMode::JsonPath : ParseMode::KeyValue;
    const QString key = field.jsonPath ? QStringLiteral("jsonPath") : QStringLiteral("key");
    if (target == ReceiveTarget::Curve) {
        const auto prefix = QStringLiteral("_curve_%1_").arg(editorCurve(*m_item));
        m_item->setPropertyValue(prefix + QStringLiteral("parseMode"), mode);
        m_item->setPropertyValue(prefix + key, field.key);
        if (!sourceId.isEmpty())
            m_item->setPropertyValue(prefix + QStringLiteral("sourceCardId"), sourceId);
        return;
    }
    auto binding = m_item->binding();
    binding.insert(QStringLiteral("parseMode"), mode);
    binding.insert(key, field.key);
    if (!sourceId.isEmpty())
        binding.insert(QStringLiteral("sourceCardId"), sourceId);
    m_item->setBinding(binding);
}

void PropertyEditor::addDataPoint(QJsonObject binding, const QString &suggestedName, CanvasItem *boundItem)
{
    if (!m_project)
        return;
    const InteractionScope scope(this);
    Project draft = *m_project;
    draft.widgets = currentWidgets(m_project, m_scene);
    auto points = draft.logic.value(QStringLiteral("points")).toArray();
    const auto names = dataPointNames(m_project);
    QString name;
    for (const auto &value : points) {
        const auto point = value.toObject();
        if (point.value(QStringLiteral("binding")).toObject() == binding) {
            name = point.value(QStringLiteral("name")).toString();
            break;
        }
    }
    const QPointer<CanvasItem> target(boundItem);
    if (name.isEmpty()) {
        const QString prefix = suggestedName.trimmed().isEmpty() ? QStringLiteral("Point") : suggestedName.trimmed();
        name = prefix;
        for (int i = 2; names.contains(name); ++i)
            name = prefix + QString::number(i);
        QJsonObject point{{QStringLiteral("name"), name}, {QStringLiteral("binding"), std::move(binding)}};
        if (!editDevicePoint(&draft, &point, QApplication::activeModalWidget() ? QApplication::activeModalWidget() : window(), true))
            return;
        name = point.value(QStringLiteral("name")).toString();
        points = draft.logic.value(QStringLiteral("points")).toArray();
        points.append(point);
        draft.logic.insert(QStringLiteral("points"), points);
        applyProjectDraft(draft);
    }
    if (target)
        target->setBinding({{QStringLiteral("parseMode"), ParseMode::DataPoint}, {QStringLiteral("key"), name}});
    emit projectSettingsChanged({});
    emit message(tr("工程数据点"), tr("已准备好数据点 %1").arg(name), false);
    QMetaObject::invokeMethod(this, [this] { rebuild(); }, Qt::QueuedConnection);
}

void PropertyEditor::setFrameRowsVisible(const QString &prefix, const QString &mode)
{
    const auto config = m_item ? cardFrameConfig() : m_project->parserConfig();
    const auto source = receiveSource(m_item ? ReceiveTarget::Connection : ReceiveTarget::Defaults);
    const bool manual = source.localTemplateId.isEmpty();
    updateReceiveFrameFields({mode, config}, [this, &prefix, manual](const QString &key, bool visible) {
        setRowVisible(prefix + key, manual && visible);
    });
    setRowVisible(prefix + QStringLiteral("preview"), LinkParser::hasEditableFraming(manual ? mode : source.format.type));
}

QJsonObject PropertyEditor::cardFrameConfig() const
{
    return frameFormat(m_project, m_item->properties()).settings;
}

// ---------------------------------------------------------------------------
// Item properties
// ---------------------------------------------------------------------------

QString PropertyEditor::storageKey(const QString &name) const
{
    if (!m_item) {
        return name;
    }
    if (usesChartSeries(m_item->typeName(), m_item->properties()) && curveFields().contains(name)) {
        const int curve = editorCurve(*m_item);
        return QStringLiteral("_curve_%1_%2").arg(curve).arg(curveFields().value(name));
    }
    if (m_item->typeName() == QLatin1String("TabWidget") && name == QLatin1String("tabLayout")) {
        return QStringLiteral("_tabLayout_%1").arg(m_item->editorPage());
    }
    return name;
}

QJsonValue PropertyEditor::itemValue(const PropDef &def) const
{
    const QString key = storageKey(def.name);
    const QJsonValue stored = m_item->properties().value(key);
    if (!stored.isUndefined() && !stored.isNull()) {
        return stored;
    }
    if (def.name == QLatin1String("curveName") && !isTimingChart(m_item->typeName()))
        return chartCurveName(m_item->properties(), editorCurve(*m_item));
    if (def.name == QLatin1String("curveYAxis")) {
        const QJsonValue legacy =
            m_item->properties().value(QStringLiteral("_curve_%1_curveYAxis").arg(editorCurve(*m_item)));
        if (!legacy.isUndefined() && !legacy.isNull())
            return legacy;
    }
    if (def.name == u"canTpIntervalMs")
        return CanTransportMode::defaultIntervalMs(m_item->propertyValue(QStringLiteral("canTransport")).toString());
    return def.defaultValue;
}

void PropertyEditor::commitProperty(const QString &name, const QJsonValue &value, const QString &detail)
{
    if (m_loading || !m_item) {
        return;
    }
    if ((name==QLatin1String("commandMode") || name==QLatin1String("curveParseMode")) && value.toString()==QLatin1String("S7")) {
        const QString objectName = name==QLatin1String("commandMode") ? QStringLiteral("s7Command") : QStringLiteral("curveS7");
        const auto *def=m_item->meta().prop(objectName);
        if(def && !m_item->properties().contains(storageKey(objectName)))m_item->setPropertyValue(storageKey(objectName),def->defaultValue);
    }
    if ((name == QLatin1String("commandMode") || name == QLatin1String("curveParseMode")) &&
        value.toString() == ParseMode::OpcUa) {
        const QString objectName =
            name == QLatin1String("commandMode") ? QStringLiteral("opcuaCommand") : QStringLiteral("curveOpcUa");
        const auto *def = m_item->meta().prop(objectName);
        if (def && !m_item->properties().contains(storageKey(objectName)))
            m_item->setPropertyValue(storageKey(objectName), def->defaultValue);
    }
    if (name == QLatin1String("commandMode") || name == QLatin1String("curveParseMode")) {
        const QString modeStr = value.toString();
        const bool isCmd = name == QLatin1String("commandMode");
        const QString objectName =
            modeStr == ParseMode::Mc       ? (isCmd ? QStringLiteral("mcCommand") : QStringLiteral("curveMc"))
            : modeStr == ParseMode::Scpi   ? (isCmd ? QStringLiteral("scpiCommand") : QStringLiteral("curveScpi"))
            : modeStr == ParseMode::Plugin ? (isCmd ? QStringLiteral("pluginCommand") : QStringLiteral("curvePlugin"))
            : modeStr == ParseMode::Ads    ? (isCmd ? QStringLiteral("adsCommand") : QStringLiteral("curveAds"))
                                           : QString();
        if (!objectName.isEmpty()) {
            if (const auto *def = m_item->meta().prop(objectName);
                def && !m_item->properties().contains(storageKey(objectName))) {
                m_item->setPropertyValue(storageKey(objectName), def->defaultValue);
            } else if (objectName == QLatin1String("curveAds") &&
                       !m_item->properties().contains(storageKey(objectName))) {
                m_item->setPropertyValue(storageKey(objectName),
                                         QJsonObject{{QStringLiteral("address"), QStringLiteral("MAIN.fValue")},
                                                     {QStringLiteral("dataType"), QStringLiteral("float32")},
                                                     {QStringLiteral("periodMs"), 0}});
            }
        }
    }
    const QString key = storageKey(name);
    if (name == QLatin1String("curveYAxis") && usesChartSeries(m_item->typeName(), m_item->properties())) {
        const QString legacyKey = QStringLiteral("_curve_%1_curveYAxis").arg(editorCurve(*m_item));
        if (m_item->properties().contains(legacyKey))
            m_item->setPropertyValue(legacyKey, QJsonValue::Undefined);
    }
    const QString previousTpMode = name == u"canTransport" ? m_item->propertyValue(key).toString() : QString();
    const bool templateContextChanged = m_item->meta().prop(QStringLiteral("commandInputs")) &&
        (name == QLatin1String("commandInputs") || name == QLatin1String("commandMode") ||
         name == QLatin1String("canId") || name == QLatin1String("commandTargetId") || name == u"commandEndpoint");
    const auto previous = templateContextChanged ? m_item->properties() : QJsonObject{};
    const int curves = chartCurveCount(m_item->typeName(), m_item->properties());
    const QString endpoint = endpointProperty(name);
    // A new card starts with its own default destination. A mode change keeps the
    // existing scope until the operator explicitly replaces or clears it.
    if (!endpoint.isEmpty() && m_item->propertyValue(key).toString() != value.toString() &&
        m_rows.contains(endpoint)) {
        m_item->setPropertyValue(storageKey(endpoint), QJsonValue(QJsonValue::Undefined));
        auto *edit = static_cast<QLineEdit *>(m_rows.value(endpoint).second);
        const QSignalBlocker blocker(edit);
        edit->clear();
    }
    m_item->setPropertyValue(key, value);
    if (m_item->typeName() == u"PushButton" && (name == u"triggerMode" || name == u"commandMode" || name == u"mbFunc") &&
        CommandEncoder::usesMomentaryRelease(m_item->properties())) {
        const auto mode = m_item->propertyValue(QStringLiteral("commandMode")).toString();
        const auto release = QStringLiteral("releaseCommand");
        if ((mode == u"Modbus" || mode == u"S7" || mode == ParseMode::OpcUa || mode == ParseMode::Mc ||
             mode == ParseMode::Scpi || mode == ParseMode::Plugin || mode == ParseMode::Ads) &&
            m_item->propertyValue(release).toString().trimmed().isEmpty()) {
            m_item->setPropertyValue(release, QStringLiteral("0"));
            if (auto *edit = qobject_cast<QLineEdit *>(m_rows.value(release).second)) {
                const QSignalBlocker blocker(edit);
                edit->setText(QStringLiteral("0"));
            }
        }
    }
    if (name == u"canTransport" && value.toString() != previousTpMode) {
        const QString intervalKey = QStringLiteral("canTpIntervalMs");
        const int oldDefault = CanTransportMode::defaultIntervalMs(previousTpMode);
        const int interval = m_item->properties().value(intervalKey).toInt(oldDefault);
        const int newDefault = CanTransportMode::defaultIntervalMs(value.toString());
        if (interval == oldDefault) {
            m_item->setPropertyValue(intervalKey, newDefault);
            if (auto *spin = qobject_cast<QSpinBox *>(m_rows.value(intervalKey).second)) {
                const QSignalBlocker blocked(spin);
                spin->setValue(newDefault);
            }
        }
    }
    if ((name == u"commandMode" || name == u"canId" || name == u"commandTargetId" || name == u"commandEndpoint") &&
        m_item->meta().prop(QStringLiteral("canId")) &&
        m_item->propertyValue(QStringLiteral("commandMode")).toString() == QLatin1String("CAN")) {
        const auto props = m_item->properties();
        if (CommandEncoder::usesFrameFields(props) || !props.value(FrameTemplates::SendValueField).toString().isEmpty()) {
            const auto names = canNames(m_project, currentWidgets(m_project, m_scene),
                                        {props.value(QStringLiteral("commandTargetId")).toString(),
                                         props.value(QStringLiteral("commandEndpoint")).toString()});
            if (!canTargetKind(names, props.value(QStringLiteral("canId")).toString()).usesRawEncoding) {
                if (props.contains(FrameTemplates::SendFieldsEnabled))
                    m_item->setPropertyValue(FrameTemplates::SendFieldsEnabled, false);
                if (props.contains(FrameTemplates::SendValueField))
                    m_item->setPropertyValue(FrameTemplates::SendValueField, QString());
            }
        }
    }
    if (templateContextChanged)
        updateDefaultFrameTemplate(previous);
    if (name == QLatin1String("bitProfile") && m_scene && m_project)
        m_scene->setBitProfiles(m_project->bitProfiles);
    if (name == QLatin1String("mbFunc")) {
        const auto spec = CommandEncoder::modbusFunctionSpec(CommandEncoder::functionCode(value.toString()));
        const QString dataType = m_item->propertyValue(QStringLiteral("mbDataType")).toString();
        if (!spec.dataTypes.isEmpty() && !spec.dataTypes.contains(dataType))
            m_item->setPropertyValue(QStringLiteral("mbDataType"), spec.dataTypes.first());
        if (m_item->meta().prop(QStringLiteral("mbValue"))) {
            bool number = false;
            const int amount = m_item->propertyValue(QStringLiteral("mbValue")).toVariant().toString().toInt(&number);
            if ((spec.argument == CommandEncoder::ModbusArgument::ReadCount &&
                 (!number || amount < 1 || amount > spec.maximumCount)) ||
                (spec.argument == CommandEncoder::ModbusArgument::Coil && (!number || (amount != 0 && amount != 1))))
                m_item->setPropertyValue(QStringLiteral("mbValue"), QStringLiteral("1"));
        }
    }
    if (m_item->typeName() == QLatin1String("CanConfigCard") &&
        (name == QLatin1String("defaultAdapter") || name == QLatin1String("zlgModel"))) {
        const auto caps = CanAdapter::caps(m_item->propertyValue(QStringLiteral("defaultAdapter")).toString(),
                                           m_item->propertyValue(QStringLiteral("zlgModel")).toString());
        const QString channel = QStringLiteral("defaultChannel");
        if (caps.channelCount > 0 && m_item->propertyValue(channel).toInt() >= caps.channelCount)
            m_item->setPropertyValue(channel, caps.channelCount - 1);
        const auto fitPreset = [this](const QString &field, const QStringList &presets) {
            if (!presets.isEmpty() && !presets.contains(m_item->propertyValue(field).toString())) {
                const QString fallback = m_item->meta().prop(field)->defaultValue.toString();
                m_item->setPropertyValue(field, presets.contains(fallback) ? fallback : presets.first());
            }
        };
        fitPreset(QStringLiteral("defaultBitrate"), caps.nominalBitrates);
        fitPreset(QStringLiteral("defaultDataBitrate"), caps.dataBitrates);
    }
    if (name == QLatin1String("curveName") || name == QLatin1String("curveKey") || name == QLatin1String("curveParseMode")) {
        if (auto *box = qobject_cast<FluentQt::ComboBox *>(m_rows.value(QStringLiteral("currentCurve")).second)) {
            const int index = box->currentIndex();
            if (index >= 0)
                box->setItemText(index, editorCurveChoice(*m_item, index));
        }
    }
    // These change which per-curve / per-page values, or which fields, the form shows;
    // defaultParser decides whether a link card has a frame format section, and what it starts from.
    static const QSet<QString> structural = {QStringLiteral("bitProfile"), QStringLiteral("currentCurve"),
                                             QStringLiteral("curveCount"), TimingSource::Property,
                                             QStringLiteral("tabNames"),
                                             QStringLiteral("defaultParser"), QStringLiteral("options"),
                                             QStringLiteral("recordColumns"), QStringLiteral("commandInputs"), QStringLiteral("enumTable"),
                                             QStringLiteral("colorRanges"),
                                             QStringLiteral("feedbackMode"), QStringLiteral("parameterName"),
                                             QStringLiteral("inputSource"), QStringLiteral("segmentMode")};
    const bool modbusEditorChanged = (name == QLatin1String("mbFunc") || name == QLatin1String("mbDataType")) &&
                                     m_item->meta().prop(QStringLiteral("mbValue"));
    const bool numberEditorChanged = m_item->meta().typeName == QLatin1String("SpinBox") &&
                                     (name == QLatin1String("numberMode") || name == QLatin1String("decimals"));
    if (structural.contains(name) || modbusEditorChanged || numberEditorChanged) {
        if (name == QLatin1String("curveCount")) {
            const int count = chartCurveCount(m_item->typeName(), m_item->properties());
            // Added curves are named in the interface language, as a new chart's first one is.
            for (int i = curves; !isTimingChart(m_item->typeName()) && i < count; ++i) {
                const QString curveName = QStringLiteral("_curve_%1_name").arg(i);
                if (m_item->properties().value(curveName).isUndefined()) {
                    m_item->setPropertyValue(curveName, tr("曲线%1").arg(i + 1));
                }
            }
            if (m_item->propertyValue(QStringLiteral("currentCurve")).toInt(0) >= count) {
                m_item->setPropertyValue(QStringLiteral("currentCurve"), count - 1);
            }
        }
        const int scrollPosition = verticalScrollBar()->value();
        const QPointer<CanvasItem> item = m_item;
        QMetaObject::invokeMethod(this, [this, item, scrollPosition] {
            if (item && item == m_item) {
                rebuild();
                verticalScrollBar()->setValue(scrollPosition);
            }
        }, Qt::QueuedConnection);
        emit modified(QStringLiteral("property:%1:%2:%3").arg(m_item->widgetId(), key, detail));
        return;
    }
    if (m_geometry[3] && m_item->isLinkCard()) { // its rows (displayMode) set how short it may be
        m_loading = true;
        m_geometry[3]->setMinimum(int(std::ceil(m_item->minimumHeight())));
        m_loading = false;
        refreshGeometry();
    }
    refreshGeometry();
    refreshNumericRows();
    updateVisibility();
    emit modified(QStringLiteral("property:%1:%2:%3").arg(m_item->widgetId(), key, detail));
}

void PropertyEditor::refreshGeometry()
{
    if (!m_item || !m_geometry[0]) {
        return;
    }
    m_loading = true;
    m_geometry[2]->setMinimum(int(std::ceil(m_item->minimumWidth())));
    m_geometry[3]->setMinimum(int(std::ceil(m_item->minimumHeight())));
    const int values[4] = {qRound(m_item->pos().x()), qRound(m_item->pos().y()), qRound(m_item->size().width()),
                           qRound(m_item->size().height())};
    for (int i = 0; i < 4; ++i) {
        m_geometry[i]->setValue(values[i]);
    }
    m_loading = false;
}

void PropertyEditor::refreshNumericRows()
{
    const auto range = widgetValueRange(m_item->meta(), m_item->properties());
    if (!range && !m_item->meta().prop(QStringLiteral("bitProfile")))
        return;
    for (const char *field : {"minimum", "maximum", "value"}) {
        const QString key = QLatin1String(field);
        QWidget *editor = m_rows.value(key).second;
        if (!editor)
            continue;
        const bool valueRow = key == QLatin1String("value");
        const QVariant value = m_item->propertyValue(key).toVariant();
        const QSignalBlocker blocker(editor);
        if (auto *spin = qobject_cast<QSpinBox *>(editor)) {
            if (valueRow && m_item->meta().prop(QStringLiteral("bitProfile"))) {
                const int width = bitProfileWidth(m_project ? m_project->bitProfiles : QJsonObject{},
                    m_item->propertyValue(QStringLiteral("bitProfile")).toString());
                spin->setRange(0, (1 << width) - 1);
            } else if (valueRow && range) {
                spin->setRange(int(std::ceil(range->minimum)), int(std::floor(range->maximum)));
            }
            spin->setValue(value.toInt());
        } else if (auto *spin = qobject_cast<QDoubleSpinBox *>(editor)) {
            if (valueRow && range)
                spin->setRange(range->minimum, range->maximum);
            spin->setValue(value.toDouble());
        }
    }
}

void PropertyEditor::addPageRows(QFormLayout *form)
{
    const QStringList names = tabNames(m_item->propertyValue(QStringLiteral("tabNames")).toString());
    const int current = m_item->editorPage();
    auto *pages = new FluentQt::ComboBox(m_content);
    pages->setObjectName(QStringLiteral("tabPageSelector"));
    pages->addItems(names);
    pages->setCurrentIndex(current);
    connect(pages, &FluentQt::ComboBox::currentIndexChanged, m_item, &CanvasItem::setEditorPage);
    addRow(form, QStringLiteral("editorPage"), tr("当前编辑页"), pages);
    auto *startup = new FluentQt::ComboBox(m_content);
    startup->setObjectName(QStringLiteral("tabStartupPage"));
    startup->addItems(names);
    startup->setCurrentIndex(clampTabIndex(m_item->propertyValue(QStringLiteral("currentTab")).toInt(0),
                                          int(names.size())));
    connect(startup, &FluentQt::ComboBox::currentIndexChanged, this,
            [this](int index) { commitProperty(QStringLiteral("currentTab"), index); });
    addRow(form, QStringLiteral("currentTab"), tr("运行时启动页"), startup);

    const auto finish = [this]() {
        emit modified(QString());
        QMetaObject::invokeMethod(this, [this]() { rebuild(); }, Qt::QueuedConnection);
    };
    auto *name = new FluentQt::LineEdit(m_content);
    name->setObjectName(QStringLiteral("tabPageName"));
    name->setText(names.at(current));
    connect(name, &QLineEdit::editingFinished, this, [this, name, current, finish]() {
        if (m_item && m_item->renamePage(current, name->text())) {
            finish();
        } else if (m_item) {
            name->setText(tabNames(m_item->propertyValue(QStringLiteral("tabNames")).toString()).value(current));
        }
    });
    addRow(form, QStringLiteral("tabNames"), tr("页面名称"), name);

    auto *actions = new QWidget(m_content);
    auto *layout = new QHBoxLayout(actions);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    const auto button = [actions, layout](const QString &objectName, FluentQt::FluentIcon icon, const QString &label) {
        auto *control = new FluentQt::ToolButton(actions);
        control->setObjectName(objectName);
        control->setIcon(FluentQt::icon(icon));
        control->setAccessibleName(label);
        fluentToolTip(control, label);
        layout->addWidget(control);
        return control;
    };
    auto *add = button(QStringLiteral("addTabPage"), FluentQt::FluentIcon::Add, tr("添加页面"));
    connect(add, &QToolButton::clicked, this, [this, finish]() {
        if (m_item && m_item->addPage() >= 0)
            finish();
    });
    auto *remove = button(QStringLiteral("removeTabPage"), FluentQt::FluentIcon::Remove, tr("删除当前页面"));
    remove->setEnabled(names.size() > 1);
    const auto remapScopes = [this, current, count = names.size()](int destination) {
        if (!m_project || !m_project->logic.contains(QStringLiteral("rules")))
            return;
        QList<int> order;
        for (int i = 0; i < count; ++i)
            order.append(i);
        if (destination < 0)
            order.removeAt(current);
        else
            order.move(current, destination);
        auto rules = m_project->logic.value(QStringLiteral("rules")).toArray();
        for (auto entry : rules) {
            auto rule = entry.toObject();
            const auto trigger = rule.value(QStringLiteral("trigger")).toString();
            if ((!AutomationTrigger::isPage(trigger) && trigger != AutomationTrigger::Periodic) ||
                rule.value(QStringLiteral("tabWidgetId")).toString() != m_item->widgetId())
                continue;
            // A removed page must be reselected before this rule can run on a different page.
            rule.insert(QStringLiteral("tabIndex"), int(order.indexOf(rule.value(QStringLiteral("tabIndex")).toInt(-1))));
            entry = rule;
        }
        m_project->logic.insert(QStringLiteral("rules"), rules);
    };
    connect(remove, &QToolButton::clicked, this, [this, current, remapScopes, finish]() {
        if (m_item && m_item->removePage(current)) {
            remapScopes(-1);
            finish();
        }
    });
    auto *previous = button(QStringLiteral("moveTabPagePrevious"), FluentQt::FluentIcon::LeftArrow, tr("页面前移"));
    previous->setEnabled(current > 0);
    connect(previous, &QToolButton::clicked, this, [this, current, remapScopes, finish]() {
        if (m_item && m_item->movePage(current, current - 1)) {
            remapScopes(current - 1);
            finish();
        }
    });
    auto *next = button(QStringLiteral("moveTabPageNext"), FluentQt::FluentIcon::RightArrow, tr("页面后移"));
    next->setEnabled(current + 1 < names.size());
    connect(next, &QToolButton::clicked, this, [this, current, remapScopes, finish]() {
        if (m_item && m_item->movePage(current, current + 1)) {
            remapScopes(current + 1);
            finish();
        }
    });
    layout->addStretch();
    addRow(form, QStringLiteral("tabPageActions"), tr("页面管理"), actions);
}

void PropertyEditor::buildItemForm()
{
    const WidgetMeta &meta = m_item->meta();

    auto *header = new FluentQt::SimpleCardWidget(m_content);
    auto *headerLayout = new QFormLayout(header);
    headerLayout->setContentsMargins(12, 10, 12, 10);
    headerLayout->setSpacing(8);
    headerLayout->addRow(new FluentQt::SubtitleLabel(translated(meta.displayName), header));
    auto *id = new FluentQt::LineEdit(header);
    id->setText(m_item->widgetId());
    connect(id, &QLineEdit::editingFinished, this, [this, id]() {
        if (!m_item || id->text() == m_item->widgetId()) {
            return;
        }
        QString error;
        if (!m_scene || !m_scene->renameItem(m_item, id->text(), &error)) {
            emit message(tr("无法重命名"), error, true);
            id->setText(m_item->widgetId());
        }
    });
    headerLayout->addRow(new FluentQt::BodyLabel(tr("控件 ID"), header), id);
    m_layout->addWidget(header);

    QFormLayout *geometry = addSection(tr("位置与尺寸"));
    const bool automaticWidth = m_item->widthManagedByLayout();
    const QString labels[4] = {QStringLiteral("X"), QStringLiteral("Y"),
                               automaticWidth ? tr("宽度（自动）") : tr("宽度"), tr("高度")};
    for (int i = 0; i < 4; ++i) {
        auto *spin = new FluentQt::SpinBox(m_content);
        spin->setRange(i == 2 ? int(std::ceil(m_item->minimumWidth())) :
                       i == 3 ? int(std::ceil(m_item->minimumHeight())) : -9999, 9999);
        spin->setKeyboardTracking(false);
        m_geometry[i] = spin;
        connect(spin, qOverload<int>(&QSpinBox::valueChanged), this, [this, i](int value) {
            if (m_loading || !m_item) {
                return;
            }
            if (i < 2) {
                QPointF p = m_item->pos();
                (i == 0 ? p.rx() : p.ry()) = value;
                m_item->setPos(p);
            } else {
                QSizeF s = m_item->size();
                (i == 2 ? s.rwidth() : s.rheight()) = value;
                m_item->setSize(s);
            }
            if (CanvasItem *parent = m_item->containerParent()) {
                parent->relayoutChildren();
            }
            emit modified(QStringLiteral("geometry:%1:%2").arg(m_item->widgetId()).arg(i));
        });
        geometry->addRow(new FluentQt::BodyLabel(labels[i], m_content), spin);
    }
    refreshGeometry();
    m_loading = true;
    if (!(m_item->flags() & QGraphicsItem::ItemIsMovable)) {
        // A layout container places this child; only its size is the user's.
        m_geometry[0]->setEnabled(false);
        m_geometry[1]->setEnabled(false);
    }
    m_geometry[2]->setEnabled(!automaticWidth);

    buildItemProperties();
    refreshNumericRows();
    if (meta.prop(QStringLiteral("bitProfile")) &&
        !(isTimingChart(meta.typeName) && TimingSource::usesChannels(m_item->properties())))
        buildBitProfilesForm();
    // A link card with a mode of its own frames with its own settings, edited like the project's.
    const PropDef *frame = meta.prop(QStringLiteral("parserConfig"));
    const QString parser = m_item->propertyValue(QStringLiteral("defaultParser")).toString();
    if (frame && FrameTemplates::receiveIds(m_item->properties()).isEmpty() &&
        LinkParser::hasEditableFraming(parser)) {
        addFrameRows(
            addSection(tr("帧格式")), QStringLiteral("parserConfig."), [this]() { return cardFrameConfig(); },
            [this](const QJsonObject &config, const QString &key) {
                commitProperty(QStringLiteral("parserConfig"), config, key);
            });
    }
}

void PropertyEditor::buildItemProperties()
{
    const auto &meta = m_item->meta();
    const bool timing = isTimingChart(meta.typeName);
    const bool timingChannels = timing && TimingSource::usesChannels(m_item->properties());
    const bool hasCommands = meta.prop(QStringLiteral("commandMode"));
    const bool isTimer = meta.typeName == QLatin1String("Timer");
    const QStringList firstSendFields{commandActivationProperty(meta.typeName), QStringLiteral("triggerMode"),
                                     QStringLiteral("commandMode"),
                                     QStringLiteral("commandTargetId"), QStringLiteral("commandEndpoint"),
                                     CommandEncoder::SendInterval,
                                     QStringLiteral("confirmBeforeSend"), QStringLiteral("showSendConfirmationDetails")};
    QList<const PropDef *> general;
    QList<const PropDef *> send;
    QList<const PropDef *> notifications;
    QList<const PropDef *> receive;
    for (const QString &name : firstSendFields) {
        if (const auto *def = meta.prop(name))
            send.append(def);
    }
    static const QSet<QString> feedbackFields = {
        QStringLiteral("sourceCardId"), QStringLiteral("sourceEndpoint"), QStringLiteral("canFilter"),
        QStringLiteral("onCondition"), QStringLiteral("onValue"), QStringLiteral("offValue"),
        QStringLiteral("offFeedbackValue"), QStringLiteral("currentCurve"), QStringLiteral("curveCount")};
    for (const PropDef &def : meta.properties) {
        const QString &name = def.name;
        if (firstSendFields.contains(name) || replyFields.contains(name))
            continue;
        if (timing && (name == QLatin1String("currentCurve") || name == QLatin1String("curveCount") ||
                       curveFields().contains(name)) && !timingChannels)
            continue;
        if (timingChannels && name == QLatin1String("value"))
            continue;
        if ((hasCommands || isTimer) && name.startsWith(QLatin1String("notify"))) {
            notifications.append(&def);
        } else if ((hasCommands && (modeFields().contains(name) || name == QLatin1String("commandInputs") ||
                                    name == QLatin1String("commands"))) || name.startsWith(QLatin1String("canTxInitial"))) {
            send.append(&def);
        } else if (feedbackFields.contains(name) || curveFields().contains(name)) {
            receive.append(&def);
        } else {
            general.append(&def);
        }
    }
    for (const QString &name : replyFields) {
        if (const auto *def = meta.prop(name))
            send.append(def);
    }
    if (!isTimer)
        send += notifications;
    if (!general.isEmpty()) {
        auto *form = addSection(tr("常规"));
        addItemProperties(form, general);
        if (meta.typeName == u"LineEdit")
            addRow(form, QStringLiteral("lineInputProblem"), {}, new ProblemLabel(m_content));
        if (meta.typeName == QLatin1String("CanConfigCard") && m_project) {
            auto *save = new FluentQt::TransparentPushButton(tr("从 CAN 信号创建数据点…"), m_content);
            addRow(form, {}, {}, save);
            connect(save, &QPushButton::clicked, this, [this] {
                const auto source = m_item->widgetId();
                if (const auto picked = chooseCanSignal(m_project, currentWidgets(m_project, m_scene), {source, {}}, {},
                                                        window(), true))
                    addDataPoint({{QStringLiteral("parseMode"), ParseMode::CanField},
                                  {QStringLiteral("sourceCardId"), picked->connectionId},
                                  {QStringLiteral("sourceEndpoint"), picked->endpoint},
                                  {QStringLiteral("key"), picked->key}}, picked->name);
            });
        }
    }
    if (isTimer) {
        auto *form = addSection(tr("到期回调"));
        QString firstMatchingRuleName;
        if (m_project) {
            const QString timerId = m_item->widgetId();
            const QPointer<CanvasItem> item = m_item;
            const auto rulesSnapshot = m_project->logic.value(QStringLiteral("rules")).toArray();
            QList<int> matchIndices;
            for (int i = 0; i < rulesSnapshot.size(); ++i) {
                const auto r = rulesSnapshot.at(i).toObject();
                if (r.value(QStringLiteral("trigger")).toString() == AutomationTrigger::TimerExpired &&
                    r.value(QStringLiteral("timerWidgetId")).toString() == timerId) {
                    matchIndices.append(i);
                }
            }
            bool simpleMode = matchIndices.isEmpty();
            QJsonObject existingRule;
            int existingRuleIdx = -1;
            if (matchIndices.size() == 1) {
                existingRuleIdx = matchIndices.first();
                existingRule = rulesSnapshot.at(existingRuleIdx).toObject();
                firstMatchingRuleName = existingRule.value(QStringLiteral("name")).toString();
                if (existingRule.value(QStringLiteral("condition")).toString().trimmed().isEmpty() &&
                    existingRule.value(QStringLiteral("actions")).toArray().size() <= 1) {
                    simpleMode = true;
                }
            } else if (matchIndices.size() > 1) {
                firstMatchingRuleName =
                    rulesSnapshot.at(matchIndices.first()).toObject().value(QStringLiteral("name")).toString();
            }

            if (!simpleMode) {
                int totalActions = 0;
                for (int idx : matchIndices)
                    totalActions += int(rulesSnapshot.at(idx).toObject().value(QStringLiteral("actions")).toArray().size());
                auto *complexNote = new FluentQt::CaptionLabel(
                    tr("已关联多步联动规则“%1”（共 %2 个动作）").arg(firstMatchingRuleName).arg(totalActions),
                    m_content);
                complexNote->setObjectName(QStringLiteral("timerExpireComplexSummary"));
                complexNote->setTextFormat(Qt::PlainText);
                complexNote->setWordWrap(true);
                addRow(form, QStringLiteral("timerExpire.complex"), tr("到期动作"), complexNote);
            } else {
                const auto existingActions = existingRule.value(QStringLiteral("actions")).toArray();
                const auto initialAction = existingActions.isEmpty() ? QJsonObject{} : existingActions.first().toObject();
                const QString initialKind = initialAction.value(QStringLiteral("kind")).toString();

                auto *actionCombo = new FluentQt::ComboBox(m_content);
                actionCombo->setObjectName(QStringLiteral("timerExpireActionCombo"));
                actionCombo->addItem(tr("无"), {}, QString());
                actionCombo->addItem(tr("发送设备指令"), {}, AutomationActionKind::SendCommand);
                actionCombo->addItem(tr("写入设备数据点"), {}, AutomationActionKind::WritePoint);
                actionCombo->addItem(tr("设置工程参数"), {}, AutomationActionKind::SetParameter);
                actionCombo->addItem(tr("触发按钮指令"), {}, AutomationActionKind::TriggerButton);
                selectValue(actionCombo, initialKind);
                addRow(form, QStringLiteral("timerExpire.action"), tr("到期动作"), actionCombo);

                auto *cmdTarget = new ConnectionSourceEdit(m_content, ConnectionSourceEdit::Purpose::Send);
                cmdTarget->setObjectName(QStringLiteral("timerExpireCommandTarget"));
                addRow(form, QStringLiteral("timerExpire.cmdTarget"), tr("目标连接"), cmdTarget);

                auto *cmdMode = new FluentQt::ComboBox(m_content);
                cmdMode->setObjectName(QStringLiteral("timerExpireCommandMode"));
                static const QStringList kTimerCmdModes = {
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
                for (const QString &m : kTimerCmdModes)
                    cmdMode->addItem(translated(m), {}, m);
                addRow(form, QStringLiteral("timerExpire.cmdMode"), tr("发送模式"), cmdMode);

                auto *cmdText = new FluentQt::LineEdit(m_content);
                cmdText->setObjectName(QStringLiteral("timerExpireCommandText"));
                cmdText->setPlaceholderText(tr("如 STOP 或 :OUTP OFF"));
                addRow(form, QStringLiteral("timerExpire.cmdText"), tr("发送内容"), cmdText);

                auto *cmdNewline = new FluentQt::ComboBox(m_content);
                cmdNewline->setObjectName(QStringLiteral("timerExpireCommandNewline"));
                static const QStringList kTimerNewlines = {
                    QStringLiteral("无"), // i18n: value
                    QStringLiteral("\\r\\n"),
                    QStringLiteral("\\n"),
                    QStringLiteral("\\r"),
                };
                for (const QString &nl : kTimerNewlines)
                    cmdNewline->addItem(nl == QStringLiteral("无") ? tr("无") : nl, {}, nl); // i18n: value
                addRow(form, QStringLiteral("timerExpire.cmdNewline"), tr("换行符"), cmdNewline);

                auto *cmdDetailRow = new QWidget(m_content);
                auto *cmdDetailLayout = new QVBoxLayout(cmdDetailRow);
                cmdDetailLayout->setContentsMargins(0, 0, 0, 0);
                cmdDetailLayout->setSpacing(4);
                auto *cmdSummary = new FluentQt::CaptionLabel(cmdDetailRow);
                cmdSummary->setObjectName(QStringLiteral("timerExpireCommandSummary"));
                cmdSummary->setTextFormat(Qt::PlainText);
                cmdSummary->setWordWrap(true);
                auto *cmdDetailBtn = new FluentQt::PushButton(tr("详细指令参数…"), cmdDetailRow);
                cmdDetailBtn->setObjectName(QStringLiteral("timerExpireCommandDetail"));
                cmdDetailLayout->addWidget(cmdSummary);
                cmdDetailLayout->addWidget(cmdDetailBtn);
                addRow(form, QStringLiteral("timerExpire.cmdDetail"), tr("指令摘要"), cmdDetailRow);

                auto *targetPoint = new PointChoiceBox(m_content);
                targetPoint->setObjectName(QStringLiteral("timerExpireTargetPoint"));
                addRow(form, QStringLiteral("timerExpire.targetPoint"), tr("目标数据点"), targetPoint);

                auto *targetExpr = new FluentQt::LineEdit(m_content);
                targetExpr->setObjectName(QStringLiteral("timerExpireExpression"));
                targetExpr->setPlaceholderText(QStringLiteral("0"));
                addRow(form, QStringLiteral("timerExpire.expression"), tr("写入值 / 表达式"), targetExpr);

                auto *targetBtn = new FluentQt::ComboBox(m_content);
                targetBtn->setObjectName(QStringLiteral("timerExpireTargetButton"));
                addRow(form, QStringLiteral("timerExpire.targetButton"), tr("目标按钮"), targetBtn);

                auto *problemLabel = new FluentQt::CaptionLabel(m_content);
                problemLabel->setObjectName(QStringLiteral("timerExpireProblem"));
                problemLabel->setTextFormat(Qt::PlainText);
                problemLabel->setWordWrap(true);
                addRow(form, QStringLiteral("timerExpire.problem"), {}, problemLabel);

                struct TimerRuleState
                {
                    QString ruleId;
                    QString ruleName;
                    bool hasRule = false;
                    QJsonObject commandSpec;
                    QString target;
                    QString expression;
                    bool syncing = false;
                };
                auto state = std::make_shared<TimerRuleState>();
                state->hasRule = (existingRuleIdx >= 0);
                state->ruleId = existingRule.value(QStringLiteral("id")).toString();
                state->ruleName = firstMatchingRuleName;
                state->commandSpec = initialAction.value(QStringLiteral("commandSpec")).toObject();
                state->target = initialAction.value(QStringLiteral("target")).toString();
                state->expression = initialAction.value(QStringLiteral("expression")).toString(QStringLiteral("0"));

                const auto findStateRuleIndex = [this, state, timerId]() -> int {
                    if (!m_project)
                        return -1;
                    const auto rules = m_project->logic.value(QStringLiteral("rules")).toArray();
                    const auto matchesTimer = [&timerId](const QJsonObject &r) {
                        return r.value(QStringLiteral("trigger")).toString() == AutomationTrigger::TimerExpired &&
                               r.value(QStringLiteral("timerWidgetId")).toString() == timerId;
                    };
                    if (!state->ruleId.isEmpty()) {
                        for (int i = 0; i < rules.size(); ++i) {
                            const auto r = rules.at(i).toObject();
                            if (matchesTimer(r) && r.value(QStringLiteral("id")).toString() == state->ruleId)
                                return i;
                        }
                    }
                    if (!state->ruleName.isEmpty()) {
                        for (int i = 0; i < rules.size(); ++i) {
                            const auto r = rules.at(i).toObject();
                            if (matchesTimer(r) && r.value(QStringLiteral("name")).toString() == state->ruleName)
                                return i;
                        }
                    }
                    return -1;
                };

                const auto refreshProblem = [this, state, actionCombo, problemLabel, findStateRuleIndex] {
                    if (!m_project || selectedValue(actionCombo).isEmpty()) {
                        problemLabel->clear();
                        setRowVisible(QStringLiteral("timerExpire.problem"), false);
                        return;
                    }
                    const int idx = findStateRuleIndex();
                    if (idx < 0) {
                        problemLabel->clear();
                        setRowVisible(QStringLiteral("timerExpire.problem"), false);
                        return;
                    }
                    const auto rule = m_project->logic.value(QStringLiteral("rules")).toArray().at(idx).toObject();
                    const auto widgets = currentWidgets(m_project, m_scene);
                    QString err = automationRuleProblem(rule, m_project->logic);
                    if (err.isEmpty())
                        err = automationRuleWidgetProblem(rule, m_project->logic, widgets, m_project->parserType(),
                                                          m_project->frameTemplates);
                    problemLabel->setText(err);
                    setRowVisible(QStringLiteral("timerExpire.problem"), !err.isEmpty());
                };

                const auto commitRule = [this, state, item, timerId, findStateRuleIndex, refreshProblem](const QString &kind) {
                    if (!m_project || !item || item != m_item)
                        return;
                    auto rules = m_project->logic.value(QStringLiteral("rules")).toArray();
                    const int idx = findStateRuleIndex();
                    if (kind.isEmpty()) {
                        if (idx >= 0) {
                            rules.removeAt(idx);
                            m_project->logic.insert(QStringLiteral("rules"), rules);
                            state->hasRule = false;
                            updateProjectLogicSummary();
                            emit modified(QStringLiteral("logic.rules"));
                        }
                        refreshProblem();
                        return;
                    }
                    QJsonObject rule;
                    if (idx >= 0) {
                        rule = rules.at(idx).toObject();
                    } else {
                        QSet<QString> names;
                        for (const auto &entry : rules)
                            names.insert(entry.toObject().value(QStringLiteral("name")).toString().trimmed());
                        const QString title = item->propertyValue(QStringLiteral("title")).toString().trimmed();
                        const QString base = tr("%1 到期回调").arg(title.isEmpty() ? timerId : title);
                        QString candidate = base;
                        int suffix = 2;
                        while (names.contains(candidate))
                            candidate = QStringLiteral("%1 %2").arg(base).arg(suffix++);
                        state->ruleId =
                            QStringLiteral("rule_") + QUuid::createUuid().toString(QUuid::WithoutBraces);
                        state->ruleName = candidate;
                        rule = {{QStringLiteral("id"), state->ruleId},
                                {QStringLiteral("name"), state->ruleName},
                                {QStringLiteral("enabled"), true},
                                {QStringLiteral("trigger"), AutomationTrigger::TimerExpired},
                                {QStringLiteral("timerWidgetId"), timerId},
                                {QStringLiteral("condition"), QString()}};
                    }
                    QJsonObject action{{QStringLiteral("kind"), kind}};
                    if (kind == AutomationActionKind::SendCommand) {
                        action.insert(QStringLiteral("commandSpec"), state->commandSpec);
                    } else {
                        action.insert(QStringLiteral("target"), state->target);
                        if (kind != AutomationActionKind::TriggerButton)
                            action.insert(QStringLiteral("expression"), state->expression);
                    }
                    rule.insert(QStringLiteral("actions"), QJsonArray{action});
                    if (idx >= 0)
                        rules[idx] = rule;
                    else
                        rules.append(rule);
                    m_project->logic.insert(QStringLiteral("rules"), rules);
                    state->hasRule = true;
                    updateProjectLogicSummary();
                    emit modified(QStringLiteral("logic.rules"));
                    refreshProblem();
                };

                const auto refreshInlineControls = [this, state, actionCombo, cmdTarget, cmdMode, cmdText, cmdNewline,
                                                    cmdSummary, targetPoint, targetExpr, targetBtn, refreshProblem] {
                    state->syncing = true;
                    const QString kind = selectedValue(actionCombo);
                    const bool isCmd = kind == AutomationActionKind::SendCommand;
                    const bool isWrite = kind == AutomationActionKind::WritePoint;
                    const bool isParam = kind == AutomationActionKind::SetParameter;
                    const bool isBtn = kind == AutomationActionKind::TriggerButton;

                    if (isCmd) {
                        if (state->commandSpec.isEmpty())
                            state->commandSpec.insert(QStringLiteral("commandMode"), QStringLiteral("文本")); // i18n: value
                        const QString mode = state->commandSpec.value(QStringLiteral("commandMode"))
                                                 .toString(QStringLiteral("文本")); // i18n: value
                        selectValue(cmdMode, mode);
                        const auto filter = CommandEncoder::sendRouteFilter(state->commandSpec, u"PushButton");
                        const QString targetId = state->commandSpec.value(QStringLiteral("commandTargetId")).toString();
                        cmdTarget->setSources(m_project, m_scene, filter, targetId);
                        {
                            const QSignalBlocker targetBlock(cmdTarget);
                            if (!targetId.isEmpty() && cmdTarget->findData(targetId) < 0)
                                cmdTarget->addItem(tr("%1（不可用）").arg(targetId), {}, targetId);
                            const int targetIdx = cmdTarget->findData(targetId);
                            if (targetIdx >= 0)
                                cmdTarget->setCurrentIndex(targetIdx);
                        }
                        const bool isText = mode == QStringLiteral("文本"); // i18n: value
                        const bool isJson = mode == QStringLiteral("JSON");
                        const bool isHex = mode == QStringLiteral("HEX");
                        const bool isCan = mode == QStringLiteral("CAN");
                        const bool isScpi = mode == ParseMode::Scpi;
                        const bool usesFrameFields = isHex &&
                            (CommandEncoder::usesFrameFields(state->commandSpec) ||
                             state->commandSpec.value(QStringLiteral("sendFrameFields")).toBool());
                        if (isScpi) {
                            const auto scpiObj = state->commandSpec.value(QStringLiteral("scpiCommand")).toObject();
                            const QString tpl = scpiObj.value(QStringLiteral("writeTemplate")).toString();
                            cmdText->setText(tpl.isEmpty() ? scpiObj.value(QStringLiteral("command")).toString() : tpl);
                        } else {
                            cmdText->setText(state->commandSpec.value(QStringLiteral("command")).toString());
                        }
                        cmdText->setEnabled(!usesFrameFields);
                        if (isText || isJson) {
                            QString nl = isJson
                                ? state->commandSpec.value(QStringLiteral("commandJsonNewline"))
                                      .toString(QStringLiteral("无")) // i18n: value
                                : state->commandSpec.value(QStringLiteral("commandNewline"))
                                      .toString(QStringLiteral("\\r\\n"));
                            nl.replace(u'\r', QStringLiteral("\\r")).replace(u'\n', QStringLiteral("\\n"));
                            selectValue(cmdNewline, nl.isEmpty() ? QStringLiteral("无") : nl); // i18n: value
                        }
                        QString summary = summarizeAutomationCommandSpec(state->commandSpec);
                        if (usesFrameFields) {
                            const QString hint = tr("当前使用帧模板字段发送，请点击“详细指令参数…”编辑");
                            summary = summary.isEmpty() ? hint : summary + u'\n' + hint;
                        }
                        cmdSummary->setText(summary.isEmpty() ? tr("尚未配置发送参数") : summary);
                        setRowVisible(QStringLiteral("timerExpire.cmdText"),
                                      (isText || isJson || isHex || isCan || isScpi) && !usesFrameFields);
                        setRowVisible(QStringLiteral("timerExpire.cmdNewline"), isText || isJson);
                    } else {
                        setRowVisible(QStringLiteral("timerExpire.cmdText"), false);
                        setRowVisible(QStringLiteral("timerExpire.cmdNewline"), false);
                    }
                    setRowVisible(QStringLiteral("timerExpire.cmdTarget"), isCmd);
                    setRowVisible(QStringLiteral("timerExpire.cmdMode"), isCmd);
                    setRowVisible(QStringLiteral("timerExpire.cmdDetail"), isCmd);

                    if ((isWrite || isParam) && m_project) {
                        const QSignalBlocker blocker(targetPoint);
                        targetPoint->clear();
                        const auto widgets = currentWidgets(m_project, m_scene);
                        for (const auto &entry : m_project->logic.value(QStringLiteral("points")).toArray()) {
                            const auto point = entry.toObject();
                            const auto name = point.value(QStringLiteral("name")).toString();
                            if (isParam && isProjectParameter(point)) {
                                targetPoint->addItem(pointChoiceLabel(point), {}, name);
                            } else if (isWrite) {
                                const auto props = automationWriteProperties(point);
                                if (!props.isEmpty() &&
                                    resolvePointWritePoint(props, point, widgets, m_project->parserType(), nullptr,
                                                           u"PushButton", ModbusParserChoice::OnConnect)) {
                                    targetPoint->addItem(pointChoiceLabel(point), {}, name);
                                }
                            }
                        }
                        if (!state->target.isEmpty() && targetPoint->findData(state->target) < 0)
                            targetPoint->addItem(tr("%1（不可用）").arg(state->target), {}, state->target);
                        if (!state->target.isEmpty())
                            selectValue(targetPoint, state->target);
                        else if (targetPoint->count() > 0)
                            state->target = selectedValue(targetPoint);
                        const QSignalBlocker exprBlock(targetExpr);
                        targetExpr->setText(state->expression);
                    }
                    setRowVisible(QStringLiteral("timerExpire.targetPoint"), isWrite || isParam);
                    setRowVisible(QStringLiteral("timerExpire.expression"), isWrite || isParam);

                    if (isBtn && m_project) {
                        const QSignalBlocker blocker(targetBtn);
                        targetBtn->clear();
                        const auto widgets = currentWidgets(m_project, m_scene);
                        visitWidgets(widgets, [&](const QJsonObject &w) {
                            if (w.value(QStringLiteral("type")).toString() == u"PushButton") {
                                const auto props = w.value(QStringLiteral("properties")).toObject();
                                if (!CommandEncoder::usesMomentaryRelease(props)) {
                                    const auto id = w.value(QStringLiteral("id")).toString();
                                    const auto label = props.value(QStringLiteral("text")).toString();
                                    targetBtn->addItem(label.isEmpty() ? id : id + QStringLiteral(" · ") + label, {}, id);
                                }
                            }
                            return true;
                        });
                        if (!state->target.isEmpty() && targetBtn->findData(state->target) < 0)
                            targetBtn->addItem(tr("%1（不可用）").arg(state->target), {}, state->target);
                        if (!state->target.isEmpty())
                            selectValue(targetBtn, state->target);
                        else if (targetBtn->count() > 0)
                            state->target = selectedValue(targetBtn);
                    }
                    setRowVisible(QStringLiteral("timerExpire.targetButton"), isBtn);
                    state->syncing = false;
                    refreshProblem();
                };

                refreshInlineControls();

                connect(actionCombo, &FluentQt::ComboBox::currentIndexChanged, this,
                        [state, actionCombo, refreshInlineControls, commitRule] {
                            if (state->syncing)
                                return;
                            const QString kind = selectedValue(actionCombo);
                            state->target.clear();
                            refreshInlineControls();
                            commitRule(kind);
                        });
                connect(cmdMode, &FluentQt::ComboBox::currentIndexChanged, this,
                        [state, cmdMode, refreshInlineControls, commitRule] {
                            if (state->syncing)
                                return;
                            const QString prevMode = state->commandSpec.value(QStringLiteral("commandMode"))
                                                         .toString(QStringLiteral("文本")); // i18n: value
                            const QString newMode = selectedValue(cmdMode);
                            if (newMode != prevMode) {
                                for (const char *key : {"mbSlave", "mbFunc", "mbAddress", "mbBit", "mbBitAction",
                                                        "mbDataType", "mbRegOrder", "mbValue", "mbScale", "mbOffset",
                                                        "mbInputId", "mbWriteInputs",
                                                        "s7Command", "opcuaCommand", "mcCommand", "scpiCommand",
                                                        "pluginCommand", "adsCommand",
                                                        "canId", "canFd", "canCycle", "txFrame",
                                                        "frameHeader", "frameTail", "commandNewline",
                                                        "commandJsonNewline", "sendFrameTemplateId",
                                                        "sendUseTemplateFields", "sendFrameFieldBindings",
                                                        "sendFrameField", "sendFrameSequence",
                                                        "sendFrameFields", "sendValueExpression"}) {
                                    state->commandSpec.remove(QLatin1String(key));
                                }
                            }
                            state->commandSpec.insert(QStringLiteral("commandMode"), newMode);
                            refreshInlineControls();
                            commitRule(AutomationActionKind::SendCommand);
                        });
                connect(cmdTarget, &FluentQt::ComboBox::currentIndexChanged, this,
                        [state, cmdTarget, cmdSummary, commitRule] {
                            if (state->syncing)
                                return;
                            const QString prevTid = state->commandSpec.value(QStringLiteral("commandTargetId")).toString();
                            const QString tid = selectedValue(cmdTarget);
                            if (tid.isEmpty())
                                state->commandSpec.remove(QStringLiteral("commandTargetId"));
                            else
                                state->commandSpec.insert(QStringLiteral("commandTargetId"), tid);
                            if (tid != prevTid)
                                state->commandSpec.remove(QStringLiteral("commandEndpoint"));
                            const QString summary = summarizeAutomationCommandSpec(state->commandSpec);
                            cmdSummary->setText(summary.isEmpty() ? tr("尚未配置发送参数") : summary);
                            commitRule(AutomationActionKind::SendCommand);
                        });
                connect(cmdText, &QLineEdit::textChanged, this,
                        [state, cmdText, cmdSummary, commitRule] {
                            if (state->syncing)
                                return;
                            const QString mode = state->commandSpec.value(QStringLiteral("commandMode"))
                                                     .toString(QStringLiteral("文本")); // i18n: value
                            if (mode == QStringLiteral("HEX") &&
                                (CommandEncoder::usesFrameFields(state->commandSpec) ||
                                 state->commandSpec.value(QStringLiteral("sendFrameFields")).toBool())) {
                                return;
                            }
                            if (mode == ParseMode::Scpi) {
                                auto scpiObj = state->commandSpec.value(QStringLiteral("scpiCommand")).toObject();
                                scpiObj.insert(QStringLiteral("command"), cmdText->text().trimmed());
                                scpiObj.insert(QStringLiteral("access"), QStringLiteral("W"));
                                if (cmdText->text().contains(QStringLiteral("{value}")))
                                    scpiObj.insert(QStringLiteral("writeTemplate"), cmdText->text().trimmed());
                                else
                                    scpiObj.remove(QStringLiteral("writeTemplate"));
                                state->commandSpec.insert(QStringLiteral("scpiCommand"), scpiObj);
                            } else {
                                state->commandSpec.insert(QStringLiteral("command"), cmdText->text());
                            }
                            cmdSummary->setText(summarizeAutomationCommandSpec(state->commandSpec));
                            commitRule(AutomationActionKind::SendCommand);
                        });
                connect(cmdNewline, &FluentQt::ComboBox::currentIndexChanged, this,
                        [state, cmdNewline, cmdSummary, commitRule] {
                            if (state->syncing)
                                return;
                            const QString mode = state->commandSpec.value(QStringLiteral("commandMode")).toString();
                            const QString key = mode == QStringLiteral("JSON") ? QStringLiteral("commandJsonNewline")
                                                                               : QStringLiteral("commandNewline");
                            state->commandSpec.insert(key, selectedValue(cmdNewline));
                            cmdSummary->setText(summarizeAutomationCommandSpec(state->commandSpec));
                            commitRule(AutomationActionKind::SendCommand);
                        });
                connect(cmdDetailBtn, &QPushButton::clicked, this,
                        [this, state, refreshInlineControls, commitRule] {
                            if (!m_project)
                                return;
                            Project draft = *m_project;
                            draft.widgets = currentWidgets(m_project, m_scene);
                            if (const auto updated =
                                    editAutomationCommandSpec(state->commandSpec, draft, window())) {
                                state->commandSpec = *updated;
                                refreshInlineControls();
                                commitRule(AutomationActionKind::SendCommand);
                            }
                        });
                connect(targetPoint, &FluentQt::ComboBox::currentIndexChanged, this,
                        [state, actionCombo, targetPoint, commitRule] {
                            if (state->syncing)
                                return;
                            state->target = selectedValue(targetPoint);
                            commitRule(selectedValue(actionCombo));
                        });
                connect(targetExpr, &QLineEdit::textChanged, this,
                        [state, actionCombo, targetExpr, commitRule] {
                            if (state->syncing)
                                return;
                            state->expression = targetExpr->text().trimmed();
                            commitRule(selectedValue(actionCombo));
                        });
                connect(targetBtn, &FluentQt::ComboBox::currentIndexChanged, this,
                        [state, targetBtn, commitRule] {
                            if (state->syncing)
                                return;
                            state->target = selectedValue(targetBtn);
                            commitRule(AutomationActionKind::TriggerButton);
                        });
            }

            auto *editRulesBtn = new FluentQt::PushButton(tr("编辑多步联动规则…"), m_content);
            editRulesBtn->setObjectName(QStringLiteral("timerEditAutomationRules"));
            addRow(form, QStringLiteral("timerExpire.editRules"), {}, editRulesBtn);
            connect(editRulesBtn, &QPushButton::clicked, this, [this, firstMatchingRuleName] {
                const InteractionScope scope(this);
                emit workspaceRequested(QStringLiteral("rules"), firstMatchingRuleName);
            });
        }
        if (!notifications.isEmpty()) {
            auto *sep = new QFrame(m_content);
            sep->setFrameShape(QFrame::HLine);
            sep->setFrameShadow(QFrame::Plain);
            sep->setStyleSheet(QStringLiteral("color: rgba(128, 128, 128, 48);"));
            form->addRow(sep);
            addItemProperties(form, notifications);
        }
    }
    if (!send.isEmpty()) {
        auto *form = addSection(tr("操作与发送"));
        addItemProperties(form, send);
        if (meta.prop(QStringLiteral("canId")) && !meta.prop(QStringLiteral("commandInputs"))) {
            auto *signal = new FluentQt::PushButton(tr("选择写入信号…"), m_content);
            signal->setObjectName(QStringLiteral("pickCanWriteSignal"));
            addRow(form, QStringLiteral("canWriteSignal"), tr("CAN 信号"), signal);
            connect(signal, &QPushButton::clicked, this, [this] {
                const QPointer<CanvasItem> item = m_item;
                const auto props = item->properties();
                const auto choice = chooseCanSignal(m_project, currentWidgets(m_project, m_scene),
                    {props.value(QStringLiteral("commandTargetId")).toString(),
                     props.value(QStringLiteral("commandEndpoint")).toString()}, {}, window());
                if (!choice || !item || item != m_item)
                    return;
                if (item->typeName() == u"ToggleSwitch") {
                    AppDialog dialog(tr("开关写入值 · %1").arg(choice->key), window());
                    dialog.setPreferredSize({510, 310});
                    auto *form = new QFormLayout;
                    auto *on = new FluentQt::LineEdit(dialog.widget());
                    auto *off = new FluentQt::LineEdit(dialog.widget());
                    on->setText(QStringLiteral("1"));
                    off->setText(QStringLiteral("0"));
                    form->addRow(tr("开启值"), on);
                    form->addRow(tr("关闭值"), off);
                    dialog.viewLayout()->addLayout(form);
                    dialog.setValidator([&] { return !on->text().trimmed().isEmpty() && !off->text().trimmed().isEmpty(); });
                    if (dialog.exec() != QDialog::Accepted || !item || item != m_item)
                        return;
                    item->setPropertyValue(QStringLiteral("onCommand"), on->text().trimmed());
                    item->setPropertyValue(QStringLiteral("offCommand"), off->text().trimmed());
                }
                item->setPropertyValue(QStringLiteral("commandTargetId"), choice->connectionId);
                item->setPropertyValue(QStringLiteral("commandEndpoint"), choice->endpoint);
                item->setPropertyValue(QStringLiteral("canId"), choice->key.section(u'.', 0, -2));
                item->setPropertyValue(QStringLiteral("commandTemplate"), choice->name + QStringLiteral("={value}"));
                item->setPropertyValue(FrameTemplates::SendValueField, QString());
                const int scroll = verticalScrollBar()->value();
                rebuild();
                verticalScrollBar()->setValue(scroll);
                emit modified({});
            });
        }
        if (m_project && (meta.prop(QStringLiteral("mbSlave")) || meta.prop(QStringLiteral("s7Command")) ||
                          meta.prop(QStringLiteral("opcuaCommand")) || meta.prop(QStringLiteral("mcCommand")) ||
                          meta.prop(QStringLiteral("scpiCommand")) || meta.prop(QStringLiteral("pluginCommand")) ||
                          meta.prop(QStringLiteral("adsCommand")))) {
            if (!meta.prop(QStringLiteral("commandInputs"))) {
                auto *point = new PointChoiceBox(m_content);
                point->setObjectName(QStringLiteral("writeDevicePoint"));
                addRow(form, QStringLiteral("writeDevicePoint"), tr("写入对象"), point);
                connect(point, &FluentQt::ComboBox::currentIndexChanged, this, [this, point] {
                    const auto key = writePointKey(m_item->propertyValue(QStringLiteral("commandMode")).toString());
                    if (!key.isEmpty())
                        commitProperty(key, selectedValue(point));
                });
            }
            auto *summary = new FluentQt::BodyLabel(m_content);
            summary->setWordWrap(true);
            summary->setObjectName(QStringLiteral("effectiveWriteTarget"));
            addRow(form, QStringLiteral("effectiveWriteTarget"), tr("实际写入目标"), summary);
        }
        if (meta.typeName == QLatin1String("ToggleSwitch")) {
            auto *write = new FluentQt::BodyLabel(m_content);
            write->setWordWrap(true);
            addRow(form, QStringLiteral("modbusSwitchWrite"), tr("拨动时写入"), write);
        }
        if (hasCommands || meta.typeName == QLatin1String("DataSendCard")) {
            if (m_project)
                addTemplateChoiceRow(form, QStringLiteral("sendTemplate"), tr("发送帧模板"), [this](const QString &id) {
                    commitProperty(FrameTemplates::SendId, id);
                }, [this] {
                    const auto props = m_item->properties();
                    const QString mode = props.value(QStringLiteral("commandMode")).toString();
                    const auto parser = FrameTemplates::sendParser(mode);
                    QJsonObject config;
                    if (parser == QLatin1String("hex")) {
                        config = props.value(QStringLiteral("txFrame")).toObject();
                        if (mode == QLatin1String("HEX")) {
                            const auto head = props.value(QStringLiteral("frameHeader")).toString();
                            const auto tail = props.value(QStringLiteral("frameTail")).toString();
                            if (!config.isEmpty() || !head.isEmpty() || !tail.isEmpty()) {
                                config.insert(QStringLiteral("header"), head);
                                config.insert(QStringLiteral("footer"), tail);
                            }
                        }
                    }
                    const auto id = props.value(FrameTemplates::SendId).toString();
                    const auto entry = FrameTemplates::find(m_project->frameTemplates, id);
                    manageFrameTemplates({parser, config}, entry && entry->format.type == parser ? id : QString());
                });
            if (!meta.prop(QStringLiteral("commandInputs"))) {
                if (m_project && meta.typeName != QLatin1String("DataSendCard")) {
                    auto *field = new FluentQt::ComboBox(m_content);
                    field->setObjectName(QStringLiteral("sendValueTemplateField"));
                    addRow(form, FrameTemplates::SendValueField, tr("发送字段"), field);
                    connect(field, &FluentQt::ComboBox::currentIndexChanged, this, [this, field] {
                        commitProperty(FrameTemplates::SendValueField, selectedValue(field));
                    });
                }
                auto *format = new FluentQt::PushButton(tr("可视化编辑帧格式…"), m_content);
                format->setObjectName(QStringLiteral("editTransmitFrameFormat"));
                addRow(form, QStringLiteral("transmitFormat"), tr("发送帧格式"), format);
                connect(format, &QPushButton::clicked, this, &PropertyEditor::editTransmitFormat);
            }
            auto *preview = new FluentQt::PushButton(tr("发送预览"), m_content);
            preview->setObjectName(QStringLiteral("sendPreview"));
            addRow(form, QStringLiteral("sendPreview"), {}, preview);
            connect(preview, &QPushButton::clicked, this, &PropertyEditor::showSendPreview);
        }
    }
    const bool binds = !meta.bindProperty().isEmpty() && widgetReadsStoredBinding(meta, m_item->properties());
    if (binds || !receive.isEmpty()) {
        auto *form = addSection(meta.typeName == QLatin1String("PushButton") ? tr("标题绑定") : tr("接收与绑定"));
        if (binds && !timingChannels)
            buildBindingForm(form);
        addItemProperties(form, receive);
        if (meta.typeName == QLatin1String("RealtimeChart"))
            addReceiveEditorRow(form, QStringLiteral("curve.receiveFormat"), ReceiveTarget::Curve);
        else if (meta.typeName == QLatin1String("DataRecvCard") || meta.typeName == QLatin1String("LogBox") ||
                 meta.typeName == QLatin1String("DataTable"))
            addReceiveEditorRow(form, QStringLiteral("observer.receiveFormat"), ReceiveTarget::Observer);
    }
}

void PropertyEditor::showSendPreview()
{
    if (!m_item)
        return;
    const QString mode = m_item->propertyValue(QStringLiteral("commandMode")).toString();
    auto project = m_project ? *m_project : Project{};
    project.widgets = currentWidgets(m_project, m_scene);
    const auto &widgets = project.widgets;
    QString pointProblem;
    const auto props = m_item->properties();
    const auto effective = resolvePointWrite(props, project.logic, widgets, project.parserType(), &pointProblem,
                                             m_item->typeName(), ModbusParserChoice::OnConnect);
    const auto destination = effective ? previewCommandTarget(*effective, m_item->typeName(), project)
                                       : CommandTargetPreview{{}, {}, pointProblem, true};
    const auto sources = mode == QLatin1String("CAN") ? canNames(m_project, widgets, destination.route).sources
                                                     : QList<CanPreviewSource>{};
    const auto inputs = m_item->typeName() == QLatin1String("PushButton") &&
                        !CommandEncoder::commandInputIds(m_item->properties()).isEmpty()
        ? inputDefaults(widgets, m_project) : CommandInputSamples{};
    openCommandPreview(*m_item, sources, destination, inputs, window(), effective.value_or(props), project.frameTemplates,
                       project.enumTables);
}

void PropertyEditor::editTransmitFormat()
{
    const QPointer<CanvasItem> item = m_item;
    const auto properties = item->properties();
    const auto changes = editTransmitFrameFormat(properties,
        item->propertyValue(QStringLiteral("commandMode")).toString() == QLatin1String("CAN"), window());
    if (!item || !changes || changes->isEmpty())
        return;
    for (auto it = changes->cbegin(); it != changes->cend(); ++it)
        item->setPropertyValue(it.key(), it.value());
    emit modified({});
    const int scroll = verticalScrollBar()->value();
    QMetaObject::invokeMethod(this, [this, scroll] {
        rebuild();
        verticalScrollBar()->setValue(scroll);
    }, Qt::QueuedConnection);
}

void PropertyEditor::updateDefaultFrameTemplate(const QJsonObject &previous)
{
    using CommandEncoder::InputListMode;
    const auto properties = m_item->properties();
    const auto mode = CommandEncoder::inputListMode(properties);
    if (!CommandEncoder::usesTemplate(mode))
        return;

    const auto before = CommandEncoder::commandInputs(previous);
    const auto after = CommandEncoder::commandInputs(properties);
    if (before.isEmpty() && after.isEmpty())
        return;

    const bool usesCan = mode == InputListMode::Can || CommandEncoder::inputListMode(previous) == InputListMode::Can;
    const auto widgets = usesCan ? currentWidgets(m_project, m_scene) : QJsonArray{};
    const auto inputs = usesCan ? inputDefaults(widgets, m_project) : CommandInputSamples{};
    const QString key = QStringLiteral("commandTemplate");
    const QString current = m_item->propertyValue(key).toString();
    const QString generatedBefore = defaultFrameTemplate(previous, commandCanSources(m_project, widgets, previous), inputs);
    const bool usesValueVariable = std::any_of(before.cbegin(), before.cend(), [](const auto &input) {
        return input.variable == QLatin1String("value");
    });
    if (!current.trimmed().isEmpty() && !(current == QLatin1String("{value}") && !usesValueVariable) &&
        current != generatedBefore)
        return;

    const QString generated = defaultFrameTemplate(properties, commandCanSources(m_project, widgets, properties), inputs);
    const QString next = generated.isEmpty() ? QStringLiteral("{value}") : generated;
    if (next == current)
        return;
    m_item->setPropertyValue(key, next);
}

void PropertyEditor::editFrameTemplate()
{
    const QPointer<CanvasItem> item = m_item;
    const QPointer<DesignScene> scene = m_scene;
    const bool canCreate = scene && item->scene() == scene;
    const auto widgets = currentWidgets(m_project, m_scene);
    Project project = m_project ? *m_project : Project{};
    project.widgets = widgets;
    openFrameTemplateEditor(*item, project, commandCanSources(m_project, widgets, item->properties()), inputDefaults(widgets, m_project),
                            canCreate, window(), [self = QPointer<PropertyEditor>(this), item, scene](
                                const QJsonObject &draft, const PendingCommandInputs &pending) {
        if (!self || !item || self->m_item != item)
            return;
        if (!pending.isEmpty() && (!scene || item->scene() != scene))
            return;
        QJsonObject changes = draft;
        QHash<QString, QString> created;
        const auto applyInput = [item, scene, &created, &pending](const QString &id) {
            const auto source = pending.constFind(id);
            if (source == pending.cend())
                return id;
            if (!created.contains(id)) {
                const auto *input = scene->insertSibling(*item, source->widgetType, source->properties);
                created.insert(id, input->widgetId());
            }
            return created.value(id);
        };
        if (!pending.isEmpty())
            CommandEncoder::mapInputIds(changes, applyInput);
        bool changed = false;
        for (auto it = changes.begin(); it != changes.end(); ++it) {
            if (item->propertyValue(it.key()) != it.value()) {
                item->setPropertyValue(it.key(), it.value());
                changed = true;
            }
        }
        if (changed) {
            const int scroll = self->verticalScrollBar()->value();
            self->rebuild();
            self->verticalScrollBar()->setValue(scroll);
            emit self->modified(QString());
        }
    });
}

void PropertyEditor::addItemProperties(QFormLayout *form, const QList<const PropDef *> &properties)
{
    for (const PropDef *def : properties) {
        const QString &name = def->name;
        if (name == QLatin1String("currentTab") || name == QLatin1String("bitProfile") ||
            (name == u"enumTable" && m_item->typeName() != u"ComboBox") || name == u"ledEffects" ||
            name.startsWith(QLatin1String("curveCan")))
            continue;
        if (name == QLatin1String("tabNames")) {
            addPageRows(form);
        } else if (m_item->typeName() == QLatin1String("Timer") &&
                   (name == QLatin1String("durationPoint") || name == QLatin1String("triggerPoint") ||
                    name == QLatin1String("resetPoint"))) {
            const QString current = itemValue(*def).toString();
            auto *box = new PointChoiceBox(m_content);
            box->setObjectName(QStringLiteral("timerPoint_") + name);
            box->addItem(tr("未绑定"), {}, QString());
            if (m_project) {
                for (const auto &entry : m_project->logic.value(QStringLiteral("points")).toArray()) {
                    const auto point = entry.toObject();
                    box->addItem(pointChoiceLabel(point), {}, point.value(QStringLiteral("name")).toString());
                }
            }
            if (!current.isEmpty() && box->findData(current) < 0)
                box->addItem(tr("%1（当前不可用）").arg(current), {}, current);
            selectValue(box, current);
            addRow(form, name, translated(def->label), box, def->helpKey);
            connect(box, &FluentQt::ComboBox::currentIndexChanged, this,
                    [this, box, name] { commitProperty(name, selectedValue(box)); });
        } else if (name == u"enumTable") {
            auto *box = new FluentQt::ComboBox(m_content);
            box->addItem(tr("本地选项"), {}, QString());
            if (m_project)
                for (const auto &table : m_project->enumTables.keys())
                    box->addItem(table, {}, table);
            selectValue(box, itemValue(*def).toString());
            auto *row = new QWidget(m_content);
            auto *layout = new QHBoxLayout(row);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->addWidget(box, 1);
            auto *edit = new FluentQt::TransparentToolButton(FluentQt::icon(FluentQt::FluentIcon::Edit), row);
            edit->setObjectName(QStringLiteral("editEnumMapping"));
            keepSquareBeside(edit, box);
            edit->setAccessibleName(tr("编辑工程枚举"));
            fluentToolTip(edit, edit->accessibleName());
            edit->setVisible(m_project != nullptr);
            layout->addWidget(edit);
            addRow(form, name, translated(def->label), row);
            connect(edit, &QToolButton::clicked, this, [this, name] {
                const QPointer<CanvasItem> item = m_item;
                const auto result = editEnumMapping(item->typeName(), item->properties(), m_project->enumTables, true, window());
                if (!result || !item || item != m_item)
                    return;
                const bool changed = result->tables != m_project->enumTables;
                m_project->enumTables = result->tables;
                commitProperty(name, result->tableName);
                if (changed)
                    emit projectSettingsChanged({});
            });
            connect(box, &FluentQt::ComboBox::currentIndexChanged, this, [this, box, name] {
                commitProperty(name, selectedValue(box));
            });
        } else if (name == u"textList") {
            auto *edit = new FluentQt::PushButton(m_content);
            edit->setObjectName(QStringLiteral("editEnumMapping"));
            const auto refresh = [this, edit] {
                const auto table = m_item->propertyValue(QStringLiteral("enumTable")).toString();
                edit->setText(table.isEmpty() ? tr("编辑枚举…") : tr("编辑枚举 · %1").arg(table));
            };
            refresh();
            addRow(form, name, translated(def->label), edit, def->helpKey);
            connect(edit, &QPushButton::clicked, this, [this, refresh] {
                const QPointer<CanvasItem> item = m_item;
                const QJsonObject tables = m_project ? m_project->enumTables : QJsonObject();
                const auto result = editEnumMapping(item->typeName(), item->properties(), tables, m_project != nullptr, window());
                if (!result || !item || item != m_item)
                    return;
                const auto set = [item](const QString &key, const QJsonValue &value) {
                    if (item->propertyValue(key) != value)
                        item->setPropertyValue(key, value);
                };
                set(QStringLiteral("textList"), result->localMapping);
                set(QStringLiteral("enumTable"), result->tableName);
                if (item->typeName() == u"LEDIndicator")
                    set(QStringLiteral("ledEffects"), result->effects);
                if (m_project && result->tables != tables) {
                    m_project->enumTables = result->tables;
                    emit projectSettingsChanged({});
                } else {
                    emit modified({});
                }
                refresh();
            });
        } else if (name == QLatin1String("canSignals")) {
            auto *edit = new FluentQt::PushButton(tr("可视化编辑…"), m_content);
            edit->setObjectName(QStringLiteral("editCanSignals"));
            addRow(form, name, translated(def->label), edit, def->helpKey);
            connect(edit, &QPushButton::clicked, this, [this, name] {
                const QPointer<CanvasItem> item = m_item;
                std::optional<Project> reviewed;
                const auto approve = [&](const CanSignalEdit &edit, QWidget *parent) {
                    if (!item || m_item != item)
                        return false;
                    if (!m_project || item->propertyValue(name).toString() == edit.text)
                        return true;
                    Project draft = *m_project;
                    draft.widgets = currentWidgets(m_project, m_scene);
                    const auto rows = stageCanSignalEdit(draft, item->widgetId(), edit);
                    if (!rows.isEmpty() && !confirmReferences(parent, tr("CAN 信号变更影响范围"),
                            tr("确认后会更新可唯一定位的引用。"), rows,
                            tr("继续保存"), tr("返回编辑"), QStringLiteral("canSignalImpact")))
                        return false;
                    reviewed = std::move(draft);
                    return true;
                };
                const auto edit = editCanSignals(m_project, item->properties(), window(), approve);
                if (!edit || !item || m_item != item || item->propertyValue(name).toString() == edit->text)
                    return;
                if (reviewed) {
                    applyProjectDraft(*reviewed);
                    emit projectSettingsChanged({});
                    QMetaObject::invokeMethod(this, [this] { rebuild(); }, Qt::QueuedConnection);
                } else {
                    commitProperty(name, edit->text);
                }
            });
        } else if (name == u"canTxInitialState" || name == u"canFilter") {
            const bool mapping = name == u"canTxInitialState";
            const auto summaryLabel = [mapping](const QString &val) {
                if (mapping) {
                    const int n = countNonEmptyLines(val);
                    return n > 0 ? tr("编辑初值映射（%1 条）…").arg(n) : tr("编辑初值映射…");
                }
                const QString trimmed = val.trimmed();
                if (trimmed.isEmpty())
                    return tr("编辑接收过滤…");
                const QString brief = trimmed.size() > 14 ? trimmed.left(13) + QChar(0x2026) : trimmed;
                return tr("编辑接收过滤 · %1").arg(brief);
            };
            auto *edit = new FluentQt::PushButton(summaryLabel(itemValue(*def).toString()), m_content);
            edit->setObjectName(mapping ? QStringLiteral("editCanInitialMapping") : QStringLiteral("editCanReceiveFilter"));
            addRow(form, name, translated(def->label), edit, def->helpKey);
            connect(edit, &QPushButton::clicked, this, [this, name, mapping, edit, summaryLabel] {
                const QPointer<CanvasItem> item = m_item;
                const auto result = mapping ? editCanInitialMapping(m_project, item->toJson(), window())
                                            : editCanReceiveFilter(m_project, item->toJson(), window());
                if (item && item == m_item && result) {
                    commitProperty(name, *result);
                    edit->setText(summaryLabel(*result));
                }
            });
        } else if (name == u"slaveInit") {
            const auto slaveInitLabel = [](const QString &val) {
                const int n = countSlaveInitEntries(val);
                return n > 0 ? tr("编辑寄存器初始值（%1 项）…").arg(n) : tr("编辑寄存器初始值…");
            };
            auto *edit = new FluentQt::PushButton(slaveInitLabel(itemValue(*def).toString()), m_content);
            edit->setObjectName(QStringLiteral("editSlaveInitialValues"));
            addRow(form, name, translated(def->label), edit, def->helpKey);
            connect(edit, &QPushButton::clicked, this, [this, name, edit, slaveInitLabel] {
                const QPointer<CanvasItem> item = m_item;
                const auto properties = item->properties();
                AppDialog dialog(tr("Modbus 从站初始值"), window());
                dialog.setObjectName(QStringLiteral("modbusInitialValuesDialog"));
                dialog.setPreferredSize({640, 535});
                auto *form = new QFormLayout;
                auto *area = new FluentQt::ComboBox(dialog.widget());
                addValueItems(area, ModbusArea::options());
                form->addRow(tr("寄存器区"), area);
                dialog.viewLayout()->addLayout(form);
                auto *hint = new FluentQt::CaptionLabel(tr("双击值可修改，保存后作为从站启动时的初始值。"), dialog.widget());
                hint->setWordWrap(true);
                dialog.viewLayout()->addWidget(hint);
                auto *table = new ModbusSlaveTableWidget(*WidgetRegistry::instance().find(QStringLiteral("ModbusSlaveTable")),
                                                         dialog.widget());
                table->setAssetBaseDir(m_project ? m_project->assetBaseDir() : item->widget()->assetBaseDir());
                const auto update = [table, area] {
                    table->setProperties({{QStringLiteral("mbArea"), selectedValue(area)}});
                };
                update();
                table->showDesign(&properties, false, true);
                connect(area, &FluentQt::ComboBox::currentIndexChanged, &dialog, update);
                dialog.viewLayout()->addWidget(table, 1);
                if (dialog.exec() == QDialog::Accepted && item && item == m_item) {
                    const QString values = table->initialValues();
                    commitProperty(name, values);
                    edit->setText(slaveInitLabel(values));
                }
            });
        } else if (name == QLatin1String("commandInputs")) {
            auto *edit = new FluentQt::PushButton(tr("编辑发送配置"), m_content);
            edit->setObjectName(QStringLiteral("editFrameTemplate"));
            addRow(form, name, tr("发送配置"), edit, QStringLiteral("command.inputs"));
            connect(edit, &QPushButton::clicked, this, &PropertyEditor::editFrameTemplate);
        } else if (name == u"canChannels") {
            addCanChannelsRow(form, *def);
        } else if (name == u"stateMap") {
            const auto caps = industrialCapabilities(m_item->typeName(),
                                                     m_item->propertyValue(QStringLiteral("feedbackMode")).toString());
            const auto rules = itemValue(*def).toArray();
            const auto labelFor = [maxState = caps.sampleMaximum](const QJsonArray &arr) {
                return arr.isEmpty() ? tr("配置状态码映射（默认 0–%1）…").arg(std::max(0, maxState))
                                     : tr("已配置状态映射（%1 条）…").arg(arr.size());
            };
            auto *edit = new FluentQt::PushButton(labelFor(rules), m_content);
            edit->setObjectName(QStringLiteral("editIndustrialStateMap"));
            addRow(form, name, translated(def->label), edit, def->helpKey);
            connect(edit, &QPushButton::clicked, this, [this, name, edit, labelFor] {
                const QPointer<CanvasItem> item = m_item;
                if (!item)
                    return;
                const auto caps = industrialCapabilities(item->typeName(),
                                                         item->propertyValue(QStringLiteral("feedbackMode")).toString());
                const QJsonObject tables = m_project ? m_project->enumTables : QJsonObject{};
                const auto updated = editIndustrialStateMap(item->typeName(), caps, item->properties(), tables, window());
                if (!updated || !item || item != m_item)
                    return;
                commitProperty(name, *updated);
                edit->setText(labelFor(*updated));
            });
        } else if (name == u"cellPoints") {
            const auto cells = itemValue(*def).toArray();
            const auto labelFor = [](const QJsonArray &arr) {
                return arr.isEmpty() ? tr("选择单体数据点…") : tr("已选 %1 节单体…").arg(arr.size());
            };
            auto *edit = new FluentQt::PushButton(labelFor(cells), m_content);
            edit->setObjectName(QStringLiteral("editBmsCellPoints"));
            addRow(form, name, translated(def->label), edit, def->helpKey);
            connect(edit, &QPushButton::clicked, this, [this, name, edit, labelFor] {
                const QPointer<CanvasItem> item = m_item;
                if (!item)
                    return;
                const QJsonObject logic = m_project ? m_project->logic : QJsonObject{};
                const auto updated = editBmsCellPoints(item->propertyValue(name).toArray(), logic, window());
                if (!updated || !item || item != m_item)
                    return;
                commitProperty(name, *updated);
                edit->setText(labelFor(*updated));
            });
        } else if (!def->columns.isEmpty()) {
            const auto rows = itemValue(*def).toArray();
            auto *edit = new FluentQt::PushButton(tr("编辑（%1 项）").arg(rows.size()), m_content);
            if (name == u"tcpTargets")
                edit->setObjectName("editTcpTargets");
            addRow(form, name, translated(def->label), edit, def->helpKey);
            const PropDef propCopy = *def;
            connect(edit, &QPushButton::clicked, this, [this, propCopy] { editPropertyRows(propCopy); });
        } else if (def->type == PropType::Object) {
            if (name == QLatin1String("s7Command") || name == QLatin1String("curveS7"))
                addS7Rows(form, *def);
            else if (name == QLatin1String("opcuaCommand") || name == QLatin1String("curveOpcUa"))
                addOpcUaRows(form, *def);
            else if (name == QLatin1String("mcCommand") || name == QLatin1String("curveMc"))
                addMcRows(form, *def);
            else if (name == QLatin1String("scpiCommand") || name == QLatin1String("curveScpi"))
                addScpiRows(form, *def);
            else if (name == QLatin1String("pluginCommand") || name == QLatin1String("curvePlugin")) {
                addPluginRows(form, *def);
                if (name == QLatin1String("curvePlugin") && !m_item->meta().prop(QStringLiteral("curveAds"))) {
                    const QJsonObject adsDefaults{{QStringLiteral("address"), QStringLiteral("MAIN.fValue")},
                                                  {QStringLiteral("dataType"), QStringLiteral("float32")},
                                                  {QStringLiteral("periodMs"), 0}};
                    const PropDef adsCurveDef{QStringLiteral("curveAds"), tr("倍福 ADS 采集"), PropType::Object,
                                              adsDefaults, {}, std::nullopt, std::nullopt, false, {}};
                    addAdsRows(form, adsCurveDef);
                }
            } else if (name == QLatin1String("adsCommand") || name == QLatin1String("curveAds"))
                addAdsRows(form, *def);
        } else {
            auto *editor = createEditor(*def, itemValue(*def), [this, name](const QJsonValue &v) { commitProperty(name, v); });
            if (name == u"canId" && qobject_cast<FluentQt::LineEdit *>(editor)) {
                auto *line = static_cast<FluentQt::LineEdit *>(editor);
                auto *pick = new QAction(FluentQt::icon(FluentQt::FluentIcon::ChevronDownMed), tr("选择 CAN 报文"), line);
                line->addAction(pick, QLineEdit::TrailingPosition);
                connect(pick, &QAction::triggered, this, [this, line] {
                    const QPointer<CanvasItem> item = m_item;
                    const auto props = item->properties();
                    if (const auto frame = chooseCanMessage(m_project, currentWidgets(m_project, m_scene),
                            {props.value(QStringLiteral("commandTargetId")).toString(),
                             props.value(QStringLiteral("commandEndpoint")).toString()}, line->text(), window());
                        frame && item && item == m_item) {
                        item->setPropertyValue(QStringLiteral("commandTargetId"), frame->connectionId);
                        item->setPropertyValue(QStringLiteral("commandEndpoint"), frame->endpoint);
                        const QSignalBlocker blocker(line);
                        line->setText(frame->key);
                        commitProperty(QStringLiteral("canId"), frame->key);
                        QMetaObject::invokeMethod(this, [this] { rebuild(); }, Qt::QueuedConnection);
                    }
                });
            }
            QString label = translated(def->label);
            if (name == QLatin1String("mbValue")) {
                const int function = CommandEncoder::functionCode(m_item->propertyValue(QStringLiteral("mbFunc")).toString());
                const auto argument = CommandEncoder::modbusFunctionSpec(function).argument;
                label = argument == CommandEncoder::ModbusArgument::ReadCount ? tr("读取数量")
                      : argument == CommandEncoder::ModbusArgument::Coil ? tr("写入状态") : tr("写入值");
            }
            addRow(form, name, label, editor, def->helpKey);
        }
        if (name == u"modbusMapFile") {
            if (m_routeEdits.apply) {
                auto *import = new FluentQt::TransparentPushButton(tr("导入/生成点表…"), m_content);
                import->setObjectName(QStringLiteral("importModbusMap"));
                addRow(form, import->objectName(), {}, import);
                connect(import, &QPushButton::clicked, this, [this] {
                    if (!m_item)
                        return;
                    const InteractionScope scope(this);
                    importModbusPoints(m_routeEdits, {m_item->widgetId(), {}}, window());
                });
            }
            if (m_item->meta().prop(QStringLiteral("slaveInit"))) {
                auto *init = new FluentQt::PushButton(tr("按点表初始化从站"), m_content);
                init->setObjectName(QStringLiteral("applyModbusMapToSlave"));
                addRow(form, init->objectName(), {}, init);
                connect(init, &QPushButton::clicked, this, [this] {
                    if (!m_item)
                        return;
                    const InteractionScope scope(this);
                    const auto base = m_project ? m_project->assetBaseDir() : m_item->widget()->assetBaseDir();
                    const auto map = ModbusMap::loadAttachment(base, m_item->propertyValue("modbusMapFile").toString());
                    if (!map) {
                        updateVisibility();
                        return;
                    }
                    QString detail;
                    const auto properties = ModbusSlaveStore::propertiesForMap(*map, &detail);
                    if (properties) {
                        for (auto it = properties->begin(); it != properties->end(); ++it)
                            m_item->setPropertyValue(it.key(), it.value());
                        emit modified({});
                        refreshForm();
                    }
                    if (!detail.isEmpty())
                        emit message(tr("按点表初始化从站"), detail, !properties);
                });
            }
        }
        if (name == QLatin1String("defaultParser") && m_project) {
            addReceiveTemplateRow(form, QStringLiteral("connection.receiveTemplate"), ReceiveTarget::Connection);
            const auto chosen = FrameTemplates::receiveIds(m_item->properties());
            const bool inherited = chosen.isEmpty() && LinkParser::inheritsProject(m_item->propertyValue(name).toString());
            if (inherited && m_scene) {
                auto *settings = new FluentQt::TransparentPushButton(tr("工程解析设置"), m_content);
                addRow(form, {}, {}, settings);
                connect(settings, &QPushButton::clicked, this, [this] {
                    m_scene->clearSelection();
                    if (m_item)
                        showItem(nullptr);
                    ensureWidgetVisible(m_rows.value(QStringLiteral("parser")).second);
                });
            }
            if (!chosen.isEmpty())
                addReceivePreviewRow(form, QStringLiteral("templateParserPreview"));
            else if (inherited && LinkParser::hasEditableFraming(m_project->parserType()))
                addReceivePreviewRow(form, QStringLiteral("inheritedParserPreview"));
        }
        if (name == QLatin1String("curveKey"))
            addCanBindingRow(form, true);
        if (name == QLatin1String("highLimit"))
            addRow(form, QStringLiteral("limitsProblem"), {}, newProblemLabel(m_content));
    }
}

void PropertyEditor::addCanBindingRow(QFormLayout *form, bool curve)
{
    auto *row = new QWidget(m_content);
    auto *layout = new QVBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto *summary = new FluentQt::CaptionLabel(row);
    summary->setWordWrap(true);
    auto *edit = new FluentQt::PushButton(row);
    layout->addWidget(summary);
    layout->addWidget(edit);
    addRow(form, curve ? QStringLiteral("curve.canSignal") : QStringLiteral("binding.canSignal"), tr("CAN 信号"), row);
    if (curve)
        addRow(form, QStringLiteral("curveCanProblem"), {}, newProblemLabel(m_content));
    if (curve) {
        auto *batch = new FluentQt::PushButton(tr("批量添加 CAN 信号…"), m_content);
        batch->setObjectName(QStringLiteral("addCanSignalsToChart"));
        addRow(form, QStringLiteral("curve.canBatch"), {}, batch);
        connect(batch, &QPushButton::clicked, this, [this, batch] {
            const QPointer<CanvasItem> item = m_item;
            const auto props = item->properties();
            const int count = chartCurveCount(item->typeName(), props);
            const int limit = isTimingChart(item->typeName()) ? MaxTimingChannels : MaxRealtimeCurves;
            QList<int> free;
            QMultiHash<QPair<QString, QString>, QString> bound;
            for (int i = 0; i < limit; ++i) {
                const auto binding = chartCurveBinding(props, i);
                const auto mode = binding.value(QStringLiteral("parseMode")).toString();
                if (mode == ParseMode::CanField)
                    bound.insert({binding.value(QStringLiteral("sourceCardId")).toString(),
                                  binding.value(QStringLiteral("sourceEndpoint")).toString()},
                                 binding.value(QStringLiteral("key")).toString());
                if (mode == ParseMode::None || (mode == ParseMode::KeyValue && binding.value(QStringLiteral("key")).toString().isEmpty()))
                    free.append(i);
            }
            if (free.isEmpty()) {
                FluentQt::InfoBar::warning(tr("没有可用通道"), tr("请先解除一个通道的绑定。"), Qt::Horizontal,
                                          true, 3000, FluentQt::InfoBarPosition::TopRight, window());
                return;
            }
            const auto source = chartCurveBinding(props, editorCurve(*item));
            const DataRoute route{source.value(QStringLiteral("sourceCardId")).toString(),
                                  source.value(QStringLiteral("sourceEndpoint")).toString()};
            const auto selected = chooseCanSignals(m_project, currentWidgets(m_project, m_scene), route, int(free.size()), batch);
            if (selected.isEmpty() || !item || item != m_item)
                return;
            int firstAdded = -1;
            int newCount = count;
            for (const auto &signal : selected) {
                if (bound.contains({signal.connectionId, signal.endpoint}, signal.key))
                    continue;
                const int index = free.takeFirst();
                if (firstAdded < 0)
                    firstAdded = index;
                newCount = std::max(newCount, index + 1);
                const auto prefix = QStringLiteral("_curve_%1_").arg(index);
                item->setPropertyValue(prefix + QStringLiteral("name"), signal.name);
                item->setPropertyValue(prefix + QStringLiteral("parseMode"), ParseMode::CanField);
                item->setPropertyValue(prefix + QStringLiteral("sourceCardId"), signal.connectionId);
                item->setPropertyValue(prefix + QStringLiteral("sourceEndpoint"), signal.endpoint);
                item->setPropertyValue(prefix + QStringLiteral("key"), signal.key);
                item->setPropertyValue(prefix + QStringLiteral("expression"), QString());
            }
            if (firstAdded < 0)
                return;
            item->setPropertyValue(QStringLiteral("curveCount"), newCount);
            item->setPropertyValue(QStringLiteral("currentCurve"), firstAdded);
            const int scroll = verticalScrollBar()->value();
            rebuild();
            verticalScrollBar()->setValue(scroll);
            emit modified({});
        });
    }
    connect(edit, &QPushButton::clicked, this, [this, curve, edit] {
        const QPointer<CanvasItem> item = m_item;
        const int index = curve ? editorCurve(*item) : -1;
        const auto binding = curve ? chartCurveBinding(item->properties(), index) : item->binding();
        const auto widgets = currentWidgets(m_project, m_scene);
        const bool named = binding.value(QStringLiteral("parseMode")).toString() == ParseMode::CanField;
        QJsonObject changes;
        if (named) {
            const auto picked = chooseCanSignal(m_project, widgets,
                                                {binding.value(QStringLiteral("sourceCardId")).toString(),
                                                 binding.value(QStringLiteral("sourceEndpoint")).toString()},
                                                binding.value(QStringLiteral("key")).toString(), edit);
            if (!picked)
                return;
            changes = {{QStringLiteral("sourceCardId"), picked->connectionId},
                       {QStringLiteral("sourceEndpoint"), picked->endpoint},
                       {QStringLiteral("key"), picked->key}};
        } else {
            const DataRoute route{binding.value(QStringLiteral("sourceCardId")).toString(),
                                  binding.value(QStringLiteral("sourceEndpoint")).toString()};
            const auto source = resolveProjectRoute(widgets, m_project ? m_project->parserType() : QStringLiteral("line"),
                                                    RouteTransport::Can, route, RoutePurpose::DataPoint);
            const auto card = source && !source->connectionId.isEmpty() ? designerCanSources(widgets, *source).value(0)
                                                                       : CanSignalSource{};
            const auto fields = editCanBitBinding(m_project, binding, card, edit);
            if (!fields)
                return;
            changes = *fields;
        }
        if (!item || m_item != item || (curve && editorCurve(*item) != index))
            return;
        if (curve) {
            const auto prefix = QStringLiteral("_curve_%1_").arg(index);
            for (auto it = changes.cbegin(); it != changes.cend(); ++it)
                item->setPropertyValue(prefix + it.key(), it.value());
        } else {
            auto updated = binding;
            for (auto it = changes.cbegin(); it != changes.cend(); ++it)
                updated.insert(it.key(), it.value());
            item->setBinding(updated);
        }
        const int scroll = verticalScrollBar()->value();
        rebuild();
        verticalScrollBar()->setValue(scroll);
        emit modified(QString());
    });
}

void PropertyEditor::updateCanBindingRow(const QJsonObject &binding, bool curve)
{
    const auto key = curve ? QStringLiteral("curve.canSignal") : QStringLiteral("binding.canSignal");
    const auto mode = binding.value(QStringLiteral("parseMode")).toString();
    const bool named = mode == ParseMode::CanField;
    setRowVisible(key, named || mode == ParseMode::CanSignal);
    if (!named && mode != ParseMode::CanSignal)
        return;
    auto *row = m_rows.value(key).second;
    auto *edit = row->findChild<QPushButton *>();
    auto *summary = row->findChild<QLabel *>();
    QString text;
    if (named) {
        text = binding.value(QStringLiteral("key")).toString();
    } else {
        const auto id = binding.value(QStringLiteral("canId")).toString();
        if (!id.isEmpty()) {
            const auto address = Can::parseId(id);
            const auto span = tr("起始位 %1 · %2 位").arg(binding.value(QStringLiteral("canStartBit")).toInt())
                                  .arg(binding.value(QStringLiteral("canBitLength")).toInt());
            text = QStringLiteral("%1 · %2 · %3").arg(address ? Can::idText(*address) : id, span,
                binding.value(QStringLiteral("canByteOrder")).toString(CanByteOrder::Intel));
            const auto prefix = binding.value(QStringLiteral("canPrefix")).toString().trimmed();
            if (!prefix.isEmpty())
                text += u'\n' + tr("匹配前缀(HEX)") + u' ' + prefix;
        }
    }
    summary->setText(text);
    summary->setVisible(!text.isEmpty());
    edit->setText(named ? tr("可视化选信号…") : tr("可视化编辑…"));
    edit->setAccessibleName(edit->text());
    edit->setObjectName(named ? (curve ? QStringLiteral("pickCurveCanSignal") : QStringLiteral("pickBindingCanSignal"))
                              : (curve ? QStringLiteral("editCurveCanBits") : QStringLiteral("editBindingCanBits")));
}

void PropertyEditor::addCanChannelsRow(QFormLayout *form, const PropDef &def)
{
    auto *row = new QWidget(m_content);
    auto *layout = new QVBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto *preset = new FluentQt::ComboBox(row);
    preset->setObjectName(QStringLiteral("canChannelPreset"));
    preset->addItem(tr("单通道"), {}, QStringLiteral("0"));
    preset->addItem(tr("双通道 (CAN0–1)"), {}, QStringLiteral("2"));
    preset->addItem(tr("四通道 (CAN0–3)"), {}, QStringLiteral("4"));
    preset->addItem(tr("自定义"), {}, QStringLiteral("-1"));
    preset->setItemEnabled(3, false);
    layout->addWidget(preset);
    auto *edit = new FluentQt::PushButton(tr("配置通道…"), row);
    edit->setObjectName(QStringLiteral("editCanChannelsButton"));
    layout->addWidget(edit);
    addRow(form, def.name, translated(def.label), row, def.helpKey);
    addRow(form, QStringLiteral("canChannelsProblem"), {}, newProblemLabel(m_content));
    connect(edit, &QPushButton::clicked, this, &PropertyEditor::editCanChannels);
    connect(preset, &FluentQt::ComboBox::currentIndexChanged, this, [this, preset] {
        const int count = selectedValue(preset).toInt();
        const auto properties = m_item->properties();
        const auto previous = parseCanChannels(properties.value(QStringLiteral("canChannels")));
        QList<CanChannelTarget> channels;
        for (int row = 0; row < count; ++row) {
            const auto id = QStringLiteral("CAN%1").arg(row);
            const auto existing = std::find_if(previous.cbegin(), previous.cend(), [&](const CanChannelTarget &target) {
                return target.id == id;
            });
            CanChannelTarget target;
            target.id = id;
            channels.append(existing != previous.cend() ? *existing : target);
        }
        if (const auto problem = normalizeCanChannels(channels, properties); !problem.isEmpty()) {
            FluentQt::InfoBar::warning(tr("多通道配置"), problem, Qt::Horizontal, true, 4000,
                                      FluentQt::InfoBarPosition::TopRight, window());
            updateVisibility();
            return;
        }
        commitCardRoutes(QStringLiteral("canChannels"), toJson(channels), properties.value("canChannels"));
    });
}

void PropertyEditor::commitCardRoutes(const QString &field, const QJsonArray &rows, const QJsonValue &expected)
{
    if (m_loading || !m_item)
        return;
    const InteractionScope scope(this);
    if (m_item->properties().value(field) != expected) {
        FluentQt::InfoBar::warning(tr("批量迁移连接与子通道"), tr("连接配置已变化，请重新预览"), Qt::Horizontal, true,
                                   4000, FluentQt::InfoBarPosition::TopRight, window());
        updateVisibility();
        return;
    }
    const auto card = m_item->toJson();
    if (m_routeEdits.apply) {
        editCardRoutes(m_routeEdits, card, field, rows, window());
    } else if (m_project) {
        // The property panel is also usable with a standalone CanvasItem outside DesignerPage.
        const auto read = [this, card] {
            Project snapshot = *m_project;
            snapshot.widgets = currentWidgets(m_project, m_scene);
            const auto id = card.value("id");
            bool found = false;
            visitWidgets(snapshot.widgets, [&](const QJsonObject &w) {
                found = w.value("id") == id;
                return !found;
            });
            if (!found)
                snapshot.widgets.append(card);
            return snapshot;
        };
        const ProjectEdits edits{read, [&](const ProjectEdits::Mutation &mutation, const QString &) {
            const auto original = read();
            auto candidate = original;
            mutation(candidate);
            if (candidate.widgets == original.widgets && candidate.logic == original.logic)
                return;
            applyProjectDraft(candidate);
            m_item->setPropertyValue(field, rows);
            emit modified({});
        }};
        editCardRoutes(edits, card, field, rows, window());
    } else {
        commitProperty(field, rows);
    }
    updateVisibility();
}

void PropertyEditor::editCanChannels()
{
    const InteractionScope scope(this);
    const QPointer<CanvasItem> item = m_item;
    const auto properties = item->properties();
    auto channels = parseCanChannels(properties.value(QStringLiteral("canChannels")));
    const auto assetBase = m_project ? m_project->assetBaseDir() : QString();
    CanSettings settings;
    settings.adapter = item->propertyValue(QStringLiteral("defaultAdapter")).toString();
    settings.zlgModel = item->propertyValue(QStringLiteral("zlgModel")).toString();
    const auto caps = CanAdapter::caps(settings.adapter, settings.zlgModel);
    const int limit = caps.channelCount > 0 ? caps.channelCount : 8;

    AppDialog dialog(tr("多通道配置"), window());
    dialog.setObjectName(QStringLiteral("canChannelsEditor"));
    dialog.setPreferredSize({760, 520});
    auto *actions = new QHBoxLayout;
    auto *add = new FluentQt::PushButton(tr("添加通道"), dialog.widget());
    auto *edit = new FluentQt::PushButton(tr("修改参数…"), dialog.widget());
    auto *remove = new FluentQt::PushButton(tr("删除所选"), dialog.widget());
    add->setObjectName(QStringLiteral("addCanChannel"));
    edit->setObjectName(QStringLiteral("editCanChannelParameters"));
    remove->setObjectName(QStringLiteral("removeCanChannel"));
    actions->addWidget(add);
    actions->addWidget(edit);
    actions->addWidget(remove);
    actions->addStretch();
    dialog.viewLayout()->addLayout(actions);
    auto *table = new FluentQt::TableWidget(dialog.widget());
    table->setObjectName(QStringLiteral("canChannelConfigurationRows"));
    configureTablePanel(table, 32);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setColumnCount(4);
    table->setHorizontalHeaderLabels({tr("通道"), tr("物理通道"), tr("波特率"), tr("DBC 文件")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    table->setColumnWidth(0, 154);
    table->setColumnWidth(1, 144);
    table->setColumnWidth(2, 100);
    dialog.viewLayout()->addWidget(table, 1);
    auto *problem = newProblemLabel(dialog.widget());
    problem->hide();
    dialog.viewLayout()->addWidget(problem);
    const auto selectionChanged = [&] {
        add->setEnabled(channels.size() < limit);
        edit->setEnabled(table->currentRow() >= 0);
        remove->setEnabled(table->currentRow() >= 0);
    };
    const auto populate = [&](int selected) {
        table->setRowCount(int(channels.size()));
        for (int row = 0; row < channels.size(); ++row) {
            const auto &target = channels.at(row);
            const auto resolved = resolveCanChannelSettings(settings, properties, target, row);
            QString physical = resolved.channel;
            if (settings.adapter == CanAdapter::Zlg)
                physical = QString::number(resolved.channelIndex);
            else if (physical.isEmpty())
                physical = settings.adapter == CanAdapter::Virtual ? tr("回环") : tr("自动");
            const QStringList columns{canChannelLabel(target), physical,
                                       target.bitrate.isEmpty() ? tr("跟随卡片") : target.bitrate, target.dbcFile};
            for (int column = 0; column < columns.size(); ++column) {
                auto *cell = new QTableWidgetItem(columns.at(column));
                cell->setToolTip(cell->text());
                table->setItem(row, column, cell);
            }
        }
        if (!channels.isEmpty())
            table->setCurrentCell(std::clamp(selected, 0, int(channels.size()) - 1), 0);
        selectionChanged();
    };
    const auto addRow = [&] {
        QSet<QString> ids;
        for (const auto &target : std::as_const(channels))
            ids.insert(target.id);
        for (int index = 0; index < 8; ++index) {
            const auto id = QStringLiteral("CAN%1").arg(index);
            if (!ids.contains(id)) {
                CanChannelTarget target;
                target.id = id;
                channels.append(target);
                return;
            }
        }
    };
    const auto editRow = [&](int row) {
        if (row < 0)
            return;
        AppDialog parameters(tr("修改参数…") + QStringLiteral(" · ") + channels.at(row).id, &dialog);
        parameters.setObjectName(QStringLiteral("canChannelParametersEditor"));
        parameters.setPreferredSize({530, 570});
        auto *area = new FluentQt::ScrollArea(parameters.widget());
        area->enableTransparentBackground();
        area->setWidgetResizable(true);
        area->setFrameShape(QFrame::NoFrame);
        auto *content = new QWidget;
        auto *fields = new QFormLayout(content);
        fields->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        fields->setVerticalSpacing(8);
        area->setWidget(content);
        parameters.viewLayout()->addWidget(area, 1);
        const auto read = addCanChannelFields(fields, settings, channels.at(row), CanChannelEditMode::Project, {}, assetBase);
        if (parameters.exec() == QDialog::Accepted) {
            channels[row] = read();
            populate(row);
        }
    };
    connect(table, &QTableWidget::currentCellChanged, &dialog, selectionChanged);
    connect(table, &QTableWidget::cellDoubleClicked, &dialog, editRow);
    connect(edit, &QPushButton::clicked, &dialog, [&] { editRow(table->currentRow()); });
    connect(add, &QPushButton::clicked, &dialog, [&] {
        addRow();
        populate(int(channels.size()) - 1);
    });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        const int row = table->currentRow();
        if (row >= 0) {
            channels.removeAt(row);
            populate(row);
        }
    });
    if (channels.isEmpty())
        for (int i = 0; i < std::min(2, limit); ++i)
            addRow();
    populate(0);
    dialog.setValidator([&] {
        const auto error = normalizeCanChannels(channels, properties);
        problem->setProblem(error);
        problem->setVisible(!error.isEmpty());
        return error.isEmpty();
    });
    if (dialog.exec() == QDialog::Accepted && item && item == m_item)
        commitCardRoutes(QStringLiteral("canChannels"), toJson(channels), properties.value("canChannels"));
}

void PropertyEditor::editPropertyRows(const PropDef &def)
{
    const InteractionScope scope(this);
    const QPointer<CanvasItem> item = m_item;
    const auto existing = itemValue(def).toArray();
    const bool editingOptions = def.name == QLatin1String("options");
    const bool ranges = def.name == u"colorRanges";
    const bool recordColumns = def.name == QLatin1String("recordColumns");
    const bool tcpTargets = def.name == u"tcpTargets";
    const int defaultPort = tcpTargets ? item->propertyValue(QStringLiteral("defaultPort")).toInt(8080) : 0;
    const bool pointColumns = recordColumns &&
                              item->propertyValue(QStringLiteral("recordSource")).toString() == QLatin1String("points");
    const auto pointFields = pointColumns ? dataPointNames(m_project) + QStringList{QStringLiteral("@time")} : QStringList{};
    const int previousIndex = editingOptions ? item->propertyValue(QStringLiteral("currentIndex")).toInt() : -1;
    auto *dialog = new AppDialog(translated(def.label), window());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setPreferredSize(tcpTargets ? QSize(800, 650) : QSize(560, 430));
    auto *table = new FluentQt::TableWidget(dialog);
    table->setObjectName(def.name + QStringLiteral("Rows"));
    if (ranges) {
        auto *hint = new FluentQt::BodyLabel(tr("下限包含本值，按升序填写。首行下限留空可覆盖更低的数值。"), dialog);
        hint->setWordWrap(true);
        dialog->viewLayout()->addWidget(hint);
    }
    if (tcpTargets) {
        auto *hint = new FluentQt::BodyLabel(tr("留空时，卡片使用单连接模式。"), dialog);
        hint->setWordWrap(true);
        dialog->viewLayout()->addWidget(hint);
    }
    configureTablePanel(table, tcpTargets ? 32 : 38);
    table->setColumnCount(int(def.columns.size()));
    QStringList labels;
    for (const auto &column : def.columns)
        labels.append(translated(column.second));
    if (pointColumns)
        labels[0] = tr("工程数据点");
    if (recordColumns) {
        const DataRoute source{item->propertyValue(QStringLiteral("sourceCardId")).toString(),
                               item->propertyValue(QStringLiteral("sourceEndpoint")).toString()};
        const auto fields = pointColumns ? pointFields :
            receivedFieldNames(m_project, currentWidgets(m_project, m_scene), source) + QStringList{QStringLiteral("@time")};
        table->setItemDelegateForColumn(0, new RecordFieldDelegate(fields, pointChoiceLabels(pointColumns ? m_project : nullptr), table));
    }
    table->setHorizontalHeaderLabels(labels);
    table->horizontalHeader()->setSectionResizeMode(tcpTargets ? QHeaderView::Interactive : QHeaderView::Stretch);
    if (tcpTargets) {
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        table->setColumnWidth(0, 160);
        table->setColumnWidth(2, 90);
    }
    const auto add = [table, columns = def.columns](const QJsonObject &values, int originalIndex) {
        const int row = table->rowCount();
        table->insertRow(row);
        for (int column = 0; column < columns.size(); ++column) {
            auto *cell = new QTableWidgetItem(values.value(columns.at(column).first).toVariant().toString());
            cell->setData(Qt::UserRole, originalIndex);
            table->setItem(row, column, cell);
        }
    };
    for (int row = 0; row < existing.size(); ++row)
        add(existing.at(row).toObject(), row);
    dialog->viewLayout()->addWidget(table, 1);

    auto *actions = new QHBoxLayout;
    auto *append = new FluentQt::PushButton(tr("添加"), dialog);
    auto *remove = new FluentQt::PushButton(tr("删除所选"), dialog);
    auto *up = new FluentQt::PushButton(tr("上移"), dialog);
    auto *down = new FluentQt::PushButton(tr("下移"), dialog);
    for (auto *button : {append, remove, up, down})
        actions->addWidget(button);
    if (ranges) {
        auto *pick = new FluentQt::PushButton(tr("选择颜色"), dialog);
        actions->addWidget(pick);
        const auto swatch = [](QTableWidgetItem *cell) {
            if (cell->column() == 1) {
                const QColor color(cell->text());
                if (cell->data(Qt::DecorationRole).value<QColor>() != color)
                    cell->setData(Qt::DecorationRole, color);
            }
        };
        for (int row = 0; row < table->rowCount(); ++row)
            swatch(table->item(row, 1));
        connect(table, &QTableWidget::itemChanged, dialog, swatch);
        connect(pick, &QPushButton::clicked, dialog, [dialog, table] {
            if (auto *cell = table->item(table->currentRow(), 1)) {
                const QColor color = chooseColor(QColor(cell->text()), tr("选择颜色"), dialog);
                if (color.isValid())
                    cell->setText(color.name());
            }
        });
    }
    const auto readRows = [table, columns = def.columns, tcpTargets] {
        QJsonArray rows;
        for (int row = 0; row < table->rowCount(); ++row) {
            QJsonObject values;
            for (int column = 0; column < columns.size(); ++column) {
                const auto &name = columns.at(column).first;
                const auto value = table->item(row, column)->text().trimmed();
                if (name != u"modbusMapFile" || !value.isEmpty())
                    values.insert(name, tcpTargets && name == u"port" ? QJsonValue(value.toInt()) : QJsonValue(value));
            }
            rows.append(values);
        }
        return rows;
    };
    if (tcpTargets) {
        auto *browse = new FluentQt::PushButton(tr("选择点表文件…"), dialog);
        actions->addWidget(browse);
        const QDir base(m_project ? m_project->assetBaseDir() : item->widget()->assetBaseDir());
        connect(browse, &QPushButton::clicked, dialog, [table, dialog, base] {
            if (auto *cell = table->item(table->currentRow(), 3)) {
                const auto path = QFileDialog::getOpenFileName(dialog, tr("选择点表文件…"), base.absoluteFilePath(cell->text()),
                                                              tr("JSON 点表 (*.mbmap.json *.json)"));
                if (!path.isEmpty())
                    cell->setText(base.relativeFilePath(path));
            }
        });
        auto *paste = new FluentQt::PushButton(tr("批量填地址…"), dialog);
        paste->setObjectName(QStringLiteral("tcpBatchEndpoints"));
        actions->addWidget(paste);
        connect(paste, &QPushButton::clicked, dialog, [dialog, paste, table, add, readRows, defaultPort] {
            auto *batch = new AppDialog(tr("批量填地址"), dialog);
            batch->setObjectName(QStringLiteral("tcpBatchEndpointDialog"));
            batch->setAttribute(Qt::WA_DeleteOnClose);
            batch->setPreferredSize(QSize(488, 510));
            // Fluent overlays may both be parented to the window.
            paste->setEnabled(false);
            connect(batch, &QDialog::finished, paste, [paste] { paste->setEnabled(true); });
            connect(dialog, &QDialog::finished, batch, &QDialog::reject);
            connect(dialog, &QObject::destroyed, batch, [batch] {
                batch->hide();
                batch->deleteLater();
            });
            auto *hint = new FluentQt::BodyLabel(tr("每行填写一个主机名或 IP 地址。"), batch);
            hint->setWordWrap(true);
            batch->viewLayout()->addWidget(hint);
            auto *addresses = new FluentQt::PlainTextEdit(batch);
            addresses->setObjectName(QStringLiteral("tcpBatchAddresses"));
            addresses->setAccessibleName(tr("地址"));
            batch->viewLayout()->addWidget(addresses, 1);

            auto *port = new FluentQt::SpinBox(batch);
            port->setObjectName(QStringLiteral("tcpBatchPort"));
            port->setRange(1, 65535);
            port->setValue(defaultPort);
            auto *label = new FluentQt::BodyLabel(tr("统一端口"), batch);
            label->setBuddy(port);
            auto *portRow = new QHBoxLayout;
            portRow->setSpacing(12);
            portRow->addWidget(label, 0, Qt::AlignVCenter);
            portRow->addWidget(port, 1, Qt::AlignVCenter);
            batch->viewLayout()->addLayout(portRow);
            auto *problem = newProblemLabel(batch);
            problem->hide();
            batch->viewLayout()->addWidget(problem);

            batch->setValidator([addresses, port, add, readRows, table = QPointer(table), problem] {
                if (!table)
                    return false;
                auto combined = readRows();
                const int first = table->rowCount();
                for (const auto &line : addresses->toPlainText().split(u'\n')) {
                    const auto host = line.trimmed();
                    if (!host.isEmpty())
                        combined.append(QJsonObject{{"host", host}, {"port", port->value()}});
                }
                QString error;
                if (combined.size() == first)
                    error = tr("请先填写地址。");
                else
                    parseTcpTargets(combined, &error);
                if (!error.isEmpty()) {
                    problem->setProblem(error);
                    problem->show();
                    return false;
                }
                for (int row = first; row < combined.size(); ++row)
                    add(combined.at(row).toObject(), -1);
                table->setCurrentCell(first, 1);
                table->scrollTo(table->currentIndex());
                return true;
            });
            batch->open();
            addresses->setFocus();
        });
    }
    dialog->viewLayout()->addLayout(actions);
    auto *problem = newProblemLabel(dialog);
    problem->hide();
    dialog->viewLayout()->addWidget(problem);
    QJsonObject defaults;
    if (ranges)
        defaults.insert(QStringLiteral("color"), QStringLiteral("#008040"));
    if (tcpTargets)
        defaults.insert(QStringLiteral("port"), defaultPort);
    connect(append, &QPushButton::clicked, dialog, [table, add, defaults, tcpTargets] {
        add(defaults, -1);
        const int row = table->rowCount() - 1;
        table->doItemsLayout();
        const int column = tcpTargets ? 1 : 0;
        table->setCurrentCell(row, column);
        table->scrollTo(table->currentIndex());
        table->editItem(table->item(row, column));
    });
    connect(remove, &QPushButton::clicked, dialog, [table] {
        if (table->currentRow() >= 0)
            table->removeRow(table->currentRow());
    });
    const auto move = [table](int offset) {
        const int row = table->currentRow(), target = row + offset;
        if (row < 0 || target < 0 || target >= table->rowCount())
            return;
        for (int column = 0; column < table->columnCount(); ++column) {
            auto *originItem = table->takeItem(row, column);
            table->setItem(row, column, table->takeItem(target, column));
            table->setItem(target, column, originItem);
        }
        table->setCurrentCell(target, 0);
    };
    connect(up, &QPushButton::clicked, dialog, [move] { move(-1); });
    connect(down, &QPushButton::clicked, dialog, [move] { move(1); });
    dialog->setValidator([table, problem, pointFields, ranges, tcpTargets, readRows] {
        if (ranges || tcpTargets) {
            QString error;
            if (tcpTargets)
                parseTcpTargets(readRows(), &error);
            else
                parseColorRanges(readRows(), &error);
            problem->setProblem(error);
            problem->setVisible(!error.isEmpty());
            return error.isEmpty();
        }
        for (int row = 0; row < table->rowCount(); ++row) {
            const QString field = table->item(row, 0)->text().trimmed();
            if (field.isEmpty() || (!pointFields.isEmpty() && !pointFields.contains(field))) {
                problem->setProblem(pointFields.isEmpty() ? tr("请填写第 %1 行的名称或来源字段").arg(row + 1)
                                                         : tr("请为第 %1 行选择工程数据点或 @time").arg(row + 1));
                problem->show();
                table->setCurrentCell(row, 0);
                return false;
            }
        }
        return true;
    });
    const auto originalRows = item->properties().value(def.name);
    connect(dialog, &QDialog::accepted, this, [this, item, table, def, previousIndex, editingOptions, readRows, originalRows] {
        if (!item || item != m_item)
            return;
        int selected = -1;
        for (int row = 0; row < table->rowCount(); ++row) {
            if (previousIndex >= 0 && table->item(row, 0)->data(Qt::UserRole).toInt() == previousIndex)
                selected = row;
        }
        if (editingOptions)
            item->setPropertyValue(QStringLiteral("currentIndex"), std::max(0, selected));
        const auto rows = readRows();
        if (def.name == u"tcpTargets") {
            // The Fluent dialog emits accepted from its final animation tick. Open the next
            // modal after that tick returns so its own accept/cancel animations can finish.
            QMetaObject::invokeMethod(this, [this, item, rows, originalRows] {
                if (item && item == m_item)
                    commitCardRoutes(QStringLiteral("tcpTargets"), rows, originalRows);
            }, Qt::QueuedConnection);
            return;
        }
        if (auto *edit = qobject_cast<QPushButton *>(m_rows.value(def.name).second))
            edit->setText(tr("编辑（%1 项）").arg(rows.size()));
        commitProperty(def.name, rows);
    });
    dialog->open();
}

void PropertyEditor::addS7Rows(QFormLayout *form, const PropDef &def)
{
    const QJsonObject object = itemValue(def).toObject();
    QList<PropDef> fields{
        {QStringLiteral("address"), tr("S7 地址"), PropType::String, QStringLiteral("DB1.DBD4"), {},
         std::nullopt, std::nullopt, false, {}, QStringLiteral("s7.addressing")},
        {QStringLiteral("dataType"), tr("S7 数据类型"), PropType::Enum, QStringLiteral("REAL"), S7::dataTypes(),
         std::nullopt, std::nullopt, false, {}}};
    if (def.name == QLatin1String("curveS7")) {
        fields.append({QStringLiteral("period"), tr("采集周期(ms)"), PropType::Int, 0, {}, 0, 60000, false, {}});
    } else {
        fields.append({QStringLiteral("value"), tr("写入值"), PropType::String, QStringLiteral("1"), {}, std::nullopt, std::nullopt, false, {}});
        fields.append({QStringLiteral("onValue"), tr("开启写入值"), PropType::String, QStringLiteral("1"), {}, std::nullopt, std::nullopt, false, {}});
        fields.append({QStringLiteral("offValue"), tr("关闭写入值"), PropType::String, QStringLiteral("0"), {}, std::nullopt, std::nullopt, false, {}});
    }
    QLineEdit *addressEdit = nullptr;
    FluentQt::ComboBox *typeCombo = nullptr;
    QWidget *addressRow = nullptr;
    for (const PropDef &field : fields) {
        const auto current = object.value(field.name);
        auto *editor = createEditor(field, current.isUndefined() ? field.defaultValue : current,
                                    [this, root = def.name, name = field.name, defaults = def.defaultValue.toObject()](const QJsonValue &value) {
            auto settings = m_item->properties().value(storageKey(root)).toObject();
            if (settings.isEmpty())
                settings = defaults;
            settings.insert(name, value);
            commitProperty(root, settings, name);
        });
        if (field.name == QLatin1String("period")) {
            if (auto *spin = qobject_cast<QSpinBox *>(editor)) {
                spin->setSpecialValueText(tr("默认周期"));
            }
        }
        if (field.name == QLatin1String("address")) {
            addressEdit = qobject_cast<QLineEdit *>(editor);
            auto *row = new QWidget(m_content);
            auto *box = new QHBoxLayout(row);
            box->setContentsMargins(0, 0, 0, 0);
            box->setSpacing(4);
            box->addWidget(editor, 1);
            auto *build = new FluentQt::TransparentToolButton(FluentQt::icon(FluentQt::FluentIcon::Edit), row);
            build->setObjectName(QStringLiteral("s7AddressBuilderButton_%1").arg(def.name));
            keepSquareBeside(build, editor);
            fluentToolTip(build, tr("可视化构建 S7 地址"));
            box->addWidget(build);
            addressRow = row;
            addRow(form, def.name + QLatin1Char('.') + field.name, field.label, row, field.helpKey);
            continue;
        }
        if (field.name == QLatin1String("dataType")) {
            typeCombo = qobject_cast<FluentQt::ComboBox *>(editor);
        }
        addRow(form, def.name + QLatin1Char('.') + field.name, field.label, editor, field.helpKey);
    }
    if (addressRow && addressEdit && typeCombo) {
        auto *build = addressRow->findChild<QToolButton *>();
        const bool writeOnly = def.name == QLatin1String("s7Command");
        connect(build, &QToolButton::clicked, this, [this, addressEdit, typeCombo, writeOnly]() {
            openS7AddressBuilder(window(), addressEdit->text(), selectedValue(typeCombo), writeOnly,
                                 [addressEdit, typeCombo](const QString &addr, const QString &type) {
                                     addressEdit->setText(addr);
                                     selectValue(typeCombo, type);
                                 });
        });
    }
}

void PropertyEditor::addOpcUaRows(QFormLayout *form, const PropDef &def)
{
    const QJsonObject object = itemValue(def).toObject();
    QList<PropDef> fields{
        {QStringLiteral("nodeId"), tr("OPC UA 节点 ID"), PropType::String, QStringLiteral("ns=2;s=Demo.Value"), {},
         std::nullopt, std::nullopt, false, {}},
        {QStringLiteral("dataType"), tr("OPC UA 数据类型"), PropType::Enum, QStringLiteral("Auto"), OpcUa::dataTypes(),
         std::nullopt, std::nullopt, false, {}}};
    if (def.name == QLatin1String("curveOpcUa")) {
        fields.append({QStringLiteral("samplingMs"), tr("采样周期(ms)"), PropType::Int, 0, {}, 0, 60000, false, {}});
    } else {
        fields.append({QStringLiteral("value"), tr("写入值"), PropType::String, QStringLiteral("1"), {}, std::nullopt,
                       std::nullopt, false, {}});
        fields.append({QStringLiteral("onValue"), tr("开启写入值"), PropType::String, QStringLiteral("true"), {},
                       std::nullopt, std::nullopt, false, {}});
        fields.append({QStringLiteral("offValue"), tr("关闭写入值"), PropType::String, QStringLiteral("false"), {},
                       std::nullopt, std::nullopt, false, {}});
    }
    QLineEdit *nodeEdit = nullptr;
    FluentQt::ComboBox *typeCombo = nullptr;
    QToolButton *browseBtn = nullptr;
    for (const PropDef &field : fields) {
        const auto current = object.value(field.name);
        auto *editor = createEditor(
            field, current.isUndefined() ? field.defaultValue : current,
            [this, root = def.name, name = field.name, defaults = def.defaultValue.toObject()](const QJsonValue &value) {
                auto settings = m_item->properties().value(storageKey(root)).toObject();
                if (settings.isEmpty())
                    settings = defaults;
                settings.insert(name, value);
                commitProperty(root, settings, name);
            });
        if (field.name == QLatin1String("samplingMs")) {
            if (auto *spin = qobject_cast<QSpinBox *>(editor))
                spin->setSpecialValueText(tr("默认周期"));
        }
        if (field.name == QLatin1String("nodeId")) {
            nodeEdit = qobject_cast<QLineEdit *>(editor);
            auto *row = new QWidget(m_content);
            auto *box = new QHBoxLayout(row);
            box->setContentsMargins(0, 0, 0, 0);
            box->setSpacing(4);
            box->addWidget(editor, 1);
            browseBtn = new FluentQt::TransparentToolButton(FluentQt::icon(FluentQt::FluentIcon::Search), row);
            browseBtn->setObjectName(QStringLiteral("opcuaNodeBrowserButton_%1").arg(def.name));
            keepSquareBeside(browseBtn, editor);
            fluentToolTip(browseBtn, tr("在线浏览 OPC UA 节点"));
            box->addWidget(browseBtn);
            addRow(form, def.name + QLatin1Char('.') + field.name, field.label, row, field.helpKey);
            continue;
        }
        if (field.name == QLatin1String("dataType"))
            typeCombo = qobject_cast<FluentQt::ComboBox *>(editor);
        addRow(form, def.name + QLatin1Char('.') + field.name, field.label, editor, field.helpKey);
    }
    if (browseBtn && nodeEdit && typeCombo && m_project) {
        const QString rootName = def.name;
        connect(browseBtn, &QToolButton::clicked, this, [this, nodeEdit, typeCombo, rootName]() {
            if (!m_project || !m_item)
                return;
            const QString preferred = rootName == QLatin1String("opcuaCommand")
                                          ? m_item->propertyValue(QStringLiteral("commandTargetId")).toString()
                                          : m_item->propertyValue(storageKey(QStringLiteral("curveSourceCardId"))).toString();
            auto *dialog =
                new OpcUaBrowserDialog(*m_project, OpcUaBrowserDialog::Mode::PickSingleNode, window(), preferred);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            QPointer<PropertyEditor> self(this);
            QPointer<OpcUaBrowserDialog> guard(dialog);
            QPointer<QLineEdit> nodeGuard(nodeEdit);
            QPointer<FluentQt::ComboBox> typeGuard(typeCombo);
            if (dialog->exec() != QDialog::Accepted || !self || !guard || !nodeGuard || !typeGuard)
                return;
            const auto picked = guard->pickedNode();
            if (!picked)
                return;
            if (rootName == QLatin1String("opcuaCommand") && !picked->point.isWritable())
                return;
            if (!picked->sourceCardId.isEmpty()) {
                const QString cardProp = rootName == QLatin1String("opcuaCommand")
                                             ? QStringLiteral("commandTargetId")
                                             : storageKey(QStringLiteral("curveSourceCardId"));
                commitProperty(cardProp, picked->sourceCardId);
            }
            nodeGuard->setText(picked->point.nodeId.canonical);
            selectValue(typeGuard, picked->point.dataType);
        });
    }
}

void PropertyEditor::addMcRows(QFormLayout *form, const PropDef &def)
{
    const QJsonObject object = itemValue(def).toObject();
    QList<PropDef> fields{
        {QStringLiteral("address"), tr("MC 软元件地址"), PropType::String, QStringLiteral("D100"), {}, std::nullopt,
         std::nullopt, false, {}},
        {QStringLiteral("dataType"), tr("MC 数据类型"), PropType::Enum, QStringLiteral("uint16"), Mc::dataTypes(),
         std::nullopt, std::nullopt, false, {}},
        {QStringLiteral("wordOrder"), tr("MC 字序"), PropType::Enum, Mc::WordOrderLowFirst, Mc::wordOrders(),
         std::nullopt, std::nullopt, false, {}},
    };
    if (def.name == QLatin1String("curveMc")) {
        fields.append({QStringLiteral("periodMs"), tr("MC 采集周期(ms)"), PropType::Int, 0, {}, 0, 60000, false, {}});
    } else {
        fields.append({QStringLiteral("stringLen"), tr("MC 字符串长度"), PropType::Int, 16, {}, 1, 128, false, {}});
        fields.append({QStringLiteral("value"), tr("写入值"), PropType::String, QStringLiteral("1"), {}, std::nullopt,
                       std::nullopt, false, {}});
        fields.append({QStringLiteral("onValue"), tr("开启写入值"), PropType::String, QStringLiteral("1"), {},
                       std::nullopt, std::nullopt, false, {}});
        fields.append({QStringLiteral("offValue"), tr("关闭写入值"), PropType::String, QStringLiteral("0"), {},
                       std::nullopt, std::nullopt, false, {}});
    }
    for (const PropDef &field : fields) {
        const auto current = object.value(field.name);
        auto *editor = createEditor(
            field, current.isUndefined() ? field.defaultValue : current,
            [this, root = def.name, name = field.name, defaults = def.defaultValue.toObject()](const QJsonValue &value) {
                auto settings = m_item->properties().value(storageKey(root)).toObject();
                if (settings.isEmpty())
                    settings = defaults;
                settings.insert(name, value);
                commitProperty(root, settings, name);
            });
        if (field.name == QLatin1String("periodMs")) {
            if (auto *spin = qobject_cast<QSpinBox *>(editor))
                spin->setSpecialValueText(tr("默认周期"));
        }
        if (field.name == QLatin1String("address")) {
            if (auto *edit = qobject_cast<QLineEdit *>(editor))
                edit->setPlaceholderText(QStringLiteral("D100 / D100.5 / M0 / X0"));
        }
        addRow(form, def.name + QLatin1Char('.') + field.name, field.label, editor, field.helpKey);
    }
}

void PropertyEditor::addScpiRows(QFormLayout *form, const PropDef &def)
{
    const QJsonObject object = itemValue(def).toObject();
    const bool isCurve = def.name == QLatin1String("curveScpi");
    if (isCurve) {
        const QList<PropDef> fields{
            {QStringLiteral("command"), tr("SCPI 查询命令"), PropType::String, QStringLiteral(":MEAS:VOLT:DC?"), {},
             std::nullopt, std::nullopt, false, {}},
            {QStringLiteral("dataType"), tr("SCPI 数据类型"), PropType::Enum, QStringLiteral("float64"),
             Scpi::dataTypes(), std::nullopt, std::nullopt, false, {}},
            {QStringLiteral("fieldIndex"), tr("SCPI CSV 字段索引"), PropType::Int, 0, {}, 0, 63, false, {}},
            {QStringLiteral("blockElement"), tr("二进制块元素类型"), PropType::Enum, QStringLiteral("float32_le"),
             Scpi::blockElements(), std::nullopt, std::nullopt, false, {}},
            {QStringLiteral("blockMetric"), tr("二进制块统计指标"), PropType::Enum, QStringLiteral("peak_to_peak"),
             Scpi::blockMetrics(), std::nullopt, std::nullopt, false, {}},
            {QStringLiteral("periodMs"), tr("SCPI 采集周期(ms)"), PropType::Int, 0, {}, 0, 60000, false, {}},
        };
        for (const PropDef &field : fields) {
            const QJsonValue current = object.value(field.name);
            auto *editor = createEditor(
                field, current.isUndefined() ? field.defaultValue : current,
                [this, root = def.name, name = field.name,
                 defaults = def.defaultValue.toObject()](const QJsonValue &value) {
                    auto settings = m_item->properties().value(storageKey(root)).toObject();
                    if (settings.isEmpty())
                        settings = defaults;
                    settings.insert(name, value);
                    commitProperty(root, settings, name);
                });
            if (field.name == QLatin1String("command")) {
                if (auto *edit = qobject_cast<QLineEdit *>(editor))
                    edit->setPlaceholderText(QStringLiteral(":MEAS:VOLT:DC? / :WAV:DATA?"));
            }
            if (field.name == QLatin1String("periodMs")) {
                if (auto *spin = qobject_cast<QSpinBox *>(editor))
                    spin->setSpecialValueText(tr("默认周期"));
            }
            addRow(form, def.name + QLatin1Char('.') + field.name, field.label, editor, field.helpKey);
        }
        const auto addCurveScpiNumber = [&](const QString &fieldName, const QString &label, double fallback,
                                            bool disallowZero) {
            const double num = object.value(fieldName).toDouble(fallback);
            auto *edit = new FluentQt::LineEdit(m_content);
            edit->setText(QString::number(num, 'g', QLocale::FloatingPointShortest));
            auto *validator = new QDoubleValidator(edit);
            validator->setLocale(QLocale::c());
            edit->setValidator(validator);
            edit->setObjectName(def.name + QLatin1Char('.') + fieldName);
            connect(edit, &QLineEdit::textChanged, this,
                    [this, edit, root = def.name, fieldName, fallback, disallowZero,
                     defaults = def.defaultValue.toObject()](const QString &text) {
                        bool ok = false;
                        const double v = QLocale::c().toDouble(text.trimmed(), &ok);
                        const bool valid = ok && std::isfinite(v) && (!disallowZero || v != 0.0);
                        edit->setError(!valid);
                        if (!valid)
                            return;
                        auto settings = m_item->properties().value(storageKey(root)).toObject();
                        if (settings.isEmpty())
                            settings = defaults;
                        if (v == fallback)
                            settings.remove(fieldName);
                        else
                            settings.insert(fieldName, v);
                        commitProperty(root, settings, fieldName);
                    });
            addRow(form, def.name + QLatin1Char('.') + fieldName, label, edit);
        };
        addCurveScpiNumber(QStringLiteral("scale"), tr("SCPI 缩放系数"), 1.0, true);
        addCurveScpiNumber(QStringLiteral("offset"), tr("SCPI 偏移量"), 0.0, false);
        return;
    }
    QList<PropDef> fields{
        {QStringLiteral("writeTemplate"), tr("SCPI 写入命令"), PropType::String, QStringLiteral(":SOUR:VOLT {value}"), {},
         std::nullopt, std::nullopt, false, {}},
        {QStringLiteral("dataType"), tr("SCPI 数据类型"), PropType::Enum, QStringLiteral("float64"), Scpi::dataTypes(),
         std::nullopt, std::nullopt, false, {}},
        {QStringLiteral("value"), tr("写入值"), PropType::String, QStringLiteral("5.0"), {}, std::nullopt, std::nullopt,
         false, {}},
        {QStringLiteral("onValue"), tr("开启写入值"), PropType::String, QStringLiteral("ON"), {}, std::nullopt,
         std::nullopt, false, {}},
        {QStringLiteral("offValue"), tr("关闭写入值"), PropType::String, QStringLiteral("OFF"), {}, std::nullopt,
         std::nullopt, false, {}},
    };
    for (const PropDef &field : fields) {
        QJsonValue current = object.value(field.name);
        if (field.name == QLatin1String("writeTemplate") && (current.isUndefined() || current.toString().isEmpty())) {
            const auto cmdFallback = object.value(QStringLiteral("command"));
            if (!cmdFallback.isUndefined() && !cmdFallback.toString().isEmpty())
                current = cmdFallback;
        }
        auto *editor = createEditor(
            field, current.isUndefined() ? field.defaultValue : current,
            [this, root = def.name, name = field.name, defaults = def.defaultValue.toObject()](const QJsonValue &value) {
                auto settings = m_item->properties().value(storageKey(root)).toObject();
                if (settings.isEmpty())
                    settings = defaults;
                settings.insert(name, value);
                if (name == QLatin1String("writeTemplate")) {
                    settings.insert(QStringLiteral("command"), value);
                    if (!settings.contains(QStringLiteral("access")))
                        settings.insert(QStringLiteral("access"), QStringLiteral("W"));
                }
                commitProperty(root, settings, name);
            });
        if (field.name == QLatin1String("writeTemplate")) {
            if (auto *edit = qobject_cast<QLineEdit *>(editor))
                edit->setPlaceholderText(QStringLiteral(":SOUR:VOLT {value}"));
        }
        addRow(form, def.name + QLatin1Char('.') + field.name, field.label, editor, field.helpKey);
    }
}

void PropertyEditor::addPluginRows(QFormLayout *form, const PropDef &def)
{
    const QJsonObject object = itemValue(def).toObject();
    const QJsonObject defaults = def.defaultValue.toObject();
    const QString rootName = def.name;
    const bool isCurve = rootName == QLatin1String("curvePlugin");
    auto *addressEdit = new BindingKeyEdit(m_content);
    addressEdit->setObjectName(isCurve ? QStringLiteral("curvePluginAddress") : QStringLiteral("pluginCommandAddress"));
    const QString currentAddr =
        object.value(QStringLiteral("address")).toString(defaults.value(QStringLiteral("address")).toString());
    addressEdit->setCurrentText(currentAddr);
    addRow(form, rootName + QStringLiteral(".address"), tr("插件点位地址"), addressEdit);

    QList<PropDef> restFields{
        {QStringLiteral("dataType"), tr("插件数据类型"), PropType::Enum, QStringLiteral("float64"),
         SidecarPlugin::dataTypes(), std::nullopt, std::nullopt, false, {}},
    };
    if (isCurve) {
        restFields.append({QStringLiteral("periodMs"), tr("插件采集周期(ms)"), PropType::Int, 0, {}, 0, 60000, false, {}});
    } else {
        restFields.append({QStringLiteral("value"), tr("写入值"), PropType::String, QStringLiteral("1"), {},
                           std::nullopt, std::nullopt, false, {}});
        restFields.append({QStringLiteral("onValue"), tr("开启写入值"), PropType::String, QStringLiteral("true"), {},
                           std::nullopt, std::nullopt, false, {}});
        restFields.append({QStringLiteral("offValue"), tr("关闭写入值"), PropType::String, QStringLiteral("false"), {},
                           std::nullopt, std::nullopt, false, {}});
    }
    FluentQt::ComboBox *typeCombo = nullptr;
    for (const PropDef &field : restFields) {
        const auto current = object.value(field.name);
        auto *editor = createEditor(
            field, current.isUndefined() ? field.defaultValue : current,
            [this, root = rootName, name = field.name, defaults](const QJsonValue &value) {
                auto settings = m_item->properties().value(storageKey(root)).toObject();
                if (settings.isEmpty())
                    settings = defaults;
                settings.insert(name, value);
                commitProperty(root, settings, name);
            });
        if (field.name == QLatin1String("periodMs")) {
            if (auto *spin = qobject_cast<QSpinBox *>(editor))
                spin->setSpecialValueText(tr("默认周期"));
        }
        if (field.name == QLatin1String("dataType"))
            typeCombo = qobject_cast<FluentQt::ComboBox *>(editor);
        addRow(form, rootName + QLatin1Char('.') + field.name, field.label, editor, field.helpKey);
    }
    connect(addressEdit, &FluentQt::EditableComboBox::currentTextChanged, this,
            [this, rootName, defaults](const QString &text) {
                auto settings = m_item->properties().value(storageKey(rootName)).toObject();
                if (settings.isEmpty())
                    settings = defaults;
                settings.insert(QStringLiteral("address"), text.trimmed());
                commitProperty(rootName, settings, QStringLiteral("address"));
            });
    connect(addressEdit, &FluentQt::EditableComboBox::activated, this,
            [this, addressEdit, typeCombo, isCurve](int) {
                if (!m_item || !typeCombo)
                    return;
                const QString cardId =
                    isCurve ? m_item->propertyValue(storageKey(QStringLiteral("curveSourceCardId"))).toString()
                            : m_item->propertyValue(QStringLiteral("commandTargetId")).toString();
                const auto info = pluginInfoForCard(currentWidgets(m_project, m_scene), cardId);
                if (!info)
                    return;
                const QString addr = addressEdit->text().trimmed();
                for (const SidecarPointDecl &decl : info->points) {
                    if (decl.address == addr) {
                        selectValue(typeCombo, decl.dataType);
                        break;
                    }
                }
            });
}

void PropertyEditor::addAdsRows(QFormLayout *form, const PropDef &def)
{
    const QJsonObject object = itemValue(def).toObject();
    const bool isCurve = def.name == QLatin1String("curveAds");
    QList<PropDef> fields{
        {QStringLiteral("address"), tr("ADS 地址"), PropType::String,
         isCurve ? QStringLiteral("MAIN.fValue") : QStringLiteral("MAIN.fSetpoint"), {}, std::nullopt, std::nullopt,
         false, {}},
        {QStringLiteral("dataType"), tr("ADS 数据类型"), PropType::Enum, QStringLiteral("float32"), Ads::dataTypes(),
         std::nullopt, std::nullopt, false, {}},
        {QStringLiteral("stringLen"), tr("ADS 字符串长度"), PropType::Int, 80, {}, 1, 255, false, {}},
    };
    if (isCurve) {
        fields.append({QStringLiteral("periodMs"), tr("ADS 采集周期(ms)"), PropType::Int, 0, {}, 0, 60000, false, {}});
    } else {
        fields.append({QStringLiteral("value"), tr("写入值"), PropType::String, QStringLiteral("1"), {}, std::nullopt,
                       std::nullopt, false, {}});
        fields.append({QStringLiteral("onValue"), tr("开启写入值"), PropType::String, QStringLiteral("1"), {},
                       std::nullopt, std::nullopt, false, {}});
        fields.append({QStringLiteral("offValue"), tr("关闭写入值"), PropType::String, QStringLiteral("0"), {},
                       std::nullopt, std::nullopt, false, {}});
    }
    for (const PropDef &field : fields) {
        const auto current = object.value(field.name);
        auto *editor = createEditor(
            field, current.isUndefined() ? field.defaultValue : current,
            [this, root = def.name, name = field.name, defaults = def.defaultValue.toObject()](const QJsonValue &value) {
                auto settings = m_item->properties().value(storageKey(root)).toObject();
                if (settings.isEmpty())
                    settings = defaults;
                settings.insert(name, value);
                commitProperty(root, settings, name);
            });
        if (field.name == QLatin1String("periodMs")) {
            if (auto *spin = qobject_cast<QSpinBox *>(editor))
                spin->setSpecialValueText(tr("默认周期"));
        }
        if (field.name == QLatin1String("address")) {
            if (auto *edit = qobject_cast<QLineEdit *>(editor))
                edit->setPlaceholderText(tr("MAIN.fSpeed 或 %MW100 或 0x4020:0x0010"));
        }
        addRow(form, def.name + QLatin1Char('.') + field.name, field.label, editor, field.helpKey);
    }
    const auto addAdsNumber = [&](const QString &fieldName, const QString &label, double fallback, bool disallowZero) {
        const double num = object.value(fieldName).toDouble(fallback);
        auto *edit = new FluentQt::LineEdit(m_content);
        edit->setText(QString::number(num, 'g', QLocale::FloatingPointShortest));
        auto *validator = new QDoubleValidator(edit);
        validator->setLocale(QLocale::c());
        edit->setValidator(validator);
        edit->setObjectName(def.name + QLatin1Char('.') + fieldName);
        connect(edit, &QLineEdit::textChanged, this,
                [this, edit, root = def.name, fieldName, fallback, disallowZero,
                 defaults = def.defaultValue.toObject()](const QString &text) {
                    bool ok = false;
                    const double v = QLocale::c().toDouble(text.trimmed(), &ok);
                    const bool valid = ok && std::isfinite(v) && (!disallowZero || v != 0.0);
                    edit->setError(!valid);
                    if (!valid)
                        return;
                    auto settings = m_item->properties().value(storageKey(root)).toObject();
                    if (settings.isEmpty())
                        settings = defaults;
                    if (v == fallback)
                        settings.remove(fieldName);
                    else
                        settings.insert(fieldName, v);
                    commitProperty(root, settings, fieldName);
                });
        addRow(form, def.name + QLatin1Char('.') + fieldName, label, edit);
    };
    addAdsNumber(QStringLiteral("scale"), tr("ADS 缩放系数"), 1.0, true);
    addAdsNumber(QStringLiteral("offset"), tr("ADS 偏移量"), 0.0, false);
}

void PropertyEditor::updatePluginPointSuggestions(const QString &sourceCardId)
{
    auto *edit = dynamic_cast<BindingKeyEdit *>(m_bindingEditors.value(QStringLiteral("pluginPointAddress")));
    if (!edit)
        return;
    const auto info = pluginInfoForCard(currentWidgets(m_project, m_scene), sourceCardId);
    fillPluginPointChoices(edit, info, false, tr("选择或输入插件点位地址"));
}

// ---------------------------------------------------------------------------
// Binding
// ---------------------------------------------------------------------------

void PropertyEditor::buildBindingForm(QFormLayout *form)
{
    const QJsonObject binding = m_item->binding();
    const auto value = [&binding](const char *key, const QJsonValue &fallback) {
        const QJsonValue v = binding.value(QLatin1String(key));
        return v.isUndefined() || v.isNull() ? fallback : v;
    };
    // Each editor commits under its own key, so typing in one field is one undo step.
    const auto add = [&](const char *key, const QString &label, QWidget *editor, const QString &helpKey = QString()) {
        m_bindingEditors.insert(QLatin1String(key), editor);
        addRow(form, QStringLiteral("binding.") + QLatin1String(key), label, editor, helpKey);
        const QString field = QLatin1String(key);
        if (auto *box = qobject_cast<FluentQt::ComboBox *>(editor)) {
            connect(box, &FluentQt::ComboBox::currentIndexChanged, this, [this, field]() { commitBinding(field); });
        } else if (auto *box = qobject_cast<FluentQt::EditableComboBox *>(editor)) {
            connect(box, &FluentQt::EditableComboBox::currentTextChanged, this,
                    [this, field]() { commitBinding(field); });
        } else if (auto *edit = qobject_cast<QLineEdit *>(editor)) {
            connect(edit, &QLineEdit::textChanged, this, [this, field]() { commitBinding(field); });
        } else if (auto *number = qobject_cast<QSpinBox *>(editor)) {
            connect(number, qOverload<int>(&QSpinBox::valueChanged), this, [this, field]() { commitBinding(field); });
        } else if (auto *dbl = qobject_cast<QDoubleSpinBox *>(editor)) {
            connect(dbl, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                    [this, field]() { commitBinding(field); });
        }
    };
    const auto combo = [this](const QStringList &values, const QString &current) {
        auto *box = new FluentQt::ComboBox(m_content);
        addValueItems(box, values);
        if (!selectValue(box, current)) {
            box->setCurrentIndex(0);
        }
        return box;
    };
    const auto line = [this](const QString &text, const QString &placeholder) {
        auto *edit = new FluentQt::LineEdit(m_content);
        edit->setText(text);
        edit->setPlaceholderText(placeholder);
        return edit;
    };
    const auto spin = [this](int lo, int hi, int current) {
        auto *box = new FluentQt::SpinBox(m_content);
        box->setRange(lo, hi);
        box->setValue(current);
        box->setKeyboardTracking(false);
        return box;
    };

    if (isIndustrialCategory(m_item->meta().category)) {
        const auto caps = industrialCapabilities(m_item->typeName(),
                                                 m_item->propertyValue(QStringLiteral("feedbackMode")).toString());
        if (!caps.contractSummary.isEmpty()) {
            auto *contract = new FluentQt::CaptionLabel(caps.contractSummary, m_content);
            contract->setObjectName(QStringLiteral("industrialInputContractLabel"));
            contract->setWordWrap(true);
            addRow(form, QStringLiteral("binding.contract"), tr("输入契约"), contract,
                   QStringLiteral("industrial.contract"));
        }
    }
    const QString mode = value("parseMode", binding.isEmpty() ? ParseMode::None : ParseMode::KeyValue).toString();
    QStringList modes{ParseMode::None, ParseMode::KeyValue, ParseMode::DataPoint, ParseMode::JsonPath,
                      ParseMode::HexBytes, ParseMode::Modbus, ParseMode::S7, ParseMode::OpcUa,
                      ParseMode::Mc, ParseMode::Scpi, ParseMode::Plugin, ParseMode::Ads};
    const bool canAvailable = hasCanCard(currentWidgets(m_project, m_scene));
    for (const auto &canMode : {ParseMode::CanField, ParseMode::CanSignal})
        if (canAvailable || mode == canMode)
            modes.append(canMode);
    if (m_bindingOnly)
        modes.removeAll(ParseMode::DataPoint);
    modes.removeIf([this](const QString &candidate) { return !supportsBindingMode(m_item->typeName(), candidate); });
    auto *modePicker = new FluentQt::ComboBox(m_content);
    for (const auto &option : modes)
        modePicker->addItem(option == ParseMode::CanSignal ? tr("CAN 按位取值") : translated(option), {}, option);
    if (!selectValue(modePicker, mode))
        modePicker->setCurrentIndex(0);
    add("parseMode", tr("解析模式"), modePicker, QStringLiteral("data.binding"));
    const auto s7=binding.value(QStringLiteral("s7")).toObject();
    const auto opcua = binding.value(QStringLiteral("opcua")).toObject();
    const auto mc = binding.value(QStringLiteral("mc")).toObject();
    const auto scpi = binding.value(QStringLiteral("scpi")).toObject();
    const auto plugin = binding.value(QStringLiteral("plugin")).toObject();
    const auto ads = binding.value(QStringLiteral("ads")).toObject();
    auto *source = new ConnectionSourceEdit(m_content, m_bindingOnly ? ConnectionSourceEdit::Purpose::DataPoint
                                                                    : ConnectionSourceEdit::Purpose::Binding);
    source->setSources(m_project, m_scene, bindingRouteTransport(mode), value("sourceCardId", QString()).toString());
    add("sourceCardId", tr("来源连接"), source, QStringLiteral("data.routing"));
    add("sourceEndpoint", tr("来源子通道"), line(value("sourceEndpoint", QString()).toString(), {}));
    auto *mapPicker = new FluentQt::EditableComboBox(m_content);
    mapPicker->setObjectName(QStringLiteral("binding.mbMapSignal"));
    mapPicker->setPlaceholderText(tr("搜索点名、标识或地址"));
    mapPicker->setMaxVisibleItems(12);
    addRow(form, mapPicker->objectName(), tr("点表信号"), mapPicker);
    connect(mapPicker, &FluentQt::EditableComboBox::currentIndexChanged, this, &PropertyEditor::selectModbusMapPoint);
    connect(mapPicker, &FluentQt::EditableComboBox::activated, this, [this, mapPicker](int index) {
        // Reselecting the current point restores its fields after a manual edit.
        if (m_rows.value(mapPicker->objectName()).second == mapPicker)
            selectModbusMapPoint(index);
    });
    addReceiveEditorRow(form, QStringLiteral("binding.receiveFormat"), ReceiveTarget::Binding);
    auto *s7AddressEdit = line(s7.value(QStringLiteral("address")).toString(QStringLiteral("DB1.DBD4")),
                               QStringLiteral("DB1.DBD4"));
    auto *s7AddressRow = new QWidget(m_content);
    auto *s7AddressLayout = new QHBoxLayout(s7AddressRow);
    s7AddressLayout->setContentsMargins(0, 0, 0, 0);
    s7AddressLayout->setSpacing(4);
    auto *s7BuildBtn = new FluentQt::TransparentToolButton(FluentQt::icon(FluentQt::FluentIcon::Edit), s7AddressRow);
    s7BuildBtn->setObjectName(QStringLiteral("s7AddressBuilderButton"));
    keepSquareBeside(s7BuildBtn, s7AddressEdit);
    fluentToolTip(s7BuildBtn, tr("可视化构建 S7 地址"));
    s7AddressLayout->addWidget(s7AddressEdit, 1);
    s7AddressLayout->addWidget(s7BuildBtn);
    m_bindingEditors.insert(QStringLiteral("s7Address"), s7AddressEdit);
    addRow(form, QStringLiteral("binding.s7Address"), tr("S7 地址"), s7AddressRow, QStringLiteral("s7.addressing"));
    connect(s7AddressEdit, &QLineEdit::textChanged, this, [this]() { commitBinding(QStringLiteral("s7Address")); });

    auto *s7TypeCombo = combo(S7::dataTypes(), s7.value(QStringLiteral("dataType")).toString(QStringLiteral("REAL")));
    add("s7DataType", tr("S7 数据类型"), s7TypeCombo);
    connect(s7BuildBtn, &QToolButton::clicked, this, [this, s7AddressEdit, s7TypeCombo]() {
        openS7AddressBuilder(window(), s7AddressEdit->text(), selectedValue(s7TypeCombo), false,
                             [s7AddressEdit, s7TypeCombo](const QString &addr, const QString &type) {
                                 s7AddressEdit->setText(addr);
                                 selectValue(s7TypeCombo, type);
                             });
    });
    auto *s7Period = spin(0, 60000, s7.value(QStringLiteral("period")).toInt(0));
    s7Period->setSpecialValueText(tr("默认周期"));
    add("s7Period", tr("S7 采集周期(ms)"), s7Period);

    auto *opcuaNodeEdit =
        line(opcua.value(QStringLiteral("nodeId")).toString(QStringLiteral("ns=2;s=Demo.Value")),
             QStringLiteral("ns=2;s=Demo.Value"));
    auto *opcuaNodeRow = new QWidget(m_content);
    auto *opcuaNodeLayout = new QHBoxLayout(opcuaNodeRow);
    opcuaNodeLayout->setContentsMargins(0, 0, 0, 0);
    opcuaNodeLayout->setSpacing(4);
    auto *opcuaBrowseBtn = new FluentQt::TransparentToolButton(FluentQt::icon(FluentQt::FluentIcon::Search), opcuaNodeRow);
    opcuaBrowseBtn->setObjectName(QStringLiteral("opcuaNodeBrowserButton"));
    keepSquareBeside(opcuaBrowseBtn, opcuaNodeEdit);
    fluentToolTip(opcuaBrowseBtn, tr("在线浏览 OPC UA 节点"));
    opcuaNodeLayout->addWidget(opcuaNodeEdit, 1);
    opcuaNodeLayout->addWidget(opcuaBrowseBtn);
    m_bindingEditors.insert(QStringLiteral("opcuaNodeId"), opcuaNodeEdit);
    addRow(form, QStringLiteral("binding.opcuaNodeId"), tr("OPC UA 节点 ID"), opcuaNodeRow);
    connect(opcuaNodeEdit, &QLineEdit::textChanged, this, [this]() { commitBinding(QStringLiteral("opcuaNodeId")); });

    auto *opcuaTypeCombo =
        combo(OpcUa::dataTypes(), opcua.value(QStringLiteral("dataType")).toString(QStringLiteral("Auto")));
    add("opcuaDataType", tr("OPC UA 数据类型"), opcuaTypeCombo);
    auto *opcuaAccessCombo =
        combo(OpcUa::accessModes(), opcua.value(QStringLiteral("access")).toString(QStringLiteral("RW")));
    add("opcuaAccess", tr("OPC UA 权限"), opcuaAccessCombo);
    auto *opcuaSampling = spin(0, 60000, opcua.value(QStringLiteral("samplingMs")).toInt(0));
    opcuaSampling->setSpecialValueText(tr("默认周期"));
    add("opcuaSamplingMs", tr("OPC UA 采样周期(ms)"), opcuaSampling);
    connect(opcuaBrowseBtn, &QToolButton::clicked, this,
            [this, opcuaNodeEdit, opcuaTypeCombo, opcuaAccessCombo, source]() {
                if (!m_project)
                    return;
                const QString preferred = selectedValue(source);
                auto *dialog =
                    new OpcUaBrowserDialog(*m_project, OpcUaBrowserDialog::Mode::PickSingleNode, window(), preferred);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                QPointer<PropertyEditor> self(this);
                QPointer<OpcUaBrowserDialog> guard(dialog);
                QPointer<QLineEdit> nodeGuard(opcuaNodeEdit);
                QPointer<FluentQt::ComboBox> typeGuard(opcuaTypeCombo);
                QPointer<FluentQt::ComboBox> accessGuard(opcuaAccessCombo);
                QPointer<ConnectionSourceEdit> srcGuard(source);
                if (dialog->exec() != QDialog::Accepted || !self || !guard || !nodeGuard || !typeGuard || !accessGuard)
                    return;
                const auto picked = guard->pickedNode();
                if (!picked)
                    return;
                if (srcGuard && !picked->sourceCardId.isEmpty())
                    selectValue(srcGuard, picked->sourceCardId);
                nodeGuard->setText(picked->point.nodeId.canonical);
                selectValue(typeGuard, picked->point.dataType);
                selectValue(accessGuard, picked->point.access);
            });

    // Mitsubishi MC 3E binding fields
    add("mcAddress", tr("MC 软元件地址"),
        line(mc.value(QStringLiteral("address")).toString(QStringLiteral("D100")),
             QStringLiteral("D100 / D100.5 / M0 / X0")));
    add("mcDataType", tr("MC 数据类型"),
        combo(Mc::dataTypes(), mc.value(QStringLiteral("dataType")).toString(QStringLiteral("uint16"))));
    add("mcWordOrder", tr("MC 字序"),
        combo(Mc::wordOrders(), mc.value(QStringLiteral("wordOrder")).toString(Mc::WordOrderLowFirst)));
    add("mcStringLen", tr("MC 字符串长度"), spin(1, 128, mc.value(QStringLiteral("stringLen")).toInt(16)));
    auto *mcPeriod = spin(0, 60000, mc.value(QStringLiteral("periodMs")).toInt(0));
    mcPeriod->setSpecialValueText(tr("默认周期"));
    add("mcPeriodMs", tr("MC 采集周期(ms)"), mcPeriod);
    add("mcAccess", tr("MC 读写权限"),
        combo(Mc::accessModes(), mc.value(QStringLiteral("access")).toString(QStringLiteral("RW"))));

    // SCPI instrument binding fields
    add("scpiCommand", tr("SCPI 查询命令"),
        line(scpi.value(QStringLiteral("command")).toString(QStringLiteral(":MEAS:VOLT:DC?")),
             QStringLiteral(":MEAS:VOLT:DC? / :WAV:DATA?")));
    add("scpiDataType", tr("SCPI 数据类型"),
        combo(Scpi::dataTypes(), scpi.value(QStringLiteral("dataType")).toString(QStringLiteral("float64"))));
    add("scpiFieldIndex", tr("SCPI CSV 字段索引"), spin(0, 63, scpi.value(QStringLiteral("fieldIndex")).toInt(0)));
    add("scpiBlockElement", tr("二进制块元素类型"),
        combo(Scpi::blockElements(),
              scpi.value(QStringLiteral("blockElement")).toString(QStringLiteral("float32_le"))));
    add("scpiBlockMetric", tr("二进制块统计指标"),
        combo(Scpi::blockMetrics(),
              scpi.value(QStringLiteral("blockMetric")).toString(QStringLiteral("peak_to_peak"))));
    const auto addScpiNumber = [&](const char *fieldKey, const char *jsonKey, const QString &label, double fallback) {
        const double num = scpi.value(QLatin1String(jsonKey)).toDouble(fallback);
        auto *edit = line(QString::number(num, 'g', QLocale::FloatingPointShortest), {});
        auto *validator = new QDoubleValidator(edit);
        validator->setLocale(QLocale::c());
        edit->setValidator(validator);
        edit->setObjectName(QStringLiteral("binding.") + QLatin1String(fieldKey));
        add(fieldKey, label, edit);
    };
    addScpiNumber("scpiScale", "scale", tr("SCPI 缩放系数"), 1.0);
    addScpiNumber("scpiOffset", "offset", tr("SCPI 偏移量"), 0.0);
    add("scpiWriteTemplate", tr("SCPI 写入模板"),
        line(scpi.value(QStringLiteral("writeTemplate")).toString(), QStringLiteral(":SOUR:VOLT {value}")));
    auto *scpiPeriod = spin(0, 60000, scpi.value(QStringLiteral("periodMs")).toInt(0));
    scpiPeriod->setSpecialValueText(tr("默认周期"));
    add("scpiPeriodMs", tr("SCPI 采集周期(ms)"), scpiPeriod);
    add("scpiAccess", tr("SCPI 读写权限"),
        combo(Scpi::accessModes(), scpi.value(QStringLiteral("access")).toString(QStringLiteral("R"))));

    // Sidecar protocol plugin binding fields
    auto *pluginAddrEdit = new BindingKeyEdit(m_content);
    pluginAddrEdit->setObjectName(QStringLiteral("bindingPluginPointAddress"));
    pluginAddrEdit->setCurrentText(plugin.value(QStringLiteral("address")).toString());
    add("pluginPointAddress", tr("插件点位地址"), pluginAddrEdit);
    auto *pluginTypeCombo =
        combo(SidecarPlugin::dataTypes(), plugin.value(QStringLiteral("dataType")).toString(QStringLiteral("float64")));
    add("pluginDataType", tr("插件数据类型"), pluginTypeCombo);
    auto *pluginPeriod = spin(0, 60000, plugin.value(QStringLiteral("periodMs")).toInt(0));
    pluginPeriod->setSpecialValueText(tr("默认周期"));
    add("pluginPeriodMs", tr("插件采集周期(ms)"), pluginPeriod);
    auto *pluginAccessCombo =
        combo(SidecarPlugin::accessModes(), plugin.value(QStringLiteral("access")).toString(QStringLiteral("RW")));
    add("pluginAccess", tr("插件读写权限"), pluginAccessCombo);
    connect(pluginAddrEdit, &FluentQt::EditableComboBox::activated, this,
            [this, pluginAddrEdit, pluginTypeCombo, pluginAccessCombo, source](int) {
                const auto info = pluginInfoForCard(currentWidgets(m_project, m_scene), selectedValue(source));
                if (!info)
                    return;
                const QString addr = pluginAddrEdit->text().trimmed();
                for (const SidecarPointDecl &decl : info->points) {
                    if (decl.address == addr) {
                        selectValue(pluginTypeCombo, decl.dataType);
                        selectValue(pluginAccessCombo, decl.access);
                        break;
                    }
                }
            });

    // Beckhoff ADS binding fields
    add("adsAddress", tr("ADS 地址"),
        line(ads.value(QStringLiteral("address")).toString(QStringLiteral("MAIN.fValue")),
             tr("MAIN.fSpeed 或 %MW100 或 0x4020:0x0010")));
    add("adsDataType", tr("ADS 数据类型"),
        combo(Ads::dataTypes(), ads.value(QStringLiteral("dataType")).toString(QStringLiteral("float32"))));
    add("adsStringLen", tr("ADS 字符串长度"), spin(1, 255, ads.value(QStringLiteral("stringLen")).toInt(80)));
    const auto addAdsNumber = [&](const char *fieldKey, const char *jsonKey, const QString &label, double fallback) {
        const double num = ads.value(QLatin1String(jsonKey)).toDouble(fallback);
        auto *edit = line(QString::number(num, 'g', QLocale::FloatingPointShortest), {});
        auto *validator = new QDoubleValidator(edit);
        validator->setLocale(QLocale::c());
        edit->setValidator(validator);
        edit->setObjectName(QStringLiteral("binding.") + QLatin1String(fieldKey));
        add(fieldKey, label, edit);
    };
    addAdsNumber("adsScale", "scale", tr("ADS 缩放系数"), 1.0);
    addAdsNumber("adsOffset", "offset", tr("ADS 偏移量"), 0.0);
    auto *adsPeriod = spin(0, 60000, ads.value(QStringLiteral("periodMs")).toInt(0));
    adsPeriod->setSpecialValueText(tr("默认周期"));
    add("adsPeriodMs", tr("ADS 采集周期(ms)"), adsPeriod);
    add("adsAccess", tr("ADS 读写权限"),
        combo(Ads::accessModes(), ads.value(QStringLiteral("access")).toString(QStringLiteral("RW"))));
    const QString example = industrialCapabilities(m_item->typeName()).inputExample;
    if (!example.isEmpty()) {
        auto *hint = new FluentQt::CaptionLabel(tr("接收值示例 %1").arg(example), m_content);
        hint->setWordWrap(true);
        addRow(form, QStringLiteral("binding.example"), {}, hint);
    }

    auto *key = new BindingKeyEdit(m_content);
    key->setCurrentText(value("key", QString()).toString());
    add("key", tr("绑定字段"), key);
    addCanBindingRow(form, false);
    auto *path = new BindingKeyEdit(m_content);
    path->setCurrentText(value("jsonPath", QString()).toString());
    add("jsonPath", tr("JSON路径"), path);
    if (!m_bindingOnly && m_project) {
        auto *save = new FluentQt::TransparentPushButton(tr("存为工程数据点"), m_content);
        addRow(form, QStringLiteral("binding.savePoint"), {}, save);
        connect(save, &QPushButton::clicked, this, [this] {
            const auto binding = m_item->binding();
            const auto entry = BindingEntry::fromWidget(m_item->toJson());
            const auto fallback = entry && entry->s7       ? entry->s7->address.canonical
                                  : entry && entry->opcua  ? entry->opcua->nodeId.canonical
                                  : entry && entry->mc     ? entry->mc->address.canonical
                                  : entry && entry->scpi   ? entry->scpi->command
                                  : entry && entry->plugin ? entry->plugin->address
                                  : entry && entry->ads    ? entry->ads->address.canonical
                                                           : m_item->widgetId();
            const auto name = binding.value(QStringLiteral("key")).toString(
                binding.value(QStringLiteral("jsonPath")).toString(fallback));
            addDataPoint(binding, name, m_item);
        });
    }
    add("byteOffset", tr("字节偏移"), spin(0, 9999, value("byteOffset", 0).toInt()));
    add("dataType", tr("数据类型"),
        combo(rawBindingDataTypes(), value("dataType", QStringLiteral("uint16")).toString()));
    add("byteOrder", tr("字节序"),
        combo({QStringLiteral("大端(BE)"), QStringLiteral("小端(LE)")},    // i18n: value
              value("byteOrder", QStringLiteral("大端(BE)")).toString())); // i18n: value
    add("frameHeader", tr("帧头(HEX)"), line(value("frameHeader", QString()).toString(), tr("如 AA 55")));
    add("frameTail", tr("帧尾(HEX)"), line(value("frameTail", QString()).toString(), tr("如 0D 0A")));
    add("mbArea", tr("读取区"),
        combo(ModbusArea::options(), value("mbArea", ModbusArea::HoldingRegisters).toString()));
    add("mbRegIndex", tr("读取地址"), spin(0, 65535, value("mbRegIndex", 0).toInt()), QStringLiteral("modbus.addressing"));
    auto *mbBit = spin(-1, 15, value("mbBit", CommandEncoder::WholeRegister).toInt());
    mbBit->setSpecialValueText(tr("整个寄存器"));
    add("mbBit", tr("位号"), mbBit);
    add("mbDataType", tr("数据类型"),
        combo(CommandEncoder::dataTypes(),
              value("mbDataType", QStringLiteral("uint16")).toString()));
    auto *mbSpan = new FluentQt::CaptionLabel(m_content);
    mbSpan->setObjectName(QStringLiteral("modbusRegisterSpanHint"));
    mbSpan->setWordWrap(true);
    addRow(form, QStringLiteral("binding.mbSpan"), {}, mbSpan);
    add("mbRegOrder", tr("寄存器序"),
        combo(CommandEncoder::registerOrders(),
              value("mbRegOrder", CommandEncoder::registerOrders().first()).toString()));
    const auto addNumber = [&](const char *key, const QString &label, double fallback) {
        auto *edit = line(QString::number(value(key, fallback).toDouble(), 'g', QLocale::FloatingPointShortest), {});
        auto *validator = new QDoubleValidator(edit);
        validator->setLocale(QLocale::c());
        edit->setValidator(validator);
        edit->setObjectName(QStringLiteral("binding.") + QLatin1String(key));
        add(key, label, edit);
    };
    addNumber("mbScale", tr("缩放系数"), 1.0);
    addNumber("mbOffset", tr("偏移量"), 0.0);
    auto *function = makeModbusFcCombo(m_content, value("mbFcFilter", -1).toInt());
    function->setObjectName(QStringLiteral("bindingMbFcFilter"));
    add("mbFcFilter", tr("功能码过滤"), function);
    auto *station = spin(-1, 247, value("mbSlaveFilter", -1).toInt());
    station->setSpecialValueText(tr("连接默认从站"));
    add("mbSlaveFilter", tr("从站过滤"), station);
    auto *period = spin(0, binding.contains("mbMapKey") ? std::numeric_limits<int>::max() : 60000, value("mbPeriod", 0).toInt());
    period->setSpecialValueText(tr("默认周期"));
    add("mbPeriod", tr("采集周期(ms)"), period);
    auto *enable = controlParameterPicker(m_content, m_project, binding.value(ModbusPoll::EnableParameter).toString(),
                                          QJsonValue::Bool, tr("始终自动读取"));
    enable->setObjectName(QStringLiteral("binding.") + ModbusPoll::EnableParameter);
    add("mbPollEnableParameter", tr("自动读取开关参数"), enable, QStringLiteral("modbus.poll-parameters"));
    auto *periodParameter = controlParameterPicker(m_content, m_project, binding.value(ModbusPoll::PeriodParameter).toString(),
                                                   QJsonValue::Double, tr("沿用采集周期"));
    periodParameter->setObjectName(QStringLiteral("binding.") + ModbusPoll::PeriodParameter);
    fluentToolTip(periodParameter, tr("填写 0–60000 毫秒的整数。0 沿用采集周期，无效值会暂停自动读取。"));
    add("mbPollPeriodParameter", tr("采集周期参数"), periodParameter, QStringLiteral("modbus.poll-parameters"));
    add("problem", QString(), newProblemLabel(m_content));
    add("expression", tr("转换表达式"), line(value("expression", QString()).toString(), tr("如 value * 0.1")),
         QStringLiteral("data.expression"));
    if (!commandActivationProperty(m_item->typeName()).isEmpty() || m_item->typeName() == QLatin1String("ToggleSwitch")) {
        auto *local = new FluentQt::CaptionLabel(tr("本地从站表可读写，启用转换或对外下发时仅回读。"), m_content);
        local->setWordWrap(true);
        addRow(form, QStringLiteral("binding.localWrite"), {}, local);
    }
}

void PropertyEditor::updateModbusMapPicker(const QJsonArray &widgets, const DataRoute &route, bool active)
{
    const auto key = QStringLiteral("binding.mbMapSignal");
    auto *picker = static_cast<FluentQt::EditableComboBox *>(m_rows.value(key).second);
    QString path;
    if (active && m_project) {
        const auto resolved = resolveProjectRoute(widgets, m_project->parserType(), RouteTransport::Modbus, route,
                                                 RoutePurpose::Binding, nullptr, ModbusParserChoice::OnConnect);
        if (resolved && !resolved->connectionId.isEmpty()) {
            const auto props = widgetById(widgets, resolved->connectionId).value("properties").toObject();
            const auto file = modbusMapFileForEndpoint(props, resolved->endpoint);
            if (!file.isEmpty())
                path = QDir(m_project->assetBaseDir()).absoluteFilePath(file);
        }
    }
    bool mapReloaded = false;
    if (!path.isEmpty()) {
        const QFileInfo info(path);
        const QDateTime modified = info.lastModified();
        const qint64 size = info.exists() ? info.size() : -1;
        if (path != m_signalMapPath || modified != m_signalMapModified || size != m_signalMapSize) {
            m_signalMapPath = path;
            m_signalMapModified = modified;
            m_signalMapSize = size;
            m_signalMap = ModbusMap::load(path);
            mapReloaded = true;
        }
    }
    const ModbusMap *activeMap = (!path.isEmpty() && m_signalMap) ? &(*m_signalMap) : nullptr;
    if ((activeMap && (mapReloaded || picker->count() == 0)) || (!activeMap && picker->count() > 0)) {
        const QSignalBlocker block(picker);
        picker->clear();
        QStringList labels;
        if (activeMap) {
            labels.reserve(activeMap->points.size());
            for (const auto &point : activeMap->points) {
                const auto address = ModbusMapAddress{point.area, point.address, point.bit}.preview();
                const auto label = QStringLiteral("%1 · %2 · %3").arg(point.name, point.key, address);
                picker->addItem(label, {}, point.key);
                labels.append(label);
            }
        }
        complete(picker, labels);
    }
    {
        const QSignalBlocker block(picker);
        const int match = activeMap ? picker->findData(m_item->binding().value(QStringLiteral("mbMapKey")).toString()) : -1;
        picker->setCurrentIndex(match);
        if (match < 0)
            picker->setCurrentText(QString());
    }
    setRowVisible(key, activeMap && !activeMap->points.isEmpty());
}

void PropertyEditor::selectModbusMapPoint(int index)
{
    if (m_loading || !m_item || !m_signalMap || index < 0 || index >= m_signalMap->points.size())
        return;
    const InteractionScope scope(this);
    const auto &point = m_signalMap->points.at(index);
    auto binding = m_item->binding();
    point.applyToBinding(binding, m_signalMap->device);
    binding.remove("mbFcFilter");
    m_item->setBinding(binding);
    const auto props = m_item->properties();
    const auto &meta = m_item->meta();
    if (!m_bindingOnly && !point.unit.isEmpty() && meta.prop("unit") && props.value("unit").toString().isEmpty())
        m_item->setPropertyValue("unit", point.unit);
    const auto precision = props.value("decimals");
    if (const auto *def = meta.prop("decimals"); !m_bindingOnly && def && point.decimals >= 0 &&
        (precision.isUndefined() || precision.toString() == QStringLiteral("自动"))) { // i18n: value
        m_item->setPropertyValue("decimals", def->type == PropType::Int ? QJsonValue(point.decimals)
                                                                       : QJsonValue(QString::number(point.decimals)));
    }
    if (!m_bindingOnly && !point.enumTable.isEmpty() && meta.prop("enumTable") && props.value("enumTable").toString().isEmpty()) {
        QJsonObject source;
        for (auto it = m_signalMap->enums.cbegin(); it != m_signalMap->enums.cend(); ++it)
            source.insert(it.key(), it.value());
        const auto name = importEnumTable(point.enumTable, source, m_project->enumTables);
        m_item->setPropertyValue("enumTable", name);
        if (m_scene)
            m_scene->setEnumTables(m_project->enumTables);
    }
    emit modified({});
    refreshForm();
}

void PropertyEditor::commitBinding(const QString &field)
{
    if (m_loading || !m_item) {
        return;
    }
    if (field == QLatin1String("sourceCardId")) {
        auto *endpoint = static_cast<QLineEdit *>(m_bindingEditors.value(QStringLiteral("sourceEndpoint")));
        const QSignalBlocker blocker(endpoint);
        endpoint->clear();
    }
    const auto textOf = [this](const char *key) {
        QWidget *editor = m_bindingEditors.value(QLatin1String(key));
        if (auto *combo = qobject_cast<FluentQt::ComboBox *>(editor)) {
            return selectedValue(combo);
        }
        if (auto *edit = qobject_cast<QLineEdit *>(editor)) {
            return edit->text().trimmed();
        }
        return QString();
    };
    const auto intOf = [this](const char *key) {
        QWidget *editor = m_bindingEditors.value(QLatin1String(key));
        if (auto *spin = qobject_cast<QSpinBox *>(editor)) {
            return spin->value();
        }
        if (auto *box = qobject_cast<FluentQt::ComboBox *>(editor)) {
            return box->currentData().toInt();
        }
        return 0;
    };
    const auto doubleOf = [this](const char *key, double fallback) {
        if (auto *dbl = qobject_cast<QDoubleSpinBox *>(m_bindingEditors.value(QLatin1String(key))))
            return dbl->value();
        return fallback;
    };
    // Visual CAN settings live in the binding, alongside the fields in this form.
    auto binding = m_item->binding();
    if (field == u"mbScale" || field == u"mbOffset") {
        auto *edit = qobject_cast<FluentQt::LineEdit *>(m_bindingEditors.value(field));
        bool ok = false;
        const double number = edit->text().toDouble(&ok);
        const bool valid = ok && std::isfinite(number) && (field != u"mbScale" || number != 0);
        edit->setError(!valid);
        if (!valid)
            return;
        const double fallback = field == u"mbScale" ? 1.0 : 0.0;
        binding.insert(field, number == fallback ? QJsonValue(QJsonValue::Undefined) : QJsonValue(number));
    }
    binding.insert(QStringLiteral("parseMode"), textOf("parseMode"));
    for (const char *key : {"key", "jsonPath", "dataType", "byteOrder", "frameHeader", "frameTail",
                            "mbDataType", "mbRegOrder", "mbArea", "sourceCardId"})
        binding.insert(QLatin1String(key), textOf(key));
    for (const char *key : {"byteOffset", "mbRegIndex", "mbBit", "mbFcFilter", "mbSlaveFilter", "mbPeriod"})
        binding.insert(QLatin1String(key), intOf(key));
    for (const char *key : {"mbPollEnableParameter", "mbPollPeriodParameter"}) {
        const auto parameter = textOf(key);
        binding.insert(QLatin1String(key), parameter.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(parameter));
    }
    const QString endpoint = textOf("sourceEndpoint");
    binding.insert(QStringLiteral("sourceEndpoint"), endpoint.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(endpoint));
    binding.insert(QStringLiteral("s7"), QJsonObject{{QStringLiteral("address"), textOf("s7Address")},
                                                    {QStringLiteral("dataType"), textOf("s7DataType")},
                                                    {QStringLiteral("period"), intOf("s7Period")}});
    QJsonObject opcuaObj{{QStringLiteral("nodeId"), textOf("opcuaNodeId")},
                         {QStringLiteral("dataType"), textOf("opcuaDataType")},
                         {QStringLiteral("samplingMs"), intOf("opcuaSamplingMs")}};
    const QString opcuaAccess = textOf("opcuaAccess");
    if (opcuaAccess == QLatin1String("R"))
        opcuaObj.insert(QStringLiteral("access"), QStringLiteral("R"));
    binding.insert(QStringLiteral("opcua"), opcuaObj);

    const QString mcType = textOf("mcDataType");
    QJsonObject mcObj{{QStringLiteral("address"), textOf("mcAddress")},
                      {QStringLiteral("dataType"), mcType},
                      {QStringLiteral("wordOrder"), textOf("mcWordOrder")},
                      {QStringLiteral("periodMs"), intOf("mcPeriodMs")},
                      {QStringLiteral("access"), textOf("mcAccess")}};
    if (mcType == QLatin1String("string"))
        mcObj.insert(QStringLiteral("stringLen"), intOf("mcStringLen"));
    binding.insert(QStringLiteral("mc"), mcObj);

    const QString scpiType = textOf("scpiDataType");
    QJsonObject scpiObj{{QStringLiteral("command"), textOf("scpiCommand")},
                        {QStringLiteral("dataType"), scpiType},
                        {QStringLiteral("periodMs"), intOf("scpiPeriodMs")},
                        {QStringLiteral("access"), textOf("scpiAccess")}};
    const QString scpiWrite = textOf("scpiWriteTemplate");
    if (!scpiWrite.isEmpty())
        scpiObj.insert(QStringLiteral("writeTemplate"), scpiWrite);
    if (scpiType == QLatin1String("csv_index"))
        scpiObj.insert(QStringLiteral("fieldIndex"), intOf("scpiFieldIndex"));
    if (scpiType == QLatin1String("ieee488_block")) {
        scpiObj.insert(QStringLiteral("blockElement"), textOf("scpiBlockElement"));
        scpiObj.insert(QStringLiteral("blockMetric"), textOf("scpiBlockMetric"));
    }
    if (auto *scaleEdit = qobject_cast<FluentQt::LineEdit *>(m_bindingEditors.value(QStringLiteral("scpiScale")))) {
        bool ok = false;
        const double num = QLocale::c().toDouble(scaleEdit->text().trimmed(), &ok);
        const bool valid = ok && std::isfinite(num) && num != 0.0;
        if (field == u"scpiScale") {
            scaleEdit->setError(!valid);
            if (!valid)
                return;
        }
        if (valid && num != 1.0)
            scpiObj.insert(QStringLiteral("scale"), num);
    }
    if (auto *offsetEdit = qobject_cast<FluentQt::LineEdit *>(m_bindingEditors.value(QStringLiteral("scpiOffset")))) {
        bool ok = false;
        const double num = QLocale::c().toDouble(offsetEdit->text().trimmed(), &ok);
        const bool valid = ok && std::isfinite(num);
        if (field == u"scpiOffset") {
            offsetEdit->setError(!valid);
            if (!valid)
                return;
        }
        if (valid && num != 0.0)
            scpiObj.insert(QStringLiteral("offset"), num);
    }
    binding.insert(QStringLiteral("scpi"), scpiObj);

    QJsonObject pluginObj{{QStringLiteral("address"), textOf("pluginPointAddress")},
                          {QStringLiteral("dataType"), textOf("pluginDataType")},
                          {QStringLiteral("periodMs"), intOf("pluginPeriodMs")},
                          {QStringLiteral("access"), textOf("pluginAccess")}};
    const QString existingPluginId =
        binding.value(QStringLiteral("plugin")).toObject().value(QStringLiteral("pluginId")).toString().trimmed();
    if (!existingPluginId.isEmpty())
        pluginObj.insert(QStringLiteral("pluginId"), existingPluginId);
    binding.insert(QStringLiteral("plugin"), pluginObj);

    const QString adsType = textOf("adsDataType");
    QJsonObject adsObj{{QStringLiteral("address"), textOf("adsAddress")},
                       {QStringLiteral("dataType"), adsType},
                       {QStringLiteral("periodMs"), intOf("adsPeriodMs")},
                       {QStringLiteral("access"), textOf("adsAccess")}};
    if (adsType == QLatin1String("string"))
        adsObj.insert(QStringLiteral("stringLen"), intOf("adsStringLen"));
    if (auto *scaleEdit = qobject_cast<FluentQt::LineEdit *>(m_bindingEditors.value(QStringLiteral("adsScale")))) {
        bool ok = false;
        const double num = QLocale::c().toDouble(scaleEdit->text().trimmed(), &ok);
        const bool valid = ok && std::isfinite(num) && num != 0.0;
        if (field == u"adsScale") {
            scaleEdit->setError(!valid);
            if (!valid)
                return;
        }
        if (valid && num != 1.0)
            adsObj.insert(QStringLiteral("scale"), num);
    }
    if (auto *offsetEdit = qobject_cast<FluentQt::LineEdit *>(m_bindingEditors.value(QStringLiteral("adsOffset")))) {
        bool ok = false;
        const double num = QLocale::c().toDouble(offsetEdit->text().trimmed(), &ok);
        const bool valid = ok && std::isfinite(num);
        if (field == u"adsOffset") {
            offsetEdit->setError(!valid);
            if (!valid)
                return;
        }
        if (valid && num != 0.0)
            adsObj.insert(QStringLiteral("offset"), num);
    }
    binding.insert(QStringLiteral("ads"), adsObj);
    const QString expression = textOf("expression");
    binding.insert(QStringLiteral("expression"), expression.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(expression));
    m_item->setBinding(binding);
    updateVisibility();
    emit modified(QStringLiteral("binding:%1:%2").arg(m_item->widgetId(), field));
}

// ---------------------------------------------------------------------------
// Visibility
// ---------------------------------------------------------------------------

void PropertyEditor::updateVisibility()
{
    if (!m_item) {
        if (m_project) {
            updateReceiveTemplateRow(QStringLiteral("project.receiveTemplate"), ReceiveTarget::Defaults);
            setRowVisible(QStringLiteral("parser"), m_project->serial.value(FrameTemplates::ReceiveId).toString().isEmpty());
            setFrameRowsVisible(QString(), m_project->parserType());
        }
        return;
    }
    const WidgetMeta &meta = m_item->meta();
    const auto isPropVisible = [&](auto &&self, const QString &propName, int depth) -> bool {
        if (depth > 16) {
            return true;
        }
        const PropDef *def = meta.prop(propName);
        if (!def || def->visibilityProperty.isEmpty()) {
            return true;
        }
        if (!self(self, def->visibilityProperty, depth + 1)) {
            return false;
        }
        const bool matches = def->visibilityValues.contains(m_item->propertyValue(def->visibilityProperty));
        return matches != def->invertVisibility;
    };
    for (const PropDef &def : meta.properties) {
        if (!def.visibilityProperty.isEmpty()) {
            setRowVisible(def.name, isPropVisible(isPropVisible, def.name, 0));
        }
    }
    if (meta.typeName == QLatin1String("LineEdit")) {
        const bool local = m_item->propertyValue(QStringLiteral("parameterName")).toString().isEmpty();
        setRowVisible(QStringLiteral("text"), local);
        setRowVisible(QStringLiteral("inputOnly"), local);
        const LineInputRules rules(m_item->properties());
        if (auto *problem = static_cast<ProblemLabel *>(m_rows.value(QStringLiteral("lineInputProblem")).second)) {
            problem->setProblem(rules.problem());
            setRowVisible(QStringLiteral("lineInputProblem"), !rules.problem().isEmpty());
        }
    }
    if (meta.typeName == QLatin1String("DataTable")) {
        const bool recording = m_item->propertyValue(QStringLiteral("recordMode")).toString() ==
                               QStringLiteral("逐行记录"); // i18n: value
        const bool points = recording && m_item->propertyValue(QStringLiteral("recordSource")).toString() == QLatin1String("points");
        setRowVisible(QStringLiteral("recordSource"), recording);
        setRowVisible(QStringLiteral("recordIntervalMs"), points);
        setRowVisible(QStringLiteral("recordTriggerPoint"),
                      points && m_item->propertyValue(QStringLiteral("recordIntervalMs")).toInt() == 0);
        setRowVisible(QStringLiteral("sourceCardId"), !points);
        updateRouteEndpoint(QStringLiteral("sourceCardId"), QStringLiteral("sourceEndpoint"), !points);
    }
    if (isIndustrialCategory(meta.category)) {
        const auto caps = industrialCapabilities(meta.typeName, m_item->propertyValue(QStringLiteral("feedbackMode")).toString());
        for (const char *field : {"minimum", "maximum"})
            setRowVisible(QLatin1String(field), caps.scale);
        for (const char *field : {"unit", "decimals"})
            setRowVisible(QLatin1String(field), caps.numericReadout);
        setRowVisible(QStringLiteral("stateMap"), caps.supportsStateMap);
        setRowVisible(QStringLiteral("valueFormat"), caps.supportsStateMap);
        if (meta.typeName == QLatin1String("DcPowerSupply")) {
            const bool byPoints = usesIndustrialPointInputs(meta.typeName, m_item->properties());
            for (const char *field : {"voltagePoint", "currentPoint", "modePoint", "ccModeRule"})
                setRowVisible(QLatin1String(field), byPoints);
        } else if (meta.typeName == QLatin1String("BmsCellMatrix")) {
            const bool byPoints = usesIndustrialPointInputs(meta.typeName, m_item->properties());
            setRowVisible(QStringLiteral("cellPoints"), byPoints);
        }
        if (auto *contract = qobject_cast<QLabel *>(m_rows.value(QStringLiteral("binding.contract")).second))
            contract->setText(caps.contractSummary);
        const bool showLimits = m_item->propertyValue(QStringLiteral("showLimits")).toBool();
        for (const char *field : {"lowLimit", "highLimit"})
            setRowVisible(QLatin1String(field), showLimits);
        if (auto *label = static_cast<ProblemLabel *>(m_rows.value(QStringLiteral("limitsProblem")).second)) {
            const bool problem = showLimits && !industrialLimitsValid(
                m_item->propertyValue(QStringLiteral("lowLimit")).toDouble(),
                m_item->propertyValue(QStringLiteral("highLimit")).toDouble());
            label->setProblem(problem ? tr("低限必须小于高限") : QString());
            setRowVisible(QStringLiteral("limitsProblem"), problem);
        }
    }
    if (meta.prop(QStringLiteral("textLayout"))) {
        const bool title = m_item->propertyValue(QStringLiteral("showTitle")).toBool();
        const bool value = m_item->propertyValue(QStringLiteral("showValue")).toBool();
        const bool offset =
            m_item->propertyValue(QStringLiteral("textLayout")).toString() == QStringLiteral("中心偏移"); // i18n: value
        setRowVisible(QStringLiteral("title"), title);
        setRowVisible(QStringLiteral("textLayout"), title || value);
        const bool locked = m_item->propertyValue(QStringLiteral("textPositionLocked")).toBool();
        for (const char *key : {"textLayout", "titleOffsetX", "titleOffsetY", "valueOffsetX", "valueOffsetY"}) {
            if (auto *editor = m_rows.value(QLatin1String(key)).second)
                editor->setEnabled(!locked);
        }
        for (const char *field : {"titleOffsetX", "titleOffsetY"}) {
            setRowVisible(QLatin1String(field), offset && title);
        }
        for (const char *field : {"valueOffsetX", "valueOffsetY"}) {
            setRowVisible(QLatin1String(field), offset && value);
        }
    }
    const QString format = m_item->propertyValue(QStringLiteral("displayFormat")).toString();
    const bool automatic = format == QStringLiteral("自动"); // i18n: value
    if (meta.typeName == u"ComboBox")
        setRowVisible(QStringLiteral("options"), m_item->propertyValue(QStringLiteral("enumTable")).toString().isEmpty());
    if (meta.typeName == u"LEDIndicator") {
        const bool multi = usesMultiStateLed(m_item->properties());
        for (const auto *key : {"color", "on", "onValue", "offValue", "blink"})
            setRowVisible(QLatin1String(key), !multi);
        setRowVisible(QStringLiteral("textList"), multi);
        setRowVisible(QStringLiteral("stateValue"), multi);
    }
    if (meta.typeName == QLatin1String("Label")) {
        const auto binding = m_item->binding();
        const bool bound = !binding.isEmpty() && binding.value(QStringLiteral("parseMode")).toString() != ParseMode::None;
        setRowVisible(QStringLiteral("displayFormat"), bound);
        setRowVisible(QStringLiteral("decimals"), bound && automatic);
    }
    if (meta.typeName == QLatin1String("NumericDisplay")) {
        const bool enumeration =
            m_item->propertyValue(QStringLiteral("displayFormat")).toString() == QStringLiteral("枚举"); // i18n: value
        for (const char *key : {"textList", "unknownText", "unknownColor"})
            setRowVisible(QLatin1String(key), enumeration);
        setRowVisible(QStringLiteral("decimals"), automatic);
        setRowVisible(QStringLiteral("unit"), !enumeration);
        setRowVisible(QStringLiteral("fontSize"),
                      m_item->propertyValue(QStringLiteral("displayStyle")).toString() != QStringLiteral("状态徽标")); // i18n: value
    }
    if (meta.typeName == QLatin1String("SpinBox")) {
        setRowVisible(QStringLiteral("decimals"),
                      m_item->propertyValue(QStringLiteral("numberMode")).toString() == QStringLiteral("小数")); // i18n: value
    }
    if (meta.typeName == QLatin1String("TractionBattery")) {
        for (const char *key :
             {"chargeLow", "chargeWarning", "chargeLowColor", "chargeWarningColor", "chargeNormalColor"})
            setRowVisible(QLatin1String(key), m_item->propertyValue(QStringLiteral("chargeColors")).toBool());
    }
    if (auto *help = m_helpButtons.value(QStringLiteral("commandTemplate"))) {
        help->setVisible(m_item->propertyValue(QStringLiteral("commandMode")).toString() == QLatin1String("CAN"));
    }
    if (meta.typeName == QLatin1String("ToggleSwitch")) {
        const bool device = widgetSendsCommands(meta.typeName, m_item->properties());
        const bool exact = m_item->propertyValue(QStringLiteral("onCondition")).toString() ==
                           QStringLiteral("等于指定值"); // i18n: value
        setRowVisible(QStringLiteral("checked"), device);
        setRowVisible(QStringLiteral("onCondition"), device);
        setRowVisible(QStringLiteral("onValue"), device && exact);
        setRowVisible(QStringLiteral("offFeedbackValue"), device && exact);
    }
    if (meta.prop(QStringLiteral("parserConfig"))) {
        const QString parser = m_item->propertyValue(QStringLiteral("defaultParser")).toString();
        const bool manual = FrameTemplates::receiveIds(m_item->properties()).isEmpty();
        setRowVisible(QStringLiteral("defaultParser"), manual);
        updateReceiveTemplateRow(QStringLiteral("connection.receiveTemplate"), ReceiveTarget::Connection);
        setFrameRowsVisible(QStringLiteral("parserConfig."), parser);
        const QString effective = frameFormat(m_project, m_item->properties()).type;
        const bool modbus = isModbusParser(effective);
        const bool supportsSlave = LinkParser::supportsModbusSlave(effective);
        const bool slaveRole = m_item->propertyValue(QStringLiteral("modbusRole")).toString() == ModbusRole::Slave;
        const bool slave = supportsSlave && slaveRole;
        setRowVisible(QStringLiteral("modbusMapFile"), modbus);
        setRowVisible(QStringLiteral("importModbusMap"), modbus);
        const auto base = m_project ? m_project->assetBaseDir() : m_item->widget()->assetBaseDir();
        setRowVisible(QStringLiteral("applyModbusMapToSlave"), modbus && slaveRole &&
                      ModbusMap::loadAttachment(base, m_item->propertyValue("modbusMapFile").toString()).has_value());
        setRowVisible(QStringLiteral("modbusRole"), supportsSlave);
        setRowVisible(QStringLiteral("modbusSlave"), modbus);
        for (const char *field : {"modbusPeriod", "modbusTimeout"}) {
            setRowVisible(QLatin1String(field), modbus && !slave);
        }
        for (const char *field :
             {"modbusDelay", "modbusExceptions", "slaveCoStart", "slaveCoCount", "slaveDiStart", "slaveDiCount",
              "slaveHrStart", "slaveHrCount", "slaveIrStart", "slaveIrCount", "slaveInit"}) {
            setRowVisible(QLatin1String(field), modbus && slave);
        }
    }
    if (meta.prop(QStringLiteral("commandMode"))) {
        const QString mode = m_item->propertyValue(QStringLiteral("commandMode")).toString();
        const QString target = m_item->propertyValue(QStringLiteral("commandTargetId")).toString();
        const auto props = m_item->properties();
        const auto pointKey = writePointKey(mode);
        const auto writePoint = pointKey.isEmpty() ? QString() : props.value(pointKey).toString();
        if (auto *box = static_cast<ConnectionSourceEdit *>(m_rows.value(QStringLiteral("commandTargetId")).second))
            box->setSources(m_project, m_scene, CommandEncoder::sendRouteFilter(props, meta.typeName), target);
        const bool sends = widgetSendsCommands(meta.typeName, props);
        const bool pushButton = meta.typeName == u"PushButton";
        const auto trigger = CommandEncoder::buttonTriggerMode(props);
        const bool click = !pushButton || trigger == ButtonTrigger::Click;
        const bool momentary = sends && pushButton && trigger == ButtonTrigger::Momentary;
        setRowVisible(QStringLiteral("triggerMode"), sends && pushButton);
        const bool canWaitReply = sends && CommandEncoder::supportsReplyWait(props);
        const bool waitsReply = canWaitReply && m_item->propertyValue(QStringLiteral("waitForReply")).toBool();
        const bool canReply = mode == u"CAN";
        for (const QString &field : replyFields)
            setRowVisible(field, field == u"waitForReply" ? canWaitReply : waitsReply && (field != u"replyCanId" || canReply));
        if (auto *edit = qobject_cast<QLineEdit *>(m_rows.value(QStringLiteral("replyCanId")).second))
            edit->setPlaceholderText(tr("如 7E8"));
        const bool hexReply = mode == QLatin1String("HEX");
        if (auto *edit = qobject_cast<QLineEdit *>(m_rows.value(QStringLiteral("replySuccess")).second))
            edit->setPlaceholderText(canReply ? tr("如 62 F1 90")
                                              : hexReply ? tr("如 AA 55 00，留空则收到任意回复即成功")
                                              : tr("如 OK，留空则收到任意回复即成功"));
        if (auto *edit = qobject_cast<QLineEdit *>(m_rows.value(QStringLiteral("replyFailure")).second))
            edit->setPlaceholderText(canReply ? tr("如 7F 22") : hexReply ? tr("如 AA 55 FF，留空则不判定失败")
                                                                         : tr("如 ERR，留空则不判定失败"));
        setRowVisible(QStringLiteral("canWriteSignal"), sends && mode == u"CAN");
        const bool linked = sends && !writePoint.isEmpty();
        const auto widgets = m_project && (linked || (sends && !pointKey.isEmpty() && m_rows.contains(QStringLiteral("writeDevicePoint"))))
            ? currentWidgets(m_project, m_scene) : QJsonArray{};
        if (auto *picker = qobject_cast<FluentQt::ComboBox *>(m_rows.value(QStringLiteral("writeDevicePoint")).second)) {
            if (sends && !pointKey.isEmpty())
                fillWritePointChoices(picker, *m_project, widgets, props, meta.typeName);
            setRowVisible(QStringLiteral("writeDevicePoint"), sends && !pointKey.isEmpty() && picker->count() > 1);
        }
        auto effective = props;
        if (auto *summary = qobject_cast<QLabel *>(m_rows.value(QStringLiteral("effectiveWriteTarget")).second)) {
            if (linked) {
                QString error;
                const auto resolved = resolvePointWrite(props, m_project->logic, widgets, m_project->parserType(), &error,
                                                        meta.typeName, ModbusParserChoice::OnConnect);
                if (resolved) {
                    effective = *resolved;
                    summary->setText(writePointTargetText(*m_project, widgets, effective, writePoint));
                } else {
                    summary->setText(error);
                }
            }
            setRowVisible(QStringLiteral("effectiveWriteTarget"), linked);
        }
        setRowVisible(CommandEncoder::SendInterval, sends && click && CommandEncoder::supportsPeriodicSend(mode));
        bool editsTransmitFrame = sends && mode == QLatin1String("HEX");
        bool offersSendTemplate = sends && !FrameTemplates::sendParser(mode).isEmpty();
        const QSet<QString> shown = sends ? modeVisibility().value(mode) : QSet<QString>{};
        for (const QString &field : modeFields()) {
            setRowVisible(field, shown.contains(field));
        }
        if (pushButton) {
            const auto release = QStringLiteral("releaseCommand");
            setRowVisible(release, momentary && mode != u"Modbus");
            if (auto *caption = qobject_cast<QLabel *>(m_rows.value(release).first)) {
                caption->setText(mode == u"Modbus" || mode == u"S7" || mode == ParseMode::OpcUa ||
                                         mode == ParseMode::Mc || mode == ParseMode::Scpi ||
                                         mode == ParseMode::Plugin || mode == ParseMode::Ads
                                     ? tr("松开值")
                                     : tr("松开发送内容"));
                caption->buddy()->setAccessibleName(caption->text());
            }
        }
        using CommandEncoder::InputListMode;
        const auto listMode = sends && meta.prop(QStringLiteral("commandInputs")) ? CommandEncoder::inputListMode(effective)
                                                                                 : InputListMode::None;
        const auto inputs = listMode == InputListMode::None ? QList<CommandEncoder::CommandInput>{}
                                                           : CommandEncoder::commandInputs(effective);
        const bool batch = !inputs.isEmpty() || CommandEncoder::usesFrameFields(props);
        if (auto *interval = qobject_cast<QSpinBox *>(m_rows.value(CommandEncoder::SendInterval).second)) {
            const bool usesCanSettings = mode == QLatin1String("CAN") && meta.typeName != QLatin1String("DataSendCard") &&
                                         !batch;
            interval->setSpecialValueText(usesCanSettings ? tr("沿用 CAN 报文设置") : tr("单次发送"));
        }
        const bool unified = listMode != InputListMode::None;
        const bool sequence = unified && CommandEncoder::usesFrameSequence(props);
        offersSendTemplate = offersSendTemplate && !sequence;
        setRowVisible(QStringLiteral("commandInputs"), unified);
        if (batch)
            setRowVisible(QStringLiteral("command"), false);
        for(const QString &field:{QStringLiteral("address"),QStringLiteral("dataType"),QStringLiteral("value"),QStringLiteral("onValue"),QStringLiteral("offValue")}) {
            const bool toggle=meta.typeName==QLatin1String("ToggleSwitch");
            const bool shown=sends && mode==QLatin1String("S7") && (field==QLatin1String("address") || field==QLatin1String("dataType")
                || (toggle ? field==QLatin1String("onValue")||field==QLatin1String("offValue") : field==QLatin1String("value")&&meta.typeName==QLatin1String("PushButton")));
            setRowVisible(QStringLiteral("s7Command.")+field,shown);
        }
        for (const QString &field : {QStringLiteral("nodeId"), QStringLiteral("dataType"), QStringLiteral("value"),
                                     QStringLiteral("onValue"), QStringLiteral("offValue")}) {
            const bool toggle = meta.typeName == QLatin1String("ToggleSwitch");
            const bool shown =
                sends && mode == ParseMode::OpcUa &&
                (field == QLatin1String("nodeId") || field == QLatin1String("dataType") ||
                 (toggle ? field == QLatin1String("onValue") || field == QLatin1String("offValue")
                         : field == QLatin1String("value") && meta.typeName == QLatin1String("PushButton")));
            setRowVisible(QStringLiteral("opcuaCommand.") + field, shown);
        }
        {
            const QString mcCmdType = props.value(QStringLiteral("mcCommand")).toObject()
                                          .value(QStringLiteral("dataType")).toString(QStringLiteral("uint16"));
            const bool toggle = meta.typeName == QLatin1String("ToggleSwitch");
            for (const QString &field : {QStringLiteral("address"), QStringLiteral("dataType"),
                                         QStringLiteral("wordOrder"), QStringLiteral("stringLen"),
                                         QStringLiteral("value"), QStringLiteral("onValue"), QStringLiteral("offValue")}) {
                const bool shown =
                    sends && mode == ParseMode::Mc &&
                    (field == QLatin1String("address") || field == QLatin1String("dataType") ||
                     field == QLatin1String("wordOrder") ||
                     (field == QLatin1String("stringLen") && mcCmdType == QLatin1String("string")) ||
                     (toggle ? field == QLatin1String("onValue") || field == QLatin1String("offValue")
                             : field == QLatin1String("value") && meta.typeName == QLatin1String("PushButton")));
                setRowVisible(QStringLiteral("mcCommand.") + field, shown);
            }
        }
        for (const QString &field : {QStringLiteral("writeTemplate"), QStringLiteral("dataType"),
                                     QStringLiteral("value"), QStringLiteral("onValue"), QStringLiteral("offValue")}) {
            const bool toggle = meta.typeName == QLatin1String("ToggleSwitch");
            const bool shown =
                sends && mode == ParseMode::Scpi &&
                (field == QLatin1String("writeTemplate") || field == QLatin1String("dataType") ||
                 (toggle ? field == QLatin1String("onValue") || field == QLatin1String("offValue")
                         : field == QLatin1String("value") && meta.typeName == QLatin1String("PushButton")));
            setRowVisible(QStringLiteral("scpiCommand.") + field, shown);
        }
        for (const QString &field : {QStringLiteral("address"), QStringLiteral("dataType"), QStringLiteral("value"),
                                     QStringLiteral("onValue"), QStringLiteral("offValue")}) {
            const bool toggle = meta.typeName == QLatin1String("ToggleSwitch");
            const bool shown =
                sends && mode == ParseMode::Plugin &&
                (field == QLatin1String("address") || field == QLatin1String("dataType") ||
                 (toggle ? field == QLatin1String("onValue") || field == QLatin1String("offValue")
                         : field == QLatin1String("value") && meta.typeName == QLatin1String("PushButton")));
            setRowVisible(QStringLiteral("pluginCommand.") + field, shown);
        }
        if (sends && mode == ParseMode::Plugin) {
            if (auto *edit = dynamic_cast<BindingKeyEdit *>(m_rows.value(QStringLiteral("pluginCommand.address")).second)) {
                const auto info = pluginInfoForCard(currentWidgets(m_project, m_scene), target);
                fillPluginPointChoices(edit, info, true, tr("选择或输入可写插件点位地址"));
            }
        }
        {
            const QString adsCmdType = props.value(QStringLiteral("adsCommand")).toObject()
                                           .value(QStringLiteral("dataType")).toString(QStringLiteral("float32"));
            const bool toggle = meta.typeName == QLatin1String("ToggleSwitch");
            const bool numericAds = adsCmdType != QLatin1String("bool") && adsCmdType != QLatin1String("string");
            for (const QString &field : {QStringLiteral("address"), QStringLiteral("dataType"),
                                         QStringLiteral("stringLen"), QStringLiteral("scale"), QStringLiteral("offset"),
                                         QStringLiteral("value"), QStringLiteral("onValue"), QStringLiteral("offValue")}) {
                const bool shown =
                    sends && mode == ParseMode::Ads &&
                    (field == QLatin1String("address") || field == QLatin1String("dataType") ||
                     (field == QLatin1String("stringLen") && adsCmdType == QLatin1String("string")) ||
                     ((field == QLatin1String("scale") || field == QLatin1String("offset")) && numericAds) ||
                     (toggle ? field == QLatin1String("onValue") || field == QLatin1String("offValue")
                             : field == QLatin1String("value") && meta.typeName == QLatin1String("PushButton")));
                setRowVisible(QStringLiteral("adsCommand.") + field, shown);
            }
        }
        const bool byteOrder = batch ? std::any_of(inputs.cbegin(), inputs.cend(), [](const auto &input) {
            return usesByteOrder(input.dataType);
        }) : usesByteOrder(m_item->propertyValue(QStringLiteral("dataType")).toString());
        if (sends && mode == QLatin1String("HEX")) {
            setRowVisible(QStringLiteral("dataType"), !batch);
            setRowVisible(QStringLiteral("byteOrder"), byteOrder);
        }
        if (sends && mode == QLatin1String("CAN") && meta.prop(QStringLiteral("canId"))) {
            // The link ignores these for a message with signals; show them only where they still matter.
            const auto names = canNames(m_project, currentWidgets(m_project, m_scene),
                                        {target, props.value(QStringLiteral("commandEndpoint")).toString()});
            if (auto *edit = qobject_cast<FluentQt::LineEdit *>(m_rows.value(QStringLiteral("canId")).second))
                complete(edit, names.messages);
            const CanTargetKind kind = canTargetKind(names,
                                                     m_item->propertyValue(QStringLiteral("canId")).toString());
            editsTransmitFrame = kind.usesRawEncoding;
            offersSendTemplate = kind.usesRawEncoding;
            setRowVisible(QStringLiteral("dataType"), kind.usesRawEncoding && !batch);
            setRowVisible(QStringLiteral("byteOrder"), kind.usesRawEncoding && byteOrder);
            setRowVisible(QStringLiteral("canFd"), kind.usesFdSetting);
            setRowVisible(QStringLiteral("canCycle"), click && !batch && CommandEncoder::periodicSendInterval(props) == 0);
        }
        if (sends && mode == QLatin1String("Modbus") && meta.prop(QStringLiteral("mbFunc"))) {
            const int function = CommandEncoder::functionCode(effective.value("mbFunc").toString(
                m_item->propertyValue(QStringLiteral("mbFunc")).toString()));
            const QString dataType = effective.value("mbDataType").toString(
                m_item->propertyValue(QStringLiteral("mbDataType")).toString());
            const auto spec = CommandEncoder::modbusFunctionSpec(function);
            const bool registers = spec.argument == CommandEncoder::ModbusArgument::Register;
            const bool isFc06 = function == 0x06;
            const bool writesBit = isFc06 && CommandEncoder::modbusBit(effective) != CommandEncoder::WholeRegister;
            setRowVisible(QStringLiteral("releaseMbBitAction"), momentary && writesBit);
            setRowVisible(QStringLiteral("releaseCommand"), momentary && !writesBit && (function == 0x05 || registers));
            if (auto *box = qobject_cast<FluentQt::ComboBox *>(m_rows.value(QStringLiteral("mbDataType")).second))
                replaceChoices(box, spec.dataTypes, dataType);
            const bool writeList = listMode == InputListMode::Registers && batch;
            setRowVisible(QStringLiteral("mbBit"), isFc06);
            setRowVisible(QStringLiteral("mbBitAction"), writesBit);
            setRowVisible(QStringLiteral("mbDataType"), registers && !writeList && !writesBit);
            const bool usesOrder = writeList ? std::any_of(inputs.cbegin(), inputs.cend(), [](const auto &input) {
                return CommandEncoder::usesRegisterOrder(input.dataType);
            }) : registers && spec.dataTypes.contains(dataType) && CommandEncoder::usesRegisterOrder(dataType);
            setRowVisible(QStringLiteral("mbRegOrder"), usesOrder && !writesBit);
            setRowVisible(QStringLiteral("mbValue"), !batch && !writesBit && spec.argument != CommandEncoder::ModbusArgument::Unsupported);
        }
        if (sends && mode == QLatin1String("Modbus") && meta.typeName == QLatin1String("ToggleSwitch")) {
            setRowVisible(QStringLiteral("mbBit"),
                          m_item->propertyValue(QStringLiteral("mbArea")).toString() == ModbusArea::HoldingRegisterBit);
        }
        if (unified) {
            for (const char *key : {"command", "commandTemplate", "frameHeader", "frameTail", "dataType", "byteOrder",
                                    "commandNewline", "commandJsonNewline", "s7Command.value", "opcuaCommand.value",
                                    "mcCommand.value", "scpiCommand.value", "pluginCommand.value", "adsCommand.value",
                                    "mbValue"})
                setRowVisible(QLatin1String(key), false);
            if (listMode == InputListMode::Registers)
                setRowVisible(QStringLiteral("mbRegOrder"), false);
            if (listMode == InputListMode::S7Value) {
                setRowVisible(QStringLiteral("s7Command.address"), false);
                setRowVisible(QStringLiteral("s7Command.dataType"), false);
            }
            if (listMode == InputListMode::OpcUaValue) {
                setRowVisible(QStringLiteral("opcuaCommand.nodeId"), false);
                setRowVisible(QStringLiteral("opcuaCommand.dataType"), false);
            }
            if (listMode == InputListMode::McValue) {
                for (const char *key : {"mcCommand.address", "mcCommand.dataType", "mcCommand.wordOrder", "mcCommand.stringLen"})
                    setRowVisible(QLatin1String(key), false);
            }
            if (listMode == InputListMode::ScpiValue) {
                setRowVisible(QStringLiteral("scpiCommand.writeTemplate"), false);
                setRowVisible(QStringLiteral("scpiCommand.dataType"), false);
            }
            if (listMode == InputListMode::PluginValue) {
                setRowVisible(QStringLiteral("pluginCommand.address"), false);
                setRowVisible(QStringLiteral("pluginCommand.dataType"), false);
            }
            if (listMode == InputListMode::AdsValue) {
                for (const char *key :
                     {"adsCommand.address", "adsCommand.dataType", "adsCommand.stringLen", "adsCommand.scale",
                      "adsCommand.offset"})
                    setRowVisible(QLatin1String(key), false);
            }
            if (auto *edit = qobject_cast<QPushButton *>(m_rows.value(QStringLiteral("commandInputs")).second)) {
                edit->setText(!writePoint.isEmpty() ? tr("编辑发送配置 · %1").arg(writePoint)
                    : sequence ? tr("编辑混发配置（%1 帧）").arg(props.value(FrameTemplates::SendSequence).toArray().size())
                    : tr("编辑发送配置"));
            }
        }
        if (auto *row = m_rows.value(QStringLiteral("sendTemplate")).second; row && offersSendTemplate) {
            auto *picker = row->findChild<FluentQt::ComboBox *>();
            fillFrameTemplates(picker, m_project->frameTemplates, props.value(FrameTemplates::SendId).toString(),
                               tr("独立配置"), FrameTemplates::sendParser(mode));
            picker->setEnabled(picker->count() > 1);
        }
        setRowVisible(QStringLiteral("sendTemplate"), offersSendTemplate);
        const bool sharedTemplate = offersSendTemplate && m_project &&
                                    FrameTemplates::sendSettings(m_project->frameTemplates, props).has_value();
        bool convertsInput = HexOptions::fieldSize(m_item->propertyValue(QStringLiteral("dataType")).toString()) > 0 &&
            m_item->propertyValue(QStringLiteral("commandTemplate")).toString().contains(QStringLiteral("{value}"));
        if (auto *field = qobject_cast<FluentQt::ComboBox *>(m_rows.value(FrameTemplates::SendValueField).second)) {
            const auto name = props.value(FrameTemplates::SendValueField).toString();
            const bool supportsMapping = offersSendTemplate && FrameTemplates::isBinarySend(mode);
            const auto fields = supportsMapping ? FrameTemplates::sendFields(m_project->frameTemplates, props) : QList<HexField>{};
            const bool show = supportsMapping && (!fields.isEmpty() || !name.isEmpty());
            setRowVisible(FrameTemplates::SendValueField, show);
            if (show) {
                const QSignalBlocker blocker(field);
                field->clear();
                field->addItem(tr("整段 HEX"), {}, QString());
                const auto settings = FrameTemplates::sendSettings(m_project->frameTemplates, props);
                const auto required = settings ? FrameTemplates::requiredFields(*settings) : QStringList{};
                for (const auto &entry : fields) {
                    const auto label = required.contains(entry.name) ? tr("%1（必填）").arg(entry.name) : entry.name;
                    field->addItem(QStringLiteral("%1 · %2").arg(label, translated(entry.type)), {}, entry.name);
                }
                if (!name.isEmpty() && field->findData(name) < 0) {
                    field->addItem(tr("%1（字段不可用）").arg(name), {}, name);
                    field->setItemEnabled(field->count() - 1, false);
                }
                selectValue(field, name);
                if (!name.isEmpty()) {
                    convertsInput = std::any_of(fields.cbegin(), fields.cend(), [&name](const HexField &entry) {
                        return entry.name == name && HexOptions::fieldSize(entry.type) > 0;
                    });
                    for (const char *key : {"commandTemplate", "dataType", "byteOrder"})
                        setRowVisible(QLatin1String(key), false);
                }
            }
        }
        setRowVisible(CommandEncoder::SendValueExpression, sends && mode == u"HEX" && convertsInput);
        if (sharedTemplate) {
            for (const char *key : {"frameHeader", "frameTail", "commandNewline", "commandJsonNewline"})
                setRowVisible(QLatin1String(key), false);
        }
        if (linked)
            for (const char *key : {"mbSlave", "mbAddress", "mbArea", "mbBit", "mbDataType", "mbRegOrder",
                                    "s7Command.address", "s7Command.dataType", "opcuaCommand.nodeId",
                                    "opcuaCommand.dataType", "mcCommand.address", "mcCommand.dataType",
                                    "mcCommand.wordOrder", "mcCommand.stringLen", "scpiCommand.writeTemplate",
                                    "scpiCommand.dataType", "pluginCommand.address", "pluginCommand.dataType",
                                    "adsCommand.address", "adsCommand.dataType", "adsCommand.stringLen",
                                    "adsCommand.scale", "adsCommand.offset"})
                setRowVisible(QLatin1String(key), false);
        setRowVisible(QStringLiteral("commandTargetId"), sends && !linked);
        setRowVisible(QStringLiteral("confirmBeforeSend"), sends && click);
        if (!sends || !click)
            setRowVisible(QStringLiteral("showSendConfirmationDetails"), false);
        setRowVisible(QStringLiteral("sendPreview"), sends);
        setRowVisible(QStringLiteral("transmitFormat"), editsTransmitFrame && !sharedTemplate);
        if (auto *write = qobject_cast<QLabel *>(m_rows.value(QStringLiteral("modbusSwitchWrite")).second)) {
            const bool modbus = sends && mode == QLatin1String("Modbus");
            if (modbus)
                write->setText(modbusSwitchWriteSummary(effective));
            setRowVisible(QStringLiteral("modbusSwitchWrite"), modbus);
        }
        updateRouteEndpoint(QStringLiteral("commandTargetId"), QStringLiteral("commandEndpoint"), sends && !linked);
        setRowVisible(QStringLiteral("commandMode"), sends);
        setRowVisible(QStringLiteral("commands"), sends);
    } else {
        updateRouteEndpoint(QStringLiteral("commandTargetId"), QStringLiteral("commandEndpoint"));
    }
    if (meta.typeName != QLatin1String("DataTable"))
        updateRouteEndpoint(QStringLiteral("sourceCardId"), QStringLiteral("sourceEndpoint"));
    if (meta.typeName == QLatin1String("CanMonitor")) {
        setRowVisible(QStringLiteral("autoScroll"),
                      m_item->propertyValue(QStringLiteral("displayMode")).toString() == QStringLiteral("滚动日志")); // i18n: value
        setRowVisible(QStringLiteral("autoSaveRows"), m_item->propertyValue(QStringLiteral("autoSave")).toBool());
        setRowVisible(QStringLiteral("autoSaveDirectory"), m_item->propertyValue(QStringLiteral("autoSave")).toBool());
    }
    if (meta.typeName == QLatin1String("CanConfigCard")) {
        const auto properties = m_item->properties();
        const auto value = properties.value(QStringLiteral("canChannels"));
        QString channelProblem;
        const auto channels = parseCanChannels(value, &channelProblem, properties);
        const bool multi = !value.toArray().isEmpty();
        if (auto *row = m_rows.value(QStringLiteral("canChannels")).second) {
            auto *preset = row->findChild<FluentQt::ComboBox *>(QStringLiteral("canChannelPreset"));
            const QSignalBlocker blocker(preset);
            int count = int(channels.size());
            if (multi && count != 2 && count != 4)
                count = -1;
            for (int i = 0; i < count; ++i) {
                if (channels.at(i).id != QStringLiteral("CAN%1").arg(i)) {
                    count = -1;
                    break;
                }
            }
            selectValue(preset, QString::number(count));
            auto *problem = static_cast<ProblemLabel *>(m_rows.value(QStringLiteral("canChannelsProblem")).second);
            problem->setProblem(channelProblem);
            setRowVisible(QStringLiteral("canChannelsProblem"), !channelProblem.isEmpty());
        }
        const auto mode = m_item->propertyValue(QStringLiteral("canTransport")).toString();
        const bool tp = CanTransportMode::enabled(mode) ||
                        std::any_of(channels.cbegin(), channels.cend(), [](const CanChannelTarget &channel) {
                            return CanTransportMode::enabled(channel.canTransport);
                        });
        const bool isoTp = mode == CanTransportMode::IsoTp ||
                           std::any_of(channels.cbegin(), channels.cend(), [](const CanChannelTarget &channel) {
                               return channel.canTransport == CanTransportMode::IsoTp;
                           });
        for (const auto &key : {QStringLiteral("canIsoTpPairs"), QStringLiteral("canIsoTpRole"),
                                QStringLiteral("canIsoTpPadding")})
            setRowVisible(key, isoTp);
        setRowVisible(QStringLiteral("canLocalAddress"), tp);
        setRowVisible(QStringLiteral("canTpIntervalMs"), tp);
        setRowVisible(QStringLiteral("canTxInitialMaxAge"),
                      !m_item->propertyValue(QStringLiteral("canTxInitialState")).toString().trimmed().isEmpty());
        // The ZLG fields for a ZLG adapter, the data phase for CAN FD.
        const QString adapter = m_item->propertyValue(QStringLiteral("defaultAdapter")).toString();
        const bool zlg = adapter == CanAdapter::Zlg;
        setRowVisible(QStringLiteral("zlgModel"), zlg);
        setRowVisible(QStringLiteral("defaultDeviceIndex"), zlg);
        setRowVisible(QStringLiteral("defaultChannel"), zlg && !multi);
        const auto caps = CanAdapter::caps(adapter, m_item->propertyValue(QStringLiteral("zlgModel")).toString());
        if (auto *spin = qobject_cast<QSpinBox *>(m_rows.value(QStringLiteral("defaultChannel")).second)) {
            const QSignalBlocker blocker(spin);
            spin->setMaximum(caps.channelCount > 0 ? caps.channelCount - 1 : 7);
            spin->setValue(m_item->propertyValue(QStringLiteral("defaultChannel")).toInt());
        }
        const auto presets = [this, &meta](const QString &field, const QStringList &supported) {
            if (auto *box = qobject_cast<FluentQt::ComboBox *>(m_rows.value(field).second))
                replaceChoices(box, supported.isEmpty() ? meta.prop(field)->options : supported,
                               m_item->propertyValue(field).toString());
        };
        presets(QStringLiteral("defaultBitrate"), caps.nominalBitrates);
        presets(QStringLiteral("defaultDataBitrate"), caps.dataBitrates);
        const QString custom = m_item->propertyValue(zlg ? QStringLiteral("zlgCustomTiming")
                                                        : QStringLiteral("customTiming")).toString();
        const auto timing = CanAdapter::timingOverrides(adapter, caps.customTiming ? custom : QString());
        const bool fd = caps.fdEnabled(m_item->propertyValue(QStringLiteral("canFd")).toBool()) ||
                        std::any_of(channels.cbegin(), channels.cend(), [&](const CanChannelTarget &channel) {
                            return effectiveCanChannelFd(properties, channel);
                        });
        const bool systemTiming = adapter == CanAdapter::SocketCan; // presets fill the ip link command
        setRowVisible(QStringLiteral("defaultBitrate"), (caps.bitrate || systemTiming || multi) && !timing.nominal);
        setRowVisible(QStringLiteral("defaultSamplePoint"), !zlg && (caps.samplePoint || systemTiming) && !timing.nominal);
        setRowVisible(QStringLiteral("zlgSamplePoint"), zlg && caps.samplePoint && !timing.nominal);
        setRowVisible(QStringLiteral("customTiming"), !zlg && caps.customTiming);
        setRowVisible(QStringLiteral("zlgCustomTiming"), zlg && caps.customTiming);
        setRowVisible(QStringLiteral("canFd"), caps.fd);
        setRowVisible(QStringLiteral("defaultDataBitrate"), fd && (caps.bitrate || systemTiming || multi) && !timing.data);
        setRowVisible(QStringLiteral("defaultDataSamplePoint"), fd && (caps.dataSamplePoint || systemTiming) && !timing.data);
        setRowVisible(QStringLiteral("canBrs"), fd);
        setRowVisible(QStringLiteral("listenOnly"), caps.listenOnly);
        setRowVisible(QStringLiteral("autoRecover"), caps.autoRecover);
        setRowVisible(QStringLiteral("termination"), caps.termination);
    }
    if (meta.prop(QStringLiteral("notify"))) {
        const bool notify = m_item->propertyValue(QStringLiteral("notify")).toBool();
        for (const char *field : {"notifyTitle", "notifyContent", "notifyType", "notifyDuration"}) {
            setRowVisible(QLatin1String(field), notify);
        }
    }
    if (usesChartSeries(meta.typeName, m_item->properties())) {
        const QString mode = itemValue(*meta.prop(QStringLiteral("curveParseMode"))).toString();
        auto *key = static_cast<BindingKeyEdit *>(m_rows.value(QStringLiteral("curveKey")).second);
        const DataRoute source{m_item->properties().value(storageKey(QStringLiteral("curveSourceCardId"))).toString(),
                               m_item->properties().value(storageKey(QStringLiteral("curveSourceEndpoint"))).toString()};
        const auto widgets = currentWidgets(m_project, m_scene);
        setRowVisible(QStringLiteral("curve.canBatch"), !routeConnections(widgets, RouteTransport::Can).isEmpty());
        if (auto *box = static_cast<ConnectionSourceEdit *>(m_rows.value(QStringLiteral("curveSourceCardId")).second))
            box->setSources(m_project, m_scene, bindingRouteTransport(mode), source.connectionId);
        if (mode == ParseMode::DataPoint)
            key->setNames(dataPointNames(m_project), tr("选择或搜索工程数据点"), pointChoiceLabels(m_project));
        else if (mode == ParseMode::KeyValue)
            key->setNames(receivedFieldNames(m_project, widgets, source), tr("字段名 (如 temperature)"));
        else if (mode == ParseMode::JsonPath)
            if (auto *path = static_cast<BindingKeyEdit *>(m_rows.value(QStringLiteral("curveJsonPath")).second))
                path->setNames(receivedFieldNames(m_project, widgets, source, true), tr("路径 (如 data.sensors.0.temp)"));
        const bool usesSource = mode != ParseMode::DataPoint && mode != ParseMode::None;
        const bool visualValues = updateReceiveTemplateRow(
            QStringLiteral("curve.receiveFormat.template"), ReceiveTarget::Curve, usesFreeFrame(mode));
        setRowVisible(QStringLiteral("curve.receiveFormat"), visualValues);
        updateRouteEndpoint(QStringLiteral("curveSourceCardId"), QStringLiteral("curveSourceEndpoint"), usesSource);
        setRowVisible(QStringLiteral("curveSourceCardId"), usesSource);
        const auto shown = visualValues && mode == ParseMode::HexBytes ? QSet<QString>{} : chartParseVisibility().value(mode);
        for (const QSet<QString> &fields : chartParseVisibility()) {
            for (const QString &field : fields) {
                setRowVisible(field, shown.contains(field));
            }
        }
        const auto binding = chartCurveBinding(m_item->properties(), editorCurve(*m_item));
        updateCanBindingRow(binding, true);
        auto *modePicker = qobject_cast<FluentQt::ComboBox *>(m_rows.value(QStringLiteral("curveParseMode")).second);
        if (updateTemplateFieldPicker(QStringLiteral("curve.receiveFormat.field"), ReceiveTarget::Curve, modePicker, mode,
                                      m_item->properties().value(storageKey(QStringLiteral("curveKey"))).toString()))
            setRowVisible(QStringLiteral("curveKey"), false);
        if (mode == ParseMode::HexBytes)
            setRowVisible(QStringLiteral("curveByteOrder"),
                          !visualValues && usesByteOrder(m_item->properties().value(storageKey(QStringLiteral("curveDataType")))
                                            .toString(QStringLiteral("float32"))));
        setRowVisible(QStringLiteral("curveExpression"), mode != ParseMode::None && !visualValues);
        if (mode == ParseMode::Modbus)
            setModbusReadFields(binding, QStringLiteral("curveMbBit"), QStringLiteral("curveMbDataType"),
                                QStringLiteral("curveMbRegOrder"));
        for(const QString &field:{QStringLiteral("address"),QStringLiteral("dataType"),QStringLiteral("period")})
            setRowVisible(QStringLiteral("curveS7.")+field,mode==ParseMode::S7);
        for (const QString &field :
             {QStringLiteral("nodeId"), QStringLiteral("dataType"), QStringLiteral("samplingMs")})
            setRowVisible(QStringLiteral("curveOpcUa.") + field, mode == ParseMode::OpcUa);
        for (const QString &field : {QStringLiteral("address"), QStringLiteral("dataType"),
                                     QStringLiteral("wordOrder"), QStringLiteral("periodMs")})
            setRowVisible(QStringLiteral("curveMc.") + field, mode == ParseMode::Mc);
        {
            const bool isScpi = mode == ParseMode::Scpi;
            const QString scpiType = binding.value(QStringLiteral("scpi")).toObject()
                                         .value(QStringLiteral("dataType")).toString(QStringLiteral("float64"));
            for (const QString &field : {QStringLiteral("command"), QStringLiteral("dataType"), QStringLiteral("periodMs")})
                setRowVisible(QStringLiteral("curveScpi.") + field, isScpi);
            setRowVisible(QStringLiteral("curveScpi.fieldIndex"), isScpi && scpiType == QLatin1String("csv_index"));
            const bool isBlock = isScpi && scpiType == QLatin1String("ieee488_block");
            setRowVisible(QStringLiteral("curveScpi.blockElement"), isBlock);
            setRowVisible(QStringLiteral("curveScpi.blockMetric"), isBlock);
            const bool isScaled = isScpi && (scpiType == QLatin1String("float64") || scpiType == QLatin1String("int64") ||
                                             scpiType == QLatin1String("csv_index") ||
                                             scpiType == QLatin1String("ieee488_block"));
            setRowVisible(QStringLiteral("curveScpi.scale"), isScaled);
            setRowVisible(QStringLiteral("curveScpi.offset"), isScaled);
        }
        for (const QString &field : {QStringLiteral("address"), QStringLiteral("dataType"), QStringLiteral("periodMs")})
            setRowVisible(QStringLiteral("curvePlugin.") + field, mode == ParseMode::Plugin);
        {
            const bool isAds = mode == ParseMode::Ads;
            const QString adsType = binding.value(QStringLiteral("ads")).toObject()
                                        .value(QStringLiteral("dataType")).toString(QStringLiteral("float32"));
            const bool numericAds = isAds && adsType != QLatin1String("bool") && adsType != QLatin1String("string");
            for (const QString &field :
                 {QStringLiteral("address"), QStringLiteral("dataType"), QStringLiteral("periodMs")})
                setRowVisible(QStringLiteral("curveAds.") + field, isAds);
            setRowVisible(QStringLiteral("curveAds.stringLen"), isAds && adsType == QLatin1String("string"));
            setRowVisible(QStringLiteral("curveAds.scale"), numericAds);
            setRowVisible(QStringLiteral("curveAds.offset"), numericAds);
        }
        if (mode == ParseMode::Plugin) {
            if (auto *edit = dynamic_cast<BindingKeyEdit *>(m_rows.value(QStringLiteral("curvePlugin.address")).second)) {
                const QString cardId = m_item->propertyValue(storageKey(QStringLiteral("curveSourceCardId"))).toString();
                const auto info = pluginInfoForCard(currentWidgets(m_project, m_scene), cardId);
                fillPluginPointChoices(edit, info, false, tr("选择或输入插件点位地址"));
            }
        }
        // Only once the curve has an ID to judge: an empty one is a field still to fill, not a mistake.
        QString problem;
        if (mode == ParseMode::CanSignal && !binding.value(QStringLiteral("canId")).toString().isEmpty())
            problem = canSignalProblem(m_project, widgets, binding);
        if (const auto row = m_rows.constFind(QStringLiteral("curveCanProblem")); row != m_rows.constEnd()) {
            if (auto *label = dynamic_cast<ProblemLabel *>(row->second)) {
                label->setProblem(problem);
            }
        }
        setRowVisible(QStringLiteral("curveCanProblem"), !problem.isEmpty());
    }
    if (m_rows.contains(QStringLiteral("observer.receiveFormat"))) {
        const bool recordsPoints = meta.typeName == QLatin1String("DataTable") &&
            m_item->propertyValue(QStringLiteral("recordMode")).toString() == QStringLiteral("逐行记录") && // i18n: value
            m_item->propertyValue(QStringLiteral("recordSource")).toString() == QLatin1String("points");
        setRowVisible(QStringLiteral("observer.receiveFormat"), updateReceiveTemplateRow(
            QStringLiteral("observer.receiveFormat.template"), ReceiveTarget::Observer, !recordsPoints));
    }
    if (!m_bindingEditors.isEmpty()) {
        auto *combo = qobject_cast<FluentQt::ComboBox *>(m_bindingEditors.value(QStringLiteral("parseMode")));
        const QString mode = combo ? selectedValue(combo) : ParseMode::KeyValue;
        const auto binding = m_item->binding();
        auto *source = static_cast<ConnectionSourceEdit *>(m_bindingEditors.value(QStringLiteral("sourceCardId")));
        const QString sourceId = selectedValue(source);
        const DataRoute route{sourceId, binding.value(QStringLiteral("sourceEndpoint")).toString()};
        const auto widgets = currentWidgets(m_project, m_scene);
        updateModbusMapPicker(widgets, route, mode == ParseMode::Modbus);
        source->setSources(m_project, m_scene, bindingRouteTransport(mode), sourceId);
        const bool usesSource = mode != ParseMode::None && mode != ParseMode::DataPoint;
        updateRouteEndpoint(QStringLiteral("binding.sourceCardId"), QStringLiteral("binding.sourceEndpoint"), usesSource);
        for(const char *field:{"s7Address","s7DataType","s7Period"})
            setRowVisible(QStringLiteral("binding.")+QLatin1String(field),mode==ParseMode::S7);
        for (const char *field : {"opcuaNodeId", "opcuaDataType", "opcuaAccess", "opcuaSamplingMs"})
            setRowVisible(QStringLiteral("binding.") + QLatin1String(field), mode == ParseMode::OpcUa);
        {
            const bool isMc = mode == ParseMode::Mc;
            const QString mcType = binding.value(QStringLiteral("mc")).toObject()
                                       .value(QStringLiteral("dataType")).toString(QStringLiteral("uint16"));
            for (const char *field : {"mcAddress", "mcDataType", "mcWordOrder", "mcPeriodMs", "mcAccess"})
                setRowVisible(QStringLiteral("binding.") + QLatin1String(field), isMc);
            setRowVisible(QStringLiteral("binding.mcStringLen"), isMc && mcType == QLatin1String("string"));
        }
        {
            const bool isScpi = mode == ParseMode::Scpi;
            const QString scpiType = binding.value(QStringLiteral("scpi")).toObject()
                                         .value(QStringLiteral("dataType")).toString(QStringLiteral("float64"));
            for (const char *field : {"scpiCommand", "scpiDataType", "scpiWriteTemplate", "scpiPeriodMs", "scpiAccess"})
                setRowVisible(QStringLiteral("binding.") + QLatin1String(field), isScpi);
            setRowVisible(QStringLiteral("binding.scpiFieldIndex"), isScpi && scpiType == QLatin1String("csv_index"));
            const bool isBlock = isScpi && scpiType == QLatin1String("ieee488_block");
            for (const char *field : {"scpiBlockElement", "scpiBlockMetric"})
                setRowVisible(QStringLiteral("binding.") + QLatin1String(field), isBlock);
            const bool isScaled = isScpi && (scpiType == QLatin1String("float64") || scpiType == QLatin1String("int64") ||
                                             scpiType == QLatin1String("csv_index") ||
                                             scpiType == QLatin1String("ieee488_block"));
            for (const char *field : {"scpiScale", "scpiOffset"})
                setRowVisible(QStringLiteral("binding.") + QLatin1String(field), isScaled);
        }
        {
            const bool isPlugin = mode == ParseMode::Plugin;
            for (const char *field : {"pluginPointAddress", "pluginDataType", "pluginPeriodMs", "pluginAccess"})
                setRowVisible(QStringLiteral("binding.") + QLatin1String(field), isPlugin);
            if (isPlugin)
                updatePluginPointSuggestions(sourceId);
        }
        {
            const bool isAds = mode == ParseMode::Ads;
            const QString adsType = binding.value(QStringLiteral("ads")).toObject()
                                        .value(QStringLiteral("dataType")).toString(QStringLiteral("float32"));
            const bool numericAds = isAds && adsType != QLatin1String("bool") && adsType != QLatin1String("string");
            for (const char *field : {"adsAddress", "adsDataType", "adsPeriodMs", "adsAccess"})
                setRowVisible(QStringLiteral("binding.") + QLatin1String(field), isAds);
            setRowVisible(QStringLiteral("binding.adsStringLen"), isAds && adsType == QLatin1String("string"));
            setRowVisible(QStringLiteral("binding.adsScale"), numericAds);
            setRowVisible(QStringLiteral("binding.adsOffset"), numericAds);
        }
        const bool usesTemplateField = updateTemplateFieldPicker(
            QStringLiteral("binding.receiveFormat.field"), ReceiveTarget::Binding, combo, mode,
            binding.value(QStringLiteral("key")).toString());
        auto *key = static_cast<BindingKeyEdit *>(m_bindingEditors.value(QStringLiteral("key")));
        if (mode == ParseMode::JsonPath) {
            auto *path = static_cast<BindingKeyEdit *>(m_bindingEditors.value(QStringLiteral("jsonPath")));
            path->setNames(receivedFieldNames(m_project, widgets, route, true),
                           tr("路径 (如 data.sensors.0.temp)"));
        } else if (mode == ParseMode::DataPoint) {
            key->setNames(dataPointNames(m_project), tr("选择或搜索工程数据点"), pointChoiceLabels(m_project));
        } else if (mode == ParseMode::KeyValue && !usesTemplateField) {
            key->setNames(receivedFieldNames(m_project, widgets, route), tr("字段名 (如 temperature)"));
        }
        setRowVisible(QStringLiteral("binding.key"), !usesTemplateField &&
                      (mode == ParseMode::KeyValue || mode == ParseMode::DataPoint));
        updateCanBindingRow(binding, false);
        setRowVisible(QStringLiteral("binding.sourceCardId"), usesSource);
        setRowVisible(QStringLiteral("binding.jsonPath"), mode == ParseMode::JsonPath);
        const bool visualValues = updateReceiveTemplateRow(
            QStringLiteral("binding.receiveFormat.template"), ReceiveTarget::Binding, usesFreeFrame(mode));
        setRowVisible(QStringLiteral("binding.receiveFormat"), visualValues);
        if (visualValues) {
            if (auto *editBtn = qobject_cast<QPushButton *>(m_rows.value(QStringLiteral("binding.receiveFormat")).second)) {
                QStringList parts;
                if (mode == ParseMode::HexBytes) {
                    parts.append(QStringLiteral("B%1").arg(binding.value(QStringLiteral("byteOffset")).toInt(0)));
                }
                const QString expr = binding.value(QStringLiteral("expression")).toString().trimmed();
                if (!expr.isEmpty()) {
                    parts.append(expr.size() > 14 ? expr.left(13) + QChar(0x2026) : expr);
                }
                editBtn->setText(parts.isEmpty() ? tr("可视化取值…")
                                                 : tr("可视化取值 · %1").arg(parts.join(QStringLiteral(" · "))));
            }
        }
        for (const char *field : {"byteOffset", "dataType", "byteOrder", "frameHeader", "frameTail"}) {
            setRowVisible(QStringLiteral("binding.") + QLatin1String(field), mode == ParseMode::HexBytes && !visualValues);
        }
        if (mode == ParseMode::HexBytes && !visualValues) {
            const auto *type = qobject_cast<FluentQt::ComboBox *>(m_bindingEditors.value(QStringLiteral("dataType")));
            setRowVisible(QStringLiteral("binding.byteOrder"), usesByteOrder(selectedValue(type)));
        }
        for (const char *field :
             {"mbArea", "mbRegIndex", "mbBit", "mbDataType", "mbRegOrder", "mbFcFilter", "mbSlaveFilter", "mbPeriod",
              "mbPollEnableParameter", "mbPollPeriodParameter"}) {
            setRowVisible(QStringLiteral("binding.") + QLatin1String(field), mode == ParseMode::Modbus);
        }
        bool showMbSpan = false;
        bool showMbScale = false;
        if (mode == ParseMode::Modbus) {
            setModbusReadFields(m_item->binding(), QStringLiteral("binding.mbBit"), QStringLiteral("binding.mbDataType"),
                                QStringLiteral("binding.mbRegOrder"));
            const QString table = ModbusArea::prefix(binding.value(QStringLiteral("mbArea")).toString(ModbusArea::HoldingRegisters));
            const bool registers = table == QLatin1String("hr") || table == QLatin1String("ir");
            const int bit = binding.value(QStringLiteral("mbBit")).toInt(CommandEncoder::WholeRegister);
            const QString dataType = binding.value(QStringLiteral("mbDataType")).toString(QStringLiteral("uint16"));
            const int count = CommandEncoder::registerCount(dataType);
            showMbScale = registers && bit < 0;
            showMbSpan = registers && (bit < 0 || bit > 15) && count > 1;
            if (showMbSpan) {
                const int reg = binding.value(QStringLiteral("mbRegIndex")).toInt(0);
                if (auto *span = qobject_cast<QLabel *>(m_rows.value(QStringLiteral("binding.mbSpan")).second)) {
                    span->setText(tr("占用 %1 个寄存器：%2–%3").arg(count).arg(reg).arg(reg + count - 1));
                }
            }
        }
        setRowVisible(QStringLiteral("binding.mbSpan"), showMbSpan);
        setRowVisible(QStringLiteral("binding.mbScale"), showMbScale);
        setRowVisible(QStringLiteral("binding.mbOffset"), showMbScale);
        setRowVisible(QStringLiteral("binding.savePoint"), usesSource && BindingEntry::fromWidget(m_item->toJson()).has_value());
        setRowVisible(QStringLiteral("binding.example"), mode != ParseMode::None);
        if (m_rows.contains(QStringLiteral("binding.localWrite"))) {
            const auto links = routeConnections(currentWidgets(m_project, m_scene), RouteTransport::ModbusSlave, false,
                                                m_project ? m_project->parserType() : QStringLiteral("line"));
            const auto isLocal = [&sourceId](const auto &entry) { return entry.first == sourceId; };
            setRowVisible(QStringLiteral("binding.localWrite"), mode == ParseMode::Modbus &&
                          (sourceId.isEmpty() ? links.size() == 1 : std::any_of(links.cbegin(), links.cend(), isLocal)));
        }
        QString problem;
        if (mode == ParseMode::CanSignal)
            problem = canSignalProblem(m_project, widgets, binding);
        else if (mode == ParseMode::S7) {
            QString s7Error;
            if (!S7::point(binding.value(QStringLiteral("s7")).toObject(), &s7Error))
                problem = s7Error;
        } else if (mode == ParseMode::OpcUa) {
            QString opcuaError;
            if (!OpcUa::point(binding.value(QStringLiteral("opcua")).toObject(), &opcuaError))
                problem = opcuaError;
        } else if (mode == ParseMode::Mc) {
            QString mcError;
            if (!Mc::point(binding.value(QStringLiteral("mc")).toObject(), &mcError))
                problem = mcError;
        } else if (mode == ParseMode::Scpi) {
            QString scpiError;
            if (!Scpi::point(binding.value(QStringLiteral("scpi")).toObject(), &scpiError))
                problem = scpiError;
        } else if (mode == ParseMode::Plugin) {
            QString pluginError;
            if (!SidecarPlugin::point(binding.value(QStringLiteral("plugin")).toObject(), &pluginError))
                problem = pluginError;
        } else if (mode == ParseMode::Ads) {
            QString adsError;
            if (!Ads::point(binding.value(QStringLiteral("ads")).toObject(), &adsError))
                problem = adsError;
        } else if ((mode == ParseMode::KeyValue || mode == ParseMode::DataPoint || mode == ParseMode::CanField) &&
                 binding.value(QStringLiteral("key")).toString().isEmpty())
            problem = usesTemplateField ? tr("选择模板字段")
                : mode == ParseMode::CanField ? tr("选择 CAN 信号")
                : mode == ParseMode::DataPoint ? tr("请选择工程数据点") : tr("请填写绑定字段");
        else if (mode == ParseMode::JsonPath && binding.value(QStringLiteral("jsonPath")).toString().isEmpty())
            problem = tr("请填写 JSON 路径");
        else if (m_bindingOnly && usesSource && m_project)
            problem = dataPointSourceProblem(binding, m_project->widgets, m_project->parserType());
        if (mode == ParseMode::Modbus && problem.isEmpty() && m_project) {
            for (const auto &field : {ModbusPoll::EnableParameter, ModbusPoll::PeriodParameter}) {
                const auto name = binding.value(field).toString();
                problem = localControlParameterProblem(findDataPoint(m_project->logic, name), name,
                                                       field == ModbusPoll::PeriodParameter);
                if (!problem.isEmpty())
                    break;
            }
        }
        setRowVisible(QStringLiteral("binding.expression"), mode != ParseMode::None && !visualValues &&
                      !industrialCapabilities(meta.typeName).structuredInput);
        if (auto *label = static_cast<ProblemLabel *>(m_bindingEditors.value(QStringLiteral("problem")))) {
            label->setProblem(problem);
        }
        setRowVisible(QStringLiteral("binding.problem"), !problem.isEmpty());
    }
}

} // namespace fhmi
