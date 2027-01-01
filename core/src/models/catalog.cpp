#include "utts/core/models/catalog.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "utts/core/error.h"
#include "utts/core/platform/platform.h"

namespace utts {

using nlohmann::json;

const char * to_string(Preparation::State state) noexcept {
    switch (state) {
        case Preparation::State::None: return "none";
        case Preparation::State::Pending: return "pending";
        case Preparation::State::Running: return "running";
        case Preparation::State::Ready: return "ready";
        case Preparation::State::Failed: return "failed";
    }
    return "none";
}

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
    model.status = node.value("status", "");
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
        model.reference_text = it->value("reference_text", "");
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
    model.derived_voices = model.voices.empty();
    model.presets = string_list(node.value("presets", json::array()));
    model.language_codes = string_map(node.value("language_codes", json::object()));
    model.voice_aliases = string_map(node.value("voice_aliases", json::object()));
    model.load_options = string_map(node.value("load_options", json::object()));
    model.session_options = string_map(node.value("session_options", json::object()));
    model.request_options = string_map(node.value("request_options", json::object()));
    if (model.default_voice.empty() && !model.voices.empty()) model.default_voice = model.voices.front().id;
    return model;
}

bool starts_with_language(const std::string & tag, std::string_view primary) {
    return tag.size() >= primary.size() && tag.compare(0, primary.size(), primary) == 0 &&
           (tag.size() == primary.size() || tag[primary.size()] == '-');
}

// The voices of an entry that lists none. Only an installed model has them: what there is to
// choose from is known for certain once it has been prepared, and until then it is what the
// specs of its family suggest.
}  // namespace

bool Preparation::refuses(const std::string & language, const std::string & voice) const {
    return !refused.empty() && std::find(refused.begin(), refused.end(), language + "|" + voice) != refused.end();
}

