#include "designer/test_sequence_page.h"

#include "core/project_logic.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Navigation/SegmentedWidget.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>

#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtGui/QColor>
#include <QtWidgets/QAbstractSpinBox>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <utility>

namespace fhmi {
namespace {

QString nextUniqueId(const QString &prefix, const QSet<QString> &used)
{
    for (int i = 1; i < 10000; ++i) {
        const QString candidate = QStringLiteral("%1_%2").arg(prefix).arg(i);
        if (!used.contains(candidate))
            return candidate;
    }
    return prefix + QStringLiteral("_new");
}

QSet<QString> collectStepIds(const TestSequenceDef &seq)
{
    QSet<QString> ids;
    for (const TestStepDef &s : seq.steps)
        ids.insert(s.id);
    for (const TestStepDef &s : seq.cleanupSteps)
        ids.insert(s.id);
    return ids;
}

QString stepKindLabel(TestStepKind kind)
{
    switch (kind) {
    case TestStepKind::WritePoint: return QCoreApplication::translate("fhmi", "设值回读");
    case TestStepKind::WaitCondition: return QCoreApplication::translate("fhmi", "条件等待");
    case TestStepKind::CheckRange: return QCoreApplication::translate("fhmi", "上下限判定");
    case TestStepKind::Delay: return QCoreApplication::translate("fhmi", "稳态延时");
    case TestStepKind::CaptureVision: return QCoreApplication::translate("fhmi", "视觉抓拍");
    case TestStepKind::CheckExpression: return QCoreApplication::translate("fhmi", "表达式判定");
    }
    return QCoreApplication::translate("fhmi", "上下限判定");
}

QString stepTargetSummary(const TestStepDef &step)
{
    switch (step.kind) {
    case TestStepKind::WritePoint:
        return step.pointName.isEmpty() ? QStringLiteral("-")
                                        : QStringLiteral("%1 = %2").arg(step.pointName, step.targetValue);
    case TestStepKind::WaitCondition:
    case TestStepKind::CheckExpression:
        return step.expression.trimmed().isEmpty() ? QStringLiteral("-") : step.expression.trimmed();
    case TestStepKind::CheckRange:
        return step.pointName.isEmpty() ? QStringLiteral("-") : step.pointName;
    case TestStepKind::Delay:
        return QCoreApplication::translate("fhmi", "延时 %1 ms").arg(step.durationMs);
    case TestStepKind::CaptureVision:
        return step.visionWidgetId.trimmed().isEmpty()
                   ? QCoreApplication::translate("fhmi", "首个视觉控件")
                   : step.visionWidgetId.trimmed();
    }
    return {};
}

QString stepLimitSummary(const TestStepDef &step)
{
    switch (step.kind) {
    case TestStepKind::WritePoint:
        if (step.verifyReadback)
            return QCoreApplication::translate("fhmi", "回读 ±%1 · %2 ms").arg(step.readbackTolerance).arg(step.timeoutMs);
        return QCoreApplication::translate("fhmi", "不回读 · %1 ms").arg(step.timeoutMs);
    case TestStepKind::WaitCondition:
        return QCoreApplication::translate("fhmi", "超时 %1 ms").arg(step.timeoutMs);
    case TestStepKind::CheckRange:
    case TestStepKind::CheckExpression: {
        QStringList parts;
        if (step.hasMinLimit && step.hasMaxLimit)
            parts << QStringLiteral("[%1, %2]").arg(step.minLimit).arg(step.maxLimit);
        else if (step.hasMinLimit)
            parts << QStringLiteral(">= %1").arg(step.minLimit);
        else if (step.hasMaxLimit)
            parts << QStringLiteral("<= %1").arg(step.maxLimit);
        if (step.kind == TestStepKind::CheckRange && !step.expectedText.trimmed().isEmpty())
            parts << QStringLiteral("== %1").arg(step.expectedText.trimmed());
        if (step.settleMs > 0)
            parts << QCoreApplication::translate("fhmi", "稳态 %1 ms").arg(step.settleMs);
        return parts.isEmpty() ? QStringLiteral("-") : parts.join(QStringLiteral(" · "));
    }
    case TestStepKind::Delay:
        return QStringLiteral("%1 ms").arg(step.durationMs);
    case TestStepKind::CaptureVision:
        return step.requireLiveFrame ? QCoreApplication::translate("fhmi", "仅实时画面")
                                     : QCoreApplication::translate("fhmi", "允许静态/模拟帧");
    }
    return {};
}

} // namespace

TestSequencePage::TestSequencePage(ProjectEdits edits, QWidget *parent)
    : QWidget(parent), m_edits(std::move(edits))
{
    setObjectName(QStringLiteral("testSequencePage"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(8);

    auto *mainSplit = new QSplitter(Qt::Horizontal, this);
    mainSplit->setChildrenCollapsible(false);

    // -------------------------------------------------------------------------
    // Left column: Sequence list + toolbar + compact settings card
    // -------------------------------------------------------------------------
    auto *leftPanel = new QWidget(mainSplit);
    leftPanel->setMinimumWidth(250);
    auto *leftLayout = new QVBoxLayout(leftPanel);
    leftLayout->setContentsMargins(0, 0, 6, 0);
    leftLayout->setSpacing(8);

    leftLayout->addWidget(new FluentQt::StrongBodyLabel(tr("测试序列"), leftPanel));

    auto *seqToolbar = new QHBoxLayout;
    seqToolbar->setSpacing(4);
    m_addSeqBtn = new FluentQt::PushButton(tr("新建"), leftPanel);
    m_addSeqBtn->setObjectName(QStringLiteral("addTestSequence"));
    m_cloneSeqBtn = new FluentQt::PushButton(tr("复制"), leftPanel);
    m_cloneSeqBtn->setObjectName(QStringLiteral("cloneTestSequence"));
    m_removeSeqBtn = new FluentQt::PushButton(tr("删除"), leftPanel);
    m_removeSeqBtn->setObjectName(QStringLiteral("removeTestSequence"));
    seqToolbar->addWidget(m_addSeqBtn);
    seqToolbar->addWidget(m_cloneSeqBtn);
    seqToolbar->addWidget(m_removeSeqBtn);
    leftLayout->addLayout(seqToolbar);

    auto *seqOrderBar = new QHBoxLayout;
    seqOrderBar->setSpacing(4);
    m_moveSeqUpBtn = new FluentQt::PushButton(tr("上移"), leftPanel);
    m_moveSeqUpBtn->setObjectName(QStringLiteral("moveTestSequenceUp"));
    m_moveSeqDownBtn = new FluentQt::PushButton(tr("下移"), leftPanel);
    m_moveSeqDownBtn->setObjectName(QStringLiteral("moveTestSequenceDown"));
    seqOrderBar->addWidget(m_moveSeqUpBtn);
    seqOrderBar->addWidget(m_moveSeqDownBtn);
    seqOrderBar->addStretch();
    leftLayout->addLayout(seqOrderBar);

    m_sequenceList = new FluentQt::ListWidget(leftPanel);
    m_sequenceList->setObjectName(QStringLiteral("testSequenceList"));
    m_sequenceList->setMinimumHeight(130);
    leftLayout->addWidget(m_sequenceList, 1);

    auto *settingsScroll = new FluentQt::ScrollArea(leftPanel);
    settingsScroll->enableTransparentBackground();
    settingsScroll->setFrameShape(QFrame::NoFrame);
    settingsScroll->setWidgetResizable(true);
    m_seqSettingsPanel = new QWidget(settingsScroll);
    settingsScroll->setWidget(m_seqSettingsPanel);

    auto *settingsLayout = new QVBoxLayout(m_seqSettingsPanel);
    settingsLayout->setContentsMargins(2, 4, 2, 4);
    settingsLayout->setSpacing(6);
    settingsLayout->addWidget(new FluentQt::StrongBodyLabel(tr("序列设置"), m_seqSettingsPanel));

    auto *seqForm = new QFormLayout;
    seqForm->setContentsMargins(0, 0, 0, 0);
    seqForm->setSpacing(6);
    m_seqName = new FluentQt::LineEdit(m_seqSettingsPanel);
    m_seqName->setObjectName(QStringLiteral("testSequenceName"));
    m_seqName->setPlaceholderText(tr("输入测试序列名称"));
    m_seqDesc = new FluentQt::LineEdit(m_seqSettingsPanel);
    m_seqDesc->setObjectName(QStringLiteral("testSequenceDescription"));
    m_seqDesc->setPlaceholderText(tr("序列用途说明（可选）"));
    m_snPattern = new FluentQt::LineEdit(m_seqSettingsPanel);
    m_snPattern->setObjectName(QStringLiteral("testSequenceSnPattern"));
    m_snPattern->setPlaceholderText(QStringLiteral("^SN-[0-9A-Z-]{4,32}$"));
    seqForm->addRow(tr("名称"), m_seqName);
    seqForm->addRow(tr("描述"), m_seqDesc);
    seqForm->addRow(tr("SN 正则"), m_snPattern);
    settingsLayout->addLayout(seqForm);

    m_requireSn = new FluentQt::CheckBox(tr("要求扫码输入 SN"), m_seqSettingsPanel);
    m_requireSn->setObjectName(QStringLiteral("testSequenceRequireSn"));
    m_stopOnFail = new FluentQt::CheckBox(tr("首步失败即停"), m_seqSettingsPanel);
    m_stopOnFail->setObjectName(QStringLiteral("testSequenceStopOnFail"));
    m_triggerFault = new FluentQt::CheckBox(tr("失败自动触发故障录波"), m_seqSettingsPanel);
    m_triggerFault->setObjectName(QStringLiteral("testSequenceTriggerFault"));
    m_autoExport = new FluentQt::CheckBox(tr("完成后自动导出质检报告"), m_seqSettingsPanel);
    m_autoExport->setObjectName(QStringLiteral("testSequenceAutoExport"));
    settingsLayout->addWidget(m_requireSn);
    settingsLayout->addWidget(m_stopOnFail);
    settingsLayout->addWidget(m_triggerFault);
    settingsLayout->addWidget(m_autoExport);

    m_problemLabel = new FluentQt::CaptionLabel(m_seqSettingsPanel);
    m_problemLabel->setObjectName(QStringLiteral("testSequenceProblem"));
    m_problemLabel->setWordWrap(true);
    static_cast<FluentQt::CaptionLabel *>(m_problemLabel)->setTextColor(QColor(0xC42B1C), QColor(0xFF99A4));
    settingsLayout->addWidget(m_problemLabel);
    settingsLayout->addStretch();

    leftLayout->addWidget(settingsScroll, 1);
    mainSplit->addWidget(leftPanel);

    // -------------------------------------------------------------------------
    // Right column: Step list (top) + Selected step detail card (bottom)
    // -------------------------------------------------------------------------
    m_rightPanel = new QWidget(mainSplit);
    auto *rightLayout = new QVBoxLayout(m_rightPanel);
    rightLayout->setContentsMargins(6, 0, 0, 0);
    rightLayout->setSpacing(8);

    auto *rightSplit = new QSplitter(Qt::Vertical, m_rightPanel);
    rightSplit->setChildrenCollapsible(false);

    // Top: Phase tabs + step toolbar + step table
    auto *stepsContainer = new QWidget(rightSplit);
    auto *stepsLayout = new QVBoxLayout(stepsContainer);
    stepsLayout->setContentsMargins(0, 0, 0, 4);
    stepsLayout->setSpacing(8);

    auto *phaseBar = new QHBoxLayout;
    phaseBar->setSpacing(8);
    m_phaseTabs = new FluentQt::SegmentedWidget(stepsContainer);
    m_phaseTabs->setObjectName(QStringLiteral("testSequencePhaseTabs"));
    m_phaseTabs->addItem(QStringLiteral("main"), tr("主测试工步"));
    m_phaseTabs->addItem(QStringLiteral("cleanup"), tr("安全收尾清理工步 (无论成败均执行)"));
    m_phaseTabs->setCurrentItem(QStringLiteral("main"));
    phaseBar->addWidget(m_phaseTabs);
    phaseBar->addStretch();
    stepsLayout->addLayout(phaseBar);

    auto *stepActions = new QHBoxLayout;
    stepActions->setSpacing(6);
    m_addStepBtn = new FluentQt::PushButton(tr("添加工步"), stepsContainer);
    m_addStepBtn->setObjectName(QStringLiteral("addTestStep"));
    m_cloneStepBtn = new FluentQt::PushButton(tr("复制"), stepsContainer);
    m_cloneStepBtn->setObjectName(QStringLiteral("cloneTestStep"));
    m_removeStepBtn = new FluentQt::PushButton(tr("删除"), stepsContainer);
    m_removeStepBtn->setObjectName(QStringLiteral("removeTestStep"));
    m_moveStepUpBtn = new FluentQt::PushButton(tr("上移"), stepsContainer);
    m_moveStepUpBtn->setObjectName(QStringLiteral("moveTestStepUp"));
    m_moveStepDownBtn = new FluentQt::PushButton(tr("下移"), stepsContainer);
    m_moveStepDownBtn->setObjectName(QStringLiteral("moveTestStepDown"));
    stepActions->addWidget(m_addStepBtn);
    stepActions->addWidget(m_cloneStepBtn);
    stepActions->addWidget(m_removeStepBtn);
    stepActions->addWidget(m_moveStepUpBtn);
    stepActions->addWidget(m_moveStepDownBtn);
    stepActions->addStretch();
    stepsLayout->addLayout(stepActions);

    auto *table = new FluentQt::TableWidget(stepsContainer);
    m_stepTable = table;
    table->setObjectName(QStringLiteral("testStepTable"));
    configureTablePanel(table, 34);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setColumnCount(6);
    table->setHorizontalHeaderLabels(
        {tr("序号"), tr("启用"), tr("工步名称"), tr("类型"), tr("目标/条件"), tr("限制/延时")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    table->setColumnWidth(0, 54);
    table->setColumnWidth(1, 56);
    table->setColumnWidth(2, 160);
    table->setColumnWidth(3, 98);
    table->setColumnWidth(5, 165);
    stepsLayout->addWidget(table, 1);

    rightSplit->addWidget(stepsContainer);

    // Bottom: Compact Fluent detail card for selected step
    auto *detailScroll = new FluentQt::ScrollArea(rightSplit);
    detailScroll->enableTransparentBackground();
    detailScroll->setFrameShape(QFrame::NoFrame);
    detailScroll->setWidgetResizable(true);
    m_stepDetailPanel = new QWidget(detailScroll);
    m_stepDetailPanel->setObjectName(QStringLiteral("testStepDetailPanel"));
    detailScroll->setWidget(m_stepDetailPanel);

    auto *detailLayout = new QVBoxLayout(m_stepDetailPanel);
    detailLayout->setContentsMargins(4, 6, 4, 6);
    detailLayout->setSpacing(8);
    detailLayout->addWidget(new FluentQt::StrongBodyLabel(tr("工步参数配置"), m_stepDetailPanel));

    m_stepForm = new QFormLayout;
    m_stepForm->setContentsMargins(0, 0, 0, 0);
    m_stepForm->setSpacing(8);
    m_stepForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    // Common fields
    m_stepName = new FluentQt::LineEdit(m_stepDetailPanel);
    m_stepName->setObjectName(QStringLiteral("testStepName"));
    m_stepName->setPlaceholderText(tr("输入工步名称"));

    m_stepKind = new FluentQt::ComboBox(m_stepDetailPanel);
    m_stepKind->setObjectName(QStringLiteral("testStepKind"));
    for (const TestStepKind kind : {TestStepKind::WritePoint, TestStepKind::WaitCondition, TestStepKind::CheckRange,
                                    TestStepKind::Delay, TestStepKind::CaptureVision, TestStepKind::CheckExpression}) {
        m_stepKind->addItem(stepKindLabel(kind), {}, testStepKindToId(kind));
    }

    m_stepEnabled = new FluentQt::CheckBox(tr("启用此工步"), m_stepDetailPanel);
    m_stepEnabled->setObjectName(QStringLiteral("testStepEnabled"));

    m_retryCount = new FluentQt::SpinBox(m_stepDetailPanel);
    m_retryCount->setObjectName(QStringLiteral("testStepRetryCount"));
    m_retryCount->setRange(0, 20);
    m_retryCount->setKeyboardTracking(false);

    m_retryDelayMs = new FluentQt::SpinBox(m_stepDetailPanel);
    m_retryDelayMs->setObjectName(QStringLiteral("testStepRetryDelayMs"));
    m_retryDelayMs->setRange(0, 60000);
    m_retryDelayMs->setSingleStep(50);
    m_retryDelayMs->setSuffix(QStringLiteral(" ms"));
    m_retryDelayMs->setKeyboardTracking(false);

    m_continueOnFail = new FluentQt::CheckBox(tr("失败后继续执行"), m_stepDetailPanel);
    m_continueOnFail->setObjectName(QStringLiteral("testStepContinueOnFail"));

    // WritePoint & CheckRange point selector
    m_pointRow = new QWidget(m_stepDetailPanel);
    m_pointRow->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    auto *pointRowLayout = new QHBoxLayout(m_pointRow);
    pointRowLayout->setContentsMargins(0, 0, 0, 0);
    pointRowLayout->setSpacing(6);
    m_pointCombo = new FluentQt::ComboBox(m_pointRow);
    m_pointCombo->setObjectName(QStringLiteral("testStepPoint"));
    m_jumpPointBtn = new FluentQt::PushButton(tr("查看数据点"), m_pointRow);
    m_jumpPointBtn->setObjectName(QStringLiteral("testStepJumpPoint"));
    pointRowLayout->addWidget(m_pointCombo, 1);
    pointRowLayout->addWidget(m_jumpPointBtn);

    m_targetValue = new FluentQt::LineEdit(m_stepDetailPanel);
    m_targetValue->setObjectName(QStringLiteral("testStepTargetValue"));
    m_targetValue->setPlaceholderText(tr("例如 120.0 或 true"));

    m_verifyReadback = new FluentQt::CheckBox(tr("回读校验"), m_stepDetailPanel);
    m_verifyReadback->setObjectName(QStringLiteral("testStepVerifyReadback"));

    m_readbackTol = new FluentQt::DoubleSpinBox(m_stepDetailPanel);
    m_readbackTol->setObjectName(QStringLiteral("testStepReadbackTolerance"));
    m_readbackTol->setRange(0.0, 1e9);
    m_readbackTol->setDecimals(4);
    m_readbackTol->setSingleStep(0.01);
    m_readbackTol->setKeyboardTracking(false);

    // WaitCondition & CheckExpression
    m_expressionLabel = new FluentQt::BodyLabel(tr("判定表达式"), m_stepDetailPanel);
    m_expression = new FluentQt::LineEdit(m_stepDetailPanel);
    m_expression->setObjectName(QStringLiteral("testStepExpression"));
    m_expression->setPlaceholderText(tr("使用 T[\"点名\"] 引用数据点，如 T[\"bus_voltage_v\"] >= 22.0 and T[\"bus_voltage_v\"] <= 26.0"));

    m_timeoutMs = new FluentQt::SpinBox(m_stepDetailPanel);
    m_timeoutMs->setObjectName(QStringLiteral("testStepTimeoutMs"));
    m_timeoutMs->setRange(50, 600000);
    m_timeoutMs->setSingleStep(100);
    m_timeoutMs->setSuffix(QStringLiteral(" ms"));
    m_timeoutMs->setKeyboardTracking(false);

    // CheckRange & CheckExpression settle/limits
    m_settleMs = new FluentQt::SpinBox(m_stepDetailPanel);
    m_settleMs->setObjectName(QStringLiteral("testStepSettleMs"));
    m_settleMs->setRange(0, 600000);
    m_settleMs->setSingleStep(50);
    m_settleMs->setSuffix(QStringLiteral(" ms"));
    m_settleMs->setKeyboardTracking(false);

    m_minLimitRow = new QWidget(m_stepDetailPanel);
    m_minLimitRow->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    auto *minLayout = new QHBoxLayout(m_minLimitRow);
    minLayout->setContentsMargins(0, 0, 0, 0);
    minLayout->setSpacing(8);
    m_hasMinLimit = new FluentQt::CheckBox(tr("启用下限"), m_minLimitRow);
    m_hasMinLimit->setObjectName(QStringLiteral("testStepHasMinLimit"));
    m_minLimit = new FluentQt::DoubleSpinBox(m_minLimitRow);
    m_minLimit->setObjectName(QStringLiteral("testStepMinLimit"));
    m_minLimit->setRange(-1e9, 1e9);
    m_minLimit->setDecimals(4);
    m_minLimit->setKeyboardTracking(false);
    minLayout->addWidget(m_hasMinLimit);
    minLayout->addWidget(m_minLimit, 1);

    m_maxLimitRow = new QWidget(m_stepDetailPanel);
    m_maxLimitRow->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    auto *maxLayout = new QHBoxLayout(m_maxLimitRow);
    maxLayout->setContentsMargins(0, 0, 0, 0);
    maxLayout->setSpacing(8);
    m_hasMaxLimit = new FluentQt::CheckBox(tr("启用上限"), m_maxLimitRow);
    m_hasMaxLimit->setObjectName(QStringLiteral("testStepHasMaxLimit"));
    m_maxLimit = new FluentQt::DoubleSpinBox(m_maxLimitRow);
    m_maxLimit->setObjectName(QStringLiteral("testStepMaxLimit"));
    m_maxLimit->setRange(-1e9, 1e9);
    m_maxLimit->setDecimals(4);
    m_maxLimit->setKeyboardTracking(false);
    maxLayout->addWidget(m_hasMaxLimit);
    maxLayout->addWidget(m_maxLimit, 1);

    m_expectedText = new FluentQt::LineEdit(m_stepDetailPanel);
    m_expectedText->setObjectName(QStringLiteral("testStepExpectedText"));
    m_expectedText->setPlaceholderText(tr("可选，如 PASS 或 ON"));

    // Delay
    m_durationMs = new FluentQt::SpinBox(m_stepDetailPanel);
    m_durationMs->setObjectName(QStringLiteral("testStepDurationMs"));
    m_durationMs->setRange(1, 600000);
    m_durationMs->setSingleStep(100);
    m_durationMs->setSuffix(QStringLiteral(" ms"));
    m_durationMs->setKeyboardTracking(false);

    // CaptureVision
    m_visionRow = new QWidget(m_stepDetailPanel);
    m_visionRow->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    auto *visionRowLayout = new QHBoxLayout(m_visionRow);
    visionRowLayout->setContentsMargins(0, 0, 0, 0);
    visionRowLayout->setSpacing(6);
    m_visionCombo = new FluentQt::ComboBox(m_visionRow);
    m_visionCombo->setObjectName(QStringLiteral("testStepVisionWidget"));
    m_jumpVisionBtn = new FluentQt::PushButton(tr("定位控件"), m_visionRow);
    m_jumpVisionBtn->setObjectName(QStringLiteral("testStepJumpVision"));
    visionRowLayout->addWidget(m_visionCombo, 1);
    visionRowLayout->addWidget(m_jumpVisionBtn);

    m_requireLiveFrame = new FluentQt::CheckBox(tr("仅接受实时画面"), m_stepDetailPanel);
    m_requireLiveFrame->setObjectName(QStringLiteral("testStepRequireLiveFrame"));

    m_stepForm->addRow(tr("工步名称"), m_stepName);
    m_stepForm->addRow(tr("工步类型"), m_stepKind);
    m_stepForm->addRow(tr("启用"), m_stepEnabled);
    m_stepForm->addRow(tr("数据点"), m_pointRow);
    m_stepForm->addRow(tr("目标值"), m_targetValue);
    m_stepForm->addRow(tr("回读校验"), m_verifyReadback);
    m_stepForm->addRow(tr("回读容差"), m_readbackTol);
    m_stepForm->addRow(m_expressionLabel, m_expression);
    m_stepForm->addRow(tr("超时(ms)"), m_timeoutMs);
    m_stepForm->addRow(tr("稳定等待(ms)"), m_settleMs);
    m_stepForm->addRow(tr("下限值"), m_minLimitRow);
    m_stepForm->addRow(tr("上限值"), m_maxLimitRow);
    m_stepForm->addRow(tr("期望文本/状态(可选)"), m_expectedText);
    m_stepForm->addRow(tr("保持时长(ms)"), m_durationMs);
    m_stepForm->addRow(tr("视觉控件"), m_visionRow);
    m_stepForm->addRow(tr("画面要求"), m_requireLiveFrame);
    m_stepForm->addRow(tr("重试次数"), m_retryCount);
    m_stepForm->addRow(tr("重试间隔(ms)"), m_retryDelayMs);
    m_stepForm->addRow(tr("异常处理"), m_continueOnFail);

    detailLayout->addLayout(m_stepForm);
    detailLayout->addStretch();

    rightSplit->addWidget(detailScroll);
    rightSplit->setSizes({280, 320});
    rightLayout->addWidget(rightSplit, 1);

    mainSplit->addWidget(m_rightPanel);
    mainSplit->setSizes({270, 750});
    root->addWidget(mainSplit, 1);

    // -------------------------------------------------------------------------
    // Signal connections
    // -------------------------------------------------------------------------
    connect(m_addSeqBtn, &QPushButton::clicked, this, &TestSequencePage::addSequence);
    connect(m_cloneSeqBtn, &QPushButton::clicked, this, &TestSequencePage::cloneSequence);
    connect(m_removeSeqBtn, &QPushButton::clicked, this, &TestSequencePage::removeSequence);
    connect(m_moveSeqUpBtn, &QPushButton::clicked, this, [this] { moveSequence(-1); });
    connect(m_moveSeqDownBtn, &QPushButton::clicked, this, [this] { moveSequence(1); });

    connect(m_sequenceList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (m_loading)
            return;
        auto *item = m_sequenceList->item(row);
        m_selectedSeqId = item ? item->data(Qt::UserRole).toString() : QString();
        m_selectedStepId.clear();
        loadSequenceDetails();
        reloadStepTable();
    });

    connect(m_seqName, &QLineEdit::textChanged, this, [this](const QString &v) {
        mutateCurrentSequence([&](TestSequenceDef &s) { s.name = v; },
                              QStringLiteral("seq/%1/name").arg(m_selectedSeqId));
    });
    connect(m_seqDesc, &QLineEdit::textChanged, this, [this](const QString &v) {
        mutateCurrentSequence([&](TestSequenceDef &s) { s.description = v; },
                              QStringLiteral("seq/%1/desc").arg(m_selectedSeqId));
    });
    connect(m_requireSn, &QCheckBox::toggled, this, [this](bool on) {
        m_snPattern->setEnabled(on);
        mutateCurrentSequence([&](TestSequenceDef &s) { s.requireSerialNumber = on; });
    });
    connect(m_snPattern, &QLineEdit::textChanged, this, [this](const QString &v) {
        mutateCurrentSequence([&](TestSequenceDef &s) { s.serialPattern = v; },
                              QStringLiteral("seq/%1/snPattern").arg(m_selectedSeqId));
    });
    connect(m_stopOnFail, &QCheckBox::toggled, this, [this](bool on) {
        mutateCurrentSequence([&](TestSequenceDef &s) { s.stopOnFirstFail = on; });
    });
    connect(m_triggerFault, &QCheckBox::toggled, this, [this](bool on) {
        mutateCurrentSequence([&](TestSequenceDef &s) { s.triggerFaultRecorderOnFail = on; });
    });
    connect(m_autoExport, &QCheckBox::toggled, this, [this](bool on) {
        mutateCurrentSequence([&](TestSequenceDef &s) { s.autoExportReport = on; });
    });

    connect(m_phaseTabs, &FluentQt::SegmentedWidget::currentItemChanged, this, [this](const QString &key) {
        if (m_loading)
            return;
        m_editingCleanup = (key == QLatin1String("cleanup"));
        m_selectedStepId.clear();
        reloadStepTable();
    });

    connect(m_addStepBtn, &QPushButton::clicked, this, &TestSequencePage::addStep);
    connect(m_cloneStepBtn, &QPushButton::clicked, this, &TestSequencePage::cloneStep);
    connect(m_removeStepBtn, &QPushButton::clicked, this, &TestSequencePage::removeStep);
    connect(m_moveStepUpBtn, &QPushButton::clicked, this, [this] { moveStep(-1); });
    connect(m_moveStepDownBtn, &QPushButton::clicked, this, [this] { moveStep(1); });

    connect(m_stepTable, &QTableWidget::itemSelectionChanged, this, [this] {
        if (m_loading)
            return;
        const int row = m_stepTable->currentRow();
        const auto *item = row >= 0 ? m_stepTable->item(row, 0) : nullptr;
        m_selectedStepId = item ? item->data(Qt::UserRole).toString() : QString();
        loadStepDetails();
    });

    connect(m_stepName, &QLineEdit::textChanged, this, [this](const QString &v) {
        mutateCurrentStep([&](TestStepDef &s) { s.name = v; },
                          QStringLiteral("step/%1/name").arg(m_selectedStepId));
    });
    connect(m_stepKind, &FluentQt::ComboBox::currentIndexChanged, this, [this] {
        const auto parsed = testStepKindFromId(selectedValue(m_stepKind));
        if (!parsed)
            return;
        updateStepFieldVisibility(*parsed);
        mutateCurrentStep([&](TestStepDef &s) { s.kind = *parsed; });
    });
    connect(m_stepEnabled, &QCheckBox::toggled, this, [this](bool on) {
        mutateCurrentStep([&](TestStepDef &s) { s.enabled = on; });
    });
    connect(m_retryCount, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v) {
        mutateCurrentStep([&](TestStepDef &s) { s.retryCount = v; },
                          QStringLiteral("step/%1/retryCount").arg(m_selectedStepId));
    });
    connect(m_retryDelayMs, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v) {
        mutateCurrentStep([&](TestStepDef &s) { s.retryDelayMs = v; },
                          QStringLiteral("step/%1/retryDelayMs").arg(m_selectedStepId));
    });
    connect(m_continueOnFail, &QCheckBox::toggled, this, [this](bool on) {
        mutateCurrentStep([&](TestStepDef &s) { s.continueOnFail = on; });
    });

    connect(m_pointCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this] {
        const QString pt = selectedValue(m_pointCombo);
        m_jumpPointBtn->setEnabled(!pt.isEmpty());
        mutateCurrentStep([&](TestStepDef &s) { s.pointName = pt; });
    });
    connect(m_jumpPointBtn, &QPushButton::clicked, this, [this] {
        const QString pt = selectedValue(m_pointCombo);
        if (!pt.isEmpty())
            emit pointRequested(pt);
    });
    connect(m_targetValue, &QLineEdit::textChanged, this, [this](const QString &v) {
        mutateCurrentStep([&](TestStepDef &s) { s.targetValue = v; },
                          QStringLiteral("step/%1/targetValue").arg(m_selectedStepId));
    });
    connect(m_verifyReadback, &QCheckBox::toggled, this, [this](bool on) {
        m_readbackTol->setEnabled(on);
        mutateCurrentStep([&](TestStepDef &s) { s.verifyReadback = on; });
    });
    connect(m_readbackTol, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double v) {
        mutateCurrentStep([&](TestStepDef &s) { s.readbackTolerance = v; },
                          QStringLiteral("step/%1/readbackTol").arg(m_selectedStepId));
    });

