// The texts that were read, in a SQLite file in the application's data directory. Nothing is
// written unless the user keeps the history turned on; the caller decides that.
#pragma once

#include <QDateTime>
#include <QList>
#include <QString>

#include <optional>

namespace utts::reader {

struct HistoryEntry {
    qint64 id = 0;
    QDateTime created;
    QString source;  // "selection", "clipboard", "file", "window"
    QString voice;
    QString text;
};

class History {
public:
    // Opens the file, creating it when needed. Throws std::runtime_error when that fails.
    explicit History(const QString & file);
    ~History();
    History(const History &) = delete;
    History & operator=(const History &) = delete;

    // Records a reading and returns its id. Reading the newest entry again only renews its date.
    qint64 add(const QString & text, const QString & voice, const QString & source,
               const QDateTime & when = QDateTime::currentDateTimeUtc());
    // Newest first. `filter` keeps the entries whose text contains it, ignoring case.
    QList<HistoryEntry> list(const QString & filter = {}, int limit = 500) const;
    std::optional<HistoryEntry> get(qint64 id) const;
    void remove(qint64 id);
    void clear();
    // Deletes the entries older than `days` days and returns how many there were. 0 keeps all.
    int prune(int days, const QDateTime & now = QDateTime::currentDateTimeUtc());
    int count() const;

private:
    QString connection_;
};

}  // namespace utts::reader
