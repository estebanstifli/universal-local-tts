#include "utts/api/api.h"

#include <cmath>
#include <cstdint>
#include <fstream>
#include <map>
#include <set>

#include "utts/core/log.h"

namespace utts::api {

namespace {

double mib(uint64_t bytes) { return std::round(static_cast<double>(bytes) / (1024.0 * 1024.0) * 10.0) / 10.0; }

double round1(double value) { return std::round(value * 10.0) / 10.0; }

json license_json(const LicenseInfo & license) {
    return {{"spdx", license.spdx}, {"url", license.url}, {"commercial_use", license.commercial_use}, {"notes", license.notes}};
}

std::string string_field(const json & params, const char * key) {
    const auto it = params.find(key);
    if (it == params.end() || it->is_null()) return {};
    if (!it->is_string()) throw Error(ErrorCode::InvalidArgument, std::string("'") + key + "' must be a string");
    return it->get<std::string>();
}

float number_field(const json & params, const char * key, float fallback) {
    const auto it = params.find(key);
    if (it == params.end() || it->is_null()) return fallback;
    if (!it->is_number()) throw Error(ErrorCode::InvalidArgument, std::string("'") + key + "' must be a number");
    return it->get<float>();
}

}  // namespace

json error_body(ErrorCode code, const std::string & message) {
    return {{"code", static_cast<int>(code)}, {"name", to_string(code)}, {"message", message}};
}

json to_json(const SynthesisStats & stats) {
    return {{"model", stats.model},
            {"voice", stats.voice},
            {"backend", stats.backend},
            {"sample_rate", stats.sample_rate},
            {"audio_frames", stats.audio_frames},
            {"segments", stats.segments},
            {"audio_ms", round1(stats.audio_ms)},
            {"queue_ms", round1(stats.queue_ms)},
            {"load_ms", round1(stats.load_ms)},
            {"first_audio_ms", round1(stats.first_audio_ms)},
            {"synth_ms", round1(stats.synth_ms)},
            {"total_ms", round1(stats.total_ms)},
            {"rtf", std::round(stats.rtf * 1000.0) / 1000.0},
            {"cancelled", stats.cancelled}};
}

json to_json(const SegmentInfo & segment) {
    return {{"index", segment.index},
            {"count", segment.count},
            {"text_offset", segment.text_offset},
            {"text_length", segment.text_length},
            {"audio_offset_frames", segment.audio_offset_frames},
            {"audio_frames", segment.audio_frames},
            {"text", segment.text}};
}

SynthesisRequest parse_synthesis(const json & params, const std::string & default_client) {
    if (!params.is_object()) throw Error(ErrorCode::InvalidArgument, "synthesis parameters must be a JSON object");
    SynthesisRequest request;
    const auto text = params.find("text");
    if (text == params.end() || !text->is_string()) throw Error(ErrorCode::InvalidArgument, "'text' is required and must be a string");
    request.text = text->get<std::string>();
    request.model = string_field(params, "model");
    request.voice = string_field(params, "voice");
    request.language = string_field(params, "language");
    request.speed = number_field(params, "speed", 1.0f);
    request.volume = number_field(params, "volume", 1.0f);

    const std::string priority = string_field(params, "priority");
    if (priority.empty() || priority == "normal") request.priority = Priority::Normal;
    else if (priority == "interactive") request.priority = Priority::Interactive;
    else if (priority == "batch") request.priority = Priority::Batch;
    else throw Error(ErrorCode::InvalidArgument, "'priority' must be interactive, normal or batch");

    const std::string format = string_field(params, "input_format");
    if (format.empty() || format == "plain" || format == "text") request.input_format = InputFormat::Plain;
    else if (format == "markdown") request.input_format = InputFormat::Markdown;
    else throw Error(ErrorCode::InvalidArgument, "'input_format' must be plain or markdown");

    if (const auto streaming = params.find("streaming"); streaming != params.end() && !streaming->is_null()) {
        if (!streaming->is_boolean()) throw Error(ErrorCode::InvalidArgument, "'streaming' must be a boolean");
        request.streaming = streaming->get<bool>();
    }
    if (const auto seed = params.find("seed"); seed != params.end() && !seed->is_null()) {
        if (!seed->is_number_integer()) throw Error(ErrorCode::InvalidArgument, "'seed' must be an integer");
        request.seed = seed->get<int64_t>();
    }
    if (const auto options = params.find("options"); options != params.end() && !options->is_null()) {
        if (!options->is_object()) throw Error(ErrorCode::InvalidArgument, "'options' must be an object");
        for (const auto & [key, value] : options->items()) {
            if (value.is_object() || value.is_array()) {
                throw Error(ErrorCode::InvalidArgument, "option '" + key + "' must be a string, number or boolean");
            }
            request.options[key] = value.is_string() ? value.get<std::string>() : value.dump();
        }
    }
    request.client = string_field(params, "client");
    if (request.client.empty()) request.client = default_client;
    return request;
}

Api::Api(TtsService & service) : service_(service) {
    std::ifstream manifest(platform::executable_dir() / "audiocpp-build.json", std::ios::binary);
    if (manifest) {
        engine_build_ = json::parse(manifest, nullptr, false, true);
        if (engine_build_.is_discarded() || !engine_build_.is_object()) engine_build_ = json();
    }
}

json Api::call(const std::string & method, const json & params) {
    const json & args = params.is_object() ? params : json::object();
    if (method == "status") return status();
    if (method == "models") return models();
    if (method == "voices") return voices(string_field(args, "model"), string_field(args, "language"));
    if (method == "languages") return languages();
    if (method == "devices") return devices();
    if (method == "memory") return memory();
    if (method == "metrics") return metrics();
    if (method == "load") return load(string_field(args, "model"));
    if (method == "unload") return unload(string_field(args, "model"));
    if (method == "cancel") return cancel(args);
    if (method == "refresh") return refresh();
    if (method == "download") return download(string_field(args, "model"));
    if (method == "downloads") return downloads();
    if (method == "cancel_download") return cancel_download(string_field(args, "model"));
    if (method == "remove") return remove(string_field(args, "model"));
    if (method == "prepare") return prepare(string_field(args, "model"));
    if (method == "recordings") return recordings();
    if (method == "config") return config();
    if (method == "set_config") return set_config(args);
    throw Error(ErrorCode::NotFound, "unknown method '" + method + "'");
}

json Api::status() {
    const ServiceConfig & config = service_.config();
    json loaded = json::array();
    for (const LoadedModelStatus & model : service_.loaded_models()) loaded.push_back(model.id);
    const ServiceMetrics metrics = service_.metrics();
    json result = {
        {"service", "universal-local-tts"},
        {"version", UTTS_VERSION_STRING},
        {"uptime_seconds", std::round(metrics.uptime_seconds)},
        {"engine", {{"name", service_.engine().name()}, {"version", service_.engine().version()}}},
        {"default_model", service_.catalog().default_model()},
        {"loaded_models", loaded},
        {"active_jobs", metrics.active_jobs},
        {"backend", config.backend},
        {"threads", config.effective_threads()},
    };
    if (status_extension_) result.update(status_extension_());
    return result;
}

namespace {

json preparation_json(const Preparation & found) {
    json result = {{"state", to_string(found.state)}};
    if (found.state == Preparation::State::Failed) result["error"] = found.error;
    if (found.state == Preparation::State::Ready || found.state == Preparation::State::Failed) {
        result["backend"] = found.state == Preparation::State::Ready ? found.backend : found.asked_backend;
        result["at"] = found.at;
    }
    if (found.state == Preparation::State::Ready) {
        result["own_voices"] = found.voice_mode;
        result["recorded_voices"] = found.reference;
        result["sample_rate"] = found.sample_rate;
        result["channels"] = found.channels;
        result["load_ms"] = round1(found.load_ms);
        result["first_sentence_ms"] = round1(found.synth_ms);
        result["first_sentence_audio_ms"] = round1(found.audio_ms);
        // The model stopped before the end of that sentence: it may cut what it reads.
        result["cut_short"] = found.cut_short;
    }
    return result;
}

}  // namespace

json Api::engine_backends() const {
    json backends = json::array({"cpu"});
    if (!engine_build_.is_object()) return backends;
    const std::string built = engine_build_.value("backend", "cpu");
    if (built == "cpu") return backends;
    if (engine_build_.value("plugins", false)) {
        // The backend is a library of its own beside the engine's, which looks for it when it
        // starts: a copy of the program without that file runs on the processor alone.
        bool there = false;
        const std::filesystem::path program = platform::executable_dir();
        for (const std::filesystem::path & folder : {program, program.parent_path() / "lib", program.parent_path() / "Frameworks"}) {
            for (const char * name : {"ggml-{}.dll", "libggml-{}.so", "libggml-{}.dylib"}) {
                std::string file(name);
                file.replace(file.find("{}"), 2, built);
                std::error_code ec;
                there = there || std::filesystem::exists(folder / file, ec);
            }
        }
        if (!there) return backends;
    }
    backends.push_back(built);
    return backends;
}

json Api::models() {
    std::set<std::string> loaded;
    for (const LoadedModelStatus & model : service_.loaded_models()) loaded.insert(model.id);
    const std::string default_model = service_.catalog().default_model();
    const std::string download_base = service_.config().download_base_url;
    json list = json::array();
    for (const auto & model : service_.catalog().models()) {
        list.push_back({
            {"id", model->id},
            {"name", model->name},
            {"description", model->description},
            {"family", model->family},
            {"tier", model->tier},
            {"precision", model->precision},
            {"verified", model->verified},
            // How far along audio.cpp says the family is, for the models nobody here has tried.
            {"status", model->status},
            {"installed", model->installed},
            {"preparation", preparation_json(model->preparation)},
            {"loaded", loaded.count(model->id) > 0},
            {"default", model->id == default_model},
            {"license", license_json(model->license)},
            {"sample_rate", model->output_sample_rate()},  // 0: not known until the model is prepared
            {"languages", model->languages},
            {"backends", model->backends},
            {"capabilities", {{"streaming", model->streaming},
                              {"voice_cloning", model->voice_cloning},
                              {"reference_text", model->reference_text}}},
            {"download_bytes", model->download_bytes},
            // Where a download comes from, to show before asking for one.
            {"source", model->repo.empty() ? std::string() : download_base + "/" + model->repo},
            {"memory", {{"ram_mb", model->ram_mb}, {"vram_mb", model->vram_mb}}},
            {"default_voice", model->default_voice},
            {"voice_count", model->voices.size()},
        });
    }
    return {{"models", list}};
}

json Api::voices(const std::string & model_filter, const std::string & language_filter) {
    if (!model_filter.empty() && !service_.catalog().find_model(model_filter)) {
        throw Error(ErrorCode::NotFound, "unknown model '" + model_filter + "'");
    }
    const auto matches_language = [&](const std::string & language) {
        if (language_filter.empty()) return true;
        if (language.size() < language_filter.size()) return false;
        for (size_t i = 0; i < language_filter.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(language[i])) !=
                std::tolower(static_cast<unsigned char>(language_filter[i]))) {
                return false;
            }
        }
        // "es" matches "es-ES" but not "est".
        return language.size() == language_filter.size() || language[language_filter.size()] == '-';
    };
    json list = json::array();
    for (const auto & model : service_.catalog().models()) {
        if (!model_filter.empty() && model->id != model_filter) continue;
        for (const VoiceInfo & voice : model->voices) {
            if (!matches_language(voice.language)) continue;
            list.push_back({
                {"id", voice.id},
                {"model", model->id},
                {"name", voice.name},
                {"language", voice.language},
                {"gender", voice.gender},
                // The voice of a recording of the voice store, which the model clones.
                {"recorded", !voice.reference_audio.empty()},
                {"default", voice.id == model->default_voice},
                {"installed", model->installed},
            });
        }
    }
    return {{"voices", list}};
}

