#include "runtime/widgets/basic_widgets.h"
#include "core/value_text.h"

#include "core/frame_templates.h"
#include "core/project_logic.h"
#include "core/runtime_policy.h"
#include "runtime/access_control.h"
#include "runtime/audit_store.h"
#include "runtime/runtime_context.h"

#include <FluentQtWidgets/Navigation/SegmentedWidget.h>
#include <FluentQtWidgets/StyleSheet.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/Slider.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <FluentQtWidgets/Widgets/SwitchButton.h>

#include <QtCore/QLocale>
#include <QtCore/QScopeGuard>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSignalBlocker>
#include <QtGui/QFocusEvent>
#include <QtGui/QMouseEvent>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QScrollBar>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fhmi {

namespace {

template<class Encode>
CommandResult encodeWidgetCommand(const HmiWidget &widget, Encode encode)
{
    QString error;
    const auto props = widget.context()->pointWriteProperties(widget.properties(), widget.typeName(), &error);
    return props ? encode(*props) : CommandResult::failure(error);
}

QHBoxLayout *fill(QWidget *owner, QWidget *child, const QMargins &margins = {})
{
    auto *layout = new QHBoxLayout(owner);
    layout->setContentsMargins(margins);
    layout->setSpacing(0);
    layout->addWidget(child);
    return layout;
}

Qt::Alignment alignment(const QString &name)
{
    if (name == QLatin1String("Center")) {
        return Qt::AlignCenter;
    }
    if (name == QLatin1String("Right")) {
        return Qt::AlignRight | Qt::AlignVCenter;
    }
    return Qt::AlignLeft | Qt::AlignVCenter;
}

QString widgetCurrentRoleId(RuntimeContext *ctx)
{
    if (ctx && ctx->accessController()) {
        return roleToId(ctx->accessController()->currentRole());
    }
    return roleToId(AccessRole::Operator);
}

void recordWidgetAudit(RuntimeContext *ctx, const QString &actorSource, const QString &actionKind,
                       const QString &target, const QString &oldValue, const QString &newValue,
                       WriteOutcome outcome, const QString &detail)
{
    if (!ctx || !ctx->auditStore()) {
        return;
    }
    AuditLogEntry entry;
    entry.operationId = ctx->auditStore()->nextOperationId();
    entry.actorRole = widgetCurrentRoleId(ctx);
    entry.actorSource = actorSource;
    entry.actionKind = actionKind;
    entry.target = target;
    entry.oldValue = oldValue;
    entry.newValue = newValue;
    entry.outcome = outcome;
    entry.detail = detail;
    ctx->auditStore()->record(entry);
}

bool authorizeWidgetWrite(HmiWidget *widget, const QString &summary, const QString &actorSource,
                          const QString &actionKind, const QString &target, const QString &oldValue,
                          const QString &newValue)
{
    QPointer<HmiWidget> widgetGuard(widget);
    QPointer<RuntimeContext> ctx(widget ? widget->context() : nullptr);
    if (!ctx) {
        return true;
    }
    if (ctx->authorizeWidgetAction(widget, summary, widget)) {
        return !widgetGuard.isNull() && !ctx.isNull() && widgetGuard->context() == ctx;
    }
    if (ctx) {
        recordWidgetAudit(ctx, actorSource, actionKind, target, oldValue, newValue, WriteOutcome::Denied,
                          QCoreApplication::translate("fhmi", "权限不足：%1").arg(summary));
        ctx->notify(QCoreApplication::translate("fhmi", "权限不足"),
                    QCoreApplication::translate("fhmi", "当前角色无权执行此操作"), NotifyType::Warning);
    }
    return false;
}

AccessRole requiredRoleForWidget(const HmiWidget *widget)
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

QString sampleValueText(const DataPointSample &sample)
{
    if (!sample.value.isValid() || sample.value.isNull()) {
        return {};
    }
    return sample.value.typeId() == QMetaType::Bool
               ? (sample.value.toBool() ? QStringLiteral("true") : QStringLiteral("false"))
               : dataPointCommandText(sample.value);
}

} // namespace

// ---------------------------------------------------------------------------
// PushButton
// ---------------------------------------------------------------------------

PushButtonWidget::PushButtonWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    setButtonStyle(QStringLiteral("标准")); // i18n: value
}

void PushButtonWidget::setButtonStyle(const QString &style)
{
    QString resolved = style;
    if (style != QStringLiteral("强调") && style != QStringLiteral("轻量") && // i18n: value
        style != QStringLiteral("描边")) {                                    // i18n: value
        resolved = QStringLiteral("标准");                                    // i18n: value
    }
    if (resolved == m_buttonStyle) {
        return;
    }

    FluentQt::PushButton *button = nullptr;
    if (resolved == QStringLiteral("强调")) { // i18n: value
        button = new FluentQt::PrimaryPushButton(this);
    } else if (resolved == QStringLiteral("轻量")) { // i18n: value
        button = new FluentQt::TransparentPushButton(this);
    } else if (resolved == QStringLiteral("描边")) { // i18n: value
        button = new FluentQt::OutlinedPushButton(this);
        // OutlinedPushButton is checkable in the component library; this stays a momentary command button.
        button->setCheckable(false);
    } else {
        button = new FluentQt::PushButton(this);
    }
    if (m_button) {
        delete layout()->replaceWidget(m_button, button);
        delete m_button;
    } else {
        static_cast<QHBoxLayout *>(layout())->addWidget(button);
    }
    m_button = button;
    m_buttonStyle = resolved;
    m_button->installEventFilter(this);
    m_button->show();
    // The connection belongs to the visual button. Replacing a style cannot duplicate a live command route.
    connect(m_button, &QPushButton::clicked, this, [this] {
        if (CommandEncoder::buttonTriggerMode(properties()) == ButtonTrigger::Click)
            sendCommand();
    });
    connect(m_button, &QPushButton::pressed, this, &PushButtonWidget::buttonPressed);
    connect(m_button, &QPushButton::released, this, &PushButtonWidget::finishMomentaryRelease);
}

void PushButtonWidget::setProperties(const QJsonObject &props)
{
    // A held button must release its original write target before its configuration is replaced.
    finishMomentaryRelease();
    HmiWidget::setProperties(props);
}

void PushButtonWidget::apply()
{
    setButtonStyle(text("buttonStyle"));
    m_caption = text("text");
    periodicSendChanged(isPeriodicSending());
    m_button->setEnabled(flag("enabled"));
}

void PushButtonWidget::applyBoundValue(const QVariant &value, const BindingEntry &)
{
    m_caption = displayString(value);
    periodicSendChanged(isPeriodicSending());
}

void PushButtonWidget::periodicSendChanged(bool running)
{
    m_button->setText(running ? (isPeriodicStarting() ? tr("取消启动") : tr("停止周期发送")) : m_caption);
}

void PushButtonWidget::sendCommand()
{
    if (!context() || stopPeriodicSend(true)) {
        return;
    }
    const auto command = pressCommand();
    const auto notify = [this] { notifyPress(); };
    if (const int interval = CommandEncoder::periodicSendInterval(properties()); interval > 0) {
        CommandReader readInputs;
        if (CommandEncoder::supportsPeriodicInputs(properties()))
            readInputs = [this] { return pressCommand(); };
        requestSend(command.command || !command.error.isEmpty() ? command : CommandResult::failure(tr("请配置发送内容")),
                    notify, {}, interval, std::move(readInputs));
        return;
    }
    const bool waitsReply = CommandEncoder::waitsForReply(properties());
    if (waitsReply || command.command || !command.error.isEmpty()) {
        if (confirmsSend() || waitsReply ||
            CommandEncoder::usesFrameFields(properties()) || CommandEncoder::usesFrameSequence(properties()) ||
            !CommandEncoder::commandInputs(properties()).isEmpty()) {
            requestSend(command, notify);
            return;
        }
        requestSend(command);
    }
    notify();
}

CommandResult PushButtonWidget::pressCommand(bool forAutomation) const
{
    return encodeWidgetCommand(*this, [this, forAutomation](const QJsonObject &props) {
        return CommandEncoder::buttonFromProperties(
            props, [this, forAutomation](const QString &id) { return context()->inputValue(id, forAutomation); },
            nullptr, frameTemplates());
    });
}

