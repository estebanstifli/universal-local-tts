#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace utts::platform {

struct HttpResponse {
    int status = 0;               // 200, or 206 when the server honored the offset
    uint64_t content_length = 0;  // of the body of this response; 0 when the server did not say
};

// Where a response goes. `on_response` is called once, before the first byte of the body;
// `on_data` for each piece of it. Returning false from either ends the transfer quietly.
// `alive`, when set, says whether the transfer is still wanted. It is asked a few times a
// second also while nothing arrives, so that a connection that went quiet does not keep a
// cancelled download waiting; once it says no, the transfer ends quietly.
struct HttpSink {
    std::function<bool(const HttpResponse &)> on_response;
    std::function<bool(const uint8_t * data, size_t size)> on_data;
    std::function<bool()> alive;
};

// The one thing the service uses the network for: fetching the files of a model the user asked
// for. An interface, so that the tests do not need a network.
class HttpFetcher {
public:
    virtual ~HttpFetcher() = default;
    // GET `url`, following redirects, asking for the bytes from `offset` on when it is not 0.
    // HTTP statuses are reported to the sink, not thrown. Throws Error(IoError) when the server
    // cannot be reached or the transfer breaks, with what the system said about it, and
    // Error(Unsupported) when this build has no way to make the request.
    virtual void get(const std::string & url, uint64_t offset, const HttpSink & sink) = 0;
};

// WinHTTP on Windows; libcurl, loaded when first needed, elsewhere. Both check HTTPS
// certificates against the system's store and honor the system's proxy settings.
std::unique_ptr<HttpFetcher> make_http_fetcher();

}  // namespace utts::platform
