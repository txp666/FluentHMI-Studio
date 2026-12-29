#pragma once

#include "core/runtime_policy.h"
#include "runtime/app_dialog.h"

#include <QtCore/QMap>

namespace FluentQt {
class CaptionLabel;
class CheckBox;
class ComboBox;
class LineEdit;
class PushButton;
class SpinBox;
} // namespace FluentQt

namespace fhmi {

class RuntimePolicyDialog : public AppDialog
{
    Q_OBJECT

  public:
    explicit RuntimePolicyDialog(const RuntimePolicy &policy, QWidget *parent = nullptr);

    RuntimePolicy policy() const;

  private:
    struct PinRowWidgets
    {
        FluentQt::CaptionLabel *status = nullptr;
        FluentQt::PushButton *setButton = nullptr;
        FluentQt::PushButton *clearButton = nullptr;
    };

    bool hasExitPinConfigured() const;
    void updateAccessControlState();
    void updatePinRow(AccessRole role);
    void promptSetPin(AccessRole role);

    QMap<AccessRole, PinCredential> m_rolePins;
    QMap<AccessRole, PinRowWidgets> m_pinRows;

    FluentQt::CheckBox *m_enableAccess = nullptr;
    FluentQt::ComboBox *m_defaultRole = nullptr;
    FluentQt::SpinBox *m_autoLockMinutes = nullptr;
    FluentQt::CheckBox *m_lockConnectionConfig = nullptr;

    FluentQt::CheckBox *m_kioskFullscreen = nullptr;
    FluentQt::CheckBox *m_kioskRequirePinToExit = nullptr;
    FluentQt::CaptionLabel *m_kioskPinHint = nullptr;
    FluentQt::CheckBox *m_kioskLockExternalArg = nullptr;
    FluentQt::CheckBox *m_kioskSingleInstance = nullptr;

    FluentQt::LineEdit *m_deploymentId = nullptr;
    FluentQt::CheckBox *m_persistLocalEndpoints = nullptr;
    FluentQt::CheckBox *m_autoStartDataRecorder = nullptr;
    FluentQt::CheckBox *m_autoArmFaultRecorder = nullptr;
};

} // namespace fhmi
