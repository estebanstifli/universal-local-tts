#include <doctest/doctest.h>

#include <cmath>
#include <fstream>
#include <span>
#include <sstream>

#include "service_fixture.h"
#include "utts/core/audio/pcm.h"
#include "utts/core/models/voice_store.h"

// The models nobody of this project has tried: the catalog lists them as audio.cpp describes
// them, and the service finds out the rest when it prepares one. And the voice store, which the
// models that clone a voice speak with.

using namespace utts;
using namespace utts::test;
using namespace std::chrono_literals;

namespace {

struct TempDir {
    std::filesystem::path path = std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(6));
    TempDir() { std::filesystem::create_directories(path); }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// Half a second of a tone, as a recording of somebody would be kept.
void write_tone(const std::filesystem::path & file, int sample_rate = 16000, int channels = 1) {
    std::vector<int16_t> samples;
    for (int i = 0; i < sample_rate / 2; ++i) {
        const auto value = static_cast<int16_t>(12000.0 * std::sin(2.0 * 3.14159265358979 * 220.0 * i / sample_rate));
        for (int c = 0; c < channels; ++c) samples.push_back(value);
    }
    AudioFormat format;
    format.sample_rate = sample_rate;
    format.channels = channels;
    audio::write_wav_file(file, format, samples);
}

// A recording in a voice folder: the sound, its words when it has them, and what is known of it.
void record(const std::filesystem::path & folder, const std::string & name, const std::string & words = {},
            const std::string & about = {}) {
    std::filesystem::create_directories(folder);
    write_tone(folder / (name + ".wav"));
    if (!words.empty()) std::ofstream(folder / "prompt_text", std::ios::app | std::ios::binary) << name << "|" << words << "\n";
    if (!about.empty()) std::ofstream(folder / (name + ".json"), std::ios::binary) << about;
}

// What the catalog says of a model once the service is done preparing it.
Preparation prepared(Fixture & f, const std::string & id, std::chrono::milliseconds timeout = 10s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        const auto model = f.catalog->find_model(id);
        REQUIRE(model);
        const Preparation::State state = model->preparation.state;
        if (state == Preparation::State::Ready || state == Preparation::State::Failed) return model->preparation;
        if (std::chrono::steady_clock::now() >= deadline) return model->preparation;
        std::this_thread::sleep_for(5ms);
    }
}

std::vector<std::string> voice_ids(const ModelInfo & model) {
    std::vector<std::string> ids;
    for (const VoiceInfo & voice : model.voices) ids.push_back(voice.id);
    return ids;
}

ErrorCode code_of(const std::function<void()> & action) {
    try {
        action();
    } catch (const Error & e) {
        return e.code();
    }
    return ErrorCode::Ok;
}

// An entry as scripts/gen_catalog.py writes one from a spec: no voices, what the family names.
std::string generated(const std::string & id, const std::string & family, const std::string & more,
                      const std::string & revision = "r1") {
    return R"(, {"id": ")" + id + R"(", "family": ")" + family + R"(", "entry": ")" + id + R"(/a.gguf", "verified": false,
        "download": {"repo": "org/)" + id + R"(", "revision": ")" + revision + R"(", "files": [
          {"repo_path": "a.gguf", "path": ")" + id + R"(/a.gguf", "size": 7, "sha256": "00"}]})" +
           (more.empty() ? "" : ", " + more) + "}";
}

const char * const kTwoPresets =
    R"("presets": ["p1", "p2"], "languages": ["en", "es"], "language_codes": {"en": "en-us", "es": "es"})";

}  // namespace

TEST_CASE("generated entries: the voices are what the family names, for a model that is installed") {
    TempDir root;
    TempDir voices;
    record(voices.path, "maria", "Hola a todos.", R"({"name": "María", "language": "es-ES", "gender": "female"})");
    const auto catalog = Catalog::from_text(R"({"default_model": "gen", "models": [
        {"id": "gen", "family": "fake_gen", "entry": "gen/a.gguf", "verified": false, "status": "experimental",
         "presets": ["p1", "p2"], "languages": ["en", "es"], "language_codes": {"en": "en-us", "es": "es"},
         "capabilities": {"voice_cloning": true}},
        {"id": "mono", "family": "fake_mono", "entry": "mono.gguf", "languages": ["de"], "language_codes": {"de": "de"}}]})");
    catalog->set_reference_voices(read_voice_folder(voices.path, false));
    catalog->set_model_roots({root.path});

    // Not installed: nothing to speak with, so no voice.
    auto model = catalog->find_model("gen");
    REQUIRE(model);
    CHECK_FALSE(model->verified);
    CHECK(model->status == "experimental");
    CHECK(model->derived_voices);
    CHECK(model->voices.empty());

    std::filesystem::create_directories(root.path / "gen");
    std::ofstream(root.path / "gen" / "a.gguf") << "weights";
    std::ofstream(root.path / "mono.gguf") << "weights";
    catalog->refresh();
    model = catalog->find_model("gen");
    // Each voice once for each language, and the recording after the model's own.
    CHECK(voice_ids(*model) == std::vector<std::string>{"en-p1", "en-p2", "en-maria", "es-p1", "es-p2", "es-maria"});
    CHECK(model->default_voice == "en-p1");
    const VoiceInfo * preset = model->find_voice("es-p2");
    REQUIRE(preset);
    CHECK(preset->language == "es");
    CHECK(preset->engine_language == "es");
    CHECK(preset->engine_voice() == "p2");
    CHECK(preset->reference_audio.empty());
    const VoiceInfo * recording = model->find_voice("es-maria");
    REQUIRE(recording);
    CHECK(recording->name == "María");
    CHECK(recording->gender == "female");
    CHECK(recording->engine_voice().empty());  // the engine gets the sound, not a name
    CHECK(recording->reference_audio == voices.path / "maria.wav");
    CHECK(recording->reference_text == "Hola a todos.");

    // A voice may be named without its language: the model's own in English, a recording in
    // the language it was made in.
    CHECK(catalog->resolve("gen", "p2").voice.id == "en-p2");
    CHECK(catalog->resolve("gen", "maria").voice.id == "es-maria");
    CHECK(catalog->resolve("gen", "es-p1").voice.id == "es-p1");
    CHECK(code_of([&] { catalog->resolve("gen", "p3"); }) == ErrorCode::NotFound);

    // One language, no voice named, no recording taken: the model's own voice, under one name.
    const auto mono = catalog->find_model("mono");
    CHECK(voice_ids(*mono) == std::vector<std::string>{"default"});
    CHECK(mono->voices.front().language == "de");
    CHECK(mono->voices.front().engine_voice().empty());
}

