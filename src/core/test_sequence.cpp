#include "core/test_sequence.h"

#include "core/expression.h"
#include "core/project.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QHash>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>

#include <algorithm>
#include <cmath>

namespace fhmi {
namespace {

QString tr(const char *source) { return QCoreApplication::translate("fhmi", source); }

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool readStrictInt(const QJsonObject &obj, const char *key, int fallback, int lo, int hi, int *out, QString *error)
{
    const QJsonValue v = obj.value(QLatin1String(key));
    if (v.isUndefined() || v.isNull()) {
        *out = fallback;
        return true;
    }
    if (!v.isDouble() || !std::isfinite(v.toDouble()) || v.toDouble() != std::floor(v.toDouble()) ||
        v.toDouble() < lo || v.toDouble() > hi) {
        return fail(error, tr("测试步骤字段 %1 必须是 %2–%3 的整数").arg(QLatin1String(key)).arg(lo).arg(hi));
    }
    *out = v.toInt();
    return true;
}

bool readFiniteDouble(const QJsonObject &obj, const char *key, double fallback, double *out, QString *error)
{
    const QJsonValue v = obj.value(QLatin1String(key));
    if (v.isUndefined() || v.isNull()) {
        *out = fallback;
        return true;
    }
    if (!v.isDouble() || !std::isfinite(v.toDouble()))
        return fail(error, tr("测试步骤字段 %1 必须是有限数值").arg(QLatin1String(key)));
    *out = v.toDouble();
    return true;
}

bool readBoolField(const QJsonObject &obj, const char *key, bool fallback, bool *out, QString *error)
{
    const QJsonValue v = obj.value(QLatin1String(key));
    if (v.isUndefined() || v.isNull()) {
        *out = fallback;
        return true;
    }
    if (!v.isBool())
        return fail(error, tr("测试序列字段 %1 必须是布尔值").arg(QLatin1String(key)));
    *out = v.toBool();
    return true;
}

bool readStringField(const QJsonObject &obj, const char *key, QString *out, QString *error)
{
    const QJsonValue v = obj.value(QLatin1String(key));
    if (v.isUndefined() || v.isNull()) {
        out->clear();
        return true;
    }
    if (!v.isString())
        return fail(error, tr("测试序列字段 %1 必须是文本").arg(QLatin1String(key)));
    *out = v.toString();
    return true;
}

QString validateStepList(const QList<TestStepDef> &steps, const QSet<QString> &pointNames, QSet<QString> &seenStepIds,
                         const QString &seqLabel, bool isCleanup)
{
    for (qsizetype i = 0; i < steps.size(); ++i) {
        const TestStepDef &step = steps.at(i);
        const QString stepId = step.id.trimmed();
        const QString stepLabel = step.name.trimmed().isEmpty()
                                      ? (stepId.isEmpty() ? QStringLiteral("#%1").arg(i + 1) : stepId)
                                      : step.name.trimmed();
        const QString prefix = isCleanup ? tr("测试序列 %1 · 清理步骤 %2").arg(seqLabel, stepLabel)
                                         : tr("测试序列 %1 · 步骤 %2").arg(seqLabel, stepLabel);

        if (stepId.isEmpty() || seenStepIds.contains(stepId))
            return tr("%1：步骤 ID 不能为空或重复").arg(prefix);
        seenStepIds.insert(stepId);

        if (step.settleMs < 0 || step.settleMs > 600000)
            return tr("%1：稳定延时须为 0–600000 毫秒").arg(prefix);
        if (step.durationMs < 0 || step.durationMs > 600000)
            return tr("%1：持续时长须为 0–600000 毫秒").arg(prefix);
        if (step.timeoutMs < 50 || step.timeoutMs > 600000)
            return tr("%1：超时时间须为 50–600000 毫秒").arg(prefix);
        if (step.retryCount < 0 || step.retryCount > 20)
            return tr("%1：重试次数须为 0–20").arg(prefix);
        if (step.retryDelayMs < 0 || step.retryDelayMs > 60000)
            return tr("%1：重试间隔须为 0–60000 毫秒").arg(prefix);
        if (!std::isfinite(step.readbackTolerance) || step.readbackTolerance < 0.0)
            return tr("%1：回读容差必须为非负有限数值").arg(prefix);

        const auto checkLimits = [&]() -> QString {
            if (!std::isfinite(step.minLimit) || !std::isfinite(step.maxLimit))
                return tr("%1：上下限必须为有限数值").arg(prefix);
            if (step.hasMinLimit && step.hasMaxLimit && step.minLimit > step.maxLimit)
                return tr("%1：下限不能大于上限").arg(prefix);
            return {};
        };

        const auto checkPointRef = [&](const QString &ptName, bool required) -> QString {
            const QString trimmed = ptName.trimmed();
            if (trimmed.isEmpty())
                return required ? tr("%1：请选择数据点").arg(prefix) : QString();
            if (!pointNames.contains(trimmed))
                return tr("%1：引用的数据点不存在：%2").arg(prefix, trimmed);
            return {};
        };

        const auto checkExpr = [&](const QString &expr) -> QString {
            const QString trimmed = expr.trimmed();
            if (trimmed.isEmpty())
                return tr("%1：请填写判定表达式").arg(prefix);
            bool valid = false;
            bool usesValue = false;
            const auto refs = Expression::references(trimmed, &valid, &usesValue);
            if (usesValue)
                return tr("%1：表达式请使用 T[\"名称\"] 引用数据点，不能使用 value").arg(prefix);
            if (!valid)
                return tr("%1：表达式语法无效：%2").arg(prefix, trimmed);
            for (const QString &ref : refs) {
                if (!pointNames.contains(ref))
                    return tr("%1：表达式引用的数据点不存在：%2").arg(prefix, ref);
            }
            return {};
        };

        switch (step.kind) {
        case TestStepKind::WritePoint: {
            if (const QString err = checkPointRef(step.pointName, true); !err.isEmpty())
                return err;
            if (step.targetValue.trimmed().isEmpty())
                return tr("%1：请填写写入目标值").arg(prefix);
            break;
        }
        case TestStepKind::CheckRange: {
            if (const QString err = checkPointRef(step.pointName, true); !err.isEmpty())
                return err;
            if (const QString err = checkLimits(); !err.isEmpty())
                return err;
            if (!step.hasMinLimit && !step.hasMaxLimit && step.expectedText.trimmed().isEmpty())
                return tr("%1：范围判定至少需要配置下限、上限或期望文本之一").arg(prefix);
            break;
        }
        case TestStepKind::WaitCondition: {
            if (const QString err = checkExpr(step.expression); !err.isEmpty())
                return err;
            break;
        }
        case TestStepKind::CheckExpression: {
            if (const QString err = checkExpr(step.expression); !err.isEmpty())
                return err;
            if (const QString err = checkLimits(); !err.isEmpty())
                return err;
            break;
        }
        case TestStepKind::Delay: {
            if (step.durationMs < 1)
                return tr("%1：延时步骤的延时时间须为 1–600000 毫秒").arg(prefix);
            break;
        }
        case TestStepKind::CaptureVision:
            break;
        }
    }
    return {};
}

QJsonArray renameStepsArrayPoint(const QJsonArray &steps, const QString &previous, const QString &current)
{
    QJsonArray updated = steps;
    for (qsizetype i = 0; i < updated.size(); ++i) {
        if (!updated.at(i).isObject())
            continue;
        QJsonObject step = updated.at(i).toObject();
        const TestStepKind kind =
            testStepKindFromId(step.value(QStringLiteral("kind")).toString()).value_or(TestStepKind::CheckRange);
        const bool usesPoint = (kind == TestStepKind::WritePoint || kind == TestStepKind::CheckRange);
        const bool usesExpr = (kind == TestStepKind::WaitCondition || kind == TestStepKind::CheckExpression);
        bool changed = false;
        if (usesPoint && step.value(QStringLiteral("pointName")).toString() == previous) {
            step.insert(QStringLiteral("pointName"), current);
            changed = true;
        }
        if (usesExpr && step.contains(QStringLiteral("expression")) &&
            step.value(QStringLiteral("expression")).isString()) {
            const QString before = step.value(QStringLiteral("expression")).toString();
            const QString after = Expression::renameReference(before, previous, current);
            if (after != before) {
                step.insert(QStringLiteral("expression"), after);
                changed = true;
            }
        }
        if (changed)
            updated[i] = step;
    }
    return updated;
}

QJsonArray renameStepsArrayWidget(const QJsonArray &steps, const QString &previous, const QString &current)
{
    QJsonArray updated = steps;
    for (qsizetype i = 0; i < updated.size(); ++i) {
        if (!updated.at(i).isObject())
            continue;
        QJsonObject step = updated.at(i).toObject();
        if (step.value(QStringLiteral("visionWidgetId")).toString() == previous) {
            step.insert(QStringLiteral("visionWidgetId"), current);
            updated[i] = step;
        }
    }
    return updated;
}

} // namespace

QString testStepKindToId(TestStepKind kind)
{
    switch (kind) {
    case TestStepKind::WritePoint: return QStringLiteral("writePoint");
    case TestStepKind::WaitCondition: return QStringLiteral("waitCondition");
    case TestStepKind::CheckRange: return QStringLiteral("checkRange");
    case TestStepKind::Delay: return QStringLiteral("delay");
    case TestStepKind::CaptureVision: return QStringLiteral("captureVision");
    case TestStepKind::CheckExpression: return QStringLiteral("checkExpression");
    }
    return QStringLiteral("checkRange");
}

std::optional<TestStepKind> testStepKindFromId(QStringView id)
{
    if (id == u"writePoint")
        return TestStepKind::WritePoint;
    if (id == u"waitCondition")
        return TestStepKind::WaitCondition;
    if (id == u"checkRange")
        return TestStepKind::CheckRange;
    if (id == u"delay")
        return TestStepKind::Delay;
    if (id == u"captureVision")
        return TestStepKind::CaptureVision;
    if (id == u"checkExpression")
        return TestStepKind::CheckExpression;
    return std::nullopt;
}

QString testStepKindDisplayName(TestStepKind kind)
{
    switch (kind) {
    case TestStepKind::WritePoint: return tr("写入数据点");
    case TestStepKind::WaitCondition: return tr("等待条件");
    case TestStepKind::CheckRange: return tr("范围判定");
    case TestStepKind::Delay: return tr("延时等待");
    case TestStepKind::CaptureVision: return tr("视觉抓拍");
    case TestStepKind::CheckExpression: return tr("表达式判定");
    }
    return tr("范围判定");
}

QJsonObject TestStepDef::toJson() const
{
    return QJsonObject{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), name},
        {QStringLiteral("kind"), testStepKindToId(kind)},
        {QStringLiteral("enabled"), enabled},
        {QStringLiteral("pointName"), pointName},
        {QStringLiteral("targetValue"), targetValue},
        {QStringLiteral("verifyReadback"), verifyReadback},
        {QStringLiteral("readbackTolerance"), readbackTolerance},
        {QStringLiteral("expression"), expression},
        {QStringLiteral("hasMinLimit"), hasMinLimit},
        {QStringLiteral("minLimit"), minLimit},
        {QStringLiteral("hasMaxLimit"), hasMaxLimit},
        {QStringLiteral("maxLimit"), maxLimit},
        {QStringLiteral("expectedText"), expectedText},
        {QStringLiteral("settleMs"), settleMs},
        {QStringLiteral("durationMs"), durationMs},
        {QStringLiteral("timeoutMs"), timeoutMs},
        {QStringLiteral("visionWidgetId"), visionWidgetId},
        {QStringLiteral("requireLiveFrame"), requireLiveFrame},
        {QStringLiteral("retryCount"), retryCount},
        {QStringLiteral("retryDelayMs"), retryDelayMs},
        {QStringLiteral("continueOnFail"), continueOnFail},
    };
}

