#include <doctest/doctest.h>

#include <cstddef>
#include <cstring>
#include <future>

#include "support.h"
#include "utts.h"
#include "utts.hpp"

using namespace utts;
using namespace utts::test;
using namespace std::chrono_literals;

namespace {

// A connected C client that disconnects on scope exit.
struct CClient {
    utts_client * handle = nullptr;
    explicit CClient(const IpcFixture & t, const char * name = "sdk-test") {
        utts_connect_options options;
        utts_connect_options_init(&options);
        options.endpoint = t.endpoint.c_str();
        options.client_name = name;
        options.autostart = 0;
        REQUIRE(utts_connect(&options, &handle) == UTTS_OK);
        REQUIRE(handle != nullptr);
    }
    ~CClient() { utts_disconnect(handle); }
    operator utts_client *() const { return handle; }
};

struct Capture {
    int starts = 0;
    int sample_rate = 0;
    int channels = 0;
    std::vector<std::string> segment_texts;
    std::vector<utts_segment> segments;
    std::vector<int16_t> pcm;
    int cancel_after_chunks = 0;  // 0: never
    int chunks = 0;

    utts_callbacks callbacks() {
        utts_callbacks c{};
        c.user = this;
        c.on_start = [](void * user, int32_t rate, int32_t channel_count) {
            auto & self = *static_cast<Capture *>(user);
            self.starts += 1;
            self.sample_rate = rate;
            self.channels = channel_count;
        };
        c.on_segment = [](void * user, const utts_segment * segment) {
            auto & self = *static_cast<Capture *>(user);
            self.segments.push_back(*segment);
            self.segment_texts.emplace_back(segment->text);  // the pointer is only valid here
        };
        c.on_audio = [](void * user, const int16_t * samples, size_t count) -> int32_t {
            auto & self = *static_cast<Capture *>(user);
            self.pcm.insert(self.pcm.end(), samples, samples + count);
            self.chunks += 1;
            return self.cancel_after_chunks > 0 && self.chunks >= self.cancel_after_chunks ? 1 : 0;
        };
        return c;
    }
};

utts_speak_options speak_options(const char * text) {
    utts_speak_options options;
    utts_speak_options_init(&options);
    options.text = text;
    return options;
}

utts_stats empty_stats() {
    utts_stats stats{};
    stats.struct_size = static_cast<uint32_t>(sizeof(stats));
    return stats;
}

}  // namespace

TEST_CASE("sdk: the library identifies itself") {
    CHECK(utts_abi_version() == UTTS_ABI_VERSION);
    CHECK(std::string(utts_version()) == UTTS_VERSION_STRING);
    CHECK(std::string(utts_status_string(UTTS_OK)) == "ok");
    CHECK(std::string(utts_status_string(UTTS_NOT_CONNECTED)) == "not_connected");
    CHECK(std::string(utts_status_string(UTTS_MODEL_NOT_INSTALLED)) == "model_not_installed");
    CHECK(std::string(utts_status_string(static_cast<utts_status>(999))) == "unknown_error");
    CHECK(std::string(utts_status_string(static_cast<utts_status>(-1))) == "unknown_error");
}

TEST_CASE("sdk: status values match the service's error codes") {
    CHECK(static_cast<int>(UTTS_INVALID_ARGUMENT) == static_cast<int>(ErrorCode::InvalidArgument));
    CHECK(static_cast<int>(UTTS_NOT_FOUND) == static_cast<int>(ErrorCode::NotFound));
    CHECK(static_cast<int>(UTTS_MODEL_NOT_INSTALLED) == static_cast<int>(ErrorCode::ModelNotInstalled));
    CHECK(static_cast<int>(UTTS_MODEL_LOAD_FAILED) == static_cast<int>(ErrorCode::ModelLoadFailed));
    CHECK(static_cast<int>(UTTS_ENGINE_ERROR) == static_cast<int>(ErrorCode::EngineError));
    CHECK(static_cast<int>(UTTS_CANCELLED) == static_cast<int>(ErrorCode::Cancelled));
    CHECK(static_cast<int>(UTTS_BUSY) == static_cast<int>(ErrorCode::Busy));
    CHECK(static_cast<int>(UTTS_OUT_OF_MEMORY) == static_cast<int>(ErrorCode::OutOfMemory));
    CHECK(static_cast<int>(UTTS_UNSUPPORTED) == static_cast<int>(ErrorCode::Unsupported));
    CHECK(static_cast<int>(UTTS_UNAUTHORIZED) == static_cast<int>(ErrorCode::Unauthorized));
    CHECK(static_cast<int>(UTTS_IO_ERROR) == static_cast<int>(ErrorCode::IoError));
    CHECK(static_cast<int>(UTTS_TIMEOUT) == static_cast<int>(ErrorCode::Timeout));
    CHECK(static_cast<int>(UTTS_NOT_CONNECTED) == static_cast<int>(ErrorCode::NotConnected));
    CHECK(static_cast<int>(UTTS_PROTOCOL_ERROR) == static_cast<int>(ErrorCode::Protocol));
    CHECK(static_cast<int>(UTTS_INTERNAL) == static_cast<int>(ErrorCode::Internal));
}

