// HTTP downloads through the system's libcurl, loaded when a download is first asked for. The
// library is not linked: a machine without it runs everything except downloads, and building
// needs no development package. Only the handful of entry points used here are looked up; the
// option numbers below are part of libcurl's stable ABI (include/curl/curl.h).

#include "utts/core/platform/http.h"

#include <cstring>
#include <mutex>
#include <string>

#include <dlfcn.h>

#include "utts/core/error.h"

namespace utts::platform {

namespace {

constexpr int kOptWriteData = 10001;
constexpr int kOptUrl = 10002;
constexpr int kOptErrorBuffer = 10010;
constexpr int kOptWriteFunction = 20011;
constexpr int kOptUserAgent = 10018;
constexpr int kOptLowSpeedLimit = 19;
constexpr int kOptLowSpeedTime = 20;
constexpr int kOptNoProgress = 43;
constexpr int kOptXferInfoData = 10057;
constexpr int kOptXferInfoFunction = 20219;
constexpr int kOptFollowLocation = 52;
constexpr int kOptMaxRedirs = 68;
constexpr int kOptConnectTimeout = 78;
constexpr int kOptNoSignal = 99;
constexpr int kOptResumeFromLarge = 30116;
constexpr int kOptProtocols = 181;
constexpr int kOptRedirProtocols = 182;
constexpr long kProtoHttp = 1;
constexpr long kProtoHttps = 2;
constexpr int kInfoResponseCode = 0x200000 + 2;
constexpr int kInfoContentLengthDownload = 0x600000 + 15;
constexpr int kErrorBufferSize = 256;
constexpr long kGlobalDefault = 3;

struct Curl {
    void * library = nullptr;
    int (*global_init)(long) = nullptr;
    void * (*easy_init)() = nullptr;
    int (*easy_setopt)(void *, int, ...) = nullptr;
    int (*easy_perform)(void *) = nullptr;
    int (*easy_getinfo)(void *, int, ...) = nullptr;
    void (*easy_cleanup)(void *) = nullptr;
    const char * (*easy_strerror)(int) = nullptr;
};

template <typename Function>
bool lookup(void * library, const char * name, Function & target) {
    target = reinterpret_cast<Function>(dlsym(library, name));
    return target != nullptr;
}

// Loaded once and kept: libcurl is not made to be unloaded.
const Curl * curl() {
    static Curl loaded;
    static std::once_flag once;
    std::call_once(once, [] {
        for (const char * name : {"libcurl.so.4", "libcurl-gnutls.so.4", "/usr/lib/libcurl.4.dylib", "libcurl.4.dylib", "libcurl.dylib",
                                  "libcurl.so"}) {
            void * const library = dlopen(name, RTLD_NOW | RTLD_LOCAL);
            if (!library) continue;
            Curl candidate;
            candidate.library = library;
            if (lookup(library, "curl_global_init", candidate.global_init) && lookup(library, "curl_easy_init", candidate.easy_init) &&
                lookup(library, "curl_easy_setopt", candidate.easy_setopt) && lookup(library, "curl_easy_perform", candidate.easy_perform) &&
                lookup(library, "curl_easy_getinfo", candidate.easy_getinfo) && lookup(library, "curl_easy_cleanup", candidate.easy_cleanup) &&
                lookup(library, "curl_easy_strerror", candidate.easy_strerror) && candidate.global_init(kGlobalDefault) == 0) {
                loaded = candidate;
                return;
            }
            dlclose(library);
        }
    });
    return loaded.library ? &loaded : nullptr;
}

struct Transfer {
    const Curl * api = nullptr;
    void * handle = nullptr;
    const HttpSink * sink = nullptr;
    bool announced = false;
    bool stopped = false;

    bool wanted() const { return !sink->alive || sink->alive(); }

