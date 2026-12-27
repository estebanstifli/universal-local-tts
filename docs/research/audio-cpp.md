# audio.cpp

Analysis of [0xShug0/audio.cpp](https://github.com/0xShug0/audio.cpp) as the engine of the project.
Everything that follows was verified at commit `def3c5f0` of 18 December 2026 (branch
`codex/chotu-tts` of [estebanstifli/audio.cpp](https://github.com/estebanstifli/audio.cpp)), by
reading the code and documentation indicated, or by running it. That commit is `76364fe` of the
original repository plus eight commits that only add the community model Chotu-TTS: they do not
touch the C API, the server or Kokoro. What could not be verified is stated explicitly.

## What it is

An audio inference engine in C++ on top of [ggml](https://github.com/ggml-org/ggml): TTS, ASR,
voice conversion, VAD, music and more, with about 170 model packages described in
`model_specs/*.json`. **Apache-2.0** license. It is used in three ways:

| Form | Where | What for |
|---|---|---|
| `audiocpp_cli` | `app/cli/` | One run per process. |
| `audiocpp_server` | `app/server/` | HTTP server with resident models and a web interface. |
| C API | `include/audiocpp.h`, `src/capi/` | Embedding the engine in another program. |

## The C API (ABI 0.7.0)

Build option `AUDIOCPP_BUILD_C_API=ON` (`CMakeLists.txt:189`); it produces `audiocpp.dll` /
`libaudiocpp.so` / `.dylib`. Documented in `docs/c_api.md`. The header declares 82 functions with
opaque handles:

- `audiocpp_registry_*`: registry of the model families compiled into the library.
- `audiocpp_model_load` / `_free` / `_supports*` / `_language*` / `_option*`: loading a package and
  querying what it accepts (tasks, languages, declared session and request options).
- `audiocpp_session_create` / `_prepare` / `_run` / `_run_batch*` / `_backend` / `_free`.
- `audiocpp_request_set_*`: text, language, `voice_id`, reference audio, speed
  (`speaking_rate`), named options.
- `audiocpp_result_*`: audio, text, segments, words, artifacts.
- `audiocpp_stream_*` and `audiocpp_event_*`: streaming mode for the families that implement it.
- `audiocpp_last_error`, `audiocpp_status_string`, `audiocpp_log_set`, `audiocpp_abi_version`,
  `audiocpp_build_version`.

Verified while integrating it ([core/src/inference/audiocpp_engine.cpp](../../core/src/inference/audiocpp_engine.cpp)):

- **There is no cancellation.** `audiocpp_session_run` is synchronous and receives no abort signal.
- **It does not enumerate voices.** The voices packaged in a GGUF (the 54 of Kokoro, for example)
  cannot be queried; their identifiers have to be known.
- **It does not enumerate devices.** The backend is requested by name when the session is created
  (`audiocpp_session_backend` reports the one that ended up in use).
- **Handles are not thread-safe** individually; different handles can be used at the same time
  from different threads (`docs/c_api.md`, "Contract"). Here each session is used from a single
  inference thread.
- **Session options carry the family prefix** (`kokoro_tts.weight_type`) and an unknown name
  **is silently accepted**. A typo does not give an error: it simply does nothing. That is why the
  project's own catalog only carries options verified one by one.
- The version string of the local build is `dev` (`AUDIOCPP_VERSION`, `CMakeLists.txt:5`).

## The `audiocpp_server` server

`app/server/README.md` and `app/server/api.md`. Relevant to this project:

- `POST /v1/audio/speech` with the fields `model`, `input`, `voice`, `language`, `speed`, `seed`,
  `options`, `stream`, `stream_format` (`sse` | `audio`) and `response_format`. It is the contract
  that `utts-service` reproduces.
- `GET /v1/audio/voices`, `GET /v1/models`, `GET /health`, `POST /v1/models/load|unload`.
- **Model residency native to the server**: `lazy_load`, `max_loaded_models` (evicts the idle
  model least recently used) and `idle_unload_ms`, plus an optional free-memory guard
  (`app/server/README.md:507-552`). This logic lives in the server application, **not in the
  C API**.
- It listens on `127.0.0.1:8080` by default and accepts `--host unix:/path` on Linux and macOS. It
  has no authentication and no `Host` or `Origin` check.
- A request in progress cannot be cancelled: `busy_timeout_ms` limits the wait in the queue, not
  the inference.
- The package manager (download and installation from Hugging Face) is a separate option,
  `AUDIOCPP_BUILD_NATIVE_MODEL_MANAGER`, exposed through `/v1/ui/models/*` routes intended for its
  web interface.

The comparison that led to embedding the C API instead of wrapping this server is in
[ARCHITECTURE.md](../../ARCHITECTURE.md#key-decision-embedding-the-c-api-instead-of-wrapping-audiocpp_server).

## Backends

ggml options in `CMakeLists.txt:138-169`: CPU (with OpenMP), CUDA, HIP/ROCm, Vulkan, WebGPU,
SYCL, Metal, and specific paths (RKNN, NEON, ANE). The backend is chosen when the library is
built; a library built with CUDA can still create sessions on CPU.

**Verified here:** CPU on Windows x64 (MSVC 14.44), Linux and macOS, and CUDA on Windows with
one card (`ENGINE_ENABLE_CUDA=ON`, CUDA 13.3). Vulkan and Metal have not been built or tested in
this project; see [COMPATIBILITY.md](../../COMPATIBILITY.md).

A CUDA build has ggml's CUDA graphs on by default (`ENGINE_ENABLE_CUDA_GRAPHS`, `ON`). ggml then
replays through CUDA's graph API a compute graph it meets a second time unchanged
(`ggml_backend_cuda_graph_compute` in `external/ggml/src/ggml-cuda/ggml-cuda.cu`). The only
switch at run time is the environment variable `GGML_CUDA_DISABLE_GRAPHS`, read once, the first
time a graph is computed (`ggml_cuda_graph::is_enabled` in `common.cuh`). This project sets it:
[BENCHMARKS.md](../../BENCHMARKS.md#ggmls-cuda-graphs-are-turned-off) has the crash that led to
it.

## Lightweight TTS models

Families compiled into this project's library ([scripts/build-audiocpp.ps1](../../scripts/build-audiocpp.ps1)):
`kokoro_tts`, `piper_tts`, `kitten_tts`, `pocket_tts`, `supertonic`, `gradium_phonon`, plus the VADs
`silero_vad` and `marblenet_vad`. Of these, **only Kokoro is verified and in the catalog**; the
others compile but have not yet been tested with real weights.

### Kokoro-82M (`kokoro_tts`)

`docs/models/kokoro_tts.md`, `model_specs/kokoro_tts.json`, `src/models/kokoro_tts/session.cpp`.

- 82 M parameters, 24 kHz mono. Package `kokoro-82m-q8_0.gguf` of 189.6 MB in
  [audio-cpp/audio.cpp-gguf](https://huggingface.co/audio-cpp/audio.cpp-gguf).
- 54 built-in voices. The catalog offers 49 in 8 languages (US and British English, Spanish,
  French, Italian, Brazilian Portuguese, Hindi and Mandarin Chinese); each one has been
  synthesized in the integration tests.
- **Japanese excluded**: it needs `libmecab` and the UniDic dictionary, which are not in the GGUF.
  Its 5 voices are not offered until that is resolved.
- Phonemization with **eSpeak-ng** (GPL-3.0-or-later) for all languages except Chinese. It is
  linked statically with `AUDIOCPP_STATIC_ESPEAK=ON` and its data goes in `espeak-ng-data.bin` next
  to the executable. License consequences in [LICENSES.md](../../LICENSES.md).
- **Native speed**: `speaking_rate` works (measured: the same sentence lasts 6.8 s at 0.75×, 4.9 s
  at 1.0× and 3.2 s at 1.5×).
- **The `streaming` mode of the family emits per text chunk**, not per audio frame. It is
  equivalent to segmenting the text outside and running one session per chunk, which is what
  `utts-service` does and what lets it cancel and prioritize between chunks.
- Practical chunk limit: 240 characters (100 in Chinese).
- Memory: the graphs reserve large arenas. With the default values the process commits about
  4 GiB with the model loaded even though about 500-700 MiB reside in RAM. There are session
  options that reduce it; see proposal 4 in [docs/proposals](../proposals/audio-cpp-upstream.md).

### Finding: the published GGUF changed without changing size

The `kokoro-82m-q8_0.gguf` of the local clone (SHA-256 `575e2e8b…`) and the one published on
Hugging Face at commit `b0cc520b36eb…` (SHA-256 `9a4ca6176460…`) have the same size,
189 550 976 bytes, and different content. The catalog pins the repository revision so that the
checksum is stable, and "installed" detection is done by size in order to accept both.

## What is reused, what is adapted and what is new

| | |
|---|---|
| **Reused as is** | The whole engine through `audiocpp.h`, unmodified. The published GGUF packages. The layout of the models directory, so that both projects can share a folder. |
| **Adapted** | The contract of `POST /v1/audio/speech` (field names, SSE events). The `model_specs/*.json` files as the source of the catalog ([scripts/gen_catalog.py](../../scripts/gen_catalog.py)). The residency policy of the server (lazy loading, LRU, idle), reimplemented on top of the C API. |
| **New** | Single-instance service per user, local IPC, scheduler with priorities and cancellation, voice catalog, access controls of the REST API, SDK and operating system adapters. |

Improvements that would be worth proposing to the original project: [docs/proposals/audio-cpp-upstream.md](../proposals/audio-cpp-upstream.md).
