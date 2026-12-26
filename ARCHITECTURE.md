# Architecture

Universal Local TTS turns the neural TTS models of [audio.cpp](https://github.com/0xShug0/audio.cpp)
into a local, shared speech synthesis service: a kind of "Ollama for TTS" that also integrates with
the native speech interfaces of each operating system.

This document describes the target architecture and marks which parts already exist. The actual
status of each piece is in [PROGRESS.md](PROGRESS.md); the verified compatibility, in
[COMPATIBILITY.md](COMPATIBILITY.md).

## Principles

1. **A single process holds the models.** `utts-service` is the only piece that loads weights into
   RAM or VRAM. Everything else (CLI, desktop application, SAPI DLL, Speech Dispatcher module,
   macOS extension, REST clients) is a thin client.
2. **The engine is an unmodified dependency.** audio.cpp is consumed only through its stable C ABI
   (`include/audiocpp.h`, ABI 0.7), as a dynamic library. Switching from CPU to CUDA or Vulkan means
   swapping a DLL, not rebuilding the project.
3. **Portable core.** `core/` is standard C++20. Platform-specific code lives behind small
   interfaces in `platform/`.
4. **Local by default.** The service listens on a named pipe or a Unix socket belonging to the user
   and on `127.0.0.1`. There is no telemetry, no accounts and no outbound network traffic except
   the model downloads the user asks for.
5. **Honesty about what has been verified.** A feature is not considered done just because it
   compiles.

## Overview

```mermaid
flowchart LR
    subgraph Clients
        CLI["utts (CLI)"]
        UI["utts-desktop (Qt 6)\nuniversal reader, system tray"]
        SAPI["SAPI 5 DLL\n(x64 and x86)"]
        SPD["Speech Dispatcher module"]
        AU["AVSpeech extension\n(Audio Unit)"]
        APP["third-party apps\nC / C++ SDK"]
        HTTP["OpenAI clients\ncurl, Python, JS"]
    end

    subgraph Service["utts-service (one instance per user)"]
        IPC["IPC server\nnamed pipe / Unix socket"]
        REST["REST server\n127.0.0.1"]
        SVC["TtsService\n(facade)"]
        SCHED["Scheduler\npriorities, cancellation"]
        MEM["ModelManager\nresidency, LRU, idle unload"]
        CAT["Catalog\nmodels and voices"]
        TXT["text normalizer\nand segmenter"]
        ENG["IEngine\n(AudioCppEngine)"]
    end

    LIB["audiocpp.dll / .so / .dylib\nggml: CPU, CUDA, Vulkan, Metal"]

    CLI & UI & SAPI & SPD & AU & APP --> IPC
    HTTP --> REST
    IPC & REST --> SVC
    SVC --> SCHED --> ENG --> LIB
    SVC --> CAT
    SCHED --> MEM --> ENG
    SCHED --> TXT
```

## Key decision: embedding the C API instead of wrapping `audiocpp_server`

audio.cpp offers three ways of using it: `audiocpp_cli`, `audiocpp_server` and the C API. Reusing
the existing HTTP server as the central service was studied. It was ruled out as the base, and it
is reused as a **contract**:

| Need | `audiocpp_server` | Embedded C API |
|---|---|---|
| Warm session shared between clients | Yes | Yes |
| Lazy load, idle unload, limit on resident models | Yes (`lazy_load`, `idle_unload_ms`, `max_loaded_models`) | Implemented in `ModelManager` |
| Cancelling a synthesis in progress | No: `busy_timeout_ms` does not cancel the inference | Yes, between chunks |
| Local IPC without a TCP port on Windows | No (Unix sockets only on Linux/macOS) | Yes |
| Priorities (screen reader before export) | No (FIFO per model) | Yes |
| Streaming with any family | Only families with `mode: streaming` | Yes, by text chunks |
| Single instance per user, service mode | No | Yes |
| Controls against requests from the browser | CORS disabled, no authentication | Host, Origin and token |

What **is** reused from audio.cpp:

- The whole engine, through `audiocpp.h`.
- The request format of `POST /v1/audio/speech` (same field names and SSE events), so that a
  client written against `audiocpp_server` works against `utts-service`.
- The `model_specs/*.json` catalog as the source of packages, files, repositories and languages.
  The project's own catalog is generated from it and adds what is missing (license, voices, sizes,
  measurements).
