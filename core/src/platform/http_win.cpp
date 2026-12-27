// HTTP downloads through WinHTTP: part of Windows, so nothing is added to what ships.

#include "utts/core/platform/http.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <windows.h>
#include <winhttp.h>

#include "utts/core/error.h"

namespace utts::platform {

namespace {

std::wstring wide(const std::string & utf8) {
    if (utf8.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring text(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), text.data(), length);
    return text;
}

std::string narrow(const std::wstring & text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), length, nullptr, nullptr);
    return utf8;
}

// What WinHTTP said went wrong, in the system's words when it has any.
std::string failure(const char * what, DWORD code) {
    std::string text = std::string(what) + " (error " + std::to_string(code);
    wchar_t * message = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS, GetModuleHandleW(L"winhttp.dll"),
        code, 0, reinterpret_cast<wchar_t *>(&message), 0, nullptr);
    if (length > 0 && message) {
        std::wstring trimmed(message, length);
        while (!trimmed.empty() && (trimmed.back() == L'\r' || trimmed.back() == L'\n' || trimmed.back() == L' ')) trimmed.pop_back();
        text += ": " + narrow(trimmed);
    }
    if (message) LocalFree(message);
    return text + ")";
}

struct Handle {
    HINTERNET handle = nullptr;
    Handle() = default;
    explicit Handle(HINTERNET value) : handle(value) {}
    ~Handle() { close(); }
    Handle(const Handle &) = delete;
    Handle & operator=(const Handle &) = delete;
    explicit operator bool() const { return handle != nullptr; }
    void close() {
        if (handle) WinHttpCloseHandle(handle);
        handle = nullptr;
    }
};

// WinHTTP is used in its asynchronous mode, where each call answers through a callback, because
// only there can a wait be given up: a synchronous call that waits for a quiet connection
// cannot be ended from outside, not even by closing its handle.
//
// What one request shares with the callback. The callback may still run after get() has
// returned, until WinHTTP says that the handle is gone, so this is kept alive by the callback's
// own reference, which is dropped at that moment.
struct Exchange {
    std::mutex mutex;
    HANDLE answered = CreateEventW(nullptr, FALSE, FALSE, nullptr);  // one completion arrived
    DWORD completion = 0;  // which one
    DWORD error = 0;       // of WINHTTP_CALLBACK_STATUS_REQUEST_ERROR
    DWORD bytes = 0;       // how many are there to read, or how many were read
    std::vector<uint8_t> buffer = std::vector<uint8_t>(256 * 1024);  // what a read fills

    ~Exchange() {
        if (answered) CloseHandle(answered);
    }
};

void CALLBACK on_status(HINTERNET, DWORD_PTR context, DWORD status, LPVOID information, DWORD length) {
    auto * const reference = reinterpret_cast<std::shared_ptr<Exchange> *>(context);
    if (!reference) return;
    if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
        delete reference;  // nothing is called for this request after this
        return;
    }
    Exchange & exchange = **reference;
    {
        std::lock_guard lock(exchange.mutex);
        switch (status) {
            case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
            case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE: break;
            case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
                exchange.bytes = information ? *static_cast<const DWORD *>(information) : 0;
                break;
            case WINHTTP_CALLBACK_STATUS_READ_COMPLETE: exchange.bytes = length; break;
            case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
                exchange.error = information ? static_cast<const WINHTTP_ASYNC_RESULT *>(information)->dwError : ERROR_WINHTTP_INTERNAL_ERROR;
                break;
            default: return;  // not something a call of ours waits for
        }
        exchange.completion = status;
    }
    SetEvent(exchange.answered);
}

