#include "runtime/widgets/data_widgets.h"

#include "comm/can/can_link.h"
#include "core/can_frame.h"

#include "core/chart_file.h"
#include "core/hex_utils.h"
#include "core/manual_command.h"
#include "core/protocol_parser.h"
#include "runtime/access_control.h"
#include "runtime/audit_store.h"
#include "runtime/point_simulator.h"
#include "runtime/runtime_context.h"
#include "runtime/receive_frame_preview.h"
#include "runtime/send_frame_fields.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/chart_viewport.h"
#include "runtime/widgets/display_widgets.h"

#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Layout/FlowLayout.h>
#include <FluentQtWidgets/StyleSheet.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/Menu.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SmoothScrollDelegate.h>

#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>
#include <QtGui/QAbstractTextDocumentLayout>
#include <QtGui/QAction>
#include <QtGui/QClipboard>
#include <QtGui/QFontMetrics>
#include <QtGui/QKeySequence>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QShortcut>
#include <QtGui/QTextBlock>
#include <QtGui/QTextCursor>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QTableView>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

namespace fhmi {

namespace {

const QHash<QString, QString> &logColors()
{
    static const QHash<QString, QString> colors = {{QStringLiteral("info"), QStringLiteral("#a8d8ea")},
                                                   {QStringLiteral("warn"), QStringLiteral("#FFD54F")},
                                                   {QStringLiteral("error"), QStringLiteral("#EF5350")},
                                                   {QStringLiteral("ok"), QStringLiteral("#81C784")},
                                                   {QStringLiteral("sent"), QStringLiteral("#F9E2AF")},
                                                   {QStringLiteral("system"), QStringLiteral("#9399b2")}};
    return colors;
}

void paintCardBackground(QWidget *widget)
{
    QPainter painter(widget);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool dark = isDarkTheme();
    painter.setPen(dark ? QColor(255, 255, 255, 20) : QColor(0, 0, 0, 18));
    painter.setBrush(dark ? QColor(255, 255, 255, 13) : QColor(255, 255, 255, 200));
    painter.drawRoundedRect(QRectF(widget->rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
}

QString messageText(const Message &message)
{
    QStringList parts;
    for (auto it = message.constBegin(); it != message.constEnd(); ++it) {
        parts.append(QStringLiteral("%1=%2").arg(it.key(), displayString(it.value())));
    }
    return parts.join(QStringLiteral(", "));
}

QString withSource(const QString &text, const DataSource &source)
{
    QString name = source.connectionId;
    if (!source.endpoint.isEmpty())
        name += name.isEmpty() ? source.endpoint : QLatin1Char('/') + source.endpoint;
    return name.isEmpty() ? text : QStringLiteral("[%1] %2").arg(name, text);
}

bool acceptsEvent(const DataRoute &route, const DataSource &source)
{
    return source.endpoint.isEmpty() ? route.acceptsConnection(source.connectionId) : route.accepts(source);
}

const QString kTimeField = QStringLiteral("@time");

template <typename Edit>
void configureTerminalWidget(Edit *edit, const QString &role)
{
    edit->setReadOnly(true);
    edit->setUndoRedoEnabled(false);
    // Received messages keep their colours, so the terminal stays dark in both themes. The
    // selectors match Fluent's own TextEdit rules, which would otherwise win on specificity.
    const QString qss = QStringLiteral(
                            "%1[fqw=\"%2\"], %1[fqw=\"%2\"]:hover, %1[fqw=\"%2\"]:focus {"
                            " font: 12px Menlo, Consolas, 'Courier New', monospace; color: #cdd6f4; background-color: #1e1e2e;"
                            " border: 1px solid #333; border-radius: 6px; padding: 4px; }")
                            .arg(role == QLatin1String("PlainTextEdit") ? QStringLiteral("QPlainTextEdit") : QStringLiteral("QTextEdit"),
                                 role);
    FluentQt::FluentStyleSheet::setCustomStyleSheet(edit, qss, qss);
    if (QWidget *layer = edit->layer()) {
        layer->hide(); // the focus underline belongs to input fields, not to a read-only log
    }
    // Fluent's light-theme scroll bar (a dark handle on a white groove) vanishes on the
    // dark text and glares when hovered; give it terminal colours in both themes.
    if (FluentQt::SmoothScrollDelegate *delegate = edit->scrollDelegate()) {
        const QColor handle(168, 216, 234, 110), arrow(168, 216, 234, 160), groove(36, 36, 60, 235);
        for (FluentQt::ScrollBar *bar : {static_cast<FluentQt::ScrollBar *>(delegate->vScrollBar()),
                                         static_cast<FluentQt::ScrollBar *>(delegate->hScrollBar())}) {
            if (bar) {
                bar->setHandleColor(handle, handle);
                bar->setArrowColor(arrow, arrow);
                bar->setGrooveColor(groove, groove);
            }
        }
    }
}

QPlainTextEdit *createPlainTerminal(QWidget *parent)
{
    auto *edit = new FluentQt::PlainTextEdit(parent);
    configureTerminalWidget(edit, QStringLiteral("PlainTextEdit"));
    return edit;
}

} // namespace

QTextEdit *createTerminal(QWidget *parent)
{
    auto *edit = new FluentQt::TextEdit(parent);
    configureTerminalWidget(edit, QStringLiteral("TextEdit"));
    return edit;
}

QString terminalEscape(const QString &text)
{
    return text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
}

// ---------------------------------------------------------------------------
// RealtimeChart
// ---------------------------------------------------------------------------

namespace {

constexpr int kHistoryLimit = 10000; // samples kept in memory, and the most 显示点数 shows
constexpr int kRefreshMs = 33;
// A header entry starts wide enough for its name and this, so typical readings never move the others.
const char *const kSampleReading = "-0000.00";

// A reading as Python's f"{value:.4g}" writes it (std::to_chars rounds exactly as it does).
QString reading(double value)
{
    char text[32];
    const auto end = std::to_chars(text, text + sizeof text, value, std::chars_format::general, 4).ptr;
    return QString::fromLatin1(text, end - text);
}

QString normalizeXAxisMode(const QString &mode)
{
    if (mode == QStringLiteral("相对时间") || mode == QStringLiteral("真实时间")) // i18n: value
        return mode;
    return QStringLiteral("采样序号"); // i18n: value
}

QString normalizePlotMode(const QString &mode)
{
    if (mode == QStringLiteral("X-Y 轨迹")) // i18n: value
        return mode;
    return QStringLiteral("时序曲线"); // i18n: value
}

QString normalizeYAxisLayout(const QString &layout)
{
    if (layout == QStringLiteral("左右双轴") || layout == QStringLiteral("独立分栏")) // i18n: value
        return layout;
    return QStringLiteral("单轴"); // i18n: value
}

QColor chartWithAlpha(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}

QColor chartPanelColor()
{
    return isDarkTheme() ? QColor(32, 32, 32) : QColor(255, 255, 255);
}

QColor chartPlotColor()
{
    return isDarkTheme() ? QColor(18, 18, 18) : QColor(248, 250, 252);
}

QColor chartTextColor()
{
    return isDarkTheme() ? QColor(243, 243, 243, 190) : QColor(31, 31, 31, 170);
}

QColor chartGridColor()
{
    return isDarkTheme() ? QColor(255, 255, 255, 24) : QColor(0, 0, 0, 20);
}

QColor chartStackedTickTextColor()
{
    return isDarkTheme() ? QColor(0xE6, 0xE6, 0xE6) : QColor(0x2B, 0x2B, 0x2B);
}

qreal chartNiceTickStep(qreal span, int count)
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

QVector<qreal> chartTickValues(qreal minimum, qreal maximum, qreal step)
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
        const double recomputed = chartNiceTickStep(span, kMaxTicks - 2);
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

QString chartTickText(qreal value, qreal step)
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
    if (text == QLatin1String("-0")) {
        return QStringLiteral("0");
    }
    return text;
}

void computeNiceRange(double low, double high, qreal *outMin, qreal *outMax, bool clampZero)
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
    if (clampZero) {
        if (low >= 0.0) {
            yLow = std::max(0.0, yLow);
        } else if (high <= 0.0) {
            yHigh = std::min(0.0, yHigh);
        }
    }
    if (yHigh - yLow < 1.0e-9) {
        yLow -= 0.5;
        yHigh += 0.5;
    }
    *outMin = yLow;
    *outMax = yHigh;
}

QPolygonF buildIndexedPolyline(const QList<double> &values, const QRectF &rect, qreal xMin, qreal xMax, qreal yMin,
                               qreal yMax)
{
    QPolygonF line;
    if (values.isEmpty() || rect.width() <= 1.0 || rect.height() <= 1.0) {
        return line;
    }
    const qreal xRange = std::max<qreal>(1.0e-9, xMax - xMin);
    const qreal yRange = std::max<qreal>(1.0e-9, yMax - yMin);
    const auto pxX = [&](qreal x) { return rect.left() + (x - xMin) / xRange * rect.width(); };
    const auto pxY = [&](qreal y) { return rect.bottom() - (y - yMin) / yRange * rect.height(); };

    const qsizetype last = values.size() - 1;
    const qsizetype from = std::clamp<qsizetype>(qsizetype(std::floor(xMin)) - 1, 0, last);
    const qsizetype to = std::clamp<qsizetype>(qsizetype(std::ceil(xMax)) + 1, 0, last);
    if (to - from + 1 <= qsizetype(2.0 * rect.width())) {
        line.reserve(int(to - from + 1));
        for (qsizetype i = from; i <= to; ++i) {
            const double v = values.at(i);
            if (std::isfinite(v)) {
                line << QPointF(pxX(qreal(i)), pxY(v));
            }
        }
        return line;
    }

    int column = -1;
    double low = 0.0;
    double high = 0.0;
    bool hasCol = false;
    const auto flush = [&]() {
        if (hasCol) {
            line << QPointF(column, pxY(low));
            if (high != low) {
                line << QPointF(column, pxY(high));
            }
        }
    };
    for (qsizetype i = from; i <= to; ++i) {
        const double v = values.at(i);
        if (!std::isfinite(v)) {
            continue;
        }
        const int at = int(std::floor(pxX(qreal(i))));
        if (!hasCol || at != column) {
            flush();
            column = at;
            low = high = v;
            hasCol = true;
        } else {
            low = std::min(low, v);
            high = std::max(high, v);
        }
    }
    flush();
    return line;
}

QPolygonF buildTimedPolyline(const QList<QPointF> &points, const QRectF &rect, qreal xMin, qreal xMax, qreal yMin,
                             qreal yMax)
{
    QPolygonF line;
    if (points.isEmpty() || rect.width() <= 1.0 || rect.height() <= 1.0) {
        return line;
    }
    const qreal xRange = std::max<qreal>(1.0e-9, xMax - xMin);
    const qreal yRange = std::max<qreal>(1.0e-9, yMax - yMin);
    const auto pxX = [&](qreal x) { return rect.left() + (x - xMin) / xRange * rect.width(); };
    const auto pxY = [&](qreal y) { return rect.bottom() - (y - yMin) / yRange * rect.height(); };

    // Collect indices overlapping [xMin, xMax] plus one adjacent point on each side.
    qsizetype first = -1;
    qsizetype last = -1;
    for (qsizetype i = 0; i < points.size(); ++i) {
        const QPointF &pt = points.at(i);
        if (!std::isfinite(pt.x()) || !std::isfinite(pt.y())) {
            continue;
        }
        if (pt.x() >= xMin && pt.x() <= xMax) {
            if (first < 0) {
                first = std::max<qsizetype>(0, i - 1);
            }
            last = std::min<qsizetype>(points.size() - 1, i + 1);
        }
    }
    if (first < 0) {
        // Handle zoomed range falling strictly between two points.
        first = 0;
        last = points.size() - 1;
    }

    if (last - first + 1 <= qsizetype(2.0 * rect.width())) {
        line.reserve(int(last - first + 1));
        for (qsizetype i = first; i <= last; ++i) {
            const QPointF &pt = points.at(i);
            if (std::isfinite(pt.x()) && std::isfinite(pt.y())) {
                line << QPointF(pxX(pt.x()), pxY(pt.y()));
            }
        }
        return line;
    }

    int column = -1;
    double low = 0.0;
    double high = 0.0;
    bool hasCol = false;
    const auto flush = [&]() {
        if (hasCol) {
            line << QPointF(column, pxY(low));
            if (high != low) {
                line << QPointF(column, pxY(high));
            }
        }
    };
    for (qsizetype i = first; i <= last; ++i) {
        const QPointF &pt = points.at(i);
        if (!std::isfinite(pt.x()) || !std::isfinite(pt.y())) {
            continue;
        }
        const int at = int(std::floor(pxX(pt.x())));
        if (!hasCol || at != column) {
            flush();
            column = at;
            low = high = pt.y();
            hasCol = true;
        } else {
            low = std::min(low, double(pt.y()));
            high = std::max(high, double(pt.y()));
        }
    }
    flush();
    return line;
}

} // namespace

// The chart's plot: RealtimePlotWidget with what the Python chart's plot has besides, drawn over it: a
// loaded run as dashed curves, and a vertical cursor that a click places and a drag moves. Its own legend and
// value tags are off, as the header above it reads the values. While the user has not panned or zoomed, the
// view spans every shown curve, the dashed ones included.
class ChartPlot : public ChartViewport
{
  public:
    enum class RenderMode
    {
        SingleAxis,
        DualYAxis,
        StackedSubplots,
        XyTrajectory,
    };

    explicit ChartPlot(QWidget *parent) : ChartViewport(parent)
    {
        connect(this, &RealtimePlotWidget::rangeChanged, this, [this]() {
            if (m_fitting) {
                return;
            }
            if (autoScroll() || autoYRange()) { // the plot's 自动范围, or a double click
                m_autoView = true;
                fitView();
                return;
            }
            const qreal view[4] = {xMinimum(), xMaximum(), yMinimum(), yMaximum()};
            if (!std::equal(std::begin(view), std::end(view), std::begin(m_fitted))) {
                m_autoView = false; // panned or zoomed
            } else if (m_autoView) {
                fitView(); // a curve hidden or shown from the header
            }
        });
        fitView();
    }

    void setRenderMode(RenderMode mode)
    {
        m_renderMode = mode;
        syncUnderlyingSeriesVisibility();
        fitView();
    }

    RenderMode renderMode() const { return m_renderMode; }

    void resetCurveVisibility() { m_curveVisible.clear(); }

    void setCurveMetadata(const QStringList &names, const QList<bool> &rightAxisFlags, bool resetVisibility = false)
    {
        m_curveNames = names;
        m_rightAxisFlags = rightAxisFlags;
        if (resetVisibility) {
            m_curveVisible.fill(true, names.size());
        } else {
            const qsizetype prev = m_curveVisible.size();
            m_curveVisible.resize(names.size());
            for (qsizetype i = prev; i < m_curveVisible.size(); ++i) {
                m_curveVisible[i] = true;
            }
        }
        syncUnderlyingSeriesVisibility();
    }

    void setXyEnvelope(bool enabled, double xMin, double xMax, double yMin, double yMax)
    {
        m_xyEnvelopeEnabled = enabled;
        m_xyEnvXMin = xMin;
        m_xyEnvXMax = xMax;
        m_xyEnvYMin = yMin;
        m_xyEnvYMax = yMax;
        if (m_renderMode == RenderMode::XyTrajectory) {
            fitView();
        }
    }

    void setCustomXTickFormatter(std::function<QString(qreal)> formatter)
    {
        m_xTickFormatter = std::move(formatter);
        update();
    }

    bool isCurveVisible(int index) const
    {
        if (index < 0) {
            return false;
        }
        if (index < m_curveVisible.size()) {
            return m_curveVisible.at(index);
        }
        return RealtimePlotWidget::isSeriesVisible(index);
    }

    void setCurveVisible(int index, bool visible)
    {
        if (index < 0) {
            return;
        }
        if (index >= m_curveVisible.size()) {
            const qsizetype prev = m_curveVisible.size();
            m_curveVisible.resize(index + 1);
            for (qsizetype i = prev; i < m_curveVisible.size(); ++i) {
                m_curveVisible[i] = true;
            }
        }
        m_curveVisible[index] = visible;
        syncUnderlyingSeriesVisibility();
        fitView();
    }

    // Each series' window of samples, and the dashed curves', all starting at x = 0.
    void showWindows(const QList<QList<double>> &live, const QList<QList<double>> &references,
                     const QList<QColor> &referenceColors)
    {
        m_timedMode = false;
        m_liveTimed.clear();
        m_live = live;
        m_references = references;
        m_referenceColors = referenceColors;
        {
            const QSignalBlocker blocker(this);
            for (int i = 0; i < seriesCount() && i < live.size(); ++i) {
                setSamples(i, live.at(i));
            }
        }
        syncUnderlyingSeriesVisibility();
        fitView();
    }

    // Each series' window of timestamped samples (x in seconds since base timestamp).
    void showTimedWindows(const QList<QList<QPointF>> &liveTimed, const QList<QList<double>> &references,
                          const QList<QColor> &referenceColors)
    {
        m_timedMode = true;
        m_live.clear();
        m_liveTimed = liveTimed;
        m_references = references;
        m_referenceColors = referenceColors;
        {
            const QSignalBlocker blocker(this);
            clear();
            for (int i = 0; i < seriesCount() && i < liveTimed.size(); ++i) {
                for (const QPointF &pt : liveTimed.at(i)) {
                    appendPoint(i, pt.x(), pt.y());
                }
            }
        }
        syncUnderlyingSeriesVisibility();
        fitView();
    }

    void showXyTrajectories(const QList<QList<QPointF>> &trajectories)
    {
        m_xyTrajectories = trajectories;
        fitView();
    }

    bool isAutoView() const { return m_autoView; }
    void resetAutoView() { m_autoView = true; }

    bool isReferenceVisible(int index) const { return !m_referenceHidden.value(index); }

    void setReferenceVisible(int index, bool visible)
    {
        m_referenceHidden.resize(std::max(m_referenceHidden.size(), qsizetype(index) + 1));
        m_referenceHidden[index] = !visible;
        fitView();
    }

    // A newly loaded run's dashed curves are all shown.
    void showAllReferences() { m_referenceHidden.clear(); }

  protected:
    void paintEvent(QPaintEvent *event) override
    {
        if (m_renderMode == RenderMode::SingleAxis) {
            paintBasePlotSafe(event);
            const QRectF plot = plotArea();
            if (plot.width() <= 2 || plot.height() <= 2) {
                return;
            }
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setClipRect(plot.adjusted(1, 1, -1, -1));
            if (!m_timedMode) {
                for (int i = 0; i < m_references.size(); ++i) {
                    if (!m_referenceHidden.value(i)) {
                        painter.setPen(QPen(m_referenceColors.value(i), 2, Qt::DashLine));
                        painter.drawPolyline(polyline(m_references.at(i), plot));
                    }
                }
            }
            drawCursor(painter, plot, QColor(255, 0, 0, 180));
            return;
        }

        if (m_renderMode == RenderMode::DualYAxis) {
            paintBasePlotSafe(event);
            paintDualYOverlay();
            return;
        }

        if (m_renderMode == RenderMode::StackedSubplots) {
            paintStackedSubplots();
            return;
        }

        paintXyTrajectory();
    }

  private:
    bool isRightAxisCurve(int index) const { return m_rightAxisFlags.value(index, false); }

    void syncUnderlyingSeriesVisibility()
    {
        const QSignalBlocker blocker(this);
        for (int i = 0; i < seriesCount(); ++i) {
            const bool logical = isCurveVisible(i);
            const bool underlying =
                (m_renderMode == RenderMode::DualYAxis) ? (logical && !isRightAxisCurve(i)) : logical;
            RealtimePlotWidget::setSeriesVisible(i, underlying);
        }
    }

    qreal toPixelY(qreal y, const QRectF &plot) const
    {
        return plot.bottom() - (y - yMinimum()) / std::max(1e-9, yMaximum() - yMinimum()) * plot.height();
    }

    static qreal mapToRectY(qreal y, const QRectF &rect, qreal yMin, qreal yMax)
    {
        return rect.bottom() - (y - yMin) / std::max(1e-9, yMax - yMin) * rect.height();
    }

    bool curveRangeInWindow(int index, bool restrictToViewX, qreal *outMin, qreal *outMax) const
    {
        double low = std::numeric_limits<double>::max();
        double high = std::numeric_limits<double>::lowest();
        const qreal xLo = xMinimum();
        const qreal xHi = xMaximum();
        if (m_timedMode) {
            if (index >= 0 && index < m_liveTimed.size()) {
                for (const QPointF &pt : m_liveTimed.at(index)) {
                    if (!std::isfinite(pt.x()) || !std::isfinite(pt.y())) {
                        continue;
                    }
                    if (restrictToViewX && (pt.x() < xLo || pt.x() > xHi)) {
                        continue;
                    }
                    low = std::min(low, double(pt.y()));
                    high = std::max(high, double(pt.y()));
                }
            }
        } else {
            if (index >= 0 && index < m_live.size()) {
                const auto &vals = m_live.at(index);
                const qsizetype start = restrictToViewX
                                            ? std::clamp<qsizetype>(qsizetype(std::floor(xLo)), 0, vals.size())
                                            : 0;
                const qsizetype end = restrictToViewX
                                          ? std::clamp<qsizetype>(qsizetype(std::ceil(xHi)) + 1, 0, vals.size())
                                          : vals.size();
                for (qsizetype j = start; j < end; ++j) {
                    const double v = vals.at(j);
                    if (!std::isfinite(v)) {
                        continue;
                    }
                    low = std::min(low, v);
                    high = std::max(high, v);
                }
            }
        }
        if (low <= high) {
            computeNiceRange(low, high, outMin, outMax, true);
            return true;
        }
        return false;
    }

    bool rightAxisRange(bool restrictToViewX, qreal *outMin, qreal *outMax) const
    {
        double low = std::numeric_limits<double>::max();
        double high = std::numeric_limits<double>::lowest();
        const qreal xLo = xMinimum();
        const qreal xHi = xMaximum();
        const int count = int(std::max<qsizetype>(m_live.size(), m_liveTimed.size()));
        for (int i = 0; i < count; ++i) {
            if (!isCurveVisible(i) || !isRightAxisCurve(i)) {
                continue;
            }
            if (m_timedMode) {
                if (i < m_liveTimed.size()) {
                    for (const QPointF &pt : m_liveTimed.at(i)) {
                        if (!std::isfinite(pt.x()) || !std::isfinite(pt.y())) {
                            continue;
                        }
                        if (restrictToViewX && (pt.x() < xLo || pt.x() > xHi)) {
                            continue;
                        }
                        low = std::min(low, double(pt.y()));
                        high = std::max(high, double(pt.y()));
                    }
                }
            } else {
                if (i < m_live.size()) {
                    const auto &vals = m_live.at(i);
                    const qsizetype start = restrictToViewX
                                                ? std::clamp<qsizetype>(qsizetype(std::floor(xLo)), 0, vals.size())
                                                : 0;
                    const qsizetype end = restrictToViewX
                                              ? std::clamp<qsizetype>(qsizetype(std::ceil(xHi)) + 1, 0, vals.size())
                                              : vals.size();
                    for (qsizetype j = start; j < end; ++j) {
                        const double v = vals.at(j);
                        if (!std::isfinite(v)) {
                            continue;
                        }
                        low = std::min(low, v);
                        high = std::max(high, v);
                    }
                }
            }
        }
        if (low <= high) {
            computeNiceRange(low, high, outMin, outMax, true);
            return true;
        }
        *outMin = -1.0;
        *outMax = 1.0;
        return false;
    }

