#pragma once

#include "comm/ads/ads_client.h"
#include "comm/comm_hub.h"
#include "comm/mc/mc_client.h"
#include "comm/opcua/opcua_client.h"
#include "comm/plugin/provider_host.h"
#include "comm/point_session_client.h"
#include "comm/s7/s7_client.h"
#include "comm/scpi/scpi_client.h"
#include "core/binding.h"
#include "core/command_encoder.h"
#include "core/project.h"
#include "core/runtime_policy.h"
#include "runtime/project_data.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QTemporaryDir>

#include <functional>
#include <memory>
#include <vector>

namespace fhmi {

class AccessController;
class AppDialog;
class AuditStore;
class AutomationEngine;
enum class WriteOutcome;
class CanSignalSet;
class CommDiagnostics;
class DataRecorder;
class FaultRecorder;
class HmiWidget;
class ModbusPoller;
class PeriodicSender;
class PointSimulator;
class RecipeManager;
class TestSequencer;
class TimerWidget;

namespace NotifyType {
inline const QString Success = QStringLiteral("成功"); // i18n: value
inline const QString Info = QStringLiteral("信息");    // i18n: value
inline const QString Warning = QStringLiteral("警告"); // i18n: value
inline const QString Error = QStringLiteral("错误");   // i18n: value
} // namespace NotifyType

// The live side of a running surface: the hub with its links, the bindings from
// incoming data to widgets, the path from widgets' commands out to devices, and the
// poller that reads what the Modbus bindings show.
class RuntimeContext : public QObject
{
    Q_OBJECT

  public:
    enum class RuntimeMode { Normal, SelfCheck };
    enum class WriteActor { User, Recipe, Automation, TestSequencer };

    explicit RuntimeContext(QObject *parent = nullptr);

    CommHub *hub() const { return m_hub; }
    S7Client *s7Client() const { return m_s7; }
    OpcUaClient *opcuaClient() const { return m_opcua; }
    McClient *mcClient() const { return m_mc; }
    ScpiClient *scpiClient() const { return m_scpi; }
    AdsClient *adsClient() const { return m_ads; }
    ProviderHost *providerHost() const { return m_providerHost; }
    IPointSession *pointSession(const QString &protocolId) const { return m_pointSessions.value(protocolId, nullptr); }
    PeriodicSender *periodicSender() const { return m_periodic; }
    void setS7CurveNeeds(const QObject *chart, const QList<S7::Need> &needs);
    void setOpcUaCurveNeeds(const QObject *chart, const QList<OpcUa::Need> &needs);
    void setSessionCurveNeeds(const QString &protocolId, const QObject *chart, const QList<PointNeed> &needs);
    // Reads the Modbus bindings and curves while the context is active; every running project has one, set
    // up by its link cards.
    ModbusPoller *modbusPoller() const { return m_poller; }
    CommDiagnostics *commDiagnostics() const { return m_diagnostics; }
    PointSimulator *pointSimulator() const { return m_simulator; }
    DataRecorder *dataRecorder() const { return m_recorder; }
    FaultRecorder *faultRecorder() const { return m_faultRecorder; }
    RecipeManager *recipeManager() const { return m_recipeManager; }
    TestSequencer *testSequencer() const { return m_testSequencer; }
    AccessController *accessController() const { return m_accessControl; }
    AuditStore *auditStore() const { return m_auditStore; }
    const RuntimePolicy &runtimePolicy() const { return m_runtimePolicy; }
    void setRuntimeMode(RuntimeMode mode);
    RuntimeMode runtimeMode() const { return m_runtimeMode; }
    bool isSelfCheck() const { return m_runtimeMode == RuntimeMode::SelfCheck; }
    void setDeploymentDir(const QString &dir);
    QString deploymentDir() const;
    bool authorizeRoleAction(AccessRole minRole, const QString &actionKind, const QString &target,
                             const QString &actionSummary, QWidget *dialogParent = nullptr);
    void recordAuditEvent(const QString &actionKind, const QString &target, const QString &oldValue,
                          const QString &newValue, WriteOutcome outcome, const QString &detail = {},
                          const QString &actorSourceOverride = {}, const QString &actorRoleOverride = {});
    bool authorizeWidgetAction(const HmiWidget *widget, const QString &actionSummary, QWidget *dialogParent = nullptr);
    AccessRole effectiveTimerRequiredRole(const QString &timerWidgetId, AccessRole ownRole) const;
    AccessRole parameterWriteRequiredRole(const QString &paramName) const;
    bool sendFromAutomation(const CommandResult &result, QString *errorOut = nullptr);
    bool lastWriteIsolated() const { return m_lastWriteIsolated; }
    void clearLastWriteIsolated();
    QString lastWriteOperationId() const { return m_lastWriteOperationId; }
    bool lastWriteWasAsync() const { return m_lastWriteWasAsync; }
    void registerPendingTimerAction(const QString &operationId, TimerWidget *timer, quint64 runId);
    void seedExternalTimerFromProjectData(TimerWidget *timer);