TEST_CASE("sdk: connect reports the service version; a missing service is NOT_CONNECTED") {
    {
        IpcFixture t;
        CClient client(t);
        CHECK(std::string(utts_service_version(client)) == UTTS_VERSION_STRING);
        CHECK(eventually([&] { return t.server->connection_count() == 1; }));
    }

    const std::string nowhere = unique_endpoint();
    utts_connect_options options;
    utts_connect_options_init(&options);
    CHECK(options.struct_size == sizeof(options));
    CHECK(options.autostart == 1);
    options.endpoint = nowhere.c_str();
    options.autostart = 0;
    options.timeout_ms = 100;
    utts_client * client = reinterpret_cast<utts_client *>(uintptr_t{1});
    CHECK(utts_connect(&options, &client) == UTTS_NOT_CONNECTED);
    CHECK(client == nullptr);
    CHECK(std::string(utts_last_error(nullptr)).find("not running") != std::string::npos);

    // Autostart with a service executable that does not exist says so instead of waiting.
    options.autostart = 1;
    options.service_path = "/definitely/not/here/utts-service";
    CHECK(utts_connect(&options, &client) == UTTS_IO_ERROR);
    CHECK(client == nullptr);
    CHECK(std::string(utts_last_error(nullptr)).find("not found") != std::string::npos);

    CHECK(utts_connect(&options, nullptr) == UTTS_INVALID_ARGUMENT);
    options.struct_size = 0;
    CHECK(utts_connect(&options, &client) == UTTS_INVALID_ARGUMENT);
}

TEST_CASE("sdk: voices") {
    IpcFixture t;
    CClient client(t);

    utts_voice_list * list = nullptr;
    REQUIRE(utts_voices(client, nullptr, nullptr, &list) == UTTS_OK);
    REQUIRE(utts_voice_list_count(list) == 4);
    CHECK(std::string(utts_voice_list_get(list, 0)->id) == "ann");
    CHECK(std::string(utts_voice_list_get(list, 3)->id) == "boo");
    CHECK(utts_voice_list_get(list, 3)->installed == 0);
    CHECK(utts_voice_list_get(list, 4) == nullptr);
    utts_voice_list_free(list);

    REQUIRE(utts_voices(client, nullptr, "es", &list) == UTTS_OK);
    REQUIRE(utts_voice_list_count(list) == 1);
    const utts_voice * eva = utts_voice_list_get(list, 0);
    CHECK(std::string(eva->id) == "eva");
    CHECK(std::string(eva->model) == "alpha");
    CHECK(std::string(eva->language) == "es-ES");
    CHECK(std::string(eva->gender) == "female");
    CHECK(eva->installed == 1);
    CHECK(eva->is_default == 0);
    utts_voice_list_free(list);

    REQUIRE(utts_voices(client, "beta", "", &list) == UTTS_OK);
    REQUIRE(utts_voice_list_count(list) == 1);
    CHECK(std::string(utts_voice_list_get(list, 0)->id) == "bob");
    CHECK(utts_voice_list_get(list, 0)->is_default == 1);
    utts_voice_list_free(list);

    list = reinterpret_cast<utts_voice_list *>(uintptr_t{1});
    CHECK(utts_voices(client, "nope", nullptr, &list) == UTTS_NOT_FOUND);
    CHECK(list == nullptr);
    CHECK(std::string(utts_last_error(client)).find("nope") != std::string::npos);
}

