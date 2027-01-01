#pragma once

// Shared by the scheduler tests and the IPC/REST tests: a service built on the test-only engine,
// with a small catalog whose "installed" models are empty files in a temporary directory.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "fake_engine.h"
#include "fake_fetcher.h"
#include "utts/core/models/catalog.h"
#include "utts/core/models/sha256.h"
#include "utts/core/platform/platform.h"
#include "utts/core/service/tts_service.h"

namespace utts::test {

using Kind = SynthesisJob::Kind;

// A catalog with two installed models ("alpha", "beta") and one that is not ("ghost"), which
// can be downloaded from a server that only exists here: no test reaches the network.
struct Fixture {
    static constexpr const char * kGhostWeights = "ghost-weights";
    static constexpr const char * kGhostUrl = "https://models.test/org/ghost/resolve/r1/ghost.bin";

    std::filesystem::path root;
    std::shared_ptr<Catalog> catalog;
    std::shared_ptr<FakeEngineState> state = std::make_shared<FakeEngineState>();
    std::shared_ptr<FakeServer> downloads = std::make_shared<FakeServer>();
    std::unique_ptr<TtsService> service;

    // more_models: further entries for the catalog, as JSON text that starts with a comma; their
    // entry files are created when they are named in more_files.
    // auto_prepare: whether a model is prepared when its download ends, as the service does it.
    // Off unless a test is about that: preparing a model loads it and has it speak, which the
    // tests that count loads and requests would have to count too.
    // devices: what the engine says it can run on besides the processor. The service asks when
    // it starts, so they are given here.
    explicit Fixture(ServiceConfig config = {}, const std::string & more_models = {},
                     const std::vector<std::string> & more_files = {}, bool auto_prepare = false,
                     std::vector<EngineDevice> devices = {}) {
        state->devices = std::move(devices);
        root = std::filesystem::temp_directory_path() / ("utts-test-" + platform::random_hex(6));
        std::filesystem::create_directories(root);
        for (const char * name : {"alpha.bin", "beta.bin"}) std::ofstream(root / name) << "weights";
        for (const std::string & name : more_files) {
            std::filesystem::create_directories((root / name).parent_path());
            std::ofstream(root / name) << "weights";
        }
        Sha256 ghost_digest;
        ghost_digest.update(kGhostWeights, std::char_traits<char>::length(kGhostWeights));
        catalog = Catalog::from_text(std::string(R"({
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
             "voices": [{"id": "boo", "language": "en-US", "engine_language": "en-us"}],
             "download": {"repo": "org/ghost", "revision": "r1", "files": [
               {"repo_path": "ghost.bin", "path": "ghost.bin", "size": 13, "sha256": ")") +
                                     ghost_digest.hex() + R"("}]}})" + more_models + R"(
          ]})");
        catalog->set_model_roots({root});
        config.model_dirs = {root};
        // The models here take 40 characters at once; a test may still ask for a smaller opening.
        if (config.first_chunk_chars == ServiceConfig().first_chunk_chars) config.first_chunk_chars = 40;
        config.min_free_memory_mb = 0;  // the fake models need no memory
        config.download_base_url = "https://models.test";
        config.auto_prepare = auto_prepare;
        downloads->files[kGhostUrl] = kGhostWeights;
        service = std::make_unique<TtsService>(std::make_unique<FakeEngine>(state), catalog, config,
                                               std::make_unique<FakeFetcher>(downloads));
    }
    ~Fixture() {
        downloads->open_gate();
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

inline Drained drain(SynthesisJob & job, std::chrono::milliseconds per_item = std::chrono::seconds(5)) {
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
inline const std::string kThreeSentences =
    "The first sentence is here. The second sentence is here. The third sentence is here.";

// Polls a condition that another thread makes true. Test-only.
template <typename Predicate>
bool eventually(Predicate && predicate, std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return predicate();
}

}  // namespace utts::test