    void paintDualYOverlay()
    {
        const QRectF plot = plotArea();
        if (plot.width() <= 2.0 || plot.height() <= 2.0) {
            return;
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        // Draw dashed comparison curves on primary left Y axis when not in timed mode.
        if (!m_timedMode) {
            painter.save();
            painter.setClipRect(plot.adjusted(1, 1, -1, -1));
            for (int i = 0; i < m_references.size(); ++i) {
                if (!m_referenceHidden.value(i)) {
                    painter.setPen(QPen(m_referenceColors.value(i), 2, Qt::DashLine));
                    painter.drawPolyline(polyline(m_references.at(i), plot));
                }
            }
            painter.restore();
        }

        // Compute independent Y2 range for right-axis curves.
        qreal y2Min = m_y2Min;
        qreal y2Max = m_y2Max;
        if (!m_autoView) {
            if (!rightAxisRange(true, &y2Min, &y2Max)) {
                rightAxisRange(false, &y2Min, &y2Max);
            }
        }

        const int curveCount = std::max(seriesCount(), int(m_rightAxisFlags.size()));
        bool hasVisibleRight = false;
        QColor rulerColor = chartTextColor();
        for (int i = 0; i < curveCount; ++i) {
            if (isCurveVisible(i) && isRightAxisCurve(i)) {
                if (!hasVisibleRight) {
                    rulerColor = chartSeriesColor(i);
                }
                hasVisibleRight = true;
            }
        }

        // Draw right-axis curves clipped to plotArea().
        if (hasVisibleRight) {
            painter.save();
            painter.setClipRect(plot.adjusted(1, 1, -1, -1));
            for (int i = 0; i < curveCount; ++i) {
                if (!isCurveVisible(i) || !isRightAxisCurve(i)) {
                    continue;
                }
                const QPolygonF line = m_timedMode
                                           ? (i < m_liveTimed.size()
                                                  ? buildTimedPolyline(m_liveTimed.at(i), plot, xMinimum(), xMaximum(),
                                                                       y2Min, y2Max)
                                                  : QPolygonF())
                                           : (i < m_live.size()
                                                  ? buildIndexedPolyline(m_live.at(i), plot, xMinimum(), xMaximum(),
                                                                         y2Min, y2Max)
                                                  : QPolygonF());
                const QColor color = chartSeriesColor(i);
                if (line.size() >= 2) {
                    painter.setPen(QPen(color, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawPolyline(line);
                } else if (line.size() == 1) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(color);
                    painter.drawEllipse(line.constFirst(), 2.6, 2.6);
                }
            }
            painter.restore();

            // Draw right-edge Y2 axis line and tick ruler inside the right edge of plotArea().
            painter.save();
            QFont tickFont = font();
            tickFont.setPointSizeF(std::max<qreal>(8.0, tickFont.pointSizeF() - 0.5));
            painter.setFont(tickFont);
            const QFontMetricsF fm(tickFont);

            painter.setPen(QPen(chartWithAlpha(rulerColor, 185), 1.3));
            painter.drawLine(QPointF(plot.right(), plot.top()), QPointF(plot.right(), plot.bottom()));

            const qreal y2Step = chartNiceTickStep(y2Max - y2Min, 5);
            QVector<qreal> y2Ticks = chartTickValues(y2Min, y2Max, y2Step);
            if (y2Ticks.isEmpty()) {
                y2Ticks = {y2Min, y2Max};
            }
            qreal lastLabelY = -1.0e9;
            for (const qreal val : y2Ticks) {
                const qreal py = mapToRectY(val, plot, y2Min, y2Max);
                if (py < plot.top() + 2.0 || py > plot.bottom() - 2.0) {
                    continue;
                }
                painter.setPen(QPen(chartWithAlpha(rulerColor, 185), 1.1));
                painter.drawLine(QPointF(plot.right() - 4.0, py), QPointF(plot.right(), py));

                if (std::abs(py - lastLabelY) < fm.height() * 0.9) {
                    continue;
                }
                lastLabelY = py;
                const QString label = chartTickText(val, y2Step);
                const qreal labelW = fm.horizontalAdvance(label) + 6.0;
                const qreal labelH = fm.height();
                const qreal pillTop =
                    std::clamp(py - labelH * 0.5, plot.top() + 2.0, std::max(plot.top() + 2.0, plot.bottom() - labelH - 2.0));
                const QRectF pillRect(plot.right() - 6.0 - labelW, pillTop, labelW, labelH);
                painter.setPen(Qt::NoPen);
                painter.setBrush(chartWithAlpha(chartPlotColor(), 220));
                painter.drawRoundedRect(pillRect, 3.0, 3.0);
                painter.setPen(chartStackedTickTextColor());
                painter.drawText(pillRect.adjusted(2.0, 0.0, -3.0, 0.0), Qt::AlignRight | Qt::AlignVCenter, label);
            }
            painter.restore();
        }

        // Draw shared vertical cursor across both axes.
        painter.save();
        painter.setClipRect(plot.adjusted(1, 1, -1, -1));
        drawCursor(painter, plot, QColor(255, 0, 0, 180));
        painter.restore();
    }

    void paintStackedSubplots()
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        const QRectF outer = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(chartPanelColor());
        painter.drawRoundedRect(outer, 8, 8);

        const QRectF plot = plotArea();
        if (plot.width() <= 2.0 || plot.height() <= 2.0) {
            return;
        }

        const qreal xMin = xMinimum();
        const qreal xMax = xMaximum();
        const qreal xStep = chartNiceTickStep(xMax - xMin, 6);
        const QVector<qreal> xTicks = chartTickValues(xMin, xMax, xStep);

        const int curveCount = std::max(seriesCount(), int(m_curveNames.size()));
        QList<int> visibleCurves;
        for (int i = 0; i < curveCount; ++i) {
            if (isCurveVisible(i)) {
                visibleCurves.append(i);
            }
        }

        const QFontMetricsF metrics(font());
        painter.setFont(font());

        if (visibleCurves.isEmpty()) {
            painter.setBrush(chartPlotColor());
            painter.setPen(QPen(chartGridColor(), 1.0));
            painter.drawRect(plot);
            painter.setPen(QPen(chartWithAlpha(chartTextColor(), 55), 1.2, Qt::DashLine, Qt::RoundCap));
            painter.drawLine(QPointF(plot.left() + 8.0, plot.center().y()),
                             QPointF(plot.right() - 8.0, plot.center().y()));
        } else {
            const int laneCount = int(visibleCurves.size());
            qreal gap = laneCount > 1 ? 6.0 : 0.0;
            if (laneCount > 1 && plot.height() - gap * (laneCount - 1) < laneCount * 14.0) {
                gap = std::max<qreal>(0.0, (plot.height() - laneCount * 10.0) / (laneCount - 1));
            }
            const qreal laneH = std::max<qreal>(4.0, (plot.height() - gap * (laneCount - 1)) / laneCount);

            QFont laneTickFont = font();
            laneTickFont.setPointSizeF(std::max<qreal>(7.5, laneTickFont.pointSizeF() - 1.0));
            const QFontMetricsF laneFm(laneTickFont);

            const QColor tickTextColor = chartStackedTickTextColor();
            for (int lane = 0; lane < laneCount; ++lane) {
                const int curveIdx = visibleCurves.at(lane);
                const QRectF laneRect(plot.left(), plot.top() + lane * (laneH + gap), plot.width(), laneH);
                const QColor color = chartSeriesColor(curveIdx);
                const bool tightLane = laneH < 36.0;

                painter.setBrush(chartPlotColor());
                painter.setPen(QPen(chartGridColor(), 1.0));
                painter.drawRect(laneRect);

                qreal laneYMin = -1.0;
                qreal laneYMax = 1.0;
                const bool hasData = curveRangeInWindow(curveIdx, !m_autoView, &laneYMin, &laneYMax) ||
                                     curveRangeInWindow(curveIdx, false, &laneYMin, &laneYMax);

                std::optional<double> latestVal;
                if (m_timedMode) {
                    if (curveIdx < m_liveTimed.size()) {
                        const auto &pts = m_liveTimed.at(curveIdx);
                        for (qsizetype j = pts.size() - 1; j >= 0; --j) {
                            if (std::isfinite(pts.at(j).y())) {
                                latestVal = pts.at(j).y();
                                break;
                            }
                        }
                    }
                } else if (curveIdx < m_live.size()) {
                    const auto &vals = m_live.at(curveIdx);
                    for (qsizetype j = vals.size() - 1; j >= 0; --j) {
                        if (std::isfinite(vals.at(j))) {
                            latestVal = vals.at(j);
                            break;
                        }
                    }
                }

                qreal yStep = laneYMax - laneYMin;
                QVector<qreal> yTicks;
                if (tightLane) {
                    yTicks = {laneYMin, laneYMax};
                } else {
                    const int ySteps = laneH >= 96.0 ? 4 : (laneH >= 52.0 ? 3 : 2);
                    yStep = chartNiceTickStep(laneYMax - laneYMin, ySteps);
                    yTicks = chartTickValues(laneYMin, laneYMax, yStep);
                    if (yTicks.isEmpty()) {
                        yTicks = {laneYMin, laneYMax};
                    }
                }

                // Gridlines inside lane.
                painter.save();
                painter.setClipRect(laneRect.adjusted(1.0, 1.0, -1.0, -1.0));
                painter.setPen(QPen(chartGridColor(), 1.0));
                for (const qreal xv : xTicks) {
                    const qreal px = toPixelX(xv, laneRect);
                    painter.drawLine(QPointF(px, laneRect.top()), QPointF(px, laneRect.bottom()));
                }
                if (!tightLane) {
                    for (const qreal yv : yTicks) {
                        const qreal py = mapToRectY(yv, laneRect, laneYMin, laneYMax);
                        painter.drawLine(QPointF(laneRect.left(), py), QPointF(laneRect.right(), py));
                    }
                }

                // Curve polyline inside lane.
                const QPolygonF line =
                    m_timedMode
                        ? (curveIdx < m_liveTimed.size()
                               ? buildTimedPolyline(m_liveTimed.at(curveIdx), laneRect, xMin, xMax, laneYMin, laneYMax)
                               : QPolygonF())
                        : (curveIdx < m_live.size()
                               ? buildIndexedPolyline(m_live.at(curveIdx), laneRect, xMin, xMax, laneYMin, laneYMax)
                               : QPolygonF());
                if (line.size() >= 2) {
                    painter.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawPolyline(line);
                } else if (line.size() == 1) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(color);
                    painter.drawEllipse(line.constFirst(), 2.5, 2.5);
                } else if (!hasData) {
                    painter.setPen(QPen(chartWithAlpha(chartTextColor(), 50), 1.0, Qt::DashLine));
                    painter.drawLine(QPointF(laneRect.left() + 8.0, laneRect.center().y()),
                                     QPointF(laneRect.right() - 8.0, laneRect.center().y()));
                }

                // Lane title badge with crisp color swatch pill and high-contrast text.
                const QString title = m_curveNames.value(curveIdx);
                if (!title.isEmpty() && laneH >= laneFm.height() + 2.0) {
                    painter.setFont(laneTickFont);
                    QString badgeText = title;
                    if (tightLane) {
                        if (latestVal.has_value()) {
                            badgeText = QStringLiteral("%1 · %2").arg(title, chartTickText(*latestVal, yStep));
                        } else if (hasData) {
                            badgeText = QStringLiteral("%1 [%2, %3]")
                                            .arg(title, chartTickText(laneYMin, yStep), chartTickText(laneYMax, yStep));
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
                    painter.setBrush(chartWithAlpha(chartPanelColor(), 220));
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

                // Left axis accent bar in curve color & high-contrast numeric Y ticks.
                painter.setPen(QPen(chartWithAlpha(color, 195), 1.6));
                painter.drawLine(QPointF(laneRect.left(), laneRect.top()), QPointF(laneRect.left(), laneRect.bottom()));

                painter.setFont(laneTickFont);
                painter.setPen(tickTextColor);
                if (laneH < laneFm.height() * 0.9) {
                    continue;
                }
                if (tightLane) {
                    if (laneH >= laneFm.height() * 1.9) {
                        painter.drawText(QRectF(4.0, laneRect.top(), plot.left() - 10.0, laneFm.height()),
                                         Qt::AlignRight | Qt::AlignVCenter, chartTickText(laneYMax, yStep));
                        painter.drawText(
                            QRectF(4.0, laneRect.bottom() - laneFm.height(), plot.left() - 10.0, laneFm.height()),
                            Qt::AlignRight | Qt::AlignVCenter, chartTickText(laneYMin, yStep));
                    } else {
                        const qreal displayVal = latestVal.has_value() ? *latestVal : laneYMax;
                        painter.drawText(QRectF(4.0, laneRect.center().y() - laneFm.height() * 0.5, plot.left() - 10.0,
                                                laneFm.height()),
                                         Qt::AlignRight | Qt::AlignVCenter, chartTickText(displayVal, yStep));
                    }
                } else {
                    qreal lastLabelY = -1.0e9;
                    for (const qreal yv : yTicks) {
                        const qreal py = mapToRectY(yv, laneRect, laneYMin, laneYMax);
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
                            Qt::AlignRight | Qt::AlignVCenter, chartTickText(yv, yStep));
                    }
                }
            }
        }

        // Shared bottom X-axis line and tick labels.
        painter.setFont(font());
        painter.setPen(QPen(chartWithAlpha(chartTextColor(), 145), 1.2));
        painter.drawLine(QPointF(plot.left(), plot.bottom()), QPointF(plot.right(), plot.bottom()));
        painter.setPen(chartStackedTickTextColor());
        qreal lastXLabelRight = -1.0e9;
        for (const qreal xv : xTicks) {
            const qreal px = toPixelX(xv, plot);
            const QString label = m_xTickFormatter ? m_xTickFormatter(xv) : chartTickText(xv, xStep);
            const qreal halfW = std::max<qreal>(36.0, metrics.horizontalAdvance(label) * 0.5 + 4.0);
            if (px - halfW < lastXLabelRight + 4.0) {
                continue;
            }
            lastXLabelRight = px + halfW;
            painter.drawText(QRectF(px - halfW, plot.bottom() + 7.0, halfW * 2.0, metrics.height()),
                             Qt::AlignHCenter | Qt::AlignVCenter, label);
        }

        // Shared vertical red cursor across all lanes.
        painter.save();
        painter.setClipRect(plot.adjusted(1.0, 1.0, -1.0, -1.0));
        drawCursor(painter, plot, QColor(255, 0, 0, 180));
        painter.restore();
    }

    void paintXyTrajectory()
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        const QRectF outer = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(chartPanelColor());
        painter.drawRoundedRect(outer, 8, 8);

        const QRectF plot = plotArea();
        if (plot.width() <= 2.0 || plot.height() <= 2.0) {
            return;
        }

        painter.setBrush(chartPlotColor());
        painter.setPen(QPen(chartGridColor(), 1.0));
        painter.drawRect(plot);

        const qreal xMin = xMinimum();
        const qreal xMax = xMaximum();
        const qreal yMin = yMinimum();
        const qreal yMax = yMaximum();

        const qreal xStep = chartNiceTickStep(xMax - xMin, 6);
        const qreal yStep = chartNiceTickStep(yMax - yMin, 5);
        const QVector<qreal> xTicks = chartTickValues(xMin, xMax, xStep);
        const QVector<qreal> yTicks = chartTickValues(yMin, yMax, yStep);
        const QFontMetricsF metrics(font());
        painter.setFont(font());

        // Gridlines.
        painter.save();
        painter.setClipRect(plot.adjusted(1.0, 1.0, -1.0, -1.0));
        painter.setPen(QPen(chartGridColor(), 1.0));
        for (const qreal xv : xTicks) {
            const qreal px = toPixelX(xv, plot);
            painter.drawLine(QPointF(px, plot.top()), QPointF(px, plot.bottom()));
        }
        for (const qreal yv : yTicks) {
            const qreal py = toPixelY(yv, plot);
            painter.drawLine(QPointF(plot.left(), py), QPointF(plot.right(), py));
        }
        painter.restore();

        // Axis ticks & labels.
        painter.setPen(chartWithAlpha(chartTextColor(), 190));
        for (const qreal yv : yTicks) {
            const qreal py = toPixelY(yv, plot);
            painter.drawText(QRectF(4.0, py - metrics.height() * 0.5, plot.left() - 10.0, metrics.height()),
                             Qt::AlignRight | Qt::AlignVCenter, chartTickText(yv, yStep));
        }
        for (const qreal xv : xTicks) {
            const qreal px = toPixelX(xv, plot);
            painter.drawText(QRectF(px - 36.0, plot.bottom() + 7.0, 72.0, metrics.height()),
                             Qt::AlignHCenter | Qt::AlignVCenter, chartTickText(xv, xStep));
        }
        painter.setPen(QPen(chartWithAlpha(chartTextColor(), 145), 1.2));
        painter.drawLine(QPointF(plot.left(), plot.top()), QPointF(plot.left(), plot.bottom()));
        painter.drawLine(QPointF(plot.left(), plot.bottom()), QPointF(plot.right(), plot.bottom()));

        // Subtle X-axis channel title near bottom-right when available.
        if (!m_curveNames.isEmpty() && !m_curveNames.at(0).isEmpty()) {
            QFont axisFont = font();
            axisFont.setPointSizeF(std::max<qreal>(8.0, axisFont.pointSizeF() - 1.0));
            painter.setFont(axisFont);
            const QFontMetricsF afm(axisFont);
            const QString xLabel = QStringLiteral("X: %1").arg(m_curveNames.at(0));
            const qreal lw = std::min(plot.width() * 0.45, afm.horizontalAdvance(xLabel) + 8.0);
            painter.setPen(chartWithAlpha(chartTextColor(), 165));
            painter.drawText(QRectF(plot.right() - lw, plot.bottom() - afm.height() - 3.0, lw - 4.0, afm.height()),
                             Qt::AlignRight | Qt::AlignVCenter,
                             afm.elidedText(xLabel, Qt::ElideRight, int(std::max<qreal>(8.0, lw - 4.0))));
        }

        // Clip to plot interior for envelope box & trajectory polylines.
        painter.save();
        painter.setClipRect(plot.adjusted(1.0, 1.0, -1.0, -1.0));

        const double envXLo = std::min(m_xyEnvXMin, m_xyEnvXMax);
        const double envXHi = std::max(m_xyEnvXMin, m_xyEnvXMax);
        const double envYLo = std::min(m_xyEnvYMin, m_xyEnvYMax);
        const double envYHi = std::max(m_xyEnvYMin, m_xyEnvYMax);
        const bool validEnv = m_xyEnvelopeEnabled && std::isfinite(envXLo) && std::isfinite(envXHi) &&
                              std::isfinite(envYLo) && std::isfinite(envYHi);
        const bool dark = isDarkTheme();

        auto pointViolatesEnv = [&](const QPointF &pt) -> bool {
            if (!m_xyEnvelopeEnabled) {
                return false;
            }
            if (!validEnv || !std::isfinite(pt.x()) || !std::isfinite(pt.y())) {
                return true;
            }
            return pt.x() < envXLo || pt.x() > envXHi || pt.y() < envYLo || pt.y() > envYHi;
        };

        bool anyViolated = false;
        for (int i = 1; i < m_xyTrajectories.size(); ++i) {
            if (!isCurveVisible(i) || m_xyTrajectories.at(i).isEmpty()) {
                continue;
            }
            if (pointViolatesEnv(m_xyTrajectories.at(i).constLast())) {
                anyViolated = true;
                break;
            }
        }

        // Draw Pass/Fail Envelope box when enabled and finite.
        if (validEnv) {
            QRectF envRect(QPointF(toPixelX(envXLo, plot), toPixelY(envYHi, plot)),
                           QPointF(toPixelX(envXHi, plot), toPixelY(envYLo, plot)));
            envRect = envRect.normalized();
            if (envRect.width() < 2.0) {
                envRect.adjust(-1.0, 0.0, 1.0, 0.0);
            }
            if (envRect.height() < 2.0) {
                envRect.adjust(0.0, -1.0, 0.0, 1.0);
            }
            const QColor fillColor = anyViolated ? QColor(239, 68, 68, dark ? 44 : 34)
                                                 : QColor(22, 163, 74, dark ? 38 : 28);
            const QColor borderColor = anyViolated ? (dark ? QColor(255, 107, 107, 230) : QColor(209, 52, 56, 230))
                                                   : (dark ? QColor(108, 203, 95, 220) : QColor(16, 124, 16, 220));
            painter.setBrush(fillColor);
            painter.setPen(QPen(borderColor, anyViolated ? 1.8 : 1.5, Qt::DashLine));
            painter.drawRect(envRect);
        }

        // Draw trajectory polylines and latest operating point markers.
        bool hasAnyPoint = false;
        for (int i = 1; i < m_xyTrajectories.size(); ++i) {
            if (!isCurveVisible(i)) {
                continue;
            }
            const auto &pts = m_xyTrajectories.at(i);
            if (pts.isEmpty()) {
                continue;
            }
            QPolygonF poly;
            poly.reserve(pts.size());
            std::optional<QPointF> latestData;
            for (const QPointF &pt : pts) {
                if (!std::isfinite(pt.x()) || !std::isfinite(pt.y())) {
                    continue;
                }
                poly << QPointF(toPixelX(pt.x(), plot), toPixelY(pt.y(), plot));
                latestData = pt;
            }
            if (poly.isEmpty()) {
                continue;
            }
            hasAnyPoint = true;
            const QColor color = chartSeriesColor(i);
            if (poly.size() >= 2) {
                painter.setPen(QPen(color, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.setBrush(Qt::NoBrush);
                painter.drawPolyline(poly);
            }

            // Highlighted latest operating point marker.
            const QPointF latestPx = poly.constLast();
            const bool violated = latestData.has_value() && pointViolatesEnv(*latestData);
            const QColor errColor = dark ? QColor(255, 107, 107) : QColor(209, 52, 56);
            if (violated) {
                painter.setPen(QPen(errColor, 2.0));
                painter.setBrush(QColor(239, 68, 68, 68));
                painter.drawEllipse(latestPx, 7.5, 7.5);
            } else {
                painter.setPen(Qt::NoPen);
                painter.setBrush(chartWithAlpha(color, 58));
                painter.drawEllipse(latestPx, 7.0, 7.0);
            }
            painter.setPen(QPen(chartPlotColor(), 1.8));
            painter.setBrush(violated ? errColor : color);
            painter.drawEllipse(latestPx, 4.2, 4.2);
        }

        if (!hasAnyPoint && !validEnv) {
            painter.setPen(QPen(chartWithAlpha(chartTextColor(), 55), 1.2, Qt::DashLine, Qt::RoundCap));
            painter.drawLine(QPointF(plot.left() + 8.0, plot.center().y()),
                             QPointF(plot.right() - 8.0, plot.center().y()));
        }
        painter.restore();
    }

    // The visible stretch of a dashed curve; where a pixel column holds many samples, their lowest and
    // highest are enough.
    QPolygonF polyline(const QList<double> &values, const QRectF &plot) const
    {
        QPolygonF line;
        if (values.isEmpty()) {
            return line;
        }
        const qsizetype last = values.size() - 1;
        const qsizetype from = std::clamp<qsizetype>(qsizetype(std::floor(xMinimum())) - 1, 0, last);
        const qsizetype to = std::clamp<qsizetype>(qsizetype(std::ceil(xMaximum())) + 1, 0, last);
        if (to - from + 1 <= 2 * plot.width()) {
            for (qsizetype i = from; i <= to; ++i) {
                line << QPointF(toPixelX(i, plot), toPixelY(values.at(i), plot));
            }
            return line;
        }
        int column = -1;
        double low = 0, high = 0;
        const auto flush = [&]() {
            if (column >= 0) {
                line << QPointF(column, toPixelY(low, plot)) << QPointF(column, toPixelY(high, plot));
            }
        };
        for (qsizetype i = from; i <= to; ++i) {
            const int at = int(toPixelX(i, plot));
            const double value = values.at(i);
            if (at != column) {
                flush();
                column = at;
                low = high = value;
            } else {
                low = std::min(low, value);
                high = std::max(high, value);
            }
        }
        flush();
        return line;
    }

    // Spans every sample of the shown curves, dashed ones included, with the plot's own vertical margin.
    void fitView()
    {
        if (!m_autoView) {
            update();
            return;
        }

        if (m_renderMode == RenderMode::XyTrajectory) {
            double minX = std::numeric_limits<double>::max();
            double maxX = std::numeric_limits<double>::lowest();
            double minY = std::numeric_limits<double>::max();
            double maxY = std::numeric_limits<double>::lowest();
            for (int i = 1; i < m_xyTrajectories.size(); ++i) {
                if (!isCurveVisible(i)) {
                    continue;
                }
                for (const QPointF &pt : m_xyTrajectories.at(i)) {
                    if (!std::isfinite(pt.x()) || !std::isfinite(pt.y())) {
                        continue;
                    }
                    minX = std::min(minX, double(pt.x()));
                    maxX = std::max(maxX, double(pt.x()));
                    minY = std::min(minY, double(pt.y()));
                    maxY = std::max(maxY, double(pt.y()));
                }
            }
            if (m_xyEnvelopeEnabled) {
                if (std::isfinite(m_xyEnvXMin) && std::isfinite(m_xyEnvXMax)) {
                    minX = std::min(minX, std::min(m_xyEnvXMin, m_xyEnvXMax));
                    maxX = std::max(maxX, std::max(m_xyEnvXMin, m_xyEnvXMax));
                }
                if (std::isfinite(m_xyEnvYMin) && std::isfinite(m_xyEnvYMax)) {
                    minY = std::min(minY, std::min(m_xyEnvYMin, m_xyEnvYMax));
                    maxY = std::max(maxY, std::max(m_xyEnvYMin, m_xyEnvYMax));
                }
            }
            qreal xLow = -1.0, xHigh = 1.0;
            qreal yLow = -1.0, yHigh = 1.0;
            computeNiceRange(minX, maxX, &xLow, &xHigh, false);
            computeNiceRange(minY, maxY, &yLow, &yHigh, false);
            m_fitting = true;
            setXRange(xLow, xHigh);
            setYRange(yLow, yHigh);
            m_fitting = false;
            m_fitted[0] = xMinimum();
            m_fitted[1] = xMaximum();
            m_fitted[2] = yMinimum();
            m_fitted[3] = yMaximum();
            update();
            return;
        }

        double low = std::numeric_limits<double>::max();
        double high = std::numeric_limits<double>::lowest();
        qreal xMin = 0;
        qreal xMax = 1;
        const bool dualY = (m_renderMode == RenderMode::DualYAxis);
        if (m_timedMode) {
            double minX = std::numeric_limits<double>::max();
            double maxX = std::numeric_limits<double>::lowest();
            for (int i = 0; i < m_liveTimed.size(); ++i) {
                if (!isCurveVisible(i)) {
                    continue;
                }
                const bool includeInPrimaryY = !dualY || !isRightAxisCurve(i);
                for (const QPointF &pt : m_liveTimed.at(i)) {
                    if (!std::isfinite(pt.x()) || !std::isfinite(pt.y())) {
                        continue;
                    }
                    minX = std::min(minX, double(pt.x()));
                    maxX = std::max(maxX, double(pt.x()));
                    if (includeInPrimaryY) {
                        low = std::min(low, double(pt.y()));
                        high = std::max(high, double(pt.y()));
                    }
                }
            }
            if (minX <= maxX) {
                xMin = minX;
                xMax = std::max(minX + 1.0, maxX);
            }
        } else {
            qsizetype count = 0;
            const auto take = [&](const QList<double> &values, bool includeInPrimaryY) {
                count = std::max(count, values.size());
                if (!includeInPrimaryY) {
                    return;
                }
                for (const double value : values) {
                    if (!std::isfinite(value)) {
                        continue;
                    }
                    low = std::min(low, value);
                    high = std::max(high, value);
                }
            };
            for (int i = 0; i < m_live.size(); ++i) {
                if (isCurveVisible(i)) {
                    take(m_live.at(i), !dualY || !isRightAxisCurve(i));
                }
            }
            if (m_renderMode != RenderMode::StackedSubplots) {
                for (int i = 0; i < m_references.size(); ++i) {
                    if (!m_referenceHidden.value(i)) {
                        take(m_references.at(i), true);
                    }
                }
            }
            xMin = 0;
            xMax = qreal(std::max<qsizetype>(1, count - 1));
        }

        qreal yLow = -1, yHigh = 1; // the plot's range while it has no data
        if (low <= high) {
            if (m_renderMode == RenderMode::SingleAxis) {
                const qreal padding = std::max(0.2, std::max(1e-6, high - low) * 0.12);
                yLow = low - padding;
                yHigh = high + padding;
                // As the plot's own auto range: no negative axis for readings that are never negative.
                if (low >= 0) {
                    yLow = std::max<qreal>(0, yLow);
                } else if (high <= 0) {
                    yHigh = std::min<qreal>(0, yHigh);
                }
            } else {
                computeNiceRange(low, high, &yLow, &yHigh, true);
            }
        }
        if (dualY) {
            rightAxisRange(false, &m_y2Min, &m_y2Max);
        }
        m_fitting = true;
        setXRange(xMin, xMax);
        setYRange(yLow, yHigh);
        m_fitting = false;
        m_fitted[0] = xMinimum();
        m_fitted[1] = xMaximum();
        m_fitted[2] = yMinimum();
        m_fitted[3] = yMaximum();
        update();
    }

    RenderMode m_renderMode = RenderMode::SingleAxis;
    bool m_timedMode = false;
    QList<QList<double>> m_live;
    QList<QList<QPointF>> m_liveTimed;
    QList<QList<double>> m_references;
    QList<QColor> m_referenceColors;
    QList<bool> m_referenceHidden; // dashed curves hidden from the header
    QList<bool> m_curveVisible;
    QList<bool> m_rightAxisFlags;
    QStringList m_curveNames;
    QList<QList<QPointF>> m_xyTrajectories;
    bool m_xyEnvelopeEnabled = false;
    double m_xyEnvXMin = 0.0;
    double m_xyEnvXMax = 100.0;
    double m_xyEnvYMin = 0.0;
    double m_xyEnvYMax = 100.0;
    std::function<QString(qreal)> m_xTickFormatter;
    qreal m_y2Min = -1.0;
    qreal m_y2Max = 1.0;
    bool m_autoView = true;
    bool m_fitting = false;
    qreal m_fitted[4] = {};
};

// The row above the plot: the chart's title, then an entry per curve reading "name value", the dashed comparison
// curves' too, flowing left to right and onto further rows only where they do not fit. An entry keeps the widest it
// has been, so a reading that gets shorter (100 -> 99.82) leaves the entries after it where they are; a new one
// starts wide enough for a typical reading. Clicking an entry calls toggled(index). PyQt UI Designer's ChartHeader.
class ChartHeader : public QWidget
{
  public:
    struct Entry
    {
        QString name;
        QString value;
        QColor color;
        bool dashed = false; // a loaded run's curve
        bool shown = true;
    };

    explicit ChartHeader(QWidget *parent) : QWidget(parent)
    {
        QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        policy.setHeightForWidth(true);
        setSizePolicy(policy);
    }

    std::function<void(int index)> toggled;

    void setTitle(const QString &title)
    {
        m_title = title;
        updateGeometry();
        update();
    }

    void setForeground(const QColor &color)
    {
        m_foreground = color;
        update();
    }

    void setEntries(const QList<Entry> &entries)
    {
        const QFontMetricsF metrics(entryFont());
        const int height = heightForWidth(width());
        for (qsizetype i = 0; i < entries.size(); ++i) {
            if (i == m_widths.size()) {
                m_widths.append(metrics.horizontalAdvance(entries.at(i).name + QLatin1Char(' ') +
                                                          QLatin1String(kSampleReading)));
            }
            m_widths[i] = std::max(m_widths.at(i), metrics.horizontalAdvance(text(entries.at(i))));
        }
        m_entries = entries;
        if (heightForWidth(width()) != height) {
            updateGeometry();
        }
        update();
    }

    const QList<Entry> &entries() const { return m_entries; }

    // The entries from `first` on belong to new curves (rebuilt, or a run loaded or cleared).
    void renew(int first)
    {
        m_widths.resize(std::clamp<qsizetype>(first, 0, m_widths.size()));
        updateGeometry();
    }

    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return places(width).height; }

    QSize sizeHint() const override
    {
        const Places all = places(1 << 20); // all in one row
        qreal right = all.title.right();
        for (const QRectF &rect : all.entries) {
            right = std::max(right, rect.right());
        }
        return QSize(int(std::ceil(right)) + kPad, heightForWidth(width()));
    }

    QSize minimumSizeHint() const override { return QSize(0, heightForWidth(width())); }

  protected:
    void paintEvent(QPaintEvent *) override
    {
        const Places at = places(width());
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (!m_title.isEmpty()) {
            painter.setFont(titleFont());
            painter.setPen(m_foreground);
            painter.drawText(at.title, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextDontClip, m_title);
        }
        painter.setFont(entryFont());
        for (int i = 0; i < int(at.entries.size()); ++i) {
            const Entry &entry = m_entries.at(i);
            const QRectF rect = at.entries.at(i);
            QColor sample = entry.shown ? entry.color : m_foreground;
            QColor label = m_foreground;
            if (!entry.shown) { // a hidden curve's entry is greyed
                sample.setAlpha(82);
                label.setAlpha(86);
            }
            const qreal middle = rect.center().y();
            painter.setPen(QPen(sample, 2, entry.dashed ? Qt::DashLine : Qt::SolidLine, Qt::FlatCap));
            painter.drawLine(QPointF(rect.left(), middle), QPointF(rect.left() + kSample, middle));
            painter.setPen(label);
            painter.drawText(rect.adjusted(kText, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextDontClip,
                             text(entry));
        }
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            const QList<QRectF> entries = places(width()).entries;
            for (int i = 0; i < int(entries.size()); ++i) {
                if (entries.at(i).contains(event->position()) && toggled) {
                    toggled(i);
                    break;
                }
            }
        }
        event->accept();
    }

  private:
    static constexpr int kPad = 8, kGap = 14, kTitleGap = 20, kSample = 20, kText = 26;

    struct Places
    {
        QRectF title;
        QList<QRectF> entries;
        int height = 0;
    };

    static QString text(const Entry &entry) { return entry.name + QLatin1Char(' ') + entry.value; }

    QFont entryFont() const
    {
        QFont entry = font();
        entry.setPointSizeF(9);
        return entry;
    }

    QFont titleFont() const
    {
        QFont title = font();
        title.setPointSizeF(10);
        return title;
    }

    // The title's rect, the entries' rects and the height, for a width.
    Places places(int width) const
    {
        const qreal row =
            std::ceil(std::max(QFontMetricsF(entryFont()).height(), QFontMetricsF(titleFont()).height())) + 6;
        QList<qreal> widths;
        if (!m_title.isEmpty()) {
            widths.append(QFontMetricsF(titleFont()).horizontalAdvance(m_title));
        }
        for (qsizetype i = 0; i < m_entries.size() && i < m_widths.size(); ++i) {
            widths.append(kText + m_widths.at(i));
        }
        Places at;
        qreal x = kPad, y = 2;
        QList<QRectF> rects;
        for (qsizetype i = 0; i < widths.size(); ++i) {
            if (x > kPad && x + widths.at(i) > width - kPad) {
                x = kPad;
                y += row;
            }
            rects.append(QRectF(x, y, widths.at(i), row));
            x += widths.at(i) + (!m_title.isEmpty() && i == 0 ? kTitleGap : kGap);
        }
        if (!m_title.isEmpty()) {
            at.title = rects.takeFirst();
        }
        at.entries = rects;
        at.height = widths.isEmpty() ? 0 : int(y + row + 2);
        return at;
    }

    QString m_title;
    QColor m_foreground = QColor(0x20, 0x20, 0x20);
    QList<Entry> m_entries;
    QList<qreal> m_widths; // the widest each entry's text has been
};

RealtimeChartWidget::RealtimeChartWidget(const WidgetMeta &meta, QWidget *parent)
    : HmiWidget(meta, parent), m_xAxisMode(QStringLiteral("采样序号")), // i18n: value
      m_plotMode(QStringLiteral("时序曲线")),                           // i18n: value
      m_yAxisLayout(QStringLiteral("单轴")),                            // i18n: value
      m_emptyEpochMs(QDateTime::currentMSecsSinceEpoch())
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(2);

    // The title and a "name value" entry per curve, the dashed ones too; clicking one hides or shows its curve.
    // Above the plot, so no curve runs under it.
    m_header = new ChartHeader(this);
    m_header->toggled = [this](int index) { toggleCurve(index); };
    root->addWidget(m_header);
    m_plot = new ChartPlot(this);
    root->addWidget(m_plot, 1);

    auto *toolbar = new QHBoxLayout;
    toolbar->setContentsMargins(4, 2, 4, 0);
    toolbar->setSpacing(6);
    toolbar->addWidget(new FluentQt::BodyLabel(tr("显示点数"), this));
    m_displayEdit = new FluentQt::LineEdit(this);
    m_displayEdit->setObjectName(QStringLiteral("chartDisplayPoints"));
    m_displayEdit->setAccessibleName(tr("显示点数"));
    m_displayEdit->setFixedWidth(80);
    toolbar->addWidget(m_displayEdit);
    m_xAxisCombo = new FluentQt::ComboBox(this);
    m_xAxisCombo->setObjectName(QStringLiteral("chartXAxisMode"));
    m_xAxisCombo->setAccessibleName(tr("时间轴模式"));
    m_xAxisCombo->setFixedHeight(26);
    m_xAxisCombo->setMinimumWidth(88);
    m_xAxisCombo->setMaximumWidth(104);
    m_xAxisCombo->addItem(tr("采样序号"), {}, QStringLiteral("采样序号")); // i18n: value
    m_xAxisCombo->addItem(tr("相对时间"), {}, QStringLiteral("相对时间")); // i18n: value
    m_xAxisCombo->addItem(tr("真实时间"), {}, QStringLiteral("真实时间")); // i18n: value
    m_xAxisCombo->setCurrentIndex(0);
    fluentToolTip(m_xAxisCombo, tr("时间轴模式"));
    toolbar->addWidget(m_xAxisCombo);

    m_yLayoutCombo = new FluentQt::ComboBox(this);
    m_yLayoutCombo->setObjectName(QStringLiteral("chartYAxisLayout"));
    m_yLayoutCombo->setAccessibleName(tr("纵轴布局"));
    m_yLayoutCombo->setFixedHeight(26);
    m_yLayoutCombo->setMinimumWidth(84);
    m_yLayoutCombo->setMaximumWidth(104);
    m_yLayoutCombo->addItem(tr("单轴"), {}, QStringLiteral("单轴"));         // i18n: value
    m_yLayoutCombo->addItem(tr("左右双轴"), {}, QStringLiteral("左右双轴")); // i18n: value
    m_yLayoutCombo->addItem(tr("独立分栏"), {}, QStringLiteral("独立分栏")); // i18n: value
    m_yLayoutCombo->setCurrentIndex(0);
    fluentToolTip(m_yLayoutCombo, tr("纵轴布局"));
    toolbar->addWidget(m_yLayoutCombo);

    // 实时, the cursor's sample, envelope status, or what went wrong saving, loading or recording.
    m_mode = new FluentQt::CaptionLabel(tr("实时"), this);
    m_mode->setTextColor(QColor(QStringLiteral("#0078d4")), QColor(QStringLiteral("#4aa3df")));
    m_mode->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_mode->setMinimumWidth(1); // a long message is cut short rather than widening the chart
    toolbar->addWidget(m_mode);
    toolbar->addStretch();
    m_pause = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Pause), this);
    m_pause->setObjectName(QStringLiteral("chartPause"));
    m_pause->setCheckable(true);
    fluentToolTip(m_pause, tr("暂停刷新"));
    auto *clearBtn = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Delete), this);
    clearBtn->setObjectName(QStringLiteral("chartClear"));
    fluentToolTip(clearBtn, tr("清空曲线"));
    auto *save = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Save), this);
    fluentToolTip(save, tr("保存完整曲线数据"));
    auto *load = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Folder), this);
    fluentToolTip(load, tr("加载对比曲线"));
    m_clearReference = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Broom), this);
    fluentToolTip(m_clearReference, tr("清除对比"));
    m_clearReference->hide();
    toolbar->addWidget(m_pause);
    toolbar->addWidget(clearBtn);
    toolbar->addWidget(save);
    toolbar->addWidget(load);
    toolbar->addWidget(m_clearReference);
    root->addLayout(toolbar);

    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setInterval(kRefreshMs);
    m_refreshTimer->setSingleShot(true);
    connect(m_refreshTimer, &QTimer::timeout, this, &RealtimeChartWidget::refresh);

    connect(m_pause, &QToolButton::toggled, this, [this](bool paused) {
        m_paused = paused;
        m_pause->setIcon(FluentQt::icon(paused ? FluentQt::FluentIcon::Play : FluentQt::FluentIcon::Pause));
        m_pause->setToolTip(paused ? tr("恢复实时") : tr("暂停刷新"));
        if (!m_cursorMode) {
            updateModeLabel();
        }
    });
    connect(clearBtn, &QToolButton::clicked, this, [this]() {
        for (const auto &history : m_histories) {
            history->clear();
        }
        clearXyTrajectories();
        m_emptyEpochMs = QDateTime::currentMSecsSinceEpoch();
        m_cursorMode = false;
        m_plot->hideCursor();
        m_plot->resetAutoView();
        updateModeLabel();
        refresh();
    });
    connect(m_xAxisCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this](int index) {
        if (index < 0)
            return;
        setXAxisMode(m_xAxisCombo->itemData(index).toString());
    });
    connect(m_yLayoutCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this](int index) {
        if (index < 0)
            return;
        setYAxisLayout(m_yLayoutCombo->itemData(index).toString());
    });
    connect(m_displayEdit, &QLineEdit::editingFinished, this, [this]() {
        bool ok = false;
        const int typed = m_displayEdit->text().trimmed().toInt(&ok);
        setDisplayPoints(ok ? typed : m_displayPoints);
        if (ok)
            saveViewPreference(QStringLiteral("displayPoints"), m_displayPoints);
        refresh();
    });
    connect(save, &QToolButton::clicked, this, [this]() {
        QString filter;
        QString path = QFileDialog::getSaveFileName(visibleWindow(this), tr("保存完整曲线数据"), QString(),
                                                    tr("CSV文件 (*.csv);;JSON文件 (*.json)"), &filter);
        if (!path.isEmpty()) {
            if (QFileInfo(path).suffix().isEmpty()) {
                path += filter.contains(QLatin1String("*.json")) ? QStringLiteral(".json") : QStringLiteral(".csv");
            }
            saveHistory(path);
        }
    });
    connect(load, &QToolButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(visibleWindow(this), tr("加载对比曲线"), QString(),
                                                          tr("CSV文件 (*.csv);;JSON文件 (*.json)"));
        if (!path.isEmpty()) {
            loadReference(path);
        }
    });
    connect(m_clearReference, &QToolButton::clicked, this, [this]() {
        clearReference();
        refresh();
    });
    m_plot->cursorMoved = [this](double x) {
        if (isXyMode()) {
            m_plot->hideCursor();
            return;
        }
        m_cursorMode = true;
        m_cursorX = x;
        m_mode->setTextColor(QColor(QStringLiteral("#0078d4")), QColor(QStringLiteral("#4aa3df")));
        showCursorValues();
    };
    m_plot->cursorCleared = [this]() {
        m_cursorMode = false;
        updateModeLabel();
        showLiveValues();
    };
    connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
            [this]() { applyTheme(); });
}

