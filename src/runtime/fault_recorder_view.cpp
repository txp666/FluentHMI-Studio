#include "runtime/fault_recorder_view.h"

#include "core/expression.h"
#include "core/project_logic.h"
#include "runtime/audit_store.h"
#include "runtime/fault_recorder.h"
#include "runtime/history_store.h"
#include "runtime/runtime_context.h"
#include "runtime/ui_helpers.h"
#include "runtime/vision_stream.h"
#include "runtime/widgets/chart_viewport.h"
#include "runtime/widgets/display_widgets.h"
#include "runtime/widgets/vision_widget.h"

#include <FluentQtWidgets/Color.h>
#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/Dialogs/Dialog.h>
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
#include <FluentQtWidgets/Widgets/Slider.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <FluentQtWidgets/Window/FluentTitleBar.h>
#include <FluentQtWidgets/Window/FluentWindow.h>

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QCloseEvent>
#include <QtGui/QFontMetricsF>
#include <QtGui/QGuiApplication>
#include <QtGui/QHideEvent>
#include <QtGui/QIcon>
#include <QtGui/QImage>
#include <QtGui/QKeySequence>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPixmap>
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
#include <optional>
#include <utility>

namespace fhmi {
namespace {

constexpr int kStatusRefreshIntervalMs = 400;
constexpr int kPlaybackTimerIntervalMs = 40;
constexpr int kDefaultCheckedWaveformPoints = 4;
constexpr int kQueryMaxBuckets = 1600;
constexpr int kSliderTicksPerSecond = 100; // 10 ms slider resolution
constexpr int kMaxAnnotatedKeyframeCacheEntries = 24;

QHash<FaultRecorder *, QPointer<QWidget>> &openDialogs()
{
    static QHash<FaultRecorder *, QPointer<QWidget>> dialogs;
    return dialogs;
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
    if (epochMs <= 0) {
        return QStringLiteral("—");
    }
    return QDateTime::fromMSecsSinceEpoch(epochMs).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QString formatTimeMs(qint64 epochMs)
{
    if (epochMs <= 0) {
        return QStringLiteral("—");
    }
    return QDateTime::fromMSecsSinceEpoch(epochMs).toString(QStringLiteral("HH:mm:ss.zzz"));
}

QString formatDeltaSec(qreal deltaSec, int decimals = 2)
{
    if (!std::isfinite(deltaSec)) {
        return QStringLiteral("—");
    }
    if (std::abs(deltaSec) < 0.0005) {
        deltaSec = 0.0;
    }
    const QString sign = deltaSec > 0.0 ? QStringLiteral("+") : QString();
    return QStringLiteral("%1%2s").arg(sign, QString::number(deltaSec, 'f', decimals));
}

QString formatNumericValue(double value)
{
    if (!std::isfinite(value)) {
        return QStringLiteral("—");
    }
    return QString::number(value, 'g', 6);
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
    if (!table || !table->selectionModel()) {
        return;
    }

    QList<int> rows;
    const auto selectedRows = table->selectionModel()->selectedRows();
    if (!selectedRows.isEmpty()) {
        rows.reserve(selectedRows.size());
        for (const QModelIndex &idx : selectedRows) {
            rows.append(idx.row());
        }
    } else {
        const auto selectedIndexes = table->selectionModel()->selectedIndexes();
        QSet<int> uniqueRows;
        for (const QModelIndex &idx : selectedIndexes) {
            uniqueRows.insert(idx.row());
        }
        rows = QList<int>(uniqueRows.cbegin(), uniqueRows.cend());
    }
    if (rows.isEmpty() && table->currentRow() >= 0) {
        rows.append(table->currentRow());
    }
    if (rows.isEmpty()) {
        return;
    }

    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());

    QStringList lines;
    lines.reserve(rows.size());
    const int cols = table->columnCount();
    for (int row : rows) {
        if (table->isRowHidden(row)) {
            continue;
        }
        QStringList cells;
        cells.reserve(cols);
        for (int col = 0; col < cols; ++col) {
            const auto *item = table->item(row, col);
            cells.append(sanitizeTsvCell(item ? item->text() : QString()));
        }
        lines.append(cells.join(QLatin1Char('\t')));
    }
    if (lines.isEmpty()) {
        return;
    }
    if (QClipboard *clipboard = QApplication::clipboard()) {
        clipboard->setText(lines.join(QLatin1Char('\n')));
    }
}

std::optional<double> sampleValueAtMs(const HistoryPointSeries &series, qint64 targetMs)
{
    if (!series.hasNumeric || series.points.isEmpty()) {
        return std::nullopt;
    }
    const auto it = std::lower_bound(
        series.points.cbegin(), series.points.cend(), targetMs,
        [](const QPair<qint64, double> &sample, qint64 ts) { return sample.first < ts; });
    if (it == series.points.cbegin()) {
        return it->second;
    }
    if (it == series.points.cend()) {
        return (it - 1)->second;
    }
    const auto prev = it - 1;
    return (targetMs - prev->first <= it->first - targetMs) ? prev->second : it->second;
}

QColor faultStackedWithAlpha(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}

QColor faultStackedPanelColor()
{
    return isDarkTheme() ? QColor(32, 32, 32) : QColor(255, 255, 255);
}

QColor faultStackedPlotColor()
{
    return isDarkTheme() ? QColor(18, 18, 18) : QColor(248, 250, 252);
}

QColor faultStackedTextColor()
{
    return isDarkTheme() ? QColor(243, 243, 243, 190) : QColor(31, 31, 31, 170);
}

QColor faultStackedGridColor()
{
    return isDarkTheme() ? QColor(255, 255, 255, 24) : QColor(0, 0, 0, 20);
}

QColor faultStackedTickTextColor()
{
    return isDarkTheme() ? QColor(0xE6, 0xE6, 0xE6) : QColor(0x2B, 0x2B, 0x2B);
}

qreal faultStackedNiceTickStep(qreal span, int count)
{
    const qreal raw = span / std::max(1, count);
    if (!std::isfinite(raw) || raw <= 1.0e-12) {
        return 0.0;
    }
    const qreal magnitude = std::pow(10.0, std::floor(std::log10(raw)));
    if (!std::isfinite(magnitude) || magnitude <= 0.0) {
        return 0.0;
    }
    const qreal fraction = raw / magnitude;
    const qreal nice = fraction < 1.4142 ? 1.0 : fraction < 3.1623 ? 2.0 : fraction < 7.0711 ? 5.0 : 10.0;
    const qreal step = nice * magnitude;
    return std::isfinite(step) && step > 0.0 ? step : 0.0;
}

QVector<qreal> faultStackedTickValues(qreal minimum, qreal maximum, qreal step)
{
    QVector<qreal> values;
    if (!std::isfinite(minimum) || !std::isfinite(maximum) || maximum < minimum) {
        return values;
    }
    const double span = double(maximum) - double(minimum);
    if (!std::isfinite(span)) {
        return {minimum, maximum};
    }
    if (!std::isfinite(step) || step <= 0.0) {
        return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
    }
    if (double(minimum) + double(step) == double(minimum) || double(maximum) - double(step) == double(maximum)) {
        return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
    }
    constexpr int kMaxTicks = 12;
    constexpr double kSlack = 1.0e-9;
    double effectiveStep = double(step);
    if (span / effectiveStep > double(kMaxTicks)) {
        const double recomputed = faultStackedNiceTickStep(span, kMaxTicks - 2);
        if (!std::isfinite(recomputed) || recomputed <= 0.0 ||
            double(minimum) + recomputed == double(minimum)) {
            return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
        }
        effectiveStep = recomputed;
    }
    const double firstIdx = std::ceil(double(minimum) / effectiveStep - kSlack);
    if (!std::isfinite(firstIdx)) {
        return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
    }
    const double startVal = firstIdx * effectiveStep;
    if (!std::isfinite(startVal)) {
        return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
    }
    for (int i = 0; i <= kMaxTicks; ++i) {
        const double raw = startVal + double(i) * effectiveStep;
        if (!std::isfinite(raw) || raw > double(maximum) + effectiveStep * kSlack) {
            break;
        }
        if (raw < double(minimum) - effectiveStep * kSlack) {
            continue;
        }
        const qreal value = std::abs(raw) < effectiveStep * kSlack ? 0.0 : qreal(raw);
        if (!values.isEmpty() && !(value > values.last())) {
            break;
        }
        values.append(value);
    }
    if (values.isEmpty()) {
        return maximum > minimum ? QVector<qreal>{minimum, maximum} : QVector<qreal>{minimum};
    }
    return values;
}

QString faultStackedTickText(qreal value, qreal step)
{
    if (!std::isfinite(value)) {
        return QStringLiteral("--");
    }
    const qreal absVal = std::abs(value);
    if (absVal > 0.0 && (absVal >= 1.0e6 || absVal < 1.0e-4)) {
        return QString::number(value, 'g', 4);
    }
    const qreal absStep = std::abs(step);
    int precision = 2;
    if (!std::isfinite(absStep) || absStep <= 1.0e-12) {
        precision = 4;
    } else if (absStep >= 2.0) {
        precision = 0;
    } else if (absStep >= 1.0) {
        precision = 1;
    } else {
        precision = std::clamp(int(std::ceil(-std::log10(absStep))) + 1, 0, 6);
    }
    QString text = QString::number(value, 'f', precision);
    while (text.contains(QLatin1Char('.')) && text.endsWith(QLatin1Char('0'))) {
        text.chop(1);
    }
    if (text.endsWith(QLatin1Char('.'))) {
        text.chop(1);
    }
    return text == QLatin1String("-0") ? QStringLiteral("0") : text;
}

void computeFaultStackedLaneYRange(double low, double high, qreal *outMin, qreal *outMax)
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
    if (low >= 0.0) {
        yLow = std::max(0.0, yLow);
    } else if (high <= 0.0) {
        yHigh = std::min(0.0, yHigh);
    }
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

class VisionKeyframeCanvas final : public QWidget
{
  public:
    explicit VisionKeyframeCanvas(QWidget *parent = nullptr) : QWidget(parent)
    {
        setMinimumSize(220, 140);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setImage(const QImage &image)
    {
        m_image = image;
        update();
    }

  protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        if (bounds.width() <= 2.0 || bounds.height() <= 2.0) {
            return;
        }
        QPainterPath clip;
        clip.addRoundedRect(bounds, 6.0, 6.0);
        p.save();
        p.setClipPath(clip);
        p.fillRect(bounds, isDarkTheme() ? QColor(0x0E, 0x11, 0x17) : QColor(0x14, 0x19, 0x23));
        if (!m_image.isNull()) {
            const qreal imgAspect = qreal(m_image.width()) / std::max<qreal>(1.0, qreal(m_image.height()));
            const qreal vpAspect = bounds.width() / std::max<qreal>(1.0, bounds.height());
            qreal drawW = bounds.width();
            qreal drawH = bounds.height();
            if (imgAspect > vpAspect) {
                drawH = bounds.width() / imgAspect;
            } else {
                drawW = bounds.height() * imgAspect;
            }
            const QRectF target(bounds.left() + (bounds.width() - drawW) * 0.5,
                                bounds.top() + (bounds.height() - drawH) * 0.5, drawW, drawH);
            p.drawImage(target, m_image);
        }
        p.restore();
        p.setPen(QPen(isDarkTheme() ? QColor(255, 255, 255, 28) : QColor(0, 0, 0, 28), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(bounds, 6.0, 6.0);
    }

  private:
    QImage m_image;
};

class VisionThumbButton final : public QPushButton
{
  public:
    VisionThumbButton(const QImage &thumb, const QString &label, QWidget *parent = nullptr)
        : QPushButton(label, parent), m_thumb(thumb)
    {
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
        setFixedHeight(38);
    }

    QSize sizeHint() const override
    {
        QFont f = font();
        f.setPointSizeF(std::max<qreal>(8.5, f.pointSizeF()));
        f.setBold(true);
        const int textW = QFontMetrics(f).horizontalAdvance(text());
        return QSize(8 + 42 + 7 + textW + 10, 38);
    }

  protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);

        const QRectF bounds = QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75);
        const bool dark = isDarkTheme();
        const bool checked = isChecked();
        const bool hovered = underMouse();
        const QColor accent = accentColor();

        QColor bg;
        QColor border;
        QColor fg;
        if (checked) {
            bg = accent;
            border = accent.darker(112);
            fg = Qt::white;
        } else if (hovered) {
            bg = dark ? QColor(255, 255, 255, 18) : QColor(0, 0, 0, 10);
            border = dark ? QColor(255, 255, 255, 42) : QColor(0, 0, 0, 36);
            fg = dark ? QColor(0xF3, 0xF3, 0xF3) : QColor(0x1F, 0x1F, 0x1F);
        } else {
            bg = dark ? QColor(255, 255, 255, 10) : QColor(255, 255, 255);
            border = dark ? QColor(255, 255, 255, 26) : QColor(0, 0, 0, 26);
            fg = dark ? QColor(0xF3, 0xF3, 0xF3) : QColor(0x1F, 0x1F, 0x1F);
        }

        p.setPen(QPen(border, 1.0));
        p.setBrush(bg);
        p.drawRoundedRect(bounds, 6.0, 6.0);

        const QRectF thumbRect(bounds.left() + 6.0, bounds.center().y() - 13.0, 42.0, 26.0);
        QPainterPath thumbClip;
        thumbClip.addRoundedRect(thumbRect, 3.0, 3.0);
        p.save();
        p.setClipPath(thumbClip);
        p.fillRect(thumbRect, QColor(0x14, 0x19, 0x23));
        if (!m_thumb.isNull()) {
            p.drawImage(thumbRect, m_thumb);
        }
        p.restore();
        p.setPen(QPen(checked ? QColor(255, 255, 255, 160) : QColor(0, 0, 0, 40), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(thumbRect, 3.0, 3.0);

        QFont f = font();
        f.setPointSizeF(std::max<qreal>(8.5, f.pointSizeF()));
        f.setBold(checked);
        p.setFont(f);
        p.setPen(fg);
        const QRectF textRect(thumbRect.right() + 7.0, bounds.top(),
                              std::max<qreal>(0.0, bounds.right() - thumbRect.right() - 13.0), bounds.height());
        p.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, text());
    }

  private:
    QImage m_thumb;
};

} // namespace

// Waveform viewport anchored at t = 0.0s (fault trigger), with a red dashed fault anchor line
// and an interactive accent playhead synced with the timeline slider & event table.
class FaultWaveformPlot final : public ChartViewport
{
    Q_OBJECT
    Q_PROPERTY(bool stackedAxisMode READ isStackedAxisMode WRITE setStackedAxisMode)

  public:
    explicit FaultWaveformPlot(QWidget *parent = nullptr) : ChartViewport(parent)
    {
        setObjectName(QStringLiteral("faultWaveformPlot"));
        setAutoScroll(false);
        setAutoYRange(false);
        setGridVisible(true);
        setFillVisible(false);
        setPointsVisible(false);
        setCrosshairVisible(true);
        setLegendVisible(true);
        setValueTagsVisible(false);
        setMinimumHeight(210);

        setXAxisValueFormatter([this](qreal x) { return formatRelativeXAxisTick(x); });
        setCrosshairXValueFormatter([this](qreal x) {
            if (m_triggerAtMs <= 0) {
                return formatDeltaSec(x, 2);
            }
            const qint64 tsMs = m_triggerAtMs + qRound64(x * 1000.0);
            return QStringLiteral("%1 (%2)").arg(formatDeltaSec(x, 2), formatTimeMs(tsMs));
        });

        connect(this, &RealtimePlotWidget::rangeChanged, this, [this]() {
            if (m_fitting) {
                return;
            }
            if (autoScroll() || autoYRange()) {
                fitToData();
            }
        });
        connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
                [this](FluentQt::Theme) { updateSeriesColors(); });

        clearSeries();
        setXRange(-10.0, 10.0);
        setYRange(-1.0, 1.0);
    }

    Q_INVOKABLE void setStackedAxisMode(bool stacked)
    {
        if (m_stackedAxisMode == stacked) {
            return;
        }
        m_stackedAxisMode = stacked;
        setLegendVisible(!stacked);
        m_stackedLeftDown = false;
        m_stackedDraggingPan = false;
        m_stackedDraggingPlayhead = false;
        update();
    }

    Q_INVOKABLE bool isStackedAxisMode() const { return m_stackedAxisMode; }

    bool isPointSeriesVisible(const QString &pointName) const
    {
        for (int i = 0; i < m_seriesData.size(); ++i) {
            if (m_seriesData.at(i).pointName == pointName) {
                return isSeriesVisible(i);
            }
        }
        return true;
    }

