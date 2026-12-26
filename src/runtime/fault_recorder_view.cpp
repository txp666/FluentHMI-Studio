#include "runtime/fault_recorder_view.h"

#include "core/expression.h"
#include "core/project_logic.h"
#include "runtime/fault_recorder.h"
#include "runtime/history_store.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/chart_viewport.h"
#include "runtime/widgets/display_widgets.h"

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
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QCloseEvent>
#include <QtGui/QFontMetricsF>
#include <QtGui/QGuiApplication>
#include <QtGui/QHideEvent>
#include <QtGui/QIcon>
#include <QtGui/QKeySequence>
#include <QtGui/QPainter>
#include <QtGui/QScreen>
#include <QtGui/QShortcut>
#include <QtGui/QShowEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QScrollArea>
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

// Waveform viewport anchored at t = 0.0s (fault trigger), with a red dashed fault anchor line
// and an interactive accent playhead synced with the timeline slider & event table.
class FaultWaveformPlot final : public ChartViewport
{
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

        setXAxisValueFormatter([](qreal x) { return formatDeltaSec(x, 1); });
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
    void paintEvent(QPaintEvent *event) override
    {
        RealtimePlotWidget::paintEvent(event);
        const QRectF plot = plotArea();
        if (plot.width() <= 2.0 || plot.height() <= 2.0) {
            return;
        }

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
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
    }

  private:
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
};

struct PointRowInfo
{
    QString name;
    QString group;
    QString unit;
};

class FaultRecorderWindow final : public FluentQt::FluentWidget
{
  public:
    FaultRecorderWindow(const QJsonObject &logic, FaultRecorder *recorder, QWidget *host, int initialTab)
        : FluentQt::FluentWidget(nullptr), m_recorder(recorder)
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

        auto *formScroll = new QScrollArea(settingsCard);
        formScroll->setFrameShape(QFrame::NoFrame);
        formScroll->setWidgetResizable(true);
        formScroll->viewport()->setAutoFillBackground(false);
        auto *formHost = new QWidget(formScroll);
        formHost->setAutoFillBackground(false);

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

        // Left pane (~310 px): fault record list + Refresh/Export/Delete.
        auto *leftCard = new FluentQt::SimpleCardWidget(mainSplit);
        leftCard->setMinimumWidth(300);
        leftCard->setMaximumWidth(400);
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
        m_faultRecordsTable->setColumnWidth(2, 54);
        leftLayout->addWidget(m_faultRecordsTable, 1);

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
        leftButtons->addWidget(m_deleteFaultBtn);
        leftLayout->addLayout(leftButtons);

        // Right pane: waveform (upper) + transport bar (middle) + multi-source event timeline (lower).
        auto *rightHost = new QWidget(mainSplit);
        auto *rightLayout = new QVBoxLayout(rightHost);
        rightLayout->setContentsMargins(0, 0, 0, 0);
        rightLayout->setSpacing(10);

        auto *rightSplit = new QSplitter(Qt::Vertical, rightHost);
        rightSplit->setChildrenCollapsible(false);

        // Right upper: waveform card.
        auto *waveCard = new FluentQt::SimpleCardWidget(rightSplit);
        auto *waveLayout = new QVBoxLayout(waveCard);
        waveLayout->setContentsMargins(14, 10, 14, 10);
        waveLayout->setSpacing(8);

        auto *waveHeader = new QHBoxLayout;
        waveHeader->setContentsMargins(0, 0, 0, 0);
        waveHeader->setSpacing(8);
        m_pointStripScroll = new QScrollArea(waveCard);
        m_pointStripScroll->setFrameShape(QFrame::NoFrame);
        m_pointStripScroll->setWidgetResizable(true);
        m_pointStripScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        m_pointStripScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_pointStripScroll->setFixedHeight(32);
        m_pointStripScroll->viewport()->setAutoFillBackground(false);
        m_pointStripHost = new QWidget(m_pointStripScroll);
        m_pointStripHost->setAutoFillBackground(false);
        m_pointStripLayout = new QHBoxLayout(m_pointStripHost);
        m_pointStripLayout->setContentsMargins(0, 0, 0, 0);
        m_pointStripLayout->setSpacing(10);
        m_pointStripLayout->addStretch(1);
        m_pointStripScroll->setWidget(m_pointStripHost);

