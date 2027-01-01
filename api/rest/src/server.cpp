#include "utts/rest/server.h"

#ifndef CPPHTTPLIB_THREAD_POOL_COUNT
#define CPPHTTPLIB_THREAD_POOL_COUNT 8
#endif
#include <httplib.h>

#include <atomic>
#include <fstream>
#include <sstream>
#include <thread>

#include "utts/core/audio/mp3.h"
#include "utts/core/audio/pcm.h"
#include "utts/core/log.h"
#include "utts/rest/security.h"

namespace utts::rest {

using api::json;

namespace {

constexpr auto kDisconnectCheck = std::chrono::milliseconds(500);

int http_status(ErrorCode code) {
    switch (code) {
        case ErrorCode::Ok: return 200;
        case ErrorCode::InvalidArgument:
        case ErrorCode::Unsupported: return 400;
        case ErrorCode::Unauthorized: return 401;
        case ErrorCode::NotFound:
        case ErrorCode::ModelNotInstalled: return 404;
        case ErrorCode::Busy: return 429;
        case ErrorCode::OutOfMemory: return 503;
        case ErrorCode::Timeout: return 504;
        case ErrorCode::Cancelled: return 499;
        default: return 500;
    }
}

const char * error_type(int status) {
    if (status == 401 || status == 403) return "authentication_error";
    if (status == 404) return "not_found_error";
    if (status == 429) return "rate_limit_error";
    if (status >= 500) return "server_error";
    return "invalid_request_error";
}

// OpenAI's error envelope, so OpenAI client libraries surface the message.
void set_error(httplib::Response & response, int status, const std::string & message, const std::string & code,
               const char * param = nullptr) {
    json error = {{"message", message}, {"type", error_type(status)}, {"code", code}};
    error["param"] = param ? json(param) : json(nullptr);
    response.status = status;
    response.set_content(json{{"error", error}}.dump(), "application/json");
}

void set_error(httplib::Response & response, const Error & error, const char * param = nullptr) {
    set_error(response, http_status(error.code()), error.what(), to_string(error.code()), param);
}

void set_json(httplib::Response & response, const json & body) {
    response.status = 200;
    response.set_content(body.dump(), "application/json");
}

std::string base64(const uint8_t * data, size_t size) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((size + 2) / 3 * 4);
    for (size_t i = 0; i < size; i += 3) {
        const uint32_t a = data[i];
        const uint32_t b = i + 1 < size ? data[i + 1] : 0;
        const uint32_t c = i + 2 < size ? data[i + 2] : 0;
        const uint32_t triple = (a << 16) | (b << 8) | c;
        out.push_back(alphabet[(triple >> 18) & 0x3F]);
        out.push_back(alphabet[(triple >> 12) & 0x3F]);
        out.push_back(i + 1 < size ? alphabet[(triple >> 6) & 0x3F] : '=');
        out.push_back(i + 2 < size ? alphabet[triple & 0x3F] : '=');
    }
    return out;
}

struct SpeechParams {
    SynthesisRequest request;
    std::string format = "mp3";   // what is actually produced: mp3, wav or pcm. OpenAI's default is mp3
    std::string requested_format; // what the client asked for
    bool stream = false;
    bool sse = false;
};

// Maps the OpenAI request body onto a synthesis request. Throws Error(InvalidArgument); `param`
// names the offending field.
SpeechParams parse_speech(const json & body, const char *& param) {
    param = nullptr;
    if (!body.is_object()) throw Error(ErrorCode::InvalidArgument, "the request body must be a JSON object");

    param = "input";
    const auto input = body.find("input");
    if (input == body.end() || !input->is_string()) throw Error(ErrorCode::InvalidArgument, "'input' is required and must be a string");
    if (input->get<std::string>().find_first_not_of(" \t\r\n") == std::string::npos) {
        throw Error(ErrorCode::InvalidArgument, "'input' must not be empty");
    }

    json mapped = json::object();
    mapped["text"] = *input;
    for (const char * key : {"model", "language", "volume", "priority", "input_format", "seed", "options"}) {
        if (const auto it = body.find(key); it != body.end()) mapped[key] = *it;
    }
    // OpenAI accepts a voice name or {"id": "..."}.
    param = "voice";
    if (const auto voice = body.find("voice"); voice != body.end() && !voice->is_null()) {
        if (voice->is_string()) mapped["voice"] = *voice;
        else if (voice->is_object() && voice->contains("id") && (*voice)["id"].is_string()) mapped["voice"] = (*voice)["id"];
        else throw Error(ErrorCode::InvalidArgument, "'voice' must be a voice id");
    }
    param = "speed";
    if (const auto speed = body.find("speed"); speed != body.end() && !speed->is_null()) {
        if (!speed->is_number() || speed->get<double>() < 0.25 || speed->get<double>() > 4.0) {
            throw Error(ErrorCode::InvalidArgument, "'speed' must be a number between 0.25 and 4.0");
        }
        mapped["speed"] = *speed;
    }

    SpeechParams params;
    param = "response_format";
    if (const auto format = body.find("response_format"); format != body.end() && !format->is_null()) {
        if (!format->is_string()) throw Error(ErrorCode::InvalidArgument, "'response_format' must be a string");
        params.requested_format = format->get<std::string>();
        if (params.requested_format == "pcm" || params.requested_format == "mp3" || params.requested_format == "wav") {
            params.format = params.requested_format;
        } else if (params.requested_format == "opus" || params.requested_format == "aac" || params.requested_format == "flac") {
            // No encoder for these ships with the service. The reply says what it really is.
            params.format = "wav";
        } else {
            throw Error(ErrorCode::InvalidArgument, "'response_format' must be one of wav, pcm, mp3, opus, aac, flac");
        }
    }
    param = "stream_format";
    if (const auto format = body.find("stream_format"); format != body.end() && !format->is_null()) {
        const std::string value = format->is_string() ? format->get<std::string>() : "";
        if (value == "sse") params.sse = true;
        else if (value != "audio") throw Error(ErrorCode::InvalidArgument, "'stream_format' must be audio or sse");
    }
    param = "stream";
    if (const auto stream = body.find("stream"); stream != body.end() && !stream->is_null()) {
        if (!stream->is_boolean()) throw Error(ErrorCode::InvalidArgument, "'stream' must be a boolean");
        params.stream = stream->get<bool>();
    }
    // Raw PCM has no header to finalize, so it is always sent as it is produced, like OpenAI does.
    if (params.format == "pcm" || params.sse) params.stream = true;

    param = nullptr;
    params.request = api::parse_synthesis(mapped, "rest");
    params.request.streaming = params.stream;
    return params;
}

std::string content_type_for(const std::string & format, int sample_rate) {
    if (format == "pcm") return "audio/pcm;rate=" + std::to_string(sample_rate) + ";channels=1";
    if (format == "mp3") return audio::kMp3ContentType;
    return "audio/wav";
}

// A synthesis being streamed to an HTTP client. Shared between the handler and httplib's content
// provider callbacks; cancelling on destruction covers every way a response can end early.
struct SpeechStream {
    std::shared_ptr<SynthesisJob> job;
    SpeechParams params;
    AudioFormat format;
    std::unique_ptr<audio::Mp3Encoder> encoder;  // of a streamed MP3
    std::vector<uint8_t> encoded;                // what it last produced
    bool header_sent = false;
    bool finished = false;
    ~SpeechStream() {
        if (job && !finished) job->cancel();
    }
};

}  // namespace

