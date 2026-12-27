#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace utts {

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
    int device = 0;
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

    int effective_threads() const;
};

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

}  // namespace utts