    connect(m_expression, &QLineEdit::textChanged, this, [this](const QString &v) {
        mutateCurrentStep([&](TestStepDef &s) { s.expression = v; },
                          QStringLiteral("step/%1/expression").arg(m_selectedStepId));
    });
    connect(m_timeoutMs, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v) {
        mutateCurrentStep([&](TestStepDef &s) { s.timeoutMs = v; },
                          QStringLiteral("step/%1/timeoutMs").arg(m_selectedStepId));
    });

    connect(m_settleMs, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v) {
        mutateCurrentStep([&](TestStepDef &s) { s.settleMs = v; },
                          QStringLiteral("step/%1/settleMs").arg(m_selectedStepId));
    });
    connect(m_hasMinLimit, &QCheckBox::toggled, this, [this](bool on) {
        m_minLimit->setEnabled(on);
        mutateCurrentStep([&](TestStepDef &s) { s.hasMinLimit = on; });
    });
    connect(m_minLimit, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double v) {
        mutateCurrentStep([&](TestStepDef &s) { s.minLimit = v; },
                          QStringLiteral("step/%1/minLimit").arg(m_selectedStepId));
    });
    connect(m_hasMaxLimit, &QCheckBox::toggled, this, [this](bool on) {
        m_maxLimit->setEnabled(on);
        mutateCurrentStep([&](TestStepDef &s) { s.hasMaxLimit = on; });
    });
    connect(m_maxLimit, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double v) {
        mutateCurrentStep([&](TestStepDef &s) { s.maxLimit = v; },
                          QStringLiteral("step/%1/maxLimit").arg(m_selectedStepId));
    });
    connect(m_expectedText, &QLineEdit::textChanged, this, [this](const QString &v) {
        mutateCurrentStep([&](TestStepDef &s) { s.expectedText = v; },
                          QStringLiteral("step/%1/expectedText").arg(m_selectedStepId));
    });

    connect(m_durationMs, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v) {
        mutateCurrentStep([&](TestStepDef &s) { s.durationMs = v; },
                          QStringLiteral("step/%1/durationMs").arg(m_selectedStepId));
    });

    connect(m_visionCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this] {
        const QString wid = selectedValue(m_visionCombo);
        m_jumpVisionBtn->setEnabled(!wid.isEmpty());
        mutateCurrentStep([&](TestStepDef &s) { s.visionWidgetId = wid; });
    });
    connect(m_jumpVisionBtn, &QPushButton::clicked, this, [this] {
        const QString wid = selectedValue(m_visionCombo);
        if (!wid.isEmpty())
            emit widgetRequested(wid);
    });
    connect(m_requireLiveFrame, &QCheckBox::toggled, this, [this](bool on) {
        mutateCurrentStep([&](TestStepDef &s) { s.requireLiveFrame = on; });
    });

    loadSequenceDetails();
    reloadStepTable();
}