TEST_CASE("generated entries: what preparing the model found decides its voices") {
    TempDir root;
    TempDir voices;
    record(voices.path, "maria", "Hola a todos.", R"({"language": "es-ES"})");
    record(voices.path, "tom", {}, R"({"language": "en-GB"})");
    std::filesystem::create_directories(root.path / "gen");
    std::ofstream(root.path / "gen" / "a.gguf") << "weights";
    std::ofstream(root.path / "gen" / "b.gguf") << "weights";
    const auto catalog = Catalog::from_text(R"({"default_model": "gen", "models": [
        {"id": "gen", "family": "fake_gen", "entry": "gen/a.gguf", "sample_rate": 0,
         "presets": ["p1", "p2"], "languages": ["en", "es"], "language_codes": {"en": "en-us", "es": "es"},
         "capabilities": {"voice_cloning": true, "reference_text": "required"}}]})");
    catalog->set_reference_voices(read_voice_folder(voices.path, false));
    catalog->set_model_roots({root.path});
    // A recording nobody wrote the words of is no voice for a model that needs them.
    CHECK(voice_ids(*catalog->find_model("gen")) ==
          std::vector<std::string>{"en-p1", "en-p2", "en-maria", "es-p1", "es-p2", "es-maria"});

    Preparation found;
    found.state = Preparation::State::Ready;
    SUBCASE("its own voices, less what it refused") {
        found.voice_mode = "preset";
        found.refused = {"es|p1", "es|p2"};
        found.sample_rate = 22050;
        catalog->set_preparation("gen", found);
        const auto model = catalog->find_model("gen");
        CHECK(voice_ids(*model) == std::vector<std::string>{"en-p1", "en-p2"});
        CHECK(model->output_sample_rate() == 22050);
    }
    SUBCASE("one voice of its own, and no language to tell the engine") {
        found.voice_mode = "default";
        found.takes_language = false;
        catalog->set_preparation("gen", found);
        const auto model = catalog->find_model("gen");
        CHECK(voice_ids(*model) == std::vector<std::string>{"en-default", "es-default"});
        CHECK(model->find_voice("es-default")->language == "es");
        CHECK(model->find_voice("es-default")->engine_language.empty());
    }
    SUBCASE("recordings alone: the default is one made in the language it speaks") {
        found.reference = true;
        catalog->set_preparation("gen", found);
        const auto model = catalog->find_model("gen");
        CHECK(voice_ids(*model) == std::vector<std::string>{"en-maria", "es-maria"});
        CHECK(model->default_voice == "es-maria");
    }
    SUBCASE("another file of the package is the one to open") {
        found.voice_mode = "default";
        found.entry = "gen/b.gguf";
        catalog->set_preparation("gen", found);
        CHECK(catalog->find_model("gen")->entry_path == root.path / "gen" / "b.gguf");
    }
    SUBCASE("a model that could not be prepared has no voice") {
        found.state = Preparation::State::Failed;
        found.error = "the engine returned silence";
        catalog->set_preparation("gen", found);
        const auto model = catalog->find_model("gen");
        CHECK(model->installed);
        CHECK(model->preparation.error == "the engine returned silence");
    }
}

TEST_CASE("the catalog keeps the families the engine has code for") {
    const char * const text = R"({"default_model": "a", "models": [
        {"id": "a", "family": "one", "entry": "a.gguf"}, {"id": "b", "family": "two", "entry": "b.gguf"}]})";
    auto catalog = Catalog::from_text(text);
    catalog->keep_families({"two", "three"});
    REQUIRE(catalog->models().size() == 1);
    CHECK(catalog->models().front()->id == "b");
    CHECK(catalog->default_model() == "b");  // the default was of a family that is gone

    // An engine that names none of them says nothing about the catalog: every model stays.
    catalog = Catalog::from_text(text);
    catalog->keep_families({"three"});
    CHECK(catalog->models().size() == 2);
    CHECK(catalog->default_model() == "a");
}