    void registerTimerWidget(TimerWidget *timer);
    void unregisterTimerWidget(TimerWidget *timer);
    void tickTimers();

    bool writeDataPoint(const QString &pointName, const QVariant &value, QString *error = nullptr,
                        const QString &actor = {});
    bool writeDataPointFromAutomation(const QString &pointName, const QVariant &value, QString *error = nullptr);
    bool writeDataPointFromSequencer(const QString &pointName, const QVariant &value, bool isCleanup,
                                     QString *error = nullptr);

    void registerWidget(const QString &id, HmiWidget *widget);
    HmiWidget *registeredWidget(const QString &id) const;
    QList<HmiWidget *> registeredWidgets() const;
    AutomationEngine *automation() const { return m_automation; }
    QString widgetPreferencesGroup(const HmiWidget &widget) const;
    std::optional<CommandEncoder::InputValue> inputValue(const QString &id, bool forAutomation = false) const;
    std::optional<QJsonObject> pointWriteProperties(const QJsonObject &properties, QString *error) const;
    std::optional<QJsonObject> pointWriteProperties(const QJsonObject &properties, QStringView widgetType,
                                                   QString *error) const;
    void addBinding(BindingEntry binding);
    void addMultiPointWidget(const QString &widgetId, HmiWidget *widget);
    void clear();
    void configureData(const Project &project);
    const QString &projectBaseDir() const { return m_projectBaseDir; }
    ProjectData *projectData() const { return m_data; }
    const QJsonObject &frameTemplates() const { return m_frameTemplates; }
    std::function<void(const QJsonObject &, const QString &)> receivePointAction();
    // Resolves an automatic binding against the configured topology. Explicit scopes stay as chosen.
    bool resolveBindingSource(BindingEntry &binding, QString *error = nullptr) const;
    bool acceptsMessage(const BindingEntry &binding, const Message &message, const DataSource &source) const;

    void setActive(bool active);
    void setBitProfiles(const QJsonObject &profiles) { m_bitProfiles = profiles; emit bitProfilesChanged(); }
    QJsonObject bitProfiles() const { return m_bitProfiles; }
    bool isActive() const { return m_active; }

    // Sends a widget's command to the selected connections. Modbus writes can also address a local slave table.
    // `sent` collects the frames the links accepted, for a status line.
    bool send(const CommandResult &result, QList<QByteArray> *sent = nullptr);
    void sendMomentaryRelease(const CommandResult &release);
    // Called at shutdown, before connection cards retire their sessions.
    void flushPendingWrites();
    // User actions enter here. Confirmation holds the command until the operator accepts.
    void requestSend(HmiWidget *sender, const CommandResult &result, bool confirm, bool showDetails,
                     const QString &mode, std::function<void()> onSent, int intervalMs, CommandReader readInputs);
    std::optional<DataRoute> resolveCommandRoute(const EncodedCommand &command, QString *error) const;
    QString commandTargetText(EncodedCommand::Kind kind, const DataRoute &route) const;

