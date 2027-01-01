#include <doctest/doctest.h>

#include <cctype>
#include <future>

#include "support.h"
#include "utts/ipc/protocol.h"

using namespace utts;
using namespace utts::test;
using namespace std::chrono_literals;
using ipc::json;

namespace {

struct Received {
    std::vector<std::string> order;  // "start", "segment", "audio"
    std::vector<json> segments;
    std::vector<int16_t> pcm;
    size_t largest_chunk = 0;
    int sample_rate = 0;
    int channels = 0;

    ipc::Client::Handlers handlers() {
        ipc::Client::Handlers h;
        h.on_start = [this](int rate, int channel_count) {
            order.emplace_back("start");
            sample_rate = rate;
            channels = channel_count;
        };
        h.on_segment = [this](const json & segment) {
            order.emplace_back("segment");
            segments.push_back(segment);
        };
        h.on_audio = [this](const int16_t * samples, size_t count) {
            if (order.empty() || order.back() != "audio") order.emplace_back("audio");
            pcm.insert(pcm.end(), samples, samples + count);
            largest_chunk = std::max(largest_chunk, count);
            return true;
        };
        return h;
    }
};

ErrorCode code_of(const std::function<void()> & action) {
    try {
        action();
    } catch (const Error & e) {
        return e.code();
    }
    return ErrorCode::Ok;
}

// The handshake a well-behaved client performs, on a raw stream.
std::unique_ptr<ipc::Stream> raw_connection(const std::string & endpoint) {
    auto stream = ipc::connect(endpoint, 2000);
    ipc::write_frame(*stream, ipc::FrameType::Hello, 0, json{{"protocol", ipc::kProtocolVersion}, {"client", "raw"}}.dump());
    ipc::Frame frame;
    REQUIRE(ipc::read_frame(*stream, frame, 5000));
    REQUIRE(frame.type == ipc::FrameType::Hello);
    return stream;
}

// True when the service hung up: either a clean close or a reset, depending on the platform.
bool connection_was_dropped(ipc::Stream & stream) {
    try {
        ipc::Frame frame;
        return !ipc::read_frame(stream, frame, 5000);
    } catch (const Error & e) {
        return e.code() == ErrorCode::IoError;
    }
}

}  // namespace

TEST_CASE("ipc: the handshake identifies the service") {
    IpcFixture t;
    const auto client = t.connect();
    const json & info = client->server_info();
    CHECK(info.value("service", "") == "universal-local-tts");
    CHECK(info.value("protocol", 0u) == ipc::kProtocolVersion);
    CHECK(info.value("version", "") == UTTS_VERSION_STRING);
    CHECK(info.value("pid", 0u) == platform::process_id());
    CHECK(eventually([&] { return t.server->connection_count() == 1; }));
}

TEST_CASE("ipc: control calls reach the management API") {
    IpcFixture t;
    const auto client = t.connect();

    const json status = client->call("status");
    CHECK(status.value("default_model", "") == "alpha");
    CHECK(status["loaded_models"].empty());

    const json models = client->call("models");
    REQUIRE(models["models"].size() == 3);
    CHECK(models["models"][0].value("id", "") == "alpha");
    CHECK(models["models"][0].value("installed", false));
    CHECK_FALSE(models["models"][2].value("installed", true));

    const json spanish = client->call("voices", {{"language", "es"}});
    REQUIRE(spanish["voices"].size() == 1);
    CHECK(spanish["voices"][0].value("id", "") == "eva");

    CHECK(client->call("load", {{"model", "beta"}}).value("loaded", "") == "beta");
    CHECK(client->call("status")["loaded_models"] == json::array({"beta"}));
    CHECK(client->call("unload", {{"model", "beta"}}).value("unloaded", 0) == 1);
    CHECK(client->call("memory")["loaded_models"].empty());
    CHECK(client->call("metrics")["models"].value("loads", 0) == 1);
}

TEST_CASE("ipc: a model is prepared on request, and the recordings of the voice store are listed") {
    VoiceFolder voices;
    ServiceConfig config;
    config.voices_dir = voices.path;
    IpcFixture t({}, config);
    const auto client = t.connect();

    json answer = client->call("recordings");
    CHECK(answer.value("folder", "") == platform::utf8_from_path(voices.path));
    REQUIRE(answer["recordings"].size() == 1);
    const json & recording = answer["recordings"][0];
    CHECK(recording.value("id", "") == "maria");
    CHECK(recording.value("name", "") == "María");
    CHECK(recording.value("language", "") == "es-ES");
    CHECK(recording.value("gender", "") == "female");
    CHECK(recording.value("has_text", false));
    CHECK_FALSE(recording.value("shipped", true));

    // Nothing is known of a model until it is prepared, and the catalog's word is taken for it.
    CHECK(client->call("models")["models"][0]["preparation"].value("state", "") == "none");
    answer = client->call("prepare", {{"model", "alpha"}});
    CHECK(answer.value("model", "") == "alpha");
    // It is queued, and done when nothing is being read: the answer does not wait for it.
    json found;
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    do {
        found = client->call("models")["models"][0]["preparation"];
        if (found.value("state", "") == "ready") break;
        std::this_thread::sleep_for(10ms);
    } while (std::chrono::steady_clock::now() < deadline);
    REQUIRE(found.value("state", "") == "ready");
    CHECK(found.value("backend", "") == "cpu");
    CHECK(found.value("own_voices", "") == "preset");
    CHECK_FALSE(found.value("recorded_voices", true));
    CHECK(found.value("sample_rate", 0) == 16000);
    CHECK(found.value("channels", 0) == 1);
    CHECK(found.value("first_sentence_audio_ms", 0.0) > 0);
    CHECK_FALSE(found.value("at", "").empty());
    CHECK_FALSE(found.contains("error"));

    // An empty name is the default model, as everywhere else.
    CHECK(client->call("prepare").value("model", "") == "alpha");
    CHECK(code_of([&] { client->call("prepare", {{"model", "ghost"}}); }) == ErrorCode::ModelNotInstalled);
    CHECK(code_of([&] { client->call("prepare", {{"model", "nope"}}); }) == ErrorCode::NotFound);

    // Reading the folders again counts the recordings too.
    std::filesystem::copy_file(voices.path / "maria.wav", voices.path / "second.wav");
    answer = client->call("refresh");
    CHECK(answer.value("installed", 0) == 2);
    CHECK(answer.value("recordings", 0) == 2);
    CHECK(client->call("recordings")["recordings"].size() == 2);
}