    void setFaultData(qint64 triggerAtMs, qint64 windowStartMs, qint64 windowEndMs,
                      const QList<HistoryPointSeries> &seriesList)
    {
        hideCursor();
        clearSeries();
        m_seriesData.clear();
        m_triggerAtMs = triggerAtMs;
        m_windowStartSec = (triggerAtMs > 0 && windowStartMs > 0) ? qreal(windowStartMs - triggerAtMs) / 1000.0 : -1.0;
        m_windowEndSec = (triggerAtMs > 0 && windowEndMs > 0) ? qreal(windowEndMs - triggerAtMs) / 1000.0 : 1.0;
        if (m_windowEndSec <= m_windowStartSec) {
            m_windowStartSec = std::min<qreal>(m_windowStartSec, -0.5);
            m_windowEndSec = std::max<qreal>(m_windowEndSec, 0.5);
        }

        int maxCount = 0;
        for (const HistoryPointSeries &series : seriesList) {
            if (!series.hasNumeric || series.points.isEmpty()) {
                continue;
            }
            m_seriesData.append(series);
            maxCount = std::max(maxCount, int(series.points.size()));
        }

        if (m_seriesData.isEmpty()) {
            setPointsVisible(false);
            m_fitting = true;
            setXRange(m_windowStartSec, m_windowEndSec);
            setYRange(-1.0, 1.0);
            m_fitting = false;
            update();
            return;
        }

        setCapacity(std::max(2, maxCount + 16));
        setPointsVisible(maxCount <= 2);

        {
            const QSignalBlocker blocker(this);
            for (int i = 0; i < m_seriesData.size(); ++i) {
                const HistoryPointSeries &series = m_seriesData.at(i);
                const int idx = addSeries(series.pointName, chartSeriesColor(i));
                for (const auto &pt : series.points) {
                    if (!std::isfinite(pt.second)) {
                        continue;
                    }
                    const qreal x = qreal(pt.first - m_triggerAtMs) / 1000.0;
                    appendPoint(idx, x, qreal(pt.second));
                }
            }
        }

        fitToData();
    }

    void setPlayheadSec(qreal sec)
    {
        m_playheadSec = sec;
        m_hasPlayhead = true;
        update();
    }

    void clearPlayhead()
    {
        m_hasPlayhead = false;
        update();
    }

