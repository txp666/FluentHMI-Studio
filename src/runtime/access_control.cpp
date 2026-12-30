#include "runtime/access_control.h"

#include "runtime/app_dialog.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Color.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>

#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>

#include <algorithm>
#include <array>
#include <utility>

namespace fhmi {
namespace {

constexpr int kInactivityCheckIntervalMs = 10000;
constexpr int kMaxConsecutiveFailures = 5;
constexpr qint64 kFailureCooldownMs = 30000;
constexpr std::array<AccessRole, 4> kAllRoles = {
    AccessRole::Observer,
    AccessRole::Operator,
    AccessRole::Engineer,
    AccessRole::Admin,
};

} // namespace

AccessController::AccessController(QObject *parent) : QObject(parent)
{
    m_steady.start();
    m_lastActivityMs = nowMs();
    m_inactivityTimer = new QTimer(this);
    m_inactivityTimer->setInterval(kInactivityCheckIntervalMs);
    connect(m_inactivityTimer, &QTimer::timeout, this, &AccessController::checkInactivityTimeout);
}

void AccessController::configure(const RuntimePolicy &policy)
{
    m_policy = policy;
    const AccessRole nextRole = m_policy.accessControl.defaultRole;
    const bool roleDidChange = (m_currentRole != nextRole);
    m_currentRole = nextRole;
    ++m_sessionGeneration;
    m_failedAttempts = 0;
    m_lockoutUntilMs = 0;
    m_lastActivityMs = nowMs();
    updateInactivityTimer();
    if (roleDidChange) {
        emit roleChanged(m_currentRole);
    }
    emit policyChanged();
}

const RuntimePolicy &AccessController::policy() const { return m_policy; }

bool AccessController::isEnabled() const { return m_policy.accessControl.enabled; }

AccessRole AccessController::currentRole() const { return m_currentRole; }

quint64 AccessController::sessionGeneration() const { return m_sessionGeneration; }

bool AccessController::isAuthorized(AccessRole required) const
{
    if (!isEnabled()) {
        return true;
    }
    return roleRank(m_currentRole) >= roleRank(required);
}

bool AccessController::isConnectionConfigLocked() const
{
    return isEnabled() && m_policy.accessControl.lockConnectionConfig && !isAuthorized(AccessRole::Engineer);
}

std::optional<AccessRole> AccessController::matchPinForRole(AccessRole role, const QString &pin, QString *error)
{
    if (error) {
        error->clear();
    }

    const qint64 now = nowMs();
    if (m_lockoutUntilMs > now) {
        const qint64 remainSec = std::max<qint64>(1, (m_lockoutUntilMs - now + 999) / 1000);
        const QString msg = tr("连续验证失败次数过多，请 %1 秒后重试").arg(remainSec);
        if (error) {
            *error = msg;
        }
        emit loginFailed(role, msg);
        return std::nullopt;
    }

    if (!hasAnyConfiguredPinAtOrAbove(role)) {
        const QString msg = tr("未配置该角色或更高角色的 PIN 码");
        if (error) {
            *error = msg;
        }
        emit loginFailed(role, msg);
        return std::nullopt;
    }

    if (pin.isEmpty()) {
        const QString msg = tr("请输入 PIN 码");
        if (error) {
            *error = msg;
        }
        emit loginFailed(role, msg);
        return std::nullopt;
    }

    // Check exact requested role first, then higher roles so a higher role's PIN (e.g. Admin) satisfies Engineer.
    std::optional<AccessRole> matchedRole;
    const auto exactIt = m_policy.accessControl.rolePins.constFind(role);
    if (exactIt != m_policy.accessControl.rolePins.constEnd() && exactIt.value().isConfigured() &&
        verifyPin(pin, exactIt.value())) {
        matchedRole = role;
    } else {
        for (const AccessRole candidate : kAllRoles) {
            if (roleRank(candidate) <= roleRank(role)) {
                continue;
            }
            const auto it = m_policy.accessControl.rolePins.constFind(candidate);
            if (it != m_policy.accessControl.rolePins.constEnd() && it.value().isConfigured() &&
                verifyPin(pin, it.value())) {
                matchedRole = candidate;
                break;
            }
        }
    }

    if (!matchedRole) {
        ++m_failedAttempts;
        QString msg = tr("PIN 码错误");
        if (m_failedAttempts >= kMaxConsecutiveFailures) {
            m_lockoutUntilMs = now + kFailureCooldownMs;
            msg = tr("连续验证失败次数过多，请 %1 秒后重试").arg(kFailureCooldownMs / 1000);
        }
        if (error) {
            *error = msg;
        }
        emit loginFailed(role, msg);
        return std::nullopt;
    }

    m_failedAttempts = 0;
    m_lockoutUntilMs = 0;
    return matchedRole;
}

bool AccessController::login(AccessRole role, const QString &pin, QString *error)
{
    if (error) {
        error->clear();
    }
    if (!isEnabled()) {
        const bool changed = (m_currentRole != role);
        m_currentRole = role;
        ++m_sessionGeneration;
        m_lastActivityMs = nowMs();
        if (changed) {
            emit roleChanged(m_currentRole);
        }
        return true;
    }

    if (!roleNeedsPin(role)) {
        const bool changed = (m_currentRole != role);
        m_currentRole = role;
        ++m_sessionGeneration;
        m_lastActivityMs = nowMs();
        updateInactivityTimer();
        if (changed) {
            emit roleChanged(m_currentRole);
        }
        return true;
    }

    const auto matchedRole = matchPinForRole(role, pin, error);
    if (!matchedRole) {
        return false;
    }

    const bool changed = (m_currentRole != *matchedRole);
    m_currentRole = *matchedRole;
    ++m_sessionGeneration;
    m_lastActivityMs = nowMs();
    updateInactivityTimer();
    if (changed) {
        emit roleChanged(m_currentRole);
    }
    return true;
}

void AccessController::logoutToDefault()
{
    const AccessRole target = m_policy.accessControl.defaultRole;
    m_lastActivityMs = nowMs();
    const bool changed = (m_currentRole != target);
    m_currentRole = target;
    ++m_sessionGeneration;
    updateInactivityTimer();
    if (changed) {
        emit roleChanged(m_currentRole);
    }
}

void AccessController::recordUserActivity() { m_lastActivityMs = nowMs(); }

bool AccessController::ensureAuthorized(AccessRole required, const QString &actionSummary, QWidget *parent)
{
    checkInactivityTimeout();
    if (isAuthorized(required)) {
        recordUserActivity();
        return true;
    }

    if (m_promptHandler) {
        const auto response = m_promptHandler(required, actionSummary);
        if (!response.has_value()) {
            return false;
        }
        if (roleRank(response->first) < roleRank(required)) {
            emit loginFailed(response->first, tr("所选角色权限不足"));
            return false;
        }
        QString err;
        if (!login(response->first, response->second, &err)) {
            return false;
        }
        return isAuthorized(required);
    }

    QPointer<AccessController> self(this);
    AppDialog dialog(tr("权限验证"), visibleWindow(parent));
    dialog.setObjectName(QStringLiteral("accessAuthDialog"));
    dialog.setPreferredSize(QSize(460, 365));

    const QString detailText =
        actionSummary.trimmed().isEmpty()
            ? tr("当前操作需要 %1 或更高权限，请输入对应的 PIN 码。").arg(roleDisplayName(required))
            : tr("执行“%1”需要 %2 或更高权限，请输入对应的 PIN 码。")
                  .arg(actionSummary.trimmed(), roleDisplayName(required));
    auto *descLabel = new FluentQt::BodyLabel(detailText, dialog.widget());
    descLabel->setWordWrap(true);
    dialog.viewLayout()->addWidget(descLabel);

    auto *form = new QFormLayout;
    form->setContentsMargins(0, 6, 0, 0);
    form->setSpacing(10);
    dialog.viewLayout()->addLayout(form);

    auto *roleCombo = new FluentQt::ComboBox(dialog.widget());
    roleCombo->setObjectName(QStringLiteral("accessRoleCombo"));
    int defaultIdx = -1;
    int firstConfiguredIdx = -1;
    for (const AccessRole candidate : kAllRoles) {
        if (roleRank(candidate) < roleRank(required)) {
            continue;
        }
        const int idx = roleCombo->count();
        roleCombo->addItem(roleDisplayName(candidate), QIcon(), int(candidate));
        if (candidate == required) {
            defaultIdx = idx;
        }
        const auto it = m_policy.accessControl.rolePins.constFind(candidate);
        if (firstConfiguredIdx < 0 && it != m_policy.accessControl.rolePins.constEnd() && it.value().isConfigured()) {
            firstConfiguredIdx = idx;
        }
    }
    if (firstConfiguredIdx >= 0 &&
        (!m_policy.accessControl.rolePins.contains(required) ||
         !m_policy.accessControl.rolePins.value(required).isConfigured())) {
        roleCombo->setCurrentIndex(firstConfiguredIdx);
    } else if (defaultIdx >= 0) {
        roleCombo->setCurrentIndex(defaultIdx);
    }

    auto *pinEdit = new FluentQt::PasswordLineEdit(dialog.widget());
    pinEdit->setObjectName(QStringLiteral("accessPinEdit"));
    pinEdit->setPlaceholderText(tr("请输入 PIN 码"));

    auto *errorLabel = new FluentQt::CaptionLabel(dialog.widget());
    errorLabel->setObjectName(QStringLiteral("accessErrorLabel"));
    errorLabel->setWordWrap(true);
    errorLabel->setTextColor(
        FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Light),
        FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Dark));

    form->addRow(tr("登录角色"), roleCombo);
    form->addRow(tr("PIN 码"), pinEdit);
    form->addRow(errorLabel);

    dialog.yesButton()->setText(tr("验证并继续"));
    connect(pinEdit, &QLineEdit::returnPressed, dialog.yesButton(), &QPushButton::click);

    dialog.setValidator([this, self, roleCombo, pinEdit, errorLabel, required]() {
        if (!self) {
            return false;
        }
        const auto selectedRole = static_cast<AccessRole>(roleCombo->currentData().toInt());
        QString err;
        if (!login(selectedRole, pinEdit->text(), &err)) {
            errorLabel->setText(err.isEmpty() ? tr("权限验证失败") : err);
            pinEdit->selectAll();
            pinEdit->setFocus();
            return false;
        }
        if (!isAuthorized(required)) {
            errorLabel->setText(tr("所选角色权限不足"));
            return false;
        }
        errorLabel->clear();
        return true;
    });

    pinEdit->setFocus();
    return dialog.exec() == QDialog::Accepted && self && isAuthorized(required);
}

