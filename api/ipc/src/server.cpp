#include "utts/ipc/server.h"

#include <map>
#include <vector>

#include "utts/core/log.h"
#include "utts/ipc/protocol.h"

namespace utts::ipc {

using api::json;

struct Server::Connection {
    std::unique_ptr<Stream> stream;
    std::thread thread;
    std::atomic<bool> finished{false};
    std::string client = "client";

    std::mutex write_mutex;

    std::mutex jobs_mutex;
    std::map<uint32_t, std::shared_ptr<SynthesisJob>> jobs;  // by request id
    std::map<uint32_t, std::thread> pumps;
    std::vector<uint32_t> finished_pumps;

    void send(FrameType type, uint32_t request_id, const std::string & payload) {
        std::lock_guard lock(write_mutex);
        write_frame(*stream, type, request_id, payload);
    }
    void send_error(uint32_t request_id, ErrorCode code, const std::string & message) {
        send(FrameType::Error, request_id, api::error_body(code, message).dump());
    }

    // Streams one job to the client. Runs on its own thread so the connection keeps reading
    // CANCEL frames while audio flows.
    void pump(uint32_t request_id, const std::shared_ptr<SynthesisJob> & job) {
        try {
            SynthesisJob::Item item;
            bool done = false;
            while (!done && job->next(item)) {
                switch (item.kind) {
                    case SynthesisJob::Kind::Start:
                        send(FrameType::Event, request_id,
                             json{{"event", "start"},
                                  {"job", job->id()},
                                  {"model", job->model_id()},
                                  {"voice", job->voice().id},
                                  {"sample_rate", item.format.sample_rate},
                                  {"channels", item.format.channels}}
                                 .dump());
                        break;
                    case SynthesisJob::Kind::Segment: {
                        json event = api::to_json(item.segment);
                        event["event"] = "segment";
                        send(FrameType::Event, request_id, event.dump());
                        break;
                    }
                    case SynthesisJob::Kind::Audio:
                        for (size_t offset = 0; offset < item.pcm.size() && !job->cancelled(); offset += kAudioChunkSamples) {
                            const size_t count = std::min(kAudioChunkSamples, item.pcm.size() - offset);
                            std::lock_guard lock(write_mutex);
                            write_frame(*stream, FrameType::Audio, request_id, item.pcm.data() + offset, count * sizeof(int16_t));
                        }
                        break;
                    case SynthesisJob::Kind::End:
                        send(FrameType::End, request_id, api::to_json(item.stats).dump());
                        done = true;
                        break;
                    case SynthesisJob::Kind::Error:
                        send_error(request_id, item.code, item.message);
                        done = true;
                        break;
                }
            }
        } catch (const Error &) {
            // The client went away mid-stream: stop spending inference time on it.
            job->cancel();
        }
        std::lock_guard lock(jobs_mutex);
        jobs.erase(request_id);
        finished_pumps.push_back(request_id);
    }

    void join_finished_pumps() {
        std::vector<std::thread> done;
        {
            std::lock_guard lock(jobs_mutex);
            for (const uint32_t id : finished_pumps) {
                const auto it = pumps.find(id);
                if (it == pumps.end()) continue;
                done.push_back(std::move(it->second));
                pumps.erase(it);
            }
            finished_pumps.clear();
        }
        for (std::thread & pump_thread : done) pump_thread.join();
    }