std::optional<TestStepDef> TestStepDef::fromJson(const QJsonObject &obj, QString *error)
{
    TestStepDef step;
    if (!readStringField(obj, "id", &step.id, error) || !readStringField(obj, "name", &step.name, error) ||
        !readStringField(obj, "pointName", &step.pointName, error) ||
        !readStringField(obj, "targetValue", &step.targetValue, error) ||
        !readStringField(obj, "expression", &step.expression, error) ||
        !readStringField(obj, "expectedText", &step.expectedText, error) ||
        !readStringField(obj, "visionWidgetId", &step.visionWidgetId, error))
        return std::nullopt;

    QString kindStr;
    if (!readStringField(obj, "kind", &kindStr, error))
        return std::nullopt;
    if (kindStr.isEmpty()) {
        step.kind = TestStepKind::CheckRange;
    } else {
        const auto parsedKind = testStepKindFromId(kindStr);
        if (!parsedKind) {
            fail(error, tr("不支持的测试步骤类型：%1").arg(kindStr));
            return std::nullopt;
        }
        step.kind = *parsedKind;
    }

    if (!readBoolField(obj, "enabled", true, &step.enabled, error) ||
        !readBoolField(obj, "verifyReadback", true, &step.verifyReadback, error) ||
        !readBoolField(obj, "hasMinLimit", false, &step.hasMinLimit, error) ||
        !readBoolField(obj, "hasMaxLimit", false, &step.hasMaxLimit, error) ||
        !readBoolField(obj, "requireLiveFrame", false, &step.requireLiveFrame, error) ||
        !readBoolField(obj, "continueOnFail", false, &step.continueOnFail, error))
        return std::nullopt;

    if (!readFiniteDouble(obj, "readbackTolerance", 0.01, &step.readbackTolerance, error) ||
        !readFiniteDouble(obj, "minLimit", 0.0, &step.minLimit, error) ||
        !readFiniteDouble(obj, "maxLimit", 100.0, &step.maxLimit, error))
        return std::nullopt;

    if (!readStrictInt(obj, "settleMs", 0, 0, 600000, &step.settleMs, error) ||
        !readStrictInt(obj, "durationMs", 500, 0, 600000, &step.durationMs, error) ||
        !readStrictInt(obj, "timeoutMs", 3000, 50, 600000, &step.timeoutMs, error) ||
        !readStrictInt(obj, "retryCount", 0, 0, 20, &step.retryCount, error) ||
        !readStrictInt(obj, "retryDelayMs", 200, 0, 60000, &step.retryDelayMs, error))
        return std::nullopt;

    return step;
}

