#include "core/widget_rules.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <cmath>
#include <limits>

namespace fhmi {
namespace {
QString tr(const char *source) { return QCoreApplication::translate("fhmi", source); }
}

QList<ColorRange> parseColorRanges(const QJsonValue &rows, QString *error)
{
    QList<ColorRange> result;
    if (!rows.isUndefined() && !rows.isArray()) {
        if (error)
            *error = tr("颜色区间必须是列表");
        return {};
    }
    static const QRegularExpression hex(QStringLiteral("^#[0-9a-fA-F]{6}$"));
    for (const auto &row : rows.toArray()) {
        const auto object = row.toObject();
        const auto min = object.value(QStringLiteral("min"));
        bool ok = false;
        double lower = min.toVariant().toDouble(&ok);
        const bool unbounded = min.isUndefined() || (min.isString() && min.toString().trimmed().isEmpty());
        if (unbounded)
            lower = -std::numeric_limits<double>::infinity();
        const auto color = object.value(QStringLiteral("color")).toString();
        if ((!unbounded && ((!min.isDouble() && !min.isString()) || !ok || !std::isfinite(lower))) ||
            (!result.isEmpty() && lower <= result.last().minimum) || !hex.match(color).hasMatch()) {
            if (error)
                *error = tr("颜色区间第 %1 行无效：下限须递增，仅首行可留空，颜色格式为 #RRGGBB").arg(result.size() + 1);
            return {};
        }
        result.append({lower, color});
    }
    return result;
}

QString rangeColor(const QList<ColorRange> &ranges, double value)
{
    for (auto it = ranges.crbegin(); it != ranges.crend(); ++it)
        if (value >= it->minimum)
            return it->color;
    return {};
}

QStringList tabNames(const QString &text)
{
    QStringList names;
    for (const auto &line : text.split(u'\n'))
        if (!line.trimmed().isEmpty())
            names.append(line.trimmed());
    return names.isEmpty() ? QStringList{QStringLiteral("标签1")} : names; // i18n: value
}

} // namespace fhmi
