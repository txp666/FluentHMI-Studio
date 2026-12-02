#pragma once

#include <QtCore/QList>
#include <QtCore/QStringList>
#include <optional>

class QJsonObject;
class QWidget;

namespace fhmi {

struct ReferenceRow
{
    QString category;
    QString name;
    QString detail;
};

// Cancel returns nullopt, keep references returns an empty string.
std::optional<QString> confirmPointDeletion(QWidget *parent, const QList<ReferenceRow> &rows, const QStringList &targets);
QString widgetLabel(const QJsonObject &widget);
bool confirmReferences(QWidget *parent, const QString &title, const QString &message,
                       const QList<ReferenceRow> &rows, const QString &continueText, const QString &cancelText,
                       const QString &objectName = QStringLiteral("frameTemplateImpact"));

} // namespace fhmi
