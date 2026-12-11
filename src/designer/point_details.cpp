#include "designer/point_details.h"
#include "core/binding.h"
#include "core/expression.h"
#include "core/project_logic.h"
#include "designer/device_point_form.h"
#include "designer/expression_trial.h"
#include "designer/point_table_model.h"
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <QtCore/QScopedValueRollback>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QVBoxLayout>
#include <cmath>

namespace fhmi {
namespace {
FluentQt::EditableComboBox *groupField(QWidget *parent)
{
    auto *box = new FluentQt::EditableComboBox(parent);
    box->setPlaceholderText(QObject::tr("未分类"));
    return box;
}
QJsonValue optionalText(const QString &text)
{
    return text.trimmed().isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(text.trimmed());
}
QJsonValue initialValue(int type, const QString &text)
{
    if (type == 0) {
        bool ok;
        const double number = text.toDouble(&ok);
        return ok && std::isfinite(number) ? QJsonValue(number) : QJsonValue();
    }
    if (type == 1) {
        const auto value = bindingBoolean(text);
        return value ? QJsonValue(*value) : QJsonValue();
    }
    return text;
}
void setText(QLineEdit *edit, const QString &text)
{
    if (edit->text() != text)
        edit->setText(text);
}
} // namespace
PointDetails::PointDetails(ProjectEdits edits, QWidget *parent) : QWidget(parent), m_edits(std::move(edits))
{
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(4, 0, 0, 0);
    m_heading = new FluentQt::StrongBodyLabel(this);
    box->addWidget(m_heading);
    m_panels = new QStackedWidget(this);
    m_panels->addWidget(new QWidget(this));
    m_panels->addWidget(singlePanel());
    m_panels->addWidget(batchPanel());
    box->addWidget(m_panels, 1);
}

QWidget *PointDetails::singlePanel()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    m_detailsForm = new QFormLayout;
    m_name = new FluentQt::LineEdit(page);
    m_name->setObjectName("pointName");
    m_group = groupField(page);
    m_group->setObjectName("pointGroup");
    m_unit = new FluentQt::LineEdit(page);
    m_unit->setObjectName("pointUnit");
    m_mode = new FluentQt::ComboBox(page);
    m_mode->setObjectName("pointMode");
    for (auto mode : {DevicePoint, FormulaPoint, ParameterPoint})
        m_mode->addItem(modeTitle(mode));
    m_decimals = new FluentQt::ComboBox(page);
    m_decimals->setObjectName("pointDecimals");
    m_decimals->addItem(tr("自动"), {}, -1);
    for (int places = 0; places <= 6; ++places)
        m_decimals->addItem(QString::number(places), {}, places);
    m_decimals->setToolTip(tr("设置数值的显示小数位。公式、报警和记录仍使用完整数值。"));
    m_detailsForm->addRow(tr("名称"), m_name);
    m_detailsForm->addRow(tr("分类"), m_group);
    m_detailsForm->addRow(tr("单位"), m_unit);
    m_detailsForm->addRow(tr("取值方式"), m_mode);
    m_detailsForm->addRow(tr("小数位数"), m_decimals);
    layout->addLayout(m_detailsForm);
    m_problem = new FluentQt::CaptionLabel(page);
    m_problem->setWordWrap(true);
    layout->addWidget(m_problem);
    auto *scroll = new FluentQt::ScrollArea(page);
    scroll->enableTransparentBackground();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *panel = new QWidget(scroll);
    scroll->setWidget(panel);
    layout->addWidget(scroll, 1);
    auto *box = new QVBoxLayout(panel);
    box->setContentsMargins(0, 0, 5, 0);
    m_types = new QStackedWidget(panel);
    m_device = new DevicePointForm(m_types);
    m_device->routeFrameRequests();
    connect(m_device, &DevicePointForm::workspaceRequested, this, &PointDetails::workspaceRequested);
    m_device->setMinimumHeight(290);
    m_types->addWidget(m_device);
    auto *formula = new QWidget(m_types);
    auto *formulaBox = new QVBoxLayout(formula);
    formulaBox->setContentsMargins(0, 0, 0, 0);
    formulaBox->addWidget(new FluentQt::BodyLabel(tr("计算表达式"), formula));
    m_formula = new FluentQt::LineEdit(formula);
    m_formula->setObjectName("pointExpression");
    formulaBox->addWidget(m_formula);
    m_trial = new ExpressionTrial(formula);
    m_trial->setObjectName("pointExpressionTrial");
    formulaBox->addWidget(m_trial);
    formulaBox->addStretch();
    m_types->addWidget(formula);
    auto *parameter = new QWidget(m_types);
    auto *initial = new QFormLayout(parameter);
    m_type = new FluentQt::ComboBox(parameter);
    m_type->setObjectName("parameterType");
    m_type->addItems({tr("数值"), tr("布尔"), tr("文本")});
    m_initial = new FluentQt::LineEdit(parameter);
    m_initial->setObjectName("parameterInitial");
    initial->addRow(tr("数据类型"), m_type);
    initial->addRow(tr("初始值"), m_initial);
    m_types->addWidget(parameter);
    box->addWidget(m_types, 1);
    box->addWidget(new FluentQt::StrongBodyLabel(tr("上下游引用"), panel));
    m_links = new FluentQt::ListWidget(panel);
    m_links->setObjectName("pointReferences");
    m_links->setWordWrap(true);
    m_links->setMinimumHeight(80);
    box->addWidget(m_links);
    const auto follow = [this](QListWidgetItem *item) {
        emit navigate(static_cast<ProjectOwnerKind>(item->data(Qt::UserRole).toInt()),
                      item->data(Qt::UserRole + 1).toString(), {});
    };
    connect(m_links, &QListWidget::itemClicked, this, follow);
    connect(m_links, &QListWidget::itemActivated, this, follow);
    connect(m_name, &QLineEdit::editingFinished, this, &PointDetails::rename);
    const auto group = [this] { write("group", optionalText(m_group->currentText()), false); };
    connect(m_group, &QLineEdit::editingFinished, this, group);
    connect(m_group, &FluentQt::EditableComboBox::activated, this, group);
    connect(m_unit, &QLineEdit::textChanged, this, [this](const QString &v) {
        write("unit", v.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(v));
    });
    connect(m_decimals, &FluentQt::ComboBox::currentIndexChanged, this, [this](int index) {
        if (index >= 0) {
            const int decimals = m_decimals->currentData().toInt();
            write("decimals", decimals < 0 ? QJsonValue(QJsonValue::Undefined) : QJsonValue(decimals), false);
        }
    });
    connect(m_formula, &QLineEdit::textChanged, this, [this](const QString &v) { write("expression", v); });
    connect(m_mode, &FluentQt::ComboBox::currentIndexChanged, this, [this](int mode) {
        if (m_loading || m_names.size() != 1)
            return;
        m_edits.change([&](Project &p) {
            editLogicEntry(p, "points", "name", m_names.first(), [&](QJsonObject &point) {
                point.remove("initialValue");
                point.remove("expression");
                point.remove("staleAfterMs");
                point.remove("binding");
                if (mode == DevicePoint)
                    point.insert("binding", QJsonObject{});
                else if (mode == FormulaPoint)
                    point.insert("expression", QStringLiteral("0"));
                else
                    point.insert("initialValue", 0);
            });
        });
    });
    connect(m_type, &FluentQt::ComboBox::currentIndexChanged, this, [this](int type) {
        write("initialValue",
              type == 0   ? QJsonValue(0)
              : type == 1 ? QJsonValue(false)
                          : QJsonValue(m_initial->text()),
              false);
    });
    connect(m_initial, &QLineEdit::textChanged, this, [this](const QString &text) {
        if (m_loading)
            return;
        const auto value = initialValue(m_type->currentIndex(), text);
        m_problem->setText(value.isNull() ? tr("初始值与所选类型不匹配") : QString());
        if (!value.isNull())
            write("initialValue", value);
    });
    connect(m_device, &DevicePointForm::edited, this,
            [this](const Project &before, const Project &after, const QString &key) {
                if (!m_loading && m_names.size() == 1)
                    m_edits.change([&](Project &p) { applyFormatChanges(p, before, after); },
                                   key.isEmpty() ? QString()
                                                 : QStringLiteral("device/%1/%2").arg(m_names.first(), key));
            });
    return page;
}

