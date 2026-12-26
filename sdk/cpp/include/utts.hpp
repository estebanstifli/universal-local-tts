// Universal Local TTS - client SDK, C++ interface.
//
// A header-only convenience layer over the C API in utts.h: RAII handles, std::string,
// std::function callbacks and exceptions. Requires C++17. Because everything here is inline and
// only the C ABI crosses the library boundary, it works with any compiler and standard library.
#ifndef UTTS_HPP
#define UTTS_HPP

#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "utts.h"

namespace utts::sdk {

class Error : public std::runtime_error {
public:
    Error(utts_status status, const std::string & message) : std::runtime_error(message), status_(status) {}
    utts_status status() const noexcept { return status_; }

private:
    utts_status status_;
};

struct Voice {
    std::string id;
    std::string model;
    std::string name;
    std::string language;
    std::string gender;
    bool is_default = false;
    bool installed = false;
};

struct Model {
    std::string id;
    std::string name;
    std::string family;
    std::string license;
    std::string languages;  // comma-separated BCP 47 tags
    std::string default_voice;
    int sample_rate = 0;
    bool installed = false;
    bool loaded = false;
    bool is_default = false;
    unsigned voice_count = 0;
    std::uint64_t download_bytes = 0;
};

struct SpeakOptions {
    std::string model;     // empty: the default model, or the one that owns `voice`
    std::string voice;     // empty: the model's default voice, or the first voice of `language`
    std::string language;  // empty: the voice's language
    float speed = 1.0f;    // must be positive; clamped to 0.25 .. 4.0
    float volume = 1.0f;   // 0.0 is silence; clamped to 2.0
    utts_priority priority = UTTS_PRIORITY_NORMAL;
    bool markdown = false;
    std::optional<std::int64_t> seed;
};

struct Segment {
    unsigned index = 0;
    unsigned count = 0;
    std::uint64_t text_offset = 0;
    std::uint64_t text_length = 0;
    std::uint64_t audio_offset_frames = 0;
    std::uint64_t audio_frames = 0;
    std::string text;
};

struct Stats {
    std::string model;
    std::string voice;
    std::string backend;
    int sample_rate = 0;
    bool cancelled = false;
    unsigned segments = 0;
    std::uint64_t audio_frames = 0;
    double audio_ms = 0;
    double queue_ms = 0;
    double load_ms = 0;
    double first_audio_ms = 0;
    double synth_ms = 0;
    double total_ms = 0;
    double rtf = 0;
};

struct Callbacks {
    // Once, before the first audio.
    std::function<void(int sample_rate, int channels)> on_start;
    // Before the audio of each segment.
    std::function<void(const Segment &)> on_segment;
    // Signed 16-bit mono samples. Return false to cancel the synthesis.
    std::function<bool(const std::int16_t * samples, std::size_t count)> on_audio;
};

struct ConnectOptions {
    std::string client_name = "sdk";
    std::string endpoint;       // empty: the current user's default endpoint
    int timeout_ms = 2000;
    bool autostart = true;      // start the service when it is not running
    std::string service_path;   // empty: next to the SDK library
    int startup_timeout_ms = 15000;
};

// A connection to the TTS service. One operation at a time; cancel() is safe from any thread.
class Client {
public:
    explicit Client(const ConnectOptions & options = {}) {
        utts_connect_options raw;
        utts_connect_options_init(&raw);
        raw.client_name = options.client_name.c_str();
        raw.endpoint = options.endpoint.empty() ? nullptr : options.endpoint.c_str();
        raw.timeout_ms = options.timeout_ms;
        raw.autostart = options.autostart ? 1 : 0;
        raw.service_path = options.service_path.empty() ? nullptr : options.service_path.c_str();
        raw.startup_timeout_ms = options.startup_timeout_ms;
        const utts_status status = utts_connect(&raw, &handle_);
        if (status != UTTS_OK) throw Error(status, utts_last_error(nullptr));
    }
    ~Client() { utts_disconnect(handle_); }
    Client(Client && other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
    Client & operator=(Client && other) noexcept {
        if (this != &other) {
            utts_disconnect(handle_);
            handle_ = std::exchange(other.handle_, nullptr);
        }
        return *this;
    }
    Client(const Client &) = delete;
    Client & operator=(const Client &) = delete;

    std::string service_version() const { return utts_service_version(handle_); }

    std::vector<Voice> voices(const std::string & model = {}, const std::string & language = {}) {
        utts_voice_list * list = nullptr;
        check(utts_voices(handle_, model.empty() ? nullptr : model.c_str(), language.empty() ? nullptr : language.c_str(), &list));
        std::vector<Voice> result;
        const std::size_t count = utts_voice_list_count(list);
        result.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            const utts_voice * raw = utts_voice_list_get(list, i);
            result.push_back(Voice{raw->id, raw->model, raw->name, raw->language, raw->gender, raw->is_default != 0, raw->installed != 0});
        }
        utts_voice_list_free(list);
        return result;
    }

