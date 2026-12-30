#include "runtime/test_sequencer_view.h"

#include "runtime/fault_recorder.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Color.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/StyleSheet.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/InfoBar.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ProgressBar.h>

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimeZone>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QBrush>
#include <QtGui/QDesktopServices>
#include <QtGui/QFont>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fhmi {

namespace {

QColor mutedColor()
{
    const bool dark = FluentQt::ThemeManager::instance()->effectiveTheme() == FluentQt::Theme::Dark;
    return dark ? QColor(0xA6, 0xA6, 0xA6) : QColor(0x66, 0x66, 0x66);
}

QColor stepStatusColor(TestSequencer::StepStatus status)
{
    using FluentQt::FluentSystemColor;
    switch (status) {
    case TestSequencer::StepStatus::Pass:
        return FluentQt::color(FluentSystemColor::SuccessForeground);
    case TestSequencer::StepStatus::Fail:
        return FluentQt::color(FluentSystemColor::CriticalForeground);
    case TestSequencer::StepStatus::Aborted:
        return FluentQt::color(FluentSystemColor::CautionForeground);
    case TestSequencer::StepStatus::Running:
        return FluentQt::themeColor();
    case TestSequencer::StepStatus::Pending:
    case TestSequencer::StepStatus::Skipped:
        return mutedColor();
    }
    return mutedColor();
}

QColor verdictColor(TestSequencer::Verdict verdict)
{
    using FluentQt::FluentSystemColor;
    switch (verdict) {
    case TestSequencer::Verdict::Pass:
        return FluentQt::color(FluentSystemColor::SuccessForeground);
    case TestSequencer::Verdict::Fail:
        return FluentQt::color(FluentSystemColor::CriticalForeground);
    case TestSequencer::Verdict::Aborted:
        return FluentQt::color(FluentSystemColor::CautionForeground);
    case TestSequencer::Verdict::Running:
        return FluentQt::themeColor();
    case TestSequencer::Verdict::None:
        return mutedColor();
    }
    return mutedColor();
}

QString formatDuration(qint64 ms)
{
    if (ms <= 0)
        return QStringLiteral("—");
    if (ms < 1000)
        return QStringLiteral("%1 ms").arg(ms);
    return QStringLiteral("%1 s").arg(QString::number(double(ms) / 1000.0, 'f', 2));
}

QString formatClockTime(qint64 epochMs)
{
    if (epochMs <= 0)
        return QStringLiteral("—");
    return QDateTime::fromMSecsSinceEpoch(epochMs, QTimeZone::systemTimeZone())
        .toString(QStringLiteral("MM-dd HH:mm:ss"));
}

QTableWidgetItem *makeItem(const QString &text, Qt::Alignment align = Qt::AlignLeft | Qt::AlignVCenter)
{
    auto *item = new QTableWidgetItem(text);
    item->setTextAlignment(align);
    return item;
}

} // namespace

