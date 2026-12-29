#include "designer/runtime_policy_dialog.h"

#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/CardWidget.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>

#include <QtWidgets/QFormLayout>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QVBoxLayout>

namespace fhmi {

namespace {

FluentQt::CardWidget *makeSectionCard(const QString &title, QWidget *parent, QVBoxLayout **bodyLayoutOut)
{
    auto *card = new FluentQt::CardWidget(parent);
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);
    auto *heading = new FluentQt::StrongBodyLabel(title, card);
    layout->addWidget(heading);
    if (bodyLayoutOut) {
        *bodyLayoutOut = layout;
    }
    return card;
}

} // namespace

RuntimePolicyDialog::RuntimePolicyDialog(const RuntimePolicy &policy, QWidget *parent)
    : AppDialog(tr("交付与权限策略"), parent), m_rolePins(policy.accessControl.rolePins)
{
    setObjectName(QStringLiteral("runtimePolicyDialog"));
    setPreferredSize(QSize(640, 620));

    auto *scroll = new FluentQt::ScrollArea(widget());
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->enableTransparentBackground();

    auto *content = new QWidget(scroll);
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 6, 0);
    contentLayout->setSpacing(12);

    // Section 1: Access Control & PINs
    QVBoxLayout *accessLayout = nullptr;
    auto *accessCard = makeSectionCard(tr("角色权限与 PIN"), content, &accessLayout);

    m_enableAccess = new FluentQt::CheckBox(tr("启用运行时角色权限控制"), accessCard);
    m_enableAccess->setObjectName(QStringLiteral("policyAccessEnabled"));
    m_enableAccess->setChecked(policy.accessControl.enabled);
    accessLayout->addWidget(m_enableAccess);

    auto *accessForm = new QFormLayout;
    accessForm->setContentsMargins(0, 4, 0, 0);
    accessForm->setSpacing(8);

    m_defaultRole = new FluentQt::ComboBox(accessCard);
    m_defaultRole->setObjectName(QStringLiteral("policyDefaultRole"));
    m_defaultRole->addItem(roleDisplayName(AccessRole::Observer), QIcon(), static_cast<int>(AccessRole::Observer));
    m_defaultRole->addItem(roleDisplayName(AccessRole::Operator), QIcon(), static_cast<int>(AccessRole::Operator));
    const int roleIndex = m_defaultRole->findData(static_cast<int>(
        policy.accessControl.defaultRole == AccessRole::Observer ? AccessRole::Observer : AccessRole::Operator));
    m_defaultRole->setCurrentIndex(roleIndex >= 0 ? roleIndex : 1);
    accessForm->addRow(new FluentQt::BodyLabel(tr("默认角色"), accessCard), m_defaultRole);

    m_autoLockMinutes = new FluentQt::SpinBox(accessCard);
    m_autoLockMinutes->setObjectName(QStringLiteral("policyAutoLockMinutes"));
    m_autoLockMinutes->setRange(AccessControlPolicy::MinAutoLockMinutes, AccessControlPolicy::MaxAutoLockMinutes);
    m_autoLockMinutes->setSpecialValueText(tr("不自动锁定"));
    m_autoLockMinutes->setSuffix(tr(" 分钟"));
    m_autoLockMinutes->setValue(policy.accessControl.autoLockMinutes);
    accessForm->addRow(new FluentQt::BodyLabel(tr("无操作自动回退"), accessCard), m_autoLockMinutes);
    accessLayout->addLayout(accessForm);

    m_lockConnectionConfig = new FluentQt::CheckBox(tr("锁定连接卡片参数配置（工程师及以上可修改）"), accessCard);
    m_lockConnectionConfig->setObjectName(QStringLiteral("policyLockConnectionConfig"));
    m_lockConnectionConfig->setChecked(policy.accessControl.lockConnectionConfig);
    accessLayout->addWidget(m_lockConnectionConfig);

    auto *pinCaption = new FluentQt::CaptionLabel(tr("角色 PIN（仅保存加盐摘要，绝不写入明文）"), accessCard);
    pinCaption->setWordWrap(true);
    accessLayout->addWidget(pinCaption);

    for (const AccessRole role : {AccessRole::Operator, AccessRole::Engineer, AccessRole::Admin}) {
        auto *rowLayout = new QHBoxLayout;
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(8);

        auto *roleLabel = new FluentQt::BodyLabel(roleDisplayName(role), accessCard);
        roleLabel->setMinimumWidth(72);
        auto *statusLabel = new FluentQt::CaptionLabel(accessCard);
        statusLabel->setObjectName(QStringLiteral("policyPinStatus_%1").arg(roleToId(role)));

        auto *setBtn = new FluentQt::PushButton(tr("设置 PIN"), accessCard);
        setBtn->setObjectName(QStringLiteral("policyPinSet_%1").arg(roleToId(role)));
        auto *clearBtn = new FluentQt::PushButton(tr("清除"), accessCard);
        clearBtn->setObjectName(QStringLiteral("policyPinClear_%1").arg(roleToId(role)));

        rowLayout->addWidget(roleLabel);
        rowLayout->addWidget(statusLabel, 1);
        rowLayout->addWidget(setBtn);
        rowLayout->addWidget(clearBtn);
        accessLayout->addLayout(rowLayout);

        m_pinRows.insert(role, PinRowWidgets{statusLabel, setBtn, clearBtn});
        connect(setBtn, &QPushButton::clicked, this, [this, role]() { promptSetPin(role); });
        connect(clearBtn, &QPushButton::clicked, this, [this, role]() {
            m_rolePins.remove(role);
            updatePinRow(role);
        });
        updatePinRow(role);
    }

    contentLayout->addWidget(accessCard);

    // Section 2: Kiosk Runner Policy
    QVBoxLayout *kioskLayout = nullptr;
    auto *kioskCard = makeSectionCard(tr("Kiosk 产线运行器策略"), content, &kioskLayout);

    m_kioskFullscreen = new FluentQt::CheckBox(tr("启动时默认全屏显示 (Kiosk)"), kioskCard);
    m_kioskFullscreen->setObjectName(QStringLiteral("policyKioskFullscreen"));
    m_kioskFullscreen->setChecked(policy.kiosk.fullscreen);
    kioskLayout->addWidget(m_kioskFullscreen);

    m_kioskRequirePinToExit = new FluentQt::CheckBox(tr("退出运行器时需工程师 PIN 确认"), kioskCard);
    m_kioskRequirePinToExit->setObjectName(QStringLiteral("policyKioskRequirePinToExit"));
    m_kioskRequirePinToExit->setChecked(policy.kiosk.requirePinToExit);
    kioskLayout->addWidget(m_kioskRequirePinToExit);

    m_kioskPinHint = new FluentQt::CaptionLabel(tr("需先启用角色权限控制并设置工程师或管理员 PIN 后方可开启"), kioskCard);
    m_kioskPinHint->setObjectName(QStringLiteral("policyKioskPinHint"));
    m_kioskPinHint->setWordWrap(true);
    m_kioskPinHint->setTextColor(QColor(0x80, 0x80, 0x80), QColor(0xA0, 0xA0, 0xA0));
    kioskLayout->addWidget(m_kioskPinHint);

    m_kioskLockExternalArg = new FluentQt::CheckBox(tr("锁定内置工程（忽略命令行传入的外部 .uidp）"), kioskCard);
    m_kioskLockExternalArg->setObjectName(QStringLiteral("policyKioskLockExternalArg"));
    m_kioskLockExternalArg->setChecked(policy.kiosk.lockExternalProjectArg);
    kioskLayout->addWidget(m_kioskLockExternalArg);

    m_kioskSingleInstance = new FluentQt::CheckBox(tr("单实例保护（阻止重复启动同一应用）"), kioskCard);
    m_kioskSingleInstance->setObjectName(QStringLiteral("policyKioskSingleInstance"));
    m_kioskSingleInstance->setChecked(policy.kiosk.singleInstance);
    kioskLayout->addWidget(m_kioskSingleInstance);

    contentLayout->addWidget(kioskCard);

    // Section 3: Standalone Deployment Defaults
    QVBoxLayout *deployLayout = nullptr;
    auto *deployCard = makeSectionCard(tr("独立导出默认部署策略"), content, &deployLayout);

    auto *deployForm = new QFormLayout;
    deployForm->setContentsMargins(0, 0, 0, 0);
    deployForm->setSpacing(8);
    m_deploymentId = new FluentQt::LineEdit(deployCard);
    m_deploymentId->setObjectName(QStringLiteral("policyDeploymentId"));
    m_deploymentId->setPlaceholderText(tr("可选，留空时自动生成稳定部署 ID"));
    m_deploymentId->setText(policy.deployment.deploymentId);
    deployForm->addRow(new FluentQt::BodyLabel(tr("部署标识 (deploymentId)"), deployCard), m_deploymentId);
    deployLayout->addLayout(deployForm);

    m_persistLocalEndpoints = new FluentQt::CheckBox(tr("本机保存现场连接参数覆盖（不含密码）"), deployCard);
    m_persistLocalEndpoints->setObjectName(QStringLiteral("policyPersistLocalEndpoints"));
    m_persistLocalEndpoints->setChecked(policy.deployment.persistLocalEndpoints);
    deployLayout->addWidget(m_persistLocalEndpoints);

    m_autoStartDataRecorder = new FluentQt::CheckBox(tr("运行器启动后自动开始数据记录"), deployCard);
    m_autoStartDataRecorder->setObjectName(QStringLiteral("policyAutoStartDataRecorder"));
    m_autoStartDataRecorder->setChecked(policy.deployment.autoStartDataRecorder);
    deployLayout->addWidget(m_autoStartDataRecorder);

    m_autoArmFaultRecorder = new FluentQt::CheckBox(tr("运行器启动后自动布防故障录波"), deployCard);
    m_autoArmFaultRecorder->setObjectName(QStringLiteral("policyAutoArmFaultRecorder"));
    m_autoArmFaultRecorder->setChecked(policy.deployment.autoArmFaultRecorder);
    deployLayout->addWidget(m_autoArmFaultRecorder);

    contentLayout->addWidget(deployCard);
    contentLayout->addStretch();

    scroll->setWidget(content);
    viewLayout()->addWidget(scroll, 1);

    connect(m_enableAccess, &QCheckBox::toggled, this, &RuntimePolicyDialog::updateAccessControlState);
    updateAccessControlState();
}

