#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "service_fixture.h"
#include "utts/core/service/check.h"

using namespace utts;
using namespace utts::test;
using namespace std::chrono_literals;

namespace {

CheckResult measured(const std::string & backend, int device, int threads, double synth_ms, double audio_ms = 10000) {
    CheckResult result;
    result.target.backend = backend;
    result.target.device = device;
    result.target.threads = threads;
    result.backend = backend;
    result.synth_ms = synth_ms;
    result.audio_ms = audio_ms;
    return result;
}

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

CheckReport wait_for_check(TtsService & service) {
    eventually([&] { return service.check_report().state != CheckReport::State::Running; }, 20s);
    return service.check_report();
}

}  // namespace

TEST_CASE("check: the fastest result, with the processor preferred when a card is not much faster") {
    CHECK(fastest({}) == -1);
    // Nothing spoke.
    CheckResult refused = measured("vulkan", 0, 8, 0);
    refused.error = "no";
    CHECK(fastest({refused}) == -1);
    CHECK_FALSE(refused.ok());
    CHECK(refused.rtf() == 0);

    // A card that is clearly faster.
    CHECK(fastest({measured("cpu", 0, 8, 5000), measured("vulkan", 1, 8, 1000)}) == 1);
    // One that is a tenth faster is not worth its driver.
    CHECK(fastest({measured("cpu", 0, 8, 5000), measured("vulkan", 1, 8, 4500)}) == 0);
    // Exactly a fifth: taken.
    CHECK(fastest({measured("cpu", 0, 8, 5000), measured("vulkan", 1, 8, 4000)}) == 1);
    // The graphics of the processor, slower than the processor: what the report from a laptop
    // with both kinds of card was about.
    CHECK(fastest({measured("cpu", 0, 8, 6000), measured("vulkan", 0, 8, 30000), measured("vulkan", 1, 8, 9000)}) == 0);
    // Only a card spoke.
    CheckResult broken = measured("cpu", 0, 8, 0);
    broken.error = "out of memory";
    CHECK(fastest({broken, measured("vulkan", 0, 8, 9000)}) == 1);
    // Two cards: the faster of them.
    CHECK(fastest({measured("cpu", 0, 8, 9000), measured("vulkan", 0, 8, 2000), measured("vulkan", 1, 8, 1000)}) == 2);

    // Half the threads has to be a twentieth faster to replace the service's own number.
    CHECK(fastest({measured("cpu", 0, 8, 5000), measured("cpu", 0, 4, 4900)}) == 0);
    CHECK(fastest({measured("cpu", 0, 8, 5000), measured("cpu", 0, 4, 4000)}) == 1);
}

