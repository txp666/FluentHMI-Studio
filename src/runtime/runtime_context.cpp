#include "runtime/runtime_context.h"
#include "runtime/widgets/industrial_widget.h"
#include "core/can_channels.h"
#include "core/can_frame.h"
#include "core/dbc.h"
#include "core/frame_templates.h"
#include "core/i18n.h"
#include "core/industrial_catalog.h"
#include "core/project_logic.h"
#include "core/protocol_parser.h"

#include "comm/can/can_link.h"
#include "comm/modbus_slave.h"
#include "runtime/access_control.h"
#include "runtime/app_dialog.h"
#include "runtime/audit_store.h"
#include "runtime/automation_engine.h"
#include "runtime/comm_diagnostics.h"
#include "runtime/data_recorder.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/fault_recorder.h"
#include "runtime/hmi_widget.h"
#include "runtime/modbus_poller.h"
#include "runtime/periodic_sender.h"
#include "runtime/point_simulator.h"
#include "runtime/recipe_manager.h"
#include "runtime/test_sequencer.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/basic_widgets.h"
#include "runtime/widgets/timer_widget.h"
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QFileInfo>
#include <QtCore/QMetaMethod>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
#include <QtWidgets/QApplication>
#include <QtWidgets/QGraphicsProxyWidget>
#include <QtWidgets/QGraphicsView>

#include <algorithm>

