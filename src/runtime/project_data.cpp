#include "runtime/project_data.h"
#include "core/binding.h"
#include "core/expression.h"
#include "core/project_logic.h"
#include "core/widget_rules.h"
#include <QtCore/QCoreApplication>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QLockFile>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUuid>

#include <algorithm>
#include <utility>

namespace fhmi {
namespace {
constexpr int kHistoryRows = 2000;

void appendRecent(QJsonArray &records, const QJsonObject &record)
{
    records.append(record);
    if (records.size() > kHistoryRows)
        records.removeFirst();
}

QJsonArray mergeHistory(const QJsonArray &stored, const QJsonArray &recent = {})
{
    struct Entry
    {
        QJsonValue value;
        QDateTime time;
    };
    QList<Entry> entries;
    QSet<QString> ids;
    entries.reserve(stored.size() + recent.size());
    for (const auto *records : {&stored, &recent}) {
        for (const auto &record : *records) {
            const auto fields = record.toObject();
            const QString id = fields.value(QStringLiteral("entryId")).toString();
            if (!id.isEmpty()) {
                if (ids.contains(id))
                    continue;
                ids.insert(id);
            }
            entries.append({record, QDateTime::fromString(fields.value(QStringLiteral("time")).toString(),
                                                          Qt::ISODateWithMs)});
        }
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) { return a.time < b.time; });
    QJsonArray merged;
    for (qsizetype i = std::max<qsizetype>(0, entries.size() - kHistoryRows); i < entries.size(); ++i)
        merged.append(entries.at(i).value);
    return merged;
}

QJsonArray readHistory(const QString &path, QString &error)
{
    QFile file(path);
    if (!file.exists())
        return {};
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return {};
    }
    const auto document = QJsonDocument::fromJson(file.readAll());
    if (file.error() != QFileDevice::NoError)
        error = file.errorString();
    else if (!document.isArray())
        error = QCoreApplication::translate("fhmi", "报警历史文件格式无效");
    return document.array();
}
}

// All running projects in this process share the writer. Ordinary stop and project switches only
// queue work, so an in-flight batch survives the ProjectData that produced it.
class AlarmHistoryWriter : public QObject
{
    Q_OBJECT

  public:
    AlarmHistoryWriter() : m_retry(new QTimer(this))
    {
        m_retry->setSingleShot(true);
        connect(m_retry, &QTimer::timeout, this, [this] { flush(); });
    }

    void load(const QString &path)
    {
        QString error;
        const auto records = readHistory(path, error);
        if (error.isEmpty()) {
            emit ready(path, mergeHistory(records, m_pending.value(path)));
        } else {
            emit failed(path, tr("报警历史读取失败：%1").arg(error));
        }
    }

    void append(const QString &path, const QJsonObject &record)
    {
        appendRecent(m_pending[path], record);
        if (!m_retry->isActive())
            m_retry->start(250);
    }

    void flush(int shutdownTimeout = 0)
    {
        m_retry->stop();
        QDeadlineTimer deadline(shutdownTimeout);
        for (auto it = m_pending.begin(); it != m_pending.end();) {
            const QString path = it.key();
            QString error;
            QJsonArray merged;
            if (save(path, it.value(), int(deadline.remainingTime()), merged, error)) {
                it = m_pending.erase(it);
                m_reportedErrors.remove(path);
                emit ready(path, merged);
            } else {
                if (!error.isEmpty() && m_reportedErrors.value(path) != error) {
                    m_reportedErrors.insert(path, error);
                    emit failed(path, tr("报警历史保存失败：%1").arg(error));
                }
                ++it;
            }
        }
        if (!m_pending.isEmpty()) {
            if (shutdownTimeout == 0)
                m_retry->start(500);
            else
                qWarning("Could not finish saving all alarm history before shutdown");
        }
    }

  signals:
    void ready(const QString &path, const QJsonArray &records);
    void failed(const QString &path, const QString &message);

  private:
    static bool save(const QString &path, const QJsonArray &records, int waitMs, QJsonArray &merged, QString &error)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QLockFile lock(path + QStringLiteral(".lock"));
        if (!lock.tryLock(waitMs)) {
            if (lock.error() != QLockFile::LockFailedError)
                error = tr("无法锁定报警历史文件：%1").arg(path);
            return false;
        }
        const auto stored = readHistory(path, error);
        if (!error.isEmpty())
            return false;
        merged = mergeHistory(stored, records);
        const auto bytes = QJsonDocument(merged).toJson(QJsonDocument::Compact);
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
            error = file.errorString();
            return false;
        }
        return true;
    }

    QTimer *m_retry;
    QHash<QString, QJsonArray> m_pending;
    QHash<QString, QString> m_reportedErrors;
};

