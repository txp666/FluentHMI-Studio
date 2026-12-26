#include "studio/point_simulator_view.h"

#include "core/binding.h"
#include "core/project_logic.h"
#include "runtime/point_simulator.h"
#include "runtime/project_data.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/CardWidget.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>
#include <FluentQtWidgets/Window/FluentTitleBar.h>
#include <FluentQtWidgets/Window/FluentWindow.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QHideEvent>
#include <QtGui/QScreen>
#include <QtGui/QShowEvent>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fhmi {
namespace {

constexpr int kLiveRefreshIntervalMs = 200;

QHash<PointSimulator *, QPointer<QWidget>> &openSimulators()
{
    static QHash<PointSimulator *, QPointer<QWidget>> windows;
    return windows;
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

QVariant parseUserValue(const QString &text)
{
    const QString trimmed = text.trimmed();
    bool intOk = false;
    const qlonglong intVal = trimmed.toLongLong(&intOk);
    if (intOk) {
        if (intVal >= std::numeric_limits<int>::min() && intVal <= std::numeric_limits<int>::max()) {
            return QVariant(int(intVal));
        }
        return QVariant::fromValue(intVal);
    }
    bool dblOk = false;
    const double dblVal = trimmed.toDouble(&dblOk);
    if (dblOk && std::isfinite(dblVal)) {
        return QVariant(dblVal);
    }
    return QVariant(trimmed);
}

QStringList parseEnumValues(const QString &text)
{
    QString normalized = text;
    normalized.replace(QChar(0xFF0C), QLatin1Char(','));
    const QStringList parts = normalized.split(QLatin1Char(','), Qt::SkipEmptyParts);
    QStringList cleaned;
    cleaned.reserve(parts.size());
    for (const QString &part : parts) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty()) {
            cleaned.append(trimmed);
        }
    }
    return cleaned;
}

QString formatNumberClean(double value)
{
    if (!std::isfinite(value)) {
        return QStringLiteral("0");
    }
    const double rounded = std::round(value);
    if (std::abs(value - rounded) < 1e-9 && std::abs(rounded) < 1e15) {
        return QString::number(qint64(rounded));
    }
    return QString::number(value, 'g', 12);
}

struct PointRowMeta
{
    QString name;
    QString group;
    QString unit;
    int decimals = -1;
};

