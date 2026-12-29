#include "runtime/audit_log_view.h"

#include "core/runtime_policy.h"
#include "runtime/audit_store.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Color.h>
#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/InfoBar.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Window/FluentTitleBar.h>
#include <FluentQtWidgets/Window/FluentWindow.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QTimeZone>
#include <QtCore/QTimer>
#include <QtGui/QBrush>
#include <QtGui/QGuiApplication>
#include <QtGui/QIcon>
#include <QtGui/QScreen>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <array>

namespace fhmi {
namespace {

constexpr int kAutoRefreshThrottleMs = 200;

QHash<AuditStore *, QPointer<QWidget>> &openAuditWindows()
{
    static QHash<AuditStore *, QPointer<QWidget>> windows;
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

QString formatTimestamp(qint64 tsMs)
{
    if (tsMs <= 0) {
        return {};
    }
    return QDateTime::fromMSecsSinceEpoch(tsMs, QTimeZone::systemTimeZone())
        .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

QString formatRoleCell(const QString &roleId)
{
    if (roleId.compare(QLatin1String("system"), Qt::CaseInsensitive) == 0) {
        return QCoreApplication::translate("fhmi", "系统");
    }
    if (const auto role = roleFromId(roleId)) {
        return roleDisplayName(*role);
    }
    return roleId;
}

QString formatValueTransition(const QString &oldVal, const QString &newVal)
{
    if (oldVal.isEmpty()) {
        return newVal;
    }
    if (newVal.isEmpty()) {
        return oldVal;
    }
    return QStringLiteral("%1 → %2").arg(oldVal, newVal);
}

QColor outcomeColor(WriteOutcome outcome)
{
    using FluentQt::FluentSystemColor;
    switch (outcome) {
    case WriteOutcome::Acknowledged:
    case WriteOutcome::Verified:
        return FluentQt::color(FluentSystemColor::SuccessForeground);
    case WriteOutcome::Rejected:
    case WriteOutcome::Denied:
    case WriteOutcome::Failed:
        return FluentQt::color(FluentSystemColor::CriticalForeground);
    case WriteOutcome::Isolated:
    case WriteOutcome::TimeoutUnknown:
        return FluentQt::color(FluentSystemColor::CautionForeground);
    case WriteOutcome::Submitted:
        return {};
    }
    return {};
}

class AuditLogWindow final : public FluentQt::FluentWidget
{
  public:
    AuditLogWindow(AuditStore *store, QWidget *host) : FluentQt::FluentWidget(nullptr), m_store(store)
    {
        setObjectName(QStringLiteral("auditLogWindow"));
        setAttribute(Qt::WA_DeleteOnClose);
        setMicaEffectEnabled(FluentQt::FluentConfig::instance()->isMicaEnabled());
        setWindowTitle(tr("操作审计日志"));
        setWindowIcon(host && !host->windowIcon().isNull() ? host->windowIcon()
                                                           : QIcon(QStringLiteral(":/fluenthmi/logo.png")));
        titleBar()->raise();

        m_refreshTimer = new QTimer(this);
        m_refreshTimer->setSingleShot(true);
        m_refreshTimer->setInterval(kAutoRefreshThrottleMs);
        connect(m_refreshTimer, &QTimer::timeout, this, &AuditLogWindow::reload);

        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(20, titleBar()->height() + 12, 20, 16);
        root->setSpacing(12);

        auto *toolbar = new QHBoxLayout;
        toolbar->setContentsMargins(0, 0, 0, 0);
        toolbar->setSpacing(8);

        m_searchEdit = new FluentQt::LineEdit(this);
        m_searchEdit->setObjectName(QStringLiteral("auditSearchEdit"));
        m_searchEdit->setPlaceholderText(tr("搜索操作 ID、目标、动作或详情"));
        m_searchEdit->setClearButtonEnabled(true);

        m_roleFilter = new FluentQt::ComboBox(this);
        m_roleFilter->setObjectName(QStringLiteral("auditRoleFilter"));
        m_roleFilter->setMinimumWidth(116);
        m_roleFilter->addItem(tr("全部角色"), QIcon(), QString());
        m_roleFilter->addItem(roleDisplayName(AccessRole::Observer), QIcon(), roleToId(AccessRole::Observer));
        m_roleFilter->addItem(roleDisplayName(AccessRole::Operator), QIcon(), roleToId(AccessRole::Operator));
        m_roleFilter->addItem(roleDisplayName(AccessRole::Engineer), QIcon(), roleToId(AccessRole::Engineer));
        m_roleFilter->addItem(roleDisplayName(AccessRole::Admin), QIcon(), roleToId(AccessRole::Admin));
        m_roleFilter->addItem(tr("系统"), QIcon(), QStringLiteral("system"));
        m_roleFilter->setCurrentIndex(0);

        m_outcomeFilter = new FluentQt::ComboBox(this);
        m_outcomeFilter->setObjectName(QStringLiteral("auditOutcomeFilter"));
        m_outcomeFilter->setMinimumWidth(124);
        m_outcomeFilter->addItem(tr("全部结果"), QIcon(), QString());
        constexpr std::array<WriteOutcome, 8> kOutcomes = {
            WriteOutcome::Submitted, WriteOutcome::Acknowledged, WriteOutcome::Verified, WriteOutcome::Rejected,
            WriteOutcome::Isolated,  WriteOutcome::Denied,       WriteOutcome::Failed,   WriteOutcome::TimeoutUnknown,
        };
        for (const WriteOutcome outcome : kOutcomes) {
            m_outcomeFilter->addItem(writeOutcomeLabel(outcome), QIcon(), writeOutcomeToString(outcome));
        }
        m_outcomeFilter->setCurrentIndex(0);

        m_refreshBtn = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::Sync), tr("刷新"), this);
        m_refreshBtn->setObjectName(QStringLiteral("auditRefreshButton"));

        m_exportBtn = new FluentQt::PushButton(FluentQt::icon(FluentQt::FluentIcon::SaveAs), tr("导出 CSV..."), this);
        m_exportBtn->setObjectName(QStringLiteral("auditExportCsvButton"));

        toolbar->addWidget(m_searchEdit, 1);
        toolbar->addWidget(m_roleFilter);
        toolbar->addWidget(m_outcomeFilter);
        toolbar->addWidget(m_refreshBtn);
        toolbar->addWidget(m_exportBtn);
        root->addLayout(toolbar);

        m_table = new FluentQt::TableWidget(this);
        m_table->setObjectName(QStringLiteral("auditLogTable"));
        configureTablePanel(m_table, 36);
        enableHorizontalWheelScroll(m_table);
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setColumnCount(9);
        m_table->setHorizontalHeaderLabels({
            tr("时间"),
            tr("操作 ID"),
            tr("角色"),
            tr("来源"),
            tr("动作"),
            tr("目标"),
            tr("变更值"),
            tr("结果"),
            tr("详情"),
        });
        auto *header = m_table->horizontalHeader();
        header->setStretchLastSection(false);
        header->setSectionResizeMode(QHeaderView::Interactive);
        header->setSectionResizeMode(8, QHeaderView::Stretch);
        m_table->setColumnWidth(0, 165);
        m_table->setColumnWidth(1, 130);
        m_table->setColumnWidth(2, 76);
        m_table->setColumnWidth(3, 88);
        m_table->setColumnWidth(4, 110);
        m_table->setColumnWidth(5, 135);
        m_table->setColumnWidth(6, 135);
        m_table->setColumnWidth(7, 86);
        root->addWidget(m_table, 1);

        auto *footer = new QHBoxLayout;
        footer->setContentsMargins(0, 0, 0, 0);
        footer->setSpacing(8);
        m_summaryLabel = new FluentQt::CaptionLabel(this);
        m_summaryLabel->setObjectName(QStringLiteral("auditSummaryLabel"));
        auto *closeBtn = new FluentQt::PrimaryPushButton(tr("关闭"), this);
        closeBtn->setObjectName(QStringLiteral("appDialogAccept"));
        footer->addWidget(m_summaryLabel, 1);
        footer->addWidget(closeBtn);
        root->addLayout(footer);

        connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &) { reload(); });
        connect(m_roleFilter, &FluentQt::ComboBox::currentIndexChanged, this, [this](int) { reload(); });
        connect(m_outcomeFilter, &FluentQt::ComboBox::currentIndexChanged, this, [this](int) { reload(); });
        connect(m_refreshBtn, &QPushButton::clicked, this, &AuditLogWindow::reload);
        connect(m_exportBtn, &QPushButton::clicked, this, &AuditLogWindow::onExportCsv);
        connect(closeBtn, &QPushButton::clicked, this, &QWidget::close);

