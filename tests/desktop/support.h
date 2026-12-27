// What the desktop application's tests share.
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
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

// Records what a signal carried each time it was sent.
template <typename... Arguments>
class Spy {
public:
    template <typename Object, typename Signal>
    Spy(Object * object, Signal signal) {
        QObject::connect(object, signal, object, [this](const Arguments &... arguments) { calls.emplace_back(arguments...); });
    }
    int count() const { return static_cast<int>(calls.size()); }
    std::vector<std::tuple<Arguments...>> calls;
};

// The --probe-selection tool; see probe.cpp.
int run_probe(const QStringList & arguments);

// Stops and starts the private service, for the tests of what happens when it goes away.
// `models_dir` starts it with another models folder than the real one, an empty one for example.
void stop_service();
bool start_service(const QString & models_dir = QString());

}  // namespace desktoptest

// The service is set up in main(), after doctest has evaluated the decorators of every test
// case, so a test that needs it leaves by itself when it is not there.
#define NEEDS_SERVICE()                                 \
    if (!desktoptest::environment().available) return;  \
    static_cast<void>(0)
