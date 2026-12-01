#include "ModbusRTUClient.h"

#include <QElapsedTimer>

static constexpr int kInterFrameGapMs  = 20;   // next frame to the same slave
static constexpr int kSlaveChangeGapMs = 100;  // first frame to a slave after another slave's exchange

namespace DataCollection {
namespace Comm {

ModbusRTUClient::ModbusRTUClient(const Model::DeviceConnection &connection, SerialBus &bus)
    : m_connection(connection)
    , m_bus(bus)
{}

bool ModbusRTUClient::readWordArea(quint8 fc,int address, 
                                int count,
                                QVector<quint16> &out, 
                                QString &error)
{
    if (!m_bus.isOpen()) {
        m_lastError = QStringLiteral("RTU: serial bus not open"); m_silent = true;
        error = m_lastError;
        return false;
    }

    QByteArray response;
    if (!sendRequest(buildReadRequest(fc, address, count), response, error))
        return false;
    if (!verifyResponse(response, fc, count * 2, error))
        return false;

    out.clear();
    out.reserve(count);
    for (int i = 0; i < count; ++i) {
        const quint8 hi = static_cast<quint8>(response.at(3 + i * 2));
        const quint8 lo = static_cast<quint8>(response.at(4 + i * 2));
        out.append((hi << 8) | lo);
    }
    return true;
}

bool ModbusRTUClient::readBitArea(quint8 fc,int address, 
                               int count,
                               QVector<bool> &out, 
                               QString &error)
{
    if (!m_bus.isOpen()) {
        m_lastError = QStringLiteral("RTU: serial bus not open"); m_silent = true;
        error = m_lastError;
        return false;
    }

    QByteArray response;
    if (!sendRequest(buildReadRequest(fc, address, count), response, error))
        return false;
    if (!verifyResponse(response, fc, (count + 7) / 8, error))
        return false;

    out.clear();
    out.reserve(count);
    for (int i = 0; i < count; ++i) {
        const quint8 value = static_cast<quint8>(response.at(3 + (i / 8)));
        out.append((value >> (i % 8)) & 0x01);
    }
    return true;
}

bool ModbusRTUClient::writeWords(int address, 
                                 const QVector<quint16> &values, 
                                 QString &error)
{
    if (!m_bus.isOpen()) {
        m_lastError = QStringLiteral("RTU: serial bus not open"); m_silent = true;
        error = m_lastError;
        return false;
    }

    QByteArray request;
    quint8 expectedFc;
    if (values.size() == 1) {
        request    = buildWriteSingleRegisterRequest(address, values.first());
        expectedFc = 0x06;
    } else {
        request    = buildWriteMultipleRegistersRequest(address, values);
        expectedFc = 0x10;
    }

    QByteArray response;
    if (!sendRequest(request, response, error))
        return false;
    return verifyResponse(response, expectedFc, 4, error);
}

bool ModbusRTUClient::writeBits(int address, 
                                const QVector<bool> &values, 
                                QString &error)
{
    if (!m_bus.isOpen()) {
        m_lastError = QStringLiteral("RTU: serial bus not open"); m_silent = true;
        error = m_lastError;
        return false;
    }

    QByteArray request;
    quint8 expectedFc;
    if (values.size() == 1) {
        request    = buildWriteSingleCoilRequest(address, values.first());
        expectedFc = 0x05;
    } else {
        request    = buildWriteMultipleCoilsRequest(address, values);
        expectedFc = 0x0F;
    }

    QByteArray response;
    if (!sendRequest(request, response, error))
        return false;
    return verifyResponse(response, expectedFc, 4, error);
}

QString ModbusRTUClient::errorString() const
{
    return m_lastError;
}

QByteArray ModbusRTUClient::buildReadRequest(quint8 functionCode, int startAddress, int quantity) const
{
    QByteArray frame;
    frame.append(static_cast<char>(m_connection.slaveId));
    frame.append(static_cast<char>(functionCode));
    frame.append(static_cast<char>((startAddress >> 8) & 0xFF));
    frame.append(static_cast<char>(startAddress & 0xFF));
    frame.append(static_cast<char>((quantity >> 8) & 0xFF));
    frame.append(static_cast<char>(quantity & 0xFF));

    const quint16 crc = crc16(frame);
    frame.append(static_cast<char>(crc & 0xFF));
    frame.append(static_cast<char>((crc >> 8) & 0xFF));
    return frame;
}

QByteArray ModbusRTUClient::buildWriteSingleCoilRequest(int address, bool value) const
{
    QByteArray frame;
    frame.append(static_cast<char>(m_connection.slaveId));
    frame.append(static_cast<char>(0x05));
    frame.append(static_cast<char>((address >> 8) & 0xFF));
    frame.append(static_cast<char>(address & 0xFF));
    frame.append(static_cast<char>(value ? 0xFF : 0x00));
    frame.append(static_cast<char>(0x00));

    const quint16 crc = crc16(frame);
    frame.append(static_cast<char>(crc & 0xFF));
    frame.append(static_cast<char>((crc >> 8) & 0xFF));
    return frame;
}

QByteArray ModbusRTUClient::buildWriteSingleRegisterRequest(int address, quint16 value) const
{
    QByteArray frame;
    frame.append(static_cast<char>(m_connection.slaveId));
    frame.append(static_cast<char>(0x06));
    frame.append(static_cast<char>((address >> 8) & 0xFF));
    frame.append(static_cast<char>(address & 0xFF));
    frame.append(static_cast<char>((value >> 8) & 0xFF));
    frame.append(static_cast<char>(value & 0xFF));

    const quint16 crc = crc16(frame);
    frame.append(static_cast<char>(crc & 0xFF));
    frame.append(static_cast<char>((crc >> 8) & 0xFF));
    return frame;
}

QByteArray ModbusRTUClient::buildWriteMultipleCoilsRequest(int startAddress, const QVector<bool> &values) const
{
    const QByteArray packed  = packCoils(values);
    const int        quantity = values.size();
    QByteArray frame;
    frame.append(static_cast<char>(m_connection.slaveId));
    frame.append(static_cast<char>(0x0F));
    frame.append(static_cast<char>((startAddress >> 8) & 0xFF));
    frame.append(static_cast<char>(startAddress & 0xFF));
    frame.append(static_cast<char>((quantity >> 8) & 0xFF));
    frame.append(static_cast<char>(quantity & 0xFF));
    frame.append(static_cast<char>(packed.size()));
    frame.append(packed);

    const quint16 crc = crc16(frame);
    frame.append(static_cast<char>(crc & 0xFF));
    frame.append(static_cast<char>((crc >> 8) & 0xFF));
    return frame;
}

QByteArray ModbusRTUClient::buildWriteMultipleRegistersRequest(int startAddress, const QVector<quint16> &values) const
{
    const int quantity = values.size();
    QByteArray frame;
    frame.append(static_cast<char>(m_connection.slaveId));
    frame.append(static_cast<char>(0x10));
    frame.append(static_cast<char>((startAddress >> 8) & 0xFF));
    frame.append(static_cast<char>(startAddress & 0xFF));
    frame.append(static_cast<char>((quantity >> 8) & 0xFF));
    frame.append(static_cast<char>(quantity & 0xFF));
    frame.append(static_cast<char>(quantity * 2));
    for (quint16 v : values) {
        frame.append(static_cast<char>((v >> 8) & 0xFF));
        frame.append(static_cast<char>(v & 0xFF));
    }

    const quint16 crc = crc16(frame);
    frame.append(static_cast<char>(crc & 0xFF));
    frame.append(static_cast<char>((crc >> 8) & 0xFF));
    return frame;
}

quint16 ModbusRTUClient::crc16(const QByteArray &data)
{
    quint16 crc = 0xFFFF;
    for (auto byte : data) {
        crc ^= static_cast<quint8>(byte);
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 0x0001) { crc >>= 1; crc ^= 0xA001; }
            else               { crc >>= 1; }
        }
    }
    return crc;
}

