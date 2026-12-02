#include "AppConfig.h"

#include <QDate>
#include <QHostAddress>
#include <QRegularExpression>
#include <QFile>
#include <QSaveFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "../utils/Logger.h"

// ---------------------------------------------------------------------------
// factory default
// ---------------------------------------------------------------------------

AppConfig factoryDefaultConfig()
{
    AppConfig cfg;

    cfg.rs485.device   = QStringLiteral("/dev/ttymxc1");
    cfg.rs485.baudRate = 9600;
    cfg.rs485.dataBits = 8;
    cfg.rs485.parity   = QStringLiteral("none");
    cfg.rs485.stopBits = 1;

    cfg.system.hostname  = QStringLiteral("smartroute");
    cfg.system.ntpServer = QStringLiteral("pool.ntp.org");
    cfg.system.language  = QStringLiteral("ko");

    cfg.modbusServer.enabled = false;
    cfg.modbusServer.port    = 502;
    cfg.modbusServer.slaveId = 1;

    cfg.loginSecurity.maxFailedAttempts     = 5;
    cfg.loginSecurity.sessionTimeoutMinutes = 0;   // no automatic logout
    cfg.loginSecurity.minPasswordLength     = 8;
    cfg.loginSecurity.autoLogout            = true;

    cfg.hmi.maxScreens = 50;

    return cfg;
}

bool factoryReset(const QString &filePath, QString &error)
{
    return saveConfig(filePath, factoryDefaultConfig(), error);
}

// ---------------------------------------------------------------------------//
// trend section (config file and backup)
// ---------------------------------------------------------------------------//
TrendConfig trendConfigFromJson(const QJsonObject &tr)
{
    TrendConfig trend;
    trend.sampleIntervalSec = tr.value(QLatin1String("sampleIntervalSec")).toInt(10);

    int chIdx = 0;
    for (const QJsonValue &v : tr.value(QLatin1String("channels")).toArray()) {
        const QJsonObject obj = v.toObject();

        TrendChannelConfig tch;
        tch.regId    = obj.value(QLatin1String("regId")).toInt(-1);
        tch.name     = obj.value(QLatin1String("name")).toString();
        tch.tag      = obj.value(QLatin1String("tag")).toString(
                           QStringLiteral("CH_%1").arg(chIdx + 1, 2, 10, QLatin1Char('0')));
        tch.unit     = obj.value(QLatin1String("unit")).toString();
        tch.scale    = obj.value(QLatin1String("scale")).toDouble(1.0);
        tch.isSigned = obj.value(QLatin1String("isSigned")).toBool(false);
        tch.minValue = static_cast<quint16>(obj.value(QLatin1String("minValue")).toInt(0));
        tch.maxValue = static_cast<quint16>(obj.value(QLatin1String("maxValue")).toInt(65535));

        trend.channels.append(tch);
        ++chIdx;
    }
    return trend;
}

QJsonObject trendConfigToJson(const TrendConfig &trend)
{
    QJsonArray chArr;
    for (const TrendChannelConfig &ch : trend.channels) {
        QJsonObject obj;
        obj[QLatin1String("regId")]    = ch.regId;
        obj[QLatin1String("name")]     = ch.name;
        obj[QLatin1String("tag")]      = ch.tag;
        obj[QLatin1String("unit")]     = ch.unit;
        obj[QLatin1String("scale")]    = ch.scale;
        obj[QLatin1String("isSigned")] = ch.isSigned;
        obj[QLatin1String("minValue")] = ch.minValue;
        obj[QLatin1String("maxValue")] = ch.maxValue;
        chArr.append(obj);
    }
    QJsonObject tr;
    tr[QLatin1String("sampleIntervalSec")] = trend.sampleIntervalSec;
    tr[QLatin1String("channels")]          = chArr;
    return tr;
}

