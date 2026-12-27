#include "utts/ipc/client.h"

#include "utts/core/error.h"
#include "utts/ipc/protocol.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace utts::ipc {

namespace {

[[noreturn]] void throw_remote(const Frame & frame) {
    ErrorCode code = ErrorCode::Internal;
    std::string message = "the service reported an error";
    const json body = json::parse(frame.text(), nullptr, false);
    if (body.is_object()) {
        code = static_cast<ErrorCode>(body.value("code", static_cast<int>(ErrorCode::Internal)));
        message = body.value("message", message);
    }
    throw Error(code, message);
}

json parse_body(const Frame & frame) {
    json body = json::parse(frame.text(), nullptr, false);
    if (body.is_discarded()) throw Error(ErrorCode::Protocol, "the service sent malformed JSON");
    return body;
}

uint32_t current_pid() {
#ifdef _WIN32
    return GetCurrentProcessId();
#else
    return static_cast<uint32_t>(getpid());
#endif
}

}  // namespace

std::unique_ptr<Client> Client::connect(const ConnectOptions & options) {
    std::unique_ptr<Client> client(new Client());
    client->stream_ = ipc::connect(options.endpoint.empty() ? default_endpoint() : options.endpoint, options.timeout_ms);

    const json hello = {{"protocol", kProtocolVersion}, {"client", options.client_name}, {"pid", current_pid()}};
    try {
        write_frame(*client->stream_, FrameType::Hello, 0, hello.dump());
    } catch (const Error &) {
        // A service that refuses the connection (too many clients) says why and hangs up without
        // reading. Its reason is still waiting to be read below.
    }
    Frame frame;
    if (!read_frame(*client->stream_, frame, std::max(options.timeout_ms, 1000))) {
        throw Error(ErrorCode::NotConnected, "the service closed the connection during the handshake");
    }
    if (frame.type == FrameType::Error) throw_remote(frame);
    if (frame.type != FrameType::Hello) throw Error(ErrorCode::Protocol, "unexpected handshake reply");
    client->server_info_ = parse_body(frame);
    if (client->server_info_.value("protocol", 0u) != kProtocolVersion) {
        throw Error(ErrorCode::Protocol, "the service speaks a different protocol version");
    }
    return client;
}

Client::~Client() { close(); }

void Client::close() {
    if (stream_) stream_->close();
}

void Client::send(uint8_t type, uint32_t request_id, const std::string & payload) {
    std::lock_guard lock(write_mutex_);
    write_frame(*stream_, static_cast<FrameType>(type), request_id, payload);
}

json Client::call(const std::string & method, const json & params, int timeout_ms) {
    std::lock_guard operation(operation_mutex_);
    const uint32_t id = next_request_id_++;
    Frame frame;
    try {
        send(static_cast<uint8_t>(FrameType::Request), id, json{{"method", method}, {"params", params}}.dump());
        for (;;) {
            if (!read_frame(*stream_, frame, timeout_ms)) {
                throw Error(ErrorCode::NotConnected, "the service closed the connection");
            }
            if (frame.request_id != id) continue;  // a leftover from an earlier cancelled synthesis
            if (frame.type == FrameType::Response || frame.type == FrameType::Error) break;
        }
    } catch (const Error & e) {
        // What fails on the way leaves the stream out of step.
        if (e.code() == ErrorCode::Timeout || e.code() == ErrorCode::IoError || e.code() == ErrorCode::Protocol ||
            e.code() == ErrorCode::NotConnected) {
            stream_->close();
        }
        throw;
    }
    // An answer arrived whole, so the connection is as good as it was, whatever the answer says:
    // "cannot write that file" from the service has the code of a failed read here, and is not one.
    if (frame.type == FrameType::Error) throw_remote(frame);
    return parse_body(frame);
}

json Client::synthesize(const json & params, const Handlers & handlers, int idle_timeout_ms) {
    std::lock_guard operation(operation_mutex_);
    const uint32_t id = next_request_id_++;
    struct ActiveGuard {
        std::atomic<uint32_t> & slot;
        ~ActiveGuard() { slot.store(0); }
    } guard{active_synthesis_};
    active_synthesis_.store(id);

    bool cancel_sent = false;
    bool answered = false;  // the request ran to its last frame: the stream is in step
    std::exception_ptr handler_failure;
    const auto stop = [&] {
        if (cancel_sent) return;
        cancel_sent = true;
        send(static_cast<uint8_t>(FrameType::Cancel), id, {});
    };

    try {
        send(static_cast<uint8_t>(FrameType::Request), id, json{{"method", "synthesize"}, {"params", params}}.dump());
        Frame frame;
        for (;;) {
            if (!read_frame(*stream_, frame, idle_timeout_ms)) {
                throw Error(ErrorCode::NotConnected, "the service closed the connection");
            }
            if (frame.request_id != id) continue;
            switch (frame.type) {
                case FrameType::Event: {
                    if (cancel_sent) break;
                    const json event = parse_body(frame);
                    const std::string kind = event.value("event", "");
                    try {
                        if (kind == "start" && handlers.on_start) {
                            handlers.on_start(event.value("sample_rate", 0), event.value("channels", 1));
                        } else if (kind == "segment" && handlers.on_segment) {
                            handlers.on_segment(event);
                        }
                    } catch (...) {
                        handler_failure = std::current_exception();
                        stop();
                    }
                    break;
                }
                case FrameType::Audio: {
                    if (cancel_sent || !handlers.on_audio) break;  // audio already in flight is dropped
                    bool keep_going = true;
                    try {
                        keep_going = handlers.on_audio(reinterpret_cast<const int16_t *>(frame.payload.data()),
                                                       frame.payload.size() / sizeof(int16_t));
                    } catch (...) {
                        handler_failure = std::current_exception();
                        keep_going = false;
                    }
                    if (!keep_going) stop();
                    break;
                }
                case FrameType::End: {
                    answered = true;
                    if (handler_failure) std::rethrow_exception(handler_failure);
                    json result = parse_body(frame);
                    // A handler that said stop cut the request short whatever the service had
                    // time to do: a short text may be synthesized and sent whole before the
                    // cancellation arrives, and the service then reports a request that ran to
                    // its end. The audio after the stop was dropped here all the same.
                    if (cancel_sent) result["cancelled"] = true;
                    return result;
                }
                case FrameType::Error:
                    answered = true;
                    if (handler_failure) std::rethrow_exception(handler_failure);
                    throw_remote(frame);
                default:
                    break;
            }
        }
    } catch (const Error & e) {
        // As in call(): an error the service answered with is not a failure of the connection.
        if (!answered && (e.code() == ErrorCode::Timeout || e.code() == ErrorCode::IoError || e.code() == ErrorCode::Protocol ||
                          e.code() == ErrorCode::NotConnected)) {
            stream_->close();
        }
        throw;
    }
}

void Client::cancel() {
    const uint32_t id = active_synthesis_.load();
    if (id == 0) return;
    try {
        send(static_cast<uint8_t>(FrameType::Cancel), id, {});
    } catch (const Error &) {
        // The connection is gone, and with it the synthesis.
    }
}

}  // namespace utts::ipc
