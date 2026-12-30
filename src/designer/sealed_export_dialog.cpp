#include "designer/sealed_export_dialog.h"

#include <FluentQtWidgets/Dialogs/Dialog.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSettings>
#include <QtCore/QSignalBlocker>
#include <QtCore/QStandardPaths>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {

namespace {

constexpr int kModePlainUidp = 0;
constexpr int kModeSealedAead = 1;
constexpr int kModePassphraseAead = 2;
constexpr int kModeSigned = 3;

const QString LastKeyDirKey = QStringLiteral("studio/lastSealKeyDir");
const QString LastPublisherKey = QStringLiteral("studio/lastSealPublisher");

bool keyFileLooksEncrypted(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.read(64 * 1024));
    return doc.isObject() && doc.object().value(QStringLiteral("encrypted")).toBool(false);
}

} // namespace

SealedExportDialog::SealedExportDialog(QWidget *parent) : AppDialog(tr("签封与导出应用"), parent)
{
    setObjectName(QStringLiteral("sealedExportDialog"));
    setPreferredSize(QSize(580, 540));

    m_form = new QFormLayout;
    m_form->setContentsMargins(0, 6, 0, 0);
    m_form->setHorizontalSpacing(14);
    m_form->setVerticalSpacing(12);

    m_targetCombo = new FluentQt::ComboBox(widget());
    m_targetCombo->setObjectName(QStringLiteral("sealExportTargetCombo"));
    m_targetCombo->setMinimumHeight(32);
    m_targetCombo->addItem(tr("导出独立应用程序"), QIcon(), static_cast<int>(ExportTarget::StandaloneApp));
    m_targetCombo->addItem(tr("仅导出只读运行包 (.uidpk)"), QIcon(), static_cast<int>(ExportTarget::SealedPackageOnly));
    m_targetCombo->setCurrentIndex(0);
    m_form->addRow(new FluentQt::BodyLabel(tr("导出目标"), widget()), m_targetCombo);

    m_protectionCombo = new FluentQt::ComboBox(widget());
    m_protectionCombo->setObjectName(QStringLiteral("sealProtectionCombo"));
    m_protectionCombo->setMinimumHeight(32);
    m_form->addRow(new FluentQt::BodyLabel(tr("工程保护方式"), widget()), m_protectionCombo);

    m_publisherEdit = new FluentQt::LineEdit(widget());
    m_publisherEdit->setObjectName(QStringLiteral("sealPublisherEdit"));
    m_publisherEdit->setMinimumHeight(32);
    m_publisherEdit->setPlaceholderText(tr("如：公司或设备团队名称"));
    m_publisherEdit->setText(QSettings().value(LastPublisherKey).toString());
    m_form->addRow(new FluentQt::BodyLabel(tr("发布者标识"), widget()), m_publisherEdit);

    m_keyRowLayout = new QHBoxLayout;
    m_keyRowLayout->setContentsMargins(0, 0, 0, 0);
    m_keyRowLayout->setSpacing(8);
    m_keyStatusLabel = new FluentQt::CaptionLabel(widget());
    m_keyStatusLabel->setObjectName(QStringLiteral("sealKeyStatusLabel"));
    m_keyStatusLabel->setWordWrap(true);
    m_generateKeyButton = new FluentQt::PushButton(tr("生成密钥…"), widget());
    m_generateKeyButton->setObjectName(QStringLiteral("sealGenerateKeyButton"));
    m_generateKeyButton->setMinimumHeight(32);
    m_loadKeyButton = new FluentQt::PushButton(tr("加载密钥…"), widget());
    m_loadKeyButton->setObjectName(QStringLiteral("sealLoadKeyButton"));
    m_loadKeyButton->setMinimumHeight(32);
    m_keyRowLayout->addWidget(m_keyStatusLabel, 1);
    m_keyRowLayout->addWidget(m_generateKeyButton);
    m_keyRowLayout->addWidget(m_loadKeyButton);
    m_form->addRow(new FluentQt::BodyLabel(tr("签名密钥"), widget()), m_keyRowLayout);

    m_passphraseEdit = new FluentQt::PasswordLineEdit(widget());
    m_passphraseEdit->setObjectName(QStringLiteral("sealPassphraseEdit"));
    m_passphraseEdit->setMinimumHeight(32);
    m_passphraseEdit->setPlaceholderText(tr("请输入解锁口令（至少 4 位）"));
    m_form->addRow(new FluentQt::BodyLabel(tr("解锁口令"), widget()), m_passphraseEdit);

    m_passphraseConfirmEdit = new FluentQt::PasswordLineEdit(widget());
    m_passphraseConfirmEdit->setObjectName(QStringLiteral("sealPassphraseConfirmEdit"));
    m_passphraseConfirmEdit->setMinimumHeight(32);
    m_passphraseConfirmEdit->setPlaceholderText(tr("再次输入以确认解锁口令"));
    m_form->addRow(new FluentQt::BodyLabel(tr("确认口令"), widget()), m_passphraseConfirmEdit);

    viewLayout()->addLayout(m_form);

    m_summaryLabel = new FluentQt::CaptionLabel(widget());
    m_summaryLabel->setObjectName(QStringLiteral("sealSummaryLabel"));
    m_summaryLabel->setWordWrap(true);
    m_summaryLabel->setTextColor(QColor(0x5C, 0x5C, 0x5C), QColor(0xB8, 0xB8, 0xB8));
    viewLayout()->addWidget(m_summaryLabel);

    m_errorLabel = new FluentQt::CaptionLabel(widget());
    m_errorLabel->setObjectName(QStringLiteral("sealErrorLabel"));
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setTextColor(QColor(0xC4, 0x2B, 0x1C), QColor(0xFF, 0x99, 0xA4));
    m_errorLabel->hide();
    viewLayout()->addWidget(m_errorLabel);
    viewLayout()->addStretch(1);

    yesButton()->setText(tr("继续导出"));
    yesButton()->setMinimumHeight(32);
    cancelButton()->setMinimumHeight(32);

    rebuildProtectionOptions();
    updateKeyStatusLabel();
    updateVisibilityAndSummary();

    connect(m_targetCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this]() {
        rebuildProtectionOptions();
        updateVisibilityAndSummary();
    });
    connect(m_protectionCombo, &FluentQt::ComboBox::currentIndexChanged, this,
            [this]() { updateVisibilityAndSummary(); });
    connect(m_generateKeyButton, &QPushButton::clicked, this, &SealedExportDialog::generateKeyFile);
    connect(m_loadKeyButton, &QPushButton::clicked, this, &SealedExportDialog::loadKeyFile);
    connect(m_passphraseEdit, &QLineEdit::textChanged, this, [this]() { m_errorLabel->hide(); });
    connect(m_passphraseConfirmEdit, &QLineEdit::textChanged, this, [this]() { m_errorLabel->hide(); });

    setValidator([this]() {
        if (sealEnabled() && protection() == SealedProject::Protection::PassphraseAead) {
            const QString pass = m_passphraseEdit->text();
            if (pass.isEmpty()) {
                m_errorLabel->setText(tr("口令加密签封必须设置解锁口令"));
                m_errorLabel->show();
                m_passphraseEdit->setFocus();
                return false;
            }
            if (pass.size() < 4) {
                m_errorLabel->setText(tr("解锁口令长度至少为 4 个字符"));
                m_errorLabel->show();
                m_passphraseEdit->setFocus();
                return false;
            }
            if (pass != m_passphraseConfirmEdit->text()) {
                m_errorLabel->setText(tr("两次输入的解锁口令不一致"));
                m_errorLabel->show();
                m_passphraseConfirmEdit->setFocus();
                return false;
            }
        }
        m_errorLabel->hide();
        if (sealEnabled()) {
            const QString pub = m_publisherEdit->text().trimmed();
            if (!pub.isEmpty()) {
                QSettings().setValue(LastPublisherKey, pub);
            }
        }
        return true;
    });
}

