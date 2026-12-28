// Byte streams over XPC connections. See transport_mach.h for why.
//
// Each side sends dictionaries: {"d": bytes} carries a piece of the stream, {"end": true} says
// that no more will come, and {"hello": true} is answered with a reply, which is how a client
// learns that somebody is there. XPC keeps the messages of a connection in order.
//
// Unlike a socket, an XPC connection does not make a writer wait for the reader: what is
// written is queued in the reader's process until it is read. The streams carried here are
// requests and speech, a few tens of kilobytes a second, so that queue stays small.
#include "utts/ipc/transport_mach.h"

#include <xpc/xpc.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <unistd.h>

#include "utts/core/error.h"

namespace utts::ipc {

namespace {

// What the event handler of a connection and the stream object share. The handler may still
// run after the stream is gone, so both hold this and neither holds the other.
struct Shared {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<uint8_t> inbound;
    bool ended = false;     // the peer said so, or the connection is gone
    bool answered = false;  // the peer replied to "hello"
    bool invalid = false;   // there was never anybody: the name is not served
};

void handle_event(const std::shared_ptr<Shared> & shared, xpc_connection_t connection, xpc_object_t event, bool answer_hello) {
    const xpc_type_t type = xpc_get_type(event);
    if (type == XPC_TYPE_ERROR) {
        std::lock_guard<std::mutex> lock(shared->mutex);
        shared->ended = true;
        if (event == XPC_ERROR_CONNECTION_INVALID && !shared->answered) shared->invalid = true;
        shared->changed.notify_all();
        return;
    }
    if (type != XPC_TYPE_DICTIONARY) return;
    if (answer_hello && xpc_dictionary_get_bool(event, "hello")) {
        if (xpc_object_t reply = xpc_dictionary_create_reply(event)) {
            xpc_dictionary_set_bool(reply, "ok", true);
            xpc_connection_send_message(connection, reply);
            xpc_release(reply);
        }
        return;
    }
    size_t length = 0;
    const void * const bytes = xpc_dictionary_get_data(event, "d", &length);
    const bool end = xpc_dictionary_get_bool(event, "end");
    if ((!bytes || length == 0) && !end) return;
    std::lock_guard<std::mutex> lock(shared->mutex);
    if (bytes && length > 0) {
        const auto * const first = static_cast<const uint8_t *>(bytes);
        shared->inbound.insert(shared->inbound.end(), first, first + length);
    }
    if (end) shared->ended = true;
    shared->changed.notify_all();
}

class MachStream final : public Stream {
public:
    // Takes over the caller's reference to `connection`, whose handler is already set.
    MachStream(xpc_connection_t connection, std::shared_ptr<Shared> shared) : connection_(connection), shared_(std::move(shared)) {}
    ~MachStream() override {
        close();
        xpc_release(connection_);
    }

    bool read_exact(void * data, size_t size, int timeout_ms) override {
        auto * const out = static_cast<uint8_t *>(data);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms);
        std::unique_lock<std::mutex> lock(shared_->mutex);
        const auto ready = [&] { return closed_ || shared_->ended || shared_->inbound.size() >= size; };
        if (timeout_ms < 0) {
            shared_->changed.wait(lock, ready);
        } else if (!shared_->changed.wait_until(lock, deadline, ready)) {
            throw Error(ErrorCode::Timeout, "timed out waiting for the service");
        }
        if (shared_->inbound.size() >= size) {
            std::copy_n(shared_->inbound.begin(), size, out);
            shared_->inbound.erase(shared_->inbound.begin(), shared_->inbound.begin() + static_cast<std::ptrdiff_t>(size));
            return true;
        }
        if (closed_) throw Error(ErrorCode::IoError, "the connection was closed");
        if (shared_->inbound.empty()) return false;
        throw Error(ErrorCode::IoError, "the connection ended in the middle of a message");
    }

