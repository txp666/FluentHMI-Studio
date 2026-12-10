#include "comm/modbus_master.h"

#include "comm/link.h"
#include "core/i18n.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QHash>
#include <QtCore/QTimer>

#include <algorithm>
#include <map>
#include <tuple>
#include <vector>

namespace fhmi {

namespace {

QString timeoutText(int timeoutMs)
{
    return QCoreApplication::translate("fhmi", "无响应（%1 ms 超时）").arg(timeoutMs);
}

bool isBitTable(const QString &table) { return table == QLatin1String("co") || table == QLatin1String("di"); }

} // namespace

// ---------------------------------------------------------------------------
// Needs and the block planner
// ---------------------------------------------------------------------------

std::optional<ModbusNeed> modbusNeed(const BindingEntry &binding)
{
    if (binding.parseMode != ParseMode::Modbus || binding.mbAccess == u"W") {
        return std::nullopt;
    }
    const QString table = ModbusArea::prefix(binding.mbArea);
    if (table.isEmpty()) {
        return std::nullopt; // not a register table: nothing to read
    }
    ModbusNeed need;
    need.widgetId = binding.widgetId;
    need.route = binding.route();
    need.slave = binding.mbSlaveFilter;
    need.table = table;
    need.address = binding.mbRegIndex;
    const int regs = CommandEncoder::registerCount(binding.mbDataType);
    need.count = !isBitTable(table) && binding.mbBit < 0 && regs > 1 ? regs : 1;
    need.period = binding.mbPeriod;
    need.enableParameter = binding.mbPollEnableParameter;
    need.periodParameter = binding.mbPollPeriodParameter;
    return need;
}

int modbusReadFunction(const QString &table)
{
    static const QHash<QString, int> codes = {
        {QStringLiteral("hr"), 3}, {QStringLiteral("ir"), 4}, {QStringLiteral("co"), 1}, {QStringLiteral("di"), 2}};
    return codes.value(table);
}

QList<ModbusBlock> planBlocks(const QList<ModbusNeed> &needs, int defaultPeriod, std::optional<int> maxGapRegisters)
{
    using Item = std::tuple<int, int, int>;                  // address, count, period
    std::map<std::pair<int, int>, std::vector<Item>> groups; // (slave, fc), in that order
    for (const ModbusNeed &need : needs) {
        const int fc = modbusReadFunction(need.table);
        if (fc == 0) {
            continue;
        }
        groups[{need.slave, fc}].emplace_back(need.address, need.count, need.period != 0 ? need.period : defaultPeriod);
    }
    QList<ModbusBlock> blocks;
    for (auto &[key, items] : groups) {
        const auto [slave, fc] = key;
        const bool bits = fc == 1 || fc == 2;
        const int maxGap = std::max(0, maxGapRegisters.value_or(bits ? 64 : 8));
        const int maxLength = bits ? 1000 : 120;
        std::sort(items.begin(), items.end());
        const auto [firstAddress, firstCount, firstPeriod] = items.front();
        ModbusBlock block{slave, fc, firstAddress, 0, firstPeriod};
        int end = firstAddress + firstCount; // exclusive
        for (size_t i = 1; i < items.size(); ++i) {
            const auto [address, count, period] = items[i];
            const int needEnd = address + count;
            if (address - end <= maxGap && needEnd - block.start <= maxLength) {
                end = std::max(end, needEnd);
                block.period = std::min(block.period, period);
                continue;
            }
            block.count = end - block.start;
            blocks.append(block);
            block = ModbusBlock{slave, fc, address, 0, period};
            end = needEnd;
        }
        block.count = end - block.start;
        blocks.append(block);
    }
    std::stable_sort(blocks.begin(), blocks.end(), [](const ModbusBlock &a, const ModbusBlock &b) {
        return std::tie(a.slave, a.fc, a.start) < std::tie(b.slave, b.fc, b.start);
    });
    return blocks;
}

QString modbusException(const Message &message)
{
    if (!message.contains(QStringLiteral("error"))) {
        return {};
    }
    static const QHash<int, const char *> names = {
        {1, QT_TR_NOOP("非法功能码")},      {2, QT_TR_NOOP("非法数据地址")},        {3, QT_TR_NOOP("非法数据值")},
        {4, QT_TR_NOOP("从站设备故障")},    {5, QT_TR_NOOP("已确认，处理中")},      {6, QT_TR_NOOP("从站忙")},
        {10, QT_TR_NOOP("网关路径不可用")}, {11, QT_TR_NOOP("网关目标设备无响应")},
    };
    const int code = message.value(QStringLiteral("error")).toInt();
    const QString hex = QStringLiteral("%1").arg(code, 2, 16, QLatin1Char('0')).toUpper();
    const char *name = names.value(code);
    const QString text = name ? translated(name) : QString();
    return QCoreApplication::translate("fhmi", "异常 %1 %2").arg(hex, text).trimmed();
}

// ---------------------------------------------------------------------------
// ModbusMaster
// ---------------------------------------------------------------------------

ModbusMaster::ModbusMaster(Link *link, const QString &endpoint) : QObject(link), m_link(link), m_endpoint(endpoint), m_timer(new QTimer(this))
{
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, [this]() {
        if (m_onLine) {
            finish(failure(true, timeoutText(m_onLine->timeoutMs)));
        }
    });
    connect(link, &Link::messageReceived, this, &ModbusMaster::onMessage);
    connect(link, &Link::streamClosed, this, [this](const DataSource &source) {
        if (source.endpoint == m_endpoint) cancelAll();
    });
    connect(link, &Link::connectedChanged, this, [this](bool connected) {
        if (!connected) {
            cancelAll();
        }
    });
}

