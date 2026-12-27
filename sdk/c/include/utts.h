/*
 * Universal Local TTS - client SDK, C API.
 *
 * Talks to the per-user TTS service over local IPC. The library contains no speech engine and
 * loads no model: every application that uses it shares the models the service keeps in memory.
 *
 * Conventions
 *   - Strings are UTF-8 and NUL-terminated.
 *   - Functions return a utts_status. On failure, utts_last_error() gives a readable message.
 *   - Structs that start with `struct_size` must be initialized with their utts_*_init function
 *     before use (utts_stats: set struct_size to sizeof). The field lets the library accept
 *     callers built against an older or newer header.
 *   - No C++ type, exception or allocator crosses this boundary. Memory handed out by the
 *     library is released by the library (utts_*_free).
 *
 * Threading
 *   - A client runs one operation at a time; calls from several threads are serialized.
 *   - utts_cancel() may be called from any thread while another thread is inside utts_speak().
 *   - Callbacks run on the thread that called utts_speak(). They must not call back into the
 *     same client, except for utts_cancel().
 */
#ifndef UTTS_H
#define UTTS_H

#include <stddef.h>
#include <stdint.h>

#if defined(UTTS_STATIC)
#define UTTS_API
#elif defined(_WIN32)
#if defined(UTTS_BUILDING_LIBRARY)
#define UTTS_API __declspec(dllexport)
#else
#define UTTS_API __declspec(dllimport)
#endif
#else
#define UTTS_API __attribute__((visibility("default")))
#endif

#if defined(_WIN32)
#define UTTS_CALL __cdecl
#else
#define UTTS_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Increases when the ABI changes incompatibly. */
#define UTTS_ABI_VERSION 1u

/* Same numeric values as the service's error codes. */
typedef enum utts_status {
    UTTS_OK = 0,
    UTTS_INVALID_ARGUMENT = 1,
    UTTS_NOT_FOUND = 2,           /* unknown model, voice or method */
    UTTS_MODEL_NOT_INSTALLED = 3,
    UTTS_MODEL_LOAD_FAILED = 4,
    UTTS_ENGINE_ERROR = 5,
    UTTS_CANCELLED = 6,
    UTTS_BUSY = 7,
    UTTS_OUT_OF_MEMORY = 8,
    UTTS_UNSUPPORTED = 9,
    UTTS_UNAUTHORIZED = 10,       /* the endpoint belongs to another user */
    UTTS_IO_ERROR = 11,
    UTTS_TIMEOUT = 12,
    UTTS_NOT_CONNECTED = 13,      /* the service is not running, or the connection was lost */
    UTTS_PROTOCOL_ERROR = 14,
    UTTS_INTERNAL = 15
} utts_status;

typedef enum utts_priority {
    UTTS_PRIORITY_NORMAL = 0,
    UTTS_PRIORITY_INTERACTIVE = 1, /* a person is waiting: goes before queued work */
    UTTS_PRIORITY_BATCH = 2        /* long exports: yields to everything else */
} utts_priority;

typedef struct utts_client utts_client;
typedef struct utts_voice_list utts_voice_list;
typedef struct utts_model_list utts_model_list;

/* ---- Library ------------------------------------------------------------------------------- */

UTTS_API uint32_t UTTS_CALL utts_abi_version(void);
/* Version of this library, e.g. "0.1.0". Static storage. */
UTTS_API const char * UTTS_CALL utts_version(void);
/* A short name for a status, e.g. "not_connected". Static storage. */
UTTS_API const char * UTTS_CALL utts_status_string(utts_status status);

/* ---- Connection ---------------------------------------------------------------------------- */

typedef struct utts_connect_options {
    uint32_t struct_size;
    const char * client_name;   /* label shown in the service's logs and used by cancel-by-client; NULL: "sdk" */
    const char * endpoint;      /* NULL: the current user's default endpoint */
    int32_t timeout_ms;         /* how long to wait for a running service; <= 0: 2000 */
    int32_t autostart;          /* nonzero: start the service when it is not running */
    const char * service_path;  /* service executable for autostart; NULL: next to this library */
    int32_t startup_timeout_ms; /* how long to wait for a service that was just started; <= 0: 15000 */
} utts_connect_options;

