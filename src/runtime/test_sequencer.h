#pragma once

#include "core/project.h"
#include "core/test_sequence.h"

#include <QtCore/QByteArray>
#include <QtCore/QDateTime>
#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QMetaType>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QTimer>
#include <QtCore/QVariant>

class TestV018AdsSequencer;

namespace fhmi {

class RuntimeContext;

class TestSequencer : public QObject
{
    Q_OBJECT
    friend class ::TestV018AdsSequencer;

  public:
    enum class State
    {
        Idle,
        Running,
        Cleanup,
        Completed,
    };

    enum class Verdict
    {
        None,
        Running,
        Pass,
        Fail,
        Aborted,
    };

    enum class StepStatus
    {
        Pending,
        Running,
        Pass,
        Fail,
        Skipped,
        Aborted,
    };

    struct StepRunResult
    {
        QString stepId;
        QString stepName;
        TestStepKind kind = TestStepKind::CheckRange;
        bool isCleanup = false;
        StepStatus status = StepStatus::Pending;
        QString targetText;
        QString limitText;
        QString measuredText;
        QString unit;
        QString detail;
        qint64 startedAtMs = 0;
        qint64 finishedAtMs = 0;
        qint64 durationMs = 0;
        int attempts = 0;
        QByteArray snapshotPng;
        QString snapshotFileName;
    };

    struct SequenceRunReport
    {
        QString runId;
        QString projectName;
        QString sequenceId;
        QString sequenceName;
        QString serialNumber;
        QString operatorName;
        Verdict verdict = Verdict::None;
        qint64 startedAtMs = 0;
        qint64 finishedAtMs = 0;
        qint64 durationMs = 0;
        int passedCount = 0;
        int failedCount = 0;
        int skippedCount = 0;
        QString firstFailedStep;
        bool faultTriggered = false;
        QString faultRecordSummary;
        QList<StepRunResult> mainResults;
        QList<StepRunResult> cleanupResults;
        QString htmlReportPath;
        QString jsonReportPath;
        QString csvLogPath;
        QString reportExportError;
    };

    explicit TestSequencer(RuntimeContext *ctx, QObject *parent = nullptr);
    ~TestSequencer() override;

    void configureProject(const Project &project, const QString &deploymentId = {});
    void setReportOutputDirForTest(const QString &dir);
    QString reportOutputDir() const;

    QList<TestSequenceDef> sequences() const { return m_sequences; }
    QHash<QString, QString> pointUnits() const { return m_pointUnits; }
    State state() const { return m_state; }
    Verdict verdict() const { return m_verdict; }
    bool isRunning() const { return m_state == State::Running || m_state == State::Cleanup; }
    SequenceRunReport currentReport() const { return m_currentReport; }
    QList<SequenceRunReport> history() const { return m_history; }

    bool start(const QString &sequenceId, const QString &serialNumber = {}, const QString &operatorName = {},
               QString *error = nullptr);
    void abort(const QString &reason = {});
    void stopForTeardown(const QString &reason = {});

    bool exportReport(const SequenceRunReport &report, const QString &outputDir = {}, QString *htmlPathOut = nullptr,
                      QString *jsonPathOut = nullptr, QString *csvPathOut = nullptr, QString *error = nullptr);

    static QString sanitizeFileToken(const QString &raw, const QString &fallback = QStringLiteral("item"));
    static QString escapeCsvField(const QString &raw);
    static QString renderHtmlReport(const SequenceRunReport &report);
    static QString stateLabel(State state);
    static QString verdictLabel(Verdict verdict);
    static QString stepStatusLabel(StepStatus status);
    static QString formatStepCriteria(const TestStepDef &step, const QString &unit = {});

  signals:
    void sequencesChanged();
    void stateChanged(fhmi::TestSequencer::State state, fhmi::TestSequencer::Verdict verdict);
    void stepUpdated(int index, bool isCleanup, const fhmi::TestSequencer::StepRunResult &result);
    void runFinished(const fhmi::TestSequencer::SequenceRunReport &report);