bool AccessController::verifyPinForRole(AccessRole minRole, const QString &actionSummary, QWidget *parent)
{
    checkInactivityTimeout();

    if (m_promptHandler) {
        const auto response = m_promptHandler(minRole, actionSummary);
        if (!response.has_value()) {
            return false;
        }
        if (roleRank(response->first) < roleRank(minRole)) {
            emit loginFailed(response->first, tr("所选角色权限不足"));
            return false;
        }
        QString err;
        if (!matchPinForRole(response->first, response->second, &err)) {
            return false;
        }
        recordUserActivity();
        return true;
    }

    QPointer<AccessController> self(this);
    AppDialog dialog(tr("权限验证"), visibleWindow(parent));
    dialog.setObjectName(QStringLiteral("accessVerifyPinDialog"));
    dialog.setPreferredSize(QSize(460, 365));

    const QString detailText =
        actionSummary.trimmed().isEmpty()
            ? tr("当前操作需要 %1 或更高权限，请输入对应的 PIN 码。").arg(roleDisplayName(minRole))
            : tr("执行“%1”需要 %2 或更高权限，请输入对应的 PIN 码。")
                  .arg(actionSummary.trimmed(), roleDisplayName(minRole));
    auto *descLabel = new FluentQt::BodyLabel(detailText, dialog.widget());
    descLabel->setWordWrap(true);
    dialog.viewLayout()->addWidget(descLabel);

    auto *form = new QFormLayout;
    form->setContentsMargins(0, 6, 0, 0);
    form->setSpacing(10);
    dialog.viewLayout()->addLayout(form);

    auto *roleCombo = new FluentQt::ComboBox(dialog.widget());
    roleCombo->setObjectName(QStringLiteral("accessVerifyRoleCombo"));
    int defaultIdx = -1;
    int firstConfiguredIdx = -1;
    for (const AccessRole candidate : kAllRoles) {
        if (roleRank(candidate) < roleRank(minRole)) {
            continue;
        }
        const int idx = roleCombo->count();
        roleCombo->addItem(roleDisplayName(candidate), QIcon(), int(candidate));
        if (candidate == minRole) {
            defaultIdx = idx;
        }
        const auto it = m_policy.accessControl.rolePins.constFind(candidate);
        if (firstConfiguredIdx < 0 && it != m_policy.accessControl.rolePins.constEnd() && it.value().isConfigured()) {
            firstConfiguredIdx = idx;
        }
    }
    if (firstConfiguredIdx >= 0 &&
        (!m_policy.accessControl.rolePins.contains(minRole) ||
         !m_policy.accessControl.rolePins.value(minRole).isConfigured())) {
        roleCombo->setCurrentIndex(firstConfiguredIdx);
    } else if (defaultIdx >= 0) {
        roleCombo->setCurrentIndex(defaultIdx);
    }

    auto *pinEdit = new FluentQt::PasswordLineEdit(dialog.widget());
    pinEdit->setObjectName(QStringLiteral("accessVerifyPinEdit"));
    pinEdit->setPlaceholderText(tr("请输入 PIN 码"));

    auto *errorLabel = new FluentQt::CaptionLabel(dialog.widget());
    errorLabel->setObjectName(QStringLiteral("accessVerifyErrorLabel"));
    errorLabel->setWordWrap(true);
    errorLabel->setTextColor(
        FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Light),
        FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Dark));

    form->addRow(tr("登录角色"), roleCombo);
    form->addRow(tr("PIN 码"), pinEdit);
    form->addRow(errorLabel);

    dialog.yesButton()->setText(tr("验证并继续"));
    connect(pinEdit, &QLineEdit::returnPressed, dialog.yesButton(), &QPushButton::click);

    bool verified = false;
    dialog.setValidator([this, self, roleCombo, pinEdit, errorLabel, minRole, &verified]() {
        if (!self) {
            return false;
        }
        const auto selectedRole = static_cast<AccessRole>(roleCombo->currentData().toInt());
        if (roleRank(selectedRole) < roleRank(minRole)) {
            errorLabel->setText(tr("所选角色权限不足"));
            return false;
        }
        QString err;
        if (!matchPinForRole(selectedRole, pinEdit->text(), &err)) {
            errorLabel->setText(err.isEmpty() ? tr("权限验证失败") : err);
            pinEdit->selectAll();
            pinEdit->setFocus();
            return false;
        }
        verified = true;
        errorLabel->clear();
        return true;
    });

    pinEdit->setFocus();
    if (dialog.exec() == QDialog::Accepted && self && verified) {
        recordUserActivity();
        return true;
    }
    return false;
}

