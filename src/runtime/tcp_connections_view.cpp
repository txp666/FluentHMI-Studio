#include "runtime/tcp_connections_view.h"

#include "runtime/app_dialog.h"
#include "runtime/field_help.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/link_cards.h"

#include <FluentQtWidgets/Color.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/SpinBox.h>

#include <QtCore/QDir>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>

#include <algorithm>

namespace fhmi {
namespace {

using Card = TcpConfigCardWidget;
using State = Card::State;
enum Column { Name, Address, Status, Error, ColumnCount };

bool hasLink(State state)
{
    return state == State::Connecting || state == State::Connected;
}

class ConnectionsDialog : public AppDialog
{
  public:
    ConnectionsDialog(Card *card, QWidget *parent)
        : AppDialog(tr("TCP 连接管理"), parent), m_card(card),
          m_actions(new QWidget(this)), m_table(new FluentQt::TableWidget(this))
    {
        setObjectName(QStringLiteral("tcpConnectionsDialog"));
        setAttribute(Qt::WA_DeleteOnClose);
        setPreferredSize(QSize(790, 650));
        hideCancelButton();
        yesButton()->setText(tr("关闭"));

        auto *actions = new QHBoxLayout(m_actions);
        actions->setContentsMargins(0, 0, 0, 0);
        m_connectAll = new FluentQt::PrimaryPushButton(tr("连接全部"), m_actions);
        m_connect = new FluentQt::PushButton(tr("连接所选"), m_actions);
        m_disconnect = new FluentQt::PushButton(tr("断开所选"), m_actions);
        m_edit = new FluentQt::PushButton(tr("修改地址…"), m_actions);
        auto *selectAll = new FluentQt::PushButton(tr("全选"), m_actions);
        m_connectAll->setObjectName(QStringLiteral("tcpConnectAll"));
        m_connect->setObjectName(QStringLiteral("tcpConnectSelected"));
        m_disconnect->setObjectName(QStringLiteral("tcpDisconnectSelected"));
        m_edit->setObjectName(QStringLiteral("tcpEditAddresses"));
        fluentToolTip(m_edit, tr("断开后可修改地址和端口"));
        for (auto *button : {m_connectAll, m_connect, m_disconnect, m_edit, static_cast<QPushButton *>(selectAll)})
            actions->addWidget(button);
        actions->addStretch();
        actions->addWidget(createFieldHelpButton(FieldHelpTopic::TcpTargets, m_actions));
        viewLayout()->addWidget(m_actions);

        m_table->setObjectName(QStringLiteral("tcpConnectionRows"));
        configureTablePanel(m_table, 32);
        m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setColumnCount(ColumnCount);
        m_table->setHorizontalHeaderLabels({tr("设备名称"), tr("地址"), tr("状态"), tr("失败原因")});
        enableHorizontalWheelScroll(m_table);
        auto *header = m_table->horizontalHeader();
        header->setSectionResizeMode(QHeaderView::Interactive);
        header->setSectionResizeMode(Error, QHeaderView::Stretch);
        header->resizeSection(Name, 140);
        header->resizeSection(Address, 172);
        header->resizeSection(Status, 150);
        viewLayout()->addWidget(m_table, 1);

        const auto &targets = card->targets();
        m_table->setRowCount(int(targets.size()));
        for (int row = 0; row < targets.size(); ++row) {
            const auto &target = targets.at(row);
            m_table->setItem(row, Name, new QTableWidgetItem(target.name));
            m_table->setItem(row, Address, new QTableWidgetItem);
            m_table->setItem(row, Status, new QTableWidgetItem);
            m_table->setItem(row, Error, new QTableWidgetItem);
            refreshRow(row);
        }
        connect(card, &Card::connectionChanged, this, [this](int row) {
            if (!m_closing) {
                refreshRow(row);
                updateActions();
            }
        });
        connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this, [this] {
            if (!m_closing)
                for (int row = 0; row < m_table->rowCount(); ++row)
                    refreshRow(row);
        });
        connect(m_table, &QTableWidget::itemSelectionChanged, this, &ConnectionsDialog::updateActions);
        connect(selectAll, &QPushButton::clicked, m_table, &QTableWidget::selectAll);
        connect(m_connectAll, &QPushButton::clicked, this, [this] {
            for (int row = 0; m_card && !m_closing && row < m_table->rowCount(); ++row)
                m_card->connectEndpoint(row);
        });
        connect(m_connect, &QPushButton::clicked, this, [this] {
            for (const auto &index : m_table->selectionModel()->selectedRows())
                if (m_card && !m_closing)
                    m_card->connectEndpoint(index.row());
        });
        connect(m_disconnect, &QPushButton::clicked, this, [this] {
            for (const auto &index : m_table->selectionModel()->selectedRows())
                if (m_card && !m_closing)
                    m_card->disconnectEndpoint(index.row());
        });
        connect(m_edit, &QPushButton::clicked, this, &ConnectionsDialog::editAddresses);
        connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int, int column) {
            if (column == Address && m_edit->isEnabled())
                editAddresses();
        });
        m_table->setCurrentCell(0, Name);
        updateActions();
    }

    void done(int result) override
    {
        if (m_closing)
            return;
        // The Fluent dialog stays visible during its fade-out.
        m_closing = true;
        m_actions->setEnabled(false);
        if (m_editDialog) {
            m_editDialog->setEnabled(false);
            m_editDialog->reject();
        }
        AppDialog::done(result);
    }

  private:
    void updateActions()
    {
        if (!m_card || m_closing)
            return;
        const auto selected = m_table->selectionModel()->selectedRows();
        const auto open = std::count_if(selected.cbegin(), selected.cend(), [this](const QModelIndex &index) {
            return hasLink(m_card->connectionState(index.row()));
        });
        m_connect->setEnabled(open < selected.size());
        m_disconnect->setEnabled(open > 0);
        m_edit->setEnabled(!selected.isEmpty() && open == 0);
        bool canConnect = false;
        for (int row = 0; row < m_table->rowCount() && !canConnect; ++row)
            canConnect = !hasLink(m_card->connectionState(row));
        m_connectAll->setEnabled(canConnect);
    }

    void editAddresses()
    {
        if (!m_card || m_closing || m_editDialog || !m_edit->isEnabled())
            return;
        QList<int> rows;
        for (const auto &index : m_table->selectionModel()->selectedRows())
            rows.append(index.row());
        std::sort(rows.begin(), rows.end());
        if (rows.isEmpty())
            return;

        auto *dialog = new AppDialog(tr("修改地址"), this);
        dialog->setObjectName(QStringLiteral("tcpEditAddressesDialog"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        const bool single = rows.size() == 1;
        dialog->setPreferredSize(single ? QSize(540, 380) : QSize(488, 530));
        m_editDialog = dialog;
        m_actions->setEnabled(false);
        m_table->setEnabled(false);
        connect(dialog, &QDialog::finished, this, [this] {
            m_editDialog.clear();
            if (!m_closing) {
                m_table->setEnabled(true);
                m_actions->setEnabled(true);
                updateActions();
            }
        });
        // The overlay may be parented to the window alongside this manager.
        connect(this, &QObject::destroyed, dialog, [dialog] {
            dialog->hide();
            dialog->deleteLater();
        });

        auto *hint = new FluentQt::BodyLabel(tr("修改仅用于本次运行。"), dialog);
        hint->setWordWrap(true);
        dialog->viewLayout()->addWidget(hint);
        FluentQt::LineEdit *address = nullptr;
        FluentQt::LineEdit *mapFile = nullptr;
        FluentQt::PlainTextEdit *addresses = nullptr;
        FluentQt::SpinBox *port = nullptr;
        if (single) {
            const auto &target = m_card->targets().at(rows.first());
            address = new FluentQt::LineEdit(dialog);
            address->setObjectName(QStringLiteral("tcpEditAddress"));
            address->setText(target.host);
            port = new FluentQt::SpinBox(dialog);
            port->setObjectName(QStringLiteral("tcpEditPort"));
            port->setRange(1, 65535);
            port->setValue(target.port);
            auto *addressLabel = new FluentQt::BodyLabel(tr("地址"), dialog);
            addressLabel->setBuddy(address);
            auto *portLabel = new FluentQt::BodyLabel(tr("端口"), dialog);
            portLabel->setBuddy(port);
            auto *form = new QFormLayout;
            form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            form->setSpacing(12);
            form->addRow(addressLabel, address);
            form->addRow(portLabel, port);
            mapFile = new FluentQt::LineEdit(dialog);
            mapFile->setObjectName(QStringLiteral("tcpEditModbusMapFile"));
            mapFile->setClearButtonEnabled(true);
            mapFile->setText(target.modbusMapFile);
            mapFile->setPlaceholderText(tr("跟随卡片"));
            auto *browse = new FluentQt::ToolButton(FluentQt::icon(FluentQt::FluentIcon::Folder), dialog);
            const QDir base(m_card->assetBaseDir());
            connect(browse, &QToolButton::clicked, dialog, [dialog, mapFile, base] {
                const auto file = QFileDialog::getOpenFileName(dialog, tr("选择点表文件…"), base.absoluteFilePath(mapFile->text()),
                                                               tr("JSON 点表 (*.mbmap.json *.json)"));
                if (!file.isEmpty())
                    mapFile->setText(base.relativeFilePath(file));
            });
            auto *files = new QHBoxLayout;
            files->addWidget(mapFile, 1);
            files->addWidget(browse);
            form->addRow(tr("Modbus 点表"), files);
            dialog->viewLayout()->addLayout(form);
        } else {
            auto *instructions = new FluentQt::BodyLabel(
                tr("按表格顺序填写所选 %1 台设备的地址，每行一个。端口沿用当前设置。").arg(rows.size()), dialog);
            instructions->setWordWrap(true);
            dialog->viewLayout()->addWidget(instructions);
            addresses = new FluentQt::PlainTextEdit(dialog);
            addresses->setObjectName(QStringLiteral("tcpEditAddressLines"));
            addresses->setAccessibleName(tr("地址"));
            QStringList hosts;
            for (const int row : rows)
                hosts.append(m_card->targets().at(row).host);
            addresses->setPlainText(hosts.join(u'\n'));
            dialog->viewLayout()->addWidget(addresses, 1);
        }
        auto *problem = new FluentQt::CaptionLabel(dialog);
        problem->setWordWrap(true);
        problem->hide();
        dialog->viewLayout()->addWidget(problem);
        dialog->setValidator([this, manager = QPointer(this), rows, address, addresses, port, mapFile, problem] {
            if (!manager || !m_card || m_closing)
                return false;
            auto hosts = address ? QStringList{address->text()} : addresses->toPlainText().split(u'\n');
            while (hosts.size() > rows.size() && hosts.last().trimmed().isEmpty())
                hosts.removeLast();
            QString error;
            if (hosts.size() != rows.size()) {
                error = tr("请填写 %1 行地址。").arg(rows.size());
            } else {
                if (port)
                    port->interpretText();
                QMap<int, TcpTarget> edits;
                for (qsizetype i = 0; i < rows.size(); ++i) {
                    auto target = m_card->targets().at(rows.at(i));
                    target.host = hosts.at(i);
                    if (port)
                        target.port = port->value();
                    if (mapFile)
                        target.modbusMapFile = mapFile->text().trimmed();
                    edits.insert(rows.at(i), target);
                }
                error = m_card->setTargetAddresses(edits);
            }
            problem->setText(error);
            problem->setVisible(!error.isEmpty());
            return error.isEmpty();
        });
        dialog->open();
        if (address) {
            address->setFocus();
            address->selectAll();
        } else {
            addresses->setFocus();
        }
    }

    void refreshRow(int row)
    {
        if (!m_card)
            return;
        auto *address = m_table->item(row, Address);
        const auto current = m_card->targets().at(row).endpoint();
        const auto configured = m_card->configuredEndpoint(row);
        address->setText(current);
        address->setToolTip(current == configured ? current : tr("%1\n工程地址 %2").arg(current, configured));
        auto *status = m_table->item(row, Status);
        auto *detail = m_table->item(row, Error);
        using FluentQt::FluentSystemColor;
        QColor foreground;
        QString error;
        switch (m_card->connectionState(row)) {
        case State::Disconnected:
            status->setText(tr("未连接"));
            break;
        case State::Connecting:
            status->setText(tr("连接中..."));
            foreground = FluentQt::color(FluentSystemColor::CautionForeground);
            break;
        case State::Connected:
            status->setText(tr("已连接"));
            foreground = FluentQt::color(FluentSystemColor::SuccessForeground);
            break;
        case State::Failed:
            status->setText(tr("连接失败"));
            foreground = FluentQt::color(FluentSystemColor::CriticalForeground);
            error = m_card->connectionError(row);
            break;
        }
        status->setData(Qt::ForegroundRole, foreground.isValid() ? QVariant(QBrush(foreground)) : QVariant());
        detail->setText(error);
        detail->setToolTip(error);
    }

    QPointer<Card> m_card;
    QWidget *m_actions;
    FluentQt::TableWidget *m_table;
    QPushButton *m_connectAll = nullptr;
    QPushButton *m_connect = nullptr;
    QPushButton *m_disconnect = nullptr;
    QPushButton *m_edit = nullptr;
    QPointer<AppDialog> m_editDialog;
    bool m_closing = false;
};

} // namespace

AppDialog *openTcpConnectionsDialog(TcpConfigCardWidget *card)
{
    auto *dialog = new ConnectionsDialog(card, visibleWindow(card));
    dialog->open();
    return dialog;
}

} // namespace fhmi
