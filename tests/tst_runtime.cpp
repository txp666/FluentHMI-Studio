#include "s7_test_server.h"
#include "comm/can/can_polling_backend.h"
#include "comm/can/can_initial_state.h"
#include "comm/can/can_link.h"
#include "comm/can/can_session.h"
#include "comm/comm_hub.h"
#include "comm/link.h"
#include "comm/modbus_slave.h"
#include "comm/serial_link.h"
#include "comm/tcp_link.h"
#include "core/bit_profile.h"
#include "core/frame_templates.h"
#include "core/i18n.h"
#include "core/project_logic.h"
#include "core/project_diagnostics.h"
#include "core/project_route_migration.h"
#include "core/runtime_policy.h"
#include "core/widget_pack.h"
#include "designer/canvas_item.h"
#include "designer/can_signal_editor.h"
#include "designer/command_inputs_editor.h"
#include "designer/command_preview.h"
#include "designer/design_scene.h"
#include "designer/device_point_form.h"
#include "designer/enum_mapping_editor.h"
#include "runtime/frame_bytes_view.h"
#include "designer/frame_template_editor.h"
#include "designer/project_frame_templates.h"
#include "designer/project_can_signals.h"
#include "designer/property_editor.h"
#include "designer/widget_palette.h"
#include "designer/project_logic_dialog.h"
#include "designer/project_logic_workspace.h"
#include "player/player_window.h"
#include "runtime/access_control.h"
#include "runtime/app_dialog.h"
#include "runtime/appearance.h"
#include "runtime/audit_store.h"
#include "runtime/can_recorder.h"
#include "runtime/comm_diagnostics.h"
#include "runtime/data_recorder.h"
#include "runtime/data_recorder_view.h"
#include "runtime/date_time_input.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/fault_recorder.h"
#include "runtime/fault_recorder_view.h"
#include "runtime/field_help.h"
#include "runtime/history_store.h"
#include "runtime/hmi_widget.h"
#include "runtime/modbus_poller.h"
#include "runtime/periodic_sender.h"
#include "runtime/point_simulator.h"
#include "runtime/project_data.h"
#include "runtime/receive_frame_preview.h"
#include "runtime/recipe_manager.h"
#include "runtime/runtime_context.h"
#include "runtime/runtime_surface.h"
#include "runtime/ui_helpers.h"
#include "runtime/vision_stream.h"
#include "runtime/widgets/basic_widgets.h"
#include "runtime/widgets/can_timing_dialog.h"
#include "runtime/widgets/can_widgets.h"
#include "runtime/widgets/container_widgets.h"
#include "runtime/widgets/data_widgets.h"
#include "runtime/widgets/digital_timing_widget.h"
#include "runtime/widgets/display_widgets.h"
#include "runtime/widgets/industrial_widget.h"
#include "runtime/widgets/link_cards.h"
#include "runtime/widgets/vision_widget.h"
#include "studio/ai_assistant_panel.h"
#include "studio/ai_service.h"
#include "studio/designer_page.h"
#include "studio/export_service.h"
#include "studio/preview_page.h"
#include <FluentQtWidgets/Window/FluentTitleBar.h>
#include <QtCore/QBuffer>
#include <QtCore/QCryptographicHash>
#include <QtCore/QThread>
#include <QtGui/QImageWriter>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <QtWidgets/QPlainTextEdit>

#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/DateTime/CalendarPicker.h>
#include <FluentQtWidgets/DateTime/PickerBase.h>
#include <FluentQtWidgets/Navigation/Pivot.h>
#include <FluentQtWidgets/Navigation/SegmentedWidget.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/InfoBadge.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/Menu.h>
#include <FluentQtWidgets/Widgets/RealtimePlotWidget.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>
#include <FluentQtWidgets/Widgets/Selection.h>
#include <FluentQtWidgets/Widgets/Slider.h>
#include <FluentQtWidgets/Widgets/SwitchButton.h>
#include <FluentQtWidgets/Widgets/TabView.h>

#include <QtCore/QCryptographicHash>
#include <QtCore/QDirIterator>
#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QLockFile>
#include <QtCore/QMap>
#include <QtCore/QProcess>
#include <QtCore/QSaveFile>
#include <QtCore/QScopeGuard>
#include <QtCore/QSemaphore>
#include <QtCore/QSettings>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtCore/QTimeZone>
#include <QtCore/QRegularExpression>
#include <QtGui/QImage>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QScreen>
#include <QtGui/QClipboard>
#include <QtGui/QTextCursor>
#include <QtGui/QTextDocument>
#include <QtGui/QWheelEvent>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlError>
#include <QtSql/QSqlQuery>
#include <QtTest/QAbstractItemModelTester>
#include <QtTest/QtTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QDateTimeEdit>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGraphicsView>
#include <QtWidgets/QGraphicsProxyWidget>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QMenu>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStyleOptionHeader>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTableView>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QTreeWidget>

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>
#include <utility>

using namespace fhmi;

namespace {

// A link that is connected until told otherwise, records what is sent, and injects received bytes.
class FakeLink : public Link
{
  public:
    using Link::Link;
    QString description() const override { return QStringLiteral("fake"); }
    bool isConnected() const override { return m_connected; }
    bool canSend() const override { return m_connected && m_sendable; }
    bool hasPendingWrite(const QString &) const override { return busy; }
    void close() override {}
    void setConnected(bool connected)
    {
        if (connected != m_connected) {
            m_connected = connected;
            emit connectedChanged(connected);
        }
    }
    // Off: connected without a device to send to, as a listening server before one connects.
    void setSendable(bool sendable)
    {
        if (sendable != m_sendable) {
            m_sendable = sendable;
            emit canSendChanged();
        }
    }
    void inject(const QByteArray &bytes) { deliver(defaultParser(), bytes); }
    QList<QByteArray> sent;
    bool busy = false;
    QByteArray replyOnWrite;
    bool rejectWrite = false;

  protected:
    qint64 writeBytes(const QByteArray &bytes) override
    {
        if (!replyOnWrite.isEmpty())
            inject(replyOnWrite);
        if (rejectWrite)
            return -1;
        sent.append(bytes);
        return bytes.size();
    }

  private:
    bool m_connected = true;
    bool m_sendable = true;
};

class ReceiveCanBackend final : public CanBackend
{
  public:
    bool open(const CanSettings &, QString *) override { m_open = true; return true; }
    void close() override { m_open = false; }
    bool isOpen() const override { return m_open; }
    QString description() const override { return QStringLiteral("CAN test bus"); }
    bool send(const CanFrame &frame, QString *) override
    {
        writes.append(frame);
        emit framesSent({frame});
        if (!replyOnSend.isEmpty())
            inject(std::exchange(replyOnSend, {}));
        return true;
    }
    void inject(const QList<CanFrame> &frames) { emit framesReceived(frames); }

    QList<CanFrame> writes;
    QList<CanFrame> replyOnSend;

  private:
    bool m_open = false;
};

class ReceiveCanLink final : public CanLink
{
  public:
    ReceiveCanBackend *bus = nullptr;

  protected:
    std::unique_ptr<CanBackend> createBackend(const QString &, QString *) override
    {
        auto backend = std::make_unique<ReceiveCanBackend>();
        bus = backend.get();
        return backend;
    }
};

// A PLC behind Modbus TCP with the given holding registers: it answers FC 1 and FC 3 reads (coil 0 on)
// and echoes writes; `exception` answers instead with that exception code.
QByteArray plcReply(const QByteArray &adu, const QHash<int, quint16> &hr, int exception = 0)
{
    const int address = quint8(adu.at(8)) << 8 | quint8(adu.at(9));
    const int count = quint8(adu.at(10)) << 8 | quint8(adu.at(11));
    QByteArray pdu = adu.mid(7, 5);
    if (exception) {
        pdu = QByteArray(1, char(adu.at(7) | 0x80)) + char(exception);
    } else if (adu.at(7) == 3) {
        pdu = QByteArray::fromHex("03") + char(2 * count);
        for (int i = 0; i < count; ++i) {
            pdu.append(char(hr.value(address + i) >> 8)).append(char(hr.value(address + i)));
        }
    } else if (adu.at(7) == 1) {
        pdu = QByteArray::fromHex("01") + char((count + 7) / 8) + QByteArray((count + 7) / 8 - 1, 0);
        pdu.insert(2, char(1));
    }
    QByteArray reply = adu.left(4);
    reply.append(char(0)).append(char(pdu.size() + 1)).append(adu.at(6));
    return reply + pdu;
}

// The PDUs (function code on) of the Modbus TCP requests sent.
QList<QByteArray> pdus(const QList<QByteArray> &adus)
{
    QList<QByteArray> out;
    for (const QByteArray &adu : adus) {
        out.append(adu.mid(7));
    }
    return out;
}

// Emits the Modbus poller's timer timeout, as if its interval had passed.
void tickPoller(RuntimeContext *context)
{
    auto *timer = context->modbusPoller()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
    QVERIFY(timer && timer->isActive());
    QMetaObject::invokeMethod(timer, "timeout");
}

// The grid of a link card's field rows.
QGridLayout *fieldGrid(QWidget *card)
{
    for (int i = 0; i < card->layout()->count(); ++i) {
        if (auto *grid = qobject_cast<QGridLayout *>(card->layout()->itemAt(i)->layout())) {
            return grid;
        }
    }
    return nullptr;
}

QJsonObject modbusDisplay(const char *id, int address, int period, int tab)
{
    return QJsonObject{{"id", id},
                       {"type", "NumericDisplay"},
                       {"tabIndex", tab},
                       {"geometry", QJsonObject{{"x", 10}, {"y", 10 + 100 * (address % 2)}, {"w", 160}, {"h", 90}}},
                       {"binding", QJsonObject{{"parseMode", "Modbus"}, {"mbArea", "保持寄存器"},
                                               {"mbRegIndex", address}, {"mbPeriod", period}}}};
}

// A TCP link card, client unless the properties say otherwise.
QJsonObject tcpCard(const char *id, int y, const QJsonObject &props)
{
    return QJsonObject{{"id", id},
                       {"type", "TcpConfigCard"},
                       {"geometry", QJsonObject{{"x", 200}, {"y", y}, {"w", 380}, {"h", 250}}},
                       {"properties", props}};
}

QJsonObject setParameter(const QString &target, const QString &expression)
{
    return {{"kind", "setParameter"}, {"target", target}, {"expression", expression}};
}

QJsonObject writePoint(const QString &target, const QString &expression)
{
    return {{"kind", "writePoint"}, {"target", target}, {"expression", expression}};
}

QJsonObject rule(const QString &name, const QString &trigger, const QJsonArray &actions, const QString &condition = {})
{
    return {{"name", name}, {"trigger", trigger}, {"condition", condition}, {"actions", actions}};
}

QJsonObject onPage(QJsonObject rule, const QString &id, int index)
{
    rule.insert("tabWidgetId", id);
    rule.insert("tabIndex", index);
    return rule;
}

QJsonObject tabs(const QString &id, const QJsonArray &children = {}, int parentPage = 0)
{
    return {{"id", id}, {"type", "TabWidget"}, {"tabIndex", parentPage},
            {"properties", QJsonObject{{"tabNames", "Manual\nAuto"}}}, {"children", children}};
}

QJsonObject parameter(const QString &name, QJsonValue initial = 0)
{
    return {{"name", name}, {"initialValue", initial}};
}

QJsonObject modbusPoint(const QString &name, const QString &source, int address,
                        const QString &area = "保持寄存器", const QString &type = "uint16", int bit = -1)
{
    return {{"name", name}, {"binding", QJsonObject{{"parseMode", "Modbus"}, {"sourceCardId", source},
        {"mbArea", area}, {"mbRegIndex", address}, {"mbDataType", type}, {"mbBit", bit}}}};
}

// A device behind a TCP socket: the Modbus TCP requests it has received so far, whole ADUs only.
struct TcpDevice
{
    explicit TcpDevice(QTcpSocket *peer) : socket(peer) {}

    QTcpSocket *socket = nullptr;
    QByteArray pending;
    QList<QByteArray> received;

    const QList<QByteArray> &requests()
    {
        pending += socket->readAll();
        while (pending.size() >= 6) {
            const qsizetype size = 6 + (quint8(pending.at(4)) << 8 | quint8(pending.at(5)));
            if (pending.size() < size) {
                break;
            }
            received.append(pending.left(size));
            pending.remove(0, size);
        }
        return received;
    }
};

QStringList exampleFiles()
{
    QStringList files;
    QDirIterator it(QStringLiteral(FHMI_EXAMPLES_DIR), {QStringLiteral("*.uidp")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        files.append(it.next());
    }
    return files;
}

// What a save writes for a widget tree, with the optional keys a writer may omit.
QJsonArray normalized(const QJsonArray &widgets)
{
    QJsonArray out;
    for (const QJsonValue &value : widgets) {
        QJsonObject widget = value.toObject();
        if (widget.value(QStringLiteral("tabIndex")).toInt(0) == 0) {
            widget.remove(QStringLiteral("tabIndex"));
        }
        if (widget.value(QStringLiteral("binding")).toObject().isEmpty()) {
            widget.remove(QStringLiteral("binding"));
        }
        const QJsonArray children = normalized(widget.value(QStringLiteral("children")).toArray());
        if (children.isEmpty()) {
            widget.remove(QStringLiteral("children"));
        } else {
            widget.insert(QStringLiteral("children"), children);
        }
        widget.insert(QStringLiteral("properties"),
                      normalizedWidgetProperties(widget.value(QStringLiteral("type")).toString(),
                                                widget.value(QStringLiteral("properties")).toObject()));
        out.append(widget);
    }
    return out;
}

QJsonObject jsonObject(const char *text) { return QJsonDocument::fromJson(text).object(); }

// The frame format of the parser spec's example A: AA 55 | LEN | CMD | temp (LE) | hum | SUM.
const char *const kHexConfigA = R"json({"header": "AA55", "footer": "", "lengthOffset": 2, "checksum": "和校验",
    "fields": [["cmd", 1, 1, "uint8"], ["temp", 2, 2, "int16", "小端(LE)"], ["hum", 4, 1, "uint8"]]})json";
// Example C: a header, and a silence to end the frame.
const char *const kHexConfigIdle = R"json({"header": "7E", "footer": "", "idleTimeout": 200,
    "fields": [["a", 0, 1, "uint8"]]})json";
const QByteArray kFrameA = QByteArray::fromHex("AA550401F6FF3C35");
const QByteArray kFrameA2 = QByteArray::fromHex("AA550402100028"
                                                "3D");

QList<QByteArray> rawOf(const QSignalSpy &spy)
{
    QList<QByteArray> out;
    for (const QList<QVariant> &args : spy) {
        out.append(args.first().toByteArray());
    }
    return out;
}

qlonglong messageValue(const QSignalSpy &spy, int index, const char *key)
{
    return spy.at(index).first().value<Message>().value(QLatin1String(key)).toLongLong();
}

// The editor next to a form label; the first match anywhere under `root`.
QWidget *fieldFor(QWidget *root, const QString &label)
{
    for (QFormLayout *form : root->findChildren<QFormLayout *>()) {
        for (int row = 0; row < form->rowCount(); ++row) {
            QLayoutItem *caption = form->itemAt(row, QFormLayout::LabelRole);
            auto *text = caption ? qobject_cast<QLabel *>(caption->widget()) : nullptr;
            if (!text && caption && caption->widget()) {
                text = caption->widget()->findChild<QLabel *>(); // a label with a help button beside it
            }
            if (text && text->text() == label) {
                QLayoutItem *field = form->itemAt(row, QFormLayout::FieldRole);
                return field ? field->widget() : nullptr;
            }
        }
    }
    return nullptr;
}

bool labelShown(QWidget *root, const QString &text)
{
    for (QLabel *label : root->findChildren<QLabel *>()) {
        if (label->text() == text && label->isVisible()) {
            return true;
        }
    }
    return false;
}

QJsonObject replyButtonProperties(const QString &target = QStringLiteral("device"))
{
    return {{"command", "+++"}, {"commandNewline", "\\r\\n"}, {"commandTargetId", target},
            {"waitForReply", true}, {"replyTimeoutMs", 50}, {"replySuccess", "OK"}, {"replyFailure", "ERR"}};
}

void compareReplyNotice(const QSignalSpy &notices, const QString &content, const QString &type)
{
    QCOMPARE(notices.size(), 1);
    QCOMPARE(notices.first().at(0).toString(), QStringLiteral("提示"));
    QCOMPARE(notices.first().at(1).toString(), content);
    QCOMPARE(notices.first().at(2).toString(), type);
}

bool addExistingCommandInput(AppDialog *dialog, const QString &id)
{
    const auto *menu = dialog->findChild<FluentQt::RoundMenu *>(QStringLiteral("existingCommandInputs"));
    if (!menu)
        return false;
    for (auto *action : menu->findChildren<QAction *>()) {
        if (action->data().toString() == id) {
            action->trigger();
            return true;
        }
    }
    return false;
}

QStringList labelTexts(QWidget *root)
{
    QStringList texts;
    for (QLabel *label : root->findChildren<QLabel *>()) {
        texts.append(label->text());
    }
    return texts;
}

// The label showing `text` under `root`, for its tooltip.
QLabel *labelWith(QWidget *root, const QString &text)
{
    for (QLabel *label : root->findChildren<QLabel *>()) {
        if (label->text() == text && label->isVisible()) {
            return label;
        }
    }
    return nullptr;
}

QPushButton *buttonFor(QWidget *root, const QString &text)
{
    for (QPushButton *button : root->findChildren<QPushButton *>()) {
        if (button->text() == text) {
            return button;
        }
    }
    return nullptr;
}

} // namespace

class TestRuntime : public QObject
{
    Q_OBJECT

    QTemporaryDir m_settingsDir;

  private slots:

    void automationTabLifecycleAndNestedScope()
    {
        Project project;
        project.widgets = {tabs("outer", {QJsonObject{{"type", "GroupBox"}, {"id", "group"}, {"children", QJsonArray{tabs("left")}}},
                                          tabs("right", {}, 1)})};
        const auto event = [](int number) { return QJsonArray{setParameter("event", QString::number(number))}; };
        QJsonArray rules{rule("start", "startup", event(1), "T['enabled']"),
                         rule("skip startup", "startup", event(2), "0"),
                         rule("skip shutdown", "shutdown", event(98), "0"),
                         rule("stop", "shutdown", event(99), "T['ready']"),
                         rule("last page exited", "conditionRising", {setParameter("ready", "1")}, "T['event'] == 60")};
        for (const auto &[id, base] : QList<QPair<QString, int>>{{"outer", 10}, {"left", 30}, {"right", 50}}) {
            for (int page = 0; page < 2; ++page) {
                rules.append(onPage(rule(QString::number(base + page), "pageEnter", event(base + page)), id, page));
                rules.append(onPage(rule(QString::number(base + 10 + page), "pageLeave", event(base + 10 + page)), id, page));
            }
        }
        auto disabled = rule("disabled", "startup", event(3));
        disabled.insert("enabled", false);
        rules.append(disabled);
        project.logic = {{"points", QJsonArray{parameter("event"), parameter("enabled", true), parameter("ready")}}, {"rules", rules}};

        QList<int> events;
        RuntimeSurface surface;
        connect(surface.context()->projectData(), &ProjectData::valuesChanged, &surface, [&](const Message &message) {
            if (const auto value = message.value("event"); value.toInt() > 0)
                events.append(value.toInt());
        });
        surface.build(project, false);
        QVERIFY(events.isEmpty());
        surface.build(project);
        QCOMPARE(events, (QList<int>{1, 10, 30}));
        auto *outer = surface.context()->registeredWidget("outer")->findChild<QTabWidget *>("hmiTabs");
        auto *right = surface.context()->registeredWidget("right")->findChild<QTabWidget *>("hmiTabs");
        QVERIFY(outer && right);
        events.clear();
        right->setCurrentIndex(1); // Hidden by an ancestor.
        QVERIFY(events.isEmpty());
        outer->setCurrentIndex(1);
        QCOMPARE(events, (QList<int>{20, 40, 11, 51}));
        events.clear();
        right->setCurrentIndex(0);
        QCOMPARE(events, (QList<int>{61, 50}));
        events.clear();
        surface.clear();
        QCOMPARE(events, (QList<int>{21, 60, 99}));
        events.clear();
        surface.clear();
        QVERIFY(events.isEmpty());
    }

    void automationConditionEdgesAndUnknownSamples()
    {
        FakeLink link;
        Project project;
        project.widgets = {QJsonObject{{"type", "SerialConfigCard"}, {"id", "sensor"}}};
        project.logic = {{"points", QJsonArray{parameter("rises"), parameter("falls"), parameter("text", ""),
            parameter("skipped", 7), QJsonObject{{"name", "temp"}, {"binding", QJsonObject{{"key", "temp"}, {"sourceCardId", "sensor"}}}}}},
            {"rules", QJsonArray{rule("unknown gate", "startup", {setParameter("skipped", "0")}, "T['temp']"),
                rule("unknown action", "startup", {setParameter("skipped", "T['temp']"), setParameter("text", "1 > 0")}),
                rule("first true", "conditionRising", {setParameter("rises", "T['rises'] + 1")}, "T['temp'] >= 55"),
                rule("recovered", "conditionFalling", {setParameter("falls", "T['falls'] + 1")}, "T['temp'] >= 55")}}};
        RuntimeSurface surface;
        surface.build(project);
        auto *data = surface.context()->projectData();
        QCOMPARE(data->values().value("skipped").toInt(), 7);
        QCOMPARE(data->values().value("text").toString(), QStringLiteral("true"));
        QVERIFY(!data->evaluateExpression("T['temp']").isValid());
        surface.context()->hub()->addLink(&link, "sensor");
        link.inject("temp=25\n");
        QCOMPARE(data->values().value("falls").toInt(), 0); // An initial healthy sample is not a recovery.
        for (int i = 0; i < 5; ++i)
            link.inject("temp=60\n");
        QCOMPARE(data->values().value("rises").toInt(), 1);
        link.setConnected(false);
        QVERIFY(!data->evaluateExpression("T['temp'] >= 55").isValid());
        QCOMPARE(data->values().value("falls").toInt(), 0);
        link.setConnected(true);
        link.inject("temp=65\n");
        QCOMPARE(data->values().value("rises").toInt(), 1);
        link.setConnected(false);
        link.setConnected(true);
        link.inject("temp=54\n");
        link.inject("temp=53\n");
        QCOMPARE(data->values().value("falls").toInt(), 1);
        link.inject("temp=55\n");
        QCOMPARE(data->values().value("rises").toInt(), 2);
    }

    void automationGlobalAndPageTimers()
    {
        auto global = rule("global", "periodic", {setParameter("hb", "(T['hb'] + 1) % 100")});
        global.insert("intervalMs", 50);
        auto scoped = onPage(rule("page", "periodic", {setParameter("ticks", "T['ticks'] + 1")}, "T['gate']"), "nested", 0);
        scoped.insert("intervalMs", 50);
        Project project;
        project.widgets = {tabs("outer", {tabs("nested")})};
        project.logic = {{"points", QJsonArray{parameter("hb", 99), parameter("ticks"), parameter("gate", true)}},
                         {"rules", QJsonArray{global, scoped}}};
        RuntimeSurface surface;
        surface.build(project);
        auto *data = surface.context()->projectData();
        bool wrapped = false;
        connect(data, &ProjectData::valuesChanged, this, [&](const Message &m) {
            if (m.contains("hb") && m.value("hb").toInt() == 0)
                wrapped = true;
        });
        const auto ticks = [&] { return data->values().value("ticks").toInt(); };
        QTRY_VERIFY_WITH_TIMEOUT(wrapped && ticks() >= 1, 1500);
        auto *outer = surface.context()->registeredWidget("outer")->findChild<QTabWidget *>("hmiTabs");
        auto *nested = surface.context()->registeredWidget("nested")->findChild<QTabWidget *>("hmiTabs");
        QVERIFY(outer && nested);
        outer->setCurrentIndex(1);
        const auto pause = ticks(), hb = data->values().value("hb").toInt();
        QTRY_VERIFY_WITH_TIMEOUT(data->values().value("hb").toInt() >= hb + 2, 1500);
        QCOMPARE(ticks(), pause);
        outer->setCurrentIndex(0);
        QTRY_VERIFY_WITH_TIMEOUT(ticks() > pause, 1500);
        nested->setCurrentIndex(1);
        const auto secondPause = ticks();
        QTest::qWait(125);
        QCOMPARE(ticks(), secondPause);
        data->setParameter("gate", "false");
        nested->setCurrentIndex(0);
        QTest::qWait(125);
        QCOMPARE(ticks(), secondPause);
        data->setParameter("gate", "true");
        QTRY_VERIFY_WITH_TIMEOUT(ticks() > secondPause, 1500);
        surface.context()->setActive(false);
        const auto stopped = ticks(), stoppedHb = data->values().value("hb").toInt();
        QTest::qWait(125);
        QCOMPARE(ticks(), stopped);
        QCOMPARE(data->values().value("hb").toInt(), stoppedHb);
        surface.clear();
    }

    void automationLimitsSynchronousParameterCycles()
    {
        const auto edge = [](const char *trigger, const char *input, const char *target, const char *value) {
            return rule(QString(input) + trigger, trigger,
                        {setParameter("count", "T['count'] + 1"), setParameter(target, value)},
                        QString("T['%1']").arg(input));
        };
        Project project;
        project.logic = {{"points", QJsonArray{parameter("A"), parameter("B"), parameter("count")}},
            {"rules", QJsonArray{edge("conditionRising", "A", "B", "1"), edge("conditionRising", "B", "A", "0"),
                                 edge("conditionFalling", "A", "B", "0"), edge("conditionFalling", "B", "A", "1")}}};
        RuntimeSurface surface;
        surface.build(project);
        auto *data = surface.context()->projectData();
        QCOMPARE(data->values().value("count").toInt(), 0);
        QVERIFY(data->setParameter("A", "1"));
        QCOMPARE(data->values().value("count").toInt(), 8);
        QVERIFY(data->setParameter("A", "0"));
        QVERIFY(data->setParameter("A", "1"));
        QCOMPARE(data->values().value("count").toInt(), 17);
    }

    void scaledModbusPointWrites_data()
    {
        QTest::addColumn<bool>("local");
        QTest::addColumn<int>("function");
        QTest::newRow("master-FC06") << false << 6;
        QTest::newRow("master-FC16") << false << 16;
        QTest::newRow("local-FC06") << true << 6;
        QTest::newRow("local-FC16") << true << 16;
    }

    void scaledModbusPointWrites()
    {
        QFETCH(bool, local);
        QFETCH(int, function);
        QJsonObject card{{"defaultParser", "modbus_tcp"}, {"slaveHrCount", 16}, {"slaveInit", "hr10=653"}};
        if (local)
            card.insert("modbusRole", "从站");
        auto point = modbusPoint("Temperature", "plc", 10);
        auto binding = point.value("binding").toObject();
        binding.insert("mbScale", 0.1); binding.insert("mbOffset", -40);
        binding.insert("mbWriteFunc", function); binding.insert("mbAccess", "RW"); binding.insert("mbPeriod", 25);
        point.insert("binding", binding);
        // Both controls omit mbFunc: their different widget defaults must yield to the same point.
        const QJsonObject send{{"commandMode", "Modbus"}, {"mbWritePoint", "Temperature"}};
        auto buttonProps = send;
        buttonProps.insert("mbValue", "25.3");
        auto inputProps = send;
        inputProps.insert("mbInputId", pointInputId("setpoint"));
        Project project;
        project.widgets = {tcpCard("plc", 0, card),
            QJsonObject{{"id", "send"}, {"type", "PushButton"}, {"properties", buttonProps}},
            QJsonObject{{"id", "entry"}, {"type", "LineEdit"}, {"properties", send}},
            QJsonObject{{"id", "sendInput"}, {"type", "PushButton"}, {"properties", inputProps}}};
        project.logic = {{"points", QJsonArray{point, parameter("armed"), parameter("setpoint", 25.3)}}, {"rules",
            QJsonArray{rule("set temperature", "conditionRising", {writePoint("Temperature", "25.3")}, "T['armed']")}}};
        QString error;
        Project loaded;
        QVERIFY2(Project::fromJson(project.toJson(), &loaded, &error), qPrintable(error));

        ModbusSlave remote({1}, ModbusSlaveStore::fromProperties(card));
        FakeLink link;
        QVERIFY(link.setParser("modbus_tcp", {}));
        RuntimeSurface surface;
        surface.build(loaded);
        auto *context = surface.context();
        auto *data = context->projectData();
        auto *slave = &remote;
        if (local) {
            QCOMPARE(context->hub()->modbusSlaves().size(), 1);
            slave = context->hub()->modbusSlaves().first();
        } else {
            // Drive the real master, slave and poller over an in-memory TCP ADU transport.
            connect(&link, &Link::bytesSent, &link, [&](const QByteArray &adu) {
                link.inject(remote.request(ModbusFraming::Tcp, adu).reply);
            }, Qt::QueuedConnection);
            context->hub()->addLink(&link, "plc");
        }
        auto *button = surface.widgets().at(1)->findChild<QPushButton *>();
        auto *edit = surface.widgets().at(2)->findChild<QLineEdit *>();
        auto *inputButton = surface.widgets().at(3)->findChild<QPushButton *>();
        QVERIFY(button && edit && inputButton);
        QTRY_VERIFY(qFuzzyCompare(data->sample("Temperature").value.toDouble(), 25.3));
        const double initial = data->sample("Temperature").value.toDouble();
        const auto expected = QByteArray::fromHex(function == 6 ? "06000a028d" : "10000a000102028d");
        const auto verifyWrite = [&](auto invoke) {
            QVERIFY(slave->write("hr", 10, {0}));
            QTRY_COMPARE(data->sample("Temperature").value.toDouble(), -40.0);
            link.sent.clear();
            invoke();
            QTRY_COMPARE(slave->store().value("hr", 10), quint16(653));
            QTRY_COMPARE(data->sample("Temperature").value.toDouble(), initial);
            if (!local)
                QCOMPARE(pdus(link.sent).count(expected), 1);
        };
        verifyWrite([&] { button->click(); });
        verifyWrite([&] { inputButton->click(); });
        verifyWrite([&] {
            edit->setText("25.3");
            QVERIFY(QMetaObject::invokeMethod(edit, "returnPressed"));
        });
        verifyWrite([&] { QVERIFY(data->setParameter("armed", "1")); });
    }

    void modbusScalePropertyEditors()
    {
        Project project;
        const QJsonObject widget{{"type", "NumericDisplay"}, {"id", "display"},
                                 {"binding", QJsonObject{{"parseMode", "Modbus"}}}};
        std::unique_ptr<CanvasItem> item(CanvasItem::fromJson(widget, QString()));
        PropertyEditor editor;
        editor.setProject(&project);
        editor.showItem(item.get());
        editor.show();
        auto *scale = editor.findChild<QLineEdit *>("binding.mbScale");
        auto *offset = editor.findChild<QLineEdit *>("binding.mbOffset");
        QVERIFY(scale && offset);
        QVERIFY(scale->isVisible() && offset->isVisible());
        scale->setText("0.1"); offset->setText("-40");
        QCOMPARE(item->binding().value("mbScale").toDouble(), 0.1);
        QCOMPARE(item->binding().value("mbOffset").toDouble(), -40.0);
        scale->setText("0");
        QCOMPARE(item->binding().value("mbScale").toDouble(), 0.1);
        scale->setText("1"); offset->setText("0");
        QVERIFY(!item->binding().contains("mbScale") && !item->binding().contains("mbOffset"));
        auto *bit = qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("位号")));
        QVERIFY(bit);
        bit->setValue(3);
        QVERIFY(scale->isHidden() && offset->isHidden());
        bit->setValue(-1);
        auto *area = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("读取区")));
        QVERIFY(area);
        area->setCurrentIndex(area->findData(QStringLiteral("线圈")));
        QVERIFY(scale->isHidden() && offset->isHidden());
    }

    void automationStartupWritesLocalModbusTable()
    {
        Project project;
        project.widgets = {tcpCard("sim", 0, {{"defaultParser", "modbus_tcp"}, {"modbusRole", "从站"},
                                              {"slaveHrCount", 10}, {"slaveCoCount", 4}, {"slaveInit", "hr0=4"}})};
        project.logic = {{"points", QJsonArray{modbusPoint("bit", "sim", 0, "保持寄存器", "uint16", 1),
            modbusPoint("word", "sim", 0), modbusPoint("wide", "sim", 1, "保持寄存器", "uint32"),
            modbusPoint("coil", "sim", 0, "线圈"), parameter("seen")}},
            {"rules", QJsonArray{
                rule("initial edge", "conditionRising", {setParameter("seen", "T['word']")}, "T['word'] == 4"),
                rule("init", "startup", {writePoint("bit", "2"), writePoint("coil", "-5"),
                                         writePoint("wide", "65539")}, "T['seen'] == 4"),
                rule("clear bit", "conditionRising", {writePoint("bit", "0"), writePoint("coil", "0")},
                     "T['seen'] == 8")}}};
        RuntimeSurface surface;
        surface.build(project);
        auto *data = surface.context()->projectData();
        QCOMPARE(data->values().value("seen").toInt(), 4); // Initial edge saw deliverSlaveStart before startup.
        const auto slaves = surface.context()->hub()->modbusSlaves();
        QCOMPARE(slaves.size(), 1);
        auto *slave = slaves.first();
        QCOMPARE(slave->store().value("hr", 0), quint16(6));
        QCOMPARE(slave->store().value("co", 0), quint16(1));
        QCOMPARE(slave->store().value("hr", 1), quint16(1));
        QCOMPARE(slave->store().value("hr", 2), quint16(3));
        QVERIFY(data->setParameter("seen", "8"));
        QCOMPARE(slave->store().value("hr", 0), quint16(4));
        QCOMPARE(slave->store().value("co", 0), quint16(0));
    }

    void automationDrainsShutdownResetOverModbusTcp()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        Project project;
        project.widgets = {tcpCard("plc", 0, {{"defaultParser", "modbus_tcp"}, {"defaultHost", "127.0.0.1"},
                                              {"defaultPort", int(server.serverPort())}})};
        project.logic = {{"points", QJsonArray{parameter("armed"), parameter("reset", 100), modbusPoint("out", "plc", 12)}},
            {"rules", QJsonArray{rule("initial reset", "startup", {setParameter("reset", "0")}),
                                 rule("arm", "conditionRising", {writePoint("out", "4660")}, "T['armed']"),
                                 rule("stop", "shutdown", {writePoint("out", "T['reset']")}, "T['armed']")}}};
        RuntimeSurface surface;
        surface.build(project);
        auto *context = surface.context();
        context->modbusPoller()->setActive(false);
        auto *open = buttonFor(context->registeredWidget("plc"), QStringLiteral("连接"));
        QVERIFY(open);
        open->click();
        QTRY_VERIFY(server.hasPendingConnections() && context->hub()->isConnected());
        TcpDevice device(server.nextPendingConnection());
        QVERIFY(context->projectData()->setParameter("armed", "1"));
        QTRY_COMPARE(device.requests().size(), 1);
        QCOMPARE(device.received.first().mid(7), QByteArray::fromHex("06000c1234"));
        // Keep the first write in flight until clear() is draining the queued reset.
        QTimer::singleShot(25, device.socket, [&] { device.socket->write(plcReply(device.received.first(), {})); });
        surface.clear();
        QTRY_COMPARE(device.socket->state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(pdus(device.requests()), (QList<QByteArray>{QByteArray::fromHex("06000c1234"), QByteArray::fromHex("06000c0000")}));
    }

    void automationS7WriteAndShutdownReset()
    {
        S7TestServer server;
        const int port = S7TestServer::freePort();
        QVERIFY(port > 0);
        server.db[0] = char(0x80); // The adjacent PLC bit must survive both writes.
        QVERIFY(server.start(port));
        Project project;
        project.widgets = {QJsonObject{{"type", "S7ConfigCard"}, {"id", "plc"},
            {"properties", QJsonObject{{"host", "127.0.0.1"}, {"port", port}, {"autoReconnect", false}}}}};
        project.logic = {{"points", QJsonArray{parameter("armed"),
            QJsonObject{{"name", "relay"}, {"binding", QJsonObject{{"parseMode", "S7"}, {"sourceCardId", "plc"},
                {"s7", QJsonObject{{"address", "DB1.DBX0.1"}, {"dataType", "BOOL"}}}}}}}},
            {"rules", QJsonArray{rule("start relay", "conditionRising", {writePoint("relay", "1")}, "T['armed']"),
                                 rule("stop relay", "shutdown", {writePoint("relay", "0")})}}};
        RuntimeSurface surface;
        surface.build(project);
        auto *context = surface.context();
        auto *client = context->s7Client();
        client->open("plc");
        QTRY_VERIFY_WITH_TIMEOUT(client->connected("plc"), 3000);
        QSignalSpy writes(client, &S7Client::writeFinished);
        const auto plcByte = [&] {
            Srv_LockArea(server.native, srvAreaDB, 1);
            const auto value = quint8(server.db.at(0));
            Srv_UnlockArea(server.native, srvAreaDB, 1);
            return value;
        };
        QVERIFY(context->projectData()->setParameter("armed", "1"));
        QTRY_COMPARE_WITH_TIMEOUT(writes.size(), 1, 3000);
        QVERIFY(writes.first().at(1).toBool());
        QCOMPARE(plcByte(), quint8(0x82));
        surface.clear();
        QCOMPARE(writes.size(), 2);
        QVERIFY(writes.last().at(1).toBool());
        QCOMPARE(plcByte(), quint8(0x80));
    }

    void automationTriggersHiddenTextAndCanButtonsOnce()
    {
        FakeLink textLink;
        ReceiveCanLink can;
        Project project;
        const auto button = [](const char *id, QJsonObject props) {
            props.insert("confirmBeforeSend", true);
            props.insert("waitForReply", true);
            return QJsonObject{{"type", "PushButton"}, {"id", id}, {"tabIndex", 1}, {"properties", props}};
        };
        project.widgets = {QJsonObject{{"type", "SerialConfigCard"}, {"id", "serial"}},
            QJsonObject{{"type", "CanConfigCard"}, {"id", "can"}},
            tabs("outer", {button("textButton", {{"command", "SYNC"}, {"commandTargetId", "serial"}}),
                           button("canButton", {{"commandMode", "CAN"}, {"commandTargetId", "can"}, {"canId", "123"},
                                                {"command", "12 34"}, {"canCycle", 20}})})};
        project.logic = {{"points", QJsonArray{parameter("fire")}},
            {"rules", QJsonArray{rule("buttons", "conditionRising", {
                QJsonObject{{"kind", "triggerButton"}, {"target", "textButton"}},
                QJsonObject{{"kind", "triggerButton"}, {"target", "canButton"}}}, "T['fire']")}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        auto *context = surface.context();
        QVERIFY(!context->registeredWidget("canButton")->isVisible());
        context->hub()->addLink(&textLink, "serial");
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        QString error;
        QVERIFY2(can.open(settings, {}, {}, {}, &error), qPrintable(error));
        context->hub()->addLink(&can, "can");
        QVERIFY(context->projectData()->setParameter("fire", "1"));
        QCOMPARE(textLink.sent, QList<QByteArray>{"SYNC\r\n"});
        QTRY_COMPARE(can.bus->writes.size(), 1);
        QCOMPARE(can.bus->writes.first().data, QByteArray::fromHex("1234"));
        QVERIFY(can.legacyCycles().isEmpty());
        QTest::qWait(80);
        QCOMPARE(can.bus->writes.size(), 1);
        QVERIFY(!surface.findChild<AppDialog *>());
    }

    void designerAutomationRuleRoundTrip()
    {
        Project project;
        project.widgets = {tcpCard("plc", 0, {{"defaultParser", "modbus_tcp"}}),
            tabs("pages", {QJsonObject{{"type", "PushButton"}, {"id", "send"}, {"tabIndex", 1},
                {"properties", QJsonObject{{"text", "Notify"}, {"command", "NOTIFY"}}}}})};
        project.logic = {{"points", QJsonArray{parameter("hb"), modbusPoint("out", "plc", 0),
                                               modbusPoint("readOnly", "plc", 1, "输入寄存器")}}};
        QTemporaryDir dir;
        const auto path = dir.filePath("rules.uidp");
        QString error;
        QVERIFY2(project.save(path, &error), qPrintable(error));
        DesignerPage host;
        QVERIFY(host.openProject(path));
        host.resize(1100, 800);
        host.show();
        host.findChild<QPushButton *>("projectLogicButton")->click();
        auto *dialog = host.findChild<ProjectLogicWorkspace *>();
        QVERIFY(dialog);
        for (int pass = 0; pass < 2; ++pass) {
            auto *segments = dialog->findChild<FluentQt::SegmentedWidget *>("projectLogicTabs");
            auto *rules = dialog->findChild<FluentQt::TableWidget *>("projectAutomationRules");
            QVERIFY(segments && rules);
            segments->setCurrentItem("rules");
            QVERIFY(rules->isVisible());
            QCOMPARE(rules->rowCount(), pass);
            QTimer::singleShot(0, dialog, [&, pass] {
                auto *editor = host.findChild<AppDialog *>("automationRuleDialog");
                QVERIFY(editor);
                const auto closeEditor = qScopeGuard([editor] { if (editor->isVisible()) editor->reject(); });
                auto *actions = editor->findChild<FluentQt::TableWidget *>("automationRuleActions");
                auto *name = editor->findChild<QLineEdit *>("automationRuleName");
                auto *trigger = editor->findChild<FluentQt::ComboBox *>("automationRuleTrigger");
                auto *scope = editor->findChild<FluentQt::ComboBox *>("automationRuleScope");
                auto *interval = editor->findChild<QSpinBox *>("automationRuleInterval");
                auto *condition = editor->findChild<QLineEdit *>("automationRuleCondition");
                auto *problem = editor->findChild<QLabel *>("automationRuleProblem");
                auto *add = editor->findChild<QPushButton *>("addRuleAction");
                auto *remove = editor->findChild<QPushButton *>("removeRuleAction");
                QVERIFY(actions && name && trigger && scope && interval && condition && problem && add && remove);
                QCOMPARE(trigger->count(), 8);
                const auto choice = [actions](int row, int column) {
                    return qobject_cast<FluentQt::ComboBox *>(editorTableCell(actions, row, column));
                };
                const auto expression = [actions](int row) {
                    return qobject_cast<QLineEdit *>(editorTableCell(actions, row, 2));
                };
                if (pass == 0) {
                    QCOMPARE(actions->rowCount(), 1);
                    QVERIFY(!scope->isVisible() && !interval->isVisible());
                    name->setText("Heartbeat");
                    trigger->setCurrentIndex(trigger->findData("conditionRising"));
                    QVERIFY(!editor->yesButton()->isEnabled());
                    QVERIFY(!problem->text().isEmpty());
                    trigger->setCurrentIndex(trigger->findData("pageEnter"));
                    QVERIFY(scope->isVisible() && !interval->isVisible());
                    QCOMPARE(scope->count(), 2);
                    trigger->setCurrentIndex(trigger->findData("periodic"));
                    QVERIFY(interval->isVisible());
                    QCOMPARE(interval->minimum(), 50);
                    QCOMPARE(interval->maximum(), 86400000);
                    QCOMPARE(interval->value(), 1000);
                    QCOMPARE(scope->count(), 3);
                    QVERIFY(scope->itemData(0).toJsonObject().isEmpty());
                    scope->setCurrentIndex(2);
                    QVERIFY(scope->currentText().contains("Auto"));
                    interval->setValue(80);
                    condition->setText("T['missing']");
                    QVERIFY(!editor->yesButton()->isEnabled());
                    condition->setText("T['hb'] < 100");
                    QCOMPARE(choice(0, 1)->count(), 1);
                    QCOMPARE(choice(0, 1)->currentData().toString(), QStringLiteral("hb"));
                    expression(0)->setText("value");
                    QVERIFY(!editor->yesButton()->isEnabled());
                    expression(0)->setText("(T['hb'] + 1) % 100");
                    add->click();
                    choice(1, 0)->setCurrentIndex(choice(1, 0)->findData("writePoint"));
                    QCOMPARE(choice(1, 1)->count(), 1);
                    QCOMPARE(choice(1, 1)->currentData().toString(), QStringLiteral("out"));
                    expression(1)->setText("T['hb']");
                    add->click();
                    choice(2, 0)->setCurrentIndex(choice(2, 0)->findData("triggerButton"));
                    QCOMPARE(choice(2, 1)->currentData().toString(), QStringLiteral("send"));
                    QVERIFY(choice(2, 1)->currentText().contains("Notify"));
                    QVERIFY(!expression(2)->isEnabled());
                } else {
                    QCOMPARE(name->text(), QStringLiteral("Heartbeat"));
                    QCOMPARE(actions->rowCount(), 3);
                    QCOMPARE(scope->currentData().toJsonObject().value("tabIndex").toInt(), 1);
                    QCOMPARE(interval->value(), 80);
                    QCOMPARE(expression(0)->text(), QStringLiteral("(T['hb'] + 1) % 100"));
                    QCOMPARE(choice(1, 0)->currentData().toString(), QStringLiteral("writePoint"));
                    name->setText("Counter");
                    actions->setCurrentCell(1, 0);
                    remove->click();
                    QCOMPARE(actions->rowCount(), 2);
                }
                QVERIFY2(editor->yesButton()->isEnabled(), qPrintable(problem->text()));
                editor->yesButton()->click();
            });
            if (pass == 0)
                dialog->findChild<QPushButton *>("addAutomationRule")->click();
            else
                static_cast<QPushButton *>(editorTableCell(rules, 0, 5))->click();
            QCOMPARE(rules->rowCount(), 1);
            if (pass == 1) {
                static_cast<QCheckBox *>(editorTableCell(rules, 0, 0))->setChecked(false);
                segments->setCurrentItem("points");
                dialog->open("points", "hb");
                auto *name = dialog->findChild<QLineEdit *>("pointName");
                name->setText("beat");
                emit name->editingFinished();
                segments->setCurrentItem("rules");
                QVERIFY(rules->item(0, 3)->text().contains("beat"));
            }
            project = host.snapshot();
            QString error;
            Project saved;
            QVERIFY2(Project::fromJson(project.toJson(), &saved, &error), qPrintable(error));
            QCOMPARE(saved.logic, project.logic);
            project = saved;
        }
        const auto rules = project.logic.value("rules").toArray();
        const auto stored = rules.first().toObject();
        QCOMPARE(stored.value("name").toString(), QStringLiteral("Counter"));
        QVERIFY(!stored.value("id").toString().isEmpty());
        QVERIFY(!stored.value("enabled").toBool(true));
        QCOMPARE(stored.value("tabWidgetId").toString(), QStringLiteral("pages"));
        QCOMPARE(stored.value("actions").toArray().first().toObject().value("target").toString(), QStringLiteral("beat"));
        QVERIFY(stored.value("actions").toArray().first().toObject().value("expression").toString().contains("beat"));
        QVERIFY(!stored.value("actions").toArray().last().toObject().contains("expression"));
        dialog->open("rules", "Counter");
        dialog->findChild<QPushButton *>("removeAutomationRule")->click();
        QCOMPARE(dialog->findChild<QTableWidget *>("projectAutomationRules")->rowCount(), 0);
        host.undo();
        project = host.snapshot();
        QCOMPARE(project.logic.value("rules").toArray(), rules);
    }

    void designerAutomationReferencesFollowCanvasEdits()
    {
        QTemporaryDir directory;
        Project project;
        project.widgets = {tabs("pages", {QJsonObject{{"id", "notify"}, {"type", "PushButton"}, {"tabIndex", 1}}})};
        project.logic = {{"rules", QJsonArray{onPage(rule("enter", "pageEnter",
            {QJsonObject{{"kind", "triggerButton"}, {"target", "notify"}}}), "pages", 1)}}};
        const auto path = directory.filePath("pages.uidp");
        QString error;
        QVERIFY2(project.save(path, &error), qPrintable(error));
        DesignerPage designer;
        QVERIFY(designer.openProject(path));
        designer.resize(1100, 800);
        designer.show();
        auto *scene = designer.findChild<DesignScene *>();
        auto *editor = designer.findChild<PropertyEditor *>();
        QVERIFY(scene && editor);
        const auto currentRule = [&] { return designer.snapshot().logic.value("rules").toArray().first().toObject(); };
        QVERIFY(scene->renameItem(scene->findItem("pages"), "tabs2", &error));
        QVERIFY(scene->renameItem(scene->findItem("notify"), "send2", &error));
        QCOMPARE(currentRule().value("tabWidgetId").toString(), QStringLiteral("tabs2"));
        QCOMPARE(currentRule().value("actions").toArray().first().toObject().value("target").toString(), QStringLiteral("send2"));
        scene->findItem("tabs2")->setEditorPage(1);
        scene->selectIds({"send2"});
        scene->deleteSelected();
        QVERIFY(!scene->findItem("send2"));
        QVERIFY(!Project::validate(designer.snapshot().toJson(), &error));
        QVERIFY(error.contains("send2")); // The draft keeps the missing button available for repair or undo.
        designer.undo();
        QVERIFY2(Project::validate(designer.snapshot().toJson(), &error), qPrintable(error));
        scene->selectIds({"tabs2"});
        QApplication::processEvents();
        auto *selector = editor->findChild<FluentQt::ComboBox *>("tabPageSelector");
        QVERIFY(selector);
        selector->setCurrentIndex(1);
        QApplication::processEvents();
        auto *move = editor->findChild<QToolButton *>("moveTabPagePrevious");
        QVERIFY(move && move->isEnabled());
        move->click();
        QApplication::processEvents();
        QCOMPARE(currentRule().value("tabIndex").toInt(-1), 0);
        auto *remove = editor->findChild<QToolButton *>("removeTabPage");
        QVERIFY(remove && remove->isEnabled());
        remove->click();
        QApplication::processEvents();
        QVERIFY(!Project::validate(designer.snapshot().toJson(), &error));
        designer.undo();
        QVERIFY2(Project::validate(designer.snapshot().toJson(), &error), qPrintable(error));
        // A button-only rule survives opening the non-modal workspace with no points or alarms.
        editor->editProjectLogic();
        auto *workspace = designer.findChild<ProjectLogicWorkspace *>();
        QVERIFY(workspace);
        workspace->open("rules");
        QCOMPARE(workspace->findChild<QTableWidget *>("projectAutomationRules")->rowCount(), 1);
        QCOMPARE(designer.snapshot().logic.value("rules").toArray().size(), 1);
    }

    void aiAutomationRulePatchValidatesAndPreservesOtherRules()
    {
        Project base;
        base.logic = {{"points", QJsonArray{parameter("hb")}},
                      {"rules", QJsonArray{rule("reset", "shutdown", {setParameter("hb", "0")})}}};
        const auto heartbeat = rule("beat", "periodic", {setParameter("hb", "(T['hb'] + 1) % 100")});
        const auto patch = [](const QJsonObject &entry) {
            return QJsonObject{{"logic", QJsonObject{{"rules", QJsonArray{entry}}}}};
        };
        Project result;
        QString error;
        QVERIFY(AiService::buildSystemPrompt(base, {}).contains("logic.rules"));
        QVERIFY2(AiService::applyPatchObject(base, patch(heartbeat), &result, nullptr, nullptr, &error), qPrintable(error));
        QCOMPARE(result.toJson().value("version").toString(), QStringLiteral("1.4"));
        QCOMPARE(result.logic.value("rules").toArray().size(), 2);
        auto update = patch({{"name", "beat"}, {"intervalMs", 150}});
        Project updated;
        QVERIFY2(AiService::applyPatchObject(result, update, &updated, nullptr, nullptr, &error), qPrintable(error));
        const auto rules = updated.logic.value("rules").toArray();
        QCOMPARE(rules.size(), 2);
        QCOMPARE(rules.first(), base.logic.value("rules").toArray().first());
        QCOMPARE(rules.last().toObject().value("actions"), heartbeat.value("actions"));
        QCOMPARE(rules.last().toObject().value("intervalMs").toInt(), 150);
        const auto topLevelReply = QStringLiteral(
            "```json\n{\"rules\":[{\"name\":\"init\",\"trigger\":\"startup\",\"actions\":[{\"kind\":\"setParameter\",\"target\":\"hb\",\"expression\":\"1\"}]}]}\n```");
        const auto extracted = AiService::extractPatch(topLevelReply, updated);
        QVERIFY2(extracted.valid, qPrintable(extracted.error));
        const auto initRule = extracted.patchedProject.logic.value("rules").toArray().last().toObject();
        QCOMPARE(initRule.value("name").toString(), QStringLiteral("init"));
        QVERIFY(initRule.value("id").toString().startsWith(QStringLiteral("rule_")));
        QVERIFY(!AiService::applyPatchObject(updated, patch({{"name", "beat"}, {"intervalMs", 1}}),
                                              nullptr, nullptr, nullptr, &error));
    }

    void dataPointWorkspaceRenamesAtomicallyAndSupportsUndo()
    {
        QTemporaryDir directory;
        Project project;
        QString error;
        QVERIFY2(Project::load(QStringLiteral(FHMI_EXAMPLES_DIR "/tutorials/14-工程数据与报警.uidp"), &project, &error), qPrintable(error));
        auto points = project.logic.value("points").toArray();
        points.append(QJsonObject{{"name", "Standalone"}, {"binding", QJsonObject{{"key", "standalone"}, {"sourceCardId", "PLC_A"}}}});
        project.logic.insert("points", points);
        project.widgets.append(QJsonObject{{"type", "RealtimeChart"}, {"id", "trend"},
                                           {"properties", QJsonObject{{"_curve_0_parseMode", ParseMode::DataPoint},
                                                                       {"_curve_0_key", "L1"}}}});
        project.widgets.append(QJsonObject{{"type", "NumericDisplay"}, {"id", "standaloneDisplay"},
                                           {"binding", QJsonObject{{"parseMode", ParseMode::DataPoint},
                                                                   {"key", "Standalone"}}}});
        const QString path = directory.filePath("rename.uidp");
        QVERIFY2(project.save(path, &error), qPrintable(error));
        DesignerPage page;
        QVERIFY(page.openProject(path));
        page.resize(1200, 800);
        page.show();
        auto *editor = page.findChild<PropertyEditor *>();
        const auto before = page.snapshot().toJson();
        editor->editProjectLogic();
        auto *workspace = page.findChild<ProjectLogicWorkspace *>();
        QVERIFY(workspace);
        workspace->open("points", "Standalone");
        QTimer::singleShot(0, workspace, [&] {
            auto *impact = workspace->window()->findChild<AppDialog *>("pointDeletionImpact");
            QVERIFY(impact);
            const auto close = qScopeGuard([impact] { impact->reject(); });
            auto *refs = impact->findChild<QTableWidget *>("pointDeletionImpactReferences");
            QVERIFY(refs && refs->rowCount() == 1);
            QVERIFY(refs->item(0, 2)->text().contains("standaloneDisplay"));
        });
        workspace->findChild<QPushButton *>("deletePoints")->click();
        QCOMPARE(page.snapshot().toJson(), before);
        QVERIFY(!page.canUndo());
        auto *name = workspace->findChild<QLineEdit *>("pointName");
        const auto rename = [&](const QString &from, const QString &to) {
            workspace->open("points", from);
            name->setText(to);
            emit name->editingFinished();
        };
        rename("L1", "L2");
        QCOMPARE(name->text(), QStringLiteral("L1"));
        QCOMPARE(page.snapshot().toJson(), before);
        const auto sum = before.value("logic").toObject().value("points").toArray().at(3).toObject().value("name").toString();
        rename("L1", "设备A故障");
        workspace->open("points", sum);
        QVERIFY(workspace->findChild<QLineEdit *>("pointExpression")->text().contains(QStringLiteral("T[\"设备A故障\"]")));
        rename(sum, "汇总故障");
        auto *alarms = workspace->findChild<QTableWidget *>("projectAlarms");
        QVERIFY(alarms->item(0, 1)->text().contains(QStringLiteral("T[\"汇总故障\"]")));
        auto *scene = page.findChild<DesignScene *>();
        QCOMPARE(scene->findItem("status")->binding().value("key").toString(), QStringLiteral("汇总故障"));
        QCOMPARE(scene->findItem("trend")->propertyValue("_curve_0_key").toString(), QStringLiteral("设备A故障"));
        const auto after = page.snapshot().toJson();
        QVERIFY2(Project::validate(after, &error), qPrintable(error));
        QVERIFY(page.canUndo());
        page.undo();
        QVERIFY(page.snapshot().toJson() != before); // Each atomic rename has its own step.
        page.undo();
        QCOMPARE(page.snapshot().toJson(), before);
        QVERIFY(!page.canUndo());
        page.redo();
        page.redo();
        QCOMPARE(page.snapshot().toJson(), after);
    }

    void browsingEmptyLogicKeepsOriginalVersion()
    {
        DesignerPage designer;
        const auto before = designer.snapshot().toJson();
        designer.findChild<QPushButton *>("projectLogicButton")->click();
        auto *workspace = designer.findChild<ProjectLogicWorkspace *>();
        QVERIFY(workspace);
        workspace->open("rules");
        QCOMPARE(designer.snapshot().toJson(), before);
        QCOMPARE(before.value("version").toString(), QStringLiteral("1.0"));
        QVERIFY(!designer.canUndo());
    }

    void saveDataPointEditsWithDanglingCanvasBinding()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("field-service.uidp");
        const QJsonObject binding{{"parseMode", ParseMode::DataPoint}, {"key", "HMI.B4b4"}};
        Project project;
        project.widgets = {QJsonObject{{"type", "ToggleSwitch"}, {"id", "toggleSwitch1"}, {"binding", binding}}};
        const QJsonObject extension{{"station", 2}};
        project.logic = {{"points", QJsonArray{
            QJsonObject{{"name", "device"}, {"group", "BMS电芯"}, {"unit", "V"}, {"extension", extension},
                        {"binding", QJsonObject{{"key", "raw"}}}, {"staleAfterMs", 150}},
            QJsonObject{{"name", "formula"}, {"group", "BMS电芯"}, {"unit", "V"}, {"expression", "1"}},
            QJsonObject{{"name", "parameter"}, {"initialValue", 7}, {"group", "PLC"}, {"extension", extension}}}}};
        QString error;
        QVERIFY2(project.saveForEditing(path, &error), qPrintable(error));
        DesignerPage page;
        QVERIFY(page.openProject(path));
        auto *editor = page.findChild<PropertyEditor *>();
        QVERIFY(editor);
        editor->editProjectLogic();
        auto *workspace = page.findChild<ProjectLogicWorkspace *>();
        QVERIFY(workspace);
        auto *mode = workspace->findChild<FluentQt::ComboBox *>("pointMode");
        QVERIFY(mode);
        workspace->open("points", "device");
        mode->setCurrentIndex(1);
        workspace->findChild<QLineEdit *>("pointExpression")->setText("2 + 3");
        workspace->open("points", "formula");
        mode->setCurrentIndex(2);
        workspace->open("points", "parameter");
        mode->setCurrentIndex(0);
        workspace->findChild<QLineEdit *>("pointUnit")->setText("rpm");
        const auto design = page.snapshot();
        const auto formula = findDataPoint(design.logic, "device");
        QCOMPARE(formula.value("expression").toString(), QStringLiteral("2 + 3"));
        QVERIFY(!formula.contains("staleAfterMs") && !formula.contains("binding") && !formula.contains("initialValue"));
        QCOMPARE(formula.value("unit").toString(), QStringLiteral("V"));
        QCOMPARE(formula.value("extension").toObject(), extension);
        QCOMPARE(dataPointGroup(formula), QStringLiteral("BMS电芯"));
        const auto parameter = findDataPoint(design.logic, "formula");
        QCOMPARE(parameter.value("initialValue").toInt(-1), 0);
        QVERIFY(!parameter.contains("expression") && !parameter.contains("binding"));
        const auto device = findDataPoint(design.logic, "parameter");
        QVERIFY(device.value("binding").isObject() && !device.contains("initialValue"));
        QCOMPARE(device.value("unit").toString(), QStringLiteral("rpm"));
        QCOMPARE(device.value("extension").toObject(), extension);
        QSignalSpy warnings(&page, &DesignerPage::warning);
        QVERIFY(page.save()); // Uses DesignerPage::saveTo on the opened file.
        QCOMPARE(warnings.size(), 1);
        const auto issues = collectProjectIssues(design);
        QVERIFY(warnings.first().first().toString().contains(QString::number(issues.size())));
        Project restored;
        QVERIFY2(Project::loadForEditing(path, &restored, &error), qPrintable(error));
        QCOMPARE(restored.toJson(), design.toJson());
        QVERIFY(!restored.save(path, &error)); // Failed validation must leave the draft intact.
        QVERIFY2(Project::loadForEditing(path, &restored, &error), qPrintable(error));
        QCOMPARE(restored.toJson(), design.toJson());
        // Resolve the unfinished device point and isolate the original field failure.
        auto definitions = restored.logic.value("points").toArray();
        auto complete = definitions.last().toObject();
        complete.insert("binding", QJsonObject{{"key", "rpm"}});
        definitions[definitions.size() - 1] = complete;
        restored.logic.insert("points", definitions);
        restored.widgets.append(QJsonObject{{"type", "SerialConfigCard"}, {"id", "port"}});
        QVERIFY(!Project::validate(restored.toJson(), &error));
        QVERIFY2(error.contains("toggleSwitch1") && error.contains("HMI.B4b4"), qPrintable(error));
        QVERIFY(!restored.save(path, &error));
        QVERIFY(!Project::fromJson(restored.toJson(), &project, &error));
        DesignerPage reopened;
        QVERIFY(reopened.openProject(path));
        QCOMPARE(reopened.snapshot().logic, design.logic);
    }

    void aiPointGroupMergesByName()
    {
        const auto patch = [](QJsonObject point, bool nested) {
            const QJsonObject points{{"points", QJsonArray{point}}};
            return nested ? QJsonObject{{"logic", points}} : points;
        };
        Project project, result;
        QString error;
        const auto apply = [&](QJsonObject p, bool nested, const Project *base = nullptr) {
            return AiService::applyPatchObject(project, patch(p, nested), &result, nullptr, nullptr, &error, base);
        };
        QVERIFY(apply({{"name", "cell"}, {"group", " BMS "}, {"initialValue", 0}}, false));
        QCOMPARE(dataPointGroup(findDataPoint(result.logic, "cell")), QStringLiteral("BMS"));
        const Project base = result;
        project = result;
        QVERIFY(apply({{"name", "cell"}, {"group", "bank 2"}}, true));
        project = result;
        QVERIFY(!apply({{"name", "cell"}, {"group", QJsonValue::Null}}, false, &base));
        QVERIFY(apply({{"name", "cell"}, {"unit", "V"}}, true, &base));
        QCOMPARE(dataPointGroup(findDataPoint(result.logic, "cell")), QStringLiteral("bank 2"));
        QVERIFY(apply({{"name", "other"}, {"initialValue", 1}, {"group", "other"}}, false, &base));
        QCOMPARE(dataPointGroup(findDataPoint(result.logic, "cell")), QStringLiteral("bank 2"));
        for (bool nested : {false, true}) {
            for (const auto &clear : QJsonArray{"  ", QJsonValue::Null}) {
                QVERIFY(apply({{"name", "cell"}, {"group", clear}}, nested));
                QVERIFY(!findDataPoint(result.logic, "cell").contains("group"));
            }
            QVERIFY(!apply({{"name", "cell"}, {"group", 7}}, nested));
            QVERIFY(error.contains("cell") && error.contains("group"));
        }
        QVERIFY(AiService::buildSystemPrompt(project, {}).contains(QStringLiteral("\"group\"")));
    }

    void dataPointSelectorsShareChoicesAndKeepTypedBindings()
    {
        Project project;
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "temperature"}, {"group", "Sensors"}},
            QJsonObject{{"name", "fault"}, {"group", "BMS电芯"}, {"unit", "mV"}}}}};
        CanvasItem display("NumericDisplay", {}, "display");
        display.setBinding({{"parseMode", ParseMode::DataPoint}, {"key", "old-name"}});
        CanvasItem chart("RealtimeChart", {{"_curve_0_parseMode", ParseMode::DataPoint},
                                            {"_curve_0_key", "temperature"}}, "chart");
        PropertyEditor editor;
        editor.setProject(&project);
        editor.showItem(&display);
        auto *key = qobject_cast<FluentQt::EditableComboBox *>(fieldFor(&editor, QStringLiteral("绑定字段")));
        QVERIFY(key);
        QCOMPARE(key->text(), QStringLiteral("old-name")); // Opening the form must not replace old/unlisted keys.
        QCOMPARE(key->count(), 2);
        editor.resize(420, 900);
        editor.show();
        key->dropButton()->click();
        QVERIFY(key->dropMenu());
        QVERIFY(key->dropMenu()->isVisible());
        QCOMPARE(key->dropMenu()->menuActions().size(), 2);
        key->dropMenu()->close();
        // The offscreen platform needs synchronous activation when the popup returns focus.
        QT_IGNORE_DEPRECATIONS(QApplication::setActiveWindow(&editor);)
        key->setFocus();
        QTRY_VERIFY(key->hasFocus());
        key->selectAll();
        QTest::keyClicks(key, "bms");
        QTRY_VERIFY(key->completerMenu() && key->completerMenu()->isVisible());
        const auto matches = key->completerMenu()->menuActions();
        QCOMPARE(matches.size(), 1);
        QVERIFY(matches.first()->text().contains("fault") && matches.first()->text().contains("BMS电芯") &&
                matches.first()->text().contains("mV"));
        matches.first()->trigger();
        QCOMPARE(key->text(), QStringLiteral("fault"));
        QCOMPARE(display.binding().value("key").toString(), QStringLiteral("fault"));
        key->setText("typed-name");
        QCOMPARE(display.binding().value("key").toString(), QStringLiteral("typed-name"));
        editor.showItem(&chart);
        key = qobject_cast<FluentQt::EditableComboBox *>(fieldFor(&editor, QStringLiteral("匹配键")));
        QVERIFY(key);
        QCOMPARE(key->count(), 2);
        QCOMPARE(key->text(), QStringLiteral("temperature"));
        key->setCurrentIndex(1);
        QCOMPARE(chart.propertyValue("_curve_0_key").toString(), QStringLiteral("fault"));
        QCOMPARE(display.binding().value("key").toString(), QStringLiteral("typed-name"));
    }

    void parameterAndWritePointChoicesSearchGroup()
    {
        Project project;
        project.widgets = {QJsonObject{{"type", "TcpConfigCard"}, {"id", "plc"},
            {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}}}}};
        project.logic = {{"points", QJsonArray{
            QJsonObject{{"name", "limit"}, {"initialValue", 5}, {"unit", "A"}, {"group", "BMS"}},
            QJsonObject{{"name", "relay"}, {"group", "BMS"}, {"binding", QJsonObject{
                {"parseMode", "Modbus"}, {"sourceCardId", "plc"}, {"mbArea", "线圈"}}}},
            QJsonObject{{"name", "elsewhere"}, {"initialValue", 0}, {"group", "PLC"}}}}};
        CanvasItem input("LineEdit", {{"parameterName", "oldParameter"}}, "input");
        CanvasItem toggle("ToggleSwitch", {{"commandMode", "Modbus"}}, "toggle");
        PropertyEditor editor;
        editor.setProject(&project);
        editor.resize(440, 900);
        editor.show();
        const auto choose = [&](FluentQt::ComboBox *box, const QString &id) {
            QVERIFY(box);
            const int index = box->findData(id);
            QVERIFY(index >= 0);
            QTest::mouseClick(box, Qt::LeftButton);
            auto *menu = box->dropMenu();
            QVERIFY(menu);
            auto *search = menu->findChild<QLineEdit *>();
            QVERIFY(search);
            QTest::keyClicks(search, "bms");
            const auto actions = menu->menuActions();
            QVERIFY(!menu->view()->isRowHidden(index + 1));
            QVERIFY(menu->view()->isRowHidden(1)); // The independent/manual choice is also filtered.
            QVERIFY(actions.at(index + 1)->text().contains("BMS"));
            actions.at(index + 1)->trigger();
            menu->close();
        };
        editor.showItem(&input);
        auto *parameter = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("工程参数")));
        QVERIFY(parameter);
        QCOMPARE(parameter->currentData().toString(), QStringLiteral("oldParameter"));
        QVERIFY(parameter->findData("relay") < 0);
        choose(parameter, "limit");
        QCOMPARE(input.propertyValue("parameterName").toString(), QStringLiteral("limit"));
        editor.showItem(&toggle);
        auto *writable = editor.findChild<FluentQt::ComboBox *>("writeDevicePoint");
        QVERIFY(writable && writable->findData("limit") < 0);
        choose(writable, "relay");
        QCOMPARE(toggle.propertyValue("mbWritePoint").toString(), QStringLiteral("relay"));
    }

    void pointFrameEditorStagesTheSharedParserAndBindingTogether()
    {
        Project project;
        const QJsonObject defaults{{"header", "AA 55"}, {"footer", "0D"}};
        project.serial.insert("parser", "hex");
        project.serial.insert("parserConfig", defaults);
        project.widgets = {QJsonObject{{"id", "A"}, {"type", "TcpConfigCard"}},
                           QJsonObject{{"id", "B"}, {"type", "TcpConfigCard"}}};
        QJsonObject point{{"name", "Speed"}, {"binding", QJsonObject{{"parseMode", ParseMode::HexBytes},
                                                                   {"sourceCardId", "A"}}}};
        QWidget host;
        host.resize(1440, 900);
        host.show();
        const auto edit = [&](bool apply) {
            QTimer::singleShot(0, &host, [&, apply] {
                auto *source = host.findChild<AppDialog *>("projectDataSourceDialog");
                QVERIFY(source);
                const auto closeSource = qScopeGuard([source] { if (source->isVisible()) source->reject(); });
                auto *open = source->findChild<QPushButton *>("editReceiveFrameFormat");
                QVERIFY(open && open->isVisible());
                QTimer::singleShot(0, source, [&] {
                    auto *format = host.findChild<AppDialog *>("receiveFrameFormatEditor");
                    QVERIFY(format);
                    const auto closeFormat = qScopeGuard([format] { if (format->isVisible()) format->reject(); });
                    auto *tabs = format->findChild<FluentQt::SegmentedWidget *>("receiveEditorTabs");
                    auto *sample = format->findChild<QPlainTextEdit *>("receiveFrameSample");
                    auto *offset = format->findChild<QSpinBox *>("receiveValueOffset");
                    auto *trim = format->findChild<QLineEdit *>("receiveValueHeader");
                    auto *expression = format->findChild<QLineEdit *>("receiveValueExpression");
                    QVERIFY(tabs && sample && offset && trim && expression);
                    QVERIFY(offset->isVisible());
                    offset->setValue(1);
                    trim->setText(QStringLiteral("AA 55"));
                    expression->setText(QStringLiteral("value / 2"));
                    sample->setPlainText(QStringLiteral("AA 55 08 01 02 0D"));
                    QVERIFY(labelShown(format, QStringLiteral("当前取值 · 整帧字节 3–4 · 样例值 258 → 129.0")));
                    tabs->setCurrentItem(QStringLiteral("format"));
                    auto *header = format->findChild<QLineEdit *>("receiveFrame_header");
                    QVERIFY(header && header->isVisible());
                    QCOMPARE(header->text(), QStringLiteral("AA 55"));
                    header->setText(QStringLiteral("CC 33"));
                    sample->setPlainText(QStringLiteral("CC 33 08 01 02 0D"));
                    auto *add = format->findChild<QPushButton *>("addReceiveFrameField");
                    QVERIFY(add);
                    QTimer::singleShot(0, format, [&] {
                        auto *field = host.findChild<AppDialog *>("receiveFieldEditor");
                        QVERIFY(field);
                        const auto closeField = qScopeGuard([field] { if (field->isVisible()) field->reject(); });
                        field->findChild<QLineEdit *>("receiveFieldName")->setText(QStringLiteral("rpm"));
                        field->findChild<QSpinBox *>("receiveFieldOffset")->setValue(1);
                        field->findChild<FluentQt::ComboBox *>("receiveFieldType")->setCurrentText(QStringLiteral("uint16"));
                        field->yesButton()->click();
                    });
                    add->click();
                    tabs->setCurrentItem(QStringLiteral("binding"));
                    auto *bind = format->findChild<QPushButton *>("applyReceiveField");
                    QVERIFY(bind && bind->isVisible() && bind->isEnabled());
                    bind->click();
                    QVERIFY(labelShown(format, QStringLiteral("当前取值 · rpm · 样例值 258 → 129.0")));
                    format->yesButton()->click();
                });
                open->click();
                (apply ? source->yesButton() : source->cancelButton())->click();
            });
            return editDevicePoint(&project, &point, &host, false);
        };

        const auto before = project.toJson();
        const auto oldPoint = point;
        QVERIFY(!edit(false));
        QCOMPARE(project.toJson(), before);
        QCOMPARE(point, oldPoint);
        QVERIFY(edit(true));
        QCOMPARE(project.parserConfig(), defaults);
        QCOMPARE(project.widgets.at(1), before.value("widgets").toArray().at(1));
        const auto props = project.widgets.first().toObject().value("properties").toObject();
        QCOMPARE(props.value("defaultParser").toString(), QStringLiteral("hex"));
        QCOMPARE(point.value("binding").toObject().value("parseMode").toString(), ParseMode::KeyValue);
        QCOMPARE(point.value("binding").toObject().value("key").toString(), QStringLiteral("rpm"));
        project.logic.insert("points", QJsonArray{point});
        QCOMPARE(project.toJson().value("version"), QJsonValue("1.3"));
        RuntimeContext runtime;
        runtime.configureData(project);
        FakeLink connection;
        QVERIFY(connection.setParser(QStringLiteral("hex"), props.value("parserConfig").toObject()));
        runtime.hub()->addLink(&connection, "A");
        runtime.setActive(true);
        connection.inject(QByteArray::fromHex("CC330801020D"));
        QCOMPARE(runtime.projectData()->values().value("Speed").toInt(), 129);
    }

    void projectFrameTemplateFeedsTheReceiverAndSender()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        const QString id = QStringLiteral("speed-v1");
        FrameTemplates::Entry entry{QStringLiteral("Speed"),
            {QStringLiteral("hex"), QJsonObject{{"header", "AA55"}, {"footer", "0D"}, {"lengthOffset", 2},
                 {"checksum", "异或"}, {"checksumStart", 3},
                 {FrameTemplates::SendDefaults, QJsonObject{{"cmd", "1"}}},
                 {FrameTemplates::SendRequired, QJsonArray{"cmd", "rpm"}},
                 {"fields", QJsonArray{QJsonArray{"cmd", 1, 1, "uint8"},
                                       QJsonArray{"rpm", 2, 2, "uint16", "小端(LE)"}}}}}, {}};
        Project project;
        project.frameTemplates.insert(id, entry.toJson());
        project.widgets = {tcpCard("device", 60, {{"defaultHost", "127.0.0.1"}, {"defaultPort", server.serverPort()}}),
            QJsonObject{{"id", "send"}, {"type", "PushButton"},
                {"properties", QJsonObject{{"commandMode", "HEX"}, {"command", "01 02"}, {"text", "Send"},
                                           {"commandTargetId", "device"}, {"frameHeader", "99"},
                                           {FrameTemplates::SendId, id}, {FrameTemplates::SendFieldsEnabled, true},
                                           {FrameTemplates::SendBindings, QJsonArray{
                                               QJsonObject{{"field", "rpm"}, {"inputId", "rpmInput"}}}}}}},
            QJsonObject{{"id", "rpmInput"}, {"type", "LineEdit"},
                {"properties", QJsonObject{{"inputOnly", false}, {"commandMode", "HEX"}, {"commandTargetId", "device"},
                                           {FrameTemplates::SendId, id}, {FrameTemplates::SendValueField, "rpm"}}}},
            QJsonObject{{"id", "speedReadout"}, {"type", "Label"},
                {"binding", QJsonObject{{"parseMode", ParseMode::KeyValue}, {"sourceCardId", "device"}, {"key", "rpm"}}}},
            QJsonObject{{"id", "trace"}, {"type", "RealtimeChart"},
                {"properties", QJsonObject{{"curveCount", 2}, {"_curve_0_name", "RPM"}, {"_curve_0_key", "rpm"},
                                           {"_curve_0_expression", "value / 100"}, {"_curve_1_name", "CMD"}, {"_curve_1_key", "cmd"},
                                           {"_curve_7_parseMode", ParseMode::KeyValue}, {"_curve_7_key", "rpm"}}}},
            QJsonObject{{"id", "records"}, {"type", "DataTable"},
                {"properties", QJsonObject{{"sourceCardId", "device"}, {"recordMode", "逐行记录"}, {"recordSource", "messages"},
                                           {"recordColumns", QJsonArray{QJsonObject{{"field", "rpm"}, {"label", "RPM"}}}}}}}};
        QJsonObject point{{"name", "Speed"},
            {"binding", QJsonObject{{"parseMode", ParseMode::HexBytes}, {"sourceCardId", "device"},
                                   {"byteOffset", 2}, {"frameHeader", "AA55"}}}};
        QWidget host;
        host.resize(1200, 875);
        host.show();
        QTimer::singleShot(0, &host, [&] {
            auto *source = host.findChild<AppDialog *>("projectDataSourceDialog");
            QVERIFY(source);
            auto close = qScopeGuard([source] { if (source->isVisible()) source->reject(); });
            const auto *editor = source->findChild<PropertyEditor *>();
            QVERIFY(editor);
            auto *templates = source->findChild<QPushButton *>("editSourceReceiveTemplates");
            QVERIFY(templates && templates->isVisible());
            QTimer::singleShot(0, &host, [&] {
                auto *choice = host.findChild<AppDialog *>("receiveTemplateGroupDialog");
                QVERIFY(choice);
                auto closeChoice = qScopeGuard([choice] { choice->reject(); });
                auto *check = choice->findChild<QCheckBox *>(QStringLiteral("receiveTemplateCheck_") + id);
                QVERIFY(check);
                check->setChecked(true);
                QTimer::singleShot(0, &host, [&] {
                    auto *impact = host.findChild<AppDialog *>("frameTemplateImpact");
                    QVERIFY(impact);
                    impact->yesButton()->click();
                });
                choice->yesButton()->click();
                closeChoice.dismiss();
            });
            templates->click();
            auto *fields = source->findChild<FluentQt::ComboBox *>("bindingTemplateField");
            QVERIFY(fields && fields->isVisible());
            const int field = fields->findData(QStringLiteral("rpm"));
            QVERIFY(field > 0);
            QVERIFY(!labelShown(source, QStringLiteral("字节偏移")));
            QVERIFY(!labelShown(source, QStringLiteral("转换表达式")));
            fields->setCurrentIndex(field);
            const auto templateFormShown = [editor] {
                auto *content = editor->widget();
                const auto *picker = content->findChild<FluentQt::ComboBox *>("bindingTemplateField");
                return picker && picker->isVisible() && picker->currentData().toString() == QLatin1String("rpm") &&
                       !labelShown(content, QStringLiteral("字节偏移")) && !labelShown(content, QStringLiteral("绑定字段"));
            };
            QTRY_VERIFY(templateFormShown());
            source->yesButton()->click();
            close.dismiss();
        });
        QVERIFY(editDevicePoint(&project, &point, &host, false));
        QCOMPARE(point.value("binding").toObject().value("key").toString(), QStringLiteral("rpm"));
        QCOMPARE(point.value("binding").toObject().value("byteOffset").toInt(), 2);
        QCOMPARE(point.value("binding").toObject().value("frameHeader").toString(), QStringLiteral("AA55"));
        project.logic.insert("points", QJsonArray{point});
        const auto receiver = project.widgets.first().toObject().value("properties").toObject();
        QCOMPARE(receiver.value(FrameTemplates::ReceiveId).toString(), id);
        QVERIFY(receiver.value("parserConfig").isUndefined());

        QTimer::singleShot(0, &host, [&] {
            auto *source = host.findChild<AppDialog *>("projectDataSourceDialog");
            QVERIFY(source);
            auto closeSource = qScopeGuard([source] { source->reject(); });
            auto *openFrame = source->findChild<QPushButton *>("editReceiveFrameFormat");
            QVERIFY(openFrame && openFrame->isVisible());
            QTimer::singleShot(0, &host, [&] {
                auto *frame = host.findChild<AppDialog *>("receiveFrameFormatEditor");
                QVERIFY(frame);
                auto closeFrame = qScopeGuard([frame] { frame->reject(); });
                auto *fields = frame->findChild<QTableWidget *>("receiveFrameFields");
                auto *edit = buttonFor(frame, QStringLiteral("编辑所选"));
                QVERIFY(fields && edit);
                const auto rows = fields->findItems(QStringLiteral("rpm"), Qt::MatchExactly);
                QVERIFY(!rows.isEmpty());
                const int rpmRow = rows.first()->row();
                QCOMPARE(fields->currentRow(), rpmRow);
                QVERIFY(rows.first()->font().bold());
                auto *sample = frame->findChild<QPlainTextEdit *>("receiveFrameSample");
                QVERIFY(sample);
                sample->setPlainText(QStringLiteral("AA 55 03 01 DC 05 D8 0D"));
                QVERIFY(labelShown(frame, QStringLiteral("当前取值 · rpm · 样例值 1500")));
                const auto elsewhere = fields->findItems(QStringLiteral("cmd"), Qt::MatchExactly);
                QVERIFY(!elsewhere.isEmpty());
                fields->setCurrentCell(elsewhere.first()->row(), 0);
                QVERIFY(labelShown(frame, QStringLiteral("当前取值 · rpm · 样例值 1500")));
                auto *tabs = frame->findChild<FluentQt::SegmentedWidget *>("receiveEditorTabs");
                QVERIFY(tabs);
                tabs->setCurrentItem(QStringLiteral("format"));
                fields->setCurrentCell(rpmRow, 0);
                QTimer::singleShot(0, &host, [&] {
                    auto *field = host.findChild<AppDialog *>("receiveFieldEditor");
                    QVERIFY(field);
                    auto closeField = qScopeGuard([field] { field->reject(); });
                    auto *name = field->findChild<QLineEdit *>("receiveFieldName");
                    QVERIFY(name);
                    name->setText(QStringLiteral("speed"));
                    field->yesButton()->click();
                    closeField.dismiss();
                });
                edit->click();
                QTimer::singleShot(0, &host, [&] {
                    auto *impact = host.findChild<AppDialog *>("frameTemplateImpact");
                    QVERIFY(impact);
                    auto closeImpact = qScopeGuard([impact] { impact->reject(); });
                    auto *references = impact->findChild<QTableWidget *>("frameTemplateImpactReferences");
                    QVERIFY(references);
                    QVERIFY(!references->findItems(QStringLiteral("读取字段 rpm → speed"), Qt::MatchExactly).isEmpty());
                    QVERIFY(!references->findItems(QStringLiteral("写入字段 rpm → speed"), Qt::MatchExactly).isEmpty());
                    QVERIFY(!references->findItems(QStringLiteral("speedReadout"), Qt::MatchExactly).isEmpty());
                    QVERIFY(!references->findItems(QStringLiteral("trace · RPM (1)"), Qt::MatchExactly).isEmpty());
                    QVERIFY(!references->findItems(QStringLiteral("records"), Qt::MatchExactly).isEmpty());
                    QVERIFY(references->findItems(QStringLiteral("trace · CMD (2)"), Qt::MatchExactly).isEmpty());
                    impact->yesButton()->click();
                    closeImpact.dismiss();
                });
                frame->yesButton()->click();
                closeFrame.dismiss();
            });
            openFrame->click();
            source->yesButton()->click();
            closeSource.dismiss();
        });
        QVERIFY(editDevicePoint(&project, &point, &host, false));
        QCOMPARE(point.value("binding").toObject().value("key").toString(), QStringLiteral("speed"));
        QCOMPARE(project.logic.value("points").toArray().first().toObject().value("binding").toObject().value("key").toString(),
                 QStringLiteral("speed"));
        entry = *FrameTemplates::find(project.frameTemplates, id);
        QVERIFY(entry.sample.isEmpty());
        Project loaded;
        QString error;
        const auto saved = project.toJson();
        QCOMPARE(saved.value("version"), QJsonValue("1.3"));
        QVERIFY2(Project::fromJson(saved, &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.toJson(), saved);
        QCOMPARE(loaded.widgets.at(3).toObject().value("binding").toObject().value("key").toString(), QStringLiteral("speed"));
        const auto curves = loaded.widgets.at(4).toObject().value("properties").toObject();
        QCOMPARE(curves.value("_curve_0_key").toString(), QStringLiteral("speed"));
        QCOMPARE(curves.value("_curve_1_key").toString(), QStringLiteral("cmd"));
        QCOMPARE(curves.value("_curve_7_key").toString(), QStringLiteral("speed"));
        const auto recordColumns = loaded.widgets.at(5).toObject().value("properties").toObject().value("recordColumns");
        QCOMPARE(recordColumns.toArray().first().toObject(), (QJsonObject{{"field", "speed"}, {"label", "RPM"}}));

        for (const auto &header : {QStringLiteral("AA55"), QStringLiteral("CC33")}) {
            const bool first = header == QLatin1String("AA55");
            entry.format.settings.insert("header", header);
            entry.format.settings.insert(FrameTemplates::SendDefaults, QJsonObject{{"cmd", first ? "1" : "2"}});
            loaded.frameTemplates.insert(id, entry.toJson());
            const QByteArray expected = QByteArray::fromHex(header.toLatin1() + (first ? "0301DC05D80D" : "0302FC08F60D"));
            RuntimeSurface surface;
            surface.build(loaded);
            surface.show();
            auto *card = surface.findChild<QWidget *>("TcpConfigCard");
            QVERIFY(card);
            auto *connect = buttonFor(card, QStringLiteral("连接"));
            auto *send = buttonFor(&surface, QStringLiteral("Send"));
            QVERIFY(connect && send);
            auto *input = surface.findChild<QWidget *>("LineEdit");
            QVERIFY(input);
            auto *edit = input->findChild<QLineEdit *>();
            QVERIFY(edit);
            connect->click();
            QTRY_VERIFY(server.hasPendingConnections());
            auto peer = std::unique_ptr<QTcpSocket>(server.nextPendingConnection());
            QTRY_VERIFY(surface.context()->hub()->isConnected());
            QSignalSpy notices(surface.context(), &RuntimeContext::notificationRequested);
            edit->clear();
            send->click();
            QTest::keyClick(edit, Qt::Key_Return);
            QCOMPARE(notices.size(), 2);
            for (const auto &notice : notices)
                QVERIFY(notice.at(1).toString().contains(QStringLiteral("必填字段 speed")));
            QVERIFY(!peer->bytesAvailable());
            edit->setText(first ? QStringLiteral("1500") : QStringLiteral("2300"));
            send->click();
            QTRY_COMPARE(peer->bytesAvailable(), expected.size());
            QCOMPARE(peer->readAll(), expected);
            QCOMPARE(peer->write(expected), expected.size());
            QTRY_COMPARE(surface.context()->projectData()->values().value("Speed").toInt(), first ? 1500 : 2300);
            auto *records = surface.findChild<QWidget *>(QStringLiteral("DataTable"))->findChild<QTableWidget *>();
            QVERIFY(records);
            QTRY_COMPARE(records->rowCount(), 1);
            QCOMPARE(records->item(0, 0)->text(), first ? QStringLiteral("1500") : QStringLiteral("2300"));
            const auto *display = surface.findChild<QWidget *>("Label");
            QVERIFY(display);
            const auto *readout = display->findChild<QLabel *>();
            QVERIFY(readout);
            QTRY_COMPARE(readout->text(), QString::number(first ? 1500 : 2300));
            auto *chart = dynamic_cast<RealtimeChartWidget *>(surface.findChild<HmiWidget *>("RealtimeChart"));
            QVERIFY(chart);
            QTemporaryDir history;
            QFile samples(history.filePath("curves.json"));
            chart->saveHistory(samples.fileName());
            QVERIFY(samples.open(QIODevice::ReadOnly));
            const auto recorded = QJsonDocument::fromJson(samples.readAll()).object();
            QCOMPARE(recorded.value("RPM").toArray(), QJsonArray{first ? 15.0 : 23.0});
            QCOMPARE(recorded.value("CMD").toArray(), QJsonArray{first ? 1.0 : 2.0});
            Q_EMIT edit->returnPressed();
            QTRY_COMPARE(peer->bytesAvailable(), expected.size());
            QCOMPARE(peer->readAll(), expected);
        }
    }

    void changingReceiveTemplatesKeepsSameNamedFieldsSeparate()
    {
        Project before;
        const auto entry = [](const QString &name, const QString &header) {
            const QJsonArray fields{QJsonValue(QJsonArray{"value", 0, 1, "uint8"})};
            return FrameTemplates::Entry{name, {QStringLiteral("hex"),
                {{"header", header}, {"fixedLength", 2}, {"fields", fields}}}, {}};
        };
        before.frameTemplates = {{"speed", entry("Speed", "AA").toJson()}, {"heat", entry("Heat", "BB").toJson()}};
        before.widgets = {tcpCard("device", 60, {{FrameTemplates::ReceiveIds, QJsonArray{"speed", "heat"}}})};
        const auto point = [](const QString &name, const QString &field) {
            return QJsonObject{{"name", name}, {"binding", QJsonObject{{"sourceCardId", "device"}, {"key", field}}}};
        };
        before.logic.insert("points", QJsonArray{point("Speed", "speed.value"), point("Heat", "heat.value")});
        const auto switchTo = [](Project project, const QString &id) {
            auto card = project.widgets.first().toObject();
            auto props = card.value("properties").toObject();
            props.remove(FrameTemplates::ReceiveIds);
            props.insert(FrameTemplates::ReceiveId, id);
            card.insert("properties", props);
            project.widgets[0] = card;
            return project;
        };
        const auto key = [](const Project &project, int row) {
            return project.logic.value("points").toArray().at(row).toObject().value("binding").toObject().value("key");
        };
        QWidget host;
        host.resize(980, 680);
        host.show();
        const auto respond = [&](bool accept) {
            QTimer::singleShot(0, &host, [&, accept] {
                auto *review = host.findChild<AppDialog *>("frameTemplateImpact");
                QVERIFY(review);
                (accept ? review->yesButton() : review->cancelButton())->click();
            });
        };
        auto speed = switchTo(before, "speed");
        respond(false);
        QVERIFY(!confirmReceiveTemplateSelection(before, speed, "device", &host));
        QCOMPARE(speed.logic, before.logic);
        respond(true);
        QVERIFY(confirmReceiveTemplateSelection(before, speed, "device", &host));
        QCOMPARE(key(speed, 0), QJsonValue("value"));
        QCOMPARE(key(speed, 1), QJsonValue("heat.value"));

        auto heat = switchTo(speed, "heat");
        respond(true);
        QVERIFY(confirmReceiveTemplateSelection(speed, heat, "device", &host));
        QCOMPARE(key(heat, 0), QJsonValue("speed.value"));
        QCOMPARE(key(heat, 1), QJsonValue("value"));
    }

    void projectDataRoutesAggregateAndKeepAlarmStateAcrossDisconnect()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Project project;
        project.logic = {
            {"points",
             QJsonArray{QJsonObject{{"name", "L1"}, {"binding", QJsonObject{{"key", "fault"}, {"sourceCardId", "A"}}}},
                        QJsonObject{{"name", "L2"}, {"binding", QJsonObject{{"key", "fault"}, {"sourceCardId", "B"}}}},
                        QJsonObject{{"name", "Any"}, {"expression", "T[\"L1\"] or T[\"L2\"]"}}}},
            {"alarms", QJsonArray{QJsonObject{
                           {"id", "fault"}, {"condition", "T[\"Any\"] != 0"}, {"level", 3}, {"text", "总故障"}}}}};
        RuntimeContext context;
        context.configureData(project);
        context.projectData()->configure(project.logic, dir.filePath("history.json"));
        auto display = std::unique_ptr<HmiWidget>(
            createHmiWidget("NumericDisplay", {{"displayFormat", "枚举"}, {"textList", "0=正常\n1=故障|#d13438"}}));
        context.registerWidget("status", display.get());
        display->attach(&context);
        context.addBinding(
            *BindingEntry::fromWidget({{"id", "status"},
                                       {"type", "NumericDisplay"},
                                       {"binding", QJsonObject{{"parseMode", ParseMode::DataPoint}, {"key", "Any"}}}}));
        FakeLink a, b;
        context.hub()->addLink(&a, "A");
        context.hub()->addLink(&b, "B");
        context.setActive(true);
        QSignalSpy raised(context.projectData(), &ProjectData::alarmRaised);
        b.inject("fault=0\n");
        QVERIFY(!context.projectData()->values().value("Any").isValid());
        b.inject("fault=1\n");
        QCOMPARE(raised.size(), 1);
        QVERIFY(context.projectData()->alarms().first().known); // A is still unknown; B's known fault wins.
        QVERIFY(context.projectData()->audible());
        QVERIFY(context.projectData()->alarms().first().active);
        a.inject("fault=0\n");
        QCOMPARE(raised.size(), 1); // A must not overwrite B's fault.
        b.setConnected(false);
        QVERIFY(!context.projectData()->values().value("Any").isValid());
        QVERIFY(context.projectData()->alarms().first().active); // unknown is not a recovery
        context.projectData()->silence();
        QVERIFY(!context.projectData()->audible());
        b.setConnected(true);
        b.inject("fault=0\n");
        QVERIFY(!context.projectData()->alarms().first().active);
        QVERIFY(context.projectData()->alarms().first().outstanding());
        context.projectData()->acknowledge("fault");
        QVERIFY(!context.projectData()->alarms().first().outstanding());
        b.inject("fault=1\n");
        QCOMPARE(raised.size(), 2);
        QVERIFY(context.projectData()->audible());
        bool textShown = false;
        for (auto *label : display->findChildren<QLabel *>())
            textShown |= label->text() == QStringLiteral("故障");
        QVERIFY(textShown);
        auto badgeProps = display->properties();
        badgeProps.insert("displayStyle", "状态徽标");
        badgeProps.insert("unknownText", "未定义");
        display->setProperties(badgeProps);
        auto *badge = display->findChild<FluentQt::InfoBadge *>("numericDisplayBadge");
        QVERIFY(badge && !badge->isHidden());
        QCOMPARE(badge->text(), QStringLiteral("故障"));
        const QColor faultBackground = badge->lightBackgroundColor();
        display->applyBoundValue(0, {});
        QCOMPARE(badge->text(), QStringLiteral("正常"));
        QVERIFY(badge->lightBackgroundColor() != faultBackground);
        display->applyBoundValue(9, {});
        QCOMPARE(badge->text(), QStringLiteral("未定义"));
        display->applyBoundValue({}, {});
        QCOMPARE(badge->text(), QString::fromUtf8("—"));
        badgeProps.remove("displayStyle");
        display->setProperties(badgeProps);
        QVERIFY(badge->isHidden());
        context.projectData()->flushHistory();
        ProjectData restored;
        const QString historyPath = dir.filePath("history.json");
        restored.configure(project.logic, historyPath);
        QTRY_COMPARE(restored.history().size(), 5); // raise, silence, recovery, acknowledge, new raise
        QVERIFY(restored.history().first().toObject().value("time").toString().endsWith(QLatin1Char('Z')));

        const auto onDisk = [&] {
            QFile file(historyPath);
            return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).array() : QJsonArray();
        };
        QLockFile competingWriter(historyPath + QStringLiteral(".lock"));
        QVERIFY(competingWriter.tryLock(0));
        context.projectData()->acknowledge("fault");
        context.projectData()->flushHistory();
        ProjectData pending;
        pending.configure(project.logic, historyPath);
        QTRY_COMPARE(pending.history().size(), 6);
        auto external = onDisk();
        QCOMPARE(external.size(), 5);
        external.append(QJsonObject{{"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                                    {"id", "external event"}, {"level", 1}, {"event", "raised"}});
        QSaveFile writtenByOtherProcess(historyPath);
        QVERIFY(writtenByOtherProcess.open(QIODevice::WriteOnly));
        const auto bytes = QJsonDocument(external).toJson();
        QCOMPARE(writtenByOtherProcess.write(bytes), bytes.size());
        QVERIFY(writtenByOtherProcess.commit());
        competingWriter.unlock();
        QTRY_COMPARE(onDisk().size(), 7); // timed retry must merge the new file, not overwrite it
        const auto events = onDisk();
        QVERIFY(std::any_of(events.begin(), events.end(), [](const QJsonValue &event) {
            return event.toObject().value("id") == QStringLiteral("external event");
        }));
    }

    void numericCardRangesUseUnroundedFeedback()
    {
        const QJsonObject props{{"displayFormat", "自动"}, {"decimals", "1"}, {"unit", "℃"},
                                {"colorRanges", QJsonArray{QJsonObject{{"color", "#008040"}},
                                                           QJsonObject{{"min", 8}, {"color", "#E0A000"}},
                                                           QJsonObject{{"min", 10}, {"color", "#D13438"}}}}};
        RuntimeContext context;
        FakeLink link;
        QWidget host;
        auto *card = createHmiWidget("NumericDisplay", props, &host);
        card->resize(180, 100);
        host.show();
        context.registerWidget("card", card);
        card->attach(&context);
        const auto binding = BindingEntry::fromWidget({{"id", "card"}, {"type", "NumericDisplay"}, {"properties", props},
                                                       {"binding", QJsonObject{{"key", "temp100"}, {"expression", "value / 100"}}}});
        QVERIFY(binding);
        context.addBinding(*binding);
        context.hub()->addLink(&link);
        context.setActive(true);
        const auto *reading = card->findChild<FluentQt::FluentLabelBase *>("numericDisplayValue");
        QVERIFY(reading);
        const auto *markers = card->findChild<QLabel *>("numericDisplayThresholds");
        QVERIFY(markers && markers->isVisible());
        QCOMPARE(markers->text().count(u'≥'), 2);
        QVERIFY(markers->text().contains(QStringLiteral("≥8℃")) && markers->text().contains(QStringLiteral("≥10℃")));

        link.inject("temp100=799\n");
        QCOMPARE(reading->text(), QStringLiteral("7.99")); // Rounding to 8.0 would display the next range.
        QCOMPARE(reading->lightColor(), QColor("#008040"));
        const int configuredSize = reading->font().pixelSize();
        link.inject("temp100=799.9999999999999\n");
        QCOMPARE(reading->text(), QStringLiteral("7.999999999999999"));
        QCOMPARE(reading->lightColor(), QColor("#008040"));
        QVERIFY(reading->fontMetrics().horizontalAdvance(reading->text()) <= reading->contentsRect().width());
        QVERIFY(reading->font().pixelSize() < configuredSize);
        card->resize(40, 100);
        QCOMPARE(reading->toolTip(), reading->text());
        QVERIFY(card->toolTip().contains(QStringLiteral("≥10℃")));
        card->resize(500, 100);
        QCOMPARE(reading->font().pixelSize(), configuredSize);
        QVERIFY(reading->toolTip().isEmpty());
        card->resize(180, 100);
        QVERIFY(reading->font().pixelSize() < configuredSize);
        link.inject("temp100=800\n");
        QCOMPARE(reading->text(), QStringLiteral("8.0"));
        QCOMPARE(reading->lightColor(), QColor("#E0A000"));
        QCOMPARE(reading->font().pixelSize(), configuredSize);
    }

    void enumEditorHighlightsConflictingValues()
    {
        QWidget host;
        host.resize(800, 600);
        host.show();
        const QJsonObject tables{{"mode", "10=手动\n42=自动\n90=维护"}};
        QTimer::singleShot(0, &host, [&] {
            auto *dialog = host.findChild<AppDialog *>("enumMappingEditor");
            QVERIFY(dialog);
            auto close = qScopeGuard([dialog] { dialog->reject(); });
            QSignalSpy accepted(dialog, &AppDialog::yesSignal);
            auto *rows = dialog->findChild<QTableWidget *>("enumMappingRows");
            QVERIFY(rows && rows->rowCount() == 3);
            const auto valueEdit = [rows](int row) { return rows->cellWidget(row, 0)->findChild<FluentQt::LineEdit *>(); };
            auto *conflict = valueEdit(2);
            QVERIFY(valueEdit(0) && valueEdit(1) && conflict);
            conflict->setText("42.0");
            QVERIFY(!valueEdit(0)->isError() && valueEdit(1)->isError() && conflict->isError());
            dialog->yesButton()->click();
            QCOMPARE(accepted.size(), 0);
            conflict->setText("91");
            QVERIFY(!valueEdit(1)->isError() && !conflict->isError());
            dialog->yesButton()->click();
            QCOMPARE(accepted.size(), 1);
            close.dismiss();
        });
        const auto result = editEnumMapping("ComboBox", {{"enumTable", "mode"}}, tables, true, &host);
        QVERIFY(result);
        QCOMPARE(result->tables.value("mode").toString(), QStringLiteral("10=手动\n42=自动\n91=维护"));
    }

    void projectDataCommitsSameFrameBeforeEvaluatingAlarms()
    {
        Project project;
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "a"}, {"binding", QJsonObject{{"key", "a"}}}},
                                               QJsonObject{{"name", "b"}, {"binding", QJsonObject{{"key", "b"}}}},
                                               QJsonObject{{"name", "sum"}, {"expression", "T[\"a\"] + T[\"b\"]"}}}},
                         {"alarms", QJsonArray{QJsonObject{{"id", "mismatch"}, {"condition", "T[\"sum\"] != 10"}}}}};
        RuntimeContext context;
        context.configureData(project);
        context.projectData()->configure(project.logic);
        FakeLink link;
        context.hub()->addLink(&link, "A");
        context.setActive(true);
        QSignalSpy raised(context.projectData(), &ProjectData::alarmRaised);
        link.inject("a=1,b=9\n");
        link.inject("a=9,b=1\n");
        QCOMPARE(context.projectData()->values().value("sum").toInt(), 10);
        QCOMPARE(raised.size(), 0);
        Project rawProject;
        rawProject.logic = {
            {"points", QJsonArray{QJsonObject{{"name", "fault"},
                                              {"binding", QJsonObject{{"parseMode", ParseMode::HexBytes},
                                                                      {"frameHeader", "AA"},
                                                                      {"frameTail", "55"},
                                                                      {"dataType", "uint8"}}}}}},
            {"alarms", QJsonArray{QJsonObject{{"id", "raw"}, {"condition", "T[\"fault\"] == 1"}}}}};
        RuntimeContext raw;
        raw.configureData(rawProject);
        raw.projectData()->configure(rawProject.logic);
        raw.setActive(true);
        QSignalSpy rawRaised(raw.projectData(), &ProjectData::alarmRaised);
        emit raw.hub()->unitReceived(QByteArray::fromHex("AA0155AA0055"), {}, DataSource{"A", 1, {}});
        QCOMPARE(rawRaised.size(), 1);
        QVERIFY(!raw.projectData()->alarms().first().active);
        QVERIFY(raw.projectData()->alarms().first().outstanding());

        project.logic = {
            {"points", QJsonArray{QJsonObject{{"name", "raw"},
                {"binding", QJsonObject{{"parseMode", ParseMode::HexBytes}, {"byteOffset", 2}, {"dataType", "uint8"}}}},
                QJsonObject{{"name", "field"}, {"binding", QJsonObject{{"key", "decoded"}}}}}},
            {"alarms", QJsonArray{QJsonObject{{"id", "mismatch"}, {"condition", "T[\"raw\"] != T[\"field\"]"}}}}};
        RuntimeContext mixed;
        FakeLink framed;
        mixed.configureData(project);
        mixed.projectData()->configure(project.logic);
        QVERIFY(framed.setParser("hex", {{"header", "AA55"}, {"footer", ""}, {"fixedLength", 4},
                                        {"fields", QJsonArray{QJsonValue(QJsonArray{"decoded", 1, 1, "uint8"})}}}));
        mixed.hub()->addLink(&framed, "A");
        mixed.setActive(true);
        QSignalSpy mixedRaised(mixed.projectData(), &ProjectData::alarmRaised);
        framed.inject(QByteArray::fromHex("AA550101AA550202"));
        QCOMPARE(mixed.projectData()->values().value("raw").toInt(), 2);
        QCOMPARE(mixed.projectData()->values().value("field").toInt(), 2);
        QCOMPARE(mixedRaised.size(), 0);

        project.logic.insert("points", QJsonArray{QJsonObject{{"name", "raw"},
            {"binding", QJsonObject{{"parseMode", ParseMode::HexBytes}, {"frameHeader", "763D"},
                {"frameTail", "0A"}, {"dataType", "uint8"}, {"expression", "value - 48"}}}},
            QJsonObject{{"name", "field"}, {"binding", QJsonObject{{"key", "v"}}}}});
        RuntimeContext lines;
        FakeLink lineLink;
        lines.configureData(project);
        lines.projectData()->configure(project.logic);
        lines.hub()->addLink(&lineLink, "A");
        lines.setActive(true);
        QSignalSpy lineAlarms(lines.projectData(), &ProjectData::alarmRaised);
        lineLink.inject("v=0\n");
        lineLink.inject("v=1\nv=2\nv=");
        lineLink.inject("3\nv=4\n");
        QCOMPARE(lines.projectData()->values().value("raw").toInt(), 4);
        QCOMPARE(lines.projectData()->values().value("field").toInt(), 4);
        QCOMPARE(lineAlarms.size(), 0);
    }

    void dataTableCoalescesOnlyTheLatestMatchingFrame()
    {
        RuntimeContext context;
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("DataTable", {{"sourceCardId", "A"}}));
        widget->attach(&context);
        auto *table = widget->findChild<QTableWidget *>();
        auto *pause = widget->findChild<QToolButton *>("tablePause");
        auto *clear = widget->findChild<QToolButton *>("tableClear");
        QVERIFY(table && pause && clear);
        QSignalSpy inserted(table->model(), &QAbstractItemModel::rowsInserted);
        QSignalSpy changed(table, &QTableWidget::cellChanged);
        const DataSource source{"A", nextDataStream(), {}};
        for (int i = 0; i < 1000; ++i)
            emit context.hub()->messageReceived({{"v", i}}, source);
        emit context.hub()->messageReceived({{"b", 12}, {"a", 34}}, source);
        emit context.hub()->messageReceived({{"other", 45}}, DataSource{"B", nextDataStream(), {}});
        QCOMPARE(inserted.count(), 0);
        QTRY_COMPARE(table->rowCount(), 2);
        QCOMPARE(inserted.count(), 1);
        QCOMPARE(changed.count(), 4);
        QCOMPARE(table->item(0, 0)->text(), QStringLiteral("b"));
        QCOMPARE(table->item(1, 1)->text(), QStringLiteral("34"));

        emit context.hub()->messageReceived({{"b", 12}, {"a", 56}}, source);
        pause->click();
        QCOMPARE(changed.count(), 5);
        QCOMPARE(table->item(1, 1)->text(), QStringLiteral("56"));
        emit context.hub()->messageReceived({{"paused", 0}}, source);
        pause->click();
        emit context.hub()->messageReceived({{"discard", 1}}, source);
        clear->click();
        QTest::qWait(80);
        QCOMPARE(table->rowCount(), 0);
        emit context.hub()->messageReceived({{"old", 1}}, source);
        widget->detach();
        widget->attach(&context);
        pause->click();
        QCOMPARE(table->rowCount(), 0);
    }

    void dataTableBatchesRecordsAndWrapsRowsOnScroll()
    {
        RuntimeContext context;
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("DataTable", {
            {"recordMode", "逐行记录"}, {"maxRows", 500},
            {"recordColumns", QJsonArray{QJsonObject{{"field", "@time"}, {"label", "time"}},
                                         QJsonObject{{"field", "n"}}, QJsonObject{{"field", "note"}}}}}));
        auto *records = dynamic_cast<DataTableWidget *>(widget.get());
        QVERIFY(records);
        widget->resize(480, 260);
        widget->attach(&context);
        widget->show();
        auto *table = widget->findChild<QTableWidget *>();
        auto *pause = widget->findChild<QToolButton *>("tablePause");
        auto *clear = widget->findChild<QToolButton *>("tableClear");
        QVERIFY(table && pause && clear);
        QSignalSpy inserted(table->model(), &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(table->model(), &QAbstractItemModel::rowsRemoved);
        const QString longNote = QStringLiteral("one\ntwo\nthree\nfour");
        for (int i = 0; i < 1500; ++i)
            emit context.hub()->messageReceived({{"n", i}, {"note", longNote}}, {});
        emit context.hub()->messageReceived({{"unrelated", 1}}, {});
        QCOMPARE(table->rowCount(), 0);
        QTRY_COMPARE(table->rowCount(), 500);
        QCOMPARE(inserted.count(), 1);
        QCOMPARE(removed.count(), 0);
        for (int row = 0; row < 500; ++row)
            QCOMPARE(table->item(row, 1)->text(), QString::number(1000 + row));
        const int base = table->verticalHeader()->defaultSectionSize();
        QTRY_VERIFY(table->rowHeight(499) > base);
        auto *scroll = table->verticalScrollBar();
        QTRY_COMPARE(scroll->value(), scroll->maximum());
        QCOMPARE(table->rowHeight(200), base);
        table->scrollTo(table->model()->index(200, 0), QAbstractItemView::PositionAtTop);
        QTRY_VERIFY(table->rowHeight(200) > base);

        for (int i = 1500; i < 1510; ++i)
            emit context.hub()->messageReceived({{"n", i}}, {});
        pause->click();
        QCOMPARE(inserted.count(), 2);
        QCOMPARE(removed.count(), 1);
        QCOMPARE(table->item(0, 1)->text(), QStringLiteral("1010"));
        QCOMPARE(table->item(499, 1)->text(), QStringLiteral("1509"));
        QVERIFY(table->item(499, 2)->text().isEmpty());
        clear->click();
        emit context.hub()->messageReceived({{"n", -1}}, {});
        pause->click();
        emit context.hub()->messageReceived({{"n", 0}}, {});
        clear->click();
        emit context.hub()->messageReceived({{"n", 1}}, {});
        QTest::qSleep(20); // Different arrival times in a single display batch.
        emit context.hub()->messageReceived({{"n", 2}, {"note", "a,b"}}, {});
        QTemporaryDir dir;
        QFile csv(dir.filePath("table.csv"));
        QString error;
        QVERIFY2(records->saveCsv(csv.fileName(), &error), qPrintable(error));
        QCOMPARE(table->rowCount(), 2);
        const QString first = table->item(0, 0)->text();
        const QString second = table->item(1, 0)->text();
        QVERIFY(QTime::fromString(first, QStringLiteral("HH:mm:ss.zzz")).isValid());
        QVERIFY(first != second);
        QVERIFY(csv.open(QIODevice::ReadOnly));
        QCOMPARE(csv.readAll(), "\xef\xbb\xbftime,n,note\r\n" + first.toUtf8() + ",1,\r\n" + second.toUtf8() + ",2,\"a,b\"\r\n");
    }

    void projectPointsKeepInvalidValuesOutOfRecordsAndCommands()
    {
        Project project;
        project.widgets = {QJsonObject{{"id", "A"}, {"type", "TcpConfigCard"}},
                           QJsonObject{{"id", "B"}, {"type", "TcpConfigCard"}},
                           QJsonObject{{"id", "PLC"}, {"type", "S7ConfigCard"}}};
        const auto receive = [](const char *key) {
            return QJsonObject{{"parseMode", "键值匹配"}, {"sourceCardId", "A"}, {"key", key}};
        };
        auto temperature = receive("temp");
        temperature.insert("expression", "value / (100 - value)");
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "rpm"}, {"binding", receive("rpm")}},
                                                QJsonObject{{"name", "temp"}, {"binding", temperature}},
                                                QJsonObject{{"name", "Kp"}, {"initialValue", 1.25}}}},
                         {"alarms", QJsonArray{QJsonObject{{"id", "high"}, {"condition", "T[\"temp\"] > 50"}}}}};
        RuntimeContext context;
        FakeLink a;
        context.configureData(project);
        context.projectData()->configure(project.logic);
        context.hub()->addLink(&a, "A");
        context.setActive(true);
        auto table = std::unique_ptr<HmiWidget>(createHmiWidget("DataTable", {{"recordMode", "逐行记录"},
            {"recordSource", "points"}, {"recordTriggerPoint", "rpm"},
            {"recordColumns", QJsonArray{QJsonObject{{"field", "temp"}}, QJsonObject{{"field", "Kp"}}}}}));
        table->attach(&context);
        DataSource first{"A", nextDataStream(), "192.0.2.1:1000"};
        first.device = "192.0.2.1";
        DataSource second{"A", nextDataStream(), "192.0.2.2:1000"};
        second.device = "192.0.2.2";
        DataSource survivor{"A", nextDataStream(), "192.0.2.1:1001"};
        survivor.device = first.device;
        const QString pointId = QStringLiteral("@data:temp");
        auto *display = table->findChild<QTableWidget *>();
        QVERIFY(display);
        auto *data = context.projectData();
        emit context.hub()->unitReceived({}, Message{{"rpm", 1500}, {"temp", 20}}, first);
        QCOMPARE(data->sample("temp").quality, DataQuality::Current);
        QVERIFY(context.inputValue(pointId));
        emit context.hub()->unitReceived({}, Message{{"rpm", 1400}, {"temp", 100}}, first);
        QCOMPARE(data->sample("temp").quality, DataQuality::ConversionFailed);
        QCOMPARE(data->sample("temp").value.toDouble(), 0.25);
        QVERIFY(!data->alarms().first().known);
        QVERIFY(!context.inputValue(pointId));
        QTRY_COMPARE(display->rowCount(), 2);
        QCOMPARE(display->item(0, 0)->text(), QStringLiteral("0.25"));
        QCOMPARE(display->item(0, 1)->text(), QStringLiteral("1.25"));
        QVERIFY(display->item(1, 0)->text().isEmpty());
        emit context.hub()->unitReceived({}, Message{{"rpm", 900}}, second);
        QCOMPARE(data->sample("rpm").quality, DataQuality::Ambiguous);
        QVERIFY(!data->values().value("rpm").isValid());
        QCOMPARE(display->rowCount(), 2);
        emit context.hub()->streamClosed(second);
        QCOMPARE(data->values().value("rpm").toInt(), 1400);
        emit context.hub()->unitReceived({}, Message{{"rpm", 900}}, second);
        emit context.hub()->streamClosed(first);
        QCOMPARE(data->sample("rpm").quality, DataQuality::Old);
        QCOMPARE(data->sample("rpm").value.toInt(), 1400);
        emit context.hub()->unitReceived({}, Message{{"rpm", 2100}}, second);
        QVERIFY(!context.inputValue(QStringLiteral("@data:rpm")));
        emit context.hub()->streamClosed(second);
        emit context.hub()->unitReceived({}, Message{{"rpm", 2200}}, survivor);
        QCOMPARE(data->sample("rpm").quality, DataQuality::Old);
        emit context.hub()->streamClosed(survivor);
        DataSource firstReconnected{"A", nextDataStream(), "192.0.2.1:2000"};
        firstReconnected.device = first.device;
        emit context.hub()->unitReceived({}, Message{{"rpm", 1300}}, firstReconnected);
        QCOMPARE(data->sample("rpm").quality, DataQuality::Current);
        QCOMPARE(data->sample("rpm").value.toInt(), 1300);
        auto input = std::unique_ptr<HmiWidget>(createHmiWidget("LineEdit", {{"text", "2.5"}, {"inputOnly", true}}));
        context.registerWidget("@data:Kp", input.get());
        QVERIFY(!context.inputValue(QStringLiteral("@data:Kp")));
        QCOMPARE(context.inputValue(pointInputId("Kp"))->value.toDouble(), 1.25);
        QCOMPARE(context.inputValue(widgetInputId("@data:Kp"))->text(), QStringLiteral("2.5"));
        auto command = CommandEncoder::modbusFromProperties({{"commandTargetId", "PLC"}, {"mbFunc", "06 写单寄存器"},
                                                              {"mbAddress", 100}, {"mbValue", "7"}});
        QVERIFY(command.command);
        QVERIFY(!context.send(command));
        QVERIFY(a.sent.isEmpty());
    }

    void canRecoveryIsPerChannelAndOptIn()
    {
        const QByteArray oldQueries = qgetenv("FHMI_CAN_STATUS_QUERIES");
        qputenv("FHMI_CAN_STATUS_QUERIES", "1");
        const auto restoreQueries = qScopeGuard([oldQueries] {
            if (oldQueries.isNull())
                qunsetenv("FHMI_CAN_STATUS_QUERIES");
            else
                qputenv("FHMI_CAN_STATUS_QUERIES", oldQueries);
        });
        struct Backend : CanPollingBackend
        {
            std::atomic<bool> off{true};
            std::atomic<int> recovered{0};
            std::atomic<int> written{0};
            QSemaphore allowRecovery;
            bool openState = false;
            ~Backend() override { close(); }
            bool open(const CanSettings &s, QString *) override
            {
                setAutoRecover(s.autoRecover);
                openState = true;
                startWorker();
                return true;
            }
            void close() override
            {
                stopWorker();
                openState = false;
            }
            bool isOpen() const override { return openState; }
            QString description() const override { return "recovery"; }
            bool readFrames(QList<CanFrame> &, QString *) override { return true; }
            bool writeFrame(const CanFrame &, QString *) override
            {
                ++written;
                return true;
            }
            CanBusState readBusState() override { return off ? CanBusState::BusOff : CanBusState::Normal; }
            bool recoverBus(QString *) override
            {
                ++recovered;
                if (!allowRecovery.tryAcquire(1, 3000))
                    return false;
                off = false;
                return true;
            }
        };
        Backend automatic, manual;
        CanSettings settings;
        settings.autoRecover = true;
        automatic.open(settings, nullptr);
        settings.autoRecover = false;
        manual.open(settings, nullptr);
        QTRY_COMPARE(automatic.recovered.load(), 1);
        QCOMPARE(manual.recovered.load(), 0);
        QVERIFY(!automatic.send({}, nullptr)); // a write during bus-off must not reach the driver after recovery
        automatic.allowRecovery.release();
        QTRY_VERIFY(!automatic.transmitState()->busOff);
        QVERIFY(automatic.send({}, nullptr));
        QTRY_COMPARE(automatic.written.load(), 1);
        QVERIFY(manual.isOpen());
        automatic.close();
        QVERIFY(manual.isOpen());
        manual.close();
    }
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("FluentHMI Tests"));
        QVERIFY(m_settingsDir.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
        EndpointOverrides::setBaseDirForTest(m_settingsDir.path());
        Q_INIT_RESOURCE(fluentqtwidgets);
    }


    void routesKeepBindingsFramesAndCommandsSeparate()
    {
        RuntimeContext context;
        context.setActive(true);
        auto a = std::unique_ptr<HmiWidget>(createHmiWidget("Label", {}));
        auto b = std::unique_ptr<HmiWidget>(createHmiWidget("Label", {}));
        auto raw = std::unique_ptr<HmiWidget>(createHmiWidget("Label", {{"text", ""}}));
        context.registerWidget("a", a.get()); context.registerWidget("b", b.get()); context.registerWidget("raw", raw.get());
        auto binding = [](const QString &id, const QJsonObject &config) {
            return *BindingEntry::fromWidget({{"id", id}, {"type", "Label"}, {"binding", config}});
        };
        context.addBinding(binding("a", {{"key","value"},{"sourceCardId","A"}}));
        context.addBinding(binding("b", {{"key","value"},{"sourceCardId","B"}}));
        context.addBinding(binding("raw", {{"parseMode",ParseMode::HexBytes},{"frameHeader","AA"},{"frameTail","55"},{"dataType","uint16"}}));
        FakeLink first, second;
        context.hub()->addLink(&first,"A"); context.hub()->addLink(&second,"B");
        QVERIFY(!context.send(CommandEncoder::encode({}, "AMBIGUOUS")));
        QVERIFY(first.sent.isEmpty() && second.sent.isEmpty());
        first.inject("value=11\n"); second.inject("value=22\n");
        QCOMPARE(a->findChild<QLabel *>()->text(), QStringLiteral("11"));
        QCOMPARE(b->findChild<QLabel *>()->text(), QStringLiteral("22"));
        first.inject(QByteArray::fromHex("AA01"));
        second.inject(QByteArray::fromHex("0255"));
        QVERIFY(raw->findChild<QLabel *>()->text().isEmpty());
        second.setConnected(false); // must not discard A's half frame
        first.inject(QByteArray::fromHex("0255"));
        QCOMPARE(raw->findChild<QLabel *>()->text(), QStringLiteral("258"));
        auto command = CommandEncoder::encode({{"commandTargetId","A"}},"RUN");
        QVERIFY(context.send(command));
        QCOMPARE(first.sent.size(),1); QCOMPARE(second.sent.size(),0);
        first.setConnected(false); second.setConnected(true);
        QVERIFY(!context.send(command)); // never fall back to B
        QVERIFY(second.sent.isEmpty());
        QVERIFY(context.send(CommandEncoder::encode({},"LEGACY")));
        QCOMPARE(second.sent.size(),1);

        first.setConnected(true);
        first.setConnectionId(QStringLiteral("*"));
        QVERIFY(context.send(CommandEncoder::encode({{"commandTargetId", "*"}}, "Only literal ID")));
        QCOMPARE(first.sent.size(), 2);
        QCOMPARE(second.sent.size(), 1);
        QVERIFY(context.send(CommandEncoder::encode({{"commandTargetId", DataRoute::Broadcast}}, "Broadcast")));
        QCOMPARE(first.sent.last(), QByteArray("Broadcast\r\n"));
        QCOMPARE(second.sent.last(), first.sent.last());
    }

    void slowModbusChannelDoesNotDelayAnotherChannel()
    {
        qint64 now = 0;
        RuntimeContext context;
        FakeLink slow, fast;
        QVERIFY(slow.setParser("modbus_tcp",{})); QVERIFY(fast.setParser("modbus_tcp",{}));
        context.hub()->addLink(&slow,"slow"); context.hub()->addLink(&fast,"fast");
        auto *poller = context.modbusPoller();
        poller->setLinkCard(&slow,&slow,{500,5000,1}); poller->setLinkCard(&fast,&fast,{50,100,2});
        ModbusNeed need; need.table="hr"; need.address=100;
        context.setCurveNeeds(this,{need});
        context.setClock([&] { return now; });
        context.setActive(true);
        QCOMPARE(slow.sent.size(),1); QCOMPARE(fast.sent.size(),1);
        QCOMPARE(quint8(slow.sent.first().at(6)),quint8(1));
        QCOMPARE(quint8(fast.sent.first().at(6)),quint8(2));
        fast.inject(plcReply(fast.sent.first(),{{100,42}}));
        now=50; poller->poll();
        QCOMPARE(fast.sent.size(),2); QCOMPARE(slow.sent.size(),1);
        QVERIFY(slow.modbusMaster()->busy());
    }

    void modbusFailureInvalidatesOnlyItsOwnProjectPoints()
    {
        qint64 now = 0;
        const auto point = [](const char *name, const char *source, int address) {
            return QJsonObject{{"name", name}, {"binding", QJsonObject{{"parseMode", "Modbus"},
                {"sourceCardId", source}, {"mbRegIndex", address}}}};
        };
        Project project;
        project.logic = {{"points", QJsonArray{point("a", "A", 100), point("otherBlock", "A", 200),
                                                point("b", "B", 100), point("latest", "", 100)}}};
        RuntimeContext context;
        context.configureData(project);
        FakeLink a, b;
        QVERIFY(a.setParser("modbus_tcp", {}));
        QVERIFY(b.setParser("modbus_tcp", {}));
        context.hub()->addLink(&a, "A");
        context.hub()->addLink(&b, "B");
        context.setClock([&] { return now; });
        context.setActive(true);
        QCOMPARE(a.sent.size(), 1);
        QCOMPARE(b.sent.size(), 1);
        a.inject(plcReply(a.sent.last(), {{100, 1}}));
        QCOMPARE(a.sent.size(), 2);
        a.inject(plcReply(a.sent.last(), {{200, 2}}));
        b.inject(plcReply(b.sent.last(), {{100, 3}}));
        QCOMPARE(context.projectData()->values().value("a").toInt(), 1);
        QVERIFY(!context.projectData()->values().value("latest").isValid());
        QCOMPARE(context.projectData()->sample("latest").quality, DataQuality::Ambiguous);

        now = 500;
        context.modbusPoller()->poll();
        QCOMPARE(a.sent.size(), 3);
        const auto request = a.sent.last();
        QVERIFY(QMetaObject::invokeMethod(a.modbusMaster()->findChild<QTimer *>(), "timeout"));
        const auto values = context.projectData()->values();
        QVERIFY(!values.value("a").isValid());
        QCOMPARE(values.value("otherBlock").toInt(), 2);
        QCOMPARE(values.value("b").toInt(), 3);
        QVERIFY(!values.value("latest").isValid());
        a.inject(plcReply(request, {{100, 99}}));
        QCOMPARE(context.projectData()->values(), values); // A late TCP reply cannot revive stale values.
    }

    void switchingConnectionClearsItsOldEndpointWithoutBroadeningTarget()
    {
        Project project;
        project.widgets = {
            QJsonObject{{"id", "tcp"}, {"type", "TcpConfigCard"}},
            QJsonObject{{"id", "server"}, {"type", "TcpConfigCard"}, {"properties", QJsonObject{{"defaultMode", "服务端"}}}},
            QJsonObject{{"id", "uart"}, {"type", "SerialConfigCard"}},
            QJsonObject{{"id", "bus"}, {"type", "CanConfigCard"}},
            QJsonObject{{"id", "switch"}, {"type", "ToggleSwitch"},
                        {"properties", QJsonObject{{"commandMode", "文本"}, {"onCommand", "01"},
                                                   {"commandTargetId", "tcp"}, {"commandEndpoint", "192.168.1.20:502"},
                                                   {"canId", "100"}}},
                        {"binding", QJsonObject{{"parseMode", "键值匹配"}, {"key", "state"}, {"sourceCardId", "tcp"},
                                                {"sourceEndpoint", "192.168.1.20:502"}}}},
        };
        DesignScene scene;
        QString error;
        QVERIFY2(scene.loadWidgets(project.widgets, &error), qPrintable(error));
        auto *item = scene.findItem("switch");
        PropertyEditor editor;
        editor.setProject(&project);
        editor.setScene(&scene);
        editor.showItem(item);
        editor.show();
        auto *target = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("发送连接")));
        auto *destination = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("发送子通道")));
        auto *source = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("来源连接")));
        auto *endpoint = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("来源子通道")));
        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("发送模式")));
        QVERIFY(target && destination && source && endpoint && mode);
        QVERIFY(!destination->isHidden() && !endpoint->isHidden());
        target->setCurrentIndex(target->findData(QStringLiteral("uart")));
        source->setCurrentIndex(source->findData(QStringLiteral("uart")));
        QVERIFY(destination->isHidden() && endpoint->isHidden());
        QVERIFY(item->propertyValue("commandEndpoint").toString().isEmpty());
        QVERIFY(item->binding().value("sourceEndpoint").toString().isEmpty());
        target->setCurrentIndex(target->findData(QStringLiteral("tcp")));
        source->setCurrentIndex(source->findData(QStringLiteral("tcp")));
        QVERIFY(destination->isHidden() && endpoint->isHidden());
        target->setCurrentIndex(target->findData(QStringLiteral("server")));
        source->setCurrentIndex(source->findData(QStringLiteral("server")));
        QVERIFY(!destination->isHidden() && !endpoint->isHidden());
        target->setCurrentIndex(target->findData(QStringLiteral("uart")));
        source->setCurrentIndex(source->findData(QStringLiteral("uart")));
        project.widgets = scene.widgetsJson();
        QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));

        target->setCurrentIndex(0);
        destination->setText(QStringLiteral("192.168.1.20:502")); // A route scoped only by endpoint.
        mode->setCurrentText(QStringLiteral("CAN"));
        QVERIFY(!destination->isHidden());
        QCOMPARE(item->propertyValue("commandEndpoint").toString(), QStringLiteral("192.168.1.20:502"));
        QVERIFY(!CommandEncoder::encode(item->properties(), QStringLiteral("01")).command.has_value());
        project.widgets = scene.widgetsJson();
        QVERIFY(!Project::validate(project.toJson(), &error));
        target->setCurrentIndex(target->findData(QStringLiteral("bus")));
        QVERIFY(destination->isHidden());
        project.widgets = scene.widgetsJson();
        QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));

        auto *parseMode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("解析模式")));
        QVERIFY(parseMode);
        parseMode->setCurrentIndex(parseMode->findData(ParseMode::JsonPath));
        QVERIFY(item->binding().value("jsonPath").toString().isEmpty());
        QCOMPARE(item->binding().value("sourceCardId").toString(), QStringLiteral("uart"));
        QVERIFY(!BindingEntry::fromWidget(item->toJson()).has_value());
        editor.showItem(scene.findItem(QStringLiteral("uart")));
        editor.showItem(item);
        parseMode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("解析模式")));
        QCOMPARE(parseMode->currentData().toString(), ParseMode::JsonPath);
        parseMode->setCurrentIndex(parseMode->findData(ParseMode::KeyValue));
        QCOMPARE(BindingEntry::fromWidget(item->toJson())->key, QStringLiteral("state"));
    }

    void explicitlyRoutedModbusControlDoesNotWriteItsLocalBinding()
    {
        RuntimeContext context;
        ModbusSlave local({1, 0, true}, ModbusSlaveStore::fromProperties({{"slaveHrCount", 10}}));
        context.hub()->addModbusSlave(&local, "local");
        FakeLink remote;
        QVERIFY(remote.setParser(QStringLiteral("modbus"), {}));
        context.hub()->addLink(&remote, "remote");
        const QJsonObject props{{"commandMode", "Modbus"}, {"sendOnChange", true},
                                {"commandTargetId", "remote"}, {"mbAddress", 2}};
        auto input = std::unique_ptr<HmiWidget>(createHmiWidget("SpinBox", props));
        context.registerWidget("control", input.get());
        context.addBinding(*BindingEntry::fromWidget({{"id", "control"}, {"type", "SpinBox"},
            {"binding", QJsonObject{{"parseMode", "Modbus"}, {"sourceCardId", "local"}, {"mbRegIndex", 2}}}}));
        input->attach(&context);
        auto *spin = input->findChild<QSpinBox *>();
        QVERIFY(spin);
        spin->setValue(7);
        QCOMPARE(remote.sent.size(), 1);
        QCOMPARE(local.store().value("hr", 2), quint16(0));

        auto localTarget = props;
        localTarget.insert("commandTargetId", "local");
        input->setProperties(localTarget);
        QSignalSpy changes(&local, &ModbusSlave::changed);
        spin->setValue(8);
        QCOMPARE(remote.sent.size(), 1);
        QCOMPARE(local.store().value("hr", 2), quint16(8));
        QCOMPARE(changes.size(), 1);

        const QJsonObject s7Target{{"commandMode", "S7"}, {"sendOnChange", true}, {"commandTargetId", "offline-plc"},
            {"s7Command", QJsonObject{{"address", "DB1.DBW0"}, {"dataType", "INT"}}}};
        input->setProperties(s7Target);
        spin->setValue(9);
        QCOMPARE(local.store().value("hr", 2), quint16(8)); // A named receive source is never an S7 destination.
        QCOMPARE(changes.size(), 1);

        Project project;
        const QJsonObject readProps{{"commandMode", "Modbus"}, {"mbFunc", "03 读保持寄存器"}, {"mbValue", "1"}};
        project.widgets = {tcpCard("remote", 60, {{"defaultParser", "modbus"}}),
            tcpCard("local", 280, {{"defaultParser", "modbus_tcp"}, {"modbusRole", "从站"}}),
            QJsonObject{{"id", "read"}, {"type", "PushButton"}, {"properties", readProps}}};
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "gain"},
            {"binding", QJsonObject{{"parseMode", "Modbus"}, {"sourceCardId", "local"}, {"mbRegIndex", 0}}}}}}};
        QString error;
        QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));
        QCOMPARE(previewCommandTarget(readProps, "PushButton", project).route.connectionId, QStringLiteral("remote"));
        const auto otherSlave = resolveProjectRoute(project.widgets, project.parserType(), ModbusDestination{2, 0x06},
                                                    {}, RoutePurpose::Send);
        QVERIFY(otherSlave);
        QCOMPARE(otherSlave->connectionId, QStringLiteral("remote"));
        auto unbound = std::unique_ptr<HmiWidget>(createHmiWidget("SpinBox", {}));
        context.registerWidget(pointInputId("gain"), unbound.get());
        context.configureData(project);
        unbound->attach(&context);
        auto *unboundSpin = unbound->findChild<QSpinBox *>();
        QVERIFY(unboundSpin);
        unboundSpin->setValue(12);
        QCOMPARE(local.store().value("hr", 0), quint16(0));
        QCOMPARE(changes.size(), 1);

        auto propsForRoute = readProps;
        QVERIFY(remote.setParser(QStringLiteral("modbus"), {}));
        for (const auto &route : {QString(), DataRoute::Broadcast}) {
            propsForRoute.insert("commandTargetId", route);
            const auto read = CommandEncoder::modbusFromProperties(propsForRoute);
            QVERIFY(read.command);
            QVERIFY(context.send(read));
            QCOMPARE(remote.sent.last(), CommandEncoder::rtuFrame(read.command->modbus));
            const auto response = QByteArray::fromHex("0103020000");
            remote.inject(response + modbusCrc(response));
        }
        QCOMPARE(remote.sent.size(), 3);
    }

    void canCaptureKeepsChannelsAndEvictedFramesAndFlushesTail()
    {
        QTemporaryDir directory;
        RuntimeContext context;
        auto widget=std::unique_ptr<HmiWidget>(createHmiWidget("CanMonitor",{{"maxMessages",8},{"autoSaveRows",3},{"autoSave",true},{"autoSaveDirectory",directory.path()}}));
        auto *monitor=dynamic_cast<CanMonitorWidget *>(widget.get());
        monitor->attach(&context);
        auto *recorder=monitor->findChild<CanRecorder *>();
        QSignalSpy finished(recorder,&CanRecorder::finished);
        CanFrame frame; frame.id=0x123; frame.data=QByteArray::fromHex("11"); frame.timestampMs=1700000000000LL;
        const DataSource sourceA{"A", 11, {}}, sourceB{"B", 22, {}};
        emit context.hub()->canFrames(nullptr,{frame,frame},false,sourceA);
        frame.data=QByteArray::fromHex("22");
        emit context.hub()->canFrames(nullptr,{frame,frame,frame},false,sourceB);
        auto *view=monitor->findChild<QTableView *>("canMessages");
        QTRY_COMPARE(view->model()->rowCount(),2); // identical IDs stay separate
        QHash<QString,QString> counts;
        for (int row = 0; row < 2; ++row) {
            const QModelIndex channel = view->model()->index(row, 10);
            QCOMPARE(channel.data(Qt::ToolTipRole), channel.data(Qt::DisplayRole));
            counts.insert(channel.data().toString(), view->model()->index(row, 8).data().toString());
        }
        QCOMPARE(counts.value("A"),QStringLiteral("2")); QCOMPARE(counts.value("B"),QStringLiteral("3"));
        monitor->findChild<QSpinBox *>("canMaxMessages")->setValue(1);
        QTRY_COMPARE(view->model()->rowCount(),1);
        emit context.hub()->canFrames(nullptr,{frame,frame,frame},false,sourceB);
        monitor->detach();
        QTRY_COMPARE(finished.size(),1);
        const auto files=QDir(directory.path()).entryList({"*.csv"},QDir::Files,QDir::Name);
        QCOMPARE(files.size(),3);
        QStringList records;
        QList<qsizetype> fileRows;
        for(const auto &name:files) {
            QFile file(QDir(directory.path()).filePath(name)); QVERIFY(file.open(QIODevice::ReadOnly));
            const auto lines=QString::fromUtf8(file.readAll()).split("\r\n",Qt::SkipEmptyParts);
            QVERIFY(lines.first().contains("connection_id")); records+=lines.mid(1);
            fileRows.append(lines.size()-1);
        }
        QCOMPARE(fileRows,QList<qsizetype>({3,3,2})); // changing display rows must neither rotate nor resize capture files
        QCOMPARE(records.size(),8);
        QVERIFY(records.at(0).contains("\"A\"")); QVERIFY(records.at(4).contains("\"B\""));
        QFile blocked(directory.filePath("not-a-directory")); QVERIFY(blocked.open(QIODevice::WriteOnly)); blocked.close();
        QSignalSpy failed(recorder,&CanRecorder::failed);
        recorder->start(blocked.fileName(),3); recorder->append({frame},false,sourceA,"CAN0",nullptr);
        QTRY_COMPARE(failed.size(),1); QVERIFY(!recorder->isRecording());
        QVERIFY(failed.at(0).at(2).toBool());
        recorder->start(blocked.fileName(), 3);
        recorder->append({frame}, false, sourceA, "CAN0", nullptr);
        recorder->start(directory.path(), 3);
        QTRY_COMPARE(failed.size(), 2);
        QVERIFY(!failed.at(1).at(2).toBool());
        QVERIFY(recorder->isRecording());
        recorder->stop();
    }

    void canSessionOpensClosesAndOutlivesItsCardWithoutBlockingUi()
    {
        struct DriverCalls
        {
            std::atomic<int> open{0};
            std::atomic<int> close{0};
            std::atomic<int> send{0};
            QSemaphore completeOpen;
            QSemaphore completeClose;
            QSemaphore completeSend;
        };
        struct DelayedBackend : CanBackend
        {
            std::shared_ptr<DriverCalls> calls;
            bool up = false;

            explicit DelayedBackend(std::shared_ptr<DriverCalls> calls) : calls(std::move(calls)) {}
            ~DelayedBackend() override { close(); }
            bool open(const CanSettings &, QString *) override
            {
                if (++calls->open == 1 && !calls->completeOpen.tryAcquire(1, 3000))
                    return false;
                up = true;
                return true;
            }
            void close() override
            {
                if (up) {
                    if (calls->close.load() == 0)
                        calls->completeClose.tryAcquire(1, 3000);
                    up = false;
                    ++calls->close;
                }
            }
            bool send(const CanFrame &frame, QString *) override
            {
                if (++calls->send == 1 && !calls->completeSend.tryAcquire(1, 3000))
                    return false;
                emit framesSent({frame});
                return true;
            }
            bool isOpen() const override { return up; }
            QString description() const override { return QStringLiteral("delayed"); }
        };
        auto calls = std::make_shared<DriverCalls>();
        const auto factory = [calls](const QString &, QString *) { return std::make_unique<DelayedBackend>(calls); };
        CanSession session(factory);
        QSignalSpy opened(&session, &CanSession::opened), stopped(&session, &CanSession::closed);
        int ticks = 0;
        QTimer heartbeat;
        heartbeat.setTimerType(Qt::PreciseTimer);
        heartbeat.setInterval(10);
        connect(&heartbeat, &QTimer::timeout, this, [&] { ++ticks; });
        heartbeat.start();
        QVERIFY(session.open({}, nullptr));
        QTRY_COMPARE(calls->open.load(), 1);
        QTRY_VERIFY(ticks >= 3);
        QCOMPARE(opened.size(), 0); // UI ticked while the driver open call was still running
        calls->completeOpen.release();
        QTRY_COMPARE(opened.size(), 1);
        QVERIFY(session.isOpen());

        QVERIFY(session.send({}, nullptr));
        QVERIFY(session.send({}, nullptr));
        QTRY_COMPARE(calls->send.load(), 1);
        const int before = ticks;
        session.close();
        calls->completeSend.release();
        QTRY_VERIFY(ticks - before >= 3);
        QCOMPARE(stopped.size(), 0); // UI ticked while the driver close call was still running
        calls->completeClose.release();
        QTRY_COMPARE(stopped.size(), 1);
        QCOMPARE(calls->close.load(), 1);
        QCOMPARE(calls->send.load(), 1); // only the already running driver call can finish

        auto detached = std::make_unique<CanSession>(factory);
        QVERIFY(detached->open({}, nullptr));
        QTRY_COMPARE(calls->open.load(), 2);
        detached.reset();
        QTRY_COMPARE(calls->close.load(), 2); // native cleanup outlives the card
    }

    void canLogRetainsNewestFramesAndCanStopFollowing()
    {
        RuntimeContext context;
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(
            createHmiWidget("CanMonitor", {{"displayMode", "滚动日志"}, {"maxMessages", 100}, {"autoScroll", true}}));
        auto *monitor = dynamic_cast<CanMonitorWidget *>(widget.get());
        QVERIFY(monitor);
        monitor->resize(720, 300);
        monitor->attach(&context);
        monitor->show();
        auto *view = monitor->findChild<QTableView *>("canMessages");
        auto *maximum = monitor->findChild<QSpinBox *>("canMaxMessages");
        auto *follow = monitor->findChild<FluentQt::CheckBox *>("canAutoScroll");
        auto *mode = monitor->findChild<FluentQt::ComboBox *>("canDisplayMode");
        QVERIFY(view && maximum && follow && mode);
        QVERIFY(view->isColumnHidden(7)); // period/count describe an aggregate, not an individual frame
        QVERIFY(view->isColumnHidden(8));
        QVERIFY(!view->isSortingEnabled());
        QVERIFY(follow->isVisible());
        QAbstractItemModelTester tester(view->model(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        QList<CanFrame> frames;
        for (int i = 0; i < 150; ++i) {
            CanFrame frame;
            frame.id = 0x123;
            frame.data = QByteArray(1, char(i));
            frame.timestampMs = 1700000000000LL + i;
            frames.append(frame);
        }
        emit context.hub()->canFrames(nullptr, frames, false);
        QTRY_COMPARE(view->model()->rowCount(), 100);
        QCOMPARE(view->model()->index(0, 1).data(Qt::UserRole).toLongLong(), 1700000000050LL);
        QCOMPARE(view->model()->index(99, 6).data().toString(), QStringLiteral("95"));
        QVERIFY(!view->model()->index(99, 6).data(Qt::ToolTipRole).isValid());
        for (int row = 0; row < 100; ++row) {
            QCOMPARE(view->model()->index(row, 0).data().toString(), QString::number(row + 51));
            QCOMPARE(view->model()->index(row, 0).data(Qt::UserRole).toULongLong(), quint64(row + 51));
        }
        auto *scroll = view->verticalScrollBar();
        QTRY_VERIFY(scroll->maximum() > 0);
        QTRY_COMPARE(scroll->value(), scroll->maximum());
        scroll->setValue(scroll->maximum() / 2);
        const auto visibleSequence = [&] { return view->model()->index(view->rowAt(0), 0).data().toString(); };
        const auto reading = visibleSequence();
        QVERIFY(!reading.isEmpty());
        CanFrame next = frames.last();
        next.data = QByteArray::fromHex("AA");
        next.timestampMs++;
        emit context.hub()->canFrames(nullptr, {next}, false);
        QTRY_COMPARE(view->model()->index(99, 6).data().toString(), QStringLiteral("AA"));
        QCOMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("52"));
        QCOMPARE(view->model()->index(99, 0).data().toString(), QStringLiteral("151"));
        QCOMPARE(visibleSequence(), reading);
        QVERIFY(follow->isChecked());
        scroll->setValue(scroll->maximum());

        // Export flushes the pending batch too, before the next 100 ms repaint.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        next.data = QByteArray::fromHex("BB");
        next.timestampMs++;
        emit context.hub()->canFrames(nullptr, {next}, false);
        QString error;
        QVERIFY2(monitor->saveCsv(dir.filePath("frames.csv"), &error), qPrintable(error));
        QFile file(dir.filePath("frames.csv"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray csv = file.readAll();
        QVERIFY(csv.startsWith(QByteArray::fromHex("EFBBBF")));
        QVERIFY(csv.contains("\"BB\""));
        QVERIFY(!csv.contains("\"32\"")); // oldest retained payload was evicted
        const QStringList lines = QString::fromUtf8(csv).split(QStringLiteral("\r\n"), Qt::SkipEmptyParts);
        QCOMPARE(lines.size(), 101);
        QVERIFY(!lines.first().contains(QStringLiteral("\"period_ms\"")));
        QVERIFY(!lines.first().contains(QStringLiteral("\"count\"")));
        for (int row = 0; row < 100; ++row) {
            const QString first = lines.at(row + 1).section(QLatin1Char(','), 0, 0);
            QCOMPARE(first, QLatin1Char('"') + view->model()->index(row, 0).data().toString() + QLatin1Char('"'));
        }
        QTRY_COMPARE(scroll->value(), scroll->maximum());
        follow->setChecked(false);
        maximum->setValue(3);
        QCOMPARE(view->model()->rowCount(), 3);
        QCOMPARE(view->model()->index(0, 6).data().toString(), QStringLiteral("95"));
        QCOMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("150"));
        mode->setCurrentIndex(0);
        QCOMPARE(view->model()->rowCount(), 1);
        QCOMPARE(view->model()->index(0, 8).data().toString(), QStringLiteral("3"));
        QCOMPARE(view->model()->index(0, 6).data().toString(), QStringLiteral("BB"));
        QCOMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("152"));
        QVERIFY(!follow->isEnabled());
        QVERIFY(!follow->isVisible());
        QVERIFY(!view->isColumnHidden(7));
        QVERIFY(!view->isColumnHidden(8));
        QVERIFY(view->isSortingEnabled());
        QVERIFY2(monitor->saveCsv(dir.filePath("summary.csv"), &error), qPrintable(error));
        QFile summary(dir.filePath("summary.csv"));
        QVERIFY(summary.open(QIODevice::ReadOnly));
        const auto summaryCsv = summary.readAll();
        QVERIFY(summaryCsv.contains("\"period_ms\",\"count\""));

        mode->setCurrentIndex(1);
        QCOMPARE(view->model()->rowCount(), 1);
        QCOMPARE(view->model()->index(0, 6).data().toString(), QStringLiteral("BB"));
        QCOMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("152"));
        QVERIFY(follow->isEnabled());
        QVERIFY(follow->isVisible());
        QVERIFY(!follow->isChecked()); // hiding it must keep the user's previous preference
        QVERIFY(view->isColumnHidden(7));
        QVERIFY(view->isColumnHidden(8));
        QVERIFY(!view->isSortingEnabled());

        emit context.hub()->canFrames(nullptr, {next}, false);
        QTRY_COMPARE(view->model()->rowCount(), 2);
        QCOMPARE(view->model()->index(1, 0).data().toString(), QStringLiteral("153"));

        // Exercise the actual Clear action, which resets the counter as well as the retained rows.
        emit view->customContextMenuRequested(QPoint(4, 4));
        auto *menu = monitor->findChild<QMenu *>();
        QVERIFY(menu && !menu->actions().isEmpty());
        menu->actions().first()->trigger();
        menu->hide();
        QCOMPARE(view->model()->rowCount(), 0);
        emit context.hub()->canFrames(nullptr, {next}, false);
        QTRY_COMPARE(view->model()->rowCount(), 1);
        QCOMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("1"));

        emit context.hub()->canLinkConnected(nullptr); // the first connection follows the same clear path
        QCOMPARE(view->model()->rowCount(), 0);
        emit context.hub()->canFrames(nullptr, {next}, false);
        QTRY_COMPARE(view->model()->rowCount(), 1);
        QCOMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("1"));
    }

    void canLogKeepsRowsInViewAfterEviction_data()
    {
        QTest::addColumn<bool>("manualUp");
        QTest::newRow("auto-scroll-off") << false;
        QTest::newRow("manual-scroll-up") << true;
    }

    void canLogKeepsRowsInViewAfterEviction()
    {
        QFETCH(bool, manualUp);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString capture = directory.filePath("capture");
        QVERIFY(QDir().mkpath(capture));
        RuntimeContext context;
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("CanMonitor", {{"displayMode", "滚动日志"},
            {"maxMessages", 40}, {"autoScroll", true}, {"autoSave", true}, {"autoSaveRows", 1000},
            {"autoSaveDirectory", capture}}));
        auto *monitor = dynamic_cast<CanMonitorWidget *>(widget.get());
        QVERIFY(monitor);
        monitor->resize(970, 340);
        monitor->attach(&context);
        monitor->show();
        auto *view = monitor->findChild<QTableView *>("canMessages");
        auto *filter = monitor->findChild<QLineEdit *>("canIdFilter");
        auto *follow = monitor->findChild<QCheckBox *>("canAutoScroll");
        auto *mode = monitor->findChild<FluentQt::ComboBox *>("canDisplayMode");
        auto *recorder = monitor->findChild<CanRecorder *>();
        QVERIFY(view && filter && follow && mode && recorder);
        QSignalSpy finished(recorder, &CanRecorder::finished);
        QAbstractItemModelTester tester(view->model(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        auto *scroll = view->verticalScrollBar();
        filter->setText(QStringLiteral("321"));
        int received = 0;
        const auto deliver = [&](int count) {
            QList<CanFrame> frames;
            for (int i = 0; i < count; ++i) {
                ++received;
                CanFrame frame;
                frame.id = received % 2 ? 0x321 : 0x322;
                frame.fd = received % 5 == 1;
                frame.data = QByteArray(frame.fd ? 32 : 8, char(received));
                frame.timestampMs = 1700000000000LL + received;
                frames.append(frame);
            }
            emit context.hub()->canFrames(nullptr, frames, false);
        };
        const auto sequenceAt = [view](int row) { return view->model()->index(row, 0).data().toInt(); };
        deliver(40);
        QTRY_COMPARE(view->model()->rowCount(), 20);
        QTRY_VERIFY(scroll->maximum() > 9);
        QTRY_COMPARE(scroll->value(), scroll->maximum());
        if (manualUp)
            scroll->setValue(9);
        else
            follow->setChecked(false);
        const int top = view->rowAt(0);
        QVERIFY(top >= 0);
        const int firstVisible = sequenceAt(top);
        const int topPosition = view->rowViewportPosition(top);

        // Advance through multiple complete rolling windows while keeping the view stationary.
        const QString exportPath = directory.filePath("live.csv");
        QString error;
        for (int batch = 0; batch < 3; ++batch) {
            deliver(40);
            QVERIFY2(monitor->saveCsv(exportPath, &error), qPrintable(error));
            QCoreApplication::processEvents();
            QCOMPARE(sequenceAt(view->rowAt(0)), firstVisible);
            QCOMPARE(view->rowViewportPosition(view->rowAt(0)), topPosition);
            QCOMPARE(view->model()->rowCount(), 20);
            QCOMPARE(sequenceAt(19), 39);
        }
        QFile exported(exportPath);
        QVERIFY(exported.open(QIODevice::ReadOnly));
        const auto lines = QString::fromUtf8(exported.readAll()).split(QStringLiteral("\r\n"), Qt::SkipEmptyParts);
        QCOMPARE(lines.size(), 21);
        QCOMPARE(lines.at(1).section(u',', 0, 0), QStringLiteral("\"121\""));
        QCOMPARE(lines.last().section(u',', 0, 0), QStringLiteral("\"159\""));
        QVERIFY(!lines.join(u'\n').contains(QStringLiteral("0x322")));
        exported.close();

        if (manualUp)
            scroll->setValue(scroll->maximum());
        else
            follow->setChecked(true);
        QTRY_COMPARE(sequenceAt(19), 159);
        QTRY_COMPARE(scroll->value(), scroll->maximum());

        follow->setChecked(false);
        scroll->setValue(scroll->minimum());
        deliver(40);
        QVERIFY2(monitor->saveCsv(exportPath, &error), qPrintable(error));
        QCOMPARE(sequenceAt(0), 121);
        filter->setText(QStringLiteral("322"));
        QCOMPARE(view->model()->rowCount(), 20);
        QCOMPARE(sequenceAt(0), 162);
        QCOMPARE(sequenceAt(19), 200);
        mode->setCurrentIndex(0);
        QCOMPARE(view->model()->rowCount(), 1);
        QCOMPARE(view->model()->index(0, 8).data().toInt(), 20);
        QCOMPARE(sequenceAt(0), 200);
        mode->setCurrentIndex(1);
        QVERIFY(!follow->isChecked());
        auto *clear = monitor->findChild<QToolButton *>("canClear");
        QVERIFY(clear);
        clear->click();
        QCOMPARE(view->model()->rowCount(), 0);
        deliver(2);
        QTRY_COMPARE(view->model()->rowCount(), 1);
        QCOMPARE(sequenceAt(0), 2);

        monitor->detach();
        QTRY_COMPARE(finished.size(), 1);
        const auto files = QDir(capture).entryList({"*.csv"}, QDir::Files);
        QCOMPARE(files.size(), 1);
        QFile recorded(QDir(capture).filePath(files.first()));
        QVERIFY(recorded.open(QIODevice::ReadOnly));
        QCOMPARE(recorded.readAll().count("\r\n"), received + 1); // all frames, independent of the view and filter
    }

    void canSummaryCapsIdsAndExportsFilteredFdAndRemoteFrames()
    {
        RuntimeContext context;
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("CanMonitor", {{"maxMessages", 3}}));
        auto *monitor = dynamic_cast<CanMonitorWidget *>(widget.get());
        QVERIFY(monitor);
        monitor->attach(&context);
        monitor->resize(960, 400);
        monitor->show();
        auto *view = monitor->findChild<QTableView *>("canMessages");
        auto *id = monitor->findChild<QLineEdit *>("canIdFilter");
        auto *type = monitor->findChild<FluentQt::ComboBox *>("canTypeFilter");
        QVERIFY(view && id && type);
        QAbstractItemModelTester tester(view->model(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        CanFrame frame;
        frame.id = 0x102;
        frame.data = QByteArray::fromHex("01");
        frame.timestampMs = 1700000000000LL;
        CanFrame old = frame;
        old.id = 0x100;
        CanFrame newer = frame;
        newer.data = QByteArray::fromHex("02");
        newer.timestampMs += 20;
        CanFrame fd = newer;
        fd.extended = true;
        fd.fd = fd.brs = true;
        fd.data.clear();
        for (int i = 0; i < 64; ++i) {
            fd.data.append(char(i));
        }
        CanFrame remote = newer;
        remote.id = 0x103;
        remote.rtr = true;
        remote.data = QByteArray(8, char(0));
        emit context.hub()->canFrames(nullptr, {frame, old, newer, fd}, false);
        emit context.hub()->canFrames(nullptr, {remote}, true);
        QTRY_COMPARE(view->model()->rowCount(), 3);
        QCOMPARE(view->model()->index(0, 2).data().toString(), QStringLiteral("0x102"));
        QCOMPARE(view->model()->index(0, 8).data().toString(), QStringLiteral("2"));
        QCOMPARE(view->model()->index(0, 7).data().toString(), QStringLiteral("20.0"));
        QCOMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("3"));
        type->setCurrentIndex(3);
        id->setText(QStringLiteral("00000102"));
        QCOMPARE(view->model()->rowCount(), 1);
        QTRY_VERIFY(view->rowHeight(0) > 2 * view->verticalHeader()->defaultSectionSize());
        QTemporaryDir dir;
        QString error;
        const auto readCsv = [&](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
        };
        QVERIFY2(monitor->saveCsv(dir.filePath("fd.csv"), &error), qPrintable(error));
        const QString csv = readCsv(dir.filePath("fd.csv"));
        QCOMPARE(csv.count(QStringLiteral("\r\n")), 2);
        QVERIFY(csv.contains(QStringLiteral("\"0x00000102\",\"RX\",\"FD BRS\",\"64\"")));
        QVERIFY(csv.contains(QString::fromLatin1(fd.data.toHex(' ').toUpper())));
        QVERIFY(!csv.contains(QLatin1String("0x103")));
        id->clear();
        type->setCurrentIndex(2);
        QCOMPARE(view->model()->rowCount(), 1);
        QVERIFY2(monitor->saveCsv(dir.filePath("remote.csv"), &error), qPrintable(error));
        QVERIFY(readCsv(dir.filePath("remote.csv")).contains(QStringLiteral("\"TX\",\"RTR\",\"8\",\"\"")));
        QVERIFY(!monitor->saveCsv(dir.filePath("missing/frames.csv"), &error));
        QVERIFY(!error.isEmpty());
    }

    void canMonitorFollowsLogWhenReturningToItsTab()
    {
        Project project;
        const QJsonObject monitorData{
            {"id", "messages"}, {"type", "CanMonitor"}, {"tabIndex", 1},
            {"geometry", QJsonObject{{"x", 8}, {"y", 40}, {"w", 720}, {"h", 260}}},
            {"properties", QJsonObject{{"displayMode", "滚动日志"}, {"autoScroll", true}}}};
        project.widgets = {QJsonObject{
            {"id", "pages"}, {"type", "TabWidget"},
            {"geometry", QJsonObject{{"x", 0}, {"y", 0}, {"w", 750}, {"h", 320}}},
            {"properties", QJsonObject{{"tabNames", "Controls\nCAN"}, {"currentTab", 1}}},
            {"children", QJsonArray{monitorData}}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        auto *tabs = surface.findChild<QTabWidget *>("hmiTabs");
        auto *view = surface.findChild<QTableView *>("canMessages");
        QVERIFY(tabs && view && view->isVisible());
        tabs->setCurrentIndex(0);
        QVERIFY(!view->isVisible());

        CanFrame classic;
        classic.id = 0x321;
        classic.data = QByteArray(8, '\0');
        CanFrame fd = classic;
        fd.fd = true;
        fd.data = QByteArray(64, '\1');
        QList<CanFrame> frames(64, classic);
        frames.append(fd);
        emit surface.context()->hub()->canFrames(nullptr, frames, false);
        QTRY_COMPARE(view->model()->rowCount(), int(frames.size()));
        QCOMPARE(view->verticalScrollBar()->value(), 0);

        QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, Qt::NoModifier, tabs->tabBar()->tabRect(1).center());
        QVERIFY(view->isVisible());
        QTRY_VERIFY(view->verticalScrollBar()->maximum() > 0);
        QTRY_COMPARE(view->verticalScrollBar()->value(), view->verticalScrollBar()->maximum());
        QTRY_VERIFY(view->rowHeight(int(frames.size()) - 1) > view->verticalHeader()->defaultSectionSize());
        QCOMPARE(view->model()->index(int(frames.size()) - 1, 0).data().toInt(), int(frames.size()));
    }

    void canSequenceSurvivesFilteringSortingAndSummaryUpdates()
    {
        RuntimeContext context;
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("CanMonitor", {{"showSignals", true}}));
        auto *monitor = dynamic_cast<CanMonitorWidget *>(widget.get());
        QVERIFY(monitor);
        monitor->attach(&context);
        auto *view = monitor->findChild<QTableView *>("canMessages");
        auto *filter = monitor->findChild<QLineEdit *>("canIdFilter");
        auto *mode = monitor->findChild<FluentQt::ComboBox *>("canDisplayMode");
        QVERIFY(view && filter && mode);
        QList<CanFrame> frames;
        for (int i = 0; i < 12; ++i) {
            CanFrame frame;
            frame.id = quint32(0x100 + i);
            frame.data = QByteArray(1, char(i));
            frame.timestampMs = 1700000000000LL + i;
            frames.append(frame);
        }
        emit context.hub()->canFrames(nullptr, frames, false);
        QTRY_COMPARE(view->model()->rowCount(), 12);
        filter->setText(QStringLiteral("102-10B"));
        QCOMPARE(view->model()->rowCount(), 10);
        view->sortByColumn(0, Qt::DescendingOrder);
        // Numeric sequence ordering: 12, 11, 10, 9, ... rather than lexical 9, 8, ... .
        for (int row = 0; row < 10; ++row) {
            QCOMPARE(view->model()->index(row, 0).data().toString(), QString::number(12 - row));
        }

        QTemporaryDir dir;
        QString error;
        const QString path = dir.filePath("sequence.csv");
        QVERIFY2(monitor->saveCsv(path, &error), qPrintable(error));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QStringList lines = QString::fromUtf8(file.readAll()).split(QStringLiteral("\r\n"), Qt::SkipEmptyParts);
        QCOMPARE(lines.size(), 11);
        QVERIFY(lines.first().endsWith(QStringLiteral("\"signals\",\"timestamp_ms\",\"connection_id\",\"channel\"")));
        for (int row = 0; row < 10; ++row) {
            const QStringList fields = lines.at(row + 1).split(QLatin1Char(','));
            QCOMPARE(fields.size(), 14); // includes both the optional signal column and the raw timestamp
            QCOMPARE(fields.first(), QStringLiteral("\"%1\"").arg(view->model()->index(row, 0).data().toString()));
            QCOMPARE(fields.at(2), QStringLiteral("\"%1\"").arg(view->model()->index(row, 2).data().toString()));
        }

        mode->setCurrentIndex(1); // switching to chronological log preserves each latest summary sequence
        QCOMPARE(view->model()->rowCount(), 10);
        QCOMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("3"));
        QCOMPARE(view->model()->index(9, 0).data().toString(), QStringLiteral("12"));
        emit context.hub()->canFrames(nullptr, {frames.at(3)}, false);
        QTRY_COMPARE(view->model()->rowCount(), 11);
        QCOMPARE(view->model()->index(10, 0).data().toString(), QStringLiteral("13"));
        mode->setCurrentIndex(0);
        QCOMPARE(view->model()->rowCount(), 10);
        QCOMPARE(view->model()->index(1, 2).data().toString(), QStringLiteral("0x103"));
        QCOMPARE(view->model()->index(1, 0).data().toString(), QStringLiteral("13"));
        QCOMPARE(view->model()->index(1, 8).data().toString(), QStringLiteral("2"));

        emit context.hub()->canFrames(nullptr, {frames.at(2)}, false);
        QTRY_COMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("14"));
        view->sortByColumn(0, Qt::DescendingOrder);
        QCOMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("14"));
        QCOMPARE(view->model()->index(1, 0).data().toString(), QStringLiteral("13"));
        QCOMPARE(view->model()->index(2, 0).data().toString(), QStringLiteral("12"));
    }

    void canCsvHasReadableMillisecondsAndRawTimestamp_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("summary") << QStringLiteral("按 ID 汇总");
        QTest::newRow("scrolling") << QStringLiteral("滚动日志");
    }

    void canCsvHasReadableMillisecondsAndRawTimestamp()
    {
        QFETCH(QString, mode);
        RuntimeContext context;
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("CanMonitor", {{"displayMode", mode}}));
        auto *monitor = dynamic_cast<CanMonitorWidget *>(widget.get());
        QVERIFY(monitor);
        monitor->attach(&context);
        const QDateTime beforeMidnight(QDate(2026, 11, 17), QTime(23, 59, 59, 999), QTimeZone::systemTimeZone());
        QList<CanFrame> frames;
        for (int i = 0; i < 2; ++i) {
            CanFrame frame;
            frame.id = quint32(0x18FF0A01 + i);
            frame.extended = true;
            frame.timestampMs = beforeMidnight.toMSecsSinceEpoch() + i * 2;
            frame.data = QByteArray::fromHex("1122334400000500");
            frames.append(frame);
        }
        emit context.hub()->canFrames(nullptr, frames, false);
        QTemporaryDir dir;
        const QString path = dir.filePath("can-time.csv");
        QString error;
        QVERIFY2(monitor->saveCsv(path, &error), qPrintable(error));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY(bytes.startsWith(QByteArray::fromHex("EFBBBF") + "\"sequence\",\"time\",\"id\","));
        const QStringList lines = QString::fromUtf8(bytes).split(QStringLiteral("\r\n"), Qt::SkipEmptyParts);
        QCOMPARE(lines.size(), 3);
        QVERIFY(lines.first().contains(QStringLiteral("\"timestamp_ms\"")));
        for (int i = 0; i < 2; ++i) {
            const QStringList fields = lines.at(i + 1).split(QLatin1Char(','));
            QCOMPARE(fields.size(), mode == QStringLiteral("滚动日志") ? 11 : 13);
            QCOMPARE(fields.first(), QStringLiteral("\"%1\"").arg(i + 1));
            const QString time = fields.at(1).mid(1, fields.at(1).size() - 2);
            const auto rawField = fields.at(fields.size() - 3);
            const QString raw = rawField.mid(1, rawField.size() - 2);
            QVERIFY(QRegularExpression(QStringLiteral("\\.\\d{3}(?:Z|[+-]\\d{2}:\\d{2})$")).match(time).hasMatch());
            QVERIFY(time.startsWith(i == 0 ? QStringLiteral("2026-11-17T23:59:59.999")
                                          : QStringLiteral("2026-11-18T00:00:00.001")));
            const QDateTime parsed = QDateTime::fromString(time, Qt::ISODateWithMs);
            QVERIFY(parsed.isValid());
            QCOMPARE(parsed.toMSecsSinceEpoch(), frames.at(i).timestampMs);
            QCOMPARE(raw, QString::number(frames.at(i).timestampMs));
        }
    }

    void zlgTimingFieldsFollowModelAndCustomValue()
    {
        std::unique_ptr<HmiWidget> widget(createHmiWidget(
            "CanConfigCard", {{"defaultAdapter", "ZLG"}, {"zlgModel", "USBCAN-II"}, {"zlgCustomTiming", "00,1C"}}));
        auto *card = dynamic_cast<CanConfigCardWidget *>(widget.get());
        QVERIFY(card);
        card->show();
        auto *adapter = card->findChild<FluentQt::ComboBox *>("canAdapter");
        auto *model = card->findChild<FluentQt::ComboBox *>("canZlgModel");
        auto *rate = card->findChild<FluentQt::ComboBox *>("canBitrate");
        auto *sample = card->findChild<FluentQt::ComboBox *>("canSamplePoint");
        auto *dataRate = card->findChild<FluentQt::ComboBox *>("canDataBitrate");
        auto *dataSample = card->findChild<FluentQt::ComboBox *>("canDataSamplePoint");
        auto *custom = card->findChild<FluentQt::LineEdit *>("canCustomTiming");
        auto *hint = card->findChild<QLabel *>("canTimingHint");
        auto *fd = card->findChild<QCheckBox *>("canFd");
        QVERIFY(adapter && model && rate && sample && dataRate && dataSample && custom && hint && fd);
        QVERIFY(custom->isVisible());
        QCOMPARE(custom->text(), QStringLiteral("00,1C"));
        QVERIFY(!sample->isVisible());
        QVERIFY(!rate->isVisible());
        QVERIFY(!fd->isVisible());
        QVERIFY(hint->text().contains(QStringLiteral("87.5%")));
        custom->clear();
        QVERIFY(sample->isVisible());
        QVERIFY(rate->isVisible());
        sample->setCurrentText(QStringLiteral("75%"));
        QVERIFY(hint->text().contains(QStringLiteral("75%")));
        QVERIFY(hint->text().contains(QStringLiteral("00,3A")));
        custom->setText(QStringLiteral("65,13,2,1"));
        QVERIFY(custom->isError());
        QCOMPARE(hint->text(), QStringLiteral("位时序无效"));
        QVERIFY(custom->toolTip().contains(QStringLiteral("BRP")));

        model->setCurrentText(QStringLiteral("USBCANFD-200U"));
        fd->setChecked(true);
        custom->setText(QStringLiteral("1Mbps(75%),5Mbps(75%),(60,0080040D,00800001)"));
        QVERIFY(!custom->isError());
        QVERIFY(!rate->isVisible());
        QVERIFY(!sample->isVisible());
        QVERIFY(!dataRate->isVisible());
        QVERIFY(!dataSample->isVisible());
        QVERIFY(hint->text().contains(QStringLiteral("5Mbps(75%)")));
        QVERIFY(custom->toolTip().isEmpty());
        custom->clear();
        QVERIFY(rate->isVisible());
        QVERIFY(dataRate->isVisible());
        QVERIFY(!sample->isVisible());
        QVERIFY(!dataSample->isVisible());

        model->setCurrentText(QStringLiteral("USBCAN-4E-U"));
        QVERIFY(!fd->isVisible());
        QVERIFY(!dataRate->isVisible());
        QVERIFY(fd->isChecked()); // The remembered FD configuration is inactive on a classic model.
        custom->setText(QStringLiteral("200000"));
        QVERIFY(!custom->isError());
        QVERIFY(hint->text().contains(QStringLiteral("200k")));
        QVERIFY(!sample->isVisible());
        adapter->setCurrentText(QStringLiteral("slcan"));
        QVERIFY(!custom->isVisible());
        QVERIFY(!hint->isVisible());
        adapter->setCurrentText(QStringLiteral("ZLG"));
        QVERIFY(custom->isVisible());
        QCOMPARE(custom->text(), QStringLiteral("200000"));
        QVERIFY(hint->isVisible());
        custom->clear();
        model->setCurrentText(QStringLiteral("USBCANFD-200U"));
        QVERIFY(fd->isVisible() && fd->isChecked());
        QVERIFY(dataRate->isVisible());
    }

    void canPropertyHelpCopiesExamplesWithoutChangingTheProject()
    {
        DesignScene scene;
        QString error;
        QVERIFY2(scene.loadWidgets({QJsonObject{{"id", "can"}, {"type", "CanConfigCard"}},
                                    QJsonObject{{"id", "red"},
                                                {"type", "ToggleSwitch"},
                                                {"properties", QJsonObject{{"commandMode", "CAN"},
                                                                           {"canId", "HMI"},
                                                                           {"commandTemplate", "B4b4={value}"}}}}},
                                   &error),
                 qPrintable(error));
        PropertyEditor editor;
        editor.setScene(&scene);
        editor.resize(400, 720);
        editor.showItem(scene.findItem(QStringLiteral("can")));
        editor.show();
        const auto original = scene.widgetsJson();
        QSignalSpy changed(&editor, &PropertyEditor::modified);
        const QString clipboard = QGuiApplication::clipboard()->text();
        const auto restoreClipboard = qScopeGuard([clipboard]() { QGuiApplication::clipboard()->setText(clipboard); });
        auto *help = editor.findChild<QToolButton *>(QStringLiteral("propertyHelp_canTxInitialState"));
        QVERIFY(help && !help->isHidden());
        editor.ensureWidgetVisible(help);
        QTest::mouseClick(help, Qt::LeftButton);
        QPointer<QDialog> dialog = editor.findChild<QDialog *>(QStringLiteral("fieldHelpDialog"));
        QTRY_VERIFY(dialog && dialog->isVisible());
        QVERIFY(!dialog->isWindow()); // help stays in the host, including on native macOS
        auto *example = dialog->findChild<QPlainTextEdit *>(QStringLiteral("fieldHelpExample0"));
        QVERIFY(example && example->isReadOnly());
        QCOMPARE(example->toPlainText(), QStringLiteral("HMI=IO"));
        auto *copy = dialog->findChild<QPushButton *>(QStringLiteral("fieldHelpCopy0"));
        QVERIFY(copy);
        QTest::mouseClick(copy, Qt::LeftButton);
        QCOMPARE(QGuiApplication::clipboard()->text(), example->toPlainText());
        editor.resize(400, 360); // the overlay follows its host; long help keeps scrolling
        auto *scroll = dialog->findChild<QScrollArea *>(QStringLiteral("fieldHelpScroll"));
        QVERIFY(scroll);
        QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
        auto *close = dialog->findChild<QPushButton *>(QStringLiteral("fieldHelpClose"));
        QVERIFY(close && close->isVisible());
        QTest::mouseClick(close, Qt::LeftButton);
        QTRY_VERIFY(dialog.isNull());
        editor.showItem(scene.findItem(QStringLiteral("red")));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        help = editor.findChild<QToolButton *>(QStringLiteral("propertyHelp_commandTemplate"));
        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("发送模式")));
        QVERIFY(help && mode);
        QVERIFY(!help->isHidden());
        editor.ensureWidgetVisible(help);
        QTest::mouseClick(help, Qt::LeftButton);
        dialog = editor.findChild<QDialog *>(QStringLiteral("fieldHelpDialog"));
        QVERIFY(dialog);
        QCOMPARE(dialog->findChild<QPlainTextEdit *>(QStringLiteral("fieldHelpExample0"))->toPlainText(),
                 QStringLiteral("B4b4={value}"));

        QTest::keyClick(dialog, Qt::Key_Escape);
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(scene.widgetsJson(), original);
        QCOMPARE(changed.count(), 0);
        mode->setCurrentText(QStringLiteral("文本"));
        QVERIFY(help->isHidden());
        mode->setCurrentText(QStringLiteral("CAN"));
        QVERIFY(!help->isHidden());
    }

    void newFeatureFieldHelpUsesLocalizedExamples_data()
    {
        QTest::addColumn<bool>("english");
        QTest::newRow("Chinese") << false;
        QTest::newRow("English") << true;
    }

    void newFeatureFieldHelpUsesLocalizedExamples()
    {
        QFETCH(bool, english);
        TableTranslator translator;
        if (english) {
            QVERIFY(translator.loadTable(QString::fromLatin1(kEnglishTable)));
            QVERIFY(qApp->installTranslator(&translator));
        }
        const auto removeTranslator = qScopeGuard([&] {
            if (english)
                qApp->removeTranslator(&translator);
        });
        const auto checkHelp = [english](QWidget &host, const QString &id, const QString &title,
                                         const QString &detail, const QString &example = QString()) {
            auto *help = host.findChild<QToolButton *>(id);
            QVERIFY2(help, qPrintable(id));
            QTRY_VERIFY(help->isVisible());
            if (auto *editor = qobject_cast<PropertyEditor *>(&host))
                editor->ensureWidgetVisible(help);
            QTest::mouseClick(help, Qt::LeftButton);
            QPointer<QDialog> dialog = host.findChild<QDialog *>(QStringLiteral("fieldHelpDialog"));
            QTRY_VERIFY(dialog && dialog->isVisible());
            QCOMPARE(dialog->windowTitle(), (english ? QStringLiteral("Help: ") : QStringLiteral("帮助：")) + title);
            QVERIFY(labelShown(dialog, detail));
            if (!example.isEmpty()) {
                auto *code = dialog->findChild<QPlainTextEdit *>(QStringLiteral("fieldHelpExample0"));
                QVERIFY(code && code->isReadOnly());
                QCOMPARE(code->toPlainText(), example);
            }
            auto *close = dialog->findChild<QPushButton *>(QStringLiteral("fieldHelpClose"));
            QVERIFY(close && close->isVisible());
            QTest::mouseClick(close, Qt::LeftButton);
            QTRY_VERIFY(dialog.isNull());
        };
        const auto limitsTitle = english ? QStringLiteral("Numeric input and limits") : QStringLiteral("数值输入与范围");
        const auto limitsDetail = english ? QStringLiteral("Limit a card number") : QStringLiteral("限制卡号范围");
        const auto hexTitle = english ? QStringLiteral("HEX send conversions") : QStringLiteral("HEX 发送换算");
        const auto hexDetail = english ? QStringLiteral("Read an input field from a button") : QStringLiteral("按钮读取输入框");
        const auto canTitle = english ? QStringLiteral("CAN monitor modes") : QStringLiteral("报文监视模式");
        const auto canDetail = english ? QStringLiteral("Stop following to review earlier frames")
                                       : QStringLiteral("关闭跟随查看旧报文");
        const auto expression = QStringLiteral("round(value * 10)");

        CanvasItem input("LineEdit", {{"inputType", "integer"}, {"inputOnly", false},
            {"commandMode", "HEX"}, {"dataType", "uint16"}}, "input");
        PropertyEditor editor;
        editor.resize(510, 720);
        editor.showItem(&input);
        editor.show();
        const auto inputBefore = input.toJson();
        checkHelp(editor, QStringLiteral("propertyHelp_inputType"), limitsTitle, limitsDetail, QStringLiteral("255"));
        checkHelp(editor, QStringLiteral("propertyHelp_outOfRange"), limitsTitle, limitsDetail, QStringLiteral("255"));
        checkHelp(editor, QStringLiteral("propertyHelp_sendValueExpression"), hexTitle, hexDetail, expression);
        QCOMPARE(input.toJson(), inputBefore);
        CanvasItem can("CanMonitor", {{"displayMode", "滚动日志"}}, "monitor");
        editor.showItem(&can);
        checkHelp(editor, QStringLiteral("propertyHelp_autoScroll"), canTitle, canDetail);
        editor.hide();

        Project project;
        project.widgets = {tcpCard("reader", 0, {{"defaultParser", "modbus_tcp"}})};
        project.logic = {{"points", QJsonArray{parameter("ReadEnabled", false), parameter("PollInterval", 100)}}};
        CanvasItem display("NumericDisplay", {}, "display");
        display.setBinding({{"parseMode", ParseMode::Modbus}, {"sourceCardId", "reader"}, {"mbRegIndex", 16}});
        PropertyEditor bindingEditor;
        bindingEditor.resize(510, 720);
        bindingEditor.setProject(&project);
        bindingEditor.showBinding(&display);
        bindingEditor.show();
        const auto displayBefore = display.toJson();
        const auto pollingTitle = english ? QStringLiteral("Control Modbus polling with parameters")
                                          : QStringLiteral("按参数控制 Modbus 轮询");
        const auto pollingDetail = english ? QStringLiteral("Select the polling parameters")
                                           : QStringLiteral("选择轮询参数");
        checkHelp(bindingEditor, QStringLiteral("propertyHelp_binding.mbPollEnableParameter"), pollingTitle, pollingDetail);
        checkHelp(bindingEditor, QStringLiteral("propertyHelp_binding.mbPollPeriodParameter"), pollingTitle, pollingDetail);
        QCOMPARE(display.toJson(), displayBefore);
        bindingEditor.hide();

        CommandInputsEditor inputs({{"commandMode", "HEX"}}, {}, CommandEncoder::hexDataTypes(), {}, false, nullptr);
        inputs.resize(560, 380);
        inputs.show();
        checkHelp(inputs, QStringLiteral("commandInputConversionHelp"), hexTitle, hexDetail, expression);
        inputs.hide();
        FrameFieldInputsEditor fields({}, {}, false, true, nullptr);
        fields.resize(720, 380);
        fields.show();
        checkHelp(fields, QStringLiteral("frameFieldConversionHelp"), hexTitle, hexDetail, expression);
        fields.hide();

        const auto monitor = std::unique_ptr<HmiWidget>(createHmiWidget(
            "CanMonitor", {{"displayMode", "滚动日志"}}));
        monitor->resize(720, 480);
        monitor->show();
        checkHelp(*monitor, QStringLiteral("canMonitorHelp"), canTitle, canDetail);
    }

    void bundledHelpOpensAndNavigatesWithoutNetwork()
    {
        for (const auto &widget : WidgetRegistry::instance().all()) {
            for (const auto &prop : widget.properties) {
                if (!prop.helpKey.isEmpty())
                    QVERIFY2(fieldHelpTopic(prop.helpKey).has_value(), qPrintable(prop.helpKey));
            }
        }

        for (const auto locale : {"zh", "en"}) {
            QFile file(QStringLiteral(":/fluenthmi/help/guide.%1.md").arg(QLatin1String(locale)));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QVERIFY(file.readAll().contains("39172"));
            QFile expressions(QStringLiteral(":/fluenthmi/help/conversion-expressions.%1.md").arg(QLatin1String(locale)));
            QVERIFY(expressions.open(QIODevice::ReadOnly));
            QVERIFY(expressions.readAll().contains("round(value, 2)"));
        }

        QWidget host;
        host.resize(950, 800);
        host.show();
        QPointer<QDialog> help = showUserGuide(&host);
        QVERIFY(help);
        QCOMPARE(showUserGuide(&host), help.data());
        auto *book = help->findChild<QTextBrowser *>(QStringLiteral("userGuideDocument"));
        auto *tree = help->findChild<QTreeWidget *>(QStringLiteral("userGuideTopics"));
        QVERIFY(book && tree && tree->currentItem());
        QVERIFY(tree->topLevelItemCount() >= 2);
        QVERIFY(tree->isVisible() && book->isVisible());
        QVERIFY(tree->geometry().right() < book->geometry().left());
        QVERIFY(!book->openLinks());
        const bool english = language() == kLanguageEnglish;
        const auto visit = [book](const QUrl &section) {
            return QMetaObject::invokeMethod(book, "anchorClicked", Qt::DirectConnection, Q_ARG(QUrl, section));
        };
        QUrl firstRun;
        firstRun.setFragment(english ? QStringLiteral("first-run") : QStringLiteral("第一次运行"));
        QVERIFY(visit(firstRun));
        QCOMPARE(tree->currentItem()->text(0), english ? QStringLiteral("First run") : QStringLiteral("第一次运行"));
        QVERIFY(book->toPlainText().contains(QStringLiteral("39172")));

        QVERIFY(visit(QUrl(english ? QStringLiteral("help/conversion-expressions.en.md")
                                   : QStringLiteral("help/conversion-expressions.zh.md"))));
        QCOMPARE(tree->currentItem()->text(0), english ? QStringLiteral("Conversion expressions")
                                                        : QStringLiteral("转换表达式"));
        QVERIFY(tree->currentItem()->childCount() >= 5);
        QUrl decimals;
        decimals.setFragment(english ? QStringLiteral("set-decimal-places") : QStringLiteral("固定小数位数"));
        QVERIFY(visit(decimals));
        QCOMPARE(tree->currentItem()->text(0), english ? QStringLiteral("Set decimal places")
                                                        : QStringLiteral("固定小数位数"));
        QVERIFY(book->toPlainText().contains(QStringLiteral("12.30")));
        QVERIFY(book->toPlainText().contains(QStringLiteral("round(value, 2)")));
        QVERIFY(!book->toPlainText().contains(QStringLiteral("39172")));
        QVERIFY(tree->visualItemRect(tree->currentItem()).isValid());

        const QUrl otherLanguage(english ? QStringLiteral("../guide.zh.md") : QStringLiteral("../guide.en.md"));
        QVERIFY(visit(otherLanguage));
        QVERIFY(book->document()->baseUrl().path().endsWith(english ? u"/guide.zh.md" : u"/guide.en.md"));
        QVERIFY(book->toPlainText().contains(english ? QStringLiteral("FluentHMI Studio 使用手册")
                                                     : QStringLiteral("FluentHMI Studio user guide")));
        help->reject();
        QTRY_VERIFY(help.isNull());
    }

    void canRuntimeHelpIsTranslatedAndKeepsTimingUnchanged()
    {
        TableTranslator translator;
        QVERIFY(translator.loadTable(QString::fromLatin1(kEnglishTable)));
        QVERIFY(qApp->installTranslator(&translator));
        const auto removeTranslator = qScopeGuard([&]() { qApp->removeTranslator(&translator); });
        std::unique_ptr<HmiWidget> card(createHmiWidget(
            "CanConfigCard", {{"defaultAdapter", "ZLG"}, {"zlgModel", "USBCAN-II"}, {"zlgCustomTiming", "00,1C"}}));
        card->show();
        auto *help = card->findChild<QToolButton *>(QStringLiteral("canTimingHelp"));
        auto *custom = card->findChild<QLineEdit *>(QStringLiteral("canCustomTiming"));
        QVERIFY(help && custom && help->isVisible());
        QTest::mouseClick(help, Qt::LeftButton);
        QPointer<QDialog> dialog = card->findChild<QDialog *>(QStringLiteral("fieldHelpDialog"));
        QVERIFY(dialog);
        QCOMPARE(dialog->windowTitle(), QStringLiteral("Help: Sample point and custom bit timing"));
        QCOMPARE(dialog->findChild<QPlainTextEdit *>(QStringLiteral("fieldHelpExample0"))->toPlainText(),
                 QStringLiteral("00,1C"));
        QTest::keyClick(dialog, Qt::Key_Escape);
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(custom->text(), QStringLiteral("00,1C"));
        QVERIFY(labelShown(card.get(), QStringLiteral("Not connected")));
    }

    void zlgCalculatorAppliesSelectedTimingWithoutConnecting()
    {
        std::unique_ptr<HmiWidget> widget(createHmiWidget(
            "CanConfigCard", {{"defaultAdapter", "ZLG"}, {"zlgModel", "USBCAN-II"}, {"zlgSamplePoint", "87.5%"}}));
        auto *card = dynamic_cast<CanConfigCardWidget *>(widget.get());
        QVERIFY(card);
        card->resize(380, 340);
        card->show();
        auto *calculate = card->findChild<QPushButton *>("canTimingCalculatorButton");
        auto *custom = card->findChild<QLineEdit *>("canCustomTiming");
        auto *model = card->findChild<FluentQt::ComboBox *>("canZlgModel");
        QVERIFY(calculate && custom && model);
        QVERIFY(calculate->isEnabled());
        const auto openCalculator = [&]() -> CanTimingDialog * {
            calculate->click();
            for (auto *dialog : card->findChildren<CanTimingDialog *>()) {
                if (dialog->isVisible()) {
                    return dialog;
                }
            }
            return nullptr;
        };
        auto *dialog = openCalculator();
        QVERIFY(dialog);
        auto *table = dialog->findChild<QTableWidget *>("timingCalculatorResults");
        auto *sample = dialog->findChild<QDoubleSpinBox *>("timingCalculatorSample");
        auto *apply = dialog->findChild<QPushButton *>("timingCalculatorApply");
        QVERIFY(table && sample && apply);
        QVERIFY(dialog->widget()->rect().contains(
            QRect(apply->mapTo(dialog->widget(), QPoint()), apply->size())));
        QCOMPARE(table->item(0, 7)->text(), QStringLiteral("00,1C"));
        QCOMPARE(dialog->selectedTiming(), QStringLiteral("00,1C"));
        sample->setValue(75);
        QCOMPARE(dialog->selectedTiming(), QStringLiteral("00,3A"));
        apply->click();
        QTRY_COMPARE(custom->text(), QStringLiteral("00,3A"));
        QVERIFY(labelShown(card, QStringLiteral("未连接")));

        dialog = openCalculator();
        QVERIFY(dialog);
        auto *rate = dialog->findChild<QLineEdit *>("timingCalculatorRate");
        apply = dialog->findChild<QPushButton *>("timingCalculatorApply");
        QVERIFY(rate && apply);
        rate->setText(QStringLiteral("nan"));
        QVERIFY(dialog->selectedTiming().isEmpty());
        QVERIFY(!apply->isEnabled());
        QPointer<CanTimingDialog> closing = dialog;
        dialog->reject();
        QTRY_VERIFY(closing.isNull());
        QCOMPARE(custom->text(), QStringLiteral("00,3A"));

        custom->setText(QStringLiteral("00,9C"));
        dialog = openCalculator();
        QVERIFY(dialog);
        auto *triple = dialog->findChild<QCheckBox *>("timingCalculatorTriple");
        QVERIFY(triple && triple->isChecked());
        QCOMPARE(dialog->selectedTiming(), QStringLiteral("00,9C"));
        closing = dialog;
        dialog->accept();
        QTRY_VERIFY(closing.isNull());
        QCOMPARE(custom->text(), QStringLiteral("00,9C"));
        model->setCurrentText(QStringLiteral("USBCANFD-200U"));
        QVERIFY(!calculate->isEnabled());
    }

    void copiedS7GroupRetargetsConnections()
    {
        const QJsonObject bit{{"address", "DB1.DBX0.1"}, {"dataType", "BOOL"}};
        const QJsonArray group{
            QJsonObject{{"type", "S7ConfigCard"}, {"id", "plc"}},
            QJsonObject{{"type", "ToggleSwitch"}, {"id", "switch"},
                        {"binding", QJsonObject{{"parseMode", "S7"}, {"sourceCardId", "plc"}, {"s7", bit}}},
                        {"properties", QJsonObject{{"commandMode", "S7"}, {"commandTargetId", "plc"}, {"s7Command", bit}}}},
            QJsonObject{{"type", "RealtimeChart"}, {"id", "trend"},
                        {"properties", QJsonObject{{"_curve_0_parseMode", "S7"}, {"_curve_0_sourceCardId", "plc"}, {"_curve_0_s7", bit}}}},
            QJsonObject{{"type", "DigitalTimingChart"}, {"id", "timing"},
                        {"properties", QJsonObject{{"timingSource", "逐路绑定"}, {"curveCount", 32},
                                                  {"_curve_31_parseMode", "S7"}, {"_curve_31_sourceCardId", "plc"}, {"_curve_31_s7", bit}}}}};
        DesignScene scene;
        QString error;
        QVERIFY2(scene.loadWidgets(group, &error), qPrintable(error));
        const auto copied = scene.paste(group, nullptr, 1);
        QCOMPARE(copied.size(), 4);
        const QString newPlc = copied.at(0)->widgetId();
        QVERIFY(newPlc != QLatin1String("plc"));
        QCOMPARE(copied.at(1)->binding().value("sourceCardId").toString(), newPlc);
        QCOMPARE(copied.at(1)->propertyValue("commandTargetId").toString(), newPlc);
        QCOMPARE(copied.at(2)->propertyValue("_curve_0_sourceCardId").toString(), newPlc);
        QCOMPARE(copied.at(3)->propertyValue("_curve_31_sourceCardId").toString(), newPlc);
        const auto controlOnly = scene.paste({group.at(1)}, nullptr, 1);
        QCOMPARE(controlOnly.size(), 1);
        QCOMPARE(controlOnly.first()->propertyValue("commandTargetId").toString(), QStringLiteral("plc"));
        QVERIFY(scene.renameItem(scene.findItem("plc"), "renamed", &error));
        QCOMPARE(scene.findItem("switch")->binding().value("sourceCardId").toString(), QStringLiteral("renamed"));
        QCOMPARE(controlOnly.first()->propertyValue("commandTargetId").toString(), QStringLiteral("renamed"));
        QCOMPARE(scene.findItem("timing")->propertyValue("_curve_31_sourceCardId").toString(), QStringLiteral("renamed"));
        QCOMPARE(copied.at(1)->propertyValue("commandTargetId").toString(), newPlc);
    }

    void chartExpressionPanelStoresCurrentCurve()
    {
        DesignScene scene;
        QString error;
        QVERIFY2(scene.loadWidgets(
                     QJsonArray{QJsonObject{{"id", "trend"},
                                            {"type", "RealtimeChart"},
                                            {"properties", QJsonObject{{"curveCount", 2},
                                                                       {"_curve_0_expression", "value + 1"},
                                                                       {"_curve_1_parseMode", ParseMode::CanSignal},
                                                                       {"_curve_1_canId", "invalid"},
                                                                       {"_curve_1_expression", "value * 3"}}}}},
                     &error),
                 qPrintable(error));
        auto *item = scene.findItem("trend");
        QVERIFY(item);
        PropertyEditor editor;
        editor.setScene(&scene);
        editor.showItem(item);
        editor.show();
        auto *expression = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("转换表达式")));
        QVERIFY(expression);
        QCOMPARE(expression->text(), QStringLiteral("value + 1"));
        expression->setText("value + 2");
        QCOMPARE(item->properties().value("_curve_0_expression").toString(), QStringLiteral("value + 2"));
        auto *current = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("当前编辑曲线")));
        QVERIFY(current);
        QCOMPARE(current->count(), 2);
        current->setCurrentIndex(1);
        QApplication::processEvents();
        expression = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("转换表达式")));
        QVERIFY(expression);
        QCOMPARE(expression->text(), QStringLiteral("value * 3"));
        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("解析模式")));
        QVERIFY(mode);
        QCOMPARE(mode->currentData().toString(), ParseMode::CanSignal);
        for (int index = 0; index < mode->count(); ++index) {
            mode->setCurrentIndex(index);
            QCOMPARE(expression->isHidden(), mode->currentData().toString() == ParseMode::None);
        }
        mode->setCurrentIndex(mode->findData(ParseMode::KeyValue));
        expression->setText("value * 4");
        const QJsonObject saved = scene.widgetsJson().first().toObject().value("properties").toObject();
        QCOMPARE(saved.value("_curve_0_expression").toString(), QStringLiteral("value + 2"));
        QCOMPARE(saved.value("_curve_1_expression").toString(), QStringLiteral("value * 4"));
        DesignScene reloaded;
        QVERIFY2(reloaded.loadWidgets(scene.widgetsJson(), &error), qPrintable(error));
        QCOMPARE(reloaded.findItem("trend")->properties().value("_curve_1_expression"),
                 saved.value("_curve_1_expression"));
    }

    void chartConstantExpressionSkipsInvalidSources()
    {
        RuntimeContext context;
        context.setActive(true);
        const QJsonObject props{{"curveCount", 2},
                                {"_curve_0_name", "parsed"},
                                {"_curve_0_key", "temperature"},
                                {"_curve_0_expression", "42"},
                                {"_curve_1_name", "raw"},
                                {"_curve_1_parseMode", ParseMode::HexBytes},
                                {"_curve_1_dataType", "float32"},
                                {"_curve_1_expression", "42"}};
        std::unique_ptr<HmiWidget> widget(createHmiWidget("RealtimeChart", props));
        auto *chart = dynamic_cast<RealtimeChartWidget *>(widget.get());
        QVERIFY(chart);
        chart->attach(&context);
        emit context.hub()->messageReceived({});
        for (const QString &value : {QStringLiteral("bad"), QStringLiteral("nan"), QStringLiteral("inf")}) {
            emit context.hub()->messageReceived({{"temperature", value}});
        }
        emit context.hub()->rawReceived(QByteArray::fromHex("7f800000")); // infinity
        emit context.hub()->rawReceived(QByteArray::fromHex("7fc00000")); // NaN
        emit context.hub()->messageReceived({{"temperature", QStringLiteral("12.5")}});
        emit context.hub()->rawReceived(QByteArray::fromHex("41480000")); // 12.5
        QTemporaryDir dir;
        const QString path = dir.filePath("history.json");
        chart->saveHistory(path);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject recorded = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(recorded.value("parsed").toArray(), QJsonArray{42.0});
        QCOMPARE(recorded.value("raw").toArray(), QJsonArray{42.0});
    }

    void chartTransformsBeforeRecording()
    {
        RuntimeContext context;
        context.setActive(true);
        const QJsonObject props{{"curveCount", 3},
                                {"_curve_0_name", "parsed"},
                                {"_curve_0_key", "temperature"},
                                {"_curve_0_expression", "value * 2 + 1"},
                                {"_curve_1_name", "raw"},
                                {"_curve_1_parseMode", ParseMode::HexBytes},
                                {"_curve_1_dataType", "uint16"},
                                {"_curve_1_expression", "value * 2 + 1"},
                                {"_curve_2_name", "can"},
                                {"_curve_2_parseMode", ParseMode::CanSignal},
                                {"_curve_2_canId", "0x123"},
                                {"_curve_2_canFactor", 2},
                                {"_curve_2_canOffset", 3},
                                {"_curve_2_expression", "value * 2 + 1"}};
        std::unique_ptr<HmiWidget> widget(createHmiWidget("RealtimeChart", props));
        auto *chart = dynamic_cast<RealtimeChartWidget *>(widget.get());
        QVERIFY(chart);
        chart->attach(&context);
        emit context.hub()->messageReceived({{"temperature", 10LL}});
        emit context.hub()->rawReceived(QByteArray::fromHex("000a"));
        CanFrame frame;
        frame.id = 0x123;
        frame.data = QByteArray::fromHex("0a");
        emit context.hub()->canFrames(nullptr, {frame}, false);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("history.json");
        chart->saveHistory(path);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject recorded = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(recorded.value("parsed").toArray(), QJsonArray{21.0});
        QCOMPARE(recorded.value("raw").toArray(), QJsonArray{21.0});
        QCOMPARE(recorded.value("can").toArray(), QJsonArray{47.0});
    }

    void sharedBitProfilesEditSaveAndRuntimeState()
    {
        Project project;
        project.appName = "signals";
        project.bitProfiles = {
            {"machine",
             QJsonObject{{"width", 8}, {"bits", QJsonArray{QJsonObject{{"name", "READY"}, {"color", "#228866"}}}}}}};
        const auto device = [](const char *id, const char *type, const char *key) {
            return QJsonObject{{"id", id},
                               {"type", type},
                               {"properties", QJsonObject{{"bitProfile", "machine"}}},
                               {"binding", QJsonObject{{"key", key}}}};
        };
        project.widgets = {device("word", "StatusWordPanel", "word"), device("timing", "DigitalTimingChart", "word"),
                           device("encoder", "RotaryEncoder", "encoder"), device("cells", "BmsCellMatrix", "cells"),
                           device("supply", "DcPowerSupply", "supply")};
        QTemporaryDir dir;
        QString error;
        const QString path = dir.filePath("signals.uidp");
        QVERIFY2(project.save(path, &error), qPrintable(error));
        DesignerPage page;
        page.show();
        QVERIFY(page.openProject(path));
        auto *scene = page.findChild<DesignScene *>();
        QVERIFY(scene);
        scene->selectIds({"word"});
        QApplication::processEvents();
        auto *width = qobject_cast<FluentQt::ComboBox *>(fieldFor(&page, QStringLiteral("位宽")));
        QVERIFY(width);
        width->setCurrentText("16");
        QApplication::processEvents();
        auto *word = dynamic_cast<IndustrialWidget *>(scene->findItem("word")->widget());
        auto *timing = dynamic_cast<DigitalTimingChartWidget *>(scene->findItem("timing")->widget());
        QVERIFY(word && timing);
        QCOMPARE(word->bitProfile().value("width").toInt(), 16);
        QCOMPARE(timing->bitProfile().value("width").toInt(), 16);
        auto *row = fieldFor(&page, "B0");
        QVERIFY(row);
        auto edits = row->findChildren<QLineEdit *>();
        QCOMPARE(edits.size(), 2);
        edits.at(0)->setText("READY16 <&>{{x}}");
        edits.at(1)->setText("#ff8800");
        auto *name = qobject_cast<QLineEdit *>(fieldFor(&page, QStringLiteral("新配置名")));
        QVERIFY(name);
        name->setText("plc16");
        QPushButton *rename = nullptr;
        for (auto *button : page.findChildren<QPushButton *>())
            if (button->text() == QStringLiteral("重命名配置"))
                rename = button;
        QVERIFY(rename);
        rename->click();
        QApplication::processEvents();
        QCOMPARE(scene->findItem("word")->propertyValue("bitProfile").toString(), QStringLiteral("plc16"));
        QCOMPARE(scene->findItem("timing")->propertyValue("bitProfile").toString(), QStringLiteral("plc16"));
        QVERIFY(page.save());
        Project loaded;
        QVERIFY2(Project::load(path, &loaded, &error), qPrintable(error));
        QVERIFY(!loaded.bitProfiles.contains("machine"));
        QCOMPARE(loaded.bitProfiles.size(), 1);
        QCOMPARE(loaded.bitProfiles.value("plc16").toObject().value("width").toInt(), 16);
        RuntimeSurface runtime;
        runtime.build(loaded);
        runtime.show();
        QApplication::processEvents();
        IndustrialWidget *counter = nullptr, *cells = nullptr, *supply = nullptr;
        word = nullptr;
        timing = nullptr;
        for (auto *widget : runtime.widgets()) {
            auto *item = dynamic_cast<IndustrialWidget *>(widget);
            if (widget->typeName() == "StatusWordPanel")
                word = item;
            if (widget->typeName() == "DigitalTimingChart")
                timing = dynamic_cast<DigitalTimingChartWidget *>(widget);
            if (widget->typeName() == "RotaryEncoder")
                counter = item;
            if (widget->typeName() == "BmsCellMatrix")
                cells = item;
            if (widget->typeName() == "DcPowerSupply")
                supply = item;
        }
        QVERIFY(word && timing && counter && cells && supply);
        auto *readout = timing->findChild<QLabel *>(QStringLiteral("timingReadout"));
        auto *follow = timing->findChild<QPushButton *>(QStringLiteral("timingFollow"));
        auto *plot = timing->findChild<FluentQt::RealtimePlotWidget *>(QStringLiteral("digitalTimingPlot"));
        auto *window = timing->findChild<FluentQt::ComboBox *>(QStringLiteral("timingWindow"));
        QVERIFY(readout && follow && plot && window);
        QCOMPARE(readout->text(), QStringLiteral("待数据"));
        QCOMPARE(plot->xMaximum() - plot->xMinimum(), 10.0);
        window->setCurrentIndex(window->findData(5));
        QCOMPARE(plot->xMaximum() - plot->xMinimum(), 5.0);
        emit runtime.context()->hub()->unitReceived({}, Message{{"word", 65535LL}});
        QCOMPARE(word->readingText(), QStringLiteral("0xFFFF"));
        QTRY_COMPARE(readout->text(), QStringLiteral("0xFFFF"));
        emit runtime.context()->hub()->unitReceived({}, Message{{"word", QStringLiteral("bad")}});
        QTRY_COMPARE(readout->text(), QStringLiteral("数据异常"));
        emit runtime.context()->hub()->unitReceived({}, Message{{"word", 1LL}});
        QTRY_COMPARE(readout->text(), QStringLiteral("0x0001"));
        follow->click();
        QCOMPARE(follow->text(), QStringLiteral("回到实时"));
        for (int i = 0; i < 40; ++i)
            emit runtime.context()->hub()->unitReceived({}, Message{{"word", i}});
        QTest::qWait(60);
        QCOMPARE(readout->text(), QStringLiteral("0x0001"));
        follow->click();
        QTRY_COMPARE(readout->text(), QStringLiteral("0x0027"));
        const auto count = [&](const QVariant &value) {
            emit runtime.context()->hub()->unitReceived({}, Message{{"encoder", value}});
        };
        count(100LL);
        QVERIFY(!counter->encoderDirection());
        count(100LL);
        QCOMPARE(counter->encoderDirection(), std::optional<int>(0));
        count(99LL);
        QCOMPARE(counter->encoderDirection(), std::optional<int>(-1));
        count(110LL);
        QCOMPARE(counter->encoderDirection(), std::optional<int>(1));
        count(.5);
        QVERIFY(!counter->reading());
        count(111LL);
        QVERIFY(!counter->encoderDirection());
        count(true);
        QVERIFY(!counter->reading());
        emit runtime.context()->hub()->unitReceived({}, Message{
            {"cells", QVariantList{3.7, 3.8, 3.6}},
            {"supply", QVariantMap{{"voltage", 12.34}, {"current", -.002}, {"mode", " cc "}}}});
        QCOMPARE(cells->cellValues().size(), 3);
        QVERIFY(cells->readingText().contains("200.0 mV"));
        QVERIFY(supply->readingText().endsWith("CC"));
        emit runtime.context()->hub()->unitReceived({}, Message{
            {"cells", QVariantList{true}}, {"supply", QVariantMap{{"voltage", "12"}, {"current", 1}, {"mode", "CV"}}}});
        QVERIFY(!cells->reading());
        QVERIFY(!supply->reading());
        emit runtime.context()->hub()->unitReceived({}, Message{
            {"cells", QVariantList{-.1, 0.0}},
            {"supply", QVariantMap{{"voltage", 0.0}, {"current", 0.0}, {"mode", "cv"}}}});
        QVERIFY(cells->reading());
        QVERIFY(supply->reading());
        for (const auto &type : {QStringLiteral("BmsCellMatrix"), QStringLiteral("DcPowerSupply")}) {
            const auto key = type == "BmsCellMatrix" ? QStringLiteral("cells") : QStringLiteral("supply");
            runtime.context()->addBinding(*BindingEntry::fromWidget(
                QJsonObject{{"id", key},
                            {"type", type},
                            {"binding", QJsonObject{{"parseMode", ParseMode::JsonPath},
                                                    {"jsonPath", QStringLiteral("packet.") + key}}}}));
        }
        emit runtime.context()->hub()->unitReceived({}, Message{
            {"packet", QVariantMap{{"cells", QVariantList{4.1, 4.2}},
                                   {"supply", QVariantMap{{"voltage", 5.0}, {"current", .25}, {"mode", "CV"}}}}}});
        QCOMPARE(cells->cellValues(), QList<double>({4.1, 4.2}));
        QVERIFY(supply->readingText().contains("5.00 V"));
        runtime.context()->addBinding(*BindingEntry::fromWidget(
            QJsonObject{{"id", "timing"},
                        {"type", "DigitalTimingChart"},
                        {"binding", QJsonObject{{"parseMode", ParseMode::JsonPath}, {"jsonPath", "packet.word"}}}}));
        emit runtime.context()->hub()->unitReceived({}, Message{{"packet", QVariantMap{{"unrelated", 1}}}});
        QTest::qWait(60);
        QCOMPARE(readout->text(), QStringLiteral("0x0027"));
        emit runtime.context()->hub()->unitReceived({}, Message{{"packet", QVariantMap{{"word", QVariant()}}}});
        QTRY_COMPARE(readout->text(), QStringLiteral("数据异常"));
    }

    void timingChannelsKeepIndependentLevelsAndExportGaps_data()
    {
        QTest::addColumn<int>("channelCount");
        QTest::newRow("three-channels") << 3;
        QTest::newRow("thirty-two-channels") << 32;
    }

    void timingChannelsKeepIndependentLevelsAndExportGaps()
    {
        QFETCH(int, channelCount);
        Project project;
        const auto card = [](const char *id) {
            return QJsonObject{{"id", id}, {"type", "CanConfigCard"}};
        };
        const QString lastChannel = QStringLiteral("_curve_%1_").arg(channelCount - 1);
        CanvasItem item("DigitalTimingChart", {{TimingSource::Property, TimingSource::Channels}, {"curveCount", 1},
                    {"_curve_0_name", "Ready"}, {"_curve_0_parseMode", ParseMode::CanField},
                    {"_curve_0_key", "0x201.status"}, {"_curve_0_sourceCardId", "a"},
                    {"_curve_1_name", "Raw"}, {"_curve_1_parseMode", ParseMode::CanSignal},
                    {"_curve_1_canId", "201"}, {"_curve_1_canBitLength", 1}, {"_curve_1_sourceCardId", "a"},
                    {lastChannel + "parseMode", ParseMode::DataPoint}, {lastChannel + "key", "Point"}}, "timing");
        {
            PropertyEditor editor;
            editor.showItem(&item);
            auto *count = qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("通道数量")));
            QVERIFY(count);
            QCOMPARE(count->maximum(), 32);
            count->setValue(channelCount);
            QApplication::processEvents();
            auto *picker = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("当前编辑通道")));
            QVERIFY(picker);
            QCOMPARE(picker->count(), channelCount);
            picker->setCurrentIndex(channelCount - 1);
            QApplication::processEvents();
            auto *name = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("通道名称")));
            QVERIFY(name);
            name->setText(QStringLiteral("Point"));
            QCOMPARE(item.propertyValue(lastChannel + "name").toString(), QStringLiteral("Point"));
        }
        project.widgets = {
            card("a"), card("b"),
            QJsonObject{{"id", "timing"}, {"type", "DigitalTimingChart"},
                {"properties", item.properties()},
                {"binding", QJsonObject{{"key", "legacy"}}}}
        };
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "Point"},
            {"binding", QJsonObject{{"parseMode", ParseMode::CanSignal}, {"sourceCardId", "b"},
                                    {"canId", "202"}, {"canBitLength", 1}}}}}}};
        QTemporaryDir dir;
        const QString path = dir.filePath("timing.uidp");
        QString error;
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.3"));
        QVERIFY2(project.save(path, &error), qPrintable(error));
        QVERIFY2(Project::load(path, &project, &error), qPrintable(error));

        QStringList names{"Ready", "Raw"};
        QStringList missing;
        for (int i = 2; i < channelCount - 1; ++i) {
            names.append(QStringLiteral("通道 %1").arg(i + 1));
            missing.append(names.last() + QStringLiteral(" — · "));
        }
        names.append(QStringLiteral("Point"));
        const auto expectedReadout = [&](const QString &ready, const QString &raw) {
            return QStringLiteral("Ready %1 · Raw %2 · %3Point 1").arg(ready, raw, missing.join(QString()));
        };
        const QByteArray csvHeader = "\xef\xbb\xbftime_s," + names.join(',').toUtf8() + "\r\n";
        const QByteArray emptyColumns(channelCount - 3, ',');
        const QByteArray missingReadyRow = ",,1," + emptyColumns + "1\r\n";

        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        auto *a = surface.widgets().at(0)->findChild<CanLink *>();
        auto *b = surface.widgets().at(1)->findChild<CanLink *>();
        auto *timing = dynamic_cast<DigitalTimingChartWidget *>(surface.widgets().at(2));
        QVERIFY(a && b && timing);
        const auto group = surface.context()->widgetPreferencesGroup(*timing);
        QVERIFY(!group.isEmpty());
        QSettings options;
        options.beginGroup(group);
        const auto clearPreferences = qScopeGuard([&options] { options.remove(QString()); });
        options.setValue("timingWindow", 37);
        options.setValue("timingExportDirectory", dir.path());
        options.setValue("timingAutoExport", true);
        options.sync();
        QCOMPARE(options.status(), QSettings::NoError);
        timing->detach();
        timing->attach(surface.context());
        auto *window = timing->findChild<FluentQt::ComboBox *>("timingWindow");
        auto *plot = timing->findChild<FluentQt::RealtimePlotWidget *>("digitalTimingPlot");
        QVERIFY(window && plot);
        if (channelCount == 32) {
            auto *scroll = plot->findChild<FluentQt::ScrollBar *>();
            QVERIFY(scroll && scroll->isVisible());
            QCOMPARE(scroll->maximum() + scroll->pageStep(), channelCount);
            scroll->setValue(scroll->maximum());
        }
        QCOMPARE(window->currentData().toInt(), 37);
        window->setCurrentIndex(window->findData(0));
        QTimer::singleShot(0, &surface, [&] {
            auto *dialog = surface.findChild<AppDialog *>();
            QVERIFY(dialog);
            auto *seconds = dialog->findChild<QSpinBox *>("timingWindowSeconds");
            if (!seconds)
                dialog->reject();
            QVERIFY(seconds);
            seconds->setValue(41);
            dialog->accept();
        });
        QTRY_COMPARE(window->currentData().toInt(), 41);
        QCOMPARE(plot->xMaximum() - plot->xMinimum(), 41.0);
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        QVERIFY2(a->open(settings, {}, "201 status : 8|1@1+", {}, &error), qPrintable(error));
        QVERIFY2(b->open(settings, {}, {}, {}, &error), qPrintable(error));
        const auto send = [&](CanLink *link, quint32 id, const QByteArray &payload) {
            CanFrame frame;
            frame.id = id;
            frame.data = QByteArray::fromHex(payload);
            return link->sendFrame(frame, &error);
        };
        QVERIFY2(send(a, 0x201, "0001"), qPrintable(error));
        QVERIFY2(send(b, 0x202, "01"), qPrintable(error));
        QTRY_VERIFY(timing->accessibleDescription().endsWith(expectedReadout("1", "0")));
        QVERIFY2(send(a, 0x201, "01"), qPrintable(error));
        QVERIFY2(send(b, 0x201, "0001"), qPrintable(error)); // Same ID on a different connection.
        QTRY_VERIFY(timing->accessibleDescription().endsWith(expectedReadout("—", "1")));

        const QString csvPath = dir.filePath("timing.csv");
        QVERIFY2(timing->saveHistory(csvPath, &error), qPrintable(error));
        QFile csv(csvPath);
        QVERIFY(csv.open(QIODevice::ReadOnly));
        const auto content = csv.readAll();
        QVERIFY(content.startsWith(csvHeader));
        QVERIFY(content.contains(missingReadyRow));

        QVERIFY2(timing->loadHistory(csvPath, &error), qPrintable(error));
        auto *follow = timing->findChild<QPushButton *>("timingFollow");
        QVERIFY(follow);
        QCOMPARE(follow->text(), QStringLiteral("回到实时"));
        QVERIFY(timing->accessibleDescription().contains(QStringLiteral("timing.csv")));
        QVERIFY(timing->accessibleDescription().endsWith(expectedReadout("—", "1")));
        a->close();
        QVERIFY(timing->accessibleDescription().endsWith(expectedReadout("—", "1")));
        follow->click();
        QTRY_VERIFY(timing->accessibleDescription().endsWith(expectedReadout("—", "—")));
        const QString jsonPath = dir.filePath("timing.json");
        QVERIFY2(timing->saveHistory(jsonPath, &error), qPrintable(error));
        QFile json(jsonPath);
        QVERIFY(json.open(QIODevice::ReadOnly));
        const auto rows = QJsonDocument::fromJson(json.readAll()).object().value("rows").toArray();
        QVERIFY(!rows.isEmpty());
        const auto last = rows.last().toArray();
        QVERIFY(last.at(0).toDouble() > rows.first().toArray().first().toDouble());
        QVERIFY(last.at(1).isNull() && last.at(2).isNull());
        QCOMPARE(last.size(), channelCount + 1);
        QCOMPARE(last.last().toInt(), 1);
        QVERIFY2(timing->loadHistory(jsonPath, &error), qPrintable(error));
        QVERIFY(timing->accessibleDescription().contains(QStringLiteral("timing.json")));
        QVERIFY(timing->accessibleDescription().endsWith(expectedReadout("—", "—")));
        follow->click();
        surface.context()->setActive(false);
        const QDir records(dir.path());
        const auto automatic = records.entryList({QStringLiteral("timing-*.csv")}, QDir::Files);
        QCOMPARE(automatic.size(), 1);
        QFile recorded(records.filePath(automatic.first()));
        QVERIFY(recorded.open(QIODevice::ReadOnly));
        const auto autoCsv = recorded.readAll();
        QVERIFY(autoCsv.startsWith(csvHeader));
        QVERIFY(autoCsv.contains(missingReadyRow));
        QVERIFY(autoCsv.endsWith(",,," + emptyColumns + "1\r\n"));
        const auto replay = readTimingRecording(autoCsv, ChartFileFormat::Csv, &error);
        QVERIFY2(replay, qPrintable(error));
        QCOMPARE(replay->names, names);
        QVERIFY(replay->samples.back().seconds > replay->samples.front().seconds);
        QCOMPARE(replay->samples.back().levels.valid, TimingMask{1} << (channelCount - 1));
        QVERIFY(!readTimingRecording("time_s,A\n2,1\n1,0\n", ChartFileFormat::Csv, &error));
    }

    void everyTypeHasAWidget()
    {
        for (const WidgetMeta &meta : WidgetRegistry::instance().all()) {
            std::unique_ptr<HmiWidget> widget(createHmiWidget(meta.typeName, {}));
            QVERIFY2(widget, qPrintable(meta.typeName));
            QCOMPARE(widget->typeName(), meta.typeName);
        }
    }

    void commandConfirmationHoldsAndReleasesTheOriginalAction()
    {
        Project project;
        project.canvasWidth = 600;
        project.canvasHeight = 400;
        project.widgets = QJsonArray{
            QJsonObject{{"id", "entry"}, {"type", "LineEdit"},
                        {"geometry", QJsonObject{{"x", 20}, {"y", 20}, {"w", 200}, {"h", 36}}},
                        {"properties", QJsonObject{{"inputOnly", false}, {"commandNewline", "无"}, {"commandTargetId", "device"},
                                                   {"confirmBeforeSend", true}, {"showSendConfirmationDetails", true}}}},
            QJsonObject{{"id", "switch"}, {"type", "ToggleSwitch"},
                        {"geometry", QJsonObject{{"x", 20}, {"y", 84}, {"w", 160}, {"h", 36}}},
                        {"properties", QJsonObject{{"onCommand", "ON"}, {"commandNewline", "无"},
                                                   {"commandTargetId", "device"}, {"confirmBeforeSend", true}}}}};
        QCOMPARE(project.toJson().value(QStringLiteral("version")).toString(), QStringLiteral("1.3"));
        FakeLink link;
        FakeLink replacement;
        link.setConnectionId(QStringLiteral("device"));
        replacement.setConnectionId(link.connectionId());
        PlayerWindow window(project);
        auto *surface = window.surface();
        auto *hub = surface->context()->hub();
        hub->addLink(&link);
        auto *view = window.findChild<QGraphicsView *>(QStringLiteral("canvasView"));
        auto *entry = surface->findChild<QLineEdit *>();
        auto *toggle = surface->findChild<FluentQt::SwitchButton *>();
        QVERIFY(view && entry && toggle);
        window.show();
        QApplication::processEvents();
        const auto confirmation = [&window] {
            return QPointer(window.findChild<AppDialog *>(QStringLiteral("sendConfirmationDialog")));
        };
        const QPoint entryPoint = view->mapFromScene(QPointF(entry->mapTo(surface, entry->rect().center())));
        const auto submitEntry = [&] {
            QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, entryPoint);
            QTest::keyClick(view, Qt::Key_Return);
        };

        entry->setText(QStringLiteral("RUN"));
        submitEntry();
        auto dialog = confirmation();
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(dialog->parentWidget(), &window);
        auto *details = dialog->findChild<QPlainTextEdit *>(QStringLiteral("sendConfirmationDetails"));
        QVERIFY(details && details->toPlainText().contains(QStringLiteral("device")));
        QVERIFY(details->toPlainText().contains(QStringLiteral("RUN")));
        QVERIFY(link.sent.isEmpty());
        entry->setText(QStringLiteral("STOP"));
        QCOMPARE(window.focusWidget(), dialog->cancelButton());
        QTest::keyClick(window.focusWidget(), Qt::Key_Return);
        QTRY_VERIFY(dialog.isNull());
        QVERIFY(link.sent.isEmpty());

        entry->setText(QStringLiteral("RUN"));
        submitEntry();
        dialog = confirmation();
        QVERIFY(dialog);
        entry->setText(QStringLiteral("STOP"));
        QTest::keyClick(entry, Qt::Key_Return); // An extra submit during the prompt cannot replace the action.
        QCOMPARE(confirmation(), dialog);
        dialog->yesButton()->click();
        dialog->yesButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(link.sent, QList<QByteArray>{QByteArray("RUN")});

        submitEntry();
        dialog = confirmation();
        QVERIFY(dialog);
        link.setConnected(false);
        link.setConnected(true);
        dialog->yesButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(link.sent, QList<QByteArray>{QByteArray("RUN")});

        toggle->toggleChecked();
        dialog = confirmation();
        QVERIFY(dialog);
        QVERIFY(!dialog->findChild<QPlainTextEdit *>(QStringLiteral("sendConfirmationDetails")));
        QVERIFY(!toggle->isChecked());
        dialog->cancelButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QVERIFY(!toggle->isChecked());
        QCOMPARE(link.sent.size(), 1);

        toggle->toggleChecked();
        dialog = confirmation();
        QVERIFY(dialog);
        hub->removeLink(&link);
        hub->addLink(&replacement);
        dialog->yesButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QVERIFY(replacement.sent.isEmpty());
        QVERIFY(!toggle->isChecked());

        toggle->toggleChecked();
        dialog = confirmation();
        QVERIFY(dialog);
        dialog->yesButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(replacement.sent, QList<QByteArray>{QByteArray("ON")});
        QVERIFY(toggle->isChecked());
    }

    void commandReplyNotifications_data()
    {
        QTest::addColumn<QJsonObject>("settings");
        QTest::addColumn<QList<QByteArray>>("chunks");
        QTest::addColumn<QByteArray>("frame");
        QTest::addColumn<QString>("message");
        QTest::addColumn<QString>("type");
        const QByteArray text("+++\r\n");
        const QString success = QStringLiteral("设置成功");
        const QString failure = QStringLiteral("设置失败");
        const QString timeout = QStringLiteral("设备无响应");
        const QJsonObject any{{"replySuccess", ""}, {"replyFailure", ""}};
        const QJsonObject hex{{"commandMode", "HEX"}, {"command", "AA 55 01"},
                              {"replySuccess", "AA 55 00"}, {"replyFailure", "AA 55 FF"}};
        const QByteArray hexFrame = QByteArray::fromHex("AA5501");
        QTest::newRow("fragmented") << QJsonObject{} << QList<QByteArray>{"O", "K\r\n"} << text
                                   << success << NotifyType::Success;
        QTest::newRow("without-newline") << QJsonObject{} << QList<QByteArray>{"OK"} << text
                                        << success << NotifyType::Success;
        QTest::newRow("failure") << QJsonObject{} << QList<QByteArray>{"ERR\r\n"} << text << failure << NotifyType::Error;
        QTest::newRow("failure-first") << QJsonObject{{"replyFailureText", " Rejected "}}
                                       << QList<QByteArray>{"ERR_OK"} << text << QStringLiteral("Rejected") << NotifyType::Error;
        QTest::newRow("json") << QJsonObject{{"commandMode", "JSON"}, {"command", "+++"}, {"replySuccessText", " Applied "}}
                              << QList<QByteArray>{"{\"status\":\"OK\"}"} << QByteArray("\"+++\"")
                              << QStringLiteral("Applied") << NotifyType::Success;
        QTest::newRow("silent") << QJsonObject{} << QList<QByteArray>{} << text << timeout << NotifyType::Warning;
        QTest::newRow("unmatched") << QJsonObject{} << QList<QByteArray>{"O", "ther\r\n"} << text << timeout << NotifyType::Warning;
        QTest::newRow("any-reply") << any << QList<QByteArray>{{}, QByteArray(1, '\0')} << text << success << NotifyType::Success;
        QTest::newRow("any-reply-silent") << any << QList<QByteArray>{} << text << timeout << NotifyType::Warning;
        QTest::newRow("hex-success") << hex << QList<QByteArray>{QByteArray::fromHex("AA55"), QByteArray(1, '\0')}
                                    << hexFrame << success << NotifyType::Success;
        QTest::newRow("hex-failure") << hex << QList<QByteArray>{QByteArray::fromHex("AA55FF")}
                                    << hexFrame << failure << NotifyType::Error;
    }

    void commandReplyNotifications()
    {
        QFETCH(QJsonObject, settings);
        QFETCH(QList<QByteArray>, chunks);
        QFETCH(QByteArray, frame);
        QFETCH(QString, message);
        QFETCH(QString, type);
        auto properties = replyButtonProperties();
        for (auto it = settings.cbegin(); it != settings.cend(); ++it)
            properties.insert(it.key(), it.value());
        FakeLink device;
        RuntimeContext context;
        context.hub()->addLink(&device, "device");
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("PushButton", properties));
        widget->attach(&context);
        auto *button = widget->findChild<QPushButton *>();
        QVERIFY(button);
        QSignalSpy notices(&context, &RuntimeContext::notificationRequested);
        button->click();
        QCOMPARE(device.sent, QList<QByteArray>{frame});
        QVERIFY(notices.isEmpty());
        for (qsizetype i = 0; i < chunks.size(); ++i) {
            device.inject(chunks.at(i));
            if (i < chunks.size() - 1 || type == NotifyType::Warning)
                QVERIFY(notices.isEmpty());
        }
        if (type == NotifyType::Warning)
            QTRY_COMPARE(notices.size(), 1);
        compareReplyNotice(notices, message, type);
        QTest::qWait(70);
        QCOMPARE(notices.size(), 1);
    }

    void commandReplyUsesLinkOrTemplateEncoding_data()
    {
        QTest::addColumn<bool>("lineParser");
        QTest::newRow("line-parser-encoding") << true;
        QTest::newRow("send-template-encoding") << false;
    }

    void commandReplyUsesLinkOrTemplateEncoding()
    {
        QFETCH(bool, lineParser);
        Project project;
        project.frameTemplates.insert("send", FrameTemplates::Entry{"Send", {"line",
            {{"encoding", lineParser ? "utf-8" : "gbk"}, {"terminator", "\r\n"}}}, {}}.toJson());
        auto props = replyButtonProperties();
        props.insert(FrameTemplates::SendId, "send");
        props.insert("replySuccess", "成功");
        FakeLink device;
        if (lineParser)
            QVERIFY(device.setParser("line", {{"encoding", "gbk"}}));
        else
            QVERIFY(device.setParser("hex", jsonObject(kHexConfigA)));
        RuntimeContext context;
        context.configureData(project);
        context.hub()->addLink(&device, "device");
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("PushButton", props));
        widget->attach(&context);
        auto *button = widget->findChild<QPushButton *>();
        QVERIFY(button);
        QSignalSpy notices(&context, &RuntimeContext::notificationRequested);
        button->click();
        QCOMPARE(device.sent, QList<QByteArray>{QByteArray("+++\r\n")});
        device.inject(QByteArray::fromHex("B3"));
        QVERIFY(notices.isEmpty());
        device.inject(QByteArray::fromHex("C9B9A6"));
        compareReplyNotice(notices, QStringLiteral("设置成功"), NotifyType::Success);
    }

    void disconnectedReplyCommandKeepsTheSendWarning()
    {
        FakeLink device, other;
        device.setConnected(false);
        RuntimeContext context;
        context.hub()->addLink(&device, "device");
        context.setActive(true);
        auto props = replyButtonProperties();
        props.insert("notify", true);
        props.insert("notifyContent", "Command sent");
        std::unique_ptr<HmiWidget> widget(createHmiWidget("PushButton", props));
        widget->attach(&context);
        auto *button = widget->findChild<QPushButton *>();
        QVERIFY(button);
        QSignalSpy notices(&context, &RuntimeContext::notificationRequested);
        button->click();
        compareReplyNotice(notices, QStringLiteral("未连接，命令未发送"), NotifyType::Warning);
        QTest::qWait(70);
        QCOMPARE(notices.size(), 1);
        QVERIFY(device.sent.isEmpty());

        context.hub()->addLink(&other, "other");
        notices.clear();
        button->click();
        compareReplyNotice(notices, QStringLiteral("没有链路接收该命令"), NotifyType::Warning);
        QVERIFY(other.sent.isEmpty());

        props.insert("confirmBeforeSend", true);
        widget->setProperties(props);
        notices.clear();
        button->click();
        compareReplyNotice(notices, QStringLiteral("没有可发送的目标连接"), NotifyType::Warning);
        QVERIFY(!widget->findChild<AppDialog *>(QStringLiteral("sendConfirmationDialog")));
        QTest::qWait(70);
        QCOMPARE(notices.size(), 1);
        QVERIFY(device.sent.isEmpty());
        QVERIFY(other.sent.isEmpty());
    }

    void replyWaitRejectsInvalidCommandsBeforeSending_data()
    {
        QTest::addColumn<QJsonObject>("settings");
        QTest::addColumn<QString>("message");
        QTest::addColumn<QString>("type");
        QTest::newRow("invalid-success") << QJsonObject{{"commandMode", "HEX"}, {"command", "01"}, {"replySuccess", "GG"}}
                                         << QStringLiteral("成功条件不是有效的 HEX 字节") << NotifyType::Error;
        QTest::newRow("invalid-failure-with-confirmation") << QJsonObject{{"commandMode", "HEX"}, {"command", "01"},
            {"replySuccess", "AA"}, {"replyFailure", "ZZ"}, {"confirmBeforeSend", true}}
            << QStringLiteral("失败条件不是有效的 HEX 字节") << NotifyType::Error;
        QTest::newRow("broadcast") << QJsonObject{{"commandTargetId", DataRoute::Broadcast}}
                                    << QStringLiteral("等待设备回复不支持广播发送，请选择具体连接") << NotifyType::Warning;
    }

    void replyWaitRejectsInvalidCommandsBeforeSending()
    {
        QFETCH(QJsonObject, settings);
        QFETCH(QString, message);
        QFETCH(QString, type);
        auto props = replyButtonProperties();
        for (auto it = settings.cbegin(); it != settings.cend(); ++it)
            props.insert(it.key(), it.value());
        FakeLink device;
        RuntimeContext context;
        context.hub()->addLink(&device, "device");
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("PushButton", props));
        widget->attach(&context);
        auto *button = widget->findChild<QPushButton *>();
        QVERIFY(button);
        QSignalSpy notices(&context, &RuntimeContext::notificationRequested);
        button->click();
        QVERIFY(device.sent.isEmpty());
        QVERIFY(!widget->findChild<AppDialog *>(QStringLiteral("sendConfirmationDialog")));
        compareReplyNotice(notices, message, type);
        QTest::qWait(70);
        QCOMPARE(notices.size(), 1);
    }

    void replyWaitHandlesAReplyDuringTheWrite()
    {
        FakeLink device;
        device.replyOnWrite = "OK";
        device.rejectWrite = true;
        RuntimeContext context;
        context.hub()->addLink(&device, "device");
        context.setActive(true);
        auto props = replyButtonProperties();
        props.insert("notify", true);
        props.insert("notifyType", NotifyType::Info);
        props.insert("notifyContent", "Command sent");
        std::unique_ptr<HmiWidget> widget(createHmiWidget("PushButton", props));
        widget->attach(&context);
        auto *button = widget->findChild<QPushButton *>();
        QVERIFY(button);
        QSignalSpy notices(&context, &RuntimeContext::notificationRequested);
        button->click();
        compareReplyNotice(notices, QStringLiteral("没有链路接收该命令"), NotifyType::Warning);
        QVERIFY(device.sent.isEmpty());

        notices.clear();
        device.rejectWrite = false;
        button->click();
        QCOMPARE(device.sent, QList<QByteArray>{QByteArray("+++\r\n")});
        QCOMPARE(notices.size(), 2);
        QCOMPARE(notices.at(0).at(1).toString(), QStringLiteral("设置成功"));
        QCOMPARE(notices.at(0).at(2).toString(), NotifyType::Success);
        QCOMPARE(notices.at(1).at(1).toString(), QStringLiteral("Command sent"));
        QCOMPARE(notices.at(1).at(2).toString(), NotifyType::Info);
        QTest::qWait(70);
        QCOMPARE(notices.size(), 2);

        props.remove("command");
        widget->setProperties(props);
        notices.clear();
        button->click();
        QCOMPARE(device.sent.size(), 1);
        QVERIFY(notices.isEmpty());
    }

    void replyWaitOnlyBlocksOtherWaitingCommandsOnTheSameLink()
    {
        const auto button = [](const char *id, const QJsonObject &props) {
            return QJsonObject{{"id", id}, {"type", "PushButton"}, {"properties", props}};
        };
        auto confirmed = replyButtonProperties();
        confirmed.insert("confirmBeforeSend", true);
        auto ordinary = replyButtonProperties();
        ordinary.insert("waitForReply", false);
        ordinary.insert("command", "STOP");
        auto second = replyButtonProperties(QStringLiteral("device2"));
        second.insert("replySuccessText", "Device 2 accepted");
        Project project;
        project.widgets = {button("send", replyButtonProperties()), button("confirm", confirmed),
                           button("stop", ordinary), button("second", second)};
        FakeLink device, device2;
        RuntimeSurface surface;
        surface.build(project);
        auto *context = surface.context();
        context->hub()->addLink(&device, "device");
        context->hub()->addLink(&device2, "device2");
        const auto widgets = surface.widgets();
        auto *send = widgets.at(0)->findChild<QPushButton *>();
        auto *confirm = widgets.at(1)->findChild<QPushButton *>();
        auto *stop = widgets.at(2)->findChild<QPushButton *>();
        auto *sendSecond = widgets.at(3)->findChild<QPushButton *>();
        QVERIFY(send && confirm && stop && sendSecond);
        QSignalSpy notices(context, &RuntimeContext::notificationRequested);
        const QString busy = QStringLiteral("正在等待设备回复，请稍候");

        send->click();
        send->click();
        QCOMPARE(device.sent, QList<QByteArray>{QByteArray("+++\r\n")});
        compareReplyNotice(notices, busy, NotifyType::Warning);
        notices.clear();
        confirm->click();
        compareReplyNotice(notices, busy, NotifyType::Warning);
        QVERIFY(!surface.findChild<AppDialog *>(QStringLiteral("sendConfirmationDialog")));
        notices.clear();

        stop->click();
        QCOMPARE(device.sent, (QList<QByteArray>{"+++\r\n", "STOP\r\n"}));
        sendSecond->click();
        QCOMPARE(device2.sent, QList<QByteArray>{QByteArray("+++\r\n")});
        QVERIFY(notices.isEmpty());
        device2.inject("OK");
        compareReplyNotice(notices, QStringLiteral("Device 2 accepted"), NotifyType::Success);
        notices.clear();
        device.inject("OK");
        compareReplyNotice(notices, QStringLiteral("设置成功"), NotifyType::Success);
    }

    void replyWaitTracksTcpServerPeersIndependently()
    {
        TcpServerLink server;
        QString error;
        QVERIFY2(server.listen(QStringLiteral("127.0.0.1"), 0, &error), qPrintable(error));
        const quint16 port = quint16(server.description().section(u':', -1).toUInt());
        QTcpSocket first, second;
        first.connectToHost(QHostAddress::LocalHost, port);
        second.connectToHost(QHostAddress::LocalHost, port);
        QTRY_COMPARE(server.clientCount(), 2);

        RuntimeContext context;
        context.hub()->addLink(&server, "server");
        context.setActive(true);
        const auto makeButton = [&context](const QTcpSocket &peer, const QString &message) {
            auto props = replyButtonProperties(QStringLiteral("server"));
            props.insert("commandEndpoint", networkEndpoint(QStringLiteral("127.0.0.1"), peer.localPort()));
            props.insert("replyTimeoutMs", 750);
            props.insert("replySuccessText", message);
            std::unique_ptr<HmiWidget> widget(createHmiWidget("PushButton", props));
            widget->attach(&context);
            return widget;
        };
        auto a = makeButton(first, QStringLiteral("First accepted"));
        auto b = makeButton(second, QStringLiteral("Second accepted"));
        auto *sendFirst = a->findChild<QPushButton *>();
        auto *sendSecond = b->findChild<QPushButton *>();
        QVERIFY(sendFirst && sendSecond);
        QSignalSpy notices(&context, &RuntimeContext::notificationRequested);
        QSignalSpy wire(context.hub(), &CommHub::wireReceived);
        sendFirst->click();
        sendSecond->click();
        const QByteArray command("+++\r\n");
        QTRY_COMPARE(first.bytesAvailable(), command.size());
        QTRY_COMPARE(second.bytesAvailable(), command.size());
        QCOMPARE(first.readAll(), command);
        QCOMPARE(second.readAll(), command);
        QCOMPARE(first.write("O"), 1);
        QCOMPARE(second.write("K"), 1);
        QTRY_COMPARE(wire.size(), 2);
        QVERIFY(notices.isEmpty());

        first.disconnectFromHost();
        QTRY_COMPARE(server.clientCount(), 1);
        QCOMPARE(second.write("OK"), 2);
        QTRY_COMPARE(notices.size(), 1);
        compareReplyNotice(notices, QStringLiteral("Second accepted"), NotifyType::Success);
        QTest::qWait(800);
        QCOMPARE(notices.size(), 1);
    }

    void replyWaitWorksFromOtherCommandControls()
    {
        const auto control = [](const char *type, const QJsonObject &settings) {
            auto props = replyButtonProperties();
            for (auto it = settings.cbegin(); it != settings.cend(); ++it)
                props.insert(it.key(), it.value());
            return QJsonObject{{"type", type}, {"properties", props}};
        };
        Project project;
        project.widgets = {
            control("ToggleSwitch", {{"onCommand", "ON"}}),
            control("LineEdit", {{"inputOnly", false}, {"text", "ENTRY"}}),
            control("ComboBox", {{"sendOnSelect", true}, {"currentIndex", 0}, {"options", QJsonArray{
                QJsonObject{{"label", "Manual"}, {"value", "10"}}, QJsonObject{{"label", "Auto"}, {"value", "42"}}}}}),
            control("Slider", {{"sendOnChange", true}, {"value", 0}}),
            control("SpinBox", {{"sendOnChange", true}, {"value", 0}}),
        };
        FakeLink device;
        RuntimeSurface surface;
        surface.build(project);
        surface.context()->hub()->addLink(&device, "device");
        const auto widgets = surface.widgets();
        auto *toggle = widgets.at(0)->findChild<FluentQt::SwitchButton *>();
        auto *entry = widgets.at(1)->findChild<QLineEdit *>();
        auto *combo = widgets.at(2)->findChild<FluentQt::ComboBox *>();
        auto *slider = widgets.at(3)->findChild<FluentQt::Slider *>();
        auto *spin = widgets.at(4)->findChild<QSpinBox *>();
        QVERIFY(toggle && entry && combo && slider && spin);
        QSignalSpy notices(surface.context(), &RuntimeContext::notificationRequested);
        const auto reply = [&](const QByteArray &expected) {
            QCOMPARE(device.sent, QList<QByteArray>{expected});
            QVERIFY(notices.isEmpty());
            device.inject("OK");
            compareReplyNotice(notices, QStringLiteral("设置成功"), NotifyType::Success);
            device.sent.clear();
            notices.clear();
        };
        toggle->toggleChecked();
        reply("ON\r\n");
        QVERIFY(QMetaObject::invokeMethod(entry, "returnPressed"));
        reply("ENTRY\r\n");
        combo->setCurrentIndex(1);
        reply("42\r\n");
        slider->setValue(7);
        reply("7\r\n");
        spin->setValue(8);
        reply("8\r\n");
    }

    void replyTimerStartsOnlyAfterConfirmation()
    {
        auto props = replyButtonProperties();
        props.insert("confirmBeforeSend", true);
        Project project;
        project.widgets = {QJsonObject{{"id", "send"}, {"type", "PushButton"}, {"properties", props}}};
        FakeLink device;
        RuntimeSurface surface;
        surface.build(project);
        surface.context()->hub()->addLink(&device, "device");
        surface.show();
        auto *button = surface.widgets().first()->findChild<QPushButton *>();
        QVERIFY(button);
        QSignalSpy notices(surface.context(), &RuntimeContext::notificationRequested);
        const auto confirmation = [&surface] {
            return QPointer(surface.findChild<AppDialog *>(QStringLiteral("sendConfirmationDialog")));
        };

        button->click();
        auto dialog = confirmation();
        QVERIFY(dialog && dialog->isVisible());
        device.inject("OK");
        QTest::qWait(70);
        QVERIFY(device.sent.isEmpty() && notices.isEmpty());
        dialog->cancelButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QTest::qWait(70);
        QVERIFY(device.sent.isEmpty() && notices.isEmpty());

        button->click();
        dialog = confirmation();
        QVERIFY(dialog);
        QTest::qWait(70);
        QVERIFY(device.sent.isEmpty() && notices.isEmpty());
        connect(&device, &Link::bytesSent, &surface, [&notices] { QVERIFY(notices.isEmpty()); });
        dialog->yesButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(device.sent, QList<QByteArray>{QByteArray("+++\r\n")});
        QTRY_COMPARE(notices.size(), 1);
        compareReplyNotice(notices, QStringLiteral("设备无响应"), NotifyType::Warning);
    }

    void replyWaitIsSilentlyCancelled_data()
    {
        QTest::addColumn<QString>("event");
        for (const char *event : {"disconnect", "stream-closed", "links-changed", "inactive", "clear"})
            QTest::newRow(event) << QString::fromLatin1(event);
    }

    void replyWaitIsSilentlyCancelled()
    {
        QFETCH(QString, event);
        FakeLink device;
        RuntimeContext context;
        context.hub()->addLink(&device, "device");
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("PushButton", replyButtonProperties()));
        widget->attach(&context);
        auto *button = widget->findChild<QPushButton *>();
        QVERIFY(button);
        QSignalSpy notices(&context, &RuntimeContext::notificationRequested);
        button->click();
        QCOMPARE(device.sent.size(), 1);
        device.inject("O");
        QVERIFY(notices.isEmpty());
        if (event == QLatin1String("disconnect")) {
            device.setConnected(false);
            device.setConnected(true);
        } else if (event == QLatin1String("stream-closed")) {
            const auto session = device.sendSession({});
            QVERIFY(device.setParser("line", {}));
            QCOMPARE(device.sendSession({}), session); // Only the receive stream changed.
        } else if (event == QLatin1String("links-changed")) {
            context.hub()->removeLink(&device);
            context.hub()->addLink(&device, "device");
        } else if (event == QLatin1String("inactive")) {
            context.setActive(false);
            context.setActive(true);
        } else {
            context.clear();
        }
        device.inject("K");
        QTest::qWait(70);
        QVERIFY(notices.isEmpty());

        button->click();
        QCOMPARE(device.sent.size(), 2);
        device.inject("OK");
        compareReplyNotice(notices, QStringLiteral("设置成功"), NotifyType::Success);
    }

    void buttonTriggerInspectorAndPreview()
    {
        Project project;
        const QJsonObject props{{"command", "1"}, {"commandTemplate", "JOG={value}"}, {"commandNewline", "无"},
                                {"releaseCommand", "0"}, {"commandTargetId", "device"}, {"confirmBeforeSend", true},
                                {"waitForReply", true}};
        project.widgets = {QJsonObject{{"id", "device"}, {"type", "SerialConfigCard"}},
                           QJsonObject{{"id", "send"}, {"type", "PushButton"}, {"properties", props}},
                           QJsonObject{{"id", "arg"}, {"type", "LineEdit"}, {"properties", QJsonObject{{"text", "7"}}}},
                           QJsonObject{{"id", "switch"}, {"type", "ToggleSwitch"}}};
        DesignScene scene;
        QString error;
        QVERIFY2(scene.loadWidgets(project.widgets, &error), qPrintable(error));
        auto *item = scene.findItem("send");
        PropertyEditor editor;
        editor.setProject(&project);
        editor.setScene(&scene);
        editor.showItem(item);
        editor.show();
        const auto field = [&](const QString &label) { return fieldFor(&editor, label); };
        const auto choice = [&](const QString &label) { return qobject_cast<FluentQt::ComboBox *>(field(label)); };
        auto *trigger = choice("触发方式");
        auto *release = qobject_cast<QLineEdit *>(field("松开发送内容"));
        QVERIFY(trigger && release && field("松开位操作") && field("确认时显示详情"));
        QVERIFY(labelShown(trigger->parentWidget(), "操作与发送"));
        QVERIFY(trigger->isVisible() && release->isHidden() && field("松开位操作")->isHidden());
        QVERIFY(field("发送间隔")->isVisible() && field("确认时显示详情")->isVisible());
        trigger->setCurrentText(ButtonTrigger::Press);
        QVERIFY(release->isHidden() && field("等待设备回复")->isVisible());
        QVERIFY(field("下发前确认")->isHidden() && field("确认时显示详情")->isHidden() && field("发送间隔")->isHidden());
        trigger->setCurrentText(ButtonTrigger::Momentary);
        QVERIFY(release->isVisible() && field("松开位操作")->isHidden());
        QVERIFY(field("等待设备回复")->isHidden() && field("回复超时(ms)")->isHidden());
        auto *preview = editor.findChild<QPushButton *>("sendPreview");
        QVERIFY(preview);
        for (bool withInput : {false, true}) {
            if (withInput)
                item->setPropertyValue("commandInputs", QJsonArray{QJsonObject{{"inputId", "arg"}, {"variable", "value"}}});
            preview->click();
            auto dialog = QPointer(editor.findChild<AppDialog *>("commandPreviewDialog"));
            QVERIFY(dialog);
            auto *output = dialog->findChild<QPlainTextEdit *>("commandPreviewOutput");
            QVERIFY(output);
            const auto sections = output->toPlainText().split("\n\n松开发送\n");
            QCOMPARE(sections.size(), 2);
            QVERIFY(sections.first().startsWith("按下发送\n"));
            QVERIFY(sections.first().contains(withInput ? "JOG=7" : "JOG=1"));
            QVERIFY(sections.last().contains("JOG=0"));
            if (withInput) {
                auto *sample = dialog->findChild<FluentQt::LineEdit *>();
                QVERIFY(sample);
                sample->setText("29");
                QVERIFY(output->toPlainText().contains("JOG=29"));
                QCOMPARE(output->toPlainText().section("\n\n松开发送\n", 1), sections.last());
            }
            dialog->reject();
            QTRY_VERIFY(dialog.isNull());
        }
        item->setPropertyValue("commandInputs", QJsonArray{});
        release->clear();
        choice("发送模式")->setCurrentText("Modbus");
        QCOMPARE(item->propertyValue("releaseCommand").toString(), QStringLiteral("0"));
        QVERIFY(field("松开值") == release && release->isHidden() && field("松开位操作")->isHidden()); // FC03
        choice("功能码")->setCurrentText(CommandEncoder::functionOptions({5}).first());
        QCoreApplication::sendPostedEvents(&editor, QEvent::MetaCall);
        release = qobject_cast<QLineEdit *>(field("松开值"));
        QTRY_VERIFY(release && release->isVisible() && field("松开位操作")->isHidden());
        release->clear();
        choice("功能码")->setCurrentText(CommandEncoder::functionOptions({6}).first());
        QCoreApplication::sendPostedEvents(&editor, QEvent::MetaCall);
        QCOMPARE(item->propertyValue("releaseCommand").toString(), QStringLiteral("0"));
        auto *bit = qobject_cast<QSpinBox *>(field("位号"));
        QVERIFY(bit);
        bit->setValue(3);
        QCOMPARE(item->propertyValue("mbBit").toInt(), 3);
        QTRY_VERIFY(field("松开值")->isHidden() && field("松开位操作")->isVisible());
        choice("发送模式")->setCurrentText("S7");
        auto *s7Release = qobject_cast<QLineEdit *>(field("松开值"));
        QVERIFY(s7Release && s7Release->isVisible() && field("松开位操作")->isHidden());
        choice("触发方式")->setCurrentText(ButtonTrigger::Click);
        QVERIFY(s7Release->isHidden());
        s7Release->clear();
        choice("触发方式")->setCurrentText(ButtonTrigger::Momentary);
        QCOMPARE(s7Release->text(), QStringLiteral("0"));
        s7Release->setText("9");
        choice("发送模式")->setCurrentText("HEX");
        QVERIFY(field("松开发送内容")->isVisible());
        choice("发送模式")->setCurrentText("Modbus");
        QCOMPARE(item->propertyValue("releaseCommand").toString(), QStringLiteral("9"));

        editor.showItem(scene.findItem("switch"));
        auto *style = choice("开关样式");
        auto *caption = field("开启文本");
        QVERIFY(style && caption && caption->isHidden());
        for (const auto *name : {"自锁按钮", "胶囊自锁", "复选框", "开关"}) {
            style->setCurrentText(name);
            QTRY_COMPARE(caption->isVisible(), QString::fromUtf8(name).contains("自锁"));
        }
    }

    void paletteFindsLatchingSwitch()
    {
        WidgetPalette palette;
        auto *search = palette.findChild<QLineEdit *>();
        auto *tree = palette.findChild<QTreeWidget *>();
        QVERIFY(search && tree);
        const auto switches = tree->findItems("开关", Qt::MatchExactly | Qt::MatchRecursive);
        QCOMPARE(switches.size(), 1);
        auto *item = switches.first();
        for (const auto *needle : {"unmatched", "自锁", "LATCH", "ToggleSwitch"}) {
            search->setText(needle);
            QCOMPARE(item->isHidden(), search->text() == u"unmatched");
            if (!item->isHidden())
                QVERIFY(!item->parent()->isHidden());
        }
    }

    void replyWaitFieldsAndSendPreviewFollowTheCommandSettings()
    {
        auto props = replyButtonProperties();
        props.insert("commandMode", "文本");
        props.insert("waitForReply", false);
        Project project;
        project.widgets = {
            QJsonObject{{"id", "device"}, {"type", "SerialConfigCard"}},
            QJsonObject{{"id", "send"}, {"type", "PushButton"}, {"properties", props}},
            QJsonObject{{"id", "manual"}, {"type", "DataSendCard"}},
            QJsonObject{{"id", "choice"}, {"type", "ComboBox"}, {"properties", QJsonObject{{"waitForReply", true}}}},
            QJsonObject{{"id", "can"}, {"type", "CanConfigCard"},
                        {"properties", QJsonObject{{"canTransport", CanTransportMode::IsoTp}}}},
        };
        DesignScene scene;
        QString error;
        QVERIFY2(scene.loadWidgets(project.widgets, &error), qPrintable(error));
        auto *item = scene.findItem(QStringLiteral("send"));
        PropertyEditor editor;
        editor.setProject(&project);
        editor.setScene(&scene);
        editor.showItem(item);
        editor.show();
        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("发送模式")));
        auto *interval = qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("发送间隔")));
        auto *wait = qobject_cast<FluentQt::SwitchButton *>(fieldFor(&editor, QStringLiteral("等待设备回复")));
        auto *timeout = qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("回复超时(ms)")));
        auto *success = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("成功条件")));
        auto *failure = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("失败条件")));
        auto *replyCanId = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("回复报文 ID")));
        auto *canCycle = qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("循环周期(ms)")));
        auto *successText = fieldFor(&editor, QStringLiteral("成功提示"));
        auto *failureText = fieldFor(&editor, QStringLiteral("失败提示"));
        auto *notify = fieldFor(&editor, QStringLiteral("按下通知"));
        auto *command = fieldFor(&editor, QStringLiteral("发送内容"));
        auto *preview = editor.findChild<QPushButton *>(QStringLiteral("sendPreview"));
        QVERIFY(mode && interval && wait && timeout && success && failure && successText && failureText);
        QVERIFY(notify && command && preview && replyCanId && canCycle);
        auto *form = qobject_cast<QFormLayout *>(wait->parentWidget()->layout());
        QVERIFY(form && labelShown(wait->parentWidget(), QStringLiteral("操作与发送")));
        QVERIFY(editor.findChild<QToolButton *>(QStringLiteral("propertyHelp_waitForReply")));
        QVERIFY(fieldHelpTopic(u"command.reply") == FieldHelpTopic::ReplyWait);
        const QList<QWidget *> detailFields{timeout, success, failure, successText, failureText};
        QList<QWidget *> ordered{command, wait};
        ordered += detailFields;
        ordered.append(notify);
        int previous = -1;
        for (auto *field : ordered) {
            int row = -1;
            QFormLayout::ItemRole role;
            form->getWidgetPosition(field, &row, &role);
            QVERIFY(row > previous);
            previous = row;
        }
        const auto detailsHidden = [&detailFields](bool hidden) {
            return std::all_of(detailFields.cbegin(), detailFields.cend(),
                               [hidden](QWidget *field) { return field->isHidden() == hidden; });
        };
        QVERIFY(!wait->isHidden() && detailsHidden(true));
        wait->toggleChecked();
        QVERIFY(!wait->isHidden() && detailsHidden(false));
        QCOMPARE(timeout->minimum(), 10);
        QCOMPARE(timeout->maximum(), 60000);
        timeout->setValue(350);
        QCOMPARE(success->placeholderText(), QStringLiteral("如 OK，留空则收到任意回复即成功"));
        QCOMPARE(failure->placeholderText(), QStringLiteral("如 ERR，留空则不判定失败"));
        QVERIFY(replyCanId->isHidden());
        mode->setCurrentText(QStringLiteral("CAN"));
        QVERIFY(!wait->isHidden() && detailsHidden(false) && !replyCanId->isHidden());
        QCOMPARE(success->placeholderText(), QStringLiteral("如 62 F1 90"));
        QCOMPARE(failure->placeholderText(), QStringLiteral("如 7F 22"));
        canCycle->setValue(25);
        QVERIFY(wait->isHidden() && detailsHidden(true) && replyCanId->isHidden());
        canCycle->setValue(0);
        QVERIFY(!wait->isHidden() && detailsHidden(false) && !replyCanId->isHidden());
        for (const auto &unsupported : {QStringLiteral("Modbus"), QStringLiteral("S7")}) {
            mode->setCurrentText(unsupported);
            QVERIFY(wait->isHidden() && detailsHidden(true));
        }
        mode->setCurrentText(QStringLiteral("JSON"));
        QVERIFY(!wait->isHidden() && detailsHidden(false) && replyCanId->isHidden());
        QCOMPARE(success->placeholderText(), QStringLiteral("如 OK，留空则收到任意回复即成功"));
        mode->setCurrentText(QStringLiteral("文本"));
        interval->setValue(25);
        QVERIFY(wait->isHidden() && detailsHidden(true));
        interval->setValue(0);
        QVERIFY(!wait->isHidden() && detailsHidden(false));

        const auto openPreview = [&] {
            preview->click();
            return QPointer(editor.findChild<AppDialog *>(QStringLiteral("commandPreviewDialog")));
        };
        auto dialog = openPreview();
        QVERIFY(dialog);
        QVERIFY(labelShown(dialog, QStringLiteral("目标连接 device · 等待回复 350 ms")));
        dialog->reject();
        QTRY_VERIFY(dialog.isNull());

        item->setPropertyValue(QStringLiteral("commandTargetId"), DataRoute::Broadcast);
        const auto broadcast = previewCommandTarget(item->properties(), item->typeName(), project);
        QVERIFY(broadcast.routeInvalid);
        QCOMPARE(broadcast.error, QStringLiteral("等待设备回复不支持广播发送，请选择具体连接"));
        dialog = openPreview();
        QVERIFY(dialog && labelShown(dialog, broadcast.error));
        dialog->reject();
        QTRY_VERIFY(dialog.isNull());

        item->setPropertyValue(QStringLiteral("commandTargetId"), QStringLiteral("device"));
        mode->setCurrentText(QStringLiteral("HEX"));
        item->setPropertyValue(QStringLiteral("command"), QStringLiteral("AA 55 01"));
        QVERIFY(!wait->isHidden() && detailsHidden(false));
        QCOMPARE(success->placeholderText(), QStringLiteral("如 AA 55 00，留空则收到任意回复即成功"));
        QCOMPARE(failure->placeholderText(), QStringLiteral("如 AA 55 FF，留空则不判定失败"));
        for (const auto &invalid : {QStringLiteral("成功条件不是有效的 HEX 字节"), QStringLiteral("失败条件不是有效的 HEX 字节")}) {
            dialog = openPreview();
            QVERIFY(dialog);
            auto *output = dialog->findChild<QPlainTextEdit *>(QStringLiteral("commandPreviewOutput"));
            QVERIFY(output);
            QCOMPARE(output->toPlainText(), invalid);
            dialog->reject();
            QTRY_VERIFY(dialog.isNull());
            success->setText(QStringLiteral("AA 55 00"));
        }

        mode->setCurrentText(QStringLiteral("CAN"));
        item->setPropertyValue(QStringLiteral("commandTargetId"), QStringLiteral("can"));
        item->setPropertyValue(QStringLiteral("canId"), QStringLiteral("7E0"));
        item->setPropertyValue(QStringLiteral("command"), QStringLiteral("22 F1 90"));
        success->setText(QStringLiteral("62 F1 90"));
        failure->setText(QStringLiteral("7F 22"));
        dialog = openPreview();
        QVERIFY(dialog && labelShown(dialog, QStringLiteral("目标连接 can · 等待回复 350 ms · 自动匹配 ISO-TP 响应 ID")));
        dialog->reject();
        QTRY_VERIFY(dialog.isNull());
        replyCanId->setText(QStringLiteral("7EA"));
        dialog = openPreview();
        QVERIFY(dialog && labelShown(dialog, QStringLiteral("目标连接 can · 等待回复 350 ms · 回复报文 ID 0x7EA")));
        dialog->reject();
        QTRY_VERIFY(dialog.isNull());

        editor.showItem(scene.findItem(QStringLiteral("manual")));
        QVERIFY(!fieldFor(&editor, QStringLiteral("等待设备回复")));
        editor.showItem(scene.findItem(QStringLiteral("choice")));
        auto *inactive = fieldFor(&editor, QStringLiteral("等待设备回复"));
        QVERIFY(inactive && inactive->isHidden());
    }

    void numericLineEditEnterAndFocusLoss()
    {
        const auto run = [](bool clamp) {
            Project project;
            QJsonObject props{{"inputOnly", false}, {"inputType", "integer"}, {"inputMin", "0"},
                              {"inputMax", "255"}, {"inputHint", "速度范围 0–255"}, {"commandNewline", "无"},
                              {"outOfRange", clamp ? "clamp" : "reject"}};
            project.widgets = QJsonArray{QJsonObject{{"id", "entry"}, {"type", "LineEdit"}, {"properties", props}}};
            FakeLink link;
            RuntimeSurface surface;
            surface.build(project);
            auto *context = surface.context();
            context->hub()->addLink(&link, QStringLiteral("device"));
            auto *edit = surface.widgets().first()->findChild<FluentQt::LineEdit *>();
            QVERIFY(edit);
            QCOMPARE(edit->toolTip(), QStringLiteral("速度范围 0–255"));
            QSignalSpy notifications(context, &RuntimeContext::notificationRequested);

            QTest::keyClicks(edit, "300");
            QVERIFY(edit->isError());
            QTest::keyClick(edit, Qt::Key_Return);
            QCOMPARE(link.sent.size(), clamp ? 1 : 0);
            QCOMPARE(edit->text(), clamp ? QStringLiteral("255") : QStringLiteral("300"));
            QCOMPARE(edit->isError(), !clamp);
            QVERIFY(edit->toolTip().contains(QStringLiteral("255")));
            QVERIFY(edit->toolTip().contains(QStringLiteral("速度范围 0–255")));
            QCOMPARE(notifications.size(), 1);

            edit->selectAll();
            QTest::keyClicks(edit, "-1");
            QFocusEvent focusOut(QEvent::FocusOut, Qt::TabFocusReason);
            QApplication::sendEvent(edit, &focusOut);
            QCOMPARE(link.sent.size(), clamp ? 1 : 0);
            QCOMPARE(edit->text(), clamp ? QStringLiteral("0") : QStringLiteral("-1"));
            const auto value = context->inputValue(QStringLiteral("entry"));
            QCOMPARE(value.has_value(), clamp);
            if (clamp)
                QCOMPARE(value->text(), QStringLiteral("0"));

            edit->setText(QStringLiteral("1.5"));
            QTest::keyClick(edit, Qt::Key_Return);
            QVERIFY(!context->inputValue(QStringLiteral("entry")));
            QCOMPARE(link.sent.size(), clamp ? 1 : 0);
            edit->setText(QStringLiteral("255"));
            QTest::keyClick(edit, Qt::Key_Return);
            QCOMPARE(link.sent.size(), clamp ? 2 : 1);
            QCOMPARE(link.sent.last(), QByteArray("255"));
        };
        run(false);
        run(true);
    }

    void numericLineEditButtonAndPeriodicRead()
    {
        Project project;
        const QJsonObject inputs{{"inputType", "integer"}, {"inputOnly", true}, {"text", "4294967295"},
                                 {"inputMax", "4294967295"}, {"outOfRange", "clamp"}};
        const QJsonObject sender{{"commandTargetId", "device"}, {"commandMode", "文本"}, {"commandTemplate", "{n}"},
                                 {"commandNewline", "无"}, {"sendIntervalMs", 30},
                                 {"commandInputs", QJsonArray{QJsonObject{{"inputId", "entry"}, {"variable", "n"}}}}};
        project.widgets = QJsonArray{QJsonObject{{"id", "entry"}, {"type", "LineEdit"}, {"properties", inputs}},
                                     QJsonObject{{"id", "sender"}, {"type", "PushButton"}, {"properties", sender}}};
        RuntimeSurface surface;
        FakeLink link;
        surface.build(project);
        auto *context = surface.context();
        context->hub()->addLink(&link, QStringLiteral("device"));
        const auto widgets = surface.widgets();
        auto *edit = widgets.first()->findChild<FluentQt::LineEdit *>();
        auto *button = widgets.last()->findChild<QPushButton *>();
        QVERIFY(edit && button);

        edit->setText(QStringLiteral("4294967296"));
        button->click();
        auto *timer = context->periodicSender();
        QVERIFY(timer->running(QStringLiteral("sender")));
        QCOMPARE(link.sent.first(), QByteArray("4294967295"));
        QCOMPARE(edit->text(), QStringLiteral("4294967295"));
        QVERIFY(!edit->isError());

        edit->setText(QStringLiteral("1.5"));
        const auto sent = link.sent.size();
        QTRY_VERIFY(!timer->tasks().first().inputError.isEmpty());
        QCOMPARE(link.sent.size(), sent);
        QVERIFY(edit->isError());
        edit->setText(QStringLiteral("3000000000"));
        QTRY_VERIFY(link.sent.size() > sent);
        QCOMPARE(link.sent.last(), QByteArray("3000000000"));
        QVERIFY(timer->tasks().first().inputError.isEmpty());
        button->click();
        QVERIFY(!timer->running(QStringLiteral("sender")));
    }

    void numericLineEditCommitsParameterWithoutStaleReads()
    {
        Project project;
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "Speed"}, {"initialValue", 10}}}}};
        const QJsonObject bounds{{"inputType", "decimal"}, {"inputMin", "0"}, {"inputMax", "255.25"},
                                 {"parameterName", "Speed"}};
        auto clamp = bounds;
        clamp.insert("outOfRange", "clamp");
        project.widgets = QJsonArray{QJsonObject{{"id", "reject"}, {"type", "LineEdit"}, {"properties", bounds}},
                                     QJsonObject{{"id", "clamp"}, {"type", "LineEdit"}, {"properties", clamp}}};
        RuntimeSurface surface;
        surface.build(project);
        auto *context = surface.context();
        auto *data = context->projectData();
        QSignalSpy changes(data, &ProjectData::valuesChanged);
        const auto widgets = surface.widgets();
        auto *rejectEdit = widgets.first()->findChild<FluentQt::LineEdit *>();
        auto *clampEdit = widgets.last()->findChild<FluentQt::LineEdit *>();
        QVERIFY(rejectEdit && clampEdit);
        QCOMPARE(rejectEdit->text(), QStringLiteral("10"));
        QTest::keyClick(rejectEdit, Qt::Key_End);
        rejectEdit->selectAll();
        QTest::keyClicks(rejectEdit, "12.5");
        QTest::keyClick(rejectEdit, Qt::Key_Return);
        QCOMPARE(data->sample(QStringLiteral("Speed")).value.toDouble(), 12.5);
        QCOMPARE(changes.size(), 1);
        QFocusEvent focusOut(QEvent::FocusOut, Qt::TabFocusReason);
        QApplication::sendEvent(rejectEdit, &focusOut);
        QCOMPARE(changes.size(), 1);
        QCOMPARE(context->inputValue(QStringLiteral("reject"))->text(), QStringLiteral("12.5"));

        rejectEdit->selectAll();
        QTest::keyClicks(rejectEdit, "256");
        QApplication::sendEvent(rejectEdit, &focusOut);
        const auto rejected = data->sample(QStringLiteral("Speed"));
        QCOMPARE(rejected.quality, DataQuality::Invalid);
        QCOMPARE(rejected.value.toDouble(), 12.5);
        QCOMPARE(rejectEdit->text(), QStringLiteral("256"));
        QVERIFY(rejectEdit->isError());
        QVERIFY(!context->inputValue(pointInputId(QStringLiteral("Speed"))));
        QVERIFY(!context->inputValue(QStringLiteral("reject")));
        QCOMPARE(changes.size(), 2);
        QTest::keyClick(rejectEdit, Qt::Key_Return);
        QCOMPARE(changes.size(), 2);

        clampEdit->selectAll();
        QTest::keyClicks(clampEdit, "300");
        QTest::keyClick(clampEdit, Qt::Key_Return);
        QCOMPARE(changes.size(), 3);
        QCOMPARE(data->sample(QStringLiteral("Speed")).quality, DataQuality::Current);
        QCOMPARE(clampEdit->text(), QStringLiteral("255.25"));
        QCOMPARE(context->inputValue(QStringLiteral("clamp"))->text(), QStringLiteral("255.25"));
        QVERIFY(!clampEdit->isError());
        QVERIFY(clampEdit->toolTip().contains(QStringLiteral("255.25")));
        QVERIFY(!context->inputValue(QStringLiteral("reject")));
    }

    void numericLineEditKeepsAdjacentIntegerParameterValues()
    {
        Project project;
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "Counter"}, {"initialValue", 0}}}}};
        const QJsonObject properties{{"inputType", "integer"}, {"parameterName", "Counter"}};
        project.widgets = QJsonArray{QJsonObject{{"id", "counter"}, {"type", "LineEdit"}, {"properties", properties}}};
        RuntimeSurface surface;
        surface.build(project);
        auto *context = surface.context();
        auto *data = context->projectData();
        const QString parameter = QStringLiteral("Counter");
        QVERIFY(data->setParameter(parameter, QStringLiteral("9007199254740992")));
        QCOMPARE(data->sample(parameter).value.typeId(), int(QMetaType::Double));

        auto *edit = surface.widgets().first()->findChild<FluentQt::LineEdit *>();
        QVERIFY(edit);
        QSignalSpy changes(data, &ProjectData::valuesChanged);
        const auto commit = [&](const QString &text) {
            edit->setText(text);
            QTest::keyClick(edit, Qt::Key_Return);
        };
        const auto accepted = [&](const QString &text, QMetaType::Type type) {
            const auto before = changes.size();
            commit(text);
            QCOMPARE(changes.size(), before + 1);
            const auto sample = data->sample(parameter);
            QCOMPARE(sample.quality, DataQuality::Current);
            QCOMPARE(sample.value.typeId(), int(type));
            QCOMPARE(edit->text(), text);
            const auto point = context->inputValue(pointInputId(parameter));
            const auto widget = context->inputValue(QStringLiteral("counter"));
            QVERIFY(point && widget);
            QCOMPARE(point->text(), text);
            QCOMPARE(widget->text(), text);
        };
        accepted(QStringLiteral("9007199254740993"), QMetaType::LongLong);
        accepted(QStringLiteral("9007199254740992"), QMetaType::LongLong);
        accepted(QStringLiteral("-9223372036854775808"), QMetaType::LongLong);
        accepted(QStringLiteral("18446744073709551615"), QMetaType::ULongLong);

        commit(QStringLiteral("18446744073709551616"));
        QCOMPARE(data->sample(parameter).quality, DataQuality::Invalid);
        QCOMPARE(data->sample(parameter).value.toULongLong(), std::numeric_limits<quint64>::max());
        QVERIFY(!context->inputValue(pointInputId(parameter)));
        QVERIFY(!context->inputValue(QStringLiteral("counter")));
        accepted(QStringLiteral("18446744073709551614"), QMetaType::ULongLong);
        commit(QStringLiteral("-9223372036854775809"));
        QCOMPARE(data->sample(parameter).quality, DataQuality::Invalid);
        QVERIFY(!context->inputValue(pointInputId(parameter)));
    }

    void numericLineEditDesignerShowsAndChecksBounds()
    {
        CanvasItem input(QStringLiteral("LineEdit"), {}, QStringLiteral("entry"));
        PropertyEditor editor;
        editor.showItem(&input);
        auto *type = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("输入类型")));
        auto *lower = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("输入下限")));
        auto *upper = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("输入上限")));
        auto *action = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("超范围处理")));
        auto *hint = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("输入提示")));
        QVERIFY(type && lower && upper && action && hint);
        QCOMPARE(type->currentData().toString(), QStringLiteral("text"));
        QVERIFY(lower->isHidden() && upper->isHidden() && action->isHidden());
        QVERIFY(!hint->isHidden());

        type->setCurrentIndex(type->findData(QStringLiteral("integer")));
        QVERIFY(!lower->isHidden() && !upper->isHidden() && !action->isHidden());
        QCOMPARE(action->currentData().toString(), QStringLiteral("reject"));
        action->setCurrentIndex(action->findData(QStringLiteral("clamp")));
        lower->setText(QStringLiteral("3000000001"));
        upper->setText(QStringLiteral("3000000000"));
        auto issues = widgetConfigurationIssues(input.toJson(), {});
        QCOMPARE(issues.size(), 1);
        QCOMPARE(issues.first().slot, QStringLiteral("inputMax"));
        upper->setText(QStringLiteral("4294967295"));
        QVERIFY(widgetConfigurationIssues(input.toJson(), {}).isEmpty());
        QCOMPARE(input.propertyValue(QStringLiteral("inputMax")).toString(), QStringLiteral("4294967295"));
        QCOMPARE(input.propertyValue(QStringLiteral("outOfRange")).toString(), QStringLiteral("clamp"));
        type->setCurrentIndex(type->findData(QStringLiteral("text")));
        QVERIFY(lower->isHidden() && upper->isHidden() && action->isHidden());
    }

    void oldInputsKeepReturnSendingDisabled()
    {
        const QList<QJsonObject> oldFlags{{}, {{"sendOnEnter", false}}, {{"readOnly", true}, {"sendOnEnter", true}}};
        for (auto properties : oldFlags) {
            properties.insert("text", "STOP");
            Project project;
            QVERIFY(Project::fromJson({{"version", "1.2"}, {"widgets", QJsonArray{QJsonObject{
                {"id", "input"}, {"type", "LineEdit"}, {"properties", properties},
                {"binding", QJsonObject{{"key", "rpm"}}}}}}}, &project, nullptr));
            RuntimeSurface surface;
            FakeLink link;
            surface.build(project, true);
            surface.context()->hub()->addLink(&link, "device");
            auto *input = surface.findChild<HmiWidget *>(QStringLiteral("LineEdit"));
            QVERIFY(input);
            auto *line = input->findChild<QLineEdit *>();
            QVERIFY(line);
            QCOMPARE(line->isReadOnly(), properties.value("readOnly").toBool());
            QVERIFY(input->properties().value("inputOnly").toBool());
            link.inject("rpm=77\n");
            QCOMPARE(line->text(), line->isReadOnly() ? QStringLiteral("77") : QStringLiteral("STOP"));
            QVERIFY(QMetaObject::invokeMethod(line, "returnPressed", Qt::DirectConnection));
            QVERIFY(link.sent.isEmpty());
        }
    }

    void serialCardAcceptsCustomBaudRates()
    {
        CanvasItem card("SerialConfigCard", {}, "serial");
        PropertyEditor editor;
        editor.showItem(&card);
        auto *defaultBaud = qobject_cast<FluentQt::EditableComboBox *>(fieldFor(&editor, QStringLiteral("默认波特率")));
        QVERIFY(defaultBaud);
        QCOMPARE(defaultBaud->text(), QStringLiteral("115200"));
        defaultBaud->setCurrentIndex(defaultBaud->findText(QStringLiteral("9600")));
        QCOMPARE(card.propertyValue(QStringLiteral("defaultBaud")).toString(), QStringLiteral("9600"));
        defaultBaud->selectAll();
        QTest::keyClicks(defaultBaud, "250000");
        QCOMPARE(card.propertyValue(QStringLiteral("defaultBaud")).toString(), QStringLiteral("250000"));
        defaultBaud->setText(QStringLiteral("0"));
        QCOMPARE(card.propertyValue(QStringLiteral("defaultBaud")).toString(), QStringLiteral("250000"));

        Project project;
        project.widgets = {card.toJson()};
        PreviewPage preview;
        preview.setProject(project);
        auto *run = buttonFor(&preview, QStringLiteral("运行预览"));
        QVERIFY(run);
        run->click();
        auto *surface = preview.findChild<RuntimeSurface *>();
        QVERIFY(surface);
        auto *baud = surface->findChild<FluentQt::EditableComboBox *>(QStringLiteral("serialBaud"));
        auto *port = surface->findChild<FluentQt::ComboBox *>(QStringLiteral("serialPort"));
        auto *link = surface->findChild<SerialLink *>();
        auto *connectButton = buttonFor(surface, QStringLiteral("连接"));
        QVERIFY(baud && port && link && connectButton);
        QCOMPARE(baud->text(), QStringLiteral("250000"));
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString missingPort = temp.filePath(QStringLiteral("missing-serial-port"));
        port->addItem(missingPort, {}, missingPort);
        port->setCurrentIndex(port->findData(missingPort));

        QSignalSpy notices(surface->context(), &RuntimeContext::notificationRequested);
        baud->clear();
        connectButton->click();
        QCOMPARE(notices.size(), 1);
        QCOMPARE(notices.first().at(2).toString(), NotifyType::Warning);
        QVERIFY(!link->description().contains(missingPort));

        QTest::keyClicks(baud, "500000");
        QVERIFY(baud->hasAcceptableInput());
        QCOMPARE(baud->currentIndex(), -1);
        connectButton->click();
        QCOMPARE(link->description(), missingPort + QStringLiteral(" @ 500000"));
        QVERIFY(!link->isConnected());

        baud->clear();
        port->setCurrentIndex(port->findData(QStringLiteral("virtual:A")));
        QVERIFY(!baud->isEnabled());
        connectButton->click();
        QVERIFY(link->isConnected());
        QCOMPARE(run->text(), QStringLiteral("停止预览"));
        run->click();
    }

    void virtualSerialPortsPairWithinOneProjectAndDropOldWrites()
    {
        CommHub project;
        CommHub separateProject;
        SerialLink a(nullptr, project.virtualSerialPair());
        SerialLink b(nullptr, project.virtualSerialPair());
        SerialLink unpaired(nullptr, separateProject.virtualSerialPair());
        SerialSettings left;
        left.portName = QStringLiteral("virtual:A");
        SerialSettings right;
        right.portName = QStringLiteral("virtual:B");
        QVERIFY(a.open(left));
        QVERIFY(unpaired.open(right));
        QVERIFY(!a.canSend());
        QVERIFY(!b.open(left));
        QVERIFY(b.open(right));
        QSignalSpy receives(&b, &Link::rawReceived);
        QVERIFY(a.send("rpm=1800\n"));
        QTRY_COMPARE(receives.size(), 1);
        QVERIFY(receives.first().first().toByteArray().contains("rpm=1800"));
        QVERIFY(a.send("old\n"));
        const auto epoch = a.sendSession({});
        a.close();
        QVERIFY(!b.canSend());
        QVERIFY(a.open(left));
        QVERIFY(a.sendSession({}) != epoch);
        QCOMPARE(a.sendSession({}), b.sendSession({}));
        QVERIFY(a.send("rpm=2300\n"));
        QTRY_COMPARE(receives.size(), 2);
        QVERIFY(receives.last().first().toByteArray().contains("rpm=2300"));
    }

    void periodicSendUsesTheConfirmedTemplateAndStopsOnClickOrDisconnect()
    {
        Project project;
        const QJsonObject config{{"header", "A5"}, {"footer", "0D"}, {"checksum", "异或"},
                                 {"fields", QJsonArray{QJsonValue(QJsonArray{"rpm", 0, 2, "uint16", "小端(LE)"})}}};
        project.frameTemplates.insert("speed", FrameTemplates::Entry{"Speed", {"hex", config}, {}}.toJson());
        project.frameTemplates.insert("line", FrameTemplates::Entry{"Line", {"line",
            {{"encoding", "gbk"}, {"terminator", "\r"}}}, {}}.toJson());
        const QJsonObject send{{"commandMode", "HEX"}, {"commandTargetId", "device"},
                               {"sendIntervalMs", 40}, {FrameTemplates::SendId, "speed"}};
        const QJsonObject manual{{"commandMode", "文本"}, {"commandTargetId", "device"},
                                 {"sendIntervalMs", 60}, {FrameTemplates::SendId, "line"}};
        auto buttonProps = send;
        buttonProps.insert("text", "Start RPM");
        buttonProps.insert("confirmBeforeSend", true);
        buttonProps.insert(FrameTemplates::SendFieldsEnabled, true);
        buttonProps.insert(FrameTemplates::SendBindings, QJsonArray{QJsonObject{{"field", "rpm"}, {"inputId", "rpm"}}});
        project.widgets = QJsonArray{
            QJsonObject{{"id", "rpm"}, {"type", "LineEdit"}, {"properties", QJsonObject{{"inputOnly", true}}}},
            QJsonObject{{"id", "start"}, {"type", "PushButton"}, {"properties", buttonProps}},
            QJsonObject{{"id", "card"}, {"type", "DataSendCard"}, {"properties", manual}}};
        QCOMPARE(project.toJson().value("version").toString(), QStringLiteral("1.3"));

        FakeLink device;
        RuntimeSurface surface;
        surface.build(project);
        surface.context()->hub()->addLink(&device, QStringLiteral("device"));
        const auto controls = surface.widgets();
        auto *input = controls.at(0)->findChild<QLineEdit *>();
        auto *button = controls.at(1)->findChild<QPushButton *>();
        auto *cardInput = controls.at(2)->findChild<QLineEdit *>();
        auto *cardButton = controls.at(2)->findChild<QPushButton *>();
        const auto confirmation = [&surface] {
            return surface.findChild<AppDialog *>(QStringLiteral("sendConfirmationDialog"));
        };
        input->setText(QStringLiteral("1500"));
        QTest::qWait(80);
        QVERIFY(device.sent.isEmpty());
        button->click();
        QVERIFY(confirmation());
        QVERIFY(device.sent.isEmpty());
        input->setText(QStringLiteral("2300"));
        confirmation()->yesButton()->click();
        QTRY_VERIFY(device.sent.size() >= 2);
        const auto firstFrame = QByteArray::fromHex("A5DC057C0D");
        QCOMPARE(device.sent.front(), firstFrame);
        QCOMPARE(device.sent.back(), QByteArray::fromHex("A5FC08510D"));
        const auto lastValidCount = device.sent.size();
        auto *sender = surface.context()->periodicSender();
        input->clear();
        QTRY_VERIFY(!sender->tasks().first().inputError.isEmpty());
        QCOMPARE(device.sent.size(), lastValidCount);
        input->setText(QStringLiteral("1500"));
        QTRY_VERIFY(device.sent.size() > lastValidCount);
        QCOMPARE(device.sent.back(), firstFrame);
        QVERIFY(sender->tasks().first().inputError.isEmpty());
        QCOMPARE(button->text(), QStringLiteral("停止周期发送"));
        button->click();
        const auto sent = device.sent.size();
        QTest::qWait(90);
        QCOMPARE(device.sent.size(), sent);
        QCOMPARE(button->text(), QStringLiteral("Start RPM"));

        cardInput->setText(QStringLiteral("开"));
        device.busy = true;
        cardButton->click();
        QCOMPARE(cardButton->text(), QStringLiteral("取消启动"));
        QTest::qWait(80);
        QCOMPARE(device.sent.size(), sent);
        device.busy = false;
        QTRY_VERIFY(device.sent.size() >= sent + 2);
        QCOMPARE(device.sent.last(), QByteArray::fromHex("BFAA0D"));
        QVERIFY(cardInput->isEnabled());
        cardInput->setText(QStringLiteral("关"));
        QVERIFY(QMetaObject::invokeMethod(cardInput, "returnPressed"));
        QVERIFY(sender->running(QStringLiteral("card")));
        QTRY_COMPARE(device.sent.last(), QByteArray::fromHex("B9D80D"));
        device.setConnected(false);
        QCOMPARE(cardButton->text(), QStringLiteral("开始周期发送"));
        QVERIFY(cardInput->isEnabled());
        const auto disconnected = device.sent.size();
        device.setConnected(true);
        QTest::qWait(90);
        QCOMPARE(device.sent.size(), disconnected);

        cardButton->click();
        QTRY_VERIFY(device.sent.size() > disconnected);
        surface.context()->setActive(false);
        const auto stopped = device.sent.size();
        QTest::qWait(90);
        QCOMPARE(device.sent.size(), stopped);
    }

    void modbusWriteListUsesCurrentInputsInOneConfirmedFrame()
    {
        const QStringList ids{QStringLiteral("Kp"), QStringLiteral("Ki"), QStringLiteral("Kd")};
        const QStringList values{QStringLiteral("1.5"), QStringLiteral("0.25"), QStringLiteral("0.0625")};
        Project project;
        project.canvasWidth = 720;
        project.canvasHeight = 430;
        for (qsizetype i = 0; i < ids.size(); ++i) {
            const QString title = i == 0 ? QStringLiteral("比例系数") : QString();
            project.widgets.append(QJsonObject{{"id", ids.at(i)}, {"type", "LineEdit"},
                {"geometry", QJsonObject{{"x", 20}, {"y", 20 + int(i) * 44}, {"w", 160}, {"h", 36}}},
                {"properties", QJsonObject{{"text", "0"}, {"title", title}, {"inputOnly", true}}}});
        }
        project.widgets.append(QJsonObject{{"id", "send"}, {"type", "PushButton"},
            {"geometry", QJsonObject{{"x", 20}, {"y", 160}, {"w", 160}, {"h", 36}}},
            {"properties", QJsonObject{{"commandMode", "Modbus"}, {"mbFunc", "16 写多个寄存器"},
                                       {"mbAddress", 100}, {"commandTargetId", "serial"}, {"confirmBeforeSend", true}}}});
        project.widgets.append(QJsonObject{{"id", "serial"}, {"type", "SerialConfigCard"},
            {"geometry", QJsonObject{{"x", 205}, {"y", 20}, {"w", 350}, {"h", 240}}},
            {"properties", QJsonObject{{"defaultParser", "modbus"}}}});

        QString error;
        DesignScene scene;
        QVERIFY2(scene.loadWidgets(project.widgets, &error), qPrintable(error));
        PropertyEditor editor;
        editor.setScene(&scene);
        editor.resize(680, 640);
        editor.showItem(scene.findItem(QStringLiteral("send")));
        editor.show();
        auto *open = qobject_cast<QPushButton *>(fieldFor(&editor, QStringLiteral("发送配置")));
        QVERIFY(open && open->isVisible());
        open->click();
        auto listDialog = QPointer(editor.findChild<AppDialog *>());
        QVERIFY(listDialog);
        auto *table = listDialog->findChild<QTableWidget *>(QStringLiteral("commandInputsTable"));
        QVERIFY(table);
        for (qsizetype i = 0; i < ids.size(); ++i) {
            QVERIFY(addExistingCommandInput(listDialog, ids.at(i)));
            auto *type = table->cellWidget(int(i), 1)->findChild<FluentQt::ComboBox *>();
            QVERIFY(type);
            const int typeIndex = type->findData(QStringLiteral("float32"));
            QVERIFY(typeIndex >= 0);
            type->setCurrentIndex(typeIndex);
        }
        auto *firstType = table->cellWidget(0, 1)->findChild<FluentQt::ComboBox *>();
        QCOMPARE(firstType->count(), CommandEncoder::dataTypes().size());
        firstType->setCurrentText(QStringLiteral("uint64"));
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("100–103"));
        QCOMPARE(table->item(1, 2)->text(), QStringLiteral("104–105"));
        bool hasExtendedOrder = false;
        for (auto *box : listDialog->findChildren<FluentQt::ComboBox *>()) {
            if (box->findData(QStringLiteral("小端字节交换(DC BA)")) >= 0) {
                QCOMPARE(box->count(), 4);
                QVERIFY(box->isVisible());
                hasExtendedOrder = true;
            }
        }
        QVERIFY(hasExtendedOrder);
        firstType->setCurrentText(QStringLiteral("float32"));
        listDialog->yesButton()->click();
        QTRY_VERIFY(listDialog.isNull());
        project.widgets = scene.widgetsJson();
        QVERIFY2(Project::fromJson(project.toJson(), &project, &error), qPrintable(error));

        auto *preview = editor.findChild<QPushButton *>(QStringLiteral("sendPreview"));
        QVERIFY(preview);
        preview->click();
        auto previewDialog = QPointer(editor.findChild<AppDialog *>(QStringLiteral("commandPreviewDialog")));
        QVERIFY(previewDialog);
        auto *output = previewDialog->findChild<QPlainTextEdit *>(QStringLiteral("commandPreviewOutput"));
        QVERIFY(output && output->toPlainText().contains(QStringLiteral("Kd = 0 (float32 · 地址 104)")));
        previewDialog->yesButton()->click();
        QTRY_VERIFY(previewDialog.isNull());
        editor.close();

        FakeLink link;
        link.setConnectionId(QStringLiteral("serial"));
        QVERIFY(link.setParser(QStringLiteral("modbus"), {}));
        RuntimeSurface runtime;
        runtime.build(project);
        runtime.context()->hub()->addLink(&link);
        runtime.show();
        QApplication::processEvents();
        QMap<QString, QLineEdit *> inputs;
        QPushButton *send = nullptr;
        for (auto *widget : runtime.widgets()) {
            const QString id = widget->property("fhmiWidgetId").toString();
            if (id == QLatin1String("send"))
                send = widget->findChild<QPushButton *>();
            else if (ids.contains(id)) {
                auto *input = widget->findChild<QLineEdit *>();
                auto *title = widget->findChild<QLabel *>(QStringLiteral("hmiInputTitle"));
                QVERIFY(input && title);
                const bool hasTitle = id == QLatin1String("Kp");
                QCOMPARE(title->isVisible(), hasTitle);
                if (hasTitle) {
                    QCOMPARE(title->text(), QStringLiteral("比例系数"));
                    QVERIFY(title->geometry().right() < input->geometry().left());
                }
                inputs.insert(id, input);
            }
        }
        QVERIFY(send);
        for (qsizetype i = 0; i < ids.size(); ++i) {
            auto *input = inputs.value(ids.at(i));
            QVERIFY(input);
            input->setText(values.at(i));
            QTest::keyClick(input, Qt::Key_Return);
        }
        QVERIFY(link.sent.isEmpty());

        QSignalSpy notices(runtime.context(), &RuntimeContext::notificationRequested);
        auto *integral = inputs.value(QStringLiteral("Ki"));
        integral->setText(QStringLiteral("invalid"));
        send->click();
        QVERIFY(link.sent.isEmpty());
        QCOMPARE(notices.size(), 1);
        QVERIFY(notices.first().at(1).toString().contains(QStringLiteral("Ki")));
        integral->setText(values.at(1));
        send->click();
        auto confirmation = QPointer(runtime.findChild<AppDialog *>(QStringLiteral("sendConfirmationDialog")));
        QVERIFY(confirmation && link.sent.isEmpty());
        auto *summary = confirmation->findChild<QPlainTextEdit *>(QStringLiteral("sendConfirmationDetails"));
        QVERIFY(summary);
        QCOMPARE(summary->toPlainText(), QStringLiteral("比例系数 = 1.5\nKi = 0.25\nKd = 0.0625"));
        integral->setText(QStringLiteral("99")); // Confirm the values shown, even if an input changes.
        confirmation->yesButton()->click();
        QTRY_VERIFY(confirmation.isNull());
        const auto payload = QByteArray::fromHex("0110006400060c3fc000003e8000003d800000");
        QCOMPARE(link.sent, QList<QByteArray>{payload + modbusCrc(payload)});
    }

    void buttonSendsValuesFromExistingAndNewDropdowns()
    {
        Project project;
        project.enumTables = {{"modes", "10=Manual\n42=Automatic"}};
        project.widgets = {
            QJsonObject{{"id", "send"}, {"type", "PushButton"},
                        {"geometry", QJsonObject{{"x", 20}, {"y", 75}, {"w", 160}, {"h", 36}}},
                        {"properties", QJsonObject{{"commandMode", "文本"}, {"commandTargetId", "serial"},
                                                   {"commandNewline", "\\n"}}}},
            QJsonObject{{"id", "mode"}, {"type", "ComboBox"},
                        {"geometry", QJsonObject{{"x", 20}, {"y", 25}, {"w", 180}, {"h", 36}}},
                        {"properties", QJsonObject{{"enumTable", "modes"}, {"currentIndex", 1}}}},
            QJsonObject{{"id", "serial"}, {"type", "SerialConfigCard"},
                        {"geometry", QJsonObject{{"x", 215}, {"y", 20}, {"w", 360}, {"h", 230}}}}};
        QTemporaryDir directory;
        const QString path = directory.filePath(QStringLiteral("dropdown-inputs.uidp"));
        QString error;
        QVERIFY2(project.save(path, &error), qPrintable(error));
        DesignerPage page;
        QVERIFY(page.openProject(path));
        auto *scene = page.findChild<DesignScene *>();
        auto *editor = page.findChild<PropertyEditor *>();
        QVERIFY(scene && editor);
        page.resize(1150, 780);
        page.show();
        scene->selectIds({QStringLiteral("send")});
        QApplication::processEvents();
        const auto before = page.snapshot().toJson();
        const auto editSend = [&] {
            auto *open = qobject_cast<QPushButton *>(fieldFor(editor, QStringLiteral("发送配置")));
            if (open)
                open->click();
            return QPointer(page.findChild<AppDialog *>(QStringLiteral("frameTemplateEditor")));
        };
        auto dialog = editSend();
        QVERIFY(dialog && addExistingCommandInput(dialog, QStringLiteral("mode")));
        auto *newDropdown = dialog->findChild<QPushButton *>(QStringLiteral("newCommandDropdown"));
        QVERIFY(newDropdown && newDropdown->isVisible());
        newDropdown->click();
        auto *preview = dialog->findChild<QPlainTextEdit *>(QStringLiteral("frameTemplatePreview"));
        QVERIFY(preview);
        QCOMPARE(preview->toPlainText(), QStringLiteral("p1=42,p2=0\\n"));
        QCOMPARE(page.snapshot().toJson(), before);
        dialog->cancelButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(page.snapshot().toJson(), before);

        dialog = editSend();
        QVERIFY(dialog && addExistingCommandInput(dialog, QStringLiteral("mode")));
        dialog->findChild<QPushButton *>(QStringLiteral("newCommandDropdown"))->click();
        dialog->yesButton()->click();
        QTRY_VERIFY(dialog.isNull());
        const auto rows = CommandEncoder::commandInputs(scene->findItem(QStringLiteral("send"))->properties());
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.first().inputId, QStringLiteral("mode"));
        const auto *created = scene->findItem(rows.last().inputId);
        QVERIFY(created);
        QCOMPARE(created->typeName(), QStringLiteral("ComboBox"));
        QVERIFY(!created->propertyValue(QStringLiteral("sendOnSelect")).toBool());
        const auto after = page.snapshot().toJson();
        page.undo();
        QCOMPARE(page.snapshot().toJson(), before);
        page.redo();
        QCOMPARE(page.snapshot().toJson(), after);
        QVERIFY(page.save());
        Project reopened;
        QVERIFY2(Project::load(path, &reopened, &error), qPrintable(error));
        page.close();

        FakeLink link;
        link.setConnectionId(QStringLiteral("serial"));
        QVERIFY(link.setParser(QStringLiteral("line"), {}));
        RuntimeSurface runtime;
        runtime.build(reopened);
        runtime.context()->hub()->addLink(&link);
        QMap<QString, HmiWidget *> widgets;
        for (auto *widget : runtime.widgets())
            widgets.insert(widget->property("fhmiWidgetId").toString(), widget);
        auto *button = widgets.value(QStringLiteral("send"))->findChild<QPushButton *>();
        auto *mode = widgets.value(QStringLiteral("mode"))->findChild<FluentQt::ComboBox *>();
        auto *option = widgets.value(rows.last().inputId)->findChild<FluentQt::ComboBox *>();
        QVERIFY(button && mode && option);
        mode->setCurrentIndex(0);
        option->setCurrentIndex(1);
        QVERIFY(link.sent.isEmpty());
        button->click();
        QCOMPARE(link.sent, QList<QByteArray>{QByteArray("p1=10,p2=1\n")});
        link.sent.clear();
        widgets.value(QStringLiteral("mode"))->applyBoundValue(99, {});
        button->click();
        QVERIFY(link.sent.isEmpty());
    }

    void commandInputListCreatesInputsOnlyWhenApplied()
    {
        const QJsonObject button{{"id", "send"}, {"type", "PushButton"}, {"tabIndex", 1},
            {"geometry", QJsonObject{{"x", 20}, {"y", 70}, {"w", 160}, {"h", 36}}},
            {"properties", QJsonObject{{"commandMode", "文本"}, {"confirmBeforeSend", true}}}};
        const QJsonObject existing{{"id", "existing"}, {"type", "LineEdit"}, {"tabIndex", 1},
            {"geometry", QJsonObject{{"x", 20}, {"y", 116}, {"w", 200}, {"h", 36}}},
            {"properties", QJsonObject{{"inputOnly", true}, {"text", "258"}}}};
        Project project;
        project.widgets = {QJsonObject{{"id", "tabs"}, {"type", "TabWidget"},
            {"geometry", QJsonObject{{"x", 10}, {"y", 10}, {"w", 600}, {"h", 340}}},
            {"properties", QJsonObject{{"tabNames", "A\nB"}, {"currentTab", 1}}},
            {"children", QJsonArray{button, existing}}}};
        QTemporaryDir directory;
        QString error;
        const QString path = directory.filePath(QStringLiteral("write-list.uidp"));
        QVERIFY2(project.save(path, &error), qPrintable(error));
        DesignerPage page;
        QVERIFY(page.openProject(path));
        auto *scene = page.findChild<DesignScene *>();
        auto *editor = page.findChild<PropertyEditor *>();
        QVERIFY(scene && editor);
        page.resize(1200, 800);
        page.show();
        scene->selectIds({QStringLiteral("send")});
        QApplication::processEvents();
        const auto before = page.snapshot().toJson();
        const auto editSend = [&] {
            QPushButton *button = nullptr;
            if (QTest::qWaitFor([&] {
                for (auto *edit : editor->findChildren<QPushButton *>(QStringLiteral("editFrameTemplate"))) {
                    if (edit->isVisible()) {
                        button = edit;
                        return true;
                    }
                }
                return false;
            }))
                button->click();
            return QPointer(page.findChild<AppDialog *>(QStringLiteral("frameTemplateEditor")));
        };
        const auto click = [](AppDialog *dialog, const QString &label) {
            for (auto *button : dialog->findChildren<QAbstractButton *>()) {
                if (button->text() == label || button->accessibleName() == label) {
                    button->click();
                    return true;
                }
            }
            return false;
        };
        auto dialog = editSend();
        QVERIFY(dialog && click(dialog, QStringLiteral("新建输入框")));
        dialog->cancelButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(page.snapshot().toJson(), before);
        QVERIFY(!page.canUndo());

        dialog = editSend();
        QVERIFY(dialog && addExistingCommandInput(dialog, QStringLiteral("existing")));
        QVERIFY(click(dialog, QStringLiteral("新建输入框")));
        auto *table = dialog->findChild<QTableWidget *>(QStringLiteral("commandInputsTable"));
        auto *expression = dialog->findChild<QPlainTextEdit *>(QStringLiteral("frameTemplateExpression"));
        auto *preview = dialog->findChild<QPlainTextEdit *>(QStringLiteral("frameTemplatePreview"));
        QVERIFY(table && expression && preview);
        QCOMPARE(table->rowCount(), 2);
        QCOMPARE(table->columnCount(), 2);
        QCOMPARE(expression->toPlainText(), QStringLiteral("p1={p1},p2={p2}"));
        expression->setPlainText(QStringLiteral("KP={p1}\nKI="));
        expression->moveCursor(QTextCursor::End);
        auto *insert = dialog->findChild<FluentQt::DropDownPushButton *>(QStringLiteral("insertFrameVariable"));
        QVERIFY(insert && insert->menu());
        auto *token = insert->menu()->findChildren<QAction *>().last();
        QCOMPARE(token->data().toString(), QStringLiteral("{p2}"));
        token->trigger();
        QCOMPARE(expression->toPlainText(), QStringLiteral("KP={p1}\nKI={p2}"));
        QCOMPARE(preview->toPlainText(), QStringLiteral("KP=258\\nKI=2\\r\\n"));
        QVERIFY(click(dialog, QStringLiteral("自动生成")));
        QCOMPARE(page.snapshot().toJson(), before);
        dialog->yesButton()->click();
        QTRY_VERIFY(dialog.isNull());
        const QString templateKey = QStringLiteral("commandTemplate");
        const QString inputsKey = QStringLiteral("commandInputs");
        const auto selected = [&] { return scene->findItem(QStringLiteral("send")); };
        QCOMPARE(selected()->propertyValue(templateKey).toString(), QStringLiteral("p1={p1},p2={p2}"));
        const auto rows = selected()->propertyValue(inputsKey).toArray();
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).toObject().value(QStringLiteral("inputId")).toString(), QStringLiteral("existing"));
        const auto *created = scene->findItem(rows.at(1).toObject().value(QStringLiteral("inputId")).toString());
        QVERIFY(created && created->propertyValue(QStringLiteral("inputOnly")).toBool());
        QCOMPARE(created->containerParent(), selected()->containerParent());
        QCOMPARE(created->tabIndex(), selected()->tabIndex());
        QCOMPARE(created->propertyValue(QStringLiteral("title")).toString(), QStringLiteral("参数 2"));
        const auto after = page.snapshot().toJson();
        page.undo();
        QCOMPARE(page.snapshot().toJson(), before);
        QVERIFY(!page.canUndo());
        page.redo();
        QCOMPARE(page.snapshot().toJson(), after);

        scene->selectIds({QStringLiteral("send")});
        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(editor, QStringLiteral("发送模式")));
        QVERIFY(mode);
        mode->setCurrentIndex(mode->findData(QStringLiteral("HEX")));
        QCOMPARE(selected()->propertyValue(templateKey).toString(), QStringLiteral("{p1} {p2}"));
        const auto editBinary = [&](AppDialog *format) {
            auto *inputs = format->findChild<QTableWidget *>(QStringLiteral("commandInputsTable"));
            auto *fields = format->findChild<QTableWidget *>(QStringLiteral("frameTemplateTable"));
            QVERIFY(inputs && fields);
            QCOMPARE(inputs->columnCount(), 4);
            auto *type = inputs->cellWidget(0, 2)->findChild<FluentQt::ComboBox *>();
            type->setCurrentIndex(type->findData(QStringLiteral("uint32")));
            auto *conversion = inputs->cellWidget(0, 3)->findChild<QLineEdit *>(QStringLiteral("commandInputValueExpression"));
            QVERIFY(conversion && conversion->isEnabled());
            conversion->setText(QStringLiteral("value + 1"));
            QVERIFY(click(format, QStringLiteral("添加固定段")));
            QCOMPARE(fields->rowCount(), 3);
            const int contentColumn = fields->columnCount() - 1;
            auto *literal = fields->cellWidget(2, contentColumn)->findChild<QLineEdit *>();
            QVERIFY(literal);
            literal->setText(QStringLiteral("AB"));
            fields->setCurrentCell(2, contentColumn);
            QVERIFY(click(format, QStringLiteral("上移")));
            auto *header = format->findChild<QLineEdit *>(QStringLiteral("frameTemplate_frameHeader"));
            QVERIFY(header);
            header->setText(QStringLiteral("AA"));
            QVERIFY(click(format, QStringLiteral("长度与校验")));
            auto *lengthMode = format->findChild<FluentQt::ComboBox *>(QStringLiteral("txFrame_lengthMode"));
            auto *algorithm = format->findChild<FluentQt::ComboBox *>(QStringLiteral("txFrame_checksum"));
            auto *offset = format->findChild<QSpinBox *>(QStringLiteral("txFrame_lengthOffset"));
            auto *start = format->findChild<QSpinBox *>(QStringLiteral("txFrame_checksumStart"));
            QVERIFY(lengthMode && algorithm && offset && start && lengthMode->isVisible());
            lengthMode->setCurrentIndex(2);
            offset->setValue(1);
            algorithm->setCurrentIndex(algorithm->findData(QStringLiteral("异或")));
            start->setValue(2);
            auto *output = format->findChild<QPlainTextEdit *>(QStringLiteral("frameTemplatePreview"));
            QVERIFY(output->isVisible());
            QVERIFY(output->toPlainText().contains(QStringLiteral("258 → 259")));
            auto *bytes = format->findChild<FrameBytesView *>();
            QVERIFY(bytes && bytes->isVisible());
            QCOMPARE(bytes->bytes(), QByteArray::fromHex("AA0700000103AB0000A9"));
            QVERIFY(labelShown(format, QStringLiteral("长度覆盖 · 整帧字节 2–8 · 00 00 01 03 AB 00 00")));
            QVERIFY(labelShown(format, QStringLiteral("参与校验 · 整帧字节 2–8 · 00 00 01 03 AB 00 00")));
            QVERIFY(labelShown(format, QStringLiteral("异或 · 写入校验值 A9 · 整帧字节 9")));
            QTest::mouseClick(bytes->viewport(), Qt::LeftButton, {}, QPoint(8, 8));
            QVERIFY(header->isVisible());
        };
        const auto beforeFormat = page.snapshot().toJson();
        dialog = editSend();
        QVERIFY(dialog);
        editBinary(dialog);
        dialog->cancelButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(page.snapshot().toJson(), beforeFormat);
        dialog = editSend();
        QVERIFY(dialog);
        editBinary(dialog);
        dialog->yesButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(selected()->propertyValue(templateKey).toString(), QStringLiteral("{p1} AB {p2}"));
        QCOMPARE(selected()->propertyValue(inputsKey).toArray().at(0).toObject().value(QStringLiteral("dataType")).toString(),
                 QStringLiteral("uint32"));
        QCOMPARE(selected()->propertyValue(inputsKey).toArray().at(0).toObject().value(CommandEncoder::ValueExpression).toString(),
                 QStringLiteral("value + 1"));
        QCOMPARE(selected()->propertyValue(QStringLiteral("txFrame")).toObject().value(QStringLiteral("lengthOffset")).toInt(), 1);
        const auto custom = page.snapshot().toJson();
        page.undo();
        QCOMPARE(page.snapshot().toJson(), beforeFormat);
        page.redo();
        QCOMPARE(page.snapshot().toJson(), custom);
    }

    void buttonPreviewsApplyLineEditInputBounds()
    {
        const auto rowsFor = [](const QString &id) {
            return QJsonArray{QJsonObject{{"inputId", id}, {"variable", "card"}, {"dataType", "uint16"},
                                         {CommandEncoder::ValueExpression, "value + 1"}}};
        };
        const QJsonObject send{{"commandMode", "HEX"}, {"commandTargetId", "serial"}, {"frameHeader", "AA"},
                               {"commandTemplate", "{card}"}, {"commandInputs", rowsFor(QStringLiteral("cardInput"))}};
        const QJsonObject input{{"title", "板卡号"}, {"parameterName", "board"}, {"inputType", "integer"},
                                {"inputMin", "1"}, {"inputMax", "255"}, {"outOfRange", "reject"}};
        Project project;
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "board"}, {"initialValue", 300}}}}};
        project.widgets = {QJsonObject{{"id", "serial"}, {"type", "SerialConfigCard"}},
                           QJsonObject{{"id", "cardInput"}, {"type", "LineEdit"}, {"properties", input}},
                           QJsonObject{{"id", "send"}, {"type", "PushButton"}, {"properties", send}}};
        DesignScene scene;
        QString error;
        QVERIFY2(scene.loadWidgets(project.widgets, &error), qPrintable(error));
        auto *button = scene.findItem(QStringLiteral("send"));
        auto *lineEdit = scene.findItem(QStringLiteral("cardInput"));
        QVERIFY(button && lineEdit);
        PropertyEditor editor;
        editor.setProject(&project);
        editor.setScene(&scene);
        editor.showItem(button);
        editor.show();
        auto *preview = editor.findChild<QPushButton *>(QStringLiteral("sendPreview"));
        auto *format = editor.findChild<QPushButton *>(QStringLiteral("editFrameTemplate"));
        QVERIFY(preview && format);
        for (bool clamp : {false, true}) {
            if (clamp)
                lineEdit->setPropertyValue(QStringLiteral("outOfRange"), QStringLiteral("clamp"));
            const QString feedback = clamp ? QStringLiteral("超出输入上限，已调整为 255") : QStringLiteral("输入值不能大于 255");
            preview->click();
            QPointer detail(editor.findChild<AppDialog *>(QStringLiteral("commandPreviewDialog")));
            QVERIFY(detail);
            auto *output = detail->findChild<QPlainTextEdit *>(QStringLiteral("commandPreviewOutput"));
            auto *sample = detail->findChild<FluentQt::LineEdit *>();
            QVERIFY(output && sample);
            QCOMPARE(sample->text(), QStringLiteral("300"));
            QVERIFY(output->toPlainText().contains(feedback));
            QCOMPARE(output->toPlainText().contains(QStringLiteral("AA 01 00")), clamp);
            QVERIFY(!output->toPlainText().contains(QStringLiteral("AA 01 2D")));
            sample->setText(QStringLiteral("9"));
            QVERIFY(output->toPlainText().contains(QStringLiteral("AA 00 0A")));
            detail->reject();
            QTRY_VERIFY(detail.isNull());

            format->click();
            QPointer visual(editor.findChild<AppDialog *>(QStringLiteral("frameTemplateEditor")));
            QVERIFY(visual);
            auto *status = visual->findChild<QPlainTextEdit *>(QStringLiteral("frameTemplatePreview"));
            auto *diagram = visual->findChild<FrameBytesView *>();
            QVERIFY(status && diagram && status->toPlainText().contains(feedback));
            QCOMPARE(diagram->isVisible(), clamp);
            if (clamp) {
                QCOMPARE(diagram->bytes(), QByteArray::fromHex("AA0100"));
                QVERIFY(status->toPlainText().contains(QStringLiteral("255 → 256")));
            }
            visual->reject();
            QTRY_VERIFY(visual.isNull());
        }

        button->setPropertyValue(QStringLiteral("commandInputs"), rowsFor(pointInputId(QStringLiteral("board"))));
        preview->click();
        auto *direct = editor.findChild<AppDialog *>(QStringLiteral("commandPreviewDialog"));
        QVERIFY(direct);
        const auto *output = direct->findChild<QPlainTextEdit *>(QStringLiteral("commandPreviewOutput"));
        QVERIFY(output && output->toPlainText().contains(QStringLiteral("AA 01 2D")));
        direct->reject();
    }

    void frameTemplateMatchesCanSignalsByName()
    {
        const auto definitions = CanSignalSet::build({}, QStringLiteral("123 Kp : 0|16@1+\n123 Ki : 16|16@1+"));
        QVERIFY(definitions);
        const QList<CanPreviewSource> sources{CanPreviewSource{QStringLiteral("can"), definitions, {}}};
        const CommandInputSamples inputs{
            {QStringLiteral("first"), {{QStringLiteral("258"), QStringLiteral("Kp")}}},
            {QStringLiteral("second"), {{QStringLiteral("3"), {}}}}};
        QJsonArray rows{QJsonObject{{"inputId", "first"}, {"variable", "p1"}},
                        QJsonObject{{"inputId", "second"}, {"variable", "p2"}}};
        QJsonObject properties{{"commandMode", "CAN"}, {"canId", "0x123"}, {"commandInputs", rows}};
        const QString unfinished = defaultFrameTemplate(properties, sources, inputs);
        QCOMPARE(unfinished, QStringLiteral("Kp={p1},{p2}"));
        properties.insert("commandTemplate", unfinished);
        const auto read = [&inputs](const QString &id) { return std::optional(inputs.value(id).input); };
        auto result = CommandEncoder::buttonFromProperties(properties, read);
        QVERIFY(result.command);
        QVERIFY(!definitions->preparePayload(result.command->can));

        rows[1] = QJsonObject{{"inputId", "second"}, {"variable", "Ki"}};
        properties.insert("commandInputs", rows);
        const QString generated = defaultFrameTemplate(properties, sources, inputs);
        QCOMPARE(generated, QStringLiteral("Kp={p1},Ki={Ki}"));
        properties.insert("commandTemplate", generated);
        result = CommandEncoder::buttonFromProperties(properties, read);
        QVERIFY(result.command);
        const auto payload = definitions->preparePayload(result.command->can);
        QVERIFY(payload);
        QCOMPARE(payload->frame.data.left(4), QByteArray::fromHex("02010300"));
    }

    void exportedWindowFitsCanvasAndKeepsInputWorking()
    {
        Project project;
        project.canvasWidth = 600;
        project.canvasHeight = 400;
        project.widgets = QJsonArray{
            QJsonObject{{"id", "run"}, {"type", "PushButton"},
                        {"geometry", QJsonObject{{"x", 20}, {"y", 20}, {"w", 120}, {"h", 36}}},
                        {"properties", QJsonObject{{"command", "RUN"}, {"commandNewline", "无"}}}},
            QJsonObject{{"id", "entry"}, {"type", "LineEdit"},
                        {"geometry", QJsonObject{{"x", 20}, {"y", 100}, {"w", 200}, {"h", 36}}},
                        {"properties", QJsonObject{{"inputOnly", false}, {"commandNewline", "无"}}},
                        {"binding", QJsonObject{{"parseMode", "Modbus"}, {"mbRegIndex", 100}}}}};
        FakeLink link;
        PlayerWindow window(project);
        RuntimeSurface *surface = window.surface();
        RuntimeContext *context = surface->context();
        QVERIFY(context->modbusNeeds().isEmpty());
        context->hub()->addLink(&link);
        auto *view = window.findChild<QGraphicsView *>(QStringLiteral("canvasView"));
        auto *button = surface->findChild<QPushButton *>();
        auto *entry = surface->findChild<QLineEdit *>();
        QVERIFY(view && button && entry);
        window.show();
        for (const QSize size : {QSize(360, 300), QSize(1280, 900), QSize(900, 360)}) {
            window.resize(size);
            QApplication::processEvents();
            QCOMPARE(window.surface(), surface);
            QCOMPARE(surface->context(), context);
            QCOMPARE(surface->size(), QSize(600, 400));
            QCOMPARE(view->transform().m11(), view->transform().m22());
            const QRect shown = view->mapFromScene(QRectF(surface->rect())).boundingRect();
            QVERIFY(shown.left() >= -1 && shown.top() >= -1);
            QVERIFY(shown.right() <= view->viewport()->width() + 1);
            QVERIFY(shown.bottom() <= view->viewport()->height() + 1);
            const auto point = [view, surface](QWidget *control) {
                return view->mapFromScene(QPointF(control->mapTo(surface, control->rect().center())));
            };
            link.sent.clear();
            QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, point(button));
            QCOMPARE(link.sent, QList<QByteArray>{QByteArray("RUN")});
            entry->clear();
            QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, point(entry));
            QTest::keyClicks(view, "42");
            QCOMPARE(link.sent, QList<QByteArray>{QByteArray("RUN")});
            QTest::keyClick(view, Qt::Key_Return);
            QCOMPARE(entry->text(), QStringLiteral("42"));
            QCOMPARE(link.sent, (QList<QByteArray>{QByteArray("RUN"), QByteArray("42")}));
        }
    }

    void examplesBuildAndRun_data()
    {
        QTest::addColumn<QString>("path");
        for (const QString &file : exampleFiles()) {
            QTest::newRow(qPrintable(QFileInfo(file).fileName())) << file;
        }
    }

    void examplesBuildAndRun()
    {
        QFETCH(QString, path);
        Project project;
        QString error;
        QVERIFY2(Project::load(path, &project, &error), qPrintable(error));
        RuntimeSurface surface;
        surface.build(project);
        int expected = 0;
        visitWidgets(project.widgets, [&expected](const QJsonObject &) { return ++expected > 0; });
        QCOMPARE(surface.widgets().size(), expected);
        QCOMPARE(surface.size(), QSize(project.canvasWidth, project.canvasHeight));
        surface.clear();
        QVERIFY(surface.widgets().isEmpty());
    }

    void designerRoundTripsExamples_data()
    {
        examplesBuildAndRun_data();
    }

    void designerRoundTripsExamples()
    {
        QFETCH(QString, path);
        Project project;
        QString error;
        QVERIFY2(Project::load(path, &project, &error), qPrintable(error));
        DesignScene scene;
        QVERIFY2(scene.loadWidgets(project.widgets, &error), qPrintable(error));
        QCOMPARE(normalized(scene.widgetsJson()), normalized(project.widgets));
    }

    void bindingUpdatesDisplayAndButtonSends()
    {
        Project project;
        project.widgets = QJsonArray{
            QJsonObject{{"id", "temp"},
                        {"type", "NumericDisplay"},
                        {"geometry", QJsonObject{{"x", 10}, {"y", 10}, {"w", 160}, {"h", 90}}},
                        {"properties", QJsonObject{{"decimals", "1"}}},
                        {"binding", QJsonObject{{"parseMode", "键值匹配"}, {"key", "t"}}}},
            QJsonObject{{"id", "run"},
                        {"type", "PushButton"},
                        {"geometry", QJsonObject{{"x", 10}, {"y", 120}, {"w", 120}, {"h", 36}}},
                        {"properties", QJsonObject{{"command", "RUN"}, {"commandNewline", "\\n"}}}},
        };
        RuntimeSurface surface;
        surface.build(project);
        FakeLink link;
        surface.context()->hub()->addLink(&link);

        link.inject("t=21.46\n");
        bool shown = false;
        for (QLabel *label : surface.findChildren<QLabel *>()) {
            shown = shown || label->text() == QStringLiteral("21.5");
        }
        QVERIFY(shown);

        HmiWidget *command = surface.widgets().at(1);
        for (const QString &style : {QStringLiteral("标准"), QStringLiteral("强调"), QStringLiteral("轻量"),
                                     QStringLiteral("描边"), QString()}) {
            QJsonObject props = command->properties();
            if (style.isEmpty())
                props.remove("buttonStyle");
            else
                props.insert("buttonStyle", style);
            command->setProperties(props);
            const auto buttons = command->findChildren<FluentQt::PushButton *>();
            QCOMPARE(buttons.size(), 1);
            auto *button = buttons.first();
            QCOMPARE(dynamic_cast<FluentQt::PrimaryPushButton *>(button) != nullptr, style == QStringLiteral("强调"));
            QCOMPARE(dynamic_cast<FluentQt::TransparentPushButton *>(button) != nullptr,
                     style == QStringLiteral("轻量"));
            QCOMPARE(dynamic_cast<FluentQt::OutlinedPushButton *>(button) != nullptr, style == QStringLiteral("描边"));
            QVERIFY(!button->isCheckable());
            link.sent.clear();
            button->click();
            QCOMPARE(link.sent, QList<QByteArray>{QByteArray("RUN\n")});
            command->detach();
            button->click();
            QCOMPARE(link.sent.size(), 1);
            command->attach(surface.context());
            button->click();
            QCOMPARE(link.sent, (QList<QByteArray>{QByteArray("RUN\n"), QByteArray("RUN\n")}));
        }
        surface.context()->hub()->removeLink(&link);
    }

    void numericInputKeepsPrecisionAndLegacyBinding()
    {
        Project project;
        const QJsonObject props{{"numberMode", "小数"}, {"decimals", 6}, {"minimum", 0}, {"maximum", 100},
                                {"value", 0.123456}, {"singleStep", 0.000001}, {"sendOnChange", true},
                                {"commandNewline", "\\n"}};
        project.widgets = QJsonArray{QJsonObject{{"id", "setpoint"}, {"type", "SpinBox"}, {"properties", props},
                                               {"binding", QJsonObject{{"key", "setpoint"}}}}};
        RuntimeSurface surface;
        surface.build(project);
        FakeLink link;
        surface.context()->hub()->addLink(&link);
        auto *input = surface.widgets().first();
        auto *decimal = input->findChild<QDoubleSpinBox *>("hmiNumericInput");
        QVERIFY(decimal);
        QCOMPARE(decimal->value(), 0.123456);
        link.inject("setpoint=1.234567\n");
        QCOMPARE(decimal->value(), 1.234567);
        QVERIFY(link.sent.isEmpty());
        decimal->stepUp();
        QCOMPARE(link.sent, QList<QByteArray>{QByteArray("1.234568\n")});
        auto coarseProps = props;
        coarseProps.insert("decimals", 2);
        input->setProperties(coarseProps);
        QCOMPARE(decimal->singleStep(), 0.01);
        QCOMPARE(link.sent.size(), 1);
        auto integerProps = props;
        integerProps.remove("numberMode");
        integerProps.remove("singleStep");
        input->setProperties(integerProps);
        auto *integer = input->findChild<QSpinBox *>("hmiNumericInput");
        QVERIFY(integer);
        link.inject("setpoint=7\n");
        QCOMPARE(integer->value(), 7);
        QCOMPARE(link.sent.size(), 1);
        integer->stepUp();
        QCOMPARE(link.sent.last(), QByteArray("8\n"));
        input->detach();
        integer->stepUp();
        QCOMPARE(link.sent.size(), 2);
        input->attach(surface.context());
        integer->stepUp();
        QCOMPARE(link.sent.size(), 3);

        CanvasItem item("SpinBox", props, "setpoint");
        PropertyEditor editor;
        editor.setProject(&project);
        editor.showItem(&item);
        auto *value = qobject_cast<QDoubleSpinBox *>(fieldFor(&editor, QStringLiteral("默认值")));
        QVERIFY(value);
        QCOMPARE(value->decimals(), 6);
        value->setValue(0.654321);
        QCOMPARE(item.propertyValue("value").toDouble(), 0.654321);
        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("数值模式")));
        QVERIFY(mode);
        mode->setCurrentIndex(0);
        QTRY_VERIFY(qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("默认值"))));
        QVERIFY(fieldFor(&editor, QStringLiteral("小数位数"))->isHidden());
        surface.context()->hub()->removeLink(&link);
    }

    void selectionStylesShareCommandsAndFeedback()
    {
        Project project;
        const QJsonObject choices{{"options", QJsonArray{QJsonObject{{"label", "手动模式"}, {"value", "0"}},
                                                        QJsonObject{{"label", "自动模式"}, {"value", "1"}},
                                                        QJsonObject{{"label", "维护模式"}, {"value", "2"}}}},
                                  {"sendOnSelect", true}, {"commandNewline", "\\n"}};
        const QJsonObject toggles{{"onCondition", "等于指定值"}, {"onValue", "1"}, {"offFeedbackValue", "2"},
                                  {"onCommand", "ON"}, {"offCommand", "OFF"}, {"commandNewline", "\\n"}};
        project.widgets = QJsonArray{
            QJsonObject{{"id", "mode"}, {"type", "ComboBox"}, {"properties", choices},
                        {"binding", QJsonObject{{"key", "mode"}}}},
            QJsonObject{{"id", "enable"}, {"type", "ToggleSwitch"}, {"properties", toggles},
                        {"binding", QJsonObject{{"key", "enable"}}}}};
        RuntimeSurface surface;
        surface.build(project);
        FakeLink link;
        surface.context()->hub()->addLink(&link);
        auto *choice = surface.widgets().at(0);
        surface.show();
        choice->resize(160, 36);
        for (const QString &style : {QString(), QStringLiteral("分段"), QStringLiteral("单选组"), QStringLiteral("下拉框")}) {
            auto props = choices;
            if (!style.isEmpty())
                props.insert("selectionStyle", style);
            link.sent.clear();
            choice->setProperties(props);
            link.inject("mode=1\n");
            QVERIFY(link.sent.isEmpty());
            if (auto *combo = choice->findChild<FluentQt::ComboBox *>("hmiOptionCombo")) {
                QCOMPARE(combo->currentIndex(), 1);
                combo->setCurrentIndex(2);
            } else if (auto *segments = choice->findChild<FluentQt::SegmentedWidget *>("hmiOptionSegments")) {
                QCOMPARE(segments->currentItem(), QStringLiteral("1"));
                segments->item("2")->click();
                QCoreApplication::processEvents();
            } else {
                auto *group = choice->findChild<QButtonGroup *>("hmiOptionGroup");
                QVERIFY(group);
                QCOMPARE(group->checkedId(), 1);
                auto other = std::unique_ptr<HmiWidget>(createHmiWidget("ComboBox", props));
                auto *independent = other->findChild<QButtonGroup *>("hmiOptionGroup");
                independent->button(1)->click();
                QCOMPARE(group->checkedId(), 1);
                group->button(2)->click();
                QCOMPARE(independent->checkedId(), 1);
            }
            QCOMPARE(link.sent, QList<QByteArray>{QByteArray("2\n")});
            if (auto *scroll = choice->findChild<QScrollArea *>("hmiOptionScroll")) {
                QTRY_VERIFY(scroll->horizontalScrollBar()->maximum() > 0);
                QTRY_VERIFY(scroll->horizontalScrollBar()->value() > 0);
                QVERIFY(scroll->viewport()->height() >= 32);
                QWidget *last = choice->findChild<FluentQt::SegmentedWidget *>("hmiOptionSegments")
                                    ? choice->findChild<FluentQt::SegmentedWidget *>("hmiOptionSegments")->item("2")
                                    : choice->findChild<QButtonGroup *>("hmiOptionGroup")->button(2);
                const int left = last->mapTo(scroll->viewport(), QPoint()).x();
                QVERIFY(left >= 0 && left < scroll->viewport()->width());
            }
            link.inject("mode=99\n");
            if (auto *combo = choice->findChild<FluentQt::ComboBox *>("hmiOptionCombo"))
                QCOMPARE(combo->currentIndex(), -1);
            else if (auto *segments = choice->findChild<FluentQt::SegmentedWidget *>("hmiOptionSegments"))
                QVERIFY(segments->currentItem().isEmpty());
            else
                QCOMPARE(choice->findChild<QButtonGroup *>("hmiOptionGroup")->checkedId(), -1);
            QCOMPARE(link.sent.size(), 1);
        }
        auto *toggle = surface.widgets().at(1);
        for (const QString &style : {QStringLiteral("复选框"), QStringLiteral("开关")}) {
            auto props = toggles;
            props.insert("switchStyle", style);
            link.sent.clear();
            toggle->setProperties(props);
            auto *check = toggle->findChild<FluentQt::CheckBox *>("hmiCheckBox");
            auto *sw = toggle->findChild<FluentQt::SwitchButton *>("hmiToggleSwitch");
            QVERIFY(check || sw);
            const auto checked = [check, sw] { return check ? check->isChecked() : sw->isChecked(); };
            link.inject("enable=1\n");
            QVERIFY(checked());
            link.inject("enable=3\n");
            QVERIFY(checked());
            link.inject("enable=2\n");
            QVERIFY(!checked());
            link.inject("enable=3\n");
            QVERIFY(!checked());
            link.inject("enable=1\n");
            QVERIFY(link.sent.isEmpty());
            if (check) {
                QVERIFY(check->isChecked());
                QVERIFY(!check->isTristate());
                check->click();
            } else {
                QVERIFY(sw->isChecked());
                sw->setChecked(false);
            }
            QCOMPARE(link.sent, QList<QByteArray>{QByteArray("OFF\n")});
        }
        surface.context()->hub()->removeLink(&link);
    }

    void alarmFiltersKeepSelectionAndHistorySemantics()
    {
        QTemporaryDir dir;
        Project project;
        project.logic = {
            {"points", QJsonArray{QJsonObject{{"name", "p"}, {"binding", QJsonObject{{"key", "p"}}}},
                                   QJsonObject{{"name", "q"}, {"binding", QJsonObject{{"key", "q"}}}}}},
            {"alarms", QJsonArray{QJsonObject{{"id", "heat"}, {"condition", "T['p'] > 0"}, {"level", 3}, {"text", "温度过高"}},
                                   QJsonObject{{"id", "motor"}, {"condition", "T['q'] > 0"}, {"level", 1}, {"text", "电机故障"}}}}};
        project.widgets = QJsonArray{QJsonObject{{"id", "alarms"}, {"type", "AlarmList"}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.context()->projectData()->configure(project.logic, dir.filePath("history.json"));
        FakeLink link;
        surface.context()->hub()->addLink(&link);
        link.inject("p=1,q=1\n");
        auto *list = surface.widgets().first();
        auto *table = list->findChild<QTableWidget *>("alarmTable");
        auto *keyword = list->findChild<QLineEdit *>("alarmFilterKeyword");
        auto *level = list->findChild<FluentQt::ComboBox *>("alarmFilterLevel");
        auto *state = list->findChild<FluentQt::ComboBox *>("alarmFilterState");
        auto *mode = list->findChild<FluentQt::ComboBox *>("alarmMode");
        auto *event = list->findChild<FluentQt::ComboBox *>("alarmFilterEvent");
        auto *time = list->findChild<FluentQt::ComboBox *>("alarmFilterTimeRange");
        auto *from = list->findChild<DateTimeInput *>("alarmFilterFrom");
        auto *to = list->findChild<DateTimeInput *>("alarmFilterTo");
        auto *ack = list->findChild<QPushButton *>("alarmAcknowledgeSelected");
        auto *reset = list->findChild<QPushButton *>("alarmFilterReset");
        auto *filter = list->findChild<QPushButton *>("alarmFilterToggle");
        QVERIFY(table && keyword && level && state && mode && event && time && from && to && ack && reset && filter);
        QVERIFY(list->findChild<QWidget *>("alarmFilterPanel")->isHidden());
        QCOMPARE(table->rowCount(), 2);
        level->setCurrentIndex(3);
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("heat"));
        table->selectRow(0);
        QVERIFY(ack->isEnabled());
        keyword->setText("motor");
        QCOMPARE(table->rowCount(), 0);
        QVERIFY(!ack->isEnabled());
        reset->click();
        QCOMPARE(table->rowCount(), 2);
        QVERIFY(!ack->isEnabled()); // The previous row number must not confirm a different alarm.
        keyword->setText(QStringLiteral("电机"));
        table->selectRow(0);
        ack->click();
        link.inject("q=0\n");
        QCOMPARE(table->rowCount(), 0);
        reset->click();
        state->setCurrentIndex(2);
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("heat"));
        filter->click();
        time->setCurrentIndex(4);
        const QDateTime now = QDateTime::currentDateTime();
        from->setDateTime(now.addDays(-1));
        to->setDateTime(now.addSecs(-3600));
        QCOMPARE(table->rowCount(), 0);
        from->setDateTime(now.addSecs(-60));
        to->setDateTime(now.addSecs(60));
        QCOMPARE(table->rowCount(), 1);
        to->setDateTime(now.addSecs(-120));
        QVERIFY(!list->findChild<QWidget *>("alarmFilterTimeProblem")->isHidden());
        QCOMPARE(table->rowCount(), 0);
        reset->click();
        mode->setCurrentIndex(1);
        QCOMPARE(table->rowCount(), 4); // Two raises, one confirmation and one recovery.
        QVERIFY(!ack->isEnabled());
        for (const char *name : {"alarmAcknowledgeSelected", "alarmAcknowledgeAll", "alarmSilence"}) {
            auto *action = list->findChild<QPushButton *>(QLatin1String(name));
            QVERIFY(action && action->isHidden() && !action->isEnabled());
        }
        QCOMPARE(table->horizontalHeaderItem(3)->text(), QStringLiteral("事件"));
        QVERIFY(state->isHidden());
        QVERIFY(!event->isHidden());
        event->setCurrentIndex(3);
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("motor"));
        keyword->setText("HEAT");
        QCOMPARE(table->rowCount(), 0);
        event->setCurrentIndex(1);
        time->setCurrentIndex(1);
        QCOMPARE(table->rowCount(), 1);
        filter->click();
        QVERIFY(list->findChild<QWidget *>("alarmFilterPanel")->isHidden());
        QVERIFY(filter->text().contains("3")); // Hidden filters remain explicit.
        QCOMPARE(surface.context()->projectData()->history().size(), 4);
        QCOMPARE(list->findChild<QPushButton *>("alarmExportAllHistory")->text(), QStringLiteral("导出全部历史"));
        QVERIFY(!list->findChild<QPushButton *>("alarmExportFiltered")->isHidden());

        // History can contain explicit offsets. An inclusive end of 12:00:00 includes all
        // fractions of that second, but does not include the following second.
        const QString timePath = dir.filePath("boundary.json");
        const QDateTime lastSecond(QDate(2025, 1, 15), QTime(12, 0, 0, 983), QTimeZone::fromSecondsAheadOfUtc(8 * 3600));
        const QJsonArray records{
            QJsonObject{{"time", lastSecond.toString(Qt::ISODateWithMs)}, {"id", "inside"}, {"event", "raised"}},
            QJsonObject{{"time", lastSecond.addMSecs(17).toString(Qt::ISODateWithMs)}, {"id", "outside"}, {"event", "raised"}}};
        QFile timeFile(timePath);
        QVERIFY(timeFile.open(QIODevice::WriteOnly));
        QVERIFY(timeFile.write(QJsonDocument(records).toJson()) > 0);
        timeFile.close();
        surface.context()->projectData()->configure(project.logic, timePath);
        reset->click();
        time->setCurrentIndex(4);
        from->setDateTime(lastSecond.addSecs(-60));
        to->setDateTime(lastSecond);
        QTRY_COMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("inside"));

        // Opening the same filter form on a compact canvas must preserve its authored geometry.
        surface.show();
        list->resize(480, 160);
        filter->click();
        QPointer<QDialog> compactFilter = surface.findChild<QDialog *>("alarmFilterDialog");
        QVERIFY(compactFilter && compactFilter->isVisible());
        QVERIFY(compactFilter->isAncestorOf(to));
        QCOMPARE(list->size(), QSize(480, 160));
        compactFilter->reject();
        QTRY_VERIFY(compactFilter.isNull());
        QVERIFY(!filter->isChecked());
        QCOMPARE(table->rowCount(), 1);
        surface.context()->hub()->removeLink(&link);
    }

    void alarmListShowsUnknownTimestampAndAllowsInteractiveColumnResize()
    {
        Project project;
        project.logic = {
            {"points", QJsonArray{QJsonObject{{"name", "bms"}, {"binding", QJsonObject{{"key", "bms"}}}}}},
            {"alarms", QJsonArray{QJsonObject{{"id", "bms_alm"}, {"condition", "T['bms'] > 0"},
                                              {"level", 2}, {"text", "bms状态异常"}}}}};
        project.widgets = QJsonArray{
            QJsonObject{{"id", "alarms"}, {"type", "AlarmList"},
                        {"geometry", QJsonObject{{"x", 10}, {"y", 10}, {"w", 800}, {"h", 320}}}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        QApplication::processEvents();

        auto *list = surface.widgets().first();
        auto *table = list->findChild<QTableWidget *>("alarmTable");
        QVERIFY(table);
        auto *header = table->horizontalHeader();
        QVERIFY(header && header->stretchLastSection());
        for (int col = 0; col < table->columnCount(); ++col)
            QCOMPARE(header->sectionResizeMode(col), QHeaderView::Interactive);

        // 1. Initial unknown state displays a full valid timestamp and fits without truncation
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("bms_alm"));
        QCOMPARE(table->item(0, 3)->text(), QStringLiteral("数据未知"));
        const QString initialTimeText = table->item(0, 0)->text();
        const QDateTime initialParsed =
            QDateTime::fromString(initialTimeText, QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
        QVERIFY2(initialParsed.isValid(), qPrintable(initialTimeText));
        QVERIFY(table->columnWidth(0) > table->fontMetrics().horizontalAdvance(initialTimeText));

        // 2. Real mouse dragging on header dividers resizes columns and survives subsequent refreshes
        const int w0Before = table->columnWidth(0);
        const QPoint divider01(header->sectionPosition(1) - 1, header->height() / 2);
        QTest::mousePress(header->viewport(), Qt::LeftButton, Qt::NoModifier, divider01);
        QTest::mouseMove(header->viewport(), divider01 + QPoint(55, 0));
        QTest::mouseRelease(header->viewport(), Qt::LeftButton, Qt::NoModifier, divider01 + QPoint(55, 0));
        QCOMPARE(table->columnWidth(0), w0Before + 55);

        const int w2Before = table->columnWidth(2);
        const QPoint divider23(header->sectionPosition(3) - 1, header->height() / 2);
        QTest::mousePress(header->viewport(), Qt::LeftButton, Qt::NoModifier, divider23);
        QTest::mouseMove(header->viewport(), divider23 + QPoint(40, 0));
        QTest::mouseRelease(header->viewport(), Qt::LeftButton, Qt::NoModifier, divider23 + QPoint(40, 0));
        QCOMPARE(table->columnWidth(2), w2Before + 40);

        // 3. State transitions preserve raisedAt while outstanding, and record fresh unknownAt when cleared & disconnected
        FakeLink link;
        surface.context()->hub()->addLink(&link, "bms_link");
        link.inject("bms=0\n");
        QCOMPARE(table->rowCount(), 0);
        link.inject("bms=1\n");
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 3)->text(), QStringLiteral("活动 · 未确认"));
        const QString raisedTimeText = table->item(0, 0)->text();
        QVERIFY(QDateTime::fromString(raisedTimeText, QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")).isValid());
        QCOMPARE(table->columnWidth(0), w0Before + 55);
        QCOMPARE(table->columnWidth(2), w2Before + 40);

        link.setConnected(false);
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 3)->text(), QStringLiteral("数据未知 · 未确认"));
        QCOMPARE(table->item(0, 0)->text(), raisedTimeText);

        link.setConnected(true);
        link.inject("bms=0\n");
        surface.context()->projectData()->acknowledge("bms_alm");
        QCOMPARE(table->rowCount(), 0);

        QTest::qWait(5);
        link.setConnected(false);
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 3)->text(), QStringLiteral("数据未知"));
        const QString disconnectedTimeText = table->item(0, 0)->text();
        QVERIFY(QDateTime::fromString(disconnectedTimeText, QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")).isValid());
        QVERIFY(disconnectedTimeText != raisedTimeText);
        QCOMPARE(table->columnWidth(0), w0Before + 55);
        QCOMPARE(table->columnWidth(2), w2Before + 40);
        surface.context()->hub()->removeLink(&link);
    }

    void dateTimeInputSharesKeyboardAndPickerValues()
    {
        DateTimeInput input;
        input.setDateTime(QDateTime(QDate(2026, 11, 17), QTime(12, 34, 56, 750)));
        QCOMPARE(input.dateTime().time(), QTime(12, 34, 56));
        input.show();
        QApplication::processEvents();
        auto *date = input.findChild<QDateEdit *>("dateEdit");
        auto *time = input.findChild<QTimeEdit *>("timeEdit");
        auto *calendarButton = input.findChild<QToolButton *>("calendarButton");
        auto *timeButton = input.findChild<QToolButton *>("timePickerButton");
        QVERIFY(date && time && calendarButton && timeButton);
        QSignalSpy changes(&input, &DateTimeInput::dateTimeChanged);
        date->setFocus();
        date->setSelectedSection(QDateTimeEdit::DaySection);
        QTest::keyClicks(date, "19");
        QTest::keyClick(date, Qt::Key_Return);
        QCOMPARE(input.dateTime(), QDateTime(QDate(2026, 11, 19), QTime(12, 34, 56)));
        QCOMPARE(changes.size(), 1);
        time->setFocus();
        time->setSelectedSection(QDateTimeEdit::SecondSection);
        QTest::keyClicks(time, "42");
        QTest::keyClick(time, Qt::Key_Return);
        QCOMPARE(input.dateTime().time(), QTime(12, 34, 42));

        calendarButton->click();
        auto *calendar = input.findChild<FluentQt::CalendarView *>("dateCalendar");
        QVERIFY(calendar);
        QCOMPARE(calendar->date(), date->date());
        for (auto *day : calendar->dayButtons()) {
            if (!day->property("outOfMonth").toBool() && day->text() == QLatin1String("20")) {
                day->click();
                break;
            }
        }
        QCOMPARE(input.dateTime(), QDateTime(QDate(2026, 11, 20), QTime(12, 34, 42)));
        timeButton->click();
        auto *panel = input.findChild<FluentQt::PickerPanel *>("timePickerPanel");
        QVERIFY(panel);
        QCOMPARE(panel->value(), QStringList({"12", "34", "42"}));
        panel->setValue({"23", "59", "58"});
        QCOMPARE(time->time(), QTime(12, 34, 42)); // Rolling is a draft until confirmed.
        panel->yesButton()->click();
        QCOMPARE(input.dateTime(), QDateTime(QDate(2026, 11, 20), QTime(23, 59, 58)));
        timeButton->click();
        panel = input.findChild<FluentQt::PickerPanel *>("timePickerPanel");
        panel->setValue({"01", "02", "03"});
        panel->cancelButton()->click();
        QCOMPARE(time->time(), QTime(23, 59, 58));

        for (QDateTimeEdit *edit : {static_cast<QDateTimeEdit *>(date), static_cast<QDateTimeEdit *>(time)}) {
            auto *line = edit->findChild<QLineEdit *>();
            QVERIFY(line);
            const int textWidth = line->fontMetrics().horizontalAdvance(edit->text());
            QVERIFY2(line->contentsRect().width() >= textWidth + 4, qPrintable(edit->text()));
        }
    }

    void navigationStylesPreservePages()
    {
        const auto child = [](const char *id, int page, int x, int y) {
            return QJsonObject{{"id", id},
                               {"type", "Label"},
                               {"tabIndex", page},
                               {"properties", QJsonObject{{"text", id}}},
                               {"geometry", QJsonObject{{"x", x}, {"y", y}, {"w", 100}, {"h", 30}}}};
        };
        const QJsonObject data{{"id", "pages"},
                               {"type", "TabWidget"},
                               {"geometry", QJsonObject{{"x", 10}, {"y", 10}, {"w", 480}, {"h", 300}}},
                               {"properties", QJsonObject{{"tabNames", "A\nB\nC"}, {"_tabLayout_1", "垂直"}}},
                               {"children", QJsonArray{child("freeA", 0, 23, 83), child("autoA", 1, 99, 155),
                                                       child("autoB", 1, 179, 205), child("freeC", 2, 41, 105)}}};
        std::unique_ptr<CanvasItem> item(CanvasItem::fromJson(data, QString()));
        QVERIFY(item);
        const auto children = item->containerChildren();
        const qreal firstOffset = children.at(0)->y() - item->widget()->contentTop();
        const qreal lastOffset = children.at(3)->y() - item->widget()->contentTop();
        QVERIFY(!children.at(1)->isVisible());
        for (const QString &style : {QStringLiteral("下划线导航"), QStringLiteral("分段导航"),
                                     QStringLiteral("文档页签"), QStringLiteral("经典选项卡"), QString()}) {
            item->setPropertyValue("navigationStyle",
                                   style.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(style));
            const int top = item->widget()->contentTop();
            QCOMPARE(children.at(0)->y() - top, firstOffset);
            QCOMPARE(children.at(3)->y() - top, lastOffset);
            QCOMPARE(children.at(0)->x(), 23.0);
            QCOMPARE(children.at(3)->x(), 41.0);
            // This page stays hidden while both rows are rearranged for the new navigation height.
            QVERIFY(!children.at(1)->isVisible());
            QCOMPARE(children.at(1)->pos(), QPointF(ContainerLayout::Padding, top));
            QCOMPARE(children.at(2)->pos(), QPointF(ContainerLayout::Padding, top + 38));
            QCOMPARE(children.at(1)->size().width(), 480.0 - 2 * ContainerLayout::Padding);

            const QJsonObject saved = QJsonDocument::fromJson(QJsonDocument(item->toJson()).toJson()).object();
            if (style.isEmpty())
                QVERIFY(!saved.value("properties").toObject().contains("navigationStyle"));
            Project project;
            project.widgets = {saved};
            RuntimeSurface runtime;
            runtime.build(project);
            runtime.show();
            QApplication::processEvents();
            QCOMPARE(runtime.widgets().size(), 5);
            auto *container = dynamic_cast<TabContainerWidget *>(runtime.widgets().first());
            QVERIFY(container);
            QCOMPARE(container->pageCount(), 3);
            auto *classic = container->findChild<QTabWidget *>("hmiTabs");
            QVERIFY(classic);
            QCOMPARE(classic->tabBar()->isVisible(), style.isEmpty() || style == QStringLiteral("经典选项卡"));
            const auto savedChildren = saved.value("children").toArray();
            for (int page : {2, 1, 0}) {
                if (style == QStringLiteral("文档页签")) {
                    auto *navigation = container->findChild<FluentQt::TabBar *>("hmiDocumentTabs");
                    QVERIFY(navigation);
                    QTest::mouseClick(navigation->tabItem(page), Qt::LeftButton);
                } else if (style == QStringLiteral("下划线导航") || style == QStringLiteral("分段导航")) {
                    auto *navigation = container->findChild<FluentQt::Pivot *>("hmiPageNavigation");
                    QVERIFY(navigation);
                    QCOMPARE(qobject_cast<FluentQt::SegmentedWidget *>(navigation) != nullptr,
                             style == QStringLiteral("分段导航"));
                    QTest::mouseClick(navigation->item(QString::number(page)), Qt::LeftButton);
                } else {
                    auto *tabs = container->findChild<QTabWidget *>("hmiTabs");
                    QVERIFY(tabs);
                    QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, Qt::NoModifier,
                                      tabs->tabBar()->tabRect(page).center());
                }
                QApplication::processEvents();
                QCOMPARE(container->currentPage(), page);
                for (int i = 0; i < savedChildren.size(); ++i) {
                    const auto stored = savedChildren.at(i).toObject();
                    auto *widget = runtime.widgets().at(i + 1);
                    const int childPage = stored.value("tabIndex").toInt(0);
                    const auto geometry = stored.value("geometry").toObject();
                    QCOMPARE(widget->parentWidget(), container->childHost(childPage));
                    QTRY_COMPARE(widget->mapTo(container, QPoint()),
                                 QPoint(geometry.value("x").toInt(), geometry.value("y").toInt()));
                    QCOMPARE(widget->isVisible(), childPage == page);
                }
            }
            if (style == QStringLiteral("文档页签")) {
                container->resize(150, 300);
                classic->setCurrentIndex(2);
                auto *navigation = container->findChild<FluentQt::TabBar *>("hmiDocumentTabs");
                auto *scroll = navigation->findChild<QScrollArea *>();
                QVERIFY(scroll);
                QTRY_VERIFY(scroll->viewport()->rect().contains(
                    navigation->currentTab()->mapTo(scroll->viewport(), navigation->currentTab()->rect().center())));
                QCOMPARE(container->width(), 150);
            }
        }
    }

    void pageManagementKeepsContentAndUndo()
    {
        const auto child = [](const char *id, int page) {
            return QJsonObject{{"id", id},
                               {"type", "Label"},
                               {"tabIndex", page},
                               {"geometry", QJsonObject{{"x", 20}, {"y", 80}, {"w", 100}, {"h", 30}}}};
        };
        Project project;
        project.widgets = {QJsonObject{{"id", "pages"},
                                       {"type", "TabWidget"},
                                       {"geometry", QJsonObject{{"x", 10}, {"y", 10}, {"w", 480}, {"h", 300}}},
                                       {"properties", QJsonObject{{"tabNames", "A\nB\nC"},
                                                                  {"currentTab", 1},
                                                                  {"_tabLayout_0", "自由"},
                                                                  {"_tabLayout_1", "垂直"},
                                                                  {"_tabLayout_2", "水平"}}},
                                       {"children", QJsonArray{child("a", 0), child("b", 1), child("c", 2)}}}};
        QTemporaryDir directory;
        QString error;
        const QString path = directory.filePath("pages.uidp");
        QVERIFY2(project.save(path, &error), qPrintable(error));
        DesignerPage page;
        QVERIFY(page.openProject(path));
        page.resize(1200, 800);
        page.show();
        auto *scene = page.findChild<DesignScene *>();
        auto *editor = page.findChild<PropertyEditor *>();
        QVERIFY(scene && editor);
        scene->selectIds({"pages"});
        QApplication::processEvents();
        const auto before = page.snapshot().toJson();
        auto *editorPage = editor->findChild<FluentQt::ComboBox *>("tabPageSelector");
        QVERIFY(editorPage);
        editorPage->setCurrentIndex(2);
        QApplication::processEvents();
        QCOMPARE(scene->findItem("pages")->editorPage(), 2);
        QCOMPARE(page.snapshot().toJson(), before); // Browsing must not write startup or move hidden children.
        QVERIFY(!page.canUndo());
        auto *startupPage = editor->findChild<FluentQt::ComboBox *>("tabStartupPage");
        QVERIFY(startupPage);
        startupPage->setCurrentIndex(0);
        QCOMPARE(scene->findItem("pages")->propertyValue("currentTab").toInt(), 0);
        QCOMPARE(scene->findItem("pages")->editorPage(), 2);
        page.undo();
        QApplication::processEvents();
        QCOMPARE(page.snapshot().toJson(), before);
        QCOMPARE(scene->findItem("pages")->editorPage(), 2);
        editor->findChild<FluentQt::ComboBox *>("tabPageSelector")->setCurrentIndex(1);
        QApplication::processEvents();
        for (const char *action : {"removeTabPage", "moveTabPagePrevious", "moveTabPageNext"}) {
            auto *button = editor->findChild<QToolButton *>(QLatin1String(action));
            QVERIFY(button && button->isEnabled());
            button->click();
            QApplication::processEvents();
            const auto *pages = scene->findItem("pages");
            QCOMPARE(pages->containerChildren().size(), 3);
            const bool removed = QByteArray(action) == "removeTabPage";
            const bool earlier = QByteArray(action) == "moveTabPagePrevious";
            QCOMPARE(pages->propertyValue("tabNames").toString(), removed   ? QStringLiteral("A\nC")
                                                                  : earlier ? QStringLiteral("B\nA\nC")
                                                                            : QStringLiteral("A\nC\nB"));
            QCOMPARE(scene->findItem("a")->tabIndex(), earlier ? 1 : 0);
            QCOMPARE(scene->findItem("b")->tabIndex(), earlier ? 0 : removed ? 1 : 2);
            QCOMPARE(scene->findItem("c")->tabIndex(), removed || !earlier ? 1 : 2);
            QCOMPARE(pages->propertyValue("_tabLayout_0").toString(),
                     earlier ? QStringLiteral("垂直") : QStringLiteral("自由"));
            QCOMPARE(pages->propertyValue("_tabLayout_1").toString(),
                     earlier ? QStringLiteral("自由") : QStringLiteral("水平"));
            if (removed)
                QVERIFY(!pages->properties().contains("_tabLayout_2"));
            else
                QCOMPARE(pages->propertyValue("_tabLayout_2").toString(),
                         earlier ? QStringLiteral("水平") : QStringLiteral("垂直"));
            QVERIFY(page.canUndo());
            page.undo();
            QApplication::processEvents();
            QCOMPARE(page.snapshot().toJson(), before);
            QVERIFY(!page.canUndo());
        }
        for (int remaining : {2, 1}) {
            auto *remove = editor->findChild<QToolButton *>("removeTabPage");
            QVERIFY(remove && remove->isEnabled());
            remove->click();
            QApplication::processEvents();
            QCOMPARE(tabNames(scene->findItem("pages")->propertyValue("tabNames").toString()).size(), remaining);
            QCOMPARE(scene->findItem("pages")->containerChildren().size(), 3);
        }
        auto *remove = editor->findChild<QToolButton *>("removeTabPage");
        QVERIFY(remove && !remove->isEnabled());
        const auto lastPage = page.snapshot().toJson();
        remove->click();
        QCOMPARE(page.snapshot().toJson(), lastPage);
    }

    void momentaryButtonReleasesOnce_data()
    {
        QTest::addColumn<QString>("action");
        for (const auto *action : {"release", "hide", "disable", "detach", "clear", "clear-in-flight", "reconfigure",
                                   "key-focus-out", "window-deactivate"})
            QTest::newRow(action) << QString::fromLatin1(action);
    }

    void momentaryButtonReleasesOnce()
    {
        QFETCH(QString, action);
        class ClosingLink : public FakeLink
        {
          public:
            void close() override { writesAtClose = sent.size(); setConnected(false); }
            qsizetype writesAtClose = -1;
        } link;
        Project project;
        const QJsonObject card{{"id", "plc"}, {"type", "SerialConfigCard"},
                               {"properties", QJsonObject{{"defaultParser", "modbus"}}}};
        const QJsonObject binding{{"parseMode", "Modbus"}, {"sourceCardId", "plc"}, {"mbArea", "线圈"},
                                  {"mbSlaveFilter", 7}, {"mbRegIndex", 42}};
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "Jog"}, {"binding", binding}}}}};
        const QJsonObject props{{"triggerMode", ButtonTrigger::Momentary}, {"commandMode", "Modbus"},
                                {"mbFunc", "05 写单线圈"}, {"mbWritePoint", "Jog"}, {"mbValue", "1"},
                                {"releaseCommand", "0"}, {"confirmBeforeSend", true}, {"waitForReply", true}};
        project.widgets = {card, QJsonObject{{"id", "jog"}, {"type", "PushButton"}, {"properties", props}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.context()->modbusPoller()->setActive(false);
        surface.show();
        QVERIFY(link.setParser("modbus", {}));
        surface.context()->hub()->addLink(&link, "plc");
        auto *widget = surface.widgets().last();
        auto *button = widget->findChild<QPushButton *>();
        QVERIFY(button);
        const auto on = QByteArray::fromHex("0705002aff00ad94");
        const auto off = QByteArray::fromHex("0705002a0000ec64");
        if (action == u"key-focus-out") {
            button->setFocus();
            QTest::keyPress(button, Qt::Key_Space);
        } else {
            QTest::mousePress(button, Qt::LeftButton);
        }
        QCOMPARE(link.sent, QList<QByteArray>{on});
        if (action == u"clear-in-flight")
            QTimer::singleShot(10, &link, [&link, on] { link.inject(on); });
        else
            link.inject(on);
        const bool clear = action.startsWith("clear");
        if (action == u"hide")
            widget->hide();
        else if (action == u"disable")
            widget->setEnabled(false);
        else if (action == u"detach")
            widget->detach();
        else if (clear)
            surface.clear();
        else if (action == u"reconfigure")
            widget->setProperties({{"buttonStyle", "强调"}, {"command", "OTHER"}});
        else if (action == u"key-focus-out") {
            QFocusEvent focusOut(QEvent::FocusOut, Qt::TabFocusReason);
            QApplication::sendEvent(button, &focusOut);
        } else if (action == u"window-deactivate") {
            QEvent deactivate(QEvent::WindowDeactivate);
            QApplication::sendEvent(button, &deactivate);
        } else
            QTest::mouseRelease(button, Qt::LeftButton);
        const QList<QByteArray> expected{on, off};
        QCOMPARE(link.sent, expected);
        if (!clear) {
            link.inject(off);
            // A later mouse-up, key-up, hide or detach must not send the reset again.
            if (action == u"key-focus-out")
                QTest::keyRelease(button, Qt::Key_Space);
            else if (action != u"reconfigure")
                QTest::mouseRelease(button, Qt::LeftButton);
            surface.clear();
        }
        QCOMPARE(link.writesAtClose, 2);
        QCOMPARE(link.sent, expected);
    }

    void heldRegisterBitClearsBeforeShutdown()
    {
        FakeLink link;
        QVERIFY(link.setParser("modbus", {}));
        Project project;
        const QJsonObject props{{"commandMode", "Modbus"}, {"triggerMode", ButtonTrigger::Momentary},
                                {"mbFunc", "06 写单寄存器"}, {"mbSlave", 1}, {"mbAddress", 42},
                                {"mbBit", 2}, {"mbBitAction", "置位"}};
        project.widgets = {QJsonObject{{"id", "jog"}, {"type", "PushButton"}, {"properties", props}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.context()->hub()->addLink(&link);
        surface.show();
        auto *button = surface.widgets().first()->findChild<QPushButton *>();
        QVERIFY(button);
        const auto read = QByteArray::fromHex("0103002a0001a5c2");
        const auto set = QByteArray::fromHex("0106002aa504d291");
        const auto reset = QByteArray::fromHex("0106002ab500de92");
        QTest::mousePress(button, Qt::LeftButton);
        QCOMPARE(link.sent, QList<QByteArray>{read});
        link.inject(QByteArray::fromHex("010302a500c314"));
        QCOMPARE(link.sent.last(), set);
        link.inject(set);
        // Another bit changed while held. The reset must read the new word before clearing bit 2.
        connect(&link, &Link::bytesSent, &link, [&](const QByteArray &bytes) {
            if (bytes == read)
                QTimer::singleShot(0, &link, [&link] { link.inject(QByteArray::fromHex("010302b504cf17")); });
        });
        surface.clear();
        QCOMPARE(link.sent, QList<QByteArray>({read, set, read, reset}));
    }

    void momentaryDefaultModbusReadHasNoReleaseWrite()
    {
        FakeLink link;
        QVERIFY(link.setParser("modbus", {}));
        RuntimeContext context;
        context.hub()->addLink(&link);
        const QJsonObject props{{"commandMode", "Modbus"}, {"triggerMode", ButtonTrigger::Momentary},
                                {"releaseCommand", "0"}};
        std::unique_ptr<HmiWidget> widget(createHmiWidget("PushButton", props));
        widget->attach(&context);
        auto *button = widget->findChild<QPushButton *>();
        QVERIFY(button);
        button->click();
        QCOMPARE(link.sent.size(), 1);
        QCOMPARE(link.sent.first().at(1), char(0x03));
        QCOMPARE(link.modbusMaster()->pending(), 0);
    }

    void heldButtonReleasesOverCardOwnedTcpBeforeClose()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        const QJsonObject card{{"id", "plc"}, {"type", "TcpConfigCard"},
                               {"properties", QJsonObject{{"defaultHost", "127.0.0.1"}, {"defaultPort", server.serverPort()}}}};
        const QJsonObject props{{"triggerMode", ButtonTrigger::Momentary}, {"commandTargetId", "plc"},
                                {"command", "ON"}, {"releaseCommand", "OFF"}, {"commandNewline", "\\n"}};
        Project project;
        project.widgets = {card, QJsonObject{{"id", "jog"}, {"type", "PushButton"}, {"properties", props}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        auto *connectButton = buttonFor(surface.widgets().first(), QStringLiteral("连接"));
        auto *jog = surface.widgets().last()->findChild<QPushButton *>();
        QVERIFY(connectButton && jog);
        connectButton->click();
        QTRY_VERIFY(server.hasPendingConnections() && surface.context()->hub()->isConnected());
        auto *peer = server.nextPendingConnection();
        QTest::mousePress(jog, Qt::LeftButton);
        QTRY_COMPARE(peer->bytesAvailable(), 3);
        QCOMPARE(peer->readAll(), QByteArray("ON\n"));
        surface.clear();
        QTRY_COMPARE(peer->state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(peer->readAll(), QByteArray("OFF\n"));
    }

    void pressTriggerAndReleaseOnlyCommands()
    {
        FakeLink link;
        RuntimeContext context;
        context.hub()->addLink(&link);
        QJsonObject props{{"triggerMode", ButtonTrigger::Press}, {"command", "DOWN"}, {"releaseCommand", "UP"},
                          {"commandNewline", "无"}, {"confirmBeforeSend", true}, {"sendIntervalMs", 10}};
        std::unique_ptr<HmiWidget> widget(createHmiWidget("PushButton", props));
        widget->attach(&context);
        widget->show();
        auto *button = widget->findChild<QPushButton *>();
        QVERIFY(button);
        for (int i = 1; i <= 2; ++i) {
            QTest::mousePress(button, Qt::LeftButton);
            QCOMPARE(link.sent.size(), i);
            QCOMPARE(link.sent.last(), QByteArray("DOWN"));
            QTest::mouseRelease(button, Qt::LeftButton);
            QCOMPARE(link.sent.size(), i);
        }
        QVERIFY(!widget->findChild<AppDialog *>("sendConfirmationDialog"));
        props.insert("triggerMode", ButtonTrigger::Momentary);
        props.remove("command");
        props.insert("notify", true);
        widget->setProperties(props);
        QSignalSpy notices(&context, &RuntimeContext::notificationRequested);
        link.sent.clear();
        QTest::mousePress(button, Qt::LeftButton);
        QCOMPARE(notices.size(), 1);
        QVERIFY(link.sent.isEmpty());
        QTest::mouseRelease(button, Qt::LeftButton);
        QCOMPARE(link.sent, QList<QByteArray>{"UP"});
        QCOMPARE(notices.size(), 1);

        props.insert("commandMode", "HEX");
        props.insert("command", "zz");
        props.insert("releaseCommand", "01");
        widget->setProperties(props);
        link.sent.clear();
        button->click();
        QVERIFY(link.sent.isEmpty());
        QCOMPARE(notices.size(), 2);
    }

    void latchingButtonCaptionsAndFeedback_data()
    {
        QTest::addColumn<QString>("style");
        QTest::addColumn<QString>("name");
        QTest::newRow("toggle button") << QStringLiteral("自锁按钮") << QStringLiteral("hmiLatchButton");
        QTest::newRow("pill button") << QStringLiteral("胶囊自锁") << QStringLiteral("hmiPillButton");
    }

    void latchingButtonCaptionsAndFeedback()
    {
        QFETCH(QString, style);
        QFETCH(QString, name);
        FakeLink link;
        Project project;
        QJsonObject props{{"switchStyle", style}, {"label", "Stopped"}, {"checkedLabel", "Running"},
                          {"onCommand", "ON"}, {"offCommand", "OFF"}, {"commandNewline", "无"}};
        project.widgets = {QJsonObject{{"id", "latch"}, {"type", "ToggleSwitch"}, {"properties", props},
                                       {"binding", QJsonObject{{"key", "running"}}}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.context()->hub()->addLink(&link);
        auto *widget = surface.widgets().first();
        auto *button = widget->findChild<FluentQt::TogglePushButton *>(name);
        QVERIFY(button);
        QCOMPARE(bool(qobject_cast<FluentQt::PillPushButton *>(button)), name == u"hmiPillButton");
        QCOMPARE(widget->layout()->contentsMargins(), QMargins());
        QCOMPARE(button->text(), QStringLiteral("Stopped"));
        button->click();
        QVERIFY(button->isChecked());
        QCOMPARE(button->text(), QStringLiteral("Running"));
        QCOMPARE(link.sent, QList<QByteArray>{"ON"});
        link.inject("running=0\n");
        QVERIFY(!button->isChecked());
        QCOMPARE(button->text(), QStringLiteral("Stopped"));
        link.inject("running=1\n");
        QVERIFY(button->isChecked());
        QCOMPARE(link.sent, QList<QByteArray>{"ON"});
        props.insert("checkedLabel", "  ");
        widget->setProperties(props);
        QCOMPARE(button->text(), QStringLiteral("Stopped"));
        button->click();
        QVERIFY(!button->isChecked());
        QCOMPARE(link.sent, QList<QByteArray>({"ON", "OFF"}));
    }

    void buttonWritesSingleCoil()
    {
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus"), {}));
        RuntimeContext context;
        context.hub()->addLink(&link);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("PushButton", {}));
        widget->attach(&context);
        auto *button = widget->findChild<QPushButton *>();
        QVERIFY(button);
        auto click = [&](const QString &function, QJsonValue value = QJsonValue::Undefined) {
            QJsonObject props{{"commandMode", "Modbus"}, {"mbFunc", function}};
            props.insert("mbValue", value);
            widget->setProperties(props);
            link.sent.clear();
            button->click();
            if (!link.sent.isEmpty()) {
                const auto request = link.sent.first();
                const auto coils = QByteArray::fromHex("01010101");
                link.inject(request.at(1) == '\x01' ? coils + modbusCrc(coils) : request);
            }
            return link.sent;
        };
        const QString coil = QStringLiteral("05 写单线圈");
        const QList<QByteArray> on{QByteArray::fromHex("01050000ff008c3a")};
        QCOMPARE(click(coil), on);
        QCOMPARE(click(coil, 1), on);
        QCOMPARE(click(coil, QStringLiteral("1")), on);
        QCOMPARE(click(coil, 65280), on);
        QCOMPARE(click(coil, 0), QList<QByteArray>{QByteArray::fromHex("010500000000cdca")});
        QVERIFY(click(coil, 2).isEmpty());
        QVERIFY(click(coil, 1.5).isEmpty());
        QCOMPARE(click(QStringLiteral("01 读线圈"), 1), QList<QByteArray>{QByteArray::fromHex("010100000001fdca")});
        QCOMPARE(click(QStringLiteral("06 写单寄存器"), 1), QList<QByteArray>{QByteArray::fromHex("010600000001480a")});
    }

    void toggleWritesCoilOrHoldingRegister_data()
    {
        QTest::addColumn<QString>("area");
        QTest::addColumn<QByteArray>("on");
        QTest::addColumn<QByteArray>("off");
        for (const QString &area : {QString(), QStringLiteral("线圈")}) {
            QTest::newRow(area.isEmpty() ? "legacy" : "coil")
                << area << QByteArray::fromHex("0705002aff00ad94") << QByteArray::fromHex("0705002a0000ec64");
        }
        QTest::newRow("holding-register") << ModbusArea::HoldingRegisters << QByteArray::fromHex("0706002a000169a4")
                                          << QByteArray::fromHex("0706002a0000a864");
    }

    void toggleWritesCoilOrHoldingRegister()
    {
        QFETCH(QString, area);
        QFETCH(QByteArray, on);
        QFETCH(QByteArray, off);
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus"), {}));
        RuntimeContext context;
        context.hub()->addLink(&link);
        QJsonObject props{{"commandMode", "Modbus"}, {"mbSlave", 7}, {"mbAddress", 42}};
        if (!area.isEmpty()) {
            props.insert("mbArea", area);
        }
        std::unique_ptr<HmiWidget> widget(createHmiWidget("ToggleSwitch", props));
        widget->attach(&context);
        auto *toggle = widget->findChild<FluentQt::SwitchButton *>();
        QVERIFY(toggle);
        toggle->setChecked(true);
        QCOMPARE(link.sent, QList<QByteArray>{on});
        link.inject(on);
        toggle->setChecked(false);
        QCOMPARE(link.sent, (QList<QByteArray>{on, off}));
    }

    void toggleReceiveCondition()
    {
        FakeLink link;
        RuntimeContext context;
        context.hub()->addLink(&link);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("ToggleSwitch", {}));
        widget->attach(&context);
        auto *toggle = widget->findChild<FluentQt::SwitchButton *>();
        QVERIFY(toggle);
        QSignalSpy changes(toggle, &FluentQt::SwitchButton::checkedChanged);
        BindingEntry binding;
        for (const QString &target : {QString(), QStringLiteral("5"), QStringLiteral("0"), QStringLiteral("2.5")}) {
            QJsonObject props{{"commandMode", "Modbus"}};
            if (!target.isEmpty()) {
                props.insert("onCondition", QStringLiteral("等于指定值"));
                props.insert("onValue", target);
            }
            widget->setProperties(props);
            for (double value : {0.0, 1.0, 5.0, -1.0, 2.5}) {
                widget->applyBoundValue(value, binding);
                QCOMPARE(toggle->isChecked(), target.isEmpty() ? value != 0 : value == target.toDouble());
            }
        }
        widget->applyBoundValue(2.5, binding);
        widget->applyBoundValue(QStringLiteral("invalid"), binding);
        QVERIFY(toggle->isChecked());
        QVERIFY(changes.isEmpty());
        QVERIFY(link.sent.isEmpty());

        DesignScene scene;
        QString error;
        Project project;
        project.widgets = {
            QJsonObject{{"id", "switch"}, {"type", "ToggleSwitch"},
                        {"properties", QJsonObject{{"onCondition", "等于指定值"}, {"onValue", "5"}}}},
            QJsonObject{{"id", "serial"}, {"type", "SerialConfigCard"},
                        {"properties", QJsonObject{{"defaultParser", "modbus"}}}}};
        QVERIFY2(scene.loadWidgets(project.widgets, &error),
                 qPrintable(error));
        PropertyEditor editor;
        editor.setProject(&project);
        editor.setScene(&scene);
        editor.showItem(scene.findItem(QStringLiteral("switch")));
        editor.show();
        QApplication::processEvents();
        auto *condition = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("状态判定")));
        auto *onValue = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("开启判定值")));
        auto *offValue = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("关闭判定值")));
        QVERIFY(condition && onValue && offValue && onValue->isVisible() && offValue->isVisible());
        QCOMPARE(onValue->text(), QStringLiteral("5"));
        QVERIFY(offValue->text().isEmpty());
        offValue->setText(QStringLiteral("2"));
        const auto saved = scene.findItem(QStringLiteral("switch"))->toJson().value("properties").toObject();
        QCOMPARE(saved.value("offFeedbackValue").toString(), QStringLiteral("2"));
        condition->setCurrentText(QStringLiteral("非零为开"));
        QApplication::processEvents();
        QVERIFY(!onValue->isVisible());
        QVERIFY(!offValue->isVisible());
        condition->setCurrentText(QStringLiteral("等于指定值"));
        QApplication::processEvents();
        QVERIFY(onValue->isVisible() && offValue->isVisible());
        QCOMPARE(onValue->text(), QStringLiteral("5"));
        QCOMPARE(offValue->text(), QStringLiteral("2"));

        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("发送模式")));
        auto *area = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("写入区")));
        auto *summary = qobject_cast<QLabel *>(fieldFor(&editor, QStringLiteral("拨动时写入")));
        auto *preview = editor.findChild<QPushButton *>(QStringLiteral("sendPreview"));
        auto *onCommand = qobject_cast<QLineEdit *>(fieldFor(&editor, QStringLiteral("开启命令")));
        QVERIFY(mode && area && summary && preview && onCommand);
        QCOMPARE(mode->parentWidget(), preview->parentWidget());
        QCOMPARE(condition->parentWidget(), fieldFor(&editor, QStringLiteral("解析模式"))->parentWidget());
        QVERIFY(labelShown(mode->parentWidget(), QStringLiteral("操作与发送")));
        QVERIFY(labelShown(condition->parentWidget(), QStringLiteral("接收与绑定")));
        QVERIFY(onCommand->isVisible());
        onCommand->setText(QStringLiteral("ON"));
        mode->setCurrentText(QStringLiteral("Modbus"));
        QVERIFY(!onCommand->isVisible());
        QVERIFY(summary->isVisible());
        QVERIFY(summary->text().contains(QStringLiteral("开 0xFF00 · 关 0x0000")));
        area->setCurrentText(ModbusArea::HoldingRegisters);
        QVERIFY(summary->text().contains(QStringLiteral("开 1 · 关 0")));

        preview->click();
        auto *dialog = editor.findChild<QDialog *>(QStringLiteral("commandPreviewDialog"));
        QVERIFY(dialog);
        auto *output = dialog->findChild<QPlainTextEdit *>(QStringLiteral("commandPreviewOutput"));
        QVERIFY(output && output->isReadOnly());
        QVERIFY(output->toPlainText().contains(QStringLiteral("写入值 1")));
        QVERIFY(output->toPlainText().contains(QStringLiteral("写入值 0")));
        QVERIFY(link.sent.isEmpty());
        dialog->reject();
        mode->setCurrentText(QStringLiteral("文本"));
        QVERIFY(!summary->isVisible());
        QCOMPARE(onCommand->text(), QStringLiteral("ON"));
    }

    // The receive log shows text the way the link that received it spells it.
    void receiveLogDecodesWithTheLinksEncoding()
    {
        Project project;
        project.widgets = QJsonArray{QJsonObject{{"id", "log"},
                                                 {"type", "DataRecvCard"},
                                                 {"geometry", QJsonObject{{"x", 0}, {"y", 0}, {"w", 600}, {"h", 300}}},
                                                 {"properties", QJsonObject{{"maxLines", 50}}}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        FakeLink gbkLink;
        QString error;
        QVERIFY2(gbkLink.setParser(QStringLiteral("line"), QJsonObject{{"encoding", "gbk"}}, &error), qPrintable(error));
        FakeLink utf8Link;
        CommHub *hub = surface.context()->hub();
        hub->addLink(&gbkLink);
        hub->addLink(&utf8Link);
        auto *log = surface.findChild<QTextEdit *>(QStringLiteral("receivePacketLog"));
        QVERIFY(log);
        QSignalSpy edits(log->document(), &QTextDocument::contentsChanged);
        const QByteArray gbk = QByteArray::fromHex("cec2b6c8") + ":25.3;"; // 温度:25.3;
        gbkLink.inject(gbk);
        QCOMPARE(gbkLink.dataSource().encoding, QStringLiteral("gbk"));
        QCOMPARE(hub->decodeRaw(gbk, gbkLink.dataSource()), QStringLiteral("温度:25.3;"));
        utf8Link.inject(QByteArray::fromStdString("湿度=60\n"));
        QCOMPARE(utf8Link.dataSource().encoding, QStringLiteral("utf-8"));
        QVERIFY(log->document()->isEmpty());
        QTRY_COMPARE(log->document()->blockCount(), 2);
        QCOMPARE(edits.size(), 1);
        QVERIFY(log->toPlainText().contains(QStringLiteral("温度:25.3;")));
        QVERIFY(log->toPlainText().contains(QStringLiteral("湿度=60")));
        QCOMPARE(log->lineWrapMode(), QTextEdit::NoWrap);
        auto *format = surface.findChild<FluentQt::ComboBox *>(QStringLiteral("receiveLogFormat"));
        QVERIFY(format);
        format->setCurrentIndex(format->findData(QStringLiteral("hex")));
        QVERIFY(log->toPlainText().contains(QStringLiteral("CE C2 B6 C8 3A 32 35 2E 33 3B")));
        QVERIFY(log->toPlainText().contains(QStringLiteral("E6 B9 BF E5 BA A6 3D 36 30 0A")));
        format->setCurrentIndex(format->findData(QStringLiteral("text")));
        QVERIFY(log->toPlainText().contains(QStringLiteral("温度:25.3;")));
        QVERIFY(log->toPlainText().contains(QStringLiteral("湿度=60\\n")));
        format->setCurrentIndex(format->findData(QStringLiteral("auto")));
        FakeLink binaryLink;
        QVERIFY(binaryLink.setParser(QStringLiteral("hex"), {}));
        hub->addLink(&binaryLink, QStringLiteral("binary"));
        binaryLink.inject(QByteArray::fromHex("AA55010055AA"));
        QTRY_VERIFY(log->toPlainText().contains(QStringLiteral("AA 55 01 00 55 AA  [binary]")));

        auto *clear = surface.findChild<QPushButton *>(QStringLiteral("clearReceiveLog"));
        QVERIFY(clear);
        utf8Link.inject("previous=1\n");
        clear->click();
        utf8Link.inject("current=2\n");
        QTRY_VERIFY(log->toPlainText().contains(QStringLiteral("current=2")));
        QCOMPARE(log->document()->blockCount(), 1);
        QVERIFY(labelShown(&surface, QStringLiteral("收 1 条")));

        auto *sample = surface.findChild<QPushButton *>(QStringLiteral("inspectReceivedSample"));
        QVERIFY(sample && sample->isEnabled());
        log->setFocus();
        QTRY_VERIFY(log->hasFocus());
        auto selection = log->textCursor();
        selection.movePosition(QTextCursor::Start);
        selection.movePosition(QTextCursor::Right);
        log->setTextCursor(selection);
        QCOMPARE(sample->text(), QStringLiteral("试解析所选"));
        for (int i = 0; i < 60; ++i)
            utf8Link.inject("value=" + QByteArray::number(i) + '\n');
        QTRY_COMPARE(log->document()->blockCount(), 50);
        QVERIFY(log->document()->firstBlock().text().contains(QStringLiteral("value=10")));
        QCOMPARE(sample->text(), QStringLiteral("试解析"));
        QVERIFY(labelShown(&surface, QStringLiteral("收 61 条")));
        hub->removeLink(&binaryLink);
        hub->removeLink(&gbkLink);
        hub->removeLink(&utf8Link);
    }

    // A drag sends one command when the mouse lets go, whether it starts on the handle or on the
    // groove; arrow keys send each step; device feedback moving the handle sends nothing.
    void sliderSendsOnRelease()
    {
        Project project;
        project.widgets = QJsonArray{QJsonObject{
            {"id", "speed"},
            {"type", "Slider"},
            {"geometry", QJsonObject{{"x", 10}, {"y", 10}, {"w", 320}, {"h", 36}}},
            {"properties", QJsonObject{{"minimum", 0}, {"maximum", 3000}, {"value", 0}, {"sendOnChange", true},
                                       {"commandTemplate", "SPEED={value}"}}},
            {"binding", QJsonObject{{"parseMode", "键值匹配"}, {"key", "rpm"}}}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.resize(400, 120);
        surface.show();
        QVERIFY(QTest::qWaitForWindowExposed(&surface));
        FakeLink link;
        surface.context()->hub()->addLink(&link);
        auto *slider = surface.findChild<FluentQt::Slider *>();
        QVERIFY(slider);
        const int y = slider->height() / 2;

        // from the handle (at value 0, the left end)
        QTest::mousePress(slider->handle(), Qt::LeftButton, {}, slider->handle()->rect().center());
        for (int x = 40; x <= 240; x += 20) {
            QTest::mouseMove(slider, QPoint(x, y));
        }
        QVERIFY(slider->value() > 1000);
        QVERIFY(link.sent.isEmpty());
        QTest::mouseRelease(slider->handle(), Qt::LeftButton, {}, slider->handle()->rect().center());
        QCOMPARE(link.sent.size(), 1);
        QVERIFY(link.sent.first().startsWith("SPEED=" + QByteArray::number(slider->value())));

        // from the groove: the press moves the value, the release sends it
        link.sent.clear();
        QTest::mousePress(slider, Qt::LeftButton, {}, QPoint(slider->width() - 30, y));
        QTest::mouseMove(slider, QPoint(slider->width() - 60, y));
        QVERIFY(link.sent.isEmpty());
        QTest::mouseRelease(slider, Qt::LeftButton, {}, QPoint(slider->width() - 60, y));
        QCOMPARE(link.sent.size(), 1);

        link.sent.clear();
        slider->setFocus();
        QTest::keyClick(slider, Qt::Key_Right);
        QTest::keyClick(slider, Qt::Key_Right);
        QCOMPARE(link.sent.size(), 2);

        link.sent.clear();
        link.inject("rpm=1500\n");
        QCOMPARE(slider->value(), 1500);
        QVERIFY(link.sent.isEmpty());
        surface.context()->hub()->removeLink(&link);
    }

    // The PLC tutorial sets no polling settings on its link card: once a Modbus TCP link connects, the poller
    // reads the bindings in three blocks on its defaults (500 ms, slave 1), one reply at a time, with no click;
    // displays show the registers by address; the setpoint goes out as FC16 float32 between two reads, the
    // switch as FC05. The status names a block with an exception or without a reply (after the default
    // 1000 ms); a link that goes down leaves the poller waiting, and it starts again on connecting.
    void plcTutorialPollsOnConnecting()
    {
        qint64 now = 0;
        Project project;
        QString error;
        QVERIFY2(Project::load(QStringLiteral(FHMI_EXAMPLES_DIR "/tutorials/10-PLC恒压供水.uidp"), &project, &error),
                 qPrintable(error));
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus_tcp"), {}));
        link.setConnected(false);
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        surface.context()->setClock([&now]() { return now; });
        ModbusPoller *poller = surface.context()->modbusPoller();
        surface.context()->hub()->addLink(&link, QStringLiteral("plc_link"));
        QCOMPARE(poller->status(), QStringLiteral("等待连接"));
        QVERIFY(link.sent.isEmpty());

        // A PLC with the register map in the PyQt UI Designer repo's examples/tutorials/README.md:
        // it answers reads, coil 0 (running) on, and echoes writes as Modbus does.
        const QHash<int, quint16> hr{{100, 0x3ED7}, {101, 0x0A3D}, {102, 0x4212}, {103, 0x0000},
                                     {104, 452},    {105, 76},     {200, 0x3ECC}, {201, 0xCCCD}};
        int answered = 0;
        int exceptionAt = -1; // reads from this address get exception 02
        bool coilsSilent = false;
        const auto serve = [&]() {
            while (answered < link.sent.size()) {
                const QByteArray adu = link.sent.at(answered++);
                const int address = quint8(adu.at(8)) << 8 | quint8(adu.at(9));
                if (!(coilsSilent && adu.at(7) == 1)) {
                    link.inject(plcReply(adu, hr, address == exceptionAt ? 2 : 0));
                }
            }
        };
        const QByteArray coils = QByteArray::fromHex("0100000004");
        const QByteArray live = QByteArray::fromHex("0300640006");
        const QByteArray setting = QByteArray::fromHex("0300c80002");

        link.setConnected(true);
        QCOMPARE(pdus(link.sent), QList<QByteArray>{coils});
        QCOMPARE(poller->status(), QStringLiteral("3 块 · 轮询中"));
        serve();
        QCOMPARE(pdus(link.sent), (QList<QByteArray>{coils, live, setting}));
        QCOMPARE(poller->blocks(),
                 (QList<ModbusBlock>{{1, 1, 0, 4, 500}, {1, 3, 100, 6, 500}, {1, 3, 200, 2, 500}}));
        QCOMPARE(poller->status(), QStringLiteral("3 块 · 正常"));
        QCOMPARE(poller->toolTip(), QStringLiteral("从站 1 · 功能码 1 · 地址 0–3 · 周期 500 ms\n"
                                                   "从站 1 · 功能码 3 · 地址 100–105 · 周期 500 ms\n"
                                                   "从站 1 · 功能码 3 · 地址 200–201 · 周期 500 ms"));
        const QStringList texts = labelTexts(&surface);
        for (const char *text : {"0.42", "36.5", "0.40"}) {
            QVERIFY2(texts.contains(QString::fromUtf8(text)), text);
        }
        bool level = false; // the ring paints its percentage, so read its value
        for (QProgressBar *ring : surface.findChildren<QProgressBar *>()) {
            level = level || ring->value() == 76;
        }
        QVERIFY(level);

        now = 500;
        tickPoller(surface.context()); // the next round starts with the coils
        QCOMPARE(link.sent.size(), 4);
        QLineEdit *setpoint = nullptr;
        for (auto *edit : surface.findChildren<QLineEdit *>()) {
            if (edit->placeholderText().startsWith(QStringLiteral("单位 MPa"))) {
                setpoint = edit;
            }
        }
        QVERIFY(setpoint);
        setpoint->setText(QStringLiteral("0.45"));
        QTest::keyClick(setpoint, Qt::Key_Return);
        QCOMPARE(link.sent.size(), 4); // the write waits for the read on the line
        serve();
        const QByteArray write = QByteArray::fromHex("1000c80002 04 3EE66666"); // 0.45 as float32
        QCOMPARE(pdus(link.sent).mid(4), (QList<QByteArray>{write, live, setting}));
        auto *runSwitch = surface.findChild<FluentQt::SwitchButton *>();
        QVERIFY(runSwitch);
        runSwitch->setChecked(true);
        serve();
        QCOMPARE(pdus(link.sent).last(), QByteArray::fromHex("050003ff00"));

        now = 1000;
        exceptionAt = 200;
        tickPoller(surface.context());
        serve();
        QCOMPARE(poller->status(), QStringLiteral("第 3 块异常 02 非法数据地址"));
        exceptionAt = -1;

        now = 1500;
        coilsSilent = true;
        tickPoller(surface.context());
        QTRY_COMPARE_WITH_TIMEOUT((serve(), poller->status()), QStringLiteral("第 1 块无响应（从站 1 功能码 1 地址 0）"),
                                  5000);
        coilsSilent = false;

        link.setConnected(false);
        QCOMPARE(poller->status(), QStringLiteral("等待连接"));
        QVERIFY(poller->isWaiting());
        const qsizetype before = link.sent.size();
        link.setConnected(true); // a fresh plan, read at once
        QCOMPARE(link.sent.size(), before + 1);
        QCOMPARE(pdus(link.sent).last(), coils);
        surface.context()->hub()->removeLink(&link);
    }

    // Seen with the PLC tutorial: a reply quicker than the round before left the next block due a moment
    // later, and that block waited for the next tick, a whole period late.
    void pollerReadsABlockDueBetweenTicksWhenDue()
    {
        qint64 now = 0;
        Project project;
        QString error;
        QVERIFY2(Project::load(QStringLiteral(FHMI_EXAMPLES_DIR "/tutorials/10-PLC恒压供水.uidp"), &project, &error),
                 qPrintable(error));
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus_tcp"), {}));
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        surface.context()->setClock([&now]() { return now; });
        const auto reply = [&link](int index) { link.inject(plcReply(link.sent.at(index), {})); };
        const QByteArray coils = QByteArray::fromHex("0100000004");
        const QByteArray live = QByteArray::fromHex("0300640006");
        const QByteArray setting = QByteArray::fromHex("0300c80002");

        surface.context()->hub()->addLink(&link, QStringLiteral("plc_link")); // the coils at 0
        now = 30;
        reply(0); // the live block at 30
        now = 60;
        reply(1);
        reply(2);
        now = 500;
        tickPoller(surface.context());
        now = 515; // the live block is due at 530
        reply(3);
        QCOMPARE(pdus(link.sent), (QList<QByteArray>{coils, live, setting, coils}));
        QTimer *wake = nullptr;
        for (QTimer *timer : surface.context()->modbusPoller()->findChildren<QTimer *>()) {
            wake = timer->isSingleShot() ? timer : wake;
        }
        QVERIFY(wake && wake->isActive());
        QCOMPARE(wake->interval(), 15);
        now = 530;
        QMetaObject::invokeMethod(wake, "timeout");
        QCOMPARE(pdus(link.sent), (QList<QByteArray>{coils, live, setting, coils, live}));
        surface.context()->hub()->removeLink(&link);
    }

    // Without a link card whose link parses Modbus the poller runs on its defaults (500 ms, 1000 ms, slave 1)
    // and waits for a link that can send: a listening link without a device sends nothing until one connects.
    // The temperature controller tutorial plans its four bindings and its chart's two curves (holding
    // register 4 as float32, and 1) into one block.
    void pollerRunsOnItsDefaults()
    {
        Project project;
        QString error;
        QVERIFY2(Project::load(QStringLiteral(FHMI_EXAMPLES_DIR "/tutorials/10-PLC恒压供水.uidp"), &project, &error),
                 qPrintable(error));
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus_tcp"), {}));
        link.setSendable(false); // listening, no device yet
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        ModbusPoller *poller = surface.context()->modbusPoller();
        QCOMPARE(poller->settings(), ModbusPoller::Settings{});
        QCOMPARE(poller->settings().defaultPeriod, 500);
        QCOMPARE(poller->settings().timeoutMs, 1000);
        QCOMPARE(poller->settings().fallbackSlave, 1);
        surface.context()->hub()->addLink(&link, QStringLiteral("plc_link"));
        QCOMPARE(poller->status(), QStringLiteral("等待连接"));
        QVERIFY(link.sent.isEmpty());
        link.setSendable(true);
        QCOMPARE(pdus(link.sent), QList<QByteArray>{QByteArray::fromHex("0100000004")});
        QCOMPARE(poller->status(), QStringLiteral("3 块 · 轮询中"));
        auto *timer = poller->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(timer && timer->isActive());
        QCOMPARE(timer->interval(), 500);
        link.setSendable(false); // the device left
        QCOMPARE(poller->status(), QStringLiteral("等待连接"));
        surface.context()->hub()->removeLink(&link);

        QVERIFY2(Project::load(QStringLiteral(FHMI_EXAMPLES_DIR "/tutorials/02-温控仪监控.uidp"), &project, &error),
                 qPrintable(error));
        FakeLink serial;
        QVERIFY(serial.setParser(QStringLiteral("modbus"), {}));
        RuntimeSurface controller;
        controller.build(project);
        controller.show();
        controller.context()->hub()->addLink(&serial, QStringLiteral("SerialConfigCard_0b8ae5"));
        QCOMPARE(controller.context()->modbusPoller()->blocks(), (QList<ModbusBlock>{{1, 3, 0, 6, 500}}));
        QCOMPARE(serial.sent, QList<QByteArray>{QByteArray::fromHex("010300000006c5c8")});
        controller.context()->hub()->removeLink(&serial);
    }

    // A link card hands the poller its modbusPeriod, modbusTimeout and modbusSlave once its link is connected
    // and parses Modbus, and again as soon as they change: the slave of bindings without a filter, the
    // blocks' default period and how long a read waits. Its status line then reads the connection, then the
    // poller's status, with the blocks as its tooltip; disconnected, the defaults apply again.
    void linkCardSetsUpThePoller()
    {
        qint64 now = 0; // stands still: after the first round nothing is due
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        const QJsonObject props{{"defaultHost", "127.0.0.1"},    {"defaultPort", server.serverPort()},
                                {"defaultParser", "modbus_tcp"}, {"modbusPeriod", 300},
                                {"modbusTimeout", 50},           {"modbusSlave", 7}};
        Project project;
        project.widgets =
            QJsonArray{modbusDisplay("near", 10, 0, 0), modbusDisplay("far", 101, 0, 0), tcpCard("plc", 0, props)};
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        surface.context()->setClock([&now]() { return now; });
        ModbusPoller *poller = surface.context()->modbusPoller();
        QCOMPARE(poller->settings(), ModbusPoller::Settings{}); // the card's link is not connected yet
        auto *card = qobject_cast<HmiWidget *>(surface.findChild<QWidget *>(QStringLiteral("TcpConfigCard")));
        QVERIFY(card);
        QVERIFY(labelShown(card, QStringLiteral("未连接")));
        buttonFor(card, QStringLiteral("连接"))->click();
        QVERIFY(server.waitForNewConnection(5000));
        TcpDevice plc(server.nextPendingConnection());
        QTRY_VERIFY(!plc.requests().isEmpty()); // a slow machine may already have sent the second block
        QElapsedTimer waited;
        waited.start();
        QCOMPARE(poller->settings().defaultPeriod, 300);
        QCOMPARE(poller->settings().timeoutMs, 50);
        QCOMPARE(poller->settings().fallbackSlave, 7);
        QCOMPARE(plc.requests().at(0).mid(6), QByteArray::fromHex("0703000a0001")); // unit 7
        QCOMPARE(poller->blocks(), (QList<ModbusBlock>{{7, 3, 10, 1, 300}, {7, 3, 101, 1, 300}}));
        const QString connection = QStringLiteral("TCP 127.0.0.1:%1").arg(server.serverPort());
        const QString blockTip = QStringLiteral("从站 7 · 功能码 3 · 地址 10–10 · 周期 300 ms\n"
                                                "从站 7 · 功能码 3 · 地址 101–101 · 周期 300 ms");
        // The first round is still going, or already over without a reply: either way the card shows it.
        QLabel *status = nullptr;
        for (QLabel *label : card->findChildren<QLabel *>()) {
            if (label->text().startsWith(connection + QStringLiteral(" · "))) {
                status = label;
            }
        }
        QVERIFY2(status, qPrintable(labelTexts(card).join(QLatin1Char('|'))));
        QVERIFY2(status->text() == connection + QStringLiteral(" · 2 块 · 轮询中") ||
                     status->text() == connection + QStringLiteral(" · 第 1 块无响应（从站 7 功能码 3 地址 10）"),
                 qPrintable(status->text()));
        QCOMPARE(status->toolTip(), blockTip);

        QTRY_VERIFY(plc.requests().size() >= 2); // no reply within the card's 50 ms: the next block
        QVERIFY2(waited.elapsed() < 900, qPrintable(QString::number(waited.elapsed())));
        QCOMPARE(plc.requests().at(1).mid(6), QByteArray::fromHex("070300650001"));
        plc.socket->write(plcReply(plc.requests().at(1), {{101, 42}}));
        QTRY_COMPARE(poller->status(), QStringLiteral("第 1 块无响应（从站 7 功能码 3 地址 10）"));
        QCOMPARE(status->text(), connection + QStringLiteral(" · 第 1 块无响应（从站 7 功能码 3 地址 10）"));
        QCOMPARE(status->toolTip(), blockTip);
        auto *timer = poller->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(timer && timer->isActive());
        QCOMPARE(timer->interval(), 300);

        QJsonObject faster = props;
        faster.insert(QStringLiteral("modbusPeriod"), 200);
        card->setProperties(faster); // at once
        QCOMPARE(poller->settings().defaultPeriod, 200);
        QCOMPARE(poller->blocks(), (QList<ModbusBlock>{{7, 3, 10, 1, 200}, {7, 3, 101, 1, 200}}));
        QCOMPARE(timer->interval(), 200);
        QCOMPARE(status->text(), connection + QStringLiteral(" · 2 块 · 轮询中"));

        buttonFor(card, QStringLiteral("断开"))->click();
        QCOMPARE(status->text(), QStringLiteral("未连接"));
        QCOMPARE(status->toolTip(), QString());
        QCOMPARE(poller->settings(), ModbusPoller::Settings{});
        QVERIFY(poller->isWaiting());
    }

    // Of the link cards whose links are connected and parse Modbus, the first in the document sets the
    // poller up. A card whose link is not connected does not count; one that parses lines neither counts nor
    // shows the poller's status.
    void modbusLinkCardsKeepTheirOwnPollingSettings()
    {
        qint64 now = 0;
        QTcpServer first, second, lines;
        for (QTcpServer *server : {&first, &second, &lines}) {
            QVERIFY(server->listen(QHostAddress::LocalHost, 0));
        }
        const auto props = [](const QTcpServer &server, const char *parser, int period, int timeout, int slave) {
            return QJsonObject{{"defaultHost", "127.0.0.1"}, {"defaultPort", server.serverPort()},
                               {"defaultParser", parser},    {"modbusPeriod", period},
                               {"modbusTimeout", timeout},   {"modbusSlave", slave}};
        };
        Project project;
        auto display = modbusDisplay("pv", 100, 0, 0);
        auto binding = display.value("binding").toObject();
        binding.insert("sourceCardId", DataRoute::Broadcast);
        display.insert("binding", binding);
        project.widgets =
            QJsonArray{display, tcpCard("a", 0, props(first, "modbus_tcp", 300, 50, 7)),
                       tcpCard("b", 260, props(second, "modbus_tcp", 100, 2000, 9)),
                       tcpCard("c", 520, props(lines, "line", 50, 20, 3))};
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        surface.context()->setClock([&now]() { return now; });
        ModbusPoller *poller = surface.context()->modbusPoller();
        const QList<QWidget *> cards = surface.findChildren<QWidget *>(QStringLiteral("TcpConfigCard"));
        QCOMPARE(cards.size(), 3);
        const auto connection = [](const QTcpServer &server) {
            return QStringLiteral("TCP 127.0.0.1:%1").arg(server.serverPort());
        };
        const auto click = [&cards](int card, const char *text) {
            QPushButton *button = buttonFor(cards.at(card), QString::fromUtf8(text));
            QVERIFY(button);
            button->click();
        };

        click(2, "连接");
        QTRY_VERIFY(labelShown(cards.at(2), connection(lines)));
        QCOMPARE(labelWith(cards.at(2), connection(lines))->toolTip(), QString());
        QCOMPARE(poller->settings(), ModbusPoller::Settings{});
        QVERIFY(poller->isWaiting());

        click(1, "连接");
        QTRY_COMPARE(poller->settings(), (ModbusPoller::Settings{100, 2000, 9}));
        QCOMPARE(poller->blocks(), (QList<ModbusBlock>{{9, 3, 100, 1, 100}}));
        QVERIFY(labelShown(cards.at(1), connection(second) + QStringLiteral(" · 1 块 · 轮询中")));
        QVERIFY(labelShown(cards.at(2), connection(lines))); // parses lines: as it was

        click(0, "连接");
        QTRY_COMPARE(poller->settings(), (ModbusPoller::Settings{300, 50, 7}));
        QCOMPARE(poller->blocks(), (QList<ModbusBlock>{{7, 3, 100, 1, 300}, {9, 3, 100, 1, 100}}));
        QVERIFY(labelShown(cards.at(0), connection(first) + QStringLiteral(" · 1 块 · 轮询中")));
        QVERIFY(labelShown(cards.at(1), connection(second) + QStringLiteral(" · 1 块 · 轮询中")));
        QVERIFY(labelShown(cards.at(2), connection(lines)));

        click(0, "断开");
        QCOMPARE(poller->settings(), (ModbusPoller::Settings{100, 2000, 9}));
        QVERIFY(labelShown(cards.at(0), QStringLiteral("未连接")));
        click(1, "断开");
        QCOMPARE(poller->settings(), ModbusPoller::Settings{});
        click(2, "断开");
    }

    // A listening card that parses Modbus cannot send while it has no device, so it is not polled and shows
    // only its own state: no 等待连接, and nothing of the poller's while another Modbus link keeps the poller
    // going. Once a device connects, the poller's status follows the device count (without Modbus bindings
    // 没有 Modbus 绑定, which is the tooltip too, there being no blocks); when it leaves, it goes again.
    void listeningLinkCardShowsThePolling()
    {
        quint16 port = 0;
        {
            QTcpServer probe; // a free port
            QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
            port = probe.serverPort();
        }
        Project project;
        project.widgets = QJsonArray{tcpCard("server", 0,
                                             QJsonObject{{"defaultMode", "服务端"},
                                                         {"defaultHost", "127.0.0.1"},
                                                         {"defaultPort", port},
                                                         {"defaultParser", "modbus_tcp"}})};
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        ModbusPoller *poller = surface.context()->modbusPoller();
        QWidget *card = surface.findChild<QWidget *>(QStringLiteral("TcpConfigCard"));
        QVERIFY(card);
        buttonFor(card, QStringLiteral("连接"))->click();
        const QString listening = QStringLiteral("TCP 服务端 :%1").arg(port);
        QVERIFY2(labelShown(card, listening), qPrintable(labelTexts(card).join(QLatin1Char('|'))));
        QCOMPARE(labelWith(card, listening)->toolTip(), QString());
        QVERIFY(poller->isWaiting());

        FakeLink other; // another Modbus link: the poller is no longer waiting
        QVERIFY(other.setParser(QStringLiteral("modbus_tcp"), {}));
        surface.context()->hub()->addLink(&other);
        QCOMPARE(poller->status(), QStringLiteral("没有 Modbus 绑定"));
        QVERIFY(labelShown(card, listening)); // no device: still nothing of the poller's
        QCOMPARE(labelWith(card, listening)->toolTip(), QString());

        QTcpSocket device;
        device.connectToHost(QHostAddress::LocalHost, port);
        const QString polling = listening + QStringLiteral(" · 1 台设备 · 没有 Modbus 绑定");
        QTRY_VERIFY(labelShown(card, polling));
        QVERIFY(labelWith(card, polling)->toolTip().isEmpty());
        device.disconnectFromHost();
        const QString left = listening + QStringLiteral(" · 0 台设备");
        QTRY_VERIFY(labelShown(card, left));
        QCOMPARE(labelWith(card, left)->toolTip(), QString());
        QCOMPARE(poller->status(), QStringLiteral("没有 Modbus 绑定")); // the other link keeps it going
        surface.context()->hub()->removeLink(&other);
        buttonFor(card, QStringLiteral("断开"))->click();
        QVERIFY(labelShown(card, QStringLiteral("未连接")));
    }

    void modbusAutomaticReadsFollowLocalSwitchAndPeriod()
    {
        auto display = modbusDisplay("display", 20, 500, 0);
        const QJsonObject binding{{"parseMode", ParseMode::Modbus}, {"sourceCardId", "plc"},
                                  {"mbRegIndex", 20}, {"mbPeriod", 500},
                                  {ModbusPoll::EnableParameter, "autoRead"}, {ModbusPoll::PeriodParameter, "pollMs"}};
        display.insert("binding", binding);
        auto point = binding;
        point.insert("mbRegIndex", 22);
        const auto command = [](const QString &id, const QString &function, int address, const QString &value) {
            return QJsonObject{{"id", id}, {"type", "PushButton"},
                               {"properties", QJsonObject{{"text", id}, {"commandMode", "Modbus"}, {"commandTargetId", "plc"},
                                                          {"mbFunc", function}, {"mbAddress", address}, {"mbValue", value}}}};
        };
        Project project;
        project.widgets = {tcpCard("plc", 360, {{"defaultParser", "modbus_tcp"}}), display,
            QJsonObject{{"id", "trend"}, {"type", "RealtimeChart"}, {"properties", QJsonObject{
                {"_curve_0_parseMode", ParseMode::Modbus}, {"_curve_0_regIndex", 24}, {"_curve_0_sourceCardId", "plc"},
                {"_curve_0_mbPollEnableParameter", "autoRead"}, {"_curve_0_mbPollPeriodParameter", "pollMs"}}}},
            QJsonObject{{"id", "switch"}, {"type", "ToggleSwitch"}, {"binding", binding}, {"properties", QJsonObject{
                {"label", "Automatic read"}, {"switchStyle", "自锁按钮"}, {"parameterName", "autoRead"}, {"checked", true},
                {"commandMode", "Modbus"}, {"commandTargetId", "plc"}, {"mbAddress", 99}}}},
            command("read", "03 读保持寄存器", 20, "1"), command("write", "06 写单寄存器", 22, "7")};
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "autoRead"}, {"initialValue", false}},
            QJsonObject{{"name", "pollMs"}, {"initialValue", 1000}}, QJsonObject{{"name", "point"}, {"binding", point}}}}};

        qint64 now = 0;
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus_tcp"), {}));
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        auto *context = surface.context();
        context->setClock([&now] { return now; });
        auto *poller = context->modbusPoller();
        auto *data = context->projectData();
        auto *toggle = buttonFor(context->registeredWidget("switch"), QStringLiteral("Automatic read"));
        auto *read = buttonFor(context->registeredWidget("read"), QStringLiteral("read"));
        auto *write = buttonFor(context->registeredWidget("write"), QStringLiteral("write"));
        QVERIFY(toggle && read && write);
        context->hub()->addLink(&link, "plc");
        QVERIFY(!toggle->isChecked());
        QVERIFY(link.sent.isEmpty());
        QCOMPARE(poller->status(), QStringLiteral("自动读取已暂停"));

        read->click();
        QCOMPARE(pdus(link.sent), QList<QByteArray>{QByteArray::fromHex("0300140001")});
        link.inject(plcReply(link.sent.last(), {{20, 42}}));
        QVERIFY(labelShown(context->registeredWidget("display"), QStringLiteral("42")));
        QVERIFY(!toggle->isChecked());

        toggle->click();
        QCOMPARE(data->parameterSample("autoRead").value, QVariant(true));
        const auto fullRead = QByteArray::fromHex("0300140005");
        QCOMPARE(pdus(link.sent).last(), fullRead);
        QCOMPARE(poller->blocks(), (QList<ModbusBlock>{{1, 3, 20, 5, 1000}}));
        QCOMPARE(link.sent.size(), 2);
        toggle->click();
        QCOMPARE(data->parameterSample("autoRead").value, QVariant(false));
        QVERIFY(poller->blocks().isEmpty());
        write->click();
        QCOMPARE(link.sent.size(), 2);
        link.inject(plcReply(link.sent.last(), {{20, 1}, {22, 10}}));
        QCOMPARE(data->sample("point").value.toInt(), 10);
        QCOMPARE(pdus(link.sent).last(), QByteArray::fromHex("0600160007"));
        QCOMPARE(link.sent.size(), 3);
        link.inject(plcReply(link.sent.last(), {}));
        QVERIFY(!toggle->isChecked());
        now = 2000;
        tickPoller(context);
        QCOMPARE(link.sent.size(), 3);

        QVERIFY(data->setParameter("autoRead", "true"));
        QVERIFY(toggle->isChecked());
        QCOMPARE(link.sent.size(), 4);
        QCOMPARE(pdus(link.sent).last(), fullRead);
        link.inject(plcReply(link.sent.last(), {}));
        now = 2050;
        QVERIFY(data->setParameter("pollMs", "250"));
        QCOMPARE(poller->blocks(), (QList<ModbusBlock>{{1, 3, 20, 5, 250}}));
        now = 2200;
        tickPoller(context);
        QCOMPARE(link.sent.size(), 4);
        now = 2250;
        tickPoller(context);
        QCOMPARE(link.sent.size(), 5);
        QCOMPARE(pdus(link.sent).last(), fullRead);

        QVERIFY(data->setParameter("pollMs", "250.5"));
        QVERIFY(poller->blocks().isEmpty());
        link.inject(plcReply(link.sent.last(), {}));
        now = 3250;
        tickPoller(context);
        QCOMPARE(link.sent.size(), 5);
        QVERIFY(data->setParameter("pollMs", "0"));
        QCOMPARE(poller->blocks(), (QList<ModbusBlock>{{1, 3, 20, 5, 500}}));
        QCOMPARE(link.sent.size(), 6);
        QVERIFY(!data->setParameter("pollMs", "invalid", true));
        QVERIFY(poller->blocks().isEmpty());
        link.inject(plcReply(link.sent.last(), {}));
        now = 5000;
        tickPoller(context);
        QCOMPARE(link.sent.size(), 6);
        context->hub()->removeLink(&link);
    }

    void modbusPollControlsFilterRoutedSpansBeforeMerging()
    {
        const auto point = [](const QString &name, const QString &route, int address, const QString &gate, int period) {
            return QJsonObject{{"name", name}, {"binding", QJsonObject{{"parseMode", ParseMode::Modbus},
                {"sourceCardId", route}, {"mbRegIndex", address}, {"mbPeriod", period}, {ModbusPoll::EnableParameter, gate}}}};
        };
        Project project;
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "readExtra"}, {"initialValue", false}},
            QJsonObject{{"name", "number"}, {"initialValue", 1}}, point("base", "first", 10, {}, 1000),
            point("extra", "first", 13, "readExtra", 100), point("missing", "first", 15, "unknown", 100),
            point("wrongType", "first", 17, "number", 100), point("other", "second", 13, {}, 1200)}}};
        qint64 now = 0;
        FakeLink first, second;
        QVERIFY(first.setParser("modbus_tcp", {}));
        QVERIFY(second.setParser("modbus_tcp", {}));
        RuntimeContext context;
        context.configureData(project);
        context.setClock([&now] { return now; });
        context.hub()->addLink(&first, "first");
        context.hub()->addLink(&second, "second");
        context.setActive(true);

        const auto base = QByteArray::fromHex("03000a0001");
        QCOMPARE(pdus(first.sent), QList<QByteArray>{base});
        QCOMPARE(pdus(second.sent), QList<QByteArray>{QByteArray::fromHex("03000d0001")});
        QCOMPARE(context.modbusPoller()->blocks(), (QList<ModbusBlock>{{1, 3, 10, 1, 1000}, {1, 3, 13, 1, 1200}}));
        first.inject(plcReply(first.sent.last(), {}));
        second.inject(plcReply(second.sent.last(), {}));

        QVERIFY(context.projectData()->setParameter("readExtra", "true"));
        QCOMPARE(pdus(first.sent), (QList<QByteArray>{base, QByteArray::fromHex("03000a0004")}));
        QCOMPARE(second.sent.size(), 1);
        QCOMPARE(context.modbusPoller()->blocks(), (QList<ModbusBlock>{{1, 3, 10, 4, 100}, {1, 3, 13, 1, 1200}}));
        QVERIFY(context.projectData()->setParameter("readExtra", "false"));
        QCOMPARE(context.modbusPoller()->blocks(), (QList<ModbusBlock>{{1, 3, 10, 1, 1000}, {1, 3, 13, 1, 1200}}));
        first.inject(plcReply(first.sent.last(), {}));
        QCOMPARE(pdus(first.sent).last(), base);
        QCOMPARE(second.sent.size(), 1);
    }

    void modbusDesignerOffersTypedPollingParameters()
    {
        Project project;
        project.widgets = {tcpCard("plc", 0, {{"defaultParser", "modbus_tcp"}})};
        const QJsonObject point{{"name", "sensor"}, {"binding", QJsonObject{{"parseMode", ParseMode::Modbus},
                                                                          {"sourceCardId", "plc"}}}};
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "enabled"}, {"initialValue", false}},
            QJsonObject{{"name", "period"}, {"initialValue", 500}}, QJsonObject{{"name", "text"}, {"initialValue", "500"}},
            point}}};
        DevicePointForm form(nullptr);
        form.setPoint(project, point);
        form.show();
        auto *gate = form.findChild<FluentQt::ComboBox *>(QStringLiteral("binding.") + ModbusPoll::EnableParameter);
        auto *period = form.findChild<FluentQt::ComboBox *>(QStringLiteral("binding.") + ModbusPoll::PeriodParameter);
        QVERIFY(gate && period);
        QCOMPARE(gate->count(), 2);
        QCOMPARE(period->count(), 2);
        QCOMPARE(gate->itemData(1).toString(), QStringLiteral("enabled"));
        QCOMPARE(period->itemData(1).toString(), QStringLiteral("period"));
        gate->setCurrentIndex(1);
        period->setCurrentIndex(1);
        QCOMPARE(form.binding().value(ModbusPoll::EnableParameter).toString(), QStringLiteral("enabled"));
        QCOMPARE(form.binding().value(ModbusPoll::PeriodParameter).toString(), QStringLiteral("period"));

        CanvasItem chart(QStringLiteral("RealtimeChart"), {}, QStringLiteral("trend"));
        chart.setPropertyValue(QStringLiteral("_curve_0_parseMode"), ParseMode::Modbus);
        CanvasItem toggle(QStringLiteral("ToggleSwitch"), {}, QStringLiteral("switch"));
        PropertyEditor editor;
        editor.setProject(&project);
        editor.showItem(&chart);
        editor.show();
        auto *curveGate = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("自动读取开关参数")));
        QVERIFY(curveGate);
        QCOMPARE(curveGate->itemData(1).toString(), QStringLiteral("enabled"));
        curveGate->setCurrentIndex(1);
        QCOMPARE(chartCurveBinding(chart.properties(), 0).value(ModbusPoll::EnableParameter).toString(), QStringLiteral("enabled"));

        editor.showItem(&toggle);
        auto *local = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("布尔工程参数")));
        QVERIFY(local);
        QCOMPARE(local->count(), 2);
        QCOMPARE(local->itemData(1).toString(), QStringLiteral("enabled"));
        local->setCurrentIndex(1);
        QCOMPARE(toggle.properties().value("parameterName").toString(), QStringLiteral("enabled"));
        QTRY_VERIFY(!labelShown(&editor, QStringLiteral("发送模式")));
        QVERIFY(!labelShown(&editor, QStringLiteral("解析模式")));
    }

    // Each block is read at its own period, on a clock the test steps; a block of a tab page in the
    // background is not read, and one that comes into view is read at once. A binding with no period
    // of its own is read at the default 500 ms.
    void pollerReadsEachBlockAtItsPeriod()
    {
        qint64 now = 0;
        Project project;
        project.widgets = QJsonArray{
            QJsonObject{{"id", "tabs"},
                        {"type", "TabWidget"},
                        {"geometry", QJsonObject{{"x", 0}, {"y", 0}, {"w", 400}, {"h", 300}}},
                        {"properties", QJsonObject{{"tabNames", "A\nB\nC"}}},
                        {"children", QJsonArray{modbusDisplay("fast", 0, 100, 0), modbusDisplay("slow", 50, 300, 0),
                                                modbusDisplay("other", 200, 0, 1)}}}};
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus_tcp"), {}));
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        surface.context()->setClock([&now]() { return now; });
        ModbusPoller *poller = surface.context()->modbusPoller();
        QSignalSpy statuses(poller, &ModbusPoller::statusChanged);

        QHash<int, int> reads; // by start address
        int answered = 0;
        const auto serve = [&]() {
            while (answered < link.sent.size()) {
                const QByteArray adu = link.sent.at(answered++);
                ++reads[quint8(adu.at(8)) << 8 | quint8(adu.at(9))];
                link.inject(plcReply(adu, {}));
            }
        };
        const auto run = [&](qint64 until) {
            for (; now <= until; now += 100) {
                tickPoller(surface.context());
                serve();
            }
        };
        surface.context()->hub()->addLink(&link);
        QCOMPARE(statuses.size(), 1);
        QCOMPARE(statuses.at(0).at(0).toString(), QStringLiteral("2 块 · 轮询中"));
        serve();
        QCOMPARE(poller->status(), QStringLiteral("2 块 · 正常"));
        auto *timer = poller->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(timer);
        QCOMPARE(timer->interval(), 100);
        now = 100;
        run(1200);
        QCOMPARE(reads.value(0), 13); // every 100 ms from 0 to 1200
        QCOMPARE(reads.value(50), 5); // every 300 ms
        QCOMPARE(reads.value(200), 0);

        auto *tabs = surface.findChild<QTabWidget *>();
        QVERIFY(tabs);
        tabs->setCurrentIndex(1);
        reads.clear();
        run(2500);
        QCOMPARE(reads, (QHash<int, int>{{200, 3}})); // at 1300, 1800 and 2300, and nothing from page A
        QCOMPARE(poller->status(), QStringLiteral("1 块 · 正常"));
        QCOMPARE(poller->toolTip(), QStringLiteral("从站 1 · 功能码 3 · 地址 200–200 · 周期 500 ms"));
        tabs->setCurrentIndex(2);
        const qsizetype sent = link.sent.size();
        run(2800);
        QCOMPARE(link.sent.size(), sent);
        QCOMPARE(poller->status(), QStringLiteral("没有 Modbus 绑定"));
        QCOMPARE(poller->toolTip(), QStringLiteral("没有 Modbus 绑定"));
        surface.context()->hub()->removeLink(&link);
        QCOMPARE(poller->status(), QStringLiteral("等待连接"));
    }

    void linkCardsFitTheirRows_data()
    {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QString>("mode");
        for (const char *mode : {"完整", "简洁", "单行"}) {
            QTest::addRow("serial %s", mode) << QStringLiteral("SerialConfigCard") << QString::fromUtf8(mode);
        }
        for (const char *type : {"TcpConfigCard", "MqttConfigCard", "UdpConfigCard", "CanConfigCard"}) {
            for (const char *mode : {"完整", "简洁"}) {
                QTest::addRow("%s %s", type, mode) << QString::fromLatin1(type) << QString::fromUtf8(mode);
            }
        }
    }

    // A link card has one button, text only and of fixed width, at the right end of its last visible row
    // (or of the single-row strip). The card is never shorter than its rows: their height fits the default
    // size, and asked for 60 px the card takes that height and its rows still do not overlap.
    void linkCardsFitTheirRows()
    {
        QFETCH(QString, type);
        QFETCH(QString, mode);
        std::unique_ptr<HmiWidget> card(createHmiWidget(type, QJsonObject{{"displayMode", mode}}));
        QVERIFY(card);
        card->show();
        const int minimum = card->minimumSizeHint().height();
        qInfo().noquote() << type << mode << "minimumSizeHint" << card->minimumSizeHint().width() << "x" << minimum;
        QVERIFY2(minimum <= card->meta().defaultHeight, qPrintable(QString::number(minimum)));
        if (mode == QStringLiteral("单行")) {
            QVERIFY2(minimum <= 48, qPrintable(QString::number(minimum))); // the strips of the examples: 48 and 50 px
        }
        QCOMPARE(card->minimumHeight(), minimum);
        QCOMPARE(card->height(), std::max(card->meta().minHeight, minimum));
        CanvasItem fresh(type, {{"displayMode", mode}}, QString());
        QCOMPARE(fresh.size().height(), fresh.minimumHeight());

        QList<QPushButton *> buttons;
        for (QPushButton *button : card->findChildren<QPushButton *>()) {
            if (button->text() == QStringLiteral("连接")) {
                buttons.append(button);
            }
        }
        QCOMPARE(buttons.size(), 1);
        QPushButton *button = buttons.first();
        QVERIFY(button->icon().isNull());
        QCOMPARE(button->minimumWidth(), button->maximumWidth());
        QGridLayout *grid = fieldGrid(card.get());
        QVERIFY(grid);
        QLayout *owner = nullptr;
        int ownerRow = -1;
        int lastRow = -1;
        for (int i = 0; i < grid->count(); ++i) {
            int row = 0, column = 0, rows = 0, columns = 0;
            grid->getItemPosition(i, &row, &column, &rows, &columns);
            lastRow = std::max(lastRow, row);
            QLayoutItem *item = grid->itemAt(i);
            if (item->widget() == button) {
                owner = grid;
                ownerRow = row;
            } else if (item->layout() && item->layout()->indexOf(button) >= 0) {
                owner = item->layout();
                ownerRow = row;
            }
        }
        QVERIFY(owner);
        QCOMPARE(ownerRow, lastRow);
        if (mode == QStringLiteral("单行")) {
            QCOMPARE(owner, grid);
        } else {
            auto *row = qobject_cast<QHBoxLayout *>(owner); // the last field, stretching, then the button
            QVERIFY(row);
            QCOMPARE(row->count(), 2);
            QCOMPARE(row->indexOf(button), 1);
            QCOMPARE(row->stretch(0), 1);
            QCOMPARE(row->stretch(1), 0);
        }

        card->resize(card->meta().defaultWidth, 60);
        QCOMPARE(card->height(), std::max(60, minimum));
        card->layout()->activate();
        QMap<int, QRect> rows;
        for (int i = 0; i < grid->count(); ++i) {
            if (grid->itemAt(i)->isEmpty()) {
                continue; // CAN hides model-specific rows without removing them from the grid.
            }
            int row = 0, column = 0, rowSpan = 0, columnSpan = 0;
            grid->getItemPosition(i, &row, &column, &rowSpan, &columnSpan);
            rows[row] |= grid->itemAt(i)->geometry();
        }
        QLayoutItem *header = card->layout()->itemAt(0);
        QRect previous = header->isEmpty() ? QRect() : header->geometry();
        for (const QRect &rect : std::as_const(rows)) {
            QVERIFY2(!previous.isValid() || rect.top() > previous.bottom(),
                     qPrintable(QStringLiteral("a row at y %1 overlaps the one ending at %2")
                                    .arg(rect.top())
                                    .arg(previous.bottom())));
            previous = rect;
        }
        QVERIFY(previous.bottom() < card->height());
    }

    // The designer keeps a link card at least as tall as its rows: a smaller height takes the minimum,
    // fewer rows (简洁) lower the minimum and keep the height, more rows raise it, and a card saved shorter
    // grows on opening. The single-row serial strip of the examples keeps its 50 px.
    // Closing Studio with a widget selected crashed: the scene, deleted with its page, emitted selectionChanged for
    // the item it took away, and the page rebuilt the property panel from a project already destroyed. A scene
    // going away tells nobody.
    void destroyedSceneEmitsNothing()
    {
        auto *scene = new DesignScene;
        QString error;
        QVERIFY2(scene->loadWidgets(QJsonArray{QJsonObject{
                                        {"id", "label"},
                                        {"type", "Label"},
                                        {"geometry", QJsonObject{{"x", 0}, {"y", 0}, {"w", 120}, {"h", 30}}}}},
                                    &error),
                 qPrintable(error));
        scene->findItem(QStringLiteral("label"))->setSelected(true);
        QSignalSpy selection(scene, &QGraphicsScene::selectionChanged);
        delete scene;
        QCOMPARE(selection.count(), 0);
    }

    void designerKeepsLinkCardsTallEnough()
    {
        DesignScene scene;
        QString error;
        QVERIFY2(scene.loadWidgets(
                     QJsonArray{QJsonObject{{"id", "tcp"},
                                            {"type", "TcpConfigCard"},
                                            {"geometry", QJsonObject{{"x", 0}, {"y", 0}, {"w", 360}, {"h", 250}}}},
                                QJsonObject{{"id", "old"},
                                            {"type", "TcpConfigCard"},
                                            {"geometry", QJsonObject{{"x", 0}, {"y", 300}, {"w", 360}, {"h", 120}}}}},
                     &error),
                 qPrintable(error));
        CanvasItem *tcp = scene.findItem(QStringLiteral("tcp"));
        QVERIFY(tcp);
        const qreal full = tcp->minimumHeight();
        QVERIFY(full > 100 && full <= 250);
        QCOMPARE(scene.findItem(QStringLiteral("old"))->size().height(), full);
        QCOMPARE(scene.widgetsJson().at(1).toObject().value("geometry").toObject().value("h").toDouble(), full);

        PropertyEditor editor;
        editor.setScene(&scene);
        editor.resize(360, 1400);
        editor.showItem(tcp);
        editor.show();
        QApplication::processEvents();
        auto *height = qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("高度")));
        QVERIFY(height);
        QCOMPARE(height->minimum(), int(std::ceil(full)));
        height->setValue(100);
        QCOMPARE(tcp->size().height(), full);
        tcp->setSize(QSizeF(360, 100)); // as the resize handles do
        QCOMPARE(tcp->size().height(), full);

        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("显示模式")));
        QVERIFY(mode);
        mode->setCurrentText(QStringLiteral("简洁"));
        const qreal brief = tcp->minimumHeight();
        QVERIFY(brief < full);
        QCOMPARE(tcp->size().height(), brief);
        QCOMPARE(height->minimum(), int(std::ceil(brief)));
        tcp->setSize(QSizeF(360, brief));
        mode->setCurrentText(QStringLiteral("完整"));
        QCOMPARE(tcp->size().height(), full);
        QCOMPARE(height->value(), int(std::ceil(full)));

        tcp->setSize(QSizeF(360, 350));
        tcp->setPropertyValue(QStringLiteral("title"), QStringLiteral("PLC"));
        QCOMPARE(tcp->size().height(), 350.0); // ordinary edits keep the user's chosen height
        QCOMPARE(tcp->widget()->height(), 350);
        std::unique_ptr<CanvasItem> restored(CanvasItem::fromJson(tcp->toJson(), QString()));
        QCOMPARE(restored->size().height(), 350.0);

        Project project;
        QVERIFY2(Project::load(QStringLiteral(FHMI_EXAMPLES_DIR "/tutorials/04-环境监测站.uidp"), &project, &error),
                 qPrintable(error));
        DesignScene example;
        QVERIFY2(example.loadWidgets(project.widgets, &error), qPrintable(error));
        bool found = false;
        for (CanvasItem *item : example.topLevelItems()) {
            if (item->typeName() == QLatin1String("SerialConfigCard")) {
                QCOMPARE(item->size().height(), 50.0);
                found = true;
            }
        }
        QVERIFY(found);
    }

    void canConnectionErrorsUseOneFlyoutWithoutGrowingTheCard()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        RuntimeContext context;
        std::unique_ptr<HmiWidget> card(createHmiWidget(
            "CanConfigCard", {{"defaultAdapter", "ZLG"}, {"zlgModel", "USBCAN-II"},
                              {"dbcFile", directory.filePath(QString(120, QLatin1Char('x')) + ".dbc")}}));
        card->attach(&context);
        card->show();
        QApplication::processEvents();
        const int before = card->height();
        QSignalSpy notifications(&context, &RuntimeContext::notificationRequested);
        QPushButton *connectButton = nullptr;
        for (auto *button : card->findChildren<QPushButton *>()) {
            if (button->text() == QStringLiteral("连接")) {
                connectButton = button;
            }
        }
        QVERIFY(connectButton);
        QTest::mouseClick(connectButton, Qt::LeftButton);
        QCOMPARE(notifications.size(), 1);
        const QString detail = notifications.first().at(1).toString();
        QVERIFY(detail.contains(directory.path()));
        bool failed = false;
        for (auto *label : card->findChildren<QLabel *>()) {
            QVERIFY(label->text() != detail);
            if (label->text() == QStringLiteral("连接失败")) {
                QCOMPARE(label->toolTip(), detail);
                failed = true;
            }
        }
        QVERIFY(failed);
        QCOMPARE(card->height(), before);
        QTest::mouseClick(connectButton, Qt::LeftButton);
        QCOMPARE(notifications.size(), 1);
        card->detach();
    }

    void canSignalRenameMigratesReferencesAndPreservesFeedbackPairs()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFile dbc(directory.filePath(QStringLiteral("feedback.dbc")));
        QVERIFY(dbc.open(QIODevice::WriteOnly));
        const QByteArray definition = "BO_ 256 HMI: 8 Node\n SG_ ready : 16|1@1+ (1,0) [0|1] \"\" Node\n"
                                      "BO_ 257 IO: 8 Node\n SG_ rpm : 0|16@1+ (1,0) [0|8000] \"rpm\" Node\n"
                                      " SG_ ready : 16|1@1+ (1,0) [0|1] \"\" Node\n";
        QCOMPARE(dbc.write(definition), definition.size());
        dbc.close();
        const QString original = QStringLiteral("100 rpm : 0|16@1+ (1,0) [0|8000] \"rpm\"");
        const QString renamed = QStringLiteral("100 shaftRpm : 0|16@1+ (1,0) [0|8000] \"rpm\"");
        const QJsonObject binding{{"parseMode", ParseMode::CanField}, {"sourceCardId", "can"}, {"key", "0x100.rpm"}};
        const QJsonObject send{{"commandMode", "CAN"}, {"canId", "HMI"}, {"commandTargetId", "can"},
                               {"commandTemplate", "rpm={value}; ready=1"}, {"command", "1500"}};
        const auto widget = [](const QString &id, const QString &type, const QJsonObject &props = {},
                               const QJsonObject &binding = {}) {
            return QJsonObject{{"id", id}, {"type", type}, {"properties", props}, {"binding", binding}};
        };
        auto broadcast = send;
        broadcast.insert("commandTargetId", DataRoute::Broadcast);
        Project draft;
        draft.widgets = {widget("can", "CanConfigCard", {{"dbcFile", dbc.fileName()}, {"canSignals", original},
                                                          {"canTxInitialState", "HMI=IO"}}),
                         widget("other", "CanConfigCard"),
                         widget("display", "NumericDisplay", {}, binding),
                         widget("timing", "DigitalTimingChart", {{"timingSource", TimingSource::Channels},
                             {"_curve_0_parseMode", ParseMode::CanField}, {"_curve_0_sourceCardId", "can"},
                             {"_curve_0_key", "0x100.rpm"}}),
                         widget("send", "PushButton", send),
                         widget("broadcast", "PushButton", broadcast)};
        draft.logic.insert("points", QJsonArray{QJsonObject{{"name", "Speed"}, {"binding", binding}}});

        const auto rows = stageCanSignalEdit(draft, QStringLiteral("can"), {renamed, {{"0x100.rpm", "0x100.shaftRpm"}}});
        QCOMPARE(rows.size(), 6);
        const auto props = [&](int row) { return draft.widgets.at(row).toObject().value("properties").toObject(); };
        const auto point = draft.logic.value("points").toArray().first().toObject();
        QCOMPARE(point.value("binding").toObject().value("key").toString(), QStringLiteral("0x100.shaftRpm"));
        QCOMPARE(draft.widgets.at(2).toObject().value("binding").toObject().value("key").toString(),
                 QStringLiteral("0x100.shaftRpm"));
        QCOMPARE(props(3).value("_curve_0_key").toString(), QStringLiteral("0x100.shaftRpm"));
        QCOMPARE(props(4).value("commandTemplate").toString(), QStringLiteral("shaftRpm={value}; ready=1"));
        QCOMPARE(props(5).value("commandTemplate"), send.value("commandTemplate"));
        const auto mapping = props(0).value("canTxInitialState").toString().split(u'\n');
        QVERIFY(mapping.contains(QStringLiteral("HMI.shaftRpm=IO.rpm")));
        QVERIFY(mapping.contains(QStringLiteral("HMI.ready=IO.ready")));
        const auto set = CanSignalSet::build(designerCanDatabase(&draft, dbc.fileName()), renamed);
        QVERIFY(set);
        QVERIFY(CanInitialState::build(*set, mapping.join(u'\n'), nullptr));
        const auto cmd = CommandEncoder::buttonFromProperties(props(4), {});
        QVERIFY(cmd.command);
        const auto prepared = set->preparePayload(cmd.command->can);
        QVERIFY(prepared);
        QCOMPARE(prepared->frame.data.left(3), QByteArray::fromHex("DC0501"));
    }

    // Bindings and previews see CAN definitions in the current scene, before the project is saved.
    void bindingSeesUnsavedCanCard()
    {
        DesignScene scene;
        QString error;
        QVERIFY2(scene.loadWidgets(
                     QJsonArray{QJsonObject{{"id", "can"},
                                            {"type", "CanConfigCard"},
                                            {"properties", QJsonObject{{"canSignals", "123 LED_RED : 4|1@1+ (1,0) [0|1]"}}},
                                            {"geometry", QJsonObject{{"x", 0}, {"y", 0}, {"w", 380}, {"h", 270}}}},
                                QJsonObject{{"id", "volt"},
                                            {"type", "NumericDisplay"},
                                            {"geometry", QJsonObject{{"x", 400}, {"y", 0}, {"w", 170}, {"h", 90}}}},
                                QJsonObject{{"id", "command"}, {"type", "PushButton"},
                                            {"properties", QJsonObject{{"commandMode", "CAN"}, {"commandTargetId", "can"},
                                                                       {"canId", "123"}, {"command", "1"},
                                                                       {"commandTemplate", "LED_REDD={value}"}}}}},
                     &error),
                 qPrintable(error));
        Project project; // saved before the card was there
        PropertyEditor editor;
        editor.setProject(&project);
        editor.setScene(&scene);
        editor.showItem(scene.findItem(QStringLiteral("volt")));
        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("解析模式")));
        QVERIFY(mode);
        QVERIFY(mode->findData(ParseMode::CanSignal) >= 0);

        auto *command = scene.findItem(QStringLiteral("command"));
        editor.showItem(command);
        editor.show();
        auto *preview = editor.findChild<QPushButton *>(QStringLiteral("sendPreview"));
        QVERIFY(preview);
        const auto previewText = [&]() {
            preview->click();
            QPointer<QDialog> dialog = editor.findChild<QDialog *>(QStringLiteral("commandPreviewDialog"));
            auto *output = dialog ? dialog->findChild<QPlainTextEdit *>(QStringLiteral("commandPreviewOutput")) : nullptr;
            const QString text = output ? output->toPlainText() : QString();
            if (dialog) {
                dialog->reject();
                if (!QTest::qWaitFor([&] { return dialog.isNull(); }))
                    return QString();
            }
            return text;
        };
        QVERIFY(previewText().contains(QStringLiteral("没有信号 LED_REDD")));
        command->setPropertyValue(QStringLiteral("commandTemplate"), QStringLiteral("LED_RED={value}"));
        QVERIFY(previewText().contains(QStringLiteral("信号赋值 LED_RED=1")));
        command->setPropertyValue(QStringLiteral("command"), QStringLiteral("2"));
        QVERIFY(previewText().contains(QStringLiteral("超出")));
    }

    // HEX and Modbus publish complete frames. Line parsing retains the incoming raw units.
    void linkReportsWholeFrames()
    {
        FakeLink link;
        QString error;
        QVERIFY2(link.setParser(QStringLiteral("hex"), jsonObject(kHexConfigA), &error), qPrintable(error));
        QSignalSpy raw(&link, &Link::rawReceived);
        QSignalSpy wire(&link, &Link::wireReceived);
        QSignalSpy messages(&link, &Link::messageReceived);
        QByteArray bad = kFrameA;
        bad[bad.size() - 1] = char(bad.back() ^ 1);
        link.inject(bad);
        QCOMPARE(rawOf(wire), QList<QByteArray>{bad});
        QVERIFY(raw.isEmpty());
        QVERIFY(messages.isEmpty());
        const QByteArray stream = QByteArray::fromHex("1234") + kFrameA + kFrameA2;
        link.inject(stream.left(5));
        QVERIFY(raw.isEmpty());
        link.inject(stream.mid(5));
        QCOMPARE(rawOf(raw), (QList<QByteArray>{kFrameA, kFrameA2}));
        QCOMPARE(messages.size(), 2);
        QCOMPARE(messageValue(messages, 0, "temp"), -10);
        QCOMPARE(messageValue(messages, 1, "hum"), 40);

        raw.clear();
        messages.clear();
        QVERIFY(link.setParser(QStringLiteral("hex"), jsonObject(kHexConfigIdle)));
        link.inject(QByteArray::fromHex("7E01"));
        link.inject(QByteArray::fromHex("02"));
        QVERIFY(raw.isEmpty());
        QTRY_COMPARE(rawOf(raw), QList<QByteArray>{QByteArray::fromHex("7E0102")});
        QCOMPARE(messageValue(messages, 0, "a"), 1);

        raw.clear();
        QVERIFY(link.setParser(QStringLiteral("line"), {}));
        link.inject("a=1\nb=");
        QCOMPARE(rawOf(raw), QList<QByteArray>{QByteArray("a=1\nb=")});

        raw.clear();
        wire.clear();
        QVERIFY(link.setParser(QStringLiteral("modbus"), {}));
        const auto pdu = QByteArray::fromHex("010304000A0014");
        const auto response = pdu + modbusCrc(pdu);
        link.inject(response.left(4));
        QVERIFY(raw.isEmpty());
        link.inject(response.mid(4));
        QCOMPARE(rawOf(raw), QList<QByteArray>{response});
        QCOMPARE(rawOf(wire), (QList<QByteArray>{response.left(4), response.mid(4)}));
    }

    // Over TCP: a client reports whole frames; a server keeps a parser and an idle timer per
    // peer, so two devices' bytes never mix.
    void tcpLinksReportWholeFrames()
    {
        QTcpServer device;
        QVERIFY(device.listen(QHostAddress::LocalHost, 0));
        TcpClientLink client;
        QString error;
        QVERIFY2(client.setParser(QStringLiteral("hex"), jsonObject(kHexConfigA), &error), qPrintable(error));
        QSignalSpy raw(&client, &Link::rawReceived);
        QSignalSpy messages(&client, &Link::messageReceived);
        client.connectTo(QStringLiteral("127.0.0.1"), device.serverPort());
        QVERIFY(device.waitForNewConnection(5000));
        QTcpSocket *socket = device.nextPendingConnection();
        QTRY_VERIFY(client.isConnected());
        socket->write(QByteArray::fromHex("00") + kFrameA + kFrameA2);
        QTRY_COMPARE(rawOf(raw), (QList<QByteArray>{kFrameA, kFrameA2}));
        QCOMPARE(messageValue(messages, 1, "cmd"), 2);

        TcpServerLink server; // parses lines
        QVERIFY2(server.listen(QStringLiteral("127.0.0.1"), 0, &error), qPrintable(error));
        const quint16 port = quint16(server.description().section(QLatin1Char(':'), -1).toUInt());
        QSignalSpy serverRaw(&server, &Link::rawReceived);
        QSignalSpy serverMessages(&server, &Link::messageReceived);
        QTcpSocket first;
        QTcpSocket second;
        first.connectToHost(QHostAddress::LocalHost, port);
        second.connectToHost(QHostAddress::LocalHost, port);
        QTRY_COMPARE(server.clientCount(), 2);
        first.write("a=1");
        QTRY_COMPARE(serverRaw.size(), 1); // the server holds the first peer's unfinished record
        second.write("b=2\n");
        first.write("0\n");
        QTRY_COMPARE(serverMessages.size(), 2);
        const QList<Message> records{serverMessages.at(0).first().value<Message>(),
                                     serverMessages.at(1).first().value<Message>()};
        QVERIFY(records.contains(Message{{"a", 10LL}}));
        QVERIFY(records.contains(Message{{"b", 2LL}}));
        const auto sourceA = serverRaw.first().at(1).value<DataSource>();
        const auto source0 = serverMessages.at(0).at(1).value<DataSource>();
        const auto source1 = serverMessages.at(1).at(1).value<DataSource>();
        QVERIFY(source0.stream != source1.stream);
        QVERIFY(source0.endpoint != source1.endpoint);
        QVERIFY(server.send("ONLY_A", sourceA.endpoint));
        QTRY_COMPARE(first.bytesAvailable(), 6);
        QCOMPARE(first.readAll(), QByteArray("ONLY_A"));
        QCOMPARE(second.bytesAvailable(), 0);
        // Peers that connect after a change of parser frame on silence, each with its own timer.
        serverRaw.clear();
        serverMessages.clear();
        QVERIFY(server.setParser(QStringLiteral("hex"), jsonObject(kHexConfigIdle)));
        QTcpSocket third;
        QTcpSocket fourth;
        third.connectToHost(QHostAddress::LocalHost, port);
        fourth.connectToHost(QHostAddress::LocalHost, port);
        QTRY_COMPARE(server.clientCount(), 4);
        third.write(QByteArray::fromHex("7E03"));
        fourth.write(QByteArray::fromHex("7E04"));
        QTRY_COMPARE(serverMessages.size(), 2);
        QList<QByteArray> units = rawOf(serverRaw);
        std::sort(units.begin(), units.end());
        QCOMPARE(units, (QList<QByteArray>{QByteArray::fromHex("7E03"), QByteArray::fromHex("7E04")}));
        server.close();

        QVERIFY(server.setParser(QStringLiteral("modbus_tcp"), {}));
        RuntimeContext context;
        context.hub()->addLink(&server, QStringLiteral("Server"));
        ModbusNeed offlineNeed;
        offlineNeed.table = QStringLiteral("hr");
        offlineNeed.route = {QStringLiteral("Server"), sourceA.endpoint};
        context.setCurveNeeds(this, {offlineNeed});
        context.setActive(true);
        QSignalSpy errors(&server, &Link::errorOccurred);
        QVERIFY(server.listen(QStringLiteral("127.0.0.1"), 0, &error));
        context.modbusPoller()->poll();
        QVERIFY(errors.isEmpty());
        QVERIFY(context.modbusPoller()->isWaiting()); // the configured peer is gone, although TCP is listening.
    }

    // A HEX byte binding on a hex link gets whole frames: no header or footer to fill in, and
    // byteOffset counts from the frame's first byte.
    void hexBindingReadsWholeFrames()
    {
        Project project;
        project.widgets = QJsonArray{QJsonObject{{"id", "temp"},
                                                 {"type", "NumericDisplay"},
                                                 {"geometry", QJsonObject{{"x", 10}, {"y", 10}, {"w", 160}, {"h", 90}}},
                                                 {"properties", QJsonObject{{"decimals", "0"}}},
                                                 {"binding", QJsonObject{{"parseMode", "HEX字节提取"},
                                                                         {"byteOffset", 4},
                                                                         {"dataType", "int16"},
                                                                         {"byteOrder", "小端(LE)"}}}}};
        RuntimeSurface surface;
        surface.build(project);
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("hex"), jsonObject(kHexConfigA)));
        surface.context()->hub()->addLink(&link);
        for (const char c : QByteArray::fromHex("55") + kFrameA) {
            link.inject(QByteArray(1, c));
        }
        QVERIFY(labelTexts(&surface).contains(QStringLiteral("-10")));
        surface.context()->hub()->removeLink(&link);
    }

    // A card with its own mode frames with its own parserConfig; left empty, it takes the
    // project's when the modes match.
    void linkCardsUseTheirOwnFrameFormat_data()
    {
        QTest::addColumn<QByteArray>("projectParser");
        QTest::addColumn<QByteArray>("cardConfig");
        QTest::addColumn<QByteArray>("frame");
        QTest::addColumn<bool>("withFields");
        QTest::newRow("own") << QByteArray("line") << QByteArray(kHexConfigA) << kFrameA << true;
        QTest::newRow("project's") << QByteArray("hex") << QByteArray("{}") << kFrameA << true;
        QTest::newRow("defaults") << QByteArray("line") << QByteArray("{}") << QByteArray::fromHex("AA550155AA")
                                  << false;
    }

    void linkCardsUseTheirOwnFrameFormat()
    {
        QFETCH(QByteArray, projectParser);
        QFETCH(QByteArray, cardConfig);
        QFETCH(QByteArray, frame);
        QFETCH(bool, withFields);
        QTcpServer device;
        QVERIFY(device.listen(QHostAddress::LocalHost, 0));
        Project project;
        project.serial.insert(QStringLiteral("parser"), QString::fromLatin1(projectParser));
        if (projectParser == "hex") {
            project.serial.insert(QStringLiteral("parserConfig"), jsonObject(kHexConfigA));
        }
        project.widgets =
            QJsonArray{QJsonObject{{"id", "tcp"},
                                   {"type", "TcpConfigCard"},
                                   {"geometry", QJsonObject{{"x", 0}, {"y", 0}, {"w", 360}, {"h", 290}}},
                                   {"properties", QJsonObject{{"defaultHost", "127.0.0.1"},
                                                              {"defaultPort", device.serverPort()},
                                                              {"defaultParser", "hex"},
                                                              {"parserConfig", jsonObject(cardConfig.constData())}}}}};
        RuntimeSurface surface;
        surface.build(project);
        QSignalSpy raw(surface.context()->hub(), &CommHub::rawReceived);
        QSignalSpy messages(surface.context()->hub(), &CommHub::messageReceived);
        QPushButton *connectButton = buttonFor(&surface, QStringLiteral("连接"));
        QVERIFY(connectButton);
        connectButton->click();
        QVERIFY(device.waitForNewConnection(5000));
        QTcpSocket *socket = device.nextPendingConnection();
        socket->write(QByteArray::fromHex("00") + frame);
        QTRY_COMPARE(raw.size(), 1);
        QCOMPARE(raw.first().first().toByteArray(), frame); // framed as hex, not passed on by chunk
        if (withFields) {
            QCOMPARE(messageValue(messages, 0, "temp"), -10);
        }
        surface.context()->hub()->disconnectAll();
    }

    // The project's 默认帧格式 shows the rows of its mode. Line rows, in order: separator,
    // terminator (picked or typed as escapes, stored as the characters), key-value separator and
    // encoding; hex rows write lengths, checksums and the field table, whose bad lines are named.
    void editorEditsTheProjectFrameFormat()
    {
        Project project;
        PropertyEditor editor;
        editor.setProject(&project);
        editor.resize(360, 1600);
        editor.show();
        QApplication::processEvents();
        QSignalSpy changed(&editor, &PropertyEditor::projectSettingsChanged);
        QFormLayout *form = nullptr;
        for (QFormLayout *candidate : editor.findChildren<QFormLayout *>()) {
            if (fieldFor(candidate->parentWidget(), QStringLiteral("分隔符"))) {
                form = candidate;
            }
        }
        QVERIFY(form);
        QStringList labels;
        for (int row = 0; row < form->rowCount(); ++row) {
            QLayoutItem *caption = form->itemAt(row, QFormLayout::LabelRole);
            auto *text = caption ? qobject_cast<QLabel *>(caption->widget()) : nullptr;
            if (!text && caption && caption->widget()) {
                text = caption->widget()->findChild<QLabel *>(); // label with an adjacent help button
            }
            if (text && text->isVisible()) {
                labels << text->text();
            }
        }
        QCOMPARE(labels, (QStringList{QStringLiteral("接收帧模板"), QStringLiteral("解析模式"),
                                      QStringLiteral("分隔符"), QStringLiteral("行结束符"),
                                      QStringLiteral("键值分隔符"), QStringLiteral("编码"), QStringLiteral("示例报文")}));

        auto *terminator = qobject_cast<FluentQt::EditableComboBox *>(fieldFor(&editor, QStringLiteral("行结束符")));
        QVERIFY(terminator);
        QStringList items;
        for (int i = 0; i < terminator->count(); ++i) {
            items << terminator->itemText(i);
        }
        QCOMPARE(items, (QStringList{QStringLiteral("\\n"), QStringLiteral("\\r\\n"), QStringLiteral("\\r"),
                                     QStringLiteral(";")}));
        QVERIFY(!project.parserConfig().contains("terminator")); // showing a row writes nothing
        terminator->setCurrentIndex(1);
        QCOMPARE(project.parserConfig().value("terminator").toString(), QStringLiteral("\r\n"));
        terminator->setText(QStringLiteral("#\\t\\\\\\x"));
        QCOMPARE(project.parserConfig().value("terminator").toString(), QStringLiteral("#\t\\\\x"));
        terminator->setText(QString()); // never stored: the parser would refuse it
        QCOMPARE(project.parserConfig().value("terminator").toString(), QStringLiteral("#\t\\\\x"));
        qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("键值分隔符")))->setCurrentText(":");
        auto *encoding = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("编码")));
        QCOMPARE(encoding->count(), 3);
        encoding->setCurrentText(QStringLiteral("gbk"));
        QCOMPARE(project.parserConfig().value("kvSeparator").toString(), QStringLiteral(":"));
        QCOMPARE(project.parserConfig().value("encoding").toString(), QStringLiteral("gbk"));
        QString error;
        QVERIFY2(createParser(QStringLiteral("line"), project.parserConfig(), &error), qPrintable(error));
        // Shown again, the terminator is in escapes; a file's "GBK" shows as gbk.
        Project lineProject;
        lineProject.serial.insert(QStringLiteral("parserConfig"),
                                  QJsonObject{{"terminator", "#\t\\\\x"}, {"encoding", "GBK"}});
        PropertyEditor lineEditor;
        lineEditor.setProject(&lineProject);
        QCOMPARE(qobject_cast<QLineEdit *>(fieldFor(&lineEditor, QStringLiteral("行结束符")))->text(),
                 QStringLiteral("#\\t\\\\\\\\x"));
        QCOMPARE(qobject_cast<FluentQt::ComboBox *>(fieldFor(&lineEditor, QStringLiteral("编码")))->currentText(),
                 QStringLiteral("gbk"));

        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("解析模式")));
        mode->setCurrentText(QStringLiteral("hex"));
        QApplication::processEvents();
        QCOMPARE(project.parserType(), QStringLiteral("hex"));
        for (const char *row : {"帧头(HEX)", "帧尾(HEX)", "帧长方式", "校验算法", "最大帧长(字节)", "组帧超时(ms)", "字段表"}) {
            QVERIFY2(labelShown(&editor, QString::fromUtf8(row)), row);
        }
        for (const char *row : {"分隔符", "行结束符", "键值分隔符", "编码"}) {
            QVERIFY2(!labelShown(&editor, QString::fromUtf8(row)), row);
        }
        QVERIFY(!labelShown(&editor, QStringLiteral("固定帧长")));
        QVERIFY(!labelShown(&editor, QStringLiteral("长度字段偏移")));
        auto *lengthMode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("帧长方式")));
        QVERIFY(lengthMode);
        lengthMode->setCurrentIndex(1);
        QVERIFY(labelShown(&editor, QStringLiteral("固定帧长")));
        QVERIFY(!labelShown(&editor, QStringLiteral("长度字段偏移")));
        lengthMode->setCurrentIndex(2);
        QVERIFY(!labelShown(&editor, QStringLiteral("固定帧长")));
        QCOMPARE(project.parserConfig().value("fixedLength").toInt(), 0);
        auto *offset = qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("长度字段偏移")));
        QCOMPARE(offset->minimum(), 0);
        offset->setValue(2);
        qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("校验算法")))->setCurrentText("CRC16-Modbus");
        qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("长度字节数")))->setCurrentText("2");
        QCOMPARE(project.parserConfig().value("lengthOffset"), QJsonValue(2));
        QCOMPARE(project.parserConfig().value("checksum").toString(), QStringLiteral("CRC16-Modbus"));
        QCOMPARE(project.parserConfig().value("lengthSize"), QJsonValue(2));
        auto *table = fieldFor(&editor, QStringLiteral("字段表"))->findChild<QPlainTextEdit *>();
        QVERIFY(table);
        table->setPlainText(QStringLiteral("# 温度\ntemp，0，2，int16,小端(LE)\n hum, 2, 1, uint8 "));
        const QJsonArray fields = project.parserConfig().value("fields").toArray();
        QCOMPARE(fields.size(), 2);
        QCOMPARE(fields.at(0).toArray(), (QJsonArray{"temp", 0, 2, "int16", "小端(LE)"}));
        QCOMPARE(fields.at(1).toArray(), (QJsonArray{"hum", 2, 1, "uint8"}));
        // A line that is not a field is pointed out, and the stored table stays as it was.
        table->setPlainText(QStringLiteral("temp,0,2,int16\n\nx,0,3,int16"));
        QVERIFY(labelShown(&editor, QStringLiteral("第 3 行格式错误")));
        QCOMPARE(project.parserConfig().value("fields").toArray(), fields);
        table->setPlainText(QStringLiteral("temp,0,2,int16"));
        QVERIFY(!labelShown(&editor, QStringLiteral("第 3 行格式错误")));
        QVERIFY(changed.size() >= 8);

        // What the rows wrote survives a save.
        QTemporaryDir dir;
        QVERIFY2(project.save(dir.filePath("p.uidp"), &error), qPrintable(error));
        Project reopened;
        QVERIFY2(Project::load(dir.filePath("p.uidp"), &reopened, &error), qPrintable(error));
        QCOMPARE(reopened.parserConfig(), project.parserConfig());
        PropertyEditor again;
        again.setProject(&reopened);
        QCOMPARE(qobject_cast<QSpinBox *>(fieldFor(&again, QStringLiteral("长度字段偏移")))->value(), 2);
        QCOMPARE(fieldFor(&again, QStringLiteral("字段表"))->findChild<QPlainTextEdit *>()->toPlainText(),
                 QStringLiteral("temp,0,2,int16"));

        mode->setCurrentText(QStringLiteral("modbus_ascii")); // a mode without frame rows
        QApplication::processEvents();
        QCOMPARE(project.parserType(), QStringLiteral("modbus_ascii"));
        QVERIFY(!labelShown(&editor, QStringLiteral("行结束符")));
        QVERIFY(!labelShown(&editor, QStringLiteral("帧头(HEX)")));
    }

    void receiveLengthAliasSharesOneRowAndKeepsItsBindingKey()
    {
        const auto settings = jsonObject(R"json({"header":"AA55","footer":"","lengthOffset":2,
            "checksum":"CRC8","checksumStart":2,"fields":[["length",0,1,"uint8"],["cmd",1,1,"uint8"]]})json");
        QWidget host;
        host.resize(1100, 800);
        host.show();
        QString savedKey;
        openReceiveFramePreview(settings, &host, QByteArray::fromHex("AA550310DC05C5"),
                                [&savedKey](const QString &key, bool) { savedKey = key; });
        auto *dialog = host.findChild<AppDialog *>(QStringLiteral("receiveFramePreview"));
        QVERIFY(dialog);
        auto *preview = dialog->findChild<ReceivePreview *>();
        auto *table = dialog->findChild<QTableWidget *>(QStringLiteral("receiveFrameFields"));
        auto *sample = dialog->findChild<QPlainTextEdit *>(QStringLiteral("receiveFrameSample"));
        auto *save = dialog->findChild<QPushButton *>(QStringLiteral("saveReceivedField"));
        auto *bytes = dialog->findChild<FrameBytesView *>();
        QVERIFY(preview && table && sample && save && bytes);
        QCOMPARE(table->rowCount(), 4);
        const auto payloadCoverage = QStringLiteral("长度覆盖 · 整帧字节 3–5 · 10 DC 05");
        QVERIFY(labelShown(dialog, payloadCoverage));
        QVERIFY(labelShown(dialog, QStringLiteral("参与校验 · 整帧字节 2–5 · 03 10 DC 05")));
        QTest::mouseClick(bytes->viewport(), Qt::LeftButton, {}, QPoint(150, 40));
        QVERIFY(table->currentRow() >= 0);
        QCOMPARE(table->item(table->currentRow(), 0)->text(), QStringLiteral("长度（length）"));
        QCOMPARE(table->item(table->currentRow(), 4)->text(), QStringLiteral("3 字节"));
        QCOMPARE(preview->selectedHexField(), 0);
        QVERIFY(save->isEnabled());
        save->click();
        QCOMPARE(savedKey, QStringLiteral("length"));

        sample->setPlainText(QStringLiteral("AA 55 03 10 DC 05 C4"));
        preview->selectHexField(0);
        QCOMPARE(table->rowCount(), 4);
        QVERIFY(!save->isEnabled());
        QVERIFY(labelShown(dialog, payloadCoverage));
        auto *coverage = dialog->findChild<QLabel *>(QStringLiteral("frameLengthCoverage"));
        QVERIFY(coverage);
        sample->setPlainText(QStringLiteral("AA 55 04 10 DC 05 C5"));
        QVERIFY(!coverage->isVisible());

        preview->loadFrameSample(jsonObject(R"json({"header":"BEEF","footer":"","lengthOffset":2,
            "lengthSize":2,"lengthEndian":"小端(LE)","lengthCovers":"整帧",
            "fields":[["frameBytes",0,2,"uint16","小端(LE)"],["otherOrder",0,2,"uint16","大端(BE)"]]})json"),
            QStringLiteral("BE EF 06 00 12 34"));
        QCOMPARE(table->rowCount(), 3);
        QCOMPARE(table->item(1, 0)->text(), QStringLiteral("长度（frameBytes）"));
        QCOMPARE(table->item(1, 4)->text(), QStringLiteral("6 字节"));
        QCOMPARE(table->item(2, 0)->text(), QStringLiteral("otherOrder"));
        QCOMPARE(table->item(2, 4)->text(), QStringLiteral("1536"));
        QVERIFY(labelShown(dialog, QStringLiteral("长度覆盖 · 整帧字节 0–5 · BE EF 06 00 12 34")));

        preview->loadFrameSample(jsonObject(R"json({"header":"AA55","footer":"0D","lengthOffset":2,
            "lengthCovers":"长度字段之后","checksum":"异或","checksumStart":3})json"),
            QStringLiteral("AA 55 04 10 DC CC 0D"));
        QVERIFY(labelShown(dialog, QStringLiteral("长度覆盖 · 整帧字节 3–6 · 10 DC CC 0D")));
        QVERIFY(labelShown(dialog, QStringLiteral("参与校验 · 整帧字节 3–4 · 10 DC")));
    }

    // An item's rows follow its mode. A link card shows its own 帧格式 for the mode it picks,
    // starting from the project's when the modes match. A command input shows its write settings only.
    void editorShowsAnItemsRowsByItsMode()
    {
        DesignScene scene;
        QString error;
        QVERIFY2(
            scene.loadWidgets(
                QJsonArray{QJsonObject{{"id", "uart"},
                                       {"type", "SerialConfigCard"},
                                       {"geometry", QJsonObject{{"x", 0}, {"y", 0}, {"w", 360}, {"h", 340}}}},
                           QJsonObject{{"id", "setpoint"},
                                       {"type", "LineEdit"},
                                       {"geometry", QJsonObject{{"x", 0}, {"y", 400}, {"w", 200}, {"h", 33}}},
                                       {"properties", QJsonObject{{"commandMode", "Modbus"}}}},
                           modbusDisplay("pv", 100, 0, 0)},
                &error),
            qPrintable(error));
        Project project;
        project.serial.insert(QStringLiteral("parser"), QStringLiteral("hex"));
        project.serial.insert(QStringLiteral("parserConfig"), jsonObject(kHexConfigA));
        PropertyEditor editor;
        editor.setProject(&project);
        editor.setScene(&scene);
        editor.resize(360, 1800);
        editor.showItem(scene.findItem(QStringLiteral("uart")));
        editor.show();
        QApplication::processEvents();
        QVERIFY(!labelShown(&editor, QStringLiteral("帧格式")));
        auto *openPreview = editor.findChild<QPushButton *>(QStringLiteral("previewReceiveFrame"));
        QVERIFY(openPreview && openPreview->isVisible()); // inherits the project's HEX parser
        openPreview->click();
        auto receive = QPointer(editor.findChild<AppDialog *>(QStringLiteral("receiveFramePreview")));
        QVERIFY(receive);
        auto *receivedSample = receive->findChild<QPlainTextEdit *>(QStringLiteral("receiveFrameSample"));
        auto *decoded = receive->findChild<QTableWidget *>(QStringLiteral("receiveFrameFields"));
        auto *packet = receive->findChild<FrameBytesView *>();
        QVERIFY(receivedSample && decoded && packet);
        receivedSample->setPlainText(QStringLiteral("AA 55 04 01 F6 FF 3C 35"));
        QCOMPARE(packet->bytes(), kFrameA);
        QVERIFY(labelShown(receive, QStringLiteral("参与校验 · 整帧字节 0–6 · AA 55 04 01 F6 FF 3C")));
        QVERIFY(labelShown(receive, QStringLiteral("和校验 · 报文值 35 · 计算值 35 · 校验通过")));
        const auto temperatures = decoded->findItems(QStringLiteral("temp"), Qt::MatchExactly);
        QCOMPARE(temperatures.size(), 1);
        const int decodedRow = temperatures.first()->row();
        QCOMPARE(decoded->item(decodedRow, 2)->text(), QStringLiteral("4–5"));
        QCOMPARE(decoded->item(decodedRow, 4)->text(), QStringLiteral("-10"));
        QTest::mouseClick(packet->viewport(), Qt::LeftButton, {}, QPoint(8, 8));
        QCOMPARE(decoded->currentRow(), 0);
        receivedSample->setPlainText(QStringLiteral("AA 55 04 01 F6 FF 3C 34"));
        QVERIFY(labelShown(receive, QStringLiteral("和校验 · 报文值 34 · 计算值 35 · 校验值不匹配")));
        QVERIFY(decoded->currentItem());
        QCOMPARE(decoded->item(decoded->currentRow(), 4)->text(), QStringLiteral("校验值不匹配"));
        const auto invalidTemperatures = decoded->findItems(QStringLiteral("temp"), Qt::MatchExactly);
        QCOMPARE(invalidTemperatures.size(), 1);
        QVERIFY(decoded->item(invalidTemperatures.first()->row(), 4)->text().isEmpty());
        receive->yesButton()->click();
        QTRY_VERIFY(receive.isNull());
        const QStringList pollingRows = {QStringLiteral("默认轮询(ms)"), QStringLiteral("响应超时(ms)"),
                                         QStringLiteral("默认从站")};
        const auto pollingShown = [&editor, &pollingRows](bool shown) {
            for (const QString &row : pollingRows) {
                if (labelShown(&editor, row) != shown) {
                    return false;
                }
            }
            return true;
        };
        QVERIFY(pollingShown(false));
        const auto pick = [&editor](const QString &parser) {
            auto *combo = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("默认解析模式")));
            QVERIFY(combo);
            const int index = combo->findData(parser);
            QVERIFY(index >= 0);
            combo->setCurrentIndex(index);
            QApplication::processEvents(); // the form is rebuilt for the new mode
            QApplication::processEvents();
        };
        pick(QStringLiteral("modbus_tcp"));
        QVERIFY(pollingShown(true));
        QVERIFY(!labelShown(&editor, QStringLiteral("帧格式")));
        for (const auto &[row, value, lo, hi] : {std::tuple{QStringLiteral("默认轮询(ms)"), 500, 10, 60000},
                                                 std::tuple{QStringLiteral("响应超时(ms)"), 1000, 10, 60000},
                                                 std::tuple{QStringLiteral("默认从站"), 1, 1, 247}}) {
            auto *spin = qobject_cast<QSpinBox *>(fieldFor(&editor, row));
            QVERIFY2(spin, qPrintable(row));
            QCOMPARE(spin->value(), value);
            QCOMPARE(spin->minimum(), lo);
            QCOMPARE(spin->maximum(), hi);
        }
        qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("默认轮询(ms)")))->setValue(250);
        CanvasItem *item = scene.findItem(QStringLiteral("uart"));
        QCOMPARE(item->propertyValue(QStringLiteral("modbusPeriod")).toInt(), 250);
        pick(QStringLiteral("hex"));
        QVERIFY(pollingShown(false));
        QVERIFY(labelShown(&editor, QStringLiteral("帧格式")));
        QVERIFY(labelShown(&editor, QStringLiteral("示例报文")));
        QVERIFY(labelShown(&editor, QStringLiteral("帧长方式")));
        QVERIFY(!labelShown(&editor, QStringLiteral("固定帧长")));
        QVERIFY(!labelShown(&editor, QStringLiteral("分隔符")));
        // The card has no parserConfig yet and parses as the project does: the project's rows.
        QCOMPARE(qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("长度字段偏移")))->value(), 2);
        fieldFor(&editor, QStringLiteral("字段表"))
            ->findChild<QPlainTextEdit *>()
            ->setPlainText(QStringLiteral("v,0,2,uint16"));
        QJsonObject stored = item->propertyValue(QStringLiteral("parserConfig")).toObject();
        QCOMPARE(stored.value("lengthOffset"), QJsonValue(2));
        QCOMPARE(stored.value("fields").toArray().at(0).toArray(), (QJsonArray{"v", 0, 2, "uint16"}));
        QCOMPARE(project.parserConfig(), jsonObject(kHexConfigA)); // the project's is left alone
        // Saved and opened again, the card shows the same frame format.
        const QJsonArray saved = scene.widgetsJson();
        QCOMPARE(saved.at(0).toObject().value("properties").toObject().value("parserConfig").toObject(), stored);
        DesignScene reopened;
        QVERIFY2(reopened.loadWidgets(saved, &error), qPrintable(error));
        PropertyEditor again;
        again.setScene(&reopened);
        again.showItem(reopened.findItem(QStringLiteral("uart")));
        QCOMPARE(fieldFor(&again, QStringLiteral("字段表"))->findChild<QPlainTextEdit *>()->toPlainText(),
                 QStringLiteral("v,0,2,uint16"));

        pick(QStringLiteral("line"));
        QVERIFY(labelShown(&editor, QStringLiteral("分隔符")));
        QVERIFY(!labelShown(&editor, QStringLiteral("固定帧长")));
        qobject_cast<FluentQt::EditableComboBox *>(fieldFor(&editor, QStringLiteral("行结束符")))
            ->setCurrentText(QStringLiteral(";"));
        qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("编码")))
            ->setCurrentText(QStringLiteral("ascii"));
        stored = item->propertyValue(QStringLiteral("parserConfig")).toObject();
        QCOMPARE(stored.value("terminator").toString(), QStringLiteral(";"));
        QCOMPARE(stored.value("encoding").toString(), QStringLiteral("ascii"));
        QVERIFY(!project.parserConfig().contains("terminator"));
        pick(QStringLiteral("modbus_ascii"));
        QVERIFY(!labelShown(&editor, QStringLiteral("行结束符")));
        QVERIFY(!labelShown(&editor, QStringLiteral("帧头(HEX)")));
        QVERIFY(pollingShown(true));
        QCOMPARE(qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("默认轮询(ms)")))->value(), 250);
        pick(QStringLiteral("项目设置"));
        QVERIFY(!labelShown(&editor, QStringLiteral("帧格式")));
        QVERIFY(pollingShown(false));
        QCOMPARE(item->propertyValue(QStringLiteral("modbusPeriod")).toInt(), 250); // kept, and still applies
        project.serial.insert(QStringLiteral("parser"), QStringLiteral("modbus_tcp"));
        editor.showItem(nullptr);
        editor.showItem(item);
        QApplication::processEvents();
        QVERIFY(pollingShown(true));
        QVERIFY(!labelShown(&editor, QStringLiteral("帧格式")));
        QCOMPARE(qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("默认轮询(ms)")))->value(), 250);

        editor.showItem(scene.findItem(QStringLiteral("setpoint")));
        QApplication::processEvents();
        QVERIFY(!fieldFor(&editor, QStringLiteral("只读")));
        QVERIFY(!fieldFor(&editor, QStringLiteral("回车发送")));
        QVERIFY(!labelShown(&editor, QStringLiteral("接收与绑定")));

        const auto *setpoint = scene.findItem(QStringLiteral("setpoint"));
        FakeLink link;
        QVERIFY(link.setParser(QStringLiteral("modbus"), {}));
        RuntimeContext runtime;
        runtime.hub()->addLink(&link);
        auto input = std::unique_ptr<HmiWidget>(createHmiWidget(QStringLiteral("LineEdit"), setpoint->properties()));
        input->attach(&runtime);
        auto *inputField = input->findChild<QLineEdit *>();
        QVERIFY(inputField);
        inputField->setText(QStringLiteral("12"));
        QTest::keyClick(inputField, Qt::Key_Return);
        QVERIFY(link.sent.size() == 1 && link.sent.front().startsWith(QByteArray::fromHex("01060000000c")));
        QVERIFY(labelShown(&editor, QStringLiteral("操作与发送")));
        QVERIFY(labelShown(&editor, QStringLiteral("发送模式")));
        QVERIFY(labelShown(&editor, QStringLiteral("功能码")));
        auto *commandMode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("发送模式")));
        QVERIFY(commandMode);
        QCOMPARE(commandMode->currentText(), QStringLiteral("Modbus"));
        QVERIFY(!labelShown(&editor, QStringLiteral("寄存器序")));
        auto *preview = editor.findChild<QPushButton *>(QStringLiteral("sendPreview"));
        QVERIFY(preview && preview->isVisible());
        preview->click();
        auto *dialog = editor.findChild<QDialog *>(QStringLiteral("commandPreviewDialog"));
        QVERIFY(dialog);
        auto *sample = qobject_cast<QLineEdit *>(fieldFor(dialog, QStringLiteral("示例值")));
        auto *output = dialog->findChild<QPlainTextEdit *>(QStringLiteral("commandPreviewOutput"));
        QVERIFY(sample && output);
        QCOMPARE(sample->accessibleName(), QStringLiteral("示例值"));
        sample->setText(QStringLiteral("12"));
        QVERIFY(output->toPlainText().contains(QStringLiteral("写入值 12")));
        dialog->reject();
        QCOMPARE(link.sent.size(), 1);
        runtime.hub()->removeLink(&link);

        // A Modbus binding names a register table and an address, and has its 采集周期(ms).
        editor.showItem(scene.findItem(QStringLiteral("pv")));
        QApplication::processEvents();
        auto *area = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("读取区")));
        QVERIFY(area);
        QCOMPARE(area->count(), 4);
        QCOMPARE(area->itemText(0), QStringLiteral("保持寄存器"));
        QCOMPARE(area->findText(QStringLiteral("响应内序号")), -1);
        QVERIFY(labelShown(&editor, QStringLiteral("读取地址")));
        QVERIFY(!labelTexts(&editor).contains(QStringLiteral("寄存器索引")));
        FluentQt::ComboBox *dataType = nullptr;
        for (auto *combo : editor.findChildren<FluentQt::ComboBox *>()) {
            if (combo->isVisible() && combo->findText(QStringLiteral("uint32")) >= 0)
                dataType = combo;
        }
        auto *regOrder = fieldFor(&editor, QStringLiteral("寄存器序"));
        QVERIFY(dataType && dataType->isVisible() && regOrder && regOrder->isHidden());
        dataType->setCurrentText(QStringLiteral("uint32"));
        QVERIFY(regOrder->isVisible());
        area->setCurrentText(QStringLiteral("线圈"));
        QVERIFY(dataType->isHidden() && regOrder->isHidden());
        area->setCurrentText(ModbusArea::HoldingRegisters);
        QCOMPARE(dataType->currentText(), QStringLiteral("uint32"));
        QVERIFY(regOrder->isVisible());
        QVERIFY(labelShown(&editor, QStringLiteral("采集周期(ms)")));
        auto *period = qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("采集周期(ms)")));
        QVERIFY(period);
        QCOMPARE(period->maximum(), 60000);
        QCOMPARE(period->value(), 0);
        QCOMPARE(period->specialValueText(), QStringLiteral("默认周期"));
        period->setValue(250);
        QCOMPARE(scene.findItem(QStringLiteral("pv"))->binding().value("mbPeriod").toInt(), 250);
    }

    // tests/data/image_placement_vectors.json, shared with PyQt UI Designer: where an ImageDisplay draws the
    // corners of its picture for a box, a picture size, a turn, mirroring and a scale mode.
    void imagePlacementMatchesTheGoldenVectors()
    {
        QFile file(QStringLiteral(FHMI_TEST_DATA_DIR "/image_placement_vectors.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject document = QJsonDocument::fromJson(file.readAll()).object();
        const double tolerance = document.value("tolerance").toDouble();
        const QJsonArray vectors = document.value("vectors").toArray();
        QCOMPARE(vectors.size(), 17);
        QStringList failures;
        for (qsizetype i = 0; i < vectors.size(); ++i) {
            const QJsonObject vector = vectors.at(i).toObject();
            const QSizeF box(vector.value("box")[0].toDouble(), vector.value("box")[1].toDouble());
            const int w = vector.value("image")[0].toInt();
            const int h = vector.value("image")[1].toInt();
            const QTransform transform =
                imageTransform(box, QSize(w, h), vector.value("rotation").toInt(), vector.value("mirrorH").toBool(),
                               vector.value("mirrorV").toBool(), vector.value("scaleMode").toString());
            const QList<QPointF> corners{QPointF(0, 0), QPointF(w, 0), QPointF(w, h), QPointF(0, h)};
            const QJsonArray expected = vector.value("corners").toArray();
            for (int j = 0; j < 4; ++j) {
                const QPointF got = transform.map(corners.at(j));
                const QPointF want(expected.at(j)[0].toDouble(), expected.at(j)[1].toDouble());
                if (std::abs(got.x() - want.x()) > tolerance || std::abs(got.y() - want.y()) > tolerance) {
                    failures << QStringLiteral("vector %1, corner %2: (%3, %4), expected (%5, %6)")
                                    .arg(i)
                                    .arg(j)
                                    .arg(got.x(), 0, 'g', 12)
                                    .arg(got.y(), 0, 'g', 12)
                                    .arg(want.x(), 0, 'g', 12)
                                    .arg(want.y(), 0, 'g', 12);
                }
            }
        }
        QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
    }

    void exportCarriesProjectAndImages()
    {
        QTemporaryDir source;
        QTemporaryDir output;
        QImage image(8, 8, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(source.filePath("logo.png")));

        Project project;
        project.appName = QStringLiteral("温控/面板");
        project.bitProfiles={{"default",effectiveBitProfile({},QStringLiteral("default"))}};
        project.filePath = source.filePath("panel.uidp");
        project.widgets = QJsonArray{QJsonObject{{"id", "img"},
                                                 {"type", "ImageDisplay"},
                                                 {"properties", QJsonObject{{"imagePath", "logo.png"}}}}};
        project.widgets.append(QJsonObject{{"id","word"},{"type","StatusWordPanel"},{"properties",QJsonObject{{"bitProfile","default"}}}});
        project.widgets.append(QJsonObject{{"id","timing"},{"type","DigitalTimingChart"},{"properties",QJsonObject{{"bitProfile","default"}}}});
        project.widgets.append(QJsonObject{{"id","plc"},{"type","S7ConfigCard"},{"properties",QJsonObject{{"port",1102}}}});
        project.widgets.append(QJsonObject{{"id","start"},{"type","PushButton"},{"properties",QJsonObject{
            {"commandMode","S7"},{"commandTargetId","plc"},{"s7Command",QJsonObject{{"address","DB1.DBX0.1"},{"dataType","BOOL"},{"value","1"}}}}}});
        // A studio set to orange once exported a cyan application.
        auto *config = FluentQt::FluentConfig::instance();
        auto *theme = FluentQt::ThemeManager::instance();
        const QColor studioColor = config->themeColor();
        const auto restore = qScopeGuard([config, theme, studioColor]() {
            config->setThemeColor(studioColor);
            theme->setAccentColor(studioColor);
        });
        config->setThemeColor(QColor(QStringLiteral("#e8590c")));
        QString error;
        const QString created = ExportService::exportApplication(project, output.path(), &error);
        QVERIFY2(!created.isEmpty(), qPrintable(error));
        QVERIFY(QFileInfo(created).fileName().startsWith(QStringLiteral("温控_面板")));
#ifdef Q_OS_MACOS
        const QDir resources(created + "/Contents/Resources");
        QVERIFY(QFileInfo::exists(created + "/Contents/MacOS/FluentHMIRuntime"));
        QVERIFY(QFileInfo::exists(created + "/Contents/Frameworks/libsnap7.1.dylib"));
#elif defined(Q_OS_LINUX)
        // A tar.gz of the application's folder, whose program and start.sh stay executable.
        QVERIFY(created.endsWith(QStringLiteral(".tar.gz")));
        QProcess tar;
        tar.start(QStringLiteral("tar"), {QStringLiteral("-xzf"), created, QStringLiteral("-C"), output.path()});
        QVERIFY(tar.waitForFinished(60000) && tar.exitCode() == 0);
        const QDir resources(created.chopped(7));
        QVERIFY(QFileInfo(resources.filePath(resources.dirName())).isExecutable());
        QVERIFY(QFileInfo(resources.filePath("start.sh")).isExecutable());
#else
        const QDir resources(created);
#endif
        Project exported;
        QVERIFY2(Project::load(resources.filePath("project.uidp"), &exported, &error), qPrintable(error));
        QCOMPARE(exported.appName, project.appName);
        QCOMPARE(exported.toJson().value(QStringLiteral("version")).toString(),QStringLiteral("1.1"));
        QCOMPARE(exported.widgets.at(3),project.widgets.at(3));
        QCOMPARE(exported.widgets.at(4),project.widgets.at(4));
        QVERIFY(QFileInfo::exists(resources.filePath("licenses/snap7/NOTICE.md")));
#ifdef Q_OS_WIN
        QVERIFY(QFileInfo::exists(resources.filePath("snap7.dll")));
#elif defined(Q_OS_LINUX)
        QVERIFY(QFileInfo::exists(resources.filePath("libsnap7.so.1")) || QFileInfo::exists(resources.filePath("lib/libsnap7.so.1")));
#endif
        QCOMPARE(exported.bitProfiles,project.bitProfiles);
        QCOMPARE(exported.widgets.at(1).toObject().value("properties").toObject().value("bitProfile").toString(),QStringLiteral("default"));
        QCOMPARE(exported.widgets.at(2).toObject().value("properties").toObject().value("bitProfile").toString(),QStringLiteral("default"));
        const QString bundled = exported.widgets.at(0).toObject().value("properties").toObject().value("imagePath").toString();
        QCOMPARE(bundled, QStringLiteral("assets/logo.png"));
        QVERIFY(QFileInfo::exists(resources.filePath(bundled)));
        // What the exported runtime applies at start-up.
        theme->setAccentColor(QColor(QStringLiteral("#009faa")));
        QVERIFY(applyAppearance(resources.path()));
        QCOMPARE(theme->accentColor(), QColor(QStringLiteral("#e8590c")));

        // A second export to the same place refuses rather than overwriting.
        QVERIFY(ExportService::exportApplication(project, output.path(), &error).isEmpty());
        QVERIFY(!error.isEmpty());

        // A project without images still gets its project file.
        Project plain;
        plain.appName = QStringLiteral("plain");
        QVERIFY2(!ExportService::exportApplication(plain, output.path(), &error).isEmpty(), qPrintable(error));
    }

    void containerNestingInDesigner()
    {
        DesignScene scene;
        CanvasItem *group = scene.createItem("VBoxLayout", QPointF(100, 100));
        QVERIFY(group);
        group->setSize(QSizeF(300, 300));
        CanvasItem *child = scene.createItem("PushButton", QPointF(150, 200));
        QCOMPARE(child->containerParent(), group);
        QCOMPARE(child->pos().x(), 8.0); // laid out by the vertical box
        const QJsonArray json = scene.widgetsJson();
        QCOMPARE(json.size(), 1);
        QCOMPARE(json.at(0).toObject().value("children").toArray().size(), 1);
    }
    void scaledCanvasMenusStayNativeAndAcceptInput()
    {
        Project project;
        project.canvasWidth = 1000;
        project.canvasHeight = 650;
        project.widgets =
            QJsonArray{QJsonObject{{"id", "chart"},
                                   {"type", "RealtimeChart"},
                                   {"geometry", QJsonObject{{"x", 400}, {"y", 330}, {"w", 590}, {"h", 300}}}}};
        PlayerWindow window(project);
        auto *plot = window.surface()->findChild<FluentQt::RealtimePlotWidget *>();
        auto *view = window.findChild<QGraphicsView *>("canvasView");
        QVERIFY(plot && view);
        window.show();
        QSize menuSize;
        for (const QSize size : {QSize(720, 490), QSize(1100, 760)}) {
            window.resize(size);
            QApplication::processEvents();
            plot->setXRange(10, 20);
            plot->setYRange(20, 30);
            const QPoint point(plot->width() - 60, plot->height() - 50);
            QContextMenuEvent event(QContextMenuEvent::Mouse, point, plot->mapToGlobal(point));
            QApplication::sendEvent(plot, &event);
            QPointer<FluentQt::RoundMenu> menu;
            for (auto *candidate : plot->findChildren<FluentQt::RoundMenu *>()) {
                if (candidate->isVisible()) {
                    menu = candidate;
                    break;
                }
            }
            QVERIFY(menu);
            QVERIFY(!menu->graphicsProxyWidget());
            QVERIFY(menu->windowFlags().testFlag(Qt::BypassGraphicsProxyWidget));
            if (menuSize.isEmpty()) {
                menuSize = menu->size();
            } else {
                QCOMPARE(menu->size(), menuSize);
            }
            QTest::qWait(250); // finish the existing popup animation before capture and click
            auto *items = menu->view();
            QVERIFY(items->count() > 0);
            QTest::mouseClick(items->viewport(), Qt::LeftButton, Qt::NoModifier,
                              items->visualItemRect(items->item(0)).center());
            QTRY_VERIFY(!menu || !menu->isVisible());
            QCOMPARE(plot->xMinimum(), 0.0);
            QCOMPARE(plot->xMaximum(), 1.0);
            QCOMPARE(plot->yMinimum(), -1.0);
            QCOMPARE(plot->yMaximum(), 1.0);
        }
    }

    void s7SavedGeometryMatchesRuntime()
    {
        for (const QSize requested : {QSize(900, 100), QSize(900, 240), QSize(380, 100)}) {
            const QJsonObject data{{"id", "plc"}, {"type", "S7ConfigCard"},
                                   {"geometry", QJsonObject{{"x", 20}, {"y", 20},
                                                           {"w", requested.width()}, {"h", requested.height()}}}};
            std::unique_ptr<CanvasItem> item(CanvasItem::fromJson(data, QString()));
            if (requested.width() == 900) {
                QCOMPARE(item->size().toSize(), requested);
            }
            Project project;
            project.widgets = {item->toJson()};
            RuntimeSurface surface;
            surface.build(project);
            surface.show();
            QApplication::processEvents();
            const auto *card = surface.widgets().first();
            QCOMPARE(card->size(), item->size().toSize());
            QVERIFY(card->height() >= card->minimumSizeHint().height());
        }
    }

    void s7CardKeepsErrorsOutOfItsLayout()
    {
        RuntimeContext context;
        QSignalSpy notices(&context, &RuntimeContext::notificationRequested);
        std::unique_ptr<HmiWidget> card(createHmiWidget("S7ConfigCard", {{"host", "invalid-host"}}));
        context.registerWidget("plc", card.get());
        card->attach(&context);
        card->show();
        QApplication::processEvents();
        auto *status = card->findChild<QLabel *>("s7Status");
        QVERIFY(status);
        QCOMPARE(status->text(), QStringLiteral("连接失败"));
        QCOMPARE(notices.size(), 1);
        QCOMPARE(notices.first().at(2).toString(), NotifyType::Error);
        const int narrowHeight = card->minimumSizeHint().height();
        card->resize(800, narrowHeight);
        QApplication::processEvents();
        const int wideHeight = card->minimumSizeHint().height();
        QVERIFY(wideHeight < narrowHeight);
        card->resize(380, wideHeight);
        QApplication::processEvents();
        QVERIFY(card->height() >= card->minimumSizeHint().height());
        for (auto *spin : card->findChildren<QSpinBox *>()) {
            auto *edit = spin->findChild<QLineEdit *>();
            QVERIFY(edit);
            QVERIFY2(
                edit->width() >= edit->fontMetrics().horizontalAdvance(spin->text()),
                qPrintable(QStringLiteral("%1 has only %2 px after resizing").arg(spin->text()).arg(edit->width())));
        }
        const int height = card->height();
        const QString reason = QStringLiteral("S7 connection failed: ") + QString(300, QLatin1Char('x'));
        emit context.s7Client()->errorOccurred("other", reason);
        QCOMPARE(notices.size(), 1);
        emit context.s7Client()->errorOccurred("plc", reason);
        emit context.s7Client()->errorOccurred("plc", reason);
        QCOMPARE(notices.size(), 2);
        QCOMPARE(status->toolTip(), reason);
        QCOMPARE(card->height(), height);
        QCOMPARE(status->text(), QStringLiteral("连接失败"));
    }

    void modbusDesignerShowsExtendedTypesAndOrders()
    {
        const auto types = CommandEncoder::dataTypes();
        const auto orders = CommandEncoder::registerOrders();
        const QString order = orders.last();
        Project project;
        project.widgets = {tcpCard("plc", 0, {{"defaultParser", "modbus_tcp"}})};
        QJsonObject point{{"name", "Counter"}, {"binding", QJsonObject{{"parseMode", "Modbus"}, {"sourceCardId", "plc"},
                                                                       {"mbRegIndex", 100}}}};
        QWidget host;
        host.resize(800, 760);
        host.show();
        QTimer::singleShot(0, &host, [&] {
            auto *dialog = host.findChild<AppDialog *>("projectDataSourceDialog");
            QVERIFY(dialog);
            auto close = qScopeGuard([dialog] { dialog->reject(); });
            auto *orderBox = qobject_cast<FluentQt::ComboBox *>(fieldFor(dialog, QStringLiteral("寄存器序")));
            QVERIFY(orderBox && orderBox->isHidden());
            FluentQt::ComboBox *typeBox = nullptr;
            for (auto *box : dialog->findChildren<FluentQt::ComboBox *>()) {
                if (!box->isHidden() && box->findData(QStringLiteral("uint64")) >= 0) {
                    typeBox = box;
                    break;
                }
            }
            QVERIFY(typeBox);
            QCOMPARE(typeBox->count(), types.size());
            QVERIFY(selectValue(typeBox, QStringLiteral("uint64")));
            QVERIFY(!orderBox->isHidden());
            QCOMPARE(orderBox->count(), orders.size());
            QVERIFY(selectValue(orderBox, order));
            const auto *span = dialog->findChild<QLabel *>("modbusRegisterSpanHint");
            QVERIFY(span && !span->isHidden());
            QVERIFY(span->text().contains(QStringLiteral("100–103")));
            dialog->yesButton()->click();
            close.dismiss();
        });
        QVERIFY(editDevicePoint(&project, &point, &host, false));
        const auto binding = point.value("binding").toObject();
        QCOMPARE(binding.value("mbDataType").toString(), QStringLiteral("uint64"));
        QCOMPARE(binding.value("mbRegOrder").toString(), order);

        std::unique_ptr<CanvasItem> chart(CanvasItem::fromJson(QJsonObject{{"id", "plot"}, {"type", "RealtimeChart"},
            {"properties", QJsonObject{{"_curve_0_parseMode", "Modbus"}, {"_curve_0_mbDataType", "float64"},
                                       {"_curve_0_mbRegOrder", order}}}}, {}));
        PropertyEditor editor;
        editor.setProject(&project);
        editor.showItem(chart.get());
        editor.show();
        auto *chartType = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("数据类型(MB)")));
        auto *chartOrder = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("寄存器序(MB)")));
        QVERIFY(chartType && chartOrder && !chartOrder->isHidden());
        QCOMPARE(chartType->count(), types.size());
        QCOMPARE(chartOrder->count(), orders.size());
        QCOMPARE(selectedValue(chartType), QStringLiteral("float64"));
        QCOMPARE(selectedValue(chartOrder), order);
    }

    void attachedMapInitializesSlaveAndAnnotatesLiveWords()
    {
        QTemporaryDir dir;
        QVERIFY(QFile::copy(QStringLiteral(FHMI_TEST_DATA_DIR "/device.mbmap.json"), dir.filePath("device.mbmap.json")));
        Project project;
        project.filePath = dir.filePath("panel.uidp");
        project.widgets = {QJsonObject{{"type", "ModbusSlaveTable"}, {"id", "table"}, {"properties", QJsonObject{{"sourceCardId", "plc"}}}},
                           tcpCard("plc", 0, {{"defaultParser", "modbus_tcp"}, {"modbusRole", ModbusRole::Slave},
                                              {"modbusMapFile", "device.mbmap.json"}})};
        QString error;
        QVERIFY2(project.save(project.filePath, &error), qPrintable(error));
        DesignerPage designer;
        QVERIFY(designer.openProject(project.filePath));
        auto *scene = designer.findChild<DesignScene *>();
        auto *editor = designer.findChild<PropertyEditor *>();
        scene->findItem("plc")->setSelected(true);
        auto *initialize = editor->findChild<QPushButton *>("applyModbusMapToSlave");
        QVERIFY(initialize && !initialize->isHidden());
        const auto original = designer.snapshot();
        initialize->click();
        const auto configured = designer.snapshot();
        QCOMPARE(scene->findItem("plc")->propertyValue("modbusSlave").toInt(), 7);
        auto *preview = scene->findItem("table")->widget()->findChild<QTableWidget *>();
        QCOMPARE(preview->columnCount(), 3);
        QCOMPARE(preview->rowCount(), 6);
        QCOMPARE(preview->item(0, 2)->text(), QStringLiteral("出水温度 · 25.3 °C"));
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), original.toJson());
        designer.redo();
        QCOMPARE(designer.snapshot().toJson(), configured.toJson());

        RuntimeSurface surface;
        surface.build(configured);
        auto *context = surface.context();
        auto *view = context->registeredWidget("table");
        auto *table = view->findChild<QTableWidget *>();
        QCOMPARE(table->columnCount(), 3);
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("出水温度 · 25.3 °C"));
        const auto slaves = context->hub()->modbusSlaves({"plc", {}});
        QCOMPARE(slaves.size(), 1);
        QVERIFY(slaves.first()->write("hr", 100, {700}));
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("出水温度 · 30.0 °C"));
        QVERIFY(slaves.first()->write("hr", 105, {2}));
        QCOMPARE(table->item(5, 2)->text(), QStringLiteral("Running · 1\nAlarm · 0"));
        view->setProperties({{"sourceCardId", "plc"}, {"mbArea", "输入寄存器"}});
        QCOMPARE(table->item(0, 2)->text(), "Flow · 12.5 L/s");
        QVERIFY(slaves.first()->write("ir", 65535, {0x41a0}));
        QCOMPARE(table->item(0, 2)->text(), "Flow · 20.0 L/s");
        QVERIFY(!(table->item(0, 2)->flags() & Qt::ItemIsEditable));
        project.widgets[1] = tcpCard("plc", 0, {{"defaultParser", "modbus_tcp"}, {"modbusRole", ModbusRole::Slave}});
        surface.build(project);
        QCOMPARE(context->registeredWidget("table")->findChild<QTableWidget *>()->columnCount(), 2);
    }

    void directModbusMapPickerUsesTargetAndPreservesPresentation()
    {
        QTemporaryDir dir;
        QVERIFY(QFile::copy(QStringLiteral(FHMI_TEST_DATA_DIR "/device.mbmap.json"), dir.filePath("drive.mbmap.json")));
        Project project;
        project.filePath = dir.filePath("panel.uidp");
        project.enumTables = {{"State", "1=Other"}};
        const QJsonArray targets{QJsonObject{{"host", "localhost"}, {"port", 502}},
                                 QJsonObject{{"host", "localhost"}, {"port", 503}, {"modbusMapFile", "drive.mbmap.json"}}};
        project.widgets = {tcpCard("plc", 0, {{"defaultParser", "modbus_tcp"}, {"modbusMapFile", "missing.json"}, {"tcpTargets", targets}})};
        CanvasItem item("NumericDisplay", {{"unit", "custom"}}, "value");
        item.setBinding({{"parseMode", ParseMode::Modbus}, {"sourceCardId", "plc"}, {"sourceEndpoint", "localhost:503"},
                         {"mbBit", 4}, {"mbFcFilter", 4}, {"expression", "value + 1"}});
        PropertyEditor editor;
        editor.setProject(&project);
        editor.showItem(&item);
        const auto picker = [&] { return editor.widget()->findChild<FluentQt::EditableComboBox *>("binding.mbMapSignal"); };
        QVERIFY(picker() && !picker()->isHidden());
        QVERIFY(picker()->completer());
        picker()->setCurrentIndex(picker()->findData("outlet"));
        const auto binding = item.binding();
        QCOMPARE(binding.value("mbMapKey").toString(), "outlet");
        QCOMPARE(binding.value("mbArea").toString(), ModbusArea::HoldingRegisters);
        QCOMPARE(binding.value("mbRegIndex").toInt(), 100);
        QCOMPARE(binding.value("mbBit").toInt(), -1);
        QCOMPARE(binding.value("mbRegOrder").toString(), modbusMapRegOrder(u"CD AB"));
        QCOMPARE(binding.value("mbSlaveFilter").toInt(), 7);
        QCOMPARE(binding.value("mbDataType").toString(), "int16");
        QCOMPARE(binding.value("mbAccess").toString(), "RW");
        QCOMPARE(binding.value("mbWriteFunc").toInt(), 16);
        QCOMPARE(binding.value("mbScale").toDouble(), 0.1);
        QCOMPARE(binding.value("mbOffset").toInt(), -40);
        QCOMPARE(binding.value("mbPeriod").toInt(), 250);
        QCOMPARE(binding.value("expression").toString(), "value + 1");
        QVERIFY(!binding.contains("mbFcFilter"));
        QCOMPARE(item.propertyValue("decimals").toString(), "1");
        QCOMPARE(item.propertyValue("unit").toString(), "custom");
        picker()->setCurrentIndex(picker()->findData("run"));
        QCOMPARE(item.binding().value("mbBit").toInt(), 1);
        QCOMPARE(item.propertyValue("enumTable").toString(), "State (2)");
        QCOMPARE(project.enumTables.value("State (2)").toString(), "0=Off\n1=On");
        auto other = item.binding();
        other.insert("sourceEndpoint", "localhost:502");
        item.setBinding(other);
        editor.refreshForm();
        QVERIFY(picker()->isHidden());
    }

    void pollerUsesGapFromAttachedMap()
    {
        QTemporaryDir dir;
        ModbusMap map;
        Project project;
        project.filePath = dir.filePath("panel.uidp");
        const auto path = dir.filePath("device.mbmap.json");
        project.widgets = {QJsonObject{{"type","SerialConfigCard"}, {"id","plc"}, {"properties",QJsonObject{
            {"defaultParser","modbus"}, {"modbusMapFile","device.mbmap.json"}}}}};
        project.logic = {{"points", QJsonArray{modbusPoint("a", "plc", 10), modbusPoint("b", "plc", 19)}}};
        for (const int gap : {0, 8}) {
            map.device.maxGapRegisters = gap;
            QVERIFY(map.save(path));
            FakeLink wire;
            RuntimeSurface surface;
            surface.build(project);
            auto *context = surface.context();
            auto *poller = context->modbusPoller();
            auto *port = context->registeredWidget("plc")->findChild<SerialLink *>();
            QVERIFY(port);
            const auto settings = poller->settings(port);
            QCOMPARE(settings.maxGapRegisters, std::optional<int>(gap));
            QVERIFY(wire.setParser("modbus", {}));
            poller->setLinkCard(&wire, &wire, settings);
            context->hub()->addLink(&wire, "plc");
            QCOMPARE(poller->blocks().size(), gap == 0 ? 2 : 1);
            QCOMPARE(poller->blocks().first().count, gap == 0 ? 1 : 10);
        }
    }

    void tcpPollerUsesTargetMapOverride()
    {
        QTemporaryDir dir;
        ModbusMap map;
        map.device.maxGapRegisters = 0;
        QVERIFY(map.save(dir.filePath("card.mbmap.json")));
        map.device.maxGapRegisters = 8;
        QVERIFY(map.save(dir.filePath("drive.mbmap.json")));
        const QJsonArray targets{
            QJsonObject{{"host", "127.0.0.1"}, {"port", 1}},
            QJsonObject{{"host", "127.0.0.1"}, {"port", 2}, {"modbusMapFile", "drive.mbmap.json"}},
            QJsonObject{{"host", "127.0.0.1"}, {"port", 3}, {"modbusMapFile", "missing.mbmap.json"}}};
        Project project;
        project.filePath = dir.filePath("panel.uidp");
        project.widgets = {tcpCard("plcs", 0, {{"defaultParser", "modbus_tcp"}, {"tcpTargets", targets},
                                                {"modbusMapFile", "card.mbmap.json"}})};
        RuntimeSurface surface;
        surface.build(project);
        auto *context = surface.context();
        auto *card = qobject_cast<TcpConfigCardWidget *>(context->registeredWidget("plcs"));
        QVERIFY(card);
        const QList<std::optional<int>> expected{0, 8, std::nullopt};
        for (int row = 0; row < expected.size(); ++row) {
            const auto previous = card->findChildren<TcpClientLink *>();
            card->connectEndpoint(row); // Settings are registered before the asynchronous socket connection.
            auto links = card->findChildren<TcpClientLink *>();
            for (auto *link : previous)
                links.removeOne(link);
            QCOMPARE(links.size(), 1);
            QCOMPARE(context->modbusPoller()->settings(links.first()).maxGapRegisters, expected.at(row));
        }
    }

    void modbus64BitPointReadAndWriteOverTcp()
    {
        const QString order = QStringLiteral("小端字节交换(DC BA)");
        const auto bindingFor = [&order](int address) {
            return QJsonObject{{"parseMode", "Modbus"}, {"sourceCardId", "plc"}, {"mbRegIndex", address},
                               {"mbDataType", "uint64"}, {"mbRegOrder", order}};
        };
        QString error;
        ModbusSlave slave({1}, ModbusSlaveStore({{QStringLiteral("hr"), {65516, 20}}}, {}));
        QVERIFY(slave.writeValue("hr", 65532, 0x1p64, "uint64", order));
        QVERIFY(slave.write("hr", 65516, {0xfeff, 0xffff, 0xffff, 0xffff}));
        TcpServerLink server;
        server.setModbusSlave(&slave);
        QVERIFY(server.setParser(QStringLiteral("modbus_tcp"), {}));
        QVERIFY2(server.listen(QStringLiteral("127.0.0.1"), 0, &error), qPrintable(error));
        const quint16 port = quint16(server.description().section(u':', -1).toUInt());
        QVERIFY(port > 0);

        auto display = modbusDisplay("display", 65532, 0, 0);
        display.insert("binding", bindingFor(65532));
        auto invalid = modbusDisplay("outside", 65533, 0, 0);
        invalid.insert("binding", bindingFor(65533));
        Project project;
        project.widgets = {tcpCard("plc", 10, {{"defaultHost", "127.0.0.1"}, {"defaultPort", int(port)},
                                               {"defaultParser", "modbus_tcp"}, {"modbusPeriod", 40}}),
            display, invalid,
            QJsonObject{{"id", "send"}, {"type", "PushButton"},
                {"geometry", QJsonObject{{"x", 10}, {"y", 230}, {"w", 160}, {"h", 36}}},
                {"properties", QJsonObject{{"commandMode", "Modbus"}, {"mbFunc", "16 写多个寄存器"},
                    {"mbWritePoint", "Destination"}, {"commandInputs", QJsonArray{
                        QJsonObject{{"inputId", pointInputId("Source")}, {"dataType", "uint64"}}}}}}}};
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "Source"}, {"binding", bindingFor(65516)}},
                                               QJsonObject{{"name", "Destination"}, {"binding", bindingFor(65532)}}}}};
        const auto document = project.toJson();
        QCOMPARE(document.value("version").toString(), QStringLiteral("1.4"));
        Project loaded;
        QVERIFY2(Project::fromJson(document, &loaded, &error), qPrintable(error));

        RuntimeSurface surface;
        surface.build(loaded);
        surface.show();
        QSignalSpy requests(surface.context()->hub(), &CommHub::bytesSent);
        QSignalSpy replies(surface.context()->hub(), &CommHub::rawReceived);
        const auto widgets = surface.widgets();
        auto *readout = widgets.at(1)->findChild<QLabel *>("numericDisplayValue");
        auto *send = widgets.at(3)->findChild<QPushButton *>();
        QVERIFY(readout && send);
        buttonFor(widgets.at(0), QStringLiteral("连接"))->click();
        QTRY_COMPARE(readout->text(), QStringLiteral("18446744073709551615"));
        QTRY_COMPARE(surface.context()->projectData()->sample("Source").value.toULongLong(),
                     qulonglong(18446744073709551614ULL));
        QCOMPARE(surface.context()->modbusPoller()->blocks(),
                 (QList<ModbusBlock>{{1, 3, 65516, 4, 40}, {1, 3, 65532, 4, 40}}));
        QCOMPARE(widgets.at(2)->bindingStatus(), HmiWidget::BindingStatus::Waiting);

        replies.clear();
        send->click();
        QTRY_VERIFY(pdus(rawOf(requests)).contains(QByteArray::fromHex("10fffc000408feffffffffffffff")));
        QTRY_VERIFY(pdus(rawOf(replies)).contains(QByteArray::fromHex("10fffc0004")));
        QTRY_COMPARE(readout->text(), QStringLiteral("18446744073709551614"));
        QCOMPARE(surface.context()->projectData()->sample("Destination").value.toULongLong(),
                 qulonglong(18446744073709551614ULL));
        QCOMPARE(slave.store().value("hr", 65532), quint16(0xfeff));
    }

    // Holding-register bit data point shared as both read binding and write target for ToggleSwitch and PushButton,
    // plus PropertyEditor visibility for bit fields.
    void modbusRegisterBitReadWriteAndEditor()
    {
        Project project;
        project.widgets = QJsonArray{
            QJsonObject{{"id", "sim"}, {"type", "TcpConfigCard"},
                        {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}, {"modbusRole", "从站"},
                                                   {"modbusSlave", 1}, {"slaveHrCount", 20},
                                                   {"slaveInit", "hr10=4"}}}},
            QJsonObject{{"id", "sw0"}, {"type", "ToggleSwitch"},
                        {"properties", QJsonObject{{"commandMode", "Modbus"}, {"mbWritePoint", "Relay0"}}},
                        {"binding", QJsonObject{{"parseMode", "工程数据点"}, {"key", "Relay0"}}}},
            QJsonObject{{"id", "btn1"}, {"type", "PushButton"},
                        {"properties", QJsonObject{{"commandMode", "Modbus"}, {"mbFunc", "06 写单寄存器"},
                                                   {"mbWritePoint", "Relay1"}, {"mbBitAction", "取反"}}}},
            QJsonObject{{"id", "led1"}, {"type", "LEDIndicator"},
                        {"binding", QJsonObject{{"parseMode", "工程数据点"}, {"key", "Relay1"}}}},
            QJsonObject{{"id", "led2"}, {"type", "LEDIndicator"},
                        {"binding", QJsonObject{{"parseMode", "Modbus"}, {"sourceCardId", "sim"},
                                                {"mbArea", "保持寄存器"}, {"mbRegIndex", 10}, {"mbBit", 2}}}}};
        project.logic = QJsonObject{{"points", QJsonArray{
            QJsonObject{{"name", "Relay0"}, {"binding", QJsonObject{
                {"parseMode", "Modbus"}, {"sourceCardId", "sim"}, {"mbArea", "保持寄存器"},
                {"mbRegIndex", 10}, {"mbBit", 0}}}},
            QJsonObject{{"name", "Relay1"}, {"binding", QJsonObject{
                {"parseMode", "Modbus"}, {"sourceCardId", "sim"}, {"mbArea", "保持寄存器"},
                {"mbRegIndex", 10}, {"mbBit", 1}}}}}}};

        RuntimeSurface surface;
        surface.build(project);
        QCOMPARE(surface.context()->hub()->modbusSlaves().size(), 1);
        ModbusSlave *slave = surface.context()->hub()->modbusSlaves().first();
        QApplication::processEvents();

        const auto widgetById = [&surface](const QString &id) -> HmiWidget * {
            for (HmiWidget *w : surface.widgets()) {
                if (w->property("fhmiWidgetId").toString() == id)
                    return w;
            }
            return nullptr;
        };
        auto *sw0 = widgetById("sw0")->findChild<FluentQt::SwitchButton *>("hmiToggleSwitch");
        auto *btn1 = widgetById("btn1")->findChild<QPushButton *>();
        QVERIFY(sw0 && btn1);
        QVERIFY(!sw0->isChecked());
        QVERIFY(surface.context()->projectData()->values().contains("Relay0"));
        QCOMPARE(surface.context()->projectData()->values().value("Relay0").toInt(), 0);
        QCOMPARE(surface.context()->projectData()->values().value("Relay1").toInt(), 0);

        // Toggle Relay0 ON -> sets bit 0 without touching bit 2 (4 -> 5).
        sw0->setChecked(true);
        QCOMPARE(slave->store().value(QStringLiteral("hr"), 10), quint16(5));
        QCOMPARE(surface.context()->projectData()->values().value("Relay0").toInt(), 1);
        QCOMPARE(surface.context()->projectData()->values().value("Relay1").toInt(), 0);

        // PushButton toggles Relay1 -> sets bit 1 (5 -> 7), then clears bit 1 (7 -> 5).
        btn1->click();
        QCOMPARE(slave->store().value(QStringLiteral("hr"), 10), quint16(7));
        QCOMPARE(surface.context()->projectData()->values().value("Relay1").toInt(), 1);
        btn1->click();
        QCOMPARE(slave->store().value(QStringLiteral("hr"), 10), quint16(5));
        QCOMPARE(surface.context()->projectData()->values().value("Relay1").toInt(), 0);

        // PropertyEditor hides mbDataType when binding.mbBit >= 0, shows ToggleSwitch mbBit only for 保持寄存器位,
        // and keeps PushButton mbBitAction visible when linked to a bit data point.
        PropertyEditor editor;
        editor.setProject(&project);
        editor.show();

        std::unique_ptr<CanvasItem> ledItem(CanvasItem::fromJson(project.widgets.at(4).toObject(), QString()));
        editor.showItem(ledItem.get());
        QApplication::processEvents();
        QWidget *bitSpin = fieldFor(&editor, QStringLiteral("位号"));
        QWidget *typeCombo = fieldFor(&editor, QStringLiteral("数据类型"));
        QVERIFY(bitSpin && !bitSpin->isHidden());
        QVERIFY(typeCombo && typeCombo->isHidden());

        // ToggleSwitch manual 保持寄存器位 vs 保持寄存器.
        std::unique_ptr<CanvasItem> swManual(CanvasItem::fromJson(QJsonObject{
            {"id", "swM"}, {"type", "ToggleSwitch"},
            {"properties", QJsonObject{{"commandMode", "Modbus"}, {"mbArea", "保持寄存器位"}, {"mbBit", 2}}}}, QString()));
        editor.showItem(swManual.get());
        QApplication::processEvents();
        auto hasVisibleLabel = [&editor](const QString &labelText) {
            for (auto *label : editor.findChildren<QLabel *>()) {
                if (label->text() == labelText && !label->isHidden())
                    return true;
            }
            return false;
        };
        QVERIFY(hasVisibleLabel(QStringLiteral("位号")));
        auto *areaCombo = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("写入区")));
        QVERIFY(areaCombo);
        areaCombo->setCurrentIndex(areaCombo->findData(ModbusArea::HoldingRegisters));
        QApplication::processEvents();
        QVERIFY(!hasVisibleLabel(QStringLiteral("位号")));

        // PushButton linked to Relay1 (holding register bit): mbBitAction stays visible while mbBit is hidden.
        std::unique_ptr<CanvasItem> btnLinked(CanvasItem::fromJson(project.widgets.at(2).toObject(), QString()));
        editor.showItem(btnLinked.get());
        QApplication::processEvents();
        QVERIFY(hasVisibleLabel(QStringLiteral("位操作")));
        QVERIFY(!hasVisibleLabel(QStringLiteral("位号")));

        // FrameTemplateEditor for manual FC06 PushButton: setting modbusBitEditor switches to bit action & updates preview.
        std::unique_ptr<CanvasItem> btnManual(CanvasItem::fromJson(QJsonObject{
            {"id", "btnM"}, {"type", "PushButton"},
            {"properties", QJsonObject{{"commandMode", "Modbus"}, {"commandTargetId", "sim"},
                                       {"mbFunc", "06 写单寄存器"}, {"mbAddress", 10}}}}, QString()));
        editor.showItem(btnManual.get());
        QApplication::processEvents();
        auto *editBtn = editor.findChild<QPushButton *>(QStringLiteral("editFrameTemplate"));
        QVERIFY(editBtn && !editBtn->isHidden());
        editBtn->click();
        QPointer<AppDialog> dialog(editor.findChild<AppDialog *>(QStringLiteral("frameTemplateEditor")));
        QVERIFY(dialog);
        auto *bitEditor = dialog->findChild<QSpinBox *>(QStringLiteral("modbusBitEditor"));
        auto *preview = dialog->findChild<QPlainTextEdit *>(QStringLiteral("frameTemplatePreview"));
        QVERIFY(bitEditor && preview);
        bitEditor->setValue(3);
        QApplication::processEvents();
        QVERIFY(preview->toPlainText().contains(QStringLiteral("位 3 = 1")));
        dialog->yesButton()->click();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(btnManual->propertyValue(QStringLiteral("mbBit")).toInt(), 3);
    }

    void migratedModbusPointDrivesRuleAndButton()
    {
        const QJsonObject slave{{"defaultParser", "modbus_tcp"}, {"modbusRole", "从站"},
                                {"slaveHrCount", 8}, {"slaveInit", "hr0=3"}};
        const QJsonObject command{{"commandMode", "Modbus"}, {"mbFunc", "06 写单寄存器"}, {"mbValue", "42"},
                                  {ModbusWritePoint, "setpoint"}};
        Project project;
        project.widgets = {tcpCard("old", 0, slave), tcpCard("new", 0, slave),
                           QJsonObject{{"id", "write"}, {"type", "PushButton"}, {"properties", command}}};
        project.logic = {{"points", QJsonArray{modbusPoint("setpoint", "old", 0)}},
                         {"rules", QJsonArray{rule("init", "startup", {writePoint("setpoint", "17")})}}};
        RouteMigrationSpec spec;
        spec.mappings = {{{"old", {}}, {"new", {}}}};
        const auto plan = planRouteMigration(project, spec);
        QCOMPARE(plan.changes.size(), 1);
        QCOMPARE(plan.followers.size(), 2);
        QString error;
        QVERIFY2(applyRouteMigration(project, plan, &error), qPrintable(error));
        RuntimeSurface surface;
        surface.build(project);
        auto *hub = surface.context()->hub();
        auto *old = hub->modbusSlaves({"old", {}}).value(0);
        auto *next = hub->modbusSlaves({"new", {}}).value(0);
        auto *button = surface.widgets().last()->findChild<QPushButton *>();
        QVERIFY(old && next && button);
        QCOMPARE(old->store().value("hr", 0), quint16(3));
        QCOMPARE(next->store().value("hr", 0), quint16(17));
        button->click();
        QCOMPARE(next->store().value("hr", 0), quint16(42));
        QCOMPARE(old->store().value("hr", 0), quint16(3));
        QCOMPARE(project.widgets.last().toObject().value("properties").toObject(), command);
    }

    void migratedDbcPointsReceiveOnlyTheirOwnChannel()
    {
        Project project;
        const QJsonObject card{{"id", "can"}, {"type", "CanConfigCard"}, {"properties", QJsonObject{
            {"defaultAdapter", CanAdapter::Virtual}, {"dbcFile", QStringLiteral(FHMI_TEST_DATA_DIR "/can_vectors.dbc")},
            {"canChannels", QJsonArray{QJsonObject{{"id", "CAN0"}, {"channel", "vcan0"}},
                                        QJsonObject{{"id", "CAN1"}, {"channel", "vcan1"}}}}}}};
        const auto point = [](const char *name, const char *endpoint) {
            return QJsonObject{{"name", name}, {"binding", QJsonObject{{"parseMode", ParseMode::CanField},
                {"sourceCardId", "can"}, {"sourceEndpoint", endpoint}, {"key", "VehicleData.VehicleSpeed"}}}};
        };
        project.widgets = {card};
        project.logic = {{"points", QJsonArray{point("left", "CAN0"), point("right", "CAN1"),
            QJsonObject{{"name", "delta"}, {"expression", "T['left'] - T['right']"}}}}};
        RouteMigrationSpec spec;
        spec.mappings = {{{"can", "CAN0"}, {"can", "CAN1"}}, {{"can", "CAN1"}, {"can", "CAN0"}}};
        QString error;
        const auto plan = planRouteMigration(project, spec);
        QVERIFY2(applyRouteMigration(project, plan, &error), qPrintable(error));
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        settings.channel = QStringLiteral("vcan0");
        CanLink first, second;
        QVERIFY2(first.open(settings, {}, {}, {}, &error), qPrintable(error));
        settings.channel = QStringLiteral("vcan1");
        QVERIFY2(second.open(settings, {}, {}, {}, &error), qPrintable(error));
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        auto *connectAll = buttonFor(surface.widgets().first(), QStringLiteral("全部连接"));
        QVERIFY(connectAll);
        connectAll->click();
        auto *context = surface.context();
        QTRY_COMPARE(context->hub()->connectedCanLinks({"can", {}}).size(), 2);
        CanFrame frame;
        frame.id = 168;
        frame.data = QByteArray::fromHex("140000000000");
        QVERIFY2(first.sendFrame(frame, &error), qPrintable(error));
        QTRY_COMPARE(context->projectData()->sample("right").value.toDouble(), 10.0);
        QVERIFY(!context->projectData()->sample("left").value.isValid());
        frame.data[0] = 70;
        QVERIFY2(second.sendFrame(frame, &error), qPrintable(error));
        QTRY_COMPARE(context->projectData()->sample("delta").value.toDouble(), 25.0);
        QCOMPARE(context->projectData()->sample("left").source.endpoint, "CAN1");
        QCOMPARE(context->projectData()->sample("right").source.endpoint, "CAN0");
    }

    void canMonitorSingleChannelLabels_data()
    {
        QTest::addColumn<QString>("adapter");
        QTest::addColumn<QString>("channel");
        QTest::addColumn<int>("deviceIndex");
        QTest::addColumn<int>("channelIndex");
        QTest::addColumn<QString>("label");
        QTest::newRow("zlg") << CanAdapter::Zlg << "" << 0 << 0 << "CAN0";
        QTest::newRow("zlg-second-device") << CanAdapter::Zlg << "" << 1 << 2 << "#1 CAN2";
        QTest::newRow("virtual") << CanAdapter::Virtual << " vcan0 " << 0 << 0 << "vcan0";
        QTest::newRow("virtual-loopback") << CanAdapter::Virtual << "LoopBack" << 0 << 0 << "vcan";
        QTest::newRow("virtual-default") << CanAdapter::Virtual << "" << 0 << 0 << "vcan";
        QTest::newRow("pcan-usb1") << CanAdapter::Pcan << "0x51" << 0 << 0 << "USB1";
        QTest::newRow("pcan-usb8") << CanAdapter::Pcan << "0x58" << 0 << 0 << "USB8";
        QTest::newRow("pcan-usb9") << CanAdapter::Pcan << "0x509" << 0 << 0 << "USB9";
        QTest::newRow("pcan-usb10") << CanAdapter::Pcan << "0X50a" << 0 << 0 << "USB10";
        QTest::newRow("pcan-usb16") << CanAdapter::Pcan << "0x510" << 0 << 0 << "USB16";
        QTest::newRow("pcan-other") << CanAdapter::Pcan << " 0x59 " << 0 << 0 << "0x59";
        QTest::newRow("pcan-default") << CanAdapter::Pcan << "" << 0 << 0 << "PCAN";
        QTest::newRow("socketcan") << CanAdapter::SocketCan << " can0 " << 0 << 0 << "can0";
        QTest::newRow("slcan-default") << CanAdapter::Slcan << "" << 0 << 0 << "CAN test bus";
    }

    void canMonitorSingleChannelLabels()
    {
        QFETCH(QString, adapter);
        QFETCH(QString, channel);
        QFETCH(int, deviceIndex);
        QFETCH(int, channelIndex);
        QFETCH(QString, label);
        CanSettings settings;
        settings.adapter = adapter;
        settings.channel = channel;
        settings.deviceIndex = deviceIndex;
        settings.channelIndex = channelIndex;
        ReceiveCanLink hardware;
        CanLink virtualBus;
        CanLink &link = adapter == CanAdapter::Virtual ? virtualBus : hardware;
        RuntimeContext context;
        context.hub()->addLink(&link, QStringLiteral("can"));
        std::unique_ptr<HmiWidget> monitor(createHmiWidget("CanMonitor", {}));
        monitor->attach(&context);
        auto *view = monitor->findChild<QTableView *>("canMessages");
        QVERIFY(view);
        QString error;
        QVERIFY2(link.open(settings, {}, {}, {}, &error), qPrintable(error));
        emit link.canFrames({CanFrame{}}, false);
        QTRY_COMPARE(view->model()->rowCount(), 1);
        const QModelIndex cell = view->model()->index(0, 10);
        QCOMPARE(view->model()->headerData(10, Qt::Horizontal).toString(), CanLink::tr("通道"));
        QCOMPARE(cell.data(Qt::DisplayRole).toString(), label);
        QCOMPARE(cell.data(Qt::ToolTipRole).toString(), QStringLiteral("can / ") + link.description());
    }

    void canMultiChannelRoutesBindingsCommandsAndUds()
    {
        const auto widget = [](const char *id, const char *type, QJsonObject props, QJsonObject binding = {}) {
            return QJsonObject{{"id", id}, {"type", type}, {"properties", props}, {"binding", binding}};
        };
        const auto binding = [](const char *endpoint) {
            return QJsonObject{{"parseMode", ParseMode::CanSignal}, {"sourceCardId", "can"},
                               {"sourceEndpoint", endpoint}, {"canId", "100"}, {"canStartBit", 0}, {"canBitLength", 8}};
        };
        const QJsonObject read{{"text", "Read VIN"}, {"commandMode", "CAN"}, {"commandTargetId", "can"},
                               {"commandEndpoint", "CAN0"}, {"canId", "7E0"}, {"command", "22 F1 90"},
                               {"waitForReply", true}, {"replyTimeoutMs", 3000}, {"replySuccess", "62 F1 90"},
                               {"replySuccessText", "VIN received"}};
        Project project;
        project.widgets = {
            widget("can", "CanConfigCard", {{"defaultAdapter", CanAdapter::Virtual}, {"canIsoTpPairs", "7E0:7E8"},
                {"canChannels", QJsonArray{
                    QJsonObject{{"id", "CAN0"}, {"channel", "vcan0"}, {"name", "Powertrain"}, {"canTransport", "ISO-TP"}},
                    QJsonObject{{"id", "CAN1"}, {"channel", "vcan1"}, {"canTransport", "ISO-TP"}}}}}),
            widget("a", "NumericDisplay", {}, binding("CAN0")),
            widget("b", "NumericDisplay", {}, binding("CAN1")),
            widget("all", "CanMonitor", {{"sourceCardId", "can"}, {"displayMode", "滚动日志"}}),
            widget("first", "CanMonitor", {{"sourceCardId", "can"}, {"sourceEndpoint", "CAN0"}, {"displayMode", "滚动日志"}}),
            widget("read", "PushButton", read)};
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "second"}, {"binding", binding("CAN1")}}}}};
        QString error;
        QVERIFY2(Project::validate(project.toJson(), &error), qPrintable(error));
        CanSettings ecu;
        ecu.adapter = CanAdapter::Virtual;
        ecu.transport = CanTransportMode::IsoTp;
        ecu.isoTpPairs = QStringLiteral("7E0:7E8");
        ecu.isoTpRole = IsoTpRole::Ecu;
        ecu.channel = QStringLiteral("vcan0");
        CanLink peer0, peer1;
        QVERIFY2(peer0.open(ecu, {}, {}, {}, &error), qPrintable(error));
        ecu.channel = QStringLiteral("vcan1");
        QVERIFY2(peer1.open(ecu, {}, {}, {}, &error), qPrintable(error));

        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        auto *context = surface.context();
        const auto widgets = surface.widgets();
        auto *card = qobject_cast<CanConfigCardWidget *>(widgets.at(0));
        QVERIFY(card);
        auto *connectAll = buttonFor(card, QStringLiteral("全部连接"));
        QVERIFY(connectAll);
        connectAll->click();
        const DataRoute route0{"can", "CAN0"}, route1{"can", "CAN1"};
        const auto canLinks = [&] { return context->hub()->connectedCanLinks({"can", {}}); };
        QTRY_COMPARE(canLinks().size(), 2);
        QVERIFY(labelShown(card, QStringLiteral("已连接 2/2")));
        QCOMPARE(connectAll->text(), QStringLiteral("全部断开"));
        auto *can0 = context->hub()->connectedCanLinks(route0).value(0);
        auto *can1 = context->hub()->connectedCanLinks(route1).value(0);
        QVERIFY(can0 && can1 && can0 != can1);
        QCOMPARE(can0->settings().channel, QStringLiteral("vcan0"));
        QCOMPARE(can1->settings().channel, QStringLiteral("vcan1"));
        QCOMPARE(can0->settings().effectiveTpIntervalMs(), 0);
        QVERIFY(!can0->hasPeerStreams());

        const auto raw = [](quint32 id, const QByteArray &data) { return CanFrame{id, false, false, false, false, false, data}; };
        auto *a = widgets.at(1)->findChild<QLabel *>("numericDisplayValue");
        auto *b = widgets.at(2)->findChild<QLabel *>("numericDisplayValue");
        auto *viewAll = widgets.at(3)->findChild<QTableView *>("canMessages");
        auto *view0 = widgets.at(4)->findChild<QTableView *>("canMessages");
        QVERIFY(a && b && viewAll && view0);
        QVERIFY2(peer0.sendFrame(raw(0x100, QByteArray(1, 17)), &error), qPrintable(error));
        QVERIFY2(peer1.sendFrame(raw(0x100, QByteArray(1, 38)), &error), qPrintable(error));
        QTRY_COMPARE(a->text().toDouble(), 17.0);
        QTRY_COMPARE(b->text().toDouble(), 38.0);
        QCOMPARE(context->projectData()->sample("second").source.endpoint, QStringLiteral("CAN1"));
        const auto *model = viewAll->model();
        QTRY_COMPARE(model->rowCount(), 2);
        QMap<QString, QString> channelTooltips;
        for (int row = 0; row < model->rowCount(); ++row) {
            const QModelIndex cell = model->index(row, 10);
            channelTooltips.insert(cell.data(Qt::DisplayRole).toString(), cell.data(Qt::ToolTipRole).toString());
        }
        QCOMPARE(channelTooltips.value("CAN0"), QStringLiteral("can · CAN0 / 虚拟 CAN vcan0"));
        QCOMPARE(channelTooltips.value("CAN1"), QStringLiteral("can · CAN1 / 虚拟 CAN vcan1"));
        QTRY_COMPARE(view0->model()->rowCount(), 1);
        const QModelIndex firstChannel = view0->model()->index(0, 10);
        QCOMPARE(firstChannel.data(Qt::DisplayRole).toString(), QStringLiteral("CAN0"));
        QCOMPARE(firstChannel.data(Qt::ToolTipRole).toString(), QStringLiteral("can · CAN0 / 虚拟 CAN vcan0"));
        QTemporaryDir directory;
        auto *monitor = dynamic_cast<CanMonitorWidget *>(widgets.at(4));
        const auto path = directory.filePath("can.csv");
        QVERIFY(directory.isValid() && monitor);
        QVERIFY2(monitor->saveCsv(path, &error), qPrintable(error));
        QFile csv(path);
        QVERIFY(csv.open(QIODevice::ReadOnly));
        QVERIFY(csv.readAll().contains(QStringLiteral("\"can\",\"CAN0 · 虚拟 CAN vcan0\"").toUtf8()));

        const QJsonObject tx{{"commandMode", "CAN"}, {"commandTargetId", "can"}, {"canId", "100"},
                             {"commandEndpoint", "CAN0"}};
        auto noEndpoint = tx;
        noEndpoint.remove("commandEndpoint");
        QVERIFY(!context->send(CommandEncoder::encode(noEndpoint, QStringLiteral("AA"))));
        QVERIFY(context->send(CommandEncoder::encode(tx, QStringLiteral("AA"))));
        QTRY_COMPARE(peer0.receivedCount(), 1u);
        QCOMPARE(peer1.receivedCount(), 0u);
        QCOMPARE(can1->sentCount(), 0u);

        QSignalSpy notices(context, &RuntimeContext::notificationRequested);
        auto *readButton = widgets.at(5)->findChild<QPushButton *>();
        QVERIFY(readButton);
        readButton->click();
        QTRY_COMPARE(peer0.receivedCount(), 2u);
        QCOMPARE(peer1.receivedCount(), 0u);
        const auto vin = raw(0x7E8, QByteArray::fromHex("62 F1 90") + QByteArrayLiteral("LSVAA4187N2123456"));
        QSignalSpy wrongChannel(can1, &CanLink::frameDecoded);
        QVERIFY2(peer1.sendFrame(vin, &error), qPrintable(error));
        QTRY_COMPARE(wrongChannel.size(), 1);
        QCOMPARE(wrongChannel.first().first().value<CanFrame>().data, vin.data);
        QVERIFY(notices.isEmpty()); // CAN1 received the same UDS response while CAN0 still waits.
        QVERIFY2(peer0.sendFrame(vin, &error), qPrintable(error));
        QTRY_COMPARE(notices.size(), 1);
        compareReplyNotice(notices, QStringLiteral("VIN received"), NotifyType::Success);

        connectAll->click();
        QTRY_VERIFY(!can0->isBusy() && !can1->isBusy());
        QVERIFY(canLinks().isEmpty());
        QVERIFY(labelShown(card, QStringLiteral("未连接")));
    }

    void canChannelManagerEditsAndConnectsSelectedChannels()
    {
        const QJsonArray channels{QJsonObject{{"id", "CAN0"}, {"name", "Drive"}, {"channel", "vcan0"}},
                                  QJsonObject{{"id", "CAN1"}, {"channel", "vcan1"}}};
        const QJsonObject props{{"defaultAdapter", CanAdapter::Virtual}, {"canChannels", channels}};
        Project project;
        project.widgets = {QJsonObject{{"id", "can"}, {"type", "CanConfigCard"}, {"properties", props}}};
        PlayerWindow player(project);
        player.resize(1140, 790);
        player.show();
        auto *card = qobject_cast<CanConfigCardWidget *>(player.surface()->widgets().first());
        QVERIFY(card);
        auto *manage = card->findChild<QPushButton *>("canManageChannels");
        QVERIFY(manage && manage->isVisible());
        manage->click();
        QPointer dialog(player.findChild<AppDialog *>("canChannelsDialog"));
        QVERIFY(dialog);
        auto *table = dialog->findChild<QTableWidget *>("canChannelRows");
        auto *connectSelected = dialog->findChild<QPushButton *>("canConnectSelected");
        auto *disconnectSelected = dialog->findChild<QPushButton *>("canDisconnectSelected");
        auto *connectAll = dialog->findChild<QPushButton *>("canConnectAll");
        auto *edit = dialog->findChild<QPushButton *>("canEditChannel");
        QVERIFY(table && connectSelected && disconnectSelected && connectAll && edit);
        QCOMPARE(table->rowCount(), 2);
        QCOMPARE(table->item(0, 0)->text(), QStringLiteral("CAN0 · Drive"));
        table->setCurrentCell(0, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        connectSelected->click();
        const auto connected = [&] { return player.surface()->context()->hub()->connectedCanLinks({"can", {}}); };
        QTRY_COMPARE(connected().size(), 1);
        QVERIFY(labelShown(card, QStringLiteral("已连接 1/2")));
        QVERIFY(!edit->isEnabled());

        table->setCurrentCell(1, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        QVERIFY(edit->isEnabled());
        edit->click();
        QPointer editor(player.findChild<AppDialog *>("canEditChannelDialog"));
        QVERIFY(editor);
        auto *bus = editor->findChild<FluentQt::EditableComboBox *>("canEditPhysicalChannel");
        auto *rate = editor->findChild<FluentQt::ComboBox *>("canEditBitrate");
        auto *fd = editor->findChild<FluentQt::ComboBox *>("canEditFd");
        QVERIFY(bus && rate && fd);
        bus->setCurrentIndex(bus->findData(QStringLiteral("vcan3")));
        QVERIFY(selectValue(rate, QStringLiteral("250k")));
        fd->setCurrentIndex(1);
        editor->yesButton()->click();
        QTRY_VERIFY(!editor);
        QCOMPARE(table->item(1, 1)->text(), QStringLiteral("vcan3 / 250k/2M FD"));
        QCOMPARE(card->properties().value("canChannels").toArray(), channels);

        connectAll->click();
        QTRY_COMPARE(connected().size(), 2);
        QCOMPARE(card->channelSettings(1).channel, QStringLiteral("vcan3"));
        QCOMPARE(card->channelSettings(1).bitrate, 250000u);
        QVERIFY(card->channelSettings(1).fd);
        QVERIFY(disconnectSelected->isEnabled());
        disconnectSelected->click();
        QTRY_COMPARE(table->item(1, 2)->text(), QStringLiteral("未连接"));
        QVERIFY(edit->isEnabled());
        QCOMPARE(connected().size(), 1);
        dialog->yesButton()->click();
        QTRY_VERIFY(!dialog);
        card->detach();
        QCOMPARE(card->channels().at(1).channel, QStringLiteral("vcan1"));
        QCOMPARE(connected().size(), 0);

        // The legacy Virtual card can retain a hidden physical-channel value from hardware.
        const auto fields = card->findChildren<FluentQt::EditableComboBox *>();
        const auto physical = std::find_if(fields.cbegin(), fields.cend(), [](const FluentQt::EditableComboBox *field) {
            return field->placeholderText() == QStringLiteral("选择或输入通道");
        });
        QVERIFY(physical != fields.cend());
        (*physical)->setCurrentText(QStringLiteral("vcan2"));
        card->setProperties({{"defaultAdapter", CanAdapter::Virtual}});
        card->attach(player.surface()->context());
        auto *single = card->findChild<CanLink *>();
        auto *connectSingle = buttonFor(card, QStringLiteral("连接"));
        QVERIFY(single && connectSingle);
        connectSingle->click();
        QTRY_VERIFY(single->isConnected());
        QVERIFY(single->settings().channel.isEmpty());
        QVERIFY(single->sendFrame(CanFrame{0x100, false, false, false, false, false, QByteArray(1, 1)}, nullptr));
        QTRY_COMPARE(single->receivedCount(), 1u);
        card->detach();
    }

    void isoTpUdsDiagnosticsReachBindingsMonitorAndReplyWait()
    {
        const auto widget = [](const char *id, const char *type, const QJsonObject &props,
                               const QJsonObject &binding = {}) {
            return QJsonObject{{"id", id}, {"type", type}, {"properties", props}, {"binding", binding}};
        };
        const QJsonObject vinBinding{{"parseMode", ParseMode::CanSignal}, {"sourceCardId", "can"}, {"canId", "7E8"},
                                     {"canStartBit", 24}, {"canBitLength", 136}, {"canValueType", "ASCII"},
                                     {"canPrefix", "62 F1 90"}};
        const QJsonObject voltageBinding{{"parseMode", ParseMode::CanSignal}, {"sourceCardId", "can"}, {"canId", "7E8"},
                                         {"canStartBit", 24}, {"canBitLength", 16}, {"canPrefix", "62 01 00"}};
        const QJsonObject read{{"text", "读取 VIN"}, {"commandMode", "CAN"}, {"commandTargetId", "can"},
                               {"canId", "7E0"}, {"command", "22 F1 90"}, {"waitForReply", true},
                               {"replyTimeoutMs", 300}, {"replySuccess", "62 F1 90"}, {"replyFailure", "7F 22"},
                               {"replySuccessText", "读取成功"}};
        QJsonObject write = read;
        write.insert("text", "写入参数");
        write.insert("command", "2E 01 00 22");
        write.insert("replySuccess", "6E 01 00");
        write.insert("replyFailure", "7F 2E");
        write.insert("replyFailureText", "安全访问被拒绝");

        Project project;
        project.widgets = {
            widget("can", "CanConfigCard", {{"defaultAdapter", CanAdapter::Virtual},
                   {"canTransport", CanTransportMode::IsoTp}, {"canIsoTpPairs", "7E0:7E8"}}),
            widget("monitor", "CanMonitor", {{"displayMode", "滚动日志"}, {"showFilter", true}}),
            widget("vin", "Label", {{"text", "VIN"}}, vinBinding),
            widget("voltage", "NumericDisplay", {{"unit", "V"}}, voltageBinding),
            widget("read", "PushButton", read), widget("write", "PushButton", write),
        };
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "voltage"}, {"binding", voltageBinding}}}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        auto *context = surface.context();
        const auto widgets = surface.widgets();
        QCOMPARE(widgets.size(), 6);
        auto *builtinLink = widgets.at(0)->findChild<CanLink *>();
        auto *role = widgets.at(0)->findChild<FluentQt::ComboBox *>("canIsoTpRole");
        const auto *address = widgets.at(0)->findChild<FluentQt::EditableComboBox *>("canLocalAddress");
        QVERIFY(builtinLink && role && address && role->isVisible() && address->isHidden());
        QCOMPARE(role->currentData().toString(), IsoTpRole::Tester);
        auto *connectButton = buttonFor(widgets.at(0), QStringLiteral("连接"));
        QVERIFY(connectButton);
        connectButton->click();
        QTRY_VERIFY(builtinLink->isConnected());
        QVERIFY(!role->isEnabled());
        QCOMPARE(builtinLink->settings().isoTpRole, IsoTpRole::Tester);
        QCOMPARE(builtinLink->settings().isoTpPairs, QStringLiteral("7E0:7E8"));
        builtinLink->close();
        QTRY_VERIFY(role->isEnabled());
        auto *view = widgets.at(1)->findChild<QTableView *>("canMessages");
        auto *typeFilter = widgets.at(1)->findChild<FluentQt::ComboBox *>("canTypeFilter");
        auto *vin = widgets.at(2)->findChild<QLabel *>();
        auto *voltage = widgets.at(3)->findChild<QLabel *>("numericDisplayValue");
        auto *readButton = widgets.at(4)->findChild<QPushButton *>();
        auto *writeButton = widgets.at(5)->findChild<QPushButton *>();
        QVERIFY(view && typeFilter && vin && voltage && readButton && writeButton);
        context->hub()->removeLink(builtinLink);
        ReceiveCanLink link;
        context->hub()->addLink(&link, "can");
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        settings.transport = CanTransportMode::IsoTp;
        settings.isoTpPairs.clear();
        QString error;
        QVERIFY(!link.open(settings, {}, {}, {}, &error));
        QVERIFY(error.contains(QStringLiteral("请配置至少一条通道配对规则")));
        settings.isoTpPairs = QStringLiteral("7E0:7E8");
        QVERIFY2(link.open(settings, {}, "7E8 sid : 0|8@1+ (1,0)", "7E8", &error), qPrintable(error));
        QVERIFY(link.expectedIsoTpReplyIds({0x7E0, false}) == QList<CanId>{(CanId{0x7E8, false})});
        QSignalSpy notices(context, &RuntimeContext::notificationRequested);
        QSignalSpy decoded(&link, &CanLink::frameDecoded);
        QSignalSpy raw(&link, &Link::rawReceived);
        const auto frame = [](quint32 id, const char *bytes) {
            return CanFrame{id, id > Can::MaxStandardId, false, false, false, false, QByteArray::fromHex(bytes),
                            QDateTime::currentMSecsSinceEpoch(), Can::monotonicMs()};
        };
        link.bus->inject({frame(0x7E8, "05620100EE02CCCC")});
        QCOMPARE(voltage->text().toDouble(), 750.0);
        QCOMPARE(context->projectData()->sample("voltage").quality, DataQuality::Current);
        const QString initialVin = vin->text();
        QCOMPARE(decoded.size(), 1);
        QCOMPARE(raw.size(), 1);

        readButton->click();
        QCOMPARE(link.bus->writes.size(), 1);
        QCOMPARE(link.bus->writes.first().id, 0x7E0u);
        QCOMPARE(link.bus->writes.first().data, QByteArray::fromHex("0322F190CCCCCCCC"));
        QTest::qWait(150);
        QVERIFY(notices.isEmpty());
        link.bus->inject({frame(0x7E8, "037F2278CCCCCCCC")});
        QCOMPARE(decoded.size(), 2);
        QVERIFY(notices.isEmpty());
        QTest::qWait(300);
        QVERIFY(notices.isEmpty()); // The original 300 ms deadline passed after NRC 0x78.
        QCOMPARE(vin->text(), initialVin);

        link.bus->inject({frame(0x7E8, "62F190CCCCCCCCCC"), frame(0x7E8, "101462F1904C5356")});
        QCOMPARE(link.bus->writes.size(), 2);
        QCOMPARE(link.bus->writes.last().id, 0x7E0u);
        QCOMPARE(link.bus->writes.last().data, QByteArray::fromHex("300000CCCCCCCCCC"));
        link.bus->inject({frame(0x7E8, "214141343138374E")});
        QCOMPARE(vin->text(), initialVin);
        QVERIFY(notices.isEmpty());
        QCOMPARE(decoded.size(), 2);
        QCOMPARE(raw.size(), 2);

        QString vinAtToast;
        connect(context, &RuntimeContext::notificationRequested, &surface,
                [&](const QString &, const QString &, const QString &, int) { vinAtToast = vin->text(); });
        const auto last = frame(0x7E8, "2232313233343536");
        link.bus->inject({last});
        QCOMPARE(vin->text(), QStringLiteral("LSVAA4187N2123456"));
        QCOMPARE(vinAtToast, vin->text());
        compareReplyNotice(notices, QStringLiteral("读取成功"), NotifyType::Success);
        QCOMPARE(voltage->text().toDouble(), 750.0);
        QCOMPARE(context->projectData()->sample("voltage").quality, DataQuality::Current);
        QCOMPARE(context->projectData()->sample("voltage").value.toInt(), 750);
        QCOMPARE(decoded.size(), 3);
        QCOMPARE(raw.size(), 3);
        const auto payload = decoded.last().first().value<CanFrame>();
        QCOMPARE(payload.tpPackets, 3);
        QCOMPARE(payload.timestampMs, last.timestampMs);
        QCOMPARE(payload.receivedAtMs, last.receivedAtMs);
        QCOMPARE(decoded.last().at(1).value<Message>().value("sid").toInt(), 0x62);
        QCOMPARE(link.receivedCount(), 6u);
        const int tpIndex = typeFilter->findText(QStringLiteral("TP"));
        QVERIFY(tpIndex >= 0);
        typeFilter->setCurrentIndex(tpIndex);
        const auto *model = view->model();
        QTRY_COMPARE(model->rowCount(), 4); // SF voltage, SF request, NRC, VIN.
        QCOMPARE(model->index(3, 4).data().toString(), QStringLiteral("TP (3)"));
        QCOMPARE(model->index(3, 5).data().toInt(), 20);
        QVERIFY(view->columnWidth(5) >= QFontMetrics(view->font()).horizontalAdvance(QStringLiteral("16384")));

        notices.clear();
        writeButton->click();
        QCOMPARE(link.bus->writes.last().data, QByteArray::fromHex("042E010022CCCCCC"));
        link.bus->inject({frame(0x7E8, "037F2E33CCCCCCCC")});
        compareReplyNotice(notices, QStringLiteral("安全访问被拒绝"), NotifyType::Error);
    }

    void canReplyWaitMatchesFunctionalResponsesAndExplicitLoopback()
    {
        RuntimeContext context;
        CanLink loopback;
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        QString error;
        QVERIFY2(loopback.open(settings, {}, {}, {}, &error), qPrintable(error));
        context.hub()->addLink(&loopback, "can");
        context.setActive(true);
        QJsonObject props{{"commandMode", "CAN"}, {"commandTargetId", "can"}, {"canId", "7E0"}, {"command", "22 F1 90"},
                          {"waitForReply", true}, {"replyTimeoutMs", 50}};
        std::unique_ptr<HmiWidget> widget(createHmiWidget("PushButton", props));
        widget->attach(&context);
        auto *button = widget->findChild<QPushButton *>();
        QVERIFY(button);
        QSignalSpy notices(&context, &RuntimeContext::notificationRequested);
        button->click();
        QVERIFY(notices.isEmpty()); // The unpaired fallback ignores the request echo.
        QTRY_COMPARE(notices.size(), 1);
        compareReplyNotice(notices, QStringLiteral("设备无响应"), NotifyType::Warning);
        props.insert("replyCanId", "7E0");
        widget->setProperties(props);
        notices.clear();
        button->click();
        compareReplyNotice(notices, QStringLiteral("设置成功"), NotifyType::Success);

        ReceiveCanLink diagnostic;
        settings.transport = CanTransportMode::IsoTp;
        settings.isoTpPairs = QStringLiteral("18DA");
        QVERIFY2(diagnostic.open(settings, {}, {}, {}, &error), qPrintable(error));
        context.hub()->removeLink(&loopback);
        context.hub()->addLink(&diagnostic, "can");
        props.remove("replyCanId");
        props.insert("canId", "18DB33F1");
        props.insert("replySuccess", "62 F1 90");
        props.insert("replyFailure", "7F 22");
        widget->setProperties(props);
        const auto frame = [](quint32 id, const char *data) {
            return CanFrame{id, true, false, false, false, false, QByteArray::fromHex(data)};
        };
        diagnostic.bus->replyOnSend = {frame(0x18DAF1F4, "037F2278CCCCCCCC")};
        notices.clear();
        button->click();
        QCOMPARE(diagnostic.bus->writes.last().id, 0x18DB33F1u);
        diagnostic.bus->inject({frame(0x18DAF0F4, "0362F190CCCCCCCC")});
        QTest::qWait(100);
        QVERIFY(notices.isEmpty()); // NRC received inside sendResolved extends the initial timeout too.
        diagnostic.bus->inject({frame(0x0CDAF1E1, "0362F190CCCCCCCC")});
        compareReplyNotice(notices, QStringLiteral("设置成功"), NotifyType::Success);
    }

    void isoTpManualCanFdSendAndBitPreviewSupportFourKiB()
    {
        RuntimeContext context;
        ReceiveCanLink link;
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        settings.transport = CanTransportMode::IsoTp;
        settings.fd = true;
        QString error;
        QVERIFY2(link.open(settings, {}, "7E0 lastBit : 32767|1@1+ (1,0)", {}, &error), qPrintable(error));
        context.hub()->addLink(&link, "can");
        context.setActive(true);
        std::unique_ptr<HmiWidget> card(createHmiWidget("DataSendCard", {{"commandMode", "CAN"}, {"commandTargetId", "can"}}));
        card->attach(&context);
        auto *input = card->findChild<QLineEdit *>();
        auto *send = card->findChild<QPushButton *>();
        QVERIFY(input && send);
        QList<CanFrame> logical;
        connect(&link, &CanLink::canFrames, &context, [&](const auto &frames, bool sent) {
            if (sent)
                for (const auto &frame : frames)
                    if (frame.tpPackets)
                        logical.append(frame);
        });
        input->setText(QStringLiteral("7E0##1010203040506070809"));
        send->click();
        QCOMPARE(link.bus->writes.size(), 1);
        QCOMPARE(link.bus->writes.last().data, QByteArray::fromHex("0009010203040506070809CC"));
        QCOMPARE(logical.size(), 1);
        QCOMPARE(logical.last().data.size(), 9);
        logical.clear();

        const QByteArray payload(Can::MaxSignalBytes, char(0xE1));
        input->setText(QStringLiteral("7E0##1") + QString::fromLatin1(payload.toHex()));
        send->click();
        QCOMPARE(link.bus->writes.size(), 2);
        QCOMPARE(link.bus->writes.last().data.first(6), QByteArray::fromHex("100000001000"));
        QVERIFY(logical.isEmpty());
        link.bus->inject({{0x7E8, false, true, true, false, false, QByteArray::fromHex("300000")}});
        QTRY_COMPARE(logical.size(), 1);
        QCOMPARE(logical.last().data, payload);
        QCOMPARE(logical.last().tpPackets, 66);
        openCanPacketPreview(logical.last(), link.signalSet(), link.dataSource(), card.get());
        auto *preview = card->findChild<AppDialog *>("canPacketPreview");
        QVERIFY(preview);
        auto *bits = preview->findChild<QTableView *>("canPacketBits");
        auto *fields = preview->findChild<QTableWidget *>();
        QVERIFY(bits && fields);
        QCOMPARE(bits->model()->rowCount(), Can::MaxSignalBytes);
        QCOMPARE(fields->item(0, 1)->text(), QStringLiteral("32767"));
        QCOMPARE(fields->item(0, 3)->text(), QStringLiteral("1"));
        preview->close();

        QTimer::singleShot(0, card.get(), [&] {
            auto *dialog = card->findChild<AppDialog *>("canBitBindingDialog");
            if (!dialog)
                return;
            auto *prefix = dialog->findChild<QLineEdit *>("canSignalPrefix");
            auto *sample = dialog->findChild<QLineEdit *>("canSignalSample");
            if (!prefix || !sample) {
                dialog->reject();
                return;
            }
            prefix->setText(QStringLiteral("E1 E1"));
            sample->setText(Can::frameLine(logical.last()));
            dialog->yesButton()->click();
        });
        QTimer::singleShot(1000, card.get(), [parent = card.get()] {
            if (auto *dialog = parent->findChild<AppDialog *>("canBitBindingDialog"))
                dialog->reject();
        });
        const auto binding = editCanBitBinding(nullptr,
            {{"canId", "7E0"}, {"canStartBit", Can::MaxSignalBit}, {"canBitLength", 1}}, {}, card.get());
        QVERIFY(binding);
        QCOMPARE(binding->value("canPrefix").toString(), QStringLiteral("E1 E1"));
        QCOMPARE(binding->value("canStartBit").toInt(), Can::MaxSignalBit);
    }

    void canMultiFrameReachesMonitorAndWidgets()
    {
        Project project;
        const QString dbc = QStringLiteral(FHMI_TEST_DATA_DIR "/can_j1939.dbc");
        const auto named = [](const char *key, const QString &mode = ParseMode::CanField) {
            return QJsonObject{{"parseMode", mode}, {"sourceCardId", "can"}, {"key", key}};
        };
        const auto widget = [](const char *id, const char *type, int x, int y, int w, int h,
                               const QJsonObject &properties, const QJsonObject &binding = {}) {
            return QJsonObject{{"id", id}, {"type", type}, {"properties", properties}, {"binding", binding},
                {"geometry", QJsonObject{{"x", x}, {"y", y}, {"w", w}, {"h", h}}}};
        };
        const QJsonObject bitVin{{"parseMode", ParseMode::CanSignal}, {"sourceCardId", "can"}, {"canId", "180256F4"},
                                 {"canStartBit", 192}, {"canBitLength", 136}, {"canValueType", "ASCII"}};
        project.widgets = {
            widget("can", "CanConfigCard", 10, 10, 355, 180,
                {{"defaultAdapter", CanAdapter::Virtual}, {"canTransport", CanTransportMode::Gb27930},
                 {"dbcFile", dbc}, {"canFilter", "1C0256F4"}}),
            widget("monitor", "CanMonitor", 378, 10, 790, 350,
                {{"displayMode", "滚动日志"}, {"showFilter", true}, {"showSignals", true}}),
            widget("vin", "Label", 10, 200, 355, 36, {{"text", "VIN"}}, named("BRM.VIN")),
            widget("rawVin", "Label", 10, 240, 355, 36, {{"text", "VIN by bit"}}, bitVin),
            widget("voltage", "NumericDisplay", 10, 288, 355, 90, {{"unit", "V"}}, named("BRM.TotalVoltage")),
            widget("cells", "BmsCellMatrix", 378, 370, 700, 250, {}, named("BMV.CellVoltage", ParseMode::KeyValue)),
        };
        RuntimeSurface surface;
        surface.build(project);
        surface.show();
        const auto items = surface.widgets();
        QCOMPARE(items.size(), 6);
        auto *builtinLink = items.at(0)->findChild<CanLink *>();
        auto *mode = items.at(0)->findChild<FluentQt::ComboBox *>("canTransport");
        auto *address = items.at(0)->findChild<FluentQt::EditableComboBox *>("canLocalAddress");
        QVERIFY(builtinLink && mode && address && mode->isVisible() && address->isVisible());
        QCOMPARE(mode->currentData().toString(), CanTransportMode::Gb27930);
        QCOMPARE(address->itemData(address->findText(QStringLiteral("56（充电机）"))).toString(), QStringLiteral("56"));
        auto *monitor = dynamic_cast<CanMonitorWidget *>(items.at(1));
        QVERIFY(monitor);
        auto *view = monitor->findChild<QTableView *>("canMessages");
        auto *typeFilter = monitor->findChild<FluentQt::ComboBox *>("canTypeFilter");
        auto *vin = items.at(2)->findChild<QLabel *>();
        auto *rawVin = items.at(3)->findChild<QLabel *>();
        auto *voltage = items.at(4)->findChild<QLabel *>("numericDisplayValue");
        auto *cells = items.at(5);
        QVERIFY(view && typeFilter && vin && rawVin && voltage);
        auto *hub = surface.context()->hub();
        hub->removeLink(builtinLink);
        ReceiveCanLink link;
        hub->addLink(&link, QStringLiteral("can"));

        const auto peerTransfer = [](quint32 pgn, const QByteArray &payload) {
            const qint64 now = Can::monotonicMs();
            const auto packets = (payload.size() + 6) / 7;
            const auto control = [&](quint32 id, const QByteArray &head) {
                auto bytes = head.leftJustified(8, char(0xFF));
                J1939::writePgn(bytes.data() + 5, pgn);
                return CanFrame{id, true, false, false, false, false, bytes, 1700000000000LL, now};
            };
            QByteArray size;
            size.append(char(payload.size() & 0xFF)).append(char(payload.size() >> 8)).append(char(packets));
            const auto cts = QByteArray(1, char(J1939::CmCts)) + char(packets) + char(1);
            QList<CanFrame> frames{control(0x1CEC56F4, QByteArray(1, char(J1939::CmRts)) + size),
                                   control(0x1CECF456, cts)};
            for (int seq = 1; seq <= packets; ++seq) {
                const auto bytes = payload.mid((seq - 1) * 7, 7).leftJustified(7, char(0xFF));
                frames.append({0x1CEB56F4, true, false, false, false, false, QByteArray(1, char(seq)) + bytes,
                               1700000000000LL + seq, now});
            }
            frames.append(control(0x1CECF456, QByteArray(1, char(J1939::CmEndOfMsgAck)) + size));
            return frames;
        };
        auto brm = QByteArray::fromHex("01010003D204E40C4341544C").leftJustified(49, char(0xFF));
        brm.replace(24, 17, "LSVAA4187N2123456");
        const auto brmFrames = peerTransfer(0x0200, brm);
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        settings.transport = CanTransportMode::Gb27930;
        settings.tpIntervalMs = 0;
        QString error;
        settings.localAddress = QStringLiteral("FF");
        QVERIFY(!link.open(settings, dbc, {}, {}, &error));
        QVERIFY(error.contains("FF"));
        settings.localAddress.clear();
        const QString filter = project.widgets.first().toObject().value("properties").toObject().value("canFilter").toString();
        QVERIFY2(link.open(settings, dbc, {}, filter, &error), qPrintable(error));
        QSignalSpy decoded(&link, &CanLink::frameDecoded);
        link.bus->inject(brmFrames);
        QCOMPARE(decoded.size(), 1);
        QCOMPARE(decoded.first().at(0).value<CanFrame>().tpPackets, 7);
        QCOMPARE(link.receivedCount(), 0u);
        QCOMPARE(link.sentCount(), 0u);
        QVERIFY(link.bus->writes.isEmpty());
        const auto *model = view->model();
        QTRY_COMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, 2).data().toString(), QStringLiteral("0x1C0256F4"));
        QCOMPARE(model->index(0, 4).data().toString(), QStringLiteral("TP (7)"));
        QCOMPARE(model->index(0, 5).data().toInt(), 49);
        QCOMPARE(vin->text(), QStringLiteral("LSVAA4187N2123456"));
        QCOMPARE(rawVin->text(), vin->text());
        QCOMPARE(voltage->text().toDouble(), 330.0);

        link.close();
        QVERIFY2(link.open(settings, dbc, {}, {}, &error), qPrintable(error));
        link.bus->inject(brmFrames);
        QCOMPARE(link.receivedCount(), quint64(brmFrames.size()));
        QTRY_COMPARE(model->rowCount(), brmFrames.size() + 1);
        QCOMPARE(model->index(0, 2).data().toString(), QStringLiteral("0x1CEC56F4"));
        QCOMPARE(model->index(8, 2).data().toString(), QStringLiteral("0x1CEB56F4"));
        QCOMPARE(model->index(9, 4).data().toString(), QStringLiteral("TP (7)"));
        const int tpIndex = typeFilter->findText(QStringLiteral("TP"));
        QVERIFY(tpIndex >= 0);
        typeFilter->setCurrentIndex(tpIndex);
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, 5).data().toInt(), 49);
        QVERIFY(QMetaObject::invokeMethod(view, "doubleClicked", Q_ARG(QModelIndex, model->index(0, 2))));
        auto *packet = surface.findChild<AppDialog *>("canPacketPreview");
        QVERIFY(packet);
        auto *bits = packet->findChild<QTableView *>("canPacketBits");
        QVERIFY(bits);
        QCOMPARE(bits->model()->rowCount(), 49);
        auto *fields = packet->findChild<QTableWidget *>();
        QVERIFY(fields && fields->findItems(vin->text(), Qt::MatchExactly).size() == 1);
        packet->close();

        const auto bmvFrames = peerTransfer(0x1500, QByteArray::fromHex("450146014701480149014A01"));
        link.bus->inject(bmvFrames);
        QCOMPARE(link.receivedCount(), quint64(brmFrames.size() + bmvFrames.size()));
        QTRY_COMPARE(model->rowCount(), 2);
        const QString spread = cells->accessibleDescription();
        QVERIFY2(spread.contains(QStringLiteral("最低 C1 3.250 V")), qPrintable(spread));
        QVERIFY2(spread.contains(QStringLiteral("最高 C6 3.300 V")), qPrintable(spread));
        QVERIFY2(spread.contains(QStringLiteral("50.0 mV")), qPrintable(spread));
        QTemporaryDir dir;
        const QString csvPath = dir.filePath("tp.csv");
        QVERIFY2(monitor->saveCsv(csvPath, &error), qPrintable(error));
        QFile csv(csvPath);
        QVERIFY(csv.open(QIODevice::ReadOnly));
        const auto report = csv.readAll();
        QVERIFY(report.contains("\"TP (7)\",\"49\""));
        QVERIFY(report.contains("\"TP (2)\",\"12\""));
        QVERIFY(report.contains("VIN=LSVAA4187N2123456"));

        auto fullBmv = QByteArray::fromHex("450146014701480149014A014B014C01").leftJustified(512, '\0');
        fullBmv.replace(510, 2, QByteArray::fromHex("1234"));
        link.bus->inject(peerTransfer(0x1500, fullBmv));
        QTRY_COMPARE(model->rowCount(), 3);
        QCOMPARE(model->index(2, 4).data().toString(), QStringLiteral("TP (74)"));
        QCOMPARE(model->index(2, 5).data().toInt(), 512);
        QVERIFY(model->index(2, 6).data().toString().endsWith(QChar(0x2026)));
        QVERIFY(cells->accessibleDescription().contains(QStringLiteral("最高 C8 3.320 V")));
        auto *displayMode = monitor->findChild<FluentQt::ComboBox *>("canDisplayMode");
        QVERIFY(displayMode);
        displayMode->setCurrentIndex(0);
        QCOMPARE(model->rowCount(), 2); // Two TP IDs; both BMV lengths share the same summary row.
        typeFilter->setCurrentIndex(0);
        const int summaryRows = model->rowCount();
        link.bus->inject({{0x1C0256F4, true, false, false, false, false, brm.left(8)}});
        QTRY_COMPARE(model->rowCount(), summaryRows + 1);
        int brmRows = 0;
        for (int row = 0; row < model->rowCount(); ++row)
            brmRows += model->index(row, 2).data().toString() == QStringLiteral("0x1C0256F4");
        QCOMPARE(brmRows, 2);
        link.close();
    }

    void canMultiFrameCardAndLoopbackTransmit()
    {
        CanvasItem card("CanConfigCard", {{"defaultAdapter", CanAdapter::Virtual}}, "can");
        PropertyEditor editor;
        editor.showItem(&card);
        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("多帧协议")));
        auto *gap = qobject_cast<QSpinBox *>(fieldFor(&editor, QStringLiteral("多帧包间隔(ms)")));
        QVERIFY(mode && gap && gap->isHidden());
        mode->setCurrentIndex(mode->findData(CanTransportMode::Gb27930));
        QCOMPARE(gap->value(), 10);
        QCOMPARE(card.propertyValue("canTpIntervalMs").toInt(), 10);
        QVERIFY(!gap->isHidden());
        mode->setCurrentIndex(mode->findData(CanTransportMode::J1939));
        QCOMPARE(gap->value(), 50);
        auto *pairs = fieldFor(&editor, QStringLiteral("ISO-TP 通道配对"));
        auto *role = fieldFor(&editor, QStringLiteral("ISO-TP 角色"));
        auto *padding = fieldFor(&editor, QStringLiteral("ISO-TP 填充字节"));
        QVERIFY(pairs && role && padding && pairs->isHidden() && role->isHidden() && padding->isHidden());
        mode->setCurrentIndex(mode->findData(CanTransportMode::IsoTp));
        QCOMPARE(gap->value(), 0);
        QVERIFY(!pairs->isHidden() && !role->isHidden() && !padding->isHidden());
        mode->setCurrentIndex(mode->findData(CanTransportMode::J1939));
        QCOMPARE(gap->value(), 50);
        gap->setValue(25);
        mode->setCurrentIndex(mode->findData(CanTransportMode::Gb27930));
        QCOMPARE(gap->value(), 25);

        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        settings.tpIntervalMs = 0;
        CanLink link;
        QString error;
        const QString dbc = QStringLiteral(FHMI_TEST_DATA_DIR "/can_j1939.dbc");
        CanCommand command;
        command.target = QStringLiteral("DM1");
        command.assignments = QStringLiteral("LampState=2");
        QVERIFY2(link.open(settings, dbc, {}, {}, &error), qPrintable(error));
        QVERIFY(!link.prepare(command, &error));
        QVERIFY(error.contains("J1939"));
        QVERIFY(!link.prepareRawFrame(CanFrame{0x18FECA00, true, false, false, false, false, QByteArray(9, '\0')}, &error));
        link.close();

        settings.transport = CanTransportMode::J1939;
        QVERIFY2(link.open(settings, dbc, {}, {}, &error), qPrintable(error));
        QList<CanFrame> tx, rx;
        connect(&link, &CanLink::canFrames, &link, [&](const auto &frames, bool sent) {
            (sent ? tx : rx).append(frames);
        });
        const auto prepared = link.prepare(command, &error);
        QVERIFY2(prepared && link.commit(*prepared, &error), qPrintable(error));
        QTRY_COMPARE(tx.size(), 6);
        QCOMPARE(rx.size(), tx.size());
        QCOMPARE(link.sentCount(), 5u);
        QCOMPARE(link.receivedCount(), 5u);
        QCOMPARE(tx.at(0).id, 0x1CECFF00u);
        QCOMPARE(tx.at(4).id, 0x1CEBFF00u);
        QCOMPARE(tx.at(4).data, QByteArray::fromHex("0400FFFFFFFFFFFF"));
        QCOMPARE(tx.last().tpPackets, 4);
        QVERIFY(tx.last().submissionId > 0);
        QCOMPARE(rx.last().tpPackets, 4);
        QCOMPARE(rx.last().id, 0x18FECA00u);
        QCOMPARE(rx.last().data, tx.last().data);
        QCOMPARE(link.signalSet()->decode(rx.last()).value("DM1.LampState").toInt(), 2);
    }

    // CanMonitor filter accepts hex ID prefixes/substrings (e.g. "18FF" -> 0x18FF50E5), ranges, and DBC/inline
    // message names (case-insensitive), while rejecting inverted ranges without dumping every row.
    void canMonitorFuzzyIdAndNameFilter()
    {
        RuntimeContext context;
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("CanMonitor", {}));
        auto *monitor = dynamic_cast<CanMonitorWidget *>(widget.get());
        QVERIFY(monitor);
        monitor->attach(&context);
        auto *view = monitor->findChild<QTableView *>("canMessages");
        auto *filter = monitor->findChild<FluentQt::LineEdit *>("canIdFilter");
        QVERIFY(view && filter);

        QTemporaryDir dir;
        const QString dbcPath = dir.filePath(QStringLiteral("motor.dbc"));
        QFile dbc(dbcPath);
        QVERIFY(dbc.open(QIODevice::WriteOnly));
        dbc.write("BO_ 2566869221 MotorStatus: 8 ECU\n SG_ Speed : 0|16@1+ (1,0) [0|65535] \"rpm\" Vector__XXX\n");
        dbc.close();

        CanLink link;
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        settings.channel = QStringLiteral("fuzzy-filter");
        QString error;
        QVERIFY2(link.open(settings, dbcPath, {}, {}, &error), qPrintable(error));

        CanFrame ext;
        ext.id = 0x18FF50E5;
        ext.extended = true;
        ext.data = QByteArray(8, char(0x11));
        ext.timestampMs = 1700000000001LL;
        CanFrame std102;
        std102.id = 0x102;
        std102.data = QByteArray(2, char(0x22));
        std102.timestampMs = 1700000000002LL;
        CanFrame std200;
        std200.id = 0x200;
        std200.data = QByteArray(2, char(0x33));
        std200.timestampMs = 1700000000003LL;
        emit context.hub()->canFrames(&link, {ext, std102, std200}, false);
        QTRY_COMPARE(view->model()->rowCount(), 3);

        filter->setText(QStringLiteral("18FF"));
        QCOMPARE(view->model()->rowCount(), 1);
        QCOMPARE(view->model()->index(0, 2).data().toString(), QStringLiteral("0x18FF50E5"));
        QVERIFY(filter->toolTip().isEmpty());

        filter->setText(QStringLiteral("50e5"));
        QCOMPARE(view->model()->rowCount(), 1);

        filter->setText(QStringLiteral("motor"));
        QCOMPARE(view->model()->rowCount(), 1);
        QCOMPARE(view->model()->index(0, 2).data().toString(), QStringLiteral("0x18FF50E5"));
        QVERIFY(filter->toolTip().isEmpty());

        filter->setText(QStringLiteral("100-1FF, motor"));
        QCOMPARE(view->model()->rowCount(), 2);

        filter->setText(QStringLiteral("1FF-100"));
        QCOMPARE(view->model()->rowCount(), 0);
        QVERIFY(!filter->toolTip().isEmpty());

        link.close();
    }

    // Regression checks for P0 fixes: visibleWindow unwrapping, strict widget expression errors,
    // and DesignScene parent+child nudge deduplication.
    void p0VisibleWindowExpressionAndSceneNudge()
    {
        // 1. visibleWindow unwraps a QGraphicsProxyWidget to the hosting QGraphicsView's top-level window.
        QWidget hostWindow;
        QGraphicsScene proxyScene;
        QGraphicsView view(&proxyScene, &hostWindow);
        auto *embedded = new QWidget;
        auto *child = new QWidget(embedded);
        proxyScene.addWidget(embedded);
        QCOMPARE(visibleWindow(child), &hostWindow);

        // 2. Direct binding with a broken conversion expression flags ConversionFailed instead of showing raw value.
        Project project;
        project.widgets = QJsonArray{
            QJsonObject{{"id", "disp"}, {"type", "NumericDisplay"},
                        {"properties", QJsonObject{{"decimals", 1}}},
                        {"binding", QJsonObject{{"parseMode", "键值匹配"}, {"key", "raw"},
                                                {"expression", "value / 0"}}}}};
        RuntimeSurface surface;
        surface.build(project);
        surface.context()->setActive(true);
        HmiWidget *disp = nullptr;
        for (HmiWidget *w : surface.widgets()) {
            if (w->property("fhmiWidgetId").toString() == QLatin1String("disp"))
                disp = w;
        }
        QVERIFY(disp);
        emit surface.context()->hub()->unitReceived({}, Message{{"raw", 4095}}, DataSource{});
        for (const QLabel *label : disp->findChildren<QLabel *>()) {
            QVERIFY(!label->text().contains(QStringLiteral("4095")));
        }
        auto *badge = disp->findChild<QWidget *>("bindingQualityBadge");
        QVERIFY(badge && !badge->isHidden());
        QVERIFY(badge->accessibleDescription().contains(QStringLiteral("value / 0")));

        // 3. Arrow-key nudge on selected parent+child moves the child once, not twice.
        DesignScene scene;
        CanvasItem *card = scene.createItem(QStringLiteral("CardContainer"), QPointF(40, 40));
        CanvasItem *btn = scene.createItem(QStringLiteral("PushButton"), QPointF(60, 60));
        QVERIFY(card && btn);
        QCOMPARE(btn->containerParent(), card);
        card->setSelected(true);
        btn->setSelected(true);
        const QPointF cardBefore = card->scenePos();
        const QPointF btnBefore = btn->scenePos();
        QKeyEvent rightKey(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
        QCoreApplication::sendEvent(&scene, &rightKey);
        QCOMPARE(card->scenePos(), cardBefore + QPointF(1, 0));
        QCOMPARE(btn->scenePos(), btnBefore + QPointF(1, 0));
    }

    // Batch 2 UX & visualization regressions: container reorder/tab-move/outline, PropertyEditor S7/Modbus
    // enhancements, binding error badge tooltip, PlayerWindow monitor button, and runtime pause/clear controls.
    void batch2OutlinePropertyAndRuntimeToolbars()
    {
        // 1. CanvasItem child reordering & cross-tab move
        DesignScene scene;
        CanvasItem *vbox = scene.createItem(QStringLiteral("VBoxLayout"), QPointF(20, 20));
        QVERIFY(vbox);
        vbox->setSize(QSizeF(300, 260));
        CanvasItem *b1 = scene.createItem(QStringLiteral("PushButton"), QPointF(40, 40));
        CanvasItem *b2 = scene.createItem(QStringLiteral("PushButton"), QPointF(40, 80));
        QCOMPARE(b1->containerParent(), vbox);
        QCOMPARE(b2->containerParent(), vbox);
        QCOMPARE(vbox->containerChildren().first(), b1);
        QVERIFY(vbox->moveChildBy(b2, -1));
        QCOMPARE(vbox->containerChildren().first(), b2);
        vbox->removeChild(b2);
        QVERIFY(!b2->containerParent());

        CanvasItem *tabs = scene.createItem(QStringLiteral("TabWidget"), QPointF(400, 20));
        QVERIFY(tabs);
        tabs->setSize(QSizeF(300, 220));
        CanvasItem *tChild = scene.createItem(QStringLiteral("Label"), QPointF(430, 80));
        QCOMPARE(tChild->containerParent(), tabs);
        QCOMPARE(tChild->tabIndex(), 0);
        QVERIFY(tabs->moveChildToTab(tChild, 1));
        QCOMPARE(tChild->tabIndex(), 1);
        QCOMPARE(tabs->editorPage(), 1);

        // 2. PropertyEditor Modbus FC dropdown, 32-bit span hint, and S7 address builder button
        const QDir root(QStringLiteral(FHMI_EXAMPLES_DIR));
        {
            DesignerPage page;
            QVERIFY(page.openProject(root.filePath(QStringLiteral("tutorials/10-PLC恒压供水.uidp"))));
            auto *pgScene = page.findChild<DesignScene *>();
            QVERIFY(pgScene);
            for (CanvasItem *item : pgScene->allItems()) {
                if (item->widgetId() == QLatin1String("pressure")) {
                    QCOMPARE(item->binding().value(QStringLiteral("parseMode")).toString(), ParseMode::DataPoint);
                    item->setSelected(true);
                }
            }
            Project directModbus;
            directModbus.widgets = QJsonArray{
                QJsonObject{{"id", "plc_link"}, {"type", "TcpConfigCard"}, {"geometry", QJsonObject{{"x", 20}, {"y", 20}, {"w", 300}, {"h", 140}}},
                            {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}}}},
                QJsonObject{{"id", "pressure"}, {"type", "NumericDisplay"}, {"geometry", QJsonObject{{"x", 20}, {"y", 180}, {"w", 160}, {"h", 80}}},
                            {"binding", QJsonObject{{"parseMode", "Modbus"}, {"sourceCardId", "plc_link"}, {"mbSlaveFilter", 1},
                                                    {"mbArea", "保持寄存器"}, {"mbRegIndex", 100}, {"mbDataType", "float32"}}}}};
            QTemporaryDir dir;
            const QString modbusPath = dir.filePath(QStringLiteral("direct_modbus.uidp"));
            QString err;
            QVERIFY2(directModbus.save(modbusPath, &err), qPrintable(err));
            QVERIFY(page.openProject(modbusPath));
            pgScene = page.findChild<DesignScene *>();
            QVERIFY(pgScene);
            for (CanvasItem *item : pgScene->allItems()) {
                if (item->widgetId() == QLatin1String("pressure"))
                    item->setSelected(true);
            }
            auto *fcBox = page.findChild<FluentQt::ComboBox *>(QStringLiteral("bindingMbFcFilter"));
            auto *span = page.findChild<QLabel *>(QStringLiteral("modbusRegisterSpanHint"));
            QVERIFY(fcBox);
            QVERIFY(span && !span->isHidden());
            QVERIFY(span->text().contains(QStringLiteral("100")));
            QVERIFY(span->text().contains(QStringLiteral("101")));
        }
        {
            DesignerPage page;
            QVERIFY(page.openProject(root.filePath(QStringLiteral("s7-demo.uidp"))));
            auto *pgScene = page.findChild<DesignScene *>();
            QVERIFY(pgScene);
            for (CanvasItem *item : pgScene->allItems()) {
                if (item->widgetId() == QLatin1String("temperature")) {
                    QCOMPARE(item->binding().value(QStringLiteral("parseMode")).toString(), ParseMode::DataPoint);
                    item->setSelected(true);
                }
            }
            Project directS7;
            directS7.widgets = QJsonArray{
                QJsonObject{{"id", "s7Local"}, {"type", "S7ConfigCard"}, {"geometry", QJsonObject{{"x", 20}, {"y", 20}, {"w", 300}, {"h", 140}}}},
                QJsonObject{{"id", "temperature"}, {"type", "GaugeMeter"}, {"geometry", QJsonObject{{"x", 20}, {"y", 180}, {"w", 160}, {"h", 160}}},
                            {"binding", QJsonObject{{"parseMode", "S7"}, {"sourceCardId", "s7Local"},
                                                    {"s7", QJsonObject{{"address", "DB1.DBD4"}, {"dataType", "REAL"}, {"period", 0}}}}}}};
            QTemporaryDir dir;
            const QString s7Path = dir.filePath(QStringLiteral("direct_s7.uidp"));
            QString err;
            QVERIFY2(directS7.save(s7Path, &err), qPrintable(err));
            QVERIFY(page.openProject(s7Path));
            pgScene = page.findChild<DesignScene *>();
            QVERIFY(pgScene);
            for (CanvasItem *item : pgScene->allItems()) {
                if (item->widgetId() == QLatin1String("temperature"))
                    item->setSelected(true);
            }
            QVERIFY(page.findChild<QToolButton *>(QStringLiteral("s7AddressBuilderButton")));
        }

        // 3. PlayerWindow places Project Data Monitor and Periodic Tasks buttons in its title bar (never outside canvas)
        {
            Project alarmProj;
            QString err;
            QVERIFY2(Project::load(root.filePath(QStringLiteral("tutorials/14-工程数据与报警.uidp")), &alarmProj, &err),
                     qPrintable(err));
            PlayerWindow player(alarmProj, nullptr, false);
            QVERIFY(player.titleBar()->findChild<QPushButton *>(QStringLiteral("playerDataMonitorButton")));
            QVERIFY(player.titleBar()->findChild<QPushButton *>(QStringLiteral("openPeriodicTasks")));
        }

        // 4. Binding error badge exposes tooltip and runtime data widgets support pause/clear
        Project rtProj;
        rtProj.widgets = QJsonArray{
            QJsonObject{{"id", "disp"}, {"type", "NumericDisplay"},
                        {"binding", QJsonObject{{"parseMode", "键值匹配"}, {"key", "v"}, {"expression", "value / 0"}}}},
            QJsonObject{{"id", "log"}, {"type", "LogBox"}},
            QJsonObject{{"id", "tbl"}, {"type", "DataTable"}},
            QJsonObject{{"id", "chart"}, {"type", "RealtimeChart"},
                        {"properties", QJsonObject{{"curveCount", 1}, {"_curve_0_key", "v"}}}}};
        RuntimeSurface surface;
        surface.build(rtProj);
        surface.context()->setActive(true);
        const auto byId = [&](const char *id) -> HmiWidget * {
            for (HmiWidget *w : surface.widgets())
                if (w->property("fhmiWidgetId").toString() == QLatin1String(id))
                    return w;
            return nullptr;
        };
        HmiWidget *disp = byId("disp");
        HmiWidget *logW = byId("log");
        HmiWidget *tblW = byId("tbl");
        HmiWidget *chartW = byId("chart");
        QVERIFY(disp && logW && tblW && chartW);
        emit surface.context()->hub()->unitReceived({}, Message{{"v", 42}}, DataSource{});
        auto *badge = disp->findChild<QWidget *>(QStringLiteral("bindingQualityBadge"));
        QVERIFY(badge && !badge->isHidden());
        QVERIFY(badge->toolTip().contains(QStringLiteral("value / 0")));
        QVERIFY(!badge->testAttribute(Qt::WA_TransparentForMouseEvents));

        auto *logPause = logW->findChild<QToolButton *>(QStringLiteral("logPause"));
        auto *logClear = logW->findChild<QToolButton *>(QStringLiteral("logClear"));
        auto *logEdit = logW->findChild<QPlainTextEdit *>();
        QVERIFY(logPause && logClear && logEdit);
        logPause->setChecked(true);
        const QString beforePaused = logEdit->toPlainText();
        static_cast<LogBoxWidget *>(logW)->appendLog(QStringLiteral("ignored-while-paused"));
        QCOMPARE(logEdit->toPlainText(), beforePaused);
        logPause->setChecked(false);
        static_cast<LogBoxWidget *>(logW)->appendLog(QStringLiteral("visible-after-resume"));
        QTRY_VERIFY(logEdit->toPlainText().contains(QStringLiteral("visible-after-resume")));
        logClear->click();
        QVERIFY(logEdit->toPlainText().isEmpty());

        auto *tblPause = tblW->findChild<QToolButton *>(QStringLiteral("tablePause"));
        auto *tblClear = tblW->findChild<QToolButton *>(QStringLiteral("tableClear"));
        auto *chartPause = chartW->findChild<QToolButton *>(QStringLiteral("chartPause"));
        auto *chartClear = chartW->findChild<QToolButton *>(QStringLiteral("chartClear"));
        QVERIFY(tblPause && tblClear && chartPause && chartClear);
    }

    void batch3ExportAndCommRobustness()
    {
        // 1. ExportService upfront asset validation and safe overwrite
        if (!ExportService::runtimePath().isEmpty()) {
            QTemporaryDir outDir;
            QVERIFY(outDir.isValid());
            Project broken;
            broken.appName = QStringLiteral("BrokenAssetApp");
            broken.widgets.append(QJsonObject{
                {"id", "img1"}, {"type", "ImageDisplay"}, {"properties", QJsonObject{{"imagePath", "missing.png"}}}});
            QString error;
            QVERIFY(ExportService::exportApplication(broken, outDir.path(), &error).isEmpty());
            QVERIFY(error.contains(QStringLiteral("missing.png")));
            QVERIFY(!QFileInfo::exists(ExportService::targetPath(broken, outDir.path())));
            QVERIFY(!QFileInfo::exists(ExportService::targetPath(broken, outDir.path()) + QStringLiteral(".partial")));

            Project valid;
            valid.appName = QStringLiteral("OverwriteApp");
            error.clear();
            const QString first = ExportService::exportApplication(valid, outDir.path(), &error);
            QVERIFY2(!first.isEmpty(), qPrintable(error));
            QVERIFY(ExportService::exportApplication(valid, outDir.path(), &error, false).isEmpty());
            const QString second = ExportService::exportApplication(valid, outDir.path(), &error, true);
            QVERIFY2(!second.isEmpty(), qPrintable(error));
            QCOMPARE(second, first);
            QVERIFY(!QFileInfo::exists(first + QStringLiteral(".old")));
        }

        // 2. TcpServerLink rejects invalid listen address instead of silently binding to Any
        {
            TcpServerLink server;
            QString error;
            QVERIFY(!server.listen(QStringLiteral("not-an-ip-address"), 0, &error));
            QVERIFY(!error.isEmpty());
            QVERIFY(!server.isConnected());
        }

        // 3. DesignerPage remembers opened project in recent list and last directory
        {
            const QDir root(QStringLiteral(FHMI_EXAMPLES_DIR));
            const QString demoPath = QDir::cleanPath(QFileInfo(root.filePath(QStringLiteral("demo.uidp"))).absoluteFilePath());
            DesignerPage page;
            QVERIFY(page.openProject(demoPath));
            const QStringList recent = QSettings().value(QStringLiteral("studio/recentProjects")).toStringList();
            QVERIFY(!recent.isEmpty());
            QCOMPARE(recent.first(), demoPath);
        }
    }

    void canMonitorWheelScrollsImmediately_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<int>("rows");
        QTest::newRow("summary-256") << "按 ID 汇总" << 256;
        QTest::newRow("log-257") << "滚动日志" << 257;
    }

    void canMonitorWheelScrollsImmediately()
    {
        QFETCH(QString, mode);
        QFETCH(int, rows);
        RuntimeContext context;
        std::unique_ptr<HmiWidget> monitor(createHmiWidget("CanMonitor", {{"displayMode", mode}, {"autoScroll", false}}));
        monitor->resize(980, 360);
        monitor->attach(&context);
        monitor->show();
        auto *view = monitor->findChild<QTableView *>("canMessages");
        QVERIFY(view);
        QList<CanFrame> frames;
        CanFrame frame;
        frame.fd = true;
        frame.data = QByteArray(32, 'A');
        for (int i = 0; i < rows; ++i) {
            frame.id = quint32(0x100 + i);
            frames.append(frame);
        }
        emit context.hub()->canFrames(nullptr, frames, false);
        QTRY_COMPARE(view->model()->rowCount(), rows);
        const int baseHeight = view->verticalHeader()->defaultSectionSize();
        QTRY_VERIFY(view->rowHeight(0) > baseHeight);
        auto *viewport = view->viewport();
        const int bottom = view->rowAt(viewport->height() - 1);
        QVERIFY(bottom >= 0 && bottom + 12 < rows);
        QVERIFY(view->rowHeight(bottom + 12) > baseHeight);
        if (rows <= 256)
            QVERIFY(view->rowHeight(rows - 1) > baseHeight);
        else
            QCOMPARE(view->rowHeight(rows - 1), baseHeight);

        const QPoint pos = viewport->rect().center();
        auto wheel = [&](QPoint pixels, QPoint angle) {
            QWheelEvent event(pos, viewport->mapToGlobal(pos), pixels, angle, Qt::NoButton, Qt::NoModifier,
                              Qt::NoScrollPhase, false);
            QApplication::sendEvent(viewport, &event);
            return event.isAccepted();
        };
        auto *scroll = view->verticalScrollBar();
        QCOMPARE(scroll->value(), 0);
        QVERIFY(wheel({}, QPoint(0, -120)));
        const int afterNotch = scroll->value();
        QVERIFY(afterNotch > 0 && afterNotch <= viewport->height() / 2);
        QTest::qWait(150);
        QCOMPARE(scroll->value(), afterNotch);
        QVERIFY(wheel(QPoint(0, 7), QPoint(0, -120)));
        QCOMPARE(scroll->value(), afterNotch - 7);
        const int beforePartialNotches = scroll->value();
        for (int i = 0; i < 8; ++i)
            QVERIFY(wheel({}, QPoint(0, -15)));
        QCOMPARE(scroll->value() - beforePartialNotches, afterNotch);
    }

    void horizontalWheelScrollAndCanDemoRouting()
    {
        // 1. CanMonitorWidget supports Shift+wheel and Ctrl+wheel horizontal scrolling
        Project proj;
        proj.widgets = QJsonArray{QJsonObject{
            {"id", "mon"}, {"type", "CanMonitor"}, {"geometry", QJsonObject{{"x", 0}, {"y", 0}, {"w", 320}, {"h", 220}}}}};
        RuntimeSurface surface;
        surface.build(proj);
        surface.resize(400, 300);
        surface.show();
        QApplication::processEvents();
        auto *view = surface.findChild<QTableView *>(QStringLiteral("canMessages"));
        QVERIFY(view);
        QScrollBar *hbar = view->horizontalScrollBar();
        QVERIFY(hbar);
        QVERIFY(hbar->maximum() > 0);
        QCOMPARE(hbar->value(), 0);

        const QPointF pos(40, 40);
        QWheelEvent ctrlDown(pos, view->viewport()->mapToGlobal(pos), QPoint(), QPoint(0, -120), Qt::NoButton,
                             Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view->viewport(), &ctrlDown);
        QVERIFY(ctrlDown.isAccepted());
        const int afterCtrl = hbar->value();
        QVERIFY(afterCtrl > 0);

        QWheelEvent shiftDown(pos, view->viewport()->mapToGlobal(pos), QPoint(), QPoint(0, -120), Qt::NoButton,
                              Qt::ShiftModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view->viewport(), &shiftDown);
        QVERIFY(shiftDown.isAccepted());
        QVERIFY(hbar->value() > afterCtrl);

        QWheelEvent shiftUp(pos, view->viewport()->mapToGlobal(pos), QPoint(), QPoint(0, 240), Qt::NoButton,
                            Qt::ShiftModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view->viewport(), &shiftUp);
        QVERIFY(shiftUp.isAccepted());
        QVERIFY(hbar->value() < afterCtrl);

        // 2. 12-CAN收发测试.uidp routes TX to can1 and RX displays to can2 (avoiding Ambiguous source)
        Project canDemo;
        QString err;
        const QDir root(QStringLiteral(FHMI_EXAMPLES_DIR));
        QVERIFY2(Project::load(root.filePath(QStringLiteral("tutorials/12-CAN收发测试.uidp")), &canDemo, &err),
                 qPrintable(err));
        int txCount = 0;
        int rxWidgetCount = 0;
        for (const QJsonValue &v : canDemo.widgets) {
            const QJsonObject w = v.toObject();
            const QJsonObject props = w.value(QStringLiteral("properties")).toObject();
            if (props.contains(QStringLiteral("commandTargetId"))) {
                QCOMPARE(props.value(QStringLiteral("commandTargetId")).toString(), QStringLiteral("can1"));
                ++txCount;
            }
            const QJsonObject binding = w.value(QStringLiteral("binding")).toObject();
            if (!binding.isEmpty()) {
                QCOMPARE(binding.value(QStringLiteral("parseMode")).toString(), ParseMode::DataPoint);
                ++rxWidgetCount;
            }
        }
        int rxPointCount = 0;
        for (const QJsonValue &v : canDemo.logic.value(QStringLiteral("points")).toArray()) {
            const QJsonObject binding = v.toObject().value(QStringLiteral("binding")).toObject();
            if (binding.value(QStringLiteral("sourceCardId")).toString() == QLatin1String("can2"))
                ++rxPointCount;
        }
        QVERIFY(txCount >= 5);
        QVERIFY(rxWidgetCount >= 5);
        QVERIFY(rxPointCount >= 5);
    }

    void tutorial11SlaveSliderWritesThroughDataPoint()
    {
        Project project;
        QString error;
        QVERIFY2(Project::load(QStringLiteral(FHMI_EXAMPLES_DIR "/tutorials/11-温控仪模拟器.uidp"), &project, &error),
                 qPrintable(error));
        RuntimeSurface surface;
        surface.build(project);
        QCOMPARE(surface.context()->hub()->modbusSlaves().size(), 1);
        ModbusSlave *slave = surface.context()->hub()->modbusSlaves().first();
        QApplication::processEvents();

        auto *tempRawWidget = surface.context()->registeredWidget(QStringLiteral("tempRaw"));
        QVERIFY(tempRawWidget);
        auto *slider = tempRawWidget->findChild<QSlider *>();
        QVERIFY(slider);
        slider->setValue(368);
        QApplication::processEvents();

        QCOMPARE(slave->store().value(QStringLiteral("hr"), 0), quint16(368));
        QCOMPARE(surface.context()->projectData()->values().value(QStringLiteral("实测温度原值")).toInt(), 368);
        QVERIFY(qAbs(surface.context()->projectData()->values().value(QStringLiteral("实测温度")).toDouble() - 36.8) < 1e-6);
    }

    void tcpGroupedCardConnectsAndRoutesEachDevice()
    {
        QTcpServer first, second, late, replacement;
        for (auto *server : {&first, &second, &late, &replacement})
            QVERIFY(server->listen(QHostAddress::LocalHost, 0));
        const auto latePort = late.serverPort();
        late.close();

        const auto target = [](const char *name, quint16 port) {
            return QJsonObject{{"name", name}, {"host", "127.0.0.1"}, {"port", port}};
        };
        const auto endpoint = [](quint16 port) { return networkEndpoint(QStringLiteral("127.0.0.1"), port); };
        const auto point = [&endpoint](const char *name, quint16 port) {
            return QJsonObject{{"name", name}, {"binding", QJsonObject{
                {"parseMode", "Modbus"}, {"sourceCardId", "plcs"}, {"sourceEndpoint", endpoint(port)}, {"mbRegIndex", 100}}}};
        };
        const QJsonArray targets{target("A", first.serverPort()), target("B", second.serverPort()), target("C", latePort)};
        Project draft;
        draft.widgets = {tcpCard("plcs", 0, {{"tcpTargets", targets}, {"defaultParser", "modbus_tcp"},
                                              {"modbusSlave", 7}, {"modbusPeriod", 20000}, {"modbusTimeout", 5000}})};
        draft.logic = {{"points", QJsonArray{point("firstRead", first.serverPort()), point("secondRead", second.serverPort())}}};
        Project project;
        QString error;
        QVERIFY2(Project::fromJson(draft.toJson(), &project, &error), qPrintable(error));

        PlayerWindow player(project);
        player.resize(1140, 820);
        player.show();
        auto *surface = player.surface();
        auto *context = surface->context();
        QCOMPARE(surface->widgets().size(), 1);
        auto *card = surface->widgets().first();
        QVERIFY(labelShown(card, QStringLiteral("已连接 0/3")));
        auto *entry = buttonFor(card, QStringLiteral("连接管理…"));
        QVERIFY(entry && entry->isVisible());

        const auto open = [&] {
            entry->click();
            return QPointer(player.findChild<AppDialog *>(QStringLiteral("tcpConnectionsDialog")));
        };
        auto dialog = open();
        QVERIFY(dialog);
        const auto button = [&dialog](const char *name) { return dialog->findChild<QPushButton *>(QLatin1String(name)); };
        auto *connectSelected = button("tcpConnectSelected");
        QVERIFY(connectSelected && connectSelected->isEnabled());
        dialog->yesButton()->click();
        QVERIFY(!connectSelected->isEnabled());
        connectSelected->click();
        QTRY_VERIFY(!dialog);
        QVERIFY(!first.hasPendingConnections());

        dialog = open();
        QVERIFY(dialog);
        auto *table = dialog->findChild<QTableWidget *>(QStringLiteral("tcpConnectionRows"));
        QVERIFY(table && table->rowCount() == 3);
        QCOMPARE(table->item(1, 1)->text(), endpoint(second.serverPort()));
        auto *edit = button("tcpEditAddresses");
        QVERIFY(edit && edit->isEnabled());
        const auto openEditor = [&] {
            edit->click();
            return QPointer(player.findChild<AppDialog *>(QStringLiteral("tcpEditAddressesDialog")));
        };
        table->selectionModel()->select(table->model()->index(1, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        auto editor = openEditor();
        QVERIFY(editor);
        auto *lines = editor->findChild<QPlainTextEdit *>(QStringLiteral("tcpEditAddressLines"));
        QVERIFY(lines);
        lines->setPlainText(QStringLiteral("localhost\ninvalid address"));
        editor->yesButton()->click();
        QVERIFY(editor->isVisible());
        QCOMPARE(table->item(0, 1)->text(), endpoint(first.serverPort()));
        lines->setPlainText(QStringLiteral("localhost\n127.0.0.1\n"));
        editor->yesButton()->click();
        QTRY_VERIFY(!editor);
        QCOMPARE(table->item(0, 1)->text(), networkEndpoint(QStringLiteral("localhost"), first.serverPort()));
        QCOMPARE(table->item(1, 1)->text(), endpoint(second.serverPort()));
        table->setCurrentCell(0, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        button("tcpConnectSelected")->click();
        QTRY_VERIFY(first.hasPendingConnections());
        TcpDevice a(first.nextPendingConnection());
        QVERIFY(a.socket && !second.hasPendingConnections());
        QTRY_VERIFY(labelShown(card, QStringLiteral("已连接 1/3")));
        QVERIFY(!edit->isEnabled());

        const auto send = [context](const QString &destination) {
            return context->send(CommandEncoder::encode({{"commandTargetId", "plcs"}, {"commandEndpoint", destination},
                                                         {"commandNewline", "\\n"}}, QStringLiteral("mock")));
        };
        // A failed or not-yet-connected target must never redirect a send to the sole online device.
        QVERIFY(!send(endpoint(second.serverPort())));
        QVERIFY(!send({}));

        button("tcpConnectAll")->click();
        QTRY_VERIFY(second.hasPendingConnections());
        TcpDevice b(second.nextPendingConnection());
        QTRY_COMPARE(table->item(2, 2)->text(), QStringLiteral("连接失败"));
        QVERIFY(!table->item(2, 3)->text().isEmpty());
        QVERIFY(labelShown(card, QStringLiteral("已连接 2/3")));
        QTRY_COMPARE(a.requests().size(), 1);
        QTRY_COMPARE(b.requests().size(), 1);
        QCOMPARE(a.requests().first().mid(6), QByteArray::fromHex("070300640001"));
        QCOMPARE(b.requests().first().mid(6), QByteArray::fromHex("070300640001"));
        a.socket->write(plcReply(a.requests().first(), {{100, 17}}));
        b.socket->write(plcReply(b.requests().first(), {{100, 38}}));
        QTRY_COMPARE(context->projectData()->values().value("firstRead").toInt(), 17);
        QTRY_COMPARE(context->projectData()->values().value("secondRead").toInt(), 38);
        QCOMPARE(context->projectData()->sample("secondRead").source.endpoint, endpoint(second.serverPort()));

        QVERIFY(late.listen(QHostAddress::LocalHost, latePort));
        button("tcpConnectAll")->click();
        QTRY_VERIFY(late.hasPendingConnections());
        QTRY_VERIFY(labelShown(card, QStringLiteral("已连接 3/3")));
        QVERIFY(!first.hasPendingConnections() && !second.hasPendingConnections());

        table->setCurrentCell(0, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        button("tcpDisconnectSelected")->click();
        QVERIFY(labelShown(card, QStringLiteral("已连接 2/3")));
        QVERIFY(!send(endpoint(first.serverPort())));
        QVERIFY(send(endpoint(second.serverPort())));
        QTRY_COMPARE(b.socket->bytesAvailable(), qint64(5));
        QCOMPARE(b.socket->readAll(), QByteArray("mock\n"));

        editor = openEditor();
        QVERIFY(editor);
        auto *host = editor->findChild<QLineEdit *>(QStringLiteral("tcpEditAddress"));
        auto *port = editor->findChild<QSpinBox *>(QStringLiteral("tcpEditPort"));
        QVERIFY(host && port);
        QCOMPARE(host->text(), QStringLiteral("localhost"));
        host->setText(QStringLiteral("127.0.0.1"));
        port->setValue(second.serverPort());
        editor->yesButton()->click();
        QVERIFY(editor->isVisible());
        port->setValue(replacement.serverPort());
        editor->yesButton()->click();
        QTRY_VERIFY(!editor);
        QCOMPARE(table->item(0, 1)->text(), endpoint(replacement.serverPort()));
        button("tcpConnectSelected")->click();
        QTRY_VERIFY(replacement.hasPendingConnections());
        TcpDevice moved(replacement.nextPendingConnection());
        QTRY_COMPARE(moved.requests().size(), 1);
        moved.socket->write(plcReply(moved.requests().first(), {{100, 59}}));
        QTRY_COMPARE(context->projectData()->values().value("firstRead").toInt(), 59);
        QCOMPARE(context->projectData()->sample("firstRead").source.endpoint, endpoint(first.serverPort()));
        QVERIFY(send(endpoint(first.serverPort())));
        QTRY_COMPARE(moved.socket->bytesAvailable(), qint64(5));
        QCOMPARE(moved.socket->readAll(), QByteArray("mock\n"));
        QCOMPARE(b.socket->bytesAvailable(), qint64(0));

        button("tcpDisconnectSelected")->click();
        editor = openEditor();
        QVERIFY(editor);
        card->hide();
        QTRY_VERIFY(!dialog && !editor);
        QCOMPARE(context->hub()->connectedLinks().size(), 2);
        surface->build(project);
        QVERIFY(context->hub()->connectedLinks().isEmpty());
        entry = buttonFor(surface->widgets().first(), QStringLiteral("连接管理…"));
        QVERIFY(entry);
        dialog = open();
        QVERIFY(dialog);
        table = dialog->findChild<QTableWidget *>(QStringLiteral("tcpConnectionRows"));
        QCOMPARE(table->item(0, 1)->text(), endpoint(first.serverPort()));
    }

    void tcpBatchTargetsSaveWithFluentDialogButtons()
    {
        Project draft;
        draft.widgets = {tcpCard("plcs", 0, {{"defaultPort", 502}})};
        DesignScene scene;
        QString error;
        QVERIFY2(scene.loadWidgets(draft.widgets, &error), qPrintable(error));
        auto *item = scene.findItem(QStringLiteral("plcs"));
        QVERIFY(item);
        PropertyEditor editor;
        editor.setProject(&draft);
        editor.setScene(&scene);
        editor.showItem(item);
        editor.resize(840, 730);
        editor.show();

        auto *edit = qobject_cast<QPushButton *>(fieldFor(&editor, QStringLiteral("目标设备")));
        QVERIFY(edit && !edit->isHidden());
        edit->click();
        QPointer list = editor.findChild<AppDialog *>();
        QVERIFY(list);
        auto *table = list->findChild<QTableWidget *>(QStringLiteral("tcpTargetsRows"));
        auto *paste = list->findChild<QPushButton *>(QStringLiteral("tcpBatchEndpoints"));
        QVERIFY(table && paste);
        paste->click();
        QPointer batch = editor.findChild<AppDialog *>(QStringLiteral("tcpBatchEndpointDialog"));
        QVERIFY(batch);
        QVERIFY(dynamic_cast<FluentQt::PrimaryPushButton *>(batch->yesButton()));
        QCOMPARE(batch->cancelButton()->objectName(), QStringLiteral("cancelButton"));
        QVERIFY(QTest::qWaitFor([&] { return batch->yesButton()->geometry().height() > 0; }));
        QCOMPARE(batch->yesButton()->geometry().top(), batch->cancelButton()->geometry().top());
        QCOMPARE(batch->yesButton()->height(), batch->cancelButton()->height());
        QVERIFY(qAbs(batch->yesButton()->width() - batch->cancelButton()->width()) <= 1);

        auto *addresses = batch->findChild<QPlainTextEdit *>(QStringLiteral("tcpBatchAddresses"));
        auto *port = batch->findChild<QSpinBox *>(QStringLiteral("tcpBatchPort"));
        QVERIFY(addresses && port);
        QCOMPARE(port->value(), 502);
        addresses->setPlainText(QStringLiteral("localhost\nLOCALHOST"));
        batch->yesButton()->click();
        QVERIFY(batch && batch->isVisible());
        QCOMPARE(table->rowCount(), 0); // Duplicate addresses leave the table intact.
        addresses->setPlainText(QStringLiteral("localhost\ninvalid address"));
        batch->yesButton()->click();
        QCOMPARE(table->rowCount(), 0);
        addresses->setPlainText(QStringLiteral("localhost\n::1\n"));
        batch->yesButton()->click();
        QTRY_VERIFY(!batch);
        QCOMPARE(table->rowCount(), 2);
        QCOMPARE(table->item(1, 2)->text(), QStringLiteral("502"));
        QVERIFY(item->propertyValue(QStringLiteral("tcpTargets")).toArray().isEmpty());
        list->yesButton()->click();
        QTRY_VERIFY(!list);

        draft.widgets = scene.widgetsJson();
        Project opened;
        QVERIFY2(Project::fromJson(draft.toJson(), &opened, &error), qPrintable(error));
        const auto stored = opened.widgets.first().toObject().value(QStringLiteral("properties")).toObject();
        const auto targets = stored.value(QStringLiteral("tcpTargets")).toArray();
        QCOMPARE(targets.size(), 2);
        QCOMPARE(targets.at(0).toObject().value(QStringLiteral("host")).toString(), QStringLiteral("localhost"));
        QCOMPARE(targets.at(1).toObject().value(QStringLiteral("port")).toInt(), 502);

        auto *mode = qobject_cast<FluentQt::ComboBox *>(fieldFor(&editor, QStringLiteral("默认模式")));
        QVERIFY(mode);
        selectValue(mode, QStringLiteral("服务端"));
        QVERIFY(edit->isHidden());
    }

    void projectPointDecimalsAreInheritedByAutomaticNumericDisplays()
    {
        Project project;
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "Pressure"}, {"initialValue", 12.3},
                                                           {"decimals", 2}}}}};
        const QJsonObject binding{{"parseMode", ParseMode::DataPoint}, {"key", "Pressure"}};
        project.widgets = {
            QJsonObject{{"type", "NumericDisplay"}, {"id", "automatic"}, {"binding", binding}},
            QJsonObject{{"type", "NumericDisplay"}, {"id", "override"}, {"binding", binding},
                        {"properties", QJsonObject{{"decimals", "3"}}}},
        };
        RuntimeSurface surface;
        surface.build(project);
        const auto widgets = surface.widgets();
        const auto *automatic = widgets.at(0)->findChild<QLabel *>("numericDisplayValue");
        const auto *override = widgets.at(1)->findChild<QLabel *>("numericDisplayValue");
        QVERIFY(automatic && override);
        auto *data = surface.context()->projectData();
        QVERIFY(data->setParameter("Pressure", "12.3"));
        QCOMPARE(automatic->text(), QStringLiteral("12.30"));
        QCOMPARE(override->text(), QStringLiteral("12.300"));
        QVERIFY(data->setParameter("Pressure", "12.3456"));
        QCOMPARE(automatic->text(), QStringLiteral("12.35"));
        QCOMPARE(override->text(), QStringLiteral("12.346"));
        QCOMPARE(data->evaluateExpression("T['Pressure']").toDouble(), 12.3456);
    }

    void projectDataMonitorStandaloneAndThrottled()
    {
        Project proj;
        QString err;
        const QDir root(QStringLiteral(FHMI_EXAMPLES_DIR));
        QVERIFY2(Project::load(root.filePath(QStringLiteral("tutorials/14-工程数据与报警.uidp")), &proj, &err),
                 qPrintable(err));
        auto points = proj.logic.value("points").toArray();
        auto soc = points.at(2).toObject();
        soc.insert("group", "BMS电芯");
        soc.insert("unit", "mAh");
        soc.insert("decimals", 2);
        points[2] = soc;
        points.append(QJsonObject{{"name", "limit"}, {"initialValue", 80}, {"group", "Settings"}});
        proj.logic.insert("points", points);
        PlayerWindow player(proj, nullptr, true);
        player.show();
        QApplication::processEvents();

        auto *btn = player.titleBar()->findChild<QPushButton *>(QStringLiteral("playerDataMonitorButton"));
        QVERIFY(btn);
        btn->click();
        QApplication::processEvents();

        const auto findMonitor = []() -> QWidget * {
            for (QWidget *w : QApplication::topLevelWidgets()) {
                if (w->objectName() == QLatin1String("projectDataMonitor") && w->isVisible())
                    return w;
            }
            return nullptr;
        };
        QPointer<QWidget> first = findMonitor();
        QVERIFY(first);
        QVERIFY(first->isWindow());
        QVERIFY(first->parentWidget() == nullptr); // decoupled from PlayerWindow's QGraphicsView

        // Second click reuses the existing monitor window instead of stacking duplicates.
        btn->click();
        QApplication::processEvents();
        int count = 0;
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == QLatin1String("projectDataMonitor") && w->isVisible())
                ++count;
        }
        QCOMPARE(count, 1);
        QCOMPARE(findMonitor(), first.data());

        auto *table = first->findChild<QTableWidget *>("projectDataReadings");
        auto *group = first->findChild<FluentQt::ComboBox *>("projectDataGroupFilter");
        auto *search = first->findChild<QLineEdit *>("projectDataSearchEdit");
        auto *edit = first->findChild<QPushButton *>("projectDataEditParameter");
        QVERIFY(table && group && search && edit);
        QCOMPARE(table->columnCount(), 7);
        QCOMPARE(table->item(2, 6)->text(), QStringLiteral("BMS电芯"));
        QCOMPARE(group->count(), 4);
        QCOMPARE(group->itemText(1), QStringLiteral("未分类"));
        table->setCurrentCell(4, 0);
        QVERIFY(edit->isEnabled());
        group->setCurrentIndex(group->findData("BMS电芯"));
        QVERIFY(table->isRowHidden(4) && !edit->isEnabled());
        QVERIFY(!table->isRowHidden(2) && table->isRowHidden(0));
        for (const auto &needle : {"bms", "电量", "plc_a", "MAH"}) {
            search->setText(QString::fromUtf8(needle));
            QVERIFY(!table->isRowHidden(2));
        }
        search->setText("unmatched");
        QVERIFY(table->isRowHidden(2));

        QSignalSpy changes(table, &QTableWidget::cellChanged);
        // Rapid updates are coalesced and shown after the 150ms flush interval.
        auto *data = player.surface()->context()->projectData();
        for (int i = 1; i <= 50; ++i) {
            data->setSample(QStringLiteral("电量"), i, {}, DataQuality::Current, QDateTime::currentDateTimeUtc());
            data->evaluate();
        }
        QVERIFY(table->item(2, 1)->text() != QStringLiteral("50.00"));
        QTRY_COMPARE_WITH_TIMEOUT(table->item(2, 1)->text(), QStringLiteral("50.00"), 1000);
        QCOMPARE(table->item(4, 1)->text(), QStringLiteral("80"));

        QCOMPARE(std::count_if(changes.cbegin(), changes.cend(), [](const auto &args) {
            return args.at(0).toInt() == 2 && args.at(1).toInt() == 1;
        }), 1);
        QVERIFY(table->isRowHidden(2));
        search->clear();
        QVERIFY(!table->isRowHidden(2));
        group->setCurrentIndex(1);
        QVERIFY(table->isRowHidden(2) && !table->isRowHidden(0));
        group->setCurrentIndex(0);
        QVERIFY(!table->isRowHidden(4));

        // Closing PlayerWindow automatically closes the monitor window.
        player.close();
        QApplication::processEvents();
        QVERIFY(!first || !first->isVisible());
    }

    void aiEditsOneLedEffect()
    {
        Project original;
        original.enumTables = {{"Pump", "0=Stopped\n2=Warning\n3=Fault"}};
        const QJsonObject props{{"stateMode", "多状态"}, {"enumTable", "Pump"},
                                {"ledEffects", QJsonObject{{"0", "off"}, {"2.0", "slow"}, {"3", "fast"}}}};
        original.widgets = {QJsonObject{{"id", "lamp"}, {"type", "LEDIndicator"}, {"properties", props}}};
        const QJsonObject edit{{"id", "lamp"}, {"properties", QJsonObject{{"ledEffects", QJsonObject{{"2", "steady"}}}}}};
        Project result;
        QString error;
        QVERIFY2(AiService::applyPatchObject(original, {{"upsertWidgets", QJsonArray{edit}}}, &result, nullptr,
                                             nullptr, &error), qPrintable(error));
        const auto effects = result.widgets.first().toObject().value("properties").toObject().value("ledEffects").toObject();
        const QJsonObject expected{{"0", "off"}, {"2", "steady"}, {"3", "fast"}};
        QCOMPARE(effects, expected);
        QCOMPARE(result.enumTables, original.enumTables);
    }

    void aiAssistantPatchExtractApplyAndUndo()
    {
        DesignerPage page;
        page.show();
        QApplication::processEvents();

        auto *rightTabs = page.findChild<FluentQt::SegmentedWidget *>(QStringLiteral("rightPanelTabs"));
        auto *aiPanel = page.findChild<AiAssistantPanel *>(QStringLiteral("aiAssistantPanel"));
        auto *scene = page.findChild<DesignScene *>();
        QVERIFY(rightTabs && aiPanel && scene);
        QCOMPARE(page.snapshot().widgets.size(), 0);

        // 1. Extract and validate a patch that creates a current GaugeMeter (-2000..2000, 60A)
        const QString replyCreate = QStringLiteral(
            "为你创建一个电流仪表盘：\n"
            "```fhmi-patch\n"
            "{\n"
            "  \"title\": \"新增电流仪表盘\",\n"
            "  \"upsertWidgets\": [\n"
            "    {\n"
            "      \"id\": \"gaugeMeter1\",\n"
            "      \"type\": \"GaugeMeter\",\n"
            "      \"geometry\": {\"x\": 40, \"y\": 40, \"w\": 180, \"h\": 180},\n"
            "      \"properties\": {\"title\": \"电流\", \"unit\": \"A\", \"minimum\": -2000, \"maximum\": 2000, \"value\": 60}\n"
            "    }\n"
            "  ]\n"
            "}\n"
            "```");
        const AiPatchProposal createProposal = AiService::extractPatch(replyCreate, page.snapshot());
        QVERIFY(createProposal.hasPatch);
        QVERIFY2(createProposal.valid, qPrintable(createProposal.error));
        QCOMPARE(createProposal.patchedProject.widgets.size(), 1);
        QCOMPARE(createProposal.touchedWidgetIds, QStringList{QStringLiteral("gaugeMeter1")});

        // Apply through AiAssistantPanel signal -> DesignerPage undo stack
        emit aiPanel->applyProjectRequested(createProposal.patchedProject, createProposal.touchedWidgetIds);
        QApplication::processEvents();
        QCOMPARE(page.snapshot().widgets.size(), 1);
        QVERIFY(page.canUndo());
        CanvasItem *gauge = scene->findItem(QStringLiteral("gaugeMeter1"));
        QVERIFY(gauge);
        QCOMPARE(gauge->propertyValue(QStringLiteral("minimum")).toDouble(), -2000.0);
        QCOMPARE(gauge->propertyValue(QStringLiteral("maximum")).toDouble(), 2000.0);
        QCOMPARE(gauge->propertyValue(QStringLiteral("value")).toDouble(), 60.0);

        // 2. Partial update patch on existing widget (only id + changed property)
        const QString replyUpdate = QStringLiteral(
            "将最小值改为 0：\n"
            "```fhmi-patch\n"
            "{\n"
            "  \"title\": \"修改电流仪表盘量程\",\n"
            "  \"upsertWidgets\": [\n"
            "    {\n"
            "      \"id\": \"gaugeMeter1\",\n"
            "      \"properties\": {\"minimum\": 0}\n"
            "    }\n"
            "  ]\n"
            "}\n"
            "```");
        const auto previous = AiConfig::load();
        const auto local = AiConfig::loadProvider("ollama");
        const auto restoreSettings = qScopeGuard([&] {
            AiConfig::save(local);
            AiConfig::save(previous);
        });
        AiConfig::save({"ollama", "http://127.0.0.1:1/v1", {}, "test"});
        auto *input = aiPanel->findChild<QPlainTextEdit *>("aiPromptInput");
        auto *send = aiPanel->findChild<QPushButton *>("aiSendButton");
        auto *service = aiPanel->findChild<AiService *>();
        QVERIFY(input && send && service);
        input->setPlainText("Update gauge");
        send->click();
        service->abort(); // Supply the provider reply locally.
        emit service->finished(replyUpdate);
        QPointer<QPushButton> apply = aiPanel->findChild<QPushButton *>("aiApplyPatchButton");
        QVERIFY(apply);
        auto *manual = scene->createItem("Label", {300, 40});
        QVERIFY(manual);
        const QString manualId = manual->widgetId();
        apply->click();
        QApplication::processEvents();
        QVERIFY(scene->findItem(manualId));
        gauge = scene->findItem(QStringLiteral("gaugeMeter1"));
        QVERIFY(gauge);
        QCOMPARE(gauge->propertyValue(QStringLiteral("minimum")).toDouble(), 0.0);
        QCOMPARE(gauge->propertyValue(QStringLiteral("maximum")).toDouble(), 2000.0);

        // 3. Undo the proposal, the manual edit, then the original gauge.
        page.undo();
        QApplication::processEvents();
        gauge = scene->findItem(QStringLiteral("gaugeMeter1"));
        QVERIFY(gauge);
        QCOMPARE(gauge->propertyValue(QStringLiteral("minimum")).toDouble(), -2000.0);
        QVERIFY(scene->findItem(manualId));
        page.undo();
        QVERIFY(!scene->findItem(manualId));
        page.undo();
        QApplication::processEvents();
        QCOMPARE(page.snapshot().widgets.size(), 0);
        input->setPlainText("Draft from previous project");
        QVERIFY(page.newProject());
        QVERIFY(input->toPlainText().isEmpty());
        QVERIFY(apply.isNull());

        // 4. Patch with shorthand parseMode ("键值"), data points, alarms, and RealtimeChart curves
        const QString replyComplex = QStringLiteral(
            "```fhmi-patch\n"
            "{\n"
            "  \"title\": \"储能电池充放电监控台\",\n"
            "  \"upsertWidgets\": [\n"
            "    {\"id\": \"serial1\", \"type\": \"SerialConfigCard\", \"geometry\": {\"x\": 20, \"y\": 440, \"w\": 360, \"h\": 320}},\n"
            "    {\"id\": \"gauge1\", \"type\": \"GaugeMeter\", \"geometry\": {\"x\": 20, \"y\": 140, \"w\": 180, \"h\": 180},\n"
            "     \"properties\": {\"title\": \"电流\", \"unit\": \"A\", \"minimum\": 0, \"maximum\": 2000, \"value\": 125},\n"
            "     \"binding\": {\"parseMode\": \"键值\", \"key\": \"current\", \"expression\": \"x * 0.1\"}},\n"
            "    {\"id\": \"chart1\", \"type\": \"RealtimeChart\", \"geometry\": {\"x\": 420, \"y\": 140, \"w\": 400, \"h\": 280},\n"
            "     \"properties\": {\"title\": \"充放电趋势\", \"curveCount\": 2, \"_curve_0_name\": \"电压\", \"_curve_0_parseMode\": \"键值\", \"_curve_0_key\": \"voltage\", \"_curve_1_name\": \"电流\", \"_curve_1_parseMode\": \"键值\", \"_curve_1_key\": \"current\"}},\n"
            "    {\"id\": \"alarms1\", \"type\": \"AlarmList\", \"geometry\": {\"x\": 420, \"y\": 440, \"w\": 740, \"h\": 320}}\n"
            "  ],\n"
            "  \"points\": [\n"
            "    {\"name\": \"current\", \"key\": \"current\"}\n"
            "  ],\n"
            "  \"alarms\": [\n"
            "    {\"id\": \"过流报警\", \"condition\": \"current > 1500\", \"level\": \"紧急\", \"message\": \"电流超过 1500A\"}\n"
            "  ]\n"
            "}\n"
            "```");
        const AiPatchProposal complexProposal = AiService::extractPatch(replyComplex, page.snapshot());
        QVERIFY(complexProposal.hasPatch);
        QVERIFY2(complexProposal.valid, qPrintable(complexProposal.error));
        QCOMPARE(complexProposal.patchedProject.widgets.size(), 4);
        QCOMPARE(complexProposal.patchedProject.logic.value(QStringLiteral("points")).toArray().size(), 1);
        QCOMPARE(complexProposal.patchedProject.logic.value(QStringLiteral("alarms")).toArray().size(), 1);
        const auto &base = complexProposal.patchedProject;
        const auto patch = jsonObject(R"({"points":[{"name":"current","staleAfterMs":2000}],
                                         "alarms":[{"id":"过流报警","message":"Updated"}]})");
        Project updated;
        QString error;
        QVERIFY2(AiService::applyPatchObject(base, patch, &updated, nullptr, nullptr, &error), qPrintable(error));
        QCOMPARE(updated.logic["points"].toArray().first().toObject()["binding"],
                 base.logic["points"].toArray().first().toObject()["binding"]);
        const auto alarm = updated.logic["alarms"].toArray().first().toObject();
        QCOMPARE(alarm["condition"], base.logic["alarms"].toArray().first().toObject()["condition"]);
        QCOMPARE(alarm["level"].toInt(), 3);
        QCOMPARE(alarm["text"].toString(), QStringLiteral("Updated"));
        const auto conflict = jsonObject(R"({"alarms":[{"id":"过流报警","message":"Another change"}]})");
        QVERIFY(!AiService::applyPatchObject(updated, conflict, nullptr, nullptr, nullptr, &error, &base));
    }

    void aiConnectionRequiresModelReply_data()
    {
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<bool>("ok");
        QTest::newRow("chat completion") << QByteArray(R"({"choices":[{"message":{"content":"OK"}}]})") << true;
        QTest::newRow("plain completion") << QByteArray(R"({"choices":[{"text":"OK"}]})") << true;
        QTest::newRow("proxy health response") << QByteArray(R"({"status":"ok"})") << false;
        QTest::newRow("empty completion") << QByteArray(R"({"choices":[{"message":{"content":" "}}]})") << false;
    }

    void aiConnectionRequiresModelReply()
    {
        QFETCH(QByteArray, body);
        QFETCH(bool, ok);
        QTcpServer endpoint;
        QVERIFY(endpoint.listen(QHostAddress::LocalHost, 0));
        connect(&endpoint, &QTcpServer::newConnection, &endpoint, [&endpoint, body] {
            auto *socket = endpoint.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [socket, body] {
                const auto request = socket->peek(socket->bytesAvailable());
                if (!request.contains("\r\n\r\n"))
                    return;
                socket->readAll();
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                              QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        AiService service;
        QSignalSpy result(&service, &AiService::testFinished);
        service.testConnection({"ollama", QStringLiteral("http://127.0.0.1:%1/v1").arg(endpoint.serverPort()),
                                {}, "local-model"});
        QTRY_COMPARE(result.size(), 1);
        QCOMPARE(result.first().first().toBool(), ok);
    }

    void aiCredentialsStayScoped()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString previousName = QCoreApplication::applicationName();
        QCoreApplication::setApplicationName(QFileInfo(temporary.path()).fileName());
        const auto restore = qScopeGuard([&] {
            QSettings().clear();
            QCoreApplication::setApplicationName(previousName);
        });
        QSettings settings;
        settings.setValue("ai/provider", "custom");
        settings.setValue("ai/baseUrl", "https://example.invalid/v1");
        settings.setValue("ai/model", "private-model");
        settings.setValue("ai/apiKey", "test-only-key");

        const auto other = AiConfig::loadProvider("deepseek");
        QVERIFY(other.apiKey.isEmpty());
        AiConfig::save(other);
        const auto custom = AiConfig::loadProvider("custom");
        QCOMPARE(custom.baseUrl, QStringLiteral("https://example.invalid/v1"));
        QCOMPARE(custom.model, QStringLiteral("private-model"));
        QCOMPARE(custom.apiKey, QStringLiteral("test-only-key"));
        QVERIFY(!settings.contains("ai/apiKey"));
        QVERIFY(AiConfig::chatCompletionsUrl(AiConfig::presetBaseUrl("custom")).isEmpty());
        QVERIFY(AiConfig::modelsUrl({}).isEmpty());

        Project project;
        project.widgets.append(jsonObject(R"({"type":"GroupBox","children":[{"type":"MqttConfigCard","id":"broker",
            "properties":{"defaultUsername":"private-user","defaultPassword":"private-password"}}]})"));
        const auto prompt = AiService::buildSystemPrompt(project, {});
        QVERIFY(prompt.contains(QStringLiteral("broker")));
        QVERIFY(prompt.contains(CommandEncoder::dataTypes().join(u'/')));
        QVERIFY(prompt.contains(CommandEncoder::registerOrders().join(QStringLiteral(" / "))));
        QVERIFY(!prompt.contains(QStringLiteral("private-user")));
        QVERIFY(!prompt.contains(QStringLiteral("private-password")));
    }

    void aiApiNetworkPresetUsesItsOwnEndpoint()
    {
        const QString provider = QStringLiteral("aiapi-network");
        QVERIFY(AiConfig::providerIds().contains(provider));
        QVERIFY(AiConfig::requiresApiKey(provider));
        QCOMPARE(AiConfig::presetModel(provider), QStringLiteral("glm-5.3-flash"));
        QCOMPARE(AiConfig::chatCompletionsUrl(AiConfig::presetBaseUrl(provider)),
                 QUrl(QStringLiteral("https://api.aiapi.network/v1/chat/completions")));
        QCOMPARE(AiConfig::modelsUrl(AiConfig::presetBaseUrl(provider)),
                 QUrl(QStringLiteral("https://api.aiapi.network/v1/models")));
    }

    void martllmPresetUsesItsOwnEndpoint()
    {
        const QString provider = QStringLiteral("martllm");
        QVERIFY(AiConfig::providerIds().contains(provider));
        QVERIFY(AiConfig::requiresApiKey(provider));
        QCOMPARE(AiConfig::providerDisplayName(provider), QStringLiteral("MartLLM"));
        QCOMPARE(AiConfig::presetModel(provider), QStringLiteral("z-ai/glm-5.3"));
        QCOMPARE(AiConfig::chatCompletionsUrl(AiConfig::presetBaseUrl(provider)),
                 QUrl(QStringLiteral("https://api.martllm.com/v1/chat/completions")));
        QCOMPARE(AiConfig::modelsUrl(AiConfig::presetBaseUrl(provider)),
                 QUrl(QStringLiteral("https://api.martllm.com/v1/models")));
    }

    void tablesWrapLongSignalsAndMessages()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString dbcPath = temp.filePath("bsd.dbc");
        QFile dbc(dbcPath);
        QVERIFY(dbc.open(QIODevice::WriteOnly | QIODevice::Truncate));
        dbc.write("VERSION \"\"\n"
                  "BO_ 2568746740 BSD: 7 BMS\n"
                  " SG_ BSD_EndSOC : 0|8@1+ (1,0) [0|100] \"%\" Charger\n"
                  " SG_ BSD_MinCellV : 8|16@1+ (0.01,0) [0|24] \"V\" Charger\n"
                  " SG_ BSD_MaxCellV : 24|16@1+ (0.01,0) [0|24] \"V\" Charger\n"
                  " SG_ BSD_MinTemp : 40|8@1+ (1,-50) [-50|200] \"C\" Charger\n"
                  " SG_ BSD_MaxTemp : 48|8@1+ (1,-50) [-50|200] \"C\" Charger\n");
        dbc.close();

        CanLink link;
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        QString error;
        QVERIFY2(link.open(settings, dbcPath, {}, {}, &error), qPrintable(error));

        RuntimeContext ctx;
        ctx.setActive(true);
        ctx.hub()->addLink(&link, QStringLiteral("can"));
        std::unique_ptr<HmiWidget> mon(createHmiWidget(QStringLiteral("CanMonitor"), {{QStringLiteral("showSignals"), true}}));
        mon->resize(980, 360);
        mon->attach(&ctx);
        mon->show();
        auto *view = mon->findChild<QTableView *>(QStringLiteral("canMessages"));
        QVERIFY(view);
        const CanFrame bsd{2568746740U & 0x1FFFFFFFU, true, false, false, false, false,
                           QByteArray::fromHex("32400168014B50"), 1700000001000LL};
        emit ctx.hub()->canFrames(&link, {bsd}, false, link.dataSource());
        const auto *model = view->model();
        QTRY_COMPARE(model->rowCount(), 1);
        const auto alignment = Qt::AlignLeft | Qt::AlignVCenter;
        auto *header = view->horizontalHeader();
        QCOMPARE(header->defaultAlignment(), alignment);
        for (int column = 0; column < model->columnCount(); ++column)
            QCOMPARE(model->index(0, column).data(Qt::TextAlignmentRole).toInt(), int(alignment));
        QStyleOptionHeader section;
        section.initFrom(header);
        section.state |= QStyle::State_Horizontal;
        section.rect.setWidth(header->sectionSize(0));
        QCOMPARE(header->style()->subElementRect(QStyle::SE_HeaderLabel, &section, header).left(), 12);
        const int baseHeight = view->verticalHeader()->defaultSectionSize();
        QVERIFY(view->columnWidth(10) < view->columnWidth(9)); // Channel leaves more space for Signals.
        // Narrowing Signals forces the 7-byte BSD row's signal text onto multiple lines and grows row 0's height.
        header->resizeSection(11, 180);
        QTRY_VERIFY(view->rowHeight(0) > baseHeight);

        QWidget host;
        host.resize(1040, 680);
        host.show();
        openCanPacketPreview(bsd, link.signalSet(), link.dataSource(), &host);
        auto *packet = host.findChild<AppDialog *>(QStringLiteral("canPacketPreview"));
        QVERIFY(packet);
        auto *sigTable = packet->findChild<QTableWidget *>();
        QVERIFY(sigTable);
        QCOMPARE(sigTable->horizontalHeader()->sectionResizeMode(0), QHeaderView::Interactive);
        QVERIFY(sigTable->columnWidth(0) >= 175);
        QVERIFY(sigTable->columnWidth(1) < sigTable->columnWidth(0));
        packet->close();

        Project proj;
        proj.logic = {
            {QStringLiteral("points"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Temp")}, {QStringLiteral("initialValue"), 65}}}},
            {QStringLiteral("alarms"), QJsonArray{QJsonObject{
                {QStringLiteral("id"), QStringLiteral("OverTemp")},
                {QStringLiteral("condition"), QStringLiteral("T[\"Temp\"] >= 58")},
                {QStringLiteral("level"), 3},
                {QStringLiteral("ackRequired"), true},
                {QStringLiteral("text"), QStringLiteral("3 号电池簇最高单体温度超过阈值，已自动联动启动高速排风并限制充电功率至 50 kW — 请核查液冷回路流量与出入口温差状态")}}}}};
        proj.widgets = {
            QJsonObject{{QStringLiteral("id"), QStringLiteral("alarms")}, {QStringLiteral("type"), QStringLiteral("AlarmList")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10}, {QStringLiteral("w"), 620}, {QStringLiteral("h"), 220}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("kv")}, {QStringLiteral("type"), QStringLiteral("DataTable")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 240}, {QStringLiteral("w"), 520}, {QStringLiteral("h"), 220}}}}};
        RuntimeSurface surface;
        surface.build(proj);
        surface.show();
        auto *alarmTable = surface.findChild<QTableWidget *>(QStringLiteral("alarmTable"));
        QVERIFY(alarmTable && alarmTable->rowCount() == 1);
        QTRY_VERIFY(alarmTable->rowHeight(0) > alarmTable->verticalHeader()->defaultSectionSize());
        Message kvMsg;
        kvMsg.insert(QStringLiteral("cabinet_01.bms_cluster_03.active_fault_flags"),
                     QStringLiteral("WARN_DC_BUS_HIGH(0x1204), BMS_CELL_TEMP_DERATING(0x2108), FAN_INTERLOCK_ENGAGED(0x0401), AUTO_RECOVERY_ARMED"));
        emit surface.context()->hub()->messageReceived(kvMsg, {});
        auto *kvTable = surface.context()->registeredWidget(QStringLiteral("kv"))->findChild<QTableWidget *>();
        QVERIFY(kvTable);
        QTRY_COMPARE(kvTable->rowCount(), 1);
        QCOMPARE(kvTable->horizontalHeader()->defaultAlignment(), alignment);
        QTRY_VERIFY(kvTable->rowHeight(0) > kvTable->verticalHeader()->defaultSectionSize());
        surface.clear();
        mon->detach();
    }

    void logBoxBatchesAndPreservesScrollPosition()
    {
        RuntimeContext context;
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("LogBox", {{"maxLines", 80}}));
        auto *logW = dynamic_cast<LogBoxWidget *>(widget.get());
        QVERIFY(logW);
        widget->resize(420, 180);
        widget->attach(&context);
        widget->show();

        auto *edit = widget->findChild<QPlainTextEdit *>();
        auto *pause = widget->findChild<QToolButton *>("logPause");
        auto *clear = widget->findChild<QToolButton *>("logClear");
        QVERIFY(edit && pause && clear);

        QSignalSpy blockSpy(edit->document(), &QTextDocument::blockCountChanged);
        for (int i = 0; i < 120; ++i)
            logW->appendLog(QStringLiteral("line-%1 <tag>&\"ok\"").arg(i), i % 3 == 0 ? QStringLiteral("warn") : QStringLiteral("info"));
        QCOMPARE(edit->document()->blockCount(), 1); // empty document before batch flush
        QTRY_COMPARE(edit->document()->blockCount(), 80);
        // Batched into far fewer document updates than 120 individual appends.
        QVERIFY(blockSpy.count() <= 3);
        const QString text = edit->toPlainText();
        QVERIFY(!text.contains(QStringLiteral("line-39 ")));
        QVERIFY(text.contains(QStringLiteral("line-40 <tag>&\"ok\"")));
        QVERIFY(text.contains(QStringLiteral("line-119 <tag>&\"ok\"")));

        // Scroll up to review older lines and verify new incoming logs keep the reading position.
        auto *vbar = edit->verticalScrollBar();
        QTRY_VERIFY(vbar->maximum() > 0);
        vbar->setValue(0);
        QTest::qWait(20);
        const int savedScroll = vbar->value();
        QVERIFY(savedScroll < vbar->maximum());

        for (int i = 120; i < 130; ++i)
            logW->appendLog(QStringLiteral("line-%1").arg(i));
        QTRY_VERIFY(edit->toPlainText().contains(QStringLiteral("line-129")));
        QVERIFY(vbar->value() < vbar->maximum());

        // Scroll back to bottom, then verify tail-following resumes.
        vbar->setValue(vbar->maximum());
        logW->appendLog(QStringLiteral("tail-line-130"));
        QTRY_VERIFY(edit->toPlainText().contains(QStringLiteral("tail-line-130")));
        QTRY_COMPARE(vbar->value(), vbar->maximum());

        // Pause flushes pending entries immediately, ignores subsequent ones; clear discards pending.
        logW->appendLog(QStringLiteral("before-pause"));
        pause->click();
        QVERIFY(edit->toPlainText().contains(QStringLiteral("before-pause")));
        logW->appendLog(QStringLiteral("while-paused"));
        QTest::qWait(60);
        QVERIFY(!edit->toPlainText().contains(QStringLiteral("while-paused")));
        pause->click();
        logW->appendLog(QStringLiteral("discard-me"));
        clear->click();
        QTest::qWait(60);
        QVERIFY(edit->toPlainText().isEmpty());
    }

    void dataTablePreservesReadingPositionAndJumpsToLatest()
    {
        RuntimeContext context;
        context.setActive(true);
        std::unique_ptr<HmiWidget> widget(createHmiWidget("DataTable", {
            {"recordMode", "逐行记录"}, {"maxRows", 100},
            {"recordColumns", QJsonArray{QJsonObject{{"field", "@time"}, {"label", "时间"}},
                                         QJsonObject{{"field", "seq"}, {"label", "序号"}},
                                         QJsonObject{{"field", "val"}, {"label", "数值"}}}}}));
        auto *records = dynamic_cast<DataTableWidget *>(widget.get());
        QVERIFY(records);
        widget->resize(520, 260);
        widget->attach(&context);
        widget->show();

        auto *table = widget->findChild<QTableWidget *>();
        auto *jumpLatest = widget->findChild<QAbstractButton *>("tableJumpLatest");
        QVERIFY(table && jumpLatest);
        QVERIFY(jumpLatest->isHidden());

        for (int i = 1; i <= 100; ++i)
            emit context.hub()->messageReceived({{"seq", i}, {"val", i * 10}}, {});
        QTRY_COMPARE(table->rowCount(), 100);
        auto *scroll = table->verticalScrollBar();
        QTRY_COMPARE(scroll->value(), scroll->maximum());
        QVERIFY(jumpLatest->isHidden());

        // Scroll up to row 0 (seq = 1).
        table->scrollTo(table->model()->index(0, 0), QAbstractItemView::PositionAtTop);
        QTRY_VERIFY(!jumpLatest->isHidden());
        QCOMPARE(table->rowAt(0), 0);

        // Stream 80 more rows past maxRows = 100.
        for (int i = 101; i <= 180; ++i)
            emit context.hub()->messageReceived({{"seq", i}, {"val", i * 10}}, {});
        QTRY_VERIFY(jumpLatest->text().contains(QStringLiteral("+80")));

        // Reading position stays pinned on seq = 1!
        QCOMPARE(table->rowAt(0), 0);
        QCOMPARE(table->item(0, 1)->text(), QStringLiteral("1"));

        // Background recording still captured the latest 100 rows (81..180) for CSV export.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString csvPath = dir.filePath(QStringLiteral("bg.csv"));
        QString error;
        QVERIFY2(records->saveCsv(csvPath, &error), qPrintable(error));
        QFile csv(csvPath);
        QVERIFY(csv.open(QIODevice::ReadOnly));
        const QString csvText = QString::fromUtf8(csv.readAll());
        QVERIFY(!csvText.contains(QStringLiteral(",1,10\r\n")));
        QVERIFY(csvText.contains(QStringLiteral(",81,810\r\n")));
        QVERIFY(csvText.contains(QStringLiteral(",180,1800\r\n")));

        // Click "回到最新" -> jumps to latest 81..180 and hides button.
        jumpLatest->click();
        QCOMPARE(table->rowCount(), 100);
        QCOMPARE(table->item(0, 1)->text(), QStringLiteral("81"));
        QCOMPARE(table->item(99, 1)->text(), QStringLiteral("180"));
        QTRY_COMPARE(scroll->value(), scroll->maximum());
        QVERIFY(jumpLatest->isHidden());

        // Scrolling up then manually returning to maximum() also resumes tail following.
        table->scrollTo(table->model()->index(10, 0), QAbstractItemView::PositionAtTop);
        QTRY_VERIFY(!jumpLatest->isHidden());
        scroll->setValue(scroll->maximum());
        QVERIFY(jumpLatest->isHidden());
        emit context.hub()->messageReceived({{"seq", 181}, {"val", 1810}}, {});
        QTRY_COMPARE(table->item(99, 1)->text(), QStringLiteral("181"));
        QTRY_COMPARE(scroll->value(), scroll->maximum());
    }

    void hexDisplayFormatPadsToSourceBitWidth()
    {
        Project project;
        // Built step by step: QJsonArray{QJsonArray{...}} invokes the move constructor under
        // CWG 2137 (Clang 17 / MSVC 2022), flattening a 1-row table into a 1D array.
        QJsonArray hexFields;
        hexFields.append(QJsonArray{"status32", 0, 4, "uint32"});
        const QJsonObject hexFormat{
            {"header", "AA55"},
            {"footer", ""},
            {"fixedLength", 6},
            {"fields", hexFields}};
        QVERIFY(hexFrameConfig(hexFormat).has_value());
        project.frameTemplates = {
            {"status_frame", QJsonObject{{"name", "状态帧"}, {"parser", "hex"}, {"parserConfig", hexFormat}}}};
        const QJsonObject modbusBinding{{"parseMode", ParseMode::Modbus},
                                        {"sourceCardId", "mb"},
                                        {"mbArea", "保持寄存器"},
                                        {"mbRegIndex", 0},
                                        {"mbDataType", "uint32"}};
        const QJsonObject hexBinding{{"parseMode", ParseMode::KeyValue},
                                     {"sourceCardId", "ser"},
                                     {"key", "status32"}};
        const QJsonObject canBinding{{"parseMode", ParseMode::CanField},
                                     {"sourceCardId", "can"},
                                     {"key", "Word32"}};
        project.logic = {
            {"points", QJsonArray{QJsonObject{{"name", "Reg32"}, {"binding", modbusBinding}, {"staleAfterMs", 5000}}}}};
        project.widgets = {
            QJsonObject{{"id", "mb"},
                        {"type", "SerialConfigCard"},
                        {"geometry", QJsonObject{{"x", 0}, {"y", 0}, {"w", 360}, {"h", 260}}},
                        {"properties", QJsonObject{{"defaultParser", "modbus"}}}},
            QJsonObject{{"id", "ser"},
                        {"type", "SerialConfigCard"},
                        {"geometry", QJsonObject{{"x", 0}, {"y", 270}, {"w", 360}, {"h", 260}}},
                        {"properties", QJsonObject{{FrameTemplates::ReceiveId, "status_frame"}}}},
            QJsonObject{{"id", "can"},
                        {"type", "CanConfigCard"},
                        {"geometry", QJsonObject{{"x", 0}, {"y", 540}, {"w", 360}, {"h", 260}}},
                        {"properties", QJsonObject{{"canSignals", "100 Word32 : 0|32@1+ (1,0)"}}}},
            QJsonObject{{"id", "mbNum"},
                        {"type", "NumericDisplay"},
                        {"geometry", QJsonObject{{"x", 380}, {"y", 0}, {"w", 200}, {"h", 90}}},
                        {"properties", QJsonObject{{"displayFormat", "十六进制(HEX)"}}},
                        {"binding", modbusBinding}},
            QJsonObject{{"id", "mbLabel"},
                        {"type", "Label"},
                        {"geometry", QJsonObject{{"x", 380}, {"y", 100}, {"w", 200}, {"h", 30}}},
                        {"properties", QJsonObject{{"displayFormat", "十六进制(HEX)"}}},
                        {"binding", modbusBinding}},
            QJsonObject{{"id", "ptNum"},
                        {"type", "NumericDisplay"},
                        {"geometry", QJsonObject{{"x", 380}, {"y", 140}, {"w", 200}, {"h", 90}}},
                        {"properties", QJsonObject{{"displayFormat", "十六进制(HEX)"}}},
                        {"binding", QJsonObject{{"parseMode", ParseMode::DataPoint}, {"key", "Reg32"}}}},
            QJsonObject{{"id", "hexNum"},
                        {"type", "NumericDisplay"},
                        {"geometry", QJsonObject{{"x", 380}, {"y", 240}, {"w", 200}, {"h", 90}}},
                        {"properties", QJsonObject{{"displayFormat", "十六进制(HEX)"}}},
                        {"binding", hexBinding}},
            QJsonObject{{"id", "canLabel"},
                        {"type", "Label"},
                        {"geometry", QJsonObject{{"x", 380}, {"y", 340}, {"w", 200}, {"h", 30}}},
                        {"properties", QJsonObject{{"displayFormat", "十六进制(HEX)"}}},
                        {"binding", canBinding}},
        };

        RuntimeSurface surface;
        surface.build(project);
        const auto widgets = surface.widgets();
        auto *mbNum = widgets.at(3)->findChild<QLabel *>("numericDisplayValue");
        auto *mbLabel = widgets.at(4)->findChild<QLabel *>();
        auto *ptNum = widgets.at(5)->findChild<QLabel *>("numericDisplayValue");
        auto *hexNum = widgets.at(6)->findChild<QLabel *>("numericDisplayValue");
        auto *canLabel = widgets.at(7)->findChild<QLabel *>();
        QVERIFY(mbNum && mbLabel && ptNum && hexNum && canLabel);

        auto *hub = surface.context()->hub();
        FakeLink mbLink;
        mbLink.setParser(QStringLiteral("modbus"), {});
        hub->addLink(&mbLink, QStringLiteral("mb"));

        DataSource mbSource = mbLink.dataSource();
        mbSource.modbus = true;
        emit hub->unitReceived({}, {{"slave", 1}, {"fc", 3}, {"hr0", 0x0001}, {"hr1", 0x0002}}, mbSource);
        QCOMPARE(mbNum->text(), QStringLiteral("0x00010002"));
        QCOMPARE(mbLabel->text(), QStringLiteral("0x00010002"));
        QCOMPARE(ptNum->text(), QStringLiteral("0x00010002"));

        emit hub->unitReceived({}, {{"slave", 1}, {"fc", 3}, {"hr0", 0x0000}, {"hr1", 0x0002}}, mbSource);
        QCOMPARE(mbNum->text(), QStringLiteral("0x00000002"));
        QCOMPARE(mbLabel->text(), QStringLiteral("0x00000002"));
        QCOMPARE(ptNum->text(), QStringLiteral("0x00000002"));

        // Retain 32-bit padding when the point goes stale.
        surface.context()->projectData()->invalidateStream(mbSource.stream);
        QCOMPARE(ptNum->text(), QStringLiteral("0x00000002"));

        DataSource hexSource;
        hexSource.connectionId = QStringLiteral("ser");
        hexSource.stream = 102;
        emit hub->unitReceived({}, {{"status32", qlonglong(0x00010002)}}, hexSource);
        QCOMPARE(hexNum->text(), QStringLiteral("0x00010002"));
        emit hub->unitReceived({}, {{"status32", qlonglong(2)}}, hexSource);
        QCOMPARE(hexNum->text(), QStringLiteral("0x00000002"));

        DataSource canSource;
        canSource.connectionId = QStringLiteral("can");
        canSource.stream = 103;
        CanFrame canFrame;
        canFrame.id = 0x100;
        emit hub->canFrameDecoded(canFrame, {{"Word32", qlonglong(0x00010002)}}, canSource);
        QCOMPARE(canLabel->text(), QStringLiteral("0x00010002"));
        emit hub->canFrameDecoded(canFrame, {{"Word32", qlonglong(2)}}, canSource);
        QCOMPARE(canLabel->text(), QStringLiteral("0x00000002"));
    }

    void alarmDebounceHysteresisAndAntiChatter()
    {
        qint64 clockMs = 0;
        ProjectData data;
        data.setClock([&] { return clockMs; });

        QJsonArray points;
        points.append(QJsonObject{{"name", "temp"}});
        points.append(QJsonObject{{"name", "x"}});
        points.append(QJsonObject{{"name", "doubleTemp"}, {"expression", "T[\"temp\"] * 2"}});

        QJsonArray alarms;
        alarms.append(QJsonObject{{"id", "overTemp"},
                                  {"text", "温度过高"},
                                  {"condition", "T[\"temp\"] > 80"},
                                  {"clearCondition", "T[\"temp\"] <= 75"},
                                  {"raiseDelayMs", 1000},
                                  {"clearDelayMs", 2000},
                                  {"level", 3}});
        alarms.append(QJsonObject{{"id", "overlap"},
                                  {"text", "重叠条件"},
                                  {"condition", "T[\"x\"] >= 50"},
                                  {"clearCondition", "T[\"x\"] <= 60"},
                                  {"raiseDelayMs", 0},
                                  {"clearDelayMs", 0},
                                  {"level", 2}});

        data.configure(QJsonObject{{"points", points}, {"alarms", alarms}});

        const auto findAlarm = [&](const QString &id) -> AlarmState {
            for (const AlarmState &state : data.alarms()) {
                if (state.id == id)
                    return state;
            }
            return {};
        };
        const DataSource src{QStringLiteral("sensor1"), 1, {}};
        const auto pushTemp = [&](const QVariant &v, DataQuality q = DataQuality::Current) {
            data.setSample(QStringLiteral("temp"), v, src, q);
            data.evaluate();
        };

        QSignalSpy raisedSpy(&data, &ProjectData::alarmRaised);

        // 1. Raise debounce + anti-chatter cancellation.
        clockMs = 0;
        pushTemp(85.0);
        QVERIFY(findAlarm(QStringLiteral("overTemp")).known);
        QVERIFY(!findAlarm(QStringLiteral("overTemp")).active);
        QCOMPARE(raisedSpy.count(), 0);

        clockMs = 500;
        pushTemp(79.0); // Drops before 1000 ms raiseDelay -> cancels pending raise.
        clockMs = 1500;
        data.processPendingDebounces();
        QVERIFY(!findAlarm(QStringLiteral("overTemp")).active);
        QCOMPARE(raisedSpy.count(), 0);

        // 2. Sustained fault raises exactly at t = 3000 ms.
        clockMs = 2000;
        pushTemp(85.0);
        clockMs = 2999;
        data.processPendingDebounces();
        QVERIFY(!findAlarm(QStringLiteral("overTemp")).active);
        QCOMPARE(raisedSpy.count(), 0);

        clockMs = 3000;
        data.processPendingDebounces();
        QVERIFY(findAlarm(QStringLiteral("overTemp")).active);
        QCOMPARE(raisedSpy.count(), 1);
        QCOMPARE(raisedSpy.first().first().value<AlarmState>().id, QStringLiteral("overTemp"));

        // 3. Hysteresis deadband: 75 < 78 <= 80 keeps alarm active indefinitely.
        clockMs = 3500;
        pushTemp(78.0);
        QVERIFY(findAlarm(QStringLiteral("overTemp")).active);
        clockMs = 10000;
        data.processPendingDebounces();
        QVERIFY(findAlarm(QStringLiteral("overTemp")).active);

        // 4. Clear debounce + anti-chatter cancellation.
        clockMs = 10000;
        pushTemp(70.0); // wantClear == true -> arms clear for t = 12000.
        QVERIFY(findAlarm(QStringLiteral("overTemp")).active);
        clockMs = 11000;
        pushTemp(77.0); // Back into deadband -> cancels pending clear.
        clockMs = 13000;
        data.processPendingDebounces();
        QVERIFY(findAlarm(QStringLiteral("overTemp")).active);

        // 5. Sustained healthy value clears at t = 15000 ms.
        clockMs = 13000;
        pushTemp(70.0);
        clockMs = 14999;
        data.processPendingDebounces();
        QVERIFY(findAlarm(QStringLiteral("overTemp")).active);
        clockMs = 15000;
        data.processPendingDebounces();
        QVERIFY(!findAlarm(QStringLiteral("overTemp")).active);

        // 6. Raise priority when raise and clear conditions overlap (50 <= x <= 60).
        data.setSample(QStringLiteral("x"), 55.0, src, DataQuality::Current);
        data.evaluate();
        QVERIFY(findAlarm(QStringLiteral("overlap")).active);
        QVERIFY(findAlarm(QStringLiteral("overlap")).known);
        data.setSample(QStringLiteral("x"), 55.0, src, DataQuality::Current);
        data.evaluate();
        QVERIFY(findAlarm(QStringLiteral("overlap")).active);
        data.setSample(QStringLiteral("x"), 40.0, src, DataQuality::Current);
        data.evaluate();
        QVERIFY(!findAlarm(QStringLiteral("overlap")).active);

        // 7. Unknown input preservation: Old / Invalid must NOT fake-clear an active alarm.
        clockMs = 20000;
        pushTemp(85.0);
        clockMs = 21000;
        data.processPendingDebounces();
        QVERIFY(findAlarm(QStringLiteral("overTemp")).active);

        pushTemp(85.0, DataQuality::Old);
        QVERIFY(!findAlarm(QStringLiteral("overTemp")).known);
        QVERIFY(findAlarm(QStringLiteral("overTemp")).active);

        pushTemp(QVariant(), DataQuality::Invalid);
        QVERIFY(!findAlarm(QStringLiteral("overTemp")).known);
        QVERIFY(findAlarm(QStringLiteral("overTemp")).active);

        // Clear alarm cleanly before testing simulation override.
        clockMs = 22000;
        pushTemp(70.0);
        clockMs = 24000;
        data.processPendingDebounces();
        QVERIFY(!findAlarm(QStringLiteral("overTemp")).active);
        QCOMPARE(data.sample(QStringLiteral("doubleTemp")).value.toDouble(), 140.0);

        // 8. ProjectData simulation override: drives derived points & debounced alarms,
        // buffers real samples underneath, and restores real value immediately on clear.
        clockMs = 30000;
        data.setSimulatedPoint(QStringLiteral("temp"), 90.0);
        QVERIFY(data.isPointSimulated(QStringLiteral("temp")));
        QCOMPARE(data.sample(QStringLiteral("temp")).value.toDouble(), 90.0);
        QCOMPARE(data.sample(QStringLiteral("doubleTemp")).value.toDouble(), 180.0);
        QVERIFY(!findAlarm(QStringLiteral("overTemp")).active);

        clockMs = 31000;
        data.processPendingDebounces();
        QVERIFY(findAlarm(QStringLiteral("overTemp")).active);

        // Real device sample arrives while simulated -> buffered underneath, does not override 90.0.
        pushTemp(20.0);
        QCOMPARE(data.sample(QStringLiteral("temp")).value.toDouble(), 90.0);
        QCOMPARE(data.sample(QStringLiteral("doubleTemp")).value.toDouble(), 180.0);

        // Clearing simulation immediately restores buffered real 20.0 and recalculates doubleTemp = 40.0.
        data.clearSimulatedPoint(QStringLiteral("temp"));
        QVERIFY(!data.isPointSimulated(QStringLiteral("temp")));
        QCOMPARE(data.sample(QStringLiteral("temp")).value.toDouble(), 20.0);
        QCOMPARE(data.sample(QStringLiteral("doubleTemp")).value.toDouble(), 40.0);
    }

    void commDiagnosticsMetricsJitterAndExport()
    {
        RuntimeContext ctx;
        auto *diag = ctx.commDiagnostics();
        QVERIFY(diag);

        qint64 clockMs = 1000;
        diag->setClock([&] { return clockMs; });

        // 1. UI jitter sampling is disabled by default (zero background overhead).
        QVERIFY(!diag->isUiJitterSamplingEnabled());
        diag->setUiJitterSamplingEnabled(true);
        QVERIFY(diag->isUiJitterSamplingEnabled());

        const QList<double> jitterInputs{50.0, 5.0, 45.0, 10.0, 40.0, 15.0, 35.0, 20.0, 30.0, 25.0};
        for (double sample : jitterInputs)
            diag->recordUiJitterSampleForTest(sample);

        const auto jitter = diag->uiJitter();
        QCOMPARE(jitter.sampleCount, 10);
        QVERIFY(qFuzzyCompare(jitter.p50Ms, 27.5));
        QVERIFY(qFuzzyCompare(jitter.p95Ms, 47.75));
        QVERIFY(qFuzzyCompare(jitter.maxMs, 50.0));

        diag->setUiJitterSamplingEnabled(false);
        QVERIFY(!diag->isUiJitterSamplingEnabled());

        // 2. Configured cards start as Disconnected.
        QJsonArray cards;
        cards.append(QJsonObject{
            {"id", "mb1"},
            {"type", "TcpConfigCard"},
            {"properties", QJsonObject{{"defaultParser", "modbus_tcp"},
                                       {"defaultHost", "127.0.0.1"},
                                       {"defaultPort", 502},
                                       {"modbusPeriod", 200}}}});
        cards.append(QJsonObject{
            {"id", "s7_1"},
            {"type", "S7ConfigCard"},
            {"properties", QJsonObject{{"host", "192.168.0.10"},
                                       {"port", 102},
                                       {"rack", 0},
                                       {"slot", 1},
                                       {"period", 250}}}});
        cards.append(QJsonObject{
            {"id", "stream1"},
            {"type", "SerialConfigCard"},
            {"properties", QJsonObject{{"defaultParser", "line"},
                                       {"defaultPortName", "COM3"},
                                       {"defaultBaud", "115200"}}}});
        diag->setConfiguredCards(cards, QStringLiteral("line"));

        const auto findConn = [&](const QString &id) -> CommDiagnostics::ConnectionMetrics {
            for (const auto &c : diag->snapshot()) {
                if (c.connectionId == id)
                    return c;
            }
            return {};
        };

        QCOMPARE(diag->snapshot().size(), 3);
        QCOMPARE(findConn(QStringLiteral("mb1")).health, CommDiagnostics::Health::Disconnected);
        QCOMPARE(findConn(QStringLiteral("s7_1")).health, CommDiagnostics::Health::Disconnected);
        QCOMPARE(findConn(QStringLiteral("stream1")).health, CommDiagnostics::Health::Disconnected);

        // 3. Polled Modbus metrics: Healthy -> Slow -> Degraded (3 consecutive failures).
        FakeLink mbLink;
        QVERIFY(mbLink.setParser(QStringLiteral("modbus_tcp"), {}));
        ctx.hub()->addLink(&mbLink, QStringLiteral("mb1"));
        QVERIFY(findConn(QStringLiteral("mb1")).connected);
        QCOMPARE(findConn(QStringLiteral("mb1")).health, CommDiagnostics::Health::Healthy);

        ModbusBlock blk{1, 3, 0, 10, 200};
        const auto emitMb = [&](qint64 atMs, qint64 rttMs, bool ok, const QString &err = {}) {
            clockMs = atMs;
            ModbusPoller::BlockSample sample;
            sample.connectionId = QStringLiteral("mb1");
            sample.endpoint = QStringLiteral("127.0.0.1:502");
            sample.block = blk;
            sample.configuredPeriodMs = 200;
            sample.rttMs = rttMs;
            sample.ok = ok;
            sample.timeout = !ok;
            sample.error = err;
            emit ctx.modbusPoller()->blockSampled(sample);
        };

        emitMb(1000, 10, true);
        emitMb(1200, 30, true);
        {
            const auto mb = findConn(QStringLiteral("mb1"));
            QCOMPARE(mb.configuredPeriodMs, 200);
            QVERIFY(qFuzzyCompare(mb.actualPeriodMs, 200.0));
            QVERIFY(qFuzzyCompare(mb.avgRttMs, 20.0));
            QCOMPARE(mb.maxRttMs, qint64(30));
            QCOMPARE(mb.totalRequests, quint64(2));
            QCOMPARE(mb.failedRequests, quint64(0));
            QCOMPARE(mb.consecutiveFailures, 0);
            QCOMPARE(mb.blocks.size(), 1);
            QCOMPARE(mb.health, CommDiagnostics::Health::Healthy);
        }

        // Delayed sample shifts EMA actual period to 0.25 * 600 + 0.75 * 200 = 300 ms (> 200 * 1.35 = 270) -> Slow.
        emitMb(1800, 40, true);
        {
            const auto mb = findConn(QStringLiteral("mb1"));
            QVERIFY(qFuzzyCompare(mb.actualPeriodMs, 300.0));
            QCOMPARE(mb.health, CommDiagnostics::Health::Slow);
        }

        // 3 consecutive failures -> Degraded.
        emitMb(2000, 1000, false, QStringLiteral("timeout"));
        emitMb(2200, 1000, false, QStringLiteral("timeout"));
        emitMb(2400, 1000, false, QStringLiteral("timeout"));
        {
            const auto mb = findConn(QStringLiteral("mb1"));
            QCOMPARE(mb.totalRequests, quint64(6));
            QCOMPARE(mb.failedRequests, quint64(3));
            QCOMPARE(mb.consecutiveFailures, 3);
            QCOMPARE(mb.maxRttMs, qint64(1000));
            QCOMPARE(mb.health, CommDiagnostics::Health::Degraded);
            QCOMPARE(mb.blocks.size(), 1);
            QCOMPARE(mb.blocks.first().requests, quint64(6));
            QCOMPARE(mb.blocks.first().failures, quint64(3));
            QCOMPARE(mb.blocks.first().consecutiveFailures, 3);
            QCOMPARE(mb.blocks.first().lastError, QStringLiteral("timeout"));
        }

        // 4. Polled S7 metrics.
        emit ctx.s7Client()->statusChanged(QStringLiteral("s7_1"), true, QStringLiteral("connected"));
        clockMs = 3000;
        emit ctx.s7Client()->readSampled(S7Client::ReadTelemetry{
            QStringLiteral("s7_1"), QStringLiteral("DB1.DBW0"), 250, 12, true, {}});
        clockMs = 3250;
        emit ctx.s7Client()->readSampled(S7Client::ReadTelemetry{
            QStringLiteral("s7_1"), QStringLiteral("DB1.DBW0"), 250, 18, true, {}});
        {
            const auto s7 = findConn(QStringLiteral("s7_1"));
            QVERIFY(s7.connected);
            QCOMPARE(s7.configuredPeriodMs, 250);
            QVERIFY(qFuzzyCompare(s7.actualPeriodMs, 250.0));
            QVERIFY(qFuzzyCompare(s7.avgRttMs, 15.0));
            QCOMPARE(s7.maxRttMs, qint64(18));
            QCOMPARE(s7.totalRequests, quint64(2));
            QCOMPARE(s7.failedRequests, quint64(0));
            QCOMPARE(s7.blocks.size(), 1);
            QCOMPARE(s7.blocks.first().key, QStringLiteral("DB1.DBW0"));
            QCOMPARE(s7.health, CommDiagnostics::Health::Healthy);
        }

        // 5. Stream link metrics: RX/TX bytes & frames/sec on tickRates() + rejectedFrames.
        FakeLink streamLink;
        ctx.hub()->addLink(&streamLink, QStringLiteral("stream1"));
        clockMs = 4000;
        diag->tickRates(); // Establish exact 1000 ms rate window baseline.

        streamLink.inject(QByteArrayLiteral("hello=1\n")); // 8 bytes
        clockMs = 4250;
        streamLink.inject(QByteArrayLiteral("world=22\n")); // 9 bytes
        QVERIFY(streamLink.send(QByteArrayLiteral("PING\n"))); // 5 bytes

        clockMs = 5000;
        diag->tickRates();
        {
            const auto st = findConn(QStringLiteral("stream1"));
            QCOMPARE(st.rxTotalFrames, quint64(2));
            QCOMPARE(st.rxTotalBytes, quint64(17));
            QCOMPARE(st.txTotalFrames, quint64(1));
            QCOMPARE(st.txTotalBytes, quint64(5));
            QVERIFY(qFuzzyCompare(st.rxFramesPerSec, 2.0));
            QVERIFY(qFuzzyCompare(st.rxBytesPerSec, 17.0));
            QVERIFY(qFuzzyCompare(st.txFramesPerSec, 1.0));
            QVERIFY(qFuzzyCompare(st.txBytesPerSec, 5.0));
            QCOMPARE(st.lastInterPacketMs, qint64(250));
            QCOMPARE(st.health, CommDiagnostics::Health::Healthy);
        }

        emit ctx.hub()->frameRejected(FrameNotice{FrameNotice::Reason::Checksum, QByteArray(8, '\0'), 8, 8},
                                      streamLink.dataSource());
        {
            const auto st = findConn(QStringLiteral("stream1"));
            QCOMPARE(st.rejectedFrames, quint64(1));
            QVERIFY(!st.lastError.isEmpty());
            QCOMPARE(st.health, CommDiagnostics::Health::Slow);
        }

        // 6. CSV export text and UTF-8 BOM file write.
        const QString csvText = diag->exportCsvText();
        QVERIFY(csvText.contains(QStringLiteral("mb1")));
        QVERIFY(csvText.contains(QStringLiteral("s7_1")));
        QVERIFY(csvText.contains(QStringLiteral("stream1")));
        QVERIFY(csvText.contains(QStringLiteral("FC3")));
        QVERIFY(csvText.contains(QStringLiteral("DB1.DBW0")));
        QVERIFY(csvText.contains(QStringLiteral("27.5")));
        QVERIFY(csvText.contains(QString::number(jitter.p95Ms, 'f', 1)));
        QVERIFY(csvText.contains(QStringLiteral("50.0")));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString csvPath = dir.filePath(QStringLiteral("comm_diag.csv"));
        QString saveError;
        QVERIFY2(diag->saveCsv(csvPath, &saveError), qPrintable(saveError));

        QFile csvFile(csvPath);
        QVERIFY(csvFile.open(QIODevice::ReadOnly));
        const QByteArray rawCsv = csvFile.readAll();
        QVERIFY(rawCsv.startsWith(QByteArray("\xEF\xBB\xBF", 3)));
        QCOMPARE(rawCsv.mid(3), csvText.toUtf8());
    }

    void pointSimulatorWaveformsFaultsWriteIsolationAndPlayerBoundary()
    {
        QJsonObject plcProps{{"defaultParser", "modbus_tcp"},
                             {"modbusPeriod", 60000},
                             {"slaveHrCount", 16},
                             {"slaveInit", "hr0=10\nhr1=20"}};
        QJsonObject setpointPt = modbusPoint(QStringLiteral("setpoint"), QStringLiteral("plc"), 0);
        {
            QJsonObject b = setpointPt.value(QStringLiteral("binding")).toObject();
            b.insert(QStringLiteral("mbWriteFunc"), 6);
            b.insert(QStringLiteral("mbAccess"), QStringLiteral("RW"));
            b.insert(QStringLiteral("mbPeriod"), 60000);
            setpointPt.insert(QStringLiteral("binding"), b);
        }
        QJsonObject tempPt = modbusPoint(QStringLiteral("temp"), QStringLiteral("plc"), 1);
        {
            QJsonObject b = tempPt.value(QStringLiteral("binding")).toObject();
            b.insert(QStringLiteral("mbPeriod"), 60000);
            tempPt.insert(QStringLiteral("binding"), b);
        }

        QJsonArray points;
        points.append(setpointPt);
        points.append(tempPt);
        points.append(QJsonObject{{"name", "delta"}, {"expression", "T[\"temp\"] - T[\"setpoint\"]"}});
        points.append(parameter(QStringLiteral("mode"), 0));

        Project project;
        project.appName = QStringLiteral("SimBoundaryApp");
        QJsonArray widgets;
        widgets.append(tcpCard("plc", 0, plcProps));
        project.widgets = widgets;
        project.logic = QJsonObject{{"points", points}};

        RuntimeSurface surface;
        surface.build(project);
        auto *context = surface.context();
        auto *data = context->projectData();
        auto *sim = context->pointSimulator();
        QVERIFY(context && data && sim);

        // Reconfigure simulator with empty storageKey to avoid touching QSettings.
        sim->configureProject(project.logic, {});
        qint64 simMs = 0;
        sim->setClock([&] { return simMs; });
        context->setClock([&] { return simMs; });

        // Wire a real ModbusSlave over FakeLink and verify baseline live read completes.
        ModbusSlave remoteSlave({1}, ModbusSlaveStore::fromProperties(plcProps));
        FakeLink wireLink;
        QVERIFY(wireLink.setParser(QStringLiteral("modbus_tcp"), {}));
        connect(&wireLink, &Link::bytesSent, &wireLink, [&](const QByteArray &adu) {
            wireLink.inject(remoteSlave.request(ModbusFraming::Tcp, adu).reply);
        }, Qt::QueuedConnection);
        context->hub()->addLink(&wireLink, QStringLiteral("plc"));
        QTRY_COMPARE(data->sample(QStringLiteral("setpoint")).value.toDouble(), 10.0);
        QTRY_COMPARE(data->sample(QStringLiteral("temp")).value.toDouble(), 20.0);

        sim->setRunning(true);

        // 1. Manual waveform.
        PointSimulator::ChannelConfig manualCfg;
        manualCfg.mode = PointSimulator::Mode::Manual;
        manualCfg.manualValue = 25.0;
        sim->setChannel(QStringLiteral("setpoint"), manualCfg);
        QCOMPARE(data->sample(QStringLiteral("setpoint")).value.toDouble(), 25.0);

        // 2. Sine waveform at t = 0, T/4, T/2, 3T/4 + derived point delta.
        PointSimulator::ChannelConfig sineCfg;
        sineCfg.mode = PointSimulator::Mode::Sine;
        sineCfg.center = 50.0;
        sineCfg.amplitude = 20.0;
        sineCfg.periodMs = 4000;
        sineCfg.phaseDeg = 0.0;
        sineCfg.decimals = 2;
        simMs = 0;
        sim->setChannel(QStringLiteral("temp"), sineCfg);
        QVERIFY(qFuzzyCompare(data->sample(QStringLiteral("temp")).value.toDouble(), 50.0));
        QVERIFY(qFuzzyCompare(data->sample(QStringLiteral("delta")).value.toDouble(), 25.0));

        simMs = 1000; // T/4 -> center + amplitude
        sim->stepSimulation();
        QVERIFY(qFuzzyCompare(data->sample(QStringLiteral("temp")).value.toDouble(), 70.0));
        QVERIFY(qFuzzyCompare(data->sample(QStringLiteral("delta")).value.toDouble(), 45.0));

        simMs = 2000; // T/2 -> center
        sim->stepSimulation();
        QVERIFY(qFuzzyCompare(data->sample(QStringLiteral("temp")).value.toDouble(), 50.0));

        // 3. Ramp waveform.
        PointSimulator::ChannelConfig rampCfg;
        rampCfg.mode = PointSimulator::Mode::Ramp;
        rampCfg.minValue = 10.0;
        rampCfg.maxValue = 110.0;
        rampCfg.periodMs = 1000;
        rampCfg.decimals = 1;
        simMs = 0;
        sim->setChannel(QStringLiteral("temp"), rampCfg);
        QVERIFY(qFuzzyCompare(data->sample(QStringLiteral("temp")).value.toDouble(), 10.0));
        simMs = 250;
        sim->stepSimulation();
        QVERIFY(qFuzzyCompare(data->sample(QStringLiteral("temp")).value.toDouble(), 35.0));
        simMs = 500;
        sim->stepSimulation();
        QVERIFY(qFuzzyCompare(data->sample(QStringLiteral("temp")).value.toDouble(), 60.0));

        // 4. Square waveform (within duty vs outside duty).
        PointSimulator::ChannelConfig sqCfg;
        sqCfg.mode = PointSimulator::Mode::Square;
        sqCfg.minValue = 0.0;
        sqCfg.maxValue = 100.0;
        sqCfg.periodMs = 1000;
        sqCfg.dutyPct = 30.0;
        simMs = 100; // 10% < 30% -> high
        sim->setChannel(QStringLiteral("temp"), sqCfg);
        QCOMPARE(data->sample(QStringLiteral("temp")).value.toDouble(), 100.0);
        simMs = 400; // 40% >= 30% -> low
        sim->stepSimulation();
        QCOMPARE(data->sample(QStringLiteral("temp")).value.toDouble(), 0.0);

        // 5. Random waveform stays within [minValue, maxValue].
        PointSimulator::ChannelConfig randCfg;
        randCfg.mode = PointSimulator::Mode::Random;
        randCfg.minValue = 15.0;
        randCfg.maxValue = 25.0;
        randCfg.stepIntervalMs = 100;
        randCfg.decimals = 2;
        simMs = 0;
        sim->setChannel(QStringLiteral("temp"), randCfg);
        for (int step = 0; step < 5; ++step) {
            simMs = step * 100;
            sim->stepSimulation();
            const double val = data->sample(QStringLiteral("temp")).value.toDouble();
            QVERIFY2(val >= 15.0 && val <= 25.0, qPrintable(QString::number(val)));
        }

        // 6. EnumCycle waveform cycles through enum list.
        PointSimulator::ChannelConfig enumCfg;
        enumCfg.mode = PointSimulator::Mode::EnumCycle;
        enumCfg.enumValues = {QStringLiteral("0"), QStringLiteral("10"), QStringLiteral("RUN")};
        enumCfg.stepIntervalMs = 500;
        simMs = 0;
        sim->setChannel(QStringLiteral("mode"), enumCfg);
        QCOMPARE(data->sample(QStringLiteral("mode")).value.toInt(), 0);
        simMs = 500;
        sim->stepSimulation();
        QCOMPARE(data->sample(QStringLiteral("mode")).value.toInt(), 10);
        simMs = 1000;
        sim->stepSimulation();
        QCOMPARE(data->sample(QStringLiteral("mode")).value.toString(), QStringLiteral("RUN"));
        simMs = 1500;
        sim->stepSimulation();
        QCOMPARE(data->sample(QStringLiteral("mode")).value.toInt(), 0);

        // 7. Quality fault injection & clear.
        PointSimulator::ChannelConfig tempManual;
        tempManual.mode = PointSimulator::Mode::Manual;
        tempManual.manualValue = 42.0;
        sim->setChannel(QStringLiteral("temp"), tempManual);
        QCOMPARE(data->sample(QStringLiteral("temp")).quality, DataQuality::Current);

        sim->injectQualityFault(QStringLiteral("temp"), DataQuality::Old, QStringLiteral("stale test"));
        QCOMPARE(data->sample(QStringLiteral("temp")).quality, DataQuality::Old);

        sim->clearQualityFault(QStringLiteral("temp"));
        QCOMPARE(data->sample(QStringLiteral("temp")).quality, DataQuality::Current);
        QCOMPARE(data->sample(QStringLiteral("temp")).value.toDouble(), 42.0);

        // 8. Spike injection & deterministic auto-recovery after durationMs.
        simMs = 5000;
        sim->injectSpike(QStringLiteral("temp"), 999.0, 500);
        QCOMPARE(data->sample(QStringLiteral("temp")).value.toDouble(), 999.0);
        QCOMPARE(data->sample(QStringLiteral("delta")).value.toDouble(), 974.0);

        simMs = 5499;
        sim->stepSimulation();
        QCOMPARE(data->sample(QStringLiteral("temp")).value.toDouble(), 999.0);

        simMs = 5500;
        sim->stepSimulation();
        QCOMPARE(data->sample(QStringLiteral("temp")).value.toDouble(), 42.0);
        QCOMPARE(data->sample(QStringLiteral("delta")).value.toDouble(), 17.0);

        // 9. Hardware Write Isolation + loopback to Manual simulated point + bypass when disabled/stopped.
        QVERIFY(sim->isWriteIsolationEnabled());
        QVERIFY(sim->loopbackWritesToManualPoints());
        QVERIFY(sim->shouldIsolateHardwareWrites());

        const auto makeWriteHr0 = [](int value) {
            EncodedCommand cmd;
            cmd.kind = EncodedCommand::Kind::Modbus;
            cmd.route = DataRoute{QStringLiteral("plc"), {}};
            cmd.modbus.slave = 1;
            cmd.modbus.func = 6;
            cmd.modbus.address = 0;
            cmd.modbus.value = value;
            return CommandResult::ok(std::move(cmd));
        };

        QSignalSpy isolatedSpy(context, &RuntimeContext::writeIsolated);
        wireLink.sent.clear();
        QVERIFY(!context->send(makeWriteHr0(77)));
        QCOMPARE(isolatedSpy.count(), 1);
        QVERIFY(wireLink.sent.isEmpty());
        QCOMPARE(remoteSlave.store().value(QStringLiteral("hr"), 0), quint16(10));
        // Loopback updated the Manual simulated setpoint and derived delta!
        QCOMPARE(data->sample(QStringLiteral("setpoint")).value.toDouble(), 77.0);
        QCOMPARE(sim->channel(QStringLiteral("setpoint")).manualValue.toDouble(), 77.0);
        QCOMPARE(data->sample(QStringLiteral("delta")).value.toDouble(), -35.0);

        // Disabling write isolation lets outbound writes reach the wire link and real slave.
        sim->setWriteIsolationEnabled(false);
        QVERIFY(!sim->shouldIsolateHardwareWrites());
        wireLink.sent.clear();
        QVERIFY(context->send(makeWriteHr0(88)));
        QCOMPARE(isolatedSpy.count(), 1);
        QVERIFY(!wireLink.sent.isEmpty());
        QTRY_COMPARE(remoteSlave.store().value(QStringLiteral("hr"), 0), quint16(88));

        // Re-enabling write isolation then stopping all simulations also allows normal hardware writes.
        sim->setWriteIsolationEnabled(true);
        sim->stopAll();
        QVERIFY(!sim->hasActiveSimulations());
        QVERIFY(!sim->shouldIsolateHardwareWrites());
        wireLink.sent.clear();
        QVERIFY(context->send(makeWriteHr0(99)));
        QCOMPARE(isolatedSpy.count(), 1);
        QTRY_COMPARE(remoteSlave.store().value(QStringLiteral("hr"), 0), quint16(99));

        surface.clear();

        // 10. PlayerWindow boundary: has Comm Diagnostics button, MUST NOT expose any Point Simulator button.
        PlayerWindow player(project, nullptr, false);
        QVERIFY(player.findChild<QPushButton *>(QStringLiteral("playerCommDiagnosticsButton")) != nullptr);
        for (const QAbstractButton *btn : player.findChildren<QAbstractButton *>()) {
            const QString obj = btn->objectName();
            const QString txt = btn->text();
            QVERIFY2(!obj.contains(QStringLiteral("simulator"), Qt::CaseInsensitive), qPrintable(obj));
            QVERIFY2(!txt.contains(QStringLiteral("模拟")), qPrintable(txt));
            QVERIFY2(!txt.contains(QStringLiteral("Simulator"), Qt::CaseInsensitive), qPrintable(txt));
        }
    }

    void dataTableSelectionTsvSearchFreezeWidthsAndSafeSort()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString projPath = dir.filePath(QStringLiteral("dt_prefs_test.uidp"));
        {
            QFile f(projPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{}");
        }

        Project project;
        project.filePath = projPath;
        RuntimeContext context;
        context.configureData(project);
        context.setActive(true);

        QJsonArray cols;
        cols.append(QJsonObject{{"field", "@time"}, {"label", "时间"}});
        cols.append(QJsonObject{{"field", "name"}, {"label", "名称"}});
        cols.append(QJsonObject{{"field", "value"}, {"label", "数值"}});

        const QJsonObject logProps{{"recordMode", "逐行记录"}, {"maxRows", 100}, {"recordColumns", cols}};
        std::unique_ptr<HmiWidget> widget(createHmiWidget(QStringLiteral("DataTable"), logProps));
        auto *dt = dynamic_cast<DataTableWidget *>(widget.get());
        QVERIFY(dt);
        context.registerWidget(QStringLiteral("dtLog"), widget.get());
        widget->resize(560, 280);
        widget->attach(&context);
        widget->show();
        QCoreApplication::processEvents();

        auto *table = widget->findChild<QTableWidget *>();
        auto *jumpLatest = widget->findChild<QAbstractButton *>(QStringLiteral("tableJumpLatest"));
        auto *frozenView = widget->findChild<QTableView *>(QStringLiteral("tableFrozenColumn"));
        QVERIFY(table && jumpLatest && frozenView);

        // Feed 4 rows with numeric strings & text.
        emit context.hub()->messageReceived({{"name", "PumpA"}, {"value", "10"}}, {});
        emit context.hub()->messageReceived({{"name", "ValveB"}, {"value", "2"}}, {});
        emit context.hub()->messageReceived({{"name", "SensorC"}, {"value", "100"}}, {});
        emit context.hub()->messageReceived({{"name", "MotorD"}, {"value", "3.5"}}, {});
        QTRY_COMPARE(table->rowCount(), 4);

        // 1. TSV copy (with & without headers + clipboard + hidden rows excluded).
        table->clearSelection();
        table->setRangeSelected(QTableWidgetSelectionRange(0, 1, 1, 2), true);
        QCOMPARE(dt->selectedTsv(false), QStringLiteral("PumpA\t10\nValveB\t2"));
        QCOMPARE(dt->selectedTsv(true), QStringLiteral("名称\t数值\nPumpA\t10\nValveB\t2"));
        dt->copySelectionToClipboard(true);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("名称\t数值\nPumpA\t10\nValveB\t2"));

        table->clearSelection();
        table->setRangeSelected(QTableWidgetSelectionRange(0, 1, 2, 2), true);
        dt->setSearchText(QStringLiteral("Pump"));
        QCOMPARE(dt->visibleMatchCount(), 1);
        QCOMPARE(dt->selectedTsv(false), QStringLiteral("PumpA\t10"));

        // 2. Search filter preserves full live buffer for rows arriving while filtered.
        emit context.hub()->messageReceived({{"name", "PumpB"}, {"value", "25"}}, {});
        emit context.hub()->messageReceived({{"name", "ValveC"}, {"value", "8"}}, {});
        QTRY_COMPARE(table->rowCount(), 6);
        QCOMPARE(dt->visibleMatchCount(), 2);

        dt->setSearchText(QString());
        QCOMPARE(dt->visibleMatchCount(), 6);

        // 3. Freeze first column toggles tableFrozenColumn visibility and column hiding.
        QVERIFY(!dt->isFirstColumnFrozen());
        QVERIFY(frozenView->isHidden());
        dt->setFirstColumnFrozen(true);
        QVERIFY(dt->isFirstColumnFrozen());
        QVERIFY(frozenView->isVisible());
        QVERIFY(!frozenView->isColumnHidden(0));
        QVERIFY(frozenView->isColumnHidden(1));
        QVERIFY(frozenView->isColumnHidden(2));

        dt->setFirstColumnFrozen(false);
        QVERIFY(!dt->isFirstColumnFrozen());
        QVERIFY(frozenView->isHidden());

        // 4. Column width persistence across detach/re-attach, schema change, and resetColumnWidths().
        const int defaultCol1Width = table->columnWidth(1);
        QVERIFY(defaultCol1Width > 0);
        const int customCol1Width = defaultCol1Width + 84;
        table->horizontalHeader()->resizeSection(1, customCol1Width);
        QCOMPARE(table->columnWidth(1), customCol1Width);

        widget->detach(); // Flushes pending column width save synchronously.
        table->horizontalHeader()->resizeSection(1, defaultCol1Width);
        QCOMPARE(table->columnWidth(1), defaultCol1Width);
        widget->attach(&context);
        QCOMPARE(table->columnWidth(1), customCol1Width);

        // Changing recordColumns changes the preference key so old widths no longer apply.
        QJsonArray altCols;
        altCols.append(QJsonObject{{"field", "@time"}, {"label", "时间"}});
        altCols.append(QJsonObject{{"field", "device"}, {"label", "设备"}});
        altCols.append(QJsonObject{{"field", "value"}, {"label", "数值"}});
        widget->setProperties(QJsonObject{{"recordMode", "逐行记录"}, {"maxRows", 100}, {"recordColumns", altCols}});
        QCOMPARE(table->columnWidth(1), defaultCol1Width);

        // Restore original columns -> saved custom width re-applies; resetColumnWidths() restores default.
        widget->setProperties(logProps);
        QCOMPARE(table->columnWidth(1), customCol1Width);
        dt->resetColumnWidths();
        QCOMPARE(table->columnWidth(1), defaultCol1Width);
        widget->detach();
        widget->attach(&context);
        QCOMPARE(table->columnWidth(1), defaultCol1Width);

        // 5. Safe streaming sort: numeric order, frozen review buffer, (+3) jump button, chronological restore.
        emit context.hub()->messageReceived({{"name", "PumpA"}, {"value", "10"}}, {});
        emit context.hub()->messageReceived({{"name", "ValveB"}, {"value", "2"}}, {});
        emit context.hub()->messageReceived({{"name", "SensorC"}, {"value", "100"}}, {});
        emit context.hub()->messageReceived({{"name", "MotorD"}, {"value", "3.5"}}, {});
        QTRY_COMPARE(table->rowCount(), 4);

        emit table->horizontalHeader()->sectionClicked(2); // Sort ascending on numeric "value" column.
        QVERIFY(table->horizontalHeader()->isSortIndicatorShown());
        QCOMPARE(table->horizontalHeader()->sortIndicatorSection(), 2);
        QCOMPARE(table->horizontalHeader()->sortIndicatorOrder(), Qt::AscendingOrder);
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("2"));
        QCOMPARE(table->item(1, 2)->text(), QStringLiteral("3.5"));
        QCOMPARE(table->item(2, 2)->text(), QStringLiteral("10"));
        QCOMPARE(table->item(3, 2)->text(), QStringLiteral("100"));
        QVERIFY(!jumpLatest->isHidden());

        // Stream 3 new live rows while sorted -> table stays frozen in sorted order & button shows (+3).
        emit context.hub()->messageReceived({{"name", "New1"}, {"value", "1"}}, {});
        emit context.hub()->messageReceived({{"name", "New2"}, {"value", "50"}}, {});
        emit context.hub()->messageReceived({{"name", "New3"}, {"value", "5"}}, {});
        QTRY_VERIFY(jumpLatest->text().contains(QStringLiteral("(+3)")));
        QCOMPARE(table->rowCount(), 4);
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("2"));
        QCOMPARE(table->item(3, 2)->text(), QStringLiteral("100"));

        // Click tableJumpLatest -> clears sort indicator and restores all 7 rows in chronological arrival order.
        jumpLatest->click();
        QVERIFY(!table->horizontalHeader()->isSortIndicatorShown());
        QVERIFY(jumpLatest->isHidden());
        QCOMPARE(table->rowCount(), 7);
        const QStringList expectedChronological{QStringLiteral("10"), QStringLiteral("2"), QStringLiteral("100"),
                                                QStringLiteral("3.5"), QStringLiteral("1"), QStringLiteral("50"),
                                                QStringLiteral("5")};
        for (int r = 0; r < expectedChronological.size(); ++r)
            QCOMPARE(table->item(r, 2)->text(), expectedChronological.at(r));

        // 6. 最新一帧 mode: numeric sort, search filter, and TSV copy.
        std::unique_ptr<HmiWidget> frameWidget(
            createHmiWidget(QStringLiteral("DataTable"), QJsonObject{{"recordMode", "最新一帧"}}));
        auto *frameDt = dynamic_cast<DataTableWidget *>(frameWidget.get());
        QVERIFY(frameDt);
        frameWidget->resize(420, 240);
        frameWidget->attach(&context);
        frameWidget->show();
        auto *frameTable = frameWidget->findChild<QTableWidget *>();
        QVERIFY(frameTable);

        emit context.hub()->messageReceived(
            {{"alpha", "10"}, {"beta", "2"}, {"gamma", "100"}, {"delta", "3.5"}}, {});
        QTRY_COMPARE(frameTable->rowCount(), 4);

        frameDt->setSearchText(QStringLiteral("beta"));
        QCOMPARE(frameDt->visibleMatchCount(), 1);
        frameDt->setSearchText(QString());
        QCOMPARE(frameDt->visibleMatchCount(), 4);

        emit frameTable->horizontalHeader()->sectionClicked(1);
        QCOMPARE(frameTable->item(0, 1)->text(), QStringLiteral("2"));
        QCOMPARE(frameTable->item(1, 1)->text(), QStringLiteral("3.5"));
        QCOMPARE(frameTable->item(2, 1)->text(), QStringLiteral("10"));
        QCOMPARE(frameTable->item(3, 1)->text(), QStringLiteral("100"));

        frameTable->clearSelection();
        frameTable->setRangeSelected(QTableWidgetSelectionRange(0, 0, 1, 1), true);
        QCOMPARE(frameDt->selectedTsv(true), QStringLiteral("字段\t值\nbeta\t2\ndelta\t3.5"));

        // New frame keeps active numeric sort.
        emit context.hub()->messageReceived(
            {{"alpha", "20"}, {"beta", "1"}, {"gamma", "50"}, {"delta", "5"}}, {});
        QTRY_COMPARE(frameTable->item(0, 1)->text(), QStringLiteral("1"));
        QCOMPARE(frameTable->item(1, 1)->text(), QStringLiteral("5"));
        QCOMPARE(frameTable->item(2, 1)->text(), QStringLiteral("20"));
        QCOMPARE(frameTable->item(3, 1)->text(), QStringLiteral("50"));
    }

    void historyStoreWalQueriesDownsamplingCsvAndConnectionCleanup()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("history_test.sqlite"));

        // 1. Session 1: WAL mode open, multi-point numeric + text/non-numeric + quality + RFC 4180 chars.
        HistoryStore store;
        QString err;
        const qint64 s1Start = 1700000000000LL;
        QVERIFY2(store.openSession(dbPath, QStringLiteral("TestProj"), QStringLiteral("周期记录"), s1Start,
                                   QStringLiteral("session-1"), &err),
                 qPrintable(err));
        QVERIFY(store.isOpen());
        const qint64 s1Id = store.activeSessionId();
        QVERIFY(s1Id > 0);
        QCOMPARE(store.activeDbPath(), dbPath);

        const qint64 t1 = s1Start + 1000;
        const qint64 t2 = s1Start + 2000;
        const qint64 t3 = s1Start + 3000;
        const qint64 t4 = s1Start + 4000;

        QList<HistorySample> s1Batch;
        s1Batch.append({t1, QStringLiteral("temp"), 20.5, QString(), int(DataQuality::Current)});
        s1Batch.append({t1, QStringLiteral("pressure"), 101.3, QStringLiteral("101.3"), int(DataQuality::Current)});
        s1Batch.append({t1, QStringLiteral("status"), std::nullopt, QStringLiteral("OK,ready"),
                        int(DataQuality::Current)});
        s1Batch.append({t2, QStringLiteral("temp"), 21.0, QString(), int(DataQuality::Old)});
        s1Batch.append({t2, QStringLiteral("status"), std::nullopt, QStringLiteral("say \"hi\""),
                        int(DataQuality::Current)});
        s1Batch.append({t3, QStringLiteral("pressure"), 102.7, QStringLiteral("102.7"), int(DataQuality::Current)});
        s1Batch.append({t3, QStringLiteral("status"), std::nullopt, QStringLiteral("line1\nline2"),
                        int(DataQuality::Invalid)});
        s1Batch.append({t4, QStringLiteral("temp"), 22.25, QString(), int(DataQuality::Current)});

        store.enqueueSamples(s1Batch);
        store.flush();
        QCOMPARE(store.writtenSamples(), quint64(s1Batch.size()));

        const qint64 s1End = s1Start + 5000;
        store.closeSession(s1End);
        QVERIFY(!store.isOpen());
        QCOMPARE(store.activeSessionId(), qint64(0));
        QVERIFY(QFileInfo::exists(dbPath));

        // 2. Session 2: >1000 samples with a sharp positive spike and sharp negative trough for min/max buckets.
        const qint64 s2Start = 1700001000000LL;
        QVERIFY2(store.openSession(dbPath, QStringLiteral("TestProj"), QStringLiteral("变化触发"), s2Start,
                                   QStringLiteral("dense-spike"), &err),
                 qPrintable(err));
        const qint64 s2Id = store.activeSessionId();
        QVERIFY(s2Id > s1Id);

        constexpr int kDenseCount = 1200;
        constexpr int kSpikeIdx = 357;
        constexpr int kTroughIdx = 742;
        constexpr double kSpikeVal = 9999.5;
        constexpr double kTroughVal = -8888.25;
        const qint64 spikeTs = s2Start + qint64(kSpikeIdx) * 100;
        const qint64 troughTs = s2Start + qint64(kTroughIdx) * 100;

        QList<HistorySample> densePartA;
        QList<HistorySample> densePartB;
        densePartA.reserve(600);
        densePartB.reserve(600);
        for (int i = 0; i < kDenseCount; ++i) {
            double val = 10.0 + std::sin(double(i) * 0.05) * 5.0;
            if (i == kSpikeIdx) {
                val = kSpikeVal;
            } else if (i == kTroughIdx) {
                val = kTroughVal;
            }
            HistorySample sample{s2Start + qint64(i) * 100, QStringLiteral("signal"), val, QString(),
                                 int(DataQuality::Current)};
            if (i < 600) {
                densePartA.append(std::move(sample));
            } else {
                densePartB.append(std::move(sample));
            }
        }
        store.enqueueSamples(std::move(densePartA));
        store.enqueueSamples(std::move(densePartB));
        store.flush();
        QCOMPARE(store.writtenSamples(), quint64(kDenseCount));
        const qint64 s2End = s2Start + qint64(kDenseCount) * 100;
        store.closeSession(s2End);
        QVERIFY(!store.isOpen());

        // 3. Verify listSessions, listSessionPoints, sessionTimeBounds.
        const QList<HistorySession> sessions = HistoryStore::listSessions(dbPath, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(sessions.size(), 2);
        QCOMPARE(sessions.at(0).id, s2Id);
        QCOMPARE(sessions.at(0).projectName, QStringLiteral("TestProj"));
        QCOMPARE(sessions.at(0).startedAtMs, s2Start);
        QCOMPARE(sessions.at(0).endedAtMs, s2End);
        QCOMPARE(sessions.at(0).mode, QStringLiteral("变化触发"));
        QCOMPARE(sessions.at(0).note, QStringLiteral("dense-spike"));
        QCOMPARE(sessions.at(0).sampleCount, qint64(kDenseCount));

        QCOMPARE(sessions.at(1).id, s1Id);
        QCOMPARE(sessions.at(1).startedAtMs, s1Start);
        QCOMPARE(sessions.at(1).endedAtMs, s1End);
        QCOMPARE(sessions.at(1).mode, QStringLiteral("周期记录"));
        QCOMPARE(sessions.at(1).note, QStringLiteral("session-1"));
        QCOMPARE(sessions.at(1).sampleCount, qint64(s1Batch.size()));

        const QStringList s1Points = HistoryStore::listSessionPoints(dbPath, s1Id, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(s1Points, (QStringList{QStringLiteral("pressure"), QStringLiteral("status"), QStringLiteral("temp")}));

        const QStringList s2Points = HistoryStore::listSessionPoints(dbPath, s2Id, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(s2Points, (QStringList{QStringLiteral("signal")}));

        const auto s1Bounds = HistoryStore::sessionTimeBounds(dbPath, s1Id, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(s1Bounds.first, t1);
        QCOMPARE(s1Bounds.second, t4);

        const auto s2Bounds = HistoryStore::sessionTimeBounds(dbPath, s2Id, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(s2Bounds.first, s2Start);
        QCOMPARE(s2Bounds.second, s2Start + qint64(kDenseCount - 1) * 100);

        // 4. Verify querySeries exact path (numeric + non-numeric + time window).
        const QList<HistoryPointSeries> s1Series = HistoryStore::querySeries(
            dbPath, s1Id, {QStringLiteral("temp"), QStringLiteral("status")}, 0, 0, 1000, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(s1Series.size(), 2);
        {
            const auto &temp = s1Series.at(0);
            QCOMPARE(temp.pointName, QStringLiteral("temp"));
            QVERIFY(temp.hasNumeric);
            QCOMPARE(temp.totalSamples, qint64(3));
            QCOMPARE(temp.points.size(), 3);
            QCOMPARE(temp.points.at(0).first, t1);
            QVERIFY(qFuzzyCompare(temp.points.at(0).second, 20.5));
            QCOMPARE(temp.points.at(1).first, t2);
            QVERIFY(qFuzzyCompare(temp.points.at(1).second, 21.0));
            QCOMPARE(temp.points.at(2).first, t4);
            QVERIFY(qFuzzyCompare(temp.points.at(2).second, 22.25));
            QVERIFY(qFuzzyCompare(temp.minValue, 20.5));
            QVERIFY(qFuzzyCompare(temp.maxValue, 22.25));
            QVERIFY(std::abs(temp.avgValue - (20.5 + 21.0 + 22.25) / 3.0) < 1e-9);
        }
        {
            const auto &status = s1Series.at(1);
            QCOMPARE(status.pointName, QStringLiteral("status"));
            QVERIFY(!status.hasNumeric);
            QCOMPARE(status.totalSamples, qint64(3));
            QVERIFY(status.points.isEmpty());
        }

        const QList<HistoryPointSeries> s1Window =
            HistoryStore::querySeries(dbPath, s1Id, {QStringLiteral("temp")}, t2, t3, 1000, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(s1Window.size(), 1);
        QCOMPARE(s1Window.first().totalSamples, qint64(1));
        QCOMPARE(s1Window.first().points.size(), 1);
        QCOMPARE(s1Window.first().points.first().first, t2);
        QVERIFY(qFuzzyCompare(s1Window.first().points.first().second, 21.0));

        // 5. Verify querySeries downsampled min/max bucket path preserves both positive spike and negative trough!
        const QList<HistoryPointSeries> s2Down =
            HistoryStore::querySeries(dbPath, s2Id, {QStringLiteral("signal")}, 0, 0, 100, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(s2Down.size(), 1);
        {
            const auto &sig = s2Down.first();
            QVERIFY(sig.hasNumeric);
            QCOMPARE(sig.totalSamples, qint64(kDenseCount));
            QVERIFY(sig.points.size() > 0 && sig.points.size() <= 200);
            QVERIFY(qFuzzyCompare(sig.maxValue, kSpikeVal));
            QVERIFY(qFuzzyCompare(sig.minValue, kTroughVal));

            bool foundSpike = false;
            bool foundTrough = false;
            qint64 prevTs = std::numeric_limits<qint64>::min();
            for (const auto &pt : sig.points) {
                QVERIFY(pt.first >= prevTs);
                prevTs = pt.first;
                if (pt.first == spikeTs && qFuzzyCompare(pt.second, kSpikeVal)) {
                    foundSpike = true;
                }
                if (pt.first == troughTs && qFuzzyCompare(pt.second, kTroughVal)) {
                    foundTrough = true;
                }
            }
            QVERIFY2(foundSpike, "Downsampled series must preserve sharp positive spike");
            QVERIFY2(foundTrough, "Downsampled series must preserve sharp negative trough");
        }

        // Exact path with maxBuckets = 0 returns all 1200 points.
        const QList<HistoryPointSeries> s2Exact =
            HistoryStore::querySeries(dbPath, s2Id, {QStringLiteral("signal")}, 0, 0, 0, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(s2Exact.size(), 1);
        QCOMPARE(s2Exact.first().points.size(), qsizetype(kDenseCount));

        // 6. Verify queryTableRows (ordering, multi-point grouping at same ts, limit/offset pagination, point filter).
        const QList<HistoryTableRow> allRows = HistoryStore::queryTableRows(dbPath, s1Id, {}, 0, 0, 2000, 0, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(allRows.size(), s1Batch.size());
        // First 3 rows share t1 in insertion order.
        QCOMPARE(allRows.at(0).timestampMs, t1);
        QCOMPARE(allRows.at(0).pointName, QStringLiteral("temp"));
        QCOMPARE(allRows.at(0).displayValue, QStringLiteral("20.5"));
        QCOMPARE(allRows.at(1).timestampMs, t1);
        QCOMPARE(allRows.at(1).pointName, QStringLiteral("pressure"));
        QCOMPARE(allRows.at(1).displayValue, QStringLiteral("101.3"));
        QCOMPARE(allRows.at(2).timestampMs, t1);
        QCOMPARE(allRows.at(2).pointName, QStringLiteral("status"));
        QCOMPARE(allRows.at(2).displayValue, QStringLiteral("OK,ready"));
        QCOMPARE(allRows.at(3).quality, int(DataQuality::Old));
        QCOMPARE(allRows.at(6).quality, int(DataQuality::Invalid));
        QCOMPARE(allRows.at(7).timestampMs, t4);

        const QList<HistoryTableRow> page1 = HistoryStore::queryTableRows(dbPath, s1Id, {}, 0, 0, 3, 0, &err);
        const QList<HistoryTableRow> page2 = HistoryStore::queryTableRows(dbPath, s1Id, {}, 0, 0, 3, 3, &err);
        const QList<HistoryTableRow> page3 = HistoryStore::queryTableRows(dbPath, s1Id, {}, 0, 0, 3, 6, &err);
        QCOMPARE(page1.size(), 3);
        QCOMPARE(page2.size(), 3);
        QCOMPARE(page3.size(), 2);
        QList<HistoryTableRow> combined;
        combined.append(page1);
        combined.append(page2);
        combined.append(page3);
        QCOMPARE(combined.size(), allRows.size());
        for (qsizetype i = 0; i < allRows.size(); ++i) {
            QCOMPARE(combined.at(i).timestampMs, allRows.at(i).timestampMs);
            QCOMPARE(combined.at(i).pointName, allRows.at(i).pointName);
            QCOMPARE(combined.at(i).displayValue, allRows.at(i).displayValue);
            QCOMPARE(combined.at(i).quality, allRows.at(i).quality);
        }

        const QList<HistoryTableRow> filteredRows = HistoryStore::queryTableRows(
            dbPath, s1Id, {QStringLiteral("temp"), QStringLiteral("status")}, 0, 0, 100, 0, &err);
        QCOMPARE(filteredRows.size(), 6);
        for (const auto &row : filteredRows) {
            QVERIFY(row.pointName == QLatin1String("temp") || row.pointName == QLatin1String("status"));
        }

        // 7. Verify exportQueryToCsv rejects invalid sessionId and writes UTF-8 BOM, proper header, and RFC 4180 escaping.
        const QString invalidCsvPath = dir.filePath(QStringLiteral("invalid_session.csv"));
        QVERIFY(!HistoryStore::exportQueryToCsv(dbPath, 0, {}, 0, 0, invalidCsvPath, &err));
        QVERIFY(!err.isEmpty());
        QVERIFY(!QFileInfo::exists(invalidCsvPath));

        const QString csvPath = dir.filePath(QStringLiteral("exported.csv"));
        QVERIFY2(HistoryStore::exportQueryToCsv(dbPath, s1Id, {}, 0, 0, csvPath, &err), qPrintable(err));
        QFile csvFile(csvPath);
        QVERIFY(csvFile.open(QIODevice::ReadOnly));
        const QByteArray rawCsv = csvFile.readAll();
        QVERIFY(rawCsv.startsWith(QByteArray("\xEF\xBB\xBF", 3)));
        const QString csvText = QString::fromUtf8(rawCsv.mid(3));
        QVERIFY(csvText.startsWith(QStringLiteral("时间,数据点,数值,质量\r\n")));
        QVERIFY2(csvText.contains(QStringLiteral(",status,\"OK,ready\",")), qPrintable(csvText));
        QVERIFY2(csvText.contains(QStringLiteral(",status,\"say \"\"hi\"\"\",")), qPrintable(csvText));
        QVERIFY2(csvText.contains(QStringLiteral(",status,\"line1\nline2\",")), qPrintable(csvText));
        QVERIFY(csvText.contains(dataQualityText(DataQuality::Old)));
        QVERIFY(csvText.contains(dataQualityText(DataQuality::Invalid)));

        // 8. Repeated open/query/close leaves zero lingering QSqlDatabase connections.
        for (int round = 0; round < 3; ++round) {
            QVERIFY2(store.openSession(dbPath, QStringLiteral("CleanupProj"), QStringLiteral("周期记录"),
                                       s2End + qint64(round + 1) * 1000, {}, &err),
                     qPrintable(err));
            store.enqueueSamples(
                {{s2End + qint64(round + 1) * 1000 + 10, QStringLiteral("temp"), double(round), {}, 1}});
            store.flush();
            const qint64 sid = store.activeSessionId();
            store.closeSession(s2End + qint64(round + 1) * 1000 + 50);
            QVERIFY(!HistoryStore::listSessions(dbPath, &err).isEmpty());
            QVERIFY(!HistoryStore::queryTableRows(dbPath, sid, {}, 0, 0, 10, 0, &err).isEmpty());
        }
        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void dataRecorderModesRotationPausedWidgetsSettingsAndPlayer()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir rootDir;
        QVERIFY(rootDir.isValid());

        // Helper: verify UTF-8 BOM + header and count non-empty data rows in a CSV volume.
        const auto inspectCsvVolume = [](const QString &path, const QStringList &expectedHeaderFields,
                                         QStringList *outLines = nullptr) -> int {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                return -1;
            }
            const QByteArray raw = file.readAll();
            if (!raw.startsWith(QByteArray("\xEF\xBB\xBF", 3))) {
                return -2;
            }
            const QString text = QString::fromUtf8(raw.mid(3));
            const QStringList lines = text.split(QStringLiteral("\r\n"), Qt::SkipEmptyParts);
            if (lines.isEmpty()) {
                return -3;
            }
            const QString expectedHeader = expectedHeaderFields.join(QLatin1Char(','));
            if (lines.first() != expectedHeader) {
                return -4;
            }
            if (outLines) {
                *outLines = lines;
            }
            return int(lines.size() - 1);
        };

        const QJsonObject logic{
            {"points", QJsonArray{
                           QJsonObject{{"name", "temp"},
                                       {"binding", QJsonObject{{"key", "temp"}, {"sourceCardId", "sensor"}}}},
                           parameter(QStringLiteral("state"), QStringLiteral("IDLE")),
                       }}};
        const QStringList expectedCsvHeader{QStringLiteral("时间"), QStringLiteral("temp"), QStringLiteral("state")};

        ProjectData data;
        data.configure(logic);
        DataRecorder recorder(&data);
        qint64 clockMs = 1710000000000LL;
        recorder.setClock([&] { return clockMs; });
        recorder.configureProject(logic, QStringLiteral("RecTest"), {});

        const auto pushTemp = [&](double val, DataQuality quality = DataQuality::Current) {
            data.setSample(QStringLiteral("temp"), val, DataSource{QStringLiteral("sensor"), 1, {}}, quality);
            data.evaluate();
        };

        // 1. Periodic mode with deterministic setClock + recordNow + flush (SQLite + CSV).
        {
            const QString outDir = rootDir.filePath(QStringLiteral("periodic"));
            DataRecorder::Config cfg;
            cfg.recordAllPoints = true;
            cfg.mode = DataRecorder::Mode::Periodic;
            cfg.intervalMs = 60000; // Keep wall-clock timer far away; drive deterministically via recordNow().
            cfg.enableSqlite = true;
            cfg.enableCsv = true;
            cfg.outputDir = outDir;
            cfg.filePrefix = QStringLiteral("periodic");
            recorder.setConfig(cfg);

            pushTemp(20.0);
            QString err;
            QVERIFY2(recorder.start(&err), qPrintable(err));
            QVERIFY(recorder.isRecording());
            const qint64 sessionId = recorder.status().sessionId;
            QVERIFY(sessionId > 0);

            clockMs += 1000;
            recorder.recordNow();
            pushTemp(25.5);
            clockMs += 1000;
            recorder.recordNow();
            QVERIFY(data.setParameter(QStringLiteral("state"), QStringLiteral("RUN")));
            pushTemp(30.25);
            clockMs += 1000;
            recorder.recordNow();
            recorder.flush();

            const DataRecorder::Status st = recorder.status();
            QCOMPARE(st.recordedRows, quint64(3));
            QCOMPARE(st.recordedSamples, quint64(6));
            QCOMPARE(st.csvVolumeIndex, 1);
            QVERIFY(QFileInfo::exists(st.currentSqlitePath));
            QVERIFY(QFileInfo::exists(st.currentCsvPath));

            // Verify SQLite is already queryable after flush() while session is open in WAL mode.
            const auto rows = HistoryStore::queryTableRows(st.currentSqlitePath, sessionId, {}, 0, 0, 100, 0, &err);
            QVERIFY2(err.isEmpty(), qPrintable(err));
            QCOMPARE(rows.size(), 6);
            QCOMPARE(rows.at(0).pointName, QStringLiteral("temp"));
            QCOMPARE(rows.at(0).displayValue, QStringLiteral("20.0"));
            QCOMPARE(rows.at(5).pointName, QStringLiteral("state"));
            QCOMPARE(rows.at(5).displayValue, QStringLiteral("RUN"));

            QStringList csvLines;
            QCOMPARE(inspectCsvVolume(st.currentCsvPath, expectedCsvHeader, &csvLines), 3);
            QVERIFY(csvLines.at(1).endsWith(QStringLiteral(",20.0,IDLE")));
            QVERIFY(csvLines.at(2).endsWith(QStringLiteral(",25.5,IDLE")));
            QVERIFY(csvLines.at(3).endsWith(QStringLiteral(",30.25,RUN")));

            clockMs += 500;
            recorder.stop();
            QVERIFY(!recorder.isRecording());
            const auto sessions = HistoryStore::listSessions(st.currentSqlitePath, &err);
            QCOMPARE(sessions.size(), 1);
            QCOMPARE(sessions.first().endedAtMs, clockMs);
        }

        // 2. OnChange mode: deadband suppresses noise, records exceeding deadband, quality & text transitions.
        {
            const QString outDir = rootDir.filePath(QStringLiteral("onchange"));
            QVERIFY(data.setParameter(QStringLiteral("state"), QStringLiteral("IDLE")));
            pushTemp(10.0, DataQuality::Current);

            DataRecorder::Config cfg;
            cfg.recordAllPoints = true;
            cfg.mode = DataRecorder::Mode::OnChange;
            cfg.changeDeadband = 0.5;
            cfg.enableSqlite = true;
            cfg.enableCsv = true;
            cfg.outputDir = outDir;
            cfg.filePrefix = QStringLiteral("onchange");
            recorder.setConfig(cfg);

            QString err;
            QVERIFY2(recorder.start(&err), qPrintable(err));
            const qint64 sessionId = recorder.status().sessionId;

            clockMs += 100;
            pushTemp(10.0, DataQuality::Current); // First sample after start -> captured (row 1).
            QCOMPARE(recorder.status().recordedRows, quint64(1));

            clockMs += 100;
            pushTemp(10.3, DataQuality::Current); // |0.3| <= 0.5 -> suppressed.
            QCOMPARE(recorder.status().recordedRows, quint64(1));

            clockMs += 100;
            pushTemp(10.5, DataQuality::Current); // |0.5| <= 0.5 (strictly greater required) -> suppressed.
            QCOMPARE(recorder.status().recordedRows, quint64(1));

            clockMs += 100;
            pushTemp(10.51, DataQuality::Current); // |0.51| > 0.5 -> captured (row 2).
            QCOMPARE(recorder.status().recordedRows, quint64(2));

            clockMs += 100;
            pushTemp(10.51, DataQuality::Old); // Quality transition -> captured (row 3).
            QCOMPARE(recorder.status().recordedRows, quint64(3));

            clockMs += 100;
            pushTemp(10.51, DataQuality::Old); // Same value & quality -> suppressed.
            QCOMPARE(recorder.status().recordedRows, quint64(3));

            clockMs += 100;
            pushTemp(10.51, DataQuality::Current); // Quality recovery -> captured (row 4).
            QCOMPARE(recorder.status().recordedRows, quint64(4));

            clockMs += 100;
            QVERIFY(data.setParameter(QStringLiteral("state"), QStringLiteral("IDLE"))); // Unchanged text -> suppressed.
            QCOMPARE(recorder.status().recordedRows, quint64(4));

            clockMs += 100;
            QVERIFY(data.setParameter(QStringLiteral("state"), QStringLiteral("FAULT"))); // Text change -> captured (row 5).
            QCOMPARE(recorder.status().recordedRows, quint64(5));

            recorder.flush();
            const DataRecorder::Status st = recorder.status();
            QCOMPARE(inspectCsvVolume(st.currentCsvPath, expectedCsvHeader), 5);
            const auto rows = HistoryStore::queryTableRows(st.currentSqlitePath, sessionId, {}, 0, 0, 100, 0, &err);
            QCOMPARE(rows.size(), 10);
            recorder.stop();
        }

        // 3. Condition mode: no capture while false, immediate on rising edge, periodic while true, stops on false.
        {
            const QString outDir = rootDir.filePath(QStringLiteral("condition"));
            pushTemp(30.0);

            DataRecorder::Config cfg;
            cfg.recordAllPoints = true;
            cfg.mode = DataRecorder::Mode::Condition;
            cfg.intervalMs = 60000;
            cfg.triggerCondition = QStringLiteral("T[\"temp\"] > 50");
            cfg.enableSqlite = true;
            cfg.enableCsv = true;
            cfg.outputDir = outDir;
            cfg.filePrefix = QStringLiteral("cond");

            // Syntax error in triggerCondition must be rejected at start().
            DataRecorder::Config badCondCfg = cfg;
            badCondCfg.triggerCondition = QStringLiteral("T[\"temp\" > 50");
            recorder.setConfig(badCondCfg);
            QString badErr;
            QVERIFY(!recorder.start(&badErr));
            QVERIFY(!badErr.isEmpty());

            recorder.setConfig(cfg);

            QString err;
            QVERIFY2(recorder.start(&err), qPrintable(err));
            const qint64 sessionId = recorder.status().sessionId;

            clockMs += 1000;
            recorder.recordNow(); // Condition false -> no capture.
            QCOMPARE(recorder.status().recordedRows, quint64(0));

            clockMs += 1000;
            pushTemp(45.0); // Still false -> no capture.
            QCOMPARE(recorder.status().recordedRows, quint64(0));

            clockMs += 1000;
            pushTemp(55.0); // Rising edge (false -> true) -> immediate capture (row 1).
            QCOMPARE(recorder.status().recordedRows, quint64(1));

            clockMs += 1000;
            pushTemp(60.0); // Already true -> no extra edge capture (still row 1).
            QCOMPARE(recorder.status().recordedRows, quint64(1));

            clockMs += 1000;
            recorder.recordNow(); // Periodic capture while true (row 2).
            clockMs += 1000;
            recorder.recordNow(); // Periodic capture while true (row 3).
            QCOMPARE(recorder.status().recordedRows, quint64(3));

            clockMs += 1000;
            pushTemp(40.0); // Falling edge (true -> false) -> no capture.
            QCOMPARE(recorder.status().recordedRows, quint64(3));

            clockMs += 1000;
            recorder.recordNow(); // Condition false -> stopped capturing.
            QCOMPARE(recorder.status().recordedRows, quint64(3));

            clockMs += 1000;
            pushTemp(52.0); // Second rising edge -> immediate capture (row 4).
            QCOMPARE(recorder.status().recordedRows, quint64(4));

            recorder.flush();
            const DataRecorder::Status st = recorder.status();
            QCOMPARE(inspectCsvVolume(st.currentCsvPath, expectedCsvHeader), 4);
            const auto rows = HistoryStore::queryTableRows(st.currentSqlitePath, sessionId, {}, 0, 0, 100, 0, &err);
            QCOMPARE(rows.size(), 8);
            recorder.stop();
        }

        // 4. CSV auto-rotation for ALL THREE policies: ByRows, BySizeMb, ByDurationMinutes.
        // 4a. ByRows: maxRowsPerFile = 100 -> 105 rows creates 2 volumes (_part001.csv, _part002.csv).
        {
            const QString outDir = rootDir.filePath(QStringLiteral("rot_rows"));
            DataRecorder::Config cfg;
            cfg.recordAllPoints = true;
            cfg.mode = DataRecorder::Mode::Periodic;
            cfg.intervalMs = 60000;
            cfg.enableSqlite = false;
            cfg.enableCsv = true;
            cfg.outputDir = outDir;
            cfg.filePrefix = QStringLiteral("rows");
            cfg.rotation = DataRecorder::RotationPolicy::ByRows;
            cfg.maxRowsPerFile = 100;
            recorder.setConfig(cfg);

            QString err;
            QVERIFY2(recorder.start(&err), qPrintable(err));
            for (int i = 0; i < 105; ++i) {
                clockMs += 100;
                recorder.recordNow();
            }
            recorder.flush();
            QCOMPARE(recorder.status().recordedRows, quint64(105));
            QCOMPARE(recorder.status().csvVolumeIndex, 2);
            recorder.stop();

            const QStringList files = QDir(outDir).entryList({QStringLiteral("rows_*_part*.csv")}, QDir::Files, QDir::Name);
            QCOMPARE(files.size(), 2);
            QVERIFY(files.at(0).endsWith(QStringLiteral("_part001.csv")));
            QVERIFY(files.at(1).endsWith(QStringLiteral("_part002.csv")));
            QCOMPARE(inspectCsvVolume(QDir(outDir).filePath(files.at(0)), expectedCsvHeader), 100);
            QCOMPARE(inspectCsvVolume(QDir(outDir).filePath(files.at(1)), expectedCsvHeader), 5);
        }

        // 4b. BySizeMb using setMaxCsvBytesForTest(...) -> rotates cleanly into 2+ volumes.
        {
            const QString outDir = rootDir.filePath(QStringLiteral("rot_size"));
            const auto resetLimit = qScopeGuard([&] { recorder.setMaxCsvBytesForTest(0); });
            recorder.setMaxCsvBytesForTest(120);

            DataRecorder::Config cfg;
            cfg.recordAllPoints = true;
            cfg.mode = DataRecorder::Mode::Periodic;
            cfg.intervalMs = 60000;
            cfg.enableSqlite = false;
            cfg.enableCsv = true;
            cfg.outputDir = outDir;
            cfg.filePrefix = QStringLiteral("size");
            cfg.rotation = DataRecorder::RotationPolicy::BySizeMb;
            cfg.maxSizeMb = 1;
            recorder.setConfig(cfg);

            QString err;
            QVERIFY2(recorder.start(&err), qPrintable(err));
            for (int i = 0; i < 12; ++i) {
                clockMs += 100;
                recorder.recordNow();
            }
            recorder.flush();
            QVERIFY(recorder.status().csvVolumeIndex >= 2);
            recorder.stop();

            const QStringList files = QDir(outDir).entryList({QStringLiteral("size_*_part*.csv")}, QDir::Files, QDir::Name);
            QCOMPARE(int(files.size()), recorder.status().csvVolumeIndex);
            QVERIFY(files.size() >= 2);
            int totalRows = 0;
            for (const QString &f : files) {
                const int count = inspectCsvVolume(QDir(outDir).filePath(f), expectedCsvHeader);
                QVERIFY(count >= 1);
                totalRows += count;
            }
            QCOMPARE(totalRows, 12);
        }

        // 4c. ByDurationMinutes using injected setClock advancing past maxDurationMinutes * 60000.
        {
            const QString outDir = rootDir.filePath(QStringLiteral("rot_dur"));
            DataRecorder::Config cfg;
            cfg.recordAllPoints = true;
            cfg.mode = DataRecorder::Mode::Periodic;
            cfg.intervalMs = 60000;
            cfg.enableSqlite = false;
            cfg.enableCsv = true;
            cfg.outputDir = outDir;
            cfg.filePrefix = QStringLiteral("dur");
            cfg.rotation = DataRecorder::RotationPolicy::ByDurationMinutes;
            cfg.maxDurationMinutes = 1;
            recorder.setConfig(cfg);

            const qint64 t0 = 1710005000000LL;
            clockMs = t0;
            QString err;
            QVERIFY2(recorder.start(&err), qPrintable(err));

            recorder.recordNow(); // t0 -> vol 1
            clockMs = t0 + 30000;
            recorder.recordNow(); // +30s -> vol 1
            clockMs = t0 + 59999;
            recorder.recordNow(); // +59.999s -> vol 1
            QCOMPARE(recorder.status().csvVolumeIndex, 1);

            clockMs = t0 + 60000;
            recorder.recordNow(); // +60s -> rotates to vol 2
            QCOMPARE(recorder.status().csvVolumeIndex, 2);
            clockMs = t0 + 90000;
            recorder.recordNow(); // +90s -> vol 2
            QCOMPARE(recorder.status().csvVolumeIndex, 2);

            clockMs = t0 + 120000;
            recorder.recordNow(); // +120s -> rotates to vol 3
            QCOMPARE(recorder.status().csvVolumeIndex, 3);

            recorder.flush();
            recorder.stop();

            const QStringList files = QDir(outDir).entryList({QStringLiteral("dur_*_part*.csv")}, QDir::Files, QDir::Name);
            QCOMPARE(files.size(), 3);
            QCOMPARE(inspectCsvVolume(QDir(outDir).filePath(files.at(0)), expectedCsvHeader), 3);
            QCOMPARE(inspectCsvVolume(QDir(outDir).filePath(files.at(1)), expectedCsvHeader), 2);
            QCOMPARE(inspectCsvVolume(QDir(outDir).filePath(files.at(2)), expectedCsvHeader), 1);
        }

        // 5. Recording continues seamlessly when DataTableWidget and RealtimeChartWidget on the same surface are paused.
        {
            Project proj;
            proj.appName = QStringLiteral("PauseIsolationProj");
            proj.logic = QJsonObject{
                {"points", QJsonArray{QJsonObject{
                               {"name", "temp"},
                               {"binding", QJsonObject{{"key", "temp"}, {"sourceCardId", "sensor"}}}}}}};
            QJsonArray dtCols;
            dtCols.append(QJsonObject{{"field", "temp"}, {"label", "Temp"}});
            proj.widgets = {
                QJsonObject{{"id", "sensor"}, {"type", "SerialConfigCard"}},
                QJsonObject{{"id", "dt"},
                            {"type", "DataTable"},
                            {"properties", QJsonObject{{"recordMode", "逐行记录"},
                                                       {"recordSource", "points"},
                                                       {"recordIntervalMs", 0},
                                                       {"recordColumns", dtCols}}}},
                QJsonObject{{"id", "chart"},
                            {"type", "RealtimeChart"},
                            {"properties", QJsonObject{{"curveCount", 1},
                                                       {"_curve_0_name", "Temp"},
                                                       {"_curve_0_parseMode", ParseMode::DataPoint},
                                                       {"_curve_0_key", "temp"}}}}};

            RuntimeSurface surface;
            surface.build(proj);
            FakeLink link;
            surface.context()->hub()->addLink(&link, QStringLiteral("sensor"));

            auto *surfRec = surface.context()->dataRecorder();
            QVERIFY(surfRec);
            qint64 surfClock = 1710010000000LL;
            surfRec->setClock([&] { return surfClock; });
            const QString outDir = rootDir.filePath(QStringLiteral("paused_widgets"));
            DataRecorder::Config cfg;
            cfg.recordAllPoints = true;
            cfg.mode = DataRecorder::Mode::OnChange;
            cfg.enableSqlite = true;
            cfg.enableCsv = true;
            cfg.outputDir = outDir;
            cfg.filePrefix = QStringLiteral("paused");
            surfRec->setConfig(cfg);
            QString err;
            QVERIFY2(surfRec->start(&err), qPrintable(err));
            const qint64 sessionId = surfRec->status().sessionId;

            auto *dtWidget = dynamic_cast<DataTableWidget *>(surface.context()->registeredWidget(QStringLiteral("dt")));
            auto *chartWidget =
                dynamic_cast<RealtimeChartWidget *>(surface.context()->registeredWidget(QStringLiteral("chart")));
            QVERIFY(dtWidget && chartWidget);
            auto *dtTable = dtWidget->findChild<QTableWidget *>();
            auto *dtPause = dtWidget->findChild<QToolButton *>(QStringLiteral("tablePause"));
            auto *chartPause = chartWidget->findChild<QToolButton *>(QStringLiteral("chartPause"));
            QVERIFY(dtTable && dtPause && chartPause);

            // Sample 1 while active.
            surfClock += 100;
            link.inject("temp=20\n");

            // Pause BOTH DataTableWidget (flushes pending row 1 synchronously) and RealtimeChartWidget.
            dtPause->setChecked(true);
            chartPause->setChecked(true);
            QCOMPARE(dtTable->rowCount(), 1);

            // Inject 3 more samples while both widgets are paused.
            surfClock += 100;
            link.inject("temp=30\n");
            surfClock += 100;
            link.inject("temp=40\n");
            surfClock += 100;
            link.inject("temp=50\n");
            QCoreApplication::processEvents();

            // Widgets remained paused at 1 sample each.
            QCOMPARE(dtTable->rowCount(), 1);
            const QString chartExportPath = rootDir.filePath(QStringLiteral("paused_chart.csv"));
            chartWidget->saveHistory(chartExportPath);
            QFile chartExport(chartExportPath);
            QVERIFY(chartExport.open(QIODevice::ReadOnly));
            const QStringList chartExportLines =
                QString::fromUtf8(chartExport.readAll()).split(QStringLiteral("\r\n"), Qt::SkipEmptyParts);
            QCOMPARE(chartExportLines.size(), 2); // Header + 1 sample before pause.

            // DataRecorder captured ALL 4 samples in both SQLite and CSV!
            surfRec->flush();
            const DataRecorder::Status st = surfRec->status();
            QCOMPARE(st.recordedRows, quint64(4));
            const auto rows = HistoryStore::queryTableRows(st.currentSqlitePath, sessionId, {}, 0, 0, 100, 0, &err);
            QCOMPARE(rows.size(), 4);
            QCOMPARE(rows.at(0).displayValue, QStringLiteral("20"));
            QCOMPARE(rows.at(1).displayValue, QStringLiteral("30"));
            QCOMPARE(rows.at(2).displayValue, QStringLiteral("40"));
            QCOMPARE(rows.at(3).displayValue, QStringLiteral("50"));
            QCOMPARE(inspectCsvVolume(st.currentCsvPath, {QStringLiteral("时间"), QStringLiteral("temp")}), 4);

            surfRec->stop();
            surface.clear();
        }

        // 6. QSettings persistence when storageKey is non-empty vs non-collision when storageKey is empty.
        {
            const QString storageKey = QStringLiteral("v12_tst_runtime_recorder_unique_key");
            const QString settingsKey =
                QStringLiteral("dataRecorder/") +
                QString::fromLatin1(QCryptographicHash::hash(storageKey.toUtf8(), QCryptographicHash::Sha256).toHex());
            const auto cleanSettings = qScopeGuard([&] { QSettings().remove(settingsKey); });
            QSettings().remove(settingsKey);

            DataRecorder recA(&data);
            recA.configureProject(logic, QStringLiteral("KeyedProj"), storageKey);
            DataRecorder::Config custom;
            custom.recordAllPoints = false;
            custom.selectedPoints = {QStringLiteral("temp")};
            custom.mode = DataRecorder::Mode::Condition;
            custom.intervalMs = 2500;
            custom.changeDeadband = 1.25;
            custom.triggerCondition = QStringLiteral("T[\"temp\"] > 10");
            custom.enableSqlite = true;
            custom.enableCsv = false;
            custom.filePrefix = QStringLiteral("persisted_rec");
            custom.rotation = DataRecorder::RotationPolicy::ByDurationMinutes;
            custom.maxDurationMinutes = 15;
            recA.setConfig(custom);
            recA.saveToSettings();

            DataRecorder recB(&data);
            recB.configureProject(logic, QStringLiteral("KeyedProj"), storageKey);
            const DataRecorder::Config restored = recB.config();
            QCOMPARE(restored.recordAllPoints, false);
            QCOMPARE(restored.selectedPoints, (QStringList{QStringLiteral("temp")}));
            QCOMPARE(restored.mode, DataRecorder::Mode::Condition);
            QCOMPARE(restored.intervalMs, 2500);
            QVERIFY(qFuzzyCompare(restored.changeDeadband, 1.25));
            QCOMPARE(restored.triggerCondition, QStringLiteral("T[\"temp\"] > 10"));
            QCOMPARE(restored.enableSqlite, true);
            QCOMPARE(restored.enableCsv, false);
            QCOMPARE(restored.filePrefix, QStringLiteral("persisted_rec"));
            QCOMPARE(restored.rotation, DataRecorder::RotationPolicy::ByDurationMinutes);
            QCOMPARE(restored.maxDurationMinutes, 15);

            // Untitled project (empty storageKey) neither loads keyed settings nor collides with other untitled projects.
            DataRecorder recUntitled1(&data);
            recUntitled1.configureProject(logic, QStringLiteral("Untitled1"), {});
            QCOMPARE(recUntitled1.config().mode, DataRecorder::Mode::Periodic);
            QCOMPARE(recUntitled1.config().filePrefix, QStringLiteral("record"));

            DataRecorder::Config untitledCfg = recUntitled1.config();
            untitledCfg.filePrefix = QStringLiteral("untitled_should_not_persist");
            untitledCfg.mode = DataRecorder::Mode::OnChange;
            recUntitled1.setConfig(untitledCfg);
            recUntitled1.saveToSettings();

            DataRecorder recUntitled2(&data);
            recUntitled2.configureProject(logic, QStringLiteral("Untitled2"), {});
            QCOMPARE(recUntitled2.config().mode, DataRecorder::Mode::Periodic);
            QCOMPARE(recUntitled2.config().filePrefix, QStringLiteral("record"));

            // Original keyed settings remain intact.
            DataRecorder recVerify(&data);
            recVerify.configureProject(logic, QStringLiteral("KeyedProj"), storageKey);
            QCOMPARE(recVerify.config().filePrefix, QStringLiteral("persisted_rec"));
        }

        // 7. PlayerWindow with project points exposes playerDataRecorderButton and opens/reuses DataRecorderWindow.
        {
            const auto findRecorderWindows = []() {
                QList<QWidget *> found;
                for (QWidget *w : QApplication::topLevelWidgets()) {
                    if (w && w->objectName() == QLatin1String("dataRecorderWindow")) {
                        found.append(w);
                    }
                }
                return found;
            };

            Project playerProj;
            playerProj.appName = QStringLiteral("PlayerRecApp");
            playerProj.logic = logic;
            PlayerWindow player(playerProj, nullptr, true);
            player.show();
            QCoreApplication::processEvents();

            auto *recBtn = player.findChild<QPushButton *>(QStringLiteral("playerDataRecorderButton"));
            QVERIFY(recBtn);
            QCOMPARE(recBtn->text(), QStringLiteral("数据记录"));

            recBtn->click();
            QCoreApplication::processEvents();
            const QList<QWidget *> afterFirst = findRecorderWindows();
            QCOMPARE(afterFirst.size(), 1);
            QPointer<QWidget> winPtr = afterFirst.first();
            QVERIFY(winPtr && winPtr->isVisible());

            // Second click reuses the same DataRecorderWindow instead of creating a duplicate.
            recBtn->click();
            QCoreApplication::processEvents();
            const QList<QWidget *> afterSecond = findRecorderWindows();
            QCOMPARE(afterSecond.size(), 1);
            QCOMPARE(afterSecond.first(), winPtr.data());

            // Starting/stopping recorder updates playerDataRecorderButton label.
            auto *playerRec = player.surface()->context()->dataRecorder();
            QVERIFY(playerRec);
            playerRec->setClock([&] { return clockMs; });
            DataRecorder::Config pCfg;
            pCfg.outputDir = rootDir.filePath(QStringLiteral("player_rec"));
            pCfg.intervalMs = 60000;
            playerRec->setConfig(pCfg);
            QString err;
            QVERIFY2(playerRec->start(&err), qPrintable(err));
            QCOMPARE(recBtn->text(), QStringLiteral("记录中"));
            playerRec->stop();
            QCOMPARE(recBtn->text(), QStringLiteral("数据记录"));

            // Closing host PlayerWindow cleanly closes DataRecorderWindow.
            player.close();
            QCoreApplication::processEvents();
            QTRY_VERIFY(!winPtr || !winPtr->isVisible());
            if (winPtr) {
                winPtr->close();
                QCoreApplication::processEvents();
            }

            // PlayerWindow without project points does not expose playerDataRecorderButton.
            Project emptyProj;
            emptyProj.appName = QStringLiteral("NoPointsApp");
            PlayerWindow emptyPlayer(emptyProj, nullptr, false);
            QVERIFY(emptyPlayer.findChild<QPushButton *>(QStringLiteral("playerDataRecorderButton")) == nullptr);
        }

        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void realtimeChartTrueTimeAxisFormattingCursorAndPersistence()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString projPath = dir.filePath(QStringLiteral("chart_time_axis_test.uidp"));
        {
            QFile f(projPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{}");
        }

        Project project;
        project.filePath = projPath;
        RuntimeContext context;
        context.configureData(project);
        context.setActive(true);

        const QJsonObject chartProps{{"title", "TimeAxisTest"},
                                     {"displayPoints", 100},
                                     {"curveCount", 2},
                                     {"_curve_0_name", "ChA"},
                                     {"_curve_1_name", "ChB"}};

        std::unique_ptr<HmiWidget> widget(createHmiWidget(QStringLiteral("RealtimeChart"), chartProps));
        auto *chart = dynamic_cast<RealtimeChartWidget *>(widget.get());
        QVERIFY(chart);
        context.registerWidget(QStringLiteral("chartTimeAxis1"), widget.get());
        const QString prefGroup = context.widgetPreferencesGroup(*widget);
        QVERIFY(!prefGroup.isEmpty());
        const auto cleanPrefs = qScopeGuard([&] { QSettings().remove(prefGroup); });
        QSettings().remove(prefGroup);

        widget->resize(520, 340);
        widget->attach(&context);
        widget->show();
        QCoreApplication::processEvents();

        auto *plot = widget->findChild<FluentQt::RealtimePlotWidget *>();
        QLabel *modeLabel = nullptr;
        for (auto *label : widget->findChildren<QLabel *>()) {
            if (label->text() == QStringLiteral("实时")) {
                modeLabel = label;
                break;
            }
        }
        auto *axisCombo = widget->findChild<FluentQt::ComboBox *>(QStringLiteral("chartXAxisMode"));
        QVERIFY(plot && modeLabel && axisCombo);

        const auto flushChartRefresh = [&]() {
            if (auto *timer = chart->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly)) {
                if (timer->isActive()) {
                    QMetaObject::invokeMethod(timer, "timeout");
                }
            }
        };

        const auto clickAndClearCursor = [&](QString *outCursorText) {
            const QPoint center = plot->rect().center();
            QTest::mouseClick(plot, Qt::LeftButton, Qt::NoModifier, center);
            QCoreApplication::processEvents();
            if (outCursorText) {
                *outCursorText = modeLabel->text();
            }
            QTest::mouseDClick(plot, Qt::LeftButton, Qt::NoModifier, center);
            QCoreApplication::processEvents();
            QCOMPARE(modeLabel->text(), QStringLiteral("实时"));
        };

        // 1. Default mode & empty-curve rendering / cursor safety across all three modes.
        QCOMPARE(chart->xAxisMode(), QStringLiteral("采样序号"));
        QCOMPARE(chart->formatXAxisTick(0.0), QStringLiteral("0"));
        QCOMPARE(chart->formatXAxisTick(5.0), QStringLiteral("5"));
        QCOMPARE(chart->formatXAxisTick(1.25), QStringLiteral("1.25"));
        QVERIFY(!widget->grab().isNull());
        QString cursorText;
        clickAndClearCursor(&cursorText);
        QVERIFY(cursorText.contains(QStringLiteral("游标")));

        chart->setXAxisMode(QStringLiteral("相对时间"));
        QCOMPARE(chart->xAxisMode(), QStringLiteral("相对时间"));
        QVERIFY(!widget->grab().isNull());
        clickAndClearCursor(&cursorText);
        QVERIFY(cursorText.contains(QStringLiteral("s")));

        chart->setXAxisMode(QStringLiteral("真实时间"));
        QCOMPARE(chart->xAxisMode(), QStringLiteral("真实时间"));
        QVERIFY(!widget->grab().isNull());
        clickAndClearCursor(&cursorText);
        QVERIFY(cursorText.contains(QLatin1Char(':')));

        // Unknown mode normalizes back to "采样序号".
        chart->setXAxisMode(QStringLiteral("invalid_mode"));
        QCOMPARE(chart->xAxisMode(), QStringLiteral("采样序号"));

        // 2. Single-point curve rendering & cursor safety.
        const qint64 t0 = 1735200000000LL;
        chart->appendSampleAt(0, 25.0, t0);
        chart->setXAxisMode(QStringLiteral("相对时间"));
        QVERIFY(!widget->grab().isNull());
        clickAndClearCursor(&cursorText);
        QVERIFY(cursorText.contains(QStringLiteral("s")));

        chart->setXAxisMode(QStringLiteral("真实时间"));
        QVERIFY(!widget->grab().isNull());
        clickAndClearCursor(&cursorText);
        QVERIFY(cursorText.contains(QLatin1Char(':')) && cursorText.contains(QLatin1Char('.')));

        // 3. Multi-point sub-second / short-span formatting (< 5s span -> HH:mm:ss.zzz and 0.1s relative ticks).
        chart->appendSampleAt(0, 30.0, t0 + 1200);
        chart->appendSampleAt(0, 35.0, t0 + 2500);
        chart->appendSampleAt(1, 12.5, t0 + 500);
        chart->appendSampleAt(1, 18.0, t0 + 2000);
        flushChartRefresh();

        QCOMPARE(chart->xAxisMode(), QStringLiteral("真实时间"));
        QCOMPARE(chart->formatXAxisTick(0.25),
                 QDateTime::fromMSecsSinceEpoch(t0 + 250).toLocalTime().toString(QStringLiteral("HH:mm:ss.zzz")));
        QCOMPARE(chart->formatXAxisTick(2.5),
                 QDateTime::fromMSecsSinceEpoch(t0 + 2500).toLocalTime().toString(QStringLiteral("HH:mm:ss.zzz")));

        chart->setXAxisMode(QStringLiteral("相对时间"));
        QCOMPARE(chart->formatXAxisTick(0.4), QStringLiteral("0.4s"));
        QCOMPARE(chart->formatXAxisTick(1.8), QStringLiteral("1.8s"));
        QCOMPARE(chart->formatXAxisTick(-0.6), QStringLiteral("-0.6s"));
        QCOMPARE(chart->formatXAxisTick(125.0), QStringLiteral("02:05"));
        QCOMPARE(chart->formatXAxisTick(3661.0), QStringLiteral("01:01:01"));
        QCOMPARE(chart->formatXAxisTick(-3661.0), QStringLiteral("-01:01:01"));

        // 4. Longer span (>= 10s -> integer seconds for relative < 60s and HH:mm:ss for wall-clock).
        chart->appendSampleAt(0, 42.0, t0 + 15000);
        chart->appendSampleAt(1, 22.0, t0 + 15000);
        flushChartRefresh();

        QVERIFY(plot->xMinimum() <= 0.01);
        QVERIFY(plot->xMaximum() >= 14.99);
        QCOMPARE(chart->formatXAxisTick(0.0), QStringLiteral("0s"));
        QCOMPARE(chart->formatXAxisTick(12.0), QStringLiteral("12s"));
        QCOMPARE(chart->formatXAxisTick(90.0), QStringLiteral("01:30"));
        QCOMPARE(chart->formatXAxisTick(7325.0), QStringLiteral("02:02:05"));
        QVERIFY(!widget->grab().isNull());
        clickAndClearCursor(&cursorText);
        QVERIFY(cursorText.contains(QStringLiteral("s")));

        chart->setXAxisMode(QStringLiteral("真实时间"));
        QCOMPARE(chart->formatXAxisTick(0.0),
                 QDateTime::fromMSecsSinceEpoch(t0).toLocalTime().toString(QStringLiteral("HH:mm:ss")));
        QCOMPARE(chart->formatXAxisTick(15.0),
                 QDateTime::fromMSecsSinceEpoch(t0 + 15000).toLocalTime().toString(QStringLiteral("HH:mm:ss")));
        QVERIFY(!widget->grab().isNull());
        clickAndClearCursor(&cursorText);
        QVERIFY(cursorText.contains(QLatin1Char(':')) && cursorText.contains(QLatin1Char('.')));

        // 5. View option persistence (rememberViewOption) across detach and new widget attach.
        const int realIdx = axisCombo->findData(QStringLiteral("真实时间"));
        const int relIdx = axisCombo->findData(QStringLiteral("相对时间"));
        QVERIFY(realIdx >= 0 && relIdx >= 0);
        // Trigger user-facing ComboBox change so rememberViewOption saves "xAxisMode".
        axisCombo->setCurrentIndex(relIdx);
        QCOMPARE(chart->xAxisMode(), QStringLiteral("相对时间"));
        axisCombo->setCurrentIndex(realIdx);
        QCOMPARE(chart->xAxisMode(), QStringLiteral("真实时间"));

        widget->detach();

        std::unique_ptr<HmiWidget> reopenedWidget(createHmiWidget(QStringLiteral("RealtimeChart"), chartProps));
        auto *reopenedChart = dynamic_cast<RealtimeChartWidget *>(reopenedWidget.get());
        QVERIFY(reopenedChart);
        context.registerWidget(QStringLiteral("chartTimeAxis1"), reopenedWidget.get());
        reopenedWidget->attach(&context);
        auto *reopenedCombo = reopenedWidget->findChild<FluentQt::ComboBox *>(QStringLiteral("chartXAxisMode"));
        QVERIFY(reopenedCombo);
        QCOMPARE(reopenedChart->xAxisMode(), QStringLiteral("真实时间"));
        QCOMPARE(reopenedCombo->currentData().toString(), QStringLiteral("真实时间"));

        reopenedCombo->setCurrentIndex(reopenedCombo->findData(QStringLiteral("相对时间")));
        reopenedWidget->detach();

        std::unique_ptr<HmiWidget> reopenedWidget2(createHmiWidget(QStringLiteral("RealtimeChart"), chartProps));
        auto *reopenedChart2 = dynamic_cast<RealtimeChartWidget *>(reopenedWidget2.get());
        QVERIFY(reopenedChart2);
        context.registerWidget(QStringLiteral("chartTimeAxis1"), reopenedWidget2.get());
        reopenedWidget2->attach(&context);
        QCOMPARE(reopenedChart2->xAxisMode(), QStringLiteral("相对时间"));
        reopenedWidget2->detach();
    }

    void historyStoreFaultTablesAndCsvExport()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("fault_store.sqlite"));

        const qint64 t0 = 1710100010000LL;
        FaultRecordSummary meta1;
        meta1.projectName = QStringLiteral("FaultStoreProj");
        meta1.triggerAtMs = t0;
        meta1.startAtMs = t0 - 5000;
        meta1.endAtMs = t0 + 3000;
        meta1.triggerSource = QStringLiteral("alm_overtemp");
        meta1.triggerSummary = QStringLiteral("Overtemp fault");

        QList<HistorySample> samples1;
        const auto addSample = [](QList<HistorySample> &dst, qint64 ts, const QString &pt,
                                  std::optional<double> num, const QString &text, int quality) {
            HistorySample s;
            s.timestampMs = ts;
            s.pointName = pt;
            s.numValue = num;
            s.textValue = text;
            s.quality = quality;
            dst.append(std::move(s));
        };
        addSample(samples1, t0 - 4000, QStringLiteral("temp"), 80.0, QStringLiteral("80"),
                  static_cast<int>(DataQuality::Current));
        addSample(samples1, t0 - 4000, QStringLiteral("state"), std::nullopt, QStringLiteral("RUN"),
                  static_cast<int>(DataQuality::Current));
        addSample(samples1, t0, QStringLiteral("temp"), 95.5, QStringLiteral("95.5"),
                  static_cast<int>(DataQuality::Current));
        addSample(samples1, t0, QStringLiteral("state"), std::nullopt, QStringLiteral("TRIP"),
                  static_cast<int>(DataQuality::Current));
        addSample(samples1, t0 + 2000, QStringLiteral("temp"), 88.5, QStringLiteral("88.5"),
                  static_cast<int>(DataQuality::Current));

        QList<FaultEventRow> events1;
        const auto addEvent = [](QList<FaultEventRow> &dst, qint64 ts, FaultEventKind kind, const QString &source,
                                 const QString &summary, const QString &detail) {
            FaultEventRow ev;
            ev.timestampMs = ts;
            ev.kind = kind;
            ev.source = source;
            ev.summary = summary;
            ev.detail = detail;
            dst.append(std::move(ev));
        };
        addEvent(events1, t0 - 2000, FaultEventKind::PacketRx, QStringLiteral("plc1"), QStringLiteral("RX 4 bytes"),
                 QStringLiteral("[4 B] 01 03 00 02"));
        addEvent(events1, t0 - 1000, FaultEventKind::Operation, QStringLiteral("operator"),
                 QStringLiteral("Raise limit"), QStringLiteral("setpoint=90"));
        addEvent(events1, t0, FaultEventKind::Alarm, QStringLiteral("alm_overtemp"), QStringLiteral("L2 Overtemp"),
                 QStringLiteral("temp >= 95"));
        addEvent(events1, t0, FaultEventKind::Trigger, QStringLiteral("alm_overtemp"),
                 QStringLiteral("Overtemp fault"), QStringLiteral("trigger detail"));
        addEvent(events1, t0 + 1500, FaultEventKind::PacketTx, QStringLiteral("plc1"), QStringLiteral("TX 6 bytes"),
                 QStringLiteral("[6 B] 01 06 00 01 00 00"));

        QString err;
        const qint64 faultId1 = HistoryStore::saveFaultCapture(dbPath, meta1, samples1, events1, &err);
        QVERIFY2(faultId1 > 0, qPrintable(err));

        // Save a second later fault capture so ordering and isolated cascade delete are verified.
        FaultRecordSummary meta2;
        meta2.projectName = QStringLiteral("FaultStoreProj");
        meta2.triggerAtMs = t0 + 60000;
        meta2.startAtMs = t0 + 55000;
        meta2.endAtMs = t0 + 65000;
        meta2.triggerSource = QStringLiteral("manual");
        meta2.triggerSummary = QStringLiteral("Manual snapshot");
        QList<HistorySample> samples2;
        addSample(samples2, t0 + 60000, QStringLiteral("temp"), 42.0, QStringLiteral("42"),
                  static_cast<int>(DataQuality::Current));
        QList<FaultEventRow> events2;
        addEvent(events2, t0 + 60000, FaultEventKind::Trigger, QStringLiteral("manual"),
                 QStringLiteral("Manual snapshot"), {});
        const qint64 faultId2 = HistoryStore::saveFaultCapture(dbPath, meta2, samples2, events2, &err);
        QVERIFY2(faultId2 > faultId1, qPrintable(err));

        // listFaultRecords orders by trigger_at_ms DESC, id DESC.
        const QList<FaultRecordSummary> records = HistoryStore::listFaultRecords(dbPath, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(records.size(), 2);
        QCOMPARE(records.at(0).id, faultId2);
        QCOMPARE(records.at(1).id, faultId1);

        // getFaultRecord
        const auto rec1 = HistoryStore::getFaultRecord(dbPath, faultId1, &err);
        QVERIFY2(rec1.has_value(), qPrintable(err));
        QCOMPARE(rec1->id, faultId1);
        QVERIFY(rec1->sessionId > 0);
        QCOMPARE(rec1->projectName, QStringLiteral("FaultStoreProj"));
        QCOMPARE(rec1->triggerAtMs, t0);
        QCOMPARE(rec1->startAtMs, t0 - 5000);
        QCOMPARE(rec1->endAtMs, t0 + 3000);
        QCOMPARE(rec1->triggerSource, QStringLiteral("alm_overtemp"));
        QCOMPARE(rec1->triggerSummary, QStringLiteral("Overtemp fault"));
        QCOMPARE(rec1->pointCount, 2);
        QCOMPARE(rec1->sampleCount, qint64(5));
        QCOMPARE(rec1->eventCount, qint64(5));

        const auto rec2 = HistoryStore::getFaultRecord(dbPath, faultId2, &err);
        QVERIFY2(rec2.has_value(), qPrintable(err));
        QVERIFY(rec2->sessionId > 0);
        QVERIFY(rec2->sessionId != rec1->sessionId);

        // queryFaultEvents
        const QList<FaultEventRow> queriedEvents = HistoryStore::queryFaultEvents(dbPath, faultId1, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(queriedEvents.size(), 5);
        QCOMPARE(queriedEvents.at(0).kind, FaultEventKind::PacketRx);
        QCOMPARE(queriedEvents.at(0).timestampMs, t0 - 2000);
        QCOMPARE(queriedEvents.at(1).kind, FaultEventKind::Operation);
        QCOMPARE(queriedEvents.at(2).kind, FaultEventKind::Alarm);
        QCOMPARE(queriedEvents.at(3).kind, FaultEventKind::Trigger);
        QCOMPARE(queriedEvents.at(4).kind, FaultEventKind::PacketTx);
        QCOMPARE(queriedEvents.at(4).detail, QStringLiteral("[6 B] 01 06 00 01 00 00"));

        // querySeries on backing sessionId
        const QList<HistoryPointSeries> series =
            HistoryStore::querySeries(dbPath, rec1->sessionId, {QStringLiteral("temp")}, 0, 0, 1000, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(series.size(), 1);
        QCOMPARE(series.first().pointName, QStringLiteral("temp"));
        QVERIFY(series.first().hasNumeric);
        QCOMPARE(series.first().points.size(), 3);
        QVERIFY(qFuzzyCompare(series.first().minValue, 80.0));
        QVERIFY(qFuzzyCompare(series.first().maxValue, 95.5));
        QVERIFY(qFuzzyCompare(series.first().avgValue, 88.0));

        // exportFaultToCsv (UTF-8 BOM + waveform & event CSV rows)
        const QString waveCsvPath = dir.filePath(QStringLiteral("fault1_wave.csv"));
        const QString eventsCsvPath = dir.filePath(QStringLiteral("fault1_events.csv"));
        QVERIFY2(HistoryStore::exportFaultToCsv(dbPath, faultId1, waveCsvPath, eventsCsvPath, &err), qPrintable(err));

        const QByteArray bom("\xEF\xBB\xBF", 3);
        {
            QFile wf(waveCsvPath);
            QVERIFY(wf.open(QIODevice::ReadOnly));
            const QByteArray raw = wf.readAll();
            QVERIFY(raw.startsWith(bom));
            const QStringList lines = QString::fromUtf8(raw.mid(3)).split(QStringLiteral("\r\n"), Qt::SkipEmptyParts);
            QCOMPARE(lines.size(), 6); // header + 5 sample rows
            QVERIFY(lines.at(1).contains(QStringLiteral("temp")) || lines.at(1).contains(QStringLiteral("state")));
            QVERIFY(QString::fromUtf8(raw.mid(3)).contains(QStringLiteral("95.5")));
            QVERIFY(QString::fromUtf8(raw.mid(3)).contains(QStringLiteral("TRIP")));
        }
        {
            QFile ef(eventsCsvPath);
            QVERIFY(ef.open(QIODevice::ReadOnly));
            const QByteArray raw = ef.readAll();
            QVERIFY(raw.startsWith(bom));
            const QStringList lines = QString::fromUtf8(raw.mid(3)).split(QStringLiteral("\r\n"), Qt::SkipEmptyParts);
            QCOMPARE(lines.size(), 6); // header + 5 events
            QCOMPARE(lines.at(0), QStringLiteral("RelativeMs,Timestamp,Kind,Source,Summary,Detail"));
            QVERIFY(lines.at(1).startsWith(QStringLiteral("-2000,")));
            QVERIFY(lines.at(1).contains(FaultRecorder::eventKindLabel(FaultEventKind::PacketRx)));
            QVERIFY(lines.at(2).startsWith(QStringLiteral("-1000,")));
            QVERIFY(lines.at(2).contains(FaultRecorder::eventKindLabel(FaultEventKind::Operation)));
            QVERIFY(lines.at(3).startsWith(QStringLiteral("0,")));
            QVERIFY(lines.at(3).contains(FaultRecorder::eventKindLabel(FaultEventKind::Alarm)));
            QVERIFY(lines.at(4).startsWith(QStringLiteral("0,")));
            QVERIFY(lines.at(4).contains(FaultRecorder::eventKindLabel(FaultEventKind::Trigger)));
            QVERIFY(lines.at(5).startsWith(QStringLiteral("1500,")));
            QVERIFY(lines.at(5).contains(FaultRecorder::eventKindLabel(FaultEventKind::PacketTx)));
        }

        // deleteFaultRecord: cascading removal across fault_records, fault_events, sessions, and samples
        QVERIFY2(HistoryStore::deleteFaultRecord(dbPath, faultId1, &err), qPrintable(err));
        QVERIFY(!HistoryStore::getFaultRecord(dbPath, faultId1, &err).has_value());
        QVERIFY(HistoryStore::queryFaultEvents(dbPath, faultId1, &err).isEmpty());
        QVERIFY(HistoryStore::querySeries(dbPath, rec1->sessionId, {}, 0, 0, 1000, &err).isEmpty());
        QVERIFY(!HistoryStore::deleteFaultRecord(dbPath, faultId1, &err));
        QVERIFY(!err.isEmpty());

        const QList<FaultRecordSummary> remaining = HistoryStore::listFaultRecords(dbPath, &err);
        QCOMPARE(remaining.size(), 1);
        QCOMPARE(remaining.first().id, faultId2);

        // Verify directly in SQLite that all 4 tables removed faultId1/sessionId1 rows while keeping faultId2.
        const QString verifyConn = QStringLiteral("tst_fault_cascade_verify");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), verifyConn);
            db.setDatabaseName(dbPath);
            QVERIFY(db.open());
            const auto countRows = [&](const QString &sql, qint64 id) -> qint64 {
                QSqlQuery q(db);
                q.prepare(sql);
                q.addBindValue(id);
                if (!q.exec() || !q.next())
                    return -1;
                return q.value(0).toLongLong();
            };
            QCOMPARE(countRows(QStringLiteral("SELECT COUNT(*) FROM fault_records WHERE id = ?"), faultId1), qint64(0));
            QCOMPARE(countRows(QStringLiteral("SELECT COUNT(*) FROM fault_events WHERE fault_id = ?"), faultId1),
                     qint64(0));
            QCOMPARE(countRows(QStringLiteral("SELECT COUNT(*) FROM sessions WHERE id = ?"), rec1->sessionId),
                     qint64(0));
            QCOMPARE(countRows(QStringLiteral("SELECT COUNT(*) FROM samples WHERE session_id = ?"), rec1->sessionId),
                     qint64(0));

            QCOMPARE(countRows(QStringLiteral("SELECT COUNT(*) FROM fault_records WHERE id = ?"), faultId2), qint64(1));
            QCOMPARE(countRows(QStringLiteral("SELECT COUNT(*) FROM fault_events WHERE fault_id = ?"), faultId2),
                     qint64(1));
            QCOMPARE(countRows(QStringLiteral("SELECT COUNT(*) FROM sessions WHERE id = ?"), rec2->sessionId),
                     qint64(1));
            QCOMPARE(countRows(QStringLiteral("SELECT COUNT(*) FROM samples WHERE session_id = ?"), rec2->sessionId),
                     qint64(1));
            db.close();
        }
        QSqlDatabase::removeDatabase(verifyConn);
        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void faultRecorderPrePostRingAndMultiSourceTriggers()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString outDir = dir.filePath(QStringLiteral("fault_rec_out"));

        const QJsonObject logic{
            {"points", QJsonArray{
                           QJsonObject{{"name", "temp"}, {"binding", QJsonObject{{"key", "temp"}}}},
                           QJsonObject{{"name", "pressure"}, {"binding", QJsonObject{{"key", "pressure"}}}},
                       }},
            {"alarms", QJsonArray{
                           QJsonObject{{"id", "alm_low_l1"},
                                       {"text", "L1 Notice"},
                                       {"level", 1},
                                       {"condition", "T[\"pressure\"] >= 70"},
                                       {"raiseDelayMs", 0}},
                           QJsonObject{{"id", "alm_high_l2"},
                                       {"text", "High Pressure L2"},
                                       {"level", 2},
                                       {"condition", "T[\"pressure\"] >= 80"},
                                       {"raiseDelayMs", 500},
                                       {"clearDelayMs", 0}},
                       }}};

        ProjectData data;
        CommHub hub;
        FakeLink link;
        hub.addLink(&link, QStringLiteral("plc_link"));

        qint64 clockMs = 1710200000000LL;
        data.setClock([&] { return clockMs; });
        data.configure(logic);

        FaultRecorder recorder(&data, &hub);
        recorder.setClock([&] { return clockMs; });
        recorder.configureProject(logic, QStringLiteral("FaultRecProj"), {});

        FaultRecorder::Config cfg;
        cfg.preTriggerSec = 10;
        cfg.postTriggerSec = 5;
        cfg.sampleIntervalMs = 5000;
        cfg.recordAllPoints = true;
        cfg.capturePackets = true;
        cfg.captureAlarms = true;
        cfg.captureOperations = true;
        cfg.triggerOnAlarm = true;
        cfg.minAlarmLevel = 2;
        cfg.triggerCondition = QStringLiteral("T[\"temp\"] > 90");
        cfg.outputDir = outDir;
        recorder.setConfig(cfg);

        QSignalSpy capturedSpy(&recorder, &FaultRecorder::faultCaptured);

        const auto pushPoints = [&](double temp, double pressure) {
            const DataSource src{QStringLiteral("plc_link"), 1, {}};
            data.setSample(QStringLiteral("temp"), temp, src, DataQuality::Current);
            data.setSample(QStringLiteral("pressure"), pressure, src, DataQuality::Current);
            data.evaluate();
        };

        pushPoints(50.0, 40.0);
        QString err;
        QVERIFY2(recorder.setArmed(true, &err), qPrintable(err));
        QCOMPARE(recorder.state(), FaultRecorder::State::Armed);

        // 1. Advance clock over 20 s pushing samples, raw RX/TX packets, and operations.
        const qint64 startClock = clockMs;
        for (int sec = 1; sec <= 20; ++sec) {
            clockMs = startClock + qint64(sec) * 1000LL;
            pushPoints(50.0 + sec, 40.0);
            recorder.sampleNow();
            if (sec == 4) {
                link.inject(QByteArrayLiteral("old_rx=0\n"));
                recorder.recordOperation(QStringLiteral("op"), QStringLiteral("old_op"), QStringLiteral("evicted"));
            } else if (sec == 15) {
                link.inject(QByteArrayLiteral("pre_rx=1\n"));
                QVERIFY(link.send(QByteArrayLiteral("pre_tx=1\n")));
                recorder.recordOperation(QStringLiteral("op"), QStringLiteral("pre_op"), QStringLiteral("in_window"));
            }
        }

        // Ring buffer evicted samples older than preTriggerSec (10s + 500ms grace).
        {
            const FaultRecorder::Status st = recorder.status();
            QCOMPARE(st.state, FaultRecorder::State::Armed);
            QVERIFY2(st.bufferedSpanMs <= 10500, qPrintable(QString::number(st.bufferedSpanMs)));
            QVERIFY(st.bufferedFrameCount <= 12);
        }

        // 2. Trigger via debounced L2 alarm (L1 alarm at pressure=75 must NOT trigger minAlarmLevel=2).
        clockMs = startClock + 20200LL;
        pushPoints(70.0, 75.0);
        QCOMPARE(recorder.state(), FaultRecorder::State::Armed);

        clockMs = startClock + 20500LL;
        pushPoints(70.0, 85.0);
        // Debounce raiseDelayMs=500 has not elapsed yet -> still Armed.
        QCOMPARE(recorder.state(), FaultRecorder::State::Armed);

        const qint64 triggerMs = startClock + 21000LL;
        clockMs = triggerMs;
        data.processPendingDebounces();
        QCOMPARE(recorder.state(), FaultRecorder::State::CapturingPost);
        QCOMPARE(recorder.status().activeTriggerAtMs, triggerMs);
        QCOMPARE(recorder.status().activeCaptureEndMs, triggerMs + 5000LL);

        // Post-trigger events: RX/TX, Operation, and Alarm clear.
        clockMs = triggerMs + 2000LL;
        link.inject(QByteArrayLiteral("post_rx=2\n"));
        QVERIFY(link.send(QByteArrayLiteral("post_tx=2\n")));
        recorder.recordOperation(QStringLiteral("op"), QStringLiteral("post_op"), QStringLiteral("during_post"));
        pushPoints(72.0, 50.0); // Clears L2 alarm -> records alarm recovery event.
        recorder.sampleNow();

        // Re-trigger during post-capture extends activeCaptureEndMs.
        const qint64 retriggerMs = triggerMs + 3000LL;
        clockMs = retriggerMs;
        QVERIFY2(recorder.triggerManual(QStringLiteral("retrigger_extend"), &err), qPrintable(err));
        const qint64 extendedEndMs = retriggerMs + 5000LL;
        QCOMPARE(recorder.state(), FaultRecorder::State::CapturingPost);
        QCOMPARE(recorder.status().activeCaptureEndMs, extendedEndMs);

        // At original endAtMs (triggerMs + 5000), capture is still active because it was extended.
        clockMs = triggerMs + 5000LL;
        recorder.stepCapture();
        QCOMPARE(recorder.state(), FaultRecorder::State::CapturingPost);
        QCOMPARE(capturedSpy.size(), 0);

        // Advance past extendedEndMs + stepCapture() -> persists to SQLite and emits faultCaptured(id).
        clockMs = extendedEndMs;
        recorder.stepCapture();
        QCOMPARE(recorder.state(), FaultRecorder::State::Armed);
        QCOMPARE(capturedSpy.size(), 1);
        const qint64 faultId1 = capturedSpy.at(0).at(0).toLongLong();
        QVERIFY(faultId1 > 0);

        // Verify saved fault record contains all 4 sources and only samples in [T0 - 10s, extendedEndMs].
        const QString dbPath = recorder.effectiveSqlitePath();
        const auto saved1 = HistoryStore::getFaultRecord(dbPath, faultId1, &err);
        QVERIFY2(saved1.has_value(), qPrintable(err));
        QCOMPARE(saved1->triggerAtMs, triggerMs);
        QVERIFY(saved1->startAtMs >= triggerMs - 10000LL);
        QVERIFY(saved1->endAtMs >= extendedEndMs);

        const auto tempSeries =
            HistoryStore::querySeries(dbPath, saved1->sessionId, {QStringLiteral("temp")}, 0, 0, 1000, &err);
        QCOMPARE(tempSeries.size(), 1);
        QVERIFY(!tempSeries.first().points.isEmpty());
        for (const auto &pt : tempSeries.first().points) {
            QVERIFY2(pt.first >= triggerMs - 10000LL && pt.first <= extendedEndMs,
                     qPrintable(QStringLiteral("ts=%1 not in [%2, %3]").arg(pt.first).arg(triggerMs - 10000LL).arg(extendedEndMs)));
        }

        const auto events1 = HistoryStore::queryFaultEvents(dbPath, faultId1, &err);
        bool hasRx = false;
        bool hasTx = false;
        bool hasOpPre = false;
        bool hasOpPost = false;
        bool hasOldEvicted = false;
        int alarmEvents = 0;
        int triggerEvents = 0;
        for (const FaultEventRow &ev : events1) {
            if (ev.kind == FaultEventKind::PacketRx)
                hasRx = true;
            if (ev.kind == FaultEventKind::PacketTx)
                hasTx = true;
            if (ev.kind == FaultEventKind::Operation && ev.summary == QLatin1String("pre_op"))
                hasOpPre = true;
            if (ev.kind == FaultEventKind::Operation && ev.summary == QLatin1String("post_op"))
                hasOpPost = true;
            if (ev.summary == QLatin1String("old_op") || ev.detail.contains(QStringLiteral("6F 6C 64 5F 72 78")))
                hasOldEvicted = true;
            if (ev.kind == FaultEventKind::Alarm)
                ++alarmEvents;
            if (ev.kind == FaultEventKind::Trigger)
                ++triggerEvents;
        }
        QVERIFY(hasRx);
        QVERIFY(hasTx);
        QVERIFY(hasOpPre);
        QVERIFY(hasOpPost);
        QVERIFY(!hasOldEvicted);
        QVERIFY2(alarmEvents >= 2, qPrintable(QString::number(alarmEvents))); // raise + clear
        QVERIFY2(triggerEvents >= 2, qPrintable(QString::number(triggerEvents))); // L2 trigger + retrigger

        // 3. Custom expression rising-edge trigger: temp 85 -> 95.
        clockMs = extendedEndMs + 5000LL;
        pushPoints(85.0, 40.0);
        QCOMPARE(recorder.state(), FaultRecorder::State::Armed);

        const qint64 exprTriggerMs = clockMs + 1000LL;
        clockMs = exprTriggerMs;
        pushPoints(95.0, 40.0);
        QCOMPARE(recorder.state(), FaultRecorder::State::CapturingPost);
        QCOMPARE(recorder.status().activeTriggerAtMs, exprTriggerMs);
        const qint64 exprEndMs = exprTriggerMs + 5000LL;
        QCOMPARE(recorder.status().activeCaptureEndMs, exprEndMs);

        // Staying above 90 (95 -> 98) is not a rising edge and must not extend capture.
        clockMs = exprTriggerMs + 1000LL;
        pushPoints(98.0, 40.0);
        QCOMPARE(recorder.status().activeCaptureEndMs, exprEndMs);

        clockMs = exprEndMs;
        recorder.stepCapture();
        QCOMPARE(recorder.state(), FaultRecorder::State::Armed);
        QCOMPARE(capturedSpy.size(), 2);
        const qint64 faultId2 = capturedSpy.at(1).at(0).toLongLong();
        QVERIFY(faultId2 > faultId1);

        // 4. Disarmed one-click triggerManual() + stop() mid-CapturingPost finalizes & saves partial capture.
        recorder.stop();
        QCOMPARE(recorder.state(), FaultRecorder::State::Disarmed);

        const qint64 manualMs = exprEndMs + 10000LL;
        clockMs = manualMs;
        pushPoints(60.0, 40.0);
        QVERIFY2(recorder.triggerManual(QStringLiteral("one_click_from_disarmed"), &err), qPrintable(err));
        QCOMPARE(recorder.state(), FaultRecorder::State::CapturingPost);

        clockMs = manualMs + 2000LL;
        pushPoints(61.5, 41.0);
        recorder.sampleNow();
        QCOMPARE(capturedSpy.size(), 2); // Still mid-CapturingPost (postTriggerSec = 5s).

        recorder.stop(); // Must finalize & persist partial capture without data loss!
        QCOMPARE(recorder.state(), FaultRecorder::State::Disarmed);
        QCOMPARE(capturedSpy.size(), 3);
        const qint64 faultId3 = capturedSpy.at(2).at(0).toLongLong();
        QVERIFY(faultId3 > faultId2);

        const auto saved3 = HistoryStore::getFaultRecord(dbPath, faultId3, &err);
        QVERIFY2(saved3.has_value(), qPrintable(err));
        QCOMPARE(saved3->triggerSummary, QStringLiteral("one_click_from_disarmed"));
        QVERIFY(saved3->sampleCount >= 2);
        QVERIFY(saved3->eventCount >= 1);

        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void recipeManagerDiscoveryCrudDiffAndFileIo()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        auto makeModbusPoint = [](const QString &name, const QString &area, int reg, const QString &access,
                                  int writeFunc = 0) {
            QJsonObject b{{"parseMode", "Modbus"},
                          {"sourceCardId", "plc_mb"},
                          {"mbArea", area},
                          {"mbRegIndex", reg},
                          {"mbDataType", "uint16"},
                          {"mbAccess", access}};
            if (writeFunc > 0)
                b.insert(QStringLiteral("mbWriteFunc"), writeFunc);
            return QJsonObject{{"name", name}, {"binding", b}};
        };
        auto makeS7Point = [](const QString &name, const QString &addr, const QString &dataType) {
            return QJsonObject{
                {"name", name},
                {"binding", QJsonObject{{"parseMode", "S7"},
                                        {"sourceCardId", "plc_s7"},
                                        {"s7", QJsonObject{{"address", addr}, {"dataType", dataType}}}}}};
        };

        QJsonObject kpParam = parameter(QStringLiteral("kp"), 1.5);
        kpParam.insert(QStringLiteral("decimals"), 2);
        const QJsonObject enabledParam = parameter(QStringLiteral("enabled"), false);

        const QJsonObject logic{
            {"points",
             QJsonArray{
                 kpParam,
                 enabledParam,
                 makeModbusPoint(QStringLiteral("setpoint"), QStringLiteral("保持寄存器"), 0, // i18n: ignore
                                 QStringLiteral("RW"), 6),
                 makeModbusPoint(QStringLiteral("valve"), QStringLiteral("线圈"), 0, // i18n: ignore
                                 QStringLiteral("RW")),
                 makeS7Point(QStringLiteral("s7_speed"), QStringLiteral("DB1.DBW0"), QStringLiteral("WORD")),
                 makeModbusPoint(QStringLiteral("ro_ir"), QStringLiteral("输入寄存器"), 1, // i18n: ignore
                                 QStringLiteral("R")),
                 makeModbusPoint(QStringLiteral("ro_hr"), QStringLiteral("保持寄存器"), 2, // i18n: ignore
                                 QStringLiteral("R"), 6),
                 makeS7Point(QStringLiteral("s7_input"), QStringLiteral("I0.0"), QStringLiteral("BOOL")),
                 QJsonObject{{"name", "derived_sp"}, {"expression", "T[\"setpoint\"] * 2"}},
             }}};

        ProjectData data;
        data.configure(logic);

        RecipeManager mgr(&data);
        qint64 clockMs = 1710300000000LL;
        mgr.setClock([&] { return clockMs; });
        mgr.setStorageFilePathForTest(dir.filePath(QStringLiteral("recipes_store.json")));
        mgr.configureProject(logic, QStringLiteral("RecipeProj"), QStringLiteral("recipe_test_key"));

        // 1. Discovery: ONLY writable device points + parameters (excludes read-only & derived points).
        const QList<RecipeManager::WritablePointInfo> discovered = mgr.writablePoints();
        QStringList discoveredNames;
        QHash<QString, RecipeManager::WritablePointInfo> infoByName;
        for (const auto &info : discovered) {
            discoveredNames.append(info.name);
            infoByName.insert(info.name, info);
        }
        QCOMPARE(discoveredNames,
                 (QStringList{QStringLiteral("kp"), QStringLiteral("enabled"), QStringLiteral("setpoint"),
                              QStringLiteral("valve"), QStringLiteral("s7_speed")}));
        QCOMPARE(infoByName.value(QStringLiteral("kp")).kind, RecipeManager::PointKind::Parameter);
        QCOMPARE(infoByName.value(QStringLiteral("kp")).isBoolean, false);
        QCOMPARE(infoByName.value(QStringLiteral("enabled")).kind, RecipeManager::PointKind::Parameter);
        QCOMPARE(infoByName.value(QStringLiteral("enabled")).isBoolean, true);
        QCOMPARE(infoByName.value(QStringLiteral("setpoint")).kind, RecipeManager::PointKind::DevicePoint);
        QCOMPARE(infoByName.value(QStringLiteral("setpoint")).isBoolean, false);
        QCOMPARE(infoByName.value(QStringLiteral("valve")).kind, RecipeManager::PointKind::DevicePoint);
        QCOMPARE(infoByName.value(QStringLiteral("valve")).isBoolean, true);
        QCOMPARE(infoByName.value(QStringLiteral("s7_speed")).kind, RecipeManager::PointKind::DevicePoint);
        QCOMPARE(infoByName.value(QStringLiteral("s7_speed")).isBoolean, false);

        // 2. CRUD: createRecipeFromCurrent, saveRecipe, renameRecipe, duplicateRecipe, deleteRecipe.
        const DataSource mbSrc{QStringLiteral("plc_mb"), 1, {}};
        data.setSample(QStringLiteral("setpoint"), 100.0, mbSrc, DataQuality::Current);
        data.setSample(QStringLiteral("valve"), true, mbSrc, DataQuality::Current);
        data.evaluate();
        // s7_speed deliberately left Waiting (CurrentUnavailable).

        const QString id1 = mgr.createRecipeFromCurrent(QStringLiteral("BaseRecipe"), QStringLiteral("Initial"));
        QVERIFY(!id1.isEmpty());
        QCOMPARE(mgr.recipes().size(), 1);
        auto rec1 = mgr.recipeById(id1);
        QVERIFY(rec1.has_value());
        QCOMPARE(rec1->items.size(), 5);

        // Update target values for diff & round-trip checks.
        for (RecipeManager::RecipeItem &item : rec1->items) {
            if (item.pointName == QLatin1String("kp")) {
                item.targetValue = QStringLiteral("1.53"); // within 0.05 tolerance of 1.50 -> Equal
            } else if (item.pointName == QLatin1String("setpoint")) {
                item.targetValue = QStringLiteral("102.5"); // +2.5 from 100.0 -> Different
            } else if (item.pointName == QLatin1String("s7_speed")) {
                item.targetValue = QStringLiteral("1500"); // current Waiting -> CurrentUnavailable
                item.selected = true;
            } else if (item.pointName == QLatin1String("valve")) {
                item.targetValue = QStringLiteral("not_bool"); // invalid boolean -> InvalidTarget
            } else if (item.pointName == QLatin1String("enabled")) {
                item.targetValue = QStringLiteral("false");
                item.selected = false;
            }
        }
        QString err;
        clockMs += 1000;
        QVERIFY2(mgr.saveRecipe(*rec1, &err), qPrintable(err));

        // 3. compareRecipe with float tolerance.
        const QList<RecipeManager::DiffRow> diff = mgr.compareRecipe(id1, 0.05);
        QCOMPARE(diff.size(), 5);
        QHash<QString, RecipeManager::DiffRow> diffByName;
        for (const auto &row : diff)
            diffByName.insert(row.point.name, row);
        QCOMPARE(diffByName.value(QStringLiteral("kp")).status, RecipeManager::DiffStatus::Equal);
        QCOMPARE(diffByName.value(QStringLiteral("setpoint")).status, RecipeManager::DiffStatus::Different);
        QCOMPARE(diffByName.value(QStringLiteral("setpoint")).deltaText, QStringLiteral("+2.5"));
        QCOMPARE(diffByName.value(QStringLiteral("s7_speed")).status, RecipeManager::DiffStatus::CurrentUnavailable);
        QCOMPARE(diffByName.value(QStringLiteral("valve")).status, RecipeManager::DiffStatus::InvalidTarget);
        QCOMPARE(diffByName.value(QStringLiteral("enabled")).status, RecipeManager::DiffStatus::Equal);

        // Negative signed delta check.
        data.setSample(QStringLiteral("setpoint"), 105.0, mbSrc, DataQuality::Current);
        data.evaluate();
        const QList<RecipeManager::DiffRow> negDiff = mgr.compareRecipe(id1, 0.05);
        for (const auto &row : negDiff) {
            if (row.point.name == QLatin1String("setpoint")) {
                QCOMPARE(row.status, RecipeManager::DiffStatus::Different);
                QCOMPARE(row.deltaText, QStringLiteral("-2.5"));
            }
        }

        // Rename & duplicate.
        QVERIFY2(mgr.renameRecipe(id1, QStringLiteral("RenamedRecipe"), QStringLiteral("Updated desc"), &err),
                 qPrintable(err));
        QCOMPARE(mgr.recipeById(id1)->name, QStringLiteral("RenamedRecipe"));
        QCOMPARE(mgr.recipeById(id1)->description, QStringLiteral("Updated desc"));

        const QString dupId = mgr.duplicateRecipe(id1, QStringLiteral("DupRecipe"));
        QVERIFY(!dupId.isEmpty());
        QVERIFY(dupId != id1);
        QCOMPARE(mgr.recipes().size(), 2);
        QCOMPARE(mgr.recipeById(dupId)->items.size(), 5);

        // 4. JSON & CSV export / import round-trip.
        const QString jsonPath = dir.filePath(QStringLiteral("export_recipe.json"));
        const QString csvPath = dir.filePath(QStringLiteral("export_recipe.csv"));
        QVERIFY2(mgr.exportRecipeToFile(id1, jsonPath, &err), qPrintable(err));
        QVERIFY2(mgr.exportRecipeToFile(id1, csvPath, &err), qPrintable(err));

        // Verify CSV UTF-8 BOM and header.
        {
            QFile f(csvPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QByteArray raw = f.readAll();
            QVERIFY(raw.startsWith(QByteArray("\xEF\xBB\xBF", 3)));
            QVERIFY(QString::fromUtf8(raw.mid(3)).startsWith(QStringLiteral("point,value,selected\r\n")));
        }

        // Delete original & duplicate, then import JSON and CSV back cleanly.
        QVERIFY2(mgr.deleteRecipe(dupId, &err), qPrintable(err));
        QVERIFY2(mgr.deleteRecipe(id1, &err), qPrintable(err));
        QVERIFY(mgr.recipes().isEmpty());

        int importedJsonCount = 0;
        QVERIFY2(mgr.importRecipesFromFile(jsonPath, &err, &importedJsonCount), qPrintable(err));
        QCOMPARE(importedJsonCount, 1);
        QCOMPARE(mgr.recipes().size(), 1);
        const RecipeManager::Recipe jsonLoaded = mgr.recipes().first();
        QCOMPARE(jsonLoaded.name, QStringLiteral("RenamedRecipe"));
        QCOMPARE(jsonLoaded.items.size(), 5);
        QCOMPARE(jsonLoaded.items.at(1).pointName, QStringLiteral("enabled"));
        QCOMPARE(jsonLoaded.items.at(1).selected, false);
        QCOMPARE(jsonLoaded.items.at(2).pointName, QStringLiteral("setpoint"));
        QCOMPARE(jsonLoaded.items.at(2).targetValue, QStringLiteral("102.5"));

        int importedCsvCount = 0;
        QVERIFY2(mgr.importRecipesFromFile(csvPath, &err, &importedCsvCount), qPrintable(err));
        QCOMPARE(importedCsvCount, 1);
        QCOMPARE(mgr.recipes().size(), 2);
        const RecipeManager::Recipe csvLoaded = mgr.recipes().at(1);
        QCOMPARE(csvLoaded.items.size(), 5);
        QCOMPARE(csvLoaded.items.at(0).pointName, QStringLiteral("kp"));
        QCOMPARE(csvLoaded.items.at(0).targetValue, QStringLiteral("1.53"));
        QCOMPARE(csvLoaded.items.at(0).selected, true);
        QCOMPARE(csvLoaded.items.at(1).pointName, QStringLiteral("enabled"));
        QCOMPARE(csvLoaded.items.at(1).selected, false);
        QCOMPARE(csvLoaded.items.at(2).pointName, QStringLiteral("setpoint"));
        QCOMPARE(csvLoaded.items.at(2).targetValue, QStringLiteral("102.5"));
    }

    void recipeManagerSelectiveApplyReadbackFailStopAndIsolation()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        auto makeHrPoint = [](const QString &name, int reg) {
            return QJsonObject{
                {"name", name},
                {"binding", QJsonObject{{"parseMode", "Modbus"},
                                        {"sourceCardId", "plc"},
                                        {"mbArea", "保持寄存器"}, // i18n: ignore
                                        {"mbRegIndex", reg},
                                        {"mbDataType", "uint16"},
                                        {"mbAccess", "RW"},
                                        {"mbWriteFunc", 6}}}};
        };

        const QJsonObject logic{
            {"points", QJsonArray{parameter(QStringLiteral("p_param"), 1.0), makeHrPoint(QStringLiteral("dev_a"), 0),
                                  makeHrPoint(QStringLiteral("dev_b"), 1), makeHrPoint(QStringLiteral("dev_skip"), 2)}}};

        ProjectData data;
        data.configure(logic);
        const DataSource devSrc{QStringLiteral("plc"), 1, {}};
        data.setSample(QStringLiteral("dev_a"), 0.0, devSrc, DataQuality::Current);
        data.setSample(QStringLiteral("dev_b"), 0.0, devSrc, DataQuality::Current);
        data.setSample(QStringLiteral("dev_skip"), 0.0, devSrc, DataQuality::Current);
        data.evaluate();

        RecipeManager mgr(&data);
        qint64 clockMs = 1710400000000LL;
        mgr.setClock([&] { return clockMs; });
        mgr.setStorageFilePathForTest(dir.filePath(QStringLiteral("exec_recipes.json")));
        mgr.configureProject(logic, QStringLiteral("ExecProj"), QStringLiteral("exec_test_key"));

        RecipeManager::Recipe recipe;
        recipe.name = QStringLiteral("ProdRun");
        const auto addItem = [&](const QString &pt, const QString &val) {
            RecipeManager::RecipeItem item;
            item.pointName = pt;
            item.targetValue = val;
            item.selected = true;
            recipe.items.append(std::move(item));
        };
        addItem(QStringLiteral("p_param"), QStringLiteral("5.5"));
        addItem(QStringLiteral("dev_a"), QStringLiteral("10.0"));
        addItem(QStringLiteral("dev_b"), QStringLiteral("20.0"));
        addItem(QStringLiteral("dev_skip"), QStringLiteral("99.0"));
        QString err;
        QVERIFY2(mgr.saveRecipe(recipe, &err), qPrintable(err));
        const QString recipeId = mgr.recipes().first().id;

        QStringList writeOrder;
        bool isolated = false;
        mgr.setIsolationCheck([&] { return isolated; });
        mgr.setWriteHandler([&](const QString &pointName, const QVariant &value, QString *) {
            writeOrder.append(pointName);
            if (pointName == QLatin1String("p_param")) {
                return data.setParameter(pointName, QString::number(value.toDouble(), 'g', 15));
            }
            // Device points stay pending until a fresh ProjectData sample arrives.
            return true;
        });

        QSignalSpy finishedSpy(&mgr, &RecipeManager::executionFinished);
        const QStringList selected{QStringLiteral("p_param"), QStringLiteral("dev_a"), QStringLiteral("dev_b")};

        RecipeManager::ExecutionOptions opts;
        opts.stepIntervalMs = 50;
        opts.verifyReadback = true;
        opts.verifyTimeoutMs = 1000;
        opts.tolerance = 0.01;
        opts.stopOnError = true;

        // Case A: All pass (synchronous param verified immediately, device points verified on fresh sample within 0.01).
        QVERIFY2(mgr.startApply(recipeId, selected, opts, &err), qPrintable(err));
        QVERIFY(mgr.isApplying());
        QCOMPARE(writeOrder, (QStringList{QStringLiteral("p_param")}));
        QCOMPARE(mgr.executionSummary().items.at(0).state, RecipeManager::ItemExecState::Verified);
        QCOMPARE(mgr.executionSummary().items.at(1).state, RecipeManager::ItemExecState::Pending);

        clockMs += 50;
        mgr.stepExecution();
        QCOMPARE(writeOrder, (QStringList{QStringLiteral("p_param"), QStringLiteral("dev_a")}));
        QCOMPARE(mgr.executionSummary().items.at(1).state, RecipeManager::ItemExecState::WaitingReadback);

        // Fresh readback sample within tolerance 0.01 (10.005 vs 10.0) -> Verified.
        clockMs += 100;
        data.setSample(QStringLiteral("dev_a"), 10.005, devSrc, DataQuality::Current);
        data.evaluate();
        QCOMPARE(mgr.executionSummary().items.at(1).state, RecipeManager::ItemExecState::Verified);

        clockMs += 50;
        mgr.stepExecution();
        QCOMPARE(writeOrder, (QStringList{QStringLiteral("p_param"), QStringLiteral("dev_a"), QStringLiteral("dev_b")}));
        QCOMPARE(mgr.executionSummary().items.at(2).state, RecipeManager::ItemExecState::WaitingReadback);

        clockMs += 100;
        data.setSample(QStringLiteral("dev_b"), 19.995, devSrc, DataQuality::Current);
        data.evaluate();
        QVERIFY(!mgr.isApplying());
        QCOMPARE(finishedSpy.size(), 1);
        QCOMPARE(finishedSpy.at(0).at(0).toBool(), true);
        {
            const auto summary = mgr.executionSummary();
            QCOMPARE(summary.verifiedCount, 3);
            QCOMPARE(summary.failedCount, 0);
            QCOMPARE(summary.skippedCount, 0);
            QCOMPARE(summary.abortedByStopOnError, false);
            QVERIFY(!writeOrder.contains(QStringLiteral("dev_skip")));
        }

        // Case B: Fail-stop on readback timeout/mismatch -> item 2 Failed, item 3 SkippedAborted, never written.
        writeOrder.clear();
        finishedSpy.clear();
        QVERIFY(data.setParameter(QStringLiteral("p_param"), QStringLiteral("1.0")));
        data.setSample(QStringLiteral("dev_a"), 0.0, devSrc, DataQuality::Current);
        data.setSample(QStringLiteral("dev_b"), 0.0, devSrc, DataQuality::Current);
        data.evaluate();

        QVERIFY2(mgr.startApply(recipeId, selected, opts, &err), qPrintable(err));
        QCOMPARE(mgr.executionSummary().items.at(0).state, RecipeManager::ItemExecState::Verified);

        clockMs += 50;
        mgr.stepExecution();
        QCOMPARE(mgr.executionSummary().items.at(1).state, RecipeManager::ItemExecState::WaitingReadback);

        // Mismatched readback outside tolerance keeps waiting until timeout.
        clockMs += 200;
        data.setSample(QStringLiteral("dev_a"), 12.0, devSrc, DataQuality::Current);
        data.evaluate();
        QCOMPARE(mgr.executionSummary().items.at(1).state, RecipeManager::ItemExecState::WaitingReadback);

        // Advance past verifyTimeoutMs (1000ms) -> fail-stop aborts remaining item.
        clockMs += 900;
        mgr.stepExecution();
        QVERIFY(!mgr.isApplying());
        QCOMPARE(finishedSpy.size(), 1);
        QCOMPARE(finishedSpy.at(0).at(0).toBool(), false);
        {
            const auto summary = mgr.executionSummary();
            QCOMPARE(summary.items.at(0).state, RecipeManager::ItemExecState::Verified);
            QCOMPARE(summary.items.at(1).state, RecipeManager::ItemExecState::Failed);
            QCOMPARE(summary.items.at(2).state, RecipeManager::ItemExecState::SkippedAborted);
            QCOMPARE(summary.abortedByStopOnError, true);
            QCOMPARE(summary.verifiedCount, 1);
            QCOMPARE(summary.failedCount, 1);
            QCOMPARE(summary.skippedCount, 1);
            QCOMPARE(writeOrder, (QStringList{QStringLiteral("p_param"), QStringLiteral("dev_a")}));
            QVERIFY(!writeOrder.contains(QStringLiteral("dev_b")));
        }

        // Case C: Simulation isolation guard -> device point fails immediately while parameter write succeeds.
        writeOrder.clear();
        finishedSpy.clear();
        isolated = true;
        QVERIFY2(mgr.startApply(recipeId, selected, opts, &err), qPrintable(err));
        QCOMPARE(mgr.executionSummary().items.at(0).state, RecipeManager::ItemExecState::Verified);
        clockMs += 50;
        mgr.stepExecution();
        QVERIFY(!mgr.isApplying());
        QCOMPARE(finishedSpy.size(), 1);
        QCOMPARE(finishedSpy.at(0).at(0).toBool(), false);
        {
            const auto summary = mgr.executionSummary();
            QCOMPARE(summary.items.at(0).state, RecipeManager::ItemExecState::Verified);
            QCOMPARE(summary.items.at(1).state, RecipeManager::ItemExecState::Failed);
            QVERIFY(!summary.items.at(1).message.isEmpty());
            QCOMPARE(summary.items.at(2).state, RecipeManager::ItemExecState::SkippedAborted);
            QCOMPARE(summary.abortedByStopOnError, true);
            QCOMPARE(writeOrder, (QStringList{QStringLiteral("p_param")})); // Device write handler never invoked!
        }

        // Case D: RuntimeContext::writeDataPoint writes Parameter + local ModbusSlave HR/Coil and feeds FaultRecorder.
        {
            Project project;
            project.appName = QStringLiteral("WriteDataPointProj");
            project.widgets = {tcpCard("sim", 0,
                                       {{"defaultParser", "modbus_tcp"},
                                        {"modbusRole", "从站"}, // i18n: ignore
                                        {"slaveHrCount", 8},
                                        {"slaveCoCount", 4}})};
            project.logic = {
                {"points",
                 QJsonArray{parameter(QStringLiteral("param_gain"), 1.0),
                            modbusPoint(QStringLiteral("hr_sp"), QStringLiteral("sim"), 0),
                            modbusPoint(QStringLiteral("coil_run"), QStringLiteral("sim"), 0,
                                        QStringLiteral("线圈"))}}}; // i18n: ignore

            RuntimeSurface surface;
            surface.build(project);
            auto *ctx = surface.context();
            auto *frec = ctx->faultRecorder();
            QVERIFY(ctx && frec);

            qint64 fClock = 1710450000000LL;
            frec->setClock([&] { return fClock; });
            FaultRecorder::Config fCfg;
            fCfg.preTriggerSec = 10;
            fCfg.postTriggerSec = 5;
            fCfg.outputDir = dir.filePath(QStringLiteral("ctx_write_faults"));
            frec->setConfig(fCfg);
            QVERIFY2(frec->setArmed(true, &err), qPrintable(err));

            QSignalSpy opSpy(ctx, &RuntimeContext::operationPerformed);
            QVERIFY2(ctx->writeDataPoint(QStringLiteral("param_gain"), 2.5, &err, QStringLiteral("RecipeTest")),
                     qPrintable(err));
            fClock += 100;
            QVERIFY2(ctx->writeDataPoint(QStringLiteral("hr_sp"), 42, &err, QStringLiteral("RecipeTest")),
                     qPrintable(err));
            fClock += 100;
            QVERIFY2(ctx->writeDataPoint(QStringLiteral("coil_run"), true, &err, QStringLiteral("RecipeTest")),
                     qPrintable(err));

            QCOMPARE(ctx->projectData()->sample(QStringLiteral("param_gain")).value.toDouble(), 2.5);
            const auto slaves = ctx->hub()->modbusSlaves();
            QCOMPARE(slaves.size(), 1);
            QCOMPARE(slaves.first()->store().value(QStringLiteral("hr"), 0), quint16(42));
            QCOMPARE(slaves.first()->store().value(QStringLiteral("co"), 0), quint16(1));
            QCOMPARE(opSpy.size(), 3);

            fClock += 100;
            QVERIFY2(frec->triggerManual(QStringLiteral("verify_ops"), &err), qPrintable(err));
            QVERIFY2(frec->finalizeActiveCapture(&err), qPrintable(err));
            const qint64 fid = frec->status().lastFaultId;
            QVERIFY(fid > 0);
            const auto evs = HistoryStore::queryFaultEvents(frec->effectiveSqlitePath(), fid, &err);
            QStringList opTargets;
            for (const FaultEventRow &ev : evs) {
                if (ev.kind == FaultEventKind::Operation)
                    opTargets.append(ev.detail);
            }
            QVERIFY(opTargets.contains(QStringLiteral("param_gain")));
            QVERIFY(opTargets.contains(QStringLiteral("hr_sp")));
            QVERIFY(opTargets.contains(QStringLiteral("coil_run")));
            frec->stop();
            surface.clear();
        }

        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void codexReviewRegressions()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // Codex #1: DataTable mixed numeric & text sort preserves strict weak ordering.
        {
            RuntimeContext context;
            context.setActive(true);
            std::unique_ptr<HmiWidget> widget(createHmiWidget(
                QStringLiteral("DataTable"),
                {{"recordMode", "逐行记录"}, // i18n: ignore
                 {"maxRows", 50},
                 {"recordColumns", QJsonArray{QJsonObject{{"field", "val"}, {"label", "Val"}}}}}));
            auto *records = dynamic_cast<DataTableWidget *>(widget.get());
            QVERIFY(records);
            widget->resize(320, 220);
            widget->attach(&context);
            widget->show();

            auto *table = widget->findChild<QTableWidget *>();
            QVERIFY(table);
            for (const QString &v : {QStringLiteral("2"), QStringLiteral("10"), QStringLiteral("1a"),
                                     QStringLiteral("0.5"), QStringLiteral("beta")}) {
                emit context.hub()->messageReceived({{QStringLiteral("val"), v}}, {});
            }

            // First click on header section 0 flushes pending rows synchronously and sorts ascending.
            emit table->horizontalHeader()->sectionClicked(0);
            QCOMPARE(table->rowCount(), 5);
            const auto columnTexts = [&]() {
                QStringList out;
                for (int r = 0; r < table->rowCount(); ++r)
                    out.append(table->item(r, 0)->text());
                return out;
            };
            QCOMPARE(columnTexts(), (QStringList{QStringLiteral("0.5"), QStringLiteral("2"), QStringLiteral("10"),
                                                 QStringLiteral("1a"), QStringLiteral("beta")}));

            // Verify strict weak ordering directly across every pair of table items.
            for (int i = 0; i < table->rowCount(); ++i) {
                QVERIFY(!(*table->item(i, 0) < *table->item(i, 0)));
                for (int j = i + 1; j < table->rowCount(); ++j) {
                    QVERIFY(*table->item(i, 0) < *table->item(j, 0));
                    QVERIFY(!(*table->item(j, 0) < *table->item(i, 0)));
                }
            }

            // Second click sorts descending.
            emit table->horizontalHeader()->sectionClicked(0);
            QCOMPARE(columnTexts(), (QStringList{QStringLiteral("beta"), QStringLiteral("1a"), QStringLiteral("10"),
                                                 QStringLiteral("2"), QStringLiteral("0.5")}));
            widget->detach();
        }

        // Codex #2: PointSimulator synchronous automation loopback re-entrancy (no m_runtime dangling reference).
        {
            QJsonArray points;
            points.append(modbusPoint(QStringLiteral("ptA"), QStringLiteral("plc"), 0));
            QJsonArray actions;
            for (int i = 0; i < 8; ++i) {
                const QString ptName = QStringLiteral("ptB%1").arg(i);
                auto pt = modbusPoint(ptName, QStringLiteral("plc"), i + 1);
                auto b = pt.value(QStringLiteral("binding")).toObject();
                b.insert(QStringLiteral("mbAccess"), QStringLiteral("RW"));
                b.insert(QStringLiteral("mbWriteFunc"), 6);
                pt.insert(QStringLiteral("binding"), b);
                points.append(pt);
                actions.append(writePoint(ptName, QString::number(70 + i)));
            }

            Project project;
            project.appName = QStringLiteral("SimReentrancyProj");
            project.widgets = {tcpCard("plc", 0, {{"defaultParser", "modbus_tcp"}, {"modbusSlave", 1}})};
            project.logic = {
                {"points", points},
                {"rules", QJsonArray{rule(QStringLiteral("loopback_reentrant"), QStringLiteral("conditionRising"),
                                          actions, QStringLiteral("T['ptA'] >= 50"))}}};

            RuntimeSurface surface;
            surface.build(project);
            auto *ctx = surface.context();
            auto *data = ctx->projectData();
            auto *sim = ctx->pointSimulator();
            QVERIFY(ctx && data && sim);
            sim->configureProject(project.logic, {});
            sim->setWriteIsolationEnabled(true);
            sim->setLoopbackWritesToManualPoints(true);

            qint64 simMs = 0;
            sim->setClock([&] { return simMs; });
            ctx->setClock([&] { return simMs; });

            PointSimulator::ChannelConfig rampA;
            rampA.mode = PointSimulator::Mode::Ramp;
            rampA.minValue = 0.0;
            rampA.maxValue = 100.0;
            rampA.periodMs = 1000;
            rampA.decimals = 1;
            sim->setChannel(QStringLiteral("ptA"), rampA);

            for (int i = 0; i < 8; ++i) {
                PointSimulator::ChannelConfig manualB;
                manualB.mode = PointSimulator::Mode::Manual;
                manualB.manualValue = double(i);
                sim->setChannel(QStringLiteral("ptB%1").arg(i), manualB);
            }

            sim->setRunning(true);
            QCOMPARE(data->sample(QStringLiteral("ptA")).value.toDouble(), 0.0);
            QCOMPARE(data->sample(QStringLiteral("ptB0")).value.toDouble(), 0.0);

            // Step to t=600ms -> ptA=60.0 synchronously fires automation writing ptB0..ptB7 back into PointSimulator.
            simMs = 600;
            sim->stepSimulation();
            QCOMPARE(data->sample(QStringLiteral("ptA")).value.toDouble(), 60.0);
            for (int i = 0; i < 8; ++i) {
                QCOMPARE(data->sample(QStringLiteral("ptB%1").arg(i)).value.toDouble(), double(70 + i));
            }
            surface.clear();
        }

        // Codex #3 & #4: CommDiagnostics unitReceived vs wireReceived + setPaused resume reset.
        {
            RuntimeContext ctx;
            auto *diag = ctx.commDiagnostics();
            QVERIFY(diag);
            qint64 clockMs = 1000;
            diag->setClock([&] { return clockMs; });

            FakeLink lineLink;
            ctx.hub()->addLink(&lineLink, QStringLiteral("line1"));

            const auto findConn = [&](const QString &id) -> CommDiagnostics::ConnectionMetrics {
                for (const auto &m : diag->snapshot()) {
                    if (m.connectionId == id)
                        return m;
                }
                return {};
            };

            // Coalesced chunk on line parser: 2 newline frames in 1 TCP read ("a=1\nb=2\n", 8 bytes).
            lineLink.inject(QByteArrayLiteral("a=1\nb=2\n"));
            {
                const auto m = findConn(QStringLiteral("line1"));
                QCOMPARE(m.rxTotalFrames, quint64(2));
                QCOMPARE(m.rxTotalBytes, quint64(8));
            }

            // Framed HEX parser: 2 frames coalesced in 1 chunk, then 1 frame split across 2 chunks.
            FakeLink hexLink;
            QVERIFY(hexLink.setParser(QStringLiteral("hex"), {}));
            ctx.hub()->addLink(&hexLink, QStringLiteral("hex1"));

            hexLink.inject(QByteArray::fromHex("AA550155AAAA550255AA")); // 2 frames, 10 bytes
            {
                const auto m = findConn(QStringLiteral("hex1"));
                QCOMPARE(m.rxTotalFrames, quint64(2));
                QCOMPARE(m.rxTotalBytes, quint64(10));
            }
            hexLink.inject(QByteArray::fromHex("AA5503")); // partial frame, +3 bytes, +0 frames
            {
                const auto m = findConn(QStringLiteral("hex1"));
                QCOMPARE(m.rxTotalFrames, quint64(2));
                QCOMPARE(m.rxTotalBytes, quint64(13));
            }
            hexLink.inject(QByteArray::fromHex("55AA")); // completes frame, +2 bytes, +1 frame
            {
                const auto m = findConn(QStringLiteral("hex1"));
                QCOMPARE(m.rxTotalFrames, quint64(3));
                QCOMPARE(m.rxTotalBytes, quint64(15));
            }

            // Pause diagnostics for 60s, resume, and verify polled actualPeriodMs is NOT polluted by the 60s gap.
            FakeLink mbLink;
            QVERIFY(mbLink.setParser(QStringLiteral("modbus_tcp"), {}));
            ctx.hub()->addLink(&mbLink, QStringLiteral("mb1"));

            ModbusBlock blk{1, 3, 0, 4, 200};
            const auto emitPoll = [&](qint64 atMs) {
                clockMs = atMs;
                ModbusPoller::BlockSample sample;
                sample.connectionId = QStringLiteral("mb1");
                sample.endpoint = QStringLiteral("127.0.0.1:502");
                sample.block = blk;
                sample.configuredPeriodMs = 200;
                sample.rttMs = 10;
                sample.ok = true;
                emit ctx.modbusPoller()->blockSampled(sample);
            };

            emitPoll(1000);
            emitPoll(1200);
            QVERIFY(qFuzzyCompare(findConn(QStringLiteral("mb1")).actualPeriodMs, 200.0));
            QCOMPARE(findConn(QStringLiteral("mb1")).health, CommDiagnostics::Health::Healthy);

            diag->setPaused(true);
            clockMs += 60000;
            diag->setPaused(false);

            // First sample after resume re-anchors lastSampleAtMs without adding the 60s gap.
            emitPoll(clockMs + 200);
            QVERIFY(qFuzzyCompare(findConn(QStringLiteral("mb1")).actualPeriodMs, 200.0));
            QCOMPARE(findConn(QStringLiteral("mb1")).health, CommDiagnostics::Health::Healthy);

            // Second sample after resume measures normal 200ms period.
            emitPoll(clockMs + 200);
            QVERIFY(qFuzzyCompare(findConn(QStringLiteral("mb1")).actualPeriodMs, 200.0));
            QCOMPARE(findConn(QStringLiteral("mb1")).health, CommDiagnostics::Health::Healthy);
        }

        // Codex #5 & #6: RuntimeContext isolated loopback for S7 BOOL bit 3 & Modbus default slave filter.
        {
            QJsonObject mbRegPt = modbusPoint(QStringLiteral("mb_reg"), QStringLiteral("mbplc"), 0);
            {
                auto b = mbRegPt.value(QStringLiteral("binding")).toObject();
                b.insert(QStringLiteral("mbAccess"), QStringLiteral("RW"));
                b.insert(QStringLiteral("mbWriteFunc"), 6);
                // mbSlaveFilter intentionally omitted (defaults to -1 -> inherits card modbusSlave = 1).
                mbRegPt.insert(QStringLiteral("binding"), b);
            }
            const QJsonObject s7BitPt{
                {"name", "s7_bit3"},
                {"binding", QJsonObject{{"parseMode", "S7"},
                                        {"sourceCardId", "s7plc"},
                                        {"s7", QJsonObject{{"address", "DB1.DBX0.3"}, {"dataType", "BOOL"}}}}}};

            Project project;
            project.appName = QStringLiteral("IsolatedLoopbackProj");
            project.widgets = {
                QJsonObject{{"id", "s7plc"}, {"type", "S7ConfigCard"}},
                tcpCard("mbplc", 0, {{"defaultParser", "modbus_tcp"}, {"modbusSlave", 1}})};
            project.logic = {{"points", QJsonArray{s7BitPt, mbRegPt}}};

            RuntimeSurface surface;
            surface.build(project);
            auto *ctx = surface.context();
            auto *data = ctx->projectData();
            auto *sim = ctx->pointSimulator();
            QVERIFY(ctx && data && sim);
            sim->configureProject(project.logic, {});
            sim->setWriteIsolationEnabled(true);
            sim->setLoopbackWritesToManualPoints(true);

            PointSimulator::ChannelConfig bitCfg;
            bitCfg.mode = PointSimulator::Mode::Manual;
            bitCfg.manualValue = false;
            sim->setChannel(QStringLiteral("s7_bit3"), bitCfg);

            PointSimulator::ChannelConfig regCfg;
            regCfg.mode = PointSimulator::Mode::Manual;
            regCfg.manualValue = 10.0;
            sim->setChannel(QStringLiteral("mb_reg"), regCfg);
            sim->setRunning(true);

            // Codex #5: S7 DB1.DBX0.3 isolated write true loops back as true (not false).
            const CommandResult s7TrueCmd = CommandEncoder::s7FromProperties(
                {{"commandTargetId", "s7plc"},
                 {"s7Command", QJsonObject{{"address", "DB1.DBX0.3"}, {"dataType", "BOOL"}}}},
                QStringLiteral("1"));
            QVERIFY(s7TrueCmd.command);
            QVERIFY(!ctx->send(s7TrueCmd)); // Isolated from real hardware, looped back to simulator.
            QCOMPARE(data->sample(QStringLiteral("s7_bit3")).value.toBool(), true);

            const CommandResult s7FalseCmd = CommandEncoder::s7FromProperties(
                {{"commandTargetId", "s7plc"},
                 {"s7Command", QJsonObject{{"address", "DB1.DBX0.3"}, {"dataType", "BOOL"}}}},
                QStringLiteral("0"));
            QVERIFY(s7FalseCmd.command);
            QVERIFY(!ctx->send(s7FalseCmd));
            QCOMPARE(data->sample(QStringLiteral("s7_bit3")).value.toBool(), false);

            // Codex #6: Modbus card modbusSlave=1 -> default mbSlaveFilter=-1 ignores slave 2, accepts slave 1.
            const CommandResult mbWrongSlave = CommandEncoder::modbusFromProperties(
                {{"commandTargetId", "mbplc"},
                 {"mbSlave", 2},
                 {"mbFunc", "06 写单寄存器"}, // i18n: ignore
                 {"mbAddress", 0},
                 {"mbValue", "222"}});
            QVERIFY(mbWrongSlave.command);
            QVERIFY(!ctx->send(mbWrongSlave));
            QCOMPARE(data->sample(QStringLiteral("mb_reg")).value.toDouble(), 10.0);

            const CommandResult mbRightSlave = CommandEncoder::modbusFromProperties(
                {{"commandTargetId", "mbplc"},
                 {"mbSlave", 1},
                 {"mbFunc", "06 写单寄存器"}, // i18n: ignore
                 {"mbAddress", 0},
                 {"mbValue", "111"}});
            QVERIFY(mbRightSlave.command);
            QVERIFY(!ctx->send(mbRightSlave));
            QCOMPARE(data->sample(QStringLiteral("mb_reg")).value.toDouble(), 111.0);
            surface.clear();
        }

        // Codex #7: HistoryStore WAL concurrent read + write integrity (0-sleep).
        {
            const QString walDbPath = dir.filePath(QStringLiteral("wal_concurrent.sqlite"));
            HistoryStore store;
            QString err;
            QVERIFY2(store.openSession(walDbPath, QStringLiteral("WalProj"), QStringLiteral("Periodic"), 1000, {}, &err),
                     qPrintable(err));
            const qint64 sid = store.activeSessionId();
            QVERIFY(sid > 0);

            QList<HistorySample> b1;
            {
                HistorySample s;
                s.timestampMs = 1000;
                s.pointName = QStringLiteral("p1");
                s.numValue = 1.5;
                s.textValue = QStringLiteral("1.5");
                s.quality = static_cast<int>(DataQuality::Current);
                b1.append(std::move(s));
            }
            store.enqueueSamples(std::move(b1));
            store.flush();

            // Read concurrently while write session remains open in WAL mode.
            const auto rowsMid = HistoryStore::queryTableRows(walDbPath, sid, {}, 0, 0, 100, 0, &err);
            QVERIFY2(err.isEmpty(), qPrintable(err));
            QCOMPARE(rowsMid.size(), 1);

            QList<HistorySample> b2;
            {
                HistorySample s;
                s.timestampMs = 2000;
                s.pointName = QStringLiteral("p1");
                s.numValue = 2.5;
                s.textValue = QStringLiteral("2.5");
                s.quality = static_cast<int>(DataQuality::Current);
                b2.append(std::move(s));
            }
            store.enqueueSamples(std::move(b2));
            store.flush();

            const auto rowsEnd = HistoryStore::queryTableRows(walDbPath, sid, {}, 0, 0, 100, 0, &err);
            QVERIFY2(err.isEmpty(), qPrintable(err));
            QCOMPARE(rowsEnd.size(), 2);
            QCOMPARE(store.writtenSamples(), quint64(2));
            store.closeSession(3000);
        }

        // Codex #8 & #9: DataRecorder OnChange >2^53 int64 exact diff + CSV auto-flush on 1s window.
        {
            const QJsonObject logic{{"points", QJsonArray{QJsonObject{{"name", "counter"}}}}};
            ProjectData data;
            data.configure(logic);

            DataRecorder recorder(&data);
            qint64 recClock = 1710500000000LL;
            recorder.setClock([&] { return recClock; });
            recorder.configureProject(logic, QStringLiteral("Int64RecProj"), {});

            const DataSource src{QStringLiteral("dev"), 1, {}};
            const auto pushCounter = [&](qint64 val) {
                data.setSample(QStringLiteral("counter"), QVariant(val), src, DataQuality::Current);
                data.evaluate();
            };

            // Deadband 0.0: 2^53 (9007199254740992) -> 2^53 + 1 (9007199254740993) must NOT be suppressed.
            {
                DataRecorder::Config cfg;
                cfg.recordAllPoints = true;
                cfg.mode = DataRecorder::Mode::OnChange;
                cfg.changeDeadband = 0.0;
                cfg.enableSqlite = false;
                cfg.enableCsv = true;
                cfg.outputDir = dir.filePath(QStringLiteral("int64_db0"));
                cfg.filePrefix = QStringLiteral("i64_zero");
                recorder.setConfig(cfg);

                QString err;
                QVERIFY2(recorder.start(&err), qPrintable(err));
                const QString csvPath = recorder.status().currentCsvPath;

                pushCounter(9007199254740992LL);
                QCOMPARE(recorder.status().recordedRows, quint64(1));

                // Advance clock by 1000ms so the second row also triggers automatic CSV flush without calling flush().
                recClock += 1000;
                pushCounter(9007199254740993LL);
                QCOMPARE(recorder.status().recordedRows, quint64(2));

                QFile csvFile(csvPath);
                QVERIFY(csvFile.open(QIODevice::ReadOnly));
                const QString csvContent = QString::fromUtf8(csvFile.readAll().mid(3));
                QVERIFY(csvContent.contains(QStringLiteral("9007199254740992")));
                QVERIFY(csvContent.contains(QStringLiteral("9007199254740993")));
                recorder.stop();
            }

            // Deadband 5.0: +2 suppressed, +5 suppressed, +8 recorded.
            {
                DataRecorder::Config cfg;
                cfg.recordAllPoints = true;
                cfg.mode = DataRecorder::Mode::OnChange;
                cfg.changeDeadband = 5.0;
                cfg.enableSqlite = false;
                cfg.enableCsv = true;
                cfg.outputDir = dir.filePath(QStringLiteral("int64_db5"));
                cfg.filePrefix = QStringLiteral("i64_five");
                recorder.setConfig(cfg);

                QString err;
                QVERIFY2(recorder.start(&err), qPrintable(err));

                recClock += 100;
                pushCounter(9007199254740992LL);
                QCOMPARE(recorder.status().recordedRows, quint64(1));

                recClock += 100;
                pushCounter(9007199254740994LL); // |+2| <= 5 -> suppressed
                QCOMPARE(recorder.status().recordedRows, quint64(1));

                recClock += 100;
                pushCounter(9007199254740997LL); // |+5| <= 5 -> suppressed
                QCOMPARE(recorder.status().recordedRows, quint64(1));

                recClock += 100;
                pushCounter(9007199254741000LL); // |+8| > 5 -> recorded
                QCOMPARE(recorder.status().recordedRows, quint64(2));

                recorder.stop();
            }
        }

        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void playerWindowFaultRecorderAndRecipeButtons()
    {
        Project project;
        project.appName = QStringLiteral("PlayerV013Test");
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("TargetSpeed")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 1200.0}}}}};

        PlayerWindow player(project, nullptr, true);
        auto *faultBtn = player.findChild<QPushButton *>(QStringLiteral("playerFaultRecorderButton"));
        auto *recipeBtn = player.findChild<QPushButton *>(QStringLiteral("playerRecipeManagerButton"));
        QVERIFY(faultBtn);
        QVERIFY(recipeBtn);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto *fault = player.surface()->context()->faultRecorder();
        auto *recipe = player.surface()->context()->recipeManager();
        QVERIFY(fault);
        QVERIFY(recipe);
        FaultRecorder::Config fcfg = fault->config();
        fcfg.outputDir = dir.path();
        fault->setConfig(fcfg);
        recipe->setStorageFilePathForTest(dir.filePath(QStringLiteral("recipes.json")));

        QVERIFY(fault->setArmed(true));
        QCOMPARE(faultBtn->text(), QStringLiteral("故障录波 (监测中)")); // i18n: ignore
        fault->stop();
        QCOMPARE(faultBtn->text(), QStringLiteral("故障录波")); // i18n: ignore

        faultBtn->click();
        recipeBtn->click();
        QCoreApplication::processEvents();
        QWidget *faultWin = nullptr;
        QWidget *recipeWin = nullptr;
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == QLatin1String("faultRecorderWindow"))
                faultWin = w;
            else if (w->objectName() == QLatin1String("recipeManagerWindow"))
                recipeWin = w;
        }
        QVERIFY(faultWin);
        QVERIFY(recipeWin);
        faultWin->close();
        recipeWin->close();
        QCoreApplication::processEvents();
    }

    void pr84CodexReviewRegressions()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // 1 & 2. RecipeManager: full-precision capture (no decimals truncation) and exact 64-bit integer comparison.
        {
            ProjectData data;
            const QJsonObject logic{
                {QStringLiteral("points"),
                 QJsonArray{
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("FineGain")},
                                 {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                 {QStringLiteral("decimals"), 1},
                                 {QStringLiteral("initialValue"), 12.345}},
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("BigCounter")},
                                 {QStringLiteral("decimals"), 0},
                                 {QStringLiteral("binding"),
                                  QJsonObject{{QStringLiteral("parseMode"), QStringLiteral("Modbus")},
                                              {QStringLiteral("mbArea"), QStringLiteral("保持寄存器")}, // i18n: ignore
                                              {QStringLiteral("mbAccess"), QStringLiteral("RW")},
                                              {QStringLiteral("mbRegIndex"), 0},
                                              {QStringLiteral("mbDataType"), QStringLiteral("int64")}}}},
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("BigUnsigned")},
                                 {QStringLiteral("decimals"), 0},
                                 {QStringLiteral("binding"),
                                  QJsonObject{{QStringLiteral("parseMode"), QStringLiteral("Modbus")},
                                              {QStringLiteral("mbArea"), QStringLiteral("保持寄存器")}, // i18n: ignore
                                              {QStringLiteral("mbAccess"), QStringLiteral("RW")},
                                              {QStringLiteral("mbRegIndex"), 4},
                                              {QStringLiteral("mbDataType"), QStringLiteral("uint64")}}}}}}};
            data.configure(logic);
            const DataSource src{QStringLiteral("mb1"), 1, QStringLiteral("127.0.0.1:502")};
            data.setSample(QStringLiteral("BigCounter"), QVariant(qint64(9007199254740992LL)), src,
                           DataQuality::Current);
            data.setSample(QStringLiteral("BigUnsigned"), QVariant(quint64(18446744073709551615ULL)), src,
                           DataQuality::Current);
            data.evaluate();

            RecipeManager mgr(&data);
            mgr.setStorageFilePathForTest(dir.filePath(QStringLiteral("pr84_recipes.json")));
            mgr.configureProject(logic, QStringLiteral("PR84Precision"));

            const QString rid = mgr.createRecipeFromCurrent(QStringLiteral("ExactSnap"));
            QVERIFY(!rid.isEmpty());
            const auto rec = mgr.recipeById(rid);
            QVERIFY(rec.has_value());

            QHash<QString, QString> targets;
            for (const auto &it : rec->items)
                targets.insert(it.pointName, it.targetValue);
            QCOMPARE(targets.value(QStringLiteral("FineGain")), QStringLiteral("12.345"));
            QCOMPARE(targets.value(QStringLiteral("BigCounter")), QStringLiteral("9007199254740992"));
            QCOMPARE(targets.value(QStringLiteral("BigUnsigned")), QStringLiteral("18446744073709551615"));

            // All captured values must compare Equal immediately.
            const auto equalRows = mgr.compareRecipe(rid, 0.001);
            QCOMPARE(equalRows.size(), 3);
            for (const auto &row : equalRows) {
                QCOMPARE(row.status, RecipeManager::DiffStatus::Equal);
                if (row.point.name == QLatin1String("FineGain"))
                    QCOMPARE(row.currentText, QStringLiteral("12.345"));
            }

            // updateRecipeFromCurrent must also preserve full precision.
            QVERIFY(data.setParameter(QStringLiteral("FineGain"), QStringLiteral("98.7654")));
            QString updErr;
            QVERIFY2(mgr.updateRecipeFromCurrent(rid, true, &updErr), qPrintable(updErr));
            const auto recUpd = mgr.recipeById(rid);
            QVERIFY(recUpd.has_value());
            QString updatedFine;
            for (const auto &it : recUpd->items) {
                if (it.pointName == QLatin1String("FineGain"))
                    updatedFine = it.targetValue;
            }
            QCOMPARE(updatedFine, QStringLiteral("98.7654"));

            // Exact 64-bit integer diff above 2^53: 9007199254740992 vs 9007199254740993 must NOT collapse to Equal.
            RecipeManager::Recipe shifted = *recUpd;
            for (auto &it : shifted.items) {
                if (it.pointName == QLatin1String("BigCounter"))
                    it.targetValue = QStringLiteral("9007199254740993");
                else if (it.pointName == QLatin1String("BigUnsigned"))
                    it.targetValue = QStringLiteral("18446744073709551614");
            }
            QString saveErr;
            QVERIFY2(mgr.saveRecipe(shifted, &saveErr), qPrintable(saveErr));

            const auto diffTight = mgr.compareRecipe(rid, 0.001);
            for (const auto &row : diffTight) {
                if (row.point.name == QLatin1String("BigCounter")) {
                    QCOMPARE(row.status, RecipeManager::DiffStatus::Different);
                    QCOMPARE(row.deltaText, QStringLiteral("+1"));
                } else if (row.point.name == QLatin1String("BigUnsigned")) {
                    QCOMPARE(row.status, RecipeManager::DiffStatus::Different);
                    QCOMPARE(row.deltaText, QStringLiteral("-1"));
                }
            }
            // With tolerance 1.0, exact diff of 1 matches.
            const auto diffTol1 = mgr.compareRecipe(rid, 1.0);
            for (const auto &row : diffTol1) {
                if (row.point.name == QLatin1String("BigCounter") || row.point.name == QLatin1String("BigUnsigned"))
                    QCOMPARE(row.status, RecipeManager::DiffStatus::Equal);
            }
        }

        // 3. FaultRecorder: independent pre/post sample budgets & explicit post-cap truncation event.
        {
            ProjectData data;
            CommHub hub;
            const QJsonObject logic{
                {QStringLiteral("points"),
                 QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("P1")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), 1.0}},
                            QJsonObject{{QStringLiteral("name"), QStringLiteral("P2")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), 2.0}}}}};
            data.configure(logic);

            FaultRecorder rec(&data, &hub);
            qint64 clockMs = 1700000000000LL;
            rec.setClock([&]() { return clockMs; });
            // Pre-cap = 4 samples (2 frames x 2 points), Post-cap = 3 samples.
            rec.setCaptureSampleLimitsForTest(4, 3);
            rec.configureProject(logic, QStringLiteral("BudgetTest"));
            FaultRecorder::Config cfg;
            cfg.preTriggerSec = 10;
            cfg.postTriggerSec = 5;
            cfg.sampleIntervalMs = 100;
            cfg.recordAllPoints = true;
            cfg.outputDir = dir.filePath(QStringLiteral("budget_db"));
            rec.setConfig(cfg);

            QString err;
            QVERIFY2(rec.setArmed(true, &err), qPrintable(err)); // frame @ t+0 (2 samples)
            clockMs += 1000;
            rec.sampleNow(); // frame @ t+1000
            clockMs += 1000;
            rec.sampleNow(); // frame @ t+2000
            clockMs += 1000;
            rec.sampleNow(); // frame @ t+3000 (newest pre-trigger frame)

            // Trigger at t+3000: pre-trigger must retain ONLY the 2 newest frames (t+2000 & t+3000 => 4 samples).
            QVERIFY2(rec.triggerManual(QStringLiteral("BudgetTrigger"), &err), qPrintable(err));

            // Post-trigger frames must NOT be starved by pre-trigger cap!
            clockMs += 1000;
            rec.sampleNow(); // +2 post samples (total post = 2 <= 3)
            clockMs += 1000;
            rec.sampleNow(); // +1 post sample (total post = 3, hits cap -> truncation notice event!)
            clockMs += 1000;
            rec.sampleNow(); // skipped beyond post cap, no duplicate truncation notice

            clockMs += 5000;
            rec.stepCapture(); // finalizes synchronously since m_clock is set
            QCOMPARE(rec.status().capturedFaultCount, quint64(1));
            const qint64 fid = rec.status().lastFaultId;
            QVERIFY(fid > 0);

            const auto summary = HistoryStore::getFaultRecord(rec.effectiveSqlitePath(), fid, &err);
            QVERIFY2(summary.has_value(), qPrintable(err));
            // 4 pre samples + 3 post samples = 7 samples total.
            QCOMPARE(summary->sampleCount, qint64(7));
            // Earliest sample must be t+2000 (newest pre frames kept, older t+0 and t+1000 dropped).
            QCOMPARE(summary->startAtMs, 1700000002000LL);

            const auto events = HistoryStore::queryFaultEvents(rec.effectiveSqlitePath(), fid, &err);
            int truncNotices = 0;
            for (const auto &ev : events) {
                if (ev.summary.contains(QStringLiteral("已截断后续波形采样"))) // i18n: ignore
                    ++truncNotices;
            }
            QCOMPARE(truncNotices, 1);
            rec.stop();
        }

        // 4. Direct ProjectData::setParameter(), RuntimeContext::writeDataPoint(), and AutomationEngine::SetParameter
        //    must all record exactly one operation event with accurate actor and no duplicates.
        {
            Project project;
            project.appName = QStringLiteral("OpAuditTest");
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("Setpoint")},
                                 {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                 {QStringLiteral("initialValue"), 100.0}},
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("TriggerFlag")},
                                 {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                 {QStringLiteral("initialValue"), false}},
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("AutoTarget")},
                                 {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                 {QStringLiteral("initialValue"), 0.0}}}},
                {QStringLiteral("rules"),
                 QJsonArray{QJsonObject{
                     {QStringLiteral("id"), QStringLiteral("r1")},
                     {QStringLiteral("enabled"), true},
                     {QStringLiteral("trigger"), AutomationTrigger::ConditionRising},
                     {QStringLiteral("condition"), QStringLiteral("T['TriggerFlag']")},
                     {QStringLiteral("actions"),
                      QJsonArray{QJsonObject{{QStringLiteral("kind"), AutomationActionKind::SetParameter},
                                             {QStringLiteral("target"), QStringLiteral("AutoTarget")},
                                             {QStringLiteral("expression"), QStringLiteral("777")}}}}}}}};

            RuntimeContext ctx;
            ctx.configureData(project);
            ctx.setActive(true);

            auto *fault = ctx.faultRecorder();
            QVERIFY(fault);
            qint64 clockMs = 1700000100000LL;
            fault->setClock([&]() { return clockMs; });
            FaultRecorder::Config cfg;
            cfg.preTriggerSec = 10;
            cfg.postTriggerSec = 5;
            cfg.captureOperations = true;
            cfg.outputDir = dir.filePath(QStringLiteral("op_audit_db"));
            fault->setConfig(cfg);
            QVERIFY(fault->setArmed(true));

            QList<QPair<QString, QString>> observedOps;
            QObject::connect(&ctx, &RuntimeContext::operationPerformed, &ctx,
                             [&](const QString &actor, const QString &target, const QString &summary) {
                                 observedOps.append({actor, target + QLatin1Char('|') + summary});
                             });

            // (a) Direct ProjectData::setParameter (as LineEdit/ToggleSwitch/ProjectDataView do)
            clockMs += 100;
            QVERIFY(ctx.projectData()->setParameter(QStringLiteral("Setpoint"), QStringLiteral("250")));

            // (b) RuntimeContext::writeDataPoint with explicit actor (as RecipeManager does)
            clockMs += 100;
            QString writeErr;
            QVERIFY2(ctx.writeDataPoint(QStringLiteral("Setpoint"), 350.0, &writeErr, QStringLiteral("参数配方")), // i18n: ignore
                     qPrintable(writeErr));

            // (c) AutomationEngine SetParameter triggered by TriggerFlag rising edge
            clockMs += 100;
            QVERIFY(ctx.projectData()->setParameter(QStringLiteral("TriggerFlag"), QStringLiteral("true")));

            QCOMPARE(observedOps.size(), 4);
            QCOMPARE(observedOps.at(0).first, QStringLiteral("用户操作")); // i18n: ignore
            QVERIFY(observedOps.at(0).second.contains(QStringLiteral("Setpoint")));
            QCOMPARE(observedOps.at(1).first, QStringLiteral("参数配方")); // i18n: ignore
            QVERIFY(observedOps.at(1).second.contains(QStringLiteral("Setpoint")));
            // AutomationEngine runs inside evaluate() during TriggerFlag's setParameter, so AutoTarget logs with "联动规则"
            // and TriggerFlag logs with "用户操作".
            bool sawAutoRule = false;
            bool sawTriggerUser = false;
            for (int i = 2; i < observedOps.size(); ++i) {
                if (observedOps.at(i).first == QStringLiteral("联动规则") && // i18n: ignore
                    observedOps.at(i).second.contains(QStringLiteral("AutoTarget"))) {
                    sawAutoRule = true;
                }
                if (observedOps.at(i).first == QStringLiteral("用户操作") && // i18n: ignore
                    observedOps.at(i).second.contains(QStringLiteral("TriggerFlag"))) {
                    sawTriggerUser = true;
                }
            }
            QVERIFY(sawAutoRule);
            QVERIFY(sawTriggerUser);

            // Verify all 4 operations landed in the captured FaultRecord.
            clockMs += 100;
            QVERIFY(fault->triggerManual(QStringLiteral("OpAudit")));
            clockMs += 6000;
            fault->stepCapture();
            const qint64 fid = fault->status().lastFaultId;
            QVERIFY(fid > 0);
            QString err;
            const auto events = HistoryStore::queryFaultEvents(fault->effectiveSqlitePath(), fid, &err);
            int opEvents = 0;
            for (const auto &ev : events) {
                if (ev.kind == FaultEventKind::Operation)
                    ++opEvents;
            }
            QCOMPARE(opEvents, 4);
            fault->stop();
        }

        // 5. FaultRecorder: live (non-clock) async background persistence via FaultSaveWorker + flush() on stop().
        {
            ProjectData data;
            CommHub hub;
            const QJsonObject logic{
                {QStringLiteral("points"),
                 QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("LiveSignal")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), 42.0}}}}};
            data.configure(logic);

            FaultRecorder rec(&data, &hub);
            // Intentionally do NOT set m_clock so finalizeActiveCapture() dispatches asynchronously!
            rec.configureProject(logic, QStringLiteral("AsyncSaveTest"));
            FaultRecorder::Config cfg;
            cfg.preTriggerSec = 5;
            cfg.postTriggerSec = 2;
            cfg.sampleIntervalMs = 50;
            cfg.recordAllPoints = true;
            cfg.outputDir = dir.filePath(QStringLiteral("async_db"));
            rec.setConfig(cfg);

            QSignalSpy capturedSpy(&rec, &FaultRecorder::faultCaptured);
            QString err;
            QVERIFY2(rec.setArmed(true, &err), qPrintable(err));
            QVERIFY2(rec.triggerManual(QStringLiteral("AsyncFirst"), &err), qPrintable(err));
            QVERIFY2(rec.finalizeActiveCapture(&err), qPrintable(err));
            QCOMPARE(rec.state(), FaultRecorder::State::Armed);

            // Background thread completes asynchronously and notifies main thread via QueuedConnection.
            QTRY_COMPARE_WITH_TIMEOUT(capturedSpy.count(), 1, 5000);
            QCOMPARE(rec.status().capturedFaultCount, quint64(1));
            QVERIFY(!rec.hasPendingSaves());

            // Second capture finalized via stop() must flush synchronously without losing the record.
            QVERIFY2(rec.triggerManual(QStringLiteral("AsyncFlushOnStop"), &err), qPrintable(err));
            rec.stop();
            QVERIFY(!rec.hasPendingSaves());
            QCOMPARE(rec.status().capturedFaultCount, quint64(2));

            const auto records = HistoryStore::listFaultRecords(rec.effectiveSqlitePath(), &err);
            QVERIFY2(err.isEmpty(), qPrintable(err));
            QCOMPARE(records.size(), 2);
        }

        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void chartsMultiAxisStackedAndXyEnvelope()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const auto flushChartRefresh = [](RealtimeChartWidget *chart) {
            if (auto *timer = chart->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly)) {
                if (timer->isActive()) {
                    QMetaObject::invokeMethod(timer, "timeout");
                }
            }
        };

        // 1. Dual Y-Axis (左右双轴): Left=380.0, Right=0.041, NaN/Inf safe, exact cursor readout for both curves.
        {
            RuntimeContext context;
            context.setActive(true);
            const QJsonObject props{
                {QStringLiteral("title"), QStringLiteral("DualYTest")},
                {QStringLiteral("displayPoints"), 50},
                {QStringLiteral("plotMode"), QStringLiteral("时序曲线")}, // i18n: ignore
                {QStringLiteral("yAxisLayout"), QStringLiteral("左右双轴")}, // i18n: ignore
                {QStringLiteral("curveCount"), 2},
                {QStringLiteral("_curve_0_name"), QStringLiteral("HV")},
                {QStringLiteral("_curve_0_yAxis"), QStringLiteral("左轴")}, // i18n: ignore
                {QStringLiteral("_curve_1_name"), QStringLiteral("Leak")},
                {QStringLiteral("_curve_1_yAxis"), QStringLiteral("右轴")}, // i18n: ignore
            };
            std::unique_ptr<HmiWidget> widget(createHmiWidget(QStringLiteral("RealtimeChart"), props));
            auto *chart = dynamic_cast<RealtimeChartWidget *>(widget.get());
            QVERIFY(chart);
            widget->resize(560, 360);
            widget->attach(&context);
            widget->show();
            QCoreApplication::processEvents();

            QCOMPARE(chart->yAxisLayout(), QStringLiteral("左右双轴")); // i18n: ignore
            chart->appendSample(0, 380.0);
            chart->appendSample(1, 0.041);
            // NaN / Inf must be ignored safely without corrupting plot state or crashing.
            chart->appendSample(0, std::numeric_limits<double>::quiet_NaN());
            chart->appendSample(1, std::numeric_limits<double>::infinity());
            chart->appendSample(1, -std::numeric_limits<double>::infinity());
            flushChartRefresh(chart);
            QVERIFY(!widget->grab().isNull());

            auto *plot = widget->findChild<FluentQt::RealtimePlotWidget *>();
            QVERIFY(plot);
            const QPoint center = plot->rect().center();
            QTest::mouseClick(plot, Qt::LeftButton, Qt::NoModifier, center);
            QCoreApplication::processEvents();
            const QStringList cursorReadings = chart->headerReadings();
            QCOMPARE(cursorReadings.size(), 2);
            QCOMPARE(cursorReadings.at(0), QStringLiteral("380"));
            QCOMPARE(cursorReadings.at(1), QStringLiteral("0.041"));

            QTest::mouseDClick(plot, Qt::LeftButton, Qt::NoModifier, center);
            QCoreApplication::processEvents();

            // 2. Stacked Subplots (独立分栏): switch cleanly and render without crash.
            chart->setYAxisLayout(QStringLiteral("独立分栏")); // i18n: ignore
            QCOMPARE(chart->yAxisLayout(), QStringLiteral("独立分栏")); // i18n: ignore
            chart->appendSample(0, 382.5);
            chart->appendSample(1, 0.043);
            flushChartRefresh(chart);
            QVERIFY(!widget->grab().isNull());
        }

        // 3. X-Y Trajectory (X-Y 轨迹) + Pass/Fail Envelope [0..100] x [0..50].
        {
            RuntimeContext context;
            context.setActive(true);
            const QJsonObject props{
                {QStringLiteral("title"), QStringLiteral("XyEnvelopeTest")},
                {QStringLiteral("displayPoints"), 100},
                {QStringLiteral("plotMode"), QStringLiteral("X-Y 轨迹")}, // i18n: ignore
                {QStringLiteral("xyEnvelopeEnabled"), true},
                {QStringLiteral("xyEnvelopeXMin"), 0.0},
                {QStringLiteral("xyEnvelopeXMax"), 100.0},
                {QStringLiteral("xyEnvelopeYMin"), 0.0},
                {QStringLiteral("xyEnvelopeYMax"), 50.0},
                {QStringLiteral("curveCount"), 2},
                {QStringLiteral("_curve_0_name"), QStringLiteral("Pos")},
                {QStringLiteral("_curve_1_name"), QStringLiteral("Force")},
            };
            std::unique_ptr<HmiWidget> widget(createHmiWidget(QStringLiteral("RealtimeChart"), props));
            auto *chart = dynamic_cast<RealtimeChartWidget *>(widget.get());
            QVERIFY(chart);
            widget->resize(560, 360);
            widget->attach(&context);
            widget->show();
            QCoreApplication::processEvents();

            QCOMPARE(chart->plotMode(), QStringLiteral("X-Y 轨迹")); // i18n: ignore
            QVERIFY(chart->isXyEnvelopeEnabled());
            QCOMPARE(chart->xyPointCount(1), qsizetype(0));
            QVERIFY(!chart->isXyEnvelopeViolated());

            // (50, 25) -> inside envelope
            chart->appendSample(0, 50.0);
            chart->appendSample(1, 25.0);
            flushChartRefresh(chart);
            QCOMPARE(chart->xyPointCount(1), qsizetype(1));
            QVERIFY(!chart->isXyEnvelopeViolated());
            QVERIFY(!widget->grab().isNull());

            // (120, 25) -> violates X upper bound (each finite arrival pairs with latest finite value on the other channel)
            chart->appendSample(0, 120.0);
            chart->appendSample(1, 25.0);
            flushChartRefresh(chart);
            QCOMPARE(chart->xyPointCount(1), qsizetype(3));
            QVERIFY(chart->isXyEnvelopeViolated());
            QVERIFY(!widget->grab().isNull());

            // (40, 20) -> back inside envelope
            chart->appendSample(0, 40.0);
            chart->appendSample(1, 20.0);
            flushChartRefresh(chart);
            QCOMPARE(chart->xyPointCount(1), qsizetype(5));
            QVERIFY(!chart->isXyEnvelopeViolated());
            QVERIFY(!widget->grab().isNull());

            // Non-finite samples must not add invalid points.
            chart->appendSample(0, std::numeric_limits<double>::quiet_NaN());
            chart->appendSample(1, std::numeric_limits<double>::infinity());
            QCOMPARE(chart->xyPointCount(1), qsizetype(5));
        }

        // 4. DataRecorderWindow & FaultRecorderWindow stacked axis toggle.
        {
            const QJsonObject logic{
                {QStringLiteral("points"),
                 QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Voltage")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), 380.0}},
                            QJsonObject{{QStringLiteral("name"), QStringLiteral("Current")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), 0.041}}}}};
            ProjectData data;
            CommHub hub;
            data.configure(logic);

            DataRecorder recorder(&data);
            recorder.configureProject(logic, QStringLiteral("StackedAxisHistTest"));
            DataRecorder::Config recCfg;
            recCfg.outputDir = dir.filePath(QStringLiteral("hist_stacked"));
            recorder.setConfig(recCfg);
            openDataRecorderDialog(logic, &recorder, nullptr, 1);
            QPointer<QWidget> recWin;
            for (QWidget *w : QApplication::topLevelWidgets()) {
                if (w->objectName() == QLatin1String("dataRecorderWindow")) {
                    recWin = w;
                    break;
                }
            }
            QVERIFY(recWin);
            QVERIFY(!isDataRecorderStackedAxisMode(recWin));
            setDataRecorderStackedAxisMode(recWin, true);
            QVERIFY(isDataRecorderStackedAxisMode(recWin));
            QVERIFY(!recWin->grab().isNull());
            setDataRecorderStackedAxisMode(recWin, false);
            QVERIFY(!isDataRecorderStackedAxisMode(recWin));
            recWin->close();
            QTRY_VERIFY(recWin.isNull());

            FaultRecorder faultRecorder(&data, &hub);
            faultRecorder.configureProject(logic, QStringLiteral("StackedAxisFaultTest"));
            FaultRecorder::Config faultCfg;
            faultCfg.outputDir = dir.filePath(QStringLiteral("fault_stacked"));
            faultRecorder.setConfig(faultCfg);
            openFaultRecorderDialog(logic, &faultRecorder, nullptr, 1);
            QPointer<QWidget> faultWin;
            for (QWidget *w : QApplication::topLevelWidgets()) {
                if (w->objectName() == QLatin1String("faultRecorderWindow")) {
                    faultWin = w;
                    break;
                }
            }
            QVERIFY(faultWin);
            QVERIFY(!isFaultRecorderStackedAxisMode(faultWin));
            setFaultRecorderStackedAxisMode(faultWin, true);
            QVERIFY(isFaultRecorderStackedAxisMode(faultWin));
            QVERIFY(!faultWin->grab().isNull());
            setFaultRecorderStackedAxisMode(faultWin, false);
            QVERIFY(!isFaultRecorderStackedAxisMode(faultWin));
            faultWin->close();
            QTRY_VERIFY(faultWin.isNull());
        }
    }

    void accessControlAuditAndAutomationBypass()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList initialConnections = QSqlDatabase::connectionNames();

        RuntimePolicy policy;
        policy.accessControl.enabled = true;
        policy.accessControl.defaultRole = AccessRole::Observer;
        policy.accessControl.autoLockMinutes = 5;
        policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("4321")));

        Project project;
        project.appName = QStringLiteral("AccessAuditTest");
        project.runtimePolicy = policy.toJson();
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("engBtn")},
                        {QStringLiteral("type"), QStringLiteral("PushButton")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 10},
                                                                 {QStringLiteral("w"), 120},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("text"), QStringLiteral("Start")},
                                     {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                     {QStringLiteral("command"), QStringLiteral("ENG_START")},
                                     {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                     {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                     {QStringLiteral("requiredRole"), QStringLiteral("engineer")}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("engSend")},
                        {QStringLiteral("type"), QStringLiteral("DataSendCard")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 60},
                                                                 {QStringLiteral("w"), 360},
                                                                 {QStringLiteral("h"), 150}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("title"), QStringLiteral("ManualSend")},
                                     {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                     {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                     {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                     {QStringLiteral("requiredRole"), QStringLiteral("engineer")}}}}};
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{
                 QJsonObject{{QStringLiteral("name"), QStringLiteral("SensorTrip")},
                             {QStringLiteral("binding"),
                              QJsonObject{{QStringLiteral("parseMode"), ParseMode::KeyValue},
                                          {QStringLiteral("key"), QStringLiteral("trip")}}}},
                 QJsonObject{{QStringLiteral("name"), QStringLiteral("AutoValue")},
                             {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                             {QStringLiteral("initialValue"), 0.0}}}},
            {QStringLiteral("rules"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("id"), QStringLiteral("autoRule")},
                 {QStringLiteral("enabled"), true},
                 {QStringLiteral("trigger"), AutomationTrigger::ConditionRising},
                 {QStringLiteral("condition"), QStringLiteral("T['SensorTrip'] > 0")},
                 {QStringLiteral("actions"),
                  QJsonArray{QJsonObject{{QStringLiteral("kind"), AutomationActionKind::SetParameter},
                                         {QStringLiteral("target"), QStringLiteral("AutoValue")},
                                         {QStringLiteral("expression"), QStringLiteral("99")}},
                             QJsonObject{{QStringLiteral("kind"), AutomationActionKind::TriggerButton},
                                         {QStringLiteral("target"), QStringLiteral("engBtn")}}}}}}}};

        RuntimeSurface surface;
        surface.build(project, true);
        RuntimeContext *ctx = surface.context();
        QVERIFY(ctx && ctx->accessController() && ctx->auditStore());

        const QString auditDbPath = dir.filePath(QStringLiteral("audit.sqlite"));
        ctx->auditStore()->configureProject(project.appName, QStringLiteral("access-audit-test"), auditDbPath);

        qint64 clockMs = 1000;
        ctx->accessController()->setClock([&clockMs]() { return clockMs; });

        FakeLink link;
        ctx->hub()->addLink(&link, QStringLiteral("link1"));

        auto *engBtnWidget = ctx->registeredWidget(QStringLiteral("engBtn"));
        auto *engSendWidget = ctx->registeredWidget(QStringLiteral("engSend"));
        QVERIFY(engBtnWidget && engSendWidget);
        auto *pushBtn = engBtnWidget->findChild<QPushButton *>();
        auto *sendInput = engSendWidget->findChild<QLineEdit *>();
        auto *sendBtn = buttonFor(engSendWidget, QStringLiteral("发送"));
        QVERIFY(pushBtn && sendInput && sendBtn);
        sendInput->setText(QStringLiteral("MANUAL_PAYLOAD"));

        // 1. Denied at Observer: neither PushButton nor DataSendCard sends bytes; both log Denied in AuditStore.
        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Observer);
        ctx->accessController()->setPromptHandlerForTest(
            [](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> { return std::nullopt; });

        pushBtn->click();
        sendBtn->click();
        QCOMPARE(link.sent.size(), 0);

        ctx->auditStore()->flush();
        QString auditErr;
        auto logs = AuditStore::queryLogs(auditDbPath, {}, {}, QStringLiteral("Denied"), 100, &auditErr);
        QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
        QCOMPARE(logs.size(), 2);

        // 2. Providing Engineer PIN "4321" elevates to Engineer, allows both sends, and logs Submitted.
        ctx->accessController()->setPromptHandlerForTest(
            [](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> {
                return QPair<AccessRole, QString>{AccessRole::Engineer, QStringLiteral("4321")};
            });

        pushBtn->click();
        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Engineer);
        QCOMPARE(link.sent.size(), 1);
        QCOMPARE(link.sent.at(0), QByteArray("ENG_START"));

        sendBtn->click();
        QCOMPARE(link.sent.size(), 2);
        QCOMPARE(link.sent.at(1), QByteArray("MANUAL_PAYLOAD"));

        ctx->auditStore()->flush();
        const auto submittedLogs =
            AuditStore::queryLogs(auditDbPath, {}, QStringLiteral("engineer"), QStringLiteral("Submitted"), 100, &auditErr);
        QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
        QVERIFY(submittedLogs.size() >= 2);

        // 3. Advance injected clock by 5 minutes -> auto-lock back to Observer.
        clockMs += 5LL * 60000LL;
        ctx->accessController()->checkInactivityTimeout();
        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Observer);

        // 4. While locked at Observer (with denying prompt handler), AutomationEngine still writes & triggers engBtn!
        ctx->accessController()->setPromptHandlerForTest(
            [](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> { return std::nullopt; });
        ctx->projectData()->setSample(QStringLiteral("SensorTrip"), 1.0, DataSource{QStringLiteral("link1"), 0, {}},
                                      DataQuality::Current);
        ctx->projectData()->evaluate();

        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Observer);
        QCOMPARE(ctx->projectData()->sample(QStringLiteral("AutoValue")).value.toDouble(), 99.0);
        QCOMPARE(link.sent.size(), 3);
        QCOMPARE(link.sent.at(2), QByteArray("ENG_START"));

        ctx->auditStore()->flush();
        const auto allLogs = AuditStore::queryLogs(auditDbPath, {}, {}, {}, 100, &auditErr);
        QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
        int automationEntries = 0;
        for (const auto &entry : allLogs) {
            if (entry.actorSource == QLatin1String("Automation")) {
                ++automationEntries;
            }
        }
        QVERIFY(automationEntries >= 2);

        ctx->hub()->removeLink(&link);
        surface.clear();
        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void historyStoreDropTelemetryPropagation()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList initialConnections = QSqlDatabase::connectionNames();

        // 1. Direct HistoryStore burst exceeding setMaxPendingSamplesForTest(5).
        {
            HistoryStore store;
            store.setMaxPendingSamplesForTest(5);
            const QString dbPath = dir.filePath(QStringLiteral("drop_direct.sqlite"));
            QString err;
            QVERIFY2(store.openSession(dbPath, QStringLiteral("DropTest"), QStringLiteral("Periodic"), 1700000000000LL,
                                       {}, &err),
                     qPrintable(err));

            QList<HistorySample> burst;
            burst.reserve(15);
            for (int i = 0; i < 15; ++i) {
                burst.append(HistorySample{1700000000000LL + i * 10, QStringLiteral("Ch0"), double(i), QString(),
                                           int(DataQuality::Current)});
            }
            store.enqueueSamples(std::move(burst));
            store.flush();
            QCOMPARE(store.droppedSamples(), quint64(10));
            QCOMPARE(store.writtenSamples(), quint64(5));
            QCOMPARE(store.pendingQueueDepth(), 0);
            store.closeSession(1700000001000LL);
        }

        // 2. Propagation through DataRecorder::status().droppedSamples and DataRecorderWindow status banner.
        {
            QJsonArray points;
            for (int i = 0; i < 8; ++i) {
                points.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("P%1").arg(i)},
                                          {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                          {QStringLiteral("initialValue"), double(i)}});
            }
            const QJsonObject logic{{QStringLiteral("points"), points}};
            ProjectData data;
            data.configure(logic);

            DataRecorder recorder(&data);
            qint64 clockMs = 1700000010000LL;
            recorder.setClock([&clockMs]() { return clockMs; });
            recorder.configureProject(logic, QStringLiteral("DropPropTest"));
            auto *store = recorder.findChild<HistoryStore *>();
            QVERIFY(store);
            store->setMaxPendingSamplesForTest(3);

            DataRecorder::Config cfg;
            cfg.enableSqlite = true;
            cfg.enableCsv = false;
            cfg.recordAllPoints = true;
            cfg.outputDir = dir.filePath(QStringLiteral("drop_rec"));
            recorder.setConfig(cfg);

            QString err;
            QVERIFY2(recorder.start(&err), qPrintable(err));
            // Capturing 8 points in one row exceeds the limit of 3 -> drops 5 samples deterministically.
            recorder.recordNow();
            recorder.flush();
            QVERIFY(recorder.status().droppedSamples >= quint64(5));

            openDataRecorderDialog(logic, &recorder, nullptr, 0);
            QPointer<QWidget> win;
            for (QWidget *w : QApplication::topLevelWidgets()) {
                if (w->objectName() == QLatin1String("dataRecorderWindow")) {
                    win = w;
                    break;
                }
            }
            QVERIFY(win);
            auto *statusLabel = win->findChild<QLabel *>(QStringLiteral("recorderStatusLabel"));
            QVERIFY(statusLabel);
            QVERIFY2(statusLabel->text().contains(QStringLiteral("丢弃")) ||
                         statusLabel->text().contains(QStringLiteral("Dropped")),
                     qPrintable(statusLabel->text()));
            win->close();
            QTRY_VERIFY(win.isNull());
            recorder.stop();
        }

        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void autoConnectAutoReconnectAndEndpointOverrides()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString prevBaseDir = EndpointOverrides::baseDir();
        const auto restoreBaseDir = qScopeGuard([prevBaseDir]() { EndpointOverrides::setBaseDirForTest(prevBaseDir); });
        EndpointOverrides::setBaseDirForTest(dir.filePath(QStringLiteral("overrides")));

        // 1. EndpointOverrides persistence & secret stripping.
        {
            const QString key = QStringLiteral("line-a-station-01");
            const QJsonObject input{
                {QStringLiteral("host"), QStringLiteral("10.20.30.40")},
                {QStringLiteral("port"), 1883},
                {QStringLiteral("username"), QStringLiteral("operator")},
                {QStringLiteral("password"), QStringLiteral("TopSecret123")},
                {QStringLiteral("nested"), QJsonObject{{QStringLiteral("password"), QStringLiteral("NestedSecret")},
                                                       {QStringLiteral("apiToken"), QStringLiteral("tok-999")},
                                                       {QStringLiteral("endpoint"), QStringLiteral("opc.tcp://plc:4840")}}},
            };
            QVERIFY(EndpointOverrides::saveCardOverride(key, QStringLiteral("mqtt1"), input));

            const QJsonObject loaded = EndpointOverrides::loadCardOverride(key, QStringLiteral("mqtt1"));
            QCOMPARE(loaded.value(QStringLiteral("host")).toString(), QStringLiteral("10.20.30.40"));
            QCOMPARE(loaded.value(QStringLiteral("port")).toInt(), 1883);
            QCOMPARE(loaded.value(QStringLiteral("username")).toString(), QStringLiteral("operator"));
            QVERIFY(!loaded.contains(QStringLiteral("password")));
            const QJsonObject nested = loaded.value(QStringLiteral("nested")).toObject();
            QCOMPARE(nested.value(QStringLiteral("endpoint")).toString(), QStringLiteral("opc.tcp://plc:4840"));
            QVERIFY(!nested.contains(QStringLiteral("password")));
            QVERIFY(!nested.contains(QStringLiteral("apiToken")));

            QFile rawFile(EndpointOverrides::filePath(key));
            QVERIFY(rawFile.open(QIODevice::ReadOnly));
            const QByteArray rawBytes = rawFile.readAll();
            QVERIFY(!rawBytes.contains("TopSecret123"));
            QVERIFY(!rawBytes.contains("NestedSecret"));
            QVERIFY(!rawBytes.contains("tok-999"));
        }

        // 2. TcpConfigCardWidget autoConnect, autoReconnect on server drop, and manual disconnect cancellation.
        {
            QTcpServer server;
            QVERIFY(server.listen(QHostAddress::LocalHost, 0));
            QList<QPointer<QTcpSocket>> acceptedSockets;
            QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
                while (QTcpSocket *sock = server.nextPendingConnection()) {
                    acceptedSockets.append(sock);
                }
            });

            Project project;
            project.appName = QStringLiteral("AutoReconnectTcpTest");
            project.widgets = QJsonArray{QJsonObject{
                {QStringLiteral("id"), QStringLiteral("tcpAuto")},
                {QStringLiteral("type"), QStringLiteral("TcpConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                         {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 360},
                                                         {QStringLiteral("h"), 240}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("mode"), QStringLiteral("TCP客户端")}, // i18n: ignore
                             {QStringLiteral("defaultHost"), QStringLiteral("127.0.0.1")},
                             {QStringLiteral("defaultPort"), int(server.serverPort())},
                             {QStringLiteral("autoConnect"), true},
                             {QStringLiteral("autoReconnect"), true},
                             {QStringLiteral("reconnectIntervalMs"), 200}}}}};

            RuntimeSurface surface;
            surface.build(project, true);
            auto *card = dynamic_cast<TcpConfigCardWidget *>(
                surface.context()->registeredWidget(QStringLiteral("tcpAuto")));
            QVERIFY(card);

            // Auto-connects automatically on attach/activate.
            QTRY_VERIFY_WITH_TIMEOUT(acceptedSockets.size() >= 1 &&
                                         card->connectionState(0) == TcpConfigCardWidget::State::Connected,
                                     3000);
            const int firstCount = int(acceptedSockets.size());

            // Drop client socket on server side -> card reconnects automatically.
            QVERIFY(acceptedSockets.last());
            acceptedSockets.last()->disconnectFromHost();
            acceptedSockets.last()->close();
            QTRY_VERIFY_WITH_TIMEOUT(acceptedSockets.size() > firstCount &&
                                         card->connectionState(0) == TcpConfigCardWidget::State::Connected,
                                     3000);
            const int reconnectedCount = int(acceptedSockets.size());

            // Manual disconnect stops reconnect timer and does NOT reconnect.
            auto *disconnectBtn = buttonFor(card, QStringLiteral("断开"));
            QVERIFY(disconnectBtn);
            disconnectBtn->click();
            QTRY_COMPARE_WITH_TIMEOUT(card->connectionState(0), TcpConfigCardWidget::State::Disconnected, 2000);

            bool anyActiveReconnectTimer = false;
            for (QTimer *t : card->findChildren<QTimer *>(QString(), Qt::FindDirectChildrenOnly)) {
                if (t->isActive()) {
                    anyActiveReconnectTimer = true;
                }
            }
            QVERIFY(!anyActiveReconnectTimer);
            QTest::qWait(350);
            QCOMPARE(acceptedSockets.size(), reconnectedCount);
            QCOMPARE(card->connectionState(0), TcpConfigCardWidget::State::Disconnected);

            surface.clear();
        }
    }

    void v015AdversarialRegressionSuite()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList initialConnections = QSqlDatabase::connectionNames();

        const auto flushChartRefresh = [](RealtimeChartWidget *chart) {
            if (auto *timer = chart->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly)) {
                if (timer->isActive()) {
                    QMetaObject::invokeMethod(timer, "timeout");
                }
            }
        };

        // 1. P0-09 Tick Infinite-Loop Regression: extreme large floats 1e16 and 1e16 + 2.0 across
        //    RealtimeChart (Dual-Y, Stacked, X-Y) and DataRecorderWindow / FaultRecorderWindow stacked mode.
        {
            RuntimeContext context;
            context.setActive(true);
            const double bigA = 1e16;
            const double bigB = 1e16 + 2.0;

            // Dual-Y and Stacked RealtimeChart
            {
                const QJsonObject props{
                    {QStringLiteral("title"), QStringLiteral("LargeFloatChart")},
                    {QStringLiteral("displayPoints"), 20},
                    {QStringLiteral("plotMode"), QStringLiteral("时序曲线")}, // i18n: ignore
                    {QStringLiteral("yAxisLayout"), QStringLiteral("左右双轴")}, // i18n: ignore
                    {QStringLiteral("curveCount"), 2},
                    {QStringLiteral("_curve_0_name"), QStringLiteral("LeftBig")},
                    {QStringLiteral("_curve_0_yAxis"), QStringLiteral("左轴")}, // i18n: ignore
                    {QStringLiteral("_curve_1_name"), QStringLiteral("RightBig")},
                    {QStringLiteral("_curve_1_yAxis"), QStringLiteral("右轴")}, // i18n: ignore
                };
                std::unique_ptr<HmiWidget> widget(createHmiWidget(QStringLiteral("RealtimeChart"), props));
                auto *chart = dynamic_cast<RealtimeChartWidget *>(widget.get());
                QVERIFY(chart);
                widget->resize(560, 360);
                widget->attach(&context);
                widget->show();
                QCoreApplication::processEvents();

                chart->appendSample(0, bigA);
                chart->appendSample(0, bigB);
                chart->appendSample(1, bigA);
                chart->appendSample(1, bigB);
                flushChartRefresh(chart);
                QVERIFY(!widget->grab().isNull());

                chart->setYAxisLayout(QStringLiteral("独立分栏")); // i18n: ignore
                flushChartRefresh(chart);
                QVERIFY(!widget->grab().isNull());
            }

            // X-Y Trajectory RealtimeChart with extreme floats
            {
                const QJsonObject props{
                    {QStringLiteral("title"), QStringLiteral("LargeFloatXy")},
                    {QStringLiteral("displayPoints"), 20},
                    {QStringLiteral("plotMode"), QStringLiteral("X-Y 轨迹")}, // i18n: ignore
                    {QStringLiteral("xyEnvelopeEnabled"), true},
                    {QStringLiteral("xyEnvelopeXMin"), bigA},
                    {QStringLiteral("xyEnvelopeXMax"), bigB},
                    {QStringLiteral("xyEnvelopeYMin"), bigA},
                    {QStringLiteral("xyEnvelopeYMax"), bigB},
                    {QStringLiteral("curveCount"), 2},
                    {QStringLiteral("_curve_0_name"), QStringLiteral("BigX")},
                    {QStringLiteral("_curve_1_name"), QStringLiteral("BigY")},
                };
                std::unique_ptr<HmiWidget> widget(createHmiWidget(QStringLiteral("RealtimeChart"), props));
                auto *chart = dynamic_cast<RealtimeChartWidget *>(widget.get());
                QVERIFY(chart);
                widget->resize(560, 360);
                widget->attach(&context);
                widget->show();
                QCoreApplication::processEvents();

                chart->appendSample(0, bigA);
                chart->appendSample(1, bigA);
                chart->appendSample(0, bigB);
                chart->appendSample(1, bigB);
                flushChartRefresh(chart);
                QVERIFY(!widget->grab().isNull());
            }

            // DataRecorderWindow & FaultRecorderWindow stacked mode with 1e16 and 1e16 + 2.0
            {
                const QJsonObject logic{
                    {QStringLiteral("points"),
                     QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("HugeA")},
                                            {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                            {QStringLiteral("initialValue"), bigA}},
                                QJsonObject{{QStringLiteral("name"), QStringLiteral("HugeB")},
                                            {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                            {QStringLiteral("initialValue"), bigB}}}}};
                ProjectData data;
                CommHub hub;
                data.configure(logic);

                DataRecorder recorder(&data);
                qint64 recClock = 1700010000000LL;
                recorder.setClock([&recClock]() { return recClock; });
                recorder.configureProject(logic, QStringLiteral("LargeFloatRecTest"));
                DataRecorder::Config recCfg;
                recCfg.enableSqlite = true;
                recCfg.enableCsv = false;
                recCfg.recordAllPoints = true;
                recCfg.outputDir = dir.filePath(QStringLiteral("large_float_rec"));
                recorder.setConfig(recCfg);
                QString err;
                QVERIFY2(recorder.start(&err), qPrintable(err));
                recorder.recordNow();
                recClock += 1000;
                QVERIFY(data.setParameter(QStringLiteral("HugeA"), QString::number(bigB, 'g', 17)));
                QVERIFY(data.setParameter(QStringLiteral("HugeB"), QString::number(bigA, 'g', 17)));
                recorder.recordNow();
                recorder.flush();
                recorder.stop();

                openDataRecorderDialog(logic, &recorder, nullptr, 1);
                QPointer<QWidget> recWin;
                for (QWidget *w : QApplication::topLevelWidgets()) {
                    if (w->objectName() == QLatin1String("dataRecorderWindow")) {
                        recWin = w;
                        break;
                    }
                }
                QVERIFY(recWin);
                setDataRecorderStackedAxisMode(recWin, true);
                QCoreApplication::processEvents();
                QVERIFY(!recWin->grab().isNull());
                recWin->close();
                QTRY_VERIFY(recWin.isNull());

                FaultRecorder faultRec(&data, &hub);
                qint64 faultClock = 1700020000000LL;
                faultRec.setClock([&faultClock]() { return faultClock; });
                faultRec.configureProject(logic, QStringLiteral("LargeFloatFaultTest"));
                FaultRecorder::Config faultCfg;
                faultCfg.preTriggerSec = 5;
                faultCfg.postTriggerSec = 2;
                faultCfg.sampleIntervalMs = 500;
                faultCfg.recordAllPoints = true;
                faultCfg.outputDir = dir.filePath(QStringLiteral("large_float_fault"));
                faultRec.setConfig(faultCfg);
                QVERIFY2(faultRec.setArmed(true, &err), qPrintable(err));
                faultRec.sampleNow();
                faultClock += 500;
                QVERIFY(data.setParameter(QStringLiteral("HugeA"), QString::number(bigA, 'g', 17)));
                QVERIFY(data.setParameter(QStringLiteral("HugeB"), QString::number(bigB, 'g', 17)));
                faultRec.sampleNow();
                QVERIFY2(faultRec.triggerManual(QStringLiteral("HugeFloatTrigger"), &err), qPrintable(err));
                faultClock += 3000;
                faultRec.sampleNow();
                faultRec.stepCapture();
                faultRec.stop();

                openFaultRecorderDialog(logic, &faultRec, nullptr, 1);
                QPointer<QWidget> faultWin;
                for (QWidget *w : QApplication::topLevelWidgets()) {
                    if (w->objectName() == QLatin1String("faultRecorderWindow")) {
                        faultWin = w;
                        break;
                    }
                }
                QVERIFY(faultWin);
                setFaultRecorderStackedAxisMode(faultWin, true);
                QCoreApplication::processEvents();
                QVERIFY(!faultWin->grab().isNull());
                faultWin->close();
                QTRY_VERIFY(faultWin.isNull());
            }
        }

        // 2. P0-02 Momentary Button, P0-03 ModbusSlaveTableWidget, P0-05 Periodic role-drop,
        //    P0-06 Automation ignoring unsubmitted LineEdit draft, P0-07 verifyPinForRole.
        {
            RuntimePolicy policy;
            policy.accessControl.enabled = true;
            policy.accessControl.defaultRole = AccessRole::Observer;
            policy.accessControl.autoLockMinutes = 5;
            policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("4321"), 10000));

            Project project;
            project.appName = QStringLiteral("AdversarialSecurityTest");
            project.runtimePolicy = policy.toJson();
            project.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("link1")},
                            {QStringLiteral("type"), QStringLiteral("SerialConfigCard")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 560},
                                                                     {QStringLiteral("y"), 10},
                                                                     {QStringLiteral("w"), 220},
                                                                     {QStringLiteral("h"), 120}}}},
                QJsonObject{{QStringLiteral("id"), QStringLiteral("plc")},
                            {QStringLiteral("type"), QStringLiteral("TcpConfigCard")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                     {QStringLiteral("y"), 10},
                                                                     {QStringLiteral("w"), 240},
                                                                     {QStringLiteral("h"), 120}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("defaultParser"), QStringLiteral("modbus_tcp")},
                                         {QStringLiteral("modbusRole"), QStringLiteral("从站")}, // i18n: ignore
                                         {QStringLiteral("modbusSlave"), 1},
                                         {QStringLiteral("slaveHrCount"), 8},
                                         {QStringLiteral("slaveInit"), QStringLiteral("hr0=10")}}}},
                QJsonObject{{QStringLiteral("id"), QStringLiteral("slaveTbl")},
                            {QStringLiteral("type"), QStringLiteral("ModbusSlaveTable")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 260},
                                                                     {QStringLiteral("y"), 10},
                                                                     {QStringLiteral("w"), 280},
                                                                     {QStringLiteral("h"), 180}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("sourceCardId"), QStringLiteral("plc")},
                                         {QStringLiteral("mbArea"), QStringLiteral("保持寄存器")}, // i18n: ignore
                                         {QStringLiteral("requiredRole"), QStringLiteral("engineer")}}}},
                QJsonObject{{QStringLiteral("id"), QStringLiteral("jogBtn")},
                            {QStringLiteral("type"), QStringLiteral("PushButton")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                     {QStringLiteral("y"), 140},
                                                                     {QStringLiteral("w"), 120},
                                                                     {QStringLiteral("h"), 36}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("text"), QStringLiteral("Jog")},
                                         {QStringLiteral("triggerMode"), QStringLiteral("按住点动")}, // i18n: ignore
                                         {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                         {QStringLiteral("command"), QStringLiteral("JOG_ON")},
                                         {QStringLiteral("releaseCommand"), QStringLiteral("JOG_OFF")},
                                         {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                         {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                         {QStringLiteral("requiredRole"), QStringLiteral("engineer")}}}},
                QJsonObject{{QStringLiteral("id"), QStringLiteral("periodicBtn")},
                            {QStringLiteral("type"), QStringLiteral("PushButton")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 140},
                                                                     {QStringLiteral("y"), 140},
                                                                     {QStringLiteral("w"), 120},
                                                                     {QStringLiteral("h"), 36}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("text"), QStringLiteral("Heartbeat")},
                                         {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                         {QStringLiteral("command"), QStringLiteral("PING")},
                                         {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                         {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                         {QStringLiteral("sendIntervalMs"), 50},
                                         {QStringLiteral("requiredRole"), QStringLiteral("engineer")}}}},
                QJsonObject{{QStringLiteral("id"), QStringLiteral("draftEdit")},
                            {QStringLiteral("type"), QStringLiteral("LineEdit")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                     {QStringLiteral("y"), 190},
                                                                     {QStringLiteral("w"), 160},
                                                                     {QStringLiteral("h"), 36}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("inputOnly"), true},
                                         {QStringLiteral("text"), QStringLiteral("SAFE")}}}},
                QJsonObject{{QStringLiteral("id"), QStringLiteral("autoBtn")},
                            {QStringLiteral("type"), QStringLiteral("PushButton")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 180},
                                                                     {QStringLiteral("y"), 190},
                                                                     {QStringLiteral("w"), 120},
                                                                     {QStringLiteral("h"), 36}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("text"), QStringLiteral("AutoSend")},
                                         {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                         {QStringLiteral("commandTemplate"), QStringLiteral("VAL={v}")},
                                         {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                         {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                         {QStringLiteral("commandInputs"),
                                          QJsonArray{QJsonObject{{QStringLiteral("inputId"), QStringLiteral("draftEdit")},
                                                                 {QStringLiteral("variable"), QStringLiteral("v")}}}}}}},
            };
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("RunAuto")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), 0.0}}}},
                {QStringLiteral("rules"),
                 QJsonArray{QJsonObject{
                     {QStringLiteral("id"), QStringLiteral("draftRule")},
                     {QStringLiteral("name"), QStringLiteral("DraftRule")},
                     {QStringLiteral("enabled"), true},
                     {QStringLiteral("trigger"), AutomationTrigger::ConditionRising},
                     {QStringLiteral("condition"), QStringLiteral("T['RunAuto'] > 0")},
                     {QStringLiteral("actions"),
                      QJsonArray{QJsonObject{{QStringLiteral("kind"), AutomationActionKind::TriggerButton},
                                             {QStringLiteral("target"), QStringLiteral("autoBtn")}}}}}}}};

            RuntimeSurface surface;
            surface.build(project, true);
            surface.show();
            QCoreApplication::processEvents();
            RuntimeContext *ctx = surface.context();
            QVERIFY(ctx && ctx->accessController() && ctx->auditStore() && ctx->periodicSender());

            const QString auditDbPath = dir.filePath(QStringLiteral("adv_audit.sqlite"));
            ctx->auditStore()->configureProject(project.appName, QStringLiteral("adv-reg-test"), auditDbPath);

            FakeLink link;
            ctx->hub()->addLink(&link, QStringLiteral("link1"));

            // --- P0-03: ModbusSlaveTableWidget blocked at Observer (reverts cell + logs Denied), allowed at Engineer (logs Acknowledged) ---
            auto *slaveWidget = ctx->registeredWidget(QStringLiteral("slaveTbl"));
            QVERIFY(slaveWidget);
            auto *table = slaveWidget->findChild<QTableWidget *>();
            QVERIFY(table && table->rowCount() >= 1 && table->columnCount() >= 2);
            const auto slaves = ctx->hub()->modbusSlaves({QStringLiteral("plc"), {}});
            QCOMPARE(slaves.size(), 1);
            ModbusSlave *slave = slaves.first();
            QCOMPARE(slave->store().value(QStringLiteral("hr"), 0), quint16(10));

            QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Observer);
            ctx->accessController()->setPromptHandlerForTest(
                [](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> { return std::nullopt; });
            table->item(0, 1)->setText(QStringLiteral("77"));
            QCOMPARE(slave->store().value(QStringLiteral("hr"), 0), quint16(10));
            QCOMPARE(table->item(0, 1)->text(), QStringLiteral("10"));

            ctx->auditStore()->flush();
            QString auditErr;
            const auto deniedSlaveLogs =
                AuditStore::queryLogs(auditDbPath, QStringLiteral("modbus_slave_write"), {}, QStringLiteral("Denied"), 50, &auditErr);
            QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
            QCOMPARE(deniedSlaveLogs.size(), 1);

            ctx->accessController()->setPromptHandlerForTest(
                [](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> {
                    return QPair<AccessRole, QString>{AccessRole::Engineer, QStringLiteral("4321")};
                });
            table->item(0, 1)->setText(QStringLiteral("77"));
            QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Engineer);
            QCOMPARE(slave->store().value(QStringLiteral("hr"), 0), quint16(77));
            QCOMPARE(table->item(0, 1)->text(), QStringLiteral("77"));

            ctx->auditStore()->flush();
            const auto ackSlaveLogs = AuditStore::queryLogs(auditDbPath, QStringLiteral("modbus_slave_write"),
                                                            QStringLiteral("engineer"), QStringLiteral("Acknowledged"), 50, &auditErr);
            QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
            QCOMPARE(ackSlaveLogs.size(), 1);

            // --- P0-07: verifyPinForRole MUST still prompt & check PIN even when already Engineer ---
            QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Engineer);
            int promptInvocations = 0;
            ctx->accessController()->setPromptHandlerForTest(
                [&promptInvocations](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> {
                    ++promptInvocations;
                    return QPair<AccessRole, QString>{AccessRole::Engineer, QStringLiteral("0000")};
                });
            QVERIFY(!ctx->accessController()->verifyPinForRole(AccessRole::Engineer, QStringLiteral("ExitKiosk")));
            QCOMPARE(promptInvocations, 1);

            ctx->accessController()->setPromptHandlerForTest(
                [&promptInvocations](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> {
                    ++promptInvocations;
                    return std::nullopt;
                });
            QVERIFY(!ctx->accessController()->verifyPinForRole(AccessRole::Engineer, QStringLiteral("ExitKiosk")));
            QCOMPARE(promptInvocations, 2);

            ctx->accessController()->setPromptHandlerForTest(
                [&promptInvocations](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> {
                    ++promptInvocations;
                    return QPair<AccessRole, QString>{AccessRole::Engineer, QStringLiteral("4321")};
                });
            QVERIFY(ctx->accessController()->verifyPinForRole(AccessRole::Engineer, QStringLiteral("ExitKiosk")));
            QCOMPARE(promptInvocations, 3);

            // --- P0-02: Momentary button unlocks role WITHOUT latching m_momentaryActive or sending press/release ---
            ctx->accessController()->logoutToDefault();
            QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Observer);
            auto *jogWidget = ctx->registeredWidget(QStringLiteral("jogBtn"));
            QVERIFY(jogWidget);
            auto *jogPush = jogWidget->findChild<QPushButton *>();
            QVERIFY(jogPush);

            QSignalSpy notices(ctx, &RuntimeContext::notificationRequested);
            link.sent.clear();
            QTest::mousePress(jogPush, Qt::LeftButton);
            QCoreApplication::processEvents();
            QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Engineer);
            QCOMPARE(link.sent.size(), 0);
            QVERIFY(!notices.isEmpty());
            // Releasing after modal unlock must NOT send releaseCommand (not latched).
            QTest::mouseRelease(jogPush, Qt::LeftButton);
            QCoreApplication::processEvents();
            QCOMPARE(link.sent.size(), 0);

            // Pressing again now that Engineer is active sends JOG_ON, releasing sends JOG_OFF.
            QTest::mousePress(jogPush, Qt::LeftButton);
            QCoreApplication::processEvents();
            QCOMPARE(link.sent.size(), 1);
            QCOMPARE(link.sent.at(0), QByteArray("JOG_ON"));
            QTest::mouseRelease(jogPush, Qt::LeftButton);
            QCoreApplication::processEvents();
            QCOMPARE(link.sent.size(), 2);
            QCOMPARE(link.sent.at(1), QByteArray("JOG_OFF"));

            // --- P0-05: Active periodic send stops automatically when role drops Engineer -> Observer ---
            auto *periodicWidget = ctx->registeredWidget(QStringLiteral("periodicBtn"));
            QVERIFY(periodicWidget);
            auto *periodicPush = periodicWidget->findChild<QPushButton *>();
            QVERIFY(periodicPush);
            link.sent.clear();
            periodicPush->click();
            QCOMPARE(ctx->periodicSender()->count(), qsizetype(1));
            QTRY_VERIFY(link.sent.size() >= 1);

            ctx->accessController()->logoutToDefault();
            QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Observer);
            QCOMPARE(ctx->periodicSender()->count(), qsizetype(0));
            const int countAfterDrop = int(link.sent.size());
            QTest::qWait(130);
            QCOMPARE(int(link.sent.size()), countAfterDrop);

            // --- P0-06: AutomationEngine ignores unsubmitted draft text in LineEdit ---
            auto *draftWidget = ctx->registeredWidget(QStringLiteral("draftEdit"));
            QVERIFY(draftWidget);
            auto *lineEdit = draftWidget->findChild<QLineEdit *>();
            QVERIFY(lineEdit);
            link.sent.clear();

            // Committed value "SAFE" is sent by automation rule.
            QVERIFY(ctx->projectData()->setParameter(QStringLiteral("RunAuto"), QStringLiteral("1")));
            QCOMPARE(link.sent.size(), 1);
            QCOMPARE(link.sent.at(0), QByteArray("VAL=SAFE"));

            // Reset edge, then enter unsubmitted draft text without pressing Enter.
            QVERIFY(ctx->projectData()->setParameter(QStringLiteral("RunAuto"), QStringLiteral("0")));
            lineEdit->setFocus();
            lineEdit->selectAll();
            QTest::keyClicks(lineEdit, QStringLiteral("UNSUBMITTED_DRAFT"));
            QCOMPARE(lineEdit->text(), QStringLiteral("UNSUBMITTED_DRAFT"));

            // Trigger automation again: unsubmitted draft MUST be ignored (no bytes sent).
            QVERIFY(ctx->projectData()->setParameter(QStringLiteral("RunAuto"), QStringLiteral("1")));
            QCOMPARE(link.sent.size(), 1);

            ctx->hub()->removeLink(&link);
            surface.clear();
        }

        // 3. P2-06 X-Y Quality Gate: invalidating Y curve (DataQuality::Old / Invalid) clears latest finite pairing
        //    and prevents "合格" state.
        {
            Project project;
            project.appName = QStringLiteral("XyQualityGateTest");
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("Pos")},
                                 {QStringLiteral("binding"),
                                  QJsonObject{{QStringLiteral("parseMode"), ParseMode::KeyValue},
                                              {QStringLiteral("key"), QStringLiteral("pos")}}}},
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("Force")},
                                 {QStringLiteral("binding"),
                                  QJsonObject{{QStringLiteral("parseMode"), ParseMode::KeyValue},
                                              {QStringLiteral("key"), QStringLiteral("force")}}}}}}};
            project.widgets = QJsonArray{QJsonObject{
                {QStringLiteral("id"), QStringLiteral("xyChart")},
                {QStringLiteral("type"), QStringLiteral("RealtimeChart")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                         {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 520},
                                                         {QStringLiteral("h"), 320}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("title"), QStringLiteral("XyQuality")},
                             {QStringLiteral("displayPoints"), 50},
                             {QStringLiteral("plotMode"), QStringLiteral("X-Y 轨迹")}, // i18n: ignore
                             {QStringLiteral("xyEnvelopeEnabled"), true},
                             {QStringLiteral("xyEnvelopeXMin"), 0.0},
                             {QStringLiteral("xyEnvelopeXMax"), 100.0},
                             {QStringLiteral("xyEnvelopeYMin"), 0.0},
                             {QStringLiteral("xyEnvelopeYMax"), 50.0},
                             {QStringLiteral("curveCount"), 2},
                             {QStringLiteral("_curve_0_name"), QStringLiteral("Pos")},
                             {QStringLiteral("_curve_0_parseMode"), ParseMode::DataPoint},
                             {QStringLiteral("_curve_0_key"), QStringLiteral("Pos")},
                             {QStringLiteral("_curve_1_name"), QStringLiteral("Force")},
                             {QStringLiteral("_curve_1_parseMode"), ParseMode::DataPoint},
                             {QStringLiteral("_curve_1_key"), QStringLiteral("Force")}}}}};

            RuntimeSurface surface;
            surface.build(project, true);
            surface.show();
            QCoreApplication::processEvents();
            RuntimeContext *ctx = surface.context();
            auto *chart = dynamic_cast<RealtimeChartWidget *>(ctx->registeredWidget(QStringLiteral("xyChart")));
            QVERIFY(chart);
            QLabel *modeLabel = nullptr;
            for (QLabel *lbl : chart->findChildren<QLabel *>()) {
                if (dynamic_cast<FluentQt::CaptionLabel *>(lbl)) {
                    modeLabel = lbl;
                    break;
                }
            }
            QVERIFY(modeLabel);

            const DataSource src{QStringLiteral("sim"), 0, {}};
            ctx->projectData()->setSample(QStringLiteral("Pos"), 50.0, src, DataQuality::Current);
            ctx->projectData()->setSample(QStringLiteral("Force"), 25.0, src, DataQuality::Current);
            ctx->projectData()->evaluate();
            flushChartRefresh(chart);
            QVERIFY(chart->xyPointCount(1) >= 1);
            QVERIFY(!chart->isXyEnvelopeViolated());
            QCOMPARE(modeLabel->text(), QStringLiteral("合格")); // i18n: ignore

            const qsizetype countBeforeStale = chart->xyPointCount(1);

            // Invalidate Y curve with DataQuality::Old -> clears latest finite pairing & prevents "合格".
            ctx->projectData()->setSample(QStringLiteral("Force"), 25.0, src, DataQuality::Old);
            ctx->projectData()->evaluate();
            flushChartRefresh(chart);
            QVERIFY(modeLabel->text() != QStringLiteral("合格")); // i18n: ignore
            QCOMPARE(modeLabel->text(), QStringLiteral("数据无效")); // i18n: ignore

            // New X sample must NOT pair with the stale Y value.
            ctx->projectData()->setSample(QStringLiteral("Pos"), 60.0, src, DataQuality::Current);
            ctx->projectData()->evaluate();
            flushChartRefresh(chart);
            QCOMPARE(chart->xyPointCount(1), countBeforeStale);
            QCOMPARE(modeLabel->text(), QStringLiteral("数据无效")); // i18n: ignore

            // Restore Current Y -> returns to "合格", then invalidate with DataQuality::Invalid -> blocks "合格" again.
            ctx->projectData()->setSample(QStringLiteral("Force"), 20.0, src, DataQuality::Current);
            ctx->projectData()->evaluate();
            flushChartRefresh(chart);
            QCOMPARE(modeLabel->text(), QStringLiteral("合格")); // i18n: ignore
            const qsizetype countBeforeInvalid = chart->xyPointCount(1);

            ctx->projectData()->setSample(QStringLiteral("Force"), 20.0, src, DataQuality::Invalid);
            ctx->projectData()->evaluate();
            flushChartRefresh(chart);
            QVERIFY(modeLabel->text() != QStringLiteral("合格")); // i18n: ignore
            QCOMPARE(modeLabel->text(), QStringLiteral("数据无效")); // i18n: ignore

            ctx->projectData()->setSample(QStringLiteral("Pos"), 70.0, src, DataQuality::Current);
            ctx->projectData()->evaluate();
            flushChartRefresh(chart);
            QCOMPARE(chart->xyPointCount(1), countBeforeInvalid);
            QCOMPARE(modeLabel->text(), QStringLiteral("数据无效")); // i18n: ignore

            surface.clear();
        }

        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void auditStoreRetainsFailedBatchAcrossBusyLockAndRetries()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("audit.sqlite"));

        AuditStore store;
        store.setBusyTimeoutMsForTest(30);
        store.configureProject(QStringLiteral("AuditRetryTest"), QStringLiteral("audit-retry-key"), dbPath);
        QSignalSpy errorSpy(&store, &AuditStore::storageError);

        const QString lockConn = QStringLiteral("fhmi_test_audit_busy_lock");
        {
            QSqlDatabase lockDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), lockConn);
            lockDb.setDatabaseName(dbPath);
            QVERIFY(lockDb.open());
            QSqlQuery lockQ(lockDb);
            QVERIFY2(lockQ.exec(QStringLiteral("BEGIN EXCLUSIVE")), qPrintable(lockQ.lastError().text()));

            AuditLogEntry entry;
            entry.operationId = QStringLiteral("op-retry-1");
            entry.actorRole = QStringLiteral("engineer");
            entry.actorSource = QStringLiteral("UI");
            entry.actionKind = QStringLiteral("retry_write");
            entry.target = QStringLiteral("MotorEnable");
            entry.oldValue = QStringLiteral("0");
            entry.newValue = QStringLiteral("1");
            entry.outcome = WriteOutcome::Acknowledged;
            entry.detail = QStringLiteral("retained-across-busy-lock");
            store.record(entry);
            store.flush();

            QTRY_VERIFY_WITH_TIMEOUT(errorSpy.count() >= 1, 2000);

            QString queryErr;
            const auto lockedRows = AuditStore::queryLogs(dbPath, {}, {}, {}, 10, &queryErr);
            QVERIFY2(queryErr.isEmpty(), qPrintable(queryErr));
            QVERIFY(lockedRows.isEmpty());

            QVERIFY2(lockQ.exec(QStringLiteral("COMMIT")), qPrintable(lockQ.lastError().text()));
            lockQ.finish();
            lockDb.close();
        }
        QSqlDatabase::removeDatabase(lockConn);

        store.flush();
        QString queryErr;
        const auto persisted = AuditStore::queryLogs(dbPath, {}, {}, {}, 10, &queryErr);
        QVERIFY2(queryErr.isEmpty(), qPrintable(queryErr));
        QCOMPARE(persisted.size(), 1);
        QCOMPARE(persisted.first().operationId, QStringLiteral("op-retry-1"));
        QCOMPARE(persisted.first().target, QStringLiteral("MotorEnable"));
        QCOMPARE(persisted.first().detail, QStringLiteral("retained-across-busy-lock"));

        store.configureProject({}, {});
        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void momentaryButtonRefreshesInactivityAndEnforcesExpiry()
    {
        RuntimePolicy policy;
        policy.accessControl.enabled = true;
        policy.accessControl.defaultRole = AccessRole::Observer;
        policy.accessControl.autoLockMinutes = 1;
        policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("4321"), 10000));

        Project project;
        project.appName = QStringLiteral("MomentaryInactivityTest");
        project.runtimePolicy = policy.toJson();
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("link1")},
                        {QStringLiteral("type"), QStringLiteral("TcpConfigCard")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 10},
                                                                 {QStringLiteral("w"), 200},
                                                                 {QStringLiteral("h"), 90}}},
                        {QStringLiteral("properties"), QJsonObject{}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("jogBtn")},
                        {QStringLiteral("type"), QStringLiteral("PushButton")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 120},
                                                                 {QStringLiteral("w"), 120},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("text"), QStringLiteral("Jog")},
                                     {QStringLiteral("triggerMode"), QStringLiteral("按住点动")}, // i18n: ignore
                                     {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                     {QStringLiteral("command"), QStringLiteral("JOG_ON")},
                                     {QStringLiteral("releaseCommand"), QStringLiteral("JOG_OFF")},
                                     {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                     {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                     {QStringLiteral("requiredRole"), QStringLiteral("engineer")}}}}};

        RuntimeSurface surface;
        surface.build(project, true);
        surface.show();
        QCoreApplication::processEvents();

        RuntimeContext *ctx = surface.context();
        QVERIFY(ctx && ctx->accessController());
        FakeLink link;
        ctx->hub()->addLink(&link, QStringLiteral("link1"));

        qint64 clockMs = 1000;
        ctx->accessController()->setClock([&clockMs]() { return clockMs; });
        int promptCalls = 0;
        ctx->accessController()->setPromptHandlerForTest(
            [&promptCalls](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> {
                ++promptCalls;
                return std::nullopt;
            });

        QString loginErr;
        QVERIFY2(ctx->accessController()->login(AccessRole::Engineer, QStringLiteral("4321"), &loginErr),
                 qPrintable(loginErr));
        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Engineer);

        auto *jogWidget = ctx->registeredWidget(QStringLiteral("jogBtn"));
        QVERIFY(jogWidget);
        auto *jogPush = jogWidget->findChild<QPushButton *>();
        QVERIFY(jogPush);

        // Advance 40s (< 60s), perform authorized momentary press + release -> refreshes inactivity clock.
        clockMs += 40000;
        QTest::mousePress(jogPush, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Engineer);
        QCOMPARE(promptCalls, 0);
        QCOMPARE(link.sent.size(), 1);
        QCOMPARE(link.sent.at(0), QByteArray("JOG_ON"));

        QTest::mouseRelease(jogPush, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(link.sent.size(), 2);
        QCOMPARE(link.sent.at(1), QByteArray("JOG_OFF"));

        // Advance another 40s (80s since login, 40s since press/release) -> still Engineer and sends normally!
        clockMs += 40000;
        QTest::mousePress(jogPush, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Engineer);
        QCOMPARE(promptCalls, 0);
        QCOMPARE(link.sent.size(), 3);
        QCOMPARE(link.sent.at(2), QByteArray("JOG_ON"));

        QTest::mouseRelease(jogPush, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(link.sent.size(), 4);
        QCOMPARE(link.sent.at(3), QByteArray("JOG_OFF"));

        // Advance 61s idle -> pressing momentary button immediately downgrades to Observer before authorization!
        clockMs += 61000;
        QTest::mousePress(jogPush, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Observer);
        QCOMPARE(promptCalls, 1);
        QCOMPARE(link.sent.size(), 4);

        QTest::mouseRelease(jogPush, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(link.sent.size(), 4);

        ctx->hub()->removeLink(&link);
        surface.clear();
    }

    void pairedPeriodicAuditAndTeardownSilence()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        RuntimePolicy policy;
        policy.accessControl.enabled = true;
        policy.accessControl.defaultRole = AccessRole::Observer;
        policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("4321"), 10000));

        Project project;
        project.appName = QStringLiteral("PeriodicAuditTest");
        project.runtimePolicy = policy.toJson();
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("link1")},
                        {QStringLiteral("type"), QStringLiteral("TcpConfigCard")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 10},
                                                                 {QStringLiteral("w"), 200},
                                                                 {QStringLiteral("h"), 90}}},
                        {QStringLiteral("properties"), QJsonObject{}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("periodicBtn")},
                        {QStringLiteral("type"), QStringLiteral("PushButton")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 120},
                                                                 {QStringLiteral("w"), 140},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("text"), QStringLiteral("Heartbeat")},
                                     {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                     {QStringLiteral("command"), QStringLiteral("PING")},
                                     {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                     {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                     {QStringLiteral("sendIntervalMs"), 40},
                                     {QStringLiteral("requiredRole"), QStringLiteral("engineer")}}}}};

        RuntimeSurface surface;
        surface.build(project, true);
        surface.show();
        QCoreApplication::processEvents();

        RuntimeContext *ctx = surface.context();
        QVERIFY(ctx && ctx->accessController() && ctx->auditStore() && ctx->periodicSender());
        const QString auditDbPath = dir.filePath(QStringLiteral("periodic_audit.sqlite"));
        ctx->auditStore()->configureProject(project.appName, QStringLiteral("periodic-audit-key"), auditDbPath);

        FakeLink link;
        ctx->hub()->addLink(&link, QStringLiteral("link1"));

        QString loginErr;
        QVERIFY2(ctx->accessController()->login(AccessRole::Engineer, QStringLiteral("4321"), &loginErr),
                 qPrintable(loginErr));

        auto *periodicWidget = ctx->registeredWidget(QStringLiteral("periodicBtn"));
        QVERIFY(periodicWidget);
        auto *periodicPush = periodicWidget->findChild<QPushButton *>();
        QVERIFY(periodicPush);

        // 1. Start periodic send: multiple ticks occur, but periodic_start is logged exactly once.
        link.sent.clear();
        periodicPush->click();
        QCOMPARE(ctx->periodicSender()->count(), qsizetype(1));
        QTRY_VERIFY_WITH_TIMEOUT(link.sent.size() >= 3, 2000);

        ctx->auditStore()->flush();
        QString auditErr;
        const auto startRows1 =
            AuditStore::queryLogs(auditDbPath, QStringLiteral("periodic_start"), {}, {}, 50, &auditErr);
        QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
        QCOMPARE(startRows1.size(), 1);
        QCOMPARE(startRows1.first().actionKind, QStringLiteral("periodic_start"));
        QCOMPARE(startRows1.first().outcome, WriteOutcome::Submitted);
        QCOMPARE(startRows1.first().target, QStringLiteral("Heartbeat"));
        QVERIFY2(startRows1.first().detail.contains(QStringLiteral("interval=40ms")),
                 qPrintable(startRows1.first().detail));

        const auto stopRowsBefore =
            AuditStore::queryLogs(auditDbPath, QStringLiteral("periodic_stop"), {}, {}, 50, &auditErr);
        QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
        QCOMPARE(stopRowsBefore.size(), 0);

        // 2. Click the button again to stop: logs paired periodic_stop (Acknowledged, stopped_by_widget).
        periodicPush->click();
        QCOMPARE(ctx->periodicSender()->count(), qsizetype(0));

        ctx->auditStore()->flush();
        const auto stopRows1 =
            AuditStore::queryLogs(auditDbPath, QStringLiteral("periodic_stop"), {}, {}, 50, &auditErr);
        QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
        QCOMPARE(stopRows1.size(), 1);
        QCOMPARE(stopRows1.first().actionKind, QStringLiteral("periodic_stop"));
        QCOMPARE(stopRows1.first().outcome, WriteOutcome::Acknowledged);
        QCOMPARE(stopRows1.first().target, QStringLiteral("Heartbeat"));
        QCOMPARE(stopRows1.first().detail, QStringLiteral("stopped_by_widget"));

        // 3. Start again and tear down the running surface/widget: teardown must NOT log periodic_stop.
        periodicPush->click();
        QCOMPARE(ctx->periodicSender()->count(), qsizetype(1));
        ctx->auditStore()->flush();

        ctx->hub()->removeLink(&link);
        surface.clear();

        const auto startRowsAfterTeardown =
            AuditStore::queryLogs(auditDbPath, QStringLiteral("periodic_start"), {}, {}, 50, &auditErr);
        QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
        QCOMPARE(startRowsAfterTeardown.size(), 2);

        const auto stopRowsAfterTeardown =
            AuditStore::queryLogs(auditDbPath, QStringLiteral("periodic_stop"), {}, {}, 50, &auditErr);
        QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
        QCOMPARE(stopRowsAfterTeardown.size(), 1);

        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void lineEditSnapshotNormalizationForNumericAndTextCommands()
    {
        Project project;
        project.appName = QStringLiteral("LineEditSnapshotTest");
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("link1")},
                        {QStringLiteral("type"), QStringLiteral("TcpConfigCard")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 10},
                                                                 {QStringLiteral("w"), 200},
                                                                 {QStringLiteral("h"), 90}}},
                        {QStringLiteral("properties"), QJsonObject{}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("numEdit")},
                        {QStringLiteral("type"), QStringLiteral("LineEdit")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 110},
                                                                 {QStringLiteral("w"), 160},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("inputOnly"), true},
                                     {QStringLiteral("inputType"), QStringLiteral("integer")},
                                     {QStringLiteral("text"), QStringLiteral("10")}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("numAutoBtn")},
                        {QStringLiteral("type"), QStringLiteral("PushButton")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 180},
                                                                 {QStringLiteral("y"), 110},
                                                                 {QStringLiteral("w"), 120},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("text"), QStringLiteral("SendNum")},
                                     {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                     {QStringLiteral("commandTemplate"), QStringLiteral("NUM={v}")},
                                     {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                     {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                     {QStringLiteral("commandInputs"),
                                      QJsonArray{QJsonObject{{QStringLiteral("inputId"), QStringLiteral("numEdit")},
                                                             {QStringLiteral("variable"), QStringLiteral("v")}}}}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("txtCmdEdit")},
                        {QStringLiteral("type"), QStringLiteral("LineEdit")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 160},
                                                                 {QStringLiteral("w"), 160},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("inputOnly"), false},
                                     {QStringLiteral("inputType"), QStringLiteral("text")},
                                     {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                     {QStringLiteral("commandTemplate"), QStringLiteral("TXT={value}")},
                                     {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                     {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                     {QStringLiteral("text"), QStringLiteral("")}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("txtAutoBtn")},
                        {QStringLiteral("type"), QStringLiteral("PushButton")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 180},
                                                                 {QStringLiteral("y"), 160},
                                                                 {QStringLiteral("w"), 120},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("text"), QStringLiteral("SendTxt")},
                                     {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                     {QStringLiteral("commandTemplate"), QStringLiteral("ECHO=[{v}]")},
                                     {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                     {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                     {QStringLiteral("commandInputs"),
                                      QJsonArray{QJsonObject{{QStringLiteral("inputId"), QStringLiteral("txtCmdEdit")},
                                                             {QStringLiteral("variable"), QStringLiteral("v")}}}}}}}};
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("TriggerNum")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 0.0}},
                        QJsonObject{{QStringLiteral("name"), QStringLiteral("TriggerTxt")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 0.0}}}},
            {QStringLiteral("rules"),
             QJsonArray{
                 QJsonObject{{QStringLiteral("id"), QStringLiteral("numRule")},
                             {QStringLiteral("name"), QStringLiteral("NumRule")},
                             {QStringLiteral("enabled"), true},
                             {QStringLiteral("trigger"), AutomationTrigger::ConditionRising},
                             {QStringLiteral("condition"), QStringLiteral("T['TriggerNum'] > 0")},
                             {QStringLiteral("actions"),
                              QJsonArray{QJsonObject{{QStringLiteral("kind"), AutomationActionKind::TriggerButton},
                                                     {QStringLiteral("target"), QStringLiteral("numAutoBtn")}}}}},
                 QJsonObject{{QStringLiteral("id"), QStringLiteral("txtRule")},
                             {QStringLiteral("name"), QStringLiteral("TxtRule")},
                             {QStringLiteral("enabled"), true},
                             {QStringLiteral("trigger"), AutomationTrigger::ConditionRising},
                             {QStringLiteral("condition"), QStringLiteral("T['TriggerTxt'] > 0")},
                             {QStringLiteral("actions"),
                              QJsonArray{QJsonObject{{QStringLiteral("kind"), AutomationActionKind::TriggerButton},
                                                     {QStringLiteral("target"), QStringLiteral("txtAutoBtn")}}}}}}}};

        RuntimeSurface surface;
        surface.build(project, true);
        surface.show();
        QCoreApplication::processEvents();

        RuntimeContext *ctx = surface.context();
        QVERIFY(ctx);
        FakeLink link;
        ctx->hub()->addLink(&link, QStringLiteral("link1"));

        // 1. Unbound numeric LineEdit committed with " 25 " normalizes text to "25" and feeds AutomationEngine.
        auto *numWidget = dynamic_cast<LineEditWidget *>(ctx->registeredWidget(QStringLiteral("numEdit")));
        QVERIFY(numWidget);
        auto *numLine = numWidget->findChild<QLineEdit *>();
        QVERIFY(numLine);

        numLine->setFocus();
        numLine->selectAll();
        QTest::keyClicks(numLine, QStringLiteral(" 25 "));
        QCOMPARE(numLine->text(), QStringLiteral(" 25 "));
        QTest::keyClick(numLine, Qt::Key_Return);
        QCoreApplication::processEvents();

        QCOMPARE(numLine->text(), QStringLiteral("25"));
        const auto numCommitted = numWidget->committedInputValue();
        QVERIFY(numCommitted.has_value());
        QCOMPARE(numCommitted->toString(), QStringLiteral("25"));

        link.sent.clear();
        QVERIFY(ctx->projectData()->setParameter(QStringLiteral("TriggerNum"), QStringLiteral("1")));
        QCOMPARE(link.sent.size(), 1);
        QCOMPARE(link.sent.at(0), QByteArray("NUM=25"));

        // Also verify editingFinished normalization on unbound numeric LineEdit.
        QVERIFY(ctx->projectData()->setParameter(QStringLiteral("TriggerNum"), QStringLiteral("0")));
        numLine->setFocus();
        numLine->selectAll();
        QTest::keyClicks(numLine, QStringLiteral(" 42 "));
        QCOMPARE(numLine->text(), QStringLiteral(" 42 "));
        numLine->clearFocus();
        QCoreApplication::processEvents();

        QCOMPARE(numLine->text(), QStringLiteral("42"));
        const auto numCommitted2 = numWidget->committedInputValue();
        QVERIFY(numCommitted2.has_value());
        QCOMPARE(numCommitted2->toString(), QStringLiteral("42"));

        QVERIFY(ctx->projectData()->setParameter(QStringLiteral("TriggerNum"), QStringLiteral("1")));
        QCOMPARE(link.sent.size(), 2);
        QCOMPARE(link.sent.at(1), QByteArray("NUM=42"));

        // 2. Unbound command-sending text LineEdit committed with " hello " keeps committedInputValue() == " hello " after onSent.
        auto *txtWidget = dynamic_cast<LineEditWidget *>(ctx->registeredWidget(QStringLiteral("txtCmdEdit")));
        QVERIFY(txtWidget);
        auto *txtLine = txtWidget->findChild<QLineEdit *>();
        QVERIFY(txtLine);

        link.sent.clear();
        txtLine->setFocus();
        txtLine->selectAll();
        QTest::keyClicks(txtLine, QStringLiteral(" hello "));
        QTest::keyClick(txtLine, Qt::Key_Return);
        QCoreApplication::processEvents();

        QCOMPARE(link.sent.size(), 1);
        QCOMPARE(link.sent.at(0), QByteArray("TXT=hello"));
        QCOMPARE(txtLine->text(), QStringLiteral(" hello "));
        const auto txtCommitted = txtWidget->committedInputValue();
        QVERIFY(txtCommitted.has_value());
        QCOMPARE(txtCommitted->toString(), QStringLiteral(" hello "));

        QVERIFY(ctx->projectData()->setParameter(QStringLiteral("TriggerTxt"), QStringLiteral("1")));
        QCOMPARE(link.sent.size(), 2);
        QCOMPARE(link.sent.at(1), QByteArray("ECHO=[ hello ]"));

        ctx->hub()->removeLink(&link);
        surface.clear();
    }

    void periodicStopAfterInactivityAutoStopDoesNotRestart()
    {
        RuntimePolicy policy;
        policy.accessControl.enabled = true;
        policy.accessControl.defaultRole = AccessRole::Observer;
        policy.accessControl.autoLockMinutes = 1;
        policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("4321"), 10000));

        Project project;
        project.appName = QStringLiteral("PeriodicInactivityStopTest");
        project.runtimePolicy = policy.toJson();
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("link1")},
                        {QStringLiteral("type"), QStringLiteral("TcpConfigCard")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 10},
                                                                 {QStringLiteral("w"), 200},
                                                                 {QStringLiteral("h"), 90}}},
                        {QStringLiteral("properties"), QJsonObject{}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("periodicBtn")},
                        {QStringLiteral("type"), QStringLiteral("PushButton")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 120},
                                                                 {QStringLiteral("w"), 140},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("text"), QStringLiteral("Heartbeat")},
                                     {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                     {QStringLiteral("command"), QStringLiteral("PING")},
                                     {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                     {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                     {QStringLiteral("sendIntervalMs"), 40},
                                     {QStringLiteral("requiredRole"), QStringLiteral("engineer")}}}}};

        RuntimeSurface surface;
        surface.build(project, true);
        surface.show();
        QCoreApplication::processEvents();

        RuntimeContext *ctx = surface.context();
        QVERIFY(ctx && ctx->accessController() && ctx->periodicSender());
        FakeLink link;
        ctx->hub()->addLink(&link, QStringLiteral("link1"));

        qint64 clockMs = 1000;
        ctx->accessController()->setClock([&clockMs]() { return clockMs; });
        int promptCount = 0;
        ctx->accessController()->setPromptHandlerForTest(
            [&promptCount](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> {
                ++promptCount;
                return QPair<AccessRole, QString>{AccessRole::Engineer, QStringLiteral("4321")};
            });

        QString loginErr;
        QVERIFY2(ctx->accessController()->login(AccessRole::Engineer, QStringLiteral("4321"), &loginErr),
                 qPrintable(loginErr));
        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Engineer);

        auto *periodicWidget = ctx->registeredWidget(QStringLiteral("periodicBtn"));
        QVERIFY(periodicWidget);
        auto *periodicPush = periodicWidget->findChild<QPushButton *>();
        QVERIFY(periodicPush);

        periodicPush->click();
        QCOMPARE(ctx->periodicSender()->count(), qsizetype(1));

        // Advance past inactivity timeout without waiting for the timer tick, then click Stop:
        // checkInactivityTimeout() auto-stops the task, and the Stop click must NOT prompt or restart periodic send.
        clockMs += 61000;
        periodicPush->click();
        QCoreApplication::processEvents();

        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Observer);
        QCOMPARE(promptCount, 0);
        QCOMPARE(ctx->periodicSender()->count(), qsizetype(0));

        ctx->hub()->removeLink(&link);
        surface.clear();
    }

    void lineEditConfirmBeforeSendDoesNotCommitNewerDraft()
    {
        Project project;
        project.appName = QStringLiteral("LineEditConfirmDraftTest");
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("link1")},
                        {QStringLiteral("type"), QStringLiteral("TcpConfigCard")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 10},
                                                                 {QStringLiteral("w"), 200},
                                                                 {QStringLiteral("h"), 90}}},
                        {QStringLiteral("properties"), QJsonObject{}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("cmdEdit")},
                        {QStringLiteral("type"), QStringLiteral("LineEdit")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 110},
                                                                 {QStringLiteral("w"), 160},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("inputOnly"), false},
                                     {QStringLiteral("inputType"), QStringLiteral("text")},
                                     {QStringLiteral("confirmBeforeSend"), true},
                                     {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                     {QStringLiteral("commandTemplate"), QStringLiteral("CMD={value}")},
                                     {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                     {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                     {QStringLiteral("text"), QStringLiteral("INIT")}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("autoBtn")},
                        {QStringLiteral("type"), QStringLiteral("PushButton")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 180},
                                                                 {QStringLiteral("y"), 110},
                                                                 {QStringLiteral("w"), 120},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("text"), QStringLiteral("Auto")},
                                     {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                     {QStringLiteral("commandTemplate"), QStringLiteral("AUTO={v}")},
                                     {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                     {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                     {QStringLiteral("commandInputs"),
                                      QJsonArray{QJsonObject{{QStringLiteral("inputId"), QStringLiteral("cmdEdit")},
                                                             {QStringLiteral("variable"), QStringLiteral("v")}}}}}}}};
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("TriggerAuto")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 0.0}}}},
            {QStringLiteral("rules"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("id"), QStringLiteral("autoRule")},
                 {QStringLiteral("name"), QStringLiteral("AutoRule")},
                 {QStringLiteral("enabled"), true},
                 {QStringLiteral("trigger"), AutomationTrigger::ConditionRising},
                 {QStringLiteral("condition"), QStringLiteral("T['TriggerAuto'] > 0")},
                 {QStringLiteral("actions"),
                  QJsonArray{QJsonObject{{QStringLiteral("kind"), AutomationActionKind::TriggerButton},
                                         {QStringLiteral("target"), QStringLiteral("autoBtn")}}}}}}}};

        RuntimeSurface surface;
        surface.build(project, true);
        surface.show();
        QCoreApplication::processEvents();

        RuntimeContext *ctx = surface.context();
        QVERIFY(ctx);
        FakeLink link;
        ctx->hub()->addLink(&link, QStringLiteral("link1"));

        auto *cmdWidget = dynamic_cast<LineEditWidget *>(ctx->registeredWidget(QStringLiteral("cmdEdit")));
        QVERIFY(cmdWidget);
        auto *line = cmdWidget->findChild<QLineEdit *>();
        QVERIFY(line);

        line->setFocus();
        line->selectAll();
        QTest::keyClicks(line, QStringLiteral("RUN"));
        QTest::keyClick(line, Qt::Key_Return);
        QCoreApplication::processEvents();

        QPointer<AppDialog> confirmDialog;
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (auto *dlg = qobject_cast<AppDialog *>(w);
                dlg && dlg->objectName() == QLatin1String("sendConfirmationDialog")) {
                confirmDialog = dlg;
                break;
            }
        }
        if (!confirmDialog) {
            confirmDialog = surface.findChild<AppDialog *>(QStringLiteral("sendConfirmationDialog"));
        }
        QVERIFY(confirmDialog);

        // Edit the LineEdit to an unsubmitted draft "STOP" while "RUN" confirmation is still open.
        line->setText(QStringLiteral("STOP"));
        confirmDialog->yesButton()->click();
        QTRY_VERIFY(confirmDialog.isNull());
        QCoreApplication::processEvents();

        QCOMPARE(link.sent.size(), 1);
        QCOMPARE(link.sent.at(0), QByteArray("CMD=RUN"));
        QCOMPARE(line->text(), QStringLiteral("STOP"));
        QVERIFY(!cmdWidget->committedInputValue().has_value());

        // Automation must NOT send the unsubmitted "STOP" draft.
        QVERIFY(ctx->projectData()->setParameter(QStringLiteral("TriggerAuto"), QStringLiteral("1")));
        QCOMPARE(link.sent.size(), 1);

        ctx->hub()->removeLink(&link);
        surface.clear();
    }

    void selfCheckKeepsAlarmSoundDisabledWhenAlarmActive()
    {
        Project project;
        project.appName = QStringLiteral("SelfCheckAlarmSoundTest");
        project.logic = QJsonObject{
            {QStringLiteral("soundEnabled"), true},
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Temp")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 100.0}}}},
            {QStringLiteral("alarms"),
             QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("highTemp")},
                                    {QStringLiteral("text"), QStringLiteral("OverTemp")},
                                    {QStringLiteral("condition"), QStringLiteral("T['Temp'] > 50")},
                                    {QStringLiteral("raiseDelayMs"), 0},
                                    {QStringLiteral("clearDelayMs"), 0},
                                    {QStringLiteral("level"), 3}}}}};

        const auto findAlarmSoundTimer = [](RuntimeContext &ctx) -> QTimer * {
            for (QTimer *timer : ctx.findChildren<QTimer *>(Qt::FindDirectChildrenOnly)) {
                if (timer->property("enabled").isValid()) {
                    return timer;
                }
            }
            return nullptr;
        };

        // 1. SelfCheck mode set before configureData + setActive(true).
        {
            RuntimeContext ctx;
            ctx.setRuntimeMode(RuntimeContext::RuntimeMode::SelfCheck);
            ctx.configureData(project);
            ctx.setActive(true);
            QCoreApplication::processEvents();

            QVERIFY(ctx.projectData()->audible());
            QTimer *soundTimer = findAlarmSoundTimer(ctx);
            QVERIFY(soundTimer);
            QCOMPARE(soundTimer->property("enabled").toBool(), false);
            QVERIFY(!soundTimer->isActive());
            ctx.clear();
        }

        // 2. Switching an active Normal context into SelfCheck immediately disables and stops m_alarmSound.
        {
            RuntimeContext ctx;
            ctx.configureData(project);
            ctx.setActive(true);
            QTimer *soundTimer = findAlarmSoundTimer(ctx);
            QVERIFY(soundTimer);
            QCOMPARE(soundTimer->property("enabled").toBool(), true);
            QVERIFY(soundTimer->isActive());

            ctx.setRuntimeMode(RuntimeContext::RuntimeMode::SelfCheck);
            QCOMPARE(soundTimer->property("enabled").toBool(), false);
            QVERIFY(!soundTimer->isActive());
            ctx.clear();
        }
    }

    void legacyCanCycleStopsOnRoleDowngradeToOperator()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        RuntimePolicy policy;
        policy.accessControl.enabled = true;
        policy.accessControl.defaultRole = AccessRole::Operator;
        policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("4321"), 10000));

        Project project;
        project.appName = QStringLiteral("LegacyCanCycleRbacTest");
        project.runtimePolicy = policy.toJson();
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("can1")},
                        {QStringLiteral("type"), QStringLiteral("CanConfigCard")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 10},
                                                                 {QStringLiteral("w"), 360},
                                                                 {QStringLiteral("h"), 160}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("defaultAdapter"), CanAdapter::Virtual},
                                     {QStringLiteral("autoConnect"), false}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("canBtn")},
                        {QStringLiteral("type"), QStringLiteral("PushButton")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 190},
                                                                 {QStringLiteral("w"), 140},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("text"), QStringLiteral("StartLegacyCan")},
                                     {QStringLiteral("commandMode"), QStringLiteral("CAN")},
                                     {QStringLiteral("canId"), QStringLiteral("0x123")},
                                     {QStringLiteral("command"), QStringLiteral("11 22 33 44")},
                                     {QStringLiteral("canCycle"), 40},
                                     {QStringLiteral("commandTargetId"), QStringLiteral("can1")},
                                     {QStringLiteral("requiredRole"), QStringLiteral("engineer")}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("opCanBtn")},
                        {QStringLiteral("type"), QStringLiteral("PushButton")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 160},
                                                                 {QStringLiteral("y"), 190},
                                                                 {QStringLiteral("w"), 140},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("text"), QStringLiteral("OperatorCanWrite")},
                                     {QStringLiteral("commandMode"), QStringLiteral("CAN")},
                                     {QStringLiteral("canId"), QStringLiteral("0x123")},
                                     {QStringLiteral("command"), QStringLiteral("55 66 77 88")},
                                     {QStringLiteral("canCycle"), 40},
                                     {QStringLiteral("commandTargetId"), QStringLiteral("can1")},
                                     {QStringLiteral("requiredRole"), QStringLiteral("operator")}}}}};

        RuntimeSurface surface;
        surface.build(project, true);
        surface.show();
        QCoreApplication::processEvents();

        RuntimeContext *ctx = surface.context();
        QVERIFY(ctx && ctx->accessController() && ctx->auditStore() && ctx->periodicSender());
        const QString auditDbPath = dir.filePath(QStringLiteral("legacy_can_rbac_audit.sqlite"));
        ctx->auditStore()->configureProject(project.appName, QStringLiteral("legacy-can-rbac-key"), auditDbPath);

        CanLink link;
        CanSettings settings;
        settings.adapter = CanAdapter::Virtual;
        QString openErr;
        QVERIFY2(link.open(settings, {}, {}, {}, &openErr), qPrintable(openErr));
        ctx->hub()->addLink(&link, QStringLiteral("can1"));

        QString loginErr;
        QVERIFY2(ctx->accessController()->login(AccessRole::Engineer, QStringLiteral("4321"), &loginErr),
                 qPrintable(loginErr));
        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Engineer);

        auto *btnWidget = ctx->registeredWidget(QStringLiteral("canBtn"));
        QVERIFY(btnWidget);
        auto *push = btnWidget->findChild<QPushButton *>();
        QVERIFY(push);

        push->click();
        QTRY_COMPARE_WITH_TIMEOUT(link.legacyCycles().size(), 1, 1000);
        QCOMPARE(link.legacyCycles().first().requiredRole, AccessRole::Engineer);
        QCOMPARE(ctx->periodicSender()->count(), qsizetype(1));
        const auto runningTasks = ctx->periodicSender()->tasks();
        QCOMPARE(runningTasks.size(), 1);
        QCOMPARE(runningTasks.first().requiredRole, AccessRole::Engineer);

        // Stays running while Engineer across multiple ticks.
        QTRY_VERIFY_WITH_TIMEOUT(!link.legacyCycles().isEmpty() && link.legacyCycles().first().submitted >= 2, 1500);

        // An Operator-role write to the same CAN ID must NOT downgrade the active Engineer legacy cycle's required role.
        auto *opBtnWidget = ctx->registeredWidget(QStringLiteral("opCanBtn"));
        QVERIFY(opBtnWidget);
        auto *opPush = opBtnWidget->findChild<QPushButton *>();
        QVERIFY(opPush);
        opPush->click();
        QCoreApplication::processEvents();
        QCOMPARE(link.legacyCycles().size(), 1);
        QCOMPARE(link.legacyCycles().first().requiredRole, AccessRole::Engineer);
        QCOMPARE(ctx->periodicSender()->tasks().first().requiredRole, AccessRole::Engineer);

        // Downgrading to Operator immediately stops the Engineer-only legacy CAN cycle and logs periodic_auto_stop.
        ctx->accessController()->logoutToDefault();
        QCOMPARE(ctx->accessController()->currentRole(), AccessRole::Operator);
        QVERIFY(link.legacyCycles().isEmpty());
        QCOMPARE(ctx->periodicSender()->count(), qsizetype(0));

        ctx->auditStore()->flush();
        QString auditErr;
        const auto autoStops =
            AuditStore::queryLogs(auditDbPath, QStringLiteral("periodic_auto_stop"), {}, {}, 50, &auditErr);
        QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
        QCOMPARE(autoStops.size(), 1);
        QCOMPARE(autoStops.first().actionKind, QStringLiteral("periodic_auto_stop"));
        QCOMPARE(autoStops.first().actorRole, QStringLiteral("operator"));
        QCOMPARE(autoStops.first().outcome, WriteOutcome::Acknowledged);

        ctx->hub()->removeLink(&link);
        link.close();
        surface.clear();
        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void comboBoxWithoutSendEnforcesExplicitRequiredRole()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        RuntimePolicy policy;
        policy.accessControl.enabled = true;
        policy.accessControl.defaultRole = AccessRole::Operator;
        policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("4321"), 10000));

        Project project;
        project.appName = QStringLiteral("ComboBoxNoSendRbacTest");
        project.runtimePolicy = policy.toJson();
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("modeBox")},
                        {QStringLiteral("type"), QStringLiteral("ComboBox")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 10},
                                                                 {QStringLiteral("w"), 180},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("sendOnSelect"), false},
                                     {QStringLiteral("confirmBeforeSend"), true},
                                     {QStringLiteral("requiredRole"), QStringLiteral("engineer")},
                                     {QStringLiteral("currentIndex"), 0},
                                     {QStringLiteral("options"),
                                      QJsonArray{QJsonObject{{QStringLiteral("label"), QStringLiteral("Auto")},
                                                             {QStringLiteral("value"), QStringLiteral("auto")}},
                                                 QJsonObject{{QStringLiteral("label"), QStringLiteral("Manual")},
                                                             {QStringLiteral("value"), QStringLiteral("manual")}}}}}}}};

        RuntimeSurface surface;
        surface.build(project, true);
        surface.show();
        QCoreApplication::processEvents();

        RuntimeContext *ctx = surface.context();
        QVERIFY(ctx && ctx->accessController() && ctx->auditStore());
        const QString auditDbPath = dir.filePath(QStringLiteral("combo_rbac_audit.sqlite"));
        ctx->auditStore()->configureProject(project.appName, QStringLiteral("combo-rbac-key"), auditDbPath);
        ctx->accessController()->setPromptHandlerForTest(
            [](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> { return std::nullopt; });

        auto *comboWidget = dynamic_cast<ComboBoxWidget *>(ctx->registeredWidget(QStringLiteral("modeBox")));
        QVERIFY(comboWidget);
        auto *combo = comboWidget->findChild<FluentQt::ComboBox *>(QStringLiteral("hmiOptionCombo"));
        QVERIFY(combo);
        QCOMPARE(combo->currentIndex(), 0);
        QCOMPARE(comboWidget->inputValue(), std::optional<QVariant>(QStringLiteral("auto")));

        // Operator cannot change selection even when sendOnSelect=false and confirmBeforeSend=true.
        combo->setCurrentIndex(1);
        QCoreApplication::processEvents();

        QCOMPARE(combo->currentIndex(), 0);
        QCOMPARE(comboWidget->inputValue(), std::optional<QVariant>(QStringLiteral("auto")));

        ctx->auditStore()->flush();
        QString auditErr;
        const auto deniedLogs =
            AuditStore::queryLogs(auditDbPath, QStringLiteral("input_select"), {}, {}, 50, &auditErr);
        QVERIFY2(auditErr.isEmpty(), qPrintable(auditErr));
        QCOMPARE(deniedLogs.size(), 1);
        QCOMPARE(deniedLogs.first().actionKind, QStringLiteral("input_select"));
        QCOMPARE(deniedLogs.first().outcome, WriteOutcome::Denied);
        QCOMPARE(deniedLogs.first().target, QStringLiteral("modeBox"));
        QCOMPARE(deniedLogs.first().oldValue, QStringLiteral("Auto"));
        QCOMPARE(deniedLogs.first().newValue, QStringLiteral("Manual"));

        // Authenticating as Engineer allows selection.
        QString loginErr;
        QVERIFY2(ctx->accessController()->login(AccessRole::Engineer, QStringLiteral("4321"), &loginErr),
                 qPrintable(loginErr));
        combo->setCurrentIndex(1);
        QCoreApplication::processEvents();

        QCOMPARE(combo->currentIndex(), 1);
        QCOMPARE(comboWidget->inputValue(), std::optional<QVariant>(QStringLiteral("manual")));

        surface.clear();
        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void canCardReconnectRefreshesChannelDiscoveryWithoutSpinLoop()
    {
        struct HookState
        {
            QMutex mutex;
            QList<CanChannel> channels;
            std::atomic<int> scanCount{0};
            std::atomic<int> inFlight{0};
        };
        auto state = std::make_shared<HookState>();
        const auto clearHook = qScopeGuard([state] {
            CanAdapter::setChannelsHookForTest({});
            QTRY_COMPARE_WITH_TIMEOUT(state->inFlight.load(), 0, 2000);
            QCoreApplication::processEvents();
        });
        CanAdapter::setChannelsHookForTest(
            [state](const QString &adapter, QString *) -> QList<CanChannel> {
                state->inFlight.fetch_add(1);
                const auto finish = qScopeGuard([state] { state->inFlight.fetch_sub(1); });
                if (adapter == CanAdapter::Pcan) {
                    state->scanCount.fetch_add(1);
                }
                QMutexLocker lock(&state->mutex);
                return state->channels;
            });

        // 1. Single-channel PCAN card starts with 0 channels, backs off without spin-looping, then rediscovers.
        {
            Project project;
            project.appName = QStringLiteral("CanReconnectDiscoverySingleTest");
            project.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("canSingle")},
                            {QStringLiteral("type"), QStringLiteral("CanConfigCard")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                     {QStringLiteral("y"), 10},
                                                                     {QStringLiteral("w"), 380},
                                                                     {QStringLiteral("h"), 200}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("defaultAdapter"), CanAdapter::Pcan},
                                         {QStringLiteral("autoConnect"), true},
                                         {QStringLiteral("autoReconnect"), true},
                                         {QStringLiteral("reconnectIntervalMs"), 100}}}}};

            RuntimeSurface surface;
            surface.build(project, true);
            surface.show();
            QCoreApplication::processEvents();

            auto *card = qobject_cast<CanConfigCardWidget *>(surface.context()->registeredWidget(QStringLiteral("canSingle")));
            QVERIFY(card);

            QTRY_VERIFY_WITH_TIMEOUT(state->scanCount.load() >= 1, 2000);
            const int afterInitial = state->scanCount.load();
            QTest::qWait(350);
            const int afterBackoffWindow = state->scanCount.load();
            QVERIFY2(afterBackoffWindow - afterInitial <= 3,
                     qPrintable(QStringLiteral("Expected backoff without spin loop, delta=%1")
                                    .arg(afterBackoffWindow - afterInitial)));

            {
                QMutexLocker lock(&state->mutex);
                state->channels = {CanChannel{QStringLiteral("PCAN_TEST_BUS1"), QStringLiteral("PCAN_TEST_BUS1")}};
            }

            FluentQt::EditableComboBox *channelEdit = nullptr;
            for (auto *combo : card->findChildren<FluentQt::EditableComboBox *>()) {
                if (combo->objectName() != QLatin1String("canLocalAddress")) {
                    channelEdit = combo;
                    break;
                }
            }
            QVERIFY(channelEdit);

            QTRY_VERIFY_WITH_TIMEOUT(!card->detectedChannels().isEmpty() &&
                                         channelEdit->currentText() == QStringLiteral("PCAN_TEST_BUS1"),
                                     2500);
            QCOMPARE(card->detectedChannels().first().id, QStringLiteral("PCAN_TEST_BUS1"));
            QCOMPARE(card->detectedChannels().first().label, QStringLiteral("PCAN_TEST_BUS1"));

            surface.clear();
            QTRY_COMPARE_WITH_TIMEOUT(state->inFlight.load(), 0, 2000);
            QCoreApplication::processEvents();
        }

        // 2. Multi-channel PCAN card with auto-assigned channel recovers via backoff discovery without spin-looping.
        {
            QTRY_COMPARE_WITH_TIMEOUT(state->inFlight.load(), 0, 2000);
            {
                QMutexLocker lock(&state->mutex);
                state->channels.clear();
            }
            state->scanCount.store(0);

            Project project;
            project.appName = QStringLiteral("CanReconnectDiscoveryMultiTest");
            project.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("canMulti")},
                            {QStringLiteral("type"), QStringLiteral("CanConfigCard")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                     {QStringLiteral("y"), 10},
                                                                     {QStringLiteral("w"), 380},
                                                                     {QStringLiteral("h"), 220}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("defaultAdapter"), CanAdapter::Pcan},
                                         {QStringLiteral("autoConnect"), true},
                                         {QStringLiteral("autoReconnect"), true},
                                         {QStringLiteral("reconnectIntervalMs"), 100},
                                         {QStringLiteral("canChannels"),
                                          QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("CAN0")},
                                                                 {QStringLiteral("channel"), QString()}}}}}}}};

            RuntimeSurface surface;
            surface.build(project, true);
            surface.show();
            QCoreApplication::processEvents();

            auto *card = qobject_cast<CanConfigCardWidget *>(surface.context()->registeredWidget(QStringLiteral("canMulti")));
            QVERIFY(card);

            QTRY_VERIFY_WITH_TIMEOUT(state->scanCount.load() >= 1, 2000);
            const int afterInitial = state->scanCount.load();
            QTest::qWait(350);
            const int afterBackoffWindow = state->scanCount.load();
            QVERIFY2(afterBackoffWindow - afterInitial <= 3,
                     qPrintable(QStringLiteral("Expected multi-channel backoff without spin loop, delta=%1")
                                    .arg(afterBackoffWindow - afterInitial)));
            QVERIFY(card->detectedChannels().isEmpty());

            {
                QMutexLocker lock(&state->mutex);
                state->channels = {CanChannel{QStringLiteral("PCAN_TEST_BUS2"), QStringLiteral("PCAN_TEST_BUS2")}};
            }

            QTRY_VERIFY_WITH_TIMEOUT(!card->detectedChannels().isEmpty() &&
                                         card->channelSettings(0).channel == QStringLiteral("PCAN_TEST_BUS2"),
                                     2500);

            surface.clear();
            QTRY_COMPARE_WITH_TIMEOUT(state->inFlight.load(), 0, 2000);
            QCoreApplication::processEvents();
        }
    }

    void dataRecorderReportsFinalFlushSqliteErrorAndIsolatesNextProject()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QJsonObject logic{
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Temp")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 25.0}}}}};

        ProjectData data;
        data.configure(logic);
        QVERIFY(data.setParameter(QStringLiteral("Temp"), QStringLiteral("25.5")));

        DataRecorder recorder(&data);
        recorder.configureProject(logic, QStringLiteral("FinalFlushErrorProject"), {});
        DataRecorder::Config cfg;
        cfg.recordAllPoints = true;
        cfg.mode = DataRecorder::Mode::Periodic;
        cfg.intervalMs = 60000;
        cfg.enableSqlite = true;
        cfg.enableCsv = false;
        cfg.outputDir = dir.path();
        recorder.setConfig(cfg);

        QStringList errors;
        connect(&recorder, &DataRecorder::errorOccurred, &recorder,
                [&errors](const QString &msg) { errors.append(msg); });

        QString startErr;
        QVERIFY2(recorder.start(&startErr), qPrintable(startErr));
        const QString sqlitePath = recorder.status().currentSqlitePath;
        QVERIFY(!sqlitePath.isEmpty());

        // Install a SQLite trigger so the final flush inside closeSession() fails with 'disk full'.
        {
            const QString connName = QStringLiteral("tst_recorder_trigger_conn");
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
                db.setDatabaseName(sqlitePath);
                QVERIFY2(db.open(), qPrintable(db.lastError().text()));
                QSqlQuery q(db);
                QVERIFY2(q.exec(QStringLiteral("CREATE TRIGGER fail_samples_insert BEFORE INSERT ON samples "
                                               "BEGIN SELECT RAISE(ABORT, 'disk full'); END;")),
                         qPrintable(q.lastError().text()));
                db.close();
            }
            QSqlDatabase::removeDatabase(connName);
        }

        recorder.recordNow();
        recorder.stop();

        QTRY_VERIFY_WITH_TIMEOUT(!errors.isEmpty(), 2000);
        QVERIFY2(errors.last().contains(QStringLiteral("disk full")), qPrintable(errors.last()));
        QVERIFY2(!recorder.status().lastError.isEmpty() &&
                     recorder.status().lastError.contains(QStringLiteral("disk full")),
                 qPrintable(recorder.status().lastError));

        // Starting another session and switching projects via configureProject() must NOT leak stale queued errors.
        const int errorsBeforeReconfigure = errors.size();
        QVERIFY2(recorder.start(&startErr), qPrintable(startErr));
        recorder.recordNow();
        recorder.configureProject(logic, QStringLiteral("NextProjectAfterError"), {});
        QCoreApplication::processEvents();
        QTest::qWait(50);
        QCoreApplication::processEvents();

        QCOMPARE(errors.size(), errorsBeforeReconfigure);
        QVERIFY2(recorder.status().lastError.isEmpty(), qPrintable(recorder.status().lastError));

        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void v016VisionViewStreamsOverlaysAndSelfCheck()
    {
        const auto makeTinyJpeg = [](const QColor &color) -> QByteArray {
            QImage img(24, 16, QImage::Format_RGB32);
            img.fill(color);
            QByteArray bytes;
            QBuffer buf(&bytes);
            buf.open(QIODevice::WriteOnly);
            QImageWriter writer(&buf, "jpg");
            writer.setQuality(85);
            writer.write(img);
            return bytes;
        };

        const QByteArray redJpeg = makeTinyJpeg(QColor(220, 40, 40));
        const QByteArray greenJpeg = makeTinyJpeg(QColor(40, 200, 80));
        QVERIFY(!redJpeg.isEmpty() && !greenJpeg.isEmpty());

        // 1. VisionView with synthetic AOI source + live ProjectData overlays (OK -> NG, SN, score, dynamic ROI) + renderAnnotatedImage().
        {
            Project project;
            project.appName = QStringLiteral("VisionOverlayTest");
            project.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("VerdictPt")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), QStringLiteral("OK")}},
                            QJsonObject{{QStringLiteral("name"), QStringLiteral("SnPt")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), QStringLiteral("SN-2026-0001")}},
                            QJsonObject{{QStringLiteral("name"), QStringLiteral("ScorePt")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), 0.992}},
                            QJsonObject{{QStringLiteral("name"), QStringLiteral("RoiXPt")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), 0.15}},
                            QJsonObject{{QStringLiteral("name"), QStringLiteral("RoiYPt")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), 0.25}}}}};
            project.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("cam1")},
                            {QStringLiteral("type"), QStringLiteral("VisionView")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                     {QStringLiteral("y"), 10},
                                                                     {QStringLiteral("w"), 420},
                                                                     {QStringLiteral("h"), 280}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("title"), QStringLiteral("AOI Cam 1")},
                                         {QStringLiteral("sourceMode"), QStringLiteral("本地图像/测试源")},
                                         {QStringLiteral("sourceUrl"), QStringLiteral("sim://inspection")},
                                         {QStringLiteral("resultPoint"), QStringLiteral("VerdictPt")},
                                         {QStringLiteral("snPoint"), QStringLiteral("SnPt")},
                                         {QStringLiteral("scorePoint"), QStringLiteral("ScorePt")},
                                         {QStringLiteral("roiXPoint"), QStringLiteral("RoiXPt")},
                                         {QStringLiteral("roiYPoint"), QStringLiteral("RoiYPt")},
                                         {QStringLiteral("roiEnabled"), true},
                                         {QStringLiteral("showHud"), true},
                                         {QStringLiteral("showCrosshair"), true}}}}};

            RuntimeSurface surface;
            surface.build(project, true);
            surface.show();
            QCoreApplication::processEvents();

            auto *vision = dynamic_cast<VisionViewWidget *>(surface.context()->registeredWidget(QStringLiteral("cam1")));
            QVERIFY(vision);
            QTRY_VERIFY_WITH_TIMEOUT(!vision->currentFrame().isNull(), 2000);
            QCOMPARE(vision->currentVerdict(), VisionViewWidget::Verdict::Ok);
            QCOMPARE(vision->currentSn(), QStringLiteral("SN-2026-0001"));
            QVERIFY(vision->currentScore().has_value());
            QVERIFY(qAbs(*vision->currentScore() - 0.992) < 1e-4);
            QVERIFY(qAbs(vision->currentNormalizedRoi().x() - 0.15) < 1e-4);
            QVERIFY(qAbs(vision->currentNormalizedRoi().y() - 0.25) < 1e-4);

            // Switch live points: OK -> NG, updated SN, score, and ROI coordinates.
            auto *pd = surface.context()->projectData();
            QVERIFY(pd->setParameter(QStringLiteral("VerdictPt"), QStringLiteral("NG")));
            QVERIFY(pd->setParameter(QStringLiteral("SnPt"), QStringLiteral("SN-2026-9999")));
            QVERIFY(pd->setParameter(QStringLiteral("ScorePt"), QStringLiteral("0.415")));
            QVERIFY(pd->setParameter(QStringLiteral("RoiXPt"), QStringLiteral("0.31")));
            QVERIFY(pd->setParameter(QStringLiteral("RoiYPt"), QStringLiteral("0.18")));
            QCoreApplication::processEvents();

            QCOMPARE(vision->currentVerdict(), VisionViewWidget::Verdict::Ng);
            QCOMPARE(vision->currentSn(), QStringLiteral("SN-2026-9999"));
            QVERIFY(vision->currentScore().has_value() && qAbs(*vision->currentScore() - 0.415) < 1e-4);
            QVERIFY(qAbs(vision->currentNormalizedRoi().x() - 0.31) < 1e-4);
            QVERIFY(qAbs(vision->currentNormalizedRoi().y() - 0.18) < 1e-4);

            const QJsonObject overlay = vision->buildOverlayJson(1700000000000LL);
            QCOMPARE(overlay.value(QStringLiteral("verdict")).toString(), QStringLiteral("NG"));
            QCOMPARE(overlay.value(QStringLiteral("sn")).toString(), QStringLiteral("SN-2026-9999"));
            const QImage annotated = VisionViewWidget::renderAnnotatedImage(vision->currentFrame(), overlay);
            QVERIFY(!annotated.isNull());
            QCOMPARE(annotated.size(), vision->currentFrame().size());
            QVERIFY(!vision->grab().isNull());

            surface.clear();
        }

        // 2. Loopback HTTP MJPEG stream delivers decoded QImage via frameReady.
        {
            QTcpServer server;
            QVERIFY(server.listen(QHostAddress::LocalHost, 0));
            connect(&server, &QTcpServer::newConnection, &server, [&server, &redJpeg]() {
                while (QTcpSocket *sock = server.nextPendingConnection()) {
                    connect(sock, &QTcpSocket::readyRead, sock, [sock, redJpeg]() {
                        if (sock->property("sent").toBool()) {
                            return;
                        }
                        const QByteArray req = sock->readAll();
                        if (!req.contains("\r\n\r\n")) {
                            return;
                        }
                        sock->setProperty("sent", true);
                        QByteArray resp;
                        resp += "HTTP/1.1 200 OK\r\n"
                                "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
                                "Cache-Control: no-cache\r\n\r\n";
                        resp += "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " +
                                QByteArray::number(redJpeg.size()) + "\r\n\r\n" + redJpeg + "\r\n";
                        resp += "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " +
                                QByteArray::number(redJpeg.size()) + "\r\n\r\n" + redJpeg + "\r\n";
                        sock->write(resp);
                        sock->flush();
                    });
                    connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
                }
            });

            VisionStreamClient client;
            QList<QImage> frames;
            connect(&client, &VisionStreamClient::frameReady, &client,
                    [&frames](const QImage &img, qint64) { frames.append(img); });
            VisionStreamClient::Config cfg;
            cfg.sourceMode = QStringLiteral("HTTP MJPEG");
            cfg.sourceUrl = QStringLiteral("http://127.0.0.1:%1/stream.mjpg").arg(server.serverPort());
            client.configure(cfg);
            client.start();

            QTRY_VERIFY_WITH_TIMEOUT(!frames.isEmpty(), 3000);
            QCOMPARE(frames.first().size(), QSize(24, 16));
            client.stop();
        }

        // 3. Loopback HTTP Snapshot polling delivers decoded QImage via frameReady.
        {
            QTcpServer server;
            QVERIFY(server.listen(QHostAddress::LocalHost, 0));
            connect(&server, &QTcpServer::newConnection, &server, [&server, &greenJpeg]() {
                while (QTcpSocket *sock = server.nextPendingConnection()) {
                    connect(sock, &QTcpSocket::readyRead, sock, [sock, greenJpeg]() {
                        if (sock->property("sent").toBool()) {
                            return;
                        }
                        const QByteArray req = sock->readAll();
                        if (!req.contains("\r\n\r\n")) {
                            return;
                        }
                        sock->setProperty("sent", true);
                        QByteArray resp;
                        resp += "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: " +
                                QByteArray::number(greenJpeg.size()) + "\r\nConnection: close\r\n\r\n" + greenJpeg;
                        sock->write(resp);
                        sock->flush();
                        sock->disconnectFromHost();
                    });
                    connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
                }
            });

            VisionStreamClient client;
            QList<QImage> frames;
            connect(&client, &VisionStreamClient::frameReady, &client,
                    [&frames](const QImage &img, qint64) { frames.append(img); });
            VisionStreamClient::Config cfg;
            cfg.sourceMode = QStringLiteral("HTTP 快照轮询");
            cfg.sourceUrl = QStringLiteral("http://127.0.0.1:%1/snapshot.jpg").arg(server.serverPort());
            cfg.pollIntervalMs = 150;
            client.configure(cfg);
            client.start();

            QTRY_VERIFY_WITH_TIMEOUT(!frames.isEmpty(), 3000);
            QCOMPARE(frames.first().size(), QSize(24, 16));
            client.stop();
        }

        // 4. Loopback RFC 6455 WebSocket server delivers BOTH a binary JPEG frame and a text JSON base64 frame.
        const auto buildServerWsFrame = [](quint8 opcode, const QByteArray &payload) -> QByteArray {
            QByteArray frame;
            frame.append(char(0x80 | (opcode & 0x0F))); // FIN=1, unmasked server->client
            const quint64 len = quint64(payload.size());
            if (len <= 125) {
                frame.append(char(len));
            } else if (len <= 65535) {
                frame.append(char(126));
                frame.append(char((len >> 8) & 0xFF));
                frame.append(char(len & 0xFF));
            } else {
                frame.append(char(127));
                for (int shift = 56; shift >= 0; shift -= 8) {
                    frame.append(char((len >> shift) & 0xFF));
                }
            }
            frame.append(payload);
            return frame;
        };

        const auto wsHandshakeResponse = [](const QByteArray &req) -> QByteArray {
            QByteArray clientKey;
            for (const QByteArray &line : req.split('\n')) {
                const QByteArray trimmed = line.trimmed();
                const int colon = trimmed.indexOf(':');
                if (colon > 0 && trimmed.left(colon).trimmed().toLower() == "sec-websocket-key") {
                    clientKey = trimmed.mid(colon + 1).trimmed();
                    break;
                }
            }
            const QByteArray accept =
                QCryptographicHash::hash(clientKey + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11",
                                         QCryptographicHash::Sha1)
                    .toBase64();
            return "HTTP/1.1 101 Switching Protocols\r\n"
                   "Upgrade: websocket\r\n"
                   "Connection: Upgrade\r\n"
                   "Sec-WebSocket-Accept: " +
                   accept + "\r\n\r\n";
        };

        {
            QTcpServer server;
            QVERIFY(server.listen(QHostAddress::LocalHost, 0));
            connect(&server, &QTcpServer::newConnection, &server,
                    [&server, &redJpeg, &greenJpeg, &buildServerWsFrame, &wsHandshakeResponse]() {
                        while (QTcpSocket *sock = server.nextPendingConnection()) {
                            connect(sock, &QTcpSocket::readyRead, sock,
                                    [sock, redJpeg, greenJpeg, buildServerWsFrame, wsHandshakeResponse]() {
                                        if (sock->property("upgraded").toBool()) {
                                            sock->readAll();
                                            return;
                                        }
                                        const QByteArray req = sock->readAll();
                                        if (!req.contains("\r\n\r\n")) {
                                            return;
                                        }
                                        sock->setProperty("upgraded", true);
                                        sock->write(wsHandshakeResponse(req));
                                        // Frame 1: binary JPEG frame (opcode 0x2)
                                        sock->write(buildServerWsFrame(0x2, redJpeg));
                                        // Frame 2: text JSON base64 frame (opcode 0x1)
                                        const QByteArray jsonPayload =
                                            QByteArray("{\"image\":\"data:image/jpeg;base64,") +
                                            greenJpeg.toBase64() + "\"}";
                                        sock->write(buildServerWsFrame(0x1, jsonPayload));
                                        sock->flush();
                                    });
                            connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
                        }
                    });

            VisionStreamClient client;
            QList<QImage> frames;
            connect(&client, &VisionStreamClient::frameReady, &client,
                    [&frames](const QImage &img, qint64) { frames.append(img); });
            VisionStreamClient::Config cfg;
            cfg.sourceMode = QStringLiteral("WebSocket 帧流");
            cfg.sourceUrl = QStringLiteral("ws://127.0.0.1:%1/frames").arg(server.serverPort());
            client.configure(cfg);
            client.start();

            QTRY_VERIFY_WITH_TIMEOUT(frames.size() >= 2, 3000);
            QCOMPARE(frames.at(0).size(), QSize(24, 16));
            QCOMPARE(frames.at(1).size(), QSize(24, 16));
            client.stop();
        }

        // 5. 8 MiB oversize WebSocket frame protection: client disconnects cleanly without OOM/crash.
        {
            QTcpServer server;
            QVERIFY(server.listen(QHostAddress::LocalHost, 0));
            connect(&server, &QTcpServer::newConnection, &server, [&server, &wsHandshakeResponse]() {
                while (QTcpSocket *sock = server.nextPendingConnection()) {
                    connect(sock, &QTcpSocket::readyRead, sock, [sock, wsHandshakeResponse]() {
                        if (sock->property("upgraded").toBool()) {
                            sock->readAll();
                            return;
                        }
                        const QByteArray req = sock->readAll();
                        if (!req.contains("\r\n\r\n")) {
                            return;
                        }
                        sock->setProperty("upgraded", true);
                        sock->write(wsHandshakeResponse(req));
                        // Header advertising a 9 MiB binary frame (exceeds 8 MiB cap).
                        const quint64 oversizeLen = 9ULL * 1024ULL * 1024ULL;
                        QByteArray hdr;
                        hdr.append(char(0x82));
                        hdr.append(char(127));
                        for (int shift = 56; shift >= 0; shift -= 8) {
                            hdr.append(char((oversizeLen >> shift) & 0xFF));
                        }
                        sock->write(hdr);
                        sock->flush();
                    });
                    connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
                }
            });

            VisionStreamClient client;
            QStringList seenErrors;
            connect(&client, &VisionStreamClient::statusChanged, &client,
                    [&seenErrors](const QString &, bool, const QString &err) {
                        if (!err.isEmpty()) {
                            seenErrors.append(err);
                        }
                    });
            VisionStreamClient::Config cfg;
            cfg.sourceMode = QStringLiteral("WebSocket 帧流");
            cfg.sourceUrl = QStringLiteral("ws://127.0.0.1:%1/oversize").arg(server.serverPort());
            client.configure(cfg);
            client.start();

            QTRY_VERIFY_WITH_TIMEOUT(!seenErrors.isEmpty(), 3000);
            QVERIFY2(seenErrors.first().contains(QStringLiteral("8 MiB")), qPrintable(seenErrors.first()));
            QVERIFY(!client.isConnected());
            client.stop();
        }

        // 6. RuntimeMode::SelfCheck zero-network isolation: loopback server must receive 0 connections.
        {
            QTcpServer server;
            QVERIFY(server.listen(QHostAddress::LocalHost, 0));
            int connectionCount = 0;
            connect(&server, &QTcpServer::newConnection, &server, [&server, &connectionCount]() {
                while (QTcpSocket *sock = server.nextPendingConnection()) {
                    ++connectionCount;
                    sock->disconnectFromHost();
                    sock->deleteLater();
                }
            });

            Project project;
            project.appName = QStringLiteral("VisionSelfCheckIsolation");
            project.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("mjpegCam")},
                            {QStringLiteral("type"), QStringLiteral("VisionView")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                     {QStringLiteral("y"), 10},
                                                                     {QStringLiteral("w"), 300},
                                                                     {QStringLiteral("h"), 200}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("sourceMode"), QStringLiteral("HTTP MJPEG")},
                                         {QStringLiteral("sourceUrl"),
                                          QStringLiteral("http://127.0.0.1:%1/mjpg").arg(server.serverPort())}}}},
                QJsonObject{{QStringLiteral("id"), QStringLiteral("wsCam")},
                            {QStringLiteral("type"), QStringLiteral("VisionView")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 320},
                                                                     {QStringLiteral("y"), 10},
                                                                     {QStringLiteral("w"), 300},
                                                                     {QStringLiteral("h"), 200}}},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("sourceMode"), QStringLiteral("WebSocket 帧流")},
                                         {QStringLiteral("sourceUrl"),
                                          QStringLiteral("ws://127.0.0.1:%1/ws").arg(server.serverPort())}}}}};

            RuntimeSurface surface;
            surface.context()->setRuntimeMode(RuntimeContext::RuntimeMode::SelfCheck);
            surface.build(project, true);
            surface.show();
            QTest::qWait(150);
            QCoreApplication::processEvents();
            QCOMPARE(connectionCount, 0);
            surface.clear();
        }

        // 7. Raster-only allowlist: HTTP Snapshot and WebSocket must reject SVG payloads (0 frames decoded).
        const QByteArray svgPayload =
            R"(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"><rect width="32" height="32" fill="red"/></svg>)";
        {
            QTcpServer server;
            QVERIFY(server.listen(QHostAddress::LocalHost, 0));
            connect(&server, &QTcpServer::newConnection, &server, [&server, &svgPayload]() {
                while (QTcpSocket *sock = server.nextPendingConnection()) {
                    connect(sock, &QTcpSocket::readyRead, sock, [sock, svgPayload]() {
                        if (sock->property("sent").toBool()) {
                            return;
                        }
                        if (!sock->readAll().contains("\r\n\r\n")) {
                            return;
                        }
                        sock->setProperty("sent", true);
                        const QByteArray resp =
                            "HTTP/1.1 200 OK\r\nContent-Type: image/svg+xml\r\nContent-Length: " +
                            QByteArray::number(svgPayload.size()) + "\r\nConnection: close\r\n\r\n" + svgPayload;
                        sock->write(resp);
                        sock->flush();
                        sock->disconnectFromHost();
                    });
                    connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
                }
            });

            VisionStreamClient client;
            int decodedCount = 0;
            QStringList errors;
            connect(&client, &VisionStreamClient::frameReady, &client,
                    [&decodedCount](const QImage &, qint64) { ++decodedCount; });
            connect(&client, &VisionStreamClient::statusChanged, &client,
                    [&errors](const QString &, bool, const QString &err) {
                        if (!err.isEmpty()) {
                            errors.append(err);
                        }
                    });
            VisionStreamClient::Config cfg;
            cfg.sourceMode = QStringLiteral("HTTP 快照轮询");
            cfg.sourceUrl = QStringLiteral("http://127.0.0.1:%1/evil.svg").arg(server.serverPort());
            cfg.pollIntervalMs = 200;
            client.configure(cfg);
            client.start();

            QTRY_VERIFY_WITH_TIMEOUT(!errors.isEmpty(), 3000);
            QCOMPARE(decodedCount, 0);
            client.stop();
        }

        {
            QTcpServer server;
            QVERIFY(server.listen(QHostAddress::LocalHost, 0));
            connect(&server, &QTcpServer::newConnection, &server,
                    [&server, &svgPayload, &buildServerWsFrame, &wsHandshakeResponse]() {
                        while (QTcpSocket *sock = server.nextPendingConnection()) {
                            connect(sock, &QTcpSocket::readyRead, sock,
                                    [sock, svgPayload, buildServerWsFrame, wsHandshakeResponse]() {
                                        if (sock->property("upgraded").toBool()) {
                                            sock->readAll();
                                            return;
                                        }
                                        const QByteArray req = sock->readAll();
                                        if (!req.contains("\r\n\r\n")) {
                                            return;
                                        }
                                        sock->setProperty("upgraded", true);
                                        sock->write(wsHandshakeResponse(req));
                                        // Send raw SVG binary frame + SVG JSON base64 text frame.
                                        sock->write(buildServerWsFrame(0x2, svgPayload));
                                        sock->write(buildServerWsFrame(
                                            0x1, QByteArray("{\"image\":\"data:image/svg+xml;base64,") +
                                                     svgPayload.toBase64() + "\"}"));
                                        sock->flush();
                                    });
                            connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
                        }
                    });

            VisionStreamClient client;
            int decodedCount = 0;
            connect(&client, &VisionStreamClient::frameReady, &client,
                    [&decodedCount](const QImage &, qint64) { ++decodedCount; });
            VisionStreamClient::Config cfg;
            cfg.sourceMode = QStringLiteral("WebSocket 帧流");
            cfg.sourceUrl = QStringLiteral("ws://127.0.0.1:%1/svgws").arg(server.serverPort());
            client.configure(cfg);
            client.start();

            QTRY_VERIFY_WITH_TIMEOUT(client.isConnected(), 3000);
            QTest::qWait(120);
            QCoreApplication::processEvents();
            QCOMPARE(decodedCount, 0);
            client.stop();
        }

        // 8. RFC 6455 §5.1: server-masked WebSocket frame must be rejected and disconnected.
        {
            QTcpServer server;
            QVERIFY(server.listen(QHostAddress::LocalHost, 0));
            connect(&server, &QTcpServer::newConnection, &server, [&server, &redJpeg, &wsHandshakeResponse]() {
                while (QTcpSocket *sock = server.nextPendingConnection()) {
                    connect(sock, &QTcpSocket::readyRead, sock, [sock, redJpeg, wsHandshakeResponse]() {
                        if (sock->property("upgraded").toBool()) {
                            sock->readAll();
                            return;
                        }
                        const QByteArray req = sock->readAll();
                        if (!req.contains("\r\n\r\n")) {
                            return;
                        }
                        sock->setProperty("upgraded", true);
                        sock->write(wsHandshakeResponse(req));
                        // Illegal server->client masked binary frame (MASK bit 0x80 set on byte 1).
                        const QByteArray tiny = redJpeg.left(16);
                        const uchar mask[4] = {0x12, 0x34, 0x56, 0x78};
                        QByteArray frame;
                        frame.append(char(0x82));
                        frame.append(char(0x80 | tiny.size()));
                        frame.append(reinterpret_cast<const char *>(mask), 4);
                        for (qsizetype i = 0; i < tiny.size(); ++i) {
                            frame.append(char(uchar(tiny.at(i)) ^ mask[i & 3]));
                        }
                        sock->write(frame);
                        sock->flush();
                    });
                    connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
                }
            });

            VisionStreamClient client;
            int decodedCount = 0;
            QStringList errors;
            connect(&client, &VisionStreamClient::frameReady, &client,
                    [&decodedCount](const QImage &, qint64) { ++decodedCount; });
            connect(&client, &VisionStreamClient::statusChanged, &client,
                    [&errors](const QString &, bool, const QString &err) {
                        if (!err.isEmpty()) {
                            errors.append(err);
                        }
                    });
            VisionStreamClient::Config cfg;
            cfg.sourceMode = QStringLiteral("WebSocket 帧流");
            cfg.sourceUrl = QStringLiteral("ws://127.0.0.1:%1/masked").arg(server.serverPort());
            client.configure(cfg);
            client.start();

            QTRY_VERIFY_WITH_TIMEOUT(!errors.isEmpty(), 3000);
            QVERIFY(!client.isConnected());
            QCOMPARE(decodedCount, 0);
            client.stop();
        }

        // 9. IndustrialWidget in 'bits' mode with 3 states safely sets error state on decoded value 3 (no OOB/crash).
        {
            auto &packs = SvgWidgetPackRegistry::instance();
            const auto cleanup = qScopeGuard([&packs]() { packs.clearDynamicPacksForTest(); });
            const QJsonObject manifest{
                {QStringLiteral("formatVersion"), 1},
                {QStringLiteral("packId"), QStringLiteral("acme.bitsbound")},
                {QStringLiteral("name"), QStringLiteral("Bits Bound Test Pack")},
                {QStringLiteral("widgets"),
                 QJsonArray{QJsonObject{
                     {QStringLiteral("type"), QStringLiteral("TriState")},
                     {QStringLiteral("name"), QStringLiteral("TriState")},
                     {QStringLiteral("group"), QStringLiteral("equipment")},
                     {QStringLiteral("mode"), QStringLiteral("bits")},
                     {QStringLiteral("states"), QJsonArray{QStringLiteral("S0"), QStringLiteral("S1"), QStringLiteral("S2")}},
                     {QStringLiteral("svg"),
                      QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 80 80\">"
                                     "<rect x=\"8\" y=\"8\" width=\"64\" height=\"64\" fill=\"{{body}}\" stroke=\"{{edge}}\"/>"
                                     "</svg>")}}}}};
            QString packErr;
            QVERIFY2(packs.loadPackJson(manifest, QString(), QStringLiteral("file"), &packErr), qPrintable(packErr));

            RuntimeContext ctx;
            ctx.setActive(true);
            std::unique_ptr<HmiWidget> w(
                createHmiWidget(QStringLiteral("acme.bitsbound.TriState"),
                                QJsonObject{{QStringLiteral("title"), QStringLiteral("TriState")}}));
            auto *iw = dynamic_cast<IndustrialWidget *>(w.get());
            QVERIFY(iw);
            iw->resize(140, 120);
            iw->attach(&ctx);

            BindingEntry binding;
            binding.parseMode = ParseMode::DataPoint;
            binding.key = QStringLiteral("stateBits");
            iw->applyBoundValue(QVariant(2), binding);
            QCOMPARE(iw->reading(), std::optional<double>(2.0));
            QVERIFY(!iw->grab().isNull());

            // Decoded value 3 is out of range for states.size() == 3 -> must NOT crash/OOB, must clear reading & show error.
            iw->applyBoundValue(QVariant(3), binding);
            QVERIFY(!iw->reading().has_value());
            QVERIFY2(iw->readingText().contains(QStringLiteral("数据异常")), qPrintable(iw->readingText()));
            QVERIFY(!iw->grab().isNull());
            iw->detach();
        }
    }

    void v016FaultRecorder4DVisionForensicsAndEvidenceBundle()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const auto makeJpeg = [](const QColor &color) -> QByteArray {
            QImage img(64, 48, QImage::Format_RGB32);
            img.fill(color);
            QByteArray bytes;
            QBuffer buf(&bytes);
            buf.open(QIODevice::WriteOnly);
            QImageWriter writer(&buf, "jpg");
            writer.setQuality(85);
            writer.write(img);
            return bytes;
        };

        const QJsonObject logic{
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Temp")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 45.0}},
                        QJsonObject{{QStringLiteral("name"), QStringLiteral("Score")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 0.98}}}}};

        ProjectData data;
        CommHub hub;
        data.configure(logic);

        FaultRecorder recorder(&data, &hub);
        recorder.configureProject(logic, QStringLiteral("Forensics4DTest"), QStringLiteral("forensics-4d-key"));
        FaultRecorder::Config cfg;
        cfg.captureVision = true;
        cfg.preTriggerSec = 5;
        cfg.postTriggerSec = 2;
        cfg.sampleIntervalMs = 200;
        cfg.outputDir = dir.filePath(QStringLiteral("fault_4d_db"));
        recorder.setConfig(cfg);

        const qint64 t0 = 1700000100000LL;
        qint64 fakeNow = t0 - 1500;
        recorder.setClock([&fakeNow]() { return fakeNow; });

        QString err;
        QVERIFY2(recorder.setArmed(true, &err), qPrintable(err));

        const auto pushOverlayFrame = [&](qint64 offsetMs, const QColor &color, const QString &verdict, double score) {
            fakeNow = t0 + offsetMs;
            recorder.sampleNow();
            const QJsonObject overlay{
                {QStringLiteral("title"), QStringLiteral("AOI Top Cam")},
                {QStringLiteral("timestampMs"), fakeNow},
                {QStringLiteral("verdict"), verdict},
                {QStringLiteral("verdictText"), verdict},
                {QStringLiteral("sn"), QStringLiteral("SN-4D-001")},
                {QStringLiteral("score"), score},
                {QStringLiteral("roiEnabled"), true},
                {QStringLiteral("roiLabel"), QStringLiteral("ROI-A1")},
                {QStringLiteral("roiX"), 0.2},
                {QStringLiteral("roiY"), 0.2},
                {QStringLiteral("roiW"), 0.6},
                {QStringLiteral("roiH"), 0.6},
            };
            recorder.pushVisionFrame(QStringLiteral("camAoi"), QStringLiteral("AOI Top Cam"), fakeNow, makeJpeg(color),
                                     64, 48, QString::fromUtf8(QJsonDocument(overlay).toJson(QJsonDocument::Compact)));
        };

        // Pre-trigger frames at -1.5s, -1.0s, and 0.0s.
        pushOverlayFrame(-1500, QColor(40, 140, 220), QStringLiteral("OK"), 0.99);
        pushOverlayFrame(-1000, QColor(40, 180, 90), QStringLiteral("OK"), 0.97);
        QVERIFY(data.setParameter(QStringLiteral("Temp"), QStringLiteral("88.5")));
        QVERIFY(data.setParameter(QStringLiteral("Score"), QStringLiteral("0.32")));
        pushOverlayFrame(0, QColor(220, 40, 40), QStringLiteral("NG"), 0.32);

        QVERIFY2(recorder.triggerManual(QStringLiteral("AOI NG Defect"), &err), qPrintable(err));

        // Post-trigger frames at +0.5s, +1.0s, +1.5s.
        pushOverlayFrame(500, QColor(220, 120, 30), QStringLiteral("NG"), 0.35);
        pushOverlayFrame(1000, QColor(200, 170, 40), QStringLiteral("NG"), 0.40);
        pushOverlayFrame(1500, QColor(90, 160, 220), QStringLiteral("OK"), 0.95);

        fakeNow = t0 + 2100;
        QVERIFY2(recorder.finalizeActiveCapture(&err), qPrintable(err));
        recorder.flush();
        QCoreApplication::processEvents();

        const QString dbPath = recorder.effectiveSqlitePath();
        const auto records = HistoryStore::listFaultRecords(dbPath, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(records.size(), 1);
        const qint64 faultId = records.first().id;
        QCOMPARE(records.first().keyframeCount, 3);

        // 1. Verify SQLite fault_keyframes returns -1.0s, 0.0s, and +1.0s keyframes with valid JPEG & overlay.
        const auto keyframes = HistoryStore::queryFaultKeyframes(dbPath, faultId, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(keyframes.size(), 3);
        QStringList roleTags;
        for (const FaultKeyframeRow &kf : keyframes) {
            roleTags.append(kf.roleTag);
            QCOMPARE(kf.cameraId, QStringLiteral("camAoi"));
            QVERIFY(!kf.jpegBytes.isEmpty());
            const QImage decoded = QImage::fromData(kf.jpegBytes, "JPG");
            QVERIFY(!decoded.isNull());
            QCOMPARE(decoded.size(), QSize(64, 48));
            const QJsonObject ov = QJsonDocument::fromJson(kf.overlayJson.toUtf8()).object();
            QCOMPARE(ov.value(QStringLiteral("sn")).toString(), QStringLiteral("SN-4D-001"));
        }
        QVERIFY(roleTags.contains(QStringLiteral("-1.0s")));
        QVERIFY(roleTags.contains(QStringLiteral("0.0s")));
        QVERIFY(roleTags.contains(QStringLiteral("+1.0s")));

        // 2. Verify FaultRecorderView playback shows faultVisionCard, syncs on slider move, and thumbnail click jumps cursor.
        openFaultRecorderDialog(logic, &recorder, nullptr, 1);
        QPointer<QWidget> faultWin;
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == QLatin1String("faultRecorderWindow")) {
                faultWin = w;
                break;
            }
        }
        QVERIFY(faultWin);
        QCoreApplication::processEvents();

        auto *visionCard = faultWin->findChild<QWidget *>(QStringLiteral("faultVisionCard"));
        auto *visionMeta = faultWin->findChild<QLabel *>(QStringLiteral("faultVisionMetaLabel"));
        auto *playheadLabel = faultWin->findChild<QLabel *>(QStringLiteral("faultPlayheadLabel"));
        auto *slider = faultWin->findChild<QSlider *>(QStringLiteral("faultTimelineSlider"));
        QVERIFY(visionCard && visionMeta && playheadLabel && slider);
        QVERIFY(visionCard->isVisible());
        QVERIFY2(visionMeta->text().contains(QStringLiteral("0.0s")), qPrintable(visionMeta->text()));

        // Move timeline slider to start (-1.5s) -> vision card switches to -1.0s keyframe.
        slider->setValue(slider->minimum());
        QCoreApplication::processEvents();
        QVERIFY2(visionMeta->text().contains(QStringLiteral("-1.0s")), qPrintable(visionMeta->text()));

        // Click the +1.0s thumbnail button -> jumps playhead cursor & selects +1.0s keyframe.
        QPushButton *postThumbBtn = nullptr;
        for (auto *btn : visionCard->findChildren<QPushButton *>()) {
            if (btn->property("faultKeyframeIndex").isValid() && btn->text().contains(QStringLiteral("+1.0s"))) {
                postThumbBtn = btn;
                break;
            }
        }
        QVERIFY(postThumbBtn);
        postThumbBtn->click();
        QCoreApplication::processEvents();
        QVERIFY2(visionMeta->text().contains(QStringLiteral("+1.0s")), qPrintable(visionMeta->text()));
        QVERIFY2(playheadLabel->text().contains(QStringLiteral("+1.00s")), qPrintable(playheadLabel->text()));

        faultWin->close();
        QTRY_VERIFY(faultWin.isNull());

        // 3. Verify HistoryStore::exportFaultEvidenceBundle writes manifest.json (verified SHA-256), CSVs, keyframes, and zero-CDN report.html.
        const QString bundleDir = dir.filePath(QStringLiteral("evidence_bundle"));
        QVERIFY2(HistoryStore::exportFaultEvidenceBundle(dbPath, faultId, bundleDir, &err), qPrintable(err));

        const QDir bDir(bundleDir);
        QFile manifestFile(bDir.filePath(QStringLiteral("manifest.json")));
        QVERIFY(manifestFile.open(QIODevice::ReadOnly));
        const QJsonObject manifest = QJsonDocument::fromJson(manifestFile.readAll()).object();
        QCOMPARE(manifest.value(QStringLiteral("version")).toInt(), 1);
        QCOMPARE(manifest.value(QStringLiteral("fault")).toObject().value(QStringLiteral("id")).toVariant().toLongLong(),
                 faultId);
        const QJsonArray files = manifest.value(QStringLiteral("files")).toArray();
        QVERIFY(files.size() >= 9); // waveforms.csv + events.csv + 3*(jpg + annotated.png) + report.html

        bool sawWaveforms = false;
        bool sawEvents = false;
        bool sawReport = false;
        int rawJpgCount = 0;
        int annotatedPngCount = 0;
        for (const QJsonValue &entryVal : files) {
            const QJsonObject entry = entryVal.toObject();
            const QString relPath = entry.value(QStringLiteral("path")).toString();
            const qint64 expectedBytes = entry.value(QStringLiteral("bytes")).toVariant().toLongLong();
            const QString expectedSha = entry.value(QStringLiteral("sha256")).toString();
            QFile f(bDir.filePath(relPath));
            QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(relPath));
            const QByteArray payload = f.readAll();
            QCOMPARE(qint64(payload.size()), expectedBytes);
            const QString actualSha =
                QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
            QCOMPARE(actualSha, expectedSha);

            if (relPath == QLatin1String("waveforms.csv")) {
                sawWaveforms = true;
            } else if (relPath == QLatin1String("events.csv")) {
                sawEvents = true;
            } else if (relPath == QLatin1String("report.html")) {
                sawReport = true;
                const QString html = QString::fromUtf8(payload);
                QVERIFY(html.contains(QStringLiteral("SN-4D-001")));
                QVERIFY(!html.contains(QStringLiteral("http://"), Qt::CaseInsensitive));
                QVERIFY(!html.contains(QStringLiteral("https://"), Qt::CaseInsensitive));
            } else if (relPath.startsWith(QLatin1String("keyframes/")) && relPath.endsWith(QLatin1String(".jpg"))) {
                ++rawJpgCount;
                QVERIFY(!QImage::fromData(payload, "JPG").isNull());
            } else if (relPath.startsWith(QLatin1String("keyframes/")) &&
                       relPath.endsWith(QLatin1String("_annotated.png"))) {
                ++annotatedPngCount;
                QVERIFY(!QImage::fromData(payload, "PNG").isNull());
            }
        }
        QVERIFY(sawWaveforms && sawEvents && sawReport);
        QCOMPARE(rawJpgCount, 3);
        QCOMPARE(annotatedPngCount, 3);

        // 4. Verify HistoryStore::deleteFaultRecord cleans up fault_keyframes rows too.
        QVERIFY2(HistoryStore::deleteFaultRecord(dbPath, faultId, &err), qPrintable(err));
        QVERIFY(HistoryStore::queryFaultKeyframes(dbPath, faultId, &err).isEmpty());
        QVERIFY2(err.isEmpty(), qPrintable(err));
        {
            const QString checkConn = QStringLiteral("tst_v016_kf_cleanup_check");
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), checkConn);
                db.setDatabaseName(dbPath);
                QVERIFY(db.open());
                QSqlQuery q(db);
                QVERIFY(q.exec(QStringLiteral("SELECT COUNT(*) FROM fault_keyframes")));
                QVERIFY(q.next());
                QCOMPARE(q.value(0).toInt(), 0);
                db.close();
            }
            QSqlDatabase::removeDatabase(checkConn);
        }

        recorder.stop();
        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void v016LineEditExplicitRequiredRoleManualInput()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        RuntimePolicy policy;
        policy.accessControl.enabled = true;
        policy.accessControl.defaultRole = AccessRole::Operator;
        policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("4321"), 10000));

        Project project;
        project.appName = QStringLiteral("LineEditExplicitRoleTest");
        project.runtimePolicy = policy.toJson();
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("engInput")},
                        {QStringLiteral("type"), QStringLiteral("LineEdit")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 10},
                                                                 {QStringLiteral("w"), 200},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("inputOnly"), true},
                                     {QStringLiteral("text"), QStringLiteral("SAFE")},
                                     {QStringLiteral("requiredRole"), QStringLiteral("engineer")}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("opSendBtn")},
                        {QStringLiteral("type"), QStringLiteral("PushButton")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 60},
                                                                 {QStringLiteral("w"), 140},
                                                                 {QStringLiteral("h"), 36}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("text"), QStringLiteral("Send")},
                                     {QStringLiteral("commandMode"), QStringLiteral("文本")}, // i18n: ignore
                                     {QStringLiteral("commandTemplate"), QStringLiteral("SET {v}")},
                                     {QStringLiteral("commandNewline"), QStringLiteral("无")}, // i18n: ignore
                                     {QStringLiteral("commandTargetId"), QStringLiteral("link1")},
                                     {QStringLiteral("commandInputs"),
                                      QJsonArray{QJsonObject{{QStringLiteral("inputId"), QStringLiteral("engInput")},
                                                             {QStringLiteral("variable"), QStringLiteral("v")}}}}}}}};

        RuntimeSurface surface;
        surface.build(project, true);
        surface.show();
        QCoreApplication::processEvents();

        RuntimeContext *ctx = surface.context();
        QVERIFY(ctx && ctx->accessController() && ctx->auditStore());
        ctx->auditStore()->configureProject(project.appName, QStringLiteral("lineedit-rbac-key"),
                                            dir.filePath(QStringLiteral("lineedit_rbac.sqlite")));
        ctx->accessController()->setPromptHandlerForTest(
            [](AccessRole, const QString &) -> std::optional<QPair<AccessRole, QString>> { return std::nullopt; });

        FakeLink link;
        link.setConnected(true);
        ctx->hub()->addLink(&link, QStringLiteral("link1"));

        auto *lineWidget = dynamic_cast<LineEditWidget *>(ctx->registeredWidget(QStringLiteral("engInput")));
        auto *btnWidget = dynamic_cast<PushButtonWidget *>(ctx->registeredWidget(QStringLiteral("opSendBtn")));
        QVERIFY(lineWidget && btnWidget);
        auto *edit = lineWidget->findChild<QLineEdit *>();
        auto *btn = btnWidget->findChild<QPushButton *>();
        QVERIFY(edit && btn);
        QCOMPARE(edit->text(), QStringLiteral("SAFE"));
        QCOMPARE(lineWidget->inputValue(), std::optional<QVariant>(QStringLiteral("SAFE")));

        // 1. As Operator, typing unauthorized text into the engineer-gated unbound LineEdit must NOT leak via inputValue()
        //    to an Operator PushButton.
        edit->setText(QStringLiteral("UNAUTH"));
        edit->setModified(true);
        QCoreApplication::processEvents();

        QCOMPARE(lineWidget->inputValue(), std::optional<QVariant>(QStringLiteral("SAFE")));
        btn->click();
        QCoreApplication::processEvents();
        QCOMPARE(link.sent.size(), 1);
        QCOMPARE(link.sent.last(), QByteArray("SET SAFE"));

        // 2. returnPressed and editingFinished as Operator must revert unauthorized edits back to committed text.
        emit edit->returnPressed();
        QCoreApplication::processEvents();
        QCOMPARE(edit->text(), QStringLiteral("SAFE"));

        edit->setText(QStringLiteral("UNAUTH2"));
        edit->setModified(true);
        emit edit->editingFinished();
        QCoreApplication::processEvents();
        QCOMPARE(edit->text(), QStringLiteral("SAFE"));

        // 3. After authenticating as Engineer, edits commit and flow to the button.
        QString loginErr;
        QVERIFY2(ctx->accessController()->login(AccessRole::Engineer, QStringLiteral("4321"), &loginErr),
                 qPrintable(loginErr));
        edit->setText(QStringLiteral("APPROVED"));
        edit->setModified(true);
        emit edit->editingFinished();
        QCoreApplication::processEvents();
        QCOMPARE(edit->text(), QStringLiteral("APPROVED"));
        QCOMPARE(lineWidget->inputValue(), std::optional<QVariant>(QStringLiteral("APPROVED")));

        btn->click();
        QCoreApplication::processEvents();
        QCOMPARE(link.sent.size(), 2);
        QCOMPARE(link.sent.last(), QByteArray("SET APPROVED"));

        ctx->hub()->removeLink(&link);
        surface.clear();
        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void v016VisionViewPointQualityAndStaleSafety()
    {
        Project project;
        project.appName = QStringLiteral("VisionPointQualitySafetyTest");
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("VerdictPt")},
                                    {QStringLiteral("kind"), QStringLiteral("测点")}, // i18n: ignore
                                    {QStringLiteral("staleAfterMs"), 1500}},
                        QJsonObject{{QStringLiteral("name"), QStringLiteral("SnPt")},
                                    {QStringLiteral("kind"), QStringLiteral("测点")}, // i18n: ignore
                                    {QStringLiteral("staleAfterMs"), 1500}},
                        QJsonObject{{QStringLiteral("name"), QStringLiteral("ScorePt")},
                                    {QStringLiteral("kind"), QStringLiteral("测点")}, // i18n: ignore
                                    {QStringLiteral("staleAfterMs"), 1500}},
                        QJsonObject{{QStringLiteral("name"), QStringLiteral("RoiXPt")},
                                    {QStringLiteral("kind"), QStringLiteral("测点")}, // i18n: ignore
                                    {QStringLiteral("staleAfterMs"), 1500}},
                        QJsonObject{{QStringLiteral("name"), QStringLiteral("DirectVerdictPt")},
                                    {QStringLiteral("kind"), QStringLiteral("测点")}, // i18n: ignore
                                    {QStringLiteral("staleAfterMs"), 1500}}}}};
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("cam1")},
                        {QStringLiteral("type"), QStringLiteral("VisionView")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                                 {QStringLiteral("y"), 10},
                                                                 {QStringLiteral("w"), 420},
                                                                 {QStringLiteral("h"), 280}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("title"), QStringLiteral("AOI Quality Cam")},
                                     {QStringLiteral("verdict"), QStringLiteral("OK")},
                                     {QStringLiteral("roiX"), 0.22},
                                     {QStringLiteral("sourceMode"), QStringLiteral("本地图像/测试源")},
                                     {QStringLiteral("sourceUrl"), QStringLiteral("sim://inspection")},
                                     {QStringLiteral("resultPoint"), QStringLiteral("VerdictPt")},
                                     {QStringLiteral("snPoint"), QStringLiteral("SnPt")},
                                     {QStringLiteral("scorePoint"), QStringLiteral("ScorePt")},
                                     {QStringLiteral("roiXPoint"), QStringLiteral("RoiXPt")}}}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("camDirect")},
                        {QStringLiteral("type"), QStringLiteral("VisionView")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 440},
                                                                 {QStringLiteral("y"), 10},
                                                                 {QStringLiteral("w"), 300},
                                                                 {QStringLiteral("h"), 220}}},
                        {QStringLiteral("properties"),
                         QJsonObject{{QStringLiteral("title"), QStringLiteral("Direct Bound Cam")},
                                     {QStringLiteral("verdict"), QStringLiteral("OK")},
                                     {QStringLiteral("snPoint"), QStringLiteral("SnPt")},
                                     {QStringLiteral("sourceMode"), QStringLiteral("本地图像/测试源")},
                                     {QStringLiteral("sourceUrl"), QStringLiteral("sim://inspection")}}},
                        {QStringLiteral("binding"),
                         QJsonObject{{QStringLiteral("parseMode"), ParseMode::DataPoint},
                                     {QStringLiteral("key"), QStringLiteral("DirectVerdictPt")}}}}};

        RuntimeSurface surface;
        surface.build(project, true);
        surface.show();
        QCoreApplication::processEvents();

        auto *vision = dynamic_cast<VisionViewWidget *>(surface.context()->registeredWidget(QStringLiteral("cam1")));
        auto *directCam =
            dynamic_cast<VisionViewWidget *>(surface.context()->registeredWidget(QStringLiteral("camDirect")));
        auto *pd = surface.context()->projectData();
        QVERIFY(vision && directCam && pd);

        // 1. Immediately after build (while points are Waiting), BOTH resultPoint and direct-bound VisionView
        //    must report WAIT and NEVER fall back to static "OK".
        QCOMPARE(vision->currentVerdict(), VisionViewWidget::Verdict::Wait);
        QCOMPARE(vision->buildOverlayJson().value(QStringLiteral("verdict")).toString(), QStringLiteral("WAIT"));
        QVERIFY(vision->currentSn().isEmpty());
        QVERIFY(!vision->currentScore().has_value());
        QVERIFY(qAbs(vision->currentNormalizedRoi().x() - 0.22) < 1e-4);

        QCOMPARE(directCam->currentVerdict(), VisionViewWidget::Verdict::Wait);
        QCOMPARE(directCam->buildOverlayJson().value(QStringLiteral("verdict")).toString(), QStringLiteral("WAIT"));

        // 2. Feed DataQuality::Current samples -> OK verdict, live SN/score, dynamic ROI X.
        const DataSource src{QStringLiteral("plc"), 1, {}, {}};
        const QDateTime now = QDateTime::currentDateTimeUtc();
        pd->setSample(QStringLiteral("VerdictPt"), QStringLiteral("OK"), src, DataQuality::Current, now);
        pd->setSample(QStringLiteral("SnPt"), QStringLiteral("SN-FRESH-01"), src, DataQuality::Current, now);
        pd->setSample(QStringLiteral("ScorePt"), 0.965, src, DataQuality::Current, now);
        pd->setSample(QStringLiteral("RoiXPt"), 0.41, src, DataQuality::Current, now);
        pd->setSample(QStringLiteral("DirectVerdictPt"), QStringLiteral("OK"), src, DataQuality::Current, now);
        pd->evaluate();
        QCoreApplication::processEvents();

        QCOMPARE(vision->currentVerdict(), VisionViewWidget::Verdict::Ok);
        QCOMPARE(vision->buildOverlayJson().value(QStringLiteral("verdict")).toString(), QStringLiteral("OK"));
        QCOMPARE(vision->currentSn(), QStringLiteral("SN-FRESH-01"));
        QVERIFY(vision->currentScore().has_value() && qAbs(*vision->currentScore() - 0.965) < 1e-4);
        QVERIFY(qAbs(vision->currentNormalizedRoi().x() - 0.41) < 1e-4);
        QCOMPARE(directCam->currentVerdict(), VisionViewWidget::Verdict::Ok);

        // 3. Deterministically expire point samples (backdated past staleAfterMs=1500ms) -> next 100ms expiry tick
        //    transitions them to DataQuality::Old: resets OK -> WAIT, clears SN/score, reverts ROI X.
        const QDateTime expiredTs = QDateTime::currentDateTimeUtc().addMSecs(-2000);
        pd->setSample(QStringLiteral("VerdictPt"), QStringLiteral("OK"), src, DataQuality::Current, expiredTs);
        pd->setSample(QStringLiteral("SnPt"), QStringLiteral("SN-FRESH-01"), src, DataQuality::Current, expiredTs);
        pd->setSample(QStringLiteral("ScorePt"), 0.965, src, DataQuality::Current, expiredTs);
        pd->setSample(QStringLiteral("RoiXPt"), 0.41, src, DataQuality::Current, expiredTs);
        pd->evaluate();

        QTRY_COMPARE_WITH_TIMEOUT(pd->sample(QStringLiteral("VerdictPt")).quality, DataQuality::Old, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(pd->sample(QStringLiteral("SnPt")).quality, DataQuality::Old, 2000);
        QCoreApplication::processEvents();

        QCOMPARE(vision->currentVerdict(), VisionViewWidget::Verdict::Wait);
        QCOMPARE(vision->buildOverlayJson().value(QStringLiteral("verdict")).toString(), QStringLiteral("WAIT"));
        QVERIFY(vision->currentSn().isEmpty());
        QVERIFY(!vision->currentScore().has_value());
        QVERIFY(qAbs(vision->currentNormalizedRoi().x() - 0.22) < 1e-4);
        auto *qualityBadge = vision->findChild<QWidget *>(QStringLiteral("bindingQualityBadge"));
        QVERIFY(qualityBadge && qualityBadge->isVisible());

        // Direct-bound cam still has a healthy Live primary binding, but its auxiliary SnPt is Old ->
        // badge must surface the auxiliary point quality warning without losing Live verdict.
        pd->setSample(QStringLiteral("DirectVerdictPt"), QStringLiteral("OK"), src, DataQuality::Current,
                      QDateTime::currentDateTimeUtc());
        pd->evaluate();
        QCoreApplication::processEvents();
        QCOMPARE(directCam->currentVerdict(), VisionViewWidget::Verdict::Ok);
        auto *directBadge = directCam->findChild<QWidget *>(QStringLiteral("bindingQualityBadge"));
        QVERIFY(directBadge && directBadge->isVisible());

        // 4. Refresh all points back to Current -> restores OK and clears both warning badges.
        const QDateTime refreshed = QDateTime::currentDateTimeUtc();
        pd->setSample(QStringLiteral("VerdictPt"), QStringLiteral("OK"), src, DataQuality::Current, refreshed);
        pd->setSample(QStringLiteral("SnPt"), QStringLiteral("SN-FRESH-02"), src, DataQuality::Current, refreshed);
        pd->setSample(QStringLiteral("ScorePt"), 0.99, src, DataQuality::Current, refreshed);
        pd->setSample(QStringLiteral("RoiXPt"), 0.35, src, DataQuality::Current, refreshed);
        pd->setSample(QStringLiteral("DirectVerdictPt"), QStringLiteral("OK"), src, DataQuality::Current, refreshed);
        pd->evaluate();
        QCoreApplication::processEvents();

        QCOMPARE(vision->currentVerdict(), VisionViewWidget::Verdict::Ok);
        QCOMPARE(vision->currentSn(), QStringLiteral("SN-FRESH-02"));
        QVERIFY(!qualityBadge->isVisible());
        QVERIFY(!directBadge->isVisible());

        // 5. Transition to DataQuality::Invalid -> resets OK -> WAIT and never stamps stale OK in overlay JSON.
        pd->setProblem(QStringLiteral("VerdictPt"), DataQuality::Invalid, QStringLiteral("sensor fault"));
        pd->evaluate();
        QCoreApplication::processEvents();

        QCOMPARE(vision->currentVerdict(), VisionViewWidget::Verdict::Wait);
        QCOMPARE(vision->buildOverlayJson().value(QStringLiteral("verdict")).toString(), QStringLiteral("WAIT"));
        QVERIFY(qualityBadge->isVisible());

        // 6. Direct widget binding expiring to Old/Stale must reset verdict from OK -> WAIT (never static OK).
        pd->setSample(QStringLiteral("DirectVerdictPt"), QStringLiteral("OK"), src, DataQuality::Current,
                      QDateTime::currentDateTimeUtc().addMSecs(-2000));
        pd->evaluate();
        QTRY_COMPARE_WITH_TIMEOUT(pd->sample(QStringLiteral("DirectVerdictPt")).quality, DataQuality::Old, 2000);
        QCoreApplication::processEvents();
        QCOMPARE(directCam->currentVerdict(), VisionViewWidget::Verdict::Wait);
        QCOMPARE(directCam->buildOverlayJson().value(QStringLiteral("verdict")).toString(), QStringLiteral("WAIT"));

        surface.clear();
    }

    void v016FaultEvidenceRejectsCorruptKeyframeAndErrorSlate()
    {
        const QStringList initialConnections = QSqlDatabase::connectionNames();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const auto makeJpeg = [](const QColor &color) -> QByteArray {
            QImage img(48, 32, QImage::Format_RGB32);
            img.fill(color);
            QByteArray bytes;
            QBuffer buf(&bytes);
            buf.open(QIODevice::WriteOnly);
            QImageWriter writer(&buf, "jpg");
            writer.setQuality(85);
            writer.write(img);
            return bytes;
        };

        const QJsonObject logic{
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Temp")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 60.0}}}}};

        ProjectData data;
        CommHub hub;
        data.configure(logic);

        FaultRecorder recorder(&data, &hub);
        recorder.configureProject(logic, QStringLiteral("CorruptKeyframeTest"), QStringLiteral("corrupt-kf-key"));
        FaultRecorder::Config cfg;
        cfg.captureVision = true;
        cfg.preTriggerSec = 3;
        cfg.postTriggerSec = 2;
        cfg.sampleIntervalMs = 200;
        cfg.outputDir = dir.filePath(QStringLiteral("fault_corrupt_db"));
        recorder.setConfig(cfg);

        const qint64 t0 = 1700000200000LL;
        qint64 fakeNow = t0;
        recorder.setClock([&fakeNow]() { return fakeNow; });

        QString err;
        QVERIFY2(recorder.setArmed(true, &err), qPrintable(err));
        recorder.sampleNow();
        recorder.pushVisionFrame(QStringLiteral("camCorrupt"), QStringLiteral("AOI Corrupt Cam"), t0,
                                 makeJpeg(QColor(220, 40, 40)), 48, 32,
                                 QStringLiteral("{\"verdict\":\"NG\",\"sn\":\"SN-CORRUPT-1\"}"));
        QVERIFY2(recorder.triggerManual(QStringLiteral("Corrupt Frame Test"), &err), qPrintable(err));
        fakeNow = t0 + 2100;
        QVERIFY2(recorder.finalizeActiveCapture(&err), qPrintable(err));
        recorder.flush();
        QCoreApplication::processEvents();

        const QString dbPath = recorder.effectiveSqlitePath();
        const auto records = HistoryStore::listFaultRecords(dbPath, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(records.size(), 1);
        const qint64 faultId = records.first().id;

        // Corrupt stored fault_keyframes.jpeg_blob directly in SQLite.
        {
            const QString connName = QStringLiteral("tst_v016_corrupt_kf_blob");
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
                db.setDatabaseName(dbPath);
                QVERIFY(db.open());
                QSqlQuery q(db);
                q.prepare(QStringLiteral("UPDATE fault_keyframes SET jpeg_blob = ? WHERE fault_id = ?"));
                q.addBindValue(QByteArray::fromHex("deadbeef0011223344556677"));
                q.addBindValue(faultId);
                QVERIFY2(q.exec(), qPrintable(q.lastError().text()));
                QVERIFY(q.numRowsAffected() >= 1);
                db.close();
            }
            QSqlDatabase::removeDatabase(connName);
        }

        // 1. exportFaultEvidenceBundle must fail cleanly and leave target dir + staging dirs completely clean.
        const QString bundleDir = dir.filePath(QStringLiteral("corrupt_bundle"));
        QString exportErr;
        QVERIFY(!HistoryStore::exportFaultEvidenceBundle(dbPath, faultId, bundleDir, &exportErr));
        QVERIFY2(!exportErr.isEmpty(), "Expected error message when keyframe is undecodable");
        QVERIFY2(exportErr.contains(QStringLiteral("camCorrupt")), qPrintable(exportErr));
        QVERIFY2(!QFileInfo::exists(bundleDir), "Target bundle directory must remain clean on corrupt keyframe abort");
        const QStringList leftoverStageDirs =
            QDir(dir.path()).entryList({QStringLiteral(".tmp_fhmi_bundle_*")},
                                       QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
        QVERIFY2(leftoverStageDirs.isEmpty(), qPrintable(leftoverStageDirs.join(QStringLiteral(", "))));

        // 1b. Truncated/0-byte keyframe blob (causing queryFaultKeyframes count mismatch with rec->keyframeCount) must also fail.
        {
            const QString connName = QStringLiteral("tst_v016_zero_kf_blob");
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
                db.setDatabaseName(dbPath);
                QVERIFY(db.open());
                QSqlQuery q(db);
                q.prepare(QStringLiteral("UPDATE fault_keyframes SET jpeg_blob = X'' WHERE fault_id = ?"));
                q.addBindValue(faultId);
                QVERIFY2(q.exec(), qPrintable(q.lastError().text()));
                db.close();
            }
            QSqlDatabase::removeDatabase(connName);
        }
        QString countErr;
        QVERIFY(!HistoryStore::exportFaultEvidenceBundle(dbPath, faultId, bundleDir, &countErr));
        QVERIFY2(!countErr.isEmpty(), "Expected error when keyframe count does not match fault record");
        QVERIFY2(!QFileInfo::exists(bundleDir), "Target bundle directory must remain clean on truncated keyframes");
        QVERIFY(QDir(dir.path())
                    .entryList({QStringLiteral(".tmp_fhmi_bundle_*")}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)
                    .isEmpty());

        // 2. renderAnnotatedImage(QImage(), overlay) must render a 640x400 dark forensic error slate, NOT a synthetic PCB scene,
        //    and top-left HUD status dot must be red (error/disconnected), not green.
        const QJsonObject overlay{
            {QStringLiteral("title"), QStringLiteral("AOI Corrupt Cam")},
            {QStringLiteral("verdict"), QStringLiteral("NG")},
            {QStringLiteral("sn"), QStringLiteral("SN-CORRUPT-1")},
            {QStringLiteral("timestampMs"), t0},
            {QStringLiteral("connected"), true},
            {QStringLiteral("showHud"), true},
            {QStringLiteral("showCrosshair"), true},
            {QStringLiteral("roiEnabled"), true},
        };
        const QImage errorSlate = VisionViewWidget::renderAnnotatedImage(QImage(), overlay);
        QVERIFY(!errorSlate.isNull());
        QCOMPARE(errorSlate.size(), QSize(640, 400));
        // Background outside the HUD and dashed border must be #181A1F (dark forensic slate).
        QCOMPARE(errorSlate.pixelColor(4, 4), QColor(0x18, 0x1A, 0x1F));
        // Top-left HUD status dot center is at (10 + 11, 10 + 12) = (21, 22) and must be red (error), not green.
        const QColor hudDot = errorSlate.pixelColor(21, 22);
        QVERIFY2(hudDot.red() > hudDot.green() + 100,
                 qPrintable(QStringLiteral("Expected red error HUD dot, got rgb(%1,%2,%3)")
                                .arg(hudDot.red())
                                .arg(hudDot.green())
                                .arg(hudDot.blue())));
        const QImage synthetic = VisionStreamClient::renderSyntheticInspectionFrame(0, t0, true)
                                     .convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QVERIFY(errorSlate != synthetic);

        recorder.stop();
        QCOMPARE(QSqlDatabase::connectionNames(), initialConnections);
    }

    void v016VisionStreamWebSocketFrameAndDataAliases()
    {
        const auto makeTinyJpeg = [](const QColor &color) -> QByteArray {
            QImage img(24, 16, QImage::Format_RGB32);
            img.fill(color);
            QByteArray bytes;
            QBuffer buf(&bytes);
            buf.open(QIODevice::WriteOnly);
            QImageWriter writer(&buf, "jpg");
            writer.setQuality(90);
            writer.write(img);
            return bytes;
        };

        const QByteArray redJpeg = makeTinyJpeg(QColor(220, 30, 30));
        const QByteArray greenJpeg = makeTinyJpeg(QColor(30, 210, 60));
        QVERIFY(!redJpeg.isEmpty() && !greenJpeg.isEmpty());

        const auto buildServerWsFrame = [](quint8 opcode, const QByteArray &payload) -> QByteArray {
            QByteArray frame;
            frame.append(char(0x80 | (opcode & 0x0F)));
            const quint64 len = quint64(payload.size());
            if (len <= 125) {
                frame.append(char(len));
            } else if (len <= 65535) {
                frame.append(char(126));
                frame.append(char((len >> 8) & 0xFF));
                frame.append(char(len & 0xFF));
            } else {
                frame.append(char(127));
                for (int shift = 56; shift >= 0; shift -= 8) {
                    frame.append(char((len >> shift) & 0xFF));
                }
            }
            frame.append(payload);
            return frame;
        };

        const auto wsHandshakeResponse = [](const QByteArray &req) -> QByteArray {
            QByteArray clientKey;
            for (const QByteArray &line : req.split('\n')) {
                const QByteArray trimmed = line.trimmed();
                const int colon = trimmed.indexOf(':');
                if (colon > 0 && trimmed.left(colon).trimmed().toLower() == "sec-websocket-key") {
                    clientKey = trimmed.mid(colon + 1).trimmed();
                    break;
                }
            }
            const QByteArray accept =
                QCryptographicHash::hash(clientKey + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11",
                                         QCryptographicHash::Sha1)
                    .toBase64();
            return "HTTP/1.1 101 Switching Protocols\r\n"
                   "Upgrade: websocket\r\n"
                   "Connection: Upgrade\r\n"
                   "Sec-WebSocket-Accept: " +
                   accept + "\r\n\r\n";
        };

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        connect(&server, &QTcpServer::newConnection, &server,
                [&server, &redJpeg, &greenJpeg, &buildServerWsFrame, &wsHandshakeResponse]() {
                    while (QTcpSocket *sock = server.nextPendingConnection()) {
                        connect(sock, &QTcpSocket::readyRead, sock,
                                [sock, redJpeg, greenJpeg, buildServerWsFrame, wsHandshakeResponse]() {
                                    if (sock->property("upgraded").toBool()) {
                                        sock->readAll();
                                        return;
                                    }
                                    QByteArray req = sock->property("reqBuf").toByteArray();
                                    req.append(sock->readAll());
                                    sock->setProperty("reqBuf", req);
                                    if (!req.contains("\r\n\r\n")) {
                                        return;
                                    }
                                    sock->setProperty("upgraded", true);
                                    sock->write(wsHandshakeResponse(req));
                                    // Frame 1: documented "frame" JSON alias (raw base64)
                                    const QByteArray frameAliasPayload =
                                        QByteArray("{\"frame\":\"") + redJpeg.toBase64() + "\"}";
                                    sock->write(buildServerWsFrame(0x1, frameAliasPayload));
                                    // Frame 2: documented "data" JSON alias (data-URI base64)
                                    const QByteArray dataAliasPayload =
                                        QByteArray("{\"data\":\"data:image/jpeg;base64,") + greenJpeg.toBase64() +
                                        "\"}";
                                    sock->write(buildServerWsFrame(0x1, dataAliasPayload));
                                    sock->flush();
                                });
                        connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
                    }
                });

        VisionStreamClient client;
        QList<QImage> frames;
        connect(&client, &VisionStreamClient::frameReady, &client,
                [&frames](const QImage &img, qint64) { frames.append(img); });
        VisionStreamClient::Config cfg;
        cfg.sourceMode = QStringLiteral("WebSocket 帧流");
        cfg.sourceUrl = QStringLiteral("ws://127.0.0.1:%1/aliases").arg(server.serverPort());
        client.configure(cfg);
        client.start();

        QTRY_VERIFY_WITH_TIMEOUT(frames.size() >= 2, 3000);
        QCOMPARE(frames.at(0).size(), QSize(24, 16));
        QCOMPARE(frames.at(1).size(), QSize(24, 16));
        const QColor c0 = frames.at(0).pixelColor(12, 8);
        const QColor c1 = frames.at(1).pixelColor(12, 8);
        QVERIFY(c0.red() > c0.green() + 80);
        QVERIFY(c1.green() > c1.red() + 80);
        client.stop();
    }
};

QTEST_MAIN(TestRuntime)
#include "tst_runtime.moc"