    // A control without an explicitly routed command can write through its Modbus binding to a local slave.
    void writeModbusSlaves(const HmiWidget *widget, double value, bool sendsCommand);

    // What the Modbus poller reads: every Modbus binding, visible while its widget is on screen (not on a
    // tab page in the background), then the curves charts registered.
    QList<ModbusNeed> modbusNeeds() const;
    void modbusReadFailed(const Link &link, const QString &endpoint, const ModbusBlock &block, int fallbackSlave);
    static bool matchesModbusRead(const BindingEntry &binding, const DataSource &source, const Link &link,
                                  const QString &endpoint, const ModbusBlock &block, int fallbackSlave);
    // A chart's Modbus curves; an empty list removes them.
    void setCurveNeeds(const QObject *chart, const QList<ModbusNeed> &needs);

    // Milliseconds on a steady clock, which polling schedules by; tests replace it to step time by hand.
    qint64 now() const { return m_clock ? m_clock() : m_steady.elapsed(); }
    void setClock(std::function<qint64()> clock) { m_clock = std::move(clock); }
    void notify(const QString &title, const QString &content, const QString &type = NotifyType::Info,
                int durationMs = 2000);

  signals:
    void activeChanged(bool active);
    void s7Sample(const fhmi::S7::Sample &sample);
    void opcuaSample(const fhmi::OpcUa::Sample &sample);
    void sessionSampleReceived(const fhmi::PointSample &sample);
    void modbusReadUnavailable(const fhmi::Link &link, const QString &endpoint, const fhmi::ModbusBlock &block,
                               int fallbackSlave);
    void bitProfilesChanged();
    void receivePointRequested(const QJsonObject &binding, const QString &name);
    void notificationRequested(const QString &title, const QString &content, const QString &type, int durationMs);
    void writeIsolated(const QString &target, const QString &summary);
    void operationPerformed(const QString &actor, const QString &target, const QString &summary);

  private:
    struct CommandTargets
    {
        QList<SendTarget> links;
        QList<QPointer<ModbusSlave>> slaves;
        quint64 s7Session = 0;
        quint64 opcuaSession = 0;
        QString sessionProtocol;
        quint64 sessionToken = 0;

        qsizetype size() const
        {
            return links.size() + slaves.size() + (s7Session ? 1 : 0) + (opcuaSession ? 1 : 0) +
                   (sessionToken ? 1 : 0);
        }
        bool operator==(const CommandTargets &other) const;
    };
    CommandTargets commandTargets(const EncodedCommand &command) const;
    QJsonArray activeModbusCards() const;
    QStringList commandTargetLabels(const EncodedCommand &command, const CommandTargets &targets) const;
    bool sendResolved(const EncodedCommand &command, const CommandTargets &targets, QList<QByteArray> *sent = nullptr,
                      QString *errorOut = nullptr);
    bool interceptWriteIfIsolated(const EncodedCommand &command, const CommandTargets &targets,
                                  const QString &mode = {});
    void tryLoopbackIsolatedWrite(const EncodedCommand &command);
    bool dispatch(const CommandResult &result, QList<QByteArray> *sent, bool trackPendingWrite,
                  QString *errorOut = nullptr);
    bool hasPendingWrites();
    bool writeDataPointInternal(const QString &pointName, const QVariant &value, QString *error,
                                const QString &actorLabel, WriteActor actorKind, bool isCleanup = false);

    using ReplyChannel = QPair<Link *, QString>;
    struct WriteTransaction
    {
        QString operationId;
        QString actorRole;
        QString actorSource;
        QString actionKind;
        QString target;
        QString oldValue;
        QString newValue;
        quint64 sendSession = 0;
        bool active = false;
    };
    QString currentActorRole() const;
    static AccessRole widgetRequiredRole(const HmiWidget *widget);
    QString linkedWritePointName(const HmiWidget *widget) const;
    QString currentPointValueText(const QString &pointName) const;
    WriteTransaction makeCommandTransaction(const EncodedCommand &command, const CommandTargets &targets,
                                            const QString &mode = {}) const;
    void recordAudit(const WriteTransaction &tx, WriteOutcome outcome, const QString &detail = {});
    void settlePendingProtocolAudits(QHash<QString, QList<WriteTransaction>> &pendingMap, const QString &id,
                                     const QString &reason);
    void settleAllPendingProtocolAudits(const QString &reason);