TEST_CASE("sdk: models, load and unload") {
    IpcFixture t;
    CClient client(t);

    utts_model_list * list = nullptr;
    REQUIRE(utts_models(client, &list) == UTTS_OK);
    REQUIRE(utts_model_list_count(list) == 3);
    const utts_model * alpha = utts_model_list_get(list, 0);
    CHECK(std::string(alpha->id) == "alpha");
    CHECK(std::string(alpha->family) == "fake_alpha");
    CHECK(std::string(alpha->default_voice) == "ann");
    CHECK(alpha->sample_rate == 16000);
    CHECK(alpha->installed == 1);
    CHECK(alpha->loaded == 0);
    CHECK(alpha->is_default == 1);
    CHECK(alpha->voice_count == 2);
    CHECK(utts_model_list_get(list, 2)->installed == 0);
    CHECK(utts_model_list_get(list, 3) == nullptr);
    utts_model_list_free(list);

    CHECK(utts_load_model(client, "beta") == UTTS_OK);
    CHECK(t.f.state->load_count() == 1);
    REQUIRE(utts_models(client, &list) == UTTS_OK);
    CHECK(utts_model_list_get(list, 1)->loaded == 1);
    utts_model_list_free(list);

    CHECK(utts_load_model(client, nullptr) == UTTS_OK);  // the default model
    CHECK(t.f.state->load_count() == 2);
    CHECK(utts_unload_model(client, nullptr) == UTTS_OK);  // everything
    {
        std::lock_guard lock(t.f.state->mutex);
        CHECK(t.f.state->live_models == 0);
    }
    CHECK(utts_load_model(client, "ghost") == UTTS_MODEL_NOT_INSTALLED);
    CHECK(utts_unload_model(client, "nope") == UTTS_NOT_FOUND);
}

TEST_CASE("sdk: speak streams the same audio the service produced") {
    IpcFixture t;
    CClient client(t);
    Capture capture;
    const utts_callbacks callbacks = capture.callbacks();
    const utts_speak_options options = speak_options(kThreeSentences.c_str());
    utts_stats stats = empty_stats();
    REQUIRE(utts_speak(client, &options, &callbacks, &stats) == UTTS_OK);

    CHECK(capture.starts == 1);
    CHECK(capture.sample_rate == 16000);
    CHECK(capture.channels == 1);
    CHECK(capture.pcm == drain(*t.f.say(kThreeSentences)).pcm);

    REQUIRE(capture.segments.size() == 3);
    uint64_t frames = 0;
    for (size_t i = 0; i < 3; ++i) {
        CHECK(capture.segments[i].index == i);
        CHECK(capture.segments[i].count == 3);
        CHECK(capture.segments[i].audio_offset_frames == frames);
        CHECK(capture.segments[i].audio_frames == capture.segment_texts[i].size() * FakeEngineState::kFramesPerByte);
        CHECK(kThreeSentences.substr(capture.segments[i].text_offset, capture.segments[i].text_length).find(capture.segment_texts[i]) !=
              std::string::npos);
        frames += capture.segments[i].audio_frames;
    }

    CHECK(stats.struct_size == sizeof(stats));
    CHECK(stats.sample_rate == 16000);
    CHECK(stats.cancelled == 0);
    CHECK(stats.segments == 3);
    CHECK(stats.audio_frames == frames);
    CHECK(stats.audio_ms == doctest::Approx(frames * 1000.0 / 16000.0).epsilon(0.001));
    CHECK(std::string(stats.model) == "alpha");
    CHECK(std::string(stats.voice) == "ann");
    CHECK(std::string(stats.backend) == "cpu");

    // Callbacks and statistics are optional.
    CHECK(utts_speak(client, &options, nullptr, nullptr) == UTTS_OK);
    utts_callbacks none{};
    CHECK(utts_speak(client, &options, &none, nullptr) == UTTS_OK);
}

