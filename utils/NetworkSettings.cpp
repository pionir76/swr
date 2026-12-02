#include "NetworkSettings.h"

#include <QFile>
#include <QRegularExpression>
#include <QSaveFile>

namespace Util {

namespace {

const QString kNetworkDir = QStringLiteral("/etc/systemd/network/");

struct PortFiles {
    const char *role;
    const char *matchPath;      // [Match] Path= of the image file
    const char *imageFile;      // written by the OS image, read only here
    const char *overrideFile;   // written by swr, sorts before the image file
    const char *defIp;          // used when the image file cannot be read
    int         defPrefix;
    const char *defGateway;
    const char *defDns;
};

constexpr PortFiles kPortFiles[] = {
    { "field",   "platform-2188000.ethernet", "10-swr-field.network",   "05-swr-field.network",
      "192.168.0.150", 24, "192.168.0.1", "8.8.8.8" },
    { "service", "platform-20b4000.ethernet", "20-swr-service.network", "05-swr-service.network",
      "192.168.1.150", 24, "", "" },
};

const PortFiles *portFiles(const QString &role)
{
    for (const PortFiles &p : kPortFiles)
        if (role == QLatin1String(p.role))
            return &p;
    return nullptr;
}

// Strict dotted quad: four decimal parts 0-255 without leading zeros.
// (QHostAddress also takes forms such as "10.1" or "0x0a.0.0.1".)
bool parseIpv4(const QString &text, quint32 &out)
{
    static const QRegularExpression re(
        QStringLiteral("^(0|[1-9][0-9]{0,2})\\.(0|[1-9][0-9]{0,2})\\.(0|[1-9][0-9]{0,2})\\.(0|[1-9][0-9]{0,2})$"));
    const QRegularExpressionMatch m = re.match(text);
    if (!m.hasMatch())
        return false;

    quint32 value = 0;
    for (int i = 1; i <= 4; ++i) {
        const uint part = m.captured(i).toUInt();
        if (part > 255)
            return false;
        value = (value << 8) | part;
    }
    out = value;
    return true;
}

quint32 maskOf(int prefixLength)
{
    return prefixLength <= 0 ? 0u : 0xFFFFFFFFu << (32 - prefixLength);
}

// A unicast host address: not 0.x, 127.x, 169.254.x, multicast or above.
bool usableHost(quint32 ip)
{
    const quint32 first = ip >> 24;
    return first != 0 && first != 127 && first < 224 && (ip >> 16) != 0xA9FE;
}

// Reads Address=, Gateway= and DNS= from the [Network] section.
bool parseNetworkFile(const QString &path, NetworkSettings &out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;

    bool inNetwork = false;
    bool haveAddress = false;
    QString gateway;
    QStringList dns;

    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1Char(';')))
            continue;
        if (line.startsWith(QLatin1Char('['))) {
            inNetwork = (line == QLatin1String("[Network]"));
            continue;
        }
        if (!inNetwork)
            continue;

        const int eq = line.indexOf(QLatin1Char('='));
        if (eq < 0)
            continue;
        const QString key   = line.left(eq).trimmed();
        const QString value = line.mid(eq + 1).trimmed();

        if (key == QLatin1String("Address") && !haveAddress) {
            const int slash = value.indexOf(QLatin1Char('/'));
            quint32 ip = 0;
            bool okPrefix = false;
            const int prefix = slash > 0 ? value.mid(slash + 1).toInt(&okPrefix) : 32;
            if (parseIpv4(slash > 0 ? value.left(slash) : value, ip) && (slash < 0 || okPrefix)) {
                out.ipAddress    = slash > 0 ? value.left(slash) : value;
                out.prefixLength = prefix;
                haveAddress      = true;
            }
        } else if (key == QLatin1String("Gateway")) {
            gateway = value;
        } else if (key == QLatin1String("DNS")) {
            dns += value.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        }
    }

    out.gateway = gateway;
    out.dns     = dns;
    return haveAddress;
}

NetworkSettings builtInDefault(const PortFiles &p)
{
    NetworkSettings s;
    s.role         = QLatin1String(p.role);
    s.ipAddress    = QLatin1String(p.defIp);
    s.prefixLength = p.defPrefix;
    s.gateway      = QLatin1String(p.defGateway);
    if (*p.defDns)
        s.dns = { QLatin1String(p.defDns) };
    return s;
}

NetworkSettings imageDefault(const PortFiles &p)
{
    NetworkSettings s;
    s.role = QLatin1String(p.role);
    if (!parseNetworkFile(kNetworkDir + QLatin1String(p.imageFile), s))
        s = builtInDefault(p);
    s.isDefault = true;
    return s;
}

QByteArray overrideContent(const PortFiles &p, const NetworkSettings &s)
{
    QByteArray out;
    out += "# Written by swr: port address set from the web UI.\n";
    out += "# Overrides " + QByteArray(p.imageFile) + " (same [Match]). Delete this file and\n";
    out += "# reboot to go back to the image default. A factory reset deletes it.\n";
    out += "[Match]\n";
    out += "Path=" + QByteArray(p.matchPath) + "\n\n";
    out += "[Network]\n";
    out += "Address=" + s.ipAddress.toLatin1() + '/' + QByteArray::number(s.prefixLength) + '\n';
    if (!s.gateway.isEmpty())
        out += "Gateway=" + s.gateway.toLatin1() + '\n';
    if (!s.dns.isEmpty())
        out += "DNS=" + s.dns.join(QLatin1Char(' ')).toLatin1() + '\n';
    return out;
}