TestSequencerDialog::TestSequencerDialog(const Project &project, RuntimeContext *ctx, QWidget *parent)
    : AppDialog(tr("自动测试与质检序列"), visibleWindow(parent)), m_project(project), m_ctx(ctx),
      m_sequencer(ctx ? ctx->testSequencer() : nullptr)
{
    setObjectName(QStringLiteral("testSequencerDialog"));
    setPreferredSize(QSize(1060, 720));
    hideCancelButton();
    yesButton()->setText(tr("关闭"));
    yesButton()->setDefault(false);
    yesButton()->setAutoDefault(false);

    for (const QJsonValue &entry : project.logic.value(QStringLiteral("points")).toArray()) {
        const QJsonObject obj = entry.toObject();
        const QString name = obj.value(QStringLiteral("name")).toString();
        const QString unit = obj.value(QStringLiteral("unit")).toString().trimmed();
        if (!name.isEmpty() && !unit.isEmpty())
            m_pointUnits.insert(name, unit);
    }

    // Header control bar
    auto *headerBar = new QHBoxLayout;
    headerBar->setSpacing(8);

    auto *seqLabel = new FluentQt::CaptionLabel(tr("测试序列"), this);
    m_sequenceCombo = new FluentQt::ComboBox(this);
    m_sequenceCombo->setObjectName(QStringLiteral("testSequencerSequenceCombo"));
    m_sequenceCombo->setMinimumWidth(190);

    auto *snLabel = new FluentQt::CaptionLabel(tr("产品 SN"), this);
    m_snEdit = new FluentQt::LineEdit(this);
    m_snEdit->setObjectName(QStringLiteral("testSequencerSnEdit"));
    m_snEdit->setPlaceholderText(tr("扫描或输入产品序列号，回车启动"));
    m_snEdit->setMinimumWidth(200);

    m_startBtn = new FluentQt::PrimaryPushButton(FluentQt::icon(FluentQt::FluentIcon::Play), tr("开始测试"), this);
    m_startBtn->setObjectName(QStringLiteral("testSequencerStartBtn"));
    m_startBtn->setMinimumWidth(104);

    m_abortBtn = new FluentQt::PushButton(tr("急停中止"), this);
    m_abortBtn->setObjectName(QStringLiteral("testSequencerAbortBtn"));
    m_abortBtn->setMinimumWidth(92);

    m_exportBtn = new FluentQt::PushButton(tr("导出报告"), this);
    m_exportBtn->setObjectName(QStringLiteral("testSequencerExportBtn"));
    m_exportBtn->setMinimumWidth(92);

    m_openDirBtn = new FluentQt::PushButton(tr("打开报告目录"), this);
    m_openDirBtn->setObjectName(QStringLiteral("testSequencerOpenDirBtn"));
    m_openDirBtn->setMinimumWidth(108);

    headerBar->addWidget(seqLabel);
    headerBar->addWidget(m_sequenceCombo);
    headerBar->addSpacing(4);
    headerBar->addWidget(snLabel);
    headerBar->addWidget(m_snEdit, 1);
    headerBar->addWidget(m_startBtn);
    headerBar->addWidget(m_abortBtn);
    headerBar->addWidget(m_exportBtn);
    headerBar->addWidget(m_openDirBtn);
    viewLayout()->addLayout(headerBar);

    // Prominent Verdict / Progress Card
    m_verdictCard = new QFrame(this);
    m_verdictCard->setObjectName(QStringLiteral("testSequencerVerdictCard"));
    auto *cardLayout = new QVBoxLayout(m_verdictCard);
    cardLayout->setContentsMargins(14, 10, 14, 10);
    cardLayout->setSpacing(6);

    auto *topRow = new QHBoxLayout;
    topRow->setSpacing(12);

    m_verdictPill = new QLabel(tr("待命"), m_verdictCard);
    m_verdictPill->setObjectName(QStringLiteral("testSequencerVerdictPill"));
    m_verdictPill->setAlignment(Qt::AlignCenter);
    m_verdictPill->setMinimumWidth(116);
    m_verdictPill->setFixedHeight(32);
    QFont pillFont = m_verdictPill->font();
    pillFont.setBold(true);
    pillFont.setPointSize(std::max(11, pillFont.pointSize() + 1));
    m_verdictPill->setFont(pillFont);

    auto *titleBox = new QVBoxLayout;
    titleBox->setSpacing(2);
    m_verdictTitle = new FluentQt::StrongBodyLabel(tr("请选择测试序列并扫描 SN 开始执行"), m_verdictCard);
    m_verdictDetail = new FluentQt::CaptionLabel(m_verdictCard);
    m_verdictDetail->setWordWrap(true);
    titleBox->addWidget(m_verdictTitle);
    titleBox->addWidget(m_verdictDetail);

    m_elapsedLabel = new FluentQt::CaptionLabel(tr("耗时：—"), m_verdictCard);
    m_elapsedLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_elapsedLabel->setMinimumWidth(110);

    topRow->addWidget(m_verdictPill, 0, Qt::AlignVCenter);
    topRow->addLayout(titleBox, 1);
    topRow->addWidget(m_elapsedLabel, 0, Qt::AlignVCenter);
    cardLayout->addLayout(topRow);

    m_progressBar = new FluentQt::ProgressBar(m_verdictCard, false);
    m_progressBar->setRange(0, 100);
    m_progressBar->setValue(0);
    m_progressBar->setFixedHeight(6);
    cardLayout->addWidget(m_progressBar);

    viewLayout()->addWidget(m_verdictCard);

    m_noticeLabel = new FluentQt::CaptionLabel(this);
    m_noticeLabel->setWordWrap(true);
    m_noticeLabel->hide();
    viewLayout()->addWidget(m_noticeLabel);

    // Main Execution Steps Table
    m_stepTable = new FluentQt::TableWidget(this);
    m_stepTable->setObjectName(QStringLiteral("testSequencerStepTable"));
    configureTablePanel(m_stepTable, 36);
    enableHorizontalWheelScroll(m_stepTable);
    m_stepTable->setColumnCount(8);
    m_stepTable->setHorizontalHeaderLabels(
        {tr("序号"), tr("阶段"), tr("工步名称"), tr("类型"), tr("判定标准/目标"), tr("实测结果"), tr("耗时"), tr("状态")});
    m_stepTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_stepTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_stepTable->setSelectionMode(QAbstractItemView::SingleSelection);
    auto *stepHeader = m_stepTable->horizontalHeader();
    stepHeader->setMinimumSectionSize(48);
    stepHeader->setStretchLastSection(false);
    stepHeader->setSectionResizeMode(QHeaderView::Interactive);
    stepHeader->setSectionResizeMode(4, QHeaderView::Stretch);
    m_stepTable->setColumnWidth(0, 52);
    m_stepTable->setColumnWidth(1, 78);
    m_stepTable->setColumnWidth(2, 160);
    m_stepTable->setColumnWidth(3, 94);
    m_stepTable->setColumnWidth(5, 130);
    m_stepTable->setColumnWidth(6, 76);
    m_stepTable->setColumnWidth(7, 88);
    viewLayout()->addWidget(m_stepTable, 3);

    // Recent Batch History Strip
    auto *historyTitle = new FluentQt::StrongBodyLabel(tr("最近批次记录"), this);
    viewLayout()->addWidget(historyTitle);

    m_historyTable = new FluentQt::TableWidget(this);
    m_historyTable->setObjectName(QStringLiteral("testSequencerHistoryTable"));
    configureTablePanel(m_historyTable, 34);
    enableHorizontalWheelScroll(m_historyTable);
    m_historyTable->setColumnCount(6);
    m_historyTable->setHorizontalHeaderLabels(
        {tr("时间"), tr("产品 SN"), tr("测试序列"), tr("结论"), tr("耗时"), tr("报告")});
    m_historyTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_historyTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_historyTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_historyTable->setMaximumHeight(165);
    auto *histHeader = m_historyTable->horizontalHeader();
    histHeader->setMinimumSectionSize(60);
    histHeader->setStretchLastSection(false);
    histHeader->setSectionResizeMode(QHeaderView::Interactive);
    histHeader->setSectionResizeMode(2, QHeaderView::Stretch);
    m_historyTable->setColumnWidth(0, 130);
    m_historyTable->setColumnWidth(1, 160);
    m_historyTable->setColumnWidth(3, 108);
    m_historyTable->setColumnWidth(4, 82);
    m_historyTable->setColumnWidth(5, 100);
    viewLayout()->addWidget(m_historyTable, 1);

    m_elapsedTimer = new QTimer(this);
    m_elapsedTimer->setInterval(100);
    connect(m_elapsedTimer, &QTimer::timeout, this, &TestSequencerDialog::updateElapsedLabel);

    connect(m_sequenceCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this](int) {
        if (!m_sequencer || !m_sequencer->isRunning()) {
            m_showingLiveRun = false;
            loadSelectedSequencePreview();
            updateVerdictBanner();
            updateProgress();
        }
    });
    connect(m_snEdit, &QLineEdit::returnPressed, this, [this]() {
        if (m_sequencer && !m_sequencer->isRunning())
            startSequence();
    });
    connect(m_startBtn, &QPushButton::clicked, this, &TestSequencerDialog::startSequence);
    connect(m_abortBtn, &QPushButton::clicked, this, &TestSequencerDialog::abortSequence);
    connect(m_exportBtn, &QPushButton::clicked, this, &TestSequencerDialog::exportCurrentReport);
    connect(m_openDirBtn, &QPushButton::clicked, this, &TestSequencerDialog::openReportDir);

    if (m_sequencer) {
        connect(m_sequencer, &TestSequencer::sequencesChanged, this, &TestSequencerDialog::reloadSequences);
        connect(m_sequencer, &TestSequencer::stateChanged, this,
                [this](TestSequencer::State, TestSequencer::Verdict) { syncFromSequencer(); });
        connect(m_sequencer, &TestSequencer::stepUpdated, this,
                [this](int index, bool isCleanup, const TestSequencer::StepRunResult &res) {
                    if (!m_showingLiveRun) {
                        m_showingLiveRun = true;
                        populateStepsFromReport(m_sequencer->currentReport());
                    } else {
                        const int row = rowForStep(index, isCleanup);
                        if (row >= 0 && row < m_stepTable->rowCount()) {
                            updateStepRow(row, res);
                            if (res.status == TestSequencer::StepStatus::Running)
                                m_stepTable->scrollToItem(m_stepTable->item(row, 0), QAbstractItemView::PositionAtCenter);
                        }
                    }
                    updateProgress();
                    updateVerdictBanner();
                });
        connect(m_sequencer, &TestSequencer::runFinished, this, [this](const TestSequencer::SequenceRunReport &rep) {
            m_showingLiveRun = true;
            populateStepsFromReport(rep);
            refreshHistoryTable();
            syncFromSequencer();
            if (!rep.reportExportError.isEmpty()) {
                showBannerNotice(tr("自动导出质检报告失败：%1").arg(rep.reportExportError), true);
            } else if (!rep.htmlReportPath.isEmpty()) {
                showBannerNotice(tr("已自动导出质检报告：%1").arg(QFileInfo(rep.htmlReportPath).fileName()), false);
            }
        });
        connect(m_sequencer, &QObject::destroyed, this, &QDialog::reject);
    }

    reloadSequences();
    syncFromSequencer();
    refreshHistoryTable();
    if (m_sequencer && m_sequencer->state() == TestSequencer::State::Completed) {
        const auto rep = m_sequencer->currentReport();
        if (!rep.reportExportError.isEmpty())
            showBannerNotice(tr("自动导出质检报告失败：%1").arg(rep.reportExportError), true);
    }
}

