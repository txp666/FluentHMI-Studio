#pragma once

#include "comm/point_session_client.h"
#include "core/mc_protocol.h"

#include <QtCore/QElapsedTimer>

#include <memory>

namespace fhmi {

class McClient final : public IPointSession
{
    Q_OBJECT

  public:
    explicit McClient(QObject *parent = nullptr);
    ~McClient() override;

    QString protocolId() const override { return QStringLiteral("mc"); }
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

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace fhmi
