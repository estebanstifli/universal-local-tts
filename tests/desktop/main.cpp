// Tests of the desktop application: its storage, the pieces that talk to Windows, the reader
// against the real service, and the application object with its windows.
//
//   UTTS_TEST_SERVICE      path of utts-service.exe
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
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>
#include <memory>
#include <vector>

#include <windows.h>

#include "support.h"
#include "utts.h"

namespace desktoptest {

namespace {

Environment g_environment;
HANDLE g_service = nullptr;
std::vector<std::unique_ptr<QTemporaryDir>> g_directories;

std::wstring g_program;
std::wstring g_endpoint;
std::wstring g_models;
std::wstring g_config;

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

bool launch(const std::wstring & models, const QStringList & arguments = {}) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    std::wstring command = L"\"" + g_program + L"\" --endpoint " + g_endpoint + L" --no-rest --models-dir \"" + models + L"\"";
    // Never the configuration of the user: a test that changes settings would write into it.
    if (!arguments.contains(QStringLiteral("--config"))) command += L" --config \"" + g_config + L"\"";
    for (const QString & option : arguments) {
        command += option.startsWith(QLatin1String("--")) ? L" " + option.toStdWString() : L" \"" + option.toStdWString() + L"\"";
    }
    if (!CreateProcessW(g_program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                        nullptr, &startup, &process)) {
        g_environment.reason = "cannot start the service (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    if (job()) AssignProcessToJobObject(job(), process.hProcess);
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    g_service = process.hProcess;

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

void shut_down() {
    if (!g_service) return;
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
    if (WaitForSingleObject(g_service, 10000) != WAIT_OBJECT_0) TerminateProcess(g_service, 1);
    CloseHandle(g_service);
    g_service = nullptr;
}

void set_up() {
    const QByteArray service = qgetenv("UTTS_TEST_SERVICE");
    const QByteArray models = qgetenv("UTTS_TEST_MODELS_DIR");
    if (service.isEmpty() || models.isEmpty()) {
        g_environment.reason = "UTTS_TEST_SERVICE and UTTS_TEST_MODELS_DIR are not set";
        // Nothing here may reach, or start, the service the user really runs.
        SetEnvironmentVariableW(L"UTTS_ENDPOINT", (L"utts-desktop-test-none-" + std::to_wstring(GetCurrentProcessId())).c_str());
        return;
    }
    g_environment.requested = true;

    // A private service: the reader finds it through UTTS_ENDPOINT.
    const std::wstring endpoint = L"utts-desktop-test-" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"UTTS_ENDPOINT", endpoint.c_str());
    g_program = QString::fromLocal8Bit(service).toStdWString();
    g_endpoint = endpoint;
    g_models = QString::fromLocal8Bit(models).toStdWString();
    const QString config = QDir(temp_dir()).filePath(QStringLiteral("config.json"));
    QFile config_file(config);
    if (!config_file.open(QIODevice::WriteOnly) || config_file.write("{}") != 2) {
        g_environment.reason = "cannot write a configuration file for the service";
        return;
    }
    config_file.close();
    g_config = QDir::toNativeSeparators(config).toStdWString();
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
        Sleep(2);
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

void stop_service() { shut_down(); }

bool start_service(const QString & models_dir, const QStringList & options) {
    return launch(models_dir.isEmpty() ? g_models : QDir::toNativeSeparators(models_dir).toStdWString(), options);
}

}  // namespace desktoptest

int main(int argc, char ** argv) {
    qputenv("UTTS_AUDIO_BACKEND", "null");
    QApplication application(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("UniversalTTS"));
    QCoreApplication::setApplicationName(QStringLiteral("ReaderTests"));
    QApplication::setStyle(QStringLiteral("Fusion"));
    QApplication::setQuitOnLastWindowClosed(false);

    // Not a test run: a look at how the selection of the program in front is captured.
    if (QCoreApplication::arguments().contains(QStringLiteral("--probe-selection"))) {
        return desktoptest::run_probe(QCoreApplication::arguments());
    }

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
