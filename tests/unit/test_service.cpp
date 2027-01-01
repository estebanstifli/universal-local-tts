#include <doctest/doctest.h>

#include <future>

#include "service_fixture.h"

using namespace utts;
using namespace utts::test;
using namespace std::chrono_literals;

TEST_CASE("a job streams Start, segments with audio, then End") {
    Fixture f;
    auto job = f.say(kThreeSentences);
    const Drained out = drain(*job);

    REQUIRE(out.finished);
    CHECK(out.error == ErrorCode::Ok);
    REQUIRE(out.kinds.size() == 8);
    CHECK(out.kinds.front() == Kind::Start);
    CHECK(out.kinds.back() == Kind::End);
    for (size_t i = 1; i + 1 < out.kinds.size(); i += 2) {
        CHECK(out.kinds[i] == Kind::Segment);
        CHECK(out.kinds[i + 1] == Kind::Audio);
    }
    CHECK(out.format.sample_rate == 16000);
    CHECK(out.format.channels == 1);

    REQUIRE(out.segments.size() == 3);
    uint64_t frames = 0;
    for (size_t i = 0; i < out.segments.size(); ++i) {
        const SegmentInfo & segment = out.segments[i];
        CHECK(segment.index == i);
        CHECK(segment.count == 3);
        CHECK(segment.audio_offset_frames == frames);
        CHECK(segment.audio_frames == segment.text.size() * test::FakeEngineState::kFramesPerByte);
        // Offsets point back into the text that was segmented.
        const std::string span = job->text().substr(segment.text_offset, segment.text_length);
        CHECK(span.find(segment.text) != std::string::npos);
        frames += segment.audio_frames;
    }
    CHECK(out.pcm.size() == frames);
    CHECK(out.stats.audio_frames == frames);
    CHECK(out.stats.segments == 3);
    CHECK(out.stats.model == "alpha");
    CHECK(out.stats.voice == "ann");
    CHECK(out.stats.backend == "cpu");
    CHECK_FALSE(out.stats.cancelled);
    CHECK(out.stats.audio_ms == doctest::Approx(frames * 1000.0 / 16000.0));

    // After End the stream is closed.
    SynthesisJob::Item item;
    CHECK_FALSE(job->next(item, 10ms));
}

TEST_CASE("the engine receives the voice, its language and the catalog request options") {
    Fixture f;
    SynthesisRequest request;
    request.text = "Hola.";
    request.voice = "eva";
    request.seed = 7;
    request.options["extra"] = "1";
    drain(*f.service->submit(request));

    const auto calls = f.state->snapshot_calls();
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].text == "Hola.");
    CHECK(calls[0].voice == "eva");
    CHECK(calls[0].language == "es");
    CHECK(calls[0].seed == 7);
    CHECK(calls[0].options.at("quality") == "fast");
    CHECK(calls[0].options.at("extra") == "1");
}

TEST_CASE("a language without a voice selects that language's first voice") {
    Fixture f;
    SynthesisRequest request;
    request.text = "Hola.";
    request.language = "es";
    auto job = f.service->submit(request);
    CHECK(job->voice().id == "eva");
    drain(*job);
    CHECK(f.state->snapshot_calls().at(0).language == "es");
}

TEST_CASE("when the default model is not installed, a request that names none gets one that is") {
    ServiceConfig config;
    config.default_model = "ghost";  // in the catalog, not on the disk
    Fixture f(config);
    SynthesisRequest request;
    request.text = "Hi.";
    auto job = f.service->submit(request);
    CHECK(job->model_id() == "alpha");
    CHECK(job->voice().id == "ann");
    drain(*job);

    request.model = "tts-1";  // an alias of "the default model" is no more explicit than no model
    CHECK(f.service->submit(request)->model_id() == "alpha");

    // Asked for by name, a model that is not installed is still an error.
    request.model = "ghost";
    try {
        f.service->submit(request);
        FAIL("a model that is not installed was accepted");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::ModelNotInstalled);
    }
}

TEST_CASE("settings change while the service runs: the default model, the limits and the threads") {
    Fixture f;
    drain(*f.say("One."));
    REQUIRE(f.service->loaded_models().size() == 1);
    CHECK(f.service->loaded_models().front().id == "alpha");

    // A new default model is what the next request without a model gets.
    SettingsChange change;
    change.default_model = "beta";
    change.idle_unload_seconds = 45;
    change.min_free_memory_mb = 0;
    ServiceConfig now = f.service->change_settings(change);
    CHECK(now.default_model == "beta");
    CHECK(now.idle_unload_seconds == 45);
    CHECK(f.service->catalog().default_model() == "beta");
    CHECK(f.service->loaded_models().size() == 1);  // nothing had to be unloaded for that
    auto job = f.say("Two.");
    CHECK(job->model_id() == "beta");
    drain(*job);

    // Another number of threads only takes effect in a session made anew: the model is unloaded
    // and loads again when it is next used.
    change = {};
    change.threads = 3;
    now = f.service->change_settings(change);
    CHECK(now.threads == 3);
    CHECK(f.service->loaded_models().empty());
    drain(*f.say("Three."));
    REQUIRE(f.service->loaded_models().size() == 1);
    CHECK(f.service->loaded_models().front().threads == 3);

    // Two models may stay loaded, then one again: the one used longest ago goes.
    change = {};
    change.max_loaded_models = 2;
    f.service->change_settings(change);
    drain(*f.say("Four.", "alpha"));
    CHECK(f.service->loaded_models().size() == 2);
    change.max_loaded_models = 1;
    f.service->change_settings(change);
    REQUIRE(f.service->loaded_models().size() == 1);
    CHECK(f.service->loaded_models().front().id == "alpha");
}