TestSequencerDialog::~TestSequencerDialog()
{
    if (m_elapsedTimer)
        m_elapsedTimer->stop();
}

QString TestSequencerDialog::selectedSequenceId() const
{
    return m_sequenceCombo ? m_sequenceCombo->currentData().toString() : QString();
}

int TestSequencerDialog::rowForStep(int index, bool isCleanup) const
{
    if (index < 0)
        return -1;
    return isCleanup ? (m_mainRowCount + index) : index;
}

void TestSequencerDialog::reloadSequences()
{
    if (m_sequencer)
        m_pointUnits = m_sequencer->pointUnits();

    const QSignalBlocker block(m_sequenceCombo);
    const QString prevId = selectedSequenceId();
    m_sequenceCombo->clear();

    const QList<TestSequenceDef> seqs =
        m_sequencer ? m_sequencer->sequences() : testSequencesFromLogic(m_project.logic);
    for (const TestSequenceDef &seq : seqs) {
        const QString label = seq.name.trimmed().isEmpty() ? seq.id : seq.name.trimmed();
        m_sequenceCombo->addItem(label, QIcon(), seq.id);
    }

    int idx = prevId.isEmpty() ? -1 : m_sequenceCombo->findData(prevId);
    if (idx < 0 && m_sequenceCombo->count() > 0)
        idx = 0;
    if (idx >= 0)
        m_sequenceCombo->setCurrentIndex(idx);

    if (m_sequencer && (m_sequencer->isRunning() || m_sequencer->state() == TestSequencer::State::Completed)) {
        m_showingLiveRun = true;
        populateStepsFromReport(m_sequencer->currentReport());
    } else {
        m_showingLiveRun = false;
        loadSelectedSequencePreview();
    }
    refreshHistoryTable();
    updateVerdictBanner();
    updateProgress();
}

