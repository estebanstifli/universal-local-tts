// macOS: reading the text that is selected in the application in front. First through the
// accessibility interface, from a window of this test and from TextEdit, a program of the
// system; then with the copy keystroke, from TextEdit and from the Finder, which does not expose
// what is selected in it as text.
//
// All of it needs the Accessibility permission. The machines of the continuous integration give
// it to what they run; where it is missing the tests say so and check nothing.

#include <doctest/doctest.h>

#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProcess>
#include <QTextCursor>

#include <atomic>
#include <csignal>
#include <thread>

#include "platform/selection.h"
#include "support.h"

using namespace utts::reader;

namespace {

bool allowed() {
    if (desktoptest::may_control_the_computer()) return true;
    // Where the tests are run for the record, not being able to check is a failure.
    if (qEnvironmentVariableIsSet("CI")) FAIL("this program has no Accessibility permission: the selection cannot be read");
    MESSAGE("this program has no Accessibility permission: reading the selection is not checked");
    return false;
}

// captureSelection(), called the way the application calls it: off the thread of the windows.
Selection capture(const CaptureOptions & options = {}) {
    Selection result;
    std::atomic<bool> done{false};
    std::thread worker([&] {
        result = captureSelection(options);
        done = true;
    });
    desktoptest::wait_until([&] { return done.load(); }, 20000);
    worker.join();
    return result;
}

qint64 process_named(const QString & name) {
    QProcess pgrep;
    pgrep.start(QStringLiteral("/usr/bin/pgrep"), {QStringLiteral("-x"), name});
    pgrep.waitForFinished(5000);
    return QString::fromUtf8(pgrep.readAllStandardOutput()).split(QLatin1Char('\n')).value(0).trimmed().toLongLong();
}

// TextEdit with a text file open and in front. Ended with the test.
struct TextEdit {
    explicit TextEdit(const QString & text) {
        path = QDir(desktoptest::temp_dir()).filePath(QStringLiteral("selected text.txt"));
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return;
        file.write(text.toUtf8());
        file.close();
        if (QProcess::execute(QStringLiteral("/usr/bin/open"), {QStringLiteral("-a"), QStringLiteral("TextEdit"), path}) != 0) return;
        desktoptest::wait_until(
            [&] {
                pid = process_named(QStringLiteral("TextEdit"));
                return pid > 0 && desktoptest::frontmost_application() == pid;
            },
            30000);
        desktoptest::wait(1500);  // the window of the document, and the keyboard in it
    }
    ~TextEdit() {
        if (pid > 0) kill(static_cast<pid_t>(pid), SIGKILL);
        desktoptest::wait(300);
    }
    bool in_front() const { return pid > 0 && desktoptest::frontmost_application() == pid; }
    QString path;
    qint64 pid = 0;
};

constexpr quint32 kCommandKey = 55, kKeyA = 0;

}  // namespace

TEST_CASE("selection: the selected text of the window in front is read through accessibility, and the clipboard is left alone") {
    if (!allowed()) return;
    QClipboard * const clipboard = QGuiApplication::clipboard();
    clipboard->setText(QStringLiteral("what the user copied earlier"));
    const QString wanted = QString::fromUtf8("Se\xC3\xB1or, the caf\xC3\xA9 is \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xF0\x9F\x99\x82.");
    QPlainTextEdit editor;
    editor.setWindowTitle(QStringLiteral("Universal TTS selection test"));
    editor.setPlainText(QStringLiteral("Before. ") + wanted + QStringLiteral(" After."));
    editor.setGeometry(60, 120, 420, 160);
    editor.show();
    desktoptest::Foreground front(static_cast<quintptr>(editor.winId()));
    REQUIRE(front.held());
    editor.setFocus();
    QTextCursor cursor = editor.textCursor();
    cursor.setPosition(static_cast<int>(editor.toPlainText().indexOf(wanted)));
    cursor.setPosition(cursor.position() + static_cast<int>(wanted.size()), QTextCursor::KeepAnchor);
    editor.setTextCursor(cursor);
    desktoptest::wait(200);

    const Selection selection = capture();
    CAPTURE(selection.note.toStdString());
    CHECK(selection.text == wanted);
    CHECK(selection.method == Selection::Method::Accessibility);
    CHECK(selection.note.isEmpty());
    CHECK(clipboard->text() == QLatin1String("what the user copied earlier"));

    SUBCASE("with nothing selected, that is what is said, and nothing is copied") {
        cursor.clearSelection();
        editor.setTextCursor(cursor);
        desktoptest::wait(200);
        const Selection nothing = capture();
        CHECK(nothing.text.isEmpty());
        CHECK(nothing.method == Selection::Method::None);
        CHECK(nothing.note == QLatin1String("Nothing is selected."));
        CHECK(clipboard->text() == QLatin1String("what the user copied earlier"));
    }
    SUBCASE("an application is asked by the number of its process") {
        std::atomic<bool> done{false};
        AccessibleText text;
        std::thread worker([&] {
            text = accessibleSelection(static_cast<quintptr>(QCoreApplication::applicationPid()), 3000);
            done = true;
        });
        desktoptest::wait_until([&] { return done.load(); }, 10000);
        worker.join();
        CHECK(text.exposed);
        CHECK(text.selection == wanted);
    }
}

