#include "utts.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <new>
#include <string>
#include <vector>

#include "utts/core/error.h"
#include "utts/ipc/client.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

using utts::Error;
using utts::ErrorCode;
using utts::ipc::json;

// ---- Handles ---------------------------------------------------------------------------------

struct utts_client {
    std::unique_ptr<utts::ipc::Client> connection;
    std::string service_version;
    std::mutex error_mutex;
    std::string last_error;
};

struct utts_voice_list {
    std::deque<std::string> strings;  // a deque never moves its elements, so c_str() stays valid
    std::vector<utts_voice> items;
    const char * keep(std::string text) {
        strings.push_back(std::move(text));
        return strings.back().c_str();
    }
};

struct utts_model_list {
    std::deque<std::string> strings;
    std::vector<utts_model> items;
    const char * keep(std::string text) {
        strings.push_back(std::move(text));
        return strings.back().c_str();
    }
};

namespace {

thread_local std::string g_connect_error;

void set_error(utts_client * client, const std::string & message) {
    if (!client) {
        g_connect_error = message;
        return;
    }
    std::lock_guard lock(client->error_mutex);
    client->last_error = message;
}

// Runs `body` and turns every way it can fail into a status: nothing may unwind into C code.
template <typename Body>
utts_status guarded(utts_client * client, Body && body) noexcept {
    try {
        body();
        return UTTS_OK;
    } catch (const Error & e) {
        try {
            set_error(client, e.what());
        } catch (...) {
        }
        return static_cast<utts_status>(e.code());
    } catch (const json::exception &) {
        // Only reachable when a caller's string cannot be encoded as JSON.
        try {
            set_error(client, "a string argument is not valid UTF-8");
        } catch (...) {
        }
        return UTTS_INVALID_ARGUMENT;
    } catch (const std::bad_alloc &) {
        return UTTS_OUT_OF_MEMORY;
    } catch (const std::exception & e) {
        try {
            set_error(client, e.what());
        } catch (...) {
        }
        return UTTS_INTERNAL;
    } catch (...) {
        return UTTS_INTERNAL;
    }
}

bool has_text(const char * text) { return text && *text; }

// Copies a caller's versioned struct into one of the size this library was built with. Fields the
// caller's header did not have keep the defaults already in `out`.
template <typename T>
void read_versioned(const T * source, T & out, const char * what) {
    if (!source) return;
    if (source->struct_size < sizeof(uint32_t)) {
        throw Error(ErrorCode::InvalidArgument, std::string(what) + ": struct_size is not set; call the init function first");
    }
    std::memcpy(static_cast<void *>(&out), source, std::min<size_t>(source->struct_size, sizeof(T)));
    out.struct_size = static_cast<uint32_t>(sizeof(T));
}

std::filesystem::path path_from_utf8(const char * text) {
    const std::string value = text;
    return std::filesystem::path(std::u8string(value.begin(), value.end()));
}

// The directory this library (or, when linked statically, the program) was loaded from.
std::filesystem::path module_directory() {
#ifdef _WIN32
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&utts_abi_version), &module)) {
        return {};
    }
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) return {};
    buffer.resize(length);
    return std::filesystem::path(buffer).parent_path();
#else
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void *>(&utts_abi_version), &info) || !info.dli_fname) return {};
    std::error_code ec;
    const std::filesystem::path named(info.dli_fname);
    // The real file, behind any link: a program started through a link in /usr/bin has the
    // service next to the file the link leads to. For code linked into the program itself the
    // name is the one the program was started by, which may be a bare name found on the PATH.
    if (named.has_parent_path()) {
        const auto real = std::filesystem::canonical(named, ec);
        if (!ec) return real.parent_path();
    }
#ifdef __linux__
    const auto program = std::filesystem::canonical("/proc/self/exe", ec);
    if (!ec) return program.parent_path();
#endif
    return {};
#endif
}

// Where the service executable is expected relative to this library. Deliberately not taken from
// the environment or the registry: the library is loaded into other programs (speech clients,
// screen readers), and what they start must not be redirectable by per-process settings.
std::filesystem::path locate_service() {
    const std::filesystem::path base = module_directory();
    if (base.empty()) return {};
    const char * name = utts::ipc::service_executable_name();
    const std::filesystem::path candidates[] = {
        base / name,
        base.parent_path() / name,           // library in an architecture subdirectory (x86 next to x64)
        base.parent_path() / "bin" / name,   // lib/ next to bin/
        base.parent_path() / "libexec" / name,
    };
    std::error_code ec;
    for (const auto & candidate : candidates) {
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    }
    return {};
}

