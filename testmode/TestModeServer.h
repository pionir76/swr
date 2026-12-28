#pragma once

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QSerialPort>
#include <QTimer>
#include <functional>

class QTcpServer;
class QTcpSocket;

namespace Util { class FrontPanel; }

namespace TestMode {

//---------------------------------------------------------------------------//
// Production test (TEST MODE): document/SWR100_testmode_spec_v0.1_261223.pdf
//
// The production test PC connects to TCP 5000 on the service port and
// speaks the existing calibration frames (PC-Link SUM, station 01); this
// answers them as the spec's frame table says, character for character.
//
//   - Frames are ignored (no answer) until TSTS. Frames for another station,
//     with a wrong SUM or not in the table are ignored too.
//   - Test mode lives only in memory: a reboot or restart always starts
//     outside it. Losing the connection ends it (same as TSTE).
//   - One connection: a new one replaces the old. Connections that do not
//     arrive on the service port are closed at once.
//   - Nothing else is stopped: the test runs on a factory-reset device (no
//     devices, so polling does not hold the RS-485 port).
//
// Used once per device at the factory, so it is kept simple: the checks
// (COMS, COME, time write) wait for their answer on the main thread, at
// most ~2 s. With no connection it only listens.
//---------------------------------------------------------------------------//
class TestModeServer : public QObject
{
    Q_OBJECT
public:
    static constexpr quint16 kPort = 5000;

    // RSTF: the web's factory reset, which reboots on success
    using FactoryReset = std::function<bool(QString &error)>;

    TestModeServer(Util::FrontPanel *panel, FactoryReset factoryReset, QObject *parent = nullptr);
    ~TestModeServer() override;

    bool start(QString &error);

private:
    void onNewConnection();
    void onReadyRead();
    void onDisconnected();

    void handle(const QByteArray &content);
    void reply(const QByteArray &content);
    void leave(const QString &why);

    bool checkSerial();
    bool checkEthernet();
    static bool checkMac();
    bool writeTime(const QByteArray &content);
    static QByteArray readTime();

    bool openSerial();
    void sendLampProbe();

    Util::FrontPanel  *m_panel;
    FactoryReset       m_factoryReset;
    QTcpServer        *m_server;
    QPointer<QTcpSocket> m_client;
    QByteArray         m_buffer;
    bool               m_active = false;

    QSerialPort        m_serial;
    QTimer             m_lampProbe;   // LEDS: RS-485 frames so the serial lamp blinks
};

} // namespace TestMode
