#include <doctest/doctest.h>

#include <httplib.h>

#include <cstring>
#include <future>

#include "support.h"

using namespace utts;
using namespace utts::test;
using namespace std::chrono_literals;
using api::json;

namespace {

const char * const kSpeech = "/v1/audio/speech";
const char * const kJson = "application/json";

httplib::Headers bearer(const std::string & token = RestFixture::kToken) { return {{"Authorization", "Bearer " + token}}; }

struct Http {
    httplib::Client client;
    explicit Http(const RestFixture & t) : client("127.0.0.1", t.port()) {
        client.set_connection_timeout(5s);
        client.set_read_timeout(15s);
    }
    httplib::Result speech(const json & body, const httplib::Headers & headers = {}) {
        return client.Post(kSpeech, headers, body.dump(), kJson);
    }
    httplib::Result post(const std::string & path, const json & body, const httplib::Headers & headers = {}) {
        return client.Post(path, headers, body.dump(), kJson);
    }
    httplib::Result get(const std::string & path, const httplib::Headers & headers = {}) { return client.Get(path, headers); }
};

json error_of(const httplib::Result & result) {
    const json body = json::parse(result->body, nullptr, false);
    return body.is_object() && body.contains("error") ? body["error"] : json::object();
}

uint32_t u32_at(const std::string & bytes, size_t offset) {
    uint32_t value = 0;
    for (int i = 3; i >= 0; --i) value = (value << 8) | static_cast<uint8_t>(bytes[offset + static_cast<size_t>(i)]);
    return value;
}

uint16_t u16_at(const std::string & bytes, size_t offset) {
    return static_cast<uint16_t>(static_cast<uint8_t>(bytes[offset]) | (static_cast<uint8_t>(bytes[offset + 1]) << 8));
}

std::vector<int16_t> samples_of(const std::string & bytes, size_t offset = 0) {
    std::vector<int16_t> samples((bytes.size() - offset) / sizeof(int16_t));
    if (!samples.empty()) std::memcpy(samples.data(), bytes.data() + offset, samples.size() * sizeof(int16_t));
    return samples;
}

std::string base64_decode(const std::string & text) {
    std::string out;
    uint32_t buffer = 0;
    int bits = 0;
    for (const char c : text) {
        int value = -1;
        if (c >= 'A' && c <= 'Z') value = c - 'A';
        else if (c >= 'a' && c <= 'z') value = c - 'a' + 26;
        else if (c >= '0' && c <= '9') value = c - '0' + 52;
        else if (c == '+') value = 62;
        else if (c == '/') value = 63;
        else continue;  // padding
        buffer = (buffer << 6) | static_cast<uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
        }
    }
    return out;
}

// The payloads of the "data:" lines of a server-sent event stream.
std::vector<std::string> sse_events(const std::string & body) {
    std::vector<std::string> events;
    size_t start = 0;
    while (start < body.size()) {
        const size_t end = body.find("\n\n", start);
        const std::string block = body.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (block.rfind("data: ", 0) == 0) events.push_back(block.substr(6));
        if (end == std::string::npos) break;
        start = end + 2;
    }
    return events;
}

ErrorCode start_error(rest::Server & server) {
    try {
        server.start();
    } catch (const Error & e) {
        return e.code();
    }
    return ErrorCode::Ok;
}

}  // namespace

TEST_CASE("rest: read-only endpoints") {
    RestFixture t;
    Http http(t);

    auto result = http.get("/health");
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK(json::parse(result->body).value("status", "") == "ok");
    CHECK(result->get_header_value("X-Content-Type-Options") == "nosniff");
    CHECK(result->get_header_value("Cache-Control") == "no-store");
    CHECK(result->get_header_value("Access-Control-Allow-Origin").empty());

    result = http.get("/v1/models");
    REQUIRE(result);
    CHECK(result->status == 200);
    const json models = json::parse(result->body);
    CHECK(models.value("object", "") == "list");
    REQUIRE(models["data"].size() == 2);  // "ghost" is not installed
    CHECK(models["data"][0].value("id", "") == "alpha");
    CHECK(models["data"][1].value("id", "") == "beta");
    CHECK(models["data"][0].value("object", "") == "model");

    result = http.get("/api/status");
    REQUIRE(result);
    CHECK(json::parse(result->body).value("default_model", "") == "alpha");

    result = http.get("/api/models");
    REQUIRE(result);
    CHECK(json::parse(result->body)["models"].size() == 3);

    result = http.get("/api/voices?language=es");
    REQUIRE(result);
    const json spanish = json::parse(result->body);
    REQUIRE(spanish["voices"].size() == 1);
    CHECK(spanish["voices"][0].value("id", "") == "eva");

    result = http.get("/v1/audio/voices");
    REQUIRE(result);
    CHECK(json::parse(result->body)["voices"] == json::array({"ann", "eva"}));
    result = http.get("/v1/audio/voices?model=beta");
    REQUIRE(result);
    CHECK(json::parse(result->body)["voices"] == json::array({"bob"}));
    result = http.get("/api/voices?model=nope");
    REQUIRE(result);
    CHECK(result->status == 404);

    for (const char * path : {"/api/languages", "/api/devices", "/api/memory", "/api/metrics"}) {
        CAPTURE(path);
        result = http.get(path);
        REQUIRE(result);
        CHECK(result->status == 200);
        CHECK(json::parse(result->body, nullptr, false).is_object());
    }
    CHECK(t.f.state->load_count() == 0);  // nothing above needed a model in memory
}

// What an MPEG audio frame header at `offset` says, or 0 for its size when there is none.
struct Mp3Frame {
    size_t size = 0;
    int version = 0;  // 1, 2, or 25 for MPEG-2.5
    int kbps = 0;
    int sample_rate = 0;
    bool mono = false;
};

