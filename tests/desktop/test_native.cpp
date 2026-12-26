// What the application asks of Windows outside its own windows: system-wide shortcuts, commands
// from a second copy, the single-instance lock and the entry that starts it at sign-in.

#include <doctest/doctest.h>

#include <QUuid>

#include <thread>
#include <vector>

#include <windows.h>

#include "platform/native_events.h"
#include "platform/system.h"
#include "support.h"

using namespace utts::reader;

namespace {

QString unique_instance() { return QStringLiteral("test-") + QUuid::createUuid().toString(QUuid::Id128); }

struct Native {
    bool ok = false;
    quint32 modifiers = 0;
    quint32 key = 0;
    QString error;
};

Native native(const QKeySequence & sequence) {
    Native result;
    result.ok = nativeShortcut(sequence, result.modifiers, result.key, &result.error);
    return result;
}

void press(std::vector<INPUT> & inputs, WORD key, bool down) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = key;
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    inputs.push_back(input);
}

// Combinations nobody uses: F13 to F24 are on no ordinary keyboard. Without Shift, because
// Alt+Shift and Ctrl+Shift are what Windows switches keyboard layouts with.
const QKeySequence kFirst(Qt::CTRL | Qt::ALT | Qt::Key_F22);
const QKeySequence kSecond(Qt::CTRL | Qt::ALT | Qt::Key_F23);

}  // namespace

TEST_CASE("shortcuts: key sequences become the modifiers and keys Windows registers") {
    Native result = native(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_R));
    REQUIRE(result.ok);
    CHECK(result.modifiers == (MOD_CONTROL | MOD_ALT | MOD_NOREPEAT));
    CHECK(result.key == 'R');

    result = native(QKeySequence(Qt::META | Qt::SHIFT | Qt::Key_7));
    REQUIRE(result.ok);
    CHECK(result.modifiers == (MOD_WIN | MOD_SHIFT | MOD_NOREPEAT));
    CHECK(result.key == '7');

    result = native(QKeySequence(Qt::Key_F9));
    REQUIRE(result.ok);
    CHECK(result.modifiers == MOD_NOREPEAT);
    CHECK(result.key == VK_F9);

    result = native(QKeySequence(Qt::CTRL | Qt::Key_F24));
    REQUIRE(result.ok);
    CHECK(result.key == VK_F24);

    result = native(QKeySequence(Qt::ALT | Qt::Key_PageDown));
    REQUIRE(result.ok);
    CHECK(result.key == VK_NEXT);

    result = native(QKeySequence(Qt::Key_MediaTogglePlayPause));
    REQUIRE(result.ok);
    CHECK(result.key == VK_MEDIA_PLAY_PAUSE);

    result = native(QKeySequence(Qt::Key_Pause));
    REQUIRE(result.ok);
    CHECK(result.key == VK_PAUSE);
}

TEST_CASE("shortcuts: combinations that would take keys away from typing are refused, with a reason") {
    for (const QKeySequence & sequence :
         {QKeySequence(Qt::Key_R), QKeySequence(Qt::SHIFT | Qt::Key_A), QKeySequence(Qt::Key_Space),
          QKeySequence(Qt::Key_Return), QKeySequence(Qt::SHIFT | Qt::Key_Delete), QKeySequence(Qt::Key_5)}) {
        const Native result = native(sequence);
        CAPTURE(sequence.toString().toStdString());
        CHECK_FALSE(result.ok);
        CHECK(result.error.contains(QLatin1String("Ctrl")));
    }
    // Two chords in a row, as editors have them, cannot be registered with the system.
    Native result = native(QKeySequence(Qt::CTRL | Qt::Key_K, Qt::CTRL | Qt::Key_R));
    CHECK_FALSE(result.ok);
    CHECK_FALSE(result.error.isEmpty());
    // Keys this program has no Windows key for.
    result = native(QKeySequence(Qt::CTRL | Qt::Key_Plus));
    CHECK_FALSE(result.ok);
    CHECK_FALSE(result.error.isEmpty());
    result = native(QKeySequence());
    CHECK_FALSE(result.ok);
}

