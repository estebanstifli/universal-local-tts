// Tests of the desktop application: its storage, the pieces that talk to the system, the reader
// against the real service, and the application object with its windows.
//
//   UTTS_TEST_SERVICE      path of the utts-service program
//   UTTS_TEST_MODELS_DIR   models directory with the default model
//
// Without them the tests that read aloud are skipped; with them, not being able to run those is
// a failure. Audio goes to miniaudio's null device (UTTS_AUDIO_BACKEND=null): the reader runs at
// the pace of a real sound card and nothing is heard.

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <cstdio>
#include <memory>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <csignal>
#ifdef Q_OS_LINUX
#include <sys/prctl.h>
#endif
#include <unistd.h>
#endif

#include "support.h"
#include "utts.h"

namespace desktoptest {

namespace {

Environment g_environment;
std::vector<std::unique_ptr<QTemporaryDir>> g_directories;

QString g_program;
QString g_endpoint;
QString g_models;
QString g_config;
// Where the private service keeps what it writes for the user: what it learned of the models,
// and the recorded voices. Never the folder of the person at the keyboard.
QString g_data;

// The command line of the private service. Never the configuration of the user: a test that
// changes settings would write into it.
QStringList service_arguments(const QString & models, const QStringList & arguments) {
    QStringList all = {QStringLiteral("--endpoint"), g_endpoint, QStringLiteral("--no-rest"), QStringLiteral("--models-dir"), models};
    if (!arguments.contains(QStringLiteral("--config"))) all << QStringLiteral("--config") << g_config;
    // Which voices a computer has of its own is not for these tests to depend on: the service
    // offers them only to the test that asks.
    if (!arguments.contains(QStringLiteral("--system-voices"))) all << QStringLiteral("--no-system-voices");
    return all + arguments;
}

bool came_up() {
    utts_connect_options options;
    utts_connect_options_init(&options);
    options.client_name = "desktop-tests";
    options.autostart = 0;
    options.timeout_ms = 20000;
    utts_client * client = nullptr;
    if (utts_connect(&options, &client) != UTTS_OK) {
        g_environment.reason = std::string("the service did not come up: ") + utts_last_error(nullptr);
        return false;
    }
    utts_disconnect(client);
    return true;
}

void ask_to_shut_down() {
    utts_connect_options options;
    utts_connect_options_init(&options);
    options.autostart = 0;
    utts_client * client = nullptr;
    if (utts_connect(&options, &client) == UTTS_OK) {
        char * answer = nullptr;
        utts_call_json(client, "shutdown", nullptr, &answer);
        utts_string_free(answer);
        utts_disconnect(client);
    }
}

#ifdef Q_OS_WIN
HANDLE g_service = nullptr;

// The service goes away with this process even when a test crashes: both are in a job that ends
// its processes when the last handle to it is closed.
HANDLE job() {
    static const HANDLE handle = [] {
        const HANDLE created = CreateJobObjectW(nullptr, nullptr);
        if (created) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(created, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        }
        return created;
    }();
    return handle;
}

bool launch(const QString & models, const QStringList & arguments = {}) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const std::wstring program = QDir::toNativeSeparators(g_program).toStdWString();
    std::wstring command = L"\"" + program + L"\"";
    for (const QString & option : service_arguments(QDir::toNativeSeparators(models), arguments)) {
        command += option.startsWith(QLatin1String("--")) ? L" " + option.toStdWString() : L" \"" + option.toStdWString() + L"\"";
    }
    // The service inherits this program's environment: its data folder is named in it for as
    // long as the service takes to start, and no longer, because the tests of the settings use
    // the same variable for the reader.
    wchar_t previous[1024];
    const DWORD length = GetEnvironmentVariableW(L"UTTS_DATA_DIR", previous, 1024);
    const bool had = length > 0 && length < 1024;
    SetEnvironmentVariableW(L"UTTS_DATA_DIR", QDir::toNativeSeparators(g_data).toStdWString().c_str());
    const BOOL created = CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                                        nullptr, nullptr, &startup, &process);
    SetEnvironmentVariableW(L"UTTS_DATA_DIR", had ? previous : nullptr);
    if (!created) {
        g_environment.reason = "cannot start the service (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    if (job()) AssignProcessToJobObject(job(), process.hProcess);
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    g_service = process.hProcess;
    return came_up();
}

void shut_down() {
    if (!g_service) return;
    ask_to_shut_down();
    if (WaitForSingleObject(g_service, 10000) != WAIT_OBJECT_0) TerminateProcess(g_service, 1);
    CloseHandle(g_service);
    g_service = nullptr;
}

void set_environment(const char * name, const QString & value) { SetEnvironmentVariableW(QString::fromLatin1(name).toStdWString().c_str(), value.toStdWString().c_str()); }
qint64 process_id() { return static_cast<qint64>(GetCurrentProcessId()); }
#else
std::unique_ptr<QProcess> g_service;

bool launch(const QString & models, const QStringList & arguments = {}) {
    g_service = std::make_unique<QProcess>();
#ifdef Q_OS_LINUX
    // The service goes away with this process even when a test crashes: the kernel ends it
    // when its parent dies.
    g_service->setChildProcessModifier([] { prctl(PR_SET_PDEATHSIG, SIGKILL); });
#endif
    g_service->setProcessChannelMode(QProcess::ForwardedChannels);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("UTTS_DATA_DIR"), g_data);
    g_service->setProcessEnvironment(environment);
    g_service->start(g_program, service_arguments(models, arguments));
    if (!g_service->waitForStarted(10000)) {
        g_environment.reason = "cannot start the service (" + g_service->errorString().toStdString() + ")";
        g_service.reset();
        return false;
    }
#ifdef Q_OS_MACOS
    // macOS has no way to tie the life of a process to its parent's. A small watcher, with
    // nothing of this program's open, ends the service when this process is gone: a service
    // left behind by a test that crashed would also keep whoever started the tests waiting.
    QProcess watcher;
    watcher.setStandardInputFile(QProcess::nullDevice());
    watcher.setStandardOutputFile(QProcess::nullDevice());
    watcher.setStandardErrorFile(QProcess::nullDevice());
    watcher.setProgram(QStringLiteral("/bin/sh"));
    // It leaves when the service ends in the ordinary way, and it ends nothing that is not the
    // service: the number of a process that is gone may be given to another one.
    watcher.setArguments(
        {QStringLiteral("-c"),
         QStringLiteral("while kill -0 %1 2>/dev/null && kill -0 %2 2>/dev/null; do sleep 1; done; "
                        "kill -0 %1 2>/dev/null || case \"$(ps -p %2 -o comm= 2>/dev/null)\" in *utts-service) kill -9 %2;; esac")
             .arg(getpid())
             .arg(g_service->processId())});
    watcher.startDetached();
#endif
    return came_up();
}

