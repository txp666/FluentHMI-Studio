#include "runtime/recipe_manager.h"

#include "core/binding.h"
#include "core/project_logic.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QLocale>
#include <QtCore/QSaveFile>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QStandardPaths>
#include <QtCore/QUuid>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fhmi {
namespace {

constexpr int kMaxStepIntervalMs = 60000;
constexpr int kMaxVerifyTimeoutMs = 60000;

struct ExactInt64
{
    bool isUnsigned = false;
    qint64 s = 0;
    quint64 u = 0;
};

std::optional<ExactInt64> toExactInt64(const QVariant &value)
{
    switch (value.typeId()) {
    case QMetaType::Char:
    case QMetaType::SChar:
    case QMetaType::Short:
    case QMetaType::Int:
    case QMetaType::Long:
    case QMetaType::LongLong:
        return ExactInt64{false, value.toLongLong(), 0};
    case QMetaType::UChar:
    case QMetaType::UShort:
    case QMetaType::UInt:
    case QMetaType::ULong:
    case QMetaType::ULongLong:
        return ExactInt64{true, 0, value.toULongLong()};
    default:
        return std::nullopt;
    }
}

void splitSignMagnitude(const ExactInt64 &v, bool *negative, quint64 *magnitude)
{
    if (v.isUnsigned) {
        *negative = false;
        *magnitude = v.u;
    } else if (v.s >= 0) {
        *negative = false;
        *magnitude = static_cast<quint64>(v.s);
    } else {
        *negative = true;
        *magnitude = static_cast<quint64>(-(v.s + 1)) + 1ULL;
    }
}

std::optional<bool> parseStrictBooleanText(const QString &raw)
{
    const QString token = raw.trimmed().toCaseFolded();
    if (token == QLatin1String("true") || token == QLatin1String("1") || token == QLatin1String("on") ||
        token == QLatin1String("yes")) {
        return true;
    }
    if (token == QLatin1String("false") || token == QLatin1String("0") || token == QLatin1String("off") ||
        token == QLatin1String("no")) {
        return false;
    }
    return std::nullopt;
}

std::optional<double> parseFiniteDoubleText(const QString &raw)
{
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty())
        return std::nullopt;
    bool ok = false;
    const double value = QLocale::c().toDouble(trimmed, &ok);
    if (!ok || !std::isfinite(value))
        return std::nullopt;
    return value;
}

QString formatDeltaNumber(double delta, int decimals)
{
    if (!std::isfinite(delta) || delta == 0.0)
        return {};
    const QString sign = delta > 0.0 ? QStringLiteral("+") : QString();
    if (decimals >= 0 && decimals <= 6)
        return sign + QString::number(delta, 'f', decimals);
    return sign + QString::number(delta, 'g', 6);
}

QString escapeCsvField(const QString &field)
{
    bool needsQuote = false;
    for (QChar ch : field) {
        if (ch == QLatin1Char(',') || ch == QLatin1Char('"') || ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) {
            needsQuote = true;
            break;
        }
    }
    if (!needsQuote)
        return field;
    QString escaped = field;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QByteArray encodeCsvRow(const QStringList &fields)
{
    QStringList escaped;
    escaped.reserve(fields.size());
    for (const QString &field : fields)
        escaped.append(escapeCsvField(field));
    return (escaped.join(QLatin1Char(',')) + QStringLiteral("\r\n")).toUtf8();
}

bool parseCsvRows(const QString &content, QList<QStringList> *outRows, QString *error)
{
    outRows->clear();
    QString text = content;
    if (!text.isEmpty() && text.at(0) == QChar(0xFEFF))
        text.remove(0, 1);

    QStringList currentRow;
    QString currentField;
    bool inQuotes = false;
    bool fieldStarted = false;

    const qsizetype n = text.size();
    for (qsizetype i = 0; i < n; ++i) {
        const QChar ch = text.at(i);
        if (inQuotes) {
            if (ch == QLatin1Char('"')) {
                if (i + 1 < n && text.at(i + 1) == QLatin1Char('"')) {
                    currentField.append(QLatin1Char('"'));
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                currentField.append(ch);
            }
            continue;
        }

        if (ch == QLatin1Char('"') && !fieldStarted) {
            inQuotes = true;
            fieldStarted = true;
        } else if (ch == QLatin1Char(',')) {
            currentRow.append(currentField);
            currentField.clear();
            fieldStarted = false;
        } else if (ch == QLatin1Char('\r') || ch == QLatin1Char('\n')) {
            if (ch == QLatin1Char('\r') && i + 1 < n && text.at(i + 1) == QLatin1Char('\n'))
                ++i;
            currentRow.append(currentField);
            currentField.clear();
            fieldStarted = false;
            outRows->append(currentRow);
            currentRow.clear();
        } else {
            currentField.append(ch);
            fieldStarted = true;
        }
    }

    if (inQuotes) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "CSV 文件引号未闭合");
        return false;
    }

    if (fieldStarted || !currentField.isEmpty() || !currentRow.isEmpty()) {
        currentRow.append(currentField);
        outRows->append(currentRow);
    }
    return true;
}

bool isEmptyCsvRow(const QStringList &row)
{
    for (const QString &cell : row) {
        if (!cell.trimmed().isEmpty())
            return false;
    }
    return true;
}

QJsonObject recipeItemToJson(const RecipeManager::RecipeItem &item)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("pointName"), item.pointName);
    obj.insert(QStringLiteral("targetValue"), item.targetValue);
    obj.insert(QStringLiteral("selected"), item.selected);
    return obj;
}

QJsonObject recipeToJson(const RecipeManager::Recipe &recipe)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("id"), recipe.id);
    obj.insert(QStringLiteral("name"), recipe.name);
    obj.insert(QStringLiteral("description"), recipe.description);
    obj.insert(QStringLiteral("updatedAtMs"), static_cast<double>(recipe.updatedAtMs));
    QJsonArray items;
    for (const auto &item : recipe.items)
        items.append(recipeItemToJson(item));
    obj.insert(QStringLiteral("items"), items);
    return obj;
}

QString jsonValueToTargetText(const QJsonValue &val)
{
    if (val.isString())
        return val.toString();
    if (val.isBool())
        return val.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (val.isDouble()) {
        const double num = val.toDouble();
        constexpr double limit = 9223372036854775808.0;
        if (std::isfinite(num) && num >= -limit && num < limit && std::trunc(num) == num)
            return QString::number(static_cast<qint64>(num));
        return QString::number(num, 'g', 15);
    }
    return {};
}

