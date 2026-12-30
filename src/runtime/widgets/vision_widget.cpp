#include "runtime/widgets/vision_widget.h"

#include "core/binding.h"
#include "runtime/fault_recorder.h"
#include "runtime/project_data.h"
#include "runtime/runtime_context.h"
#include "runtime/vision_stream.h"
#include "runtime/widgets/display_widgets.h"

#include <FluentQtWidgets/Theme.h>

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtGui/QFontMetricsF>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <cmath>

namespace fhmi {
namespace {

constexpr qint64 kFaultPushMinIntervalMs = 200; // <= 5 Hz
constexpr int kFaultFrameMaxEdge = 960;
constexpr int kFaultFrameJpegQuality = 80;

QColor verdictAccentColor(VisionViewWidget::Verdict verdict)
{
    switch (verdict) {
    case VisionViewWidget::Verdict::Ok: return QColor(0x10, 0xB9, 0x81);
    case VisionViewWidget::Verdict::Ng: return QColor(0xEF, 0x44, 0x44);
    case VisionViewWidget::Verdict::Wait: return QColor(0x38, 0xBD, 0xF8);
    }
    return QColor(0x38, 0xBD, 0xF8);
}

QColor verdictBadgeBg(VisionViewWidget::Verdict verdict)
{
    switch (verdict) {
    case VisionViewWidget::Verdict::Ok: return QColor(0x05, 0x96, 0x69, 235);
    case VisionViewWidget::Verdict::Ng: return QColor(0xDC, 0x26, 0x26, 240);
    case VisionViewWidget::Verdict::Wait: return QColor(0x33, 0x41, 0x55, 220);
    }
    return QColor(0x33, 0x41, 0x55, 220);
}

QString formatScoreText(double value)
{
    if (!std::isfinite(value)) {
        return {};
    }
    if (value >= 0.0 && value <= 1.0) {
        return QString::number(value * 100.0, 'f', 1) + QLatin1Char('%');
    }
    return QString::number(value, 'f', 1) + QLatin1Char('%');
}

QRectF computeImageDrawRect(const QRectF &viewport, const QSize &imageSize, bool coverCrop, QRectF *sourceSubRect)
{
    if (imageSize.isEmpty() || viewport.width() <= 1.0 || viewport.height() <= 1.0) {
        if (sourceSubRect) {
            *sourceSubRect = QRectF();
        }
        return viewport;
    }
    const qreal imgW = qreal(imageSize.width());
    const qreal imgH = qreal(imageSize.height());
    const qreal vpW = viewport.width();
    const qreal vpH = viewport.height();
    const qreal imgAspect = imgW / imgH;
    const qreal vpAspect = vpW / vpH;

    if (!coverCrop) {
        if (sourceSubRect) {
            *sourceSubRect = QRectF(0.0, 0.0, imgW, imgH);
        }
        qreal drawW = vpW;
        qreal drawH = vpH;
        if (imgAspect > vpAspect) {
            drawH = vpW / imgAspect;
        } else {
            drawW = vpH * imgAspect;
        }
        const qreal dx = viewport.left() + (vpW - drawW) * 0.5;
        const qreal dy = viewport.top() + (vpH - drawH) * 0.5;
        return QRectF(dx, dy, drawW, drawH);
    }

    // Cover-crop ("铺满裁剪"): scale image to fill viewport, center-cropping overflow.
    if (imgAspect > vpAspect) {
        const qreal visibleImgW = imgH * vpAspect;
        const qreal sx = (imgW - visibleImgW) * 0.5;
        if (sourceSubRect) {
            *sourceSubRect = QRectF(sx, 0.0, visibleImgW, imgH);
        }
        const qreal scale = vpH / imgH;
        const qreal fullW = imgW * scale;
        return QRectF(viewport.left() - sx * scale, viewport.top(), fullW, vpH);
    }
    const qreal visibleImgH = imgW / vpAspect;
    const qreal sy = (imgH - visibleImgH) * 0.5;
    if (sourceSubRect) {
        *sourceSubRect = QRectF(0.0, sy, imgW, visibleImgH);
    }
    const qreal scale = vpW / imgW;
    const qreal fullH = imgH * scale;
    return QRectF(viewport.left(), viewport.top() - sy * scale, vpW, fullH);
}

void paintVisionOverlays(QPainter &p, const QRectF &viewport, const QRectF &imageRect, const QJsonObject &overlay)
{
    const VisionViewWidget::Verdict verdict =
        VisionViewWidget::parseVerdict(overlay.value(QStringLiteral("verdict")).toString());
    const QColor accent = verdictAccentColor(verdict);

    const bool showCrosshair = overlay.value(QStringLiteral("showCrosshair")).toBool(true);
    const bool roiEnabled = overlay.value(QStringLiteral("roiEnabled")).toBool(true);
    const bool showHud = overlay.value(QStringLiteral("showHud")).toBool(true);

    // 1. Calibration crosshair centered on the image rect.
    if (showCrosshair && imageRect.width() > 20.0 && imageRect.height() > 20.0) {
        p.save();
        p.setClipRect(viewport);
        const QPointF c = imageRect.center();
        QPen axisPen(QColor(148, 226, 255, 115), 1.0, Qt::DashLine);
        p.setPen(axisPen);
        p.drawLine(QPointF(viewport.left(), c.y()), QPointF(viewport.right(), c.y()));
        p.drawLine(QPointF(c.x(), viewport.top()), QPointF(c.x(), viewport.bottom()));

        p.setPen(QPen(QColor(226, 245, 255, 195), 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, 12.0, 12.0);
        p.drawLine(QPointF(c.x() - 18.0, c.y()), QPointF(c.x() - 6.0, c.y()));
        p.drawLine(QPointF(c.x() + 6.0, c.y()), QPointF(c.x() + 18.0, c.y()));
        p.drawLine(QPointF(c.x(), c.y() - 18.0), QPointF(c.x(), c.y() - 6.0));
        p.drawLine(QPointF(c.x(), c.y() + 6.0), QPointF(c.x(), c.y() + 18.0));
        p.restore();
    }

    // 2. ROI rectangle with corner brackets and label tab.
    if (roiEnabled && imageRect.width() > 16.0 && imageRect.height() > 16.0) {
        const double rx = std::clamp(overlay.value(QStringLiteral("roiX")).toDouble(0.22), 0.0, 1.0);
        const double ry = std::clamp(overlay.value(QStringLiteral("roiY")).toDouble(0.22), 0.0, 1.0);
        const double rw = std::clamp(overlay.value(QStringLiteral("roiW")).toDouble(0.56), 0.0, 1.0);
        const double rh = std::clamp(overlay.value(QStringLiteral("roiH")).toDouble(0.56), 0.0, 1.0);
        if (rw > 0.005 && rh > 0.005) {
            const qreal x0 = imageRect.left() + rx * imageRect.width();
            const qreal y0 = imageRect.top() + ry * imageRect.height();
            const qreal x1 = std::min(imageRect.right(), x0 + rw * imageRect.width());
            const qreal y1 = std::min(imageRect.bottom(), y0 + rh * imageRect.height());
            const QRectF roiRect = QRectF(QPointF(x0, y0), QPointF(x1, y1)).intersected(viewport.adjusted(2, 2, -2, -2));

            if (roiRect.width() > 6.0 && roiRect.height() > 6.0) {
                p.save();
                QColor fill = accent;
                fill.setAlpha(verdict == VisionViewWidget::Verdict::Ng ? 30 : 18);
                p.setBrush(fill);
                p.setPen(QPen(accent, 1.5, Qt::SolidLine));
                p.drawRect(roiRect);

                // Thick L-shaped corner brackets.
                const qreal bLen = std::min({14.0, roiRect.width() * 0.25, roiRect.height() * 0.25});
                p.setPen(QPen(accent.lighter(115), 2.5, Qt::SolidLine, Qt::SquareCap));
                const QPointF tl = roiRect.topLeft();
                const QPointF tr = roiRect.topRight();
                const QPointF bl = roiRect.bottomLeft();
                const QPointF br = roiRect.bottomRight();
                p.drawLine(tl, tl + QPointF(bLen, 0));
                p.drawLine(tl, tl + QPointF(0, bLen));
                p.drawLine(tr, tr + QPointF(-bLen, 0));
                p.drawLine(tr, tr + QPointF(0, bLen));
                p.drawLine(bl, bl + QPointF(bLen, 0));
                p.drawLine(bl, bl + QPointF(0, -bLen));
                p.drawLine(br, br + QPointF(-bLen, 0));
                p.drawLine(br, br + QPointF(0, -bLen));

                const QString roiLabel = overlay.value(QStringLiteral("roiLabel")).toString().trimmed();
                if (!roiLabel.isEmpty()) {
                    QFont lblFont = p.font();
                    lblFont.setPixelSize(11);
                    lblFont.setBold(true);
                    p.setFont(lblFont);
                    const QFontMetricsF fm(lblFont);
                    const qreal tabW = fm.horizontalAdvance(roiLabel) + 12.0;
                    const qreal tabH = fm.height() + 4.0;
                    const qreal tabY = (roiRect.top() - tabH >= viewport.top() + 26.0) ? (roiRect.top() - tabH)
                                                                                       : (roiRect.top() + 1.0);
                    const QRectF tabRect(roiRect.left(), tabY, tabW, tabH);
                    p.setPen(Qt::NoPen);
                    p.setBrush(accent);
                    p.drawRoundedRect(tabRect, 3.0, 3.0);
                    p.setPen(Qt::white);
                    p.drawText(tabRect, Qt::AlignCenter, roiLabel);
                }
                p.restore();
            }
        }
    }

    // 3. Top-right verdict pill (always visible so operator immediately sees OK / NG / 待检).
    {
        p.save();
        const QString badgeText = overlay.value(QStringLiteral("verdictText")).toString().isEmpty()
                                      ? VisionViewWidget::verdictLabel(verdict)
                                      : overlay.value(QStringLiteral("verdictText")).toString();
        QFont badgeFont = p.font();
        badgeFont.setPixelSize(12);
        badgeFont.setBold(true);
        p.setFont(badgeFont);
        const QFontMetricsF fm(badgeFont);
        const qreal pillW = std::max<qreal>(48.0, fm.horizontalAdvance(badgeText) + 18.0);
        const qreal pillH = 24.0;
        const QRectF pillRect(viewport.right() - pillW - 10.0, viewport.top() + 10.0, pillW, pillH);
        p.setPen(QPen(QColor(255, 255, 255, 55), 1.0));
        p.setBrush(verdictBadgeBg(verdict));
        p.drawRoundedRect(pillRect, pillH * 0.5, pillH * 0.5);
        p.setPen(Qt::white);
        p.drawText(pillRect, Qt::AlignCenter, badgeText);
        p.restore();
    }

    if (!showHud) {
        return;
    }

    // 4. Top-left camera title + stream status pill.
    {
        p.save();
        const QString title = overlay.value(QStringLiteral("title")).toString().trimmed();
        const QString status = overlay.value(QStringLiteral("status")).toString().trimmed();
        const bool connected = overlay.value(QStringLiteral("connected")).toBool(true);
        const bool hasError = !overlay.value(QStringLiteral("error")).toString().trimmed().isEmpty();

        QString headerText = title;
        if (!status.isEmpty()) {
            headerText = headerText.isEmpty() ? status : QStringLiteral("%1 · %2").arg(headerText, status);
        }
        if (!headerText.isEmpty()) {
            QFont hudFont = p.font();
            hudFont.setPixelSize(11);
            hudFont.setBold(true);
            p.setFont(hudFont);
            const QFontMetricsF fm(hudFont);
            const qreal maxW = std::max<qreal>(80.0, viewport.width() - 90.0);
            const QString elided = fm.elidedText(headerText, Qt::ElideRight, maxW - 26.0);
            const qreal pillW = std::min(maxW, fm.horizontalAdvance(elided) + 28.0);
            const qreal pillH = 24.0;
            const QRectF pillRect(viewport.left() + 10.0, viewport.top() + 10.0, pillW, pillH);

            p.setPen(QPen(QColor(255, 255, 255, 32), 1.0));
            p.setBrush(QColor(15, 23, 42, 185));
            p.drawRoundedRect(pillRect, 6.0, 6.0);

            const QColor dotColor = hasError ? QColor(0xEF, 0x44, 0x44)
                                             : (connected ? QColor(0x10, 0xB9, 0x81) : QColor(0xF5, 0x9E, 0x0B));
            p.setPen(Qt::NoPen);
            p.setBrush(dotColor);
            p.drawEllipse(QPointF(pillRect.left() + 11.0, pillRect.center().y()), 3.8, 3.8);

            p.setPen(QColor(0xF8, 0xFA, 0xFC));
            p.drawText(pillRect.adjusted(20.0, 0.0, -8.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, elided);
        }
        p.restore();
    }

    // 5. Bottom HUD bar: SN / score pills on the left, resolution / FPS / timestamp on the right.
    {
        p.save();
        const qreal barH = 28.0;
        const QRectF barRect(viewport.left(), viewport.bottom() - barH, viewport.width(), barH);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(15, 23, 42, 195));
        p.drawRect(barRect);
        p.setPen(QPen(QColor(255, 255, 255, 26), 1.0));
        p.drawLine(barRect.topLeft(), barRect.topRight());

        QFont hudFont = p.font();
        hudFont.setPixelSize(11);
        hudFont.setBold(false);
        p.setFont(hudFont);
        const QFontMetricsF fm(hudFont);

        qreal leftX = barRect.left() + 8.0;
        const auto drawPill = [&](const QString &label, const QColor &bg) {
            if (label.isEmpty() || leftX + 40.0 > barRect.right() - 80.0) {
                return;
            }
            const qreal pw = fm.horizontalAdvance(label) + 12.0;
            const QRectF pr(leftX, barRect.top() + 4.0, pw, barH - 8.0);
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(pr, 4.0, 4.0);
            p.setPen(QColor(0xF8, 0xFA, 0xFC));
            p.drawText(pr, Qt::AlignCenter, label);
            leftX += pw + 6.0;
        };

        const QString sn = overlay.value(QStringLiteral("sn")).toString().trimmed();
        const QString scoreText = overlay.value(QStringLiteral("scoreText")).toString().trimmed();
        if (!sn.isEmpty()) {
            drawPill(QStringLiteral("SN: ") + sn, QColor(51, 65, 85, 220));
        }
        if (!scoreText.isEmpty()) {
            drawPill(QCoreApplication::translate("fhmi", "置信度 %1").arg(scoreText), QColor(30, 64, 175, 200));
        }

        QStringList rightParts;
        const int imgW = overlay.value(QStringLiteral("width")).toInt(0);
        const int imgH = overlay.value(QStringLiteral("height")).toInt(0);
        if (imgW > 0 && imgH > 0) {
            rightParts.append(QStringLiteral("%1×%2").arg(imgW).arg(imgH));
        }
        const double fps = overlay.value(QStringLiteral("fps")).toDouble(0.0);
        if (fps > 0.05) {
            rightParts.append(QStringLiteral("%1 FPS").arg(QString::number(fps, 'f', 1)));
        }
        const qint64 tsMs = overlay.value(QStringLiteral("timestampMs")).toVariant().toLongLong();
        if (tsMs > 0) {
            rightParts.append(QDateTime::fromMSecsSinceEpoch(tsMs).toString(QStringLiteral("HH:mm:ss.zzz")));
        }

        const QString rightText = rightParts.join(QStringLiteral(" · "));
        if (!rightText.isEmpty()) {
            const qreal avail = std::max<qreal>(0.0, barRect.right() - leftX - 8.0);
            const QString elided = fm.elidedText(rightText, Qt::ElideLeft, avail);
            p.setPen(QColor(203, 213, 225));
            p.drawText(QRectF(leftX, barRect.top(), avail, barH), Qt::AlignRight | Qt::AlignVCenter, elided);
        }
        p.restore();
    }
}

} // namespace

VisionViewWidget::VisionViewWidget(const WidgetMeta &meta, QWidget *parent) : HmiWidget(meta, parent)
{
    m_stream = new VisionStreamClient(this);
    connect(m_stream, &VisionStreamClient::frameReady, this, &VisionViewWidget::onFrameReceived);
    connect(m_stream, &VisionStreamClient::statusChanged, this, &VisionViewWidget::onStreamStatusChanged);
    connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
            [this]() { update(); });
}

VisionViewWidget::~VisionViewWidget()
{
    if (m_stream) {
        m_stream->stop();
    }
}

VisionViewWidget::Verdict VisionViewWidget::parseVerdict(const QVariant &value)
{
    if (!value.isValid() || value.isNull()) {
        return Verdict::Wait;
    }
    if (value.typeId() == QMetaType::Bool) {
        return value.toBool() ? Verdict::Ok : Verdict::Ng;
    }
    const auto parseNumericVerdict = [](double num) -> Verdict {
        if (!std::isfinite(num)) {
            return Verdict::Wait;
        }
        if (std::abs(num - 1.0) < 1e-6) {
            return Verdict::Ok;
        }
        if (std::abs(num - 2.0) < 1e-6) {
            return Verdict::Ng;
        }
        return Verdict::Wait;
    };
    if (value.typeId() == QMetaType::Int || value.typeId() == QMetaType::UInt ||
        value.typeId() == QMetaType::LongLong || value.typeId() == QMetaType::ULongLong ||
        value.typeId() == QMetaType::Short || value.typeId() == QMetaType::UShort ||
        value.typeId() == QMetaType::Double || value.typeId() == QMetaType::Float) {
        return parseNumericVerdict(value.toDouble());
    }

    const QString s = value.toString().trimmed();
    if (s.isEmpty()) {
        return Verdict::Wait;
    }
    const QString upper = s.toUpper();
    if (upper == QLatin1String("OK") || upper == QLatin1String("PASS") || upper == QLatin1String("TRUE") ||
        upper == QLatin1String("1") || s == QStringLiteral("合格")) { // i18n: value
        return Verdict::Ok;
    }
    if (upper == QLatin1String("NG") || upper == QLatin1String("FAIL") || upper == QLatin1String("FALSE") ||
        upper == QLatin1String("2") || s == QStringLiteral("不合格")) { // i18n: value
        return Verdict::Ng;
    }
    if (upper == QLatin1String("WAIT") || upper == QLatin1String("0") || s == QStringLiteral("待检")) { // i18n: value
        return Verdict::Wait;
    }
    bool ok = false;
    const double num = s.toDouble(&ok);
    if (ok) {
        return parseNumericVerdict(num);
    }
    return Verdict::Wait;
}

QString VisionViewWidget::verdictCode(Verdict verdict)
{
    switch (verdict) {
    case Verdict::Ok: return QStringLiteral("OK");
    case Verdict::Ng: return QStringLiteral("NG");
    case Verdict::Wait: return QStringLiteral("WAIT");
    }
    return QStringLiteral("WAIT");
}

QString VisionViewWidget::verdictLabel(Verdict verdict)
{
    switch (verdict) {
    case Verdict::Ok: return QStringLiteral("OK");
    case Verdict::Ng: return QStringLiteral("NG");
    case Verdict::Wait: return QCoreApplication::translate("fhmi", "待检");
    }
    return QCoreApplication::translate("fhmi", "待检");
}

VisionViewWidget::Verdict VisionViewWidget::effectiveVerdict() const
{
    if (m_hasResultPointVerdict) {
        return m_resultPointVerdict;
    }
    if (m_hasBoundVerdict) {
        return m_boundVerdict;
    }
    return m_propVerdict;
}

QRectF VisionViewWidget::currentNormalizedRoi() const
{
    return QRectF(m_roiX, m_roiY, m_roiW, m_roiH);
}

QJsonObject VisionViewWidget::buildOverlayJson(qint64 timestampMs) const
{
    const Verdict verdict = effectiveVerdict();
    QJsonObject obj;
    obj.insert(QStringLiteral("cameraId"), property("fhmiWidgetId").toString());
    obj.insert(QStringLiteral("title"), text("title"));
    obj.insert(QStringLiteral("verdict"), verdictCode(verdict));
    obj.insert(QStringLiteral("verdictText"), verdictLabel(verdict));
    obj.insert(QStringLiteral("sn"), m_snText);
    if (m_scoreValue.has_value()) {
        obj.insert(QStringLiteral("score"), *m_scoreValue);
    }
    obj.insert(QStringLiteral("scoreText"), m_scoreText);
    obj.insert(QStringLiteral("showHud"), flag("showHud"));
    obj.insert(QStringLiteral("showCrosshair"), flag("showCrosshair"));
    obj.insert(QStringLiteral("roiEnabled"), flag("roiEnabled"));
    obj.insert(QStringLiteral("roiLabel"), text("roiLabel"));
    obj.insert(QStringLiteral("roiX"), m_roiX);
    obj.insert(QStringLiteral("roiY"), m_roiY);
    obj.insert(QStringLiteral("roiW"), m_roiW);
    obj.insert(QStringLiteral("roiH"), m_roiH);
    obj.insert(QStringLiteral("status"), m_streamStatus);
    obj.insert(QStringLiteral("connected"), m_streamConnected);
    obj.insert(QStringLiteral("error"), m_streamError);
    obj.insert(QStringLiteral("width"), m_currentFrame.width());
    obj.insert(QStringLiteral("height"), m_currentFrame.height());
    const qint64 effectiveTs = timestampMs > 0 ? timestampMs : m_currentFrameTsMs;
    obj.insert(QStringLiteral("timestampMs"), effectiveTs);
    obj.insert(QStringLiteral("fps"), currentFps(effectiveTs));
    return obj;
}

QImage VisionViewWidget::renderAnnotatedImage(const QImage &rawFrame, const QJsonObject &overlay)
{
    QImage canvas;
    QJsonObject effectiveOverlay = overlay;
    if (rawFrame.isNull()) {
        const QString corruptMsg = QCoreApplication::translate("fhmi", "关键帧图像已损坏或无法解码");
        canvas = QImage(640, 400, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(QColor(0x18, 0x1A, 0x1F));
        QPainter errPainter(&canvas);
        errPainter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        const QRectF slateRect(20.0, 46.0, qreal(canvas.width()) - 40.0, qreal(canvas.height()) - 86.0);
        errPainter.setPen(QPen(QColor(0xEF, 0x44, 0x44, 220), 2.0, Qt::DashLine));
        errPainter.setBrush(QColor(0xEF, 0x44, 0x44, 20));
        errPainter.drawRoundedRect(slateRect, 8.0, 8.0);
        QFont errFont = errPainter.font();
        errFont.setPixelSize(16);
        errFont.setBold(true);
        errPainter.setFont(errFont);
        errPainter.setPen(QColor(0xFC, 0xA5, 0xA5));
        errPainter.drawText(slateRect.adjusted(20.0, 12.0, -20.0, -12.0), Qt::AlignCenter | Qt::TextWordWrap,
                            corruptMsg);
        effectiveOverlay.insert(QStringLiteral("showCrosshair"), false);
        effectiveOverlay.insert(QStringLiteral("roiEnabled"), false);
        effectiveOverlay.insert(QStringLiteral("connected"), false);
        effectiveOverlay.insert(QStringLiteral("error"), corruptMsg);
    } else {
        canvas = rawFrame.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (canvas.format() != QImage::Format_ARGB32_Premultiplied) {
            canvas = canvas.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        }
    }

    if (effectiveOverlay.value(QStringLiteral("width")).toInt(0) <= 0) {
        effectiveOverlay.insert(QStringLiteral("width"), canvas.width());
    }
    if (effectiveOverlay.value(QStringLiteral("height")).toInt(0) <= 0) {
        effectiveOverlay.insert(QStringLiteral("height"), canvas.height());
    }

    QPainter p(&canvas);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    const QRectF bounds(0.0, 0.0, qreal(canvas.width()), qreal(canvas.height()));
    paintVisionOverlays(p, bounds, bounds, effectiveOverlay);
    return canvas;
}

void VisionViewWidget::apply()
{
    m_propVerdict = parseVerdict(prop("verdict").toVariant());
    m_roiX = std::clamp(real("roiX"), 0.0, 1.0);
    m_roiY = std::clamp(real("roiY"), 0.0, 1.0);
    m_roiW = std::clamp(real("roiW"), 0.0, 1.0);
    m_roiH = std::clamp(real("roiH"), 0.0, 1.0);

    VisionStreamClient::Config cfg;
    cfg.sourceMode = text("sourceMode");
    cfg.sourceUrl = text("sourceUrl");
    cfg.assetBaseDir = assetBaseDir();
    cfg.pollIntervalMs = integer("pollIntervalMs");
    cfg.restrictLocalToBaseDir = (isLive() && context() && context()->isSelfCheck());
    m_stream->configure(cfg);

    if (isLive()) {
        refreshPointBindings();
        syncStreamState(context()->isActive());
    } else {
        m_stream->stop();
        refreshStaticPreview();
    }
    update();
}

void VisionViewWidget::onAttached()
{
    // RuntimeSurface registers widget bindings (setting Waiting status) before attach();
    // preserve m_hasBoundVerdict when already bound so Waiting direct bindings never fall back to static "OK".
    if (isBound()) {
        if (bindingStatus() != BindingStatus::Live) {
            m_hasBoundVerdict = true;
            m_boundVerdict = Verdict::Wait;
        }
    } else {
        m_hasBoundVerdict = false;
        m_boundVerdict = Verdict::Wait;
    }
    m_hasResultPointVerdict = false;
    m_resultPointVerdict = Verdict::Wait;
    m_hasAuxPointWarning = false;
    m_auxWarningStatus.clear();
    m_auxWarningDetail.clear();
    m_hasLiveRuntimeFrame = false;
    m_lastFaultPushMs = 0;
    m_fpsTimestamps.clear();

    if (context() && context()->projectData()) {
        live(connect(context()->projectData(), &ProjectData::valuesChanged, this,
                     [this](const Message &) { refreshPointBindings(); }));
    }
    if (context()) {
        live(connect(context(), &RuntimeContext::activeChanged, this,
                     [this](bool active) {
                         refreshPointBindings();
                         syncStreamState(active);
                     }));
        if (context()->faultRecorder()) {
            live(connect(context()->faultRecorder(), &FaultRecorder::stateChanged, this, [this]() {
                if (context() && context()->faultRecorder() && context()->faultRecorder()->isArmed() &&
                    m_hasLiveRuntimeFrame && !m_currentFrame.isNull() && m_currentFrameTsMs > 0) {
                    pushFrameToFaultRecorder(m_currentFrame, m_currentFrameTsMs);
                }
            }));
        }
    }

    refreshPointBindings();
    syncStreamState(context() && context()->isActive());
}

void VisionViewWidget::onDetached()
{
    m_stream->stop();
    m_hasLiveRuntimeFrame = false;
    m_hasBoundVerdict = false;
    m_boundVerdict = Verdict::Wait;
    m_hasResultPointVerdict = false;
    m_resultPointVerdict = Verdict::Wait;
    m_snText.clear();
    m_scoreValue.reset();
    m_scoreText.clear();
    m_fpsTimestamps.clear();
    m_lastFaultPushMs = 0;
    if (!isBound() || m_hasAuxPointWarning) {
        setBindingProblem({});
    }
    m_hasAuxPointWarning = false;
    m_auxWarningStatus.clear();
    m_auxWarningDetail.clear();
}

void VisionViewWidget::bindingStatusChanged(BindingStatus status)
{
    if (status == BindingStatus::Unbound) {
        m_hasBoundVerdict = false;
        m_boundVerdict = Verdict::Wait;
    } else if (status != BindingStatus::Live) {
        // Non-live primary bindings (Waiting / Stale) must never stay frozen on OK or fall back to static "OK".
        m_boundVerdict = Verdict::Wait;
        m_hasBoundVerdict = true;
        m_hasAuxPointWarning = false;
    }
    if (m_stream) {
        m_stream->setSyntheticDefect(effectiveVerdict() == Verdict::Ng);
    }
    if (!isLive() || (context() && context()->isSelfCheck())) {
        refreshStaticPreview();
    }
    update();
}

void VisionViewWidget::applyBoundValue(const QVariant &value, const BindingEntry &)
{
    if (value.isValid() && !value.isNull()) {
        m_boundVerdict = parseVerdict(value);
        m_hasBoundVerdict = true;
        // RuntimeContext clears the primary binding badge before delivering a live value;
        // restore any active auxiliary point quality warning if present.
        if (bindingStatus() == BindingStatus::Live && !m_auxWarningStatus.isEmpty()) {
            setBindingProblem(m_auxWarningStatus, m_auxWarningDetail);
            m_hasAuxPointWarning = true;
        }
    } else if (isBound()) {
        m_boundVerdict = Verdict::Wait;
        m_hasBoundVerdict = true;
        m_hasAuxPointWarning = false;
    } else {
        m_boundVerdict = Verdict::Wait;
        m_hasBoundVerdict = false;
    }
    const bool isNg = (effectiveVerdict() == Verdict::Ng);
    m_stream->setSyntheticDefect(isNg);
    if (!isLive() || (context() && context()->isSelfCheck())) {
        refreshStaticPreview();
    }
    update();
}

void VisionViewWidget::syncStreamState(bool active)
{
    if (!isLive() || !context() || context()->isSelfCheck()) {
        m_stream->stop();
        refreshStaticPreview();
        update();
        return;
    }

    m_stream->setSyntheticDefect(effectiveVerdict() == Verdict::Ng);
    if (active) {
        if (!m_stream->isRunning()) {
            m_stream->start();
        }
    } else {
        m_stream->stop();
        refreshStaticPreview();
    }
    update();
}

void VisionViewWidget::refreshStaticPreview()
{
    const QString mode = text("sourceMode").trimmed();
    const QString url = text("sourceUrl").trimmed();
    const bool isSelfCheck = (isLive() && context() && context()->isSelfCheck());
    QImage preview;
    if (mode == QStringLiteral("本地图像/测试源") && !url.isEmpty() && // i18n: value
        url.compare(QStringLiteral("sim://inspection"), Qt::CaseInsensitive) != 0) {
        preview = loadSafeLocalRasterImage(url, assetBaseDir(), isSelfCheck);
    }

    if (preview.isNull()) {
        preview = VisionStreamClient::renderSyntheticInspectionFrame(0, 0, effectiveVerdict() == Verdict::Ng);
    }
    m_currentFrame = preview;
    m_currentFrameTsMs = 0;
    m_hasLiveRuntimeFrame = false;
    if (isSelfCheck) {
        m_streamStatus = tr("自检静态预览");
        m_streamConnected = true;
        m_streamError.clear();
    } else if (!isLive()) {
        m_streamStatus = tr("设计预览");
        m_streamConnected = true;
        m_streamError.clear();
    }
}

void VisionViewWidget::refreshPointBindings()
{
    if (!isLive() || !context() || !context()->projectData()) {
        return;
    }
    ProjectData *data = context()->projectData();

    QString qualityWarningStatus;
    QString qualityWarningDetail;
    const auto noteQuality = [&](const QString &ptName, const DataPointSample &sample) {
        if (qualityWarningStatus.isEmpty() && sample.quality != DataQuality::Current &&
            sample.quality != DataQuality::Waiting) {
            qualityWarningStatus = dataQualityText(sample.quality);
            qualityWarningDetail =
                sample.detail.isEmpty() ? ptName : QStringLiteral("%1 · %2").arg(ptName, sample.detail);
        }
    };

    const QString resultPt = text("resultPoint").trimmed();
    if (!resultPt.isEmpty()) {
        const DataPointSample sample = data->sample(resultPt);
        if (sample.quality == DataQuality::Current && sample.value.isValid() && !sample.value.isNull()) {
            m_resultPointVerdict = parseVerdict(sample.value);
        } else {
            m_resultPointVerdict = Verdict::Wait;
            noteQuality(resultPt, sample);
        }
        m_hasResultPointVerdict = true;
    } else {
        m_hasResultPointVerdict = false;
        m_resultPointVerdict = Verdict::Wait;
    }

    const QString snPt = text("snPoint").trimmed();
    if (!snPt.isEmpty()) {
        const DataPointSample sample = data->sample(snPt);
        if (sample.quality == DataQuality::Current && sample.value.isValid() && !sample.value.isNull()) {
            m_snText = displayString(sample.value);
        } else {
            m_snText.clear();
            noteQuality(snPt, sample);
        }
    } else {
        m_snText.clear();
    }

    const QString scorePt = text("scorePoint").trimmed();
    if (!scorePt.isEmpty()) {
        const DataPointSample sample = data->sample(scorePt);
        if (sample.quality == DataQuality::Current && sample.value.isValid() && !sample.value.isNull()) {
            const auto val = bindingFloat(sample.value);
            if (val.has_value() && std::isfinite(*val)) {
                m_scoreValue = *val;
                m_scoreText = formatScoreText(*val);
            } else {
                m_scoreValue.reset();
                m_scoreText.clear();
            }
        } else {
            m_scoreValue.reset();
            m_scoreText.clear();
            noteQuality(scorePt, sample);
        }
    } else {
        m_scoreValue.reset();
        m_scoreText.clear();
    }

    m_roiX = std::clamp(real("roiX"), 0.0, 1.0);
    m_roiY = std::clamp(real("roiY"), 0.0, 1.0);
    m_roiW = std::clamp(real("roiW"), 0.0, 1.0);
    m_roiH = std::clamp(real("roiH"), 0.0, 1.0);

    const auto applyRoiPoint = [&](const char *propName, double &target) {
        const QString pt = text(propName).trimmed();
        if (pt.isEmpty()) {
            return;
        }
        const DataPointSample sample = data->sample(pt);
        if (sample.quality != DataQuality::Current || !sample.value.isValid() || sample.value.isNull()) {
            noteQuality(pt, sample);
            return;
        }
        if (const auto val = bindingFloat(sample.value); val.has_value() && std::isfinite(*val)) {
            target = std::clamp(*val, 0.0, 1.0);
        }
    };
    applyRoiPoint("roiXPoint", m_roiX);
    applyRoiPoint("roiYPoint", m_roiY);
    applyRoiPoint("roiWPoint", m_roiW);
    applyRoiPoint("roiHPoint", m_roiH);

    m_auxWarningStatus = qualityWarningStatus;
    m_auxWarningDetail = qualityWarningDetail;
    if (!isBound()) {
        setBindingProblem(qualityWarningStatus, qualityWarningDetail);
        m_hasAuxPointWarning = !qualityWarningStatus.isEmpty();
    } else if (bindingStatus() == BindingStatus::Live) {
        if (!qualityWarningStatus.isEmpty()) {
            setBindingProblem(qualityWarningStatus, qualityWarningDetail);
            m_hasAuxPointWarning = true;
        } else if (m_hasAuxPointWarning) {
            setBindingProblem({});
            m_hasAuxPointWarning = false;
        }
    }

    const bool isNg = (effectiveVerdict() == Verdict::Ng);
    m_stream->setSyntheticDefect(isNg);
    if (context()->isSelfCheck()) {
        refreshStaticPreview();
    }
    update();
}

void VisionViewWidget::onFrameReceived(const QImage &frame, qint64 timestampMs)
{
    if (frame.isNull()) {
        return;
    }
    m_currentFrame = frame;
    m_currentFrameTsMs = timestampMs;
    m_hasLiveRuntimeFrame = true;

    m_fpsTimestamps.push_back(timestampMs);
    while (!m_fpsTimestamps.empty() && (timestampMs - m_fpsTimestamps.front() > 1500 || m_fpsTimestamps.size() > 60)) {
        m_fpsTimestamps.pop_front();
    }

    pushFrameToFaultRecorder(frame, timestampMs);
    update();
}

void VisionViewWidget::onStreamStatusChanged(const QString &status, bool connected, const QString &error)
{
    m_streamStatus = status;
    m_streamConnected = connected;
    m_streamError = error;
    if (!connected) {
        m_hasLiveRuntimeFrame = false;
    }
    update();
}

void VisionViewWidget::pushFrameToFaultRecorder(const QImage &frame, qint64 timestampMs)
{
    if (!flag("recordToFault") || !isLive() || !context() || context()->isSelfCheck()) {
        return;
    }
    FaultRecorder *recorder = context()->faultRecorder();
    if (!recorder || !recorder->isArmed()) {
        return;
    }
    if (m_lastFaultPushMs > 0 && timestampMs >= m_lastFaultPushMs &&
        (timestampMs - m_lastFaultPushMs) < kFaultPushMinIntervalMs) {
        return;
    }
    m_lastFaultPushMs = timestampMs;

    QImage scaled = frame;
    if (scaled.width() > kFaultFrameMaxEdge || scaled.height() > kFaultFrameMaxEdge) {
        scaled = scaled.scaled(kFaultFrameMaxEdge, kFaultFrameMaxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }

    QByteArray jpegBytes;
    {
        QBuffer buf(&jpegBytes);
        if (!buf.open(QIODevice::WriteOnly) || !scaled.save(&buf, "JPG", kFaultFrameJpegQuality)) {
            return;
        }
    }

    QString camId = property("fhmiWidgetId").toString().trimmed();
    if (camId.isEmpty()) {
        camId = objectName().trimmed();
    }
    if (camId.isEmpty()) {
        camId = QStringLiteral("vision_camera");
    }
    QString camTitle = text("title").trimmed();
    if (camTitle.isEmpty()) {
        camTitle = camId;
    }

    QJsonObject overlay = buildOverlayJson(timestampMs);
    overlay.insert(QStringLiteral("cameraId"), camId);
    overlay.insert(QStringLiteral("width"), scaled.width());
    overlay.insert(QStringLiteral("height"), scaled.height());
    const QString overlayJson = QString::fromUtf8(QJsonDocument(overlay).toJson(QJsonDocument::Compact));

    recorder->pushVisionFrame(camId, camTitle, timestampMs, jpegBytes, scaled.width(), scaled.height(), overlayJson);
}

double VisionViewWidget::currentFps(qint64 nowMs) const
{
    if (m_fpsTimestamps.size() < 2) {
        return 0.0;
    }
    const qint64 spanMs = std::max<qint64>(1, (nowMs > 0 ? nowMs : m_fpsTimestamps.back()) - m_fpsTimestamps.front());
    return double(m_fpsTimestamps.size() - 1) * 1000.0 / double(spanMs);
}

void VisionViewWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);

    const QRectF bounds = QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0);
    if (bounds.width() <= 2.0 || bounds.height() <= 2.0) {
        return;
    }

