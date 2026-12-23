#include "ApiServer.h"

#include "../config/AppConfig.h"
#include "../config/SystemConfig.h"
#include "../data_collection/database/DeviceDatabase.h"
#include "../maintenance/BackupManager.h"
#include "../maintenance/RestoreManager.h"
#include "../maintenance/FirmwareUpdate.h"
#include "../data_collection/store/RegisterTable.h"
#include "../data_collection/store/DeviceList.h"
#include "../data_collection/polling/PollingManager.h"
#include "../utils/Logger.h"
#include "../utils/PasswordHash.h"
#include "../utils/BuildInfo.h"
#include "../utils/SystemMonitor.h"
#include "../utils/NetworkPorts.h"
#include "../utils/NetworkSettings.h"
#include "../TrendHandler/TrendFileRecorder.h"
#include "../TrendHandler/TrendFileReader.h"
#include "../hmi/HmiExpr.h"

#include <QCoreApplication>
#include <QHttpHeaders>
#include <QHttpServerRequest>
#include <QHttpServerResponse>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QMutexLocker>
#include <QSet>
#include <QUuid>
#include <QUrlQuery>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QProcess>
#include <QPromise>
#include <QFuture>
#include <QThreadPool>
#include <QTcpServer>
#include <QTimer>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <sys/statvfs.h>
#include <cmath>
#include <algorithm>

using namespace DataCollection;

namespace Api {

ApiServer::ApiServer(Database::DeviceDatabase *db,
                     std::shared_ptr<Store::RegisterTable> registerTable,
                     std::shared_ptr<Store::DeviceList> deviceList,
                     Polling::PollingManager *pollingManager,
                     Util::SystemMonitor *systemMonitor,
                     TrendHandler::TrendFileRecorder *trendFileRecorder,
                     QObject *parent)
    : QObject(parent)
    , m_db(db)
    , m_registerTable(std::move(registerTable))
    , m_deviceList(std::move(deviceList))
    , m_pollingManager(pollingManager)
    , m_systemMonitor(systemMonitor)
    , m_trendFileRecorder(trendFileRecorder)
{
    m_sessionClock.start();
    setSessionTimeout(SystemConfig::config().loginSecurity.sessionTimeoutMinutes);
}

ApiServer::~ApiServer()
{
    stop();
}

bool ApiServer::start(quint16 port, QString& error)
{
    setupRoutes();

#ifdef SR_API_LOCAL_ONLY
    // Product: only lighttpd on the device reaches the API (see CMakeLists.txt).
    const QHostAddress listenAddress = QHostAddress::LocalHost;
#else
    const QHostAddress listenAddress = QHostAddress::Any;
#endif
    auto *tcpServer = new QTcpServer(this);
    if (!tcpServer->listen(listenAddress, port)) {
        error = QStringLiteral("ApiServer failed to listen on port %1: %2")
        .arg(port).arg(tcpServer->errorString());
        delete tcpServer;
        return false;
    }

    if (!m_server.bind(tcpServer)) {
        error = QStringLiteral("ApiServer failed to bind TCP server on port %1").arg(port);
        delete tcpServer;
        return false;
    }

    Util::Logger::info(QStringLiteral("ApiServer listening on %1:%2").arg(listenAddress.toString()).arg(port));
    return true;
}

void ApiServer::stop()
{
    // QHttpServer는 소멸 시 자동 정리
}

// ---------------------------------------------------------------------------
// Route Setup : route(URL, HTTP Method, handler(RAMDA)))
// ---------------------------------------------------------------------------
void ApiServer::setupRoutes()
{
    // Authotification
    m_server.route("/api/login",  QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handleLogin(req); });
    m_server.route("/api/logout", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handleLogout(req); });
    m_server.route("/api/session", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleSession(req); });

    // Dashboard
    m_server.route("/api/dashboard", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetDashboard(req); });

    // Polling Control
    m_server.route("/api/polling/status", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetPollingStatus(req); });
    m_server.route("/api/polling/start", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handleStartPolling(req); });
    m_server.route("/api/polling/stop", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handleStopPolling(req); });


    // Device List
    m_server.route("/api/devices", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetDevices(req); });
    m_server.route("/api/devices/status", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetDeviceStatus(req); });
    m_server.route("/api/devices", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostDevice(req); });
    m_server.route("/api/devices/<arg>", QHttpServerRequest::Method::Put,
                   [this](const QString &id, const QHttpServerRequest &req) { return handlePutDevice(req, id); });
    m_server.route("/api/devices/<arg>", QHttpServerRequest::Method::Delete,
                   [this](const QString &id, const QHttpServerRequest &req) { return handleDeleteDevice(req, id); });

    // registers.
    m_server.route("/api/devices/<arg>/registers", QHttpServerRequest::Method::Get,
                   [this](const QString &id, const QHttpServerRequest &req) { return handleGetRegisters(req, id); });
    m_server.route("/api/devices/<arg>/registers", QHttpServerRequest::Method::Post,
                   [this](const QString &id, const QHttpServerRequest &req) { return handlePostRegister(req, id); });
    m_server.route("/api/registers/unified-id/check", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleCheckUnifiedId(req); });
    m_server.route("/api/registers/<arg>", QHttpServerRequest::Method::Put,
                   [this](const QString &id, const QHttpServerRequest &req) { return handlePutRegister(req, id); });
    m_server.route("/api/registers/<arg>", QHttpServerRequest::Method::Delete,
                   [this](const QString &id, const QHttpServerRequest &req) { return handleDeleteRegister(req, id); });
    m_server.route("/api/registers/<arg>/write", QHttpServerRequest::Method::Post,
                   [this](const QString &id, const QHttpServerRequest &req) { return handleWriteRegister(req, id); });


    // realtime update.
    m_server.route("/api/registers/realtime", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetRealtime(req); });

    // logs
    m_server.route("/api/logs", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetLogs(req); });


    // User  : To Route order being alright Keep order 
    m_server.route("/api/users", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetUsers(req); });
    m_server.route("/api/users", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostUser(req); });
    m_server.route("/api/users/login-history", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetLoginHistory(req); });
    m_server.route("/api/users/login-history", QHttpServerRequest::Method::Delete,
                   [this](const QHttpServerRequest &req) { return handleDeleteLoginHistory(req); });
    m_server.route("/api/users/security-policy", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetSecurityPolicy(req); });
    m_server.route("/api/users/security-policy", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutSecurityPolicy(req); });

    m_server.route("/api/users/<arg>", QHttpServerRequest::Method::Delete,
                   [this](const QString &username, const QHttpServerRequest &req) {
                       return handleDeleteUser(req, username); });
    m_server.route("/api/users/<arg>", QHttpServerRequest::Method::Put,
                   [this](const QString &username, const QHttpServerRequest &req) {
                       return handlePutUser(req, username); });
    m_server.route("/api/users/<arg>/password", QHttpServerRequest::Method::Put,
                   [this](const QString &username, const QHttpServerRequest &req) {
                       return handlePutUserPassword(req, username); });
    m_server.route("/api/users/<arg>/status", QHttpServerRequest::Method::Put,
                   [this](const QString &username, const QHttpServerRequest &req) {
                       return handlePutUserStatus(req, username); });

    // System config
    m_server.route("/api/config", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetConfig(req); });
    m_server.route("/api/config/reset", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostConfigReset(req); });
    m_server.route("/api/config/network", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutConfigNetwork(req); });
    m_server.route("/api/config/serial", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutConfigSerial(req); });
    m_server.route("/api/config/system", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutConfigSystem(req); });
    m_server.route("/api/config/modbus-server", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutConfigModbusServer(req); });
    m_server.route("/api/system/restart", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostRestart(req); });
    m_server.route("/api/system/network", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetSystemNetwork(req); });
    m_server.route("/api/system/network", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutSystemNetwork(req); });
    m_server.route("/api/system/firmware", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetFirmware(req); });
    m_server.route("/api/system/firmware", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostFirmware(req); });
    m_server.route("/api/system/firmware", QHttpServerRequest::Method::Delete,
                   [this](const QHttpServerRequest &req) { return handleDeleteFirmware(req); });
    m_server.route("/api/system/firmware/apply", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostFirmwareApply(req); });
    m_server.route("/api/system/info", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetSystemInfo(req); });

    m_server.route("/api/maintenance/backup", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetBackup(req); });
    m_server.route("/api/maintenance/restore/validate", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handleRestoreValidate(req); });
    m_server.route("/api/maintenance/restore/apply", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handleRestoreApply(req); });
    m_server.route("/api/maintenance/factory-reset", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostFactoryReset(req); });
    m_server.route("/api/system/resources", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetSystemResources(req); });

    m_server.route("/api/system/time", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetSystemTime(req); });
    m_server.route("/api/system/ntp", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutSystemNtp(req); });
    m_server.route("/api/system/timezone", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutSystemTimezone(req); });
    m_server.route("/api/system/time", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutSystemTime(req); });
    m_server.route("/api/system/language", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetSystemLanguage(req); });
    m_server.route("/api/system/language", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutSystemLanguage(req); });

    // HMI Tags
    m_server.route("/api/hmi/tags", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetHmiTags(req); });
    m_server.route("/api/hmi/tags", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostHmiTag(req); });
    m_server.route("/api/hmi/tags/<arg>", QHttpServerRequest::Method::Get,
                   [this](const QString &id, const QHttpServerRequest &req) { return handleGetHmiTag(req, id); });
    m_server.route("/api/hmi/tags/<arg>", QHttpServerRequest::Method::Put,
                   [this](const QString &id, const QHttpServerRequest &req) { return handlePutHmiTag(req, id); });
    m_server.route("/api/hmi/tags/<arg>", QHttpServerRequest::Method::Delete,
                   [this](const QString &id, const QHttpServerRequest &req) { return handleDeleteHmiTag(req, id); });
    m_server.route("/api/hmi/values", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetHmiValues(req); });
    m_server.route("/api/hmi/write", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostHmiWrite(req); });
    m_server.route("/api/hmi/eval", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostHmiEval(req); });

    // HMI Project / Screens
    m_server.route("/api/hmi/project", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetHmiProject(req); });
    m_server.route("/api/hmi/project", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutHmiProject(req); });
    m_server.route("/api/hmi/screens", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostHmiScreen(req); });
    m_server.route("/api/hmi/export", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetHmiExport(req); });
    m_server.route("/api/hmi/import/validate", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostHmiImport(req, false); });
    m_server.route("/api/hmi/import/apply", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostHmiImport(req, true); });
    m_server.route("/api/hmi/screens/<arg>", QHttpServerRequest::Method::Get,
                   [this](const QString &id, const QHttpServerRequest &req) { return handleGetHmiScreen(req, id); });
    m_server.route("/api/hmi/screens/<arg>", QHttpServerRequest::Method::Put,
                   [this](const QString &id, const QHttpServerRequest &req) { return handlePutHmiScreen(req, id); });
    m_server.route("/api/hmi/screens/<arg>", QHttpServerRequest::Method::Delete,
                   [this](const QString &id, const QHttpServerRequest &req) { return handleDeleteHmiScreen(req, id); });

    m_server.route("/api/trend/config", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetTrendConfig(req); });
    m_server.route("/api/trend/config", QHttpServerRequest::Method::Put,
                   [this](const QHttpServerRequest &req) { return handlePutTrendConfig(req); });

    // Trend File
    m_server.route("/api/tfile/start", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostTfileStart(req); });
    m_server.route("/api/tfile/stop", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &req) { return handlePostTfileStop(req); });
    m_server.route("/api/tfile/status", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetTfileStatus(req); });
    m_server.route("/api/tfile/files", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetTfileFiles(req); });
    m_server.route("/api/tfile/files/<arg>", QHttpServerRequest::Method::Delete,
                   [this](const QString &fn, const QHttpServerRequest &req) { return handleDeleteTfileFile(req, fn); });
    m_server.route("/api/tfile/header", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetTfileHeader(req); });
    m_server.route("/api/tfile/latest", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetTfileLatest(req); });
    m_server.route("/api/tfile/sample", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &req) { return handleGetTfileSample(req); });

    // CORS preflight — QHttpServer가 /** 와일드카드를 미지원하므로 깊이별 등록 (최대 4단계)
    auto optionsHandler1 = [](const QString &, const QHttpServerRequest &) {
        return QHttpServerResponse(QHttpServerResponse::StatusCode::NoContent);
    };
    auto optionsHandler2 = [](const QString &, const QString &, const QHttpServerRequest &) {
        return QHttpServerResponse(QHttpServerResponse::StatusCode::NoContent);
    };
    auto optionsHandler3 = [](const QString &, const QString &, const QString &, const QHttpServerRequest &) {
        return QHttpServerResponse(QHttpServerResponse::StatusCode::NoContent);
    };
    auto optionsHandler4 = [](const QString &, const QString &, const QString &, const QString &, const QHttpServerRequest &) {
        return QHttpServerResponse(QHttpServerResponse::StatusCode::NoContent);
    };
    m_server.route("/<arg>",                   QHttpServerRequest::Method::Options, optionsHandler1);
    m_server.route("/<arg>/<arg>",             QHttpServerRequest::Method::Options, optionsHandler2);
    m_server.route("/<arg>/<arg>/<arg>",       QHttpServerRequest::Method::Options, optionsHandler3);
    m_server.route("/<arg>/<arg>/<arg>/<arg>", QHttpServerRequest::Method::Options, optionsHandler4);

#ifndef SR_API_LOCAL_ONLY
    // DEV builds only: every response gets CORS headers so a page served from a PC
    // can call the device's API directly. The product is same-origin via lighttpd.
    // Start from the existing headers: on Qt 6.11 (unlike 6.8) Content-Type and
    // Content-Disposition live in the same header list, so a fresh QHttpHeaders drops them.
    m_server.addAfterRequestHandler(this, [](const QHttpServerRequest &, QHttpServerResponse &resp) {
        QHttpHeaders h = resp.headers();
        h.append(QLatin1String("Access-Control-Allow-Origin"),  QLatin1String("*"));
        h.append(QLatin1String("Access-Control-Allow-Methods"), QLatin1String("GET, POST, PUT, DELETE, OPTIONS"));
        h.append(QLatin1String("Access-Control-Allow-Headers"), QLatin1String("Content-Type, Authorization"));
        resp.setHeaders(std::move(h));
    });
#endif
}

// ---------------------------------------------------------------------------
// Helper
// ---------------------------------------------------------------------------
//---------------------------------------------------------------------------//
// A query parameter as a browser sends it (URLSearchParams / form encoding):
// '+' is a space and every %xx is decoded, including delimiters such as
// %2C (,) and %3A (:), which QUrlQuery leaves encoded by default.
//---------------------------------------------------------------------------//
static QString queryValue(const QUrlQuery &query, const QString &key)
{
    QByteArray raw = query.queryItemValue(key, QUrl::FullyEncoded).toLatin1();
    raw.replace('+', ' ');
    return QUrl::fromPercentEncoding(raw);
}

// Every error response carries a body: { "error": "<reason>" }.
static QHttpServerResponse jsonError(const QString &message, QHttpServerResponse::StatusCode status)
{
    QJsonObject e;
    e[QLatin1String("error")] = message;
    return QHttpServerResponse(e, status);
}

std::optional<QHttpServerResponse> ApiServer::requireAuth(const QHttpServerRequest &request, RequiredRole required) const
{
    const QByteArray auth = request.value("Authorization");

    if (auth.isEmpty()){
        return jsonError(QStringLiteral("Authentication required"), QHttpServerResponse::StatusCode::Unauthorized);
    }

    const QString token = bearerToken(request);

    QString username;
    bool expired = false;
    {
        QMutexLocker locker(&m_sessionMutex);

        auto it = m_sessions.find(token);
        if (it == m_sessions.end()){
            // Tell a session pushed out by the login limit apart from any other.
            if (m_evictedTokens.contains(token))
                return jsonError(QStringLiteral("Session ended by a newer login (max %1 sessions)")
                                     .arg(SR_MAX_WEB_SESSIONS),
                                 QHttpServerResponse::StatusCode::Unauthorized);
            return jsonError(QStringLiteral("Session not found"), QHttpServerResponse::StatusCode::Unauthorized);
        }

        // With a timeout set, a session ends after that long without a request.
        const qint64 now = m_sessionClock.elapsed();
        username = it->username;
        if (m_sessionTimeoutMs > 0 && now - it->lastUsedMs > m_sessionTimeoutMs) {
            m_sessions.erase(it);
            expired = true;
        } else {
            it->lastUsedMs = now;
        }
    }

    if (expired) {
        Util::Logger::info(QStringLiteral("Session expired: %1").arg(username));
        return jsonError(QStringLiteral("Session expired"), QHttpServerResponse::StatusCode::Unauthorized);
    }

    if (required == RequiredRole::Any)
        return std::nullopt;

    QString dbError;
    bool found = false;
    
    const Model::UserInfo user = m_db->loadUser(username, found, dbError);
    if (!found || !dbError.isEmpty())
        return jsonError(QStringLiteral("User not found"), QHttpServerResponse::StatusCode::Unauthorized);

    const bool isAdmin   = (user.role == Model::UserRole::Admin);
    const bool isManager = (user.role == Model::UserRole::Manager);

    if (required == RequiredRole::AdminOnly && !isAdmin) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("Admin role required");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Forbidden);
    }

    if (required == RequiredRole::ManagerOrAbove && !isAdmin && !isManager) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("Manager or Admin role required");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Forbidden);
    }

    return std::nullopt;
}

QString ApiServer::createSession(const QString &username)
{
    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);

    //-----------------------------------------------------------//
    // At most SR_MAX_WEB_SESSIONS at a time. The new login always
    // succeeds. Expired sessions (timeout set) are dropped first; if
    // that is not enough the session idle the longest makes room,
    // which also clears sessions left by closed browsers. Its token is
    // remembered for a while so its next request can be told why it
    // ended.
    //-----------------------------------------------------------//
    QStringList expiredUsers;
    QStringList endedUsers;
    {
        QMutexLocker locker(&m_sessionMutex);
        const qint64 now = m_sessionClock.elapsed();

        if (m_sessionTimeoutMs > 0) {
            for (auto it = m_sessions.begin(); it != m_sessions.end(); ) {
                if (now - it->lastUsedMs > m_sessionTimeoutMs) {
                    expiredUsers.append(it->username);
                    it = m_sessions.erase(it);
                } else {
                    ++it;
                }
            }
        }

        while (m_sessions.size() >= SR_MAX_WEB_SESSIONS) {
            auto oldest = m_sessions.begin();
            for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it)
                if (it->lastUsedMs < oldest->lastUsedMs)
                    oldest = it;

            endedUsers.append(oldest->username);
            m_evictedTokens.append(oldest.key());
            while (m_evictedTokens.size() > 32)
                m_evictedTokens.removeFirst();
            m_sessions.erase(oldest);
        }

        m_sessions.insert(token, Session{username, now});
    }

    for (const QString &user : std::as_const(expiredUsers))
        Util::Logger::info(QStringLiteral("Session expired: %1").arg(user));
    for (const QString &user : std::as_const(endedUsers))
        Util::Logger::info(QStringLiteral("Session of %1 ended: %2 logged in and at most %3 sessions are allowed")
                               .arg(user, username).arg(SR_MAX_WEB_SESSIONS));

    return token;
}

QString ApiServer::removeSession(const QString &token)
{
    QMutexLocker locker(&m_sessionMutex);
    return m_sessions.take(token).username;
}

int ApiServer::removeUserSessions(const QString &username, const QString &exceptToken)
{
    QMutexLocker locker(&m_sessionMutex);
    int removed = 0;
    for (auto it = m_sessions.begin(); it != m_sessions.end(); ) {
        if (it->username == username && it.key() != exceptToken) {
            it = m_sessions.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

int ApiServer::removeOtherSessions(const QString &exceptToken)
{
    QMutexLocker locker(&m_sessionMutex);
    const int before = static_cast<int>(m_sessions.size());
    const auto kept = m_sessions.value(exceptToken);
    const bool hadCaller = m_sessions.contains(exceptToken);
    m_sessions.clear();
    if (hadCaller)
        m_sessions.insert(exceptToken, kept);
    return before - static_cast<int>(m_sessions.size());
}

void ApiServer::setSessionTimeout(int minutes)
{
    QMutexLocker locker(&m_sessionMutex);
    m_sessionTimeoutMs = minutes > 0 ? static_cast<qint64>(minutes) * 60 * 1000 : 0;
}

QString ApiServer::bearerToken(const QHttpServerRequest &request)
{
    return QString::fromUtf8(request.value("Authorization"))
        .remove(QStringLiteral("Bearer ")).trimmed();
}

//---------------------------------------------------------------------------//
// The address of the PC behind a request, for the login history and logs.
// Browsers reach the API through lighttpd on the device, so the peer is the
// loopback and the PC is the last X-Forwarded-For entry lighttpd appended.
// The header is read only from the loopback: a client that reaches the API
// directly (DEV builds) cannot set its own address. IPv4 is shown without the
// ::ffff: prefix.
//---------------------------------------------------------------------------//
static QString plainAddress(const QHostAddress &address)
{
    bool isV4 = false;
    const quint32 v4 = address.toIPv4Address(&isV4);
    return isV4 ? QHostAddress(v4).toString() : address.toString();
}

QString ApiServer::clientAddress(const QHttpServerRequest &request)
{
    const QHostAddress peer = request.remoteAddress();
    bool isV4 = false;
    const quint32 v4 = peer.toIPv4Address(&isV4);
    if (isV4 ? QHostAddress(v4).isLoopback() : peer.isLoopback()) {
        const QString forwarded = QString::fromLatin1(request.value("X-Forwarded-For"))
                                      .section(QLatin1Char(','), -1).trimmed();
        const QHostAddress pc(forwarded);
        if (!pc.isNull())
            return plainAddress(pc);
    }
    return plainAddress(peer);
}

bool ApiServer::rejectIfPolling(QHttpServerResponse &out) const
{
    if (!m_pollingManager->isRunning()) return false;

    QJsonObject body;
    body["error"] = QStringLiteral("Polling is running. Stop polling before modifying configuration.");
    out = QHttpServerResponse(body, QHttpServerResponse::StatusCode::Conflict);
    return true;
}

// ---------------------------------------------------------------------------
// Authenticate Handling
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleLogin(const QHttpServerRequest &request)
{
    const QJsonDocument doc = QJsonDocument::fromJson(request.body());

    if (!doc.isObject()){
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);
    }

    const QJsonObject body = doc.object();
    const QString username = body.value("username").toString();
    const QString password = body.value("password").toString();
    const QString ip       = clientAddress(request);

    const AppConfig cfg = loadConfig(QStringLiteral(SR_CONFIG_FILE));

    QString dbError;
    const Model::LoginResult result =
        m_db->validateUser(username, 
                        password, 
                        ip,
                        cfg.loginSecurity.maxFailedAttempts, 
                        dbError);

    using LR = Model::LoginResult;

    Model::LoginHistoryEntry hist;
    hist.username = username;
    hist.action   = QStringLiteral("login");
    hist.ip       = ip;

    switch (result) {
    case LR::Success: {
        hist.result = QStringLiteral("success");
        QString histError;
        m_db->insertLoginHistory(hist, histError);

        const QString token = createSession(username);
        Util::Logger::info(QStringLiteral("User logged in: %1 from %2").arg(username, ip));
        QJsonObject resp;
        resp[QLatin1String("token")] = token;
        return QHttpServerResponse(resp);
    }
    case LR::AccountDisabled: {
        hist.result = QStringLiteral("account_disabled");
        QString histError;
        m_db->insertLoginHistory(hist, histError);

        Util::Logger::warning(QStringLiteral("Login denied (disabled): %1 from %2").arg(username, ip));
        QJsonObject err;
        err[QLatin1String("error")]  = QStringLiteral("Account is disabled.");
        err[QLatin1String("reason")] = QStringLiteral("disabled");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Forbidden);
    }
    case LR::AccountLocked: {
        hist.result = QStringLiteral("account_locked");
        QString histError;
        m_db->insertLoginHistory(hist, histError);

        Util::Logger::warning(QStringLiteral("Login denied (locked): %1 from %2").arg(username, ip));
        QJsonObject err;
        err[QLatin1String("error")]  = QStringLiteral("Account is locked. Contact administrator.");
        err[QLatin1String("reason")] = QStringLiteral("locked");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Forbidden);
    }
    case LR::AccountJustLocked: {
        hist.result = QStringLiteral("account_locked");
        QString histError;
        m_db->insertLoginHistory(hist, histError);

        Util::Logger::warning(QStringLiteral("Account locked: %1 from %2 (max attempts reached)").arg(username, ip));
        QJsonObject err;
        err[QLatin1String("error")]  = QStringLiteral("Account is locked. Contact administrator.");
        err[QLatin1String("reason")] = QStringLiteral("locked");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Forbidden);
    }
    default: {
        hist.result = QStringLiteral("invalid_password");
        QString histError;
        m_db->insertLoginHistory(hist, histError);

        Util::Logger::warning(QStringLiteral("Login failed (bad credentials): %1 from %2").arg(username, ip));
        return jsonError(QStringLiteral("Invalid username or password"), QHttpServerResponse::StatusCode::Unauthorized);
    }
    }
}

QHttpServerResponse ApiServer::handleLogout(const QHttpServerRequest &request)
{
    const QString username = removeSession(bearerToken(request));
    const QString ip       = clientAddress(request);

    if (!username.isEmpty()) {
        Model::LoginHistoryEntry hist;
        hist.username = username;
        hist.action   = QStringLiteral("logout");
        hist.result   = QStringLiteral("success");
        hist.ip       = ip;
        QString histError;
        m_db->insertLoginHistory(hist, histError);
        Util::Logger::info(QStringLiteral("User logged out: %1 from %2").arg(username, ip));
    }

    return QHttpServerResponse(QHttpServerResponse::StatusCode::Ok);
}

