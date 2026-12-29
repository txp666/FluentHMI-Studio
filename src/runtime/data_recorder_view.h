#pragma once

class QJsonObject;
class QWidget;

namespace fhmi {
class DataRecorder;
class RuntimeContext;
// Non-modal Fluent window for universal data recording and SQLite historical trend playback.
// Usable in both Studio Preview and exported PlayerWindow.
void openDataRecorderDialog(const QJsonObject &logic, DataRecorder *recorder, QWidget *parent, int initialTab = 0,
                            RuntimeContext *context = nullptr);
void setDataRecorderStackedAxisMode(QWidget *window, bool stacked);
bool isDataRecorderStackedAxisMode(const QWidget *window);
} // namespace fhmi