void TestSequencerDialog::loadSelectedSequencePreview()
{
    m_stepTable->setRowCount(0);
    m_mainRowCount = 0;

    const QString seqId = selectedSequenceId();
    const QList<TestSequenceDef> seqs =
        m_sequencer ? m_sequencer->sequences() : testSequencesFromLogic(m_project.logic);
    const auto it = std::find_if(seqs.cbegin(), seqs.cend(), [&](const TestSequenceDef &s) { return s.id == seqId; });
    if (it == seqs.cend())
        return;

    const TestSequenceDef &seq = *it;
    m_mainRowCount = int(seq.steps.size());
    const int totalRows = int(seq.steps.size() + seq.cleanupSteps.size());
    m_stepTable->setRowCount(totalRows);

    auto fillPreview = [&](int row, const TestStepDef &step, bool isCleanup) {
        TestSequencer::StepRunResult res;
        res.stepId = step.id;
        res.stepName = step.name.trimmed().isEmpty() ? step.id : step.name.trimmed();
        res.kind = step.kind;
        res.isCleanup = isCleanup;
        res.status = step.enabled ? TestSequencer::StepStatus::Pending : TestSequencer::StepStatus::Skipped;
        res.unit = m_pointUnits.value(step.pointName);
        const QString criteria = TestSequencer::formatStepCriteria(step, res.unit);
        if (step.kind == TestStepKind::WritePoint || step.kind == TestStepKind::Delay ||
            step.kind == TestStepKind::CaptureVision)
            res.targetText = criteria;
        else
            res.limitText = criteria;
        if (!step.enabled)
            res.detail = tr("已禁用");
        updateStepRow(row, res);
    };

    for (int i = 0; i < seq.steps.size(); ++i)
        fillPreview(i, seq.steps.at(i), false);
    for (int i = 0; i < seq.cleanupSteps.size(); ++i)
        fillPreview(m_mainRowCount + i, seq.cleanupSteps.at(i), true);
}