QHttpServerResponse ApiServer::handleSession(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    QJsonObject resp;
    resp["valid"] = true;

    // Who is signed in, so the UI can decide what to offer without listing users.
    const QString username = sessionUsername(request);
    QString dbError;
    bool found = false;
    const Model::UserInfo user = m_db->loadUser(username, found, dbError);
    resp["username"] = username;
    resp["role"]     = found ? QJsonValue(Model::userRoleToString(user.role)) : QJsonValue();
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// Polling Control Handler
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Dashboard — unified snapshot for the dashboard page
// ---------------------------------------------------------------------------
// Raw words of a register as read from the device, already in word order
// (high word first; byteOrder was applied when the value was collected).
// Coils and discrete inputs give one 0/1 entry per bit. null until a value arrives.
static QJsonValue rawWordsJson(const Model::RegisterState &r)
{
    if (!r.lastUpdated.isValid())
        return QJsonValue();

    QJsonArray words;
    if (r.config.type == Model::RegisterType::Coil ||
        r.config.type == Model::RegisterType::DiscreteInput) {
        for (bool bit : r.rawCoils)
            words.append(bit ? 1 : 0);
    } else {
        for (quint16 w : r.rawRegisters)
            words.append(static_cast<int>(w));
    }
    return words.isEmpty() ? QJsonValue() : QJsonValue(words);
}

QHttpServerResponse ApiServer::handleGetDashboard(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    static constexpr int kDashAlertLimit    = 20;
    static constexpr int kDashLogLimit      = 20;
    static constexpr int kDashRealtimeLimit = 20;

    // ── 1. Devices + KPI ────────────────────────────────────────────────────
    const QList<Model::DeviceInfo> devices = m_deviceList->getAll();

    int okCount      = 0;
    int errorCount   = 0;
    int unknownCount = 0;

    QJsonArray devArr;
    for (const Model::DeviceInfo &d : devices) {
        QString stateStr;
        switch (d.status.state) {
        case Model::DeviceInfo::Status::State::Ok:
            stateStr = QStringLiteral("ok");
            ++okCount;
            break;
        case Model::DeviceInfo::Status::State::Error:
            stateStr = QStringLiteral("error");
            ++errorCount;
            break;
        default:
            stateStr = QStringLiteral("unknown");
            ++unknownCount;
            break;
        }

        QJsonObject obj;
        obj["id"]               = d.id;
        obj["name"]             = d.name;
        obj["deviceCode"]       = d.deviceCode;
        obj["connType"]         = Model::connectionTypeToString(d.connection.type);
        obj["protocol"]         = Model::protocolToString(d.connection.protocol);
        obj["state"]            = stateStr;
        obj["lastPollDurationMs"] = d.status.lastPollDurationMs;
        obj["consecutiveErrors"]  = d.status.consecutiveErrors;
        obj["lastError"]          = d.status.lastError;
        devArr.append(obj);
    }

    // ── 2. Alerts — WARN + ERROR logs, newest first ─────────────────────────
    QString alertErr;
    Util::Logger::Query alertQuery;
    alertQuery.levels = { Util::LogLevel::Warn, Util::LogLevel::Error };
    const QList<Util::LogEntry> alertEntries =
        Util::Logger::fetch(alertQuery, kDashAlertLimit, 0, alertErr);

    QJsonArray alertArr;
    for (const Util::LogEntry &e : alertEntries) {
        QJsonObject obj;
        obj["id"]        = e.id;
        obj["timestamp"] = e.timestamp;
        obj["level"]     = Util::logLevelToString(e.level);
        obj["message"]   = e.message;
        alertArr.append(obj);
    }

    // ── 3. Realtime registers (top N, newest by lastUpdated) ────────────────
    const QList<Model::RegisterState> allRegs = m_registerTable->states();
    const QDateTime now = QDateTime::currentDateTimeUtc();

    QJsonArray realtimeArr;
    int realtimeCount = 0;
    for (const Model::RegisterState &r : allRegs) {
        if (realtimeCount >= kDashRealtimeLimit)
            break;

        const Model::DataQuality quality = Model::computeQuality(r, now);

        QJsonObject obj;
        obj["id"]           = r.config.unifiedAddress;
        obj["tagName"]      = r.config.tagName;
        obj["displayName"]  = r.config.displayName;
        obj["deviceId"]     = r.config.deviceId;
        obj["localAddress"] = r.config.localAddress;
        obj["sourceType"]   = Model::registerTypeToString(r.config.type);
        obj["unit"]         = r.config.unit;
        obj["scale"]        = r.config.scale;
        obj["rawWord"]      = r.rawRegisters.isEmpty() ? 0 : static_cast<int>(r.rawRegisters.first());
        obj["rawWords"]     = rawWordsJson(r);
        obj["isSigned"]     = r.config.isSigned;
        obj["length"]       = r.config.length;
        obj["minValue"]     = r.config.minValue;
        obj["maxValue"]     = r.config.maxValue;
        obj["bitLabels"]    = r.config.bitLabels;
        obj["readOnly"]     = r.config.readOnly;
        obj["isValid"]      = r.isValid;
        obj["quality"]      = Model::dataQualityToString(quality);
        obj["lastUpdated"]  = r.lastUpdated.toString(Qt::ISODate);
        obj["errorMessage"] = r.errorMessage;
        realtimeArr.append(obj);
        ++realtimeCount;
    }

    // ── 4. System logs — INFO only, newest first ────────────────────────────
    QString logErr;
    const QList<Util::LogEntry> logEntries =
        Util::Logger::fetch(Util::Logger::Query{ { Util::LogLevel::Info }, {}, {}, -1 },
                            kDashLogLimit, 0, logErr);

    QJsonArray logArr;
    for (const Util::LogEntry &e : logEntries) {
        QJsonObject obj;
        obj["id"]        = e.id;
        obj["timestamp"] = e.timestamp;
        obj["level"]     = Util::logLevelToString(e.level);
        obj["message"]   = e.message;
        logArr.append(obj);
    }

    // ── 5. Compose response ─────────────────────────────────────────────────
    QJsonObject kpi;
    kpi["totalDevices"]   = devices.size();
    kpi["okDevices"]      = okCount;
    kpi["errorDevices"]   = errorCount;
    kpi["unknownDevices"] = unknownCount;

    QJsonObject polling;
    polling["running"] = m_pollingManager->isRunning();

    QJsonObject resp;
    resp["polling"]           = polling;
    resp["kpi"]               = kpi;
    resp["devices"]           = devArr;
    resp["realtimeRegisters"] = realtimeArr;
    resp["alerts"]            = alertArr;
    resp["logs"]              = logArr;

    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleGetPollingStatus(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    QJsonObject resp;
    resp["running"] = m_pollingManager->isRunning();
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleStartPolling(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    QString error;
    if (!m_pollingManager->start(error)) {
        QJsonObject body;
        body["error"] = error;
        return QHttpServerResponse(body, QHttpServerResponse::StatusCode::Conflict);
    }

    Util::Logger::info(QStringLiteral("Polling started via API."));
    QJsonObject resp;
    resp["running"] = true;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleStopPolling(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    m_pollingManager->stop();
    Util::Logger::info(QStringLiteral("Polling stopped via API."));

    QJsonObject resp;
    resp["running"] = false;
    return QHttpServerResponse(resp);
}


// ---------------------------------------------------------------------------
// Device Handler
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetDevices(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const QList<Model::DeviceInfo> devices = m_deviceList->getAll();

    QJsonArray arr;
    for (const Model::DeviceInfo &d : devices) {
        QJsonObject obj;
        obj["id"]          = d.id;
        obj["deviceCode"]  = d.deviceCode;
        obj["name"]        = d.name;
        obj["displayName"] = d.displayName;
        obj["connType"]    = Model::connectionTypeToString(d.connection.type);
        obj["protocol"]    = Model::protocolToString(d.connection.protocol);
        obj["ipAddress"]   = d.connection.ipAddress;
        obj["tcpPort"]     = d.connection.tcpPort;
        obj["slaveId"]     = d.connection.slaveId;
        obj["timeoutMs"]   = d.connection.timeoutMs;
        obj["intervalMs"]  = d.polling.intervalMs;
        obj["retryCount"]  = d.polling.retryCount;
        obj["pollMode"]    = Model::pollModeToString(d.polling.pollMode);
        obj["byteOrder"]   = Model::byteOrderToString(d.connection.defaultByteOrder);
        obj["enabled"]     = d.enabled;
        arr.append(obj);
    }

    QJsonObject resp;
    resp["devices"] = arr;

    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleGetDeviceStatus(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const QList<Model::DeviceInfo> devices = m_deviceList->getAll();

    QJsonArray arr;
    for (const Model::DeviceInfo &d : devices) {
        QString stateStr;
        switch (d.status.state) {
        case Model::DeviceInfo::Status::State::Ok:    stateStr = QStringLiteral("ok");      break;
        case Model::DeviceInfo::Status::State::Error: stateStr = QStringLiteral("error");   break;
        default:                                      stateStr = QStringLiteral("unknown"); break;
        }

        QJsonObject obj;
        obj["deviceId"]             = d.id;
        obj["deviceCode"]           = d.deviceCode;
        obj["displayName"]          = d.displayName;
        obj["pollMode"]             = Model::pollModeToString(d.polling.pollMode);
        obj["state"]                = stateStr;
        obj["lastPollTimestamp"]    = d.status.lastPollTimestamp;
        obj["lastPollDurationMs"]   = d.status.lastPollDurationMs;
        obj["effectiveIntervalMs"]  = d.status.effectiveIntervalMs;
        obj["consecutiveErrors"]    = d.status.consecutiveErrors;
        obj["lastError"]            = d.status.lastError;
        arr.append(obj);
    }

    QJsonObject resp;
    resp["devices"] = arr;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// Device checks (POST / PUT /api/devices)
// ---------------------------------------------------------------------------
static bool isConnTypeName(const QString &s)
{
    return s == QLatin1String("serial") || s == QLatin1String("tcp");
}

// Returns why the device cannot be saved, or an empty string.
static QString checkDevice(const Model::DeviceInfo &d)
{
    using P = Model::DeviceConnection::Protocol;
    const Model::DeviceConnection &c = d.connection;

    if (d.name.isEmpty())
        return QStringLiteral("name is required");

    // The connection type picks the worker that polls the device.
    if (!Model::protocolMatchesConnection(c))
        return QStringLiteral("protocol %1 cannot be used with connType %2")
            .arg(Model::protocolToString(c.protocol), Model::connectionTypeToString(c.type));

    if (c.type == Model::DeviceConnection::ConnectionType::Tcp) {
        if (QHostAddress(c.ipAddress).protocol() != QAbstractSocket::IPv4Protocol)
            return QStringLiteral("ipAddress must be an IPv4 address");
        if (c.tcpPort < 1 || c.tcpPort > 65535)
            return QStringLiteral("tcpPort must be 1-65535");
    }

    // Station address range of each protocol: Modbus serial 1-247, the Modbus
    // TCP unit ID 0-255, PC-Link two decimal digits.
    int lo = 1, hi = 247;
    if (c.protocol == P::ModbusTcp)                               { lo = 0; hi = 255; }
    else if (c.protocol == P::PcLink || c.protocol == P::PcLinkSum) { lo = 0; hi = 99; }
    if (c.slaveId < lo || c.slaveId > hi)
        return QStringLiteral("slaveId must be %1-%2 for %3").arg(lo).arg(hi).arg(Model::protocolToString(c.protocol));

    if (c.timeoutMs < 100 || c.timeoutMs > 60000)
        return QStringLiteral("timeoutMs must be 100-60000");
    if (d.polling.intervalMs < 100 || d.polling.intervalMs > 3600000)
        return QStringLiteral("intervalMs must be 100-3600000");
    if (d.polling.retryCount < 0 || d.polling.retryCount > 10)
        return QStringLiteral("retryCount must be 0-10");
    return {};
}

// A failed device save: a taken deviceCode is the caller's mistake (409).
static QHttpServerResponse deviceSaveError(const QString &error)
{
    QJsonObject err;
    if (error.contains(QLatin1String("UNIQUE"), Qt::CaseInsensitive)) {
        err["error"] = QStringLiteral("deviceCode already in use");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Conflict);
    }
    err["error"] = error;
    return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
}

QHttpServerResponse ApiServer::handlePostDevice(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)){
        return std::move(*err);
    }

    QHttpServerResponse conflict(QHttpServerResponse::StatusCode::Ok);

    // We can't modify device list while polling data.
    if (rejectIfPolling(conflict)){
        return conflict;
    }

    // The serial polling cycle and the web pages are sized for this many devices.
    if (m_deviceList->getAll().size() >= SR_MAX_DEVICES)
        return jsonError(QStringLiteral("Device limit reached (max %1)").arg(SR_MAX_DEVICES),
                         QHttpServerResponse::StatusCode::Conflict);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());

    if (!doc.isObject()){
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);
    }

    const QJsonObject body = doc.object();
    const QString name = body.value("name").toString().trimmed();
    
    if (name.isEmpty()) {
        QJsonObject err;
        err["error"] = QStringLiteral("name is required");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    Model::DeviceInfo device;
    device.deviceCode   = body.value("deviceCode").toString().trimmed();
    device.name         = name;
    device.displayName  = body.value("displayName").toString(name);

    Model::DeviceConnection &conn = device.connection;
    const QString connTypeStr = body.value("connType").toString(QStringLiteral("serial")).toLower();
    if (!isConnTypeName(connTypeStr)) {
        QJsonObject err;
        err["error"] = QStringLiteral("connType must be 'serial' or 'tcp'");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    conn.type      = Model::connectionTypeFromString(connTypeStr);
    conn.ipAddress = body.value("ipAddress").toString(conn.ipAddress);
    conn.tcpPort   = body.value("tcpPort").toInt(conn.tcpPort);
    conn.slaveId   = body.value("slaveId").toInt(conn.slaveId);
    conn.timeoutMs = body.value("timeoutMs").toInt(conn.timeoutMs);
    const QString byteOrderStr = body.value("byteOrder").toString(QStringLiteral("big")).toLower();
    
    conn.defaultByteOrder = Model::byteOrderFromString(byteOrderStr);
    if (conn.defaultByteOrder == Model::ByteOrder::Default) {
        QJsonObject err;
        err["error"] = QStringLiteral("byteOrder must be 'big' or 'little' for a device: %1").arg(byteOrderStr);
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    // If protocol is empty, set default protocol by connection tye.
    const QString protocolStr = body.value("protocol").toString().toLower();
    if (!protocolStr.isEmpty()) {
        conn.protocol = Model::protocolFromString(protocolStr);
        if (conn.protocol == Model::DeviceConnection::Protocol::Unknown) {
            QJsonObject err;
            err["error"] = QStringLiteral("Unknown protocol: %1").arg(protocolStr);
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
    } else {
        conn.protocol = (conn.type == Model::DeviceConnection::ConnectionType::Tcp)
        ? Model::DeviceConnection::Protocol::ModbusTcp
        : Model::DeviceConnection::Protocol::ModbusRtu;
    }

    device.polling.intervalMs = body.value("intervalMs").toInt(device.polling.intervalMs);
    device.polling.retryCount = body.value("retryCount").toInt(device.polling.retryCount);
    device.polling.pollMode   = Model::pollModeFromString(
        body.value("pollMode").toString(QStringLiteral("auto")));
    device.enabled            = body.value("enabled").toBool(true);

    if (const QString bad = checkDevice(device); !bad.isEmpty()) {
        QJsonObject err;
        err["error"] = bad;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    QString error;
    if (!syncAddDevice(device, error)) {
        Util::Logger::error(QStringLiteral("addDevice failed: %1").arg(error));
        return deviceSaveError(error);
    }

    Util::Logger::info(QStringLiteral("Device added: %1").arg(device.name));
    QJsonObject resp;
    resp["name"]     = device.name;
    resp["pollMode"] = Model::pollModeToString(device.polling.pollMode);
    return QHttpServerResponse(resp, QHttpServerResponse::StatusCode::Created);
}

QHttpServerResponse ApiServer::handlePutDevice(const QHttpServerRequest &request, const QString &id)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    QHttpServerResponse conflict(QHttpServerResponse::StatusCode::Ok);

    // We can't modify device list while polling data.
    if (rejectIfPolling(conflict)){
        return conflict;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const int deviceId = id.toInt();
    Model::DeviceInfo device;

    try {
        device = m_deviceList->get(deviceId);
    } catch (const std::out_of_range &) {
        QJsonObject err;
        err["error"] = QStringLiteral("Device not found");

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::NotFound);
    }

    const QJsonObject body = doc.object();
    if (body.contains("deviceCode"))  device.deviceCode  = body.value("deviceCode").toString().trimmed();
    if (body.contains("name"))        device.name        = body.value("name").toString().trimmed();
    if (body.contains("displayName")) device.displayName = body.value("displayName").toString().trimmed();
    if (body.contains("ipAddress"))   device.connection.ipAddress = body.value("ipAddress").toString();
    if (body.contains("tcpPort"))     device.connection.tcpPort   = body.value("tcpPort").toInt();
    if (body.contains("slaveId"))     device.connection.slaveId   = body.value("slaveId").toInt();
    if (body.contains("timeoutMs"))   device.connection.timeoutMs = body.value("timeoutMs").toInt();
    if (body.contains("intervalMs"))  device.polling.intervalMs   = body.value("intervalMs").toInt();
    if (body.contains("retryCount"))  device.polling.retryCount   = body.value("retryCount").toInt();
    if (body.contains("pollMode"))    device.polling.pollMode     = Model::pollModeFromString(body.value("pollMode").toString());

    if (body.contains("enabled"))     device.enabled              = body.value("enabled").toBool(device.enabled);

    if (body.contains("byteOrder")) {
        const QString byteOrderStr = body.value("byteOrder").toString().toLower();
        device.connection.defaultByteOrder = Model::byteOrderFromString(byteOrderStr);

        if (device.connection.defaultByteOrder == Model::ByteOrder::Default) {
            QJsonObject err;
            err["error"] = QStringLiteral("byteOrder must be 'big' or 'little' for a device: %1").arg(byteOrderStr);

            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
    }

    if (body.contains("connType")) {
        const QString connTypeStr = body.value("connType").toString().toLower();
        if (!isConnTypeName(connTypeStr)) {
            QJsonObject err;
            err["error"] = QStringLiteral("connType must be 'serial' or 'tcp'");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
        device.connection.type = Model::connectionTypeFromString(connTypeStr);
    }

    if (body.contains("protocol")) {
        const QString protocolStr = body.value("protocol").toString().toLower();
        device.connection.protocol = Model::protocolFromString(protocolStr);

        if (device.connection.protocol == Model::DeviceConnection::Protocol::Unknown) {
            QJsonObject err;
            err["error"] = QStringLiteral("Unknown protocol: %1").arg(protocolStr);

            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
    }

    if (const QString bad = checkDevice(device); !bad.isEmpty()) {
        QJsonObject err;
        err["error"] = bad;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    QString error;
    if (!syncUpdateDevice(device, error)) {
        Util::Logger::error(QStringLiteral("updateDevice failed: %1").arg(error));
        return deviceSaveError(error);
    }

    Util::Logger::info(QStringLiteral("Device updated: id=%1").arg(deviceId));
    QJsonObject resp;
    resp["ok"]       = true;
    resp["pollMode"] = Model::pollModeToString(device.polling.pollMode);
    if (device.polling.pollMode == Model::PollingConfig::PollMode::Manual
        && device.status.lastPollDurationMs > 0
        && device.polling.intervalMs < static_cast<int>(device.status.lastPollDurationMs * 1.2)) {
        // warningCode and the two numbers let the web show its own wording.
        resp["warning"] = QStringLiteral("Polling interval (%1 ms) is shorter than the measured poll time (%2 ms)")
                          .arg(device.polling.intervalMs).arg(device.status.lastPollDurationMs);
        resp["warningCode"]        = QStringLiteral("interval_shorter_than_poll");
        resp["intervalMs"]         = device.polling.intervalMs;
        resp["lastPollDurationMs"] = static_cast<qint64>(device.status.lastPollDurationMs);
    }
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleDeleteDevice(const QHttpServerRequest &request, const QString &id)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    QHttpServerResponse conflict(QHttpServerResponse::StatusCode::Ok);

    if (rejectIfPolling(conflict)) 
        return conflict;

    if (!m_deviceList->contains(id.toInt()))
        return jsonError(QStringLiteral("Device not found"), QHttpServerResponse::StatusCode::NotFound);

    QString error;
    if (!syncDeleteDevice(id.toInt(), error)) {
        Util::Logger::error(QStringLiteral("deleteDevice failed: %1").arg(error));
        return jsonError(error, QHttpServerResponse::StatusCode::InternalServerError);
    }

    Util::Logger::info(QStringLiteral("Device deleted: id=%1").arg(id));
    return QHttpServerResponse(QHttpServerResponse::StatusCode::Ok);
}

// ---------------------------------------------------------------------------
// Register Handler
// ---------------------------------------------------------------------------

// Registers of every device together; SR_MAX_REGISTERS limits this sum.
static int totalRegisterCount(const QList<Model::DeviceInfo> &devices)
{
    int count = 0;
    for (const Model::DeviceInfo &d : devices)
        count += d.registers.size();
    return count;
}

QHttpServerResponse ApiServer::handleGetRegisters(const QHttpServerRequest &request,
                                                  const QString &deviceId)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    Model::DeviceInfo device;
    try {
        device = m_deviceList->get(deviceId.toInt());
    } catch (const std::out_of_range &) {
        QJsonObject err;
        err["error"] = QStringLiteral("Device not found");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::NotFound);
    }

    QJsonArray arr;
    for (const Model::RegisterConfig &f : device.registers) {
        QJsonObject obj;
        obj["id"]          = f.id;
        obj["tagName"]     = f.tagName;
        obj["displayName"] = f.displayName;
        obj["localAddress"]    = f.localAddress;
        obj["type"]            = Model::registerTypeToString(f.type);
        obj["readOnly"]        = f.readOnly;
        obj["length"]          = f.length;
        obj["unit"]            = f.unit;
        obj["scale"]           = f.scale;
        obj["isSigned"]        = f.isSigned;
        obj["bitLabels"]       = f.bitLabels;
        obj["minValue"]        = f.minValue;
        obj["maxValue"]        = f.maxValue;
        obj["byteOrder"]       = Model::byteOrderToString(f.byteOrder);
        obj["unifiedAddress"]  = f.unifiedAddress;

        arr.append(obj);
    }

    QJsonObject resp;
    resp["registers"] = arr;
    resp["totalRegisters"] = totalRegisterCount(m_deviceList->getAll());
    resp["maxRegisters"]   = SR_MAX_REGISTERS;
    return QHttpServerResponse(resp);
}

// Modbus writes only coils and holding registers; input registers and discrete
// inputs are read-only whatever the register or tag says.
static bool isWritableRegister(const Model::RegisterConfig &reg)
{
    return !reg.readOnly
        && (reg.type == Model::RegisterType::Coil || reg.type == Model::RegisterType::HoldingRegister);
}

// Register checks shared by POST and PUT. Returns the reason, or an empty string.
static QString checkRegister(const Model::RegisterConfig &r)
{
    if (r.length < 1 || r.length > 4)
        return QStringLiteral("length must be 1-4");
    if (r.localAddress < 0 || r.localAddress > 65535)
        return QStringLiteral("localAddress must be 0-65535");
    if (r.unifiedAddress >= 0
        && (r.unifiedAddress < Model::kManualUnifiedIdMin || r.unifiedAddress > Model::kManualUnifiedIdMax))
        return QStringLiteral("Manual unifiedAddress must be %1-%2")
            .arg(Model::kManualUnifiedIdMin).arg(Model::kManualUnifiedIdMax);
    if (!std::isfinite(r.scale) || r.scale == 0.0)
        return QStringLiteral("scale must be a non-zero number");
    return {};
}

QHttpServerResponse ApiServer::handlePostRegister(const QHttpServerRequest &request,
                                                  const QString &deviceId)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    QHttpServerResponse conflict(QHttpServerResponse::StatusCode::Ok);

    // We can't modify device list while polling data.
    if (rejectIfPolling(conflict)){
        return conflict;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    //-----------------------------------------------------------//
    // Register limit for all devices together (2026-12-16).
    // A system already over it keeps its registers; only adding is refused.
    //-----------------------------------------------------------//
    {
        const int devId = deviceId.toInt();
        const QList<Model::DeviceInfo> devices = m_deviceList->getAll();
        if (std::none_of(devices.cbegin(), devices.cend(),
                         [devId](const Model::DeviceInfo &d) { return d.id == devId; }))
            return jsonError(QStringLiteral("Device not found"), QHttpServerResponse::StatusCode::NotFound);
        if (totalRegisterCount(devices) >= SR_MAX_REGISTERS)
            return jsonError(QStringLiteral("Register limit reached (max %1)").arg(SR_MAX_REGISTERS),
                             QHttpServerResponse::StatusCode::Conflict);
    }

    const QJsonObject body = doc.object();
    const QString tagName = body.value("tagName").toString().trimmed();
    const QString typeStr = body.value("type").toString().trimmed();
    
    if (tagName.isEmpty() || typeStr.isEmpty()) {
        QJsonObject err;
        err["error"] = QStringLiteral("tagName and type are required");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    Model::RegisterConfig config;
    config.tagName     = tagName;
    config.displayName = body.value("displayName").toString(tagName);
    config.localAddress = body.value("localAddress").toInt(0);
    config.type        = Model::registerTypeFromString(typeStr);
    config.readOnly    = body.value("readOnly").toBool(false);
    config.length      = body.value("length").toInt(1);
    config.unit        = body.value("unit").toString();
    config.scale       = body.value("scale").toDouble(1.0);
    config.isSigned    = body.value("isSigned").toBool(false);
    config.bitLabels   = body.value("bitLabels").toString();

    if (body.contains("byteOrder"))
        config.byteOrder = Model::byteOrderFromString(body.value("byteOrder").toString().toLower());

    if (body.contains("minValue"))
        config.minValue = body.value("minValue").toDouble();

    if (body.contains("maxValue"))
        config.maxValue = body.value("maxValue").toDouble();

    if (body.contains("unifiedAddress"))
        config.unifiedAddress = body.value("unifiedAddress").toInt(-1);

    if (config.type == Model::RegisterType::Unknown) {
        QJsonObject err;
        err["error"] = QStringLiteral("Unknown register type: %1").arg(typeStr);

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    if (const QString bad = checkRegister(config); !bad.isEmpty()) {
        QJsonObject err;
        err["error"] = bad;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    const int devId = deviceId.toInt();
    QString error;
    if (!syncAddRegister(devId, config, error)) {
        if (error.contains(QLatin1String("UNIQUE"), Qt::CaseInsensitive)) {
            QJsonObject err;
            err["error"] = QStringLiteral("unifiedAddress already in use");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Conflict);
        }
        Util::Logger::error(QStringLiteral("addRegister failed: %1").arg(error));
        QJsonObject err;
        err["error"] = error;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    Util::Logger::info(QStringLiteral("Register added: device=%1 tag=%2").arg(devId).arg(tagName));

    // return the created register ID info in the response
    QJsonObject resp;
    resp["tagName"]        = config.tagName;
    resp["localAddress"]   = config.localAddress;
    resp["type"]           = Model::registerTypeToString(config.type);
    resp["unifiedAddress"] = config.unifiedAddress;

    return QHttpServerResponse(resp, QHttpServerResponse::StatusCode::Created);
}

QHttpServerResponse ApiServer::handlePutRegister(const QHttpServerRequest &request,
                                                 const QString &registerId)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    QHttpServerResponse conflict(QHttpServerResponse::StatusCode::Ok);
    if (rejectIfPolling(conflict))
        return conflict;

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();
    const QString tagName = body.value("tagName").toString().trimmed();
    if (tagName.isEmpty()) {
        QJsonObject err;
        err["error"] = QStringLiteral("tagName is required");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    bool found = false;
    const Model::RegisterConfig existing = m_deviceList->findByRegisterId(registerId.toInt(), found);
    if (!found) {
        QJsonObject err;
        err["error"] = QStringLiteral("Register not found: id=%1").arg(registerId);
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::NotFound);
    }

    const QString typeStr = body.value("type").toString(Model::registerTypeToString(existing.type)).trimmed();
    const Model::RegisterType type = Model::registerTypeFromString(typeStr);
    if (type == Model::RegisterType::Unknown) {
        QJsonObject err;
        err["error"] = QStringLiteral("Unknown register type: %1").arg(typeStr);
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    Model::RegisterConfig config;
    config.id                = existing.id;
    config.deviceId          = existing.deviceId;
    config.tagName           = tagName;
    // Absent fields keep their current value (only POST fills displayName from tagName)
    config.displayName       = body.value("displayName").toString(existing.displayName);
    config.localAddress      = body.value("localAddress").toInt(existing.localAddress);
    config.type              = type;
    config.readOnly          = body.value("readOnly").toBool(existing.readOnly);
    config.length            = body.value("length").toInt(existing.length);
    config.unit              = body.value("unit").toString(existing.unit);
    config.scale             = body.value("scale").toDouble(existing.scale);
    config.isSigned          = body.value("isSigned").toBool(existing.isSigned);
    config.bitLabels         = body.value("bitLabels").toString(existing.bitLabels);
    config.byteOrder         = body.contains("byteOrder")
                                  ? Model::byteOrderFromString(body.value("byteOrder").toString().toLower())
                                  : existing.byteOrder;
    config.minValue          = body.contains("minValue") ? body.value("minValue").toDouble() : existing.minValue;
    config.maxValue          = body.contains("maxValue") ? body.value("maxValue").toDouble() : existing.maxValue;

    // Only a new manual address is range-checked; an address the register
    // already has (often auto-assigned, below the manual range) is kept as is.
    config.unifiedAddress = body.contains("unifiedAddress")
                                ? body.value("unifiedAddress").toInt(existing.unifiedAddress)
                                : existing.unifiedAddress;
    Model::RegisterConfig checked = config;
    if (checked.unifiedAddress == existing.unifiedAddress)
        checked.unifiedAddress = -1;
    if (const QString bad = checkRegister(checked); !bad.isEmpty()) {
        QJsonObject err;
        err["error"] = bad;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    QString error;
    if (!syncUpdateRegister(config, error)) {
        if (error.contains(QLatin1String("UNIQUE"), Qt::CaseInsensitive)) {
            QJsonObject err;
            err["error"] = QStringLiteral("unifiedAddress already in use");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Conflict);
        }
        Util::Logger::error(QStringLiteral("updateRegister failed: %1").arg(error));
        QJsonObject err;
        err["error"] = error;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    Util::Logger::info(QStringLiteral("Register updated: id=%1 tag=%2").arg(registerId).arg(tagName));
    return QHttpServerResponse(QHttpServerResponse::StatusCode::Ok);
}

QHttpServerResponse ApiServer::handleDeleteRegister(const QHttpServerRequest &request,
                                                    const QString &registerId)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    QHttpServerResponse conflict(QHttpServerResponse::StatusCode::Ok);
    if (rejectIfPolling(conflict))
        return conflict;

    bool found = false;
    m_deviceList->findByRegisterId(registerId.toInt(), found);
    if (!found)
        return jsonError(QStringLiteral("Register not found: id=%1").arg(registerId),
                         QHttpServerResponse::StatusCode::NotFound);

    QString error;
    if (!syncDeleteRegister(registerId.toInt(), error)) {
        Util::Logger::error(QStringLiteral("deleteRegister failed: %1").arg(error));
        return jsonError(error, QHttpServerResponse::StatusCode::InternalServerError);
    }

    Util::Logger::info(QStringLiteral("Register deleted: id=%1").arg(registerId));
    return QHttpServerResponse(QHttpServerResponse::StatusCode::Ok);
}

QHttpServerResponse ApiServer::handleCheckUnifiedId(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const QUrlQuery query(request.query());
    bool ok = false;
    const int unifiedId = queryValue(query, QStringLiteral("id")).toInt(&ok);

    if (!ok || unifiedId < 0) {
        QJsonObject err;
        err["error"] = QStringLiteral("id query parameter is required and must be a non-negative integer");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    bool found = false;
    m_deviceList->findByUnifiedAddress(unifiedId, found);

    QJsonObject resp;
    resp["available"] = !found;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleWriteRegister(const QHttpServerRequest &request,
                                                   const QString &registerId)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();
    if (!body.contains("rawValues")) {
        QJsonObject err;
        err["error"] = QStringLiteral("rawValues is required");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    bool found = false;
    const Model::RegisterConfig reg = m_deviceList->findByRegisterId(registerId.toInt(), found);
    if (!found) {
        QJsonObject err;
        err["error"] = QStringLiteral("Register not found: id=%1").arg(registerId);
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::NotFound);
    }

    if (!isWritableRegister(reg)) {
        QJsonObject err;
        err["error"] = QStringLiteral("Register is read-only: %1").arg(reg.tagName);
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    if (!m_deviceList->isEnabled(reg.deviceId)) {
        QJsonObject err;
        err["error"]    = QStringLiteral("device disabled");
        err["deviceId"] = reg.deviceId;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Conflict);
    }

    //-----------------------------------------------------------//
    // One raw word per register word (one 0/1 per coil bit), each
    // an integer in range. Nothing is cut or rounded: a value the
    // device would not get exactly is refused.
    //-----------------------------------------------------------//
    const bool isCoil = (reg.type == Model::RegisterType::Coil);
    const int  maxRaw = isCoil ? 1 : 65535;
    const QJsonArray rawArr = body.value("rawValues").toArray();
    if (rawArr.size() != reg.length) {
        QJsonObject err;
        err["error"] = QStringLiteral("rawValues must have %1 value(s) for %2").arg(reg.length).arg(reg.tagName);
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }
    QVector<quint16> rawValues;
    for (const QJsonValue &v : rawArr) {
        const double d = v.toDouble(-1.0);
        if (!v.isDouble() || d != std::floor(d) || d < 0 || d > maxRaw) {
            QJsonObject err;
            err["error"] = isCoil ? QStringLiteral("rawValues must be 0 or 1 for a coil")
                                  : QStringLiteral("rawValues must be integers from 0 to 65535");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
        rawValues.append(static_cast<quint16>(d));
    }

    //-----------------------------------------------------------//
    // Range check on a one-word value, in display units (the
    // register's min/max), as the HMI write does.
    //-----------------------------------------------------------//
    if (!isCoil && reg.length == 1) {
        const double value = Hmi::toDisplay(QJsonValue(static_cast<int>(rawValues.first())), false,
                                            reg.isSigned, reg.scale).toDouble();
        if (value < reg.minValue || value > reg.maxValue) {
            QJsonObject err;
            err["error"] = QStringLiteral("value %1 is outside the allowed range of %2")
                               .arg(Hmi::toText(value), reg.tagName);
            err["min"]   = reg.minValue;
            err["max"]   = reg.maxValue;
            err["value"] = value;
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::UnprocessableEntity);
        }
    }

    Model::WriteRequest req;
    req.config    = reg;
    req.rawValues = rawValues;

    if (isCoil) {
        for (quint16 v : rawValues)
            req.coilValues.append(v != 0);
    }

    if (!m_deviceList->enqueueWrite(reg.deviceId, std::move(req))) {
        QJsonObject err;
        err["error"] = QStringLiteral("polling stopped");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Conflict);
    }

    Util::Logger::info(QStringLiteral("Write enqueued: id=%1 tag=%2").arg(registerId).arg(reg.tagName));
    QJsonObject resp;
    resp["ok"] = true;
    return QHttpServerResponse(resp, QHttpServerResponse::StatusCode::Accepted);
}

// ---------------------------------------------------------------------------
// Real Time Update.
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetRealtime(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const QList<Model::RegisterState> regs = m_registerTable->states();
    const QDateTime now = QDateTime::currentDateTimeUtc();
    QJsonArray arr;
    for (const Model::RegisterState &r : regs) {
        const Model::DataQuality quality = Model::computeQuality(r, now);

        QJsonObject obj;

        obj["id"]           = r.config.unifiedAddress;
        obj["registerId"]   = r.config.id;
        obj["tagName"]      = r.config.tagName;
        obj["displayName"]  = r.config.displayName;
        obj["deviceId"]     = r.config.deviceId;
        obj["localAddress"] = r.config.localAddress;
        obj["sourceType"]   = Model::registerTypeToString(r.config.type);
        obj["unit"]         = r.config.unit;
        obj["minValue"]     = r.config.minValue;
        obj["maxValue"]     = r.config.maxValue;
        obj["scale"]        = r.config.scale;
        obj["rawWord"]      = r.rawRegisters.isEmpty() ? 0 : static_cast<int>(r.rawRegisters.first());
        obj["rawWords"]     = rawWordsJson(r);
        obj["isSigned"]     = r.config.isSigned;
        obj["length"]       = r.config.length;
        obj["bitLabels"]    = r.config.bitLabels;
        obj["readOnly"]     = r.config.readOnly;
        obj["isValid"]      = r.isValid;
        obj["quality"]      = Model::dataQualityToString(quality);
        obj["lastUpdated"]  = r.lastUpdated.toString(Qt::ISODate);
        obj["errorMessage"] = r.errorMessage;
        arr.append(obj);
    }

    QJsonObject resp;
    resp["registers"] = arr;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// Log Handler
// ---------------------------------------------------------------------------
// GET /api/logs?limit=20&offset=0  → 1페이지 (0~19)
// GET /api/logs?limit=20&offset=20 → 2페이지 (20~39)
// GET /api/logs?level=WARN         → 레벨 필터 (쉼표로 여러 개: level=WARN,ERROR)
// GET /api/logs?afterId=1234       → 그 id보다 새 것만 (하단 바 경보 띠의 이어 받기)
// GET /api/logs?from=2026-06-01&to=2026-06-30 → 기간 필터
// 파라미터 없으면 → "level": "ALL", "limit": 1000, "offset": 0

QHttpServerResponse ApiServer::handleGetLogs(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const QUrlQuery query(request.query());

    // Without "limit", return at most 1000 rows, not the whole log (up to SR_MAX_LOG_LINES).
    int limit = qMin(Util::Logger::maxLogRows(), 1000);
    if (query.hasQueryItem(QStringLiteral("limit"))) {
        bool ok = false;
        const int requested = queryValue(query, QStringLiteral("limit")).toInt(&ok);
        if (ok && requested > 0)
            limit = requested;
    }

    int offset = 0;
    if (query.hasQueryItem(QStringLiteral("offset"))) {
        bool ok = false;
        const int requested = queryValue(query, QStringLiteral("offset")).toInt(&ok);
        if (ok && requested >= 0)
            offset = requested;
    }

    //-----------------------------------------------------------//
    // level: one or more of INFO, WARN, ERROR separated by commas;
    // empty or ALL = every level. Anything else is refused rather than
    // read as INFO.
    //-----------------------------------------------------------//
    Util::Logger::Query logQuery;
    QStringList levelNames;
    const QString levelParam = queryValue(query, QStringLiteral("level")).toUpper();
    if (!levelParam.isEmpty() && levelParam != QLatin1String("ALL")) {
        for (const QString &part : levelParam.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const QString name = part.trimmed();
            if (name != QLatin1String("INFO") && name != QLatin1String("WARN")
                && name != QLatin1String("ERROR"))
                return jsonError(QStringLiteral("Invalid level: %1 (use INFO, WARN, ERROR)").arg(name),
                                 QHttpServerResponse::StatusCode::BadRequest);
            const Util::LogLevel lv = Util::logLevelFromString(name);
            if (!logQuery.levels.contains(lv)) {
                logQuery.levels.append(lv);
                levelNames.append(name);
            }
        }
    }

    if (query.hasQueryItem(QStringLiteral("afterId"))) {
        bool ok = false;
        const qint64 afterId = queryValue(query, QStringLiteral("afterId")).toLongLong(&ok);
        if (!ok || afterId < 0)
            return jsonError(QStringLiteral("afterId must be a non-negative integer"),
                             QHttpServerResponse::StatusCode::BadRequest);
        logQuery.afterId = afterId;
    }

    logQuery.from = queryValue(query, QStringLiteral("from"));
    logQuery.to   = queryValue(query, QStringLiteral("to"));

    QString error;
    const QList<Util::LogEntry> entries = Util::Logger::fetch(logQuery, limit, offset, error);

    if (!error.isEmpty()) {
        QJsonObject body;
        body["error"] = error;
        return QHttpServerResponse(body, QHttpServerResponse::StatusCode::InternalServerError);
    }

    QString countErr;
    const qint64 total = Util::Logger::count(logQuery, countErr);

    QJsonArray arr;
    for (const Util::LogEntry &entry : entries) {
        QJsonObject obj;
        obj["id"]        = entry.id;
        obj["timestamp"] = entry.timestamp;
        obj["level"]     = Util::logLevelToString(entry.level);
        obj["message"]   = entry.message;
        arr.append(obj);
    }

    QJsonObject resp;
    resp["logs"]   = arr;
    resp["count"]  = arr.size();
    resp["total"]  = total;
    resp["limit"]  = limit;
    resp["offset"] = offset;
    resp["level"]  = levelNames.isEmpty() ? QStringLiteral("ALL") : levelNames.join(QLatin1Char(','));
    resp["from"]   = logQuery.from;
    resp["to"]     = logQuery.to;
    if (logQuery.afterId >= 0)
        resp["afterId"] = logQuery.afterId;

    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// User Handler
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetUsers(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    QString error;
    const QList<Model::UserInfo> users = m_db->loadUsers(error);
    if (!error.isEmpty()) {
        Util::Logger::error(QStringLiteral("loadUsers failed: %1").arg(error));
        return jsonError(error, QHttpServerResponse::StatusCode::InternalServerError);
    }

    // Only an admin manages accounts (user-management policy); other roles see
    // just their own entry, which the web UI uses to learn the caller's role.
    const QString caller = sessionUsername(request);
    bool callerIsAdmin = false;
    for (const Model::UserInfo &u : users)
        if (u.username == caller)
            callerIsAdmin = (u.role == Model::UserRole::Admin);

    QJsonArray arr;
    for (const Model::UserInfo &u : users) {
        if (!callerIsAdmin && u.username != caller)
            continue;
        QJsonObject obj;
        obj["id"]               = u.id;
        obj["username"]         = u.username;
        obj["displayName"]      = u.displayName;
        obj["description"]      = u.description;
        obj["role"]             = Model::userRoleToString(u.role);
        obj["status"]           = Model::userStatusToString(u.status);
        obj["failedLoginCount"] = u.failedLoginCount;
        obj["lastLoginAt"]      = u.lastLoginAt;
        obj["lastLoginIp"]      = u.lastLoginIp;
        arr.append(obj);
    }

    QJsonObject resp;
    resp["users"] = arr;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePostUser(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();
    
    const QString username    = body.value("username").toString().trimmed();
    const QString displayName = body.value("displayName").toString(username);
    const QString password    = body.value("password").toString();
    const QString roleStr     = body.value("role").toString().toLower().trimmed();

    // Validate required fields
    if (username.isEmpty() || password.isEmpty()) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("username and password are required");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    // Validate password length
    const int minPwLen = loadConfig(QStringLiteral(SR_CONFIG_FILE)).loginSecurity.minPasswordLength;
    if (password.length() < minPwLen) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("password must be at least %1 characters").arg(minPwLen);
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    // Validate role
    if (roleStr != QLatin1String("user") &&
        roleStr != QLatin1String("manager") &&
        roleStr != QLatin1String("admin")) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("role is required: user | manager | admin");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    // Check if username already exists
    QString error;
    bool exists = false;
    m_db->loadUser(username, exists, error);

    if (!error.isEmpty()) {
        QJsonObject err;
        err[QLatin1String("error")] = error;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }
    if (exists) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("Username already exists: %1").arg(username);
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Conflict);
    }

    Model::UserInfo user;
    user.username     = username;
    user.displayName  = displayName;
    user.description  = body.value("description").toString();
    user.passwordHash = Util::hashPassword(password);
    user.role         = Model::userRoleFromString(roleStr);
    user.status       = Model::UserStatus::Active;

    // Insert the new user into the database
    if (!m_db->insertUser(user, error)) {
        Util::Logger::error(QStringLiteral("insertUser failed: %1").arg(error));

        QJsonObject err;
        err[QLatin1String("error")] = error;

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    const QString resolvedRole = Model::userRoleToString(user.role);
    Util::Logger::info(QStringLiteral("User created: %1 (%2)").arg(username, resolvedRole));

    QJsonObject resp;
    resp["username"] = username;
    resp["role"]     = resolvedRole;

    return QHttpServerResponse(resp, QHttpServerResponse::StatusCode::Created);
}

QHttpServerResponse ApiServer::handleDeleteUser(const QHttpServerRequest &request,
                                                const QString &username)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    QString error;
    bool found = false;

    const Model::UserInfo user = m_db->loadUser(username, found, error);
    
    if (!error.isEmpty()) {
        QJsonObject err;
        err["error"] = error;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    if (!found) {
        QJsonObject err;
        err["error"] = QStringLiteral("User not found: %1").arg(username);
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::NotFound);
    }

    //-------------------------------------------------------------------------------//
    // Prevent deletion of the admin account ID 0, which is the default superuser.
    //-------------------------------------------------------------------------------//
    if (user.id == 0) {
        QJsonObject err;
        err["error"] = QStringLiteral("The admin account cannot be deleted");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Forbidden);
    }

    if (!m_db->deleteUser(username, error)) {
        Util::Logger::error(QStringLiteral("deleteUser failed: %1").arg(error));
        return jsonError(error, QHttpServerResponse::StatusCode::InternalServerError);
    }

    const int ended = removeUserSessions(username);
    Util::Logger::info(QStringLiteral("User deleted: %1 (%2 session(s) ended)").arg(username).arg(ended));
    return QHttpServerResponse(QHttpServerResponse::StatusCode::Ok);
}

QString ApiServer::sessionUsername(const QHttpServerRequest &request) const
{
    const QString token = bearerToken(request);

    QMutexLocker locker(&m_sessionMutex);
    return m_sessions.value(token).username;
}


QHttpServerResponse ApiServer::handlePutUser(const QHttpServerRequest &request,
                                              const QString &username)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());

    if (!doc.isObject()){
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);
    }

    QString dbError;
    bool found = false;
    Model::UserInfo user = m_db->loadUser(username, found, dbError);
    
    if (!dbError.isEmpty()) {
        QJsonObject err;
        err[QLatin1String("error")] = dbError;

        return QHttpServerResponse(
            err, 
            QHttpServerResponse::StatusCode::InternalServerError);
    }

    if (!found) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("User not found: %1").arg(username);

        return QHttpServerResponse(
            err,
            QHttpServerResponse::StatusCode::NotFound);
    }

    // Prevent modification of the default admin account (ID 0)
    if (user.id == 0) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("Default admin account cannot be modified.");
        
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Forbidden);
    }

    const QJsonObject body = doc.object();

    if (body.contains(QLatin1String("displayName"))) {
        const QString dn = body.value(QLatin1String("displayName")).toString().trimmed();
        if (dn.isEmpty()) {
            QJsonObject err;
            err[QLatin1String("error")] = QStringLiteral("displayName cannot be empty");

            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
        user.displayName = dn;
    }

    if (body.contains(QLatin1String("description")))
        user.description = body.value(QLatin1String("description")).toString();

    if (body.contains(QLatin1String("role"))) {
        const QString roleStr = body.value(QLatin1String("role")).toString().toLower().trimmed();

        if (roleStr != QLatin1String("user") &&
            roleStr != QLatin1String("manager") &&
            roleStr != QLatin1String("admin")) {
            QJsonObject err;
            err[QLatin1String("error")] = QStringLiteral("role must be: user | manager | admin");

            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }

        user.role = Model::userRoleFromString(roleStr);
    }

    if (!m_db->updateUser(user, dbError)) {
        Util::Logger::error(QStringLiteral("updateUser failed: %1").arg(dbError));
        QJsonObject err;
        err[QLatin1String("error")] = dbError;

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    Util::Logger::info(QStringLiteral("User updated: %1").arg(username));

    QJsonObject resp;
    resp[QLatin1String("username")]    = user.username;
    resp[QLatin1String("displayName")] = user.displayName;
    resp[QLatin1String("description")] = user.description;
    resp[QLatin1String("role")]        = Model::userRoleToString(user.role);

    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePutUserPassword(const QHttpServerRequest &request,
                                                      const QString &username)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());

    if (!doc.isObject()){
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);
    }

    const QJsonObject body = doc.object();
    const QString newPassword = body.value(QLatin1String("newPassword")).toString();
    
    // Validate new password length
    const int minPwLen = loadConfig(QStringLiteral(SR_CONFIG_FILE)).loginSecurity.minPasswordLength;
    if (newPassword.length() < minPwLen) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("newPassword must be at least %1 characters").arg(minPwLen);

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    const QString caller = sessionUsername(request);
    QString dbError;
    bool found = false;
    
    Model::UserInfo callerInfo = m_db->loadUser(caller, found, dbError);
    if (!found || !dbError.isEmpty()){
        return jsonError(QStringLiteral("User not found"), QHttpServerResponse::StatusCode::Unauthorized);
    }

    found = false;
    Model::UserInfo user = m_db->loadUser(username, found, dbError);

    if (!dbError.isEmpty()) {
        QJsonObject err;
        err[QLatin1String("error")] = dbError;

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    if (!found) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("User not found: %1").arg(username);

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::NotFound);
    }

    //--------------------------------------------------------------------------//
    // Only allow the user themselves or an admin to change the password
    //--------------------------------------------------------------------------//
    const bool isSelf  = (caller == username);
    const bool isAdmin = (callerInfo.role == Model::UserRole::Admin);

    if (!isSelf && !isAdmin) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("Permission denied.");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Forbidden);
    }

    if (isSelf && !isAdmin) {
        const QString currentPassword = body.value(QLatin1String("currentPassword")).toString();
        if (currentPassword.isEmpty()) {
            QJsonObject err;
            err[QLatin1String("error")] = QStringLiteral("currentPassword is required");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
        if (!Util::verifyPassword(currentPassword, user.passwordHash)) {
            QJsonObject err;
            err[QLatin1String("error")] = QStringLiteral("Current password is incorrect");
            // 400, not 401: the web treats 401 as an expired session.
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
    }

    user.passwordHash = Util::hashPassword(newPassword);

    if (!m_db->updateUser(user, dbError)) {
        Util::Logger::error(QStringLiteral("updateUser (password) failed: %1").arg(dbError));
        
        QJsonObject err;
        err[QLatin1String("error")] = dbError;

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    // End the user's other sessions. The caller keeps the token that made this request.
    const int ended = removeUserSessions(username, isSelf ? bearerToken(request) : QString());
    Util::Logger::info(QStringLiteral("Password changed: %1 by %2 (%3 session(s) ended)")
                           .arg(username, caller).arg(ended));

    QJsonObject resp;
    resp[QLatin1String("username")] = username;
    
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePutUserStatus(const QHttpServerRequest &request,
                                                    const QString &username)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    QString dbError;
    bool found = false;

    Model::UserInfo user = m_db->loadUser(username, found, dbError);

    if (!dbError.isEmpty()) {
        QJsonObject err;
        err[QLatin1String("error")] = dbError;

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }
    if (!found) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("User not found: %1").arg(username);

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::NotFound);
    }

    //---------------------------------------------------------------------------//
    // Prevent changing the status of the default admin account (ID 0)
    //---------------------------------------------------------------------------//
    if (user.id == 0) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("The admin account status cannot be changed");

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Forbidden);
    }

    const QString statusStr = doc.object()
                                  .value(QLatin1String("status")).toString().toLower().trimmed();

    if (statusStr != QLatin1String("active") &&
        statusStr != QLatin1String("locked") &&
        statusStr != QLatin1String("disabled")) {

        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("status must be: active | locked | disabled");

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    const Model::UserStatus newStatus = Model::userStatusFromString(statusStr);

    user.status = newStatus;

    //---------------------------------------------------------------------------//
    // Reset failedLoginCount to 0 when the status is set to Active
    //---------------------------------------------------------------------------//
    if (newStatus == Model::UserStatus::Active)
        user.failedLoginCount = 0;

    if (!m_db->updateUser(user, dbError)) {
        Util::Logger::error(QStringLiteral("updateUser (status) failed: %1").arg(dbError));
        QJsonObject err;
        err[QLatin1String("error")] = dbError;

        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    // A disabled or locked user loses access at once, not at the next login.
    int ended = 0;
    if (newStatus != Model::UserStatus::Active)
        ended = removeUserSessions(username);
    Util::Logger::info(QStringLiteral("User status changed: %1 → %2 (%3 session(s) ended)")
                           .arg(username, statusStr).arg(ended));

    QJsonObject resp;
    resp[QLatin1String("username")] = username;
    resp[QLatin1String("status")]   = statusStr;

    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleGetLoginHistory(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QUrlQuery query(request.query());

    int limit = 100;
    if (query.hasQueryItem(QStringLiteral("limit"))) {
        bool ok = false;
        const int requested = queryValue(query, QStringLiteral("limit")).toInt(&ok);
        if (ok && requested > 0)
            limit = requested;
    }

    const QString username = queryValue(query, QStringLiteral("username"));

    QString error;
    const QList<Model::LoginHistoryEntry> entries =
        m_db->fetchLoginHistory(limit, username, error);

    if (!error.isEmpty()) {
        QJsonObject err;
        err[QLatin1String("error")] = error;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    QJsonArray arr;
    for (const Model::LoginHistoryEntry &e : entries) {
        QJsonObject obj;
        obj[QLatin1String("id")]        = e.id;
        obj[QLatin1String("timestamp")] = e.timestamp;
        obj[QLatin1String("username")]  = e.username;
        obj[QLatin1String("action")]    = e.action;
        obj[QLatin1String("result")]    = e.result;
        obj[QLatin1String("ip")]        = e.ip;
        arr.append(obj);
    }

    QJsonObject resp;
    resp[QLatin1String("history")] = arr;
    resp[QLatin1String("count")]   = arr.size();

    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleDeleteLoginHistory(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QUrlQuery query(request.query());
    const QString username = queryValue(query, QStringLiteral("username"));

    QString error;
    if (!m_db->deleteLoginHistory(username, error)) {
        Util::Logger::error(QStringLiteral("deleteLoginHistory failed: %1").arg(error));

        QJsonObject err;
        err[QLatin1String("error")] = error;
        
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    // Empty username means all history. Log accordingly.
    if (username.isEmpty())
        Util::Logger::info(QStringLiteral("Login history cleared (all)."));
    else
        Util::Logger::info(QStringLiteral("Login history cleared: %1").arg(username));

    return QHttpServerResponse(QHttpServerResponse::StatusCode::Ok);
}

QHttpServerResponse ApiServer::handleGetSecurityPolicy(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    // Read the file, not SystemConfig: SystemConfig is loaded once at boot and
    // does not see PUT /api/users/security-policy.
    const LoginSecurityConfig ls = loadConfig(QStringLiteral(SR_CONFIG_FILE)).loginSecurity;

    QJsonObject resp;
    resp[QLatin1String("maxFailedAttempts")]     = ls.maxFailedAttempts;
    resp[QLatin1String("sessionTimeoutMinutes")] = ls.sessionTimeoutMinutes;
    resp[QLatin1String("minPasswordLength")]     = ls.minPasswordLength;
    resp[QLatin1String("autoLogout")]            = ls.autoLogout;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePutSecurityPolicy(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();

    AppConfig config = loadConfig(QStringLiteral(SR_CONFIG_FILE));
    LoginSecurityConfig &ls = config.loginSecurity;

    if (body.contains(QLatin1String("maxFailedAttempts"))) {
        const int v = body.value(QLatin1String("maxFailedAttempts")).toInt();
        if (v < 1 || v > 20) {
            QJsonObject err;
            err[QLatin1String("error")] = QStringLiteral("maxFailedAttempts must be 1–20");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
        ls.maxFailedAttempts = v;
    }
    if (body.contains(QLatin1String("sessionTimeoutMinutes"))) {
        // 0 means "no automatic logout", so a non-number must not turn into 0.
        const QJsonValue jv = body.value(QLatin1String("sessionTimeoutMinutes"));
        const int v = jv.isDouble() && jv.toDouble() == std::floor(jv.toDouble()) ? jv.toInt() : -1;
        if (v < 0 || v > 1440) {
            QJsonObject err;
            err[QLatin1String("error")] = QStringLiteral("sessionTimeoutMinutes must be 0–1440");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
        ls.sessionTimeoutMinutes = v;
    }
    if (body.contains(QLatin1String("minPasswordLength"))) {
        const int v = body.value(QLatin1String("minPasswordLength")).toInt();
        if (v < 4 || v > 32) {
            QJsonObject err;
            err[QLatin1String("error")] = QStringLiteral("minPasswordLength must be 4–32");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
        ls.minPasswordLength = v;
    }
    if (body.contains(QLatin1String("autoLogout")))
        ls.autoLogout = body.value(QLatin1String("autoLogout")).toBool();

    QString saveError;
    if (!saveConfig(QStringLiteral(SR_CONFIG_FILE), config, saveError)) {
        Util::Logger::error(QStringLiteral("saveConfig (security-policy) failed: %1").arg(saveError));
        QJsonObject err;
        err[QLatin1String("error")] = saveError;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    // Applies to existing sessions too: expiry is checked against the current value.
    setSessionTimeout(ls.sessionTimeoutMinutes);
    Util::Logger::info(QStringLiteral("Login security policy updated."));

    QJsonObject resp;
    resp[QLatin1String("maxFailedAttempts")]     = ls.maxFailedAttempts;
    resp[QLatin1String("sessionTimeoutMinutes")] = ls.sessionTimeoutMinutes;
    resp[QLatin1String("minPasswordLength")]     = ls.minPasswordLength;
    resp[QLatin1String("autoLogout")]            = ls.autoLogout;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// System Config handler
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetConfig(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const AppConfig config = loadConfig(QStringLiteral(SR_CONFIG_FILE));

    // network: read from the OS, not from config.json (the OS image fixes the
    // port addresses). Kept in the old shape for existing screens;
    // GET /api/system/network has the full port status.
    QJsonArray ifaces;
    for (const Util::NetworkPort &port : Util::readNetworkPorts()) {
        QJsonObject obj;
        obj[QLatin1String("name")]      = port.iface;
        obj[QLatin1String("role")]      = port.role;
        obj[QLatin1String("enabled")]   = port.present;
        obj[QLatin1String("mode")]      = QStringLiteral("static");
        obj[QLatin1String("ipAddress")] = port.ipAddress;
        obj[QLatin1String("netmask")]   = port.netmask;
        obj[QLatin1String("gateway")]   = port.gateway;
        obj[QLatin1String("dns")]       = port.dns.join(QLatin1Char(','));
        ifaces.append(obj);
    }
    QJsonObject net;
    net[QLatin1String("interfaces")] = ifaces;

    // serial
    QJsonObject serial;
    serial[QLatin1String("device")]   = config.rs485.device;
    serial[QLatin1String("baudRate")] = config.rs485.baudRate;
    serial[QLatin1String("dataBits")] = config.rs485.dataBits;
    serial[QLatin1String("parity")]   = config.rs485.parity;
    serial[QLatin1String("stopBits")] = config.rs485.stopBits;

    // system
    QJsonObject sys;
    sys[QLatin1String("hostname")]  = config.system.hostname;
    sys[QLatin1String("ntpServer")] = config.system.ntpServer;

    // modbus server
    QJsonObject mbs;
    mbs[QLatin1String("enabled")] = config.modbusServer.enabled;
    mbs[QLatin1String("port")]    = config.modbusServer.port;
    mbs[QLatin1String("slaveId")] = config.modbusServer.slaveId;

    // trend channels & sample interval
    QJsonArray chArr;
    for (const TrendChannelConfig &ch : config.trend.channels) {
        QJsonObject obj;
        obj[QLatin1String("regId")]    = ch.regId;
        obj[QLatin1String("name")]     = ch.name;
        obj[QLatin1String("unit")]     = ch.unit;
        obj[QLatin1String("scale")]    = ch.scale;
        obj[QLatin1String("isSigned")] = ch.isSigned;
        obj[QLatin1String("minValue")] = ch.minValue;
        obj[QLatin1String("maxValue")] = ch.maxValue;
        chArr.append(obj);
    }

    QJsonObject tr;
    tr[QLatin1String("sampleIntervalSec")] = config.trend.sampleIntervalSec;
    tr[QLatin1String("channels")]          = chArr;

    QJsonObject resp;
    resp[QLatin1String("network")]       = net;
    resp[QLatin1String("serial")]        = serial;
    resp[QLatin1String("system")]        = sys;
    resp[QLatin1String("modbusServer")]  = mbs;
    resp[QLatin1String("trend")]         = tr;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePostConfigReset(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const AppConfig defaults = factoryDefaultConfig();

    // Keep (version/revision/lastUpdate/specialCode)
    AppConfig config = loadConfig(QStringLiteral(SR_CONFIG_FILE));
    config.rs485             = defaults.rs485;
    config.system            = defaults.system;
    config.modbusServer      = defaults.modbusServer;
    config.trend             = defaults.trend;

    QString saveError;
    if (!saveConfig(QStringLiteral(SR_CONFIG_FILE), config, saveError)) {
        Util::Logger::error(QStringLiteral("Config factory reset failed: %1").arg(saveError));
        QJsonObject err;
        err[QLatin1String("error")] = saveError;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    // The trend channels are cleared, so recording stops (and does not
    // resume after a restart) instead of going on with the old channels.
    if (m_trendFileRecorder && m_trendFileRecorder->isRecording()) {
        m_trendFileRecorder->stopByUser();
        Util::Logger::info(QStringLiteral("Trend recording stopped: the trend channels were reset"));
    }

    Util::Logger::info(QStringLiteral("Config reset to factory defaults."));

    // serial
    QJsonObject serial;
    serial[QLatin1String("device")]   = defaults.rs485.device;
    serial[QLatin1String("baudRate")] = defaults.rs485.baudRate;
    serial[QLatin1String("dataBits")] = defaults.rs485.dataBits;
    serial[QLatin1String("parity")]   = defaults.rs485.parity;
    serial[QLatin1String("stopBits")] = defaults.rs485.stopBits;

    // system
    QJsonObject sys;
    sys[QLatin1String("hostname")]  = defaults.system.hostname;
    sys[QLatin1String("ntpServer")] = defaults.system.ntpServer;

    // modbus server
    QJsonObject mbs;
    mbs[QLatin1String("enabled")] = defaults.modbusServer.enabled;
    mbs[QLatin1String("port")]    = defaults.modbusServer.port;
    mbs[QLatin1String("slaveId")] = defaults.modbusServer.slaveId;

    QJsonObject resp;
    resp[QLatin1String("serial")]          = serial;
    resp[QLatin1String("system")]          = sys;
    resp[QLatin1String("modbusServer")]    = mbs;
    resp[QLatin1String("restartRequired")] = true;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePutConfigNetwork(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    // This endpoint only ever saved to config.json, which nothing applied.
    // Port addresses are set with PUT /api/system/network.
    QJsonObject err;
    err[QLatin1String("error")] =
        QStringLiteral("This endpoint was removed. "
                       "Use GET and PUT /api/system/network for the port addresses.");
    return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Gone);
}

QHttpServerResponse ApiServer::handlePutConfigSerial(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();
    AppConfig config = loadConfig(QStringLiteral(SR_CONFIG_FILE));

    // A non-number becomes -1 and a non-string "", so the check below rejects it.
    if (body.contains(QLatin1String("baudRate"))) config.rs485.baudRate = body.value(QLatin1String("baudRate")).toInt(-1);
    if (body.contains(QLatin1String("dataBits"))) config.rs485.dataBits = body.value(QLatin1String("dataBits")).toInt(-1);
    if (body.contains(QLatin1String("parity")))   config.rs485.parity   = body.value(QLatin1String("parity")).toString();
    if (body.contains(QLatin1String("stopBits"))) config.rs485.stopBits = body.value(QLatin1String("stopBits")).toInt(-1);

    if (const QString bad = checkSerialConfig(config.rs485); !bad.isEmpty()) {
        QJsonObject err;
        err[QLatin1String("error")] = bad;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    QString saveError;
    if (!saveConfig(QStringLiteral(SR_CONFIG_FILE), config, saveError)) {
        Util::Logger::error(QStringLiteral("saveConfig (serial) failed: %1").arg(saveError));
        QJsonObject err;
        err[QLatin1String("error")] = saveError;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    Util::Logger::info(QStringLiteral("Serial config saved."));
    QJsonObject resp;
    resp[QLatin1String("restartRequired")] = true;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePutConfigSystem(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();
    AppConfig config = loadConfig(QStringLiteral(SR_CONFIG_FILE));

    if (body.contains(QLatin1String("hostname")))  config.system.hostname  = body.value(QLatin1String("hostname")).toString().trimmed();
    if (body.contains(QLatin1String("ntpServer"))) config.system.ntpServer = body.value(QLatin1String("ntpServer")).toString().trimmed();

    // Check only what the request sets, so an odd stored value does not block
    // changing the other field.
    QString bad;
    if (body.contains(QLatin1String("hostname")))
        bad = checkHostname(config.system.hostname);
    if (bad.isEmpty() && body.contains(QLatin1String("ntpServer")))
        bad = checkNtpServer(config.system.ntpServer);
    if (!bad.isEmpty()) {
        QJsonObject err;
        err[QLatin1String("error")] = bad;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    QString saveError;
    if (!saveConfig(QStringLiteral(SR_CONFIG_FILE), config, saveError)) {
        Util::Logger::error(QStringLiteral("saveConfig (system) failed: %1").arg(saveError));
        QJsonObject err;
        err[QLatin1String("error")] = saveError;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    Util::Logger::info(QStringLiteral("System config saved."));
    QJsonObject resp;
    resp[QLatin1String("restartRequired")] = true;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePutConfigModbusServer(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();

    if (body.contains(QLatin1String("port"))) {
        const int port = body.value(QLatin1String("port")).toInt();
        if (port < 1 || port > 65535) {
            QJsonObject err;
            err[QLatin1String("error")] = QStringLiteral("port must be 1–65535");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
    }

    if (body.contains(QLatin1String("slaveId"))) {
        const int slaveId = body.value(QLatin1String("slaveId")).toInt();
        if (slaveId < 1 || slaveId > 247) {
            QJsonObject err;
            err[QLatin1String("error")] = QStringLiteral("slaveId must be 1–247");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
    }

    AppConfig config = loadConfig(QStringLiteral(SR_CONFIG_FILE));

    if (body.contains(QLatin1String("enabled"))) config.modbusServer.enabled = body.value(QLatin1String("enabled")).toBool();
    if (body.contains(QLatin1String("port")))    config.modbusServer.port    = static_cast<quint16>(body.value(QLatin1String("port")).toInt());
    if (body.contains(QLatin1String("slaveId"))) config.modbusServer.slaveId = body.value(QLatin1String("slaveId")).toInt();

    QString saveError;
    if (!saveConfig(QStringLiteral(SR_CONFIG_FILE), config, saveError)) {
        Util::Logger::error(QStringLiteral("saveConfig (modbus-server) failed: %1").arg(saveError));
        QJsonObject err;
        err[QLatin1String("error")] = saveError;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    Util::Logger::info(QStringLiteral("Modbus server config saved."));
    QJsonObject resp;
    resp[QLatin1String("restartRequired")] = true;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleGetSystemInfo(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    struct statvfs st;
    if (::statvfs("/", &st) != 0) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("Failed to read disk info");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    const qint64 blockSize = static_cast<qint64>(st.f_frsize);
    const qint64 free_b    = static_cast<qint64>(st.f_bfree)  * blockSize;
    const qint64 available = static_cast<qint64>(st.f_bavail) * blockSize;
    const qint64 used      = (static_cast<qint64>(st.f_blocks) * blockSize) - free_b;
    const qint64 total     = used + available;  // root 예약 블록 제외, df 기준 사용자 총량
    const double usedPct   = total > 0 ? (static_cast<double>(used) / total * 100.0) : 0.0;

    QJsonObject info;
    info[QLatin1String("ver")]            = SR_VERSION;
    info[QLatin1String("rev")]            = SR_REVISION;
    info[QLatin1String("zcode")]          = SR_ZCODE;
    info[QLatin1String("schemaVersion")]  = SR_SCHEMA_VERSION;
    info[QLatin1String("lastUpdateDate")] = SR_LAST_UPDATE_DATE;
    info[QLatin1String("buildCommit")]    = Util::buildCommit();
    info[QLatin1String("buildTime")]      = Util::buildTime();

    QJsonObject disk;
    disk[QLatin1String("total")]       = total;
    disk[QLatin1String("used")]        = used;
    disk[QLatin1String("available")]   = available;
    disk[QLatin1String("usedPercent")] = qRound(usedPct * 10.0) / 10.0;

    // summary
    const QList<Model::DeviceInfo> devices = m_deviceList->getAll();
    const int registerCount = totalRegisterCount(devices);

    QString usrErr;
    const QList<Model::UserInfo> users = m_db->loadUsers(usrErr);

    QString logErr;
    const qint64 logTotal = Util::Logger::count(Util::Logger::Query{}, logErr);

    QJsonObject summary;
    summary[QLatin1String("deviceCount")]   = devices.size();
    summary[QLatin1String("registerCount")] = registerCount;
    summary[QLatin1String("userCount")]     = static_cast<int>(users.size());
    summary[QLatin1String("logCount")]      = logTotal;
    summary[QLatin1String("pollingActive")] = m_pollingManager->isRunning();

    const Util::SystemResources res = m_systemMonitor->resources();
    const AppConfig cfg = loadConfig(QStringLiteral(SR_CONFIG_FILE));
    QJsonObject ntp;
    ntp[QLatin1String("server")]     = cfg.system.ntpServer;
    ntp[QLatin1String("synced")]     = res.ntp.synced;
    ntp[QLatin1String("maxErrorMs")] = res.ntp.maxErrorMs;

    QJsonObject resp;
    resp[QLatin1String("info")]    = info;
    resp[QLatin1String("disk")]    = disk;
    resp[QLatin1String("summary")] = summary;
    resp[QLatin1String("ntp")]     = ntp;

    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePostRestart(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    Util::Logger::info(QStringLiteral("System restart requested via API."));

    // 응답 전송 후 종료 (systemd Restart=always 또는 watchdog이 재시작)
    QTimer::singleShot(300, qApp, []() { QCoreApplication::exit(0); });

    QJsonObject resp;
    resp[QLatin1String("restarting")] = true;
    return QHttpServerResponse(resp);
}


// ---------------------------------------------------------------------------
// DB Write + DeviceList Sync helper
// ---------------------------------------------------------------------------
bool ApiServer::syncAddDevice(const Model::DeviceInfo &device, QString &error)
{
    if (!m_db->insertDevice(device, error))
        return false;

    // DB가 ID를 할당하므로 재로드해서 DeviceList 동기화
    const QList<Model::DeviceInfo> devices = m_db->loadDevices(error);
    if (!error.isEmpty()) return false;

    m_deviceList->reset(devices);
    return true;
}

bool ApiServer::syncUpdateDevice(const Model::DeviceInfo &device, QString &error)
{
    if (!m_db->updateDevice(device, error))
        return false;

    m_deviceList->update(device);
    return true;
}

bool ApiServer::syncDeleteDevice(int id, QString &error)
{
    if (!m_db->deleteDevice(id, error))
        return false;

    m_deviceList->remove(id);
    return true;
}

bool ApiServer::syncAddRegister(int deviceId, Model::RegisterConfig &config, QString &error)
{
    if (!m_db->insertRegister(deviceId, config, error))
        return false;

    const QList<Model::RegisterConfig> configs = m_db->loadRegisters(deviceId, error);
    if (!error.isEmpty()) return false;

    Model::DeviceInfo device = m_deviceList->get(deviceId);
    device.registers = configs;
    m_deviceList->update(device);

    return true;
}

bool ApiServer::syncUpdateRegister(Model::RegisterConfig config, QString &error)
{
    if (!m_db->updateRegister(config, error))
        return false;

    const QList<Model::RegisterConfig> configs = m_db->loadRegisters(config.deviceId, error);
    if (!error.isEmpty()) return false;

    Model::DeviceInfo device = m_deviceList->get(config.deviceId);
    device.registers = configs;
    m_deviceList->update(device);
    
    return true;
}

bool ApiServer::syncDeleteRegister(int registerId, QString &error)
{
    bool found = false;
    const Model::RegisterConfig reg = m_deviceList->findByRegisterId(registerId, found);

    if (!found) {
        error = QStringLiteral("Register not found: id=%1").arg(registerId);
        return false;
    }
    const int deviceId = reg.deviceId;

    if (!m_db->deleteRegister(registerId, error))
        return false;

    const QList<Model::RegisterConfig> configs = m_db->loadRegisters(deviceId, error);
    if (!error.isEmpty()) return false;

    Model::DeviceInfo device = m_deviceList->get(deviceId);
    device.registers = configs;
    m_deviceList->update(device);
    
    return true;
}

// ---------------------------------------------------------------------------
// Maintenance
// ---------------------------------------------------------------------------

QHttpServerResponse ApiServer::handleGetBackup(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QString caller = sessionUsername(request);

    QString backupError;
    QByteArray zipData = Maintenance::BackupManager::create(m_db, backupError);

    if (zipData.isEmpty()) {
        Util::Logger::error(QStringLiteral("Backup creation failed: %1").arg(backupError));

        QJsonObject err;
        err[QLatin1String("error")] = backupError;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    const QString filename = QStringLiteral("swr_backup_%1.zip")
                        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));

    Util::Logger::info(QStringLiteral("Backup created by %1: %2 bytes").arg(caller).arg(zipData.size()));

    QHttpServerResponse resp(QByteArrayLiteral("application/zip"), std::move(zipData));
    QHttpHeaders hdrs = resp.headers();

    hdrs.append(QHttpHeaders::WellKnownHeader::ContentDisposition,
                QStringLiteral("attachment; filename=\"%1\"").arg(filename));
    resp.setHeaders(std::move(hdrs));
    return resp;
}

QHttpServerResponse ApiServer::handleRestoreValidate(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QString caller = sessionUsername(request);

    const QByteArray zipData = request.body();
    if (zipData.isEmpty()) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("Empty body");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    Util::Logger::info(
        QStringLiteral("Restore validate requested by %1: %2 bytes")
        .arg(caller).arg(zipData.size()));

    QString validateError;
    const Maintenance::RestorePreview preview =
        Maintenance::RestoreManager::validate(zipData, validateError);

    if (!preview.valid) {
        QJsonObject err;
        err[QLatin1String("error")] = validateError;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::UnprocessableEntity);
    }

    auto itemToJson = [](const Maintenance::RestoreItemInfo &item) {
        QJsonObject obj;
        obj[QLatin1String("available")] = item.available;
        obj[QLatin1String("count")]     = item.count;
        obj[QLatin1String("warning")]   = item.warning;
        return obj;
    };

    QJsonObject backupInfo;
    backupInfo[QLatin1String("product")]       = preview.backupInfo.product;
    backupInfo[QLatin1String("createdAt")]     = preview.backupInfo.createdAt;
    backupInfo[QLatin1String("hostname")]      = preview.backupInfo.hostname;
    backupInfo[QLatin1String("version")]       = preview.backupInfo.version;
    backupInfo[QLatin1String("revision")]      = preview.backupInfo.revision;
    backupInfo[QLatin1String("zcode")]         = preview.backupInfo.zcode;
    backupInfo[QLatin1String("schemaVersion")] = preview.backupInfo.schemaVersion;

    QJsonArray warnings;
    for (const QString &w : preview.warnings)
        warnings.append(w);

    QJsonObject resp;
    resp[QLatin1String("restoreId")]  = preview.restoreId;
    resp[QLatin1String("backupInfo")] = backupInfo;
    resp[QLatin1String("config")]     = itemToJson(preview.config);
    resp[QLatin1String("devices")]    = itemToJson(preview.devices);
    resp[QLatin1String("registers")]  = itemToJson(preview.registers);
    resp[QLatin1String("users")]      = itemToJson(preview.users);
    resp[QLatin1String("hmi")]        = itemToJson(preview.hmi);
    resp[QLatin1String("warnings")]   = warnings;

    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleRestoreApply(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QString caller = sessionUsername(request);

    QHttpServerResponse pollingCheck(QHttpServerResponse::StatusCode::Ok);
    if (rejectIfPolling(pollingCheck))
        return pollingCheck;

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject()) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("Invalid JSON body");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }
    const QJsonObject body = doc.object();

    const QString restoreId = body[QLatin1String("restoreId")].toString();
    if (restoreId.isEmpty()) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("restoreId required");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
    }

    const QJsonObject optJson = body[QLatin1String("options")].toObject();
    Maintenance::RestoreOptions options;
    options.config    = optJson[QLatin1String("config")].toBool(true);
    options.devices   = optJson[QLatin1String("devices")].toBool(true);
    options.registers = optJson[QLatin1String("registers")].toBool(true);
    options.users     = optJson[QLatin1String("users")].toBool(true);
    options.hmi       = optJson[QLatin1String("hmi")].toBool(true);

    bool restartRequired = false;
    bool rejected        = false;
    QString applyError;
    const bool ok = Maintenance::RestoreManager::apply(
        restoreId, options, m_db, m_pollingManager, restartRequired, applyError, rejected);

    if (!ok) {
        QJsonObject err;
        err[QLatin1String("error")] = applyError;
        if (!rejected)
            err[QLatin1String("restartRequired")] = restartRequired;
        return QHttpServerResponse(err, rejected ? QHttpServerResponse::StatusCode::BadRequest
                                                 : QHttpServerResponse::StatusCode::InternalServerError);
    }

    Util::Logger::info(
        QStringLiteral("Restore applied by %1").arg(caller));

    QJsonObject resp;
    resp[QLatin1String("ok")]              = true;
    resp[QLatin1String("restartRequired")] = restartRequired;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePostFactoryReset(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const QString caller = sessionUsername(request);

    //-----------------------------------------------------------------------//
    // Polling must be stopped before factory reset
    //-----------------------------------------------------------------------//
    if (m_pollingManager->isRunning()) {
        QJsonObject err;
        err[QLatin1String("error")] = QStringLiteral("Stop polling before factory reset");
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::Conflict);
    }

    QString error;
    int ended = 0;
    if (!factoryReset(caller, bearerToken(request), ended, error))
        return jsonError(error, QHttpServerResponse::StatusCode::InternalServerError);

    // The device reboots by itself a few seconds after this response.
    QJsonObject resp;
    resp[QLatin1String("ok")]              = true;
    resp[QLatin1String("rebooting")]       = true;
    resp[QLatin1String("restartRequired")] = false;
    return QHttpServerResponse(resp);
}

//---------------------------------------------------------------------------//
// Factory reset, shared by the API and the front-panel reset switch.
// Polling must already be stopped. keepToken: the session that survives
// (the API caller, so it can ask for the restart); empty ends all.
//---------------------------------------------------------------------------//
bool ApiServer::resetNetwork(const QString &requestedBy, QString &error)
{
    if (!Util::resetNetworkSettings(error)) {
        Util::Logger::error(QStringLiteral("Network reset by %1 failed: %2").arg(requestedBy, error));
        return false;
    }
    Util::Logger::warning(QStringLiteral("Network settings reset to the image defaults by %1; rebooting")
                              .arg(requestedBy));
    scheduleReboot(false);
    return true;
}

bool ApiServer::factoryReset(const QString &requestedBy, const QString &keepToken,
                             int &endedSessions, QString &error)
{
    Util::Logger::info(QStringLiteral("Factory reset requested by %1").arg(requestedBy));

    auto fail = [&error](const QString &message) {
        error = message;
        Util::Logger::error(message);
        return false;
    };

    //-----------------------------------------------------------------------//
    // 1. Config first: the save is atomic, and the old file is kept in
    //    memory so it can be put back if the database step fails.
    //    The reset is then all or nothing.
    //-----------------------------------------------------------------------//
    const QString configPath = QStringLiteral(SR_CONFIG_FILE);
    QByteArray oldConfig;
    {
        QFile f(configPath);
        if (f.open(QIODevice::ReadOnly))
            oldConfig = f.readAll();
    }

    QString cfgErr;
    if (!::factoryReset(configPath, cfgErr))
        return fail(QStringLiteral("Factory reset config failed: %1").arg(cfgErr));

    //-----------------------------------------------------------------------//
    // 2. Database (one transaction): devices, users but admin, login
    //    history, HMI; admin password back to the default.
    //-----------------------------------------------------------------------//
    QString resetErr;
    if (!m_db->factoryReset(resetErr)) {
        if (!oldConfig.isEmpty()) {
            QSaveFile f(configPath);
            if (!f.open(QIODevice::WriteOnly) || f.write(oldConfig) != oldConfig.size() || !f.commit())
                Util::Logger::error(QStringLiteral("Factory reset: previous config not restored: %1")
                                        .arg(f.errorString()));
        }
        return fail(QStringLiteral("Factory reset DB failed: %1").arg(resetErr));
    }

    //-----------------------------------------------------------------------//
    // 3. Trend: recording stops (and does not resume after the reboot) and
    //    every recorded .tnd file is deleted. A firmware package uploaded
    //    but not applied is deleted too.
    //-----------------------------------------------------------------------//
    if (m_trendFileRecorder)
        m_trendFileRecorder->stopByUser();
    Maintenance::Firmware::clearStaged();

    int trendFiles = 0;
    QDir trendDir(QStringLiteral(SR_TFILE_DIR));
    for (const QString &name : trendDir.entryList({QStringLiteral("*.tnd")}, QDir::Files)) {
        if (trendDir.remove(name))
            ++trendFiles;
        else
            Util::Logger::warning(QStringLiteral("Factory reset: cannot delete trend file %1").arg(name));
    }

    //-----------------------------------------------------------------------//
    // 4. Port addresses: the overrides set from the web are deleted, so the
    //    image addresses apply after the reboot.
    //-----------------------------------------------------------------------//
    QString netErr;
    if (!Util::resetNetworkSettings(netErr))
        Util::Logger::warning(QStringLiteral("Factory reset: %1").arg(netErr));

    //-----------------------------------------------------------------------//
    // 5. Sessions: every other session belonged to a deleted user or to
    //    admin under the old password.
    //-----------------------------------------------------------------------//
    endedSessions = removeOtherSessions(keepToken);

    //-----------------------------------------------------------------------//
    // 6. Logs, so nothing above survives the reset.
    //-----------------------------------------------------------------------//
    QString logErr;
    Util::Logger::clearAll(logErr);

    Util::Logger::info(QStringLiteral("Factory reset completed by %1 (%2 trend file(s) deleted, "
                                      "%3 other session(s) ended); rebooting")
                           .arg(requestedBy).arg(trendFiles).arg(endedSessions));

    //-----------------------------------------------------------------------//
    // 7. Time zone and NTP back to the image defaults, then reboot.
    //-----------------------------------------------------------------------//
    scheduleReboot(true);
    return true;
}

//---------------------------------------------------------------------------//
// Runs outside swr.service (systemd-run), so it is not stopped with swr and
// does not block the event loop: timedatectl set-ntp takes ~9 s here.
// The time zone is the image default (meta-swr DEFAULT_TIMEZONE).
// The time commands get at most 30 s; the reboot follows in any case.
// The 2 s delay lets the API response reach the browser first.
// systemd stops swr with SIGTERM on the way down (orderly shutdown).
//---------------------------------------------------------------------------//
void ApiServer::scheduleReboot(bool restoreTime)
{
    static const char kRestoreTime[] =
        "sleep 2; "
        "( timedatectl set-timezone Asia/Seoul; timedatectl set-ntp true ) & p=$!; "
        "i=0; while kill -0 $p 2>/dev/null && [ $i -lt 30 ]; do sleep 1; i=$((i+1)); done; "
        "systemctl reboot";
    static const char kRebootOnly[] = "sleep 2; systemctl reboot";

    const bool started = QProcess::startDetached(
        QStringLiteral("systemd-run"),
        { QStringLiteral("--unit=swr-reboot"), QStringLiteral("--collect"),
          QStringLiteral("/bin/sh"), QStringLiteral("-c"),
          QString::fromLatin1(restoreTime ? kRestoreTime : kRebootOnly) });
    if (!started) {
        Util::Logger::error(QStringLiteral("Cannot schedule the reboot job; rebooting now"));
        QProcess::startDetached(QStringLiteral("systemctl"), { QStringLiteral("reboot") });
    }
}

QHttpServerResponse ApiServer::handleGetSystemNetwork(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    QJsonArray ports;
    for (const Util::NetworkPort &port : Util::readNetworkPorts()) {
        QJsonObject obj;
        obj[QLatin1String("role")]         = port.role;
        obj[QLatin1String("iface")]        = port.iface;
        obj[QLatin1String("present")]      = port.present;
        obj[QLatin1String("linkUp")]       = port.linkUp;
        obj[QLatin1String("speedMbps")]    = port.speedMbps;
        obj[QLatin1String("duplex")]       = port.duplex;
        obj[QLatin1String("macAddress")]   = port.macAddress;
        obj[QLatin1String("ipAddress")]    = port.ipAddress;
        obj[QLatin1String("prefixLength")] = port.prefixLength;
        obj[QLatin1String("netmask")]      = port.netmask;
        obj[QLatin1String("gateway")]      = port.gateway;
        obj[QLatin1String("dns")]          = QJsonArray::fromStringList(port.dns);
        obj[QLatin1String("rxBytes")]      = port.rxBytes;
        obj[QLatin1String("txBytes")]      = port.txBytes;
        ports.append(obj);
    }

    // Saved settings (what the port gets at boot) and the request's port.
    // The browser's address comes in the Host header (lighttpd passes it on).
    QString host = QString::fromLatin1(request.value("Host")).trimmed();
    if (!host.startsWith(QLatin1Char('['))) {            // IPv6 literals never match
        const int colon = host.indexOf(QLatin1Char(':'));
        if (colon >= 0)
            host.truncate(colon);
    }

    QString requestPort;
    const QList<Util::NetworkSettings> settings = Util::readNetworkSettings();
    for (int i = 0; i < ports.size(); ++i) {
        QJsonObject obj = ports.at(i).toObject();
        for (const Util::NetworkSettings &s : settings) {
            if (s.role != obj.value(QLatin1String("role")).toString())
                continue;
            QJsonObject configured;
            configured[QLatin1String("ipAddress")]    = s.ipAddress;
            configured[QLatin1String("prefixLength")] = s.prefixLength;
            configured[QLatin1String("gateway")]      = s.gateway;
            configured[QLatin1String("dns")]          = QJsonArray::fromStringList(s.dns);
            obj[QLatin1String("configured")] = configured;
            obj[QLatin1String("isDefault")]  = s.isDefault;
        }
        if (requestPort.isEmpty() && !host.isEmpty()
            && host == obj.value(QLatin1String("ipAddress")).toString())
            requestPort = obj.value(QLatin1String("role")).toString();
        ports[i] = obj;
    }

    QJsonObject resp;
    resp[QLatin1String("ports")]       = ports;
    resp[QLatin1String("requestPort")] = requestPort.isEmpty() ? QJsonValue() : QJsonValue(requestPort);
    return QHttpServerResponse(resp);
}

//---------------------------------------------------------------------------//
// PUT /api/system/network — static IPv4 settings of one or both ports.
// A port sent replaces all its settings; a port not sent keeps its own and
// is still checked against the one sent (subnet overlap, one gateway).
// Saved to the networkd override files, applied by a reboot.
//---------------------------------------------------------------------------//
QHttpServerResponse ApiServer::handlePutSystemNetwork(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    const auto badRequest = [](const QString &msg) {
        return jsonError(msg, QHttpServerResponse::StatusCode::BadRequest);
    };

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return badRequest(QStringLiteral("Invalid JSON body"));
    const QJsonValue portsValue = doc.object().value(QLatin1String("ports"));
    if (!portsValue.isArray() || portsValue.toArray().isEmpty())
        return badRequest(QStringLiteral("ports must be a non-empty array"));

    const QList<Util::NetworkSettings> current = Util::readNetworkSettings();
    QList<Util::NetworkSettings> merged = current;
    QStringList sentRoles;

    for (const QJsonValue &v : portsValue.toArray()) {
        if (!v.isObject())
            return badRequest(QStringLiteral("Each port must be an object"));
        const QJsonObject o = v.toObject();

        const QString role = o.value(QLatin1String("role")).toString();
        auto it = std::find_if(merged.begin(), merged.end(),
                               [&role](const Util::NetworkSettings &s) { return s.role == role; });
        if (it == merged.end())
            return badRequest(QStringLiteral("role must be \"field\" or \"service\""));
        if (sentRoles.contains(role))
            return badRequest(QStringLiteral("The %1 port is listed twice").arg(role));
        sentRoles.append(role);

        const QJsonValue ip     = o.value(QLatin1String("ipAddress"));
        const QJsonValue prefix = o.value(QLatin1String("prefixLength"));
        const QJsonValue gw     = o.value(QLatin1String("gateway"));
        const QJsonValue dns    = o.value(QLatin1String("dns"));

        if (!ip.isString())
            return badRequest(QStringLiteral("Invalid IP address for the %1 port").arg(role));
        if (!prefix.isDouble() || prefix.toDouble() != std::floor(prefix.toDouble()))
            return badRequest(QStringLiteral("Prefix length for the %1 port must be 8 to 30").arg(role));
        if (!gw.isUndefined() && !gw.isNull() && !gw.isString())
            return badRequest(QStringLiteral("Invalid gateway for the %1 port").arg(role));
        if (!dns.isUndefined() && !dns.isNull() && !dns.isArray())
            return badRequest(QStringLiteral("dns for the %1 port must be an array").arg(role));

        Util::NetworkSettings s;
        s.role         = role;
        s.ipAddress    = ip.toString().trimmed();
        s.prefixLength = prefix.toInt();
        s.gateway      = gw.toString().trimmed();
        for (const QJsonValue &d : dns.toArray()) {
            if (!d.isString())
                return badRequest(QStringLiteral("Invalid DNS server for the %1 port").arg(role));
            if (!d.toString().trimmed().isEmpty())
                s.dns.append(d.toString().trimmed());
        }
        s.isDefault = false;
        *it = s;
    }

    const QString invalid = Util::validateNetworkSettings(merged);
    if (!invalid.isEmpty())
        return badRequest(invalid);

    //-----------------------------------------------------------------------//
    // Nothing changed: no reboot.
    //-----------------------------------------------------------------------//
    QStringList changed;
    for (int i = 0; i < merged.size(); ++i)
        if (!merged.at(i).sameAddressing(current.at(i)))
            changed.append(merged.at(i).role);

    if (changed.isEmpty()) {
        QJsonObject resp;
        resp[QLatin1String("ok")]              = true;
        resp[QLatin1String("changed")]         = false;
        resp[QLatin1String("rebooting")]       = false;
        resp[QLatin1String("restartRequired")] = false;
        return QHttpServerResponse(resp);
    }

    //-----------------------------------------------------------------------//
    // Save the changed ports; if the second save fails, the first is put back.
    //-----------------------------------------------------------------------//
    QList<Util::NetworkSettings> saved;
    for (const Util::NetworkSettings &s : merged) {
        if (!changed.contains(s.role))
            continue;
        QString error;
        if (!Util::saveNetworkSettings(s, error)) {
            for (const Util::NetworkSettings &done : saved) {
                for (const Util::NetworkSettings &old : current) {
                    QString undoErr;
                    if (old.role == done.role && !Util::saveNetworkSettings(old, undoErr))
                        Util::Logger::error(QStringLiteral("Network settings not restored: %1").arg(undoErr));
                }
            }
            Util::Logger::error(QStringLiteral("Network settings not saved: %1").arg(error));
            return jsonError(error, QHttpServerResponse::StatusCode::InternalServerError);
        }
        saved.append(s);
    }

    const QString caller = sessionUsername(request);
    for (const Util::NetworkSettings &s : saved) {
        Util::Logger::info(QStringLiteral("Network settings of the %1 port changed by %2: %3/%4, gateway %5, DNS %6")
                               .arg(s.role, caller, s.ipAddress).arg(s.prefixLength)
                               .arg(s.gateway.isEmpty() ? QStringLiteral("-") : s.gateway,
                                    s.dns.isEmpty() ? QStringLiteral("-") : s.dns.join(QLatin1Char(' '))));
    }
    Util::Logger::info(QStringLiteral("Rebooting to apply the network settings"));

    scheduleReboot(false);

    QJsonObject resp;
    resp[QLatin1String("ok")]              = true;
    resp[QLatin1String("changed")]         = true;
    resp[QLatin1String("rebooting")]       = true;
    resp[QLatin1String("restartRequired")] = false;
    return QHttpServerResponse(resp);
}

//---------------------------------------------------------------------------//
// Firmware update (TM2KMF-STD hex way): upload → check → apply = flag + reboot.
// The image's swr-update.service runs firmware-rst.sh while booting.
//---------------------------------------------------------------------------//
static QJsonArray firmwareFilesJson(const QList<Maintenance::Firmware::FileEntry> &files, qint64 &total)
{
    QJsonArray arr;
    total = 0;
    for (const auto &f : files) {
        QJsonObject o;
        o[QLatin1String("name")] = f.name;
        o[QLatin1String("size")] = f.size;
        arr.append(o);
        total += f.size;
    }
    return arr;
}

QHttpServerResponse ApiServer::handleGetFirmware(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);
    namespace FW = Maintenance::Firmware;

    QJsonObject resp;
    resp[QLatin1String("updateSupported")] = FW::updateSupported();

    const auto staged = FW::stagedFiles();
    if (staged.isEmpty()) {
        resp[QLatin1String("staged")] = QJsonValue();
    } else {
        qint64 total = 0;
        QJsonObject st;
        st[QLatin1String("files")]      = firmwareFilesJson(staged, total);
        st[QLatin1String("totalBytes")] = total;
        resp[QLatin1String("staged")] = st;
    }
    resp[QLatin1String("pending")] = FW::pending();

    const FW::LastResult last = FW::lastResult();
    if (last.valid) {
        QJsonObject lr;
        lr[QLatin1String("time")]   = last.time;
        lr[QLatin1String("result")] = last.result;
        lr[QLatin1String("detail")] = last.detail;
        resp[QLatin1String("lastResult")] = lr;
    } else {
        resp[QLatin1String("lastResult")] = QJsonValue();
    }
    resp[QLatin1String("log")] = FW::logTail(4096);

    QJsonObject build;
    build[QLatin1String("ver")]         = SR_VERSION;
    build[QLatin1String("rev")]         = SR_REVISION;
    build[QLatin1String("zcode")]       = SR_ZCODE;
    build[QLatin1String("buildCommit")] = Util::buildCommit();
    build[QLatin1String("buildTime")]   = Util::buildTime();
    resp[QLatin1String("build")] = build;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePostFirmware(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);
    namespace FW = Maintenance::Firmware;

    QList<FW::FileEntry> files;
    QString error;
    int status = 400;
    if (!FW::stagePackage(request.body(), files, error, status)) {
        Util::Logger::warning(QStringLiteral("Firmware package rejected: %1").arg(error));
        return jsonError(error, static_cast<QHttpServerResponse::StatusCode>(status));
    }

    qint64 total = 0;
    QJsonObject resp;
    resp[QLatin1String("ok")]         = true;
    resp[QLatin1String("files")]      = firmwareFilesJson(files, total);
    resp[QLatin1String("totalBytes")] = total;

    Util::Logger::info(QStringLiteral("Firmware package uploaded by %1: %2 file(s), %3 bytes")
                           .arg(sessionUsername(request)).arg(files.size()).arg(total));
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePostFirmwareApply(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    QString error;
    if (!Maintenance::Firmware::markForApply(error)) {
        const bool conflict = error.startsWith(QLatin1String("No update package"))
                           || error.startsWith(QLatin1String("This image"));
        return jsonError(error, conflict ? QHttpServerResponse::StatusCode::Conflict
                                         : QHttpServerResponse::StatusCode::InternalServerError);
    }

    Util::Logger::warning(QStringLiteral("Firmware update applied by %1; rebooting").arg(sessionUsername(request)));
    scheduleReboot(false);

    QJsonObject resp;
    resp[QLatin1String("ok")]        = true;
    resp[QLatin1String("rebooting")] = true;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleDeleteFirmware(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return std::move(*err);

    Maintenance::Firmware::clearStaged();
    Util::Logger::info(QStringLiteral("Firmware package removed by %1").arg(sessionUsername(request)));

    QJsonObject resp;
    resp[QLatin1String("ok")] = true;
    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handleGetSystemResources(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const Util::SystemResources res = m_systemMonitor->resources();

    QJsonObject cpu;
    cpu[QLatin1String("usagePercent")] = res.cpuUsagePercent;
    cpu[QLatin1String("loadAvg1")]     = res.loadAvg1;
    cpu[QLatin1String("loadAvg5")]     = res.loadAvg5;
    cpu[QLatin1String("loadAvg15")]    = res.loadAvg15;
    cpu[QLatin1String("tempCelsius")]  = res.cpuTempCelsius;

    QJsonObject memory;
    memory[QLatin1String("totalKb")]      = res.memTotalKb;
    memory[QLatin1String("usedKb")]       = res.memUsedKb;
    memory[QLatin1String("usagePercent")] = res.memUsagePercent;

    QJsonObject swap;
    swap[QLatin1String("totalKb")]      = res.swapTotalKb;
    swap[QLatin1String("usedKb")]       = res.swapUsedKb;
    swap[QLatin1String("usagePercent")] = res.swapUsagePercent;

    QJsonArray disks;
    for (const Util::DiskStat &d : res.disks) {
        QJsonObject obj;
        obj[QLatin1String("mount")]        = d.mount;
        obj[QLatin1String("totalMb")]      = d.totalMb;
        obj[QLatin1String("usedMb")]       = d.usedMb;
        obj[QLatin1String("usagePercent")] = d.usagePercent;
        disks.append(obj);
    }

    QJsonObject network;
    for (const Util::NetStat &n : res.network) {
        QJsonObject obj;
        obj[QLatin1String("rxBytes")] = n.rxBytes;
        obj[QLatin1String("txBytes")] = n.txBytes;
        network[n.iface] = obj;
    }

    QJsonObject resp;
    resp[QLatin1String("cpu")]           = cpu;
    resp[QLatin1String("memory")]        = memory;
    resp[QLatin1String("swap")]          = swap;
    resp[QLatin1String("disk")]          = disks;
    resp[QLatin1String("network")]       = network;
    resp[QLatin1String("uptimeSeconds")] = res.uptimeSeconds;
    resp[QLatin1String("cachedAt")]      = res.cachedAt.toString(Qt::ISODate);
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
//---------------------------------------------------------------------------//
// timedatectl and hwclock can take seconds (set-ntp ~9s on this board). The
// main thread's event loop also serves the Modbus TCP server, the trend
// recorder and every other request, so these commands run on a small pool and
// the handler returns a future. Authentication and input checks stay on the
// main thread (they use the database connection, which belongs to it).
//---------------------------------------------------------------------------//
static QThreadPool &systemCommandPool()
{
    static QThreadPool pool;
    pool.setMaxThreadCount(2);
    return pool;
}

template <typename Work>
static QFuture<QHttpServerResponse> runSystemCommand(Work work)
{
    auto promise = std::make_shared<QPromise<QHttpServerResponse>>();
    QFuture<QHttpServerResponse> future = promise->future();
    promise->start();
    systemCommandPool().start([promise, work = std::move(work)]() mutable {
        promise->addResult(work());
        promise->finish();
    });
    return future;
}

static QFuture<QHttpServerResponse> readyResponse(QHttpServerResponse &&response)
{
    return QtFuture::makeReadyValueFuture(std::move(response));
}


// `timedatectl show` as key=value pairs; empty when it fails.
static QHash<QString, QString> timedatectlShow()
{
    QProcess proc;
    proc.start(QStringLiteral("timedatectl"), QStringList() << QStringLiteral("show"));
    QHash<QString, QString> values;
    if (!proc.waitForFinished(3000))
        return values;
    // Compare whole keys: the output also has "CanNTP=yes", which contains "NTP=yes".
    for (const QString &line : QString::fromUtf8(proc.readAllStandardOutput()).split(QLatin1Char('\n'))) {
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq > 0)
            values.insert(line.left(eq), line.mid(eq + 1).trimmed());
    }
    return values;
}

// ---------------------------------------------------------------------------
// GET /api/system/time
// ---------------------------------------------------------------------------
QFuture<QHttpServerResponse> ApiServer::handleGetSystemTime(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return readyResponse(std::move(*err));

    return runSystemCommand([]() {
        const QHash<QString, QString> show = timedatectlShow();

        const QDateTime utcNow   = QDateTime::currentDateTimeUtc();
        const QDateTime localNow = utcNow.toLocalTime();

        QJsonObject resp;
        resp[QLatin1String("ntpEnabled")] = show.value(QStringLiteral("NTP")) == QLatin1String("yes");
        resp[QLatin1String("synced")]     = show.value(QStringLiteral("NTPSynchronized")) == QLatin1String("yes");
        resp[QLatin1String("timezone")]   = show.value(QStringLiteral("Timezone"), QStringLiteral("UTC"));
        resp[QLatin1String("localTime")]  = localNow.toString(Qt::ISODate);
        resp[QLatin1String("utcTime")]    = utcNow.toString(Qt::ISODate);
        return QHttpServerResponse(resp);
    });
}

// ---------------------------------------------------------------------------
// PUT /api/system/ntp
// ---------------------------------------------------------------------------
QFuture<QHttpServerResponse> ApiServer::handlePutSystemNtp(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return readyResponse(std::move(*err));

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject() || !doc.object().contains(QLatin1String("enabled")))
        return readyResponse(jsonError(QStringLiteral("Missing 'enabled' field"),
                                       QHttpServerResponse::StatusCode::BadRequest));

    const bool enable = doc.object().value(QLatin1String("enabled")).toBool();

    return runSystemCommand([enable]() {
        QProcess proc;
        proc.start(QStringLiteral("timedatectl"),
                   QStringList() << QStringLiteral("set-ntp")
                                 << (enable ? QStringLiteral("true") : QStringLiteral("false")));
        // set-ntp starts/stops ntpd and reloads systemd, which takes ~9s on this board
        // (systemd 259). Answer only once it is done so the UI state matches the device.
        if (!proc.waitForFinished(20000)) {
            proc.kill();
            proc.waitForFinished(1000);
            return jsonError(QStringLiteral("timedatectl set-ntp timed out"),
                             QHttpServerResponse::StatusCode::InternalServerError);
        }
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0)
            return jsonError(QStringLiteral("timedatectl set-ntp failed: ")
                                 + QString::fromUtf8(proc.readAllStandardError()).trimmed(),
                             QHttpServerResponse::StatusCode::InternalServerError);

        QJsonObject resp;
        resp[QLatin1String("ok")]         = true;
        resp[QLatin1String("ntpEnabled")] = enable;
        return QHttpServerResponse(resp);
    });
}

// ---------------------------------------------------------------------------
// PUT /api/system/timezone
// ---------------------------------------------------------------------------
QFuture<QHttpServerResponse> ApiServer::handlePutSystemTimezone(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return readyResponse(std::move(*err));

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject() || !doc.object().contains(QLatin1String("timezone")))
        return readyResponse(jsonError(QStringLiteral("Missing 'timezone' field"),
                                       QHttpServerResponse::StatusCode::BadRequest));

    const QString tz = doc.object().value(QLatin1String("timezone")).toString().trimmed();

    // Reject obviously invalid input (path traversal / injection guard)
    if (tz.isEmpty() || tz.contains(QLatin1Char(';')) || tz.contains(QLatin1Char('&'))
        || tz.contains(QLatin1String("..")))
        return readyResponse(jsonError(QStringLiteral("Invalid timezone identifier"),
                                       QHttpServerResponse::StatusCode::BadRequest));

    return runSystemCommand([tz]() {
        QProcess proc;
        proc.start(QStringLiteral("timedatectl"),
                   QStringList() << QStringLiteral("set-timezone") << tz);
        if (!proc.waitForFinished(5000)) {
            proc.kill();
            proc.waitForFinished(1000);
            return jsonError(QStringLiteral("timedatectl set-timezone timed out"),
                             QHttpServerResponse::StatusCode::InternalServerError);
        }
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0)
            return jsonError(QStringLiteral("Invalid timezone or timedatectl failed"),
                             QHttpServerResponse::StatusCode::BadRequest);

        QJsonObject resp;
        resp[QLatin1String("ok")]       = true;
        resp[QLatin1String("timezone")] = tz;
        return QHttpServerResponse(resp);
    });
}

// ---------------------------------------------------------------------------
// PUT /api/system/time  (manual time — NTP must be off)
// ---------------------------------------------------------------------------
QFuture<QHttpServerResponse> ApiServer::handlePutSystemTime(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::AdminOnly)) return readyResponse(std::move(*err));

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject() || !doc.object().contains(QLatin1String("datetime")))
        return readyResponse(jsonError(QStringLiteral("Missing 'datetime' field"),
                                       QHttpServerResponse::StatusCode::BadRequest));

    const QString dtStr = doc.object().value(QLatin1String("datetime")).toString().trimmed();
    const QDateTime dt  = QDateTime::fromString(dtStr, Qt::ISODate);
    if (!dt.isValid())
        return readyResponse(jsonError(
            QStringLiteral("Invalid datetime format. Use ISO 8601 (e.g. 2026-09-04T16:30:00)"),
            QHttpServerResponse::StatusCode::BadRequest));

    // timedatectl expects "YYYY-MM-DD HH:MM:SS"
    const QString formatted = dt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));

    return runSystemCommand([formatted]() {
        if (timedatectlShow().value(QStringLiteral("NTP")) == QLatin1String("yes"))
            return jsonError(QStringLiteral("NTP is active. Disable NTP before setting manual time."),
                             QHttpServerResponse::StatusCode::Conflict);

        QProcess proc;
        proc.start(QStringLiteral("timedatectl"),
                   QStringList() << QStringLiteral("set-time") << formatted);
        if (!proc.waitForFinished(5000)) {
            proc.kill();
            proc.waitForFinished(1000);
            return jsonError(QStringLiteral("timedatectl set-time timed out"),
                             QHttpServerResponse::StatusCode::InternalServerError);
        }
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            const QString stdErr = QString::fromUtf8(proc.readAllStandardError()).trimmed();
            // systemd (wrynose and later) refuses a clock earlier than the OS build time.
            // That is an input problem, not a server failure.
            if (stdErr.contains(QLatin1String("before build time")))
                return jsonError(QStringLiteral("Time is earlier than the OS build date. Enter a later date and time."),
                                 QHttpServerResponse::StatusCode::BadRequest);
            return jsonError(QStringLiteral("timedatectl set-time failed: ") + stdErr,
                             QHttpServerResponse::StatusCode::InternalServerError);
        }

        // Sync system clock → external RTC (RS5C372A on /dev/rtc0)
        QProcess hwclock;
        hwclock.start(QStringLiteral("hwclock"), QStringList() << QStringLiteral("--systohc"));
        const bool rtcSaved = hwclock.waitForFinished(3000)
                           && hwclock.exitStatus() == QProcess::NormalExit && hwclock.exitCode() == 0;
        if (!rtcSaved)
            Util::Logger::warning(QStringLiteral("hwclock --systohc failed: the RTC keeps the old time"));

        QJsonObject resp;
        resp[QLatin1String("ok")]        = true;
        resp[QLatin1String("localTime")] = QDateTime::currentDateTime().toString(Qt::ISODate);
        return QHttpServerResponse(resp);
    });
}

// ===========================================================================
// HMI Tags
// ===========================================================================

static bool isExprTag(const Model::HmiTag &t)
{
    return t.kind == QLatin1String("expr");
}

static bool isParamTag(const Model::HmiTag &t)
{
    return t.kind == QLatin1String("param");
}

static bool isRegisterTag(const Model::HmiTag &t)
{
    return t.kind == QLatin1String("register");
}

// The definition of a stored setting tag (checked when it was saved)
static Hmi::ParamDef paramDefOf(const Model::HmiTag &t)
{
    Hmi::ParamDef def;
    Hmi::valueTypeFromString(t.valueType, def.vt);
    def.initial  = Hmi::paramFromText(t.paramInit);
    def.hasMin   = t.hasMin;
    def.min      = t.minValue;
    def.hasMax   = t.hasMax;
    def.max      = t.maxValue;
    def.decimals = t.decimals;
    return def;
}

// Stored ASTs are always JSON objects (validateExpr requires an object root).
// Parsed once per distinct text: the text itself is the key, so an edited
// expression just misses the cache. Only the HTTP thread calls this.
static QJsonValue exprFromText(const QString &text)
{
    static QHash<QString, QJsonValue> cache;
    const auto it = cache.constFind(text);
    if (it != cache.constEnd())
        return it.value();
    if (cache.size() >= 2 * Hmi::kMaxTags)
        cache.clear();   // old texts of edited tags pile up; start over
    const QJsonValue v = QJsonDocument::fromJson(text.toUtf8()).object();
    cache.insert(text, v);
    return v;
}

static QSet<QString> exprRefsOf(const QJsonValue &expr)
{
    Hmi::ExprInfo info;
    QString err, path;
    Hmi::validateExpr(expr, info, err, path);
    return info.refs;
}

// Tag ids an expression refers to that are not in tagIds, sorted.
static QJsonArray missingRefsJson(const QSet<QString> &refs, const QSet<QString> &tagIds)
{
    QStringList missing;
    for (const QString &r : refs)
        if (!tagIds.contains(r))
            missing.append(r);
    missing.sort();
    return QJsonArray::fromStringList(missing);
}

// Path of the first node that refers to tagId ("" = root), or a null string.
static QString findTagPath(const QJsonValue &node, const QString &tagId, const QString &at = QString())
{
    const QJsonObject obj = node.toObject();
    if (obj.value(QLatin1String("tag")).toString() == tagId)
        return at.isNull() ? QStringLiteral("") : at;
    const QJsonArray args = obj.value(QLatin1String("args")).toArray();
    for (int i = 0; i < args.size(); ++i) {
        const QString child = (at.isEmpty() ? QString() : at + QLatin1Char('.'))
                              + QStringLiteral("args[%1]").arg(i);
        const QString found = findTagPath(args.at(i), tagId, child);
        if (!found.isNull())
            return found;
    }
    return QString();
}

static QJsonObject hmiTagToJson(const Model::HmiTag &t, const Store::DeviceList &devices,
                                const QSet<QString> &tagIds)
{
    QJsonObject o;
    o[QLatin1String("id")]   = t.id;
    o[QLatin1String("name")] = t.name;
    o[QLatin1String("kind")] = t.kind;

    if (isParamTag(t)) {
        const bool number = t.valueType == QLatin1String("number");
        QJsonObject src;
        src[QLatin1String("valueType")] = t.valueType;
        src[QLatin1String("initial")]   = Hmi::paramFromText(t.paramInit);
        const QJsonValue value = Hmi::paramFromText(t.paramValue);
        o[QLatin1String("source")]    = src;
        o[QLatin1String("value")]     = value.isUndefined() ? QJsonValue() : value;
        o[QLatin1String("unit")]      = t.unit.isEmpty() ? QJsonValue() : t.unit;
        o[QLatin1String("decimals")]  = (number && t.decimals >= 0) ? QJsonValue(t.decimals) : QJsonValue();
        o[QLatin1String("min")]       = (number && t.hasMin) ? QJsonValue(t.minValue) : QJsonValue();
        o[QLatin1String("max")]       = (number && t.hasMax) ? QJsonValue(t.maxValue) : QJsonValue();
        o[QLatin1String("scale")]     = QJsonValue();
        o[QLatin1String("access")]    = QStringLiteral("rw");
        o[QLatin1String("createdAt")] = t.createdAt;
        o[QLatin1String("updatedAt")] = t.updatedAt;
        return o;
    }

    if (isExprTag(t)) {
        const QJsonValue expr = exprFromText(t.expr);
        QJsonObject src;
        src[QLatin1String("valueType")] = t.valueType;
        src[QLatin1String("expr")]      = expr;
        o[QLatin1String("source")]      = src;
        o[QLatin1String("unit")]        = t.unit.isEmpty() ? QJsonValue() : t.unit;
        o[QLatin1String("decimals")]    = (t.valueType == QLatin1String("number") && t.decimals >= 0)
                                          ? QJsonValue(t.decimals) : QJsonValue();
        o[QLatin1String("min")]         = QJsonValue();
        o[QLatin1String("max")]         = QJsonValue();
        o[QLatin1String("scale")]       = QJsonValue();
        o[QLatin1String("access")]      = QStringLiteral("r");
        o[QLatin1String("missingRefs")] = missingRefsJson(exprRefsOf(expr), tagIds);
        o[QLatin1String("createdAt")]   = t.createdAt;
        o[QLatin1String("updatedAt")]   = t.updatedAt;
        return o;
    }

    //-----------------------------------------------------------//
    // Source details are looked up on every response, not stored,
    // so renaming a device or register shows up immediately.
    //-----------------------------------------------------------//
    bool regFound = false;
    const Model::RegisterConfig reg = devices.findByRegisterId(t.registerId, regFound);
    Model::DeviceInfo dev;
    bool found = false;
    if (regFound) {
        try {
            dev   = devices.get(reg.deviceId);
            found = true;
        } catch (const std::out_of_range &) {}
    }
    auto orNull = [found](const QJsonValue &v) { return found ? v : QJsonValue(); };

    QJsonObject src;
    src[QLatin1String("registerId")]          = t.registerId;
    src[QLatin1String("deviceId")]            = orNull(reg.deviceId);
    src[QLatin1String("deviceCode")]          = orNull(dev.deviceCode);
    src[QLatin1String("deviceDisplayName")]   = orNull(dev.displayName);
    src[QLatin1String("registerTagName")]     = orNull(reg.tagName);
    src[QLatin1String("registerDisplayName")] = orNull(reg.displayName);
    src[QLatin1String("localAddress")]        = orNull(reg.localAddress);
    src[QLatin1String("unifiedAddress")]      = orNull(reg.unifiedAddress);
    // What the frontend needs to turn raw values into display values.
    src[QLatin1String("registerType")]        = orNull(Model::registerTypeToString(reg.type));
    src[QLatin1String("length")]              = orNull(reg.length);
    src[QLatin1String("scale")]               = orNull(reg.scale);
    src[QLatin1String("isSigned")]            = orNull(reg.isSigned);
    src[QLatin1String("minValue")]            = orNull(reg.minValue);
    src[QLatin1String("maxValue")]            = orNull(reg.maxValue);
    o[QLatin1String("source")] = src;
    o[QLatin1String("unit")]     = t.unit.isEmpty()    ? QJsonValue()       : t.unit;
    o[QLatin1String("min")]      = t.hasMin            ? QJsonValue(t.minValue) : QJsonValue();
    o[QLatin1String("max")]      = t.hasMax            ? QJsonValue(t.maxValue) : QJsonValue();
    o[QLatin1String("scale")]    = t.hasScale          ? QJsonValue(t.scale)    : QJsonValue();
    o[QLatin1String("access")]   = t.access.isEmpty()  ? QJsonValue()       : t.access;
    o[QLatin1String("createdAt")] = t.createdAt;
    o[QLatin1String("updatedAt")] = t.updatedAt;
    return o;
}

static QSet<QString> hmiTagIdSet(const QList<Model::HmiTag> &tags)
{
    QSet<QString> ids;
    for (const Model::HmiTag &t : tags)
        ids.insert(t.id);
    return ids;
}

//-----------------------------------------------------------//
// Tag body (POST / PUT). defaultKind applies when the body has no
// "kind": "register" for POST, the stored kind for PUT.
// On failure status is 400, or 422 for an expression that does not
// validate (path then points at the node).
//-----------------------------------------------------------//
struct HmiTagBodyError {
    QString message;
    QString path;          // null unless the expression is at fault
    QHttpServerResponse::StatusCode status = QHttpServerResponse::StatusCode::BadRequest;
};

static bool parseHmiTagBody(const QJsonObject &body, const QString &defaultKind,
                            Model::HmiTag &tag, HmiTagBodyError &err)
{
    if (!body.contains(QLatin1String("name")) ||
        !body.contains(QLatin1String("source"))) {
        err.message = QStringLiteral("Missing required fields: name, source");
        return false;
    }
    tag.name = body.value(QLatin1String("name")).toString().trimmed();
    if (tag.name.isEmpty()) { err.message = QStringLiteral("'name' must not be empty"); return false; }

    tag.kind = defaultKind;
    if (body.contains(QLatin1String("kind"))) {
        const QJsonValue k = body.value(QLatin1String("kind"));
        if (!k.isString() || (k.toString() != QLatin1String("register") &&
                              k.toString() != QLatin1String("expr") &&
                              k.toString() != QLatin1String("param"))) {
            err.message = QStringLiteral("'kind' must be \"register\", \"expr\" or \"param\"");
            return false;
        }
        tag.kind = k.toString();
    }

    const QJsonObject src = body.value(QLatin1String("source")).toObject();

    if (isParamTag(tag)) {
        // access / scale do not apply; min / max / decimals / unit only to
        // number tags. The current value is set by the caller.
        Hmi::ParamDef def;
        const Hmi::ParamStatus st = Hmi::parseParamDef(
            src.value(QLatin1String("valueType")), src.value(QLatin1String("initial")),
            body.value(QLatin1String("min")), body.value(QLatin1String("max")),
            body.value(QLatin1String("decimals")), def, err.message);
        if (st != Hmi::ParamStatus::Ok) {
            if (err.message.startsWith(QLatin1String("'valueType'")) ||
                err.message.startsWith(QLatin1String("'initial'")))
                err.message = QStringLiteral("'source.") + err.message.mid(1);
            err.status = st == Hmi::ParamStatus::BadRule
                         ? QHttpServerResponse::StatusCode::UnprocessableEntity
                         : QHttpServerResponse::StatusCode::BadRequest;
            return false;
        }
        if (body.contains(QLatin1String("unit")))
            tag.unit = body.value(QLatin1String("unit")).toString();
        DataCollection::Database::fillHmiParamTag(tag, def);
        return true;
    }

    if (isExprTag(tag)) {
        // min / max / scale / access do not apply to computed tags and are ignored
        Hmi::ValueType vt;
        if (!Hmi::valueTypeFromString(src.value(QLatin1String("valueType")).toString(), vt)) {
            err.message = QStringLiteral("'source.valueType' must be \"bool\", \"number\" or \"string\"");
            return false;
        }
        if (!src.contains(QLatin1String("expr"))) {
            err.message = QStringLiteral("'source.expr' is required");
            return false;
        }
        const QJsonValue expr = src.value(QLatin1String("expr"));
        Hmi::ExprInfo info;
        QString path;
        if (!Hmi::validateExpr(expr, info, err.message, path)) {
            err.path   = path;
            err.status = QHttpServerResponse::StatusCode::UnprocessableEntity;
            return false;
        }
        // decimals: number tags only; other value types ignore it and store
        // null. A PUT replaces the tag, so an absent decimals means null.
        int decimals = -1;
        if (vt == Hmi::ValueType::Number &&
            !Hmi::decimalsFromJson(body.value(QLatin1String("decimals")), decimals)) {
            err.message = QStringLiteral("'decimals' must be an integer 0–%1 or null").arg(Hmi::kDecimalsMax);
            err.status  = QHttpServerResponse::StatusCode::UnprocessableEntity;
            return false;
        }
        tag.valueType = Hmi::valueTypeToString(vt);
        tag.decimals  = decimals;
        tag.expr      = QString::fromUtf8(QJsonDocument(expr.toObject()).toJson(QJsonDocument::Compact));
        if (body.contains(QLatin1String("unit")))
            tag.unit = body.value(QLatin1String("unit")).toString();
        return true;
    }

    tag.registerId = src.value(QLatin1String("registerId")).toInt(-1);
    if (tag.registerId < 0) { err.message = QStringLiteral("'source.registerId' is required"); return false; }

    if (body.contains(QLatin1String("unit")))
        tag.unit = body.value(QLatin1String("unit")).toString();
    if (body.contains(QLatin1String("min")) && !body.value(QLatin1String("min")).isNull())
        { tag.hasMin = true; tag.minValue = body.value(QLatin1String("min")).toDouble(); }
    if (body.contains(QLatin1String("max")) && !body.value(QLatin1String("max")).isNull())
        { tag.hasMax = true; tag.maxValue = body.value(QLatin1String("max")).toDouble(); }
    // "decimals" is no longer accepted and is ignored if sent.
    if (body.contains(QLatin1String("scale")) && !body.value(QLatin1String("scale")).isNull()) {
        const QJsonValue sc = body.value(QLatin1String("scale"));
        if (!sc.isDouble() || !Model::isHmiTagScale(sc.toDouble())) {
            err.message = QStringLiteral("'scale' must be null or one of 100, 10, 1, 0.1, 0.01, 0.001");
            return false;
        }
        tag.hasScale = true;
        tag.scale    = sc.toDouble();
    }
    if (body.contains(QLatin1String("access"))) {
        const QString acc = body.value(QLatin1String("access")).toString();
        if (!acc.isEmpty() && acc != QLatin1String("r") && acc != QLatin1String("rw")) {
            err.message = QStringLiteral("'access' must be 'r' or 'rw'");
            return false;
        }
        tag.access = acc;
    }
    return true;
}

//-----------------------------------------------------------//
// A computed tag about to be saved, checked against every other tag:
// its references must exist, and the graph must stay acyclic and
// within kExprMaxDepth.
//-----------------------------------------------------------//
static bool checkExprTagAgainst(const Model::HmiTag &tag, const QList<Model::HmiTag> &others,
                                HmiTagBodyError &err)
{
    QSet<QString> ids;
    QHash<QString, QSet<QString>> graph;
    for (const Model::HmiTag &t : others) {
        if (t.id == tag.id)
            continue;
        ids.insert(t.id);
        if (isExprTag(t))
            graph.insert(t.id, exprRefsOf(exprFromText(t.expr)));
    }
    ids.insert(tag.id);

    const QJsonValue expr = exprFromText(tag.expr);
    const QSet<QString> refs = exprRefsOf(expr);
    QStringList sorted = refs.values();
    sorted.sort();
    for (const QString &r : sorted) {
        if (!ids.contains(r)) {
            err.message = QStringLiteral("tag not found: %1").arg(r);
            err.path    = findTagPath(expr, r);
            err.status  = QHttpServerResponse::StatusCode::UnprocessableEntity;
            return false;
        }
    }
    graph.insert(tag.id, refs);

    if (!Hmi::checkGraph(graph, err.message)) {
        err.path   = QStringLiteral("");
        err.status = QHttpServerResponse::StatusCode::UnprocessableEntity;
        return false;
    }
    return true;
}

static QHttpServerResponse hmiTagBodyError(const HmiTagBodyError &err)
{
    QJsonObject e;
    e[QLatin1String("error")] = err.message;
    if (!err.path.isNull())
        e[QLatin1String("path")] = err.path;
    return QHttpServerResponse(e, err.status);
}

//-----------------------------------------------------------//
// Current state of a register tag's register: the raw word (null when
// unusable) and the quality, as GET /api/hmi/values reports them.
//-----------------------------------------------------------//
struct RegisterTagState {
    bool                       regFound = false;
    Model::RegisterConfig      reg;
    QJsonValue                 raw;
    Model::DataQuality         q = Model::DataQuality::Bad;
};

static RegisterTagState registerTagState(const Model::HmiTag &t,
                                         const Store::DeviceList &devices,
                                         const Store::RegisterTable &table,
                                         const QDateTime &now)
{
    RegisterTagState s;
    s.reg = devices.findByRegisterId(t.registerId, s.regFound);
    if (!s.regFound)
        return s;

    const Model::RegisterState state = table.state(s.reg.unifiedAddress);
    s.q = devices.isEnabled(s.reg.deviceId) ? Model::computeQuality(state, now)
                                            : Model::DataQuality::Disabled;

    // A register with no entry yet comes back default-constructed (value 0, no lastUpdated),
    // so require that a value was actually received. A failed poll keeps the last value
    // (isValid = false); q decides when it is too old, so one missed cycle does not blank it.
    const bool hasValue = state.lastUpdated.isValid();

    // raw: the word read from the device, unscaled and unsigned (coils 0/1).
    // null when there is no usable value (bad, disabled, nothing received yet).
    // Multi-word registers are not supported by HMI tags yet, so they have no raw.
    const bool usable = s.q != Model::DataQuality::Bad && s.q != Model::DataQuality::Disabled;
    s.raw = QJsonValue(QJsonValue::Null);
    if (hasValue && usable && s.reg.length == 1) {
        if (s.reg.type == Model::RegisterType::Coil || s.reg.type == Model::RegisterType::DiscreteInput) {
            if (!state.rawCoils.isEmpty()) s.raw = state.rawCoils.first() ? 1 : 0;
        } else if (!state.rawRegisters.isEmpty()) {
            s.raw = static_cast<int>(state.rawRegisters.first());
        }
    }
    return s;
}

static bool isBoolRegister(const Model::RegisterConfig &reg)
{
    return reg.type == Model::RegisterType::Coil || reg.type == Model::RegisterType::DiscreteInput;
}

// "r" or "rw" for a register tag: the tag's own access, narrowed to "r" when
// the register cannot be written.
static QString registerTagAccess(const Model::HmiTag &tag, const Model::RegisterConfig &reg)
{
    if (!isWritableRegister(reg))
        return QStringLiteral("r");
    return tag.access.isEmpty() ? QStringLiteral("rw") : tag.access;
}

static Hmi::Quality toHmiQuality(Model::DataQuality q)
{
    switch (q) {
    case Model::DataQuality::Good:   return Hmi::Quality::Good;
    case Model::DataQuality::Normal: return Hmi::Quality::Normal;
    default:                         return Hmi::Quality::Bad;
    }
}

//-----------------------------------------------------------//
// Evaluator lookup over the stored tags and live register values.
// overrides (eval API inputs) replace a tag's live value.
//-----------------------------------------------------------//
struct HmiEvalContext {
    QHash<QString, Model::HmiTag>       tags;
    QHash<QString, RegisterTagState>    registerStates;   // filled lazily
    QHash<QString, Hmi::TagInput>       overrides;
};

static Hmi::TagLookup makeHmiLookup(HmiEvalContext &ctx,
                                    const Store::DeviceList &devices,
                                    const Store::RegisterTable &table,
                                    const QDateTime &now)
{
    return [&ctx, &devices, &table, now](const QString &id) -> Hmi::TagInput {
        Hmi::TagInput in;
        auto it = ctx.tags.constFind(id);
        if (it == ctx.tags.constEnd())
            return in;   // Missing

        const Model::HmiTag &t = it.value();
        if (isParamTag(t)) {
            in.kind = Hmi::TagInput::Kind::Param;
            Hmi::valueTypeFromString(t.valueType, in.valueType);
            auto ov = ctx.overrides.constFind(id);
            if (ov != ctx.overrides.constEnd()) {
                in.fixedSample = ov->fixedSample;
            } else {
                const QJsonValue v = Hmi::paramFromText(t.paramValue);
                in.fixedSample = v.isUndefined()
                                 ? Hmi::Sample{ QJsonValue(QJsonValue::Null), Hmi::Quality::Bad }
                                 : Hmi::Sample{ v, Hmi::Quality::Good };
            }
            return in;
        }
        if (isExprTag(t)) {
            in.kind = Hmi::TagInput::Kind::Expr;
            Hmi::valueTypeFromString(t.valueType, in.valueType);
            in.decimals = in.valueType == Hmi::ValueType::Number ? t.decimals : -1;
            in.expr = exprFromText(t.expr);
            auto ov = ctx.overrides.constFind(id);
            if (ov != ctx.overrides.constEnd()) {
                in.fixed       = true;
                in.fixedSample = ov->fixedSample;
            }
            return in;
        }

        if (!ctx.registerStates.contains(id))
            ctx.registerStates.insert(id, registerTagState(t, devices, table, now));
        const RegisterTagState &s = ctx.registerStates[id];
        if (!s.regFound)
            return in;   // register gone: same as a missing tag

        in.kind     = Hmi::TagInput::Kind::Register;
        in.isBool   = isBoolRegister(s.reg);
        in.isSigned = s.reg.isSigned;
        in.scale    = t.hasScale ? t.scale : s.reg.scale;
        in.raw      = s.raw;
        in.rawQ     = toHmiQuality(s.q);

        auto ov = ctx.overrides.constFind(id);
        if (ov != ctx.overrides.constEnd()) {
            in.raw  = ov->raw;
            in.rawQ = ov->rawQ;
        }
        return in;
    };
}

// ---------------------------------------------------------------------------
// GET /api/hmi/tags
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetHmiTags(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    QString dbErr;
    const QList<Model::HmiTag> tags = m_db->loadHmiTags(dbErr);
    if (!dbErr.isEmpty()) {
        QJsonObject e; e[QLatin1String("error")] = dbErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }
    const QSet<QString> ids = hmiTagIdSet(tags);
    QJsonArray arr;
    for (const Model::HmiTag &t : tags)
        arr.append(hmiTagToJson(t, *m_deviceList, ids));
    QJsonObject resp;
    resp[QLatin1String("tags")] = arr;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// POST /api/hmi/tags
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handlePostHmiTag(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();
    const QString id = body.value(QLatin1String("id")).toString().trimmed();

    static const QRegularExpression kIdPattern(QStringLiteral("^[A-Za-z0-9_-]{1,64}$"));
    if (!kIdPattern.match(id).hasMatch()) {
        QJsonObject e; e[QLatin1String("error")] =
            QStringLiteral("'id' must be 1–64 characters: letters, digits, _ or -");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }

    Model::HmiTag tag;
    tag.id = id;
    HmiTagBodyError bodyErr;
    if (!parseHmiTagBody(body, QStringLiteral("register"), tag, bodyErr))
        return hmiTagBodyError(bodyErr);

    if (isRegisterTag(tag)) {
        bool regFound = false;
        m_deviceList->findByRegisterId(tag.registerId, regFound);
        if (!regFound) {
            QJsonObject e; e[QLatin1String("error")] =
                QStringLiteral("Register not found: id=%1").arg(tag.registerId);
            return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
        }
    }

    QString dbErr;
    const QList<Model::HmiTag> all = m_db->loadHmiTags(dbErr);
    if (!dbErr.isEmpty()) {
        QJsonObject e; e[QLatin1String("error")] = dbErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }
    if (all.size() >= Hmi::kMaxTags) {
        QJsonObject e;
        e[QLatin1String("error")]   = QStringLiteral("too many HMI tags (max %1)").arg(Hmi::kMaxTags);
        e[QLatin1String("maxTags")] = Hmi::kMaxTags;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::UnprocessableEntity);
    }
    if (isExprTag(tag) && !checkExprTagAgainst(tag, all, bodyErr))
        return hmiTagBodyError(bodyErr);
    if (isParamTag(tag))
        tag.paramValue = tag.paramInit;

    if (!m_db->insertHmiTag(tag, dbErr)) {
        QJsonObject e; e[QLatin1String("error")] = dbErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::Conflict);
    }

    bool found = false;
    const Model::HmiTag created = m_db->loadHmiTag(id, found, dbErr);
    QSet<QString> ids = hmiTagIdSet(all);
    ids.insert(id);
    return QHttpServerResponse(hmiTagToJson(created, *m_deviceList, ids),
                               QHttpServerResponse::StatusCode::Created);
}

// ---------------------------------------------------------------------------
// GET /api/hmi/tags/{id}
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetHmiTag(const QHttpServerRequest &request, const QString &id)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    QString dbErr;
    bool found = false;
    const Model::HmiTag tag = m_db->loadHmiTag(id, found, dbErr);
    if (!found) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("HMI tag not found: %1").arg(id);
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::NotFound);
    }
    const QSet<QString> ids = hmiTagIdSet(m_db->loadHmiTags(dbErr));
    return QHttpServerResponse(hmiTagToJson(tag, *m_deviceList, ids));
}

// ---------------------------------------------------------------------------
// PUT /api/hmi/tags/{id}
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handlePutHmiTag(const QHttpServerRequest &request, const QString &id)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    QString dbErr;
    bool found = false;
    const Model::HmiTag existing = m_db->loadHmiTag(id, found, dbErr);
    if (!found) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("HMI tag not found: %1").arg(id);
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::NotFound);
    }

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    Model::HmiTag tag;
    tag.id = id;
    HmiTagBodyError bodyErr;
    if (!parseHmiTagBody(doc.object(), existing.kind, tag, bodyErr))
        return hmiTagBodyError(bodyErr);

    if (tag.kind != existing.kind) {
        QJsonObject e; e[QLatin1String("error")] =
            QStringLiteral("'kind' cannot be changed (%1 → %2); create a new tag instead")
                .arg(existing.kind, tag.kind);
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }

    if (isRegisterTag(tag)) {
        bool regFound = false;
        m_deviceList->findByRegisterId(tag.registerId, regFound);
        if (!regFound) {
            QJsonObject e; e[QLatin1String("error")] =
                QStringLiteral("Register not found: id=%1").arg(tag.registerId);
            return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
        }
    }

    const QList<Model::HmiTag> all = m_db->loadHmiTags(dbErr);
    if (!dbErr.isEmpty()) {
        QJsonObject e; e[QLatin1String("error")] = dbErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }
    if (isExprTag(tag) && !checkExprTagAgainst(tag, all, bodyErr))
        return hmiTagBodyError(bodyErr);

    //-----------------------------------------------------------//
    // Setting tag: the current value is state, kept across a definition
    // change unless the type changed (back to the initial), the range
    // narrowed (moved to the nearer end) or the digits changed (rounded).
    //-----------------------------------------------------------//
    QString paramLog;
    if (isParamTag(tag)) {
        const QJsonValue oldValue = Hmi::paramFromText(existing.paramValue);
        Hmi::ParamCarry how = Hmi::ParamCarry::Kept;
        const QJsonValue newValue = Hmi::carryParamValue(paramDefOf(tag),
                                                         existing.valueType == tag.valueType,
                                                         oldValue, how);
        tag.paramValue = Hmi::paramToText(newValue);
        if (how != Hmi::ParamCarry::Kept) {
            const char *why = how == Hmi::ParamCarry::TypeChanged ? "type changed"
                            : how == Hmi::ParamCarry::Clamped     ? "range changed"
                            : how == Hmi::ParamCarry::Rounded     ? "decimals changed"
                                                                  : "reset to initial";
            paramLog = QStringLiteral("HMI param %1: %2 → %3 (%4, %5)")
                           .arg(id, Hmi::paramLogText(oldValue), Hmi::paramLogText(newValue),
                                QLatin1String(why), sessionUsername(request));
        }
    }

    if (!m_db->updateHmiTag(tag, dbErr)) {
        QJsonObject e; e[QLatin1String("error")] = dbErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }
    if (!paramLog.isEmpty())
        Util::Logger::info(paramLog);

    bool ok = false;
    const Model::HmiTag updated = m_db->loadHmiTag(id, ok, dbErr);
    return QHttpServerResponse(hmiTagToJson(updated, *m_deviceList, hmiTagIdSet(all)));
}

// ---------------------------------------------------------------------------
// DELETE /api/hmi/tags/{id}
// A tag a computed tag refers to is not deleted (409 + referencedBy).
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleDeleteHmiTag(const QHttpServerRequest &request, const QString &id)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    QString dbErr;
    const QList<Model::HmiTag> all = m_db->loadHmiTags(dbErr);
    if (!dbErr.isEmpty()) {
        QJsonObject e; e[QLatin1String("error")] = dbErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }
    QStringList referencedBy;
    for (const Model::HmiTag &t : all)
        if (t.id != id && isExprTag(t) && exprRefsOf(exprFromText(t.expr)).contains(id))
            referencedBy.append(t.id);
    if (!referencedBy.isEmpty()) {
        QJsonObject e;
        e[QLatin1String("error")] = QStringLiteral("HMI tag '%1' is used by computed tag(s): %2")
                                        .arg(id, referencedBy.join(QStringLiteral(", ")));
        e[QLatin1String("referencedBy")] = QJsonArray::fromStringList(referencedBy);
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::Conflict);
    }

    if (!m_db->deleteHmiTag(id, dbErr)) {
        QJsonObject e; e[QLatin1String("error")] = dbErr;
        const auto code = dbErr.contains(QLatin1String("not found"))
                          ? QHttpServerResponse::StatusCode::NotFound
                          : QHttpServerResponse::StatusCode::InternalServerError;
        return QHttpServerResponse(e, code);
    }
    QJsonObject resp; resp[QLatin1String("ok")] = true;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// GET /api/hmi/values?tags=A,B,C
//
// Register tags give the raw word; computed tags are evaluated here, at
// request time, from the requested tags' dependencies only.
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetHmiValues(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const QUrlQuery query(request.url().query());
    const QString tagParam = queryValue(query, QStringLiteral("tags"));
    const QStringList requested = tagParam.isEmpty()
                                  ? QStringList()
                                  : tagParam.split(QLatin1Char(','), Qt::SkipEmptyParts);

    QString dbErr;
    const QList<Model::HmiTag> allTags = m_db->loadHmiTags(dbErr);

    const QDateTime now = QDateTime::currentDateTimeUtc();

    HmiEvalContext ctx;
    for (const Model::HmiTag &t : allTags)
        ctx.tags.insert(t.id, t);
    Hmi::Evaluator evaluator(makeHmiLookup(ctx, *m_deviceList, *m_registerTable, now));

    QJsonObject values;
    for (const Model::HmiTag &t : allTags) {
        if (!requested.isEmpty() && !requested.contains(t.id))
            continue;

        if (isExprTag(t) || isParamTag(t)) {
            const Hmi::Sample s = evaluator.evalTag(t.id);
            QJsonObject val;
            val[QLatin1String("value")]  = s.value;
            val[QLatin1String("q")]      = Hmi::qualityToString(s.q);
            val[QLatin1String("unit")]   = t.unit;
            val[QLatin1String("access")] = isParamTag(t) ? QStringLiteral("rw") : QStringLiteral("r");
            values[t.id] = val;
            continue;
        }

        if (!ctx.registerStates.contains(t.id))
            ctx.registerStates.insert(t.id, registerTagState(t, *m_deviceList, *m_registerTable, now));
        const RegisterTagState &s = ctx.registerStates[t.id];
        if (!s.regFound) continue;

        QJsonObject val;
        val[QLatin1String("raw")]      = s.raw;
        val[QLatin1String("q")]        = DataCollection::Model::dataQualityToString(s.q);
        val[QLatin1String("unit")]     = t.unit.isEmpty()   ? s.reg.unit   : t.unit;
        val[QLatin1String("access")]   = registerTagAccess(t, s.reg);

        values[t.id] = val;
    }

    QJsonObject resp;
    resp[QLatin1String("ts")]     = now.toString(Qt::ISODate);
    resp[QLatin1String("values")] = values;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// POST /api/hmi/eval
//
// Evaluates an expression without saving or writing anything. inputs
// replace tags' live values: register tags as raw (+ q), computed tags
// as value (+ q); q defaults to good.
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handlePostHmiEval(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    auto badRequest = [](const QString &msg) {
        QJsonObject e; e[QLatin1String("error")] = msg;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    };

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return badRequest(QStringLiteral("Invalid JSON body"));
    const QJsonObject body = doc.object();

    Hmi::ValueType vt;
    if (!Hmi::valueTypeFromString(body.value(QLatin1String("valueType")).toString(), vt))
        return badRequest(QStringLiteral("'valueType' must be \"bool\", \"number\" or \"string\""));
    if (!body.contains(QLatin1String("expr")))
        return badRequest(QStringLiteral("'expr' is required"));

    int decimals = -1;   // number results only; ignored otherwise
    if (vt == Hmi::ValueType::Number &&
        !Hmi::decimalsFromJson(body.value(QLatin1String("decimals")), decimals)) {
        QJsonObject e;
        e[QLatin1String("error")] = QStringLiteral("'decimals' must be an integer 0–%1 or null").arg(Hmi::kDecimalsMax);
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::UnprocessableEntity);
    }

    const QJsonValue expr = body.value(QLatin1String("expr"));
    {
        Hmi::ExprInfo info;
        HmiTagBodyError e;
        QString path;
        if (!Hmi::validateExpr(expr, info, e.message, path)) {
            e.path   = path;
            e.status = QHttpServerResponse::StatusCode::UnprocessableEntity;
            return hmiTagBodyError(e);
        }
    }

    QString dbErr;
    const QList<Model::HmiTag> allTags = m_db->loadHmiTags(dbErr);
    if (!dbErr.isEmpty()) {
        QJsonObject e; e[QLatin1String("error")] = dbErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }

    HmiEvalContext ctx;
    for (const Model::HmiTag &t : allTags)
        ctx.tags.insert(t.id, t);

    const QJsonValue inputsVal = body.value(QLatin1String("inputs"));
    if (!inputsVal.isUndefined() && !inputsVal.isNull() && !inputsVal.isObject())
        return badRequest(QStringLiteral("'inputs' must be an object"));
    const QJsonObject inputs = inputsVal.toObject();
    for (auto it = inputs.begin(); it != inputs.end(); ++it) {
        const auto tagIt = ctx.tags.constFind(it.key());
        if (tagIt == ctx.tags.constEnd())
            continue;   // not a tag here: ignored, the expression sees it as missing
        if (!it.value().isObject())
            return badRequest(QStringLiteral("inputs.%1 must be an object").arg(it.key()));
        const QJsonObject in = it.value().toObject();

        Hmi::Quality q = Hmi::Quality::Good;
        if (in.contains(QLatin1String("q")) &&
            !Hmi::qualityFromString(in.value(QLatin1String("q")).toString(), q))
            return badRequest(QStringLiteral("inputs.%1.q must be good, normal, bad or disabled").arg(it.key()));

        Hmi::TagInput ov;
        if (!isRegisterTag(tagIt.value())) {
            if (!in.contains(QLatin1String("value")))
                return badRequest(QStringLiteral("inputs.%1: a computed or setting tag takes 'value'").arg(it.key()));
            const QJsonValue v = in.value(QLatin1String("value"));
            if (v.isArray() || v.isObject())
                return badRequest(QStringLiteral("inputs.%1.value must be a number, string, true/false or null").arg(it.key()));
            ov.fixedSample = Hmi::Sample{ v, v.isNull() ? Hmi::Quality::Bad : q };
        } else {
            if (!in.contains(QLatin1String("raw")))
                return badRequest(QStringLiteral("inputs.%1: a register tag takes 'raw'").arg(it.key()));
            const QJsonValue raw = in.value(QLatin1String("raw"));
            const double d = raw.toDouble(-1.0);
            if (!raw.isNull() && (!raw.isDouble() || d != std::floor(d) || d < 0 || d > 65535))
                return badRequest(QStringLiteral("inputs.%1.raw must be an integer 0–65535 or null").arg(it.key()));
            ov.raw  = raw.isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(static_cast<int>(d));
            ov.rawQ = q;
        }
        ctx.overrides.insert(it.key(), ov);
    }

    const QDateTime now = QDateTime::currentDateTimeUtc();
    Hmi::Evaluator evaluator(makeHmiLookup(ctx, *m_deviceList, *m_registerTable, now));
    const Hmi::Sample result = evaluator.evalExpr(expr, vt, decimals);

    QJsonObject used;
    QStringList missing;
    const auto &usedMap = evaluator.used();
    for (auto it = usedMap.cbegin(); it != usedMap.cend(); ++it) {
        QJsonObject u;
        if (it->kind == Hmi::TagInput::Kind::Missing)
            missing.append(it.key());
        if (it->kind == Hmi::TagInput::Kind::Register)
            u[QLatin1String("raw")] = it->raw;
        u[QLatin1String("value")] = it->sample.value;
        u[QLatin1String("q")]     = Hmi::qualityToString(it->sample.q);
        used[it.key()] = u;
    }

    QJsonObject resp;
    resp[QLatin1String("value")]       = result.value;
    resp[QLatin1String("q")]           = Hmi::qualityToString(result.q);
    resp[QLatin1String("inputs")]      = used;
    resp[QLatin1String("missingRefs")] = QJsonArray::fromStringList(missing);
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// POST /api/hmi/write
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handlePostHmiWrite(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject()) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Invalid JSON body");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }
    const QJsonObject body = doc.object();

    // Register tags take "raw" (the frontend scales; the server writes the
    // raw word as is). Setting tags take "value".
    if (!body.contains(QLatin1String("tag"))) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Missing required field: tag");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }
    const bool hasRaw   = body.contains(QLatin1String("raw"));
    const bool hasValue = body.contains(QLatin1String("value"));

    const QString tagId = body.value(QLatin1String("tag")).toString().trimmed();
    QString dbErr;
    bool found = false;
    const Model::HmiTag tag = m_db->loadHmiTag(tagId, found, dbErr);
    if (!found) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("HMI tag not found: %1").arg(tagId);
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::NotFound);
    }

    if (isExprTag(tag)) {
        QJsonObject e; e[QLatin1String("error")] =
            QStringLiteral("HMI tag '%1' is a computed tag and cannot be written").arg(tagId);
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::MethodNotAllowed);
    }

    //-----------------------------------------------------------//
    // Setting tag: type check, round to decimals, range check, store.
    // Not a device write: the next values / evaluation sees it.
    //-----------------------------------------------------------//
    if (isParamTag(tag)) {
        if (hasRaw || !hasValue) {
            QJsonObject e; e[QLatin1String("error")] =
                QStringLiteral("HMI tag '%1' is a setting tag: send 'value', not 'raw'").arg(tagId);
            return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
        }
        const Hmi::ParamDef def = paramDefOf(tag);
        QJsonValue value;
        QString    err;
        bool       outOfRange = false;
        if (!Hmi::acceptParamValue(def, body.value(QLatin1String("value")), QStringLiteral("value"),
                                   value, err, outOfRange)) {
            QJsonObject e;
            e[QLatin1String("error")] = outOfRange
                ? QStringLiteral("value %1 is outside the allowed range of HMI tag '%2'")
                      .arg(Hmi::toText(value), tagId)
                : err;
            if (outOfRange) {
                e[QLatin1String("min")]   = def.hasMin ? QJsonValue(def.min) : QJsonValue();
                e[QLatin1String("max")]   = def.hasMax ? QJsonValue(def.max) : QJsonValue();
                e[QLatin1String("value")] = value;
            }
            return QHttpServerResponse(e, QHttpServerResponse::StatusCode::UnprocessableEntity);
        }

        const QJsonValue oldValue = Hmi::paramFromText(tag.paramValue);
        if (!m_db->setHmiParamValue(tagId, Hmi::paramToText(value), dbErr)) {
            QJsonObject e; e[QLatin1String("error")] = dbErr;
            return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
        }
        Util::Logger::info(QStringLiteral("HMI param %1: %2 → %3 (%4)")
                               .arg(tagId, Hmi::paramLogText(oldValue), Hmi::paramLogText(value),
                                    sessionUsername(request)));

        QJsonObject resp;
        resp[QLatin1String("ok")]    = true;
        resp[QLatin1String("tag")]   = tagId;
        resp[QLatin1String("value")] = value;
        return QHttpServerResponse(resp);
    }

    if (hasValue || !hasRaw) {
        QJsonObject e; e[QLatin1String("error")] =
            QStringLiteral("HMI tag '%1' is a register tag: send 'raw', not 'value'").arg(tagId);
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }

    bool regFound = false;
    const Model::RegisterConfig reg = m_deviceList->findByRegisterId(tag.registerId, regFound);
    if (!regFound) {
        QJsonObject e; e[QLatin1String("error")] =
            QStringLiteral("Source register not found: id=%1").arg(tag.registerId);
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::UnprocessableEntity);
    }

    // access check
    if (registerTagAccess(tag, reg) == QLatin1String("r")) {
        QJsonObject e; e[QLatin1String("error")] =
            QStringLiteral("HMI tag '%1' is read-only").arg(tagId);
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::MethodNotAllowed);
    }

    if (!m_deviceList->isEnabled(reg.deviceId)) {
        QJsonObject e;
        e[QLatin1String("error")]    = QStringLiteral("device disabled");
        e[QLatin1String("deviceId")] = reg.deviceId;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::Conflict);
    }

    if (reg.length != 1) {
        QJsonObject e; e[QLatin1String("error")] =
            QStringLiteral("HMI write supports single-word registers only (register length %1)").arg(reg.length);
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::UnprocessableEntity);
    }

    const QJsonValue rawVal = body.value(QLatin1String("raw"));
    const double d = rawVal.toDouble(-1.0);
    const bool isCoil = (reg.type == Model::RegisterType::Coil);
    const int  maxRaw = isCoil ? 1 : 65535;
    if (!rawVal.isDouble() || d != std::floor(d) || d < 0 || d > maxRaw) {
        QJsonObject e; e[QLatin1String("error")] = isCoil
            ? QStringLiteral("'raw' must be 0 or 1 for a coil")
            : QStringLiteral("'raw' must be an integer from 0 to 65535");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }
    const quint16 word = static_cast<quint16>(d);

    //-----------------------------------------------------------//
    // Range check on the display value: the tag's min/max, or the
    // register's converted to the tag scale when the tag has none.
    // Same rule as the frontend input dialog (WHMI.raw.limits).
    //-----------------------------------------------------------//
    if (!isBoolRegister(reg)) {
        const double tagScale = tag.hasScale ? tag.scale : reg.scale;
        const double value = Hmi::toDisplay(QJsonValue(static_cast<int>(word)), false,
                                            reg.isSigned, tagScale).toDouble();
        double lo = 0.0, hi = 0.0;
        const bool hasLo = tag.hasMin ? (lo = tag.minValue, true)
                                      : Hmi::inheritLimit(reg.minValue, reg.scale, tagScale, lo);
        const bool hasHi = tag.hasMax ? (hi = tag.maxValue, true)
                                      : Hmi::inheritLimit(reg.maxValue, reg.scale, tagScale, hi);
        if ((hasLo && value < lo) || (hasHi && value > hi)) {
            QJsonObject e;
            e[QLatin1String("error")] = QStringLiteral("value %1 is outside the allowed range of HMI tag '%2'")
                                            .arg(Hmi::toText(value), tagId);
            e[QLatin1String("min")]   = hasLo ? QJsonValue(lo) : QJsonValue();
            e[QLatin1String("max")]   = hasHi ? QJsonValue(hi) : QJsonValue();
            e[QLatin1String("value")] = value;
            return QHttpServerResponse(e, QHttpServerResponse::StatusCode::UnprocessableEntity);
        }
    }

    Model::WriteRequest req;
    req.config = reg;
    if (isCoil)
        req.coilValues.append(word != 0);
    req.rawValues.append(word);

    if (!m_deviceList->enqueueWrite(reg.deviceId, std::move(req))) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("polling stopped");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::Conflict);
    }

    QJsonObject resp;
    resp[QLatin1String("ok")]  = true;
    resp[QLatin1String("tag")] = tagId;
    return QHttpServerResponse(resp, QHttpServerResponse::StatusCode::Accepted);
}

