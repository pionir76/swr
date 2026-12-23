#pragma once

#include <QObject>
#include <QFuture>
#include <QHttpServer>
#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <optional>

namespace DataCollection::Database { class DeviceDatabase; }
namespace DataCollection::Store   { class RegisterTable; class DeviceList; }
namespace DataCollection::Polling { class PollingManager; }
namespace DataCollection::Model   { struct DeviceInfo; struct RegisterConfig; }
namespace Util { class SystemMonitor; }
namespace TrendHandler { class TrendFileRecorder; }

namespace Api{

class ApiServer : public QObject
{
    Q_OBJECT

public:
    explicit ApiServer(DataCollection::Database::DeviceDatabase *db,
                       std::shared_ptr<DataCollection::Store::RegisterTable> registerTable,
                       std::shared_ptr<DataCollection::Store::DeviceList> deviceList,
                       DataCollection::Polling::PollingManager *pollingManager,
                       Util::SystemMonitor *systemMonitor,
                       TrendHandler::TrendFileRecorder *trendFileRecorder,
                       QObject *parent = nullptr);

    ~ApiServer() override;

    bool start(quint16 port, QString& error);
    void stop();

    // Front-panel reset switch: both port addresses back to the image
    // defaults (the overrides set from the web are deleted), then a reboot
    // (scheduled) so they apply. Nothing else changes. On failure there is
    // no reboot.
    bool resetNetwork(const QString &requestedBy, QString &error);

    // Factory reset from the web (the reset switch no longer does one,
    // 2026-12-16):
    // config, database, trend recording and files, sessions and logs, then
    // the OS time zone and NTP back to the image defaults and a reboot
    // (scheduled; the device reboots a few seconds after this returns).
    // Polling must be stopped first. keepToken names the one session to
    // keep until the reboot (empty: end every session).
    bool factoryReset(const QString &requestedBy, const QString &keepToken,
                      int &endedSessions, QString &error);

private:
    enum class RequiredRole { Any, ManagerOrAbove, AdminOnly };

    void setupRoutes();

    std::optional<QHttpServerResponse> requireAuth(const QHttpServerRequest &request,
                                                   RequiredRole required = RequiredRole::Any) const;
    QString createSession(const QString &username);
    QString removeSession(const QString &token);  // returns username
    // Ends every session of username except exceptToken; returns how many were ended.
    int removeUserSessions(const QString &username, const QString &exceptToken = QString());
    int removeOtherSessions(const QString &exceptToken);   // all sessions but this one
    // Reboots a few seconds later from outside swr.service. restoreTime:
    // time zone and NTP back to the image defaults first (factory reset).
    static void scheduleReboot(bool restoreTime);
    void setSessionTimeout(int minutes);   // 0 = sessions never expire
    static QString bearerToken(const QHttpServerRequest &request);
    static QString clientAddress(const QHttpServerRequest &request);

    // return 409 while polling status, when ask modify.
    bool rejectIfPolling(QHttpServerResponse &out) const;
    QString sessionUsername(const QHttpServerRequest &request) const;
    // Authenticate
    QHttpServerResponse handleLogin(const QHttpServerRequest &request);
    QHttpServerResponse handleLogout(const QHttpServerRequest &request);
    QHttpServerResponse handleSession(const QHttpServerRequest &request);

    // Dashboard
    QHttpServerResponse handleGetDashboard(const QHttpServerRequest &request);

    // Polling Control
    QHttpServerResponse handleGetPollingStatus(const QHttpServerRequest &request);
    QHttpServerResponse handleStartPolling(const QHttpServerRequest &request);
    QHttpServerResponse handleStopPolling(const QHttpServerRequest &request);

    // Devices
    QHttpServerResponse handleGetDevices(const QHttpServerRequest &request);
    QHttpServerResponse handleGetDeviceStatus(const QHttpServerRequest &request);
    QHttpServerResponse handlePostDevice(const QHttpServerRequest &request);
    QHttpServerResponse handlePutDevice(const QHttpServerRequest &request, const QString &id);
    QHttpServerResponse handleDeleteDevice(const QHttpServerRequest &request, const QString &id);