namespace fhmi {

namespace {

int hexFormatFieldBits(const LinkParser::Format &format, const QString &key)
{
    if (key.isEmpty())
        return 0;
    if (format.type == QLatin1String("hex")) {
        if (const auto cfg = hexFrameConfig(format.settings)) {
            for (const auto &field : cfg->fields) {
                if (field.name == key)
                    return integerDataTypeBits(field.type);
            }
        }
        return 0;
    }
    if (format.type == LinkParser::HexGroup) {
        if (const auto variants = hexFrameVariants(format.settings)) {
            int matchedBits = 0;
            for (const auto &variant : *variants) {
                for (const auto &field : variant.frame.fields) {
                    const bool matches = hexTemplateFieldKey(variant.id, field.name) == key ||
                                         (variant.unqualifiedFields.contains(key) && field.name == key);
                    if (!matches)
                        continue;
                    const int bits = integerDataTypeBits(field.type);
                    if (bits <= 0 || (matchedBits != 0 && matchedBits != bits))
                        return 0;
                    matchedBits = bits;
                }
            }
            return matchedBits;
        }
    }
    return 0;
}

QString commandSummary(const EncodedCommand &command, const QString &mode)
{
    const auto tr = [](const char *source) { return QCoreApplication::translate("fhmi", source); };
    switch (command.kind) {
    case EncodedCommand::Kind::Bytes:
        if (!command.frames.isEmpty())
            return tr("HEX · %1 帧 · %2 字节").arg(command.frames.size()).arg(command.bytes.size());
        return tr("%1 · %2 字节").arg(translated(mode)).arg(command.bytes.size());
    case EncodedCommand::Kind::Can:
        return tr("CAN 报文 %1").arg(command.can.target);
    case EncodedCommand::Kind::CanFrame:
        return tr("CAN 报文 %1 · %2 字节")
            .arg(Can::idText(command.frame.id, command.frame.extended)).arg(command.frame.data.size());
    case EncodedCommand::Kind::Modbus:
    case EncodedCommand::Kind::S7:
    case EncodedCommand::Kind::OpcUa:
    case EncodedCommand::Kind::Mc:
    case EncodedCommand::Kind::Scpi:
    case EncodedCommand::Kind::Plugin:
    case EncodedCommand::Kind::Ads:
        return CommandEncoder::describe(command, mode).simplified();
    }
    return {};
}

QString commandDetails(const EncodedCommand &command, const QString &mode, const QStringList &labels,
                       const QList<SendTarget> &targets, bool periodic)
{
    const auto tr = [](const char *source) { return QCoreApplication::translate("fhmi", source); };
    QStringList details;
    if (command.kind != EncodedCommand::Kind::Can) {
        details.append(tr("发送目标\n%1\n\n发送内容\n%2")
                           .arg(labels.join(u'\n'), CommandEncoder::describe(command, mode)));
    } else {
        for (const auto &target : targets) {
            auto *link = static_cast<CanLink *>(target.link.data());
            QString error;
            const auto payload = link->prepare(command.can, &error);
            QString content = error;
            if (payload) {
                content = Can::frameLine(payload->frame);
                if (!payload->signalMask.isEmpty())
                    content += u'\n' + CommandEncoder::describe(command, mode);
                if (!periodic && payload->periodMs > 0)
                    content += u'\n' + tr("循环周期 %1 ms").arg(payload->periodMs);
            }
            details.append(tr("发送目标\n%1\n\n发送内容\n%2").arg(target.label(), content));
        }
    }
    if (!command.inputValues.isEmpty())
        details.append(tr("输入值\n%1").arg(CommandEncoder::inputValuesText(command, true)));
    if (!command.framingNotice.isEmpty())
        details.append(command.framingNotice);
    return details.join(QStringLiteral("\n\n"));
}

QWidget *commandDialogHost(HmiWidget *sender) { return visibleWindow(sender); }

QString s7BindingKey(const QString &sourceCardId, const QString &canonical, const QString &typeName)
{
    return sourceCardId + QLatin1Char('|') + canonical + QLatin1Char('|') + typeName;
}

QString opcuaBindingKey(const QString &sourceCardId, const QString &canonicalNodeId)
{
    return sourceCardId + QLatin1Char('|') + canonicalNodeId;
}

QString sessionAuditKey(const QString &protocolId, const QString &connectionId)
{
    return protocolId + QLatin1Char('|') + connectionId;
}

QString protocolIdForCommandKind(EncodedCommand::Kind kind)
{
    switch (kind) {
    case EncodedCommand::Kind::Mc: return QStringLiteral("mc");
    case EncodedCommand::Kind::Scpi: return QStringLiteral("scpi");
    case EncodedCommand::Kind::Plugin: return QStringLiteral("plugin");
    case EncodedCommand::Kind::Ads: return QStringLiteral("ads");
    default: return {};
    }
}

QString protocolDisplayTitle(const QString &protocolId)
{
    if (protocolId == QLatin1String("mc"))
        return QCoreApplication::translate("fhmi", "三菱 MC 写入");
    if (protocolId == QLatin1String("scpi"))
        return QCoreApplication::translate("fhmi", "SCPI 写入");
    if (protocolId == QLatin1String("plugin"))
        return QCoreApplication::translate("fhmi", "协议插件写入");
    if (protocolId == QLatin1String("ads"))
        return QCoreApplication::translate("fhmi", "倍福 ADS 写入");
    return protocolId;
}

QString bindingSessionKey(const BindingEntry &binding)
{
    if (binding.mc)
        return pointSessionMatchKey(u"mc", binding.sourceCardId, binding.mc->sampleAddress(), binding.mc->dataType);
    if (binding.scpi)
        return pointSessionMatchKey(u"scpi", binding.sourceCardId, binding.scpi->sampleAddress(), binding.scpi->dataType);
    if (binding.plugin)
        return pointSessionMatchKey(u"plugin", binding.sourceCardId, binding.plugin->address, binding.plugin->dataType);
    if (binding.ads)
        return pointSessionMatchKey(u"ads", binding.sourceCardId, binding.ads->sampleAddress(), binding.ads->dataType);
    return {};
}

DataQuality mapPointSampleQuality(const QString &quality)
{
    if (quality == QLatin1String("good"))
        return DataQuality::Current;
    if (quality == QLatin1String("invalid"))
        return DataQuality::Invalid;
    if (quality == QLatin1String("config_error"))
        return DataQuality::ConfigurationError;
    return DataQuality::Old;
}

QString widgetActionSummary(const HmiWidget *widget, const QString &fallback)
{
    if (!widget) {
        return fallback;
    }
    const auto props = widget->properties();
    QString caption;
    if (widget->typeName() == QLatin1String("PushButton")) {
        caption = props.value(QStringLiteral("text")).toString().trimmed();
    } else if (widget->typeName() == QLatin1String("ToggleSwitch")) {
        caption = props.value(QStringLiteral("label")).toString().trimmed();
    } else {
        caption = props.value(QStringLiteral("title")).toString().trimmed();
    }
    if (caption.isEmpty()) {
        caption = widget->property("fhmiWidgetId").toString().trimmed();
    }
    if (!caption.isEmpty() && !fallback.isEmpty()) {
        return caption + QStringLiteral(" · ") + fallback;
    }
    return !caption.isEmpty() ? caption : (!fallback.isEmpty() ? fallback : widget->typeName());
}

} // namespace

RuntimeContext::RuntimeContext(QObject *parent) : QObject(parent), m_hub(new CommHub(this))
{
    m_periodic = new PeriodicSender(m_hub, this);
    connect(m_periodic, &PeriodicSender::failed, this,
            [this](const QString &error) { notify(tr("周期发送"), error, NotifyType::Warning); });
    m_data = new ProjectData(this);
    m_alarmSound = new QTimer(this);
    m_alarmSound->setInterval(5000);
    connect(m_alarmSound, &QTimer::timeout, this, [this] {
        if (m_active && !isSelfCheck() && m_data->audible())
            QApplication::beep();
    });
    connect(m_data, &ProjectData::storageError, this,
            [this](const QString &error) { notify(tr("报警历史"), error, NotifyType::Error); });
    connect(m_data, &ProjectData::valuesChanged, this, [this](const Message &values) {
        for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
            const auto boundIt = m_dataPointBindings.constFind(it.key());
            if (boundIt == m_dataPointBindings.constEnd())
                continue;
            const auto sample = m_data->sample(it.key());
            const bool fault = sample.quality != DataQuality::Current && sample.quality != DataQuality::Waiting;
            const QString problemText = fault ? dataQualityText(sample.quality) : QString();
            for (const size_t idx : *boundIt) {
                const auto &binding = m_bindings[idx];
                const auto widget = m_widgets.value(binding.widgetId);
                if (widget && widget->typeName() == QLatin1String("Timer")) {
                    applyWidgetSample(binding, sample);
                    continue;
                }
                if (widget) {
                    widget->setBindingProblem(problemText, sample.detail);
                    if (fault)
                        widget->setBindingStatus(HmiWidget::BindingStatus::Stale);
                }
                push(binding, it.value());
            }
        }
        refreshMultiPointWidgets(&values);
    });
    connect(m_data, &ProjectData::alarmRaised, this, [this](const AlarmState &alarm) {
        notify(tr("%1 级报警 · %2").arg(alarm.level).arg(alarm.id), alarm.text,
               alarm.level >= 3 ? NotifyType::Error : NotifyType::Warning, 5000);
        if (!isSelfCheck() && m_alarmSound->property("enabled").toBool() && m_data->audible())
            QApplication::beep();
    });
    m_automation = new AutomationEngine(this);
    m_timerScheduler = new QTimer(this);
    m_timerScheduler->setInterval(100);
    connect(m_timerScheduler, &QTimer::timeout, this, &RuntimeContext::tickTimers);
    m_poller = new ModbusPoller(this);
    m_writeDrainTimer = new QTimer(this);
    m_writeDrainTimer->setInterval(10);
    connect(m_writeDrainTimer, &QTimer::timeout, this, [this] {
        if (!hasPendingWrites())
            m_writeDrainTimer->stop();
    });
    m_s7 = new S7Client(this);
    m_opcua = new OpcUaClient(this);
    m_mc = new McClient(this);
    m_scpi = new ScpiClient(this);
    m_ads = new AdsClient(this);
    m_providerHost = new ProviderHost(this);
    m_pointSessions.insert(m_mc->protocolId(), m_mc);
    m_pointSessions.insert(m_scpi->protocolId(), m_scpi);
    m_pointSessions.insert(m_ads->protocolId(), m_ads);
    m_pointSessions.insert(m_providerHost->protocolId(), m_providerHost);
    m_diagnostics = new CommDiagnostics(m_hub, m_poller, m_s7, this, m_opcua);
    for (IPointSession *session : std::as_const(m_pointSessions))
        m_diagnostics->registerPointSession(session);
    m_simulator = new PointSimulator(m_data, this);
    connect(m_simulator, &PointSimulator::stateChanged, this, [this] {
        if (m_simulator->shouldIsolateHardwareWrites() && m_periodic->count() > 0)
            m_periodic->stopAll();
    });
    m_recorder = new DataRecorder(m_data, this);
    connect(m_recorder, &DataRecorder::errorOccurred, this,
            [this](const QString &error) { notify(tr("数据记录"), error, NotifyType::Error); });
    m_faultRecorder = new FaultRecorder(m_data, m_hub, this);
    connect(m_faultRecorder, &FaultRecorder::errorOccurred, this,
            [this](const QString &error) { notify(tr("故障录波"), error, NotifyType::Error); });
    connect(this, &RuntimeContext::operationPerformed, this,
            [this](const QString &actor, const QString &target, const QString &summary) {
                if (m_faultRecorder)
                    m_faultRecorder->recordOperation(actor, summary, target);
            });
    connect(m_data, &ProjectData::parameterWritten, this, [this](const QString &name, const QVariant &value) {
        const QString actor = m_currentParameterActor.isEmpty() ? tr("用户操作") : m_currentParameterActor;
        const QString text = value.typeId() == QMetaType::Bool
                                 ? (value.toBool() ? QStringLiteral("true") : QStringLiteral("false"))
                                 : dataPointCommandText(value);
        emit operationPerformed(actor, name, tr("设置参数 %1 = %2").arg(name, text));
    });
    m_recipeManager = new RecipeManager(m_data, this);
    m_recipeManager->setWriteHandler([this](const QString &pointName, const QVariant &value, QString *error) {
        return writeDataPointInternal(pointName, value, error, tr("参数配方"), WriteActor::Recipe);
    });
    m_recipeManager->setIsolationCheck([this]() {
        return isSelfCheck() || (m_simulator && m_simulator->shouldIsolateHardwareWrites());
    });
    m_testSequencer = new TestSequencer(this, this);
    m_accessControl = new AccessController(this);
    m_auditStore = new AuditStore(this);
    connect(m_auditStore, &AuditStore::storageError, this,
            [this](const QString &error) { notify(tr("审计日志"), error, NotifyType::Error); });
    connect(m_accessControl, &AccessController::loginFailed, this, [this](AccessRole attemptedRole, const QString &reason) {
        if (!m_auditStore) {
            return;
        }
        AuditLogEntry entry;
        entry.operationId = m_auditStore->nextOperationId();
        entry.actorRole = currentActorRole();
        entry.actorSource = QStringLiteral("Access");
        entry.actionKind = QStringLiteral("login_failed");
        entry.target = roleToId(attemptedRole);
        entry.outcome = WriteOutcome::Denied;
        entry.detail = reason;
        m_auditStore->record(entry);
    });
    connect(m_accessControl, &AccessController::roleChanged, this, [this](AccessRole role) {
        const AccessRole previous = m_lastLoggedRole;
        m_lastLoggedRole = role;
        if (m_sendConfirmation && m_accessControl && m_accessControl->isEnabled() &&
            !m_accessControl->isAuthorized(m_sendConfirmationRequiredRole)) {
            m_sendConfirmation->reject();
        }
        if (!m_configuringPolicy && m_auditStore) {
            AuditLogEntry entry;
            entry.operationId = m_auditStore->nextOperationId();
            entry.actorRole = roleToId(role);
            entry.actorSource = QStringLiteral("Access");
            entry.actionKind = QStringLiteral("role_change");
            entry.target = QStringLiteral("access_control");
            entry.oldValue = roleToId(previous);
            entry.newValue = roleToId(role);
            entry.outcome = WriteOutcome::Acknowledged;
            entry.detail = tr("角色切换：%1 -> %2").arg(roleDisplayName(previous), roleDisplayName(role));
            m_auditStore->record(entry);
        }
        if (m_accessControl && m_accessControl->isEnabled() && m_periodic) {
            const auto stopped = m_periodic->stopUnauthorizedTasks(role);
            for (const auto &task : stopped) {
                if (m_auditStore) {
                    AuditLogEntry stopEntry;
                    stopEntry.operationId = m_auditStore->nextOperationId();
                    stopEntry.actorRole = roleToId(role);
                    stopEntry.actorSource = QStringLiteral("Access");
                    stopEntry.actionKind = QStringLiteral("periodic_auto_stop");
                    stopEntry.target = task.title;
                    stopEntry.outcome = WriteOutcome::Acknowledged;
                    stopEntry.detail = tr("角色权限降级，自动停止周期任务");
                    m_auditStore->record(stopEntry);
                }
            }
        }
    });
    m_s7Timer = new QTimer(this);
    m_s7Timer->setInterval(100);
    connect(m_s7Timer,&QTimer::timeout,this,[this] {
        QList<S7::Need> needs;
        for(const auto &binding:m_bindings) {
            const auto widget=m_widgets.value(binding.widgetId);
            if (binding.s7 && (!binding.projectPoint.isEmpty() || isWidgetPollingActive(widget)))
                needs.append({binding.sourceCardId, *binding.s7});
        }
        for(const auto &curves:m_s7Curves) needs.append(curves);
        m_s7->setNeeds(needs);
    });
    connect(m_s7,&S7Client::sampleReceived,this,[this](const S7::Sample &sample) {
        if(!m_active)return;
        const auto boundIt = m_s7Bindings.constFind(s7BindingKey(sample.sourceCardId, sample.address, sample.dataType));
        if (boundIt != m_s7Bindings.constEnd()) {
            for (const size_t idx : *boundIt) {
                const auto &binding = m_bindings[idx];
                if (!binding.projectPoint.isEmpty()) {
                    const DataSource source{sample.sourceCardId, 0, {}};
                    if (sample.quality == QLatin1String("good")) {
                        const auto value = binding.evaluateStrict(sample.value);
                        m_data->setSample(binding.projectPoint, value, source,
                                          value.isValid() ? DataQuality::Current : DataQuality::ConversionFailed,
                                          sample.timestamp, value.isValid() ? QString() : binding.expression);
                    } else {
                        m_data->setSample(binding.projectPoint, {}, source, DataQuality::Old, sample.timestamp);
                    }
                } else if (auto widget = m_widgets.value(binding.widgetId)) {
                    widget->setProperty("s7Quality",sample.quality);
                    widget->setProperty("s7Timestamp",sample.timestamp);
                    const DataSource source{sample.sourceCardId, m_s7->sendSession(sample.sourceCardId), sample.address};
                    if (sample.quality != QLatin1String("good")) {
                        if (widget->bindingStatus() == HmiWidget::BindingStatus::Live)
                            widget->setBindingStatus(HmiWidget::BindingStatus::Stale);
                        widget->setBindingProblem(dataQualityText(DataQuality::Old), sample.quality);
                        if (widget->typeName() == QLatin1String("Timer"))
                            deliverExternalTimerSample(widget, binding, {}, DataQuality::Old, source);
                    } else {
                        widget->setToolTip(QString());
                        push(binding, sample.value, source);
                    }
                }
            }
        }
        m_data->evaluate();
        emit s7Sample(sample);
    });
    connect(m_s7, &S7Client::statusChanged, this, [this](const QString &id, bool connected, const QString &message) {
        if (!connected) {
            settlePendingProtocolAudits(m_pendingS7Audits, id, tr("连接已断开，写入结果未知"));
            for (const auto &binding : m_bindings) {
                if (binding.s7 && binding.projectPoint.isEmpty() && binding.sourceCardId == id) {
                    if (auto widget = m_widgets.value(binding.widgetId);
                        widget && widget->typeName() == QLatin1String("Timer")) {
                        deliverExternalTimerSample(widget, binding, {}, DataQuality::Old, DataSource{id, 0, {}});
                    }
                }
            }
        }
        emit m_hub->linkInfo(message, DataSource{id, 0, {}});
    });
    connect(m_s7, &S7Client::errorOccurred, this, [this](const QString &id, const QString &message) {
        emit m_hub->linkError(message, DataSource{id, 0, {}});
    });
    connect(m_s7,&S7Client::writeFinished,this,[this](const QString &id,bool success,const QString &error) {
        QPointer<RuntimeContext> self(this);
        WriteTransaction tx;
        bool matched = false;
        const quint64 finishedSession = m_s7->sendSession(id);
        if (auto auditIt = m_pendingS7Audits.find(id); auditIt != m_pendingS7Audits.end() && !auditIt->isEmpty()) {
            while (!auditIt->isEmpty() && finishedSession != 0 && auditIt->first().sendSession != 0 &&
                   auditIt->first().sendSession < finishedSession) {
                const WriteTransaction staleTx = auditIt->takeFirst();
                recordAudit(staleTx, WriteOutcome::TimeoutUnknown, tr("连接已重建，写入结果未知"));
                settlePendingTimerAction(staleTx.operationId, false, tr("连接已重建，写入结果未知"));
                if (!self)
                    return;
                auditIt = m_pendingS7Audits.find(id);
                if (auditIt == m_pendingS7Audits.end())
                    break;
            }
            if (auditIt != m_pendingS7Audits.end() && !auditIt->isEmpty() && finishedSession != 0 &&
                auditIt->first().sendSession != 0 && auditIt->first().sendSession > finishedSession) {
                return;
            }
            if (auditIt != m_pendingS7Audits.end() && !auditIt->isEmpty() &&
                (finishedSession == 0 || auditIt->first().sendSession == 0 ||
                 auditIt->first().sendSession == finishedSession)) {
                tx = auditIt->takeFirst();
                matched = true;
            }
            if (auditIt != m_pendingS7Audits.end() && auditIt->isEmpty()) {
                m_pendingS7Audits.erase(auditIt);
            }
        }
        if (!matched) {
            tx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
            tx.actorRole = currentActorRole();
            tx.actorSource = QStringLiteral("UI");
            tx.actionKind = QStringLiteral("s7_write");
            tx.target = id;
            tx.active = true;
        }
        recordAudit(tx, success ? WriteOutcome::Acknowledged : WriteOutcome::Failed,
                    success ? tr("S7 写入已收到设备应答") : error);
        if (matched) {
            settlePendingTimerAction(tx.operationId, success, error);
            if (!self)
                return;
        }
        DataSource source;
        source.connectionId = id;
        if (success)
            emit m_hub->linkInfo(tr("S7 写入已收到设备应答"), source);
        else {
            emit m_hub->linkError(error, source);
            notify(tr("S7 写入"), error, NotifyType::Error);
        }
    });
    m_opcuaTimer = new QTimer(this);
    m_opcuaTimer->setInterval(100);
    connect(m_opcuaTimer, &QTimer::timeout, this, [this] {
        QList<OpcUa::Need> needs;
        for (const auto &binding : m_bindings) {
            const auto widget = m_widgets.value(binding.widgetId);
            if (binding.opcua && (!binding.projectPoint.isEmpty() || isWidgetPollingActive(widget)))
                needs.append(OpcUa::Need{binding.sourceCardId, *binding.opcua});
        }
        for (const auto &curves : m_opcuaCurves)
            needs.append(curves);
        m_opcua->setNeeds(needs);
    });
    connect(m_opcua, &OpcUaClient::sampleReceived, this, [this](const OpcUa::Sample &sample) {
        if (!m_active)
            return;
        const auto boundIt = m_opcuaBindings.constFind(opcuaBindingKey(sample.sourceCardId, sample.nodeId));
        if (boundIt != m_opcuaBindings.constEnd()) {
            for (const size_t idx : *boundIt) {
                const auto &binding = m_bindings[idx];
                if (!binding.projectPoint.isEmpty()) {
                    const DataSource source{sample.sourceCardId, 0, {}};
                    if (sample.quality == QLatin1String("good")) {
                        const auto value = binding.evaluateStrict(sample.value);
                        m_data->setSample(binding.projectPoint, value, source,
                                          value.isValid() ? DataQuality::Current : DataQuality::ConversionFailed,
                                          sample.timestamp, value.isValid() ? QString() : binding.expression);
                    } else {
                        m_data->setSample(binding.projectPoint, {}, source, DataQuality::Old, sample.timestamp);
                    }
                } else if (auto widget = m_widgets.value(binding.widgetId)) {
                    widget->setProperty("opcuaQuality", sample.quality);
                    widget->setProperty("opcuaTimestamp", sample.timestamp);
                    const DataSource source{sample.sourceCardId, m_opcua->sendSession(sample.sourceCardId), sample.nodeId};
                    if (sample.quality != QLatin1String("good")) {
                        if (widget->bindingStatus() == HmiWidget::BindingStatus::Live)
                            widget->setBindingStatus(HmiWidget::BindingStatus::Stale);
                        widget->setBindingProblem(dataQualityText(DataQuality::Old), sample.quality);
                        if (widget->typeName() == QLatin1String("Timer"))
                            deliverExternalTimerSample(widget, binding, {}, DataQuality::Old, source);
                    } else {
                        widget->setToolTip(QString());
                        push(binding, sample.value, source);
                    }
                }
            }
        }
        m_data->evaluate();
        emit opcuaSample(sample);
    });
    connect(m_opcua, &OpcUaClient::subscriptionLiveness, this,
            [this](const QString &id, const QStringList &nodeIds) {
                if (!m_active || nodeIds.isEmpty())
                    return;
                const DataSource source{id, 0, {}};
                const QDateTime now = QDateTime::currentDateTimeUtc();
                for (const QString &nodeId : nodeIds) {
                    const auto boundIt = m_opcuaBindings.constFind(opcuaBindingKey(id, nodeId));
                    if (boundIt == m_opcuaBindings.constEnd())
                        continue;
                    for (const size_t idx : *boundIt) {
                        const auto &binding = m_bindings[idx];
                        if (!binding.projectPoint.isEmpty())
                            m_data->refreshSampleFreshness(binding.projectPoint, source, now);
                    }
                }
            });
    connect(m_opcua, &OpcUaClient::statusChanged, this,
            [this](const QString &id, bool connected, const QString &message) {
                if (!connected) {
                    settlePendingProtocolAudits(m_pendingOpcUaAudits, id, tr("连接已断开，写入结果未知"));
                    for (const auto &binding : m_bindings) {
                        if (binding.opcua && binding.projectPoint.isEmpty() && binding.sourceCardId == id) {
                            if (auto widget = m_widgets.value(binding.widgetId);
                                widget && widget->typeName() == QLatin1String("Timer")) {
                                deliverExternalTimerSample(widget, binding, {}, DataQuality::Old, DataSource{id, 0, {}});
                            }
                        }
                    }
                }
                emit m_hub->linkInfo(message, DataSource{id, 0, {}});
            });
    connect(m_opcua, &OpcUaClient::errorOccurred, this, [this](const QString &id, const QString &message) {
        emit m_hub->linkError(message, DataSource{id, 0, {}});
    });
    connect(m_opcua, &OpcUaClient::writeFinished, this, [this](const QString &id, bool success, const QString &error) {
        QPointer<RuntimeContext> self(this);
        WriteTransaction tx;
        bool matched = false;
        const quint64 finishedSession = m_opcua->sendSession(id);
        if (auto auditIt = m_pendingOpcUaAudits.find(id);
            auditIt != m_pendingOpcUaAudits.end() && !auditIt->isEmpty()) {
            while (!auditIt->isEmpty() && finishedSession != 0 && auditIt->first().sendSession != 0 &&
                   auditIt->first().sendSession < finishedSession) {
                const WriteTransaction staleTx = auditIt->takeFirst();
                recordAudit(staleTx, WriteOutcome::TimeoutUnknown, tr("连接已重建，写入结果未知"));
                settlePendingTimerAction(staleTx.operationId, false, tr("连接已重建，写入结果未知"));
                if (!self)
                    return;
                auditIt = m_pendingOpcUaAudits.find(id);
                if (auditIt == m_pendingOpcUaAudits.end())
                    break;
            }
            if (auditIt != m_pendingOpcUaAudits.end() && !auditIt->isEmpty() && finishedSession != 0 &&
                auditIt->first().sendSession != 0 && auditIt->first().sendSession > finishedSession) {
                return;
            }
            if (auditIt != m_pendingOpcUaAudits.end() && !auditIt->isEmpty() &&
                (finishedSession == 0 || auditIt->first().sendSession == 0 ||
                 auditIt->first().sendSession == finishedSession)) {
                tx = auditIt->takeFirst();
                matched = true;
            }
            if (auditIt != m_pendingOpcUaAudits.end() && auditIt->isEmpty()) {
                m_pendingOpcUaAudits.erase(auditIt);
            }
        }
        if (!matched) {
            tx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
            tx.actorRole = currentActorRole();
            tx.actorSource = QStringLiteral("UI");
            tx.actionKind = QStringLiteral("opcua_write");
            tx.target = id;
            tx.active = true;
        }
        recordAudit(tx, success ? WriteOutcome::Acknowledged : WriteOutcome::Failed,
                    success ? tr("OPC UA 写入已收到设备应答") : error);
        if (matched) {
            settlePendingTimerAction(tx.operationId, success, error);
            if (!self)
                return;
        }
        DataSource source;
        source.connectionId = id;
        if (success)
            emit m_hub->linkInfo(tr("OPC UA 写入已收到设备应答"), source);
        else {
            emit m_hub->linkError(error, source);
            notify(tr("OPC UA 写入"), error, NotifyType::Error);
        }
    });
    m_sessionTimer = new QTimer(this);
    m_sessionTimer->setInterval(100);
    connect(m_sessionTimer, &QTimer::timeout, this, [this] {
        QHash<QString, QList<PointNeed>> needsByProto;
        for (const auto &binding : m_bindings) {
            const auto widget = m_widgets.value(binding.widgetId);
            const bool activeNeed = !binding.projectPoint.isEmpty() || isWidgetPollingActive(widget);
            if (!activeNeed)
                continue;
            if (binding.mc) {
                needsByProto[QStringLiteral("mc")].append(
                    PointNeed{QStringLiteral("mc"), binding.sourceCardId, binding.mc->address.canonical,
                              binding.mc->dataType, binding.mc->periodMs, Mc::pointJson(*binding.mc)});
            } else if (binding.scpi && binding.scpi->isReadable()) {
                needsByProto[QStringLiteral("scpi")].append(
                    PointNeed{QStringLiteral("scpi"), binding.sourceCardId, binding.scpi->command,
                              binding.scpi->dataType, binding.scpi->periodMs, Scpi::pointJson(*binding.scpi)});
            } else if (binding.plugin && binding.plugin->access != QLatin1String("W")) {
                needsByProto[QStringLiteral("plugin")].append(
                    PointNeed{QStringLiteral("plugin"), binding.sourceCardId, binding.plugin->address,
                              binding.plugin->dataType, binding.plugin->periodMs,
                              SidecarPlugin::pointJson(*binding.plugin)});
            } else if (binding.ads && binding.ads->isReadable()) {
                needsByProto[QStringLiteral("ads")].append(
                    PointNeed{QStringLiteral("ads"), binding.sourceCardId, binding.ads->address.canonical,
                              binding.ads->dataType, binding.ads->periodMs, Ads::pointJson(*binding.ads)});
            }
        }
        for (auto protoIt = m_sessionCurves.constBegin(); protoIt != m_sessionCurves.constEnd(); ++protoIt) {
            auto &targetList = needsByProto[protoIt.key()];
            for (const auto &curves : protoIt.value())
                targetList.append(curves);
        }
        for (auto it = m_pointSessions.constBegin(); it != m_pointSessions.constEnd(); ++it) {
            if (it.value())
                it.value()->setNeeds(needsByProto.value(it.key()));
        }
    });
    for (auto it = m_pointSessions.constBegin(); it != m_pointSessions.constEnd(); ++it) {
        const QString proto = it.key();
        IPointSession *session = it.value();
        connect(session, &IPointSession::samplesReceived, this, [this, session](const QList<PointSample> &samples) {
            if (!m_active || samples.isEmpty())
                return;
            for (const PointSample &sample : samples) {
                const DataQuality quality = mapPointSampleQuality(sample.quality);
                const auto boundIt = m_sessionBindings.constFind(sample.matchKey());
                if (boundIt != m_sessionBindings.constEnd()) {
                    for (const size_t idx : *boundIt) {
                        const auto &binding = m_bindings[idx];
                        if (!binding.projectPoint.isEmpty()) {
                            const DataSource source{sample.sourceCardId, 0, {}};
                            if (quality == DataQuality::Current) {
                                const auto value = binding.evaluateStrict(sample.value);
                                m_data->setSample(binding.projectPoint, value, source,
                                                  value.isValid() ? DataQuality::Current
                                                                  : DataQuality::ConversionFailed,
                                                  sample.timestamp, value.isValid() ? QString() : binding.expression);
                            } else {
                                m_data->setSample(binding.projectPoint, {}, source, quality, sample.timestamp,
                                                  sample.detail);
                            }
                        } else if (auto widget = m_widgets.value(binding.widgetId)) {
                            widget->setProperty("pointQuality", sample.quality);
                            widget->setProperty("pointTimestamp", sample.timestamp);
                            const DataSource source{sample.sourceCardId, session->sendSession(sample.sourceCardId),
                                                    sample.address};
                            if (quality != DataQuality::Current) {
                                if (quality == DataQuality::Invalid) {
                                    widget->setBindingStatus(HmiWidget::BindingStatus::Live);
                                    widget->setBindingProblem(dataQualityText(quality),
                                                              sample.detail.isEmpty() ? sample.quality : sample.detail);
                                    if (widget->typeName() == QLatin1String("Timer"))
                                        deliverExternalTimerSample(widget, binding, {}, quality, source);
                                    else
                                        widget->applyBoundValue({}, binding);
                                } else {
                                    if (widget->bindingStatus() == HmiWidget::BindingStatus::Live)
                                        widget->setBindingStatus(HmiWidget::BindingStatus::Stale);
                                    widget->setBindingProblem(dataQualityText(quality),
                                                              sample.detail.isEmpty() ? sample.quality : sample.detail);
                                    if (widget->typeName() == QLatin1String("Timer"))
                                        deliverExternalTimerSample(widget, binding, {}, quality, source);
                                }
                            } else {
                                widget->setToolTip(QString());
                                push(binding, sample.value, source);
                            }
                        }
                    }
                }
                emit sessionSampleReceived(sample);
            }
            m_data->evaluate();
        });
        connect(session, &IPointSession::statusChanged, this,
                [this, proto](const QString &id, bool connected, const QString &message) {
                    if (!connected) {
                        settlePendingProtocolAudits(m_pendingSessionAudits, sessionAuditKey(proto, id),
                                                    tr("连接已断开，写入结果未知"));
                        for (const auto &binding : m_bindings) {
                            const bool matchesProto =
                                (proto == QLatin1String("mc") && binding.mc) ||
                                (proto == QLatin1String("scpi") && binding.scpi) ||
                                (proto == QLatin1String("plugin") && binding.plugin) ||
                                (proto == QLatin1String("ads") && binding.ads);
                            if (matchesProto && binding.projectPoint.isEmpty() && binding.sourceCardId == id) {
                                if (auto widget = m_widgets.value(binding.widgetId);
                                    widget && widget->typeName() == QLatin1String("Timer")) {
                                    deliverExternalTimerSample(widget, binding, {}, DataQuality::Old, DataSource{id, 0, {}});
                                }
                            }
                        }
                    }
                    emit m_hub->linkInfo(message, DataSource{id, 0, {}});
                });
        connect(session, &IPointSession::errorOccurred, this, [this](const QString &id, const QString &message) {
            emit m_hub->linkError(message, DataSource{id, 0, {}});
        });
        connect(session, &IPointSession::writeFinished, this,
                [this, proto](const QString &id, quint64 finishedSession, bool success, const QString &error) {
                    QPointer<RuntimeContext> self(this);
                    const QString auditKey = sessionAuditKey(proto, id);
                    WriteTransaction tx;
                    bool matched = false;
                    if (auto auditIt = m_pendingSessionAudits.find(auditKey);
                        auditIt != m_pendingSessionAudits.end() && !auditIt->isEmpty()) {
                        while (!auditIt->isEmpty() && finishedSession != 0 && auditIt->first().sendSession != 0 &&
                               auditIt->first().sendSession < finishedSession) {
                            const WriteTransaction staleTx = auditIt->takeFirst();
                            recordAudit(staleTx, WriteOutcome::TimeoutUnknown, tr("连接已重建，写入结果未知"));
                            settlePendingTimerAction(staleTx.operationId, false, tr("连接已重建，写入结果未知"));
                            if (!self)
                                return;
                            auditIt = m_pendingSessionAudits.find(auditKey);
                            if (auditIt == m_pendingSessionAudits.end())
                                break;
                        }
                        if (auditIt != m_pendingSessionAudits.end() && !auditIt->isEmpty() && finishedSession != 0 &&
                            auditIt->first().sendSession != 0 && auditIt->first().sendSession > finishedSession) {
                            return;
                        }
                        if (auditIt != m_pendingSessionAudits.end() && !auditIt->isEmpty() &&
                            (finishedSession == 0 || auditIt->first().sendSession == 0 ||
                             auditIt->first().sendSession == finishedSession)) {
                            tx = auditIt->takeFirst();
                            matched = true;
                        }
                        if (auditIt != m_pendingSessionAudits.end() && auditIt->isEmpty())
                            m_pendingSessionAudits.erase(auditIt);
                    }
                    if (!matched) {
                        tx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
                        tx.actorRole = currentActorRole();
                        tx.actorSource = QStringLiteral("UI");
                        tx.actionKind = proto + QStringLiteral("_write");
                        tx.target = id;
                        tx.active = true;
                    }
                    const QString ackText = tr("%1已收到设备应答").arg(protocolDisplayTitle(proto));
                    recordAudit(tx, success ? WriteOutcome::Acknowledged : WriteOutcome::Failed,
                                success ? ackText : error);
                    if (matched) {
                        settlePendingTimerAction(tx.operationId, success, error);
                        if (!self)
                            return;
                    }
                    DataSource source;
                    source.connectionId = id;
                    if (success)
                        emit m_hub->linkInfo(ackText, source);
                    else {
                        emit m_hub->linkError(error, source);
                        notify(protocolDisplayTitle(proto), error, NotifyType::Error);
                    }
                });
    }
    m_steady.start();
    connect(m_hub, &CommHub::unitReceived, this, &RuntimeContext::onUnit);
    connect(m_hub, &CommHub::canFrameDecoded, this, &RuntimeContext::onCanFrame);
    connect(m_hub, &CommHub::wireReceived, this, &RuntimeContext::onReplyBytes);
    connect(m_hub, &CommHub::linksChanged, this, [this] { pruneReplyWaits(); });
    connect(m_hub, &CommHub::linkDisconnected, this, [this] { pruneReplyWaits(); });
    connect(m_hub, &CommHub::streamClosed, this, [this](const DataSource &source, Link *link) {
        pruneReplyWaits(link ? link : m_hub->sourceLink(source), source.endpoint);
        for (BindingEntry &binding : m_bindings) {
            binding.resetStream(source.stream);
            auto sample = m_widgetSamples.find(binding.widgetId);
            if (sample != m_widgetSamples.end() && sample->close(source.stream))
                applyWidgetSample(binding, sample->sample());
        }
        m_data->invalidateStream(source.stream);
        refreshMultiPointWidgets();
    });
}

