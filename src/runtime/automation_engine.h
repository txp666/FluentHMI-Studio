#pragma once

#include "core/message.h"
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QObject>
#include <optional>

class QTimer;

namespace fhmi {
class Project;
class RuntimeContext;

class AutomationEngine : public QObject
{
  public:
    explicit AutomationEngine(RuntimeContext *context);
    void configure(const Project &project);
    void start();
    void stop();
    void pagesChanged();
    bool fireTimerExpired(const QString &timerWidgetId, QString *firstErrorOut = nullptr);

  private:
    using Page = QPair<QString, int>;
    struct Rule
    {
        QString trigger;
        QString timerWidgetId;
        QString condition;
        QStringList inputs;
        Page page;
        QJsonArray actions;
        QTimer *timer = nullptr;
        std::optional<bool> lastKnownTruth;
    };

    QList<Page> activePages() const;
    void checkEdges(const Message *changed = nullptr);
    void fire(const QString &trigger, const Page &page = {});
    bool conditionMet(const Rule &rule) const;
    void execute(const Rule &rule);
    void writePoint(const QString &target, const QVariant &value);

    RuntimeContext *m_context;
    QJsonObject m_logic;
    QList<Rule> m_rules;
    QStringList m_tabIds;
    QList<Page> m_pages;
    enum class State { Stopped, Running, Stopping };
    State m_state = State::Stopped;
    int m_executionDepth = 0;
    quint64 m_runGeneration = 0;
};
} // namespace fhmi