namespace {
class AlarmHistoryService : public QObject
{
  public:
    AlarmHistoryService() : QObject(QCoreApplication::instance()), writer(new AlarmHistoryWriter)
    {
        writer->moveToThread(&m_thread);
        connect(&m_thread, &QThread::finished, writer, &QObject::deleteLater);
        m_thread.start();
    }

    ~AlarmHistoryService() override
    {
        // Only final process shutdown allows the worker to wait briefly for a competing writer.
        QMetaObject::invokeMethod(writer, [writer = writer] { writer->flush(2000); }, Qt::BlockingQueuedConnection);
        m_thread.quit();
        m_thread.wait();
    }

    AlarmHistoryWriter *const writer;

  private:
    QThread m_thread;
};

AlarmHistoryWriter *historyWriter()
{
    static QPointer<AlarmHistoryService> service;
    if (!service)
        service = new AlarmHistoryService;
    return service->writer;
}
} // namespace

QString dataQualityText(DataQuality quality)
{
    const auto tr = [](const char *text) { return QCoreApplication::translate("fhmi", text); };
    switch (quality) {
    case DataQuality::Waiting: return tr("等待数据");
    case DataQuality::Current: return tr("有效");
    case DataQuality::Old: return tr("旧值");
    case DataQuality::Invalid: return tr("数据无效");
    case DataQuality::ConversionFailed: return tr("换算失败");
    case DataQuality::Ambiguous: return tr("来源不唯一");
    case DataQuality::ConfigurationError: return tr("来源配置错误");
    }
    return {};
}

ProjectData::ProjectData(QObject *parent) : QObject(parent)
{
    m_expiry.setInterval(100);
    connect(&m_expiry, &QTimer::timeout, this, &ProjectData::expireSamples);
}

ProjectData::Condition ProjectData::condition(const QString &expression)
{
    const auto refs = Expression::references(expression);
    return {expression, QSet<QString>(refs.cbegin(), refs.cend())};
}

void ProjectData::configure(const QJsonObject &logic, const QString &historyFile)
{
    flushHistory();
    m_historyFile = historyFile;
    m_derived.clear();
    m_alarmConditions.clear();
    m_values = {};
    m_points.clear();
    m_expiry.stop();
    m_states.clear();
    m_history = {};
    m_recent = {};
    m_changed.clear();
    QHash<QString, QString> formulas;
    for (const auto &p : logic.value(QStringLiteral("points")).toArray()) {
        const auto point = p.toObject();
        const QString name = point.value(QStringLiteral("name")).toString();
        Point &state = m_points[name];
        state.staleAfterMs = point.value(QStringLiteral("staleAfterMs")).toInt();
        if (isProjectParameter(point)) {
            state.initial = point.value(QStringLiteral("initialValue")).toVariant();
            state.sample = {state.initial, {}, QDateTime::currentDateTimeUtc(), DataQuality::Current, {}};
        } else if (state.staleAfterMs > 0 && !m_expiry.isActive()) {
            m_expiry.start();
        }
        m_values.insert(name, state.sample.value);
        m_changed.insert(name);
        const QString formula = point.value(QStringLiteral("expression")).toString().trimmed();
        if (!formula.isEmpty())
            formulas.insert(name, formula);
    }
    for (const auto &name : dataPointOrder(logic))
        if (const auto formula = formulas.constFind(name); formula != formulas.cend())
            m_derived.append({name, condition(formula.value())});
    const QDateTime configuredAt = QDateTime::currentDateTimeUtc();
    for (const auto &a : logic.value(QStringLiteral("alarms")).toArray()) {
        const auto alarm = a.toObject();
        AlarmState state;
        state.id = alarm.value(QStringLiteral("id")).toString();
        state.text = alarm.value(QStringLiteral("text")).toString();
        if (state.text.isEmpty())
            state.text = state.id;
        state.level = alarm.value(QStringLiteral("level")).toInt(2);
        state.ackRequired = alarm.value(QStringLiteral("ackRequired")).toBool(true);
        state.unknownAt = configuredAt;
        m_states.append(state);
        m_alarmConditions.append(condition(alarm.value(QStringLiteral("condition")).toString()));
    }
    if (!historyFile.isEmpty()) {
        auto *writer = historyWriter();
        connect(writer, &AlarmHistoryWriter::ready, this, &ProjectData::updateHistory, Qt::UniqueConnection);
        connect(writer, &AlarmHistoryWriter::failed, this, &ProjectData::reportHistoryError, Qt::UniqueConnection);
        QMetaObject::invokeMethod(writer, [writer, historyFile] { writer->load(historyFile); }, Qt::QueuedConnection);
    }
    m_initialEvaluation = true;
}
DataPointSample ProjectData::sample(const QString &name) const
{
    const auto point = m_points.constFind(name);
    return point == m_points.cend() ? DataPointSample{} : point->sample;
}