QByteArray ModbusMaster::frame(const ModbusRequest &request, const QString &parserType)
{
    if (parserType == QLatin1String("modbus_tcp")) {
        return CommandEncoder::tcpFrame(request, CommandEncoder::nextTransaction());
    }
    if (parserType == QLatin1String("modbus_ascii")) {
        return CommandEncoder::asciiFrame(request);
    }
    return CommandEncoder::rtuFrame(request);
}

QByteArray ModbusMaster::enqueue(const ModbusRequest &request, int timeoutMs, Priority priority, Done done,
                                 const QString &destination)
{
    const QString target = destination.isEmpty() ? m_endpoint : destination;
    if (!m_link->canSendTo(target)) {
        return {};
    }
    ModbusRequest first = request;
    std::optional<ModbusRequest> bitWrite;
    if (request.writesBit()) {
        bitWrite = request;
        first = ModbusRequest{request.slave, 0x03, request.address, 1, {}};
    }
    const QString type = m_link->parserType();
    Entry entry{first, frame(first, type), type, std::max(1, timeoutMs), priority, std::move(done), target, bitWrite};
    const QByteArray bytes = entry.frame;
    if (!m_onLine && m_queue.isEmpty() && !m_pumping) {
        // Straight onto the line: a request the link refuses to write is not accepted.
        m_onLine = std::move(entry);
        m_timer->start(m_onLine->timeoutMs);
        if (!m_link->send(bytes, m_onLine->destination)) {
            m_timer->stop();
            m_onLine.reset();
            return {};
        }
        return bytes;
    }
    constexpr qsizetype kMaxQueuedRequests = 256;
    if (m_queue.size() >= kMaxQueuedRequests) {
        if (priority == Priority::Read) {
            return {};
        }
        const auto lastRead = std::find_if(m_queue.rbegin(), m_queue.rend(),
                                           [](const Entry &queued) { return queued.priority == Priority::Read; });
        if (lastRead == m_queue.rend()) {
            return {};
        }
        m_queue.erase(std::next(lastRead).base());
    }
    if (priority == Priority::Write) {
        // Ahead of every queued read; writes keep the order they were made in.
        const auto firstRead = std::find_if(m_queue.begin(), m_queue.end(),
                                            [](const Entry &queued) { return queued.priority == Priority::Read; });
        m_queue.insert(firstRead, std::move(entry));
    } else {
        m_queue.append(std::move(entry));
    }
    pump();
    return bytes;
}

bool ModbusMaster::hasUnsentWrite() const
{
    // A bit write is still pending on the wire until its FC03 reply supplies the other bits.
    return (m_onLine && m_onLine->bitWrite) ||
           std::any_of(m_queue.cbegin(), m_queue.cend(), [](const Entry &entry) {
               return entry.priority == Priority::Write;
           });
}

