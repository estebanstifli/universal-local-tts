#ifdef _WIN32

#include "utts/ipc/transport.h"

#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#include <atomic>
#include <chrono>
#include <shared_mutex>
#include <thread>
#include <vector>

#include "utts/core/error.h"

namespace utts::ipc {

namespace {

constexpr DWORD kPipeBufferBytes = 64 * 1024;
constexpr wchar_t kPipePrefix[] = L"\\\\.\\pipe\\";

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

std::string system_message(DWORD code) {
    wchar_t buffer[256];
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                                        buffer, 256, nullptr);
    std::wstring text(buffer, length);
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ')) text.pop_back();
    return narrow(text) + " (" + std::to_string(code) + ")";
}

// SID of the user this process runs as, as raw bytes and in string form.
struct UserSid {
    std::vector<BYTE> token_user;
    std::wstring text;
    PSID sid() const { return reinterpret_cast<const TOKEN_USER *>(token_user.data())->User.Sid; }
};

UserSid current_user_sid() {
    UserSid result;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        throw Error(ErrorCode::Internal, "OpenProcessToken failed: " + system_message(GetLastError()));
    }
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    result.token_user.resize(size);
    const BOOL ok = GetTokenInformation(token, TokenUser, result.token_user.data(), size, &size);
    const DWORD error = GetLastError();
    CloseHandle(token);
    if (!ok) throw Error(ErrorCode::Internal, "GetTokenInformation failed: " + system_message(error));
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(result.sid(), &text)) {
        throw Error(ErrorCode::Internal, "ConvertSidToStringSid failed: " + system_message(GetLastError()));
    }
    result.text = text;
    LocalFree(text);
    return result;
}

std::wstring pipe_path(const std::string & endpoint) {
    std::wstring name = widen(endpoint);
    if (name.rfind(kPipePrefix, 0) != 0) name = kPipePrefix + name;
    return name;
}

bool is_disconnect(DWORD error) {
    return error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED || error == ERROR_NO_DATA ||
           error == ERROR_HANDLE_EOF;
}

class PipeStream final : public Stream {
public:
    PipeStream(HANDLE pipe, bool server_end) : pipe_(pipe), server_end_(server_end) {
        read_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        write_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        closed_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!read_event_ || !write_event_ || !closed_event_) {
            const DWORD error = GetLastError();
            release();
            throw Error(ErrorCode::Internal, "CreateEvent failed: " + system_message(error));
        }
    }
    ~PipeStream() override {
        close();
        release();
    }

    bool read_exact(void * data, size_t size, int timeout_ms) override {
        auto * cursor = static_cast<uint8_t *>(data);
        size_t done = 0;
        const ULONGLONG deadline = timeout_ms >= 0 ? GetTickCount64() + static_cast<ULONGLONG>(timeout_ms) : 0;
        while (done < size) {
            DWORD wait_ms = INFINITE;
            if (timeout_ms >= 0) {
                const ULONGLONG now = GetTickCount64();
                wait_ms = now >= deadline ? 0 : static_cast<DWORD>(deadline - now);
            }
            DWORD transferred = 0;
            const DWORD error = transfer(false, cursor + done, size - done, wait_ms, transferred, read_event_);
            if (error == WAIT_TIMEOUT) throw Error(ErrorCode::Timeout, "timed out waiting for the service");
            if (error != ERROR_SUCCESS) {
                if (is_disconnect(error) || error == ERROR_OPERATION_ABORTED) {
                    if (done == 0) return false;
                    throw Error(ErrorCode::IoError, "connection closed in the middle of a message");
                }
                throw Error(ErrorCode::IoError, "pipe read failed: " + system_message(error));
            }
            if (transferred == 0) {
                if (done == 0) return false;
                throw Error(ErrorCode::IoError, "connection closed in the middle of a message");
            }
            done += transferred;
        }
        return true;
    }

    void write_all(const void * data, size_t size) override {
        const auto * cursor = static_cast<const uint8_t *>(data);
        size_t done = 0;
        while (done < size) {
            DWORD transferred = 0;
            const DWORD error =
                transfer(true, const_cast<uint8_t *>(cursor) + done, size - done, INFINITE, transferred, write_event_);
            if (error != ERROR_SUCCESS) {
                throw Error(ErrorCode::IoError,
                            is_disconnect(error) || error == ERROR_OPERATION_ABORTED ? "connection closed"
                                                                                     : "pipe write failed: " + system_message(error));
            }
            done += transferred;
        }
    }

    void close() override {
        if (closed_.exchange(true)) return;
        SetEvent(closed_event_);
        CancelIoEx(pipe_, nullptr);
        // Wait for transfers in flight to notice (they hold the lock shared), then close our end.
        // The peer must see end-of-stream now, not when this object happens to be destroyed:
        // that is how the service learns that a client is gone and stops synthesizing for it.
        std::unique_lock lock(io_mutex_);
        close_handle_locked();
    }

    uint32_t peer_pid() const override {
        std::shared_lock lock(io_mutex_);
        if (pipe_ == INVALID_HANDLE_VALUE) return 0;
        ULONG pid = 0;
        const BOOL ok = server_end_ ? GetNamedPipeClientProcessId(pipe_, &pid) : GetNamedPipeServerProcessId(pipe_, &pid);
        return ok ? pid : 0;
    }

