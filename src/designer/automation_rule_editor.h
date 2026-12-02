#pragma once

#include <QtWidgets/QWidget>
#include <functional>

namespace FluentQt {
class TableWidget;
}

namespace fhmi {
class Project;

// The project logic dialog owns the draft. An accepted rule edits that draft in place.
class AutomationRulesPage : public QWidget
{
  public:
    AutomationRulesPage(Project *draft, std::function<void()> syncDraft, QWidget *parent);
    void refresh();

  private:
    void edit(int row);
    Project *m_draft;
    std::function<void()> m_syncDraft;
    FluentQt::TableWidget *m_table;
};
} // namespace fhmi