RealtimeChartWidget::~RealtimeChartWidget() = default;

std::vector<RealtimeChartWidget::Curve> RealtimeChartWidget::curvesFromProperties(const QJsonObject &props)
{
    const int count = chartCurveCount(u"RealtimeChart", props);
    std::vector<Curve> curves;
    for (int i = 0; i < count; ++i) {
        const QJsonObject binding = chartCurveBinding(props, i);
        auto entry = BindingEntry::fromWidget(
            QJsonObject{{QStringLiteral("type"), QStringLiteral("RealtimeChart")}, {QStringLiteral("binding"), binding}});
        QString yAxis = props.value(QStringLiteral("_curve_%1_yAxis").arg(i)).toString().trimmed();
        if (yAxis.isEmpty()) {
            yAxis = props.value(QStringLiteral("_curve_%1_curveYAxis").arg(i)).toString().trimmed();
        }
        const bool rightAxis = yAxis == QStringLiteral("右轴"); // i18n: value
        curves.push_back({chartCurveName(props, i), std::move(entry), {}, DataQuality::Waiting, rightAxis});
    }
    return curves;
}

void RealtimeChartWidget::apply()
{
    m_header->setTitle(text("title"));
    setDisplayPoints(integer("displayPoints"));
    const QString mode = normalizeXAxisMode(text("xAxisMode"));
    m_xAxisMode = mode;
    {
        const QSignalBlocker blocker(m_xAxisCombo);
        const int idx = m_xAxisCombo->findData(mode);
        if (idx >= 0) {
            m_xAxisCombo->setCurrentIndex(idx);
        }
    }
    m_plotMode = normalizePlotMode(text("plotMode"));
    m_yAxisLayout = normalizeYAxisLayout(text("yAxisLayout"));
    {
        const QSignalBlocker blocker(m_yLayoutCombo);
        const int idx = m_yLayoutCombo->findData(m_yAxisLayout);
        if (idx >= 0) {
            m_yLayoutCombo->setCurrentIndex(idx);
        }
    }
    m_xAxisCombo->setVisible(!isXyMode());
    m_yLayoutCombo->setVisible(!isXyMode());
    m_xyEnvelopeEnabled = flag("xyEnvelopeEnabled");
    m_xyEnvelopeXMin = real("xyEnvelopeXMin");
    m_xyEnvelopeXMax = real("xyEnvelopeXMax");
    m_xyEnvelopeYMin = real("xyEnvelopeYMin");
    m_xyEnvelopeYMax = real("xyEnvelopeYMax");

    updatePlotFormatters();
    m_curves = curvesFromProperties(properties());
    rebuildCurves();
}

QString RealtimeChartWidget::xAxisMode() const { return m_xAxisMode; }

void RealtimeChartWidget::setXAxisMode(const QString &mode)
{
    const QString normalized = normalizeXAxisMode(mode);
    {
        const QSignalBlocker blocker(m_xAxisCombo);
        const int idx = m_xAxisCombo->findData(normalized);
        if (idx >= 0 && m_xAxisCombo->currentIndex() != idx) {
            m_xAxisCombo->setCurrentIndex(idx);
        }
    }
    if (m_xAxisMode == normalized) {
        return;
    }
    m_xAxisMode = normalized;
    m_cursorMode = false;
    m_plot->hideCursor();
    m_plot->resetAutoView();
    updateModeLabel();
    updatePlotFormatters();
    refresh();
}

QString RealtimeChartWidget::plotMode() const { return m_plotMode; }

void RealtimeChartWidget::setPlotMode(const QString &mode)
{
    const QString normalized = normalizePlotMode(mode);
    if (m_plotMode == normalized) {
        if (m_xAxisCombo) {
            m_xAxisCombo->setVisible(!isXyMode());
        }
        if (m_yLayoutCombo) {
            m_yLayoutCombo->setVisible(!isXyMode());
        }
        return;
    }
    m_plotMode = normalized;
    if (m_xAxisCombo) {
        m_xAxisCombo->setVisible(!isXyMode());
    }
    if (m_yLayoutCombo) {
        m_yLayoutCombo->setVisible(!isXyMode());
    }
    m_cursorMode = false;
    m_plot->hideCursor();
    m_plot->resetAutoView();
    m_header->renew(0);
    syncPlotConfiguration();
    updatePlotFormatters();
    updateModeLabel();
    refresh();
}

QString RealtimeChartWidget::yAxisLayout() const { return m_yAxisLayout; }

void RealtimeChartWidget::setYAxisLayout(const QString &layout)
{
    const QString normalized = normalizeYAxisLayout(layout);
    if (m_yLayoutCombo) {
        const QSignalBlocker blocker(m_yLayoutCombo);
        const int idx = m_yLayoutCombo->findData(normalized);
        if (idx >= 0 && m_yLayoutCombo->currentIndex() != idx) {
            m_yLayoutCombo->setCurrentIndex(idx);
        }
    }
    if (m_yAxisLayout == normalized) {
        return;
    }
    m_yAxisLayout = normalized;
    m_plot->resetAutoView();
    m_header->renew(0);
    syncPlotConfiguration();
    updateModeLabel();
    refresh();
}

bool RealtimeChartWidget::isXyEnvelopeEnabled() const { return m_xyEnvelopeEnabled; }

RealtimeChartWidget::XyEnvelopeState RealtimeChartWidget::xyEnvelopeState() const
{
    if (m_curves.size() < 2 || m_latestFinite.size() < 2 || m_xyTrajectories.size() < 2) {
        return XyEnvelopeState::Waiting;
    }

    const auto isErrorQuality = [](DataQuality q) {
        return q != DataQuality::Current && q != DataQuality::Waiting;
    };

    const double xLo = std::min(m_xyEnvelopeXMin, m_xyEnvelopeXMax);
    const double xHi = std::max(m_xyEnvelopeXMin, m_xyEnvelopeXMax);
    const double yLo = std::min(m_xyEnvelopeYMin, m_xyEnvelopeYMax);
    const double yHi = std::max(m_xyEnvelopeYMin, m_xyEnvelopeYMax);
    const bool validBox = std::isfinite(xLo) && std::isfinite(xHi) && std::isfinite(yLo) && std::isfinite(yHi);

    bool anyViolated = false;
    bool anyInvalid = false;
    bool anyWaiting = false;
    int visibleYCount = 0;

    const DataQuality xQuality = m_curves[0].quality;
    const bool xValid = (xQuality == DataQuality::Current) && m_latestFinite[0].has_value() &&
                        std::isfinite(*m_latestFinite[0]);
    if (isErrorQuality(xQuality)) {
        anyInvalid = true;
    } else if (!xValid) {
        anyWaiting = true;
    }

    for (size_t i = 1; i < m_curves.size() && i < m_latestFinite.size() && i < m_xyTrajectories.size(); ++i) {
        if (!m_plot->isCurveVisible(int(i))) {
            continue;
        }
        ++visibleYCount;
        const DataQuality yQuality = m_curves[i].quality;
        if (isErrorQuality(yQuality)) {
            anyInvalid = true;
            continue;
        }
        const bool yValid = (yQuality == DataQuality::Current) && m_latestFinite[i].has_value() &&
                            std::isfinite(*m_latestFinite[i]);
        if (!yValid || m_xyTrajectories[i].empty()) {
            anyWaiting = true;
            continue;
        }
        if (xValid) {
            const QPointF &pt = m_xyTrajectories[i].back();
            if (!validBox || !std::isfinite(pt.x()) || !std::isfinite(pt.y()) || pt.x() < xLo || pt.x() > xHi ||
                pt.y() < yLo || pt.y() > yHi) {
                anyViolated = true;
            }
        }
    }

    if (anyViolated) {
        return XyEnvelopeState::Violated;
    }
    if (anyInvalid) {
        return XyEnvelopeState::Invalid;
    }
    if (visibleYCount == 0 || anyWaiting) {
        return XyEnvelopeState::Waiting;
    }
    return XyEnvelopeState::Qualified;
}

bool RealtimeChartWidget::isXyEnvelopeViolated() const
{
    if (!isXyMode() || !m_xyEnvelopeEnabled) {
        return false;
    }
    return xyEnvelopeState() == XyEnvelopeState::Violated;
}

qsizetype RealtimeChartWidget::xyPointCount(int yCurveIndex) const
{
    if (yCurveIndex < 1 || yCurveIndex >= int(m_xyTrajectories.size())) {
        return 0;
    }
    return qsizetype(m_xyTrajectories[size_t(yCurveIndex)].size());
}