bool parseRecipeObject(const QJsonObject &obj, RecipeManager::Recipe *out, QString *error)
{
    const QString name = obj.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty()) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "配方 JSON 缺少有效的 name 字段");
        return false;
    }
    if (obj.contains(QStringLiteral("items")) && !obj.value(QStringLiteral("items")).isArray()) {
        if (error)
            *error = QCoreApplication::translate("fhmi", "配方 JSON 的 items 字段必须是数组");
        return false;
    }

    RecipeManager::Recipe recipe;
    recipe.id = obj.value(QStringLiteral("id")).toString().trimmed();
    recipe.name = name;
    recipe.description = obj.value(QStringLiteral("description")).toString().trimmed();
    recipe.updatedAtMs = static_cast<qint64>(obj.value(QStringLiteral("updatedAtMs")).toDouble(0.0));

    QHash<QString, int> itemIndexByPoint;
    const QJsonArray arr = obj.value(QStringLiteral("items")).toArray();
    for (const QJsonValue &entry : arr) {
        if (!entry.isObject()) {
            if (error)
                *error = QCoreApplication::translate("fhmi", "配方项必须是 JSON 对象");
            return false;
        }
        const QJsonObject itemObj = entry.toObject();
        QString pointName = itemObj.value(QStringLiteral("pointName")).toString().trimmed();
        if (pointName.isEmpty())
            pointName = itemObj.value(QStringLiteral("point")).toString().trimmed();
        if (pointName.isEmpty()) {
            if (error)
                *error = QCoreApplication::translate("fhmi", "配方项缺少有效的参数名称");
            return false;
        }
        const QJsonValue targetVal = itemObj.contains(QStringLiteral("targetValue"))
                                         ? itemObj.value(QStringLiteral("targetValue"))
                                         : itemObj.value(QStringLiteral("value"));
        RecipeManager::RecipeItem item;
        item.pointName = pointName;
        item.targetValue = jsonValueToTargetText(targetVal);
        item.selected = itemObj.value(QStringLiteral("selected")).toBool(true);

        const auto existing = itemIndexByPoint.constFind(pointName);
        if (existing != itemIndexByPoint.constEnd()) {
            recipe.items[existing.value()] = std::move(item);
        } else {
            itemIndexByPoint.insert(pointName, int(recipe.items.size()));
            recipe.items.append(std::move(item));
        }
    }

    *out = std::move(recipe);
    return true;
}

bool isBooleanDeviceBinding(const QJsonObject &bindingObj)
{
    const auto binding = BindingEntry::fromWidget(
        {{QStringLiteral("type"), QStringLiteral("NumericDisplay")}, {QStringLiteral("binding"), bindingObj}});
    if (!binding)
        return false;
    if (binding->s7)
        return binding->s7->type.isBool();
    if (binding->opcua)
        return binding->opcua->dataType == QLatin1String("Boolean");
    if (binding->mc)
        return binding->mc->isBitAccess() || binding->mc->dataType == QLatin1String("bool");
    if (binding->scpi)
        return binding->scpi->dataType == QLatin1String("bool");
    if (binding->plugin)
        return binding->plugin->dataType == QLatin1String("bool");
    if (binding->ads)
        return binding->ads->address.isBit || binding->ads->dataType == QLatin1String("bool");
    if (binding->parseMode == ParseMode::Modbus) {
        const QString area = ModbusArea::prefix(binding->mbArea);
        if (area == QLatin1String("co"))
            return true;
        if (area == QLatin1String("hr") && binding->mbBit >= 0 && binding->mbBit <= 15)
            return true;
    }
    return false;
}

bool isTextDeviceBinding(const QJsonObject &bindingObj)
{
    const auto binding = BindingEntry::fromWidget(
        {{QStringLiteral("type"), QStringLiteral("NumericDisplay")}, {QStringLiteral("binding"), bindingObj}});
    if (!binding)
        return false;
    if (binding->opcua && binding->opcua->dataType == QLatin1String("String"))
        return true;
    if (binding->mc && binding->mc->dataType == QLatin1String("string"))
        return true;
    if (binding->scpi && binding->scpi->dataType == QLatin1String("string"))
        return true;
    if (binding->plugin && binding->plugin->dataType == QLatin1String("string"))
        return true;
    if (binding->ads && binding->ads->dataType == QLatin1String("string"))
        return true;
    return false;
}

} // namespace

RecipeManager::RecipeManager(ProjectData *data, QObject *parent) : QObject(parent), m_data(data)
{
    m_stepTimer.setSingleShot(true);
    connect(&m_stepTimer, &QTimer::timeout, this, &RecipeManager::onStepTimerTimeout);
    if (m_data) {
        connect(m_data, &ProjectData::valuesChanged, this, &RecipeManager::onDataValuesChanged);
    }
}

RecipeManager::~RecipeManager()
{
    m_stepTimer.stop();
}

void RecipeManager::setWriteHandler(WritePointHandler handler) { m_writeHandler = std::move(handler); }

void RecipeManager::setIsolationCheck(IsolationCheckHandler handler) { m_isolationCheck = std::move(handler); }

void RecipeManager::setStorageFilePathForTest(const QString &path) { m_testStorageFilePath = path.trimmed(); }

