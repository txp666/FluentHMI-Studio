#pragma once

#include <QtCore/QStringView>
#include <functional>
#include <optional>

class QDialog;
class QToolButton;
class QWidget;

namespace fhmi {

enum class FieldHelpTopic
{
    CanInitialState,
    CanSignalCommand,
    CanSignalDefinitions,
    CanTiming,
    CanMultiFrame,
    CanMultichannel,
    CanReceiveFilter,
    CanMonitorModes,
    DataRouting,
    DataBinding,
    TransformExpression,
    CommandTemplates,
    PeriodicSend,
    ReplyWait,
    ModbusAddressing,
    S7Addressing,
    ReceiveFraming,
    IndustrialTextLayout,
    IndustrialInputContract,
    EnumDisplay,
    ValueThreshold,
    ProjectLogic,
    AutomationRules,
    CanRecovery,
    PageNavigation,
    WidgetAppearance,
    SelectionStyles,
    NumberInput,
    LineInputLimits,
    HexSendConversion,
    ModbusPollingParameters,
    AlarmFilters,
    TcpTargets,
    CommandInputs,
    RangeColors,
    TimingChart,
    DataRecording,
};

// Opens a read-only help card with selectable explanations and independently copyable examples.
// Shared by the designer and runtime; it never edits a project or calls a communication link.
QToolButton *createFieldHelpButton(FieldHelpTopic topic, QWidget *parent);
std::optional<FieldHelpTopic> fieldHelpTopic(QStringView key);
QDialog *showUserGuide(QWidget *parent, std::function<void(const QString &)> openExample = {});

} // namespace fhmi