bool PushButtonWidget::triggerProgrammatically(QString *errorOut)
{
    if (!context()) {
        if (errorOut)
            *errorOut = tr("运行时上下文不可用");
        return false;
    }
    auto command = pressCommand(true);
    if (!command.command) {
        if (errorOut)
            *errorOut = command.error.isEmpty() ? tr("目标按钮未配置有效发送指令") : command.error;
        return false;
    }
    if (command.command->kind == EncodedCommand::Kind::Can)
        command.command->can.cycleMs = 0;
    return context()->sendFromAutomation(command, errorOut);
}

void PushButtonWidget::notifyPress()
{
    if (context() && flag("notify"))
        context()->notify(text("notifyTitle"), text("notifyContent"), text("notifyType"), integer("notifyDuration"));
}

void PushButtonWidget::buttonPressed()
{
    const auto trigger = CommandEncoder::buttonTriggerMode(properties());
    if (!context() || trigger == ButtonTrigger::Click || m_momentaryActive)
        return;
    const auto command = pressCommand();
    if (trigger == ButtonTrigger::Momentary) {
        if (!command.error.isEmpty()) {
            requestSend(command);
            return;
        }
        const QString summary = m_caption.trimmed().isEmpty() ? typeName() : m_caption.trimmed();
        auto *ac = context()->accessController();
        if (ac && ac->isEnabled()) {
            ac->checkInactivityTimeout();
            if (!ac->isAuthorized(requiredRoleForWidget(this))) {
                QPointer<PushButtonWidget> self(this);
                QPointer<RuntimeContext> ctx(context());
                const bool elevated = authorizeWidgetWrite(this, summary, QStringLiteral("UI"),
                                                           QStringLiteral("momentary_press"), summary, {}, {});
                if (!self) {
                    return;
                }
                if (m_button) {
                    m_button->setDown(false);
                }
                if (elevated && ctx && self->context() == ctx) {
                    // Modal elevation may consume the mouse release; never latch momentary active across exec().
                    ctx->notify(tr("权限已解锁"), tr("权限已解锁，请重新按住按钮"), NotifyType::Info, 3000);
                }
                return;
            }
            ac->recordUserActivity();
        }
        // Arm before dispatch: a synchronous device update can hide or disable this widget.
        m_momentaryActive = true;
        if (command.command) {
            auto tagged = command;
            tagged.command->requiredRole = requiredRoleForWidget(this);
            context()->send(tagged);
        }
        notifyPress();
    } else if (trigger == ButtonTrigger::Press) {
        if (command.command || !command.error.isEmpty() || CommandEncoder::waitsForReply(properties()))
            context()->requestSend(this, command, false, false, text("commandMode"), [this] { notifyPress(); }, 0, {});
        else
            notifyPress();
    }
}

void PushButtonWidget::finishMomentaryRelease()
{
    if (!std::exchange(m_momentaryActive, false) || !context())
        return;
    if (auto *ac = context()->accessController(); ac && ac->isEnabled()) {
        ac->recordUserActivity();
    }
    const auto release = encodeWidgetCommand(*this, [this](const QJsonObject &props) {
        return CommandEncoder::buttonReleaseFromProperties(props, nullptr, frameTemplates());
    });
    if (release.command)
        context()->sendMomentaryRelease(release);
    else if (!release.error.isEmpty())
        requestSend(release);
}

bool PushButtonWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_button && m_momentaryActive) {
        const auto type = event->type();
        // QAbstractButton clears its down state on focus loss without emitting released().
        if ((type == QEvent::FocusOut && static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason) ||
            type == QEvent::UngrabMouse || type == QEvent::WindowDeactivate) {
            m_button->setDown(false);
            finishMomentaryRelease();
        }
    }
    return HmiWidget::eventFilter(watched, event);
}

void PushButtonWidget::hideEvent(QHideEvent *event)
{
    finishMomentaryRelease();
    HmiWidget::hideEvent(event);
}

void PushButtonWidget::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::EnabledChange && !isEnabled())
        finishMomentaryRelease();
    HmiWidget::changeEvent(event);
}

void PushButtonWidget::onDetached()
{
    finishMomentaryRelease();
}

// ---------------------------------------------------------------------------
// Label
// ---------------------------------------------------------------------------

LabelWidget::LabelWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    m_label = new FluentQt::BodyLabel(this);
    fill(this, m_label);
}

void LabelWidget::apply()
{
    m_label->setText(text("text"));
    QFont font = m_label->font();
    font.setPointSize(integer("fontSize"));
    font.setBold(flag("bold"));
    m_label->setFont(font);
    m_label->setAlignment(alignment(text("alignment")));
}

void LabelWidget::applyBoundValue(const QVariant &value, const BindingEntry &)
{
    m_label->setText(displayString(value));
}

// ---------------------------------------------------------------------------
// LineEdit
// ---------------------------------------------------------------------------

LineEditWidget::LineEditWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    m_title = new FluentQt::BodyLabel(this);
    m_title->setObjectName(QStringLiteral("hmiInputTitle"));
    m_title->setTextFormat(Qt::PlainText);
    m_edit = new FluentQt::LineEdit(this);
    m_title->setBuddy(m_edit);
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    row->addWidget(m_title, 0, Qt::AlignVCenter);
    row->addWidget(m_edit, 1);
    connect(m_edit, &QLineEdit::textChanged, this, [this] {
        if (!m_inputRules.isText()) {
            m_draft = Draft::Edited;
            updateInputFeedback();
        }
    });
}

void LineEditWidget::apply()
{
    const QString title = text("title").trimmed();
    m_title->setText(title);
    m_title->setVisible(!title.isEmpty());
    m_edit->setAccessibleName(title);
    m_edit->setPlaceholderText(text("placeholderText"));
    m_inputRules = LineInputRules(properties());
    m_edit->setText(text("text"));
    m_committedText = m_edit->text();
    m_draft = Draft::None;
    m_edit->setInputMethodHints(m_inputRules.isText() ? Qt::ImhNone : Qt::ImhFormattedNumbersOnly);
    m_edit->setReadOnly(flag("inputOnly") && flag("readOnly"));
    if (m_edit->text().isEmpty() && m_inputRules.problem().isEmpty())
        showInputFeedback({});
    else
        updateInputFeedback();
}

void LineEditWidget::applyBoundValue(const QVariant &value, const BindingEntry &)
{
    const QSignalBlocker blocker(m_edit);
    m_edit->setText(m_inputRules.isText() ? displayString(value) : dataPointCommandText(value));
    m_committedText = m_edit->text();
    m_draft = Draft::None;
    updateInputFeedback();
}

void LineEditWidget::updateInputFeedback()
{
    const auto input = m_inputRules.check(m_edit->text());
    const auto feedback = input.text && !input.feedback.isEmpty() ? tr("提交时将调整为 %1").arg(*input.text)
                                                                  : input.feedback;
    showInputFeedback(feedback, !feedback.isEmpty());
}

void LineEditWidget::showInputFeedback(const QString &feedback, bool error, bool announce) const
{
    QStringList descriptions;
    const auto hint = text("inputHint").trimmed();
    if (!feedback.isEmpty())
        descriptions.append(feedback);
    if (!hint.isEmpty())
        descriptions.append(hint);
    const auto description = descriptions.join(u'\n');
    m_edit->setError(error);
    m_edit->setToolTip(description);
    m_edit->setAccessibleDescription(description);
    if (announce && context() && !feedback.isEmpty()) {
        const auto title = text("title").trimmed();
        context()->notify(title.isEmpty() ? tr("输入框") : title, description,
                          error ? NotifyType::Error : NotifyType::Warning, 3500);
    }
}

std::optional<QString> LineEditWidget::readNumericInput(const QString &text, bool announceError) const
{
    const auto input = m_inputRules.check(text);
    if (!input.text) {
        showInputFeedback(input.feedback, true, announceError);
    } else if (!input.feedback.isEmpty() && m_edit->text() != *input.text) {
        const QSignalBlocker blocker(m_edit);
        m_edit->setText(*input.text);
        showInputFeedback(input.feedback, false, true);
    }
    return input.text;
}