        if (m_store) {
            connect(m_store, &AuditStore::entryRecorded, this, [this](const fhmi::AuditLogEntry &) {
                if (isVisible() && !m_refreshTimer->isActive()) {
                    m_refreshTimer->start();
                }
            });
            AuditStore *rawStore = m_store.data();
            connect(m_store, &QObject::destroyed, this, [this, rawStore]() {
                auto &windows = openAuditWindows();
                if (windows.value(rawStore) == this) {
                    windows.remove(rawStore);
                }
                m_store.clear();
                close();
            });
        }

        connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
                [this](FluentQt::Theme) { reload(); });

        if (host) {
            new HostCloseWatcher(host, this);
        }

        QSize size(1140, 620);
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

        reload();
    }

  private:
    void reload()
    {
        if (!m_table) {
            return;
        }
        const QString dbPath = m_store ? m_store->dbPath() : QString();
        const QString search = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
        const QString role = m_roleFilter ? m_roleFilter->currentData().toString() : QString();
        const QString outcome = m_outcomeFilter ? m_outcomeFilter->currentData().toString() : QString();

        QString err;
        const QList<AuditLogEntry> rows = AuditStore::queryLogs(dbPath, search, role, outcome, 1000, &err);
        QString countErr;
        const qint64 totalCount = err.isEmpty() ? AuditStore::countLogs(dbPath, search, role, outcome, &countErr) : 0;
        m_table->setRowCount(int(rows.size()));
        for (int r = 0; r < rows.size(); ++r) {
            const AuditLogEntry &entry = rows.at(r);
            const QString cells[] = {
                formatTimestamp(entry.timestampMs),
                entry.operationId,
                formatRoleCell(entry.actorRole),
                entry.actorSource,
                entry.actionKind,
                entry.target,
                formatValueTransition(entry.oldValue, entry.newValue),
                writeOutcomeLabel(entry.outcome),
                entry.detail,
            };
            for (int c = 0; c < 9; ++c) {
                auto *item = new QTableWidgetItem(cells[c]);
                item->setToolTip(cells[c]);
                if (c == 7) {
                    const QColor color = outcomeColor(entry.outcome);
                    if (color.isValid()) {
                        item->setForeground(QBrush(color));
                    }
                }
                m_table->setItem(r, c, item);
            }
        }

        if (!err.isEmpty()) {
            m_summaryLabel->setText(tr("加载审计日志失败：%1").arg(err));
        } else if (!countErr.isEmpty()) {
            m_summaryLabel->setText(tr("共 %1 条审计记录").arg(rows.size()));
        } else {
            m_summaryLabel->setText(tr("显示 %1 / 共 %2 条").arg(rows.size()).arg(std::max<qint64>(totalCount, rows.size())));
        }
    }

    void onExportCsv()
    {
        if (!m_store) {
            return;
        }
        QPointer<AuditLogWindow> self(this);
        const QString path =
            QFileDialog::getSaveFileName(this, tr("导出审计日志"), QStringLiteral("audit_log.csv"),
                                         tr("CSV 文件 (*.csv)"));
        if (!self || !m_store || path.isEmpty()) {
            return;
        }
        m_store->flush();
        const QString search = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
        const QString role = m_roleFilter ? m_roleFilter->currentData().toString() : QString();
        const QString outcome = m_outcomeFilter ? m_outcomeFilter->currentData().toString() : QString();
        QString err;
        if (AuditStore::exportCsv(m_store->dbPath(), path, search, role, outcome, &err)) {
            FluentQt::InfoBar::success(tr("导出成功"), tr("已导出审计日志至 %1").arg(path), Qt::Horizontal, true, 3500,
                                       FluentQt::InfoBarPosition::TopRight, this);
        } else {
            FluentQt::InfoBar::error(tr("导出失败"), err.isEmpty() ? tr("无法导出审计日志") : err, Qt::Horizontal,
                                     true, 4000, FluentQt::InfoBarPosition::TopRight, this);
        }
    }

    QPointer<AuditStore> m_store;
    QTimer *m_refreshTimer = nullptr;
    FluentQt::LineEdit *m_searchEdit = nullptr;
    FluentQt::ComboBox *m_roleFilter = nullptr;
    FluentQt::ComboBox *m_outcomeFilter = nullptr;
    FluentQt::PushButton *m_refreshBtn = nullptr;
    FluentQt::PushButton *m_exportBtn = nullptr;
    FluentQt::TableWidget *m_table = nullptr;
    FluentQt::CaptionLabel *m_summaryLabel = nullptr;
};

} // namespace

void openAuditLogDialog(AuditStore *store, QWidget *parent)
{
    if (!store) {
        return;
    }
    auto &windows = openAuditWindows();
    if (QWidget *existing = windows.value(store)) {
        if (existing->isMinimized()) {
            existing->showNormal();
        }
        existing->show();
        existing->raise();
        existing->activateWindow();
        return;
    }

    QWidget *host = visibleWindow(parent);
    auto *window = new AuditLogWindow(store, host);
    windows.insert(store, window);
    QObject::connect(window, &QObject::destroyed, [store, window]() {
        auto &map = openAuditWindows();
        if (map.value(store) == window) {
            map.remove(store);
        }
    });
    window->show();
    window->raise();
    window->activateWindow();
}

} // namespace fhmi