SealedExportDialog::~SealedExportDialog()
{
    m_loadedKeyPair.wipeSecret();
    if (m_passphraseEdit) {
        m_passphraseEdit->clear();
    }
    if (m_passphraseConfirmEdit) {
        m_passphraseConfirmEdit->clear();
    }
}

SealedExportDialog::ExportTarget SealedExportDialog::exportTarget() const
{
    return static_cast<ExportTarget>(m_targetCombo->currentData().toInt());
}

bool SealedExportDialog::sealEnabled() const
{
    if (exportTarget() == ExportTarget::SealedPackageOnly) {
        return true;
    }
    return m_protectionCombo->currentData().toInt() != kModePlainUidp;
}

SealedProject::Protection SealedExportDialog::protection() const
{
    switch (m_protectionCombo->currentData().toInt()) {
    case kModePassphraseAead:
        return SealedProject::Protection::PassphraseAead;
    case kModeSigned:
        return SealedProject::Protection::Signed;
    case kModeSealedAead:
    default:
        return SealedProject::Protection::SealedAead;
    }
}

QString SealedExportDialog::publisher() const { return m_publisherEdit->text().trimmed(); }

QString SealedExportDialog::passphrase() const
{
    if (!sealEnabled() || protection() != SealedProject::Protection::PassphraseAead) {
        return {};
    }
    const QString text = m_passphraseEdit->text();
    return text.isEmpty() ? QString() : QString(text.constData(), text.size());
}

