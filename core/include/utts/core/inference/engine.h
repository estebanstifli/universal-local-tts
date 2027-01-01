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
    // What the session is for: "tts", or "clon" for a family that only speaks with the voice of
    // a recording under that name.
    std::string task = "tts";
    std::string backend = "cpu";  // cpu, cuda, vulkan, metal, hip, best
    int device = 0;
    int threads = 4;
    std::map<std::string, std::string> session_options;  // audio.cpp --session-option
};

struct EngineAudio {
    std::vector<float> samples;  // interleaved
    int sample_rate = 0;
    int channels = 1;
};

struct EngineRequest {
    std::string text;
    std::string voice;     // engine-native voice id; empty uses the model default
    // A recording of the voice to speak with, for the models that clone one. What is said in it
    // goes in `options`, under the name the engine has for it ("reference_text").
    std::shared_ptr<const EngineAudio> voice_audio;
    std::string language;  // engine-native language code; empty lets the model decide
    float speed = 1.0f;
    std::optional<int64_t> seed;
    std::map<std::string, std::string> options;  // audio.cpp --request-option
};

// Something the engine can run a model on, as the engine itself counts them: `index` is what
// EngineSessionSpec::device means with `backend`. The cards the operating system lists
// (platform::enumerate_gpus) are not these: they come in another order, and a backend may see
// fewer of them.
struct EngineDevice {
    std::string backend;  // "vulkan", "cuda", "hip", "metal"
    int index = 0;
    std::string name;     // "NVIDIA GeForce RTX 3050 Laptop GPU"
    // "gpu": a graphics card with memory of its own. "igpu": graphics that are part of the
    // processor and share the memory of the computer.
    std::string kind = "gpu";
    uint64_t memory_bytes = 0;  // 0: the engine does not say
};

// Which backend and device a session is opened on, for what the configuration names.
//
// `device` below zero is "whichever is best": the graphics card with memory of its own that has
// the most of it, and the first device of the backend when none has. Backend "best" becomes the
// backend of such a card, and the processor when there is none: graphics that share the memory
// of the computer are used when they are named and not otherwise, because through Vulkan they
// have been slower than the processor they are part of. With an engine that lists no devices,
// "best" is left for the engine to settle and the device is the first.
struct EngineTarget {
    std::string backend = "cpu";
    int device = 0;
};
EngineTarget choose_target(const std::string & backend, int device, const std::vector<EngineDevice> & devices);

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
    // Whether the model does a task ("tts", "clon") one request at a time.
    virtual bool supports(const std::string & task) const { return task == "tts"; }
    // Whether a request may carry a recording of the voice to speak with.
    virtual bool takes_voice_audio() const { return false; }
    virtual std::unique_ptr<IEngineSession> create_session(const EngineSessionSpec & spec) = 0;
};

class IEngine {
public:
    virtual ~IEngine() = default;
    virtual std::string name() const = 0;
    virtual std::string version() const = 0;
    // Families compiled into this engine build.
    virtual std::vector<std::string> families() const = 0;
    // What the engine can run on besides the processor. Empty when it has nothing else, and when
    // it cannot say.
    virtual std::vector<EngineDevice> devices() const { return {}; }
    virtual std::unique_ptr<IEngineModel> load_model(const EngineModelSpec & spec) = 0;
};

// The audio.cpp-backed engine. Throws utts::Error if the library reports an incompatible ABI.
std::unique_ptr<IEngine> make_audiocpp_engine();

}  // namespace utts
