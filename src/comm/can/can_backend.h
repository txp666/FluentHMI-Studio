#pragma once

#include "core/can_frame.h"
#include "core/can_settings.h"

#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <atomic>
#include <functional>
#include <memory>

namespace fhmi {

// The CAN controller's error state, as the adapter reports it.
enum class CanBusState
{
    Normal,
    Warning, // an error counter reached 96
    Passive, // error passive: a counter above 127
    BusOff,
};

// Shared by the session and the physical backend. A bus-off transition invalidates work
// already queued above the adapter even if the controller recovers before that work runs.
struct CanTransmitState
{
    std::atomic<bool> stopping{false};
    std::atomic<bool> busOff{false};
    std::atomic<quint64> generation{0};

    void observe(CanBusState state)
    {
        const bool off = state == CanBusState::BusOff;
        const bool wasOff = busOff.exchange(off);
        if (off && !wasOff)
            ++generation;
    }
};

namespace CanAdapter {
struct TimingOverrides
{
    bool nominal = false;
    bool data = false;
};
TimingOverrides timingOverrides(const QString &adapter, const QString &customTiming);
// The channels to choose from now; *error says why there are none (a library that is not installed).
QList<CanChannel> channels(const QString &adapter, QString *error = nullptr);
// Test-only override for channel discovery (thread-safe; may be called from worker threads).
void setChannelsHookForTest(std::function<QList<CanChannel>(const QString &, QString *)> hook);
// SocketCAN: the ip command that sets the interface's bitrate, which the card cannot.
QString socketCanCommand(const QString &interfaceName, const CanSettings &settings);
} // namespace CanAdapter

// One adapter channel. Received frames arrive on the owning thread in batches (one delivery per event-loop pass at
// most), in order; receivedAtMs is stamped when read, before any queued delivery or status query.
// CanSession owns production backends on a worker thread, including blocking native open() and close().
class CanBackend : public QObject
{
    Q_OBJECT

  public:
    using QObject::QObject;

    // Creates the backend for an adapter; nullptr (with *error) when it is not built for this OS.
    static std::unique_ptr<CanBackend> create(const QString &adapter, QString *error = nullptr);

    // Opens and starts the channel; false with an actionable message in *error.
    virtual bool open(const CanSettings &settings, QString *error) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    // False reports an immediate rejection. After a queue accepts a frame, framesSent() or
    // frameSendFailed() reports the adapter result. A disconnect discards pending work.
    virtual bool send(const CanFrame &frame, QString *error) = 0;
    // "PCAN-USB FD 0x51 @ 500k/2M"
    virtual QString description() const = 0;

    const std::shared_ptr<CanTransmitState> &transmitState() const { return m_transmitState; }
    void setTransmitState(std::shared_ptr<CanTransmitState> state) { m_transmitState = std::move(state); }
    static QString busOffSendError();

  signals:
    void framesReceived(const QList<fhmi::CanFrame> &frames);
    void framesSent(const QList<fhmi::CanFrame> &frames);
    void busStateChanged(fhmi::CanBusState state);
    void frameSendFailed(const fhmi::CanFrame &frame, const QString &message);
    // An adapter warning or failure without an associated submission.
    void sendFailed(const QString &message);
    // The adapter stopped working (unplugged); the link closes.
    void failed(const QString &message);

  private:
    std::shared_ptr<CanTransmitState> m_transmitState = std::make_shared<CanTransmitState>();
};

} // namespace fhmi

Q_DECLARE_METATYPE(fhmi::CanBusState)