    void write_all(const void * data, size_t size) override {
        {
            std::lock_guard<std::mutex> lock(shared_->mutex);
            if (closed_ || shared_->ended) throw Error(ErrorCode::IoError, "the connection is closed");
        }
        // One message carries at most this much: a writer of megabytes does not make one of them.
        constexpr size_t kPiece = 256 * 1024;
        const auto * cursor = static_cast<const uint8_t *>(data);
        while (size > 0) {
            const size_t piece = size < kPiece ? size : kPiece;
            xpc_object_t message = xpc_dictionary_create(nullptr, nullptr, 0);
            xpc_dictionary_set_data(message, "d", cursor, piece);
            xpc_connection_send_message(connection_, message);
            xpc_release(message);
            cursor += piece;
            size -= piece;
        }
    }

    void close() override {
        bool gone = false;
        {
            std::lock_guard<std::mutex> lock(shared_->mutex);
            if (closed_) return;
            closed_ = true;
            gone = shared_->ended;
            shared_->changed.notify_all();
        }
        if (gone) {
            // Nobody is left to tell.
            xpc_connection_cancel(connection_);
            return;
        }
        // The peer reads what was written before this, then learns that it was the last.
        xpc_object_t message = xpc_dictionary_create(nullptr, nullptr, 0);
        xpc_dictionary_set_bool(message, "end", true);
        xpc_connection_send_message(connection_, message);
        xpc_release(message);
        xpc_connection_t connection = connection_;
        xpc_retain(connection);
        xpc_connection_send_barrier(connection, ^{
            xpc_connection_cancel(connection);
            xpc_release(connection);
        });
    }

    uint32_t peer_pid() const override {
        const pid_t pid = xpc_connection_get_pid(connection_);
        return pid > 0 ? static_cast<uint32_t>(pid) : 0;
    }

private:
    xpc_connection_t connection_;
    std::shared_ptr<Shared> shared_;
    bool closed_ = false;  // guarded by shared_->mutex
};

// What the handler of a listener and the listener object share.
struct Accepted {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::unique_ptr<Stream>> waiting;
    bool closed = false;
};

class MachListener final : public Listener {
public:
    // Takes over the caller's reference to `connection`, which is not yet resumed.
    explicit MachListener(xpc_connection_t connection) : connection_(connection), accepted_(std::make_shared<Accepted>()) {
        const std::shared_ptr<Accepted> accepted = accepted_;
        xpc_connection_set_event_handler(connection_, ^(xpc_object_t event) {
            const xpc_type_t type = xpc_get_type(event);
            if (type == XPC_TYPE_ERROR) {
                // The name is not this process's to serve, or the listener was cancelled.
                std::lock_guard<std::mutex> lock(accepted->mutex);
                accepted->closed = true;
                accepted->changed.notify_all();
                return;
            }
            if (type != XPC_TYPE_CONNECTION) return;
            xpc_connection_t peer = static_cast<xpc_connection_t>(event);
            // The session's services are reached by the session's user; anybody else is refused.
            if (xpc_connection_get_euid(peer) != geteuid()) {
                xpc_connection_cancel(peer);
                return;
            }
            const auto shared = std::make_shared<Shared>();
            shared->answered = true;
            xpc_connection_set_event_handler(peer, ^(xpc_object_t message) { handle_event(shared, peer, message, true); });
            xpc_retain(peer);
            auto stream = std::make_unique<MachStream>(peer, shared);
            xpc_connection_resume(peer);
            std::lock_guard<std::mutex> lock(accepted->mutex);
            if (accepted->closed) return;  // the stream closes itself
            accepted->waiting.push_back(std::move(stream));
            accepted->changed.notify_all();
        });
        xpc_connection_resume(connection_);
    }
    ~MachListener() override {
        close();
        xpc_release(connection_);
    }

    std::unique_ptr<Stream> accept() override {
        std::unique_lock<std::mutex> lock(accepted_->mutex);
        accepted_->changed.wait(lock, [&] { return accepted_->closed || !accepted_->waiting.empty(); });
        if (accepted_->waiting.empty()) return nullptr;
        std::unique_ptr<Stream> stream = std::move(accepted_->waiting.front());
        accepted_->waiting.pop_front();
        return stream;
    }

    void close() override {
        std::deque<std::unique_ptr<Stream>> dropped;
        {
            std::lock_guard<std::mutex> lock(accepted_->mutex);
            if (accepted_->closed && cancelled_) return;
            accepted_->closed = true;
            cancelled_ = true;
            dropped.swap(accepted_->waiting);
            accepted_->changed.notify_all();
        }
        xpc_connection_cancel(connection_);
    }