    // Register
    QHttpServerResponse handleGetRegisters(const QHttpServerRequest &request, const QString &deviceId);
    QHttpServerResponse handlePostRegister(const QHttpServerRequest &request, const QString &deviceId);
    QHttpServerResponse handlePutRegister(const QHttpServerRequest &request, const QString &registerId);
    QHttpServerResponse handleDeleteRegister(const QHttpServerRequest &request, const QString &registerId);
    QHttpServerResponse handleCheckUnifiedId(const QHttpServerRequest &request);
    QHttpServerResponse handleWriteRegister(const QHttpServerRequest &request, const QString &registerId);

    // Real time value
    QHttpServerResponse handleGetRealtime(const QHttpServerRequest &request);

    // Logs
    QHttpServerResponse handleGetLogs(const QHttpServerRequest &request);

    // User
    QHttpServerResponse handleGetUsers(const QHttpServerRequest &request);
    QHttpServerResponse handlePostUser(const QHttpServerRequest &request);
    QHttpServerResponse handleDeleteUser(const QHttpServerRequest &request, const QString &username);
    QHttpServerResponse handlePutUser(const QHttpServerRequest &request, const QString &username);
    QHttpServerResponse handlePutUserPassword(const QHttpServerRequest &request, const QString &username);
    QHttpServerResponse handlePutUserStatus(const QHttpServerRequest &request, const QString &username);

    // System Config
    QHttpServerResponse handleGetConfig(const QHttpServerRequest &request);
    QHttpServerResponse handlePostConfigReset(const QHttpServerRequest &request);
    QHttpServerResponse handlePutConfigNetwork(const QHttpServerRequest &request);
    QHttpServerResponse handlePutConfigSerial(const QHttpServerRequest &request);
    QHttpServerResponse handlePutConfigSystem(const QHttpServerRequest &request);
    QHttpServerResponse handlePutConfigModbusServer(const QHttpServerRequest &request);
    QHttpServerResponse handlePostRestart(const QHttpServerRequest &request);
    QHttpServerResponse handleGetSystemInfo(const QHttpServerRequest &request);

    // Login History
    QHttpServerResponse handleGetLoginHistory(const QHttpServerRequest &request);
    QHttpServerResponse handleDeleteLoginHistory(const QHttpServerRequest &request);

    // Maintenance
    QHttpServerResponse handleGetBackup(const QHttpServerRequest &request);
    QHttpServerResponse handleRestoreValidate(const QHttpServerRequest &request);
    QHttpServerResponse handleRestoreApply(const QHttpServerRequest &request);
    QHttpServerResponse handlePostFactoryReset(const QHttpServerRequest &request);

    // System Resources
    QHttpServerResponse handleGetSystemNetwork(const QHttpServerRequest &request);
    QHttpServerResponse handlePutSystemNetwork(const QHttpServerRequest &request);

    // Firmware update (TM2KMF-STD hex way, maintenance/FirmwareUpdate)
    QHttpServerResponse handleGetFirmware(const QHttpServerRequest &request);
    QHttpServerResponse handlePostFirmware(const QHttpServerRequest &request);
    QHttpServerResponse handlePostFirmwareApply(const QHttpServerRequest &request);
    QHttpServerResponse handleDeleteFirmware(const QHttpServerRequest &request);
    QHttpServerResponse handleGetSystemResources(const QHttpServerRequest &request);

    // System Time
    QFuture<QHttpServerResponse> handleGetSystemTime(const QHttpServerRequest &request);
    QFuture<QHttpServerResponse> handlePutSystemNtp(const QHttpServerRequest &request);
    QFuture<QHttpServerResponse> handlePutSystemTimezone(const QHttpServerRequest &request);
    QFuture<QHttpServerResponse> handlePutSystemTime(const QHttpServerRequest &request);
    QHttpServerResponse handleGetSystemLanguage(const QHttpServerRequest &request);
    QHttpServerResponse handlePutSystemLanguage(const QHttpServerRequest &request);

    // HMI Tags
    QHttpServerResponse handleGetHmiTags(const QHttpServerRequest &request);
    QHttpServerResponse handlePostHmiTag(const QHttpServerRequest &request);
    QHttpServerResponse handleGetHmiTag(const QHttpServerRequest &request, const QString &id);
    QHttpServerResponse handlePutHmiTag(const QHttpServerRequest &request, const QString &id);
    QHttpServerResponse handleDeleteHmiTag(const QHttpServerRequest &request, const QString &id);
    QHttpServerResponse handleGetHmiValues(const QHttpServerRequest &request);
    QHttpServerResponse handlePostHmiWrite(const QHttpServerRequest &request);
    QHttpServerResponse handlePostHmiEval(const QHttpServerRequest &request);

