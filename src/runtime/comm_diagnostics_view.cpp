#include "runtime/comm_diagnostics_view.h"

#include "runtime/comm_diagnostics.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Color.h>
#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/InfoBar.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Window/FluentTitleBar.h>
#include <FluentQtWidgets/Window/FluentWindow.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QItemSelectionModel>
#include <QtCore/QPointer>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>
#include <QtGui/QBrush>
#include <QtGui/QCloseEvent>
#include <QtGui/QGuiApplication>
#include <QtGui/QHideEvent>
#include <QtGui/QIcon>
#include <QtGui/QScreen>
#include <QtGui/QShowEvent>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>

namespace fhmi {
namespace {

QString tr(const char *s)
{
    return QCoreApplication::translate("fhmi", s);
}

constexpr int kUiRefreshIntervalMs = 250;

QHash<CommDiagnostics *, QPointer<QWidget>> &openDialogs()
{
    static QHash<CommDiagnostics *, QPointer<QWidget>> dialogs;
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

QString formatMs(double ms)
{
    return QStringLiteral("%1 ms").arg(QString::number(ms, 'f', 1));
}

QString formatPeriodMs(int ms)
{
    return ms > 0 ? QStringLiteral("%1 ms").arg(ms) : QStringLiteral("—");
}

QString formatActualPeriodMs(double ms)
{
    return ms > 0.0 ? formatMs(ms) : QStringLiteral("—");
}

QString formatRtt(double avgMs, qint64 maxMs, quint64 requests)
{
    if (requests == 0)
        return QStringLiteral("—");
    return QStringLiteral("%1 / %2 ms").arg(QString::number(avgMs, 'f', 1)).arg(maxMs);
}

QString formatBytesRate(double bytesPerSec)
{
    if (bytesPerSec >= 1024.0 * 1024.0)
        return QStringLiteral("%1 MB/s").arg(QString::number(bytesPerSec / (1024.0 * 1024.0), 'f', 1));
    if (bytesPerSec >= 1024.0)
        return QStringLiteral("%1 KB/s").arg(QString::number(bytesPerSec / 1024.0, 'f', 1));
    return QStringLiteral("%1 B/s").arg(QString::number(bytesPerSec, 'f', 0));
}

QString formatRateCell(const CommDiagnostics::ConnectionMetrics &conn)
{
    return QStringLiteral("RX %1/s (%2) · TX %3/s (%4)")
        .arg(QString::number(conn.rxFramesPerSec, 'f', 1), formatBytesRate(conn.rxBytesPerSec),
             QString::number(conn.txFramesPerSec, 'f', 1), formatBytesRate(conn.txBytesPerSec));
}

QString healthText(CommDiagnostics::Health health)
{
    switch (health) {
    case CommDiagnostics::Health::Disconnected:
        return tr("未连接");
    case CommDiagnostics::Health::Healthy:
        return tr("正常");
    case CommDiagnostics::Health::Slow:
        return tr("偏慢");
    case CommDiagnostics::Health::Degraded:
        return tr("异常");
    }
    return {};
}

QColor healthColor(CommDiagnostics::Health health)
{
    using FluentQt::FluentSystemColor;
    switch (health) {
    case CommDiagnostics::Health::Disconnected:
        return {};
    case CommDiagnostics::Health::Healthy:
        return FluentQt::color(FluentSystemColor::SuccessForeground);
    case CommDiagnostics::Health::Slow:
        return FluentQt::color(FluentSystemColor::CautionForeground);
    case CommDiagnostics::Health::Degraded:
        return FluentQt::color(FluentSystemColor::CriticalForeground);
    }
    return {};
}

QString diagnoseRootCause(const CommDiagnostics::UiJitterMetrics &jitter,
                          const QList<CommDiagnostics::ConnectionMetrics> &connections)
{
    if (jitter.sampleCount > 0 && jitter.p95Ms > 40.0)
        return tr("界面主线程繁忙");

    bool slowDevice = false;
    bool pollCongestion = false;
    for (const auto &conn : connections) {
        if (!conn.connected)
            continue;
        if (conn.consecutiveFailures > 0 || conn.errorRatePct >= 10.0 ||
            (conn.totalRequests > 0 && (conn.avgRttMs >= 200.0 || conn.maxRttMs >= 500))) {
            slowDevice = true;
        }
        if (conn.isPolled && conn.configuredPeriodMs > 0 &&
            conn.actualPeriodMs > double(conn.configuredPeriodMs) * 1.35 &&
            conn.actualPeriodMs - double(conn.configuredPeriodMs) > 15.0) {
            pollCongestion = true;
        }
    }
    if (slowDevice)
        return tr("设备响应偏慢");
    if (pollCongestion)
        return tr("轮询拥堵");
    if (jitter.sampleCount > 0 && jitter.p95Ms >= 15.0)
        return tr("界面主线程繁忙");
    return tr("界面流畅");
}

class CommDiagnosticsWindow final : public FluentQt::FluentWidget
{
  public:
    CommDiagnosticsWindow(CommDiagnostics *diagnostics, QWidget *host)
        : FluentQt::FluentWidget(nullptr), m_diagnostics(diagnostics)
    {
        setObjectName(QStringLiteral("commDiagnosticsWindow"));
        setAttribute(Qt::WA_DeleteOnClose);
        setMicaEffectEnabled(FluentQt::FluentConfig::instance()->isMicaEnabled());
        setWindowTitle(tr("通信诊断"));
        setWindowIcon(host && !host->windowIcon().isNull() ? host->windowIcon()
                                                           : QIcon(QStringLiteral(":/fluenthmi/logo.png")));
        titleBar()->raise();

        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(20, titleBar()->height() + 12, 20, 20);
        root->setSpacing(12);

        auto *topBar = new QHBoxLayout;
        topBar->setSpacing(10);
        m_jitterLabel = new FluentQt::StrongBodyLabel(this);
        m_jitterLabel->setObjectName(QStringLiteral("commUiJitterLabel"));
        m_jitterLabel->setTextFormat(Qt::PlainText);

        m_pauseButton = new FluentQt::TogglePushButton(FluentQt::icon(FluentQt::FluentIcon::Pause), tr("暂停刷新"), this);
        m_pauseButton->setObjectName(QStringLiteral("commDiagPause"));
        m_pauseButton->setCheckable(true);
        m_pauseButton->setChecked(m_diagnostics && m_diagnostics->isPaused());

        m_resetButton = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Rotate), tr("重置统计"), this);
        m_resetButton->setObjectName(QStringLiteral("commDiagReset"));

        m_exportButton =
            new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::SaveAs), tr("导出诊断 CSV"), this);
        m_exportButton->setObjectName(QStringLiteral("commDiagExport"));

