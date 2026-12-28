// Linux: reading the text that is selected in another application, which is the primary
// selection of the X server. The application that owns it is this test (through Qt, whose
// answers come from the event loop while the capture waits on a thread, as it does in the
// program) or, where it is installed, xclip as a program of its own.

#include <doctest/doctest.h>

#include <QClipboard>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QProcess>
#include <QStandardPaths>

#include <atomic>
#include <thread>

#include "platform/selection.h"
#include "support.h"

using namespace utts::reader;

namespace {

// captureSelection(), called the way the application calls it: off the thread of the windows.
Selection capture(int timeout_ms = 3000) {
    Selection result;
    std::atomic<bool> done{false};
    std::thread worker([&] {
        CaptureOptions options;
        options.accessibility_timeout_ms = timeout_ms;
        result = captureSelection(options);
        done = true;
    });
    desktoptest::wait_until([&] { return done.load(); }, timeout_ms + 5000);
    worker.join();
    return result;
}

void select(const QString & text) {
    QGuiApplication::clipboard()->setText(text, QClipboard::Selection);
    desktoptest::wait(100);
}

}  // namespace

TEST_CASE("selection: the selected text of an application is read, and the clipboard is left alone") {
    QClipboard * const clipboard = QGuiApplication::clipboard();
    REQUIRE(clipboard->supportsSelection());
    clipboard->setText(QStringLiteral("what the user copied earlier"), QClipboard::Clipboard);
    const QString wanted = QString::fromUtf8("Se\xC3\xB1or, the caf\xC3\xA9 is \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xF0\x9F\x99\x82.\nA second line.");
    select(wanted);

    const Selection selection = capture();
    CAPTURE(selection.note.toStdString());
    CHECK(selection.text == wanted);
    CHECK(selection.method == Selection::Method::Primary);
    CHECK(selection.note.isEmpty());
    CHECK(clipboard->text(QClipboard::Clipboard) == QLatin1String("what the user copied earlier"));
    CHECK(clipboard->text(QClipboard::Selection) == wanted);  // and the selection is still the application's
}

TEST_CASE("selection: a long selection arrives whole") {
    // Larger than one request to the X server may be: the owner sends it in pieces.
    QString wanted;
    for (int i = 0; wanted.size() < 3 * 1024 * 1024; ++i) wanted += QStringLiteral("Sentence number %1 of a long text. ").arg(i);
    select(wanted);
    const Selection selection = capture(15000);
    CHECK(selection.text.size() == wanted.size());
    CHECK(selection.text == wanted);
}

TEST_CASE("selection: with nothing selected, that is what is said") {
    QGuiApplication::clipboard()->clear(QClipboard::Selection);
    desktoptest::wait(100);
    const Selection selection = capture();
    CHECK(selection.text.isEmpty());
    CHECK(selection.method == Selection::Method::None);
    CHECK(selection.note == QLatin1String("Nothing is selected."));
}

TEST_CASE("selection: an application that does not answer is not waited for longer than asked") {
    select(QStringLiteral("an answer that never comes"));
    // The event loop that would answer is not run.
    QElapsedTimer clock;
    clock.start();
    CaptureOptions options;
    options.accessibility_timeout_ms = 400;
    const Selection selection = captureSelection(options);
    CHECK(clock.elapsed() >= 300);
    CHECK(clock.elapsed() < 3000);
    CHECK(selection.text.isEmpty());
    CHECK(selection.note == QLatin1String("The application did not give its selected text."));
}

TEST_CASE("selection: the selection of another program is read") {
    const QString xclip = QStandardPaths::findExecutable(QStringLiteral("xclip"));
    if (xclip.isEmpty()) {
        MESSAGE("xclip is not installed: the selection of a separate program is not checked");
        return;
    }
    const QString wanted = QString::fromUtf8("Selected in another program: \xC3\xA1rbol, \xC3\xB1u.");
    QProcess owner;
    owner.start(xclip, {QStringLiteral("-selection"), QStringLiteral("primary"), QStringLiteral("-quiet")});
    REQUIRE(owner.waitForStarted(5000));
    owner.write(wanted.toUtf8());
    owner.closeWriteChannel();
    desktoptest::wait(300);

    const Selection selection = capture();
    CAPTURE(selection.note.toStdString());
    CHECK(selection.text == wanted);
    CHECK(selection.method == Selection::Method::Primary);
    owner.kill();
    owner.waitForFinished(3000);
}

TEST_CASE("selection: what Windows needs is not done here") {
    QString note;
    CHECK(copySelection(&note).isEmpty());
    CHECK_FALSE(note.isEmpty());
    CHECK_FALSE(accessibleSelection(0, 100).exposed);
    CHECK_FALSE(isTerminalWindow(0));
}
