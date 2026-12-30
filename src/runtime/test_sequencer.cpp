#include "runtime/test_sequencer.h"

#include "core/binding.h"
#include "core/expression.h"
#include "core/project_logic.h"
#include "runtime/access_control.h"
#include "runtime/audit_store.h"
#include "runtime/fault_recorder.h"
#include "runtime/project_data.h"
#include "runtime/runtime_context.h"
#include "runtime/widgets/vision_widget.h"

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimeZone>
#include <QtCore/QUuid>
#include <QtGui/QImage>

#include <algorithm>
#include <cmath>

namespace fhmi {

namespace {

constexpr int kMaxHistoryRuns = 100;
constexpr int kPollIntervalMs = 50;
constexpr int kMaxSnapshotWidth = 640;

QString formatTimestampIso(qint64 epochMs)
{
    if (epochMs <= 0)
        return {};
    return QDateTime::fromMSecsSinceEpoch(epochMs, QTimeZone::systemTimeZone())
        .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

QString formatDurationText(qint64 ms)
{
    if (ms < 0)
        return QStringLiteral("0 ms");
    if (ms < 1000)
        return QStringLiteral("%1 ms").arg(ms);
    return QStringLiteral("%1 s").arg(QString::number(double(ms) / 1000.0, 'f', 2));
}

QString verdictCode(TestSequencer::Verdict verdict)
{
    switch (verdict) {
    case TestSequencer::Verdict::None: return QStringLiteral("NONE");
    case TestSequencer::Verdict::Running: return QStringLiteral("RUNNING");
    case TestSequencer::Verdict::Pass: return QStringLiteral("PASS");
    case TestSequencer::Verdict::Fail: return QStringLiteral("FAIL");
    case TestSequencer::Verdict::Aborted: return QStringLiteral("ABORTED");
    }
    return QStringLiteral("NONE");
}

QString stepStatusCode(TestSequencer::StepStatus status)
{
    switch (status) {
    case TestSequencer::StepStatus::Pending: return QStringLiteral("PENDING");
    case TestSequencer::StepStatus::Running: return QStringLiteral("RUNNING");
    case TestSequencer::StepStatus::Pass: return QStringLiteral("PASS");
    case TestSequencer::StepStatus::Fail: return QStringLiteral("FAIL");
    case TestSequencer::StepStatus::Skipped: return QStringLiteral("SKIPPED");
    case TestSequencer::StepStatus::Aborted: return QStringLiteral("ABORTED");
    }
    return QStringLiteral("PENDING");
}

bool isWindowsReservedStem(const QString &stem)
{
    static const QSet<QString> kReserved = {
        QStringLiteral("CON"),  QStringLiteral("PRN"),  QStringLiteral("AUX"),  QStringLiteral("NUL"),
        QStringLiteral("COM1"), QStringLiteral("COM2"), QStringLiteral("COM3"), QStringLiteral("COM4"),
        QStringLiteral("COM5"), QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"), QStringLiteral("LPT3"),
        QStringLiteral("LPT4"), QStringLiteral("LPT5"), QStringLiteral("LPT6"), QStringLiteral("LPT7"),
        QStringLiteral("LPT8"), QStringLiteral("LPT9"),
    };
    return kReserved.contains(stem.toUpper());
}

QJsonObject stepResultToJson(const TestSequencer::StepRunResult &r)
{
    QJsonObject obj{
        {QStringLiteral("stepId"), r.stepId},
        {QStringLiteral("stepName"), r.stepName},
        {QStringLiteral("kind"), testStepKindToId(r.kind)},
        {QStringLiteral("isCleanup"), r.isCleanup},
        {QStringLiteral("status"), stepStatusCode(r.status)},
        {QStringLiteral("targetText"), r.targetText},
        {QStringLiteral("limitText"), r.limitText},
        {QStringLiteral("measuredText"), r.measuredText},
        {QStringLiteral("unit"), r.unit},
        {QStringLiteral("detail"), r.detail},
        {QStringLiteral("startedAtMs"), double(r.startedAtMs)},
        {QStringLiteral("finishedAtMs"), double(r.finishedAtMs)},
        {QStringLiteral("durationMs"), double(r.durationMs)},
        {QStringLiteral("attempts"), r.attempts},
    };
    if (!r.snapshotFileName.isEmpty())
        obj.insert(QStringLiteral("snapshotFileName"), r.snapshotFileName);
    if (!r.snapshotPng.isEmpty())
        obj.insert(QStringLiteral("snapshotPngBase64"), QString::fromLatin1(r.snapshotPng.toBase64()));
    return obj;
}

QJsonObject reportToJson(const TestSequencer::SequenceRunReport &report)
{
    QJsonArray mainArr;
    for (const auto &r : report.mainResults)
        mainArr.append(stepResultToJson(r));
    QJsonArray cleanupArr;
    for (const auto &r : report.cleanupResults)
        cleanupArr.append(stepResultToJson(r));

    QJsonObject obj{
        {QStringLiteral("runId"), report.runId},
        {QStringLiteral("projectName"), report.projectName},
        {QStringLiteral("sequenceId"), report.sequenceId},
        {QStringLiteral("sequenceName"), report.sequenceName},
        {QStringLiteral("serialNumber"), report.serialNumber},
        {QStringLiteral("operatorName"), report.operatorName},
        {QStringLiteral("verdict"), verdictCode(report.verdict)},
        {QStringLiteral("startedAtMs"), double(report.startedAtMs)},
        {QStringLiteral("finishedAtMs"), double(report.finishedAtMs)},
        {QStringLiteral("durationMs"), double(report.durationMs)},
        {QStringLiteral("passedCount"), report.passedCount},
        {QStringLiteral("failedCount"), report.failedCount},
        {QStringLiteral("skippedCount"), report.skippedCount},
        {QStringLiteral("firstFailedStep"), report.firstFailedStep},
        {QStringLiteral("faultTriggered"), report.faultTriggered},
        {QStringLiteral("faultRecordSummary"), report.faultRecordSummary},
        {QStringLiteral("mainResults"), mainArr},
        {QStringLiteral("cleanupResults"), cleanupArr},
    };
    if (!report.reportExportError.isEmpty())
        obj.insert(QStringLiteral("reportExportError"), report.reportExportError);
    return obj;
}

bool writeFileAtomic(const QString &path, const QByteArray &data, QString *error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "无法写入文件 %1：%2").arg(path, file.errorString());
        return false;
    }
    if (file.write(data) != data.size()) {
        file.cancelWriting();
        if (error)
            *error = QCoreApplication::translate("fhmi", "写入文件失败 %1：%2").arg(path, file.errorString());
        return false;
    }
    if (!file.commit()) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "提交文件失败 %1：%2").arg(path, file.errorString());
        return false;
    }
    return true;
}

bool toExactSigned(const QVariant &v, qint64 *out)
{
    switch (v.typeId()) {
    case QMetaType::Char:
    case QMetaType::SChar:
    case QMetaType::Short:
    case QMetaType::Int:
    case QMetaType::Long:
    case QMetaType::LongLong:
        *out = v.toLongLong();
        return true;
    default:
        return false;
    }
}

bool toExactUnsigned(const QVariant &v, quint64 *out)
{
    switch (v.typeId()) {
    case QMetaType::UChar:
    case QMetaType::UShort:
    case QMetaType::UInt:
    case QMetaType::ULong:
    case QMetaType::ULongLong:
        *out = v.toULongLong();
        return true;
    case QMetaType::Char:
    case QMetaType::SChar:
    case QMetaType::Short:
    case QMetaType::Int:
    case QMetaType::Long:
    case QMetaType::LongLong: {
        const qint64 sv = v.toLongLong();
        if (sv < 0)
            return false;
        *out = static_cast<quint64>(sv);
        return true;
    }
    default:
        return false;
    }
}

bool extractExactInteger(const QVariant &v, qint64 *signedOut, quint64 *unsignedOut, bool *isUnsignedOut)
{
    if (toExactSigned(v, signedOut)) {
        *unsignedOut = (*signedOut >= 0) ? static_cast<quint64>(*signedOut) : 0;
        *isUnsignedOut = false;
        return true;
    }
    if (toExactUnsigned(v, unsignedOut)) {
        *signedOut = 0;
        *isUnsignedOut = true;
        return true;
    }
    return false;
}

bool parseExactIntegerText(const QString &text, qint64 *signedOut, quint64 *unsignedOut, bool *isUnsignedOut)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return false;
    bool sOk = false;
    const qlonglong sVal = QLocale::c().toLongLong(trimmed, &sOk);
    if (sOk) {
        *signedOut = sVal;
        *unsignedOut = (sVal >= 0) ? static_cast<quint64>(sVal) : 0;
        *isUnsignedOut = false;
        return true;
    }
    if (!trimmed.startsWith(QLatin1Char('-'))) {
        bool uOk = false;
        const qulonglong uVal = QLocale::c().toULongLong(trimmed, &uOk);
        if (uOk) {
            *signedOut = 0;
            *unsignedOut = uVal;
            *isUnsignedOut = true;
            return true;
        }
    }
    return false;
}

bool looksLikeIntegerLiteral(const QString &text)
{
    static const QRegularExpression kIntRe(QStringLiteral("^[+-]?\\d+$"));
    return kIntRe.match(text.trimmed()).hasMatch();
}

void exactIntAbsDiff(bool aUnsigned, qint64 aSigned, quint64 aUval, bool bUnsigned, qint64 bSigned, quint64 bUval,
                     quint64 *hiOut, quint64 *loOut)
{
    *hiOut = 0;
    if (!aUnsigned && !bUnsigned) {
        *loOut = (aSigned >= bSigned) ? (static_cast<quint64>(aSigned) - static_cast<quint64>(bSigned))
                                      : (static_cast<quint64>(bSigned) - static_cast<quint64>(aSigned));
        return;
    }
    if (aUnsigned && bUnsigned) {
        *loOut = (aUval >= bUval) ? (aUval - bUval) : (bUval - aUval);
        return;
    }
    const qint64 s = aUnsigned ? bSigned : aSigned;
    const quint64 u = aUnsigned ? aUval : bUval;
    if (s >= 0) {
        const quint64 su = static_cast<quint64>(s);
        *loOut = (u >= su) ? (u - su) : (su - u);
        return;
    }
    // s < 0, u >= 0: exact distance = u + (-s), where (-s) fits in quint64 [1, 2^63].
    const quint64 negS = quint64(0) - static_cast<quint64>(s);
    const quint64 sum = u + negS;
    if (sum < u)
        *hiOut = 1;
    *loOut = sum;
}

bool exactIntIsGreater(bool aUnsigned, qint64 aSigned, quint64 aUval, bool bUnsigned, qint64 bSigned, quint64 bUval)
{
    if (!aUnsigned && !bUnsigned)
        return aSigned > bSigned;
    if (aUnsigned && bUnsigned)
        return aUval > bUval;
    if (aUnsigned)
        return bSigned < 0 || aUval > static_cast<quint64>(bSigned);
    return aSigned >= 0 && static_cast<quint64>(aSigned) > bUval;
}

bool exactIntCmpDoubleFloor(quint64 hi, quint64 lo, double tFloor, double tFrac, double addFrac)
{
    // Tests (hi, lo) + addFrac <= tFloor + tFrac with 0 <= addFrac < 1 and 0 <= tFrac < 1.
    if (tFloor < 0.0 || std::isnan(tFloor))
        return false;
    if (std::isinf(tFloor))
        return true;
    constexpr double kTwoTo64 = 18446744073709551616.0; // 2^64
    constexpr double kTwoTo65 = 36893488147419103232.0; // 2^65
    if (tFloor >= kTwoTo65)
        return true;
    quint64 tHi = 0;
    quint64 tLo = 0;
    if (tFloor >= kTwoTo64) {
        tHi = 1;
        tLo = static_cast<quint64>(tFloor - kTwoTo64);
    } else {
        tLo = static_cast<quint64>(tFloor);
    }
    if (hi != tHi)
        return hi < tHi;
    if (lo != tLo)
        return lo < tLo;
    return addFrac <= tFrac;
}

bool exactIntLeDouble(quint64 hi, quint64 lo, double t)
{
    if (t < 0.0 || std::isnan(t))
        return false;
    if (std::isinf(t))
        return true;
    return exactIntCmpDoubleFloor(hi, lo, std::floor(t), 0.0, 0.0);
}

bool exactIntegersMatch(bool aUnsigned, qint64 aSigned, quint64 aUval, bool bUnsigned, qint64 bSigned, quint64 bUval,
                        double tol)
{
    const double t = std::max(0.0, tol);
    quint64 hi = 0;
    quint64 lo = 0;
    exactIntAbsDiff(aUnsigned, aSigned, aUval, bUnsigned, bSigned, bUval, &hi, &lo);
    if (t == 0.0)
        return hi == 0 && lo == 0;
    return exactIntLeDouble(hi, lo, t);
}

