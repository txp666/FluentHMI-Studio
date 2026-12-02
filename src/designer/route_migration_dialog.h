#pragma once

#include "designer/project_edits.h"

class QWidget;

namespace fhmi {

// Topology nodes are { "card", id [, endpoint] }. A card without an endpoint selects its whole group.
void migratePointRoutes(const ProjectEdits &edits, const QStringList &pointNames, const QStringList &sourceNode,
                        const QStringList &targetNode, QWidget *parent);
bool editCardRoutes(const ProjectEdits &edits, const QJsonObject &card, const QString &field,
                    const QJsonArray &replacement, QWidget *parent);

} // namespace fhmi
