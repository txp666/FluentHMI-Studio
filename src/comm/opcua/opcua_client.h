#pragma once

#include "core/opcua.h"

#include <QtCore/QByteArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QMetaType>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <functional>
#include <memory>

namespace fhmi {

// Structured, addressed OPC UA sessions (open62541 + Mbed TLS). Never registered as byte links in CommHub.
class OpcUaClient : public QObject
{
    Q_OBJECT

  public:
    struct ReadTelemetry
    {
        QString connectionId;
        QString nodeId;
        int configuredPeriodMs = 0;
        qint64 rttMs = 0;
        bool ok = false;
        QString error;
    };

    explicit OpcUaClient(QObject *parent = nullptr);
    ~OpcUaClient() override;

    void setPkiDirForTest(const QString &dir);
    QString pkiDir() const;

    void configure(const QString &id, const QJsonObject &properties);
    void open(const QString &id);
    void close(const QString &id);
    void remove(const QString &id);
    void clear();

    bool connected(const QString &id) const;
    quint64 sendSession(const QString &id) const;
    bool hasPendingWrites(const QString &id, quint64 session) const;
    void setNeeds(const QList<OpcUa::Need> &needs);
    bool write(const OpcUa::Command &command, QString *error = nullptr);
    bool trustServerCertificate(const QString &id, const QByteArray &derBytes, QString *error = nullptr);

    // One-shot asynchronous address-space browse on a background QThread (usable from Designer or live UI).
    // Empty parentNodeId browses ObjectsFolder (ns=0;i=85).
    static void browseEndpointAsync(const OpcUa::Config &config, const QString &parentNodeId, QObject *context,
                                    std::function<void(QList<OpcUa::BrowseNode> nodes, QString error)> callback,
                                    const QString &pkiDir = {});

  signals:
    void sampleReceived(const fhmi::OpcUa::Sample &sample);
    void subscriptionLiveness(const QString &id, const QStringList &nodeIds);
    void statusChanged(const QString &id, bool connected, const QString &status);
    void errorOccurred(const QString &id, const QString &message);
    void logMessage(const QString &message);
    void writeFinished(const QString &id, bool success, const QString &error);
    void readSampled(const fhmi::OpcUaClient::ReadTelemetry &sample);
    void untrustedCertificate(const QString &id, const QString &thumbprint, const QString &subject,
                              const QByteArray &derBytes);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace fhmi

Q_DECLARE_METATYPE(fhmi::OpcUaClient::ReadTelemetry)