- The layout of the models directory and the `.audiocpp-package-<id>.json` files, so that both
  projects can share the same models folder.

Real limitations of the C API that shape the design (verified in `audiocpp.h` and
`src/capi/audiocpp.cpp`):

- **There is no cancellation.** `audiocpp_session_run` is synchronous and accepts no abort signal.
  That is why the service segments the text and synthesizes chunk by chunk: cancellation takes
  effect at the next chunk boundary. Audio stops being delivered immediately; the chunk in
  progress finishes in the background and is discarded.
- **It does not enumerate voices or devices.** The voices built into a GGUF cannot be queried, so
  they come from the catalog. Devices are detected with system APIs.
- **It does not expose the package manager** of audio.cpp. Downloads are implemented in the
  service.
- **Handles are not thread-safe** individually. Each session is used from a single inference
  thread.

## Components

### `core/` — the `utts_core` and `utts_engine_audiocpp` libraries

Independent of the graphical interface and of the operating system. `utts_core` does not link
audio.cpp: it reaches the engine only through the `IEngine` interface. The only piece that links
the engine library is `utts_engine_audiocpp` (one file), so everything else, including the servers
and their tests, is built and tested without the engine (`-DUTTS_BUILD_SERVICE=OFF`).

| Module | Responsibility |
|---|---|
| `inference/` | `IEngine`, `IEngineModel`, `IEngineSession`. `AudioCppEngine`, in `utts_engine_audiocpp`, is the real implementation on top of the C API. |
| `text/` | Normalization (whitespace, control characters, Markdown) and segmentation into sentences and chunks with a "speech cost" budget. |
| `audio/` | float→PCM16 conversion, gain, downmix to mono, WAV, trimming of the padding silence, and speed change without altering the pitch (WSOLA) for models that do not do it natively. |
| `models/` | Catalog of models and voices, aliases, detection of installed models. Downloads with SHA-256 verification arrive in phase 4. |
| `service/` | `TtsService`: scheduler and residency manager in a single piece. Queue with priorities, cancellation, bounded output queues, on-demand loading, LRU, idle unload, memory guard and metrics. It is the single facade used by IPC and REST. |
| `platform/` | Per-user paths, system and process memory, visible GPUs, single instance. |

In the diagrams that follow, "Scheduler" and "ModelManager" are the two roles of `TtsService`, not
separate classes: which chunk is synthesized and which model is resident are decided under the
same lock.

### Flow of a synthesis

```mermaid
sequenceDiagram
    participant C as Client
    participant T as Transport (IPC or REST)
    participant S as Scheduler
    participant M as ModelManager
    participant E as audio.cpp session

    C->>T: synthesize(text, voice, speed)
    T->>S: submit(request) → job
    S->>S: normalize and segment text
    S->>M: acquire(model)
    M-->>S: session (loads if needed)
    loop for each chunk
        S->>E: audiocpp_session_run(chunk)
        E-->>S: float PCM
        S-->>T: format, segment, PCM16
        T-->>C: streaming audio
        Note over S: chunk boundary:<br/>cancelled? higher-priority job?<br/>output queue full?
    end
    S-->>T: end + statistics
    T-->>C: end
```

### Scheduling

A single inference thread chooses, at each chunk boundary, the next chunk to synthesize:

1. Among the runnable jobs, the one with the highest priority: `interactive` (screen readers,
   SAPI, Speech Dispatcher) > `normal` (universal reader, REST) > `batch` (file export).
2. At equal priority, round robin.
3. A job whose consumer has more than `output_high_water_ms` of audio still unread is parked until
   it drops below `output_low_water_ms`. This way the memory per request is bounded and a slow
   client does not block the others. A parked job that nobody reads is cancelled after some time.
4. Switching models costs a load, so at equal priority staying with the resident model is
   preferred; a job waiting for another model does not wait more than 10 s.

**Cancellation.** audio.cpp does not allow an inference in progress to be interrupted, so
cancellation acts on two levels: the consumer is released instantly (measured: less than 0.01 ms)
and the pending audio is discarded; the chunk the engine is already computing finishes and is
thrown away, and no further one is started. That is why chunks are short. An abort callback in the
engine is one of the [proposals](docs/proposals/) for audio.cpp.

### Text chunking

