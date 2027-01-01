#ifndef _WIN32

#include "utts/core/platform/platform.h"

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <malloc/malloc.h>
#include <sys/sysctl.h>
#else
#include <malloc.h>
#endif

#include "utts/core/error.h"

namespace utts::platform {

namespace {

std::filesystem::path home_dir() {
    if (const char * home = std::getenv("HOME"); home && *home) return home;
    return std::filesystem::temp_directory_path();
}

#if !defined(__APPLE__)
// An XDG base directory: the variable when it holds an absolute path, the default otherwise.
std::filesystem::path env_dir(const char * name, const std::filesystem::path & fallback) {
    if (const char * value = std::getenv(name); value && *value == '/') return value;
    return fallback;
}
#endif

// UTTS_DATA_DIR, when it is a full path: the one folder for everything kept for the user.
std::filesystem::path chosen_dir() {
    if (const char * value = std::getenv("UTTS_DATA_DIR"); value && *value == '/') return value;
    return {};
}

}  // namespace

std::filesystem::path user_data_dir() {
    if (const std::filesystem::path chosen = chosen_dir(); !chosen.empty()) return chosen;
#if defined(__APPLE__)
    return home_dir() / "Library" / "Application Support" / "UniversalTTS";
#else
    return env_dir("XDG_DATA_HOME", home_dir() / ".local" / "share") / "universal-tts";
#endif
}

std::filesystem::path user_config_dir() {
    if (const std::filesystem::path chosen = chosen_dir(); !chosen.empty()) return chosen;
#if defined(__APPLE__)
    return user_data_dir();
#else
    return env_dir("XDG_CONFIG_HOME", home_dir() / ".config") / "universal-tts";
#endif
}

std::filesystem::path executable_path() {
#if defined(__APPLE__)
    char buffer[4096];
    uint32_t size = sizeof(buffer);
    if (_NSGetExecutablePath(buffer, &size) == 0) {
        std::error_code ec;
        const auto resolved = std::filesystem::canonical(buffer, ec);
        if (!ec) return resolved;
    }
    return {};
#else
    std::error_code ec;
    const auto resolved = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path() : resolved;
#endif
}

std::filesystem::path executable_dir() {
    const std::filesystem::path program = executable_path();
    return program.empty() ? std::filesystem::current_path() : program.parent_path();
}

std::string utf8_from_path(const std::filesystem::path & path) { return path.string(); }
std::filesystem::path path_from_utf8(const std::string & utf8) { return std::filesystem::path(utf8); }
std::string path_for_narrow_api(const std::filesystem::path & path) { return path.string(); }

MemoryInfo system_memory() {
    MemoryInfo info;
#if defined(__APPLE__)
    uint64_t total = 0;
    size_t length = sizeof(total);
    sysctlbyname("hw.memsize", &total, &length, nullptr, 0);
    info.total_bytes = total;
    vm_statistics64_data_t stats{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&stats), &count) == KERN_SUCCESS) {
        const uint64_t page = static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
        info.available_bytes = (static_cast<uint64_t>(stats.free_count) + stats.inactive_count) * page;
    }
#else
    std::ifstream meminfo("/proc/meminfo");
    std::string key;
    uint64_t value = 0;
    std::string unit;
    while (meminfo >> key >> value >> unit) {
        if (key == "MemTotal:") info.total_bytes = value * 1024;
        else if (key == "MemAvailable:") info.available_bytes = value * 1024;
    }
#endif
    return info;
}

ProcessMemory process_memory() {
    ProcessMemory memory;
#if defined(__APPLE__)
    task_vm_info_data_t info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
        memory.resident_bytes = info.resident_size;
        memory.peak_resident_bytes = info.resident_size_peak;
        // The footprint is what Activity Monitor calls "Memory": the pages this process alone
        // keeps alive, compressed ones included. macOS has no commit charge to report, so
        // memory that was reserved and never touched does not count here.
        memory.private_bytes = info.phys_footprint;
    }
#else
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        std::istringstream fields(line);
        std::string key;
        uint64_t value = 0;
        fields >> key >> value;
        if (key == "VmRSS:") memory.resident_bytes = value * 1024;
        else if (key == "VmHWM:") memory.peak_resident_bytes = value * 1024;
        else if (key == "VmData:") memory.private_bytes = value * 1024;
    }
#endif
    return memory;
}

void trim_process_memory() {
#if defined(__GLIBC__)
    malloc_trim(0);
#elif defined(__APPLE__)
    malloc_zone_pressure_relief(nullptr, 0);
#endif
}

uint32_t process_id() { return static_cast<uint32_t>(getpid()); }

