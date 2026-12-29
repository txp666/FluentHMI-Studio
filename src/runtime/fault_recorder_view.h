#pragma once

class QJsonObject;
class QWidget;

namespace fhmi {
class FaultRecorder;
class RuntimeContext;
// Non-modal Fluent window for fault recorder configuration, monitoring, and multi-source synchronized playback.
// Usable in both Studio Preview and exported PlayerWindow.
void openFaultRecorderDialog(const QJsonObject &logic, FaultRecorder *recorder, QWidget *parent, int initialTab = 0,
                             RuntimeContext *context = nullptr);
void setFaultRecorderStackedAxisMode(QWidget *window, bool stacked);
bool isFaultRecorderStackedAxisMode(const QWidget *window);
} // namespace fhmi