// ---------------------------------------------------------------------------//
// load from file
// ---------------------------------------------------------------------------//
AppConfig loadConfig(const QString &filePath)
{
    AppConfig config;

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Config file not found, using factory defaults:" << filePath;
        return factoryDefaultConfig();
    }

    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    file.close();

    if (!doc.isObject()) {
        qWarning() << "Invalid JSON config file, using factory defaults:" << filePath;
        return factoryDefaultConfig();
    }

    const QJsonObject root = doc.object();

    //-------------------------------------------------------------//
    // Load Serial network
    //-------------------------------------------------------------//
    const QJsonObject serial = root.value(QLatin1String("serial")).toObject();

    config.rs485.device   = serial.value(QLatin1String("device")).toString(QStringLiteral("/dev/ttymxc1"));
    config.rs485.baudRate = serial.value(QLatin1String("baudRate")).toInt(9600);
    config.rs485.dataBits = serial.value(QLatin1String("dataBits")).toInt(8);
    config.rs485.parity   = serial.value(QLatin1String("parity")).toString(QStringLiteral("none"));
    config.rs485.stopBits = serial.value(QLatin1String("stopBits")).toInt(1);

    // system
    const QJsonObject sys = root.value(QLatin1String("system")).toObject();
    config.system.hostname  = sys.value(QLatin1String("hostname")).toString(QStringLiteral("smartroute"));
    config.system.ntpServer = sys.value(QLatin1String("ntpServer")).toString(QStringLiteral("pool.ntp.org"));
    config.system.language  = sys.value(QLatin1String("language")).toString(QStringLiteral("ko"));

    // modbus_server
    const QJsonObject mbs = root.value(QLatin1String("modbus_server")).toObject();
    config.modbusServer.enabled = mbs.value(QLatin1String("enabled")).toBool(false);
    config.modbusServer.port    = static_cast<quint16>(mbs.value(QLatin1String("port")).toInt(502));
    config.modbusServer.slaveId = mbs.value(QLatin1String("slaveId")).toInt(1);

    // login_security
    const QJsonObject ls = root.value(QLatin1String("login_security")).toObject();
    config.loginSecurity.maxFailedAttempts     = ls.value(QLatin1String("maxFailedAttempts")).toInt(5);
    config.loginSecurity.sessionTimeoutMinutes = ls.value(QLatin1String("sessionTimeoutMinutes")).toInt(0);
    config.loginSecurity.minPasswordLength     = ls.value(QLatin1String("minPasswordLength")).toInt(8);
    config.loginSecurity.autoLogout            = ls.value(QLatin1String("autoLogout")).toBool(true);

    // trend
    config.trend = trendConfigFromJson(root.value(QLatin1String("trend")).toObject());

    // hmi
    const QJsonObject hmi = root.value(QLatin1String("hmi")).toObject();
    config.hmi.maxScreens = hmi.value(QLatin1String("maxScreens")).toInt(50);

    return config;
}

// ---------------------------------------------------------------------------
// Save Config to file.
// ---------------------------------------------------------------------------
bool saveConfig(const QString &filePath, const AppConfig &config, QString &error)
{
    QJsonObject serial;
    serial[QLatin1String("device")]   = config.rs485.device;
    serial[QLatin1String("baudRate")] = config.rs485.baudRate;
    serial[QLatin1String("dataBits")] = config.rs485.dataBits;
    serial[QLatin1String("parity")]   = config.rs485.parity;
    serial[QLatin1String("stopBits")] = config.rs485.stopBits;

    QJsonObject sys;
    sys[QLatin1String("hostname")]  = config.system.hostname;
    sys[QLatin1String("ntpServer")] = config.system.ntpServer;
    sys[QLatin1String("language")]  = config.system.language;

    QJsonObject mbs;
    mbs[QLatin1String("enabled")] = config.modbusServer.enabled;
    mbs[QLatin1String("port")]    = config.modbusServer.port;
    mbs[QLatin1String("slaveId")] = config.modbusServer.slaveId;

    QJsonObject ls;
    ls[QLatin1String("maxFailedAttempts")]     = config.loginSecurity.maxFailedAttempts;
    ls[QLatin1String("sessionTimeoutMinutes")] = config.loginSecurity.sessionTimeoutMinutes;
    ls[QLatin1String("minPasswordLength")]     = config.loginSecurity.minPasswordLength;
    ls[QLatin1String("autoLogout")]            = config.loginSecurity.autoLogout;

    const QJsonObject tr = trendConfigToJson(config.trend);

    QJsonObject hmi;
    hmi[QLatin1String("maxScreens")] = config.hmi.maxScreens;

    QJsonObject root;
    root[QLatin1String("serial")]         = serial;
    root[QLatin1String("system")]         = sys;
    root[QLatin1String("modbus_server")]  = mbs;
    root[QLatin1String("login_security")] = ls;
    root[QLatin1String("trend")]          = tr;
    root[QLatin1String("hmi")]            = hmi;

    //-----------------------------------------------------------//
    // Write a temporary file, flush it to flash and rename it over
    // the old one, so a power cut leaves either the old or the new
    // file, never a truncated one.
    //-----------------------------------------------------------//
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        error = QStringLiteral("Cannot open config file for writing: %1 (%2)").arg(filePath, file.errorString());
        return false;
    }
    if (file.write(data) != data.size() || !file.commit()) {
        error = QStringLiteral("Cannot write config file: %1 (%2)").arg(filePath, file.errorString());
        file.cancelWriting();
        return false;
    }

    Util::Logger::info(QStringLiteral("Updated system config file"));
    return true;
}