std::optional<QVariant> LineEditWidget::inputValue() const
{
    const QString parameter = text("parameterName");
    QString candidate = m_edit->text();
    if (context() && !parameter.isEmpty()) {
        const auto shared = context()->inputValue(pointInputId(parameter));
        if (!shared)
            return std::nullopt;
        if (m_inputRules.isText())
            return shared->value;
        // A widget input using a parameter reads its committed value. An edited or rejected
        // draft stays visible until committed and cannot fall back to the previous value.
        if (m_draft != Draft::None)
            return std::nullopt;
        candidate = dataPointCommandText(shared->value);
    } else if (context() && parameter.isEmpty()) {
        if (auto *ac = context()->accessController(); ac && ac->isEnabled()) {
            if ((!ac->isAuthorized(requiredRoleForWidget(this)) || !text("requiredRole").trimmed().isEmpty()) &&
                candidate != m_committedText) {
                if (m_committedText.isEmpty())
                    return std::nullopt;
                if (m_inputRules.isText())
                    return m_committedText;
                const auto checked = m_inputRules.check(m_committedText);
                return checked.text ? std::optional<QVariant>(*checked.text) : std::nullopt;
            }
        }
    }
    if (m_inputRules.isText())
        return candidate;
    const auto value = readNumericInput(candidate, false);
    return value ? std::optional<QVariant>(*value) : std::nullopt;
}

std::optional<QVariant> LineEditWidget::committedInputValue() const
{
    const QString parameter = text("parameterName");
    if (context() && !parameter.isEmpty()) {
        const auto shared = context()->inputValue(pointInputId(parameter));
        if (!shared)
            return std::nullopt;
        if (m_inputRules.isText()) {
            if (m_edit->isModified() || m_edit->text() != m_committedText)
                return std::nullopt;
            return shared->value;
        }
        if (m_draft != Draft::None)
            return std::nullopt;
        const auto value = readNumericInput(dataPointCommandText(shared->value), false);
        return value ? std::optional<QVariant>(*value) : std::nullopt;
    }
    if (m_draft != Draft::None || m_edit->text() != m_committedText)
        return std::nullopt;
    if (m_inputRules.isText())
        return m_committedText;
    const auto value = readNumericInput(m_committedText, false);
    return value ? std::optional<QVariant>(*value) : std::nullopt;
}

void LineEditWidget::syncNumericParameter(const DataPointSample &sample)
{
    if (m_draft != Draft::None)
        return;
    if (sample.quality != DataQuality::Current) {
        showInputFeedback(sample.detail.isEmpty() ? dataQualityText(sample.quality) : sample.detail, true);
        return;
    }
    const QSignalBlocker blocker(m_edit);
    m_edit->setText(dataPointCommandText(sample.value));
    m_committedText = m_edit->text();
    updateInputFeedback();
}

void LineEditWidget::commitNumericParameter(const QString &parameter)
{
    if (m_authorizing || !context())
        return;
    auto *data = context()->projectData();
    if (m_draft == Draft::Rejected ||
        (m_draft == Draft::None && data->sample(parameter).quality != DataQuality::Current))
        return;
    const QString rawText = m_edit->text();
    const auto input = m_inputRules.check(rawText);
    const QString oldValue = sampleValueText(data->sample(parameter));
    const QString intendedValue = input.text ? *input.text : rawText;

    // Clear draft/modified BEFORE modal auth so focus loss to the PIN dialog cannot re-enter editingFinished.
    m_draft = Draft::None;
    m_edit->setModified(false);
    m_authorizing = true;
    const auto authGuard = qScopeGuard([self = QPointer<LineEditWidget>(this)] {
        if (self)
            self->m_authorizing = false;
    });
    QPointer<LineEditWidget> self(this);
    QPointer<RuntimeContext> ctx(context());
    QPointer<ProjectData> dataGuard(data);
    if (!authorizeWidgetWrite(this, tr("修改参数 %1").arg(parameter), QStringLiteral("Parameter"),
                              QStringLiteral("set_parameter"), parameter, oldValue, intendedValue)) {
        if (!self || !ctx || !dataGuard || self->context() != ctx)
            return;
        m_draft = Draft::None;
        syncNumericParameter(dataGuard->sample(parameter));
        return;
    }
    if (!self || !ctx || !dataGuard || self->context() != ctx)
        return;
    if (!input.text) {
        m_draft = Draft::Rejected;
        dataGuard->invalidateParameter(parameter, input.feedback);
        showInputFeedback(input.feedback, true, true);
        return;
    }
    // Parameter consumers may read during valuesChanged, after the new sample has been published.
    m_draft = Draft::None;
    if (!dataGuard->setParameter(parameter, *input.text, true, &m_inputRules)) {
        m_draft = Draft::Rejected;
        const auto detail = dataGuard->sample(parameter).detail;
        recordWidgetAudit(ctx, QStringLiteral("Parameter"), QStringLiteral("set_parameter"), parameter, oldValue,
                          *input.text, WriteOutcome::Failed, detail);
        showInputFeedback(detail.isEmpty() ? tr("工程参数的值与类型不匹配") : detail, true, true);
        return;
    }
    recordWidgetAudit(ctx, QStringLiteral("Parameter"), QStringLiteral("set_parameter"), parameter, oldValue,
                      sampleValueText(dataGuard->sample(parameter)), WriteOutcome::Acknowledged,
                      tr("修改参数 %1").arg(parameter));
    syncNumericParameter(dataGuard->sample(parameter));
    if (!input.feedback.isEmpty()) {
        const auto applied = m_edit->text();
        showInputFeedback(applied == *input.text ? input.feedback : tr("工程参数实际值为 %1").arg(applied), false, true);
    }
}