TEST_CASE("ipc: a failed call reports the service's error code and leaves the connection usable") {
    IpcFixture t;
    const auto client = t.connect();
    CHECK(code_of([&] { client->call("no-such-method"); }) == ErrorCode::NotFound);
    CHECK(code_of([&] { client->call("voices", {{"model", "nope"}}); }) == ErrorCode::NotFound);
    CHECK(code_of([&] { client->call("voices", {{"model", 7}}); }) == ErrorCode::InvalidArgument);
    CHECK(code_of([&] { client->call("load", {{"model", "ghost"}}); }) == ErrorCode::ModelNotInstalled);
    CHECK(code_of([&] { client->call("cancel", {{"id", "x"}}); }) == ErrorCode::InvalidArgument);
    CHECK(client->call("languages")["languages"].size() == 3);
}

TEST_CASE("ipc: synthesis streams start, then each segment followed by its audio, then the statistics") {
    IpcFixture t;
    const auto client = t.connect("reader");
    Received received;
    const json stats = client->synthesize({{"text", kThreeSentences}}, received.handlers());

    REQUIRE(received.order.size() == 7);
    CHECK(received.order[0] == "start");
    for (size_t i = 1; i < received.order.size(); i += 2) {
        CHECK(received.order[i] == "segment");
        CHECK(received.order[i + 1] == "audio");
    }
    CHECK(received.sample_rate == 16000);
    CHECK(received.channels == 1);

    REQUIRE(received.segments.size() == 3);
    uint64_t frames = 0;
    for (size_t i = 0; i < received.segments.size(); ++i) {
        const json & segment = received.segments[i];
        CHECK(segment.value("index", size_t{99}) == i);
        CHECK(segment.value("count", 0) == 3);
        CHECK(segment.value("audio_offset_frames", uint64_t{1}) == frames);
        CHECK(segment.value("audio_frames", uint64_t{0}) == segment.value("text", "").size() * FakeEngineState::kFramesPerByte);
        frames += segment.value("audio_frames", uint64_t{0});
    }
    CHECK(received.pcm.size() == frames);
    // Segments are longer than one audio frame, so they arrive in several bounded pieces.
    CHECK(frames / 3 > ipc::kAudioChunkSamples);
    CHECK(received.largest_chunk == ipc::kAudioChunkSamples);

    CHECK(stats.value("audio_frames", uint64_t{0}) == frames);
    CHECK(stats.value("segments", 0) == 3);
    CHECK(stats.value("model", "") == "alpha");
    CHECK(stats.value("voice", "") == "ann");
    CHECK_FALSE(stats.value("cancelled", true));

    // The client's name labels its requests in the service.
    const auto calls = t.f.state->snapshot_calls();
    REQUIRE(calls.size() == 3);
    CHECK(calls[0].voice == "ann");
}

TEST_CASE("ipc: the audio is byte-identical to what the service produced") {
    IpcFixture t;
    const Drained direct = drain(*t.f.say(kThreeSentences));
    const auto client = t.connect();
    Received received;
    client->synthesize({{"text", kThreeSentences}}, received.handlers());
    CHECK(received.pcm == direct.pcm);
}

TEST_CASE("ipc: synthesis parameters are passed through") {
    IpcFixture t;
    const auto client = t.connect();
    Received received;
    const json stats = client->synthesize(
        {{"text", "Hola."}, {"model", "alpha"}, {"voice", "eva"}, {"seed", 7}, {"options", {{"quality", "best"}, {"steps", 4}}}},
        received.handlers());
    CHECK(stats.value("voice", "") == "eva");
    const auto calls = t.f.state->snapshot_calls();
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].voice == "eva");
    CHECK(calls[0].language == "es");
    CHECK(calls[0].seed == 7);
    CHECK(calls[0].options.at("quality") == "best");
    CHECK(calls[0].options.at("steps") == "4");
}

TEST_CASE("ipc: a failed synthesis reports why and the connection keeps working") {
    IpcFixture t;
    const auto client = t.connect();
    Received received;
    const auto handlers = received.handlers();

    CHECK(code_of([&] { client->synthesize({{"model", "alpha"}}, handlers); }) == ErrorCode::InvalidArgument);  // no text
    CHECK(code_of([&] { client->synthesize({{"text", "Hi."}, {"model", "ghost"}}, handlers); }) == ErrorCode::ModelNotInstalled);
    CHECK(code_of([&] { client->synthesize({{"text", "Hi."}, {"voice", "nobody"}}, handlers); }) == ErrorCode::NotFound);
    CHECK(code_of([&] { client->synthesize({{"text", "Hi."}, {"priority", "urgent"}}, handlers); }) == ErrorCode::InvalidArgument);

    {
        std::lock_guard lock(t.f.state->mutex);
        t.f.state->fail_on_text = "boom";
    }
    CHECK(code_of([&] { client->synthesize({{"text", "This goes boom."}}, handlers); }) == ErrorCode::EngineError);

    received = {};
    const json stats = client->synthesize({{"text", "All good now."}}, received.handlers());
    CHECK(stats.value("segments", 0) == 1);
    CHECK_FALSE(received.pcm.empty());
}