void TestSequencePage::refresh(const Project &project, const QList<ProjectIssue> &issues)
{
    QHash<QString, QStringList> newProblems;
    for (const ProjectIssue &issue : issues) {
        if (issue.ownerKind == ProjectOwnerKind::TestSequence)
            newProblems[issue.ownerKey] << issue.message;
    }
    const bool changed = !m_initialized ||
                         project.logic.value(QStringLiteral("testSequences")) !=
                             m_view.logic.value(QStringLiteral("testSequences")) ||
                         project.logic.value(QStringLiteral("points")) != m_view.logic.value(QStringLiteral("points")) ||
                         project.widgets != m_view.widgets || newProblems != m_problems;
    m_view = project;
    m_problems = std::move(newProblems);
    m_initialized = true;
    if (!changed)
        return;

    m_sequences = testSequencesFromLogic(m_view.logic);
    reloadSequenceList();
    loadSequenceDetails();
    reloadStepTable();
}

void TestSequencePage::selectSequence(const QString &sequenceId)
{
    if (sequenceId.isEmpty())
        return;
    for (int i = 0; i < m_sequenceList->count(); ++i) {
        auto *item = m_sequenceList->item(i);
        if (item && item->data(Qt::UserRole).toString() == sequenceId) {
            m_sequenceList->setCurrentRow(i);
            return;
        }
    }
}