ProgramRun run_program(const std::filesystem::path & program, const std::vector<std::string> & arguments,
                       std::chrono::milliseconds timeout, const std::function<bool()> & cancelled) {
    ProgramRun run;
    std::vector<std::string> words{program.string()};
    words.insert(words.end(), arguments.begin(), arguments.end());
    std::vector<char *> argv;
    for (std::string & word : words) argv.push_back(word.data());
    argv.push_back(nullptr);

    long limit = sysconf(_SC_OPEN_MAX);
    if (limit < 0 || limit > 65536) limit = 65536;
    const pid_t child = fork();
    if (child < 0) return run;
    if (child == 0) {
        // Only what a signal handler may call, from here to execv: other threads of this process
        // held locks that nobody will release in this copy of it. The program gets the three
        // standard descriptors and no other: not the sockets clients are served on.
        for (int fd = 3; fd < static_cast<int>(limit); ++fd) close(fd);
        execv(argv[0], argv.data());
        _exit(127);
    }
    run.started = true;

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        int status = 0;
        const pid_t ended = waitpid(child, &status, WNOHANG);
        if (ended == child || (ended < 0 && errno != EINTR)) {
            run.ended = ended == child;
            if (run.ended) run.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
            // What the copy of this process answers when the program could not be run at all.
            if (run.ended && run.exit_code == 127) run.started = false;
            break;
        }
        run.timed_out = std::chrono::steady_clock::now() >= deadline;
        if (run.timed_out || (cancelled && cancelled())) {
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
            }
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return run;
}

void fail_quietly() {
    // No core file of a failure that the process which started this one reads and reports.
    struct rlimit none {};
    setrlimit(RLIMIT_CORE, &none);
}

SystemInfo system_info() {
    SystemInfo info;
    info.logical_processors = std::thread::hardware_concurrency();
#if defined(__APPLE__)
    const auto text_of = [](const char * name) {
        char text[256];
        size_t length = sizeof(text);
        return sysctlbyname(name, text, &length, nullptr, 0) == 0 ? std::string(text) : std::string();
    };
    const std::string version = text_of("kern.osproductversion");
    info.system = version.empty() ? "macOS" : "macOS " + version;
    info.processor = text_of("machdep.cpu.brand_string");
#else
    const auto value_after = [](const std::string & line, char separator) {
        const size_t at = line.find(separator);
        if (at == std::string::npos) return std::string();
        std::string value = line.substr(at + 1);
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t' || value.front() == '"')) value.erase(value.begin());
        while (!value.empty() && (value.back() == ' ' || value.back() == '"' || value.back() == '\r')) value.pop_back();
        return value;
    };
    std::string line;
    std::ifstream release("/etc/os-release");
    while (std::getline(release, line)) {
        if (line.rfind("PRETTY_NAME=", 0) == 0) info.system = value_after(line, '=');
    }
    if (info.system.empty()) info.system = "Linux";
    std::ifstream cpuinfo("/proc/cpuinfo");
    while (std::getline(cpuinfo, line)) {
        if (line.rfind("model name", 0) == 0) {
            info.processor = value_after(line, ':');
            break;
        }
    }
    // A battery that is being used up says so; one that is charging or full is on the mains.
    std::error_code ec;
    for (const auto & supply : std::filesystem::directory_iterator("/sys/class/power_supply", ec)) {
        std::string type, status;
        std::ifstream(supply.path() / "type") >> type;
        if (type != "Battery") continue;
        std::ifstream(supply.path() / "status") >> status;
        if (status.empty()) continue;
        if (status == "Discharging") info.on_battery = 1;
        else if (info.on_battery < 0) info.on_battery = 0;
    }
#endif
    return info;
}

unsigned physical_core_count() {
#if defined(__APPLE__)
    int cores = 0;
    size_t length = sizeof(cores);
    if (sysctlbyname("hw.physicalcpu", &cores, &length, nullptr, 0) == 0 && cores > 0) {
        return static_cast<unsigned>(cores);
    }
#else
    std::ifstream cpuinfo("/proc/cpuinfo");
    std::string line;
    std::set<std::pair<int, int>> cores;
    int physical = 0, core = -1;
    while (std::getline(cpuinfo, line)) {
        if (line.rfind("physical id", 0) == 0) physical = std::atoi(line.substr(line.find(':') + 1).c_str());
        else if (line.rfind("core id", 0) == 0) core = std::atoi(line.substr(line.find(':') + 1).c_str());
        else if (line.empty() && core >= 0) {
            cores.insert({physical, core});
            core = -1;
        }
    }
    if (!cores.empty()) return static_cast<unsigned>(cores.size());
#endif
    const unsigned logical = std::thread::hardware_concurrency();
    return logical ? logical : 1;
}

std::vector<GpuInfo> enumerate_gpus() {
    // Hardware enumeration is not implemented on POSIX yet; the engine still selects its backend.
    return {};
}

struct InstanceLock::Impl {
    int fd = -1;
    std::filesystem::path path;
};