Mp3Frame mp3_frame_at(const std::string & data, size_t offset) {
    Mp3Frame frame;
    if (offset + 4 > data.size()) return frame;
    const auto byte = [&](size_t i) { return static_cast<uint8_t>(data[offset + i]); };
    if (byte(0) != 0xFF || (byte(1) & 0xE0) != 0xE0) return frame;
    const int version_bits = (byte(1) >> 3) & 3;
    const int bitrate_index = byte(2) >> 4;
    const int rate_index = (byte(2) >> 2) & 3;
    if (version_bits == 1 || ((byte(1) >> 1) & 3) != 1 || bitrate_index == 0 || bitrate_index == 15 || rate_index == 3) return frame;
    static const int kRates[3] = {44100, 48000, 32000};
    static const int kV1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
    static const int kV2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
    frame.version = version_bits == 3 ? 1 : version_bits == 2 ? 2 : 25;
    frame.kbps = frame.version == 1 ? kV1[bitrate_index] : kV2[bitrate_index];
    frame.sample_rate = kRates[rate_index] / (frame.version == 1 ? 1 : frame.version == 2 ? 2 : 4);
    frame.mono = (byte(3) >> 6) == 3;
    frame.size = static_cast<size_t>((frame.version == 1 ? 144 : 72) * frame.kbps * 1000 / frame.sample_rate + ((byte(2) >> 1) & 1));
    return frame;
}

// Checks that `data` is MP3 frames from end to end, and returns how many.
int mp3_frames(const std::string & data, int sample_rate) {
    size_t offset = 0;
    int frames = 0;
    while (offset < data.size()) {
        const Mp3Frame frame = mp3_frame_at(data, offset);
        REQUIRE_MESSAGE(frame.size > 0, "no MP3 frame at byte " << offset << " of " << data.size());
        CHECK(frame.sample_rate == sample_rate);
        CHECK(frame.mono);
        offset += frame.size;
        ++frames;
    }
    CHECK(offset == data.size());
    return frames;
}

TEST_CASE("rest: without a format the answer is MP3, as OpenAI's is") {
    RestFixture t;
    Http http(t);
    const auto result = http.speech({{"model", "tts-1"}, {"voice", "alloy"}, {"input", kThreeSentences}});
    REQUIRE(result);
    REQUIRE(result->status == 200);
    CHECK(result->get_header_value("Content-Type") == "audio/mpeg");
    CHECK(result->get_header_value("X-UTTS-Format") == "mp3");
    CHECK(result->get_header_value("X-UTTS-Sample-Rate") == "16000");
    CHECK_FALSE(result->has_header("X-UTTS-Format-Fallback"));
    // As many frames of 576 samples as the audio needs, and the few the encoder adds.
    const size_t samples = drain(*t.f.say(kThreeSentences)).pcm.size();
    const int frames = mp3_frames(result->body, 16000);
    CHECK(frames >= static_cast<int>(samples / 576));
    CHECK(frames <= static_cast<int>(samples / 576) + 4);
    CHECK(mp3_frame_at(result->body, 0).version == 2);
    CHECK(mp3_frame_at(result->body, 0).kbps == 64);

    // Asked for by name it is the same file, and streamed it is the same bytes in pieces.
    const auto named = http.speech({{"model", "tts-1"}, {"voice", "alloy"}, {"input", kThreeSentences}, {"response_format", "mp3"}});
    REQUIRE(named);
    CHECK(named->body == result->body);
    const auto streamed = http.speech({{"voice", "alloy"}, {"input", kThreeSentences}, {"response_format", "mp3"}, {"stream", true}});
    REQUIRE(streamed);
    REQUIRE(streamed->status == 200);
    CHECK(streamed->get_header_value("Content-Type") == "audio/mpeg");
    CHECK(streamed->get_header_value("Transfer-Encoding") == "chunked");
    CHECK(streamed->get_header_value("X-UTTS-Format") == "mp3");
    CHECK(streamed->body == result->body);

    // Nothing to say is an empty answer, not a failure.
    const auto nothing = http.speech({{"input", "..."}, {"stream", true}});
    REQUIRE(nothing);
    CHECK(nothing->status == 200);
}

TEST_CASE("rest: server-sent events carry MP3 too") {
    RestFixture t;
    Http http(t);
    const auto whole = http.speech({{"input", kThreeSentences}});
    const auto result = http.speech({{"input", kThreeSentences}, {"stream_format", "sse"}});
    REQUIRE(whole);
    REQUIRE(result);
    REQUIRE(result->status == 200);
    CHECK(result->get_header_value("Content-Type") == "text/event-stream");
    CHECK(result->get_header_value("X-UTTS-Format") == "mp3");
    // Every delta is a piece of the same file.
    std::string audio;
    int deltas = 0;
    const std::vector<std::string> events = sse_events(result->body);
    REQUIRE(events.size() >= 3);
    for (const std::string & text : events) {
        if (text == "[DONE]") continue;
        const json event = json::parse(text);
        if (event.value("type", "") != "speech.audio.delta") continue;
        const std::string encoded = event.value("audio", "");
        CHECK_FALSE(encoded.empty());
        audio += base64_decode(encoded);
        ++deltas;
    }
    CHECK(events.back() == "[DONE]");
    CHECK(deltas >= 1);
    CHECK(audio == whole->body);
}