struct Server::Impl {
    api::Api & api;
    ServerOptions options;
    SecurityPolicy policy;
    httplib::Server http;
    std::thread thread;
    int bound_port = 0;
    std::atomic<bool> running{false};

    Impl(api::Api & api_ref, ServerOptions opts) : api(api_ref), options(std::move(opts)) {}

    void configure();
    void speech(const httplib::Request & request, httplib::Response & response);
    void speech_buffered(const httplib::Request & request, httplib::Response & response, std::shared_ptr<SpeechStream> stream);
    void speech_streamed(httplib::Response & response, std::shared_ptr<SpeechStream> stream, SynthesisJob::Item first);

    // Runs a handler body and turns exceptions into JSON errors.
    template <typename Body>
    void guarded(httplib::Response & response, Body && body) {
        try {
            body();
        } catch (const Error & e) {
            set_error(response, e);
        } catch (const json::exception & e) {
            set_error(response, 400, std::string("invalid JSON: ") + e.what(), "invalid_argument");
        } catch (const std::exception & e) {
            set_error(response, 500, e.what(), "internal_error");
        }
    }

    static json parse_body(const httplib::Request & request) {
        if (request.body.empty()) return json::object();
        json body = json::parse(request.body, nullptr, false);
        if (body.is_discarded()) throw Error(ErrorCode::InvalidArgument, "the request body is not valid JSON encoded as UTF-8");
        return body;
    }
};