TEST_CASE("selection: the selection of another program is read, through accessibility and with the copy keystroke") {
    if (!allowed()) return;
    QClipboard * const clipboard = QGuiApplication::clipboard();
    clipboard->setText(QStringLiteral("what the user copied earlier"));
    const QString wanted = QStringLiteral("These words were selected in TextEdit, a program of the system.");
    TextEdit other(wanted);
    REQUIRE_MESSAGE(other.in_front(), "TextEdit did not come to the front with the text file");
    REQUIRE(desktoptest::type_keys({kCommandKey, kKeyA}));  // Select All
    desktoptest::wait(500);

    Selection selection = capture();
    CAPTURE(selection.note.toStdString());
    CHECK(selection.text == wanted);
    CHECK(selection.method == Selection::Method::Accessibility);
    CHECK(clipboard->text() == QLatin1String("what the user copied earlier"));

    // The other way, on its own: Command+C, and the clipboard put back.
    std::atomic<bool> done{false};
    QString copied, note;
    std::thread worker([&] {
        copied = copySelection(&note);
        done = true;
    });
    desktoptest::wait_until([&] { return done.load(); }, 10000);
    worker.join();
    CAPTURE(note.toStdString());
    CHECK(copied == wanted);
    desktoptest::wait(200);
    CHECK(clipboard->text() == QLatin1String("what the user copied earlier"));

    // And with accessibility turned off in the options, the capture goes that way by itself.
    CaptureOptions options;
    options.accessibility = false;
    selection = capture(options);
    CHECK(selection.text == wanted);
    CHECK(selection.method == Selection::Method::Copy);
    desktoptest::wait(200);
    CHECK(clipboard->text() == QLatin1String("what the user copied earlier"));

    // Without the copy keystroke either, there is nothing to read with.
    options.copy_fallback = false;
    selection = capture(options);
    CHECK(selection.text.isEmpty());
    CHECK(selection.method == Selection::Method::None);
}

TEST_CASE("selection: an application that does not expose its text is sent the copy keystroke") {
    if (!allowed()) return;
    QClipboard * const clipboard = QGuiApplication::clipboard();
    clipboard->setText(QStringLiteral("what the user copied earlier"));
    // The Finder, with a file selected in one of its windows: what is selected there is a file,
    // not text, and copying it puts its name on the clipboard.
    const QString name = QStringLiteral("utts selection test %1.txt").arg(QCoreApplication::applicationPid());
    const QString path = QDir(desktoptest::temp_dir()).filePath(name);
    {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("a file to select");
    }
    REQUIRE(QProcess::execute(QStringLiteral("/usr/bin/open"), {QStringLiteral("-R"), path}) == 0);
    const qint64 finder = process_named(QStringLiteral("Finder"));
    REQUIRE(finder > 0);
    REQUIRE(desktoptest::wait_until([&] { return desktoptest::frontmost_application() == finder; }, 20000));
    desktoptest::wait(2000);

    const Selection selection = capture();
    CAPTURE(selection.note.toStdString());
    MESSAGE("the Finder gave [" << selection.text.toStdString() << "] through "
                                << (selection.method == Selection::Method::Accessibility ? "accessibility"
                                    : selection.method == Selection::Method::Copy        ? "the copy keystroke"
                                                                                         : "nothing"));
    CHECK(selection.text == name);
    CHECK(selection.method == Selection::Method::Copy);
    desktoptest::wait(200);
    CHECK(clipboard->text() == QLatin1String("what the user copied earlier"));
}

TEST_CASE("selection: the whole clipboard is put back after it was borrowed") {
    QClipboard * const clipboard = QGuiApplication::clipboard();
    auto * const data = new QMimeData;
    data->setText(QStringLiteral("plain words"));
    data->setHtml(QStringLiteral("<b>bold</b> words"));
    data->setData(QStringLiteral("application/x-utts-test"), QByteArray("\x00\x01\x02 bytes", 9));
    clipboard->setMimeData(data);
    desktoptest::wait(100);

    ClipboardSnapshot snapshot;
    REQUIRE(snapshot.capture());
    CHECK(snapshot.formatCount() >= 3);
    clipboard->setText(QStringLiteral("something else"));
    desktoptest::wait(100);
    REQUIRE(clipboard->text() == QLatin1String("something else"));

    REQUIRE(snapshot.restore());
    desktoptest::wait(200);
    const QMimeData * const back = clipboard->mimeData();
    REQUIRE(back != nullptr);
    CHECK(back->text() == QLatin1String("plain words"));
    CHECK(back->html().contains(QLatin1String("<b>bold</b> words")));
    CHECK(back->data(QStringLiteral("application/x-utts-test")) == QByteArray("\x00\x01\x02 bytes", 9));

    // An empty clipboard is put back empty.
    clipboard->clear();
    desktoptest::wait(100);
    ClipboardSnapshot empty;
    REQUIRE(empty.capture());
    CHECK(empty.formatCount() == 0);
    clipboard->setText(QStringLiteral("borrowed"));
    desktoptest::wait(100);
    REQUIRE(empty.restore());
    desktoptest::wait(200);
    CHECK(clipboard->text().isEmpty());
}

TEST_CASE("selection: no window is a terminal where the copy keystroke must not be sent") {
    // Command+C copies in the terminals of a Mac, and interrupts nothing.
    CHECK_FALSE(isTerminalWindow(0));
    CHECK_FALSE(isTerminalWindow(static_cast<quintptr>(QCoreApplication::applicationPid())));
}