TEST_CASE("check: what was measured and what was found are kept in files, and read back") {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("utts-check-" + platform::random_hex(6));
    std::filesystem::create_directories(dir);

    CheckResult one = measured("vulkan", 1, 6, 1234.5, 9876.5);
    one.target.name = "A card, with a comma and \"quotes\"";
    one.target.kind = "gpu";
    one.load_ms = 321;
    one.first_synth_ms = 900;
    one.first_audio_ms = 3000;
    one.memory_mb = 512;
    save_measurement(dir / "one.json", one);
    const CheckResult read = load_measurement(dir / "one.json");
    CHECK(read.target.same_as(one.target));
    CHECK(read.target.name == one.target.name);
    CHECK(read.target.kind == "gpu");
    CHECK(read.rtf() == doctest::Approx(one.rtf()));
    CHECK(read.load_ms == doctest::Approx(321));
    CHECK(read.first_synth_ms == doctest::Approx(900));
    CHECK(read.memory_mb == doctest::Approx(512));
    CHECK_THROWS_AS(load_measurement(dir / "missing.json"), Error);
    std::ofstream(dir / "broken.json") << "{ not json";
    CHECK_THROWS_AS(load_measurement(dir / "broken.json"), Error);

    CheckReport report;
    report.state = CheckReport::State::Done;
    report.model = "alpha";
    report.voice = "ann";
    report.at = "2026-12-31T10:00:00Z";
    report.engine = "fake 0";
    report.backend = "best";
    report.device = -1;
    report.threads = 0;
    report.results = {measured("cpu", 0, 8, 5000), one};
    report.current = 0;
    report.best = 1;
    save_check(dir / "check.json", report);
    const CheckReport kept = load_check(dir / "check.json");
    CHECK(kept.state == CheckReport::State::Done);
    CHECK(kept.model == "alpha");
    CHECK(kept.backend == "best");
    CHECK(kept.device == -1);
    REQUIRE(kept.results.size() == 2);
    CHECK(kept.best == 1);
    CHECK(kept.current == 0);
    CHECK(kept.results[1].target.name == one.target.name);
    // A check that did not end is not kept, and a file that is not one is no report.
    report.state = CheckReport::State::Cancelled;
    save_check(dir / "stopped.json", report);
    CHECK(load_check(dir / "stopped.json").state == CheckReport::State::None);
    CHECK(load_check(dir / "broken.json").state == CheckReport::State::None);
    CHECK(load_check(dir / "missing.json").state == CheckReport::State::None);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("check: the processor and every card of the engine are tried, each with the settings that name it") {
    ServiceConfig config;
    config.backend = "vulkan";
    config.threads = 8;
    std::vector<MeasureJob> asked;
    std::mutex mutex;
    // The other process, played by a function: the processor takes half the time its audio
    // lasts, the graphics of the processor five times it, and the card a tenth.
    config.measure_elsewhere = [&](const MeasureJob & job) {
        {
            std::lock_guard lock(mutex);
            asked.push_back(job);
        }
        MeasureOutcome outcome;
        outcome.ended = true;
        outcome.found.backend = job.target.backend;
        outcome.found.audio_ms = 10000;
        outcome.found.synth_ms = job.target.on_processor() ? (job.target.threads == 8 ? 5000 : 6000) : job.target.device == 0 ? 50000 : 1000;
        return outcome;
    };
    Fixture f(config, {}, {}, false, laptop_devices());
    CHECK(f.service->check_report().state == CheckReport::State::None);

    const CheckReport started = f.service->start_check();
    CHECK(started.state == CheckReport::State::Running);
    CHECK(started.model == "alpha");
    CHECK(started.steps == 4);
    const CheckReport report = wait_for_check(*f.service);
    REQUIRE(report.state == CheckReport::State::Done);
    REQUIRE(report.results.size() == 4);
    CHECK(report.results[0].target.on_processor());
    CHECK(report.results[0].target.threads == 8);
    CHECK(report.results[1].target.threads == 4);
    CHECK(report.results[2].target.backend == "vulkan");
    CHECK(report.results[2].target.device == 0);
    CHECK(report.results[2].target.kind == "igpu");
    CHECK(report.results[3].target.device == 1);
    CHECK(report.results[3].target.name == "NVIDIA GeForce RTX 3050 Laptop GPU");
    // The settings were "vulkan, whichever card": that is the card with memory of its own.
    CHECK(report.current == 3);
    CHECK(report.best == 3);
    CHECK_FALSE(report.at.empty());
    {
        std::lock_guard lock(mutex);
        REQUIRE(asked.size() == 4);
        CHECK(asked[0].model == "alpha");
        CHECK(asked[0].voice == "ann");
        CHECK(asked[3].target.device == 1);
        CHECK_FALSE(asked[0].model_dirs.empty());
    }
    // Nothing was loaded in this process for it.
    CHECK(f.state->load_count() == 0);
}

TEST_CASE("check: a card the engine stops the program on, and one it does not use, are told as such") {
    ServiceConfig config;
    // Named, and not left to the machine: with fewer than four, half of them is not tried.
    config.threads = 8;
    config.measure_elsewhere = [](const MeasureJob & job) {
        MeasureOutcome outcome;
        if (job.target.backend == "vulkan" && job.target.device == 0) {
            outcome.problem = "the engine stopped the program (0xC0000005)";
            return outcome;
        }
        outcome.ended = true;
        // The service falls back to the processor when a card fails: said, not passed off.
        outcome.found.backend = "cpu";
        outcome.found.audio_ms = 10000;
        outcome.found.synth_ms = 4000;
        return outcome;
    };
    Fixture f(config, {}, {}, false, laptop_devices());
    f.service->start_check("beta");
    const CheckReport report = wait_for_check(*f.service);
    REQUIRE(report.state == CheckReport::State::Done);
    REQUIRE(report.results.size() == 4);
    CHECK(report.model == "beta");
    CHECK(report.results[0].ok());
    CHECK_FALSE(report.results[2].ok());
    CHECK(report.results[2].error.find("0xC0000005") != std::string::npos);
    CHECK_FALSE(report.results[3].ok());
    CHECK(report.results[3].error.find("the processor instead") != std::string::npos);
    CHECK(report.best == 0);
    // The settings were the processor's.
    CHECK(report.current == 0);
}

TEST_CASE("check: without another process to measure in, it is done in this one and the settings are left as they were") {
    ServiceConfig config;
    config.threads = 2;
    Fixture f(config, {}, {}, false, laptop_devices());
    f.state->synth_delay = 20ms;
    f.service->start_check();
    const CheckReport report = wait_for_check(*f.service);
    REQUIRE(report.state == CheckReport::State::Done);
    // Two threads: half of them is not tried.
    REQUIRE(report.results.size() == 3);
    for (const CheckResult & result : report.results) {
        CHECK(result.ok());
        CHECK(result.backend == result.target.backend);
        CHECK(result.audio_ms > 0);
        CHECK(result.first_synth_ms >= 20);
    }
    {
        std::lock_guard lock(f.state->mutex);
        REQUIRE(f.state->sessions.size() == 3);
        CHECK(f.state->sessions[0].backend == "cpu");
        CHECK(f.state->sessions[0].threads == 2);
        CHECK(f.state->sessions[1].backend == "vulkan");
        CHECK(f.state->sessions[1].device == 0);
        CHECK(f.state->sessions[2].device == 1);
    }
    const ServiceConfig after = f.service->config();
    CHECK(after.backend == "cpu");
    CHECK(after.device == -1);
    CHECK(after.threads == 2);
    CHECK(f.service->loaded_models().empty());
    // And the service reads as before.
    const Drained out = drain(*f.say("Hello there."));
    CHECK(out.error == ErrorCode::Ok);
    CHECK(out.stats.backend == "cpu");
}

TEST_CASE("check: refused while a text is read or another check runs, and for a model that is not here") {
    ServiceConfig config;
    std::atomic<bool> release{false};
    config.measure_elsewhere = [&](const MeasureJob & job) {
        while (!release.load() && !job.cancelled()) std::this_thread::sleep_for(5ms);
        MeasureOutcome outcome;
        outcome.ended = true;
        outcome.found.backend = job.target.backend;
        outcome.found.audio_ms = 10000;
        outcome.found.synth_ms = 4000;
        return outcome;
    };
    Fixture f(config);
    CHECK_THROWS_AS(f.service->start_check("ghost"), Error);
    CHECK_THROWS_AS(f.service->start_check("no-such-model"), Error);
    CHECK(f.service->check_report().state == CheckReport::State::None);
    CHECK_FALSE(f.service->cancel_check());

    f.state->close_gate();
    const auto job = f.say("Something that is being read.");
    REQUIRE(f.state->wait_until_blocked());
    try {
        f.service->start_check();
        FAIL("a check started while a text was being read");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::Busy);
    }
    f.state->open_gate();
    REQUIRE(drain(*job).finished);

    f.service->start_check();
    try {
        f.service->start_check();
        FAIL("a second check started");
    } catch (const Error & e) {
        CHECK(e.code() == ErrorCode::Busy);
    }
    // Stopped by whoever asked for it.
    CHECK(f.service->cancel_check());
    const CheckReport stopped = wait_for_check(*f.service);
    CHECK(stopped.state == CheckReport::State::Cancelled);
    CHECK(stopped.error == "it was stopped");
    release.store(true);
}

