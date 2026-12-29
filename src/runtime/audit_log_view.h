#pragma once

class QWidget;

namespace fhmi {

class AuditStore;

void openAuditLogDialog(AuditStore *store, QWidget *parent = nullptr);

} // namespace fhmi