    struct ReplyWait
    {
        SendTarget target;
        QString commandEncoding;
        CommandEncoder::ReplyExpectation expectation;
        QByteArray buffer;
        CommandEncoder::ReplyMatch match = CommandEncoder::ReplyMatch::Pending;
        QTimer *timer = nullptr;
        std::optional<CanId> sentCanId;
        bool udsExtended = false;
        WriteTransaction auditTx;
    };
    using ReplyWaits = QHash<ReplyChannel, ReplyWait>;
    static ReplyChannel replyChannel(const SendTarget &target);
    bool replyChannelsAvailable(const QList<SendTarget> &targets);
    bool sendAwaitingReply(const EncodedCommand &command, const CommandTargets &targets,
                           const CommandEncoder::ReplyExpectation &expectation);
    void onReplyBytes(const QByteArray &bytes, const DataSource &source);
    void onReplyCanFrame(const CanFrame &frame, const DataSource &source);
    void finishReplyWait(ReplyWaits::iterator wait);
    ReplyWaits::iterator removeReplyWait(ReplyWaits::iterator wait);
    void pruneReplyWaits(Link *closedLink = nullptr, const QString &endpoint = {});
    void clearReplyWaits();

    void onUnit(const QByteArray &bytes, const Message &message, const DataSource &source);
    void applyParsedBinding(const BindingEntry &binding, const Message &message, const DataSource &source);
    void applyMessage(const Message &message, const DataSource &source, bool includeProjectPoints = true);
    void applyRaw(const QByteArray &bytes, const DataSource &source, bool evaluateSamples);
    void onCanFrame(const CanFrame &frame, const Message &message, const DataSource &source);
    void push(const BindingEntry &binding, const QVariant &raw, const DataSource &source = {});
    void applyWidgetSample(const BindingEntry &binding, const DataPointSample &sample);
    bool isWidgetPollingActive(const HmiWidget *widget) const;
    void deliverExternalTimerSample(HmiWidget *widget, const BindingEntry &binding, const QVariant &rawValue,
                                    DataQuality quality, const DataSource &source, quint64 sessionOverride = 0);
    void flushDeferredExternalTimerSamples();
    void settlePendingTimerAction(const QString &operationId, bool success, const QString &error);
    void armTimers();
    void disarmTimers();
    void updateTimerSchedulerState();
    struct MultiPointWidget
    {
        QString widgetId;
        QString typeName;
        QStringList points;
    };
    void refreshMultiPointWidget(const MultiPointWidget &entry);
    void refreshMultiPointWidgets(const Message *changed = nullptr);
    int resolveBindingDisplayBits(const BindingEntry &binding) const;
    void indexBinding(size_t idx);
    void rebuildBindingIndices();

