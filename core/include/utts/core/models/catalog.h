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
    // The engine is given no voice id: this is the model's own voice, or that of a recording.
    bool unnamed = false;
    // A recording the model takes the voice from, and what is said in it. Empty for the voices a
    // model has of its own.
    std::filesystem::path reference_audio;
    std::string reference_text;

    const std::string & engine_voice() const noexcept {
        static const std::string none;
        return unnamed ? none : engine_id.empty() ? id : engine_id;
    }
};

// A recording of somebody speaking, with what is said in it: what a model that clones voices
// speaks with. They are files in a folder (see VoiceStore).
struct ReferenceVoice {
    std::string id;        // the name of the file, without ".wav"
    std::string name;      // display name
    std::string language;  // BCP 47 of what is said; "" when it is not known
    std::string gender;    // "female", "male" or ""
    std::string text;      // what is said, word for word; "" when nobody wrote it down
    std::filesystem::path audio;
    bool shipped = false;  // came with the program
};

// What preparing a model found out: the first run after its download, which loads it, has it say
// a sentence and writes down what worked. The catalog cannot know this of a model nobody of this
// project has tried.
struct Preparation {
    enum class State { None, Pending, Running, Ready, Failed };

    State state = State::None;
    std::string error;       // why it failed
    std::string entry;       // the file the engine opened, relative to the models root, when it is
                             // not the one the catalog names
    std::string backend;     // what it ran on
    std::string asked_backend;  // what the service was configured to run on then
    std::string voice_mode;  // the voices the model has of its own: "preset", the ones its family
                             // names; "default", one that has no name; "", none
    bool reference = false;  // it speaks with the voice of a recording
    std::string task = "tts";  // the engine task it speaks under: "tts", or "clon"
    bool takes_language = true;  // false: the engine refuses a request that names a language
    // What the model refused of what its family lists, as "<language>|<voice>": a family names
    // every language and voice of all its packages, and one package may have a part of them.
    std::vector<std::string> refused;
    bool refuses(const std::string & language, const std::string & voice) const;
    int sample_rate = 0;
    int channels = 0;
    double load_ms = 0;
    double synth_ms = 0;  // the sentence it said, the first time
    double audio_ms = 0;
    // That sentence came out several times shorter than anybody says it: the model stopped
    // before its end, and may do so with what it is given to read.
    bool cut_short = false;
    std::string engine;    // the engine that did it
    std::string program;   // and the version of this program, whose catalog said what to try
    std::string revision;  // the revision of the model's files then
    std::string at;        // when, UTC, ISO 8601
};

const char * to_string(Preparation::State state) noexcept;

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
    std::string status;      // how far along audio.cpp says the family is ("supported", "community",
                             // "experimental"...), for the entries taken from its specs
    LicenseInfo license;
    int sample_rate = 0;
    std::vector<std::string> languages;  // BCP 47
    std::vector<std::string> backends;
    bool streaming = false;
    bool voice_cloning = false;      // speaks with the voice of a recording
    std::string reference_text;      // what it wants of the words said in the recording: "",
                                     // "optional" or "required"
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
    // An entry that lists no voices has them worked out once the model is installed: from the
    // voice names of its family, the languages it speaks, the recordings of the voice store and
    // what preparing it found.
    bool derived_voices = false;
    std::vector<std::string> presets;                    // the voice names of the family
    std::map<std::string, std::string> language_codes;  // BCP 47 -> the code the engine expects
    std::map<std::string, std::string> voice_aliases;
    std::map<std::string, std::string> load_options;
    std::map<std::string, std::string> session_options;
    std::map<std::string, std::string> request_options;

    // Not a download: the voices the operating system brings (see system_voices.h). It is always
    // installed, has no files and is never tried or removed; and it is spoken with when it is
    // asked for, not in the place of a default model that is not installed.
    bool built_in = false;

    // Resolved against the configured model roots.
    bool installed = false;
    std::filesystem::path entry_path;
    Preparation preparation;

    const VoiceInfo * find_voice(std::string_view voice_id) const;
    // The rate of the audio it produces: the catalog's, or what preparing it measured. 0: unknown.
    int output_sample_rate() const noexcept { return sample_rate > 0 ? sample_rate : preparation.sample_rate; }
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

    // Leaves out the models of families the engine library was not built with: nothing could be
    // done with them. A list that would leave no model at all is not applied.
    void keep_families(const std::vector<std::string> & families);
    // Adds a model that is part of the system, or puts it in the place of the one of that id.
    void add_built_in(ModelInfo model);
    // The recordings that models which clone voices speak with.
    void set_reference_voices(std::vector<ReferenceVoice> voices);
    std::vector<ReferenceVoice> reference_voices() const;
    // What preparing a model found, or that it is under way. Unknown ids are ignored.
    void set_preparation(const std::string & id, Preparation preparation);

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
    void refresh_locked();

    mutable std::mutex mutex_;
    std::vector<std::shared_ptr<const ModelInfo>> models_;
    std::map<std::string, std::string, std::less<>> model_aliases_;
    std::string default_model_;
    std::vector<std::filesystem::path> roots_;
    std::vector<ReferenceVoice> references_;
};

}  // namespace utts