TEST_CASE("a setting that is out of range, or a model nobody knows, changes nothing") {
    Fixture f;
    const ServiceConfig before = f.service->config();
    const auto refused = [&](const SettingsChange & change, ErrorCode expected) {
        try {
            f.service->change_settings(change);
            FAIL("a bad setting was accepted");
        } catch (const Error & e) {
            CHECK(e.code() == expected);
        }
    };
    SettingsChange change;
    change.idle_unload_seconds = 30;  // fine on its own
    change.threads = -1;
    refused(change, ErrorCode::InvalidArgument);
    change = {};
    change.backend = "quantum";
    refused(change, ErrorCode::InvalidArgument);
    change = {};
    change.default_model = "nobody";
    refused(change, ErrorCode::NotFound);
    change = {};
    change.max_loaded_models = 17;
    refused(change, ErrorCode::InvalidArgument);

    const ServiceConfig after = f.service->config();
    CHECK(after.idle_unload_seconds == before.idle_unload_seconds);
    CHECK(after.threads == before.threads);
    CHECK(after.backend == before.backend);
    CHECK(f.service->catalog().default_model() == "alpha");
}

TEST_CASE("changed settings are written into the configuration file, next to what was already there") {
    const auto path = std::filesystem::temp_directory_path() / ("utts-config-" + platform::random_hex(6) + ".json");
    {
        std::ofstream file(path, std::ios::binary);
        file << R"({"rest_port": 7799, "threads": 2, "note": "kept"})";
    }
    {
        ServiceConfig config = load_config(path);
        config.file = path;
        Fixture f(config);
        SettingsChange change;
        change.threads = 6;
        change.default_model = "beta";
        change.backend = "best";
        f.service->change_settings(change);
    }
    const ServiceConfig loaded = load_config(path);
    CHECK(loaded.threads == 6);
    CHECK(loaded.default_model == "beta");
    CHECK(loaded.backend == "best");
    CHECK(loaded.rest_port == 7799);
    std::ifstream file(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), {});
    CHECK(text.find("\"note\"") != std::string::npos);  // a key this program does not know stays
    file.close();

    // A file that is not JSON is somebody's mistake to fix, not ours to overwrite.
    {
        std::ofstream broken(path, std::ios::binary | std::ios::trunc);
        broken << "{ this is not json";
    }
    {
        ServiceConfig config;
        config.file = path;
        Fixture f(config);
        SettingsChange change;
        change.threads = 4;
        try {
            f.service->change_settings(change);
            FAIL("a broken file was overwritten");
        } catch (const Error & e) {
            CHECK(e.code() == ErrorCode::InvalidArgument);
        }
        CHECK(f.service->config().threads == 0);  // not applied either
    }
    std::ifstream again(path, std::ios::binary);
    const std::string kept((std::istreambuf_iterator<char>(again)), {});
    CHECK(kept == "{ this is not json");
    again.close();
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// One engine voice that speaks several languages is listed once for each, under ids of the
// catalog's own.
TEST_CASE("a voice listed once for each language reaches the engine under the engine's name for it") {
    Fixture f({}, R"(,
        {"id": "poly", "family": "fake_poly", "entry": "poly.bin", "sample_rate": 16000, "default_voice": "en-F1",
         "voices": [{"id": "en-F1", "engine_id": "F1", "language": "en", "engine_language": "en"},
                    {"id": "es-F1", "engine_id": "F1", "language": "es", "engine_language": "es"}],
         "voice_aliases": {"F1": "en-F1"}})",
              {"poly.bin"});
    SynthesisRequest request;
    request.text = "Hola.";
    request.voice = "es-F1";  // no model named: the voice finds its model
    auto job = f.service->submit(request);
    CHECK(job->model_id() == "poly");
    CHECK(job->voice().id == "es-F1");
    drain(*job);
    auto calls = f.state->snapshot_calls();
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].voice == "F1");
    CHECK(calls[0].language == "es");

    // The engine's own name is an alias of the first language; a language given with it wins.
    request.voice = "F1";
    request.language = "es-MX";
    job = f.service->submit(request);
    CHECK(job->voice().id == "en-F1");
    drain(*job);
    calls = f.state->snapshot_calls();
    REQUIRE(calls.size() == 2);
    CHECK(calls[1].voice == "F1");
    CHECK(calls[1].language == "es");
}

TEST_CASE("a model whose voices name no engine language is never given one") {
    Fixture f({}, R"(,
        {"id": "mono", "family": "fake_mono", "entry": "mono.bin", "sample_rate": 16000, "default_voice": "leo",
         "voices": [{"id": "leo", "language": "en-US"}]})",
              {"mono.bin"});
    SynthesisRequest request;
    request.text = "Hello.";
    request.model = "mono";
    drain(*f.service->submit(request));
    request.language = "es";  // it cannot speak Spanish, and its engine would refuse to be told to
    drain(*f.service->submit(request));
    const auto calls = f.state->snapshot_calls();
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].voice == "leo");
    CHECK(calls[0].language.empty());
    CHECK(calls[1].language.empty());
}

TEST_CASE("voice aliases, model aliases and model/voice ids resolve") {
    Fixture f;
    SynthesisRequest request;
    request.text = "Hi.";
    request.model = "tts-1";
    request.voice = "alloy";
    CHECK(f.service->submit(request)->voice().id == "ann");

    request.model.clear();
    request.voice = "beta/bob";
    CHECK(f.service->submit(request)->model_id() == "beta");

    // No model named: the voice is found in another installed model.
    request.voice = "bob";
    CHECK(f.service->submit(request)->model_id() == "beta");
}