// ---------------------------------------------------------------------------
// GET /api/system/language  (no auth required)
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetSystemLanguage(const QHttpServerRequest &request)
{
    Q_UNUSED(request)
    const AppConfig config = loadConfig(QStringLiteral(SR_CONFIG_FILE));
    QJsonObject resp;
    resp[QLatin1String("language")] = config.system.language;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// PUT /api/system/language  (ManagerOrAbove)
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handlePutSystemLanguage(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject() || !doc.object().contains(QLatin1String("language"))) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Missing 'language' field");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }

    const QString lang = doc.object().value(QLatin1String("language")).toString().trimmed();
    static const QStringList kAllowed = {
        QStringLiteral("ko"), QStringLiteral("en"),
        QStringLiteral("ja"), QStringLiteral("zh")
    };
    if (!kAllowed.contains(lang)) {
        QJsonObject e; e[QLatin1String("error")] =
            QStringLiteral("Invalid language. Allowed: ko, en, ja, zh");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }

    AppConfig config = loadConfig(QStringLiteral(SR_CONFIG_FILE));
    config.system.language = lang;
    QString saveErr;
    if (!saveConfig(QStringLiteral(SR_CONFIG_FILE), config, saveErr)) {
        QJsonObject e; e[QLatin1String("error")] = saveErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }

    QJsonObject resp;
    resp[QLatin1String("ok")]       = true;
    resp[QLatin1String("language")] = lang;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// HMI Project / Screens
// ---------------------------------------------------------------------------
static constexpr int kHmiContentMaxBytes = 256 * 1024;
static constexpr int kHmiTitleMaxLen     = 64;

static bool hmiIdValid(const QString &id)
{
    static const QRegularExpression kPattern(QStringLiteral("^[A-Za-z0-9_-]{1,64}$"));
    return kPattern.match(id).hasMatch();
}

//-----------------------------------------------------------//
// Validates screen content and returns it as compact JSON.
// Qt's JSON writer round-trips doubles exactly and preserves array order
// (widget draw order); object key order is not preserved and is not relied on.
//-----------------------------------------------------------//
static bool validateHmiContent(const QJsonValue &value,
                               QString &compact,
                               bool &tooLarge,
                               QString &error)
{
    tooLarge = false;

    if (!value.isObject()) {
        error = QStringLiteral("'content' must be a JSON object");
        return false;
    }

    const QJsonObject obj = value.toObject();
    if (obj.value(QLatin1String("format")).toString() != QLatin1String("whmi.screen")) {
        error = QStringLiteral("'content.format' must be \"whmi.screen\"");
        return false;
    }

    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    if (bytes.size() > kHmiContentMaxBytes) {
        tooLarge = true;
        error    = QStringLiteral("'content' is %1 bytes, limit is %2")
                       .arg(bytes.size()).arg(kHmiContentMaxBytes);
        return false;
    }

    compact = QString::fromUtf8(bytes);
    return true;
}

static QJsonValue hmiStartScreenValue(const QString &startScreen)
{
    return startScreen.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(startScreen);
}

static QHttpServerResponse hmiError(const QString &message,
                                    QHttpServerResponse::StatusCode code)
{
    QJsonObject e;
    e[QLatin1String("error")] = message;
    return QHttpServerResponse(e, code);
}

// ---------------------------------------------------------------------------
// GET /api/hmi/project
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetHmiProject(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    Model::HmiProject project;
    QList<Model::HmiScreen> screens;
    QString dbErr;

    if (!m_db->loadHmiProject(project, screens, dbErr))
        return hmiError(dbErr, QHttpServerResponse::StatusCode::InternalServerError);

    QJsonArray arr;
    for (const Model::HmiScreen &s : screens) {
        QJsonObject obj;
        obj[QLatin1String("id")]        = s.id;
        obj[QLatin1String("title")]     = s.title;
        obj[QLatin1String("revision")]  = s.revision;
        obj[QLatin1String("updatedAt")] = s.updatedAt;
        obj[QLatin1String("updatedBy")] = s.updatedBy;
        arr.append(obj);
    }

    QJsonObject resp;
    resp[QLatin1String("name")]        = project.name;
    resp[QLatin1String("startScreen")] = hmiStartScreenValue(project.startScreen);
    resp[QLatin1String("screens")]     = arr;
    resp[QLatin1String("revision")]    = project.revision;
    resp[QLatin1String("pollMs")]      = project.pollMs;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// PUT /api/hmi/project
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handlePutHmiProject(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();

    if (!body.value(QLatin1String("revision")).isDouble())
        return hmiError(QStringLiteral("'revision' is required"),
                        QHttpServerResponse::StatusCode::BadRequest);

    Model::HmiProjectUpdate update;
    update.revision = body.value(QLatin1String("revision")).toInt();

    if (body.contains(QLatin1String("name"))) {
        update.hasName = true;
        update.name    = body.value(QLatin1String("name")).toString();
    }

    if (body.contains(QLatin1String("startScreen"))) {
        const QJsonValue v = body.value(QLatin1String("startScreen"));
        update.hasStartScreen = true;
        update.startScreen    = v.isNull() ? QString() : v.toString();
    }

    if (body.contains(QLatin1String("pollMs"))) {
        const QJsonValue v = body.value(QLatin1String("pollMs"));
        const double d = v.toDouble(-1.0);
        if (!v.isDouble() || d != std::floor(d) ||
            d < Model::kHmiPollMsMin || d > Model::kHmiPollMsMax)
            return hmiError(QStringLiteral("'pollMs' must be an integer %1–%2")
                                .arg(Model::kHmiPollMsMin).arg(Model::kHmiPollMsMax),
                            QHttpServerResponse::StatusCode::BadRequest);

        update.hasPollMs = true;
        update.pollMs    = static_cast<int>(d);
    }

    if (body.contains(QLatin1String("order"))) {
        const QJsonValue v = body.value(QLatin1String("order"));
        if (!v.isArray())
            return hmiError(QStringLiteral("'order' must be an array of screen ids"),
                            QHttpServerResponse::StatusCode::BadRequest);

        update.hasOrder = true;
        for (const QJsonValue &item : v.toArray())
            update.order.append(item.toString());
    }

    Model::HmiProject result;
    QString dbErr;
    const Model::HmiOpResult op = m_db->updateHmiProject(update, result, dbErr);

    switch (op) {
    case Model::HmiOpResult::Ok:
        break;

    case Model::HmiOpResult::RevisionMismatch: {
        QJsonObject e;
        e[QLatin1String("error")]    = QStringLiteral("revision mismatch");
        e[QLatin1String("revision")] = result.revision;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::Conflict);
    }
    case Model::HmiOpResult::InvalidStartScreen:
        return hmiError(QStringLiteral("'startScreen' must reference an existing screen "
                                       "(null is only allowed while no screen exists)"),
                        QHttpServerResponse::StatusCode::BadRequest);

    case Model::HmiOpResult::InvalidOrder:
        return hmiError(QStringLiteral("'order' must list every screen id exactly once"),
                        QHttpServerResponse::StatusCode::BadRequest);

    default:
        return hmiError(dbErr, QHttpServerResponse::StatusCode::InternalServerError);
    }

    QJsonObject resp;
    resp[QLatin1String("ok")]       = true;
    resp[QLatin1String("revision")] = result.revision;
    resp[QLatin1String("pollMs")]   = result.pollMs;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// GET /api/hmi/screens/{id}
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetHmiScreen(const QHttpServerRequest &request,
                                                  const QString &id)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    QString dbErr;
    bool found = false;
    const Model::HmiScreen screen = m_db->loadHmiScreen(id, found, dbErr);

    if (!dbErr.isEmpty())
        return hmiError(dbErr, QHttpServerResponse::StatusCode::InternalServerError);
    if (!found)
        return hmiError(QStringLiteral("Screen not found: %1").arg(id),
                        QHttpServerResponse::StatusCode::NotFound);

    QJsonObject resp;
    resp[QLatin1String("id")]        = screen.id;
    resp[QLatin1String("title")]     = screen.title;
    resp[QLatin1String("revision")]  = screen.revision;
    resp[QLatin1String("updatedAt")] = screen.updatedAt;
    resp[QLatin1String("updatedBy")] = screen.updatedBy;
    resp[QLatin1String("content")]   =
        QJsonDocument::fromJson(screen.content.toUtf8()).object();
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// POST /api/hmi/screens
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handlePostHmiScreen(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();
    const QString id       = body.value(QLatin1String("id")).toString().trimmed();

    if (!hmiIdValid(id))
        return hmiError(QStringLiteral("'id' must be 1–64 characters: letters, digits, _ or -"),
                        QHttpServerResponse::StatusCode::BadRequest);

    const QString title = body.value(QLatin1String("title")).toString();
    if (title.size() > kHmiTitleMaxLen)
        return hmiError(QStringLiteral("'title' must be at most %1 characters").arg(kHmiTitleMaxLen),
                        QHttpServerResponse::StatusCode::BadRequest);

    QString content;
    bool    tooLarge = false;
    QString contentErr;
    if (!validateHmiContent(body.value(QLatin1String("content")), content, tooLarge, contentErr))
        return hmiError(contentErr, tooLarge
                                        ? QHttpServerResponse::StatusCode::PayloadTooLarge
                                        : QHttpServerResponse::StatusCode::BadRequest);

    Model::HmiScreen screen;
    screen.id        = id;
    screen.title     = title;
    screen.content   = content;
    screen.updatedBy = sessionUsername(request);

    Model::HmiProject project;
    QString dbErr;
    const Model::HmiOpResult op = m_db->insertHmiScreen(screen, Hmi::kMaxScreens, project, dbErr);

    switch (op) {
    case Model::HmiOpResult::Ok:
        break;

    case Model::HmiOpResult::DuplicateId:
        return hmiError(QStringLiteral("Screen already exists: %1").arg(id),
                        QHttpServerResponse::StatusCode::Conflict);

    case Model::HmiOpResult::TooManyScreens: {
        QJsonObject e;
        e[QLatin1String("error")]      = QStringLiteral("too many screens");
        e[QLatin1String("maxScreens")] = Hmi::kMaxScreens;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::Conflict);
    }
    default:
        return hmiError(dbErr, QHttpServerResponse::StatusCode::InternalServerError);
    }

    QJsonObject resp;
    resp[QLatin1String("ok")]              = true;
    resp[QLatin1String("id")]              = id;
    resp[QLatin1String("revision")]        = 1;
    resp[QLatin1String("projectRevision")] = project.revision;
    resp[QLatin1String("startScreen")]     = hmiStartScreenValue(project.startScreen);
    return QHttpServerResponse(resp, QHttpServerResponse::StatusCode::Created);
}

// ---------------------------------------------------------------------------
// PUT /api/hmi/screens/{id}
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handlePutHmiScreen(const QHttpServerRequest &request,
                                                  const QString &id)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();

    if (!body.value(QLatin1String("revision")).isDouble())
        return hmiError(QStringLiteral("'revision' is required"),
                        QHttpServerResponse::StatusCode::BadRequest);

    QString title;
    const bool hasTitle = body.contains(QLatin1String("title"));
    if (hasTitle) {
        title = body.value(QLatin1String("title")).toString();
        if (title.size() > kHmiTitleMaxLen)
            return hmiError(QStringLiteral("'title' must be at most %1 characters").arg(kHmiTitleMaxLen),
                            QHttpServerResponse::StatusCode::BadRequest);
    }

    QString content;
    bool    tooLarge = false;
    QString contentErr;
    if (!validateHmiContent(body.value(QLatin1String("content")), content, tooLarge, contentErr))
        return hmiError(contentErr, tooLarge
                                        ? QHttpServerResponse::StatusCode::PayloadTooLarge
                                        : QHttpServerResponse::StatusCode::BadRequest);

    Model::HmiScreen current;
    QString dbErr;
    const Model::HmiOpResult op = m_db->updateHmiScreen(
        id,
        hasTitle ? &title : nullptr,
        content,
        sessionUsername(request),
        body.value(QLatin1String("revision")).toInt(),
        current,
        dbErr);

    switch (op) {
    case Model::HmiOpResult::Ok:
        break;

    case Model::HmiOpResult::NotFound:
        return hmiError(QStringLiteral("Screen not found: %1").arg(id),
                        QHttpServerResponse::StatusCode::NotFound);

    case Model::HmiOpResult::RevisionMismatch: {
        QJsonObject e;
        e[QLatin1String("error")]     = QStringLiteral("revision mismatch");
        e[QLatin1String("revision")]  = current.revision;
        e[QLatin1String("updatedAt")] = current.updatedAt;
        e[QLatin1String("updatedBy")] = current.updatedBy;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::Conflict);
    }
    default:
        return hmiError(dbErr, QHttpServerResponse::StatusCode::InternalServerError);
    }

    QJsonObject resp;
    resp[QLatin1String("ok")]        = true;
    resp[QLatin1String("revision")]  = current.revision;
    resp[QLatin1String("updatedAt")] = current.updatedAt;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// DELETE /api/hmi/screens/{id}
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleDeleteHmiScreen(const QHttpServerRequest &request,
                                                     const QString &id)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    Model::HmiProject project;
    QString dbErr;
    const Model::HmiOpResult op = m_db->deleteHmiScreen(id, project, dbErr);

    switch (op) {
    case Model::HmiOpResult::Ok:
        break;

    case Model::HmiOpResult::NotFound:
        return hmiError(QStringLiteral("Screen not found: %1").arg(id),
                        QHttpServerResponse::StatusCode::NotFound);

    case Model::HmiOpResult::StartScreenProtected:
        return hmiError(QStringLiteral("start screen"),
                        QHttpServerResponse::StatusCode::Conflict);

    default:
        return hmiError(dbErr, QHttpServerResponse::StatusCode::InternalServerError);
    }

    QJsonObject resp;
    resp[QLatin1String("ok")]              = true;
    resp[QLatin1String("projectRevision")] = project.revision;
    resp[QLatin1String("startScreen")]     = hmiStartScreenValue(project.startScreen);
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// HMI export / import
//
// The file is the system backup's hmi.json wrapped with a small header:
//   { "format": "swr.hmi", "schemaVersion": 1, "fileInfo": {...}, "hmi": {...} }
// Import also accepts a bare hmi.json taken out of a system backup zip.
// Validate and apply both take the whole file, so nothing is kept on the
// server between the two calls and apply always checks against current state.
// ---------------------------------------------------------------------------
static constexpr int kHmiFileSchemaVersion = 1;

