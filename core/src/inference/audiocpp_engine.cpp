#include "utts/core/inference/engine.h"

#include <audiocpp.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

#include "utts/core/error.h"
#include "utts/core/log.h"
#include "utts/core/platform/platform.h"

namespace utts {

namespace {

[[noreturn]] void throw_engine(ErrorCode code, const std::string & what, audiocpp_status status) {
    const char * detail = audiocpp_last_error();
    std::string message = what + ": " + audiocpp_status_string(status);
    if (detail && *detail) {
        message += " (";
        message += detail;
        message += ")";
    }
    throw Error(status == AUDIOCPP_ERR_OUT_OF_MEMORY ? ErrorCode::OutOfMemory : code, message);
}

struct OptionsDeleter {
    void operator()(audiocpp_options * p) const { audiocpp_options_free(p); }
};
struct RequestDeleter {
    void operator()(audiocpp_request * p) const { audiocpp_request_free(p); }
};
struct ResultDeleter {
    void operator()(audiocpp_result * p) const { audiocpp_result_free(p); }
};

std::unique_ptr<audiocpp_options, OptionsDeleter> make_options(const std::map<std::string, std::string> & values) {
    if (values.empty()) return nullptr;
    std::unique_ptr<audiocpp_options, OptionsDeleter> options(audiocpp_options_create());
    if (!options) throw Error(ErrorCode::OutOfMemory, "audiocpp_options_create failed");
    for (const auto & [key, value] : values) {
        const audiocpp_status status = audiocpp_options_set(options.get(), key.c_str(), value.c_str());
        if (status != AUDIOCPP_OK) throw_engine(ErrorCode::InvalidArgument, "invalid engine option '" + key + "'", status);
    }
    return options;
}

std::string format_float(float value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.4g", static_cast<double>(value));
    return buffer;
}

void log_bridge(audiocpp_log_level level, const char * text, void *) {
    if (!text || !*text) return;
    std::string line(text);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
    if (line.empty()) return;
    switch (level) {
        case AUDIOCPP_LOG_LEVEL_ERROR: log::error("[engine] ", line); break;
        case AUDIOCPP_LOG_LEVEL_WARN: log::warn("[engine] ", line); break;
        default: log::debug("[engine] ", line); break;
    }
}

// ggml can replay a compute graph it has met twice through CUDA's own "graph" calls, and audio.cpp
// builds with that turned on. On the one card this has been run on, an RTX 3070, five of thirteen
// processes that synthesized thirty to sixty texts in a row died inside NVIDIA's driver, called
// from ggml's capture of such a graph; with it off, none of thirty did. Off, the models are as
// fast or up to a third slower, which on a graphics card still leaves them many times faster than
// real time, and the process holds less memory. BENCHMARKS.md has the figures. A service that
// stays up is worth more than that.
//
// The environment variable is ggml's own switch and the only one there is at run time. ggml reads
// it once, the first time a graph is computed, so it has to be in place before any model is
// loaded. UTTS_CUDA_GRAPHS=1 leaves the engine library as it was built.
void turn_cuda_graphs_off() {
    static std::once_flag once;
    std::call_once(once, [] {
        const char * keep = std::getenv("UTTS_CUDA_GRAPHS");
        if (keep && std::string(keep) == "1") {
            log::info("UTTS_CUDA_GRAPHS=1: ggml's CUDA graphs are left as the engine library has them");
            return;
        }
        platform::set_environment_for_libraries("GGML_CUDA_DISABLE_GRAPHS", "1");
    });
}

class AudioCppSession final : public IEngineSession {
public:
    AudioCppSession(audiocpp_session * session, bool accepts_speed, bool accepts_speaking_rate)
        : session_(session), accepts_speed_(accepts_speed), accepts_speaking_rate_(accepts_speaking_rate) {
        const char * backend = nullptr;
        if (audiocpp_session_backend(session_, &backend, nullptr, nullptr, nullptr) == AUDIOCPP_OK && backend) {
            backend_ = backend;
        }
    }
    ~AudioCppSession() override { audiocpp_session_free(session_); }