class PointSimulatorWindow : public FluentQt::FluentWidget
{
  public:
    PointSimulatorWindow(const QJsonObject &logic, PointSimulator *simulator, QWidget *host)
        : FluentQt::FluentWidget(nullptr), m_simulator(simulator), m_data(simulator ? simulator->projectData() : nullptr)
    {
        setObjectName(QStringLiteral("pointSimulatorWindow"));
        setAttribute(Qt::WA_DeleteOnClose);
        setMicaEffectEnabled(FluentQt::FluentConfig::instance()->isMicaEnabled());
        setWindowTitle(tr("数据点模拟器"));
        setWindowIcon(host && !host->windowIcon().isNull() ? host->windowIcon()
                                                           : QIcon(QStringLiteral(":/fluenthmi/logo.png")));
        titleBar()->raise();

        if (host) {
            new HostCloseWatcher(host, this);
        }

        buildUi(logic);
        bindSignals();
        syncSafetyBar();
        refreshAllRows();
        loadSelectedPointToEditor();

        QSize size(1080, 660);
        if (QScreen *screen = host && host->screen() ? host->screen() : QGuiApplication::primaryScreen()) {
            const QRect avail = screen->availableGeometry();
            size = size.boundedTo(avail.size() * 0.9);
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

  protected:
    void showEvent(QShowEvent *event) override
    {
        FluentQt::FluentWidget::showEvent(event);
        refreshLiveValues();
        if (!m_refreshTimer->isActive()) {
            m_refreshTimer->start();
        }
    }

    void hideEvent(QHideEvent *event) override
    {
        m_refreshTimer->stop();
        FluentQt::FluentWidget::hideEvent(event);
    }

  private:
    void buildUi(const QJsonObject &logic)
    {
        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(20, titleBar()->height() + 12, 20, 20);
        root->setSpacing(12);

        // Top safety bar
        auto *safetyCard = new FluentQt::SimpleCardWidget(this);
        auto *safetyLayout = new QHBoxLayout(safetyCard);
        safetyLayout->setContentsMargins(14, 10, 14, 10);
        safetyLayout->setSpacing(14);

        m_writeIsolationCheck = new FluentQt::CheckBox(tr("隔离真实设备写入（推荐）"), safetyCard);
        m_writeIsolationCheck->setObjectName(QStringLiteral("simWriteIsolationCheck"));

        m_loopbackCheck = new FluentQt::CheckBox(tr("拦截点位写入时回环到手动模拟值"), safetyCard);
        m_loopbackCheck->setObjectName(QStringLiteral("simLoopbackCheck"));

        m_activeCountLabel = new FluentQt::CaptionLabel(safetyCard);
        m_activeCountLabel->setObjectName(QStringLiteral("simActiveCountLabel"));

        m_stopAllButton = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Pause),
                                                   tr("全部停止模拟"), safetyCard);
        m_stopAllButton->setObjectName(QStringLiteral("simStopAllButton"));

        safetyLayout->addWidget(m_writeIsolationCheck);
        safetyLayout->addWidget(m_loopbackCheck);
        safetyLayout->addStretch(1);
        safetyLayout->addWidget(m_activeCountLabel);
        safetyLayout->addWidget(m_stopAllButton);
        root->addWidget(safetyCard);

        // Main splitter
        auto *splitter = new QSplitter(Qt::Horizontal, this);
        splitter->setChildrenCollapsible(false);
        root->addWidget(splitter, 1);

        // Left pane: search + group filter + points table
        auto *leftPane = new QWidget(splitter);
        auto *leftLayout = new QVBoxLayout(leftPane);
        leftLayout->setContentsMargins(0, 0, 8, 0);
        leftLayout->setSpacing(10);

        auto *filterBar = new QHBoxLayout;
        filterBar->setSpacing(8);
        m_groupFilter = new FluentQt::ComboBox(leftPane);
        m_groupFilter->setObjectName(QStringLiteral("simGroupFilter"));
        m_groupFilter->setAccessibleName(tr("分类"));
        m_groupFilter->addItem(tr("全部分类"));

        m_searchEdit = new FluentQt::LineEdit(leftPane);
        m_searchEdit->setObjectName(QStringLiteral("simSearchEdit"));
        m_searchEdit->setPlaceholderText(tr("搜索数据点名称或分类"));
        m_searchEdit->setClearButtonEnabled(true);

        filterBar->addWidget(m_groupFilter);
        filterBar->addWidget(m_searchEdit, 1);
        leftLayout->addLayout(filterBar);

        m_table = new FluentQt::TableWidget(leftPane);
        m_table->setObjectName(QStringLiteral("simPointsTable"));
        configureTablePanel(m_table, 36);
        enableHorizontalWheelScroll(m_table);
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setColumnCount(5);
        m_table->setHorizontalHeaderLabels(
            {tr("数据点"), tr("分类"), tr("模拟模式"), tr("当前值"), tr("质量")});

        const QJsonArray points = logic.value(QStringLiteral("points")).toArray();
        m_rows.reserve(points.size());
        m_table->setRowCount(int(points.size()));
        for (qsizetype row = 0; row < points.size(); ++row) {
            const QJsonObject point = points.at(row).toObject();
            PointRowMeta meta;
            meta.name = point.value(QStringLiteral("name")).toString();
            meta.group = dataPointGroup(point);
            meta.unit = point.value(QStringLiteral("unit")).toString();
            meta.decimals = dataPointDecimals(point);
            m_rows.append(std::move(meta));
            for (int col = 0; col < m_table->columnCount(); ++col) {
                m_table->setItem(int(row), col, new QTableWidgetItem);
            }
        }

        const QStringList groups = dataPointGroups(logic);
        if (!groups.isEmpty() &&
            std::any_of(m_rows.cbegin(), m_rows.cend(), [](const PointRowMeta &r) { return r.group.isEmpty(); })) {
            m_groupFilter->addItem(tr("未分类"), {}, QString());
        }
        for (const QString &group : groups) {
            m_groupFilter->addItem(group, {}, group);
        }
        m_groupFilter->setCurrentIndex(0);
        m_groupFilter->setVisible(!groups.isEmpty());

        auto *header = m_table->horizontalHeader();
        header->setStretchLastSection(false);
        header->setSectionResizeMode(QHeaderView::Interactive);
        header->setSectionResizeMode(0, QHeaderView::Stretch);
        m_table->setColumnWidth(1, 100);
        m_table->setColumnWidth(2, 120);
        m_table->setColumnWidth(3, 110);
        m_table->setColumnWidth(4, 90);

        leftLayout->addWidget(m_table, 1);

        // Right pane: scrollable detail editor
        auto *rightScroll = new FluentQt::ScrollArea(splitter);
        rightScroll->setWidgetResizable(true);
        rightScroll->setFrameShape(QFrame::NoFrame);
        rightScroll->enableTransparentBackground();

        auto *rightContent = new QWidget(rightScroll);
        auto *rightLayout = new QVBoxLayout(rightContent);
        rightLayout->setContentsMargins(8, 0, 4, 0);
        rightLayout->setSpacing(12);

        m_emptyHint = new FluentQt::CaptionLabel(tr("请在左侧选择一个数据点进行模拟配置"), rightContent);
        m_emptyHint->setWordWrap(true);
        rightLayout->addWidget(m_emptyHint);

        m_detailContainer = new QWidget(rightContent);
        auto *detailLayout = new QVBoxLayout(m_detailContainer);
        detailLayout->setContentsMargins(0, 0, 0, 0);
        detailLayout->setSpacing(12);

        // Selected point title card
        auto *headerCard = new FluentQt::SimpleCardWidget(m_detailContainer);
        auto *headerLayout = new QVBoxLayout(headerCard);
        headerLayout->setContentsMargins(14, 12, 14, 12);
        headerLayout->setSpacing(4);
        m_pointTitleLabel = new FluentQt::StrongBodyLabel(headerCard);
        m_pointSubtitleLabel = new FluentQt::CaptionLabel(headerCard);
        headerLayout->addWidget(m_pointTitleLabel);
        headerLayout->addWidget(m_pointSubtitleLabel);
        detailLayout->addWidget(headerCard);

        // Mode & waveform parameter card
        auto *modeCard = new FluentQt::SimpleCardWidget(m_detailContainer);
        auto *modeCardLayout = new QVBoxLayout(modeCard);
        modeCardLayout->setContentsMargins(14, 12, 14, 14);
        modeCardLayout->setSpacing(12);

        auto *modeHeader = new FluentQt::StrongBodyLabel(tr("波形与数值模拟"), modeCard);
        modeCardLayout->addWidget(modeHeader);

        auto *modeForm = new QFormLayout;
        modeForm->setSpacing(10);
        m_modeCombo = new FluentQt::ComboBox(modeCard);
        m_modeCombo->setObjectName(QStringLiteral("simModeCombo"));
        const PointSimulator::Mode allModes[] = {
            PointSimulator::Mode::Off,    PointSimulator::Mode::Manual, PointSimulator::Mode::Sine,
            PointSimulator::Mode::Ramp,   PointSimulator::Mode::Square, PointSimulator::Mode::Random,
            PointSimulator::Mode::EnumCycle};
        for (PointSimulator::Mode mode : allModes) {
            m_modeCombo->addItem(PointSimulator::modeLabel(mode), {}, int(mode));
        }
        modeForm->addRow(tr("模拟模式"), m_modeCombo);
        modeCardLayout->addLayout(modeForm);

        m_modeStack = new QStackedWidget(modeCard);
        buildModePages();
        modeCardLayout->addWidget(m_modeStack);
        detailLayout->addWidget(modeCard);

        // Fault & spike injection card
        auto *faultCard = new FluentQt::SimpleCardWidget(m_detailContainer);
        auto *faultCardLayout = new QVBoxLayout(faultCard);
        faultCardLayout->setContentsMargins(14, 12, 14, 14);
        faultCardLayout->setSpacing(10);

        auto *faultTitle = new FluentQt::StrongBodyLabel(tr("故障与瞬态尖峰注入"), faultCard);
        m_faultStatusLabel = new FluentQt::CaptionLabel(faultCard);
        faultCardLayout->addWidget(faultTitle);
        faultCardLayout->addWidget(m_faultStatusLabel);

        auto *faultButtons = new QHBoxLayout;
        faultButtons->setSpacing(8);
        m_injectOldButton = new FluentQt::PushButton(tr("注入旧值/断线"), faultCard);
        m_injectOldButton->setObjectName(QStringLiteral("simInjectOld"));
        m_injectInvalidButton = new FluentQt::PushButton(tr("注入数据无效"), faultCard);
        m_injectInvalidButton->setObjectName(QStringLiteral("simInjectInvalid"));
        m_clearFaultButton = new FluentQt::PushButton(tr("恢复正常质量"), faultCard);
        m_clearFaultButton->setObjectName(QStringLiteral("simClearFault"));
        faultButtons->addWidget(m_injectOldButton);
        faultButtons->addWidget(m_injectInvalidButton);
        faultButtons->addWidget(m_clearFaultButton);
        faultCardLayout->addLayout(faultButtons);

        auto *spikeForm = new QFormLayout;
        spikeForm->setSpacing(8);
        auto *spikeRow = new QHBoxLayout;
        spikeRow->setSpacing(8);

        m_spikeValueEdit = new FluentQt::LineEdit(faultCard);
        m_spikeValueEdit->setObjectName(QStringLiteral("simSpikeValue"));
        m_spikeValueEdit->setPlaceholderText(tr("尖峰目标值"));
        m_spikeValueEdit->setText(QStringLiteral("100"));

        m_spikeDurationSpin = new FluentQt::SpinBox(faultCard);
        m_spikeDurationSpin->setObjectName(QStringLiteral("simSpikeDuration"));
        m_spikeDurationSpin->setRange(50, 60000);
        m_spikeDurationSpin->setSingleStep(50);
        m_spikeDurationSpin->setSuffix(QStringLiteral(" ms"));
        m_spikeDurationSpin->setValue(500);
        m_spikeDurationSpin->setMinimumWidth(140);

        m_triggerSpikeButton = new FluentQt::PrimaryPushButton(
            FluentQt::icon(FluentQt::FluentIcon::SpeedHigh), tr("触发瞬态尖峰"), faultCard);
        m_triggerSpikeButton->setObjectName(QStringLiteral("simTriggerSpike"));

        spikeRow->addWidget(m_spikeValueEdit, 1);
        spikeRow->addWidget(m_spikeDurationSpin);
        spikeForm->addRow(tr("瞬态尖峰"), spikeRow);
        faultCardLayout->addLayout(spikeForm);
        faultCardLayout->addWidget(m_triggerSpikeButton);

        detailLayout->addWidget(faultCard);
        detailLayout->addStretch(1);

        rightLayout->addWidget(m_detailContainer, 1);
        rightScroll->setWidget(rightContent);

        splitter->addWidget(leftPane);
        splitter->addWidget(rightScroll);
        splitter->setStretchFactor(0, 3);
        splitter->setStretchFactor(1, 2);
        splitter->setSizes({560, 440});

        m_refreshTimer = new QTimer(this);
        m_refreshTimer->setInterval(kLiveRefreshIntervalMs);

        if (!m_rows.isEmpty()) {
            m_table->setCurrentCell(0, 0);
        }
    }