class WinHttpFetcher : public HttpFetcher {
public:
    void get(const std::string & url, uint64_t offset, const HttpSink & sink) override {
        const std::wstring address = wide(url);
        std::wstring host(256, L'\0');
        std::wstring path(8192, L'\0');
        std::wstring extra(8192, L'\0');
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        parts.lpszHostName = host.data();
        parts.dwHostNameLength = static_cast<DWORD>(host.size());
        parts.lpszUrlPath = path.data();
        parts.dwUrlPathLength = static_cast<DWORD>(path.size());
        parts.lpszExtraInfo = extra.data();
        parts.dwExtraInfoLength = static_cast<DWORD>(extra.size());
        if (!WinHttpCrackUrl(address.c_str(), static_cast<DWORD>(address.size()), 0, &parts)) {
            throw Error(ErrorCode::InvalidArgument, "not a URL that can be downloaded: " + url);
        }
        if (parts.nScheme != INTERNET_SCHEME_HTTPS && parts.nScheme != INTERNET_SCHEME_HTTP) {
            throw Error(ErrorCode::InvalidArgument, "only http and https can be downloaded: " + url);
        }
        host.resize(parts.dwHostNameLength);
        path.resize(parts.dwUrlPathLength);
        extra.resize(parts.dwExtraInfoLength);
        const std::wstring target = (path.empty() ? std::wstring(L"/") : path) + extra;

        // The system's proxy settings; before Windows 8.1 that access type does not exist.
        Handle session(WinHttpOpen(L"universal-local-tts", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                   WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
        if (!session) {
            session.handle = WinHttpOpen(L"universal-local-tts", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                         WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
        }
        if (!session) throw Error(ErrorCode::IoError, failure("the network could not be used", GetLastError()));
        // Name resolution, connection, sending, and each wait for more of the answer.
        WinHttpSetTimeouts(session.handle, 15000, 15000, 30000, 30000);

        Handle connection(WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0));
        if (!connection) throw Error(ErrorCode::IoError, failure("the server could not be reached", GetLastError()));
        Handle request(WinHttpOpenRequest(connection.handle, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES,
                                          parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0));
        if (!request) throw Error(ErrorCode::IoError, failure("the request could not be made", GetLastError()));

        const auto exchange = std::make_shared<Exchange>();
        if (!exchange->answered) throw Error(ErrorCode::IoError, failure("the request could not be made", GetLastError()));
        // The callback's reference: handed to WinHTTP with the request, given back when the
        // request's handle is closed.
        auto * reference = new std::shared_ptr<Exchange>(exchange);
        if (!WinHttpSetOption(request.handle, WINHTTP_OPTION_CONTEXT_VALUE, &reference, sizeof(reference)) ||
            WinHttpSetStatusCallback(request.handle, &on_status,
                                     WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES,
                                     0) == WINHTTP_INVALID_STATUS_CALLBACK) {
            const DWORD code = GetLastError();
            // Without the callback nobody gives the reference back.
            void * none = nullptr;
            WinHttpSetOption(request.handle, WINHTTP_OPTION_CONTEXT_VALUE, &none, sizeof(none));
            delete reference;
            throw Error(ErrorCode::IoError, failure("the request could not be made", code));
        }

        // Waits for the answer to the call just made. False when the transfer is no longer
        // wanted; throws what WinHTTP reported when the call failed.
        const auto answered = [&](DWORD expected, const char * what) {
            for (;;) {
                if (WaitForSingleObject(exchange->answered, 200) == WAIT_OBJECT_0) {
                    std::lock_guard lock(exchange->mutex);
                    if (exchange->completion == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) {
                        throw Error(ErrorCode::IoError, failure(what, exchange->error));
                    }
                    if (exchange->completion == expected) return true;
                    continue;
                }
                if (sink.alive && !sink.alive()) return false;
            }
        };

        std::wstring headers;
        if (offset > 0) headers = L"Range: bytes=" + std::to_wstring(offset) + L"-\r\n";
        const std::string no_answer = "no answer from " + narrow(host);
        if (!WinHttpSendRequest(request.handle, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                headers.empty() ? 0 : static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
            throw Error(ErrorCode::IoError, failure(no_answer.c_str(), GetLastError()));
        }
        if (!answered(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE, no_answer.c_str())) return;
        if (!WinHttpReceiveResponse(request.handle, nullptr)) {
            throw Error(ErrorCode::IoError, failure(no_answer.c_str(), GetLastError()));
        }
        if (!answered(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE, no_answer.c_str())) return;

        HttpResponse response;
        DWORD status = 0;
        DWORD size = sizeof(status);
        if (!WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                 &status, &size, WINHTTP_NO_HEADER_INDEX)) {
            throw Error(ErrorCode::IoError, failure("the answer could not be read", GetLastError()));
        }
        response.status = static_cast<int>(status);
        // As text: the length of a model does not fit in the 32 bits of the numeric query.
        wchar_t length[32] = {};
        size = sizeof(length);
        if (WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, length, &size,
                                WINHTTP_NO_HEADER_INDEX)) {
            response.content_length = _wcstoui64(length, nullptr, 10);
        }
        if (sink.on_response && !sink.on_response(response)) return;

        const auto count = [&] {
            std::lock_guard lock(exchange->mutex);
            return exchange->bytes;
        };
        for (;;) {
            // What has arrived is asked for first and then read, so that every piece is handed
            // on when it comes: a read for a full buffer would wait until the buffer is full.
            if (!WinHttpQueryDataAvailable(request.handle, nullptr)) {
                throw Error(ErrorCode::IoError, failure("the download was interrupted", GetLastError()));
            }
            if (!answered(WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE, "the download was interrupted")) return;
            const DWORD available = count();
            if (available == 0) return;  // the end of the answer
            // The buffer belongs to the exchange: a read that is given up may still write to it.
            const DWORD wanted = std::min(available, static_cast<DWORD>(exchange->buffer.size()));
            if (!WinHttpReadData(request.handle, exchange->buffer.data(), wanted, nullptr)) {
                throw Error(ErrorCode::IoError, failure("the download was interrupted", GetLastError()));
            }
            if (!answered(WINHTTP_CALLBACK_STATUS_READ_COMPLETE, "the download was interrupted")) return;
            const DWORD read = count();
            if (read == 0) return;
            if (sink.on_data && !sink.on_data(exchange->buffer.data(), read)) return;
        }
        // Leaving closes the request, which ends whatever it was still waiting for.
    }
};

}  // namespace

std::unique_ptr<HttpFetcher> make_http_fetcher() { return std::make_unique<WinHttpFetcher>(); }

}  // namespace utts::platform
