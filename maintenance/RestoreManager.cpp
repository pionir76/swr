#include "RestoreManager.h"
#include "BackupManager.h"

#include "../config/AppConfig.h"
#include "../data_collection/database/DeviceDatabase.h"
#include "../data_collection/polling/PollingManager.h"
#include "../hmi/HmiExpr.h"
#include "../utils/Logger.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QUuid>
#include <QtCore/private/qzipreader_p.h>

namespace Maintenance {

// ---------------------------------------------------------------------------
// public — validate
// ---------------------------------------------------------------------------

RestorePreview RestoreManager::validate(const QByteArray &zipData, QString &error)
{
    RestorePreview preview;

    //-----------------------------------------------------------//
    // 0. Clear previous restore session
    //-----------------------------------------------------------//
    QDir(QStringLiteral(SR_RESTORE_TEMP_DIR)).removeRecursively();
    QDir().mkpath(QStringLiteral(SR_RESTORE_TEMP_DIR));

    //-----------------------------------------------------------//
    // 1. Check ZIP format
    //-----------------------------------------------------------//
    QBuffer buf;
    buf.setData(zipData);
    buf.open(QIODevice::ReadOnly);
    QZipReader zip(&buf);

    if (zip.status() != QZipReader::NoError) {
        error = QStringLiteral("Invalid ZIP format");
        Util::Logger::warning(QStringLiteral("Restore validate failed: %1").arg(error));
        return preview;
    }

    //-----------------------------------------------------------//
    // 2. Extract file list — prevent path traversal
    //-----------------------------------------------------------//
    QMap<QString, QByteArray> files;
    const auto fileInfoList = zip.fileInfoList();

    for (const QZipReader::FileInfo &fi : fileInfoList) {
        if (!fi.isFile) continue;

        if (fi.filePath.contains(QLatin1String("..")) ||
            fi.filePath.contains(QLatin1Char('/'))) {

            error = QStringLiteral("Invalid file path in ZIP: %1").arg(fi.filePath);
            Util::Logger::warning(QStringLiteral("Restore validate failed: %1").arg(error));
            return preview;
        }
        files[fi.filePath] = zip.fileData(fi.filePath);
    }

    //-----------------------------------------------------------//
    // 3. Check required files
    //-----------------------------------------------------------//
    if (!files.contains(QStringLiteral("manifest.json")) ||
        !files.contains(QStringLiteral("checksum.sha256"))) {

        error = QStringLiteral("Missing required files (manifest.json, checksum.sha256)");
        Util::Logger::warning(QStringLiteral("Restore validate failed: %1").arg(error));
        return preview;
    }

    //-----------------------------------------------------------//
    // 4. CheckSum Check
    //-----------------------------------------------------------//
    const QByteArray checksumRaw = files[QStringLiteral("checksum.sha256")];

    for (const QByteArray &line : checksumRaw.split('\n')) {
        const QByteArray trimmed = line.trimmed();

        if (trimmed.isEmpty())
            continue;

        const int sep = trimmed.indexOf("  ");
        if (sep < 0) 
            continue;

        const QString expectedHash = QString::fromLatin1(trimmed.left(sep));
        const QString filename     = QString::fromLatin1(trimmed.mid(sep + 2)).trimmed();

        if (!files.contains(filename)) {
            error = QStringLiteral("Checksum references missing file: %1").arg(filename);
            Util::Logger::warning(QStringLiteral("Restore validate failed: %1").arg(error));
            return preview;
        }

        const QString actualHash = QString::fromLatin1(
            QCryptographicHash::hash(files[filename], 
            QCryptographicHash::Sha256).toHex());
        
        if (actualHash != expectedHash) {
            error = QStringLiteral("Checksum mismatch: %1").arg(filename);
            Util::Logger::warning(QStringLiteral("Restore validate failed: %1").arg(error));
            
            return preview;
        }
    }

    //-----------------------------------------------------------//
    // 5. Parse manifest & check schemaVersion compatibility
    //-----------------------------------------------------------//
    const QJsonDocument manifestDoc = QJsonDocument::fromJson(files[QStringLiteral("manifest.json")]);

    if (!manifestDoc.isObject()) {
        error = QStringLiteral("Invalid manifest.json");
        Util::Logger::warning(QStringLiteral("Restore validate failed: %1").arg(error));

        return preview;
    }

    const QJsonObject manifest = manifestDoc.object();
    const QJsonObject src      = manifest[QLatin1String("sourceDevice")].toObject();
    const int schemaVersion    = src[QLatin1String("schemaVersion")].toInt();

    // DB schema version mismatch
    if (schemaVersion != SR_SCHEMA_VERSION) {
        error = QStringLiteral("Incompatible schemaVersion: backup=%1, device=%2").arg(schemaVersion).arg(SR_SCHEMA_VERSION);
        Util::Logger::warning(QStringLiteral("Restore validate failed: %1").arg(error));

        return preview;
    }

    //-----------------------------------------------------------//
    // 6. Fill RestorePreview
    //-----------------------------------------------------------//
    preview.backupInfo.product       = manifest[QLatin1String("product")].toString();
    preview.backupInfo.createdAt     = manifest[QLatin1String("createdAt")].toString();
    preview.backupInfo.hostname      = src[QLatin1String("hostname")].toString();
    preview.backupInfo.version       = src[QLatin1String("version")].toString();
    preview.backupInfo.revision      = src[QLatin1String("revision")].toString();
    preview.backupInfo.zcode         = src[QLatin1String("zcode")].toString();
    preview.backupInfo.schemaVersion = schemaVersion;

    //-----------------------------------------------------------//
    // 7. Check hostname mismatch
    //-----------------------------------------------------------//
    const QString myHostname = loadConfig(QStringLiteral(SR_CONFIG_FILE)).system.hostname;

    if (preview.backupInfo.hostname != myHostname) {
        preview.warnings << QStringLiteral("Backup was created on '%1', current device is '%2'")
                                .arg(preview.backupInfo.hostname, myHostname);
    }

    //-----------------------------------------------------------//
    // 8. Check available items
    //-----------------------------------------------------------//
    if (files.contains(QStringLiteral("config.json"))) {
        preview.config.available = true;
        preview.config.count     = 1;
    }

    if (files.contains(QStringLiteral("devices.json"))) {
        const QJsonArray arr = QJsonDocument::fromJson(files[QStringLiteral("devices.json")]).array();
        preview.devices.available = true;
        preview.devices.count     = arr.size();
    }

    if (files.contains(QStringLiteral("registers.json"))) {
        const QJsonArray arr = QJsonDocument::fromJson(files[QStringLiteral("registers.json")]).array();
        preview.registers.available = true;
        preview.registers.count     = arr.size();
    }

    if (files.contains(QStringLiteral("users.json"))) {
        const QJsonArray arr = QJsonDocument::fromJson(files[QStringLiteral("users.json")]).array();
        preview.users.available = true;
        preview.users.count     = arr.size();
    }

    if (files.contains(QStringLiteral("hmi.json"))) {
        const QJsonObject obj = QJsonDocument::fromJson(files[QStringLiteral("hmi.json")]).object();
        const int screenCount = obj.value(QLatin1String("screens")).toArray().size();
        const int tagCount    = obj.value(QLatin1String("tags")).toArray().size();

        preview.hmi.available = (screenCount > 0 || tagCount > 0);
        preview.hmi.count     = screenCount;

        if (preview.hmi.available) {
            preview.hmi.warning = QStringLiteral(
                "Existing HMI screens and tags will be replaced (%1 screen(s), %2 tag(s))")
                .arg(screenCount).arg(tagCount);

            //-----------------------------------------------------------//
            // HMI tags resolve to registers by unifiedAddress, so restoring
            // HMI without registers drops any tag whose address is absent here.
            //-----------------------------------------------------------//
            if (tagCount > 0)
                preview.warnings << QStringLiteral(
                    "Restoring HMI without registers will drop HMI tags whose "
                    "unifiedAddress does not exist on this device");
        }
    }

    //-----------------------------------------------------------//
    // 9. Save temp files for later apply
    //-----------------------------------------------------------//
    const QString restoreId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString dir       = QStringLiteral(SR_RESTORE_TEMP_DIR "/") + restoreId;

    if (!QDir().mkpath(dir)) {
        error = QStringLiteral("Failed to create temp dir: %1").arg(dir);
        Util::Logger::error(QStringLiteral("Restore validate failed: %1").arg(error));

        return preview;
    }

    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        QFile f(dir + QLatin1Char('/') + it.key());

        if (!f.open(QIODevice::WriteOnly)) {
            error = QStringLiteral("Failed to write temp file: %1").arg(it.key());
            QDir(dir).removeRecursively();
        
            Util::Logger::error(QStringLiteral("Restore validate failed: %1").arg(error));
            return preview;
        }
        if (f.write(it.value()) != it.value().size() || !f.flush()) {
            error = QStringLiteral("Failed to write temp file: %1").arg(it.key());
            f.close();
            QDir(dir).removeRecursively();

            Util::Logger::error(QStringLiteral("Restore validate failed: %1").arg(error));
            return preview;
        }
    }

