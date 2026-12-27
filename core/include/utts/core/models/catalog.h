#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace utts {

struct VoiceInfo {
    std::string id;               // unique within its model; what clients ask for
    std::string engine_id;        // what the engine calls it, when that is not the id: one engine voice
                                  // that speaks several languages is listed once for each
    std::string name;             // display name
    std::string language;         // BCP 47, e.g. "en-US"
    std::string engine_language;  // code the engine expects, e.g. "en-us"
    std::string gender;           // "female", "male" or ""

    const std::string & engine_voice() const noexcept { return engine_id.empty() ? id : engine_id; }
};

struct LicenseInfo {
    std::string spdx;            // SPDX id, or the license's own name
    std::string url;
    std::string commercial_use = "unclear";  // "yes", "conditional", "no", "unclear"
    std::string notes;
};

struct ModelFile {
    std::string repo_path;  // path inside the download repository
    std::string path;       // path relative to the models root
    uint64_t size = 0;
    std::string sha256;     // lowercase hex; empty when the catalog does not pin it
};

struct ModelInfo {
    std::string id;
    std::string name;
    std::string description;
    std::string family;      // audio.cpp family
    std::string package_id;  // audio.cpp package id
    std::string tier;        // "light" or "heavy"
    std::string precision;
    bool verified = false;   // synthesized real audio with this project on at least one platform
    LicenseInfo license;
    int sample_rate = 0;
    std::vector<std::string> languages;  // BCP 47
    std::vector<std::string> backends;
    bool streaming = false;
    bool voice_cloning = false;
    int max_chunk_chars = 240;
    std::map<std::string, int> max_chunk_chars_by_language;  // keyed by engine language
    std::string repo;
    std::string revision;
    std::vector<ModelFile> files;
    std::string entry;  // path, relative to the models root, handed to the engine
    uint64_t download_bytes = 0;
    uint64_t ram_mb = 0;   // measured resident memory when loaded on CPU; 0 = not measured
    uint64_t vram_mb = 0;  // 0 = not measured
    std::string default_voice;
    std::vector<VoiceInfo> voices;
    std::map<std::string, std::string> voice_aliases;
    std::map<std::string, std::string> load_options;
    std::map<std::string, std::string> session_options;
    std::map<std::string, std::string> request_options;

    // Resolved against the configured model roots.
    bool installed = false;
    std::filesystem::path entry_path;

    const VoiceInfo * find_voice(std::string_view voice_id) const;
};

struct ResolvedVoice {
    std::shared_ptr<const ModelInfo> model;
    VoiceInfo voice;  // for blend expressions, id holds the expression and the rest comes from the first voice
};

// The model and voice catalog. Thread-safe; lookups return immutable snapshots.
class Catalog {
public:
    static std::shared_ptr<Catalog> from_file(const std::filesystem::path & path);
    static std::shared_ptr<Catalog> from_text(const std::string & json_text);

    // Sets where models are looked up. The first root is the install target.
    void set_model_roots(std::vector<std::filesystem::path> roots);
    std::vector<std::filesystem::path> model_roots() const;
    // Re-scans the roots for installed models.
    void refresh();

    std::vector<std::shared_ptr<const ModelInfo>> models() const;
    std::shared_ptr<const ModelInfo> find_model(std::string_view id) const;
    // The model a name stands for: a catalog id, an alias such as "kokoro", or the default model
    // for an empty name. Throws Error(NotFound).
    std::shared_ptr<const ModelInfo> named_model(const std::string & name) const;

    std::string default_model() const;
    void set_default_model(const std::string & id);

    // Resolves a request's model and voice.
    //   model: catalog id, an alias such as "tts-1", or empty for the default model.
    //   voice: voice id, "model/voice", an alias such as "alloy", a blend expression, or empty.
    // With an empty model, a voice that the default model lacks is searched in every installed
    // model. Throws Error(NotFound) or Error(ModelNotInstalled).
    ResolvedVoice resolve(const std::string & model, const std::string & voice) const;

private:
    Catalog() = default;
    void parse(const std::string & json_text);

    mutable std::mutex mutex_;
    std::vector<std::shared_ptr<const ModelInfo>> models_;
    std::map<std::string, std::string, std::less<>> model_aliases_;
    std::string default_model_;
    std::vector<std::filesystem::path> roots_;
};

}  // namespace utts