QByteArray ModbusRTUClient::packCoils(const QVector<bool> &values)
{
    QByteArray packed((values.size() + 7) / 8, 0);
    for (int i = 0; i < values.size(); ++i) {
        if (values.at(i))
            packed[i / 8] |= static_cast<char>(1 << (i % 8));
    }
    return packed;
}

bool ModbusRTUClient::sendRequest(const QByteArray &request,
                                  QByteArray &response,
                                  QString &error)
{
    //-----------------------------------------------------------//
    // Back-to-back frames (sent 0ms after the previous response) were
    // missed by some slaves, so keep a short silent gap between frames.
    // NOVA ST570 still missed about 0.1% of the first requests sent 20ms
    // after another slave's response (never its later requests), so the
    // gap is longer when the bus changes hands.
    //-----------------------------------------------------------//
    m_bus.waitForIdle(m_bus.lastPeer() == this ? kInterFrameGapMs : kSlaveChangeGapMs);
    m_bus.clearBuffers();
    m_silent = false;

    const qint64 written = m_bus.write(request);
    if (written != request.size() ||
        !m_bus.waitForBytesWritten(m_connection.timeoutMs > 0 ? m_connection.timeoutMs : 1000)) {
        m_bus.markIdle(this);
        m_lastError = QStringLiteral("RTU write failed: %1").arg(m_bus.errorString()); m_silent = true;
        error = m_lastError;
        return false;
    }

    if (!m_bus.waitForReadyRead(m_connection.timeoutMs > 0 ? m_connection.timeoutMs : 3000)) {
        m_bus.markIdle(this);
        m_lastError = QStringLiteral("RTU timeout waiting for response"); m_silent = true;
        error = m_lastError;
        return false;
    }

    response = m_bus.readAll();

    //-----------------------------------------------------------//
    // The frame length follows from the function code, so stop as soon
    // as the frame is complete instead of waiting for 200ms of silence:
    //   exception (FC | 0x80)  : slave, fc, code, crc(2)        = 5
    //   read  FC 01/02/03/04   : slave, fc, count, data, crc(2) = 5 + count
    //   write FC 05/06/0F/10   : slave, fc, addr(2), val(2), crc(2) = 8
    // Unknown function codes keep the old silence-based read.
    //-----------------------------------------------------------//
    auto frameLength = [&response]() -> int {
        if (response.size() < 2)
            return 2;
        const quint8 fc = static_cast<quint8>(response.at(1));
        if (fc & 0x80)
            return 5;
        switch (fc) {
        case 0x01: case 0x02: case 0x03: case 0x04:
            return response.size() < 3 ? 3 : 5 + static_cast<quint8>(response.at(2));
        case 0x05: case 0x06: case 0x0F: case 0x10:
            return 8;
        default:
            return -1;
        }
    };

    const int timeoutMs = m_connection.timeoutMs > 0 ? m_connection.timeoutMs : 3000;
    QElapsedTimer elapsed;
    elapsed.start();

    for (int expected = frameLength(); expected >= 0 && response.size() < expected; expected = frameLength()) {
        const int remaining = timeoutMs - static_cast<int>(elapsed.elapsed());
        if (remaining <= 0 || !m_bus.waitForReadyRead(remaining))
            break;
        response.append(m_bus.readAll());
    }

    if (frameLength() < 0)
        response.append(m_bus.readUntilSilence(200, timeoutMs - static_cast<int>(elapsed.elapsed())));

    m_bus.markIdle(this);
    return true;
}


