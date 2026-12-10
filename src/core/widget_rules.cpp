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

LineInputRules::LineInputRules(const QJsonObject &properties)
{
    const auto type = properties.value(QStringLiteral("inputType"));
    if (type.isUndefined() || type == QStringLiteral("text"))
        return;
    if (type == QStringLiteral("integer")) {
        m_type = Type::Integer;
    } else if (type == QStringLiteral("decimal")) {
        m_type = Type::Decimal;
    } else {
        m_type = Type::Unknown;
        m_problemField = QStringLiteral("inputType");
        m_problem = tr("输入类型无效");
        return;
    }

    const auto rangeAction = properties.value(QStringLiteral("outOfRange"));
    m_clamp = rangeAction == QStringLiteral("clamp");
    if (!rangeAction.isUndefined() && !m_clamp && rangeAction != QStringLiteral("reject")) {
        m_problemField = QStringLiteral("outOfRange");
        m_problem = tr("超范围处理方式无效");
        return;
    }

    const auto bound = [this, &properties](const QString &field, const QString &error) -> std::optional<Number> {
        const auto value = properties.value(field);
        if (value.isUndefined() || (value.isString() && value.toString().trimmed().isEmpty()))
            return {};
        if (value.isString() || value.isDouble()) {
            if (auto parsed = parse(value.toVariant().toString().trimmed()))
                return parsed;
        }
        if (m_problem.isEmpty()) {
            m_problemField = field;
            m_problem = error;
        }
        return {};
    };
    m_minimum = bound(QStringLiteral("inputMin"), tr("输入下限与数值类型不匹配"));
    m_maximum = bound(QStringLiteral("inputMax"), tr("输入上限与数值类型不匹配"));
    if (m_minimum && m_maximum && less(*m_maximum, *m_minimum)) {
        m_problemField = QStringLiteral("inputMax");
        m_problem = tr("输入上限必须大于或等于下限");
    }
}

std::optional<LineInputRules::Number> LineInputRules::parse(const QString &text) const
{
    if (m_type == Type::Integer) {
        static const QRegularExpression integer(QStringLiteral("\\A[+-]?[0-9]+\\z"));
        if (!integer.match(text).hasMatch())
            return {};
        // Compare integer magnitudes directly to keep every digit of unsigned register values.
        qsizetype start = text.startsWith(u'-') || text.startsWith(u'+') ? 1 : 0;
        while (start < text.size() - 1 && text.at(start) == u'0')
            ++start;
        const QString digits = text.mid(start);
        return Number{text, digits, 0.0, text.startsWith(u'-') && digits != QStringLiteral("0")};
    }
    bool ok = false;
    const double number = text.toDouble(&ok);
    if (!ok || !std::isfinite(number))
        return {};
    return Number{text, {}, number};
}

bool LineInputRules::less(const Number &left, const Number &right) const
{
    if (m_type == Type::Decimal)
        return left.decimal < right.decimal;
    if (left.negative != right.negative)
        return left.negative;
    const auto leftLength = left.digits.size();
    const auto rightLength = right.digits.size();
    if (leftLength != rightLength)
        return left.negative ? leftLength > rightLength : leftLength < rightLength;
    return left.negative ? left.digits > right.digits : left.digits < right.digits;
}

LineInputValue LineInputRules::check(const QString &text) const
{
    if (isText())
        return {text, {}};
    if (!m_problem.isEmpty())
        return {std::nullopt, m_problem};
    const auto number = parse(text.trimmed());
    if (!number) {
        return {std::nullopt, m_type == Type::Integer ? tr("请输入整数") : tr("请输入有限数值")};
    }
    if (m_minimum && less(*number, *m_minimum)) {
        if (m_clamp)
            return {m_minimum->text, tr("低于输入下限，已调整为 %1").arg(m_minimum->text)};
        return {std::nullopt, tr("输入值不能小于 %1").arg(m_minimum->text)};
    }
    if (m_maximum && less(*m_maximum, *number)) {
        if (m_clamp)
            return {m_maximum->text, tr("超出输入上限，已调整为 %1").arg(m_maximum->text)};
        return {std::nullopt, tr("输入值不能大于 %1").arg(m_maximum->text)};
    }
    return {number->text, {}};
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