void LineEditWidget::onAttached()
{
    const QString parameter = text("parameterName");
    if (!parameter.isEmpty()) {
        auto *data = context()->projectData();
        const auto sync = [this, data, parameter] {
            const auto sample = data->sample(parameter);
            if (!m_inputRules.isText()) {
                syncNumericParameter(sample);
                return;
            }
            const bool valid = sample.quality == DataQuality::Current;
            m_edit->setError(!valid);
            if (valid && (!m_edit->hasFocus() || !m_edit->isModified())) {
                const QSignalBlocker blocker(m_edit);
                m_edit->setText(displayString(sample.value));
                m_committedText = m_edit->text();
            }
        };
        sync();
        live(connect(data, &ProjectData::valuesChanged, this, [parameter, sync](const Message &changes) {
            if (changes.contains(parameter))
                sync();
        }));
        live(connect(m_edit, &QLineEdit::returnPressed, this, [this, parameter] {
            if (!m_inputRules.isText())
                commitNumericParameter(parameter);
        }));
        live(connect(m_edit, &QLineEdit::editingFinished, this, [this, data, parameter, sync] {
            if (m_authorizing)
                return;
            if (m_draft == Draft::Edited) {
                commitNumericParameter(parameter);
            } else if (m_inputRules.isText() && m_edit->isModified()) {
                const QString oldValue = sampleValueText(data->sample(parameter));
                const QString newValue = m_edit->text();
                m_edit->setModified(false);
                m_authorizing = true;
                const auto authGuard = qScopeGuard([self = QPointer<LineEditWidget>(this)] {
                    if (self)
                        self->m_authorizing = false;
                });
                QPointer<LineEditWidget> self(this);
                QPointer<RuntimeContext> ctx(context());
                QPointer<ProjectData> dataGuard(data);
                if (!authorizeWidgetWrite(this, tr("修改参数 %1").arg(parameter), QStringLiteral("Parameter"),
                                          QStringLiteral("set_parameter"), parameter, oldValue, newValue)) {
                    if (!self || !ctx || !dataGuard || self->context() != ctx)
                        return;
                    sync();
                    return;
                }
                if (!self || !ctx || !dataGuard || self->context() != ctx)
                    return;
                if (dataGuard->setParameter(parameter, newValue, true)) {
                    recordWidgetAudit(ctx, QStringLiteral("Parameter"), QStringLiteral("set_parameter"),
                                      parameter, oldValue, sampleValueText(dataGuard->sample(parameter)),
                                      WriteOutcome::Acknowledged, tr("修改参数 %1").arg(parameter));
                    m_committedText = m_edit->text();
                    sync();
                }
            }
        }));
        return;
    }
    if (auto *ac = context()->accessController()) {
        live(connect(ac, &AccessController::roleChanged, this, [this](AccessRole) {
            if (m_authorizing || !context() || !context()->accessController() ||
                !context()->accessController()->isEnabled())
                return;
            if (m_edit->text() != m_committedText || m_draft != Draft::None) {
                const QSignalBlocker blocker(m_edit);
                m_edit->setText(m_committedText);
                m_edit->setModified(false);
                m_draft = Draft::None;
                updateInputFeedback();
            }
        }));
    }
    live(connect(m_edit, &QLineEdit::returnPressed, this, [this] {
        if (m_authorizing)
            return;
        auto *ac = context() ? context()->accessController() : nullptr;
        const bool rbacEnabled = ac && ac->isEnabled();
        if (rbacEnabled)
            ac->checkInactivityTimeout();
        const bool sends = widgetSendsCommands(typeName(), properties());
        const bool canCommitInput = !rbacEnabled || ac->isAuthorized(requiredRoleForWidget(this));
        const QString rawText = m_edit->text();
        if (m_inputRules.isText()) {
            if (!sends && !canCommitInput) {
                if (rawText == m_committedText) {
                    m_draft = Draft::None;
                    return;
                }
                const QString title = text("title").trimmed();
                const QString summary = title.isEmpty() ? property("fhmiWidgetId").toString() : title;
                m_edit->setModified(false);
                m_authorizing = true;
                const auto authGuard = qScopeGuard([self = QPointer<LineEditWidget>(this)] {
                    if (self)
                        self->m_authorizing = false;
                });
                QPointer<LineEditWidget> self(this);
                QPointer<RuntimeContext> ctx(context());
                if (!authorizeWidgetWrite(this, summary, QStringLiteral("UI"), QStringLiteral("input_edit"),
                                          property("fhmiWidgetId").toString(), m_committedText, rawText)) {
                    if (!self || !ctx || self->context() != ctx)
                        return;
                    const QSignalBlocker blocker(m_edit);
                    m_edit->setText(m_committedText);
                    m_edit->setModified(false);
                    m_draft = Draft::None;
                    return;
                }
                if (!self || !ctx || self->context() != ctx)
                    return;
                m_committedText = rawText;
                if (m_edit->text() != rawText) {
                    const QSignalBlocker blocker(m_edit);
                    m_edit->setText(rawText);
                }
                m_draft = Draft::None;
                return;
            }
            const QString trimmed = rawText.trimmed();
            if (!canCommitInput) {
                m_authorizing = true;
                const auto authGuard = qScopeGuard([self = QPointer<LineEditWidget>(this)] {
                    if (self)
                        self->m_authorizing = false;
                });
                QPointer<LineEditWidget> self(this);
                QPointer<RuntimeContext> ctx(context());
                sendValue(trimmed, rawText);
                if (!self || !ctx || self->context() != ctx)
                    return;
                if (auto *postAc = ctx->accessController();
                    postAc && postAc->isEnabled() && !postAc->isAuthorized(requiredRoleForWidget(self)) &&
                    self->m_edit->text() != self->m_committedText) {
                    const QSignalBlocker blocker(self->m_edit);
                    self->m_edit->setText(self->m_committedText);
                    self->m_edit->setModified(false);
                    self->m_draft = Draft::None;
                }
                return;
            }
            m_committedText = rawText;
            m_draft = Draft::None;
            sendValue(trimmed, rawText);
            return;
        }
        if (!canCommitInput) {
            const auto input = m_inputRules.check(rawText);
            if (!sends) {
                if (rawText == m_committedText) {
                    m_draft = Draft::None;
                    updateInputFeedback();
                    return;
                }
                const QString title = text("title").trimmed();
                const QString summary = title.isEmpty() ? property("fhmiWidgetId").toString() : title;
                m_draft = Draft::None;
                m_edit->setModified(false);
                m_authorizing = true;
                const auto authGuard = qScopeGuard([self = QPointer<LineEditWidget>(this)] {
                    if (self)
                        self->m_authorizing = false;
                });
                QPointer<LineEditWidget> self(this);
                QPointer<RuntimeContext> ctx(context());
                if (!authorizeWidgetWrite(this, summary, QStringLiteral("UI"), QStringLiteral("input_edit"),
                                          property("fhmiWidgetId").toString(), m_committedText,
                                          input.text ? *input.text : rawText)) {
                    if (!self || !ctx || self->context() != ctx)
                        return;
                    const QSignalBlocker blocker(m_edit);
                    m_edit->setText(m_committedText);
                    m_edit->setModified(false);
                    m_draft = Draft::None;
                    updateInputFeedback();
                    return;
                }
                if (!self || !ctx || self->context() != ctx)
                    return;
                if (!input.text) {
                    showInputFeedback(input.feedback, true, true);
                    return;
                }
                m_committedText = *input.text;
                m_draft = Draft::None;
                if (m_edit->text() != *input.text) {
                    const QSignalBlocker blocker(m_edit);
                    m_edit->setText(*input.text);
                }
                if (!input.feedback.isEmpty())
                    showInputFeedback(input.feedback, false, true);
                else
                    updateInputFeedback();
                return;
            }
            if (!input.text) {
                if (rawText != m_committedText) {
                    const QSignalBlocker blocker(m_edit);
                    m_edit->setText(m_committedText);
                    m_edit->setModified(false);
                }
                m_draft = Draft::None;
                updateInputFeedback();
                return;
            }
            m_draft = Draft::None;
            m_authorizing = true;
            const auto authGuard = qScopeGuard([self = QPointer<LineEditWidget>(this)] {
                if (self)
                    self->m_authorizing = false;
            });
            QPointer<LineEditWidget> self(this);
            QPointer<RuntimeContext> ctx(context());
            sendValue(*input.text, rawText);
            if (!self || !ctx || self->context() != ctx)
                return;
            if (auto *postAc = ctx->accessController();
                postAc && postAc->isEnabled() && !postAc->isAuthorized(requiredRoleForWidget(self))) {
                if (self->m_edit->text() != self->m_committedText) {
                    const QSignalBlocker blocker(self->m_edit);
                    self->m_edit->setText(self->m_committedText);
                    self->m_edit->setModified(false);
                }
                self->m_draft = Draft::None;
                self->updateInputFeedback();
                return;
            }
            if (!input.feedback.isEmpty())
                self->showInputFeedback(input.feedback, false, true);
            return;
        }
        m_draft = Draft::None;
        if (const auto value = readNumericInput(rawText, true)) {
            m_committedText = *value;
            if (m_edit->text() != *value) {
                const QSignalBlocker blocker(m_edit);
                m_edit->setText(*value);
            }
            sendValue(*value, m_edit->text());
        }
    }));
    live(connect(m_edit, &QLineEdit::editingFinished, this, [this] {
        if (m_authorizing)
            return;
        const bool sends = widgetSendsCommands(typeName(), properties());
        auto *ac = context() ? context()->accessController() : nullptr;
        const bool rbacEnabled = ac && ac->isEnabled();
        if (rbacEnabled)
            ac->checkInactivityTimeout();
        const bool canCommitInput = !rbacEnabled || ac->isAuthorized(requiredRoleForWidget(this));
        const QString rawText = m_edit->text();
        if (m_inputRules.isText()) {
            if (sends) {
                if (!canCommitInput && rawText != m_committedText) {
                    const QSignalBlocker blocker(m_edit);
                    m_edit->setText(m_committedText);
                    m_edit->setModified(false);
                    m_draft = Draft::None;
                }
                return;
            }
            if (!rbacEnabled || rawText == m_committedText)
                return;
            if (canCommitInput) {
                m_committedText = rawText;
                m_draft = Draft::None;
                return;
            }
            const QString title = text("title").trimmed();
            const QString summary = title.isEmpty() ? property("fhmiWidgetId").toString() : title;
            m_edit->setModified(false);
            m_authorizing = true;
            const auto authGuard = qScopeGuard([self = QPointer<LineEditWidget>(this)] {
                if (self)
                    self->m_authorizing = false;
            });
            QPointer<LineEditWidget> self(this);
            QPointer<RuntimeContext> ctx(context());
            if (!authorizeWidgetWrite(this, summary, QStringLiteral("UI"), QStringLiteral("input_edit"),
                                      property("fhmiWidgetId").toString(), m_committedText, rawText)) {
                if (!self || !ctx || self->context() != ctx)
                    return;
                const QSignalBlocker blocker(m_edit);
                m_edit->setText(m_committedText);
                m_edit->setModified(false);
                m_draft = Draft::None;
                return;
            }
            if (!self || !ctx || self->context() != ctx)
                return;
            m_committedText = rawText;
            if (m_edit->text() != rawText) {
                const QSignalBlocker blocker(m_edit);
                m_edit->setText(rawText);
            }
            m_draft = Draft::None;
            return;
        }
        if (sends && !canCommitInput) {
            if (rawText != m_committedText || m_draft != Draft::None) {
                const QSignalBlocker blocker(m_edit);
                m_edit->setText(m_committedText);
                m_edit->setModified(false);
                m_draft = Draft::None;
                updateInputFeedback();
            }
            return;
        }
        if (m_draft != Draft::Edited && (!rbacEnabled || canCommitInput || rawText == m_committedText))
            return;
        if (!canCommitInput && !sends) {
            if (rawText == m_committedText) {
                m_draft = Draft::None;
                updateInputFeedback();
                return;
            }
            const auto input = m_inputRules.check(rawText);
            const QString title = text("title").trimmed();
            const QString summary = title.isEmpty() ? property("fhmiWidgetId").toString() : title;
            m_draft = Draft::None;
            m_edit->setModified(false);
            m_authorizing = true;
            const auto authGuard = qScopeGuard([self = QPointer<LineEditWidget>(this)] {
                if (self)
                    self->m_authorizing = false;
            });
            QPointer<LineEditWidget> self(this);
            QPointer<RuntimeContext> ctx(context());
            if (!authorizeWidgetWrite(this, summary, QStringLiteral("UI"), QStringLiteral("input_edit"),
                                      property("fhmiWidgetId").toString(), m_committedText,
                                      input.text ? *input.text : rawText)) {
                if (!self || !ctx || self->context() != ctx)
                    return;
                const QSignalBlocker blocker(m_edit);
                m_edit->setText(m_committedText);
                m_edit->setModified(false);
                m_draft = Draft::None;
                updateInputFeedback();
                return;
            }
            if (!self || !ctx || self->context() != ctx)
                return;
            if (!input.text) {
                showInputFeedback(input.feedback, true, true);
                return;
            }
            m_committedText = *input.text;
            m_draft = Draft::None;
            if (m_edit->text() != *input.text) {
                const QSignalBlocker blocker(m_edit);
                m_edit->setText(*input.text);
            }
            if (!input.feedback.isEmpty())
                showInputFeedback(input.feedback, false, true);
            else
                updateInputFeedback();
            return;
        }
        m_draft = Draft::None;
        if (const auto value = readNumericInput(rawText, true)) {
            m_committedText = *value;
            if (m_edit->text() != *value) {
                const QSignalBlocker blocker(m_edit);
                m_edit->setText(*value);
            }
        }
    }));
}

