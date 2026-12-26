// Loading text files in the encodings people really have on their disks.

#include <doctest/doctest.h>

#include <QDir>
#include <QFile>
#include <QStringEncoder>

#include "support.h"
#include "text_file.h"

using namespace utts::reader;

namespace {

QString write(const QString & name, const QByteArray & bytes) {
    const QString path = QDir(desktoptest::temp_dir()).filePath(name);
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write(bytes);
    return path;
}

const QString kText = QString::fromUtf8("El ni\xC3\xB1o ley\xC3\xB3 \xC2\xABQuijote\xC2\xBB \xE2\x80\x94 \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xF0\x9F\x8E\xA7.\nSegunda l\xC3\xADnea.");

}  // namespace

TEST_CASE("text files: UTF-8, with and without a byte order mark") {
    CHECK(loadTextFile(write(QStringLiteral("plain.txt"), kText.toUtf8())) == kText);
    CHECK(loadTextFile(write(QStringLiteral("bom.txt"), QByteArray("\xEF\xBB\xBF") + kText.toUtf8())) == kText);
}

TEST_CASE("text files: UTF-16 as Notepad used to save it") {
    QStringEncoder little(QStringConverter::Utf16LE, QStringConverter::Flag::WriteBom);
    CHECK(loadTextFile(write(QStringLiteral("utf16le.txt"), little(kText))) == kText);
    QStringEncoder big(QStringConverter::Utf16BE, QStringConverter::Flag::WriteBom);
    CHECK(loadTextFile(write(QStringLiteral("utf16be.txt"), big(kText))) == kText);
}

TEST_CASE("text files: what is not UTF-8 is read in the system's own encoding") {
    const QString text = QString::fromUtf8("Ma\xC3\xB1" "ana ser\xC3\xA1 otro d\xC3\xAD" "a.");
    QStringEncoder system(QStringConverter::System);
    const QByteArray bytes = system(text);
    if (system.hasError() || bytes == text.toUtf8()) {
        MESSAGE("the system's encoding here cannot tell this case apart from UTF-8: not checked");
        return;
    }
    CHECK(loadTextFile(write(QStringLiteral("old.txt"), bytes)) == text);
}

TEST_CASE("text files: Markdown is read without its markup") {
    const QByteArray markdown = "# A title\n\nSome **bold** text with a [link](https://example.com) in it.\n\n- first item\n- second item\n";
    const std::optional<QString> text = loadTextFile(write(QStringLiteral("notes.md"), markdown));
    REQUIRE(text.has_value());
    CHECK(text->contains(QLatin1String("A title")));
    CHECK(text->contains(QLatin1String("Some bold text with a link in it.")));
    CHECK_FALSE(text->contains(QLatin1Char('#')));
    CHECK_FALSE(text->contains(QLatin1Char('*')));
    CHECK_FALSE(text->contains(QLatin1String("example.com")));
    // The same bytes in a .txt file are left as they are.
    CHECK(loadTextFile(write(QStringLiteral("notes.txt"), markdown)) == QString::fromUtf8(markdown));
}

TEST_CASE("text files: an empty file is an empty text, and a missing or huge one is an error with a reason") {
    CHECK(loadTextFile(write(QStringLiteral("empty.txt"), QByteArray())) == QString());

    QString error;
    CHECK_FALSE(loadTextFile(QDir(desktoptest::temp_dir()).filePath(QStringLiteral("missing.txt")), &error).has_value());
    CHECK(error.startsWith(QLatin1String("The file could not be opened")));

    const QString huge = QDir(desktoptest::temp_dir()).filePath(QStringLiteral("huge.txt"));
    {
        QFile file(huge);
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.resize(kMaxTextFileBytes + 1));
    }
    error.clear();
    CHECK_FALSE(loadTextFile(huge, &error).has_value());
    CHECK(error.contains(QLatin1String("larger than 8 MB")));
}