void TestSequencerDialog::populateStepsFromReport(const TestSequencer::SequenceRunReport &report)
{
    m_mainRowCount = int(report.mainResults.size());
    const int totalRows = int(report.mainResults.size() + report.cleanupResults.size());
    m_stepTable->setRowCount(totalRows);
    for (int i = 0; i < report.mainResults.size(); ++i)
        updateStepRow(i, report.mainResults.at(i));
    for (int i = 0; i < report.cleanupResults.size(); ++i)
        updateStepRow(m_mainRowCount + i, report.cleanupResults.at(i));
}

void TestSequencerDialog::updateStepRow(int row, const TestSequencer::StepRunResult &res)
{
    if (row < 0 || row >= m_stepTable->rowCount())
        return;

    const QString phase = res.isCleanup ? tr("安全清理") : tr("主测试");
    const QString criteria = !res.limitText.isEmpty() ? res.limitText : res.targetText;
    QString measured = res.measuredText;
    if (!measured.isEmpty() && !res.unit.isEmpty() && !measured.endsWith(res.unit))
        measured += QLatin1Char(' ') + res.unit;

    auto *idxItem = makeItem(QString::number(row + 1), Qt::AlignCenter);
    auto *phaseItem = makeItem(phase, Qt::AlignCenter);
    auto *nameItem = makeItem(res.stepName);
    auto *kindItem = makeItem(testStepKindDisplayName(res.kind), Qt::AlignCenter);
    auto *criteriaItem = makeItem(criteria);
    auto *measuredItem = makeItem(measured.isEmpty() ? QStringLiteral("—") : measured);
    auto *durItem = makeItem(formatDuration(res.durationMs), Qt::AlignRight | Qt::AlignVCenter);
    auto *statusItem = makeItem(TestSequencer::stepStatusLabel(res.status), Qt::AlignCenter);

    if (res.isCleanup)
        phaseItem->setForeground(QBrush(FluentQt::color(FluentQt::FluentSystemColor::CautionForeground)));

    QFont statusFont = statusItem->font();
    statusFont.setBold(res.status == TestSequencer::StepStatus::Pass || res.status == TestSequencer::StepStatus::Fail ||
                       res.status == TestSequencer::StepStatus::Running ||
                       res.status == TestSequencer::StepStatus::Aborted);
    statusItem->setFont(statusFont);
    statusItem->setForeground(QBrush(stepStatusColor(res.status)));

    if (!res.detail.isEmpty()) {
        statusItem->setToolTip(res.detail);
        measuredItem->setToolTip(res.detail);
        nameItem->setToolTip(res.detail);
    }

    m_stepTable->setItem(row, 0, idxItem);
    m_stepTable->setItem(row, 1, phaseItem);
    m_stepTable->setItem(row, 2, nameItem);
    m_stepTable->setItem(row, 3, kindItem);
    m_stepTable->setItem(row, 4, criteriaItem);
    m_stepTable->setItem(row, 5, measuredItem);
    m_stepTable->setItem(row, 6, durItem);
    m_stepTable->setItem(row, 7, statusItem);
}

void TestSequencerDialog::syncFromSequencer()
{
    const bool hasSeq = m_sequencer != nullptr && m_sequenceCombo->count() > 0;
    const bool running = m_sequencer && m_sequencer->isRunning();
    const bool hasCompletedReport = m_sequencer && !m_sequencer->currentReport().runId.isEmpty() && !running;

    m_sequenceCombo->setEnabled(!running && hasSeq);
    m_snEdit->setEnabled(!running && hasSeq);
    m_startBtn->setEnabled(!running && hasSeq);
    m_abortBtn->setEnabled(m_sequencer && m_sequencer->state() == TestSequencer::State::Running);
    m_exportBtn->setEnabled(hasCompletedReport);
    m_openDirBtn->setEnabled(m_sequencer != nullptr);

    if (running) {
        if (!m_elapsedTimer->isActive())
            m_elapsedTimer->start();
    } else {
        m_elapsedTimer->stop();
    }

    if (m_sequencer && (running || m_sequencer->state() == TestSequencer::State::Completed)) {
        const QString activeSeqId = m_sequencer->currentReport().sequenceId;
        if (!activeSeqId.isEmpty()) {
            const QSignalBlocker block(m_sequenceCombo);
            const int idx = m_sequenceCombo->findData(activeSeqId);
            if (idx >= 0)
                m_sequenceCombo->setCurrentIndex(idx);
        }
        if (running) {
            m_showingLiveRun = true;
            if (m_stepTable->rowCount() == 0)
                populateStepsFromReport(m_sequencer->currentReport());
        }
    }

    updateVerdictBanner();
    updateProgress();
    updateElapsedLabel();
}