void RuntimeContext::registerWidget(const QString &id, HmiWidget *widget)
{
    if (!id.isEmpty()) {
        widget->setProperty("fhmiWidgetId",id);
        m_widgets.insert(id, widget);
    }
}

HmiWidget *RuntimeContext::registeredWidget(const QString &id) const
{
    return m_widgets.value(id);
}

QList<HmiWidget *> RuntimeContext::registeredWidgets() const
{
    QList<HmiWidget *> out;
    out.reserve(m_widgets.size());
    for (auto it = m_widgets.constBegin(); it != m_widgets.constEnd(); ++it) {
        if (it.value())
            out.append(it.value().data());
    }
    return out;
}

QString RuntimeContext::widgetPreferencesGroup(const HmiWidget &widget) const
{
    const QString id = widget.property("fhmiWidgetId").toString();
    if (m_projectPreferencesGroup.isEmpty() || id.isEmpty())
        return {};
    return m_projectPreferencesGroup + u'/' + widget.typeName() + u'/' + QString::fromLatin1(id.toUtf8().toHex());
}

std::optional<CommandEncoder::InputValue> RuntimeContext::inputValue(const QString &id, bool forAutomation) const
{
    if (const auto name = pointNameForInput(id); !name.isEmpty()) {
        if (isLegacyPointInput(id)) {
            const auto widget = m_widgets.value(id);
            if (widget && widget->typeName() == QLatin1String("LineEdit"))
                return std::nullopt;
        }
        const auto sample = m_data->sample(name);
        if (sample.quality != DataQuality::Current)
            return std::nullopt;
        return CommandEncoder::InputValue{sample.value, name};
    }
    const auto widget = m_widgets.value(widgetIdForInput(id));
    if (!widget)
        return std::nullopt;
    std::optional<QVariant> value;
    if (forAutomation) {
        if (const auto *lineEdit = dynamic_cast<const LineEditWidget *>(widget.data())) {
            value = lineEdit->committedInputValue();
        } else {
            value = widget->inputValue();
        }
    } else {
        value = widget->inputValue();
    }
    if (!value)
        return std::nullopt;
    return CommandEncoder::InputValue{*value, widget->properties().value(QStringLiteral("title")).toString().trimmed()};
}

bool RuntimeContext::CommandTargets::operator==(const CommandTargets &other) const
{
    return links == other.links && slaves == other.slaves && s7Session == other.s7Session &&
           opcuaSession == other.opcuaSession && sessionProtocol == other.sessionProtocol &&
           sessionToken == other.sessionToken;
}

void RuntimeContext::indexBinding(size_t idx)
{
    if (idx >= m_bindings.size())
        return;
    const BindingEntry &binding = m_bindings[idx];
    if (binding.parseMode == ParseMode::CanSignal)
        m_canBindings[binding.canId.key()].append(idx);
    if (binding.parseMode == ParseMode::DataPoint && !binding.key.isEmpty())
        m_dataPointBindings[binding.key].append(idx);
    if (binding.s7)
        m_s7Bindings[s7BindingKey(binding.sourceCardId, binding.s7->address.canonical, binding.s7->type.name)].append(
            idx);
    if (binding.opcua)
        m_opcuaBindings[opcuaBindingKey(binding.sourceCardId, binding.opcua->nodeId.canonical)].append(idx);
    if (const QString sk = bindingSessionKey(binding); !sk.isEmpty())
        m_sessionBindings[sk].append(idx);
    if (!binding.projectPoint.isEmpty() && binding.usesParsedData())
        m_parsedProjectBindings.append(idx);
}

void RuntimeContext::rebuildBindingIndices()
{
    m_canBindings.clear();
    m_dataPointBindings.clear();
    m_s7Bindings.clear();
    m_opcuaBindings.clear();
    m_sessionBindings.clear();
    m_parsedProjectBindings.clear();
    for (size_t i = 0; i < m_bindings.size(); ++i)
        indexBinding(i);
}

void RuntimeContext::addBinding(BindingEntry binding)
{
    if (auto widget = m_widgets.value(binding.widgetId))
        widget->setBindingStatus(HmiWidget::BindingStatus::Waiting);
    QString error;
    if (!resolveBindingSource(binding, &error)) {
        if (!binding.projectPoint.isEmpty())
            m_data->setProblem(binding.projectPoint, DataQuality::ConfigurationError, error);
        else if (auto widget = m_widgets.value(binding.widgetId))
            widget->setBindingProblem(tr("请选择来源连接"), error);
        return;
    }
    if (binding.parseMode == ParseMode::DataPoint && binding.typeName == u"NumericDisplay")
        binding.pointDecimals = dataPointDecimals(findDataPoint(m_projectLogic, binding.key));
    binding.displayBits = resolveBindingDisplayBits(binding);
    const size_t idx = m_bindings.size();
    m_bindings.push_back(std::move(binding));
    indexBinding(idx);
}

void RuntimeContext::addMultiPointWidget(const QString &widgetId, HmiWidget *widget)
{
    if (!widget || widgetId.isEmpty())
        return;
    const QString type = widget->typeName();
    const auto props = widget->properties();
    QStringList points;
    if (type == QLatin1String("DcPowerSupply")) {
        for (const auto *key : {"voltagePoint", "currentPoint", "modePoint"}) {
            const QString name = props.value(QLatin1String(key)).toString();
            if (!name.isEmpty())
                points.append(name);
        }
    } else if (type == QLatin1String("BmsCellMatrix")) {
        for (const auto &entry : props.value(QStringLiteral("cellPoints")).toArray()) {
            const QString name = entry.toString();
            if (!name.isEmpty())
                points.append(name);
        }
    }
    widget->setBindingStatus(HmiWidget::BindingStatus::Waiting);
    m_multiPointWidgets.append({widgetId, type, points});
}

void RuntimeContext::refreshMultiPointWidget(const MultiPointWidget &entry)
{
    auto *industrial = dynamic_cast<IndustrialWidget *>(m_widgets.value(entry.widgetId).data());
    if (!industrial)
        return;
    const auto props = industrial->properties();
    if (entry.typeName == QLatin1String("DcPowerSupply")) {
        const QString vName = props.value(QStringLiteral("voltagePoint")).toString();
        const QString cName = props.value(QStringLiteral("currentPoint")).toString();
        const QString mName = props.value(QStringLiteral("modePoint")).toString();
        if (vName.isEmpty() || cName.isEmpty())
            return;
        const auto vSample = m_data->sample(vName);
        const auto cSample = m_data->sample(cName);
        const auto mSample = mName.isEmpty() ? std::nullopt : std::optional<DataPointSample>(m_data->sample(mName));
        industrial->applyPointSupply(vSample, cSample, mSample);
    } else if (entry.typeName == QLatin1String("BmsCellMatrix")) {
        QList<DataPointSample> samples;
        const auto cells = props.value(QStringLiteral("cellPoints")).toArray();
        samples.reserve(cells.size());
        for (const auto &cell : cells) {
            const QString name = cell.toString();
            if (!name.isEmpty())
                samples.append(m_data->sample(name));
        }
        industrial->applyPointCells(samples);
    }
}

void RuntimeContext::refreshMultiPointWidgets(const Message *changed)
{
    for (const auto &entry : std::as_const(m_multiPointWidgets)) {
        if (changed) {
            const bool touches = std::any_of(entry.points.cbegin(), entry.points.cend(),
                                             [&](const QString &name) { return changed->contains(name); });
            if (!touches)
                continue;
        }
        refreshMultiPointWidget(entry);
    }
}

int RuntimeContext::resolveBindingDisplayBits(const BindingEntry &binding) const
{
    if (!binding.expression.trimmed().isEmpty())
        return 0;
    if (const int direct = binding.intrinsicBitWidth(); direct > 0)
        return direct;
    if (binding.parseMode == ParseMode::DataPoint) {
        const auto point = findDataPoint(m_projectLogic, binding.key);
        if (!isDeviceDataPoint(point))
            return 0;
        auto source = BindingEntry::fromWidget({{QStringLiteral("type"), QStringLiteral("NumericDisplay")},
                                                {QStringLiteral("binding"), point.value(QStringLiteral("binding"))}});
        if (!source || source->parseMode == ParseMode::DataPoint || !resolveBindingSource(*source))
            return 0;
        return resolveBindingDisplayBits(*source);
    }
    if (binding.sourceCardId.isEmpty() || binding.sourceCardId.startsWith(QLatin1Char('*')))
        return 0;
    QJsonObject cardProps;
    bool foundCard = false;
    for (const auto &entry : m_connectionCards) {
        const auto card = entry.toObject();
        if (card.value(QStringLiteral("id")).toString() == binding.sourceCardId) {
            cardProps = card.value(QStringLiteral("properties")).toObject();
            foundCard = true;
            break;
        }
    }
    if (!foundCard)
        return 0;
    if (binding.parseMode == ParseMode::KeyValue) {
        const auto serial = m_hub->projectSerial();
        LinkParser::Format projectDefault{serial.value(QStringLiteral("parser")).toString(QStringLiteral("line")),
                                          serial.value(QStringLiteral("parserConfig")).toObject()};
        if (const auto entry = FrameTemplates::find(m_frameTemplates, serial.value(FrameTemplates::ReceiveId).toString()))
            projectDefault = entry->format;
        const auto format = FrameTemplates::linkFormat(
            m_frameTemplates, FrameTemplates::receiveIds(cardProps),
            cardProps.value(QStringLiteral("defaultParser")).toString(),
            cardProps.value(QStringLiteral("parserConfig")).toObject(), projectDefault);
        return hexFormatFieldBits(format, binding.key);
    }
    if (binding.parseMode == ParseMode::CanField) {
        const QString cacheKey = binding.sourceCardId + QLatin1Char('\n') + binding.sourceEndpoint;
        auto it = m_canSignalSets.constFind(cacheKey);
        if (it == m_canSignalSets.cend()) {
            QString dbcPath = cardProps.value(QStringLiteral("dbcFile")).toString().trimmed();
            if (!binding.sourceEndpoint.isEmpty()) {
                for (const auto &channel : configuredCanChannels(cardProps)) {
                    if (channel.id == binding.sourceEndpoint) {
                        dbcPath = effectiveCanChannelDbc(cardProps, channel).trimmed();
                        break;
                    }
                }
            }
            if (!dbcPath.isEmpty() && QDir::isRelativePath(dbcPath) && !m_projectBaseDir.isEmpty())
                dbcPath = QDir(m_projectBaseDir).absoluteFilePath(dbcPath);
            std::shared_ptr<const CanDatabase> dbc;
            if (!dbcPath.isEmpty()) {
                if (auto loaded = Dbc::load(dbcPath))
                    dbc = std::make_shared<const CanDatabase>(std::move(*loaded));
            }
            std::shared_ptr<const CanSignalSet> set;
            if (auto built = CanSignalSet::build(dbc, cardProps.value(QStringLiteral("canSignals")).toString()))
                set = std::make_shared<const CanSignalSet>(std::move(*built));
            it = m_canSignalSets.insert(cacheKey, std::move(set));
        }
        return *it ? (*it)->signalBitWidth(binding.key) : 0;
    }
    return 0;
}

bool RuntimeContext::resolveBindingSource(BindingEntry &binding, QString *error) const
{
    if (binding.parseMode == ParseMode::DataPoint)
        return true;
    const auto purpose = binding.projectPoint.isEmpty() ? RoutePurpose::Binding : RoutePurpose::DataPoint;
    const auto route = resolveProjectRoute(m_connectionCards, m_projectParser, bindingRouteTransport(binding.parseMode),
                                           binding.route(), purpose, error, ModbusParserChoice::OnConnect);
    if (!route)
        return false;
    binding.sourceCardId = route->connectionId;
    binding.sourceEndpoint = route->endpoint;
    return true;
}

std::optional<QJsonObject> RuntimeContext::pointWriteProperties(const QJsonObject &properties, QString *error) const
{
    return pointWriteProperties(properties, u"PushButton", error);
}

std::function<void(const QJsonObject &, const QString &)> RuntimeContext::receivePointAction()
{
    if (!isSignalConnected(QMetaMethod::fromSignal(&RuntimeContext::receivePointRequested)))
        return {};
    return [context = QPointer<RuntimeContext>(this)](const QJsonObject &binding, const QString &name) {
        if (context)
            emit context->receivePointRequested(binding, name);
    };
}

std::optional<QJsonObject> RuntimeContext::pointWriteProperties(const QJsonObject &properties, QStringView widgetType,
                                                              QString *error) const
{
    auto resolved = resolvePointWrite(properties, m_projectLogic, m_connectionCards, m_projectParser, error, widgetType,
                                      ModbusParserChoice::OnConnect);
    const auto point = properties.value(ModbusWritePoint).toString();
    if (!resolved || point.isEmpty() || properties.value(QStringLiteral("commandMode")).toString() != ParseMode::Modbus)
        return resolved;

    const DataRoute route{resolved->value(QStringLiteral("commandTargetId")).toString(),
                          resolved->value(QStringLiteral("commandEndpoint")).toString()};
    const auto links = m_hub->connectedLinks(route);
    const auto sample = m_data->sample(point);
    const auto link = std::find_if(links.cbegin(), links.cend(), [&](const Link *candidate) {
        return candidate->parsesModbus() &&
               (route.endpoint.isEmpty() || candidate->canSendTo(route.endpoint) ||
                candidate->ownsStream(sample.source.stream, sample.source.endpoint));
    });
    if (link == links.cend())
        return resolved;
    const Link *active = *link;
    if (!active->hasPeerStreams()) {
        const auto device = active->deviceIdentity();
        if (!device.isEmpty() && !sample.source.device.isEmpty() && device != sample.source.device) {
            if (error)
                *error = tr("数据点 %1 · 当前连接的设备不是原来源 %2").arg(point, sample.source.device);
            return std::nullopt;
        }
        return resolved;
    }
    if (!route.endpoint.isEmpty() && active->canSendTo(route.endpoint))
        return resolved;

    if (sample.quality == DataQuality::Current && !sample.source.endpoint.isEmpty() && route.accepts(sample.source) &&
        active->ownsStream(sample.source.stream, sample.source.endpoint)) {
        resolved->insert(QStringLiteral("commandEndpoint"), sample.source.endpoint);
        return resolved;
    }
    if (error)
        *error = tr("数据点 %1 · 请先收到所选设备的有效反馈，或为数据点指定子通道").arg(point);
    return std::nullopt;
}

bool RuntimeContext::acceptsMessage(const BindingEntry &binding, const Message &message, const DataSource &source) const
{
    if (!binding.usesParsedData() || !binding.route().accepts(source))
        return false;
    if (binding.parseMode != ParseMode::Modbus)
        return true;
    if (source.slaveData)
        return true;
    if (!source.modbus)
        return false;
    if (binding.mbSlaveFilter >= 0)
        return true; // BindingEntry applies the explicit unit filter.
    auto *link = m_hub->sourceLink(source);
    return link && message.value(QStringLiteral("slave")).toInt() == m_poller->settings(link).fallbackSlave;
}

void RuntimeContext::configureData(const Project &project)
{
    m_projectBaseDir = project.assetBaseDir();
    if (!project.filePath.trimmed().isEmpty()) {
        SidecarPluginRegistry::instance().discoverPluginsForProjectPath(project.filePath);
    } else {
        SidecarPluginRegistry::instance().discoverPluginsForProjectDir(project.assetBaseDirOverride());
    }
    const QString path = QFileInfo(project.filePath).canonicalFilePath();
    m_projectPreferencesGroup.clear();
    if (!path.isEmpty()) {
        const auto hash = QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex();
        m_projectPreferencesGroup = QStringLiteral("runtimeProjects/") + QString::fromLatin1(hash);
    }
    const QString projectKeySeed =
        !project.logic.value(QStringLiteral("id")).toString().trimmed().isEmpty()
            ? project.logic.value(QStringLiteral("id")).toString().trimmed()
            : (!path.isEmpty() ? path : project.filePath.trimmed());
    if (!projectKeySeed.isEmpty()) {
        setProperty("fhmiProjectDeploymentKey",
                    QString::fromLatin1(
                        QCryptographicHash::hash(projectKeySeed.toUtf8(), QCryptographicHash::Sha256).toHex().left(16)));
    } else {
        setProperty("fhmiProjectDeploymentKey", QString());
    }
    m_connectionCards = {};
    m_projectLogic = project.logic;
    m_frameTemplates = project.frameTemplates;
    m_canSignalSets.clear();
    m_projectParser = project.parserType();
    visitWidgets(project.widgets, [this](const QJsonObject &widget) {
        if (isConnectionCard(widget.value(QStringLiteral("type")).toString()))
            m_connectionCards.append(widget);
        return true;
    });
    const QString key = project.logic.value(QStringLiteral("id"))
                            .toString(project.filePath.isEmpty() ? project.appName : project.filePath);
    const QString history =
        (isSelfCheck() || project.logic.value(QStringLiteral("alarms")).toArray().isEmpty())
            ? QString()
            : QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/alarms/") +
                  QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex()) +
                  QStringLiteral(".json");
    m_data->configure(project.logic, history);
    m_diagnostics->setConfiguredCards(m_connectionCards, m_projectParser);
    const QString simKey = EndpointOverrides::storageIdentityKey(project, m_deploymentDir);
    m_simulator->configureProject(project.logic, simKey);
    m_recorder->configureProject(project.logic, project.appName, simKey);
    m_faultRecorder->configureProject(project.logic, project.appName, simKey);
    m_recipeManager->configureProject(project.logic, project.appName, simKey, project.filePath);
    if (m_testSequencer)
        m_testSequencer->configureProject(project, EndpointOverrides::deploymentKey(project, m_deploymentDir));
    m_runtimePolicy = RuntimePolicy::fromJson(project.runtimePolicy);
    {
        const QScopedValueRollback<bool> policyGuard(m_configuringPolicy, true);
        m_accessControl->configure(m_runtimePolicy);
        m_lastLoggedRole = m_accessControl->currentRole();
    }
    const QString auditStorageKey = !simKey.isEmpty() ? simKey : key;
    m_selfCheckAuditDir.reset();
    QString auditOverride;
    if (isSelfCheck()) {
        m_selfCheckAuditDir = std::make_unique<QTemporaryDir>();
        if (m_selfCheckAuditDir->isValid()) {
            auditOverride = m_selfCheckAuditDir->filePath(QStringLiteral("audit.sqlite"));
        }
    } else {
        const QString deploymentKey = EndpointOverrides::deploymentKey(project, m_deploymentDir);
        if (!deploymentKey.isEmpty()) {
            auditOverride = QDir(EndpointOverrides::deploymentDataDir(deploymentKey)).filePath(QStringLiteral("audit.sqlite"));
        }
    }
    m_auditStore->configureProject(project.appName, auditStorageKey, auditOverride);
    m_pendingS7Audits.clear();
    m_pendingOpcUaAudits.clear();
    m_pendingSessionAudits.clear();
    m_automation->configure(project);
    m_alarmSound->setProperty("enabled", !isSelfCheck() && project.logic.value(QStringLiteral("soundEnabled")).toBool());
    for (const auto &p : project.logic.value(QStringLiteral("points")).toArray()) {
        const auto point = p.toObject();
        if (!isDeviceDataPoint(point))
            continue;
        const QString name = point.value(QStringLiteral("name")).toString();
        if (auto binding =
                BindingEntry::fromWidget({{QStringLiteral("type"), QStringLiteral("NumericDisplay")},
                                          {QStringLiteral("binding"), point.value(QStringLiteral("binding"))}})) {
            binding->projectPoint = name;
            addBinding(*binding);
        }
    }
    rebuildBindingIndices();
}

