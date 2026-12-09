#include "TcpWorker.h"
#include "../comm/DeviceClientFactory.h"
#include "../processor/DataCollector.h"
#include "../../utils/Logger.h"

#include <QDateTime>

namespace DataCollection {
namespace Polling {

TcpWorker::TcpWorker(Model::DeviceInfo device,
                     std::shared_ptr<Store::RegisterTable> table,
                     std::shared_ptr<Store::DeviceList> deviceList,
                     QObject *parent)
    : QThread(parent)
    , m_device(std::move(device))
    , m_registerTable(std::move(table))
    , m_deviceList(std::move(deviceList))
{
}

void TcpWorker::stop()
{
    requestStop();
    wait();
}

void TcpWorker::run()
{
    auto client = Comm::createDeviceClient(m_device.connection);
    Processor::DataCollector collector(m_device, m_deviceList, std::move(client));
    collector.setRunFlag(&m_running);
    int    consecutiveErrors = 0;
    qint64 prevPollStart     = 0;
    bool   alarmRaised       = false;

    if (m_device.registers.isEmpty())
        return;

    while (m_running) {
        const qint64 pollStart = QDateTime::currentMSecsSinceEpoch();
        const int effectiveInterval = (prevPollStart > 0)
                                      ? static_cast<int>(pollStart - prevPollStart) : 0;
        prevPollStart = pollStart;

        bool    allOk     = true;
        QString lastError;

        const QList<Processor::DataCollector::FieldResult> results = collector.collectAllFields();

        // A cycle cut short by a stop request is not reported: the last
        // full cycle's state stays.
        if (!m_running) break;

        for (int fi = 0; fi < m_device.registers.size(); ++fi) {
            const Processor::DataCollector::FieldResult &r     = results.at(fi);
            const Model::RegisterConfig                 &config = m_device.registers.at(fi);

            const bool isAuto = (m_device.polling.pollMode == Model::PollingConfig::PollMode::Auto);
            const int intervalForQuality =
                (isAuto && effectiveInterval > 0)
                ? effectiveInterval
                : m_device.polling.intervalMs;

            m_registerTable->updateState(
                config,
                r.registerValues,
                r.coilValues,
                r.ok,
                r.error,
                intervalForQuality);

            if (!r.ok) {
                allOk     = false;
                lastError = r.error;
            }
        }

        const int durationMs = static_cast<int>(QDateTime::currentMSecsSinceEpoch() - pollStart);

        Model::DeviceInfo::Status status;
        status.lastPollTimestamp    = pollStart;
        status.lastPollDurationMs   = durationMs;
        status.effectiveIntervalMs  = effectiveInterval;

        if (allOk) {
            consecutiveErrors = 0;
            status.state = Model::DeviceInfo::Status::State::Ok;
        } else {
            ++consecutiveErrors;
            status.state     = Model::DeviceInfo::Status::State::Error;
            status.lastError = lastError;
        }
        status.consecutiveErrors = consecutiveErrors;

        m_deviceList->updateStatus(m_device.id, status);

        // ── 연속 실패 kCommAlarmAfterFailures회 → 경보, 경보 후 성공 → 복구 기록 ──
        if (!alarmRaised && consecutiveErrors >= Model::kCommAlarmAfterFailures) {
            Util::Logger::warning(
                QStringLiteral("[경보] %1 통신 불능 (연속 %2회): %3")
                    .arg(m_device.name).arg(consecutiveErrors).arg(lastError));
            alarmRaised = true;
        } else if (alarmRaised && allOk) {
            Util::Logger::info(
                QStringLiteral("[복구] %1 통신 정상화")
                    .arg(m_device.name));
            alarmRaised = false;
        }

        collector.flushWrites();

        // Manual: the interval runs from one poll start to the next, the
        // same as SerialWorker; a cycle longer than the interval starts
        // the next one at once. Auto: rest 1.3x the cycle, at least 0.5 s.
        const bool isAuto = (m_device.polling.pollMode == Model::PollingConfig::PollMode::Auto);
        const int elapsedMs = static_cast<int>(QDateTime::currentMSecsSinceEpoch() - pollStart);
        const int sleepMs = isAuto
                            ? qMax(static_cast<int>(durationMs * 1.3), 500)
                            : qMax(m_device.polling.intervalMs - elapsedMs, 0);
        // sleep in short slices so stop() does not wait for the whole interval
        for (int slept = 0; m_running && slept < sleepMs; slept += 50)
            msleep(qMin(50, sleepMs - slept));
    }
}

} // namespace Polling
} // namespace DataCollection
