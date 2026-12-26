#pragma once

#include "runtime/project_data.h"

#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QVariant>

#include <functional>
#include <optional>

namespace fhmi {

class RecipeManager : public QObject
{
    Q_OBJECT
  public:
    using WritePointHandler = std::function<bool(const QString &pointName, const QVariant &value, QString *error)>;
    using IsolationCheckHandler = std::function<bool()>;

    enum class PointKind { Parameter, DevicePoint };

    struct WritablePointInfo
    {
        QString name;
        QString group;
        QString unit;
        int decimals = -1;
        PointKind kind = PointKind::Parameter;
        QString sourceSummary;
        bool isBoolean = false;
    };

    struct RecipeItem
    {
        QString pointName;
        QString targetValue;
        bool selected = true;
    };

    struct Recipe
    {
        QString id;
        QString name;
        QString description;
        qint64 updatedAtMs = 0;
        QList<RecipeItem> items;
    };

    enum class DiffStatus { Equal, Different, CurrentUnavailable, InvalidTarget };

    struct DiffRow
    {
        WritablePointInfo point;
        QString currentText;
        DataQuality currentQuality = DataQuality::Waiting;
        QString targetText;
        bool selected = true;
        DiffStatus status = DiffStatus::CurrentUnavailable;
        QString deltaText;
    };

    struct ExecutionOptions
    {
        int stepIntervalMs = 50;
        bool verifyReadback = true;
        int verifyTimeoutMs = 1500;
        double tolerance = 0.001;
        bool stopOnError = true;
    };

    enum class ItemExecState
    {
        Idle,
        Pending,
        Writing,
        WaitingReadback,
        Verified,
        WrittenUnverified,
        Failed,
        SkippedAborted
    };

    struct ItemExecResult
    {
        QString pointName;
        QString targetText;
        QString readbackText;
        ItemExecState state = ItemExecState::Idle;
        QString message;
    };

    struct ExecutionSummary
    {
        bool running = false;
        QString recipeId;
        QString recipeName;
        int totalCount = 0;
        int completedCount = 0;
        int verifiedCount = 0;
        int writtenUnverifiedCount = 0;
        int failedCount = 0;
        int skippedCount = 0;
        bool abortedByStopOnError = false;
        bool cancelled = false;
        QString statusMessage;
        QList<ItemExecResult> items;
    };

    explicit RecipeManager(ProjectData *data, QObject *parent = nullptr);
    ~RecipeManager() override;

    ProjectData *projectData() const { return m_data.data(); }

    void setWriteHandler(WritePointHandler handler);
    void setIsolationCheck(IsolationCheckHandler handler);
    void setStorageFilePathForTest(const QString &path);
    QString storageFilePath() const;

    void configureProject(const QJsonObject &logic, const QString &projectName, const QString &storageKey = {},
                          const QString &projectFilePath = {});

    QList<WritablePointInfo> writablePoints() const { return m_writablePoints; }
    QList<Recipe> recipes() const { return m_recipes; }
    std::optional<Recipe> recipeById(const QString &id) const;

    QString createRecipeFromCurrent(const QString &name, const QString &description = {},
                                    bool onlyValidCurrent = false);
    bool updateRecipeFromCurrent(const QString &recipeId, bool onlyValidCurrent = true, QString *error = nullptr);
    bool saveRecipe(const Recipe &recipe, QString *error = nullptr);
    bool renameRecipe(const QString &recipeId, const QString &newName, const QString &newDescription,
                      QString *error = nullptr);
    QString duplicateRecipe(const QString &recipeId, const QString &newName = {});
    bool deleteRecipe(const QString &recipeId, QString *error = nullptr);

    bool importRecipesFromFile(const QString &filePath, QString *error = nullptr, int *importedCount = nullptr);
    bool exportRecipeToFile(const QString &recipeId, const QString &filePath, QString *error = nullptr) const;

    QList<DiffRow> compareRecipe(const QString &recipeId, double tolerance = 0.001) const;

    bool startApply(const QString &recipeId, const QStringList &selectedPoints, const ExecutionOptions &options,
                    QString *error = nullptr);
    void cancelApply();
    bool isApplying() const { return m_summary.running; }
    ExecutionSummary executionSummary() const { return m_summary; }

    // Deterministic 0-sleep test hooks
    void setClock(std::function<qint64()> clock);
    qint64 nowEpochMs() const;
    void stepExecution();

    static QString diffStatusLabel(DiffStatus s);
    static QString execStateLabel(ItemExecState s);

  signals:
    void projectConfigured();
    void recipesChanged();
    void executionStateChanged();
    void executionFinished(bool allSucceeded);

  private:
    enum class ExecPhase { Idle, ReadyToWrite, WaitingReadback, WaitingStepInterval };

    int findRecipeIndex(const QString &id) const;
    const WritablePointInfo *findWritablePoint(const QString &name) const;
    QString generateRecipeId() const;
    QString uniqueRecipeName(const QString &baseName) const;
    bool isTextParameter(const QString &pointName) const;
    bool effectiveIsBoolean(const WritablePointInfo &info) const;
    bool effectiveIsText(const WritablePointInfo &info) const;

    QString formatValueForPoint(const WritablePointInfo &info, const QVariant &value) const;
    QString serializeValueForTarget(const WritablePointInfo &info, const QVariant &value) const;
    bool parseTargetValue(const WritablePointInfo &info, const QString &targetText, QVariant *outValue,
                          QString *error = nullptr) const;
    bool valuesMatch(const WritablePointInfo &info, const QVariant &actual, const QString &targetText,
                     double tolerance, QString *deltaOut = nullptr) const;

    bool loadFromFile(const QString &filePath, QList<Recipe> *outRecipes, QString *error = nullptr) const;
    bool persistToDisk(QString *error = nullptr) const;

    void onDataValuesChanged(const fhmi::Message &values);
    void onStepTimerTimeout();
    void advanceExecution();
    void executeCurrentItem();
    void handleItemFinished(bool failed);
    void recomputeSummaryCounts();
    void scheduleNextTimer();
    void finishExecution();

    QPointer<ProjectData> m_data;
    WritePointHandler m_writeHandler;
    IsolationCheckHandler m_isolationCheck;
    std::function<qint64()> m_clock;
    QTimer m_stepTimer;

    QString m_projectName;
    QString m_storageKey;
    QString m_projectFilePath;
    QString m_testStorageFilePath;

    QList<WritablePointInfo> m_writablePoints;
    QHash<QString, int> m_writableIndexByName;
    QHash<QString, bool> m_isTextParam;
    QList<Recipe> m_recipes;

    ExecutionOptions m_execOptions;
    ExecutionSummary m_summary;
    ExecPhase m_phase = ExecPhase::Idle;
    int m_currentIndex = 0;
    qint64 m_nextStepDueMs = 0;
    qint64 m_readbackDeadlineMs = 0;
    QString m_writingPointName;
    bool m_sampleUpdatedDuringWrite = false;
    bool m_inAdvanceLoop = false;
    quint64 m_runGeneration = 0;
};

} // namespace fhmi
