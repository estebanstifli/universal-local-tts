// The history of what was read: order, search, retention and deletion.

#include <doctest/doctest.h>

#include <QDir>
#include <QFile>
#include <QTimeZone>

#include <stdexcept>

#include "history.h"
#include "support.h"

using namespace utts::reader;

namespace {

QString history_file() { return QDir(desktoptest::temp_dir()).filePath(QStringLiteral("history.sqlite")); }

QDateTime day(int number) { return QDateTime(QDate(2026, 3, number), QTime(12, 0), QTimeZone::utc()); }

}  // namespace

TEST_CASE("history: entries come back newest first, with everything that was stored") {
    History history(history_file());
    CHECK(history.count() == 0);
    const qint64 first = history.add(QStringLiteral("The first text."), QStringLiteral("af_heart"), QStringLiteral("selection"), day(1));
    const qint64 second = history.add(QStringLiteral("El segundo texto."), QStringLiteral("ef_dora"), QStringLiteral("file"), day(2));
    CHECK(first != second);
    CHECK(history.count() == 2);

    const QList<HistoryEntry> entries = history.list();
    REQUIRE(entries.size() == 2);
    CHECK(entries[0].id == second);
    CHECK(entries[0].text == QStringLiteral("El segundo texto."));
    CHECK(entries[0].voice == QLatin1String("ef_dora"));
    CHECK(entries[0].source == QLatin1String("file"));
    CHECK(entries[0].created == day(2));
    CHECK(entries[1].id == first);

    const std::optional<HistoryEntry> one = history.get(first);
    REQUIRE(one.has_value());
    CHECK(one->text == QStringLiteral("The first text."));
    CHECK_FALSE(history.get(987654).has_value());
}

TEST_CASE("history: reading the newest text again does not store it twice") {
    History history(history_file());
    history.add(QStringLiteral("Older."), QString(), QStringLiteral("clipboard"), day(1));
    const qint64 id = history.add(QStringLiteral("Read twice."), QStringLiteral("af_heart"), QStringLiteral("selection"), day(2));
    CHECK(history.add(QStringLiteral("Read twice."), QStringLiteral("ef_dora"), QStringLiteral("window"), day(3)) == id);
    CHECK(history.count() == 2);
    const std::optional<HistoryEntry> entry = history.get(id);
    REQUIRE(entry.has_value());
    CHECK(entry->created == day(3));
    CHECK(entry->voice == QLatin1String("ef_dora"));

    // Only the newest: an older text that is read again is a new entry.
    history.add(QStringLiteral("Older."), QString(), QStringLiteral("clipboard"), day(4));
    CHECK(history.count() == 3);
}

TEST_CASE("history: the search ignores case in any alphabet") {
    History history(history_file());
    history.add(QString::fromUtf8("El \xC3\x81RBOL del jard\xC3\xADn."), QString(), QStringLiteral("selection"), day(1));
    history.add(QString::fromUtf8("\xCE\x91\xCE\xB8\xCE\xAE\xCE\xBD\xCE\xB1 is the Greek name of Athens."), QString(),
                QStringLiteral("selection"), day(2));
    history.add(QStringLiteral("Nothing about trees or cities; 100% literal_text."), QString(), QStringLiteral("selection"), day(3));

    CHECK(history.list(QString::fromUtf8("\xC3\xA1rbol")).size() == 1);
    CHECK(history.list(QString::fromUtf8("\xCE\xB1\xCE\xB8\xCE\xAE\xCE\xBD\xCE\xB1")).size() == 1);
    CHECK(history.list(QStringLiteral("ATHENS")).size() == 1);
    CHECK(history.list(QStringLiteral("absent")).isEmpty());
    // What would be a wildcard in SQL is plain text here.
    CHECK(history.list(QStringLiteral("%")).size() == 1);
    CHECK(history.list(QStringLiteral("_")).size() == 1);
    CHECK(history.list().size() == 3);
    CHECK(history.list(QString(), 2).size() == 2);
}

TEST_CASE("history: text is stored as it is, whatever it contains") {
    History history(history_file());
    const QString text = QString::fromUtf8("Robert'); DROP TABLE entries;-- \"quoted\"\n\tsecond line \xF0\x9F\x8E\xA7 \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E");
    const qint64 id = history.add(text, QStringLiteral("v'oice"), QStringLiteral("selection"), day(1));
    const std::optional<HistoryEntry> entry = history.get(id);
    REQUIRE(entry.has_value());
    CHECK(entry->text == text);
    CHECK(entry->voice == QLatin1String("v'oice"));
    CHECK(history.count() == 1);
}

TEST_CASE("history: old entries are pruned, unless everything is kept") {
    History history(history_file());
    history.add(QStringLiteral("forty days old"), QString(), QStringLiteral("selection"), day(20).addDays(-40));
    history.add(QStringLiteral("ten days old"), QString(), QStringLiteral("selection"), day(20).addDays(-10));
    history.add(QStringLiteral("from today"), QString(), QStringLiteral("selection"), day(20));

    CHECK(history.prune(0, day(20)) == 0);
    CHECK(history.count() == 3);
    CHECK(history.prune(30, day(20)) == 1);
    CHECK(history.count() == 2);
    CHECK(history.prune(7, day(20)) == 1);
    const QList<HistoryEntry> left = history.list();
    REQUIRE(left.size() == 1);
    CHECK(left[0].text == QLatin1String("from today"));
}

TEST_CASE("history: deleted texts are gone from the file, and the file survives a restart") {
    const QString file = history_file();
    const QByteArray secret = "PLUM-PUDDING-7731 is the phrase that must not stay on the disk.";
    qint64 kept = 0;
    {
        History history(file);
        const qint64 removed = history.add(QString::fromUtf8(secret), QString(), QStringLiteral("selection"), day(1));
        kept = history.add(QStringLiteral("This one stays."), QString(), QStringLiteral("selection"), day(2));
        history.remove(removed);
        CHECK(history.count() == 1);
        CHECK_FALSE(history.get(removed).has_value());
    }
    {
        QFile raw(file);
        REQUIRE(raw.open(QIODevice::ReadOnly));
        const QByteArray bytes = raw.readAll();
        CHECK(bytes.contains("This one stays."));
        CHECK_FALSE(bytes.contains("PLUM-PUDDING-7731"));
    }
    {
        History history(file);
        REQUIRE(history.get(kept).has_value());
        history.add(QString::fromUtf8(secret), QString(), QStringLiteral("selection"), day(3));
        history.clear();
        CHECK(history.count() == 0);
        CHECK(history.list().isEmpty());
    }
    QFile raw(file);
    REQUIRE(raw.open(QIODevice::ReadOnly));
    const QByteArray bytes = raw.readAll();
    CHECK_FALSE(bytes.contains("PLUM-PUDDING-7731"));
    CHECK_FALSE(bytes.contains("This one stays."));
}

TEST_CASE("history: a file that cannot be opened is reported, not ignored") {
    const QString missing = QDir(desktoptest::temp_dir()).filePath(QStringLiteral("no-such-folder/history.sqlite"));
    CHECK_THROWS_AS(History{missing}, std::runtime_error);
}