bool exactIntEqualsDouble(bool isUnsigned, qint64 sVal, quint64 uVal, double d, double tol)
{
    if (!std::isfinite(d))
        return false;
    const double t = std::max(0.0, tol);
    if (std::isinf(t))
        return true;

    constexpr double kInt64Min = -9223372036854775808.0; // -2^63
    constexpr double kTwoTo64 = 18446744073709551616.0;  //  2^64

    const double dFloor = std::floor(d);
    const double frac = d - dFloor; // exact, in [0.0, 1.0)
    const double tFloor = std::floor(t);
    const double tFrac = t - tFloor; // exact, in [0.0, 1.0)

    if (dFloor >= kInt64Min && dFloor < kTwoTo64) {
        const bool dfUnsigned = (dFloor >= 0.0);
        const quint64 dfU = dfUnsigned ? static_cast<quint64>(dFloor) : 0;
        const qint64 dfS = dfUnsigned ? 0 : static_cast<qint64>(dFloor);

        quint64 hi = 0;
        quint64 lo = 0;
        exactIntAbsDiff(isUnsigned, sVal, uVal, dfUnsigned, dfS, dfU, &hi, &lo);
        if (hi == 0 && lo == 0)
            return frac <= t;

        if (exactIntIsGreater(isUnsigned, sVal, uVal, dfUnsigned, dfS, dfU)) {
            if (frac == 0.0)
                return exactIntCmpDoubleFloor(hi, lo, tFloor, tFrac, 0.0);
            // (hi, lo) >= 1: |v - d| = (hi, lo) - frac = ((hi, lo) - 1) + (1 - frac).
            if (lo == 0) {
                --hi;
                lo = ~quint64(0);
            } else {
                --lo;
            }
            return exactIntCmpDoubleFloor(hi, lo, tFloor, tFrac, 1.0 - frac);
        }
        // v < dFloor: |v - d| = (dFloor - v) + frac.
        return exactIntCmpDoubleFloor(hi, lo, tFloor, tFrac, frac);
    }

    if (dFloor >= kTwoTo64) {
        // |d| >= 2^64 implies frac == 0.0. dFloor - v = rem + (2^64 - v).
        const double rem = dFloor - kTwoTo64;
        if (t < rem)
            return false;
        quint64 hi = 0;
        quint64 lo = 0;
        if (isUnsigned) {
            if (uVal == 0) {
                hi = 1;
                lo = 0;
            } else {
                lo = quint64(0) - uVal;
            }
        } else {
            hi = (sVal < 0) ? 1 : 0;
            lo = quint64(0) - static_cast<quint64>(sVal);
        }
        return exactIntLeDouble(hi, lo, t - rem);
    }

    // dFloor < -2^63 implies frac == 0.0. v - dFloor = rem + (v + 2^63).
    const double rem = (-dFloor) - (-kInt64Min);
    if (t < rem)
        return false;
    quint64 hi = 0;
    quint64 lo = 0;
    constexpr quint64 kTwoTo63 = quint64(1) << 63;
    if (!isUnsigned) {
        lo = static_cast<quint64>(sVal) - kTwoTo63;
    } else if (uVal < kTwoTo63) {
        lo = uVal + kTwoTo63;
    } else {
        hi = 1;
        lo = uVal - kTwoTo63;
    }
    return exactIntLeDouble(hi, lo, t - rem);
}

} // namespace

TestSequencer::TestSequencer(RuntimeContext *ctx, QObject *parent) : QObject(parent), m_ctx(ctx)
{
    qRegisterMetaType<State>();
    qRegisterMetaType<Verdict>();
    qRegisterMetaType<StepStatus>();
    qRegisterMetaType<StepRunResult>();
    qRegisterMetaType<SequenceRunReport>();

    m_stepTimer = new QTimer(this);
    m_stepTimer->setSingleShot(true);
    connect(m_stepTimer, &QTimer::timeout, this, &TestSequencer::startNextStep);

    m_delayTimer = new QTimer(this);
    m_delayTimer->setSingleShot(true);
    connect(m_delayTimer, &QTimer::timeout, this, [this]() {
        if (!isRunning() || m_activeIndex < 0)
            return;
        if (m_waitPhase == StepWaitPhase::Delay) {
            m_waitPhase = StepWaitPhase::None;
            const auto &steps = activeStepList();
            const int dur = (m_activeIndex < steps.size()) ? steps.at(m_activeIndex).durationMs : 0;
            completeCurrentStep(StepStatus::Pass, QStringLiteral("%1 ms").arg(dur), QString());
        } else if (m_waitPhase == StepWaitPhase::Settle) {
            m_waitPhase = StepWaitPhase::None;
            evaluateCheckRangeOrExpr();
        } else if (m_waitPhase == StepWaitPhase::RetryDelay) {
            m_waitPhase = StepWaitPhase::None;
            runCurrentStepAttempt();
        }
    });

    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(kPollIntervalMs);
    connect(m_pollTimer, &QTimer::timeout, this, &TestSequencer::evaluateActiveWait);

    m_timeoutTimer = new QTimer(this);
    m_timeoutTimer->setSingleShot(true);
    connect(m_timeoutTimer, &QTimer::timeout, this, &TestSequencer::onActiveWaitTimeout);

    if (m_ctx && m_ctx->projectData()) {
        connect(m_ctx->projectData(), &ProjectData::valuesChanged, this, [this](const Message &values) {
            if (!m_activeWritePoint.isEmpty() && m_waitPhase != StepWaitPhase::WaitPendingDrain &&
                values.contains(m_activeWritePoint)) {
                if (!m_expectWriteAck || m_activeWriteAcked) {
                    m_sampleUpdatedDuringWrite = true;
                }
            }
            if (isRunning() &&
                (m_waitPhase == StepWaitPhase::Readback || m_waitPhase == StepWaitPhase::WaitCondition)) {
                evaluateActiveWait();
            }
        });
    }
    if (m_ctx) {
        for (const QString &proto : {QStringLiteral("ads"), QStringLiteral("mc"),
                                     QStringLiteral("scpi"), QStringLiteral("plugin")}) {
            if (IPointSession *session = m_ctx->pointSession(proto)) {
                connect(session, &IPointSession::writeFinished, this,
                        [this, proto](const QString &id, quint64 sessionGen, bool ok, const QString &err) {
                            onPointSessionWriteFinished(proto, id, sessionGen, ok, err);
                        });
            }
        }
    }
}

TestSequencer::~TestSequencer()
{
    stopAllTimers();
}

void TestSequencer::configureProject(const Project &project, const QString &deploymentId)
{
    ++m_runGeneration;
    if (isRunning()) {
        stopAllTimers();
        resetActiveWriteState();
        m_state = State::Idle;
        m_verdict = Verdict::None;
        m_waitPhase = StepWaitPhase::None;
        m_inCleanup = false;
        m_aborted = false;
        m_activeIndex = -1;
        m_nextIndex = 0;
        emit stateChanged(m_state, m_verdict);
    }

    const QString newProjectName = project.appName;
    const QString newDeploymentId = deploymentId.trimmed();
    const QString logicId = project.logic.value(QStringLiteral("id")).toString().trimmed();
    const QString newProjectKey =
        !newDeploymentId.isEmpty()
            ? newDeploymentId
            : (!logicId.isEmpty() ? logicId : (!project.filePath.isEmpty() ? project.filePath : newProjectName));
    const bool isEmptyProject = newProjectKey.isEmpty() && newProjectName.isEmpty() && project.logic.isEmpty();
    if (isEmptyProject || newProjectKey != m_projectKey || newProjectName != m_projectName) {
        m_history.clear();
    }

    m_projectName = newProjectName;
    m_deploymentId = newDeploymentId;
    m_projectKey = newProjectKey;

    m_pointUnits.clear();
    m_pointDefs.clear();
    for (const QJsonValue &entry : project.logic.value(QStringLiteral("points")).toArray()) {
        const QJsonObject obj = entry.toObject();
        const QString name = obj.value(QStringLiteral("name")).toString();
        const QString unit = obj.value(QStringLiteral("unit")).toString().trimmed();
        if (!name.isEmpty()) {
            m_pointDefs.insert(name, obj);
            if (!unit.isEmpty())
                m_pointUnits.insert(name, unit);
        }
    }

    m_sequences = testSequencesFromLogic(project.logic);
    m_currentReport = {};
    m_state = State::Idle;
    m_verdict = Verdict::None;

    emit sequencesChanged();
    emit stateChanged(m_state, m_verdict);
}

void TestSequencer::setReportOutputDirForTest(const QString &dir)
{
    m_testOutputDir = dir.trimmed();
}