TEST_CASE("rest: speech returns a complete WAV file, with OpenAI's model and voice names") {
    RestFixture t;
    Http http(t);
    const auto result = http.speech({{"model", "tts-1"}, {"voice", "alloy"}, {"input", kThreeSentences}, {"response_format", "wav"}});
    REQUIRE(result);
    REQUIRE(result->status == 200);
    CHECK(result->get_header_value("Content-Type") == "audio/wav");
    CHECK(result->get_header_value("X-UTTS-Model") == "alpha");
    CHECK(result->get_header_value("X-UTTS-Voice") == "ann");
    CHECK(std::stoull(result->get_header_value("X-UTTS-Request-Id")) > 0);
    CHECK(result->get_header_value("X-UTTS-Sample-Rate") == "16000");
    CHECK(result->get_header_value("X-UTTS-Format") == "wav");
    CHECK_FALSE(result->has_header("X-UTTS-Format-Fallback"));

    const std::string & wav = result->body;
    const std::vector<int16_t> expected = drain(*t.f.say(kThreeSentences)).pcm;
    REQUIRE(wav.size() == 44 + expected.size() * 2);
    CHECK(wav.compare(0, 4, "RIFF") == 0);
    CHECK(wav.compare(8, 8, "WAVEfmt ") == 0);
    CHECK(wav.compare(36, 4, "data") == 0);
    CHECK(u32_at(wav, 4) == wav.size() - 8);
    CHECK(u16_at(wav, 20) == 1);  // PCM
    CHECK(u16_at(wav, 22) == 1);  // mono
    CHECK(u32_at(wav, 24) == 16000);
    CHECK(u16_at(wav, 34) == 16);
    CHECK(u32_at(wav, 40) == expected.size() * 2);
    CHECK(samples_of(wav, 44) == expected);
}

TEST_CASE("rest: the voice may be given as an object and extension fields are honoured") {
    RestFixture t;
    Http http(t);
    const auto result = http.speech({{"input", "Hola."}, {"voice", {{"id", "eva"}}}, {"seed", 7}, {"options", {{"steps", 4}}}});
    REQUIRE(result);
    REQUIRE(result->status == 200);
    CHECK(result->get_header_value("X-UTTS-Voice") == "eva");
    const auto calls = t.f.state->snapshot_calls();
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].language == "es");
    CHECK(calls[0].seed == 7);
    CHECK(calls[0].options.at("steps") == "4");

    // A language alone picks that language's first voice.
    const auto spanish = http.speech({{"input", "Hola."}, {"language", "es"}});
    REQUIRE(spanish);
    CHECK(spanish->get_header_value("X-UTTS-Voice") == "eva");
}

TEST_CASE("rest: formats without an encoder fall back to WAV and say so") {
    RestFixture t;
    Http http(t);
    for (const char * format : {"opus", "aac", "flac"}) {
        CAPTURE(format);
        const auto result = http.speech({{"input", "Hello there."}, {"response_format", format}});
        REQUIRE(result);
        CHECK(result->status == 200);
        CHECK(result->get_header_value("Content-Type") == "audio/wav");
        CHECK(result->get_header_value("X-UTTS-Format-Fallback") == "wav");
        CHECK(result->body.compare(0, 4, "RIFF") == 0);
    }
    for (const char * format : {"wav", "mp3", "pcm"}) {
        CAPTURE(format);
        const auto real = http.speech({{"input", "Hello there."}, {"response_format", format}});
        REQUIRE(real);
        CHECK(real->status == 200);
        CHECK(real->get_header_value("X-UTTS-Format") == format);
        CHECK_FALSE(real->has_header("X-UTTS-Format-Fallback"));
    }

    const auto unknown = http.speech({{"input", "Hello there."}, {"response_format", "ogg"}});
    REQUIRE(unknown);
    CHECK(unknown->status == 400);
    CHECK(error_of(unknown).value("param", "") == "response_format");
}

TEST_CASE("rest: pcm is streamed as raw samples") {
    RestFixture t;
    Http http(t);
    const auto result = http.speech({{"input", kThreeSentences}, {"response_format", "pcm"}});
    REQUIRE(result);
    REQUIRE(result->status == 200);
    CHECK(result->get_header_value("Content-Type") == "audio/pcm;rate=16000;channels=1");
    CHECK(result->get_header_value("Transfer-Encoding") == "chunked");
    CHECK(result->get_header_value("X-UTTS-Format") == "pcm");
    CHECK(samples_of(result->body) == drain(*t.f.say(kThreeSentences)).pcm);
}

TEST_CASE("rest: a streamed WAV has a header of unknown length followed by the samples") {
    RestFixture t;
    Http http(t);
    const auto result = http.speech({{"input", kThreeSentences}, {"stream", true}, {"response_format", "wav"}});
    REQUIRE(result);
    REQUIRE(result->status == 200);
    CHECK(result->get_header_value("Content-Type") == "audio/wav");
    CHECK(result->get_header_value("Transfer-Encoding") == "chunked");
    const std::string & wav = result->body;
    REQUIRE(wav.size() > 44);
    CHECK(wav.compare(0, 4, "RIFF") == 0);
    CHECK(u32_at(wav, 24) == 16000);
    CHECK(u32_at(wav, 40) == 0xFFFFFFFFu);
    CHECK(samples_of(wav, 44) == drain(*t.f.say(kThreeSentences)).pcm);
}

TEST_CASE("rest: server-sent events carry the audio in base64 and end with the usage") {
    RestFixture t;
    Http http(t);
    const auto result = http.speech({{"input", kThreeSentences}, {"response_format", "pcm"}, {"stream_format", "sse"}});
    REQUIRE(result);
    REQUIRE(result->status == 200);
    CHECK(result->get_header_value("Content-Type") == "text/event-stream");

    const std::vector<std::string> events = sse_events(result->body);
    REQUIRE(events.size() == 5);  // three deltas, done, [DONE]
    std::string pcm;
    for (size_t i = 0; i < 3; ++i) {
        const json event = json::parse(events[i]);
        CHECK(event.value("type", "") == "speech.audio.delta");
        pcm += base64_decode(event.value("audio", ""));
    }
    const std::vector<int16_t> expected = drain(*t.f.say(kThreeSentences)).pcm;
    CHECK(samples_of(pcm) == expected);
    const json done = json::parse(events[3]);
    CHECK(done.value("type", "") == "speech.audio.done");
    CHECK(done["usage"].value("audio_frames", uint64_t{0}) == expected.size());
    CHECK(done["usage"].value("segments", 0) == 3);
    CHECK(events[4] == "[DONE]");
}

