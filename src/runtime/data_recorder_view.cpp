#include "runtime/data_recorder_view.h"

#include "core/project_logic.h"
#include "runtime/audit_store.h"
#include "runtime/data_recorder.h"
#include "runtime/history_store.h"
#include "runtime/project_data.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/chart_viewport.h"
#include "runtime/widgets/display_widgets.h"

#include <FluentQtWidgets/Color.h>
#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Navigation/SegmentedWidget.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/CardWidget.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/InfoBadge.h>
#include <FluentQtWidgets/Widgets/InfoBar.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <FluentQtWidgets/Window/FluentTitleBar.h>
#include <FluentQtWidgets/Window/FluentWindow.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QCloseEvent>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QHideEvent>
#include <QtGui/QIcon>
#include <QtGui/QKeySequence>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QScreen>
#include <QtGui/QShortcut>
#include <QtGui/QShowEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <type_traits>

namespace fhmi {
namespace {

constexpr int kStatusRefreshIntervalMs = 500;
constexpr qint64 kTwelveHoursMs = 12LL * 3600 * 1000;
constexpr int kDefaultHistoryCheckedPoints = 4;
constexpr int kQueryMaxBuckets = 1000;
constexpr int kQueryMaxRows = 2000;

using HistorySessionList = std::decay_t<decltype(HistoryStore::listSessions(QString{}))>;
using HistorySessionItem = HistorySessionList::value_type;
using HistorySeriesList =
    std::decay_t<decltype(HistoryStore::querySeries(QString{}, qint64{}, QStringList{}, qint64{}, qint64{}))>;
using HistoryTableRowList =
    std::decay_t<decltype(HistoryStore::queryTableRows(QString{}, qint64{}, QStringList{}, qint64{}, qint64{}))>;

QHash<DataRecorder *, QPointer<QWidget>> &openDialogs()
{
    static QHash<DataRecorder *, QPointer<QWidget>> dialogs;
    return dialogs;
}

QList<QPointer<QThread>> &activeExportThreads()
{
    static QList<QPointer<QThread>> threads;
    return threads;
}

void trackExportThread(QThread *thread)
{
    if (!thread)
        return;
    static bool hookInstalled = false;
    if (!hookInstalled && QCoreApplication::instance()) {
        hookInstalled = true;
        QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, []() {
            auto threads = activeExportThreads();
            activeExportThreads().clear();
            for (const QPointer<QThread> &t : std::as_const(threads)) {
                if (t && t->isRunning())
                    t->wait();
            }
        });
    }
    activeExportThreads().append(thread);
    QObject::connect(thread, &QObject::destroyed, [thread]() {
        activeExportThreads().removeAll(thread);
    });
}

class HostCloseWatcher : public QObject
{
  public:
    HostCloseWatcher(QWidget *host, QWidget *target) : QObject(target), m_host(host), m_target(target)
    {
        if (m_host) {
            m_host->installEventFilter(this);
            connect(m_host, &QObject::destroyed, target, &QWidget::close);
        }
    }

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_host && event->type() == QEvent::Close && m_target) {
            m_target->close();
        }
        return false;
    }

  private:
    QPointer<QWidget> m_host;
    QPointer<QWidget> m_target;
};

QString formatDateTimeSec(qint64 epochMs)
{
    if (epochMs <= 0)
        return QStringLiteral("—");
    return QDateTime::fromMSecsSinceEpoch(epochMs).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QString formatDateTimeMs(qint64 epochMs)
{
    if (epochMs <= 0)
        return QStringLiteral("—");
    return QDateTime::fromMSecsSinceEpoch(epochMs).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

QString formatNumericValue(double value)
{
    if (!std::isfinite(value))
        return QStringLiteral("—");
    return QString::number(value, 'g', 6);
}

QString formatQualityCell(int quality)
{
    if (quality >= int(DataQuality::Waiting) && quality <= int(DataQuality::ConfigurationError))
        return dataQualityText(static_cast<DataQuality>(quality));
    return QString::number(quality);
}

QString sanitizeTsvCell(QString text)
{
    text.replace(QLatin1Char('\t'), QLatin1Char(' '));
    text.replace(QLatin1Char('\r'), QLatin1Char(' '));
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return text;
}

void copyTableSelectionToClipboard(const QTableWidget *table)
{
    if (!table || !table->selectionModel())
        return;

    QList<int> rows;
    const auto selectedRows = table->selectionModel()->selectedRows();
    if (!selectedRows.isEmpty()) {
        rows.reserve(selectedRows.size());
        for (const QModelIndex &idx : selectedRows)
            rows.append(idx.row());
    } else {
        const auto selectedIndexes = table->selectionModel()->selectedIndexes();
        QSet<int> uniqueRows;
        for (const QModelIndex &idx : selectedIndexes)
            uniqueRows.insert(idx.row());
        rows = QList<int>(uniqueRows.cbegin(), uniqueRows.cend());
    }
    if (rows.isEmpty() && table->currentRow() >= 0)
        rows.append(table->currentRow());
    if (rows.isEmpty())
        return;

    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());

    QStringList lines;
    lines.reserve(rows.size());
    const int cols = table->columnCount();
    for (int row : rows) {
        if (table->isRowHidden(row))
            continue;
        QStringList cells;
        cells.reserve(cols);
        for (int col = 0; col < cols; ++col) {
            const auto *item = table->item(row, col);
            cells.append(sanitizeTsvCell(item ? item->text() : QString()));
        }
        lines.append(cells.join(QLatin1Char('\t')));
    }
    if (lines.isEmpty())
        return;
    if (QClipboard *clipboard = QApplication::clipboard())
        clipboard->setText(lines.join(QLatin1Char('\n')));
}

QColor stackedWithAlpha(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}

QColor stackedPanelColor()
{
    return isDarkTheme() ? QColor(32, 32, 32) : QColor(255, 255, 255);
}

QColor stackedPlotColor()
{
    return isDarkTheme() ? QColor(18, 18, 18) : QColor(248, 250, 252);
}

QColor stackedTextColor()
{
    return isDarkTheme() ? QColor(243, 243, 243, 190) : QColor(31, 31, 31, 170);
}

QColor stackedGridColor()
{
    return isDarkTheme() ? QColor(255, 255, 255, 24) : QColor(0, 0, 0, 20);
}

QColor stackedTickTextColor()
{
    return isDarkTheme() ? QColor(0xE6, 0xE6, 0xE6) : QColor(0x2B, 0x2B, 0x2B);
}

qreal stackedNiceTickStep(qreal span, int count)
{
    const qreal raw = span / std::max(1, count);
    if (!std::isfinite(raw) || raw <= 1.0e-12)
        return 0.0;
    const qreal magnitude = std::pow(10.0, std::floor(std::log10(raw)));
    if (!std::isfinite(magnitude) || magnitude <= 0.0)
        return 0.0;
    const qreal fraction = raw / magnitude;
    const qreal nice = fraction < 1.4142 ? 1.0 : fraction < 3.1623 ? 2.0 : fraction < 7.0711 ? 5.0 : 10.0;
    const qreal step = nice * magnitude;
    return std::isfinite(step) && step > 0.0 ? step : 0.0;
}

QVector<qreal> stackedTickValues(qreal minimum, qreal maximum, qreal step)
{
    QVector<qreal> values;
    if (!std::isfinite(minimum) || !std::isfinite(maximum) || maximum < minimum)
        return values;
    const double span = double(maximum) - double(minimum);
    if (!std::isfinite(span))
        return {minimum, maximum};
    if (!std::isfinite(step) || step <= 0.0)
        return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
    if (double(minimum) + double(step) == double(minimum) || double(maximum) - double(step) == double(maximum))
        return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
    constexpr int kMaxTicks = 12;
    constexpr double kSlack = 1.0e-9;
    double effectiveStep = double(step);
    if (span / effectiveStep > double(kMaxTicks)) {
        const double recomputed = stackedNiceTickStep(span, kMaxTicks - 2);
        if (!std::isfinite(recomputed) || recomputed <= 0.0 ||
            double(minimum) + recomputed == double(minimum))
            return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
        effectiveStep = recomputed;
    }
    const double firstIdx = std::ceil(double(minimum) / effectiveStep - kSlack);
    if (!std::isfinite(firstIdx))
        return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
    const double startVal = firstIdx * effectiveStep;
    if (!std::isfinite(startVal))
        return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
    for (int i = 0; i <= kMaxTicks; ++i) {
        const double raw = startVal + double(i) * effectiveStep;
        if (!std::isfinite(raw) || raw > double(maximum) + effectiveStep * kSlack)
            break;
        if (raw < double(minimum) - effectiveStep * kSlack)
            continue;
        const qreal value = std::abs(raw) < effectiveStep * kSlack ? 0.0 : qreal(raw);
        if (!values.isEmpty() && !(value > values.last()))
            break;
        values.append(value);
    }
    if (values.isEmpty())
        return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
    return values;
}

QString stackedTickText(qreal value, qreal step)
{
    if (!std::isfinite(value))
        return QStringLiteral("--");
    const qreal absVal = std::abs(value);
    if (absVal > 0.0 && (absVal >= 1.0e6 || absVal < 1.0e-4))
        return QString::number(value, 'g', 4);
    const qreal absStep = std::abs(step);
    int precision = 2;
    if (!std::isfinite(absStep) || absStep <= 1.0e-12)
        precision = 4;
    else if (absStep >= 2.0)
        precision = 0;
    else if (absStep >= 1.0)
        precision = 1;
    else
        precision = std::clamp(int(std::ceil(-std::log10(absStep))) + 1, 0, 6);
    QString text = QString::number(value, 'f', precision);
    while (text.contains(QLatin1Char('.')) && text.endsWith(QLatin1Char('0')))
        text.chop(1);
    if (text.endsWith(QLatin1Char('.')))
        text.chop(1);
    return text == QLatin1String("-0") ? QStringLiteral("0") : text;
}

void computeStackedLaneYRange(double low, double high, qreal *outMin, qreal *outMax)
{
    if (!std::isfinite(low) || !std::isfinite(high) || !(low <= high)) {
        *outMin = -1.0;
        *outMax = 1.0;
        return;
    }
    const double span = high - low;
    if (span < 1.0e-9) {
        const double pad = std::abs(low) > 1.0e-9 ? std::abs(low) * 0.12 : 0.5;
        *outMin = low - pad;
        *outMax = high + pad;
        return;
    }
    const double pad = span * 0.12;
    double yLow = low - pad;
    double yHigh = high + pad;
    if (low >= 0.0)
        yLow = std::max(0.0, yLow);
    else if (high <= 0.0)
        yHigh = std::min(0.0, yHigh);
    if (yHigh - yLow < 1.0e-9) {
        yLow -= 0.5;
        yHigh += 0.5;
    }
    *outMin = yLow;
    *outMax = yHigh;
}

struct PointRowInfo
{
    QString name;
    QString group;
    QString unit;
};

} // namespace

// Interactive historical trend viewport backed by ChartViewport (FluentQt::RealtimePlotWidget).
class HistoryTrendPlot final : public ChartViewport
{
    Q_OBJECT
    Q_PROPERTY(bool stackedAxisMode READ isStackedAxisMode WRITE setStackedAxisMode)

  public:
    explicit HistoryTrendPlot(QWidget *parent = nullptr) : ChartViewport(parent)
    {
        setObjectName(QStringLiteral("historyTrendPlot"));
        setAutoScroll(false);
        setAutoYRange(false);
        setGridVisible(true);
        setFillVisible(false);
        setPointsVisible(false);
        setCrosshairVisible(true);
        setLegendVisible(true);
        setValueTagsVisible(false);
        setMinimumHeight(220);

        setXAxisValueFormatter([this](qreal x) { return formatXAxisLabel(x); });
        setCrosshairXValueFormatter([this](qreal x) {
            if (!m_hasBaseEpoch)
                return QString::number(x, 'f', 2);
            const qint64 tsMs = m_baseEpochMs + qRound64(x * 1000.0);
            return formatDateTimeMs(tsMs);
        });

        connect(this, &RealtimePlotWidget::rangeChanged, this, [this]() {
            if (m_fitting)
                return;
            if (autoScroll() || autoYRange())
                fitToData();
        });
        connect(this, &RealtimePlotWidget::seriesChanged, this, [this]() {
            if (const auto pos = cursorPosition(); pos && cursorMoved)
                cursorMoved(*pos);
        });
        connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
                [this](FluentQt::Theme) { updateSeriesColors(); });