QString TestSequencer::reportOutputDir() const
{
    if (!m_testOutputDir.isEmpty())
        return m_testOutputDir;
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty())
        base = QDir::tempPath() + QStringLiteral("/FluentHMIStudio");
    const QString hashDir =
        m_projectKey.isEmpty()
            ? QStringLiteral("default")
            : QString::fromLatin1(
                  QCryptographicHash::hash(m_projectKey.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
    return QDir(base).filePath(QStringLiteral("test_reports/") + hashDir);
}

QString TestSequencer::pointUnit(const QString &pointName) const
{
    return m_pointUnits.value(pointName);
}

QString TestSequencer::formatStepCriteria(const TestStepDef &step, const QString &unit)
{
    const QString suffix = unit.isEmpty() ? QString() : (QLatin1Char(' ') + unit);
    switch (step.kind) {
    case TestStepKind::WritePoint:
        return QStringLiteral("%1 = %2%3").arg(step.pointName, step.targetValue, suffix);
    case TestStepKind::WaitCondition:
        return step.expression;
    case TestStepKind::CheckRange: {
        QStringList parts;
        if (step.hasMinLimit && step.hasMaxLimit)
            parts.append(QStringLiteral("%1 ∈ [%2, %3]%4")
                             .arg(step.pointName, QString::number(step.minLimit, 'g', 10),
                                  QString::number(step.maxLimit, 'g', 10), suffix));
        else if (step.hasMinLimit)
            parts.append(QStringLiteral("%1 ≥ %2%3")
                             .arg(step.pointName, QString::number(step.minLimit, 'g', 10), suffix));
        else if (step.hasMaxLimit)
            parts.append(QStringLiteral("%1 ≤ %2%3")
                             .arg(step.pointName, QString::number(step.maxLimit, 'g', 10), suffix));
        if (!step.expectedText.trimmed().isEmpty())
            parts.append(QStringLiteral("%1 == %2").arg(step.pointName, step.expectedText.trimmed()));
        return parts.isEmpty() ? step.pointName : parts.join(QStringLiteral(" · "));
    }
    case TestStepKind::Delay:
        return QStringLiteral("%1 ms").arg(step.durationMs);
    case TestStepKind::CaptureVision:
        return step.visionWidgetId.trimmed().isEmpty() ? tr("默认视觉画面") : step.visionWidgetId.trimmed();
    case TestStepKind::CheckExpression: {
        if (step.hasMinLimit && step.hasMaxLimit)
            return QStringLiteral("%1 ∈ [%2, %3]")
                .arg(step.expression, QString::number(step.minLimit, 'g', 10), QString::number(step.maxLimit, 'g', 10));
        if (step.hasMinLimit)
            return QStringLiteral("%1 ≥ %2").arg(step.expression, QString::number(step.minLimit, 'g', 10));
        if (step.hasMaxLimit)
            return QStringLiteral("%1 ≤ %2").arg(step.expression, QString::number(step.maxLimit, 'g', 10));
        return step.expression;
    }
    }
    return {};
}

TestSequencer::StepRunResult TestSequencer::makeInitialStepResult(const TestStepDef &step, bool isCleanup) const
{
    StepRunResult res;
    res.stepId = step.id;
    res.stepName = step.name.trimmed().isEmpty() ? step.id : step.name.trimmed();
    res.kind = step.kind;
    res.isCleanup = isCleanup;
    res.status = step.enabled ? StepStatus::Pending : StepStatus::Skipped;
    res.unit = pointUnit(step.pointName);
    const QString criteria = formatStepCriteria(step, res.unit);
    if (step.kind == TestStepKind::WritePoint || step.kind == TestStepKind::Delay ||
        step.kind == TestStepKind::CaptureVision) {
        res.targetText = criteria;
    } else {
        res.limitText = criteria;
    }
    if (!step.enabled)
        res.detail = tr("已禁用");
    return res;
}

const QList<TestStepDef> &TestSequencer::activeStepList() const
{
    return m_inCleanup ? m_activeSeq.cleanupSteps : m_activeSeq.steps;
}

QList<TestSequencer::StepRunResult> &TestSequencer::activeResultList()
{
    return m_inCleanup ? m_currentReport.cleanupResults : m_currentReport.mainResults;
}

void TestSequencer::stopAllTimers()
{
    if (m_stepTimer)
        m_stepTimer->stop();
    if (m_delayTimer)
        m_delayTimer->stop();
    if (m_pollTimer)
        m_pollTimer->stop();
    if (m_timeoutTimer)
        m_timeoutTimer->stop();
}

void TestSequencer::resetActiveWriteState()
{
    m_activeWritePoint.clear();
    m_activeWriteProto.clear();
    m_activeWriteCardId.clear();
    m_activeWriteSessionGen = 0;
    m_writeDeadlineMs = 0;
    m_preWriteTimestamp = {};
    m_sampleUpdatedDuringWrite = false;
    m_expectWriteAck = false;
    m_activeWriteAcked = false;
    m_activeWriteFailed = false;
    m_activeWriteError.clear();
}

TestSequencer::PointValueKind TestSequencer::pointValueKind(const QString &pointName) const
{
    const QJsonObject point = m_pointDefs.value(pointName);
    if (!point.isEmpty()) {
        if (isProjectParameter(point)) {
            const QString vt = point.value(QStringLiteral("valueType")).toString().trimmed().toLower();
            if (vt == QLatin1String("string") || vt == QLatin1String("text"))
                return PointValueKind::String;
            if (vt == QLatin1String("bool") || vt == QLatin1String("boolean"))
                return PointValueKind::Bool;
            if (vt == QLatin1String("number") || vt == QLatin1String("int") || vt == QLatin1String("integer") ||
                vt == QLatin1String("float") || vt == QLatin1String("double"))
                return PointValueKind::Numeric;
            const QJsonValue init = point.value(QStringLiteral("initialValue"));
            if (init.isString())
                return PointValueKind::String;
            if (init.isBool())
                return PointValueKind::Bool;
            if (init.isDouble())
                return PointValueKind::Numeric;
        } else if (isDeviceDataPoint(point)) {
            const QJsonObject binding = point.value(QStringLiteral("binding")).toObject();
            const QString mode = binding.value(QStringLiteral("parseMode")).toString();
            const auto classifyDataType = [](const QString &rawType) -> PointValueKind {
                const QString dt = rawType.trimmed().toLower();
                if (dt.isEmpty() || dt == QLatin1String("auto"))
                    return PointValueKind::Unknown;
                if (dt == QLatin1String("string") || dt == QLatin1String("wstring") || dt == QLatin1String("char") ||
                    dt == QLatin1String("ascii"))
                    return PointValueKind::String;
                if (dt == QLatin1String("bool") || dt == QLatin1String("boolean"))
                    return PointValueKind::Bool;
                return PointValueKind::Numeric;
            };
            if (mode == ParseMode::Ads)
                return classifyDataType(binding.value(QStringLiteral("ads")).toObject().value(QStringLiteral("dataType")).toString());
            if (mode == ParseMode::Mc)
                return classifyDataType(binding.value(QStringLiteral("mc")).toObject().value(QStringLiteral("dataType")).toString());
            if (mode == ParseMode::Scpi)
                return classifyDataType(binding.value(QStringLiteral("scpi")).toObject().value(QStringLiteral("dataType")).toString());
            if (mode == ParseMode::Plugin)
                return classifyDataType(binding.value(QStringLiteral("plugin")).toObject().value(QStringLiteral("dataType")).toString());
            if (mode == ParseMode::S7)
                return classifyDataType(binding.value(QStringLiteral("s7")).toObject().value(QStringLiteral("dataType")).toString());
            if (mode == ParseMode::OpcUa)
                return classifyDataType(binding.value(QStringLiteral("opcua")).toObject().value(QStringLiteral("dataType")).toString());
            if (mode == ParseMode::Modbus) {
                const QString area = binding.value(QStringLiteral("mbArea")).toString();
                const int bit = binding.value(QStringLiteral("mbBit")).toInt(-1);
                if (area == QStringLiteral("线圈") || area == QStringLiteral("离散输入") || bit >= 0) // i18n: value
                    return PointValueKind::Bool;
                return PointValueKind::Numeric;
            }
            if (mode == ParseMode::CanSignal) {
                if (binding.value(QStringLiteral("canValueType")).toString() == QLatin1String("ASCII"))
                    return PointValueKind::String;
                return PointValueKind::Numeric;
            }
        }
    }
    if (m_ctx && m_ctx->projectData()) {
        const QVariant sampleVal = m_ctx->projectData()->sample(pointName).value;
        if (sampleVal.isValid() && !sampleVal.isNull()) {
            if (sampleVal.typeId() == QMetaType::QString)
                return PointValueKind::String;
            if (sampleVal.typeId() == QMetaType::Bool)
                return PointValueKind::Bool;
            if (sampleVal.typeId() == QMetaType::Int || sampleVal.typeId() == QMetaType::UInt ||
                sampleVal.typeId() == QMetaType::LongLong || sampleVal.typeId() == QMetaType::ULongLong ||
                sampleVal.typeId() == QMetaType::Double || sampleVal.typeId() == QMetaType::Float)
                return PointValueKind::Numeric;
        }
    }
    return PointValueKind::Unknown;
}

QVariant TestSequencer::parseTargetVariantForPoint(const QString &pointName, const QString &raw) const
{
    const PointValueKind kind = pointValueKind(pointName);
    if (kind == PointValueKind::String)
        return QVariant(raw);
    if (kind == PointValueKind::Bool) {
        if (const auto b = bindingBoolean(raw.trimmed()))
            return QVariant(*b);
        return parseTargetVariant(raw);
    }
    if (kind == PointValueKind::Numeric) {
        const QString trimmed = raw.trimmed();
        bool intOk = false;
        const qlonglong iVal = QLocale::c().toLongLong(trimmed, &intOk);
        if (intOk)
            return QVariant(iVal);
        if (!trimmed.startsWith(QLatin1Char('-'))) {
            bool uintOk = false;
            const qulonglong uVal = QLocale::c().toULongLong(trimmed, &uintOk);
            if (uintOk)
                return QVariant(uVal);
        }
        bool dblOk = false;
        const double dVal = QLocale::c().toDouble(trimmed, &dblOk);
        if (dblOk && std::isfinite(dVal))
            return QVariant(dVal);
        return QVariant(trimmed);
    }
    return parseTargetVariant(raw);
}

bool TestSequencer::resolvePointSessionTarget(const QString &pointName, QString *protoOut, QString *cardIdOut) const
{
    const QJsonObject point = m_pointDefs.value(pointName);
    if (point.isEmpty() || !isDeviceDataPoint(point))
        return false;
    const QJsonObject binding = point.value(QStringLiteral("binding")).toObject();
    const QString mode = binding.value(QStringLiteral("parseMode")).toString();
    QString proto;
    if (mode == ParseMode::Ads)
        proto = QStringLiteral("ads");
    else if (mode == ParseMode::Mc)
        proto = QStringLiteral("mc");
    else if (mode == ParseMode::Scpi)
        proto = QStringLiteral("scpi");
    else if (mode == ParseMode::Plugin)
        proto = QStringLiteral("plugin");
    else
        return false;

    QString cardId = binding.value(QStringLiteral("sourceCardId")).toString().trimmed();
    if (cardId.isEmpty() && m_ctx) {
        const QJsonObject props = automationWriteProperties(point);
        if (!props.isEmpty()) {
            if (const auto resolved = m_ctx->pointWriteProperties(props, u"LineEdit", nullptr)) {
                cardId = resolved->value(QStringLiteral("commandTargetId")).toString().trimmed();
            }
        }
    }
    if (protoOut)
        *protoOut = proto;
    if (cardIdOut)
        *cardIdOut = cardId;
    return true;
}

bool TestSequencer::start(const QString &sequenceId, const QString &serialNumber, const QString &operatorName,
                          QString *error)
{
    auto fail = [&](const QString &msg) {
        if (error)
            *error = msg;
        return false;
    };
    if (isRunning())
        return fail(tr("当前已有测试序列正在运行"));

    const auto it = std::find_if(m_sequences.cbegin(), m_sequences.cend(),
                                 [&](const TestSequenceDef &s) { return s.id == sequenceId; });
    if (it == m_sequences.cend())
        return fail(tr("未找到指定的测试序列：%1").arg(sequenceId));

    const TestSequenceDef seq = *it;
    const QString seqLabel = seq.name.trimmed().isEmpty() ? seq.id : seq.name.trimmed();

    if (m_ctx && m_ctx->accessController() && m_ctx->accessController()->isEnabled()) {
        m_ctx->accessController()->checkInactivityTimeout();
        if (!m_ctx->accessController()->isAuthorized(AccessRole::Operator)) {
            const QString msg = tr("当前角色权限不足，需要操作员及以上权限才能启动测试序列");
            m_ctx->recordAuditEvent(QStringLiteral("test_sequence.start"), seqLabel, {}, serialNumber.trimmed(),
                                    WriteOutcome::Denied, msg);
            return fail(msg);
        }
    }

    if (std::none_of(seq.steps.cbegin(), seq.steps.cend(), [](const TestStepDef &s) { return s.enabled; }))
        return fail(tr("测试序列 %1 没有已启用的主测试步骤").arg(seqLabel));

    const QString cleanSn = serialNumber.trimmed();
    if (seq.requireSerialNumber && cleanSn.isEmpty())
        return fail(tr("请先输入或扫描产品序列号 (SN)"));
    if (!seq.serialPattern.isEmpty() && !cleanSn.isEmpty()) {
        const QRegularExpression rx(seq.serialPattern);
        if (!rx.isValid())
            return fail(tr("序列号校验正则无效：%1").arg(rx.errorString()));
        const QRegularExpressionMatch match = rx.match(cleanSn);
        if (!match.hasMatch() || match.capturedLength() != cleanSn.size())
            return fail(tr("产品序列号格式不符合要求 (%1)").arg(seq.serialPattern));
    }

    stopAllTimers();
    resetActiveWriteState();
    const quint64 gen = ++m_runGeneration;
    m_activeSeq = seq;
    m_inCleanup = false;
    m_aborted = false;
    m_abortReason.clear();
    m_nextIndex = 0;
    m_activeIndex = -1;
    m_currentAttempt = 0;
    m_waitPhase = StepWaitPhase::None;

    QString opName = operatorName.trimmed();
    if (opName.isEmpty() && m_ctx && m_ctx->accessController())
        opName = roleDisplayName(m_ctx->accessController()->currentRole());

    m_currentReport = {};
    m_currentReport.runId = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8).toUpper();
    m_currentReport.projectName = m_projectName;
    m_currentReport.sequenceId = seq.id;
    m_currentReport.sequenceName = seqLabel;
    m_currentReport.serialNumber = cleanSn;
    m_currentReport.operatorName = opName;
    m_currentReport.verdict = Verdict::Running;
    m_currentReport.startedAtMs = QDateTime::currentMSecsSinceEpoch();

    m_currentReport.mainResults.reserve(seq.steps.size());
    for (const TestStepDef &step : seq.steps)
        m_currentReport.mainResults.append(makeInitialStepResult(step, false));
    m_currentReport.cleanupResults.reserve(seq.cleanupSteps.size());
    for (const TestStepDef &step : seq.cleanupSteps)
        m_currentReport.cleanupResults.append(makeInitialStepResult(step, true));

    m_state = State::Running;
    m_verdict = Verdict::Running;

    if (m_ctx) {
        m_ctx->recordAuditEvent(QStringLiteral("test_sequence.start"), seqLabel, {}, cleanSn, WriteOutcome::Submitted,
                                tr("开始执行测试序列 %1 (SN: %2)").arg(seqLabel, cleanSn));
        if (m_runGeneration != gen || !isRunning())
            return true;
    }

    emit stateChanged(m_state, m_verdict);
    if (m_runGeneration != gen || !isRunning())
        return true;
    scheduleNextStep(0);
    return true;
}

void TestSequencer::abort(const QString &reason)
{
    // Idempotent during Cleanup: never skip remaining safety cleanup steps!
    if (m_state != State::Running)
        return;

    const quint64 gen = m_runGeneration;
    stopAllTimers();
    resetActiveWriteState();
    m_waitPhase = StepWaitPhase::None;
    m_aborted = true;
    const QString abortMsg = reason.trimmed().isEmpty() ? tr("操作员中止测试") : reason.trimmed();
    if (m_abortReason.isEmpty())
        m_abortReason = abortMsg;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    const int activeIdx = m_activeIndex;
    m_activeIndex = -1;
    if (activeIdx >= 0 && activeIdx < m_currentReport.mainResults.size()) {
        StepRunResult snapshot;
        {
            StepRunResult &cur = m_currentReport.mainResults[activeIdx];
            cur.status = StepStatus::Aborted;
            cur.finishedAtMs = now;
            cur.durationMs = cur.startedAtMs > 0 ? std::max<qint64>(0, now - cur.startedAtMs) : 0;
            cur.detail = abortMsg;
            snapshot = cur;
        }
        emit stepUpdated(activeIdx, false, snapshot);
        if (m_runGeneration != gen || m_state != State::Running)
            return;
    }

    const int skipStart = std::max(activeIdx + 1, m_nextIndex);
    const int mainCount = int(m_currentReport.mainResults.size());
    for (int i = skipStart; i < mainCount; ++i) {
        if (m_runGeneration != gen || m_state != State::Running)
            return;
        if (i >= m_currentReport.mainResults.size())
            break;
        if (m_currentReport.mainResults[i].status == StepStatus::Pending) {
            StepRunResult snapshot;
            {
                StepRunResult &item = m_currentReport.mainResults[i];
                item.status = StepStatus::Skipped;
                item.detail = abortMsg;
                snapshot = item;
            }
            emit stepUpdated(i, false, snapshot);
            if (m_runGeneration != gen || m_state != State::Running)
                return;
        }
    }

    enterCleanup();
}

