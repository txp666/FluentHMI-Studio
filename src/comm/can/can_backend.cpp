#include "comm/can/can_backend.h"

#include "comm/can/pcan_backend.h"
#include "comm/can/slcan_backend.h"
#include "comm/can/zlg_backend.h"
#include "core/can_timing.h"
#ifdef Q_OS_LINUX
#include "comm/can/socketcan_backend.h"
#endif

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QHash>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QPointer>

#include <atomic>
#include <utility>

namespace fhmi {
namespace {

class VirtualCanBackend;

struct VirtualCanBus
{
    QMutex mutex;
    // Keep the open generation with each peer so a frame cannot cross a close/reopen.
    QHash<QString, QHash<VirtualCanBackend *, quint64>> peers;
};

VirtualCanBus &virtualBuses()
{
    static VirtualCanBus buses;
    return buses;
}

QMutex &channelsHookMutex()
{
    static QMutex mutex;
    return mutex;
}

std::function<QList<CanChannel>(const QString &, QString *)> &channelsHookStorage()
{
    static std::function<QList<CanChannel>(const QString &, QString *)> hook;
    return hook;
}

class VirtualCanBackend final : public CanBackend
{
  public:
    ~VirtualCanBackend() override { close(); }

    bool open(const CanSettings &settings, QString *) override
    {
        close();
        m_busName = settings.channel.trimmed().toCaseFolded();
        if (m_busName == QLatin1String("loopback"))
            m_busName.clear();
        m_open = true;
        if (!m_busName.isEmpty()) {
            auto &buses = virtualBuses();
            QMutexLocker lock(&buses.mutex);
            buses.peers[m_busName].insert(this, ++m_busGeneration);
        }
        return true;
    }

    void close() override
    {
        m_open = false;
        if (!m_busName.isEmpty()) {
            auto &buses = virtualBuses();
            QMutexLocker lock(&buses.mutex);
            auto bus = buses.peers.find(m_busName);
            if (bus != buses.peers.end()) {
                bus->remove(this);
                if (bus->isEmpty())
                    buses.peers.erase(bus);
            }
            m_busName.clear();
        }
    }

    bool isOpen() const override { return m_open.load(); }
    QString description() const override
    {
        return m_busName.isEmpty() ? QCoreApplication::translate("fhmi", "虚拟 CAN 回环")
                                   : QCoreApplication::translate("fhmi", "虚拟 CAN %1").arg(m_busName);
    }
    bool send(const CanFrame &frame, QString *error) override
    {
        if (!m_open.load()) {
            if (error)
                *error = QCoreApplication::translate("fhmi", "CAN 未连接");
            return false;
        }
        CanFrame sent = frame;
        sent.timestampMs = QDateTime::currentMSecsSinceEpoch();
        sent.receivedAtMs = Can::monotonicMs();
        CanFrame received = sent;
        received.submissionId = 0;
        received.tpWireToken = 0;
        const QPointer<VirtualCanBackend> alive(this);
        const bool loopback = m_busName.isEmpty();
        const auto busGeneration = m_busGeneration.load();
        emit framesSent({sent});
        if (!alive || !m_open.load())
            return true;
        if (loopback) {
            emit framesReceived({received});
        } else if (!m_busName.isEmpty() && busGeneration == m_busGeneration.load()) {
            postToPeers(received);
        }
        return true;
    }

  private:
    void postToPeers(const CanFrame &frame)
    {
        auto &buses = virtualBuses();
        QMutexLocker lock(&buses.mutex);
        const auto bus = buses.peers.constFind(m_busName);
        if (bus == buses.peers.cend())
            return;
        // A peer unregisters under this lock before destruction. The queued call runs on
        // its owning thread and is discarded by Qt if that receiver is destroyed.
        for (auto it = bus->cbegin(); it != bus->cend(); ++it) {
            auto *peer = it.key();
            if (peer == this)
                continue;
            QMetaObject::invokeMethod(peer, [peer, frame, generation = it.value()] {
                if (peer->isOpen() && peer->m_busGeneration.load() == generation &&
                    !peer->transmitState()->stopping)
                    emit peer->framesReceived({frame});
            }, Qt::QueuedConnection);
        }
    }