    std::vector<Model> models() {
        utts_model_list * list = nullptr;
        check(utts_models(handle_, &list));
        std::vector<Model> result;
        const std::size_t count = utts_model_list_count(list);
        result.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            const utts_model * raw = utts_model_list_get(list, i);
            Model model;
            model.id = raw->id;
            model.name = raw->name;
            model.family = raw->family;
            model.license = raw->license;
            model.languages = raw->languages;
            model.default_voice = raw->default_voice;
            model.sample_rate = raw->sample_rate;
            model.installed = raw->installed != 0;
            model.loaded = raw->loaded != 0;
            model.is_default = raw->is_default != 0;
            model.voice_count = raw->voice_count;
            model.download_bytes = raw->download_bytes;
            result.push_back(std::move(model));
        }
        utts_model_list_free(list);
        return result;
    }

    // Empty: the default model.
    void load_model(const std::string & model = {}) { check(utts_load_model(handle_, model.empty() ? nullptr : model.c_str())); }
    // Empty: every loaded model.
    void unload_model(const std::string & model = {}) { check(utts_unload_model(handle_, model.empty() ? nullptr : model.c_str())); }

    // Synthesizes `text`, streaming to the callbacks on the calling thread. Returns when the audio
    // is complete or was cancelled (Stats::cancelled). An exception thrown by a callback cancels
    // the synthesis and is rethrown from here.
    Stats speak(const std::string & text, const SpeakOptions & options = {}, const Callbacks & callbacks = {}) {
        utts_speak_options raw;
        utts_speak_options_init(&raw);
        raw.text = text.c_str();
        raw.model = options.model.empty() ? nullptr : options.model.c_str();
        raw.voice = options.voice.empty() ? nullptr : options.voice.c_str();
        raw.language = options.language.empty() ? nullptr : options.language.c_str();
        raw.speed = options.speed;
        raw.volume = options.volume;
        raw.priority = options.priority;
        raw.markdown = options.markdown ? 1 : 0;
        raw.has_seed = options.seed ? 1 : 0;
        raw.seed = options.seed.value_or(0);

        // Exceptions must not travel through the C library: they are parked here and rethrown.
        struct Context {
            const Callbacks & callbacks;
            std::exception_ptr failure;
        } context{callbacks, nullptr};

        utts_callbacks c{};
        c.user = &context;
        if (callbacks.on_start) {
            c.on_start = [](void * user, std::int32_t sample_rate, std::int32_t channels) {
                auto & ctx = *static_cast<Context *>(user);
                if (ctx.failure) return;
                try {
                    ctx.callbacks.on_start(sample_rate, channels);
                } catch (...) {
                    ctx.failure = std::current_exception();
                }
            };
        }
        if (callbacks.on_segment) {
            c.on_segment = [](void * user, const utts_segment * raw_segment) {
                auto & ctx = *static_cast<Context *>(user);
                if (ctx.failure) return;
                try {
                    Segment segment;
                    segment.index = raw_segment->index;
                    segment.count = raw_segment->count;
                    segment.text_offset = raw_segment->text_offset;
                    segment.text_length = raw_segment->text_length;
                    segment.audio_offset_frames = raw_segment->audio_offset_frames;
                    segment.audio_frames = raw_segment->audio_frames;
                    segment.text = raw_segment->text;
                    ctx.callbacks.on_segment(segment);
                } catch (...) {
                    ctx.failure = std::current_exception();
                }
            };
        }
        // Always installed: it is also what stops the stream after another callback failed.
        c.on_audio = [](void * user, const std::int16_t * samples, std::size_t count) -> std::int32_t {
            auto & ctx = *static_cast<Context *>(user);
            if (ctx.failure) return 1;
            if (!ctx.callbacks.on_audio) return 0;
            try {
                return ctx.callbacks.on_audio(samples, count) ? 0 : 1;
            } catch (...) {
                ctx.failure = std::current_exception();
                return 1;
            }
        };

        utts_stats raw_stats{};
        raw_stats.struct_size = static_cast<std::uint32_t>(sizeof(raw_stats));
        const utts_status status = utts_speak(handle_, &raw, &c, &raw_stats);
        if (context.failure) std::rethrow_exception(context.failure);
        check(status);

        Stats stats;
        stats.model = raw_stats.model;
        stats.voice = raw_stats.voice;
        stats.backend = raw_stats.backend;
        stats.sample_rate = raw_stats.sample_rate;
        stats.cancelled = raw_stats.cancelled != 0;
        stats.segments = raw_stats.segments;
        stats.audio_frames = raw_stats.audio_frames;
        stats.audio_ms = raw_stats.audio_ms;
        stats.queue_ms = raw_stats.queue_ms;
        stats.load_ms = raw_stats.load_ms;
        stats.first_audio_ms = raw_stats.first_audio_ms;
        stats.synth_ms = raw_stats.synth_ms;
        stats.total_ms = raw_stats.total_ms;
        stats.rtf = raw_stats.rtf;
        return stats;
    }

    // Stops the synthesis in progress, if any. Safe from any thread.
    void cancel() noexcept { utts_cancel(handle_); }

    // Calls a service method by name; parameters and result are JSON text.
    std::string call(const std::string & method, const std::string & params_json = "{}") {
        char * raw = nullptr;
        check(utts_call_json(handle_, method.c_str(), params_json.c_str(), &raw));
        std::string result = raw ? raw : "";
        utts_string_free(raw);
        return result;
    }

    utts_client * native_handle() const noexcept { return handle_; }

private:
    void check(utts_status status) const {
        if (status != UTTS_OK) throw Error(status, utts_last_error(handle_));
    }

    utts_client * handle_ = nullptr;
};

}  // namespace utts::sdk

#endif  // UTTS_HPP