void TestSequencePage::commitPendingField()
{
    QWidget *focus = QApplication::focusWidget();
    if (!focus || !isAncestorOf(focus))
        return;
    if (auto *spin = qobject_cast<QAbstractSpinBox *>(focus)) {
        spin->interpretText();
        return;
    }
    if (auto *parentSpin = qobject_cast<QAbstractSpinBox *>(focus->parentWidget())) {
        parentSpin->interpretText();
        return;
    }
    if (auto *field = qobject_cast<QLineEdit *>(focus))
        emit field->editingFinished();
}

int TestSequencePage::currentSequenceIndex(const QList<TestSequenceDef> &sequences) const
{
    for (int i = 0; i < sequences.size(); ++i) {
        if (sequences.at(i).id == m_selectedSeqId)
            return i;
    }
    return -1;
}

QList<TestStepDef> &TestSequencePage::activeStepList(TestSequenceDef &seq) const
{
    return m_editingCleanup ? seq.cleanupSteps : seq.steps;
}

const QList<TestStepDef> &TestSequencePage::activeStepList(const TestSequenceDef &seq) const
{
    return m_editingCleanup ? seq.cleanupSteps : seq.steps;
}

void TestSequencePage::mutateSequences(const std::function<void(QList<TestSequenceDef> &)> &fn, const QString &mergeKey)
{
    if (m_loading)
        return;
    m_edits.apply(
        [&](Project &project) {
            const QJsonValue existingVal = project.logic.value(QStringLiteral("testSequences"));
            QList<QPair<int, QJsonValue>> unparsableEntries;
            QList<TestSequenceDef> seqs;
            if (existingVal.isArray()) {
                const QJsonArray arr = existingVal.toArray();
                seqs.reserve(arr.size());
                for (int i = 0; i < arr.size(); ++i) {
                    const QJsonValue entry = arr.at(i);
                    if (entry.isObject()) {
                        if (const auto parsed = TestSequenceDef::fromJson(entry.toObject())) {
                            seqs.append(*parsed);
                            continue;
                        }
                    }
                    unparsableEntries.append({i, entry});
                }
            }
            fn(seqs);
            if (unparsableEntries.isEmpty()) {
                if (!existingVal.isUndefined() && !existingVal.isNull() && !existingVal.isArray() && seqs.isEmpty())
                    return;
                setTestSequencesInLogic(project.logic, seqs);
                return;
            }
            QJsonArray out;
            int parsedIdx = 0;
            int unparsableIdx = 0;
            while (parsedIdx < seqs.size() || unparsableIdx < unparsableEntries.size()) {
                if (unparsableIdx < unparsableEntries.size() &&
                    (parsedIdx >= seqs.size() || out.size() >= unparsableEntries.at(unparsableIdx).first)) {
                    out.append(unparsableEntries.at(unparsableIdx).second);
                    ++unparsableIdx;
                } else {
                    out.append(seqs.at(parsedIdx).toJson());
                    ++parsedIdx;
                }
            }
            project.logic.insert(QStringLiteral("testSequences"), out);
        },
        mergeKey);
}

