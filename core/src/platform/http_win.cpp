// HTTP downloads through WinHTTP: part of Windows, so nothing is added to what ships.

#include "utts/core/platform/http.h"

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
    ~Handle() {
        if (handle) WinHttpCloseHandle(handle);
    }
    Handle(const Handle &) = delete;
    Handle & operator=(const Handle &) = delete;
    explicit operator bool() const { return handle != nullptr; }
};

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
                                   WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session) {
            session.handle = WinHttpOpen(L"universal-local-tts", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                         WINHTTP_NO_PROXY_BYPASS, 0);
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

        std::wstring headers;
        if (offset > 0) headers = L"Range: bytes=" + std::to_wstring(offset) + L"-\r\n";
        if (!WinHttpSendRequest(request.handle, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                headers.empty() ? 0 : static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request.handle, nullptr)) {
            throw Error(ErrorCode::IoError, failure(("no answer from " + narrow(host)).c_str(), GetLastError()));
        }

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

        std::vector<uint8_t> buffer(256 * 1024);
        for (;;) {
            DWORD read = 0;
            if (!WinHttpReadData(request.handle, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
                throw Error(ErrorCode::IoError, failure("the download was interrupted", GetLastError()));
            }
            if (read == 0) return;
            if (sink.on_data && !sink.on_data(buffer.data(), read)) return;
        }
    }
};

}  // namespace

std::unique_ptr<HttpFetcher> make_http_fetcher() { return std::make_unique<WinHttpFetcher>(); }

}  // namespace utts::platform