    preview.restoreId = restoreId;
    preview.valid     = true;

    Util::Logger::info(QStringLiteral(
        "Restore validated: id=%1 devices=%2 registers=%3 users=%4")
        .arg(restoreId).arg(preview.devices.count)
        .arg(preview.registers.count).arg(preview.users.count));

    return preview;
}

// ---------------------------------------------------------------------------
// public — apply
// ---------------------------------------------------------------------------
bool RestoreManager::apply(const QString &restoreId,
                           const RestoreOptions &options,
                           DataCollection::Database::DeviceDatabase *db,
                           DataCollection::Polling::PollingManager *pollingManager,
                           bool &restartRequired,
                           QString &error,
                           bool &rejected)
{
    restartRequired = false;
    rejected        = false;

    //-----------------------------------------------------------//
    // 1. Check temp dir exists
    //-----------------------------------------------------------//
    const QString dir = QStringLiteral(SR_RESTORE_TEMP_DIR "/") + restoreId;
    if (!QDir(dir).exists()) {
        error = QStringLiteral("Restore session not found or expired: %1").arg(restoreId);
        rejected = true;
        return false;
    }

    //-----------------------------------------------------------//
    // 2. Check if polling is running
    //-----------------------------------------------------------//
    if (pollingManager->isRunning()) {
        error = QStringLiteral("Stop polling before applying restore");
        return false;
    }
    
    Util::Logger::info(QStringLiteral("Restore apply started: id=%1").arg(restoreId));

    //-----------------------------------------------------------//
    // 4. Read and check every selected file before anything is
    //    changed. A missing or unreadable file stops the restore:
    //    going on with an empty list would delete the current data.
    //-----------------------------------------------------------//
    auto reject = [&](const QString &message) {
        error    = message;
        rejected = true;
        Util::Logger::error(QStringLiteral("Restore apply rejected: %1").arg(message));
        return false;
    };
    auto readDoc = [&dir](const QString &name, QJsonDocument &doc) -> bool {
        QFile f(dir + QLatin1Char('/') + name);
        if (!f.open(QIODevice::ReadOnly))
            return false;
        QJsonParseError parseError;
        doc = QJsonDocument::fromJson(f.readAll(), &parseError);
        return parseError.error == QJsonParseError::NoError;
    };

    //-----------------------------------------------------------//
    // Registers belong to devices: restoring devices replaces them
    // and their registers, so the two options go together. A backup
    // without registers.json restores devices with no registers.
    //-----------------------------------------------------------//
    const bool backupHasRegisters = QFile::exists(dir + QStringLiteral("/registers.json"));
    if (backupHasRegisters && options.devices != options.registers)
        return reject(QStringLiteral("devices and registers must be restored together"));

    QJsonDocument devicesDoc, registersDoc, usersDoc, hmiDoc, configDoc;
    if (options.devices && (!readDoc(QStringLiteral("devices.json"), devicesDoc) || !devicesDoc.isArray()))
        return reject(QStringLiteral("backup has no readable devices.json"));
    if (options.devices && devicesDoc.array().size() > SR_MAX_DEVICES)
        return reject(QStringLiteral("backup has %1 devices; this device takes at most %2")
                          .arg(devicesDoc.array().size()).arg(SR_MAX_DEVICES));
    if (options.devices && backupHasRegisters
        && (!readDoc(QStringLiteral("registers.json"), registersDoc) || !registersDoc.isArray()))
        return reject(QStringLiteral("backup has no readable registers.json"));
    if (options.users && (!readDoc(QStringLiteral("users.json"), usersDoc) || !usersDoc.isArray()))
        return reject(QStringLiteral("backup has no readable users.json"));
    if (options.hmi && (!readDoc(QStringLiteral("hmi.json"), hmiDoc) || !hmiDoc.isObject()))
        return reject(QStringLiteral("backup has no readable hmi.json"));
    if (options.config && (!readDoc(QStringLiteral("config.json"), configDoc) || !configDoc.isObject()))
        return reject(QStringLiteral("backup has no readable config.json"));

    const QJsonArray  devicesArr   = devicesDoc.array();
    const QJsonArray  registersArr = registersDoc.array();

    // Same register limit (all devices together) as adding one from the web.
    if (options.devices && registersArr.size() > SR_MAX_REGISTERS)
        return reject(QStringLiteral("backup has %1 registers; this device takes at most %2")
                          .arg(registersArr.size()).arg(SR_MAX_REGISTERS));
    const QJsonArray  usersArr     = usersDoc.array();
    const QJsonObject hmiObj       = hmiDoc.object();

    // Same HMI limits as creating screens and tags from the web.
    if (options.hmi) {
        const int screens = hmiObj.value(QLatin1String("screens")).toArray().size();
        const int tags    = hmiObj.value(QLatin1String("tags")).toArray().size();
        if (screens > Hmi::kMaxScreens)
            return reject(QStringLiteral("backup has %1 HMI screens; this device takes at most %2")
                              .arg(screens).arg(Hmi::kMaxScreens));
        if (tags > Hmi::kMaxTags)
            return reject(QStringLiteral("backup has %1 HMI tags; this device takes at most %2")
                              .arg(tags).arg(Hmi::kMaxTags));
    }

    //-----------------------------------------------------------//
    // 5. DB (devices + registers + users + hmi)
    //-----------------------------------------------------------//
    if (options.devices || options.users || options.hmi) {
        QStringList hmiWarnings;
        if (!db->restoreData(options.devices,
                             devicesArr,
                             registersArr,
                             options.users,
                             usersArr,
                             options.hmi,
                             hmiObj,
                             hmiWarnings,
                             error)) {
            Util::Logger::error(QStringLiteral("Restore DB failed: %1").arg(error));
            QDir(dir).removeRecursively();
            return false;
        }

        for (const QString &w : hmiWarnings)
            Util::Logger::warning(QStringLiteral("Restore HMI: %1").arg(w));
    }

    //-----------------------------------------------------------//
    // 6. Config restore (system, serial, modbus_server, login_security, trend).
    //    A "network" section in older backups is ignored: the OS image fixes the port addresses.
    //-----------------------------------------------------------//
    if (options.config) {
        const QJsonObject root = configDoc.object();
        // Start from the saved file, not the boot snapshot: sections the backup
        // does not carry (language, hmi; trend in backups before 2026-12-01)
        // must keep their current values.
        AppConfig cfg = loadConfig(QStringLiteral(SR_CONFIG_FILE));

        // A section whose values fail the same checks as the API keeps the
        // current values; the restore goes on and logs a warning.
        auto keepIfBad = [](const QString &section, const QString &bad) {
            if (bad.isEmpty())
                return false;
            Util::Logger::warning(QStringLiteral("Restore config: %1 kept as is (%2)").arg(section, bad));
            return true;
        };

        // system
        const QJsonObject sys = root[QLatin1String("system")].toObject();
        if (!sys.isEmpty()) {
            SysSettings next = cfg.system;
            next.hostname  = sys[QLatin1String("hostname")].toString(next.hostname);
            next.ntpServer = sys[QLatin1String("ntpServer")].toString(next.ntpServer);
            QString bad = checkHostname(next.hostname);
            if (bad.isEmpty())
                bad = checkNtpServer(next.ntpServer);
            if (!keepIfBad(QStringLiteral("system"), bad))
                cfg.system = next;
        }
        // serial
        const QJsonObject serial = root[QLatin1String("serial")].toObject();
        if (!serial.isEmpty()) {
            Rs485Config next = cfg.rs485;
            next.device   = serial[QLatin1String("device")].toString(next.device);
            next.baudRate = serial[QLatin1String("baudRate")].toInt(next.baudRate);
            next.dataBits = serial[QLatin1String("dataBits")].toInt(next.dataBits);
            next.parity   = serial[QLatin1String("parity")].toString(next.parity);
            next.stopBits = serial[QLatin1String("stopBits")].toInt(next.stopBits);
            if (!keepIfBad(QStringLiteral("serial"), checkSerialConfig(next)))
                cfg.rs485 = next;
        }
        // modbus_server
        const QJsonObject mbs = root[QLatin1String("modbus_server")].toObject();
        if (!mbs.isEmpty()) {
            ModbusServerConfig next = cfg.modbusServer;
            const int port = mbs[QLatin1String("port")].toInt(next.port);
            next.enabled = mbs[QLatin1String("enabled")].toBool(next.enabled);
            next.port    = static_cast<quint16>(port >= 1 && port <= 65535 ? port : 0);
            next.slaveId = mbs[QLatin1String("slaveId")].toInt(next.slaveId);
            if (!keepIfBad(QStringLiteral("modbus_server"), checkModbusServerConfig(next)))
                cfg.modbusServer = next;
        }
        // login_security
        const QJsonObject ls = root[QLatin1String("login_security")].toObject();
        if (!ls.isEmpty()) {
            LoginSecurityConfig next = cfg.loginSecurity;
            next.maxFailedAttempts     = ls[QLatin1String("maxFailedAttempts")].toInt(next.maxFailedAttempts);
            next.sessionTimeoutMinutes = ls[QLatin1String("sessionTimeoutMinutes")].toInt(next.sessionTimeoutMinutes);
            next.minPasswordLength     = ls[QLatin1String("minPasswordLength")].toInt(next.minPasswordLength);
            next.autoLogout            = ls[QLatin1String("autoLogout")].toBool(next.autoLogout);
            if (!keepIfBad(QStringLiteral("login_security"), checkLoginSecurity(next)))
                cfg.loginSecurity = next;
        }

        // trend
        const QJsonObject tr = root[QLatin1String("trend")].toObject();
        if (!tr.isEmpty()) {
            const TrendConfig next = trendConfigFromJson(tr);
            if (!keepIfBad(QStringLiteral("trend"), checkTrendConfig(next)))
                cfg.trend = next;
        }

        QString saveErr;
        if (!saveConfig(QStringLiteral(SR_CONFIG_FILE), cfg, saveErr)) {
            error = QStringLiteral("Restore config save failed: %1").arg(saveErr);
            Util::Logger::error(error);
            QDir(dir).removeRecursively();
            restartRequired = options.devices || options.users || options.hmi;
            return false;
        }
    }

    //-----------------------------------------------------------//
    // remove temp files after successful restore
    //-----------------------------------------------------------//
    QDir(dir).removeRecursively();

    Util::Logger::info(QStringLiteral("Restore apply completed: id=%1").arg(restoreId));
    restartRequired = true;
    return true;
}


} // namespace Maintenance
