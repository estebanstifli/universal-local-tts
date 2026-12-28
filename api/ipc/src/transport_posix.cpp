#ifndef _WIN32

#include "utts/ipc/transport.h"
#if defined(__APPLE__)
#include "utts/ipc/transport_mach.h"
#endif

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "utts/core/error.h"

namespace utts::ipc {

namespace {

std::string errno_message(const char * what) { return std::string(what) + ": " + std::strerror(errno); }

#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;  // macOS: SO_NOSIGPIPE is set on the socket instead
#endif

void configure_socket(int fd) {
#ifdef SO_NOSIGPIPE
    const int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    const int flags = fcntl(fd, F_GETFD);
    if (flags >= 0) fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

// User id of the process at the other end, or false when it cannot be determined.
bool peer_credentials(int fd, uid_t & uid, pid_t & pid) {
#if defined(SO_PEERCRED)
    struct ucred credentials {};
    socklen_t length = sizeof(credentials);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &length) != 0) return false;
    uid = credentials.uid;
    pid = credentials.pid;
    return true;
#else
    gid_t gid = 0;
    if (getpeereid(fd, &uid, &gid) != 0) return false;
    pid = 0;
#if defined(LOCAL_PEERPID)
    socklen_t length = sizeof(pid);
    getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &length);
#endif
    return true;
#endif
}

sockaddr_un make_address(const std::string & path) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) {
        throw Error(ErrorCode::InvalidArgument, "socket path is too long: " + path);
    }
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    return address;
}

class SocketStream final : public Stream {
public:
    SocketStream(int fd, pid_t peer) : fd_(fd), peer_(peer) { configure_socket(fd_); }
    ~SocketStream() override {
        close();
        ::close(fd_);
    }

    bool read_exact(void * data, size_t size, int timeout_ms) override {
        auto * cursor = static_cast<uint8_t *>(data);
        size_t done = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeout_ms, 0));
        while (done < size) {
            if (timeout_ms >= 0) {
                const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now()).count();
                pollfd entry{fd_, POLLIN, 0};
                const int ready = poll(&entry, 1, static_cast<int>(std::max<long long>(remaining, 0)));
                if (ready == 0) throw Error(ErrorCode::Timeout, "timed out waiting for the service");
                if (ready < 0) {
                    if (errno == EINTR) continue;
                    throw Error(ErrorCode::IoError, errno_message("poll"));
                }
            }
            const ssize_t received = recv(fd_, cursor + done, size - done, 0);
            if (received > 0) {
                done += static_cast<size_t>(received);
                continue;
            }
            if (received < 0 && errno == EINTR) continue;
            if (received == 0 || errno == ECONNRESET || errno == ENOTCONN || closed_.load()) {
                if (done == 0) return false;
                throw Error(ErrorCode::IoError, "connection closed in the middle of a message");
            }
            throw Error(ErrorCode::IoError, errno_message("socket read failed"));
        }
        return true;
    }

    void write_all(const void * data, size_t size) override {
        const auto * cursor = static_cast<const uint8_t *>(data);
        size_t done = 0;
        while (done < size) {
            const ssize_t sent = send(fd_, cursor + done, size - done, kSendFlags);
            if (sent > 0) {
                done += static_cast<size_t>(sent);
                continue;
            }
            if (sent < 0 && errno == EINTR) continue;
            throw Error(ErrorCode::IoError, errno == EPIPE || errno == ECONNRESET || closed_.load()
                                                ? "connection closed"
                                                : errno_message("socket write failed"));
        }
    }

    void close() override {
        if (closed_.exchange(true)) return;
        shutdown(fd_, SHUT_RDWR);  // wakes threads blocked in recv or send; the fd closes in the destructor
    }

    uint32_t peer_pid() const override { return static_cast<uint32_t>(peer_); }

private:
    int fd_;
    pid_t peer_;
    std::atomic<bool> closed_{false};
};

class SocketListener final : public Listener {
public:
    explicit SocketListener(const std::string & path) : path_(path) {
        prepare_directory();
        const sockaddr_un address = make_address(path_);

        // A socket file may be left over from a service that crashed. It is stale only if nobody
        // answers on it.
        struct stat info {};
        if (lstat(path_.c_str(), &info) == 0) {
            if (!S_ISSOCK(info.st_mode)) throw Error(ErrorCode::IoError, path_ + " exists and is not a socket");
            const int probe = socket(AF_UNIX, SOCK_STREAM, 0);
            const bool alive = probe >= 0 && ::connect(probe, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0;
            if (probe >= 0) ::close(probe);
            if (alive) throw Error(ErrorCode::Busy, "the endpoint " + path_ + " is already being served");
            unlink(path_.c_str());
        }

        fd_ = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd_ < 0) throw Error(ErrorCode::IoError, errno_message("socket"));
        configure_socket(fd_);
        // The umask makes the socket owner-only from the instant it appears.
        const mode_t previous = umask(0177);
        const int bound = bind(fd_, reinterpret_cast<const sockaddr *>(&address), sizeof(address));
        const int bind_errno = errno;
        umask(previous);
        if (bound != 0 || ::listen(fd_, 16) != 0 || pipe(wake_) != 0) {
            if (bound != 0) errno = bind_errno;
            const std::string message = errno_message("cannot listen on the endpoint");
            ::close(fd_);
            throw Error(bound != 0 && bind_errno == EADDRINUSE ? ErrorCode::Busy : ErrorCode::IoError, message);
        }
    }
    ~SocketListener() override {
        close();
        ::close(fd_);
        ::close(wake_[0]);
        ::close(wake_[1]);
        unlink(path_.c_str());
    }

