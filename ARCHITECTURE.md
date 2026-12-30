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
   swapping a DLL, not rebuilding the project. The packaged engine goes further: its code for
   each generation of processor and its Vulkan backend are libraries beside it (`ggml-cpu-*`,
   `ggml-vulkan`), and it loads the ones the machine can use when it starts.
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
        UI["utts-reader (Qt 6)\nuniversal reader, notification area"]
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
| `audio/` | float→PCM16 conversion, gain, downmix to mono, WAV, trimming of the padding silence, and speed change without altering the pitch (WSOLA) for models that do not do it natively. MP3 output is a library of its own, `utts_mp3`, the only one that links LAME: the service, the CLI and the reader link it; the SDK and the SAPI engine do not. |
| `models/` | Catalog of models and voices, aliases, detection of installed models, and `ModelDownloader` (see [Model downloads](#model-downloads)). A voice id is unique among the models this project tried, so there it also names its model; a voice of the engine that speaks several languages is one catalog voice for each (`es-F1`, with `engine_id` `F1`), because the reader, SAPI and OpenAI's API all choose a voice and nothing else. The other models get their voices when they are prepared (see [The two kinds of catalog entry](#the-two-kinds-of-catalog-entry)), and a recording of the voice store is a voice of every model that reads with recordings, so such an id needs its model: `model/voice`. `voice_store` reads the recordings and keeps what preparing found. |
| `service/` | `TtsService`: scheduler and residency manager in a single piece. Queue with priorities, cancellation, bounded output queues, on-demand loading, LRU, idle unload, memory guard and metrics. It is the single facade used by IPC and REST. |
| `platform/` | Per-user paths, system and process memory, visible GPUs, single instance, and the system's HTTP client behind `HttpFetcher`. |

In the diagrams that follow, "Scheduler" and "ModelManager" are the two roles of `TtsService`, not
separate classes: which chunk is synthesized and which model is resident are decided under the
same lock.

#### Model downloads

The service downloads a model only when a client asks for it (`utts pull`, the reader's Models
window, `POST /api/models/download`); nothing is fetched on its own. `ModelDownloader` has one
worker thread and a queue, so one file travels at a time.

- **Where from.** Each catalog file names a repository, a commit and a path; the address is
  `<download_base_url>/<repository>/resolve/<commit>/<path>`, Hugging Face by default. The base
  must be `https`; plain `http` is accepted only for a loopback address, which is what the tests
  use. A redirect from an `https` address may only lead to another `https` address.
- **What is trusted.** Only the catalog, which ships with the program: it gives the size and the
  SHA-256 of every file. The bytes are written to `<file>.part`, checked against both, and only
  then renamed into place, so a model directory never holds a file that was not verified. A file
  whose path would leave the models directory is refused.
- **Interruptions.** A download that stops, because of the network, a cancellation or the end of
  the service, leaves its `.part` file; the next request goes on from that byte with a `Range`
  header. If the server ignores the range the file starts again. A cancellation takes effect in
  a fraction of a second even when the connection has gone quiet.
- **The HTTP client is the system's.** WinHTTP on Windows; on Linux and macOS, the system's
  libcurl, loaded at run time the first time a download is asked for, so the service starts and
  speaks on a machine without it. No HTTP or TLS library is added to the program, and the
  certificates are the system's.
- **Deleting.** `remove` deletes a model's files from the directory downloads go to (the first of
  `model_dirs`), and from nowhere else. A model in the middle of a reading is not deleted; one
  that is only loaded is unloaded first.

#### The two kinds of catalog entry

`catalog/models.json` is generated ([scripts/gen_catalog.py](scripts/gen_catalog.py)) and holds
two kinds of entry.

- **The models this project tried** (`verified`), written by hand in
  [catalog/sources.json](catalog/sources.json): their voices, with name, language and gender,
  their sample rate and where they were run. The tests synthesize speech with each of them.
- **Every other model package audio.cpp can speak with**, taken from its documentation at the
  pinned commit: each GGUF package of each family that has the `tts` task, with the files, sizes
  and SHA-256 checksums the Hub gives for a pinned revision. Such an entry has no voices: it
  says which voice names and languages its *family* lists, and whether the family reads with a
  recording. Nobody here has loaded most of them. Left out are the packages that need an
  account at the Hub, the ones in formats the engine library is not built for, and the few
  named in `left_out` of `sources.json` with the reason (a vocoder that is listed as a model, a
  model spread over several packages).

The engine library is built with every family that synthesizes speech
([scripts/audiocpp_targets.py](scripts/audiocpp_targets.py) reads them from the checkout), and
the service drops from the catalog what its engine has no code for, so the list a user sees is
of models that can at least be loaded. The catalog is a snapshot: the sizes and checksums are
those of the day it was generated, and a model published later is in the next version.

#### Preparing a model

What the documentation says of a family is not what one package does: a family lists the
languages and voices of all its packages, some packages are loaded through another file than
the first, some speak only under the cloning task, and some do not work on every backend. So
an installed model of the second kind is *prepared* before it is offered: the service loads it
and has it say one sentence, and keeps what it found (`Preparation`, in `prepared.json` of the
user's data folder).

- **What is found out.** The file that loads it; whether it has named voices, one voice of its
  own or none; whether it reads with a recording, and under which task; whether the engine
  takes a language with it; its sample rate; where it ran. Then, for as long as it is quick
  (15 s), a sentence in each other language and with each other voice its family lists: what
  the model refuses is not listed as a voice. A sentence that comes out several times shorter
  than it takes to say is noted (`cut_short`): the model is still offered, and the user is
  told.
- **When.** After a download; at start, for a model found installed that nothing is known of;
  and for every installed model, tried or not, when the service is set to a graphics backend
  the model was never tried on. A tried model on the processor is not prepared: it is as the
  catalog says the moment its files are there. `POST /api/models/prepare` asks for it again.
- **In a program of its own.** The engine ends the process on some errors (an assertion of
  ggml's Vulkan backend with one family did, on the one card this ran on). The service
  therefore prepares in a child, `utts-service --prepare <model>`, which writes what it found
  to a file and has twenty minutes. A child that does not come back on a graphics backend is
  tried once more on the processor, and the record says both: what was asked and what worked.
  From then on the service loads that model on the processor, whatever `backend` says.
- **What it is worth.** A record is of one revision of the model's files, one engine and one
  version of this program, and is dropped when any of them changes. A model that fails has no
  voices and is shown as not working here, with the reason; it can be tried again.
  Preparing says that a model loads and makes sound: it does not judge how it sounds.

#### The voice store

A model that clones a voice reads with a recording of somebody speaking, and some need the
words said in it. The recordings are files in a folder, in the layout of audio.cpp's
`--voice-dir`: `<name>.wav`, a line `<name>|<words>` in the file `prompt_text`, and optionally
`<name>.json` with a name to show, the language and the gender. There are two folders: the
user's (`voices` in the data folder), and one that comes with the program, with six short
recordings in English, Spanish and French made with this project's own Kokoro voices
([scripts/make-reference-voices.py](scripts/make-reference-voices.py)), so that a model that
only clones is not mute when it is installed. The user's recording wins over a shipped one of
the same name.

Each recording is a voice of every installed model that reads with recordings, once for each
language of the model (`es-maria`), and without a recording such a model has no voice at all.
The default voice of a model is one of its own before a recording, and of the recordings one
in the language it was made in.

The store is written by whoever adds a voice, not by the service: `add_voice` and
`remove_voice` of `voice_store` write and delete the three kinds of file, each replaced in one
step so that the service never reads half of one, and the sound last, because a recording is a
voice from the moment its `.wav` is there. The reader's *Recorded voices* window uses them on
the folder the service names (`recordings`), and then has the service read its folders again
(`refresh`, `POST /api/models/refresh`); a file put there by hand is found the same way. The
window records with `utts::audio_out::Recorder`, the capture side of the same miniaudio the
programs play with, at the 24 kHz of the shipped recordings, and asks for the confirmation
that the voice may be copied; the moment of it goes into `<name>.json` as `consent`. The
service never records, and no recording travels through an interface: on one machine, for one
user, a folder is the interface.

#### The mark of artificial speech

Every audio file a program saves says that a machine made the speech in it:
`utts::audio::wav_synthetic_chunks` and `mp3_synthetic_tag` (`core/.../audio/provenance.h`,
in `utts_common`, so that the command line has them without the core) make an XMP packet with
IPTC's digital source type `trainedAlgorithmicMedia` and a comment for the file's own tags. A
WAV file takes them as two chunks after its samples, and an MP3 file as an ID3 tag in front of
its frames; the reader, which writes an MP3 as the sound arrives and learns the model at the
end, leaves room in the tag and writes it again. Audio that goes to another program through an
interface is raw sound and is not marked: what is asked of whom, and why, is in
[LICENSES.md](LICENSES.md#artificial-speech-copied-voices-and-the-european-ai-act).

#### The models folder

Models are data that the user places: several hundred megabytes each, which need not be on the
drive of the program or of the user's profile. One folder is where models are installed, and it
is the first of `model_dirs`; the others in the list are only looked into.

- **Where it comes from**, the first that applies: `--models-dir` on the command line; the
  user's `config.json`; `install.json` next to the executables, which an installer leaves with
  the choice of whoever installed the program; the per-user default. `install.json` is read by
  the service alone and only when the user's own settings name no folder, so a user who moves
  their models is never overruled by it.
- **Changing it** is a setting like the others that change while the service runs
  (`models_dir`, over IPC and REST, with the token). `ModelDownloader::relocate` makes the new
  folder, checks that it can be written to, and moves what the old one has of each model of the
  catalog: its files and the beginnings of files that a download left. Within a drive it
  renames. To another drive it copies every file of a model under a temporary name, gives them
  their names when all of them are there, and only then deletes the originals; anything that
  goes wrong on the way puts that model back as it was, and the others still move. A file that
  is already in the new folder is never written over. The move runs on the inference thread:
  it is refused while a download is in progress or something is being read, and the models in
  memory are unloaded first, because the engine keeps their files open. Before the first file
  moves, the configuration is made to name both folders, so that a service that is stopped
  half way finds every model when it starts again.
- **What it leaves.** The old folder is removed when it is empty. A model that could not be
  moved stays where it was, and that folder stays in the list, so it is still found. Only files
  that the catalog names are touched: whatever else the user keeps in either folder is theirs.
- **Paths in any script.** audio.cpp takes the path of a model as narrow text and reads it in
  the code page of the process. On Windows the programs that embed the engine carry a manifest
  that makes that code page UTF-8 ([core/resources/](core/resources/utf8-code-page.manifest)),
  which Windows 10 version 1903 and later honor; `platform::path_for_narrow_api` covers older
  versions with the system's code page when the name fits in it and with the short file name
  otherwise, and refuses with a message that says why when neither exists.

#### Several copies of the program on one machine

A developer's build tree, an installed copy and the copy that a test installs can be on the same
machine at once. Three mechanisms keep them apart:

- `UTTS_DATA_DIR` replaces the per-user folders (settings, token, default models folder, the
  reader's data) with one folder, for every program of the project.
- An endpoint of its own (`--endpoint`, `UTTS_ENDPOINT`) is a service of its own: the
  single-instance lock is per endpoint. The lock is a named mutex on Windows and a file
  elsewhere, kept where the socket is by default and not with the user's data: in
  `$XDG_RUNTIME_DIR/universal-tts`, and on macOS in the temporary folder the system keeps for
  the user (the data folder only when neither can be used).
- The service says, in its status, which folder its executable is in (`program_dir`).
  `utts --own` compares that with its own folder before doing anything, and ends with exit
  code 3, having done nothing, when another copy's service is the one that answers; `utts stop
  --own` leaves such a service running. `utts-reader --quit --own` passes its folder to the
  reader that is running, which quits only when it is the same copy. Everything the installer
  asks of the programs goes through these, so installing, updating or removing one copy never
  stops another copy's service, moves its models or deletes them.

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

1. Among the runnable jobs, the one with the highest priority: `interactive` (someone is
   listening: the reader, SAPI, `utts speak` through the speakers) > `normal` (REST, unless the
   request says otherwise) > `batch` (the reader's export to a file).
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

**Settings that change while the service runs.** The default model, the backend, the device, the
threads and the three limits above can be changed without a restart (`set_config` over IPC,
`POST /api/config`, `utts config`, the reader's settings). Nothing else can: what decides who
may talk to the service is read once, when it starts. A change goes through three steps, and a
step that fails stops it:

1. It is validated as a whole: ranges, a backend name the service knows, a model of the catalog.
2. It is written into the configuration file the service was started from. Only the changed keys
   are touched; the file is written next to itself and renamed over the old one. A file that is
   not valid JSON is left alone and the change is refused, so a setting never differs from what
   the next start would read. (Comments in the file are not kept.)
3. It is applied on the worker thread, the only one that loads and unloads models. Models that
   were loaded with another backend, device or number of threads are unloaded and come back with
   the new ones when they are next needed; a lower limit of resident models evicts the ones used
   longest ago.

A backend the engine library was not built with is accepted and falls back to the CPU when a
model is loaded, as it does when it comes from the file; `utts config` and the reader say so.
The same happens with the packaged engine on a machine whose graphics driver has no Vulkan:
the backend library is there and is not loaded. A model that was found not to work on the
configured backend when it was prepared is loaded on the CPU.
The reader also says what each model in memory really runs on, which is not always what was
asked for.

On an NVIDIA card the service turns off one optimization of ggml, its CUDA graphs: with it, a
process that kept synthesizing crashed inside the driver on the one card this was run on
([BENCHMARKS.md](BENCHMARKS.md#ggmls-cuda-graphs-are-turned-off)). ggml has one switch for it at
run time, an environment variable it reads once, so the engine adapter sets it in the service's
own process before any model is loaded. `UTTS_CUDA_GRAPHS=1` in the environment leaves the
engine as it was built. It is the only place where the service changes how the engine computes.
When the default model is not installed, a request that names no model is served by an installed
one, so installing another model than the default is enough to hear something.

Keeping weights in RAM and uploading them to VRAM on demand does not exist in audio.cpp. It remains
a technical proposal in [docs/proposals/](docs/proposals/) and is not assumed in the design.

### `api/ipc/` — local protocol

Transport: named pipe `\\.\pipe\utts-<user SID>` on Windows; Unix socket at
`$XDG_RUNTIME_DIR/universal-tts/service.sock` on Linux and at
`$TMPDIR/universal-tts-<uid>/service.sock` on macOS. The `UTTS_ENDPOINT` variable overrides it,
which is how the tests bring up isolated instances. On macOS a client can also name an endpoint
`mach:<service name>`: the same byte stream carried by XPC messages to a Mach service of the
user's session ([transport_mach.cpp](api/ipc/src/transport_mach.cpp)). The service does not
listen that way; it is how the one client that runs in a sandbox reaches a relay, described
under the macOS voices below.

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
6. **Token.** Calls that change state (load, unload, cancel, refresh, download, delete, change
   settings, shut down) require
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
        A1["SAPI 5 application\n(System.Speech, SAPI.SpVoice)"] --> A2["utts-sapi64.dll, utts-sapi32.dll\nISpTTSEngine"]
    end
    subgraph Linux
        B1["spd-say, Orca"] --> B2["speech-dispatcher"] --> B3["sd_utts\n(output module)"]
    end
    subgraph macOS
        C1["say, AVSpeechSynthesizer,\nVoiceOver"] --> C2["Audio Unit extension\nAVSpeechSynthesisProviderAudioUnit\n(in a sandbox)"] -->|XPC| C3["utts-voices-relay\n(started by launchd)"]
    end
    A2 & B3 & C3 --> S["utts-service"]
```

The three exist. The details and limitations of each integration are in
[COMPATIBILITY.md](COMPATIBILITY.md) and in [docs/research/](docs/research/).

### `platform/linux/speechd/` — Speech Dispatcher module

`sd_utts` is an *output module*: a program that Speech Dispatcher starts and talks to through
its standard input and output, in a line protocol of its own
([docs/research/speech-dispatcher.md](docs/research/speech-dispatcher.md)). It holds no engine
and no model. It keeps two connections to the service, one that speaks and one that lists the
voices, and starts the service when it is not running, from the folder of its own real file:
the package installs a link to it where Speech Dispatcher looks, and the link is followed.

- **Audio goes back through the server.** The module asks for the audio at interactive
  priority and hands it to Speech Dispatcher as it arrives (16-bit mono, 4096 samples per
  event), so the server plays it on the user's sound system and the module has no audio device.
  A server that wants the module to play by itself (before 0.11) is refused at the start.
- **One thread reads, one speaks.** The reader of the protocol never waits for a synthesis, so
  STOP and PAUSE are obeyed while audio is still arriving: they cancel the request in the
  service and the message ends with exactly one closing event.
- **Text.** SSML is reduced to plain text and its marks; a mark is reported when the audio
  before it has been handed over. A voice is named by its id in the service, and the module
  speaks with the model it listed that voice with; an id that a second model has too is listed
  as `model/voice`. Without a name, the language chooses one. Speech Dispatcher's rate (−100 to 100) becomes a speed between a
  third and three times, and its volume a gain.
- The protocol is in a library ([module.cpp](platform/linux/speechd/src/module.cpp)) that reads
  and writes streams and speaks through an interface, which is how the `unit` suite tests it on
  every system with a service of its own making.

### `platform/windows/sapi/` — SAPI 5 engine

An in-process COM server that SAPI loads into every application that speaks with one of the
voices. It is written to be a good guest in someone else's process:

- **No engine and no model in the DLL.** It links the SDK's client and the C runtime statically
  and uses no ATL and no Qt, so it needs no other file of ours, and no runtime, to be found by
  the program that loads it. Each `Speak` call is a request to the service, which it starts when
  it is not running.
- **Built twice**, for 64-bit and for 32-bit applications (`utts-sapi64.dll`, `utts-sapi32.dll`),
  in build trees of their own ([scripts/build-sapi.ps1](scripts/build-sapi.ps1)). A 32-bit
  application talks to the same 64-bit service.
- **`Speak` never blocks on the service.** A worker thread receives the audio into a bounded
  queue; the calling thread writes it to SAPI in pieces of 50 ms and asks SAPI every 25 ms
  whether it should stop, skip or change rate or volume. Stopping returns at once and cancels the
  request in the service.
- **The text is planned before anything is asked** ([speech_plan.cpp](platform/windows/sapi/src/speech_plan.cpp)):
  SAPI hands over a list of fragments with their own rate, volume, silences, bookmarks and
  spell-out marks; consecutive fragments with the same state become one request, and every
  position is mapped back to the UTF-16 offsets of the text the application gave.
- **Rate** is the service's speed, 3^(rate/10), so that SAPI's −10 to +10 covers a third to three
  times the speed. **Volume** is applied to the samples in the DLL.
- **Events:** sentence and word boundaries and bookmarks. Text positions are exact; the time of
  a word inside a segment is estimated from its share of the segment's text.

The registry is written by a separate program, `utts-sapi` ([apps/sapi-tool/](apps/sapi-tool/)),
not by `regsvr32`: the list of voices comes from the running service, and one elevation has to
cover the 64-bit and the 32-bit registry views. The program asks the service for the voices
without elevation, writes a plan to a file, and starts itself elevated to apply it. The elevated
half takes nothing else from the caller: it computes the paths of the DLLs from its own location,
checks the size and the shape of the plan, and reports through its exit code.

### `platform/macos/voices/` and `apps/voices-relay/` — the macOS voices

macOS takes voices from a *speech synthesis provider*: an Audio Unit extension inside an
application, which the system starts in a process of its own whenever something speaks with one
of its voices, and which it runs in a sandbox
([docs/research/macos-avspeech.md](docs/research/macos-avspeech.md)). Ours
([extension.mm](platform/macos/voices/src/extension.mm), Objective-C++) holds no engine and no
model: it is a client of the SDK, like the other two adapters.

```mermaid
flowchart LR
    Y["macOS speech\n(say, VoiceOver, applications)"] -->|"SSML, pulls audio"| E["UniversalTTSVoices.appex\nsandbox"]
    E -->|"XPC: mach:&lt;group&gt;.relay"| L["utts-voices-relay\nlaunch agent, on demand"]
    L -->|"the service's socket"| S["utts-service"]
    R["utts-reader"] -.->|"gives launchd the agent,\nstarts the service"| L
```

- **The sandbox decides the route.** The extension can open no socket of the user's, no port of
  the machine (measured: both fail with `EPERM`) and start no program. It can look up a Mach
  service whose name begins with the identifier of the application group it is signed with. So
  the SDK is given an endpoint named `mach:<group>.relay`, and the IPC library carries the
  byte stream of the protocol in XPC messages.
- **`utts-voices-relay` is the other end** ([main.cpp](apps/voices-relay/main.cpp)): a launch
  agent of the user that declares that name, which makes launchd start it when the name is
  first asked for. For each connection it opens one to the service's ordinary socket and
  passes the frames along in both directions, unread; when the client goes, the service is
  told at once. It starts the service, the one next to itself, when it is not running. With
  nobody connected for a minute it ends. It serves a second name, `<group>.relay.running`,
  through which it never starts the service.
- **The service knows nothing of this.** The alternative, which Apple documents and other
  projects use, is a socket in the folder of the application group, where the sandbox does
  reach. On macOS 15 a program that opens that folder without an entitlement of its
  developer's team has the user asked for permission, and a service started in the background
  has nobody to ask. The relay needs no folder and no entitlement, and the service stays the
  same program on the three systems, with one endpoint.
- **The reader turns the voices on.** On its first start it writes the agent
  (`~/Library/LaunchAgents/<bundle id>.voices-relay.plist`, with the two names under
  `MachServices`) and gives it to launchd; a check box in its settings, or
  `utts-reader --system-voices off`, takes it away. A copy that was told to keep its things
  elsewhere (`UTTS_DATA_DIR`, `UTTS_ENDPOINT`) leaves the session alone.
- **The list of voices** is asked of the service when the system asks for it, through the name
  that starts nothing, and kept in the extension's own preferences for when the service does
  not run: looking at the system's voices does not start a service. Only the first time, when
  there is nothing to show, is the service started for it, after waiting a few seconds for the
  relay, because the system asks the moment it learns of the extension, which can be before
  the reader has installed the agent. With the relay gone the extension gives no voices: that
  is what turning them off means. The reader tells the system that the voices changed
  (`AVSpeechSynthesisProviderVoice.updateSpeechVoices`) when a model is installed or removed.
- **Names.** `UTTS <model> <voice>`, as on Windows. macOS lists none of the voices that share
  a name (measured), so a name that repeats gets its language after it, as the system's own
  voices have: `UTTS Supertonic 3 (Q8) F1 (English)`. The identifier,
  `<extension id>.<model>.<voice>`, is what a request brings back.
- **A request** is SSML. [speech_request.cpp](platform/macos/voices/src/speech_request.cpp),
  which has nothing of macOS in it and is tested on every system, turns it into stretches of
  text with their speed and volume, and silences; the percentage macOS writes in `<prosody
  rate>` is applied as it comes. A thread asks the service for each stretch and queues the
  audio, converted to the unit's 24 000 Hz when the model speaks at another rate; the system
  pulls it through the unit's render block, which waits for audio that is on its way instead
  of handing over silence, since the system takes audio faster than it plays it. A
  cancellation cancels the request in the service.
- **Built without Xcode.** The extension is an executable that CMake links with
  `NSExtensionMain` as its entry point; the packaging script makes the bundle around it and
  signs it into its sandbox.

### `apps/desktop/` — the reader

`utts-reader`, a Qt 6 Widgets application that lives in the notification area. It is one more
client of the service and can be closed without stopping it. Model management is not in it yet
(phase 4).

```mermaid
flowchart LR
    K["Shortcut\n(RegisterHotKey)"] --> A["App"]
    T["Notification area menu,\nwindow, second copy"] --> A
    A --> C["Selection capture\n(own thread)"]
    C -->|"1. UI Automation"| F["Application in front"]
    C -->|"2. Ctrl+Insert,\nclipboard restored"| F
    A --> R["Reader"]
    R -->|"SDK, interactive priority"| S["utts-service"]
    R --> P["Player\n(miniaudio)"]
    R -->|"sentence being heard"| W["Floating player,\nhighlight in the window"]
    A --> H[("History\nSQLite")]
```

- **Capture** ([selection_win.cpp](apps/desktop/src/platform/selection_win.cpp)). First the
  selection is asked for through UI Automation's text pattern, on the focused element and up to
  eight elements above it, from a thread of its own and with a time limit, because the answer
  comes from another program. An application that exposes its text and reports no selection has
  none. Only one that exposes nothing is sent a synthetic Ctrl+Insert — the older of the two
  standard copy shortcuts, because Ctrl+C interrupts the running program in a terminal — and
  never if its window is a terminal's. The clipboard is saved format by format before and put
  back after, marked so that clipboard histories do not record the restoring. Password fields
  are refused before anything is read.
- **Reader** ([reader.cpp](apps/desktop/src/reader.cpp)). One worker thread, one connection to
  the service that is reused, one audio device. The audio is played as it arrives, with four
  seconds of it queued at most, so the service is not asked to synthesize minutes of a text the
  listener may stop. The GUI thread compares the frames the device has played with marks that say
  where each sentence starts, so "the sentence being heard" is the one leaving the speakers, not
  the one being synthesized. Pausing pauses the device. Going to the next or the previous
  sentence, or changing the speed or the voice, starts a new request at a sentence boundary. A
  generation counter is the single source of "this job is stale".
- **Shortcuts and second copies** ([native_events_win.cpp](apps/desktop/src/platform/native_events_win.cpp)).
  A hidden top-level window owns the shortcuts and receives the command line of a second copy as
  a `WM_COPYDATA` message of a fixed shape. Any program of the same user can send that message;
  what it can ask for is what the command line can: read a file aloud, pause, stop, quit.
- **Floating player.** A tool window that is shown without activation and refuses it
  (`WS_EX_NOACTIVATE`): the application the user is reading in keeps the keyboard. For the same
  reason the keyboard cannot reach it, so nothing is offered only there: pause, stop and previous
  and next sentence are also in the notification area menu and in the window's menus (the first
  two behind system-wide shortcuts as well), and speed and voice are in the window and in the
  settings.
- **Data.** `settings.ini` and `history.sqlite` in `%LOCALAPPDATA%\UniversalTTS\Reader`, and on
  Linux in `$XDG_DATA_HOME/universal-tts/reader`, next to the service's. The history is plain
  SQLite with `secure_delete`, so removed texts are overwritten in the file.
- **On Linux** the same application has other code for what it asks of the system
  ([apps/desktop/src/platform/](apps/desktop/src/platform/), the `*_linux.cpp` files):
  - *Shortcuts*: a key grabbed on the root window of the X server, once for each state of Caps
    Lock and Num Lock, over a connection of the reader's own, so that it does not depend on how
    Qt draws its windows and so that two programs really compete for a key. A key held down
    repeats as a release and a press at the same instant, which is how one press is told from
    its repetitions. Wayland gives a program no such thing, and through XWayland a grab only
    works while an X11 window has the keyboard: in a Wayland session the shortcut is refused,
    with the instructions to bind `utts-reader --read-selection` in the desktop's settings.
  - *The selected text*: the X primary selection, which applications offer the moment text is
    selected. It is asked for from the capture thread over one more connection, in pieces when
    it is large (INCR), with a time limit. Nothing is copied, no key is sent and the clipboard
    is never touched, so the accessibility and copy-keystroke steps of Windows have no Linux
    counterpart. In a Wayland session `wl-paste --primary` is tried first when it is installed.
  - *Second copies*: a socket in the user's runtime folder (`$XDG_RUNTIME_DIR`), which only the
    user can open; a command is the arguments separated by zero bytes, at most 64 KB, and what
    it can ask for is what the command line can. The single-copy lock is a lock file there.
  - *Start with the session*: an XDG autostart entry in `~/.config/autostart`.
  - *No notification area*: some desktops have none (GNOME, as it comes). There the window is
    minimized when it is closed instead of hidden, so that the program, which goes on waiting
    for its shortcuts, can still be found.
  - It uses the Qt of the system, 6.4 or later (Ubuntu 24.04 has 6.4.2).
- **On macOS** (the `*_mac.*` files of the same folder):
  - *Shortcuts*: the system's hot keys (`RegisterEventHotKey`), which need no permission. The
    system gives one combination to every program that asks for it, unless they ask for it
    exclusively, which the reader does: only then is a second request refused, and only when
    the other program asked the same way.
  - *The selected text*: asked of the focused element of the application in front through the
    accessibility interface, which changes nothing; an application that does not expose its
    text is sent Command+C, and the clipboard is put back. Both need the Accessibility
    permission, and the reader says where to give it.
  - *Second copies*: the socket and the lock file of the Linux code, in the user's temporary
    folder.
  - *Start with the session*: a launch agent in `~/Library/LaunchAgents`, which the user sees
    and can turn off in the system's settings.
  - *The floating player* is a panel that does not become the key window. Keeping a click on
    it from bringing the reader to the front takes a method of the panel that Apple does not
    document; it is called only where it exists.
  - *The system's voices*: the launch agent of the relay, above.
  - It carries its own Qt: see the application bundle, below.
- **Settings window.** Four short pages. The last one, *Speech engine*, holds nothing of the
  reader's: it shows the service's settings, as the service reports them together with the
  processor, the memory and the graphics cards it sees, and sends changes back with `set_config`.
  It offers the backends the engine library was built with and no others. What the service
  refuses is said on the page and what was asked for stays in the controls; news from the service
  never overwrites a value somebody is changing. The window is always as large as its tallest
  page needs at its real width, and follows it when a note appears or a text arrives: a window
  that keeps its first size has its rows squeezed when a page comes to need more room. Qt asks
  only the page that is showing how tall it is, and a page that is not showing tells nobody that
  it changed, so the pages answer for themselves and the window is told
  ([settings_dialog.cpp](apps/desktop/src/ui/settings_dialog.cpp)).
- **Recorded voices** ([voices_dialog.cpp](apps/desktop/src/ui/voices_dialog.cpp),
  [recordings.cpp](apps/desktop/src/recordings.cpp)). The window lists the recordings of
  [the voice store](#the-voice-store) as the service reports them, with the installed models
  that read with each; another records one at the microphone or takes a WAV file and does not
  save it until its user confirms that the voice may be copied. The microphone is an interface
  of that window, so that its tests record what they choose. A voice id that several installed
  models have, as every recorded voice does once two models clone, is kept by the reader as
  `model/voice`, which the service takes.
- **The part of a recording that is kept** ([waveform_view.cpp](apps/desktop/src/ui/waveform_view.cpp)).
  A recording is examined, not changed: `examineClip` says whether a voice can be heard in it
  and where, with a breath of room around it, and that is where a box is put over the drawn
  wave. The person moves the box; what is saved, and what *Listen* plays, is `cutClip` of the
  recording and the box: those samples, brought in and out over five thousandths of a second
  so that a cut does not click, and made louder when the voice is quiet. The box is never
  shorter than two seconds or longer than thirty, the limits of the voice store. While the
  microphone records there are no samples yet, and the widget draws the level it is told
  twenty-five times a second.
- **Pictures** ([icons.cpp](apps/desktop/src/ui/icons.cpp)). The mascot, and the icons of the
  toolbar, the menus and the buttons, are PNG files of 128 pixels compiled into the program and
  scaled when asked for; they carry their own colours and read on a light window and on a dark
  one. PNG is the one format Qt reads without a plugin, and the package ships none. The symbols
  of the floating player are still drawn in code, in the colour of its text.
  `utts_desktop_tests --pictures <folder>` draws the windows into files without showing them,
  to look at what a change did.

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

### `packaging/linux/` — the Debian package

[scripts/package-linux.sh](scripts/package-linux.sh) stages a finished build and calls
`dpkg-deb`. The programs, the engine library and what they read keep the layout of the build,
in `/usr/lib/universal-local-tts`, so that each finds the others the way it does there: the
service looks for the engine library next to itself (`RUNPATH $ORIGIN`), and the clients for the
service next to their real file. `/usr/bin/utts`, `/usr/bin/utts-reader` and
`/usr/lib/speech-dispatcher-modules/sd_utts` are links into that folder. The dependencies are
worked out by `dpkg-shlibdeps` from the libraries the programs are linked with, plus the two Qt
plugins no library names. Nothing runs as root and no system service is installed: the service
is still one per user, started on demand. Before the files are removed or replaced, the
package's `prerm` ends the programs that run from it, found by the file each process runs:
first the clients, which would start the service again, then the service. The script refuses an
engine built for this machine only (`--cpu-arch native`) and license notices of another
audio.cpp commit than the engine's, as the Windows one does. Qt is not in the package.

### `packaging/macos/` — the macOS application

[scripts/package-macos.sh](scripts/package-macos.sh) makes `Universal TTS Reader.app` and a
disk image from a finished build, by hand: no `macdeployqt`, so that what goes in is a list.

```
Universal TTS Reader.app/Contents/
  MacOS/       utts-reader (what the application starts), utts-service, utts, utts-voices-relay,
               and links to what they read next to themselves
  Frameworks/  the engine library, and the Qt frameworks the reader asks for
  PlugIns/     Qt's Cocoa and SQLite plugins; UniversalTTSVoices.appex, the voice extension
  Resources/   the icon, the catalog, the API description, eSpeak NG's data, the licenses
```

- The programs keep finding each other the way they do in a build: the service and the
  clients are in one folder, and what they read next to themselves is reached through links
  into `Resources`.
- **Qt is the Qt Project's** ([scripts/install-qt.sh](scripts/install-qt.sh)), whose frameworks
  name each other relative to the application and bring no other library. The frameworks are
  found by following what the reader and its two plugins ask for, reduced to the processor
  the programs were built for, and stripped of their headers.
- The script requires every library that any file asks for to be in the application or a part
  of macOS, and writes into the `Info.plist` the oldest macOS all of it was built for (13.3:
  the engine library and our programs; Qt's own floor is 12).
- **Signed from the inside out**, ad hoc by default: the libraries, the helper programs, the
  extension with its sandbox and application group, then the application. `--identity` signs
  with a Developer ID and the hardened runtime instead; that has not been tried.
- It refuses an engine built for this machine only and license notices of another audio.cpp
  commit, as the other two packaging scripts do.
- **Tests.** [tests/macos/smoke-package.sh](tests/macos/smoke-package.sh) mounts the image,
  copies the application out and uses it with folders and a service of its own, and checks
  with `dyld` that every library that gets loaded comes from the application or from macOS.
  [tests/macos/smoke-voices.sh](tests/macos/smoke-voices.sh) is the one test that uses the
  real places of a user, because macOS runs the extension and starts the relay itself: it is
  for a machine made for it, and refuses to run where the program is already in use.

### `packaging/windows/` — the Windows installer

[scripts/package-windows.ps1](scripts/package-windows.ps1) and
[packaging/windows/installer.iss](packaging/windows/installer.iss), an Inno Setup 6 script.
Inno Setup is a build tool: it is downloaded by a script, checked against a pinned SHA-256 and
its signature, and nothing of it is kept in the repository.

- **The package is made from a list, not from the build folder.** The script copies the named
  files into a staging folder, then reads the import tables of every executable and DLL there
  and requires each DLL they load to be in the package or to be a signed part of Windows. A
  program that works on the build machine because of something installed there fails the
  packaging, not the user. It also refuses an engine built for the local processor only, one
  for a graphics card other than the Vulkan backend as a library of its own (the only file of
  a vendor that one needs, `vulkan-1.dll`, comes with the graphics driver and is not packaged),
  an engine from another audio.cpp commit than the license notices are for, and a package with
  a license missing.
- **Signed where the certificate is.** `package-windows.ps1 -Sign` signs the files built
  here, and has Inno Setup sign the uninstaller and the installer, with a code signing
  certificate of the user's certificate store; files that come signed by their publisher are
  left as they are. The key of such a certificate lives on a token or in its issuer's cloud
  service, so CI cannot sign: CI builds and tests the installer unsigned on every change, and
  a release is built and signed on its publisher's machine.
- **Per-user by default.** The installer needs no administrator rights; `/ALLUSERS` is the
  exception and then installs the programs and nothing else, because it runs as an
  administrator who may not be the person who will use them.
- **The installer does not know how models work.** It asks for the folder and for the models,
  and then drives the installed `utts`: `utts --own config models_dir <folder>` starts the
  service (which is also the check that the program runs on this computer) and
  `utts --own pull <models> --status-file <file>` downloads, with the progress read from that
  file. Verification, resuming and moving are the service's, the same code the reader uses.
  The service is stopped at the end.
- **Removing** stops the reader and the service of this copy, asks the service to delete the
  models it installed when the user wants that (`utts --own rm --all`), and keeps models and
  settings otherwise, leaving a one-line note of where the models are when that is not the
  default folder.
- **Tests.** `tests/packaging/install-silently.ps1` runs the unattended paths.
  `tests/packaging/drive-installer.ps1` drives the wizard itself: it creates a second Windows
  desktop (`CreateDesktop`), starts the installer on it, reads the texts of each page, takes a
  picture of it (`PrintWindow`) and presses its buttons by posting them the message a click
  sends. Nothing appears on the desktop of whoever runs it, so it runs on a developer's
  machine as well as in CI. Both give the installed programs a data folder, an endpoint and a
  port of their own, refuse to start where the installer's product is already installed, and
  remove what they installed when they fail. The wizard is also walked with the download
  skipped and with a download made to fail, by giving the service an address where nobody
  answers. What cannot stay inside the test's folders is behind two switches that CI uses:
  the installer's two tasks, and the installation for all users with its system voices, for
  which the end-to-end test of the voices is run on the installed programs.

## Repository structure

```
apps/        service/ (utts-service), cli/ (utts), common/ (arguments, signals), desktop/ (utts-reader), sapi-tool/ (utts-sapi), voices-relay/ (utts-voices-relay, macOS)
core/        utts_common (errors, logging), utts_core (inference, text, audio, models, service, platform), utts_mp3 and utts_engine_audiocpp
api/         common/ (shared management API), ipc/ (protocol, transport, client, server), rest/
sdk/         c/ (utts.h, utts_client library), cpp/ (utts.hpp), examples/
platform/    audio-out/ (playback with miniaudio, for the CLI and the desktop application, and recording from the microphone, for the reader's recorded voices), windows/sapi/ (SAPI 5 engine), linux/speechd/ (Speech Dispatcher module), macos/voices/ (speech synthesis provider extension), markup/ (the XML helpers the last two share)
tests/       unit/, api/, integration/, desktop/, sapi/, packaging/, linux/, macos/, benchmarks/
catalog/     catalog of models and voices
voices/      the recordings that come with the program, for the models that clone a voice
packaging/   windows/ (the installer), linux/ (what the Debian package adds), macos/ (what the application bundle adds), licenses/ (notices of what a package carries besides what the build leaves)
scripts/     engine build, packaging and utilities
docs/        research, API, proposals
third_party/ single-header dependencies and the LAME encoder, with their licenses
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
- The system adapters live under `platform/<system>/` instead of a separate `adapters/`
  directory: `platform/windows/sapi/`, `platform/linux/speechd/` and `platform/macos/voices/`.
- The reader's own Windows, Linux and macOS code is in `apps/desktop/src/platform/`: nothing
  else uses it.
- The tests of the transports and of the SDK are in `tests/api/`. There is no
  `tests/compatibility/`: what was checked against other programs is in
  [COMPATIBILITY.md](COMPATIBILITY.md), and the scripts that did it are in `scripts/`.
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
| miniaudio | Playback in the CLI and in the reader | MIT-0 or public domain |
| LAME 3.100 (encoder library only) | MP3 output in the service, the CLI and the reader | LGPL-2.0-or-later, linked statically; see [LICENSES.md](LICENSES.md) |
| The system's HTTP client: WinHTTP, or libcurl loaded at run time | Model downloads | Part of the system; not distributed |
| Qt 6: Core, Gui, Widgets, Sql with its built-in SQLite (`utts-reader` only); on Linux and macOS also Network. On Linux the system's own Qt; on Windows and macOS the Qt Project's, shipped with the program | Graphical interface, history, the socket between copies | LGPL-3.0, linked dynamically |
| libxcb, libxcb-keysyms (`utts-reader` on Linux) | Shortcuts and the selected text, from the X server | MIT (X11); the system's, not distributed |
| Microsoft Visual C++ and OpenMP runtime (Windows) | The compiler's libraries | Microsoft's redistribution terms. The installer puts them next to the programs; see the open question in [LICENSES.md](LICENSES.md#the-visual-c-runtime-next-to-gpl-programs-an-open-question) |

There is no Electron, Tauri, Rust, Python, Node.js or WebView at runtime. The license analysis is
in [LICENSES.md](LICENSES.md).
