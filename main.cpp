#include <QCoreApplication>
#include <QFile>
#include <QSaveFile>
#include <QProcess>
#include <QSocketNotifier>

#include <csignal>
#include <sys/socket.h>
#include <unistd.h>

#include "config/AppConfig.h"
#include "config/SystemConfig.h"
#include "utils/Logger.h"
#include "utils/BuildInfo.h"
#include "utils/FrontPanel.h"

#include "data_collection/database/DeviceDatabase.h"
#include "data_collection/store/RegisterTable.h"
#include "data_collection/store/DeviceList.h"
#include "data_collection/polling/PollingManager.h"
#include "api/ApiServer.h"
#include "utils/SystemMonitor.h"
#include "utils/NetworkPorts.h"
#include "modbus_server/ModbusTcpServer.h"
#include "TrendHandler/TrendFileRecorder.h"
#include "maintenance/FirmwareUpdate.h"
#ifdef SR_TEST_MODE
#include "testmode/TestModeServer.h"
#endif

// ---------------------------------------------------------------------------
// Apply NTP Config 
//   replace of /etc/ntp.conf server as config value. and Transmit SIGHUP
//   (API → Save config → reboot).
// ---------------------------------------------------------------------------
static void applyNtpConfig(const QString &ntpServer)
{
    if (ntpServer.isEmpty()) return;

    // The config file may come from a restored backup; never put an unchecked
    // value into /etc/ntp.conf.
    if (const QString bad = checkNtpServer(ntpServer); !bad.isEmpty()) {
        Util::Logger::error(QStringLiteral("NTP: server '%1' not applied: %2").arg(ntpServer, bad));
        return;
    }

    const QString content = QStringLiteral(
        "driftfile /var/lib/ntp/drift\n"
        "server %1 iburst\n"
        "server 127.127.1.0\n"
        "fudge 127.127.1.0 stratum 14\n"
        "restrict -4 default notrap nomodify nopeer noquery\n"
        "restrict -6 default notrap nomodify nopeer noquery\n"
        "restrict 127.0.0.1\n"
        "restrict ::1\n"
    ).arg(ntpServer);

    QSaveFile f(QStringLiteral("/etc/ntp.conf"));
    const QByteArray data = content.toUtf8();
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        Util::Logger::error(QStringLiteral("NTP: failed to write /etc/ntp.conf: %1").arg(f.errorString()));
        return;
    }

    // Transmit SIG HUP to ntp -> reload
    QProcess::startDetached(QStringLiteral("/bin/sh"),
        { QStringLiteral("-c"),
          QStringLiteral("kill -HUP $(pidof ntpd) 2>/dev/null || true") });

    Util::Logger::info(QStringLiteral("NTP server applied: %1").arg(ntpServer));
}

// ---------------------------------------------------------------------------
// Namespace alias
// ---------------------------------------------------------------------------
namespace DCStore = DataCollection::Store;
namespace DCModel = DataCollection::Model;
namespace DCDB    = DataCollection::Database;
namespace DCPoll  = DataCollection::Polling;

//---------------------------------------------------------------------------//
// SIGTERM (systemctl stop, reboot) and SIGINT end the event loop instead of
// killing the process, so the code after app.exec() can close the trend file,
// stop the pollers and flush the log queue. The handler only writes a byte to
// a socket pair (async-signal-safe); the event loop reads it and quits.
//---------------------------------------------------------------------------//
static int s_signalPipe[2] = { -1, -1 };

static void onTerminateSignal(int sig)
{
    const char c = static_cast<char>(sig);
    const ssize_t written = ::write(s_signalPipe[0], &c, 1);
    (void)written;
}

static void installTerminateHandler(QCoreApplication &app)
{
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, s_signalPipe) != 0) {
        qWarning() << "socketpair failed; SIGTERM will end the process without cleanup";
        return;
    }

    auto *notifier = new QSocketNotifier(s_signalPipe[1], QSocketNotifier::Read, &app);
    QObject::connect(notifier, &QSocketNotifier::activated, &app, [&app, notifier]() {
        notifier->setEnabled(false);
        char sig = 0;
        const ssize_t got = ::read(s_signalPipe[1], &sig, 1);
        (void)got;
        Util::Logger::info(QStringLiteral("Signal %1 received, shutting down").arg(int(sig)));
        app.quit();
    });

    struct sigaction action {};
    action.sa_handler = onTerminateSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT,  &action, nullptr);
}