TEST_CASE("invalid requests are rejected before anything is queued") {
    Fixture f;
    SynthesisRequest request;
    request.text = "Hi.";

    request.voice = "nobody";
    CHECK_THROWS_AS(f.service->submit(request), Error);
    request.voice.clear();

    request.model = "ghost";
    try {
        f.service->submit(request);
        FAIL("expected ModelNotInstalled");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::ModelNotInstalled);
    }
    request.model = "missing";
    try {
        f.service->submit(request);
        FAIL("expected NotFound");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::NotFound);
    }
    request.model.clear();

    request.speed = 0;
    CHECK_THROWS_AS(f.service->submit(request), Error);
    request.speed = 1;

    CHECK(f.state->call_count() == 0);
    CHECK(f.service->metrics().requests_total == 0);
}

TEST_CASE("text over the configured limit is rejected") {
    ServiceConfig config;
    config.max_text_chars = 10;
    Fixture f(config);
    try {
        f.say("This is clearly longer than ten characters.");
        FAIL("expected InvalidArgument");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::InvalidArgument);
    }
    // The limit counts characters, not bytes: ten two-byte letters fit.
    CHECK_NOTHROW(drain(*f.say("ññññññññññ")));
}

TEST_CASE("text with nothing to say completes with silence and no engine call") {
    Fixture f;
    auto job = f.say("   \n\t  ");
    const Drained out = drain(*job);
    REQUIRE(out.finished);
    CHECK(out.kinds == std::vector<Kind>{Kind::Start, Kind::End});
    CHECK(out.format.sample_rate == 16000);
    CHECK(out.pcm.empty());
    CHECK(f.state->call_count() == 0);
    CHECK(f.state->load_count() == 0);
}

TEST_CASE("models load lazily and stay resident between requests") {
    Fixture f;
    CHECK(f.state->load_count() == 0);
    CHECK(f.service->loaded_models().empty());

    const Drained first = drain(*f.say("One."));
    CHECK(f.state->load_count() == 1);
    const Drained second = drain(*f.say("Two."));
    CHECK(f.state->load_count() == 1);

    const auto loaded = f.service->loaded_models();
    REQUIRE(loaded.size() == 1);
    CHECK(loaded[0].id == "alpha");
    CHECK(loaded[0].backend == "cpu");
    CHECK(loaded[0].requests == 2);
    CHECK(second.stats.load_ms == 0);
}

TEST_CASE("concurrent clients share one model instance and inference is serialized") {
    Fixture f;
    f.state->synth_delay = 2ms;
    constexpr int kClients = 8;
    std::vector<std::future<Drained>> results;
    for (int i = 0; i < kClients; ++i) {
        results.push_back(std::async(std::launch::async, [&f] { return drain(*f.say(kThreeSentences)); }));
    }
    for (auto & result : results) {
        const Drained out = result.get();
        CHECK(out.finished);
        CHECK(out.error == ErrorCode::Ok);
        CHECK(out.segments.size() == 3);
    }
    std::lock_guard lock(f.state->mutex);
    CHECK(f.state->loads.size() == 1);
    CHECK(f.state->max_live_models == 1);
    CHECK(f.state->max_in_synthesis == 1);
    CHECK(f.state->calls.size() == kClients * 3);
}

TEST_CASE("cancelling releases the consumer immediately and stops further inference") {
    Fixture f;
    f.state->close_gate();
    auto job = f.say(kThreeSentences);
    REQUIRE(f.state->wait_until_blocked());  // segment 1 is inside the engine

    const auto before = std::chrono::steady_clock::now();
    job->cancel();
    const Drained out = drain(*job, 2s);
    const auto waited = std::chrono::steady_clock::now() - before;

    // The engine is still blocked: End arrived without waiting for it.
    REQUIRE(out.finished);
    CHECK(out.stats.cancelled);
    CHECK(out.pcm.empty());
    CHECK(waited < 1s);
    CHECK(job->cancelled());

    f.state->open_gate();
    // The in-flight segment finishes and is discarded; segments 2 and 3 never start.
    CHECK(eventually([&] { return f.service->metrics().active_jobs == 0; }));
    std::this_thread::sleep_for(50ms);
    CHECK(f.state->call_count() == 1);
    CHECK(f.service->metrics().requests_cancelled == 1);

    // The service is still usable.
    CHECK(drain(*f.say("Still alive.")).finished);
}

TEST_CASE("cancel drops audio that was synthesized but not yet consumed") {
    Fixture f;
    auto job = f.say(kThreeSentences);
    REQUIRE(eventually([&] { return f.state->call_count() == 3; }));
    REQUIRE(eventually([&] { return f.service->metrics().requests_completed == 1; }));
    job->cancel();
    const Drained out = drain(*job);
    REQUIRE(out.finished);
    CHECK(out.pcm.empty());
    CHECK(out.stats.cancelled);
}

TEST_CASE("cancel by id and cancel_all by client label") {
    Fixture f;
    f.state->close_gate();
    SynthesisRequest request;
    request.text = kThreeSentences;
    request.client = "reader";
    auto first = f.service->submit(request);
    request.client = "sapi";
    auto second = f.service->submit(request);
    auto third = f.service->submit(request);

    CHECK_FALSE(f.service->cancel(999999));
    CHECK(f.service->cancel(first->id()));
    CHECK(first->cancelled());
    CHECK(f.service->cancel_all("sapi") == 2);
    CHECK(second->cancelled());
    CHECK(third->cancelled());
    f.state->open_gate();
    for (auto & job : {first, second, third}) CHECK(drain(*job).stats.cancelled);
}