QJsonObject TestSequenceDef::toJson() const
{
    QJsonArray stepArray;
    for (const TestStepDef &s : steps)
        stepArray.append(s.toJson());
    QJsonArray cleanupArray;
    for (const TestStepDef &s : cleanupSteps)
        cleanupArray.append(s.toJson());
    return QJsonObject{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), name},
        {QStringLiteral("description"), description},
        {QStringLiteral("requireSerialNumber"), requireSerialNumber},
        {QStringLiteral("serialPattern"), serialPattern},
        {QStringLiteral("stopOnFirstFail"), stopOnFirstFail},
        {QStringLiteral("triggerFaultRecorderOnFail"), triggerFaultRecorderOnFail},
        {QStringLiteral("autoExportReport"), autoExportReport},
        {QStringLiteral("steps"), stepArray},
        {QStringLiteral("cleanupSteps"), cleanupArray},
    };
}

std::optional<TestSequenceDef> TestSequenceDef::fromJson(const QJsonObject &obj, QString *error)
{
    TestSequenceDef seq;
    if (!readStringField(obj, "id", &seq.id, error) || !readStringField(obj, "name", &seq.name, error) ||
        !readStringField(obj, "description", &seq.description, error) ||
        !readStringField(obj, "serialPattern", &seq.serialPattern, error))
        return std::nullopt;

    if (!readBoolField(obj, "requireSerialNumber", true, &seq.requireSerialNumber, error) ||
        !readBoolField(obj, "stopOnFirstFail", true, &seq.stopOnFirstFail, error) ||
        !readBoolField(obj, "triggerFaultRecorderOnFail", true, &seq.triggerFaultRecorderOnFail, error) ||
        !readBoolField(obj, "autoExportReport", true, &seq.autoExportReport, error))
        return std::nullopt;

    const auto readSteps = [&](const char *key, QList<TestStepDef> &outList) -> bool {
        const QJsonValue val = obj.value(QLatin1String(key));
        if (val.isUndefined() || val.isNull())
            return true;
        if (!val.isArray())
            return fail(error, tr("测试序列字段 %1 必须是列表").arg(QLatin1String(key)));
        const QJsonArray arr = val.toArray();
        outList.reserve(arr.size());
        for (const QJsonValue &entry : arr) {
            if (!entry.isObject())
                return fail(error, tr("测试步骤必须是对象"));
            const auto parsed = TestStepDef::fromJson(entry.toObject(), error);
            if (!parsed)
                return false;
            outList.append(*parsed);
        }
        return true;
    };

    if (!readSteps("steps", seq.steps) || !readSteps("cleanupSteps", seq.cleanupSteps))
        return std::nullopt;

    return seq;
}

