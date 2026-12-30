#pragma once

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QStringView>

#include <optional>

namespace fhmi {

enum class TestStepKind
{
    WritePoint,
    WaitCondition,
    CheckRange,
    Delay,
    CaptureVision,
    CheckExpression,
};

QString testStepKindToId(TestStepKind kind);
std::optional<TestStepKind> testStepKindFromId(QStringView id);
QString testStepKindDisplayName(TestStepKind kind);

struct TestStepDef
{
    QString id;
    QString name;
    TestStepKind kind = TestStepKind::CheckRange;
    bool enabled = true;
    QString pointName;
    QString targetValue;
    bool verifyReadback = true;
    double readbackTolerance = 0.01;
    QString expression;
    bool hasMinLimit = false;
    double minLimit = 0.0;
    bool hasMaxLimit = false;
    double maxLimit = 100.0;
    QString expectedText;
    int settleMs = 0;
    int durationMs = 500;
    int timeoutMs = 3000;
    QString visionWidgetId;
    bool requireLiveFrame = false;
    int retryCount = 0;
    int retryDelayMs = 200;
    bool continueOnFail = false;

    QJsonObject toJson() const;
    static std::optional<TestStepDef> fromJson(const QJsonObject &obj, QString *error = nullptr);

    bool operator==(const TestStepDef &other) const
    {
        return id == other.id && name == other.name && kind == other.kind && enabled == other.enabled &&
               pointName == other.pointName && targetValue == other.targetValue &&
               verifyReadback == other.verifyReadback && readbackTolerance == other.readbackTolerance &&
               expression == other.expression && hasMinLimit == other.hasMinLimit && minLimit == other.minLimit &&
               hasMaxLimit == other.hasMaxLimit && maxLimit == other.maxLimit && expectedText == other.expectedText &&
               settleMs == other.settleMs && durationMs == other.durationMs && timeoutMs == other.timeoutMs &&
               visionWidgetId == other.visionWidgetId && requireLiveFrame == other.requireLiveFrame &&
               retryCount == other.retryCount && retryDelayMs == other.retryDelayMs &&
               continueOnFail == other.continueOnFail;
    }
    bool operator!=(const TestStepDef &other) const { return !(*this == other); }
};

struct TestSequenceDef
{
    QString id;
    QString name;
    QString description;
    bool requireSerialNumber = true;
    QString serialPattern;
    bool stopOnFirstFail = true;
    bool triggerFaultRecorderOnFail = true;
    bool autoExportReport = true;
    QList<TestStepDef> steps;
    QList<TestStepDef> cleanupSteps;

    QJsonObject toJson() const;
    static std::optional<TestSequenceDef> fromJson(const QJsonObject &obj, QString *error = nullptr);

    bool operator==(const TestSequenceDef &other) const
    {
        return id == other.id && name == other.name && description == other.description &&
               requireSerialNumber == other.requireSerialNumber && serialPattern == other.serialPattern &&
               stopOnFirstFail == other.stopOnFirstFail &&
               triggerFaultRecorderOnFail == other.triggerFaultRecorderOnFail &&
               autoExportReport == other.autoExportReport && steps == other.steps &&
               cleanupSteps == other.cleanupSteps;
    }
    bool operator!=(const TestSequenceDef &other) const { return !(*this == other); }
};

QList<TestSequenceDef> testSequencesFromLogic(const QJsonObject &logic);
void setTestSequencesInLogic(QJsonObject &logic, const QList<TestSequenceDef> &sequences);
bool hasTestSequences(const QJsonObject &logic);
QString testSequencesProblem(const QJsonObject &logic);
QStringList testSequencePointReferences(const QJsonObject &logic, const QString &pointName);
void renameTestSequencePoint(QJsonObject &logic, const QString &previous, const QString &current);
void renameTestSequenceWidget(QJsonObject &logic, const QString &previous, const QString &current);
QStringList testSequenceWidgetIssues(const QJsonObject &logic, const QJsonArray &widgets);

} // namespace fhmi