TEST_CASE("sdk: speak options reach the engine") {
    IpcFixture t;
    {
        std::lock_guard lock(t.f.state->mutex);
        t.f.state->native_speed = true;
    }
    CClient client(t, "reader");
    utts_speak_options options = speak_options("# Title\n\nSome **bold** words.");
    options.voice = "eva";
    options.speed = 1.5f;
    options.markdown = 1;
    options.has_seed = 1;
    options.seed = 1234567890123LL;
    options.priority = UTTS_PRIORITY_INTERACTIVE;
    utts_stats stats = empty_stats();
    REQUIRE(utts_speak(client, &options, nullptr, &stats) == UTTS_OK);
    CHECK(std::string(stats.voice) == "eva");

    const auto calls = t.f.state->snapshot_calls();
    REQUIRE_FALSE(calls.empty());
    for (const auto & call : calls) {
        CHECK(call.voice == "eva");
        CHECK(call.language == "es");
        CHECK(call.speed == doctest::Approx(1.5f));
        CHECK(call.seed == 1234567890123LL);
        CHECK(call.text.find('#') == std::string::npos);
        CHECK(call.text.find('*') == std::string::npos);
    }

    // A language alone selects that language's first voice.
    options = speak_options("Hola.");
    options.language = "es";
    REQUIRE(utts_speak(client, &options, nullptr, &stats) == UTTS_OK);
    CHECK(std::string(stats.voice) == "eva");
}

TEST_CASE("sdk: a nonzero return from on_audio cancels, which is not an error") {
    IpcFixture t;
    {
        std::lock_guard lock(t.f.state->mutex);
        t.f.state->synth_delay = 20ms;
    }
    std::string text;
    for (int i = 0; i < 40; ++i) text += "This is sentence number " + std::to_string(i) + " of many. ";
    CClient client(t);
    Capture capture;
    capture.cancel_after_chunks = 1;
    const utts_callbacks callbacks = capture.callbacks();
    const utts_speak_options options = speak_options(text.c_str());
    utts_stats stats = empty_stats();
    REQUIRE(utts_speak(client, &options, &callbacks, &stats) == UTTS_OK);
    CHECK(stats.cancelled == 1);
    CHECK(capture.chunks == 1);
    CHECK(t.f.state->call_count() < 40);

    // The client is ready for the next request.
    Capture next;
    const utts_callbacks next_callbacks = next.callbacks();
    const utts_speak_options short_options = speak_options("Next.");
    REQUIRE(utts_speak(client, &short_options, &next_callbacks, &stats) == UTTS_OK);
    CHECK(stats.cancelled == 0);
    CHECK_FALSE(next.pcm.empty());
}

TEST_CASE("sdk: utts_cancel from another thread releases a blocked utts_speak") {
    IpcFixture t;
    t.f.state->close_gate();
    CClient client(t);
    utts_stats stats = empty_stats();
    auto result = std::async(std::launch::async, [&] {
        const utts_speak_options options = speak_options(kThreeSentences.c_str());
        return utts_speak(client, &options, nullptr, &stats);
    });
    REQUIRE(t.f.state->wait_until_blocked());
    utts_cancel(client);
    REQUIRE(result.wait_for(5s) == std::future_status::ready);
    CHECK(result.get() == UTTS_OK);
    CHECK(stats.cancelled == 1);
    t.f.state->open_gate();
    utts_cancel(client);  // nothing running: harmless
}

TEST_CASE("sdk: failures return the service's status and a message") {
    IpcFixture t;
    CClient client(t);
    utts_speak_options options = speak_options("Hi.");

    options.model = "ghost";
    CHECK(utts_speak(client, &options, nullptr, nullptr) == UTTS_MODEL_NOT_INSTALLED);
    CHECK(std::string(utts_last_error(client)).find("ghost") != std::string::npos);

    options = speak_options("Hi.");
    options.voice = "nobody";
    CHECK(utts_speak(client, &options, nullptr, nullptr) == UTTS_NOT_FOUND);
    CHECK(std::string(utts_last_error(client)).find("nobody") != std::string::npos);

    options = speak_options("Hi.");
    options.speed = 0.0f;
    CHECK(utts_speak(client, &options, nullptr, nullptr) == UTTS_INVALID_ARGUMENT);

    options = speak_options("Hi.");
    options.priority = 99;
    CHECK(utts_speak(client, &options, nullptr, nullptr) == UTTS_INVALID_ARGUMENT);

    options = speak_options(nullptr);
    CHECK(utts_speak(client, &options, nullptr, nullptr) == UTTS_INVALID_ARGUMENT);
    CHECK(std::string(utts_last_error(client)).find("text") != std::string::npos);

    options = speak_options("\xff\xfe not utf-8");
    CHECK(utts_speak(client, &options, nullptr, nullptr) == UTTS_INVALID_ARGUMENT);
    CHECK(std::string(utts_last_error(client)).find("UTF-8") != std::string::npos);

    options = speak_options("Hi.");
    options.struct_size = 0;
    CHECK(utts_speak(client, &options, nullptr, nullptr) == UTTS_INVALID_ARGUMENT);
    CHECK(utts_speak(client, nullptr, nullptr, nullptr) == UTTS_INVALID_ARGUMENT);

    options = speak_options("Hi.");
    utts_stats unsized{};
    CHECK(utts_speak(client, &options, nullptr, &unsized) == UTTS_INVALID_ARGUMENT);

    {
        std::lock_guard lock(t.f.state->mutex);
        t.f.state->fail_on_text = "boom";
    }
    options = speak_options("This goes boom.");
    CHECK(utts_speak(client, &options, nullptr, nullptr) == UTTS_ENGINE_ERROR);

    // None of that broke the connection.
    options = speak_options("Fine again.");
    utts_stats stats = empty_stats();
    CHECK(utts_speak(client, &options, nullptr, &stats) == UTTS_OK);
    CHECK(stats.segments == 1);
}