void TestSequencePage::mutateCurrentSequence(const std::function<void(TestSequenceDef &)> &fn, const QString &mergeKey)
{
    if (m_loading || m_selectedSeqId.isEmpty())
        return;
    const QString targetId = m_selectedSeqId;
    mutateSequences(
        [&](QList<TestSequenceDef> &seqs) {
            for (TestSequenceDef &seq : seqs) {
                if (seq.id == targetId) {
                    fn(seq);
                    break;
                }
            }
        },
        mergeKey);
}

void TestSequencePage::mutateCurrentStep(const std::function<void(TestStepDef &)> &fn, const QString &mergeKey)
{
    if (m_loading || m_selectedSeqId.isEmpty() || m_selectedStepId.isEmpty())
        return;
    const QString targetStepId = m_selectedStepId;
    const bool cleanup = m_editingCleanup;
    mutateCurrentSequence(
        [&](TestSequenceDef &seq) {
            auto &list = cleanup ? seq.cleanupSteps : seq.steps;
            for (TestStepDef &step : list) {
                if (step.id == targetStepId) {
                    fn(step);
                    break;
                }
            }
        },
        mergeKey);
}

void TestSequencePage::reloadSequenceList()
{
    QScopedValueRollback guard(m_loading, true);
    int selectedRow = -1;
    for (int i = 0; i < m_sequences.size(); ++i) {
        const TestSequenceDef &seq = m_sequences.at(i);
        const QString title = seq.name.trimmed().isEmpty() ? seq.id : seq.name.trimmed();
        const QString text = tr("%1 (%2+%3 步)").arg(title).arg(seq.steps.size()).arg(seq.cleanupSteps.size());
        QListWidgetItem *item = m_sequenceList->item(i);
        if (!item) {
            item = new QListWidgetItem;
            m_sequenceList->addItem(item);
        }
        item->setText(text);
        item->setData(Qt::UserRole, seq.id);
        if (seq.id == m_selectedSeqId)
            selectedRow = i;
    }
    while (m_sequenceList->count() > m_sequences.size())
        delete m_sequenceList->takeItem(m_sequenceList->count() - 1);

    if (selectedRow < 0 && !m_sequences.isEmpty()) {
        selectedRow = 0;
        m_selectedSeqId = m_sequences.first().id;
    } else if (m_sequences.isEmpty()) {
        m_selectedSeqId.clear();
    }
    m_sequenceList->setCurrentRow(selectedRow);

    const bool hasSeq = selectedRow >= 0;
    m_cloneSeqBtn->setEnabled(hasSeq);
    m_removeSeqBtn->setEnabled(hasSeq);
    m_moveSeqUpBtn->setEnabled(selectedRow > 0);
    m_moveSeqDownBtn->setEnabled(hasSeq && selectedRow + 1 < m_sequences.size());
}