json Api::languages() {
    struct Entry {
        std::set<std::string> models;
        size_t voices = 0;
        bool installed = false;
    };
    std::map<std::string, Entry> by_language;
    for (const auto & model : service_.catalog().models()) {
        for (const VoiceInfo & voice : model->voices) {
            Entry & entry = by_language[voice.language];
            entry.models.insert(model->id);
            entry.voices += 1;
            entry.installed = entry.installed || model->installed;
        }
    }
    json list = json::array();
    for (const auto & [language, entry] : by_language) {
        list.push_back({{"language", language}, {"models", entry.models}, {"voices", entry.voices}, {"installed", entry.installed}});
    }
    return {{"languages", list}};
}

json Api::devices() {
    const ServiceConfig & config = service_.config();
    // audio.cpp has no device enumeration. What can be reported truthfully: the backend the engine
    // library was compiled with, the GPUs the operating system sees, and what is in use.
    json gpus = json::array();
    for (const platform::GpuInfo & gpu : platform::enumerate_gpus()) {
        if (gpu.software) continue;
        gpus.push_back({{"name", gpu.name},
                        {"vendor", gpu.vendor},
                        {"dedicated_memory_mb", mib(gpu.dedicated_memory_bytes)},
                        {"shared_memory_mb", mib(gpu.shared_memory_bytes)}});
    }
    json in_use = json::array();
    for (const LoadedModelStatus & model : service_.loaded_models()) {
        in_use.push_back({{"model", model.id}, {"backend", model.backend}, {"threads", model.threads}});
    }
    return {
        {"engine", {{"name", service_.engine().name()},
                    {"version", service_.engine().version()},
                    {"backends", engine_backends()},
                    {"families", service_.engine().families()},
                    {"build", engine_build_.is_object() ? engine_build_ : json::object()}}},
        {"configured", {{"backend", config.backend}, {"device", config.device}, {"threads", config.effective_threads()}}},
        {"cpu", {{"physical_cores", platform::physical_core_count()}}},
        {"gpus", gpus},
        {"in_use", in_use},
    };
}

