// What the application asks of a Linux desktop outside its own windows: system-wide shortcuts
// from the X server, commands from a second copy, the single-instance lock and the entry that
// starts it with the session.

#include <doctest/doctest.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QUuid>

#include <thread>

#include <sys/stat.h>
#include <unistd.h>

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

// X's names for the modifiers: Shift 1, Control 4, Mod1 (Alt) 8, Mod4 (Super) 64.
constexpr quint32 kShift = 1, kControl = 4, kAlt = 8, kSuper = 64;
// Keysyms.
constexpr quint32 kControlL = 0xffe3, kSuperL = 0xffeb, kShiftL = 0xffe1, kF9 = 0xffc6, kF10 = 0xffc7;

// Combinations that are unlikely to be anybody's. (The keyboards of X have no F13 to F24.)
const QKeySequence kFirst(Qt::CTRL | Qt::META | Qt::Key_F9);
const QKeySequence kSecond(Qt::CTRL | Qt::META | Qt::Key_F10);

QString socket_path(const QString & instance) {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation)).filePath(QStringLiteral("utts-reader-") + instance);
}

}  // namespace

TEST_CASE("shortcuts: key sequences become the modifiers and keys the X server is asked for") {
    Native result = native(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_R));
    REQUIRE(result.ok);
    CHECK(result.modifiers == (kControl | kAlt));
    CHECK(result.key == 'r');

    result = native(QKeySequence(Qt::META | Qt::SHIFT | Qt::Key_7));
    REQUIRE(result.ok);
    CHECK(result.modifiers == (kSuper | kShift));
    CHECK(result.key == '7');

    result = native(QKeySequence(Qt::Key_F9));
    REQUIRE(result.ok);
    CHECK(result.modifiers == 0);
    CHECK(result.key == 0xffc6);

    result = native(QKeySequence(Qt::CTRL | Qt::Key_F24));
    REQUIRE(result.ok);
    CHECK(result.key == 0xffd5);
    // A key the keyboard does not have is said so when the shortcut is asked for.
    {
        NativeEvents events(unique_instance());
        QString error;
        CHECK_FALSE(events.assign(1, QKeySequence(Qt::CTRL | Qt::Key_F24), &error));
        CHECK(error.contains(QLatin1String("no key for")));
    }

    result = native(QKeySequence(Qt::ALT | Qt::Key_PageDown));
    REQUIRE(result.ok);
    CHECK(result.key == 0xff56);

    result = native(QKeySequence(Qt::Key_MediaTogglePlayPause));
    REQUIRE(result.ok);
    CHECK(result.key == 0x1008ff14);

    result = native(QKeySequence(Qt::Key_Pause));
    REQUIRE(result.ok);
    CHECK(result.key == 0xff13);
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
    // Two chords in a row, as editors have them, cannot be asked of the system.
    Native result = native(QKeySequence(Qt::CTRL | Qt::Key_K, Qt::CTRL | Qt::Key_R));
    CHECK_FALSE(result.ok);
    CHECK_FALSE(result.error.isEmpty());
    // Keys this program has no X key for.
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

    // Another program holding the combination is the same to the X server as this second object:
    // each has a connection of its own.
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

TEST_CASE("shortcuts: pressing the keys anywhere reaches the application, once per press") {
    NativeEvents events(unique_instance());
    desktoptest::Spy<int> spy(&events, &NativeEvents::hotkey);
    QString error;
    REQUIRE_MESSAGE(events.assign(7, kFirst, &error), error.toStdString());
    REQUIRE(events.assign(8, kSecond, &error));

    // The keyboard is typed on for real: the X server takes Ctrl+Super+F9 as a key press, and
    // whatever window has the keyboard never sees F9, because the shortcut swallows it.
    REQUIRE(desktoptest::type_keys({kControlL, kSuperL, kF9}));
    REQUIRE(desktoptest::wait_until([&] { return spy.count() >= 1; }, 3000));
    desktoptest::wait(300);
    CHECK(std::get<0>(spy.calls.at(0)) == 7);
    CHECK(spy.count() == 1);  // one press, one activation, and not the other shortcut's

    REQUIRE(desktoptest::type_keys({kControlL, kSuperL, kF10}));
    REQUIRE(desktoptest::wait_until([&] { return spy.count() >= 2; }, 3000));
    CHECK(std::get<0>(spy.calls.at(1)) == 8);

    // With one more modifier held it is another combination.
    REQUIRE(desktoptest::type_keys({kControlL, kSuperL, kShiftL, kF9}));
    desktoptest::wait(400);
    CHECK(spy.count() == 2);

    // A shortcut that was given up no longer arrives.
    events.release(7);
    REQUIRE(desktoptest::type_keys({kControlL, kSuperL, kF9}));
    desktoptest::wait(400);
    CHECK(spy.count() == 2);
}