void TestSequencer::stopForTeardown(const QString &reason)
{
    stopAllTimers();
    resetActiveWriteState();
    m_waitPhase = StepWaitPhase::None;

    if (!isRunning()) {
        ++m_runGeneration;
        return;
    }

    ++m_runGeneration;
    const State prevState = m_state;
    const int prevActiveIndex = m_activeIndex;
    const int prevNextIndex = m_nextIndex;
    const QList<TestStepDef> cleanupStepsSnapshot = m_activeSeq.cleanupSteps;

    m_aborted = true;
    const QString stopMsg = reason.trimmed().isEmpty() ? tr("运行已停止") : reason.trimmed();
    if (m_abortReason.isEmpty())
        m_abortReason = stopMsg;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (prevState == State::Running) {
        if (prevActiveIndex >= 0 && prevActiveIndex < m_currentReport.mainResults.size()) {
            auto &cur = m_currentReport.mainResults[prevActiveIndex];
            cur.status = StepStatus::Aborted;
            cur.finishedAtMs = now;
            cur.durationMs = cur.startedAtMs > 0 ? std::max<qint64>(0, now - cur.startedAtMs) : 0;
            cur.detail = stopMsg;
        }
        const int skipStart = std::max(prevActiveIndex + 1, prevNextIndex);
        for (int i = skipStart; i < m_currentReport.mainResults.size(); ++i) {
            if (m_currentReport.mainResults[i].status == StepStatus::Pending) {
                m_currentReport.mainResults[i].status = StepStatus::Skipped;
                m_currentReport.mainResults[i].detail = stopMsg;
            }
        }
    } else if (prevState == State::Cleanup) {
        if (prevActiveIndex >= 0 && prevActiveIndex < m_currentReport.cleanupResults.size()) {
            auto &cur = m_currentReport.cleanupResults[prevActiveIndex];
            cur.status = StepStatus::Aborted;
            cur.finishedAtMs = now;
            cur.durationMs = cur.startedAtMs > 0 ? std::max<qint64>(0, now - cur.startedAtMs) : 0;
            cur.detail = stopMsg;
        }
    }

    // Transition out of running BEFORE synchronous cleanup writes so no reentrancy can occur.
    m_inCleanup = false;
    m_activeIndex = -1;
    m_nextIndex = 0;
    m_state = State::Completed;
    m_verdict = Verdict::Aborted;

    const int cleanupStart = (prevState == State::Cleanup) ? std::max(prevActiveIndex + 1, prevNextIndex) : 0;
    const bool canDispatchWrites = m_ctx && m_ctx->isActive();
    for (int i = cleanupStart; i < cleanupStepsSnapshot.size(); ++i) {
        const TestStepDef &step = cleanupStepsSnapshot.at(i);
        if (!step.enabled)
            continue;
        if (canDispatchWrites && step.kind == TestStepKind::WritePoint) {
            const QVariant parsedTarget = parseTargetVariantForPoint(step.pointName, step.targetValue);
            QString writeErr;
            const bool ok = m_ctx->writeDataPointFromSequencer(step.pointName, parsedTarget, true, &writeErr);
            if (i < m_currentReport.cleanupResults.size()) {
                auto &res = m_currentReport.cleanupResults[i];
                res.status = ok ? StepStatus::Pass : StepStatus::Fail;
                res.measuredText = ok ? step.targetValue.trimmed() : QString();
                res.detail = ok ? tr("停止时安全复位已下发") : (writeErr.isEmpty() ? stopMsg : writeErr);
                res.finishedAtMs = QDateTime::currentMSecsSinceEpoch();
                res.attempts = std::max(1, res.attempts);
            }
        } else if (i < m_currentReport.cleanupResults.size() &&
                   m_currentReport.cleanupResults[i].status == StepStatus::Pending) {
            m_currentReport.cleanupResults[i].status = StepStatus::Skipped;
            m_currentReport.cleanupResults[i].detail = stopMsg;
        }
    }

    int passed = 0;
    int failed = 0;
    int skipped = 0;
    const auto tally = [&](const QList<StepRunResult> &list) {
        for (const StepRunResult &r : list) {
            if (r.status == StepStatus::Pass)
                ++passed;
            else if (r.status == StepStatus::Fail)
                ++failed;
            else if (r.status == StepStatus::Skipped)
                ++skipped;
        }
    };
    tally(m_currentReport.mainResults);
    tally(m_currentReport.cleanupResults);

    const qint64 doneMs = QDateTime::currentMSecsSinceEpoch();
    m_currentReport.finishedAtMs = doneMs;
    m_currentReport.durationMs =
        m_currentReport.startedAtMs > 0 ? std::max<qint64>(0, doneMs - m_currentReport.startedAtMs) : 0;
    m_currentReport.passedCount = passed;
    m_currentReport.failedCount = failed;
    m_currentReport.skippedCount = skipped;
    m_currentReport.verdict = Verdict::Aborted;

    emit stateChanged(m_state, m_verdict);
}

void TestSequencer::scheduleNextStep(int delayMs)
{
    if (!isRunning() || !m_stepTimer)
        return;
    m_stepTimer->start(std::max(0, delayMs));
}

void TestSequencer::startNextStep()
{
    if (!isRunning())
        return;

    const quint64 gen = m_runGeneration;
    while (m_nextIndex < activeStepList().size() && !activeStepList().at(m_nextIndex).enabled) {
        const int skippedIdx = m_nextIndex++;
        StepRunResult snapshot;
        {
            StepRunResult &res = activeResultList()[skippedIdx];
            res.status = StepStatus::Skipped;
            res.detail = tr("已禁用");
            snapshot = res;
        }
        emit stepUpdated(skippedIdx, m_inCleanup, snapshot);
        if (m_runGeneration != gen || !isRunning())
            return;
    }

    if (m_nextIndex >= activeStepList().size()) {
        if (!m_inCleanup) {
            enterCleanup();
        } else {
            finishRun();
        }
        return;
    }

    m_activeIndex = m_nextIndex++;
    m_currentAttempt = 0;
    m_lastMeasured.clear();
    m_lastDetail.clear();
    resetActiveWriteState();

    StepRunResult snapshot;
    {
        StepRunResult &res = activeResultList()[m_activeIndex];
        res.status = StepStatus::Running;
        res.startedAtMs = QDateTime::currentMSecsSinceEpoch();
        res.finishedAtMs = 0;
        res.durationMs = 0;
        res.attempts = 0;
        res.measuredText.clear();
        res.detail.clear();
        snapshot = res;
    }
    emit stepUpdated(m_activeIndex, m_inCleanup, snapshot);
    if (m_runGeneration != gen || !isRunning())
        return;

    runCurrentStepAttempt();
}

void TestSequencer::runCurrentStepAttempt()
{
    if (!isRunning() || m_activeIndex < 0)
        return;

    if (m_activeIndex >= activeStepList().size())
        return;

    const TestStepDef step = activeStepList().at(m_activeIndex);
    activeResultList()[m_activeIndex].attempts = ++m_currentAttempt;
    m_waitPhase = StepWaitPhase::None;
    m_lastMeasured.clear();
    m_lastDetail.clear();
    resetActiveWriteState();

    switch (step.kind) {
    case TestStepKind::WritePoint: {
        if (!m_ctx) {
            completeCurrentStep(StepStatus::Fail, {}, tr("运行时上下文不可用"));
            return;
        }
        const QJsonObject pointDef = m_pointDefs.value(step.pointName);
        const bool isParam = isProjectParameter(pointDef);
        const int totalTimeoutMs = std::clamp(step.timeoutMs, 50, 600000);
        m_writeDeadlineMs = QDateTime::currentMSecsSinceEpoch() + totalTimeoutMs;

        QString writeProto;
        QString writeCardId;
        const bool usesPointSession = !isParam && resolvePointSessionTarget(step.pointName, &writeProto, &writeCardId);

        m_activeWritePoint = step.pointName;
        m_activeWriteProto = usesPointSession ? writeProto : QString();
        m_activeWriteCardId = usesPointSession ? writeCardId : QString();
        m_activeWriteSessionGen = 0;

        if (usesPointSession && !writeCardId.isEmpty()) {
            if (IPointSession *session = m_ctx->pointSession(writeProto)) {
                const quint64 sess = session->sendSession(writeCardId);
                m_activeWriteSessionGen = sess;
                if (sess > 0 && session->hasPendingWrites(writeCardId, sess)) {
                    m_waitPhase = StepWaitPhase::WaitPendingDrain;
                    m_lastDetail = tr("等待前置写入队列排空…");
                    m_timeoutTimer->start(totalTimeoutMs);
                    m_pollTimer->start();
                    return;
                }
            }
        }

        dispatchActiveWritePoint();
        return;
    }

    case TestStepKind::WaitCondition: {
        bool valid = false;
        bool usesValue = false;
        Expression::references(step.expression, &valid, &usesValue);
        if (!valid || usesValue) {
            completeCurrentStep(StepStatus::Fail, {}, tr("等待条件表达式语法无效：%1").arg(step.expression));
            return;
        }
        m_waitPhase = StepWaitPhase::WaitCondition;
        m_timeoutTimer->start(std::clamp(step.timeoutMs, 50, 600000));
        m_pollTimer->start();
        evaluateActiveWait();
        return;
    }

    case TestStepKind::CheckRange:
    case TestStepKind::CheckExpression: {
        if (step.settleMs > 0) {
            m_waitPhase = StepWaitPhase::Settle;
            m_delayTimer->start(step.settleMs);
            return;
        }
        evaluateCheckRangeOrExpr();
        return;
    }

    case TestStepKind::Delay: {
        const int dur = std::max(1, step.durationMs);
        m_waitPhase = StepWaitPhase::Delay;
        m_delayTimer->start(dur);
        return;
    }

    case TestStepKind::CaptureVision: {
        if (!m_ctx) {
            completeCurrentStep(StepStatus::Fail, {}, tr("运行时上下文不可用"));
            return;
        }
        VisionViewWidget *vision = nullptr;
        const QString targetId = step.visionWidgetId.trimmed();
        if (!targetId.isEmpty()) {
            vision = qobject_cast<VisionViewWidget *>(m_ctx->registeredWidget(targetId));
        } else {
            for (HmiWidget *w : m_ctx->registeredWidgets()) {
                if (auto *cand = qobject_cast<VisionViewWidget *>(w)) {
                    vision = cand;
                    break;
                }
            }
        }
        if (!vision) {
            completeCurrentStep(StepStatus::Fail, {},
                                targetId.isEmpty() ? tr("未找到视觉画面控件")
                                                   : tr("未找到视觉画面控件：%1").arg(targetId));
            return;
        }
        if (step.requireLiveFrame && !vision->hasLiveRuntimeFrame()) {
            completeCurrentStep(StepStatus::Fail, {}, tr("视觉画面尚未收到实时视频帧"));
            return;
        }
        QImage frame = vision->currentFrame();
        if (frame.isNull()) {
            completeCurrentStep(StepStatus::Fail, {}, tr("视觉画面当前无有效图像帧"));
            return;
        }
        if (frame.width() > kMaxSnapshotWidth)
            frame = frame.scaledToWidth(kMaxSnapshotWidth, Qt::SmoothTransformation);
        QByteArray pngBytes;
        QBuffer buffer(&pngBytes);
        buffer.open(QIODevice::WriteOnly);
        if (!frame.save(&buffer, "PNG") || pngBytes.isEmpty()) {
            completeCurrentStep(StepStatus::Fail, {}, tr("视觉抓拍 PNG 编码失败"));
            return;
        }
        if (m_activeIndex >= 0 && m_activeIndex < activeResultList().size()) {
            activeResultList()[m_activeIndex].snapshotPng = pngBytes;
            activeResultList()[m_activeIndex].snapshotFileName =
                sanitizeFileToken(step.id, QStringLiteral("vision")) + QStringLiteral(".png");
        }
        const QString measured =
            QStringLiteral("%1×%2 PNG (%3 KB)").arg(frame.width()).arg(frame.height()).arg((pngBytes.size() + 1023) / 1024);
        completeCurrentStep(StepStatus::Pass, measured, vision->verdictText());
        return;
    }
    }
}