    EngineAudio synthesize(const EngineRequest & input) override {
        std::unique_ptr<audiocpp_request, RequestDeleter> request(audiocpp_request_create());
        if (!request) throw Error(ErrorCode::OutOfMemory, "audiocpp_request_create failed");

        check(audiocpp_request_set_text(request.get(), input.text.c_str(),
                                        input.language.empty() ? nullptr : input.language.c_str()),
              "set text");
        if (!input.voice.empty()) {
            check(audiocpp_request_set_voice_id(request.get(), input.voice.c_str()), "set voice");
        }
        if (input.voice_audio && !input.voice_audio->samples.empty()) {
            const EngineAudio & voice = *input.voice_audio;
            const int channels = std::max(voice.channels, 1);
            check(audiocpp_request_set_voice_audio(request.get(), voice.samples.data(), voice.samples.size() / static_cast<size_t>(channels),
                                                   voice.sample_rate, channels),
                  "set the recording of the voice");
        }
        // Mirrors audiocpp_server: a model that declares `speed` takes the option, one that
        // declares `speaking_rate` takes that spelling, and both get the style condition.
        if (supports_native_speed() && input.speed != 1.0f) {
            const std::string rate = format_float(input.speed);
            check(audiocpp_request_set_option(request.get(), accepts_speed_ ? "speed" : "speaking_rate", rate.c_str()),
                  "set speed");
            check(audiocpp_request_set_speaking_rate(request.get(), input.speed), "set speaking rate");
        }
        if (input.seed) {
            check(audiocpp_request_set_option(request.get(), "seed", std::to_string(*input.seed).c_str()), "set seed");
        }
        for (const auto & [key, value] : input.options) {
            check(audiocpp_request_set_option(request.get(), key.c_str(), value.c_str()), "set option '" + key + "'");
        }

        audiocpp_result * raw = nullptr;
        const audiocpp_status status = audiocpp_session_run(session_, request.get(), &raw);
        std::unique_ptr<audiocpp_result, ResultDeleter> result(raw);
        if (status != AUDIOCPP_OK) throw_engine(ErrorCode::EngineError, "synthesis failed", status);

        const float * samples = nullptr;
        size_t frames = 0;
        int sample_rate = 0;
        int channels = 0;
        const audiocpp_status audio_status = audiocpp_result_audio(result.get(), &samples, &frames, &sample_rate, &channels);
        if (audio_status != AUDIOCPP_OK) throw_engine(ErrorCode::EngineError, "engine produced no audio", audio_status);

        EngineAudio audio;
        audio.sample_rate = sample_rate;
        audio.channels = std::max(channels, 1);
        audio.samples.assign(samples, samples + frames * static_cast<size_t>(audio.channels));
        return audio;
    }

    std::string backend() const override { return backend_; }
    bool supports_native_speed() const override { return accepts_speed_ || accepts_speaking_rate_; }

private:
    static void check(audiocpp_status status, const std::string & what) {
        if (status != AUDIOCPP_OK) throw_engine(ErrorCode::InvalidArgument, "engine request: " + what, status);
    }

    audiocpp_session * session_;
    bool accepts_speed_;
    bool accepts_speaking_rate_;
    std::string backend_ = "cpu";
};

class AudioCppModel final : public IEngineModel {
public:
    explicit AudioCppModel(audiocpp_model * model) : model_(model) {
        const size_t count = audiocpp_model_option_count(model_, AUDIOCPP_OPTION_SCOPE_REQUEST);
        for (size_t i = 0; i < count; ++i) {
            const char * name = nullptr;
            if (audiocpp_model_option(model_, AUDIOCPP_OPTION_SCOPE_REQUEST, i, &name, nullptr, nullptr, nullptr,
                                      nullptr, nullptr, nullptr) != AUDIOCPP_OK || !name) {
                continue;
            }
            const std::string option(name);
            if (option == "speed") accepts_speed_ = true;
            else if (option == "speaking_rate") accepts_speaking_rate_ = true;
        }
    }
    ~AudioCppModel() override { audiocpp_model_free(model_); }

    std::string family() const override { return audiocpp_model_family(model_); }

    std::vector<std::string> languages() const override {
        std::vector<std::string> languages;
        const size_t count = audiocpp_model_language_count(model_);
        for (size_t i = 0; i < count; ++i) {
            const char * language = nullptr;
            if (audiocpp_model_language(model_, i, &language) == AUDIOCPP_OK && language) languages.emplace_back(language);
        }
        return languages;
    }