QString checkPort(const NetworkSettings &s)
{
    const QString port = s.role;

    if (s.prefixLength < 8 || s.prefixLength > 30)
        return QStringLiteral("Prefix length for the %1 port must be 8 to 30").arg(port);

    quint32 ip = 0;
    if (!parseIpv4(s.ipAddress, ip))
        return QStringLiteral("Invalid IP address for the %1 port").arg(port);
    if (!usableHost(ip))
        return QStringLiteral("IP address for the %1 port is not a usable host address").arg(port);

    const quint32 mask = maskOf(s.prefixLength);
    if ((ip & ~mask) == 0 || (ip & ~mask) == ~mask)
        return QStringLiteral("IP address for the %1 port is the network or broadcast address of its subnet").arg(port);

    if (!s.gateway.isEmpty()) {
        quint32 gw = 0;
        if (!parseIpv4(s.gateway, gw) || !usableHost(gw))
            return QStringLiteral("Invalid gateway for the %1 port").arg(port);
        if ((gw & mask) != (ip & mask) || (gw & ~mask) == 0 || (gw & ~mask) == ~mask)
            return QStringLiteral("Gateway for the %1 port is outside its subnet").arg(port);
        if (gw == ip)
            return QStringLiteral("Gateway for the %1 port is the port's own address").arg(port);
    }

    if (s.dns.size() > kMaxDns)
        return QStringLiteral("At most %1 DNS servers per port").arg(kMaxDns);
    for (const QString &d : s.dns) {
        quint32 a = 0;
        if (!parseIpv4(d, a) || !usableHost(a))
            return QStringLiteral("Invalid DNS server for the %1 port: %2").arg(port, d);
    }
    return {};
}

} // namespace

NetworkSettings defaultNetworkSettings(const QString &role)
{
    const PortFiles *p = portFiles(role);
    return p ? imageDefault(*p) : NetworkSettings{};
}

QList<NetworkSettings> readNetworkSettings()
{
    QList<NetworkSettings> list;
    for (const PortFiles &p : kPortFiles) {
        NetworkSettings s;
        s.role = QLatin1String(p.role);
        if (parseNetworkFile(kNetworkDir + QLatin1String(p.overrideFile), s))
            s.isDefault = false;
        else
            s = imageDefault(p);
        list.append(s);
    }
    return list;
}

QString validateNetworkSettings(const QList<NetworkSettings> &ports)
{
    for (const NetworkSettings &s : ports) {
        if (!portFiles(s.role))
            return QStringLiteral("Unknown port role: %1").arg(s.role);
        const QString err = checkPort(s);
        if (!err.isEmpty())
            return err;
    }

    for (int i = 0; i < ports.size(); ++i) {
        for (int j = i + 1; j < ports.size(); ++j) {
            const NetworkSettings &a = ports.at(i);
            const NetworkSettings &b = ports.at(j);

            quint32 ipA = 0, ipB = 0;
            parseIpv4(a.ipAddress, ipA);
            parseIpv4(b.ipAddress, ipB);
            // Overlap: the shorter prefix covers the other subnet.
            const quint32 mask = maskOf(qMin(a.prefixLength, b.prefixLength));
            if ((ipA & mask) == (ipB & mask))
                return QStringLiteral("The field and service port subnets overlap");

            if (!a.gateway.isEmpty() && !b.gateway.isEmpty())
                return QStringLiteral("Only one port can have a gateway");
        }
    }
    return {};
}

bool saveNetworkSettings(const NetworkSettings &settings, QString &error)
{
    const PortFiles *p = portFiles(settings.role);
    if (!p) {
        error = QStringLiteral("Unknown port role: %1").arg(settings.role);
        return false;
    }

    const QString path = kNetworkDir + QLatin1String(p->overrideFile);

    // Back to the image settings: drop the override instead of copying them.
    if (settings.sameAddressing(imageDefault(*p))) {
        if (QFile::exists(path) && !QFile::remove(path)) {
            error = QStringLiteral("Cannot delete %1").arg(path);
            return false;
        }
        return true;
    }

    const QByteArray content = overrideContent(*p, settings);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(content) != content.size() || !f.commit()) {
        error = QStringLiteral("Cannot write %1: %2").arg(path, f.errorString());
        return false;
    }
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
    return true;
}

bool resetNetworkSettings(QString &error)
{
    bool ok = true;
    for (const PortFiles &p : kPortFiles) {
        const QString path = kNetworkDir + QLatin1String(p.overrideFile);
        if (QFile::exists(path) && !QFile::remove(path)) {
            error = QStringLiteral("Cannot delete %1").arg(path);
            ok = false;
        }
    }
    return ok;
}

} // namespace Util