RuntimePolicy RuntimePolicyDialog::policy() const
{
    RuntimePolicy out;
    out.accessControl.enabled = m_enableAccess->isChecked();
    out.accessControl.defaultRole = static_cast<AccessRole>(m_defaultRole->currentData().toInt());
    out.accessControl.autoLockMinutes = m_autoLockMinutes->value();
    out.accessControl.lockConnectionConfig = m_lockConnectionConfig->isChecked();
    out.accessControl.rolePins = m_rolePins;

    out.kiosk.fullscreen = m_kioskFullscreen->isChecked();
    out.kiosk.requirePinToExit =
        out.accessControl.enabled && hasExitPinConfigured() && m_kioskRequirePinToExit->isChecked();
    out.kiosk.lockExternalProjectArg = m_kioskLockExternalArg->isChecked();
    out.kiosk.singleInstance = m_kioskSingleInstance->isChecked();

    out.deployment.deploymentId = m_deploymentId->text().trimmed();
    out.deployment.persistLocalEndpoints = m_persistLocalEndpoints->isChecked();
    out.deployment.autoStartDataRecorder = m_autoStartDataRecorder->isChecked();
    out.deployment.autoArmFaultRecorder = m_autoArmFaultRecorder->isChecked();
    return out;
}

bool RuntimePolicyDialog::hasExitPinConfigured() const
{
    return m_rolePins.value(AccessRole::Engineer).isConfigured() ||
           m_rolePins.value(AccessRole::Admin).isConfigured();
}

