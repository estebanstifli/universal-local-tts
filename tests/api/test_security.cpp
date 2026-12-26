#include <doctest/doctest.h>

#include "utts/rest/security.h"

using namespace utts::rest;

namespace {

const std::string kToken = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

SecurityPolicy policy() {
    SecurityPolicy p;
    p.port = 7701;
    p.token = kToken;
    return p;
}

RequestFacts get(const std::string & path = "/api/status") {
    RequestFacts r;
    r.method = "GET";
    r.path = path;
    r.host = "127.0.0.1:7701";
    return r;
}

RequestFacts post(const std::string & path = "/v1/audio/speech") {
    RequestFacts r = get(path);
    r.method = "POST";
    r.content_type = "application/json";
    r.has_body = true;
    return r;
}

int status_for_host(const std::string & host, const SecurityPolicy & p = policy()) {
    RequestFacts r = get();
    r.host = host;
    return evaluate(p, r).status;
}

}  // namespace

TEST_CASE("a plain local request passes") {
    CHECK(evaluate(policy(), get()).status == 200);
    const Verdict verdict = evaluate(policy(), post());
    CHECK(verdict.status == 200);
    CHECK_FALSE(verdict.preflight);
    CHECK(verdict.allow_origin.empty());
}

TEST_CASE("the Host header must name this machine's loopback interface and our port") {
    CHECK(status_for_host("127.0.0.1:7701") == 200);
    CHECK(status_for_host("localhost:7701") == 200);
    CHECK(status_for_host("LOCALHOST:7701") == 200);
    CHECK(status_for_host("[::1]:7701") == 200);
    CHECK(status_for_host("127.0.0.2:7701") == 200);  // still 127.0.0.0/8

    // DNS rebinding: the attacker's name resolves to 127.0.0.1, but the browser still sends it.
    CHECK(status_for_host("evil.example:7701") == 403);
    CHECK(status_for_host("evil.example") == 403);
    CHECK(status_for_host("127.0.0.1.evil.example:7701") == 403);
    CHECK(status_for_host("localhost.evil.example:7701") == 403);
    CHECK(status_for_host("evil.example:7701@127.0.0.1") == 403);
    CHECK(status_for_host("192.168.1.10:7701") == 403);
    CHECK(status_for_host("0.0.0.0:7701") == 403);
    CHECK(status_for_host("1270.0.0.1:7701") == 403);
    CHECK(status_for_host("127.1:7701") == 403);

    CHECK(status_for_host("") == 403);
    CHECK(status_for_host("127.0.0.1") == 403);       // no port means port 80, which is not ours
    CHECK(status_for_host("127.0.0.1:7702") == 403);  // another local service's port
    CHECK(status_for_host("127.0.0.1:") == 403);
    CHECK(status_for_host("127.0.0.1:77o1") == 403);
    CHECK(status_for_host("[::1]") == 403);
    CHECK(status_for_host("[::1") == 403);
    CHECK(status_for_host("[::1]7701") == 403);
    CHECK(status_for_host("::1:7701") == 403);
}

TEST_CASE("a Host without a port is accepted only when the service listens on port 80") {
    SecurityPolicy p = policy();
    p.port = 80;
    CHECK(status_for_host("localhost", p) == 200);
    CHECK(status_for_host("127.0.0.1", p) == 200);
    CHECK(status_for_host("localhost:80", p) == 200);
    CHECK(status_for_host("localhost:7701", p) == 403);
}

TEST_CASE("extra host names must be configured explicitly") {
    SecurityPolicy p = policy();
    CHECK(status_for_host("tts.lan:7701", p) == 403);
    p.allowed_hosts = {"TTS.lan"};
    CHECK(status_for_host("tts.lan:7701", p) == 200);
    CHECK(status_for_host("tts.lan:9999", p) == 403);
    CHECK(status_for_host("other.lan:7701", p) == 403);
    CHECK(status_for_host("tts.lan.evil.example:7701", p) == 403);
}

