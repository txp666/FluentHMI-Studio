#pragma once

#include "comm/link.h"
#include "core/mqtt_codec.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QSet>
#include <QtCore/QTimer>
#include <QtNetwork/QSslSocket>

#include <memory>

namespace fhmi {

struct MqttSettings
{
    QString host = QStringLiteral("127.0.0.1");
    int port = 1883;
    QString clientId; // empty: generated
    QString username;
    QString password;
    QStringList topics;   // subscribed with `qos`; + and # wildcards are the broker's business
    QString publishTopic; // where commands go
    int qos = 0;
    bool tls = false;
    quint16 keepAlive = 60;
    QString topicSession; // expands the {session} level on this run's wire topics
};

// An MQTT 3.1.1 client as a link. Every message is one complete frame: a line-mode
// payload without its record terminator is still parsed, a bare value is also reported under
// its topic name (so it can be bound by topic), HEX frames buffer per topic, and a HEX
// parser that frames on silence is flushed after each message, a burst of its own. Commands
// are published to the publish topic. After a connection that worked drops, the link keeps
// reconnecting until it is closed; a first attempt that fails is reported and given up.
class MqttLink : public Link
{
    Q_OBJECT

  public:
    explicit MqttLink(QObject *parent = nullptr);
    ~MqttLink() override;

    // Checks the settings and starts connecting; connectedChanged(true) follows once the
    // broker accepts. Returns false, with *error set, for unusable settings.
    bool connectTo(const MqttSettings &settings, QString *error = nullptr);
    void setAutoReconnectEnabled(bool enabled, int intervalMs = 1000);
    void close() override;

    QString description() const override;
    bool isConnected() const override { return m_up; }
    // Connecting, connected or waiting to reconnect.
    bool isActive() const { return m_wanted; }
    // The connection worked, dropped, and is being re-established.
    bool isReconnecting() const { return m_wanted && !m_up && m_everUp; }
    bool addressedModbusReplies() const override { return false; }
    QStringList sendEndpoints() const override;
    bool canSendTo(const QString &endpoint) const override;
    bool hasPendingWrite(const QString &) const override;
    const MqttSettings &settings() const { return m_settings; }

  protected:
    qint64 writeBytes(const QByteArray &bytes) override;
    qint64 writeTo(const QByteArray &bytes, const QString &endpoint) override;
    void annotateMessage(Message &message, const DataSource &source) const override;

  private:
    void dropParsers();
    void openSocket();
    void sendConnect();
    void onReadyRead();
    void onSocketError(QAbstractSocket::SocketError error);
    void onSocketDisconnected();
    void handlePacket(const Mqtt::Packet &packet);
    void handleMessage(const Mqtt::PublishMessage &message);
    void connectionLost(const QString &reason);
    void giveUp(const QString &message);
    void scheduleReconnect();
    void checkOutboundAcks();
    bool sendPacket(const QByteArray &packet);
    quint16 nextPacketId();

    struct OutboundPacket
    {
        Mqtt::PacketType awaiting = Mqtt::PubAck;
        QByteArray wire;
        qint64 sentAtMs = 0;
        int retries = 0;
    };

    QSslSocket m_socket;
    Mqtt::StreamDecoder m_decoder;
    MqttSettings m_settings;
    bool m_wanted = false; // the user asked for a connection
    bool m_up = false;     // the broker accepted CONNECT
    bool m_everUp = false; // reached the broker since connectTo()
    quint16 m_lastPacketId = 0;
    QHash<quint16, QStringList> m_pendingSubscriptions;
    QSet<quint16> m_inboundQos2;           // delivered, waiting for PUBREL
    QHash<quint16, OutboundPacket> m_outbound; // response awaited for each QoS 1/2 publish
    QHash<QString, std::shared_ptr<Parser>> m_parsers;
    QTimer m_handshakeTimer;
    QTimer m_ackTimer;
    QTimer m_pingTimer;
    QTimer m_reconnectTimer;
    QElapsedTimer m_clock;
    QElapsedTimer m_sinceReceived;
    bool m_autoReconnect = true;
    int m_baseReconnectDelayMs = 1000;
    int m_reconnectDelayMs = 1000;
};

} // namespace fhmi
