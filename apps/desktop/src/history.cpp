#include "history.h"

#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>
#include <QVariant>

#include <stdexcept>

namespace utts::reader {

namespace {

[[noreturn]] void fail(const QString & what, const QSqlError & error) {
    throw std::runtime_error((what + QStringLiteral(": ") + error.text()).toStdString());
}

void run(QSqlQuery & query, const QString & what) {
    if (!query.exec()) fail(what, query.lastError());
}

// A QString that was never assigned is stored as NULL by the database driver, and the columns
// do not take NULL: the default voice, for one, is such a string.
QString text_of(const QString & value) { return value.isNull() ? QStringLiteral("") : value; }

HistoryEntry entry_of(const QSqlQuery & query) {
    HistoryEntry entry;
    entry.id = query.value(0).toLongLong();
    entry.created = QDateTime::fromSecsSinceEpoch(query.value(1).toLongLong(), QTimeZone::utc());
    entry.source = query.value(2).toString();
    entry.voice = query.value(3).toString();
    entry.text = query.value(4).toString();
    return entry;
}

}  // namespace

History::History(const QString & file) : connection_(QStringLiteral("history-") + QUuid::createUuid().toString(QUuid::Id128)) {
    QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection_);
    database.setDatabaseName(file);
    if (!database.open()) {
        const QSqlError error = database.lastError();
        database = QSqlDatabase();
        QSqlDatabase::removeDatabase(connection_);
        fail(QStringLiteral("cannot open the history file"), error);
    }
    // Deleted texts are overwritten in the file, not just unlinked: what the user removes from
    // the history is gone from the disk too.
    for (const char * statement : {"PRAGMA secure_delete = ON",
                                   "CREATE TABLE IF NOT EXISTS entries ("
                                   " id INTEGER PRIMARY KEY AUTOINCREMENT,"
                                   " created INTEGER NOT NULL,"
                                   " source TEXT NOT NULL,"
                                   " voice TEXT NOT NULL,"
                                   " text TEXT NOT NULL)",
                                   "CREATE INDEX IF NOT EXISTS entries_created ON entries (created)"}) {
        QSqlQuery query(database);
        if (!query.exec(QString::fromLatin1(statement))) fail(QStringLiteral("cannot prepare the history file"), query.lastError());
    }
}

History::~History() {
    {
        QSqlDatabase database = QSqlDatabase::database(connection_, false);
        if (database.isValid()) database.close();
    }
    QSqlDatabase::removeDatabase(connection_);
}

qint64 History::add(const QString & text, const QString & voice, const QString & source, const QDateTime & when) {
    QSqlDatabase database = QSqlDatabase::database(connection_);
    const qint64 seconds = when.toSecsSinceEpoch();
    {
        QSqlQuery newest(database);
        newest.prepare(QStringLiteral("SELECT id, text FROM entries ORDER BY created DESC, id DESC LIMIT 1"));
        run(newest, QStringLiteral("cannot read the history"));
        if (newest.next() && newest.value(1).toString() == text) {
            const qint64 id = newest.value(0).toLongLong();
            QSqlQuery update(database);
            update.prepare(QStringLiteral("UPDATE entries SET created = ?, voice = ?, source = ? WHERE id = ?"));
            update.addBindValue(seconds);
            update.addBindValue(text_of(voice));
            update.addBindValue(text_of(source));
            update.addBindValue(id);
            run(update, QStringLiteral("cannot update the history"));
            return id;
        }
    }
    QSqlQuery insert(database);
    insert.prepare(QStringLiteral("INSERT INTO entries (created, source, voice, text) VALUES (?, ?, ?, ?)"));
    insert.addBindValue(seconds);
    insert.addBindValue(text_of(source));
    insert.addBindValue(text_of(voice));
    insert.addBindValue(text_of(text));
    run(insert, QStringLiteral("cannot write to the history"));
    return insert.lastInsertId().toLongLong();
}

QList<HistoryEntry> History::list(const QString & filter, int limit) const {
    QSqlQuery query(QSqlDatabase::database(connection_));
    query.setForwardOnly(true);
    query.prepare(QStringLiteral("SELECT id, created, source, voice, text FROM entries ORDER BY created DESC, id DESC"));
    run(query, QStringLiteral("cannot read the history"));
    // Filtered here and not in SQL: SQLite only folds the case of ASCII letters.
    QList<HistoryEntry> entries;
    while (entries.size() < limit && query.next()) {
        HistoryEntry entry = entry_of(query);
        if (filter.isEmpty() || entry.text.contains(filter, Qt::CaseInsensitive)) entries.append(std::move(entry));
    }
    return entries;
}

std::optional<HistoryEntry> History::get(qint64 id) const {
    QSqlQuery query(QSqlDatabase::database(connection_));
    query.prepare(QStringLiteral("SELECT id, created, source, voice, text FROM entries WHERE id = ?"));
    query.addBindValue(id);
    run(query, QStringLiteral("cannot read the history"));
    if (!query.next()) return std::nullopt;
    return entry_of(query);
}

void History::remove(qint64 id) {
    QSqlQuery query(QSqlDatabase::database(connection_));
    query.prepare(QStringLiteral("DELETE FROM entries WHERE id = ?"));
    query.addBindValue(id);
    run(query, QStringLiteral("cannot delete from the history"));
}

void History::clear() {
    QSqlDatabase database = QSqlDatabase::database(connection_);
    QSqlQuery query(database);
    query.prepare(QStringLiteral("DELETE FROM entries"));
    run(query, QStringLiteral("cannot clear the history"));
    QSqlQuery vacuum(database);
    vacuum.exec(QStringLiteral("VACUUM"));  // gives the space back; the texts are already overwritten
}

int History::prune(int days, const QDateTime & now) {
    if (days <= 0) return 0;
    QSqlQuery query(QSqlDatabase::database(connection_));
    query.prepare(QStringLiteral("DELETE FROM entries WHERE created < ?"));
    query.addBindValue(now.addDays(-days).toSecsSinceEpoch());
    run(query, QStringLiteral("cannot prune the history"));
    return query.numRowsAffected();
}

int History::count() const {
    QSqlQuery query(QSqlDatabase::database(connection_));
    query.prepare(QStringLiteral("SELECT count(*) FROM entries"));
    run(query, QStringLiteral("cannot read the history"));
    return query.next() ? query.value(0).toInt() : 0;
}

}  // namespace utts::reader