  private:
    enum class StepWaitPhase
    {
        None,
        Delay,
        Settle,
        WaitPendingDrain,
        WriteAck,
        Readback,
        WaitCondition,
        RetryDelay,
    };

    enum class PointValueKind
    {
        Unknown,
        String,
        Bool,
        Numeric,
    };

    StepRunResult makeInitialStepResult(const TestStepDef &step, bool isCleanup) const;
    const QList<TestStepDef> &activeStepList() const;
    QList<StepRunResult> &activeResultList();
    void stopAllTimers();
    void resetActiveWriteState();
    void scheduleNextStep(int delayMs = 0);
    void startNextStep();
    void runCurrentStepAttempt();
    void dispatchActiveWritePoint();
    void evaluateActiveWait();
    void onActiveWaitTimeout();
    void evaluateCheckRangeOrExpr();
    void completeCurrentStep(StepStatus status, const QString &measured, const QString &detail);
    void enterCleanup();
    void finishRun();
    void onPointSessionWriteFinished(const QString &proto, const QString &id, quint64 sessionGen, bool ok,
                                     const QString &err);
    QString pointUnit(const QString &pointName) const;
    PointValueKind pointValueKind(const QString &pointName) const;
    QVariant parseTargetVariantForPoint(const QString &pointName, const QString &raw) const;
    bool resolvePointSessionTarget(const QString &pointName, QString *protoOut, QString *cardIdOut) const;
    static QVariant parseTargetVariant(const QString &raw);
    static bool matchesReadback(const QVariant &actual, const QVariant &expected, const QString &rawExpected,
                                double tolerance);
    static bool isTruthy(const QVariant &value);
    static QString formatMeasuredValue(const QVariant &value);

    QPointer<RuntimeContext> m_ctx;
    QString m_projectName;
    QString m_projectKey;
    QString m_deploymentId;
    QString m_testOutputDir;
    QHash<QString, QString> m_pointUnits;
    QHash<QString, QJsonObject> m_pointDefs;
    QList<TestSequenceDef> m_sequences;

    State m_state = State::Idle;
    Verdict m_verdict = Verdict::None;
    TestSequenceDef m_activeSeq;
    SequenceRunReport m_currentReport;
    QList<SequenceRunReport> m_history;

    quint64 m_runGeneration = 0;
    bool m_inCleanup = false;
    bool m_aborted = false;
    QString m_abortReason;
    int m_nextIndex = 0;
    int m_activeIndex = -1;
    int m_currentAttempt = 0;
    StepWaitPhase m_waitPhase = StepWaitPhase::None;
    QVariant m_expectedReadback;
    QString m_lastMeasured;
    QString m_lastDetail;

    QString m_activeWritePoint;
    QString m_activeWriteProto;
    QString m_activeWriteCardId;
    quint64 m_activeWriteSessionGen = 0;
    qint64 m_writeDeadlineMs = 0;
    QDateTime m_preWriteTimestamp;
    bool m_sampleUpdatedDuringWrite = false;
    bool m_expectWriteAck = false;
    bool m_activeWriteAcked = false;
    bool m_activeWriteFailed = false;
    QString m_activeWriteError;
    bool m_inWriteDispatch = false;

    QTimer *m_stepTimer = nullptr;
    QTimer *m_delayTimer = nullptr;
    QTimer *m_pollTimer = nullptr;
    QTimer *m_timeoutTimer = nullptr;
};

} // namespace fhmi

Q_DECLARE_METATYPE(fhmi::TestSequencer::State)
Q_DECLARE_METATYPE(fhmi::TestSequencer::Verdict)
Q_DECLARE_METATYPE(fhmi::TestSequencer::StepStatus)
Q_DECLARE_METATYPE(fhmi::TestSequencer::StepRunResult)
Q_DECLARE_METATYPE(fhmi::TestSequencer::SequenceRunReport)
