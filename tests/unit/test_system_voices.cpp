#include <doctest/doctest.h>

#include <chrono>
#include <string>
#include <vector>

#include "service_fixture.h"
#include "utts/core/inference/system_voices.h"

using namespace utts;
using namespace utts::test;
using namespace std::chrono_literals;

namespace {

// What a Windows in Spanish lists: two voices of the classic kind and one of the newer, two of
// them with the same name once the system's own word for the kind is taken off.
std::vector<SystemVoice> some_voices() {
    return {
        {R"(HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Speech\Voices\Tokens\TTS_MS_EN-US_ZIRA_11.0)", "Microsoft Zira Desktop", "en-US", "female"},
        {R"(HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Speech\Voices\Tokens\TTS_MS_ES-ES_HELENA_11.0)", "Microsoft Helena", "es-ES", "female"},
        {R"(HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Speech_OneCore\Voices\Tokens\MSTTS_V110_esES_HelenaM)", "Microsoft Helena", "es-ES", "female"},
        {R"(HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Speech_OneCore\Voices\Tokens\MSTTS_V110_esMX_RaulM)", "Microsoft Raúl", "es-MX", "male"},
        {"somebody-elses-token", "Voz (sin idioma)", "", ""},
    };
}

ErrorCode code_of(const std::function<void()> & action) {
    try {
        action();
    } catch (const Error & e) {
        return e.code();
    }
    return ErrorCode::Ok;
}

}  // namespace

TEST_CASE("system voices: they are one model that is always there, each voice under a name a client can ask for") {
    CHECK_FALSE(system_voices_model({}, "en-US").has_value());  // a system without voices has no such model

    const auto model = system_voices_model(some_voices(), "es-ES");
    REQUIRE(model.has_value());
    CHECK(model->id == kSystemVoicesModel);
    CHECK(model->family == kSystemVoicesFamily);
    CHECK(model->built_in);
    CHECK(model->installed);
    CHECK(model->backends == std::vector<std::string>{"cpu"});
    CHECK(model->preparation.state == Preparation::State::Ready);  // nothing to find out by trying it
    CHECK(model->files.empty());
    CHECK(model->languages == std::vector<std::string>{"en-US", "es-ES", "es-MX"});

    REQUIRE(model->voices.size() == 5);
    CHECK(model->voices[0].id == "microsoft-zira-desktop");
    CHECK(model->voices[0].name == "Microsoft Zira Desktop");
    CHECK(model->voices[0].language == "en-US");
    CHECK(model->voices[0].gender == "female");
    // What the engine is given is what the system calls the voice.
    CHECK(model->voices[0].engine_voice() == some_voices()[0].token);
    // Two voices of one name are two voices.
    CHECK(model->voices[1].id == "microsoft-helena");
    CHECK(model->voices[2].id == "microsoft-helena-2");
    CHECK(model->voices[2].engine_voice() == some_voices()[2].token);
    CHECK(model->voices[3].id == "microsoft-raúl");
    CHECK(model->voices[4].id == "voz-sin-idioma");
    CHECK(model->voices[4].language.empty());

    // The voice that speaks when none is named is one in the language of the system: of the
    // same country, then of the same language, then the first there is.
    CHECK(model->default_voice == "microsoft-helena");
    CHECK(system_voices_model(some_voices(), "es-MX")->default_voice == "microsoft-raúl");
    CHECK(system_voices_model(some_voices(), "es-AR")->default_voice == "microsoft-helena");
    CHECK(system_voices_model(some_voices(), "en-GB")->default_voice == "microsoft-zira-desktop");
    CHECK(system_voices_model(some_voices(), "fr-FR")->default_voice == "microsoft-zira-desktop");
    CHECK(system_voices_model(some_voices(), "")->default_voice == "microsoft-zira-desktop");
}