        auto *fitBtn =
            new FluentQt::TransparentToolButton(FluentQt::icon(FluentQt::FluentIcon::FitPage), waveCard);
        fitBtn->setObjectName(QStringLiteral("faultFitViewButton"));
        fluentToolTip(fitBtn, tr("自适应视图"));
        waveHeader->addWidget(m_pointStripScroll, 1);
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
        waveLayout->addWidget(m_waveformPlot, 1);

        m_snapshotLabel = new FluentQt::CaptionLabel(tr("选择左侧故障记录以回放波形与多源事件"), waveCard);
        m_snapshotLabel->setObjectName(QStringLiteral("faultSnapshotLabel"));
        m_snapshotLabel->setTextFormat(Qt::PlainText);
        m_snapshotLabel->setWordWrap(true);
        waveLayout->addWidget(m_snapshotLabel);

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

        rightSplit->addWidget(waveCard);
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
        connect(m_deleteFaultBtn, &QPushButton::clicked, this, &FaultRecorderWindow::deleteCurrentFault);
        connect(fitBtn, &QToolButton::clicked, this, [this]() {
            if (m_waveformPlot) {
                m_waveformPlot->fitToData();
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
        if (m_loadingConfig || !m_recorder || m_recorder->isArmed()) {
            return;
        }
        m_recorder->setConfig(collectConfigFromUi());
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
            m_recorder->setArmed(false);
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
        m_recorder->setConfig(cfg);

        QString err;
        if (!m_recorder->setArmed(true, &err)) {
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
        if (!m_recorder->isArmed()) {
            m_recorder->setConfig(collectConfigFromUi());
        }
        QString err;
        if (!m_recorder->triggerManual(tr("界面手动触发"), &err)) {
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
                sumItem->setToolTip(QStringLiteral("%1 · %2").arg(rec.triggerSource, rec.triggerSummary));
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

        // Compute effective timeline window covering both samples and events.
        m_windowStartMs = rec.startAtMs > 0 ? rec.startAtMs : rec.triggerAtMs;
        m_windowEndMs = rec.endAtMs >= m_windowStartMs ? rec.endAtMs : rec.triggerAtMs;
        for (const FaultEventRow &ev : std::as_const(m_currentEvents)) {
            m_windowStartMs = std::min(m_windowStartMs, ev.timestampMs);
            m_windowEndMs = std::max(m_windowEndMs, ev.timestampMs);
        }
        if (m_windowEndMs <= m_windowStartMs) {
            m_windowStartMs = rec.triggerAtMs - 1000;
            m_windowEndMs = rec.triggerAtMs + 1000;
        }

        rebuildPointCheckStrip(m_currentPointNames);
        reloadSelectedWaveforms();
        populateEventsTable();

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

    void deleteCurrentFault()
    {
        if (!m_currentFault.has_value()) {
            return;
        }
        const qint64 idToDelete = m_currentFault->id;
        QPointer<FaultRecorderWindow> self(this);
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

        QString err;
        if (!HistoryStore::deleteFaultRecord(activeDbPath(), idToDelete, &err)) {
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
    QTimer *m_statusTimer = nullptr;
    QTimer *m_playbackTimer = nullptr;
    QList<PointRowInfo> m_pointRows;
    bool m_loadingConfig = false;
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
    FluentQt::PushButton *m_deleteFaultBtn = nullptr;

    QScrollArea *m_pointStripScroll = nullptr;
    QWidget *m_pointStripHost = nullptr;
    QHBoxLayout *m_pointStripLayout = nullptr;
    QList<QPointer<FluentQt::CheckBox>> m_pointChecks;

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
    qint64 m_windowStartMs = 0;
    qint64 m_windowEndMs = 0;
    qint64 m_playheadMs = 0;
};

} // namespace

void openFaultRecorderDialog(const QJsonObject &logic, FaultRecorder *recorder, QWidget *parent, int initialTab)
{
    if (!recorder) {
        return;
    }

    auto &dialogs = openDialogs();
    if (QWidget *existing = dialogs.value(recorder)) {
        static_cast<FaultRecorderWindow *>(existing)->setCurrentTab(initialTab);
        if (existing->isMinimized()) {
            existing->showNormal();
        }
        existing->show();
        existing->raise();
        existing->activateWindow();
        return;
    }

    QWidget *host = visibleWindow(parent);
    auto *window = new FaultRecorderWindow(logic, recorder, host, initialTab);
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

} // namespace fhmi