void TestSequencePage::loadSequenceDetails()
{
    QScopedValueRollback guard(m_loading, true);
    const int idx = currentSequenceIndex(m_sequences);
    const bool hasSeq = idx >= 0;
    m_seqSettingsPanel->setEnabled(hasSeq);
    m_rightPanel->setEnabled(hasSeq);
    m_cloneSeqBtn->setEnabled(hasSeq);
    m_removeSeqBtn->setEnabled(hasSeq);
    m_moveSeqUpBtn->setEnabled(idx > 0);
    m_moveSeqDownBtn->setEnabled(hasSeq && idx + 1 < m_sequences.size());

    if (!hasSeq) {
        m_seqName->clear();
        m_seqDesc->clear();
        m_snPattern->clear();
        m_requireSn->setChecked(true);
        m_stopOnFail->setChecked(true);
        m_triggerFault->setChecked(true);
        m_autoExport->setChecked(true);
        m_problemLabel->clear();
        return;
    }

    const TestSequenceDef &seq = m_sequences.at(idx);
    if (!m_seqName->hasFocus() || m_seqName->text() != seq.name)
        m_seqName->setText(seq.name);
    if (!m_seqDesc->hasFocus() || m_seqDesc->text() != seq.description)
        m_seqDesc->setText(seq.description);
    m_requireSn->setChecked(seq.requireSerialNumber);
    m_snPattern->setEnabled(seq.requireSerialNumber);
    if (!m_snPattern->hasFocus() || m_snPattern->text() != seq.serialPattern)
        m_snPattern->setText(seq.serialPattern);
    m_stopOnFail->setChecked(seq.stopOnFirstFail);
    m_triggerFault->setChecked(seq.triggerFaultRecorderOnFail);
    m_autoExport->setChecked(seq.autoExportReport);

    QStringList errs = m_problems.value(seq.id);
    if (errs.isEmpty()) {
        const QString globalErr = testSequencesProblem(m_view.logic);
        if (!globalErr.isEmpty())
            errs << globalErr;
    }
    const QStringList widgetErrs = testSequenceWidgetIssues(m_view.logic, m_view.widgets);
    for (const QString &wErr : widgetErrs) {
        if (!errs.contains(wErr))
            errs << wErr;
    }
    m_problemLabel->setText(errs.join(QLatin1Char('\n')));
    m_problemLabel->setVisible(!errs.isEmpty());
}