QByteArray SealedExportDialog::signingSecretKey() const
{
    if (!sealEnabled() || m_loadedKeyPair.secretKey.isEmpty()) {
        return {};
    }
    return QByteArray(m_loadedKeyPair.secretKey.constData(), m_loadedKeyPair.secretKey.size());
}

QString SealedExportDialog::signingKeyFingerprint() const { return m_loadedKeyPair.fingerprint; }

void SealedExportDialog::rebuildProtectionOptions()
{
    const bool allowPlain = exportTarget() == ExportTarget::StandaloneApp;
    const int previousMode =
        m_protectionCombo->count() > 0 ? m_protectionCombo->currentData().toInt() : kModeSealedAead;

    const QSignalBlocker blocker(m_protectionCombo);
    m_protectionCombo->clear();
    if (allowPlain) {
        m_protectionCombo->addItem(tr("标准明文工程 (.uidp)"), QIcon(), kModePlainUidp);
    }
    m_protectionCombo->addItem(tr("应用绑定加密签封 (.uidpk · 免密启动 · 防反编译)"), QIcon(), kModeSealedAead);
    m_protectionCombo->addItem(tr("口令加密签封 (.uidpk · Argon2id + XChaCha20-Poly1305)"), QIcon(),
                               kModePassphraseAead);
    m_protectionCombo->addItem(tr("仅数字签名防篡改 (.uidpk · Ed25519)"), QIcon(), kModeSigned);

    int targetMode = previousMode;
    if (!allowPlain && targetMode == kModePlainUidp) {
        targetMode = kModeSealedAead;
    }
    const int idx = m_protectionCombo->findData(targetMode);
    m_protectionCombo->setCurrentIndex(idx >= 0 ? idx : m_protectionCombo->findData(kModeSealedAead));
}

void SealedExportDialog::updateVisibilityAndSummary()
{
    const bool sealed = sealEnabled();
    const bool needPassphrase = sealed && protection() == SealedProject::Protection::PassphraseAead;

    m_form->setRowVisible(m_publisherEdit, sealed);
    m_form->setRowVisible(m_keyRowLayout, sealed);
    m_form->setRowVisible(m_passphraseEdit, needPassphrase);
    m_form->setRowVisible(m_passphraseConfirmEdit, needPassphrase);
    m_errorLabel->hide();

    if (exportTarget() == ExportTarget::SealedPackageOnly) {
        switch (protection()) {
        case SealedProject::Protection::PassphraseAead:
            m_summaryLabel->setText(
                tr("将生成自包含的口令加密只读运行包 (.uidpk)，内嵌相对路径资源，在 FluentHMI Runtime 中运行时需输入解锁口令。"));
            break;
        case SealedProject::Protection::Signed:
            m_summaryLabel->setText(
                tr("将生成自包含的 Ed25519 数字签名只读运行包 (.uidpk)，内嵌相对路径资源，由 FluentHMI Runtime 只读验签运行。"));
            break;
        case SealedProject::Protection::SealedAead:
        default:
            m_summaryLabel->setText(
                tr("将生成自包含的加密签封只读运行包 (.uidpk)，内嵌相对路径资源，可在 FluentHMI Runtime 免密运行且无法在 Studio 中反编译。"));
            break;
        }
    } else if (!sealed) {
        m_summaryLabel->setText(
            tr("将导出包含标准明文 project.uidp 的独立应用程序，适合内部联调或需要现场用 Studio 二次编辑的场景。"));
    } else {
        switch (protection()) {
        case SealedProject::Protection::PassphraseAead:
            m_summaryLabel->setText(
                tr("将导出内置口令加密 project.uidpk 的独立应用程序（不写入明文 .uidp），并在 deployment.json 中写入 expectedPublicKey 绑定发布者公钥，启动时需输入解锁口令。"));
            break;
        case SealedProject::Protection::Signed:
            m_summaryLabel->setText(
                tr("将导出内置 Ed25519 签名 project.uidpk 的独立应用程序（不写入明文 .uidp），并在 deployment.json 中写入 expectedPublicKey 防止工程被替换或篡改。"));
            break;
        case SealedProject::Protection::SealedAead:
        default:
            m_summaryLabel->setText(
                tr("将导出内置加密签封 project.uidpk 的独立应用程序（不写入明文 .uidp），免密启动并防止反编译，同时在 deployment.json 中绑定 expectedPublicKey 发布者公钥。"));
            break;
        }
    }
}