    std::unique_ptr<Stream> accept() override {
        while (!stopped_.load()) {
            pollfd entries[2] = {{fd_, POLLIN, 0}, {wake_[0], POLLIN, 0}};
            const int ready = poll(entries, 2, -1);
            if (ready < 0) {
                if (errno == EINTR) continue;
                return nullptr;
            }
            if (entries[1].revents != 0 || stopped_.load()) return nullptr;
            const int client = ::accept(fd_, nullptr, nullptr);
            if (client < 0) continue;
            uid_t uid = 0;
            pid_t pid = 0;
            // File permissions already keep other users out; this is a second, independent check.
            if (!peer_credentials(client, uid, pid) || uid != geteuid()) {
                ::close(client);
                continue;
            }
            return std::make_unique<SocketStream>(client, pid);
        }
        return nullptr;
    }

    void close() override {
        if (stopped_.exchange(true)) return;
        const char byte = 1;
        const ssize_t ignored = write(wake_[1], &byte, 1);
        (void)ignored;
    }

private:
    // The socket lives in a directory only this user can enter.
    void prepare_directory() const {
        const size_t slash = path_.rfind('/');
        if (slash == std::string::npos || slash == 0) return;
        const std::string directory = path_.substr(0, slash);
        if (mkdir(directory.c_str(), 0700) != 0 && errno != EEXIST) {
            throw Error(ErrorCode::IoError, errno_message(("cannot create " + directory).c_str()));
        }
        struct stat info {};
        if (lstat(directory.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) || info.st_uid != geteuid() ||
            (info.st_mode & (S_IWGRP | S_IWOTH)) != 0) {
            throw Error(ErrorCode::Unauthorized, directory + " is not a private directory of the current user");
        }
    }

    std::string path_;
    int fd_ = -1;
    int wake_[2] = {-1, -1};
    std::atomic<bool> stopped_{false};
};

}  // namespace

std::string default_endpoint() {
    if (const char * override_path = std::getenv("UTTS_ENDPOINT"); override_path && *override_path) return override_path;
#if defined(__APPLE__)
    // The temporary folder of the user: TMPDIR, which every program of a session is started
    // with, and when one was started without it, the folder the system keeps for the user,
    // which is the same one.
    const char * base = std::getenv("TMPDIR");
    std::string directory = base && *base ? base : "";
    if (directory.empty()) {
        char known[1024];
        const size_t length = confstr(_CS_DARWIN_USER_TEMP_DIR, known, sizeof(known));
        directory = length > 0 && length <= sizeof(known) ? known : "/tmp";
    }
    while (directory.size() > 1 && directory.back() == '/') directory.pop_back();
    return directory + "/universal-tts-" + std::to_string(geteuid()) + "/service.sock";
#else
    if (const char * runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime) {
        return std::string(runtime) + "/universal-tts/service.sock";
    }
    return "/tmp/universal-tts-" + std::to_string(geteuid()) + "/service.sock";
#endif
}

std::unique_ptr<Listener> listen(const std::string & endpoint) { return std::make_unique<SocketListener>(endpoint); }

std::unique_ptr<Stream> connect(const std::string & endpoint, int timeout_ms) {
#if defined(__APPLE__)
    // A Mach service of the session, for the one client that can reach nothing else.
    if (endpoint.rfind(kMachEndpointPrefix, 0) == 0) {
        return connect_mach(endpoint.substr(std::char_traits<char>::length(kMachEndpointPrefix)), timeout_ms);
    }
#endif
    const sockaddr_un address = make_address(endpoint);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeout_ms, 0));
    for (;;) {
        const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) throw Error(ErrorCode::NotConnected, errno_message("socket"));
        if (::connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0) {
            uid_t uid = 0;
            pid_t pid = 0;
            if (!peer_credentials(fd, uid, pid) || uid != geteuid()) {
                ::close(fd);
                throw Error(ErrorCode::Unauthorized, "the endpoint " + endpoint + " belongs to another account");
            }
            return std::make_unique<SocketStream>(fd, pid);
        }
        const int error = errno;
        ::close(fd);
        const bool not_running = error == ENOENT || error == ECONNREFUSED;
        if (not_running && std::chrono::steady_clock::now() < deadline) {
            // The service is not listening yet. Bounded by the caller's timeout.
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        if (not_running) throw Error(ErrorCode::NotConnected, "the TTS service is not running");
        if (error == EACCES) throw Error(ErrorCode::Unauthorized, "access to the endpoint " + endpoint + " was denied");
        errno = error;
        throw Error(ErrorCode::NotConnected, errno_message("cannot connect to the TTS service"));
    }
}

}  // namespace utts::ipc

#endif  // !_WIN32
