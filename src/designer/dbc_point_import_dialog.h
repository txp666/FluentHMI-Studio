#pragma once
#include "designer/project_edits.h"

class QWidget;

namespace fhmi {
QStringList importDbcPoints(const ProjectEdits &edits, const DataRoute &preferred, QWidget *parent);
} // namespace fhmi