void LineEditWidget::sendValue(const QString &value, const QString &rawText)
{
    if (!widgetSendsCommands(typeName(), properties()))
        return;
    const QString mode = text("commandMode");
    const auto props = properties();
    if (value.isEmpty() && mode != QLatin1String("Modbus") && mode != QLatin1String("S7") &&
        mode != ParseMode::OpcUa && mode != ParseMode::Mc && mode != ParseMode::Scpi &&
        mode != ParseMode::Plugin && mode != ParseMode::Ads) {
        const auto field = props.value(FrameTemplates::SendValueField).toString();
        const auto settings = FrameTemplates::sendSettings(frameTemplates(), props);
        if (field.isEmpty() || !settings || !FrameTemplates::requiredFields(*settings).contains(field))
            return;
    }
    const QString expectedRaw = rawText.isEmpty() ? value : rawText;
    requestSend(
        encodeWidgetCommand(*this, [this, &value](const QJsonObject &effective) {
            return CommandEncoder::encode(effective, value, nullptr, frameTemplates());
        }),
        [self = QPointer<LineEditWidget>(this), value, expectedRaw] {
            if (!self) {
                return;
            }
            if (!self->m_inputRules.isText()) {
                if (self->m_draft == Draft::None && self->m_edit &&
                    (self->m_edit->text() == expectedRaw || self->m_edit->text() == value)) {
                    self->m_committedText = value;
                    if (self->m_edit->text() != value) {
                        const QSignalBlocker blocker(self->m_edit);
                        self->m_edit->setText(value);
                    }
                }
            } else if (!self->m_edit || self->m_edit->text() == expectedRaw) {
                self->m_committedText = expectedRaw;
            }
        });
}

// ---------------------------------------------------------------------------
// ComboBox
// ---------------------------------------------------------------------------

ComboBoxWidget::ComboBoxWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    rebuildSelection(QStringLiteral("下拉框"), {}); // i18n: value
}

void ComboBoxWidget::rebuildSelection(const QString &style, const QList<CommandEncoder::SelectionOption> &options)
{
    QWidget *previous = m_selection;
    m_combo = nullptr;
    m_segmented = nullptr;
    m_radioGroup = nullptr;
    m_selectionScroll = nullptr;
    m_selectionStyle = style;
    m_options = options;
    if (style == QStringLiteral("分段") || style == QStringLiteral("单选组")) { // i18n: value
        m_selectionScroll = new FluentQt::SingleDirectionScrollArea(Qt::Horizontal, this);
        m_selectionScroll->setObjectName(QStringLiteral("hmiOptionScroll"));
        m_selectionScroll->enableTransparentBackground();
        m_selectionScroll->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        // Keep the saved width and height. Fluent's overlay bar does not take space from a 36 px row.
        m_selectionScroll->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    }
    if (style == QStringLiteral("分段")) { // i18n: value
        m_segmented = new FluentQt::SegmentedWidget(m_selectionScroll);
        m_segmented->setObjectName(QStringLiteral("hmiOptionSegments"));
        for (int i = 0; i < options.size(); ++i)
            m_segmented->addItem(QString::number(i), options.at(i).label);
        m_segmented->ensurePolished();
        m_segmented->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
        connect(
            m_segmented, &FluentQt::SegmentedWidget::currentItemChanged, this,
            [this, segmented = QPointer<FluentQt::SegmentedWidget>(m_segmented)](const QString &key) {
                if (segmented && segmented == m_segmented)
                    selectIndex(key.toInt());
            },
            Qt::QueuedConnection);
        m_selectionScroll->setWidget(m_segmented);
    } else if (style == QStringLiteral("单选组")) { // i18n: value
        auto *content = new QWidget(m_selectionScroll);
        content->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
        auto *row = new QHBoxLayout(content);
        row->setSizeConstraint(QLayout::SetMinimumSize);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(12);
        m_radioGroup = new QButtonGroup(content);
        m_radioGroup->setObjectName(QStringLiteral("hmiOptionGroup"));
        m_radioGroup->setExclusive(true);
        for (int i = 0; i < options.size(); ++i) {
            auto *radio = new FluentQt::RadioButton(options.at(i).label, content);
            radio->setObjectName(QStringLiteral("hmiOption%1").arg(i));
            radio->ensurePolished();
            radio->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
            m_radioGroup->addButton(radio, i);
            row->addWidget(radio);
        }
        row->addStretch();
        connect(m_radioGroup, &QButtonGroup::idToggled, this, [this](int index, bool checked) {
            if (checked)
                selectIndex(index);
        });
        m_selectionScroll->setWidget(content);
    } else {
        m_combo = new FluentQt::ComboBox(this);
        m_combo->setObjectName(QStringLiteral("hmiOptionCombo"));
        for (const auto &option : options)
            m_combo->addItem(option.label);
        connect(m_combo, &FluentQt::ComboBox::currentIndexChanged, this, &ComboBoxWidget::selectIndex);
        m_selection = m_combo;
    }
    if (m_selectionScroll) {
        m_selection = m_selectionScroll;
        connect(m_selectionScroll->horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this]() {
            // The range may change before Qt finishes positioning the content on first show or resize.
            QMetaObject::invokeMethod(this, [this]() { ensureSelectionVisible(); }, Qt::QueuedConnection);
        });
    }
    if (previous) {
        delete layout()->replaceWidget(previous, m_selection);
        delete previous;
    } else {
        static_cast<QHBoxLayout *>(layout())->addWidget(m_selection);
    }
    m_selection->show();
}