void TestSequencePage::reloadStepTable()
{
    {
        QScopedValueRollback guard(m_loading, true);
        const int seqIdx = currentSequenceIndex(m_sequences);
        if (seqIdx < 0) {
            m_stepTable->setRowCount(0);
            m_selectedStepId.clear();
            m_addStepBtn->setEnabled(false);
            m_cloneStepBtn->setEnabled(false);
            m_removeStepBtn->setEnabled(false);
            m_moveStepUpBtn->setEnabled(false);
            m_moveStepDownBtn->setEnabled(false);
        } else {
            const auto &steps = activeStepList(m_sequences.at(seqIdx));
            int selectedRow = -1;
            m_stepTable->setRowCount(int(steps.size()));
            for (int r = 0; r < steps.size(); ++r) {
                const TestStepDef &step = steps.at(r);
                const QStringList cells{
                    QString::number(r + 1),
                    step.enabled ? tr("是") : tr("否"),
                    step.name.trimmed().isEmpty() ? step.id : step.name.trimmed(),
                    stepKindLabel(step.kind),
                    stepTargetSummary(step),
                    stepLimitSummary(step),
                };
                for (int c = 0; c < cells.size(); ++c) {
                    auto *cell = m_stepTable->item(r, c);
                    if (!cell) {
                        cell = new QTableWidgetItem;
                        m_stepTable->setItem(r, c, cell);
                    }
                    cell->setText(cells.at(c));
                    if (c == 0)
                        cell->setData(Qt::UserRole, step.id);
                }
                if (step.id == m_selectedStepId)
                    selectedRow = r;
            }
            if (selectedRow < 0 && !steps.isEmpty()) {
                selectedRow = 0;
                m_selectedStepId = steps.first().id;
            } else if (steps.isEmpty()) {
                m_selectedStepId.clear();
            }
            m_stepTable->setCurrentCell(selectedRow, 0);
            m_addStepBtn->setEnabled(true);
            m_cloneStepBtn->setEnabled(selectedRow >= 0);
            m_removeStepBtn->setEnabled(selectedRow >= 0);
            m_moveStepUpBtn->setEnabled(selectedRow > 0);
            m_moveStepDownBtn->setEnabled(selectedRow >= 0 && selectedRow + 1 < steps.size());
        }
    }
    loadStepDetails();
}

void TestSequencePage::loadStepDetails()
{
    QScopedValueRollback guard(m_loading, true);
    const int seqIdx = currentSequenceIndex(m_sequences);
    const TestStepDef *found = nullptr;
    int stepIdx = -1;
    int stepCount = 0;
    if (seqIdx >= 0) {
        const auto &steps = activeStepList(m_sequences.at(seqIdx));
        stepCount = int(steps.size());
        for (int i = 0; i < steps.size(); ++i) {
            if (steps.at(i).id == m_selectedStepId) {
                found = &steps.at(i);
                stepIdx = i;
                break;
            }
        }
    }

    const bool hasStep = found != nullptr;
    m_stepDetailPanel->setEnabled(hasStep);
    m_cloneStepBtn->setEnabled(hasStep);
    m_removeStepBtn->setEnabled(hasStep);
    m_moveStepUpBtn->setEnabled(stepIdx > 0);
    m_moveStepDownBtn->setEnabled(hasStep && stepIdx + 1 < stepCount);

    if (!hasStep) {
        populatePointChoices({});
        populateVisionChoices({});
        m_stepName->clear();
        m_targetValue->clear();
        m_expression->clear();
        m_expectedText->clear();
        updateStepFieldVisibility(TestStepKind::CheckRange);
        return;
    }

    const TestStepDef &step = *found;
    if (!m_stepName->hasFocus() || m_stepName->text() != step.name)
        m_stepName->setText(step.name);
    selectValue(m_stepKind, testStepKindToId(step.kind));
    m_stepEnabled->setChecked(step.enabled);
    m_retryCount->setValue(step.retryCount);
    m_retryDelayMs->setValue(step.retryDelayMs);
    m_continueOnFail->setChecked(step.continueOnFail);

    populatePointChoices(step.pointName);
    m_jumpPointBtn->setEnabled(!step.pointName.trimmed().isEmpty());
    if (!m_targetValue->hasFocus() || m_targetValue->text() != step.targetValue)
        m_targetValue->setText(step.targetValue);
    m_verifyReadback->setChecked(step.verifyReadback);
    m_readbackTol->setEnabled(step.verifyReadback);
    m_readbackTol->setValue(step.readbackTolerance);

    if (!m_expression->hasFocus() || m_expression->text() != step.expression)
        m_expression->setText(step.expression);
    m_timeoutMs->setValue(step.timeoutMs);

    m_settleMs->setValue(step.settleMs);
    m_hasMinLimit->setChecked(step.hasMinLimit);
    m_minLimit->setEnabled(step.hasMinLimit);
    m_minLimit->setValue(step.minLimit);
    m_hasMaxLimit->setChecked(step.hasMaxLimit);
    m_maxLimit->setEnabled(step.hasMaxLimit);
    m_maxLimit->setValue(step.maxLimit);
    if (!m_expectedText->hasFocus() || m_expectedText->text() != step.expectedText)
        m_expectedText->setText(step.expectedText);

    m_durationMs->setValue(std::max(1, step.durationMs));

    populateVisionChoices(step.visionWidgetId);
    m_jumpVisionBtn->setEnabled(!step.visionWidgetId.trimmed().isEmpty());
    m_requireLiveFrame->setChecked(step.requireLiveFrame);

    updateStepFieldVisibility(step.kind);
}

void TestSequencePage::updateStepFieldVisibility(TestStepKind kind)
{
    const bool isWrite = kind == TestStepKind::WritePoint;
    const bool isWait = kind == TestStepKind::WaitCondition;
    const bool isRange = kind == TestStepKind::CheckRange;
    const bool isDelay = kind == TestStepKind::Delay;
    const bool isVision = kind == TestStepKind::CaptureVision;
    const bool isExpr = kind == TestStepKind::CheckExpression;

    m_stepForm->setRowVisible(m_pointRow, isWrite || isRange);
    m_stepForm->setRowVisible(m_targetValue, isWrite);
    m_stepForm->setRowVisible(m_verifyReadback, isWrite);
    m_stepForm->setRowVisible(m_readbackTol, isWrite);

    m_expressionLabel->setText(isWait ? tr("等待条件表达式") : tr("判定表达式"));
    m_stepForm->setRowVisible(m_expression, isWait || isExpr);
    m_stepForm->setRowVisible(m_timeoutMs, isWrite || isWait);

    m_stepForm->setRowVisible(m_settleMs, isRange || isExpr);
    m_stepForm->setRowVisible(m_minLimitRow, isRange || isExpr);
    m_stepForm->setRowVisible(m_maxLimitRow, isRange || isExpr);
    m_stepForm->setRowVisible(m_expectedText, isRange);

    m_stepForm->setRowVisible(m_durationMs, isDelay);

    m_stepForm->setRowVisible(m_visionRow, isVision);
    m_stepForm->setRowVisible(m_requireLiveFrame, isVision);
}

void TestSequencePage::populatePointChoices(const QString &currentPoint)
{
    const QSignalBlocker blocker(m_pointCombo);
    m_pointCombo->clear();
    m_pointCombo->addItem(tr("请选择数据点"), {}, QString());
    const QStringList names = dataPointNames(m_view.logic);
    for (const QString &name : names)
        m_pointCombo->addItem(name, {}, name);
    if (!currentPoint.isEmpty() && !names.contains(currentPoint))
        m_pointCombo->addItem(tr("%1（不存在）").arg(currentPoint), {}, currentPoint);
    selectValue(m_pointCombo, currentPoint);
}

void TestSequencePage::populateVisionChoices(const QString &currentWidgetId)
{
    const QSignalBlocker blocker(m_visionCombo);
    m_visionCombo->clear();
    m_visionCombo->addItem(tr("自动选择首个视觉控件"), {}, QString());
    QStringList visionIds;
    visitWidgets(m_view.widgets, [&](const QJsonObject &w) {
        if (w.value(QStringLiteral("type")).toString() == QLatin1String("VisionView")) {
            const QString id = w.value(QStringLiteral("id")).toString();
            const QString title = w.value(QStringLiteral("properties")).toObject().value(QStringLiteral("title")).toString();
            if (!id.isEmpty()) {
                visionIds.append(id);
                const QString label = title.isEmpty() ? id : QStringLiteral("%1 · %2").arg(id, title);
                m_visionCombo->addItem(label, {}, id);
            }
        }
        return true;
    });
    if (!currentWidgetId.isEmpty() && !visionIds.contains(currentWidgetId))
        m_visionCombo->addItem(tr("%1（控件不存在）").arg(currentWidgetId), {}, currentWidgetId);
    selectValue(m_visionCombo, currentWidgetId);
}

