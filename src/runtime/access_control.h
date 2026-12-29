#pragma once

#include "core/runtime_policy.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QObject>
#include <QtCore/QPair>
#include <QtCore/QString>

#include <functional>
#include <optional>

class QTimer;
class QWidget;

namespace fhmi {

class AccessController : public QObject
{
    Q_OBJECT
  public:
    using PromptHandler =
        std::function<std::optional<QPair<AccessRole, QString>>(AccessRole required, const QString &summary)>;

    explicit AccessController(QObject *parent = nullptr);
    void configure(const RuntimePolicy &policy);
    const RuntimePolicy &policy() const;
    bool isEnabled() const;
    AccessRole currentRole() const;
    bool isAuthorized(AccessRole required) const;
    bool isConnectionConfigLocked() const;
    quint64 sessionGeneration() const;
    bool login(AccessRole role, const QString &pin, QString *error = nullptr);
    void logoutToDefault();
    void recordUserActivity();
    bool ensureAuthorized(AccessRole required, const QString &actionSummary, QWidget *parent = nullptr);
    bool verifyPinForRole(AccessRole minRole, const QString &actionSummary, QWidget *parent = nullptr);
    bool showRoleSwitchDialog(QWidget *parent = nullptr);
    void setPromptHandlerForTest(PromptHandler handler);
    void setClock(std::function<qint64()> clock);
    void checkInactivityTimeout();

  signals:
    void roleChanged(fhmi::AccessRole role);
    void policyChanged();
    void loginFailed(fhmi::AccessRole attemptedRole, const QString &reason);

  private:
    qint64 nowMs() const;
    bool roleNeedsPin(AccessRole role) const;
    bool hasAnyConfiguredPinAtOrAbove(AccessRole required) const;
    std::optional<AccessRole> matchPinForRole(AccessRole role, const QString &pin, QString *error);
    void updateInactivityTimer();

    RuntimePolicy m_policy;
    AccessRole m_currentRole = AccessRole::Operator;
    quint64 m_sessionGeneration = 1;
    int m_failedAttempts = 0;
    qint64 m_lockoutUntilMs = 0;
    PromptHandler m_promptHandler;
    std::function<qint64()> m_clock;
    QElapsedTimer m_steady;
    QTimer *m_inactivityTimer = nullptr;
    qint64 m_lastActivityMs = 0;
};

} // namespace fhmi