private:
    // One overlapped read or write. Returns ERROR_SUCCESS, WAIT_TIMEOUT or a Win32 error code.
    DWORD transfer(bool write, uint8_t * buffer, size_t size, DWORD wait_ms, DWORD & transferred, HANDLE event) {
        // Shared: one reader and one writer may be here at once; close() waits for both.
        std::shared_lock io(io_mutex_);
        if (closed_.load()) return ERROR_OPERATION_ABORTED;
        OVERLAPPED overlapped{};
        overlapped.hEvent = event;
        ResetEvent(event);
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(size, 1u << 20));
        const BOOL ok = write ? WriteFile(pipe_, buffer, chunk, nullptr, &overlapped)
                              : ReadFile(pipe_, buffer, chunk, nullptr, &overlapped);
        if (!ok) {
            const DWORD error = GetLastError();
            if (error != ERROR_IO_PENDING) return error;
            const HANDLE handles[2] = {event, closed_event_};
            const DWORD waited = WaitForMultipleObjects(2, handles, FALSE, wait_ms);
            if (waited != WAIT_OBJECT_0) {
                // Closed or timed out: the kernel still owns `overlapped` until the cancel completes.
                CancelIoEx(pipe_, &overlapped);
                GetOverlappedResult(pipe_, &overlapped, &transferred, TRUE);
                return waited == WAIT_TIMEOUT ? WAIT_TIMEOUT : ERROR_OPERATION_ABORTED;
            }
        }
        if (!GetOverlappedResult(pipe_, &overlapped, &transferred, FALSE)) return GetLastError();
        return ERROR_SUCCESS;
    }

    void close_handle_locked() {
        if (pipe_ == INVALID_HANDLE_VALUE) return;
        // No DisconnectNamedPipe: it discards bytes the client has not read yet, which would lose
        // a final ERROR or END frame. Every connection has its own pipe instance, so closing the
        // handle is enough; the peer reads what is buffered, then sees end-of-stream.
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }

    void release() {
        close_handle_locked();  // only reached from the constructor's failure path and the destructor
        for (HANDLE * event : {&read_event_, &write_event_, &closed_event_}) {
            if (*event) CloseHandle(*event);
            *event = nullptr;
        }
    }

    HANDLE pipe_;
    bool server_end_;
    HANDLE read_event_ = nullptr;
    HANDLE write_event_ = nullptr;
    HANDLE closed_event_ = nullptr;
    std::atomic<bool> closed_{false};
    mutable std::shared_mutex io_mutex_;
};

class PipeListener final : public Listener {
public:
    explicit PipeListener(const std::string & endpoint) : name_(pipe_path(endpoint)) {
        // Owner and the only access entry are the current user. "P" blocks inherited entries.
        // Processes of other users, AppContainer processes and remote clients cannot open it.
        const UserSid user = current_user_sid();
        const std::wstring sddl = L"O:" + user.text + L"D:P(A;;GA;;;" + user.text + L")";
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor_, nullptr)) {
            throw Error(ErrorCode::Internal, "cannot build the pipe security descriptor: " + system_message(GetLastError()));
        }
        stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        connect_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        try {
            next_ = create_instance(true);
        } catch (...) {
            release();
            throw;
        }
    }
    ~PipeListener() override {
        close();
        release();
    }

    std::unique_ptr<Stream> accept() override {
        while (!stopped_.load()) {
            if (next_ == INVALID_HANDLE_VALUE) next_ = create_instance(false);
            OVERLAPPED overlapped{};
            overlapped.hEvent = connect_event_;
            ResetEvent(connect_event_);
            bool connected = ConnectNamedPipe(next_, &overlapped) != 0;
            if (!connected) {
                const DWORD error = GetLastError();
                if (error == ERROR_PIPE_CONNECTED) {
                    connected = true;  // the client arrived between CreateNamedPipe and here
                } else if (error == ERROR_IO_PENDING) {
                    const HANDLE handles[2] = {connect_event_, stop_event_};
                    const DWORD waited = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
                    if (waited != WAIT_OBJECT_0) {
                        CancelIoEx(next_, &overlapped);
                        DWORD ignored = 0;
                        GetOverlappedResult(next_, &overlapped, &ignored, TRUE);
                        return nullptr;
                    }
                    DWORD ignored = 0;
                    connected = GetOverlappedResult(next_, &overlapped, &ignored, FALSE) != 0;
                }
            }
            const HANDLE pipe = next_;
            next_ = INVALID_HANDLE_VALUE;
            if (!connected) {
                // The client vanished before the handshake finished; listen again.
                DisconnectNamedPipe(pipe);
                CloseHandle(pipe);
                continue;
            }
            // Have the next instance ready before handing this one out, so a second client that
            // connects right now finds a listening pipe.
            try {
                next_ = create_instance(false);
            } catch (const Error &) {
                next_ = INVALID_HANDLE_VALUE;  // retried on the next accept()
            }
            return std::make_unique<PipeStream>(pipe, true);
        }
        return nullptr;
    }

    void close() override {
        if (stopped_.exchange(true)) return;
        SetEvent(stop_event_);
    }