TEST_CASE("voice store: a folder of recordings, their words and what is known of them") {
    TempDir users;
    TempDir shipped;
    record(users.path, "maria", "Hola a todos.", R"({"name": "María", "language": "es-ES", "gender": "female"})");
    record(users.path, "plain");
    record(users.path, "odd", "Words.", "this is not JSON");
    // Names the voice ids have other uses for, and files that are not recordings.
    for (const char * name : {"a+b", "mix(1)", ".hidden"}) write_tone(users.path / (std::string(name) + ".wav"));
    std::ofstream(users.path / "notes.txt") << "not a recording";
    std::ofstream(users.path / "prompt_text", std::ios::app) << "nobody|words for a recording that is not there\n\nno bar here\n";
    record(shipped.path, "maria", "Otra.", R"({"name": "Shipped María"})");
    record(shipped.path, "heart", "Hello there.", R"({"language": "en-US"})");

    const std::vector<ReferenceVoice> own = read_voice_folder(users.path, false);
    REQUIRE(own.size() == 3);
    CHECK(own[0].id == "maria");
    CHECK(own[0].name == "María");
    CHECK(own[0].language == "es-ES");
    CHECK(own[0].gender == "female");
    CHECK(own[0].text == "Hola a todos.");
    CHECK(own[0].audio == users.path / "maria.wav");
    CHECK_FALSE(own[0].shipped);
    CHECK(own[1].id == "odd");
    CHECK(own[1].name == "odd");  // what cannot be read is as good as not there
    CHECK(own[1].text == "Words.");
    CHECK(own[2].id == "plain");
    CHECK(own[2].text.empty());

    // The user's recordings first; a name that is in both folders is the user's.
    const std::vector<ReferenceVoice> all = read_voice_store(users.path, shipped.path);
    REQUIRE(all.size() == 4);
    CHECK(all[0].name == "María");
    CHECK(all[3].id == "heart");
    CHECK(all[3].shipped);

    // A folder that is not there is no recordings, not an error.
    CHECK(read_voice_store(users.path / "nowhere", {}).empty());
}

TEST_CASE("voice store: what preparing found is kept in a file and read back") {
    TempDir dir;
    const std::filesystem::path file = dir.path / "state" / "prepared.json";
    CHECK(load_preparations(file).empty());

    std::map<std::string, Preparation> records;
    Preparation & ready = records["gen"];
    ready.state = Preparation::State::Ready;
    ready.entry = "gen/b.gguf";
    ready.backend = "cpu";
    ready.asked_backend = "vulkan";
    ready.voice_mode = "preset";
    ready.reference = true;
    ready.task = "clon";
    ready.takes_language = false;
    ready.refused = {"es|p1"};
    ready.sample_rate = 44100;
    ready.channels = 2;
    ready.load_ms = 12;
    ready.synth_ms = 340;
    ready.audio_ms = 2900;
    ready.cut_short = true;
    ready.engine = "0.7.0";
    ready.program = "1.2.3";
    ready.revision = "r1";
    ready.at = "2026-12-29T12:00:00Z";
    Preparation & failed = records["mute"];
    failed.state = Preparation::State::Failed;
    failed.error = "the engine returned silence";
    // What is still waiting was not found out, and is not kept.
    records["waiting"].state = Preparation::State::Pending;
    save_preparations(file, records);

    const auto read = load_preparations(file);
    REQUIRE(read.size() == 2);
    const Preparation & back = read.at("gen");
    CHECK(back.state == Preparation::State::Ready);
    CHECK(back.cut_short);
    CHECK(back.entry == "gen/b.gguf");
    CHECK(back.backend == "cpu");
    CHECK(back.asked_backend == "vulkan");
    CHECK(back.voice_mode == "preset");
    CHECK(back.reference);
    CHECK(back.task == "clon");
    CHECK_FALSE(back.takes_language);
    CHECK(back.refused == std::vector<std::string>{"es|p1"});
    CHECK(back.refuses("es", "p1"));
    CHECK_FALSE(back.refuses("en", "p1"));
    CHECK(back.sample_rate == 44100);
    CHECK(back.channels == 2);
    CHECK(back.synth_ms == doctest::Approx(340));
    CHECK(back.engine == "0.7.0");
    CHECK(back.program == "1.2.3");
    CHECK(back.revision == "r1");
    CHECK(back.at == "2026-12-29T12:00:00Z");
    CHECK(read.at("mute").state == Preparation::State::Failed);
    CHECK(read.at("mute").error == "the engine returned silence");

    // A file that cannot be understood is no records.
    std::ofstream(file, std::ios::trunc) << "{ not json";
    CHECK(load_preparations(file).empty());
}