The engine delivers the audio of a chunk all at once, so the size of the chunks decides two things
that pull in opposite directions: how long the first audio takes and how many times the fixed cost
of an inference is paid. The plan for each request is computed when it is received:

1. **First chunk.** It ends at the first sentence boundary from `quick_start_chars` (20) onwards,
   with a maximum of `first_chunk_chars` (80, Parrot's figure). A short first sentence plays
   without waiting for the following ones.
2. **Subsequent chunks.** Chunk *n* has to be synthesized before what precedes it finishes
   playing. With an engine that takes `rtf` seconds per second of audio and a fixed cost per call
   equivalent to `q` characters, that holds as long as
   `cost(n) ≤ cost(1) + (1/rtf − 1) · cost(1..n−1) − (n−1) · q`. That is the budget, bounded
   above by the model's maximum (240 for Kokoro) and below by half of the first one.
   `rtf` and `q` are **measured** per model on every synthesis; before the first one `rtf = 0.5`
   is assumed. On a fast GPU the budget jumps to the maximum after the first chunk; on a slow CPU
   it grows slowly.
3. **Speech cost, not characters.** A digit counts 6, a symbol that is read as a word 8 and an
   emoji 10, because Kokoro rejects a chunk whose phoneme string exceeds 510 symbols and "1999"
   takes up much more than four letters. If the engine still rejects a chunk, the service splits
   it in two and retries, up to five levels.
4. **Cuts.** At a sentence boundary if it fits; if not, at the last clause mark within the
   budget; if not, between words.
5. **Joins.** Kokoro adds about 300 ms of silence before and 500-650 ms after each chunk. The
   service trims them and leaves the pause that corresponds to the cut: 320 ms after a sentence,
   130 ms after a clause, 25 ms between words, 150 ms at the end. Without trimming, each join was
   a pause of about 850 ms. `trim_segment_silence` disables it.

Requests whose audio nobody listens to while it is being produced (REST without `stream`,
`utts speak --no-play`, `batch` priority) skip points 1 and 2 and use from the start the longest
chunks the model accepts: fewer inferences and fewer joins.

There is no busy polling: the inference thread sleeps on a condition variable when there is no
work, and consumers block on the queue of their job.

### Model residency and memory

The service keeps the models loaded:

- **Lazy loading**: a model is loaded on the first request that uses it, or in advance with
  `load`.
- **Resident limit** (`max_loaded_models`): when it is exceeded, the idle model least recently
  used is evicted. A model in use is not evicted.
- **Idle unload** (`idle_unload_seconds`): a timer releases the models that are not in use.
- **Memory guard** (`min_free_memory_mb`): before loading, the cost is estimated from the package
  size and compared with the free memory of the system.
- **Profiles**: `low-power` (CPU, few threads, one resident model, fast unload) and
  `performance` (best available backend, more threads, resident models).

Keeping weights in RAM and uploading them to VRAM on demand does not exist in audio.cpp. It remains
a technical proposal in [docs/proposals/](docs/proposals/) and is not assumed in the design.

### `api/ipc/` — local protocol

Transport: named pipe `\\.\pipe\utts-<user SID>` on Windows; Unix socket at
`$XDG_RUNTIME_DIR/universal-tts/service.sock` on Linux and at
`$TMPDIR/universal-tts-<uid>/service.sock` on macOS (it will move to the app group container when
the extension exists, phase 6). The `UTTS_ENDPOINT` variable overrides it, which is how the tests
bring up isolated instances.

Access is limited to the owning user:

- **Windows.** The pipe is created with a security descriptor whose owner and only access entry
  is the user's SID, with `PIPE_REJECT_REMOTE_CLIENTS` and `FILE_FLAG_FIRST_PIPE_INSTANCE`
  (a second process cannot serve the same name). The client opens with
  `SECURITY_IDENTIFICATION` (the server cannot impersonate it) and checks that the owner of the
  pipe is its own user before talking.
- **Linux and macOS.** The socket lives in a `0700` directory of the user, is created with `0600`
  permissions and both ends check the uid of the other (`SO_PEERCRED` / `getpeereid`).

Closing a connection is seen immediately at the other end: that is how the service detects that a
client has gone and stops synthesizing for it. The limits (64 connections, 8 simultaneous
syntheses per connection, 16 MiB per control message, 5 s to complete the handshake) keep a faulty
client from exhausting the service.

Frame (little-endian):

| Field | Size | Description |
|---|---|---|
| `length` | 4 | Payload bytes |
| `type` | 1 | `HELLO`, `REQUEST`, `RESPONSE`, `AUDIO`, `EVENT`, `END`, `ERROR`, `CANCEL` |
| `flags` | 1 | Reserved |
| `reserved` | 2 | Zero |
| `request_id` | 4 | Correlation chosen by the client |

Control messages carry JSON; `AUDIO` carries raw PCM16. A connection multiplexes requests by
`request_id`, and `CANCEL` can be sent while audio is arriving. The protocol is versioned
(`HELLO`) so that old adapters keep working with new services.

### `api/rest/` — HTTP API

A [cpp-httplib](https://github.com/yhirose/cpp-httplib) server bound only to `127.0.0.1`
(port 7701 by default). `POST /v1/audio/speech` and `GET /v1/models` are OpenAI-compatible;
`/health`, `/v1/audio/voices` and `/v1/models/load|unload` follow the audio.cpp server; the rest
are extensions under `/api/`. Everything is described in
[docs/api/openapi.yaml](docs/api/openapi.yaml) and summarized in
[docs/api/README.md](docs/api/README.md).

The REST routes and the IPC methods are two transports over one and the same class (`api/common`,
`utts::api::Api`), so they cannot diverge.

Security controls, applied in this order before the request body is read
([api/rest/src/security.cpp](api/rest/src/security.cpp), with exhaustive tests in
[tests/api/test_security.cpp](tests/api/test_security.cpp)):

1. **Loopback-only binding.** The service refuses to listen on any other interface unless the
   configuration says `rest_allow_remote: true`, and in that case it requires the token on every
   call. The port is opened exclusively (`SO_EXCLUSIVEADDRUSE` on Windows): another process cannot
   bind to the same port to take over the connections.
2. **`Host` header.** It must name the loopback interface and the port of the service. It blocks
   DNS rebinding: the attacking page resolves its domain to `127.0.0.1`, but the browser keeps
   sending its name.
3. **`Origin` header.** A request with `Origin` only passes if that origin is in
   `rest_allowed_origins`. No CORS by default: no web page can use the service.
4. **`Sec-Fetch-Site`.** It covers what `Origin` does not: cross-site `GET` requests from `<img>`,
   `<audio>` or links.
5. **`Content-Type: application/json`** mandatory when there is a body: a form or a `fetch`
   without preflight cannot send it.
6. **Token.** Calls that change state (load, unload, cancel, refresh, shut down) require
   `Authorization: Bearer <token>`. The token (256 random bits) is stored in a file readable only
   by the user. Reading the status and synthesizing do not require it by default, so that the
   OpenAI client libraries work without configuration; `rest_require_token` extends it to
   everything.

In addition: a limit on body size (8 MiB) and on text length, and cancellation of the synthesis
when the HTTP client closes the connection.

### `sdk/` — native SDK

[sdk/c/include/utts.h](sdk/c/include/utts.h) is a stable C ABI with opaque handles: connect,
enumerate models and voices, synthesize with callbacks, cancel, query errors and release. No C++
type, exception or foreign memory crosses the boundary, and the structures carry `struct_size` so
that a program compiled with an older or newer header keeps working.
[sdk/cpp/include/utts.hpp](sdk/cpp/include/utts.hpp) is a header-only C++17 wrapper with RAII and
exceptions.

The library (`utts_client`, dynamic or static) contains only the IPC client: it does not link the
engine or load models. It starts the service if it is not running, looking for it next to the
library itself; it does not consult environment variables or the registry to decide what to
execute, because it is loaded inside third-party programs (SAPI clients, screen readers).

### Platform adapters

All of them are clients of the SDK and do not load models.

```mermaid
flowchart TB
    subgraph Windows
        A1["SAPI 5 application\n(Balabolka, NVDA, System.Speech)"] --> A2["utts_sapi.dll\nISpTTSEngine"]
    end
    subgraph Linux
        B1["spd-say, Orca"] --> B2["speech-dispatcher"] --> B3["sd_utts\n(output module)"]
    end
    subgraph macOS
        C1["AVSpeechSynthesizer,\nVoiceOver"] --> C2["Audio Unit extension\nAVSpeechSynthesisProviderAudioUnit"]
    end
    A2 & B3 & C2 --> S["utts-service"]
```

The details and limitations of each integration are in [COMPATIBILITY.md](COMPATIBILITY.md) and in
[docs/research/](docs/research/).

### `apps/desktop/` — Qt application

A Qt 6 Widgets application that lives in the system tray: universal reader for selected text,
model and voice manager, settings. It is one more client of the service and can be closed without
stopping it.

**Why Qt Widgets.** It was compared with lightweight C++ alternatives:

| Option | Accessibility | Idle memory | Distribution | Verdict |
|---|---|---|---|---|
| Qt 6 Widgets | UIA, AT-SPI and NSAccessibility built in | Tens of MB | LGPLv3, dynamic linking | **Chosen** |
| Qt Quick/QML | Good, less mature with screen readers | Higher (QML engine, GPU scene) | LGPLv3 | Rejected: more memory with no benefit here |
| wxWidgets | Native controls, good | Low | Permissive license | Reasonable alternative; less support for Wayland and for the system tray |
| Dear ImGui | None for screen readers | Very low, but it redraws | MIT | Rejected: inaccessible |
| FLTK | No UIA or AT-SPI | Very low | LGPL with exception | Rejected: inaccessible |
| Native Win32 + GTK + AppKit | Excellent | Minimal | Three different interfaces | Rejected: triples the work |

An accessibility project needs its own interface to work with screen readers, which leaves Qt
Widgets and wxWidgets as the only realistic options. Qt also brings shortcuts, system tray,
multimedia and networking in a single dependency. The memory cost is mitigated by keeping the
graphical application separate from the service: someone who only uses SAPI or REST does not need
it open.

## Repository structure

```
apps/        service/ (utts-service), cli/ (utts), common/ (arguments, signals), desktop/ (phase 2)
core/        utts_common (errors, logging), utts_core (inference, text, audio, models, service, platform) and utts_engine_audiocpp
api/         common/ (shared management API), ipc/ (protocol, transport, client, server), rest/
sdk/         c/ (utts.h, utts_client library), cpp/ (utts.hpp), examples/
platform/    audio-out/ (playback with miniaudio, for the CLI and the desktop application)
adapters/    windows-sapi/, linux-speechd/, macos-avspeech/ (phases 3, 5 and 6)
tests/       unit/, api/, integration/, benchmarks/
catalog/     catalog of models and voices
scripts/     engine build and utilities
docs/        research, API, proposals
third_party/ single-header dependencies, with their licenses
```

Changes with respect to the structure initially proposed:

- `core/voices` is merged into `core/models`: in audio.cpp a voice is an attribute of a model
  package, not an independent entity.
- The platform code of the core (memory, GPU, paths, instance lock) lives in
  `core/src/platform/`, because only the core uses it. `platform/` is left for what the clients
  share: today, the audio output.
- `core/scheduler` and `core/memory` are a single piece, `core/service`: deciding what is
  synthesized and which model is resident is the same decision, taken under the same lock.
- Errors and logging form a separate library (`utts_common`) so that the CLI, the SDK and the
  adapters do not drag in the engine.
- `api/common` contains the management API shared by IPC and REST.
- The tests of the transports and of the SDK are in `tests/api/`. `tests/compatibility/` and
  `packaging/` will be created with the phases that fill them (3 and 7).
- `catalog/` is added so that the catalog data can be edited without touching code.
- audio.cpp is not copied into `third_party/`: it is built separately with
  `scripts/build-audiocpp.*` or a prebuilt package is used, and it is located with
  `UTTS_AUDIOCPP_ROOT`.

## Runtime dependencies

| Dependency | Use | License |
|---|---|---|
| audio.cpp (C library) | Inference | Apache-2.0 |
| eSpeak-ng (linked into the audio.cpp library) | Phonemization for Kokoro and other families | GPL-3.0-or-later |
| cpp-httplib | REST server | MIT |
| nlohmann/json | JSON | MIT |
| miniaudio | Playback in the CLI | MIT-0 or public domain |
| Qt 6 (`utts-desktop` only) | Graphical interface | LGPL-3.0 |

There is no Electron, Tauri, Rust, Python, Node.js or WebView at runtime. The license analysis is
in [LICENSES.md](LICENSES.md).
