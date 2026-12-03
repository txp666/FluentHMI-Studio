#include "designer/expression_trial.h"
#include "core/binding.h"
#include "core/expression.h"
#include "core/project_logic.h"
#include "designer/project_logic_dialog.h"
#include "runtime/ui_helpers.h"
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <QtCore/QSignalBlocker>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {
ExpressionTrial::ExpressionTrial(QWidget *parent) : QWidget(parent)
{
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    box->addWidget(new FluentQt::StrongBodyLabel(tr("表达式试算"), this));
    auto *table = new FluentQt::TableWidget(this);
    m_inputs = table;
    table->setObjectName("expressionTrialInputs");
    configureTablePanel(table, 30);
    table->setColumnCount(2);
    table->setHorizontalHeaderLabels({tr("依赖数据点"), tr("试算输入")});
    table->setColumnWidth(0, 160);
    table->horizontalHeader()->setStretchLastSection(true);
    box->addWidget(table);
    m_result = new FluentQt::BodyLabel(this);
    m_result->setObjectName("expressionTrialResult");
    m_result->setTextFormat(Qt::PlainText);
    box->addWidget(m_result);
    connect(table, &QTableWidget::itemChanged, this, &ExpressionTrial::evaluate);
    connect(table->verticalHeader(), &QHeaderView::sectionResized, this, &ExpressionTrial::updateInputHeight);
    connect(table->horizontalHeader(), &QHeaderView::geometriesChanged, this, &ExpressionTrial::updateInputHeight);
}

void ExpressionTrial::updateInputHeight()
{
    int height = m_inputs->horizontalHeader()->height() + 2 * m_inputs->frameWidth();
    for (int row = 0; row < std::min(4, m_inputs->rowCount()); ++row)
        height += m_inputs->rowHeight(row);
    if (m_inputs->minimumHeight() != height)
        m_inputs->setFixedHeight(height);
}

void ExpressionTrial::setExpression(const QString &expression, const QJsonObject &logic)
{
    m_expression = expression;
    const auto names = Expression::references(expression);
    if (names != m_dependencies) {
        QHash<QString, QString> previous;
        for (int i = 0; i < m_dependencies.size(); ++i)
            previous.insert(m_dependencies.at(i), m_inputs->item(i, 1)->text());
        const QSignalBlocker block(m_inputs);
        m_dependencies = names;
        m_inputs->setRowCount(int(names.size()));
        for (int i = 0; i < names.size(); ++i) {
            auto *name = new QTableWidgetItem(names.at(i));
            name->setFlags(name->flags() & ~Qt::ItemIsEditable);
            m_inputs->setItem(i, 0, name);
            const auto initial = findDataPoint(logic, name->text()).value("initialValue");
            m_inputs->setItem(
                i, 1,
                new QTableWidgetItem(previous.value(
                    name->text(), initial.isUndefined() ? QStringLiteral("0") : displayString(initial.toVariant()))));
        }
    }
    m_inputs->setVisible(!names.isEmpty());
    updateInputHeight();
    evaluate();
}
void ExpressionTrial::evaluate()
{
    const auto result = Expression::evaluate(m_expression, {}, [this](const QString &name) {
        const int row = int(m_dependencies.indexOf(name));
        return row < 0 ? QVariant{} : scalarValue(m_inputs->item(row, 1)->text()).toVariant();
    });
    m_result->setText(result.isValid() ? tr("试算结果 %1").arg(displayString(result)) : tr("表达式无法得出有效结果"));
}
} // namespace fhmi
