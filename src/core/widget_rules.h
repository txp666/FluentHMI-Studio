#pragma once

#include <QtCore/QJsonValue>
#include <QtCore/QList>
#include <QtCore/QStringList>

namespace fhmi {

struct ColorRange
{
    double minimum;
    QString color;
};

QList<ColorRange> parseColorRanges(const QJsonValue &rows, QString *error = nullptr);
QString rangeColor(const QList<ColorRange> &ranges, double value);
QStringList tabNames(const QString &text);

} // namespace fhmi