TEST_CASE("rest: invalid speech requests are refused with OpenAI's error envelope") {
    RestFixture t;
    Http http(t);

    struct Case {
        json body;
        int status;
        const char * code;
        const char * param;  // nullptr: must be null
    };
    const std::vector<Case> cases = {
        {{{"voice", "ann"}}, 400, "invalid_argument", "input"},
        {{{"input", 42}}, 400, "invalid_argument", "input"},
        {{{"input", "   \n"}}, 400, "invalid_argument", "input"},
        {json::array({1, 2}), 400, "invalid_argument", nullptr},
        {{{"input", "Hi."}, {"voice", 3}}, 400, "invalid_argument", "voice"},
        {{{"input", "Hi."}, {"speed", 9}}, 400, "invalid_argument", "speed"},
        {{{"input", "Hi."}, {"speed", 0.1}}, 400, "invalid_argument", "speed"},
        {{{"input", "Hi."}, {"speed", "fast"}}, 400, "invalid_argument", "speed"},
        {{{"input", "Hi."}, {"stream", "yes"}}, 400, "invalid_argument", "stream"},
        {{{"input", "Hi."}, {"stream_format", "xml"}}, 400, "invalid_argument", "stream_format"},
        {{{"input", "Hi."}, {"response_format", 5}}, 400, "invalid_argument", "response_format"},
        {{{"input", "Hi."}, {"priority", "urgent"}}, 400, "invalid_argument", nullptr},
        {{{"input", "Hi."}, {"voice", "nobody"}}, 404, "not_found", nullptr},
        {{{"input", "Hi."}, {"model", "nope"}}, 404, "not_found", nullptr},
        {{{"input", "Hi."}, {"model", "ghost"}}, 404, "model_not_installed", nullptr},
        {{{"input", "Hi."}, {"model", "ghost"}, {"stream", true}}, 404, "model_not_installed", nullptr},
    };
    for (const Case & c : cases) {
        CAPTURE(c.body.dump());
        const auto result = http.speech(c.body);
        REQUIRE(result);
        CHECK(result->status == c.status);
        CHECK(result->get_header_value("Content-Type") == "application/json");
        const json error = error_of(result);
        CHECK(error.value("code", "") == c.code);
        CHECK(error.value("type", "") == (c.status == 404 ? "not_found_error" : "invalid_request_error"));
        CHECK_FALSE(error.value("message", "").empty());
        if (c.param) CHECK(error.value("param", "") == c.param);
        else CHECK(error["param"].is_null());
    }

    const auto garbage = http.client.Post(kSpeech, "{not json", kJson);
    REQUIRE(garbage);
    CHECK(garbage->status == 400);
    CHECK(error_of(garbage).value("code", "") == "invalid_argument");

    CHECK(t.f.state->call_count() == 0);  // none of them reached the engine
}

TEST_CASE("rest: an engine failure is a 500, also when streaming was requested") {
    RestFixture t;
    {
        std::lock_guard lock(t.f.state->mutex);
        t.f.state->fail_on_text = "boom";
    }
    Http http(t);
    for (const bool stream : {false, true}) {
        CAPTURE(stream);
        const auto result = http.speech({{"input", "This goes boom."}, {"stream", stream}});
        REQUIRE(result);
        CHECK(result->status == 500);
        CHECK(error_of(result).value("code", "") == "engine_error");
        CHECK(error_of(result).value("type", "") == "server_error");
    }
    // The service keeps working.
    const auto fine = http.speech({{"input", "All good."}});
    REQUIRE(fine);
    CHECK(fine->status == 200);
}

TEST_CASE("rest: a failure after audio was sent ends the event stream with an error event") {
    RestFixture t;
    {
        std::lock_guard lock(t.f.state->mutex);
        t.f.state->fail_on_text = "boom";
    }
    Http http(t);
    std::string received;
    const json body = {{"input", "The first sentence is here. The second one goes boom. The third sentence is here."},
                       {"response_format", "pcm"},
                       {"stream_format", "sse"}};
    http.client.Post(kSpeech, httplib::Headers{}, body.dump(), kJson, [&](const char * data, size_t size) {
        received.append(data, size);
        return true;
    });
    const std::vector<std::string> events = sse_events(received);
    REQUIRE(events.size() >= 2);
    CHECK(json::parse(events.front()).value("type", "") == "speech.audio.delta");
    const json last = json::parse(events.back(), nullptr, false);
    CHECK(last.value("type", "") == "error");
    CHECK(last["error"].value("code", "") == "engine_error");
    CHECK(received.find("speech.audio.done") == std::string::npos);
    CHECK(received.find("[DONE]") == std::string::npos);
}

TEST_CASE("rest: unknown endpoints and oversized bodies get JSON errors") {
    rest::ServerOptions options;
    options.max_body_bytes = 2048;
    RestFixture t(options);
    Http http(t);

    auto result = http.get("/nope");
    REQUIRE(result);
    CHECK(result->status == 404);
    CHECK(error_of(result).value("code", "") == "not_found");

    result = http.get(kSpeech);  // wrong method
    REQUIRE(result);
    CHECK(result->status == 404);

    result = http.speech({{"input", std::string(8192, 'a')}});
    REQUIRE(result);
    CHECK(result->status == 413);
    CHECK(t.f.state->call_count() == 0);

    result = http.get("/api/openapi.yaml");
    REQUIRE(result);
    CHECK(result->status == 404);  // no document configured in this fixture
}

TEST_CASE("rest: the OpenAPI document is served when installed") {
    const std::filesystem::path file = std::filesystem::temp_directory_path() / ("utts-openapi-" + platform::random_hex(6) + ".yaml");
    std::ofstream(file, std::ios::binary) << "openapi: 3.1.0\n";
    {
        rest::ServerOptions options;
        options.openapi_path = file;
        RestFixture t(options);
        Http http(t);
        const auto result = http.get("/api/openapi.yaml");
        REQUIRE(result);
        CHECK(result->status == 200);
        CHECK(result->body == "openapi: 3.1.0\n");
    }
    std::error_code ec;
    std::filesystem::remove(file, ec);
}

