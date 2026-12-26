#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "utts/api/api.h"

namespace utts::rest {

struct ServerOptions {
    std::string host = "127.0.0.1";
    int port = 7701;  // 0 picks a free port
    std::vector<std::string> allowed_origins;
    std::vector<std::string> allowed_hosts;
    bool require_token = false;
    bool allow_remote = false;
    std::string token;
    size_t max_body_bytes = 8u * 1024u * 1024u;
    std::filesystem::path openapi_path;  // served at /api/openapi.yaml when it exists
    // Called after the reply to POST /api/shutdown was produced.
    std::function<void()> on_shutdown_request;
};

// The local HTTP API: OpenAI-compatible speech synthesis plus management extensions.
class Server {
public:
    Server(api::Api & api, ServerOptions options);
    ~Server();
    Server(const Server &) = delete;
    Server & operator=(const Server &) = delete;

    // Binds and starts serving on a background thread. Throws Error(Busy) when the port is taken
    // and Error(Unauthorized) for a non-loopback host without allow_remote.
    void start();
    void stop();

    int port() const noexcept;
    const std::string & host() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace utts::rest
