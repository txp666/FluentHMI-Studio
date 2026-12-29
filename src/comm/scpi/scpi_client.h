#pragma once

#include "comm/point_session_client.h"
#include "core/scpi.h"

#include <memory>

namespace fhmi {

class ScpiClient final : public IPointSession
{
    Q_OBJECT

  public:
    explicit ScpiClient(QObject *parent = nullptr);
    ~ScpiClient() override;

    QString protocolId() const override { return QStringLiteral("scpi"); }
    void configure(const QString &id, const QJsonObject &properties) override;
    void open(const QString &id) override;
    void close(const QString &id) override;
    void remove(const QString &id) override;
    void clear() override;
    bool connected(const QString &id) const override;
    quint64 sendSession(const QString &id) const override;
    bool hasPendingWrites(const QString &id, quint64 session) const override;
    void setNeeds(const QList<PointNeed> &needs) override;
    bool write(const PointWriteCommand &command, QString *error = nullptr) override;
    void setIsolatedMode(bool isolated) override;

    QString identity(const QString &id) const;

  signals:
    void identityChanged(const QString &id, const QString &identity);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace fhmi