        clearSeries();
        setXRange(0.0, 1.0);
        setYRange(-1.0, 1.0);
    }

    Q_INVOKABLE void setStackedAxisMode(bool stacked)
    {
        if (m_stackedAxisMode == stacked)
            return;
        m_stackedAxisMode = stacked;
        setLegendVisible(!stacked);
        m_stackedLeftDown = false;
        m_stackedDraggingPan = false;
        m_stackedDraggingCursor = false;
        if (stacked) {
            m_stackedCursor = cursorPosition();
        } else {
            m_stackedCursor.reset();
        }
        update();
    }

    Q_INVOKABLE bool isStackedAxisMode() const { return m_stackedAxisMode; }

    void setSeriesData(const HistorySeriesList &seriesList)
    {
        hideCursor();
        m_stackedCursor.reset();
        clearSeries();
        m_seriesData.clear();
        m_hasBaseEpoch = false;
        m_baseEpochMs = 0;
        m_spanMs = 0;

        qint64 minTs = std::numeric_limits<qint64>::max();
        qint64 maxTs = std::numeric_limits<qint64>::lowest();
        int maxCount = 0;

        for (const auto &series : seriesList) {
            if (!series.hasNumeric || series.points.isEmpty())
                continue;
            m_seriesData.append(series);
            maxCount = std::max(maxCount, int(series.points.size()));
            for (const auto &pt : series.points) {
                if (!std::isfinite(pt.second))
                    continue;
                minTs = std::min(minTs, pt.first);
                maxTs = std::max(maxTs, pt.first);
            }
        }

        if (m_seriesData.isEmpty() || minTs > maxTs) {
            m_seriesData.clear();
            setPointsVisible(false);
            m_fitting = true;
            setXRange(0.0, 1.0);
            setYRange(-1.0, 1.0);
            m_fitting = false;
            update();
            return;
        }

        // Capacity must be >= largest series point count BEFORE appending points.
        setCapacity(std::max(2, maxCount + 16));
        m_hasBaseEpoch = true;
        m_baseEpochMs = minTs;
        m_spanMs = std::max<qint64>(0, maxTs - minTs);
        setPointsVisible(maxCount <= 1 || m_spanMs == 0);

        {
            const QSignalBlocker blocker(this);
            for (int i = 0; i < m_seriesData.size(); ++i) {
                const auto &series = m_seriesData.at(i);
                const int idx = addSeries(series.pointName, chartSeriesColor(i));
                for (const auto &pt : series.points) {
                    if (!std::isfinite(pt.second))
                        continue;
                    const qreal x = qreal(pt.first - m_baseEpochMs) / 1000.0;
                    appendPoint(idx, x, qreal(pt.second));
                }
            }
        }

        fitToData();
    }

    void fitToData()
    {
        if (m_seriesData.isEmpty() || !m_hasBaseEpoch) {
            m_fitting = true;
            setXRange(0.0, 1.0);
            setYRange(-1.0, 1.0);
            m_fitting = false;
            update();
            return;
        }

        qreal xMin = std::numeric_limits<qreal>::max();
        qreal xMax = std::numeric_limits<qreal>::lowest();
        qreal yMin = std::numeric_limits<qreal>::max();
        qreal yMax = std::numeric_limits<qreal>::lowest();
        bool hasAny = false;

        for (int i = 0; i < m_seriesData.size(); ++i) {
            if (!isSeriesVisible(i))
                continue;
            for (const auto &pt : m_seriesData.at(i).points) {
                if (!std::isfinite(pt.second))
                    continue;
                const qreal x = qreal(pt.first - m_baseEpochMs) / 1000.0;
                xMin = std::min(xMin, x);
                xMax = std::max(xMax, x);
                yMin = std::min(yMin, qreal(pt.second));
                yMax = std::max(yMax, qreal(pt.second));
                hasAny = true;
            }
        }

        if (!hasAny) {
            xMin = 0.0;
            xMax = std::max<qreal>(1.0, qreal(m_spanMs) / 1000.0);
            yMin = -1.0;
            yMax = 1.0;
        } else {
            if (xMax - xMin < 1e-3) {
                xMin -= 0.5;
                xMax += 0.5;
            }
            const qreal ySpan = yMax - yMin;
            const qreal yPad = ySpan < 1e-6 ? std::max<qreal>(0.5, std::abs(yMin) * 0.1)
                                            : std::max<qreal>(0.1, ySpan * 0.12);
            const qreal rawLow = yMin - yPad;
            const qreal rawHigh = yMax + yPad;
            yMin = (yMin >= 0.0) ? std::max<qreal>(0.0, rawLow) : rawLow;
            yMax = (yMax <= 0.0) ? std::min<qreal>(0.0, rawHigh) : rawHigh;
            if (yMax - yMin < 1e-3) {
                yMin -= 0.5;
                yMax += 0.5;
            }
        }

        m_fitting = true;
        setXRange(xMin, xMax);
        setYRange(yMin, yMax);
        m_fitting = false;
        update();
    }

    QString formatCursorReadout(qreal cursorX) const
    {
        if (m_seriesData.isEmpty() || !m_hasBaseEpoch)
            return tr("点击或拖动曲线查看任意时刻数值");

        const qint64 targetMs = m_baseEpochMs + qRound64(cursorX * 1000.0);
        QStringList parts;
        parts.append(formatDateTimeMs(targetMs));

        for (int i = 0; i < m_seriesData.size(); ++i) {
            if (!isSeriesVisible(i))
                continue;
            const auto &series = m_seriesData.at(i);
            if (series.points.isEmpty())
                continue;
            const auto it = std::lower_bound(
                series.points.cbegin(), series.points.cend(), targetMs,
                [](const QPair<qint64, double> &sample, qint64 ts) { return sample.first < ts; });
            QPair<qint64, double> nearest;
            if (it == series.points.cbegin()) {
                nearest = *it;
            } else if (it == series.points.cend()) {
                nearest = *(it - 1);
            } else {
                const auto prev = it - 1;
                nearest = (targetMs - prev->first <= it->first - targetMs) ? *prev : *it;
            }
            parts.append(QStringLiteral("%1: %2").arg(series.pointName, formatNumericValue(nearest.second)));
        }
        return parts.join(QStringLiteral(" · "));
    }

  protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        if (!m_stackedAxisMode) {
            ChartViewport::mousePressEvent(event);
            return;
        }
        if (event->button() == Qt::LeftButton) {
            const QPointF pos = event->position();
            if (onStackedCursor(pos)) {
                m_stackedDraggingCursor = true;
                m_stackedLeftDown = false;
                m_stackedDraggingPan = false;
                event->accept();
                return;
            }
            if (plotArea().contains(pos)) {
                m_stackedLeftDown = true;
                m_stackedDraggingPan = false;
                m_stackedDraggingCursor = false;
                m_stackedPressPos = pos;
                m_stackedDragXMin = xMinimum();
                m_stackedDragXMax = xMaximum();
                event->accept();
                return;
            }
            event->accept();
            return;
        }
        ChartViewport::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!m_stackedAxisMode) {
            ChartViewport::mouseMoveEvent(event);
            return;
        }
        const QPointF pos = event->position();
        if (!event->buttons().testFlag(Qt::LeftButton)) {
            m_stackedDraggingCursor = false;
            m_stackedLeftDown = false;
            m_stackedDraggingPan = false;
        }
        if (m_stackedDraggingCursor) {
            placeStackedCursor(pos.x());
            event->accept();
            return;
        }
        if (m_stackedLeftDown) {
            if (!m_stackedDraggingPan &&
                (pos - m_stackedPressPos).manhattanLength() >= QApplication::startDragDistance()) {
                m_stackedDraggingPan = true;
            }
            if (m_stackedDraggingPan) {
                const QRectF plot = plotArea();
                const qreal span = m_stackedDragXMax - m_stackedDragXMin;
                if (plot.width() > 1.0 && span > 0.0) {
                    const qreal dx = (pos.x() - m_stackedPressPos.x()) / plot.width() * span;
                    m_fitting = true;
                    setXRange(m_stackedDragXMin - dx, m_stackedDragXMax - dx);
                    m_fitting = false;
                    update();
                }
            }
            event->accept();
            return;
        }
        if (event->buttons() == Qt::NoButton) {
            if (onStackedCursor(pos))
                setCursor(Qt::SizeHorCursor);
            else
                unsetCursor();
        }
        ChartViewport::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (!m_stackedAxisMode) {
            ChartViewport::mouseReleaseEvent(event);
            return;
        }
        if (event->button() == Qt::LeftButton && (m_stackedDraggingCursor || m_stackedLeftDown)) {
            const bool click = m_stackedLeftDown && !m_stackedDraggingPan && !m_stackedDraggingCursor &&
                               plotArea().contains(event->position());
            m_stackedDraggingCursor = false;
            m_stackedLeftDown = false;
            m_stackedDraggingPan = false;
            if (click)
                placeStackedCursor(event->position().x());
            event->accept();
            return;
        }
        ChartViewport::mouseReleaseEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (!m_stackedAxisMode) {
            ChartViewport::mouseDoubleClickEvent(event);
            return;
        }
        if (event->button() == Qt::LeftButton && plotArea().contains(event->position())) {
            m_stackedLeftDown = false;
            m_stackedDraggingPan = false;
            m_stackedDraggingCursor = false;
            m_stackedCursor.reset();
            hideCursor();
            if (cursorCleared)
                cursorCleared();
            fitToData();
            event->accept();
            return;
        }
        ChartViewport::mouseDoubleClickEvent(event);
    }

    void paintEvent(QPaintEvent *event) override
    {
        if (!m_stackedAxisMode) {
            paintBasePlotSafe(event);
            const QRectF plot = plotArea();
            if (plot.width() <= 2.0 || plot.height() <= 2.0)
                return;
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setClipRect(plot.adjusted(1.0, 1.0, -1.0, -1.0));
            drawCursor(painter, plot, accentColor());
            return;
        }

        paintStacked();
    }

  private:
    bool onStackedCursor(const QPointF &pos) const
    {
        const QRectF plot = plotArea();
        return m_stackedCursor.has_value() && plot.contains(pos) &&
               std::abs(pos.x() - toPixelX(*m_stackedCursor, plot)) <= 4.0;
    }

    void placeStackedCursor(qreal pixelX)
    {
        const QRectF plot = plotArea();
        const qreal clamped = std::clamp(pixelX, plot.left(), plot.right());
        m_stackedCursor =
            xMinimum() + (clamped - plot.left()) / std::max<qreal>(1.0, plot.width()) * (xMaximum() - xMinimum());
        update();
        if (cursorMoved)
            cursorMoved(*m_stackedCursor);
    }

    QString formatXAxisLabel(qreal x) const
    {
        if (!m_hasBaseEpoch)
            return QString::number(x, 'f', 1);
        const qint64 tsMs = m_baseEpochMs + qRound64(x * 1000.0);
        const QDateTime dt = QDateTime::fromMSecsSinceEpoch(tsMs);
        const qint64 visibleSpanMs = std::max<qint64>(0, qRound64((xMaximum() - xMinimum()) * 1000.0));
        const qint64 effectiveSpanMs = visibleSpanMs > 0 ? visibleSpanMs : m_spanMs;
        if (effectiveSpanMs < 10000)
            return dt.toString(QStringLiteral("HH:mm:ss.zzz"));
        return effectiveSpanMs > kTwelveHoursMs ? dt.toString(QStringLiteral("MM-dd HH:mm"))
                                                : dt.toString(QStringLiteral("HH:mm:ss"));
    }

    void paintStacked()
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        const QRectF outer = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(stackedPanelColor());
        painter.drawRoundedRect(outer, 8, 8);

        const QRectF plot = plotArea();
        if (plot.width() <= 2.0 || plot.height() <= 2.0)
            return;

        const qreal xMin = xMinimum();
        const qreal xMax = xMaximum();
        const qreal xStep = stackedNiceTickStep(xMax - xMin, 6);
        const QVector<qreal> xTicks = stackedTickValues(xMin, xMax, xStep);

        QList<int> visibleSeries;
        for (int i = 0; i < m_seriesData.size(); ++i) {
            if (isSeriesVisible(i))
                visibleSeries.append(i);
        }

        const QFontMetricsF metrics(font());
        painter.setFont(font());

        if (visibleSeries.isEmpty()) {
            painter.setBrush(stackedPlotColor());
            painter.setPen(QPen(stackedGridColor(), 1.0));
            painter.drawRect(plot);
            painter.setPen(QPen(stackedWithAlpha(stackedTextColor(), 55), 1.2, Qt::DashLine, Qt::RoundCap));
            painter.drawLine(QPointF(plot.left() + 8.0, plot.center().y()),
                             QPointF(plot.right() - 8.0, plot.center().y()));
        } else {
            const int laneCount = int(visibleSeries.size());
            qreal gap = laneCount > 1 ? 6.0 : 0.0;
            if (laneCount > 1 && plot.height() - gap * (laneCount - 1) < laneCount * 14.0)
                gap = std::max<qreal>(0.0, (plot.height() - laneCount * 10.0) / (laneCount - 1));
            const qreal laneH = std::max<qreal>(4.0, (plot.height() - gap * (laneCount - 1)) / laneCount);

            QFont laneFont = font();
            laneFont.setPointSizeF(std::max<qreal>(7.5, laneFont.pointSizeF() - 1.0));
            const QFontMetricsF laneFm(laneFont);

            const qreal xRange = std::max<qreal>(1.0e-9, xMax - xMin);
            const QColor tickTextColor = stackedTickTextColor();

            for (int lane = 0; lane < laneCount; ++lane) {
                const int sIdx = visibleSeries.at(lane);
                const auto &series = m_seriesData.at(sIdx);
                const QRectF laneRect(plot.left(), plot.top() + lane * (laneH + gap), plot.width(), laneH);
                const QColor color = chartSeriesColor(sIdx);
                const bool tightLane = laneH < 36.0;

                painter.setBrush(stackedPlotColor());
                painter.setPen(QPen(stackedGridColor(), 1.0));
                painter.drawRect(laneRect);

                // Compute independent Y range for this series (visible X window, fallback to full series).
                double low = std::numeric_limits<double>::max();
                double high = std::numeric_limits<double>::lowest();
                double allLow = std::numeric_limits<double>::max();
                double allHigh = std::numeric_limits<double>::lowest();
                std::optional<double> latestVal;
                for (const auto &pt : series.points) {
                    if (!std::isfinite(pt.second))
                        continue;
                    allLow = std::min(allLow, pt.second);
                    allHigh = std::max(allHigh, pt.second);
                    latestVal = pt.second;
                    const qreal x = m_hasBaseEpoch ? qreal(pt.first - m_baseEpochMs) / 1000.0 : 0.0;
                    if (x >= xMin && x <= xMax) {
                        low = std::min(low, pt.second);
                        high = std::max(high, pt.second);
                    }
                }
                qreal laneYMin = -1.0;
                qreal laneYMax = 1.0;
                const bool hasData = (low <= high) || (allLow <= allHigh);
                if (low <= high)
                    computeStackedLaneYRange(low, high, &laneYMin, &laneYMax);
                else if (allLow <= allHigh)
                    computeStackedLaneYRange(allLow, allHigh, &laneYMin, &laneYMax);

                const qreal yRange = std::max<qreal>(1.0e-9, laneYMax - laneYMin);
                const auto pxY = [&](qreal y) {
                    return laneRect.bottom() - (y - laneYMin) / yRange * laneRect.height();
                };

                qreal yStep = laneYMax - laneYMin;
                QVector<qreal> yTicks;
                if (tightLane) {
                    yTicks = {laneYMin, laneYMax};
                } else {
                    const int ySteps = laneH >= 96.0 ? 4 : (laneH >= 52.0 ? 3 : 2);
                    yStep = stackedNiceTickStep(laneYMax - laneYMin, ySteps);
                    yTicks = stackedTickValues(laneYMin, laneYMax, yStep);
                    if (yTicks.isEmpty())
                        yTicks = {laneYMin, laneYMax};
                }

                painter.save();
                painter.setClipRect(laneRect.adjusted(1.0, 1.0, -1.0, -1.0));
                painter.setPen(QPen(stackedGridColor(), 1.0));
                for (const qreal xv : xTicks) {
                    const qreal px = toPixelX(xv, laneRect);
                    painter.drawLine(QPointF(px, laneRect.top()), QPointF(px, laneRect.bottom()));
                }
                if (!tightLane) {
                    for (const qreal yv : yTicks) {
                        const qreal py = pxY(yv);
                        painter.drawLine(QPointF(laneRect.left(), py), QPointF(laneRect.right(), py));
                    }
                }

                // Build min/max pixel-column decimated polyline for this lane.
                QPolygonF poly;
                if (!series.points.isEmpty() && m_hasBaseEpoch) {
                    qsizetype first = -1;
                    qsizetype last = -1;
                    for (qsizetype i = 0; i < series.points.size(); ++i) {
                        const auto &pt = series.points.at(i);
                        if (!std::isfinite(pt.second))
                            continue;
                        const qreal x = qreal(pt.first - m_baseEpochMs) / 1000.0;
                        if (x >= xMin && x <= xMax) {
                            if (first < 0)
                                first = std::max<qsizetype>(0, i - 1);
                            last = std::min<qsizetype>(series.points.size() - 1, i + 1);
                        }
                    }
                    if (first < 0) {
                        first = 0;
                        last = series.points.size() - 1;
                    }
                    if (last - first + 1 <= qsizetype(2.0 * laneRect.width())) {
                        poly.reserve(int(last - first + 1));
                        for (qsizetype i = first; i <= last; ++i) {
                            const auto &pt = series.points.at(i);
                            if (!std::isfinite(pt.second))
                                continue;
                            const qreal x = qreal(pt.first - m_baseEpochMs) / 1000.0;
                            poly << QPointF(laneRect.left() + (x - xMin) / xRange * laneRect.width(), pxY(pt.second));
                        }
                    } else {
                        int col = -1;
                        double lo = 0.0, hi = 0.0;
                        bool hasCol = false;
                        const auto flush = [&]() {
                            if (hasCol) {
                                poly << QPointF(col, pxY(lo));
                                if (hi != lo)
                                    poly << QPointF(col, pxY(hi));
                            }
                        };
                        for (qsizetype i = first; i <= last; ++i) {
                            const auto &pt = series.points.at(i);
                            if (!std::isfinite(pt.second))
                                continue;
                            const qreal x = qreal(pt.first - m_baseEpochMs) / 1000.0;
                            const int at = int(std::floor(laneRect.left() + (x - xMin) / xRange * laneRect.width()));
                            if (!hasCol || at != col) {
                                flush();
                                col = at;
                                lo = hi = pt.second;
                                hasCol = true;
                            } else {
                                lo = std::min(lo, pt.second);
                                hi = std::max(hi, pt.second);
                            }
                        }
                        flush();
                    }
                }

                if (poly.size() >= 2) {
                    painter.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawPolyline(poly);
                } else if (poly.size() == 1) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(color);
                    painter.drawEllipse(poly.constFirst(), 2.6, 2.6);
                }

                if (!series.pointName.isEmpty() && laneH >= laneFm.height() + 2.0) {
                    painter.setFont(laneFont);
                    QString badgeText = series.pointName;
                    if (tightLane) {
                        if (latestVal.has_value())
                            badgeText = QStringLiteral("%1 · %2").arg(series.pointName, stackedTickText(*latestVal, yStep));
                        else if (hasData)
                            badgeText = QStringLiteral("%1 [%2, %3]")
                                            .arg(series.pointName, stackedTickText(laneYMin, yStep),
                                                 stackedTickText(laneYMax, yStep));
                    }
                    constexpr qreal kSwatchW = 4.0;
                    constexpr qreal kSwatchGap = 5.0;
                    const qreal badgeH = std::min(laneRect.height() - 2.0, laneFm.height() + 2.0);
                    const qreal badgeW = std::min(laneRect.width() - 12.0,
                                                  laneFm.horizontalAdvance(badgeText) + kSwatchW + kSwatchGap + 12.0);
                    const qreal badgeTop = tightLane ? (laneRect.center().y() - badgeH * 0.5) : (laneRect.top() + 3.0);
                    const QRectF badgeRect(laneRect.left() + 6.0, badgeTop, badgeW, badgeH);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(stackedWithAlpha(stackedPanelColor(), 220));
                    painter.drawRoundedRect(badgeRect, 3.0, 3.0);
                    const qreal swatchH = std::min<qreal>(10.0, std::max<qreal>(4.0, badgeH - 4.0));
                    const QRectF swatchRect(badgeRect.left() + 4.0, badgeRect.center().y() - swatchH * 0.5, kSwatchW,
                                            swatchH);
                    painter.setBrush(color);
                    painter.drawRoundedRect(swatchRect, 2.0, 2.0);
                    painter.setPen(tickTextColor);
                    const QRectF textRect = badgeRect.adjusted(4.0 + kSwatchW + kSwatchGap, 0.0, -5.0, 0.0);
                    if (textRect.width() > 4.0) {
                        painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                                         laneFm.elidedText(badgeText, Qt::ElideRight, int(textRect.width())));
                    }
                }
                painter.restore();

                // Left axis accent bar in curve color & high-contrast independent Y ticks.
                painter.setPen(QPen(stackedWithAlpha(color, 195), 1.6));
                painter.drawLine(QPointF(laneRect.left(), laneRect.top()), QPointF(laneRect.left(), laneRect.bottom()));
                painter.setFont(laneFont);
                painter.setPen(tickTextColor);
                if (laneH < laneFm.height() * 0.9)
                    continue;
                if (tightLane) {
                    if (laneH >= laneFm.height() * 1.9) {
                        painter.drawText(QRectF(4.0, laneRect.top(), plot.left() - 10.0, laneFm.height()),
                                         Qt::AlignRight | Qt::AlignVCenter, stackedTickText(laneYMax, yStep));
                        painter.drawText(
                            QRectF(4.0, laneRect.bottom() - laneFm.height(), plot.left() - 10.0, laneFm.height()),
                            Qt::AlignRight | Qt::AlignVCenter, stackedTickText(laneYMin, yStep));
                    } else {
                        const qreal displayVal = latestVal.has_value() ? *latestVal : laneYMax;
                        painter.drawText(QRectF(4.0, laneRect.center().y() - laneFm.height() * 0.5, plot.left() - 10.0,
                                                laneFm.height()),
                                         Qt::AlignRight | Qt::AlignVCenter, stackedTickText(displayVal, yStep));
                    }
                } else {
                    qreal lastLabelY = -1.0e9;
                    for (const qreal yv : yTicks) {
                        const qreal py = pxY(yv);
                        if (py < laneRect.top() - 1.0 || py > laneRect.bottom() + 1.0)
                            continue;
                        const qreal clampedY = std::clamp(py, laneRect.top() + laneFm.height() * 0.5,
                                                          std::max(laneRect.top() + laneFm.height() * 0.5,
                                                                   laneRect.bottom() - laneFm.height() * 0.5));
                        if (std::abs(clampedY - lastLabelY) < laneFm.height() * 0.95)
                            continue;
                        lastLabelY = clampedY;
                        painter.drawText(
                            QRectF(4.0, clampedY - laneFm.height() * 0.5, plot.left() - 10.0, laneFm.height()),
                            Qt::AlignRight | Qt::AlignVCenter, stackedTickText(yv, yStep));
                    }
                }
            }
        }

        // Shared bottom X-axis line & timestamp ticks.
        painter.setFont(font());
        painter.setPen(QPen(stackedWithAlpha(stackedTextColor(), 145), 1.2));
        painter.drawLine(QPointF(plot.left(), plot.bottom()), QPointF(plot.right(), plot.bottom()));
        painter.setPen(stackedTickTextColor());
        qreal lastXLabelRight = -1.0e9;
        for (const qreal xv : xTicks) {
            const qreal px = toPixelX(xv, plot);
            const QString label = formatXAxisLabel(xv);
            const qreal halfW = std::max<qreal>(36.0, metrics.horizontalAdvance(label) * 0.5 + 4.0);
            if (px - halfW < lastXLabelRight + 4.0)
                continue;
            lastXLabelRight = px + halfW;
            painter.drawText(QRectF(px - halfW, plot.bottom() + 7.0, halfW * 2.0, metrics.height()),
                             Qt::AlignHCenter | Qt::AlignVCenter, label);
        }

        // Shared vertical accent cursor across all lanes.
        painter.save();
        painter.setClipRect(plot.adjusted(1.0, 1.0, -1.0, -1.0));
        if (m_stackedCursor.has_value() && *m_stackedCursor >= xMin && *m_stackedCursor <= xMax) {
            const qreal cx = toPixelX(*m_stackedCursor, plot);
            painter.setPen(QPen(accentColor(), 1.0, Qt::DashLine));
            painter.drawLine(QPointF(cx, plot.top()), QPointF(cx, plot.bottom()));
        } else {
            drawCursor(painter, plot, accentColor());
        }
        painter.restore();
    }

    void updateSeriesColors()
    {
        for (int i = 0; i < m_seriesData.size() && i < seriesCount(); ++i)
            setSeriesColor(i, chartSeriesColor(i));
        update();
    }

    HistorySeriesList m_seriesData;
    bool m_hasBaseEpoch = false;
    qint64 m_baseEpochMs = 0;
    qint64 m_spanMs = 0;
    bool m_fitting = false;
    bool m_stackedAxisMode = false;
    std::optional<qreal> m_stackedCursor;
    bool m_stackedLeftDown = false;
    bool m_stackedDraggingPan = false;
    bool m_stackedDraggingCursor = false;
    QPointF m_stackedPressPos;
    qreal m_stackedDragXMin = 0.0;
    qreal m_stackedDragXMax = 1.0;
};

