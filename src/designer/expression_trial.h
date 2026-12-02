#pragma once
#include <QtCore/QJsonObject>
#include <QtWidgets/QWidget>

class QTableWidget;
class QLabel;
namespace fhmi {
class ExpressionTrial : public QWidget
{
  public:
    explicit ExpressionTrial(QWidget *parent);
    void setExpression(const QString &expression, const QJsonObject &logic);

  private:
    void evaluate();
    void updateInputHeight();
    QString m_expression;
    QStringList m_dependencies;
    QTableWidget *m_inputs;
    QLabel *m_result;
};
} // namespace fhmi
