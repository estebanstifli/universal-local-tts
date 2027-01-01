#include <doctest/doctest.h>

#include <algorithm>
#include <future>
#include <mutex>
#include <thread>

#include "support.h"
#include "utts/core/inference/engine.h"
#include "utts/core/inference/system_voices.h"
#include "utts/core/log.h"

using namespace utts;
using namespace std::chrono_literals;

namespace {

ServiceConfig test_config() { return test::config(); }

std::unique_ptr<TtsService> make_service(ServiceConfig config = test_config()) {
    return std::make_unique<TtsService>(make_audiocpp_engine(), test::load_catalog(), std::move(config));
}

test::Spoken say(TtsService & service, const std::string & text, const std::string & voice = "", float speed = 1.0f,
                 int64_t seed = 1234) {
    SynthesisRequest request;
    request.text = text;
    request.voice = voice;
    request.speed = speed;
    request.seed = seed;
    return test::collect(*service.submit(request));
}

void check_is_speech(const test::Spoken & spoken, double min_seconds, double max_seconds) {
    REQUIRE(spoken.finished);
    CHECK_MESSAGE(spoken.error == ErrorCode::Ok, spoken.message);
    CHECK(spoken.format.sample_rate == 24000);
    CHECK(spoken.format.channels == 1);
    CHECK(spoken.seconds() >= min_seconds);
    CHECK(spoken.seconds() <= max_seconds);
    CHECK(spoken.rms() > 0.01);
    CHECK(spoken.clipped_fraction() < 0.01);
}

}  // namespace

TEST_CASE("the audio.cpp library loads and reports the families it was built with") {
    const auto engine = make_audiocpp_engine();
    CHECK(engine->name() == "audio.cpp");
    MESSAGE("engine version: ", engine->version());
    const auto families = engine->families();
    CHECK(std::find(families.begin(), families.end(), "kokoro_tts") != families.end());
}

TEST_CASE("a missing model file fails cleanly") {
    const auto engine = make_audiocpp_engine();
    EngineModelSpec spec;
    spec.path = "this-model-does-not-exist.gguf";
    spec.family = "kokoro_tts";
    try {
        engine->load_model(spec);
        FAIL("expected ModelLoadFailed");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::ModelLoadFailed);
        MESSAGE("engine said: ", std::string(e.what()));
    }
}