TEST_CASE("an interactive request overtakes queued batch work at the next segment boundary") {
    Fixture f;
    f.state->close_gate();
    auto batch = f.say(kThreeSentences, "", Priority::Batch);
    REQUIRE(f.state->wait_until_blocked());
    auto interactive = f.say("Urgent words now.", "", Priority::Interactive);
    f.state->open_gate();

    drain(*interactive);
    drain(*batch);
    const auto calls = f.state->snapshot_calls();
    REQUIRE(calls.size() == 4);
    CHECK(calls[0].text == "The first sentence is here.");  // already running, not preempted
    CHECK(calls[1].text == "Urgent words now.");
    CHECK(calls[2].text == "The second sentence is here.");
}

TEST_CASE("jobs of equal priority take turns segment by segment") {
    Fixture f;
    f.state->close_gate();
    auto blocker = f.say("Blocker.");
    REQUIRE(f.state->wait_until_blocked());
    auto a = f.say("A one is long enough here. A two is long enough here.");
    auto b = f.say("B one is long enough here. B two is long enough here.");
    f.state->open_gate();
    drain(*blocker);
    drain(*a);
    drain(*b);

    const auto calls = f.state->snapshot_calls();
    REQUIRE(calls.size() == 5);
    CHECK(calls[1].text.front() == 'A');
    CHECK(calls[2].text.front() == 'B');
    CHECK(calls[3].text.front() == 'A');
    CHECK(calls[4].text.front() == 'B');
}

TEST_CASE("a job whose consumer falls behind is parked, then resumes when read") {
    ServiceConfig config;
    config.output_high_water_ms = 400;  // each ~27-byte segment is ~270 ms of fake audio
    config.output_low_water_ms = 100;
    Fixture f(config);
    std::string text;
    for (int i = 0; i < 8; ++i) text += "Sentence number " + std::to_string(i) + " is here. ";
    auto job = f.say(text);

    // Nobody reads: inference stops once the buffered audio passes the high-water mark.
    REQUIRE(eventually([&] { return f.state->call_count() >= 2; }));
    std::this_thread::sleep_for(100ms);
    const size_t parked_at = f.state->call_count();
    CHECK(parked_at < 8);
    CHECK(parked_at <= 3);

    const Drained out = drain(*job);
    REQUIRE(out.finished);
    CHECK(out.segments.size() == 8);
    CHECK(f.state->call_count() == 8);
}

TEST_CASE("a parked job that nobody reads is cancelled after the abandonment timeout") {
    ServiceConfig config;
    config.output_high_water_ms = 200;
    config.output_low_water_ms = 100;
    config.abandoned_job_seconds = 1;
    Fixture f(config);
    std::string text;
    for (int i = 0; i < 8; ++i) text += "Sentence number " + std::to_string(i) + " is here. ";
    auto job = f.say(text);

    CHECK(eventually([&] { return job->cancelled(); }, 4s));
    CHECK(eventually([&] { return f.service->metrics().requests_cancelled == 1; }));
    CHECK(f.state->call_count() < 8);
    const Drained out = drain(*job);
    CHECK(out.stats.cancelled);
}

TEST_CASE("idle models are unloaded and reloaded on demand") {
    ServiceConfig config;
    config.idle_unload_seconds = 1;
    Fixture f(config);
    drain(*f.say("Hello."));
    CHECK(f.service->loaded_models().size() == 1);

    CHECK(eventually([&] { return f.service->loaded_models().empty(); }, 4s));
    {
        std::lock_guard lock(f.state->mutex);
        CHECK(f.state->live_models == 0);
    }
    CHECK(f.service->metrics().model_unloads == 1);

    const Drained out = drain(*f.say("Hello again."));
    CHECK(out.finished);
    CHECK(f.state->load_count() == 2);
}

TEST_CASE("the loaded-model limit evicts the least recently used model") {
    ServiceConfig config;
    config.max_loaded_models = 1;
    Fixture f(config);
    drain(*f.say("One.", "alpha"));
    drain(*f.say("Two.", "beta"));

    auto loaded = f.service->loaded_models();
    REQUIRE(loaded.size() == 1);
    CHECK(loaded[0].id == "beta");
    {
        std::lock_guard lock(f.state->mutex);
        CHECK(f.state->max_live_models == 1);
    }

    SUBCASE("a higher limit keeps both") {
        ServiceConfig roomy;
        roomy.max_loaded_models = 2;
        Fixture g(roomy);
        drain(*g.say("One.", "alpha"));
        drain(*g.say("Two.", "beta"));
        CHECK(g.service->loaded_models().size() == 2);
    }
}

TEST_CASE("explicit load and unload") {
    Fixture f;
    f.service->load_model("beta");
    REQUIRE(f.service->loaded_models().size() == 1);
    CHECK(f.service->loaded_models()[0].id == "beta");
    CHECK(f.state->call_count() == 0);

    CHECK(f.service->unload_model("beta"));
    CHECK_FALSE(f.service->unload_model("beta"));
    CHECK(f.service->loaded_models().empty());

    CHECK_THROWS_AS(f.service->load_model("ghost"), Error);
    CHECK_THROWS_AS(f.service->load_model("missing"), Error);

    f.service->load_model("alpha");
    CHECK(f.service->unload_all() == 1);
    {
        std::lock_guard lock(f.state->mutex);
        CHECK(f.state->live_models == 0);
    }
}

