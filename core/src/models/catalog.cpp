#include "utts/core/models/catalog.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "utts/core/error.h"
#include "utts/core/platform/platform.h"

namespace utts {

using nlohmann::json;

const VoiceInfo * ModelInfo::find_voice(std::string_view voice_id) const {
    for (const VoiceInfo & voice : voices) {
        if (voice.id == voice_id) return &voice;
    }
    return nullptr;
}

namespace {

std::map<std::string, std::string> string_map(const json & object) {
    std::map<std::string, std::string> result;
    if (!object.is_object()) return result;
    for (const auto & [key, value] : object.items()) {
        result[key] = value.is_string() ? value.get<std::string>() : value.dump();
    }
    return result;
}

std::vector<std::string> string_list(const json & array) {
    std::vector<std::string> result;
    if (!array.is_array()) return result;
    for (const auto & value : array) {
        if (value.is_string()) result.push_back(value.get<std::string>());
    }
    return result;
}

ModelInfo parse_model(const json & node) {
    ModelInfo model;
    model.id = node.at("id").get<std::string>();
    model.name = node.value("name", model.id);
    model.description = node.value("description", "");
    model.family = node.at("family").get<std::string>();
    model.package_id = node.value("package_id", "");
    model.tier = node.value("tier", "light");
    model.precision = node.value("precision", "");
    model.verified = node.value("verified", false);
    if (const auto it = node.find("license"); it != node.end() && it->is_object()) {
        model.license.spdx = it->value("spdx", "");
        model.license.url = it->value("url", "");
        model.license.commercial_use = it->value("commercial_use", "unclear");
        model.license.notes = it->value("notes", "");
    }
    model.sample_rate = node.value("sample_rate", 0);
    model.languages = string_list(node.value("languages", json::array()));
    model.backends = string_list(node.value("backends", json::array()));
    if (const auto it = node.find("capabilities"); it != node.end() && it->is_object()) {
        model.streaming = it->value("streaming", false);
        model.voice_cloning = it->value("voice_cloning", false);
    }
    model.max_chunk_chars = node.value("max_chunk_chars", 240);
    if (const auto it = node.find("max_chunk_chars_by_language"); it != node.end() && it->is_object()) {
        for (const auto & [key, value] : it->items()) {
            if (value.is_number_integer()) model.max_chunk_chars_by_language[key] = value.get<int>();
        }
    }
    if (const auto it = node.find("download"); it != node.end() && it->is_object()) {
        model.repo = it->value("repo", "");
        model.revision = it->value("revision", "main");
        for (const auto & file : it->value("files", json::array())) {
            ModelFile entry;
            entry.repo_path = file.at("repo_path").get<std::string>();
            entry.path = file.value("path", entry.repo_path);
            entry.size = file.value("size", uint64_t{0});
            entry.sha256 = file.value("sha256", "");
            model.download_bytes += entry.size;
            model.files.push_back(std::move(entry));
        }
    }
    model.entry = node.at("entry").get<std::string>();
    if (const auto it = node.find("memory"); it != node.end() && it->is_object()) {
        model.ram_mb = it->value("ram_mb", uint64_t{0});
        model.vram_mb = it->value("vram_mb", uint64_t{0});
    }
    model.default_voice = node.value("default_voice", "");
    for (const auto & voice : node.value("voices", json::array())) {
        VoiceInfo info;
        info.id = voice.at("id").get<std::string>();
        info.engine_id = voice.value("engine_id", "");
        info.name = voice.value("name", info.id);
        info.language = voice.value("language", "");
        info.engine_language = voice.value("engine_language", "");
        info.gender = voice.value("gender", "");
        model.voices.push_back(std::move(info));
    }
    model.voice_aliases = string_map(node.value("voice_aliases", json::object()));
    model.load_options = string_map(node.value("load_options", json::object()));
    model.session_options = string_map(node.value("session_options", json::object()));
    model.request_options = string_map(node.value("request_options", json::object()));
    if (model.default_voice.empty() && !model.voices.empty()) model.default_voice = model.voices.front().id;
    return model;
}

bool is_blend_expression(std::string_view voice) {
    return voice.find('+') != std::string_view::npos || voice.find('(') != std::string_view::npos;
}

std::string_view first_blend_voice(std::string_view expression) {
    const size_t end = expression.find_first_of("+(");
    std::string_view first = expression.substr(0, end);
    while (!first.empty() && first.back() == ' ') first.remove_suffix(1);
    while (!first.empty() && first.front() == ' ') first.remove_prefix(1);
    return first;
}

}  // namespace

std::shared_ptr<Catalog> Catalog::from_text(const std::string & json_text) {
    std::shared_ptr<Catalog> catalog(new Catalog());
    catalog->parse(json_text);
    return catalog;
}

std::shared_ptr<Catalog> Catalog::from_file(const std::filesystem::path & path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw Error(ErrorCode::IoError, "cannot open catalog " + platform::utf8_from_path(path));
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return from_text(buffer.str());
}

void Catalog::parse(const std::string & json_text) {
    json root;
    try {
        root = json::parse(json_text, nullptr, true, true);
    } catch (const json::exception & e) {
        throw Error(ErrorCode::InvalidArgument, std::string("catalog is not valid JSON: ") + e.what());
    }
    try {
        for (const auto & node : root.at("models")) {
            models_.push_back(std::make_shared<const ModelInfo>(parse_model(node)));
        }
        if (const auto it = root.find("model_aliases"); it != root.end() && it->is_object()) {
            for (const auto & [key, value] : it->items()) {
                model_aliases_[key] = value.is_string() ? value.get<std::string>() : std::string();
            }
        }
        default_model_ = root.value("default_model", "");
    } catch (const json::exception & e) {
        throw Error(ErrorCode::InvalidArgument, std::string("catalog has an unexpected shape: ") + e.what());
    }
    if (models_.empty()) throw Error(ErrorCode::InvalidArgument, "catalog lists no models");
    if (default_model_.empty()) default_model_ = models_.front()->id;
}

void Catalog::set_model_roots(std::vector<std::filesystem::path> roots) {
    {
        std::lock_guard lock(mutex_);
        roots_ = std::move(roots);
    }
    refresh();
}

std::vector<std::filesystem::path> Catalog::model_roots() const {
    std::lock_guard lock(mutex_);
    return roots_;
}

void Catalog::refresh() {
    std::lock_guard lock(mutex_);
    for (auto & snapshot : models_) {
        ModelInfo model = *snapshot;
        model.installed = false;
        model.entry_path.clear();
        for (const auto & root : roots_) {
            std::error_code ec;
            const auto candidate = root / platform::path_from_utf8(model.entry);
            if (!std::filesystem::exists(candidate, ec)) continue;
            // Every catalog file must be present with its expected size; a partial download has
            // the wrong size and must not be handed to the engine.
            bool complete = true;
            for (const ModelFile & file : model.files) {
                const auto path = root / platform::path_from_utf8(file.path);
                const auto size = std::filesystem::file_size(path, ec);
                if (ec || (file.size != 0 && size != file.size)) {
                    complete = false;
                    break;
                }
            }
            if (complete) {
                model.installed = true;
                model.entry_path = candidate;
                break;
            }
        }
        snapshot = std::make_shared<const ModelInfo>(std::move(model));
    }
}

std::vector<std::shared_ptr<const ModelInfo>> Catalog::models() const {
    std::lock_guard lock(mutex_);
    return models_;
}

std::shared_ptr<const ModelInfo> Catalog::find_model(std::string_view id) const {
    std::lock_guard lock(mutex_);
    for (const auto & model : models_) {
        if (model->id == id) return model;
    }
    return nullptr;
}

std::shared_ptr<const ModelInfo> Catalog::named_model(const std::string & name) const {
    std::lock_guard lock(mutex_);
    std::string id = name;
    if (const auto alias = model_aliases_.find(id); alias != model_aliases_.end()) id = alias->second;
    if (id.empty()) id = default_model_;
    for (const auto & model : models_) {
        if (model->id == id) return model;
    }
    throw Error(ErrorCode::NotFound, "unknown model '" + name + "'");
}

std::string Catalog::default_model() const {
    std::lock_guard lock(mutex_);
    return default_model_;
}

void Catalog::set_default_model(const std::string & id) {
    std::lock_guard lock(mutex_);
    const bool known = std::any_of(models_.begin(), models_.end(), [&](const auto & model) { return model->id == id; });
    if (!known) throw Error(ErrorCode::NotFound, "unknown model '" + id + "'");
    default_model_ = id;
}

ResolvedVoice Catalog::resolve(const std::string & requested_model, const std::string & requested_voice) const {
    std::lock_guard lock(mutex_);
    const auto find = [&](std::string_view id) -> std::shared_ptr<const ModelInfo> {
        for (const auto & model : models_) {
            if (model->id == id) return model;
        }
        return nullptr;
    };

    std::string model_id = requested_model;
    std::string voice_id = requested_voice;
    // "model/voice" pins both.
    if (const size_t slash = voice_id.find('/'); slash != std::string::npos && find(voice_id.substr(0, slash))) {
        model_id = voice_id.substr(0, slash);
        voice_id = voice_id.substr(slash + 1);
    }
    bool model_was_explicit = !model_id.empty();
    if (const auto alias = model_aliases_.find(model_id); alias != model_aliases_.end()) {
        model_id = alias->second;  // an empty target means "the default model"
        model_was_explicit = !model_id.empty();
    }
    if (model_id.empty()) model_id = default_model_;

    std::shared_ptr<const ModelInfo> model = find(model_id);
    if (!model) throw Error(ErrorCode::NotFound, "unknown model '" + model_id + "'");
    if (!model_was_explicit && !model->installed) {
        // Nobody asked for the default model by name, and it is not here: speak with one that is.
        for (const auto & candidate : models_) {
            if (candidate->installed) {
                model = candidate;
                break;
            }
        }
    }

    const auto lookup = [&](const ModelInfo & candidate, const std::string & voice) -> const VoiceInfo * {
        if (const VoiceInfo * found = candidate.find_voice(voice)) return found;
        if (const auto alias = candidate.voice_aliases.find(voice); alias != candidate.voice_aliases.end()) {
            return candidate.find_voice(alias->second);
        }
        return nullptr;
    };

    ResolvedVoice resolved;
    if (voice_id.empty()) {
        const VoiceInfo * voice = model->find_voice(model->default_voice);
        if (voice) resolved.voice = *voice;
    } else if (is_blend_expression(voice_id)) {
        const VoiceInfo * first = model->find_voice(first_blend_voice(voice_id));
        if (!first) throw Error(ErrorCode::NotFound, "unknown voice in blend '" + voice_id + "' for model '" + model->id + "'");
        resolved.voice = *first;
        resolved.voice.id = voice_id;
        resolved.voice.engine_id.clear();  // the expression is the engine's own, as it was written
        resolved.voice.name = voice_id;
    } else {
        const VoiceInfo * voice = lookup(*model, voice_id);
        if (!voice && !model_was_explicit) {
            // No model was named: look for the voice in the other installed models.
            for (const auto & candidate : models_) {
                if (!candidate->installed || candidate == model) continue;
                if (const VoiceInfo * found = lookup(*candidate, voice_id)) {
                    model = candidate;
                    voice = found;
                    break;
                }
            }
        }
        if (!voice) {
            throw Error(ErrorCode::NotFound, "unknown voice '" + voice_id + "' for model '" + model->id + "'");
        }
        resolved.voice = *voice;
    }
    if (!model->installed) {
        throw Error(ErrorCode::ModelNotInstalled, "model '" + model->id + "' is not installed");
    }
    resolved.model = std::move(model);
    return resolved;
}

}  // namespace utts