private:
    HANDLE create_instance(bool first) {
        SECURITY_ATTRIBUTES attributes{};
        attributes.nLength = sizeof(attributes);
        attributes.lpSecurityDescriptor = descriptor_;
        attributes.bInheritHandle = FALSE;
        DWORD open_mode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
        // Only the process that created the pipe name may serve it: a second service instance, or
        // an impostor that got there first, makes this fail instead of silently sharing the name.
        if (first) open_mode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
        const HANDLE pipe = CreateNamedPipeW(name_.c_str(), open_mode,
                                             PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                             PIPE_UNLIMITED_INSTANCES, kPipeBufferBytes, kPipeBufferBytes, 0, &attributes);
        if (pipe == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (first && (error == ERROR_ACCESS_DENIED || error == ERROR_PIPE_BUSY)) {
                throw Error(ErrorCode::Busy, "the endpoint " + narrow(name_) + " is already being served");
            }
            throw Error(ErrorCode::IoError, "CreateNamedPipe failed: " + system_message(error));
        }
        return pipe;
    }

    void release() {
        if (next_ != INVALID_HANDLE_VALUE) CloseHandle(next_);
        next_ = INVALID_HANDLE_VALUE;
        if (stop_event_) CloseHandle(stop_event_);
        if (connect_event_) CloseHandle(connect_event_);
        stop_event_ = connect_event_ = nullptr;
        if (descriptor_) LocalFree(descriptor_);
        descriptor_ = nullptr;
    }

    std::wstring name_;
    PSECURITY_DESCRIPTOR descriptor_ = nullptr;
    HANDLE stop_event_ = nullptr;
    HANDLE connect_event_ = nullptr;
    HANDLE next_ = INVALID_HANDLE_VALUE;
    std::atomic<bool> stopped_{false};
};

// True when the pipe object is owned by the user running this process.
bool pipe_owned_by_current_user(HANDLE pipe) {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr,
                        &descriptor) != ERROR_SUCCESS) {
        return false;
    }
    const UserSid user = current_user_sid();
    const bool same = owner && EqualSid(owner, user.sid());
    LocalFree(descriptor);
    return same;
}

}  // namespace

std::string default_endpoint() {
    wchar_t override_name[512];
    const DWORD length = GetEnvironmentVariableW(L"UTTS_ENDPOINT", override_name, 512);
    if (length > 0 && length < 512) return narrow(std::wstring(override_name, length));
    return narrow(std::wstring(kPipePrefix) + L"utts-" + current_user_sid().text);
}

std::unique_ptr<Listener> listen(const std::string & endpoint) { return std::make_unique<PipeListener>(endpoint); }

std::unique_ptr<Stream> connect(const std::string & endpoint, int timeout_ms) {
    const std::wstring name = pipe_path(endpoint);
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(std::max(timeout_ms, 0));
    for (;;) {
        // SECURITY_IDENTIFICATION: the server may learn who we are but cannot act as us.
        const HANDLE pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) {
            if (!pipe_owned_by_current_user(pipe)) {
                CloseHandle(pipe);
                throw Error(ErrorCode::Unauthorized, "the endpoint " + endpoint + " belongs to another account");
            }
            return std::make_unique<PipeStream>(pipe, false);
        }
        const DWORD error = GetLastError();
        const ULONGLONG now = GetTickCount64();
        const DWORD remaining = now >= deadline ? 0 : static_cast<DWORD>(deadline - now);
        if (error == ERROR_PIPE_BUSY && remaining > 0) {
            // Every instance is taken for a moment; the service creates another right after accepting.
            WaitNamedPipeW(name.c_str(), std::min<DWORD>(remaining, 250));
            continue;
        }
        if (error == ERROR_FILE_NOT_FOUND && remaining > 0) {
            // The service is not listening yet. Bounded by the caller's timeout; used right after
            // starting the service.
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min<DWORD>(remaining, 50)));
            continue;
        }
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PIPE_BUSY) {
            throw Error(ErrorCode::NotConnected, "the TTS service is not running");
        }
        if (error == ERROR_ACCESS_DENIED) {
            throw Error(ErrorCode::Unauthorized, "access to the endpoint " + endpoint + " was denied");
        }
        throw Error(ErrorCode::NotConnected, "cannot connect to the TTS service: " + system_message(error));
    }
}

}  // namespace utts::ipc

#endif  // _WIN32