/* Sets the defaults: autostart on, everything else unset. */
UTTS_API void UTTS_CALL utts_connect_options_init(utts_connect_options * options);

/* Connects to the service. `options` may be NULL for the defaults. On success *client must be
 * released with utts_disconnect(). On failure *client is NULL and utts_last_error(NULL) explains. */
UTTS_API utts_status UTTS_CALL utts_connect(const utts_connect_options * options, utts_client ** client);

/* Cancels a synthesis in progress and closes the connection. NULL is ignored. Must not be called
 * while another thread is inside a call on the same client; cancel first and let it return. */
UTTS_API void UTTS_CALL utts_disconnect(utts_client * client);

/* The message of the last failed call on this client, valid until the next call on it.
 * With NULL: the last failure of utts_connect() on the calling thread. Never NULL. */
UTTS_API const char * UTTS_CALL utts_last_error(const utts_client * client);

/* Version of the service this client is connected to. Valid while the client lives. */
UTTS_API const char * UTTS_CALL utts_service_version(const utts_client * client);

/* ---- Voices and models ---------------------------------------------------------------------- */

typedef struct utts_voice {
    const char * id;       /* pass to utts_speak_options.voice */
    const char * model;    /* the model that provides it */
    const char * name;     /* display name */
    const char * language; /* BCP 47, e.g. "es-ES" */
    const char * gender;   /* "female", "male" or "" */
    int32_t is_default;    /* the model's default voice */
    int32_t installed;     /* the model's files are on disk */
} utts_voice;

/* Lists voices. `model` and `language` filter the result and may be NULL. A language filter
 * matches by prefix: "es" matches "es-ES" and "es-MX". */
UTTS_API utts_status UTTS_CALL utts_voices(utts_client * client, const char * model, const char * language,
                                           utts_voice_list ** list);
UTTS_API size_t UTTS_CALL utts_voice_list_count(const utts_voice_list * list);
/* NULL when `index` is out of range. The pointer and its strings live as long as the list. */
UTTS_API const utts_voice * UTTS_CALL utts_voice_list_get(const utts_voice_list * list, size_t index);
UTTS_API void UTTS_CALL utts_voice_list_free(utts_voice_list * list);

typedef struct utts_model {
    const char * id;
    const char * name;
    const char * family;        /* engine model family, e.g. "kokoro_tts" */
    const char * license;       /* SPDX identifier of the weights' license */
    const char * languages;     /* comma-separated BCP 47 tags */
    const char * default_voice;
    int32_t sample_rate;
    int32_t installed;
    int32_t loaded;             /* currently in memory */
    int32_t is_default;
    uint32_t voice_count;
    uint64_t download_bytes;
} utts_model;

UTTS_API utts_status UTTS_CALL utts_models(utts_client * client, utts_model_list ** list);
UTTS_API size_t UTTS_CALL utts_model_list_count(const utts_model_list * list);
UTTS_API const utts_model * UTTS_CALL utts_model_list_get(const utts_model_list * list, size_t index);
UTTS_API void UTTS_CALL utts_model_list_free(utts_model_list * list);

/* Loads a model ahead of the first request, or releases its memory. NULL or "" means the default
 * model for load and every loaded model for unload. */
UTTS_API utts_status UTTS_CALL utts_load_model(utts_client * client, const char * model);
UTTS_API utts_status UTTS_CALL utts_unload_model(utts_client * client, const char * model);

/* ---- Synthesis ------------------------------------------------------------------------------ */

