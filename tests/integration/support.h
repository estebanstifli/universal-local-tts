#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "utts/core/audio/pcm.h"
#include "utts/core/config.h"
#include "utts/core/models/catalog.h"
#include "utts/core/platform/platform.h"
#include "utts/core/service/tts_service.h"

namespace utts::test {

// UTTS_TEST_MODELS_DIR in the environment, then the directory given to CMake, then the user's own
// models directory, which is where scripts/fetch_model.py puts them.
inline std::filesystem::path models_dir() {
    if (const char * env = std::getenv("UTTS_TEST_MODELS_DIR"); env && *env) return platform::path_from_utf8(env);
    if (const std::string configured = UTTS_DEFAULT_TEST_MODELS_DIR; !configured.empty()) {
        return platform::path_from_utf8(configured);
    }
    return default_models_dir();
}

// The backend the models are asked to run on: UTTS_TEST_BACKEND, the CPU without it. A graphics
// card is never assumed; a run on one is asked for, with an engine library built for it.
inline std::string backend() {
    if (const char * env = std::getenv("UTTS_TEST_BACKEND"); env && *env) return env;
    return "cpu";
}

// What a model should then report it ran on. The service loads a model on the CPU when the
// catalog does not list the backend for it; anything else that ends on the CPU is a failure.
inline std::string backend_for(const ModelInfo & model) {
    const std::string wanted = backend();
    if (model.backends.empty() || std::find(model.backends.begin(), model.backends.end(), wanted) != model.backends.end()) {
        return wanted;
    }
    return "cpu";
}

// The configuration the tests start from: models stay loaded until a test unloads them.
inline ServiceConfig config() {
    ServiceConfig config;
    config.idle_unload_seconds = 0;
    config.backend = backend();
    // On a graphics card the service tries every installed model there when it starts, which
    // the tests that count loads would have to count too.
    config.auto_prepare = false;
    return config;
}

inline std::shared_ptr<Catalog> load_catalog() {
    auto catalog = Catalog::from_file(platform::path_from_utf8(UTTS_SOURCE_CATALOG));
    catalog->set_model_roots({models_dir()});
    return catalog;
}

inline bool models_available() {
    static const bool available = [] {
        if (models_dir().empty()) return false;
        try {
            const auto catalog = load_catalog();
            const auto model = catalog->find_model(catalog->default_model());
            return model && model->installed;
        } catch (...) {
            return false;
        }
    }();
    return available;
}

struct Spoken {
    std::vector<int16_t> pcm;
    std::vector<SegmentInfo> segments;
    AudioFormat format;
    SynthesisStats stats;
    ErrorCode error = ErrorCode::Ok;
    std::string message;
    bool finished = false;

    double seconds() const { return format.sample_rate > 0 ? static_cast<double>(pcm.size()) / format.sample_rate : 0; }
    // Root mean square on a 0..1 scale. Speech sits well above 0.01; silence is ~0.
    double rms() const {
        if (pcm.empty()) return 0;
        double sum = 0;
        for (const int16_t sample : pcm) sum += static_cast<double>(sample) * sample;
        return std::sqrt(sum / static_cast<double>(pcm.size())) / 32768.0;
    }
    // Fraction of samples at full scale; a clipped or garbage signal has many.
    double clipped_fraction() const {
        if (pcm.empty()) return 0;
        size_t clipped = 0;
        for (const int16_t sample : pcm) clipped += (sample >= 32700 || sample <= -32700) ? 1 : 0;
        return static_cast<double>(clipped) / static_cast<double>(pcm.size());
    }
};

inline Spoken collect(SynthesisJob & job, std::chrono::milliseconds per_item = std::chrono::minutes(2)) {
    Spoken out;
    SynthesisJob::Item item;
    while (job.next(item, per_item)) {
        switch (item.kind) {
            case SynthesisJob::Kind::Start: out.format = item.format; break;
            case SynthesisJob::Kind::Segment: out.segments.push_back(item.segment); break;
            case SynthesisJob::Kind::Audio: out.pcm.insert(out.pcm.end(), item.pcm.begin(), item.pcm.end()); break;
            case SynthesisJob::Kind::End:
                out.stats = item.stats;
                out.finished = true;
                return out;
            case SynthesisJob::Kind::Error:
                out.error = item.code;
                out.message = item.message;
                out.finished = true;
                return out;
        }
    }
    return out;
}

// Where integration tests leave their WAV files so a person can listen to them.
inline std::filesystem::path output_dir() {
    const auto dir = platform::executable_dir() / "test-output";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

inline void save(const Spoken & spoken, const std::string & name) {
    if (spoken.pcm.empty()) return;
    audio::write_wav_file(output_dir() / (name + ".wav"), spoken.format, spoken.pcm);
}

}  // namespace utts::test