namespace {

struct HmiImportFile {
    QJsonObject hmi;
    QJsonValue  fileInfo;          // null for a bare hmi.json
    QStringList warnings;
    int         screenCount = 0;
    QHash<QString, QSet<QString>> exprRefs;   // computed tags in the file -> their refs
    QSet<QString> paramIds;                   // setting tags in the file
    QSet<QString> unknownKind;                // tags of a kind this device does not know
    QHttpServerResponse::StatusCode status = QHttpServerResponse::StatusCode::Ok;
    QString     error;
};

bool hmiImportFail(HmiImportFile &f, QHttpServerResponse::StatusCode code, const QString &msg)
{
    f.status = code;
    f.error  = msg;
    return false;
}

//-----------------------------------------------------------//
// Structure checks only; tag-to-register linking is reported
// separately because missing registers are skipped, not refused.
//-----------------------------------------------------------//
bool parseHmiImportFile(const QByteArray &body, HmiImportFile &f)
{
    using Code = QHttpServerResponse::StatusCode;

    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &pe);
    if (!doc.isObject())
        return hmiImportFail(f, Code::BadRequest,
                             QStringLiteral("Body is not a JSON object (%1)").arg(pe.errorString()));

    const QJsonObject root = doc.object();
    if (root.contains(QLatin1String("format"))) {
        if (root.value(QLatin1String("format")).toString() != QLatin1String("swr.hmi"))
            return hmiImportFail(f, Code::BadRequest, QStringLiteral("'format' must be \"swr.hmi\""));
        const int schema = root.value(QLatin1String("schemaVersion")).toInt(kHmiFileSchemaVersion);
        if (schema > kHmiFileSchemaVersion)
            return hmiImportFail(f, Code::BadRequest,
                                 QStringLiteral("'schemaVersion' %1 is newer than this device supports (%2)")
                                     .arg(schema).arg(kHmiFileSchemaVersion));
        if (!root.value(QLatin1String("hmi")).isObject())
            return hmiImportFail(f, Code::BadRequest, QStringLiteral("'hmi' must be a JSON object"));
        f.hmi      = root.value(QLatin1String("hmi")).toObject();
        f.fileInfo = root.value(QLatin1String("fileInfo")).isObject()
                         ? root.value(QLatin1String("fileInfo")) : QJsonValue(QJsonValue::Null);
    } else if (root.contains(QLatin1String("project")) || root.contains(QLatin1String("screens")) ||
               root.contains(QLatin1String("tags"))) {
        f.hmi      = root;          // hmi.json from a system backup
        f.fileInfo = QJsonValue(QJsonValue::Null);
    } else {
        return hmiImportFail(f, Code::BadRequest,
                             QStringLiteral("Not an HMI file: expected \"format\": \"swr.hmi\" "
                                            "or a system backup hmi.json"));
    }