TEST_CASE("preparing: a model with voices of its own, and the languages it refuses") {
    FakeFamily family;
    family.voices = {"p1", "p2"};
    family.languages = {"en-us"};
    family.sample_rate = 22050;
    Fixture f({}, generated("gen", "fake_gen", kTwoPresets), {"gen/a.gguf"});
    {
        std::lock_guard lock(f.state->mutex);
        f.state->families["fake_gen"] = family;
    }
    // Until it is prepared, what the family names is what is listed.
    CHECK(f.catalog->find_model("gen")->voices.size() == 4);
    CHECK(f.catalog->find_model("gen")->preparation.state == Preparation::State::None);

    f.service->prepare_model("gen");
    const Preparation found = prepared(f, "gen");
    REQUIRE(found.state == Preparation::State::Ready);
    CHECK(found.voice_mode == "preset");
    CHECK_FALSE(found.reference);
    CHECK(found.task == "tts");
    CHECK(found.takes_language);
    CHECK(found.backend == "cpu");
    CHECK(found.asked_backend == "cpu");
    CHECK(found.sample_rate == 22050);
    CHECK(found.channels == 1);
    CHECK(found.audio_ms > 0);
    CHECK(found.entry.empty());  // the file the catalog names is the one
    CHECK(found.engine == "0");
    CHECK(found.revision == "r1");
    CHECK_FALSE(found.at.empty());
    CHECK(found.refused == std::vector<std::string>{"es|p1", "es|p2"});

    const auto model = f.catalog->find_model("gen");
    CHECK(voice_ids(*model) == std::vector<std::string>{"en-p1", "en-p2"});
    CHECK(model->output_sample_rate() == 22050);

    // And it speaks: the engine gets the voice and the language the catalog derived.
    const size_t before = f.state->call_count();
    SynthesisRequest request;
    request.text = "Hello.";
    request.model = "gen";
    request.voice = "p2";
    const Drained out = drain(*f.service->submit(std::move(request)));
    REQUIRE(out.finished);
    CHECK(out.error == ErrorCode::Ok);
    CHECK(out.format.sample_rate == 22050);
    const auto calls = f.state->snapshot_calls();
    REQUIRE(calls.size() == before + 1);
    CHECK(calls.back().voice == "p2");
    CHECK(calls.back().language == "en-us");
    CHECK_FALSE(calls.back().voice_audio);
}

TEST_CASE("preparing: a family that takes no language is not told one") {
    FakeFamily family;
    family.refuses_language = true;
    Fixture f({}, generated("gen", "fake_gen", R"("languages": ["en", "fr"], "language_codes": {"en": "en", "fr": "fr"})"),
              {"gen/a.gguf"});
    {
        std::lock_guard lock(f.state->mutex);
        f.state->families["fake_gen"] = family;
    }
    f.service->prepare_model("gen");
    const Preparation found = prepared(f, "gen");
    REQUIRE(found.state == Preparation::State::Ready);
    CHECK(found.voice_mode == "default");
    CHECK_FALSE(found.takes_language);
    CHECK(found.refused.empty());  // nothing it could refuse was asked

    SynthesisRequest request;
    request.text = "Bonjour.";
    request.model = "gen";
    request.voice = "fr-default";
    const Drained out = drain(*f.service->submit(std::move(request)));
    CHECK(out.error == ErrorCode::Ok);
    const auto calls = f.state->snapshot_calls();
    CHECK(calls.back().voice.empty());
    CHECK(calls.back().language.empty());
}

TEST_CASE("preparing: a model that clones speaks with a recording and its words") {
    TempDir voices;
    record(voices.path, "maria", "Hola a todos.", R"({"language": "es-ES"})");
    record(voices.path, "mute");  // nobody wrote down what is said in it
    FakeFamily family;
    family.clones = true;
    family.own_voice = false;
    family.wants_words = true;
    ServiceConfig config;
    config.voices_dir = voices.path;
    Fixture f(config,
              generated("clone", "fake_clone",
                        R"("languages": ["es"], "language_codes": {"es": "es"},
                           "capabilities": {"voice_cloning": true, "reference_text": "required"})"),
              {"clone/a.gguf"});
    {
        std::lock_guard lock(f.state->mutex);
        f.state->families["fake_clone"] = family;
    }
    f.service->prepare_model("clone");
    const Preparation found = prepared(f, "clone");
    REQUIRE(found.state == Preparation::State::Ready);
    CHECK(found.voice_mode.empty());
    CHECK(found.reference);
    CHECK(found.task == "tts");

    const auto model = f.catalog->find_model("clone");
    CHECK(voice_ids(*model) == std::vector<std::string>{"maria"});
    CHECK(model->default_voice == "maria");

    const Drained out = drain(*f.say("Buenos días.", "clone"));
    REQUIRE(out.finished);
    CHECK(out.error == ErrorCode::Ok);
    CHECK(out.stats.voice == "maria");
    const EngineRequest call = f.state->snapshot_calls().back();
    CHECK(call.voice.empty());
    REQUIRE(call.voice_audio);
    CHECK(call.voice_audio->sample_rate == 16000);
    CHECK(call.voice_audio->channels == 1);
    CHECK(call.voice_audio->samples.size() == 8000);
    CHECK(call.options.at("reference_text") == "Hola a todos.");
    CHECK(call.language == "es");

    // A recording added to the folder is a voice after the store is read again.
    record(voices.path, "tom", "Good morning.", R"({"language": "en-GB"})");
    CHECK(f.service->refresh_voices() == 3);
    CHECK(voice_ids(*f.catalog->find_model("clone")) == std::vector<std::string>{"maria", "tom"});
    // And one that is deleted is gone, also for a request that names it.
    std::filesystem::remove(voices.path / "maria.wav");
    CHECK(f.service->refresh_voices() == 2);
    SynthesisRequest request;
    request.text = "Hola.";
    request.model = "clone";
    request.voice = "maria";
    CHECK(code_of([&] { f.service->submit(std::move(request)); }) == ErrorCode::NotFound);
}