TEST_CASE("shortcuts: a combination is held by one owner at a time, and conflicts are reported") {
    NativeEvents first(unique_instance());
    NativeEvents second(unique_instance());
    QString error;
    REQUIRE_MESSAGE(first.assign(1, kFirst, &error), error.toStdString());
    CHECK(first.assigned(1) == kFirst);

    // Another program holding the combination is the same to Windows as this second window.
    CHECK_FALSE(second.assign(1, kFirst, &error));
    CHECK(error.contains(QLatin1String("already in use")));
    CHECK(second.assigned(1).isEmpty());

    // Changing a shortcut frees the old combination.
    REQUIRE(first.assign(1, kSecond, &error));
    CHECK(second.assign(1, kFirst, &error));
    CHECK_FALSE(second.assign(2, kSecond, &error));

    // An empty sequence only removes; an invalid one leaves the shortcut unset.
    CHECK(first.assign(1, QKeySequence(), &error));
    CHECK(first.assigned(1).isEmpty());
    CHECK(second.assign(2, kSecond, &error));
    CHECK_FALSE(second.assign(2, QKeySequence(Qt::Key_A), &error));
    CHECK(second.assigned(2).isEmpty());
    CHECK(first.assign(3, kSecond, &error));
}

TEST_CASE("shortcuts: the combinations are free again when their owner goes away") {
    QString error;
    {
        NativeEvents owner(unique_instance());
        REQUIRE(owner.assign(1, kFirst, &error));
    }
    NativeEvents next(unique_instance());
    CHECK_MESSAGE(next.assign(1, kFirst, &error), error.toStdString());
}

TEST_CASE("shortcuts: pressing the keys anywhere reaches the application") {
    const QString instance = unique_instance();
    NativeEvents events(instance);
    desktoptest::Spy<int> spy(&events, &NativeEvents::hotkey);
    QString error;
    REQUIRE_MESSAGE(events.assign(7, kFirst, &error), error.toStdString());
    REQUIRE(events.assign(8, kSecond, &error));

    // The keyboard is typed on for real: Ctrl+Alt+F22 goes through the system's input
    // queue as a key press does. Whatever window is in front never sees F22, because the
    // shortcut swallows it.
    std::vector<INPUT> inputs;
    press(inputs, VK_CONTROL, true);
    press(inputs, VK_MENU, true);
    press(inputs, VK_F22, true);
    press(inputs, VK_F22, false);
    press(inputs, VK_MENU, false);
    press(inputs, VK_CONTROL, false);
    const UINT sent = SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    const bool arrived = sent == inputs.size() && desktoptest::wait_until([&] { return spy.count() >= 1; }, 3000);
    if (!arrived) {
        // Windows drops injected keys while a window of a program with more rights is in front,
        // and in sessions without a desktop. Then the path from the system's message to the
        // signal is still checked.
        MESSAGE("injected keys did not arrive (sent " << sent << " of " << inputs.size() << "): checking the message only");
        const HWND window = FindWindowW(L"UniversalTTSReaderEvents", (QStringLiteral("utts-reader-") + instance).toStdWString().c_str());
        REQUIRE(window != nullptr);
        PostMessageW(window, WM_HOTKEY, 7, 0);
        REQUIRE(desktoptest::wait_until([&] { return spy.count() >= 1; }, 3000));
    }
    CHECK(std::get<0>(spy.calls.at(0)) == 7);
    CHECK(spy.count() == 1);  // one press, one activation, and not the other shortcut's
}