void TestSequencer::dispatchActiveWritePoint()
{
    if (!isRunning() || m_activeIndex < 0 || m_activeIndex >= activeStepList().size())
        return;
    if (!m_ctx) {
        resetActiveWriteState();
        completeCurrentStep(StepStatus::Fail, {}, tr("运行时上下文不可用"));
        return;
    }

    const quint64 gen = m_runGeneration;
    const TestStepDef step = activeStepList().at(m_activeIndex);
    const QVariant parsedTarget = parseTargetVariantForPoint(step.pointName, step.targetValue);
    const QJsonObject pointDef = m_pointDefs.value(step.pointName);
    const bool isParam = isProjectParameter(pointDef);
    const bool usesPointSession = !isParam && !m_activeWriteProto.isEmpty();

    const int totalTimeoutMs = std::clamp(step.timeoutMs, 50, 600000);
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const int remainingTimeoutMs =
        (m_writeDeadlineMs > 0) ? std::clamp(int(m_writeDeadlineMs - nowMs), 50, totalTimeoutMs) : totalTimeoutMs;

    if (usesPointSession && !m_activeWriteCardId.isEmpty()) {
        if (IPointSession *session = m_ctx->pointSession(m_activeWriteProto)) {
            const quint64 sess = session->sendSession(m_activeWriteCardId);
            m_activeWriteSessionGen = sess;
            if (sess > 0 && session->hasPendingWrites(m_activeWriteCardId, sess)) {
                m_waitPhase = StepWaitPhase::WaitPendingDrain;
                m_lastDetail = tr("等待前置写入队列排空…");
                if (!m_timeoutTimer->isActive())
                    m_timeoutTimer->start(remainingTimeoutMs);
                if (!m_pollTimer->isActive())
                    m_pollTimer->start();
                return;
            }
        }
    }

    m_preWriteTimestamp =
        m_ctx->projectData() ? m_ctx->projectData()->sample(step.pointName).timestamp : QDateTime{};
    m_sampleUpdatedDuringWrite = false;
    m_expectWriteAck = false;
    m_activeWriteAcked = false;
    m_activeWriteFailed = false;
    m_activeWriteError.clear();

    QString writeErr;
    bool writeOk = false;
    {
        const QScopedValueRollback<bool> dispatchGuard(m_inWriteDispatch, true);
        writeOk = m_ctx->writeDataPointFromSequencer(step.pointName, parsedTarget, m_inCleanup, &writeErr);
    }
    if (m_runGeneration != gen || !isRunning())
        return;

    if (!writeOk) {
        resetActiveWriteState();
        completeCurrentStep(StepStatus::Fail, {},
                            writeErr.isEmpty() ? tr("写入数据点 %1 失败").arg(step.pointName) : writeErr);
        return;
    }
    if (m_activeWriteFailed) {
        const QString err = m_activeWriteError;
        resetActiveWriteState();
        completeCurrentStep(StepStatus::Fail, {},
                            err.isEmpty() ? tr("写入数据点 %1 被设备拒绝").arg(step.pointName) : err);
        return;
    }

    if (isParam) {
        // Local project parameters update synchronously (even if value was unchanged).
        m_sampleUpdatedDuringWrite = true;
    }

    bool hasPendingSessionWrite = false;
    if (!isParam && !m_sampleUpdatedDuringWrite && usesPointSession && !m_activeWriteAcked) {
        if (IPointSession *session = m_ctx->pointSession(m_activeWriteProto)) {
            hasPendingSessionWrite =
                m_activeWriteCardId.isEmpty() ||
                session->hasPendingWrites(m_activeWriteCardId, m_activeWriteSessionGen);
        }
    }
    m_expectWriteAck = hasPendingSessionWrite;

    if (!step.verifyReadback) {
        if (hasPendingSessionWrite) {
            m_waitPhase = StepWaitPhase::WriteAck;
            m_timeoutTimer->start(remainingTimeoutMs);
            return;
        }
        resetActiveWriteState();
        completeCurrentStep(StepStatus::Pass, step.targetValue.trimmed(), tr("已下发"));
        return;
    }

    m_expectedReadback = parsedTarget;
    m_waitPhase = StepWaitPhase::Readback;
    m_timeoutTimer->start(remainingTimeoutMs);
    m_pollTimer->start();
    if (m_sampleUpdatedDuringWrite)
        evaluateActiveWait();
}

void TestSequencer::onPointSessionWriteFinished(const QString &proto, const QString &id, quint64 sessionGen, bool ok,
                                                const QString &err)
{
    if (m_activeWritePoint.isEmpty() || m_activeWriteProto.isEmpty())
        return;
    if (proto != m_activeWriteProto)
        return;
    if (!m_activeWriteCardId.isEmpty() && id != m_activeWriteCardId)
        return;

    if (m_waitPhase == StepWaitPhase::WaitPendingDrain) {
        if (!isRunning() || m_activeIndex < 0)
            return;
        // Ignore earlier unrelated write's ok/err; dispatch our step's write once the FIFO queue is drained.
        IPointSession *session = m_ctx ? m_ctx->pointSession(m_activeWriteProto) : nullptr;
        const quint64 curSess =
            (session && !m_activeWriteCardId.isEmpty()) ? session->sendSession(m_activeWriteCardId) : 0;
        if (!session || curSess == 0 || !session->hasPendingWrites(m_activeWriteCardId, curSess)) {
            m_pollTimer->stop();
            m_timeoutTimer->stop();
            m_waitPhase = StepWaitPhase::None;
            dispatchActiveWritePoint();
        } else {
            m_activeWriteSessionGen = curSess;
        }
        return;
    }

    if (m_activeWriteSessionGen != 0 && sessionGen != 0 && sessionGen != m_activeWriteSessionGen)
        return;

    if (m_inWriteDispatch) {
        if (ok) {
            m_activeWriteAcked = true;
        } else {
            m_activeWriteFailed = true;
            m_activeWriteError = err;
        }
        return;
    }

    if (!isRunning() || m_activeIndex < 0)
        return;

    if (!ok) {
        m_activeWriteFailed = true;
        m_activeWriteError = err;
        if (m_waitPhase == StepWaitPhase::WriteAck || m_waitPhase == StepWaitPhase::Readback) {
            m_pollTimer->stop();
            m_timeoutTimer->stop();
            m_waitPhase = StepWaitPhase::None;
            const QString failMsg = err.isEmpty() ? tr("设备写入失败") : err;
            const QString measured = m_lastMeasured;
            resetActiveWriteState();
            completeCurrentStep(StepStatus::Fail, measured, failMsg);
        }
        return;
    }

    m_activeWriteAcked = true;
    if (m_waitPhase == StepWaitPhase::WriteAck) {
        m_pollTimer->stop();
        m_timeoutTimer->stop();
        m_waitPhase = StepWaitPhase::None;
        const QString targetVal =
            (m_activeIndex >= 0 && m_activeIndex < activeStepList().size())
                ? activeStepList().at(m_activeIndex).targetValue.trimmed()
                : QString();
        resetActiveWriteState();
        completeCurrentStep(StepStatus::Pass, targetVal, tr("设备写入应答成功"));
        return;
    }

    if (m_waitPhase == StepWaitPhase::Readback) {
        if (!m_sampleUpdatedDuringWrite && m_ctx && m_ctx->projectData()) {
            const QDateTime curTs = m_ctx->projectData()->sample(m_activeWritePoint).timestamp;
            if (curTs.isValid())
                m_preWriteTimestamp = curTs;
        }
        evaluateActiveWait();
    }
}

void TestSequencer::evaluateActiveWait()
{
    if (!isRunning() || m_activeIndex < 0 || !m_ctx || !m_ctx->projectData())
        return;

    if (m_activeIndex >= activeStepList().size())
        return;
    const TestStepDef step = activeStepList().at(m_activeIndex);

    if (m_waitPhase == StepWaitPhase::WaitPendingDrain) {
        IPointSession *session = m_ctx->pointSession(m_activeWriteProto);
        const quint64 curSess =
            (session && !m_activeWriteCardId.isEmpty()) ? session->sendSession(m_activeWriteCardId) : 0;
        if (!session || curSess == 0 || !session->hasPendingWrites(m_activeWriteCardId, curSess)) {
            m_pollTimer->stop();
            m_timeoutTimer->stop();
            m_waitPhase = StepWaitPhase::None;
            dispatchActiveWritePoint();
        } else {
            m_activeWriteSessionGen = curSess;
        }
        return;
    }

    if (m_waitPhase == StepWaitPhase::Readback) {
        if (m_activeWriteFailed) {
            m_pollTimer->stop();
            m_timeoutTimer->stop();
            m_waitPhase = StepWaitPhase::None;
            const QString failMsg = m_activeWriteError.isEmpty() ? tr("设备写入失败") : m_activeWriteError;
            const QString measured = m_lastMeasured;
            resetActiveWriteState();
            completeCurrentStep(StepStatus::Fail, measured, failMsg);
            return;
        }
        if (m_expectWriteAck && !m_activeWriteAcked) {
            m_lastDetail = tr("等待设备写入应答…");
            return;
        }
        const DataPointSample sample = m_ctx->projectData()->sample(step.pointName);
        if (sample.quality == DataQuality::Current) {
            const bool hasFreshSample =
                m_sampleUpdatedDuringWrite ||
                (sample.timestamp.isValid() &&
                 (!m_preWriteTimestamp.isValid() || sample.timestamp > m_preWriteTimestamp));
            if (!hasFreshSample) {
                m_lastDetail = tr("等待设备回读更新…");
                return;
            }
            m_lastMeasured = formatMeasuredValue(sample.value);
            if (matchesReadback(sample.value, m_expectedReadback, step.targetValue, step.readbackTolerance)) {
                m_pollTimer->stop();
                m_timeoutTimer->stop();
                m_waitPhase = StepWaitPhase::None;
                const QString measured = m_lastMeasured;
                resetActiveWriteState();
                completeCurrentStep(StepStatus::Pass, measured, tr("回读验证通过"));
                return;
            }
            m_lastDetail = tr("期望 %1，当前回读 %2").arg(step.targetValue.trimmed(), m_lastMeasured);
        } else {
            m_lastDetail = tr("回读数据点未就绪 (%1)").arg(dataQualityText(sample.quality));
        }
        return;
    }

    if (m_waitPhase == StepWaitPhase::WaitCondition) {
        const QVariant val = m_ctx->projectData()->evaluateExpression(step.expression);
        if (val.isValid()) {
            m_lastMeasured = formatMeasuredValue(val);
            if (isTruthy(val)) {
                m_pollTimer->stop();
                m_timeoutTimer->stop();
                m_waitPhase = StepWaitPhase::None;
                completeCurrentStep(StepStatus::Pass, m_lastMeasured, tr("条件已满足"));
                return;
            }
            m_lastDetail = tr("条件未满足（当前值 %1）").arg(m_lastMeasured);
        } else {
            m_lastDetail = tr("表达式依赖数据点未就绪");
        }
    }
}

void TestSequencer::onActiveWaitTimeout()
{
    if (!isRunning() || m_activeIndex < 0)
        return;
    m_pollTimer->stop();
    const StepWaitPhase phase = m_waitPhase;
    m_waitPhase = StepWaitPhase::None;

    const int timeoutMs = (m_activeIndex < activeStepList().size()) ? activeStepList().at(m_activeIndex).timeoutMs : 0;
    QString detail;
    if (phase == StepWaitPhase::WaitPendingDrain) {
        detail = tr("等待前置写入队列排空超时 (%1 ms)").arg(timeoutMs);
    } else if (phase == StepWaitPhase::WriteAck) {
        detail = tr("等待设备写入应答超时 (%1 ms)").arg(timeoutMs);
    } else if (phase == StepWaitPhase::Readback) {
        detail = m_lastDetail.isEmpty()
                     ? tr("回读验证超时 (%1 ms)").arg(timeoutMs)
                     : tr("回读验证超时 (%1 ms)：%2").arg(timeoutMs).arg(m_lastDetail);
    } else {
        detail = m_lastDetail.isEmpty()
                     ? tr("等待条件超时 (%1 ms)").arg(timeoutMs)
                     : tr("等待条件超时 (%1 ms)：%2").arg(timeoutMs).arg(m_lastDetail);
    }
    const QString measured = m_lastMeasured;
    resetActiveWriteState();
    completeCurrentStep(StepStatus::Fail, measured, detail);
}