void ComboBoxWidget::apply()
{
    const auto options = CommandEncoder::selectionOptions(prop("options").toArray(), text("enumTable"), enumTables());
    QString style = text("selectionStyle");
    if (style != QStringLiteral("分段") && style != QStringLiteral("单选组")) // i18n: value
        style = QStringLiteral("下拉框");                                     // i18n: value
    const int configured = integer("currentIndex");
    const bool optionsChanged = options != m_options;
    const bool reset = !isLive() || !m_applied || configured != m_configuredIndex || optionsChanged;
    int index = reset ? configured : m_currentIndex;
    if (index >= options.size() || (reset && index < 0))
        index = options.isEmpty() ? -1 : 0;
    if (style != m_selectionStyle || optionsChanged)
        rebuildSelection(style, options);
    m_configuredIndex = configured;
    m_applied = true;
    setCurrentIndex(index);
}

void ComboBoxWidget::setCurrentIndex(int index)
{
    m_currentIndex = index;
    if (m_combo) {
        const QSignalBlocker blocker(m_combo);
        m_combo->setCurrentIndex(index);
    } else if (m_segmented) {
        if (index < 0) {
            // Pivot has no clear-current API. A fresh view represents the same empty selection as a combo.
            if (!m_segmented->currentItem().isEmpty())
                rebuildSelection(m_selectionStyle, m_options);
        } else {
            const QSignalBlocker blocker(m_segmented);
            m_segmented->setCurrentItem(QString::number(index));
        }
    } else {
        const QSignalBlocker groupBlocker(m_radioGroup);
        m_radioGroup->setExclusive(false);
        for (auto *radio : m_radioGroup->buttons()) {
            const QSignalBlocker blocker(radio);
            radio->setChecked(m_radioGroup->id(radio) == index);
        }
        m_radioGroup->setExclusive(true);
    }
    ensureSelectionVisible();
}

void ComboBoxWidget::applyBoundValue(const QVariant &value, const BindingEntry &)
{
    if (!text("enumTable").isEmpty()) {
        const auto key = valueTextKey(value);
        const auto match = std::find_if(m_options.cbegin(), m_options.cend(), [&](const auto &option) {
            return valueTextKey(option.value) == key;
        });
        setCurrentIndex(match == m_options.cend() ? -1 : int(match - m_options.cbegin()));
    } else if (const auto index = bindingInteger(value))
        setCurrentIndex(*index >= 0 && *index < m_options.size() ? *index : -1);
}

std::optional<QVariant> ComboBoxWidget::inputValue() const
{
    if (m_currentIndex < 0 || m_currentIndex >= m_options.size())
        return std::nullopt;
    return m_options.at(m_currentIndex).commandValue();
}

void ComboBoxWidget::bindingStatusChanged(BindingStatus status)
{
    if ((status == BindingStatus::Waiting || status == BindingStatus::Stale) && !text("enumTable").isEmpty())
        setCurrentIndex(-1);
}

void ComboBoxWidget::selectIndex(int index)
{
    if (index < 0) {
        m_currentIndex = -1;
        return;
    }
    if (index >= m_options.size() || index == m_currentIndex)
        return;
    const bool sends = context() && widgetSendsCommands(typeName(), properties());
    const auto command = sends ? encodeWidgetCommand(*this, [this, index](const QJsonObject &props) {
        return CommandEncoder::selectionFromProperties(props, m_options.at(index), frameTemplates());
    }) : CommandResult{};
    if (sends && confirmsSend()) {
        const int previous = m_currentIndex;
        if (m_segmented && previous < 0) {
            // Clearing the selection rebuilds the segmented view after its click handler returns.
            QMetaObject::invokeMethod(this, [this] {
                if (m_currentIndex < 0)
                    setCurrentIndex(-1);
            }, Qt::QueuedConnection);
        } else {
            setCurrentIndex(previous);
        }
        requestSend(command, [this, previous, index] {
            if (m_currentIndex == previous)
                setCurrentIndex(index);
        });
        return;
    }
    if (context() && ((sends && !confirmsSend()) || (!sends && !text("requiredRole").trimmed().isEmpty()))) {
        const QString summary = m_options.at(index).label;
        const QString oldLabel =
            (m_currentIndex >= 0 && m_currentIndex < m_options.size()) ? m_options.at(m_currentIndex).label : QString();
        QPointer<ComboBoxWidget> self(this);
        if (!authorizeWidgetWrite(this, summary, QStringLiteral("UI"),
                                  sends ? QStringLiteral("command_send") : QStringLiteral("input_select"),
                                  property("fhmiWidgetId").toString(), oldLabel, summary)) {
            if (!self)
                return;
            const int previous = m_currentIndex;
            if (m_segmented && previous < 0) {
                QMetaObject::invokeMethod(this, [this] {
                    if (m_currentIndex < 0)
                        setCurrentIndex(-1);
                }, Qt::QueuedConnection);
            } else {
                setCurrentIndex(previous);
            }
            return;
        }
        if (!self || index >= m_options.size())
            return;
    }
    setCurrentIndex(index);
    if (sends)
        requestSend(command);
}

void ComboBoxWidget::ensureSelectionVisible()
{
    if (!m_selectionScroll || m_currentIndex < 0)
        return;
    QWidget *selected = m_segmented ? static_cast<QWidget *>(m_segmented->item(QString::number(m_currentIndex)))
                                    : m_radioGroup->button(m_currentIndex);
    if (!selected)
        return;
    m_selectionScroll->ensureWidgetVisible(selected, 8, 0);
    // If one label itself is wider than the viewport, keep its leading indicator reachable.
    if (selected->width() + 16 > m_selectionScroll->viewport()->width())
        m_selectionScroll->horizontalScrollBar()->setValue(selected->x());
}

// ---------------------------------------------------------------------------
// ToggleSwitch
// ---------------------------------------------------------------------------

ToggleSwitchWidget::ToggleSwitchWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(4, 0, 4, 0);
    layout->setSpacing(0);
    setSwitchStyle(QStringLiteral("开关")); // i18n: value
}

void ToggleSwitchWidget::setSwitchStyle(const QString &style)
{
    const bool latch = style == QStringLiteral("自锁按钮"); // i18n: value
    const bool pill = style == QStringLiteral("胶囊自锁"); // i18n: value
    const bool checkBox = style == QStringLiteral("复选框"); // i18n: value
    const QString resolved = latch || pill || checkBox ? style : QStringLiteral("开关"); // i18n: value
    if (resolved == m_switchStyle)
        return;
    QWidget *previous = m_control;
    m_label = nullptr;
    m_switch = nullptr;
    m_button = nullptr;
    m_switchStyle = resolved;
    layout()->setContentsMargins(latch || pill ? QMargins{} : QMargins(4, 0, 4, 0));
    if (latch) {
        m_button = new FluentQt::TogglePushButton(this);
        m_button->setObjectName(QStringLiteral("hmiLatchButton"));
    } else if (pill) {
        m_button = new FluentQt::PillPushButton(this);
        m_button->setObjectName(QStringLiteral("hmiPillButton"));
        FluentQt::FluentStyleSheet::setCustomStyleSheet(
            m_button,
            QStringLiteral("QPushButton[fqw=\"PillPushButton\"]:checked { color: white; }"),
            QStringLiteral("QPushButton[fqw=\"PillPushButton\"]:checked { color: black; }"));
    } else if (checkBox) {
        auto *check = new FluentQt::CheckBox(this);
        check->setObjectName(QStringLiteral("hmiCheckBox"));
        check->setTristate(false);
        m_button = check;
    }
    if (m_button) {
        m_control = m_button;
        connect(m_button, &QAbstractButton::toggled, this, &ToggleSwitchWidget::checkedEdited);
    } else {
        m_control = new QWidget(this);
        auto *row = new QHBoxLayout(m_control);
        row->setContentsMargins(0, 0, 0, 0);
        m_label = new FluentQt::BodyLabel(m_control);
        m_switch = new FluentQt::SwitchButton(m_control);
        m_switch->setObjectName(QStringLiteral("hmiToggleSwitch"));
        row->addWidget(m_label);
        row->addStretch();
        row->addWidget(m_switch);
        connect(m_switch, &FluentQt::SwitchButton::checkedChanged, this, &ToggleSwitchWidget::checkedEdited);
    }
    if (previous) {
        delete layout()->replaceWidget(previous, m_control);
        delete previous;
    } else {
        static_cast<QHBoxLayout *>(layout())->addWidget(m_control);
    }
    m_control->show();
}