    static FluentQt::DoubleSpinBox *createDoubleSpin(QWidget *parent, const QString &objName, double minVal,
                                                     double maxVal, int decimals, double step = 1.0)
    {
        auto *spin = new FluentQt::DoubleSpinBox(parent);
        spin->setObjectName(objName);
        spin->setRange(minVal, maxVal);
        spin->setDecimals(decimals);
        spin->setSingleStep(step);
        return spin;
    }

    static FluentQt::SpinBox *createIntSpin(QWidget *parent, const QString &objName, int minVal, int maxVal,
                                            int step = 1, const QString &suffix = {})
    {
        auto *spin = new FluentQt::SpinBox(parent);
        spin->setObjectName(objName);
        spin->setRange(minVal, maxVal);
        spin->setSingleStep(step);
        if (!suffix.isEmpty()) {
            spin->setSuffix(suffix);
        }
        return spin;
    }

    void buildModePages()
    {
        // Page 0: Off
        auto *offPage = new QWidget(m_modeStack);
        auto *offLayout = new QVBoxLayout(offPage);
        offLayout->setContentsMargins(0, 4, 0, 0);
        auto *offLabel = new FluentQt::CaptionLabel(tr("当前使用真实设备或表达式数据，未启用数值模拟。"), offPage);
        offLabel->setWordWrap(true);
        offLayout->addWidget(offLabel);
        m_modeStack->addWidget(offPage);

        // Page 1: Manual
        auto *manualPage = new QWidget(m_modeStack);
        auto *manualLayout = new QVBoxLayout(manualPage);
        manualLayout->setContentsMargins(0, 4, 0, 0);
        manualLayout->setSpacing(8);

        auto *manualRow = new QHBoxLayout;
        manualRow->setSpacing(8);
        m_manualValueEdit = new FluentQt::LineEdit(manualPage);
        m_manualValueEdit->setObjectName(QStringLiteral("simManualValue"));
        m_manualValueEdit->setPlaceholderText(tr("输入固定模拟值"));
        m_manualApplyButton = new FluentQt::PrimaryPushButton(tr("应用"), manualPage);
        m_manualApplyButton->setObjectName(QStringLiteral("simManualApplyButton"));
        manualRow->addWidget(m_manualValueEdit, 1);
        manualRow->addWidget(m_manualApplyButton);
        manualLayout->addLayout(manualRow);

        auto *stepRow = new QHBoxLayout;
        stepRow->setSpacing(6);
        m_stepMinus10 = new FluentQt::PushButton(QStringLiteral("-10"), manualPage);
        m_stepMinus10->setObjectName(QStringLiteral("simStepMinus10"));
        m_stepMinus1 = new FluentQt::PushButton(QStringLiteral("-1"), manualPage);
        m_stepMinus1->setObjectName(QStringLiteral("simStepMinus1"));
        m_stepPlus1 = new FluentQt::PushButton(QStringLiteral("+1"), manualPage);
        m_stepPlus1->setObjectName(QStringLiteral("simStepPlus1"));
        m_stepPlus10 = new FluentQt::PushButton(QStringLiteral("+10"), manualPage);
        m_stepPlus10->setObjectName(QStringLiteral("simStepPlus10"));
        stepRow->addWidget(m_stepMinus10);
        stepRow->addWidget(m_stepMinus1);
        stepRow->addWidget(m_stepPlus1);
        stepRow->addWidget(m_stepPlus10);
        manualLayout->addLayout(stepRow);
        m_modeStack->addWidget(manualPage);

        // Page 2: Sine
        auto *sinePage = new QWidget(m_modeStack);
        auto *sineForm = new QFormLayout(sinePage);
        sineForm->setContentsMargins(0, 4, 0, 0);
        sineForm->setSpacing(8);
        m_sineCenter = createDoubleSpin(sinePage, QStringLiteral("simSineCenter"), -1e9, 1e9, 4, 1.0);
        m_sineAmplitude = createDoubleSpin(sinePage, QStringLiteral("simSineAmplitude"), 0.0, 1e9, 4, 1.0);
        m_sinePeriod = createIntSpin(sinePage, QStringLiteral("simSinePeriodMs"), 100, 3600000, 100,
                                     QStringLiteral(" ms"));
        m_sinePhase = createDoubleSpin(sinePage, QStringLiteral("simSinePhaseDeg"), -360.0, 360.0, 1, 15.0);
        m_sinePhase->setSuffix(QStringLiteral("°"));
        m_sineDecimals = createIntSpin(sinePage, QStringLiteral("simSineDecimals"), 0, 6, 1);
        sineForm->addRow(tr("中心值"), m_sineCenter);
        sineForm->addRow(tr("幅值"), m_sineAmplitude);
        sineForm->addRow(tr("周期"), m_sinePeriod);
        sineForm->addRow(tr("相位"), m_sinePhase);
        sineForm->addRow(tr("小数位数"), m_sineDecimals);
        m_modeStack->addWidget(sinePage);

        // Page 3: Ramp
        auto *rampPage = new QWidget(m_modeStack);
        auto *rampForm = new QFormLayout(rampPage);
        rampForm->setContentsMargins(0, 4, 0, 0);
        rampForm->setSpacing(8);
        m_rampMin = createDoubleSpin(rampPage, QStringLiteral("simRampMin"), -1e9, 1e9, 4, 1.0);
        m_rampMax = createDoubleSpin(rampPage, QStringLiteral("simRampMax"), -1e9, 1e9, 4, 1.0);
        m_rampPeriod = createIntSpin(rampPage, QStringLiteral("simRampPeriodMs"), 100, 3600000, 100,
                                     QStringLiteral(" ms"));
        m_rampDecimals = createIntSpin(rampPage, QStringLiteral("simRampDecimals"), 0, 6, 1);
        rampForm->addRow(tr("最小值"), m_rampMin);
        rampForm->addRow(tr("最大值"), m_rampMax);
        rampForm->addRow(tr("周期"), m_rampPeriod);
        rampForm->addRow(tr("小数位数"), m_rampDecimals);
        m_modeStack->addWidget(rampPage);

        // Page 4: Square
        auto *squarePage = new QWidget(m_modeStack);
        auto *squareForm = new QFormLayout(squarePage);
        squareForm->setContentsMargins(0, 4, 0, 0);
        squareForm->setSpacing(8);
        m_squareMin = createDoubleSpin(squarePage, QStringLiteral("simSquareMin"), -1e9, 1e9, 4, 1.0);
        m_squareMax = createDoubleSpin(squarePage, QStringLiteral("simSquareMax"), -1e9, 1e9, 4, 1.0);
        m_squarePeriod = createIntSpin(squarePage, QStringLiteral("simSquarePeriodMs"), 100, 3600000, 100,
                                       QStringLiteral(" ms"));
        m_squareDuty = createDoubleSpin(squarePage, QStringLiteral("simSquareDutyPct"), 0.0, 100.0, 1, 5.0);
        m_squareDuty->setSuffix(QStringLiteral(" %"));
        squareForm->addRow(tr("低电平值"), m_squareMin);
        squareForm->addRow(tr("高电平值"), m_squareMax);
        squareForm->addRow(tr("周期"), m_squarePeriod);
        squareForm->addRow(tr("占空比"), m_squareDuty);
        m_modeStack->addWidget(squarePage);

        // Page 5: Random
        auto *randomPage = new QWidget(m_modeStack);
        auto *randomForm = new QFormLayout(randomPage);
        randomForm->setContentsMargins(0, 4, 0, 0);
        randomForm->setSpacing(8);
        m_randomMin = createDoubleSpin(randomPage, QStringLiteral("simRandomMin"), -1e9, 1e9, 4, 1.0);
        m_randomMax = createDoubleSpin(randomPage, QStringLiteral("simRandomMax"), -1e9, 1e9, 4, 1.0);
        m_randomStepMs = createIntSpin(randomPage, QStringLiteral("simRandomStepMs"), 50, 600000, 50,
                                       QStringLiteral(" ms"));
        m_randomDecimals = createIntSpin(randomPage, QStringLiteral("simRandomDecimals"), 0, 6, 1);
        randomForm->addRow(tr("最小值"), m_randomMin);
        randomForm->addRow(tr("最大值"), m_randomMax);
        randomForm->addRow(tr("刷新间隔"), m_randomStepMs);
        randomForm->addRow(tr("小数位数"), m_randomDecimals);
        m_modeStack->addWidget(randomPage);

        // Page 6: EnumCycle
        auto *enumPage = new QWidget(m_modeStack);
        auto *enumForm = new QFormLayout(enumPage);
        enumForm->setContentsMargins(0, 4, 0, 0);
        enumForm->setSpacing(8);
        m_enumValuesEdit = new FluentQt::LineEdit(enumPage);
        m_enumValuesEdit->setObjectName(QStringLiteral("simEnumValues"));
        m_enumValuesEdit->setPlaceholderText(tr("以逗号分隔，例如：0, 1, 2 或 STOP, RUN"));
        m_enumStepMs = createIntSpin(enumPage, QStringLiteral("simEnumStepMs"), 100, 600000, 100,
                                     QStringLiteral(" ms"));
        enumForm->addRow(tr("枚举序列"), m_enumValuesEdit);
        enumForm->addRow(tr("切换间隔"), m_enumStepMs);
        m_modeStack->addWidget(enumPage);

        updateStackSizePolicies(0);
    }