TEST_CASE("an engine failure ends that job with an error and leaves the service working") {
    Fixture f;
    f.state->fail_on_text = "second";
    const Drained out = drain(*f.say(kThreeSentences));
    REQUIRE(out.finished);
    CHECK(out.error == ErrorCode::EngineError);
    CHECK(out.segments.size() == 1);  // audio produced before the failure is still delivered
    CHECK_FALSE(out.pcm.empty());

    f.state->fail_on_text.clear();
    CHECK(drain(*f.say("Fine.")).error == ErrorCode::Ok);
    const ServiceMetrics metrics = f.service->metrics();
    CHECK(metrics.requests_failed == 1);
    CHECK(metrics.requests_completed == 1);
}

TEST_CASE("a model that fails to load reports ModelLoadFailed") {
    Fixture f;
    f.state->fail_load_family = "fake_beta";
    const Drained out = drain(*f.say("Hi.", "beta"));
    CHECK(out.error == ErrorCode::ModelLoadFailed);
    CHECK(f.service->loaded_models().empty());
    CHECK(drain(*f.say("Hi.", "alpha")).error == ErrorCode::Ok);
}

TEST_CASE("an unavailable backend falls back to cpu") {
    ServiceConfig config;
    config.backend = "broken-gpu";
    Fixture f(config);
    const Drained out = drain(*f.say("Hi."));
    CHECK(out.error == ErrorCode::Ok);
    CHECK(out.stats.backend == "cpu");
}

namespace {

// A laptop as the engine sees one through Vulkan: the graphics of the processor first, and the
// card after it.
std::vector<EngineDevice> laptop_devices() {
    EngineDevice integrated;
    integrated.backend = "vulkan";
    integrated.index = 0;
    integrated.name = "Intel(R) UHD Graphics";
    integrated.kind = "igpu";
    EngineDevice card;
    card.backend = "vulkan";
    card.index = 1;
    card.name = "NVIDIA GeForce RTX 3050 Laptop GPU";
    card.memory_bytes = 4096ull << 20;
    return {integrated, card};
}

}  // namespace

TEST_CASE("choose_target: the card with memory of its own, and the processor before shared graphics") {
    const std::vector<EngineDevice> laptop = laptop_devices();
    const std::vector<EngineDevice> integrated_only{laptop[0]};
    const auto chosen = [](const std::string & backend, int device, const std::vector<EngineDevice> & devices) {
        const EngineTarget target = choose_target(backend, device, devices);
        return target.backend + ":" + std::to_string(target.device);
    };
    // The processor has one device, whatever number the settings carry from another backend.
    CHECK(chosen("cpu", 3, laptop) == "cpu:0");
    CHECK(chosen("", -1, laptop) == "cpu:0");
    // A card that is named is the card that is used.
    CHECK(chosen("vulkan", 0, laptop) == "vulkan:0");
    CHECK(chosen("vulkan", 1, laptop) == "vulkan:1");
    CHECK(chosen("vulkan", 5, laptop) == "vulkan:5");
    // Left to the service: the card, not the first device.
    CHECK(chosen("vulkan", -1, laptop) == "vulkan:1");
    CHECK(chosen("best", -1, laptop) == "vulkan:1");
    CHECK(chosen("best", 0, laptop) == "vulkan:1");
    // Graphics that share the memory of the computer: used when the backend is named...
    CHECK(chosen("vulkan", -1, integrated_only) == "vulkan:0");
    // ...and not what "best" comes to.
    CHECK(chosen("best", -1, integrated_only) == "cpu:0");
    // An engine that lists nothing: "best" is its to settle, and a card is the first one.
    CHECK(chosen("best", -1, {}) == "best:0");
    CHECK(chosen("cuda", -1, {}) == "cuda:0");
    CHECK(chosen("cuda", 2, {}) == "cuda:2");
    // A backend with no device of its own in the list.
    CHECK(chosen("cuda", -1, laptop) == "cuda:0");

    // Two cards: the one with more memory, whichever comes first.
    std::vector<EngineDevice> two = laptop;
    two[0].kind = "gpu";
    two[0].memory_bytes = 8192ull << 20;
    CHECK(chosen("vulkan", -1, two) == "vulkan:0");
    two[0].memory_bytes = 2048ull << 20;
    CHECK(chosen("vulkan", -1, two) == "vulkan:1");
    // Nothing known of their memory: the first.
    two[0].memory_bytes = two[1].memory_bytes = 0;
    CHECK(chosen("vulkan", -1, two) == "vulkan:0");
}

TEST_CASE("a model is loaded on the card the settings come to on this computer") {
    const auto opened_on = [](const std::string & backend, int device, const std::vector<EngineDevice> & devices) {
        ServiceConfig config;
        config.backend = backend;
        config.device = device;
        Fixture f(config, {}, {}, false, devices);
        const Drained out = drain(*f.say("Hello there."));
        REQUIRE(out.finished);
        CHECK(out.error == ErrorCode::Ok);
        std::lock_guard lock(f.state->mutex);
        REQUIRE(f.state->sessions.size() == 1);
        return f.state->sessions[0].backend + ":" + std::to_string(f.state->sessions[0].device);
    };
    const std::vector<EngineDevice> laptop = laptop_devices();
    CHECK(ServiceConfig().device == -1);
    CHECK(opened_on("vulkan", -1, laptop) == "vulkan:1");
    CHECK(opened_on("vulkan", 0, laptop) == "vulkan:0");
    CHECK(opened_on("best", -1, laptop) == "vulkan:1");
    CHECK(opened_on("best", -1, {laptop[0]}) == "cpu:0");
    CHECK(opened_on("cpu", -1, laptop) == "cpu:0");
    CHECK(opened_on("best", -1, {}) == "best:0");

    // The service says what its engine has, and keeps the answer.
    Fixture f({}, {}, {}, false, laptop);
    REQUIRE(f.service->engine_devices().size() == 2);
    CHECK(f.service->engine_devices()[1].name == "NVIDIA GeForce RTX 3050 Laptop GPU");
}