void ToggleSwitchWidget::apply()
{
    const bool configured = flag("checked");
    const bool checked = !isLive() || !m_applied || configured != m_configuredChecked ? configured : m_checked;
    setSwitchStyle(text("switchStyle"));
    m_configuredChecked = configured;
    m_applied = true;
    setChecked(checked);
    if (context() && !text("parameterName").isEmpty())
        syncParameter();
}

void ToggleSwitchWidget::onAttached()
{
    syncParameter();
    live(connect(context()->projectData(), &ProjectData::valuesChanged, this, [this](const Message &changes) {
        if (changes.contains(text("parameterName")))
            syncParameter();
    }));
}

void ToggleSwitchWidget::syncParameter()
{
    const QString parameter = text("parameterName");
    if (parameter.isEmpty())
        return;
    const auto sample = context()->projectData()->parameterSample(parameter);
    const bool boolean = sample.value.typeId() == QMetaType::Bool;
    const bool valid = boolean && sample.quality == DataQuality::Current;
    m_control->setEnabled(boolean);
    setChecked(valid && sample.value.toBool());
    setBindingProblem(valid ? QString() : dataQualityText(boolean ? sample.quality : DataQuality::ConfigurationError),
                      boolean ? sample.detail : tr("请选择布尔工程参数：%1").arg(parameter));
}

void ToggleSwitchWidget::updateCaption()
{
    const auto label = text("label");
    if (m_label) {
        m_label->setText(label);
    } else {
        const auto checkedLabel = text("checkedLabel");
        const bool useCheckedLabel = m_checked && m_switchStyle != QStringLiteral("复选框") && // i18n: value
                                     !checkedLabel.trimmed().isEmpty();
        m_button->setText(useCheckedLabel ? checkedLabel : label);
    }
}

void ToggleSwitchWidget::setChecked(bool checked)
{
    m_checked = checked;
    if (m_switch) {
        const QSignalBlocker blocker(m_switch);
        m_switch->setChecked(checked);
    } else {
        const QSignalBlocker blocker(m_button);
        m_button->setChecked(checked);
    }
    updateCaption();
}

void ToggleSwitchWidget::applyBoundValue(const QVariant &value, const BindingEntry &)
{
    if (!text("parameterName").isEmpty())
        return;
    if (text("onCondition") != QStringLiteral("等于指定值")) { // i18n: value
        if (const auto checked = bindingBoolean(value)) {
            setChecked(*checked);
        }
        return;
    }

    const auto number = bindingFloat(value);
    const auto on = bindingFloat(text("onValue"));
    if (!number || !on) {
        return;
    }
    const bool isOn = *number == *on;
    const QString offText = text("offFeedbackValue").trimmed();
    if (!offText.isEmpty()) {
        const auto off = bindingFloat(offText);
        if (!off || *off == *on || (!isOn && *number != *off)) {
            return;
        }
    }
    setChecked(isOn);
}

void ToggleSwitchWidget::checkedEdited(bool checked)
{
    if (!context()) {
        setChecked(checked);
        return;
    }
    const auto notify = [this] {
        if (flag("notify"))
            context()->notify(text("notifyTitle"), text("notifyContent"), text("notifyType"), integer("notifyDuration"));
    };
    const QString parameter = text("parameterName");
    if (!parameter.isEmpty()) {
        auto *data = context()->projectData();
        const auto prevSample = data->parameterSample(parameter);
        const QString oldValue = sampleValueText(prevSample);
        const QString newValue = checked ? QStringLiteral("true") : QStringLiteral("false");
        QPointer<ToggleSwitchWidget> self(this);
        QPointer<ProjectData> dataGuard(data);
        if (!authorizeWidgetWrite(this, tr("修改参数 %1").arg(parameter), QStringLiteral("Parameter"),
                                  QStringLiteral("set_parameter"), parameter, oldValue, newValue)) {
            if (self)
                syncParameter();
            return;
        }
        if (!self || !dataGuard || !context())
            return;
        if (prevSample.value.typeId() == QMetaType::Bool && dataGuard->setParameter(parameter, newValue)) {
            recordWidgetAudit(context(), QStringLiteral("Parameter"), QStringLiteral("set_parameter"), parameter,
                              oldValue, newValue, WriteOutcome::Acknowledged, tr("修改参数 %1").arg(parameter));
            notify();
        }
        syncParameter();
        return;
    }
    const auto command = encodeWidgetCommand(*this, [this, checked](const QJsonObject &props) {
        return CommandEncoder::switchFromProperties(props, checked, frameTemplates());
    });
    const bool sends = command.command || !command.error.isEmpty();
    if (sends && confirmsSend()) {
        const bool previous = m_checked;
        setChecked(previous);
        requestSend(command, [this, previous, checked, notify] {
            if (m_checked == previous)
                setChecked(checked);
            notify();
        });
        return;
    }
    if ((sends && !confirmsSend()) || (!sends && !text("requiredRole").trimmed().isEmpty())) {
        const QString summary = text("label").trimmed().isEmpty() ? typeName() : text("label").trimmed();
        QPointer<ToggleSwitchWidget> self(this);
        if (!authorizeWidgetWrite(this, summary, QStringLiteral("UI"),
                                  sends ? QStringLiteral("command_send") : QStringLiteral("input_select"),
                                  property("fhmiWidgetId").toString(), m_checked ? QStringLiteral("true") : QStringLiteral("false"),
                                  checked ? QStringLiteral("true") : QStringLiteral("false"))) {
            if (self)
                setChecked(m_checked);
            return;
        }
        if (!self || !context())
            return;
    }
    setChecked(checked);
    context()->writeModbusSlaves(this, checked ? 1 : 0, sends);
    if (sends)
        requestSend(command);
    notify();
}

// ---------------------------------------------------------------------------
// Slider
// ---------------------------------------------------------------------------

SliderWidget::SliderWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    m_slider = new FluentQt::Slider(Qt::Horizontal, this);
    m_minLabel = new FluentQt::CaptionLabel(this);
    m_maxLabel = new FluentQt::CaptionLabel(this);
    m_minLabel->hide();
    m_maxLabel->hide();
    // The labels are in the row from the start, so a hidden one takes no room: with showRange off the
    // slider fills the widget as it did before the labels existed.
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(QMargins());
    row->setSpacing(6);
    row->addWidget(m_minLabel, 0, Qt::AlignVCenter);
    row->addWidget(m_slider, 1);
    row->addWidget(m_maxLabel, 0, Qt::AlignVCenter);
}

// The Fluent slider moves its handle in valueChanged, so the signal stays connected and
// a guard keeps programmatic changes from being sent as commands.
void SliderWidget::apply()
{
    const QScopedValueRollback quiet(m_quiet, true);
    m_slider->setRange(integer("minimum"), integer("maximum"));
    setValue(integer("value"));
    // Read back from the slider, so the labels show the range it actually has after normalizing.
    m_minLabel->setText(QString::number(m_slider->minimum()));
    m_maxLabel->setText(QString::number(m_slider->maximum()));
    const bool showRange = flag("showRange");
    m_minLabel->setVisible(showRange);
    m_maxLabel->setVisible(showRange);
}