TEST_CASE("rest: requests a web page could forge are refused before they reach the service") {
    RestFixture t;
    Http http(t);
    const json body = {{"input", "Hello there."}};
    const std::string port = std::to_string(t.port());

    SUBCASE("DNS rebinding: a foreign Host header") {
        for (const std::string & host : {std::string("evil.example"), "evil.example:" + port, "127.0.0.1.evil.example:" + port,
                                         std::string("127.0.0.1"), std::string("127.0.0.1:1")}) {
            CAPTURE(host);
            auto result = http.speech(body, {{"Host", host}});
            REQUIRE(result);
            CHECK(result->status == 403);
            result = http.get("/api/status", {{"Host", host}});
            REQUIRE(result);
            CHECK(result->status == 403);
        }
        const auto local = http.get("/api/status", {{"Host", "localhost:" + port}});
        REQUIRE(local);
        CHECK(local->status == 200);
    }
    SUBCASE("a cross-origin fetch") {
        const auto result = http.speech(body, {{"Origin", "https://evil.example"}});
        REQUIRE(result);
        CHECK(result->status == 403);
        CHECK(result->get_header_value("Access-Control-Allow-Origin").empty());
        CHECK(error_of(result).value("type", "") == "authentication_error");

        const auto self = http.get("/api/status", {{"Origin", "http://127.0.0.1:" + port}});
        REQUIRE(self);
        CHECK(self->status == 403);
    }
    SUBCASE("a preflight from an origin that was not allowed") {
        const auto result = http.client.Options(
            kSpeech, {{"Origin", "https://evil.example"}, {"Access-Control-Request-Method", "POST"}, {"Access-Control-Request-Headers", "content-type"}});
        REQUIRE(result);
        CHECK(result->status == 403);
        CHECK(result->get_header_value("Access-Control-Allow-Origin").empty());
        CHECK(result->get_header_value("Access-Control-Allow-Methods").empty());
    }
    SUBCASE("an <audio>, <img> or link pointing at the API") {
        for (const char * site : {"cross-site", "same-site"}) {
            CAPTURE(site);
            const auto result = http.get("/api/status", {{"Sec-Fetch-Site", site}});
            REQUIRE(result);
            CHECK(result->status == 403);
        }
        const auto typed = http.get("/api/status", {{"Sec-Fetch-Site", "none"}});
        REQUIRE(typed);
        CHECK(typed->status == 200);
    }
    SUBCASE("a form post or a no-cors fetch") {
        for (const char * type : {"text/plain", "application/x-www-form-urlencoded", "multipart/form-data; boundary=x"}) {
            CAPTURE(type);
            const auto result = http.client.Post(kSpeech, body.dump(), type);
            REQUIRE(result);
            CHECK(result->status == 415);
        }
    }
    CHECK(t.f.state->call_count() == 0);
    CHECK(t.api.metrics()["requests"].value("total", 1) == 0);
}

TEST_CASE("rest: an origin allowed in the configuration can call the API from a browser") {
    rest::ServerOptions options;
    options.allowed_origins = {"http://localhost:3000"};
    RestFixture t(options);
    Http http(t);
    const httplib::Headers origin = {{"Origin", "http://localhost:3000"}, {"Sec-Fetch-Site", "cross-site"}};

    httplib::Headers preflight = origin;
    preflight.emplace("Access-Control-Request-Method", "POST");
    preflight.emplace("Access-Control-Request-Headers", "content-type");
    const auto options_result = http.client.Options(kSpeech, preflight);
    REQUIRE(options_result);
    CHECK(options_result->status == 204);
    CHECK(options_result->get_header_value("Access-Control-Allow-Origin") == "http://localhost:3000");
    CHECK(options_result->get_header_value("Access-Control-Allow-Methods").find("POST") != std::string::npos);
    CHECK(options_result->get_header_value("Access-Control-Allow-Headers").find("Content-Type") != std::string::npos);
    CHECK(options_result->get_header_value("Vary") == "Origin");

    const auto result = http.speech({{"input", "Hello there."}}, origin);
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK(result->get_header_value("Access-Control-Allow-Origin") == "http://localhost:3000");
    CHECK(result->get_header_value("Access-Control-Expose-Headers").find("X-UTTS-Voice") != std::string::npos);

    // Being allowed does not replace the token for management calls.
    const auto unload = http.post("/api/models/unload", json::object(), origin);
    REQUIRE(unload);
    CHECK(unload->status == 401);

    const auto other = http.speech({{"input", "Hello there."}}, {{"Origin", "http://localhost:3001"}});
    REQUIRE(other);
    CHECK(other->status == 403);
}

