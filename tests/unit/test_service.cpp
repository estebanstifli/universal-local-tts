#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <thread>

#include "fake_engine.h"
#include "utts/core/service/tts_service.h"

using namespace utts;
using namespace std::chrono_literals;
using Kind = SynthesisJob::Kind;

namespace {

// A catalog with two installed models ("alpha", "beta") and one that is not ("ghost").
struct Fixture {
    std::filesystem::path root;
    std::shared_ptr<Catalog> catalog;
    std::shared_ptr<test::FakeEngineState> state = std::make_shared<test::FakeEngineState>();
    std::unique_ptr<TtsService> service;

    explicit Fixture(ServiceConfig config = {}) {
        root = std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(6));
        std::filesystem::create_directories(root);
        for (const char * name : {"alpha.bin", "beta.bin"}) std::ofstream(root / name) << "weights";
        catalog = Catalog::from_text(R"({
          "default_model": "alpha",
          "model_aliases": {"tts-1": ""},
          "models": [
            {"id": "alpha", "family": "fake_alpha", "entry": "alpha.bin", "sample_rate": 16000,
             "max_chunk_chars": 40, "default_voice": "ann",
             "voices": [
               {"id": "ann", "language": "en-US", "engine_language": "en-us", "gender": "female"},
               {"id": "eva", "language": "es-ES", "engine_language": "es", "gender": "female"}],
             "voice_aliases": {"alloy": "ann"},
             "request_options": {"quality": "fast"}},
            {"id": "beta", "family": "fake_beta", "entry": "beta.bin", "sample_rate": 16000,
             "max_chunk_chars": 40, "default_voice": "bob",
             "voices": [{"id": "bob", "language": "en-GB", "engine_language": "en-gb", "gender": "male"}]},
            {"id": "ghost", "family": "fake_ghost", "entry": "ghost.bin", "default_voice": "boo",
             "voices": [{"id": "boo", "language": "en-US", "engine_language": "en-us"}]}
          ]})");
        catalog->set_model_roots({root});
        config.first_chunk_chars = 40;
        config.min_free_memory_mb = 0;  // the fake models need no memory
        service = std::make_unique<TtsService>(std::make_unique<test::FakeEngine>(state), catalog, config);
    }
    ~Fixture() {
        state->open_gate();
        service.reset();
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    std::shared_ptr<SynthesisJob> say(const std::string & text, const std::string & model = "",
                                      Priority priority = Priority::Normal) {
        SynthesisRequest request;
        request.text = text;
        request.model = model;
        request.priority = priority;
        return service->submit(std::move(request));
    }
};

struct Drained {
    std::vector<Kind> kinds;
    std::vector<SegmentInfo> segments;
    std::vector<int16_t> pcm;
    AudioFormat format;
    SynthesisStats stats;
    ErrorCode error = ErrorCode::Ok;
    std::string message;
    bool finished = false;
};

Drained drain(SynthesisJob & job, std::chrono::milliseconds per_item = 5s) {
    Drained result;
    SynthesisJob::Item item;
    while (job.next(item, per_item)) {
        result.kinds.push_back(item.kind);
        switch (item.kind) {
            case Kind::Start: result.format = item.format; break;
            case Kind::Segment: result.segments.push_back(item.segment); break;
            case Kind::Audio: result.pcm.insert(result.pcm.end(), item.pcm.begin(), item.pcm.end()); break;
            case Kind::End:
                result.stats = item.stats;
                result.finished = true;
                break;
            case Kind::Error:
                result.error = item.code;
                result.message = item.message;
                result.finished = true;
                break;
        }
        if (result.finished) break;
    }
    return result;
}

// Three sentences that each exceed half of the 40-character budget, so they become three segments.
const std::string kThreeSentences = "The first sentence is here. The second sentence is here. The third sentence is here.";

template <typename Predicate>
bool eventually(Predicate && predicate, std::chrono::milliseconds timeout = 5s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
        std::this_thread::sleep_for(5ms);
    }
    return predicate();
}

}  // namespace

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