void SliderWidget::setValue(int value)
{
    const QScopedValueRollback quiet(m_quiet, true);
    m_slider->setValue(value);
    m_value = m_slider->value();
}

void SliderWidget::applyBoundValue(const QVariant &value, const BindingEntry &)
{
    if (m_held)
        return;
    if (const auto number = bindingInteger(value))
        setValue(*number);
}

// A drag sends once, when the mouse lets go, instead of a command for every value the handle passes;
// keys and the wheel move in steps and send each one.
// A configured local Modbus binding can write the value when device sending is off.
void SliderWidget::onAttached()
{
    // FluentQt's slider never sets QSlider::isSliderDown(), and a drag that starts on the groove
    // emits no pressed/released signals, so the mouse is watched on the slider and its handle.
    m_slider->installEventFilter(this);
    m_slider->handle()->installEventFilter(this);
    live(connect(m_slider, &QSlider::valueChanged, this, [this](int value) {
        if (!m_quiet && !m_held) {
            sendValue(value);
        }
    }));
}

void SliderWidget::onDetached()
{
    m_slider->removeEventFilter(this);
    m_slider->handle()->removeEventFilter(this);
    m_held = false;
}

bool SliderWidget::eventFilter(QObject *watched, QEvent *event)
{
    const bool left = (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease)
                      && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton;
    if (left && event->type() == QEvent::MouseButtonPress) {
        m_held = true;
        m_pressValue = m_slider->value(); // before a press on the groove moves it
    } else if (left && m_held) {
        m_held = false;
        if (m_slider->value() != m_pressValue) {
            sendValue(m_slider->value());
        }
    }
    return HmiWidget::eventFilter(watched, event);
}

void SliderWidget::sendValue(int value)
{
    const bool sends = widgetSendsCommands(typeName(), properties());
    const auto command = sends ? encodeWidgetCommand(*this, [this, value](const QJsonObject &props) {
        return CommandEncoder::encode(props, QString::number(value), nullptr, frameTemplates());
    }) : CommandResult{};
    if (sends && confirmsSend()) {
        const int previous = m_value;
        setValue(previous);
        requestSend(command, [this, previous, value] {
            if (m_value == previous)
                setValue(value);
        });
        return;
    }
    if ((sends && !confirmsSend()) || (!sends && !text("requiredRole").trimmed().isEmpty())) {
        const QString id = property("fhmiWidgetId").toString();
        const QString summary = id.isEmpty() ? typeName() : id;
        QPointer<SliderWidget> self(this);
        if (!authorizeWidgetWrite(this, summary, QStringLiteral("UI"),
                                  sends ? QStringLiteral("command_send") : QStringLiteral("input_select"), summary,
                                  QString::number(m_value), QString::number(value))) {
            if (self)
                setValue(m_value);
            return;
        }
        if (!self || !context())
            return;
    }
    m_value = value;
    context()->writeModbusSlaves(this, value, sends);
    if (sends)
        requestSend(command);
}

// ---------------------------------------------------------------------------
// SpinBox
// ---------------------------------------------------------------------------

SpinBoxWidget::SpinBoxWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    setNumberMode(false);
}

void SpinBoxWidget::setNumberMode(bool decimal)
{
    if (m_editor && decimal == (m_doubleSpin != nullptr))
        return;
    QAbstractSpinBox *previous = m_editor;
    m_spin = nullptr;
    m_doubleSpin = nullptr;
    if (decimal) {
        m_doubleSpin = new FluentQt::DoubleSpinBox(this);
        connect(m_doubleSpin, &QDoubleSpinBox::valueChanged, this, &SpinBoxWidget::valueEdited);
        m_editor = m_doubleSpin;
    } else {
        m_spin = new FluentQt::SpinBox(this);
        connect(m_spin, &QSpinBox::valueChanged, this, [this](int value) { valueEdited(value); });
        m_editor = m_spin;
    }
    m_editor->setObjectName(QStringLiteral("hmiNumericInput"));
    m_editor->setKeyboardTracking(false);
    m_editingText = false;
    auto *line = m_editor->findChild<QLineEdit *>(QString(), Qt::FindDirectChildrenOnly);
    connect(line, &QLineEdit::textEdited, this, [this] { m_editingText = true; });
    connect(m_editor, &QAbstractSpinBox::editingFinished, this, [this] { m_editingText = false; });
    if (previous) {
        delete layout()->replaceWidget(previous, m_editor);
        delete previous;
    } else {
        static_cast<QHBoxLayout *>(layout())->addWidget(m_editor);
    }
    m_editor->show();
}

void SpinBoxWidget::apply()
{
    const double configured = real("value");
    const double value = !isLive() || !m_applied || configured != m_configuredValue ? configured : m_value;
    setNumberMode(text("numberMode") == QStringLiteral("小数")); // i18n: value
    const QSignalBlocker blocker(m_editor);
    const QString suffix = text("suffix");
    const QString displayedSuffix = suffix.isEmpty() ? QString() : QStringLiteral(" ") + suffix;
    if (m_doubleSpin) {
        m_doubleSpin->setDecimals(std::clamp(integer("decimals"), 0, 6));
        m_doubleSpin->setRange(real("minimum"), real("maximum"));
        const double scale = std::pow(10., m_doubleSpin->decimals());
        m_doubleSpin->setSingleStep(std::max(1., std::round(real("singleStep") * scale)) / scale);
        m_doubleSpin->setSuffix(displayedSuffix);
    } else {
        m_spin->setRange(integer("minimum"), integer("maximum"));
        m_spin->setSingleStep(std::max(1, qRound(real("singleStep"))));
        m_spin->setSuffix(displayedSuffix);
    }
    m_configuredValue = configured;
    m_applied = true;
    setValue(value);
}

void SpinBoxWidget::setValue(double value)
{
    const QSignalBlocker blocker(m_editor);
    if (m_doubleSpin) {
        m_doubleSpin->setValue(value);
        m_value = m_doubleSpin->value();
    } else {
        m_spin->setValue(qRound(value));
        m_value = m_spin->value();
    }
}

void SpinBoxWidget::applyBoundValue(const QVariant &value, const BindingEntry &)
{
    if (m_editingText)
        return;
    if (m_doubleSpin) {
        if (const auto number = bindingFloat(value))
            setValue(*number);
    } else {
        if (const auto number = bindingInteger(value))
            setValue(*number);
    }
}

void SpinBoxWidget::valueEdited(double value)
{
    m_editingText = false;
    if (value == m_value)
        return;
    const bool sends = context() && widgetSendsCommands(typeName(), properties());
    const QString number = m_doubleSpin ? QString::number(value, 'g', QLocale::FloatingPointShortest)
                                        : QString::number(int(value));
    const auto command = sends ? encodeWidgetCommand(*this, [this, &number](const QJsonObject &props) {
        return CommandEncoder::encode(props, number, nullptr, frameTemplates());
    }) : CommandResult{};
    if (sends && confirmsSend()) {
        const double previous = m_value;
        setValue(previous);
        requestSend(command, [this, previous, value] {
            if (m_value == previous)
                setValue(value);
        });
        return;
    }
    if (context() && ((sends && !confirmsSend()) || (!sends && !text("requiredRole").trimmed().isEmpty()))) {
        const QString id = property("fhmiWidgetId").toString();
        const QString summary = id.isEmpty() ? typeName() : id;
        QPointer<SpinBoxWidget> self(this);
        if (!authorizeWidgetWrite(this, summary, QStringLiteral("UI"),
                                  sends ? QStringLiteral("command_send") : QStringLiteral("input_select"), summary,
                                  QString::number(m_value, 'g', QLocale::FloatingPointShortest), number)) {
            if (self)
                setValue(m_value);
            return;
        }
        if (!self || !context())
            return;
    }
    m_value = value;
    if (!context())
        return;
    context()->writeModbusSlaves(this, value, sends);
    if (sends)
        requestSend(command);
}

} // namespace fhmi