    const QJsonValue pv = f.hmi.value(QLatin1String("project"));
    const QJsonValue sv = f.hmi.value(QLatin1String("screens"));
    const QJsonValue tv = f.hmi.value(QLatin1String("tags"));
    if (!pv.isUndefined() && !pv.isObject())
        return hmiImportFail(f, Code::BadRequest, QStringLiteral("'hmi.project' must be an object"));
    if (!sv.isUndefined() && !sv.isArray())
        return hmiImportFail(f, Code::BadRequest, QStringLiteral("'hmi.screens' must be an array"));
    if (!tv.isUndefined() && !tv.isArray())
        return hmiImportFail(f, Code::BadRequest, QStringLiteral("'hmi.tags' must be an array"));

    // Older files have no pollMs (the default applies); a present value must be valid
    const QJsonValue poll = pv.toObject().value(QLatin1String("pollMs"));
    if (!poll.isUndefined() && !poll.isNull()) {
        const double d = poll.toDouble(-1.0);
        if (!poll.isDouble() || d != std::floor(d) ||
            d < Model::kHmiPollMsMin || d > Model::kHmiPollMsMax)
            return hmiImportFail(f, Code::BadRequest,
                                 QStringLiteral("'hmi.project.pollMs' must be an integer %1–%2")
                                     .arg(Model::kHmiPollMsMin).arg(Model::kHmiPollMsMax));
    }

