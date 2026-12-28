// What the application asks of macOS outside its own windows: system-wide shortcuts, commands
// from a second copy, the single-instance lock, the agent that starts it with the session and
// the request the Dock makes for a program that is already running.

#include <doctest/doctest.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalSocket>
#include <QProcess>
#include <QUuid>

#include <cstdio>
#include <iostream>
#include <string>
#include <thread>

#include <QCoreApplication>
#include <QTimer>

#include <sys/stat.h>
#include <unistd.h>

#include "platform/instance_unix.h"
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

// The system's names for the modifiers of a hot key.
constexpr quint32 kCommand = 0x0100, kShift = 0x0200, kOption = 0x0800, kControl = 0x1000;
// Virtual key codes.
constexpr quint32 kCommandKey = 55, kShiftKey = 56, kOptionKey = 58, kControlKey = 59, kF9 = 101, kF10 = 109;

// Combinations that are unlikely to be anybody's. Qt's "Ctrl" is the Command key of a Mac and
// its "Meta" is the Control key.
const QKeySequence kFirst(Qt::CTRL | Qt::META | Qt::ALT | Qt::Key_F9);
const QKeySequence kSecond(Qt::CTRL | Qt::META | Qt::ALT | Qt::Key_F10);

}  // namespace

// What this program does when it is started with --hold-shortcut: it plays another program that
// holds a combination, until it is told to leave or a minute has passed.
int desktoptest::hold_shortcut() {
    NativeEvents events(unique_instance());
    QString error;
    if (!events.assign(1, kFirst, &error)) {
        std::printf("refused: %s\n", error.toUtf8().constData());
        return 1;
    }
    std::printf("held\n");
    std::fflush(stdout);
    std::thread([] {
        std::string line;
        std::getline(std::cin, line);
        QMetaObject::invokeMethod(qApp, &QCoreApplication::quit, Qt::QueuedConnection);
    }).detach();
    QTimer::singleShot(60000, qApp, &QCoreApplication::quit);
    return QCoreApplication::exec();
}

TEST_CASE("shortcuts: key sequences become the modifiers and keys the system is asked for") {
    // The letters and the digits are looked up in the keyboard layout in use, which is the U.S.
    // one on the machines these tests run on.
    Native result = native(QKeySequence(Qt::META | Qt::ALT | Qt::Key_R));
    REQUIRE(result.ok);
    CHECK(result.modifiers == (kControl | kOption));
    CHECK(result.key == 15);

    result = native(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_7));
    REQUIRE(result.ok);
    CHECK(result.modifiers == (kCommand | kShift));
    CHECK(result.key == 26);

    result = native(QKeySequence(Qt::Key_F9));
    REQUIRE(result.ok);
    CHECK(result.modifiers == 0);
    CHECK(result.key == kF9);

    result = native(QKeySequence(Qt::CTRL | Qt::Key_F20));
    REQUIRE(result.ok);
    CHECK(result.key == 90);

    result = native(QKeySequence(Qt::META | Qt::Key_PageDown));
    REQUIRE(result.ok);
    CHECK(result.key == 121);

    result = native(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Space));
    REQUIRE(result.ok);
    CHECK(result.modifiers == (kCommand | kOption));
    CHECK(result.key == 49);
}

TEST_CASE("shortcuts: combinations that would take keys away from typing are refused, with a reason") {
    // With Option alone, and with Option and Shift, the keys of a Mac type other characters.
    for (const QKeySequence & sequence :
         {QKeySequence(Qt::Key_R), QKeySequence(Qt::SHIFT | Qt::Key_A), QKeySequence(Qt::Key_Space), QKeySequence(Qt::Key_Return),
          QKeySequence(Qt::SHIFT | Qt::Key_Delete), QKeySequence(Qt::Key_5), QKeySequence(Qt::ALT | Qt::Key_R),
          QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_R)}) {
        const Native result = native(sequence);
        CAPTURE(sequence.toString().toStdString());
        CHECK_FALSE(result.ok);
        CHECK(result.error.contains(QLatin1String("Command")));
    }
    // Two chords in a row, as editors have them, cannot be asked of the system.
    Native result = native(QKeySequence(Qt::CTRL | Qt::Key_K, Qt::CTRL | Qt::Key_R));
    CHECK_FALSE(result.ok);
    CHECK_FALSE(result.error.isEmpty());
    // Keys this program has no key code for, and keys a Mac keyboard does not have.
    for (const QKeySequence & sequence : {QKeySequence(Qt::CTRL | Qt::Key_Plus), QKeySequence(Qt::CTRL | Qt::Key_F24),
                                          QKeySequence(Qt::Key_MediaTogglePlayPause), QKeySequence(Qt::CTRL | Qt::Key_Insert)}) {
        result = native(sequence);
        CAPTURE(sequence.toString().toStdString());
        CHECK_FALSE(result.ok);
        CHECK_FALSE(result.error.isEmpty());
    }
    result = native(QKeySequence());
    CHECK_FALSE(result.ok);
}