void RuntimePolicyDialog::updateAccessControlState()
{
    const bool enabled = m_enableAccess->isChecked();
    m_defaultRole->setEnabled(enabled);
    m_autoLockMinutes->setEnabled(enabled);
    m_lockConnectionConfig->setEnabled(enabled);
    for (auto it = m_pinRows.constBegin(); it != m_pinRows.constEnd(); ++it) {
        it.value().setButton->setEnabled(enabled);
        it.value().clearButton->setEnabled(enabled && m_rolePins.value(it.key()).isConfigured());
    }
    const bool canRequireExitPin = enabled && hasExitPinConfigured();
    if (m_kioskRequirePinToExit) {
        if (!canRequireExitPin && m_kioskRequirePinToExit->isChecked()) {
            m_kioskRequirePinToExit->setChecked(false);
        }
        m_kioskRequirePinToExit->setEnabled(canRequireExitPin);
    }
    if (m_kioskPinHint) {
        m_kioskPinHint->setVisible(!canRequireExitPin);
    }
}

void RuntimePolicyDialog::updatePinRow(AccessRole role)
{
    const auto it = m_pinRows.constFind(role);
    if (it == m_pinRows.constEnd()) {
        return;
    }
    const bool configured = m_rolePins.value(role).isConfigured();
    it->status->setText(configured ? tr("已设置") : tr("未设置"));
    it->status->setTextColor(configured ? QColor(0x10, 0x7C, 0x10) : QColor(0x80, 0x80, 0x80),
                             configured ? QColor(0x6C, 0xCB, 0x5F) : QColor(0xA0, 0xA0, 0xA0));
    it->clearButton->setEnabled(m_enableAccess->isChecked() && configured);
    if (m_kioskRequirePinToExit) {
        const bool canRequireExitPin = m_enableAccess->isChecked() && hasExitPinConfigured();
        if (!canRequireExitPin && m_kioskRequirePinToExit->isChecked()) {
            m_kioskRequirePinToExit->setChecked(false);
        }
        m_kioskRequirePinToExit->setEnabled(canRequireExitPin);
        if (m_kioskPinHint) {
            m_kioskPinHint->setVisible(!canRequireExitPin);
        }
    }
}

