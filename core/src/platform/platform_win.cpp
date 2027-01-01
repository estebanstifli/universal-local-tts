#ifdef _WIN32

#include "utts/core/platform/platform.h"

#include <windows.h>

#include <aclapi.h>
#include <bcrypt.h>
#include <dxgi.h>
#include <psapi.h>
#include <sddl.h>
#include <shlobj.h>

#include <cstdlib>
#include <exception>
#include <process.h>
#include <fstream>

#include "utts/core/error.h"

namespace utts::platform {

namespace {

std::wstring widen(const std::string & utf8) {
    if (utf8.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), size);
    return wide;
}

std::string narrow(const std::wstring & wide) {
    if (wide.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), size, nullptr, nullptr);
    return utf8;
}

std::wstring current_user_sid() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buffer(size);
    std::wstring result;
    if (GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer.data())->User.Sid, &text)) {
            result = text;
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return result;
}

}  // namespace

std::filesystem::path user_data_dir() {
    // UTTS_DATA_DIR, when it is a full path, is the folder.
    wchar_t chosen[1024];
    const DWORD length = GetEnvironmentVariableW(L"UTTS_DATA_DIR", chosen, 1024);
    if (length > 0 && length < 1024) {
        const std::filesystem::path folder(std::wstring(chosen, length));
        if (folder.is_absolute()) return folder;
    }
    PWSTR raw = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &raw))) {
        base = raw;
    }
    CoTaskMemFree(raw);
    if (base.empty()) base = std::filesystem::temp_directory_path();
    return base / L"UniversalTTS";
}

std::filesystem::path user_config_dir() { return user_data_dir(); }

std::filesystem::path executable_path() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) return {};
        if (length < buffer.size()) {
            buffer.resize(length);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    return std::filesystem::path(buffer);
}

std::filesystem::path executable_dir() {
    const std::filesystem::path program = executable_path();
    return program.empty() ? std::filesystem::current_path() : program.parent_path();
}

std::string utf8_from_path(const std::filesystem::path & path) { return narrow(path.wstring()); }
std::filesystem::path path_from_utf8(const std::string & utf8) { return std::filesystem::path(widen(utf8)); }

std::string path_for_narrow_api(const std::filesystem::path & path) {
    const UINT code_page = GetACP();
    if (code_page == CP_UTF8) return utf8_from_path(path);
    // The text in the code page, or nothing when a letter of it does not exist there.
    const auto in_code_page = [code_page](const std::wstring & text, std::string & out) {
        out.clear();
        if (text.empty()) return true;
        BOOL lost = FALSE;
        const int size =
            WideCharToMultiByte(code_page, WC_NO_BEST_FIT_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, &lost);
        if (size <= 0 || lost) return false;
        out.resize(static_cast<size_t>(size));
        WideCharToMultiByte(code_page, WC_NO_BEST_FIT_CHARS, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, &lost);
        return lost == FALSE;
    };
    const std::wstring wide = path.wstring();
    std::string text;
    if (in_code_page(wide, text)) return text;
    // Where the drive keeps short names, the short name of a file is made of plain letters.
    std::wstring brief(32768, L'\0');
    const DWORD length = GetShortPathNameW(wide.c_str(), brief.data(), static_cast<DWORD>(brief.size()));
    if (length > 0 && length < brief.size()) {
        brief.resize(length);
        if (in_code_page(brief, text)) return text;
    }
    throw Error(ErrorCode::IoError, "'" + utf8_from_path(path) +
                                        "' has letters in its name that this version of Windows cannot hand to the speech "
                                        "engine. Keep the models in a folder named with plain letters, or use Windows 10 "
                                        "version 1903 or later");
}

MemoryInfo system_memory() {
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    MemoryInfo info;
    if (GlobalMemoryStatusEx(&status)) {
        info.total_bytes = status.ullTotalPhys;
        info.available_bytes = status.ullAvailPhys;
    }
    return info;
}

ProcessMemory process_memory() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    ProcessMemory memory;
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters), sizeof(counters))) {
        memory.resident_bytes = counters.WorkingSetSize;
        memory.peak_resident_bytes = counters.PeakWorkingSetSize;
        memory.private_bytes = counters.PrivateUsage;
    }
    return memory;
}

void trim_process_memory() {
    HeapCompact(GetProcessHeap(), 0);
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

uint32_t process_id() { return GetCurrentProcessId(); }

namespace {

// One argument, the way CommandLineToArgvW and the C runtime take a command line apart.
void append_argument(std::wstring & command, const std::wstring & argument) {
    if (!command.empty()) command.push_back(L' ');
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        command += argument;
        return;
    }
    command.push_back(L'"');
    size_t backslashes = 0;
    for (const wchar_t c : argument) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        // Backslashes count for themselves, except before a quotation mark.
        command.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        backslashes = 0;
        command.push_back(c);
    }
    command.append(backslashes * 2, L'\\');
    command.push_back(L'"');
}

}  // namespace