QList<TestSequenceDef> testSequencesFromLogic(const QJsonObject &logic)
{
    QList<TestSequenceDef> list;
    const QJsonValue val = logic.value(QStringLiteral("testSequences"));
    if (!val.isArray())
        return list;
    const QJsonArray arr = val.toArray();
    list.reserve(arr.size());
    for (const QJsonValue &entry : arr) {
        if (!entry.isObject())
            continue;
        if (const auto seq = TestSequenceDef::fromJson(entry.toObject()))
            list.append(*seq);
    }
    return list;
}

void setTestSequencesInLogic(QJsonObject &logic, const QList<TestSequenceDef> &sequences)
{
    if (sequences.isEmpty()) {
        logic.remove(QStringLiteral("testSequences"));
        return;
    }
    QJsonArray arr;
    for (const TestSequenceDef &seq : sequences)
        arr.append(seq.toJson());
    logic.insert(QStringLiteral("testSequences"), arr);
}

bool hasTestSequences(const QJsonObject &logic)
{
    const QJsonValue val = logic.value(QStringLiteral("testSequences"));
    return val.isArray() && !val.toArray().isEmpty();
}

QString testSequencesProblem(const QJsonObject &logic)
{
    const QJsonValue val = logic.value(QStringLiteral("testSequences"));
    if (val.isUndefined() || val.isNull())
        return {};
    if (!val.isArray())
        return tr("测试序列配置 testSequences 必须是列表");
    const QJsonArray arr = val.toArray();
    if (arr.isEmpty())
        return {};

    QSet<QString> pointNames;
    for (const QJsonValue &entry : logic.value(QStringLiteral("points")).toArray()) {
        const QString name = entry.toObject().value(QStringLiteral("name")).toString().trimmed();
        if (!name.isEmpty())
            pointNames.insert(name);
    }

    QSet<QString> seenSeqIds;
    for (qsizetype i = 0; i < arr.size(); ++i) {
        if (!arr.at(i).isObject())
            return tr("第 %1 条测试序列必须是对象").arg(i + 1);
        QString parseErr;
        const auto parsed = TestSequenceDef::fromJson(arr.at(i).toObject(), &parseErr);
        if (!parsed)
            return tr("第 %1 条测试序列无效：%2").arg(i + 1).arg(parseErr);

        const QString seqId = parsed->id.trimmed();
        const QString seqName = parsed->name.trimmed();
        const QString seqLabel = seqName.isEmpty() ? (seqId.isEmpty() ? QStringLiteral("#%1").arg(i + 1) : seqId)
                                                   : seqName;
        if (seqId.isEmpty() || seenSeqIds.contains(seqId))
            return tr("测试序列 ID 不能为空或重复：%1").arg(seqLabel);
        seenSeqIds.insert(seqId);

        if (seqName.isEmpty())
            return tr("测试序列 %1 的名称不能为空").arg(seqId);

        if (!parsed->serialPattern.isEmpty()) {
            const QRegularExpression rx(parsed->serialPattern);
            if (!rx.isValid())
                return tr("测试序列 %1 的条码正则表达式无效：%2").arg(seqLabel, rx.errorString());
        }

        if (parsed->steps.isEmpty() || parsed->steps.size() > 256)
            return tr("测试序列 %1 的主步骤数量须为 1–256").arg(seqLabel);
        if (std::none_of(parsed->steps.cbegin(), parsed->steps.cend(), [](const TestStepDef &s) { return s.enabled; }))
            return tr("测试序列 %1 至少需要 1 个已启用的主步骤").arg(seqLabel);
        if (parsed->cleanupSteps.size() > 256)
            return tr("测试序列 %1 的清理步骤数量不能超过 256").arg(seqLabel);

        QSet<QString> seenStepIds;
        if (const QString err = validateStepList(parsed->steps, pointNames, seenStepIds, seqLabel, false);
            !err.isEmpty())
            return err;
        if (const QString err = validateStepList(parsed->cleanupSteps, pointNames, seenStepIds, seqLabel, true);
            !err.isEmpty())
            return err;
    }

    return {};
}

