#include "PcLinkClient.h"
#include "PcLinkFrame.h"

#include <QElapsedTimer>

namespace DataCollection {
namespace Comm {

// Same silent gaps as Modbus RTU on the shared bus (ModbusRTUClient.cpp).
static constexpr int kInterFrameGapMs  = 20;   // next frame to the same device
static constexpr int kSlaveChangeGapMs = 100;  // first frame after another device's exchange

PcLinkClient::PcLinkClient(const Model::DeviceConnection &connection, SerialBus &bus, bool withSum)
    : m_connection(connection)
    , m_bus(bus)
    , m_withSum(withSum)
{}

bool PcLinkClient::connect()
{
    QString ignored;
    return busOpen(ignored);
}

bool PcLinkClient::busOpen(QString &error)
{
    if (m_bus.isOpen())
        return true;
    m_silent = true;
    return failed(QStringLiteral("%1: serial bus not open").arg(PcLink::protocolName(m_withSum)), error);
}

bool PcLinkClient::failed(const QString &message, QString &error)
{
    error = m_lastError = message;
    return false;
}

bool PcLinkClient::readWords(int address, int count, QVector<quint16> &out, QString &error)
{
    if (!busOpen(error))
        return false;

    QByteArray reply;
    if (!sendRequest(PcLink::buildReadFrame(m_connection.slaveId, address, count, m_withSum), reply, error))
        return false;
    if (!PcLink::parseReadReply(reply, count, m_withSum, out, error))
        return failed(error, error);
    return true;
}

bool PcLinkClient::writeWords(int address, const QVector<quint16> &values, QString &error)
{
    if (!busOpen(error))
        return false;

    QByteArray reply;
    if (!sendRequest(PcLink::buildWriteFrame(m_connection.slaveId, address, values, m_withSum), reply, error))
        return false;
    if (!PcLink::parseWriteReply(reply, m_withSum, error))
        return failed(error, error);
    return true;
}

bool PcLinkClient::readBits(int, int, QVector<bool> &, QString &error)
{
    return failed(QStringLiteral("%1: bit read not supported").arg(PcLink::protocolName(m_withSum)), error);
}

bool PcLinkClient::writeBits(int, const QVector<bool> &, QString &error)
{
    return failed(QStringLiteral("%1: bit write not supported").arg(PcLink::protocolName(m_withSum)), error);
}

QString PcLinkClient::errorString() const
{
    return m_lastError;
}

bool PcLinkClient::sendRequest(const QByteArray &request, QByteArray &reply, QString &error)
{
    const QString name = PcLink::protocolName(m_withSum);
    const int timeoutMs = m_connection.timeoutMs > 0 ? m_connection.timeoutMs : 3000;

    m_bus.waitForIdle(m_bus.lastPeer() == this ? kInterFrameGapMs : kSlaveChangeGapMs);
    m_bus.clearBuffers();
    m_silent = false;

    const qint64 written = m_bus.write(request);
    if (written != request.size() || !m_bus.waitForBytesWritten(timeoutMs)) {
        m_bus.markIdle(this);
        m_silent = true;
        return failed(QStringLiteral("%1: write failed: %2").arg(name, m_bus.errorString()), error);
    }

    //-----------------------------------------------------------//
    // The reply ends with CR LF, so stop as soon as a whole frame
    // from this station is in; the exchange shares one deadline.
    //-----------------------------------------------------------//
    QElapsedTimer elapsed;
    elapsed.start();
    QByteArray buffer;
    bool gotBytes = false;

    for (;;) {
        const int remaining = timeoutMs - static_cast<int>(elapsed.elapsed());
        if (remaining <= 0 || !m_bus.waitForReadyRead(remaining)) {
            m_bus.markIdle(this);
            m_silent = !gotBytes;
            return failed(gotBytes ? QStringLiteral("%1: incomplete reply").arg(name)
                                   : QStringLiteral("%1: timeout waiting for reply").arg(name), error);
        }
        const QByteArray chunk = m_bus.readAll();
        gotBytes = gotBytes || !chunk.isEmpty();
        buffer += chunk;

        // A request frame is never its own reply (an echo on the line is skipped).
        while (PcLink::takeFrame(buffer, m_connection.slaveId, reply)) {
            if (reply != request) {
                m_bus.markIdle(this);
                return true;
            }
        }
        if (buffer.size() > PcLink::kMaxFrameBytes) {
            m_bus.markIdle(this);
            return failed(QStringLiteral("%1: reply too long").arg(name), error);
        }
    }
}

} // namespace Comm
} // namespace DataCollection
