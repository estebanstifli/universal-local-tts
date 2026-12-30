<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/banner-dark.png">
  <img src="docs/images/banner-light.png" width="800" alt="Select text in any program, press Ctrl+Alt+R and listen. Works offline, private, more than 30 languages, free and open source.">
</picture>

# Universal Local TTS

**Natural, offline text-to-speech for every program on your computer.**

Select text anywhere, press a shortcut and listen. Private, free and open source.

[![Latest release](https://img.shields.io/github/v/release/estebanstifli/universal-local-tts?color=1f6feb&label=release)](https://github.com/estebanstifli/universal-local-tts/releases/latest)
[![CI](https://github.com/estebanstifli/universal-local-tts/actions/workflows/ci.yml/badge.svg)](https://github.com/estebanstifli/universal-local-tts/actions/workflows/ci.yml)
[![Downloads](https://img.shields.io/github/downloads/estebanstifli/universal-local-tts/total?color=8957e5)](https://github.com/estebanstifli/universal-local-tts/releases)
[![License: Apache 2.0](https://img.shields.io/badge/license-Apache--2.0-2ea44f)](#license)
<br>
[![Windows: installer](https://img.shields.io/badge/Windows-installer-0078D4)](#install-on-windows)
[![Linux: from source](https://img.shields.io/badge/Linux-from%20source-E95420)](docs/linux.md)
[![macOS: from source](https://img.shields.io/badge/macOS-from%20source-555555)](docs/macos.md)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)](docs/building-windows.md)
[![API: OpenAI-compatible](https://img.shields.io/badge/API-OpenAI--compatible-412991)](docs/api/README.md)

**[Download for Windows](https://github.com/estebanstifli/universal-local-tts/releases/latest)** ·
[Features](#features) ·
[Install](#install-on-windows) ·
[Usage](#usage) ·
[Voices](#voices-and-models) ·
[API](#use-it-from-your-own-programs) ·
[Platforms](#platform-status) ·
[Documentation](#documentation) ·
[License](#license)

</div>

---

Universal Local TTS runs neural text-to-speech (TTS) models such as Kokoro on your own computer
and shares them with all your programs: a read-aloud app for selected text, a command line, an
OpenAI-compatible local speech API, a C/C++ SDK and Windows SAPI 5 system voices. It is built on
[audio.cpp](https://github.com/0xShug0/audio.cpp).

There are no accounts and no telemetry, and your text is not sent anywhere. Once a voice model is
installed, it works offline.

## Features

- **Reads any selected text.** Press **Ctrl+Alt+R** in any application. A small floating player
  follows the reading sentence by sentence.
- **Saves audio.** Turn text, the clipboard or a text file into MP3 or WAV.
- **Reads with your own voice.** From version 0.1.2, record ten seconds of your voice in the
  reader, or add a recording, and the models that copy a voice read with it.
  [With permission, and saying that it is artificial](#artificial-speech-and-copied-voices).
- **Many voices and languages.** Four models that this project has tried, including one that
  speaks 31 languages. From version 0.1.2 the list also has every other model its engine can
  speak with, more than two hundred, as their makers describe them: each is tried on your
  computer after its download, and some speak with the voice of a recording.
- **No graphics card needed.** The four models are small enough for a CPU. From version 0.1.2 a
  graphics card of any maker can be used through Vulkan, as an option; it has been tried on one
  NVIDIA card. NVIDIA CUDA is available when you
  [build from source](docs/building-windows.md#on-an-nvidia-graphics-card-with-cuda).
- **Starts speaking early.** Audio is streamed: the first sound comes in 1.2 to 1.5 s on a
  Ryzen 9 3900XT, while the rest is still being synthesized.
- **Light when idle.** One background service shares the model among all programs, and unloads it
  after a while without use.
- **Works with your tools.** OpenAI-compatible REST API, command line, native SDK and
  [Windows system voices](docs/system-voices.md).
- **Checked downloads.** Models come from Hugging Face, can be paused and continued, and are
  verified with SHA-256. Keep them [in any folder or drive](docs/configuration.md#where-the-models-are-kept).

## Install on Windows

1. **Download** `UniversalLocalTTS-<version>-windows-x64-setup.exe` (36 MB; 48 MB from version
   0.1.2) from the [latest release](https://github.com/estebanstifli/universal-local-tts/releases/latest).
2. **Run it.** It does not need administrator rights.
3. **Press *Next*** through its pages. The Kokoro voices are already ticked: 190 MB, 49 voices in
   7 languages.
4. **Leave *Start the reader* ticked** on the last page.

Now select some text in any application and press **Ctrl+Alt+R**.

**Requirements:** 64-bit Windows 10 (version 1809 or later), a processor with AVX2 (Intel Core
since 2013, any AMD Ryzen) and 75 MB for the program (160 MB from version 0.1.2), besides the
models. It has not been tried on Windows 11 yet.

<details>
<summary><b>Windows shows "Windows protected your PC"</b></summary>

<br>

The installer and its programs are signed, but SmartScreen may still warn about a program that few
people have downloaded. *More info* shows who signed it, and *Run anyway* starts it. Each release
also gives the SHA-256 of its installer.

</details>

<details>
<summary><b>Updating and uninstalling</b></summary>

<br>

To update, run a newer installer: your voices and settings stay. To remove it, use Windows' list of
installed programs. It asks whether to delete the voices and the settings too, and keeps them
unless you say so.

</details>

Unattended installation, installing for all users and every option are in
[The Windows installer](docs/windows-installer.md).

## Usage

### The reader

| Shortcut | Action |
|---|---|
| **Ctrl+Alt+R** | Read the selected text |
| **Ctrl+Alt+P** | Pause or resume |
| **Ctrl+Alt+S** | Stop |

The reader lives in the notification area, next to the clock. From its window you can:

- read the clipboard or a text file, and save it as MP3 or WAV;
- choose a voice with the *Voice* button: search by name, language or model, and listen before
  choosing;
- download more voices in *Tools > Models* (Ctrl+M);
- change the speed, the shortcuts and the rest in *Settings*.

More in [The reader](docs/reader.md), including how it reads the selection and what it keeps in
its history.

### The command line

In the folder of the program:

```powershell
.\utts speak "Hello from my own computer."
.\utts speak "Saved to a file." --no-play -o hello.mp3
.\utts speak "Hola, esto es una prueba." -l es
.\utts voices                  # the installed voices
.\utts models                  # the models you can download
.\utts pull supertonic-3       # download another one
```

## Voices and models

| Model | Download | Voices and languages | License | Speed¹ |
|---|---:|---|---|---:|
| **Kokoro 82M** (default)<br>`kokoro-82m` | 190 MB | 49 voices: English (US and UK), Spanish, French, Italian, Brazilian Portuguese, Hindi, Mandarin Chinese | Apache-2.0 | 2× |
| **Supertonic 3**<br>`supertonic-3` | 193 MB | 10 voices that each speak 31 languages, at 44.1 kHz | BigScience OpenRAIL-M: free to use, also commercially, with use restrictions | 5× |
| **KittenTTS Mini 0.8**<br>`kitten-mini` | 302 MB | 8 voices, English | Apache-2.0 | 3.7× |
| **Phonon 31m**<br>`phonon-31m-en` | 86 MB | 1 voice, English | Apache-2.0 | 4.2× |

¹ Times faster than real time on a Ryzen 9 3900XT, CPU only, 8 threads. This is speed, not sound
quality. See the [benchmarks](BENCHMARKS.md).

## Use it from your own programs

The service answers OpenAI's `POST /v1/audio/speech` on `http://127.0.0.1:7701`, so existing OpenAI
clients only need another base URL:

```python
from openai import OpenAI

client = OpenAI(base_url="http://127.0.0.1:7701/v1", api_key="unused")
with client.audio.speech.with_streaming_response.create(
    model="kokoro", voice="af_heart", input="Hello from a local model."
) as response:
    response.stream_to_file("hello.mp3")
```

Or in PowerShell:

```powershell
Invoke-WebRequest http://127.0.0.1:7701/v1/audio/speech -Method Post -ContentType 'application/json' `
  -Body '{"model":"kokoro","input":"Hello from a local model.","voice":"af_heart"}' -OutFile hello.mp3
```

The API listens only on your own computer by default, and rejects requests forged from web pages.

| Interface | For | Start here |
|---|---|---|
| **REST API** | OpenAI clients, scripts, any language | [Reference](docs/api/README.md) · [examples](docs/api/examples/) in curl, Python, JavaScript, PowerShell and C++ |
| **C/C++ SDK** | Native applications | [SDK](sdk/) · [examples](sdk/examples/) |
| **SAPI 5** | Windows programs that use system voices | [System voices](docs/system-voices.md) |
| **Speech Dispatcher** | Linux programs, such as `spd-say` | [Linux](docs/linux.md) |
| **System voices** | macOS programs, such as `say` | [macOS](docs/macos.md) |

## Platform status

The project is young (0.1.x), and only Windows has published downloads.

| | Windows | Linux | macOS |
|---|---|---|---|
| **How to get it** | [Signed installer](https://github.com/estebanstifli/universal-local-tts/releases/latest) | [Build from source](docs/linux.md) (Debian package) | [Build from source](docs/macos.md) (disk image) |
| **Service, command line, API, reader** | ✅ | 🧪 | 🧪 |
| **System voices** | ✅ SAPI 5 | 🧪 Speech Dispatcher | 🧪 System voice list |
| **Tested on** | Windows 10, by its author and by scripts | Ubuntu 24.04, in a container only | macOS 15 on Apple silicon, on a CI runner only |

✅ Available · 🧪 Experimental: passes automated tests, but nobody has used it on a real desktop yet

Work with screen readers such as NVDA, Narrator, Orca or VoiceOver has not been verified by a user
on any platform. The macOS application has been signed with a Developer ID and
notarized by Apple in a run of CI, and that disk image is in each release since 0.1.1 as an
experimental download: nobody has used it on a Mac yet.
[COMPATIBILITY.md](COMPATIBILITY.md) says exactly what has been tested, and
[PROGRESS.md](PROGRESS.md) what is left.

**Tried it on Windows 11, a Linux desktop or a Mac?**
[Tell us how it went](https://github.com/estebanstifli/universal-local-tts/issues).

## Documentation

**Using it**

- [The reader](docs/reader.md): options, history and how the selection is read
- [The Windows installer](docs/windows-installer.md): every option, unattended installation
- [System voices on Windows](docs/system-voices.md): registering the SAPI 5 voices safely
- [Configuration](docs/configuration.md): settings, folders of the models, several copies

**Building it**

- [Windows](docs/building-windows.md), with Vulkan and CUDA, the installer and signing a release
- [Linux](docs/linux.md) and [macOS](docs/macos.md), with their packages and tests
- [Continuous integration](docs/continuous-integration.md): what is tested on every change

**Understanding it**

- [ARCHITECTURE.md](ARCHITECTURE.md): components, processes, security and decisions
- [BENCHMARKS.md](BENCHMARKS.md): latency, speed and memory, measured
- [COMPATIBILITY.md](COMPATIBILITY.md): what has been tested on each system and application
- [PLAN.md](PLAN.md) and [PROGRESS.md](PROGRESS.md): the phases, and where they are
- [Research](docs/research/) and [proposals for audio.cpp](docs/proposals/audio-cpp-upstream.md)

## Contributing

Bug reports, questions and test results are welcome in the
[issues](https://github.com/estebanstifli/universal-local-tts/issues). To change the code, start
with [ARCHITECTURE.md](ARCHITECTURE.md) and the building guide for your system;
`.\scripts\build.ps1 -Test` builds the project and runs its tests on Windows.

## Artificial speech and copied voices

Everything these programs say is **artificial speech**, generated on your computer by
text-to-speech models that other people made; the project trains no model of its own.

- **Copy a voice only with permission.** From version 0.1.2 some models can read with the voice
  of a recording. Record or add only your own voice, or the voice of somebody who has told you
  that you may copy it. The reader asks you to confirm it each time.
- **Say that it is artificial.** When you share speech made here, and above all speech in which a
  real person seems to talk, say that it was generated by AI. In the European Union the AI Act
  requires it of whoever uses such a system for more than a personal purpose.
- **Saved files are marked.** From version 0.1.2 the MP3 and WAV files the programs save say, in
  metadata that other programs read, that the speech was generated by AI. It is not a watermark
  in the sound, and audio delivered through the API is not marked.

[What the European AI Act asks and what the programs do about it](LICENSES.md#artificial-speech-copied-voices-and-the-european-ai-act)
is in LICENSES.md. It is not legal advice.

## License

The code of this project is under the [Apache License 2.0](LICENSE). Binaries that include
eSpeak NG, which Kokoro needs, are distributed under **GPL-3.0-or-later**; that includes the
Windows installer. Each voice model has its own license, shown before it is downloaded.

[LICENSES.md](LICENSES.md) covers every component, among them LAME, Qt and Microsoft's Visual C++
runtime, which is not free software.