class DataRecorderWindow final : public FluentQt::FluentWidget
{
    Q_OBJECT
    Q_PROPERTY(bool stackedAxisMode READ isStackedAxisMode WRITE setStackedAxisMode)

  public:
    DataRecorderWindow(const QJsonObject &logic, DataRecorder *recorder, QWidget *host, int initialTab,
                       RuntimeContext *context)
        : FluentQt::FluentWidget(nullptr), m_recorder(recorder), m_context(context)
    {
        setObjectName(QStringLiteral("dataRecorderWindow"));
        setAttribute(Qt::WA_DeleteOnClose);
        setMicaEffectEnabled(FluentQt::FluentConfig::instance()->isMicaEnabled());
        setWindowTitle(tr("数据记录与历史回看"));
        setWindowIcon(host && !host->windowIcon().isNull() ? host->windowIcon()
                                                           : QIcon(QStringLiteral(":/fluenthmi/logo.png")));
        titleBar()->raise();

        collectPointCatalog(logic);
        buildUi();
        loadConfigToUi();
        updateRecordingUi();

        m_statusTimer = new QTimer(this);
        m_statusTimer->setInterval(kStatusRefreshIntervalMs);
        connect(m_statusTimer, &QTimer::timeout, this, &DataRecorderWindow::updateStatusBanner);

        if (m_recorder) {
            connect(m_recorder, &DataRecorder::stateChanged, this, [this]() {
                m_historyDirty = true;
                updateRecordingUi();
                syncTimerState();
            });
            connect(m_recorder, &DataRecorder::statsUpdated, this, &DataRecorderWindow::updateStatusBanner);
            connect(m_recorder, &DataRecorder::errorOccurred, this, [this](const QString &message) {
                updateStatusBanner();
                if (!message.isEmpty() && isVisible()) {
                    FluentQt::InfoBar::error(tr("数据记录错误"), message, Qt::Horizontal, true, 4000,
                                             FluentQt::InfoBarPosition::TopRight, this);
                }
            });
            connect(m_recorder, &DataRecorder::projectConfigured, this, &QWidget::close);
            DataRecorder *rawRecorder = m_recorder.data();
            connect(m_recorder, &QObject::destroyed, this, [this, rawRecorder]() {
                auto &dialogs = openDialogs();
                if (dialogs.value(rawRecorder) == this)
                    dialogs.remove(rawRecorder);
                m_recorder.clear();
                close();
            });
        }

        connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
                [this](FluentQt::Theme) { updateStatusBanner(); });

        if (host)
            new HostCloseWatcher(host, this);

        setCurrentTab(initialTab);