void Server::Impl::configure() {
    http.set_payload_max_length(options.max_body_bytes);
    http.set_read_timeout(std::chrono::seconds(10));
    http.set_write_timeout(std::chrono::seconds(30));
    http.set_tcp_nodelay(true);
    // httplib's defaults are SO_REUSEADDR on Windows, which lets any other process bind the same
    // port and take our connections, and SO_REUSEPORT elsewhere, which lets a second instance
    // share it. A local service must own its port exclusively.
    http.set_socket_options([](socket_t sock) {
#ifdef _WIN32
        httplib::set_socket_opt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
        httplib::set_socket_opt(sock, SOL_SOCKET, SO_REUSEADDR, 1);
#endif
    });
    http.set_default_headers({{"X-Content-Type-Options", "nosniff"}, {"Cache-Control", "no-store"}});

    http.set_pre_routing_handler([this](const httplib::Request & request, httplib::Response & response) {
        RequestFacts facts;
        facts.method = request.method;
        facts.path = request.path;
        facts.host = request.get_header_value("Host");
        facts.origin = request.get_header_value("Origin");
        facts.sec_fetch_site = request.get_header_value("Sec-Fetch-Site");
        facts.content_type = request.get_header_value("Content-Type");
        facts.authorization = request.get_header_value("Authorization");
        // The body has not been read yet at this point, so go by what the request declares. A POST
        // that declares neither a body nor a type (curl -X POST /api/shutdown) carries nothing a
        // browser form could smuggle; the token check decides.
        const std::string length = request.get_header_value("Content-Length");
        facts.has_body = (!length.empty() && length != "0") || request.has_header("Transfer-Encoding") ||
                         !facts.content_type.empty();

        const Verdict verdict = evaluate(policy, facts);
        if (!verdict.allow_origin.empty()) {
            response.set_header("Access-Control-Allow-Origin", verdict.allow_origin);
            response.set_header("Vary", "Origin");
            response.set_header("Access-Control-Expose-Headers",
                                "X-UTTS-Request-Id, X-UTTS-Model, X-UTTS-Voice, X-UTTS-Sample-Rate, X-UTTS-Format");
        }
        if (verdict.status != 200) {
            if (verdict.status == 401) response.set_header("WWW-Authenticate", "Bearer");
            set_error(response, verdict.status, verdict.message, verdict.status == 401 ? "unauthorized" : "forbidden");
            log::debug("REST ", request.method, " ", request.path, " rejected: ", verdict.message);
            return httplib::Server::HandlerResponse::Handled;
        }
        if (verdict.preflight) {
            response.status = 204;
            if (!verdict.allow_origin.empty()) {
                response.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
                response.set_header("Access-Control-Allow-Headers", "Authorization, Content-Type");
                response.set_header("Access-Control-Max-Age", "600");
            }
            return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });

    http.set_error_handler([](const httplib::Request &, httplib::Response & response) {
        if (!response.body.empty()) return;  // a handler already produced an error body
        const char * message = response.status == 404   ? "no such endpoint"
                               : response.status == 413 ? "the request body is too large"
                                                        : "request failed";
        set_error(response, response.status, message, response.status == 404 ? "not_found" : "request_failed");
    });
    http.set_exception_handler([](const httplib::Request &, httplib::Response & response, std::exception_ptr failure) {
        try {
            std::rethrow_exception(failure);
        } catch (const std::exception & e) {
            set_error(response, 500, e.what(), "internal_error");
        } catch (...) {
            set_error(response, 500, "unknown failure", "internal_error");
        }
    });

    // ---- OpenAI-compatible -------------------------------------------------
    http.Post("/v1/audio/speech", [this](const httplib::Request & request, httplib::Response & response) {
        speech(request, response);
    });
    http.Get("/v1/models", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] {
            json data = json::array();
            for (const auto & model : api.service().catalog().models()) {
                if (!model->installed) continue;
                data.push_back({{"id", model->id}, {"object", "model"}, {"created", 0}, {"owned_by", "local"}});
            }
            set_json(response, {{"object", "list"}, {"data", data}});
        });
    });

    // ---- Compatible with audio.cpp's own server ---------------------------
    http.Get("/health", [](const httplib::Request &, httplib::Response & response) { set_json(response, {{"status", "ok"}}); });
    http.Get("/v1/audio/voices", [this](const httplib::Request & request, httplib::Response & response) {
        guarded(response, [&] {
            json ids = json::array();
            const std::string model = request.get_param_value("model");
            const std::string wanted = model.empty() ? api.service().catalog().default_model() : model;
            const json voices = api.voices(wanted);
            for (const auto & voice : voices["voices"]) ids.push_back(voice["id"]);
            set_json(response, {{"voices", ids}});
        });
    });
    const auto load_handler = [this](const httplib::Request & request, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.load(parse_body(request).value("model", std::string()))); });
    };
    const auto unload_handler = [this](const httplib::Request & request, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.unload(parse_body(request).value("model", std::string()))); });
    };
    http.Post("/v1/models/load", load_handler);
    http.Post("/v1/models/unload", unload_handler);

    // ---- Extensions --------------------------------------------------------
    http.Get("/api/status", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.status()); });
    });
    http.Get("/api/models", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.models()); });
    });
    http.Get("/api/voices", [this](const httplib::Request & request, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.voices(request.get_param_value("model"), request.get_param_value("language"))); });
    });
    http.Get("/api/languages", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.languages()); });
    });
    http.Get("/api/devices", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.devices()); });
    });
    http.Get("/api/memory", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.memory()); });
    });
    http.Get("/api/metrics", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.metrics()); });
    });
    http.Post("/api/models/load", load_handler);
    http.Post("/api/models/unload", unload_handler);
    http.Post("/api/models/refresh", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.refresh()); });
    });
    // Installing and removing models. Like everything that changes the service, these need the
    // token: a page in a browser must not be able to make this machine download anything.
    http.Post("/api/models/download", [this](const httplib::Request & request, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.download(parse_body(request).value("model", std::string()))); });
    });
    http.Post("/api/models/remove", [this](const httplib::Request & request, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.remove(parse_body(request).value("model", std::string()))); });
    });
    http.Post("/api/models/prepare", [this](const httplib::Request & request, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.prepare(parse_body(request).value("model", std::string()))); });
    });
    http.Get("/api/check", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.check_status()); });
    });
    http.Post("/api/check", [this](const httplib::Request & request, httplib::Response & response) {
        guarded(response, [&] {
            const json body = parse_body(request);
            set_json(response, api.check(body.value("model", std::string()), body.value("voice", std::string())));
        });
    });
    http.Post("/api/check/cancel", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.cancel_check()); });
    });
    http.Get("/api/recordings", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.recordings()); });
    });
    http.Get("/api/config", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.config()); });
    });
    http.Post("/api/config", [this](const httplib::Request & request, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.set_config(parse_body(request))); });
    });
    http.Get("/api/downloads", [this](const httplib::Request &, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.downloads()); });
    });
    http.Post("/api/downloads/cancel", [this](const httplib::Request & request, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.cancel_download(parse_body(request).value("model", std::string()))); });
    });
    http.Post("/api/cancel", [this](const httplib::Request & request, httplib::Response & response) {
        guarded(response, [&] { set_json(response, api.cancel(parse_body(request))); });
    });
    http.Post("/api/shutdown", [this](const httplib::Request &, httplib::Response & response) {
        set_json(response, {{"ok", true}});
        if (options.on_shutdown_request) options.on_shutdown_request();
    });
    http.Get("/api/openapi.yaml", [this](const httplib::Request &, httplib::Response & response) {
        std::ifstream file(options.openapi_path, std::ios::binary);
        if (options.openapi_path.empty() || !file) {
            set_error(response, 404, "the OpenAPI document is not installed", "not_found");
            return;
        }
        std::ostringstream text;
        text << file.rdbuf();
        response.set_content(text.str(), "application/yaml");
    });
}