    bool supports(const std::string & task) const override {
        return audiocpp_model_supports(model_, task.c_str(), "offline") != 0;
    }

    bool takes_voice_audio() const override { return audiocpp_model_supports_speaker_reference(model_) != 0; }

    std::unique_ptr<IEngineSession> create_session(const EngineSessionSpec & spec) override {
        const std::string task = spec.task.empty() ? "tts" : spec.task;
        if (!audiocpp_model_supports(model_, task.c_str(), "offline")) {
            throw Error(ErrorCode::Unsupported, "model family '" + family() + "' does not do '" + task + "' one request at a time");
        }
        audiocpp_backend_config backend{};
        backend.backend = spec.backend.c_str();
        backend.device = spec.device;
        backend.threads = std::max(spec.threads, 1);
        const auto options = make_options(spec.session_options);
        audiocpp_session * session = nullptr;
        const audiocpp_status status = audiocpp_session_create(model_, task.c_str(), "offline", &backend, options.get(), &session);
        if (status != AUDIOCPP_OK) {
            throw_engine(ErrorCode::ModelLoadFailed, "cannot create a '" + spec.backend + "' session", status);
        }
        return std::make_unique<AudioCppSession>(session, accepts_speed_, accepts_speaking_rate_);
    }

private:
    audiocpp_model * model_;
    bool accepts_speed_ = false;
    bool accepts_speaking_rate_ = false;
};

class AudioCppEngine final : public IEngine {
public:
    AudioCppEngine() {
        const uint32_t abi = audiocpp_abi_version();
        if ((abi >> 16) != AUDIOCPP_ABI_VERSION_MAJOR) {
            throw Error(ErrorCode::Internal, "audio.cpp library ABI major " + std::to_string(abi >> 16) +
                                             " does not match the headers this build used");
        }
        // audiocpp_session_backend arrived in ABI 0.6; everything else used here is older.
        if ((abi & 0xFFFF) < 0x0600) {
            throw Error(ErrorCode::Internal, "audio.cpp library is too old: ABI 0.6 or newer is required");
        }
        turn_cuda_graphs_off();
        audiocpp_log_set(&log_bridge, nullptr);
        const audiocpp_status status = audiocpp_registry_create(nullptr, &registry_);
        if (status != AUDIOCPP_OK) throw_engine(ErrorCode::Internal, "cannot create the audio.cpp registry", status);
    }
    ~AudioCppEngine() override {
        audiocpp_registry_free(registry_);
        audiocpp_log_set(nullptr, nullptr);
    }

    std::string name() const override { return "audio.cpp"; }

    std::string version() const override {
        const uint32_t abi = audiocpp_abi_version();
        return std::string(audiocpp_build_version()) + " (ABI " + std::to_string(abi >> 16) + "." +
               std::to_string((abi >> 8) & 0xFF) + "." + std::to_string(abi & 0xFF) + ")";
    }

    std::vector<std::string> families() const override {
        std::vector<std::string> families;
        const size_t count = audiocpp_registry_family_count(registry_);
        for (size_t i = 0; i < count; ++i) {
            const char * family = nullptr;
            if (audiocpp_registry_family(registry_, i, &family) == AUDIOCPP_OK && family) families.emplace_back(family);
        }
        return families;
    }

    std::unique_ptr<IEngineModel> load_model(const EngineModelSpec & spec) override {
        audiocpp_model_config config{};
        config.family_hint = spec.family.empty() ? nullptr : spec.family.c_str();
        const auto options = make_options(spec.load_options);
        // The engine reads the path in the code page of the process, which is not UTF-8 everywhere.
        const std::string path = platform::path_for_narrow_api(spec.path);
        audiocpp_model * model = nullptr;
        const audiocpp_status status = audiocpp_model_load(registry_, path.c_str(), &config, options.get(), &model);
        if (status != AUDIOCPP_OK) {
            throw_engine(ErrorCode::ModelLoadFailed, "cannot load model '" + platform::utf8_from_path(spec.path) + "'", status);
        }
        return std::make_unique<AudioCppModel>(model);
    }

private:
    audiocpp_registry * registry_ = nullptr;
};

}  // namespace

std::unique_ptr<IEngine> make_audiocpp_engine() { return std::make_unique<AudioCppEngine>(); }

}  // namespace utts
