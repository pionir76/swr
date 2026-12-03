#include "FirmwareUpdate.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStorageInfo>

#include <unistd.h>

#include "../utils/Logger.h"

namespace Maintenance::Firmware {

namespace {

// Same paths as TM2KMF-STD (meta-tm2kmf-std tm2kmf-std-update.sh).
const QString kDir     = QStringLiteral("/etc/firmware");
const QString kScript  = QStringLiteral("/etc/firmware/firmware-rst.sh");
const QString kFlag    = QStringLiteral("/etc/firmware-rst.flg");
const QString kLast    = QStringLiteral("/home/root/update/last-result");
const QString kLog     = QStringLiteral("/home/root/update/update.log");

// swr's own files
const QString kUpload  = QStringLiteral("/var/lib/swr/firmware-upload.tar");
const QString kSeen    = QStringLiteral("/var/lib/swr/firmware-last-result-seen");

constexpr qint64 kSpareBytes = 16LL * 1024 * 1024;

QList<FileEntry> listDir()
{
    QList<FileEntry> files;
    const QFileInfoList infos = QDir(kDir).entryInfoList(
        QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &fi : infos)
        files.append({ fi.fileName(), fi.size() });
    return files;
}

bool runTar(const QStringList &args, int timeoutMs, QByteArray &out, QString &err)
{
    QProcess tar;
    tar.start(QStringLiteral("tar"), args);   // no shell: arguments as a list
    const bool ok = tar.waitForFinished(timeoutMs)
                 && tar.exitStatus() == QProcess::NormalExit && tar.exitCode() == 0;
    out = tar.readAllStandardOutput();
    err = QString::fromLocal8Bit(tar.readAllStandardError()).trimmed();
    if (!ok && err.isEmpty())
        err = tar.errorString();
    return ok;
}

QString readFirstLine(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readLine()).trimmed();
}

} // namespace

bool stagePackage(const QByteArray &data, QList<FileEntry> &files, QString &error, int &httpStatus)
{
    httpStatus = 400;

    if (data.isEmpty()) {
        error = QStringLiteral("Empty file");
        return false;
    }
    if (data.size() > kMaxPackageBytes) {
        error = QStringLiteral("Package larger than 64 MB");
        httpStatus = 413;
        return false;
    }
    // A tar is at least one 512-byte header; gzip and zip are named plainly
    // because "zip it and rename to .hex" is the usual mistake.
    if (data.size() < 512 || data.startsWith("\x1f\x8b") || data.startsWith("PK\x03\x04")) {
        error = QStringLiteral("Not a tar file (zip and gzip are not accepted)");
        return false;
    }

    // The upload copy and the extracted files are both on the root partition.
    QStorageInfo storage(QStringLiteral("/etc"));
    if (storage.isValid() && storage.bytesAvailable() < 2 * data.size() + kSpareBytes) {
        error = QStringLiteral("Not enough storage for the package");
        httpStatus = 507;
        return false;
    }

    {
        QFile f(kUpload);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(data) != data.size()) {
            error = QStringLiteral("Cannot extract the package: cannot save the upload (%1)").arg(f.errorString());
            httpStatus = 500;
            QFile::remove(kUpload);
            return false;
        }
    }

    auto fail = [&](const QString &message, int status) {
        QFile::remove(kUpload);
        error = message;
        httpStatus = status;
        return false;
    };

    //-----------------------------------------------------------//
    // List first: the package must be flat (TM2KMF: "no folders"),
    // which also keeps every file inside /etc/firmware. "./name"
    // entries from `tar -cf x.hex .` are taken as "name".
    //-----------------------------------------------------------//
    QByteArray listing;
    QString tarErr;
    if (!runTar({ QStringLiteral("-tf"), kUpload }, 60000, listing, tarErr))
        return fail(QStringLiteral("Not a tar file (zip and gzip are not accepted)"), 400);

    bool hasScript = false;
    int  entries   = 0;
    for (QString name : QString::fromUtf8(listing).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        name = name.trimmed();
        if (name == QLatin1String(".") || name == QLatin1String("./"))
            continue;
        if (name.startsWith(QLatin1String("./")))
            name = name.mid(2);
        if (name.isEmpty() || name.contains(QLatin1Char('/')) || name == QLatin1String(".."))
            return fail(QStringLiteral("The package must be a flat tar without folders: %1").arg(name), 400);
        ++entries;
        if (name == QLatin1String("firmware-rst.sh"))
            hasScript = true;
    }
    if (entries == 0 || !hasScript)
        return fail(QStringLiteral("firmware-rst.sh is missing in the package"), 400);

    //-----------------------------------------------------------//
    // Extract into an emptied /etc/firmware, files owned by root.
    //-----------------------------------------------------------//
    clearStaged();
    QDir().mkpath(kDir);
    QByteArray ignored;
    if (!runTar({ QStringLiteral("--no-same-owner"), QStringLiteral("-xf"), kUpload,
                  QStringLiteral("-C"), kDir }, 120000, ignored, tarErr)) {
        clearStaged();
        return fail(QStringLiteral("Cannot extract the package: %1").arg(tarErr), 500);
    }

    QFile::remove(kUpload);
    ::sync();
    files = listDir();
    return true;
}