TEST_CASE("check: it gives way to a text that somebody asks for") {
    ServiceConfig config;
    config.measure_elsewhere = [](const MeasureJob & job) {
        // As a process that takes long: until it is told to stop.
        const auto deadline = std::chrono::steady_clock::now() + 20s;
        while (!job.cancelled() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(5ms);
        return MeasureOutcome();
    };
    Fixture f(config);
    f.service->start_check();
    REQUIRE(eventually([&] { return f.service->check_report().state == CheckReport::State::Running; }));
    const Drained out = drain(*f.say("Hello there."));
    CHECK(out.finished);
    CHECK(out.error == ErrorCode::Ok);
    const CheckReport report = wait_for_check(*f.service);
    CHECK(report.state == CheckReport::State::Cancelled);
    CHECK(report.error.find("a text was read") != std::string::npos);
    // And another check can be made afterwards.
    CHECK(f.service->start_check().state == CheckReport::State::Running);
    CHECK(f.service->cancel_check());
}

TEST_CASE("check: what it found plans the first reading, and is kept for the next start of the service") {
    const std::filesystem::path state = std::filesystem::temp_directory_path() / ("utts-check-state-" + platform::random_hex(6));
    std::filesystem::create_directories(state);
    const std::string text = "One two three four five. Six seven. Eight nine. Ten eleven. Twelve.";
    ServiceConfig config;
    config.state_dir = state;
    // The model is slower than its audio on the processor, the only thing there is here.
    config.measure_elsewhere = [](const MeasureJob & job) {
        MeasureOutcome outcome;
        outcome.ended = true;
        outcome.found.backend = job.target.backend;
        outcome.found.audio_ms = 10000;
        outcome.found.synth_ms = 15000;
        return outcome;
    };
    {
        Fixture f(config);
        // Nothing known: planned for an engine that keeps up.
        CHECK(drain(*f.say(text)).segments.size() == 3);
    }
    {
        Fixture f(config);
        f.service->start_check();
        REQUIRE(wait_for_check(*f.service).state == CheckReport::State::Done);
        CHECK(std::filesystem::exists(state / "check.json"));
        // Known not to keep up, before the model has said a word in this service.
        CHECK(drain(*f.say(text)).segments.size() == 4);
        // Of the other model nothing was found out.
        CHECK(drain(*f.say(text, "beta")).segments.size() == 3);
    }
    {
        // Another run of the service: it has the report, and plans with it.
        Fixture f(config);
        const CheckReport kept = f.service->check_report();
        REQUIRE(kept.state == CheckReport::State::Done);
        CHECK(kept.model == "alpha");
        CHECK(drain(*f.say(text)).segments.size() == 4);
        // With other settings, what was measured is not what the model does now.
        // (A number of threads that is nobody's automatic one, nor half of it.)
        SettingsChange change;
        change.threads = 13;
        f.service->change_settings(change);
        CHECK(drain(*f.say(text)).segments.size() == 3);
    }
    std::error_code ec;
    std::filesystem::remove_all(state, ec);
}