    const QJsonArray screens = sv.toArray();
    if (screens.size() > Hmi::kMaxScreens)
        return hmiImportFail(f, Code::Conflict,
                             QStringLiteral("too many screens: %1 (maxScreens %2)")
                                 .arg(screens.size()).arg(Hmi::kMaxScreens));

    QSet<QString> screenIds;
    for (const QJsonValue &v : screens) {
        if (!v.isObject())
            return hmiImportFail(f, Code::BadRequest, QStringLiteral("each screen must be an object"));
        const QJsonObject s = v.toObject();
        const QString id = s.value(QLatin1String("id")).toString();
        if (!hmiIdValid(id))
            return hmiImportFail(f, Code::BadRequest,
                                 QStringLiteral("screen id '%1' must be 1–64 characters: letters, digits, _ or -").arg(id));
        if (screenIds.contains(id))
            return hmiImportFail(f, Code::BadRequest, QStringLiteral("duplicate screen id '%1'").arg(id));
        screenIds.insert(id);

        if (s.value(QLatin1String("title")).toString().size() > kHmiTitleMaxLen)
            return hmiImportFail(f, Code::BadRequest,
                                 QStringLiteral("screen '%1': 'title' must be at most %2 characters")
                                     .arg(id).arg(kHmiTitleMaxLen));

        QString compact, contentErr;
        bool tooLarge = false;
        if (!validateHmiContent(s.value(QLatin1String("content")), compact, tooLarge, contentErr))
            return hmiImportFail(f, tooLarge ? Code::PayloadTooLarge : Code::BadRequest,
                                 QStringLiteral("screen '%1': %2").arg(id, contentErr));
    }
    f.screenCount = screens.size();