int main(int argc, char *argv[])
{    
    QCoreApplication app(argc, argv);
    installTerminateHandler(app);

    //-----------------------------------------------------------------//
    // Load Config
    //-----------------------------------------------------------------//
    const QString configPath = QStringLiteral(SR_CONFIG_FILE);

    // An unreadable file (cut short, not JSON) is kept aside for inspection and
    // replaced with factory defaults, so the device does not keep running on
    // an empty configuration. It is logged once the logger is up.
    QString configSetAside;
    if (QFile::exists(configPath) && !isConfigFileReadable(configPath)) {
        configSetAside = configPath + QStringLiteral(".unreadable");
        QFile::remove(configSetAside);
        QFile::rename(configPath, configSetAside);
    }

    if (!QFile::exists(configPath)) {
        QString resetError;
        if (!factoryReset(configPath, resetError)) {
            qWarning() << "Factory reset failed:" << resetError;
        }
    }

    const AppConfig config = loadConfig(configPath);
    SystemConfig::init(config);

    //-----------------------------------------------------------------//
    // Logger Initialize.
    //-----------------------------------------------------------------//
    const QString logDbPath = QStringLiteral(SR_LOG_FILE);
    if(!Util::Logger::initialize(logDbPath, SR_LOG_PRINT, SR_MAX_LOG_LINES)){
        qWarning() << "Failed to initialize logger:" << logDbPath;
    }

    if (!configSetAside.isEmpty())
        Util::Logger::error(QStringLiteral("Config file was unreadable; kept as %1 and replaced with factory defaults")
                                .arg(configSetAside));

    //-----------------------------------------------------------------//
    // Apply NTP Server Config & Service Reload
    //-----------------------------------------------------------------//
    applyNtpConfig(config.system.ntpServer);

    Util::Logger::info(
        QStringLiteral("Application started. Version: %1 Revision: %2 SpecialCode: Z%3 Build: %4 (%5)")
        .arg(SR_VERSION)
        .arg(SR_REVISION)
        .arg(SR_ZCODE)
        .arg(Util::buildCommit(), Util::buildTime())
    );

    // Web firmware update: report the result of an update applied while
    // booting, and remove the package files it left behind.
    Maintenance::Firmware::startupHousekeeping();

    // Port addresses come from the OS image; log what is actually up.
    for (const Util::NetworkPort &port : Util::readNetworkPorts()) {
        Util::Logger::info(
            QStringLiteral("Ethernet %1 port (%2): %3/%4, link %5")
                .arg(port.role,
                     port.iface.isEmpty() ? QStringLiteral("not found") : port.iface,
                     port.ipAddress.isEmpty() ? QStringLiteral("-") : port.ipAddress)
                .arg(port.prefixLength)
                .arg(port.linkUp ? QStringLiteral("up") : QStringLiteral("down")));
    }

    Util::Logger::info(
        QStringLiteral("Serial 485 Device %1 : %2 | %3 | %4 | %5")
            .arg(config.rs485.device)
            .arg(config.rs485.baudRate)
            .arg(config.rs485.parity)
            .arg(config.rs485.stopBits)
            .arg(config.rs485.dataBits)
        );

    Util::Logger::info(
        QStringLiteral("Modbus Server %1 : %2 | %3")
            .arg(config.modbusServer.enabled ? "Enabled" : "Disabled")
            .arg(config.modbusServer.port)
            .arg(config.modbusServer.slaveId)
        );

    //-----------------------------------------------------------------//
    // Open SQLite DB & Init Schema
    //-----------------------------------------------------------------//
    const QString dbFilePath = QStringLiteral(SR_DB_FILE);
    DCDB::DeviceDatabase db;
    QString dbError;

    if(!db.open(dbFilePath, dbError)){
        Util::Logger::error(
            QStringLiteral("Failed to open database: %1")
            .arg(dbError));

        return 1;
    }
    Util::Logger::info(QStringLiteral("Database opened: %1").arg(dbFilePath));

    //-----------------------------------------------------------------//
    // To Reset DataBase.
    //-----------------------------------------------------------------//
#ifdef SR_INIT_DATABASE_SCHEMA
    if (!db.resetSchema(dbError)) {
        Util::Logger::error(QStringLiteral("Failed to reset DB schema: %1").arg(dbError));
        return 1;
    }

    Util::Logger::info(QStringLiteral("Database schema reset completed. Default admin account ensured."));
    return 0;
#endif

    //-----------------------------------------------------------------//
    // Create Register Table
    //-----------------------------------------------------------------//
    auto registerTable = std::make_shared<DCStore::RegisterTable>();

    //-----------------------------------------------------------------//
    // Init DeviceList
    //-----------------------------------------------------------------//
    auto deviceList = std::make_shared<DCStore::DeviceList>();
    {
        QString loadError;

        //-----------------------------------------------------//
        // Load devices & registers from DB and populate DeviceList 
        //-----------------------------------------------------//
        const QList<DCModel::DeviceInfo> devices = db.loadDevices(loadError);
        if (!loadError.isEmpty()) {
            Util::Logger::error(QStringLiteral("Failed to load devices: %1").arg(loadError));
        }

        else {
            deviceList->reset(devices);
            Util::Logger::info(QStringLiteral("DeviceList loaded: %1 device(s)").arg(devices.size()));
        }
    }

    //-----------------------------------------------------------------//
    // Start Polling Manager
    //-----------------------------------------------------------------//
    DCPoll::PollingManager pollingManager(registerTable, deviceList);

    QString pollError;
    if (!pollingManager.start(pollError)) {
        if (pollError == DCPoll::PollingManager::noEnabledDevicesError())
            Util::Logger::info(QStringLiteral("Polling not started: no enabled devices"));
        else
            Util::Logger::error(QStringLiteral("Failed to start polling: %1").arg(pollError));
    }

    //-----------------------------------------------------------------//
    // Start Modbus TCP Server (if enabled in config)
    //-----------------------------------------------------------------//
    ModbusServer::ModbusTcpServer modbusTcpServer(registerTable, deviceList);
    if (config.modbusServer.enabled) {
        QString modbusError;
        if (!modbusTcpServer.start(config.modbusServer.port,
                                   config.modbusServer.slaveId,
                                   modbusError)) {
            Util::Logger::error(QStringLiteral("Failed to start Modbus TCP Server: %1").arg(modbusError));
        } else {
            Util::Logger::info(QStringLiteral("Modbus TCP Server started on port %1, slaveId %2")
                .arg(config.modbusServer.port)
                .arg(config.modbusServer.slaveId));
        }
    }

    //-----------------------------------------------------------------//
    // System Monitor ( Every 3 seconds, check disk and network , ntp server status )
    //-----------------------------------------------------------------//
    Util::SystemMonitor systemMonitor(
        {QStringLiteral("/"), QStringLiteral("/var")},
        {QStringLiteral("eth0"), QStringLiteral("eth1")},
        3);

    //-----------------------------------------------------------------//
    // Create Trend File Recorder (start/stop controlled via API)
    //-----------------------------------------------------------------//
    TrendHandler::TrendFileRecorder trendFileRecorder(registerTable.get());
    // Recording that was on when the device went down continues in a new file.
    trendFileRecorder.resumeAfterRestart(config.trend);

    //-----------------------------------------------------------------//
    // Start API Server
    //-----------------------------------------------------------------//
    Api::ApiServer apiServer(&db,
                             registerTable,
                             deviceList,
                             &pollingManager,
                             &systemMonitor,
                             &trendFileRecorder);

    QString apiError;
    if(!apiServer.start(SR_API_PORT, apiError)) {
        Util::Logger::error(QStringLiteral("Failed to start API server: %1").arg(apiError));
    }

    //-----------------------------------------------------------------//
    // Front panel: NG/OK lamps and the reset switch
    //-----------------------------------------------------------------//
    Util::FrontPanel frontPanel(deviceList, &pollingManager);
    QObject::connect(&modbusTcpServer, &ModbusServer::ModbusTcpServer::requestServed,
                     &frontPanel, &Util::FrontPanel::onActivity);

    // Holding the reset switch puts both port addresses back to the image
    // defaults and reboots; nothing else is reset (2026-12-16: the factory
    // reset is from the web only).
    QObject::connect(&frontPanel, &Util::FrontPanel::resetHeld, &app, [&]() {
        Util::Logger::warning(QStringLiteral("Reset switch held %1 s: network reset")
                                  .arg(Util::FrontPanel::kResetHoldMs / 1000));
        frontPanel.indicateReset();

        QString resetError;
        if (!apiServer.resetNetwork(QStringLiteral("reset switch"), resetError))
            frontPanel.endReset();
    });
    frontPanel.start();

#ifdef SR_TEST_MODE
    //-----------------------------------------------------------------//
    // Production test (TEST MODE, cmake -DSR_TEST_MODE=ON): TCP 5000 on
    // the service port. RSTF is the web's factory reset, same condition.
    //-----------------------------------------------------------------//
    TestMode::TestModeServer testModeServer(&frontPanel, [&](QString &error) {
        if (pollingManager.isRunning()) {
            error = QStringLiteral("polling is running");
            return false;
        }
        int ended = 0;
        return apiServer.factoryReset(QStringLiteral("test mode"), QString(), ended, error);
    });
    QString testModeError;
    if (!testModeServer.start(testModeError))
        Util::Logger::error(testModeError);
#endif

    const int result = app.exec();

    //-----------------------------------------------------------//
    // Orderly stop: close the trend file, stop serving Modbus and
    // polling, then flush the log queue last so every message above
    // reaches the log database.
    //-----------------------------------------------------------//
    frontPanel.stop();
    trendFileRecorder.stop();
    modbusTcpServer.stop();
    pollingManager.stop();
    Util::Logger::info(QStringLiteral("Application stopped."));
    Util::Logger::shutdown();

    return result;
}