TEST_CASE("a model kept in a folder named in any script loads and speaks" * doctest::skip(!test::models_available())) {
    // "modelos niño 日本": where the models are by default for a user whose name has such letters.
    const auto source = test::load_catalog();
    const auto model = source->find_model(source->default_model());
    REQUIRE(model);
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() /
        platform::path_from_utf8("utts modelos ni\xC3\xB1o \xE6\x97\xA5\xE6\x9C\xAC " + platform::random_hex(6));
    for (const ModelFile & file : model->files) {
        const std::filesystem::path from = test::models_dir() / platform::path_from_utf8(file.path);
        const std::filesystem::path to = folder / platform::path_from_utf8(file.path);
        std::filesystem::create_directories(to.parent_path());
        // The weights are large: another name for the same file, where the drive is the same one.
        std::error_code ec;
        std::filesystem::create_hard_link(from, to, ec);
        if (ec) std::filesystem::copy_file(from, to);
    }
    {
        auto catalog = test::load_catalog();
        catalog->set_model_roots({folder});
        REQUIRE(catalog->find_model(model->id)->installed);
        TtsService service(make_audiocpp_engine(), catalog, test_config());
        check_is_speech(say(service, "The models can be kept in any folder, on any drive."), 1.5, 8.0);
    }
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

TEST_CASE("Kokoro speaks English" * doctest::skip(!test::models_available())) {
    auto service = make_service();
    const test::Spoken spoken = say(*service, "Hello! This is a real voice, generated on this computer.");
    check_is_speech(spoken, 1.5, 12.0);
    test::save(spoken, "kokoro-en");
    CHECK(spoken.stats.model == "kokoro-82m");
    CHECK(spoken.stats.voice == "af_heart");
    // On the backend that was asked for, and not on the CPU because that one failed.
    CHECK(spoken.stats.backend == test::backend_for(*service->catalog().find_model("kokoro-82m")));
    CHECK(spoken.stats.load_ms > 0);
    MESSAGE("load ", spoken.stats.load_ms, " ms, first audio ", spoken.stats.first_audio_ms, " ms, audio ",
            spoken.stats.audio_ms, " ms, synth ", spoken.stats.synth_ms, " ms, RTF ", spoken.stats.rtf);
}

TEST_CASE("Kokoro speaks every language the catalog lists" * doctest::skip(!test::models_available())) {
    struct Sample {
        const char * language;
        const char * text;
    };
    const Sample samples[] = {
        {"en-US", "The quick brown fox jumps over the lazy dog."},
        {"en-GB", "The weather in London is rather pleasant today."},
        {"es-ES", "Hola, esta es una voz generada en tu propio ordenador."},
        {"fr-FR", "Bonjour, ceci est une voix générée sur votre ordinateur."},
        {"it-IT", "Ciao, questa è una voce generata sul tuo computer."},
        {"pt-BR", "Olá, esta é uma voz gerada no seu computador."},
        {"hi-IN", "नमस्ते, यह आपके कंप्यूटर पर बनाई गई आवाज़ है।"},
        {"zh-CN", "你好，这是在你的电脑上生成的声音。"},
    };
    auto service = make_service();
    const auto model = service->catalog().find_model("kokoro-82m");
    REQUIRE(model);
    // The test must cover exactly what the catalog advertises.
    std::vector<std::string> covered;
    for (const Sample & sample : samples) covered.emplace_back(sample.language);
    std::sort(covered.begin(), covered.end());
    CHECK(covered == model->languages);

    for (const Sample & sample : samples) {
        CAPTURE(sample.language);
        SynthesisRequest request;
        request.text = sample.text;
        request.language = sample.language;  // no voice: the service picks the language's first voice
        request.seed = 1234;
        auto job = service->submit(request);
        CAPTURE(job->voice().id);
        const test::Spoken spoken = test::collect(*job);
        check_is_speech(spoken, 1.0, 15.0);
        test::save(spoken, std::string("kokoro-") + sample.language);
        MESSAGE(std::string(sample.language), " voice ", job->voice().id, ": ", spoken.seconds(), " s, rms ", spoken.rms());
    }
    CHECK(service->metrics().model_loads == 1);
}

TEST_CASE("every catalog voice of Kokoro synthesizes" * doctest::skip(!test::models_available())) {
    auto service = make_service();
    const auto model = service->catalog().find_model("kokoro-82m");
    REQUIRE(model);
    for (const VoiceInfo & voice : model->voices) {
        CAPTURE(voice.id);
        const test::Spoken spoken = say(*service, voice.language == "zh-CN" ? "你好。" : "Test.", voice.id);
        REQUIRE(spoken.finished);
        CHECK_MESSAGE(spoken.error == ErrorCode::Ok, spoken.message);
        CHECK(spoken.seconds() > 0.2);
        CHECK(spoken.rms() > 0.005);
    }
}

TEST_CASE("speed is applied by the model" * doctest::skip(!test::models_available())) {
    auto service = make_service();
    const std::string text = "This sentence is spoken at three different speeds to compare their durations.";
    const test::Spoken slow = say(*service, text, "af_heart", 0.75f);
    const test::Spoken normal = say(*service, text, "af_heart", 1.0f);
    const test::Spoken fast = say(*service, text, "af_heart", 1.5f);
    check_is_speech(normal, 2.0, 12.0);
    check_is_speech(fast, 1.0, 12.0);
    check_is_speech(slow, 2.0, 16.0);
    MESSAGE("0.75x ", slow.seconds(), " s, 1.0x ", normal.seconds(), " s, 1.5x ", fast.seconds(), " s");
    CHECK(fast.seconds() < normal.seconds() * 0.85);
    CHECK(slow.seconds() > normal.seconds() * 1.15);
    test::save(fast, "kokoro-en-fast");
}

TEST_CASE("OpenAI voice names and blends resolve to Kokoro voices" * doctest::skip(!test::models_available())) {
    auto service = make_service();
    SynthesisRequest request;
    request.text = "Checking voice names.";
    request.model = "tts-1";
    request.voice = "alloy";
    auto job = service->submit(request);
    CHECK(job->voice().id == "af_alloy");
    check_is_speech(test::collect(*job), 0.5, 8.0);

    const test::Spoken blend = say(*service, "A blend of two voices.", "af_heart(1)+af_bella(1)");
    check_is_speech(blend, 0.5, 8.0);
    test::save(blend, "kokoro-en-blend");
}

TEST_CASE("long text streams as segments and can be cancelled part-way" * doctest::skip(!test::models_available())) {
    auto service = make_service();
    std::string text;
    for (int i = 1; i <= 30; ++i) text += "This is sentence number " + std::to_string(i) + " of a fairly long document. ";

    SynthesisRequest request;
    request.text = text;
    auto job = service->submit(request);

    // Read until the first audio arrives, then stop.
    SynthesisJob::Item item;
    size_t first_segment_chars = 0;
    uint32_t segment_count = 0;
    const auto started = std::chrono::steady_clock::now();
    while (job->next(item, 2min)) {
        if (item.kind == SynthesisJob::Kind::Segment) {
            first_segment_chars = item.segment.text.size();
            segment_count = item.segment.count;
        }
        if (item.kind == SynthesisJob::Kind::Audio) break;
        REQUIRE(item.kind != SynthesisJob::Kind::Error);
    }
    const double first_audio_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    CHECK(first_segment_chars > 0);
    CHECK(first_segment_chars <= 80);  // the short first chunk is what makes audio start quickly
    CHECK(segment_count > 3);
    MESSAGE("first audio after ", first_audio_ms, " ms (includes model load), ", segment_count, " segments planned");

    const auto cancel_started = std::chrono::steady_clock::now();
    job->cancel();
    const test::Spoken rest = test::collect(*job, 10s);
    const double cancel_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cancel_started).count();
    REQUIRE(rest.finished);
    CHECK(rest.stats.cancelled);
    CHECK(rest.pcm.empty());
    CHECK(cancel_ms < 100.0);
    MESSAGE("cancel acknowledged in ", cancel_ms, " ms");

    // The service finishes the in-flight segment, discards it and is ready for the next request.
    const test::Spoken after = say(*service, "Ready again.");
    check_is_speech(after, 0.3, 6.0);
    const ServiceMetrics metrics = service->metrics();
    CHECK(metrics.requests_cancelled == 1);
    CHECK(metrics.segments_total < segment_count);
    CHECK(metrics.model_loads == 1);
}

