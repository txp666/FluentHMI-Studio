#pragma once

class QJsonObject;
class QWidget;

namespace fhmi {
class RecipeManager;
// Non-modal Fluent window for parameter recipe management, diff comparison, and verified batch apply.
// Usable in both Studio Preview and exported PlayerWindow.
void openRecipeManagerDialog(const QJsonObject &logic, RecipeManager *manager, QWidget *parent);
} // namespace fhmi
