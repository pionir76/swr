#include "Logger.h"

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QFileInfo>
#include <QDir>
#include <QDebug>

namespace Util {

Logger *Logger::s_instance = nullptr;

// ── Construction ─────────────────────────────────────────────────────────────

Logger::Logger(const QString &dbPath, bool printToDebug, int maxLines)
    : m_dbPath(dbPath)
    , m_printToDebug(printToDebug)
    , m_maxLogRows(qMax(1, maxLines))
{
}

bool Logger::initialize(const QString &dbPath, bool printToDebug, int maxLines)
{
    if (s_instance)
        return false;

    QFileInfo fileInfo(dbPath);
    QDir().mkpath(fileInfo.absolutePath());

    s_instance = new Logger(dbPath, printToDebug, maxLines);
    s_instance->start();
    return true;
}

void Logger::shutdown()
{
    if (!s_instance)
        return;

    s_instance->m_running = false;
    s_instance->wait();
    delete s_instance;
    s_instance = nullptr;
}

// ── Writer thread ─────────────────────────────────────────────────────────────

void Logger::run()
{
    m_connName = QStringLiteral("logger_writer_%1").arg(quintptr(currentThreadId()));

    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connName);
        db.setDatabaseName(m_dbPath);

        if (!db.open()) {
            qWarning("Logger: failed to open DB: %s", qPrintable(db.lastError().text()));
            QSqlDatabase::removeDatabase(m_connName);
            return;
        }

        QSqlQuery pragma(db);
        pragma.exec(QStringLiteral("PRAGMA journal_mode = WAL"));
        pragma.exec(QStringLiteral("PRAGMA busy_timeout = 5000"));

        QSqlQuery create(db);
        create.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS logs ("
            "  id        INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  timestamp TEXT    NOT NULL,"
            "  level     TEXT    NOT NULL,"
            "  message   TEXT    NOT NULL"
            ")"
        ));

        if (create.exec(QStringLiteral("SELECT COUNT(*) FROM logs")) && create.next())
            m_rowCount = create.value(0).toLongLong();

        // `create` lives as long as this thread; without finish() the unfinished SELECT
        // pins a read snapshot and WAL checkpoints can never complete.
        create.finish();

        m_running = true;

        while (m_running) {
            msleep(500);
            drain(db);
        }

        drain(db);  // flush remaining entries before exit
        db.close();
    }

    QSqlDatabase::removeDatabase(m_connName);
}

void Logger::drain(QSqlDatabase &db)
{
    QList<QueueEntry> batch;
    int dropped = 0;
    {
        QMutexLocker locker(&m_mutex);
        batch.reserve(m_queue.size() + 1);
        while (!m_queue.isEmpty())
            batch.append(m_queue.dequeue());
        dropped = m_dropped;
        m_dropped = 0;
    }
    if (dropped > 0)
        batch.append({QDateTime::currentDateTime(), LogLevel::Warn,
                      QStringLiteral("%1 log entries were discarded because the log queue was full")
                          .arg(dropped)});
    if (batch.isEmpty())
        return;

    db.transaction();
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "INSERT INTO logs (timestamp, level, message) VALUES (?, ?, ?)"
    ));
    for (const QueueEntry &e : batch) {
        const QString ts = e.timestamp.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        q.addBindValue(ts);
        q.addBindValue(logLevelToString(e.level));
        q.addBindValue(e.message);
        q.exec();
        ++m_rowCount;
    }
    trimIfNeeded(db);  // same transaction: one flash sync per batch
    db.commit();
}

void Logger::trimIfNeeded(QSqlDatabase &db)
{
    if (m_rowCount <= m_maxLogRows)
        return;

    // Delete by id threshold through the primary key; "NOT IN (... ORDER BY id
    // DESC LIMIT n)" sorted every id on each batch once the table was full.
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "DELETE FROM logs WHERE id <= (SELECT MAX(id) FROM logs) - ?"
    ));
    q.addBindValue(m_maxLogRows);
    if (q.exec())
        m_rowCount = m_maxLogRows;  // ids are contiguous; an id gap only leaves fewer rows
}

// ── Public static API ─────────────────────────────────────────────────────────

void Logger::pushEntry(const QueueEntry &entry)
{
    if (m_printToDebug) {
        const QString line = QStringLiteral("%1\t%2: %3")
            .arg(entry.timestamp.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                 logLevelToString(entry.level),
                 entry.message);
        qDebug().noquote() << line;
    }

    QMutexLocker locker(&m_mutex);
    // Keep the newest entries: drop the oldest when the writer cannot keep up.
    if (m_queue.size() >= kMaxQueued) {
        m_queue.dequeue();
        ++m_dropped;
    }
    m_queue.enqueue(entry);
}

void Logger::log(const QString &message, LogLevel level)
{
    if (!s_instance) {
        qDebug().noquote() << logLevelToString(level) << ":" << message;
        return;
    }
    s_instance->pushEntry({QDateTime::currentDateTime(), level, message});
}

void Logger::info(const QString &message)    { log(message, LogLevel::Info);  }
void Logger::warning(const QString &message) { log(message, LogLevel::Warn);  }
void Logger::error(const QString &message)   { log(message, LogLevel::Error); }