QStringList testSequencePointReferences(const QJsonObject &logic, const QString &pointName)
{
    QStringList refs;
    if (pointName.isEmpty())
        return refs;
    const auto sequences = testSequencesFromLogic(logic);
    const auto scan = [&](const QString &seqLabel, const QList<TestStepDef> &steps) {
        for (const TestStepDef &step : steps) {
            const bool usesPoint = (step.kind == TestStepKind::WritePoint || step.kind == TestStepKind::CheckRange);
            const bool usesExpr =
                (step.kind == TestStepKind::WaitCondition || step.kind == TestStepKind::CheckExpression);
            const bool directMatch = usesPoint && (step.pointName == pointName);
            const bool exprMatch =
                usesExpr && !step.expression.trimmed().isEmpty() && Expression::references(step.expression).contains(pointName);
            if (directMatch || exprMatch) {
                const QString stepLabel = step.name.trimmed().isEmpty() ? step.id : step.name.trimmed();
                refs.append(tr("测试序列 %1 · %2").arg(seqLabel, stepLabel));
            }
        }
    };
    for (const TestSequenceDef &seq : sequences) {
        const QString seqLabel = seq.name.trimmed().isEmpty() ? seq.id : seq.name.trimmed();
        scan(seqLabel, seq.steps);
        scan(seqLabel, seq.cleanupSteps);
    }
    refs.removeDuplicates();
    return refs;
}