    void fitToData()
    {
        qreal xMin = m_windowStartSec;
        qreal xMax = m_windowEndSec;
        qreal yMin = std::numeric_limits<qreal>::max();
        qreal yMax = std::numeric_limits<qreal>::lowest();
        bool hasAny = false;

        for (int i = 0; i < m_seriesData.size(); ++i) {
            if (!isSeriesVisible(i)) {
                continue;
            }
            for (const auto &pt : m_seriesData.at(i).points) {
                if (!std::isfinite(pt.second)) {
                    continue;
                }
                const qreal x = qreal(pt.first - m_triggerAtMs) / 1000.0;
                xMin = std::min(xMin, x);
                xMax = std::max(xMax, x);
                yMin = std::min(yMin, qreal(pt.second));
                yMax = std::max(yMax, qreal(pt.second));
                hasAny = true;
            }
        }

        if (!hasAny) {
            yMin = -1.0;
            yMax = 1.0;
        } else {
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

        if (xMax - xMin < 0.05) {
            xMin -= 0.5;
            xMax += 0.5;
        }

        m_fitting = true;
        setXRange(xMin, xMax);
        setYRange(yMin, yMax);
        m_fitting = false;
        update();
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
            if (onStackedPlayhead(pos)) {
                m_stackedDraggingPlayhead = true;
                m_stackedLeftDown = false;
                m_stackedDraggingPan = false;
                event->accept();
                return;
            }
            if (plotArea().contains(pos)) {
                m_stackedLeftDown = true;
                m_stackedDraggingPan = false;
                m_stackedDraggingPlayhead = false;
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
            m_stackedDraggingPlayhead = false;
            m_stackedLeftDown = false;
            m_stackedDraggingPan = false;
        }
        if (m_stackedDraggingPlayhead) {
            placeStackedPlayhead(pos.x());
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
            if (onStackedPlayhead(pos)) {
                setCursor(Qt::SizeHorCursor);
            } else {
                unsetCursor();
            }
        }
        ChartViewport::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (!m_stackedAxisMode) {
            ChartViewport::mouseReleaseEvent(event);
            return;
        }
        if (event->button() == Qt::LeftButton && (m_stackedDraggingPlayhead || m_stackedLeftDown)) {
            const bool click = m_stackedLeftDown && !m_stackedDraggingPan && !m_stackedDraggingPlayhead &&
                               plotArea().contains(event->position());
            m_stackedDraggingPlayhead = false;
            m_stackedLeftDown = false;
            m_stackedDraggingPan = false;
            if (click) {
                placeStackedPlayhead(event->position().x());
            }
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
            m_stackedDraggingPlayhead = false;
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
            if (plot.width() <= 2.0 || plot.height() <= 2.0) {
                return;
            }
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            paintFaultAnchorAndPlayhead(painter, plot);
            return;
        }

        paintStacked();
    }

  private:
    QString formatRelativeXAxisTick(qreal x) const
    {
        const qreal span = std::abs(xMaximum() - xMinimum());
        const int decimals = span < 0.1 ? 3 : (span < 1.0 ? 2 : 1);
        return formatDeltaSec(x, decimals);
    }

    bool onStackedPlayhead(const QPointF &pos) const
    {
        const QRectF plot = plotArea();
        return m_hasPlayhead && plot.contains(pos) && std::abs(pos.x() - toPixelX(m_playheadSec, plot)) <= 4.0;
    }

    void placeStackedPlayhead(qreal pixelX)
    {
        const QRectF plot = plotArea();
        const qreal clamped = std::clamp(pixelX, plot.left(), plot.right());
        const qreal xSec =
            xMinimum() + (clamped - plot.left()) / std::max<qreal>(1.0, plot.width()) * (xMaximum() - xMinimum());
        if (cursorMoved) {
            cursorMoved(xSec);
        } else {
            setPlayheadSec(xSec);
        }
    }
    void paintFaultAnchorAndPlayhead(QPainter &painter, const QRectF &plot) const
    {
        painter.save();
        painter.setClipRect(plot.adjusted(1.0, 1.0, -1.0, -1.0));

        // 1. Red dashed Fault Anchor line at x = 0.0s with pill tag "0.0s 故障".
        if (0.0 >= xMinimum() && 0.0 <= xMaximum()) {
            const qreal zeroX = toPixelX(0.0, plot);
            const QColor faultColor = isDarkTheme() ? QColor(0xFF, 0x6B, 0x6B) : QColor(0xD1, 0x34, 0x38);
            QPen faultPen(faultColor, 1.5, Qt::DashLine);
            painter.setPen(faultPen);
            painter.drawLine(QPointF(zeroX, plot.top()), QPointF(zeroX, plot.bottom()));

            const QString tag = tr("0.0s 故障");
            QFont badgeFont = font();
            badgeFont.setPointSizeF(std::max<qreal>(8.0, badgeFont.pointSizeF() - 1.5));
            badgeFont.setBold(true);
            painter.setFont(badgeFont);
            const QFontMetricsF fm(badgeFont);
            const qreal pillW = fm.horizontalAdvance(tag) + 12.0;
            const qreal pillH = fm.height() + 4.0;
            qreal pillX = zeroX - pillW * 0.5;
            pillX = std::clamp(pillX, plot.left() + 4.0, std::max(plot.left() + 4.0, plot.right() - pillW - 4.0));
            const QRectF pillRect(pillX, plot.bottom() - pillH - 6.0, pillW, pillH);

            painter.setPen(Qt::NoPen);
            painter.setBrush(faultColor);
            painter.drawRoundedRect(pillRect, pillH * 0.5, pillH * 0.5);
            painter.setPen(Qt::white);
            painter.drawText(pillRect, Qt::AlignCenter, tag);
        }

        // 2. Accent vertical Playhead line at m_playheadSec.
        if (m_hasPlayhead && m_playheadSec >= xMinimum() && m_playheadSec <= xMaximum()) {
            const qreal playX = toPixelX(m_playheadSec, plot);
            const QColor headColor = accentColor();
            painter.setPen(QPen(headColor, 2.0, Qt::SolidLine));
            painter.drawLine(QPointF(playX, plot.top()), QPointF(playX, plot.bottom()));

            // Small top triangle indicator on playhead.
            QPolygonF marker;
            marker << QPointF(playX - 5.0, plot.top() + 1.0) << QPointF(playX + 5.0, plot.top() + 1.0)
                   << QPointF(playX, plot.top() + 8.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(headColor);
            painter.drawPolygon(marker);
        }
        painter.restore();
    }

    void paintStacked()
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        const QRectF outer = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(faultStackedPanelColor());
        painter.drawRoundedRect(outer, 8, 8);

        const QRectF plot = plotArea();
        if (plot.width() <= 2.0 || plot.height() <= 2.0) {
            return;
        }

        const qreal xMin = xMinimum();
        const qreal xMax = xMaximum();
        const qreal xStep = faultStackedNiceTickStep(xMax - xMin, 6);
        const QVector<qreal> xTicks = faultStackedTickValues(xMin, xMax, xStep);

        QList<int> visibleSeries;
        for (int i = 0; i < m_seriesData.size(); ++i) {
            if (isSeriesVisible(i)) {
                visibleSeries.append(i);
            }
        }

        const QFontMetricsF metrics(font());
        painter.setFont(font());

        if (visibleSeries.isEmpty()) {
            painter.setBrush(faultStackedPlotColor());
            painter.setPen(QPen(faultStackedGridColor(), 1.0));
            painter.drawRect(plot);
            painter.setPen(QPen(faultStackedWithAlpha(faultStackedTextColor(), 55), 1.2, Qt::DashLine, Qt::RoundCap));
            painter.drawLine(QPointF(plot.left() + 8.0, plot.center().y()),
                             QPointF(plot.right() - 8.0, plot.center().y()));
        } else {
            const int laneCount = int(visibleSeries.size());
            qreal gap = laneCount > 1 ? 6.0 : 0.0;
            if (laneCount > 1 && plot.height() - gap * (laneCount - 1) < laneCount * 14.0) {
                gap = std::max<qreal>(0.0, (plot.height() - laneCount * 10.0) / (laneCount - 1));
            }
            const qreal laneH = std::max<qreal>(4.0, (plot.height() - gap * (laneCount - 1)) / laneCount);

            QFont laneFont = font();
            laneFont.setPointSizeF(std::max<qreal>(7.5, laneFont.pointSizeF() - 1.0));
            const QFontMetricsF laneFm(laneFont);
            const qreal xRange = std::max<qreal>(1.0e-9, xMax - xMin);
            const QColor tickTextColor = faultStackedTickTextColor();

            for (int lane = 0; lane < laneCount; ++lane) {
                const int sIdx = visibleSeries.at(lane);
                const HistoryPointSeries &series = m_seriesData.at(sIdx);
                const QRectF laneRect(plot.left(), plot.top() + lane * (laneH + gap), plot.width(), laneH);
                const QColor color = chartSeriesColor(sIdx);
                const bool tightLane = laneH < 36.0;

                painter.setBrush(faultStackedPlotColor());
                painter.setPen(QPen(faultStackedGridColor(), 1.0));
                painter.drawRect(laneRect);

                double low = std::numeric_limits<double>::max();
                double high = std::numeric_limits<double>::lowest();
                double allLow = std::numeric_limits<double>::max();
                double allHigh = std::numeric_limits<double>::lowest();
                std::optional<double> latestVal;
                for (const auto &pt : series.points) {
                    if (!std::isfinite(pt.second)) {
                        continue;
                    }
                    allLow = std::min(allLow, pt.second);
                    allHigh = std::max(allHigh, pt.second);
                    latestVal = pt.second;
                    const qreal x = qreal(pt.first - m_triggerAtMs) / 1000.0;
                    if (x >= xMin && x <= xMax) {
                        low = std::min(low, pt.second);
                        high = std::max(high, pt.second);
                    }
                }
                qreal laneYMin = -1.0;
                qreal laneYMax = 1.0;
                const bool hasData = (low <= high) || (allLow <= allHigh);
                if (low <= high) {
                    computeFaultStackedLaneYRange(low, high, &laneYMin, &laneYMax);
                } else if (allLow <= allHigh) {
                    computeFaultStackedLaneYRange(allLow, allHigh, &laneYMin, &laneYMax);
                }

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
                    yStep = faultStackedNiceTickStep(laneYMax - laneYMin, ySteps);
                    yTicks = faultStackedTickValues(laneYMin, laneYMax, yStep);
                    if (yTicks.isEmpty()) {
                        yTicks = {laneYMin, laneYMax};
                    }
                }

                painter.save();
                painter.setClipRect(laneRect.adjusted(1.0, 1.0, -1.0, -1.0));
                painter.setPen(QPen(faultStackedGridColor(), 1.0));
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

                // Min/max pixel-column decimated waveform polyline.
                QPolygonF poly;
                if (!series.points.isEmpty()) {
                    qsizetype first = -1;
                    qsizetype last = -1;
                    for (qsizetype i = 0; i < series.points.size(); ++i) {
                        const auto &pt = series.points.at(i);
                        if (!std::isfinite(pt.second)) {
                            continue;
                        }
                        const qreal x = qreal(pt.first - m_triggerAtMs) / 1000.0;
                        if (x >= xMin && x <= xMax) {
                            if (first < 0) {
                                first = std::max<qsizetype>(0, i - 1);
                            }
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
                            if (!std::isfinite(pt.second)) {
                                continue;
                            }
                            const qreal x = qreal(pt.first - m_triggerAtMs) / 1000.0;
                            poly << QPointF(laneRect.left() + (x - xMin) / xRange * laneRect.width(), pxY(pt.second));
                        }
                    } else {
                        int col = -1;
                        double lo = 0.0, hi = 0.0;
                        bool hasCol = false;
                        const auto flush = [&]() {
                            if (hasCol) {
                                poly << QPointF(col, pxY(lo));
                                if (hi != lo) {
                                    poly << QPointF(col, pxY(hi));
                                }
                            }
                        };
                        for (qsizetype i = first; i <= last; ++i) {
                            const auto &pt = series.points.at(i);
                            if (!std::isfinite(pt.second)) {
                                continue;
                            }
                            const qreal x = qreal(pt.first - m_triggerAtMs) / 1000.0;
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
                        if (latestVal.has_value()) {
                            badgeText =
                                QStringLiteral("%1 · %2").arg(series.pointName, faultStackedTickText(*latestVal, yStep));
                        } else if (hasData) {
                            badgeText = QStringLiteral("%1 [%2, %3]")
                                            .arg(series.pointName, faultStackedTickText(laneYMin, yStep),
                                                 faultStackedTickText(laneYMax, yStep));
                        }
                    }
                    constexpr qreal kSwatchW = 4.0;
                    constexpr qreal kSwatchGap = 5.0;
                    const qreal badgeH = std::min(laneRect.height() - 2.0, laneFm.height() + 2.0);
                    const qreal badgeW = std::min(laneRect.width() - 12.0,
                                                  laneFm.horizontalAdvance(badgeText) + kSwatchW + kSwatchGap + 12.0);
                    const qreal badgeTop = tightLane ? (laneRect.center().y() - badgeH * 0.5) : (laneRect.top() + 3.0);
                    const QRectF badgeRect(laneRect.left() + 6.0, badgeTop, badgeW, badgeH);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(faultStackedWithAlpha(faultStackedPanelColor(), 220));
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
                painter.setPen(QPen(faultStackedWithAlpha(color, 195), 1.6));
                painter.drawLine(QPointF(laneRect.left(), laneRect.top()), QPointF(laneRect.left(), laneRect.bottom()));
                painter.setFont(laneFont);
                painter.setPen(tickTextColor);
                if (laneH < laneFm.height() * 0.9) {
                    continue;
                }
                if (tightLane) {
                    if (laneH >= laneFm.height() * 1.9) {
                        painter.drawText(QRectF(4.0, laneRect.top(), plot.left() - 10.0, laneFm.height()),
                                         Qt::AlignRight | Qt::AlignVCenter, faultStackedTickText(laneYMax, yStep));
                        painter.drawText(
                            QRectF(4.0, laneRect.bottom() - laneFm.height(), plot.left() - 10.0, laneFm.height()),
                            Qt::AlignRight | Qt::AlignVCenter, faultStackedTickText(laneYMin, yStep));
                    } else {
                        const qreal displayVal = latestVal.has_value() ? *latestVal : laneYMax;
                        painter.drawText(QRectF(4.0, laneRect.center().y() - laneFm.height() * 0.5, plot.left() - 10.0,
                                                laneFm.height()),
                                         Qt::AlignRight | Qt::AlignVCenter, faultStackedTickText(displayVal, yStep));
                    }
                } else {
                    qreal lastLabelY = -1.0e9;
                    for (const qreal yv : yTicks) {
                        const qreal py = pxY(yv);
                        if (py < laneRect.top() - 1.0 || py > laneRect.bottom() + 1.0) {
                            continue;
                        }
                        const qreal clampedY = std::clamp(py, laneRect.top() + laneFm.height() * 0.5,
                                                          std::max(laneRect.top() + laneFm.height() * 0.5,
                                                                   laneRect.bottom() - laneFm.height() * 0.5));
                        if (std::abs(clampedY - lastLabelY) < laneFm.height() * 0.95) {
                            continue;
                        }
                        lastLabelY = clampedY;
                        painter.drawText(
                            QRectF(4.0, clampedY - laneFm.height() * 0.5, plot.left() - 10.0, laneFm.height()),
                            Qt::AlignRight | Qt::AlignVCenter, faultStackedTickText(yv, yStep));
                    }
                }
            }
        }

        // Shared bottom X-axis line & relative Δt ticks with dynamic precision.
        painter.setFont(font());
        painter.setPen(QPen(faultStackedWithAlpha(faultStackedTextColor(), 145), 1.2));
        painter.drawLine(QPointF(plot.left(), plot.bottom()), QPointF(plot.right(), plot.bottom()));
        painter.setPen(faultStackedTickTextColor());
        qreal lastXLabelRight = -1.0e9;
        for (const qreal xv : xTicks) {
            const qreal px = toPixelX(xv, plot);
            const QString label = formatRelativeXAxisTick(xv);
            const qreal halfW = std::max<qreal>(36.0, metrics.horizontalAdvance(label) * 0.5 + 4.0);
            if (px - halfW < lastXLabelRight + 4.0) {
                continue;
            }
            lastXLabelRight = px + halfW;
            painter.drawText(QRectF(px - halfW, plot.bottom() + 7.0, halfW * 2.0, metrics.height()),
                             Qt::AlignHCenter | Qt::AlignVCenter, label);
        }

        // Preserve both the red 0.0s fault anchor and synchronized playhead across all stacked lanes.
        paintFaultAnchorAndPlayhead(painter, plot);
    }

    void updateSeriesColors()
    {
        for (int i = 0; i < m_seriesData.size() && i < seriesCount(); ++i) {
            setSeriesColor(i, chartSeriesColor(i));
        }
        update();
    }

    QList<HistoryPointSeries> m_seriesData;
    qint64 m_triggerAtMs = 0;
    qreal m_windowStartSec = -10.0;
    qreal m_windowEndSec = 10.0;
    qreal m_playheadSec = 0.0;
    bool m_hasPlayhead = false;
    bool m_fitting = false;
    bool m_stackedAxisMode = false;
    bool m_stackedLeftDown = false;
    bool m_stackedDraggingPan = false;
    bool m_stackedDraggingPlayhead = false;
    QPointF m_stackedPressPos;
    qreal m_stackedDragXMin = -10.0;
    qreal m_stackedDragXMax = 10.0;
};

class FaultRecorderWindow final : public FluentQt::FluentWidget
{
    Q_OBJECT
    Q_PROPERTY(bool stackedAxisMode READ isStackedAxisMode WRITE setStackedAxisMode)

  public:
    FaultRecorderWindow(const QJsonObject &logic, FaultRecorder *recorder, QWidget *host, int initialTab,
                        RuntimeContext *context)
        : FluentQt::FluentWidget(nullptr), m_recorder(recorder), m_context(context)
    {
        setObjectName(QStringLiteral("faultRecorderWindow"));
        setAttribute(Qt::WA_DeleteOnClose);
        setMicaEffectEnabled(FluentQt::FluentConfig::instance()->isMicaEnabled());
        setWindowTitle(tr("故障录波与多源同步回放"));
        setWindowIcon(host && !host->windowIcon().isNull() ? host->windowIcon()
                                                           : QIcon(QStringLiteral(":/fluenthmi/logo.png")));
        titleBar()->raise();

        collectPointCatalog(logic);
        buildUi();
        loadConfigToUi();
        updateMonitorUi();

        m_statusTimer = new QTimer(this);
        m_statusTimer->setInterval(kStatusRefreshIntervalMs);
        connect(m_statusTimer, &QTimer::timeout, this, &FaultRecorderWindow::updateStatusBanner);

        m_playbackTimer = new QTimer(this);
        m_playbackTimer->setInterval(kPlaybackTimerIntervalMs);
        connect(m_playbackTimer, &QTimer::timeout, this, &FaultRecorderWindow::advancePlaybackTick);

        if (m_recorder) {
            connect(m_recorder, &FaultRecorder::stateChanged, this, [this]() {
                updateMonitorUi();
                syncStatusTimerState();
            });
            connect(m_recorder, &FaultRecorder::statsUpdated, this, &FaultRecorderWindow::updateStatusBanner);
            connect(m_recorder, &FaultRecorder::faultCaptured, this, [this](qint64 faultId) {
                updateStatusBanner();
                reloadFaultRecords(faultId);
                if (isVisible()) {
                    FluentQt::InfoBar::success(tr("已捕获故障录波"), tr("故障记录 #%1 已保存，可切换至回放页分析").arg(faultId),
                                               Qt::Horizontal, true, 4000, FluentQt::InfoBarPosition::TopRight, this);
                }
            });
            connect(m_recorder, &FaultRecorder::errorOccurred, this, [this](const QString &message) {
                updateStatusBanner();
                if (!message.isEmpty() && isVisible()) {
                    FluentQt::InfoBar::error(tr("故障录波错误"), message, Qt::Horizontal, true, 4000,
                                             FluentQt::InfoBarPosition::TopRight, this);
                }
            });
            connect(m_recorder, &FaultRecorder::projectConfigured, this, &QWidget::close);

            FaultRecorder *rawRecorder = m_recorder.data();
            connect(m_recorder, &QObject::destroyed, this, [this, rawRecorder]() {
                auto &dialogs = openDialogs();
                if (dialogs.value(rawRecorder) == this) {
                    dialogs.remove(rawRecorder);
                }
                m_recorder.clear();
                close();
            });
        }

        connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
                [this](FluentQt::Theme) {
                    updateStatusBanner();
                    if (m_waveformPlot) {
                        m_waveformPlot->update();
                    }
                });

        if (host) {
            new HostCloseWatcher(host, this);
        }

        setCurrentTab(initialTab);

        QSize size(1100, 740);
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

    ~FaultRecorderWindow() override
    {
        stopTimers();
    }

    void setRuntimeContext(RuntimeContext *context)
    {
        if (context) {
            m_context = context;
        }
    }

    void setCurrentTab(int index)
    {
        const int clamped = (index == 1) ? 1 : 0;
        const QString key = clamped == 1 ? QStringLiteral("playback") : QStringLiteral("config");
        if (m_tabNav) {
            const QSignalBlocker blocker(m_tabNav);
            m_tabNav->setCurrentItem(key);
        }
        if (m_tabStack) {
            m_tabStack->setCurrentIndex(clamped);
        }
        if (clamped == 1) {
            onPlaybackTabActivated();
        } else {
            pausePlayback();
        }
    }

    Q_INVOKABLE void setStackedAxisMode(bool stacked)
    {
        if (m_faultYAxisCombo) {
            const QSignalBlocker blocker(m_faultYAxisCombo);
            const int idx = m_faultYAxisCombo->findData(stacked);
            if (idx >= 0 && m_faultYAxisCombo->currentIndex() != idx) {
                m_faultYAxisCombo->setCurrentIndex(idx);
            }
        }
        if (m_waveformPlot) {
            m_waveformPlot->setStackedAxisMode(stacked);
        }
    }

    Q_INVOKABLE bool isStackedAxisMode() const
    {
        return m_waveformPlot && m_waveformPlot->isStackedAxisMode();
    }

  protected:
    void showEvent(QShowEvent *event) override
    {
        FluentQt::FluentWidget::showEvent(event);
        updateMonitorUi();
        syncStatusTimerState();
    }

    void hideEvent(QHideEvent *event) override
    {
        stopTimers();
        FluentQt::FluentWidget::hideEvent(event);
    }

    void closeEvent(QCloseEvent *event) override
    {
        stopTimers();
        if (m_recorder) {
            auto &dialogs = openDialogs();
            if (dialogs.value(m_recorder) == this) {
                dialogs.remove(m_recorder);
            }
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
            if (name.isEmpty() || seen.contains(name)) {
                continue;
            }
            seen.insert(name);
            m_pointRows.append(PointRowInfo{name, dataPointGroup(obj), obj.value(QStringLiteral("unit")).toString()});
        }

        if (m_recorder) {
            const QStringList allNames = m_recorder->allPointNames();
            for (const QString &name : allNames) {
                if (name.isEmpty() || seen.contains(name)) {
                    continue;
                }
                seen.insert(name);
                m_pointRows.append(PointRowInfo{name, QString(), QString()});
            }
        }
    }

    void buildUi()
    {
        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(20, titleBar()->height() + 10, 20, 16);
        root->setSpacing(12);

        auto *navRow = new QHBoxLayout;
        navRow->setContentsMargins(0, 0, 0, 0);
        m_tabNav = new FluentQt::SegmentedWidget(this);
        m_tabNav->setObjectName(QStringLiteral("faultTabNav"));
        m_tabNav->addItem(QStringLiteral("config"), tr("录波配置与实时监测"));
        m_tabNav->addItem(QStringLiteral("playback"), tr("故障回放与多源分析"));
        navRow->addWidget(m_tabNav);
        navRow->addStretch(1);
        root->addLayout(navRow);

        m_tabStack = new QStackedWidget(this);
        m_tabStack->setObjectName(QStringLiteral("faultTabStack"));
        m_tabStack->addWidget(buildConfigTab());
        m_tabStack->addWidget(buildPlaybackTab());
        root->addWidget(m_tabStack, 1);

        auto *footer = new QHBoxLayout;
        footer->setContentsMargins(0, 0, 0, 0);
        footer->addStretch(1);
        auto *closeBtn = new FluentQt::PrimaryPushButton(tr("关闭"), this);
        closeBtn->setObjectName(QStringLiteral("faultCloseButton"));
        connect(closeBtn, &QPushButton::clicked, this, &QWidget::close);
        footer->addWidget(closeBtn);
        root->addLayout(footer);

        connect(m_tabNav, &FluentQt::SegmentedWidget::currentItemChanged, this, [this](const QString &key) {
            const int idx = (key == QStringLiteral("playback")) ? 1 : 0;
            if (m_tabStack) {
                m_tabStack->setCurrentIndex(idx);
            }
            if (idx == 1) {
                onPlaybackTabActivated();
            } else {
                pausePlayback();
            }
        });
    }

    QWidget *buildConfigTab()
    {
        auto *tab = new QWidget(m_tabStack);
        tab->setObjectName(QStringLiteral("faultConfigTab"));
        auto *layout = new QVBoxLayout(tab);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(12);

        // Header status card.
        auto *statusCard = new FluentQt::SimpleCardWidget(tab);
        auto *statusLayout = new QHBoxLayout(statusCard);
        statusLayout->setContentsMargins(16, 12, 16, 12);
        statusLayout->setSpacing(12);

        auto *statusInfo = new QVBoxLayout;
        statusInfo->setContentsMargins(0, 0, 0, 0);
        statusInfo->setSpacing(4);

        auto *headline = new QHBoxLayout;
        headline->setContentsMargins(0, 0, 0, 0);
        headline->setSpacing(8);
        m_statusBadge = FluentQt::InfoBadge::info(tr("未启用"), statusCard);
        m_statusBadge->setObjectName(QStringLiteral("faultStatusBadge"));
        m_statusLabel = new FluentQt::StrongBodyLabel(tr("未启用"), statusCard);
        m_statusLabel->setObjectName(QStringLiteral("faultStatusLabel"));
        m_statusLabel->setTextFormat(Qt::PlainText);
        headline->addWidget(m_statusBadge, 0, Qt::AlignVCenter);
        headline->addWidget(m_statusLabel, 1, Qt::AlignVCenter);
        statusInfo->addLayout(headline);

        m_statsCaption = new FluentQt::CaptionLabel(statusCard);
        m_statsCaption->setObjectName(QStringLiteral("faultStatsCaption"));
        m_statsCaption->setTextFormat(Qt::PlainText);
        m_statsCaption->setWordWrap(true);
        statusInfo->addWidget(m_statsCaption);

        statusLayout->addLayout(statusInfo, 1);

        m_armButton =
            new FluentQt::PrimaryPushButton(FluentQt::icon(FluentQt::FluentIcon::Play), tr("开启待命监测"), statusCard);
        m_armButton->setObjectName(QStringLiteral("faultArmButton"));
        m_manualTriggerButton =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::SpeedHigh), tr("立即手动录波"), statusCard);
        m_manualTriggerButton->setObjectName(QStringLiteral("faultManualTriggerButton"));
        m_jumpPlaybackButton =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::History), tr("查看故障回放"), statusCard);
        m_jumpPlaybackButton->setObjectName(QStringLiteral("faultJumpPlaybackButton"));

        statusLayout->addWidget(m_armButton, 0, Qt::AlignVCenter);
        statusLayout->addWidget(m_manualTriggerButton, 0, Qt::AlignVCenter);
        statusLayout->addWidget(m_jumpPlaybackButton, 0, Qt::AlignVCenter);
        layout->addWidget(statusCard);

        // Main horizontal splitter: config cards (left) + point checklist (right).
        auto *splitter = new QSplitter(Qt::Horizontal, tab);
        splitter->setChildrenCollapsible(false);

        auto *settingsCard = new FluentQt::SimpleCardWidget(splitter);
        auto *settingsOuter = new QVBoxLayout(settingsCard);
        settingsOuter->setContentsMargins(16, 14, 16, 14);
        settingsOuter->setSpacing(10);
        settingsOuter->addWidget(new FluentQt::StrongBodyLabel(tr("录波窗口与触发规则"), settingsCard));

        auto *formScroll = new FluentQt::ScrollArea(settingsCard);
        formScroll->setFrameShape(QFrame::NoFrame);
        formScroll->setWidgetResizable(true);
        auto *formHost = new QWidget(formScroll);

        auto *form = new QFormLayout(formHost);
        form->setContentsMargins(0, 0, 6, 0);
        form->setSpacing(10);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

        m_preTriggerSpin = new FluentQt::SpinBox(formHost);
        m_preTriggerSpin->setObjectName(QStringLiteral("faultPreTriggerSpin"));
        m_preTriggerSpin->setRange(1, 600);
        m_preTriggerSpin->setSingleStep(5);
        m_preTriggerSpin->setSuffix(tr(" 秒"));
        form->addRow(tr("触发前缓冲时长"), m_preTriggerSpin);

        m_postTriggerSpin = new FluentQt::SpinBox(formHost);
        m_postTriggerSpin->setObjectName(QStringLiteral("faultPostTriggerSpin"));
        m_postTriggerSpin->setRange(1, 600);
        m_postTriggerSpin->setSingleStep(5);
        m_postTriggerSpin->setSuffix(tr(" 秒"));
        form->addRow(tr("触发后采集时长"), m_postTriggerSpin);

        m_sampleIntervalSpin = new FluentQt::SpinBox(formHost);
        m_sampleIntervalSpin->setObjectName(QStringLiteral("faultSampleIntervalSpin"));
        m_sampleIntervalSpin->setRange(20, 5000);
        m_sampleIntervalSpin->setSingleStep(20);
        m_sampleIntervalSpin->setSuffix(QStringLiteral(" ms"));
        form->addRow(tr("采样周期"), m_sampleIntervalSpin);

        m_autoArmCheck = new FluentQt::CheckBox(tr("预览启动时自动开启待命监测"), formHost);
        m_autoArmCheck->setObjectName(QStringLiteral("faultAutoArmCheck"));
        form->addRow(tr("启动行为"), m_autoArmCheck);

        m_triggerOnAlarmCheck = new FluentQt::CheckBox(tr("报警触发自动录波"), formHost);
        m_triggerOnAlarmCheck->setObjectName(QStringLiteral("faultTriggerOnAlarmCheck"));
        form->addRow(tr("报警触发"), m_triggerOnAlarmCheck);

        m_minAlarmLevelCombo = new FluentQt::ComboBox(formHost);
        m_minAlarmLevelCombo->setObjectName(QStringLiteral("faultMinAlarmLevelCombo"));
        m_minAlarmLevelCombo->addItem(tr("1 级及以上（全部报警）"), QIcon(), 1);
        m_minAlarmLevelCombo->addItem(tr("2 级及以上（重要/严重）"), QIcon(), 2);
        m_minAlarmLevelCombo->addItem(tr("仅 3 级（严重报警）"), QIcon(), 3);
        form->addRow(tr("最低报警级别"), m_minAlarmLevelCombo);

        m_triggerConditionEdit = new FluentQt::LineEdit(formHost);
        m_triggerConditionEdit->setObjectName(QStringLiteral("faultTriggerConditionEdit"));
        m_triggerConditionEdit->setPlaceholderText(tr("可选，例如：T[\"母线电压\"] > 60"));
        m_triggerConditionEdit->setClearButtonEnabled(true);
        form->addRow(tr("自定义触发条件"), m_triggerConditionEdit);

        m_capturePacketsCheck = new FluentQt::CheckBox(tr("同步捕获通信报文与 CAN 帧"), formHost);
        m_capturePacketsCheck->setObjectName(QStringLiteral("faultCapturePacketsCheck"));
        form->addRow(tr("多源采集"), m_capturePacketsCheck);

        m_captureAlarmsCheck = new FluentQt::CheckBox(tr("同步捕获报警触发与恢复事件"), formHost);
        m_captureAlarmsCheck->setObjectName(QStringLiteral("faultCaptureAlarmsCheck"));
        form->addRow(QString(), m_captureAlarmsCheck);

        m_captureOpsCheck = new FluentQt::CheckBox(tr("同步捕获关键操作与指令下发记录"), formHost);
        m_captureOpsCheck->setObjectName(QStringLiteral("faultCaptureOpsCheck"));
        form->addRow(QString(), m_captureOpsCheck);

        m_captureVisionCheck = new FluentQt::CheckBox(tr("同步捕获视觉画面关键帧 (-1s / 0s / +1s)"), formHost);
        m_captureVisionCheck->setObjectName(QStringLiteral("faultCaptureVisionCheck"));
        form->addRow(QString(), m_captureVisionCheck);

        auto *dirRow = new QHBoxLayout;
        dirRow->setContentsMargins(0, 0, 0, 0);
        dirRow->setSpacing(6);
        m_outputDirEdit = new FluentQt::LineEdit(formHost);
        m_outputDirEdit->setObjectName(QStringLiteral("faultOutputDirEdit"));
        m_outputDirEdit->setClearButtonEnabled(true);
        if (m_recorder) {
            m_outputDirEdit->setPlaceholderText(m_recorder->defaultOutputDir());
        }
        m_browseDirButton = new FluentQt::PushButton(tr("浏览…"), formHost);
        m_browseDirButton->setObjectName(QStringLiteral("faultBrowseDirButton"));
        dirRow->addWidget(m_outputDirEdit, 1);
        dirRow->addWidget(m_browseDirButton);
        form->addRow(tr("输出目录"), dirRow);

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
        pointsHeader->addWidget(new FluentQt::StrongBodyLabel(tr("录波数据点"), pointsCard));
        pointsHeader->addStretch(1);
        m_allPointsCheck = new FluentQt::CheckBox(tr("录制全部工程数据点"), pointsCard);
        m_allPointsCheck->setObjectName(QStringLiteral("faultAllPointsCheck"));
        pointsHeader->addWidget(m_allPointsCheck);
        pointsLayout->addLayout(pointsHeader);

        auto *pointTools = new QHBoxLayout;
        pointTools->setContentsMargins(0, 0, 0, 0);
        pointTools->setSpacing(8);
        m_pointSearchEdit = new FluentQt::LineEdit(pointsCard);
        m_pointSearchEdit->setObjectName(QStringLiteral("faultPointSearchEdit"));
        m_pointSearchEdit->setPlaceholderText(tr("搜索数据点、分类或单位"));
        m_pointSearchEdit->setClearButtonEnabled(true);
        m_selectAllPointsBtn = new FluentQt::PushButton(tr("全选"), pointsCard);
        m_selectAllPointsBtn->setObjectName(QStringLiteral("faultSelectAllPointsBtn"));
        m_clearPointsBtn = new FluentQt::PushButton(tr("清空"), pointsCard);
        m_clearPointsBtn->setObjectName(QStringLiteral("faultClearPointsBtn"));
        pointTools->addWidget(m_pointSearchEdit, 1);
        pointTools->addWidget(m_selectAllPointsBtn);
        pointTools->addWidget(m_clearPointsBtn);
        pointsLayout->addLayout(pointTools);

        m_configPointsTable = new FluentQt::TableWidget(pointsCard);
        m_configPointsTable->setObjectName(QStringLiteral("faultConfigPointsTable"));
        configureTablePanel(m_configPointsTable, 34);
        enableHorizontalWheelScroll(m_configPointsTable);
        m_configPointsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_configPointsTable->setColumnCount(4);
        m_configPointsTable->setHorizontalHeaderLabels({tr("选择"), tr("数据点"), tr("分类"), tr("单位")});
        auto *ptHeader = m_configPointsTable->horizontalHeader();
        ptHeader->setStretchLastSection(false);
        ptHeader->setSectionResizeMode(QHeaderView::Interactive);
        ptHeader->setSectionResizeMode(1, QHeaderView::Stretch);
        m_configPointsTable->setColumnWidth(0, 56);
        m_configPointsTable->setColumnWidth(2, 110);
        m_configPointsTable->setColumnWidth(3, 84);
        populateConfigPointsTable();
        pointsLayout->addWidget(m_configPointsTable, 1);

        splitter->addWidget(settingsCard);
        splitter->addWidget(pointsCard);
        splitter->setStretchFactor(0, 5);
        splitter->setStretchFactor(1, 5);
        layout->addWidget(splitter, 1);

        // Wire Tab 0 actions.
        connect(m_armButton, &QPushButton::clicked, this, &FaultRecorderWindow::toggleArmed);
        connect(m_manualTriggerButton, &QPushButton::clicked, this, &FaultRecorderWindow::triggerManualCapture);
        connect(m_jumpPlaybackButton, &QPushButton::clicked, this, [this]() { setCurrentTab(1); });
        connect(m_browseDirButton, &QPushButton::clicked, this, &FaultRecorderWindow::browseOutputDirectory);

        const auto onConfigChanged = [this]() { pushConfigIfDisarmed(); };
        connect(m_preTriggerSpin, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [onConfigChanged](int) { onConfigChanged(); });
        connect(m_postTriggerSpin, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [onConfigChanged](int) { onConfigChanged(); });
        connect(m_sampleIntervalSpin, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [onConfigChanged](int) { onConfigChanged(); });
        connect(m_autoArmCheck, &QCheckBox::toggled, this, [onConfigChanged](bool) { onConfigChanged(); });
        connect(m_triggerOnAlarmCheck, &QCheckBox::toggled, this, [this](bool) {
            updateConfigControlStates();
            pushConfigIfDisarmed();
        });
        connect(m_minAlarmLevelCombo, &FluentQt::ComboBox::currentIndexChanged, this,
                [onConfigChanged](int) { onConfigChanged(); });
        connect(m_triggerConditionEdit, &QLineEdit::editingFinished, this, onConfigChanged);
        connect(m_capturePacketsCheck, &QCheckBox::toggled, this, [onConfigChanged](bool) { onConfigChanged(); });
        connect(m_captureAlarmsCheck, &QCheckBox::toggled, this, [onConfigChanged](bool) { onConfigChanged(); });
        connect(m_captureOpsCheck, &QCheckBox::toggled, this, [onConfigChanged](bool) { onConfigChanged(); });
        connect(m_captureVisionCheck, &QCheckBox::toggled, this, [onConfigChanged](bool) { onConfigChanged(); });
        connect(m_outputDirEdit, &QLineEdit::editingFinished, this, [this]() {
            pushConfigIfDisarmed();
            updateStatusBanner();
        });
        connect(m_allPointsCheck, &QCheckBox::toggled, this, [this](bool) {
            updateConfigControlStates();
            pushConfigIfDisarmed();
        });
        connect(m_pointSearchEdit, &QLineEdit::textChanged, this, &FaultRecorderWindow::filterConfigPointsTable);
        connect(m_selectAllPointsBtn, &QPushButton::clicked, this, [this]() { setVisibleConfigPointsChecked(true); });
        connect(m_clearPointsBtn, &QPushButton::clicked, this, [this]() { setVisibleConfigPointsChecked(false); });
        connect(m_configPointsTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
            if (!m_loadingConfig && item && item->column() == 0) {
                pushConfigIfDisarmed();
            }
        });

        return tab;
    }

    QWidget *buildPlaybackTab()
    {
        auto *tab = new QWidget(m_tabStack);
        tab->setObjectName(QStringLiteral("faultPlaybackTab"));
        auto *layout = new QVBoxLayout(tab);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(10);

        auto *mainSplit = new QSplitter(Qt::Horizontal, tab);
        mainSplit->setChildrenCollapsible(false);

        // Left pane (~320 px): fault record list + Refresh/Export/Delete.
        auto *leftCard = new FluentQt::SimpleCardWidget(mainSplit);
        leftCard->setMinimumWidth(320);
        leftCard->setMaximumWidth(440);
        auto *leftLayout = new QVBoxLayout(leftCard);
        leftLayout->setContentsMargins(12, 12, 12, 12);
        leftLayout->setSpacing(8);

        auto *leftTitleRow = new QHBoxLayout;
        leftTitleRow->setContentsMargins(0, 0, 0, 0);
        leftTitleRow->setSpacing(6);
        leftTitleRow->addWidget(new FluentQt::StrongBodyLabel(tr("故障记录列表"), leftCard));
        leftTitleRow->addStretch(1);
        m_refreshFaultsBtn =
            new FluentQt::TransparentToolButton(FluentQt::icon(FluentQt::FluentIcon::Sync), leftCard);
        m_refreshFaultsBtn->setObjectName(QStringLiteral("faultRefreshListButton"));
        fluentToolTip(m_refreshFaultsBtn, tr("刷新故障记录列表"));
        leftTitleRow->addWidget(m_refreshFaultsBtn);
        leftLayout->addLayout(leftTitleRow);

        m_faultRecordsTable = new FluentQt::TableWidget(leftCard);
        m_faultRecordsTable->setObjectName(QStringLiteral("faultRecordsTable"));
        configureTablePanel(m_faultRecordsTable, 36);
        m_faultRecordsTable->setWordWrap(false);
        m_faultRecordsTable->setTextElideMode(Qt::ElideRight);
        enableHorizontalWheelScroll(m_faultRecordsTable);
        m_faultRecordsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_faultRecordsTable->setSelectionMode(QAbstractItemView::SingleSelection);
        m_faultRecordsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_faultRecordsTable->setColumnCount(3);
        m_faultRecordsTable->setHorizontalHeaderLabels({tr("触发时间"), tr("触发源/摘要"), tr("窗口")});
        auto *recHeader = m_faultRecordsTable->horizontalHeader();
        recHeader->setStretchLastSection(false);
        recHeader->setSectionResizeMode(QHeaderView::Interactive);
        recHeader->setSectionResizeMode(1, QHeaderView::Stretch);
        m_faultRecordsTable->setColumnWidth(0, 102);
        m_faultRecordsTable->setColumnWidth(2, 74);
        leftLayout->addWidget(m_faultRecordsTable, 1);

        m_exportBundleBtn =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::ZipFolder), tr("导出取证包..."), leftCard);
        m_exportBundleBtn->setObjectName(QStringLiteral("faultExportBundleButton"));
        leftLayout->addWidget(m_exportBundleBtn);

        auto *leftButtons = new QHBoxLayout;
        leftButtons->setContentsMargins(0, 0, 0, 0);
        leftButtons->setSpacing(6);
        m_exportCsvBtn =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::SaveAs), tr("导出 CSV"), leftCard);
        m_exportCsvBtn->setObjectName(QStringLiteral("faultExportCsvButton"));
        m_deleteFaultBtn =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Delete), tr("删除"), leftCard);
        m_deleteFaultBtn->setObjectName(QStringLiteral("faultDeleteRecordButton"));
        leftButtons->addWidget(m_exportCsvBtn, 1);
        leftButtons->addWidget(m_deleteFaultBtn, 1);
        leftLayout->addLayout(leftButtons);

        // Right pane: upper (waveform + synchronized vision forensics) + lower (transport + event timeline).
        auto *rightHost = new QWidget(mainSplit);
        auto *rightLayout = new QVBoxLayout(rightHost);
        rightLayout->setContentsMargins(0, 0, 0, 0);
        rightLayout->setSpacing(10);

        auto *rightSplit = new QSplitter(Qt::Vertical, rightHost);
        rightSplit->setChildrenCollapsible(false);

        auto *upperSplit = new QSplitter(Qt::Horizontal, rightSplit);
        upperSplit->setChildrenCollapsible(false);

        // Right upper-left: waveform card.
        auto *waveCard = new FluentQt::SimpleCardWidget(upperSplit);
        auto *waveLayout = new QVBoxLayout(waveCard);
        waveLayout->setContentsMargins(14, 10, 14, 10);
        waveLayout->setSpacing(8);

        auto *waveHeader = new QHBoxLayout;
        waveHeader->setContentsMargins(0, 0, 0, 0);
        waveHeader->setSpacing(8);
        m_pointStripScroll = new FluentQt::SingleDirectionScrollArea(Qt::Horizontal, waveCard);
        m_pointStripScroll->setFrameShape(QFrame::NoFrame);
        m_pointStripScroll->setWidgetResizable(true);
        m_pointStripScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        m_pointStripScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_pointStripScroll->setFixedHeight(32);
        m_pointStripHost = new QWidget(m_pointStripScroll);
        m_pointStripLayout = new QHBoxLayout(m_pointStripHost);
        m_pointStripLayout->setContentsMargins(0, 0, 0, 0);
        m_pointStripLayout->setSpacing(10);
        m_pointStripLayout->addStretch(1);
        m_pointStripScroll->setWidget(m_pointStripHost);
        m_pointStripScroll->enableTransparentBackground();

        m_faultYAxisCombo = new FluentQt::ComboBox(waveCard);
        m_faultYAxisCombo->setObjectName(QStringLiteral("faultYAxisMode"));
        m_faultYAxisCombo->setFixedHeight(26);
        m_faultYAxisCombo->setMinimumWidth(118);
        m_faultYAxisCombo->addItem(tr("纵轴：单轴"), QIcon(), false);
        m_faultYAxisCombo->addItem(tr("纵轴：独立分栏"), QIcon(), true);
        m_faultYAxisCombo->setCurrentIndex(0);
        fluentToolTip(m_faultYAxisCombo, tr("切换纵轴为单轴叠加或独立分栏显示"));

        auto *fitBtn =
            new FluentQt::TransparentToolButton(FluentQt::icon(FluentQt::FluentIcon::FitPage), waveCard);
        fitBtn->setObjectName(QStringLiteral("faultFitViewButton"));
        fluentToolTip(fitBtn, tr("自适应视图"));
        waveHeader->addWidget(m_pointStripScroll, 1);
        waveHeader->addWidget(m_faultYAxisCombo, 0, Qt::AlignVCenter);
        waveHeader->addWidget(fitBtn, 0, Qt::AlignVCenter);
        waveLayout->addLayout(waveHeader);

        m_waveformPlot = new FaultWaveformPlot(waveCard);
        m_waveformPlot->cursorMoved = [this](qreal xSec) {
            if (!m_currentFault.has_value()) {
                return;
            }
            pausePlayback();
            const qint64 tsMs = m_currentFault->triggerAtMs + qRound64(xSec * 1000.0);
            setPlayheadTimestamp(tsMs, true);
        };
        connect(m_waveformPlot, &FluentQt::RealtimePlotWidget::seriesChanged, this,
                [this]() { updatePointSnapshotReadout(); });
        waveLayout->addWidget(m_waveformPlot, 1);

        m_snapshotLabel = new FluentQt::CaptionLabel(tr("选择左侧故障记录以回放波形与多源事件"), waveCard);
        m_snapshotLabel->setObjectName(QStringLiteral("faultSnapshotLabel"));
        m_snapshotLabel->setTextFormat(Qt::PlainText);
        m_snapshotLabel->setWordWrap(true);
        waveLayout->addWidget(m_snapshotLabel);

        // Right upper-right: synchronized 4D vision forensics card (hidden when fault has 0 keyframes).
        m_visionCard = new FluentQt::SimpleCardWidget(upperSplit);
        m_visionCard->setObjectName(QStringLiteral("faultVisionCard"));
        m_visionCard->setMinimumWidth(260);
        auto *visionLayout = new QVBoxLayout(m_visionCard);
        visionLayout->setContentsMargins(12, 10, 12, 10);
        visionLayout->setSpacing(8);

        auto *visionHeader = new QHBoxLayout;
        visionHeader->setContentsMargins(0, 0, 0, 0);
        visionHeader->setSpacing(6);
        visionHeader->addWidget(new FluentQt::StrongBodyLabel(tr("现场视觉取证"), m_visionCard));
        visionHeader->addStretch(1);
        m_visionCameraCombo = new FluentQt::ComboBox(m_visionCard);
        m_visionCameraCombo->setObjectName(QStringLiteral("faultVisionCameraCombo"));
        m_visionCameraCombo->setFixedHeight(26);
        m_visionCameraCombo->setMinimumWidth(110);
        m_visionCameraCombo->setVisible(false);
        visionHeader->addWidget(m_visionCameraCombo);
        visionLayout->addLayout(visionHeader);

        m_visionMetaLabel = new FluentQt::CaptionLabel(m_visionCard);
        m_visionMetaLabel->setObjectName(QStringLiteral("faultVisionMetaLabel"));
        m_visionMetaLabel->setTextFormat(Qt::PlainText);
        m_visionMetaLabel->setWordWrap(true);
        visionLayout->addWidget(m_visionMetaLabel);

        m_visionPreview = new VisionKeyframeCanvas(m_visionCard);
        m_visionPreview->setObjectName(QStringLiteral("faultVisionPreview"));
        visionLayout->addWidget(m_visionPreview, 1);

        m_visionThumbScroll = new FluentQt::SingleDirectionScrollArea(Qt::Horizontal, m_visionCard);
        m_visionThumbScroll->setObjectName(QStringLiteral("faultVisionThumbScroll"));
        m_visionThumbScroll->setFrameShape(QFrame::NoFrame);
        m_visionThumbScroll->setWidgetResizable(true);
        m_visionThumbScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        m_visionThumbScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_visionThumbScroll->setFixedHeight(48);
        m_visionThumbHost = new QWidget(m_visionThumbScroll);
        m_visionThumbLayout = new QHBoxLayout(m_visionThumbHost);
        m_visionThumbLayout->setContentsMargins(0, 0, 0, 0);
        m_visionThumbLayout->setSpacing(6);
        m_visionThumbScroll->setWidget(m_visionThumbHost);
        m_visionThumbScroll->enableTransparentBackground();
        visionLayout->addWidget(m_visionThumbScroll);

        m_visionCard->setVisible(false);

        upperSplit->addWidget(waveCard);
        upperSplit->addWidget(m_visionCard);
        upperSplit->setStretchFactor(0, 6);
        upperSplit->setStretchFactor(1, 4);

        // Right lower: container holding transport card (middle) + multi-source event timeline card (lower).
        auto *lowerContainer = new QWidget(rightSplit);
        auto *lowerLayout = new QVBoxLayout(lowerContainer);
        lowerLayout->setContentsMargins(0, 0, 0, 0);
        lowerLayout->setSpacing(8);

        // Right middle: transport card.
        auto *transportCard = new FluentQt::SimpleCardWidget(lowerContainer);
        auto *transportLayout = new QVBoxLayout(transportCard);
        transportLayout->setContentsMargins(14, 10, 14, 10);
        transportLayout->setSpacing(8);

        auto *controlsRow = new QHBoxLayout;
        controlsRow->setContentsMargins(0, 0, 0, 0);
        controlsRow->setSpacing(8);

        m_playPauseBtn =
            new FluentQt::PrimaryPushButton(FluentQt::icon(FluentQt::FluentIcon::Play), tr("播放"), transportCard);
        m_playPauseBtn->setObjectName(QStringLiteral("faultPlayPauseButton"));

        m_speedCombo = new FluentQt::ComboBox(transportCard);
        m_speedCombo->setObjectName(QStringLiteral("faultSpeedCombo"));
        m_speedCombo->addItem(QStringLiteral("0.25x"), QIcon(), 0.25);
        m_speedCombo->addItem(QStringLiteral("0.5x"), QIcon(), 0.5);
        m_speedCombo->addItem(QStringLiteral("1x"), QIcon(), 1.0);
        m_speedCombo->addItem(QStringLiteral("2x"), QIcon(), 2.0);
        m_speedCombo->addItem(QStringLiteral("4x"), QIcon(), 4.0);
        m_speedCombo->setCurrentIndex(2);
        m_speedCombo->setFixedWidth(84);

        m_prevEventBtn =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::LeftArrow), tr("上一事件"), transportCard);
        m_prevEventBtn->setObjectName(QStringLiteral("faultPrevEventButton"));

        m_nextEventBtn =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::RightArrow), tr("下一事件"), transportCard);
        m_nextEventBtn->setObjectName(QStringLiteral("faultNextEventButton"));

        m_jumpZeroBtn =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Pin), tr("定位故障 0.0s"), transportCard);
        m_jumpZeroBtn->setObjectName(QStringLiteral("faultJumpZeroButton"));

        m_playheadLabel = new FluentQt::CaptionLabel(QStringLiteral("0.00s"), transportCard);
        m_playheadLabel->setObjectName(QStringLiteral("faultPlayheadLabel"));
        m_playheadLabel->setTextFormat(Qt::PlainText);
        m_playheadLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

        controlsRow->addWidget(m_playPauseBtn);
        controlsRow->addWidget(m_speedCombo);
        controlsRow->addWidget(m_prevEventBtn);
        controlsRow->addWidget(m_nextEventBtn);
        controlsRow->addWidget(m_jumpZeroBtn);
        controlsRow->addStretch(1);
        controlsRow->addWidget(m_playheadLabel);
        transportLayout->addLayout(controlsRow);

        m_timelineSlider = new FluentQt::Slider(Qt::Horizontal, transportCard);
        m_timelineSlider->setObjectName(QStringLiteral("faultTimelineSlider"));
        m_timelineSlider->setRange(0, 1000);
        m_timelineSlider->setValue(0);
        transportLayout->addWidget(m_timelineSlider);

        // Right lower: multi-source event timeline card.
        auto *eventsCard = new FluentQt::SimpleCardWidget(lowerContainer);
        auto *eventsLayout = new QVBoxLayout(eventsCard);
        eventsLayout->setContentsMargins(14, 10, 14, 10);
        eventsLayout->setSpacing(8);

        auto *eventsFilterRow = new QHBoxLayout;
        eventsFilterRow->setContentsMargins(0, 0, 0, 0);
        eventsFilterRow->setSpacing(8);
        eventsFilterRow->addWidget(new FluentQt::StrongBodyLabel(tr("多源同步事件时间轴"), eventsCard));
        eventsFilterRow->addStretch(1);

        m_eventFilterCombo = new FluentQt::ComboBox(eventsCard);
        m_eventFilterCombo->setObjectName(QStringLiteral("faultEventFilter"));
        m_eventFilterCombo->addItem(tr("全部事件"), QIcon(), -1);
        m_eventFilterCombo->addItem(FaultRecorder::eventKindLabel(FaultEventKind::Trigger), QIcon(),
                                    int(FaultEventKind::Trigger));
        m_eventFilterCombo->addItem(FaultRecorder::eventKindLabel(FaultEventKind::Alarm), QIcon(),
                                    int(FaultEventKind::Alarm));
        m_eventFilterCombo->addItem(FaultRecorder::eventKindLabel(FaultEventKind::PacketRx), QIcon(),
                                    int(FaultEventKind::PacketRx));
        m_eventFilterCombo->addItem(FaultRecorder::eventKindLabel(FaultEventKind::PacketTx), QIcon(),
                                    int(FaultEventKind::PacketTx));
        m_eventFilterCombo->addItem(FaultRecorder::eventKindLabel(FaultEventKind::Operation), QIcon(),
                                    int(FaultEventKind::Operation));
        m_eventFilterCombo->setFixedWidth(130);

        m_eventSearchEdit = new FluentQt::LineEdit(eventsCard);
        m_eventSearchEdit->setObjectName(QStringLiteral("faultEventSearchEdit"));
        m_eventSearchEdit->setPlaceholderText(tr("搜索来源、摘要或报文 HEX"));
        m_eventSearchEdit->setClearButtonEnabled(true);
        m_eventSearchEdit->setFixedWidth(220);

        eventsFilterRow->addWidget(m_eventFilterCombo);
        eventsFilterRow->addWidget(m_eventSearchEdit);
        eventsLayout->addLayout(eventsFilterRow);

        m_eventsTable = new FluentQt::TableWidget(eventsCard);
        m_eventsTable->setObjectName(QStringLiteral("faultEventsTable"));
        configureTablePanel(m_eventsTable, 32);
        enableHorizontalWheelScroll(m_eventsTable);
        m_eventsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_eventsTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
        m_eventsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_eventsTable->setColumnCount(5);
        m_eventsTable->setHorizontalHeaderLabels(
            {QStringLiteral("Δt (s)"), tr("绝对时间"), tr("类型"), tr("来源"), tr("详情与报文")});
        auto *evHeader = m_eventsTable->horizontalHeader();
        evHeader->setStretchLastSection(false);
        evHeader->setSectionResizeMode(QHeaderView::Interactive);
        evHeader->setSectionResizeMode(4, QHeaderView::Stretch);
        m_eventsTable->setColumnWidth(0, 82);
        m_eventsTable->setColumnWidth(1, 124);
        m_eventsTable->setColumnWidth(2, 86);
        m_eventsTable->setColumnWidth(3, 120);

        auto *copyShortcut = new QShortcut(QKeySequence::Copy, m_eventsTable);
        copyShortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(copyShortcut, &QShortcut::activated, this, [this]() { copyTableSelectionToClipboard(m_eventsTable); });

        eventsLayout->addWidget(m_eventsTable, 1);

        lowerLayout->addWidget(transportCard, 0);
        lowerLayout->addWidget(eventsCard, 1);

        rightSplit->addWidget(upperSplit);
        rightSplit->addWidget(lowerContainer);
        rightSplit->setStretchFactor(0, 4);
        rightSplit->setStretchFactor(1, 6);
        rightSplit->setSizes({270, 350});
        rightLayout->addWidget(rightSplit, 1);

        mainSplit->addWidget(leftCard);
        mainSplit->addWidget(rightHost);
        mainSplit->setSizes({320, 760});
        layout->addWidget(mainSplit, 1);

        // Wire Tab 1 actions.
        connect(m_refreshFaultsBtn, &QToolButton::clicked, this, [this]() { reloadFaultRecords(currentFaultId()); });
        connect(m_faultRecordsTable, &QTableWidget::currentCellChanged, this,
                [this](int currentRow, int, int, int) {
                    if (m_reloadingRecords) {
                        return;
                    }
                    if (currentRow >= 0 && currentRow < m_faultRecords.size()) {
                        loadFaultRecord(m_faultRecords.at(currentRow));
                    } else {
                        clearPlaybackSelection();
                    }
                });
        connect(m_exportCsvBtn, &QPushButton::clicked, this, &FaultRecorderWindow::exportCurrentFaultCsv);
        connect(m_exportBundleBtn, &QPushButton::clicked, this, &FaultRecorderWindow::exportCurrentFaultEvidenceBundle);
        connect(m_deleteFaultBtn, &QPushButton::clicked, this, &FaultRecorderWindow::deleteCurrentFault);
        connect(m_visionCameraCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this](int) {
            rebuildVisionCameraThumbnails();
            syncVisionKeyframeToPlayhead(m_playheadMs);
        });
        connect(fitBtn, &QToolButton::clicked, this, [this]() {
            if (m_waveformPlot) {
                m_waveformPlot->fitToData();
            }
        });
        connect(m_faultYAxisCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this](int index) {
            if (index >= 0) {
                setStackedAxisMode(m_faultYAxisCombo->itemData(index).toBool());
            }
        });

        connect(m_playPauseBtn, &QPushButton::clicked, this, &FaultRecorderWindow::togglePlayback);
        connect(m_prevEventBtn, &QPushButton::clicked, this, [this]() { stepEvent(-1); });
        connect(m_nextEventBtn, &QPushButton::clicked, this, [this]() { stepEvent(+1); });
        connect(m_jumpZeroBtn, &QPushButton::clicked, this, [this]() {
            if (!m_currentFault.has_value()) {
                return;
            }
            pausePlayback();
            setPlayheadTimestamp(m_currentFault->triggerAtMs, true);
        });
        connect(m_timelineSlider, &QSlider::valueChanged, this, [this](int sliderVal) {
            if (m_syncingPlayhead || !m_currentFault.has_value()) {
                return;
            }
            const qint64 tsMs = sliderValueToTimestamp(sliderVal);
            setPlayheadTimestamp(tsMs, true);
        });

        connect(m_eventFilterCombo, &FluentQt::ComboBox::currentIndexChanged, this,
                [this](int) { applyEventFilters(); });
        connect(m_eventSearchEdit, &QLineEdit::textChanged, this, [this](const QString &) { applyEventFilters(); });
        connect(m_eventsTable, &QTableWidget::currentCellChanged, this,
                [this](int currentRow, int, int, int) {
                    if (m_syncingPlayhead || !m_currentFault.has_value()) {
                        return;
                    }
                    if (currentRow < 0 || currentRow >= m_eventsTable->rowCount()) {
                        return;
                    }
                    const auto *item = m_eventsTable->item(currentRow, 0);
                    if (!item) {
                        return;
                    }
                    const int evIdx = item->data(Qt::UserRole).toInt();
                    if (evIdx >= 0 && evIdx < m_currentEvents.size()) {
                        pausePlayback();
                        setPlayheadTimestamp(m_currentEvents.at(evIdx).timestampMs, false);
                    }
                });
        connect(m_eventsTable, &QTableWidget::cellClicked, this, [this](int row, int) {
            if (m_syncingPlayhead || !m_currentFault.has_value() || row < 0 || row >= m_eventsTable->rowCount()) {
                return;
            }
            const auto *item = m_eventsTable->item(row, 0);
            if (!item) {
                return;
            }
            const int evIdx = item->data(Qt::UserRole).toInt();
            if (evIdx >= 0 && evIdx < m_currentEvents.size()) {
                pausePlayback();
                setPlayheadTimestamp(m_currentEvents.at(evIdx).timestampMs, false);
            }
        });

        updatePlaybackControlStates();
        return tab;
    }

    // --- Tab 0 logic ---

    void populateConfigPointsTable()
    {
        const QSignalBlocker blocker(m_configPointsTable);
        m_configPointsTable->setRowCount(int(m_pointRows.size()));
        for (int row = 0; row < m_pointRows.size(); ++row) {
            const auto &meta = m_pointRows.at(row);
            auto *checkItem = new QTableWidgetItem;
            checkItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            checkItem->setCheckState(Qt::Unchecked);
            checkItem->setData(Qt::UserRole, meta.name);
            m_configPointsTable->setItem(row, 0, checkItem);

            auto *nameItem = new QTableWidgetItem(meta.name);
            nameItem->setToolTip(meta.name);
            m_configPointsTable->setItem(row, 1, nameItem);

            auto *groupItem = new QTableWidgetItem(meta.group);
            groupItem->setToolTip(meta.group);
            m_configPointsTable->setItem(row, 2, groupItem);

            m_configPointsTable->setItem(row, 3, new QTableWidgetItem(meta.unit));
        }
    }

    void loadConfigToUi()
    {
        if (!m_recorder) {
            return;
        }
        m_loadingConfig = true;
        const FaultRecorder::Config cfg = m_recorder->config();

        m_preTriggerSpin->setValue(std::clamp(cfg.preTriggerSec, 1, 600));
        m_postTriggerSpin->setValue(std::clamp(cfg.postTriggerSec, 1, 600));
        m_sampleIntervalSpin->setValue(std::clamp(cfg.sampleIntervalMs, 20, 5000));
        m_autoArmCheck->setChecked(cfg.autoArmOnStart);
        m_triggerOnAlarmCheck->setChecked(cfg.triggerOnAlarm);
        const int lvlIdx = m_minAlarmLevelCombo->findData(std::clamp(cfg.minAlarmLevel, 1, 3));
        m_minAlarmLevelCombo->setCurrentIndex(lvlIdx >= 0 ? lvlIdx : 0);
        m_triggerConditionEdit->setText(cfg.triggerCondition);
        m_capturePacketsCheck->setChecked(cfg.capturePackets);
        m_captureAlarmsCheck->setChecked(cfg.captureAlarms);
        m_captureOpsCheck->setChecked(cfg.captureOperations);
        m_captureVisionCheck->setChecked(cfg.captureVision);
        m_outputDirEdit->setText(cfg.outputDir);
        m_allPointsCheck->setChecked(cfg.recordAllPoints);

        const QSet<QString> selectedSet(cfg.selectedPoints.cbegin(), cfg.selectedPoints.cend());
        {
            const QSignalBlocker blocker(m_configPointsTable);
            for (int row = 0; row < m_configPointsTable->rowCount(); ++row) {
                if (auto *item = m_configPointsTable->item(row, 0)) {
                    const QString name = item->data(Qt::UserRole).toString();
                    item->setCheckState(selectedSet.contains(name) ? Qt::Checked : Qt::Unchecked);
                }
            }
        }

        m_loadingConfig = false;
        updateConfigControlStates();
    }

    FaultRecorder::Config collectConfigFromUi() const
    {
        FaultRecorder::Config cfg = m_recorder ? m_recorder->config() : FaultRecorder::Config{};
        cfg.preTriggerSec = m_preTriggerSpin->value();
        cfg.postTriggerSec = m_postTriggerSpin->value();
        cfg.sampleIntervalMs = m_sampleIntervalSpin->value();
        cfg.autoArmOnStart = m_autoArmCheck->isChecked();
        cfg.triggerOnAlarm = m_triggerOnAlarmCheck->isChecked();
        cfg.minAlarmLevel = m_minAlarmLevelCombo->currentData().toInt();
        cfg.triggerCondition = m_triggerConditionEdit->text().trimmed();
        cfg.capturePackets = m_capturePacketsCheck->isChecked();
        cfg.captureAlarms = m_captureAlarmsCheck->isChecked();
        cfg.captureOperations = m_captureOpsCheck->isChecked();
        cfg.captureVision = m_captureVisionCheck->isChecked();
        cfg.outputDir = m_outputDirEdit->text().trimmed();
        cfg.recordAllPoints = m_allPointsCheck->isChecked();
        cfg.selectedPoints.clear();
        for (int row = 0; row < m_configPointsTable->rowCount(); ++row) {
            const auto *item = m_configPointsTable->item(row, 0);
            if (item && item->checkState() == Qt::Checked) {
                cfg.selectedPoints.append(item->data(Qt::UserRole).toString());
            }
        }
        return cfg;
    }

    void pushConfigIfDisarmed()
    {
        if (m_loadingConfig || m_authorizingConfig || !m_recorder || m_recorder->isArmed()) {
            return;
        }
        const FaultRecorder::Config nextCfg = collectConfigFromUi();
        if (nextCfg.toJson() == m_recorder->config().toJson()) {
            return;
        }
        if (m_context) {
            QPointer<FaultRecorderWindow> self(this);
            const QScopedValueRollback<bool> guard(m_authorizingConfig, true);
            if (!m_context->authorizeRoleAction(AccessRole::Engineer, QStringLiteral("fault_recorder_config"),
                                                QStringLiteral("FaultRecorder"), tr("录波配置与实时监测"), this)) {
                if (self) {
                    loadConfigToUi();
                }
                return;
            }
            if (!self || !m_recorder || m_recorder->isArmed()) {
                return;
            }
        }
        m_recorder->setConfig(nextCfg);
        if (m_context) {
            m_context->recordAuditEvent(QStringLiteral("fault_recorder_config"), QStringLiteral("FaultRecorder"),
                                        QString(),
                                        QStringLiteral("pre=%1s,post=%2s")
                                            .arg(nextCfg.preTriggerSec)
                                            .arg(nextCfg.postTriggerSec),
                                        WriteOutcome::Acknowledged);
        }
    }

    void updateConfigControlStates()
    {
        const bool editable = !m_recorder || !m_recorder->isArmed();
        const bool alarmEnabled = m_triggerOnAlarmCheck && m_triggerOnAlarmCheck->isChecked();
        const bool customPoints = m_allPointsCheck && !m_allPointsCheck->isChecked();

        m_preTriggerSpin->setEnabled(editable);
        m_postTriggerSpin->setEnabled(editable);
        m_sampleIntervalSpin->setEnabled(editable);
        m_autoArmCheck->setEnabled(editable);
        m_triggerOnAlarmCheck->setEnabled(editable);
        m_minAlarmLevelCombo->setEnabled(editable && alarmEnabled);
        m_triggerConditionEdit->setEnabled(editable);
        m_capturePacketsCheck->setEnabled(editable);
        m_captureAlarmsCheck->setEnabled(editable);
        m_captureOpsCheck->setEnabled(editable);
        m_captureVisionCheck->setEnabled(editable);
        m_outputDirEdit->setEnabled(editable);
        m_browseDirButton->setEnabled(editable);
        m_allPointsCheck->setEnabled(editable);
        m_pointSearchEdit->setEnabled(editable);
        m_selectAllPointsBtn->setEnabled(editable && customPoints);
        m_clearPointsBtn->setEnabled(editable && customPoints);
        m_configPointsTable->setEnabled(editable && customPoints);
    }

    void updateMonitorUi()
    {
        const bool armed = m_recorder && m_recorder->isArmed();
        if (m_armButton) {
            m_armButton->setText(armed ? tr("停止监测") : tr("开启待命监测"));
            m_armButton->setIcon(FluentQt::icon(armed ? FluentQt::FluentIcon::Pause : FluentQt::FluentIcon::Play));
        }
        updateConfigControlStates();
        updateStatusBanner();
    }

    void updateStatusBanner()
    {
        if (!m_recorder || !m_statusBadge || !m_statusLabel || !m_statsCaption) {
            return;
        }
        const FaultRecorder::Status st = m_recorder->status();
        using FluentQt::FluentSystemColor;
        using FluentQt::Theme;

        const double spanSec = double(st.bufferedSpanMs) / 1000.0;
        if (st.state == FaultRecorder::State::CapturingPost) {
            m_statusBadge->setText(tr("故障后采集中"));
            m_statusBadge->setLevel(FluentQt::InfoLevel::Warning);
            m_statusLabel->setText(tr("故障后采集中 · %1").arg(st.activeTriggerSummary));
            m_statusLabel->setTextColor(FluentQt::color(FluentSystemColor::CautionForeground, Theme::Light),
                                        FluentQt::color(FluentSystemColor::CautionForeground, Theme::Dark));
        } else if (st.state == FaultRecorder::State::Armed) {
            m_statusBadge->setText(tr("待命监测中"));
            m_statusBadge->setLevel(FluentQt::InfoLevel::Success);
            m_statusLabel->setText(tr("待命监测中 · 环形缓冲已就绪"));
            m_statusLabel->setTextColor(FluentQt::color(FluentSystemColor::SuccessForeground, Theme::Light),
                                        FluentQt::color(FluentSystemColor::SuccessForeground, Theme::Dark));
        } else {
            m_statusBadge->setText(tr("未启用"));
            m_statusBadge->setLevel(st.lastError.isEmpty() ? FluentQt::InfoLevel::Info : FluentQt::InfoLevel::Error);
            m_statusLabel->setText(tr("未启用"));
            if (!st.lastError.isEmpty()) {
                m_statusLabel->setTextColor(FluentQt::color(FluentSystemColor::CriticalForeground, Theme::Light),
                                            FluentQt::color(FluentSystemColor::CriticalForeground, Theme::Dark));
            } else {
                m_statusLabel->setTextColor(QColor(0x545454), QColor(0xC4C4C4));
            }
        }

        QString caption = tr("缓冲时长 %1s · 帧数 %2 · 事件 %3 · 已捕获故障 %4 次")
                              .arg(QString::number(spanSec, 'f', 1))
                              .arg(st.bufferedFrameCount)
                              .arg(st.bufferedEventCount)
                              .arg(st.capturedFaultCount);
        if (!st.lastError.isEmpty()) {
            caption += QStringLiteral("  |  ") + tr("最近错误：%1").arg(st.lastError);
        }
        m_statsCaption->setText(caption);
    }

    void toggleArmed()
    {
        if (!m_recorder) {
            return;
        }
        if (m_recorder->isArmed()) {
            if (m_context) {
                QPointer<FaultRecorderWindow> self(this);
                if (!m_context->authorizeRoleAction(AccessRole::Engineer, QStringLiteral("fault_recorder_disarm"),
                                                    QStringLiteral("FaultRecorder"), tr("停止监测"), this)) {
                    return;
                }
                if (!self || !m_recorder) {
                    return;
                }
            }
            m_recorder->setArmed(false);
            if (m_context) {
                m_context->recordAuditEvent(QStringLiteral("fault_recorder_disarm"), QStringLiteral("FaultRecorder"),
                                            QStringLiteral("armed"), QStringLiteral("disarmed"),
                                            WriteOutcome::Acknowledged);
            }
            updateMonitorUi();
            syncStatusTimerState();
            return;
        }

        const FaultRecorder::Config cfg = collectConfigFromUi();
        if (!cfg.triggerCondition.isEmpty()) {
            bool validExpr = false;
            Expression::references(cfg.triggerCondition, &validExpr);
            if (!validExpr) {
                FluentQt::InfoBar::warning(tr("无法开启监测"), tr("自定义触发条件表达式无效，请检查语法"),
                                           Qt::Horizontal, true, 3500, FluentQt::InfoBarPosition::TopRight, this);
                return;
            }
        }
        const bool configChanged = cfg.toJson() != m_recorder->config().toJson();
        if (configChanged && m_context) {
            QPointer<FaultRecorderWindow> self(this);
            const QScopedValueRollback<bool> guard(m_authorizingConfig, true);
            if (!m_context->authorizeRoleAction(AccessRole::Engineer, QStringLiteral("fault_recorder_config"),
                                                QStringLiteral("FaultRecorder"), tr("录波配置与实时监测"), this)) {
                if (self) {
                    loadConfigToUi();
                }
                return;
            }
            if (!self || !m_recorder) {
                return;
            }
        }
        if (m_context) {
            QPointer<FaultRecorderWindow> self(this);
            if (!m_context->authorizeRoleAction(AccessRole::Operator, QStringLiteral("fault_recorder_arm"),
                                                QStringLiteral("FaultRecorder"), tr("开启待命监测"), this)) {
                return;
            }
            if (!self || !m_recorder) {
                return;
            }
        }
        if (configChanged) {
            m_recorder->setConfig(cfg);
            if (m_context) {
                m_context->recordAuditEvent(QStringLiteral("fault_recorder_config"), QStringLiteral("FaultRecorder"),
                                            QString(),
                                            QStringLiteral("pre=%1s,post=%2s")
                                                .arg(cfg.preTriggerSec)
                                                .arg(cfg.postTriggerSec),
                                            WriteOutcome::Acknowledged);
            }
        }

        QString err;
        const bool ok = m_recorder->setArmed(true, &err);
        if (m_context) {
            m_context->recordAuditEvent(QStringLiteral("fault_recorder_arm"), QStringLiteral("FaultRecorder"),
                                        QStringLiteral("disarmed"),
                                        ok ? QStringLiteral("armed") : QStringLiteral("failed"),
                                        ok ? WriteOutcome::Acknowledged : WriteOutcome::Failed, err);
        }
        if (!ok) {
            updateMonitorUi();
            return;
        }
        updateMonitorUi();
        syncStatusTimerState();
    }

    void triggerManualCapture()
    {
        if (!m_recorder) {
            return;
        }
        FaultRecorder::Config cfg;
        bool configChanged = false;
        if (!m_recorder->isArmed()) {
            cfg = collectConfigFromUi();
            configChanged = cfg.toJson() != m_recorder->config().toJson();
            if (configChanged && m_context) {
                QPointer<FaultRecorderWindow> self(this);
                const QScopedValueRollback<bool> guard(m_authorizingConfig, true);
                if (!m_context->authorizeRoleAction(AccessRole::Engineer, QStringLiteral("fault_recorder_config"),
                                                    QStringLiteral("FaultRecorder"), tr("录波配置与实时监测"), this)) {
                    if (self) {
                        loadConfigToUi();
                    }
                    return;
                }
                if (!self || !m_recorder) {
                    return;
                }
            }
        }
        if (m_context) {
            QPointer<FaultRecorderWindow> self(this);
            if (!m_context->authorizeRoleAction(AccessRole::Operator, QStringLiteral("fault_recorder_trigger"),
                                                QStringLiteral("FaultRecorder"), tr("立即手动录波"), this)) {
                return;
            }
            if (!self || !m_recorder) {
                return;
            }
        }
        if (!m_recorder->isArmed() && configChanged) {
            m_recorder->setConfig(cfg);
            if (m_context) {
                m_context->recordAuditEvent(QStringLiteral("fault_recorder_config"), QStringLiteral("FaultRecorder"),
                                            QString(),
                                            QStringLiteral("pre=%1s,post=%2s")
                                                .arg(cfg.preTriggerSec)
                                                .arg(cfg.postTriggerSec),
                                            WriteOutcome::Acknowledged);
            }
        }
        QString err;
        const bool ok = m_recorder->triggerManual(tr("界面手动触发"), &err);
        if (m_context) {
            m_context->recordAuditEvent(QStringLiteral("fault_recorder_trigger"), QStringLiteral("FaultRecorder"),
                                        QString(), ok ? QStringLiteral("triggered") : QStringLiteral("failed"),
                                        ok ? WriteOutcome::Acknowledged : WriteOutcome::Failed, err);
        }
        if (!ok) {
            updateMonitorUi();
            return;
        }
        updateMonitorUi();
        syncStatusTimerState();
        FluentQt::InfoBar::info(tr("已触发故障录波"), tr("正在采集故障后窗口数据，完成后将自动保存"), Qt::Horizontal,
                                true, 3000, FluentQt::InfoBarPosition::TopRight, this);
    }

    void browseOutputDirectory()
    {
        QString startDir = m_outputDirEdit->text().trimmed();
        if (startDir.isEmpty() && m_recorder) {
            startDir = m_recorder->effectiveOutputDir();
        }
        QPointer<FaultRecorderWindow> self(this);
        const QString chosen = QFileDialog::getExistingDirectory(this, tr("选择故障录波输出目录"), startDir);
        if (!self || chosen.isEmpty()) {
            return;
        }
        m_outputDirEdit->setText(chosen);
        pushConfigIfDisarmed();
        updateStatusBanner();
    }

    void filterConfigPointsTable(const QString &query)
    {
        const QString term = query.trimmed();
        for (int row = 0; row < m_pointRows.size() && row < m_configPointsTable->rowCount(); ++row) {
            const auto &meta = m_pointRows.at(row);
            const bool match = term.isEmpty() || meta.name.contains(term, Qt::CaseInsensitive) ||
                               meta.group.contains(term, Qt::CaseInsensitive) ||
                               meta.unit.contains(term, Qt::CaseInsensitive);
            m_configPointsTable->setRowHidden(row, !match);
        }
    }

    void setVisibleConfigPointsChecked(bool checked)
    {
        {
            const QSignalBlocker blocker(m_configPointsTable);
            for (int row = 0; row < m_configPointsTable->rowCount(); ++row) {
                if (m_configPointsTable->isRowHidden(row)) {
                    continue;
                }
                if (auto *item = m_configPointsTable->item(row, 0)) {
                    item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
                }
            }
        }
        pushConfigIfDisarmed();
    }

    // --- Tab 1 logic: Fault Playback & Multi-Source Analysis ---

    QString activeDbPath() const
    {
        return m_recorder ? m_recorder->effectiveSqlitePath() : QString();
    }

    qint64 currentFaultId() const
    {
        return m_currentFault.has_value() ? m_currentFault->id : 0;
    }

    void onPlaybackTabActivated()
    {
        reloadFaultRecords(currentFaultId());
    }

    void reloadFaultRecords(qint64 preferredFaultId)
    {
        const QString dbPath = activeDbPath();
        QString err;
        const QList<FaultRecordSummary> records =
            dbPath.isEmpty() ? QList<FaultRecordSummary>{} : HistoryStore::listFaultRecords(dbPath, &err);
        if (!err.isEmpty()) {
            FluentQt::InfoBar::error(tr("读取故障记录失败"), err, Qt::Horizontal, true, 4000,
                                     FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        m_reloadingRecords = true;
        m_faultRecords = records;

        int selectRow = -1;
        {
            const QSignalBlocker blocker(m_faultRecordsTable);
            m_faultRecordsTable->setRowCount(int(m_faultRecords.size()));
            for (int row = 0; row < m_faultRecords.size(); ++row) {
                const FaultRecordSummary &rec = m_faultRecords.at(row);
                const QString tsText = QDateTime::fromMSecsSinceEpoch(rec.triggerAtMs)
                                           .toString(QStringLiteral("MM-dd HH:mm:ss"));
                const QString summaryText = rec.triggerSummary.isEmpty() ? rec.triggerSource : rec.triggerSummary;
                const double spanSec = std::max(0.0, double(rec.endAtMs - rec.startAtMs) / 1000.0);
                const QString winText = QStringLiteral("%1s").arg(QString::number(spanSec, 'f', 1));

                auto *tsItem = new QTableWidgetItem(tsText);
                tsItem->setToolTip(formatDateTimeSec(rec.triggerAtMs));
                tsItem->setData(Qt::UserRole, QVariant::fromValue<qint64>(rec.id));
                m_faultRecordsTable->setItem(row, 0, tsItem);

                auto *sumItem = new QTableWidgetItem(summaryText);
                QString sumTip = QStringLiteral("%1 · %2").arg(rec.triggerSource, rec.triggerSummary);
                if (rec.keyframeCount > 0) {
                    sumTip += QStringLiteral(" · ") + tr("视觉关键帧 %1 张").arg(rec.keyframeCount);
                }
                sumItem->setToolTip(sumTip);
                m_faultRecordsTable->setItem(row, 1, sumItem);

                auto *winItem = new QTableWidgetItem(winText);
                winItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                m_faultRecordsTable->setItem(row, 2, winItem);

                if (preferredFaultId > 0 && rec.id == preferredFaultId) {
                    selectRow = row;
                }
            }
            if (selectRow < 0 && !m_faultRecords.isEmpty()) {
                selectRow = 0;
            }
            if (selectRow >= 0) {
                m_faultRecordsTable->selectRow(selectRow);
                m_faultRecordsTable->setCurrentCell(selectRow, 0);
            }
        }
        m_reloadingRecords = false;

        if (selectRow >= 0 && selectRow < m_faultRecords.size()) {
            loadFaultRecord(m_faultRecords.at(selectRow));
        } else {
            clearPlaybackSelection();
        }
    }

    void clearPlaybackSelection()
    {
        pausePlayback();
        m_currentFault.reset();
        m_currentPointNames.clear();
        m_currentSeries.clear();
        m_currentEvents.clear();
        m_currentKeyframes.clear();
        m_activeCameraKeyframeIndices.clear();
        m_annotatedKeyframeCache.clear();
        m_annotatedKeyframeCacheOrder.clear();
        m_activeKeyframeIndex = -1;
        rebuildVisionPanel();
        rebuildPointCheckStrip({});
        if (m_waveformPlot) {
            m_waveformPlot->clearPlayhead();
            m_waveformPlot->setFaultData(0, 0, 0, {});
        }
        if (m_eventsTable) {
            const QSignalBlocker blocker(m_eventsTable);
            m_eventsTable->setRowCount(0);
        }
        if (m_snapshotLabel) {
            m_snapshotLabel->setText(tr("暂无故障记录，请先在配置页开启监测或点击立即手动录波"));
        }
        if (m_playheadLabel) {
            m_playheadLabel->setText(QStringLiteral("—"));
        }
        updatePlaybackControlStates();
    }

    void loadFaultRecord(const FaultRecordSummary &rec)
    {
        pausePlayback();
        m_currentFault = rec;

        const QString dbPath = activeDbPath();
        QString ptErr;
        m_currentPointNames = HistoryStore::listSessionPoints(dbPath, rec.sessionId, &ptErr);

        QString evErr;
        m_currentEvents = HistoryStore::queryFaultEvents(dbPath, rec.id, &evErr);

        QString kfErr;
        m_currentKeyframes = HistoryStore::queryFaultKeyframes(dbPath, rec.id, &kfErr);
        m_annotatedKeyframeCache.clear();
        m_annotatedKeyframeCacheOrder.clear();
        m_activeKeyframeIndex = -1;

        // Compute effective timeline window covering samples, events, and vision keyframes.
        m_windowStartMs = rec.startAtMs > 0 ? rec.startAtMs : rec.triggerAtMs;
        m_windowEndMs = rec.endAtMs >= m_windowStartMs ? rec.endAtMs : rec.triggerAtMs;
        for (const FaultEventRow &ev : std::as_const(m_currentEvents)) {
            m_windowStartMs = std::min(m_windowStartMs, ev.timestampMs);
            m_windowEndMs = std::max(m_windowEndMs, ev.timestampMs);
        }
        for (const FaultKeyframeRow &kf : std::as_const(m_currentKeyframes)) {
            if (kf.timestampMs > 0) {
                m_windowStartMs = std::min(m_windowStartMs, kf.timestampMs);
                m_windowEndMs = std::max(m_windowEndMs, kf.timestampMs);
            }
        }
        if (m_windowEndMs <= m_windowStartMs) {
            m_windowStartMs = rec.triggerAtMs - 1000;
            m_windowEndMs = rec.triggerAtMs + 1000;
        }

        rebuildPointCheckStrip(m_currentPointNames);
        reloadSelectedWaveforms();
        populateEventsTable();
        rebuildVisionPanel();

        const qint64 spanMs = std::max<qint64>(10, m_windowEndMs - m_windowStartMs);
        const qint64 rawMaxTick = (spanMs * qint64(kSliderTicksPerSecond)) / 1000LL;
        const int maxTick = int(std::clamp<qint64>(rawMaxTick, 1, 1000000000LL));
        {
            const QSignalBlocker blocker(m_timelineSlider);
            m_timelineSlider->setRange(0, maxTick);
        }

        setPlayheadTimestamp(rec.triggerAtMs, true);
        updatePlaybackControlStates();
    }

    void rebuildPointCheckStrip(const QStringList &pointNames)
    {
        m_pointChecks.clear();
        while (QLayoutItem *child = m_pointStripLayout->takeAt(0)) {
            if (QWidget *w = child->widget()) {
                w->deleteLater();
            }
            delete child;
        }

        if (pointNames.isEmpty()) {
            m_pointStripLayout->addWidget(new FluentQt::CaptionLabel(tr("无波形数据点"), m_pointStripHost));
            m_pointStripLayout->addStretch(1);
            return;
        }

        for (int i = 0; i < pointNames.size(); ++i) {
            const QString &name = pointNames.at(i);
            auto *cb = new FluentQt::CheckBox(name, m_pointStripHost);
            cb->setChecked(i < kDefaultCheckedWaveformPoints);
            connect(cb, &QCheckBox::toggled, this, [this](bool) { reloadSelectedWaveforms(); });
            m_pointStripLayout->addWidget(cb);
            m_pointChecks.append(cb);
        }
        m_pointStripLayout->addStretch(1);
    }

    QStringList checkedWaveformPoints() const
    {
        QStringList selected;
        for (const QPointer<FluentQt::CheckBox> &cb : std::as_const(m_pointChecks)) {
            if (cb && cb->isChecked()) {
                selected.append(cb->text());
            }
        }
        return selected;
    }

    void reloadSelectedWaveforms()
    {
        m_currentSeries.clear();
        if (!m_currentFault.has_value()) {
            if (m_waveformPlot) {
                m_waveformPlot->setFaultData(0, 0, 0, {});
            }
            return;
        }

        const QStringList points = checkedWaveformPoints();
        if (!points.isEmpty()) {
            QString err;
            m_currentSeries = HistoryStore::querySeries(activeDbPath(), m_currentFault->sessionId, points, 0, 0,
                                                        kQueryMaxBuckets, &err);
        }

        if (m_waveformPlot) {
            m_waveformPlot->setFaultData(m_currentFault->triggerAtMs, m_windowStartMs, m_windowEndMs, m_currentSeries);
            const qreal deltaSec = qreal(m_playheadMs - m_currentFault->triggerAtMs) / 1000.0;
            m_waveformPlot->setPlayheadSec(deltaSec);
        }
        updatePointSnapshotReadout();
    }

    void populateEventsTable()
    {
        const QSignalBlocker blocker(m_eventsTable);
        m_eventsTable->setRowCount(int(m_currentEvents.size()));
        const qint64 trigMs = m_currentFault.has_value() ? m_currentFault->triggerAtMs : 0;

        for (int row = 0; row < m_currentEvents.size(); ++row) {
            const FaultEventRow &ev = m_currentEvents.at(row);
            const qreal deltaSec = qreal(ev.timestampMs - trigMs) / 1000.0;
            const QString detailText =
                ev.detail.isEmpty() ? ev.summary
                                    : (ev.summary.isEmpty() ? ev.detail
                                                            : QStringLiteral("%1 — %2").arg(ev.summary, ev.detail));

            auto *dtItem = new QTableWidgetItem(formatDeltaSec(deltaSec, 3));
            dtItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            dtItem->setData(Qt::UserRole, row);
            m_eventsTable->setItem(row, 0, dtItem);

            m_eventsTable->setItem(row, 1, new QTableWidgetItem(formatTimeMs(ev.timestampMs)));
            m_eventsTable->setItem(row, 2, new QTableWidgetItem(FaultRecorder::eventKindLabel(ev.kind)));
            m_eventsTable->setItem(row, 3, new QTableWidgetItem(ev.source));

            auto *detItem = new QTableWidgetItem(detailText);
            detItem->setToolTip(detailText);
            m_eventsTable->setItem(row, 4, detItem);
        }

        applyEventFilters();
    }

    void applyEventFilters()
    {
        if (!m_eventsTable) {
            return;
        }
        const int kindFilter = m_eventFilterCombo ? m_eventFilterCombo->currentData().toInt() : -1;
        const QString query = m_eventSearchEdit ? m_eventSearchEdit->text().trimmed() : QString();

        for (int row = 0; row < m_currentEvents.size() && row < m_eventsTable->rowCount(); ++row) {
            const FaultEventRow &ev = m_currentEvents.at(row);
            bool visible = (kindFilter < 0) || (int(ev.kind) == kindFilter);
            if (visible && !query.isEmpty()) {
                visible = ev.source.contains(query, Qt::CaseInsensitive) ||
                          ev.summary.contains(query, Qt::CaseInsensitive) ||
                          ev.detail.contains(query, Qt::CaseInsensitive);
            }
            m_eventsTable->setRowHidden(row, !visible);
        }
    }

    qint64 sliderValueToTimestamp(int value) const
    {
        const int maxTick = std::max(1, m_timelineSlider ? m_timelineSlider->maximum() : 1);
        const double ratio = std::clamp(double(value) / double(maxTick), 0.0, 1.0);
        return m_windowStartMs + qRound64(ratio * double(m_windowEndMs - m_windowStartMs));
    }

    int timestampToSliderValue(qint64 tsMs) const
    {
        const int maxTick = std::max(1, m_timelineSlider ? m_timelineSlider->maximum() : 1);
        const qint64 span = std::max<qint64>(1, m_windowEndMs - m_windowStartMs);
        const double ratio = std::clamp(double(tsMs - m_windowStartMs) / double(span), 0.0, 1.0);
        return int(std::clamp<qint64>(qRound64(ratio * double(maxTick)), 0, qint64(maxTick)));
    }

    void setCursorOffsetSec(double offsetSec)
    {
        if (!m_currentFault.has_value()) {
            return;
        }
        const qint64 tsMs = m_currentFault->triggerAtMs + qRound64(offsetSec * 1000.0);
        setPlayheadTimestamp(tsMs, true);
    }

    QImage annotatedKeyframeImage(int keyframeIdx)
    {
        if (keyframeIdx < 0 || keyframeIdx >= m_currentKeyframes.size()) {
            return {};
        }
        auto it = m_annotatedKeyframeCache.constFind(keyframeIdx);
        if (it != m_annotatedKeyframeCache.cend()) {
            return *it;
        }
        const FaultKeyframeRow &kf = m_currentKeyframes.at(keyframeIdx);
        QJsonObject overlay = QJsonDocument::fromJson(kf.overlayJson.toUtf8()).object();
        if (overlay.value(QStringLiteral("title")).toString().trimmed().isEmpty()) {
            overlay.insert(QStringLiteral("title"), kf.cameraTitle.isEmpty() ? kf.cameraId : kf.cameraTitle);
        }
        if (overlay.value(QStringLiteral("timestampMs")).toVariant().toLongLong() <= 0) {
            overlay.insert(QStringLiteral("timestampMs"), kf.timestampMs);
        }
        const QImage raw = decodeSafeRasterImage(kf.jpegBytes, QByteArrayLiteral("jpeg"));
        const QImage annotated = VisionViewWidget::renderAnnotatedImage(raw, overlay);
        while (m_annotatedKeyframeCache.size() >= kMaxAnnotatedKeyframeCacheEntries &&
               !m_annotatedKeyframeCacheOrder.isEmpty()) {
            const int evictKey = m_annotatedKeyframeCacheOrder.takeFirst();
            m_annotatedKeyframeCache.remove(evictKey);
        }
        m_annotatedKeyframeCache.insert(keyframeIdx, annotated);
        m_annotatedKeyframeCacheOrder.append(keyframeIdx);
        return annotated;
    }

    void clearVisionThumbnails()
    {
        m_activeCameraKeyframeIndices.clear();
        m_visionThumbButtons.clear();
        m_activeKeyframeIndex = -1;
        if (m_visionThumbLayout) {
            while (QLayoutItem *item = m_visionThumbLayout->takeAt(0)) {
                if (QWidget *w = item->widget()) {
                    w->deleteLater();
                }
                delete item;
            }
        }
    }

    void rebuildVisionPanel()
    {
        if (!m_visionCard) {
            return;
        }
        if (m_currentKeyframes.isEmpty()) {
            m_visionCard->setVisible(false);
            clearVisionThumbnails();
            if (m_visionCameraCombo) {
                const QSignalBlocker blocker(m_visionCameraCombo);
                m_visionCameraCombo->clear();
                m_visionCameraCombo->setVisible(false);
            }
            if (m_visionPreview) {
                m_visionPreview->setImage({});
            }
            if (m_visionMetaLabel) {
                m_visionMetaLabel->clear();
            }
            return;
        }

        QStringList cameraIds;
        QHash<QString, QString> cameraTitles;
        for (const FaultKeyframeRow &kf : std::as_const(m_currentKeyframes)) {
            if (!cameraTitles.contains(kf.cameraId)) {
                cameraIds.append(kf.cameraId);
                cameraTitles.insert(kf.cameraId, kf.cameraTitle.isEmpty() ? kf.cameraId : kf.cameraTitle);
            }
        }

        {
            const QSignalBlocker blocker(m_visionCameraCombo);
            m_visionCameraCombo->clear();
            for (const QString &camId : std::as_const(cameraIds)) {
                m_visionCameraCombo->addItem(cameraTitles.value(camId), QIcon(), camId);
            }
            m_visionCameraCombo->setCurrentIndex(0);
            m_visionCameraCombo->setVisible(cameraIds.size() > 1);
        }

        m_visionCard->setVisible(true);
        rebuildVisionCameraThumbnails();
    }

    void rebuildVisionCameraThumbnails()
    {
        clearVisionThumbnails();
        if (m_currentKeyframes.isEmpty() || !m_visionThumbLayout) {
            return;
        }

        const QString selectedCam = m_visionCameraCombo && m_visionCameraCombo->count() > 0
                                        ? m_visionCameraCombo->currentData().toString()
                                        : m_currentKeyframes.first().cameraId;
        for (int i = 0; i < m_currentKeyframes.size(); ++i) {
            if (m_currentKeyframes.at(i).cameraId == selectedCam) {
                m_activeCameraKeyframeIndices.append(i);
            }
        }
        std::stable_sort(m_activeCameraKeyframeIndices.begin(), m_activeCameraKeyframeIndices.end(),
                         [this](int a, int b) {
                             return m_currentKeyframes.at(a).timestampMs < m_currentKeyframes.at(b).timestampMs;
                         });

        for (int kfIdx : std::as_const(m_activeCameraKeyframeIndices)) {
            const FaultKeyframeRow &kf = m_currentKeyframes.at(kfIdx);
            const QImage thumbImg = annotatedKeyframeImage(kfIdx);
            const QImage scaledThumb =
                thumbImg.isNull() ? QImage() : thumbImg.scaled(84, 52, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            const QString label = kf.roleTag.isEmpty() ? formatTimeMs(kf.timestampMs) : kf.roleTag;
            auto *btn = new VisionThumbButton(scaledThumb, label, m_visionThumbHost);
            btn->setProperty("faultKeyframeIndex", kfIdx);
            if (m_currentFault.has_value()) {
                const double relSec = double(kf.timestampMs - m_currentFault->triggerAtMs) / 1000.0;
                btn->setToolTip(QStringLiteral("%1 (%2)").arg(formatDeltaSec(relSec, 3), formatTimeMs(kf.timestampMs)));
            }
            connect(btn, &QPushButton::clicked, this, [this, kfIdx]() {
                if (!m_currentFault.has_value() || kfIdx < 0 || kfIdx >= m_currentKeyframes.size()) {
                    return;
                }
                pausePlayback();
                const qint64 tsMs = m_currentKeyframes.at(kfIdx).timestampMs;
                setCursorOffsetSec(double(tsMs - m_currentFault->triggerAtMs) / 1000.0);
            });
            m_visionThumbLayout->addWidget(btn, 0);
            m_visionThumbButtons.append(btn);
        }
        m_visionThumbLayout->addStretch(1);
    }

    void syncVisionKeyframeToPlayhead(qint64 tsMs)
    {
        if (!m_visionCard || m_visionCard->isHidden() || m_activeCameraKeyframeIndices.isEmpty()) {
            return;
        }
        // Pick the nearest keyframe at or before tsMs (falling back to the earliest keyframe if tsMs is earlier).
        int chosenIdx = m_activeCameraKeyframeIndices.first();
        for (int kfIdx : std::as_const(m_activeCameraKeyframeIndices)) {
            if (m_currentKeyframes.at(kfIdx).timestampMs <= tsMs) {
                chosenIdx = kfIdx;
            } else {
                break;
            }
        }

        for (const QPointer<QPushButton> &btn : std::as_const(m_visionThumbButtons)) {
            if (!btn) {
                continue;
            }
            const QSignalBlocker blocker(btn);
            btn->setChecked(btn->property("faultKeyframeIndex").toInt() == chosenIdx);
        }

        if (m_activeKeyframeIndex == chosenIdx) {
            return;
        }
        m_activeKeyframeIndex = chosenIdx;
        const FaultKeyframeRow &kf = m_currentKeyframes.at(chosenIdx);
        if (m_visionPreview) {
            m_visionPreview->setImage(annotatedKeyframeImage(chosenIdx));
        }
        if (m_visionMetaLabel) {
            const QJsonObject overlay = QJsonDocument::fromJson(kf.overlayJson.toUtf8()).object();
            const QString verdict = overlay.value(QStringLiteral("verdictText")).toString().isEmpty()
                                        ? overlay.value(QStringLiteral("verdict")).toString()
                                        : overlay.value(QStringLiteral("verdictText")).toString();
            const double deltaSec =
                m_currentFault.has_value() ? double(kf.timestampMs - m_currentFault->triggerAtMs) / 1000.0 : 0.0;
            QStringList parts;
            if (!kf.roleTag.isEmpty()) {
                parts.append(kf.roleTag);
            }
            parts.append(formatDeltaSec(deltaSec, 2));
            parts.append(formatTimeMs(kf.timestampMs));
            if (!verdict.isEmpty()) {
                parts.append(verdict);
            }
            m_visionMetaLabel->setText(parts.join(QStringLiteral(" · ")));
        }
    }

    void setPlayheadTimestamp(qint64 tsMs, bool syncEventTableSelection)
    {
        if (!m_currentFault.has_value()) {
            return;
        }
        m_playheadMs = std::clamp(tsMs, m_windowStartMs, m_windowEndMs);
        const qreal deltaSec = qreal(m_playheadMs - m_currentFault->triggerAtMs) / 1000.0;

        m_syncingPlayhead = true;
        if (m_timelineSlider) {
            const QSignalBlocker blocker(m_timelineSlider);
            m_timelineSlider->setValue(timestampToSliderValue(m_playheadMs));
        }
        if (m_waveformPlot) {
            m_waveformPlot->setPlayheadSec(deltaSec);
        }
        if (m_playheadLabel) {
            m_playheadLabel->setText(
                QStringLiteral("%1 · %2").arg(formatDeltaSec(deltaSec, 2), formatTimeMs(m_playheadMs)));
        }
        updatePointSnapshotReadout();
        syncVisionKeyframeToPlayhead(m_playheadMs);

        if (syncEventTableSelection && m_eventsTable && !m_currentEvents.isEmpty()) {
            int bestRow = -1;
            qint64 bestDist = std::numeric_limits<qint64>::max();
            for (int row = 0; row < m_currentEvents.size() && row < m_eventsTable->rowCount(); ++row) {
                if (m_eventsTable->isRowHidden(row)) {
                    continue;
                }
                const qint64 dist = std::abs(m_currentEvents.at(row).timestampMs - m_playheadMs);
                if (dist < bestDist) {
                    bestDist = dist;
                    bestRow = row;
                }
            }
            if (bestRow >= 0) {
                const QSignalBlocker blocker(m_eventsTable);
                m_eventsTable->selectRow(bestRow);
                m_eventsTable->setCurrentCell(bestRow, 0);
                if (auto *item = m_eventsTable->item(bestRow, 0)) {
                    m_eventsTable->scrollToItem(item, QAbstractItemView::PositionAtCenter);
                }
            }
        }
        m_syncingPlayhead = false;
    }

    void updatePointSnapshotReadout()
    {
        if (!m_snapshotLabel) {
            return;
        }
        if (!m_currentFault.has_value()) {
            m_snapshotLabel->setText(tr("选择左侧故障记录以回放波形与多源事件"));
            return;
        }

        const qreal deltaSec = qreal(m_playheadMs - m_currentFault->triggerAtMs) / 1000.0;
        QStringList parts;
        parts.append(QStringLiteral("Δt=%1 (%2)").arg(formatDeltaSec(deltaSec, 2), formatTimeMs(m_playheadMs)));

        for (const HistoryPointSeries &series : std::as_const(m_currentSeries)) {
            if (m_waveformPlot && !m_waveformPlot->isPointSeriesVisible(series.pointName)) {
                continue;
            }
            const auto atHead = sampleValueAtMs(series, m_playheadMs);
            const auto atZero = sampleValueAtMs(series, m_currentFault->triggerAtMs);
            if (!atHead.has_value()) {
                continue;
            }
            if (atZero.has_value()) {
                parts.append(QStringLiteral("%1: %2 (0s: %3)")
                                 .arg(series.pointName, formatNumericValue(*atHead), formatNumericValue(*atZero)));
            } else {
                parts.append(QStringLiteral("%1: %2").arg(series.pointName, formatNumericValue(*atHead)));
            }
        }
        m_snapshotLabel->setText(parts.join(QStringLiteral(" · ")));
    }

    void togglePlayback()
    {
        if (!m_currentFault.has_value()) {
            return;
        }
        if (m_playing) {
            pausePlayback();
            return;
        }
        if (m_playheadMs >= m_windowEndMs) {
            setPlayheadTimestamp(m_windowStartMs, true);
        }
        m_playing = true;
        if (m_playPauseBtn) {
            m_playPauseBtn->setText(tr("暂停"));
            m_playPauseBtn->setIcon(FluentQt::icon(FluentQt::FluentIcon::Pause));
        }
        m_playbackTimer->start(kPlaybackTimerIntervalMs);
    }

    void pausePlayback()
    {
        m_playing = false;
        if (m_playbackTimer) {
            m_playbackTimer->stop();
        }
        if (m_playPauseBtn) {
            m_playPauseBtn->setText(tr("播放"));
            m_playPauseBtn->setIcon(FluentQt::icon(FluentQt::FluentIcon::Play));
        }
    }

    void advancePlaybackTick()
    {
        if (!m_playing || !m_currentFault.has_value()) {
            pausePlayback();
            return;
        }
        const double speed = m_speedCombo ? m_speedCombo->currentData().toDouble() : 1.0;
        const qint64 stepMs = std::max<qint64>(1, qRound64(double(kPlaybackTimerIntervalMs) * speed));
        const qint64 nextMs = m_playheadMs + stepMs;
        if (nextMs >= m_windowEndMs) {
            setPlayheadTimestamp(m_windowEndMs, true);
            pausePlayback();
            return;
        }
        setPlayheadTimestamp(nextMs, true);
    }

    void stepEvent(int direction)
    {
        if (!m_currentFault.has_value() || !m_eventsTable || m_currentEvents.isEmpty()) {
            return;
        }
        pausePlayback();

        QList<int> visibleRows;
        for (int row = 0; row < m_currentEvents.size() && row < m_eventsTable->rowCount(); ++row) {
            if (!m_eventsTable->isRowHidden(row)) {
                visibleRows.append(row);
            }
        }
        if (visibleRows.isEmpty()) {
            return;
        }

        const int curRow = m_eventsTable->currentRow();
        int targetRow = visibleRows.first();
        if (direction < 0) {
            targetRow = visibleRows.first();
            for (int r : visibleRows) {
                if (r < curRow) {
                    targetRow = r;
                } else {
                    break;
                }
            }
        } else {
            targetRow = visibleRows.last();
            for (int r : visibleRows) {
                if (r > curRow) {
                    targetRow = r;
                    break;
                }
            }
        }

        {
            const QSignalBlocker blocker(m_eventsTable);
            m_eventsTable->selectRow(targetRow);
            m_eventsTable->setCurrentCell(targetRow, 0);
            if (auto *item = m_eventsTable->item(targetRow, 0)) {
                m_eventsTable->scrollToItem(item, QAbstractItemView::PositionAtCenter);
            }
        }
        setPlayheadTimestamp(m_currentEvents.at(targetRow).timestampMs, false);
    }

    void exportCurrentFaultCsv()
    {
        if (!m_currentFault.has_value()) {
            FluentQt::InfoBar::warning(tr("无法导出"), tr("请先选择一条故障录波记录"), Qt::Horizontal, true, 3000,
                                       FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        const FaultRecordSummary faultCopy = *m_currentFault;
        const QString startDir = m_recorder ? m_recorder->effectiveOutputDir() : QString();
        QPointer<FaultRecorderWindow> self(this);
        const QString dir = QFileDialog::getExistingDirectory(this, tr("选择故障录波 CSV 导出目录"), startDir);
        if (!self || dir.isEmpty()) {
            return;
        }

        const QString stamp = QDateTime::fromMSecsSinceEpoch(faultCopy.triggerAtMs)
                                  .toString(QStringLiteral("yyyyMMdd_HHmmss"));
        const QString base = QStringLiteral("fault_%1_%2").arg(faultCopy.id).arg(stamp);
        const QString wavePath = QDir(dir).filePath(base + QStringLiteral("_waveforms.csv"));
        const QString eventsPath = QDir(dir).filePath(base + QStringLiteral("_events.csv"));

        QString err;
        if (HistoryStore::exportFaultToCsv(activeDbPath(), faultCopy.id, wavePath, eventsPath, &err)) {
            FluentQt::InfoBar::success(tr("导出成功"), tr("已导出波形与事件 CSV 到 %1").arg(dir), Qt::Horizontal, true,
                                       4000, FluentQt::InfoBarPosition::TopRight, this);
        } else {
            FluentQt::InfoBar::error(tr("导出失败"), err.isEmpty() ? tr("无法写入导出文件") : err, Qt::Horizontal,
                                     true, 4000, FluentQt::InfoBarPosition::TopRight, this);
        }
    }

    void exportCurrentFaultEvidenceBundle()
    {
        if (!m_currentFault.has_value()) {
            FluentQt::InfoBar::warning(tr("无法导出"), tr("请先选择一条故障录波记录"), Qt::Horizontal, true, 3000,
                                       FluentQt::InfoBarPosition::TopRight, this);
            return;
        }

        const FaultRecordSummary faultCopy = *m_currentFault;
        const QString target = QStringLiteral("FaultRecord#%1").arg(faultCopy.id);
        QPointer<FaultRecorderWindow> self(this);
        if (m_context) {
            if (!m_context->authorizeRoleAction(AccessRole::Operator, QStringLiteral("fault_evidence_export"), target,
                                                tr("导出故障取证包"), this)) {
                return;
            }
            if (!self) {
                return;
            }
        }

        const QString startDir = m_recorder ? m_recorder->effectiveOutputDir() : QString();
        const QString dir = QFileDialog::getExistingDirectory(this, tr("选择故障取证包导出目录"), startDir);
        if (!self || dir.isEmpty()) {
            return;
        }
        if (m_context) {
            if (!m_context->authorizeRoleAction(AccessRole::Operator, QStringLiteral("fault_evidence_export"), target,
                                                tr("导出故障取证包"), this)) {
                return;
            }
            if (!self) {
                return;
            }
        }

        const QString stamp = QDateTime::fromMSecsSinceEpoch(faultCopy.triggerAtMs)
                                  .toString(QStringLiteral("yyyyMMdd_HHmmss"));
        const QString bundleDir = QDir(dir).filePath(QStringLiteral("fault_%1_%2_evidence").arg(faultCopy.id).arg(stamp));

        QString err;
        const bool ok = HistoryStore::exportFaultEvidenceBundle(activeDbPath(), faultCopy.id, bundleDir, &err);
        if (m_context) {
            m_context->recordAuditEvent(QStringLiteral("fault_evidence_export"), target, QString(),
                                        ok ? bundleDir : QStringLiteral("failed"),
                                        ok ? WriteOutcome::Acknowledged : WriteOutcome::Failed, err);
        }
        if (ok) {
            FluentQt::InfoBar::success(tr("取证包已导出"), tr("已导出完整取证包到 %1").arg(bundleDir), Qt::Horizontal,
                                       true, 4500, FluentQt::InfoBarPosition::TopRight, this);
        } else {
            FluentQt::InfoBar::error(tr("导出取证包失败"), err.isEmpty() ? tr("无法写入取证包文件") : err,
                                     Qt::Horizontal, true, 4500, FluentQt::InfoBarPosition::TopRight, this);
        }
    }

    void deleteCurrentFault()
    {
        if (!m_currentFault.has_value()) {
            return;
        }
        const qint64 idToDelete = m_currentFault->id;
        const QString target = QStringLiteral("FaultRecord#%1").arg(idToDelete);
        QPointer<FaultRecorderWindow> self(this);
        if (m_context) {
            if (!m_context->authorizeRoleAction(AccessRole::Engineer, QStringLiteral("fault_record_delete"), target,
                                                tr("删除故障录波记录？"), this)) {
                return;
            }
            if (!self) {
                return;
            }
        }
        auto *box = new FluentQt::MessageBox(
            tr("删除故障录波记录？"),
            tr("将永久删除故障记录 #%1 及其关联的波形采样与事件时间轴。").arg(idToDelete), this);
        QPointer<FluentQt::MessageBox> boxGuard(box);
        box->yesButton()->setText(tr("删除"));
        box->cancelButton()->setText(tr("取消"));
        const bool confirmed = box->exec() != 0;
        if (boxGuard)
            boxGuard->deleteLater();
        if (!self || !confirmed) {
            return;
        }
        if (m_context) {
            if (!m_context->authorizeRoleAction(AccessRole::Engineer, QStringLiteral("fault_record_delete"), target,
                                                tr("删除故障录波记录？"), this)) {
                return;
            }
            if (!self) {
                return;
            }
        }

        QString err;
        const bool ok = HistoryStore::deleteFaultRecord(activeDbPath(), idToDelete, &err);
        if (m_context) {
            m_context->recordAuditEvent(QStringLiteral("fault_record_delete"), target,
                                        QStringLiteral("#%1").arg(idToDelete),
                                        ok ? QStringLiteral("deleted") : QStringLiteral("failed"),
                                        ok ? WriteOutcome::Acknowledged : WriteOutcome::Failed, err);
        }
        if (!ok) {
            FluentQt::InfoBar::error(tr("删除失败"), err.isEmpty() ? tr("无法删除故障录波记录") : err, Qt::Horizontal,
                                     true, 4000, FluentQt::InfoBarPosition::TopRight, this);
            return;
        }
        reloadFaultRecords(0);
    }

    void updatePlaybackControlStates()
    {
        const bool hasFault = m_currentFault.has_value();
        if (m_exportCsvBtn) {
            m_exportCsvBtn->setEnabled(hasFault);
        }
        if (m_exportBundleBtn) {
            m_exportBundleBtn->setEnabled(hasFault);
        }
        if (m_deleteFaultBtn) {
            m_deleteFaultBtn->setEnabled(hasFault);
        }
        if (m_playPauseBtn) {
            m_playPauseBtn->setEnabled(hasFault);
        }
        if (m_speedCombo) {
            m_speedCombo->setEnabled(hasFault);
        }
        if (m_prevEventBtn) {
            m_prevEventBtn->setEnabled(hasFault && !m_currentEvents.isEmpty());
        }
        if (m_nextEventBtn) {
            m_nextEventBtn->setEnabled(hasFault && !m_currentEvents.isEmpty());
        }
        if (m_jumpZeroBtn) {
            m_jumpZeroBtn->setEnabled(hasFault);
        }
        if (m_timelineSlider) {
            m_timelineSlider->setEnabled(hasFault);
        }
    }

    void syncStatusTimerState()
    {
        if (!m_statusTimer) {
            return;
        }
        if (isVisible() && m_recorder && m_recorder->isArmed()) {
            if (!m_statusTimer->isActive()) {
                m_statusTimer->start(kStatusRefreshIntervalMs);
            }
        } else {
            m_statusTimer->stop();
        }
    }

    void stopTimers()
    {
        if (m_statusTimer) {
            m_statusTimer->stop();
        }
        pausePlayback();
    }

    QPointer<FaultRecorder> m_recorder;
    QPointer<RuntimeContext> m_context;
    QTimer *m_statusTimer = nullptr;
    QTimer *m_playbackTimer = nullptr;
    QList<PointRowInfo> m_pointRows;
    bool m_loadingConfig = false;
    bool m_authorizingConfig = false;
    bool m_reloadingRecords = false;
    bool m_syncingPlayhead = false;
    bool m_playing = false;

    // Navigation.
    FluentQt::SegmentedWidget *m_tabNav = nullptr;
    QStackedWidget *m_tabStack = nullptr;

    // Tab 0 widgets.
    FluentQt::InfoBadge *m_statusBadge = nullptr;
    FluentQt::StrongBodyLabel *m_statusLabel = nullptr;
    FluentQt::CaptionLabel *m_statsCaption = nullptr;
    FluentQt::PrimaryPushButton *m_armButton = nullptr;
    FluentQt::PushButton *m_manualTriggerButton = nullptr;
    FluentQt::PushButton *m_jumpPlaybackButton = nullptr;

    FluentQt::SpinBox *m_preTriggerSpin = nullptr;
    FluentQt::SpinBox *m_postTriggerSpin = nullptr;
    FluentQt::SpinBox *m_sampleIntervalSpin = nullptr;
    FluentQt::CheckBox *m_autoArmCheck = nullptr;
    FluentQt::CheckBox *m_triggerOnAlarmCheck = nullptr;
    FluentQt::ComboBox *m_minAlarmLevelCombo = nullptr;
    FluentQt::LineEdit *m_triggerConditionEdit = nullptr;
    FluentQt::CheckBox *m_capturePacketsCheck = nullptr;
    FluentQt::CheckBox *m_captureAlarmsCheck = nullptr;
    FluentQt::CheckBox *m_captureOpsCheck = nullptr;
    FluentQt::CheckBox *m_captureVisionCheck = nullptr;
    FluentQt::LineEdit *m_outputDirEdit = nullptr;
    FluentQt::PushButton *m_browseDirButton = nullptr;

    FluentQt::CheckBox *m_allPointsCheck = nullptr;
    FluentQt::LineEdit *m_pointSearchEdit = nullptr;
    FluentQt::PushButton *m_selectAllPointsBtn = nullptr;
    FluentQt::PushButton *m_clearPointsBtn = nullptr;
    FluentQt::TableWidget *m_configPointsTable = nullptr;

    // Tab 1 widgets & playback state.
    FluentQt::TransparentToolButton *m_refreshFaultsBtn = nullptr;
    FluentQt::TableWidget *m_faultRecordsTable = nullptr;
    FluentQt::PushButton *m_exportCsvBtn = nullptr;
    FluentQt::PushButton *m_exportBundleBtn = nullptr;
    FluentQt::PushButton *m_deleteFaultBtn = nullptr;

    FluentQt::SimpleCardWidget *m_visionCard = nullptr;
    FluentQt::ComboBox *m_visionCameraCombo = nullptr;
    FluentQt::CaptionLabel *m_visionMetaLabel = nullptr;
    VisionKeyframeCanvas *m_visionPreview = nullptr;
    FluentQt::SingleDirectionScrollArea *m_visionThumbScroll = nullptr;
    QWidget *m_visionThumbHost = nullptr;
    QHBoxLayout *m_visionThumbLayout = nullptr;
    QList<QPointer<QPushButton>> m_visionThumbButtons;

    FluentQt::SingleDirectionScrollArea *m_pointStripScroll = nullptr;
    QWidget *m_pointStripHost = nullptr;
    QHBoxLayout *m_pointStripLayout = nullptr;
    QList<QPointer<FluentQt::CheckBox>> m_pointChecks;

    FluentQt::ComboBox *m_faultYAxisCombo = nullptr;
    FaultWaveformPlot *m_waveformPlot = nullptr;
    FluentQt::CaptionLabel *m_snapshotLabel = nullptr;

    FluentQt::PrimaryPushButton *m_playPauseBtn = nullptr;
    FluentQt::ComboBox *m_speedCombo = nullptr;
    FluentQt::PushButton *m_prevEventBtn = nullptr;
    FluentQt::PushButton *m_nextEventBtn = nullptr;
    FluentQt::PushButton *m_jumpZeroBtn = nullptr;
    FluentQt::Slider *m_timelineSlider = nullptr;
    FluentQt::CaptionLabel *m_playheadLabel = nullptr;

    FluentQt::ComboBox *m_eventFilterCombo = nullptr;
    FluentQt::LineEdit *m_eventSearchEdit = nullptr;
    FluentQt::TableWidget *m_eventsTable = nullptr;

    QList<FaultRecordSummary> m_faultRecords;
    std::optional<FaultRecordSummary> m_currentFault;
    QStringList m_currentPointNames;
    QList<HistoryPointSeries> m_currentSeries;
    QList<FaultEventRow> m_currentEvents;
    QList<FaultKeyframeRow> m_currentKeyframes;
    QList<int> m_activeCameraKeyframeIndices;
    QHash<int, QImage> m_annotatedKeyframeCache;
    QList<int> m_annotatedKeyframeCacheOrder;
    int m_activeKeyframeIndex = -1;
    qint64 m_windowStartMs = 0;
    qint64 m_windowEndMs = 0;
    qint64 m_playheadMs = 0;
};

void openFaultRecorderDialog(const QJsonObject &logic, FaultRecorder *recorder, QWidget *parent, int initialTab,
                             RuntimeContext *context)
{
    if (!recorder) {
        return;
    }
    if (!context) {
        context = qobject_cast<RuntimeContext *>(recorder->parent());
    }

    auto &dialogs = openDialogs();
    if (QWidget *existing = dialogs.value(recorder)) {
        auto *win = static_cast<FaultRecorderWindow *>(existing);
        win->setRuntimeContext(context);
        win->setCurrentTab(initialTab);
        if (existing->isMinimized()) {
            existing->showNormal();
        }
        existing->show();
        existing->raise();
        existing->activateWindow();
        return;
    }

    QWidget *host = visibleWindow(parent);
    auto *window = new FaultRecorderWindow(logic, recorder, host, initialTab, context);
    dialogs.insert(recorder, window);
    QObject::connect(window, &QObject::destroyed, [recorder, window]() {
        auto &map = openDialogs();
        if (map.value(recorder) == window) {
            map.remove(recorder);
        }
    });
    window->show();
    window->raise();
    window->activateWindow();
}

void setFaultRecorderStackedAxisMode(QWidget *window, bool stacked)
{
    if (auto *win = dynamic_cast<FaultRecorderWindow *>(window)) {
        win->setStackedAxisMode(stacked);
        return;
    }
    if (auto *plot = dynamic_cast<FaultWaveformPlot *>(window)) {
        plot->setStackedAxisMode(stacked);
    }
}

bool isFaultRecorderStackedAxisMode(const QWidget *window)
{
    if (const auto *win = dynamic_cast<const FaultRecorderWindow *>(window)) {
        return win->isStackedAxisMode();
    }
    if (const auto *plot = dynamic_cast<const FaultWaveformPlot *>(window)) {
        return plot->isStackedAxisMode();
    }
    return false;
}

} // namespace fhmi

#include "fault_recorder_view.moc"