QList<FileEntry> stagedFiles()
{
    return QFile::exists(kScript) ? listDir() : QList<FileEntry>{};
}

void clearStaged()
{
    QDir dir(kDir);
    if (!dir.exists())
        return;
    const QFileInfoList infos = dir.entryInfoList(
        QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QFileInfo &fi : infos) {
        if (fi.isDir() && !fi.isSymLink())
            QDir(fi.absoluteFilePath()).removeRecursively();
        else
            QFile::remove(fi.absoluteFilePath());
    }
    ::sync();
}

bool updateSupported()
{
    return QFile::exists(kFlag);
}

bool pending()
{
    return readFirstLine(kFlag) == QLatin1String("1");
}

bool markForApply(QString &error)
{
    if (!QFile::exists(kScript)) {
        error = QStringLiteral("No update package uploaded");
        return false;
    }
    if (!updateSupported()) {
        error = QStringLiteral("This image does not support web update");
        return false;
    }

    QFile f(kFlag);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write("1\n") != 2 || !f.flush()) {
        error = QStringLiteral("Cannot write %1: %2").arg(kFlag, f.errorString());
        return false;
    }
    ::fsync(f.handle());
    f.close();
    ::sync();
    return true;
}

LastResult lastResult()
{
    // "<date> <time> <result> <detail...>" (update script, finish())
    LastResult r;
    const QString line = readFirstLine(kLast);
    const QStringList parts = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (parts.size() < 3)
        return r;
    r.valid  = true;
    r.time   = parts.at(0) + QLatin1Char(' ') + parts.at(1);
    r.result = parts.at(2);
    r.detail = parts.mid(3).join(QLatin1Char(' '));
    return r;
}

QString logTail(int maxBytes)
{
    QFile f(kLog);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const qint64 size = f.size();
    if (size > maxBytes)
        f.seek(size - maxBytes);
    QByteArray tail = f.readAll();
    if (size > maxBytes) {
        const int nl = tail.indexOf('\n');
        if (nl >= 0)
            tail = tail.mid(nl + 1);   // start at a whole line
    }
    return QString::fromUtf8(tail);
}

void startupHousekeeping()
{
    // Report a result once: the last line seen is kept in kSeen.
    const QString line = readFirstLine(kLast);
    if (!line.isEmpty() && line != readFirstLine(kSeen)) {
        const LastResult r = lastResult();
        const QString msg = QStringLiteral("Firmware update result: %1 %2 (%3)").arg(r.result, r.detail, r.time);
        if (r.result == QLatin1String("ok"))
            Util::Logger::info(msg);
        else
            Util::Logger::error(msg);

        QFile seen(kSeen);
        if (seen.open(QIODevice::WriteOnly | QIODevice::Truncate))
            seen.write(line.toUtf8() + '\n');
    }

    // Files left by an applied package (its script is gone, nothing pending).
    if (!pending() && !QFile::exists(kScript)) {
        const int left = listDir().size();
        if (left > 0) {
            clearStaged();
            Util::Logger::info(QStringLiteral("Removed %1 file(s) left in %2 by the applied firmware update")
                                   .arg(left).arg(kDir));
        }
    }
}

} // namespace Maintenance::Firmware