    xpc_connection_t connection() const { return connection_; }

private:
    xpc_connection_t connection_;
    std::shared_ptr<Accepted> accepted_;
    bool cancelled_ = false;  // guarded by accepted_->mutex
};

// Nobody serves the name: what mach_service_is_served() tells from every other failure.
class NotServed final : public Error {
public:
    explicit NotServed(const std::string & what) : Error(ErrorCode::NotConnected, what + " is not there") {}
};

// Makes a stream of a connection to a listener, once the other side has answered.
std::unique_ptr<Stream> connect_to(xpc_connection_t connection, int timeout_ms, const std::string & what) {
    const auto shared = std::make_shared<Shared>();
    xpc_connection_set_event_handler(connection, ^(xpc_object_t event) { handle_event(shared, connection, event, false); });
    auto stream = std::make_unique<MachStream>(connection, shared);
    xpc_connection_resume(connection);

    xpc_object_t hello = xpc_dictionary_create(nullptr, nullptr, 0);
    xpc_dictionary_set_bool(hello, "hello", true);
    xpc_connection_send_message_with_reply(connection, hello, nullptr, ^(xpc_object_t reply) {
        std::lock_guard<std::mutex> lock(shared->mutex);
        if (xpc_get_type(reply) == XPC_TYPE_DICTIONARY && xpc_dictionary_get_bool(reply, "ok")) {
            shared->answered = true;
        } else {
            shared->ended = true;
            if (reply == XPC_ERROR_CONNECTION_INVALID) shared->invalid = true;
        }
        shared->changed.notify_all();
    });
    xpc_release(hello);

    std::unique_lock<std::mutex> lock(shared->mutex);
    const bool in_time = shared->changed.wait_for(lock, std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms),
                                                  [&] { return shared->answered || shared->ended; });
    if (shared->answered) return stream;
    const bool invalid = shared->invalid;
    lock.unlock();
    stream.reset();
    if (in_time && invalid) throw NotServed(what);
    throw Error(ErrorCode::NotConnected, what + (in_time ? " went away before it answered" : " did not answer in time"));
}

}  // namespace

std::unique_ptr<Listener> listen_mach(const std::string & name) {
    xpc_connection_t connection = xpc_connection_create_mach_service(name.c_str(), nullptr, XPC_CONNECTION_MACH_SERVICE_LISTENER);
    if (!connection) throw Error(ErrorCode::IoError, "cannot make the Mach service " + name);
    return std::make_unique<MachListener>(connection);
}

std::unique_ptr<Stream> connect_mach(const std::string & name, int timeout_ms) {
    xpc_connection_t connection = xpc_connection_create_mach_service(name.c_str(), nullptr, 0);
    if (!connection) throw Error(ErrorCode::NotConnected, "cannot look up the Mach service " + name);
    return connect_to(connection, timeout_ms, "the Mach service " + name);
}

bool mach_service_is_served(const std::string & name, int timeout_ms) {
    try {
        connect_mach(name, timeout_ms)->close();
    } catch (const NotServed &) {
        return false;
    } catch (const Error &) {
        // Somebody has the name, and is slow or has just gone: launchd knows the job.
    }
    return true;
}

MachLoopback mach_loopback() {
    xpc_connection_t connection = xpc_connection_create(nullptr, nullptr);
    if (!connection) throw Error(ErrorCode::IoError, "cannot make an XPC listener");
    auto listener = std::make_unique<MachListener>(connection);
    xpc_endpoint_t endpoint = xpc_endpoint_create(listener->connection());
    MachLoopback loopback;
    loopback.listener = std::move(listener);
    // The block-free way to keep the endpoint alive for as long as the function object lives.
    const std::shared_ptr<void> kept(endpoint, [](void * object) { xpc_release(static_cast<xpc_object_t>(object)); });
    loopback.connect = [kept](int timeout_ms) {
        xpc_connection_t client = xpc_connection_create_from_endpoint(static_cast<xpc_endpoint_t>(kept.get()));
        if (!client) throw Error(ErrorCode::NotConnected, "cannot connect to the XPC listener");
        return connect_to(client, timeout_ms, "the XPC listener");
    };
    return loopback;
}

}  // namespace utts::ipc