QString RecipeManager::storageFilePath() const
{
    if (!m_testStorageFilePath.isEmpty())
        return m_testStorageFilePath;

    QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty())
        base = QDir::tempPath() + QStringLiteral("/FluentHMIStudio");

    const QString keySeed = !m_storageKey.isEmpty()
                                ? m_storageKey
                                : (!m_projectFilePath.isEmpty() ? m_projectFilePath : m_projectName);
    const QString hashDir =
        keySeed.isEmpty()
            ? QStringLiteral("default")
            : QString::fromLatin1(
                  QCryptographicHash::hash(keySeed.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
    return QDir(base).filePath(QStringLiteral("recipes/") + hashDir + QStringLiteral("/recipes.json"));
}

void RecipeManager::configureProject(const QJsonObject &logic, const QString &projectName, const QString &storageKey,
                                     const QString &projectFilePath)
{
    if (m_summary.running)
        cancelApply();
    m_stepTimer.stop();
    m_summary = ExecutionSummary{};
    m_phase = ExecPhase::Idle;
    m_currentIndex = 0;
    m_writingPointName.clear();
    m_sampleUpdatedDuringWrite = false;

    m_projectName = projectName;
    m_storageKey = storageKey;
    m_projectFilePath = projectFilePath;

    m_writablePoints.clear();
    m_writableIndexByName.clear();
    m_isTextParam.clear();

    const QJsonArray points = logic.value(QStringLiteral("points")).toArray();
    for (const QJsonValue &entry : points) {
        const QJsonObject point = entry.toObject();
        const QString name = point.value(QStringLiteral("name")).toString();
        if (name.isEmpty() || m_writableIndexByName.contains(name))
            continue;

        if (isProjectParameter(point)) {
            WritablePointInfo info;
            info.name = name;
            info.group = dataPointGroup(point);
            info.unit = point.value(QStringLiteral("unit")).toString();
            info.decimals = dataPointDecimals(point);
            info.kind = PointKind::Parameter;
            info.sourceSummary = tr("工程参数");
            const QJsonValue initVal = point.value(QStringLiteral("initialValue"));
            info.isBoolean = initVal.isBool();
            m_isTextParam.insert(name, initVal.isString());
            m_writableIndexByName.insert(name, int(m_writablePoints.size()));
            m_writablePoints.append(std::move(info));
        } else if (!automationWriteProperties(point).isEmpty()) {
            const QJsonObject bindingObj = point.value(QStringLiteral("binding")).toObject();
            WritablePointInfo info;
            info.name = name;
            info.group = dataPointGroup(point);
            info.unit = point.value(QStringLiteral("unit")).toString();
            info.decimals = dataPointDecimals(point);
            info.kind = PointKind::DevicePoint;
            info.sourceSummary = dataPointSourceText(bindingObj);
            info.isBoolean = isBooleanDeviceBinding(bindingObj);
            m_isTextParam.insert(name, isTextDeviceBinding(bindingObj));
            m_writableIndexByName.insert(name, int(m_writablePoints.size()));
            m_writablePoints.append(std::move(info));
        }
    }

    m_recipes.clear();
    ++m_runGeneration;
    const bool cleared =
        logic.isEmpty() && m_projectName.isEmpty() && m_storageKey.isEmpty() && m_projectFilePath.isEmpty();
    if (!cleared) {
        const QString storePath = storageFilePath();
        if (QFileInfo::exists(storePath)) {
            QList<Recipe> loaded;
            if (loadFromFile(storePath, &loaded)) {
                m_recipes = std::move(loaded);
            }
        } else if (!m_projectFilePath.isEmpty()) {
            const QFileInfo pf(m_projectFilePath);
            const QString seedPath = pf.dir().filePath(pf.completeBaseName() + QStringLiteral(".recipes.json"));
            if (QFileInfo::exists(seedPath)) {
                QList<Recipe> seeded;
                if (loadFromFile(seedPath, &seeded)) {
                    m_recipes = std::move(seeded);
                    persistToDisk();
                }
            }
        }
    }

    emit projectConfigured();
    emit recipesChanged();
    emit executionStateChanged();
}

std::optional<RecipeManager::Recipe> RecipeManager::recipeById(const QString &id) const
{
    const int idx = findRecipeIndex(id);
    if (idx < 0)
        return std::nullopt;
    return m_recipes.at(idx);
}

QString RecipeManager::createRecipeFromCurrent(const QString &name, const QString &description, bool onlyValidCurrent)
{
    const QString cleanName = name.trimmed().isEmpty() ? uniqueRecipeName(tr("新建配方")) : name.trimmed();

    Recipe recipe;
    recipe.id = generateRecipeId();
    recipe.name = cleanName;
    recipe.description = description.trimmed();
    recipe.updatedAtMs = nowEpochMs();

    for (const WritablePointInfo &info : std::as_const(m_writablePoints)) {
        const DataPointSample sample = m_data ? m_data->sample(info.name) : DataPointSample{};
        const bool isCurrent = sample.quality == DataQuality::Current && sample.value.isValid() && !sample.value.isNull();
        if (onlyValidCurrent && !isCurrent)
            continue;

        RecipeItem item;
        item.pointName = info.name;
        item.targetValue = isCurrent ? serializeValueForTarget(info, sample.value) : QString();
        item.selected = isCurrent;
        recipe.items.append(std::move(item));
    }

    m_recipes.append(recipe);
    if (!persistToDisk()) {
        m_recipes.removeLast();
        return {};
    }
    emit recipesChanged();
    return recipe.id;
}

bool RecipeManager::updateRecipeFromCurrent(const QString &recipeId, bool onlyValidCurrent, QString *error)
{
    if (error)
        error->clear();
    const int idx = findRecipeIndex(recipeId);
    if (idx < 0) {
        if (error)
            *error = tr("未找到指定的配方");
        return false;
    }

    Recipe updated = m_recipes.at(idx);
    QHash<QString, RecipeItem> existingByPoint;
    for (const RecipeItem &item : std::as_const(updated.items))
        existingByPoint.insert(item.pointName, item);

    QList<RecipeItem> newItems;
    newItems.reserve(m_writablePoints.size());
    for (const WritablePointInfo &info : std::as_const(m_writablePoints)) {
        const DataPointSample sample = m_data ? m_data->sample(info.name) : DataPointSample{};
        const bool isCurrent = sample.quality == DataQuality::Current && sample.value.isValid() && !sample.value.isNull();
        const auto prevIt = existingByPoint.constFind(info.name);

        if (isCurrent) {
            RecipeItem item;
            item.pointName = info.name;
            item.targetValue = serializeValueForTarget(info, sample.value);
            item.selected = prevIt != existingByPoint.constEnd() ? prevIt->selected : true;
            newItems.append(std::move(item));
        } else if (onlyValidCurrent) {
            if (prevIt != existingByPoint.constEnd())
                newItems.append(prevIt.value());
        } else {
            RecipeItem item;
            item.pointName = info.name;
            item.targetValue = QString();
            item.selected = false;
            newItems.append(std::move(item));
        }
    }

    updated.items = std::move(newItems);
    updated.updatedAtMs = nowEpochMs();

    const Recipe backup = m_recipes.at(idx);
    m_recipes[idx] = std::move(updated);
    if (!persistToDisk(error)) {
        m_recipes[idx] = backup;
        return false;
    }
    emit recipesChanged();
    return true;
}

bool RecipeManager::saveRecipe(const Recipe &recipe, QString *error)
{
    if (error)
        error->clear();
    const QString cleanName = recipe.name.trimmed();
    if (cleanName.isEmpty()) {
        if (error)
            *error = tr("配方名称不能为空");
        return false;
    }

    Recipe normalized = recipe;
    normalized.name = cleanName;
    normalized.description = recipe.description.trimmed();
    normalized.updatedAtMs = nowEpochMs();
    if (normalized.id.isEmpty())
        normalized.id = generateRecipeId();

    const QList<Recipe> backup = m_recipes;
    const int idx = findRecipeIndex(normalized.id);
    if (idx >= 0) {
        m_recipes[idx] = std::move(normalized);
    } else {
        m_recipes.append(std::move(normalized));
    }

    if (!persistToDisk(error)) {
        m_recipes = backup;
        return false;
    }
    emit recipesChanged();
    return true;
}

bool RecipeManager::renameRecipe(const QString &recipeId, const QString &newName, const QString &newDescription,
                                 QString *error)
{
    if (error)
        error->clear();
    const int idx = findRecipeIndex(recipeId);
    if (idx < 0) {
        if (error)
            *error = tr("未找到指定的配方");
        return false;
    }
    const QString cleanName = newName.trimmed();
    if (cleanName.isEmpty()) {
        if (error)
            *error = tr("配方名称不能为空");
        return false;
    }

    const Recipe backup = m_recipes.at(idx);
    m_recipes[idx].name = cleanName;
    m_recipes[idx].description = newDescription.trimmed();
    m_recipes[idx].updatedAtMs = nowEpochMs();

    if (!persistToDisk(error)) {
        m_recipes[idx] = backup;
        return false;
    }
    emit recipesChanged();
    return true;
}

QString RecipeManager::duplicateRecipe(const QString &recipeId, const QString &newName)
{
    const int idx = findRecipeIndex(recipeId);
    if (idx < 0)
        return {};

    Recipe copy = m_recipes.at(idx);
    copy.id = generateRecipeId();
    copy.name = newName.trimmed().isEmpty() ? uniqueRecipeName(tr("%1 副本").arg(copy.name)) : newName.trimmed();
    copy.updatedAtMs = nowEpochMs();

    m_recipes.append(copy);
    if (!persistToDisk()) {
        m_recipes.removeLast();
        return {};
    }
    emit recipesChanged();
    return copy.id;
}

bool RecipeManager::deleteRecipe(const QString &recipeId, QString *error)
{
    if (error)
        error->clear();
    const int idx = findRecipeIndex(recipeId);
    if (idx < 0) {
        if (error)
            *error = tr("未找到指定的配方");
        return false;
    }

    const Recipe backup = m_recipes.at(idx);
    m_recipes.removeAt(idx);
    if (!persistToDisk(error)) {
        m_recipes.insert(idx, backup);
        return false;
    }
    emit recipesChanged();
    return true;
}

bool RecipeManager::importRecipesFromFile(const QString &filePath, QString *error, int *importedCount)
{
    if (error)
        error->clear();
    if (importedCount)
        *importedCount = 0;

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = tr("无法读取配方文件：%1").arg(file.errorString());
        return false;
    }
    const QByteArray raw = file.readAll();
    file.close();

    QList<Recipe> incoming;
    if (filePath.endsWith(QStringLiteral(".csv"), Qt::CaseInsensitive)) {
        QList<QStringList> rows;
        if (!parseCsvRows(QString::fromUtf8(raw), &rows, error))
            return false;

        int headerIdx = -1;
        for (int i = 0; i < rows.size(); ++i) {
            if (!isEmptyCsvRow(rows.at(i))) {
                headerIdx = i;
                break;
            }
        }
        if (headerIdx < 0) {
            if (error)
                *error = tr("CSV 配方文件为空");
            return false;
        }

        const QStringList &header = rows.at(headerIdx);
        if (header.size() < 2) {
            if (error)
                *error = tr("CSV 表头格式无效，需包含 point,value[,selected]");
            return false;
        }
        const QString h0 = header.at(0).trimmed().toCaseFolded();
        const QString h1 = header.at(1).trimmed().toCaseFolded();
        const bool validCol0 = (h0 == QLatin1String("point") || h0 == QLatin1String("pointname") ||
                                h0 == QLatin1String("point_name") || h0 == QLatin1String("参数名称") || // i18n: ignore
                                h0 == QLatin1String("参数"));                                           // i18n: ignore
        const bool validCol1 = (h1 == QLatin1String("value") || h1 == QLatin1String("targetvalue") ||
                                h1 == QLatin1String("target_value") || h1 == QLatin1String("target") ||
                                h1 == QLatin1String("目标值") || h1 == QLatin1String("目标配方值")); // i18n: ignore
        if (!validCol0 || !validCol1) {
            if (error)
                *error = tr("CSV 表头格式无效，需包含 point,value[,selected]");
            return false;
        }

        Recipe recipe;
        recipe.id = generateRecipeId();
        recipe.name = uniqueRecipeName(QFileInfo(filePath).completeBaseName());
        recipe.description = tr("从 CSV 导入：%1").arg(QFileInfo(filePath).fileName());
        recipe.updatedAtMs = nowEpochMs();

        QHash<QString, int> itemIndexByPoint;
        for (int i = headerIdx + 1; i < rows.size(); ++i) {
            const QStringList &row = rows.at(i);
            if (isEmptyCsvRow(row))
                continue;
            if (row.size() < 2) {
                if (error)
                    *error = tr("CSV 第 %1 行列数不足").arg(i + 1);
                return false;
            }
            const QString pointName = row.at(0).trimmed();
            if (pointName.isEmpty()) {
                if (error)
                    *error = tr("CSV 第 %1 行参数名称为空").arg(i + 1);
                return false;
            }
            bool selected = true;
            if (row.size() >= 3 && !row.at(2).trimmed().isEmpty()) {
                const auto parsedBool = parseStrictBooleanText(row.at(2));
                if (!parsedBool) {
                    if (error)
                        *error = tr("CSV 第 %1 行勾选列格式无效：%2").arg(i + 1).arg(row.at(2).trimmed());
                    return false;
                }
                selected = *parsedBool;
            }
            RecipeItem item;
            item.pointName = pointName;
            item.targetValue = row.at(1).trimmed();
            item.selected = selected;

            const auto existing = itemIndexByPoint.constFind(pointName);
            if (existing != itemIndexByPoint.constEnd()) {
                recipe.items[existing.value()] = std::move(item);
            } else {
                itemIndexByPoint.insert(pointName, int(recipe.items.size()));
                recipe.items.append(std::move(item));
            }
        }

        if (recipe.items.isEmpty()) {
            if (error)
                *error = tr("CSV 文件中未包含有效的配方参数项");
            return false;
        }
        incoming.append(std::move(recipe));
    } else {
        if (!loadFromFile(filePath, &incoming, error))
            return false;
        if (incoming.isEmpty()) {
            if (error)
                *error = tr("JSON 文件中未包含有效的配方数据");
            return false;
        }
    }

    const QList<Recipe> backup = m_recipes;
    QSet<QString> usedIds;
    for (const Recipe &existing : std::as_const(m_recipes))
        usedIds.insert(existing.id);

    for (Recipe &rec : incoming) {
        if (rec.id.isEmpty() || usedIds.contains(rec.id))
            rec.id = generateRecipeId();
        usedIds.insert(rec.id);
        if (rec.updatedAtMs <= 0)
            rec.updatedAtMs = nowEpochMs();
        m_recipes.append(rec);
    }

    if (!persistToDisk(error)) {
        m_recipes = backup;
        return false;
    }
    if (importedCount)
        *importedCount = int(incoming.size());
    emit recipesChanged();
    return true;
}

