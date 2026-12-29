#pragma once

#include "core/tcp_targets.h"
#include "runtime/hmi_widget.h"
#include "runtime/modbus_poller.h"
#include "runtime/ui_helpers.h"

#include <QtCore/QMap>

class QGridLayout;
class QTimer;

namespace FluentQt {
class CaptionLabel;
class CheckBox;
class ComboBox;
class LineEdit;
class PasswordLineEdit;
class PrimaryPushButton;
class SpinBox;
class StrongBodyLabel;
class ToolButton;
} // namespace FluentQt

namespace fhmi {

class AppDialog;
class Link;
class ModbusSlave;
class MqttLink;
class SerialLink;
class TcpClientLink;
class TcpServerLink;
class UdpLink;

// Common frame of the cards that own a link: title, a status line, the parser choice
// and one button that reads 连接, 断开 or 取消. While attached, the card owns its link and
// registers it with the hub; the link closes when the card detaches.
//
// The card also hands the project's Modbus poller its modbusPeriod, modbusTimeout and modbusSlave
// (ModbusPoller::setLinkCard()). While its link is connected, parses Modbus and can send, the status line
// reads <connection> · <poller status>, with the poller's blocks as its tooltip.
//
// A serial, TCP or UDP card whose modbusRole is 从站 keeps a Modbus slave (ModbusSlave) for as long as it is attached;
// each link it connects answers through it while the link's parser is modbus or modbus_tcp, and the status line
// then reads <connection> · 从站 S · 应答 N in place of the poller's.
class LinkCardBase : public HmiWidget
{
  public:
    LinkCardBase(const WidgetMeta &meta, QWidget *parent);
    ~LinkCardBase() override;
    bool fitsContentHeight() const override { return true; }

  protected:
    void paintEvent(QPaintEvent *event) override;
    // Subclasses call these last in theirs, once their link exists.
    void onAttached() override;
    void onDetached() override;

    // The link the card owns now; a TCP card has none while it is not connected.
    virtual Link *currentLink() const = 0;
    virtual void attemptAutoConnect() {}
    virtual void attemptReconnect() { attemptAutoConnect(); }
    virtual void onConfigLockChanged() {}
    virtual void onReconnectStateChanged() {}

    bool isConfigLocked() const;
    bool shouldPersistLocalEndpoints() const;
    QString endpointDeploymentKey() const;
    QJsonObject loadLocalEndpointOverride() const;
    void saveLocalEndpointOverride(const QJsonObject &overrideObj) const;
    static QJsonObject diffEndpointOverrides(const QJsonObject &current, const QJsonObject &defaults);
    QString defaultParserChoice() const;
    void syncAutoConnectProperties();
    void scheduleAutoConnect();
    void scheduleReconnect();
    void cancelReconnect();
    bool isReconnectPending() const;
    // The parser a connecting link uses: the card's own choice, or the project's.
    bool configureParser(Link *link, QString *problem = nullptr);
    void resetParserSelection();
    // The button and the status line: `status` describes the connection; `toolTip` shows it whole when it is
    // longer than the line (a CAN card's reason for refusing to connect).
    void setConnectedUi(bool connected, const QString &status, const QString &toolTip = QString());
    // Tells the poller the card's link and settings again: after apply() and whenever the link changes.
    void updatePolling();
    ModbusPoller::Settings pollingSettings(const QString &mapFile) const;
    // A labelled row; `small` labels it in the caption size, as a row of several fields is.
    void addField(const QString &label, QWidget *field, bool small = false);
    // Empties the field grid; the fields themselves stay owned by the card.
    void clearFields();
    // Puts the button at the right end of the last field row, its field still stretching, then
    // keeps the card from getting shorter than its rows.
    void finishFields();
    // The button at `column` of a single-row strip, then the same minimum height.
    void finishStrip(int column);
    // One flyout for a repeated driver error while its previous notification is still visible.
    void notifyError(const QString &title, const QString &message, int durationMs = 4000);

    FluentQt::StrongBodyLabel *m_title = nullptr;
    FluentQt::CaptionLabel *m_status = nullptr;
    FluentQt::CaptionLabel *m_stripStatus = nullptr; // the same status in a single-row strip (serial 单行)
    FluentQt::ComboBox *m_parser = nullptr;
    FluentQt::PrimaryPushButton *m_connect = nullptr;
    QGridLayout *m_grid = nullptr;
    QList<QWidget *> m_fieldLabels;
    bool m_attached = false;
    bool m_autoConnect = false;
    bool m_autoReconnect = false;
    int m_reconnectIntervalMs = 2000;
    bool m_manualDisconnect = false;
    bool m_applyingOverride = false;
    QTimer *m_reconnectTimer = nullptr;

  private:
    // The connection text, followed by the poller's status while the link is connected and parses Modbus.
    void showStatus();
    void onReconnectTimeout();

    ModbusSlave *m_slave = nullptr; // modbusRole 从站 only
    QWidget *m_lastField = nullptr;
    int m_lastRow = -1;
    bool m_connected = false;
    QString m_connection; // what the status line says about the connection
    QString m_connectionTip;
    ConnectionErrorNotice m_errorNotice;
};

class SerialConfigCardWidget : public LinkCardBase
{
  public:
    SerialConfigCardWidget(const WidgetMeta &meta, QWidget *parent);
    ~SerialConfigCardWidget() override;

