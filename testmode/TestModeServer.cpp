#include "TestModeServer.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>

#include <cerrno>
#include <cstring>
#include <ctime>

#include "../config/SystemConfig.h"
#include "../utils/FrontPanel.h"
#include "../utils/Logger.h"
#include "../utils/NetworkPorts.h"

namespace TestMode {

namespace {

constexpr char kStx = '\x02';
constexpr int  kMaxBuffer = 4096;          // no frame is longer; more without CR LF is junk

// Test device A on the field port and the reply wait (spec: 1 s connect + 1 s reply)
const char     kTestDeviceA[] = "192.168.1.160";
constexpr quint16 kTestDevicePort = 5000;
constexpr int  kWaitMs = 1000;

const char     kMacPrefix[] = "98:06:37:7";   // company 28-bit block 98-06-37-7

QByteArray sumOf(const QByteArray &body)
{
    quint8 sum = 0;
    for (const char b : body)
        sum += static_cast<quint8>(b);
    return QByteArray::number(sum, 16).rightJustified(2, '0').toUpper();
}

// body = station + content, e.g. "01TCM,OK"
QByteArray frame(const QByteArray &body)
{
    return kStx + body + sumOf(body) + "\r\n";
}

// Station 01 frame with a good SUM → the text between station and SUM.
bool unwrap(const QByteArray &f, QByteArray &content)
{
    if (f.size() < 8 || f.at(0) != kStx || !f.endsWith("\r\n"))
        return false;
    const QByteArray body = f.mid(1, f.size() - 5);
    if (sumOf(body) != f.mid(f.size() - 4, 2).toUpper() || !body.startsWith("01"))
        return false;
    content = body.mid(2);
    return true;
}

// Takes the next STX ... CR LF out of buffer; false when there is no CR LF yet.
bool takeFrame(QByteArray &buffer, QByteArray &f)
{
    const int end = buffer.indexOf("\r\n");
    if (end < 0) {
        if (buffer.size() > kMaxBuffer)
            buffer.clear();
        return false;
    }
    const int stx = buffer.lastIndexOf(kStx, end);
    f = stx >= 0 ? buffer.mid(stx, end + 2 - stx) : QByteArray();
    buffer.remove(0, end + 2);
    return true;
}

// The test devices' answer counts when it is a whole station-01 frame with a
// good SUM; an RSD,NG answer still proves the line works.
bool hasGoodFrame(QByteArray &buffer)
{
    QByteArray f, content;
    while (takeFrame(buffer, f))
        if (unwrap(f, content))
            return true;
    return false;
}

// Probe frame sent to the test devices: read 1 word from D0001
const QByteArray &probeFrame()
{
    static const QByteArray probe = frame("01RSD,01,0001");
    return probe;
}

QByteArray hex4(int value)
{
    return QByteArray::number(value, 16).rightJustified(4, '0').toUpper();
}

bool onServicePort(const QTcpSocket *socket)
{
    const QHostAddress local = socket->localAddress();
    for (const Util::NetworkPort &port : Util::readNetworkPorts()) {
        if (port.role != QLatin1String("service") || port.iface.isEmpty())
            continue;
        for (const QNetworkAddressEntry &entry : QNetworkInterface::interfaceFromName(port.iface).addressEntries())
            if (entry.ip() == local)
                return true;
    }
    return false;
}

} // namespace

TestModeServer::TestModeServer(Util::FrontPanel *panel, FactoryReset factoryReset, QObject *parent)
    : QObject(parent)
    , m_panel(panel)
    , m_factoryReset(std::move(factoryReset))
    , m_server(new QTcpServer(this))
{
    connect(m_server, &QTcpServer::newConnection, this, &TestModeServer::onNewConnection);

    m_lampProbe.setInterval(500);
    connect(&m_lampProbe, &QTimer::timeout, this, &TestModeServer::sendLampProbe);
}

// Runs after main() has shut the logger down, so nothing is logged here.
TestModeServer::~TestModeServer()
{
    m_lampProbe.stop();
    if (m_serial.isOpen())
        m_serial.close();
}

bool TestModeServer::start(QString &error)
{
    if (!m_server->listen(QHostAddress::AnyIPv4, kPort)) {
        error = QStringLiteral("Test mode server: cannot listen on port %1: %2")
                    .arg(kPort).arg(m_server->errorString());
        return false;
    }
    return true;
}

//---------------------------------------------------------------------------//
// Connection
//---------------------------------------------------------------------------//
void TestModeServer::onNewConnection()
{
    while (QTcpSocket *socket = m_server->nextPendingConnection()) {
        const QString peer = socket->peerAddress().toString();
        if (!onServicePort(socket)) {
            Util::Logger::warning(QStringLiteral("Test mode: connection from %1 refused (not the service port)")
                                      .arg(peer));
            socket->abort();
            socket->deleteLater();
            continue;
        }

        if (m_client) {
            leave(QStringLiteral("replaced by a new connection"));
            disconnect(m_client, nullptr, this, nullptr);
            m_client->abort();
            m_client->deleteLater();
        }

        m_client = socket;
        m_buffer.clear();
        connect(socket, &QTcpSocket::readyRead, this, &TestModeServer::onReadyRead);
        connect(socket, &QTcpSocket::disconnected, this, &TestModeServer::onDisconnected);
        Util::Logger::info(QStringLiteral("Test mode: inspection PC connected from %1").arg(peer));
    }
}

void TestModeServer::onDisconnected()
{
    auto *socket = qobject_cast<QTcpSocket *>(sender());
    if (!socket || socket != m_client)
        return;
    leave(QStringLiteral("connection closed"));
    m_client = nullptr;
    socket->deleteLater();
    Util::Logger::info(QStringLiteral("Test mode: inspection PC disconnected"));
}

void TestModeServer::onReadyRead()
{
    if (!m_client)
        return;
    m_buffer += m_client->readAll();

    QByteArray f, content;
    while (m_client && takeFrame(m_buffer, f))
        if (unwrap(f, content))
            handle(content);
}

void TestModeServer::reply(const QByteArray &content)
{
    if (m_client)
        m_client->write(frame("01" + content));
}

//---------------------------------------------------------------------------//
// Commands: the spec's frame table
//---------------------------------------------------------------------------//
void TestModeServer::handle(const QByteArray &content)
{
    static const QByteArray kOk1 = "RRD,OK,0001";
    static const QByteArray kOk0 = "RRD,OK,0000";
    static const QByteArray kWriteOk = "WRD,OK";
    static const QByteArray kNg = "NG08";

    // TSTS
    if (content == "TCM,99") {
        if (!m_active) {
            m_active = true;
            Util::Logger::info(QStringLiteral("Test mode: entered"));
        }
        reply("TCM,OK");
        return;
    }
    if (!m_active)
        return;   // nothing before TSTS

    // TSTE
    if (content == "TCM,01") {
        leave(QStringLiteral("TSTE"));
        reply("TCM,OK");
        return;
    }

    // COMS, COME, MAC
    if (content == "RRD,001,0001" || content == "RRD,001,0002" || content == "RRD,001,0005") {
        const char *name = content.endsWith('1') ? "COMS" : content.endsWith('2') ? "COME" : "MAC";
        const bool ok = content.endsWith('1') ? checkSerial()
                      : content.endsWith('2') ? checkEthernet()
                                              : checkMac();
        Util::Logger::info(QStringLiteral("Test mode: %1 %2").arg(QLatin1String(name),
                                                                  ok ? QStringLiteral("OK") : QStringLiteral("NG")));
        reply(ok ? kOk1 : kOk0);
        return;
    }

    // LEDS
    if (content == "WRD,001,0003,0001") {
        reply(kWriteOk);   // right away
        if (openSerial()) {
            sendLampProbe();
            m_lampProbe.start();
        }
        if (m_panel)
            m_panel->setLampTest(true);
        Util::Logger::info(QStringLiteral("Test mode: lamp test started"));
        return;
    }

    // LEDE
    if (content == "WRD,001,0003,0000") {
        m_lampProbe.stop();
        if (m_panel)
            m_panel->setLampTest(false);
        Util::Logger::info(QStringLiteral("Test mode: lamp test stopped"));
        reply(kWriteOk);
        return;
    }

    // Time write
    if (content.startsWith("WSD,006,0004,")) {
        const bool ok = writeTime(content);
        reply(ok ? kWriteOk : kNg);
        return;
    }

    // Time read
    if (content == "RSD,006,0004") {
        reply(readTime());
        return;
    }

    // RSTF: the reset reboots a few seconds after it returns
    if (content == "WRD,001,0006,0001") {
        Util::Logger::info(QStringLiteral("Test mode: factory reset requested"));
        QString error;
        if (m_factoryReset && m_factoryReset(error)) {
            reply(kWriteOk);
            if (m_client)
                m_client->flush();
        } else {
            Util::Logger::error(QStringLiteral("Test mode: factory reset failed: %1").arg(error));
            reply(kNg);
        }
        return;
    }
}

void TestModeServer::leave(const QString &why)
{
    if (!m_active)
        return;
    m_active = false;
    m_lampProbe.stop();
    if (m_panel)
        m_panel->setLampTest(false);
    if (m_serial.isOpen())
        m_serial.close();
    Util::Logger::info(QStringLiteral("Test mode: left (%1)").arg(why));
}

//---------------------------------------------------------------------------//
// RS-485: 9600 8N1 whatever the device's RS-485 settings are. A factory-reset
// device has no devices, so polling does not have the port open.
//---------------------------------------------------------------------------//
bool TestModeServer::openSerial()
{
    if (m_serial.isOpen())
        return true;
    m_serial.setPortName(SystemConfig::rs485().device);
    m_serial.setBaudRate(QSerialPort::Baud9600);
    m_serial.setDataBits(QSerialPort::Data8);
    m_serial.setParity(QSerialPort::NoParity);
    m_serial.setStopBits(QSerialPort::OneStop);
    m_serial.setFlowControl(QSerialPort::NoFlowControl);
    if (!m_serial.open(QIODevice::ReadWrite)) {
        Util::Logger::warning(QStringLiteral("Test mode: cannot open %1: %2")
                                  .arg(m_serial.portName(), m_serial.errorString()));
        return false;
    }
    return true;
}

void TestModeServer::sendLampProbe()
{
    if (!m_serial.isOpen())
        return;
    m_serial.readAll();   // answers are not checked here
    m_serial.write(probeFrame());
}

bool TestModeServer::checkSerial()
{
    if (!openSerial())
        return false;
    m_serial.clear(QSerialPort::AllDirections);
    m_serial.readAll();
    m_serial.write(probeFrame());
    m_serial.waitForBytesWritten(kWaitMs);

    QByteArray buffer;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < kWaitMs) {
        if (m_serial.waitForReadyRead(int(kWaitMs - timer.elapsed())))
            buffer += m_serial.readAll();
        if (hasGoodFrame(buffer))
            return true;
    }
    return false;
}