TEST_CASE("what a model showed on one backend is not what requests are planned with on another") {
    Fixture f;
    f.state->synth_delay = 400ms;
    const std::string text = "One two three four five. Six seven. Eight nine. Ten eleven. Twelve.";
    REQUIRE(drain(*f.say(text)).segments.size() == 3);
    REQUIRE(drain(*f.say(text)).segments.size() == 4);
    // Another number of threads is another speed: nothing is known of it yet.
    SettingsChange change;
    change.threads = 2;
    f.service->change_settings(change);
    CHECK(drain(*f.say(text)).segments.size() == 3);
}

TEST_CASE("speed is applied natively when the model supports it, otherwise by time-stretching") {
    const std::string text = "A reasonably long sentence to stretch.";
    SUBCASE("native") {
        Fixture f;
        f.state->native_speed = true;
        SynthesisRequest request;
        request.text = text;
        request.speed = 1.5f;
        const Drained out = drain(*f.service->submit(request));
        CHECK(f.state->snapshot_calls().at(0).speed == doctest::Approx(1.5f));
        CHECK(out.pcm.size() == text.size() * test::FakeEngineState::kFramesPerByte);
    }
    SUBCASE("time-stretched") {
        Fixture f;
        SynthesisRequest request;
        request.text = text;
        request.speed = 2.0f;
        const Drained out = drain(*f.service->submit(request));
        CHECK(f.state->snapshot_calls().at(0).speed == doctest::Approx(1.0f));
        const double natural = static_cast<double>(text.size() * test::FakeEngineState::kFramesPerByte);
        CHECK(static_cast<double>(out.pcm.size()) == doctest::Approx(natural / 2.0).epsilon(0.05));
    }
}

TEST_CASE("volume scales the samples and stereo engine output is downmixed") {
    Fixture f;
    f.state->channels = 2;
    SynthesisRequest request;
    request.text = "Volume check sentence.";
    const Drained normal = drain(*f.service->submit(request));
    request.volume = 0.5f;
    const Drained quiet = drain(*f.service->submit(request));

    CHECK(normal.format.channels == 1);
    REQUIRE(normal.pcm.size() == request.text.size() * test::FakeEngineState::kFramesPerByte);
    REQUIRE(quiet.pcm.size() == normal.pcm.size());
    int peak_normal = 0;
    int peak_quiet = 0;
    for (size_t i = 0; i < normal.pcm.size(); ++i) {
        peak_normal = std::max(peak_normal, std::abs(static_cast<int>(normal.pcm[i])));
        peak_quiet = std::max(peak_quiet, std::abs(static_cast<int>(quiet.pcm[i])));
    }
    CHECK(peak_normal == doctest::Approx(16383).epsilon(0.01));
    CHECK(peak_quiet == doctest::Approx(peak_normal / 2.0).epsilon(0.01));
}

TEST_CASE("markdown input is spoken without its markup") {
    Fixture f;
    SynthesisRequest request;
    request.text = "# Title\n\nSome **bold** text with a [link](https://example.com).";
    request.input_format = InputFormat::Markdown;
    drain(*f.service->submit(request));
    std::string spoken;
    for (const auto & call : f.state->snapshot_calls()) spoken += call.text + " ";
    CHECK(spoken.find('#') == std::string::npos);
    CHECK(spoken.find('*') == std::string::npos);
    CHECK(spoken.find("https") == std::string::npos);
    CHECK(spoken.find("bold") != std::string::npos);
    CHECK(spoken.find("link") != std::string::npos);
}

TEST_CASE("destroying the service releases consumers that are still waiting") {
    auto f = std::make_unique<Fixture>();
    f->state->close_gate();
    auto job = f->say(kThreeSentences);
    REQUIRE(f->state->wait_until_blocked());
    auto consumer = std::async(std::launch::async, [job] { return drain(*job, 10s); });
    std::this_thread::sleep_for(20ms);
    f.reset();  // opens the gate, then stops the service
    REQUIRE(consumer.wait_for(5s) == std::future_status::ready);
    CHECK(consumer.get().finished);
    // A job that outlives its service is inert, not dangling.
    job->cancel();
    SynthesisJob::Item item;
    CHECK_FALSE(job->next(item, 10ms));
}

TEST_CASE("metrics account for audio and inference time") {
    Fixture f;
    f.state->synth_delay = 5ms;
    const Drained out = drain(*f.say(kThreeSentences));
    const ServiceMetrics metrics = f.service->metrics();
    CHECK(metrics.requests_total == 1);
    CHECK(metrics.requests_completed == 1);
    CHECK(metrics.segments_total == 3);
    CHECK(metrics.model_loads == 1);
    CHECK(metrics.audio_ms_total == doctest::Approx(out.stats.audio_ms));
    CHECK(metrics.synth_ms_total >= 15.0);
    CHECK(out.stats.synth_ms >= 15.0);
    CHECK(out.stats.first_audio_ms > 0);
    CHECK(out.stats.total_ms >= out.stats.first_audio_ms);
    CHECK(out.stats.rtf > 0);
    CHECK(metrics.active_jobs == 0);
    CHECK(metrics.process_memory.resident_bytes > 0);
    CHECK(metrics.system_memory.total_bytes > 0);
}

