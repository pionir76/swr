#include "ModbusTcpServer.h"

#include <QModbusTcpServer>
#include <QModbusDataUnit>
#include <QDateTime>
#include <QtNetwork/QTcpSocket>
#include <QtCore/QSet>

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include "../data_collection/store/RegisterTable.h"
#include "../data_collection/store/DeviceList.h"
#include "../data_collection/model/DeviceModels.h"
#include "../data_collection/model/UnifiedRegister.h"
#include "../utils/Logger.h"

namespace ModbusServer {

// ---------------------------------------------------------------------------
// Internal subclass of QModbusTcpServer to override readData() for unifiedAddress mapping.
// Implements QModbusTcpConnectionObserver to track connected clients.
// ---------------------------------------------------------------------------
class ModbusServerImpl : public QModbusTcpServer,
                         public QModbusTcpConnectionObserver
{
    Q_OBJECT
public:
    explicit ModbusServerImpl(QObject *parent = nullptr)
        : QModbusTcpServer(parent) {}

    std::function<quint16(int)> readFn;  // addr(=unifiedAddress) → raw quint16
    std::function<bool(const QModbusDataUnit &)> writeFn;
    std::function<void()> activityFn;   // once per read or write request

    bool readData(QModbusDataUnit *unit) const override
    {
        if (!unit || !readFn) return false;
        if (activityFn) activityFn();
        for (int i = 0; i < static_cast<int>(unit->valueCount()); ++i)
            unit->setValue(i, readFn(unit->startAddress() + i));
        return true;
    }

    //-----------------------------------------------------------//
    // Writes are forwarded from here, not from dataWritten: data() goes
    // through readData() and returns the live device value instead of the
    // written one, and Qt suppresses dataWritten when the value is unchanged.
    // Returning false makes Qt answer with exception 0x04.
    //-----------------------------------------------------------//
    bool writeData(const QModbusDataUnit &unit) override
    {
        if (activityFn) activityFn();
        return writeFn ? writeFn(unit) : false;
    }

    //-----------------------------------------------------------//
    // At most SR_MAX_MODBUS_CLIENTS masters at a time; a further one is
    // refused (Qt closes the socket when this returns false).
    // Keepalive drops a master that vanished without closing (power
    // loss, cable pulled) after about 90 s, so it does not hold a place:
    // idle 60 s, then 3 probes 10 s apart.
    //-----------------------------------------------------------//
    bool acceptNewConnection(QTcpSocket *newClient) override
    {
        if (m_clients.size() >= SR_MAX_MODBUS_CLIENTS) {
            emit clientRefused(newClient->peerAddress().toString());
            return false;
        }

        newClient->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
        const qintptr fd = newClient->socketDescriptor();
        if (fd >= 0) {
            const int idle = 60, interval = 10, count = 3;
            ::setsockopt(int(fd), IPPROTO_TCP, TCP_KEEPIDLE,  &idle,     sizeof idle);
            ::setsockopt(int(fd), IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof interval);
            ::setsockopt(int(fd), IPPROTO_TCP, TCP_KEEPCNT,   &count,    sizeof count);
        }

        m_clients.insert(newClient);
        emit clientConnected(newClient->peerAddress().toString());
        return true;
    }

    void removeClient(QTcpSocket *socket)
    {
        m_clients.remove(socket);
    }

    int connectionCount() const { return m_clients.size(); }

    QStringList connectedIps() const
    {
        QStringList ips;
        for (const QTcpSocket *s : m_clients)
            ips.append(s->peerAddress().toString());
        return ips;
    }

signals:
    void clientConnected(const QString &ip);
    void clientRefused(const QString &ip);

private:
    QSet<QTcpSocket *> m_clients;
};

// ---------------------------------------------------------------------------
// ModbusTcpServer
// ---------------------------------------------------------------------------
ModbusTcpServer::ModbusTcpServer(
    std::shared_ptr<DataCollection::Store::RegisterTable> registerTable,
    std::shared_ptr<DataCollection::Store::DeviceList>    deviceList,
    QObject *parent)
    : QObject(parent)
    , m_registerTable(std::move(registerTable))
    , m_deviceList(std::move(deviceList))
{
}

ModbusTcpServer::~ModbusTcpServer()
{
    stop();
}

bool ModbusTcpServer::start(quint16 port, int slaveId, QString &error)
{
    if (m_server) {
        error = QStringLiteral("Modbus server is already running");
        return false;
    }

    auto *server = new ModbusServerImpl(this);

    //---------------------------------------------------------------------------//
    // addr(=unifiedAddress) → quint16 raw value
    //   Coil/DiscreteInput : rawCoils[0]    → false=0x0000 / true=0x0001
    //   HoldingRegister/InputRegister : rawRegisters[0]
    //---------------------------------------------------------------------------//
    server->readFn = [this](int addr) -> quint16 {
        using RT = DataCollection::Model::RegisterType;
        const auto state = m_registerTable->state(addr);
        if (state.config.unifiedAddress < 0)
            return 0;
        if (state.config.type == RT::Coil || state.config.type == RT::DiscreteInput)
            return (!state.rawCoils.isEmpty() && state.rawCoils.first()) ? 0x0001 : 0x0000;
        return state.rawRegisters.isEmpty() ? 0 : state.rawRegisters.first();
    };

    //---------------------------------------------------------------------------//
    // HoldingRegister block over every address a register can take (0 ~ 65534).
    // readFn looks each address up at request time, so registers added,
    // moved or deleted after start are served without rebuilding the map;
    // an address with no register reads 0.
    //---------------------------------------------------------------------------//
    QModbusDataUnitMap regMap;
    regMap.insert(QModbusDataUnit::HoldingRegisters,
                  { QModbusDataUnit::HoldingRegisters, 0,
                    static_cast<quint16>(DataCollection::Model::kManualUnifiedIdMax + 1) });
    server->setMap(regMap);

    server->setServerAddress(slaveId);
    server->setConnectionParameter(QModbusDevice::NetworkPortParameter,    port);
    server->setConnectionParameter(QModbusDevice::NetworkAddressParameter, QStringLiteral("0.0.0.0"));

    server->writeFn = [this](const QModbusDataUnit &unit) { return forwardWrite(unit); };
    server->activityFn = [this]() { emit requestServed(); };

    connect(server, &QModbusDevice::errorOccurred,
            this, [this, server](QModbusDevice::Error) {
                emit serverError(server->errorString());
            });

    //---------------------------------------------------------------------------//
    // Track connected clients via QModbusTcpConnectionObserver.
    // acceptNewConnection() fires on connect, modbusClientDisconnected on disconnect.
    //---------------------------------------------------------------------------//
    connect(server, &ModbusServerImpl::clientConnected,
            this, [this](const QString &ip) {
                emit clientConnected(ip);
                emit connectionCountChanged(connectionCount());
            });

    connect(server, &QModbusTcpServer::modbusClientDisconnected,
            this, [this, server](QTcpSocket *socket) {
                const QString ip = socket->peerAddress().toString();
                server->removeClient(socket);
                emit clientDisconnected(ip);
                emit connectionCountChanged(connectionCount());
            });

    connect(server, &ModbusServerImpl::clientRefused,
            this, [this](const QString &ip) {
                emit clientRefused(ip);
                ++m_refusedSinceLog;
                const qint64 now = QDateTime::currentMSecsSinceEpoch();
                if (now - m_lastRefusalLogMs >= 60000) {
                    Util::Logger::warning(
                        QStringLiteral("Modbus TCP connection from %1 refused: %2 masters already connected "
                                       "(max %2); %3 refused in the last minute")
                            .arg(ip).arg(SR_MAX_MODBUS_CLIENTS).arg(m_refusedSinceLog));
                    m_lastRefusalLogMs = now;
                    m_refusedSinceLog  = 0;
                }
            });

    server->installConnectionObserver(server);

    if (!server->connectDevice()) {
        error = server->errorString();
        delete server;
        return false;
    }

    m_server  = server;
    m_port    = port;
    m_slaveId = slaveId;
    return true;
}

void ModbusTcpServer::stop()
{
    if (!m_server) return;
    m_server->disconnectDevice();
    delete m_server;
    m_server = nullptr;
}

bool ModbusTcpServer::isRunning() const
{
    return m_server && m_server->state() == QModbusDevice::ConnectedState;
}

quint16 ModbusTcpServer::port()    const { return m_port; }
int     ModbusTcpServer::slaveId() const { return m_slaveId; }

int ModbusTcpServer::connectionCount() const
{
    if (!m_server) return 0;
    return static_cast<ModbusServerImpl *>(m_server)->connectionCount();
}

QStringList ModbusTcpServer::connectedClients() const
{
    if (!m_server) return {};
    return static_cast<ModbusServerImpl *>(m_server)->connectedIps();
}

bool ModbusTcpServer::forwardWrite(const QModbusDataUnit &unit)
{
    const int count = static_cast<int>(unit.valueCount());

    QList<DataCollection::Model::RegisterConfig> configs;
    configs.reserve(count);

    //-----------------------------------------------------------//
    // Reject the whole request if any target cannot take the value,
    // so a multi-register write is never applied partially:
    //  - read-only, or on a disabled device
    //  - an input register or discrete input (Modbus cannot write them)
    //  - a register longer than one word or bit (one address carries
    //    only its first word, so the rest of the value is missing)
    //  - a coil given anything but 0 or 1
    // Unmapped addresses are ignored, as before.
    //-----------------------------------------------------------//
    // With polling stopped nothing would carry the write to a device.
    if (!m_deviceList->acceptingWrites())
        return false;

    using RT = DataCollection::Model::RegisterType;
    for (int i = 0; i < count; ++i) {
        bool found = false;
        const auto config = m_deviceList->findByUnifiedAddress(unit.startAddress() + i, found);
        if (found) {
            const bool writable = !config.readOnly
                && m_deviceList->isEnabled(config.deviceId)
                && config.length == 1
                && ((config.type == RT::Coil && unit.value(i) <= 1)
                    || config.type == RT::HoldingRegister);
            if (!writable)
                return false;
        }
        configs.append(found ? config : DataCollection::Model::RegisterConfig{});
    }

    for (int i = 0; i < count; ++i) {
        const auto &config = configs.at(i);
        if (config.unifiedAddress < 0)
            continue;

        DataCollection::Model::WriteRequest req;
        req.config    = config;
        req.rawValues = { unit.value(i) };
        if (config.type == RT::Coil)
            req.coilValues = { unit.value(i) != 0 };

        m_deviceList->enqueueWrite(config.deviceId, req);
        emit writeRequested(config.unifiedAddress, static_cast<double>(unit.value(i)));
    }
    return true;
}

} // namespace ModbusServer

#include "ModbusTcpServer.moc"
