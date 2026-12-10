#pragma once

#include "designer/command_inputs_editor.h"
#include "designer/command_preview.h"

#include <functional>

namespace fhmi {

class CanvasItem;
class Project;

QString defaultFrameTemplate(const QJsonObject &properties, const QList<CanPreviewSource> &canSources,
                             const CommandInputSamples &inputs);
void openFrameTemplateEditor(const CanvasItem &item, const Project &project, QList<CanPreviewSource> canSources,
                             CommandInputSamples inputs,
                             bool canCreate, QWidget *parent,
                             std::function<void(const QJsonObject &, const PendingCommandInputs &)> apply);

} // namespace fhmi