ProgramRun run_program(const std::filesystem::path & program, const std::vector<std::string> & arguments,
                       std::chrono::milliseconds timeout, const std::function<bool()> & cancelled) {
    ProgramRun run;
    std::wstring command;
    append_argument(command, program.wstring());
    for (const std::string & argument : arguments) append_argument(command, widen(argument));

    // A job that ends with this process: the program is not left behind when this one is stopped.
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const std::wstring directory = program.parent_path().wstring();
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                        directory.empty() ? nullptr : directory.c_str(), &startup, &process)) {
        if (job) CloseHandle(job);
        return run;
    }
    run.started = true;
    if (job) AssignProcessToJobObject(job, process.hProcess);
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        if (WaitForSingleObject(process.hProcess, 100) == WAIT_OBJECT_0) {
            DWORD code = 0;
            GetExitCodeProcess(process.hProcess, &code);
            run.ended = true;
            run.exit_code = static_cast<long long>(code);
            break;
        }
        run.timed_out = std::chrono::steady_clock::now() >= deadline;
        if (run.timed_out || (cancelled && cancelled())) {
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, 5000);
            break;
        }
    }
    CloseHandle(process.hProcess);
    if (job) CloseHandle(job);
    return run;
}

void fail_quietly() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    // abort() says what it has to say on stderr and asks nobody whether to send a report.
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
}

namespace {

std::string registry_text(HKEY root, const wchar_t * key, const wchar_t * value) {
    wchar_t text[512];
    DWORD size = sizeof(text);
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, text, &size) != ERROR_SUCCESS) return {};
    std::string out = narrow(text);
    // Processor names come padded with spaces.
    while (!out.empty() && out.back() == ' ') out.pop_back();
    size_t start = 0;
    while (start < out.size() && out[start] == ' ') ++start;
    return out.substr(start);
}

}  // namespace

SystemInfo system_info() {
    SystemInfo info;
    const wchar_t * const version_key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    std::string product = registry_text(HKEY_LOCAL_MACHINE, version_key, L"ProductName");
    const std::string release = registry_text(HKEY_LOCAL_MACHINE, version_key, L"DisplayVersion");
    const std::string build = registry_text(HKEY_LOCAL_MACHINE, version_key, L"CurrentBuild");
    // Windows 11 still calls itself Windows 10 there; the build number is what tells them apart.
    if (std::atoi(build.c_str()) >= 22000 && product.rfind("Windows 10", 0) == 0) product[9] = '1';
    info.system = product.empty() ? "Windows" : product;
    if (!release.empty()) info.system += " " + release;
    if (!build.empty()) info.system += " (build " + build + ")";
    info.processor = registry_text(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    info.logical_processors = system.dwNumberOfProcessors;
    SYSTEM_POWER_STATUS power{};
    // 128: the computer has no battery. An ACLineStatus of 255 is "unknown".
    if (GetSystemPowerStatus(&power) && !(power.BatteryFlag & 128) && power.BatteryFlag != 255 && power.ACLineStatus <= 1) {
        info.on_battery = power.ACLineStatus == 0 ? 1 : 0;
    }
    return info;
}

unsigned physical_core_count() {
    DWORD size = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &size);
    std::vector<BYTE> buffer(size);
    unsigned cores = 0;
    if (size && GetLogicalProcessorInformationEx(RelationProcessorCore,
            reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()), &size)) {
        for (DWORD offset = 0; offset < size;) {
            const auto * info = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data() + offset);
            if (info->Relationship == RelationProcessorCore) ++cores;
            offset += info->Size;
        }
    }
    if (cores == 0) {
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        cores = system.dwNumberOfProcessors;
    }
    return cores ? cores : 1;
}

std::vector<GpuInfo> enumerate_gpus() {
    std::vector<GpuInfo> gpus;
    IDXGIFactory1 * factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory)))) return gpus;
    IDXGIAdapter1 * adapter = nullptr;
    for (UINT index = 0; factory->EnumAdapters1(index, &adapter) != DXGI_ERROR_NOT_FOUND; ++index) {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc))) {
            GpuInfo gpu;
            gpu.name = narrow(desc.Description);
            gpu.dedicated_memory_bytes = desc.DedicatedVideoMemory;
            gpu.shared_memory_bytes = desc.SharedSystemMemory;
            gpu.software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
            switch (desc.VendorId) {
                case 0x10DE: gpu.vendor = "nvidia"; break;
                case 0x1002: case 0x1022: gpu.vendor = "amd"; break;
                case 0x8086: gpu.vendor = "intel"; break;
                default: break;
            }
            gpus.push_back(std::move(gpu));
        }
        adapter->Release();
    }
    factory->Release();
    return gpus;
}

struct InstanceLock::Impl {
    HANDLE mutex = nullptr;
};

