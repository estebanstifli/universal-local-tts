#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace utts {

// Abstraction over the inference runtime. The production implementation is AudioCppEngine, which
// drives audio.cpp through its C ABI. The scheduler and services only see these interfaces, which
// is what lets unit tests run without model weights.
//
// Threading contract: a model and its sessions are used from one thread at a time. The scheduler's
// inference thread is the only caller in the service.

struct EngineModelSpec {
    std::filesystem::path path;                       // GGUF file or package directory
    std::string family;                               // audio.cpp family, e.g. "kokoro_tts"
    std::map<std::string, std::string> load_options;  // audio.cpp --load-option
};

struct EngineSessionSpec {
    std::string backend = "cpu";  // cpu, cuda, vulkan, metal, hip, best
    int device = 0;
    int threads = 4;
    std::map<std::string, std::string> session_options;  // audio.cpp --session-option
};

struct EngineRequest {
    std::string text;
    std::string voice;     // engine-native voice id; empty uses the model default
    std::string language;  // engine-native language code; empty lets the model decide
    float speed = 1.0f;
    std::optional<int64_t> seed;
    std::map<std::string, std::string> options;  // audio.cpp --request-option
};

struct EngineAudio {
    std::vector<float> samples;  // interleaved
    int sample_rate = 0;
    int channels = 1;
};

class IEngineSession {
public:
    virtual ~IEngineSession() = default;
    // Blocking. Not interruptible: audio.cpp exposes no abort, so callers bound the text length.
    virtual EngineAudio synthesize(const EngineRequest & request) = 0;
    // Resolved backend, e.g. "cpu" or "cuda" when "best" was requested.
    virtual std::string backend() const = 0;
    // True when the model applies EngineRequest::speed itself.
    virtual bool supports_native_speed() const = 0;
};

class IEngineModel {
public:
    virtual ~IEngineModel() = default;
    virtual std::string family() const = 0;
    virtual std::vector<std::string> languages() const = 0;
    virtual std::unique_ptr<IEngineSession> create_session(const EngineSessionSpec & spec) = 0;
};

class IEngine {
public:
    virtual ~IEngine() = default;
    virtual std::string name() const = 0;
    virtual std::string version() const = 0;
    // Families compiled into this engine build.
    virtual std::vector<std::string> families() const = 0;
    virtual std::unique_ptr<IEngineModel> load_model(const EngineModelSpec & spec) = 0;
};

// The audio.cpp-backed engine. Throws utts::Error if the library reports an incompatible ABI.
std::unique_ptr<IEngine> make_audiocpp_engine();

}  // namespace utts
