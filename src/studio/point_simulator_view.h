#pragma once

class QJsonObject;
class QWidget;

namespace fhmi {

class PointSimulator;

void openPointSimulatorDialog(const QJsonObject &logic, PointSimulator *simulator, QWidget *parent);

} // namespace fhmi