namespace {

// Where the lock files are: a folder of this user that does not outlive the session, as the
// socket of the service is by default, and not the folder of what is kept for the user. A
// service started with an endpoint, a configuration and models of its own, as the tests start
// theirs, then leaves that folder alone.
std::filesystem::path lock_dir() {
    if (const char * runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime == '/') {
        return std::filesystem::path(runtime) / "universal-tts";
    }
#if defined(__APPLE__)
    // macOS has no such variable. It has a temporary folder for each user, asked of the system
    // and not read from TMPDIR, so that two copies agree on it however they were started.
    char known[1024];
    const size_t length = confstr(_CS_DARWIN_USER_TEMP_DIR, known, sizeof(known));
    if (length > 0 && length <= sizeof(known)) {
        const std::filesystem::path dir = std::filesystem::path(known) / ("universal-tts-" + std::to_string(geteuid()));
        struct stat info {};
        if ((::mkdir(dir.c_str(), 0700) == 0 || errno == EEXIST) && ::lstat(dir.c_str(), &info) == 0 && S_ISDIR(info.st_mode) &&
            info.st_uid == geteuid() && (info.st_mode & (S_IWGRP | S_IWOTH)) == 0) {
            return dir;
        }
    }
#endif
    return user_data_dir();
}

}  // namespace

std::unique_ptr<InstanceLock> InstanceLock::try_acquire(const std::string & name) {
    const std::filesystem::path dir = lock_dir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    ::chmod(dir.c_str(), 0700);
    const std::filesystem::path path = dir / (name + ".lock");
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return nullptr;
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        return nullptr;
    }
    std::unique_ptr<InstanceLock> lock(new InstanceLock());
    lock->impl_ = std::make_unique<Impl>();
    lock->impl_->fd = fd;
    lock->impl_->path = path;
    return lock;
}

InstanceLock::~InstanceLock() {
    if (impl_ && impl_->fd >= 0) {
        ::flock(impl_->fd, LOCK_UN);
        ::close(impl_->fd);
    }
}

std::string random_hex(size_t bytes) {
    std::ifstream urandom("/dev/urandom", std::ios::binary);
    std::string buffer(bytes, '\0');
    urandom.read(buffer.data(), static_cast<std::streamsize>(bytes));
    if (!urandom) throw Error(ErrorCode::Internal, "cannot read /dev/urandom");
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
    ::unlink(path.c_str());
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) throw Error(ErrorCode::IoError, "cannot create " + path.string());
    const ssize_t written = ::write(fd, contents.data(), contents.size());
    ::close(fd);
    if (written != static_cast<ssize_t>(contents.size())) {
        throw Error(ErrorCode::IoError, "cannot write " + path.string());
    }
}

void set_environment_for_libraries(const std::string & name, const std::string & value) {
    setenv(name.c_str(), value.c_str(), 1);
}

bool rename_on_same_drive(const std::filesystem::path & from, const std::filesystem::path & to) {
    // rename() writes over a file that is there, so that is looked at first. Another file system
    // is refused by rename() itself, with EXDEV.
    struct stat there {};
    if (::lstat(to.c_str(), &there) == 0) return false;
    return ::rename(from.c_str(), to.c_str()) == 0;
}

// ---- A thread with a stack of a given size ------------------------------------------------------

namespace {

void * run_thread_body(void * given) {
    const std::unique_ptr<std::function<void()>> body(static_cast<std::function<void()> *>(given));
    (*body)();
    return nullptr;
}

}  // namespace

Thread::Thread(std::function<void()> body, size_t stack_bytes) {
    static_assert(sizeof(pthread_t) <= sizeof(uintptr_t), "a pthread_t is kept in a uintptr_t");
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) throw Error(ErrorCode::Internal, "a thread could not be started");
    // The system rounds it to whole pages; one it refuses leaves the size it gives by itself.
    const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    pthread_attr_setstacksize(&attributes, (stack_bytes + page - 1) / page * page);
    auto owned = std::make_unique<std::function<void()>>(std::move(body));
    pthread_t thread{};
    const int failed = pthread_create(&thread, &attributes, run_thread_body, owned.get());
    pthread_attr_destroy(&attributes);
    if (failed != 0) throw Error(ErrorCode::Internal, "a thread could not be started (error " + std::to_string(failed) + ")");
    owned.release();
    std::memcpy(&handle_, &thread, sizeof(thread));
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
    pthread_t thread{};
    std::memcpy(&thread, &handle_, sizeof(thread));
    pthread_join(thread, nullptr);
    started_ = false;
}

bool Thread::is_current() const {
    if (!started_) return false;
    pthread_t thread{};
    std::memcpy(&thread, &handle_, sizeof(thread));
    return pthread_equal(thread, pthread_self()) != 0;
}

}  // namespace utts::platform

#endif  // !_WIN32
