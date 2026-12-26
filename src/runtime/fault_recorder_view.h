#pragma once

class QJsonObject;
class QWidget;

namespace fhmi {
class FaultRecorder;
// Non-modal Fluent window for fault recorder configuration, monitoring, and multi-source synchronized playback.
// Usable in both Studio Preview and exported PlayerWindow.
void openFaultRecorderDialog(const QJsonObject &logic, FaultRecorder *recorder, QWidget *parent, int initialTab = 0);
} // namespace fhmi