TEST_CASE("ipc: returning false from the audio handler cancels the synthesis") {
    IpcFixture t;
    {
        std::lock_guard lock(t.f.state->mutex);
        t.f.state->synth_delay = 20ms;
    }
    std::string text;
    for (int i = 0; i < 40; ++i) text += "This is sentence number " + std::to_string(i) + " of many. ";

    const auto client = t.connect();
    size_t delivered = 0;
    ipc::Client::Handlers handlers;
    handlers.on_audio = [&](const int16_t *, size_t count) {
        delivered += count;
        return false;
    };
    const json stats = client->synthesize({{"text", text}}, handlers);
    CHECK(stats.value("cancelled", false));
    CHECK(delivered <= ipc::kAudioChunkSamples);  // nothing more was delivered after the refusal
    CHECK(t.f.state->call_count() < 40);

    // The same connection can speak again.
    Received received;
    CHECK_FALSE(client->synthesize({{"text", "Next."}}, received.handlers()).value("cancelled", true));
    CHECK_FALSE(received.pcm.empty());
}

TEST_CASE("ipc: an exception thrown by a handler cancels the synthesis and reaches the caller") {
    IpcFixture t;
    const auto client = t.connect();
    ipc::Client::Handlers handlers;
    handlers.on_audio = [](const int16_t *, size_t) -> bool { throw std::runtime_error("player failed"); };
    CHECK_THROWS_WITH_AS(client->synthesize({{"text", kThreeSentences}}, handlers), "player failed", std::runtime_error);
    Received received;
    CHECK_FALSE(client->synthesize({{"text", "Next."}}, received.handlers()).value("cancelled", true));
}

TEST_CASE("ipc: cancel() from another thread stops a synthesis that is waiting for the engine") {
    IpcFixture t;
    t.f.state->close_gate();
    const auto client = t.connect();
    Received received;
    auto result = std::async(std::launch::async, [&] { return client->synthesize({{"text", kThreeSentences}}, received.handlers()); });

    REQUIRE(t.f.state->wait_until_blocked());
    client->cancel();
    // The engine is still busy with the first segment, yet the caller is released.
    REQUIRE(result.wait_for(5s) == std::future_status::ready);
    const json stats = result.get();
    CHECK(stats.value("cancelled", false));
    CHECK(received.pcm.empty());

    t.f.state->open_gate();
    CHECK(eventually([&] { return t.api.metrics()["requests"].value("active", 1) == 0; }));
    CHECK(t.f.state->call_count() == 1);  // the two remaining segments were never synthesized
    client->cancel();                     // nothing running: a no-op
    CHECK(client->call("metrics")["requests"].value("cancelled", 0) == 1);
}

TEST_CASE("ipc: the cancel method stops another connection's synthesis") {
    IpcFixture t;
    t.f.state->close_gate();
    const auto speaker = t.connect("speaker");
    const auto controller = t.connect("controller");
    Received received;
    auto result = std::async(std::launch::async, [&] { return speaker->synthesize({{"text", kThreeSentences}}, received.handlers()); });

    REQUIRE(t.f.state->wait_until_blocked());
    CHECK(controller->call("cancel", {{"client", "nobody"}}).value("cancelled", 1) == 0);
    CHECK(controller->call("cancel", {{"client", "speaker"}}).value("cancelled", 0) == 1);
    REQUIRE(result.wait_for(5s) == std::future_status::ready);
    CHECK(result.get().value("cancelled", false));
}

TEST_CASE("ipc: a client that disconnects mid-synthesis frees the engine for others") {
    IpcFixture t;
    t.f.state->close_gate();
    const auto client = t.connect();
    Received received;
    auto result = std::async(std::launch::async, [&] {
        return code_of([&] { client->synthesize({{"text", kThreeSentences}}, received.handlers()); });
    });

    REQUIRE(t.f.state->wait_until_blocked());
    client->close();
    REQUIRE(result.wait_for(5s) == std::future_status::ready);
    const ErrorCode code = result.get();
    CHECK((code == ErrorCode::NotConnected || code == ErrorCode::IoError));

    CHECK(eventually([&] { return t.api.metrics()["requests"].value("cancelled", 0) == 1; }));
    t.f.state->open_gate();
    CHECK(eventually([&] { return t.server->connection_count() == 0; }));
    CHECK(t.f.state->call_count() == 1);

    // A new client is served normally.
    const auto next = t.connect();
    Received again;
    CHECK(next->synthesize({{"text", "Still here."}}, again.handlers()).value("segments", 0) == 1);
}

TEST_CASE("ipc: several clients are served at once and share one loaded model") {
    IpcFixture t;
    constexpr int kClients = 4;
    std::vector<std::future<size_t>> results;
    for (int i = 0; i < kClients; ++i) {
        results.push_back(std::async(std::launch::async, [&t, i] {
            const auto client = t.connect("client-" + std::to_string(i));
            Received received;
            client->synthesize({{"text", kThreeSentences}}, received.handlers());
            return received.pcm.size();
        }));
    }
    const size_t expected = drain(*t.f.say(kThreeSentences)).pcm.size();
    for (auto & result : results) CHECK(result.get() == expected);
    CHECK(t.f.state->load_count() == 1);
    std::lock_guard lock(t.f.state->mutex);
    CHECK(t.f.state->max_live_models == 1);
    CHECK(t.f.state->max_in_synthesis == 1);
}

TEST_CASE("ipc: a long text streams completely") {
    IpcFixture t;
    std::string text;
    for (int i = 0; i < 300; ++i) text += "This sentence keeps the stream going. ";  // one segment each
    const auto client = t.connect();
    Received received;
    const json stats = client->synthesize({{"text", text}}, received.handlers());
    CHECK(stats.value("segments", 0) == 300);
    CHECK(received.segments.size() == 300);
    CHECK(received.pcm.size() == stats.value("audio_frames", uint64_t{0}));
    CHECK(received.pcm.size() > 1'000'000);
}

TEST_CASE("ipc: only one server can own an endpoint") {
    IpcFixture t;
    ipc::ServerOptions options;
    options.endpoint = t.endpoint;
    ipc::Server second(t.api, options);
    CHECK(code_of([&] { second.start(); }) == ErrorCode::Busy);
    // The first one is unaffected.
    CHECK(t.connect()->call("status").value("default_model", "") == "alpha");
}