void Server::Impl::speech(const httplib::Request & request, httplib::Response & response) {
    const char * param = nullptr;
    auto stream = std::make_shared<SpeechStream>();
    try {
        stream->params = parse_speech(parse_body(request), param);
        stream->job = api.service().submit(stream->params.request);
    } catch (const Error & e) {
        set_error(response, e, param);
        return;
    } catch (const json::exception & e) {
        set_error(response, 400, std::string("invalid JSON: ") + e.what(), "invalid_argument");
        return;
    }
    // What POST /api/cancel takes. A streaming client has it as soon as the first audio arrives.
    response.set_header("X-UTTS-Request-Id", std::to_string(stream->job->id()));
    response.set_header("X-UTTS-Model", stream->job->model_id());
    response.set_header("X-UTTS-Voice", stream->job->voice().id);
    if (!stream->params.requested_format.empty() && stream->params.requested_format != stream->params.format) {
        response.set_header("X-UTTS-Format-Fallback", stream->params.format);
    }
    if (!stream->params.stream) {
        speech_buffered(request, response, stream);
        return;
    }

    // Streaming. Wait for the first item before committing to a 200, so a request that fails
    // before producing audio (model missing, load failure) still gets a proper error status.
    SynthesisJob::Item first;
    for (;;) {
        if (stream->job->next(first, kDisconnectCheck)) break;
        if (request.is_connection_closed()) return;  // ~SpeechStream cancels the job
    }
    if (first.kind == SynthesisJob::Kind::Error) {
        stream->finished = true;
        set_error(response, http_status(first.code), first.message, to_string(first.code));
        return;
    }
    speech_streamed(response, stream, std::move(first));
}

