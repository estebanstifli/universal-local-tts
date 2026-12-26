#include "utts/core/error.h"
#include "utts/ipc/client.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace utts::ipc {

const char * service_executable_name() noexcept {
#ifdef _WIN32
    return "utts-service.exe";
#else
    return "utts-service";
#endif
}

#ifdef _WIN32

void start_service(const std::filesystem::path & service_executable, const std::string & endpoint) {
    std::error_code ec;
    if (!std::filesystem::exists(service_executable, ec)) {
        throw Error(ErrorCode::IoError, "service executable not found: " + service_executable.string());
    }
    std::wstring command = L"\"" + service_executable.wstring() + L"\"";
    if (!endpoint.empty()) {
        const int size = MultiByteToWideChar(CP_UTF8, 0, endpoint.data(), static_cast<int>(endpoint.size()), nullptr, 0);
        std::wstring wide(static_cast<size_t>(size), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, endpoint.data(), static_cast<int>(endpoint.size()), wide.data(), size);
        command += L" --endpoint \"" + wide + L"\"";
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const std::wstring directory = service_executable.parent_path().wstring();
    // Detached and windowless: the service must outlive whichever application first needed it,
    // and must not inherit that application's handles.
    const BOOL ok = CreateProcessW(service_executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                                   DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW, nullptr,
                                   directory.empty() ? nullptr : directory.c_str(), &startup, &process);
    if (!ok) {
        throw Error(ErrorCode::IoError, "cannot start the TTS service (error " + std::to_string(GetLastError()) + ")");
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

#else

void start_service(const std::filesystem::path & service_executable, const std::string & endpoint) {
    if (access(service_executable.c_str(), X_OK) != 0) {
        throw Error(ErrorCode::IoError, "service executable not found: " + service_executable.string());
    }
    // Double fork so the service is reparented to init and never becomes a zombie of the caller.
    const pid_t child = fork();
    if (child < 0) throw Error(ErrorCode::IoError, "cannot start the TTS service: fork failed");
    if (child == 0) {
        setsid();
        const pid_t grandchild = fork();
        if (grandchild != 0) _exit(grandchild < 0 ? 1 : 0);
        const int null_fd = open("/dev/null", O_RDWR);
        if (null_fd >= 0) {
            dup2(null_fd, STDIN_FILENO);
            dup2(null_fd, STDOUT_FILENO);
            dup2(null_fd, STDERR_FILENO);
            if (null_fd > STDERR_FILENO) close(null_fd);
        }
        if (endpoint.empty()) {
            execl(service_executable.c_str(), service_executable.c_str(), static_cast<char *>(nullptr));
        } else {
            execl(service_executable.c_str(), service_executable.c_str(), "--endpoint", endpoint.c_str(),
                  static_cast<char *>(nullptr));
        }
        _exit(127);
    }
    int status = 0;
    waitpid(child, &status, 0);
}

#endif

std::unique_ptr<Client> connect_or_start(const ConnectOptions & options, const std::filesystem::path & service_executable,
                                         int startup_timeout_ms) {
    try {
        ConnectOptions quick = options;
        quick.timeout_ms = std::min(options.timeout_ms, 300);
        return Client::connect(quick);
    } catch (const Error & e) {
        if (e.code() != ErrorCode::NotConnected || service_executable.empty()) throw;
    }
    start_service(service_executable, options.endpoint);
    ConnectOptions patient = options;
    patient.timeout_ms = startup_timeout_ms;
    return Client::connect(patient);
}

}  // namespace utts::ipc
