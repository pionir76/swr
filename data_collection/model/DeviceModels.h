#pragma once

#include <QString>
#include <QStringList>
#include <QList>
#include <QMetaType>
#include <cmath>
#include <limits>

namespace DataCollection {
namespace Model {

//-----------------------------------------------------------//
// range of unifiedAddress
// auto assigned: 1 ~ kAutoUnifiedIdMax
// manually assigned: kManualUnifiedIdMin ~ kManualUnifiedIdMax
//   (the Modbus TCP server serves addresses 0 ~ 65534: its map holds at most 65535 words)
//-----------------------------------------------------------//
static constexpr int kAutoUnifiedIdMax   = 4999;
static constexpr int kManualUnifiedIdMin = 5000;
static constexpr int kManualUnifiedIdMax = 65534;

enum class ByteOrder {
    Default,
    BigEndian,
    LittleEndian
};

enum class RegisterType {
    Unknown,
    Coil,           // FC01 — RW bits
    DiscreteInput,  // FC02 — RO bits
    HoldingRegister,// FC03 — RW words
    InputRegister,  // FC04 — RO words
};


struct RegisterConfig {
    int             id = -1;
    int             deviceId = -1;

    QString         tagName;
    QString         displayName;

    int             localAddress = 0;
    int             unifiedAddress = -1;
    RegisterType    type = RegisterType::Unknown;
    bool            readOnly = false;
    int             length = 1;
    QString         unit;

    double          scale = 1.0;
    bool            isSigned = false;
    QString         bitLabels;  // JSON {"0":"label0","1":"label1"} — empty = Unused
    double          minValue = std::numeric_limits<double>::lowest();
    double          maxValue = std::numeric_limits<double>::max();
    ByteOrder       byteOrder = ByteOrder::Default;
};

struct PollingConfig {
    enum class PollMode { Auto, Manual };
    PollMode pollMode  = PollMode::Auto;
    int      intervalMs = 1000;
    int      retryCount = 3;
};

inline PollingConfig::PollMode pollModeFromString(const QString &s) {
    return s.toLower() == QLatin1String("manual")
           ? PollingConfig::PollMode::Manual
           : PollingConfig::PollMode::Auto;
}
inline QString pollModeToString(PollingConfig::PollMode m) {
    return m == PollingConfig::PollMode::Manual
           ? QStringLiteral("manual")
           : QStringLiteral("auto");
}

struct DeviceConnection {
    // Connection Type
    enum class ConnectionType {
        Serial,
        Tcp
    };

    // Communication Protocol
    enum class Protocol {
        Unknown,
        ModbusRtu,
        ModbusTcp,
        ModbusAscii,
        PcLink,
        PcLinkSum
    };

    ConnectionType type = ConnectionType::Serial;
    Protocol protocol = Protocol::Unknown;

    // Default Byte Order.
    ByteOrder defaultByteOrder = ByteOrder::BigEndian;

    QString ipAddress = "192.168.0.100";
    int tcpPort = 502;

    int slaveId = 1;
    int timeoutMs = 5000;
};

struct DeviceInfo {
    int id = -1;

    QString deviceCode;
    QString name;
    QString displayName;

    DeviceConnection connection;
    QList<RegisterConfig> registers;
    PollingConfig polling;
    bool enabled = true;   // disabled devices are excluded when polling starts

    // Runtime status, Updated By Polling Worker.
    struct Status {
        enum class State {
            Unknown,
            Ok,
            Error
        } state = State::Unknown;

        qint64  lastPollTimestamp    = 0;
        int     lastPollDurationMs  = 0;
        int     effectiveIntervalMs = 0;  // measured interval between poll starts
        int     consecutiveErrors   = 0;
        QString lastError;
    } status;
};

// A communication-loss alarm is logged only after this many poll cycles in a
// row have failed. Single misses (about 0.1% of polls on the RS-485 bus) recover
// on the next cycle and would otherwise flood the alerts and the system log.
// Device status (state, consecutiveErrors) still changes on every cycle.
inline constexpr int kCommAlarmAfterFailures = 3;

enum class UserRole {
    User,
    Manager,
    Admin
};

enum class UserStatus {
    Active,
    Disabled,
    Locked
};

enum class LoginResult {
    Success,
    InvalidCredentials,
    AccountDisabled,
    AccountLocked,
    AccountJustLocked
};

struct UserInfo
{
    int id = -1;

    QString username;
    QString displayName;
    QString description;

    QString passwordHash;

    UserRole   role   = UserRole::User;
    UserStatus status = UserStatus::Active;

