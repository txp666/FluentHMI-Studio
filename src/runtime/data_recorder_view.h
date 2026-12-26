#pragma once

class QJsonObject;
class QWidget;

namespace fhmi {
class DataRecorder;
// Non-modal Fluent window for universal data recording and SQLite historical trend playback.
// Usable in both Studio Preview and exported PlayerWindow.
void openDataRecorderDialog(const QJsonObject &logic, DataRecorder *recorder, QWidget *parent, int initialTab = 0);
} // namespace fhmi