//--------------------------------------------------------------------//
// RTU response format:
// ┌──────────┬──────────┬──────────────┬──────┬──────┐
// │ SlaveID  │    FC    │     Data     │ CRC  │ CRC  │
// │  1 byte  │  1 byte  │   N bytes    │ Low  │ High │
// │ payload  │ payload  │   payload    │      │      │
// └──────────┴──────────┴──────────────┴──────┴──────┘
// response[0]  [1]        [2..]    [size-2] [size-1]
// ←──────────── payload ──────────→←── CRC ──→
//--------------------------------------------------------------------//
bool ModbusRTUClient::verifyResponse(const QByteArray &response,
                                     quint8 expectedFunction,
                                     int expectedDataBytes,
                                     QString &error) const
{
    //---------------------------------------------------------------------//
    // Check if the response is long enough to contain the minimum required fields
    //---------------------------------------------------------------------//
    if (response.size() < 5) {
        m_lastError = QStringLiteral("RTU response too short");
        error = m_lastError;
        return false;
    }

    //---------------------------------------------------------------------//
    // Verify CRC
    //---------------------------------------------------------------------//
    const int     frameSize   = response.size();
    const quint16 receivedCrc = static_cast<quint8>(response.at(frameSize - 2)) |
                               (static_cast<quint8>(response.at(frameSize - 1)) << 8);
    const QByteArray payload  = response.left(frameSize - 2);

    if (crc16(payload) != receivedCrc) {
        m_lastError = QStringLiteral("RTU CRC mismatch");
        error = m_lastError;
        return false;
    }

    //---------------------------------------------------------------------//
    // verify slave ID matches the requested device
    //---------------------------------------------------------------------//
    if (static_cast<quint8>(payload.at(0)) != static_cast<quint8>(m_connection.slaveId)) {
        m_lastError =
            QStringLiteral("RTU slave ID mismatch (expected %1, got %2)")
                .arg(m_connection.slaveId)
                .arg(static_cast<quint8>(payload.at(0)));
        error = m_lastError;
        return false;
    }

    //---------------------------------------------------------------------//
    // Modbus exception response: Sender FC | 0x80, Exception Code
    // e.g., if the request FC is 0x03, the exception response FC will be 0x83, 
    // followed by the exception code. 
    // FC = 0x03  →  error response FC = 0x83
    // FC = 0x06  →  error response FC = 0x86
    //---------------------------------------------------------------------//
    const quint8 functionCode = static_cast<quint8>(payload.at(1));
    if (functionCode == static_cast<quint8>(expectedFunction | 0x80)) {

        // Exception Code : responsePdu[2]
        // 0x01	Illegal Function
        // 0x02	Illegal Data Address
        // 0x03	Illegal Data Value
        // 0x04	Slave Device Failure
        const quint8 exceptionCode = static_cast<quint8>(payload.at(2));
        m_lastError =
            QStringLiteral("Modbus exception %1").arg(exceptionCode);
        error = m_lastError;
        return false;
    }

    if (functionCode != expectedFunction) {
        m_lastError = QStringLiteral("RTU function code mismatch");
        error = m_lastError;
        return false;
    }

    //---------------------------------------------------------------------//
    // Check the byte count for read functions (0x01, 0x03) 
    // or the response length for write functions
    //---------------------------------------------------------------------//
    if (expectedFunction >= 0x01 && expectedFunction <= 0x04) {
        if (static_cast<quint8>(payload.at(2)) != expectedDataBytes) {
            m_lastError = QStringLiteral("RTU byte count mismatch");
            error = m_lastError;
            return false;
        }
        //---------------------------------------------------------------------//
        // verify actual buffer holds enough bytes beyond the header
        //---------------------------------------------------------------------//
        if (payload.size() < 3 + expectedDataBytes) {
            m_lastError = QStringLiteral("RTU response buffer too short");
            error = m_lastError;
            return false;
        }
    } else if (expectedDataBytes >= 0 && (payload.size() - 2) != expectedDataBytes) {
        m_lastError = QStringLiteral("RTU response length mismatch");
        error = m_lastError;
        return false;
    }

    return true;
}

} // namespace Comm
} // namespace DataCollection