        topBar->addWidget(m_jitterLabel, 1);
        topBar->addWidget(m_pauseButton);
        topBar->addWidget(m_resetButton);
        topBar->addWidget(m_exportButton);
        root->addLayout(topBar);

        auto *splitter = new QSplitter(Qt::Vertical, this);
        splitter->setChildrenCollapsible(false);

        auto *connPane = new QWidget(splitter);
        auto *connLayout = new QVBoxLayout(connPane);
        connLayout->setContentsMargins(0, 0, 0, 0);
        connLayout->setSpacing(6);
        auto *connTitle = new FluentQt::CaptionLabel(tr("连接状态与速率"), connPane);
        connLayout->addWidget(connTitle);

        m_connectionsTable = new FluentQt::TableWidget(connPane);
        m_connectionsTable->setObjectName(QStringLiteral("commConnectionsTable"));
        configureTablePanel(m_connectionsTable, 36);
        m_connectionsTable->setWordWrap(false);
        enableHorizontalWheelScroll(m_connectionsTable);
        m_connectionsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_connectionsTable->setColumnCount(10);
        m_connectionsTable->setHorizontalHeaderLabels({tr("连接"), tr("协议/目标"), tr("状态"), tr("设定周期"),
                                                       tr("实际周期"), tr("平均/最大响应"), tr("超时/错误率"),
                                                       tr("收发速率"), tr("连续失败"), tr("最近错误")});
        auto *connHeader = m_connectionsTable->horizontalHeader();
        connHeader->setStretchLastSection(false);
        connHeader->setSectionResizeMode(QHeaderView::Interactive);
        connHeader->setSectionResizeMode(9, QHeaderView::Stretch);
        m_connectionsTable->setColumnWidth(0, 122);
        m_connectionsTable->setColumnWidth(1, 232);
        m_connectionsTable->setColumnWidth(2, 68);
        m_connectionsTable->setColumnWidth(3, 84);
        m_connectionsTable->setColumnWidth(4, 96);
        m_connectionsTable->setColumnWidth(5, 118);
        m_connectionsTable->setColumnWidth(6, 108);
        m_connectionsTable->setColumnWidth(7, 256);
        m_connectionsTable->setColumnWidth(8, 72);
        connLayout->addWidget(m_connectionsTable, 1);