TEST_CASE("sdk: callers built against a smaller struct keep working") {
    IpcFixture t;
    CClient client(t);

    // An "old" caller whose options end before `speed`: what lies beyond must not be read.
    utts_speak_options options = speak_options("Hello there.");
    options.struct_size = static_cast<uint32_t>(offsetof(utts_speak_options, speed));
    options.speed = 99.0f;
    options.volume = -5.0f;
    options.priority = 77;

    // An "old" caller whose statistics end before the names: what lies beyond must not be written.
    utts_stats stats;
    std::memset(&stats, 0x5A, sizeof(stats));
    stats.struct_size = static_cast<uint32_t>(offsetof(utts_stats, model));
    REQUIRE(utts_speak(client, &options, nullptr, &stats) == UTTS_OK);
    CHECK(stats.struct_size == offsetof(utts_stats, model));
    CHECK(stats.segments == 1);
    CHECK(stats.sample_rate == 16000);
    CHECK(stats.rtf >= 0.0);
    CHECK(static_cast<unsigned char>(stats.model[0]) == 0x5A);
    CHECK(static_cast<unsigned char>(stats.backend[sizeof(stats.backend) - 1]) == 0x5A);

    const auto calls = t.f.state->snapshot_calls();
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].speed == doctest::Approx(1.0f));

    // A "newer" caller with a bigger struct: the part this library knows is used.
    struct Bigger {
        utts_speak_options base;
        char future[64];
    } bigger{};
    utts_speak_options_init(&bigger.base);
    bigger.base.struct_size = static_cast<uint32_t>(sizeof(bigger));
    bigger.base.text = "Hello again.";
    stats = empty_stats();
    CHECK(utts_speak(client, &bigger.base, nullptr, &stats) == UTTS_OK);
}

TEST_CASE("sdk: utts_call_json") {
    IpcFixture t;
    CClient client(t);

    char * text = nullptr;
    REQUIRE(utts_call_json(client, "status", nullptr, &text) == UTTS_OK);
    REQUIRE(text != nullptr);
    CHECK(api::json::parse(text).value("default_model", "") == "alpha");
    utts_string_free(text);

    REQUIRE(utts_call_json(client, "voices", R"({"language":"es"})", &text) == UTTS_OK);
    CHECK(api::json::parse(text)["voices"].size() == 1);
    utts_string_free(text);

    text = reinterpret_cast<char *>(uintptr_t{1});
    CHECK(utts_call_json(client, "no-such-method", "{}", &text) == UTTS_NOT_FOUND);
    CHECK(text == nullptr);
    CHECK(utts_call_json(client, "status", "{broken", &text) == UTTS_INVALID_ARGUMENT);
    CHECK(utts_call_json(client, "status", "[1,2]", &text) == UTTS_INVALID_ARGUMENT);
    CHECK(utts_call_json(client, "synthesize", R"({"text":"Hi."})", &text) == UTTS_INVALID_ARGUMENT);
    CHECK(utts_call_json(client, nullptr, nullptr, &text) == UTTS_INVALID_ARGUMENT);
    CHECK(utts_call_json(client, "status", nullptr, nullptr) == UTTS_INVALID_ARGUMENT);
    CHECK(t.f.state->call_count() == 0);
}