QStringList RealtimeChartWidget::headerReadings() const
{
    QStringList values;
    if (!m_header) {
        return values;
    }
    const auto &items = m_header->entries();
    values.reserve(items.size());
    for (const auto &entry : items) {
        values.append(entry.value);
    }
    return values;
}

bool RealtimeChartWidget::isXyMode() const
{
    return m_plotMode == QStringLiteral("X-Y 轨迹"); // i18n: value
}

bool RealtimeChartWidget::isDualYMode() const
{
    return !isXyMode() && m_yAxisLayout == QStringLiteral("左右双轴"); // i18n: value
}

bool RealtimeChartWidget::hasAnyVisibleXyPoint() const
{
    for (size_t i = 1; i < m_xyTrajectories.size(); ++i) {
        if (m_plot->isCurveVisible(int(i)) && !m_xyTrajectories[i].empty()) {
            return true;
        }
    }
    return false;
}

void RealtimeChartWidget::syncPlotConfiguration()
{
    QStringList names;
    QList<bool> rightFlags;
    names.reserve(qsizetype(m_curves.size()));
    rightFlags.reserve(qsizetype(m_curves.size()));
    for (const Curve &curve : m_curves) {
        names.append(curve.name);
        rightFlags.append(curve.rightAxis);
    }
    m_plot->setCurveMetadata(names, rightFlags);
    if (isXyMode() && m_plot->seriesCount() > 0 && !m_plot->isCurveVisible(0)) {
        m_plot->setCurveVisible(0, true);
    }
    m_plot->setXyEnvelope(m_xyEnvelopeEnabled, m_xyEnvelopeXMin, m_xyEnvelopeXMax, m_xyEnvelopeYMin, m_xyEnvelopeYMax);

    ChartPlot::RenderMode renderMode = ChartPlot::RenderMode::SingleAxis;
    if (isXyMode()) {
        renderMode = ChartPlot::RenderMode::XyTrajectory;
    } else if (m_yAxisLayout == QStringLiteral("左右双轴")) { // i18n: value
        renderMode = ChartPlot::RenderMode::DualYAxis;
    } else if (m_yAxisLayout == QStringLiteral("独立分栏")) { // i18n: value
        renderMode = ChartPlot::RenderMode::StackedSubplots;
    }
    m_plot->setRenderMode(renderMode);
}

void RealtimeChartWidget::updateModeLabel()
{
    if (!m_mode || m_cursorMode) {
        return;
    }
    if (m_paused) {
        m_mode->setTextColor(QColor(QStringLiteral("#0078d4")), QColor(QStringLiteral("#4aa3df")));
        m_mode->setText(tr("已暂停"));
        return;
    }
    if (isXyMode() && m_xyEnvelopeEnabled) {
        switch (xyEnvelopeState()) {
        case XyEnvelopeState::Violated:
            m_mode->setTextColor(QColor(QStringLiteral("#d13438")), QColor(QStringLiteral("#ff6b6b")));
            m_mode->setText(tr("包络越界"));
            return;
        case XyEnvelopeState::Invalid:
            m_mode->setTextColor(QColor(QStringLiteral("#c45c00")), QColor(QStringLiteral("#ffb900")));
            m_mode->setText(tr("数据无效"));
            return;
        case XyEnvelopeState::Waiting:
            m_mode->setTextColor(QColor(QStringLiteral("#666666")), QColor(QStringLiteral("#b3b3b3")));
            m_mode->setText(tr("等待数据"));
            return;
        case XyEnvelopeState::Qualified:
            m_mode->setTextColor(QColor(QStringLiteral("#107c10")), QColor(QStringLiteral("#6ccb5f")));
            m_mode->setText(tr("合格"));
            return;
        }
    }
    m_mode->setTextColor(QColor(QStringLiteral("#0078d4")), QColor(QStringLiteral("#4aa3df")));
    m_mode->setText(tr("实时"));
}

void RealtimeChartWidget::clearXyTrajectories()
{
    m_latestFinite.assign(m_curves.size(), std::nullopt);
    m_xyTrajectories.assign(m_curves.size(), {});
}

void RealtimeChartWidget::recordXySample(int curve, double value)
{
    if (!std::isfinite(value) || curve < 0 || curve >= int(m_latestFinite.size())) {
        return;
    }
    m_latestFinite[size_t(curve)] = value;
    const auto pushPair = [&](size_t yIdx, double x, double y) {
        if (yIdx == 0 || yIdx >= m_xyTrajectories.size()) {
            return;
        }
        auto &traj = m_xyTrajectories[yIdx];
        if (int(traj.size()) >= kHistoryLimit) {
            traj.pop_front();
        }
        traj.emplace_back(x, y);
    };
    if (curve == 0) {
        for (size_t i = 1; i < m_latestFinite.size(); ++i) {
            if (m_latestFinite[i].has_value()) {
                pushPair(i, value, *m_latestFinite[i]);
            }
        }
    } else if (!m_latestFinite.empty() && m_latestFinite[0].has_value()) {
        pushPair(size_t(curve), *m_latestFinite[0], value);
    }
}

bool RealtimeChartWidget::isTimedAxis() const
{
    return m_xAxisMode == QStringLiteral("相对时间") || m_xAxisMode == QStringLiteral("真实时间"); // i18n: value
}

qint64 RealtimeChartWidget::earliestTimestampMs() const
{
    std::optional<qint64> earliest;
    for (const auto &history : m_histories) {
        if (const auto ts = history->firstTimestampMs()) {
            if (!earliest || *ts < *earliest) {
                earliest = *ts;
            }
        }
    }
    return earliest.value_or(m_emptyEpochMs);
}

double RealtimeChartWidget::currentXSpan() const
{
    if (m_refreshTimer && m_refreshTimer->isActive() && m_plot->isAutoView() && isTimedAxis()) {
        const qint64 baseMs = earliestTimestampMs();
        double minX = std::numeric_limits<double>::max();
        double maxX = std::numeric_limits<double>::lowest();
        for (size_t i = 0; i < m_histories.size(); ++i) {
            if (!m_plot->isCurveVisible(int(i))) {
                continue;
            }
            const auto samples = m_histories[i]->timedTail(m_displayPoints);
            for (const auto &s : samples) {
                const double x = double(s.timestampMs - baseMs) / 1000.0;
                minX = std::min(minX, x);
                maxX = std::max(maxX, x);
            }
        }
        if (minX <= maxX) {
            return std::max(1.0, maxX - minX);
        }
    }
    return std::max(0.0, double(m_plot->xMaximum() - m_plot->xMinimum()));
}

QString RealtimeChartWidget::formatXAxisTick(double x) const
{
    if (m_xAxisMode == QStringLiteral("相对时间")) { // i18n: value
        const bool negative = x < 0.0;
        const double ax = std::abs(x);
        const QString prefix = negative ? QStringLiteral("-") : QString();
        if (ax < 60.0) {
            const double span = currentXSpan();
            return prefix + QString::number(ax, 'f', span < 10.0 ? 1 : 0) + QStringLiteral("s");
        }
        const qint64 totalSec = qRound64(ax);
        if (totalSec < 3600) {
            const qint64 mins = totalSec / 60;
            const qint64 secs = totalSec % 60;
            return prefix +
                   QStringLiteral("%1:%2").arg(mins, 2, 10, QLatin1Char('0')).arg(secs, 2, 10, QLatin1Char('0'));
        }
        const qint64 hours = totalSec / 3600;
        const qint64 mins = (totalSec % 3600) / 60;
        const qint64 secs = totalSec % 60;
        return prefix + QStringLiteral("%1:%2:%3")
                            .arg(hours, 2, 10, QLatin1Char('0'))
                            .arg(mins, 2, 10, QLatin1Char('0'))
                            .arg(secs, 2, 10, QLatin1Char('0'));
    }
    if (m_xAxisMode == QStringLiteral("真实时间")) { // i18n: value
        const qint64 baseMs = earliestTimestampMs();
        const double span = currentXSpan();
        return QDateTime::fromMSecsSinceEpoch(baseMs + qRound64(x * 1000.0))
            .toLocalTime()
            .toString(span < 5.0 ? QStringLiteral("HH:mm:ss.zzz") : QStringLiteral("HH:mm:ss"));
    }
    if (std::abs(x - std::round(x)) < 1e-6) {
        return QString::number(qRound64(x));
    }
    return QString::number(x, 'g', 6);
}

QString RealtimeChartWidget::formatCursorX(double x) const
{
    if (m_xAxisMode == QStringLiteral("相对时间")) { // i18n: value
        return x < 0.0 ? QStringLiteral("%1 s").arg(QString::number(x, 'f', 2))
                       : tr("+%1 s").arg(QString::number(x, 'f', 2));
    }
    if (m_xAxisMode == QStringLiteral("真实时间")) { // i18n: value
        const qint64 baseMs = earliestTimestampMs();
        return QDateTime::fromMSecsSinceEpoch(baseMs + qRound64(x * 1000.0))
            .toLocalTime()
            .toString(QStringLiteral("HH:mm:ss.zzz"));
    }
    return QString::number(qint64(std::nearbyint(x)));
}

void RealtimeChartWidget::updatePlotFormatters()
{
    if (!isTimedAxis() || isXyMode()) {
        m_plot->setXAxisValueFormatter({});
        m_plot->setCrosshairXValueFormatter({});
        m_plot->setCustomXTickFormatter({});
        return;
    }
    auto formatter = [this](qreal x) { return formatXAxisTick(double(x)); };
    m_plot->setXAxisValueFormatter(formatter);
    m_plot->setCustomXTickFormatter(formatter);
    m_plot->setCrosshairXValueFormatter([this](qreal x) { return formatCursorX(double(x)); });
}

void RealtimeChartWidget::setDisplayPoints(int points)
{
    m_displayPoints = std::clamp(points, 10, kHistoryLimit);
    m_displayEdit->setText(QString::number(m_displayPoints));
    m_plot->setCapacity(m_displayPoints);
}

void RealtimeChartWidget::rebuildCurves()
{
    clearReference(); // its header entries follow the live curves', rebuilt here
    // A curve keeps its samples while the curves are reconfigured; only removed curves lose theirs.
    while (m_histories.size() > m_curves.size()) {
        m_histories.pop_back();
    }
    while (m_histories.size() < m_curves.size()) {
        m_histories.push_back(std::make_unique<ChartHistory>(kHistoryLimit));
    }
    clearXyTrajectories();
    m_plot->clearSeries();
    m_plot->resetCurveVisibility();
    for (size_t i = 0; i < m_curves.size(); ++i) {
        m_plot->addSeries(m_curves[i].name, chartSeriesColor(int(i)));
    }
    syncPlotConfiguration();
    m_header->renew(0);
    m_cursorMode = false;
    m_plot->hideCursor();
    updateModeLabel();
    applyTheme();
}

void RealtimeChartWidget::applyTheme()
{
    const bool dark = isDarkTheme();
    const QString foreground = dark ? QStringLiteral("#e5e5e5") : QStringLiteral("#202020");
    m_header->setForeground(QColor(foreground));
    for (int i = 0; i < m_plot->seriesCount(); ++i) {
        m_plot->setSeriesColor(i, chartSeriesColor(i));
    }
    refresh(); // and the header's entries in the new curve colours
}

void RealtimeChartWidget::appendSample(int curve, double value)
{
    appendSampleAt(curve, value, QDateTime::currentMSecsSinceEpoch());
}

void RealtimeChartWidget::appendSampleAt(int curve, double value, qint64 timestampMs)
{
    if (m_paused || curve < 0 || curve >= int(m_histories.size())) {
        return;
    }
    if (!std::isfinite(value)) {
        return;
    }
    QString error;
    if (!m_histories[size_t(curve)]->append(value, timestampMs, &error)) {
        if (!error.isEmpty()) {
            m_mode->setText(tr("记录失败: %1").arg(error));
        }
        return;
    }
    if (size_t(curve) < m_curves.size()) {
        m_curves[size_t(curve)].quality = DataQuality::Current;
    }
    recordXySample(curve, value);
    if (isXyMode() && m_xyEnvelopeEnabled && !m_cursorMode) {
        updateModeLabel();
    }
    if (!m_refreshTimer->isActive()) {
        m_refreshTimer->start();
    }
}

qint64 RealtimeChartWidget::windowStart() const
{
    qint64 count = 0;
    for (const auto &history : m_histories) {
        count = std::max(count, history->count());
    }
    return std::max<qint64>(0, count - m_displayPoints);
}

void RealtimeChartWidget::refresh()
{
    m_refreshTimer->stop();
    if (isXyMode()) {
        QList<QList<QPointF>> trajectories;
        trajectories.reserve(qsizetype(m_xyTrajectories.size()));
        for (const auto &traj : m_xyTrajectories) {
            const qsizetype total = qsizetype(traj.size());
            const qsizetype skip = std::max<qsizetype>(0, total - m_displayPoints);
            QList<QPointF> tail;
            tail.reserve(total - skip);
            for (qsizetype i = skip; i < total; ++i) {
                tail.append(traj[size_t(i)]);
            }
            trajectories.append(std::move(tail));
        }
        m_plot->showXyTrajectories(trajectories);
        updateModeLabel();
        showLiveValues();
        return;
    }

    // A loaded run lines up sample for sample with the live window.
    const qint64 start = windowStart();
    QList<QList<double>> references;
    QList<QColor> colors;
    for (int i = 0; i < m_references.size(); ++i) {
        references.append(m_references.at(i).values.mid(start, m_displayPoints));
        colors.append(chartSeriesColor(int(m_curves.size()) + i));
    }
    if (isTimedAxis()) {
        const qint64 baseMs = earliestTimestampMs();
        QList<QList<QPointF>> liveTimed;
        liveTimed.reserve(qsizetype(m_histories.size()));
        for (const auto &history : m_histories) {
            const auto timed = history->timedTail(m_displayPoints);
            QList<QPointF> pts;
            pts.reserve(timed.size());
            for (const auto &s : timed) {
                pts.append(QPointF(double(s.timestampMs - baseMs) / 1000.0, s.value));
            }
            liveTimed.append(std::move(pts));
        }
        m_plot->showTimedWindows(liveTimed, references, colors);
    } else {
        QList<QList<double>> live;
        live.reserve(qsizetype(m_histories.size()));
        for (const auto &history : m_histories) {
            live.append(history->tail(m_displayPoints));
        }
        m_plot->showWindows(live, references, colors);
    }
    if (m_cursorMode) {
        showCursorValues();
    } else {
        updateModeLabel();
        showLiveValues();
    }
}

void RealtimeChartWidget::showLiveValues()
{
    qint64 count = 0;
    QStringList values;
    for (size_t i = 0; i < m_curves.size(); ++i) {
        const std::optional<double> last = m_histories[i]->last();
        const auto quality = m_curves[i].quality;
        values.append(quality != DataQuality::Current && quality != DataQuality::Waiting
                          ? dataQualityText(quality) : last ? reading(*last) : QStringLiteral("--"));
        count = std::max(count, m_histories[i]->count());
    }
    showValues(values, count - 1); // the loaded run where the live one has got to
}

void RealtimeChartWidget::receiveCurve(int index, const QVariant &value, const DataSource &source)
{
    auto &curve = m_curves[size_t(index)];
    if (const auto y = curve.binding->chartSample(value)) {
        curve.source.update({*y, source, {}, DataQuality::Current, {}});
        updateCurve(index, curve.source.sample());
    }
}

void RealtimeChartWidget::updateCurve(int index, const DataPointSample &sample)
{
    if (index < 0 || index >= int(m_curves.size())) {
        return;
    }
    auto &curve = m_curves[size_t(index)];
    const bool changed = curve.quality != sample.quality;
    curve.quality = sample.quality;
    if (sample.quality == DataQuality::Current) {
        const double value = sample.value.toDouble();
        if (std::isfinite(value)) {
            appendSample(index, value);
        } else {
            if (size_t(index) < m_latestFinite.size()) {
                m_latestFinite[size_t(index)].reset();
            }
            if (isXyMode() && m_xyEnvelopeEnabled && !m_cursorMode) {
                updateModeLabel();
            }
            if (!m_refreshTimer->isActive()) {
                m_refreshTimer->start();
            }
        }
    } else {
        if (size_t(index) < m_latestFinite.size()) {
            m_latestFinite[size_t(index)].reset();
        }
        if (isXyMode() && m_xyEnvelopeEnabled && !m_cursorMode) {
            updateModeLabel();
        }
        if (changed && !m_refreshTimer->isActive()) {
            m_refreshTimer->start();
        }
    }
}

void RealtimeChartWidget::showCursorValues()
{
    if (isTimedAxis()) {
        const qint64 baseMs = earliestTimestampMs();
        m_mode->setText(formatCursorX(m_cursorX));
        const double targetMs = double(baseMs) + m_cursorX * 1000.0;
        QStringList values;
        qint64 refIndex = -1;
        for (size_t i = 0; i < m_curves.size(); ++i) {
            const QList<ChartHistory::TimedSample> shown = m_histories[i]->timedTail(m_displayPoints);
            if (shown.isEmpty()) {
                values.append(QStringLiteral("--"));
                continue;
            }
            qsizetype best = 0;
            double bestDist = std::abs(double(shown.at(0).timestampMs) - targetMs);
            for (qsizetype j = 1; j < shown.size(); ++j) {
                const double dist = std::abs(double(shown.at(j).timestampMs) - targetMs);
                if (dist < bestDist) {
                    bestDist = dist;
                    best = j;
                }
            }
            if (refIndex < 0) {
                refIndex = best;
            }
            values.append(reading(shown.at(best).value));
        }
        showValues(values, refIndex >= 0 ? windowStart() + refIndex : -1);
        return;
    }
    // Python's round(): halves go to the even neighbour.
    const qint64 index = qint64(std::nearbyint(m_cursorX));
    m_mode->setText(tr("游标: x=%1").arg(index));
    QStringList values;
    for (size_t i = 0; i < m_curves.size(); ++i) {
        const QList<double> shown = m_histories[i]->tail(m_displayPoints);
        values.append(index >= 0 && index < shown.size() ? reading(shown.at(index)) : QStringLiteral("--"));
    }
    showValues(values, windowStart() + index);
}

void RealtimeChartWidget::showValues(const QStringList &live, qint64 referenceSample)
{
    QList<ChartHeader::Entry> entries;
    const bool dualY = isDualYMode();
    const bool xyMode = isXyMode();
    for (int i = 0; i < live.size(); ++i) {
        QString label = m_curves[size_t(i)].name;
        if (xyMode && i == 0) {
            label = QStringLiteral("[X] %1").arg(label);
        } else if (dualY && m_curves[size_t(i)].rightAxis) {
            label = QStringLiteral("[R] %1").arg(label);
        }
        entries.append({label, live.at(i), chartSeriesColor(i), false, m_plot->isCurveVisible(i)});
    }
    const bool stackedMode = !xyMode && m_yAxisLayout == QStringLiteral("独立分栏"); // i18n: value
    if (!isTimedAxis() && !xyMode && !stackedMode) {
        for (int i = 0; i < m_references.size(); ++i) {
            const QList<double> &values = m_references.at(i).values;
            const QString value = referenceSample >= 0 && referenceSample < values.size()
                                      ? reading(values.at(referenceSample))
                                      : QStringLiteral("--");
            entries.append({m_references.at(i).name, value, chartSeriesColor(int(m_curves.size()) + i), true,
                            m_plot->isReferenceVisible(i)});
        }
    }
    m_header->setEntries(entries);
}

void RealtimeChartWidget::toggleCurve(int index)
{
    if (index < m_plot->seriesCount()) {
        if (isXyMode() && index == 0) {
            return;
        }
        const bool shown = !m_plot->isCurveVisible(index);
        m_plot->setCurveVisible(index, shown);
        saveViewPreference(QStringLiteral("visibleCurve%1").arg(index), shown);
    } else {
        const int reference = index - m_plot->seriesCount();
        m_plot->setReferenceVisible(reference, !m_plot->isReferenceVisible(reference));
    }
    updateModeLabel();
    refresh();
}

void RealtimeChartWidget::saveHistory(const QString &path)
{
    QStringList names;
    for (const Curve &curve : m_curves) {
        names.append(curve.name);
    }
    bool unreadable = false;
    QList<ChartSamples> samples;
    for (const auto &history : m_histories) {
        samples.append(history->samples(&unreadable));
    }
    QSaveFile file(path);
    QString error;
    if (!file.open(QIODevice::WriteOnly)) {
        error = file.errorString();
    } else if (!writeChartFile(&file, chartFileFormat(path), names, samples, &error)) {
        file.cancelWriting();
    } else if (unreadable) {
        error = tr("无法读取曲线历史");
        file.cancelWriting();
    } else if (!file.commit()) {
        error = file.errorString();
    }
    if (!error.isEmpty()) {
        m_mode->setText(tr("保存失败: %1").arg(error));
    }
}

void RealtimeChartWidget::loadReference(const QString &path)
{
    QFile file(path);
    QStringList names;
    QList<QList<double>> values;
    QString error;
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
    } else if (!readChartFile(file.readAll(), chartFileFormat(path), &names, &values, &error) && error.isEmpty()) {
        error = tr("无法读取");
    }
    if (!error.isEmpty()) {
        m_mode->setText(tr("加载失败: %1").arg(error));
        return;
    }
    clearReference();
    const QString stem = QFileInfo(path).completeBaseName();
    for (int i = 0; i < names.size(); ++i) {
        m_references.append({tr("%1（%2）").arg(names.at(i), stem), values.value(i)});
    }
    m_clearReference->show();
    applyTheme();
}

void RealtimeChartWidget::clearReference()
{
    m_references.clear();
    m_plot->showAllReferences();
    m_header->renew(int(m_curves.size()));
    m_clearReference->hide();
}