TEST_CASE("a segment the engine rejects as too long is retried in halves and delivered as one") {
    Fixture f;
    f.state->max_text_bytes = 12;
    const std::string sentence = "One two three four five six seven.";  // 34 bytes, one segment
    auto job = f.say(sentence);
    const Drained out = drain(*job);

    REQUIRE(out.finished);
    CHECK(out.error == ErrorCode::Ok);
    // The listener sees the segment that was planned, whatever it took to synthesize it.
    REQUIRE(out.segments.size() == 1);
    CHECK(out.segments[0].text == sentence);
    CHECK(out.segments[0].count == 1);
    CHECK(out.stats.segments == 1);

    // Every word was spoken exactly once, in order, by the parts that were accepted.
    std::string spoken;
    size_t accepted_bytes = 0;
    size_t rejected = 0;
    for (const EngineRequest & call : f.state->snapshot_calls()) {
        if (call.text.size() > 12) {
            ++rejected;
            continue;
        }
        if (!spoken.empty()) spoken += ' ';
        spoken += call.text;
        accepted_bytes += call.text.size();
        CHECK(call.voice == "ann");  // the parts keep the request's voice and options
        CHECK(call.options.at("quality") == "fast");
    }
    CHECK(spoken == sentence);
    CHECK(rejected >= 2);
    CHECK(out.pcm.size() == accepted_bytes * FakeEngineState::kFramesPerByte);
    CHECK(out.segments[0].audio_frames == out.pcm.size());
}

TEST_CASE("text the engine rejects even in small pieces fails the request, and the service goes on") {
    Fixture f;
    f.state->max_text_bytes = 3;
    const Drained out = drain(*f.say("One two three four five six seven."));
    REQUIRE(out.finished);
    CHECK(out.error == ErrorCode::EngineError);
    CHECK(out.pcm.empty());
    CHECK(f.state->call_count() < 64);  // bounded: no runaway retries

    f.state->max_text_bytes = 0;
    CHECK(drain(*f.say("Fine.")).error == ErrorCode::Ok);
}

TEST_CASE("cancelling while a rejected segment is being retried stops the retries") {
    Fixture f;
    f.state->max_text_bytes = 12;
    f.state->close_gate();
    auto job = f.say("One two three four five six seven.");
    REQUIRE(f.state->wait_until_blocked());  // the first, too-long attempt is at the gate
    job->cancel();
    f.state->open_gate();
    const Drained out = drain(*job);
    REQUIRE(out.finished);
    CHECK(out.stats.cancelled);
    CHECK(eventually([&] { return f.service->metrics().active_jobs == 0; }));
    // The rejected attempt, then at most the first accepted part before the cancel is noticed.
    CHECK(f.state->call_count() <= 4);
}

TEST_CASE("a request that is played as it arrives gets its opening sentence as a segment of its own") {
    Fixture f;
    const std::string text = "One two three four five. Six seven.";  // fits one 40-character segment
    const auto segments_for = [&](bool streaming, Priority priority) {
        SynthesisRequest request;
        request.text = text;
        request.streaming = streaming;
        request.priority = priority;
        const Drained out = drain(*f.service->submit(std::move(request)));
        REQUIRE(out.finished);
        std::vector<std::string> texts;
        for (const SegmentInfo & segment : out.segments) texts.push_back(segment.text);
        return texts;
    };
    CHECK(segments_for(true, Priority::Interactive) == std::vector<std::string>{"One two three four five.", "Six seven."});
    CHECK(segments_for(true, Priority::Normal) == std::vector<std::string>{"One two three four five.", "Six seven."});
    // Nobody is listening meanwhile: one inference instead of two.
    CHECK(segments_for(false, Priority::Normal) == std::vector<std::string>{text});
    CHECK(segments_for(true, Priority::Batch) == std::vector<std::string>{text});
}

TEST_CASE("the opening-sentence rule can be switched off in the configuration") {
    ServiceConfig config;
    config.quick_start_chars = 0;
    Fixture f(config);
    const Drained out = drain(*f.say("One two three four five. Six seven."));
    REQUIRE(out.finished);
    CHECK(out.segments.size() == 1);
}

TEST_CASE("later requests are planned for the speed the model has shown") {
    Fixture f;
    // 10 ms of audio per byte, so 400 ms per call is slower than playback for every segment of
    // this text: none is longer than 40 bytes.
    f.state->synth_delay = 400ms;
    const std::string text = "One two three four five. Six seven. Eight nine. Ten eleven. Twelve.";
    const Drained first = drain(*f.say(text));
    REQUIRE(first.finished);
    // Nothing measured yet: planned for an engine twice as fast as playback, whose second
    // segment may be as long as the model takes.
    REQUIRE(first.segments.size() == 3);
    CHECK(first.segments[1].text == "Six seven. Eight nine. Ten eleven.");
    // Now known not to keep up: there will be waits, and the sentences are joined no further
    // than half the opening budget, so that the waits are short and many instead of long.
    const Drained second = drain(*f.say(text));
    REQUIRE(second.finished);
    REQUIRE(second.segments.size() == 4);
    CHECK(second.segments[0].text == "One two three four five.");
    CHECK(second.segments[1].text == "Six seven.");
    CHECK(second.segments[3].text == "Ten eleven. Twelve.");
}

TEST_CASE("a model that does not keep up with the playback is given whole sentences") {
    ServiceConfig config;
    config.first_chunk_chars = 16;
    Fixture f(config);
    f.state->synth_delay = 600ms;
    // 39 bytes without a comma, which the model takes at once: more than twice the opening
    // budget, so for an engine that is thought to keep up it is cut between two words, to have
    // something to play sooner.
    const std::string sentence = "The quick brown fox jumps over the dog.";
    const Drained hurried = drain(*f.say(sentence + " " + sentence));
    REQUIRE(hurried.finished);
    CHECK(hurried.segments.size() > 2);
    CHECK(hurried.segments.front().text != sentence);
    // That reading showed how slow the model is. Each sentence is now said whole.
    const Drained whole = drain(*f.say(sentence + " " + sentence));
    REQUIRE(whole.finished);
    REQUIRE(whole.segments.size() == 2);
    CHECK(whole.segments[0].text == sentence);
    CHECK(whole.segments[1].text == sentence);
}