        auto *blockPane = new QWidget(splitter);
        auto *blockLayout = new QVBoxLayout(blockPane);
        blockLayout->setContentsMargins(0, 6, 0, 0);
        blockLayout->setSpacing(6);
        m_blocksTitle = new FluentQt::CaptionLabel(tr("轮询块 / 地址明细"), blockPane);
        blockLayout->addWidget(m_blocksTitle);

        m_blocksTable = new FluentQt::TableWidget(blockPane);
        m_blocksTable->setObjectName(QStringLiteral("commBlocksTable"));
        configureTablePanel(m_blocksTable, 34);
        m_blocksTable->setWordWrap(false);
        enableHorizontalWheelScroll(m_blocksTable);
        m_blocksTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_blocksTable->setColumnCount(8);
        m_blocksTable->setHorizontalHeaderLabels({tr("连接"), tr("轮询块/地址"), tr("设定周期"), tr("实际周期"),
                                                  tr("平均/最大响应"), tr("请求/失败"), tr("连续失败"), tr("最近错误")});
        auto *blockHeader = m_blocksTable->horizontalHeader();
        blockHeader->setStretchLastSection(false);
        blockHeader->setSectionResizeMode(QHeaderView::Interactive);
        blockHeader->setSectionResizeMode(7, QHeaderView::Stretch);
        m_blocksTable->setColumnWidth(0, 122);
        m_blocksTable->setColumnWidth(1, 240);
        m_blocksTable->setColumnWidth(2, 84);
        m_blocksTable->setColumnWidth(3, 96);
        m_blocksTable->setColumnWidth(4, 118);
        m_blocksTable->setColumnWidth(5, 100);
        m_blocksTable->setColumnWidth(6, 72);
        blockLayout->addWidget(m_blocksTable, 1);

        splitter->addWidget(connPane);
        splitter->addWidget(blockPane);
        splitter->setStretchFactor(0, 1);
        splitter->setStretchFactor(1, 1);
        splitter->setSizes({230, 320});
        root->addWidget(splitter, 1);

        auto *footer = new QHBoxLayout;
        footer->setContentsMargins(0, 0, 0, 0);
        footer->addStretch(1);
        auto *closeButton = new FluentQt::PrimaryPushButton(tr("关闭"), this);
        closeButton->setObjectName(QStringLiteral("commDiagClose"));
        footer->addWidget(closeButton);
        root->addLayout(footer);

        m_refreshTimer = new QTimer(this);
        m_refreshTimer->setInterval(kUiRefreshIntervalMs);
        connect(m_refreshTimer, &QTimer::timeout, this, &CommDiagnosticsWindow::refresh);