void RealtimeChartWidget::onAttached()
{
    setDisplayPoints(viewPreference(QStringLiteral("displayPoints"), m_displayPoints).toInt());
    rememberViewOption(m_xAxisCombo, QStringLiteral("xAxisMode"));
    rememberViewOption(m_yLayoutCombo, QStringLiteral("yAxisLayout"));
    for (int i = 0; i < m_plot->seriesCount(); ++i) {
        const bool shown =
            (isXyMode() && i == 0) ? true : viewPreference(QStringLiteral("visibleCurve%1").arg(i), true).toBool();
        m_plot->setCurveVisible(i, shown);
    }
    refresh();
    m_curves = curvesFromProperties(properties());
    for (Curve &curve : m_curves) {
        if (curve.binding && !context()->resolveBindingSource(*curve.binding)) {
            curve.quality = DataQuality::ConfigurationError;
            curve.binding.reset();
        }
    }
    m_hasCanCurves = std::any_of(m_curves.begin(), m_curves.end(), [](const Curve &curve) {
        return curve.binding && curve.binding->parseMode == ParseMode::CanSignal;
    });

    live(connect(context()->projectData(), &ProjectData::valuesChanged, this, [this](const Message &values) {
        if (!context()->isActive())
            return;
        for (size_t i = 0; i < m_curves.size(); ++i) {
            const auto &binding = m_curves[i].binding;
            if (!binding || binding->parseMode != ParseMode::DataPoint || !values.contains(binding->key))
                continue;
            auto sample = context()->projectData()->sample(binding->key);
            if (sample.quality == DataQuality::Current) {
                const auto y = binding->chartSample(values.value(binding->key));
                if (!y)
                    continue;
                sample.value = *y;
            }
            updateCurve(int(i), sample);
        }
    }));
    QList<S7::Need> s7Needs;
    for (const Curve &curve : m_curves) {
        if (curve.binding && curve.binding->s7)
            s7Needs.append({curve.binding->sourceCardId, *curve.binding->s7});
    }
    context()->setS7CurveNeeds(this,s7Needs);
    live(connect(context(),&RuntimeContext::s7Sample,this,[this](const S7::Sample &sample) {
        for(size_t i=0;i<m_curves.size();++i) {
            const auto &binding=m_curves[i].binding;
            if (binding && binding->s7 && binding->sourceCardId == sample.sourceCardId &&
                binding->s7->address.canonical == sample.address && binding->s7->type.name == sample.dataType) {
                if (sample.quality == QLatin1String("good"))
                    receiveCurve(int(i), sample.value, {sample.sourceCardId, 0, {}});
                else
                    updateCurve(int(i), {{}, {}, {}, DataQuality::Old, {}});
            }
        }
    }));

    QList<OpcUa::Need> opcuaNeeds;
    for (const Curve &curve : m_curves) {
        if (curve.binding && curve.binding->opcua)
            opcuaNeeds.append(OpcUa::Need{curve.binding->sourceCardId, *curve.binding->opcua});
    }
    context()->setOpcUaCurveNeeds(this, opcuaNeeds);
    live(connect(context(), &RuntimeContext::opcuaSample, this, [this](const OpcUa::Sample &sample) {
        for (size_t i = 0; i < m_curves.size(); ++i) {
            const auto &binding = m_curves[i].binding;
            if (binding && binding->opcua && binding->sourceCardId == sample.sourceCardId &&
                binding->opcua->nodeId.canonical == sample.nodeId) {
                if (sample.quality == QLatin1String("good"))
                    receiveCurve(int(i), sample.value, {sample.sourceCardId, 0, {}});
                else
                    updateCurve(int(i), {{}, {}, {}, DataQuality::Old, {}});
            }
        }
    }));

    QList<PointNeed> mcNeeds;
    QList<PointNeed> scpiNeeds;
    QList<PointNeed> pluginNeeds;
    QList<PointNeed> adsNeeds;
    for (const Curve &curve : m_curves) {
        if (!curve.binding)
            continue;
        if (curve.binding->mc) {
            mcNeeds.append(PointNeed{QStringLiteral("mc"), curve.binding->sourceCardId,
                                     curve.binding->mc->address.canonical, curve.binding->mc->dataType,
                                     curve.binding->mc->periodMs, Mc::pointJson(*curve.binding->mc)});
        } else if (curve.binding->scpi && curve.binding->scpi->isReadable()) {
            scpiNeeds.append(PointNeed{QStringLiteral("scpi"), curve.binding->sourceCardId,
                                       curve.binding->scpi->command, curve.binding->scpi->dataType,
                                       curve.binding->scpi->periodMs, Scpi::pointJson(*curve.binding->scpi)});
        } else if (curve.binding->plugin && curve.binding->plugin->access != QLatin1String("W")) {
            pluginNeeds.append(PointNeed{QStringLiteral("plugin"), curve.binding->sourceCardId,
                                         curve.binding->plugin->address, curve.binding->plugin->dataType,
                                         curve.binding->plugin->periodMs, SidecarPlugin::pointJson(*curve.binding->plugin)});
        } else if (curve.binding->ads && curve.binding->ads->isReadable()) {
            adsNeeds.append(PointNeed{QStringLiteral("ads"), curve.binding->sourceCardId,
                                      curve.binding->ads->address.canonical, curve.binding->ads->dataType,
                                      curve.binding->ads->periodMs, Ads::pointJson(*curve.binding->ads)});
        }
    }
    context()->setSessionCurveNeeds(QStringLiteral("mc"), this, mcNeeds);
    context()->setSessionCurveNeeds(QStringLiteral("scpi"), this, scpiNeeds);
    context()->setSessionCurveNeeds(QStringLiteral("plugin"), this, pluginNeeds);
    context()->setSessionCurveNeeds(QStringLiteral("ads"), this, adsNeeds);
    live(connect(context(), &RuntimeContext::sessionSampleReceived, this, [this](const PointSample &sample) {
        const QString key = sample.matchKey();
        for (size_t i = 0; i < m_curves.size(); ++i) {
            const auto &binding = m_curves[i].binding;
            if (!binding)
                continue;
            QString curveKey;
            if (binding->mc)
                curveKey = pointSessionMatchKey(u"mc", binding->sourceCardId, binding->mc->sampleAddress(),
                                                binding->mc->dataType);
            else if (binding->scpi)
                curveKey = pointSessionMatchKey(u"scpi", binding->sourceCardId, binding->scpi->sampleAddress(),
                                                binding->scpi->dataType);
            else if (binding->plugin)
                curveKey = pointSessionMatchKey(u"plugin", binding->sourceCardId, binding->plugin->address,
                                                binding->plugin->dataType);
            else if (binding->ads)
                curveKey = pointSessionMatchKey(u"ads", binding->sourceCardId, binding->ads->sampleAddress(),
                                                binding->ads->dataType);
            else
                continue;
            if (curveKey != key)
                continue;
            if (sample.quality == QLatin1String("good")) {
                receiveCurve(int(i), sample.value, {sample.sourceCardId, 0, {}});
            } else {
                const DataQuality q = sample.quality == QLatin1String("invalid")      ? DataQuality::Invalid
                                      : sample.quality == QLatin1String("config_error") ? DataQuality::ConfigurationError
                                                                                      : DataQuality::Old;
                updateCurve(int(i), {{}, {}, {}, q, sample.detail});
            }
        }
    }));

    // Curve bindings participate in the same automatic read plan as the other Modbus consumers.
    QList<ModbusNeed> needs;
    for (const Curve &curve : m_curves) {
        if (curve.binding)
            if (const auto need = modbusNeed(*curve.binding))
                needs.append(*need);
    }
    context()->setCurveNeeds(this, needs);
    CommHub *hub = context()->hub();
    live(connect(hub, &CommHub::messageReceived, this, [this](const Message &message, const DataSource &source) {
        if (!context()->isActive()) {
            return;
        }
        for (size_t i = 0; i < m_curves.size(); ++i) {
            const auto &binding = m_curves[i].binding;
            if (!binding || !context()->acceptsMessage(*binding, message, source)) {
                continue;
            }
            // A malformed sample skips this curve only; the frame's other curves still update.
            receiveCurve(int(i), binding->extractFromParsed(message), source);
        }
    }));
    live(connect(context(), &RuntimeContext::modbusReadUnavailable, this,
        [this](const Link &link, const QString &endpoint, const ModbusBlock &block, int fallbackSlave) {
            for (size_t index = 0; index < m_curves.size(); ++index) {
                auto &curve = m_curves[index];
                const auto source = curve.source.sample().source;
                if (curve.binding && RuntimeContext::matchesModbusRead(*curve.binding, source, link, endpoint, block, fallbackSlave) &&
                    curve.source.markOld(source.stream))
                    updateCurve(int(index), curve.source.sample());
            }
        }));
    live(connect(hub, &CommHub::rawReceived, this, [this](const QByteArray &bytes, const DataSource &source) {
        if (!context()->isActive()) {
            return;
        }
        for (size_t i = 0; i < m_curves.size(); ++i) {
            auto &binding = m_curves[i].binding;
            if (!binding || !binding->usesRawData() || source.canText || !binding->route().accepts(source)) {
                continue;
            }
            for (const QVariant &value : binding->extractAllFromRaw(bytes, source.stream))
                receiveCurve(int(i), value, source);
        }
    }));
    live(connect(hub, &CommHub::canFrames, this, [this](CanLink *, const QList<CanFrame> &frames, bool sent, const DataSource &source) {
        if (!m_hasCanCurves || sent || !context()->isActive()) {
            return;
        }
        for (const CanFrame &frame : frames) {
            if (frame.isoTp && !frame.tpPackets)
                continue;
            for (size_t i = 0; i < m_curves.size(); ++i) {
                const auto &binding = m_curves[i].binding;
                if (!binding || binding->parseMode != ParseMode::CanSignal || !binding->route().accepts(source))
                    continue;
                receiveCurve(int(i), binding->extractFromCan(frame), source);
            }
        }
    }));
    live(connect(hub, &CommHub::streamClosed, this, [this](const DataSource &source) {
        for (size_t i = 0; i < m_curves.size(); ++i) {
            auto &curve = m_curves[i];
            if (curve.binding)
                curve.binding->resetStream(source.stream);
            if (curve.source.close(source.stream))
                updateCurve(int(i), curve.source.sample());
        }
    }));
    live(connect(context(), &RuntimeContext::activeChanged, this, [this](bool active) {
        if (active)
            return;
        for (auto &curve : m_curves) {
            curve.source = {};
            if (curve.binding)
                curve.binding->resetStream();
        }
    }));
}

void RealtimeChartWidget::onDetached()
{
    context()->setCurveNeeds(this, {});
    context()->setS7CurveNeeds(this, {});
    context()->setOpcUaCurveNeeds(this, {});
    context()->setSessionCurveNeeds(QStringLiteral("mc"), this, {});
    context()->setSessionCurveNeeds(QStringLiteral("scpi"), this, {});
    context()->setSessionCurveNeeds(QStringLiteral("plugin"), this, {});
    context()->setSessionCurveNeeds(QStringLiteral("ads"), this, {});
    for (const auto &history : m_histories) {
        history->clear();
    }
    clearXyTrajectories();
    refresh();
}

// ---------------------------------------------------------------------------
// DataTable
// ---------------------------------------------------------------------------

namespace {

class NumericSortTableItem : public QTableWidgetItem
{
  public:
    using QTableWidgetItem::QTableWidgetItem;

    bool operator<(const QTableWidgetItem &other) const override
    {
        const auto lhs = bindingFloat(text());
        const auto rhs = bindingFloat(other.text());
        const bool lhsNum = lhs.has_value() && std::isfinite(*lhs);
        const bool rhsNum = rhs.has_value() && std::isfinite(*rhs);
        if (lhsNum != rhsNum)
            return lhsNum;
        if (lhsNum && *lhs != *rhs)
            return *lhs < *rhs;
        const int cmp = QString::compare(text(), other.text(), Qt::CaseInsensitive);
        if (cmp != 0)
            return cmp < 0;
        return text() < other.text();
    }
};

QString sanitizeTsvCell(QString cell)
{
    cell.replace(QLatin1String("\r\n"), QStringLiteral(" "));
    cell.replace(QLatin1Char('\t'), QLatin1Char(' '));
    cell.replace(QLatin1Char('\r'), QLatin1Char(' '));
    cell.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return cell;
}

} // namespace

DataTableWidget::DataTableWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(2);

    m_toolbar = new QWidget(this);
    auto *bar = new QHBoxLayout(m_toolbar);
    bar->setContentsMargins(2, 0, 2, 0);
    bar->setSpacing(4);
    m_jumpLatest = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Down), tr("回到最新"), m_toolbar);
    m_jumpLatest->setObjectName(QStringLiteral("tableJumpLatest"));
    m_jumpLatest->setFixedHeight(26);
    m_jumpLatest->hide();
    bar->addWidget(m_jumpLatest);

    m_searchEdit = new FluentQt::LineEdit(m_toolbar);
    m_searchEdit->setObjectName(QStringLiteral("tableSearchEdit"));
    m_searchEdit->setPlaceholderText(tr("搜索…"));
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setFixedHeight(26);
    m_searchEdit->setMaximumWidth(190);
    bar->addWidget(m_searchEdit);

    m_searchCount = new FluentQt::CaptionLabel(m_toolbar);
    m_searchCount->setObjectName(QStringLiteral("tableSearchCount"));
    m_searchCount->hide();
    bar->addWidget(m_searchCount);

    bar->addStretch(1);

    m_freezeBtn = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Pin), m_toolbar);
    m_freezeBtn->setObjectName(QStringLiteral("tableFreezeFirstCol"));
    m_freezeBtn->setCheckable(true);
    m_freezeBtn->setFixedSize(26, 26);
    fluentToolTip(m_freezeBtn, tr("冻结首列"));
    bar->addWidget(m_freezeBtn);

    m_pause = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Pause), m_toolbar);
    m_pause->setObjectName(QStringLiteral("tablePause"));
    m_pause->setCheckable(true);
    m_pause->setFixedSize(26, 26);
    fluentToolTip(m_pause, tr("暂停刷新"));
    auto *clearBtn = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Delete), m_toolbar);
    clearBtn->setObjectName(QStringLiteral("tableClear"));
    clearBtn->setFixedSize(26, 26);
    fluentToolTip(clearBtn, tr("清空表格"));
    auto *exportBtn = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Save), m_toolbar);
    exportBtn->setObjectName(QStringLiteral("tableExport"));
    exportBtn->setFixedSize(26, 26);
    fluentToolTip(exportBtn, tr("导出表格 (CSV)"));
    bar->addWidget(m_pause);
    bar->addWidget(clearBtn);
    bar->addWidget(exportBtn);
    m_toolbar->hide();
    layout->addWidget(m_toolbar);

    m_table = new FluentQt::TableWidget(this);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectItems);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_table->setSortingEnabled(false);
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    enableTableWordWrap(m_table, 34, TableWrapScope::VisibleRows);
    enableHorizontalWheelScroll(m_table);

    auto *copyShortcut = new QShortcut(QKeySequence::Copy, m_table);
    copyShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(copyShortcut, &QShortcut::activated, this, [this] { copySelectionToClipboard(false); });
    connect(m_table, &QWidget::customContextMenuRequested, this,
            [this](const QPoint &pos) { showContextMenu(m_table, pos); });

    m_frozenView = new QTableView(m_table);
    m_frozenView->setObjectName(QStringLiteral("tableFrozenColumn"));
    m_frozenView->setModel(m_table->model());
    m_frozenView->setSelectionModel(m_table->selectionModel());
    m_frozenView->setFocusPolicy(Qt::NoFocus);
    m_frozenView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_frozenView->setFrameShape(QFrame::NoFrame);
    m_frozenView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_frozenView->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_frozenView->setAutoFillBackground(true);
    m_frozenView->setShowGrid(m_table->showGrid());
    m_frozenView->setAlternatingRowColors(m_table->alternatingRowColors());
    m_frozenView->setSelectionMode(m_table->selectionMode());
    m_frozenView->setSelectionBehavior(m_table->selectionBehavior());
    installWrappingTableDelegate(m_frozenView);
    m_frozenView->setVerticalScrollMode(m_table->verticalScrollMode());
    m_frozenView->verticalHeader()->setMinimumSectionSize(34);
    m_frozenView->verticalHeader()->setDefaultSectionSize(34);
    m_frozenView->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_frozenView->verticalHeader()->hide();
    m_frozenView->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_frozenView->horizontalHeader()->setSectionsClickable(true);
    m_frozenView->horizontalHeader()->setSortIndicatorShown(false);
    m_frozenView->horizontalHeader()->setHighlightSections(false);
    m_frozenView->setStyleSheet(QStringLiteral(
        "QTableView { border: none; border-right: 1px solid palette(mid); background-color: palette(base); }"));
    m_frozenView->setContextMenuPolicy(Qt::CustomContextMenu);
    m_frozenView->hide();
    m_table->viewport()->stackUnder(m_frozenView);
    connect(m_frozenView, &QWidget::customContextMenuRequested, this,
            [this](const QPoint &pos) { showContextMenu(m_frozenView, pos); });
    connect(m_frozenView->horizontalHeader(), &QHeaderView::sectionClicked, this, [this](int col) {
        if (col == 0)
            sortByColumn(0);
    });

    m_table->installEventFilter(this);
    if (m_table->viewport())
        m_table->viewport()->installEventFilter(this);
    if (m_frozenView->viewport())
        m_frozenView->viewport()->installEventFilter(this);

    // Wrapped rows can grow after scrollToBottom(). Follow that range change only while following the tail.
    auto *scroll = m_table->verticalScrollBar();
    connect(scroll, &QScrollBar::rangeChanged, this, [this, scroll](int, int maximum) {
        if (!m_table || !logging() || !m_followTail || m_reviewing)
            return;
        const QScopedValueRollback<bool> guard(m_updatingScroll, true);
        scroll->setValue(maximum);
        syncSmoothScroll();
    });
    connect(scroll, &QScrollBar::valueChanged, this, [this, scroll](int value) {
        if (m_frozenView && m_frozenView->verticalScrollBar() && !m_syncingFrozenScroll) {
            const QScopedValueRollback<bool> syncGuard(m_syncingFrozenScroll, true);
            m_frozenView->verticalScrollBar()->setValue(value);
        }
        if (!m_table || m_updatingScroll || !logging() || scroll->maximum() <= 0)
            return;
        const bool atBottom = value >= scroll->maximum();
        if (!atBottom && m_followTail) {
            m_followTail = false;
            updateJumpLatestButton();
        } else if (atBottom && !m_followTail && m_sortColumn < 0) {
            returnToLatest();
        }
    });
    connect(m_frozenView->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (m_syncingFrozenScroll || !m_table || !m_table->verticalScrollBar())
            return;
        const QScopedValueRollback<bool> syncGuard(m_syncingFrozenScroll, true);
        m_table->verticalScrollBar()->setValue(value);
        syncSmoothScroll();
    });

    auto *hHeader = m_table->horizontalHeader();
    hHeader->setSectionsClickable(true);
    hHeader->setSortIndicatorShown(false);
    connect(hHeader, &QHeaderView::sectionClicked, this, &DataTableWidget::sortByColumn);
    connect(hHeader, &QHeaderView::sectionResized, this, [this](int logicalIndex, int oldSize, int newSize) {
        if (logicalIndex == 0 && m_frozenView) {
            m_frozenView->setColumnWidth(0, newSize);
            updateFrozenGeometry();
        }
        if (!m_restoringColumns && isLive() && oldSize != newSize && m_columnSaveTimer) {
            const bool autoStretchedLast =
                m_table->columnCount() > 1 && logicalIndex + 1 >= m_table->columnCount() &&
                m_table->horizontalHeader()->stretchLastSection();
            if (!autoStretchedLast)
                m_columnSaveTimer->start();
        }
    });
    connect(hHeader, &QHeaderView::geometriesChanged, this, &DataTableWidget::updateFrozenGeometry);
    connect(hHeader, &QHeaderView::sectionCountChanged, this, [this](int, int) { updateFrozenGeometry(); });

    auto *vHeader = m_table->verticalHeader();
    connect(vHeader, &QHeaderView::sectionResized, this, [this](int logicalIndex, int, int newSize) {
        if (m_frozenView && m_frozenView->verticalHeader())
            m_frozenView->verticalHeader()->resizeSection(logicalIndex, newSize);
    });
    connect(vHeader, &QHeaderView::geometriesChanged, this, &DataTableWidget::updateFrozenGeometry);

    layout->addWidget(m_table, 1);
    m_recordHint = new FluentQt::BodyLabel(tr("请在设计器配置逐行记录的源字段和列标题"), this);
    m_recordHint->setAlignment(Qt::AlignCenter);
    m_recordHint->setWordWrap(true);
    layout->addWidget(m_recordHint, 1);
    m_recordTimer = new QTimer(this);
    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(40);
    connect(m_refreshTimer, &QTimer::timeout, this, &DataTableWidget::flushPending);

    m_searchTimer = new QTimer(this);
    m_searchTimer->setSingleShot(true);
    m_searchTimer->setInterval(150);
    connect(m_searchTimer, &QTimer::timeout, this, &DataTableWidget::applySearchFilter);
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this] {
        if (m_searchTimer)
            m_searchTimer->start();
    });

    m_columnSaveTimer = new QTimer(this);
    m_columnSaveTimer->setSingleShot(true);
    m_columnSaveTimer->setInterval(200);
    connect(m_columnSaveTimer, &QTimer::timeout, this, &DataTableWidget::saveColumnWidths);

    connect(m_freezeBtn, &QToolButton::toggled, this, &DataTableWidget::setFirstColumnFrozen);
    connect(m_jumpLatest, &QPushButton::clicked, this, &DataTableWidget::returnToLatest);
    connect(m_pause, &QToolButton::toggled, this, [this](bool paused) {
        m_paused = paused;
        if (paused)
            flushPending();
        m_pause->setIcon(FluentQt::icon(paused ? FluentQt::FluentIcon::Play : FluentQt::FluentIcon::Pause));
        m_pause->setToolTip(paused ? tr("恢复刷新") : tr("暂停刷新"));
    });
    connect(clearBtn, &QToolButton::clicked, this, [this] {
        discardPending();
        m_liveRecords.clear();
        m_reviewing = false;
        m_followTail = true;
        m_unseenRecords = 0;
        clearSortIndicator();
        {
            const QScopedValueRollback<bool> guard(m_updatingScroll, true);
            m_table->setRowCount(0);
        }
        m_visibleMatches = 0;
        updateSearchCount();
        updateJumpLatestButton();
    });
    connect(exportBtn, &QToolButton::clicked, this, &DataTableWidget::exportCsv);
}

DataTableWidget::~DataTableWidget()
{
    if (m_recordTimer)
        m_recordTimer->stop();
    if (m_refreshTimer)
        m_refreshTimer->stop();
    if (m_searchTimer)
        m_searchTimer->stop();
    if (m_columnSaveTimer)
        m_columnSaveTimer->stop();
    if (m_table) {
        if (auto *vBar = m_table->verticalScrollBar())
            vBar->disconnect(this);
        if (auto *hHeader = m_table->horizontalHeader())
            hHeader->disconnect(this);
        if (auto *vHeader = m_table->verticalHeader())
            vHeader->disconnect(this);
    }
    if (m_frozenView) {
        if (auto *vBar = m_frozenView->verticalScrollBar())
            vBar->disconnect(this);
        if (auto *hHeader = m_frozenView->horizontalHeader())
            hHeader->disconnect(this);
    }
}

bool DataTableWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (m_frozenView && watched == m_frozenView->viewport() && event->type() == QEvent::MouseButtonPress) {
        if (m_table)
            m_table->setFocus(Qt::MouseFocusReason);
    } else if (m_table && (watched == m_table || watched == m_table->viewport())) {
        switch (event->type()) {
        case QEvent::Resize:
        case QEvent::Show:
        case QEvent::Hide:
        case QEvent::LayoutRequest:
        case QEvent::StyleChange:
        case QEvent::FontChange:
            updateFrozenGeometry();
            break;
        default:
            break;
        }
    }
    return HmiWidget::eventFilter(watched, event);
}

QString DataTableWidget::selectedTsv(bool includeHeaders) const
{
    if (!m_table || !m_table->selectionModel())
        return {};
    const QModelIndexList rawIndexes = m_table->selectionModel()->selectedIndexes();
    QSet<QPair<int, int>> selectedCells;
    QSet<int> rowSet;
    QSet<int> colSet;
    for (const QModelIndex &idx : rawIndexes) {
        if (!idx.isValid() || m_table->isRowHidden(idx.row()) || m_table->isColumnHidden(idx.column()))
            continue;
        selectedCells.insert({idx.row(), idx.column()});
        rowSet.insert(idx.row());
        colSet.insert(idx.column());
    }
    if (selectedCells.isEmpty())
        return {};
    QList<int> rows = rowSet.values();
    QList<int> cols = colSet.values();
    std::sort(rows.begin(), rows.end());
    std::sort(cols.begin(), cols.end());

    QStringList lines;
    lines.reserve(rows.size() + (includeHeaders ? 1 : 0));
    if (includeHeaders) {
        QStringList headerCells;
        headerCells.reserve(cols.size());
        for (int col : cols) {
            const auto *hItem = m_table->horizontalHeaderItem(col);
            headerCells.append(sanitizeTsvCell(hItem ? hItem->text() : QString()));
        }
        lines.append(headerCells.join(QLatin1Char('\t')));
    }
    for (int row : rows) {
        QStringList cells;
        cells.reserve(cols.size());
        for (int col : cols) {
            if (selectedCells.contains({row, col})) {
                const auto *item = m_table->item(row, col);
                cells.append(sanitizeTsvCell(item ? item->text() : QString()));
            } else {
                cells.append(QString());
            }
        }
        lines.append(cells.join(QLatin1Char('\t')));
    }
    return lines.join(QLatin1Char('\n'));
}

void DataTableWidget::copySelectionToClipboard(bool includeHeaders) const
{
    const QString tsv = selectedTsv(includeHeaders);
    if (!tsv.isEmpty()) {
        if (QClipboard *clipboard = QApplication::clipboard())
            clipboard->setText(tsv);
    }
}

void DataTableWidget::setSearchText(const QString &query)
{
    if (m_searchEdit && m_searchEdit->text() != query)
        m_searchEdit->setText(query);
    if (m_searchTimer)
        m_searchTimer->stop();
    applySearchFilter();
}

QString DataTableWidget::searchText() const
{
    return m_searchEdit ? m_searchEdit->text() : QString();
}

int DataTableWidget::visibleMatchCount() const
{
    if (!m_table)
        return 0;
    int visible = 0;
    const int rows = m_table->rowCount();
    for (int r = 0; r < rows; ++r) {
        if (!m_table->isRowHidden(r))
            ++visible;
    }
    return visible;
}

void DataTableWidget::applyFirstColumnFrozen(bool frozen)
{
    m_freezeFirstColumn = frozen;
    if (m_freezeBtn) {
        const QSignalBlocker blocker(m_freezeBtn);
        m_freezeBtn->setChecked(frozen);
    }
    if (frozen)
        syncFrozenRows();
    updateFrozenGeometry();
}

void DataTableWidget::setFirstColumnFrozen(bool frozen)
{
    const bool changed = (m_freezeFirstColumn != frozen);
    applyFirstColumnFrozen(frozen);
    if (changed && isLive())
        saveViewPreference(QStringLiteral("freezeFirstColumn"), m_freezeFirstColumn);
}

void DataTableWidget::resetColumnWidths()
{
    if (m_columnSaveTimer)
        m_columnSaveTimer->stop();
    if (isLive())
        saveViewPreference(columnWidthsKey(), QString());
    applyDefaultColumnWidths();
}

