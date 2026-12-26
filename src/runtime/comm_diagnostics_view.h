#pragma once

class QWidget;

namespace fhmi {

class CommDiagnostics;

void openCommDiagnosticsDialog(CommDiagnostics *diagnostics, QWidget *parent = nullptr);

} // namespace fhmi