    QSet<QString> tagIds;
    for (const QJsonValue &v : tv.toArray()) {
        if (!v.isObject())
            return hmiImportFail(f, Code::BadRequest, QStringLiteral("each tag must be an object"));
        const QJsonObject t = v.toObject();
        const QString id = t.value(QLatin1String("id")).toString();
        if (!hmiIdValid(id))
            return hmiImportFail(f, Code::BadRequest,
                                 QStringLiteral("tag id '%1' must be 1–64 characters: letters, digits, _ or -").arg(id));
        if (tagIds.contains(id))
            return hmiImportFail(f, Code::BadRequest, QStringLiteral("duplicate tag id '%1'").arg(id));
        tagIds.insert(id);

        const QString access = t.value(QLatin1String("access")).toString();
        if (!access.isEmpty() && access != QLatin1String("r") && access != QLatin1String("rw"))
            return hmiImportFail(f, Code::BadRequest,
                                 QStringLiteral("tag '%1': 'access' must be \"r\", \"rw\" or absent").arg(id));

        // No "kind" = register tag (files made before computed tags)
        const QString kind = t.value(QLatin1String("kind")).toString(QStringLiteral("register"));
        if (kind == QLatin1String("expr")) {
            Hmi::ValueType vt;
            if (!Hmi::valueTypeFromString(t.value(QLatin1String("valueType")).toString(), vt))
                return hmiImportFail(f, Code::BadRequest,
                                     QStringLiteral("tag '%1': 'valueType' must be \"bool\", \"number\" or \"string\"").arg(id));
            Hmi::ExprInfo info;
            QString err, path;
            if (!Hmi::validateExpr(t.value(QLatin1String("expr")), info, err, path))
                return hmiImportFail(f, Code::BadRequest,
                                     QStringLiteral("tag '%1': %2 (at '%3')").arg(id, err, path));
            int decimals = -1;
            if (vt == Hmi::ValueType::Number &&
                !Hmi::decimalsFromJson(t.value(QLatin1String("decimals")), decimals))
                return hmiImportFail(f, Code::BadRequest,
                                     QStringLiteral("tag '%1': 'decimals' must be an integer 0–%2 or null")
                                         .arg(id).arg(Hmi::kDecimalsMax));
            f.exprRefs.insert(id, info.refs);
        } else if (kind == QLatin1String("param")) {
            Hmi::ParamDef def;
            QString err;
            if (Hmi::parseParamDef(t.value(QLatin1String("valueType")), t.value(QLatin1String("initial")),
                                   t.value(QLatin1String("minValue")), t.value(QLatin1String("maxValue")),
                                   t.value(QLatin1String("decimals")), def, err) != Hmi::ParamStatus::Ok)
                return hmiImportFail(f, Code::BadRequest, QStringLiteral("tag '%1': %2").arg(id, err));
            QJsonValue value;
            bool outOfRange = false;
            if (!Hmi::acceptParamValue(def, t.value(QLatin1String("value")), QStringLiteral("value"),
                                       value, err, outOfRange))
                f.warnings << QStringLiteral("Setting tag '%1' has a missing or invalid value (%2); "
                                             "it will be set to its initial value").arg(id, err);
            f.paramIds.insert(id);
        } else if (kind != QLatin1String("register")) {
            f.warnings << QStringLiteral("Tag '%1' has kind '%2', which this device does not know; "
                                         "it will be skipped").arg(id, kind);
            f.unknownKind.insert(id);
        }
    }
    if (tagIds.size() > Hmi::kMaxTags)
        return hmiImportFail(f, Code::BadRequest,
                             QStringLiteral("too many tags: %1 (max %2)").arg(tagIds.size()).arg(Hmi::kMaxTags));
    {
        QString graphErr;
        if (!Hmi::checkGraph(f.exprRefs, graphErr))
            return hmiImportFail(f, Code::BadRequest, graphErr);
    }