DataPointSample ProjectData::parameterSample(const QString &name) const
{
    const auto point = m_points.constFind(name);
    return point != m_points.cend() && point->initial.isValid() ? point->sample : DataPointSample{};
}

void RoutedSample::update(DataPointSample sample)
{
    const auto &source = sample.source;
    if (m_primary) {
        const auto &primary = m_primary->source;
        const bool sameDevice = primary.connectionId == source.connectionId && primary.deviceKey() == source.deviceKey();
        const bool sameStream = primary.stream == source.stream && primary.endpoint == source.endpoint;
        // A surviving TCP peer may send this field for the first time after the primary closes.
        // Only a newly opened session can be a reconnect at a different port.
        const bool conflictingPeer = sameDevice && primary.endpoint != source.endpoint && (source.stream <= m_closedEpoch ||
            std::any_of(m_otherSources.cbegin(), m_otherSources.cend(), [&](const DataSource &peer) {
                return peer.connectionId == source.connectionId && peer.deviceKey() == source.deviceKey();
            }));
        if (!sameDevice || (!sameStream && (m_present || conflictingPeer || m_otherSources.contains(source.stream)))) {
            m_otherSources.insert(source.stream, source);
            return;
        }
    }
    m_primary = std::move(sample);
    m_present = true;
}

bool RoutedSample::close(quint64 stream)
{
    if (m_present && m_primary->source.stream == stream) {
        if (!m_primary->source.device.isEmpty() && !m_primary->source.endpoint.isEmpty())
            m_closedEpoch = nextDataStream();
        m_present = false;
        return true;
    }
    return m_otherSources.remove(stream);
}

bool RoutedSample::markOld(quint64 stream)
{
    if (!m_present || m_primary->source.stream != stream || m_primary->quality == DataQuality::Old)
        return false;
    m_primary->quality = DataQuality::Old;
    return true;
}

bool RoutedSample::expire(const QDateTime &now, int ageMs)
{
    return m_present && m_primary->quality == DataQuality::Current && m_primary->timestamp.msecsTo(now) >= ageMs &&
           markOld(m_primary->source.stream);
}

DataPointSample RoutedSample::sample() const
{
    if (!m_primary)
        return {};
    const auto label = [](const DataSource &source) {
        const auto peer = source.endpoint.isEmpty() ? source.device : source.endpoint;
        return peer.isEmpty() ? source.connectionId : source.connectionId + QStringLiteral(" / ") + peer;
    };
    if (!m_present)
        return {{}, m_primary->source, {}, DataQuality::Old,
                ProjectData::tr("等待原来源 %1 重新送达数据").arg(label(m_primary->source))};
    if (!m_otherSources.isEmpty()) {
        QStringList sources{label(m_primary->source)};
        for (const auto &source : m_otherSources)
            sources.append(label(source));
        sources.removeDuplicates();
        sources.sort();
        return {{}, m_primary->source, {}, DataQuality::Ambiguous,
                ProjectData::tr("收到多个来源的数据 · %1").arg(sources.join(QStringLiteral(", ")))};
    }
    return *m_primary;
}

void ProjectData::publish(const QString &name, Point &point, DataPointSample sample)
{
    m_values.insert(name, sample.quality == DataQuality::Current ? sample.value : QVariant());
    if (!sample.value.isValid())
        sample.value = point.sample.value;
    if (!sample.timestamp.isValid())
        sample.timestamp = point.sample.timestamp;
    point.sample = std::move(sample);
    m_changed.insert(name);
}

void ProjectData::setSample(const QString &name, const QVariant &value, const DataSource &source, DataQuality quality,
                            const QDateTime &timestamp, const QString &detail)
{
    const auto point = m_points.find(name);
    if (point == m_points.end() || point->initial.isValid())
        return;
    point->source.update({value, source, timestamp.isValid() ? timestamp : QDateTime::currentDateTimeUtc(), quality, detail});
    publish(name, *point, point->source.sample());
}