TEST_CASE("preparing: a family that clones under a task of its own is spoken with under it") {
    TempDir voices;
    record(voices.path, "tom", "Good morning.", R"({"language": "en-GB"})");
    FakeFamily family;
    family.clones = true;
    family.own_voice = false;
    family.clon_task_only = true;
    ServiceConfig config;
    config.voices_dir = voices.path;
    Fixture f(config, generated("clone", "fake_clone", R"("capabilities": {"voice_cloning": true})"), {"clone/a.gguf"});
    {
        std::lock_guard lock(f.state->mutex);
        f.state->families["fake_clone"] = family;
    }
    f.service->prepare_model("clone");
    const Preparation found = prepared(f, "clone");
    REQUIRE(found.state == Preparation::State::Ready);
    CHECK(found.reference);
    CHECK(found.task == "clon");

    const Drained out = drain(*f.say("Hello.", "clone"));
    CHECK(out.error == ErrorCode::Ok);
    std::lock_guard lock(f.state->mutex);
    REQUIRE_FALSE(f.state->session_tasks.empty());
    CHECK(f.state->session_tasks.back() == "clon");
}

TEST_CASE("preparing: the file of the package that the engine opens is found by trying them") {
    FakeFamily family;
    family.entry = "b.gguf";
    const std::string model = R"(, {"id": "pack", "family": "fake_pack", "entry": "pack/a.gguf", "verified": false,
        "download": {"repo": "org/pack", "revision": "r1", "files": [
          {"repo_path": "a.gguf", "path": "pack/a.gguf", "size": 7, "sha256": "00"},
          {"repo_path": "notes.txt", "path": "pack/notes.txt", "size": 7, "sha256": "00"},
          {"repo_path": "b.gguf", "path": "pack/b.gguf", "size": 7, "sha256": "00"}]}})";
    Fixture f({}, model, {"pack/a.gguf", "pack/notes.txt", "pack/b.gguf"});
    {
        std::lock_guard lock(f.state->mutex);
        f.state->families["fake_pack"] = family;
    }
    f.service->prepare_model("pack");
    const Preparation found = prepared(f, "pack");
    REQUIRE(found.state == Preparation::State::Ready);
    CHECK(found.entry == "pack/b.gguf");
    CHECK(f.catalog->find_model("pack")->entry_path == f.root / "pack" / "b.gguf");

    const Drained out = drain(*f.say("Hello.", "pack"));
    CHECK(out.error == ErrorCode::Ok);
    std::lock_guard lock(f.state->mutex);
    CHECK(f.state->loaded_files.back() == "b.gguf");
}

TEST_CASE("preparing: a model that stops before the end of its sentence is ready, and said to cut") {
    FakeFamily family;
    family.cut_after_frames = FakeEngineState::kSampleRate / 5;  // 200 ms of a sentence of seconds
    Fixture f({}, generated("short", "fake_short", ""), {"short/a.gguf"});
    {
        std::lock_guard lock(f.state->mutex);
        f.state->families["fake_short"] = family;
    }
    f.service->prepare_model("short");
    Preparation found = prepared(f, "short");
    REQUIRE(found.state == Preparation::State::Ready);
    CHECK(found.cut_short);
    CHECK(found.audio_ms == doctest::Approx(200.0));
    // It speaks, for what that is worth: the user is told, and the choice is theirs.
    CHECK(drain(*f.say("Hello.", "short")).error == ErrorCode::Ok);

    // A model that says its sentence whole is not marked.
    {
        std::lock_guard lock(f.state->mutex);
        f.state->families["fake_short"].cut_after_frames = 0;
    }
    f.service->prepare_model("short");
    found = prepared(f, "short");
    REQUIRE(found.state == Preparation::State::Ready);
    CHECK_FALSE(found.cut_short);
}

TEST_CASE("preparing: a model that does not speak is said so, and nothing is read with it") {
    FakeFamily family;
    family.silent = true;
    Fixture f({}, generated("mute", "fake_mute", ""), {"mute/a.gguf"});
    {
        std::lock_guard lock(f.state->mutex);
        f.state->families["fake_mute"] = family;
    }
    f.service->prepare_model("mute");
    Preparation found = prepared(f, "mute");
    REQUIRE(found.state == Preparation::State::Failed);
    CHECK(found.error.find("silence") != std::string::npos);
    CHECK(f.catalog->find_model("mute")->voices.empty());
    CHECK(code_of([&] { f.say("Hello.", "mute"); }) == ErrorCode::NotFound);
    // The other models are what they were.
    CHECK(drain(*f.say("Hello.")).error == ErrorCode::Ok);

    // It can be tried again: with a newer engine, another backend, a recording that was missing.
    {
        std::lock_guard lock(f.state->mutex);
        f.state->families["fake_mute"].silent = false;
    }
    f.service->prepare_model("mute");
    found = prepared(f, "mute");
    CHECK(found.state == Preparation::State::Ready);
    CHECK(drain(*f.say("Hello.", "mute")).error == ErrorCode::Ok);

    CHECK(code_of([&] { f.service->prepare_model("ghost"); }) == ErrorCode::ModelNotInstalled);
    CHECK(code_of([&] { f.service->prepare_model("no-such-model"); }) == ErrorCode::NotFound);
}