    const QString start = pv.toObject().value(QLatin1String("startScreen")).toString();
    if (!start.isEmpty() && !screenIds.contains(start))
        f.warnings << QStringLiteral("Start screen '%1' is not in the file; the first screen will be used")
                          .arg(start);
    return true;
}

QString safeFilePart(const QString &s)
{
    QString out = s;
    static const QRegularExpression kUnsafe(QStringLiteral("[^A-Za-z0-9_-]"));
    out.replace(kUnsafe, QStringLiteral("_"));
    return out.isEmpty() ? QStringLiteral("device") : out;
}

} // namespace

// ---------------------------------------------------------------------------
// GET /api/hmi/export
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetHmiExport(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    QString dbErr;
    const QByteArray hmiJson = Maintenance::BackupManager::buildHmi(m_db, dbErr);
    if (hmiJson.isNull())
        return hmiError(dbErr, QHttpServerResponse::StatusCode::InternalServerError);

    const QString   caller   = sessionUsername(request);
    const QString   hostname = loadConfig(QStringLiteral(SR_CONFIG_FILE)).system.hostname;
    const QDateTime now      = QDateTime::currentDateTime();

    QJsonObject info;
    info[QLatin1String("product")]   = QStringLiteral("SWR100");
    info[QLatin1String("createdAt")] = now.toString(Qt::ISODate);
    info[QLatin1String("createdBy")] = caller;
    info[QLatin1String("hostname")]  = hostname;
    info[QLatin1String("version")]   = QStringLiteral(SR_VERSION);
    info[QLatin1String("revision")]  = QStringLiteral(SR_REVISION);

    const QJsonObject hmi = QJsonDocument::fromJson(hmiJson).object();

    QJsonObject root;
    root[QLatin1String("format")]        = QStringLiteral("swr.hmi");
    root[QLatin1String("schemaVersion")] = kHmiFileSchemaVersion;
    root[QLatin1String("fileInfo")]      = info;
    root[QLatin1String("hmi")]           = hmi;

    QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);

    Util::Logger::info(QStringLiteral("HMI exported by %1: %2 screen(s), %3 tag(s), %4 bytes")
                           .arg(caller)
                           .arg(hmi.value(QLatin1String("screens")).toArray().size())
                           .arg(hmi.value(QLatin1String("tags")).toArray().size())
                           .arg(data.size()));

    const QString filename = QStringLiteral("swr_hmi_%1_%2.json")
                                 .arg(safeFilePart(hostname),
                                      now.toString(QStringLiteral("yyyyMMdd_HHmmss")));

    QHttpServerResponse resp(QByteArrayLiteral("application/json"), std::move(data));
    QHttpHeaders hdrs = resp.headers();
    hdrs.append(QHttpHeaders::WellKnownHeader::ContentDisposition,
                QStringLiteral("attachment; filename=\"%1\"").arg(filename));
    resp.setHeaders(std::move(hdrs));
    return resp;
}

// ---------------------------------------------------------------------------
// POST /api/hmi/import/validate   (apply = false)
// POST /api/hmi/import/apply      (apply = true)
//
// Both take the whole file. Validate changes nothing; apply re-checks the
// file and replaces the HMI project, screens and tags without a restart.
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handlePostHmiImport(const QHttpServerRequest &request, bool apply)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    HmiImportFile file;
    if (!parseHmiImportFile(request.body(), file)) {
        QJsonObject e;
        e[QLatin1String("error")] = file.error;
        if (file.status == QHttpServerResponse::StatusCode::Conflict)
            e[QLatin1String("maxScreens")] = Hmi::kMaxScreens;
        return QHttpServerResponse(e, file.status);
    }

    //-----------------------------------------------------------//
    // Tags link to registers by unifiedAddress
    //-----------------------------------------------------------//
    QString dbErr;
    QSet<int> unifiedHere;
    {
        const QList<Model::DeviceInfo> devices = m_db->loadDevices(dbErr);
        if (!dbErr.isEmpty())
            return hmiError(dbErr, QHttpServerResponse::StatusCode::InternalServerError);
        for (const Model::DeviceInfo &d : devices)
            for (const Model::RegisterConfig &r : d.registers)
                if (r.unifiedAddress >= 0)
                    unifiedHere.insert(r.unifiedAddress);
    }

    //-----------------------------------------------------------//
    // Register tags link by unifiedAddress; computed tags need every
    // tag they refer to to survive the import.
    //-----------------------------------------------------------//
    const QJsonArray tags = file.hmi.value(QLatin1String("tags")).toArray();
    QJsonArray missing;
    QSet<QString> kept;
    int registerTags = 0;
    for (const QJsonValue &v : tags) {
        const QJsonObject t     = v.toObject();
        const QString     id    = t.value(QLatin1String("id")).toString();
        if (file.exprRefs.contains(id) || file.paramIds.contains(id)) {
            kept.insert(id);
            continue;
        }
        if (file.unknownKind.contains(id))
            continue;
        ++registerTags;
        const QJsonValue  addr  = t.value(QLatin1String("unifiedAddress"));
        if (addr.isDouble() && unifiedHere.contains(addr.toInt())) {
            kept.insert(id);
            continue;
        }
        QJsonObject m;
        m[QLatin1String("id")]             = t.value(QLatin1String("id"));
        m[QLatin1String("unifiedAddress")] = addr.isDouble() ? addr : QJsonValue(QJsonValue::Null);
        missing.append(m);
    }
    const int linked = registerTags - missing.size();

    QJsonArray brokenExpr;
    {
        QStringList ids = file.exprRefs.keys();
        ids.sort();
        for (const QString &id : ids) {
            const QJsonArray refs = missingRefsJson(file.exprRefs.value(id), kept);
            if (refs.isEmpty())
                continue;
            QJsonObject b;
            b[QLatin1String("id")]          = id;
            b[QLatin1String("missingRefs")] = refs;
            brokenExpr.append(b);
        }
    }

    if (!apply) {
        Model::HmiProject current;
        QList<Model::HmiScreen> currentScreens;
        if (!m_db->loadHmiProject(current, currentScreens, dbErr))
            return hmiError(dbErr, QHttpServerResponse::StatusCode::InternalServerError);
        const int currentTags = m_db->loadHmiTags(dbErr).size();
        if (!dbErr.isEmpty())
            return hmiError(dbErr, QHttpServerResponse::StatusCode::InternalServerError);

        const QJsonObject proj = file.hmi.value(QLatin1String("project")).toObject();
        QJsonObject project;
        project[QLatin1String("name")]        = proj.value(QLatin1String("name")).toString();
        project[QLatin1String("startScreen")] = hmiStartScreenValue(proj.value(QLatin1String("startScreen")).toString());
        project[QLatin1String("pollMs")]      = proj.value(QLatin1String("pollMs")).toInt(Model::kHmiPollMsDefault);

        QJsonObject tagInfo;
        tagInfo[QLatin1String("total")]      = tags.size();
        tagInfo[QLatin1String("linked")]     = linked;
        tagInfo[QLatin1String("missing")]    = missing;
        tagInfo[QLatin1String("expr")]       = file.exprRefs.size();
        tagInfo[QLatin1String("param")]      = file.paramIds.size();
        tagInfo[QLatin1String("brokenExpr")] = brokenExpr;

        QJsonObject cur;
        cur[QLatin1String("screens")] = currentScreens.size();
        cur[QLatin1String("tags")]    = currentTags;

        QJsonObject resp;
        resp[QLatin1String("fileInfo")] = file.fileInfo;
        resp[QLatin1String("project")]  = project;
        resp[QLatin1String("screens")]  = file.screenCount;
        resp[QLatin1String("tags")]     = tagInfo;
        resp[QLatin1String("current")]  = cur;
        resp[QLatin1String("warnings")] = QJsonArray::fromStringList(file.warnings);
        return QHttpServerResponse(resp);
    }

    QStringList warnings, skipped;
    int revision = 0;
    if (!m_db->importHmi(file.hmi, warnings, skipped, revision, dbErr))
        return hmiError(dbErr, QHttpServerResponse::StatusCode::InternalServerError);

    const int importedTags = m_db->loadHmiTags(dbErr).size();

    const QString caller = sessionUsername(request);
    Util::Logger::info(QStringLiteral("HMI imported by %1: %2 screen(s), %3 tag(s) — previous HMI replaced")
                           .arg(caller).arg(file.screenCount).arg(importedTags));
    if (!skipped.isEmpty())
        Util::Logger::warning(QStringLiteral("HMI import skipped %1 tag(s) with no register on this device: %2")
                                  .arg(skipped.size()).arg(skipped.join(QStringLiteral(", "))));

    QJsonObject resp;
    resp[QLatin1String("ok")]          = true;
    resp[QLatin1String("screens")]     = file.screenCount;
    resp[QLatin1String("tags")]        = importedTags;
    resp[QLatin1String("skippedTags")] = QJsonArray::fromStringList(skipped);
    resp[QLatin1String("revision")]    = revision;
    resp[QLatin1String("warnings")]    = QJsonArray::fromStringList(warnings);
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetTrendConfig(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const AppConfig config = loadConfig(QStringLiteral(SR_CONFIG_FILE));

    QJsonArray channels;
    for (const TrendChannelConfig &ch : config.trend.channels) {
        QJsonObject obj;
        obj[QLatin1String("regId")]    = ch.regId;
        obj[QLatin1String("name")]     = ch.name;
        obj[QLatin1String("tag")]      = ch.tag;
        obj[QLatin1String("unit")]     = ch.unit;
        obj[QLatin1String("scale")]    = ch.scale;
        obj[QLatin1String("isSigned")] = ch.isSigned;
        obj[QLatin1String("minValue")] = ch.minValue;
        obj[QLatin1String("maxValue")] = ch.maxValue;
        channels.append(obj);
    }

    QJsonObject resp;
    resp[QLatin1String("sampleIntervalSec")] = config.trend.sampleIntervalSec;
    resp[QLatin1String("channels")]          = channels;

    return QHttpServerResponse(resp);
}

QHttpServerResponse ApiServer::handlePutTrendConfig(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    const QJsonDocument doc = QJsonDocument::fromJson(request.body());
    if (!doc.isObject())
        return jsonError(QStringLiteral("Invalid JSON body"), QHttpServerResponse::StatusCode::BadRequest);

    const QJsonObject body = doc.object();
    AppConfig config = loadConfig(QStringLiteral(SR_CONFIG_FILE));

    //-----------------------------------------------------------------------//
    // Validate sampleIntervalSec
    //-----------------------------------------------------------------------//
    if (body.contains(QLatin1String("sampleIntervalSec"))) {
        const int interval = body.value(QLatin1String("sampleIntervalSec")).toInt();
        if (interval != 1 && interval != 5 && interval != 10 && interval != 30 && interval != 60) {
            QJsonObject err;
            err[QLatin1String("error")] = QStringLiteral("sampleIntervalSec must be 1, 5, 10, 30, or 60");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }
        config.trend.sampleIntervalSec = interval;
    }

    //-----------------------------------------------------------------------//
    // Validate channels
    //-----------------------------------------------------------------------//
    if (body.contains(QLatin1String("channels"))) {
        const QJsonArray arr = body.value(QLatin1String("channels")).toArray();
        if (arr.size() > 16) {
            QJsonObject err;
            err[QLatin1String("error")] = QStringLiteral("channels must not exceed 16");
            return QHttpServerResponse(err, QHttpServerResponse::StatusCode::BadRequest);
        }

        config.trend.channels.clear();
        int chIdx = 0;
        for (const QJsonValue &v : arr) {
            const QJsonObject obj = v.toObject();
            TrendChannelConfig tch;
            tch.regId    = obj.value(QLatin1String("regId")).toInt(-1);
            tch.name     = obj.value(QLatin1String("name")).toString();
            const QString tagRaw = obj.value(QLatin1String("tag")).toString().left(16);
            tch.tag      = tagRaw.isEmpty()
                               ? QStringLiteral("CH_%1").arg(chIdx + 1, 2, 10, QLatin1Char('0'))
                               : tagRaw;
            tch.unit     = obj.value(QLatin1String("unit")).toString();
            tch.scale    = obj.value(QLatin1String("scale")).toDouble(1.0);
            tch.isSigned = obj.value(QLatin1String("isSigned")).toBool(false);
            tch.minValue = static_cast<quint16>(obj.value(QLatin1String("minValue")).toInt(0));
            tch.maxValue = static_cast<quint16>(obj.value(QLatin1String("maxValue")).toInt(65535));
            config.trend.channels.append(tch);
            ++chIdx;
        }
    }

    QString saveError;
    if (!saveConfig(QStringLiteral(SR_CONFIG_FILE), config, saveError)) {
        Util::Logger::error(QStringLiteral("saveConfig (trend) failed: %1").arg(saveError));
        QJsonObject err;
        err[QLatin1String("error")] = saveError;
        return QHttpServerResponse(err, QHttpServerResponse::StatusCode::InternalServerError);
    }

    Util::Logger::info(QStringLiteral("Trend config saved."));

    QJsonArray channels;
    for (const TrendChannelConfig &ch : config.trend.channels) {
        QJsonObject obj;
        obj[QLatin1String("regId")]    = ch.regId;
        obj[QLatin1String("name")]     = ch.name;
        obj[QLatin1String("tag")]      = ch.tag;
        obj[QLatin1String("unit")]     = ch.unit;
        obj[QLatin1String("scale")]    = ch.scale;
        obj[QLatin1String("isSigned")] = ch.isSigned;
        obj[QLatin1String("minValue")] = ch.minValue;
        obj[QLatin1String("maxValue")] = ch.maxValue;
        channels.append(obj);
    }

    QJsonObject resp;
    resp[QLatin1String("sampleIntervalSec")] = config.trend.sampleIntervalSec;
    resp[QLatin1String("channels")]          = channels;
    return QHttpServerResponse(resp);
}


// ---------------------------------------------------------------------------
// POST /api/tfile/start
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handlePostTfileStart(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    if (!m_trendFileRecorder) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("TrendFileRecorder not available");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }

    if (m_trendFileRecorder->isRecording()) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Already recording");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::Conflict);
    }

    const AppConfig config = loadConfig(QStringLiteral(SR_CONFIG_FILE));
    if (config.trend.channels.isEmpty()) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("No trend channels configured");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }

    QString startErr;
    if (!m_trendFileRecorder->start(config.trend, startErr)) {
        QJsonObject e; e[QLatin1String("error")] = startErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }

    QJsonObject resp;
    resp[QLatin1String("ok")] = true;
    resp[QLatin1String("filename")] = m_trendFileRecorder->status().filename;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// POST /api/tfile/stop
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handlePostTfileStop(const QHttpServerRequest &request)
{
if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    if (!m_trendFileRecorder) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("TrendFileRecorder not available");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }

    m_trendFileRecorder->stopByUser();

    QJsonObject resp;
    resp[QLatin1String("ok")] = true;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// GET /api/tfile/status
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetTfileStatus(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    if (!m_trendFileRecorder) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("TrendFileRecorder not available");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }

    const TrendHandler::TrendFileRecorder::Status s = m_trendFileRecorder->status();

    QJsonObject resp;
    resp[QLatin1String("recording")]     = s.recording;
    resp[QLatin1String("filename")]      = s.filename;
    resp[QLatin1String("elapsedSec")]    = static_cast<qint64>(s.elapsedSec);
    resp[QLatin1String("fileSize")]      = static_cast<qint64>(s.fileSize);
    resp[QLatin1String("fileSizeLimit")] = static_cast<qint64>(TrendHandler::TrendFileWriter::kMaxFileSize);
    resp[QLatin1String("recordCount")]   = static_cast<qint64>(s.recordCount);
    resp[QLatin1String("freq")]          = s.freq;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// GET /api/tfile/files
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetTfileFiles(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    QString listErr;
    const QList<TrendHandler::TrendFileReader::FileInfo> files =
        TrendHandler::TrendFileReader::listFiles(QStringLiteral(SR_TFILE_DIR), listErr);

    QJsonArray arr;
    for (const TrendHandler::TrendFileReader::FileInfo &fi : files) {
        QJsonObject obj;
        obj[QLatin1String("filename")]    = fi.filename;
        obj[QLatin1String("fileSize")]    = static_cast<qint64>(fi.fileSize);
        obj[QLatin1String("startTime")]   = static_cast<qint64>(fi.startTime);
        obj[QLatin1String("endTime")]     = static_cast<qint64>(fi.endTime);
        obj[QLatin1String("recordCount")] = static_cast<qint64>(fi.recordCount);
        obj[QLatin1String("freq")]        = static_cast<int>(fi.freq);
        obj[QLatin1String("chCount")]     = static_cast<int>(fi.chCount);
        arr.append(obj);
    }

    QJsonObject resp;
    resp[QLatin1String("files")] = arr;
    if (!listErr.isEmpty())
        resp[QLatin1String("error")] = listErr;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// DELETE /api/tfile/files/{filename}
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleDeleteTfileFile(const QHttpServerRequest &request,
                                                     const QString &filename)
{
    if (auto err = requireAuth(request, RequiredRole::ManagerOrAbove)) return std::move(*err);

    // Reject path traversal
    if (filename.contains(QLatin1Char('/')) || filename.contains(QLatin1String(".."))) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Invalid filename");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }

    // Reject deleting the file that is currently being recorded
    if (m_trendFileRecorder && m_trendFileRecorder->isRecording()) {
        if (m_trendFileRecorder->status().filename == filename) {
            QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Cannot delete file while recording");
            return QHttpServerResponse(e, QHttpServerResponse::StatusCode::Conflict);
        }
    }

    const QString path = QStringLiteral(SR_TFILE_DIR) + QLatin1Char('/') + filename;
    if (!QFile::exists(path)) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("File not found");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::NotFound);
    }

    if (!QFile::remove(path)) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Failed to delete file");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::InternalServerError);
    }

    QJsonObject resp; resp[QLatin1String("ok")] = true;
    return QHttpServerResponse(resp);
}

// ---------------------------------------------------------------------------
// GET /api/tfile/header?file={filename}
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetTfileHeader(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const QUrlQuery q(request.url().query());
    const QString filename = queryValue(q, QStringLiteral("file"));

    if (filename.isEmpty() || filename.contains(QLatin1Char('/')) || filename.contains(QLatin1String(".."))) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Invalid filename");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }

    const QString path = QStringLiteral(SR_TFILE_DIR) + QLatin1Char('/') + filename;
    QString readErr;
    const QByteArray data = TrendHandler::TrendFileReader::readHeader(path, readErr);
    if (data.isEmpty()) {
        QJsonObject e; e[QLatin1String("error")] = readErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::NotFound);
    }

    return QHttpServerResponse(QByteArrayLiteral("application/octet-stream"), data);
}

// ---------------------------------------------------------------------------
// GET /api/tfile/latest?file={filename}
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetTfileLatest(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const QUrlQuery q(request.url().query());
    const QString filename = queryValue(q, QStringLiteral("file"));

    if (filename.isEmpty() || filename.contains(QLatin1Char('/')) || filename.contains(QLatin1String(".."))) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Invalid filename");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }

    const QString path = QStringLiteral(SR_TFILE_DIR) + QLatin1Char('/') + filename;
    QString readErr;
    const QByteArray data = TrendHandler::TrendFileReader::readLatest(path, readErr);
    if (data.isEmpty()) {
        QJsonObject e; e[QLatin1String("error")] = readErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::NotFound);
    }

    return QHttpServerResponse(QByteArrayLiteral("application/octet-stream"), data);
}

// ---------------------------------------------------------------------------
// GET /api/tfile/sample?file={filename}&from={unix}&to={unix}&step={N}
// ---------------------------------------------------------------------------
QHttpServerResponse ApiServer::handleGetTfileSample(const QHttpServerRequest &request)
{
    if (auto err = requireAuth(request)) return std::move(*err);

    const QUrlQuery q(request.url().query());
    const QString filename = queryValue(q, QStringLiteral("file"));

    if (filename.isEmpty() || filename.contains(QLatin1Char('/')) || filename.contains(QLatin1String(".."))) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Invalid filename");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }

    bool ok;
    const quint32 from = queryValue(q, QStringLiteral("from")).toULong(&ok);
    if (!ok) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Missing or invalid 'from'");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }
    const quint32 to = queryValue(q, QStringLiteral("to")).toULong(&ok);
    if (!ok) {
        QJsonObject e; e[QLatin1String("error")] = QStringLiteral("Missing or invalid 'to'");
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::BadRequest);
    }
    quint16 step = static_cast<quint16>(
        q.hasQueryItem(QStringLiteral("step"))
            ? qMax(1, queryValue(q, QStringLiteral("step")).toInt())
            : 1);

    // Guard: enforce minimum step to keep response within 50,000 records (1.6 MB)
    if (to >= from) {
        constexpr quint32 kMaxRecords = 50000;
        const quint32 range = to - from;
        // freq unknown here — reader enforces internally; step hint only
        if (range / step > kMaxRecords)
            step = static_cast<quint16>(qMax(1u, range / kMaxRecords));
    }

    const QString path = QStringLiteral(SR_TFILE_DIR) + QLatin1Char('/') + filename;
    QString readErr;
    const QByteArray data = TrendHandler::TrendFileReader::readSample(path, from, to, step, readErr);
    if (data.isEmpty() && !readErr.isEmpty()) {
        QJsonObject e; e[QLatin1String("error")] = readErr;
        return QHttpServerResponse(e, QHttpServerResponse::StatusCode::NotFound);
    }

    return QHttpServerResponse(QByteArrayLiteral("application/octet-stream"), data);
}

} // namespace Api
