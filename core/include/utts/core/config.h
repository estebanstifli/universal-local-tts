#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "utts/core/models/catalog.h"
#include "utts/core/service/check.h"

namespace utts {

// Preparing a model in a process of its own. The engine is asked there for what nobody tried
// before, a family on a graphics card for one, and when it stops the program instead of
// refusing, the program it stops is not the one that is reading a text to somebody.
struct PrepareJob {
    std::string model;
    std::string backend;
    int device = -1;
    int threads = 0;
    std::vector<std::filesystem::path> model_dirs;
    std::function<bool()> cancelled;
};
struct PrepareOutcome {
    // False: the other process did not live to tell, and `problem` says how it ended.
    bool ended = false;
    Preparation found;
    std::string problem;
};

// Measuring a model in a process of its own, for the check of the computer (see check.h): the
// same precaution, and what is tried there is a card nobody has tried.
struct MeasureJob {
    std::string model;
    std::string voice;
    CheckTarget target;
    std::vector<std::filesystem::path> model_dirs;
    std::function<bool()> cancelled;
};
struct MeasureOutcome {
    // False: the other process did not live to tell, and `problem` says how it ended.
    bool ended = false;
    CheckResult found;
    std::string problem;
};

struct ServiceConfig {
    // ---- Models ------------------------------------------------------------
    // Model roots in audio.cpp layout. The first one is where downloads are installed.
    std::vector<std::filesystem::path> model_dirs;
    // Empty: <executable dir>/catalog/models.json.
    std::filesystem::path catalog_path;
    // Empty: the catalog's default.
    std::string default_model;
    // Where the repositories the catalog names are downloaded from. https, or http on this
    // machine (a local mirror). The only address the service ever connects to, and only when a
    // user asks for a model.
    std::string download_base_url = "https://huggingface.co";

    // ---- Inference ---------------------------------------------------------
    std::string backend = "cpu";  // cpu, cuda, vulkan, metal, hip, best
    // Which device of the backend, as the engine counts them (IEngine::devices). -1: the graphics
    // card with memory of its own that has the most, see choose_target().
    int device = -1;
    int threads = 0;  // 0 = automatic: physical cores, at most 8

    // ---- Memory ------------------------------------------------------------
    int max_loaded_models = 1;      // 0 = no limit
    int idle_unload_seconds = 300;  // 0 = keep models loaded
    int min_free_memory_mb = 256;   // headroom required after an estimated load; 0 disables
    bool preload_default_model = false;

    // ---- Scheduling --------------------------------------------------------
    // The first segment of a request is at most first_chunk_chars long and ends at the first
    // sentence boundary after quick_start_chars, so that audio starts early. 0 disables the latter.
    int first_chunk_chars = 80;
    int quick_start_chars = 20;
    int max_text_chars = 500000;
    // Models pad each utterance with silence. Trim it where segments meet and leave a pause that
    // fits the kind of break instead.
    bool trim_segment_silence = true;
    // The voices the operating system brings are offered as one more model (see
    // system_voices.h). Read when the service starts.
    bool system_voices = true;
    // A job whose consumer has this much unread audio is parked until it drains to the low mark.
    int output_high_water_ms = 20000;
    int output_low_water_ms = 8000;
    // A parked job nobody reads from for this long is cancelled.
    int abandoned_job_seconds = 120;

    // ---- REST --------------------------------------------------------------
    bool rest_enabled = true;
    std::string rest_host = "127.0.0.1";
    int rest_port = 7701;
    std::vector<std::string> rest_allowed_origins;  // browser origins allowed to call the API
    bool rest_require_token = false;                // require the token for every endpoint
    // Listening on anything but loopback needs this explicit opt-in, and then every endpoint
    // requires the token regardless of rest_require_token.
    bool rest_allow_remote = false;
    std::vector<std::string> rest_allowed_hosts;    // extra Host header values accepted (remote use)

    // ---- Misc --------------------------------------------------------------
    std::string log_level = "info";
    std::string profile;  // "", "low-power", "performance"