TEST_CASE("preparing: a model that clones and finds no recording says that is what it lacks") {
    FakeFamily family;
    family.clones = true;
    family.own_voice = false;
    Fixture f({}, generated("clone", "fake_clone", R"("capabilities": {"voice_cloning": true})"), {"clone/a.gguf"});
    {
        std::lock_guard lock(f.state->mutex);
        f.state->families["fake_clone"] = family;
    }
    f.service->prepare_model("clone");
    const Preparation found = prepared(f, "clone");
    REQUIRE(found.state == Preparation::State::Failed);
    CHECK_FALSE(found.error.empty());
    try {
        f.say("Hello.", "clone");
        FAIL("a model with no voice was spoken with");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::NotFound);
    }
}

TEST_CASE("preparing: it is done by itself when a download ends, and when a model is found installed") {
    Sha256 digest;
    digest.update("gguf-weights", 12);
    const std::string model = R"(, {"id": "fresh", "family": "fake_fresh", "entry": "fresh/a.gguf", "verified": false,
        "download": {"repo": "org/fresh", "revision": "r1", "files": [
          {"repo_path": "a.gguf", "path": "fresh/a.gguf", "size": 12, "sha256": ")" + digest.hex() + R"("}]}})";
    Fixture f({}, model + generated("found", "fake_found", ""), {"found/a.gguf"}, true);
    f.downloads->files["https://models.test/org/fresh/resolve/r1/a.gguf"] = "gguf-weights";

    // Installed and never prepared: the service does it when it starts.
    CHECK(prepared(f, "found").state == Preparation::State::Ready);
    // The models this project tried are not: what the catalog says of them is known to work.
    CHECK(f.catalog->find_model("alpha")->preparation.state == Preparation::State::None);

    CHECK(f.catalog->find_model("fresh")->voices.empty());
    f.service->downloads().start("fresh");
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!f.catalog->find_model("fresh")->installed && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
    }
    REQUIRE(f.catalog->find_model("fresh")->installed);
    const Preparation found = prepared(f, "fresh");
    CHECK(found.state == Preparation::State::Ready);
    CHECK(found.voice_mode == "default");
    CHECK(voice_ids(*f.catalog->find_model("fresh")) == std::vector<std::string>{"default"});
    CHECK(drain(*f.say("Hello.", "fresh")).error == ErrorCode::Ok);

    // Deleting the model forgets what was found out about it.
    f.service->remove_model("fresh");
    CHECK(f.catalog->find_model("fresh")->preparation.state == Preparation::State::None);
}

TEST_CASE("preparing in another process: the processor is tried when the graphics card ends it") {
    struct Seen {
        std::mutex mutex;
        std::vector<std::pair<std::string, std::string>> jobs;  // model, backend
    };
    const auto seen = std::make_shared<Seen>();
    ServiceConfig config;
    config.backend = "gpu";
    config.prepare_elsewhere = [seen](const PrepareJob & job) {
        {
            std::lock_guard lock(seen->mutex);
            seen->jobs.emplace_back(job.model, job.backend);
        }
        PrepareOutcome outcome;
        if (job.model == "dead") {
            outcome.problem = "the engine stopped the program (3)";
            return outcome;
        }
        if (job.model == "gen" && job.backend != "cpu") {
            outcome.problem = "the engine stopped the program (3)";
            return outcome;
        }
        outcome.ended = true;
        outcome.found.state = Preparation::State::Ready;
        outcome.found.backend = job.backend;
        outcome.found.voice_mode = "default";
        outcome.found.sample_rate = 16000;
        outcome.found.channels = 1;
        return outcome;
    };
    Fixture f(config, generated("gen", "fake_gen", "") + generated("dead", "fake_dead", ""), {"gen/a.gguf", "dead/a.gguf"}, true);

    const Preparation found = prepared(f, "gen");
    REQUIRE(found.state == Preparation::State::Ready);
    CHECK(found.backend == "cpu");
    CHECK(found.asked_backend == "gpu");
    CHECK(found.engine == "0");
    CHECK(found.revision == "r1");

    // The one that ends the program on the processor too is said so, and the service is here to say it.
    const Preparation dead = prepared(f, "dead");
    REQUIRE(dead.state == Preparation::State::Failed);
    CHECK(dead.error.find("the engine stopped the program (3)") != std::string::npos);

    // With the service set to a graphics card, the models this project tried are tried on it too.
    CHECK(prepared(f, "alpha").backend == "gpu");
    CHECK(prepared(f, "beta").backend == "gpu");
    {
        std::lock_guard lock(seen->mutex);
        const auto asked = [&](const char * model, const char * backend) {
            return std::count(seen->jobs.begin(), seen->jobs.end(), std::make_pair(std::string(model), std::string(backend)));
        };
        CHECK(asked("gen", "gpu") == 1);
        CHECK(asked("gen", "cpu") == 1);
        CHECK(asked("dead", "gpu") == 1);
        CHECK(asked("dead", "cpu") == 1);
        CHECK(asked("alpha", "gpu") == 1);
        CHECK(asked("alpha", "cpu") == 0);
    }
    // Nothing was loaded in this process to find any of that out.
    CHECK(f.state->load_count() == 0);

    // What was found is what the model is loaded with: the processor for the one, the card for the other.
    CHECK(drain(*f.say("Hello.", "gen")).stats.backend == "cpu");
    CHECK(drain(*f.say("Hello.", "alpha")).stats.backend == "gpu");
}