void RuntimeContext::clear()
{
    disarmTimers();
    m_timers.clear();
    m_projectBaseDir.clear();
    setProperty("fhmiProjectDeploymentKey", QString());
    m_automation->configure({});
    m_writeDrainTimer->stop();
    m_pendingLinks.clear();
    m_pendingS7Sessions.clear();
    m_pendingOpcUaSessions.clear();
    m_pendingSessionWrites.clear();
    clearReplyWaits();
    m_periodic->stopAll();
    m_simulator->setRunning(false);
    m_simulator->configureProject({});
    m_recorder->stop();
    m_recorder->configureProject({}, {});
    m_faultRecorder->stop();
    m_faultRecorder->configureProject({}, {});
    m_recipeManager->cancelApply();
    m_recipeManager->configureProject({}, {});
    if (m_testSequencer) {
        m_testSequencer->stopForTeardown(tr("运行已停止"));
        m_testSequencer->configureProject({});
    }
    m_pendingTimerActions.clear();
    m_deferredExternalTimerSamples.clear();
    settleAllPendingProtocolAudits(tr("运行已停止，写入结果未知"));
    m_runtimePolicy = RuntimePolicy{};
    {
        const QScopedValueRollback<bool> policyGuard(m_configuringPolicy, true);
        m_accessControl->configure(m_runtimePolicy);
        m_lastLoggedRole = m_accessControl->currentRole();
    }
    m_auditStore->flush();
    m_auditStore->configureProject({}, {});
    m_selfCheckAuditDir.reset();
    m_diagnostics->reset();
    m_data->configure({});
    m_alarmSound->stop();
    m_widgets.clear();
    m_projectPreferencesGroup.clear();
    m_connectionCards = {};
    m_projectLogic = {};
    m_frameTemplates = {};
    m_canSignalSets.clear();
    m_widgetSamples.clear();
    m_bindings.clear();
    m_multiPointWidgets.clear();
    m_canBindings.clear();
    m_dataPointBindings.clear();
    m_s7Bindings.clear();
    m_opcuaBindings.clear();
    m_sessionBindings.clear();
    m_parsedProjectBindings.clear();
    m_curveNeeds.clear();
    m_s7Curves.clear();
    m_s7->clear();
    m_opcuaCurves.clear();
    m_opcua->clear();
    m_sessionCurves.clear();
    for (IPointSession *session : std::as_const(m_pointSessions)) {
        if (session)
            session->clear();
    }
    m_poller->reset();
}

QList<ModbusNeed> RuntimeContext::modbusNeeds() const
{
    QList<ModbusNeed> needs;
    for (const BindingEntry &binding : m_bindings) {
        if (auto need = modbusNeed(binding)) {
            const QPointer<HmiWidget> widget = m_widgets.value(binding.widgetId);
            need->visible = !binding.projectPoint.isEmpty() || isWidgetPollingActive(widget);
            needs.append(*need);
        }
    }
    for (const auto &[chart, curves] : m_curveNeeds) {
        QString id;
        for (auto it = m_widgets.constBegin(); it != m_widgets.constEnd(); ++it) {
            if (it.value().data() == chart) {
                id = it.key();
            }
        }
        for (ModbusNeed need : curves) {
            need.widgetId = id;
            need.visible = true; // a curve keeps recording while it is out of sight
            needs.append(need);
        }
    }
    return needs;
}

void RuntimeContext::modbusReadFailed(const Link &link, const QString &endpoint, const ModbusBlock &block,
                                      int fallbackSlave)
{
    for (const auto &binding : m_bindings) {
        if (binding.parseMode != ParseMode::Modbus)
            continue;
        if (!binding.projectPoint.isEmpty()) {
            const auto source = m_data->sample(binding.projectPoint).source;
            if (matchesModbusRead(binding, source, link, endpoint, block, fallbackSlave))
                m_data->markOld(binding.projectPoint, source.stream);
        } else if (auto sample = m_widgetSamples.find(binding.widgetId); sample != m_widgetSamples.end()) {
            const auto source = sample->sample().source;
            if (matchesModbusRead(binding, source, link, endpoint, block, fallbackSlave) && sample->markOld(source.stream))
                applyWidgetSample(binding, sample->sample());
        }
    }
    m_data->evaluate();
    emit modbusReadUnavailable(link, endpoint, block, fallbackSlave);
}

bool RuntimeContext::matchesModbusRead(const BindingEntry &binding, const DataSource &source, const Link &link,
                                      const QString &endpoint, const ModbusBlock &block, int fallbackSlave)
{
    if (!source.stream || source.connectionId != link.connectionId() || !link.ownsStream(source.stream, endpoint))
        return false;
    const auto need = modbusNeed(binding);
    return need && (need->slave > 0 ? need->slave : fallbackSlave) == block.slave &&
           modbusReadFunction(need->table) == block.fc && (binding.mbFcFilter < 0 || binding.mbFcFilter == block.fc) &&
           need->address >= block.start && need->address + need->count <= block.start + block.count;
}

void RuntimeContext::setCurveNeeds(const QObject *chart, const QList<ModbusNeed> &needs)
{
    for (qsizetype i = 0; i < m_curveNeeds.size(); ++i) {
        if (m_curveNeeds.at(i).first == chart) {
            m_curveNeeds.removeAt(i);
            break;
        }
    }
    if (!needs.isEmpty()) {
        m_curveNeeds.append({chart, needs});
    }
}

void RuntimeContext::setS7CurveNeeds(const QObject *chart, const QList<S7::Need> &needs)
{
    if(needs.isEmpty())m_s7Curves.remove(chart);else m_s7Curves.insert(chart,needs);
}

void RuntimeContext::setOpcUaCurveNeeds(const QObject *chart, const QList<OpcUa::Need> &needs)
{
    if (needs.isEmpty())
        m_opcuaCurves.remove(chart);
    else
        m_opcuaCurves.insert(chart, needs);
}

void RuntimeContext::setSessionCurveNeeds(const QString &protocolId, const QObject *chart,
                                          const QList<PointNeed> &needs)
{
    if (protocolId.isEmpty() || !chart)
        return;
    if (needs.isEmpty()) {
        auto it = m_sessionCurves.find(protocolId);
        if (it != m_sessionCurves.end()) {
            it->remove(chart);
            if (it->isEmpty())
                m_sessionCurves.erase(it);
        }
    } else {
        m_sessionCurves[protocolId].insert(chart, needs);
    }
}

void RuntimeContext::setActive(bool active)
{
    if (!active) {
        disarmTimers();
        const QScopedValueRollback<bool> tracking(m_stoppingAutomation, true);
        if (m_testSequencer)
            m_testSequencer->stopForTeardown(tr("运行已停止"));
        m_automation->stop();
    }
    m_active = active;
    if (active && !isSelfCheck() && m_alarmSound->property("enabled").toBool())
        m_alarmSound->start();
    else
        m_alarmSound->stop();
    if (!active) {
        clearReplyWaits();
        m_pendingTimerActions.clear();
        m_deferredExternalTimerSamples.clear();
        settleAllPendingProtocolAudits(tr("运行已停止，写入结果未知"));
        m_periodic->stopAll();
        m_recorder->stop();
        m_faultRecorder->stop();
        m_recipeManager->cancelApply();
        if (m_sendConfirmation) {
            m_sendConfirmation->hide();
            m_sendConfirmation->deleteLater();
            m_sendConfirmation.clear();
        }
        m_widgetSamples.clear();
        m_data->clearValues();
        m_data->flushHistory();
        if (m_auditStore)
            m_auditStore->flush();
    } else {
        rebuildBindingIndices();
        m_data->evaluate();
        refreshMultiPointWidgets();
    }
    emit activeChanged(active);
    if (!active) {
        for (BindingEntry &binding : m_bindings) {
            binding.resetStream();
        }
    }
    m_poller->setActive(active);
    m_simulator->setRunning(active);
    if(active)m_s7Timer->start();else {m_s7Timer->stop();m_s7->setNeeds({});}
    if (active) {
        m_opcuaTimer->start();
    } else {
        m_opcuaTimer->stop();
        m_opcua->setNeeds({});
    }
    if (active) {
        m_sessionTimer->start();
    } else {
        m_sessionTimer->stop();
        for (IPointSession *session : std::as_const(m_pointSessions)) {
            if (session)
                session->setNeeds({});
        }
    }
    if (active) {
        if (m_faultRecorder && m_faultRecorder->config().autoArmOnStart)
            m_faultRecorder->setArmed(true);
        m_hub->deliverSlaveStart(); // the bound controls start from the slaves' tables
        m_automation->start();
        if (!isSelfCheck())
            armTimers();
    }
}

std::optional<DataRoute> RuntimeContext::resolveCommandRoute(const EncodedCommand &original, QString *error) const
{
    using Kind = EncodedCommand::Kind;
    const auto kind = original.kind;
    const auto ambiguous = [error](const QString &reason) -> std::optional<DataRoute> {
        if (error)
            *error = reason;
        return std::nullopt;
    };
    const auto cards = kind == Kind::Modbus ? activeModbusCards() : m_connectionCards;
    const auto configured = resolveProjectRoute(cards, m_projectParser, CommandEncoder::sendRouteFilter(original), original.route,
                                                RoutePurpose::Send, error);
    if (!configured || configured->isBroadcast())
        return configured;
    auto route = *configured;
    auto command = original;
    command.route = route;
    const auto targets = commandTargets(command);
    if (kind == Kind::Modbus && !route.connectionId.isEmpty() && targets.links.isEmpty() &&
        CommandEncoder::modbusFunctionSpec(command.modbus.func).argument == CommandEncoder::ModbusArgument::ReadCount &&
        !m_hub->modbusSlaves(route).isEmpty())
        return ambiguous(tr("本机 Modbus 从站表仅接受写入命令，可直接绑定寄存器取值"));
    QSet<Link *> links;
    for (const auto &target : targets.links)
        links.insert(target.link.data());
    if (route.connectionId.isEmpty()) {
        if (links.size() + targets.slaves.size() > 1)
            return ambiguous(tr("有多个匹配的发送连接，请选择目标连接或明确启用广播"));
        if (links.size() == 1)
            route.connectionId = (*links.cbegin())->connectionId();
    }
    if (route.endpoint.isEmpty() && links.size() == 1 && targets.links.size() > 1)
        return ambiguous(tr("当前连接有多个子通道，请选择发送子通道"));
    return route;
}

QJsonArray RuntimeContext::activeModbusCards() const
{
    auto cards = m_connectionCards;
    for (auto *link : m_hub->connectedLinks()) {
        for (qsizetype index = 0; index < cards.size(); ++index) {
            auto card = cards.at(index).toObject();
            if (card.value(QStringLiteral("id")).toString() != link->connectionId())
                continue;
            auto props = card.value(QStringLiteral("properties")).toObject();
            props.insert(QStringLiteral("defaultParser"), link->parserType());
            props.remove(FrameTemplates::ReceiveId);
            props.remove(FrameTemplates::ReceiveIds);
            if (!link->answersModbus())
                props.remove(QStringLiteral("modbusRole"));
            card.insert(QStringLiteral("properties"), props);
            cards[index] = card;
            break;
        }
    }
    return cards;
}

RuntimeContext::CommandTargets RuntimeContext::commandTargets(const EncodedCommand &command) const
{
    CommandTargets targets;
    targets.links = m_hub->sendTargets(command);
    if (command.kind == EncodedCommand::Kind::Modbus)
        targets.links.removeIf([](const SendTarget &target) { return !target.link->parsesModbus(); });
    if (command.kind == EncodedCommand::Kind::S7)
        targets.s7Session = m_s7->sendSession(command.route.connectionId);
    if (command.kind == EncodedCommand::Kind::OpcUa)
        targets.opcuaSession = m_opcua->sendSession(command.route.connectionId);
    if (const QString proto = protocolIdForCommandKind(command.kind); !proto.isEmpty()) {
        targets.sessionProtocol = proto;
        if (auto *session = pointSession(proto))
            targets.sessionToken = session->sendSession(command.route.connectionId);
    }
    if (command.kind == EncodedCommand::Kind::Modbus) {
        for (auto *slave : m_hub->modbusSlaves(command.route))
            if (slave->acceptsCommand(command.modbus))
                targets.slaves.append(slave);
    }
    return targets;
}

QStringList RuntimeContext::commandTargetLabels(const EncodedCommand &command, const CommandTargets &targets) const
{
    QStringList names;
    for (const auto &target : targets.links)
        names.append(target.label());
    for (const auto &slave : targets.slaves) {
        const auto id = m_hub->modbusSlaveSource(slave).connectionId;
        const auto label = tr("本地 Modbus 从站 %1").arg(command.modbus.slave);
        names.append(id.isEmpty() ? label : id + QStringLiteral(" · ") + label);
    }
    if (targets.s7Session || targets.opcuaSession || targets.sessionToken)
        names.append(command.route.connectionId);
    return names;
}

QString RuntimeContext::commandTargetText(EncodedCommand::Kind kind, const DataRoute &route) const
{
    EncodedCommand command;
    command.kind = kind;
    command.route = route;
    QString error;
    const auto resolved = resolveCommandRoute(command, &error);
    if (!resolved)
        return error;
    command.route = *resolved;
    const auto names = commandTargetLabels(command, commandTargets(command));
    if (!names.isEmpty())
        return tr("目标连接 %1").arg(names.join(QStringLiteral(", ")));
    if (!resolved->connectionId.isEmpty() && !resolved->isBroadcast())
        return tr("目标 %1 · 未连接").arg(resolved->connectionId +
            (resolved->endpoint.isEmpty() ? QString() : QStringLiteral(" / ") + resolved->endpoint));
    return tr("没有可发送的目标连接");
}

void RuntimeContext::setRuntimeMode(RuntimeMode mode)
{
    m_runtimeMode = mode;
    const bool isolated = isSelfCheck();
    for (IPointSession *session : std::as_const(m_pointSessions)) {
        if (session)
            session->setIsolatedMode(isolated);
    }
    if (isolated) {
        disarmTimers();
        if (m_alarmSound) {
            m_alarmSound->stop();
            m_alarmSound->setProperty("enabled", false);
        }
        if (m_periodic && m_periodic->count() > 0) {
            m_periodic->stopAll();
        }
    } else if (m_active) {
        armTimers();
    }
}

void RuntimeContext::setDeploymentDir(const QString &dir) { m_deploymentDir = dir.trimmed(); }

QString RuntimeContext::deploymentDir() const { return m_deploymentDir; }

AccessRole RuntimeContext::widgetRequiredRole(const HmiWidget *widget)
{
    if (widget) {
        const QString roleId = widget->properties().value(QStringLiteral("requiredRole")).toString().trimmed();
        if (!roleId.isEmpty()) {
            if (const auto parsed = roleFromId(roleId)) {
                return *parsed;
            }
        }
    }
    return AccessRole::Operator;
}

bool RuntimeContext::authorizeRoleAction(AccessRole minRole, const QString &actionKind, const QString &target,
                                         const QString &actionSummary, QWidget *dialogParent)
{
    if (!m_accessControl || !m_accessControl->isEnabled()) {
        return true;
    }
    QPointer<RuntimeContext> self(this);
    if (m_accessControl->ensureAuthorized(minRole, actionSummary, dialogParent)) {
        return !self.isNull();
    }
    if (!self) {
        return false;
    }
    recordAuditEvent(actionKind, target, {}, {}, WriteOutcome::Denied, tr("权限不足：%1").arg(actionSummary));
    notify(tr("权限不足"), tr("当前角色无权执行此操作"), NotifyType::Warning);
    return false;
}

void RuntimeContext::recordAuditEvent(const QString &actionKind, const QString &target, const QString &oldValue,
                                      const QString &newValue, WriteOutcome outcome, const QString &detail,
                                      const QString &actorSourceOverride, const QString &actorRoleOverride)
{
    if (!m_auditStore) {
        return;
    }
    const bool isTimerAutomationEvent =
        actionKind == QLatin1String("timer.expired") || actionKind == QLatin1String("timer.action") ||
        actionKind == QLatin1String("timer.fault") || actionKind == QLatin1String("timer.cyclesSkipped");
    AuditLogEntry entry;
    entry.operationId = m_auditStore->nextOperationId();
    entry.actorRole = !actorRoleOverride.isEmpty()
                          ? actorRoleOverride
                          : (isTimerAutomationEvent ? QStringLiteral("system") : currentActorRole());
    if (!actorSourceOverride.isEmpty()) {
        entry.actorSource = actorSourceOverride;
    } else if (isTimerAutomationEvent) {
        entry.actorSource = QStringLiteral("Automation");
    } else if (actionKind.startsWith(QLatin1String("kiosk"), Qt::CaseInsensitive)) {
        entry.actorSource = QStringLiteral("Kiosk");
    } else if (actionKind.startsWith(QLatin1String("test_sequence."), Qt::CaseInsensitive)) {
        entry.actorSource = QStringLiteral("TestSequencer");
    } else if (actionKind.startsWith(QLatin1String("role_"), Qt::CaseInsensitive) ||
               actionKind.startsWith(QLatin1String("login_"), Qt::CaseInsensitive)) {
        entry.actorSource = QStringLiteral("Access");
    } else {
        entry.actorSource = QStringLiteral("UI");
    }
    entry.actionKind = actionKind;
    entry.target = target;
    entry.oldValue = oldValue;
    entry.newValue = newValue;
    entry.outcome = outcome;
    entry.detail = detail;
    m_auditStore->record(entry);
}

AccessRole RuntimeContext::effectiveTimerRequiredRole(const QString &timerWidgetId, AccessRole ownRole) const
{
    AccessRole effective = ownRole;
    if (timerWidgetId.trimmed().isEmpty())
        return effective;
    const QJsonArray rules = m_projectLogic.value(QStringLiteral("rules")).toArray();
    for (const QJsonValue &entry : rules) {
        const QJsonObject rule = entry.toObject();
        if (!rule.value(QStringLiteral("enabled")).toBool(true))
            continue;
        if (rule.value(QStringLiteral("trigger")).toString() != AutomationTrigger::TimerExpired)
            continue;
        if (rule.value(QStringLiteral("timerWidgetId")).toString().trimmed() != timerWidgetId)
            continue;
        for (const QJsonValue &actVal : rule.value(QStringLiteral("actions")).toArray()) {
            const QJsonObject act = actVal.toObject();
            const QString kind = act.value(QStringLiteral("kind")).toString();
            if (kind == AutomationActionKind::TriggerButton) {
                const QString targetId = act.value(QStringLiteral("target")).toString().trimmed();
                if (const HmiWidget *btn = registeredWidget(targetId)) {
                    effective = std::max(effective, widgetRequiredRole(btn));
                }
            } else if (kind == AutomationActionKind::SetParameter) {
                effective = std::max(effective, AccessRole::Engineer);
            }
        }
    }
    return effective;
}