bool RecipeManager::exportRecipeToFile(const QString &recipeId, const QString &filePath, QString *error) const
{
    if (error)
        error->clear();
    const int idx = findRecipeIndex(recipeId);
    if (idx < 0) {
        if (error)
            *error = tr("未找到指定的配方");
        return false;
    }

    const Recipe &recipe = m_recipes.at(idx);
    const QString parentDir = QFileInfo(filePath).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        if (error)
            *error = tr("无法创建导出目录：%1").arg(parentDir);
        return false;
    }

    QByteArray payload;
    if (filePath.endsWith(QStringLiteral(".csv"), Qt::CaseInsensitive)) {
        payload = QByteArray::fromHex("efbbbf");
        payload.append(encodeCsvRow({QStringLiteral("point"), QStringLiteral("value"), QStringLiteral("selected")}));
        for (const RecipeItem &item : recipe.items) {
            payload.append(encodeCsvRow({item.pointName, item.targetValue,
                                         item.selected ? QStringLiteral("true") : QStringLiteral("false")}));
        }
    } else {
        payload = QJsonDocument(recipeToJson(recipe)).toJson(QJsonDocument::Indented);
    }

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly) || file.write(payload) != payload.size() || !file.commit()) {
        if (error)
            *error = tr("导出配方文件失败：%1").arg(file.errorString());
        return false;
    }
    return true;
}

QList<RecipeManager::DiffRow> RecipeManager::compareRecipe(const QString &recipeId, double tolerance) const
{
    QList<DiffRow> rows;
    const int idx = findRecipeIndex(recipeId);
    if (idx < 0)
        return rows;

    const double tol = std::isfinite(tolerance) ? std::max(0.0, tolerance) : 0.0;
    const Recipe &recipe = m_recipes.at(idx);
    QHash<QString, RecipeItem> itemsByName;
    itemsByName.reserve(recipe.items.size());
    for (const RecipeItem &item : recipe.items)
        itemsByName.insert(item.pointName, item);

    rows.reserve(m_writablePoints.size());
    for (const WritablePointInfo &info : m_writablePoints) {
        const auto itemIt = itemsByName.constFind(info.name);
        if (itemIt == itemsByName.constEnd())
            continue;

        const RecipeItem &item = itemIt.value();
        const DataPointSample sample = m_data ? m_data->sample(info.name) : DataPointSample{};
        const bool hasValidCurrent =
            sample.quality == DataQuality::Current && sample.value.isValid() && !sample.value.isNull();

        DiffRow row;
        row.point = info;
        row.currentQuality = sample.quality;
        row.currentText = (sample.value.isValid() && !sample.value.isNull())
                              ? formatValueForPoint(info, sample.value)
                              : QStringLiteral("—");
        row.targetText = item.targetValue;
        row.selected = item.selected;

        QVariant parsedTarget;
        if (!parseTargetValue(info, item.targetValue, &parsedTarget)) {
            row.status = DiffStatus::InvalidTarget;
        } else if (!hasValidCurrent) {
            row.status = DiffStatus::CurrentUnavailable;
        } else {
            QString delta;
            if (valuesMatch(info, sample.value, item.targetValue, tol, &delta)) {
                row.status = DiffStatus::Equal;
            } else {
                row.status = DiffStatus::Different;
                row.deltaText = delta;
            }
        }

        rows.append(std::move(row));
    }
    return rows;
}