void ModbusMaster::pump()
{
    if (m_pumping) {
        return;
    }
    m_pumping = true;
    const QPointer<ModbusMaster> self(this);
    while (!m_onLine && !m_queue.isEmpty()) {
        Entry entry = m_queue.takeFirst();
        if (entry.framedFor != m_link->parserType()) { // the link changed its mode while this waited
            entry.framedFor = m_link->parserType();
            entry.frame = frame(entry.request, entry.framedFor);
        }
        const QByteArray bytes = entry.frame;
        m_onLine = std::move(entry);
        m_timer->start(m_onLine->timeoutMs);
        if (m_link->send(bytes, m_onLine->destination)) {
            continue;
        }
        m_timer->stop();
        const Entry failed = std::move(*m_onLine);
        m_onLine.reset();
        if (failed.done) {
            failed.done(failure(false, QCoreApplication::translate("fhmi", "发送失败")));
            if (!self) {
                return;
            }
        }
    }
    m_pumping = false;
    if (!m_onLine)
        emit queueIdle();
}

void ModbusMaster::onMessage(const Message &message, const DataSource &source)
{
    if (!m_onLine || (!m_endpoint.isEmpty() && source.endpoint != m_endpoint)) {
        return;
    }
    const ModbusRequest &request = m_onLine->request;
    const qint64 fc = message.value(QStringLiteral("fc")).toLongLong();
    if (!message.contains(QStringLiteral("slave")) ||
        message.value(QStringLiteral("slave")).toLongLong() != request.slave ||
        (fc != request.func && fc != (request.func | 0x80))) {
        return;
    }
    // Reads name their start address, writes echo theirs. Only an exception to a write names neither;
    // a read reply without a start (its count differs) answers some other request.
    const QVariant where = message.contains(QStringLiteral("start")) ? message.value(QStringLiteral("start"))
                                                                     : message.value(QStringLiteral("address"));
    if (where.isValid() ? where.toLongLong() != request.address : fc < 0x80) {
        return;
    }
    ModbusResult result;
    result.message = message;
    result.source = source;
    const QString exception = modbusException(message);
    result.ok = exception.isEmpty();
    if (!result.ok) {
        result.problem = QCoreApplication::translate("fhmi", "设备返回%1").arg(exception);
    }
    if (m_onLine->bitWrite) {
        if (!result.ok) {
            finish(std::move(result));
            return;
        }
        const QVariant current = message.value(QStringLiteral("hr") + QString::number(request.address));
        bool ok = false;
        const qlonglong value = current.toLongLong(&ok);
        if (!current.isValid() || !ok || value < 0 || value > 65535) {
            finish(failure(false, QCoreApplication::translate("fhmi", "读取保持寄存器 %1 失败").arg(request.address)));
            return;
        }
        const ModbusRequest write{request.slave, 0x06, request.address,
                                  int(m_onLine->bitWrite->withBit(quint16(value))), {}};
        const QString type = m_link->parserType();
        const QByteArray bytes = frame(write, type);
        m_onLine->request = write;
        m_onLine->frame = bytes;
        m_onLine->framedFor = type;
        m_onLine->bitWrite.reset();
        m_timer->start(m_onLine->timeoutMs);
        if (!m_link->send(bytes, m_onLine->destination)) {
            finish(failure(false, QCoreApplication::translate("fhmi", "发送失败")));
        }
        return;
    }
    finish(std::move(result));
}

void ModbusMaster::finish(ModbusResult result)
{
    if (!m_onLine) {
        return;
    }
    const Entry entry = std::move(*m_onLine);
    m_onLine.reset();
    m_timer->stop();
    if (result.timedOut)
        m_link->requestsFor(entry.destination)->expireRequest(entry.frame, entry.framedFor);
    result.master = this;
    const QPointer<ModbusMaster> self(this);
    if (entry.done) {
        entry.done(result);
    }
    if (self) {
        pump(); // the next request goes out right away, not at the next poll tick
    }
}

ModbusResult ModbusMaster::failure(bool timedOut, const QString &problem)
{
    ModbusResult result;
    result.timedOut = timedOut;
    result.problem = problem;
    result.master = this;
    return result;
}

void ModbusMaster::cancelAll()
{
    QList<Entry> entries;
    if (m_onLine) {
        entries.append(std::move(*m_onLine));
        m_onLine.reset();
    }
    entries += m_queue;
    m_queue.clear();
    m_timer->stop();
    const QPointer<ModbusMaster> self(this);
    for (const Entry &entry : std::as_const(entries)) {
        if (!entry.done) {
            continue;
        }
        ModbusResult result = failure(true, timeoutText(entry.timeoutMs));
        result.cancelled = true;
        entry.done(result);
        if (!self) {
            return;
        }
    }
}

} // namespace fhmi
