#pragma once

#include "runtime/hmi_widget.h"

#include <QtCore/QJsonObject>
#include <QtCore/QRectF>
#include <QtGui/QImage>

#include <deque>
#include <optional>

namespace fhmi {

class VisionStreamClient;

class VisionViewWidget : public HmiWidget
{
    Q_OBJECT

  public:
    enum class Verdict
    {
        Wait,
        Ok,
        Ng,
    };

    VisionViewWidget(const WidgetMeta &meta, QWidget *parent = nullptr);
    ~VisionViewWidget() override;

    void applyBoundValue(const QVariant &value, const BindingEntry &binding) override;

    Verdict currentVerdict() const { return effectiveVerdict(); }
    QString verdictText() const { return verdictLabel(effectiveVerdict()); }
    QString currentSn() const { return m_snText; }
    std::optional<double> currentScore() const { return m_scoreValue; }
    QRectF currentNormalizedRoi() const;
    QImage currentFrame() const { return m_currentFrame; }
    bool hasLiveRuntimeFrame() const { return m_hasLiveRuntimeFrame; }
    QJsonObject buildOverlayJson(qint64 timestampMs = 0) const;

    static Verdict parseVerdict(const QVariant &value);
    static QString verdictCode(Verdict verdict);
    static QString verdictLabel(Verdict verdict);

    // Renders ROI, calibration crosshair, verdict badge, SN/score pills, and HUD onto rawFrame.
    // Static so it can be reused by VisionViewWidget, HistoryStore::exportFaultEvidenceBundle, and FaultRecorderView.
    static QImage renderAnnotatedImage(const QImage &rawFrame, const QJsonObject &overlay);

  protected:
    void apply() override;
    void onAttached() override;
    void onDetached() override;
    void bindingStatusChanged(BindingStatus status) override;
    void paintEvent(QPaintEvent *event) override;

  private:
    Verdict effectiveVerdict() const;
    void syncStreamState(bool active);
    void refreshStaticPreview();
    void refreshPointBindings();
    void onFrameReceived(const QImage &frame, qint64 timestampMs);
    void onStreamStatusChanged(const QString &status, bool connected, const QString &error);
    void pushFrameToFaultRecorder(const QImage &frame, qint64 timestampMs);
    double currentFps(qint64 nowMs) const;

    VisionStreamClient *m_stream = nullptr;
    QImage m_currentFrame;
    qint64 m_currentFrameTsMs = 0;
    bool m_hasLiveRuntimeFrame = false;
    QString m_streamStatus;
    QString m_streamError;
    bool m_streamConnected = false;

    bool m_hasBoundVerdict = false;
    Verdict m_boundVerdict = Verdict::Wait;
    bool m_hasResultPointVerdict = false;
    Verdict m_resultPointVerdict = Verdict::Wait;
    Verdict m_propVerdict = Verdict::Wait;
    bool m_hasAuxPointWarning = false;
    QString m_auxWarningStatus;
    QString m_auxWarningDetail;

    QString m_snText;
    std::optional<double> m_scoreValue;
    QString m_scoreText;

    double m_roiX = 0.22;
    double m_roiY = 0.22;
    double m_roiW = 0.56;
    double m_roiH = 0.56;

    std::deque<qint64> m_fpsTimestamps;
    qint64 m_lastFaultPushMs = 0;
};

using VisionWidget = VisionViewWidget;

} // namespace fhmi