TEST_CASE("sdk: NULL handles and pointers are rejected, not dereferenced") {
    utts_voice_list * voices = nullptr;
    utts_model_list * models = nullptr;
    char * text = nullptr;
    const utts_speak_options options = speak_options("Hi.");
    CHECK(utts_voices(nullptr, nullptr, nullptr, &voices) == UTTS_INVALID_ARGUMENT);
    CHECK(utts_models(nullptr, &models) == UTTS_INVALID_ARGUMENT);
    CHECK(utts_speak(nullptr, &options, nullptr, nullptr) == UTTS_INVALID_ARGUMENT);
    CHECK(utts_load_model(nullptr, "alpha") == UTTS_INVALID_ARGUMENT);
    CHECK(utts_unload_model(nullptr, "alpha") == UTTS_INVALID_ARGUMENT);
    CHECK(utts_call_json(nullptr, "status", nullptr, &text) == UTTS_INVALID_ARGUMENT);
    utts_cancel(nullptr);
    utts_disconnect(nullptr);
    utts_voice_list_free(nullptr);
    utts_model_list_free(nullptr);
    utts_string_free(nullptr);
    utts_connect_options_init(nullptr);
    utts_speak_options_init(nullptr);
    CHECK(utts_voice_list_count(nullptr) == 0);
    CHECK(utts_voice_list_get(nullptr, 0) == nullptr);
    CHECK(utts_model_list_count(nullptr) == 0);
    CHECK(utts_model_list_get(nullptr, 0) == nullptr);
    CHECK(utts_last_error(nullptr) != nullptr);
    CHECK(std::string(utts_service_version(nullptr)).empty());

    IpcFixture t;
    CClient client(t);
    CHECK(utts_voices(client, nullptr, nullptr, nullptr) == UTTS_INVALID_ARGUMENT);
    CHECK(utts_models(client, nullptr) == UTTS_INVALID_ARGUMENT);
}

TEST_CASE("sdk: losing the service is reported, not hung on") {
    auto t = std::make_unique<IpcFixture>();
    CClient client(*t);
    t.reset();  // the service goes away
    utts_voice_list * list = nullptr;
    const utts_status status = utts_voices(client, nullptr, nullptr, &list);
    CHECK((status == UTTS_NOT_CONNECTED || status == UTTS_IO_ERROR));
    CHECK(list == nullptr);
    CHECK_FALSE(std::string(utts_last_error(client)).empty());
    const utts_speak_options options = speak_options("Hi.");
    const utts_status again = utts_speak(client, &options, nullptr, nullptr);
    CHECK((again == UTTS_NOT_CONNECTED || again == UTTS_IO_ERROR));
}

// ---- C++ wrapper -----------------------------------------------------------------------------

namespace {

sdk::ConnectOptions cpp_options(const IpcFixture & t) {
    sdk::ConnectOptions options;
    options.endpoint = t.endpoint;
    options.client_name = "cpp-test";
    options.autostart = false;
    return options;
}

}  // namespace

TEST_CASE("sdk c++: lists, speaks and reports statistics") {
    IpcFixture t;
    sdk::Client client(cpp_options(t));
    CHECK(client.service_version() == UTTS_VERSION_STRING);

    const auto models = client.models();
    REQUIRE(models.size() == 3);
    CHECK(models[0].id == "alpha");
    CHECK(models[0].is_default);
    CHECK_FALSE(models[2].installed);

    const auto spanish = client.voices("", "es");
    REQUIRE(spanish.size() == 1);
    CHECK(spanish[0].id == "eva");
    CHECK(spanish[0].language == "es-ES");
    CHECK(client.voices("beta").size() == 1);

    std::vector<int16_t> pcm;
    std::vector<sdk::Segment> segments;
    int sample_rate = 0;
    sdk::Callbacks callbacks;
    callbacks.on_start = [&](int rate, int) { sample_rate = rate; };
    callbacks.on_segment = [&](const sdk::Segment & segment) { segments.push_back(segment); };
    callbacks.on_audio = [&](const int16_t * samples, size_t count) {
        pcm.insert(pcm.end(), samples, samples + count);
        return true;
    };
    const sdk::Stats stats = client.speak(kThreeSentences, {}, callbacks);
    CHECK(sample_rate == 16000);
    CHECK(pcm == drain(*t.f.say(kThreeSentences)).pcm);
    REQUIRE(segments.size() == 3);
    CHECK(segments[2].index == 2);
    CHECK_FALSE(segments[2].text.empty());
    CHECK(stats.model == "alpha");
    CHECK(stats.voice == "ann");
    CHECK(stats.segments == 3);
    CHECK(stats.audio_frames == pcm.size());
    CHECK_FALSE(stats.cancelled);

    sdk::SpeakOptions options;
    options.voice = "eva";
    options.seed = 7;
    CHECK(client.speak("Hola.", options).voice == "eva");
    CHECK(t.f.state->snapshot_calls().back().seed == 7);

    client.load_model("beta");
    CHECK(client.call("status").find("\"beta\"") != std::string::npos);
    client.unload_model();
}