TEST_CASE("silence the model pads its audio with is trimmed to a pause that fits the break") {
    const size_t per_ms = FakeEngineState::kSampleRate / 1000;
    const auto run = [&](const std::string & text, ServiceConfig config = {}) {
        Fixture f(config);
        f.state->lead_silence_frames = 300 * per_ms;
        f.state->tail_silence_frames = 600 * per_ms;
        Drained out = drain(*f.say(text));
        REQUIRE(out.finished);
        REQUIRE(out.error == ErrorCode::Ok);
        return out;
    };
    // What the tone of a segment lasts, give or take the samples at its zero crossings.
    const auto tone_ms = [](const SegmentInfo & segment) { return static_cast<double>(segment.text.size()) * 10.0; };
    const auto silence_ms = [&](const SegmentInfo & segment) {
        return static_cast<double>(segment.audio_frames) / static_cast<double>(per_ms) - tone_ms(segment);
    };

    // Two sentences, each a segment: a sentence pause between them, a short tail at the end.
    const Drained sentences = run("One two three four five. Six seven eight nine ten.");
    REQUIRE(sentences.segments.size() == 2);
    CHECK(silence_ms(sentences.segments[0]) == doctest::Approx(15 + 320).epsilon(0.01));
    CHECK(silence_ms(sentences.segments[1]) == doctest::Approx(15 + 150).epsilon(0.01));

    // One sentence too long for a segment: cut at the comma, with a clause pause.
    const Drained clauses = run("This part comes first for sure, and this part comes second.");
    REQUIRE(clauses.segments.size() == 2);
    CHECK(silence_ms(clauses.segments[0]) == doctest::Approx(15 + 130).epsilon(0.02));

    // Cut between words: next to nothing.
    const Drained words = run("these are many plain words without any punctuation at all so there");
    REQUIRE(words.segments.size() >= 2);
    CHECK(silence_ms(words.segments[0]) == doctest::Approx(15 + 25).epsilon(0.05));

    // Switched off, the audio is passed through as the model made it.
    ServiceConfig untouched;
    untouched.trim_segment_silence = false;
    const Drained raw = run("One two three four five. Six seven eight nine ten.", untouched);
    REQUIRE(raw.segments.size() == 2);
    CHECK(silence_ms(raw.segments[0]) == doctest::Approx(900));
    CHECK(silence_ms(raw.segments[1]) == doctest::Approx(900));
}

TEST_CASE("pauses between segments shrink with the speed when the model applies it") {
    const size_t per_ms = FakeEngineState::kSampleRate / 1000;
    Fixture f;
    f.state->native_speed = true;
    f.state->lead_silence_frames = 300 * per_ms;
    f.state->tail_silence_frames = 600 * per_ms;
    SynthesisRequest request;
    request.text = "One two three four five. Six seven eight nine ten.";
    request.speed = 2.0f;
    const Drained out = drain(*f.service->submit(std::move(request)));
    REQUIRE(out.finished);
    REQUIRE(out.segments.size() == 2);
    const double silence = static_cast<double>(out.segments[0].audio_frames) / static_cast<double>(per_ms) -
                           static_cast<double>(out.segments[0].text.size()) * 10.0;
    CHECK(silence == doctest::Approx(15 + 160).epsilon(0.01));
}

// ---- The thread the engine runs on --------------------------------------------------------------

namespace {

// Recursion that is not a loop in disguise: each call keeps a kilobyte that is read after the
// call below it returns.
int descend(int depth) {
    volatile char room[1024];
    room[0] = static_cast<char>(depth & 0x7f);
    room[1023] = 1;
    if (depth == 0) return room[1023];
    const int below = descend(depth - 1);
    return below + room[1023] - 1 + (room[0] == static_cast<char>(depth & 0x7f) ? 0 : 1000000);
}

}  // namespace

// The engine builds a model's graph by recursion, deeper the longer the text. A thread gets
// half a megabyte of stack on macOS and one on Windows unless it asks: the service asks.
TEST_CASE("platform: a thread has the stack it asked for, which a thread of the system's own size has not") {
    int found = -1;
    bool inside = false;
    platform::Thread thread;
    CHECK_FALSE(thread.joinable());
    CHECK_FALSE(thread.is_current());
    std::promise<void> assigned;
    thread = platform::Thread(
        [&] {
            assigned.get_future().wait();
            inside = thread.is_current();
            found = descend(6000);  // more than six megabytes
        },
        16u * 1024 * 1024);
    assigned.set_value();
    CHECK(thread.joinable());
    CHECK_FALSE(thread.is_current());
    thread.join();
    CHECK_FALSE(thread.joinable());
    CHECK(inside);
    CHECK(found == 1);
    thread.join();  // nothing to wait for, and no harm

    // And the service's own thread is one of those: a fake engine that needs the room gets it.
    Fixture f;
    {
        std::lock_guard lock(f.state->mutex);
        f.state->while_synthesizing = [&] { found = descend(6000) + 1; };
    }
    const Drained out = drain(*f.say("One sentence."));
    CHECK(out.finished);
    CHECK(out.error == ErrorCode::Ok);
    CHECK(found == 2);
}