void shut_down() {
    if (!g_service) return;
    ask_to_shut_down();
    if (!g_service->waitForFinished(10000)) {
        g_service->kill();
        g_service->waitForFinished(5000);
    }
    g_service.reset();
}

void set_environment(const char * name, const QString & value) { qputenv(name, value.toLocal8Bit()); }
qint64 process_id() { return static_cast<qint64>(getpid()); }
#endif

void set_up() {
    const QByteArray service = qgetenv("UTTS_TEST_SERVICE");
    const QByteArray models = qgetenv("UTTS_TEST_MODELS_DIR");
    if (service.isEmpty() || models.isEmpty()) {
        g_environment.reason = "UTTS_TEST_SERVICE and UTTS_TEST_MODELS_DIR are not set";
        g_data = QDir(temp_dir()).filePath(QStringLiteral("data"));
        // Nothing here may reach, or start, the service the user really runs.
        set_environment("UTTS_ENDPOINT", QStringLiteral("utts-desktop-test-none-%1").arg(process_id()));
        return;
    }
    g_environment.requested = true;

    // A private service: the reader finds it through UTTS_ENDPOINT.
    g_endpoint = QStringLiteral("utts-desktop-test-%1").arg(process_id());
    set_environment("UTTS_ENDPOINT", g_endpoint);
    g_program = QString::fromLocal8Bit(service);
    g_models = QString::fromLocal8Bit(models);
    const QString config = QDir(temp_dir()).filePath(QStringLiteral("config.json"));
    QFile config_file(config);
    if (!config_file.open(QIODevice::WriteOnly) || config_file.write("{}") != 2) {
        g_environment.reason = "cannot write a configuration file for the service";
        return;
    }
    config_file.close();
    g_config = QDir::toNativeSeparators(config);
    g_data = QDir(temp_dir()).filePath(QStringLiteral("data"));
    QDir().mkpath(g_data);
    g_environment.available = launch(g_models);
}