bool RecipeManager::startApply(const QString &recipeId, const QStringList &selectedPoints,
                               const ExecutionOptions &options, QString *error)
{
    if (error)
        error->clear();

    if (m_summary.running) {
        if (error)
            *error = tr("配方正在下发中，请等待完成或先中止");
        return false;
    }
    if (!m_writeHandler) {
        if (error)
            *error = tr("当前运行环境未配置参数写入通道");
        return false;
    }
    const int recipeIdx = findRecipeIndex(recipeId);
    if (recipeIdx < 0) {
        if (error)
            *error = tr("未找到指定的配方");
        return false;
    }

    const Recipe &recipe = m_recipes.at(recipeIdx);
    QHash<QString, RecipeItem> itemsByName;
    itemsByName.reserve(recipe.items.size());
    for (const RecipeItem &item : recipe.items)
        itemsByName.insert(item.pointName, item);

    const QSet<QString> selectedSet(selectedPoints.cbegin(), selectedPoints.cend());
    QList<ItemExecResult> execItems;
    for (const WritablePointInfo &info : std::as_const(m_writablePoints)) {
        if (!selectedSet.contains(info.name))
            continue;
        const auto it = itemsByName.constFind(info.name);
        if (it == itemsByName.constEnd())
            continue;

        ItemExecResult res;
        res.pointName = info.name;
        res.targetText = it->targetValue;
        res.state = ItemExecState::Pending;
        execItems.append(std::move(res));
    }

    if (execItems.isEmpty()) {
        if (error)
            *error = tr("没有可写入的已选参数");
        return false;
    }

    m_execOptions = options;
    m_execOptions.stepIntervalMs = std::clamp(m_execOptions.stepIntervalMs, 0, kMaxStepIntervalMs);
    m_execOptions.verifyTimeoutMs = std::clamp(m_execOptions.verifyTimeoutMs, 0, kMaxVerifyTimeoutMs);
    if (!std::isfinite(m_execOptions.tolerance) || m_execOptions.tolerance < 0.0)
        m_execOptions.tolerance = 0.0;

    m_summary = ExecutionSummary{};
    m_summary.running = true;
    m_summary.recipeId = recipe.id;
    m_summary.recipeName = recipe.name;
    m_summary.totalCount = int(execItems.size());
    m_summary.statusMessage = tr("正在下发配方“%1”…").arg(recipe.name);
    m_summary.items = std::move(execItems);

    m_currentIndex = 0;
    m_phase = ExecPhase::ReadyToWrite;
    m_nextStepDueMs = nowEpochMs();
    m_readbackDeadlineMs = 0;
    m_writingPointName.clear();
    m_sampleUpdatedDuringWrite = false;
    ++m_runGeneration;

    emit executionStateChanged();
    advanceExecution();
    return true;
}

void RecipeManager::cancelApply()
{
    if (!m_summary.running)
        return;

    ++m_runGeneration;
    m_stepTimer.stop();
    m_writingPointName.clear();
    m_sampleUpdatedDuringWrite = false;

    for (ItemExecResult &item : m_summary.items) {
        if (item.state == ItemExecState::Pending || item.state == ItemExecState::Writing ||
            item.state == ItemExecState::WaitingReadback) {
            item.state = ItemExecState::SkippedAborted;
            item.message = tr("已由用户中止写入");
        }
    }

    m_summary.running = false;
    m_summary.cancelled = true;
    m_phase = ExecPhase::Idle;
    recomputeSummaryCounts();
    const int okCount = m_summary.verifiedCount + m_summary.writtenUnverifiedCount;
    m_summary.statusMessage =
        tr("已中止下发（成功 %1，失败 %2，跳过 %3）").arg(okCount).arg(m_summary.failedCount).arg(m_summary.skippedCount);

    emit executionStateChanged();
    emit executionFinished(false);
}

void RecipeManager::setClock(std::function<qint64()> clock) { m_clock = std::move(clock); }

qint64 RecipeManager::nowEpochMs() const { return m_clock ? m_clock() : QDateTime::currentMSecsSinceEpoch(); }

void RecipeManager::stepExecution()
{
    if (!m_summary.running)
        return;

    if (m_phase == ExecPhase::WaitingReadback) {
        if (m_currentIndex < 0 || m_currentIndex >= m_summary.items.size()) {
            finishExecution();
            return;
        }
        ItemExecResult &item = m_summary.items[m_currentIndex];
        const WritablePointInfo *info = findWritablePoint(item.pointName);
        if (!info) {
            item.state = ItemExecState::Failed;
            item.message = tr("参数定义不存在");
            handleItemFinished(true);
            return;
        }
        if (nowEpochMs() >= m_readbackDeadlineMs) {
            const DataPointSample sample = m_data ? m_data->sample(info->name) : DataPointSample{};
            const QString actualText = (sample.quality == DataQuality::Current && sample.value.isValid() &&
                                        !sample.value.isNull())
                                           ? formatValueForPoint(*info, sample.value)
                                           : dataQualityText(sample.quality);
            item.readbackText = actualText;
            item.state = ItemExecState::Failed;
            item.message = tr("回读校验失败或超时（期望 %1，实际 %2）").arg(item.targetText, actualText);
            handleItemFinished(true);
            return;
        }
        scheduleNextTimer();
        return;
    }

    if (m_phase == ExecPhase::WaitingStepInterval) {
        if (nowEpochMs() >= m_nextStepDueMs) {
            m_phase = ExecPhase::ReadyToWrite;
            advanceExecution();
        } else {
            scheduleNextTimer();
        }
        return;
    }

    if (m_phase == ExecPhase::ReadyToWrite) {
        advanceExecution();
    }
}

QString RecipeManager::diffStatusLabel(DiffStatus s)
{
    switch (s) {
    case DiffStatus::Equal: return QCoreApplication::translate("fhmi", "一致");
    case DiffStatus::Different: return QCoreApplication::translate("fhmi", "有差异");
    case DiffStatus::CurrentUnavailable: return QCoreApplication::translate("fhmi", "当前值不可用");
    case DiffStatus::InvalidTarget: return QCoreApplication::translate("fhmi", "目标值无效");
    }
    return {};
}

QString RecipeManager::execStateLabel(ItemExecState s)
{
    switch (s) {
    case ItemExecState::Idle: return QCoreApplication::translate("fhmi", "未执行");
    case ItemExecState::Pending: return QCoreApplication::translate("fhmi", "等待下发");
    case ItemExecState::Writing: return QCoreApplication::translate("fhmi", "正在写入");
    case ItemExecState::WaitingReadback: return QCoreApplication::translate("fhmi", "等待回读校验");
    case ItemExecState::Verified: return QCoreApplication::translate("fhmi", "已校验通过");
    case ItemExecState::WrittenUnverified: return QCoreApplication::translate("fhmi", "已写入（未校验）");
    case ItemExecState::Failed: return QCoreApplication::translate("fhmi", "写入/校验失败");
    case ItemExecState::SkippedAborted: return QCoreApplication::translate("fhmi", "已跳过（中止）");
    }
    return {};
}

int RecipeManager::findRecipeIndex(const QString &id) const
{
    for (int i = 0; i < m_recipes.size(); ++i) {
        if (m_recipes.at(i).id == id)
            return i;
    }
    return -1;
}