bool TestModeServer::checkEthernet()
{
    QTcpSocket socket;
    socket.connectToHost(QHostAddress(QLatin1String(kTestDeviceA)), kTestDevicePort);
    if (!socket.waitForConnected(kWaitMs))
        return false;
    socket.write(probeFrame());

    QByteArray buffer;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < kWaitMs) {
        if (socket.waitForReadyRead(int(kWaitMs - timer.elapsed())))
            buffer += socket.readAll();
        if (hasGoodFrame(buffer)) {
            socket.abort();
            return true;
        }
    }
    socket.abort();
    return false;
}

// Both ports carry an address from the company block (fused at the factory);
// a board without one gets a random address at every boot.
bool TestModeServer::checkMac()
{
    const QList<Util::NetworkPort> ports = Util::readNetworkPorts();
    for (const Util::NetworkPort &port : ports) {
        if (!port.present || !port.macAddress.startsWith(QLatin1String(kMacPrefix))) {
            Util::Logger::info(QStringLiteral("Test mode: %1 port MAC '%2' is not from the company block")
                                   .arg(port.role, port.macAddress));
            return false;
        }
    }
    return !ports.isEmpty();
}

//---------------------------------------------------------------------------//
// Time: YYYY,MMMM,DDDD,UNIT,HHHH,mmmm, 4 hex digits each; UNIT AM 0 / PM 1;
// hour 1-12 (midnight = 12 AM, noon = 12 PM); local time, seconds 00.
// Sets the system clock directly (the web's manual time refuses while NTP is
// on, the factory default) and copies it to the RTC. NTP is left as it is.
//---------------------------------------------------------------------------//
bool TestModeServer::writeTime(const QByteArray &content)
{
    auto fail = [](const QString &why) {
        Util::Logger::warning(QStringLiteral("Test mode: time write NG: %1").arg(why));
        return false;
    };

    const QList<QByteArray> parts = content.split(',');   // WSD,006,0004 + 6 values
    if (parts.size() != 9)
        return fail(QStringLiteral("6 values expected"));
    int v[6];
    for (int i = 0; i < 6; ++i) {
        bool ok = false;
        const QByteArray &p = parts.at(3 + i);
        v[i] = p.toInt(&ok, 16);
        if (p.size() != 4 || !ok)
            return fail(QStringLiteral("bad value '%1'").arg(QString::fromLatin1(p)));
    }
    const int year = v[0], month = v[1], day = v[2], unit = v[3], hour = v[4], minute = v[5];
    const QDate date(year, month, day);
    if (year < 2000 || year > 2099 || !date.isValid() || unit > 1
        || hour < 1 || hour > 12 || minute > 59)
        return fail(QStringLiteral("out of range %1-%2-%3 unit %4 %5:%6")
                        .arg(year).arg(month).arg(day).arg(unit).arg(hour).arg(minute));

    const QDateTime when(date, QTime(hour % 12 + (unit ? 12 : 0), minute, 0));
    if (!when.isValid())
        return fail(QStringLiteral("not a local time"));

    timespec ts {};
    ts.tv_sec = static_cast<time_t>(when.toSecsSinceEpoch());
    if (clock_settime(CLOCK_REALTIME, &ts) != 0)
        return fail(QStringLiteral("clock_settime: %1").arg(QString::fromLocal8Bit(std::strerror(errno))));

    QProcess hwclock;
    hwclock.start(QStringLiteral("hwclock"), { QStringLiteral("--systohc") });
    if (!hwclock.waitForFinished(3000) || hwclock.exitStatus() != QProcess::NormalExit
        || hwclock.exitCode() != 0) {
        hwclock.kill();
        return fail(QStringLiteral("hwclock --systohc failed"));
    }

    Util::Logger::info(QStringLiteral("Test mode: time set to %1").arg(when.toString(Qt::ISODate)));
    return true;
}

QByteArray TestModeServer::readTime()
{
    const QDateTime now = QDateTime::currentDateTime();
    const int h = now.time().hour();
    return "RSD,OK," + hex4(now.date().year()) + ',' + hex4(now.date().month()) + ','
         + hex4(now.date().day()) + ',' + hex4(h >= 12 ? 1 : 0) + ','
         + hex4(h % 12 == 0 ? 12 : h % 12) + ',' + hex4(now.time().minute());
}

} // namespace TestMode