TEST_CASE("shortcuts: a combination is held by one owner at a time, and conflicts are reported") {
    NativeEvents first(unique_instance());
    NativeEvents second(unique_instance());
    QString error;
    REQUIRE_MESSAGE(first.assign(1, kFirst, &error), error.toStdString());
    CHECK(first.assigned(1) == kFirst);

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

TEST_CASE("shortcuts: a combination that another program holds is refused") {
    // Another copy of this program, which is told to hold the combination and wait.
    QProcess other;
    other.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    other.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--hold-shortcut")});
    REQUIRE(other.waitForStarted(10000));
    REQUIRE(desktoptest::wait_until([&] { return other.canReadLine(); }, 20000));
    REQUIRE(other.readLine().trimmed() == "held");

    NativeEvents events(unique_instance());
    QString error;
    CHECK_FALSE(events.assign(1, kFirst, &error));
    CHECK(error.contains(QLatin1String("already in use")));
    CHECK(events.assign(1, kSecond, &error));

    other.write("leave\n");
    REQUIRE(other.waitForFinished(10000));
    // What a program held is free when the program is gone.
    CHECK_MESSAGE(events.assign(2, kFirst, &error), error.toStdString());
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
    if (!desktoptest::may_control_the_computer()) {
        MESSAGE("this program may not type on the keyboard (no Accessibility permission): the shortcuts are not pressed, not checked");
        return;
    }
    NativeEvents events(unique_instance());
    desktoptest::Spy<int> spy(&events, &NativeEvents::hotkey);
    QString error;
    REQUIRE_MESSAGE(events.assign(7, kFirst, &error), error.toStdString());
    REQUIRE(events.assign(8, kSecond, &error));

    // The keyboard is typed on for real: whatever application is in front, the system takes
    // Command+Control+Option+F9 for this program and the application never sees it.
    REQUIRE(desktoptest::type_keys({kCommandKey, kControlKey, kOptionKey, kF9}));
    REQUIRE(desktoptest::wait_until([&] { return spy.count() >= 1; }, 3000));
    desktoptest::wait(300);
    CHECK(std::get<0>(spy.calls.at(0)) == 7);
    CHECK(spy.count() == 1);  // one press, one activation, and not the other shortcut's

    REQUIRE(desktoptest::type_keys({kCommandKey, kControlKey, kOptionKey, kF10}));
    REQUIRE(desktoptest::wait_until([&] { return spy.count() >= 2; }, 3000));
    CHECK(std::get<0>(spy.calls.at(1)) == 8);

    // With one more modifier held it is another combination.
    REQUIRE(desktoptest::type_keys({kCommandKey, kControlKey, kOptionKey, kShiftKey, kF9}));
    desktoptest::wait(400);
    CHECK(spy.count() == 2);

    // A shortcut that was given up no longer arrives.
    events.release(7);
    REQUIRE(desktoptest::type_keys({kCommandKey, kControlKey, kOptionKey, kF9}));
    desktoptest::wait(400);
    CHECK(spy.count() == 2);
}

TEST_CASE("second copy: its command line reaches the running one, whole") {
    const QString instance = unique_instance();
    NativeEvents events(instance);
    desktoptest::Spy<QStringList> spy(&events, &NativeEvents::received);
    const QStringList arguments = {QStringLiteral("--read-file"), QString::fromUtf8("/Users/textos/ni\xC3\xB1o \xE6\x97\xA5\xE6\x9C\xAC.txt"),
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
    SUBCASE("the socket is the user's own, in a folder of the user's own") {
        const QString path = instanceSocketPath(instance);
        // The path of a socket has room for 103 characters.
        CHECK(QFile::encodeName(path).size() < 104);
        struct stat info {};
        REQUIRE(stat(QFile::encodeName(path).constData(), &info) == 0);
        CHECK(info.st_uid == getuid());
        CHECK((info.st_mode & (S_IRWXG | S_IRWXO)) == 0);
        REQUIRE(stat(QFile::encodeName(instanceRuntimeDir()).constData(), &info) == 0);
        CHECK(info.st_uid == getuid());
        CHECK((info.st_mode & (S_IRWXG | S_IRWXO)) == 0);
    }
    SUBCASE("a program that sends more than a command line can be is cut off") {
        QLocalSocket socket;
        socket.connectToServer(instanceSocketPath(instance));
        REQUIRE(socket.waitForConnected(2000));
        const QByteArray huge(200 * 1024, 'x');  // and no line end
        socket.write(huge);
        socket.flush();
        REQUIRE(desktoptest::wait_until([&] { return socket.state() == QLocalSocket::UnconnectedState; }, 5000));
        CHECK(spy.count() == 1);
    }
    SUBCASE("a program that connects and says nothing does not keep others out") {
        QLocalSocket silent;
        silent.connectToServer(instanceSocketPath(instance));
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
        QFile stale(instanceSocketPath(instance));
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

TEST_CASE("start with the session: the agent is written for this user and removed again") {
    const QString entry = QStringLiteral("UniversalTTSReaderTest-%1").arg(getpid());
    const QString path = QDir::home().filePath(QStringLiteral("Library/LaunchAgents/") + entry + QStringLiteral(".plist"));
    REQUIRE_FALSE(autostartEnabled(entry));
    QString error;
    REQUIRE_MESSAGE(setAutostart(true, &error, entry), error.toStdString());
    CHECK(autostartEnabled(entry));

    // What the system will run when the user signs in: this program, starting in the menu bar.
    // The system's own tool reads the file, which is how the system will read it.
    const auto value = [&](const QString & key) {
        QProcess tool;
        tool.start(QStringLiteral("/usr/libexec/PlistBuddy"), {QStringLiteral("-c"), QStringLiteral("Print :") + key, path});
        tool.waitForFinished(10000);
        return QString::fromUtf8(tool.readAllStandardOutput()).trimmed();
    };
    CHECK(value(QStringLiteral("Label")) == entry);
    CHECK(value(QStringLiteral("ProgramArguments:0")) == QCoreApplication::applicationFilePath());
    CHECK(value(QStringLiteral("ProgramArguments:1")) == QLatin1String("--minimized"));
    CHECK(value(QStringLiteral("RunAtLoad")) == QLatin1String("true"));
    CHECK(QProcess::execute(QStringLiteral("/usr/bin/plutil"), {QStringLiteral("-lint"), QStringLiteral("-s"), path}) == 0);
    const QString command = autostartCommand();
    CHECK(command == QLatin1Char('"') + QCoreApplication::applicationFilePath() + QStringLiteral("\" --minimized"));

    // An agent the user turned off in the system's settings is off. The system keeps that on its
    // own, and its tool sets it the way the settings do.
    const QString service = QStringLiteral("gui/%1/%2").arg(getuid()).arg(entry);
    REQUIRE(QProcess::execute(QStringLiteral("/bin/launchctl"), {QStringLiteral("disable"), service}) == 0);
    CHECK_FALSE(autostartEnabled(entry));
    // Asking for it here again takes that back.
    REQUIRE(setAutostart(true, &error, entry));
    CHECK(autostartEnabled(entry));

    // An agent that starts another program is not this one's.
    {
        QFile file(path);
        REQUIRE(file.open(QIODevice::ReadOnly));
        QByteArray text = file.readAll();
        file.close();
        text.replace("--minimized", "--something-else");
        REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(text);
        file.close();
        CHECK_FALSE(autostartEnabled(entry));
        REQUIRE(setAutostart(true, &error, entry));
        CHECK(autostartEnabled(entry));
    }

    REQUIRE_MESSAGE(setAutostart(false, &error, entry), error.toStdString());
    CHECK_FALSE(autostartEnabled(entry));
    CHECK_FALSE(QFileInfo::exists(path));
    CHECK(setAutostart(false, &error, entry));  // removing what is not there is not an error
    // The system remembers every agent that was ever turned off; this one is not left that way.
    QProcess::execute(QStringLiteral("/bin/launchctl"), {QStringLiteral("enable"), service});
}

TEST_CASE("the Dock asking for the program again reaches the application") {
    int asked = 0;
    whenReopened([&] { ++asked; });
    desktoptest::send_reopen();
    CHECK(desktoptest::wait_until([&] { return asked == 1; }, 5000));
    whenReopened({});
    desktoptest::send_reopen();
    desktoptest::wait(500);
    CHECK(asked == 1);
}