const RecipeManager::WritablePointInfo *RecipeManager::findWritablePoint(const QString &name) const
{
    const auto it = m_writableIndexByName.constFind(name);
    if (it == m_writableIndexByName.constEnd())
        return nullptr;
    const int idx = it.value();
    if (idx < 0 || idx >= m_writablePoints.size())
        return nullptr;
    return &m_writablePoints.at(idx);
}

QString RecipeManager::generateRecipeId() const
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString RecipeManager::uniqueRecipeName(const QString &baseName) const
{
    const QString stem = baseName.trimmed().isEmpty() ? tr("配方") : baseName.trimmed();
    QSet<QString> existing;
    for (const Recipe &r : m_recipes)
        existing.insert(r.name);
    if (!existing.contains(stem))
        return stem;
    for (int i = 2; i < 10000; ++i) {
        const QString candidate = QStringLiteral("%1 (%2)").arg(stem).arg(i);
        if (!existing.contains(candidate))
            return candidate;
    }
    return stem;
}

bool RecipeManager::isTextParameter(const QString &pointName) const { return m_isTextParam.value(pointName, false); }

bool RecipeManager::effectiveIsBoolean(const WritablePointInfo &info) const
{
    if (info.isBoolean)
        return true;
    if (info.kind == PointKind::DevicePoint && !isTextParameter(info.name) && m_data) {
        const DataPointSample s = m_data->sample(info.name);
        if (s.quality == DataQuality::Current && s.value.typeId() == QMetaType::Bool)
            return true;
    }
    return false;
}

bool RecipeManager::effectiveIsText(const WritablePointInfo &info) const
{
    if (isTextParameter(info.name))
        return true;
    if (info.kind == PointKind::DevicePoint && !info.isBoolean && m_data) {
        const DataPointSample s = m_data->sample(info.name);
        if (s.quality == DataQuality::Current && s.value.typeId() == QMetaType::QString)
            return true;
    }
    return false;
}

QString RecipeManager::serializeValueForTarget(const WritablePointInfo &info, const QVariant &value) const
{
    if (!value.isValid() || value.isNull())
        return {};
    if (effectiveIsBoolean(info)) {
        if (const auto b = bindingBoolean(value))
            return *b ? QStringLiteral("true") : QStringLiteral("false");
        return displayString(value);
    }
    if (effectiveIsText(info))
        return value.toString();
    return dataPointCommandText(value);
}

QString RecipeManager::formatValueForPoint(const WritablePointInfo &info, const QVariant &value) const
{
    if (!value.isValid() || value.isNull())
        return QStringLiteral("—");
    if (effectiveIsBoolean(info)) {
        if (const auto b = bindingBoolean(value))
            return *b ? QStringLiteral("true") : QStringLiteral("false");
        return displayString(value);
    }
    if (effectiveIsText(info))
        return value.toString();
    if (const auto exactInt = toExactInt64(value)) {
        bool neg = false;
        quint64 mag = 0;
        splitSignMagnitude(*exactInt, &neg, &mag);
        constexpr quint64 kMaxExactDoubleInt = 9007199254740992ULL; // 2^53
        if (mag > kMaxExactDoubleInt || info.decimals <= 0 || info.decimals > 6)
            return dataPointCommandText(value);
        const double num = neg ? -static_cast<double>(mag) : static_cast<double>(mag);
        return QString::number(num, 'f', info.decimals);
    }
    if (const auto num = bindingFloat(value)) {
        if (info.decimals >= 0 && info.decimals <= 6) {
            const double scale = std::pow(10.0, info.decimals);
            const double rounded = std::round(*num * scale) / scale;
            if (std::isfinite(rounded) && std::abs(*num - rounded) <= 1e-12)
                return QString::number(*num, 'f', info.decimals);
        }
        return dataPointCommandText(value);
    }
    return displayString(value);
}

bool RecipeManager::parseTargetValue(const WritablePointInfo &info, const QString &targetText, QVariant *outValue,
                                     QString *error) const
{
    if (effectiveIsBoolean(info)) {
        const auto parsed = parseStrictBooleanText(targetText);
        if (!parsed) {
            if (error)
                *error = tr("目标值不是有效的布尔值（支持 true/false/1/0）");
            return false;
        }
        if (outValue)
            *outValue = QVariant(*parsed);
        return true;
    }

    if (effectiveIsText(info)) {
        if (outValue)
            *outValue = QVariant(targetText.trimmed());
        return true;
    }

    const QString trimmed = targetText.trimmed();
    if (trimmed.isEmpty()) {
        if (error)
            *error = tr("目标数值不能为空");
        return false;
    }
    if (!trimmed.contains(QLatin1Char('.')) && !trimmed.contains(QLatin1Char('e'), Qt::CaseInsensitive)) {
        bool intOk = false;
        const qint64 intVal = QLocale::c().toLongLong(trimmed, &intOk);
        if (intOk) {
            if (outValue)
                *outValue = QVariant(intVal);
            return true;
        }
        if (!trimmed.startsWith(QLatin1Char('-'))) {
            bool uintOk = false;
            const quint64 uintVal = QLocale::c().toULongLong(trimmed, &uintOk);
            if (uintOk) {
                if (outValue)
                    *outValue = QVariant(uintVal);
                return true;
            }
        }
    }
    const auto num = parseFiniteDoubleText(trimmed);
    if (!num) {
        if (error)
            *error = tr("目标值不是有效的有限数值：%1").arg(trimmed);
        return false;
    }
    if (outValue)
        *outValue = QVariant(*num);
    return true;
}

bool RecipeManager::valuesMatch(const WritablePointInfo &info, const QVariant &actual, const QString &targetText,
                                double tolerance, QString *deltaOut) const
{
    if (deltaOut)
        deltaOut->clear();

    if (effectiveIsBoolean(info)) {
        const auto targetBool = parseStrictBooleanText(targetText);
        const auto actualBool = bindingBoolean(actual);
        if (!targetBool || !actualBool)
            return false;
        return *targetBool == *actualBool;
    }

    if (effectiveIsText(info))
        return actual.toString().trimmed() == targetText.trimmed();

    QVariant targetVar;
    if (!parseTargetValue(info, targetText, &targetVar))
        return false;

    const double tol = std::isfinite(tolerance) ? std::max(0.0, tolerance) : 0.0;
    const auto actualInt = toExactInt64(actual);
    const auto targetInt = toExactInt64(targetVar);
    if (actualInt && targetInt) {
        bool aNeg = false;
        bool tNeg = false;
        quint64 aMag = 0;
        quint64 tMag = 0;
        splitSignMagnitude(*actualInt, &aNeg, &aMag);
        splitSignMagnitude(*targetInt, &tNeg, &tMag);

        bool targetGreater = false;
        bool overflowDiff = false;
        quint64 absDiff = 0;

        if (aNeg == tNeg) {
            if (tMag == aMag) {
                return true;
            }
            if (!tNeg) {
                targetGreater = (tMag > aMag);
                absDiff = targetGreater ? (tMag - aMag) : (aMag - tMag);
            } else {
                targetGreater = (tMag < aMag);
                absDiff = (tMag > aMag) ? (tMag - aMag) : (aMag - tMag);
            }
        } else {
            targetGreater = !tNeg;
            if (tMag > std::numeric_limits<quint64>::max() - aMag) {
                overflowDiff = true;
                absDiff = std::numeric_limits<quint64>::max();
            } else {
                absDiff = tMag + aMag;
            }
        }

        constexpr double kTwoPow64 = 18446744073709551616.0;
        bool withinTol = false;
        if (overflowDiff) {
            withinTol = (static_cast<double>(tMag) + static_cast<double>(aMag)) <= tol;
        } else if (tol >= kTwoPow64) {
            withinTol = true;
        } else if (tol >= 1.0) {
            withinTol = absDiff <= static_cast<quint64>(std::floor(tol));
        }
        if (withinTol)
            return true;

        if (deltaOut) {
            if (!overflowDiff) {
                *deltaOut = (targetGreater ? QStringLiteral("+") : QStringLiteral("-")) + QString::number(absDiff);
            } else {
                const double approx = (targetGreater ? 1.0 : -1.0) * (static_cast<double>(tMag) + static_cast<double>(aMag));
                *deltaOut = formatDeltaNumber(approx, info.decimals);
            }
        }
        return false;
    }

    const auto targetNum = parseFiniteDoubleText(targetText);
    const auto actualNum = bindingFloat(actual);
    if (!targetNum || !actualNum || !std::isfinite(*actualNum))
        return false;

    const double diff = *targetNum - *actualNum;
    if (std::abs(diff) <= tol)
        return true;

    if (deltaOut)
        *deltaOut = formatDeltaNumber(diff, info.decimals);
    return false;
}