void ProjectData::setProblem(const QString &name, DataQuality quality, const QString &detail)
{
    const auto point = m_points.find(name);
    if (point == m_points.end())
        return;
    auto sample = point->sample;
    sample.quality = quality;
    sample.detail = detail;
    publish(name, *point, std::move(sample));
}

bool ProjectData::setParameter(const QString &name, const QString &text, bool invalidateOnError,
                               const LineInputRules *inputRules)
{
    const auto point = m_points.find(name);
    if (point == m_points.end() || !point->initial.isValid())
        return false;
    QVariant value = text;
    const int type = point->initial.typeId();
    const bool exactInteger = inputRules && inputRules->isInteger() && type != QMetaType::QString &&
                              type != QMetaType::Bool;
    if (type == QMetaType::Bool) {
        const auto parsed = bindingBoolean(text);
        value = parsed ? QVariant(*parsed) : QVariant();
    } else if (exactInteger) {
        const QString literal = text.trimmed();
        bool ok = false;
        if (const auto integer = literal.toLongLong(&ok); ok) {
            value = QVariant(integer);
        } else {
            const auto magnitude = literal.toULongLong(&ok);
            value = ok && !literal.startsWith(u'-') ? QVariant(magnitude) : QVariant();
        }
    } else if (type != QMetaType::QString) {
        const auto parsed = bindingFloat(text);
        value = parsed ? QVariant(*parsed) : QVariant();
    }
    if (!value.isValid()) {
        if (invalidateOnError) {
            setProblem(name, DataQuality::Invalid, tr("工程参数的值与类型不匹配"));
            evaluate();
        }
        return false;
    }
    if (inputRules) {
        // The parameter's type can change a value, for example by converting it to a boolean.
        const auto converted = inputRules->check(dataPointCommandText(value));
        if (!converted.text || !converted.feedback.isEmpty()) {
            if (invalidateOnError)
                invalidateParameter(name, tr("工程参数转换后的值超出输入范围或类型"));
            return false;
        }
    }
    // Qt can compare an integer and a double as equal even when the double lost a digit.
    if (point->sample.quality == DataQuality::Current &&
        (!exactInteger || point->sample.value.metaType() == value.metaType()) && point->sample.value == value)
        return true;
    publish(name, *point, {value, {}, QDateTime::currentDateTimeUtc(), DataQuality::Current, {}});
    evaluate();
    return true;
}

void ProjectData::invalidateParameter(const QString &name, const QString &detail)
{
    const auto point = m_points.constFind(name);
    if (point == m_points.cend() || !point->initial.isValid() ||
        (point->sample.quality == DataQuality::Invalid && point->sample.detail == detail))
        return;
    setProblem(name, DataQuality::Invalid, detail);
    evaluate();
}

void ProjectData::markOld(const QString &name, quint64 stream)
{
    const auto point = m_points.find(name);
    if (point == m_points.end())
        return;
    if (point->source.markOld(stream))
        publish(name, *point, point->source.sample());
}

void ProjectData::expireSamples()
{
    const auto now = QDateTime::currentDateTimeUtc();
    for (auto point = m_points.begin(); point != m_points.end(); ++point) {
        if (point->staleAfterMs <= 0)
            continue;
        if (point->source.expire(now, point->staleAfterMs))
            publish(point.key(), *point, point->source.sample());
    }
    evaluate();
}

