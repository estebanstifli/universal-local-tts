#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace utts::platform {

// ---- Per-user locations ----------------------------------------------------

// Windows: %LOCALAPPDATA%\UniversalTTS   Linux: $XDG_DATA_HOME/universal-tts
// macOS:   ~/Library/Application Support/UniversalTTS
//
// The environment variable UTTS_DATA_DIR, when it holds a full path, takes the place of both
// folders: everything the programs keep for the user, the configuration, the API token and the
// models unless they were given a folder of their own, is then in there. For a copy that is
// carried around on a drive, and for trying the programs without touching what a user has.
std::filesystem::path user_data_dir();
// Windows: same as data dir   Linux: $XDG_CONFIG_HOME/universal-tts   macOS: same as data dir
std::filesystem::path user_config_dir();
// Directory of the running executable.
std::filesystem::path executable_dir();
// The running executable itself. Empty when the system does not say.
std::filesystem::path executable_path();

std::string utf8_from_path(const std::filesystem::path & path);
std::filesystem::path path_from_utf8(const std::string & utf8);
// The path of an existing file, for a library that takes paths as narrow text and reads them in
// the code page of the process, as audio.cpp does. On Windows that code page is UTF-8 where the
// program's manifest could make it so (Windows 10 version 1903 and later). On an older Windows
// the path is written in the system's code page when its letters exist there, and with the
// file's short name when they do not. Throws Error(IoError) when there is no way to write it.
std::string path_for_narrow_api(const std::filesystem::path & path);

// ---- System information ----------------------------------------------------

struct MemoryInfo {
    uint64_t total_bytes = 0;
    uint64_t available_bytes = 0;
};
MemoryInfo system_memory();

struct ProcessMemory {
    uint64_t resident_bytes = 0;       // working set / RSS
    uint64_t peak_resident_bytes = 0;
    // Memory that belongs to this process alone: the commit charge on Windows, the data segment
    // on Linux, the physical footprint on macOS (which leaves out pages never touched).
    uint64_t private_bytes = 0;
};
ProcessMemory process_memory();

// Returns freed memory to the OS where the platform supports asking for it.
void trim_process_memory();

unsigned physical_core_count();

// What the computer is, in the words its system has for it: for a report that a person reads
// and passes on. A text is empty where the system does not say.
struct SystemInfo {
    std::string system;     // "Windows 11 Home 24H2 (build 26100)", "Ubuntu 24.04.1 LTS"
    std::string processor;  // "Intel(R) Core(TM) i5-11400H @ 2.70GHz"
    unsigned logical_processors = 0;
    // A laptop that is not plugged in is given less power by its system, and is slower for it.
    // -1: not known, or there is no battery.
    int on_battery = -1;
};
SystemInfo system_info();

uint32_t process_id();

// ---- Other programs --------------------------------------------------------

struct ProgramRun {
    bool started = false;
    // False: it was stopped here, at the deadline or because `cancelled` said so.
    bool ended = false;
    bool timed_out = false;
    // Of a program that ended. One that the system stopped has the code the system gives for
    // that: an NTSTATUS on Windows, 128 plus the number of the signal elsewhere.
    long long exit_code = -1;
};
// Runs a program with no window and waits for it. It gets the environment of this process and
// none of its open files; it does not outlive this process where the system can see to that
// (Windows). `cancelled` is asked several times a second.
ProgramRun run_program(const std::filesystem::path & program, const std::vector<std::string> & arguments,
                       std::chrono::milliseconds timeout, const std::function<bool()> & cancelled);
// For a process whose failure is expected and read by the one that started it: the system shows
// nobody a window about it, and writes no dump.
void fail_quietly();

struct GpuInfo {
    std::string name;
    std::string vendor;                // "nvidia", "amd", "intel", "apple", or ""
    uint64_t dedicated_memory_bytes = 0;
    uint64_t shared_memory_bytes = 0;
    bool software = false;
};
// GPUs visible to the OS. This reports hardware, not which audio.cpp backends were built.
std::vector<GpuInfo> enumerate_gpus();

// ---- Single instance -------------------------------------------------------

// Holds a per-user named lock for as long as the object lives.
class InstanceLock {
public:
    // Returns nullptr when another process already holds the lock.
    static std::unique_ptr<InstanceLock> try_acquire(const std::string & name);
    ~InstanceLock();
    InstanceLock(const InstanceLock &) = delete;
    InstanceLock & operator=(const InstanceLock &) = delete;

private:
    InstanceLock() = default;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Cryptographically secure random bytes rendered as lowercase hex.
std::string random_hex(size_t bytes);

// Creates or replaces a file readable and writable only by the current user.
void write_private_file(const std::filesystem::path & path, const std::string & contents);

// Sets an environment variable of this process so that a library loaded into it reads the new
// value with getenv(), whichever C runtime that library was built with. Not for use while other
// threads may be reading the environment.
void set_environment_for_libraries(const std::string & name, const std::string & value);

// Gives a file another name or folder on the drive it is on, which takes no time and either
// happens or does not. False when it cannot be done that way: `to` is on another drive, or is
// there already. std::filesystem::rename is not this: on Windows it quietly copies to another
// drive, for as long as that takes and with nothing to show for it if it is cut short.
bool rename_on_same_drive(const std::filesystem::path & from, const std::filesystem::path & to);

// A thread with a stack of the size that is asked for. The threads a program starts get what
// the system gives them, which is half a megabyte on macOS and one on Windows, whatever the
// first thread has; std::thread cannot ask for more. Used like a std::thread: joined before it
// is destroyed, and what its body throws ends the program.
class Thread {
public:
    Thread() = default;
    Thread(std::function<void()> body, size_t stack_bytes);
    Thread(Thread && other) noexcept;
    Thread & operator=(Thread && other) noexcept;
    Thread(const Thread &) = delete;
    Thread & operator=(const Thread &) = delete;
    ~Thread();

    bool joinable() const { return started_; }
    void join();
    // Whether the caller is running on this thread.
    bool is_current() const;

private:
    uintptr_t handle_ = 0;
    uint64_t id_ = 0;
    bool started_ = false;
};

}  // namespace utts::platform