    // Not a setting: the file this configuration came from. Settings changed while the service
    // runs are written there; when it is empty they last until the service stops.
    std::filesystem::path file;

    // Not settings either: where the program is told to keep and to find things.
    // What preparing each model found is kept in "prepared.json" of this folder. Empty: it is
    // known until the service stops.
    std::filesystem::path state_dir;
    // The voice store (see voice_store.h): the user's recordings, and the ones that came with
    // the program. Either may be empty or not be there.
    std::filesystem::path voices_dir;
    std::filesystem::path shipped_voices_dir;
    // A model is prepared (see Preparation) as soon as its download ends, and when the service
    // starts and finds one installed that it knows nothing of. Off: only when it is asked for.
    bool auto_prepare = true;
    // How a model is prepared in another process. Not set: in this one.
    std::function<PrepareOutcome(const PrepareJob &)> prepare_elsewhere;
    // How a model is measured in another process, for the check of the computer. Not set: in
    // this one, with the settings changed for as long as it takes.
    std::function<MeasureOutcome(const MeasureJob &)> measure_elsewhere;

    int effective_threads() const;
};

// The settings that can be changed while the service runs. What is not set stays as it is.
struct SettingsChange {
    std::optional<std::string> default_model;
    std::optional<std::string> backend;
    std::optional<int> device;
    std::optional<int> threads;
    std::optional<int> max_loaded_models;
    std::optional<int> idle_unload_seconds;
    std::optional<int> min_free_memory_mb;
    // The folder models are installed into, as an absolute path: any drive, any directory. What
    // the folder it replaces holds of the catalog is moved there.
    std::optional<std::string> models_dir;

    bool empty() const noexcept {
        return !default_model && !backend && !device && !threads && !max_loaded_models && !idle_unload_seconds &&
               !min_free_memory_mb && !models_dir;
    }
};

// The backends a configuration may name. Which of them the engine library has is another matter:
// the service falls back to the CPU when it lacks the one asked for.
const std::vector<std::string> & known_backends();
// Throws Error(InvalidArgument) naming the setting that is out of range.
void validate(const SettingsChange & change);
// Writes those settings into a config file and leaves every other key of it as it was. The file
// is created when it does not exist, and replaced in one step. `models_dir` is not among them:
// the folders are written by save_model_dirs(), once the models are where they say.
void save_settings(const std::filesystem::path & path, const SettingsChange & change);
// Writes the model folders into a config file, the same way.
void save_model_dirs(const std::filesystem::path & path, const std::vector<std::filesystem::path> & dirs);
// The folder a `models_dir` setting names. Throws Error(InvalidArgument) for a path that is not
// absolute: a service has no folder of its own that a relative one could start from.
std::filesystem::path models_dir_from_setting(const std::string & text);

// Loads a JSON config file. Missing keys keep their defaults. Throws Error on malformed input.
ServiceConfig load_config(const std::filesystem::path & path);
// Returns defaults when `path` does not exist.
ServiceConfig load_config_or_default(const std::filesystem::path & path);
void save_config(const std::filesystem::path & path, const ServiceConfig & config);

// Applies a named preset: "low-power" (CPU, few threads, quick unload) or "performance"
// (best backend, more threads, models kept resident). Throws Error for unknown names.
void apply_profile(ServiceConfig & config, const std::string & name);

// Default locations.
std::filesystem::path default_config_path();
std::filesystem::path default_models_dir();
std::filesystem::path default_token_path();

// What an installer leaves next to the executables, as "install.json": the choices of whoever
// installed the program. They hold for every user of that copy until a user's own configuration
// says otherwise.
//
//   { "models_dir": "D:/Speech/models" }
//
// A relative folder starts at the program's: "models" keeps them next to a portable copy.
struct InstallDefaults {
    std::filesystem::path models_dir;  // empty: the per-user default
    std::string problem;               // why the file was not used, when it is there and was not
};
InstallDefaults load_install_defaults(const std::filesystem::path & program_dir);

}  // namespace utts
