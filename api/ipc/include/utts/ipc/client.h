#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include <nlohmann/json.hpp>

#include "utts/ipc/transport.h"

namespace utts::ipc {

using json = nlohmann::json;

struct ConnectOptions {
    std::string endpoint;                // empty: default_endpoint()
    std::string client_name = "client";  // shown in the service's logs and metrics
    int timeout_ms = 2000;
};

// A connection to the TTS service. Runs one operation at a time; cancel() and close() may be
// called from any thread while an operation is in progress.
class Client {
public:
    // Throws Error(NotConnected) when the service is not running, Error(Unauthorized) when the
    // endpoint belongs to another account, Error(Protocol) on a version mismatch.
    static std::unique_ptr<Client> connect(const ConnectOptions & options = {});
    ~Client();
    Client(const Client &) = delete;
    Client & operator=(const Client &) = delete;

    // What the service said about itself in the handshake: service, version, protocol, pid.
    const json & server_info() const noexcept { return server_info_; }

    // Calls a control method and returns its result. Throws Error with the service's error code.
    json call(const std::string & method, const json & params = json::object(), int timeout_ms = 30000);

    struct Handlers {
        std::function<void(int sample_rate, int channels)> on_start;
        // {index, count, text_offset, text_length, audio_offset_frames, audio_frames, text}
        std::function<void(const json & segment)> on_segment;
        // Mono signed 16-bit samples. Return false to cancel the synthesis.
        std::function<bool(const int16_t * samples, size_t count)> on_audio;
    };

    // Synthesizes and streams audio to the handlers on the calling thread. Returns the final
    // statistics; "cancelled" is true when it was stopped early. Throws Error on failure.
    // `idle_timeout_ms` bounds the wait for each message from the service, not the whole request.
    json synthesize(const json & params, const Handlers & handlers, int idle_timeout_ms = 300000);

    // Asks the service to stop the synthesis running on this connection, if any. Thread-safe.
    void cancel();

    // Drops the connection, failing an operation in progress. Thread-safe.
    void close();

private:
    Client() = default;
    void send(uint8_t type, uint32_t request_id, const std::string & payload);

    std::unique_ptr<Stream> stream_;
    json server_info_;
    std::mutex operation_mutex_;
    std::mutex write_mutex_;
    std::atomic<uint32_t> active_synthesis_{0};
    uint32_t next_request_id_ = 1;
};

// ---- Starting the service on demand ----------------------------------------

// Starts `service_executable` detached from the calling process, listening on `endpoint`.
// Throws Error(IoError) when it cannot be launched.
void start_service(const std::filesystem::path & service_executable, const std::string & endpoint = {});

// Connects, and if the service is not running starts `service_executable` and waits up to
// `startup_timeout_ms` for it. An empty path disables starting.
std::unique_ptr<Client> connect_or_start(const ConnectOptions & options, const std::filesystem::path & service_executable,
                                         int startup_timeout_ms = 15000);

// File name of the service executable on this platform ("utts-service.exe" or "utts-service").
const char * service_executable_name() noexcept;

}  // namespace utts::ipc
