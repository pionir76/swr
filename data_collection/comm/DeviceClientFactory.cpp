#include "DeviceClientFactory.h"

#include "modbus/ModbusRTUClient.h"
#include "modbus/ModbusASCIIClient.h"
#include "modbus/ModbusTCPClient.h"
#include "pclink/PcLinkClient.h"
#include "pclink/PcLinkSumTCPClient.h"

namespace DataCollection {
namespace Comm {

std::unique_ptr<IDeviceClient> createDeviceClient(const Model::DeviceConnection &connection, SerialBus *bus)
{
    // A serial protocol needs the bus, and a TCP protocol must not hold the bus
    // worker. A mismatch (an old DB row the API now rejects) gets no client, so
    // the device reports "not initialized" instead of crashing or blocking the bus.
    const bool serial = (bus != nullptr);
    if (!Model::protocolAllowedOn(connection.protocol, serial ? Model::DeviceConnection::ConnectionType::Serial
                                                              : Model::DeviceConnection::ConnectionType::Tcp))
        return nullptr;

    switch (connection.protocol) {

    case Model::DeviceConnection::Protocol::ModbusRtu:
        return std::make_unique<ModbusRTUClient>(connection, *bus);

    case Model::DeviceConnection::Protocol::ModbusAscii:
        return std::make_unique<ModbusASCIIClient>(connection, *bus);

    case Model::DeviceConnection::Protocol::ModbusTcp:
        return std::make_unique<ModbusTCPClient>(connection);

    case Model::DeviceConnection::Protocol::PcLink:
        return std::make_unique<PcLinkClient>(connection, *bus, false);

    case Model::DeviceConnection::Protocol::PcLinkSum:
        if (serial)
            return std::make_unique<PcLinkClient>(connection, *bus, true);
        return std::make_unique<PcLinkSumTCPClient>(connection);

    default:
        return nullptr;
    }
}

} // namespace Comm
} // namespace DataCollection