void DataTableWidget::showContextMenu(QTableView *view, const QPoint &pos)
{
    if (!m_table || !view)
        return;
    auto *menu = new FluentQt::CheckableMenu(this);
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);

    const bool hasSelection = !selectedTsv(false).isEmpty();
    auto *copySelected = menu->addAction(tr("复制所选"));
    copySelected->setEnabled(hasSelection);
    connect(copySelected, &QAction::triggered, this, [this] { copySelectionToClipboard(false); });

    auto *copyWithHeaders = menu->addAction(tr("复制所选（含表头）"));
    copyWithHeaders->setEnabled(hasSelection);
    connect(copyWithHeaders, &QAction::triggered, this, [this] { copySelectionToClipboard(true); });

    QString cellText;
    bool hasCell = false;
    if (const auto *current = m_table->currentItem();
        current && m_table->currentRow() >= 0 && !m_table->isRowHidden(m_table->currentRow())) {
        cellText = current->text();
        hasCell = true;
    } else {
        const QModelIndex idx = view->indexAt(view->viewport()->mapFrom(view, pos));
        if (idx.isValid() && !m_table->isRowHidden(idx.row())) {
            cellText = idx.data(Qt::DisplayRole).toString();
            hasCell = true;
        }
    }
    auto *copyCell = menu->addAction(tr("复制当前单元格"));
    copyCell->setEnabled(hasCell);
    connect(copyCell, &QAction::triggered, this, [cellText] {
        if (QClipboard *clipboard = QApplication::clipboard())
            clipboard->setText(cellText);
    });

    auto *selectAll = menu->addAction(tr("全选"));
    selectAll->setEnabled(visibleMatchCount() > 0 && m_table->columnCount() > 0);
    connect(selectAll, &QAction::triggered, this, [this] {
        if (m_table)
            m_table->selectAll();
    });

    menu->addSeparator();

    auto *freezeAction = menu->addCheckableAction(tr("冻结首列"), m_freezeFirstColumn);
    connect(freezeAction, &QAction::triggered, this, [this](bool checked) { setFirstColumnFrozen(checked); });

    auto *resetWidths = menu->addAction(tr("重置列宽"));
    resetWidths->setEnabled(m_table->columnCount() > 0);
    connect(resetWidths, &QAction::triggered, this, &DataTableWidget::resetColumnWidths);

    menu->exec(view->mapToGlobal(pos), true);
}

bool DataTableWidget::rowMatchesSearch(int row, const QString &needle) const
{
    if (needle.isEmpty())
        return true;
    const int cols = m_table->columnCount();
    for (int c = 0; c < cols; ++c) {
        const auto *item = m_table->item(row, c);
        if (item && item->text().contains(needle, Qt::CaseInsensitive))
            return true;
    }
    return false;
}

void DataTableWidget::applySearchFilter()
{
    if (!m_table)
        return;
    const QString needle = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
    const int total = m_table->rowCount();
    int visible = 0;
    for (int r = 0; r < total; ++r) {
        const bool matched = rowMatchesSearch(r, needle);
        if (m_table->isRowHidden(r) == matched)
            m_table->setRowHidden(r, !matched);
        if (m_frozenView && m_frozenView->isRowHidden(r) == matched)
            m_frozenView->setRowHidden(r, !matched);
        if (matched)
            ++visible;
    }
    m_visibleMatches = visible;
    updateSearchCount();
}

void DataTableWidget::updateSearchCount()
{
    if (!m_searchCount || !m_table)
        return;
    const QString needle = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
    if (needle.isEmpty()) {
        m_searchCount->hide();
        m_searchCount->clear();
        return;
    }
    m_searchCount->setText(QStringLiteral("%1 / %2").arg(m_visibleMatches).arg(m_table->rowCount()));
    m_searchCount->show();
}

void DataTableWidget::updateFrozenGeometry()
{
    if (!m_table || !m_frozenView)
        return;
    const int cols = m_table->columnCount();
    if (!m_freezeFirstColumn || cols <= 1 || !m_table->isVisible()) {
        m_frozenView->hide();
        return;
    }
    for (int c = 1; c < cols; ++c)
        m_frozenView->setColumnHidden(c, true);
    m_frozenView->setColumnHidden(0, false);

    const int col0Width = m_table->columnWidth(0);
    if (col0Width <= 0) {
        m_frozenView->hide();
        return;
    }
    m_frozenView->setColumnWidth(0, col0Width);
    const int headerH = m_table->horizontalHeader()->isVisible() ? m_table->horizontalHeader()->height() : 0;
    m_frozenView->horizontalHeader()->setFixedHeight(headerH);

    const int frame = m_table->frameWidth();
    const int x = (m_table->verticalHeader()->isVisible() ? m_table->verticalHeader()->width() : 0) + frame;
    const int y = frame;
    const int vpW = m_table->viewport()->width();
    const int w = vpW > 0 ? std::min(col0Width, vpW) : col0Width;
    const int h = m_table->viewport()->height() + headerH;
    m_frozenView->setGeometry(x, y, w, h);
    m_frozenView->show();
    m_frozenView->raise();
    if (m_frozenView->verticalScrollBar() && m_table->verticalScrollBar()) {
        const QScopedValueRollback<bool> syncGuard(m_syncingFrozenScroll, true);
        m_frozenView->verticalScrollBar()->setValue(m_table->verticalScrollBar()->value());
    }
}

void DataTableWidget::syncFrozenRows()
{
    if (!m_table || !m_frozenView)
        return;
    const int rows = m_table->rowCount();
    auto *srcV = m_table->verticalHeader();
    auto *dstV = m_frozenView->verticalHeader();
    for (int r = 0; r < rows; ++r) {
        const bool hidden = m_table->isRowHidden(r);
        if (m_frozenView->isRowHidden(r) != hidden)
            m_frozenView->setRowHidden(r, hidden);
        if (srcV && dstV) {
            const int h = srcV->sectionSize(r);
            if (dstV->sectionSize(r) != h)
                dstV->resizeSection(r, h);
        }
    }
    if (m_frozenView->verticalScrollBar() && m_table->verticalScrollBar()) {
        const QScopedValueRollback<bool> syncGuard(m_syncingFrozenScroll, true);
        m_frozenView->verticalScrollBar()->setValue(m_table->verticalScrollBar()->value());
    }
}

QString DataTableWidget::columnWidthsKey() const
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    static constexpr char kNul = '\0';
    static constexpr char kSep = '\x1f';
    hash.addData(logging() ? QByteArrayView("log", 3) : QByteArrayView("frame", 5));
    hash.addData(QByteArrayView(&kNul, 1));
    for (const QString &field : m_recordFields) {
        hash.addData(field.toUtf8());
        hash.addData(QByteArrayView(&kSep, 1));
    }
    hash.addData(QByteArrayView(&kNul, 1));
    if (m_table) {
        for (int c = 0; c < m_table->columnCount(); ++c) {
            const auto *item = m_table->horizontalHeaderItem(c);
            hash.addData((item ? item->text() : QString()).toUtf8());
            hash.addData(QByteArrayView(&kSep, 1));
        }
    }
    return QStringLiteral("columnWidths/") + QString::fromLatin1(hash.result().toHex().left(16));
}

void DataTableWidget::applyDefaultColumnWidths()
{
    if (!m_table)
        return;
    QHeaderView *header = m_table->horizontalHeader();
    const int cols = m_table->columnCount();
    if (!header || cols <= 0)
        return;
    const QScopedValueRollback<bool> guard(m_restoringColumns, true);
    header->setMinimumSectionSize(56);
    header->setSectionResizeMode(QHeaderView::Interactive);
    header->setStretchLastSection(false);
    if (logging()) {
        for (int c = 0; c < cols; ++c) {
            const bool isTime = m_recordFields.value(c) == kTimeField;
            header->resizeSection(c, isTime ? 124 : 136);
        }
    } else {
        header->resizeSection(0, 170);
        if (cols > 1)
            header->resizeSection(1, 170);
    }
    header->setStretchLastSection(true);
    if (m_frozenView)
        m_frozenView->setColumnWidth(0, m_table->columnWidth(0));
    updateFrozenGeometry();
}

void DataTableWidget::restoreColumnWidths()
{
    if (!m_table || !isLive())
        return;
    QHeaderView *header = m_table->horizontalHeader();
    const int cols = m_table->columnCount();
    if (!header || cols <= 0)
        return;
    const QString saved = viewPreference(columnWidthsKey(), QString()).toString().trimmed();
    if (saved.isEmpty())
        return;
    const QStringList parts = saved.split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (parts.size() != cols)
        return;
    QList<int> widths;
    widths.reserve(cols);
    const int minSize = std::max(1, header->minimumSectionSize());
    for (const QString &part : parts) {
        bool ok = false;
        const int width = part.trimmed().toInt(&ok);
        if (!ok || width < minSize)
            return;
        widths.append(width);
    }
    const QScopedValueRollback<bool> guard(m_restoringColumns, true);
    for (int c = 0; c < cols; ++c)
        header->resizeSection(c, widths.at(c));
    if (m_frozenView)
        m_frozenView->setColumnWidth(0, m_table->columnWidth(0));
    updateFrozenGeometry();
}

void DataTableWidget::saveColumnWidths()
{
    if (!m_table || !isLive())
        return;
    const QHeaderView *header = m_table->horizontalHeader();
    const int cols = m_table->columnCount();
    if (!header || cols <= 0)
        return;
    QStringList parts;
    parts.reserve(cols);
    const int minSize = std::max(1, header->minimumSectionSize());
    for (int c = 0; c < cols; ++c)
        parts.append(QString::number(std::max(minSize, header->sectionSize(c))));
    saveViewPreference(columnWidthsKey(), parts.join(QLatin1Char(',')));
}

void DataTableWidget::clearSortIndicator()
{
    m_sortColumn = -1;
    m_sortOrder = Qt::AscendingOrder;
    if (m_table && m_table->horizontalHeader())
        m_table->horizontalHeader()->setSortIndicatorShown(false);
    if (m_frozenView && m_frozenView->horizontalHeader())
        m_frozenView->horizontalHeader()->setSortIndicatorShown(false);
}

void DataTableWidget::sortByColumn(int column)
{
    if (!m_table || column < 0 || column >= m_table->columnCount())
        return;
    if (m_sortColumn == column) {
        m_sortOrder = (m_sortOrder == Qt::AscendingOrder) ? Qt::DescendingOrder : Qt::AscendingOrder;
    } else {
        m_sortColumn = column;
        m_sortOrder = Qt::AscendingOrder;
    }
    if (auto *header = m_table->horizontalHeader()) {
        header->setSortIndicator(m_sortColumn, m_sortOrder);
        header->setSortIndicatorShown(true);
    }
    if (m_frozenView && m_frozenView->horizontalHeader()) {
        if (m_sortColumn == 0) {
            m_frozenView->horizontalHeader()->setSortIndicator(0, m_sortOrder);
            m_frozenView->horizontalHeader()->setSortIndicatorShown(true);
        } else {
            m_frozenView->horizontalHeader()->setSortIndicatorShown(false);
        }
    }
    if (logging()) {
        flushPending();
        if (!m_reviewing) {
            snapshotLiveRecords();
            m_reviewing = true;
            m_followTail = false;
            updateJumpLatestButton();
        }
    }
    {
        const QScopedValueRollback<bool> guard(m_updatingScroll, true);
        m_table->sortItems(m_sortColumn, m_sortOrder);
    }
    applySearchFilter();
    syncFrozenRows();
}

bool DataTableWidget::logging() const
{
    return text("recordMode") == QStringLiteral("逐行记录"); // i18n: value
}

bool DataTableWidget::loggingPoints() const
{
    return logging() && text("recordSource") == QLatin1String("points");
}

void DataTableWidget::apply()
{
    if (m_columnSaveTimer)
        m_columnSaveTimer->stop();
    discardPending();
    m_liveRecords.clear();
    m_reviewing = false;
    m_followTail = true;
    m_unseenRecords = 0;
    clearSortIndicator();
    m_maxRows = std::clamp(integer("maxRows"), 10, 50000);
    m_recordFields.clear();
    QStringList headers;
    const bool records = logging();
    if (records) {
        for (const QJsonValue &entry : prop("recordColumns").toArray()) {
            const QJsonObject column = entry.toObject();
            const QString field = column.value(QStringLiteral("field")).toString().trimmed();
            if (field.isEmpty())
                continue;
            m_recordFields.append(field);
            const QString label = column.value(QStringLiteral("label")).toString().trimmed();
            headers.append(label.isEmpty() ? (field == kTimeField ? tr("时间") : field) : label);
        }
    } else {
        headers = {tr("字段"), tr("值")};
    }
    const bool hasSourceField = std::any_of(m_recordFields.cbegin(), m_recordFields.cend(),
                                            [](const QString &field) { return field != kTimeField; });
    m_table->setVisible(!records || hasSourceField);
    m_recordHint->setVisible(records && !hasSourceField);
    {
        const QScopedValueRollback<bool> guard(m_restoringColumns, true);
        m_table->setRowCount(0);
        m_table->setColumnCount(int(headers.size()));
        m_table->setHorizontalHeaderLabels(headers);
        m_table->verticalHeader()->setVisible(!records);
    }
    applyDefaultColumnWidths();
    if (isLive())
        restoreColumnWidths();
    m_visibleMatches = 0;
    updateSearchCount();
    updateFrozenGeometry();
    updateJumpLatestButton();
}

void DataTableWidget::onAttached()
{
    m_paused = false;
    m_liveRecords.clear();
    m_reviewing = false;
    m_followTail = true;
    m_unseenRecords = 0;
    clearSortIndicator();
    if (m_pause)
        m_pause->setChecked(false);
    applyFirstColumnFrozen(viewPreference(QStringLiteral("freezeFirstColumn"), false).toBool());
    restoreColumnWidths();
    m_visibleMatches = visibleMatchCount();
    updateSearchCount();
    updateJumpLatestButton();
    if (m_toolbar)
        m_toolbar->setVisible(true);
    if (loggingPoints()) {
        auto *data = context()->projectData();
        const int interval = integer("recordIntervalMs");
        if (interval > 0) {
            live(connect(m_recordTimer, &QTimer::timeout, this, [this, data] {
                if (context()->isActive())
                    appendRecord(data->values());
            }));
            m_recordTimer->start(interval);
        } else {
            const QString trigger = text("recordTriggerPoint");
            live(connect(data, &ProjectData::valuesChanged, this, [this, data, trigger](const Message &changes) {
                const bool updated = trigger.isEmpty()
                    ? std::any_of(m_recordFields.cbegin(), m_recordFields.cend(),
                                  [&changes](const QString &field) { return changes.value(field).isValid(); })
                    : changes.value(trigger).isValid();
                if (updated && context()->isActive())
                    appendRecord(data->values());
            }));
        }
        return;
    }
    live(connect(context()->hub(), &CommHub::messageReceived, this, &DataTableWidget::onMessage));
}

void DataTableWidget::onDetached()
{
    if (m_columnSaveTimer && m_columnSaveTimer->isActive()) {
        m_columnSaveTimer->stop();
        saveColumnWidths();
    }
    if (m_searchTimer)
        m_searchTimer->stop();
    m_recordTimer->stop();
    discardPending();
    m_liveRecords.clear();
    m_reviewing = false;
    m_followTail = true;
    m_unseenRecords = 0;
    clearSortIndicator();
    updateJumpLatestButton();
    if (m_toolbar)
        m_toolbar->hide();
}

void DataTableWidget::exportCsv()
{
    QString path = QFileDialog::getSaveFileName(visibleWindow(this), tr("导出表格 (CSV)"), QStringLiteral("table.csv"),
                                                tr("CSV文件 (*.csv)"));
    if (path.isEmpty())
        return;
    if (!path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive))
        path += QStringLiteral(".csv");
    QString error;
    if (!saveCsv(path, &error) && context())
        context()->notify(tr("保存失败"), error, NotifyType::Error);
}

bool DataTableWidget::saveCsv(const QString &path, QString *error)
{
    flushPending();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    const auto escape = [](QString cell) {
        if (cell.contains(QLatin1Char(',')) || cell.contains(QLatin1Char('"')) ||
            cell.contains(QLatin1Char('\n')) || cell.contains(QLatin1Char('\r'))) {
            cell.replace(QLatin1Char('"'), QStringLiteral("\"\""));
            return QLatin1Char('"') + cell + QLatin1Char('"');
        }
        return cell;
    };
    file.write("\xEF\xBB\xBF");
    QStringList headers;
    for (int c = 0; c < m_table->columnCount(); ++c) {
        const auto *item = m_table->horizontalHeaderItem(c);
        headers.append(escape(item ? item->text() : QString()));
    }
    file.write(headers.join(QLatin1Char(',')).toUtf8() + "\r\n");
    if (m_reviewing) {
        for (const auto &record : m_liveRecords) {
            QStringList cells;
            cells.reserve(m_table->columnCount());
            for (int c = 0; c < m_table->columnCount(); ++c)
                cells.append(escape(record.value(c)));
            file.write(cells.join(QLatin1Char(',')).toUtf8() + "\r\n");
        }
    } else {
        for (int r = 0; r < m_table->rowCount(); ++r) {
            QStringList cells;
            for (int c = 0; c < m_table->columnCount(); ++c) {
                const auto *item = m_table->item(r, c);
                cells.append(escape(item ? item->text() : QString()));
            }
            file.write(cells.join(QLatin1Char(',')).toUtf8() + "\r\n");
        }
    }
    if (!file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

QString DataTableWidget::recordTime()
{
    // Resolve the local time zone once per second, retaining the arrival millisecond of each row.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_recordSecond != now / 1000) {
        m_recordSecond = now / 1000;
        m_localSecond = QDateTime::fromSecsSinceEpoch(m_recordSecond).time();
    }
    return m_localSecond.addMSecs(int(now % 1000)).toString(QStringLiteral("HH:mm:ss.zzz"));
}

void DataTableWidget::appendRecord(const Message &values)
{
    if (m_paused || m_recordFields.isEmpty() || !m_recordHint->isHidden())
        return;
    // Snapshot the selected values and time at receipt, even when several triggers share a repaint.
    QStringList row;
    row.reserve(m_recordFields.size());
    QString stamp;
    for (const QString &field : std::as_const(m_recordFields)) {
        if (field == kTimeField) {
            if (stamp.isEmpty())
                stamp = recordTime();
            row.append(stamp);
        } else {
            const auto value = values.value(field);
            row.append(value.isValid() ? displayString(value) : QString());
        }
    }
    if (m_pendingRecords.size() == m_maxRows)
        m_pendingRecords.removeFirst();
    m_pendingRecords.append(std::move(row));
    scheduleRefresh();
}

void DataTableWidget::scheduleRefresh()
{
    // Restarting the timer for every message would starve the display on a continuous stream.
    if (!m_refreshTimer->isActive())
        m_refreshTimer->start();
}

void DataTableWidget::discardPending()
{
    m_refreshTimer->stop();
    m_pendingFrame.reset();
    m_pendingRecords.clear();
}

void DataTableWidget::syncSmoothScroll()
{
    if (auto *smooth = m_table->findChild<FluentQt::SmoothScrollDelegate *>(Qt::FindDirectChildrenOnly);
        smooth && smooth->verticalScrollBar()) {
        smooth->verticalScrollBar()->resetValue(m_table->verticalScrollBar()->value());
    }
}

void DataTableWidget::updateJumpLatestButton()
{
    if (!m_jumpLatest)
        return;
    const bool show = logging() && !m_followTail;
    m_jumpLatest->setVisible(show);
    if (!show)
        return;
    m_jumpLatest->setText(m_unseenRecords > 0 ? tr("回到最新 (+%1)").arg(m_unseenRecords) : tr("回到最新"));
}

int DataTableWidget::topVisibleRow(int *pixelOffset) const
{
    const int row = m_table->rowAt(0);
    if (row < 0) {
        if (pixelOffset)
            *pixelOffset = 0;
        return -1;
    }
    if (pixelOffset) {
        *pixelOffset = m_table->verticalScrollMode() == QAbstractItemView::ScrollPerPixel
                           ? -m_table->visualRect(m_table->model()->index(row, 0)).top()
                           : 0;
    }
    return row;
}

void DataTableWidget::restoreTopVisibleRow(int row, int pixelOffset)
{
    if (row < 0 || row >= m_table->rowCount())
        return;
    m_table->scrollTo(m_table->model()->index(row, 0), QAbstractItemView::PositionAtTop);
    if (pixelOffset > 0 && m_table->verticalScrollMode() == QAbstractItemView::ScrollPerPixel) {
        auto *scroll = m_table->verticalScrollBar();
        scroll->setValue(scroll->value() + std::min(pixelOffset, std::max(0, m_table->rowHeight(row) - 1)));
    }
    syncSmoothScroll();
}

void DataTableWidget::snapshotLiveRecords()
{
    m_liveRecords.clear();
    const int existingRows = m_table->rowCount();
    const int columns = m_table->columnCount();
    for (int r = 0; r < existingRows; ++r) {
        QStringList rowValues;
        rowValues.reserve(columns);
        for (int c = 0; c < columns; ++c) {
            const auto *item = m_table->item(r, c);
            rowValues.append(item ? item->text() : QString());
        }
        m_liveRecords.push_back(std::move(rowValues));
    }
}

void DataTableWidget::returnToLatest()
{
    m_refreshTimer->stop();
    clearSortIndicator();
    const auto pending = std::exchange(m_pendingRecords, {});
    if (m_reviewing) {
        for (const auto &record : pending) {
            if (m_liveRecords.size() == std::size_t(m_maxRows))
                m_liveRecords.pop_front();
            m_liveRecords.push_back(record);
        }
        const QScopedValueRollback<bool> guard(m_updatingScroll, true);
        m_table->setRowCount(int(m_liveRecords.size()));
        int row = 0;
        for (const auto &record : m_liveRecords) {
            for (int column = 0; column < record.size(); ++column) {
                if (auto *item = m_table->item(row, column)) {
                    if (item->text() != record.at(column))
                        item->setText(record.at(column));
                } else {
                    m_table->setItem(row, column, new NumericSortTableItem(record.at(column)));
                }
            }
            ++row;
        }
        m_liveRecords.clear();
        m_reviewing = false;
        m_followTail = true;
        m_unseenRecords = 0;
        applySearchFilter();
        syncFrozenRows();
        m_table->scrollToBottom();
        syncSmoothScroll();
        updateJumpLatestButton();
        return;
    }
    m_followTail = true;
    m_unseenRecords = 0;
    if (!pending.isEmpty()) {
        m_pendingRecords = pending;
        flushPending();
    } else {
        const QScopedValueRollback<bool> guard(m_updatingScroll, true);
        m_table->scrollToBottom();
        syncSmoothScroll();
    }
    updateJumpLatestButton();
}

void DataTableWidget::flushPending()
{
    m_refreshTimer->stop();
    if (m_pendingFrame) {
        const auto frame = std::exchange(m_pendingFrame, std::nullopt);
        showFrame(*frame);
    }
    if (m_pendingRecords.isEmpty())
        return;
    const auto records = std::exchange(m_pendingRecords, {});
    const int count = int(records.size());
    if (m_reviewing) {
        for (const auto &record : records) {
            if (m_liveRecords.size() == std::size_t(m_maxRows))
                m_liveRecords.pop_front();
            m_liveRecords.push_back(record);
        }
        m_unseenRecords += count;
        updateJumpLatestButton();
        return;
    }
    const QString needle = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
    const auto filterAppendedRows = [this, &needle](int startRow, int endRow) {
        if (!needle.isEmpty()) {
            for (int r = startRow; r < endRow; ++r) {
                const bool matched = rowMatchesSearch(r, needle);
                m_table->setRowHidden(r, !matched);
                if (m_frozenView)
                    m_frozenView->setRowHidden(r, !matched);
            }
            m_visibleMatches = visibleMatchCount();
            updateSearchCount();
        } else if (m_frozenView) {
            for (int r = startRow; r < endRow; ++r) {
                if (m_frozenView->isRowHidden(r))
                    m_frozenView->setRowHidden(r, false);
            }
        }
    };
    const int remove = std::max(0, m_table->rowCount() + count - m_maxRows);
    if (m_followTail) {
        const QScopedValueRollback<bool> guard(m_updatingScroll, true);
        if (remove > 0)
            m_table->model()->removeRows(0, remove);
        const int startRow = m_table->rowCount();
        int row = startRow;
        m_table->setRowCount(row + count);
        for (const auto &record : records) {
            for (int column = 0; column < record.size(); ++column)
                m_table->setItem(row, column, new NumericSortTableItem(record.at(column)));
            ++row;
        }
        filterAppendedRows(startRow, row);
        m_table->scrollToBottom();
        syncSmoothScroll();
        return;
    }

    int pixelOffset = 0;
    const int topRow = topVisibleRow(&pixelOffset);
    if (topRow >= 0 && remove > topRow) {
        // Freeze the visible review buffer so top-row eviction never deletes what the user is reading.
        snapshotLiveRecords();
        for (const auto &record : records) {
            if (m_liveRecords.size() == std::size_t(m_maxRows))
                m_liveRecords.pop_front();
            m_liveRecords.push_back(record);
        }
        m_reviewing = true;
        m_unseenRecords += count;
        updateJumpLatestButton();
        return;
    }

    {
        const QScopedValueRollback<bool> guard(m_updatingScroll, true);
        if (remove > 0)
            m_table->model()->removeRows(0, remove);
        const int startRow = m_table->rowCount();
        int row = startRow;
        m_table->setRowCount(row + count);
        for (const auto &record : records) {
            for (int column = 0; column < record.size(); ++column)
                m_table->setItem(row, column, new NumericSortTableItem(record.at(column)));
            ++row;
        }
        filterAppendedRows(startRow, row);
        restoreTopVisibleRow(std::max(0, topRow - remove), pixelOffset);
    }
    m_unseenRecords += count;
    updateJumpLatestButton();
}

void DataTableWidget::onMessage(const Message &message, const DataSource &source)
{
    if (m_paused || !context() || !context()->isActive() || !receiveRoute().accepts(source)) {
        return;
    }
    if (logging()) {
        // A message that contains none of the configured fields belongs to another record.
        if (std::none_of(m_recordFields.cbegin(), m_recordFields.cend(), [&message](const QString &field) {
                return field != kTimeField && message.contains(field);
            })) {
            return;
        }
        appendRecord(message);
        return;
    }
    m_pendingFrame = message;
    scheduleRefresh();
}

void DataTableWidget::showFrame(const Message &message)
{
    m_table->setRowCount(int(message.size()));
    const auto setCell = [this](int row, int column, const QString &text) {
        if (auto *item = m_table->item(row, column)) {
            if (item->text() != text)
                item->setText(text);
        } else {
            m_table->setItem(row, column, new NumericSortTableItem(text));
        }
    };
    int row = 0;
    for (auto it = message.constBegin(); it != message.constEnd(); ++it, ++row) {
        setCell(row, 0, it.key());
        setCell(row, 1, displayString(it.value()));
    }
    if (m_sortColumn >= 0 && m_sortColumn < m_table->columnCount())
        m_table->sortItems(m_sortColumn, m_sortOrder);
    applySearchFilter();
    if (m_freezeFirstColumn)
        syncFrozenRows();
}

// ---------------------------------------------------------------------------
// ModbusSlaveTable
// ---------------------------------------------------------------------------

ModbusSlaveTableWidget::ModbusSlaveTableWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    m_table = new FluentQt::TableWidget(this);
    m_table->setColumnCount(2);
    m_table->setHorizontalHeaderLabels({tr("地址"), tr("值")});
    m_table->verticalHeader()->setVisible(false);
    enableTableWordWrap(m_table, 32);
    m_table->horizontalHeader()->setMinimumSectionSize(56);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->horizontalHeader()->resizeSection(0, 84);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(m_table);
    connect(m_table, &QTableWidget::itemChanged, this, &ModbusSlaveTableWidget::edited);
}