    // HMI Project / Screens
    QHttpServerResponse handleGetHmiProject(const QHttpServerRequest &request);
    QHttpServerResponse handlePutHmiProject(const QHttpServerRequest &request);
    QHttpServerResponse handleGetHmiScreen(const QHttpServerRequest &request, const QString &id);
    QHttpServerResponse handlePostHmiScreen(const QHttpServerRequest &request);
    QHttpServerResponse handlePutHmiScreen(const QHttpServerRequest &request, const QString &id);
    QHttpServerResponse handleDeleteHmiScreen(const QHttpServerRequest &request, const QString &id);

    // HMI export / import (HMI only, no restart)
    QHttpServerResponse handleGetHmiExport(const QHttpServerRequest &request);
    QHttpServerResponse handlePostHmiImport(const QHttpServerRequest &request, bool apply);

    // Trend Config (채널/샘플간격 설정 — TrendFileRecorder 에서 읽음)
    QHttpServerResponse handleGetTrendConfig(const QHttpServerRequest &request);
    QHttpServerResponse handlePutTrendConfig(const QHttpServerRequest &request);

    // Trend File
    QHttpServerResponse handlePostTfileStart(const QHttpServerRequest &request);
    QHttpServerResponse handlePostTfileStop(const QHttpServerRequest &request);
    QHttpServerResponse handleGetTfileStatus(const QHttpServerRequest &request);
    QHttpServerResponse handleGetTfileFiles(const QHttpServerRequest &request);
    QHttpServerResponse handleDeleteTfileFile(const QHttpServerRequest &request, const QString &filename);
    QHttpServerResponse handleGetTfileHeader(const QHttpServerRequest &request);
    QHttpServerResponse handleGetTfileLatest(const QHttpServerRequest &request);
    QHttpServerResponse handleGetTfileSample(const QHttpServerRequest &request);

    // Security Policy
    QHttpServerResponse handleGetSecurityPolicy(const QHttpServerRequest &request);
    QHttpServerResponse handlePutSecurityPolicy(const QHttpServerRequest &request);

    // DB & DeviceList Sync Helper
    bool syncAddDevice(const DataCollection::Model::DeviceInfo &device, QString &error);
    bool syncUpdateDevice(const DataCollection::Model::DeviceInfo &device, QString &error);
    bool syncDeleteDevice(int id, QString &error);
    bool syncAddRegister(int deviceId, DataCollection::Model::RegisterConfig &config, QString &error);
    bool syncUpdateRegister(DataCollection::Model::RegisterConfig config, QString &error);
    bool syncDeleteRegister(int registerId, QString &error);

private:
    DataCollection::Database::DeviceDatabase *m_db;
    std::shared_ptr<DataCollection::Store::RegisterTable> m_registerTable;
    std::shared_ptr<DataCollection::Store::DeviceList> m_deviceList;
    DataCollection::Polling::PollingManager *m_pollingManager;
    Util::SystemMonitor *m_systemMonitor;
    TrendHandler::TrendFileRecorder   *m_trendFileRecorder;
    QHttpServer m_server;

    struct Session {
        QString username;
        qint64  lastUsedMs = 0;  // m_sessionClock time of the last authenticated request
    };

    // A session ends after sessionTimeoutMinutes without a request, unless
    // that is 0 (no automatic logout, the default). At most SR_MAX_WEB_SESSIONS
    // exist; a new login first drops expired ones, then ends the one idle the
    // longest. requireAuth() is const but refreshes lastUsedMs.
    mutable QMutex m_sessionMutex;
    mutable QHash<QString, Session> m_sessions;  // token → session
    QStringList m_evictedTokens;                 // recently ended by a newer login (oldest first)
    qint64 m_sessionTimeoutMs = 0;               // 0 = never; guarded by m_sessionMutex
    QElapsedTimer m_sessionClock;                // monotonic: unaffected by NTP or manual time changes
};

} //namespace Api