TEST_CASE("system voices: the service speaks with one when it is asked for, and not in the place of a model") {
    Fixture f;
    f.catalog->add_built_in(*system_voices_model(some_voices(), "es-ES"));

    // Looking again at the folders leaves it where it is: it has no files to be found or missed.
    f.catalog->refresh();
    f.catalog->set_model_roots({f.root});
    const auto model = f.catalog->find_model(kSystemVoicesModel);
    REQUIRE(model != nullptr);
    CHECK(model->installed);
    CHECK(model->built_in);
    CHECK(f.catalog->models().size() == 4);

    SynthesisRequest request;
    request.text = "Hola.";
    request.voice = std::string(kSystemVoicesModel) + "/microsoft-helena-2";
    const Drained spoken = drain(*f.service->submit(request));
    CHECK(spoken.error == ErrorCode::Ok);
    CHECK_FALSE(spoken.pcm.empty());
    auto calls = f.state->snapshot_calls();
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].voice == some_voices()[2].token);
    CHECK(calls[0].text == "Hola.");
    {
        std::lock_guard lock(f.state->mutex);
        REQUIRE_FALSE(f.state->sessions.empty());
        CHECK(f.state->sessions.back().backend == "cpu");
    }

    // By the model alone it is its default voice; and a voice of that name alone is found too.
    request.voice.clear();
    request.model = kSystemVoicesModel;
    CHECK(drain(*f.service->submit(request)).error == ErrorCode::Ok);
    request.model.clear();
    request.voice = "microsoft-zira-desktop";
    CHECK(drain(*f.service->submit(request)).error == ErrorCode::Ok);
    calls = f.state->snapshot_calls();
    REQUIRE(calls.size() == 3);
    CHECK(calls[1].voice == some_voices()[1].token);
    CHECK(calls[2].voice == some_voices()[0].token);

    // They take no model's place in memory: with room for one model, the one that was there
    // is still there after they spoke, and they are still there after it did.
    CHECK(f.service->config().max_loaded_models == 1);
    CHECK(drain(*f.say("Hello.", "alpha")).error == ErrorCode::Ok);
    request.model.clear();
    request.voice = "microsoft-zira-desktop";
    CHECK(drain(*f.service->submit(request)).error == ErrorCode::Ok);
    CHECK(drain(*f.say("Hello again.", "alpha")).error == ErrorCode::Ok);
    CHECK(f.state->load_count() == 2);  // the voices of the system once, alpha once
    CHECK(f.service->loaded_models().size() == 2);
    // Another model does take alpha's place, and leaves them alone.
    CHECK(drain(*f.say("Hello.", "beta")).error == ErrorCode::Ok);
    CHECK(f.state->load_count() == 3);
    CHECK(f.service->loaded_models().size() == 2);

    // Nothing to download, to delete or to try.
    CHECK(code_of([&] { f.service->downloads().start(kSystemVoicesModel); }) == ErrorCode::Unsupported);
    CHECK(code_of([&] { f.service->remove_model(kSystemVoicesModel); }) == ErrorCode::Unsupported);
    f.service->prepare_model(kSystemVoicesModel);
    CHECK(f.catalog->find_model(kSystemVoicesModel)->preparation.state == Preparation::State::Ready);
    CHECK(f.catalog->find_model(kSystemVoicesModel)->installed);
}

TEST_CASE("system voices: with no model installed, a request that names none is still told so") {
    Fixture f;
    f.catalog->add_built_in(*system_voices_model(some_voices(), "en-US"));
    // The models go; the voices of the system stay.
    std::filesystem::remove(f.root / "alpha.bin");
    std::filesystem::remove(f.root / "beta.bin");
    f.catalog->refresh();
    CHECK(f.catalog->find_model(kSystemVoicesModel)->installed);

    // The reader then says how to get a model, instead of speaking with a voice nobody chose.
    CHECK(code_of([&] { f.catalog->resolve("", ""); }) == ErrorCode::ModelNotInstalled);
    // Asked for, they speak.
    const ResolvedVoice resolved = f.catalog->resolve("", std::string(kSystemVoicesModel) + "/microsoft-zira-desktop");
    CHECK(resolved.model->id == kSystemVoicesModel);
    CHECK(resolved.voice.engine_voice() == some_voices()[0].token);
    // And the default model can be them, for whoever wants it so.
    f.catalog->set_default_model(kSystemVoicesModel);
    CHECK(f.catalog->resolve("", "").model->id == kSystemVoicesModel);
    CHECK(f.catalog->resolve("", "").voice.id == "microsoft-zira-desktop");
}

TEST_CASE("system voices: a check measures them as they are, and recommends no setting for them") {
    ServiceConfig config;
    config.backend = "vulkan";
    config.threads = 8;
    std::vector<MeasureJob> asked;
    std::mutex mutex;
    config.measure_elsewhere = [&](const MeasureJob & job) {
        {
            std::lock_guard lock(mutex);
            asked.push_back(job);
        }
        MeasureOutcome outcome;
        outcome.ended = true;
        outcome.found.backend = "cpu";
        outcome.found.audio_ms = 10000;
        outcome.found.synth_ms = 100;
        return outcome;
    };
    EngineDevice card;
    card.backend = "vulkan";
    card.name = "A card";
    card.memory_bytes = 4096ull << 20;
    Fixture f(config, {}, {}, false, {card});
    f.catalog->add_built_in(*system_voices_model(some_voices(), "en-US"));

    const CheckReport started = f.service->start_check(kSystemVoicesModel);
    CHECK(started.steps == 1);
    REQUIRE(eventually([&] { return f.service->check_report().state != CheckReport::State::Running; }, 20s));
    const CheckReport report = f.service->check_report();
    REQUIRE(report.state == CheckReport::State::Done);
    // Only as they are: the threads and the card of the settings are not theirs to use.
    REQUIRE(report.results.size() == 1);
    CHECK(report.results[0].target.on_processor());
    CHECK(report.results[0].ok());
    CHECK(report.best == 0);
    CHECK(report.current == 0);
    std::lock_guard lock(mutex);
    REQUIRE(asked.size() == 1);
    CHECK(asked[0].model == kSystemVoicesModel);
    CHECK(asked[0].voice == "microsoft-zira-desktop");
}
