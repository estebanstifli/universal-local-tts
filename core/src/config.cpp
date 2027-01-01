#include "utts/core/config.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <functional>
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
    read(root, "system_voices", config.system_voices);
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
    root["system_voices"] = config.system_voices;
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

const std::vector<std::string> & known_backends() {
    static const std::vector<std::string> backends = {"cpu", "cuda", "vulkan", "metal", "hip", "best"};
    return backends;
}

void validate(const SettingsChange & change) {
    const auto in_range = [](const std::optional<int> & value, int low, int high, const char * name) {
        if (value && (*value < low || *value > high)) {
            throw Error(ErrorCode::InvalidArgument, std::string(name) + " must be between " + std::to_string(low) + " and " +
                                                        std::to_string(high));
        }
    };
    if (change.default_model && change.default_model->empty()) {
        throw Error(ErrorCode::InvalidArgument, "default_model must name a model");
    }
    if (change.backend) {
        const auto & known = known_backends();
        if (std::find(known.begin(), known.end(), *change.backend) == known.end()) {
            std::string list;
            for (const std::string & name : known) list += (list.empty() ? "" : ", ") + name;
            throw Error(ErrorCode::InvalidArgument, "backend must be one of " + list);
        }
    }
    in_range(change.device, -1, 63, "device");
    in_range(change.threads, 0, 256, "threads");
    in_range(change.max_loaded_models, 0, 16, "max_loaded_models");
    in_range(change.idle_unload_seconds, 0, 7 * 24 * 3600, "idle_unload_seconds");
    in_range(change.min_free_memory_mb, 0, 1024 * 1024, "min_free_memory_mb");
    if (change.models_dir) models_dir_from_setting(*change.models_dir);
}

std::filesystem::path models_dir_from_setting(const std::string & text) {
    if (text.empty()) throw Error(ErrorCode::InvalidArgument, "models_dir must name a folder");
    if (text.find('\0') != std::string::npos) throw Error(ErrorCode::InvalidArgument, "models_dir is not a path");
    const std::filesystem::path folder = platform::path_from_utf8(text);
    if (!folder.is_absolute()) {
        throw Error(ErrorCode::InvalidArgument, "models_dir must be a full path, with its drive or root: " + text);
    }
    std::filesystem::path tidy = folder.lexically_normal();
    // "D:/models/" names the same folder as "D:/models".
    if (!tidy.has_filename() && tidy.has_relative_path()) tidy = tidy.parent_path();
    return tidy;
}

namespace {

// Reads a config file, lets `change` edit its keys, and puts the result in its place in one step.
void rewrite(const std::filesystem::path & path, const std::function<void(json &)> & change) {
    json root = json::object();
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
        std::ifstream file(path, std::ios::binary);
        if (!file) throw Error(ErrorCode::IoError, "cannot open config " + platform::utf8_from_path(path));
        std::ostringstream buffer;
        buffer << file.rdbuf();
        try {
            root = json::parse(buffer.str(), nullptr, true, true);
        } catch (const json::exception & e) {
            // Somebody's hand-written file: it is not overwritten with a few keys of ours.
            throw Error(ErrorCode::InvalidArgument, std::string("config is not valid JSON and was left alone: ") + e.what());
        }
        if (!root.is_object()) throw Error(ErrorCode::InvalidArgument, "config must be a JSON object; it was left alone");
    }
    change(root);

    std::filesystem::create_directories(path.parent_path(), ec);
    std::filesystem::path partial = path;
    partial += ".new";
    {
        std::ofstream file(partial, std::ios::binary | std::ios::trunc);
        if (!file) throw Error(ErrorCode::IoError, "cannot write config " + platform::utf8_from_path(partial));
        file << root.dump(2) << "\n";
        file.flush();
        if (!file) throw Error(ErrorCode::IoError, "cannot write config " + platform::utf8_from_path(partial));
    }
    std::filesystem::rename(partial, path, ec);
    if (ec) {
        std::filesystem::remove(partial, ec);
        throw Error(ErrorCode::IoError, "cannot replace config " + platform::utf8_from_path(path));
    }
}

}  // namespace

void save_settings(const std::filesystem::path & path, const SettingsChange & change) {
    rewrite(path, [&change](json & root) {
        if (change.default_model) root["default_model"] = *change.default_model;
        if (change.backend) root["backend"] = *change.backend;
        if (change.device) root["device"] = *change.device;
        if (change.threads) root["threads"] = *change.threads;
        if (change.max_loaded_models) root["max_loaded_models"] = *change.max_loaded_models;
        if (change.idle_unload_seconds) root["idle_unload_seconds"] = *change.idle_unload_seconds;
        if (change.min_free_memory_mb) root["min_free_memory_mb"] = *change.min_free_memory_mb;
    });
}

void save_model_dirs(const std::filesystem::path & path, const std::vector<std::filesystem::path> & dirs) {
    rewrite(path, [&dirs](json & root) {
        json list = json::array();
        for (const auto & dir : dirs) list.push_back(platform::utf8_from_path(dir));
        root["model_dirs"] = std::move(list);
    });
}

InstallDefaults load_install_defaults(const std::filesystem::path & program_dir) {
    InstallDefaults defaults;
    const std::filesystem::path path = program_dir / "install.json";
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return defaults;
    // A file that cannot be used does not keep the service from starting: it says so and the
    // per-user defaults hold.
    const std::string name = platform::utf8_from_path(path);
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        defaults.problem = "cannot open " + name;
        return defaults;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    const json root = json::parse(buffer.str(), nullptr, false, true);
    if (!root.is_object()) {
        defaults.problem = name + " is not a JSON object";
        return defaults;
    }
    const auto dir = root.find("models_dir");
    if (dir == root.end() || dir->is_null()) return defaults;
    if (!dir->is_string()) {
        defaults.problem = "models_dir in " + name + " is not a string";
        return defaults;
    }
    const std::string text = dir->get<std::string>();
    if (text.empty()) return defaults;
    std::filesystem::path folder = platform::path_from_utf8(text);
    if (!folder.is_absolute()) {
        // "/models" on Windows has a root but no drive: neither a full path nor one to append.
        if (folder.has_root_directory() || folder.has_root_name()) {
            defaults.problem = "models_dir in " + name + " is neither a full path nor one inside the program's folder: " + text;
            return defaults;
        }
        folder = program_dir / folder;
    }
    folder = folder.lexically_normal();
    if (!folder.has_filename() && folder.has_relative_path()) folder = folder.parent_path();
    defaults.models_dir = folder;
    return defaults;
}

}  // namespace utts
