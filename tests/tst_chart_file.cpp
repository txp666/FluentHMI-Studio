#include "core/chart_file.h"

#include <QtCore/QBuffer>
#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtTest/QtTest>

#include <cmath>
#include <limits>

using namespace fhmi;

Q_DECLARE_METATYPE(fhmi::PyJsonValue)

namespace {

PyJsonValue member(const PyJsonValue &object, const char *name)
{
    for (size_t i = 0; i < object.keys.size(); ++i) {
        if (object.keys[i] == QLatin1String(name)) {
            return object.items[i];
        }
    }
    return {};
}

QStringList texts(const PyJsonValue &array)
{
    QStringList out;
    for (const PyJsonValue &item : array.items) {
        out.append(item.text);
    }
    return out;
}

QList<QList<double>> numbers(const PyJsonValue &array)
{
    QList<QList<double>> out;
    for (const PyJsonValue &curve : array.items) {
        QList<double> samples;
        for (const PyJsonValue &item : curve.items) {
            samples.append(item.number);
        }
        out.append(samples);
    }
    return out;
}

} // namespace

class TestChartFile : public QObject
{
    Q_OBJECT

  private slots:
    // tests/data/chart_file_vectors.json, made by PyQt UI Designer's chart: what it saves for given curves,
    // byte for byte, and what it reads from given files (or refuses). Read with parsePyJson, since
    // QJsonDocument turns the -0.0 a save case writes into 0.
    void goldenVectors_data()
    {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<PyJsonValue>("vector");
        QFile file(QStringLiteral(FHMI_TEST_DATA_DIR "/chart_file_vectors.json"));
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.errorString()));
        PyJsonValue document;
        QString error;
        QVERIFY2(parsePyJson(QString::fromUtf8(file.readAll()), &document, &error), qPrintable(error));
        for (const char *kind : {"save", "load"}) {
            const PyJsonValue cases = member(document, kind);
            QVERIFY(!cases.items.empty());
            for (const PyJsonValue &vector : cases.items) {
                const QString title = QStringLiteral("%1: %2").arg(QLatin1String(kind), member(vector, "title").text);
                QTest::newRow(title.toUtf8().constData()) << QString::fromLatin1(kind) << vector;
            }
        }
    }

    void goldenVectors()
    {
        QFETCH(QString, kind);
        QFETCH(PyJsonValue, vector);
        if (kind == QLatin1String("save")) {
            const QStringList names = texts(member(vector, "names"));
            const QList<QList<double>> values = numbers(member(vector, "values"));
            for (const auto &[format, key] :
                 {std::pair(ChartFileFormat::Csv, "csv"), std::pair(ChartFileFormat::Json, "json")}) {
                QList<ChartSamples> samples;
                for (const QList<double> &curve : values) {
                    samples.append([curve, next = qsizetype(0)](double *value) mutable {
                        if (next >= curve.size()) {
                            return false;
                        }
                        *value = curve.at(next++);
                        return true;
                    });
                }
                QBuffer buffer;
                buffer.open(QIODevice::WriteOnly);
                QString error;
                QVERIFY2(writeChartFile(&buffer, format, names, samples, &error), qPrintable(error));
                QCOMPARE(QString::fromUtf8(buffer.data()), member(vector, key).text);
            }
            return;
        }
        const ChartFileFormat format =
            member(vector, "format").text == QLatin1String("json") ? ChartFileFormat::Json : ChartFileFormat::Csv;
        QStringList names;
        QList<QList<double>> values;
        QString error;
        const bool loaded = readChartFile(member(vector, "text").text.toUtf8(), format, &names, &values, &error);
        if (member(vector, "error").flag) {
            QVERIFY2(!loaded, qPrintable(names.join(QLatin1Char(','))));
            QVERIFY(!error.isEmpty());
            return;
        }
        QVERIFY2(loaded, qPrintable(error));
        QCOMPARE(names, texts(member(vector, "names")));
        QCOMPARE(values, numbers(member(vector, "values")));
    }

    void chartHistoryEmptyAndCapacityBoundaries()
    {
        ChartHistory empty;
        QCOMPARE(empty.count(), qint64(0));
        QVERIFY(!empty.firstTimestampMs().has_value());
        QVERIFY(!empty.last().has_value());
        QVERIFY(empty.tail(0).isEmpty());
        QVERIFY(empty.tail(5).isEmpty());
        QVERIFY(empty.tail(-3).isEmpty());
        QVERIFY(empty.timedTail(0).isEmpty());
        QVERIFY(empty.timedTail(5).isEmpty());
        QVERIFY(empty.timedTail(-3).isEmpty());

        bool failed = false;
        double sample = 0.0;
        auto reader = empty.samples(&failed);
        QVERIFY(!reader(&sample));
        QVERIFY(!failed);

        // Non-positive capacity is clamped to 1 for in-memory cache while preserving all samples on disk.
        ChartHistory clamped(0);
        QString error;
        QVERIFY2(clamped.append(1.25, 1000, &error), qPrintable(error));
        QVERIFY2(clamped.append(2.5, 2000, &error), qPrintable(error));
        QCOMPARE(clamped.count(), qint64(2));
        QVERIFY(clamped.firstTimestampMs().has_value());
        QCOMPARE(*clamped.firstTimestampMs(), qint64(1000));
        QVERIFY(clamped.last().has_value());
        QCOMPARE(*clamped.last(), 2.5);
        QCOMPARE(clamped.tail(5), QList<double>({2.5}));
        const auto timed = clamped.timedTail(5);
        QCOMPARE(timed.size(), qsizetype(1));
        QCOMPARE(timed.at(0).timestampMs, qint64(2000));
        QCOMPARE(timed.at(0).value, 2.5);

        QList<double> all;
        reader = clamped.samples(&failed);
        while (reader(&sample)) {
            all.append(sample);
        }
        QVERIFY(!failed);
        QCOMPARE(all, QList<double>({1.25, 2.5}));
    }

    void chartHistoryTimedAppendTailAndFirstTimestamp()
    {
        ChartHistory history(4);
        QString error;
        // Timestamp 0 must still populate firstTimestampMs() rather than looking empty.
        QVERIFY2(history.append(10.0, 0, &error), qPrintable(error));
        QVERIFY2(history.append(20.0, 150, &error), qPrintable(error));
        QVERIFY2(history.append(30.0, 400, &error), qPrintable(error));

        QCOMPARE(history.count(), qint64(3));
        QVERIFY(history.firstTimestampMs().has_value());
        QCOMPARE(*history.firstTimestampMs(), qint64(0));
        QVERIFY(history.last().has_value());
        QCOMPARE(*history.last(), 30.0);

        QVERIFY(history.timedTail(0).isEmpty());
        QVERIFY(history.timedTail(-1).isEmpty());

        const auto one = history.timedTail(1);
        QCOMPARE(one.size(), qsizetype(1));
        QCOMPARE(one.at(0).timestampMs, qint64(400));
        QCOMPARE(one.at(0).value, 30.0);

        const auto two = history.timedTail(2);
        QCOMPARE(two.size(), qsizetype(2));
        QCOMPARE(two.at(0).timestampMs, qint64(150));
        QCOMPARE(two.at(0).value, 20.0);
        QCOMPARE(two.at(1).timestampMs, qint64(400));
        QCOMPARE(two.at(1).value, 30.0);

        const auto largerThanCount = history.timedTail(10);
        QCOMPARE(largerThanCount.size(), qsizetype(3));
        QCOMPARE(largerThanCount.at(0).timestampMs, qint64(0));
        QCOMPARE(largerThanCount.at(0).value, 10.0);
        QCOMPARE(largerThanCount.at(1).timestampMs, qint64(150));
        QCOMPARE(largerThanCount.at(1).value, 20.0);
        QCOMPARE(largerThanCount.at(2).timestampMs, qint64(400));
        QCOMPARE(largerThanCount.at(2).value, 30.0);
        QCOMPARE(history.tail(10), QList<double>({10.0, 20.0, 30.0}));

        // Exceed capacity: in-memory tail evicts oldest entries, while firstTimestampMs stays pinned to sample 0.
        QVERIFY2(history.append(40.0, 750, &error), qPrintable(error));
        QVERIFY2(history.append(50.0, 1200, &error), qPrintable(error));
        QVERIFY2(history.append(60.0, 1600, &error), qPrintable(error));

        QCOMPARE(history.count(), qint64(6));
        QVERIFY(history.firstTimestampMs().has_value());
        QCOMPARE(*history.firstTimestampMs(), qint64(0));
        QCOMPARE(*history.last(), 60.0);

        const auto capped = history.timedTail(10);
        QCOMPARE(capped.size(), qsizetype(4));
        const QList<qint64> expectedTs{400, 750, 1200, 1600};
        const QList<double> expectedVals{30.0, 40.0, 50.0, 60.0};
        for (qsizetype i = 0; i < capped.size(); ++i) {
            QCOMPARE(capped.at(i).timestampMs, expectedTs.at(i));
            QCOMPARE(capped.at(i).value, expectedVals.at(i));
        }
        QCOMPARE(history.tail(10), expectedVals);
    }

    void chartHistoryRejectsNonFiniteSamples()
    {
        ChartHistory history(4);
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double posInf = std::numeric_limits<double>::infinity();
        const double negInf = -std::numeric_limits<double>::infinity();
        QString error;

        for (double bad : {nan, posInf, negInf}) {
            QVERIFY(!history.append(bad, &error));
            QVERIFY(!history.append(bad, 1234, &error));
        }
        QCOMPARE(history.count(), qint64(0));
        QVERIFY(!history.firstTimestampMs().has_value());
        QVERIFY(!history.last().has_value());
        QVERIFY(history.timedTail(4).isEmpty());

        // First finite sample (including -0.0) establishes count and firstTimestampMs; later bad samples are ignored.
        QVERIFY2(history.append(-0.0, 5000, &error), qPrintable(error));
        QVERIFY(!history.append(nan, 6000, &error));
        QVERIFY(!history.append(posInf, 7000, &error));
        QVERIFY(!history.append(negInf, &error));

        QCOMPARE(history.count(), qint64(1));
        QVERIFY(history.firstTimestampMs().has_value());
        QCOMPARE(*history.firstTimestampMs(), qint64(5000));
        const auto timed = history.timedTail(4);
        QCOMPARE(timed.size(), qsizetype(1));
        QCOMPARE(timed.at(0).timestampMs, qint64(5000));
        QCOMPARE(timed.at(0).value, 0.0);
        QVERIFY(std::signbit(timed.at(0).value));
    }

    void chartHistoryLegacyAndTimedMixedAppend()
    {
        ChartHistory history(8);
        QString error;

        const qint64 beforeFirst = QDateTime::currentMSecsSinceEpoch();
        QVERIFY2(history.append(10.5, &error), qPrintable(error));
        const qint64 afterFirst = QDateTime::currentMSecsSinceEpoch();

        QVERIFY(history.firstTimestampMs().has_value());
        QVERIFY(*history.firstTimestampMs() >= beforeFirst);
        QVERIFY(*history.firstTimestampMs() <= afterFirst);

        const qint64 explicitTs1 = 1700000001000LL;
        QVERIFY2(history.append(20.5, explicitTs1, &error), qPrintable(error));

        const qint64 beforeSecondLegacy = QDateTime::currentMSecsSinceEpoch();
        QVERIFY2(history.append(30.5, &error), qPrintable(error));
        const qint64 afterSecondLegacy = QDateTime::currentMSecsSinceEpoch();

        const qint64 explicitTs2 = 1700000002500LL;
        QVERIFY2(history.append(40.5, explicitTs2, &error), qPrintable(error));

        QCOMPARE(history.count(), qint64(4));
        const auto timed = history.timedTail(10);
        QCOMPARE(timed.size(), qsizetype(4));
        QCOMPARE(timed.at(0).timestampMs, *history.firstTimestampMs());
        QCOMPARE(timed.at(0).value, 10.5);
        QCOMPARE(timed.at(1).timestampMs, explicitTs1);
        QCOMPARE(timed.at(1).value, 20.5);
        QVERIFY(timed.at(2).timestampMs >= beforeSecondLegacy);
        QVERIFY(timed.at(2).timestampMs <= afterSecondLegacy);
        QCOMPARE(timed.at(2).value, 30.5);
        QCOMPARE(timed.at(3).timestampMs, explicitTs2);
        QCOMPARE(timed.at(3).value, 40.5);
        QCOMPARE(history.tail(10), QList<double>({10.5, 20.5, 30.5, 40.5}));

        // Negative timestamps are accepted and preserved as firstTimestampMs().
        ChartHistory preEpoch(2);
        QVERIFY2(preEpoch.append(1.0, -500, &error), qPrintable(error));
        QVERIFY(preEpoch.firstTimestampMs().has_value());
        QCOMPARE(*preEpoch.firstTimestampMs(), qint64(-500));
    }

    void chartHistoryFileBackedSamplesAndWriteAfterRead()
    {
        ChartHistory history(3);
        QString error;
        const QList<double> firstBatch{-0.0, 1.5, -2.25, 3.75, 4.125, 5.5, 6.0};
        for (qsizetype i = 0; i < firstBatch.size(); ++i) {
            QVERIFY2(history.append(firstBatch.at(i), 1000 + i * 100, &error), qPrintable(error));
        }

        const auto readAll = [&history](bool *failedOut) {
            *failedOut = false;
            QList<double> out;
            double v = 0.0;
            auto reader = history.samples(failedOut);
            while (reader(&v)) {
                out.append(v);
            }
            return out;
        };

        bool failed = false;
        const QList<double> initialRead = readAll(&failed);
        QVERIFY(!failed);
        QCOMPARE(initialRead, firstBatch);
        QVERIFY(std::signbit(initialRead.at(0)));

        // Appending after samples() must seek back to EOF and preserve all earlier and newer samples.
        QVERIFY2(history.append(7.25, 2000, &error), qPrintable(error));
        QVERIFY2(history.append(8.5, 2250, &error), qPrintable(error));
        QCOMPARE(history.count(), qint64(9));

        const auto recent = history.timedTail(3);
        QCOMPARE(recent.size(), qsizetype(3));
        QCOMPARE(recent.at(0).timestampMs, qint64(1600));
        QCOMPARE(recent.at(0).value, 6.0);
        QCOMPARE(recent.at(1).timestampMs, qint64(2000));
        QCOMPARE(recent.at(1).value, 7.25);
        QCOMPARE(recent.at(2).timestampMs, qint64(2250));
        QCOMPARE(recent.at(2).value, 8.5);

        QList<double> expectedAll = firstBatch;
        expectedAll.append(7.25);
        expectedAll.append(8.5);
        const QList<double> secondRead = readAll(&failed);
        QVERIFY(!failed);
        QCOMPARE(secondRead, expectedAll);

        // Exporting the file-backed history via writeChartFile / readChartFile recovers all samples.
        QBuffer csv;
        QVERIFY(csv.open(QIODevice::WriteOnly));
        failed = false;
        QVERIFY2(writeChartFile(&csv, ChartFileFormat::Csv, {QStringLiteral("ch1")}, {history.samples(&failed)},
                                &error),
                 qPrintable(error));
        QVERIFY(!failed);

        QStringList loadedNames;
        QList<QList<double>> loadedValues;
        QVERIFY2(readChartFile(csv.data(), ChartFileFormat::Csv, &loadedNames, &loadedValues, &error),
                 qPrintable(error));
        QCOMPARE(loadedNames, QStringList({QStringLiteral("ch1")}));
        QCOMPARE(loadedValues.size(), qsizetype(1));
        QCOMPARE(loadedValues.at(0), expectedAll);
    }

    void chartHistoryClearResetsAndAllowsReuse()
    {
        ChartHistory history(3);
        QString error;
        for (int i = 0; i < 5; ++i) {
            QVERIFY2(history.append(double(i + 1), 1000 + i * 200, &error), qPrintable(error));
        }

        // Trigger m_readSinceWrite = true before clearing.
        bool failed = false;
        double v = 0.0;
        auto preClear = history.samples(&failed);
        QVERIFY(preClear(&v));
        QVERIFY(!failed);

        history.clear();
        QCOMPARE(history.count(), qint64(0));
        QVERIFY(!history.firstTimestampMs().has_value());
        QVERIFY(!history.last().has_value());
        QVERIFY(history.tail(5).isEmpty());
        QVERIFY(history.timedTail(5).isEmpty());

        auto emptyReader = history.samples(&failed);
        QVERIFY(!emptyReader(&v));
        QVERIFY(!failed);

        // Reusing after clear() starts a fresh backing file and firstTimestampMs().
        QVERIFY2(history.append(99.5, 8000, &error), qPrintable(error));
        QVERIFY2(history.append(100.5, 8250, &error), qPrintable(error));
        QCOMPARE(history.count(), qint64(2));
        QVERIFY(history.firstTimestampMs().has_value());
        QCOMPARE(*history.firstTimestampMs(), qint64(8000));
        QVERIFY(history.last().has_value());
        QCOMPARE(*history.last(), 100.5);

        const auto afterClear = history.timedTail(5);
        QCOMPARE(afterClear.size(), qsizetype(2));
        QCOMPARE(afterClear.at(0).timestampMs, qint64(8000));
        QCOMPARE(afterClear.at(0).value, 99.5);
        QCOMPARE(afterClear.at(1).timestampMs, qint64(8250));
        QCOMPARE(afterClear.at(1).value, 100.5);

        QList<double> postClearSamples;
        auto postReader = history.samples(&failed);
        while (postReader(&v)) {
            postClearSamples.append(v);
        }
        QVERIFY(!failed);
        QCOMPARE(postClearSamples, QList<double>({99.5, 100.5}));
    }
};

QTEST_APPLESS_MAIN(TestChartFile)
#include "tst_chart_file.moc"