TEST_CASE("a browser Origin is refused unless it was allowed by name") {
    RequestFacts r = post();
    r.origin = "https://evil.example";
    Verdict verdict = evaluate(policy(), r);
    CHECK(verdict.status == 403);
    CHECK(verdict.allow_origin.empty());

    // Our own address as an origin is still a web page we did not serve.
    r.origin = "http://127.0.0.1:7701";
    CHECK(evaluate(policy(), r).status == 403);
    r.origin = "http://localhost:3000";
    CHECK(evaluate(policy(), r).status == 403);
    // Sandboxed iframes and file:// pages send the literal string "null".
    r.origin = "null";
    CHECK(evaluate(policy(), r).status == 403);

    SecurityPolicy p = policy();
    p.allowed_origins = {"http://localhost:3000"};
    r.origin = "http://localhost:3000";
    verdict = evaluate(p, r);
    CHECK(verdict.status == 200);
    CHECK(verdict.allow_origin == "http://localhost:3000");

    // Exact match only: no prefixes, no other ports, no other schemes.
    for (const char * other : {"http://localhost:3001", "https://localhost:3000", "http://localhost:3000.evil.example",
                               "http://localhost", "http://evil.example/?http://localhost:3000"}) {
        r.origin = other;
        CAPTURE(other);
        const Verdict refused = evaluate(p, r);
        CHECK(refused.status == 403);
        CHECK(refused.allow_origin.empty());
    }
}

TEST_CASE("cross-site requests without an Origin are caught by Sec-Fetch-Site") {
    // <img src>, <audio src> and navigations are GETs with no Origin header.
    RequestFacts r = get();
    r.sec_fetch_site = "cross-site";
    CHECK(evaluate(policy(), r).status == 403);
    r.sec_fetch_site = "same-site";
    CHECK(evaluate(policy(), r).status == 403);
    r.sec_fetch_site = "Cross-Site";
    CHECK(evaluate(policy(), r).status == 403);
    r.sec_fetch_site = "anything-else";
    CHECK(evaluate(policy(), r).status == 403);

    r.sec_fetch_site = "none";  // typed into the address bar
    CHECK(evaluate(policy(), r).status == 200);
    r.sec_fetch_site = "same-origin";
    CHECK(evaluate(policy(), r).status == 200);

    // An allowed origin is cross-site by definition and is let through.
    SecurityPolicy p = policy();
    p.allowed_origins = {"http://localhost:3000"};
    r.origin = "http://localhost:3000";
    r.sec_fetch_site = "cross-site";
    CHECK(evaluate(p, r).status == 200);
}

TEST_CASE("preflights are answered only for allowed origins") {
    RequestFacts r = get("/v1/audio/speech");
    r.method = "OPTIONS";
    r.origin = "https://evil.example";
    Verdict verdict = evaluate(policy(), r);
    CHECK(verdict.status == 403);
    CHECK_FALSE(verdict.preflight);

    SecurityPolicy p = policy();
    p.allowed_origins = {"http://localhost:3000"};
    r.origin = "http://localhost:3000";
    verdict = evaluate(p, r);
    CHECK(verdict.status == 200);
    CHECK(verdict.preflight);
    CHECK(verdict.allow_origin == "http://localhost:3000");

    // A preflight never carries credentials, so it must not be asked for the token.
    r.path = "/api/shutdown";
    verdict = evaluate(p, r);
    CHECK(verdict.status == 200);
    CHECK(verdict.preflight);
}

TEST_CASE("request bodies must be JSON, which browsers cannot send cross-site without a preflight") {
    RequestFacts r = post();
    for (const char * type : {"application/json", "application/json; charset=utf-8", "Application/JSON"}) {
        r.content_type = type;
        CAPTURE(type);
        CHECK(evaluate(policy(), r).status == 200);
    }
    // The three "simple request" types a form or fetch(no-cors) can produce, and no type at all.
    for (const char * type : {"text/plain", "application/x-www-form-urlencoded", "multipart/form-data; boundary=x", "",
                              "text/plain; application/json"}) {
        r.content_type = type;
        CAPTURE(type);
        CHECK(evaluate(policy(), r).status == 415);
    }
    // No body, nothing to check.
    r.content_type = "";
    r.has_body = false;
    CHECK(evaluate(policy(), r).status == 200);
}