    // The status is known once the body starts, or once the transfer ends without one.
    bool announce() {
        if (announced) return true;
        announced = true;
        HttpResponse response;
        long status = 0;
        api->easy_getinfo(handle, kInfoResponseCode, &status);
        long long length = -1;
        api->easy_getinfo(handle, kInfoContentLengthDownload, &length);
        response.status = static_cast<int>(status);
        response.content_length = length > 0 ? static_cast<uint64_t>(length) : 0;
        if (sink->on_response && !sink->on_response(response)) stopped = true;
        return !stopped;
    }
};

size_t on_body(char * data, size_t size, size_t count, void * context) {
    auto * const transfer = static_cast<Transfer *>(context);
    const size_t bytes = size * count;
    if (!transfer->announce()) return 0;
    if (transfer->sink->on_data && !transfer->sink->on_data(reinterpret_cast<const uint8_t *>(data), bytes)) {
        transfer->stopped = true;
        return 0;  // anything but `bytes` ends the transfer
    }
    return bytes;
}

// Called by libcurl about once a second, and more often while data moves: the one place where
// a transfer that receives nothing can be told to stop.
int on_progress(void * context, long long, long long, long long, long long) {
    auto * const transfer = static_cast<Transfer *>(context);
    if (transfer->wanted()) return 0;
    transfer->stopped = true;
    return 1;
}

class CurlFetcher : public HttpFetcher {
public:
    void get(const std::string & url, uint64_t offset, const HttpSink & sink) override {
        const Curl * const api = curl();
        if (!api) {
            throw Error(ErrorCode::Unsupported, "downloads need the system's libcurl (libcurl.so.4), which was not found");
        }
        void * const handle = api->easy_init();
        if (!handle) throw Error(ErrorCode::IoError, "the network could not be used");
        struct Cleanup {
            const Curl * api;
            void * handle;
            ~Cleanup() { api->easy_cleanup(handle); }
        } cleanup{api, handle};

        Transfer transfer;
        transfer.api = api;
        transfer.handle = handle;
        transfer.sink = &sink;
        char message[kErrorBufferSize] = {};
        api->easy_setopt(handle, kOptUrl, url.c_str());
        api->easy_setopt(handle, kOptUserAgent, "universal-local-tts");
        api->easy_setopt(handle, kOptErrorBuffer, message);
        api->easy_setopt(handle, kOptWriteFunction, &on_body);
        api->easy_setopt(handle, kOptWriteData, &transfer);
        api->easy_setopt(handle, kOptFollowLocation, 1L);
        api->easy_setopt(handle, kOptMaxRedirs, 10L);
        api->easy_setopt(handle, kOptProtocols, kProtoHttp | kProtoHttps);
        // A redirect never leaves https; plain http is only ever asked of this machine.
        api->easy_setopt(handle, kOptRedirProtocols, url.rfind("https://", 0) == 0 ? kProtoHttps : (kProtoHttp | kProtoHttps));
        api->easy_setopt(handle, kOptNoSignal, 1L);
        api->easy_setopt(handle, kOptNoProgress, 0L);
        api->easy_setopt(handle, kOptXferInfoFunction, &on_progress);
        api->easy_setopt(handle, kOptXferInfoData, &transfer);
        api->easy_setopt(handle, kOptConnectTimeout, 15L);
        // A transfer that moves nothing for half a minute is given up.
        api->easy_setopt(handle, kOptLowSpeedLimit, 1L);
        api->easy_setopt(handle, kOptLowSpeedTime, 30L);
        if (offset > 0) api->easy_setopt(handle, kOptResumeFromLarge, static_cast<long long>(offset));

        const int result = api->easy_perform(handle);
        if (transfer.stopped) return;
        if (result != 0) {
            const std::string detail = message[0] ? message : api->easy_strerror(result);
            throw Error(ErrorCode::IoError, "the download failed: " + detail);
        }
        transfer.announce();  // an answer without a body
    }
};

}  // namespace

std::unique_ptr<HttpFetcher> make_http_fetcher() { return std::make_unique<CurlFetcher>(); }

}  // namespace utts::platform