    QString m_busName;
    std::atomic<quint64> m_busGeneration{0};
    std::atomic<bool> m_open{false};
};

} // namespace

namespace CanAdapter {

TimingOverrides timingOverrides(const QString &adapter, const QString &customTiming)
{
    if (customTiming.trimmed().isEmpty())
        return {};
    if (adapter == Zlg)
        return {true, true};
    if (adapter == Pcan) {
        const auto parsed = CanBitTiming::parseCustom(customTiming);
        return {true, parsed && parsed->data.has_value()};
    }
    return {};
}

void setChannelsHookForTest(std::function<QList<CanChannel>(const QString &, QString *)> hook)
{
    QMutexLocker lock(&channelsHookMutex());
    channelsHookStorage() = std::move(hook);
}

QList<CanChannel> channels(const QString &adapter, QString *error)
{
    std::function<QList<CanChannel>(const QString &, QString *)> hook;
    {
        QMutexLocker lock(&channelsHookMutex());
        hook = channelsHookStorage();
    }
    if (hook) {
        return hook(adapter, error);
    }
    if (adapter == Pcan) {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
        return PcanBackend::channels(error);
#endif
    } else if (adapter == SocketCan) {
#ifdef Q_OS_LINUX
        return SocketCanBackend::channels();
#endif
    } else if (adapter == Slcan) {
        return SlcanBackend::channels();
    }
    return {};
}

QString socketCanCommand(const QString &interfaceName, const CanSettings &settings)
{
    QString command = QStringLiteral("sudo ip link set %1 up type can bitrate %2 sample-point %3")
                          .arg(interfaceName.isEmpty() ? QStringLiteral("can0") : interfaceName)
                          .arg(settings.bitrate)
                          .arg(settings.samplePoint);
    if (settings.fd) {
        command += QStringLiteral(" dbitrate %1 dsample-point %2 fd on")
                       .arg(settings.dataBitrate)
                       .arg(settings.dataSamplePoint);
    }
    if (settings.autoRecover)
        command += QStringLiteral(" restart-ms 1000");
    return command;
}

} // namespace CanAdapter

QString CanBackend::busOffSendError()
{
    return tr("CAN 总线关闭，未发送报文");
}

std::unique_ptr<CanBackend> CanBackend::create(const QString &adapter, QString *error)
{
    const auto unsupported = [error](const QString &message) {
        if (error) {
            *error = message;
        }
        return nullptr;
    };
    if (adapter == CanAdapter::Pcan) {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
        return std::make_unique<PcanBackend>();
#else
        return unsupported(QCoreApplication::translate("fhmi", "Linux 上请用 SocketCAN 连接 PEAK 适配器（内核自带 peak_usb 驱动）"));
#endif
    }
    if (adapter == CanAdapter::Zlg) {
#ifdef Q_OS_WIN
        return std::make_unique<ZlgBackend>();
#else
        return unsupported(QCoreApplication::translate("fhmi", "ZLG 适配器只支持 Windows"));
#endif
    }
    if (adapter == CanAdapter::SocketCan) {
#ifdef Q_OS_LINUX
        return std::make_unique<SocketCanBackend>();
#else
        return unsupported(QCoreApplication::translate("fhmi", "SocketCAN 只在 Linux 上可用"));
#endif
    }
    if (adapter == CanAdapter::Slcan) {
        return std::make_unique<SlcanBackend>();
    }
    if (adapter == CanAdapter::Virtual)
        return std::make_unique<VirtualCanBackend>();
    return unsupported(QCoreApplication::translate("fhmi", "未知的 CAN 适配器: %1").arg(adapter));
}

} // namespace fhmi