TEST_CASE("management calls need the bearer token, reading and speaking do not") {
    CHECK_FALSE(is_management_request("GET", "/api/status"));
    CHECK_FALSE(is_management_request("HEAD", "/api/status"));
    CHECK_FALSE(is_management_request("OPTIONS", "/api/shutdown"));
    CHECK_FALSE(is_management_request("POST", "/v1/audio/speech"));
    CHECK(is_management_request("POST", "/api/shutdown"));
    CHECK(is_management_request("POST", "/api/models/unload"));
    CHECK(is_management_request("POST", "/v1/models/load"));
    CHECK(is_management_request("POST", "/api/cancel"));
    CHECK(is_management_request("DELETE", "/api/models/alpha"));
    CHECK(is_management_request("PUT", "/v1/audio/speech/"));  // not the speech endpoint

    RequestFacts r = post("/api/shutdown");
    CHECK(evaluate(policy(), r).status == 401);
    r.authorization = "Bearer " + kToken;
    CHECK(evaluate(policy(), r).status == 200);
    r.authorization = "bearer " + kToken;  // the scheme is case-insensitive
    CHECK(evaluate(policy(), r).status == 200);

    for (const std::string & bad : {std::string("Bearer"), std::string("Bearer "), "Bearer " + kToken + "0",
                                    "Bearer " + kToken.substr(1), "Basic " + kToken, kToken, " Bearer " + kToken,
                                    "Bearer  " + kToken, std::string("Bearer wrong")}) {
        r.authorization = bad;
        CAPTURE(bad);
        CHECK(evaluate(policy(), r).status == 401);
    }
}

TEST_CASE("without a configured token nothing that needs one can be called") {
    SecurityPolicy p = policy();
    p.token.clear();
    RequestFacts r = post("/api/shutdown");
    CHECK(evaluate(p, r).status == 401);
    r.authorization = "Bearer ";
    CHECK(evaluate(p, r).status == 401);
    r.authorization = "Bearer anything";
    CHECK(evaluate(p, r).status == 401);
    // Speech and read-only calls still work.
    CHECK(evaluate(p, post()).status == 200);
    CHECK(evaluate(p, get()).status == 200);
}

TEST_CASE("require_token extends the token to every call") {
    SecurityPolicy p = policy();
    p.require_token = true;
    CHECK(evaluate(p, get()).status == 401);
    CHECK(evaluate(p, post()).status == 401);
    RequestFacts r = get();
    r.authorization = "Bearer " + kToken;
    CHECK(evaluate(p, r).status == 200);
    r = post();
    r.authorization = "Bearer " + kToken;
    CHECK(evaluate(p, r).status == 200);
}

TEST_CASE("the checks apply in order, so an untrusted request learns nothing about the token") {
    RequestFacts r = post("/api/shutdown");
    r.host = "evil.example:7701";
    r.authorization = "Bearer " + kToken;
    CHECK(evaluate(policy(), r).status == 403);  // Host first, even with a valid token

    r = post("/api/shutdown");
    r.origin = "https://evil.example";
    r.authorization = "Bearer " + kToken;
    CHECK(evaluate(policy(), r).status == 403);  // then Origin
}

TEST_CASE("is_loopback_host") {
    for (const char * host : {"127.0.0.1", "127.255.255.254", "127.0.1.1", "localhost", "LocalHost", "::1", "[::1]"}) {
        CAPTURE(host);
        CHECK(is_loopback_host(host));
    }
    for (const char * host : {"", "0.0.0.0", "128.0.0.1", "192.168.0.1", "10.0.0.1", "127.0.0", "127.0.0.1.5", "127.0.0.256",
                              "127..0.1", "127.0.0.1 ", "localhost.", "example.com", "::", "::ffff:127.0.0.1", "127.0.0.1:80"}) {
        CAPTURE(host);
        CHECK_FALSE(is_loopback_host(host));
    }
}

TEST_CASE("constant_time_equals") {
    CHECK(constant_time_equals("", ""));
    CHECK(constant_time_equals("abc", "abc"));
    CHECK_FALSE(constant_time_equals("abc", "abd"));
    CHECK_FALSE(constant_time_equals("abc", "ab"));
    CHECK_FALSE(constant_time_equals("ab", "abc"));
    CHECK_FALSE(constant_time_equals("", "a"));
    CHECK_FALSE(constant_time_equals(std::string("a\0b", 3), std::string("a\0c", 3)));
    CHECK(constant_time_equals(std::string("a\0b", 3), std::string("a\0b", 3)));
    // A shorter string padded with zero bytes must not compare equal to the longer one.
    CHECK_FALSE(constant_time_equals(std::string("ab"), std::string("ab\0", 3)));
}
