#pragma once

#include "core/project.h"
#include "runtime/app_dialog.h"
#include "runtime/test_sequencer.h"

#include <QtCore/QHash>
#include <QtCore/QPointer>

class QFrame;
class QLabel;
class QTimer;

namespace FluentQt {
class BodyLabel;
class CaptionLabel;
class ComboBox;
class LineEdit;
class PrimaryPushButton;
class ProgressBar;
class PushButton;
class StrongBodyLabel;
class TableWidget;
} // namespace FluentQt

namespace fhmi {

class RuntimeContext;

class TestSequencerDialog : public AppDialog
{
    Q_OBJECT

  public:
    explicit TestSequencerDialog(const Project &project, RuntimeContext *ctx, QWidget *parent = nullptr);
    ~TestSequencerDialog() override;

  private:
    void reloadSequences();
    void loadSelectedSequencePreview();
    void syncFromSequencer();
    void populateStepsFromReport(const TestSequencer::SequenceRunReport &report);
    void updateStepRow(int row, const TestSequencer::StepRunResult &res);
    void updateVerdictBanner();
    void updateProgress();
    void updateElapsedLabel();
    void refreshHistoryTable();
    void startSequence();
    void abortSequence();
    void exportCurrentReport();
    void openReportDir();
    void showBannerNotice(const QString &text, bool isError);
    int rowForStep(int index, bool isCleanup) const;
    QString selectedSequenceId() const;

    Project m_project;
    QPointer<RuntimeContext> m_ctx;
    QPointer<TestSequencer> m_sequencer;
    QHash<QString, QString> m_pointUnits;

    FluentQt::ComboBox *m_sequenceCombo = nullptr;
    FluentQt::LineEdit *m_snEdit = nullptr;
    FluentQt::PrimaryPushButton *m_startBtn = nullptr;
    FluentQt::PushButton *m_abortBtn = nullptr;
    FluentQt::PushButton *m_exportBtn = nullptr;
    FluentQt::PushButton *m_openDirBtn = nullptr;

    QFrame *m_verdictCard = nullptr;
    QLabel *m_verdictPill = nullptr;
    FluentQt::StrongBodyLabel *m_verdictTitle = nullptr;
    FluentQt::CaptionLabel *m_verdictDetail = nullptr;
    FluentQt::CaptionLabel *m_elapsedLabel = nullptr;
    FluentQt::ProgressBar *m_progressBar = nullptr;
    FluentQt::CaptionLabel *m_noticeLabel = nullptr;

    FluentQt::TableWidget *m_stepTable = nullptr;
    FluentQt::TableWidget *m_historyTable = nullptr;
    QTimer *m_elapsedTimer = nullptr;

    int m_mainRowCount = 0;
    bool m_showingLiveRun = false;
};

void openTestSequencerDialog(const Project &project, RuntimeContext *ctx, QWidget *parent = nullptr);

} // namespace fhmi