bool AccessController::showRoleSwitchDialog(QWidget *parent)
{
    checkInactivityTimeout();

    if (m_promptHandler) {
        const auto response = m_promptHandler(m_policy.accessControl.defaultRole, tr("切换操作角色"));
        if (!response.has_value()) {
            return false;
        }
        if (response->first == m_policy.accessControl.defaultRole && response->second.isEmpty() &&
            !roleNeedsPin(response->first)) {
            logoutToDefault();
            return true;
        }
        QString err;
        return login(response->first, response->second, &err);
    }

    QPointer<AccessController> self(this);
    AppDialog dialog(tr("切换操作角色"), visibleWindow(parent));
    dialog.setObjectName(QStringLiteral("accessRoleSwitchDialog"));
    dialog.setPreferredSize(QSize(460, 390));

    auto *statusLabel =
        new FluentQt::BodyLabel(tr("当前角色：%1").arg(roleDisplayName(m_currentRole)), dialog.widget());
    dialog.viewLayout()->addWidget(statusLabel);

    auto *form = new QFormLayout;
    form->setContentsMargins(0, 6, 0, 0);
    form->setSpacing(10);
    dialog.viewLayout()->addLayout(form);

    auto *roleCombo = new FluentQt::ComboBox(dialog.widget());
    roleCombo->setObjectName(QStringLiteral("accessRoleSwitchCombo"));
    int currentIdx = 0;
    for (const AccessRole candidate : kAllRoles) {
        const int idx = roleCombo->count();
        roleCombo->addItem(roleDisplayName(candidate), QIcon(), int(candidate));
        if (candidate == m_currentRole) {
            currentIdx = idx;
        }
    }
    roleCombo->setCurrentIndex(currentIdx);

    auto *pinEdit = new FluentQt::PasswordLineEdit(dialog.widget());
    pinEdit->setObjectName(QStringLiteral("accessRoleSwitchPinEdit"));

    auto *errorLabel = new FluentQt::CaptionLabel(dialog.widget());
    errorLabel->setObjectName(QStringLiteral("accessRoleSwitchErrorLabel"));
    errorLabel->setWordWrap(true);
    errorLabel->setTextColor(
        FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Light),
        FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground, FluentQt::Theme::Dark));

    form->addRow(tr("目标角色"), roleCombo);
    form->addRow(tr("PIN 码"), pinEdit);
    form->addRow(errorLabel);

    const auto updatePinState = [this, self, roleCombo, pinEdit, errorLabel]() {
        if (!self) {
            return;
        }
        const auto selectedRole = static_cast<AccessRole>(roleCombo->currentData().toInt());
        const bool needs = isEnabled() && roleNeedsPin(selectedRole);
        pinEdit->setEnabled(needs);
        pinEdit->setPlaceholderText(needs ? tr("请输入 PIN 码") : tr("切换至该角色无需输入 PIN 码"));
        if (!needs) {
            pinEdit->clear();
        }
        errorLabel->clear();
    };
    connect(roleCombo, &FluentQt::ComboBox::currentIndexChanged, &dialog, [updatePinState](int) { updatePinState(); });
    updatePinState();

    bool lockedToDefault = false;
    if (isEnabled() && roleRank(m_currentRole) > roleRank(m_policy.accessControl.defaultRole)) {
        auto *lockRow = new QHBoxLayout;
        lockRow->setContentsMargins(0, 4, 0, 0);
        auto *lockBtn = new FluentQt::PushButton(
            tr("恢复默认角色（%1）").arg(roleDisplayName(m_policy.accessControl.defaultRole)), dialog.widget());
        lockBtn->setObjectName(QStringLiteral("accessLockDefaultButton"));
        lockRow->addWidget(lockBtn);
        lockRow->addStretch(1);
        dialog.viewLayout()->addLayout(lockRow);
        connect(lockBtn, &QPushButton::clicked, &dialog, [this, self, &dialog, &lockedToDefault]() {
            if (!self) {
                return;
            }
            logoutToDefault();
            lockedToDefault = true;
            dialog.accept();
        });
    }

    dialog.yesButton()->setText(tr("切换角色"));
    connect(pinEdit, &QLineEdit::returnPressed, dialog.yesButton(), &QPushButton::click);

    dialog.setValidator([this, self, roleCombo, pinEdit, errorLabel, &lockedToDefault]() {
        if (!self) {
            return false;
        }
        if (lockedToDefault) {
            return true;
        }
        const auto selectedRole = static_cast<AccessRole>(roleCombo->currentData().toInt());
        QString err;
        if (!login(selectedRole, pinEdit->text(), &err)) {
            errorLabel->setText(err.isEmpty() ? tr("角色切换失败") : err);
            pinEdit->selectAll();
            pinEdit->setFocus();
            return false;
        }
        errorLabel->clear();
        return true;
    });

    if (pinEdit->isEnabled()) {
        pinEdit->setFocus();
    }
    return dialog.exec() == QDialog::Accepted && self;
}