TEST_CASE("ipc: connecting to an endpoint nobody serves fails with NotConnected") {
    ipc::ConnectOptions options;
    options.endpoint = unique_endpoint();
    options.timeout_ms = 150;
    CHECK(code_of([&] { ipc::Client::connect(options); }) == ErrorCode::NotConnected);
}

TEST_CASE("ipc: an endpoint is free again after its server stops") {
    const std::string endpoint = [] {
        IpcFixture t;
        CHECK(t.connect()->call("status").contains("version"));
        return t.endpoint;
    }();
    ipc::ConnectOptions options;
    options.endpoint = endpoint;
    options.timeout_ms = 150;
    CHECK(code_of([&] { ipc::Client::connect(options); }) == ErrorCode::NotConnected);
}

TEST_CASE("ipc: stopping the server releases clients that are waiting") {
    auto t = std::make_unique<IpcFixture>();
    t->f.state->close_gate();
    const auto client = t->connect();
    Received received;
    auto result = std::async(std::launch::async, [&] {
        return code_of([&] { client->synthesize({{"text", kThreeSentences}}, received.handlers()); });
    });
    REQUIRE(t->f.state->wait_until_blocked());
    // The server goes away while the engine is still busy with the request. Nothing of it has
    // been sent, so the client can only see the connection drop. (Letting the engine go on
    // first, as destroying the fixture does, would race with a reading that ends normally.)
    t->server.reset();
    REQUIRE(result.wait_for(5s) == std::future_status::ready);
    const ErrorCode code = result.get();
    INFO("the client was told: " << std::string(to_string(code)));
    CHECK((code == ErrorCode::NotConnected || code == ErrorCode::IoError));
    t.reset();
}

TEST_CASE("ipc: a model is downloaded on request, followed while it comes, and removed again") {
    IpcFixture t;
    const auto client = t.connect();
    CHECK(client->call("downloads")["downloads"].empty());
    CHECK(code_of([&] { client->call("download", {{"model", "no-such-model"}}); }) == ErrorCode::NotFound);
    CHECK(code_of([&] { client->call("download", {{"model", "alpha"}, {"url", "https://evil.example/x"}}); }) == ErrorCode::InvalidArgument);
    CHECK(t.f.downloads->seen().empty());  // a model without a source, whatever else the request carries

    // Held half way, so that there is something to watch.
    t.f.downloads->piece = 5;
    t.f.downloads->gate_closed = true;
    const json started = client->call("download", {{"model", "ghost"}});
    CHECK(started.value("model", "") == "ghost");
    CHECK(started.value("bytes_total", 0) == 13);
    REQUIRE(t.f.downloads->wait_until_waiting());
    json downloads = client->call("downloads")["downloads"];
    REQUIRE(downloads.size() == 1);
    CHECK(downloads[0].value("state", "") == "downloading");
    CHECK(downloads[0].value("bytes_done", 0) == 5);
    CHECK_FALSE(downloads[0].contains("error"));
    CHECK(code_of([&] { client->call("load", {{"model", "ghost"}}); }) == ErrorCode::ModelNotInstalled);
    CHECK(code_of([&] { client->call("remove", {{"model", "ghost"}}); }) == ErrorCode::Busy);

    t.f.downloads->open_gate();
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
        downloads = client->call("downloads")["downloads"];
        if (downloads[0].value("state", "") == "done") break;
        std::this_thread::sleep_for(5ms);
    }
    CHECK(downloads[0].value("state", "") == "done");
    CHECK(downloads[0].value("bytes_done", 0) == 13);

    // Installed means usable: listed as such, and loaded like any other model.
    bool listed = false;
    const json models = client->call("models");
    for (const json & model : models["models"]) {
        if (model.value("id", "") != "ghost") continue;
        listed = model.value("installed", false);
        CHECK(model.value("source", "") == "https://models.test/org/ghost");
    }
    CHECK(listed);
    CHECK(client->call("load", {{"model", "ghost"}}).value("loaded", "") == "ghost");

    // Removing says what is removed: there is no "default" for that.
    CHECK(code_of([&] { client->call("remove"); }) == ErrorCode::InvalidArgument);
    const json removed = client->call("remove", {{"model", "ghost"}});
    CHECK(removed.value("model", "") == "ghost");
    CHECK(removed.value("bytes_freed", 0) == 13);
    CHECK(code_of([&] { client->call("load", {{"model", "ghost"}}); }) == ErrorCode::ModelNotInstalled);
    CHECK(client->call("cancel_download").value("cancelled", 1) == 0);
}

TEST_CASE("ipc: a download that fails says why") {
    IpcFixture t;
    const auto client = t.connect();
    t.f.downloads->status = 403;
    client->call("download", {{"model", "ghost"}});
    json downloads;
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
        downloads = client->call("downloads")["downloads"];
        if (downloads[0].value("state", "") == "failed") break;
        std::this_thread::sleep_for(5ms);
    }
    REQUIRE(downloads[0].value("state", "") == "failed");
    CHECK(downloads[0]["error"].value("name", "") == "io_error");
    CHECK(downloads[0]["error"].value("message", "").find("403") != std::string::npos);
}

TEST_CASE("ipc: a client with another protocol version is told so") {
    IpcFixture t;
    auto stream = ipc::connect(t.endpoint, 2000);
    ipc::write_frame(*stream, ipc::FrameType::Hello, 0, json{{"protocol", 99}, {"client", "future"}}.dump());
    ipc::Frame frame;
    REQUIRE(ipc::read_frame(*stream, frame, 5000));
    CHECK(frame.type == ipc::FrameType::Error);
    const json body = json::parse(frame.text());
    CHECK(body.value("code", 0) == static_cast<int>(ErrorCode::Protocol));
    CHECK(body.value("message", "").find("version 1") != std::string::npos);
    CHECK(connection_was_dropped(*stream));
}