json Api::memory() {
    const ServiceConfig & config = service_.config();
    const platform::ProcessMemory process = platform::process_memory();
    const platform::MemoryInfo system = platform::system_memory();
    json loaded = json::array();
    for (const LoadedModelStatus & model : service_.loaded_models()) {
        loaded.push_back({{"id", model.id},
                          {"family", model.family},
                          {"backend", model.backend},
                          {"threads", model.threads},
                          {"load_ms", round1(model.load_ms)},
                          {"idle_seconds", round1(model.idle_seconds)},
                          {"requests", model.requests},
                          {"resident_delta_mb", mib(model.resident_delta_bytes)}});
    }
    return {
        {"process", {{"resident_mb", mib(process.resident_bytes)},
                     {"peak_resident_mb", mib(process.peak_resident_bytes)},
                     {"private_mb", mib(process.private_bytes)}}},
        {"system", {{"total_mb", mib(system.total_bytes)}, {"available_mb", mib(system.available_bytes)}}},
        {"loaded_models", loaded},
        {"limits", {{"max_loaded_models", config.max_loaded_models},
                    {"idle_unload_seconds", config.idle_unload_seconds},
                    {"min_free_memory_mb", config.min_free_memory_mb}}},
    };
}

json Api::metrics() {
    const ServiceMetrics metrics = service_.metrics();
    return {
        {"uptime_seconds", round1(metrics.uptime_seconds)},
        {"requests", {{"total", metrics.requests_total},
                      {"completed", metrics.requests_completed},
                      {"cancelled", metrics.requests_cancelled},
                      {"failed", metrics.requests_failed},
                      {"active", metrics.active_jobs}}},
        {"segments_total", metrics.segments_total},
        {"audio_seconds_total", round1(metrics.audio_ms_total / 1000.0)},
        {"synthesis_seconds_total", round1(metrics.synth_ms_total / 1000.0)},
        {"average_rtf", metrics.audio_ms_total > 0 ? std::round(metrics.synth_ms_total / metrics.audio_ms_total * 1000.0) / 1000.0 : 0.0},
        {"last", {{"load_ms", round1(metrics.last_load_ms)},
                  {"first_audio_ms", round1(metrics.last_first_audio_ms)},
                  {"rtf", std::round(metrics.last_rtf * 1000.0) / 1000.0}}},
        {"models", {{"loads", metrics.model_loads}, {"unloads", metrics.model_unloads}}},
        {"memory", {{"resident_mb", mib(metrics.process_memory.resident_bytes)},
                    {"private_mb", mib(metrics.process_memory.private_bytes)},
                    {"system_available_mb", mib(metrics.system_memory.available_bytes)}}},
    };
}

