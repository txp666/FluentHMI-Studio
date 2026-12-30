#pragma once

#include "core/point_session.h"

#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QString>

namespace fhmi {

class IPointSession : public QObject
{
    Q_OBJECT

  public:
    explicit IPointSession(QObject *parent = nullptr) : QObject(parent) {}
    ~IPointSession() override = default;

    virtual QString protocolId() const = 0;
    virtual void configure(const QString &id, const QJsonObject &properties) = 0;
    virtual void open(const QString &id) = 0;
    virtual void close(const QString &id) = 0;
    virtual void remove(const QString &id) = 0;
    virtual void clear() = 0;
    virtual bool connected(const QString &id) const = 0;
    virtual quint64 sendSession(const QString &id) const = 0;
    virtual bool hasPendingWrites(const QString &id, quint64 session) const = 0;
    virtual void setNeeds(const QList<PointNeed> &needs) = 0;
    virtual bool write(const PointWriteCommand &command, QString *error = nullptr) = 0;
    virtual void setIsolatedMode(bool isolated) { Q_UNUSED(isolated); }

  signals:
    void samplesReceived(const QList<fhmi::PointSample> &samples);
    void statusChanged(const QString &id, bool connected, const QString &status);
    void errorOccurred(const QString &id, const QString &message);
    void logMessage(const QString &message);
    void writeFinished(const QString &id, quint64 sendSession, bool success, const QString &error);
    void readSampled(const fhmi::PointReadTelemetry &sample);
};

} // namespace fhmi