namespace {

void derive_voices(ModelInfo & model, const std::vector<ReferenceVoice> & references) {
    model.voices.clear();
    model.default_voice.clear();
    if (!model.installed) return;
    const Preparation & found = model.preparation;
    // Tried, and it did not speak: there is nothing to read with.
    if (found.state == Preparation::State::Failed) return;
    const bool known = found.state == Preparation::State::Ready;
    // Until it is prepared: the voices its family names, or the one of a model that names none
    // and takes no recording; and recordings, when the family takes them.
    const std::string mode = known ? found.voice_mode : !model.presets.empty() ? "preset" : model.voice_cloning ? "" : "default";
    const bool recordings = known ? found.reference : model.voice_cloning;
    const bool with_language = !known || found.takes_language;

    std::vector<std::string> languages = model.languages;
    if (languages.empty()) languages.emplace_back();
    // A voice that speaks several languages is listed once for each, as "es-Vivian".
    const bool prefixed = languages.size() > 1;
    for (const std::string & language : languages) {
        const auto code = model.language_codes.find(language);
        const std::string engine_language = with_language && code != model.language_codes.end() ? code->second : std::string();
        const auto add = [&](VoiceInfo voice) {
            if (prefixed) voice.id = language + "-" + voice.id;
            if (!language.empty()) voice.language = language;
            voice.engine_language = engine_language;
            // A recording called as a voice the model has is not listed: the name is taken.
            if (!model.find_voice(voice.id)) model.voices.push_back(std::move(voice));
        };
        if (mode == "preset") {
            for (const std::string & preset : model.presets) {
                if (known && found.refuses(language, preset)) continue;
                VoiceInfo voice;
                voice.id = preset;
                voice.engine_id = preset;
                voice.name = preset;
                add(std::move(voice));
            }
        } else if (mode == "default" && !(known && found.refuses(language, {}))) {
            VoiceInfo voice;
            voice.id = "default";
            voice.name = model.name;
            voice.unnamed = true;
            add(std::move(voice));
        }
        if (recordings) {
            for (const ReferenceVoice & reference : references) {
                // A model that wants the words of the recording cannot use one that has none.
                if (model.reference_text == "required" && reference.text.empty()) continue;
                VoiceInfo voice;
                voice.id = reference.id;
                voice.name = reference.name.empty() ? reference.id : reference.name;
                voice.language = reference.language;
                voice.gender = reference.gender;
                voice.unnamed = true;
                voice.reference_audio = reference.audio;
                voice.reference_text = reference.text;
                add(std::move(voice));
            }
        }
    }
    if (model.voices.empty()) return;
    // The default: a voice of the model's own before a recording, and English when the model
    // speaks it, as the curated entries have it. Of the recordings, one that speaks the language
    // it was made in, which is where a cloned voice is itself; in English when there is such.
    const auto fitness = [&](const VoiceInfo & voice) {
        int points = starts_with_language(voice.language, "en") ? 2 : 0;
        if (voice.reference_audio.empty()) return points + 8;
        for (const ReferenceVoice & reference : references) {
            if (reference.audio != voice.reference_audio || reference.language.empty()) continue;
            const std::string_view primary = std::string_view(reference.language).substr(0, reference.language.find('-'));
            if (starts_with_language(voice.language, primary)) points += 3;
        }
        return points;
    };
    const VoiceInfo * chosen = &model.voices.front();
    int best = fitness(*chosen);
    for (const VoiceInfo & voice : model.voices) {
        if (const int points = fitness(voice); points > best) {
            chosen = &voice;
            best = points;
        }
    }
    model.default_voice = chosen->id;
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
    refresh_locked();
}

void Catalog::keep_families(const std::vector<std::string> & families) {
    std::lock_guard lock(mutex_);
    std::vector<std::shared_ptr<const ModelInfo>> kept;
    for (const auto & model : models_) {
        if (std::find(families.begin(), families.end(), model->family) != families.end()) kept.push_back(model);
    }
    if (kept.empty() || kept.size() == models_.size()) return;
    models_ = std::move(kept);
    const auto has = [this](const std::string & id) {
        return std::any_of(models_.begin(), models_.end(), [&](const auto & model) { return model->id == id; });
    };
    if (!has(default_model_)) default_model_ = models_.front()->id;
}

void Catalog::add_built_in(ModelInfo model) {
    model.built_in = true;
    model.installed = true;
    std::lock_guard lock(mutex_);
    auto snapshot = std::make_shared<const ModelInfo>(std::move(model));
    for (auto & existing : models_) {
        if (existing->id == snapshot->id) {
            existing = std::move(snapshot);
            return;
        }
    }
    models_.push_back(std::move(snapshot));
}

void Catalog::set_reference_voices(std::vector<ReferenceVoice> voices) {
    std::lock_guard lock(mutex_);
    references_ = std::move(voices);
    refresh_locked();
}

std::vector<ReferenceVoice> Catalog::reference_voices() const {
    std::lock_guard lock(mutex_);
    return references_;
}

void Catalog::set_preparation(const std::string & id, Preparation preparation) {
    std::lock_guard lock(mutex_);
    for (auto & snapshot : models_) {
        if (snapshot->id != id) continue;
        ModelInfo model = *snapshot;
        model.preparation = std::move(preparation);
        snapshot = std::make_shared<const ModelInfo>(std::move(model));
        refresh_locked();
        return;
    }
}

void Catalog::refresh_locked() {
    for (auto & snapshot : models_) {
        if (snapshot->built_in) continue;  // no files to look for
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
                // Preparing the model may have found that the engine opens another of its files.
                const bool other = model.preparation.state == Preparation::State::Ready && !model.preparation.entry.empty();
                model.entry_path = other ? root / platform::path_from_utf8(model.preparation.entry) : candidate;
                break;
            }
        }
        if (model.derived_voices) derive_voices(model, references_);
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
            if (candidate->installed && !candidate->built_in) {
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
        if (!candidate.derived_voices) return nullptr;
        // A voice listed once for each language, named without one: a recording in the language
        // it was made in, and any other voice in English, when the model speaks them.
        const VoiceInfo * chosen = nullptr;
        int best = -1;
        for (const VoiceInfo & listed : candidate.voices) {
            if (listed.language.empty() || listed.id != listed.language + "-" + voice) continue;
            int points = starts_with_language(listed.language, "en") ? 1 : 0;
            for (const ReferenceVoice & reference : references_) {
                if (reference.audio != listed.reference_audio || reference.language.empty()) continue;
                const std::string_view primary = std::string_view(reference.language).substr(0, reference.language.find('-'));
                if (starts_with_language(listed.language, primary)) points += 2;
            }
            if (points > best) {
                best = points;
                chosen = &listed;
            }
        }
        return chosen;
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