TEST_CASE("preparing: what was found is kept between runs, for the same files, engine and program") {
    TempDir state;
    ServiceConfig config;
    config.state_dir = state.path;
    const std::filesystem::path file = state.path / "prepared.json";
    {
        Fixture f(config, generated("gen", "fake_gen", ""), {"gen/a.gguf"}, true);
        REQUIRE(prepared(f, "gen").state == Preparation::State::Ready);
        // Written before the catalog says so? The file is there by the time anybody can ask.
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!std::filesystem::exists(file) && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(5ms);
        REQUIRE(load_preparations(file).count("gen") == 1);
    }
    {
        // The same model in the next run: known at once, and the engine is not asked again.
        Fixture f(config, generated("gen", "fake_gen", ""), {"gen/a.gguf"}, true);
        CHECK(f.catalog->find_model("gen")->preparation.state == Preparation::State::Ready);
        std::this_thread::sleep_for(50ms);
        CHECK(f.state->load_count() == 0);
    }
    {
        // Other files under the same name: what was found says nothing of them.
        Fixture f(config, generated("gen", "fake_gen", "", "r2"), {"gen/a.gguf"}, true);
        CHECK(prepared(f, "gen").revision == "r2");
        CHECK(f.state->load_count() >= 1);
    }
    {
        // Found by another version of the program, whose catalog may have said other things.
        auto records = load_preparations(file);
        REQUIRE(records.count("gen") == 1);
        records["gen"].program = "0.0.1";
        save_preparations(file, records);
        Fixture f(config, generated("gen", "fake_gen", "", "r2"), {"gen/a.gguf"}, true);
        CHECK(prepared(f, "gen").program != "0.0.1");
        CHECK(f.state->load_count() >= 1);
    }
}

TEST_CASE("removing a model leaves the files another installed model also lists") {
    const std::string models = R"(, {"id": "one", "family": "fake_pair", "entry": "pair/one.gguf", "verified": false,
        "download": {"repo": "org/pair", "revision": "r1", "files": [
          {"repo_path": "one.gguf", "path": "pair/one.gguf", "size": 7, "sha256": "00"},
          {"repo_path": "codec.gguf", "path": "pair/codec.gguf", "size": 7, "sha256": "00"}]}},
       {"id": "two", "family": "fake_pair", "entry": "pair/two.gguf", "verified": false,
        "download": {"repo": "org/pair", "revision": "r1", "files": [
          {"repo_path": "two.gguf", "path": "pair/two.gguf", "size": 7, "sha256": "00"},
          {"repo_path": "codec.gguf", "path": "pair/codec.gguf", "size": 7, "sha256": "00"}]}})";
    Fixture f({}, models, {"pair/one.gguf", "pair/two.gguf", "pair/codec.gguf"});
    REQUIRE(f.catalog->find_model("one")->installed);
    REQUIRE(f.catalog->find_model("two")->installed);

    CHECK(f.service->remove_model("one") == 7);
    CHECK_FALSE(std::filesystem::exists(f.root / "pair" / "one.gguf"));
    CHECK(std::filesystem::exists(f.root / "pair" / "codec.gguf"));
    CHECK_FALSE(f.catalog->find_model("one")->installed);
    CHECK(f.catalog->find_model("two")->installed);

    // The last of them takes the shared file, and the folder, with it.
    CHECK(f.service->remove_model("two") == 14);
    CHECK_FALSE(std::filesystem::exists(f.root / "pair"));
}

TEST_CASE("WAV files are read as recorders and editors write them") {
    TempDir dir;
    const auto file = dir.path / "tone.wav";

    write_tone(file, 22050, 2);
    audio::WavAudio wav = audio::read_wav_file(file);
    CHECK(wav.sample_rate == 22050);
    CHECK(wav.channels == 2);
    REQUIRE(wav.samples.size() == 22050);
    CHECK(wav.samples[0] == doctest::Approx(0.0f));
    float peak = 0;
    for (const float sample : wav.samples) peak = std::max(peak, std::fabs(sample));
    CHECK(peak == doctest::Approx(12000.0 / 32768.0).epsilon(0.01));

    // Longer than it is asked to take, not a WAV file, not there.
    CHECK(code_of([&] { audio::read_wav_file(file, 0.25); }) == ErrorCode::InvalidArgument);
    std::ofstream(dir.path / "text.wav") << "this is not a recording";
    CHECK(code_of([&] { audio::read_wav_file(dir.path / "text.wav"); }) == ErrorCode::InvalidArgument);
    CHECK(code_of([&] { audio::read_wav_file(dir.path / "nowhere.wav"); }) == ErrorCode::IoError);

    // 32-bit float, with a chunk before the format that a reader has to step over.
    const auto put32 = [](std::string & out, uint32_t value) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
    };
    const auto put16 = [](std::string & out, uint16_t value) {
        out.push_back(static_cast<char>(value & 0xFF));
        out.push_back(static_cast<char>(value >> 8));
    };
    const std::vector<float> values{0.0f, 0.5f, -0.5f, 1.0f};
    std::string body = "WAVE";
    body += "LIST";
    put32(body, 3);
    body += "abc";
    body.push_back('\0');  // chunks are padded to an even length
    body += "fmt ";
    put32(body, 16);
    put16(body, 3);  // IEEE float
    put16(body, 1);
    put32(body, 8000);
    put32(body, 8000 * 4);
    put16(body, 4);
    put16(body, 32);
    body += "data";
    put32(body, static_cast<uint32_t>(values.size() * 4));
    body.append(reinterpret_cast<const char *>(values.data()), values.size() * 4);
    std::string whole = "RIFF";
    put32(whole, static_cast<uint32_t>(body.size()));
    whole += body;
    std::ofstream(dir.path / "float.wav", std::ios::binary) << whole;
    wav = audio::read_wav_file(dir.path / "float.wav");
    CHECK(wav.sample_rate == 8000);
    CHECK(wav.channels == 1);
    CHECK(wav.samples == values);
}