void Server::Impl::speech_buffered(const httplib::Request & request, httplib::Response & response,
                                   std::shared_ptr<SpeechStream> stream) {
    std::vector<int16_t> pcm;
    SynthesisJob::Item item;
    for (;;) {
        if (!stream->job->next(item, kDisconnectCheck)) {
            // Nothing yet. If the client hung up there is no one to synthesize for.
            if (request.is_connection_closed()) return;
            continue;
        }
        if (item.kind == SynthesisJob::Kind::Start) {
            stream->format = item.format;
        } else if (item.kind == SynthesisJob::Kind::Audio) {
            pcm.insert(pcm.end(), item.pcm.begin(), item.pcm.end());
        } else if (item.kind == SynthesisJob::Kind::Error) {
            stream->finished = true;
            set_error(response, http_status(item.code), item.message, to_string(item.code));
            return;
        } else if (item.kind == SynthesisJob::Kind::End) {
            stream->finished = true;
            if (item.stats.cancelled) {
                set_error(response, 499, "the request was cancelled", "cancelled");
                return;
            }
            response.set_header("X-UTTS-Sample-Rate", std::to_string(stream->format.sample_rate));
            response.set_header("X-UTTS-Format", stream->params.format);
            response.set_header("X-UTTS-Audio-Ms", std::to_string(static_cast<long long>(item.stats.audio_ms)));
            response.set_header("X-UTTS-Synth-Ms", std::to_string(static_cast<long long>(item.stats.synth_ms)));
            response.set_header("X-UTTS-First-Audio-Ms", std::to_string(static_cast<long long>(item.stats.first_audio_ms)));
            const int channels = std::max(stream->format.channels, 1);
            const std::vector<uint8_t> body =
                stream->params.format == "mp3"
                    ? audio::make_mp3(stream->format.sample_rate, channels, pcm.data(), pcm.size() / static_cast<size_t>(channels))
                    : audio::make_wav(stream->format, pcm);
            response.status = 200;
            response.set_content(reinterpret_cast<const char *>(body.data()), body.size(),
                                 content_type_for(stream->params.format, stream->format.sample_rate));
            return;
        }
    }
}