void SealedExportDialog::updateKeyStatusLabel()
{
    if (m_loadedKeyPair.isValid()) {
        m_keyStatusLabel->setText(tr("已加载发布者密钥 · 指纹 %1").arg(m_loadedKeyPair.fingerprint));
        m_keyStatusLabel->setTextColor(QColor(0x10, 0x7C, 0x10), QColor(0x6C, 0xCB, 0x5F));
    } else {
        m_keyStatusLabel->setText(tr("每次导出自动生成临时 Ed25519 密钥"));
        m_keyStatusLabel->setTextColor(QColor(0x66, 0x66, 0x66), QColor(0xA6, 0xA6, 0xA6));
    }
}

void SealedExportDialog::generateKeyFile()
{
    const QString remembered = QSettings().value(LastKeyDirKey).toString();
    const QString startDir =
        !remembered.isEmpty() && QDir(remembered).exists()
            ? remembered
            : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    QFileDialog saveDialog(this, tr("保存新生成的发布者密钥"), startDir, tr("FluentHMI 签名密钥 (*.fhmikey)"));
    saveDialog.setAcceptMode(QFileDialog::AcceptSave);
    saveDialog.setDefaultSuffix(QStringLiteral("fhmikey"));
    saveDialog.selectFile(QStringLiteral("publisher.fhmikey"));
    if (saveDialog.exec() != QDialog::Accepted || saveDialog.selectedFiles().isEmpty()) {
        return;
    }
    QString filePath = saveDialog.selectedFiles().first();
    if (filePath.isEmpty()) {
        return;
    }
    const QString originalPath = filePath;
    if (!filePath.endsWith(QLatin1String(".fhmikey"), Qt::CaseInsensitive)) {
        filePath += QStringLiteral(".fhmikey");
    }
    if (filePath != originalPath && QFileInfo::exists(filePath)) {
        FluentQt::MessageBox confirm(tr("覆盖现有文件？"),
                                     tr("“%1”已存在，是否覆盖？").arg(QDir::toNativeSeparators(filePath)), this);
        confirm.yesButton()->setText(tr("覆盖"));
        confirm.cancelButton()->setText(tr("取消"));
        if (confirm.exec() != QDialog::Accepted) {
            return;
        }
    }

    AppDialog passDialog(tr("设置密钥保护口令"), this);
    passDialog.setObjectName(QStringLiteral("sealKeyPassphraseDialog"));
    passDialog.setPreferredSize(QSize(440, 310));
    auto *hint = new FluentQt::CaptionLabel(tr("可为 .fhmikey 私钥文件设置加密口令；留空则以明文私钥保存（仅本机可读）。"),
                                            passDialog.widget());
    hint->setWordWrap(true);
    auto *passEdit = new FluentQt::PasswordLineEdit(passDialog.widget());
    passEdit->setMinimumHeight(32);
    passEdit->setPlaceholderText(tr("密钥文件保护口令（可选）"));
    auto *confirmEdit = new FluentQt::PasswordLineEdit(passDialog.widget());
    confirmEdit->setMinimumHeight(32);
    confirmEdit->setPlaceholderText(tr("再次输入以确认口令"));
    auto *errLabel = new FluentQt::CaptionLabel(passDialog.widget());
    errLabel->setWordWrap(true);
    errLabel->setTextColor(QColor(0xC4, 0x2B, 0x1C), QColor(0xFF, 0x99, 0xA4));
    errLabel->hide();

    auto *form = new QFormLayout;
    form->setContentsMargins(0, 4, 0, 0);
    form->setSpacing(8);
    form->addRow(new FluentQt::BodyLabel(tr("密钥口令"), passDialog.widget()), passEdit);
    form->addRow(new FluentQt::BodyLabel(tr("确认口令"), passDialog.widget()), confirmEdit);
    passDialog.viewLayout()->addWidget(hint);
    passDialog.viewLayout()->addLayout(form);
    passDialog.viewLayout()->addWidget(errLabel);
    passDialog.yesButton()->setText(tr("生成并保存"));
    passDialog.setValidator([passEdit, confirmEdit, errLabel]() {
        if (passEdit->text() != confirmEdit->text()) {
            errLabel->setText(tr("两次输入的密钥口令不一致"));
            errLabel->show();
            confirmEdit->setFocus();
            return false;
        }
        errLabel->hide();
        return true;
    });
    if (passDialog.exec() != QDialog::Accepted) {
        passEdit->clear();
        confirmEdit->clear();
        return;
    }

    SealedProject::KeyPair kp = SealedProject::generateKeyPair();
    QString err;
    const bool saved = SealedProject::saveKeyPairFile(filePath, kp, passEdit->text(), &err);
    passEdit->clear();
    confirmEdit->clear();
    if (!saved) {
        m_errorLabel->setText(err.isEmpty() ? tr("保存发布者密钥文件失败") : err);
        m_errorLabel->show();
        return;
    }
    QSettings().setValue(LastKeyDirKey, QFileInfo(filePath).absolutePath());
    m_loadedKeyPair = std::move(kp);
    m_errorLabel->hide();
    updateKeyStatusLabel();
}

