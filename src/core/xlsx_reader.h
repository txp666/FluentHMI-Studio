#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QStringList>

#include <optional>

namespace fhmi {

struct XlsxSheet
{
    QString name;
    QList<QStringList> rows;
};

namespace XlsxReader {
// Cell coordinates and sheet order are preserved. Formulas use their cached values.
std::optional<QList<XlsxSheet>> parse(const QByteArray &bytes, QString *error = nullptr);
std::optional<QList<XlsxSheet>> load(const QString &path, QString *error = nullptr);
} // namespace XlsxReader
} // namespace fhmi