    AutomationEngine *m_automation = nullptr;
    bool m_stoppingAutomation = false;
    ProjectData *m_data = nullptr;
    QTimer *m_alarmSound = nullptr;
    CommHub *m_hub = nullptr;
    PeriodicSender *m_periodic = nullptr;
    S7Client *m_s7 = nullptr;
    QTimer *m_s7Timer = nullptr;
    QHash<const QObject *, QList<S7::Need>> m_s7Curves;
    OpcUaClient *m_opcua = nullptr;
    QTimer *m_opcuaTimer = nullptr;
    QHash<const QObject *, QList<OpcUa::Need>> m_opcuaCurves;
    McClient *m_mc = nullptr;
    ScpiClient *m_scpi = nullptr;
    AdsClient *m_ads = nullptr;
    ProviderHost *m_providerHost = nullptr;
    QHash<QString, IPointSession *> m_pointSessions;
    QTimer *m_sessionTimer = nullptr;
    QHash<QString, QHash<const QObject *, QList<PointNeed>>> m_sessionCurves;
    ModbusPoller *m_poller = nullptr;
    CommDiagnostics *m_diagnostics = nullptr;
    PointSimulator *m_simulator = nullptr;
    DataRecorder *m_recorder = nullptr;
    FaultRecorder *m_faultRecorder = nullptr;
    RecipeManager *m_recipeManager = nullptr;
    TestSequencer *m_testSequencer = nullptr;
    AccessController *m_accessControl = nullptr;
    AuditStore *m_auditStore = nullptr;
    RuntimePolicy m_runtimePolicy;
    RuntimeMode m_runtimeMode = RuntimeMode::Normal;
    std::unique_ptr<QTemporaryDir> m_selfCheckAuditDir;
    QString m_deploymentDir;
    bool m_configuringPolicy = false;
    AccessRole m_lastLoggedRole = AccessRole::Operator;
    WriteTransaction m_activeWriteTx;
    QHash<QString, QList<WriteTransaction>> m_pendingS7Audits;
    QHash<QString, QList<WriteTransaction>> m_pendingOpcUaAudits;
    QHash<QString, QList<WriteTransaction>> m_pendingSessionAudits;
    struct PendingTimerAction
    {
        QPointer<TimerWidget> timer;
        quint64 runId = 0;
    };
    QHash<QString, PendingTimerAction> m_pendingTimerActions;
    QString m_lastWriteOperationId;
    bool m_lastWriteWasAsync = false;
    quint64 m_asyncOpSeq = 0;
    struct DeferredTimerSample
    {
        QPointer<HmiWidget> widget;
        BindingEntry binding;
        QVariant rawValue;
        DataQuality quality = DataQuality::Invalid;
        DataSource source;
        quint64 sessionOverride = 0;
    };
    bool m_deferExternalTimerSamples = false;
    QList<DeferredTimerSample> m_deferredExternalTimerSamples;
    QString m_currentParameterActor;
    qint64 m_lastIsolationToastMs = -10000;
    QTimer *m_writeDrainTimer = nullptr;
    QList<SendTarget> m_pendingLinks;
    QHash<QString, quint64> m_pendingS7Sessions;
    QHash<QString, quint64> m_pendingOpcUaSessions;
    QHash<QString, quint64> m_pendingSessionWrites;
    QPointer<AppDialog> m_sendConfirmation;
    AccessRole m_sendConfirmationRequiredRole = AccessRole::Operator;
    ReplyWaits m_replyWaits;
    QHash<QString, QPointer<HmiWidget>> m_widgets;
    QString m_projectPreferencesGroup;
    QString m_projectBaseDir;
    QJsonArray m_connectionCards;
    QJsonObject m_projectLogic;
    QString m_projectParser = QStringLiteral("line");
    QHash<QString, RoutedSample> m_widgetSamples;
    std::vector<BindingEntry> m_bindings;
    QList<MultiPointWidget> m_multiPointWidgets;
    QHash<quint64, QList<size_t>> m_canBindings; // CanId::key() -> the CAN信号 bindings' indices in m_bindings
    QHash<QString, QList<size_t>> m_dataPointBindings;
    QHash<QString, QList<size_t>> m_s7Bindings;
    QHash<QString, QList<size_t>> m_opcuaBindings;
    QHash<QString, QList<size_t>> m_sessionBindings;
    QList<size_t> m_parsedProjectBindings;
    QList<QPair<const QObject *, QList<ModbusNeed>>> m_curveNeeds; // in the order charts registered
    bool m_active = false;
    bool m_lastWriteIsolated = false;
    QTimer *m_timerScheduler = nullptr;
    QList<QPointer<TimerWidget>> m_timers;
    QJsonObject m_bitProfiles;
    QJsonObject m_frameTemplates;
    mutable QHash<QString, std::shared_ptr<const CanSignalSet>> m_canSignalSets;
    QElapsedTimer m_steady;
    std::function<qint64()> m_clock;
};

} // namespace fhmi
