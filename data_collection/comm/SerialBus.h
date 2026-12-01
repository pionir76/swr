#pragma once

#include "../../config/AppConfig.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QSerialPort>
#include <QString>

namespace DataCollection {
namespace Comm {

class SerialBus {
public:
    explicit SerialBus(const Rs485Config &cfg);

    bool open(QString &error);
    void close();
    bool isOpen() const;

    void       clearBuffers();
    qint64     write(const QByteArray &data);
    bool       waitForBytesWritten(int timeoutMs);
    bool       waitForReadyRead(int timeoutMs);
    QByteArray readAll();
    // Reads until silenceMs pass with no new data, but for at most maxMs in total.
    QByteArray readUntilSilence(int silenceMs, int maxMs);
    QString    errorString() const;
    // True after an error that leaves the port unusable (device gone, I/O
    // failure); the caller closes the bus and opens it again later.
    bool       hasFatalError() const;

    // Modbus RTU needs a silent interval between frames on the shared bus.
    // peer identifies who just used the bus, so a client can tell whether
    // the previous exchange was with another slave.
    void        markIdle(const void *peer);  // a request/response exchange just ended
    void        waitForIdle(int minGapMs);   // block until the bus has been quiet for minGapMs
    const void *lastPeer() const { return m_lastPeer; }

private:
    QSerialPort   m_port;
    QElapsedTimer m_idleSince;
    const void   *m_lastPeer = nullptr;
};

} // namespace Comm
} // namespace DataCollection
