#pragma once

#include "../IDeviceClient.h"
#include "../../model/DeviceModels.h"

#include <QTcpSocket>

namespace DataCollection {
namespace Comm {

class ModbusTCPClient : public IDeviceClient {

public:
    explicit ModbusTCPClient(const Model::DeviceConnection &connection);
    ~ModbusTCPClient() override;

    bool connect() override;
    void disconnect() override;
    bool isConnected() const override;

    bool readWords(int address, int count, QVector<quint16> &out, QString &error) override
    { return readWordArea(0x03, address, count, out, error); }
    bool readInputWords(int address, int count, QVector<quint16> &out, QString &error) override
    { return readWordArea(0x04, address, count, out, error); }

    bool readBits(int address, int count, QVector<bool> &out, QString &error) override
    { return readBitArea(0x01, address, count, out, error); }
    bool readInputBits(int address, int count, QVector<bool> &out, QString &error) override
    { return readBitArea(0x02, address, count, out, error); }

    // writeWords: single value uses FC06, multiple uses FC10
    bool writeWords(int address,
                    const QVector<quint16> &values,
                    QString &error) override;

    // writeBits: single value uses FC05, multiple uses FC0F
    bool writeBits(int address,
                   const QVector<bool> &values,
                   QString &error) override;

    QString errorString() const override;

private:
    // fc: 0x03 holding registers / 0x04 input registers
    bool readWordArea(quint8 fc, int address, int count, QVector<quint16> &out, QString &error);
    // fc: 0x01 coils / 0x02 discrete inputs
    bool readBitArea(quint8 fc, int address, int count, QVector<bool> &out, QString &error);
    QByteArray buildTcpRequest(quint8 functionCode,
                               int startAddress,
                               int quantityOrValue,
                               const QVector<bool> *coils,
                               const QVector<quint16> *registers);

    static QByteArray packCoils(const QVector<bool> &values);
    bool sendRequest(const QByteArray &request, QByteArray &response, QString &error);
    bool verifyResponse(const QByteArray &response,
                        quint8 expectedFunction,
                        int expectedDataBytes,
                        QString &error) const;


    Model::DeviceConnection m_connection;
    QTcpSocket m_socket;
    quint16 m_transactionId = 1;
    mutable QString m_lastError;
};

} // namespace Comm
} // namespace DataCollection
