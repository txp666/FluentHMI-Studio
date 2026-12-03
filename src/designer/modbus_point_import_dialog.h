#pragma once

#include "designer/project_edits.h"

class QWidget;

namespace fhmi {
QStringList importModbusPoints(const ProjectEdits &edits, const DataRoute &preferred, QWidget *parent);
bool exportModbusPoints(const Project &project, const DataRoute &preferred, QWidget *parent);
} // namespace fhmi