        connect(m_pauseButton, &QPushButton::toggled, this, [this](bool checked) {
            if (m_diagnostics)
                m_diagnostics->setPaused(checked);
            syncTimerState();
            if (!checked)
                refresh();
        });
        connect(m_resetButton, &QPushButton::clicked, this, [this]() {
            if (m_diagnostics) {
                m_diagnostics->reset();
                refresh();
            }
        });
        connect(m_exportButton, &QPushButton::clicked, this, &CommDiagnosticsWindow::exportCsv);
        connect(closeButton, &QPushButton::clicked, this, &QWidget::close);
        connect(m_connectionsTable, &QTableWidget::itemSelectionChanged, this, &CommDiagnosticsWindow::refreshBlocks);
        connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
                [this](FluentQt::Theme) { refresh(); });

        if (m_diagnostics) {
            connect(m_diagnostics, &QObject::destroyed, this, [this]() {
                m_diagnostics.clear();
                close();
            });
        }
        if (host) {
            new HostCloseWatcher(host, this);
        }

        QSize size(1200, 680);
        if (QScreen *screen = host && host->screen() ? host->screen() : QGuiApplication::primaryScreen()) {
            const QRect avail = screen->availableGeometry();
            size = size.boundedTo(avail.size() * 0.9);
            resize(size);
            const QPoint center = host ? host->frameGeometry().center() : avail.center();
            const QPoint topLeft(std::clamp(center.x() - size.width() / 2, avail.left(), avail.right() - size.width()),
                                 std::clamp(center.y() - size.height() / 2, avail.top(), avail.bottom() - size.height()));
            move(topLeft);
        } else {
            resize(size);
        }
    }

    ~CommDiagnosticsWindow() override
    {
        stopSampling();
    }

  protected:
    void showEvent(QShowEvent *event) override
    {
        FluentQt::FluentWidget::showEvent(event);
        if (m_diagnostics)
            m_diagnostics->setUiJitterSamplingEnabled(true);
        syncTimerState();
        refresh();
    }

    void hideEvent(QHideEvent *event) override
    {
        stopSampling();
        FluentQt::FluentWidget::hideEvent(event);
    }

    void closeEvent(QCloseEvent *event) override
    {
        stopSampling();
        FluentQt::FluentWidget::closeEvent(event);
    }

  private:
    void stopSampling()
    {
        if (m_refreshTimer)
            m_refreshTimer->stop();
        if (m_diagnostics)
            m_diagnostics->setUiJitterSamplingEnabled(false);
    }

    void syncTimerState()
    {
        if (!m_refreshTimer)
            return;
        const bool paused = m_pauseButton && m_pauseButton->isChecked();
        if (isVisible() && !paused) {
            if (!m_refreshTimer->isActive())
                m_refreshTimer->start(kUiRefreshIntervalMs);
        } else {
            m_refreshTimer->stop();
        }
    }

    QString selectedConnectionId() const
    {
        const auto rows = m_connectionsTable->selectionModel() ? m_connectionsTable->selectionModel()->selectedRows(0)
                                                               : QModelIndexList{};
        if (rows.isEmpty())
            return {};
        const auto *item = m_connectionsTable->item(rows.first().row(), 0);
        return item ? item->data(Qt::UserRole).toString() : QString();
    }

    void refresh()
    {
        if (!m_diagnostics)
            return;

        m_lastSnapshot = m_diagnostics->snapshot();
        const auto jitter = m_diagnostics->uiJitter();
        const QString cause = diagnoseRootCause(jitter, m_lastSnapshot);

        if (jitter.sampleCount > 0) {
            m_jitterLabel->setText(tr("界面抖动 P50 %1 ms · P95 %2 ms · 最大 %3 ms · %4")
                                       .arg(QString::number(jitter.p50Ms, 'f', 1),
                                            QString::number(jitter.p95Ms, 'f', 1),
                                            QString::number(jitter.maxMs, 'f', 1), cause));
        } else {
            m_jitterLabel->setText(tr("界面抖动 采样中… · %1").arg(cause));
        }

        using FluentQt::FluentSystemColor;
        using FluentQt::Theme;
        FluentSystemColor tone = FluentSystemColor::SuccessForeground;
        if (jitter.sampleCount > 0 && jitter.p95Ms > 40.0)
            tone = FluentSystemColor::CriticalForeground;
        else if (jitter.sampleCount > 0 && jitter.p95Ms >= 15.0)
            tone = FluentSystemColor::CautionForeground;
        m_jitterLabel->setTextColor(FluentQt::color(tone, Theme::Light), FluentQt::color(tone, Theme::Dark));

        const QString priorSelected = selectedConnectionId();
        const bool hadSelection = m_connectionsTable->selectionModel() &&
                                  !m_connectionsTable->selectionModel()->selectedRows(0).isEmpty();
        {
            const QSignalBlocker blocker(m_connectionsTable);
            m_connectionsTable->setRowCount(int(m_lastSnapshot.size()));
            int selectedRow = -1;
            for (int row = 0; row < m_lastSnapshot.size(); ++row) {
                const auto &conn = m_lastSnapshot.at(row);
                const QString displayId = conn.connectionId.isEmpty() ? tr("默认连接") : conn.connectionId;
                const QString protoTarget =
                    conn.protocol.isEmpty()
                        ? conn.endpoint
                        : (conn.endpoint.isEmpty() ? conn.protocol : conn.protocol + QStringLiteral(" · ") + conn.endpoint);
                const QString errRate = conn.totalRequests > 0
                                            ? QStringLiteral("%1/%2 (%3%)")
                                                  .arg(conn.failedRequests)
                                                  .arg(conn.totalRequests)
                                                  .arg(QString::number(conn.errorRatePct, 'f', 1))
                                            : (conn.rejectedFrames > 0 ? tr("拒收 %1").arg(conn.rejectedFrames)
                                                                       : QStringLiteral("0%"));
                const QStringList cells{
                    displayId,
                    protoTarget,
                    healthText(conn.health),
                    formatPeriodMs(conn.configuredPeriodMs),
                    formatActualPeriodMs(conn.actualPeriodMs),
                    formatRtt(conn.avgRttMs, conn.maxRttMs, conn.totalRequests),
                    errRate,
                    formatRateCell(conn),
                    QString::number(conn.consecutiveFailures),
                    conn.lastError,
                };
                for (int col = 0; col < m_connectionsTable->columnCount(); ++col) {
                    auto *item = m_connectionsTable->item(row, col);
                    if (!item) {
                        item = new QTableWidgetItem;
                        m_connectionsTable->setItem(row, col, item);
                    }
                    if (item->text() != cells.at(col))
                        item->setText(cells.at(col));
                }
                auto *idItem = m_connectionsTable->item(row, 0);
                idItem->setData(Qt::UserRole, conn.connectionId);
                m_connectionsTable->item(row, 1)->setToolTip(protoTarget);
                m_connectionsTable->item(row, 9)->setToolTip(conn.lastError);

                const QColor statusColor = healthColor(conn.health);
                m_connectionsTable->item(row, 2)->setData(
                    Qt::ForegroundRole, statusColor.isValid() ? QVariant(QBrush(statusColor)) : QVariant());

                if (hadSelection && conn.connectionId == priorSelected)
                    selectedRow = row;
            }
            if (selectedRow >= 0)
                m_connectionsTable->selectRow(selectedRow);
            else if (hadSelection)
                m_connectionsTable->clearSelection();
        }

        refreshBlocks();
    }

    void refreshBlocks()
    {
        const bool hasSelection = m_connectionsTable->selectionModel() &&
                                  !m_connectionsTable->selectionModel()->selectedRows(0).isEmpty();
        const QString filterConn = hasSelection ? selectedConnectionId() : QString();
        if (hasSelection) {
            const QString label = filterConn.isEmpty() ? tr("默认连接") : filterConn;
            m_blocksTitle->setText(tr("轮询块 / 地址明细 · %1").arg(label));
        } else {
            m_blocksTitle->setText(tr("轮询块 / 地址明细"));
        }

        struct BlockRow
        {
            QString connName;
            CommDiagnostics::BlockMetrics metrics;
        };
        QList<BlockRow> rows;
        for (const auto &conn : std::as_const(m_lastSnapshot)) {
            if (hasSelection && conn.connectionId != filterConn)
                continue;
            const QString displayId = conn.connectionId.isEmpty() ? tr("默认连接") : conn.connectionId;
            for (const auto &blk : conn.blocks)
                rows.append({displayId, blk});
        }

        const QSignalBlocker blocker(m_blocksTable);
        m_blocksTable->setRowCount(int(rows.size()));
        for (int row = 0; row < rows.size(); ++row) {
            const auto &entry = rows.at(row);
            const auto &blk = entry.metrics;
            const QStringList cells{
                entry.connName,
                blk.key,
                formatPeriodMs(blk.configuredPeriodMs),
                formatActualPeriodMs(blk.actualPeriodMs),
                formatRtt(blk.avgRttMs, blk.maxRttMs, blk.requests),
                QStringLiteral("%1 / %2").arg(blk.requests).arg(blk.failures),
                QString::number(blk.consecutiveFailures),
                blk.lastError,
            };
            for (int col = 0; col < m_blocksTable->columnCount(); ++col) {
                auto *item = m_blocksTable->item(row, col);
                if (!item) {
                    item = new QTableWidgetItem;
                    m_blocksTable->setItem(row, col, item);
                }
                if (item->text() != cells.at(col))
                    item->setText(cells.at(col));
            }
            m_blocksTable->item(row, 1)->setToolTip(blk.key);
            m_blocksTable->item(row, 7)->setToolTip(blk.lastError);
            const QColor failColor =
                blk.consecutiveFailures >= 3
                    ? FluentQt::color(FluentQt::FluentSystemColor::CriticalForeground)
                    : (blk.consecutiveFailures > 0 ? FluentQt::color(FluentQt::FluentSystemColor::CautionForeground)
                                                   : QColor());
            m_blocksTable->item(row, 6)->setData(Qt::ForegroundRole,
                                                 failColor.isValid() ? QVariant(QBrush(failColor)) : QVariant());
        }
    }

    void exportCsv()
    {
        if (!m_diagnostics)
            return;
        const QString suggested = QStringLiteral("comm_diagnostics_%1.csv")
                                      .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
        const QString path =
            QFileDialog::getSaveFileName(this, tr("导出诊断 CSV"), suggested, tr("CSV 文件 (*.csv)"));
        if (path.isEmpty())
            return;
        QString error;
        if (m_diagnostics->saveCsv(path, &error)) {
            FluentQt::InfoBar::success(tr("导出诊断 CSV"), tr("已保存到 %1").arg(path), Qt::Horizontal, true, 3000,
                                       FluentQt::InfoBarPosition::TopRight, this);
        } else {
            FluentQt::InfoBar::error(tr("导出失败"), error, Qt::Horizontal, true, 4000,
                                     FluentQt::InfoBarPosition::TopRight, this);
        }
    }

    QPointer<CommDiagnostics> m_diagnostics;
    QTimer *m_refreshTimer = nullptr;
    FluentQt::StrongBodyLabel *m_jitterLabel = nullptr;
    FluentQt::TogglePushButton *m_pauseButton = nullptr;
    FluentQt::PushButton *m_resetButton = nullptr;
    FluentQt::PushButton *m_exportButton = nullptr;
    FluentQt::TableWidget *m_connectionsTable = nullptr;
    FluentQt::CaptionLabel *m_blocksTitle = nullptr;
    FluentQt::TableWidget *m_blocksTable = nullptr;
    QList<CommDiagnostics::ConnectionMetrics> m_lastSnapshot;
};

} // namespace

void openCommDiagnosticsDialog(CommDiagnostics *diagnostics, QWidget *parent)
{
    if (!diagnostics)
        return;

    auto &dialogs = openDialogs();
    if (QWidget *existing = dialogs.value(diagnostics)) {
        if (existing->isMinimized())
            existing->showNormal();
        existing->show();
        existing->raise();
        existing->activateWindow();
        return;
    }

    QWidget *host = visibleWindow(parent);
    auto *window = new CommDiagnosticsWindow(diagnostics, host);
    dialogs.insert(diagnostics, window);
    QObject::connect(window, &QObject::destroyed, [diagnostics, window]() {
        auto &map = openDialogs();
        if (map.value(diagnostics) == window)
            map.remove(diagnostics);
    });
    window->show();
    window->raise();
    window->activateWindow();
}

} // namespace fhmi
