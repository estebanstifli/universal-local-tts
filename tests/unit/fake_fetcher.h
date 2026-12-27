#pragma once

// A stand-in for the network: serves the files it was given, the way a server would, and can be
// told to misbehave. Shared by the downloader tests and the IPC/REST tests.

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "utts/core/error.h"
#include "utts/core/platform/http.h"

namespace utts::test {

struct FakeServer {
    struct Request {
        std::string url;
        uint64_t offset = 0;
    };

    std::mutex mutex;
    std::condition_variable changed;
    std::map<std::string, std::string> files;  // by URL
    std::vector<Request> requests;
    bool ranges = true;         // false: a request for a part gets the whole file
    int status = 0;             // when not 0, the answer to everything
    int break_after = -1;       // bytes after which the next transfers break; -1: they do not
    int breaks_left = 0;        // how many transfers break that way
    size_t piece = 64;          // bytes handed over at a time
    bool gate_closed = false;   // true: a transfer waits after its first piece until open_gate()
    bool waiting = false;

    void open_gate() {
        std::lock_guard lock(mutex);
        gate_closed = false;
        changed.notify_all();
    }
    bool wait_until_waiting(int timeout_ms = 5000) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this] { return waiting; });
    }
    std::vector<Request> seen() {
        std::lock_guard lock(mutex);
        return requests;
    }
};

class FakeFetcher : public platform::HttpFetcher {
public:
    explicit FakeFetcher(std::shared_ptr<FakeServer> server) : server_(std::move(server)) {}

    void get(const std::string & url, uint64_t offset, const platform::HttpSink & sink) override {
        std::string body;
        platform::HttpResponse response;
        int break_after = -1;
        size_t piece = 64;
        {
            std::lock_guard lock(server_->mutex);
            server_->requests.push_back({url, offset});
            const auto file = server_->files.find(url);
            if (server_->status != 0) {
                response.status = server_->status;
            } else if (file == server_->files.end()) {
                response.status = 404;
            } else if (offset > 0 && server_->ranges) {
                if (offset >= file->second.size()) {
                    response.status = 416;
                } else {
                    response.status = 206;
                    body = file->second.substr(offset);
                }
            } else {
                response.status = 200;
                body = file->second;
            }
            response.content_length = body.size();
            if (server_->breaks_left > 0 && server_->break_after >= 0) {
                --server_->breaks_left;
                break_after = server_->break_after;
            }
            piece = server_->piece;
        }
        if (!sink.on_response(response)) return;
        size_t sent = 0;
        while (sent < body.size()) {
            if (break_after >= 0 && sent >= static_cast<size_t>(break_after)) {
                throw Error(ErrorCode::IoError, "the connection was lost (test)");
            }
            size_t count = std::min(piece, body.size() - sent);
            if (break_after >= 0) count = std::min(count, static_cast<size_t>(break_after) - sent);
            if (!sink.on_data(reinterpret_cast<const uint8_t *>(body.data()) + sent, count)) return;
            sent += count;
            // A transfer that stalls, as on a connection that went quiet: it ends when the gate
            // opens or when the transfer is no longer wanted.
            std::unique_lock lock(server_->mutex);
            if (server_->gate_closed) {
                server_->waiting = true;
                server_->changed.notify_all();
                while (server_->gate_closed) {
                    if (sink.alive && !sink.alive()) {
                        server_->waiting = false;
                        return;
                    }
                    server_->changed.wait_for(lock, std::chrono::milliseconds(5));
                }
                server_->waiting = false;
            }
        }
    }

private:
    std::shared_ptr<FakeServer> server_;
};

}  // namespace utts::test