TEST_CASE("shortcuts: a Wayland session is told what to do instead") {
    // Decided from the environment, the way the program finds out which session it is in.
    const QByteArray before = qgetenv("WAYLAND_DISPLAY");
    qputenv("WAYLAND_DISPLAY", "wayland-test");
    {
        NativeEvents events(unique_instance());
        QString error;
        CHECK_FALSE(events.assign(1, kFirst, &error));
        CHECK(error.contains(QLatin1String("utts-reader --read-selection")));
        CHECK(events.assigned(1).isEmpty());
    }
    if (before.isEmpty()) qunsetenv("WAYLAND_DISPLAY");
    else qputenv("WAYLAND_DISPLAY", before);
}

TEST_CASE("second copy: its command line reaches the running one, whole") {
    const QString instance = unique_instance();
    NativeEvents events(instance);
    desktoptest::Spy<QStringList> spy(&events, &NativeEvents::received);
    const QStringList arguments = {QStringLiteral("--read-file"), QString::fromUtf8("/home/textos/ni\xC3\xB1o \xE6\x97\xA5\xE6\x9C\xAC.txt"),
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
    SUBCASE("the socket is the user's own") {
        struct stat info {};
        REQUIRE(stat(QFile::encodeName(socket_path(instance)).constData(), &info) == 0);
        CHECK(info.st_uid == getuid());
        CHECK((info.st_mode & (S_IRWXG | S_IRWXO)) == 0);
    }
    SUBCASE("a program that sends more than a command line can be is cut off") {
        QLocalSocket socket;
        socket.connectToServer(socket_path(instance));
        REQUIRE(socket.waitForConnected(2000));
        const QByteArray huge(200 * 1024, 'x');  // and no line end
        socket.write(huge);
        socket.flush();
        REQUIRE(desktoptest::wait_until([&] { return socket.state() == QLocalSocket::UnconnectedState; }, 5000));
        CHECK(spy.count() == 1);
    }
    SUBCASE("a program that connects and says nothing does not keep others out") {
        QLocalSocket silent;
        silent.connectToServer(socket_path(instance));
        REQUIRE(silent.waitForConnected(2000));
        std::thread again([&] { delivered = NativeEvents::sendToRunning(instance, {QStringLiteral("--pause")}, 1000); });
        REQUIRE(desktoptest::wait_until([&] { return spy.count() >= 2; }, 5000));
        again.join();
        CHECK(std::get<0>(spy.calls.at(1)) == QStringList{QStringLiteral("--pause")});
    }
}

TEST_CASE("second copy: with no copy running there is nobody to hand the command to") {
    CHECK_FALSE(NativeEvents::sendToRunning(unique_instance(), {QStringLiteral("--show")}, 200));
    // Copies that work on other data directories are other applications to each other.
    NativeEvents other(unique_instance());
    CHECK_FALSE(NativeEvents::sendToRunning(unique_instance(), {QStringLiteral("--show")}, 0));
}

TEST_CASE("second copy: the socket a copy that crashed left behind is not in the way") {
    const QString instance = unique_instance();
    {
        QFile stale(socket_path(instance));
        REQUIRE(stale.open(QIODevice::WriteOnly));
    }
    NativeEvents events(instance);
    desktoptest::Spy<QStringList> spy(&events, &NativeEvents::received);
    bool delivered = false;
    std::thread sender([&] { delivered = NativeEvents::sendToRunning(instance, {QStringLiteral("--stop")}, 1000); });
    REQUIRE(desktoptest::wait_until([&] { return spy.count() >= 1; }, 5000));
    sender.join();
    CHECK(delivered);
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

TEST_CASE("start with the session: the entry is written for this user and removed again") {
    const QString entry = QStringLiteral("UniversalTTSReaderTest-%1").arg(getpid());
    const QString path = QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
                             .filePath(QStringLiteral("autostart/") + entry + QStringLiteral(".desktop"));
    REQUIRE_FALSE(autostartEnabled(entry));
    QString error;
    REQUIRE_MESSAGE(setAutostart(true, &error, entry), error.toStdString());
    CHECK(autostartEnabled(entry));

    // What the desktop will run: this program, quoted, starting in the notification area.
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    file.close();
    CHECK(lines.value(0) == QLatin1String("[Desktop Entry]"));
    CHECK(lines.contains(QStringLiteral("Type=Application")));
    const QString command = autostartCommand();
    CHECK(lines.contains(QStringLiteral("Exec=") + command));
    CHECK(command.startsWith(QLatin1Char('"')));
    CHECK(command.endsWith(QLatin1String("\" --minimized")));

    // An entry the user turned off in the desktop's own settings is off.
    REQUIRE(file.open(QIODevice::Append));
    file.write("Hidden=true\n");
    file.close();
    CHECK_FALSE(autostartEnabled(entry));
    REQUIRE(setAutostart(true, &error, entry));
    CHECK(autostartEnabled(entry));

    REQUIRE_MESSAGE(setAutostart(false, &error, entry), error.toStdString());
    CHECK_FALSE(autostartEnabled(entry));
    CHECK_FALSE(QFileInfo::exists(path));
    CHECK(setAutostart(false, &error, entry));  // removing what is not there is not an error
}