std::unique_ptr<InstanceLock> InstanceLock::try_acquire(const std::string & name) {
    // "Local\" scopes the mutex to the logon session; the SID keeps users apart on shared sessions.
    const std::wstring full = L"Local\\" + widen(name) + L"-" + current_user_sid();
    HANDLE mutex = CreateMutexW(nullptr, TRUE, full.c_str());
    if (!mutex) return nullptr;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return nullptr;
    }
    std::unique_ptr<InstanceLock> lock(new InstanceLock());
    lock->impl_ = std::make_unique<Impl>();
    lock->impl_->mutex = mutex;
    return lock;
}

InstanceLock::~InstanceLock() {
    if (impl_ && impl_->mutex) {
        ReleaseMutex(impl_->mutex);
        CloseHandle(impl_->mutex);
    }
}

std::string random_hex(size_t bytes) {
    std::vector<unsigned char> buffer(bytes);
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, buffer.data(), static_cast<ULONG>(buffer.size()),
                                        BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        throw Error(ErrorCode::Internal, "system random number generator failed");
    }
    static const char digits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(bytes * 2);
    for (unsigned char byte : buffer) {
        hex.push_back(digits[byte >> 4]);
        hex.push_back(digits[byte & 0x0F]);
    }
    return hex;
}

void write_private_file(const std::filesystem::path & path, const std::string & contents) {
    std::filesystem::create_directories(path.parent_path());
    // Protected DACL granting access only to the current user: no inherited entries apply.
    const std::wstring sddl = L"D:P(A;;FA;;;" + current_user_sid() + L")";
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
        attributes.lpSecurityDescriptor = descriptor;
    }
    DeleteFileW(path.c_str());  // CREATE_ALWAYS would keep the ACL of an existing file
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, descriptor ? &attributes : nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (descriptor) LocalFree(descriptor);
    if (file == INVALID_HANDLE_VALUE) {
        throw Error(ErrorCode::IoError, "cannot create " + utf8_from_path(path));
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(file, contents.data(), static_cast<DWORD>(contents.size()), &written, nullptr);
    CloseHandle(file);
    if (!ok || written != contents.size()) {
        throw Error(ErrorCode::IoError, "cannot write " + utf8_from_path(path));
    }
}

void set_environment_for_libraries(const std::string & name, const std::string & value) {
    _putenv_s(name.c_str(), value.c_str());
    // Every C runtime keeps a copy of the environment of its own. A library built with the shared
    // release runtime does not see what a program built with another one sets (a debug build, or
    // one with the runtime linked in), so that runtime is told as well.
    if (const HMODULE runtime = GetModuleHandleW(L"ucrtbase.dll")) {
        using PutEnv = int(__cdecl *)(const char *, const char *);
        const auto put = reinterpret_cast<PutEnv>(reinterpret_cast<void *>(GetProcAddress(runtime, "_putenv_s")));
        if (put) put(name.c_str(), value.c_str());
    }
}

bool rename_on_same_drive(const std::filesystem::path & from, const std::filesystem::path & to) {
    // No MOVEFILE_COPY_ALLOWED: another drive is refused. No MOVEFILE_REPLACE_EXISTING: so is a
    // file that is there.
    return MoveFileExW(from.c_str(), to.c_str(), 0) != 0;
}

// ---- A thread with a stack of a given size ------------------------------------------------------

namespace {

unsigned __stdcall run_thread_body(void * given) {
    const std::unique_ptr<std::function<void()>> body(static_cast<std::function<void()> *>(given));
    (*body)();
    return 0;
}

}  // namespace

Thread::Thread(std::function<void()> body, size_t stack_bytes) {
    auto owned = std::make_unique<std::function<void()>>(std::move(body));
    unsigned id = 0;
    // The size is what is set aside, not what is taken at once: memory is used as the stack grows.
    const uintptr_t thread = _beginthreadex(nullptr, static_cast<unsigned>(stack_bytes), run_thread_body, owned.get(),
                                            STACK_SIZE_PARAM_IS_A_RESERVATION, &id);
    if (thread == 0) throw Error(ErrorCode::Internal, "a thread could not be started");
    owned.release();
    handle_ = thread;
    id_ = id;
    started_ = true;
}

Thread::Thread(Thread && other) noexcept : handle_(other.handle_), id_(other.id_), started_(other.started_) { other.started_ = false; }

Thread & Thread::operator=(Thread && other) noexcept {
    if (this != &other) {
        if (started_) std::terminate();
        handle_ = other.handle_;
        id_ = other.id_;
        started_ = other.started_;
        other.started_ = false;
    }
    return *this;
}

Thread::~Thread() {
    if (started_) std::terminate();
}

void Thread::join() {
    if (!started_) return;
    WaitForSingleObject(reinterpret_cast<HANDLE>(handle_), INFINITE);
    CloseHandle(reinterpret_cast<HANDLE>(handle_));
    started_ = false;
}

bool Thread::is_current() const { return started_ && GetCurrentThreadId() == static_cast<DWORD>(id_); }

}  // namespace utts::platform

#endif  // _WIN32