void TestSequencerDialog::updateVerdictBanner()
{
    const TestSequencer::State st = m_sequencer ? m_sequencer->state() : TestSequencer::State::Idle;
    const TestSequencer::Verdict v = m_sequencer ? m_sequencer->verdict() : TestSequencer::Verdict::None;
    const TestSequencer::SequenceRunReport rep = m_sequencer ? m_sequencer->currentReport() : TestSequencer::SequenceRunReport{};

    QString pillText = tr("待命");
    QString cardLight;
    QString cardDark;
    QString pillLight;
    QString pillDark;

    if (st == TestSequencer::State::Running) {
        pillText = tr("测试中");
        cardLight = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: #EFF6FC; border: 1px solid #93C5FD; border-radius: 8px; }");
        cardDark = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: #1B2A3A; border: 1px solid #3B82F6; border-radius: 8px; }");
        pillLight = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: #0078D4; color: #FFFFFF; border-radius: 6px; padding: 0 12px; }");
        pillDark = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: #60CDFF; color: #0B1929; border-radius: 6px; padding: 0 12px; }");
        m_progressBar->setError(false);
        m_progressBar->setPaused(false);
    } else if (st == TestSequencer::State::Cleanup) {
        pillText = tr("安全清理中");
        cardLight = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: #FFF4CE; border: 1px solid #E0A000; border-radius: 8px; }");
        cardDark = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: #433519; border: 1px solid #F7B500; border-radius: 8px; }");
        pillLight = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: #CA5010; color: #FFFFFF; border-radius: 6px; padding: 0 12px; }");
        pillDark = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: #FCE100; color: #2B2200; border-radius: 6px; padding: 0 12px; }");
        m_progressBar->setError(false);
        m_progressBar->setPaused(true);
    } else if (st == TestSequencer::State::Completed && v == TestSequencer::Verdict::Pass) {
        pillText = tr("PASS 合格");
        cardLight = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: #DFF6DD; border: 1px solid #86CB86; border-radius: 8px; }");
        cardDark = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: #1C3820; border: 1px solid #54B054; border-radius: 8px; }");
        pillLight = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: #107C10; color: #FFFFFF; border-radius: 6px; padding: 0 12px; }");
        pillDark = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: #6CCB5F; color: #0B260B; border-radius: 6px; padding: 0 12px; }");
        m_progressBar->setError(false);
        m_progressBar->setPaused(false);
    } else if (st == TestSequencer::State::Completed && v == TestSequencer::Verdict::Fail) {
        pillText = tr("FAIL 不合格");
        cardLight = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: #FDE7E9; border: 1px solid #E58A90; border-radius: 8px; }");
        cardDark = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: #442726; border: 1px solid #FF6B6B; border-radius: 8px; }");
        pillLight = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: #C42B1C; color: #FFFFFF; border-radius: 6px; padding: 0 12px; }");
        pillDark = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: #FF99A4; color: #3D0808; border-radius: 6px; padding: 0 12px; }");
        m_progressBar->setError(true);
    } else if (st == TestSequencer::State::Completed && v == TestSequencer::Verdict::Aborted) {
        pillText = tr("已中止");
        cardLight = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: #FFF4CE; border: 1px solid #E0A000; border-radius: 8px; }");
        cardDark = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: #433519; border: 1px solid #F7B500; border-radius: 8px; }");
        pillLight = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: #9D5D00; color: #FFFFFF; border-radius: 6px; padding: 0 12px; }");
        pillDark = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: #FCE100; color: #2B2200; border-radius: 6px; padding: 0 12px; }");
        m_progressBar->setError(false);
        m_progressBar->setPaused(true);
    } else {
        pillText = tr("待命");
        cardLight = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: rgba(0,0,0,0.03); border: 1px solid rgba(0,0,0,0.09); border-radius: 8px; }");
        cardDark = QStringLiteral("QFrame#testSequencerVerdictCard { background-color: rgba(255,255,255,0.05); border: 1px solid rgba(255,255,255,0.10); border-radius: 8px; }");
        pillLight = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: rgba(0,0,0,0.08); color: #333333; border-radius: 6px; padding: 0 12px; }");
        pillDark = QStringLiteral("QLabel#testSequencerVerdictPill { background-color: rgba(255,255,255,0.12); color: #E6E6E6; border-radius: 6px; padding: 0 12px; }");
        m_progressBar->setError(false);
        m_progressBar->setPaused(false);
    }

    m_verdictPill->setText(pillText);
    FluentQt::FluentStyleSheet::setCustomStyleSheet(m_verdictCard, cardLight, cardDark);
    FluentQt::FluentStyleSheet::setCustomStyleSheet(m_verdictPill, pillLight, pillDark);

    if (m_showingLiveRun && !rep.runId.isEmpty()) {
        const QString snDisplay = rep.serialNumber.isEmpty() ? tr("未填写") : rep.serialNumber;
        m_verdictTitle->setText(tr("%1 · SN: %2").arg(rep.sequenceName, snDisplay));
        QStringList details;
        if (st == TestSequencer::State::Completed) {
            details.append(tr("通过 %1 · 失败 %2 · 跳过 %3")
                               .arg(rep.passedCount)
                               .arg(rep.failedCount)
                               .arg(rep.skippedCount));
            if (!rep.firstFailedStep.isEmpty())
                details.append(tr("首错工步：%1").arg(rep.firstFailedStep));
        } else if (st == TestSequencer::State::Cleanup) {
            details.append(tr("正在执行安全清理步骤，复位设备到安全状态…"));
        } else {
            details.append(tr("正在顺序执行测试工步…"));
        }
        if (rep.faultTriggered && !rep.faultRecordSummary.isEmpty())
            details.append(rep.faultRecordSummary);
        else if (m_ctx && m_ctx->faultRecorder() && m_ctx->faultRecorder()->isArmed())
            details.append(tr("故障录波联动已待命"));
        m_verdictDetail->setText(details.join(QStringLiteral(" · ")));
    } else {
        const QString seqLabel = m_sequenceCombo->currentText().isEmpty() ? tr("无可用序列") : m_sequenceCombo->currentText();
        m_verdictTitle->setText(tr("就绪 · %1").arg(seqLabel));
        const bool faultArmed = m_ctx && m_ctx->faultRecorder() && m_ctx->faultRecorder()->isArmed();
        m_verdictDetail->setText(faultArmed ? tr("扫描产品 SN 后按回车或点击“开始测试” · 故障录波联动已待命")
                                            : tr("扫描产品 SN 后按回车或点击“开始测试”"));
    }
}