TEST_CASE("voice store: a recording is added with its words and what is known of it, replaced, and taken away") {
    TempDir dir;
    const std::filesystem::path folder = dir.path / "voices";  // made when the first recording is added
    std::vector<int16_t> samples;
    for (int i = 0; i < 24000 * 3; ++i) {
        samples.push_back(static_cast<int16_t>(9000.0 * std::sin(2.0 * 3.14159265358979 * 180.0 * i / 24000)));
    }

    NewVoice voice;
    voice.id = "abuela-ana";
    voice.name = "Abuela Ana";
    voice.language = "es-ES";
    voice.gender = "female";
    voice.text = "  Hola,\nesta es mi voz.  ";
    voice.consent = "2026-12-29T16:20:00Z";
    const ReferenceVoice added = add_voice(folder, voice, 24000, 1, samples);
    CHECK(added.id == "abuela-ana");
    CHECK(added.text == "Hola, esta es mi voz.");  // one line: prompt_text has a line for each recording
    CHECK(added.audio == folder / "abuela-ana.wav");

    std::vector<ReferenceVoice> read = read_voice_folder(folder, false);
    REQUIRE(read.size() == 1);
    CHECK(read[0].id == "abuela-ana");
    CHECK(read[0].name == "Abuela Ana");
    CHECK(read[0].language == "es-ES");
    CHECK(read[0].gender == "female");
    CHECK(read[0].text == "Hola, esta es mi voz.");
    const audio::WavAudio sound = audio::read_wav_file(read[0].audio);
    CHECK(sound.sample_rate == 24000);
    CHECK(sound.channels == 1);
    CHECK(sound.samples.size() == samples.size());
    // That the person said the voice was theirs to copy is kept with it.
    std::stringstream about;
    about << std::ifstream(folder / "abuela-ana.json").rdbuf();
    CHECK(about.str().find("\"consent\": \"2026-12-29T16:20:00Z\"") != std::string::npos);
    // Nothing half written is left behind.
    for (const auto & entry : std::filesystem::directory_iterator(folder)) CHECK(entry.path().extension() != ".part");

    // A second one, with no words: it has no line. The lines of the others stay.
    NewVoice plain;
    plain.id = "plain";
    add_voice(folder, plain, 24000, 1, samples);
    // The first again, with other words: replaced, not listed twice.
    voice.text = "Otra frase.";
    voice.name = "Ana";
    add_voice(folder, voice, 24000, 1, samples);
    read = read_voice_folder(folder, false);
    REQUIRE(read.size() == 2);
    CHECK(read[0].name == "Ana");
    CHECK(read[0].text == "Otra frase.");
    CHECK(read[1].id == "plain");
    CHECK(read[1].name == "plain");
    CHECK(read[1].text.empty());
    std::stringstream words;
    words << std::ifstream(folder / "prompt_text").rdbuf();
    CHECK(words.str() == "abuela-ana|Otra frase.\n");

    // What cannot be a voice is refused, and nothing of it is written.
    for (const char * id : {"", "a/b", "a+b", "mix(1)", ".hidden", "a|b", "what?", "ends.", " space", "c:d"}) {
        NewVoice bad;
        bad.id = id;
        CHECK_FALSE(usable_voice_id(id));
        CHECK_THROWS_AS(add_voice(folder, bad, 24000, 1, samples), Error);
    }
    CHECK(usable_voice_id("Abuela Ana"));
    CHECK(usable_voice_id("voz-2"));
    NewVoice brief;
    brief.id = "brief";
    CHECK_THROWS_AS(add_voice(folder, brief, 24000, 1, std::span<const int16_t>(samples.data(), 24000)), Error);
    std::vector<int16_t> endless(static_cast<size_t>(8000 * 40), int16_t{100});
    CHECK_THROWS_AS(add_voice(folder, brief, 8000, 1, endless), Error);
    CHECK(read_voice_folder(folder, false).size() == 2);

    // Taking one away takes its sound, its description and its line.
    CHECK(remove_voice(folder, "abuela-ana"));
    CHECK_FALSE(remove_voice(folder, "abuela-ana"));
    CHECK_FALSE(remove_voice(folder, "../plain"));
    CHECK_FALSE(std::filesystem::exists(folder / "abuela-ana.wav"));
    CHECK_FALSE(std::filesystem::exists(folder / "abuela-ana.json"));
    CHECK_FALSE(std::filesystem::exists(folder / "prompt_text"));  // no words are left to keep
    read = read_voice_folder(folder, false);
    REQUIRE(read.size() == 1);
    CHECK(read[0].id == "plain");
}
