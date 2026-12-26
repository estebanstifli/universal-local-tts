#pragma once

// Runs a callback on Ctrl+C, termination or console close. The callback runs on an ordinary
// thread, never inside a signal handler, so it may take locks and do I/O.

#include <functional>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <thread>
#include <unistd.h>
#endif

namespace utts::apps {

namespace detail {
inline std::function<void()> & interrupt_callback() {
    static std::function<void()> callback;
    return callback;
}
#ifdef _WIN32
inline BOOL WINAPI console_handler(DWORD) {
    if (interrupt_callback()) interrupt_callback()();
    return TRUE;
}
#else
inline int & signal_pipe_write_end() {
    static int fd = -1;
    return fd;
}
inline void signal_handler(int) {
    const char byte = 1;
    const auto ignored = write(signal_pipe_write_end(), &byte, 1);
    (void)ignored;
}
#endif
}  // namespace detail

// Installs the handler. Call once, early. A second interrupt while the callback's work is still
// in progress invokes it again.
inline void on_interrupt(std::function<void()> callback) {
    detail::interrupt_callback() = std::move(callback);
#ifdef _WIN32
    SetConsoleCtrlHandler(detail::console_handler, TRUE);
#else
    int fds[2];
    if (pipe(fds) != 0) return;
    detail::signal_pipe_write_end() = fds[1];
    std::thread([read_end = fds[0]] {
        for (;;) {
            char byte = 0;
            const auto count = read(read_end, &byte, 1);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) return;
            if (detail::interrupt_callback()) detail::interrupt_callback()();
        }
    }).detach();
    std::signal(SIGINT, detail::signal_handler);
    std::signal(SIGTERM, detail::signal_handler);
    std::signal(SIGPIPE, SIG_IGN);
#endif
}

}  // namespace utts::apps