    void cancel_and_join_all() {
        std::vector<std::shared_ptr<SynthesisJob>> active;
        {
            std::lock_guard lock(jobs_mutex);
            for (const auto & [id, job] : jobs) active.push_back(job);
        }
        for (const auto & job : active) job->cancel();
        std::map<uint32_t, std::thread> remaining;
        {
            std::lock_guard lock(jobs_mutex);
            remaining.swap(pumps);
            finished_pumps.clear();
        }
        for (auto & [id, pump_thread] : remaining) pump_thread.join();
    }
};

Server::Server(api::Api & api, ServerOptions options)
    : api_(api), options_(std::move(options)), endpoint_(options_.endpoint.empty() ? default_endpoint() : options_.endpoint) {}

Server::~Server() { stop(); }

void Server::start() {
    listener_ = listen(endpoint_);
    accept_thread_ = std::thread([this] { accept_loop(); });
}

void Server::stop() {
    if (stopping_.exchange(true)) return;
    if (listener_) listener_->close();
    if (accept_thread_.joinable()) accept_thread_.join();
    std::list<std::unique_ptr<Connection>> connections;
    {
        std::lock_guard lock(mutex_);
        connections.swap(connections_);
    }
    for (const auto & connection : connections) connection->stream->close();
    for (const auto & connection : connections) {
        if (connection->thread.joinable()) connection->thread.join();
    }
    listener_.reset();
}

size_t Server::connection_count() const {
    std::lock_guard lock(mutex_);
    size_t count = 0;
    for (const auto & connection : connections_) count += connection->finished.load() ? 0 : 1;
    return count;
}

void Server::reap_finished_locked() {
    for (auto it = connections_.begin(); it != connections_.end();) {
        if ((*it)->finished.load()) {
            if ((*it)->thread.joinable()) (*it)->thread.join();
            it = connections_.erase(it);
        } else {
            ++it;
        }
    }
}

void Server::accept_loop() {
    while (!stopping_.load()) {
        std::unique_ptr<Stream> stream;
        try {
            stream = listener_->accept();
        } catch (const Error & e) {
            log::error("IPC accept failed: ", e.what());
            break;
        }
        if (!stream) break;

        std::lock_guard lock(mutex_);
        reap_finished_locked();
        if (stopping_.load()) break;
        if (connections_.size() >= options_.max_connections) {
            try {
                write_frame(*stream, FrameType::Error, 0, api::error_body(ErrorCode::Busy, "too many connections").dump());
            } catch (const Error &) {
            }
            continue;
        }
        auto connection = std::make_unique<Connection>();
        connection->stream = std::move(stream);
        Connection * raw = connection.get();
        connections_.push_back(std::move(connection));
        raw->thread = std::thread([this, raw] {
            serve(*raw);
            // However the conversation ended, hang up now (the peer may be waiting for exactly
            // that) and stop synthesizing for a client that is no longer listening.
            raw->stream->close();
            raw->cancel_and_join_all();
            raw->finished.store(true);
        });
    }
}

void Server::serve(Connection & connection) {
    try {
        // Handshake. A peer that says nothing for five seconds is not one of our clients.
        Frame frame;
        if (!read_frame(*connection.stream, frame, 5000)) return;
        if (frame.type != FrameType::Hello) throw Error(ErrorCode::Protocol, "expected a HELLO frame");
        const json hello = json::parse(frame.text(), nullptr, false);
        if (!hello.is_object() || hello.value("protocol", 0u) != kProtocolVersion) {
            connection.send_error(0, ErrorCode::Protocol,
                                  "unsupported protocol version; this service speaks version " + std::to_string(kProtocolVersion));
            return;
        }
        connection.client = hello.value("client", std::string("client"));
        if (connection.client.size() > 64) connection.client.resize(64);
        connection.send(FrameType::Hello, 0,
                        json{{"protocol", kProtocolVersion},
                             {"service", "universal-local-tts"},
                             {"version", UTTS_VERSION_STRING},
                             {"pid", platform::process_id()}}
                            .dump());
        log::debug("IPC client connected: ", connection.client, " (pid ", connection.stream->peer_pid(), ")");

        while (read_frame(*connection.stream, frame)) {
            connection.join_finished_pumps();
            const uint32_t id = frame.request_id;

            if (frame.type == FrameType::Cancel) {
                std::shared_ptr<SynthesisJob> job;
                {
                    std::lock_guard lock(connection.jobs_mutex);
                    if (const auto it = connection.jobs.find(id); it != connection.jobs.end()) job = it->second;
                }
                if (job) job->cancel();
                continue;
            }
            if (frame.type != FrameType::Request) throw Error(ErrorCode::Protocol, "unexpected frame type from client");

            const json request = json::parse(frame.text(), nullptr, false);
            if (!request.is_object() || !request.contains("method") || !request["method"].is_string()) {
                connection.send_error(id, ErrorCode::InvalidArgument, "a request needs a 'method' string");
                continue;
            }
            const std::string method = request["method"].get<std::string>();
            const json params = request.value("params", json::object());

            try {
                if (method == "synthesize") {
                    {
                        std::lock_guard lock(connection.jobs_mutex);
                        if (connection.jobs.count(id) || connection.pumps.count(id)) {
                            throw Error(ErrorCode::InvalidArgument, "request id is already in use");
                        }
                        if (connection.jobs.size() >= options_.max_requests_per_connection) {
                            throw Error(ErrorCode::Busy, "too many concurrent requests on this connection");
                        }
                    }
                    const std::shared_ptr<SynthesisJob> job = api_.service().submit(api::parse_synthesis(params, connection.client));
                    std::lock_guard lock(connection.jobs_mutex);
                    connection.jobs[id] = job;
                    connection.pumps[id] = std::thread([&connection, id, job] { connection.pump(id, job); });
                } else if (method == "shutdown") {
                    connection.send(FrameType::Response, id, json{{"ok", true}}.dump());
                    if (options_.on_shutdown_request) options_.on_shutdown_request();
                } else {
                    connection.send(FrameType::Response, id, api_.call(method, params).dump());
                }
            } catch (const Error & e) {
                connection.send_error(id, e.code(), e.what());
            } catch (const json::exception & e) {
                connection.send_error(id, ErrorCode::InvalidArgument, e.what());
            } catch (const std::exception & e) {
                connection.send_error(id, ErrorCode::Internal, e.what());
            }
        }
    } catch (const Error & e) {
        // Timeouts, protocol violations and dropped connections all end the same way.
        log::debug("IPC connection closed: ", e.what());
    } catch (const std::exception & e) {
        log::warn("IPC connection failed: ", e.what());
    }
}

}  // namespace utts::ipc
