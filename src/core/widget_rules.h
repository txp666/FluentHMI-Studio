#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QList>
#include <QtCore/QStringList>

#include <optional>

namespace fhmi {

struct LineInputValue
{
    std::optional<QString> text;
    QString feedback; // a rejection reason or the applied range correction
};

class LineInputRules
{
  public:
    explicit LineInputRules(const QJsonObject &properties);
    bool isText() const { return m_type == Type::Text; }
    bool isInteger() const { return m_type == Type::Integer; }
    const QString &problem() const { return m_problem; }
    const QString &problemField() const { return m_problemField; }
    LineInputValue check(const QString &text) const;

  private:
    enum class Type { Text, Integer, Decimal, Unknown };
    struct Number
    {
        QString text;
        QString digits;
        double decimal = 0.0;
        bool negative = false;
    };

    std::optional<Number> parse(const QString &text) const;
    bool less(const Number &left, const Number &right) const;

    Type m_type = Type::Text;
    bool m_clamp = false;
    std::optional<Number> m_minimum;
    std::optional<Number> m_maximum;
    QString m_problem;
    QString m_problemField;
};

struct ColorRange
{
    double minimum;
    QString color;
};

QList<ColorRange> parseColorRanges(const QJsonValue &rows, QString *error = nullptr);
QString rangeColor(const QList<ColorRange> &ranges, double value);
QStringList tabNames(const QString &text);

} // namespace fhmi