void ProjectData::invalidateStream(quint64 stream)
{
    for (auto point = m_points.begin(); point != m_points.end(); ++point)
        if (point->source.close(stream))
            publish(point.key(), *point, point->source.sample());
    evaluate();
}
void ProjectData::clearValues()
{
    for (auto point = m_points.begin(); point != m_points.end(); ++point) {
        point->source = {};
        if (!point->initial.isValid() && point->sample.quality != DataQuality::ConfigurationError)
            setProblem(point.key(), DataQuality::Waiting);
    }
    evaluate();
}
QVariant ProjectData::calculate(const QString &expression) const
{
    // Unknown/disconnected inputs must not silently become a healthy/zero state.
    const auto resolve = [this](const QString &name) -> QVariant {
        const auto value = m_values.value(name);
        const auto number = bindingFloat(value);
        if (!number)
            return {};
        if (value.typeId() == QMetaType::QString) {
            bool integer = false;
            const auto n = value.toString().toLongLong(&integer);
            return integer ? QVariant(n) : QVariant(*number);
        }
        return value;
    };
    return Expression::evaluate(expression, {}, resolve);
}
void ProjectData::evaluate()
{
    const bool initial = std::exchange(m_initialEvaluation, false);
    if (!initial && m_changed.isEmpty())
        return;
    auto touched = std::exchange(m_changed, {});
    for (const auto &derived : m_derived) {
        if (!initial && !touched.contains(derived.name) && !derived.formula.inputs.intersects(touched))
            continue;
        const auto value = calculate(derived.formula.expression);
        const auto validity = value.isValid() ? DataQuality::Current : DataQuality::Invalid;
        publish(derived.name, m_points[derived.name], {value, {}, QDateTime::currentDateTimeUtc(), validity, {}});
        m_changed.remove(derived.name);
        touched.insert(derived.name);
    }
    Message changes;
    for (const auto &name : touched)
        changes.insert(name, m_values.value(name));
    emit valuesChanged(changes);
    bool changed = false;
    const auto now = QDateTime::currentDateTimeUtc();
    for (qsizetype i = 0; i < m_states.size(); ++i) {
        const auto &condition = m_alarmConditions.at(i);
        if (!initial && !condition.inputs.intersects(touched))
            continue;
        auto &state = m_states[i];
        const auto value = bindingBoolean(calculate(condition.expression));
        const bool wasKnown = state.known;
        state.known = value.has_value();
        if (!state.known) {
            if (initial || wasKnown || !state.unknownAt.isValid()) {
                state.unknownAt = now;
                changed = true;
            }
            continue;
        }
        changed |= !wasKnown;
        state.unknownAt = {};
        if (*value == state.active)
            continue;
        state.active = *value;
        changed = true;
        if (*value) {
            state.acknowledged = !state.ackRequired;
            state.silenced = false;
            state.raisedAt = now;
            state.clearedAt = {};
            record(state, QStringLiteral("raised"), now);
            emit alarmRaised(state);
        } else {
            state.clearedAt = now;
            record(state, QStringLiteral("cleared"), now);
        }
    }
    if (changed)
        emit alarmsChanged();
}
bool ProjectData::audible() const
{
    for (const auto &state : m_states)
        if (state.active && !state.silenced && (!state.ackRequired || !state.acknowledged))
            return true;
    return false;
}
void ProjectData::acknowledge(const QString &id)
{
    bool changed = false;
    for (auto &state : m_states)
        if ((id.isEmpty() || state.id == id) && !state.acknowledged) {
            state.acknowledged = true;
            changed = true;
            record(state, QStringLiteral("acknowledged"), QDateTime::currentDateTimeUtc());
        }
    if (changed)
        emit alarmsChanged();
}
void ProjectData::silence()
{
    bool changed = false;
    for (auto &state : m_states)
        if (state.outstanding() && !state.silenced) {
            state.silenced = true;
            changed = true;
            record(state, QStringLiteral("silenced"), QDateTime::currentDateTimeUtc());
        }
    if (changed)
        emit alarmsChanged();
}
void ProjectData::record(const AlarmState &state, const QString &event, const QDateTime &time)
{
    const QJsonObject entry{{QStringLiteral("entryId"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
                            {QStringLiteral("time"), time.toString(Qt::ISODateWithMs)},
                            {QStringLiteral("id"), state.id},
                            {QStringLiteral("text"), state.text},
                            {QStringLiteral("level"), state.level},
                            {QStringLiteral("event"), event}};
    appendRecent(m_history, entry);
    if (m_historyFile.isEmpty())
        return;
    appendRecent(m_recent, entry);
    auto *writer = historyWriter();
    QMetaObject::invokeMethod(writer, [writer, path = m_historyFile, entry] { writer->append(path, entry); },
                              Qt::QueuedConnection);
}
void ProjectData::flushHistory()
{
    if (m_historyFile.isEmpty())
        return;
    auto *writer = historyWriter();
    QMetaObject::invokeMethod(writer, [writer] { writer->flush(); }, Qt::QueuedConnection);
}
void ProjectData::updateHistory(const QString &file, const QJsonArray &records)
{
    if (file != m_historyFile)
        return;
    const auto merged = mergeHistory(records, m_recent);
    if (merged != m_history) {
        m_history = merged;
        emit historyChanged();
    }
}
void ProjectData::reportHistoryError(const QString &file, const QString &message)
{
    if (file == m_historyFile)
        emit storageError(message);
}
} // namespace fhmi

#include "project_data.moc"
