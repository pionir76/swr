#pragma once

#include <QList>
#include <QString>

//---------------------------------------------------------------------------//
// Web firmware update, the TM2KMF-STD "hex" way (2026-12-03, user decision):
// same paths and file names, no signature, model check or rollback.
//
//   1. The web uploads a .hex = uncompressed flat tar holding firmware-rst.sh
//      and the files it copies. stagePackage() checks it and extracts it to
//      /etc/firmware/ (emptied first).
//   2. markForApply() writes 1 to /etc/firmware-rst.flg; the caller reboots.
//   3. While booting, before swr and lighttpd, the image's swr-update.service
//      runs /etc/firmware/firmware-rst.sh once as root, sets the flag back to
//      0 and writes /home/root/update/{last-result,update.log}
//      (meta-swr, copied from meta-tm2kmf-std tm2kmf-std-update.sh).
//   4. swr starts with the new files; startupHousekeeping() logs the result.
//---------------------------------------------------------------------------//
namespace Maintenance::Firmware {

constexpr qint64 kMaxPackageBytes = 64LL * 1024 * 1024;   // = lighttpd server.max-request-size

struct FileEntry {
    QString name;
    qint64  size = 0;
};

struct LastResult {
    bool    valid = false;
    QString time;      // "yyyy-MM-dd HH:mm:ss" as the update script wrote it
    QString result;    // ok | fail | rebooted | interrupted | no-script
    QString detail;
};

// Checks and extracts an uploaded package. On failure httpStatus is the
// status to answer with (400, 413, 500, 507) and nothing stays staged.
bool stagePackage(const QByteArray &data, QList<FileEntry> &files, QString &error, int &httpStatus);

// Files waiting to be applied (empty when no firmware-rst.sh is staged).
QList<FileEntry> stagedFiles();
void clearStaged();

bool updateSupported();   // the image has the update service (flag file exists)
bool pending();           // flag is 1 (marked, not yet applied)

// Marks the staged package for the next boot. The caller reboots.
bool markForApply(QString &error);

LastResult lastResult();
QString logTail(int maxBytes);

// At start-up: logs a result not reported yet, and removes package files
// left behind by an applied update (the update script deletes only
// firmware-rst.sh, so they would keep taking eMMC space).
void startupHousekeeping();

} // namespace Maintenance::Firmware