void TestSequencer::evaluateCheckRangeOrExpr()
{
    if (!isRunning() || m_activeIndex < 0)
        return;
    if (!m_ctx || !m_ctx->projectData()) {
        completeCurrentStep(StepStatus::Fail, {}, tr("运行时数据上下文不可用"));
        return;
    }

    if (m_activeIndex >= activeStepList().size())
        return;
    const TestStepDef step = activeStepList().at(m_activeIndex);

    if (step.kind == TestStepKind::CheckRange) {
        const DataPointSample sample = m_ctx->projectData()->sample(step.pointName);
        if (sample.quality != DataQuality::Current) {
            completeCurrentStep(StepStatus::Fail, {},
                                tr("数据点 %1 未就绪 (%2)").arg(step.pointName, dataQualityText(sample.quality)));
            return;
        }
        const QString measured = formatMeasuredValue(sample.value);
        const QString expected = step.expectedText.trimmed();
        const bool hasNumericLimits = step.hasMinLimit || step.hasMaxLimit;
        const bool hasExpectedText = !expected.isEmpty();

        if (hasNumericLimits) {
            const auto num = bindingFloat(sample.value);
            if (!num || !std::isfinite(*num)) {
                completeCurrentStep(StepStatus::Fail, measured, tr("实测值无法解析为有效数值：%1").arg(measured));
                return;
            }
            const bool minOk = !step.hasMinLimit || (*num >= step.minLimit);
            const bool maxOk = !step.hasMaxLimit || (*num <= step.maxLimit);
            if (!minOk || !maxOk) {
                const QString reason = !minOk
                                           ? tr("低于下限 %1").arg(QString::number(step.minLimit, 'g', 10))
                                           : tr("超出上限 %1").arg(QString::number(step.maxLimit, 'g', 10));
                completeCurrentStep(StepStatus::Fail, measured, reason);
                return;
            }
        }

        if (hasExpectedText) {
            const PointValueKind kind = pointValueKind(step.pointName);
            const bool isBoolPoint = sample.value.typeId() == QMetaType::Bool || kind == PointValueKind::Bool;
            bool textOk = false;
            if (isBoolPoint) {
                const auto expBool = bindingBoolean(expected);
                const auto actBool = bindingBoolean(sample.value);
                if (expBool && actBool) {
                    textOk = (*expBool == *actBool);
                } else {
                    textOk = (measured.trimmed() == expected || sample.value.toString().trimmed() == expected);
                }
            } else if (kind != PointValueKind::String && sample.value.typeId() != QMetaType::QString) {
                qint64 expS = 0;
                quint64 expU = 0;
                bool expUnsigned = false;
                const bool expIsExactInt = parseExactIntegerText(expected, &expS, &expU, &expUnsigned);

                qint64 actS = 0;
                quint64 actU = 0;
                bool actUnsigned = false;
                const bool actIsExactInt = extractExactInteger(sample.value, &actS, &actU, &actUnsigned);

                if (expIsExactInt && actIsExactInt) {
                    textOk = exactIntegersMatch(actUnsigned, actS, actU, expUnsigned, expS, expU, 0.0);
                } else if (!expIsExactInt && looksLikeIntegerLiteral(expected)) {
                    textOk = false;
                } else if (expIsExactInt) {
                    const auto actNum = bindingFloat(sample.value);
                    if (actNum)
                        textOk = exactIntEqualsDouble(expUnsigned, expS, expU, *actNum, 1e-9);
                } else if (actIsExactInt) {
                    bool expOk = false;
                    const double expNum = QLocale::c().toDouble(expected, &expOk);
                    if (expOk)
                        textOk = exactIntEqualsDouble(actUnsigned, actS, actU, expNum, 1e-9);
                } else {
                    bool expOk = false;
                    const double expNum = QLocale::c().toDouble(expected, &expOk);
                    const auto actNum = bindingFloat(sample.value);
                    if (expOk && std::isfinite(expNum) && actNum && std::isfinite(*actNum)) {
                        textOk = (std::abs(*actNum - expNum) <= 1e-9);
                    } else if (kind != PointValueKind::Numeric) {
                        textOk = (measured.trimmed() == expected || sample.value.toString().trimmed() == expected);
                    }
                }
            } else {
                textOk = (measured.trimmed() == expected || sample.value.toString().trimmed() == expected);
            }
            if (!textOk) {
                completeCurrentStep(StepStatus::Fail, measured, tr("期望 %1，实测 %2").arg(expected, measured));
                return;
            }
        }

        completeCurrentStep(StepStatus::Pass, measured, QString());
        return;
    }

    if (step.kind == TestStepKind::CheckExpression) {
        bool valid = false;
        bool usesValue = false;
        Expression::references(step.expression, &valid, &usesValue);
        if (!valid || usesValue) {
            completeCurrentStep(StepStatus::Fail, {}, tr("表达式语法无效：%1").arg(step.expression));
            return;
        }
        const QVariant val = m_ctx->projectData()->evaluateExpression(step.expression);
        if (!val.isValid()) {
            completeCurrentStep(StepStatus::Fail, {}, tr("表达式求值失败或依赖点位未就绪"));
            return;
        }
        const QString measured = formatMeasuredValue(val);
        if (step.hasMinLimit || step.hasMaxLimit) {
            const auto num = bindingFloat(val);
            if (!num || !std::isfinite(*num)) {
                completeCurrentStep(StepStatus::Fail, measured, tr("表达式结果不是有效数值"));
                return;
            }
            const bool minOk = !step.hasMinLimit || (*num >= step.minLimit);
            const bool maxOk = !step.hasMaxLimit || (*num <= step.maxLimit);
            completeCurrentStep((minOk && maxOk) ? StepStatus::Pass : StepStatus::Fail, measured,
                                (minOk && maxOk) ? QString() : tr("表达式结果超出设定上下限"));
            return;
        }
        const bool ok = isTruthy(val);
        completeCurrentStep(ok ? StepStatus::Pass : StepStatus::Fail, measured,
                            ok ? QString() : tr("表达式判定结果为假"));
    }
}