void RuntimePolicyDialog::promptSetPin(AccessRole role)
{
    AppDialog dialog(tr("设置%1 PIN").arg(roleDisplayName(role)), this);
    dialog.setObjectName(QStringLiteral("setRolePinDialog"));
    dialog.setPreferredSize(QSize(400, 260));

    auto *pinEdit = new FluentQt::PasswordLineEdit(dialog.widget());
    pinEdit->setObjectName(QStringLiteral("pinInput"));
    pinEdit->setPlaceholderText(tr("输入新 PIN（建议 4 位及以上）"));

    auto *confirmEdit = new FluentQt::PasswordLineEdit(dialog.widget());
    confirmEdit->setObjectName(QStringLiteral("pinConfirmInput"));
    confirmEdit->setPlaceholderText(tr("再次输入以确认 PIN"));

    auto *errorLabel = new FluentQt::CaptionLabel(dialog.widget());
    errorLabel->setTextColor(QColor(0xC4, 0x2B, 0x1C), QColor(0xFF, 0x99, 0xA4));
    errorLabel->setWordWrap(true);
    errorLabel->hide();

    auto *form = new QFormLayout;
    form->setContentsMargins(0, 0, 0, 0);
    form->setSpacing(8);
    form->addRow(new FluentQt::BodyLabel(tr("新 PIN"), dialog.widget()), pinEdit);
    form->addRow(new FluentQt::BodyLabel(tr("确认 PIN"), dialog.widget()), confirmEdit);
    dialog.viewLayout()->addLayout(form);
    dialog.viewLayout()->addWidget(errorLabel);

    dialog.setValidator([pinEdit, confirmEdit, errorLabel]() {
        const QString pin = pinEdit->text();
        if (pin.isEmpty()) {
            errorLabel->setText(tr("PIN 不能为空"));
            errorLabel->show();
            pinEdit->setFocus();
            return false;
        }
        if (pin != confirmEdit->text()) {
            errorLabel->setText(tr("两次输入的 PIN 不一致"));
            errorLabel->show();
            confirmEdit->setFocus();
            return false;
        }
        errorLabel->hide();
        return true;
    });

    if (dialog.exec() == QDialog::Accepted) {
        const PinCredential hashed = hashPin(pinEdit->text());
        pinEdit->clear();
        confirmEdit->clear();
        if (hashed.isConfigured()) {
            m_rolePins.insert(role, hashed);
            updatePinRow(role);
        }
    }
}

} // namespace fhmi
