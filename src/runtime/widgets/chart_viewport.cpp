#include "runtime/widgets/chart_viewport.h"

#include "runtime/widgets/display_widgets.h"

#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPaintEvent>
#include <QtWidgets/QApplication>
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

namespace fhmi {

QColor chartSeriesColor(int index)
{
    static const QColor light[] = {{0, 120, 212}, {244, 67, 54}, {76, 175, 80}, {255, 152, 0},
                                   {156, 39, 176}, {0, 188, 212}, {121, 85, 72}, {96, 125, 139}};
    static const QColor dark[] = {{74, 163, 223}, {255, 112, 105}, {129, 199, 132}, {255, 183, 77},
                                  {206, 147, 216}, {77, 208, 225}, {188, 170, 164}, {176, 190, 197}};
    return (isDarkTheme() ? dark : light)[index % int(std::size(light))];
}

ChartViewport::ChartViewport(QWidget *parent) : RealtimePlotWidget(parent)
{
    setMinimumSize(1, 1);
    setLegendVisible(false);
    setValueTagsVisible(false);
    connect(this, &RealtimePlotWidget::seriesChanged, this, [this]() {
        if (m_inMousePress)
            m_legendToggledInPress = true;
    });
}

QRectF ChartViewport::plotArea() const
{
    // The same margins as FluentQt::RealtimePlotWidget, including its optional value tags.
    return QRectF(rect()).adjusted(58, 18, areValueTagsVisible() ? -58 : -18, -42);
}

qreal ChartViewport::toPixelX(qreal x, const QRectF &plot) const
{
    return plot.left() + (x - xMinimum()) / std::max(1e-6, xMaximum() - xMinimum()) * plot.width();
}

void ChartViewport::hideCursor()
{
    m_cursor.reset();
    m_draggingCursor = false;
    update();
}

bool ChartViewport::isAxisRangeSafeForBasePlot(qreal minVal, qreal maxVal)
{
    if (!std::isfinite(minVal) || !std::isfinite(maxVal)) {
        return false;
    }
    const double span = double(maxVal) - double(minVal);
    if (!std::isfinite(span) || span <= 0.0) {
        return false;
    }
    const double maxAbs = std::max(std::abs(double(minVal)), std::abs(double(maxVal)));
    // Upstream FluentQt::RealtimePlotWidget computes `for (qreal k = first; k <= last; ++k)`,
    // which stalls once |min / step| reaches 2^53. Guard well before double integer precision loss.
    return maxAbs < span * 1.0e12;
}

void ChartViewport::paintBasePlotSafe(QPaintEvent *event)
{
    if (isAxisRangeSafeForBasePlot(xMinimum(), xMaximum()) && isAxisRangeSafeForBasePlot(yMinimum(), yMaximum())) {
        RealtimePlotWidget::paintEvent(event);
        return;
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const bool dark = isDarkTheme();
    const QColor panelColor = dark ? QColor(32, 32, 32) : QColor(251, 251, 251);
    const QColor plotColor = dark ? QColor(26, 26, 26) : QColor(255, 255, 255);
    const QColor gridColor = dark ? QColor(255, 255, 255, 24) : QColor(0, 0, 0, 20);
    const QColor textColor = dark ? QColor(225, 225, 225) : QColor(50, 50, 50);

    painter.setPen(Qt::NoPen);
    painter.setBrush(panelColor);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);

    const QRectF plot = plotArea();
    if (plot.width() <= 2.0 || plot.height() <= 2.0) {
        return;
    }
    painter.setBrush(plotColor);
    painter.setPen(QPen(gridColor, 1.0));
    painter.drawRect(plot);

    const double xMin = double(xMinimum());
    const double xMax = double(xMaximum());
    const double yMin = double(yMinimum());
    const double yMax = double(yMaximum());
    const double xSpan = (std::isfinite(xMax - xMin) && (xMax - xMin) > 0.0) ? (xMax - xMin) : 1.0;
    const double ySpan = (std::isfinite(yMax - yMin) && (yMax - yMin) > 0.0) ? (yMax - yMin) : 1.0;

    // Integer-bounded min/max axis labels (guaranteed termination regardless of float magnitude).
    const QFontMetricsF fm(font());
    painter.setFont(font());
    painter.setPen(textColor);
    const auto fmtVal = [](double v) {
        return std::isfinite(v) ? QString::number(v, 'g', 6) : QStringLiteral("--");
    };
    painter.drawText(QRectF(4.0, plot.top() - fm.height() * 0.5, plot.left() - 10.0, fm.height()),
                     Qt::AlignRight | Qt::AlignVCenter, fmtVal(yMax));
    painter.drawText(QRectF(4.0, plot.bottom() - fm.height() * 0.5, plot.left() - 10.0, fm.height()),
                     Qt::AlignRight | Qt::AlignVCenter, fmtVal(yMin));
    painter.drawText(QRectF(plot.left() - 30.0, plot.bottom() + 6.0, 60.0, fm.height()),
                     Qt::AlignHCenter | Qt::AlignVCenter, fmtVal(xMin));
    painter.drawText(QRectF(plot.right() - 30.0, plot.bottom() + 6.0, 60.0, fm.height()),
                     Qt::AlignHCenter | Qt::AlignVCenter, fmtVal(xMax));

    painter.save();
    painter.setClipRect(plot.adjusted(1.0, 1.0, -1.0, -1.0));
    for (int i = 0; i < seriesCount(); ++i) {
        if (!isSeriesVisible(i)) {
            continue;
        }
        const QVector<QPointF> pts = points(i);
        if (pts.isEmpty()) {
            continue;
        }
        QPolygonF poly;
        poly.reserve(pts.size());
        for (const QPointF &pt : pts) {
            if (!std::isfinite(pt.x()) || !std::isfinite(pt.y())) {
                continue;
            }
            const qreal px = plot.left() + (double(pt.x()) - xMin) / xSpan * plot.width();
            const qreal py = plot.bottom() - (double(pt.y()) - yMin) / ySpan * plot.height();
            poly.append(QPointF(px, py));
        }
        const QColor color = seriesColor(i).isValid() ? seriesColor(i) : chartSeriesColor(i);
        if (poly.size() >= 2) {
            painter.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawPolyline(poly);
        } else if (poly.size() == 1) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawEllipse(poly.constFirst(), 2.5, 2.5);
        }
    }
    painter.restore();
}