void AccessController::setPromptHandlerForTest(PromptHandler handler) { m_promptHandler = std::move(handler); }

void AccessController::setClock(std::function<qint64()> clock)
{
    m_clock = std::move(clock);
    m_lastActivityMs = nowMs();
    m_failedAttempts = 0;
    m_lockoutUntilMs = 0;
}

void AccessController::checkInactivityTimeout()
{
    if (!isEnabled() || m_policy.accessControl.autoLockMinutes <= 0) {
        return;
    }
    if (roleRank(m_currentRole) <= roleRank(m_policy.accessControl.defaultRole)) {
        return;
    }
    const qint64 elapsedMs = nowMs() - m_lastActivityMs;
    const qint64 limitMs = qint64(m_policy.accessControl.autoLockMinutes) * 60000LL;
    if (elapsedMs >= limitMs) {
        logoutToDefault();
    }
}

qint64 AccessController::nowMs() const { return m_clock ? m_clock() : m_steady.elapsed(); }

bool AccessController::roleNeedsPin(AccessRole role) const
{
    if (!isEnabled()) {
        return false;
    }
    if (roleRank(role) <= roleRank(m_policy.accessControl.defaultRole)) {
        const auto it = m_policy.accessControl.rolePins.constFind(role);
        return it != m_policy.accessControl.rolePins.constEnd() && it.value().isConfigured();
    }
    return true;
}

bool AccessController::hasAnyConfiguredPinAtOrAbove(AccessRole required) const
{
    for (const AccessRole candidate : kAllRoles) {
        if (roleRank(candidate) < roleRank(required)) {
            continue;
        }
        const auto it = m_policy.accessControl.rolePins.constFind(candidate);
        if (it != m_policy.accessControl.rolePins.constEnd() && it.value().isConfigured()) {
            return true;
        }
    }
    return false;
}

void AccessController::updateInactivityTimer()
{
    if (!m_inactivityTimer) {
        return;
    }
    const bool shouldRun = isEnabled() && m_policy.accessControl.autoLockMinutes > 0 &&
                           roleRank(m_currentRole) > roleRank(m_policy.accessControl.defaultRole);
    if (shouldRun) {
        if (!m_inactivityTimer->isActive()) {
            m_inactivityTimer->start();
        }
    } else if (m_inactivityTimer->isActive()) {
        m_inactivityTimer->stop();
    }
}

} // namespace fhmi