void TestSequencePage::addSequence()
{
    QString createdId;
    QString createdStepId;
    mutateSequences([&](QList<TestSequenceDef> &seqs) {
        QSet<QString> usedIds;
        for (const TestSequenceDef &s : seqs)
            usedIds.insert(s.id);
        TestSequenceDef seq;
        seq.id = nextUniqueId(QStringLiteral("seq"), usedIds);
        seq.name = tr("测试序列 %1").arg(seqs.size() + 1);
        seq.requireSerialNumber = true;
        seq.stopOnFirstFail = true;
        seq.triggerFaultRecorderOnFail = true;
        seq.autoExportReport = true;

        TestStepDef firstStep;
        firstStep.id = QStringLiteral("step_1");
        firstStep.name = tr("初始等待");
        firstStep.kind = TestStepKind::Delay;
        firstStep.durationMs = 500;
        seq.steps.append(firstStep);

        createdId = seq.id;
        createdStepId = firstStep.id;
        seqs.append(seq);
    });
    if (!createdId.isEmpty()) {
        m_selectedSeqId = createdId;
        m_selectedStepId = createdStepId;
        m_editingCleanup = false;
        m_phaseTabs->setCurrentItem(QStringLiteral("main"));
        reloadSequenceList();
        loadSequenceDetails();
        reloadStepTable();
        m_seqName->setFocus();
        m_seqName->selectAll();
    }
}

void TestSequencePage::cloneSequence()
{
    const int idx = currentSequenceIndex(m_sequences);
    if (idx < 0)
        return;
    QString createdId;
    mutateSequences([&](QList<TestSequenceDef> &seqs) {
        const int cur = currentSequenceIndex(seqs);
        if (cur < 0)
            return;
        QSet<QString> usedIds;
        for (const TestSequenceDef &s : seqs)
            usedIds.insert(s.id);
        TestSequenceDef copy = seqs.at(cur);
        copy.id = nextUniqueId(QStringLiteral("seq"), usedIds);
        copy.name = tr("%1（副本）").arg(copy.name.trimmed().isEmpty() ? copy.id : copy.name.trimmed());
        createdId = copy.id;
        seqs.insert(cur + 1, copy);
    });
    if (!createdId.isEmpty())
        selectSequence(createdId);
}

void TestSequencePage::removeSequence()
{
    const int idx = currentSequenceIndex(m_sequences);
    if (idx < 0)
        return;
    mutateSequences([&](QList<TestSequenceDef> &seqs) {
        const int cur = currentSequenceIndex(seqs);
        if (cur >= 0)
            seqs.removeAt(cur);
    });
}

void TestSequencePage::moveSequence(int delta)
{
    const int idx = currentSequenceIndex(m_sequences);
    if (idx < 0)
        return;
    const int target = idx + delta;
    if (target < 0 || target >= m_sequences.size())
        return;
    mutateSequences([&](QList<TestSequenceDef> &seqs) {
        const int cur = currentSequenceIndex(seqs);
        const int dst = cur + delta;
        if (cur >= 0 && dst >= 0 && dst < seqs.size())
            seqs.move(cur, dst);
    });
}

void TestSequencePage::addStep()
{
    if (m_selectedSeqId.isEmpty())
        return;
    QString createdStepId;
    const QString firstPoint = dataPointNames(m_view.logic).value(0);
    const bool cleanup = m_editingCleanup;
    mutateCurrentSequence([&](TestSequenceDef &seq) {
        const QSet<QString> usedIds = collectStepIds(seq);
        auto &list = cleanup ? seq.cleanupSteps : seq.steps;
        TestStepDef step;
        step.id = nextUniqueId(cleanup ? QStringLiteral("cleanup") : QStringLiteral("step"), usedIds);
        step.name = cleanup ? tr("清理工步 %1").arg(list.size() + 1) : tr("工步 %1").arg(list.size() + 1);
        if (!firstPoint.isEmpty()) {
            step.kind = cleanup ? TestStepKind::WritePoint : TestStepKind::CheckRange;
            step.pointName = firstPoint;
            if (step.kind == TestStepKind::WritePoint) {
                step.targetValue = QStringLiteral("0");
                step.verifyReadback = false;
            } else {
                step.hasMinLimit = true;
                step.minLimit = 0.0;
                step.hasMaxLimit = true;
                step.maxLimit = 100.0;
            }
        } else {
            step.kind = TestStepKind::Delay;
            step.durationMs = 500;
        }
        createdStepId = step.id;
        list.append(step);
    });
    if (!createdStepId.isEmpty()) {
        m_selectedStepId = createdStepId;
        reloadStepTable();
        m_stepName->setFocus();
        m_stepName->selectAll();
    }
}

void TestSequencePage::cloneStep()
{
    if (m_selectedSeqId.isEmpty() || m_selectedStepId.isEmpty())
        return;
    QString createdStepId;
    const QString srcId = m_selectedStepId;
    const bool cleanup = m_editingCleanup;
    mutateCurrentSequence([&](TestSequenceDef &seq) {
        const QSet<QString> usedIds = collectStepIds(seq);
        auto &list = cleanup ? seq.cleanupSteps : seq.steps;
        for (int i = 0; i < list.size(); ++i) {
            if (list.at(i).id == srcId) {
                TestStepDef copy = list.at(i);
                copy.id = nextUniqueId(cleanup ? QStringLiteral("cleanup") : QStringLiteral("step"), usedIds);
                copy.name = tr("%1（副本）").arg(copy.name.trimmed().isEmpty() ? copy.id : copy.name.trimmed());
                createdStepId = copy.id;
                list.insert(i + 1, copy);
                break;
            }
        }
    });
    if (!createdStepId.isEmpty()) {
        m_selectedStepId = createdStepId;
        reloadStepTable();
    }
}

void TestSequencePage::removeStep()
{
    if (m_selectedSeqId.isEmpty() || m_selectedStepId.isEmpty())
        return;
    const QString srcId = m_selectedStepId;
    const bool cleanup = m_editingCleanup;
    mutateCurrentSequence([&](TestSequenceDef &seq) {
        auto &list = cleanup ? seq.cleanupSteps : seq.steps;
        for (int i = 0; i < list.size(); ++i) {
            if (list.at(i).id == srcId) {
                list.removeAt(i);
                break;
            }
        }
    });
}

void TestSequencePage::moveStep(int delta)
{
    if (m_selectedSeqId.isEmpty() || m_selectedStepId.isEmpty())
        return;
    const QString srcId = m_selectedStepId;
    const bool cleanup = m_editingCleanup;
    mutateCurrentSequence([&](TestSequenceDef &seq) {
        auto &list = cleanup ? seq.cleanupSteps : seq.steps;
        for (int i = 0; i < list.size(); ++i) {
            if (list.at(i).id == srcId) {
                const int dst = i + delta;
                if (dst >= 0 && dst < list.size())
                    list.move(i, dst);
                break;
            }
        }
    });
}

} // namespace fhmi
