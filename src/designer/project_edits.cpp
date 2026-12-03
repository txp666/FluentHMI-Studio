#include "designer/project_edits.h"

namespace fhmi {

bool replaceCardProperty(QJsonArray &widgets, const QString &id, const QString &type, const QString &field,
                         const QJsonValue &expected, const QJsonValue &replacement)
{
    for (qsizetype i = 0; i < widgets.size(); ++i) {
        auto widget = widgets.at(i).toObject();
        if (widget.value("id").toString() == id) {
            auto props = widget.value("properties").toObject();
            if (widget.value("type").toString() != type || props.value(field) != expected)
                return false;
            props.insert(field, replacement);
            widget.insert("properties", props);
        } else {
            auto children = widget.value("children").toArray();
            if (!replaceCardProperty(children, id, type, field, expected, replacement))
                continue;
            widget.insert("children", children);
        }
        widgets[i] = widget;
        return true;
    }
    return false;
}

int logicRow(const QJsonArray &entries, const QString &field, const QString &key)
{
    for (int i = 0; i < entries.size(); ++i)
        if (entries.at(i).toObject().value(field).toString() == key)
            return i;
    return -1;
}

void editLogicEntry(Project &project, const QString &collection, const QString &field, const QString &key,
                    const std::function<void(QJsonObject &)> &edit)
{
    auto entries = project.logic.value(collection).toArray();
    const int row = logicRow(entries, field, key);
    if (row < 0)
        return;
    auto entry = entries.at(row).toObject();
    edit(entry);
    entries[row] = entry;
    project.logic.insert(collection, entries);
}

QString nextPointName(QString name, const QStringList &used)
{
    auto start = name.size();
    while (start && name.at(start - 1) >= u'0' && name.at(start - 1) <= u'9')
        --start;
    auto digits = name.mid(start);
    name.truncate(start);
    // Increment the decimal string directly, including padded or arbitrarily long device addresses.
    QString candidate;
    do {
        auto pos = digits.size();
        while (pos && digits.at(pos - 1) == u'9')
            digits[--pos] = u'0';
        if (pos)
            digits[pos - 1] = QChar(digits.at(pos - 1).unicode() + 1);
        else
            digits.prepend(u'1');
        candidate = name + digits;
    } while (used.contains(candidate));
    return candidate;
}

namespace {
QJsonArray changedRows(QJsonArray latest, const QJsonArray &before, const QJsonArray &after, const QString &key)
{
    QHash<QString, int> oldRows, currentRows;
    for (int i = 0; i < before.size(); ++i)
        oldRows.insert(before.at(i).toObject().value(key).toString(), i);
    for (int i = 0; i < latest.size(); ++i)
        currentRows.insert(latest.at(i).toObject().value(key).toString(), i);
    for (const auto &value : after) {
        const auto row = value.toObject();
        const auto id = row.value(key).toString();
        const int old = oldRows.value(id, -1);
        if (old < 0 || before.at(old) == value)
            continue;
        const int current = currentRows.value(id, -1);
        if (current >= 0)
            latest[current] = applyFieldChanges(latest.at(current).toObject(), before.at(old).toObject(), row);
    }
    return latest;
}
} // namespace

QJsonObject applyFieldChanges(QJsonObject latest, const QJsonObject &before, const QJsonObject &after)
{
    if (before == after)
        return latest;
    if (latest == before)
        return after;
    for (auto it = before.begin(); it != before.end(); ++it)
        if (!after.contains(it.key()))
            latest.remove(it.key());
    for (auto it = after.begin(); it != after.end(); ++it) {
        const auto old = before.value(it.key());
        if (old == it.value())
            continue;
        if (it.key() == u"children" && old.isArray() && it.value().isArray())
            latest.insert(it.key(),
                          changedRows(latest.value(it.key()).toArray(), old.toArray(), it.value().toArray(), "id"));
        else if (old.isObject() && it.value().isObject())
            latest.insert(it.key(),
                          applyFieldChanges(latest.value(it.key()).toObject(), old.toObject(), it.value().toObject()));
        else
            latest.insert(it.key(), it.value());
    }
    return latest;
}

void applyFormatChanges(Project &latest, const Project &before, const Project &edited)
{
    latest.serial = applyFieldChanges(latest.serial, before.serial, edited.serial);
    latest.frameTemplates = applyFieldChanges(latest.frameTemplates, before.frameTemplates, edited.frameTemplates);
    if (before.widgets != edited.widgets)
        latest.widgets = changedRows(latest.widgets, before.widgets, edited.widgets, "id");
    const auto oldPoints = before.logic.value("points");
    const auto points = edited.logic.value("points");
    if (points != oldPoints)
        latest.logic.insert("points", changedRows(latest.logic.value("points").toArray(), oldPoints.toArray(),
                                                  points.toArray(), "name"));
}

} // namespace fhmi