TEST_CASE("concurrent clients share one loaded model" * doctest::skip(!test::models_available())) {
    auto service = make_service();
    std::vector<std::future<test::Spoken>> clients;
    for (int i = 0; i < 4; ++i) {
        clients.push_back(std::async(std::launch::async, [&service, i] {
            return say(*service, "Client number " + std::to_string(i + 1) + " is speaking now.");
        }));
    }
    for (auto & client : clients) check_is_speech(client.get(), 0.8, 10.0);
    CHECK(service->metrics().model_loads == 1);
    CHECK(service->loaded_models().size() == 1);
}

TEST_CASE("unloading a model returns its memory and it reloads on demand" * doctest::skip(!test::models_available())) {
    auto service = make_service();
    // Committed private memory, not the working set: the service trims its working set after an
    // unload, which would make any resident-memory comparison pass trivially.
    const uint64_t before = platform::process_memory().private_bytes;
    check_is_speech(say(*service, "Loading the model now."), 0.5, 8.0);
    const uint64_t loaded = platform::process_memory().private_bytes;
    REQUIRE(service->loaded_models().size() == 1);
    const LoadedModelStatus status = service->loaded_models()[0];

    CHECK(service->unload_model("kokoro-82m"));
    const uint64_t after = platform::process_memory().private_bytes;
    CHECK(service->loaded_models().empty());
    MESSAGE("private MiB: before ", before >> 20, ", loaded ", loaded >> 20, ", after unload ", after >> 20,
            "; load took ", status.load_ms, " ms");
    REQUIRE(loaded > before);
    // At least half of what loading added must be gone again.
    CHECK(after < before + (loaded - before) / 2);

    check_is_speech(say(*service, "Loaded again on demand."), 0.5, 8.0);
    CHECK(service->metrics().model_loads == 2);
}

TEST_CASE("idle unload frees the model without being asked" * doctest::skip(!test::models_available())) {
    ServiceConfig config = test_config();
    config.idle_unload_seconds = 1;
    auto service = make_service(config);
    check_is_speech(say(*service, "Going idle soon."), 0.5, 8.0);
    REQUIRE(service->loaded_models().size() == 1);
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!service->loaded_models().empty() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(50ms);
    }
    CHECK(service->loaded_models().empty());
    CHECK(service->metrics().model_unloads == 1);
}