void Server::Impl::speech_streamed(httplib::Response & response, std::shared_ptr<SpeechStream> stream,
                                   SynthesisJob::Item first) {
    // The first item is Start (audio follows) or End (nothing to say / cancelled).
    if (first.kind == SynthesisJob::Kind::Start) stream->format = first.format;
    const bool already_over = first.kind == SynthesisJob::Kind::End;
    const int sample_rate = stream->format.sample_rate;
    response.status = 200;
    response.set_header("X-UTTS-Sample-Rate", std::to_string(sample_rate));
    response.set_header("X-UTTS-Format", stream->params.format);

    const bool sse = stream->params.sse;
    const bool wav = stream->params.format == "wav";
    const bool mp3 = stream->params.format == "mp3";
    const int channels = std::max(stream->format.channels, 1);
    if (mp3 && !already_over) stream->encoder = std::make_unique<audio::Mp3Encoder>(sample_rate, channels);
    const std::string content_type = sse ? "text/event-stream" : content_type_for(stream->params.format, sample_rate);
    if (already_over) stream->finished = true;

    auto final_stats = std::make_shared<json>(already_over ? api::to_json(first.stats) : json());
    response.set_chunked_content_provider(
        content_type,
        [stream, sse, wav, channels, already_over, final_stats](size_t, httplib::DataSink & sink) {
            // Sends one piece of audio, in the envelope the client asked for.
            const auto emit = [&](const uint8_t * data, size_t size) {
                if (!sse) return sink.write(reinterpret_cast<const char *>(data), size);
                const std::string event =
                    "data: " + json{{"type", "speech.audio.delta"}, {"audio", base64(data, size)}}.dump() + "\n\n";
                return sink.write(event.data(), event.size());
            };
            const auto finish = [&] {
                if (sse) {
                    const std::string done =
                        "data: " + json{{"type", "speech.audio.done"}, {"usage", *final_stats}}.dump() + "\n\ndata: [DONE]\n\n";
                    sink.write(done.data(), done.size());
                }
                sink.done();
                return true;
            };

            if (wav && !stream->header_sent) {
                stream->header_sent = true;
                // The length is not known yet; players accept the "unknown" marker for streams.
                const std::vector<uint8_t> header = audio::make_wav_header(stream->format, UINT32_MAX);
                if (!emit(header.data(), header.size())) return false;
            }
            if (already_over || stream->finished) return finish();

            SynthesisJob::Item item;
            while (stream->job->next(item)) {
                if (item.kind == SynthesisJob::Kind::Audio) {
                    if (!stream->encoder) {
                        return emit(reinterpret_cast<const uint8_t *>(item.pcm.data()), item.pcm.size() * sizeof(int16_t));
                    }
                    stream->encoded.clear();
                    stream->encoder->encode(item.pcm.data(), item.pcm.size() / static_cast<size_t>(channels), stream->encoded);
                    if (stream->encoded.empty()) continue;  // the encoder is still filling a frame
                    return emit(stream->encoded.data(), stream->encoded.size());
                }
                if (item.kind == SynthesisJob::Kind::End) {
                    stream->finished = true;
                    *final_stats = api::to_json(item.stats);
                    if (stream->encoder) {
                        // The frames the encoder was still holding.
                        stream->encoded.clear();
                        stream->encoder->finish(stream->encoded);
                        if (!stream->encoded.empty() && !emit(stream->encoded.data(), stream->encoded.size())) return false;
                    }
                    return finish();
                }
                if (item.kind == SynthesisJob::Kind::Error) {
                    // The status line is long gone; ending the stream abruptly is the only signal left.
                    stream->finished = true;
                    log::error("REST stream aborted: ", item.message);
                    if (sse) {
                        const std::string event =
                            "data: " + json{{"type", "error"}, {"error", {{"message", item.message}, {"code", to_string(item.code)}}}}.dump() + "\n\n";
                        sink.write(event.data(), event.size());
                    }
                    return false;
                }
            }
            return finish();
        },
        [stream](bool) {
            // Runs when the response ends for any reason, including a client that hung up.
            if (!stream->finished) stream->job->cancel();
        });
}