    const bool dark = isDarkTheme();
    const Verdict verdict = effectiveVerdict();
    constexpr qreal kRadius = 8.0;

    QPainterPath clipPath;
    clipPath.addRoundedRect(bounds, kRadius, kRadius);

    // Viewport canvas background.
    p.save();
    p.setClipPath(clipPath);
    p.fillRect(bounds, dark ? QColor(0x0E, 0x11, 0x17) : QColor(0x14, 0x19, 0x23));

    const bool coverCrop = (text("aspectMode") == QStringLiteral("铺满裁剪")); // i18n: value
    QRectF imageRect = bounds;
    if (!m_currentFrame.isNull()) {
        QRectF srcRect;
        imageRect = computeImageDrawRect(bounds, m_currentFrame.size(), coverCrop, &srcRect);
        if (coverCrop) {
            p.drawImage(bounds, m_currentFrame, srcRect);
        } else {
            p.drawImage(imageRect, m_currentFrame);
        }
    } else {
        p.setPen(QColor(148, 163, 184));
        const QString msg = m_streamError.isEmpty() ? tr("等待视觉画面...") : m_streamError;
        p.drawText(bounds.adjusted(16, 36, -16, -36), Qt::AlignCenter | Qt::TextWordWrap, msg);
    }

    // Paint crosshair, ROI, verdict badge, and HUD overlays.
    paintVisionOverlays(p, bounds, imageRect, buildOverlayJson(m_currentFrameTsMs));
    p.restore();

    // Subtle Fluent outer border tinted by verdict (emerald OK, crimson NG).
    QColor borderColor = dark ? QColor(255, 255, 255, 32) : QColor(0, 0, 0, 32);
    qreal borderWidth = 1.0;
    if (verdict == Verdict::Ok) {
        borderColor = QColor(0x10, 0xB9, 0x81, 215);
        borderWidth = 1.6;
    } else if (verdict == Verdict::Ng) {
        borderColor = QColor(0xEF, 0x44, 0x44, 235);
        borderWidth = 2.0;
    }
    p.setPen(QPen(borderColor, borderWidth));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(bounds, kRadius, kRadius);
}

} // namespace fhmi
