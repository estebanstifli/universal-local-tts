# Universal Local TTS

[![CI](https://github.com/estebanstifli/universal-local-tts/actions/workflows/ci.yml/badge.svg)](https://github.com/estebanstifli/universal-local-tts/actions/workflows/ci.yml)

A local, free-software, cross-platform speech service built on
[audio.cpp](https://github.com/0xShug0/audio.cpp): a single process per user loads the neural
models only once and offers them to the whole machine over local IPC, over an OpenAI-compatible
REST API and, later on, as native operating system voices. No telemetry, no accounts, and offline
once the models are installed.

> **Status: phase 1 of 7 finished.** What exists and is tested today is the service, the command
> line, the REST API and the SDK, on Windows and on Linux; on macOS it builds and passes the tests
> in CI, but nobody has used it on a Mac. **These do not exist yet:** the desktop application, the
> selected-text reader, the SAPI 5 voices, the Speech Dispatcher module, the macOS extension and
> the installer. The details are in [PROGRESS.md](PROGRESS.md) and what has been tested on each
> platform is in [COMPATIBILITY.md](COMPATIBILITY.md).

## What it does today

- **`utts-service`**: one instance per user. It loads the model on first use, shares it among
  all clients, unloads it after a while without use and returns the memory.
- **Streaming synthesis**: the text is chunked so that the first audio arrives early (between
  1.2 and 1.5 s depending on how long the first sentence is, on a Ryzen 9 3900XT with CPU only)
  and the rest is synthesized while the earlier part plays.
- **Immediate cancellation** for the listener, priorities (interactive, normal, batch) and
  round-robin scheduling among simultaneous requests.
- **`utts`**: a command-line tool that speaks, saves WAV files, lists voices and models and
  manages the service.
- **REST API** on `127.0.0.1:7701`, compatible with OpenAI's `POST /v1/audio/speech`, with
  checks against requests forged from the browser. See [docs/api/](docs/api/README.md).
- **Native SDK** in C, with a header-only C++ wrapper. See [sdk/](sdk/).
- **Default model: Kokoro-82M** (Apache-2.0, 190 MB): 49 voices in English (US and UK), Spanish,
  French, Italian, Brazilian Portuguese, Hindi and Mandarin Chinese.

## Try it on Windows

Requirements: 64-bit Windows 10 or 11, Visual Studio 2022 Build Tools with the C++ workload,
CMake 3.21 or later, Git and Python 3 (only to download the model).

```powershell
# 1. The engine. audio.cpp is built separately as a C library, without modifying it.
git clone https://github.com/0xShug0/audio.cpp ..\audio.cpp
.\scripts\build-audiocpp.ps1 -Source ..\audio.cpp

# 2. The default model (190 MB, its SHA-256 is checked).
python scripts\fetch_model.py

# 3. The project and its tests.
.\scripts\build.ps1 -Test

# 4. Speak. The service starts on its own.
cd build\release\bin
.\utts speak "Hola, esto es una prueba." -l es
.\utts speak "Saved to a file instead." --no-play -o prueba.wav
.\utts voices --language es
.\utts status
.\utts stop
```

The build in step 1 uses the instruction set of this machine's CPU by default
(`-CpuArch native`): it is the fastest one here and **is not suitable for taking to another
machine**; for that, use `-CpuArch avx2` or `baseline`.

The integration tests need the model; if they do not find it they are skipped and say so. To
point them at another directory: `.\scripts\build.ps1 -Test -ModelsDir D:\modelos`.

### From other programs

```powershell
Invoke-WebRequest http://127.0.0.1:7701/v1/audio/speech -Method Post -ContentType 'application/json' `
  -Body '{"model":"kokoro","input":"Hello from a local model.","voice":"af_heart"}' -OutFile hello.wav
```

```python
from openai import OpenAI
client = OpenAI(base_url="http://127.0.0.1:7701/v1", api_key="unused")
with client.audio.speech.with_streaming_response.create(
    model="kokoro", voice="af_heart", input="Hello!", response_format="wav"
) as response:
    response.stream_to_file("hello.wav")
```

There are complete examples in curl, Python, JavaScript, PowerShell and C++ in
[docs/api/examples/](docs/api/examples/), and for the native SDK in [sdk/examples/](sdk/examples/).

## Try it on Linux

Tested on Ubuntu 24.04 under WSL2 with g++ 13.3 and CMake 3.31, without installing any other
package. Requirements: a compiler with C++20, CMake 3.21 or later, make or Ninja, and Python 3 to
download the model.

```sh
git clone https://github.com/0xShug0/audio.cpp ../audio.cpp
sh scripts/build-audiocpp.sh --source ../audio.cpp
python3 scripts/fetch_model.py
sh scripts/build.sh --test
cd build/release/bin
./utts speak "Hola desde Linux." -l es --no-play -o prueba.wav
```

Playback through speakers has not been tested on Linux; `--no-play -o` writes a WAV file.

`sh scripts/build.sh --no-service --test` builds and tests everything that does not need the
engine (core, IPC and REST servers, SDK, CLI) without audio.cpp having been built.

## macOS

The same scripts used on Linux build the engine and the project on macOS. On the GitHub Actions
`macos-15` (arm64) runner the three test suites pass, with real Kokoro synthesis, and
`scripts/smoke.sh` starts the service and synthesizes through the command line and through REST.
**Nobody has used it on a real Mac:** no audio has been played and nothing on the desktop side has
been tested. The engine is built without Metal.

## Continuous integration

[.github/workflows/ci.yml](.github/workflows/ci.yml) builds and tests every change on Windows,
Linux and macOS: on one hand everything that does not need the engine, and on the other the full
service, which builds audio.cpp, downloads Kokoro, runs the real-audio tests and finishes with an
end-to-end test of the service (`scripts/smoke.ps1` and `scripts/smoke.sh`, which also work
locally).

## Configuration

Without any configuration it works with conservative values. The file is `config.json`:

| System | Configuration and token | Models |
|---|---|---|
| Windows | `%LOCALAPPDATA%\UniversalTTS\` | `%LOCALAPPDATA%\UniversalTTS\models\` |
| Linux | `~/.config/universal-tts/` | `~/.local/share/universal-tts/models/` |
| macOS | `~/Library/Application Support/UniversalTTS/` | `…/UniversalTTS/models/` |

`utts-service --print-config` shows the effective configuration. The most useful keys:

| Key | Default | What it is for |
|---|---|---|
| `model_dirs` | the user's models directory | Where to look for models, in the audio.cpp layout |
| `backend` | `cpu` | `cpu`, `cuda`, `vulkan`, `metal` or `best`. Only `cpu` has been tested |
| `threads` | `0` | Inference threads; 0 = physical cores, 8 at most |
| `idle_unload_seconds` | `300` | Unload the model after this long without use; 0 = never |
| `max_loaded_models` | `1` | Models loaded at the same time; the least used one goes out first |
| `min_free_memory_mb` | `256` | Memory that must remain free after loading a model |
| `rest_enabled`, `rest_port` | `true`, `7701` | REST API |
| `rest_allowed_origins` | `[]` | Web origins that may call the API. Empty: none |
| `rest_require_token` | `false` | Require the token for synthesis as well |
| `rest_allow_remote` | `false` | Allow listening outside `127.0.0.1` (always with the token) |

`utts-service --profile low-power` and `--profile performance` apply two presets.

## Documentation

| Document | Contents |
|---|---|
| [PLAN.md](PLAN.md) | Phases, tasks and acceptance criteria |
| [PROGRESS.md](PROGRESS.md) | What is done and verified, and what is not |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Components, processes, IPC, security, decisions |
| [COMPATIBILITY.md](COMPATIBILITY.md) | What has been tested on each system and application |
| [BENCHMARKS.md](BENCHMARKS.md) | Real measurements of latency, speed and memory |
| [LICENSES.md](LICENSES.md) | Licenses of the code, the dependencies and the models |
| [docs/api/](docs/api/README.md) | REST API: OpenAPI, OpenAI compatibility, security, examples |
| [docs/research/](docs/research/) | Analysis of audio.cpp, Parrot, VoiceGarden-SAPI, Speech Dispatcher and macOS |
| [docs/proposals/](docs/proposals/audio-cpp-upstream.md) | Changes that would be worth proposing to audio.cpp |

## License

The code of this project will be published under **Apache-2.0** (reasoned proposal in
[LICENSES.md](LICENSES.md); the `LICENSE` file will be added once it is confirmed). The binaries
that include eSpeak-ng, which is required for Kokoro's phonemization, are distributed under
**GPL-3.0-or-later**. Each model has its own license, which the catalog shows before the model is
downloaded.