Server::Server(api::Api & api, ServerOptions options) : impl_(std::make_unique<Impl>(api, std::move(options))) {}

Server::~Server() { stop(); }

int Server::port() const noexcept { return impl_->bound_port; }

const std::string & Server::host() const noexcept { return impl_->options.host; }

void Server::start() {
    Impl & impl = *impl_;
    const bool loopback = is_loopback_host(impl.options.host);
    if (!loopback && !impl.options.allow_remote) {
        throw Error(ErrorCode::Unauthorized, "refusing to listen on " + impl.options.host +
                                                 ": only loopback addresses are allowed unless rest_allow_remote is set");
    }
    impl.policy.allowed_origins = impl.options.allowed_origins;
    impl.policy.allowed_hosts = impl.options.allowed_hosts;
    impl.policy.token = impl.options.token;
    // Reachable from other machines: every call must prove it knows the token.
    impl.policy.require_token = impl.options.require_token || !loopback;
    if (!loopback) {
        impl.policy.allowed_hosts.push_back(impl.options.host);
        if (impl.options.token.empty()) throw Error(ErrorCode::Unauthorized, "remote access needs an API token");
    }

    impl.configure();
    if (impl.options.port == 0) {
        impl.bound_port = impl.http.bind_to_any_port(impl.options.host);
        if (impl.bound_port <= 0) throw Error(ErrorCode::IoError, "cannot bind a port on " + impl.options.host);
    } else {
        if (!impl.http.bind_to_port(impl.options.host, impl.options.port)) {
            throw Error(ErrorCode::Busy, "cannot listen on " + impl.options.host + ":" + std::to_string(impl.options.port) +
                                             " (is the port in use?)");
        }
        impl.bound_port = impl.options.port;
    }
    impl.policy.port = impl.bound_port;
    impl.running.store(true);
    impl.thread = std::thread([&impl] { impl.http.listen_after_bind(); });
    impl.http.wait_until_ready();
}

void Server::stop() {
    Impl & impl = *impl_;
    if (!impl.running.exchange(false)) return;
    impl.http.stop();
    if (impl.thread.joinable()) impl.thread.join();
}

}  // namespace utts::rest