AccessRole RuntimeContext::parameterWriteRequiredRole(const QString &paramName) const
{
    AccessRole required = AccessRole::Engineer;
    const QString trimmed = paramName.trimmed();
    if (trimmed.isEmpty())
        return required;
    for (const QPointer<HmiWidget> &w : std::as_const(m_widgets)) {
        if (!w || w->typeName() != QLatin1String("Timer"))
            continue;
        const QJsonObject props = w->properties();
        const QString trig = props.value(QStringLiteral("triggerPoint")).toString().trimmed();
        const QString rst = props.value(QStringLiteral("resetPoint")).toString().trimmed();
        if (trig == trimmed || rst == trimmed) {
            const QString id = w->property("fhmiWidgetId").toString().trimmed();
            required = std::max(required, effectiveTimerRequiredRole(id, widgetRequiredRole(w)));
        }
    }
    return required;
}

void RuntimeContext::clearLastWriteIsolated()
{
    m_lastWriteIsolated = false;
    m_lastWriteOperationId.clear();
    m_lastWriteWasAsync = false;
}

void RuntimeContext::registerPendingTimerAction(const QString &operationId, TimerWidget *timer, quint64 runId)
{
    if (operationId.isEmpty() || !timer)
        return;
    m_pendingTimerActions.insert(operationId, PendingTimerAction{timer, runId});
}

void RuntimeContext::settlePendingTimerAction(const QString &operationId, bool success, const QString &error)
{
    if (operationId.isEmpty())
        return;
    const auto it = m_pendingTimerActions.find(operationId);
    if (it == m_pendingTimerActions.end())
        return;
    const PendingTimerAction entry = std::move(*it);
    m_pendingTimerActions.erase(it);
    if (success)
        return;
    if (entry.timer && entry.timer->runId() == entry.runId) {
        entry.timer->recordAsyncActionFault(error);
    }
}

void RuntimeContext::seedExternalTimerFromProjectData(TimerWidget *timer)
{
    if (!timer || !m_active || isSelfCheck() || !m_data)
        return;
    const QString id = timer->property("fhmiWidgetId").toString().trimmed();
    if (id.isEmpty())
        return;
    for (const BindingEntry &binding : m_bindings) {
        if (binding.widgetId != id || !binding.projectPoint.isEmpty())
            continue;
        if (binding.parseMode != ParseMode::DataPoint || binding.key.isEmpty())
            continue;
        const auto sample = m_data->sample(binding.key);
        if (sample.quality == DataQuality::Current && sample.value.isValid() && !sample.value.isNull()) {
            applyWidgetSample(binding, sample);
        }
        break;
    }
}

bool RuntimeContext::authorizeWidgetAction(const HmiWidget *widget, const QString &actionSummary, QWidget *dialogParent)
{
    if (!m_accessControl || !m_accessControl->isEnabled()) {
        return true;
    }
    AccessRole required = widgetRequiredRole(widget);
    if (widget) {
        if (widget->typeName() == QLatin1String("Timer")) {
            required = effectiveTimerRequiredRole(widget->property("fhmiWidgetId").toString().trimmed(), required);
        }
        const QString paramName = widget->properties().value(QStringLiteral("parameterName")).toString().trimmed();
        if (!paramName.isEmpty()) {
            required = std::max(required, parameterWriteRequiredRole(paramName));
        }
    }
    QWidget *host = dialogParent ? dialogParent : visibleWindow(const_cast<HmiWidget *>(widget));
    return m_accessControl->ensureAuthorized(required, actionSummary, host);
}

bool RuntimeContext::sendFromAutomation(const CommandResult &result, QString *errorOut)
{
    WriteTransaction tx;
    tx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
    tx.actorRole = QStringLiteral("system");
    tx.actorSource = QStringLiteral("Automation");
    tx.actionKind = QStringLiteral("command_send");
    tx.active = true;
    const QScopedValueRollback<WriteTransaction> txGuard(m_activeWriteTx, tx);
    return dispatch(result, nullptr, m_stoppingAutomation, errorOut);
}

void RuntimeContext::registerTimerWidget(TimerWidget *timer)
{
    if (!timer)
        return;
    for (const auto &existing : std::as_const(m_timers)) {
        if (existing.data() == timer)
            return;
    }
    m_timers.append(timer);
    if (m_active && !isSelfCheck())
        timer->onRuntimeArmed(now());
    updateTimerSchedulerState();
}

void RuntimeContext::unregisterTimerWidget(TimerWidget *timer)
{
    m_timers.removeIf([timer](const QPointer<TimerWidget> &entry) { return entry.isNull() || entry.data() == timer; });
    updateTimerSchedulerState();
}

void RuntimeContext::tickTimers()
{
    QPointer<RuntimeContext> self(this);
    if (!m_active || isSelfCheck())
        return;
    const qint64 t = now();
    const auto snapshot = m_timers;
    for (const QPointer<TimerWidget> &timer : snapshot) {
        if (!self || !self->m_active || self->isSelfCheck())
            return;
        if (timer)
            timer->onSchedulerTick(t);
    }
    if (self)
        self->updateTimerSchedulerState();
}

void RuntimeContext::armTimers()
{
    QPointer<RuntimeContext> self(this);
    if (!m_active || isSelfCheck())
        return;
    const qint64 t = now();
    const auto snapshot = m_timers;
    for (const QPointer<TimerWidget> &timer : snapshot) {
        if (!self || !self->m_active || self->isSelfCheck())
            return;
        if (timer)
            timer->onRuntimeArmed(t);
    }
    if (self)
        self->updateTimerSchedulerState();
}

void RuntimeContext::disarmTimers()
{
    if (m_timerScheduler)
        m_timerScheduler->stop();
    const auto snapshot = m_timers;
    for (const QPointer<TimerWidget> &timer : snapshot) {
        if (timer)
            timer->onRuntimeDisarmed();
    }
}

void RuntimeContext::updateTimerSchedulerState()
{
    m_timers.removeIf([](const QPointer<TimerWidget> &entry) { return entry.isNull(); });
    if (!m_timerScheduler)
        return;
    const bool shouldRun = m_active && !isSelfCheck() && !m_timers.isEmpty();
    if (shouldRun && !m_timerScheduler->isActive())
        m_timerScheduler->start();
    else if (!shouldRun && m_timerScheduler->isActive())
        m_timerScheduler->stop();
}

bool RuntimeContext::isWidgetPollingActive(const HmiWidget *widget) const
{
    if (!widget)
        return false;
    if (widget->isVisible())
        return true;
    return widget->typeName() == QLatin1String("Timer") &&
           widget->properties().value(QStringLiteral("timerMode")).toString() == TimerMode::ExternalRemaining;
}

void RuntimeContext::deliverExternalTimerSample(HmiWidget *widget, const BindingEntry &binding,
                                                const QVariant &rawValue, DataQuality quality,
                                                const DataSource &source, quint64 sessionOverride)
{
    auto *timer = dynamic_cast<TimerWidget *>(widget);
    if (!timer)
        return;
    if (m_deferExternalTimerSamples) {
        m_deferredExternalTimerSamples.append({widget, binding, rawValue, quality, source, sessionOverride});
        return;
    }
    QString sourceKey;
    if (binding.parseMode == ParseMode::DataPoint) {
        sourceKey = source.connectionId.isEmpty()
                        ? QStringLiteral("dp:%1").arg(binding.key)
                        : QStringLiteral("dp:%1|%2|%3")
                              .arg(binding.key, source.connectionId, source.deviceKey().toString());
    } else {
        sourceKey = QStringLiteral("%1|%2|%3")
                        .arg(binding.parseMode, source.connectionId, source.deviceKey().toString());
    }
    const quint64 sessionGen = sessionOverride ? sessionOverride : source.stream;
    timer->onExternalSample(rawValue, quality, sourceKey, sessionGen, now());
}

void RuntimeContext::flushDeferredExternalTimerSamples()
{
    if (m_deferredExternalTimerSamples.isEmpty())
        return;
    const auto batch = std::move(m_deferredExternalTimerSamples);
    m_deferredExternalTimerSamples.clear();
    QPointer<RuntimeContext> self(this);
    for (const auto &item : batch) {
        if (!self || !self->m_active)
            break;
        if (item.widget)
            deliverExternalTimerSample(item.widget, item.binding, item.rawValue, item.quality, item.source,
                                       item.sessionOverride);
    }
}

QString RuntimeContext::currentActorRole() const
{
    return m_accessControl ? roleToId(m_accessControl->currentRole()) : roleToId(AccessRole::Operator);
}

QString RuntimeContext::linkedWritePointName(const HmiWidget *widget) const
{
    if (!widget) {
        return {};
    }
    const auto props = widget->properties();
    for (const QString &key : {ModbusWritePoint, S7WritePoint, OpcUaWritePoint, McWritePoint, ScpiWritePoint,
                               PluginWritePoint, AdsWritePoint, QStringLiteral("parameterName")}) {
        const QString point = props.value(key).toString().trimmed();
        if (!point.isEmpty()) {
            return point;
        }
    }
    return {};
}

QString RuntimeContext::currentPointValueText(const QString &pointName) const
{
    if (!m_data || pointName.trimmed().isEmpty()) {
        return {};
    }
    const auto sample = m_data->sample(pointName);
    if (!sample.value.isValid() || sample.value.isNull()) {
        return {};
    }
    return sample.value.typeId() == QMetaType::Bool
               ? (sample.value.toBool() ? QStringLiteral("true") : QStringLiteral("false"))
               : dataPointCommandText(sample.value);
}

RuntimeContext::WriteTransaction RuntimeContext::makeCommandTransaction(const EncodedCommand &command,
                                                                        const CommandTargets &targets,
                                                                        const QString &mode) const
{
    WriteTransaction tx = m_activeWriteTx;
    if (!tx.active) {
        tx.active = true;
        tx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
        tx.actorRole = currentActorRole();
        tx.actorSource = QStringLiteral("UI");
        tx.actionKind = QStringLiteral("command_send");
    } else if (tx.operationId.isEmpty() && m_auditStore) {
        tx.operationId = m_auditStore->nextOperationId();
    }
    if (tx.target.isEmpty()) {
        const QStringList labels = commandTargetLabels(command, targets);
        tx.target = labels.isEmpty() ? commandTargetText(command.kind, command.route)
                                     : labels.join(QStringLiteral(", "));
    }
    if (tx.newValue.isEmpty()) {
        tx.newValue = commandSummary(command, mode);
    }
    return tx;
}

void RuntimeContext::recordAudit(const WriteTransaction &tx, WriteOutcome outcome, const QString &detail)
{
    if (!m_auditStore) {
        return;
    }
    AuditLogEntry entry;
    entry.operationId = tx.operationId.isEmpty() ? m_auditStore->nextOperationId() : tx.operationId;
    entry.actorRole = tx.actorRole.isEmpty() ? currentActorRole() : tx.actorRole;
    entry.actorSource = tx.actorSource.isEmpty() ? QStringLiteral("UI") : tx.actorSource;
    entry.actionKind = tx.actionKind.isEmpty() ? QStringLiteral("command_send") : tx.actionKind;
    entry.target = tx.target;
    entry.oldValue = tx.oldValue;
    entry.newValue = tx.newValue;
    entry.outcome = outcome;
    entry.detail = detail;
    m_auditStore->record(entry);
}

void RuntimeContext::settlePendingProtocolAudits(QHash<QString, QList<WriteTransaction>> &pendingMap,
                                                 const QString &id, const QString &reason)
{
    const auto it = pendingMap.find(id);
    if (it == pendingMap.end()) {
        return;
    }
    const QList<WriteTransaction> pending = std::move(*it);
    pendingMap.erase(it);
    QPointer<RuntimeContext> self(this);
    for (const WriteTransaction &tx : pending) {
        recordAudit(tx, WriteOutcome::TimeoutUnknown, reason);
        settlePendingTimerAction(tx.operationId, false, reason);
        if (!self)
            return;
    }
}

void RuntimeContext::settleAllPendingProtocolAudits(const QString &reason)
{
    const auto s7Keys = m_pendingS7Audits.keys();
    for (const QString &id : s7Keys) {
        settlePendingProtocolAudits(m_pendingS7Audits, id, reason);
    }
    const auto opcuaKeys = m_pendingOpcUaAudits.keys();
    for (const QString &id : opcuaKeys) {
        settlePendingProtocolAudits(m_pendingOpcUaAudits, id, reason);
    }
    const auto sessionKeys = m_pendingSessionAudits.keys();
    for (const QString &id : sessionKeys) {
        settlePendingProtocolAudits(m_pendingSessionAudits, id, reason);
    }
}