void TestSequencer::completeCurrentStep(StepStatus status, const QString &measured, const QString &detail)
{
    if (!isRunning() || m_activeIndex < 0)
        return;

    if (m_activeIndex >= activeStepList().size())
        return;

    const quint64 gen = m_runGeneration;
    const TestStepDef step = activeStepList().at(m_activeIndex);
    const bool wasCleanup = m_inCleanup;

    // Retry support for failed steps (including safety cleanup steps; abort only stops main steps).
    if ((wasCleanup || !m_aborted) && status == StepStatus::Fail && step.retryCount > 0 &&
        m_currentAttempt <= step.retryCount) {
        StepRunResult snapshot;
        {
            StepRunResult &res = activeResultList()[m_activeIndex];
            res.measuredText = measured;
            res.detail = tr("第 %1 次尝试失败（%2），准备重试…").arg(m_currentAttempt).arg(detail);
            snapshot = res;
        }
        emit stepUpdated(m_activeIndex, wasCleanup, snapshot);
        if (m_runGeneration != gen || !isRunning())
            return;
        m_waitPhase = StepWaitPhase::RetryDelay;
        m_delayTimer->start(std::max(0, step.retryDelayMs));
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const int completedIndex = m_activeIndex;
    StepRunResult snapshot;
    {
        StepRunResult &res = activeResultList()[completedIndex];
        res.status = status;
        res.measuredText = measured;
        res.detail = detail;
        res.finishedAtMs = now;
        res.durationMs = res.startedAtMs > 0 ? std::max<qint64>(0, now - res.startedAtMs) : 0;
        snapshot = res;
    }

    m_activeIndex = -1;
    resetActiveWriteState();
    emit stepUpdated(completedIndex, wasCleanup, snapshot);
    if (m_runGeneration != gen || !isRunning())
        return;

    if (status == StepStatus::Fail) {
        if (m_currentReport.firstFailedStep.isEmpty()) {
            m_currentReport.firstFailedStep = snapshot.stepName;
            if (m_activeSeq.triggerFaultRecorderOnFail && m_ctx && m_ctx->faultRecorder() &&
                m_ctx->faultRecorder()->isArmed()) {
                QString triggerErr;
                const QString seqName = m_activeSeq.name;
                const QString reason = QStringLiteral("test_fail:%1:%2").arg(seqName, snapshot.stepName);
                const bool triggered = m_ctx->faultRecorder()->triggerManual(reason, &triggerErr);
                if (m_runGeneration != gen || !isRunning())
                    return;
                if (triggered) {
                    m_currentReport.faultTriggered = true;
                    m_currentReport.faultRecordSummary = tr("已自动触发故障录波 (%1)").arg(snapshot.stepName);
                } else if (!triggerErr.isEmpty()) {
                    m_currentReport.faultRecordSummary = tr("触发故障录波失败：%1").arg(triggerErr);
                }
            }
        }
        if (!wasCleanup && m_activeSeq.stopOnFirstFail && !step.continueOnFail) {
            const int mainCount = int(m_currentReport.mainResults.size());
            for (int i = m_nextIndex; i < mainCount; ++i) {
                if (m_runGeneration != gen || !isRunning())
                    return;
                if (i >= m_currentReport.mainResults.size())
                    break;
                if (m_currentReport.mainResults[i].status == StepStatus::Pending) {
                    StepRunResult skipSnapshot;
                    {
                        StepRunResult &item = m_currentReport.mainResults[i];
                        item.status = StepStatus::Skipped;
                        item.detail = tr("因前置步骤失败跳过");
                        skipSnapshot = item;
                    }
                    emit stepUpdated(i, false, skipSnapshot);
                    if (m_runGeneration != gen || !isRunning())
                        return;
                }
            }
            enterCleanup();
            return;
        }
    }

    scheduleNextStep(0);
}

void TestSequencer::enterCleanup()
{
    if (m_inCleanup || m_state != State::Running)
        return;

    const quint64 gen = m_runGeneration;
    resetActiveWriteState();
    m_inCleanup = true;
    m_nextIndex = 0;
    m_activeIndex = -1;
    m_waitPhase = StepWaitPhase::None;
    m_state = State::Cleanup;
    emit stateChanged(m_state, m_verdict);
    if (m_runGeneration != gen || m_state != State::Cleanup)
        return;

    if (m_activeSeq.cleanupSteps.isEmpty()) {
        finishRun();
        return;
    }
    scheduleNextStep(0);
}

void TestSequencer::finishRun()
{
    if (!isRunning())
        return;

    ++m_runGeneration;
    stopAllTimers();
    resetActiveWriteState();
    m_waitPhase = StepWaitPhase::None;
    m_activeIndex = -1;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    m_currentReport.finishedAtMs = now;
    m_currentReport.durationMs =
        m_currentReport.startedAtMs > 0 ? std::max<qint64>(0, now - m_currentReport.startedAtMs) : 0;

    int passed = 0;
    int failed = 0;
    int skipped = 0;
    bool anyFailed = false;

    const auto tally = [&](const QList<StepRunResult> &list) {
        for (const StepRunResult &r : list) {
            if (r.status == StepStatus::Pass)
                ++passed;
            else if (r.status == StepStatus::Fail) {
                ++failed;
                anyFailed = true;
            } else if (r.status == StepStatus::Skipped)
                ++skipped;
        }
    };
    tally(m_currentReport.mainResults);
    tally(m_currentReport.cleanupResults);

    m_currentReport.passedCount = passed;
    m_currentReport.failedCount = failed;
    m_currentReport.skippedCount = skipped;

    if (m_aborted)
        m_verdict = Verdict::Aborted;
    else if (anyFailed)
        m_verdict = Verdict::Fail;
    else
        m_verdict = Verdict::Pass;

    m_currentReport.verdict = m_verdict;
    m_state = State::Completed;

    const bool selfCheck = m_ctx && m_ctx->isSelfCheck();
    m_currentReport.reportExportError.clear();
    if (m_activeSeq.autoExportReport && !selfCheck) {
        QString htmlPath;
        QString jsonPath;
        QString csvPath;
        QString exportErr;
        if (exportReport(m_currentReport, {}, &htmlPath, &jsonPath, &csvPath, &exportErr)) {
            m_currentReport.htmlReportPath = htmlPath;
            m_currentReport.jsonReportPath = jsonPath;
            m_currentReport.csvLogPath = csvPath;
            m_currentReport.reportExportError.clear();
        } else {
            m_currentReport.reportExportError =
                exportErr.isEmpty() ? tr("自动导出质检报告失败") : exportErr;
            if (m_ctx) {
                m_ctx->notify(tr("质检报告导出失败"), m_currentReport.reportExportError, NotifyType::Error, 5000);
            }
        }
    }

    const SequenceRunReport finalReport = m_currentReport;
    m_history.prepend(finalReport);
    while (m_history.size() > kMaxHistoryRuns)
        m_history.removeLast();

    if (m_ctx) {
        const WriteOutcome outcome = finalReport.verdict == Verdict::Pass
                                         ? WriteOutcome::Verified
                                         : (finalReport.verdict == Verdict::Aborted ? WriteOutcome::Rejected
                                                                                    : WriteOutcome::Failed);
        m_ctx->recordAuditEvent(
            QStringLiteral("test_sequence.finish"), finalReport.sequenceName, finalReport.serialNumber,
            verdictCode(finalReport.verdict), outcome,
            tr("测试结束 [%1] · SN: %2 · 通过 %3 / 失败 %4 / 耗时 %5")
                .arg(verdictCode(finalReport.verdict), finalReport.serialNumber)
                .arg(passed)
                .arg(failed)
                .arg(formatDurationText(finalReport.durationMs)));
    }

    emit stateChanged(m_state, m_verdict);
    emit runFinished(finalReport);
}

bool TestSequencer::exportReport(const SequenceRunReport &report, const QString &outputDir, QString *htmlPathOut,
                                 QString *jsonPathOut, QString *csvPathOut, QString *error)
{
    const QString targetDir = outputDir.trimmed().isEmpty() ? reportOutputDir() : outputDir.trimmed();
    if (!QDir().mkpath(targetDir) || !QFileInfo(targetDir).isDir()) {
        if (error)
            *error = tr("无法创建报告输出目录：%1").arg(targetDir);
        return false;
    }

    const qint64 tsMs = report.startedAtMs > 0 ? report.startedAtMs : QDateTime::currentMSecsSinceEpoch();
    const QString tsToken =
        QDateTime::fromMSecsSinceEpoch(tsMs, QTimeZone::systemTimeZone()).toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QString seqToken =
        sanitizeFileToken(report.sequenceName.isEmpty() ? report.sequenceId : report.sequenceName, QStringLiteral("seq"));
    const QString snToken = sanitizeFileToken(report.serialNumber, QStringLiteral("nosn"));
    const QString runToken = sanitizeFileToken(report.runId, QStringLiteral("run"));
    const QString baseName = QStringLiteral("%1_%2_%3_%4").arg(tsToken, seqToken, snToken, runToken);

    const QDir dir(targetDir);
    const QString htmlPath = dir.filePath(baseName + QStringLiteral(".html"));
    const QString jsonPath = dir.filePath(baseName + QStringLiteral(".json"));
    const QString csvPath = dir.filePath(QStringLiteral("test_log.csv"));

    const QString html = renderHtmlReport(report);
    if (!writeFileAtomic(htmlPath, html.toUtf8(), error))
        return false;

    const QByteArray jsonBytes = QJsonDocument(reportToJson(report)).toJson(QJsonDocument::Indented);
    if (!writeFileAtomic(jsonPath, jsonBytes, error))
        return false;

    const QFileInfo csvInfo(csvPath);
    if (csvInfo.isSymLink() || csvInfo.isJunction()) {
        if (error)
            *error = tr("拒绝写入符号链接或联接点 CSV 文件：%1").arg(csvPath);
        return false;
    }
    QFile csvFile(csvPath);
    if (!csvFile.open(QIODevice::WriteOnly | QIODevice::Append)) {
        if (error)
            *error = tr("无法写入 CSV 批次日志 %1：%2").arg(csvPath, csvFile.errorString());
        return false;
    }
    if (csvFile.size() == 0) {
        const QByteArray bom("\xEF\xBB\xBF", 3);
        const QStringList header = {
            QStringLiteral("RunId"),         QStringLiteral("Timestamp"),    QStringLiteral("Project"),
            QStringLiteral("SequenceId"),    QStringLiteral("SequenceName"), QStringLiteral("SerialNumber"),
            QStringLiteral("Operator"),      QStringLiteral("Verdict"),      QStringLiteral("DurationMs"),
            QStringLiteral("PassedCount"),   QStringLiteral("FailedCount"),  QStringLiteral("SkippedCount"),
            QStringLiteral("FirstFailedStep"), QStringLiteral("FaultTriggered"), QStringLiteral("HtmlReport"),
        };
        const QByteArray headerBytes = bom + (header.join(QLatin1Char(',')) + QStringLiteral("\r\n")).toUtf8();
        if (csvFile.write(headerBytes) != headerBytes.size()) {
            if (error)
                *error = tr("写入 CSV 批次日志表头失败：%1").arg(csvFile.errorString());
            csvFile.close();
            return false;
        }
    }
    const QStringList row = {
        escapeCsvField(report.runId),
        escapeCsvField(formatTimestampIso(tsMs)),
        escapeCsvField(report.projectName),
        escapeCsvField(report.sequenceId),
        escapeCsvField(report.sequenceName),
        escapeCsvField(report.serialNumber),
        escapeCsvField(report.operatorName),
        escapeCsvField(verdictCode(report.verdict)),
        QString::number(report.durationMs),
        QString::number(report.passedCount),
        QString::number(report.failedCount),
        QString::number(report.skippedCount),
        escapeCsvField(report.firstFailedStep),
        report.faultTriggered ? QStringLiteral("true") : QStringLiteral("false"),
        escapeCsvField(QFileInfo(htmlPath).fileName()),
    };
    const QByteArray rowBytes = (row.join(QLatin1Char(',')) + QStringLiteral("\r\n")).toUtf8();
    if (csvFile.write(rowBytes) != rowBytes.size() || !csvFile.flush()) {
        if (error)
            *error = tr("写入 CSV 批次日志失败：%1").arg(csvFile.errorString());
        csvFile.close();
        return false;
    }
    csvFile.close();

    if (htmlPathOut)
        *htmlPathOut = htmlPath;
    if (jsonPathOut)
        *jsonPathOut = jsonPath;
    if (csvPathOut)
        *csvPathOut = csvPath;
    return true;
}

QString TestSequencer::sanitizeFileToken(const QString &raw, const QString &fallback)
{
    QString out;
    out.reserve(std::min<qsizetype>(raw.size(), 64));
    bool prevUnderscore = false;
    bool prevDot = false;

    for (QChar ch : raw) {
        const char16_t u = ch.unicode();
        const bool isAsciiAlnum = (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9');
        const bool isSafePunct = (u == '-' || u == '_' || u == '.');
        if (isAsciiAlnum || u == '-') {
            out.append(ch);
            prevUnderscore = false;
            prevDot = false;
        } else if (u == '.') {
            if (!prevDot) {
                out.append(QLatin1Char('.'));
                prevDot = true;
                prevUnderscore = false;
            }
        } else if (isSafePunct) {
            if (!prevUnderscore) {
                out.append(QLatin1Char('_'));
                prevUnderscore = true;
                prevDot = false;
            }
        } else {
            if (!prevUnderscore) {
                out.append(QLatin1Char('_'));
                prevUnderscore = true;
                prevDot = false;
            }
        }
    }

    // Never allow ".." sequences anywhere in token.
    while (out.contains(QStringLiteral("..")))
        out.replace(QStringLiteral(".."), QStringLiteral("_"));

    // Strip leading dots/underscores and trailing dots/underscores.
    while (!out.isEmpty() && (out.startsWith(QLatin1Char('.')) || out.startsWith(QLatin1Char('_'))))
        out.remove(0, 1);
    while (!out.isEmpty() && (out.endsWith(QLatin1Char('.')) || out.endsWith(QLatin1Char('_'))))
        out.chop(1);

    if (out.size() > 48) {
        out.truncate(48);
        while (!out.isEmpty() && (out.endsWith(QLatin1Char('.')) || out.endsWith(QLatin1Char('_'))))
            out.chop(1);
    }

    if (out.isEmpty()) {
        if (fallback != QStringLiteral("item")) {
            const QString fb = sanitizeFileToken(fallback, QStringLiteral("item"));
            if (!fb.isEmpty())
                return fb;
        }
        return QStringLiteral("item");
    }

    const qsizetype dot = out.indexOf(QLatin1Char('.'));
    const QString stem = dot >= 0 ? out.left(dot) : out;
    if (isWindowsReservedStem(stem)) {
        out.prepend(QLatin1Char('_'));
        if (out.size() > 48) {
            out.truncate(48);
            while (!out.isEmpty() && (out.endsWith(QLatin1Char('.')) || out.endsWith(QLatin1Char('_'))))
                out.chop(1);
        }
        if (out.isEmpty())
            return QStringLiteral("item");
    }
    return out;
}

QString TestSequencer::escapeCsvField(const QString &raw)
{
    auto isFormulaLeader = [](const QString &s) {
        if (s.isEmpty())
            return false;
        const QChar c = s.at(0);
        return c == QLatin1Char('=') || c == QLatin1Char('+') || c == QLatin1Char('-') || c == QLatin1Char('@') ||
               c == QLatin1Char('\t') || c == QLatin1Char('\r');
    };

    QString out = raw;
    if (isFormulaLeader(out) || isFormulaLeader(out.trimmed()))
        out.prepend(QLatin1Char('\''));

    bool needsQuotes = false;
    for (QChar ch : out) {
        if (ch == QLatin1Char(',') || ch == QLatin1Char('"') || ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) {
            needsQuotes = true;
            break;
        }
    }
    if (!needsQuotes)
        return out;
    out.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + out + QLatin1Char('"');
}

QString TestSequencer::renderHtmlReport(const SequenceRunReport &report)
{
    auto esc = [](const QString &s) { return s.toHtmlEscaped(); };

    const bool isPass = report.verdict == Verdict::Pass;
    const bool isAborted = report.verdict == Verdict::Aborted;
    const QString badgeClass = isPass ? QStringLiteral("pass") : (isAborted ? QStringLiteral("aborted") : QStringLiteral("fail"));
    const QString badgeText = verdictLabel(report.verdict);
    const QString badgeSvg =
        isPass
            ? QStringLiteral(
                  "<svg width=\"24\" height=\"24\" viewBox=\"0 0 24 24\" fill=\"none\" aria-hidden=\"true\">"
                  "<circle cx=\"12\" cy=\"12\" r=\"10\" fill=\"#107C10\"/>"
                  "<path d=\"M7.5 12.5L10.5 15.5L16.5 9\" stroke=\"#FFFFFF\" stroke-width=\"2.2\" "
                  "stroke-linecap=\"round\" stroke-linejoin=\"round\"/></svg>")
            : (isAborted
                   ? QStringLiteral(
                         "<svg width=\"24\" height=\"24\" viewBox=\"0 0 24 24\" fill=\"none\" aria-hidden=\"true\">"
                         "<circle cx=\"12\" cy=\"12\" r=\"10\" fill=\"#CA5010\"/>"
                         "<rect x=\"8\" y=\"8\" width=\"8\" height=\"8\" rx=\"1.5\" fill=\"#FFFFFF\"/></svg>")
                   : QStringLiteral(
                         "<svg width=\"24\" height=\"24\" viewBox=\"0 0 24 24\" fill=\"none\" aria-hidden=\"true\">"
                         "<circle cx=\"12\" cy=\"12\" r=\"10\" fill=\"#C42B1C\"/>"
                         "<path d=\"M8.5 8.5L15.5 15.5M15.5 8.5L8.5 15.5\" stroke=\"#FFFFFF\" stroke-width=\"2.2\" "
                         "stroke-linecap=\"round\"/></svg>"));

    auto renderStepRows = [&](const QList<StepRunResult> &list) -> QString {
        QString rows;
        for (int i = 0; i < list.size(); ++i) {
            const StepRunResult &r = list.at(i);
            const QString statusCss = r.status == StepStatus::Pass
                                          ? QStringLiteral("st-pass")
                                          : (r.status == StepStatus::Fail
                                                 ? QStringLiteral("st-fail")
                                                 : (r.status == StepStatus::Aborted ? QStringLiteral("st-abort")
                                                                                    : QStringLiteral("st-skip")));
            const QString criteria = !r.limitText.isEmpty() ? r.limitText : r.targetText;
            QString measured = r.measuredText;
            if (!measured.isEmpty() && !r.unit.isEmpty() && !measured.endsWith(r.unit))
                measured += QLatin1Char(' ') + r.unit;

            rows += QStringLiteral("<tr><td>%1</td><td><strong>%2</strong><div class=\"sub\">%3</div></td>"
                                   "<td>%4</td><td>%5</td><td>%6</td><td>%7</td><td>%8</td>"
                                   "<td><span class=\"pill %9\">%10</span></td><td>%11</td></tr>\n")
                        .arg(QString::number(i + 1), esc(r.stepName), esc(r.stepId),
                             esc(testStepKindDisplayName(r.kind)), esc(criteria),
                             esc(measured.isEmpty() ? QStringLiteral("—") : measured), QString::number(r.attempts),
                             esc(formatDurationText(r.durationMs)), statusCss, esc(stepStatusLabel(r.status)),
                             esc(r.detail));
        }
        return rows;
    };

    QString snapshotsHtml;
    auto collectSnapshots = [&](const QList<StepRunResult> &list) {
        for (const StepRunResult &r : list) {
            if (r.snapshotPng.isEmpty())
                continue;
            const QString b64 = QString::fromLatin1(r.snapshotPng.toBase64());
            snapshotsHtml +=
                QStringLiteral("<figure class=\"snap\"><img src=\"data:image/png;base64,%1\" alt=\"%2\"/>"
                               "<figcaption>%2 (%3)</figcaption></figure>\n")
                    .arg(b64, esc(r.stepName), esc(r.snapshotFileName.isEmpty() ? r.stepId : r.snapshotFileName));
        }
    };
    collectSnapshots(report.mainResults);
    collectSnapshots(report.cleanupResults);

    QString html;
    html.reserve(8192);
    html += QStringLiteral(
        "<!DOCTYPE html>\n<html lang=\"zh-CN\">\n<head>\n<meta charset=\"UTF-8\"/>\n"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"/>\n"
        "<title>");
    html += esc(tr("质检测试报告 - %1").arg(report.sequenceName));
    html += QStringLiteral(
        "</title>\n<style>\n"
        "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI','Microsoft YaHei',sans-serif;margin:0;padding:24px;"
        "background:#f5f6f8;color:#1f2328;font-size:13px;line-height:1.5;}\n"
        ".page{max-width:1040px;margin:0 auto;background:#fff;border:1px solid #e1e4e8;border-radius:10px;padding:24px 28px;"
        "box-shadow:0 2px 10px rgba(0,0,0,0.04);}\n"
        ".hdr{display:flex;justify-content:space-between;align-items:center;border-bottom:1px solid #eaecef;padding-bottom:16px;margin-bottom:18px;gap:16px;}\n"
        ".title h1{margin:0 0 4px;font-size:20px;font-weight:600;}\n"
        ".title .sub{color:#57606a;font-size:12px;}\n"
        ".verdict{display:inline-flex;align-items:center;gap:8px;padding:8px 16px;border-radius:8px;font-weight:700;font-size:16px;}\n"
        ".verdict.pass{background:#dff6dd;color:#107c10;border:1px solid #9fd89f;}\n"
        ".verdict.fail{background:#fde7e9;color:#c42b1c;border:1px solid #f1aeb5;}\n"
        ".verdict.aborted{background:#fff4ce;color:#9d5d00;border:1px solid #f2cc60;}\n"
        ".meta{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:10px 16px;background:#fafbfc;border:1px solid #eaecef;"
        "border-radius:8px;padding:12px 16px;margin-bottom:20px;}\n"
        ".meta .k{color:#57606a;font-size:11px;display:block;}\n"
        ".meta .v{font-weight:600;word-break:break-all;}\n"
        "h2{font-size:15px;margin:20px 0 10px;font-weight:600;}\n"
        "table{width:100%;border-collapse:collapse;font-size:12.5px;}\n"
        "th,td{border:1px solid #e1e4e8;padding:7px 9px;text-align:left;vertical-align:top;}\n"
        "th{background:#f6f8fa;font-weight:600;color:#24292f;}\n"
        ".sub{color:#6e7781;font-size:11px;}\n"
        ".pill{display:inline-block;padding:2px 8px;border-radius:999px;font-size:11.5px;font-weight:600;white-space:nowrap;}\n"
        ".st-pass{background:#dff6dd;color:#107c10;}\n"
        ".st-fail{background:#fde7e9;color:#c42b1c;}\n"
        ".st-abort{background:#fff4ce;color:#9d5d00;}\n"
        ".st-skip{background:#eaeef2;color:#57606a;}\n"
        ".snaps{display:grid;grid-template-columns:repeat(auto-fill,minmax(260px,1fr));gap:14px;margin-top:10px;}\n"
        ".snap{margin:0;border:1px solid #e1e4e8;border-radius:8px;padding:8px;background:#fafbfc;}\n"
        ".snap img{width:100%;height:auto;border-radius:4px;display:block;}\n"
        ".snap figcaption{margin-top:6px;font-size:12px;color:#57606a;}\n"
        ".fault{margin-top:12px;padding:10px 14px;border-radius:6px;background:#fff4ce;border:1px solid #f2cc60;color:#7a4400;}\n"
        "@media print{body{background:#fff;padding:0;}.page{box-shadow:none;border:none;padding:0;}}\n"
        "</style>\n</head>\n<body>\n<div class=\"page\">\n");

    html += QStringLiteral("<div class=\"hdr\"><div class=\"title\"><h1>%1</h1><div class=\"sub\">%2 · Run ID: %3</div></div>"
                           "<div class=\"verdict %4\">%5<span>%6</span></div></div>\n")
                .arg(esc(report.sequenceName), esc(report.projectName), esc(report.runId), badgeClass, badgeSvg,
                     esc(badgeText));

    html += QStringLiteral("<div class=\"meta\">"
                           "<div><span class=\"k\">%1</span><span class=\"v\">%2</span></div>"
                           "<div><span class=\"k\">%3</span><span class=\"v\">%4</span></div>"
                           "<div><span class=\"k\">%5</span><span class=\"v\">%6</span></div>"
                           "<div><span class=\"k\">%7</span><span class=\"v\">%8</span></div>"
                           "<div><span class=\"k\">%9</span><span class=\"v\">%10</span></div>"
                           "<div><span class=\"k\">%11</span><span class=\"v\">%12</span></div>"
                           "<div><span class=\"k\">%13</span><span class=\"v\">%14</span></div>"
                           "<div><span class=\"k\">%15</span><span class=\"v\">%16</span></div>"
                           "</div>\n")
                .arg(esc(tr("产品序列号 (SN)")),
                     esc(report.serialNumber.isEmpty() ? QStringLiteral("—") : report.serialNumber),
                     esc(tr("操作员")),
                     esc(report.operatorName.isEmpty() ? QStringLiteral("—") : report.operatorName),
                     esc(tr("开始时间")), esc(formatTimestampIso(report.startedAtMs)),
                     esc(tr("结束时间")), esc(formatTimestampIso(report.finishedAtMs)),
                     esc(tr("总耗时")), esc(formatDurationText(report.durationMs)),
                     esc(tr("统计 (通过 / 失败 / 跳过)")),
                     esc(QStringLiteral("%1 / %2 / %3")
                             .arg(report.passedCount)
                             .arg(report.failedCount)
                             .arg(report.skippedCount)),
                     esc(tr("首个失败步骤")),
                     esc(report.firstFailedStep.isEmpty() ? QStringLiteral("—") : report.firstFailedStep),
                     esc(tr("序列 ID")), esc(report.sequenceId));

    if (report.faultTriggered || !report.faultRecordSummary.isEmpty()) {
        html += QStringLiteral("<div class=\"fault\"><strong>%1:</strong> %2</div>\n")
                    .arg(esc(tr("故障录波联动")), esc(report.faultRecordSummary));
    }

    const QString tableHeader = QStringLiteral(
        "<table><thead><tr><th>%1</th><th>%2</th><th>%3</th><th>%4</th><th>%5</th><th>%6</th><th>%7</th><th>%8</th><th>%9</th></tr></thead><tbody>\n")
                                    .arg(esc(tr("序号")), esc(tr("工步名称")), esc(tr("类型")), esc(tr("判定标准/目标")),
                                         esc(tr("实测结果")), esc(tr("次数")), esc(tr("耗时")), esc(tr("状态")),
                                         esc(tr("详情")));

    html += QStringLiteral("<h2>%1</h2>\n").arg(esc(tr("主测试步骤")));
    html += tableHeader;
    html += renderStepRows(report.mainResults);
    html += QStringLiteral("</tbody></table>\n");

    if (!report.cleanupResults.isEmpty()) {
        html += QStringLiteral("<h2>%1</h2>\n").arg(esc(tr("安全清理步骤")));
        html += tableHeader;
        html += renderStepRows(report.cleanupResults);
        html += QStringLiteral("</tbody></table>\n");
    }

    if (!snapshotsHtml.isEmpty()) {
        html += QStringLiteral("<h2>%1</h2>\n<div class=\"snaps\">\n").arg(esc(tr("视觉抓拍图像")));
        html += snapshotsHtml;
        html += QStringLiteral("</div>\n");
    }

    html += QStringLiteral("</div>\n</body>\n</html>\n");
    return html;
}

QString TestSequencer::stateLabel(State state)
{
    switch (state) {
    case State::Idle: return tr("待命");
    case State::Running: return tr("测试中");
    case State::Cleanup: return tr("安全清理中");
    case State::Completed: return tr("已完成");
    }
    return {};
}

QString TestSequencer::verdictLabel(Verdict verdict)
{
    switch (verdict) {
    case Verdict::None: return tr("待命");
    case Verdict::Running: return tr("测试中");
    case Verdict::Pass: return tr("PASS 合格");
    case Verdict::Fail: return tr("FAIL 不合格");
    case Verdict::Aborted: return tr("已中止");
    }
    return {};
}

QString TestSequencer::stepStatusLabel(StepStatus status)
{
    switch (status) {
    case StepStatus::Pending: return tr("等待");
    case StepStatus::Running: return tr("执行中");
    case StepStatus::Pass: return tr("通过");
    case StepStatus::Fail: return tr("失败");
    case StepStatus::Skipped: return tr("跳过");
    case StepStatus::Aborted: return tr("中止");
    }
    return {};
}

QVariant TestSequencer::parseTargetVariant(const QString &raw)
{
    const QString trimmed = raw.trimmed();
    if (trimmed.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
        return QVariant(true);
    if (trimmed.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0)
        return QVariant(false);
    bool intOk = false;
    const qlonglong iVal = QLocale::c().toLongLong(trimmed, &intOk);
    if (intOk)
        return QVariant(iVal);
    if (!trimmed.startsWith(QLatin1Char('-'))) {
        bool uintOk = false;
        const qulonglong uVal = QLocale::c().toULongLong(trimmed, &uintOk);
        if (uintOk)
            return QVariant(uVal);
    }
    if (looksLikeIntegerLiteral(trimmed))
        return QVariant(trimmed);
    bool dblOk = false;
    const double dVal = QLocale::c().toDouble(trimmed, &dblOk);
    if (dblOk && std::isfinite(dVal))
        return QVariant(dVal);
    return QVariant(trimmed);
}

bool TestSequencer::matchesReadback(const QVariant &actual, const QVariant &expected, const QString &rawExpected,
                                    double tolerance)
{
    if (expected.typeId() == QMetaType::Bool) {
        const auto actBool = bindingBoolean(actual);
        return actBool && (*actBool == expected.toBool());
    }

    const double tol = std::max(0.0, tolerance);
    qint64 expS = 0;
    quint64 expU = 0;
    bool expUnsigned = false;
    const bool expIsExactInt = extractExactInteger(expected, &expS, &expU, &expUnsigned);

    qint64 actS = 0;
    quint64 actU = 0;
    bool actUnsigned = false;
    const bool actIsExactInt = extractExactInteger(actual, &actS, &actU, &actUnsigned);

    if (expected.typeId() == QMetaType::QString) {
        const QString expText = expected.toString();
        if (actIsExactInt) {
            if (parseExactIntegerText(expText, &expS, &expU, &expUnsigned))
                return exactIntegersMatch(actUnsigned, actS, actU, expUnsigned, expS, expU, tol);
            if (looksLikeIntegerLiteral(expText))
                return false;
            bool expOk = false;
            const double expNum = QLocale::c().toDouble(expText.trimmed(), &expOk);
            if (expOk && std::isfinite(expNum))
                return exactIntEqualsDouble(actUnsigned, actS, actU, expNum, tol);
        }
        return actual.toString() == expText || actual.toString().trimmed() == expText.trimmed();
    }

    if (actual.typeId() == QMetaType::QString && expIsExactInt) {
        const QString actText = actual.toString();
        if (parseExactIntegerText(actText, &actS, &actU, &actUnsigned))
            return exactIntegersMatch(actUnsigned, actS, actU, expUnsigned, expS, expU, tol);
        if (looksLikeIntegerLiteral(actText))
            return false;
    }

    if (expIsExactInt && actIsExactInt) {
        return exactIntegersMatch(actUnsigned, actS, actU, expUnsigned, expS, expU, tol);
    }
    if (expIsExactInt) {
        if (const auto actNum = bindingFloat(actual))
            return exactIntEqualsDouble(expUnsigned, expS, expU, *actNum, tol);
    }
    if (actIsExactInt) {
        if (const auto expNum = bindingFloat(expected))
            return exactIntEqualsDouble(actUnsigned, actS, actU, *expNum, tol);
    }

    const auto expNum = bindingFloat(expected);
    const auto actNum = bindingFloat(actual);
    if (expNum && actNum) {
        return std::abs(*actNum - *expNum) <= tol;
    }
    return actual.toString().trimmed() == rawExpected.trimmed();
}

bool TestSequencer::isTruthy(const QVariant &value)
{
    if (!value.isValid() || value.isNull())
        return false;
    if (value.typeId() == QMetaType::Bool)
        return value.toBool();
    if (const auto num = bindingFloat(value))
        return *num != 0.0;
    if (const auto b = bindingBoolean(value))
        return *b;
    return false;
}

QString TestSequencer::formatMeasuredValue(const QVariant &value)
{
    if (!value.isValid() || value.isNull())
        return {};
    if (value.typeId() == QMetaType::Bool)
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (value.typeId() == QMetaType::Double || value.typeId() == QMetaType::Float)
        return QString::number(value.toDouble(), 'g', 10);
    return value.toString();
}

} // namespace fhmi