void TestSequencerDialog::updateProgress()
{
    if (!m_showingLiveRun || !m_sequencer) {
        m_progressBar->setValue(0);
        return;
    }
    const auto rep = m_sequencer->currentReport();
    const int total = int(rep.mainResults.size() + rep.cleanupResults.size());
    if (total <= 0) {
        m_progressBar->setValue(m_sequencer->state() == TestSequencer::State::Completed ? 100 : 0);
        return;
    }
    int done = 0;
    auto countDone = [&](const QList<TestSequencer::StepRunResult> &list) {
        for (const auto &r : list) {
            if (r.status != TestSequencer::StepStatus::Pending && r.status != TestSequencer::StepStatus::Running)
                ++done;
        }
    };
    countDone(rep.mainResults);
    countDone(rep.cleanupResults);
    m_progressBar->setValue(std::clamp(int(std::lround(100.0 * double(done) / double(total))), 0, 100));
}

void TestSequencerDialog::updateElapsedLabel()
{
    if (!m_showingLiveRun || !m_sequencer) {
        m_elapsedLabel->setText(tr("耗时：—"));
        return;
    }
    const auto rep = m_sequencer->currentReport();
    if (m_sequencer->isRunning() && rep.startedAtMs > 0) {
        const qint64 ms = std::max<qint64>(0, QDateTime::currentMSecsSinceEpoch() - rep.startedAtMs);
        m_elapsedLabel->setText(tr("耗时：%1").arg(formatDuration(ms)));
    } else if (rep.durationMs > 0) {
        m_elapsedLabel->setText(tr("耗时：%1").arg(formatDuration(rep.durationMs)));
    } else {
        m_elapsedLabel->setText(tr("耗时：—"));
    }
}

