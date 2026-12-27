# Universal Local TTS

[![CI](https://github.com/estebanstifli/universal-local-tts/actions/workflows/ci.yml/badge.svg)](https://github.com/estebanstifli/universal-local-tts/actions/workflows/ci.yml)

A local, free-software, cross-platform speech service built on
[audio.cpp](https://github.com/0xShug0/audio.cpp): a single process per user loads the neural
models only once and offers them to the whole machine over local IPC, over an OpenAI-compatible
REST API, to a reader for the text selected in any application and as native operating system
voices. No telemetry, no accounts, and offline once the models are installed.

> **Status: phases 1 to 4 of 7 finished.** What exists and is tested today is the service, the
> command line, the REST API and the SDK, on Windows and on Linux, and on Windows also the
> selected-text reader and the SAPI 5 voices. On macOS the service builds and passes the tests
> in CI, but nobody has used it on a Mac. **These do not exist yet:** the installer, the Speech
> Dispatcher module, the reader for Linux and macOS and the macOS extension. **It has been
> listened to once, by its author, who found that it sounds very good; nobody else has, and no
> screen reader has been tried.**
> The details are in [PROGRESS.md](PROGRESS.md) and what has been tested on each platform and
> with each application is in [COMPATIBILITY.md](COMPATIBILITY.md).

## What it does today

- **`utts-service`**: one instance per user. It loads the model on first use, shares it among
  all clients, unloads it after a while without use and returns the memory.
- **Streaming synthesis**: the text is chunked so that the first audio arrives early (between
  1.2 and 1.5 s depending on how long the first sentence is, on a Ryzen 9 3900XT with CPU only)
  and the rest is synthesized while the earlier part plays.
- **Immediate cancellation** for the listener, priorities (interactive, normal, batch) and
  round-robin scheduling among simultaneous requests.
- **`utts`**: a command-line tool that speaks, saves MP3 and WAV files, downloads and deletes
  models, lists voices and models and manages the service.
- **Model downloads** from the program itself: `utts pull`, or the Download button of the
  reader, fetches a model of the catalog from Hugging Face. A download can be stopped and
  continued, and every file is checked against its SHA-256 before it is installed.
- **REST API** on `127.0.0.1:7701`, compatible with OpenAI's `POST /v1/audio/speech`, with
  checks against requests forged from the browser. See [docs/api/](docs/api/README.md).
- **Native SDK** in C, with a header-only C++ wrapper. See [sdk/](sdk/).
- **`utts-reader`** (Windows): select text in any application, press a shortcut and hear it.
  It lives in the notification area, follows the reading sentence by sentence in a small
  floating player that never takes the keyboard, and also reads the clipboard and text files
  and saves them as MP3 or WAV. See [The reader](#the-reader-windows).
- **SAPI 5 voices** (Windows): every installed voice of the service can be registered as a
  system voice for programs that use SAPI 5 or `System.Speech`, 64-bit and 32-bit. See
  [System voices](#system-voices-sapi-5-windows).
- **Four models to choose from**, all small enough for a CPU. Kokoro is the default; the others
  are downloaded with `utts pull <model>` or from the reader.

| Model | Download | Voices and languages | License | Speed here¹ |
|---|---:|---|---|---:|
| `kokoro-82m` Kokoro 82M (default) | 190 MB | 49 voices: English (US and UK), Spanish, French, Italian, Brazilian Portuguese, Hindi, Mandarin Chinese | Apache-2.0 | 2× |
| `supertonic-3` Supertonic 3 | 193 MB | 10 voices that each speak 31 languages, at 44.1 kHz | BigScience OpenRAIL-M: free to use, also commercially, with use restrictions | 5× |
| `kitten-mini` KittenTTS Mini 0.8 | 302 MB | 8 voices, English | Apache-2.0 | 3.7× |
| `phonon-31m-en` Phonon 31m | 86 MB | 1 voice, English | Apache-2.0 | 4.2× |

¹ Times faster than real time on a Ryzen 9 3900XT, CPU only, 8 threads; the measurements are in
[BENCHMARKS.md](BENCHMARKS.md). They say how fast a model is, not how good it sounds: the models have
not been listened to one by one.

## Try it on Windows

Requirements: 64-bit Windows 10 or 11, Visual Studio 2022 Build Tools with the C++ workload,
CMake 3.21 or later and Git. Python 3 is needed only for the reader, to download Qt.

```powershell
# 1. The engine. audio.cpp is built separately as a C library, without modifying it.
git clone https://github.com/0xShug0/audio.cpp ..\audio.cpp
.\scripts\build-audiocpp.ps1 -Source ..\audio.cpp

# 2. The project.
.\scripts\build.ps1

# 3. The default model: Kokoro, 190 MB from Hugging Face, checked against its SHA-256.
#    The service starts on its own. Ctrl+C stops the download and the next pull continues it.
cd build\release\bin
.\utts pull

# 4. Speak.
.\utts speak "Hola, esto es una prueba." -l es
.\utts speak "Saved to a file instead." --no-play -o prueba.mp3
.\utts voices --language es
.\utts status
.\utts stop
```

`utts models` lists the catalog with what is installed, `utts pull supertonic-3` downloads
another model, `utts rm <model>` deletes one, `utts config default_model supertonic-3` makes it
the one that speaks when no model is named, and `-o` writes MP3 or WAV depending on the name of
the file. A voice chooses its model: `.\utts speak "Hola." --voice es-F1` speaks with Supertonic
when it is installed, and the model that was loaded gives way to it.

The build in step 1 uses the instruction set of this machine's CPU by default
(`-CpuArch native`): it is the fastest one here and **is not suitable for taking to another
machine**; for that, use `-CpuArch avx2` or `baseline`.

`.\scripts\build.ps1 -Test` also runs the tests. The ones with real audio need the model; if
they do not find it they are skipped and say so. To point them at another directory:
`.\scripts\build.ps1 -Test -ModelsDir D:\modelos`.

### On an NVIDIA graphics card

The engine library is built for one backend. With the CUDA toolkit installed, a second one is
built next to the first, and the project against it:

```powershell
.\scripts\build-audiocpp.ps1 -Source ..\audio.cpp -Backend cuda    # into build\audiocpp-cuda
.\scripts\build.ps1 -BuildDir build\cuda -AudioCppRoot build\audiocpp-cuda
cd build\cuda\bin
.\utts config backend cuda
.\utts load                       # "loaded kokoro-82m on cuda in ... ms"
```

The first step took 55 minutes on the machine of the benchmarks. The service loads NVIDIA's
`cublas64_13.dll` from the toolkit, which was in `PATH` there once the toolkit was installed; it
is not copied next to the programs. A model that cannot be loaded on the card is loaded on the processor instead, and
the service's log says why; `utts load`, `utts memory` and the reader's *Speech engine* page
say what each model in memory really runs on.

This has been run on one machine: Windows 10, an RTX 3070 with 8 GB, CUDA 13.3. The four models
of the catalog are 6 to 22 times faster there than on the processor, and the first audio of a
paragraph comes in 0.07 to 0.5 s ([BENCHMARKS.md](BENCHMARKS.md#on-a-graphics-card-cuda)). The
service turns off one optimization of the engine, ggml's "CUDA graphs", because with it the
process crashed inside the driver now and then; `UTTS_CUDA_GRAPHS=1` in the service's
environment leaves it on.

### The reader (Windows)

```powershell
.\scripts\install-qt.ps1            # Qt 6.8.3 (275 MB) into build\tools\qt, once
.\scripts\build.ps1 -Desktop -Test
.\build\release\bin\utts-reader.exe
```

The reader speaks with the models of the service. When none is installed its window says so and
offers to download the default one; *Tools > Models* (Ctrl+M) shows every model of the catalog
with its license, its size and where it comes from, and downloads, stops, continues and deletes
them.

Select text in any application and press **Ctrl+Alt+R**. While a text is being read,
**Ctrl+Alt+P** pauses and resumes and **Ctrl+Alt+S** stops; those two are left to other programs
the rest of the time. The shortcuts, the voice, the speed and everything else are in *Settings*,
from the icon in the notification area or from the window. Its *Speech engine* page holds what
belongs to the service and not to the reader: the default model, the processor threads and how
long a model stays in memory.

- The selection is read through the system's accessibility interface, which changes nothing in
  the application. Only when an application exposes no text at all does the reader send it
  Ctrl+Insert and put the clipboard back, format by format; that fallback can be turned off, and
  it is never used in a terminal. Password fields are never read.
- The texts that were read are kept for 30 days in a history, in
  `%LOCALAPPDATA%\UniversalTTS\Reader\history.sqlite`, a plain SQLite file. *Settings* turns
  the history off, changes how long it keeps things and clears it.
- Closing the reader does not stop the service, and the reader starts it when it is not running.

A second `utts-reader` hands its command line to the one that is running:

| Option | What it does |
|---|---|
| `--minimized` | Start in the notification area without opening the window |
| `--show` | Open the window (also what starting it again does) |
| `--read-selection`, `--read-clipboard`, `--read-file <path>` | Read that |
| `--pause`, `--stop`, `--quit` | Pause or resume, stop, close the reader |
| `--data-dir <dir>` | Keep the settings and the history somewhere else; a copy per folder |

### System voices, SAPI 5 (Windows)

```powershell
.\scripts\build.ps1 -Sapi           # utts-sapi64.dll and utts-sapi32.dll, next to the service
cd build\release\bin
.\utts-sapi register                # asks for administrator rights once
.\utts-sapi list
.\utts-sapi unregister
```

`register` adds one system voice for each installed voice of the service (`--language es,en-GB`
or `--voice af_heart,ef_dora` to add only some). They are then available to programs that use
SAPI 5:

```powershell
Add-Type -AssemblyName System.Speech
$speaker = New-Object System.Speech.Synthesis.SpeechSynthesizer
$speaker.GetInstalledVoices() | ForEach-Object { $_.VoiceInfo.Name } | Where-Object { $_ -like 'UTTS*' }
$speaker.SelectVoice('<one of those names>')
$speaker.Speak('Hello from a local neural voice.')
```

- **Where the files are when you register matters.** The registration makes a system-wide COM
  class point at the DLLs where they sit. In a folder that ordinary users can write to, such as a
  build folder, anyone who can replace those files gets to run code in every program that loads
  the voice, including programs running as administrator. `utts-sapi` warns about it before it
  asks for administrator rights. Register from a folder only administrators can write to.
- The engine DLLs contain no model: they ask the service, which they start when it is not
  running. The first sentence after a while waits for the model to load.
- These voices are for SAPI 5 programs. The newer Windows speech system (OneCore), which is
  where Chrome and Edge take their voices from, only accepts voices signed by Microsoft. NVDA,
  Narrator, Balabolka and Office have not been tried yet.
- `utts-sapi register --dev` registers for the current user without administrator rights and
  outside the system's list: only for programs that open a voice by its token name, and for
  tests. The engine reports its failures to a debugger; with `UTTS_SAPI_DEBUG=1` it also writes
  them to the standard error of the program that is speaking.

### From other programs

```powershell
Invoke-WebRequest http://127.0.0.1:7701/v1/audio/speech -Method Post -ContentType 'application/json' `
  -Body '{"model":"kokoro","input":"Hello from a local model.","voice":"af_heart"}' -OutFile hello.mp3
```

```python
from openai import OpenAI
client = OpenAI(base_url="http://127.0.0.1:7701/v1", api_key="unused")
with client.audio.speech.with_streaming_response.create(
    model="kokoro", voice="af_heart", input="Hello!"
) as response:
    response.stream_to_file("hello.mp3")
```

There are complete examples in curl, Python, JavaScript, PowerShell and C++ in
[docs/api/examples/](docs/api/examples/), and for the native SDK in [sdk/examples/](sdk/examples/).

## Try it on Linux

Tested on Ubuntu 24.04 under WSL2 with g++ 13.3 and CMake 3.31, without installing any other
package. Requirements: a compiler with C++20, CMake 3.21 or later, and make or Ninja. Downloading
a model uses the system's libcurl (`libcurl.so.4`), which nearly every distribution installs.

```sh
git clone https://github.com/0xShug0/audio.cpp ../audio.cpp
sh scripts/build-audiocpp.sh --source ../audio.cpp
sh scripts/build.sh
cd build/release/bin
./utts pull
./utts speak "Hola desde Linux." -l es --no-play -o prueba.mp3
```

Playback through speakers has not been tested on Linux; `--no-play -o` writes an MP3 or a WAV
file. `sh scripts/build.sh --test` runs the tests as well.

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
locally). On Windows it also builds the reader and the SAPI 5 engine, runs their tests, registers
the voices in the system's list of the runner and speaks through them (`scripts/smoke-sapi.ps1`).

The tests of the reader open small windows, type a key combination no keyboard has
(Ctrl+Alt+F22) and borrow the clipboard for an instant, putting it back. They play into a silent
audio device: setting `UTTS_AUDIO_BACKEND=null` does the same for `utts` and `utts-reader`.
[scripts/check-selection.ps1](scripts/check-selection.ps1) checks the capture of the selection
against Notepad, the console and Edge; it opens those applications, so it is run by hand.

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
| `backend` | `cpu` | `cpu`, `cuda`, `vulkan`, `metal` or `best`. `cpu` and `cuda` have been run; `cuda` needs an engine library built for it, see [below](#on-an-nvidia-graphics-card) |
| `threads` | `0` | Inference threads; 0 = physical cores, 8 at most |
| `idle_unload_seconds` | `300` | Unload the model after this long without use; 0 = never |
| `max_loaded_models` | `1` | Models loaded at the same time; the least used one goes out first |
| `min_free_memory_mb` | `256` | Memory that must remain free after loading a model |
| `rest_enabled`, `rest_port` | `true`, `7701` | REST API |
| `rest_allowed_origins` | `[]` | Web origins that may call the API. Empty: none |
| `rest_require_token` | `false` | Require the token for synthesis as well |
| `rest_allow_remote` | `false` | Allow listening outside `127.0.0.1` (always with the token) |

`utts-service --profile low-power` and `--profile performance` apply two presets.

The default model, `backend`, `device`, `threads` and the three memory limits can also be changed
while the service runs, and the change is written into `config.json` next to what was there:

```sh
utts config                                  # what they are now, and where they are kept
utts config default_model supertonic-3       # the model that speaks when none is named
utts config threads 4 idle_unload_seconds=600
```

The reader has the same under *Settings*, on the *Speech engine* page, and the REST API as
`/api/config`. Everything else, the keys of the REST API among them, is read when the service
starts.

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

The code of this project is under the **Apache License 2.0** ([LICENSE](LICENSE); the reasons
are in [LICENSES.md](LICENSES.md)). The binaries
that include eSpeak-ng, which is required for Kokoro's phonemization, are distributed under
**GPL-3.0-or-later**. MP3 is written with the LAME encoder (LGPL). Each model has its own
license, which is shown before the model is downloaded. The license texts are staged next to the
programs, in `licenses/`.