// The engine adapter turns ggml's CUDA graphs off; audiocpp_engine.cpp says why. ggml starts using
// one when it meets the same graph a second time, and says so at debug level, so the same sentence
// is asked for three times and nothing about a graph may have been said. With UTTS_CUDA_GRAPHS=1
// in the environment this test fails, which is how it is known to look at the right thing.
TEST_CASE("on an NVIDIA card, ggml's CUDA graphs stay off" * doctest::skip(!test::models_available())) {
    if (test::backend() != "cuda") {
        MESSAGE("not run: it needs UTTS_TEST_BACKEND=cuda and an engine library built with CUDA");
        return;
    }
    static std::mutex mutex;  // the lines come from the service's thread
    static std::vector<std::string> lines;
    const log::Level level_before = log::level();
    log::set_sink([](log::Level, const std::string & line) {
        std::lock_guard lock(mutex);
        lines.push_back(line);
    });
    log::set_level(log::Level::Debug);
    {
        auto service = make_service();
        for (int i = 0; i < 3; ++i) check_is_speech(say(*service, "The same sentence, three times over."), 1.0, 12.0);
        REQUIRE(service->loaded_models().size() == 1);
        CHECK(service->loaded_models()[0].backend == "cuda");
    }
    log::set_level(level_before);
    log::set_sink({});

    std::lock_guard lock(mutex);
    size_t from_engine = 0;
    size_t about_graphs = 0;
    for (const std::string & line : lines) {
        if (line.find("[engine]") == std::string::npos) continue;
        ++from_engine;
        if (line.find("CUDA graph") != std::string::npos || line.find("CUDA Graph") != std::string::npos) {
            ++about_graphs;
            MESSAGE(line);
        }
    }
    // It means nothing unless what the engine says at debug level gets here at all.
    CHECK(from_engine > 0);
    CHECK(about_graphs == 0);
}

#ifdef _WIN32
// The voices Windows brings need no model: this runs wherever a Windows has a voice, which the
// machines of CI do.
TEST_CASE("system voices: the voices of Windows are listed, and speak into memory through the service") {
    const std::vector<SystemVoice> voices = list_system_voices();
    if (voices.empty()) {
        MESSAGE("this Windows lists no voice: nothing was spoken");
        return;
    }
    for (const SystemVoice & voice : voices) {
        MESSAGE(voice.name << " (" << voice.language << ", " << voice.gender << ")");
        CHECK_FALSE(voice.token.empty());
        CHECK_FALSE(voice.name.empty());
        // The voices this program registers with Windows speak through the service: not here.
        CHECK(voice.name.find("UTTS") == std::string::npos);
    }

    // The engine by itself: a sentence, another with the same session, and a text with the
    // signs of a markup language, which are signs and no more.
    const auto engine = make_system_voices_engine();
    REQUIRE(engine != nullptr);
    CHECK(engine->families() == std::vector<std::string>{kSystemVoicesFamily});
    const auto model = engine->load_model({});
    const auto session = model->create_session({});
    CHECK(session->backend() == "cpu");
    EngineRequest request;
    request.voice = voices.front().token;
    request.text = "This is a voice of the system.";
    const EngineAudio first = session->synthesize(request);
    CHECK(first.sample_rate == 24000);
    CHECK(first.channels == 1);
    CHECK(first.samples.size() > 24000 / 2);
    CHECK(first.samples.size() < 24000 * 15);
    float peak = 0;
    for (const float sample : first.samples) peak = std::max(peak, std::abs(sample));
    CHECK(peak > 0.05f);
    request.text = "Two is less than three: 2 < 3, and <this> is not a tag.";
    request.voice = voices.back().token;
    CHECK(session->synthesize(request).samples.size() > 24000);
    request.voice = "HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices\\Tokens\\no-such-voice";
    CHECK_THROWS_AS(session->synthesize(request), Error);
    // And it speaks again after that.
    request.voice = voices.front().token;
    CHECK_FALSE(session->synthesize(request).samples.empty());

    // Through the service, as a model next to the others, at the speed that is asked for.
    const auto entry = system_voices_model(voices, system_language());
    REQUIRE(entry.has_value());
    auto catalog = test::load_catalog();
    catalog->add_built_in(*entry);
    TtsService service(with_system_voices(make_audiocpp_engine()), catalog, test_config());
    REQUIRE(service.catalog().find_model(kSystemVoicesModel) != nullptr);
    const std::string text = "The voices of the system read this sentence. And then they read this other one, a little longer.";
    const test::Spoken spoken = say(service, text, std::string(kSystemVoicesModel) + "/" + entry->default_voice);
    REQUIRE(spoken.finished);
    CHECK_MESSAGE(spoken.error == ErrorCode::Ok, spoken.message);
    CHECK(spoken.format.sample_rate == 24000);
    CHECK(spoken.seconds() > 3.0);
    CHECK(spoken.seconds() < 20.0);
    CHECK(spoken.rms() > 0.01);
    const test::Spoken faster = say(service, text, std::string(kSystemVoicesModel) + "/" + entry->default_voice, 1.5f);
    CHECK_MESSAGE(faster.error == ErrorCode::Ok, faster.message);
    CHECK(faster.seconds() < spoken.seconds() * 0.8);
    CHECK(faster.seconds() > spoken.seconds() * 0.5);
    MESSAGE(entry->default_voice << ": " << spoken.seconds() << " s, and " << faster.seconds() << " s at 1.5 times the speed");
}
#endif