TEST_CASE("second copy: its command line reaches the running one, whole") {
    const QString instance = unique_instance();
    NativeEvents events(instance);
    desktoptest::Spy<QStringList> spy(&events, &NativeEvents::received);
    const QStringList arguments = {QStringLiteral("--read-file"), QString::fromUtf8("C:\\Textos\\ni\xC3\xB1o \xE6\x97\xA5\xE6\x9C\xAC.txt"),
                                   QStringLiteral("--show")};

    // The sender waits for the answer, as a second process would, while this thread serves it.
    bool delivered = false;
    std::thread sender([&] { delivered = NativeEvents::sendToRunning(instance, arguments, 1000); });
    REQUIRE(desktoptest::wait_until([&] { return spy.count() >= 1; }, 5000));
    sender.join();
    CHECK(delivered);
    CHECK(std::get<0>(spy.calls.at(0)) == arguments);

    SUBCASE("no arguments means: show yourself") {
        std::thread plain([&] { delivered = NativeEvents::sendToRunning(instance, {}, 1000); });
        REQUIRE(desktoptest::wait_until([&] { return spy.count() >= 2; }, 5000));
        plain.join();
        CHECK(std::get<0>(spy.calls.at(1)) == QStringList{QStringLiteral("--show")});
    }
    SUBCASE("another program's message with the wrong shape is not taken for a command") {
        const HWND window = FindWindowW(L"UniversalTTSReaderEvents", (QStringLiteral("utts-reader-") + instance).toStdWString().c_str());
        REQUIRE(window != nullptr);
        char text[] = "--quit";
        COPYDATASTRUCT data{};
        data.dwData = 0x12345678;  // not the application's tag
        data.cbData = sizeof(text) - 1;
        data.lpData = text;
        CHECK(SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data)) == 0);
        data.dwData = 0x55545453;
        data.cbData = 0;
        CHECK(SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data)) == 0);
        std::vector<char> huge(70 * 1024, 'x');
        data.cbData = static_cast<DWORD>(huge.size());
        data.lpData = huge.data();
        CHECK(SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data)) == 0);
        CHECK(spy.count() == 1);
    }
}

TEST_CASE("second copy: with no copy running there is nobody to hand the command to") {
    CHECK_FALSE(NativeEvents::sendToRunning(unique_instance(), {QStringLiteral("--show")}, 200));
    // Copies that work on other data directories are other applications to each other.
    NativeEvents other(unique_instance());
    CHECK_FALSE(NativeEvents::sendToRunning(unique_instance(), {QStringLiteral("--show")}, 0));
}

TEST_CASE("single instance: the first copy holds the lock until it ends") {
    const QString instance = unique_instance();
    {
        const SingleInstance first(instance);
        CHECK(first.acquired());
        const SingleInstance second(instance);
        CHECK_FALSE(second.acquired());
        const SingleInstance unrelated(unique_instance());
        CHECK(unrelated.acquired());
    }
    const SingleInstance later(instance);
    CHECK(later.acquired());
}

TEST_CASE("start at sign-in: the entry is written for this user and removed again") {
    const QString entry = QStringLiteral("UniversalTTSReaderTest-%1").arg(GetCurrentProcessId());
    REQUIRE_FALSE(autostartEnabled(entry));
    QString error;
    REQUIRE_MESSAGE(setAutostart(true, &error, entry), error.toStdString());
    CHECK(autostartEnabled(entry));

    // What Windows will run: this program, quoted, starting in the notification area.
    wchar_t value[2048] = {};
    DWORD size = sizeof(value);
    const LSTATUS read = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                                      entry.toStdWString().c_str(), RRF_RT_REG_SZ, nullptr, value, &size);
    CHECK(read == ERROR_SUCCESS);
    const QString command = QString::fromWCharArray(value);
    CHECK(command == autostartCommand());
    CHECK(command.startsWith(QLatin1Char('"')));
    CHECK(command.endsWith(QLatin1String("\" --minimized")));

    REQUIRE_MESSAGE(setAutostart(false, &error, entry), error.toStdString());
    CHECK_FALSE(autostartEnabled(entry));
    CHECK(setAutostart(false, &error, entry));  // removing what is not there is not an error
}