json Api::load(const std::string & model) {
    service_.load_model(model);
    const std::string id = model.empty() ? service_.catalog().default_model() : model;
    for (const LoadedModelStatus & status : service_.loaded_models()) {
        if (status.id == id) {
            return {{"loaded", id}, {"backend", status.backend}, {"threads", status.threads}, {"load_ms", round1(status.load_ms)}};
        }
    }
    return {{"loaded", id}};
}

json Api::unload(const std::string & model) {
    if (model.empty()) return {{"unloaded", service_.unload_all()}};
    if (!service_.catalog().find_model(model)) throw Error(ErrorCode::NotFound, "unknown model '" + model + "'");
    return {{"unloaded", service_.unload_model(model) ? 1 : 0}};
}

json Api::cancel(const json & params) {
    if (const auto id = params.find("id"); id != params.end() && !id->is_null()) {
        if (!id->is_number_unsigned()) throw Error(ErrorCode::InvalidArgument, "'id' must be a job id");
        return {{"cancelled", service_.cancel(id->get<uint64_t>()) ? 1 : 0}};
    }
    return {{"cancelled", service_.cancel_all(string_field(params, "client"))}};
}

json Api::refresh() {
    // The voice store too: recordings come and go as files, like models put there by hand.
    const size_t recordings = service_.refresh_voices();
    service_.catalog().refresh();
    size_t installed = 0;
    for (const auto & model : service_.catalog().models()) installed += model->installed ? 1 : 0;
    return {{"installed", installed}, {"recordings", recordings}};
}

