#pragma once

#include "core/project_diagnostics.h"
#include "core/test_sequence.h"
#include "designer/project_edits.h"

#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtWidgets/QWidget>

class QCheckBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTableWidget;

namespace FluentQt {
class ComboBox;
class SegmentedWidget;
} // namespace FluentQt

namespace fhmi {

class TestSequencePage : public QWidget
{
    Q_OBJECT

  public:
    explicit TestSequencePage(ProjectEdits edits, QWidget *parent = nullptr);

    void refresh(const Project &project, const QList<ProjectIssue> &issues = {});
    void selectSequence(const QString &sequenceId);
    void commitPendingField();

  signals:
    void pointRequested(const QString &pointName);
    void widgetRequested(const QString &widgetId);

  private:
    void reloadSequenceList();
    void loadSequenceDetails();
    void reloadStepTable();
    void loadStepDetails();
    void updateStepFieldVisibility(TestStepKind kind);
    void populatePointChoices(const QString &currentPoint);
    void populateVisionChoices(const QString &currentWidgetId);

    int currentSequenceIndex(const QList<TestSequenceDef> &sequences) const;
    QList<TestStepDef> &activeStepList(TestSequenceDef &seq) const;
    const QList<TestStepDef> &activeStepList(const TestSequenceDef &seq) const;

    void mutateSequences(const std::function<void(QList<TestSequenceDef> &)> &fn, const QString &mergeKey = {});
    void mutateCurrentSequence(const std::function<void(TestSequenceDef &)> &fn, const QString &mergeKey = {});
    void mutateCurrentStep(const std::function<void(TestStepDef &)> &fn, const QString &mergeKey = {});

    void addSequence();
    void cloneSequence();
    void removeSequence();
    void moveSequence(int delta);

    void addStep();
    void cloneStep();
    void removeStep();
    void moveStep(int delta);

    ProjectEdits m_edits;
    Project m_view;
    QList<TestSequenceDef> m_sequences;
    QHash<QString, QStringList> m_problems;
    QString m_selectedSeqId;
    QString m_selectedStepId;
    bool m_editingCleanup = false;
    bool m_initialized = false;
    bool m_loading = false;

    // Left column: sequence list & settings
    QListWidget *m_sequenceList = nullptr;
    QPushButton *m_addSeqBtn = nullptr;
    QPushButton *m_cloneSeqBtn = nullptr;
    QPushButton *m_removeSeqBtn = nullptr;
    QPushButton *m_moveSeqUpBtn = nullptr;
    QPushButton *m_moveSeqDownBtn = nullptr;

    QWidget *m_seqSettingsPanel = nullptr;
    QLineEdit *m_seqName = nullptr;
    QLineEdit *m_seqDesc = nullptr;
    QCheckBox *m_requireSn = nullptr;
    QLineEdit *m_snPattern = nullptr;
    QCheckBox *m_stopOnFail = nullptr;
    QCheckBox *m_triggerFault = nullptr;
    QCheckBox *m_autoExport = nullptr;
    QLabel *m_problemLabel = nullptr;

    // Right column: phase tabs, step table & detail card
    QWidget *m_rightPanel = nullptr;
    FluentQt::SegmentedWidget *m_phaseTabs = nullptr;
    QTableWidget *m_stepTable = nullptr;
    QPushButton *m_addStepBtn = nullptr;
    QPushButton *m_cloneStepBtn = nullptr;
    QPushButton *m_removeStepBtn = nullptr;
    QPushButton *m_moveStepUpBtn = nullptr;
    QPushButton *m_moveStepDownBtn = nullptr;

    QWidget *m_stepDetailPanel = nullptr;
    QFormLayout *m_stepForm = nullptr;
    QLineEdit *m_stepName = nullptr;
    FluentQt::ComboBox *m_stepKind = nullptr;
    QCheckBox *m_stepEnabled = nullptr;
    QSpinBox *m_retryCount = nullptr;
    QSpinBox *m_retryDelayMs = nullptr;
    QCheckBox *m_continueOnFail = nullptr;

    QWidget *m_pointRow = nullptr;
    FluentQt::ComboBox *m_pointCombo = nullptr;
    QPushButton *m_jumpPointBtn = nullptr;
    QLineEdit *m_targetValue = nullptr;
    QCheckBox *m_verifyReadback = nullptr;
    QDoubleSpinBox *m_readbackTol = nullptr;

    QLabel *m_expressionLabel = nullptr;
    QLineEdit *m_expression = nullptr;
    QSpinBox *m_timeoutMs = nullptr;

    QSpinBox *m_settleMs = nullptr;
    QWidget *m_minLimitRow = nullptr;
    QCheckBox *m_hasMinLimit = nullptr;
    QDoubleSpinBox *m_minLimit = nullptr;
    QWidget *m_maxLimitRow = nullptr;
    QCheckBox *m_hasMaxLimit = nullptr;
    QDoubleSpinBox *m_maxLimit = nullptr;
    QLineEdit *m_expectedText = nullptr;

    QSpinBox *m_durationMs = nullptr;

    QWidget *m_visionRow = nullptr;
    FluentQt::ComboBox *m_visionCombo = nullptr;
    QPushButton *m_jumpVisionBtn = nullptr;
    QCheckBox *m_requireLiveFrame = nullptr;
};

} // namespace fhmi