    void updateStackSizePolicies(int currentIndex)
    {
        for (int i = 0; i < m_modeStack->count(); ++i) {
            if (QWidget *page = m_modeStack->widget(i)) {
                page->setSizePolicy(QSizePolicy::Preferred,
                                    i == currentIndex ? QSizePolicy::Preferred : QSizePolicy::Ignored);
            }
        }
        m_modeStack->setCurrentIndex(currentIndex);
        m_modeStack->updateGeometry();
    }

    void bindSignals()
    {
        connect(m_writeIsolationCheck, &QCheckBox::toggled, this, [this](bool checked) {
            if (!m_syncing && m_simulator) {
                m_simulator->setWriteIsolationEnabled(checked);
            }
        });
        connect(m_loopbackCheck, &QCheckBox::toggled, this, [this](bool checked) {
            if (!m_syncing && m_simulator) {
                m_simulator->setLoopbackWritesToManualPoints(checked);
            }
        });
        connect(m_stopAllButton, &QPushButton::clicked, this, [this]() {
            if (m_simulator) {
                m_simulator->stopAll();
            }
        });

        connect(m_groupFilter, &FluentQt::ComboBox::currentIndexChanged, this, [this](int) { filterRows(); });
        connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &) { filterRows(); });
        connect(m_table, &QTableWidget::itemSelectionChanged, this, [this]() { loadSelectedPointToEditor(); });

        connect(m_modeCombo, &FluentQt::ComboBox::currentIndexChanged, this, [this](int index) {
            if (index >= 0 && index < m_modeStack->count()) {
                updateStackSizePolicies(index);
            }
            if (!m_syncing) {
                applyEditorToSimulator();
            }
        });

        // Manual controls
        const auto applyManual = [this]() {
            if (!m_syncing) {
                applyEditorToSimulator();
            }
        };
        connect(m_manualApplyButton, &QPushButton::clicked, this, applyManual);
        connect(m_manualValueEdit, &QLineEdit::returnPressed, this, applyManual);
        const auto nudgeManual = [this](double delta) {
            if (!m_simulator) {
                return;
            }
            bool ok = false;
            double current = m_manualValueEdit->text().trimmed().toDouble(&ok);
            if (!ok || !std::isfinite(current)) {
                current = 0.0;
            }
            m_manualValueEdit->setText(formatNumberClean(current + delta));
            applyEditorToSimulator();
        };
        connect(m_stepMinus10, &QPushButton::clicked, this, [nudgeManual]() { nudgeManual(-10.0); });
        connect(m_stepMinus1, &QPushButton::clicked, this, [nudgeManual]() { nudgeManual(-1.0); });
        connect(m_stepPlus1, &QPushButton::clicked, this, [nudgeManual]() { nudgeManual(1.0); });
        connect(m_stepPlus10, &QPushButton::clicked, this, [nudgeManual]() { nudgeManual(10.0); });

        // Waveform controls
        const auto applyOnChange = [this]() {
            if (!m_syncing) {
                applyEditorToSimulator();
            }
        };
        for (FluentQt::DoubleSpinBox *spin : {m_sineCenter, m_sineAmplitude, m_sinePhase, m_rampMin, m_rampMax,
                                              m_squareMin, m_squareMax, m_squareDuty, m_randomMin, m_randomMax}) {
            connect(spin, &QDoubleSpinBox::valueChanged, this, [applyOnChange](double) { applyOnChange(); });
        }
        for (FluentQt::SpinBox *spin : {m_sinePeriod, m_sineDecimals, m_rampPeriod, m_rampDecimals, m_squarePeriod,
                                        m_randomStepMs, m_randomDecimals, m_enumStepMs}) {
            connect(spin, &QSpinBox::valueChanged, this, [applyOnChange](int) { applyOnChange(); });
        }
        connect(m_enumValuesEdit, &QLineEdit::editingFinished, this, applyOnChange);

        // Fault & spike injection
        connect(m_injectOldButton, &QPushButton::clicked, this, [this]() {
            const QString name = selectedPointName();
            if (!name.isEmpty() && m_simulator) {
                m_simulator->injectQualityFault(name, DataQuality::Old, tr("模拟器注入旧值/断线故障"));
            }
        });
        connect(m_injectInvalidButton, &QPushButton::clicked, this, [this]() {
            const QString name = selectedPointName();
            if (!name.isEmpty() && m_simulator) {
                m_simulator->injectQualityFault(name, DataQuality::Invalid, tr("模拟器注入数据无效故障"));
            }
        });
        connect(m_clearFaultButton, &QPushButton::clicked, this, [this]() {
            const QString name = selectedPointName();
            if (!name.isEmpty() && m_simulator) {
                m_simulator->clearQualityFault(name);
            }
        });
        connect(m_triggerSpikeButton, &QPushButton::clicked, this, [this]() {
            const QString name = selectedPointName();
            if (!name.isEmpty() && m_simulator) {
                m_simulator->injectSpike(name, parseUserValue(m_spikeValueEdit->text()),
                                         m_spikeDurationSpin->value());
                refreshLiveValues();
            }
        });

        connect(m_refreshTimer, &QTimer::timeout, this, [this]() { refreshLiveValues(); });

        if (m_simulator) {
            connect(m_simulator, &PointSimulator::stateChanged, this, [this]() {
                syncSafetyBar();
                refreshAllRows();
                syncSelectedEditorFromSimulator();
            });
            connect(m_simulator, &PointSimulator::projectConfigured, this, &QWidget::close);
            connect(m_simulator, &QObject::destroyed, this, [this]() {
                m_simulator.clear();
                close();
            });
        }

        connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
                [this](FluentQt::Theme) { refreshAllRows(); });
    }

    QString selectedPointName() const
    {
        const int row = m_table->currentRow();
        if (row < 0 || row >= m_rows.size() || m_table->isRowHidden(row)) {
            return {};
        }
        return m_rows.at(row).name;
    }

    void filterRows()
    {
        const QString term = m_searchEdit->text().trimmed();
        const bool allGroups = m_groupFilter->currentIndex() <= 0;
        const QString wantedGroup = m_groupFilter->currentData().toString();
        for (int row = 0; row < m_rows.size(); ++row) {
            const PointRowMeta &meta = m_rows.at(row);
            const bool groupMatch = allGroups || meta.group == wantedGroup;
            const bool textMatch = term.isEmpty() || meta.name.contains(term, Qt::CaseInsensitive) ||
                                   meta.group.contains(term, Qt::CaseInsensitive);
            m_table->setRowHidden(row, !(groupMatch && textMatch));
        }
        loadSelectedPointToEditor();
    }

    void syncSafetyBar()
    {
        if (!m_simulator) {
            return;
        }
        m_syncing = true;
        {
            const QSignalBlocker b1(m_writeIsolationCheck);
            const QSignalBlocker b2(m_loopbackCheck);
            m_writeIsolationCheck->setChecked(m_simulator->isWriteIsolationEnabled());
            m_loopbackCheck->setChecked(m_simulator->loopbackWritesToManualPoints());
        }
        const int count = m_simulator->activeSimulationCount();
        m_activeCountLabel->setText(tr("当前活跃模拟：%1 个").arg(count));
        m_stopAllButton->setEnabled(count > 0);
        m_syncing = false;
    }

    void updateRow(int row, bool dark)
    {
        if (row < 0 || row >= m_rows.size()) {
            return;
        }
        const PointRowMeta &meta = m_rows.at(row);
        const PointSimulator::ChannelConfig cfg = m_simulator ? m_simulator->channel(meta.name)
                                                              : PointSimulator::ChannelConfig{};
        const DataPointSample sample = m_data ? m_data->sample(meta.name) : DataPointSample{};
        const QVariant formatted =
            meta.decimals < 0 ? sample.value : bindingDecimals(sample.value, QString::number(meta.decimals));
        const QString valueText = formatted.isValid() ? displayString(formatted) : QString();
        const QString qualityText = dataQualityText(sample.quality);

        QString modeText = PointSimulator::modeLabel(cfg.mode);
        if (cfg.faultQuality != DataQuality::Current) {
            modeText = tr("%1 · 故障").arg(modeText);
        }

        const QString cells[5] = {meta.name, meta.group, modeText, valueText, qualityText};
        for (int col = 0; col < 5; ++col) {
            if (auto *item = m_table->item(row, col); item && item->text() != cells[col]) {
                item->setText(cells[col]);
            }
        }

        const bool simulated = cfg.mode != PointSimulator::Mode::Off || cfg.faultQuality != DataQuality::Current;
        if (auto *modeItem = m_table->item(row, 2)) {
            modeItem->setForeground(simulated ? QBrush(dark ? QColor(0x60CDFF) : QColor(0x005FB8)) : QBrush());
        }
        const bool warning = sample.quality != DataQuality::Current && sample.quality != DataQuality::Waiting;
        if (auto *qualityItem = m_table->item(row, 4)) {
            qualityItem->setForeground(warning ? QBrush(dark ? QColor(0xFFB270) : QColor(0x93400D)) : QBrush());
        }
    }

    void refreshAllRows()
    {
        const bool dark = FluentQt::ThemeManager::instance()->effectiveTheme() == FluentQt::Theme::Dark;
        for (int row = 0; row < m_rows.size(); ++row) {
            updateRow(row, dark);
        }
    }

    void refreshLiveValues()
    {
        if (!m_data) {
            return;
        }
        const bool dark = FluentQt::ThemeManager::instance()->effectiveTheme() == FluentQt::Theme::Dark;
        for (int row = 0; row < m_rows.size(); ++row) {
            if (!m_table->isRowHidden(row)) {
                updateRow(row, dark);
            }
        }
    }

    void populateEditor(const PointRowMeta &meta, const PointSimulator::ChannelConfig &cfg, bool preserveFocusedText)
    {
        m_syncing = true;

        m_pointTitleLabel->setText(meta.name);
        QStringList metaParts;
        if (!meta.group.isEmpty()) {
            metaParts.append(tr("分类：%1").arg(meta.group));
        }
        if (!meta.unit.isEmpty()) {
            metaParts.append(tr("单位：%1").arg(meta.unit));
        }
        m_pointSubtitleLabel->setText(metaParts.isEmpty() ? tr("工程数据点") : metaParts.join(QStringLiteral("  |  ")));

        const int modeIdx = std::clamp(int(cfg.mode), 0, m_modeCombo->count() - 1);
        {
            const QSignalBlocker b(m_modeCombo);
            m_modeCombo->setCurrentIndex(modeIdx);
        }
        updateStackSizePolicies(modeIdx);

        if (!preserveFocusedText || !m_manualValueEdit->hasFocus()) {
            const QSignalBlocker b(m_manualValueEdit);
            m_manualValueEdit->setText(cfg.manualValue.isValid() ? displayString(cfg.manualValue) : QStringLiteral("0"));
        }

        const auto setDbl = [](FluentQt::DoubleSpinBox *spin, double value) {
            const QSignalBlocker b(spin);
            spin->setValue(value);
        };
        const auto setInt = [](FluentQt::SpinBox *spin, int value) {
            const QSignalBlocker b(spin);
            spin->setValue(value);
        };

        setDbl(m_sineCenter, cfg.center);
        setDbl(m_sineAmplitude, cfg.amplitude);
        setInt(m_sinePeriod, cfg.periodMs);
        setDbl(m_sinePhase, cfg.phaseDeg);
        setInt(m_sineDecimals, cfg.decimals);

        setDbl(m_rampMin, cfg.minValue);
        setDbl(m_rampMax, cfg.maxValue);
        setInt(m_rampPeriod, cfg.periodMs);
        setInt(m_rampDecimals, cfg.decimals);

        setDbl(m_squareMin, cfg.minValue);
        setDbl(m_squareMax, cfg.maxValue);
        setInt(m_squarePeriod, cfg.periodMs);
        setDbl(m_squareDuty, cfg.dutyPct);

        setDbl(m_randomMin, cfg.minValue);
        setDbl(m_randomMax, cfg.maxValue);
        setInt(m_randomStepMs, cfg.stepIntervalMs);
        setInt(m_randomDecimals, cfg.decimals);

        if (!preserveFocusedText || !m_enumValuesEdit->hasFocus()) {
            const QSignalBlocker b(m_enumValuesEdit);
            m_enumValuesEdit->setText(cfg.enumValues.join(QStringLiteral(", ")));
        }
        setInt(m_enumStepMs, std::max(100, cfg.stepIntervalMs));

        if (cfg.faultQuality == DataQuality::Current) {
            m_faultStatusLabel->setText(tr("当前质量注入：无（正常）"));
            m_clearFaultButton->setEnabled(false);
        } else {
            m_faultStatusLabel->setText(tr("当前质量注入：%1").arg(dataQualityText(cfg.faultQuality)));
            m_clearFaultButton->setEnabled(true);
        }

        m_syncing = false;
    }

    void loadSelectedPointToEditor()
    {
        const int row = m_table->currentRow();
        const bool valid = row >= 0 && row < m_rows.size() && !m_table->isRowHidden(row);
        m_emptyHint->setVisible(!valid);
        m_detailContainer->setVisible(valid);
        if (!valid || !m_simulator) {
            return;
        }
        const PointRowMeta &meta = m_rows.at(row);
        populateEditor(meta, m_simulator->channel(meta.name), false);
    }

    void syncSelectedEditorFromSimulator()
    {
        const int row = m_table->currentRow();
        if (row < 0 || row >= m_rows.size() || m_table->isRowHidden(row) || !m_simulator) {
            return;
        }
        const PointRowMeta &meta = m_rows.at(row);
        populateEditor(meta, m_simulator->channel(meta.name), true);
    }

    void applyEditorToSimulator()
    {
        const QString name = selectedPointName();
        if (name.isEmpty() || !m_simulator) {
            return;
        }

        PointSimulator::ChannelConfig cfg = m_simulator->channel(name);
        const int modeData = m_modeCombo->currentData().toInt();
        cfg.mode = static_cast<PointSimulator::Mode>(
            std::clamp(modeData, int(PointSimulator::Mode::Off), int(PointSimulator::Mode::EnumCycle)));

        switch (cfg.mode) {
        case PointSimulator::Mode::Off:
            break;
        case PointSimulator::Mode::Manual:
            cfg.manualValue = parseUserValue(m_manualValueEdit->text());
            break;
        case PointSimulator::Mode::Sine:
            cfg.center = m_sineCenter->value();
            cfg.amplitude = m_sineAmplitude->value();
            cfg.periodMs = m_sinePeriod->value();
            cfg.phaseDeg = m_sinePhase->value();
            cfg.decimals = m_sineDecimals->value();
            break;
        case PointSimulator::Mode::Ramp:
            cfg.minValue = m_rampMin->value();
            cfg.maxValue = m_rampMax->value();
            cfg.periodMs = m_rampPeriod->value();
            cfg.decimals = m_rampDecimals->value();
            break;
        case PointSimulator::Mode::Square:
            cfg.minValue = m_squareMin->value();
            cfg.maxValue = m_squareMax->value();
            cfg.periodMs = m_squarePeriod->value();
            cfg.dutyPct = m_squareDuty->value();
            break;
        case PointSimulator::Mode::Random:
            cfg.minValue = m_randomMin->value();
            cfg.maxValue = m_randomMax->value();
            cfg.stepIntervalMs = m_randomStepMs->value();
            cfg.decimals = m_randomDecimals->value();
            break;
        case PointSimulator::Mode::EnumCycle:
            cfg.enumValues = parseEnumValues(m_enumValuesEdit->text());
            cfg.stepIntervalMs = m_enumStepMs->value();
            break;
        }

        m_simulator->setChannel(name, cfg);
    }

    QPointer<PointSimulator> m_simulator;
    QPointer<ProjectData> m_data;
    QList<PointRowMeta> m_rows;
    bool m_syncing = false;

    FluentQt::CheckBox *m_writeIsolationCheck = nullptr;
    FluentQt::CheckBox *m_loopbackCheck = nullptr;
    FluentQt::CaptionLabel *m_activeCountLabel = nullptr;
    FluentQt::PushButton *m_stopAllButton = nullptr;

    FluentQt::ComboBox *m_groupFilter = nullptr;
    FluentQt::LineEdit *m_searchEdit = nullptr;
    FluentQt::TableWidget *m_table = nullptr;

    FluentQt::CaptionLabel *m_emptyHint = nullptr;
    QWidget *m_detailContainer = nullptr;
    FluentQt::StrongBodyLabel *m_pointTitleLabel = nullptr;
    FluentQt::CaptionLabel *m_pointSubtitleLabel = nullptr;

    FluentQt::ComboBox *m_modeCombo = nullptr;
    QStackedWidget *m_modeStack = nullptr;

    FluentQt::LineEdit *m_manualValueEdit = nullptr;
    FluentQt::PrimaryPushButton *m_manualApplyButton = nullptr;
    FluentQt::PushButton *m_stepMinus10 = nullptr;
    FluentQt::PushButton *m_stepMinus1 = nullptr;
    FluentQt::PushButton *m_stepPlus1 = nullptr;
    FluentQt::PushButton *m_stepPlus10 = nullptr;

    FluentQt::DoubleSpinBox *m_sineCenter = nullptr;
    FluentQt::DoubleSpinBox *m_sineAmplitude = nullptr;
    FluentQt::SpinBox *m_sinePeriod = nullptr;
    FluentQt::DoubleSpinBox *m_sinePhase = nullptr;
    FluentQt::SpinBox *m_sineDecimals = nullptr;

    FluentQt::DoubleSpinBox *m_rampMin = nullptr;
    FluentQt::DoubleSpinBox *m_rampMax = nullptr;
    FluentQt::SpinBox *m_rampPeriod = nullptr;
    FluentQt::SpinBox *m_rampDecimals = nullptr;

    FluentQt::DoubleSpinBox *m_squareMin = nullptr;
    FluentQt::DoubleSpinBox *m_squareMax = nullptr;
    FluentQt::SpinBox *m_squarePeriod = nullptr;
    FluentQt::DoubleSpinBox *m_squareDuty = nullptr;

    FluentQt::DoubleSpinBox *m_randomMin = nullptr;
    FluentQt::DoubleSpinBox *m_randomMax = nullptr;
    FluentQt::SpinBox *m_randomStepMs = nullptr;
    FluentQt::SpinBox *m_randomDecimals = nullptr;

    FluentQt::LineEdit *m_enumValuesEdit = nullptr;
    FluentQt::SpinBox *m_enumStepMs = nullptr;

    FluentQt::CaptionLabel *m_faultStatusLabel = nullptr;
    FluentQt::PushButton *m_injectOldButton = nullptr;
    FluentQt::PushButton *m_injectInvalidButton = nullptr;
    FluentQt::PushButton *m_clearFaultButton = nullptr;

    FluentQt::LineEdit *m_spikeValueEdit = nullptr;
    FluentQt::SpinBox *m_spikeDurationSpin = nullptr;
    FluentQt::PrimaryPushButton *m_triggerSpikeButton = nullptr;

    QTimer *m_refreshTimer = nullptr;
};

} // namespace

void openPointSimulatorDialog(const QJsonObject &logic, PointSimulator *simulator, QWidget *parent)
{
    if (!simulator) {
        return;
    }

    auto &windows = openSimulators();
    if (QWidget *existing = windows.value(simulator)) {
        if (existing->isMinimized()) {
            existing->showNormal();
        }
        existing->show();
        existing->raise();
        existing->activateWindow();
        return;
    }

    QWidget *host = visibleWindow(parent);
    auto *window = new PointSimulatorWindow(logic, simulator, host);
    windows.insert(simulator, window);
    QObject::connect(window, &QObject::destroyed, [simulator, window]() {
        auto &map = openSimulators();
        if (map.value(simulator) == window) {
            map.remove(simulator);
        }
    });
    window->show();
    window->raise();
    window->activateWindow();
}

} // namespace fhmi