QWidget *PointDetails::batchPanel()
{
    auto *panel = new QWidget(this);
    auto *box = new QVBoxLayout(panel);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(12);
    auto *form = new QFormLayout;
    form->setRowWrapPolicy(QFormLayout::WrapAllRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_applyGroup = new FluentQt::CheckBox(tr("分类"), panel);
    m_applyUnit = new FluentQt::CheckBox(tr("单位"), panel);
    m_applyStale = new FluentQt::CheckBox(tr("数据有效时间(ms)"), panel);
    m_batchGroup = groupField(panel);
    m_batchGroup->setObjectName("batchGroup");
    m_batchUnit = new FluentQt::LineEdit(panel);
    m_batchUnit->setObjectName("batchUnit");
    m_batchStale = new FluentQt::SpinBox(panel);
    m_batchStale->setObjectName("batchStaleAfterMs");
    m_batchStale->setRange(-1, 86400000);
    m_batchStale->setSpecialValueText(tr("混合值"));
    form->addRow(m_applyGroup, m_batchGroup);
    form->addRow(m_applyUnit, m_batchUnit);
    form->addRow(m_applyStale, m_batchStale);
    box->addLayout(form);
    auto *apply = new FluentQt::PushButton(tr("应用到所选数据点"), panel);
    apply->setObjectName("applyPointBatch");
    box->addWidget(apply);
    m_batchRoute = new FluentQt::PushButton(tr("修改来源连接 / 子通道…"), panel);
    m_batchRoute->setObjectName("batchPointRoutes");
    box->addWidget(m_batchRoute);
    connect(m_batchRoute, &QPushButton::clicked, this, &PointDetails::migrateRequested);
    box->addStretch();
    connect(apply, &QPushButton::clicked, this, &PointDetails::applyBatch);
    connect(m_batchGroup, &FluentQt::EditableComboBox::currentTextChanged, this, [this] {
        if (!m_loading)
            m_applyGroup->setChecked(true);
    });
    connect(m_batchUnit, &QLineEdit::textChanged, this, [this] {
        if (!m_loading)
            m_applyUnit->setChecked(true);
    });
    connect(m_batchStale, &QSpinBox::valueChanged, this, [this] {
        if (!m_loading)
            m_applyStale->setChecked(true);
    });
    return panel;
}

void PointDetails::applyBatch()
{
    m_edits.change([&](Project &p) {
        auto points = p.logic.value("points").toArray();
        for (auto entry : points) {
            auto point = entry.toObject();
            if (!m_names.contains(point.value("name").toString()))
                continue;
            if (m_applyGroup->isChecked()) {
                const auto group = optionalText(m_batchGroup->currentText());
                addDataPointGroup(p, group.toString());
                point.insert("group", group);
            }
            if (m_applyUnit->isChecked())
                point.insert("unit", optionalText(m_batchUnit->text()));
            if (m_applyStale->isChecked() && pointMode(point) == DevicePoint && m_batchStale->value() >= 0)
                point.insert("staleAfterMs", m_batchStale->value() ? QJsonValue(m_batchStale->value())
                                                                   : QJsonValue(QJsonValue::Undefined));
            entry = point;
        }
        p.logic.insert("points", points);
    });
    for (auto *box : {m_applyGroup, m_applyUnit, m_applyStale})
        box->setChecked(false);
}

void PointDetails::rename()
{
    if (m_loading || m_names.size() != 1)
        return;
    const auto previous = m_names.first();
    const auto name = m_name->text().trimmed();
    if (name == previous)
        return;
    if (name.isEmpty() || dataPointNames(m_edits.read().logic).contains(name)) {
        m_name->setText(previous);
        m_problem->setText(tr("数据点名称不能为空或重复"));
        return;
    }
    m_edits.change([&](Project &p) { renameDataPoint(&p, previous, name); });
    emit renamed(name);
}

void PointDetails::write(const QString &field, const QJsonValue &value, bool merge)
{
    if (m_loading || m_names.size() != 1)
        return;
    const auto name = m_names.first();
    m_edits.change(
        [&](Project &p) {
            if (field == u"group")
                addDataPointGroup(p, value.toString());
            editLogicEntry(p, "points", "name", name, [&](QJsonObject &point) { point.insert(field, value); });
        },
        merge ? QStringLiteral("point/%1/%2").arg(name, field) : QString());
}

void PointDetails::display(const Project &project, const QStringList &names, const QList<ProjectReference> &references)
{
    QScopedValueRollback guard(m_loading, true);
    const bool changed = m_names != names;
    m_names = names;
    const auto groups = dataPointGroups(project.logic);
    if (m_groups != groups) {
        m_groups = groups;
        for (auto *box : {m_group, m_batchGroup}) {
            const auto text = box->currentText();
            box->clear();
            box->addItem(QString());
            box->addItems(groups);
            box->setCurrentText(text);
        }
    }
    m_panels->setCurrentIndex(std::min(2, int(names.size())));
    m_heading->setText(names.size() > 1  ? tr("批量编辑（已选 %1 项）").arg(names.size())
                       : names.isEmpty() ? tr("选择数据点以查看详情")
                                         : tr("数据点详情"));
    if (names.isEmpty())
        return;
    if (names.size() > 1) {
        if (changed)
            for (auto *box : {m_applyGroup, m_applyUnit, m_applyStale})
                box->setChecked(false);
        QSet<QString> units, categories;
        QSet<int> periods;
        const QSet<QString> selection(names.begin(), names.end());
        for (const auto &value : project.logic.value("points").toArray()) {
            const auto point = value.toObject();
            if (!selection.contains(point.value("name").toString()))
                continue;
            units.insert(point.value("unit").toString());
            categories.insert(dataPointGroup(point));
            if (pointMode(point) == DevicePoint)
                periods.insert(point.value("staleAfterMs").toInt());
        }
        if (!m_applyGroup->isChecked()) {
            m_batchGroup->setCurrentText(categories.size() == 1 ? *categories.begin() : QString());
            m_batchGroup->setPlaceholderText(categories.size() > 1 ? tr("混合值") : tr("未分类"));
        }
        if (!m_applyUnit->isChecked()) {
            m_batchUnit->setText(units.size() == 1 ? *units.begin() : QString());
            m_batchUnit->setPlaceholderText(units.size() > 1 ? tr("混合值") : QString());
        }
        m_batchRoute->setVisible(!periods.isEmpty());
        m_batchStale->setEnabled(!periods.isEmpty());
        m_applyStale->setEnabled(!periods.isEmpty());
        if (!m_applyStale->isChecked())
            m_batchStale->setValue(periods.size() == 1 ? *periods.begin() : -1);
        return;
    }
    const auto point = findDataPoint(project.logic, names.first());
    if (changed || !m_name->hasFocus())
        setText(m_name, names.first());
    if (changed || !m_group->hasFocus())
        m_group->setCurrentText(dataPointGroup(point));
    if (changed)
        m_problem->clear();
    setText(m_unit, point.value("unit").toString());
    const auto mode = pointMode(point);
    m_mode->setCurrentIndex(mode);
    m_decimals->setCurrentIndex(m_decimals->findData(dataPointDecimals(point)));
    m_detailsForm->setRowVisible(m_decimals, mode != ParameterPoint || point.value("initialValue").isDouble());
    m_types->setCurrentIndex(mode);
    if (mode == DevicePoint)
        m_device->setPoint(project, point);
    else if (mode == FormulaPoint) {
        setText(m_formula, point.value("expression").toString());
        m_trial->setExpression(m_formula->text(), project.logic);
    } else {
        const auto v = point.value("initialValue");
        m_type->setCurrentIndex(v.isDouble() ? 0 : v.isBool() ? 1 : 2);
        if (changed || !m_initial->hasFocus() || initialValue(m_type->currentIndex(), m_initial->text()) != v)
            setText(m_initial, displayString(v.toVariant()));
    }
    showLinks(project, point, references);
}

void PointDetails::showLinks(const Project &project, const QJsonObject &point,
                             const QList<ProjectReference> &references)
{
    int row = 0;
    const auto link = [this, &row](const QString &text, ProjectOwnerKind kind, const QString &key) {
        auto *item = m_links->item(row++);
        if (!item)
            item = new QListWidgetItem(m_links);
        item->setText(text);
        item->setData(Qt::UserRole, int(kind));
        item->setData(Qt::UserRole + 1, key);
        item->setToolTip(item->text());
    };
    if (pointMode(point) == DevicePoint) {
        const auto binding = point.value("binding").toObject();
        DataRoute route;
        dataPointSourceProblem(binding, project.widgets, project.parserType(), ModbusParserChoice::OnConnect, &route);
        const auto card = binding.value("sourceCardId").toString();
        const auto id = card.isEmpty() ? route.connectionId : card;
        const auto configuredEndpoint = binding.value("sourceEndpoint").toString();
        const auto endpoint = configuredEndpoint.isEmpty() ? route.endpoint : configuredEndpoint;
        if (!id.isEmpty())
            link(tr("上游 · %1").arg(endpoint.isEmpty() ? id : id + QStringLiteral(" / ") + endpoint),
                 ProjectOwnerKind::Widget, id);
    }
    for (const auto &dep : Expression::references(point.value("expression").toString()))
        link(tr("上游 · %1").arg(dep), ProjectOwnerKind::DataPoint, dep);
    for (const auto &ref : references)
        if (ref.target == m_names.first())
            link(tr("下游 · %1").arg(ref.summary), ref.ownerKind, ref.ownerKey);
    while (m_links->count() > row)
        delete m_links->takeItem(m_links->count() - 1);
}

void PointDetails::focusField(const QString &slot)
{
    if (slot == u"staleAfterMs") {
        m_device->focusBinding(slot);
        return;
    }
    if (slot.startsWith(u"binding")) {
        m_device->focusBinding(slot);
        return;
    }
    auto *field = slot == u"expression" ? m_formula : slot == u"initialValue" ? m_initial : m_name;
    field->setFocus();
    field->selectAll();
}

} // namespace fhmi
