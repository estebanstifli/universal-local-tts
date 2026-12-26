#pragma once

#include <string>
#include <vector>

namespace utts::rest {

// Everything the access checks need to know about one HTTP request. Kept free of the HTTP
// library's types so the rules can be unit-tested exhaustively.
struct RequestFacts {
    std::string method;
    std::string path;
    std::string host;            // Host header, empty when absent
    std::string origin;          // Origin header, empty when absent
    std::string sec_fetch_site;  // Sec-Fetch-Site header, empty when absent
    std::string content_type;
    std::string authorization;
    bool has_body = false;
};

struct SecurityPolicy {
    int port = 0;                              // the port actually bound
    std::vector<std::string> allowed_hosts;    // extra Host values (name or name:port), lowercase
    std::vector<std::string> allowed_origins;  // exact Origin values, e.g. "http://localhost:3000"
    bool require_token = false;                // token on every endpoint, not only management
    std::string token;                         // empty: nothing that needs a token can be called
};

struct Verdict {
    int status = 200;          // 200 = let the request through
    std::string message;       // reason, for the error body
    bool preflight = false;    // answer a CORS preflight with 204
    std::string allow_origin;  // set Access-Control-Allow-Origin to this when not empty
};

// The access decision for one request. In order:
//   1. Host must name this machine's loopback interface (defeats DNS rebinding).
//   2. A browser Origin must be explicitly allowed (defeats cross-site requests).
//   3. Sec-Fetch-Site must not say the request came from another site.
//   4. Requests with a body must be application/json (not a CORS "simple request").
//   5. Management calls, or every call when configured, need the bearer token.
Verdict evaluate(const SecurityPolicy & policy, const RequestFacts & request);

// True for calls that change the service's state: everything that is not GET, HEAD or OPTIONS,
// except speech synthesis itself.
bool is_management_request(const std::string & method, const std::string & path);

// True for 127.0.0.0/8, ::1 and "localhost".
bool is_loopback_host(const std::string & host);

// Compares in time independent of where the strings first differ.
bool constant_time_equals(const std::string & a, const std::string & b);

}  // namespace utts::rest