void ChartViewport::paintEvent(QPaintEvent *event)
{
    paintBasePlotSafe(event);
}

void ChartViewport::drawCursor(QPainter &painter, const QRectF &plot, const QColor &color) const
{
    if (!m_cursor || *m_cursor < xMinimum() || *m_cursor > xMaximum())
        return;
    const qreal x = toPixelX(*m_cursor, plot);
    painter.setPen(QPen(color, 1, Qt::DashLine));
    painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
}

bool ChartViewport::onCursor(const QPointF &position) const
{
    const QRectF plot = plotArea();
    return m_cursor && plot.contains(position) && std::abs(position.x() - toPixelX(*m_cursor, plot)) <= 4;
}

void ChartViewport::placeCursor(qreal pixelX)
{
    const QRectF plot = plotArea();
    const qreal x = std::clamp(pixelX, plot.left(), plot.right());
    m_cursor = xMinimum() + (x - plot.left()) / std::max<qreal>(1, plot.width()) * (xMaximum() - xMinimum());
    update();
    if (cursorMoved)
        cursorMoved(*m_cursor);
}

void ChartViewport::mousePressEvent(QMouseEvent *event)
{
    const QPointF position = event->position();
    if (event->button() == Qt::LeftButton && onCursor(position)) {
        m_draggingCursor = true;
        event->accept();
        return;
    }
    m_legendToggledInPress = false;
    m_inMousePress = true;
    RealtimePlotWidget::mousePressEvent(event);
    m_inMousePress = false;
    m_clickPending = event->button() == Qt::LeftButton && !m_legendToggledInPress && plotArea().contains(position);
    m_pressPosition = position;
}

void ChartViewport::mouseMoveEvent(QMouseEvent *event)
{
    const QPointF position = event->position();
    if (!event->buttons().testFlag(Qt::LeftButton)) {
        m_draggingCursor = false;
        m_clickPending = false;
    }
    if (m_draggingCursor) {
        placeCursor(position.x());
        event->accept();
        return;
    }
    if (m_clickPending) {
        if ((position - m_pressPosition).manhattanLength() < QApplication::startDragDistance()) {
            event->accept();
            return;
        }
        m_clickPending = false;
    }
    if (event->buttons() == Qt::NoButton) {
        if (onCursor(position))
            setCursor(Qt::SizeHorCursor);
        else
            unsetCursor();
    }
    RealtimePlotWidget::mouseMoveEvent(event);
}

void ChartViewport::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_draggingCursor && event->button() == Qt::LeftButton) {
        m_draggingCursor = false;
        event->accept();
        return;
    }
    const bool click = m_clickPending && event->button() == Qt::LeftButton;
    m_clickPending = false;
    RealtimePlotWidget::mouseReleaseEvent(event);
    if (click)
        placeCursor(event->position().x());
}

void ChartViewport::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && plotArea().contains(event->position())) {
        m_clickPending = false;
        hideCursor();
        if (cursorCleared)
            cursorCleared();
    }
    RealtimePlotWidget::mouseDoubleClickEvent(event);
}

} // namespace fhmi