typedef struct utts_speak_options {
    uint32_t struct_size;
    const char * text;     /* required */
    const char * model;    /* NULL: the default model, or the one that owns `voice` */
    const char * voice;    /* NULL: the model's default voice, or the first voice of `language` */
    const char * language; /* NULL: the voice's language */
    float speed;           /* 1.0 = normal; must be positive, clamped to 0.25 .. 4.0 */
    float volume;          /* 1.0 = unchanged; 0.0 is silence, clamped to 2.0 */
    int32_t priority;      /* utts_priority */
    int32_t markdown;      /* nonzero: `text` is Markdown and its markup is not spoken */
    int32_t has_seed;      /* nonzero: use `seed` for models with random sampling */
    int64_t seed;
} utts_speak_options;

/* Sets speed and volume to 1.0 and everything else to unset. */
UTTS_API void UTTS_CALL utts_speak_options_init(utts_speak_options * options);

/* One stretch of the text and the audio that speaks it. `text` is valid during the callback. */
typedef struct utts_segment {
    uint32_t index;               /* 0-based */
    uint32_t count;               /* segments in this request */
    uint64_t text_offset;         /* byte offset into the request text */
    uint64_t text_length;         /* bytes */
    uint64_t audio_offset_frames; /* where this segment starts in the audio stream */
    uint64_t audio_frames;
    const char * text;
} utts_segment;

typedef struct utts_callbacks {
    void * user; /* passed back to every callback */
    /* Once, before the first audio. */
    void(UTTS_CALL * on_start)(void * user, int32_t sample_rate, int32_t channels);
    /* Before the audio of each segment. */
    void(UTTS_CALL * on_segment)(void * user, const utts_segment * segment);
    /* Signed 16-bit mono samples, in order. Return nonzero to cancel the synthesis. Blocking
     * here (for example while a sound device drains) slows the stream down; it does not lose audio. */
    int32_t(UTTS_CALL * on_audio)(void * user, const int16_t * samples, size_t count);
} utts_callbacks;

typedef struct utts_stats {
    uint32_t struct_size;
    int32_t sample_rate;
    int32_t cancelled;      /* nonzero when stopped before the end */
    uint32_t segments;
    uint64_t audio_frames;
    double audio_ms;        /* duration of the audio produced */
    double queue_ms;        /* waited behind other requests */
    double load_ms;         /* spent loading the model, when this request triggered it */
    double first_audio_ms;  /* from the request to the first audio */
    double synth_ms;        /* inference time */
    double total_ms;
    double rtf;             /* synth_ms / audio_ms; below 1 is faster than real time */
    char model[64];
    char voice[64];
    char backend[16];
} utts_stats;

/* Synthesizes `options->text` and streams the result to the callbacks; returns when the audio is
 * complete, cancelled or failed. `callbacks` may be NULL (useful to warm a model up) and any
 * callback may be NULL. `stats` may be NULL; otherwise set stats->struct_size first.
 *
 * A request cancelled through a callback or utts_cancel() returns UTTS_OK with stats->cancelled
 * set: being stopped by its owner is not a failure. */
UTTS_API utts_status UTTS_CALL utts_speak(utts_client * client, const utts_speak_options * options,
                                          const utts_callbacks * callbacks, utts_stats * stats);

/* Stops the synthesis running on this client, if any. Thread-safe; returns immediately. The
 * utts_speak() call in progress returns shortly after, without delivering more audio. */
UTTS_API void UTTS_CALL utts_cancel(utts_client * client);

/* ---- Everything else ------------------------------------------------------------------------ */

/* Calls a service method by name with JSON parameters and returns its JSON result. Methods:
 * status, models, voices, languages, devices, memory, metrics, load, unload, cancel, refresh,
 * download, downloads, cancel_download, remove, config, set_config.
 * `params_json` may be NULL. Release *result_json with utts_string_free().
 * The call waits half a minute for its answer; ten minutes for `load`, and as long as it takes
 * for a `set_config` that moves the models to another folder. */
UTTS_API utts_status UTTS_CALL utts_call_json(utts_client * client, const char * method, const char * params_json,
                                              char ** result_json);
UTTS_API void UTTS_CALL utts_string_free(char * text);

#ifdef __cplusplus
}
#endif

#endif /* UTTS_H */