bool RecipeManager::loadFromFile(const QString &filePath, QList<Recipe> *outRecipes, QString *error) const
{
    outRecipes->clear();
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = tr("无法读取配方文件：%1").arg(file.errorString());
        return false;
    }
    const QByteArray raw = file.readAll();
    file.close();

    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseErr);
    if (parseErr.error != QJsonParseError::NoError) {
        if (error)
            *error = tr("配方 JSON 解析失败：%1").arg(parseErr.errorString());
        return false;
    }

    if (doc.isArray()) {
        const QJsonArray arr = doc.array();
        for (const QJsonValue &entry : arr) {
            if (!entry.isObject()) {
                if (error)
                    *error = tr("配方列表元素必须是 JSON 对象");
                return false;
            }
            Recipe rec;
            if (!parseRecipeObject(entry.toObject(), &rec, error))
                return false;
            outRecipes->append(std::move(rec));
        }
        return true;
    }

    if (!doc.isObject()) {
        if (error)
            *error = tr("配方 JSON 根节点必须是对象或数组");
        return false;
    }

    const QJsonObject root = doc.object();
    if (root.contains(QStringLiteral("recipes"))) {
        if (!root.value(QStringLiteral("recipes")).isArray()) {
            if (error)
                *error = tr("配方 JSON 的 recipes 字段必须是数组");
            return false;
        }
        const QJsonArray arr = root.value(QStringLiteral("recipes")).toArray();
        for (const QJsonValue &entry : arr) {
            if (!entry.isObject()) {
                if (error)
                    *error = tr("配方列表元素必须是 JSON 对象");
                return false;
            }
            Recipe rec;
            if (!parseRecipeObject(entry.toObject(), &rec, error))
                return false;
            outRecipes->append(std::move(rec));
        }
        return true;
    }

    if (root.contains(QStringLiteral("recipe")) && root.value(QStringLiteral("recipe")).isObject()) {
        Recipe rec;
        if (!parseRecipeObject(root.value(QStringLiteral("recipe")).toObject(), &rec, error))
            return false;
        outRecipes->append(std::move(rec));
        return true;
    }

    Recipe single;
    if (!parseRecipeObject(root, &single, error))
        return false;
    outRecipes->append(std::move(single));
    return true;
}

bool RecipeManager::persistToDisk(QString *error) const
{
    const QString path = storageFilePath();
    const QString parentDir = QFileInfo(path).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        if (error)
            *error = tr("无法创建配方存储目录：%1").arg(parentDir);
        return false;
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("project"), m_projectName);
    QJsonArray arr;
    for (const Recipe &recipe : m_recipes)
        arr.append(recipeToJson(recipe));
    root.insert(QStringLiteral("recipes"), arr);

    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        if (error)
            *error = tr("保存配方存储文件失败：%1").arg(file.errorString());
        return false;
    }
    return true;
}

void RecipeManager::onDataValuesChanged(const fhmi::Message &values)
{
    if (!m_summary.running)
        return;

    if (!m_writingPointName.isEmpty()) {
        if (values.contains(m_writingPointName))
            m_sampleUpdatedDuringWrite = true;
        return;
    }

    if (m_phase != ExecPhase::WaitingReadback)
        return;
    if (m_currentIndex < 0 || m_currentIndex >= m_summary.items.size())
        return;

    ItemExecResult &item = m_summary.items[m_currentIndex];
    if (!values.contains(item.pointName))
        return;

    const WritablePointInfo *info = findWritablePoint(item.pointName);
    if (!info)
        return;

    const DataPointSample sample = m_data ? m_data->sample(info->name) : DataPointSample{};
    if (sample.quality == DataQuality::Current && sample.value.isValid() && !sample.value.isNull()) {
        item.readbackText = formatValueForPoint(*info, sample.value);
        if (valuesMatch(*info, sample.value, item.targetText, m_execOptions.tolerance)) {
            item.state = ItemExecState::Verified;
            item.message = tr("回读校验通过");
            handleItemFinished(false);
            return;
        }
        emit executionStateChanged();
    }
}

void RecipeManager::onStepTimerTimeout() { stepExecution(); }

void RecipeManager::advanceExecution()
{
    if (m_inAdvanceLoop)
        return;
    const QScopedValueRollback<bool> guard(m_inAdvanceLoop, true);
    while (m_summary.running && m_phase == ExecPhase::ReadyToWrite) {
        if (m_currentIndex >= m_summary.items.size()) {
            finishExecution();
            return;
        }
        executeCurrentItem();
    }
}