json Api::prepare(const std::string & model) {
    const std::string id = service_.catalog().named_model(model)->id;
    service_.prepare_model(id);
    return {{"model", id}, {"preparation", preparation_json(service_.catalog().find_model(id)->preparation)}};
}

json Api::recordings() {
    const ServiceConfig settings = service_.config();
    json list = json::array();
    for (const ReferenceVoice & voice : service_.catalog().reference_voices()) {
        list.push_back({{"id", voice.id},
                        {"name", voice.name},
                        {"language", voice.language},
                        {"gender", voice.gender},
                        {"has_text", !voice.text.empty()},
                        {"shipped", voice.shipped}});
    }
    // Where a recording of one's own goes: "<name>.wav", and its words in "prompt_text".
    return {{"recordings", list}, {"folder", platform::utf8_from_path(settings.voices_dir)}};
}

json to_json(const DownloadStatus & status) {
    json result = {
        {"model", status.model},
        {"state", to_string(status.state)},
        {"bytes_done", status.bytes_done},
        {"bytes_total", status.bytes_total},
        {"bytes_per_second", std::round(status.bytes_per_second)},
    };
    if (status.state == DownloadStatus::State::Failed) result["error"] = error_body(status.code, status.error);
    return result;
}

json Api::config() {
    const ServiceConfig settings = service_.config();
    json model_dirs = json::array();
    for (const auto & dir : settings.model_dirs) model_dirs.push_back(platform::utf8_from_path(dir));
    return {
        {"default_model", service_.catalog().default_model()},
        // Where models are installed, and every folder they are looked for in, that one first.
        {"models_dir", settings.model_dirs.empty() ? std::string() : platform::utf8_from_path(settings.model_dirs.front())},
        {"model_dirs", model_dirs},
        {"backend", settings.backend},
        {"device", settings.device},
        {"threads", settings.threads},  // 0: chosen by the service
        {"effective_threads", settings.effective_threads()},
        {"max_loaded_models", settings.max_loaded_models},
        {"idle_unload_seconds", settings.idle_unload_seconds},
        {"min_free_memory_mb", settings.min_free_memory_mb},
        // What `backend` may be set to, and which of those the engine library was built with.
        {"backends", known_backends()},
        {"engine_backends", engine_backends()},
        // Where changes are kept. Empty: they last until the service stops.
        {"file", platform::utf8_from_path(settings.file)},
    };
}

