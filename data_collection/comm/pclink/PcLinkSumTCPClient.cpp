#include "PcLinkSumTCPClient.h"
#include "PcLinkFrame.h"

#include <QAbstractSocket>
#include <QElapsedTimer>

namespace DataCollection {
namespace Comm {

// Frame layout and parsing: PcLinkFrame.h (shared with the RS-485 client).

PcLinkSumTCPClient::PcLinkSumTCPClient(const Model::DeviceConnection &connection)
    : m_connection(connection)
{
}

PcLinkSumTCPClient::~PcLinkSumTCPClient()
{
    disconnect();
}

bool PcLinkSumTCPClient::connect()
{
    if (isConnected()) return true;

    m_socket.connectToHost(m_connection.ipAddress,
                           static_cast<quint16>(m_connection.tcpPort));
    if (!m_socket.waitForConnected(m_connection.timeoutMs)) {
        m_lastError = QStringLiteral("PCLink SUM: connect failed to %1:%2 — %3")
                          .arg(m_connection.ipAddress)
                          .arg(m_connection.tcpPort)
                          .arg(m_socket.errorString()); m_silent = true;
        return false;
    }
    return true;
}

void PcLinkSumTCPClient::disconnect()
{
    if (m_socket.state() == QAbstractSocket::ConnectedState) {
        m_socket.disconnectFromHost();
        m_socket.waitForDisconnected(1000);
    }
}

bool PcLinkSumTCPClient::isConnected() const
{
    return m_socket.state() == QAbstractSocket::ConnectedState;
}

bool PcLinkSumTCPClient::readWords(int address, int count,
                                    QVector<quint16> &out, QString &error)
{
    if (!isConnected()) {
        error = m_lastError = QStringLiteral("PCLink SUM: not connected"); m_silent = true;
        return false;
    }

    QByteArray response;
    if (!sendRequest(PcLink::buildReadFrame(m_connection.slaveId, address, count, true), response, error))
        return false;
    if (!PcLink::parseReadReply(response, count, true, out, error)) {
        m_lastError = error;
        return false;
    }
    return true;
}

bool PcLinkSumTCPClient::readBits(int /*address*/, int /*count*/,
                                   QVector<bool> & /*out*/, QString &error)
{
    error = m_lastError = QStringLiteral("PCLink SUM: bit read not supported");
    return false;
}

bool PcLinkSumTCPClient::writeWords(int address,
                                     const QVector<quint16> &values, QString &error)
{
    if (!isConnected()) {
        error = m_lastError = QStringLiteral("PCLink SUM: not connected"); m_silent = true;
        return false;
    }

    QByteArray response;
    if (!sendRequest(PcLink::buildWriteFrame(m_connection.slaveId, address, values, true), response, error))
        return false;
    if (!PcLink::parseWriteReply(response, true, error)) {
        m_lastError = error;
        return false;
    }
    return true;
}

bool PcLinkSumTCPClient::writeBits(int /*address*/,
                                    const QVector<bool> & /*values*/, QString &error)
{
    error = m_lastError = QStringLiteral("PCLink SUM: bit write not supported");
    return false;
}

QString PcLinkSumTCPClient::errorString() const
{
    return m_lastError;
}

// ---------- private I/O ----------

bool PcLinkSumTCPClient::sendRequest(const QByteArray &request,
                                      QByteArray &response, QString &error)
{
    const int timeoutMs = m_connection.timeoutMs > 0 ? m_connection.timeoutMs : 3000;

    // On failure the connection is dropped: a reply that arrives late must not
    // be read as the answer to a later request. The next poll reconnects.
    auto fail = [this, &error](const QString &message) {
        error = m_lastError = message;
        m_socket.abort();
        return false;
    };

    m_silent = false;

    // Bytes left from an earlier exchange belong to no request.
    if (m_socket.bytesAvailable() > 0)
        m_socket.readAll();

    m_socket.write(request);
    if (!m_socket.waitForBytesWritten(timeoutMs)) {
        m_silent = true;
        return fail(QStringLiteral("PCLink SUM: write timeout"));
    }

    //-----------------------------------------------------------//
    // A frame runs from STX to CR LF. Take the first one that comes
    // from this station; anything else is noise or a stray reply.
    // The whole exchange shares one deadline.
    //-----------------------------------------------------------//
    QElapsedTimer elapsed;
    elapsed.start();
    QByteArray buffer;

    for (;;) {
        if (PcLink::takeFrame(buffer, m_connection.slaveId, response))
            return true;

        if (buffer.size() > PcLink::kMaxFrameBytes)
            return fail(QStringLiteral("PCLink SUM: response too long"));

        const int remaining = timeoutMs - static_cast<int>(elapsed.elapsed());
        if (remaining <= 0 || !m_socket.waitForReadyRead(remaining)) {
            m_silent = true;
            return fail(QStringLiteral("PCLink SUM: read timeout"));
        }
        buffer += m_socket.readAll();
    }
}

} // namespace Comm
} // namespace DataCollection