void RecipeManager::executeCurrentItem()
{
    const quint64 runGen = m_runGeneration;
    const int idx = m_currentIndex;
    if (idx < 0 || idx >= m_summary.items.size()) {
        finishExecution();
        return;
    }

    const QString pointName = m_summary.items.at(idx).pointName;
    const QString targetText = m_summary.items.at(idx).targetText;
    const WritablePointInfo *infoPtr = findWritablePoint(pointName);
    if (!infoPtr) {
        m_summary.items[idx].state = ItemExecState::Failed;
        m_summary.items[idx].message = tr("参数定义不存在");
        handleItemFinished(true);
        return;
    }
    const WritablePointInfo info = *infoPtr;

    QVariant parsedValue;
    QString parseErr;
    if (!parseTargetValue(info, targetText, &parsedValue, &parseErr)) {
        m_summary.items[idx].state = ItemExecState::Failed;
        m_summary.items[idx].message = parseErr.isEmpty() ? tr("目标值无效") : parseErr;
        handleItemFinished(true);
        return;
    }

    if (info.kind == PointKind::DevicePoint && m_isolationCheck && m_isolationCheck()) {
        m_summary.items[idx].state = ItemExecState::Failed;
        m_summary.items[idx].message =
            tr("当前开启了模拟写入隔离，真实设备参数无法下发；请先关闭写入隔离或仅写入工程参数");
        handleItemFinished(true);
        return;
    }

    m_summary.items[idx].state = ItemExecState::Writing;
    m_summary.items[idx].message = tr("正在写入…");
    m_summary.statusMessage =
        tr("正在写入第 %1/%2 项：%3").arg(idx + 1).arg(m_summary.totalCount).arg(info.name);
    emit executionStateChanged();

    if (!m_summary.running || m_runGeneration != runGen || m_currentIndex != idx || idx >= m_summary.items.size())
        return;

    m_writingPointName = info.name;
    m_sampleUpdatedDuringWrite = false;
    QString writeErr;
    const bool ok = m_writeHandler ? m_writeHandler(info.name, parsedValue, &writeErr) : false;
    const bool updatedDuringWrite = m_sampleUpdatedDuringWrite;
    m_writingPointName.clear();
    m_sampleUpdatedDuringWrite = false;

    if (!m_summary.running || m_runGeneration != runGen || m_currentIndex != idx || idx >= m_summary.items.size())
        return;

    if (!ok) {
        m_summary.items[idx].state = ItemExecState::Failed;
        m_summary.items[idx].message = writeErr.isEmpty() ? tr("参数写入失败") : writeErr;
        handleItemFinished(true);
        return;
    }

    if (!m_execOptions.verifyReadback) {
        m_summary.items[idx].state = ItemExecState::WrittenUnverified;
        m_summary.items[idx].message = tr("已写入（未启用回读校验）");
        handleItemFinished(false);
        return;
    }

    if (info.kind == PointKind::Parameter) {
        const DataPointSample sample = m_data ? m_data->sample(info.name) : DataPointSample{};
        const bool isCurrent =
            sample.quality == DataQuality::Current && sample.value.isValid() && !sample.value.isNull();
        const QString actualText = isCurrent ? formatValueForPoint(info, sample.value) : dataQualityText(sample.quality);
        m_summary.items[idx].readbackText = actualText;
        if (isCurrent && valuesMatch(info, sample.value, targetText, m_execOptions.tolerance)) {
            m_summary.items[idx].state = ItemExecState::Verified;
            m_summary.items[idx].message = tr("回读校验通过");
            handleItemFinished(false);
        } else {
            m_summary.items[idx].state = ItemExecState::Failed;
            m_summary.items[idx].message = tr("回读校验失败或超时（期望 %1，实际 %2）").arg(targetText, actualText);
            handleItemFinished(true);
        }
        return;
    }

    // DevicePoint with readback verification enabled.
    if (updatedDuringWrite) {
        const DataPointSample sample = m_data ? m_data->sample(info.name) : DataPointSample{};
        if (sample.quality == DataQuality::Current && sample.value.isValid() && !sample.value.isNull()) {
            m_summary.items[idx].readbackText = formatValueForPoint(info, sample.value);
            if (valuesMatch(info, sample.value, targetText, m_execOptions.tolerance)) {
                m_summary.items[idx].state = ItemExecState::Verified;
                m_summary.items[idx].message = tr("回读校验通过");
                handleItemFinished(false);
                return;
            }
        }
    }

    m_summary.items[idx].state = ItemExecState::WaitingReadback;
    m_summary.items[idx].message = tr("等待设备回读校验…");
    m_phase = ExecPhase::WaitingReadback;
    m_readbackDeadlineMs = nowEpochMs() + m_execOptions.verifyTimeoutMs;
    m_summary.statusMessage =
        tr("等待回读校验（%1/%2）：%3").arg(idx + 1).arg(m_summary.totalCount).arg(info.name);
    emit executionStateChanged();
    if (!m_summary.running || m_runGeneration != runGen)
        return;
    scheduleNextTimer();
}

void RecipeManager::handleItemFinished(bool failed)
{
    m_stepTimer.stop();
    recomputeSummaryCounts();

    if (failed && m_execOptions.stopOnError) {
        for (int i = m_currentIndex + 1; i < m_summary.items.size(); ++i) {
            if (m_summary.items.at(i).state == ItemExecState::Pending) {
                m_summary.items[i].state = ItemExecState::SkippedAborted;
                m_summary.items[i].message = tr("已触发失败即停保护，跳过后续写入");
            }
        }
        m_summary.abortedByStopOnError = true;
        finishExecution();
        return;
    }

    ++m_currentIndex;
    if (m_currentIndex >= m_summary.items.size()) {
        finishExecution();
        return;
    }

    if (m_execOptions.stepIntervalMs > 0) {
        m_phase = ExecPhase::WaitingStepInterval;
        m_nextStepDueMs = nowEpochMs() + m_execOptions.stepIntervalMs;
        emit executionStateChanged();
        scheduleNextTimer();
    } else {
        m_phase = ExecPhase::ReadyToWrite;
        emit executionStateChanged();
        if (!m_inAdvanceLoop)
            advanceExecution();
    }
}

void RecipeManager::recomputeSummaryCounts()
{
    int verified = 0;
    int writtenUnverified = 0;
    int failed = 0;
    int skipped = 0;
    for (const ItemExecResult &item : std::as_const(m_summary.items)) {
        switch (item.state) {
        case ItemExecState::Verified: ++verified; break;
        case ItemExecState::WrittenUnverified: ++writtenUnverified; break;
        case ItemExecState::Failed: ++failed; break;
        case ItemExecState::SkippedAborted: ++skipped; break;
        default: break;
        }
    }
    m_summary.verifiedCount = verified;
    m_summary.writtenUnverifiedCount = writtenUnverified;
    m_summary.failedCount = failed;
    m_summary.skippedCount = skipped;
    m_summary.completedCount = verified + writtenUnverified + failed + skipped;
}

void RecipeManager::scheduleNextTimer()
{
    if (!m_summary.running) {
        m_stepTimer.stop();
        return;
    }
    qint64 targetMs = 0;
    if (m_phase == ExecPhase::WaitingReadback) {
        targetMs = m_readbackDeadlineMs;
    } else if (m_phase == ExecPhase::WaitingStepInterval) {
        targetMs = m_nextStepDueMs;
    } else {
        return;
    }
    const qint64 remaining = std::max<qint64>(0, targetMs - nowEpochMs());
    m_stepTimer.start(int(std::min<qint64>(remaining, 2147483647LL)));
}

void RecipeManager::finishExecution()
{
    m_stepTimer.stop();
    m_summary.running = false;
    m_phase = ExecPhase::Idle;
    m_writingPointName.clear();
    m_sampleUpdatedDuringWrite = false;
    recomputeSummaryCounts();

    const int okCount = m_summary.verifiedCount + m_summary.writtenUnverifiedCount;
    const bool allSucceeded = !m_summary.cancelled && !m_summary.abortedByStopOnError && m_summary.failedCount == 0 &&
                              m_summary.skippedCount == 0;
    if (m_summary.abortedByStopOnError) {
        m_summary.statusMessage =
            tr("已触发失败即停（成功 %1，失败 %2，跳过 %3）").arg(okCount).arg(m_summary.failedCount).arg(m_summary.skippedCount);
    } else if (allSucceeded) {
        m_summary.statusMessage = tr("下发完成：全部 %1 项参数成功").arg(okCount);
    } else {
        m_summary.statusMessage = tr("下发完成：成功 %1，失败 %2").arg(okCount).arg(m_summary.failedCount);
    }

    emit executionStateChanged();
    emit executionFinished(allSucceeded);
}

bool isTextDeviceBinding(const QJsonObject &bindingObj)
{
    const auto binding = BindingEntry::fromWidget(
        {{QStringLiteral("type"), QStringLiteral("NumericDisplay")}, {QStringLiteral("binding"), bindingObj}});
    if (!binding)
        return false;
    return binding->opcua && binding->opcua->dataType == QLatin1String("String");
}

} // namespace fhmi
