#include "SerialWorker.h"
#include "../comm/DeviceClientFactory.h"
#include "../processor/DataCollector.h"
#include "../../utils/Logger.h"
#include "../../config/SystemConfig.h"

#include <QDateTime>
#include <QDebug>
#include <vector>

namespace DataCollection {
namespace Polling {

SerialWorker::SerialWorker(QList<Model::DeviceInfo> m_devices,
                           std::shared_ptr<Store::RegisterTable> table,
                           std::shared_ptr<Store::DeviceList> deviceList,
                           QObject *parent)
    : QThread(parent)
    , m_devices(std::move(m_devices))
    , m_registerTable(std::move(table))
    , m_deviceList(std::move(deviceList))
{
}

void SerialWorker::stop()
{
    requestStop();
    wait();
}

void SerialWorker::run()
{
    //-----------------------------------------------------------//
    // Open the serial bus for all devices to share. If it cannot be
    // opened (or fails later), keep polling: every request fails at
    // once with "serial bus not open", so the devices report the
    // error and raise the usual alarm, and the port is tried again
    // every kReopenIntervalMs.
    //-----------------------------------------------------------//
    constexpr qint64 kReopenIntervalMs = 5000;
    Comm::SerialBus bus(SystemConfig::rs485());
    qint64 lastOpenTry   = 0;
    bool   openFailedLog = false;

    auto tryOpen = [&]() {
        lastOpenTry = QDateTime::currentMSecsSinceEpoch();
        QString openError;
        if (bus.open(openError)) {
            if (openFailedLog)
                Util::Logger::info(QStringLiteral("SerialWorker: serial port opened"));
            openFailedLog = false;
        } else if (!openFailedLog) {
            Util::Logger::error(QStringLiteral("SerialWorker: %1 (retrying every %2 s)")
                                    .arg(openError).arg(kReopenIntervalMs / 1000));
            openFailedLog = true;
        }
    };
    tryOpen();

    std::vector<std::unique_ptr<Processor::DataCollector>> collectors;
    QVector<qint64> lastPollMs;
    QVector<qint64> prevPollMs;
    QVector<int>    consecutiveErrors;
    QVector<bool>   alarmRaised;

    collectors.reserve(m_devices.size());
    lastPollMs.reserve(m_devices.size());
    prevPollMs.reserve(m_devices.size());
    consecutiveErrors.reserve(m_devices.size());
    alarmRaised.reserve(m_devices.size());

    for (const Model::DeviceInfo &device : m_devices) {
        auto client = Comm::createDeviceClient(device.connection, &bus);

        collectors.push_back(
            std::make_unique<Processor::DataCollector>(
                device,
                m_deviceList,
                std::move(client))
        );
        collectors.back()->setRunFlag(&m_running);

        lastPollMs.append(0);
        prevPollMs.append(0);
        consecutiveErrors.append(0);
        alarmRaised.append(false);
    }

    while (m_running) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        bool anyPolled = false;

        if (!bus.isOpen() && now - lastOpenTry >= kReopenIntervalMs)
            tryOpen();

        for (int i = 0; i < m_devices.size(); ++i) {
            if (!m_running) break;

            collectors[i]->flushWrites();

            if (m_devices[i].registers.isEmpty()) continue;

            const bool isAuto = (m_devices[i].polling.pollMode == Model::PollingConfig::PollMode::Auto);
            if (!isAuto && (now - lastPollMs[i] < m_devices[i].polling.intervalMs)) continue;

            anyPolled = true;

            const qint64 pollStart = QDateTime::currentMSecsSinceEpoch();
            const int effectiveInterval = (prevPollMs[i] > 0)
                                          ? static_cast<int>(pollStart - prevPollMs[i]) : 0;
            prevPollMs[i] = pollStart;
            lastPollMs[i] = pollStart;

            bool allOk = true;
            QString lastError;

            if (!m_running) continue;

            //-----------------------------------------------------------//
            // Collect all fields for this device 
            // Perform a single batch acture read vi comm for 
            // each contiguous range of registers to minimize serial bus traffic
            //-----------------------------------------------------------//
            const QList<Processor::DataCollector::FieldResult> results = collectors[i]->collectAllFields();

            // A cycle cut short by a stop request is not reported: the
            // last full cycle's state stays.
            if (!m_running) break;

            // Update RegisterTable and DeviceList with the results
            for (int fi = 0; fi < m_devices[i].registers.size(); ++fi) {
                const Processor::DataCollector::FieldResult &r = results.at(fi);
                const Model::RegisterConfig &config = m_devices[i].registers.at(fi);

                const int intervalForQuality =
                    (isAuto && effectiveInterval > 0)
                    ? effectiveInterval
                    : m_devices[i].polling.intervalMs;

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

            Model::DeviceInfo::Status status;
            status.lastPollTimestamp    = pollStart;
            status.lastPollDurationMs   = static_cast<int>(QDateTime::currentMSecsSinceEpoch() - pollStart);
            status.effectiveIntervalMs  = effectiveInterval;

            if (allOk) {
                consecutiveErrors[i] = 0;
                status.state = Model::DeviceInfo::Status::State::Ok;
            } else {
                ++consecutiveErrors[i];
                status.state     = Model::DeviceInfo::Status::State::Error;
                status.lastError = lastError;
            }
            status.consecutiveErrors = consecutiveErrors[i];

            //-----------------------------------------------------------//
            // Update the device status in the DeviceList
            //-----------------------------------------------------------//
            m_deviceList->updateStatus(m_devices[i].id, status);

            //-----------------------------------------------------------//
            // Log the alarm after kCommAlarmAfterFailures failed cycles in a
            // row, and the recovery only for an alarm that was logged
            //-----------------------------------------------------------//
            if (!alarmRaised[i] && consecutiveErrors[i] >= Model::kCommAlarmAfterFailures) {
                Util::Logger::warning(QStringLiteral("[경보] %1 통신 불능 (연속 %2회): %3")
                        .arg(m_devices[i].name).arg(consecutiveErrors[i]).arg(lastError));
                alarmRaised[i] = true;
            } else if (alarmRaised[i] && allOk) {
                Util::Logger::info(QStringLiteral("[복구] %1 통신 정상화")
                        .arg(m_devices[i].name));
                alarmRaised[i] = false;
            }
        }

        //-----------------------------------------------------------//
        // A port that failed (device gone, I/O error) is closed and
        // opened again on a later pass.
        //-----------------------------------------------------------//
        if (bus.isOpen() && bus.hasFatalError()) {
            Util::Logger::error(QStringLiteral("SerialWorker: serial port error: %1").arg(bus.errorString()));
            bus.close();
            openFailedLog = true;   // log the reopen once it works
            lastOpenTry   = QDateTime::currentMSecsSinceEpoch();
        }

        // With the bus closed every request fails at once; do not spin.
        if (!bus.isOpen())
            msleep(500);
        else if (!anyPolled)
            msleep(10);
    }

    bus.close();
}

} // namespace Polling
} // namespace DataCollection
