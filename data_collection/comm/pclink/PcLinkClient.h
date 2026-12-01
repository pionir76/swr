#pragma once

#include "../IDeviceClient.h"
#include "../SerialBus.h"
#include "../../model/DeviceModels.h"

#include <QVector>
#include <QString>

namespace DataCollection {
namespace Comm {

// Samwontech PCLink ASCII protocol client.
// Supports word-register read/write only; bit operations are not available.
class PcLinkClient : public IDeviceClient {
public:
    explicit PcLinkClient(const Model::DeviceConnection &connection, SerialBus &bus);
    ~PcLinkClient() override = default;

    // The worker owns the shared bus; a client can only report that it is closed.
    bool connect() override
    {
        if (m_bus.isOpen())
            return true;
        m_lastError = QStringLiteral("PCLink: serial bus not open");
        m_silent = true;
        return false;
    }
    void disconnect() override { }
    bool isConnected() const override { return m_bus.isOpen(); }

    bool readWords(int address, int count,
                   QVector<quint16> &out, QString &error) override;

    bool writeWords(int address,
                    const QVector<quint16> &values, QString &error) override;

    bool readBits(int address, int count,
                  QVector<bool> &out, QString &error) override;

    bool writeBits(int address,
                   const QVector<bool> &values, QString &error) override;

    QString errorString() const override;

private:
    QByteArray buildReadFrame(int address, int count) const;
    QByteArray buildWriteFrame(int address, const QVector<quint16> &values) const;
    bool parseReadResponse(const QByteArray &response, int expectedCount,
                           QVector<quint16> &out, QString &error) const;
    bool parseWriteResponse(const QByteArray &response, QString &error) const;
    bool sendRequest(const QByteArray &request, QByteArray &response, QString &error);
    static QByteArray checksum(const QByteArray &data);

    Model::DeviceConnection m_connection;
    SerialBus &m_bus;
    QString    m_lastError;
};

} // namespace Comm
} // namespace DataCollection
