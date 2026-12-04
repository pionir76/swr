#pragma once

#include "../IDeviceClient.h"
#include "../SerialBus.h"
#include "../../model/DeviceModels.h"

#include <QVector>
#include <QString>

namespace DataCollection {
namespace Comm {

// Samwontech PC-Link over RS-485, with or without SUM (PcLinkFrame.h).
// Sequential word read (RSD) and write (WSD) only; no bit operations.
class PcLinkClient : public IDeviceClient {
public:
    PcLinkClient(const Model::DeviceConnection &connection, SerialBus &bus, bool withSum);
    ~PcLinkClient() override = default;

    // The worker owns the shared bus; a client can only report that it is closed.
    bool connect() override;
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
    bool busOpen(QString &error);
    bool sendRequest(const QByteArray &request, QByteArray &reply, QString &error);
    bool failed(const QString &message, QString &error);

    Model::DeviceConnection m_connection;
    SerialBus &m_bus;
    bool       m_withSum;
    QString    m_lastError;
};

} // namespace Comm
} // namespace DataCollection
