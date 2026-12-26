#pragma once

#include <atomic>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "utts/api/api.h"
#include "utts/ipc/transport.h"

namespace utts::ipc {

struct ServerOptions {
    std::string endpoint;            // empty: default_endpoint()
    size_t max_connections = 64;
    size_t max_requests_per_connection = 8;  // concurrent syntheses on one connection
    // Called after the reply to a "shutdown" request was sent.
    std::function<void()> on_shutdown_request;
};

// Serves the local IPC endpoint: one thread per connection plus one per synthesis in flight.
// Every thread blocks on I/O or on the job queue; nothing polls.
class Server {
public:
    Server(api::Api & api, ServerOptions options);
    ~Server();
    Server(const Server &) = delete;
    Server & operator=(const Server &) = delete;

    // Starts listening. Throws Error(Busy) when the endpoint is already served.
    void start();
    // Stops accepting, cancels the synthesis of every connection and joins all threads.
    void stop();

    const std::string & endpoint() const noexcept { return endpoint_; }
    size_t connection_count() const;

private:
    struct Connection;
    void accept_loop();
    void serve(Connection & connection);
    void reap_finished_locked();

    api::Api & api_;
    ServerOptions options_;
    std::string endpoint_;
    std::unique_ptr<Listener> listener_;
    std::thread accept_thread_;
    mutable std::mutex mutex_;
    std::list<std::unique_ptr<Connection>> connections_;
    std::atomic<bool> stopping_{false};
};

}  // namespace utts::ipc
