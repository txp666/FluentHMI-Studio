#include "designer/device_point_form.h"
#include "core/binding.h"
#include "core/project_logic.h"
#include "designer/canvas_item.h"
#include "designer/project_edits.h"
#include "designer/property_editor.h"
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <QtCore/QSignalBlocker>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {
namespace {
QJsonArray parameterPointsSignature(const QJsonObject &logic)
{
    QJsonArray signature;
    for (const auto &entry : logic.value(QStringLiteral("points")).toArray()) {
        const auto point = entry.toObject();
        if (!isProjectParameter(point))
            continue;
        signature.append(QJsonArray{point.value(QStringLiteral("name")), point.value(QStringLiteral("initialValue")),
                                    dataPointGroup(point), point.value(QStringLiteral("unit")).toString().trimmed()});
    }
    return signature;
}
} // namespace

DevicePointForm::DevicePointForm(QWidget *parent)
    : QWidget(parent), m_source(new CanvasItem(QStringLiteral("NumericDisplay"), {}, QStringLiteral("data-point"))),
      m_editor(new PropertyEditor(this)), m_period(new FluentQt::SpinBox(this))
{
    m_source->QObject::setParent(this);
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    auto *form = new QFormLayout;
    m_period->setObjectName("pointStaleAfterMs");
    m_period->setRange(0, 86400000);
    m_period->setSpecialValueText(tr("不限"));
    m_period->setKeyboardTracking(false);
    form->addRow(tr("数据有效时间(ms)"), m_period);
    box->addLayout(form);
    box->addWidget(m_editor, 1);
    m_editor->setProject(&m_context);
    m_editor->showBinding(m_source);
    connect(m_period, &QSpinBox::valueChanged, this, [this] { publish("staleAfterMs"); });
    connect(m_editor, &PropertyEditor::modified, this, &DevicePointForm::publish);
    connect(m_editor, &PropertyEditor::projectSettingsChanged, this, &DevicePointForm::publish);
}

void DevicePointForm::routeFrameRequests()
{
    connect(m_editor, &PropertyEditor::workspaceRequested, this, &DevicePointForm::workspaceRequested,
            Qt::UniqueConnection);
}

void DevicePointForm::setPoint(const Project &project, const QJsonObject &point)
{
    const auto name = point.value("name").toString();
    auto binding = point.value("binding").toObject();
    if (binding.isEmpty())
        binding.insert("parseMode", ParseMode::KeyValue);
    const bool rebuild = m_name != name || m_source->binding() != binding || m_context.widgets != project.widgets ||
                         m_context.serial != project.serial || m_context.frameTemplates != project.frameTemplates ||
                         m_context.filePath != project.filePath ||
                         parameterPointsSignature(m_context.logic) != parameterPointsSignature(project.logic);
    m_name = name;
    m_previous = m_context = project;
    const QSignalBlocker block(m_period);
    m_period->setValue(point.value("staleAfterMs").toInt());
    if (rebuild) {
        const int scroll = m_editor->verticalScrollBar()->value();
        m_source->setBinding(binding);
        m_source->setAssetBaseDir(project.assetBaseDir());
        m_editor->refreshForm();
        m_editor->verticalScrollBar()->setValue(scroll);
    }
}

QJsonObject DevicePointForm::binding() const { return m_source->binding(); }

void DevicePointForm::focusBinding(const QString &slot)
{
    if (slot == u"staleAfterMs") {
        m_period->setFocus();
        m_period->selectAll();
        return;
    }
    const auto field = slot == u"binding" ? QStringLiteral("sourceCardId") : slot.section(u'.', -1);
    m_editor->focusBindingField(field);
}

void DevicePointForm::publish(const QString &field)
{
    const Project before = m_previous;
    const auto original = findDataPoint(before.logic, m_name).value("binding").toObject();
    const auto migrated = findDataPoint(m_context.logic, m_name).value("binding").toObject();
    auto binding = m_source->binding();
    // A frame migration may have updated the point and its peers while the binding editor was open.
    for (const auto &key : original.keys() + migrated.keys())
        if (original.value(key) != migrated.value(key) && original.value(key) == binding.value(key))
            binding.insert(key, migrated.value(key));
    m_source->setBinding(binding);
    editLogicEntry(m_context, "points", "name", m_name, [&](QJsonObject &point) {
        point.insert("binding", binding);
        point.insert("staleAfterMs",
                     m_period->value() ? QJsonValue(m_period->value()) : QJsonValue(QJsonValue::Undefined));
    });
    const Project after = m_previous = m_context;
    emit edited(before, after, field);
}
} // namespace fhmi