QString ModbusSlaveTableWidget::table() const
{
    const QString prefix = ModbusArea::prefix(text("mbArea"));
    return prefix.isEmpty() ? QStringLiteral("hr") : prefix;
}

const ModbusSlaveStore *ModbusSlaveTableWidget::store() const
{
    if (isLive()) {
        return m_slave ? &m_slave->store() : nullptr;
    }
    return m_design ? &*m_design : nullptr;
}

void ModbusSlaveTableWidget::apply()
{
    if (isLive())
        bindSlave();
    else
        rebuild();
}

void ModbusSlaveTableWidget::showDesign(const QJsonObject *cardProperties, bool ambiguous, bool editInitialValues)
{
    m_ambiguousSource = ambiguous;
    m_editInitialValues = editInitialValues;
    if (cardProperties) {
        m_design = ModbusSlaveStore::fromProperties(*cardProperties);
        m_map = ModbusMap::loadAttachment(assetBaseDir(), cardProperties->value("modbusMapFile").toString());
    } else {
        m_design.reset();
        m_map.reset();
    }
    rebuild();
}

QString ModbusSlaveTableWidget::initialValues() const
{
    return m_design ? m_design->initialValues() : QString();
}

void ModbusSlaveTableWidget::onAttached()
{
    // A card later in the document attaches after this table: take its slave once it is there.
    live(connect(context()->hub(), &CommHub::slavesChanged, this, &ModbusSlaveTableWidget::bindSlave));
    bindSlave();
}

void ModbusSlaveTableWidget::onDetached()
{
    disconnect(m_slaveConnection);
    m_slave.clear();
    m_map.reset();
    m_ambiguousSource = false;
    rebuild();
}

void ModbusSlaveTableWidget::bindSlave()
{
    const QList<ModbusSlave *> slaves = context()->hub()->modbusSlaves(receiveRoute());
    m_ambiguousSource = slaves.size() > 1;
    ModbusSlave *first = slaves.size() == 1 ? slaves.first() : nullptr;
    if (first == m_slave && m_slave) {
        rebuild();
        return;
    }
    disconnect(m_slaveConnection);
    m_slave = first;
    m_map = first ? ModbusMap::loadAttachment(context()->projectBaseDir(), first->settings().modbusMapFile) : std::nullopt;
    if (first) {
        m_slaveConnection = connect(first, &ModbusSlave::changed, this, &ModbusSlaveTableWidget::showChange);
    }
    rebuild();
}

QString ModbusSlaveTableWidget::display(quint16 value) const
{
    const QString t = table();
    if (t == QLatin1String("co") || t == QLatin1String("di")) {
        return value ? QStringLiteral("1") : QStringLiteral("0");
    }
    const QString format = text("displayFormat");
    if (format == QStringLiteral("有符号")) { // i18n: value
        return QString::number(qint16(value));
    }
    if (format == QStringLiteral("十六进制")) { // i18n: value
        return QStringLiteral("0x") + QStringLiteral("%1").arg(value, 4, 16, QLatin1Char('0')).toUpper();
    }
    return QString::number(value);
}

std::optional<quint16> ModbusSlaveTableWidget::parse(const QString &typed) const
{
    QString value = typed.trimmed();
    const QString t = table();
    bool ok = false;
    if (t == QLatin1String("co") || t == QLatin1String("di")) {
        if (value == QLatin1String("0") || value == QLatin1String("1")) {
            return quint16(value.toInt());
        }
        return std::nullopt;
    }
    const QString format = text("displayFormat");
    if (format == QStringLiteral("十六进制")) { // i18n: value
        if (value.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
            value = value.mid(2);
        }
        static const QRegularExpression digits(QStringLiteral("^[0-9A-Fa-f]{1,4}$"));
        if (!digits.match(value).hasMatch()) {
            return std::nullopt;
        }
        return quint16(value.toUInt(&ok, 16));
    }
    static const QRegularExpression number(QStringLiteral("^[+-]?[0-9]+$"));
    if (!number.match(value).hasMatch()) {
        return std::nullopt;
    }
    const qlonglong n = value.toLongLong(&ok);
    const bool signedFormat = format == QStringLiteral("有符号"); // i18n: value
    if (!ok || n < (signedFormat ? -32768 : 0) || n > (signedFormat ? 32767 : 65535)) {
        return std::nullopt;
    }
    return quint16(n & 0xFFFF);
}

void ModbusSlaveTableWidget::rebuild()
{
    m_filling = true;
    m_table->clearSpans();
    m_table->setRowCount(0);
    m_pointsByWord.clear();
    m_table->setColumnCount(m_map ? 3 : 2);
    if (m_map)
        m_table->setHorizontalHeaderItem(2, new QTableWidgetItem(tr("点名 / 物理值")));
    const ModbusSlaveStore *source = store();
    if (!source) {
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setRowCount(1);
        auto *hint = new QTableWidgetItem(m_ambiguousSource ? tr("请选择一个从站连接") : tr("没有从站链路卡片"));
        hint->setFlags(Qt::ItemIsEnabled);
        m_table->setItem(0, 0, hint);
        m_table->setSpan(0, 0, 1, 2);
        m_filling = false;
        return;
    }
    m_table->setEditTriggers(isLive() || m_editInitialValues
        ? QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed : QAbstractItemView::NoEditTriggers);
    const QString t = table();
    const ModbusSlaveStore::Area area = source->area(t);
    if (m_map) {
        for (qsizetype i = 0; i < m_map->points.size(); ++i) {
            const auto &point = m_map->points.at(i);
            if (point.area == t && source->contains(t, point.address))
                for (int word = 0; word < point.registerCount(); ++word)
                    m_pointsByWord[point.address + word].append(i);
        }
    }
    m_table->setRowCount(area.count);
    for (int row = 0; row < area.count; ++row) {
        auto *address = new QTableWidgetItem(QString::number(area.start + row));
        address->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_table->setItem(row, 0, address);
        auto *value = new QTableWidgetItem(display(source->value(t, area.start + row)));
        value->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
        m_table->setItem(row, 1, value);
        if (m_map) {
            auto *annotation = new QTableWidgetItem;
            annotation->setFlags(address->flags());
            m_table->setItem(row, 2, annotation);
            updateAnnotation(area.start + row);
        }
    }
    m_filling = false;
}

void ModbusSlaveTableWidget::updateAnnotation(int address)
{
    const auto points = m_pointsByWord.constFind(address);
    if (points == m_pointsByWord.cend())
        return;
    const auto *source = store();
    const auto t = table();
    QStringList labels;
    for (const auto index : *points) {
        const auto &point = m_map->points.at(index);
        if (point.address != address)
            continue;
        QString label = point.name;
        if (source->contains(t, address, point.registerCount())) {
            QList<quint16> words;
            for (int i = 0; i < point.registerCount(); ++i)
                words.append(source->value(t, address + i));
            if (point.bit >= 0)
                words[0] = quint16((words.first() >> point.bit) & 1);
            const auto value = decodeModbusRegisters(words, point.dataType == u"bool" ? QStringLiteral("uint16") : point.dataType,
                                                     point.effectiveRegOrder(m_map->device), point.scale, point.offset);
            const auto places = point.decimals < 0 ? QString() : QString::number(point.decimals);
            label += QStringLiteral(" · ") + bindingDecimals(value, places).toString();
            if (!point.unit.isEmpty())
                label += u' ' + point.unit;
        }
        labels.append(label);
    }
    if (labels.isEmpty())
        return;
    const int row = address - source->area(t).start;
    auto *item = m_table->item(row, 2);
    item->setText(labels.join(u'\n'));
    item->setToolTip(item->text());
}

void ModbusSlaveTableWidget::showChange(const Message &message)
{
    const ModbusSlaveStore *source = store();
    const QString t = table();
    if (!source || message.value(QStringLiteral("fc")).toInt() != ModbusSlaveStore::readFunction(t)) {
        return;
    }
    const int start = source->area(t).start;
    QSet<int> annotations;
    m_filling = true;
    for (auto it = message.constBegin(); it != message.constEnd(); ++it) {
        if (!it.key().startsWith(t)) {
            continue;
        }
        bool ok = false;
        const int address = it.key().mid(t.size()).toInt(&ok);
        if (QTableWidgetItem *item = ok ? m_table->item(address - start, 1) : nullptr) {
            item->setText(display(source->value(t, address)));
            const auto points = m_pointsByWord.constFind(address);
            if (points != m_pointsByWord.cend())
                for (const auto index : *points)
                    annotations.insert(m_map->points.at(index).address);
        }
    }
    for (const auto address : annotations)
        updateAnnotation(address);
    m_filling = false;
}

void ModbusSlaveTableWidget::edited(QTableWidgetItem *item)
{
    const auto *current = store();
    if (m_filling || !current || !item || item->column() != 1 || (!isLive() && !m_editInitialValues)) {
        return;
    }
    const QString t = table();
    const int row = item->row();
    const int address = current->area(t).start + row;
    const QString oldText = display(current->value(t, address));
    const std::optional<quint16> value = parse(item->text());
    if (value && m_editInitialValues && !isLive()) {
        m_design->write(t, address, {*value});
        showChange(m_design->changeMessage(1, t, {address}));
        return;
    }
    const auto revertCell = [this, row, t, address, oldText]() {
        if (!m_table) {
            return;
        }
        if (QTableWidgetItem *cell = m_table->item(row, 1)) {
            const auto *st = store();
            m_filling = true;
            cell->setText(st ? display(st->value(t, address)) : oldText);
            m_filling = false;
        }
    };
    if (!value) {
        revertCell();
        return;
    }
    const QString cardId = text("sourceCardId").trimmed();
    const QString targetLabel = cardId.isEmpty() ? QStringLiteral("%1:%2").arg(t).arg(address)
                                                 : QStringLiteral("%1/%2:%3").arg(cardId, t).arg(address);
    if (isLive() && context()) {
        AccessRole minRole = AccessRole::Operator;
        const QString roleId = text("requiredRole").trimmed();
        if (!roleId.isEmpty()) {
            if (const auto parsed = roleFromId(roleId); parsed && roleRank(*parsed) > roleRank(minRole)) {
                minRole = *parsed;
            }
        }
        const QString summary = text("title").trimmed().isEmpty() ? tr("从站寄存器表") : text("title").trimmed();
        QPointer<ModbusSlaveTableWidget> self(this);
        const bool allowed = context()->authorizeRoleAction(minRole, QStringLiteral("modbus_slave_write"), targetLabel,
                                                            summary, this);
        if (!self) {
            return;
        }
        if (!allowed) {
            revertCell();
            return;
        }
    }
    if (isLive() && context() && context()->pointSimulator() &&
        context()->pointSimulator()->shouldIsolateHardwareWrites()) {
        revertCell();
        const QString widgetId = property("fhmiWidgetId").toString();
        context()->notify(tr("模拟隔离"), tr("[模拟隔离] 已拦截发送至 %1").arg(widgetId), NotifyType::Warning, 2000);
        return;
    }
    const QString newText = display(*value);
    const bool ok = m_slave && m_slave->write(t, address, {*value});
    if (!ok) {
        revertCell();
    }
    if (isLive() && context()) {
        context()->recordAuditEvent(QStringLiteral("modbus_slave_write"), targetLabel, oldText, newText,
                                    ok ? WriteOutcome::Acknowledged : WriteOutcome::Failed);
    }
}

// ---------------------------------------------------------------------------
// LogBox
// ---------------------------------------------------------------------------

namespace {

constexpr int kLogRefreshMs = 50;
constexpr int kLogDrainMs = 16;
constexpr std::size_t kLogBatchRows = 64;

} // namespace

LogBoxWidget::LogBoxWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    m_toolbar = new QWidget(this);
    auto *bar = new QHBoxLayout(m_toolbar);
    bar->setContentsMargins(2, 0, 2, 0);
    bar->setSpacing(4);
    bar->addStretch(1);
    m_pause = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Pause), m_toolbar);
    m_pause->setObjectName(QStringLiteral("logPause"));
    m_pause->setCheckable(true);
    m_pause->setFixedSize(24, 24);
    fluentToolTip(m_pause, tr("暂停日志"));
    auto *clearBtn = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Delete), m_toolbar);
    clearBtn->setObjectName(QStringLiteral("logClear"));
    clearBtn->setFixedSize(24, 24);
    fluentToolTip(clearBtn, tr("清空日志"));
    bar->addWidget(m_pause);
    bar->addWidget(clearBtn);
    m_toolbar->hide();
    layout->addWidget(m_toolbar);

    m_output = createPlainTerminal(this);
    layout->addWidget(m_output, 1);

    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(kLogRefreshMs);
    connect(m_refreshTimer, &QTimer::timeout, this, [this]() { flushPending(false); });

    connect(m_pause, &QToolButton::toggled, this, [this](bool paused) {
        if (paused)
            flushPending(true);
        m_paused = paused;
        m_pause->setIcon(FluentQt::icon(paused ? FluentQt::FluentIcon::Play : FluentQt::FluentIcon::Pause));
        m_pause->setToolTip(paused ? tr("恢复日志") : tr("暂停日志"));
    });
    connect(clearBtn, &QToolButton::clicked, this, [this]() {
        discardPending();
        m_output->clear();
    });
}

void LogBoxWidget::apply()
{
    m_maxLines = std::max(50, integer("maxLines"));
    m_output->document()->setMaximumBlockCount(m_maxLines);
    while (m_pending.size() > std::size_t(m_maxLines))
        m_pending.pop_front();
}

QString LogBoxWidget::formatStamp()
{
    const qint64 nowSecs = QDateTime::currentSecsSinceEpoch();
    if (m_stampSecond != nowSecs) {
        m_stampSecond = nowSecs;
        m_stampText = QDateTime::fromSecsSinceEpoch(nowSecs).time().toString(QStringLiteral("HH:mm:ss"));
    }
    return m_stampText;
}

void LogBoxWidget::scheduleRefresh(int intervalMs)
{
    if (!m_refreshTimer->isActive())
        m_refreshTimer->start(intervalMs);
}

void LogBoxWidget::discardPending()
{
    m_refreshTimer->stop();
    m_pending.clear();
}

void LogBoxWidget::flushPending(bool drainAll)
{
    m_refreshTimer->stop();
    if (m_pending.empty())
        return;

    const std::size_t count = drainAll ? m_pending.size() : std::min(m_pending.size(), kLogBatchRows);
    QTextCharFormat stampFormat;
    stampFormat.setForeground(QColor(0x9399b2));
    QHash<QString, QTextCharFormat> levelFormats;
    const auto formatForLevel = [&](const QString &level) -> const QTextCharFormat & {
        auto it = levelFormats.constFind(level);
        if (it == levelFormats.constEnd()) {
            const QString color = logColors().value(level, logColors().value(QStringLiteral("info")));
            QTextCharFormat fmt;
            fmt.setForeground(QColor(color));
            it = levelFormats.insert(level, fmt);
        }
        return *it;
    };

    const QSignalBlocker editing(m_output);
    auto *vertical = m_output->verticalScrollBar();
    auto *horizontal = m_output->horizontalScrollBar();
    const int y = vertical->value();
    const int x = horizontal->value();
    const bool atBottom = y == vertical->maximum();
    const int beforeBlocks = m_output->document()->isEmpty() ? 0 : m_output->document()->blockCount();

    QTextCursor cursor(m_output->document());
    cursor.movePosition(QTextCursor::End);
    cursor.beginEditBlock();
    for (std::size_t i = 0; i < count; ++i) {
        LogEntry entry = std::move(m_pending.front());
        m_pending.pop_front();
        if (!cursor.document()->isEmpty())
            cursor.insertBlock();
        cursor.insertText(QLatin1Char('[') + entry.stamp + QStringLiteral("] "), stampFormat);
        cursor.insertText(entry.text, formatForLevel(entry.level));
    }
    cursor.endEditBlock();

    if (atBottom) {
        vertical->setValue(vertical->maximum());
    } else {
        const int evicted = std::max(0, beforeBlocks + int(count) - m_maxLines);
        vertical->setValue(std::clamp(y - evicted, vertical->minimum(), vertical->maximum()));
    }
    horizontal->setValue(x);

    if (!m_pending.empty())
        scheduleRefresh(kLogDrainMs);
}

void LogBoxWidget::appendLog(const QString &text, const QString &level)
{
    if (m_paused) {
        return;
    }
    m_pending.push_back({formatStamp(), text, level});
    if (m_pending.size() > std::size_t(m_maxLines))
        m_pending.pop_front();
    scheduleRefresh(kLogRefreshMs);
}

void LogBoxWidget::onAttached()
{
    m_paused = false;
    discardPending();
    if (m_pause)
        m_pause->setChecked(false);
    if (m_toolbar)
        m_toolbar->setVisible(true);
    CommHub *hub = context()->hub();
    const auto event = [this](const QString &message, const QString &level, const DataSource &source) {
        if (acceptsEvent(receiveRoute(), source))
            appendLog(withSource(message, source), level);
    };
    live(connect(hub, &CommHub::linkConnected, this,
                 [event](const QString &link, const DataSource &source) {
                     event(tr("已连接: %1").arg(link), QStringLiteral("ok"), source);
                 }));
    live(connect(hub, &CommHub::linkDisconnected, this,
                 [event](const QString &link, const DataSource &source) {
                     event(tr("已断开: %1").arg(link), QStringLiteral("warn"), source);
                 }));
    live(connect(hub, &CommHub::linkError, this,
                 [event](const QString &message, const DataSource &source) {
                     event(tr("错误: %1").arg(message), QStringLiteral("error"), source);
                 }));
    live(connect(hub, &CommHub::linkWarning, this,
                 [event](const QString &message, const DataSource &source) {
                     event(tr("警告: %1").arg(message), QStringLiteral("warn"), source);
                 }));
    live(connect(hub, &CommHub::linkInfo, this, [event](const QString &message, const DataSource &source) {
        event(message, QStringLiteral("info"), source);
    }));
    live(connect(hub, &CommHub::messageReceived, this, [this](const Message &message, const DataSource &source) {
        // A slave's own change is no frame received: its requests and replies are logged instead.
        if (context()->isActive() && !source.slaveData && receiveRoute().accepts(source)) {
            appendLog(withSource(messageText(message), source));
        }
    }));
    live(connect(hub, &CommHub::slaveLog, this, event));
}

void LogBoxWidget::onDetached()
{
    discardPending();
    if (m_toolbar)
        m_toolbar->hide();
}

// ---------------------------------------------------------------------------
// DataRecvCard
// ---------------------------------------------------------------------------

namespace {

const QColor receivedColor(0xa6e3a1);
const QColor sentColor(0xf9e2af);
const QColor eventColor(0x74c7ec);
constexpr int kReceiveLogRefreshMs = 40;
constexpr std::size_t kReceiveLogBatchRows = 512;

QString singleLogLine(const QString &text)
{
    QString line;
    line.reserve(text.size());
    for (const QChar c : text) {
        if (c == u'\r')
            line += QStringLiteral("\\r");
        else if (c == u'\n')
            line += QStringLiteral("\\n");
        else if (c == u'\t')
            line += QStringLiteral("\\t");
        else if (c.category() == QChar::Other_Control || c == QChar::LineSeparator || c == QChar::ParagraphSeparator)
            line += QStringLiteral("\\x%1").arg(int(c.unicode()), 2, 16, u'0');
        else
            line += c;
    }
    return line;
}

void writeReceiveLog(QTextCursor &cursor, const QTime &time, const QString &kind, const QString &text,
                     const DataSource &source, const QColor &color)
{
    QTextCharFormat muted;
    muted.setForeground(QColor(0x9399b2));
    QTextCharFormat body;
    body.setForeground(color);
    cursor.insertText(time.toString(QStringLiteral("HH:mm:ss.zzz")) + QStringLiteral("  "), muted);
    cursor.insertText(kind + QStringLiteral("  ") + singleLogLine(text), body);
    const auto label = withSource({}, source).trimmed();
    if (!label.isEmpty())
        cursor.insertText(QStringLiteral("  ") + singleLogLine(label), muted);
}

template <typename Update>
void updatePacketLog(QTextEdit *output, bool autoScroll, Update update)
{
    // Changing the document can move its cursor without the user selecting a row.
    const QSignalBlocker editing(output);
    auto *vertical = output->verticalScrollBar();
    auto *horizontal = output->horizontalScrollBar();
    const int y = vertical->value();
    const int x = horizontal->value();
    if (autoScroll && y == vertical->maximum()) {
        update();
        vertical->setValue(vertical->maximum());
    } else {
        auto anchor = output->cursorForPosition(QPoint(0, 0));
        anchor.setKeepPositionOnInsert(true);
        const auto *layout = output->document()->documentLayout();
        const auto before = layout->blockBoundingRect(anchor.block()).top();
        update();
        // The document can drop old blocks when it reaches the configured line limit.
        vertical->setValue(y + qRound(layout->blockBoundingRect(anchor.block()).top() - before));
    }
    horizontal->setValue(x);
}

} // namespace

struct DataRecvCardWidget::PacketRecord : QTextBlockUserData
{
    PacketRecord(const QString &kind, const DataSource &source, const QColor &color, const QString &text = {})
        : kind(kind), source(source), color(color), text(text)
    {
    }

    QTime time = QTime::currentTime();
    QString kind;
    DataSource source;
    QColor color;
    QString text;
    // Raw packet rows retain their bytes so changing the display format can redraw them.
    QByteArray bytes;
    bool received = false;
    bool binary = false;
    std::optional<ReceiveSample> sample;
};

DataRecvCardWidget::DataRecvCardWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(6);
    auto *titleRow = new QHBoxLayout;
    m_title = new FluentQt::StrongBodyLabel(this);
    m_counter = new FluentQt::CaptionLabel(this);
    titleRow->addWidget(m_title);
    titleRow->addStretch();
    titleRow->addWidget(m_counter);
    auto *options = new FluentQt::FlowLayout(0, 6, 4);
    options->setVerticalAlignment(Qt::AlignVCenter);
    m_format = new FluentQt::ComboBox(this);
    m_format->setObjectName(QStringLiteral("receiveLogFormat"));
    m_format->setAccessibleName(tr("报文显示格式"));
    m_format->addItem(tr("自动显示"), {}, QStringLiteral("auto"));
    m_format->addItem(QStringLiteral("HEX"), {}, QStringLiteral("hex"));
    m_format->addItem(tr("文本"), {}, QStringLiteral("text"));
    m_format->setMinimumWidth(m_format->sizeHint().width());
    m_wire = new FluentQt::CheckBox(tr("线路字节"), this);
    m_wire->setObjectName(QStringLiteral("showWireBytes"));
    m_autoScroll = new FluentQt::CheckBox(tr("自动滚动"), this);
    m_autoScroll->setObjectName(QStringLiteral("receiveLogAutoScroll"));
    m_autoScroll->setChecked(true);
    auto *clear = new FluentQt::PushButton(this);
    clear->setObjectName(QStringLiteral("clearReceiveLog"));
    clear->setText(tr("清空"));
    m_sample = new FluentQt::PushButton(tr("试解析"), this);
    m_sample->setObjectName(QStringLiteral("inspectReceivedSample"));
    m_sample->setEnabled(false);
    options->addWidget(m_format);
    options->addWidget(m_wire);
    options->addWidget(m_autoScroll);
    options->addWidget(m_sample);
    options->addWidget(clear);
    m_output = createTerminal(this);
    m_output->setObjectName(QStringLiteral("receivePacketLog"));
    m_output->setLineWrapMode(QTextEdit::NoWrap);
    layout->addLayout(titleRow);
    layout->addLayout(options);
    layout->addWidget(m_output, 1);
    m_logRefresh = new QTimer(this);
    m_logRefresh->setInterval(kReceiveLogRefreshMs);
    m_logRefresh->setTimerType(Qt::PreciseTimer);
    connect(m_logRefresh, &QTimer::timeout, this, &DataRecvCardWidget::flushLog);
    connect(clear, &QPushButton::clicked, this, [this]() {
        m_logRefresh->stop();
        m_pendingLog.clear();
        m_output->clear();
        m_receivedCount = 0;
        m_wireBytes = 0;
        m_recentSample.reset();
        m_selectedRecord = {};
        updateSampleButton();
        refreshCounter();
    });
    connect(m_format, &FluentQt::ComboBox::currentIndexChanged, this, &DataRecvCardWidget::refreshPacketFormat);
    connect(m_wire, &QCheckBox::toggled, this, [this] { refreshCounter(); });
    connect(m_autoScroll, &QCheckBox::toggled, this, [this](bool follows) {
        if (follows)
            m_output->verticalScrollBar()->setValue(m_output->verticalScrollBar()->maximum());
    });
    connect(m_sample, &QPushButton::clicked, this, &DataRecvCardWidget::showReceiveSample);
    connect(m_output, &QTextEdit::cursorPositionChanged, this, [this] {
        if (m_output->hasFocus()) {
            const auto block = m_output->textCursor().block();
            const auto *record = static_cast<const PacketRecord *>(block.userData());
            m_selectedRecord = record && record->sample ? block : QTextBlock{};
            updateSampleButton();
        }
    });
}