void renameTestSequencePoint(QJsonObject &logic, const QString &previous, const QString &current)
{
    if (previous.isEmpty() || previous == current || !logic.contains(QStringLiteral("testSequences")))
        return;
    const QJsonValue val = logic.value(QStringLiteral("testSequences"));
    if (!val.isArray())
        return;
    QJsonArray seqs = val.toArray();
    bool anyChanged = false;
    for (qsizetype i = 0; i < seqs.size(); ++i) {
        if (!seqs.at(i).isObject())
            continue;
        QJsonObject seq = seqs.at(i).toObject();
        bool changed = false;
        for (const char *key : {"steps", "cleanupSteps"}) {
            const QLatin1String k(key);
            if (seq.value(k).isArray()) {
                const QJsonArray before = seq.value(k).toArray();
                const QJsonArray after = renameStepsArrayPoint(before, previous, current);
                if (after != before) {
                    seq.insert(k, after);
                    changed = true;
                }
            }
        }
        if (changed) {
            seqs[i] = seq;
            anyChanged = true;
        }
    }
    if (anyChanged)
        logic.insert(QStringLiteral("testSequences"), seqs);
}

void renameTestSequenceWidget(QJsonObject &logic, const QString &previous, const QString &current)
{
    if (previous.isEmpty() || previous == current || !logic.contains(QStringLiteral("testSequences")))
        return;
    const QJsonValue val = logic.value(QStringLiteral("testSequences"));
    if (!val.isArray())
        return;
    QJsonArray seqs = val.toArray();
    bool anyChanged = false;
    for (qsizetype i = 0; i < seqs.size(); ++i) {
        if (!seqs.at(i).isObject())
            continue;
        QJsonObject seq = seqs.at(i).toObject();
        bool changed = false;
        for (const char *key : {"steps", "cleanupSteps"}) {
            const QLatin1String k(key);
            if (seq.value(k).isArray()) {
                const QJsonArray before = seq.value(k).toArray();
                const QJsonArray after = renameStepsArrayWidget(before, previous, current);
                if (after != before) {
                    seq.insert(k, after);
                    changed = true;
                }
            }
        }
        if (changed) {
            seqs[i] = seq;
            anyChanged = true;
        }
    }
    if (anyChanged)
        logic.insert(QStringLiteral("testSequences"), seqs);
}

QStringList testSequenceWidgetIssues(const QJsonObject &logic, const QJsonArray &widgets)
{
    QStringList issues;
    if (!hasTestSequences(logic))
        return issues;
    QHash<QString, QString> widgetTypes;
    visitWidgets(widgets, [&](const QJsonObject &w) {
        const QString id = w.value(QStringLiteral("id")).toString();
        if (!id.isEmpty())
            widgetTypes.insert(id, w.value(QStringLiteral("type")).toString());
        return true;
    });
    const auto checkList = [&](const QString &seqLabel, const QList<TestStepDef> &steps) {
        for (const TestStepDef &step : steps) {
            if (step.kind != TestStepKind::CaptureVision)
                continue;
            const QString target = step.visionWidgetId.trimmed();
            if (target.isEmpty())
                continue;
            if (widgetTypes.value(target) != QLatin1String("VisionView")) {
                const QString stepLabel = step.name.trimmed().isEmpty() ? step.id : step.name.trimmed();
                issues.append(tr("测试序列 %1 · %2 引用的视觉画面控件不存在：%3").arg(seqLabel, stepLabel, target));
            }
        }
    };
    for (const TestSequenceDef &seq : testSequencesFromLogic(logic)) {
        const QString seqLabel = seq.name.trimmed().isEmpty() ? seq.id : seq.name.trimmed();
        checkList(seqLabel, seq.steps);
        checkList(seqLabel, seq.cleanupSteps);
    }
    return issues;
}

} // namespace fhmi
