#include "designer/project_logic_dialog.h"
#include "core/binding.h"
#include "core/expression.h"
#include "core/project_logic.h"
#include "designer/device_point_form.h"
#include "designer/project_edits.h"
#include "runtime/app_dialog.h"
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <QtCore/QCoreApplication>
#include <QtCore/QJsonDocument>
#include <QtGui/QColor>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QVBoxLayout>
#include <cmath>

namespace fhmi {
namespace {
QString tr(const char *s) { return QCoreApplication::translate("fhmi", s); }
}
QJsonValue scalarValue(const QString &text)
{
    if (text.trimmed() == QLatin1String("True"))
        return true;
    if (text.trimmed() == QLatin1String("False"))
        return false;
    const auto json = QJsonDocument::fromJson('[' + text.toUtf8() + ']');
    if (json.isArray() && json.array().size() == 1) {
        const auto value = json.array().first();
        if (value.isDouble() || value.isBool() || value.isString())
            return value;
    }
    return QJsonValue(text);
}

ThresholdAlarmConditions editThresholdAlarmConditions(const QStringList &names, QWidget *parent)
{
    AppDialog dialog(tr("按阈值生成条件"), parent);
    dialog.setPreferredSize(QSize(500, 395));
    auto *form = new QFormLayout;
    dialog.viewLayout()->addLayout(form);
    auto *point = new FluentQt::ComboBox(&dialog);
    point->addItems(names);
    point->setCurrentIndex(0);
    auto *comparison = new FluentQt::ComboBox(&dialog);
    comparison->addItems({QStringLiteral(">"), QStringLiteral(">="), QStringLiteral("<"), QStringLiteral("<="),
                          QStringLiteral("=="), QStringLiteral("!=")});
    comparison->setCurrentIndex(0);
    auto *threshold = new FluentQt::LineEdit(&dialog);
    threshold->setText(QStringLiteral("0"));
    auto *hysteresis = new FluentQt::LineEdit(&dialog);
    hysteresis->setObjectName("thresholdHysteresis");
    hysteresis->setPlaceholderText(tr("留空无回差，例如 2"));
    form->addRow(tr("工程数据点"), point);
    form->addRow(tr("比较运算"), comparison);
    form->addRow(tr("阈值"), threshold);
    form->addRow(tr("回差"), hysteresis);
    auto *problem = new FluentQt::CaptionLabel(&dialog);
    problem->setTextColor(QColor(0xC4, 0x2B, 0x1C), QColor(0xFF, 0x99, 0xA4));
    problem->setWordWrap(true);
    form->addRow(problem);
    const auto supportsHysteresis = [](const QString &op) {
        return op == u">" || op == u">=" || op == u"<" || op == u"<=";
    };
    const auto updateHysteresisEnabled = [&] {
        const bool enabled = supportsHysteresis(comparison->currentText());
        hysteresis->setEnabled(enabled);
        if (!enabled)
            hysteresis->clear();
    };
    QObject::connect(comparison, &FluentQt::ComboBox::currentIndexChanged, &dialog, updateHysteresisEnabled);
    updateHysteresisEnabled();
    dialog.setValidator([&] {
        const auto value = scalarValue(threshold->text());
        if (point->currentText().isEmpty() || (!value.isDouble() && !value.isBool())) {
            problem->setText(tr("请选择数据点并填写数值或布尔阈值"));
            return false;
        }
        const auto op = comparison->currentText();
        const auto hystText = hysteresis->text().trimmed();
        if (supportsHysteresis(op) && !hystText.isEmpty()) {
            if (!value.isDouble() || !std::isfinite(value.toDouble())) {
                problem->setText(tr("使用回差时阈值必须为有限数值"));
                return false;
            }
            const auto hystValue = scalarValue(hystText);
            if (!hystValue.isDouble() || !std::isfinite(hystValue.toDouble()) || hystValue.toDouble() <= 0) {
                problem->setText(tr("回差必须为大于 0 的有限数值"));
                return false;
            }
            const double x = value.toDouble();
            const double h = hystValue.toDouble();
            const double clearVal = (op == u">" || op == u">=") ? (x - h) : (x + h);
            if (!std::isfinite(clearVal)) {
                problem->setText(tr("回差必须为大于 0 的有限数值"));
                return false;
            }
        }
        problem->clear();
        return true;
    });
    if (dialog.exec() != QDialog::Accepted)
        return {};
    const auto reference = Expression::renameReference(QStringLiteral("T[\"_\"]"), QStringLiteral("_"), point->currentText());
    const auto op = comparison->currentText();
    const auto value = scalarValue(threshold->text());
    ThresholdAlarmConditions result;
    result.accepted = true;
    result.condition = QStringLiteral("%1 %2 %3").arg(reference, op, displayString(value.toVariant()));
    const auto hystText = hysteresis->text().trimmed();
    if (supportsHysteresis(op) && !hystText.isEmpty()) {
        const double x = value.toDouble();
        const double h = scalarValue(hystText).toDouble();
        const bool upper = op == u">" || op == u">=";
        const double rawClear = upper ? (x - h) : (x + h);
        const double clearVal = QString::number(rawClear, 'g', 12).toDouble();
        QString clearOp;
        if (op == u">")
            clearOp = QStringLiteral("<=");
        else if (op == u">=")
            clearOp = QStringLiteral("<");
        else if (op == u"<")
            clearOp = QStringLiteral(">=");
        else
            clearOp = QStringLiteral(">");
        result.clearCondition = QStringLiteral("%1 %2 %3").arg(reference, clearOp, displayString(QVariant(clearVal)));
    }
    return result;
}

QString editThresholdCondition(const QStringList &names, QWidget *parent)
{
    const auto result = editThresholdAlarmConditions(names, parent);
    return result.accepted ? result.condition : QString();
}


bool editDevicePoint(Project *project, QJsonObject *point, QWidget *parent, bool editName)
{
    Project draft = *project;
    const auto originalName = point->value("name").toString();
    auto points = draft.logic.value("points").toArray();
    const bool exists = logicRow(points, "name", originalName) >= 0;
    const bool temporary = editName || !exists;
    auto workingPoint = *point;
    QString workingName = originalName;
    if (temporary) {
        if (exists || workingName.isEmpty())
            workingName = nextPointName(originalName.isEmpty() ? QStringLiteral("Point") : originalName, dataPointNames(draft.logic));
        workingPoint.insert("name", workingName);
        points.append(workingPoint);
        draft.logic.insert("points", points);
    }
    AppDialog dialog(tr("数据点来源"), parent);
    dialog.setObjectName("projectDataSourceDialog");
    dialog.setPreferredSize(QSize(565, 670));
    auto *name = new FluentQt::LineEdit(&dialog);
    name->setText(originalName);
    if (editName) {
        auto *form = new QFormLayout;
        form->addRow(tr("名称"), name);
        dialog.viewLayout()->addLayout(form);
    } else {
        name->hide();
    }
    auto *source = new DevicePointForm(&dialog);
    source->setPoint(draft, workingPoint);
    dialog.viewLayout()->addWidget(source, 1);
    QObject::connect(source, &DevicePointForm::edited, &dialog, [&](const Project &, const Project &after) { draft = after; });
    auto *problem = new FluentQt::CaptionLabel(&dialog);
    problem->setWordWrap(true);
    dialog.viewLayout()->addWidget(problem);
    dialog.setValidator([&] {
        const auto id = name->text().trimmed();
        const auto error = editName && (id.isEmpty() || dataPointNames(project->logic).contains(id))
            ? tr("数据点名称不能为空或重复") : dataPointSourceProblem(source->binding(), draft.widgets, draft.parserType());
        problem->setText(error);
        return error.isEmpty();
    });
    if (dialog.exec() != QDialog::Accepted)
        return false;
    points = draft.logic.value("points").toArray();
    const int row = logicRow(points, "name", workingName);
    *point = points.at(row).toObject();
    point->insert("name", name->text().trimmed());
    point->insert("binding", source->binding());
    if (temporary)
        points.removeAt(row);
    draft.logic.insert("points", project->logic.contains("points") ? QJsonValue(points) : QJsonValue(QJsonValue::Undefined));
    *project = draft;
    return true;
}
} // namespace fhmi