TEST_CASE("sdk c++: returning false cancels; exceptions from callbacks cancel and propagate") {
    IpcFixture t;
    sdk::Client client(cpp_options(t));

    sdk::Callbacks stop_at_once;
    stop_at_once.on_audio = [](const int16_t *, size_t) { return false; };
    CHECK(client.speak(kThreeSentences, {}, stop_at_once).cancelled);

    sdk::Callbacks throwing;
    throwing.on_audio = [](const int16_t *, size_t) -> bool { throw std::runtime_error("device lost"); };
    CHECK_THROWS_WITH_AS(client.speak(kThreeSentences, {}, throwing), "device lost", std::runtime_error);

    sdk::Callbacks throwing_early;
    throwing_early.on_start = [](int, int) { throw std::logic_error("no device"); };
    int audio_calls = 0;
    throwing_early.on_audio = [&](const int16_t *, size_t) {
        ++audio_calls;
        return true;
    };
    CHECK_THROWS_AS(client.speak(kThreeSentences, {}, throwing_early), std::logic_error);
    CHECK(audio_calls == 0);  // nothing is delivered after a callback failed

    // The client survives all of it.
    CHECK(client.speak("Still fine.").segments == 1);
}

TEST_CASE("sdk c++: a request its callback stopped counts as cancelled, even when the service had finished it") {
    IpcFixture t;
    sdk::Client client(cpp_options(t));

    // A short text on a fast engine: by the time the callback says no, the service has
    // synthesized and sent everything, and the cancellation it is sent stops nothing.
    sdk::Callbacks stop_late;
    int audio_calls = 0;
    stop_late.on_audio = [&](const int16_t *, size_t) {
        ++audio_calls;
        CHECK(eventually([&] { return t.f.service->metrics().requests_completed == 1; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));  // and the end of it is on its way
        return false;
    };
    const sdk::Stats stats = client.speak("Hi.", {}, stop_late);
    CHECK(audio_calls == 1);
    CHECK(stats.cancelled);  // the caller cut it short: the audio after that was not delivered
    CHECK(client.speak("Still fine.").segments == 1);
}

TEST_CASE("sdk c++: errors are exceptions with the status; clients can be moved") {
    IpcFixture t;
    sdk::Client client(cpp_options(t));
    try {
        sdk::SpeakOptions options;
        options.voice = "nobody";
        client.speak("Hi.", options);
        FAIL("expected an exception");
    } catch (const sdk::Error & e) {
        CHECK(e.status() == UTTS_NOT_FOUND);
        CHECK(std::string(e.what()).find("nobody") != std::string::npos);
    }
    CHECK_THROWS_AS(client.voices("nope"), sdk::Error);

    sdk::Client moved(std::move(client));
    CHECK(moved.voices().size() == 4);
    sdk::Client other(cpp_options(t));
    other = std::move(moved);
    CHECK(other.models().size() == 3);

    sdk::ConnectOptions nowhere;
    nowhere.endpoint = unique_endpoint();
    nowhere.autostart = false;
    nowhere.timeout_ms = 100;
    try {
        sdk::Client unreachable(nowhere);
        FAIL("expected an exception");
    } catch (const sdk::Error & e) {
        CHECK(e.status() == UTTS_NOT_CONNECTED);
    }
}

TEST_CASE("sdk c++: cancel from another thread") {
    IpcFixture t;
    t.f.state->close_gate();
    sdk::Client client(cpp_options(t));
    auto result = std::async(std::launch::async, [&] { return client.speak(kThreeSentences); });
    REQUIRE(t.f.state->wait_until_blocked());
    client.cancel();
    REQUIRE(result.wait_for(5s) == std::future_status::ready);
    CHECK(result.get().cancelled);
    t.f.state->open_gate();
}