void copy_text(char * destination, size_t capacity, const std::string & text) {
    std::snprintf(destination, capacity, "%s", text.c_str());
}

const char * priority_name(int32_t priority) {
    switch (priority) {
        case UTTS_PRIORITY_NORMAL: return "normal";
        case UTTS_PRIORITY_INTERACTIVE: return "interactive";
        case UTTS_PRIORITY_BATCH: return "batch";
        default: throw Error(ErrorCode::InvalidArgument, "utts_speak: unknown priority");
    }
}

std::string join(const json & array) {
    std::string out;
    if (!array.is_array()) return out;
    for (const auto & value : array) {
        if (!value.is_string()) continue;
        if (!out.empty()) out += ',';
        out += value.get<std::string>();
    }
    return out;
}

}  // namespace

// ---- Library ---------------------------------------------------------------------------------

extern "C" {

uint32_t UTTS_CALL utts_abi_version(void) { return UTTS_ABI_VERSION; }

const char * UTTS_CALL utts_version(void) { return UTTS_VERSION_STRING; }

const char * UTTS_CALL utts_status_string(utts_status status) {
    if (status < UTTS_OK || status > UTTS_INTERNAL) return "unknown_error";
    return utts::to_string(static_cast<ErrorCode>(status));
}

// ---- Connection ------------------------------------------------------------------------------

void UTTS_CALL utts_connect_options_init(utts_connect_options * options) {
    if (!options) return;
    *options = utts_connect_options{};
    options->struct_size = static_cast<uint32_t>(sizeof(utts_connect_options));
    options->autostart = 1;
}

utts_status UTTS_CALL utts_connect(const utts_connect_options * options_in, utts_client ** client_out) {
    if (!client_out) {
        try {
            set_error(nullptr, "utts_connect: client is NULL");
        } catch (...) {
        }
        return UTTS_INVALID_ARGUMENT;
    }
    *client_out = nullptr;
    return guarded(nullptr, [&] {
        utts_connect_options options;
        utts_connect_options_init(&options);
        read_versioned(options_in, options, "utts_connect");

        utts::ipc::ConnectOptions connect;
        if (has_text(options.endpoint)) connect.endpoint = options.endpoint;
        connect.client_name = has_text(options.client_name) ? options.client_name : "sdk";
        if (options.timeout_ms > 0) connect.timeout_ms = options.timeout_ms;

        auto client = std::make_unique<utts_client>();
        if (options.autostart) {
            const std::filesystem::path service =
                has_text(options.service_path) ? path_from_utf8(options.service_path) : locate_service();
            client->connection = utts::ipc::connect_or_start(
                connect, service, options.startup_timeout_ms > 0 ? options.startup_timeout_ms : 15000);
        } else {
            client->connection = utts::ipc::Client::connect(connect);
        }
        client->service_version = client->connection->server_info().value("version", "");
        *client_out = client.release();
    });
}

void UTTS_CALL utts_disconnect(utts_client * client) {
    if (!client) return;
    try {
        client->connection->cancel();
        client->connection->close();
    } catch (...) {
    }
    delete client;
}

const char * UTTS_CALL utts_last_error(const utts_client * client) {
    if (!client) return g_connect_error.c_str();
    return client->last_error.c_str();
}

const char * UTTS_CALL utts_service_version(const utts_client * client) {
    return client ? client->service_version.c_str() : "";
}

// ---- Voices and models -----------------------------------------------------------------------

utts_status UTTS_CALL utts_voices(utts_client * client, const char * model, const char * language, utts_voice_list ** list_out) {
    if (!client || !list_out) return UTTS_INVALID_ARGUMENT;
    *list_out = nullptr;
    return guarded(client, [&] {
        json params = json::object();
        if (has_text(model)) params["model"] = model;
        if (has_text(language)) params["language"] = language;
        const json result = client->connection->call("voices", params);

        auto list = std::make_unique<utts_voice_list>();
        if (const auto voices = result.find("voices"); voices != result.end() && voices->is_array()) {
            list->items.reserve(voices->size());
            for (const auto & entry : *voices) {
                if (!entry.is_object()) continue;
                utts_voice voice{};
                voice.id = list->keep(entry.value("id", ""));
                voice.model = list->keep(entry.value("model", ""));
                voice.name = list->keep(entry.value("name", ""));
                voice.language = list->keep(entry.value("language", ""));
                voice.gender = list->keep(entry.value("gender", ""));
                voice.is_default = entry.value("default", false) ? 1 : 0;
                voice.installed = entry.value("installed", false) ? 1 : 0;
                list->items.push_back(voice);
            }
        }
        *list_out = list.release();
    });
}

size_t UTTS_CALL utts_voice_list_count(const utts_voice_list * list) { return list ? list->items.size() : 0; }

const utts_voice * UTTS_CALL utts_voice_list_get(const utts_voice_list * list, size_t index) {
    return list && index < list->items.size() ? &list->items[index] : nullptr;
}

void UTTS_CALL utts_voice_list_free(utts_voice_list * list) { delete list; }

utts_status UTTS_CALL utts_models(utts_client * client, utts_model_list ** list_out) {
    if (!client || !list_out) return UTTS_INVALID_ARGUMENT;
    *list_out = nullptr;
    return guarded(client, [&] {
        const json result = client->connection->call("models");
        auto list = std::make_unique<utts_model_list>();
        if (const auto models = result.find("models"); models != result.end() && models->is_array()) {
            list->items.reserve(models->size());
            for (const auto & entry : *models) {
                if (!entry.is_object()) continue;
                utts_model model{};
                model.id = list->keep(entry.value("id", ""));
                model.name = list->keep(entry.value("name", ""));
                model.family = list->keep(entry.value("family", ""));
                const auto license = entry.find("license");
                model.license = list->keep(license != entry.end() && license->is_object() ? license->value("spdx", "") : "");
                model.languages = list->keep(join(entry.value("languages", json::array())));
                model.default_voice = list->keep(entry.value("default_voice", ""));
                model.sample_rate = entry.value("sample_rate", 0);
                model.installed = entry.value("installed", false) ? 1 : 0;
                model.loaded = entry.value("loaded", false) ? 1 : 0;
                model.is_default = entry.value("default", false) ? 1 : 0;
                model.voice_count = entry.value("voice_count", 0u);
                model.download_bytes = entry.value("download_bytes", uint64_t{0});
                list->items.push_back(model);
            }
        }
        *list_out = list.release();
    });
}

size_t UTTS_CALL utts_model_list_count(const utts_model_list * list) { return list ? list->items.size() : 0; }

const utts_model * UTTS_CALL utts_model_list_get(const utts_model_list * list, size_t index) {
    return list && index < list->items.size() ? &list->items[index] : nullptr;
}

void UTTS_CALL utts_model_list_free(utts_model_list * list) { delete list; }

utts_status UTTS_CALL utts_load_model(utts_client * client, const char * model) {
    if (!client) return UTTS_INVALID_ARGUMENT;
    return guarded(client, [&] {
        json params = json::object();
        if (has_text(model)) params["model"] = model;
        // Loading a large model takes a while; the default call timeout is for quick queries.
        client->connection->call("load", params, 600000);
    });
}

utts_status UTTS_CALL utts_unload_model(utts_client * client, const char * model) {
    if (!client) return UTTS_INVALID_ARGUMENT;
    return guarded(client, [&] {
        json params = json::object();
        if (has_text(model)) params["model"] = model;
        client->connection->call("unload", params);
    });
}

// ---- Synthesis -------------------------------------------------------------------------------

void UTTS_CALL utts_speak_options_init(utts_speak_options * options) {
    if (!options) return;
    *options = utts_speak_options{};
    options->struct_size = static_cast<uint32_t>(sizeof(utts_speak_options));
    options->speed = 1.0f;
    options->volume = 1.0f;
}

utts_status UTTS_CALL utts_speak(utts_client * client, const utts_speak_options * options_in, const utts_callbacks * callbacks_in,
                                 utts_stats * stats) {
    if (!client) return UTTS_INVALID_ARGUMENT;
    return guarded(client, [&] {
        if (!options_in) throw Error(ErrorCode::InvalidArgument, "utts_speak: options is NULL");
        utts_speak_options options;
        utts_speak_options_init(&options);
        read_versioned(options_in, options, "utts_speak");
        if (!options.text) throw Error(ErrorCode::InvalidArgument, "utts_speak: options->text is required");
        if (stats && stats->struct_size < sizeof(uint32_t)) {
            throw Error(ErrorCode::InvalidArgument, "utts_speak: stats->struct_size is not set");
        }

        json params = {{"text", options.text}, {"speed", options.speed}, {"volume", options.volume}};
        if (has_text(options.model)) params["model"] = options.model;
        if (has_text(options.voice)) params["voice"] = options.voice;
        if (has_text(options.language)) params["language"] = options.language;
        params["priority"] = priority_name(options.priority);
        if (options.markdown) params["input_format"] = "markdown";
        if (options.has_seed) params["seed"] = options.seed;

        const utts_callbacks callbacks = callbacks_in ? *callbacks_in : utts_callbacks{};
        utts::ipc::Client::Handlers handlers;
        if (callbacks.on_start) {
            handlers.on_start = [&callbacks](int sample_rate, int channels) {
                callbacks.on_start(callbacks.user, sample_rate, channels);
            };
        }
        if (callbacks.on_segment) {
            handlers.on_segment = [&callbacks](const json & event) {
                const std::string text = event.value("text", "");
                utts_segment segment{};
                segment.index = event.value("index", 0u);
                segment.count = event.value("count", 0u);
                segment.text_offset = event.value("text_offset", uint64_t{0});
                segment.text_length = event.value("text_length", uint64_t{0});
                segment.audio_offset_frames = event.value("audio_offset_frames", uint64_t{0});
                segment.audio_frames = event.value("audio_frames", uint64_t{0});
                segment.text = text.c_str();
                callbacks.on_segment(callbacks.user, &segment);
            };
        }
        if (callbacks.on_audio) {
            handlers.on_audio = [&callbacks](const int16_t * samples, size_t count) {
                return callbacks.on_audio(callbacks.user, samples, count) == 0;
            };
        }

        const json result = client->connection->synthesize(params, handlers);
        if (!stats) return;

        utts_stats full{};
        full.sample_rate = result.value("sample_rate", 0);
        full.cancelled = result.value("cancelled", false) ? 1 : 0;
        full.segments = result.value("segments", 0u);
        full.audio_frames = result.value("audio_frames", uint64_t{0});
        full.audio_ms = result.value("audio_ms", 0.0);
        full.queue_ms = result.value("queue_ms", 0.0);
        full.load_ms = result.value("load_ms", 0.0);
        full.first_audio_ms = result.value("first_audio_ms", 0.0);
        full.synth_ms = result.value("synth_ms", 0.0);
        full.total_ms = result.value("total_ms", 0.0);
        full.rtf = result.value("rtf", 0.0);
        copy_text(full.model, sizeof(full.model), result.value("model", ""));
        copy_text(full.voice, sizeof(full.voice), result.value("voice", ""));
        copy_text(full.backend, sizeof(full.backend), result.value("backend", ""));
        // Write only as much as the caller's struct holds.
        const uint32_t caller_size = stats->struct_size;
        std::memcpy(static_cast<void *>(stats), &full, std::min<size_t>(caller_size, sizeof(full)));
        stats->struct_size = caller_size;
    });
}

void UTTS_CALL utts_cancel(utts_client * client) {
    if (!client) return;
    try {
        client->connection->cancel();
    } catch (...) {
    }
}

// ---- Everything else -------------------------------------------------------------------------

utts_status UTTS_CALL utts_call_json(utts_client * client, const char * method, const char * params_json, char ** result_json) {
    if (!client || !result_json) return UTTS_INVALID_ARGUMENT;
    *result_json = nullptr;
    return guarded(client, [&] {
        if (!has_text(method)) throw Error(ErrorCode::InvalidArgument, "utts_call_json: method is required");
        // Synthesis replies with a stream, not with one result; it has its own function.
        if (std::strcmp(method, "synthesize") == 0) {
            throw Error(ErrorCode::InvalidArgument, "utts_call_json: use utts_speak to synthesize");
        }
        json params = json::object();
        if (has_text(params_json)) {
            params = json::parse(params_json, nullptr, false);
            if (!params.is_object()) throw Error(ErrorCode::InvalidArgument, "utts_call_json: params_json must be a JSON object");
        }
        // Most methods answer at once. These do their work first: a large model takes a while to
        // load, and models that move to another drive take as long as copying them.
        int timeout_ms = 30000;
        if (std::strcmp(method, "load") == 0) timeout_ms = 10 * 60 * 1000;
        if (std::strcmp(method, "set_config") == 0 && params.contains("models_dir")) timeout_ms = 4 * 60 * 60 * 1000;
        const std::string text = client->connection->call(method, params, timeout_ms).dump();
        char * copy = static_cast<char *>(std::malloc(text.size() + 1));
        if (!copy) throw std::bad_alloc();
        std::memcpy(copy, text.c_str(), text.size() + 1);
        *result_json = copy;
    });
}

void UTTS_CALL utts_string_free(char * text) { std::free(text); }

}  // extern "C"
