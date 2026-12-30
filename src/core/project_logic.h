#pragma once
#include "core/command_encoder.h"
#include "core/data_source.h"
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QSet>
#include <QtCore/QStringList>
#include <optional>

namespace fhmi {
class Project;
namespace TimerMode {
inline const QString Countdown = QStringLiteral("倒计时");            // i18n: value
inline const QString CountUp = QStringLiteral("达标正计时");          // i18n: value
inline const QString Stopwatch = QStringLiteral("自由秒表");          // i18n: value
inline const QString ExternalRemaining = QStringLiteral("外部剩余时间"); // i18n: value
inline QStringList options() { return {Countdown, CountUp, Stopwatch, ExternalRemaining}; }
} // namespace TimerMode
struct AutomationOption
{
    QString key;
    const char *label;
};
namespace AutomationTrigger {
inline const QString Startup = QStringLiteral("startup");
inline const QString Shutdown = QStringLiteral("shutdown");
inline const QString PageEnter = QStringLiteral("pageEnter");
inline const QString PageLeave = QStringLiteral("pageLeave");
inline const QString ConditionRising = QStringLiteral("conditionRising");
inline const QString ConditionFalling = QStringLiteral("conditionFalling");
inline const QString Periodic = QStringLiteral("periodic");
inline const QString TimerExpired = QStringLiteral("timerExpired");
const QList<AutomationOption> &options();
bool isEdge(const QString &trigger);
bool isPage(const QString &trigger);
} // namespace AutomationTrigger
namespace AutomationActionKind {
inline const QString SetParameter = QStringLiteral("setParameter");
inline const QString WritePoint = QStringLiteral("writePoint");
inline const QString TriggerButton = QStringLiteral("triggerButton");
inline const QString SendCommand = QStringLiteral("sendCommand");
const QList<AutomationOption> &options();
} // namespace AutomationActionKind

QString automationCommandSpecProblem(const QJsonObject &commandSpec, const QJsonObject &frameTemplates = {});
QString automationCommandSpecRouteProblem(const QJsonObject &commandSpec, const QJsonArray &widgets,
                                          const QString &projectParser, const QJsonObject &frameTemplates = {});
CommandResult encodeAutomationCommandSpec(const QJsonObject &commandSpec, const QJsonObject &frameTemplates = {});

QString automationRuleProblem(const QJsonObject &rule, const QJsonObject &logic);
QString automationRuleProblem(const QJsonObject &rule, const QHash<QString, QJsonObject> &points,
                              const QSet<QString> &names);
QString automationRuleWidgetProblem(const QJsonObject &rule, const QJsonObject &logic, const QJsonArray &widgets,
                                    const QString &projectParser, const QJsonObject &frameTemplates = {});
QString automationRuleWidgetProblem(const QJsonObject &rule, const QHash<QString, QJsonObject> &points,
                                    const QHash<QString, QJsonObject> &widgetsById, const QJsonArray &widgets,
                                    const QString &projectParser, const QJsonObject &frameTemplates = {});
// The same command properties drive write validation, the target picker and runtime encoding.
QJsonObject automationWriteProperties(const QJsonObject &point);
void renameAutomationWidget(QJsonObject &logic, const QString &previous, const QString &current);
// Validates names, binding completeness, formula references and cycles once, at the project boundary.
QString projectLogicProblem(const QJsonObject &logic);
QStringList dataPointOrder(const QJsonObject &logic);
QStringList dataPointNames(const QJsonObject &logic, bool parametersOnly = false);
int dataPointDecimals(const QJsonObject &point); // -1 for automatic formatting
QString dataPointGroup(const QJsonObject &point);
QStringList dataPointGroups(const QJsonObject &logic);
void addDataPointGroup(Project &project, const QString &name);
void renameDataPointGroup(Project *project, const QString &previous, const QString &current);
QJsonObject findDataPoint(const QJsonObject &logic, const QString &name);
QString dataPointSourceProblem(const QJsonObject &binding, const QJsonArray &widgets, const QString &projectParser,
                              ModbusParserChoice parserChoice = ModbusParserChoice::Project, DataRoute *resolved = nullptr);
QString dataPointSourceText(const QJsonObject &binding);
QStringList dataPointReferences(const Project &project, const QString &name);
bool isProjectParameter(const QJsonObject &point);
QString localControlParameterProblem(const QJsonObject &point, const QString &name, bool period = false);
bool isDeviceDataPoint(const QJsonObject &point);
QString dataPointCommandText(const QVariant &value);
QString pointInputId(const QString &name);
QString pointNameForInput(const QString &id);
bool isLegacyPointInput(const QString &id);
QString widgetInputId(const QString &id);
QString widgetIdForInput(const QString &id);
inline const QString S7WritePoint = QStringLiteral("s7WritePoint");
inline const QString OpcUaWritePoint = QStringLiteral("opcuaWritePoint");
inline const QString McWritePoint = QStringLiteral("mcWritePoint");
inline const QString ScpiWritePoint = QStringLiteral("scpiWritePoint");
inline const QString PluginWritePoint = QStringLiteral("pluginWritePoint");
inline const QString AdsWritePoint = QStringLiteral("adsWritePoint");
inline const QString ModbusWritePoint = QStringLiteral("mbWritePoint");
QString writePointKey(QStringView mode);
std::optional<QJsonObject> resolvePointWritePoint(const QJsonObject &props, const QJsonObject &point,
    const QJsonArray &widgets, const QString &projectParser, QString *error = nullptr, QStringView widgetType = u"PushButton",
    ModbusParserChoice parserChoice = ModbusParserChoice::Project);
std::optional<QJsonObject> resolvePointWrite(const QJsonObject &props, const QJsonObject &logic,
    const QJsonArray &widgets, const QString &projectParser, QString *error = nullptr, QStringView widgetType = u"PushButton",
    ModbusParserChoice parserChoice = ModbusParserChoice::Project);
void replaceDataPointReferences(Project *project, const QString &previous, const QString &current);
// The editor validates the new name before applying this project-wide rename.
void renameDataPoint(Project *project, const QString &previous, const QString &current);
} // namespace fhmi