DataRecvCardWidget::~DataRecvCardWidget() = default;

void DataRecvCardWidget::apply()
{
    m_title->setText(text("title"));
    refreshCounter();
    m_maxLines = std::max(50, integer("maxLines"));
    while (m_pendingLog.size() > std::size_t(m_maxLines))
        m_pendingLog.pop_front();
    discardEvictedSelection(0);
    const QSignalBlocker editing(m_output);
    m_output->document()->setMaximumBlockCount(m_maxLines);
    updateSampleButton();
}

void DataRecvCardWidget::refreshCounter()
{
    m_counter->setText(m_wire->isChecked() ? tr("线路 %1 B · 收 %2 条").arg(m_wireBytes).arg(m_receivedCount)
                                          : tr("收 %1 条").arg(m_receivedCount));
}

void DataRecvCardWidget::discardEvictedSelection(int incomingRows)
{
    // QTextDocument may reuse a trimmed block's storage for an unrelated log row.
    const int evicted = m_output->document()->blockCount() + incomingRows - m_maxLines;
    if (evicted > 0 && m_selectedRecord.isValid() && m_selectedRecord.blockNumber() < evicted)
        m_selectedRecord = {};
}

const DataRecvCardWidget::ReceiveSample *DataRecvCardWidget::selectedSample() const
{
    if (!m_selectedRecord.isValid())
        return nullptr;
    const auto *record = static_cast<const PacketRecord *>(m_selectedRecord.userData());
    return record && record->sample ? &*record->sample : nullptr;
}

void DataRecvCardWidget::updateSampleButton()
{
    const bool selected = selectedSample() != nullptr;
    m_sample->setText(selected ? tr("试解析所选") : tr("试解析"));
    m_sample->setEnabled(selected || m_recentSample.has_value());
    QList<QTextEdit::ExtraSelection> highlights;
    if (selected) {
        QTextEdit::ExtraSelection row;
        row.cursor = QTextCursor(m_selectedRecord);
        row.format.setProperty(QTextFormat::FullWidthSelection, true);
        row.format.setBackground(QColor(0x343B50));
        highlights.append(row);
    }
    m_output->setExtraSelections(highlights);
}

void DataRecvCardWidget::showReceiveSample()
{
    if (!context())
        return;
    const auto *record = selectedSample();
    if (!record && !m_recentSample)
        return;
    const auto sample = record ? *record : *m_recentSample;
    const auto &settings = sample.format.settings;
    QWidget *host = visibleWindow(this);
    SaveReceivedField saveField;
    if (auto saveBinding = context()->receivePointAction()) {
        const DataSource src = sample.source;
        saveField = [saveBinding, src](const QString &field, bool jsonPath) {
            QJsonObject b;
            b.insert(QStringLiteral("parseMode"), jsonPath ? ParseMode::JsonPath : ParseMode::KeyValue);
            b.insert(jsonPath ? QStringLiteral("jsonPath") : QStringLiteral("key"), field);
            if (!src.connectionId.isEmpty())
                b.insert(QStringLiteral("sourceCardId"), src.connectionId);
            if (!src.endpoint.isEmpty())
                b.insert(QStringLiteral("sourceEndpoint"), src.endpoint);
            saveBinding(b, field);
        };
    }
    if (sample.can)
        openCanPacketPreview(*sample.can, sample.canDefinitions, sample.source, host, context()->receivePointAction());
    else if (isModbusParser(sample.format.type))
        openModbusPacketPreview(sample.bytes, sample.format.type, sample.request, sample.decoded, sample.source, host,
                                context()->receivePointAction());
    else if (sample.format.type == LinkParser::HexGroup)
        openReceiveGroupPreview(settings, host, saveField, sample.bytes);
    else if (sample.format.type == QLatin1String("hex"))
        openReceiveFramePreview(settings, host, sample.bytes, saveField);
    else if (sample.format.type == QLatin1String("line"))
        openReceiveTextPreview(settings, host,
                               LineParser::decode(sample.bytes, settings.value(QStringLiteral("encoding")).toString()),
                               saveField);
}

QString DataRecvCardWidget::packetText(const PacketRecord &packet, QStringView mode) const
{
    // A CAN link's frame line is text that already shows its bytes in HEX.
    if (packet.source.canText)
        return QString::fromUtf8(packet.bytes);
    const bool automatic = mode == QLatin1String("auto");
    if (mode == QLatin1String("hex") || (automatic && packet.binary))
        return toHexString(packet.bytes);
    const auto text = LineParser::decode(packet.bytes, packet.received ? packet.source.encoding : QStringLiteral("utf-8"));
    if (automatic && std::any_of(text.cbegin(), text.cend(), [](QChar c) {
            return c == QChar::ReplacementCharacter ||
                   (c.category() == QChar::Other_Control && c != u'\r' && c != u'\n' && c != u'\t');
        }))
        return toHexString(packet.bytes);
    return text;
}

void DataRecvCardWidget::appendLog(const QString &kind, const QString &text, const DataSource &source,
                                  const QColor &color)
{
    queueLog(std::make_unique<PacketRecord>(kind, source, color, text));
}

void DataRecvCardWidget::appendPacket(const QByteArray &bytes, bool received, const DataSource &source, const Message &decoded)
{
    if (bytes.isEmpty())
        return;
    auto packet = std::make_unique<PacketRecord>(received ? tr("收") : tr("发"), source,
                                                received ? receivedColor : sentColor);
    packet->bytes = bytes;
    packet->received = received;
    const auto *link = context()->hub()->sourceLink(source);
    const QString parser = link ? link->parserType() : QString();
    const bool modbus = isModbusParser(parser);
    packet->binary = LinkParser::isHex(parser) || (modbus && parser != QLatin1String("modbus_ascii"));
    if (received || modbus)
        packet->sample = packetSample(bytes, source, link, received, decoded);
    if (received && packet->sample)
        m_recentSample = packet->sample;
    queueLog(std::move(packet));
}

std::optional<DataRecvCardWidget::ReceiveSample> DataRecvCardWidget::packetSample(const QByteArray &bytes,
    const DataSource &source, const Link *link, bool received, const Message &decoded) const
{
    if (source.canText || bytes.isEmpty() || !link)
        return {};
    const auto parser = link->parserType();
    if (!LinkParser::isHex(parser) && !isModbusParser(parser) && parser != QLatin1String("line"))
        return {};
    return ReceiveSample{bytes.left(65536), {parser, link->parserConfig()}, source,
                         received == link->answersModbus(), decoded, {}, {}};
}

void DataRecvCardWidget::appendSampleLog(const QString &kind, const QString &text, const QByteArray &bytes,
                                        const DataSource &source, const QColor &color)
{
    auto record = std::make_unique<PacketRecord>(kind, source, color, text);
    record->sample = packetSample(bytes, source, context()->hub()->sourceLink(source));
    if (record->sample)
        m_recentSample = record->sample;
    queueLog(std::move(record));
}

void DataRecvCardWidget::queueLog(std::unique_ptr<PacketRecord> record)
{
    m_pendingLog.push_back(std::move(record));
    if (m_pendingLog.size() > std::size_t(m_maxLines))
        m_pendingLog.pop_front();
    scheduleLogRefresh();
}

void DataRecvCardWidget::scheduleLogRefresh()
{
    if (!m_logRefresh->isActive())
        m_logRefresh->start();
}

void DataRecvCardWidget::flushLog()
{
    refreshCounter();
    if (m_pendingLog.empty()) {
        m_logRefresh->stop();
        return;
    }

    // Like the CAN monitor, retain incoming records separately from the displayed rows.
    // Limit each edit so pending traffic cannot monopolize the UI after a burst.
    const auto count = std::min(m_pendingLog.size(), kReceiveLogBatchRows);
    const auto mode = selectedValue(m_format);
    discardEvictedSelection(int(count));
    updatePacketLog(m_output, m_autoScroll->isChecked(), [&] {
        QTextCursor cursor(m_output->document());
        cursor.movePosition(QTextCursor::End);
        cursor.beginEditBlock();
        for (std::size_t i = 0; i < count; ++i) {
            auto record = std::move(m_pendingLog.front());
            m_pendingLog.pop_front();
            if (!cursor.document()->isEmpty())
                cursor.insertBlock();
            const bool rawPacket = !record->bytes.isEmpty();
            writeReceiveLog(cursor, record->time, record->kind, rawPacket ? packetText(*record, mode) : record->text,
                            record->source, record->color);
            if (rawPacket || record->sample)
                cursor.block().setUserData(record.release());
        }
        cursor.endEditBlock();
    });
    updateSampleButton();
}

void DataRecvCardWidget::refreshPacketFormat()
{
    const auto mode = selectedValue(m_format);
    updatePacketLog(m_output, m_autoScroll->isChecked(), [&] {
        QTextCursor cursor(m_output->document());
        cursor.beginEditBlock();
        for (auto block = cursor.document()->firstBlock(); block.isValid(); block = block.next()) {
            const auto *packet = static_cast<const PacketRecord *>(block.userData());
            if (!packet || packet->bytes.isEmpty())
                continue;
            cursor.setPosition(block.position());
            cursor.setPosition(block.position() + block.length() - 1, QTextCursor::KeepAnchor);
            writeReceiveLog(cursor, packet->time, packet->kind, packetText(*packet, mode), packet->source,
                            packet->color);
        }
        cursor.endEditBlock();
    });
}

void DataRecvCardWidget::onAttached()
{
    rememberViewOption(m_format, QStringLiteral("format"));
    rememberViewOption(m_wire, QStringLiteral("wireBytes"));
    rememberViewOption(m_autoScroll, QStringLiteral("autoScroll"));
    CommHub *hub = context()->hub();
    const auto event = [this](const QString &message, const DataSource &source) {
        if (!acceptsEvent(receiveRoute(), source))
            return;
        appendLog(tr("事件"), message, source, eventColor);
    };
    live(connect(hub, &CommHub::wireReceived, this, [this, hub](const QByteArray &bytes, const DataSource &source) {
        if (!receiveRoute().accepts(source))
            return;
        m_wireBytes += quint64(bytes.size());
        if (m_wire->isChecked()) {
            auto content = tr("%1 B · %2").arg(bytes.size()).arg(toHexString(bytes.left(512)));
            if (const auto *link = hub->sourceLink(source)) {
                const auto progress = link->frameProgress(source.stream);
                if (progress.expected > 0)
                    content.prepend(tr("等待整帧 %1/%2 B · ").arg(progress.received).arg(progress.expected));
            }
            appendSampleLog(tr("线路"), content, bytes, source, eventColor);
        }
    }));
    live(connect(hub, &CommHub::frameRejected, this, [this](const FrameNotice &notice, const DataSource &source) {
        if (!m_wire->isChecked() || !receiveRoute().accepts(source))
            return;
        QString reason;
        switch (notice.reason) {
        case FrameNotice::Reason::Length: reason = tr("帧长超限或不合法"); break;
        case FrameNotice::Reason::Timeout: reason = tr("组帧超时"); break;
        case FrameNotice::Reason::Checksum: reason = tr("校验值不匹配"); break;
        case FrameNotice::Reason::Footer: reason = tr("帧尾不匹配"); break;
        }
        const auto length = notice.expected >= 0 ? tr("已收 %1 B · 声明 %2 B").arg(notice.received).arg(notice.expected)
                                                  : tr("已收 %1 B").arg(notice.received);
        appendSampleLog(tr("丢帧"), reason + QStringLiteral(" · ") + length + QStringLiteral(" · ") +
                        toHexString(notice.sample.left(512)), notice.sample, source, QColor(0xFFAE91));
    }));
    const auto incoming = [this](const QByteArray &bytes, const DataSource &source, const Message &decoded) {
        appendPacket(bytes, true, source, decoded);
        ++m_receivedCount;
        scheduleLogRefresh();
    };
    live(connect(hub, &CommHub::rawReceived, this, [this, hub, incoming](const QByteArray &bytes, const DataSource &source) {
        if (source.canText || !receiveRoute().accepts(source))
            return;
        const auto *link = hub->sourceLink(source);
        if (!link || !isModbusParser(link->parserType()))
            incoming(bytes, source, {});
    }));
    live(connect(hub, &CommHub::unitReceived, this, [this, hub, incoming](const QByteArray &bytes, const Message &decoded,
                                                                       const DataSource &source) {
        if (bytes.isEmpty() || !receiveRoute().accepts(source))
            return;
        const auto *link = hub->sourceLink(source);
        if (link && isModbusParser(link->parserType()))
            incoming(bytes, source, decoded);
    }));
    live(connect(hub, &CommHub::messageReceived, this, [this](const Message &message, const DataSource &source) {
        if (m_wire->isChecked() && !message.isEmpty() && acceptsEvent(receiveRoute(), source))
            appendLog(tr("解析"), messageText(message), source, eventColor);
    }));
    live(connect(hub, &CommHub::canFrames, this, [this](const CanLink *link, const QList<CanFrame> &frames, bool sent,
                                                      const DataSource &source) {
        if (!receiveRoute().accepts(source))
            return;
        const auto definitions = link ? link->signalSet() : nullptr;
        for (const auto &frame : frames) {
            auto packet = std::make_unique<PacketRecord>(sent ? tr("发") : tr("收"), source, sent ? sentColor : receivedColor);
            packet->received = !sent;
            packet->bytes = Can::frameLine(frame).toUtf8();
            packet->sample = ReceiveSample{{}, {}, source, false, {}, frame, definitions};
            if (!sent) {
                m_recentSample = packet->sample;
                m_wireBytes += quint64(frame.data.size());
                ++m_receivedCount;
            }
            queueLog(std::move(packet));
        }
    }));
    live(connect(hub, &CommHub::bytesSent, this, [this](const QByteArray &bytes, const DataSource &source) {
        if (!source.canText && receiveRoute().accepts(source))
            appendPacket(bytes, false, source);
    }));
    live(connect(hub, &CommHub::linkConnected, this,
                 [event](const QString &link, const DataSource &source) { event(tr("已连接: %1").arg(link), source); }));
    live(connect(hub, &CommHub::linkDisconnected, this,
                 [event](const QString &link, const DataSource &source) { event(tr("已断开: %1").arg(link), source); }));
    live(connect(hub, &CommHub::linkInfo, this, event));
    live(connect(hub, &CommHub::linkError, this, event));
}

void DataRecvCardWidget::paintEvent(QPaintEvent *)
{
    paintCardBackground(this);
}

// ---------------------------------------------------------------------------
// DataSendCard
// ---------------------------------------------------------------------------

DataSendCardWidget::DataSendCardWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 12, 16, 12);
    layout->setSpacing(8);
    m_title = new FluentQt::StrongBodyLabel(this);
    m_target = new FluentQt::CaptionLabel(this);
    m_target->setWordWrap(true);
    auto *inputRow = new QHBoxLayout;
    inputRow->setSpacing(8);
    m_input = new FluentQt::LineEdit(this);
    m_input->setClearButtonEnabled(true);
    m_send = new FluentQt::PrimaryPushButton(this);
    m_send->setIcon(FluentQt::icon(FluentQt::FluentIcon::Send));
    inputRow->addWidget(m_input, 1);
    inputRow->addWidget(m_send);
    m_textOptions = new QWidget(this);
    auto *options = new QHBoxLayout(m_textOptions);
    options->setContentsMargins(0, 0, 0, 0);
    options->setSpacing(8);
    m_hex = new FluentQt::CheckBox(tr("HEX模式"), m_textOptions);
    m_newlineRow = new QWidget(m_textOptions);
    auto *ending = new QHBoxLayout(m_newlineRow);
    ending->setContentsMargins(0, 0, 0, 0);
    m_newline = new FluentQt::ComboBox(m_newlineRow);
    m_newline->setAccessibleName(tr("换行符"));
    addValueItems(m_newline, ManualCommand::newlines());
    m_newline->setCurrentIndex(1);
    m_newline->setFixedWidth(80);
    ending->addWidget(new FluentQt::BodyLabel(tr("换行符"), m_newlineRow));
    ending->addWidget(m_newline);
    options->addWidget(m_hex);
    m_editFields = new FluentQt::PushButton(tr("按字段发送…"), m_textOptions);
    m_editFields->setObjectName(QStringLiteral("manualSendFields"));
    options->addWidget(m_editFields);
    options->addStretch();
    options->addWidget(m_newlineRow);
    layout->addWidget(m_title);
    layout->addWidget(m_target);
    layout->addLayout(inputRow);
    layout->addWidget(m_textOptions);
    layout->addStretch();
    connect(m_hex, &QCheckBox::toggled, this, &DataSendCardWidget::refreshInputOptions);
}

void DataSendCardWidget::apply()
{
    const QString mode = text("commandMode");
    m_can = mode == ManualCommand::Can;
    m_title->setText(text("title"));
    m_target->setText(commandRoute().connectionId.isEmpty() ? tr("自动匹配唯一连接") : commandRoute().connectionId);
    m_input->setAccessibleName(m_can ? tr("CAN 报文") : tr("数据发送"));
    m_textOptions->setVisible(!m_can);
    m_hex->setChecked(mode == ManualCommand::Hex);
    if (!selectValue(m_newline, text("commandNewline")))
        m_newline->setCurrentIndex(1);
    refreshInputOptions();
    periodicSendChanged(isPeriodicSending());
}

void DataSendCardWidget::onAttached()
{
    const auto refresh = [this] {
        m_target->setText(context()->commandTargetText(m_can ? EncodedCommand::Kind::CanFrame : EncodedCommand::Kind::Bytes,
                                                     commandRoute()));
    };
    refresh();
    refreshInputOptions();
    live(connect(context()->hub(), &CommHub::linksChanged, this, refresh));
    if (auto *access = context()->accessController()) {
        const auto syncLock = [this] { periodicSendChanged(isPeriodicSending()); };
        live(connect(access, &AccessController::roleChanged, this, syncLock));
        live(connect(access, &AccessController::policyChanged, this, syncLock));
    }
    live(connect(m_send, &QPushButton::clicked, this, &DataSendCardWidget::sendInput));
    live(connect(m_editFields, &QPushButton::clicked, this, &DataSendCardWidget::sendFields));
    live(connect(m_input, &QLineEdit::returnPressed, this, [this] {
        if (!isPeriodicSending())
            sendInput();
    }));
}

void DataSendCardWidget::sendInput()
{
    if (stopPeriodicSend(true))
        return;
    const QString summary = text("title").trimmed().isEmpty() ? tr("发送数据") : text("title").trimmed();
    const QPointer<DataSendCardWidget> card(this);
    if (context() && !context()->authorizeWidgetAction(this, summary, this)) {
        if (!card || !context()) {
            return;
        }
        const qsizetype payloadBytes = m_input ? m_input->text().toUtf8().size() : 0;
        context()->recordAuditEvent(QStringLiteral("command_send"), summary, QString(), QString(), WriteOutcome::Denied,
                                    QStringLiteral("send_denied (bytes=%1)").arg(payloadBytes));
        context()->notify(tr("权限不足"), tr("当前角色无权执行此操作"), NotifyType::Warning);
        return;
    }
    if (!card || !context()) {
        return;
    }
    m_sendingFields = false;
    const QJsonObject props = inputProperties();
    const bool lockPayload = context()->accessController() && context()->accessController()->isEnabled();
    const QString frozenText = m_input ? m_input->text() : QString();
    const auto encode = [this, props, lockPayload, frozenText] {
        const bool locked =
            lockPayload || (context() && context()->accessController() && context()->accessController()->isEnabled());
        return ManualCommand::encode(props, locked ? frozenText : m_input->text(), frameTemplates(), true);
    };
    const int interval = CommandEncoder::periodicSendInterval(props);
    std::function<void()> onSent;
    if (interval == 0)
        onSent = [this] { m_input->selectAll(); };
    requestSend(encode(), std::move(onSent), props.value(QStringLiteral("commandMode")).toString(), interval, encode);
}

void DataSendCardWidget::sendFields()
{
    const QString summary = text("title").trimmed().isEmpty() ? tr("按字段发送") : text("title").trimmed();
    const QPointer<DataSendCardWidget> card(this);
    if (context() && !context()->authorizeWidgetAction(this, summary, this)) {
        if (!card || !context()) {
            return;
        }
        context()->recordAuditEvent(QStringLiteral("command_send"), summary, QString(), QString(), WriteOutcome::Denied,
                                    QStringLiteral("send_denied"));
        context()->notify(tr("权限不足"), tr("当前角色无权执行此操作"), NotifyType::Warning);
        return;
    }
    if (!card || !context()) {
        return;
    }
    const auto props = inputProperties();
    const int interval = CommandEncoder::periodicSendInterval(props);
    const bool running = isPeriodicSending();
    const auto action = running ? SendFrameAction::ApplyPeriodic
                                : interval > 0 ? SendFrameAction::StartPeriodic : SendFrameAction::Send;
    const auto values = editSendFrameFields(props, frameTemplates(), m_fieldValues, visibleWindow(this), action);
    if (!values || !card || !context())
        return;
    if (!context()->authorizeWidgetAction(this, summary, this)) {
        if (!card || !context()) {
            return;
        }
        context()->recordAuditEvent(QStringLiteral("command_send"), summary, QString(), QString(), WriteOutcome::Denied,
                                    QStringLiteral("send_denied"));
        context()->notify(tr("权限不足"), tr("当前角色无权执行此操作"), NotifyType::Warning);
        return;
    }
    if (!card || !context()) {
        return;
    }
    m_fieldValues = *values;
    if (isPeriodicSending())
        return;
    m_sendingFields = true;
    const auto encode = [this, props] {
        return CommandEncoder::frameFromFieldValues(props, m_fieldValues, frameTemplates());
    };
    requestSend(encode(), {}, ManualCommand::Hex, interval, encode);
}

void DataSendCardWidget::periodicSendChanged(bool running)
{
    const int interval = CommandEncoder::periodicSendInterval(inputProperties());
    const bool accessEnabled = context() && context()->accessController() && context()->accessController()->isEnabled();
    const bool lockInput = running && accessEnabled;
    m_send->setText(running ? (isPeriodicStarting() ? tr("取消启动") : tr("停止周期发送"))
                            : interval > 0 ? tr("开始周期发送") : tr("发送"));
    m_input->setReadOnly(lockInput);
    m_input->setEnabled(!lockInput);
    m_hex->setEnabled(!running);
    m_newlineRow->setEnabled(!running);
    m_editFields->setEnabled(!running || (m_sendingFields && !isPeriodicStarting()));
    m_editFields->setText(running && m_sendingFields ? tr("编辑发送字段…") : tr("按字段发送…"));
}

QJsonObject DataSendCardWidget::inputProperties() const
{
    QJsonObject props = properties();
    props.insert(QStringLiteral("commandMode"), m_can ? ManualCommand::Can
                                                      : m_hex->isChecked() ? ManualCommand::Hex : ManualCommand::Text);
    props.insert(QStringLiteral("commandNewline"), selectedValue(m_newline));
    return props;
}

void DataSendCardWidget::refreshInputOptions()
{
    const auto props = inputProperties();
    const bool shared = FrameTemplates::sendSettings(frameTemplates(), props).has_value();
    m_editFields->setVisible(!m_can && m_hex->isChecked() && !FrameTemplates::sendFields(frameTemplates(), props).isEmpty());
    m_newlineRow->setVisible(!m_can && !m_hex->isChecked() && !shared);
    if (m_can)
        m_input->setPlaceholderText(shared ? tr("输入 CAN ID#载荷…") : tr("CAN 链路请按 ID#数据 格式输入"));
    else
        m_input->setPlaceholderText(m_hex->isChecked() && (shared || ManualCommand::hasFraming(props))
            ? tr("输入 HEX 载荷…") : text("placeholder"));
}

void DataSendCardWidget::paintEvent(QPaintEvent *)
{
    paintCardBackground(this);
}

} // namespace fhmi
