// What the desktop application's tests share.
#pragma once

#include <QObject>
#include <QPoint>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

namespace desktoptest {

// The private service the tests that read aloud run against. Set up once in main().
struct Environment {
    bool requested = false;  // the caller named a service and a models directory
    bool available = false;
    std::string reason;
};
const Environment & environment();

// Runs the application's event loop until `done` says so, for at most `timeout_ms`.
bool wait_until(const std::function<bool()> & done, int timeout_ms);
// Lets the event loop run for a while.
void wait(int milliseconds);

// A new, empty directory that is removed when the tests end.
QString temp_dir();

// Puts a window in front for a test that has to type into it, and gives the foreground back to
// whatever had it. Windows decides whether a program may come to the front: while the user is
// working in another one it may not, and the test then leaves the desktop alone.
class Foreground {
public:
    explicit Foreground(quintptr window);
    ~Foreground();
    Foreground(const Foreground &) = delete;
    Foreground & operator=(const Foreground &) = delete;
    bool held() const;

private:
    quintptr window_ = 0;
    quintptr previous_ = 0;
};

#ifndef Q_OS_WIN
// Types a key combination on the keyboard of the session: the keys go down in order and come up
// in reverse. On Linux they are X keysyms, typed on the X server as the XTEST extension lets a
// test do; on macOS they are the system's virtual key codes, typed as events of the keyboard.
// False when the system cannot.
bool type_keys(const std::vector<quint32> & keys);
// Clicks the left button of the mouse at a point of the screen.
bool click_at(const QPoint & position);
#endif

#ifdef Q_OS_MACOS
// The process number of the application in front.
qint64 frontmost_application();
// Tells this application that the user asked for it again, the way the Dock does.
void send_reopen();
// Whether a window (its native view) stays on the screen while its application is not in front.
bool stays_when_inactive(quintptr view);
// Whether the window system is showing a window (its native view) now.
bool is_on_screen(quintptr view);
// What kind of window the system made for a view, for the record of a test.
QString describe_window(quintptr view);
// What the test program does with --hold-shortcut; see test_native_mac.cpp.
int hold_shortcut();
// Whether the test may read other applications and type on the keyboard (the Accessibility
// permission), which the machines of the continuous integration give to what they run.
bool may_control_the_computer();
#endif

// Asks a window to close the way the person at the screen does, through the window system
// (the close button, Alt+F4), and not from the program's own code.
void ask_to_close(quintptr window);

// Records what a signal carried each time it was sent, for as long as the spy lives.
template <typename... Arguments>
class Spy {
public:
    template <typename Object, typename Signal>
    Spy(Object * object, Signal signal)
        : connection_(QObject::connect(object, signal, object,
                                       [this](const Arguments &... arguments) { calls.emplace_back(arguments...); })) {}
    // The object may send the signal again after the spy is gone: it must not be told then.
    ~Spy() { QObject::disconnect(connection_); }
    Spy(const Spy &) = delete;
    Spy & operator=(const Spy &) = delete;
    int count() const { return static_cast<int>(calls.size()); }
    std::vector<std::tuple<Arguments...>> calls;

private:
    QMetaObject::Connection connection_;
};

// The --pictures tool; see pictures.cpp.
int run_pictures(const QStringList & arguments);
// Where the private service keeps the recorded voices of its user: a folder of the tests' own.
QString service_voices_dir();

// The --probe-selection tool; see probe.cpp.
int run_probe(const QStringList & arguments);

// Stops and starts the private service, for the tests of what happens when it goes away.
// `models_dir` starts it with another models folder than the real one, an empty one for example;
// `options` are more options of its command line.
void stop_service();
bool start_service(const QString & models_dir = QString(), const QStringList & options = {});

// A web server on this machine with one file of 600 000 bytes at /org/tiny/resolve/r1/tiny.bin,
// which is where a catalog with the repository "org/tiny" at revision "r1" looks for "tiny.bin".
class ModelOrigin {
public:
    // While the server is held, a transfer stops after this many bytes and waits.
    static constexpr size_t kHeldAt = 200'000;

    ModelOrigin();
    ~ModelOrigin();
    QString base() const;  // "http://127.0.0.1:<port>"
    QByteArray body() const;
    void hold(bool held);
    // While failing, the file is not there (404).
    void fail(bool failing);
    // The Range header of every request for the file so far, "" for a request without one.
    QStringList ranges() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace desktoptest

// The service is set up in main(), after doctest has evaluated the decorators of every test
// case, so a test that needs it leaves by itself when it is not there.
#define NEEDS_SERVICE()                                 \
    if (!desktoptest::environment().available) return;  \
    static_cast<void>(0)