  protected:
    void apply() override;
    void onAttached() override;
    void onDetached() override;
    Link *currentLink() const override;
    void attemptAutoConnect() override;
    void attemptReconnect() override;
    void onConfigLockChanged() override;
    void onReconnectStateChanged() override;

  private:
    void loadEndpointOverride();
    void saveEndpointOverride();
    void openConnection(bool automatic);
    void refreshPorts();
    void refreshConnection();
    void toggleConnection();
    // The settings can be changed only while the port is closed.
    void setFieldsEnabled(bool enabled);

    QWidget *m_portRow = nullptr;
    QWidget *m_paramsRow = nullptr; // data bits, parity and stop bits on one row
    FluentQt::ComboBox *m_port = nullptr;
    FluentQt::ToolButton *m_refresh = nullptr;
    FluentQt::EditableComboBox *m_baud = nullptr;
    FluentQt::ComboBox *m_dataBits = nullptr;
    FluentQt::ComboBox *m_parity = nullptr;
    FluentQt::ComboBox *m_stopBits = nullptr;
    FluentQt::ComboBox *m_flow = nullptr;
    SerialLink *m_link = nullptr;
    QString m_preferredPort;
};

class TcpConfigCardWidget : public LinkCardBase
{
    Q_OBJECT

  public:
    enum class State { Disconnected, Connecting, Connected, Failed };

    TcpConfigCardWidget(const WidgetMeta &meta, QWidget *parent);
    ~TcpConfigCardWidget() override;

    const QList<TcpTarget> &targets() const { return m_targets; }
    QString configuredEndpoint(int row) const { return m_configuredTargets.at(row).endpoint(); }
    State connectionState(int row) const;
    QString connectionError(int row) const { return m_sessions.at(row).error; }
    QString setTargetAddresses(const QMap<int, TcpTarget> &edits);
    void connectEndpoint(int row);
    void disconnectEndpoint(int row);

  signals:
    void connectionChanged(int row);

  protected:
    void apply() override;
    void onAttached() override;
    void onDetached() override;
    Link *currentLink() const override;
    void hideEvent(QHideEvent *event) override;
    void attemptAutoConnect() override;
    void attemptReconnect() override;
    void onConfigLockChanged() override;
    void onReconnectStateChanged() override;

  private:
    struct Session
    {
        Link *link = nullptr;
        QString error;
        bool manualDisconnect = false;
        bool desiredConnected = false;
    };

    void loadEndpointOverride();
    void saveEndpointOverride();
    bool isGroup() const { return !m_targets.isEmpty(); }
    bool isServer() const;
    void toggleConnection();
    void closeManager();
    void dropLink(int row);
    void endpointChanged();
    void finishDisconnect(int row, const QString &error, bool manual = false);
    void refreshConnectionUi(int row);
    // The settings can be changed only while there is no link (connecting, connected or listening).
    void setFieldsEnabled(bool enabled);

    FluentQt::ComboBox *m_mode = nullptr;
    FluentQt::LineEdit *m_host = nullptr;
    FluentQt::SpinBox *m_port = nullptr;
    QList<TcpTarget> m_configuredTargets;
    QList<TcpTarget> m_targets;
    QList<Session> m_sessions{Session{}};
    QPointer<AppDialog> m_manager;
    int m_singleButtonWidth = 0;
};

class MqttConfigCardWidget : public LinkCardBase
{
  public:
    MqttConfigCardWidget(const WidgetMeta &meta, QWidget *parent);
    ~MqttConfigCardWidget() override;

  protected:
    void apply() override;
    void onAttached() override;
    void onDetached() override;
    Link *currentLink() const override;
    void attemptAutoConnect() override;
    void onConfigLockChanged() override;
    void onReconnectStateChanged() override;

  private:
    void loadEndpointOverride();
    void saveEndpointOverride();
    void openConnection(bool automatic);
    void toggleConnection();
    void refreshState();
    QWidget *row(std::initializer_list<QPair<QWidget *, int>> widgets);

    FluentQt::LineEdit *m_host = nullptr;
    FluentQt::SpinBox *m_port = nullptr;
    FluentQt::LineEdit *m_clientId = nullptr;
    FluentQt::LineEdit *m_username = nullptr;
    FluentQt::PasswordLineEdit *m_password = nullptr;
    FluentQt::LineEdit *m_subscribe = nullptr;
    FluentQt::LineEdit *m_publish = nullptr;
    FluentQt::ComboBox *m_qos = nullptr;
    FluentQt::CheckBox *m_tls = nullptr;
    QWidget *m_serverRow = nullptr;
    QWidget *m_loginRow = nullptr;
    QWidget *m_qosRow = nullptr;
    MqttLink *m_link = nullptr;
};

class UdpConfigCardWidget : public LinkCardBase
{
  public:
    UdpConfigCardWidget(const WidgetMeta &meta, QWidget *parent);
    ~UdpConfigCardWidget() override;

  protected:
    void apply() override;
    void onAttached() override;
    void onDetached() override;
    Link *currentLink() const override;
    void attemptAutoConnect() override;
    void onConfigLockChanged() override;
    void onReconnectStateChanged() override;

  private:
    void loadEndpointOverride();
    void saveEndpointOverride();
    void openConnection(bool automatic);
    void toggleConnection();
    void refreshState();

    FluentQt::SpinBox *m_localPort = nullptr;
    FluentQt::LineEdit *m_host = nullptr;
    FluentQt::SpinBox *m_port = nullptr;
    QWidget *m_remoteRow = nullptr;
    UdpLink *m_link = nullptr;
};

} // namespace fhmi