int Logger::maxLogRows()
{
    return s_instance ? s_instance->m_maxLogRows : 0;
}

// ── Query bounds ─────────────────────────────────────────────────────────────
// Timestamps are stored as "yyyy-MM-dd HH:mm:ss" and compared as text.
// A bound may come as a date, "yyyy-MM-ddTHH:mm" or "yyyy-MM-ddTHH:mm:ss":
// the 'T' becomes a space, and an upper bound without seconds or time
// covers the rest of that minute or day (to=2026-12-01 includes that day).
static QString timestampBound(const QString &value, bool upper)
{
    if (value.isEmpty())
        return value;
    QString v = value;
    if (v.size() > 10 && v.at(10) == QLatin1Char('T'))
        v[10] = QLatin1Char(' ');
    if (upper) {
        if (v.size() == 10)
            v += QStringLiteral(" 23:59:59");
        else if (v.size() == 16)
            v += QStringLiteral(":59");
    }
    return v;
}

// ── fetch() — opens a per-calling-thread read connection ────────────────────

static QSqlDatabase openFetchConnection(const QString &dbPath, QString &error)
{
    const QString connName = QStringLiteral("logger_fetch_%1")
        .arg(quintptr(QThread::currentThreadId()));

    if (QSqlDatabase::contains(connName)) {
        QSqlDatabase db = QSqlDatabase::database(connName);
        if (!db.isOpen()) db.open();
        return db;
    }

    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
    db.setDatabaseName(dbPath);
    if (!db.open()) {
        error = db.lastError().text();
        QSqlDatabase::removeDatabase(connName);
        return {};
    }
    return db;
}

// WHERE clause and its bindings for a Query
static QString whereClause(const Logger::Query &query)
{
    QString sql = QStringLiteral(" WHERE 1=1");
    if (!query.levels.isEmpty()) {
        QStringList marks;
        for (int i = 0; i < query.levels.size(); ++i)
            marks << QStringLiteral(":level%1").arg(i);
        sql += QStringLiteral(" AND level IN (%1)").arg(marks.join(QLatin1Char(',')));
    }
    if (!query.from.isEmpty())  sql += QStringLiteral(" AND timestamp >= :from");
    if (!query.to.isEmpty())    sql += QStringLiteral(" AND timestamp <= :to");
    if (query.afterId >= 0)     sql += QStringLiteral(" AND id > :afterId");
    return sql;
}

static void bindQuery(QSqlQuery &q, const Logger::Query &query)
{
    for (int i = 0; i < query.levels.size(); ++i)
        q.bindValue(QStringLiteral(":level%1").arg(i), logLevelToString(query.levels.at(i)));
    if (!query.from.isEmpty())  q.bindValue(QStringLiteral(":from"), timestampBound(query.from, false));
    if (!query.to.isEmpty())    q.bindValue(QStringLiteral(":to"),   timestampBound(query.to, true));
    if (query.afterId >= 0)     q.bindValue(QStringLiteral(":afterId"), query.afterId);
}

QList<LogEntry> Logger::fetch(const Query &query, int limit, int offset, QString &error)
{
    if (!s_instance) {
        error = QStringLiteral("Logger is not initialized.");
        return {};
    }

    QSqlDatabase db = openFetchConnection(s_instance->m_dbPath, error);
    if (!db.isValid()) return {};

    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT id, timestamp, level, message FROM logs")
              + whereClause(query)
              + QStringLiteral(" ORDER BY id DESC LIMIT :limit OFFSET :offset"));
    bindQuery(q, query);
    q.bindValue(QStringLiteral(":limit"),  qMax(1, limit));
    q.bindValue(QStringLiteral(":offset"), qMax(0, offset));

    if (!q.exec()) {
        error = q.lastError().text();
        return {};
    }

    QList<LogEntry> result;
    while (q.next()) {
        LogEntry entry;
        entry.id        = q.value(0).toLongLong();

        // stored as "yyyy-MM-dd HH:mm:ss"; QDateTime parsing costs ~40ms per row on this CPU
        QString ts = q.value(1).toString();
        if (ts.size() > 10)
            ts[10] = QLatin1Char('T');
        entry.timestamp = ts;
        entry.level     = logLevelFromString(q.value(2).toString());
        entry.message   = q.value(3).toString();
        result.append(entry);
    }
    return result;
}

qint64 Logger::count(const Query &query, QString &error)
{
    if (!s_instance) {
        error = QStringLiteral("Logger is not initialized.");
        return 0;
    }

    QSqlDatabase db = openFetchConnection(s_instance->m_dbPath, error);
    if (!db.isValid()) return 0;

    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT COUNT(*) FROM logs") + whereClause(query));
    bindQuery(q, query);

    if (!q.exec() || !q.next()) {
        error = q.lastError().text();
        return 0;
    }
    return q.value(0).toLongLong();
}

bool Logger::clearAll(QString &error)
{
    if (!s_instance) {
        error = QStringLiteral("Logger not initialized");
        return false;
    }

    QSqlDatabase db = openFetchConnection(s_instance->m_dbPath, error);
    if (!db.isValid()) return false;

    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("DELETE FROM logs"))) {
        error = q.lastError().text();
        return false;
    }

    s_instance->m_rowCount = 0;
    return true;
}

} // namespace Util