void TestSequencerDialog::refreshHistoryTable()
{
    m_historyTable->setRowCount(0);
    if (!m_sequencer)
        return;

    const auto runs = m_sequencer->history();
    m_historyTable->setRowCount(int(runs.size()));
    for (int i = 0; i < runs.size(); ++i) {
        const TestSequencer::SequenceRunReport &rep = runs.at(i);
        m_historyTable->setItem(i, 0, makeItem(formatClockTime(rep.startedAtMs), Qt::AlignCenter));
        m_historyTable->setItem(i, 1, makeItem(rep.serialNumber.isEmpty() ? QStringLiteral("—") : rep.serialNumber));
        m_historyTable->setItem(i, 2, makeItem(rep.sequenceName));

        auto *verdictItem = makeItem(TestSequencer::verdictLabel(rep.verdict), Qt::AlignCenter);
        QFont f = verdictItem->font();
        f.setBold(true);
        verdictItem->setFont(f);
        verdictItem->setForeground(QBrush(verdictColor(rep.verdict)));
        m_historyTable->setItem(i, 3, verdictItem);

        m_historyTable->setItem(i, 4, makeItem(formatDuration(rep.durationMs), Qt::AlignRight | Qt::AlignVCenter));

        if (!rep.htmlReportPath.isEmpty() && QFileInfo::exists(rep.htmlReportPath)) {
            auto *openBtn = new FluentQt::PushButton(tr("打开报告"), m_historyTable);
            openBtn->setFixedHeight(26);
            const QString path = rep.htmlReportPath;
            connect(openBtn, &QPushButton::clicked, this, [path]() {
                QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            });
            setEditorTableCell(m_historyTable, i, 5, openBtn, Qt::AlignCenter);
        } else {
            m_historyTable->setItem(i, 5, makeItem(QStringLiteral("—"), Qt::AlignCenter));
        }
    }
}

void TestSequencerDialog::startSequence()
{
    if (!m_sequencer)
        return;
    const QString seqId = selectedSequenceId();
    if (m_ctx && !m_ctx->authorizeRoleAction(AccessRole::Operator, QStringLiteral("test_sequence.start"), seqId,
                                             tr("启动自动测试序列"), this)) {
        showBannerNotice(tr("当前角色权限不足，需要操作员及以上权限才能启动测试序列"), true);
        return;
    }
    if (!m_sequencer || m_sequencer->isRunning())
        return;
    const QString sn = m_snEdit->text().trimmed();
    QString err;
    if (!m_sequencer->start(seqId, sn, {}, &err)) {
        showBannerNotice(err, true);
        return;
    }
    m_noticeLabel->hide();
    m_showingLiveRun = true;
    populateStepsFromReport(m_sequencer->currentReport());
    syncFromSequencer();
}

void TestSequencerDialog::abortSequence()
{
    if (!m_sequencer || m_sequencer->state() != TestSequencer::State::Running)
        return;
    const QString seqTarget = m_sequencer->currentReport().sequenceName.isEmpty()
                                  ? selectedSequenceId()
                                  : m_sequencer->currentReport().sequenceName;
    if (m_ctx && !m_ctx->authorizeRoleAction(AccessRole::Operator, QStringLiteral("test_sequence.abort"), seqTarget,
                                             tr("中止自动测试序列"), this)) {
        showBannerNotice(tr("当前角色权限不足，需要操作员及以上权限才能中止测试序列"), true);
        return;
    }
    if (!m_sequencer || m_sequencer->state() != TestSequencer::State::Running)
        return;
    m_sequencer->abort(tr("操作员点击急停中止"));
}

void TestSequencerDialog::exportCurrentReport()
{
    if (!m_sequencer)
        return;
    const auto rep = m_sequencer->currentReport();
    if (rep.runId.isEmpty())
        return;

    const QString dir = QFileDialog::getExistingDirectory(this, tr("选择报告导出目录"), m_sequencer->reportOutputDir());
    if (dir.isEmpty())
        return;

    QString htmlPath;
    QString jsonPath;
    QString csvPath;
    QString err;
    if (!m_sequencer->exportReport(rep, dir, &htmlPath, &jsonPath, &csvPath, &err)) {
        showBannerNotice(err, true);
        return;
    }
    showBannerNotice(tr("报告已导出：%1").arg(QFileInfo(htmlPath).fileName()), false);
}

void TestSequencerDialog::openReportDir()
{
    if (!m_sequencer)
        return;
    const QString dir = m_sequencer->reportOutputDir();
    QDir().mkpath(dir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void TestSequencerDialog::showBannerNotice(const QString &text, bool isError)
{
    m_noticeLabel->setText(text);
    if (isError)
        m_noticeLabel->setTextColor(QColor(0xC42B1C), QColor(0xFF99A4));
    else
        m_noticeLabel->setTextColor(QColor(0x107C10), QColor(0x6CCB5F));
    m_noticeLabel->setVisible(!text.isEmpty());
}

void openTestSequencerDialog(const Project &project, RuntimeContext *ctx, QWidget *parent)
{
    if (!ctx)
        return;
    QWidget *host = visibleWindow(parent);
    if (host) {
        if (auto *existing = host->findChild<TestSequencerDialog *>(QStringLiteral("testSequencerDialog"),
                                                                    Qt::FindDirectChildrenOnly)) {
            if (existing->isVisible()) {
                existing->raise();
                existing->activateWindow();
                return;
            }
        }
    }
    auto *dialog = new TestSequencerDialog(project, ctx, host);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

} // namespace fhmi