json Api::set_config(const json & changes) {
    if (!changes.is_object() || changes.empty()) {
        throw Error(ErrorCode::InvalidArgument, "set_config needs an object with the settings to change");
    }
    SettingsChange change;
    const auto number = [](const json & value, const std::string & key) {
        if (!value.is_number_integer()) throw Error(ErrorCode::InvalidArgument, key + " must be a whole number");
        const int64_t wide = value.get<int64_t>();
        if (wide < INT32_MIN || wide > INT32_MAX) throw Error(ErrorCode::InvalidArgument, key + " is out of range");
        return static_cast<int>(wide);
    };
    const auto text = [](const json & value, const std::string & key) {
        if (!value.is_string()) throw Error(ErrorCode::InvalidArgument, key + " must be a string");
        return value.get<std::string>();
    };
    for (const auto & [key, value] : changes.items()) {
        if (key == "default_model") {
            // A name clients may use for a model, such as an alias, is as good as its id.
            const std::string name = text(value, key);
            change.default_model = name.empty() ? name : service_.catalog().named_model(name)->id;
        } else if (key == "backend") {
            change.backend = text(value, key);
        } else if (key == "device") {
            change.device = number(value, key);
        } else if (key == "threads") {
            change.threads = number(value, key);
        } else if (key == "max_loaded_models") {
            change.max_loaded_models = number(value, key);
        } else if (key == "idle_unload_seconds") {
            change.idle_unload_seconds = number(value, key);
        } else if (key == "min_free_memory_mb") {
            change.min_free_memory_mb = number(value, key);
        } else if (key == "models_dir") {
            change.models_dir = text(value, key);
        } else {
            throw Error(ErrorCode::InvalidArgument,
                        "'" + key + "' cannot be changed while the service runs. What can: default_model, backend, device, "
                                    "threads, max_loaded_models, idle_unload_seconds, min_free_memory_mb, models_dir");
        }
    }
    Relocation relocation;
    service_.change_settings(change, &relocation);
    json result = config();
    if (change.models_dir) {
        // What became of the models that were in the folder before.
        json left = json::array();
        for (const Relocation::Left & model : relocation.left) left.push_back({{"model", model.model}, {"reason", model.reason}});
        result["models_moved"] = {{"changed", relocation.changed},
                                  {"from", platform::utf8_from_path(relocation.from)},
                                  {"to", platform::utf8_from_path(relocation.to)},
                                  {"moved", relocation.moved},
                                  {"left", left},
                                  {"bytes", relocation.bytes_moved}};
    }
    return result;
}

json Api::download(const std::string & model) { return to_json(service_.downloads().start(model)); }

json Api::downloads() {
    json list = json::array();
    for (const DownloadStatus & status : service_.downloads().list()) list.push_back(to_json(status));
    return {{"downloads", list}};
}

json Api::cancel_download(const std::string & model) { return {{"cancelled", service_.downloads().cancel(model)}}; }

json Api::remove(const std::string & model) {
    // Never "the default model": what is deleted is named.
    if (model.empty()) throw Error(ErrorCode::InvalidArgument, "'model' is required");
    const std::string id = service_.catalog().named_model(model)->id;
    return {{"model", id}, {"bytes_freed", service_.remove_model(id)}};
}

}  // namespace utts::api