bool isConfigFileReadable(const QString &filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    return QJsonDocument::fromJson(file.readAll()).isObject();
}

// ---------------------------------------------------------------------------
// Value checks (API and restore)
// ---------------------------------------------------------------------------
QString checkSerialConfig(const Rs485Config &serial)
{
    static const QList<int> kBaudRates = { 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200 };
    if (!kBaudRates.contains(serial.baudRate))
        return QStringLiteral("baudRate must be one of 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200");
    if (serial.dataBits != 7 && serial.dataBits != 8)
        return QStringLiteral("dataBits must be 7 or 8");
    if (serial.stopBits != 1 && serial.stopBits != 2)
        return QStringLiteral("stopBits must be 1 or 2");
    if (serial.parity != QLatin1String("none") && serial.parity != QLatin1String("even")
        && serial.parity != QLatin1String("odd"))
        return QStringLiteral("parity must be none, even or odd");
    return {};
}

// A host name (letters, digits, '-' and '.') or an IP address. The value is
// written into /etc/ntp.conf, so nothing else may get through.
QString checkNtpServer(const QString &server)
{
    static const QRegularExpression kHostName(
        QStringLiteral("^(?=.{1,253}$)[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?"
                       "(?:\\.[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*$"));
    if (QHostAddress().setAddress(server) || kHostName.match(server).hasMatch())
        return {};
    return QStringLiteral("ntpServer must be a host name or an IP address");
}

// The host name is only a label (backup file names, restore notices); it is not
// applied to the OS. Keep it short and printable.
QString checkHostname(const QString &hostname)
{
    if (hostname.trimmed().isEmpty() || hostname.size() > 63)
        return QStringLiteral("hostname must be 1-63 characters");
    for (const QChar c : hostname)
        if (!c.isPrint())
            return QStringLiteral("hostname must not contain control characters");
    return {};
}

QString checkModbusServerConfig(const ModbusServerConfig &modbusServer)
{
    if (modbusServer.port < 1)
        return QStringLiteral("port must be 1-65535");
    if (modbusServer.slaveId < 1 || modbusServer.slaveId > 247)
        return QStringLiteral("slaveId must be 1-247");
    return {};
}

QString checkTrendConfig(const TrendConfig &trend)
{
    const int s = trend.sampleIntervalSec;
    if (s != 1 && s != 5 && s != 10 && s != 30 && s != 60)
        return QStringLiteral("sampleIntervalSec must be 1, 5, 10, 30, or 60");
    if (trend.channels.size() > 16)
        return QStringLiteral("channels must not exceed 16");
    return {};
}

QString checkLoginSecurity(const LoginSecurityConfig &loginSecurity)
{
    if (loginSecurity.maxFailedAttempts < 1 || loginSecurity.maxFailedAttempts > 20)
        return QStringLiteral("maxFailedAttempts must be 1-20");
    if (loginSecurity.sessionTimeoutMinutes < 0 || loginSecurity.sessionTimeoutMinutes > 1440)
        return QStringLiteral("sessionTimeoutMinutes must be 0-1440");
    if (loginSecurity.minPasswordLength < 4 || loginSecurity.minPasswordLength > 32)
        return QStringLiteral("minPasswordLength must be 4-32");
    return {};
}
