#include "TrendFileRecorder.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>
#include <cmath>
#include <cstdlib>
#include "../data_collection/model/UnifiedRegister.h"
#include "../utils/Logger.h"

namespace TrendHandler {

// Free space kept on the trend storage: below kCleanFreeRatio the oldest
// files are deleted; below kStopFreeRatio with nothing left to delete,
// recording stops so the rest of the system can still write.
static constexpr double kCleanFreeRatio = 0.10;
static constexpr double kStopFreeRatio  = 0.05;
static constexpr qint64 kSpaceCheckMs   = 60 * 1000;

// Present while recording is on by the user's choice (see resumeAfterRestart).
static QString resumeMarkPath()
{
    return QFileInfo(QStringLiteral(SR_DB_FILE)).absolutePath()
         + QStringLiteral("/trend_recording");
}

TrendFileRecorder::TrendFileRecorder(DataCollection::Store::RegisterTable *regTable,
                                     QObject *parent)
    : QObject(parent)
    , m_regTable(regTable)
{
    connect(&m_timer, &QTimer::timeout, this, &TrendFileRecorder::onTimer);
}

// ---------------------------------------------------------------------------
// start
// ---------------------------------------------------------------------------
bool TrendFileRecorder::start(const TrendConfig &config, QString &error)
{
    if (m_recording) {
        error = QStringLiteral("Already recording");
        return false;
    }

    if (config.channels.isEmpty()) {
        error = QStringLiteral("No channels configured");
        return false;
    }

    const QString dir = QStringLiteral(SR_TFILE_DIR);
    if (!QDir().mkpath(dir)) {
        error = QStringLiteral("Failed to create directory: %1").arg(dir);
        return false;
    }

    m_writerConfig = TndWriterConfig{};
    buildWriterConfig(config, m_writerConfig);
    if (!openNewFile(error))
        return false;

    m_channelIds.clear();
    m_channelSigned.clear();
    const int chCnt = qMin(config.channels.size(), 16);  // guard: never exceed values[16]
    for (int i = 0; i < chCnt; ++i) {
        m_channelIds.append(config.channels[i].regId);
        m_channelSigned.append(config.channels[i].isSigned);
    }

    m_freq      = config.sampleIntervalSec;
    m_recording = true;

    m_timer.start(m_freq * 1000);
    setResumeMark(true);

    Util::Logger::info(QStringLiteral("TrendFileRecorder started: %1 (freq=%2s, channels=%3)")
                           .arg(m_filename).arg(m_freq).arg(m_channelIds.size()));

    // Make room now rather than a minute into the file.
    if (!ensureFreeSpace()) {
        stopWithError(QStringLiteral("TrendFileRecorder: storage is full, recording stopped."));
        error = QStringLiteral("Storage is full");
        return false;
    }
    m_spaceCheck.start();
    return true;
}

// ---------------------------------------------------------------------------
// openNewFile — a new yyMMdd_HHmmss.tnd with m_writerConfig, for start()
// and for going on past the file size limit.
// ---------------------------------------------------------------------------
bool TrendFileRecorder::openNewFile(QString &error)
{
    // open() must use the same 'now' so filename and STIME header match exactly
    const QDateTime now  = QDateTime::currentDateTime();
    const QString   name = now.toString(QStringLiteral("yyMMdd_HHmmss")) + QStringLiteral(".tnd");
    const QString   path = QStringLiteral(SR_TFILE_DIR "/") + name;

    // Never overwrite a recorded file (a new file within the same second).
    if (QFile::exists(path)) {
        error = QStringLiteral("File already exists: %1").arg(name);
        return false;
    }
    if (!m_writer.open(path, m_writerConfig, now, error))
        return false;

    m_filename  = name;
    m_startTime = now;
    return true;
}

// ---------------------------------------------------------------------------
// continueInNewFile — the open file is full: recording goes on in a new
// file, starting with the record that did not fit.
// ---------------------------------------------------------------------------
void TrendFileRecorder::continueInNewFile(const quint16 values[16])
{
    const QString fullFile = m_filename;
    m_writer.close();

    QString err;
    if (!openNewFile(err) || !m_writer.appendRecord(values, err)) {
        stopWithError(QStringLiteral("TrendFileRecorder: %1 is full and no new file could be "
                                     "started, recording stopped: %2").arg(fullFile, err));
        return;
    }
    Util::Logger::info(QStringLiteral("Trend file %1 reached %2 bytes; recording continues in %3")
                           .arg(fullFile).arg(TrendFileWriter::kMaxFileSize).arg(m_filename));
}

// ---------------------------------------------------------------------------
// stop
// ---------------------------------------------------------------------------
void TrendFileRecorder::stop()
{
    if (!m_recording)
        return;

    m_timer.stop();
    m_lastRecordCount = m_writer.recordCount();
    m_lastFileSize    = m_writer.fileSize();
    m_writer.close();
    m_recording = false;

    Util::Logger::info(QStringLiteral("TrendFileRecorder stopped: %1 (records=%2)")
                           .arg(m_filename).arg(m_lastRecordCount));
}

void TrendFileRecorder::stopByUser()
{
    stop();
    setResumeMark(false);
}

void TrendFileRecorder::stopWithError(const QString &message)
{
    stop();
    setResumeMark(false);
    Util::Logger::error(message);
}

// ---------------------------------------------------------------------------
// resumeAfterRestart — recording that was on when the process ended
// continues in a new file.
// ---------------------------------------------------------------------------
void TrendFileRecorder::resumeAfterRestart(const TrendConfig &config)
{
    if (!QFile::exists(resumeMarkPath()))
        return;

    QString error;
    if (start(config, error)) {
        Util::Logger::info(QStringLiteral("Trend recording resumed after restart: %1").arg(m_filename));
    } else {
        setResumeMark(false);
        Util::Logger::error(QStringLiteral("Trend recording not resumed after restart: %1").arg(error));
    }
}

void TrendFileRecorder::setResumeMark(bool on)
{
    const QString path = resumeMarkPath();
    if (!on) {
        QFile::remove(path);
        return;
    }
    if (QFile::exists(path))
        return;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        Util::Logger::warning(QStringLiteral("TrendFileRecorder: cannot write %1: %2")
                                  .arg(path, f.errorString()));
}

// ---------------------------------------------------------------------------
// ensureFreeSpace — deletes the oldest trend files (never the open one)
// while free space is below kCleanFreeRatio.
// ---------------------------------------------------------------------------
bool TrendFileRecorder::ensureFreeSpace()
{
    QStorageInfo storage(QStringLiteral(SR_TFILE_DIR));
    auto freeRatio = [&storage]() {
        storage.refresh();
        const qint64 total = storage.bytesTotal();
        return total > 0 ? double(storage.bytesAvailable()) / double(total) : 1.0;
    };

    double ratio = freeRatio();
    if (ratio >= kCleanFreeRatio)
        return true;

    // Names are yyMMdd_HHmmss.tnd, so name order is recording order
    // even if the clock was changed since.
    const QFileInfoList files = QDir(QStringLiteral(SR_TFILE_DIR))
        .entryInfoList({QStringLiteral("*.tnd")}, QDir::Files, QDir::Name);

    for (const QFileInfo &fi : files) {
        if (ratio >= kCleanFreeRatio)
            break;
        if (m_recording && fi.fileName() == m_filename)
            continue;
        const qint64 size = fi.size();   // read before the file is gone
        if (QFile::remove(fi.absoluteFilePath()))
            Util::Logger::warning(QStringLiteral("Trend file deleted to free storage: %1 (%2 bytes)")
                                      .arg(fi.fileName()).arg(size));
        ratio = freeRatio();
    }
    return ratio >= kStopFreeRatio;
}

// ---------------------------------------------------------------------------
// status
// ---------------------------------------------------------------------------
TrendFileRecorder::Status TrendFileRecorder::status() const
{
    Status s;
    s.recording   = m_recording;
    s.filename    = m_filename;
    s.elapsedSec  = m_recording ? m_startTime.secsTo(QDateTime::currentDateTime()) : 0;
    s.fileSize    = m_recording ? m_writer.fileSize() : m_lastFileSize;
    s.recordCount = m_recording ? m_writer.recordCount() : m_lastRecordCount;
    s.freq        = m_freq;
    return s;
}

// ---------------------------------------------------------------------------
// onTimer
// ---------------------------------------------------------------------------
void TrendFileRecorder::onTimer()
{
    using RT = DataCollection::Model::RegisterType;

    quint16 values[16] = {};
#ifndef SR_TREND_DEV_TESTDATA
    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
#endif

    for (int i = 0; i < m_channelIds.size(); ++i) {
#ifdef SR_TREND_DEV_TESTDATA
        const qint64 ts = QDateTime::currentSecsSinceEpoch();
        const double base = 30000.0 + i * 1000.0;
        const double amp  = 25000.0 - i * 500.0;
        const double freq = 0.002   + i * 0.0003;
        values[i] = static_cast<quint16>(base + amp * std::sin(freq * ts + i));
#else
        // A value the HMI would show as bad (nothing read within 3 polling
        // intervals, or never) is written as the no-value marker, not 0.
        const DataCollection::Model::RegisterState st = m_regTable->state(m_channelIds[i]);
        if (DataCollection::Model::computeQuality(st, nowUtc) == DataCollection::Model::DataQuality::Bad) {
            values[i] = m_channelSigned.value(i) ? TrendFileWriter::kNoValueSigned
                                                 : TrendFileWriter::kNoValueUnsigned;
            continue;
        }
        if (st.config.type == RT::Coil || st.config.type == RT::DiscreteInput)
            values[i] = (!st.rawCoils.isEmpty() && st.rawCoils[0]) ? 1 : 0;
        else
            values[i] = st.rawRegisters.isEmpty() ? 0 : st.rawRegisters[0];
#endif
    }

    QString err;
    if (!m_writer.appendRecord(values, err)) {
        if (err == QLatin1String("capacity_exceeded"))
            continueInNewFile(values);
        else
            stopWithError(QStringLiteral("TrendFileRecorder: write error, recording stopped: %1").arg(err));
        return;
    }

    if (m_spaceCheck.elapsed() >= kSpaceCheckMs) {
        m_spaceCheck.restart();
        if (!ensureFreeSpace())
            stopWithError(QStringLiteral("TrendFileRecorder: storage is full, recording stopped."));
    }
}

// ---------------------------------------------------------------------------
// buildWriterConfig
// ---------------------------------------------------------------------------
void TrendFileRecorder::buildWriterConfig(const TrendConfig &config, TndWriterConfig &out) const
{
    out.chCnt = static_cast<quint8>(qMin(config.channels.size(), 16));
    out.freq  = static_cast<quint16>(config.sampleIntervalSec);
    out.zcode = static_cast<quint8>(std::atoi(SR_ZCODE));
    out.fver  = static_cast<quint8>(std::atoi(SR_VERSION));

    for (int i = 0; i < out.chCnt; ++i) {
        const TrendChannelConfig &src = config.channels[i];
        TndChannelInfo &dst = out.channels[i];

        const QByteArray tag = src.tag.left(16).toLatin1().leftJustified(16, '\0', true);
        memcpy(dst.chtag, tag.constData(), 16);

        dst.inrh     = src.maxValue;
        dst.inrl     = src.minValue;
        dst.dotpos   = scaleToDotpos(src.scale);
        dst.isSigned = src.isSigned ? 1 : 0;

        const QByteArray unit = src.unit.toLatin1().leftJustified(4, '\0', true);
        memcpy(dst.unit, unit.constData(), 4);
    }
}

// ---------------------------------------------------------------------------
// scaleToDotpos
// scale=1.0 → 0, scale=0.1 → 1, scale=0.01 → 2
// ---------------------------------------------------------------------------
quint8 TrendFileRecorder::scaleToDotpos(double scale)
{
    if (scale <= 0.0 || scale >= 1.0)
        return 0;
    quint8 dp = 0;
    double s = scale;
    while (s < 1.0 && dp < 4) { s *= 10.0; ++dp; }
    return dp;
}

} // namespace TrendHandler