TEST_CASE("ipc: peers that do not speak the protocol are dropped") {
    IpcFixture t;

    SUBCASE("a request before the handshake") {
        auto stream = ipc::connect(t.endpoint, 2000);
        ipc::write_frame(*stream, ipc::FrameType::Request, 1, json{{"method", "status"}}.dump());
        CHECK(connection_was_dropped(*stream));
    }
    SUBCASE("a handshake that is not JSON") {
        auto stream = ipc::connect(t.endpoint, 2000);
        ipc::write_frame(*stream, ipc::FrameType::Hello, 0, "hello there");
        ipc::Frame frame;
        REQUIRE(ipc::read_frame(*stream, frame, 5000));
        CHECK(frame.type == ipc::FrameType::Error);
        CHECK(connection_was_dropped(*stream));
    }
    SUBCASE("a frame that announces more than the limit") {
        auto stream = raw_connection(t.endpoint);
        const uint8_t header[ipc::kHeaderSize] = {0xFF, 0xFF, 0xFF, 0x7F, static_cast<uint8_t>(ipc::FrameType::Request), 0, 0, 0, 1, 0, 0, 0};
        stream->write_all(header, sizeof(header));
        CHECK(connection_was_dropped(*stream));
    }
    SUBCASE("an unknown frame type") {
        auto stream = raw_connection(t.endpoint);
        const uint8_t header[ipc::kHeaderSize] = {0, 0, 0, 0, 0x7E, 0, 0, 0, 1, 0, 0, 0};
        stream->write_all(header, sizeof(header));
        CHECK(connection_was_dropped(*stream));
    }
    SUBCASE("a frame type only the service may send") {
        auto stream = raw_connection(t.endpoint);
        ipc::write_frame(*stream, ipc::FrameType::Response, 1, "{}");
        CHECK(connection_was_dropped(*stream));
    }

    // None of that disturbed the service.
    CHECK(t.connect()->call("status").value("default_model", "") == "alpha");
    CHECK(eventually([&] { return t.server->connection_count() == 0; }));
}

TEST_CASE("ipc: malformed requests get an error and the connection survives") {
    IpcFixture t;
    auto stream = raw_connection(t.endpoint);
    ipc::Frame frame;

    ipc::write_frame(*stream, ipc::FrameType::Request, 5, "this is not json");
    REQUIRE(ipc::read_frame(*stream, frame, 5000));
    CHECK(frame.type == ipc::FrameType::Error);
    CHECK(frame.request_id == 5);
    CHECK(json::parse(frame.text()).value("code", 0) == static_cast<int>(ErrorCode::InvalidArgument));

    ipc::write_frame(*stream, ipc::FrameType::Request, 6, json{{"method", 12}}.dump());
    REQUIRE(ipc::read_frame(*stream, frame, 5000));
    CHECK(frame.type == ipc::FrameType::Error);
    CHECK(frame.request_id == 6);

    // A cancel for a request that does not exist is ignored.
    ipc::write_frame(*stream, ipc::FrameType::Cancel, 77, "");

    ipc::write_frame(*stream, ipc::FrameType::Request, 7, json{{"method", "status"}}.dump());
    REQUIRE(ipc::read_frame(*stream, frame, 5000));
    CHECK(frame.type == ipc::FrameType::Response);
    CHECK(frame.request_id == 7);
    CHECK(json::parse(frame.text()).value("default_model", "") == "alpha");
}

TEST_CASE("ipc: one connection cannot queue unlimited work") {
    ipc::ServerOptions options;
    options.max_requests_per_connection = 2;
    IpcFixture t(options);
    t.f.state->close_gate();
    auto stream = raw_connection(t.endpoint);
    const std::string request = json{{"method", "synthesize"}, {"params", {{"text", "Hello there."}}}}.dump();

    ipc::write_frame(*stream, ipc::FrameType::Request, 1, request);
    ipc::write_frame(*stream, ipc::FrameType::Request, 2, request);
    REQUIRE(t.f.state->wait_until_blocked());
    ipc::write_frame(*stream, ipc::FrameType::Request, 3, request);
    // Reusing the id of a request in flight is refused too.
    ipc::write_frame(*stream, ipc::FrameType::Request, 1, request);

    // With the engine held, the only frames that can arrive are the two refusals (and the "start"
    // events of the accepted requests, which are skipped here).
    std::vector<std::pair<uint32_t, int>> refusals;
    ipc::Frame frame;
    while (refusals.size() < 2) {
        REQUIRE(ipc::read_frame(*stream, frame, 5000));
        if (frame.type == ipc::FrameType::Error) refusals.emplace_back(frame.request_id, json::parse(frame.text()).value("code", 0));
    }
    CHECK(refusals[0] == std::pair<uint32_t, int>{3, static_cast<int>(ErrorCode::Busy)});
    CHECK(refusals[1] == std::pair<uint32_t, int>{1, static_cast<int>(ErrorCode::InvalidArgument)});

    // Both accepted requests still complete.
    t.f.state->open_gate();
    int ended = 0;
    while (ended < 2) {
        REQUIRE(ipc::read_frame(*stream, frame, 5000));
        if (frame.type == ipc::FrameType::End) ++ended;
        CHECK(frame.type != ipc::FrameType::Error);
    }
}

