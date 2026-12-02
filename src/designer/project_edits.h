#pragma once

#include "core/project.h"
#include <functional>

namespace fhmi {

// Views keep presentation snapshots. Every write runs synchronously against the owner's latest canvas snapshot.
struct ProjectEdits
{
    using Mutation = std::function<void(Project &)>;
    std::function<Project()> read;
    std::function<void(const Mutation &, const QString &)> apply;
    void change(const Mutation &mutation, const QString &mergeKey = {}) const { apply(mutation, mergeKey); }
};

// Compare and replace a single property on a card, including cards inside containers.
bool replaceCardProperty(QJsonArray &widgets, const QString &id, const QString &type, const QString &field,
                         const QJsonValue &expected, const QJsonValue &replacement);
int logicRow(const QJsonArray &entries, const QString &field, const QString &key);
void editLogicEntry(Project &project, const QString &collection, const QString &field, const QString &key,
                    const std::function<void(QJsonObject &)> &edit);
QString nextPointName(QString name, const QStringList &used);
QJsonObject applyFieldChanges(QJsonObject latest, const QJsonObject &before, const QJsonObject &after);
// Shared frame/binding editors can run a nested event loop. Apply just their changed fields by object identity.
void applyFormatChanges(Project &latest, const Project &before, const Project &edited);

} // namespace fhmi
