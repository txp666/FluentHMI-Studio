#include "designer/reference_impact_dialog.h"

#include "runtime/app_dialog.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <QtCore/QCoreApplication>
#include <QtCore/QJsonObject>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>

namespace fhmi {
namespace {
QString tr(const char *s) { return QCoreApplication::translate("fhmi", s); }
}

QString widgetLabel(const QJsonObject &widget)
{
    const auto id = widget.value(QStringLiteral("id")).toString();
    const auto props = widget.value(QStringLiteral("properties")).toObject();
    const auto title = props.value(QStringLiteral("title")).toString(
        props.value(QStringLiteral("text")).toString()).trimmed();
    return title.isEmpty() || title == id ? id : QStringLiteral("%1 · %2").arg(title, id);
}

static void addReferences(AppDialog &dialog, const QString &message, const QList<ReferenceRow> &rows, const QString &objectName)
{
    const int visibleRows = int(std::min<qsizetype>(rows.size(), 10));
    dialog.setPreferredSize(QSize(760, std::max(340, 250 + 34 * visibleRows)));
    auto *summary = new FluentQt::BodyLabel(message, &dialog);
    summary->setTextFormat(Qt::PlainText);
    summary->setWordWrap(true);
    dialog.viewLayout()->addWidget(summary);

    auto *table = new FluentQt::TableWidget(&dialog);
    table->setObjectName(objectName + QStringLiteral("References"));
    table->setColumnCount(3);
    table->setHorizontalHeaderLabels({tr("类别"), tr("字段或引用"), tr("变更或用途")});
    configureTablePanel(table, 34);
    table->horizontalHeader()->setMinimumSectionSize(64);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table->horizontalHeader()->setStretchLastSection(true);
    table->horizontalHeader()->resizeSection(0, 120);
    table->horizontalHeader()->resizeSection(1, 240);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setRowCount(int(rows.size()));
    for (int row = 0; row < table->rowCount(); ++row) {
        const auto &reference = rows.at(row);
        table->setItem(row, 0, new QTableWidgetItem(reference.category));
        table->setItem(row, 1, new QTableWidgetItem(reference.name));
        table->setItem(row, 2, new QTableWidgetItem(reference.detail));
    }
    dialog.viewLayout()->addWidget(table, 1);
}

std::optional<QString> confirmPointDeletion(QWidget *parent, const QList<ReferenceRow> &rows, const QStringList &targets)
{
    AppDialog dialog(tr("删除所选数据点"), parent);
    dialog.setObjectName("pointDeletionImpact");
    addReferences(dialog, tr("以下引用将受影响。请选择替代数据点，或保留引用以便稍后修复。"), rows, dialog.objectName());
    auto *target = new FluentQt::ComboBox(&dialog);
    target->setObjectName("replacementPoint");
    target->addItems(targets);
    target->setCurrentIndex(targets.isEmpty() ? -1 : 0);
    dialog.viewLayout()->addWidget(target);
    dialog.yesButton()->setText(tr("替换为其他数据点并删除"));
    dialog.yesButton()->setEnabled(!targets.isEmpty());
    auto *keep = new FluentQt::PushButton(tr("仍要删除（保留待修复引用）"), dialog.buttonGroup());
    keep->setObjectName("deleteKeepReferences");
    initExtraDialogButton(keep);
    dialog.buttonLayout()->insertWidget(1, keep, 1, Qt::AlignVCenter);
    bool keepReferences = false;
    QObject::connect(keep, &QPushButton::clicked, &dialog, [&] { keepReferences = true; dialog.accept(); });
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return keepReferences ? QString{} : target->currentText();
}

bool confirmReferences(QWidget *parent, const QString &title, const QString &message,
                       const QList<ReferenceRow> &rows, const QString &continueText, const QString &cancelText,
                       const QString &objectName)
{
    AppDialog dialog(title, parent);
    dialog.setObjectName(objectName);
    dialog.yesButton()->setText(continueText);
    dialog.cancelButton()->setText(cancelText);
    addReferences(dialog, message, rows, objectName);
    return dialog.exec() == QDialog::Accepted;
}

} // namespace fhmi
