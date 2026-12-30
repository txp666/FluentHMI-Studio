#pragma once

#include "core/sealed_project.h"
#include "runtime/app_dialog.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>

class QFormLayout;
class QHBoxLayout;

namespace FluentQt {
class CaptionLabel;
class ComboBox;
class LineEdit;
class PasswordLineEdit;
class PushButton;
} // namespace FluentQt

namespace fhmi {

class SealedExportDialog : public AppDialog
{
    Q_OBJECT

  public:
    enum class ExportTarget
    {
        StandaloneApp,
        SealedPackageOnly,
    };

    explicit SealedExportDialog(QWidget *parent = nullptr);
    ~SealedExportDialog() override;

    ExportTarget exportTarget() const;
    bool sealEnabled() const;
    SealedProject::Protection protection() const;
    QString publisher() const;
    QString passphrase() const;
    QByteArray signingSecretKey() const;
    QString signingKeyFingerprint() const;

  private:
    void rebuildProtectionOptions();
    void updateVisibilityAndSummary();
    void updateKeyStatusLabel();
    void generateKeyFile();
    void loadKeyFile();

    QFormLayout *m_form = nullptr;
    FluentQt::ComboBox *m_targetCombo = nullptr;
    FluentQt::ComboBox *m_protectionCombo = nullptr;
    FluentQt::LineEdit *m_publisherEdit = nullptr;
    QHBoxLayout *m_keyRowLayout = nullptr;
    FluentQt::CaptionLabel *m_keyStatusLabel = nullptr;
    FluentQt::PushButton *m_generateKeyButton = nullptr;
    FluentQt::PushButton *m_loadKeyButton = nullptr;
    FluentQt::PasswordLineEdit *m_passphraseEdit = nullptr;
    FluentQt::PasswordLineEdit *m_passphraseConfirmEdit = nullptr;
    FluentQt::CaptionLabel *m_summaryLabel = nullptr;
    FluentQt::CaptionLabel *m_errorLabel = nullptr;

    SealedProject::KeyPair m_loadedKeyPair;
};

} // namespace fhmi
