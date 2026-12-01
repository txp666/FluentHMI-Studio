#include "runtime/can_channels_view.h"

#include "comm/can/can_backend.h"
#include "core/i18n.h"
#include "runtime/app_dialog.h"
#include "runtime/field_help.h"
#include "runtime/ui_helpers.h"
#include "runtime/widgets/can_widgets.h"

#include <FluentQtWidgets/Color.h>
#include <FluentQtWidgets/FluentIcon.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHeaderView>

namespace fhmi {
namespace {

QString tr(const char *message) { return QCoreApplication::translate("fhmi", message); }

FluentQt::ComboBox *overrideChoice(QWidget *parent, QStringList options, const QString &value)
{
    auto *box = new FluentQt::ComboBox(parent);
    box->addItem(tr("跟随卡片"), {}, QString());
    if (!value.isEmpty() && !options.contains(value))
        options.append(value);
    addValueItems(box, options);
    selectValue(box, value);
    return box;
}

using Card = CanConfigCardWidget;
using State = Card::ChannelState;
enum Column { Name, Parameters, Status, Detail, ColumnCount };

bool canDisconnect(State state)
{
    return state == State::Connected || state == State::Connecting;
}

bool canEdit(State state)
{
    return state == State::Disconnected || state == State::Failed;
}

class CanChannelsDialog : public AppDialog
{
  public:
    CanChannelsDialog(Card *card, QWidget *parent)
        : AppDialog(tr("CAN 通道管理"), parent), m_card(card),
          m_actions(new QWidget(this)), m_table(new FluentQt::TableWidget(this))
    {
        setObjectName(QStringLiteral("canChannelsDialog"));
        setAttribute(Qt::WA_DeleteOnClose);
        setPreferredSize(QSize(860, 520));
        hideCancelButton();
        yesButton()->setText(tr("关闭"));

        auto *actions = new QHBoxLayout(m_actions);
        actions->setContentsMargins(0, 0, 0, 0);
        m_connectAll = new FluentQt::PrimaryPushButton(tr("连接全部"), m_actions);
        m_connectAll->setObjectName(QStringLiteral("canConnectAll"));
        m_connect = new FluentQt::PushButton(tr("连接所选"), m_actions);
        m_connect->setObjectName(QStringLiteral("canConnectSelected"));
        m_disconnect = new FluentQt::PushButton(tr("断开所选"), m_actions);
        m_disconnect->setObjectName(QStringLiteral("canDisconnectSelected"));
        m_edit = new FluentQt::PushButton(tr("修改参数…"), m_actions);
        m_edit->setObjectName(QStringLiteral("canEditChannel"));
        for (auto *button : {m_connectAll, m_connect, m_disconnect, m_edit})
            actions->addWidget(button);
        actions->addStretch();
        actions->addWidget(createFieldHelpButton(FieldHelpTopic::CanMultichannel, m_actions));
        viewLayout()->addWidget(m_actions);

        m_table->setObjectName(QStringLiteral("canChannelRows"));
        configureTablePanel(m_table, 32);
        m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setColumnCount(ColumnCount);
        m_table->setHorizontalHeaderLabels({tr("通道"), tr("物理通道 / 速率"), tr("状态"), tr("失败原因 / 说明")});
        auto *header = m_table->horizontalHeader();
        header->setSectionResizeMode(QHeaderView::Interactive);
        header->setSectionResizeMode(Detail, QHeaderView::Stretch);
        header->resizeSection(Name, 180);
        header->resizeSection(Parameters, 250);
        header->resizeSection(Status, 185);
        enableHorizontalWheelScroll(m_table);
        m_table->setRowCount(int(card->channels().size()));
        for (int row = 0; row < m_table->rowCount(); ++row)
            for (int column = 0; column < ColumnCount; ++column)
                m_table->setItem(row, column, new QTableWidgetItem);
        viewLayout()->addWidget(m_table, 1);

        connect(card, &Card::channelsChanged, this, &CanChannelsDialog::refresh);
        connect(card, &QObject::destroyed, this, &QDialog::reject);
        connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged,
                this, &CanChannelsDialog::refresh);
        connect(m_table, &QTableWidget::itemSelectionChanged, this, &CanChannelsDialog::updateActions);
        connect(m_connectAll, &QPushButton::clicked, this, [this] {
            for (int row = 0; m_card && !m_closing && row < m_table->rowCount(); ++row)
                m_card->connectChannel(row);
        });
        connect(m_connect, &QPushButton::clicked, this, [this] {
            for (const auto &index : m_table->selectionModel()->selectedRows())
                if (m_card && !m_closing)
                    m_card->connectChannel(index.row());
        });
        connect(m_disconnect, &QPushButton::clicked, this, [this] {
            for (const auto &index : m_table->selectionModel()->selectedRows())
                if (m_card && !m_closing)
                    m_card->disconnectChannel(index.row());
        });
        connect(m_edit, &QPushButton::clicked, this, &CanChannelsDialog::editChannel);
        connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int, int column) {
            if (column == Parameters)
                editChannel();
        });
        m_table->setCurrentCell(0, Name);
        refresh();
    }

    void done(int result) override
    {
        if (m_closing)
            return;
        m_closing = true;
        m_actions->setEnabled(false);
        if (m_editDialog) {
            m_editDialog->setEnabled(false);
            m_editDialog->reject();
        }
        AppDialog::done(result);
    }

  private:
    void refresh()
    {
        if (!m_card || m_closing)
            return;
        using FluentQt::FluentSystemColor;
        for (int row = 0; row < m_table->rowCount(); ++row) {
            const auto settings = m_card->channelSettings(row);
            const auto label = canChannelLabel(m_card->channels().at(row));
            QString physical = settings.channel;
            if (settings.adapter == CanAdapter::Zlg)
                physical = QStringLiteral("CAN%1").arg(settings.channelIndex);
            else if (settings.adapter == CanAdapter::Virtual &&
                     (physical.isEmpty() || physical.compare(QLatin1String("loopback"), Qt::CaseInsensitive) == 0))
                physical = tr("回环");
            else if (physical.isEmpty())
                physical = tr("自动");
            const auto params = physical + QStringLiteral(" / ") + canChannelRateText(settings);
            auto detail = m_card->channelError(row);
            if (detail.isEmpty() && settings.adapter == CanAdapter::SocketCan)
                detail = CanAdapter::socketCanCommand(settings.channel, settings);

            const QStringList values{label, params, m_card->channelStatusText(row), detail};
            for (int column = 0; column < ColumnCount; ++column) {
                auto *item = m_table->item(row, column);
                item->setText(values.at(column));
                item->setToolTip(values.at(column));
            }
            QColor color;
            switch (m_card->channelState(row)) {
            case State::Connected: color = FluentQt::color(FluentSystemColor::SuccessForeground); break;
            case State::Failed: color = FluentQt::color(FluentSystemColor::CriticalForeground); break;
            case State::Connecting:
            case State::Disconnecting: color = FluentQt::color(FluentSystemColor::CautionForeground); break;
            case State::Disconnected: break;
            }
            m_table->item(row, Status)->setData(Qt::ForegroundRole, color.isValid() ? QVariant(QBrush(color)) : QVariant());
        }
        updateActions();
    }

    void updateActions()
    {
        if (!m_card || m_closing)
            return;
        const auto selected = m_table->selectionModel()->selectedRows();
        bool connectAll = false, connectSelected = false, disconnectSelected = false;
        for (int row = 0; row < m_table->rowCount() && !connectAll; ++row)
            connectAll = m_card->canConnectChannel(row);
        for (const auto &index : selected) {
            connectSelected |= m_card->canConnectChannel(index.row());
            disconnectSelected |= canDisconnect(m_card->channelState(index.row()));
        }
        m_connectAll->setEnabled(connectAll);
        m_connect->setEnabled(connectSelected);
        m_disconnect->setEnabled(disconnectSelected);
        m_edit->setEnabled(selected.size() == 1 && canEdit(m_card->channelState(selected.first().row())));
    }

    void editChannel()
    {
        if (!m_card || m_closing || m_editDialog || !m_edit->isEnabled())
            return;
        const int row = m_table->selectionModel()->selectedRows().first().row();
        const auto &target = m_card->channels().at(row);
        auto *dialog = new AppDialog(tr("修改参数…") + QStringLiteral(" · ") + canChannelLabel(target), this);
        dialog->setObjectName(QStringLiteral("canEditChannelDialog"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setPreferredSize(QSize(462, 356));
        m_editDialog = dialog;
        m_actions->setEnabled(false);
        m_table->setEnabled(false);
        connect(dialog, &QDialog::finished, this, [this] {
            m_editDialog.clear();
            if (!m_closing) {
                m_actions->setEnabled(true);
                m_table->setEnabled(true);
                updateActions();
            }
        });

        auto *hint = new FluentQt::BodyLabel(tr("修改仅用于本次运行。"), dialog);
        hint->setWordWrap(true);
        dialog->viewLayout()->addWidget(hint);
        auto *form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setSpacing(8);
        dialog->viewLayout()->addLayout(form);
        const auto read = addCanChannelFields(form, m_card->channelSettings(row), target, CanChannelEditMode::Runtime,
                                             m_card->detectedChannels());
        auto *problem = new FluentQt::CaptionLabel(dialog);
        problem->setWordWrap(true);
        problem->hide();
        dialog->viewLayout()->addWidget(problem);
        dialog->setValidator([this, row, read, problem] {
            if (!m_card || m_closing)
                return false;
            const auto error = m_card->setChannelParameters(row, read());
            problem->setText(error);
            problem->setVisible(!error.isEmpty());
            return error.isEmpty();
        });
        dialog->open();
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

AppDialog *openCanChannelsDialog(CanConfigCardWidget *card)
{
    auto *dialog = new CanChannelsDialog(card, visibleWindow(card));
    dialog->open();
    return dialog;
}

QString canChannelRateText(const CanSettings &settings)
{
    QString text = CanAdapter::bitrateText(settings.bitrate);
    if (settings.fd)
        text += QLatin1Char('/') + CanAdapter::bitrateText(settings.dataBitrate) + QStringLiteral(" FD");
    if (settings.transportEnabled())
        text += QStringLiteral(" · ") + translated(settings.transport);
    return text;
}

std::function<CanChannelTarget()> addCanChannelFields(QFormLayout *form, const CanSettings &settings,
                                                    const CanChannelTarget &target, CanChannelEditMode mode,
                                                    const QList<CanChannel> &detectedChannels, const QString &assetBaseDir)
{
    auto *parent = form->parentWidget();
    const auto caps = CanAdapter::caps(settings.adapter, settings.zlgModel);
    FluentQt::LineEdit *name = nullptr, *dbc = nullptr, *address = nullptr;
    FluentQt::ComboBox *transport = nullptr, *role = nullptr, *zlgChannel = nullptr;
    FluentQt::EditableComboBox *physical = nullptr;
    if (mode == CanChannelEditMode::Project) {
        name = new FluentQt::LineEdit(parent);
        name->setObjectName(QStringLiteral("canEditChannelName"));
        name->setText(target.name);
        form->addRow(tr("名称"), name);
    }
    if (settings.adapter == CanAdapter::Zlg) {
        zlgChannel = new FluentQt::ComboBox(parent);
        zlgChannel->setObjectName(QStringLiteral("canEditZlgChannel"));
        zlgChannel->addItem(tr("按通道顺序"), {}, QString());
        for (int i = 0; i < 8; ++i) {
            const auto index = QString::number(i);
            zlgChannel->addItem(index, {}, index);
            zlgChannel->setItemEnabled(i + 1, caps.channelCount == 0 || i < caps.channelCount);
        }
        if (target.zlgChannel)
            selectValue(zlgChannel, QString::number(*target.zlgChannel));
        form->addRow(tr("ZLG 通道"), zlgChannel);
    } else {
        physical = new FluentQt::EditableComboBox(parent);
        physical->setObjectName(QStringLiteral("canEditPhysicalChannel"));
        if (settings.adapter == CanAdapter::Virtual) {
            physical->addItem(tr("回环"), {}, QString());
            for (int i = 0; i < 4; ++i) {
                const auto bus = QStringLiteral("vcan%1").arg(i);
                physical->addItem(bus, {}, bus);
            }
            const auto channel = target.channel.toCaseFolded();
            if (channel.isEmpty() || channel == u"loopback")
                physical->setCurrentIndex(0);
            else
                physical->setCurrentText(target.channel);
            form->addRow(tr("虚拟总线"), physical);
        } else {
            physical->setPlaceholderText(tr("留空使用默认通道"));
            for (const auto &channel : detectedChannels)
                physical->addItem(channel.label, {}, channel.id);
            const int index = physical->findData(target.channel);
            if (index >= 0)
                physical->setCurrentIndex(index);
            else
                physical->setCurrentText(target.channel);
            form->addRow(tr("物理通道"), physical);
        }
    }

    auto *bitrate = overrideChoice(parent, caps.nominalBitrates.isEmpty() ? CanAdapter::nominalBitratePresets()
                                                                        : caps.nominalBitrates, target.bitrate);
    bitrate->setObjectName(QStringLiteral("canEditBitrate"));
    form->addRow(tr("波特率"), bitrate);
    auto *fd = new FluentQt::ComboBox(parent);
    fd->setObjectName(QStringLiteral("canEditFd"));
    fd->addItem(tr("跟随卡片"));
    fd->addItem(tr("开启"), {}, true);
    fd->addItem(tr("关闭"), {}, false);
    fd->setCurrentIndex(target.canFd ? (*target.canFd ? 1 : 2) : 0);
    form->addRow(QStringLiteral("CAN FD"), fd);
    auto *data = overrideChoice(parent, caps.dataBitrates.isEmpty() ? CanAdapter::dataBitratePresets()
                                                                   : caps.dataBitrates, target.dataBitrate);
    data->setObjectName(QStringLiteral("canEditDataBitrate"));
    form->addRow(tr("数据域波特率"), data);

    if (mode == CanChannelEditMode::Project) {
        auto *path = new QWidget(parent);
        auto *layout = new QHBoxLayout(path);
        layout->setContentsMargins(0, 0, 0, 0);
        dbc = new FluentQt::LineEdit(path);
        dbc->setText(target.dbcFile);
        dbc->setPlaceholderText(tr("跟随卡片"));
        dbc->setObjectName(QStringLiteral("canEditDbcFile"));
        auto *browse = new FluentQt::ToolButton(path);
        browse->setIcon(FluentQt::icon(FluentQt::FluentIcon::Folder));
        fluentToolTip(browse, tr("浏览…"));
        keepSquareBeside(browse, dbc);
        layout->addWidget(dbc, 1);
        layout->addWidget(browse);
        QObject::connect(browse, &QToolButton::clicked, dbc, [dbc, assetBaseDir] {
            const QDir base(assetBaseDir);
            const auto start = dbc->text().isEmpty() ? assetBaseDir : base.absoluteFilePath(dbc->text());
            const auto file = QFileDialog::getOpenFileName(visibleWindow(dbc), tr("选择 DBC 文件"), start,
                                                           tr("DBC 文件 (*.dbc)"));
            if (!file.isEmpty())
                dbc->setText(assetBaseDir.isEmpty() ? file : base.relativeFilePath(file));
        });
        form->addRow(tr("DBC 文件"), path);
        transport = overrideChoice(parent, CanTransportMode::options(), target.canTransport);
        form->addRow(tr("多帧协议"), transport);
        address = new FluentQt::LineEdit(parent);
        address->setText(target.canLocalAddress);
        address->setPlaceholderText(tr("跟随卡片"));
        form->addRow(tr("本地节点地址"), address);
        role = overrideChoice(parent, IsoTpRole::options(), target.canIsoTpRole);
        form->addRow(tr("ISO-TP 角色"), role);
    }

    return [target, name, physical, zlgChannel, bitrate, fd, data, dbc, transport, address, role] {
        auto result = target;
        if (physical) {
            const auto text = physical->currentText().trimmed();
            const int index = physical->findText(text);
            result.channel = index >= 0 ? physical->itemData(index).toString() : text;
        }
        if (zlgChannel) {
            const auto value = selectedValue(zlgChannel);
            result.zlgChannel = value.isEmpty() ? std::nullopt : std::optional<int>(value.toInt());
        }
        result.bitrate = selectedValue(bitrate);
        result.canFd = fd->currentIndex() == 0 ? std::nullopt : std::optional<bool>(fd->currentData().toBool());
        result.dataBitrate = selectedValue(data);
        if (name) {
            result.name = name->text();
            result.dbcFile = dbc->text();
            result.canTransport = selectedValue(transport);
            result.canLocalAddress = address->text();
            result.canIsoTpRole = selectedValue(role);
        }
        return result;
    };
}

} // namespace fhmi