TEST_CASE("rest: management calls need the API token") {
    RestFixture t;
    Http http(t);

    for (const char * path : {"/api/models/load", "/v1/models/load"}) {
        CAPTURE(path);
        auto result = http.post(path, {{"model", "beta"}});
        REQUIRE(result);
        CHECK(result->status == 401);
        CHECK(result->get_header_value("WWW-Authenticate") == "Bearer");
        CHECK(error_of(result).value("code", "") == "unauthorized");
        result = http.post(path, {{"model", "beta"}}, bearer("0000000000000000000000000000000000000000000000000000000000000000"));
        REQUIRE(result);
        CHECK(result->status == 401);
    }
    CHECK(t.f.state->load_count() == 0);

    auto result = http.post("/api/models/load", {{"model", "beta"}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK(json::parse(result->body).value("loaded", "") == "beta");
    CHECK(t.f.state->load_count() == 1);

    result = http.post("/api/models/load", {{"model", "ghost"}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 404);
    CHECK(error_of(result).value("code", "") == "model_not_installed");

    result = http.post("/api/models/unload", {{"model", "beta"}});
    REQUIRE(result);
    CHECK(result->status == 401);
    result = http.post("/v1/models/unload", {{"model", "beta"}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK(json::parse(result->body).value("unloaded", 0) == 1);

    result = http.post("/api/cancel", json::object(), bearer());
    REQUIRE(result);
    CHECK(json::parse(result->body).value("cancelled", 1) == 0);
    result = http.post("/api/cancel", json::object());
    REQUIRE(result);
    CHECK(result->status == 401);

    result = http.client.Post("/api/models/refresh", bearer());
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK(json::parse(result->body).value("installed", 0) == 2);

    result = http.client.Post("/api/shutdown");
    REQUIRE(result);
    CHECK(result->status == 401);
    CHECK(t.shutdown_requests.load() == 0);
    result = http.client.Post("/api/shutdown", bearer());
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK(t.shutdown_requests.load() == 1);

    // Speaking and reading need no token.
    result = http.speech({{"input", "Hello there."}});
    REQUIRE(result);
    CHECK(result->status == 200);
}

TEST_CASE("rest: preparing a model needs the token; the recordings are read by anybody local") {
    VoiceFolder voices;
    ServiceConfig config;
    config.voices_dir = voices.path;
    RestFixture t({}, config);
    Http http(t);

    auto result = http.get("/api/recordings");
    REQUIRE(result);
    CHECK(result->status == 200);
    json body = json::parse(result->body);
    REQUIRE(body["recordings"].size() == 1);
    CHECK(body["recordings"][0].value("id", "") == "maria");
    CHECK(body["recordings"][0].value("has_text", false));
    CHECK(body.value("folder", "") == platform::utf8_from_path(voices.path));

    result = http.post("/api/models/prepare", {{"model", "alpha"}});
    REQUIRE(result);
    CHECK(result->status == 401);
    result = http.post("/api/models/prepare", {{"model", "alpha"}}, bearer("0000000000000000000000000000000000000000000000000000000000000000"));
    REQUIRE(result);
    CHECK(result->status == 401);
    CHECK(t.f.state->load_count() == 0);

    result = http.post("/api/models/prepare", {{"model", "alpha"}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK(json::parse(result->body).value("model", "") == "alpha");
    json found;
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    do {
        result = http.get("/api/models");
        REQUIRE(result);
        found = json::parse(result->body)["models"][0]["preparation"];
        if (found.value("state", "") == "ready") break;
        std::this_thread::sleep_for(10ms);
    } while (std::chrono::steady_clock::now() < deadline);
    CHECK(found.value("state", "") == "ready");
    CHECK(found.value("backend", "") == "cpu");

    result = http.post("/api/models/prepare", {{"model", "ghost"}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 404);
    CHECK(error_of(result).value("code", "") == "model_not_installed");
}

TEST_CASE("rest: downloading and removing models need the token; watching a download does not") {
    RestFixture t;
    Http http(t);

    // Without the token nothing is fetched and nothing is deleted.
    for (const char * path : {"/api/models/download", "/api/models/remove", "/api/downloads/cancel"}) {
        CAPTURE(path);
        const auto refused = http.post(path, {{"model", "ghost"}});
        REQUIRE(refused);
        CHECK(refused->status == 401);
    }
    CHECK(t.f.downloads->seen().empty());
    auto result = http.post("/api/models/remove", {{"model", "alpha"}});
    REQUIRE(result);
    CHECK(result->status == 401);
    CHECK(std::filesystem::exists(t.f.root / "alpha.bin"));

    result = http.post("/api/models/download", {{"model", "ghost"}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK(json::parse(result->body).value("model", "") == "ghost");

    json downloads;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        result = http.get("/api/downloads");
        REQUIRE(result);
        REQUIRE(result->status == 200);
        downloads = json::parse(result->body)["downloads"];
        if (downloads.size() == 1 && downloads[0].value("state", "") == "done") break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(downloads.size() == 1);
    CHECK(downloads[0].value("state", "") == "done");
    CHECK(std::filesystem::exists(t.f.root / "ghost.bin"));

    result = http.post("/api/models/remove", json::object(), bearer());
    REQUIRE(result);
    CHECK(result->status == 400);
    result = http.post("/api/models/remove", {{"model", "ghost"}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK(json::parse(result->body).value("bytes_freed", 0) == 13);
    CHECK_FALSE(std::filesystem::exists(t.f.root / "ghost.bin"));

    result = http.post("/api/models/download", {{"model", "no-such-model"}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 404);
    result = http.post("/api/downloads/cancel", json::object(), bearer());
    REQUIRE(result);
    CHECK(json::parse(result->body).value("cancelled", 1) == 0);
}

TEST_CASE("rest: anybody local reads the settings; changing them needs the token") {
    RestFixture t;
    Http http(t);

    auto result = http.get("/api/config");
    REQUIRE(result);
    CHECK(result->status == 200);
    json settings = json::parse(result->body);
    CHECK(settings.value("default_model", "") == "alpha");
    CHECK(settings.value("backend", "") == "cpu");
    CHECK(settings.value("file", "x").empty());  // this service was started without a file

    result = http.post("/api/config", {{"default_model", "beta"}});
    REQUIRE(result);
    CHECK(result->status == 401);
    result = http.post("/api/config", {{"default_model", "beta"}},
                       bearer("0000000000000000000000000000000000000000000000000000000000000000"));
    REQUIRE(result);
    CHECK(result->status == 401);
    // A page cannot change them either, with or without the token.
    httplib::Headers from_a_page = bearer();
    from_a_page.emplace("Origin", "https://example.com");
    result = http.post("/api/config", {{"default_model", "beta"}}, from_a_page);
    REQUIRE(result);
    CHECK(result->status == 403);
    result = http.get("/api/config");
    REQUIRE(result);
    CHECK(json::parse(result->body).value("default_model", "") == "alpha");

    result = http.post("/api/config", {{"default_model", "beta"}, {"max_loaded_models", 2}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 200);
    settings = json::parse(result->body);
    CHECK(settings.value("default_model", "") == "beta");
    CHECK(settings.value("max_loaded_models", 0) == 2);

    // A request that names no model now gets the new default one.
    result = http.speech({{"input", "Hello."}, {"response_format", "wav"}});
    REQUIRE(result);
    CHECK(result->status == 200);
    result = http.get("/api/status");
    REQUIRE(result);
    const json loaded = json::parse(result->body)["loaded_models"];
    REQUIRE(loaded.size() == 1);
    CHECK(loaded[0] == "beta");

    result = http.post("/api/config", {{"rest_allow_remote", true}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 400);
    CHECK(error_of(result).value("code", "") == "invalid_argument");
    result = http.post("/api/config", {{"default_model", "no-such-model"}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 404);
    result = http.post("/api/config", {{"threads", -1}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 400);
}

TEST_CASE("rest: the models folder is read by anybody local and moved only with the token") {
    const std::filesystem::path elsewhere = std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(6));
    {
        RestFixture t;
        Http http(t);
        const std::string here = platform::utf8_from_path(t.f.root);
        const std::string there = platform::utf8_from_path(elsewhere);

        auto result = http.get("/api/config");
        REQUIRE(result);
        CHECK(json::parse(result->body).value("models_dir", "") == here);

        // Not without the token, and not from a page even with it.
        result = http.post("/api/config", {{"models_dir", there}});
        REQUIRE(result);
        CHECK(result->status == 401);
        httplib::Headers from_a_page = bearer();
        from_a_page.emplace("Origin", "https://example.com");
        result = http.post("/api/config", {{"models_dir", there}}, from_a_page);
        REQUIRE(result);
        CHECK(result->status == 403);
        CHECK_FALSE(std::filesystem::exists(elsewhere));
        CHECK(std::filesystem::exists(t.f.root / "alpha.bin"));

        result = http.post("/api/config", {{"models_dir", "models"}}, bearer());
        REQUIRE(result);
        CHECK(result->status == 400);
        CHECK(error_of(result).value("code", "") == "invalid_argument");

        result = http.post("/api/config", {{"models_dir", there}}, bearer());
        REQUIRE(result);
        CHECK(result->status == 200);
        const json settings = json::parse(result->body);
        CHECK(settings.value("models_dir", "") == there);
        CHECK(settings["models_moved"]["moved"] == json::array({"alpha", "beta"}));
        CHECK(std::filesystem::exists(elsewhere / "alpha.bin"));

        // What is read next comes from there.
        result = http.speech({{"input", "Hello."}, {"response_format", "wav"}});
        REQUIRE(result);
        CHECK(result->status == 200);
    }
    std::error_code ec;
    std::filesystem::remove_all(elsewhere, ec);
}

TEST_CASE("rest: require_token extends the token to every call") {
    rest::ServerOptions options;
    options.require_token = true;
    RestFixture t(options);
    Http http(t);

    for (const char * path : {"/health", "/v1/models", "/api/status"}) {
        CAPTURE(path);
        auto result = http.get(path);
        REQUIRE(result);
        CHECK(result->status == 401);
        result = http.get(path, bearer());
        REQUIRE(result);
        CHECK(result->status == 200);
    }
    auto result = http.speech({{"input", "Hello there."}});
    REQUIRE(result);
    CHECK(result->status == 401);
    CHECK(t.f.state->call_count() == 0);
    result = http.speech({{"input", "Hello there."}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 200);
}

TEST_CASE("rest: the service refuses to listen beyond loopback unless told to") {
    Fixture f;
    api::Api api(*f.service);
    for (const char * host : {"0.0.0.0", "192.168.1.20", "::", "example.com"}) {
        CAPTURE(host);
        rest::ServerOptions options;
        options.host = host;
        options.port = 0;
        options.token = RestFixture::kToken;
        rest::Server server(api, options);
        CHECK(start_error(server) == ErrorCode::Unauthorized);
    }
    // Even when allowed, never without a token.
    rest::ServerOptions options;
    options.host = "0.0.0.0";
    options.port = 0;
    options.allow_remote = true;
    rest::Server server(api, options);
    CHECK(start_error(server) == ErrorCode::Unauthorized);
}

TEST_CASE("rest: the port is owned exclusively") {
    RestFixture t;
    rest::ServerOptions options;
    options.port = t.port();
    options.token = RestFixture::kToken;
    rest::Server second(t.api, options);
    CHECK(start_error(second) == ErrorCode::Busy);
    // The first server still answers.
    Http http(t);
    const auto result = http.get("/health");
    REQUIRE(result);
    CHECK(result->status == 200);
}

TEST_CASE("rest: the server listens on the loopback interface only") {
    RestFixture t;
    CHECK(t.server->host() == "127.0.0.1");
    CHECK(t.port() > 0);
}

TEST_CASE("rest: concurrent requests share one loaded model") {
    RestFixture t;
    const size_t expected = 44 + drain(*t.f.say(kThreeSentences)).pcm.size() * 2;
    std::vector<std::future<size_t>> results;
    for (int i = 0; i < 4; ++i) {
        results.push_back(std::async(std::launch::async, [&t] {
            Http http(t);
            const auto result = http.speech({{"input", kThreeSentences}, {"response_format", "wav"}});
            return result && result->status == 200 ? result->body.size() : size_t{0};
        }));
    }
    for (auto & result : results) CHECK(result.get() == expected);
    CHECK(t.f.state->load_count() == 1);
    std::lock_guard lock(t.f.state->mutex);
    CHECK(t.f.state->max_in_synthesis == 1);
}

TEST_CASE("rest: a client that hangs up cancels its synthesis") {
    for (const bool streaming : {false, true}) {
        CAPTURE(streaming);
        RestFixture t;
        t.f.state->close_gate();
        {
            httplib::Client client("127.0.0.1", t.port());
            client.set_read_timeout(300ms);
            const auto result = client.Post(kSpeech, json{{"input", kThreeSentences}, {"stream", streaming}}.dump(), kJson);
            CHECK_FALSE(result);  // gave up waiting
        }
        REQUIRE(t.f.state->wait_until_blocked());
        // The engine is still inside the first segment, yet the request is already written off.
        CHECK(eventually([&] { return t.api.metrics()["requests"].value("cancelled", 0) == 1; }));
        t.f.state->open_gate();
        CHECK(eventually([&] { return t.api.metrics()["requests"].value("active", 1) == 0; }));
        CHECK(t.f.state->call_count() == 1);  // the remaining segments were never synthesized
    }
}

TEST_CASE("rest: the cancel endpoint stops a running request") {
    RestFixture t;
    t.f.state->close_gate();
    auto speaking = std::async(std::launch::async, [&t] {
        Http http(t);
        const auto result = http.speech({{"input", kThreeSentences}});
        return result ? result->status : 0;
    });
    REQUIRE(t.f.state->wait_until_blocked());
    Http http(t);
    const auto result = http.post("/api/cancel", {{"client", "rest"}}, bearer());
    REQUIRE(result);
    CHECK(json::parse(result->body).value("cancelled", 0) == 1);
    REQUIRE(speaking.wait_for(5s) == std::future_status::ready);
    CHECK(speaking.get() == 499);
    t.f.state->open_gate();
}

TEST_CASE("rest: a streaming request can be cancelled by the id in its response headers") {
    RestFixture t;
    t.f.state->synth_delay = 50ms;
    std::string text;
    for (int i = 0; i < 60; ++i) text += "This sentence keeps the stream going. ";

    std::promise<std::string> id_promise;
    auto id_future = id_promise.get_future();
    size_t received = 0;
    auto streaming = std::async(std::launch::async, [&] {
        httplib::Client client("127.0.0.1", t.port());
        client.set_read_timeout(15s);
        httplib::Request request;
        request.method = "POST";
        request.path = kSpeech;
        request.set_header("Content-Type", kJson);
        request.body = json{{"input", text}, {"response_format", "pcm"}}.dump();
        request.response_handler = [&](const httplib::Response & response) {
            id_promise.set_value(response.get_header_value("X-UTTS-Request-Id"));
            return true;
        };
        request.content_receiver = [&](const char *, size_t size, uint64_t, uint64_t) {
            received += size;
            return true;
        };
        httplib::Response response;
        httplib::Error error = httplib::Error::Success;
        client.send(request, response, error);
        return response.status;
    });

    REQUIRE(id_future.wait_for(5s) == std::future_status::ready);
    const uint64_t id = std::stoull(id_future.get());
    Http http(t);
    const auto other = http.post("/api/cancel", {{"id", id + 1000}}, bearer());
    REQUIRE(other);
    CHECK(json::parse(other->body).value("cancelled", 1) == 0);
    const auto result = http.post("/api/cancel", {{"id", id}}, bearer());
    REQUIRE(result);
    CHECK(json::parse(result->body).value("cancelled", 0) == 1);

    REQUIRE(streaming.wait_for(5s) == std::future_status::ready);
    CHECK(streaming.get() == 200);  // the status was sent with the first audio; the stream just ends
    CHECK(received > 0);
    CHECK(t.api.metrics()["requests"].value("cancelled", 0) == 1);
    CHECK(t.f.state->call_count() < 20);  // far fewer than the segments the text was planned into
}

TEST_CASE("rest: anybody local reads what a check of the computer found; starting and stopping one need the token") {
    RestFixture t({}, laptop_config(), laptop_devices());
    Http http(t);

    auto result = http.get("/api/check");
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK(json::parse(result->body).value("state", "") == "none");
    result = http.get("/api/devices");
    REQUIRE(result);
    CHECK(json::parse(result->body)["target"] == json{{"backend", "vulkan"}, {"device", 1}});

    // A check keeps the computer busy for a while: not for a page or a program without the token.
    for (const char * path : {"/api/check", "/api/check/cancel"}) {
        CAPTURE(path);
        result = http.post(path, json::object());
        REQUIRE(result);
        CHECK(result->status == 401);
        result = http.post(path, json::object(), {{"Authorization", std::string("Bearer ") + RestFixture::kToken}, {"Origin", "https://example.com"}});
        REQUIRE(result);
        CHECK(result->status == 403);
    }
    result = http.get("/api/check");
    REQUIRE(result);
    CHECK(json::parse(result->body).value("state", "") == "none");

    result = http.post("/api/check", {{"model", "ghost"}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 404);
    CHECK(error_of(result).value("code", "") == "model_not_installed");
    result = http.post("/api/check", {{"model", "beta"}}, bearer());
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK(json::parse(result->body).value("state", "") == "running");
    CHECK(json::parse(result->body).value("model", "") == "beta");
    REQUIRE(eventually([&] {
        const auto status = http.get("/api/check");
        return status && json::parse(status->body).value("state", "") != "running";
    }));
    result = http.get("/api/check");
    REQUIRE(result);
    const json found = json::parse(result->body);
    CHECK(found.value("state", "") == "done");
    CHECK(found["results"].size() == 4);
    // The threads are left to the service where the eight that were measured are what it would
    // take by itself, which depends on the machine the tests run on.
    const int threads_to_set = ServiceConfig().effective_threads() == 8 ? 0 : 8;
    CHECK(found["recommended"] == json{{"backend", "vulkan"}, {"device", 1}, {"threads", threads_to_set}});
    CHECK(found.value("report", "").find("NVIDIA GeForce RTX 3050 Laptop GPU") != std::string::npos);

    // Nothing runs any more: stopping it stops nothing, and says so.
    result = http.post("/api/check/cancel", json::object(), bearer());
    REQUIRE(result);
    CHECK(result->status == 200);
    CHECK_FALSE(json::parse(result->body).value("cancelled", true));
    CHECK(json::parse(result->body).value("state", "") == "done");
}