void SealedExportDialog::loadKeyFile()
{
    const QString remembered = QSettings().value(LastKeyDirKey).toString();
    const QString startDir =
        !remembered.isEmpty() && QDir(remembered).exists()
            ? remembered
            : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString filePath =
        QFileDialog::getOpenFileName(this, tr("加载发布者密钥"), startDir, tr("FluentHMI 签名密钥 (*.fhmikey)"));
    if (filePath.isEmpty()) {
        return;
    }

    SealedProject::KeyPair kp;
    QString err;
    const bool looksEncrypted = keyFileLooksEncrypted(filePath);
    if (!looksEncrypted && SealedProject::loadKeyPairFile(filePath, QString(), &kp, &err)) {
        QSettings().setValue(LastKeyDirKey, QFileInfo(filePath).absolutePath());
        m_loadedKeyPair = std::move(kp);
        m_errorLabel->hide();
        updateKeyStatusLabel();
        return;
    }

    if (!looksEncrypted) {
        m_errorLabel->setText(err.isEmpty() ? tr("无法加载密钥文件") : err);
        m_errorLabel->show();
        return;
    }

    AppDialog unlockDialog(tr("解锁发布者密钥"), this);
    unlockDialog.setObjectName(QStringLiteral("sealUnlockKeyDialog"));
    unlockDialog.setPreferredSize(QSize(430, 260));
    auto *passEdit = new FluentQt::PasswordLineEdit(unlockDialog.widget());
    passEdit->setMinimumHeight(32);
    passEdit->setPlaceholderText(tr("请输入 .fhmikey 密钥文件解锁口令"));
    auto *errLabel = new FluentQt::CaptionLabel(unlockDialog.widget());
    errLabel->setWordWrap(true);
    errLabel->setTextColor(QColor(0xC4, 0x2B, 0x1C), QColor(0xFF, 0x99, 0xA4));
    errLabel->hide();

    auto *form = new QFormLayout;
    form->setContentsMargins(0, 6, 0, 0);
    form->setSpacing(8);
    form->addRow(new FluentQt::BodyLabel(tr("密钥口令"), unlockDialog.widget()), passEdit);
    unlockDialog.viewLayout()->addLayout(form);
    unlockDialog.viewLayout()->addWidget(errLabel);
    unlockDialog.yesButton()->setText(tr("解锁并加载"));
    connect(passEdit, &QLineEdit::returnPressed, unlockDialog.yesButton(), &QPushButton::click);

    unlockDialog.setValidator([&]() {
        QString loadErr;
        SealedProject::KeyPair candidate;
        if (!SealedProject::loadKeyPairFile(filePath, passEdit->text(), &candidate, &loadErr)) {
            errLabel->setText(loadErr.isEmpty() ? tr("密钥口令错误或密钥文件损坏") : loadErr);
            errLabel->show();
            passEdit->selectAll();
            passEdit->setFocus();
            return false;
        }
        kp = std::move(candidate);
        passEdit->clear();
        errLabel->hide();
        return true;
    });
    passEdit->setFocus();
    const int result = unlockDialog.exec();
    passEdit->clear();
    if (result == QDialog::Accepted && kp.isValid()) {
        QSettings().setValue(LastKeyDirKey, QFileInfo(filePath).absolutePath());
        m_loadedKeyPair = std::move(kp);
        m_errorLabel->hide();
        updateKeyStatusLabel();
    }
}

} // namespace fhmi