    int     failedLoginCount = 0;
    QString lastLoginAt;
    QString lastLoginIp;
    QString createdAt;
    QString updatedAt;
};

struct WriteRequest {
    RegisterConfig config;
    QVector<quint16> rawValues;
    QVector<bool> coilValues;
    int retryCount = 3;
};

struct HmiTag {
    QString id;                    // PK (영숫자+_+-, max 64)
    QString name;
    QString kind = QStringLiteral("register");   // "register" | "expr" ("param" is reserved)
    int     registerId  = -1;      // FK → registers.id (register tags only; -1 otherwise)
    // expr tags: result type ("bool" | "number" | "string") and the AST as compact JSON
    QString valueType;
    QString expr;
    int     decimals = -1;     // number expr / param tags: digits 0..6; -1 = no rounding
    // param tags: initial and current value as JSON scalar text ("80", "true", "\"text\"")
    QString paramInit;
    QString paramValue;
    // optional overrides; empty / hasXxx=false means inherit from register
    QString unit;
    bool    hasMin      = false;
    double  minValue    = 0.0;
    bool    hasMax      = false;
    double  maxValue    = 0.0;
    bool    hasScale    = false;   // false = inherit the register scale
    double  scale       = 1.0;     // stored only; the frontend applies it to raw values
    QString access;                // "" = inherit, "r", "rw"
    QString createdAt;
    QString updatedAt;
};

// Scales an HMI tag may use; the same choices the register form offers.
inline bool isHmiTagScale(double scale)
{
    static constexpr double kScales[] = { 100.0, 10.0, 1.0, 0.1, 0.01, 0.001 };
    for (double s : kScales)
        if (std::abs(scale - s) <= s * 1e-6)
            return true;
    return false;
}

struct HmiScreen {
    QString id;                    // PK (영숫자+_+-, max 64)
    QString title;
    QString content;               // compact JSON, backend does not interpret
    int     revision  = 0;
    int     sortOrder = 0;
    QString updatedAt;
    QString updatedBy;
};

// HMI runtime value refresh period, stored for the frontend only
inline constexpr int kHmiPollMsMin     = 500;
inline constexpr int kHmiPollMsMax     = 10000;
inline constexpr int kHmiPollMsDefault = 1000;

struct HmiProject {
    QString name;
    QString startScreen;           // empty == null (only when no screens exist)
    int     revision = 0;
    int     pollMs   = kHmiPollMsDefault;
};

// Partial update for PUT /api/hmi/project — only flagged fields are applied.
struct HmiProjectUpdate {
    bool        hasName        = false;
    QString     name;
    bool        hasStartScreen = false;
    QString     startScreen;       // empty == null
    bool        hasOrder       = false;
    QStringList order;
    bool        hasPollMs      = false;
    int         pollMs         = kHmiPollMsDefault;
    int         revision       = 0;
};

enum class HmiOpResult {
    Ok,
    NotFound,
    RevisionMismatch,
    InvalidStartScreen,
    InvalidOrder,
    DuplicateId,
    TooManyScreens,
    StartScreenProtected,
    Error
};

struct LoginHistoryEntry {
    qint64  id = -1;
    QString timestamp;
    QString username;
    QString action;   // "login" | "logout"
    QString result;   // "success" | "invalid_password" | "account_locked" | "account_disabled"
    QString ip;
};

//--------------------------------------------------------------------//
// Helper
//--------------------------------------------------------------------//
inline QString connectionTypeToString(Model::DeviceConnection::ConnectionType type)
{
    return type == Model::DeviceConnection::ConnectionType::Tcp
               ? QStringLiteral("tcp")
               : QStringLiteral("serial");
}

inline DeviceConnection::ConnectionType connectionTypeFromString(const QString &s)
{
    if (s == QLatin1String("tcp")) return DeviceConnection::ConnectionType::Tcp;
    return DeviceConnection::ConnectionType::Serial;
}

inline QString protocolToString(DeviceConnection::Protocol protocol)
{
    switch (protocol) {
    case DeviceConnection::Protocol::ModbusRtu:   return QStringLiteral("modbus_rtu");
    case DeviceConnection::Protocol::ModbusTcp:   return QStringLiteral("modbus_tcp");
    case DeviceConnection::Protocol::ModbusAscii: return QStringLiteral("modbus_ascii");
    case DeviceConnection::Protocol::PcLink:      return QStringLiteral("pclink");
    case DeviceConnection::Protocol::PcLinkSum:   return QStringLiteral("pclink_sum");
    default:                                      return QStringLiteral("unknown");
    }
}

// Serial protocols run on the RS-485 bus; the others open their own TCP socket.
// Protocols each connection type can carry:
//   serial: Modbus RTU, Modbus ASCII, PC-Link, PC-Link SUM
//   tcp   : Modbus TCP, PC-Link SUM
inline bool protocolAllowedOn(DeviceConnection::Protocol protocol, DeviceConnection::ConnectionType type)
{
    using P = DeviceConnection::Protocol;
    const bool serial = (type == DeviceConnection::ConnectionType::Serial);
    switch (protocol) {
    case P::ModbusRtu:
    case P::ModbusAscii:
    case P::PcLink:    return serial;
    case P::ModbusTcp: return !serial;
    case P::PcLinkSum: return true;
    default:           return false;
    }
}

// The connection type decides which worker polls the device, so the protocol
// has to be one that connection type carries.
inline bool protocolMatchesConnection(const DeviceConnection &connection)
{
    return protocolAllowedOn(connection.protocol, connection.type);
}

inline DeviceConnection::Protocol protocolFromString(const QString &s)
{
    if (s == QLatin1String("modbus_rtu"))   return DeviceConnection::Protocol::ModbusRtu;
    if (s == QLatin1String("modbus_tcp"))   return DeviceConnection::Protocol::ModbusTcp;
    if (s == QLatin1String("modbus_ascii")) return DeviceConnection::Protocol::ModbusAscii;
    if (s == QLatin1String("pclink"))       return DeviceConnection::Protocol::PcLink;
    if (s == QLatin1String("pclink_sum"))   return DeviceConnection::Protocol::PcLinkSum;
    return DeviceConnection::Protocol::Unknown;
}

inline QString userRoleToString(UserRole role)
{
    switch (role) {
    case UserRole::Admin:   return QStringLiteral("admin");
    case UserRole::Manager: return QStringLiteral("manager");
    default:               return QStringLiteral("user");
    }
}

inline UserRole userRoleFromString(const QString &s)
{
    if (s == QLatin1String("admin"))   return UserRole::Admin;
    if (s == QLatin1String("manager")) return UserRole::Manager;
    return UserRole::User;
}

inline QString userStatusToString(UserStatus status)
{
    switch (status) {
    case UserStatus::Disabled: return QStringLiteral("disabled");
    case UserStatus::Locked:   return QStringLiteral("locked");
    default:                   return QStringLiteral("active");
    }
}

inline UserStatus userStatusFromString(const QString &s)
{
    if (s == QLatin1String("disabled")) return UserStatus::Disabled;
    if (s == QLatin1String("locked"))   return UserStatus::Locked;
    return UserStatus::Active;
}


inline QString byteOrderToString(ByteOrder order)
{
    switch (order) {
    case ByteOrder::LittleEndian: return QStringLiteral("little");
    case ByteOrder::BigEndian:    return QStringLiteral("big");
    default:                      return QStringLiteral("default");
    }
}

inline ByteOrder byteOrderFromString(const QString &s)
{
    if (s == QLatin1String("little")) return ByteOrder::LittleEndian;
    if (s == QLatin1String("big"))    return ByteOrder::BigEndian;
    return ByteOrder::Default;
}

inline QString registerTypeToString(RegisterType type)
{
    switch (type) {
    case RegisterType::Coil:            return QStringLiteral("coil");
    case RegisterType::DiscreteInput:   return QStringLiteral("discrete_input");
    case RegisterType::HoldingRegister: return QStringLiteral("holding_register");
    case RegisterType::InputRegister:   return QStringLiteral("input_register");
    default:                            return QStringLiteral("unknown");
    }
}

inline RegisterType registerTypeFromString(const QString &s)
{
    const QString n = s.trimmed().toLower().remove(QLatin1Char(' ')).remove(QLatin1Char('_'));
    if (n == QLatin1String("coil"))            return RegisterType::Coil;
    if (n == QLatin1String("discreteinput"))   return RegisterType::DiscreteInput;
    if (n == QLatin1String("holdingregister")) return RegisterType::HoldingRegister;
    if (n == QLatin1String("inputregister"))   return RegisterType::InputRegister;
    return RegisterType::Unknown;
}

} // namespace Model
} // namespace DataCollection

Q_DECLARE_METATYPE(DataCollection::Model::RegisterConfig)
Q_DECLARE_METATYPE(DataCollection::Model::PollingConfig)
Q_DECLARE_METATYPE(DataCollection::Model::DeviceConnection)
Q_DECLARE_METATYPE(DataCollection::Model::DeviceInfo)
