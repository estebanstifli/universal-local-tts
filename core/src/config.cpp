#include "utts/core/config.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "utts/core/error.h"
#include "utts/core/platform/platform.h"

namespace utts {

using nlohmann::json;

int ServiceConfig::effective_threads() const {
    if (threads > 0) return threads;
    return static_cast<int>(std::clamp(platform::physical_core_count(), 1u, 8u));
}

std::filesystem::path default_config_path() { return platform::user_config_dir() / "config.json"; }
std::filesystem::path default_models_dir() { return platform::user_data_dir() / "models"; }
std::filesystem::path default_token_path() { return platform::user_config_dir() / "api-token"; }

void apply_profile(ServiceConfig & config, const std::string & name) {
    if (name.empty()) return;
    if (name == "low-power") {
        config.backend = "cpu";
        config.threads = static_cast<int>(std::clamp(platform::physical_core_count() / 2, 1u, 4u));
        config.max_loaded_models = 1;
        config.idle_unload_seconds = 60;
        config.preload_default_model = false;
    } else if (name == "performance") {
        config.backend = "best";
        config.threads = static_cast<int>(std::clamp(platform::physical_core_count(), 1u, 16u));
        config.max_loaded_models = 2;
        config.idle_unload_seconds = 1800;
        config.preload_default_model = true;
    } else {
        throw Error(ErrorCode::InvalidArgument, "unknown profile '" + name + "' (use low-power or performance)");
    }
    config.profile = name;
}

namespace {

template <typename T>
void read(const json & root, const char * key, T & target) {
    const auto it = root.find(key);
    if (it == root.end() || it->is_null()) return;
    try {
        target = it->get<T>();
    } catch (const json::exception &) {
        throw Error(ErrorCode::InvalidArgument, std::string("config key '") + key + "' has the wrong type");
    }
}

}  // namespace

ServiceConfig load_config(const std::filesystem::path & path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw Error(ErrorCode::IoError, "cannot open config " + platform::utf8_from_path(path));
    std::ostringstream buffer;
    buffer << file.rdbuf();
    json root;
    try {
        root = json::parse(buffer.str(), nullptr, true, true);
    } catch (const json::exception & e) {
        throw Error(ErrorCode::InvalidArgument, std::string("config is not valid JSON: ") + e.what());
    }
    if (!root.is_object()) throw Error(ErrorCode::InvalidArgument, "config must be a JSON object");

    ServiceConfig config;
    // A profile sets a baseline; explicit keys in the same file then override it.
    std::string profile;
    read(root, "profile", profile);
    apply_profile(config, profile);

    std::vector<std::string> model_dirs;
    read(root, "model_dirs", model_dirs);
    for (const std::string & dir : model_dirs) config.model_dirs.push_back(platform::path_from_utf8(dir));
    std::string catalog_path;
    read(root, "catalog_path", catalog_path);
    if (!catalog_path.empty()) config.catalog_path = platform::path_from_utf8(catalog_path);

    read(root, "default_model", config.default_model);
    read(root, "backend", config.backend);
    read(root, "device", config.device);
    read(root, "threads", config.threads);
    read(root, "max_loaded_models", config.max_loaded_models);
    read(root, "idle_unload_seconds", config.idle_unload_seconds);
    read(root, "min_free_memory_mb", config.min_free_memory_mb);
    read(root, "preload_default_model", config.preload_default_model);
    read(root, "first_chunk_chars", config.first_chunk_chars);
    read(root, "quick_start_chars", config.quick_start_chars);
    read(root, "trim_segment_silence", config.trim_segment_silence);
    read(root, "max_text_chars", config.max_text_chars);
    read(root, "output_high_water_ms", config.output_high_water_ms);
    read(root, "output_low_water_ms", config.output_low_water_ms);
    read(root, "abandoned_job_seconds", config.abandoned_job_seconds);
    read(root, "rest_enabled", config.rest_enabled);
    read(root, "rest_host", config.rest_host);
    read(root, "rest_port", config.rest_port);
    read(root, "rest_allowed_origins", config.rest_allowed_origins);
    read(root, "rest_require_token", config.rest_require_token);
    read(root, "rest_allow_remote", config.rest_allow_remote);
    read(root, "rest_allowed_hosts", config.rest_allowed_hosts);
    read(root, "log_level", config.log_level);
    read(root, "download_base_url", config.download_base_url);
    return config;
}

ServiceConfig load_config_or_default(const std::filesystem::path & path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return ServiceConfig{};
    return load_config(path);
}

void save_config(const std::filesystem::path & path, const ServiceConfig & config) {
    json root;
    json dirs = json::array();
    for (const auto & dir : config.model_dirs) dirs.push_back(platform::utf8_from_path(dir));
    root["model_dirs"] = dirs;
    if (!config.catalog_path.empty()) root["catalog_path"] = platform::utf8_from_path(config.catalog_path);
    root["default_model"] = config.default_model;
    root["backend"] = config.backend;
    root["device"] = config.device;
    root["threads"] = config.threads;
    root["max_loaded_models"] = config.max_loaded_models;
    root["idle_unload_seconds"] = config.idle_unload_seconds;
    root["min_free_memory_mb"] = config.min_free_memory_mb;
    root["preload_default_model"] = config.preload_default_model;
    root["first_chunk_chars"] = config.first_chunk_chars;
    root["quick_start_chars"] = config.quick_start_chars;
    root["trim_segment_silence"] = config.trim_segment_silence;
    root["max_text_chars"] = config.max_text_chars;
    root["output_high_water_ms"] = config.output_high_water_ms;
    root["output_low_water_ms"] = config.output_low_water_ms;
    root["abandoned_job_seconds"] = config.abandoned_job_seconds;
    root["rest_enabled"] = config.rest_enabled;
    root["rest_host"] = config.rest_host;
    root["rest_port"] = config.rest_port;
    root["rest_allowed_origins"] = config.rest_allowed_origins;
    root["rest_require_token"] = config.rest_require_token;
    root["rest_allow_remote"] = config.rest_allow_remote;
    root["rest_allowed_hosts"] = config.rest_allowed_hosts;
    root["log_level"] = config.log_level;
    root["download_base_url"] = config.download_base_url;
    if (!config.profile.empty()) root["profile"] = config.profile;

    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) throw Error(ErrorCode::IoError, "cannot write config " + platform::utf8_from_path(path));
    file << root.dump(2) << "\n";
}

}  // namespace utts
