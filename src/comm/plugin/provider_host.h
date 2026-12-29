#pragma once

#include "comm/point_session_client.h"
#include "core/sidecar_plugin.h"

#include <memory>

namespace fhmi {

class ProviderHost final : public IPointSession
{
    Q_OBJECT

  public:
    static constexpr qsizetype MaxStdoutLineBytes = 1024 * 1024; // 1 MiB
    static constexpr qsizetype MaxStderrRingBytes = 4096;        // 4 KiB
    static constexpr int CircuitBreakerCrashLimit = 5;
    static constexpr qint64 CircuitBreakerWindowMs = 60000;

    explicit ProviderHost(QObject *parent = nullptr);
    ~ProviderHost() override;

    static QString resolvePython3Executable(QString *error = nullptr);

    QString protocolId() const override { return QStringLiteral("plugin"); }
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

    QString runtimeState(const QString &id) const;

  signals:
    void runtimeStateChanged(const QString &id, const QString &state, const QString &detail);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace fhmi