        QSize size(1180, 740);
        if (QScreen *screen = host && host->screen() ? host->screen() : QGuiApplication::primaryScreen()) {
            const QRect avail = screen->availableGeometry();
            size = size.boundedTo(avail.size() * 0.92);
            resize(size);
            const QPoint center = host ? host->frameGeometry().center() : avail.center();
            const QPoint topLeft(
                std::clamp(center.x() - size.width() / 2, avail.left(), avail.right() - size.width()),
                std::clamp(center.y() - size.height() / 2, avail.top(), avail.bottom() - size.height()));
            move(topLeft);
        } else {
            resize(size);
        }
    }

    ~DataRecorderWindow() override
    {
        stopTimer();
    }

    void setRuntimeContext(RuntimeContext *context)
    {
        if (context)
            m_context = context;
    }

    void setCurrentTab(int index)
    {
        const int clamped = (index == 1) ? 1 : 0;
        const QString key = clamped == 1 ? QStringLiteral("history") : QStringLiteral("record");
        if (m_tabNav) {
            const QSignalBlocker blocker(m_tabNav);
            m_tabNav->setCurrentItem(key);
        }
        if (m_tabStack)
            m_tabStack->setCurrentIndex(clamped);
        if (clamped == 1)
            onHistoryTabActivated();
    }

    Q_INVOKABLE void setStackedAxisMode(bool stacked)
    {
        if (m_historyYAxisCombo) {
            const QSignalBlocker blocker(m_historyYAxisCombo);
            const int idx = m_historyYAxisCombo->findData(stacked);
            if (idx >= 0 && m_historyYAxisCombo->currentIndex() != idx)
                m_historyYAxisCombo->setCurrentIndex(idx);
        }
        if (m_trendPlot)
            m_trendPlot->setStackedAxisMode(stacked);
    }

    Q_INVOKABLE bool isStackedAxisMode() const
    {
        return m_trendPlot && m_trendPlot->isStackedAxisMode();
    }

  protected:
    void showEvent(QShowEvent *event) override
    {
        FluentQt::FluentWidget::showEvent(event);
        updateRecordingUi();
        syncTimerState();
    }

    void hideEvent(QHideEvent *event) override
    {
        stopTimer();
        FluentQt::FluentWidget::hideEvent(event);
    }

    void closeEvent(QCloseEvent *event) override
    {
        stopTimer();
        if (m_recorder) {
            auto &dialogs = openDialogs();
            if (dialogs.value(m_recorder) == this)
                dialogs.remove(m_recorder);
        }
        FluentQt::FluentWidget::closeEvent(event);
    }

  private:
    void collectPointCatalog(const QJsonObject &logic)
    {
        m_pointRows.clear();
        QSet<QString> seen;

        const QJsonArray points = logic.value(QStringLiteral("points")).toArray();
        m_pointRows.reserve(points.size());
        for (const QJsonValue &entry : points) {
            const QJsonObject obj = entry.toObject();
            const QString name = obj.value(QStringLiteral("name")).toString();
            if (name.isEmpty() || seen.contains(name))
                continue;
            seen.insert(name);
            m_pointRows.append({name, dataPointGroup(obj), obj.value(QStringLiteral("unit")).toString()});
        }

        if (m_recorder) {
            const QStringList allNames = m_recorder->allPointNames();
            for (const QString &name : allNames) {
                if (name.isEmpty() || seen.contains(name))
                    continue;
                seen.insert(name);
                m_pointRows.append({name, QString(), QString()});
            }
        }
    }

    void buildUi()
    {
        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(20, titleBar()->height() + 10, 20, 16);
        root->setSpacing(12);

        // Top segmented tab switcher.
        auto *navRow = new QHBoxLayout;
        navRow->setContentsMargins(0, 0, 0, 0);
        m_tabNav = new FluentQt::SegmentedWidget(this);
        m_tabNav->setObjectName(QStringLiteral("recorderTabNav"));
        m_tabNav->addItem(QStringLiteral("record"), tr("实时数据记录"));
        m_tabNav->addItem(QStringLiteral("history"), tr("历史查询与曲线回看"));
        navRow->addWidget(m_tabNav);
        navRow->addStretch(1);
        root->addLayout(navRow);

        m_tabStack = new QStackedWidget(this);
        m_tabStack->setObjectName(QStringLiteral("recorderTabStack"));
        m_tabStack->addWidget(buildConfigTab());
        m_tabStack->addWidget(buildHistoryTab());
        root->addWidget(m_tabStack, 1);

        auto *footer = new QHBoxLayout;
        footer->setContentsMargins(0, 0, 0, 0);
        footer->addStretch(1);
        auto *closeBtn = new FluentQt::PrimaryPushButton(tr("关闭"), this);
        closeBtn->setObjectName(QStringLiteral("recorderCloseButton"));
        connect(closeBtn, &QPushButton::clicked, this, &QWidget::close);
        footer->addWidget(closeBtn);
        root->addLayout(footer);

        connect(m_tabNav, &FluentQt::SegmentedWidget::currentItemChanged, this, [this](const QString &key) {
            const int idx = (key == QStringLiteral("history")) ? 1 : 0;
            if (m_tabStack)
                m_tabStack->setCurrentIndex(idx);
            if (idx == 1)
                onHistoryTabActivated();
        });
    }

    QWidget *buildConfigTab()
    {
        auto *tab = new QWidget(m_tabStack);
        tab->setObjectName(QStringLiteral("recorderConfigTab"));
        auto *layout = new QVBoxLayout(tab);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(12);

        // Top status card.
        auto *statusCard = new FluentQt::SimpleCardWidget(tab);
        auto *statusCardLayout = new QHBoxLayout(statusCard);
        statusCardLayout->setContentsMargins(16, 12, 16, 12);
        statusCardLayout->setSpacing(12);

        auto *statusInfo = new QVBoxLayout;
        statusInfo->setContentsMargins(0, 0, 0, 0);
        statusInfo->setSpacing(4);

        auto *statusHeadline = new QHBoxLayout;
        statusHeadline->setContentsMargins(0, 0, 0, 0);
        statusHeadline->setSpacing(8);
        m_statusBadge = FluentQt::InfoBadge::info(tr("空闲"), statusCard);
        m_statusLabel = new FluentQt::StrongBodyLabel(tr("已停止"), statusCard);
        m_statusLabel->setObjectName(QStringLiteral("recorderStatusLabel"));
        m_statusLabel->setTextFormat(Qt::PlainText);
        statusHeadline->addWidget(m_statusBadge, 0, Qt::AlignVCenter);
        statusHeadline->addWidget(m_statusLabel, 1, Qt::AlignVCenter);
        statusInfo->addLayout(statusHeadline);

        m_pathCaption = new FluentQt::CaptionLabel(statusCard);
        m_pathCaption->setObjectName(QStringLiteral("recorderPathCaption"));
        m_pathCaption->setTextFormat(Qt::PlainText);
        m_pathCaption->setWordWrap(true);
        statusInfo->addWidget(m_pathCaption);

        statusCardLayout->addLayout(statusInfo, 1);

        m_toggleButton =
            new FluentQt::PrimaryPushButton(FluentQt::icon(FluentQt::FluentIcon::Play), tr("开始记录"), statusCard);
        m_toggleButton->setObjectName(QStringLiteral("recorderToggleButton"));
        m_openDirButton =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Folder), tr("打开目录"), statusCard);
        m_openDirButton->setObjectName(QStringLiteral("recorderOpenDirButton"));
        statusCardLayout->addWidget(m_toggleButton, 0, Qt::AlignVCenter);
        statusCardLayout->addWidget(m_openDirButton, 0, Qt::AlignVCenter);

        layout->addWidget(statusCard);

        // Main horizontal splitter: settings form (left) + point selector (right).
        auto *splitter = new QSplitter(Qt::Horizontal, tab);
        splitter->setChildrenCollapsible(false);

        // Left: recording settings card.
        auto *settingsCard = new FluentQt::SimpleCardWidget(splitter);
        auto *settingsOuter = new QVBoxLayout(settingsCard);
        settingsOuter->setContentsMargins(16, 14, 16, 14);
        settingsOuter->setSpacing(10);

        auto *settingsTitle = new FluentQt::StrongBodyLabel(tr("记录配置"), settingsCard);
        settingsOuter->addWidget(settingsTitle);

        auto *formScroll = new FluentQt::ScrollArea(settingsCard);
        formScroll->setFrameShape(QFrame::NoFrame);
        formScroll->setWidgetResizable(true);
        auto *formHost = new QWidget(formScroll);

        auto *form = new QFormLayout(formHost);
        form->setContentsMargins(0, 0, 6, 0);
        form->setSpacing(10);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

        m_modeCombo = new FluentQt::ComboBox(formHost);
        m_modeCombo->setObjectName(QStringLiteral("recorderModeCombo"));
        m_modeCombo->addItem(tr("定时记录"), QIcon(), int(DataRecorder::Mode::Periodic));
        m_modeCombo->addItem(tr("数据变化记录"), QIcon(), int(DataRecorder::Mode::OnChange));
        m_modeCombo->addItem(tr("条件触发记录"), QIcon(), int(DataRecorder::Mode::Condition));
        form->addRow(tr("记录模式"), m_modeCombo);

        m_intervalLabel = new FluentQt::BodyLabel(tr("采样周期"), formHost);
        m_intervalSpin = new FluentQt::SpinBox(formHost);
        m_intervalSpin->setObjectName(QStringLiteral("recorderIntervalSpin"));
        m_intervalSpin->setRange(50, 86400000);
        m_intervalSpin->setSingleStep(100);
        m_intervalSpin->setSuffix(QStringLiteral(" ms"));
        form->addRow(m_intervalLabel, m_intervalSpin);

        m_deadbandLabel = new FluentQt::BodyLabel(tr("变化死区"), formHost);
        m_deadbandSpin = new FluentQt::DoubleSpinBox(formHost);
        m_deadbandSpin->setObjectName(QStringLiteral("recorderDeadbandSpin"));
        m_deadbandSpin->setRange(0.0, 1e9);
        m_deadbandSpin->setDecimals(4);
        m_deadbandSpin->setSingleStep(0.01);
        form->addRow(m_deadbandLabel, m_deadbandSpin);

        m_conditionLabel = new FluentQt::BodyLabel(tr("触发条件"), formHost);
        m_conditionEdit = new FluentQt::LineEdit(formHost);
        m_conditionEdit->setObjectName(QStringLiteral("recorderConditionEdit"));
        m_conditionEdit->setPlaceholderText(tr("例如：T[\"电流\"] > 10"));
        m_conditionEdit->setClearButtonEnabled(true);
        form->addRow(m_conditionLabel, m_conditionEdit);

        m_sqliteCheck = new FluentQt::CheckBox(tr("写入本地 SQLite 历史库"), formHost);
        m_sqliteCheck->setObjectName(QStringLiteral("recorderSqliteCheck"));
        form->addRow(tr("存储方式"), m_sqliteCheck);

        m_csvCheck = new FluentQt::CheckBox(tr("同时保存自动分卷 CSV"), formHost);
        m_csvCheck->setObjectName(QStringLiteral("recorderCsvCheck"));
        form->addRow(QString(), m_csvCheck);

        auto *dirRow = new QHBoxLayout;
        dirRow->setContentsMargins(0, 0, 0, 0);
        dirRow->setSpacing(6);
        m_dirEdit = new FluentQt::LineEdit(formHost);
        m_dirEdit->setObjectName(QStringLiteral("recorderDirEdit"));
        m_dirEdit->setClearButtonEnabled(true);
        if (m_recorder)
            m_dirEdit->setPlaceholderText(m_recorder->defaultOutputDir());
        m_browseDirButton = new FluentQt::PushButton(tr("浏览…"), formHost);
        m_browseDirButton->setObjectName(QStringLiteral("recorderBrowseDirButton"));
        dirRow->addWidget(m_dirEdit, 1);
        dirRow->addWidget(m_browseDirButton);
        form->addRow(tr("输出目录"), dirRow);

        m_prefixEdit = new FluentQt::LineEdit(formHost);
        m_prefixEdit->setObjectName(QStringLiteral("recorderPrefixEdit"));
        m_prefixEdit->setPlaceholderText(tr("例如：record"));
        m_prefixEdit->setClearButtonEnabled(true);
        form->addRow(tr("文件前缀"), m_prefixEdit);

        m_rotationCombo = new FluentQt::ComboBox(formHost);
        m_rotationCombo->setObjectName(QStringLiteral("recorderRotationCombo"));
        m_rotationCombo->addItem(tr("按行数分卷"), QIcon(), int(DataRecorder::RotationPolicy::ByRows));
        m_rotationCombo->addItem(tr("按文件大小 (MB)"), QIcon(), int(DataRecorder::RotationPolicy::BySizeMb));
        m_rotationCombo->addItem(tr("按时长 (分钟)"), QIcon(), int(DataRecorder::RotationPolicy::ByDurationMinutes));
        form->addRow(tr("CSV 分卷策略"), m_rotationCombo);

        m_rotationValueSpin = new FluentQt::SpinBox(formHost);
        m_rotationValueSpin->setObjectName(QStringLiteral("recorderRotationValueSpin"));
        form->addRow(tr("分卷阈值"), m_rotationValueSpin);

        formScroll->setWidget(formHost);
        formScroll->enableTransparentBackground();
        settingsOuter->addWidget(formScroll, 1);

        // Right: point selection card.
        auto *pointsCard = new FluentQt::SimpleCardWidget(splitter);
        auto *pointsLayout = new QVBoxLayout(pointsCard);
        pointsLayout->setContentsMargins(16, 14, 16, 14);
        pointsLayout->setSpacing(10);

        auto *pointsHeader = new QHBoxLayout;
        pointsHeader->setContentsMargins(0, 0, 0, 0);
        pointsHeader->setSpacing(8);
        auto *pointsTitle = new FluentQt::StrongBodyLabel(tr("记录数据点"), pointsCard);
        m_allPointsCheck = new FluentQt::CheckBox(tr("记录全部工程数据点"), pointsCard);
        m_allPointsCheck->setObjectName(QStringLiteral("recorderAllPointsCheck"));
        pointsHeader->addWidget(pointsTitle);
        pointsHeader->addStretch(1);
        pointsHeader->addWidget(m_allPointsCheck);
        pointsLayout->addLayout(pointsHeader);

        auto *pointTools = new QHBoxLayout;
        pointTools->setContentsMargins(0, 0, 0, 0);
        pointTools->setSpacing(8);
        m_pointSearch = new FluentQt::LineEdit(pointsCard);
        m_pointSearch->setObjectName(QStringLiteral("recorderPointSearch"));
        m_pointSearch->setPlaceholderText(tr("搜索数据点、分类或单位"));
        m_pointSearch->setClearButtonEnabled(true);
        m_selectAllPointsBtn = new FluentQt::PushButton(tr("全选"), pointsCard);
        m_selectAllPointsBtn->setObjectName(QStringLiteral("recorderSelectAllPointsBtn"));
        m_clearPointsBtn = new FluentQt::PushButton(tr("清空"), pointsCard);
        m_clearPointsBtn->setObjectName(QStringLiteral("recorderClearPointsBtn"));
        pointTools->addWidget(m_pointSearch, 1);
        pointTools->addWidget(m_selectAllPointsBtn);
        pointTools->addWidget(m_clearPointsBtn);
        pointsLayout->addLayout(pointTools);

        m_pointsTable = new FluentQt::TableWidget(pointsCard);
        m_pointsTable->setObjectName(QStringLiteral("recorderPointsTable"));
        configureTablePanel(m_pointsTable, 34);
        enableHorizontalWheelScroll(m_pointsTable);
        m_pointsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_pointsTable->setColumnCount(4);
        m_pointsTable->setHorizontalHeaderLabels({tr("选择"), tr("数据点"), tr("分类"), tr("单位")});
        auto *ptHeader = m_pointsTable->horizontalHeader();
        ptHeader->setStretchLastSection(false);
        ptHeader->setSectionResizeMode(QHeaderView::Interactive);
        ptHeader->setSectionResizeMode(1, QHeaderView::Stretch);
        m_pointsTable->setColumnWidth(0, 56);
        m_pointsTable->setColumnWidth(2, 110);
        m_pointsTable->setColumnWidth(3, 84);
        populatePointsTable();
        pointsLayout->addWidget(m_pointsTable, 1);

        splitter->addWidget(settingsCard);
        splitter->addWidget(pointsCard);
        splitter->setStretchFactor(0, 5);
        splitter->setStretchFactor(1, 6);
        layout->addWidget(splitter, 1);

        // Wire config tab signals.
        connect(m_toggleButton, &QPushButton::clicked, this, &DataRecorderWindow::toggleRecording);
        connect(m_openDirButton, &QPushButton::clicked, this, &DataRecorderWindow::openOutputDirectory);
        connect(m_browseDirButton, &QPushButton::clicked, this, &DataRecorderWindow::browseOutputDirectory);

        connect(m_modeCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this](int) {
            updateModeFieldVisibility();
            pushConfigIfIdle();
        });
        connect(m_intervalSpin, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [this](int) { pushConfigIfIdle(); });
        connect(m_deadbandSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double) { pushConfigIfIdle(); });
        connect(m_conditionEdit, &QLineEdit::editingFinished, this, [this]() { pushConfigIfIdle(); });
        connect(m_sqliteCheck, &QCheckBox::toggled, this, [this](bool) { pushConfigIfIdle(); });
        connect(m_csvCheck, &QCheckBox::toggled, this, [this](bool) {
            updateConfigControlStates();
            pushConfigIfIdle();
        });
        connect(m_dirEdit, &QLineEdit::editingFinished, this, [this]() {
            pushConfigIfIdle();
            syncHistoryDbPathFromRecorder();
            updateStatusBanner();
        });
        connect(m_prefixEdit, &QLineEdit::editingFinished, this, [this]() { pushConfigIfIdle(); });
        connect(m_rotationCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this](int) {
            syncRotationValueSpinFromPolicy();
            pushConfigIfIdle();
        });
        connect(m_rotationValueSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
            if (m_loadingConfig)
                return;
            storeRotationSpinValue(value);
            pushConfigIfIdle();
        });
        connect(m_allPointsCheck, &QCheckBox::toggled, this, [this](bool) {
            updateConfigControlStates();
            pushConfigIfIdle();
        });
        connect(m_pointSearch, &QLineEdit::textChanged, this, &DataRecorderWindow::filterConfigPointsTable);
        connect(m_selectAllPointsBtn, &QPushButton::clicked, this, [this]() { setVisibleConfigPointsChecked(true); });
        connect(m_clearPointsBtn, &QPushButton::clicked, this, [this]() { setVisibleConfigPointsChecked(false); });
        connect(m_pointsTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
            if (!m_loadingConfig && item && item->column() == 0)
                pushConfigIfIdle();
        });

        return tab;
    }

    QWidget *buildHistoryTab()
    {
        auto *tab = new QWidget(m_tabStack);
        tab->setObjectName(QStringLiteral("historyPlaybackTab"));
        auto *layout = new QVBoxLayout(tab);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(12);

        // Top query bar card.
        auto *queryCard = new FluentQt::SimpleCardWidget(tab);
        auto *queryLayout = new QVBoxLayout(queryCard);
        queryLayout->setContentsMargins(14, 10, 14, 10);
        queryLayout->setSpacing(8);

        auto *dbRow = new QHBoxLayout;
        dbRow->setContentsMargins(0, 0, 0, 0);
        dbRow->setSpacing(8);
        dbRow->addWidget(new FluentQt::CaptionLabel(tr("历史库"), queryCard));
        m_historyDbPathEdit = new FluentQt::LineEdit(queryCard);
        m_historyDbPathEdit->setObjectName(QStringLiteral("historyDbPathEdit"));
        m_historyDbPathEdit->setClearButtonEnabled(true);
        syncHistoryDbPathFromRecorder();
        m_historyBrowseDbBtn =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Folder), tr("浏览 .db…"), queryCard);
        m_historyBrowseDbBtn->setObjectName(QStringLiteral("historyBrowseDbBtn"));
        m_historyRefreshBtn =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Sync), tr("刷新会话"), queryCard);
        m_historyRefreshBtn->setObjectName(QStringLiteral("historyRefreshBtn"));
        dbRow->addWidget(m_historyDbPathEdit, 1);
        dbRow->addWidget(m_historyBrowseDbBtn);
        dbRow->addWidget(m_historyRefreshBtn);
        queryLayout->addLayout(dbRow);

        auto *filterRow = new QHBoxLayout;
        filterRow->setContentsMargins(0, 0, 0, 0);
        filterRow->setSpacing(8);
        filterRow->addWidget(new FluentQt::CaptionLabel(tr("会话"), queryCard));
        m_historySessionCombo = new FluentQt::ComboBox(queryCard);
        m_historySessionCombo->setObjectName(QStringLiteral("historySessionCombo"));
        m_historySessionCombo->setPlaceholderText(tr("暂无历史会话"));

        filterRow->addWidget(m_historySessionCombo, 1);
        filterRow->addWidget(new FluentQt::CaptionLabel(tr("时间范围"), queryCard));

        m_historyRangeCombo = new FluentQt::ComboBox(queryCard);
        m_historyRangeCombo->setObjectName(QStringLiteral("historyRangeCombo"));
        m_historyRangeCombo->addItem(tr("全部范围"), QIcon(), 0);
        m_historyRangeCombo->addItem(tr("最近 5 分钟"), QIcon(), 5);
        m_historyRangeCombo->addItem(tr("最近 1 小时"), QIcon(), 60);
        m_historyRangeCombo->addItem(tr("最近 24 小时"), QIcon(), 1440);
        m_historyRangeCombo->setCurrentIndex(0);
        filterRow->addWidget(m_historyRangeCombo);

        m_historyQueryBtn =
            new FluentQt::PrimaryPushButton(FluentQt::icon(FluentQt::FluentIcon::Search), tr("查询"), queryCard);
        m_historyQueryBtn->setObjectName(QStringLiteral("historyQueryBtn"));
        m_historyExportCsvBtn =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::SaveAs), tr("导出 CSV"), queryCard);
        m_historyExportCsvBtn->setObjectName(QStringLiteral("historyExportCsvBtn"));
        filterRow->addWidget(m_historyQueryBtn);
        filterRow->addWidget(m_historyExportCsvBtn);
        queryLayout->addLayout(filterRow);

        layout->addWidget(queryCard);

        // Main horizontal splitter: points checklist (left) + plot & tables (right).
        auto *mainSplit = new QSplitter(Qt::Horizontal, tab);
        mainSplit->setChildrenCollapsible(false);

        auto *leftCard = new FluentQt::SimpleCardWidget(mainSplit);
        leftCard->setMinimumWidth(210);
        auto *leftLayout = new QVBoxLayout(leftCard);
        leftLayout->setContentsMargins(12, 12, 12, 12);
        leftLayout->setSpacing(8);

        auto *leftHeader = new QHBoxLayout;
        leftHeader->setContentsMargins(0, 0, 0, 0);
        leftHeader->setSpacing(6);
        leftHeader->addWidget(new FluentQt::StrongBodyLabel(tr("数据点"), leftCard));
        leftHeader->addStretch(1);
        auto *histSelectAllBtn = new FluentQt::PushButton(tr("全选"), leftCard);
        histSelectAllBtn->setObjectName(QStringLiteral("historySelectAllBtn"));
        auto *histClearBtn = new FluentQt::PushButton(tr("全不选"), leftCard);
        histClearBtn->setObjectName(QStringLiteral("historyClearAllBtn"));
        leftHeader->addWidget(histSelectAllBtn);
        leftHeader->addWidget(histClearBtn);
        leftLayout->addLayout(leftHeader);

        m_historyPointsList = new FluentQt::ListWidget(leftCard);
        m_historyPointsList->setObjectName(QStringLiteral("historyPointsList"));
        m_historyPointsList->setBorderVisible(true);
        leftLayout->addWidget(m_historyPointsList, 1);

        // Right vertical splitter: interactive trend card (top) + stats/rows tables (bottom).
        auto *rightSplit = new QSplitter(Qt::Vertical, mainSplit);
        rightSplit->setChildrenCollapsible(false);

        auto *plotCard = new FluentQt::SimpleCardWidget(rightSplit);
        auto *plotLayout = new QVBoxLayout(plotCard);
        plotLayout->setContentsMargins(14, 10, 14, 12);
        plotLayout->setSpacing(8);

        auto *plotHeader = new QHBoxLayout;
        plotHeader->setContentsMargins(0, 0, 0, 0);
        plotHeader->setSpacing(8);
        m_historyCursorLabel = new FluentQt::CaptionLabel(tr("点击或拖动曲线查看任意时刻数值"), plotCard);
        m_historyCursorLabel->setObjectName(QStringLiteral("historyCursorLabel"));
        m_historyCursorLabel->setTextFormat(Qt::PlainText);
        m_historyCursorLabel->setWordWrap(true);
        m_historyYAxisCombo = new FluentQt::ComboBox(plotCard);
        m_historyYAxisCombo->setObjectName(QStringLiteral("historyYAxisMode"));
        m_historyYAxisCombo->setFixedHeight(26);
        m_historyYAxisCombo->setMinimumWidth(118);
        m_historyYAxisCombo->addItem(tr("纵轴：单轴"), QIcon(), false);
        m_historyYAxisCombo->addItem(tr("纵轴：独立分栏"), QIcon(), true);
        m_historyYAxisCombo->setCurrentIndex(0);
        fluentToolTip(m_historyYAxisCombo, tr("切换纵轴为单轴叠加或独立分栏显示"));
        auto *fitBtn =
            new FluentQt::TransparentToolButton(FluentQt::icon(FluentQt::FluentIcon::FitPage), plotCard);
        fitBtn->setObjectName(QStringLiteral("historyFitViewBtn"));
        fluentToolTip(fitBtn, tr("自适应视图"));
        plotHeader->addWidget(m_historyCursorLabel, 1);
        plotHeader->addWidget(m_historyYAxisCombo, 0, Qt::AlignTop);
        plotHeader->addWidget(fitBtn, 0, Qt::AlignTop);
        plotLayout->addLayout(plotHeader);

        m_trendPlot = new HistoryTrendPlot(plotCard);
        m_trendPlot->cursorMoved = [this](qreal x) {
            if (m_historyCursorLabel && m_trendPlot)
                m_historyCursorLabel->setText(m_trendPlot->formatCursorReadout(x));
        };
        m_trendPlot->cursorCleared = [this]() {
            if (m_historyCursorLabel)
                m_historyCursorLabel->setText(tr("点击或拖动曲线查看任意时刻数值"));
        };
        plotLayout->addWidget(m_trendPlot, 1);

        auto *bottomCard = new FluentQt::SimpleCardWidget(rightSplit);
        auto *bottomLayout = new QVBoxLayout(bottomCard);
        bottomLayout->setContentsMargins(14, 10, 14, 12);
        bottomLayout->setSpacing(8);

        auto *subTabRow = new QHBoxLayout;
        subTabRow->setContentsMargins(0, 0, 0, 0);
        m_historyBottomTabs = new FluentQt::SegmentedWidget(bottomCard);
        m_historyBottomTabs->setObjectName(QStringLiteral("historyBottomTabs"));
        m_historyBottomTabs->addItem(QStringLiteral("stats"), tr("统计摘要"));
        m_historyBottomTabs->addItem(QStringLiteral("rows"), tr("原始数据明细"));
        m_historyBottomTabs->setCurrentItem(QStringLiteral("stats"));
        subTabRow->addWidget(m_historyBottomTabs);
        subTabRow->addStretch(1);
        bottomLayout->addLayout(subTabRow);

        m_historyBottomStack = new QStackedWidget(bottomCard);
        m_historyBottomStack->setObjectName(QStringLiteral("historyBottomStack"));

        m_historyStatsTable = new FluentQt::TableWidget(m_historyBottomStack);
        m_historyStatsTable->setObjectName(QStringLiteral("historyStatsTable"));
        configureTablePanel(m_historyStatsTable, 34);
        enableHorizontalWheelScroll(m_historyStatsTable);
        m_historyStatsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_historyStatsTable->setColumnCount(5);
        m_historyStatsTable->setHorizontalHeaderLabels(
            {tr("数据点"), tr("最小值"), tr("最大值"), tr("平均值"), tr("样本数")});
        auto *statsHeader = m_historyStatsTable->horizontalHeader();
        statsHeader->setStretchLastSection(false);
        statsHeader->setSectionResizeMode(QHeaderView::Interactive);
        statsHeader->setSectionResizeMode(0, QHeaderView::Stretch);
        m_historyStatsTable->setColumnWidth(1, 110);
        m_historyStatsTable->setColumnWidth(2, 110);
        m_historyStatsTable->setColumnWidth(3, 110);
        m_historyStatsTable->setColumnWidth(4, 96);

        m_historyRowsTable = new FluentQt::TableWidget(m_historyBottomStack);
        m_historyRowsTable->setObjectName(QStringLiteral("historyRowsTable"));
        configureTablePanel(m_historyRowsTable, 32);
        enableHorizontalWheelScroll(m_historyRowsTable);
        m_historyRowsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_historyRowsTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
        m_historyRowsTable->setColumnCount(4);
        m_historyRowsTable->setHorizontalHeaderLabels({tr("时间"), tr("数据点"), tr("值"), tr("质量")});
        auto *rowsHeader = m_historyRowsTable->horizontalHeader();
        rowsHeader->setStretchLastSection(false);
        rowsHeader->setSectionResizeMode(QHeaderView::Interactive);
        rowsHeader->setSectionResizeMode(2, QHeaderView::Stretch);
        m_historyRowsTable->setColumnWidth(0, 185);
        m_historyRowsTable->setColumnWidth(1, 160);
        m_historyRowsTable->setColumnWidth(3, 100);

        auto *copyShortcut = new QShortcut(QKeySequence::Copy, m_historyRowsTable);
        copyShortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(copyShortcut, &QShortcut::activated, this, [this]() {
            copyTableSelectionToClipboard(m_historyRowsTable);
        });

        m_historyBottomStack->addWidget(m_historyStatsTable);
        m_historyBottomStack->addWidget(m_historyRowsTable);
        bottomLayout->addWidget(m_historyBottomStack, 1);

        rightSplit->addWidget(plotCard);
        rightSplit->addWidget(bottomCard);
        rightSplit->setStretchFactor(0, 3);
        rightSplit->setStretchFactor(1, 2);

        mainSplit->addWidget(leftCard);
        mainSplit->addWidget(rightSplit);
        mainSplit->setStretchFactor(0, 2);
        mainSplit->setStretchFactor(1, 7);
        layout->addWidget(mainSplit, 1);

        // Wire history tab signals.
        connect(m_historyBottomTabs, &FluentQt::SegmentedWidget::currentItemChanged, this, [this](const QString &key) {
            if (m_historyBottomStack)
                m_historyBottomStack->setCurrentIndex(key == QStringLiteral("rows") ? 1 : 0);
        });
        connect(fitBtn, &QToolButton::clicked, this, [this]() {
            if (m_trendPlot)
                m_trendPlot->fitToData();
        });
        connect(m_historyYAxisCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this](int index) {
            if (index >= 0)
                setStackedAxisMode(m_historyYAxisCombo->itemData(index).toBool());
        });
        connect(m_historyDbPathEdit, &QLineEdit::textEdited, this, [this](const QString &text) {
            const QString trimmed = text.trimmed();
            m_historyDbCustom = !trimmed.isEmpty() && trimmed != m_lastSyncedDbPath;
        });
        connect(m_historyDbPathEdit, &QLineEdit::returnPressed, this, [this]() { refreshSessions(false); });
        connect(m_historyBrowseDbBtn, &QPushButton::clicked, this, &DataRecorderWindow::browseHistoryDb);
        connect(m_historyRefreshBtn, &QPushButton::clicked, this, [this]() { refreshSessions(false); });
        connect(m_historySessionCombo, &FluentQt::ComboBox::currentIndexChanged, this,
                [this](int) { loadPointsForCurrentSession(); });
        connect(histSelectAllBtn, &QPushButton::clicked, this, [this]() { setAllHistoryPointsChecked(true); });
        connect(histClearBtn, &QPushButton::clicked, this, [this]() { setAllHistoryPointsChecked(false); });
        connect(m_historyQueryBtn, &QPushButton::clicked, this, &DataRecorderWindow::runHistoryQuery);
        connect(m_historyExportCsvBtn, &QPushButton::clicked, this, &DataRecorderWindow::exportHistoryCsv);

        return tab;
    }

    void populatePointsTable()
    {
        const QSignalBlocker blocker(m_pointsTable);
        m_pointsTable->setRowCount(int(m_pointRows.size()));
        for (int row = 0; row < m_pointRows.size(); ++row) {
            const auto &meta = m_pointRows.at(row);
            auto *checkItem = new QTableWidgetItem;
            checkItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            checkItem->setCheckState(Qt::Unchecked);
            checkItem->setData(Qt::UserRole, meta.name);
            m_pointsTable->setItem(row, 0, checkItem);

            auto *nameItem = new QTableWidgetItem(meta.name);
            nameItem->setToolTip(meta.name);
            m_pointsTable->setItem(row, 1, nameItem);

            auto *groupItem = new QTableWidgetItem(meta.group);
            groupItem->setToolTip(meta.group);
            m_pointsTable->setItem(row, 2, groupItem);

            auto *unitItem = new QTableWidgetItem(meta.unit);
            m_pointsTable->setItem(row, 3, unitItem);
        }
    }

    void loadConfigToUi()
    {
        if (!m_recorder)
            return;

        m_loadingConfig = true;
        const DataRecorder::Config cfg = m_recorder->config();

        const int modeIdx = m_modeCombo->findData(int(cfg.mode));
        m_modeCombo->setCurrentIndex(modeIdx >= 0 ? modeIdx : 0);
        m_intervalSpin->setValue(std::clamp(cfg.intervalMs, 50, 86400000));
        m_deadbandSpin->setValue(std::max(0.0, cfg.changeDeadband));
        m_conditionEdit->setText(cfg.triggerCondition);
        m_sqliteCheck->setChecked(cfg.enableSqlite);
        m_csvCheck->setChecked(cfg.enableCsv);
        m_dirEdit->setText(cfg.outputDir);
        m_prefixEdit->setText(cfg.filePrefix);

        m_cachedMaxRows = std::clamp(cfg.maxRowsPerFile, 100, 5000000);
        m_cachedMaxSizeMb = std::clamp(cfg.maxSizeMb, 1, 2048);
        m_cachedMaxDurationMin = std::clamp(cfg.maxDurationMinutes, 1, 10080);

        const int rotIdx = m_rotationCombo->findData(int(cfg.rotation));
        m_rotationCombo->setCurrentIndex(rotIdx >= 0 ? rotIdx : 0);
        syncRotationValueSpinFromPolicy();

        m_allPointsCheck->setChecked(cfg.recordAllPoints);
        const QSet<QString> selectedSet(cfg.selectedPoints.cbegin(), cfg.selectedPoints.cend());
        {
            const QSignalBlocker blocker(m_pointsTable);
            for (int row = 0; row < m_pointsTable->rowCount(); ++row) {
                if (auto *item = m_pointsTable->item(row, 0)) {
                    const QString name = item->data(Qt::UserRole).toString();
                    item->setCheckState(selectedSet.contains(name) ? Qt::Checked : Qt::Unchecked);
                }
            }
        }

        m_loadingConfig = false;
        updateModeFieldVisibility();
        updateConfigControlStates();
    }

    DataRecorder::Config collectConfigFromUi() const
    {
        DataRecorder::Config cfg = m_recorder ? m_recorder->config() : DataRecorder::Config{};
        cfg.recordAllPoints = m_allPointsCheck && m_allPointsCheck->isChecked();
        cfg.selectedPoints.clear();
        if (m_pointsTable) {
            for (int row = 0; row < m_pointsTable->rowCount(); ++row) {
                const auto *item = m_pointsTable->item(row, 0);
                if (item && item->checkState() == Qt::Checked)
                    cfg.selectedPoints.append(item->data(Qt::UserRole).toString());
            }
        }
        cfg.mode = static_cast<DataRecorder::Mode>(m_modeCombo->currentData().toInt());
        cfg.intervalMs = m_intervalSpin->value();
        cfg.changeDeadband = m_deadbandSpin->value();
        cfg.triggerCondition = m_conditionEdit->text().trimmed();
        cfg.enableSqlite = m_sqliteCheck->isChecked();
        cfg.enableCsv = m_csvCheck->isChecked();
        cfg.outputDir = m_dirEdit->text().trimmed();
        cfg.filePrefix = m_prefixEdit->text().trimmed();
        cfg.rotation = static_cast<DataRecorder::RotationPolicy>(m_rotationCombo->currentData().toInt());
        cfg.maxRowsPerFile = m_cachedMaxRows;
        cfg.maxSizeMb = m_cachedMaxSizeMb;
        cfg.maxDurationMinutes = m_cachedMaxDurationMin;
        return cfg;
    }

    void pushConfigIfIdle()
    {
        if (m_loadingConfig || m_authorizingConfig || !m_recorder || m_recorder->isRecording())
            return;
        const DataRecorder::Config nextCfg = collectConfigFromUi();
        if (nextCfg.toJson() == m_recorder->config().toJson())
            return;
        if (m_context) {
            QPointer<DataRecorderWindow> self(this);
            const QScopedValueRollback<bool> guard(m_authorizingConfig, true);
            if (!m_context->authorizeRoleAction(AccessRole::Engineer, QStringLiteral("data_recorder_config"),
                                                QStringLiteral("DataRecorder"), tr("记录配置"), this)) {
                if (self)
                    loadConfigToUi();
                return;
            }
            if (!self || !m_recorder || m_recorder->isRecording())
                return;
        }
        m_recorder->setConfig(nextCfg);
        if (m_context) {
            m_context->recordAuditEvent(QStringLiteral("data_recorder_config"), QStringLiteral("DataRecorder"),
                                        QString(), DataRecorder::modeLabel(nextCfg.mode), WriteOutcome::Acknowledged);
        }
    }

    void updateModeFieldVisibility()
    {
        const auto mode = static_cast<DataRecorder::Mode>(m_modeCombo->currentData().toInt());
        const bool showInterval = (mode == DataRecorder::Mode::Periodic || mode == DataRecorder::Mode::Condition);
        const bool showDeadband = (mode == DataRecorder::Mode::OnChange);
        const bool showCondition = (mode == DataRecorder::Mode::Condition);

        m_intervalLabel->setVisible(showInterval);
        m_intervalSpin->setVisible(showInterval);
        m_deadbandLabel->setVisible(showDeadband);
        m_deadbandSpin->setVisible(showDeadband);
        m_conditionLabel->setVisible(showCondition);
        m_conditionEdit->setVisible(showCondition);
    }

    void syncRotationValueSpinFromPolicy()
    {
        const QSignalBlocker blocker(m_rotationValueSpin);
        const auto policy = static_cast<DataRecorder::RotationPolicy>(m_rotationCombo->currentData().toInt());
        switch (policy) {
        case DataRecorder::RotationPolicy::ByRows:
            m_rotationValueSpin->setRange(100, 5000000);
            m_rotationValueSpin->setSingleStep(1000);
            m_rotationValueSpin->setSuffix(tr(" 行"));
            m_rotationValueSpin->setValue(m_cachedMaxRows);
            break;
        case DataRecorder::RotationPolicy::BySizeMb:
            m_rotationValueSpin->setRange(1, 2048);
            m_rotationValueSpin->setSingleStep(5);
            m_rotationValueSpin->setSuffix(QStringLiteral(" MB"));
            m_rotationValueSpin->setValue(m_cachedMaxSizeMb);
            break;
        case DataRecorder::RotationPolicy::ByDurationMinutes:
            m_rotationValueSpin->setRange(1, 10080);
            m_rotationValueSpin->setSingleStep(10);
            m_rotationValueSpin->setSuffix(tr(" 分钟"));
            m_rotationValueSpin->setValue(m_cachedMaxDurationMin);
            break;
        }
    }

    void storeRotationSpinValue(int value)
    {
        const auto policy = static_cast<DataRecorder::RotationPolicy>(m_rotationCombo->currentData().toInt());
        switch (policy) {
        case DataRecorder::RotationPolicy::ByRows:
            m_cachedMaxRows = value;
            break;
        case DataRecorder::RotationPolicy::BySizeMb:
            m_cachedMaxSizeMb = value;
            break;
        case DataRecorder::RotationPolicy::ByDurationMinutes:
            m_cachedMaxDurationMin = value;
            break;
        }
    }

    void updateConfigControlStates()
    {
        const bool recording = m_recorder && m_recorder->isRecording();
        const bool editable = !recording;
        const bool csvEnabled = m_csvCheck && m_csvCheck->isChecked();
        const bool customPoints = m_allPointsCheck && !m_allPointsCheck->isChecked();

        m_modeCombo->setEnabled(editable);
        m_intervalSpin->setEnabled(editable);
        m_deadbandSpin->setEnabled(editable);
        m_conditionEdit->setEnabled(editable);
        m_sqliteCheck->setEnabled(editable);
        m_csvCheck->setEnabled(editable);
        m_dirEdit->setEnabled(editable);
        m_browseDirButton->setEnabled(editable);
        m_prefixEdit->setEnabled(editable);
        m_rotationCombo->setEnabled(editable && csvEnabled);
        m_rotationValueSpin->setEnabled(editable && csvEnabled);

        m_allPointsCheck->setEnabled(editable);
        m_pointSearch->setEnabled(editable);
        m_selectAllPointsBtn->setEnabled(editable && customPoints);
        m_clearPointsBtn->setEnabled(editable && customPoints);
        m_pointsTable->setEnabled(editable && customPoints);
    }

    void updateRecordingUi()
    {
        const bool recording = m_recorder && m_recorder->isRecording();
        if (m_toggleButton) {
            m_toggleButton->setText(recording ? tr("停止记录") : tr("开始记录"));
            m_toggleButton->setIcon(
                FluentQt::icon(recording ? FluentQt::FluentIcon::Pause : FluentQt::FluentIcon::Play));
        }
        updateConfigControlStates();
        updateStatusBanner();
    }

    void updateStatusBanner()
    {
        if (!m_recorder || !m_statusLabel || !m_pathCaption || !m_statusBadge)
            return;

        const DataRecorder::Status st = m_recorder->status();
        using FluentQt::FluentSystemColor;
        using FluentQt::Theme;

        if (st.recording) {
            const bool hasDropped = st.droppedSamples > 0;
            m_statusBadge->setText(hasDropped ? tr("记录中（丢样）") : tr("记录中"));
            m_statusBadge->setLevel(hasDropped ? FluentQt::InfoLevel::Warning : FluentQt::InfoLevel::Success);
            QString statusText;
            if (st.csvVolumeIndex > 0 || !st.currentCsvPath.isEmpty()) {
                statusText = tr("记录中 · 已写入 %1 行（%2 样本）· CSV 分卷 #%3")
                                 .arg(st.recordedRows)
                                 .arg(st.recordedSamples)
                                 .arg(st.csvVolumeIndex);
            } else {
                statusText = tr("记录中 · 已写入 %1 行（%2 样本）")
                                 .arg(st.recordedRows)
                                 .arg(st.recordedSamples);
            }
            if (st.pendingQueueDepth > 0)
                statusText += tr(" · 待写队列 %1").arg(st.pendingQueueDepth);
            if (hasDropped)
                statusText += tr(" · 已丢弃 %1 样本").arg(st.droppedSamples);
            m_statusLabel->setText(statusText);
            const auto tone = hasDropped ? FluentSystemColor::CautionForeground : FluentSystemColor::SuccessForeground;
            m_statusLabel->setTextColor(FluentQt::color(tone, Theme::Light), FluentQt::color(tone, Theme::Dark));

            QStringList paths;
            if (!st.currentSqlitePath.isEmpty())
                paths.append(QStringLiteral("SQLite: %1").arg(st.currentSqlitePath));
            if (!st.currentCsvPath.isEmpty())
                paths.append(QStringLiteral("CSV: %1").arg(st.currentCsvPath));
            if (!st.lastError.isEmpty())
                paths.append(tr("最近错误：%1").arg(st.lastError));
            m_pathCaption->setText(paths.isEmpty() ? m_recorder->effectiveOutputDir()
                                                   : paths.join(QStringLiteral("  |  ")));
        } else {
            const bool hasDropped = st.droppedSamples > 0;
            m_statusBadge->setText(hasDropped && st.lastError.isEmpty() ? tr("已停止（丢样）") : tr("已停止"));
            m_statusBadge->setLevel(!st.lastError.isEmpty() ? FluentQt::InfoLevel::Error
                                    : hasDropped            ? FluentQt::InfoLevel::Warning
                                                            : FluentQt::InfoLevel::Info);
            m_statusLabel->setText(hasDropped ? tr("已停止 · 本次丢弃 %1 样本").arg(st.droppedSamples) : tr("已停止"));
            if (!st.lastError.isEmpty()) {
                m_statusLabel->setTextColor(FluentQt::color(FluentSystemColor::CriticalForeground, Theme::Light),
                                            FluentQt::color(FluentSystemColor::CriticalForeground, Theme::Dark));
            } else if (hasDropped) {
                m_statusLabel->setTextColor(FluentQt::color(FluentSystemColor::CautionForeground, Theme::Light),
                                            FluentQt::color(FluentSystemColor::CautionForeground, Theme::Dark));
            } else {
                m_statusLabel->setTextColor(QColor(0x545454), QColor(0xC4C4C4));
            }

            const QString dir = m_recorder->effectiveOutputDir();
            if (!st.lastError.isEmpty())
                m_pathCaption->setText(tr("输出目录：%1 · 最近错误：%2").arg(dir, st.lastError));
            else
                m_pathCaption->setText(tr("输出目录：%1").arg(dir));
        }
    }

    void toggleRecording()
    {
        if (!m_recorder)
            return;

        if (m_recorder->isRecording()) {
            if (m_context) {
                QPointer<DataRecorderWindow> self(this);
                if (!m_context->authorizeRoleAction(AccessRole::Operator, QStringLiteral("data_recorder_stop"),
                                                    QStringLiteral("DataRecorder"), tr("停止记录"), this))
                    return;
                if (!self || !m_recorder)
                    return;
            }
            m_recorder->stop();
            if (m_context) {
                m_context->recordAuditEvent(QStringLiteral("data_recorder_stop"), QStringLiteral("DataRecorder"),
                                            QStringLiteral("recording"), QStringLiteral("stopped"),
                                            WriteOutcome::Acknowledged);
            }
            updateRecordingUi();
            syncTimerState();
            return;
        }

        const DataRecorder::Config cfg = collectConfigFromUi();
        if (!cfg.enableSqlite && !cfg.enableCsv) {
            FluentQt::InfoBar::warning(tr("无法启动记录"), tr("请至少启用 SQLite 历史库或 CSV 输出之一"),
                                       Qt::Horizontal, true, 3500, FluentQt::InfoBarPosition::TopRight, this);
            return;
        }
        if (!cfg.recordAllPoints && cfg.selectedPoints.isEmpty()) {
            FluentQt::InfoBar::warning(tr("无法启动记录"), tr("请至少选择一个数据点，或勾选“记录全部工程数据点”"),
                                       Qt::Horizontal, true, 3500, FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        const bool configChanged = cfg.toJson() != m_recorder->config().toJson();
        if (configChanged && m_context) {
            QPointer<DataRecorderWindow> self(this);
            const QScopedValueRollback<bool> guard(m_authorizingConfig, true);
            if (!m_context->authorizeRoleAction(AccessRole::Engineer, QStringLiteral("data_recorder_config"),
                                                QStringLiteral("DataRecorder"), tr("记录配置"), this)) {
                if (self)
                    loadConfigToUi();
                return;
            }
            if (!self || !m_recorder)
                return;
        }
        if (m_context) {
            QPointer<DataRecorderWindow> self(this);
            if (!m_context->authorizeRoleAction(AccessRole::Operator, QStringLiteral("data_recorder_start"),
                                                QStringLiteral("DataRecorder"), tr("开始记录"), this))
                return;
            if (!self || !m_recorder)
                return;
        }

        if (configChanged) {
            m_recorder->setConfig(cfg);
            if (m_context) {
                m_context->recordAuditEvent(QStringLiteral("data_recorder_config"), QStringLiteral("DataRecorder"),
                                            QString(), DataRecorder::modeLabel(cfg.mode), WriteOutcome::Acknowledged);
            }
        }
        QString error;
        const bool ok = m_recorder->start(&error);
        if (m_context) {
            m_context->recordAuditEvent(QStringLiteral("data_recorder_start"), QStringLiteral("DataRecorder"),
                                        QStringLiteral("stopped"),
                                        ok ? QStringLiteral("recording") : QStringLiteral("failed"),
                                        ok ? WriteOutcome::Acknowledged : WriteOutcome::Failed, error);
        }
        if (!ok) {
            updateRecordingUi();
            return;
        }

        syncHistoryDbPathFromRecorder();

        updateRecordingUi();
        syncTimerState();
    }

    void openOutputDirectory()
    {
        QString dir = m_dirEdit ? m_dirEdit->text().trimmed() : QString();
        if (dir.isEmpty() && m_recorder)
            dir = m_recorder->effectiveOutputDir();
        if (dir.isEmpty() && m_recorder)
            dir = m_recorder->defaultOutputDir();
        if (dir.isEmpty())
            return;

        QDir d(dir);
        if (!d.exists())
            d.mkpath(QStringLiteral("."));
        QDesktopServices::openUrl(QUrl::fromLocalFile(d.absolutePath()));
    }

    void browseOutputDirectory()
    {
        QString startDir = m_dirEdit->text().trimmed();
        if (startDir.isEmpty() && m_recorder)
            startDir = m_recorder->effectiveOutputDir();
        QPointer<DataRecorderWindow> self(this);
        const QString chosen = QFileDialog::getExistingDirectory(this, tr("选择数据记录输出目录"), startDir);
        if (!self || chosen.isEmpty())
            return;
        m_dirEdit->setText(chosen);
        pushConfigIfIdle();
        syncHistoryDbPathFromRecorder();
        updateStatusBanner();
    }

    void filterConfigPointsTable(const QString &query)
    {
        const QString term = query.trimmed();
        for (int row = 0; row < m_pointRows.size() && row < m_pointsTable->rowCount(); ++row) {
            const auto &meta = m_pointRows.at(row);
            const bool match = term.isEmpty() || meta.name.contains(term, Qt::CaseInsensitive) ||
                               meta.group.contains(term, Qt::CaseInsensitive) ||
                               meta.unit.contains(term, Qt::CaseInsensitive);
            m_pointsTable->setRowHidden(row, !match);
        }
    }

    void setVisibleConfigPointsChecked(bool checked)
    {
        {
            const QSignalBlocker blocker(m_pointsTable);
            for (int row = 0; row < m_pointsTable->rowCount(); ++row) {
                if (m_pointsTable->isRowHidden(row))
                    continue;
                if (auto *item = m_pointsTable->item(row, 0))
                    item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
            }
        }
        pushConfigIfIdle();
    }

    void syncTimerState()
    {
        if (!m_statusTimer)
            return;
        if (isVisible() && m_recorder && m_recorder->isRecording()) {
            if (!m_statusTimer->isActive())
                m_statusTimer->start(kStatusRefreshIntervalMs);
        } else {
            m_statusTimer->stop();
        }
    }

    void stopTimer()
    {
        if (m_statusTimer)
            m_statusTimer->stop();
    }

    // --- Tab 1: Historical Query & Trend Playback ---

    void syncHistoryDbPathFromRecorder()
    {
        if (!m_recorder || !m_historyDbPathEdit)
            return;
        const QString effectiveDb =
            m_recorder->isRecording() && !m_recorder->status().currentSqlitePath.isEmpty()
                ? m_recorder->status().currentSqlitePath
                : m_recorder->effectiveSqlitePath();
        if (effectiveDb.isEmpty())
            return;
        const QString current = m_historyDbPathEdit->text().trimmed();
        if (!m_historyDbCustom || current.isEmpty() || current == m_lastSyncedDbPath) {
            const QSignalBlocker blocker(m_historyDbPathEdit);
            m_historyDbPathEdit->setText(effectiveDb);
            if (effectiveDb != m_lastSyncedDbPath)
                m_historyDirty = true;
            m_lastSyncedDbPath = effectiveDb;
            m_historyDbCustom = false;
        }
    }

    static QString normalizedDbPath(const QString &path)
    {
        const QString trimmed = path.trimmed();
        if (trimmed.isEmpty())
            return {};
        const QFileInfo info(trimmed);
        const QString canonical = info.canonicalFilePath();
        return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
    }

    bool isLiveRecorderDb(const QString &dbPath) const
    {
        if (!m_recorder || !m_recorder->isRecording() || dbPath.isEmpty())
            return false;
        const QString activeDb = !m_recorder->status().currentSqlitePath.isEmpty()
                                     ? m_recorder->status().currentSqlitePath
                                     : m_recorder->effectiveSqlitePath();
        if (activeDb.isEmpty())
            return false;
#ifdef Q_OS_WIN
        return normalizedDbPath(dbPath).compare(normalizedDbPath(activeDb), Qt::CaseInsensitive) == 0;
#else
        return normalizedDbPath(dbPath) == normalizedDbPath(activeDb);
#endif
    }

    void onHistoryTabActivated()
    {
        syncHistoryDbPathFromRecorder();
        const QString currentDb = m_historyDbPathEdit ? m_historyDbPathEdit->text().trimmed() : QString();
        const bool live = isLiveRecorderDb(currentDb);
        if (live)
            m_recorder->flush();
        if (!m_historyLoadedOnce || m_historyDirty || normalizedDbPath(currentDb) != m_lastLoadedDbPath || live)
            refreshSessions(true);
    }

    void browseHistoryDb()
    {
        const QString current = m_historyDbPathEdit->text().trimmed();
        QString startDir;
        if (!current.isEmpty())
            startDir = QFileInfo(current).absolutePath();
        else if (m_recorder)
            startDir = m_recorder->effectiveOutputDir();

        QPointer<DataRecorderWindow> self(this);
        const QString chosen = QFileDialog::getOpenFileName(
            this, tr("选择 SQLite 历史数据库"), startDir, tr("SQLite 数据库 (*.db *.sqlite *.sqlite3);;所有文件 (*)"));
        if (!self || chosen.isEmpty())
            return;
        m_historyDbCustom = (chosen != m_lastSyncedDbPath);
        m_historyDbPathEdit->setText(chosen);
        refreshSessions(false);
    }

    void refreshSessions(bool silentWhenMissing)
    {
        const QString dbPath = m_historyDbPathEdit->text().trimmed();
        if (dbPath.isEmpty()) {
            clearHistorySessionUi();
            if (!silentWhenMissing) {
                FluentQt::InfoBar::warning(tr("未指定历史库"), tr("请先选择或输入 SQLite 历史数据库路径"),
                                           Qt::Horizontal, true, 3000, FluentQt::InfoBarPosition::TopRight, this);
            }
            return;
        }

        if (isLiveRecorderDb(dbPath))
            m_recorder->flush();

        if (!QFileInfo::exists(dbPath)) {
            clearHistorySessionUi();
            if (!silentWhenMissing) {
                FluentQt::InfoBar::info(tr("历史库尚未创建"), tr("未找到数据库文件：%1").arg(dbPath),
                                        Qt::Horizontal, true, 3500, FluentQt::InfoBarPosition::TopRight, this);
            }
            return;
        }

        QString error;
        const HistorySessionList sessions = HistoryStore::listSessions(dbPath, &error);
        if (!error.isEmpty()) {
            clearHistorySessionUi();
            FluentQt::InfoBar::error(tr("读取历史会话失败"), error, Qt::Horizontal, true, 4000,
                                     FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        m_historyLoadedOnce = true;
        m_historyDirty = false;
        m_lastLoadedDbPath = normalizedDbPath(dbPath);
        const qint64 prevSessionId = currentSessionId();
        m_sessions = sessions;

        {
            const QSignalBlocker blocker(m_historySessionCombo);
            m_historySessionCombo->clear();
            int restoreIdx = -1;
            for (int i = 0; i < m_sessions.size(); ++i) {
                const auto &s = m_sessions.at(i);
                const QString label = tr("#%1 · %2 · %3 条样本")
                                          .arg(s.id)
                                          .arg(formatDateTimeSec(s.startedAtMs))
                                          .arg(s.sampleCount);
                m_historySessionCombo->addItem(label, QIcon(), QVariant::fromValue<qint64>(s.id));
                if (prevSessionId > 0 && s.id == prevSessionId)
                    restoreIdx = i;
            }
            if (!m_sessions.isEmpty())
                m_historySessionCombo->setCurrentIndex(restoreIdx >= 0 ? restoreIdx : 0);
        }

        loadPointsForCurrentSession();
    }

    void clearHistorySessionUi()
    {
        m_sessions.clear();
        {
            const QSignalBlocker blocker(m_historySessionCombo);
            m_historySessionCombo->clear();
        }
        m_historyPointsList->clear();
        m_historyStatsTable->setRowCount(0);
        m_historyRowsTable->setRowCount(0);
        if (m_trendPlot)
            m_trendPlot->setSeriesData({});
        if (m_historyCursorLabel)
            m_historyCursorLabel->setText(tr("点击或拖动曲线查看任意时刻数值"));
    }

    qint64 currentSessionId() const
    {
        if (!m_historySessionCombo || m_historySessionCombo->currentIndex() < 0)
            return -1;
        bool ok = false;
        const qint64 id = m_historySessionCombo->currentData().toLongLong(&ok);
        return ok ? id : -1;
    }

    const HistorySessionItem *currentSessionInfo() const
    {
        const qint64 id = currentSessionId();
        if (id < 0)
            return nullptr;
        for (const auto &s : m_sessions) {
            if (s.id == id)
                return &s;
        }
        return nullptr;
    }

    void loadPointsForCurrentSession()
    {
        const QString dbPath = m_historyDbPathEdit->text().trimmed();
        const qint64 sessionId = currentSessionId();
        m_historyPointsList->clear();
        if (dbPath.isEmpty() || sessionId < 0)
            return;

        QString error;
        const QStringList points = HistoryStore::listSessionPoints(dbPath, sessionId, &error);
        if (!error.isEmpty()) {
            FluentQt::InfoBar::error(tr("读取会话数据点失败"), error, Qt::Horizontal, true, 4000,
                                     FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        for (int i = 0; i < points.size(); ++i) {
            auto *item = new QListWidgetItem(points.at(i), m_historyPointsList);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            item->setCheckState(i < kDefaultHistoryCheckedPoints ? Qt::Checked : Qt::Unchecked);
        }
    }

    QStringList selectedHistoryPoints() const
    {
        QStringList selected;
        if (!m_historyPointsList)
            return selected;
        for (int i = 0; i < m_historyPointsList->count(); ++i) {
            const auto *item = m_historyPointsList->item(i);
            if (item && item->checkState() == Qt::Checked)
                selected.append(item->text());
        }
        return selected;
    }

    void setAllHistoryPointsChecked(bool checked)
    {
        if (!m_historyPointsList)
            return;
        for (int i = 0; i < m_historyPointsList->count(); ++i) {
            if (auto *item = m_historyPointsList->item(i))
                item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
        }
    }

    QPair<qint64, qint64> resolveQueryTimeRange(const QString &dbPath, qint64 sessionId) const
    {
        QString boundsError;
        const auto bounds = HistoryStore::sessionTimeBounds(dbPath, sessionId, &boundsError);
        qint64 startMs = bounds.first;
        qint64 endMs = bounds.second;

        if (startMs <= 0 || endMs < startMs) {
            if (const auto *session = currentSessionInfo()) {
                if (startMs <= 0)
                    startMs = session->startedAtMs;
                if (endMs < startMs)
                    endMs = session->endedAtMs > 0 ? session->endedAtMs : QDateTime::currentMSecsSinceEpoch();
            }
        }
        if (endMs <= 0)
            endMs = QDateTime::currentMSecsSinceEpoch();
        if (startMs < 0)
            startMs = 0;
        if (endMs < startMs)
            endMs = startMs;

        const int rangeMinutes = m_historyRangeCombo ? m_historyRangeCombo->currentData().toInt() : 0;
        if (rangeMinutes > 0) {
            const qint64 windowMs = qint64(rangeMinutes) * 60LL * 1000LL;
            const qint64 fromMs = std::max(startMs, std::max<qint64>(0, endMs - windowMs));
            return {fromMs, endMs};
        }
        return {startMs, endMs};
    }

    void runHistoryQuery()
    {
        const QString dbPath = m_historyDbPathEdit->text().trimmed();
        const qint64 sessionId = currentSessionId();
        if (dbPath.isEmpty() || sessionId < 0) {
            FluentQt::InfoBar::warning(tr("无法查询"), tr("请先选择有效的历史数据库与会话"), Qt::Horizontal, true,
                                       3000, FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        const QStringList pointNames = selectedHistoryPoints();
        if (pointNames.isEmpty()) {
            FluentQt::InfoBar::warning(tr("无法查询"), tr("请至少勾选一个要查询的数据点"), Qt::Horizontal, true, 3000,
                                       FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        if (isLiveRecorderDb(dbPath))
            m_recorder->flush();

        const auto [fromMs, toMs] = resolveQueryTimeRange(dbPath, sessionId);

        QString seriesError;
        const HistorySeriesList seriesList =
            HistoryStore::querySeries(dbPath, sessionId, pointNames, fromMs, toMs, kQueryMaxBuckets, &seriesError);
        if (!seriesError.isEmpty()) {
            FluentQt::InfoBar::error(tr("历史曲线查询失败"), seriesError, Qt::Horizontal, true, 4000,
                                     FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        QString rowsError;
        const HistoryTableRowList rows =
            HistoryStore::queryTableRows(dbPath, sessionId, pointNames, fromMs, toMs, kQueryMaxRows, 0, &rowsError);
        if (!rowsError.isEmpty()) {
            FluentQt::InfoBar::error(tr("历史明细查询失败"), rowsError, Qt::Horizontal, true, 4000,
                                     FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        if (m_trendPlot)
            m_trendPlot->setSeriesData(seriesList);
        if (m_historyCursorLabel)
            m_historyCursorLabel->setText(tr("点击或拖动曲线查看任意时刻数值"));

        populateHistoryStatsTable(seriesList);
        populateHistoryRowsTable(rows);
    }

    void populateHistoryStatsTable(const HistorySeriesList &seriesList)
    {
        const QSignalBlocker blocker(m_historyStatsTable);
        m_historyStatsTable->setRowCount(int(seriesList.size()));
        for (int row = 0; row < seriesList.size(); ++row) {
            const auto &s = seriesList.at(row);
            const QStringList cells{
                s.pointName,
                s.hasNumeric ? formatNumericValue(s.minValue) : QStringLiteral("—"),
                s.hasNumeric ? formatNumericValue(s.maxValue) : QStringLiteral("—"),
                s.hasNumeric ? formatNumericValue(s.avgValue) : QStringLiteral("—"),
                QString::number(s.totalSamples),
            };
            for (int col = 0; col < cells.size(); ++col) {
                auto *item = new QTableWidgetItem(cells.at(col));
                if (col > 0)
                    item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                m_historyStatsTable->setItem(row, col, item);
            }
        }
    }

    void populateHistoryRowsTable(const HistoryTableRowList &rows)
    {
        const QSignalBlocker blocker(m_historyRowsTable);
        m_historyRowsTable->setRowCount(int(rows.size()));
        for (int row = 0; row < rows.size(); ++row) {
            const auto &r = rows.at(row);
            const QStringList cells{
                formatDateTimeMs(r.timestampMs),
                r.pointName,
                r.displayValue,
                formatQualityCell(r.quality),
            };
            for (int col = 0; col < cells.size(); ++col) {
                auto *item = new QTableWidgetItem(cells.at(col));
                if (col == 2)
                    item->setToolTip(r.displayValue);
                m_historyRowsTable->setItem(row, col, item);
            }
        }
    }

    void exportHistoryCsv()
    {
        if (m_exportInFlight) {
            FluentQt::InfoBar::info(tr("正在导出"), tr("历史 CSV 正在后台导出，请稍候"), Qt::Horizontal, true, 2000,
                                    FluentQt::InfoBarPosition::TopRight, this);
            return;
        }
        const QString dbPath = m_historyDbPathEdit->text().trimmed();
        const qint64 sessionId = currentSessionId();
        if (dbPath.isEmpty() || sessionId < 0) {
            FluentQt::InfoBar::warning(tr("无法导出"), tr("请先选择有效的历史数据库与会话"), Qt::Horizontal, true,
                                       3000, FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        const QStringList pointNames = selectedHistoryPoints();
        if (pointNames.isEmpty()) {
            FluentQt::InfoBar::warning(tr("无法导出"), tr("请至少勾选一个要导出的数据点"), Qt::Horizontal, true, 3000,
                                       FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        if (isLiveRecorderDb(dbPath))
            m_recorder->flush();

        const QString suggested = QStringLiteral("history_session_%1_%2.csv")
                                      .arg(sessionId)
                                      .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
        const QString outDir = QFileInfo(dbPath).absolutePath();
        const QString defaultPath = outDir.isEmpty() ? suggested : QDir(outDir).filePath(suggested);
        QPointer<DataRecorderWindow> self(this);
        const QString csvPath =
            QFileDialog::getSaveFileName(this, tr("导出历史数据 CSV"), defaultPath, tr("CSV 文件 (*.csv)"));
        if (!self || csvPath.isEmpty())
            return;

        const auto range = resolveQueryTimeRange(dbPath, sessionId);
        const qint64 fromMs = range.first;
        const qint64 toMs = range.second;
        m_exportInFlight = true;
        if (m_historyExportCsvBtn)
            m_historyExportCsvBtn->setEnabled(false);

        struct ExportResult
        {
            bool ok = false;
            QString error;
        };
        auto result = std::make_shared<ExportResult>();
        QThread *worker = QThread::create([result, dbPath, sessionId, pointNames, fromMs, toMs, csvPath]() {
            result->ok =
                HistoryStore::exportQueryToCsv(dbPath, sessionId, pointNames, fromMs, toMs, csvPath, &result->error);
        });
        trackExportThread(worker);
        connect(worker, &QThread::finished, this, [this, csvPath, result]() {
            onHistoryCsvExportFinished(result->ok, csvPath, result->error);
        });
        connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        worker->start();
    }

    void onHistoryCsvExportFinished(bool ok, const QString &csvPath, const QString &error)
    {
        m_exportInFlight = false;
        if (m_historyExportCsvBtn)
            m_historyExportCsvBtn->setEnabled(true);
        if (ok) {
            FluentQt::InfoBar::success(tr("导出历史数据 CSV"), tr("已保存到 %1").arg(csvPath), Qt::Horizontal, true,
                                       3500, FluentQt::InfoBarPosition::TopRight, this);
        } else {
            FluentQt::InfoBar::error(tr("导出失败"), error.isEmpty() ? tr("无法写入 CSV 文件") : error,
                                     Qt::Horizontal, true, 4000, FluentQt::InfoBarPosition::TopRight, this);
        }
    }

    QPointer<DataRecorder> m_recorder;
    QPointer<RuntimeContext> m_context;
    QTimer *m_statusTimer = nullptr;
    QList<PointRowInfo> m_pointRows;
    bool m_loadingConfig = false;
    bool m_authorizingConfig = false;
    bool m_historyLoadedOnce = false;
    bool m_historyDirty = false;
    bool m_historyDbCustom = false;
    bool m_exportInFlight = false;
    QString m_lastSyncedDbPath;
    QString m_lastLoadedDbPath;
    int m_cachedMaxRows = 50000;
    int m_cachedMaxSizeMb = 20;
    int m_cachedMaxDurationMin = 60;

    // Navigation.
    FluentQt::SegmentedWidget *m_tabNav = nullptr;
    QStackedWidget *m_tabStack = nullptr;

    // Tab 0 widgets.
    FluentQt::InfoBadge *m_statusBadge = nullptr;
    FluentQt::StrongBodyLabel *m_statusLabel = nullptr;
    FluentQt::CaptionLabel *m_pathCaption = nullptr;
    FluentQt::PrimaryPushButton *m_toggleButton = nullptr;
    FluentQt::PushButton *m_openDirButton = nullptr;

    FluentQt::ComboBox *m_modeCombo = nullptr;
    FluentQt::BodyLabel *m_intervalLabel = nullptr;
    FluentQt::SpinBox *m_intervalSpin = nullptr;
    FluentQt::BodyLabel *m_deadbandLabel = nullptr;
    FluentQt::DoubleSpinBox *m_deadbandSpin = nullptr;
    FluentQt::BodyLabel *m_conditionLabel = nullptr;
    FluentQt::LineEdit *m_conditionEdit = nullptr;
    FluentQt::CheckBox *m_sqliteCheck = nullptr;
    FluentQt::CheckBox *m_csvCheck = nullptr;
    FluentQt::LineEdit *m_dirEdit = nullptr;
    FluentQt::PushButton *m_browseDirButton = nullptr;
    FluentQt::LineEdit *m_prefixEdit = nullptr;
    FluentQt::ComboBox *m_rotationCombo = nullptr;
    FluentQt::SpinBox *m_rotationValueSpin = nullptr;

    FluentQt::CheckBox *m_allPointsCheck = nullptr;
    FluentQt::LineEdit *m_pointSearch = nullptr;
    FluentQt::PushButton *m_selectAllPointsBtn = nullptr;
    FluentQt::PushButton *m_clearPointsBtn = nullptr;
    FluentQt::TableWidget *m_pointsTable = nullptr;

    // Tab 1 widgets.
    FluentQt::LineEdit *m_historyDbPathEdit = nullptr;
    FluentQt::PushButton *m_historyBrowseDbBtn = nullptr;
    FluentQt::PushButton *m_historyRefreshBtn = nullptr;
    FluentQt::ComboBox *m_historySessionCombo = nullptr;
    FluentQt::ComboBox *m_historyRangeCombo = nullptr;
    FluentQt::PrimaryPushButton *m_historyQueryBtn = nullptr;
    FluentQt::PushButton *m_historyExportCsvBtn = nullptr;
    FluentQt::ListWidget *m_historyPointsList = nullptr;
    FluentQt::CaptionLabel *m_historyCursorLabel = nullptr;
    FluentQt::ComboBox *m_historyYAxisCombo = nullptr;
    HistoryTrendPlot *m_trendPlot = nullptr;
    FluentQt::SegmentedWidget *m_historyBottomTabs = nullptr;
    QStackedWidget *m_historyBottomStack = nullptr;
    FluentQt::TableWidget *m_historyStatsTable = nullptr;
    FluentQt::TableWidget *m_historyRowsTable = nullptr;

    HistorySessionList m_sessions;
};

void openDataRecorderDialog(const QJsonObject &logic, DataRecorder *recorder, QWidget *parent, int initialTab,
                            RuntimeContext *context)
{
    if (!recorder)
        return;
    if (!context)
        context = qobject_cast<RuntimeContext *>(recorder->parent());

    auto &dialogs = openDialogs();
    if (QWidget *existing = dialogs.value(recorder)) {
        auto *win = static_cast<DataRecorderWindow *>(existing);
        win->setRuntimeContext(context);
        win->setCurrentTab(initialTab);
        if (existing->isMinimized())
            existing->showNormal();
        existing->show();
        existing->raise();
        existing->activateWindow();
        return;
    }

    QWidget *host = visibleWindow(parent);
    auto *window = new DataRecorderWindow(logic, recorder, host, initialTab, context);
    dialogs.insert(recorder, window);
    QObject::connect(window, &QObject::destroyed, [recorder, window]() {
        auto &map = openDialogs();
        if (map.value(recorder) == window)
            map.remove(recorder);
    });
    window->show();
    window->raise();
    window->activateWindow();
}

void setDataRecorderStackedAxisMode(QWidget *window, bool stacked)
{
    if (auto *win = dynamic_cast<DataRecorderWindow *>(window)) {
        win->setStackedAxisMode(stacked);
        return;
    }
    if (auto *plot = dynamic_cast<HistoryTrendPlot *>(window)) {
        plot->setStackedAxisMode(stacked);
    }
}

bool isDataRecorderStackedAxisMode(const QWidget *window)
{
    if (const auto *win = dynamic_cast<const DataRecorderWindow *>(window))
        return win->isStackedAxisMode();
    if (const auto *plot = dynamic_cast<const HistoryTrendPlot *>(window))
        return plot->isStackedAxisMode();
    return false;
}

} // namespace fhmi

#include "data_recorder_view.moc"
