#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace Util {

//---------------------------------------------------------------------------//
// Static IPv4 settings of the two Ethernet ports (field, service).
//
// The OS image sets the defaults with systemd-networkd files matched by
// port position (meta-swr swr-network-config):
//   /etc/systemd/network/10-swr-field.network     192.168.0.150/24 gw 192.168.0.1
//   /etc/systemd/network/20-swr-service.network   192.168.1.150/24
//
// A change from the web is written to an override file with the same
// [Match] that sorts first, so networkd uses it instead of the image file:
//   /etc/systemd/network/05-swr-field.network
//   /etc/systemd/network/05-swr-service.network
// Deleting the override brings the image default back. The image files
// are never written. A change takes effect at the next boot; the API
// reboots the device after saving.
//---------------------------------------------------------------------------//
struct NetworkSettings {
    QString     role;               // "field" | "service"
    QString     ipAddress;
    int         prefixLength = 24;
    QString     gateway;            // empty = no default route via this port
    QStringList dns;                // at most kMaxDns
    bool        isDefault = true;   // no override file: the image settings apply

    bool sameAddressing(const NetworkSettings &o) const
    {
        return ipAddress == o.ipAddress && prefixLength == o.prefixLength
            && gateway == o.gateway && dns == o.dns;
    }
};

constexpr int kMaxDns = 2;

// Always two entries: field first, then service.
QList<NetworkSettings> readNetworkSettings();

// The image settings of one port (what a factory reset brings back).
NetworkSettings defaultNetworkSettings(const QString &role);

// Checks the settings of both ports together; returns an error message,
// empty when valid. ports holds one entry per role.
QString validateNetworkSettings(const QList<NetworkSettings> &ports);

// Writes the override for one port, or deletes it when the settings equal
// the image default. Atomic per file.
bool saveNetworkSettings(const NetworkSettings &settings, QString &error);

// Deletes both overrides (factory reset). Returns false if a file stays.
bool resetNetworkSettings(QString &error);

} // namespace Util
