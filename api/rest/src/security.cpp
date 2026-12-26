#include "utts/rest/security.h"

#include <algorithm>

namespace utts::rest {

namespace {

std::string lower(std::string value) {
    for (char & c : value) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return value;
}

bool starts_with(const std::string & value, const char * prefix) { return value.rfind(prefix, 0) == 0; }

// Splits "name:port" or "[v6]:port". Returns false when the port is present but not numeric.
bool split_host_port(const std::string & header, std::string & name, std::string & port) {
    name = header;
    port.clear();
    if (!header.empty() && header.front() == '[') {
        const size_t close = header.find(']');
        if (close == std::string::npos) return false;
        name = header.substr(0, close + 1);
        if (close + 1 < header.size()) {
            if (header[close + 1] != ':') return false;
            port = header.substr(close + 2);
        }
    } else if (const size_t colon = header.rfind(':'); colon != std::string::npos) {
        name = header.substr(0, colon);
        port = header.substr(colon + 1);
    }
    return port.empty() ? header.find(':') == std::string::npos || header.front() == '['
                        : std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool host_allowed(const SecurityPolicy & policy, const std::string & header) {
    const std::string value = lower(header);
    std::string name, port;
    if (value.empty() || !split_host_port(value, name, port)) return false;
    // A browser omits the port only for 80, which this service never uses by default; an explicit
    // port must be ours.
    if (!port.empty() && port != std::to_string(policy.port)) return false;
    if (port.empty() && policy.port != 80) return false;
    if (name == "localhost" || name == "[::1]") return true;
    if (starts_with(name, "127.") && is_loopback_host(name)) return true;
    for (const std::string & allowed : policy.allowed_hosts) {
        if (lower(allowed) == name || lower(allowed) == value) return true;
    }
    return false;
}

bool origin_allowed(const SecurityPolicy & policy, const std::string & origin) {
    const std::string value = lower(origin);
    return std::any_of(policy.allowed_origins.begin(), policy.allowed_origins.end(),
                       [&](const std::string & allowed) { return lower(allowed) == value; });
}

}  // namespace

bool is_loopback_host(const std::string & host) {
    const std::string value = lower(host);
    if (value == "localhost" || value == "::1" || value == "[::1]") return true;
    // 127.0.0.0/8, written as four decimal octets.
    int octets = 0;
    int current = -1;
    int first = -1;
    for (const char c : value) {
        if (c >= '0' && c <= '9') {
            current = (current < 0 ? 0 : current * 10) + (c - '0');
            if (current > 255) return false;
        } else if (c == '.') {
            if (current < 0) return false;
            if (octets == 0) first = current;
            ++octets;
            current = -1;
        } else {
            return false;
        }
    }
    if (current < 0 || octets != 3) return false;
    return first == 127;
}

bool constant_time_equals(const std::string & a, const std::string & b) {
    unsigned char difference = static_cast<unsigned char>(a.size() != b.size());
    const size_t length = std::max(a.size(), b.size());
    for (size_t i = 0; i < length; ++i) {
        const unsigned char x = i < a.size() ? static_cast<unsigned char>(a[i]) : 0;
        const unsigned char y = i < b.size() ? static_cast<unsigned char>(b[i]) : 0;
        difference = static_cast<unsigned char>(difference | (x ^ y));
    }
    return difference == 0;
}

bool is_management_request(const std::string & method, const std::string & path) {
    if (method == "GET" || method == "HEAD" || method == "OPTIONS") return false;
    return path != "/v1/audio/speech";
}

Verdict evaluate(const SecurityPolicy & policy, const RequestFacts & request) {
    Verdict verdict;
    const auto deny = [&verdict](int status, const char * message) {
        verdict.status = status;
        verdict.message = message;
        verdict.preflight = false;
        verdict.allow_origin.clear();
        return verdict;
    };

    // 1. A page on evil.example can make the browser resolve its own name to 127.0.0.1, but the
    //    browser still sends "Host: evil.example".
    if (!host_allowed(policy, request.host)) return deny(403, "Host header not allowed");

    // 2. Browsers attach Origin to cross-origin requests and to every non-GET request.
    const bool has_origin = !request.origin.empty();
    const bool trusted_origin = has_origin && origin_allowed(policy, request.origin);
    if (has_origin && !trusted_origin) return deny(403, "Origin not allowed");

    // 3. Covers what Origin does not: cross-site GETs made by <img>, <audio> or navigation.
    //    "none" is a user typing the address; "same-origin" cannot happen from another site.
    if (!request.sec_fetch_site.empty() && !trusted_origin) {
        const std::string site = lower(request.sec_fetch_site);
        if (site != "none" && site != "same-origin") return deny(403, "cross-site browser requests are not allowed");
    }

    if (trusted_origin) verdict.allow_origin = request.origin;
    if (request.method == "OPTIONS") {
        verdict.preflight = true;
        return verdict;
    }

    // 4. text/plain and form posts are "simple requests" that a browser sends without asking.
    if (request.has_body && !starts_with(lower(request.content_type), "application/json")) {
        return deny(415, "Content-Type must be application/json");
    }

    // 5.
    if (policy.require_token || is_management_request(request.method, request.path)) {
        const std::string prefix = "bearer ";
        const std::string header = request.authorization;
        const bool bearer = header.size() > prefix.size() && lower(header.substr(0, prefix.size())) == prefix;
        if (policy.token.empty() || !bearer || !constant_time_equals(header.substr(prefix.size()), policy.token)) {
            return deny(401, "this call needs the API token: send 'Authorization: Bearer <token>'");
        }
    }
    return verdict;
}

}  // namespace utts::rest