void RuntimeContext::requestSend(HmiWidget *sender, const CommandResult &result, bool confirm, bool showDetails,
                                 const QString &mode, std::function<void()> onSent, int intervalMs,
                                 CommandReader readInputs)
{
    const bool periodic = intervalMs > 0;
    const bool waitsReply = sender && intervalMs == 0 && CommandEncoder::waitsForReply(sender->properties());
    if (m_sendConfirmation || (periodic && (!m_active || sender->isPeriodicSending())))
        return;

    const AccessRole requiredRole = widgetRequiredRole(sender);
    const QString summary =
        widgetActionSummary(sender, result.command ? commandSummary(*result.command, mode) : QString());
    QPointer<RuntimeContext> selfGuard(this);
    QPointer<HmiWidget> senderGuard(sender);
    if (!authorizeWidgetAction(sender, summary, commandDialogHost(sender))) {
        if (!selfGuard)
            return;
        WriteTransaction deniedTx;
        deniedTx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
        deniedTx.actorRole = currentActorRole();
        deniedTx.actorSource = QStringLiteral("UI");
        deniedTx.actionKind = periodic ? QStringLiteral("periodic_start") : QStringLiteral("command_send");
        const QString pointName = linkedWritePointName(senderGuard);
        deniedTx.target = !pointName.isEmpty() ? pointName : summary;
        deniedTx.oldValue = currentPointValueText(pointName);
        deniedTx.newValue = result.command ? commandSummary(*result.command, mode) : QString();
        deniedTx.active = true;
        recordAudit(deniedTx, WriteOutcome::Denied, tr("权限不足：%1").arg(summary));
        notify(tr("权限不足"), tr("当前角色无权执行此操作"), NotifyType::Warning);
        return;
    }
    if (!selfGuard || (sender && (!senderGuard || senderGuard->context() != this))) {
        return;
    }
    if (m_sendConfirmation || (periodic && (!m_active || (senderGuard && senderGuard->isPeriodicSending())))) {
        return;
    }
    const quint64 authGen = m_accessControl ? m_accessControl->sessionGeneration() : 0;

    const QString linkedPoint = linkedWritePointName(senderGuard);
    if ((!confirm && !periodic && !waitsReply) || !result.command) {
        WriteTransaction tx;
        tx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
        tx.actorRole = currentActorRole();
        tx.actorSource = QStringLiteral("UI");
        tx.actionKind = QStringLiteral("command_send");
        tx.target = linkedPoint;
        tx.oldValue = currentPointValueText(linkedPoint);
        tx.active = true;
        const QScopedValueRollback<WriteTransaction> txGuard(m_activeWriteTx, tx);
        auto tagged = result;
        if (tagged.command)
            tagged.command->requiredRole = requiredRole;
        if (send(tagged) && onSent)
            onSent();
        return;
    }

    auto command = *result.command;
    command.requiredRole = requiredRole;
    QString error;
    std::optional<CommandEncoder::ReplyExpectation> expectation;
    if (waitsReply) {
        expectation = CommandEncoder::replyExpectation(senderGuard->properties(), &error);
        if (!expectation) {
            notify(tr("提示"), error, NotifyType::Error);
            return;
        }
        if (command.kind == EncodedCommand::Kind::Can)
            command.can.cycleMs = 0; // A reply wait owns one transmission, even for a cyclic DBC message.
    }
    const auto target = resolveCommandRoute(command, &error);
    if (!target) {
        notify(tr("提示"), error, NotifyType::Warning);
        return;
    }
    if (expectation && target->isBroadcast()) {
        notify(tr("提示"), tr("等待设备回复不支持广播发送，请选择具体连接"), NotifyType::Warning);
        return;
    }
    command.route = *target;
    const auto targets = commandTargets(command);
    if (periodic ? targets.links.isEmpty() : targets.size() == 0) {
        if (isSelfCheck() || (m_simulator && m_simulator->shouldIsolateHardwareWrites())) {
            interceptWriteIfIsolated(command, targets, mode);
            return;
        }
        if (expectation && !confirm)
            sendResolved(command, targets);
        else
            notify(tr("提示"), tr("没有可发送的目标连接"), NotifyType::Warning);
        return;
    }
    if (confirm && expectation && !replyChannelsAvailable(targets.links))
        return;

    const bool followsInputs = periodic && bool(readInputs);
    auto dispatch = [this, source = QPointer<HmiWidget>(senderGuard), command, targets, mode, intervalMs, expectation,
                     requiredRole, authGen, summary, readInputs = std::move(readInputs), onSent = std::move(onSent)] {
        if (!source || source->context() != this)
            return;
        if (m_accessControl && m_accessControl->isEnabled()) {
            m_accessControl->checkInactivityTimeout();
            if (!m_accessControl->isAuthorized(requiredRole)) {
                WriteTransaction deniedTx;
                deniedTx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
                deniedTx.actorRole = currentActorRole();
                deniedTx.actorSource = QStringLiteral("UI");
                deniedTx.actionKind = intervalMs > 0 ? QStringLiteral("periodic_start") : QStringLiteral("command_send");
                const QString pointName = linkedWritePointName(source);
                deniedTx.target = !pointName.isEmpty() ? pointName : summary;
                deniedTx.oldValue = currentPointValueText(pointName);
                deniedTx.newValue = commandSummary(command, mode);
                deniedTx.active = true;
                recordAudit(deniedTx, WriteOutcome::Denied, tr("权限不足：%1").arg(summary));
                notify(tr("权限不足"), tr("当前角色无权执行此操作"), NotifyType::Warning);
                return;
            }
        }
        if (intervalMs > 0) {
            if (!m_active)
                return;
            if (isSelfCheck() || (m_simulator && m_simulator->shouldIsolateHardwareWrites())) {
                interceptWriteIfIsolated(command, targets, mode);
                return;
            }
            const auto id = source->property("fhmiWidgetId").toString();
            if (m_periodic->running(id))
                return;
            const auto caption = (source->typeName() == QLatin1String("PushButton") ? source->text("text")
                                                                                  : source->text("title")).trimmed();
            const QString taskTitle = caption.isEmpty() ? id : caption;
            WriteTransaction tx;
            tx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
            tx.actorRole = currentActorRole();
            tx.actorSource = QStringLiteral("UI");
            tx.actionKind = QStringLiteral("periodic_start");
            tx.target = taskTitle;
            tx.newValue = commandSummary(command, mode);
            tx.active = true;
            QPointer<RuntimeContext> self(this);
            QString error;
            const bool started = m_periodic->start(id, taskTitle, command, mode, targets.links, intervalMs,
                                                   [this, source, onSent] {
                                                       if (source && source->context() == this && onSent)
                                                           onSent();
                                                   },
                                                   &error, readInputs, requiredRole, authGen);
            if (!self)
                return;
            const bool activeStart = started && self->m_periodic->running(id);
            self->recordAudit(tx, activeStart ? WriteOutcome::Submitted : WriteOutcome::Failed,
                              activeStart ? QStringLiteral("interval=%1ms").arg(intervalMs)
                                          : (!error.isEmpty() ? error : QStringLiteral("first_send_failed")));
            if (!started && !error.isEmpty())
                self->notify(tr("周期发送"), error, NotifyType::Warning);
            return;
        }
        if (!(commandTargets(command) == targets)) {
            notify(tr("提示"), tr("发送目标已变化，请重新下发"), NotifyType::Warning);
            return;
        }
        if (command.kind == EncodedCommand::Kind::Modbus &&
            !source->properties().value(ModbusWritePoint).toString().isEmpty()) {
            QString problem;
            const auto point = pointWriteProperties(source->properties(), source->typeName(), &problem);
            if (!point || point->value(QStringLiteral("commandTargetId")).toString() != command.route.connectionId ||
                point->value(QStringLiteral("commandEndpoint")).toString() != command.route.endpoint) {
                notify(tr("提示"), problem.isEmpty() ? tr("发送目标已变化，请重新下发") : problem, NotifyType::Warning);
                return;
            }
        }
        WriteTransaction tx;
        tx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
        tx.actorRole = currentActorRole();
        tx.actorSource = QStringLiteral("UI");
        tx.actionKind = QStringLiteral("command_send");
        const QString pointName = linkedWritePointName(source);
        tx.target = pointName;
        tx.oldValue = currentPointValueText(pointName);
        tx.active = true;
        const QScopedValueRollback<WriteTransaction> txGuard(m_activeWriteTx, tx);
        const bool sent = expectation ? sendAwaitingReply(command, targets, *expectation)
                                      : sendResolved(command, targets);
        if (sent && source && source->context() == this && onSent)
            onSent();
    };
    if (!confirm) {
        dispatch();
        return;
    }

    auto *dialog = new AppDialog(tr("确认下发"), commandDialogHost(senderGuard));
    dialog->setObjectName(QStringLiteral("sendConfirmationDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    const bool hasInputValues = !command.inputValues.isEmpty();
    const QSize panelSize = showDetails ? QSize(520, 440) : hasInputValues ? QSize(480, 350) : QSize(460, 275);
    dialog->setPreferredSize(panelSize);
    auto *question = new FluentQt::BodyLabel(periodic ? tr("确定每 %1 ms 发送一次吗？").arg(intervalMs)
                                                     : tr("确定发送这条命令吗？"), dialog->widget());
    if (followsInputs)
        question->setText(question->text() + u'\n' + tr("确认后发送首轮，后续每轮读取当时的输入值。"));
    question->setWordWrap(true);
    dialog->viewLayout()->addWidget(question);
    if (!showDetails) {
        auto *summaryLabel = new FluentQt::BodyLabel(
            tr("发送目标 %1\n操作 %2").arg(commandTargetLabels(command, targets).join(u'\n'), commandSummary(command, mode)),
            dialog->widget());
        summaryLabel->setTextFormat(Qt::PlainText);
        summaryLabel->setWordWrap(true);
        summaryLabel->setObjectName(QStringLiteral("sendConfirmationSummary"));
        dialog->viewLayout()->addWidget(summaryLabel);
    }
    if (showDetails || hasInputValues) {
        auto *details = new FluentQt::PlainTextEdit(dialog->widget());
        details->setObjectName(QStringLiteral("sendConfirmationDetails"));
        details->setAccessibleName(tr("下发详情"));
        details->setReadOnly(true);
        details->setTabChangesFocus(true);
        details->setPlainText(showDetails ? commandDetails(command, mode, commandTargetLabels(command, targets),
                                                        targets.links, periodic)
                                        : CommandEncoder::inputValuesText(command));
        dialog->viewLayout()->addWidget(details, 1);
    }
    dialog->yesButton()->setText(tr("确认发送"));
    dialog->yesButton()->setDefault(false);
    dialog->cancelButton()->setAutoDefault(true);
    dialog->cancelButton()->setDefault(true);

    m_sendConfirmation = dialog;
    m_sendConfirmationRequiredRole = requiredRole;
    connect(dialog, &QDialog::finished, this,
            [this, dialog, dispatch = std::move(dispatch)](int choice) {
                if (m_sendConfirmation != dialog)
                    return;
                m_sendConfirmation.clear();
                if (choice == QDialog::Accepted)
                    dispatch();
            });
    dialog->open();
    dialog->cancelButton()->setFocus(Qt::OtherFocusReason);
}

RuntimeContext::ReplyChannel RuntimeContext::replyChannel(const SendTarget &target)
{
    const bool addressed = target.link->isCan() || target.link->addressedModbusReplies();
    return {target.link.data(), addressed ? target.endpoint : QString()};
}

bool RuntimeContext::replyChannelsAvailable(const QList<SendTarget> &targets)
{
    pruneReplyWaits();
    for (const auto &target : targets) {
        if (m_replyWaits.contains(replyChannel(target))) {
            notify(tr("提示"), tr("正在等待设备回复，请稍候"), NotifyType::Warning);
            return false;
        }
    }
    return true;
}

bool RuntimeContext::sendAwaitingReply(const EncodedCommand &command, const CommandTargets &targets,
                                      const CommandEncoder::ReplyExpectation &expectation)
{
    if (!replyChannelsAvailable(targets.links))
        return false;

    // A link can deliver bytes inside its write. Keep the match, but report it only after the write succeeds.
    const WriteTransaction tx = makeCommandTransaction(command, targets);
    QList<QPair<ReplyChannel, QPointer<QTimer>>> armed;
    for (const auto &target : targets.links) {
        const auto channel = replyChannel(target);
        if (m_replyWaits.contains(channel))
            continue;
        auto *timer = new QTimer(this);
        timer->setSingleShot(true);
        timer->setTimerType(Qt::PreciseTimer);
        ReplyWait reply;
        reply.target = target;
        reply.commandEncoding = command.textEncoding;
        reply.expectation = expectation;
        reply.timer = timer;
        reply.auditTx = tx;
        if (command.kind == EncodedCommand::Kind::CanFrame) {
            reply.sentCanId = CanId{command.frame.id, command.frame.extended};
        } else if (command.kind == EncodedCommand::Kind::Can) {
            const auto *can = qobject_cast<CanLink *>(target.link.data());
            const auto set = can ? can->signalSet() : nullptr;
            if (const auto resolved = set ? set->target(command.can.target) : std::nullopt)
                reply.sentCanId = resolved->id;
            else
                reply.sentCanId = Can::parseId(command.can.target);
        }
        m_replyWaits.insert(channel, std::move(reply));
        armed.append({channel, QPointer(timer)});
        connect(timer, &QTimer::timeout, this, [this, channel, timer] {
            const auto wait = m_replyWaits.find(channel);
            if (wait == m_replyWaits.end() || wait->timer != timer)
                return;
            const bool current = wait->target.isCurrent();
            const WriteTransaction timedOutTx = wait->auditTx;
            wait->auditTx.active = false;
            removeReplyWait(wait);
            if (current) {
                recordAudit(timedOutTx, WriteOutcome::TimeoutUnknown, tr("设备无响应"));
                notify(tr("提示"), tr("设备无响应"), NotifyType::Warning);
            }
        });
    }

    const QScopedValueRollback<WriteTransaction> txGuard(m_activeWriteTx, tx);
    const bool sent = sendResolved(command, targets);
    for (const auto &[channel, timer] : armed) {
        const auto wait = m_replyWaits.find(channel);
        if (wait == m_replyWaits.end() || wait->timer != timer)
            continue;
        if (!sent) {
            wait->auditTx.active = false;
            removeReplyWait(wait);
        } else if (!wait->target.isCurrent()) {
            const WriteTransaction droppedTx = wait->auditTx;
            wait->auditTx.active = false;
            removeReplyWait(wait);
            if (droppedTx.active) {
                recordAudit(droppedTx, WriteOutcome::TimeoutUnknown, tr("连接已断开，等待回复已中止"));
            }
        } else if (wait->match == CommandEncoder::ReplyMatch::Pending) {
            timer->start(wait->udsExtended ? std::max(wait->expectation.timeoutMs, 5000) : wait->expectation.timeoutMs);
        } else {
            finishReplyWait(wait);
        }
    }
    return sent;
}

void RuntimeContext::onReplyBytes(const QByteArray &bytes, const DataSource &source)
{
    if (m_replyWaits.isEmpty() || bytes.isEmpty())
        return;
    auto *link = m_hub->sourceLink(source);
    if (!link)
        return;
    auto wait = m_replyWaits.find({link, source.endpoint});
    if (wait == m_replyWaits.end() && !source.endpoint.isEmpty())
        wait = m_replyWaits.find({link, {}});
    if (wait == m_replyWaits.end() || wait->expectation.canMode || !wait->target.isCurrent() ||
        wait->match != CommandEncoder::ReplyMatch::Pending)
        return;

    wait->buffer += bytes;
    if (wait->buffer.size() > 65536)
        wait->buffer = wait->buffer.right(32768);
    const auto &encoding = !wait->commandEncoding.isEmpty() && link->parserType() != QLatin1String("line")
        ? wait->commandEncoding : source.encoding;
    wait->match = wait->expectation.match(wait->buffer, encoding);
    if (wait->match != CommandEncoder::ReplyMatch::Pending && wait->timer->isActive())
        finishReplyWait(wait);
}

void RuntimeContext::onReplyCanFrame(const CanFrame &frame, const DataSource &source)
{
    if (m_replyWaits.isEmpty() || frame.rtr || frame.error)
        return;
    auto *link = qobject_cast<CanLink *>(m_hub->sourceLink(source));
    if (!link || link->isTransportWireFrame(frame))
        return;
    auto wait = m_replyWaits.find({link, source.endpoint});
    if (wait == m_replyWaits.end() || !wait->expectation.canMode || !wait->target.isCurrent() ||
        wait->match != CommandEncoder::ReplyMatch::Pending)
        return;

    const CanId id{frame.id, frame.extended};
    if (const auto &expected = wait->expectation.replyCanId) {
        const bool matchesJ1939 = frame.tpPackets && link->settings().isJ1939Tp() &&
            id.extended && expected->extended && J1939::nonPriorityKey(id.id) == J1939::nonPriorityKey(expected->id);
        if (id != *expected && !matchesJ1939)
            return;
    } else if (wait->sentCanId) {
        // A functional pairing may cover a range of IDs. Match it without expanding the range.
        const auto pairMatch = link->matchesIsoTpReplyId(*wait->sentCanId, id);
        const auto channel = link->settings().channel.trimmed();
        const bool loopbackEcho = link->settings().adapter == CanAdapter::Virtual && id == *wait->sentCanId &&
                                  (channel.isEmpty() || channel.compare(QLatin1String("loopback"), Qt::CaseInsensitive) == 0);
        if (!pairMatch.value_or(!loopbackEcho))
            return;
    }

    bool pending78 = false;
    wait->match = wait->expectation.matchCanPayload(frame.data, &pending78);
    if (pending78) {
        wait->udsExtended = true;
        if (wait->timer->isActive())
            wait->timer->start(std::max(wait->expectation.timeoutMs, 5000));
    } else if (wait->match != CommandEncoder::ReplyMatch::Pending && wait->timer->isActive()) {
        finishReplyWait(wait);
    }
}

void RuntimeContext::finishReplyWait(ReplyWaits::iterator wait)
{
    const bool success = wait->match == CommandEncoder::ReplyMatch::Success;
    const QString text = success ? wait->expectation.successText : wait->expectation.failureText;
    const WriteTransaction tx = wait->auditTx;
    wait->auditTx.active = false;
    removeReplyWait(wait);
    recordAudit(tx, success ? WriteOutcome::Verified : WriteOutcome::Rejected, text);
    notify(tr("提示"), text, success ? NotifyType::Success : NotifyType::Error);
}

RuntimeContext::ReplyWaits::iterator RuntimeContext::removeReplyWait(ReplyWaits::iterator wait)
{
    wait->timer->stop();
    wait->timer->deleteLater();
    return m_replyWaits.erase(wait);
}

void RuntimeContext::pruneReplyWaits(Link *closedLink, const QString &endpoint)
{
    if (m_replyWaits.isEmpty())
        return;
    const auto links = m_hub->connectedLinks();
    for (auto wait = m_replyWaits.begin(); wait != m_replyWaits.end();) {
        const auto &[link, waitEndpoint] = wait.key();
        const bool streamClosed = link == closedLink && (waitEndpoint.isEmpty() || waitEndpoint == endpoint);
        if (streamClosed || !wait->target.isCurrent() || !links.contains(link)) {
            const WriteTransaction droppedTx = wait->auditTx;
            wait->auditTx.active = false;
            wait = removeReplyWait(wait);
            if (droppedTx.active) {
                recordAudit(droppedTx, WriteOutcome::TimeoutUnknown, tr("连接已断开，等待回复已中止"));
            }
        } else {
            ++wait;
        }
    }
}

void RuntimeContext::clearReplyWaits()
{
    while (!m_replyWaits.isEmpty()) {
        auto wait = m_replyWaits.begin();
        const WriteTransaction droppedTx = wait->auditTx;
        wait->auditTx.active = false;
        removeReplyWait(wait);
        if (droppedTx.active) {
            recordAudit(droppedTx, WriteOutcome::TimeoutUnknown, tr("连接已断开，等待回复已中止"));
        }
    }
}

bool RuntimeContext::send(const CommandResult &result, QList<QByteArray> *sent)
{
    return dispatch(result, sent, m_stoppingAutomation);
}

void RuntimeContext::sendMomentaryRelease(const CommandResult &release)
{
    dispatch(release, nullptr, true);
}

bool RuntimeContext::dispatch(const CommandResult &result, QList<QByteArray> *sent, bool trackPendingWrite,
                              QString *errorOut)
{
    clearLastWriteIsolated();
    if (!result.command) {
        if (errorOut)
            *errorOut = result.error.isEmpty() ? tr("发送指令配置无效") : result.error;
        else if (!result.error.isEmpty())
            notify(tr("提示"), result.error, NotifyType::Error);
        return false;
    }
    auto command = *result.command;
    QString error;
    const auto target = resolveCommandRoute(command, &error);
    if (!target) {
        if (errorOut)
            *errorOut = error.isEmpty() ? tr("无可用发送连接") : error;
        else
            notify(tr("提示"), error, NotifyType::Warning);
        return false;
    }
    command.route = *target;
    const auto targets = commandTargets(command);
    if (trackPendingWrite) {
        for (const auto &link : targets.links)
            if (!m_pendingLinks.contains(link))
                m_pendingLinks.append(link);
        if (targets.s7Session)
            m_pendingS7Sessions.insert(target->connectionId, targets.s7Session);
        if (targets.opcuaSession)
            m_pendingOpcUaSessions.insert(target->connectionId, targets.opcuaSession);
        if (targets.sessionToken)
            m_pendingSessionWrites.insert(sessionAuditKey(targets.sessionProtocol, target->connectionId),
                                          targets.sessionToken);
    }
    const bool accepted = sendResolved(command, targets, sent, errorOut);
    if (trackPendingWrite && hasPendingWrites() && !m_writeDrainTimer->isActive())
        m_writeDrainTimer->start();
    return accepted;
}

bool RuntimeContext::hasPendingWrites()
{
    m_pendingLinks.removeIf([](const SendTarget &target) {
        if (!target.isCurrent())
            return true;
        return !target.link->hasPendingWrite(target.endpoint) &&
               !(target.link->parsesModbus() && target.link->modbusMaster(target.endpoint)->hasUnsentWrite());
    });
    m_pendingS7Sessions.removeIf([this](auto entry) { return !m_s7->hasPendingWrites(entry.key(), entry.value()); });
    m_pendingOpcUaSessions.removeIf([this](auto entry) { return !m_opcua->hasPendingWrites(entry.key(), entry.value()); });
    m_pendingSessionWrites.removeIf([this](auto entry) {
        const qsizetype sep = entry.key().indexOf(QLatin1Char('|'));
        if (sep <= 0)
            return true;
        const QString proto = entry.key().left(sep);
        const QString id = entry.key().mid(sep + 1);
        IPointSession *session = pointSession(proto);
        return !session || !session->hasPendingWrites(id, entry.value());
    });
    return !m_pendingLinks.isEmpty() || !m_pendingS7Sessions.isEmpty() || !m_pendingOpcUaSessions.isEmpty() ||
           !m_pendingSessionWrites.isEmpty();
}

void RuntimeContext::flushPendingWrites()
{
    if (!hasPendingWrites())
        return;
    // A final Modbus write can be queued behind a request or waiting for the read half of an FC06 bit write.
    // Keep the original sessions alive for pending transfers, with a bounded wait on a lost peer.
    QEventLoop loop;
    connect(m_writeDrainTimer, &QTimer::timeout, &loop, [this, &loop] {
        if (!m_writeDrainTimer->isActive())
            loop.quit();
    });
    m_writeDrainTimer->start();
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (hasPendingWrites())
        notify(tr("提示"), tr("停止运行时仍有写入命令待发送，请检查设备状态"), NotifyType::Warning);
}

bool RuntimeContext::interceptWriteIfIsolated(const EncodedCommand &command, const CommandTargets &targets,
                                              const QString &mode)
{
    if (isSelfCheck()) {
        const QStringList labels = commandTargetLabels(command, targets);
        QString targetText = labels.isEmpty() ? commandTargetText(command.kind, command.route)
                                              : labels.join(QStringLiteral(", "));
        if (targetText.trimmed().isEmpty())
            targetText = tr("未指定设备");
        const QString summary = commandSummary(command, mode);
        WriteTransaction tx = makeCommandTransaction(command, targets, mode);
        if (tx.target.isEmpty()) {
            tx.target = targetText;
        }
        if (tx.newValue.isEmpty()) {
            tx.newValue = summary;
        }
        recordAudit(tx, WriteOutcome::Isolated, tr("自检模式已隔离真实设备写入"));
        emit writeIsolated(targetText, summary);
        return true;
    }
    if (!m_simulator || !m_simulator->shouldIsolateHardwareWrites())
        return false;
    tryLoopbackIsolatedWrite(command);
    const QStringList labels = commandTargetLabels(command, targets);
    QString targetText = labels.isEmpty() ? commandTargetText(command.kind, command.route) : labels.join(QStringLiteral(", "));
    if (targetText.trimmed().isEmpty())
        targetText = tr("未指定设备");
    const QString summary = commandSummary(command, mode);
    WriteTransaction tx = makeCommandTransaction(command, targets, mode);
    if (tx.target.isEmpty()) {
        tx.target = targetText;
    }
    if (tx.newValue.isEmpty()) {
        tx.newValue = summary;
    }
    recordAudit(tx, WriteOutcome::Isolated, tr("模拟写入隔离已拦截对真实设备的发送"));
    emit writeIsolated(targetText, summary);
    const qint64 t = now();
    if (t - m_lastIsolationToastMs >= 1500) {
        m_lastIsolationToastMs = t;
        notify(tr("模拟隔离"), tr("[模拟隔离] 已拦截发送至 %1").arg(targetText), NotifyType::Warning, 2000);
    }
    return true;
}

void RuntimeContext::tryLoopbackIsolatedWrite(const EncodedCommand &command)
{
    if (!m_simulator || !m_simulator->loopbackWritesToManualPoints())
        return;
    if (command.kind == EncodedCommand::Kind::S7) {
        const auto &point = command.s7.point;
        // S7::encodeValue writes BOOL command payloads in bit 0 (S7WLBit), regardless of destination bit offset.
        const QVariant decoded = S7::decodeValue(command.s7.bytes.constData(), command.s7.bytes.size(), point.type, 0);
        if (!decoded.isValid())
            return;
        for (const BindingEntry &binding : m_bindings) {
            if (binding.projectPoint.isEmpty() || !binding.s7)
                continue;
            if (!command.route.connectionId.isEmpty() && !binding.sourceCardId.isEmpty() &&
                binding.sourceCardId != command.route.connectionId)
                continue;
            if (binding.s7->address.canonical == point.address.canonical && binding.s7->type.name == point.type.name) {
                const QVariant value = binding.evaluateStrict(decoded);
                if (value.isValid())
                    m_simulator->handleIsolatedPointWrite(binding.projectPoint, value);
            }
        }
        return;
    }
    if (command.kind == EncodedCommand::Kind::OpcUa) {
        const auto &point = command.opcua.point;
        const QVariant &decoded = command.opcua.value;
        if (!decoded.isValid())
            return;
        for (const BindingEntry &binding : m_bindings) {
            if (binding.projectPoint.isEmpty() || !binding.opcua)
                continue;
            if (!command.route.connectionId.isEmpty() && !binding.sourceCardId.isEmpty() &&
                binding.sourceCardId != command.route.connectionId)
                continue;
            if (binding.opcua->nodeId.canonical == point.nodeId.canonical) {
                const QVariant value = binding.evaluateStrict(decoded);
                if (value.isValid())
                    m_simulator->handleIsolatedPointWrite(binding.projectPoint, value);
            }
        }
        return;
    }
    if (const QString proto = protocolIdForCommandKind(command.kind); !proto.isEmpty()) {
        const QVariant &decoded = command.pointWrite.value;
        if (!decoded.isValid())
            return;
        const QString targetId =
            command.route.connectionId.isEmpty() ? command.pointWrite.targetId : command.route.connectionId;
        QString matchAddress = command.pointWrite.address;
        if (command.kind == EncodedCommand::Kind::Mc) {
            if (const auto mcPoint = Mc::point(command.pointWrite.extra))
                matchAddress = mcPoint->sampleAddress();
        } else if (command.kind == EncodedCommand::Kind::Scpi) {
            if (const auto scpiPoint = Scpi::point(command.pointWrite.extra))
                matchAddress = scpiPoint->sampleAddress();
        } else if (command.kind == EncodedCommand::Kind::Ads) {
            if (const auto adsPoint = Ads::point(command.pointWrite.extra))
                matchAddress = adsPoint->sampleAddress();
        }
        const QString exactKey =
            pointSessionMatchKey(proto, targetId, matchAddress, command.pointWrite.dataType);
        if (const auto boundIt = m_sessionBindings.constFind(exactKey); boundIt != m_sessionBindings.constEnd()) {
            for (const size_t idx : *boundIt) {
                const auto &binding = m_bindings[idx];
                if (binding.projectPoint.isEmpty())
                    continue;
                const QVariant value = binding.evaluateStrict(decoded);
                if (value.isValid())
                    m_simulator->handleIsolatedPointWrite(binding.projectPoint, value);
            }
        }
        return;
    }
    if (command.kind != EncodedCommand::Kind::Modbus)
        return;
    const auto &req = command.modbus;
    const auto resolveFallbackSlave = [this](const QString &connectionId) -> int {
        if (!connectionId.isEmpty() && !connectionId.startsWith(QLatin1Char('*'))) {
            for (Link *link : m_hub->connectedLinks({connectionId, {}})) {
                if (link && link->parsesModbus())
                    return m_poller->settings(link).fallbackSlave;
            }
            for (const QJsonValue &entry : m_connectionCards) {
                const QJsonObject card = entry.toObject();
                if (card.value(QStringLiteral("id")).toString() == connectionId) {
                    const QJsonObject props = card.value(QStringLiteral("properties")).toObject();
                    return std::clamp(props.value(QStringLiteral("modbusSlave")).toInt(1), 1, 247);
                }
            }
        }
        return 1;
    };
    for (const BindingEntry &binding : m_bindings) {
        if (binding.projectPoint.isEmpty() || binding.parseMode != ParseMode::Modbus)
            continue;
        if (!command.route.connectionId.isEmpty() && !command.route.isBroadcast() && !binding.sourceCardId.isEmpty() &&
            binding.sourceCardId != command.route.connectionId)
            continue;
        if (!command.route.endpoint.isEmpty() && !binding.sourceEndpoint.isEmpty() &&
            binding.sourceEndpoint != command.route.endpoint)
            continue;
        const int expectedSlave =
            binding.mbSlaveFilter >= 0
                ? binding.mbSlaveFilter
                : resolveFallbackSlave(!binding.sourceCardId.isEmpty() && !binding.sourceCardId.startsWith(QLatin1Char('*'))
                                           ? binding.sourceCardId
                                           : command.route.connectionId);
        if (expectedSlave != req.slave)
            continue;
        const QString area = ModbusArea::prefix(binding.mbArea);
        QVariant raw;
        if (req.func == 5 && area == QLatin1String("co") && binding.mbRegIndex == req.address) {
            raw = QVariant(req.value != 0 ? 1 : 0);
        } else if (req.func == 6 && area == QLatin1String("hr") && binding.mbRegIndex == req.address) {
            if (req.writesBit()) {
                if (binding.mbBit != req.bit)
                    continue;
                const auto cur = bindingInteger(m_data->sample(binding.projectPoint).value).value_or(0);
                if (req.bitAction == ModbusBitAction::Set)
                    raw = 1;
                else if (req.bitAction == ModbusBitAction::Clear)
                    raw = 0;
                else
                    raw = (cur == 0 ? 1 : 0);
            } else if (binding.mbBit < 0 && CommandEncoder::registerCount(binding.mbDataType) == 1) {
                raw = decodeModbusRegisters({quint16(req.value & 0xFFFF)}, binding.mbDataType, binding.mbRegOrder,
                                            binding.mbScale, binding.mbOffset);
            }
        } else if (req.func == 16 && area == QLatin1String("hr") && binding.mbBit < 0) {
            const int count = CommandEncoder::registerCount(binding.mbDataType);
            const int offset = binding.mbRegIndex - req.address;
            if (count > 0 && offset >= 0 && offset + count <= req.registers.size()) {
                QList<quint16> slice;
                slice.reserve(count);
                for (int i = 0; i < count; ++i)
                    slice.append(req.registers.at(offset + i));
                raw = decodeModbusRegisters(std::move(slice), binding.mbDataType, binding.mbRegOrder, binding.mbScale,
                                            binding.mbOffset);
            }
        }
        if (raw.isValid()) {
            const QVariant value = binding.evaluateStrict(raw);
            if (value.isValid())
                m_simulator->handleIsolatedPointWrite(binding.projectPoint, value);
        }
    }
}

bool RuntimeContext::writeDataPoint(const QString &pointName, const QVariant &value, QString *error,
                                    const QString &actor)
{
    return writeDataPointInternal(pointName, value, error, actor, WriteActor::User);
}

bool RuntimeContext::writeDataPointFromAutomation(const QString &pointName, const QVariant &value, QString *error)
{
    return writeDataPointInternal(pointName, value, error, tr("联动规则"), WriteActor::Automation);
}

bool RuntimeContext::writeDataPointFromSequencer(const QString &pointName, const QVariant &value, bool isCleanup,
                                                 QString *error)
{
    return writeDataPointInternal(pointName, value, error, tr("测试序列"), WriteActor::TestSequencer, isCleanup);
}

bool RuntimeContext::writeDataPointInternal(const QString &pointName, const QVariant &value, QString *error,
                                            const QString &actor, WriteActor actorKind, bool isCleanup)
{
    clearLastWriteIsolated();
    const auto setErr = [error](const QString &msg) {
        if (error)
            *error = msg;
        return false;
    };
    const QJsonObject point = findDataPoint(m_projectLogic, pointName);
    if (point.isEmpty())
        return setErr(tr("数据点 %1 不存在").arg(pointName));

    const bool automation = (actorKind == WriteActor::Automation);
    const bool recipe = (actorKind == WriteActor::Recipe);
    const bool sequencer = (actorKind == WriteActor::TestSequencer);
    const QString actorLabel = actor.trimmed().isEmpty() ? tr("运行时写入") : actor.trimmed();
    const QString oldValue = currentPointValueText(pointName);
    const QString newValue = value.typeId() == QMetaType::Bool
                                 ? (value.toBool() ? QStringLiteral("true") : QStringLiteral("false"))
                                 : dataPointCommandText(value);

    WriteTransaction tx;
    tx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
    tx.actorRole = automation ? QStringLiteral("system") : currentActorRole();
    tx.actorSource = automation ? QStringLiteral("Automation")
                                : (recipe ? QStringLiteral("Recipe")
                                          : (sequencer ? QStringLiteral("TestSequencer") : QStringLiteral("UI")));
    tx.target = pointName;
    tx.oldValue = oldValue;
    tx.newValue = newValue;
    tx.active = true;

    const bool isParam = isProjectParameter(point);
    if (!automation && !(sequencer && isCleanup) && m_accessControl && m_accessControl->isEnabled()) {
        m_accessControl->checkInactivityTimeout();
        const AccessRole required =
            (isParam && !recipe && !sequencer) ? parameterWriteRequiredRole(pointName) : AccessRole::Operator;
        if (!m_accessControl->isAuthorized(required)) {
            tx.actionKind = isParam ? QStringLiteral("set_parameter") : QStringLiteral("write_point");
            if (isParam && !recipe && !sequencer) {
                tx.actorSource = QStringLiteral("Parameter");
            }
            const QString msg = tr("当前角色无权执行此操作");
            recordAudit(tx, WriteOutcome::Denied, msg);
            return setErr(msg);
        }
    }

    if (isParam) {
        tx.actionKind = QStringLiteral("set_parameter");
        if (!automation && !recipe && !sequencer) {
            tx.actorSource = QStringLiteral("Parameter");
        }
        const QScopedValueRollback<QString> actorGuard(m_currentParameterActor, actorLabel);
        if (!m_data->setParameter(pointName, newValue)) {
            const QString msg = tr("工程参数 %1 写入失败").arg(pointName);
            recordAudit(tx, WriteOutcome::Failed, msg);
            return setErr(msg);
        }
        recordAudit(tx, WriteOutcome::Acknowledged, tr("设置参数 %1 = %2").arg(pointName, newValue));
        return true;
    }

    tx.actionKind = QStringLiteral("write_point");
    const QJsonObject props = automationWriteProperties(point);
    if (props.isEmpty()) {
        const QString msg = tr("数据点 %1 不支持直接写入").arg(pointName);
        recordAudit(tx, WriteOutcome::Failed, msg);
        return setErr(msg);
    }

    const bool s7 = props.contains(S7WritePoint);
    const bool opcua = props.contains(OpcUaWritePoint);
    const bool mc = props.contains(McWritePoint);
    const bool scpi = props.contains(ScpiWritePoint);
    const bool plugin = props.contains(PluginWritePoint);
    const bool ads = props.contains(AdsWritePoint);
    QString resolveErr;
    auto resolved = pointWriteProperties(
        props, (s7 || opcua || mc || scpi || plugin || ads) ? u"LineEdit" : u"PushButton", &resolveErr);
    if (!resolved) {
        const QString msg = resolveErr.isEmpty() ? tr("无法解析数据点 %1 的写入通道").arg(pointName) : resolveErr;
        recordAudit(tx, WriteOutcome::Failed, msg);
        return setErr(msg);
    }

    std::optional<QString> argument = dataPointCommandText(value);
    CommandResult result;
    if (s7) {
        result = CommandEncoder::s7FromProperties(*resolved, argument);
    } else if (opcua) {
        if (value.typeId() == QMetaType::Bool)
            argument = value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        result = CommandEncoder::opcuaFromProperties(*resolved, argument);
    } else if (mc) {
        if (value.typeId() == QMetaType::Bool)
            argument = value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        result = CommandEncoder::mcFromProperties(*resolved, argument);
    } else if (scpi) {
        if (value.typeId() == QMetaType::Bool)
            argument = value.toBool() ? QStringLiteral("1") : QStringLiteral("0");
        result = CommandEncoder::scpiFromProperties(*resolved, argument);
    } else if (plugin) {
        if (value.typeId() == QMetaType::Bool)
            argument = value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        result = CommandEncoder::pluginFromProperties(*resolved, argument);
    } else if (ads) {
        if (value.typeId() == QMetaType::Bool)
            argument = value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        result = CommandEncoder::adsFromProperties(*resolved, argument);
    } else {
        const bool bit = CommandEncoder::modbusBit(*resolved) >= 0;
        if (bit || CommandEncoder::functionCode(resolved->value(QStringLiteral("mbFunc")).toString()) == 5) {
            const auto truth = bindingBoolean(value);
            if (!truth) {
                const QString msg = tr("数据点 %1 需要布尔值 (0/1/true/false)").arg(pointName);
                recordAudit(tx, WriteOutcome::Failed, msg);
                return setErr(msg);
            }
            if (bit) {
                resolved->insert(QStringLiteral("mbBitAction"),
                                 *truth ? QStringLiteral("置位") : QStringLiteral("复位")); // i18n: value
                argument.reset();
            } else {
                argument = QString::number(*truth ? 1 : 0);
            }
        }
        result = CommandEncoder::modbusFromProperties(*resolved, argument);
    }

    if (!result.command) {
        const QString msg = result.error.isEmpty() ? tr("无法编码数据点 %1 的写入命令").arg(pointName) : result.error;
        recordAudit(tx, WriteOutcome::Failed, msg);
        return setErr(msg);
    }

    auto command = *result.command;
    QString routeErr;
    const auto target = resolveCommandRoute(command, &routeErr);
    if (!target) {
        const QString msg = routeErr.isEmpty() ? tr("数据点 %1 无可用发送连接").arg(pointName) : routeErr;
        recordAudit(tx, WriteOutcome::Failed, msg);
        return setErr(msg);
    }

    command.route = *target;
    const auto targets = commandTargets(command);
    if (m_stoppingAutomation) {
        for (const auto &link : targets.links)
            if (!m_pendingLinks.contains(link))
                m_pendingLinks.append(link);
        if (targets.s7Session)
            m_pendingS7Sessions.insert(target->connectionId, targets.s7Session);
        if (targets.opcuaSession)
            m_pendingOpcUaSessions.insert(target->connectionId, targets.opcuaSession);
        if (targets.sessionToken)
            m_pendingSessionWrites.insert(sessionAuditKey(targets.sessionProtocol, target->connectionId),
                                          targets.sessionToken);
    }
    QString sendErr;
    bool accepted = false;
    {
        const QScopedValueRollback<WriteTransaction> txGuard(m_activeWriteTx, tx);
        accepted = sendResolved(command, targets, nullptr, &sendErr);
    }
    if (m_stoppingAutomation && hasPendingWrites() && !m_writeDrainTimer->isActive())
        m_writeDrainTimer->start();
    if (!accepted)
        return setErr(sendErr.isEmpty() ? tr("数据点 %1 写入未送达").arg(pointName) : sendErr);

    emit operationPerformed(actorLabel, pointName,
                            tr("写入数据点 %1 = %2").arg(pointName, dataPointCommandText(value)));
    return true;
}

bool RuntimeContext::sendResolved(const EncodedCommand &command, const CommandTargets &targets,
                                  QList<QByteArray> *sent, QString *errorOut)
{
    clearLastWriteIsolated();
    if (interceptWriteIfIsolated(command, targets)) {
        m_lastWriteIsolated = !isSelfCheck();
        if (errorOut)
            *errorOut = isSelfCheck() ? tr("自检模式已隔离真实设备写入") : tr("模拟写入隔离已拦截对真实设备的发送");
        return false;
    }
    WriteTransaction tx = makeCommandTransaction(command, targets);
    QString error;
    if (command.kind == EncodedCommand::Kind::S7) {
        auto write = command.s7;
        write.targetId = command.route.connectionId;
        tx.sendSession = targets.s7Session ? targets.s7Session : m_s7->sendSession(write.targetId);
        if (!m_s7->write(write, &error)) {
            recordAudit(tx, WriteOutcome::Failed, error);
            if (errorOut)
                *errorOut = error;
            else
                notify(tr("S7 写入"), error, NotifyType::Warning);
            return false;
        }
        if (tx.operationId.isEmpty())
            tx.operationId = QStringLiteral("async-%1").arg(++m_asyncOpSeq);
        recordAudit(tx, WriteOutcome::Submitted, commandSummary(command, {}));
        m_pendingS7Audits[write.targetId].append(tx);
        m_lastWriteOperationId = tx.operationId;
        m_lastWriteWasAsync = true;
        if (sent)
            sent->append(write.bytes);
        if (!errorOut) {
            const QStringList labels = commandTargetLabels(command, targets);
            emit operationPerformed(tr("操作指令"), labels.join(QStringLiteral(", ")), commandSummary(command, {}));
        }
        return true;
    }
    if (command.kind == EncodedCommand::Kind::OpcUa) {
        auto write = command.opcua;
        write.targetId = command.route.connectionId;
        tx.sendSession = targets.opcuaSession ? targets.opcuaSession : m_opcua->sendSession(write.targetId);
        if (!m_opcua->write(write, &error)) {
            recordAudit(tx, WriteOutcome::Failed, error);
            if (errorOut)
                *errorOut = error;
            else
                notify(tr("OPC UA 写入"), error, NotifyType::Warning);
            return false;
        }
        if (tx.operationId.isEmpty())
            tx.operationId = QStringLiteral("async-%1").arg(++m_asyncOpSeq);
        recordAudit(tx, WriteOutcome::Submitted, commandSummary(command, {}));
        m_pendingOpcUaAudits[write.targetId].append(tx);
        m_lastWriteOperationId = tx.operationId;
        m_lastWriteWasAsync = true;
        if (!errorOut) {
            const QStringList labels = commandTargetLabels(command, targets);
            emit operationPerformed(tr("操作指令"), labels.join(QStringLiteral(", ")), commandSummary(command, {}));
        }
        return true;
    }
    if (const QString proto = protocolIdForCommandKind(command.kind); !proto.isEmpty()) {
        IPointSession *session = pointSession(proto);
        auto write = command.pointWrite;
        write.protocolId = proto;
        write.targetId = command.route.connectionId;
        tx.sendSession = targets.sessionToken ? targets.sessionToken : (session ? session->sendSession(write.targetId) : 0);
        if (!session || !session->write(write, &error)) {
            if (error.isEmpty())
                error = tr("%1连接不可用").arg(protocolDisplayTitle(proto));
            recordAudit(tx, WriteOutcome::Failed, error);
            if (errorOut)
                *errorOut = error;
            else
                notify(protocolDisplayTitle(proto), error, NotifyType::Warning);
            return false;
        }
        if (tx.operationId.isEmpty())
            tx.operationId = QStringLiteral("async-%1").arg(++m_asyncOpSeq);
        recordAudit(tx, WriteOutcome::Submitted, commandSummary(command, {}));
        m_pendingSessionAudits[sessionAuditKey(proto, write.targetId)].append(tx);
        m_lastWriteOperationId = tx.operationId;
        m_lastWriteWasAsync = true;
        if (!errorOut) {
            const QStringList labels = commandTargetLabels(command, targets);
            emit operationPerformed(tr("操作指令"), labels.join(QStringLiteral(", ")), commandSummary(command, {}));
        }
        return true;
    }
    int accepted = 0;
    for (const auto &slave : targets.slaves)
        if (slave && slave->execute(command.modbus))
            ++accepted;

    accepted += m_hub->send(command, targets.links, sent, &error);
    if (accepted == 0) {
        const auto message = !error.isEmpty() ? error : m_hub->isConnected() ? tr("没有链路接收该命令")
                                                                         : tr("未连接，命令未发送");
        recordAudit(tx, WriteOutcome::Failed, message);
        if (errorOut)
            *errorOut = message;
        else
            notify(tr("提示"), message, error.isEmpty() ? NotifyType::Warning : NotifyType::Error);
        return false;
    }
    if (accepted != targets.size()) {
        auto message = tr("仅 %1/%2 个发送目标已提交").arg(accepted).arg(targets.size());
        if (!error.isEmpty())
            message += u'\n' + error;
        recordAudit(tx, WriteOutcome::Failed, message);
        if (errorOut)
            *errorOut = message;
        else
            notify(tr("提示"), message, NotifyType::Warning);
        return false;
    }
    const WriteOutcome sendOutcome =
        (targets.links.isEmpty() && !targets.slaves.isEmpty()) ? WriteOutcome::Acknowledged : WriteOutcome::Submitted;
    recordAudit(tx, sendOutcome, commandSummary(command, {}));
    if (!errorOut) {
        const QStringList labels = commandTargetLabels(command, targets);
        emit operationPerformed(tr("操作指令"), labels.join(QStringLiteral(", ")), commandSummary(command, {}));
    }
    return true;
}

void RuntimeContext::writeModbusSlaves(const HmiWidget *widget, double value, bool sendsCommand)
{
    if (sendsCommand || !widget || isSelfCheck())
        return;
    const QString id = widget->property("fhmiWidgetId").toString();
    if (id.isEmpty())
        return;
    const auto hasWritableSlaveTarget = [&](const BindingEntry &target) {
        if (target.parseMode != ParseMode::Modbus || target.mbAccess == u"R" || !target.expression.trimmed().isEmpty())
            return false;
        const QString table = ModbusArea::prefix(target.mbArea);
        if (table.isEmpty())
            return false;
        const auto slaves = m_hub->modbusSlaves(target.route());
        return slaves.size() == 1 &&
               (target.mbSlaveFilter < 0 || slaves.first()->settings().slave == target.mbSlaveFilter);
    };
    if (m_simulator && m_simulator->shouldIsolateHardwareWrites()) {
        bool matchedSlaveTarget = false;
        bool loopedBack = false;
        for (const BindingEntry &binding : m_bindings) {
            if (binding.widgetId != id || !binding.expression.trimmed().isEmpty())
                continue;
            if (binding.parseMode == ParseMode::Modbus) {
                matchedSlaveTarget |= hasWritableSlaveTarget(binding);
            } else if (binding.parseMode == ParseMode::DataPoint && !binding.key.isEmpty()) {
                for (const BindingEntry &pointBinding : m_bindings) {
                    if (pointBinding.projectPoint == binding.key && hasWritableSlaveTarget(pointBinding))
                        matchedSlaveTarget = true;
                }
                if (m_simulator->handleIsolatedPointWrite(binding.key, value))
                    loopedBack = true;
            }
        }
        if (matchedSlaveTarget || loopedBack) {
            WriteTransaction tx;
            tx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
            tx.actorRole = currentActorRole();
            tx.actorSource = QStringLiteral("UI");
            tx.actionKind = QStringLiteral("modbus_slave_write");
            tx.target = id;
            tx.newValue = QString::number(value);
            tx.active = true;
            recordAudit(tx, WriteOutcome::Isolated, tr("模拟写入隔离已拦截本地从站写入"));
            emit writeIsolated(id, QString::number(value));
            const qint64 t = now();
            if (t - m_lastIsolationToastMs >= 1500) {
                m_lastIsolationToastMs = t;
                notify(tr("模拟隔离"), tr("[模拟隔离] 已拦截发送至 %1").arg(id), NotifyType::Warning, 2000);
            }
        }
        return;
    }

    bool anyWritableTarget = false;
    for (const BindingEntry &binding : m_bindings) {
        if (binding.widgetId != id || !binding.expression.trimmed().isEmpty())
            continue;
        if (binding.parseMode == ParseMode::Modbus) {
            if (hasWritableSlaveTarget(binding)) {
                anyWritableTarget = true;
                break;
            }
        } else if (binding.parseMode == ParseMode::DataPoint && !binding.key.isEmpty()) {
            for (const BindingEntry &pointBinding : m_bindings) {
                if (pointBinding.projectPoint == binding.key && hasWritableSlaveTarget(pointBinding)) {
                    anyWritableTarget = true;
                    break;
                }
            }
            if (anyWritableTarget)
                break;
        }
    }
    if (!anyWritableTarget)
        return;

    QPointer<RuntimeContext> selfGuard(this);
    QPointer<const HmiWidget> widgetGuard(widget);
    if (m_accessControl && m_accessControl->isEnabled()) {
        const QString summary = widgetActionSummary(widget, QString::number(value));
        if (!authorizeWidgetAction(widget, summary)) {
            if (!selfGuard)
                return;
            WriteTransaction deniedTx;
            deniedTx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
            deniedTx.actorRole = currentActorRole();
            deniedTx.actorSource = QStringLiteral("UI");
            deniedTx.actionKind = QStringLiteral("modbus_slave_write");
            deniedTx.target = id;
            deniedTx.newValue = QString::number(value);
            deniedTx.active = true;
            recordAudit(deniedTx, WriteOutcome::Denied, tr("权限不足：%1").arg(summary));
            notify(tr("权限不足"), tr("当前角色无权执行此操作"), NotifyType::Warning);
            return;
        }
        if (!selfGuard || !widgetGuard || widgetGuard->context() != this)
            return;
    }

    // Re-resolve bindings and slaves fresh after any modal authorization dialog.
    const auto writeEntry = [&](const BindingEntry &target) {
        if (target.parseMode != ParseMode::Modbus || target.mbAccess == u"R" || !target.expression.trimmed().isEmpty())
            return;
        const QString table = ModbusArea::prefix(target.mbArea);
        if (table.isEmpty())
            return;
        const auto route = target.route();
        const auto slaves = m_hub->modbusSlaves(route);
        if (slaves.size() != 1)
            return;
        ModbusSlave *slave = slaves.first();
        if (target.mbSlaveFilter < 0 || slave->settings().slave == target.mbSlaveFilter) {
            bool ok = false;
            QString detail = QStringLiteral("%1[%2]").arg(table).arg(target.mbRegIndex);
            if ((table == QLatin1String("hr") || table == QLatin1String("ir")) &&
                target.mbBit >= 0 && target.mbBit <= 15) {
                ok = slave->writeBit(table, target.mbRegIndex, target.mbBit,
                                     value != 0 ? ModbusBitAction::Set : ModbusBitAction::Clear);
            } else if ((table == u"hr" || table == u"ir") && (target.mbScale != 1.0 || target.mbOffset != 0.0)) {
                QString error;
                const auto words = CommandEncoder::modbusRegisters(QString::number(value, 'g', 17), target.mbDataType,
                    target.mbRegOrder, &error, target.mbScale, target.mbOffset);
                if (words) {
                    ok = slave->write(table, target.mbRegIndex, *words);
                } else {
                    ok = false;
                    detail = error;
                    notify(tr("提示"), error, NotifyType::Warning);
                }
            } else {
                ok = slave->writeValue(table, target.mbRegIndex, value, target.mbDataType, target.mbRegOrder);
            }
            WriteTransaction tx;
            tx.operationId = m_auditStore ? m_auditStore->nextOperationId() : QString();
            tx.actorRole = currentActorRole();
            tx.actorSource = QStringLiteral("UI");
            tx.actionKind = QStringLiteral("modbus_slave_write");
            tx.target = id;
            tx.newValue = QString::number(value);
            tx.active = true;
            recordAudit(tx, ok ? WriteOutcome::Acknowledged : WriteOutcome::Failed, detail);
        }
    };
    const std::vector<BindingEntry> bindingsSnapshot = m_bindings;
    for (const BindingEntry &binding : bindingsSnapshot) {
        if (binding.widgetId != id || !binding.expression.trimmed().isEmpty())
            continue;
        if (binding.parseMode == ParseMode::Modbus) {
            writeEntry(binding);
        } else if (binding.parseMode == ParseMode::DataPoint && !binding.key.isEmpty()) {
            for (const BindingEntry &pointBinding : bindingsSnapshot) {
                if (pointBinding.projectPoint == binding.key)
                    writeEntry(pointBinding);
            }
        }
    }
}

void RuntimeContext::notify(const QString &title, const QString &content, const QString &type, int durationMs)
{
    emit notificationRequested(title, content, type, durationMs);
}

void RuntimeContext::onUnit(const QByteArray &bytes, const Message &message, const DataSource &source)
{
    if (!m_active)
        return;
    // A frame and its decoded fields are one update, even when points use different binding modes.
    if (!bytes.isEmpty())
        applyRaw(bytes, source, message.isEmpty());
    if (!message.isEmpty()) {
        {
            const QScopedValueRollback<bool> deferGuard(m_deferExternalTimerSamples, true);
            applyMessage(message, source);
        }
        m_data->evaluate();
        flushDeferredExternalTimerSamples();
    }
}

void RuntimeContext::applyParsedBinding(const BindingEntry &binding, const Message &message, const DataSource &source)
{
    if (!acceptsMessage(binding, message, source))
        return;
    const QVariant value = binding.extractFromParsed(message);
    const bool special = binding.typeName == QLatin1String("DigitalTimingChart") ||
                         binding.typeName == QLatin1String("RotaryEncoder") ||
                         binding.typeName == QLatin1String("StatusWordPanel") ||
                         binding.typeName == QLatin1String("BmsCellMatrix") ||
                         binding.typeName == QLatin1String("DcPowerSupply") ||
                         binding.typeName == QLatin1String("Timer");
    bool explicitlyPresent = (special || !binding.projectPoint.isEmpty()) &&
                             binding.parseMode == ParseMode::KeyValue && message.contains(binding.key);
    if ((special || !binding.projectPoint.isEmpty()) && (!value.isValid() || value.isNull()) &&
        binding.parseMode == ParseMode::JsonPath) {
        const auto dot = binding.jsonPath.indexOf(QLatin1Char('.'));
        const auto first = dot < 0 ? binding.jsonPath : binding.jsonPath.left(dot);
        if (message.contains(first)) {
            if (dot < 0)
                explicitlyPresent = true;
            else
                BindingEntry::resolvePath(message.value(first), binding.jsonPath.mid(dot + 1), &explicitlyPresent);
        }
    }
    if ((value.isValid() && !value.isNull()) || explicitlyPresent) {
        push(binding, value, source);
    }
}

void RuntimeContext::applyMessage(const Message &message, const DataSource &source, bool includeProjectPoints)
{
    for (const BindingEntry &binding : m_bindings) {
        if ((!includeProjectPoints || source.canText) && !binding.projectPoint.isEmpty()) {
            continue;
        }
        applyParsedBinding(binding, message, source);
    }
}

void RuntimeContext::applyRaw(const QByteArray &bytes, const DataSource &source, bool evaluateSamples)
{
    struct Samples
    {
        BindingEntry *binding;
        QList<QVariant> values;
    };
    QMap<QPair<QByteArray, QByteArray>, QList<Samples>> points;
    for (BindingEntry &binding : m_bindings) {
        if (!binding.usesRawData() || !binding.route().accepts(source))
            continue;
        if (!binding.projectPoint.isEmpty()) {
            points[{binding.frameHeader, binding.frameTail}].append(
                {&binding, binding.extractAllFromRaw(bytes, source.stream, true)});
        } else {
            for (const auto &value : binding.extractAllFromRaw(bytes, source.stream))
                push(binding, value, source);
        }
    }
    // Preserve transient alarms when several framed samples arrive in one transport read.
    for (const auto &group : points) {
        qsizetype count = 0;
        for (const auto &samples : group)
            count = std::max(count, samples.values.size());
        for (qsizetype i = 0; i < count; ++i) {
            for (const auto &samples : group)
                if (i < samples.values.size())
                    push(*samples.binding, samples.values[i], source);
            if (evaluateSamples)
                m_data->evaluate();
        }
    }
}

void RuntimeContext::onCanFrame(const CanFrame &frame, const Message &message, const DataSource &source)
{
    if (!m_active)
        return;
    // Confirm DBC and bit bindings together so calculations see a complete received frame.
    if (!message.isEmpty()) {
        for (const auto index : m_parsedProjectBindings) {
            applyParsedBinding(m_bindings[index], message, source);
        }
    }
    const auto applyBitBindings = [&](const CanId &id) {
        const auto it = m_canBindings.constFind(id.key());
        if (it == m_canBindings.constEnd())
            return;
        for (const size_t index : *it) {
            const auto &binding = m_bindings[index];
            if (!binding.route().accepts(source) || !binding.matchesCanPrefix(frame))
                continue;
            const auto value = binding.extractFromCan(frame);
            if (value.isValid() || (!binding.projectPoint.isEmpty() && !frame.rtr && !frame.error))
                push(binding, value, source);
        }
    };
    applyBitBindings({frame.id, frame.extended});
    if (frame.extended && !frame.isoTp && frame.tpPackets > 0) {
        const quint32 key = J1939::nonPriorityKey(frame.id);
        for (quint32 priority = 0; priority < 8; ++priority) {
            const quint32 id = key | (priority << 26);
            if (id != frame.id)
                applyBitBindings({id, true});
        }
    }
    if (!message.isEmpty()) {
        const QScopedValueRollback<bool> deferGuard(m_deferExternalTimerSamples, true);
        applyMessage(message, source, false);
    }
    m_data->evaluate();
    flushDeferredExternalTimerSamples();
    onReplyCanFrame(frame, source);
}

void RuntimeContext::push(const BindingEntry &binding, const QVariant &raw, const DataSource &source)
{
    const bool present = raw.isValid() && !raw.isNull();
    if (!binding.projectPoint.isEmpty()) {
        const auto value = present ? binding.evaluateStrict(raw) : QVariant();
        const auto quality = !present ? DataQuality::Invalid
            : value.isValid() ? DataQuality::Current : DataQuality::ConversionFailed;
        m_data->setSample(binding.projectPoint, value, source, quality, {},
                          quality == DataQuality::ConversionFailed ? binding.expression : QString());
        return;
    }
    if (!m_widgets.value(binding.widgetId))
        return;
    if (binding.parseMode == ParseMode::DataPoint || binding.parseMode == ParseMode::S7 ||
        binding.parseMode == ParseMode::OpcUa || binding.parseMode == ParseMode::Mc ||
        binding.parseMode == ParseMode::Scpi || binding.parseMode == ParseMode::Plugin ||
        binding.parseMode == ParseMode::Ads) {
        if (present) {
            applyWidgetSample(binding, {raw, source, {}, DataQuality::Current, {}});
        } else if (auto widget = m_widgets.value(binding.widgetId);
                   widget && widget->typeName() == QLatin1String("Timer")) {
            deliverExternalTimerSample(widget, binding, {}, DataQuality::Invalid, source);
        }
        return;
    }
    auto &sample = m_widgetSamples[binding.widgetId];
    sample.update({raw, source, {}, present ? DataQuality::Current : DataQuality::Invalid, {}});
    applyWidgetSample(binding, sample.sample());
}

void RuntimeContext::applyWidgetSample(const BindingEntry &binding, const DataPointSample &sample)
{
    if (const auto widget = m_widgets.value(binding.widgetId)) {
        const QString type = widget->typeName();
        if (sample.quality != DataQuality::Current) {
            const bool connected = sample.quality == DataQuality::Invalid;
            widget->setBindingStatus(connected ? HmiWidget::BindingStatus::Live : HmiWidget::BindingStatus::Stale);
            widget->setBindingProblem(dataQualityText(sample.quality), sample.detail);
            if (type == QLatin1String("Timer")) {
                deliverExternalTimerSample(widget, binding, {}, sample.quality, sample.source);
            } else if (connected) {
                widget->applyBoundValue({}, binding);
            }
            return;
        }
        const auto &raw = sample.value;
        widget->setBindingStatus(HmiWidget::BindingStatus::Live);
        const bool structured = (type == QLatin1String("BmsCellMatrix") || type == QLatin1String("DcPowerSupply")) &&
                                (raw.typeId() == QMetaType::QVariantMap || raw.typeId() == QMetaType::QVariantList);
        QVariant value = raw;
        if (!structured && !binding.expression.trimmed().isEmpty()) {
            value = binding.evaluateStrict(raw);
            if (!value.isValid()) {
                widget->setBindingProblem(dataQualityText(DataQuality::ConversionFailed), binding.expression);
                if (type == QLatin1String("Timer"))
                    deliverExternalTimerSample(widget, binding, {}, DataQuality::ConversionFailed, sample.source);
                else
                    widget->applyBoundValue({}, binding);
                return;
            }
        }
        widget->setBindingProblem({});
        if (type == QLatin1String("Timer")) {
            deliverExternalTimerSample(widget, binding, value, DataQuality::Current, sample.source);
            return;
        }
        const BindingEntry *applied = &binding;
        BindingEntry dynamicBinding;
        if (binding.displayBits == 0 && binding.expression.trimmed().isEmpty()) {
            int dynamicBits = 0;
            if (binding.parseMode == ParseMode::CanField) {
                if (const auto *can = qobject_cast<CanLink *>(m_hub->sourceLink(sample.source)); can && can->signalSet())
                    dynamicBits = can->signalSet()->signalBitWidth(binding.key);
            } else if (binding.parseMode == ParseMode::KeyValue) {
                if (const auto *link = m_hub->sourceLink(sample.source);
                    link && (link->parserType() == QLatin1String("hex") || link->parserType() == LinkParser::HexGroup)) {
                    dynamicBits = hexFormatFieldBits({link->parserType(), link->parserConfig()}, binding.key);
                }
            }
            if (dynamicBits > 0) {
                dynamicBinding = binding;
                dynamicBinding.displayBits = dynamicBits;
                applied = &dynamicBinding;
            }
        }
        if (type == QLatin1String("BmsCellMatrix") || type == QLatin1String("DcPowerSupply") ||
            type == QLatin1String("StatusWordPanel") || type == QLatin1String("DigitalTimingChart") ||
            type == QLatin1String("RotaryEncoder") || type == QLatin1String("VisionView") ||
            type == u"NumericDisplay" ||
            ((type == u"ProgressBar" || type == u"GaugeMeter") && !widget->prop("colorRanges").toArray().isEmpty())) {
            widget->applyBoundValue(value, *applied);
        } else if (isIndustrialCategory(widget->meta().category)) {
            if (value.typeId() == QMetaType::QString && !widget->prop("stateMap").toArray().isEmpty()) {
                widget->applyBoundValue(value, *applied);
            } else {
                const auto numeric = bindingFloat(value);
                widget->applyBoundValue(numeric ? QVariant(*numeric) : QVariant(), *applied);
            }
        } else {
            widget->applyBoundValue(applied->formatValue(value), *applied);
        }
    }
}

} // namespace fhmi