TEST_CASE("ipc: the settings are read, and changed while the service runs") {
    const auto file = std::filesystem::temp_directory_path() / ("utts-config-" + platform::random_hex(6) + ".json");
    {
        ServiceConfig config;
        config.file = file;
        IpcFixture t({}, config);
        const auto client = t.connect();

        json settings = client->call("config");
        CHECK(settings.value("default_model", "") == "alpha");
        CHECK(settings.value("backend", "") == "cpu");
        CHECK(settings.value("device", 0) == -1);  // whichever card: the service chooses
        CHECK(settings.value("threads", -1) == 0);  // left to the service
        CHECK(settings.value("effective_threads", 0) >= 1);
        CHECK(settings.value("max_loaded_models", 0) == 1);
        CHECK(settings.value("idle_unload_seconds", 0) == 300);
        CHECK(settings.value("min_free_memory_mb", -1) == 0);
        CHECK(settings["backends"].size() > 1);
        // What the engine library beside this program was built for: the processor, and the
        // graphics backend its manifest names when the build has one.
        REQUIRE(settings["engine_backends"].is_array());
        REQUIRE_FALSE(settings["engine_backends"].empty());
        CHECK(settings["engine_backends"].at(0) == "cpu");
        CHECK(settings["engine_backends"].size() <= 2);
        CHECK(settings.value("file", "") == platform::utf8_from_path(file));
        CHECK_FALSE(std::filesystem::exists(file));  // reading the settings writes nothing

        // A name clients use for a model does as well as its id. Fewer threads mean the loaded
        // model is loaded again when it is next needed.
        CHECK(client->call("load", {{"model", "alpha"}}).value("loaded", "") == "alpha");
        settings = client->call("set_config", {{"default_model", "beta"}, {"threads", 3}, {"idle_unload_seconds", 90}});
        CHECK(settings.value("default_model", "") == "beta");
        CHECK(settings.value("threads", 0) == 3);
        CHECK(settings.value("effective_threads", 0) == 3);
        CHECK(settings.value("idle_unload_seconds", 0) == 90);
        CHECK(settings.value("max_loaded_models", 0) == 1);  // not named, not changed
        CHECK(client->call("status")["loaded_models"].empty());
        for (const json & model : client->call("models")["models"]) {
            CHECK(model.value("default", false) == (model.value("id", "") == "beta"));
        }
        CHECK(client->call("load").value("loaded", "") == "beta");  // no model named: the default one
        const json in_use = client->call("devices")["in_use"];
        REQUIRE(in_use.size() == 1);
        CHECK(in_use[0].value("model", "") == "beta");
        CHECK(in_use[0].value("threads", 0) == 3);

        // What is refused changes nothing, in the service or in the file.
        const json before = client->call("config");
        CHECK(code_of([&] { client->call("set_config", {{"rest_port", 80}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config", {{"threads", "many"}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config", {{"threads", 2.5}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config", {{"threads", 100000}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config", {{"device", 5000000000}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config", {{"backend", "quantum"}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config", {{"backend", 3}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config", {{"default_model", ""}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config", {{"default_model", "no-such-model"}}); }) == ErrorCode::NotFound);
        CHECK(code_of([&] { client->call("set_config", {{"threads", 5}, {"max_loaded_models", -1}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config"); }) == ErrorCode::InvalidArgument);
        CHECK(client->call("config") == before);
        CHECK(client->call("status")["loaded_models"].size() == 1);
    }
    // The file holds what was changed and nothing else, and a service started from it starts there.
    const ServiceConfig kept = load_config(file);
    CHECK(kept.default_model == "beta");
    CHECK(kept.threads == 3);
    CHECK(kept.idle_unload_seconds == 90);
    std::ifstream stream(file, std::ios::binary);
    const json written = json::parse(stream);
    stream.close();
    CHECK(written.size() == 3);
    std::filesystem::remove(file);
}

TEST_CASE("ipc: the models folder is a setting, and changing it says what became of the models") {
    const std::filesystem::path elsewhere = std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(6));
    const std::filesystem::path there = elsewhere / "models here";
    {
        IpcFixture t;
        const auto client = t.connect();
        const std::string here = platform::utf8_from_path(t.f.root);

        json settings = client->call("config");
        CHECK(settings.value("models_dir", "") == here);
        CHECK(settings["model_dirs"] == json::array({here}));
        CHECK_FALSE(settings.contains("models_moved"));
        CHECK(client->call("load", {{"model", "alpha"}}).value("loaded", "") == "alpha");

        settings = client->call("set_config", {{"models_dir", platform::utf8_from_path(there)}});
        CHECK(settings.value("models_dir", "") == platform::utf8_from_path(there));
        CHECK(settings["model_dirs"].size() == 1);
        json moved = settings["models_moved"];
        CHECK(moved.value("changed", false));
        CHECK(moved.value("from", "") == here);
        CHECK(moved.value("to", "") == platform::utf8_from_path(there));
        CHECK(moved["moved"] == json::array({"alpha", "beta"}));
        CHECK(moved["left"].empty());
        CHECK(moved.value("bytes", 0) == 14);
        CHECK(std::filesystem::exists(there / "alpha.bin"));
        CHECK_FALSE(std::filesystem::exists(t.f.root / "alpha.bin"));
        // The models are let go of for the move and are there to be used after it.
        CHECK(client->call("status")["loaded_models"].empty());
        for (const json & model : client->call("models")["models"]) {
            CHECK(model.value("installed", false) == (model.value("id", "") != "ghost"));
        }
        CHECK(client->call("load", {{"model", "alpha"}}).value("loaded", "") == "alpha");
        CHECK_FALSE(client->call("config").contains("models_moved"));  // it is the answer to the change only

        // The folder it has already: nothing moves and nothing is unloaded.
        settings = client->call("set_config", {{"models_dir", platform::utf8_from_path(there)}});
        CHECK_FALSE(settings["models_moved"].value("changed", true));
        CHECK(client->call("status")["loaded_models"].size() == 1);

        // A folder is a full path, as text.
        const json before = client->call("config");
        CHECK(code_of([&] { client->call("set_config", {{"models_dir", "models"}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config", {{"models_dir", ""}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config", {{"models_dir", 7}}); }) == ErrorCode::InvalidArgument);
        CHECK(code_of([&] { client->call("set_config", {{"model_dirs", json::array({"x"})}}); }) == ErrorCode::InvalidArgument);
        CHECK(client->call("config") == before);

        // A folder that cannot be made is the service's answer, with the code of a failed
        // write. It is not the connection that failed: the next call goes through it.
        std::ofstream(there / "a-file") << "x";
        CHECK(code_of([&] { client->call("set_config", {{"models_dir", platform::utf8_from_path(there / "a-file" / "models")}}); }) ==
              ErrorCode::IoError);
        CHECK(client->call("config") == before);
        CHECK(client->call("status")["loaded_models"].size() == 1);
    }
    std::error_code ec;
    std::filesystem::remove_all(elsewhere, ec);
}

TEST_CASE("ipc: connections over the limit are refused with Busy") {
    ipc::ServerOptions options;
    options.max_connections = 2;
    IpcFixture t(options);
    const auto first = t.connect();
    const auto second = t.connect();
    // Repeated, because the refusal races with the client's own handshake.
    for (int i = 0; i < 10; ++i) {
        CAPTURE(i);
        CHECK(code_of([&] { t.connect(); }) == ErrorCode::Busy);
    }
    CHECK(first->call("status").contains("version"));
    CHECK(second->call("status").contains("version"));
}

TEST_CASE("ipc: a closed connection makes room for a new one") {
    ipc::ServerOptions options;
    options.max_connections = 1;
    IpcFixture t(options);
    auto first = t.connect();
    CHECK(code_of([&] { t.connect(); }) == ErrorCode::Busy);
    first.reset();
    CHECK(eventually([&] { return code_of([&] { t.connect(); }) == ErrorCode::Ok; }));
}

TEST_CASE("ipc: shutdown is acknowledged before the hook runs") {
    IpcFixture t;
    const auto client = t.connect();
    CHECK(client->call("shutdown").value("ok", false));
    CHECK(eventually([&] { return t.shutdown_requests.load() == 1; }));
}

TEST_CASE("ipc: a call times out instead of hanging when the service does not answer") {
    // A listener that accepts and completes the handshake but never replies to requests.
    const std::string endpoint = unique_endpoint();
#ifndef _WIN32
    std::filesystem::create_directories(std::filesystem::path(endpoint).parent_path());
#endif
    const auto listener = ipc::listen(endpoint);
    std::unique_ptr<ipc::Stream> accepted;
    std::thread silent([&] {
        accepted = listener->accept();
        if (!accepted) return;
        ipc::Frame frame;
        if (!ipc::read_frame(*accepted, frame, 5000)) return;
        ipc::write_frame(*accepted, ipc::FrameType::Hello, 0, json{{"protocol", ipc::kProtocolVersion}}.dump());
        try {
            while (ipc::read_frame(*accepted, frame)) {
            }
        } catch (const Error &) {
        }
    });

    ipc::ConnectOptions options;
    options.endpoint = endpoint;
    auto client = ipc::Client::connect(options);
    const auto started = std::chrono::steady_clock::now();
    CHECK(code_of([&] { client->call("status", json::object(), 200); }) == ErrorCode::Timeout);
    CHECK(std::chrono::steady_clock::now() - started < 3s);
    // After a timeout the stream is out of step, so the client gives it up.
    CHECK(code_of([&] { client->call("status", json::object(), 200); }) != ErrorCode::Ok);

    client.reset();
    listener->close();
    silent.join();
}

TEST_CASE("ipc: the cards of the engine go by their names, and a check of the computer tells which is fastest") {
    IpcFixture t({}, laptop_config(), laptop_devices());
    const auto client = t.connect();

    // The cards as the engine counts them, which is what `device` means, and what the settings
    // come to: "vulkan, whichever card" is the one with memory of its own, not the first.
    json devices = client->call("devices");
    const json & cards = devices["engine"]["devices"];
    REQUIRE(cards.size() == 2);
    CHECK(cards[0].value("backend", "") == "vulkan");
    CHECK(cards[0].value("index", -1) == 0);
    CHECK(cards[0].value("name", "") == "Intel(R) UHD Graphics");
    CHECK(cards[0].value("kind", "") == "igpu");
    CHECK(cards[1].value("index", -1) == 1);
    CHECK(cards[1].value("name", "") == "NVIDIA GeForce RTX 3050 Laptop GPU");
    CHECK(cards[1].value("kind", "") == "gpu");
    CHECK(cards[1].value("memory_mb", 0) == 4096);
    CHECK(client->call("config").value("device", 0) == -1);
    CHECK(devices["configured"].value("device", 0) == -1);
    CHECK(devices["target"] == json{{"backend", "vulkan"}, {"device", 1}});
    // A card that is named is the card that is used, whatever it is.
    CHECK(client->call("set_config", {{"device", 0}}).value("device", -1) == 0);
    CHECK(client->call("devices")["target"] == json{{"backend", "vulkan"}, {"device", 0}});
    CHECK(client->call("set_config", {{"backend", "best"}, {"device", -1}}).value("device", 0) == -1);
    CHECK(client->call("devices")["target"] == json{{"backend", "vulkan"}, {"device", 1}});
    CHECK(code_of([&] { client->call("set_config", {{"device", -2}}); }) == ErrorCode::InvalidArgument);
    client->call("set_config", {{"backend", "vulkan"}});

    // Never checked: said so, and there is nothing to stop.
    json check = client->call("check_status");
    CHECK(check.value("state", "") == "none");
    CHECK_FALSE(check.contains("results"));
    CHECK_FALSE(client->call("cancel_check").value("cancelled", true));
    CHECK(code_of([&] { client->call("check", {{"model", "ghost"}}); }) == ErrorCode::ModelNotInstalled);
    CHECK(code_of([&] { client->call("check", {{"model", "nope"}}); }) == ErrorCode::NotFound);

    check = client->call("check");
    CHECK(check.value("state", "") == "running");
    CHECK(check.value("model", "") == "alpha");
    CHECK(check.value("steps", 0) == 4);
    REQUIRE(eventually([&] { return client->call("check_status").value("state", "") != "running"; }));
    check = client->call("check_status");
    REQUIRE(check.value("state", "") == "done");
    const json & results = check["results"];
    REQUIRE(results.size() == 4);
    CHECK(results[0].value("label", "") == "the processor, 8 threads");
    CHECK(results[0].value("rtf", 0.0) == doctest::Approx(0.5));
    CHECK(results[0].value("verdict", "") == "keeps_up");
    CHECK(results[1].value("label", "") == "the processor, 4 threads");
    CHECK(results[2].value("label", "") == "Intel(R) UHD Graphics (vulkan 0)");
    CHECK(results[2].value("verdict", "") == "slow");
    CHECK(results[3].value("label", "") == "NVIDIA GeForce RTX 3050 Laptop GPU (vulkan 1)");
    CHECK(results[3].value("verdict", "") == "fast");
    CHECK(results[3].value("fastest", false));
    CHECK(results[3].value("current", false));
    CHECK_FALSE(results[0].value("fastest", true));
    CHECK(check.value("fastest", -1) == 3);
    CHECK(check.value("verdict", "") == "fast");
    CHECK(check.value("in_use", false));
    // The threads are left to the service where the eight that were measured are what it would
    // take by itself, which depends on the machine the tests run on.
    const int threads_to_set = ServiceConfig().effective_threads() == 8 ? 0 : 8;
    CHECK(check["recommended"] == json{{"backend", "vulkan"}, {"device", 1}, {"threads", threads_to_set}});
    // The report is text to pass on: what was measured, by the names of the parts.
    const std::string report = check.value("report", "");
    CHECK(report.find("NVIDIA GeForce RTX 3050 Laptop GPU") != std::string::npos);
    CHECK(report.find("the processor, 8 threads") != std::string::npos);
    CHECK(report.find("Fastest:") != std::string::npos);
    CHECK(t.f.state->load_count() == 0);  // measured in the other process, not in this one

    // Settings that are not the fastest are told as such, and what the check recommends is
    // what `set_config` takes.
    client->call("set_config", {{"backend", "cpu"}});
    check = client->call("check_status");
    CHECK_FALSE(check.value("in_use", true));
    client->call("set_config", check["recommended"]);
    CHECK(client->call("check_status").value("in_use", false));
    CHECK(client->call("devices")["target"] == json{{"backend", "vulkan"}, {"device", 1}});
}

TEST_CASE("ipc: the voices of the system are a model told apart from the others, and a check recommends nothing for them") {
    IpcFixture t({}, laptop_config(), laptop_devices());
    t.f.catalog->add_built_in(*system_voices_model({{"token-of-anna", "Anna of the System", "en-US", "female"}}, "en-US"));
    const auto client = t.connect();

    int built_in = 0;
    const json models = client->call("models");
    for (const json & model : models["models"]) {
        const bool system = model.value("id", "") == kSystemVoicesModel;
        CHECK(model.value("built_in", !system) == system);
        if (!system) continue;
        ++built_in;
        CHECK(model.value("installed", false));
        CHECK(model.value("family", "") == kSystemVoicesFamily);
        CHECK(model.value("download_bytes", uint64_t{1}) == 0);
        CHECK(model.value("source", "x").empty());
        CHECK(model["preparation"].value("state", "") == "ready");
        CHECK(model.value("default_voice", "") == "anna-of-the-system");
    }
    CHECK(built_in == 1);
    const json voices = client->call("voices", {{"model", kSystemVoicesModel}})["voices"];
    REQUIRE(voices.size() == 1);
    CHECK(voices[0].value("id", "") == "anna-of-the-system");
    CHECK(voices[0].value("installed", false));
    CHECK(code_of([&] { client->call("download", {{"model", kSystemVoicesModel}}); }) == ErrorCode::Unsupported);
    CHECK(code_of([&] { client->call("remove", {{"model", kSystemVoicesModel}}); }) == ErrorCode::Unsupported);

    // The service is set to a card. The voices of the system do not use it, and are no reason
    // to take the models off it.
    client->call("check", {{"model", kSystemVoicesModel}});
    REQUIRE(eventually([&] { return client->call("check_status").value("state", "") != "running"; }));
    const json check = client->call("check_status");
    REQUIRE(check.value("state", "") == "done");
    CHECK(check["results"].size() == 1);
    CHECK(check.value("fastest", -1) == 0);
    CHECK(check.value("in_use", false));
    CHECK_FALSE(check.contains("recommended"));
    CHECK(client->call("config").value("backend", "") == "vulkan");
}

TEST_CASE("ipc: the report of a check names no folder, whatever the engine said of the file it could not open") {
    ServiceConfig config;
    config.threads = 2;
    config.measure_elsewhere = [](const MeasureJob & job) {
        // As a library says it: the whole path of the file, here with the other slash and in
        // capitals, as some spell what they were given.
        std::string file = platform::utf8_from_path(job.model_dirs.front() / "alpha.bin");
        std::string other = file;
        for (char & c : other) c = c == '\\' ? '/' : c == '/' ? '\\' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        MeasureOutcome outcome;
        outcome.problem = "cannot open " + file + " (again: " + other + ")";
        return outcome;
    };
    IpcFixture t({}, config);
    const auto client = t.connect();
    const std::string root = platform::utf8_from_path(t.f.root);

    client->call("check");
    REQUIRE(eventually([&] { return client->call("check_status").value("state", "") != "running"; }));
    const json check = client->call("check_status");
    REQUIRE(check.value("state", "") == "done");
    REQUIRE(check["results"].size() == 1);
    CHECK_FALSE(check["results"][0].value("ok", true));
    CHECK_FALSE(check.contains("fastest"));
    // Whoever is at the computer is told where; the text to pass on does not say.
    CHECK(check["results"][0].value("error", "").find(root) != std::string::npos);
    const std::string report = check.value("report", "");
    CHECK(report.find("did not speak: ") != std::string::npos);
    CHECK(report.find("cannot open <models>") != std::string::npos);
    CHECK(report.find("(again: <models>") != std::string::npos);
    CHECK(report.find(root) == std::string::npos);
    CHECK(report.find(t.f.root.filename().string()) == std::string::npos);
    CHECK(report.find("The model spoke on none of them.") != std::string::npos);
}