void tear_down() {
    g_directories.clear();
    shut_down();
}

}  // namespace

const Environment & environment() { return g_environment; }

bool wait_until(const std::function<bool()> & done, int timeout_ms) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > timeout_ms) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
    return true;
}

void wait(int milliseconds) {
    wait_until([] { return false; }, milliseconds);
}

QString temp_dir() {
    g_directories.push_back(std::make_unique<QTemporaryDir>());
    return g_directories.back()->path();
}

#ifdef Q_OS_WIN
Foreground::Foreground(quintptr window) : window_(window), previous_(reinterpret_cast<quintptr>(GetForegroundWindow())) {
    const HWND target = reinterpret_cast<HWND>(window);
    SetForegroundWindow(target);
    wait_until([target] { return GetForegroundWindow() == target; }, 600);
}

Foreground::~Foreground() {
    const HWND previous = reinterpret_cast<HWND>(previous_);
    if (held() && previous && IsWindow(previous)) SetForegroundWindow(previous);
}

bool Foreground::held() const { return GetForegroundWindow() == reinterpret_cast<HWND>(window_); }

void ask_to_close(quintptr window) { PostMessageW(reinterpret_cast<HWND>(window), WM_CLOSE, 0, 0); }

#elif defined(Q_OS_LINUX)
// The test desktop has no user at work in it: nothing to ask and nothing to give back.
Foreground::Foreground(quintptr window) : window_(window) {}
Foreground::~Foreground() = default;
bool Foreground::held() const { return true; }
#endif

void stop_service() { shut_down(); }

QString service_voices_dir() { return QDir(g_data).filePath(QStringLiteral("voices")); }

bool start_service(const QString & models_dir, const QStringList & options) {
    return launch(models_dir.isEmpty() ? g_models : models_dir, options);
}

}  // namespace desktoptest

int main(int argc, char ** argv) {
    qputenv("UTTS_AUDIO_BACKEND", "null");
    QApplication application(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("UniversalTTS"));
    QCoreApplication::setApplicationName(QStringLiteral("ReaderTests"));
    QApplication::setStyle(QStringLiteral("Fusion"));
    QApplication::setQuitOnLastWindowClosed(false);

    // Not a test run: pictures of the windows, drawn into files without showing them.
    if (QCoreApplication::arguments().contains(QStringLiteral("--pictures"))) {
        const int result = desktoptest::run_pictures(QCoreApplication::arguments());
        desktoptest::tear_down();
        return result;
    }

    // Not a test run: a look at how the selection of the program in front is captured.
#ifdef Q_OS_WIN
    if (QCoreApplication::arguments().contains(QStringLiteral("--probe-selection"))) {
        return desktoptest::run_probe(QCoreApplication::arguments());
    }
#endif

#ifdef Q_OS_MACOS
    if (QCoreApplication::arguments().contains(QStringLiteral("--hold-shortcut"))) return desktoptest::hold_shortcut();
#endif

    desktoptest::set_up();
    const desktoptest::Environment & environment = desktoptest::environment();
    if (!environment.available) {
        std::printf("%s: the tests that read aloud %s: %s\n", environment.requested ? "ERROR" : "NOTE",
                    environment.requested ? "cannot run" : "are skipped", environment.reason.c_str());
    }
    int result = 1;
    {
        doctest::Context context(argc, argv);
        result = context.run();
    }
    if (environment.requested && !environment.available) result = 1;
    desktoptest::tear_down();
    return result;
}
