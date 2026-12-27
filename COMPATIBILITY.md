# Compatibility

What has been tested, where and how. A cell says "tested" only if someone ran it and looked at
the result; "builds" means that it builds and nothing more. Whatever does not appear here has not
been tested.

Legend: ✅ tested · 🟡 partial, with the stated caveat · ⬜ not tested · ❌ does not work or does not exist

## Operating systems

| System | Builds | Unit and API tests | Real audio (the four models) | End-to-end service | Playback through speakers |
|---|---|---|---|---|---|
| Windows 10 22H2 x64 (MSVC 14.44) | ✅ | ✅ | ✅ | ✅ CLI, REST, SDK | ✅ heard by the author of the project on 27 December 2026, who found that it sounds very good; which models and voices was not written down |
| Windows 11 | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| Windows x86 (32-bit) | ⬜ | ⬜ | — | — | — |
| Windows ARM64 | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| Ubuntu 24.04 x64 **in WSL2** (g++ 13.3) | ✅ | ✅ | ✅ | ✅ CLI, REST, SDK | ⬜ |
| Linux on real hardware, with a desktop | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| Windows Server 2022 x64 **in CI** (MSVC 19.44) | ✅ | ✅ | ✅ | ✅ CLI and REST | — |
| Ubuntu 24.04 x64 **in CI** (GCC 13.3) | ✅ | ✅ | ✅ | ✅ CLI and REST | — |
| macOS 15 arm64 **in CI** (AppleClang 17) | ✅ | ✅ | ✅ | ✅ CLI and REST | ⬜ |
| macOS on a real Mac | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| macOS x86_64 | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |

Notes:

- There is a single test machine: Ryzen 9 3900XT, 32 GB, Windows 10 Home. Linux was tested in
  WSL2 on that same machine, which validates the compiler, the standard library, Unix sockets
  and the engine, but **not** a Linux desktop, PipeWire or PulseAudio.
- "In CI" means the GitHub Actions runners, which on every change build the engine, download
  the four models, pass the three suites and run the end-to-end test (`scripts/smoke.ps1` and
  `scripts/smoke.sh`). How many tests there are in each suite is in
  [PROGRESS.md](PROGRESS.md).
- **macOS has only been run on that runner.** Nobody has used the service on a real Mac or heard
  audio on one. The first run revealed that on macOS the private memory of the process was not
  being measured; it is fixed and verified in the following runs.
- On Windows the CI job also builds the desktop application with Qt 6.8.3 and the SAPI 5 engine
  for 64 and for 32 bits, runs their tests, and registers the voices in the system's list to
  speak through them from PowerShell (the runner is a throwaway machine on which the job is
  already administrator).
- "End-to-end service" means: starting `utts-service`, synthesizing with `utts` and over REST,
  checking that a foreign `Origin` and a management call without a token are rejected, checking
  that a second instance refuses to start, unloading the model and stopping the service. On the
  two local machines it was also done with the SDK example.

## Inference backends

| Backend | Status |
|---|---|
| CPU (x86-64) | ✅ on Windows and on Linux/WSL2, with the engine library built for the local CPU |
| CPU (x86-64), portable `avx2` build | ✅ in CI, on Windows and on Linux: the real-audio tests pass. Speed from a single run only, in [BENCHMARKS.md](BENCHMARKS.md) |
| CPU (arm64), `baseline` build | ✅ in CI, on macOS, without Metal or OpenMP |
| CPU (x86-64), `baseline` build | ⬜ |
| CUDA | 🟡 on Windows 10 with an RTX 3070 (8 GB), driver 610.74 and CUDA 13.3: the four models of the catalog, the integration tests, the real service and the benchmark ([BENCHMARKS.md](BENCHMARKS.md#on-a-graphics-card-cuda)). With ggml's CUDA graphs, which the service turns off, the process crashed inside the driver. Not in CI, which has no graphics card; not on Linux; one card only |
| Vulkan | ⬜ |
| Metal | ⬜ |
| HIP/ROCm | ⬜ |

The catalog lists `cuda` for the four models because each one was run on it. For Kokoro it also
lists `vulkan` and `metal`, which audio.cpp declares and nobody has run here. If a backend is
requested that the engine library does not have, or that the catalog does not list for the
model, or on which the model cannot be loaded, the service loads the model on the CPU and logs
it.

## Models

| Model | Status |
|---|---|
| Kokoro-82M q8_0 | ✅ voices of the eight languages synthesized and measured (duration and level) on every run of the integration tests |
| Kokoro, Japanese voices | ❌ excluded: they need MeCab and UniDic, which the package does not include |
| Supertonic 3 q8_0 | ✅ on Windows 10 and Ubuntu 24.04 (WSL2): one sentence in each of its 31 languages, its ten voices, the speed setting and a long paragraph full of numbers and symbols, on every run of the integration tests. 44.1 kHz |
| KittenTTS Mini 0.8 | ✅ on Windows 10 and Ubuntu 24.04 (WSL2): its eight voices, the speed setting and the long paragraph |
| Phonon 31m English q8_0 | ✅ on Windows 10 and Ubuntu 24.04 (WSL2): its voice, the speed setting and the long paragraph |
| The three above as Windows voices | 🟡 Supertonic (Spanish, 64-bit and 32-bit) and Phonon spoke through SAPI into a file, registered for one user. Not in the automated tests |
| Piper `en_US-lessac-medium` | ❌ left out: its training data is licensed for research only ([LICENSES.md](LICENSES.md)) |
| Pocket TTS, KittenTTS 2 Mini | ⬜ the engine is built with those families, but they are not in the catalog and have not been tested |
| Phonon 40m, Qwen3-TTS, OmniVoice, Drama 3 | ⬜ |

"Verified" means here what it means for Kokoro: non-silent audio of plausible duration, without
clipping. **Nobody has listened to any of these models**, and nobody who speaks them has judged
the 31 languages of Supertonic.

Languages verified with Kokoro: English (US and UK), Spanish, French, Italian, Brazilian
Portuguese, Hindi and Mandarin Chinese. "Verified" means that it produces non-silent audio of
plausible duration; **nobody has evaluated the quality or the pronunciation by ear**.

## API clients

| Client | Status |
|---|---|
| `curl` (Windows and Linux) | ✅ MP3, WAV, streaming PCM, calls with token |
| Python `openai` library 2.41 | ✅ `models.list()`, `audio.speech.create()` with `tts-1`/`alloy`, streaming response to a file: MP3 by default, WAV when asked for |
| Python 3.13, standard library | ✅ |
| Node.js 22 (`fetch`) | ✅ |
| Windows PowerShell 5.1 | ✅ including a request with ñ characters and accents, sent as UTF-8 |
| PowerShell 7 | ⬜ |
| C++ with cpp-httplib | ✅ |
| The project's own SDK in C and C++ | ✅ on Windows and on Linux/WSL2; on macOS only its tests in CI |
| A web browser | 🟡 the `Origin`, `Sec-Fetch-Site` and preflight rules are tested with hand-built requests, not with a real browser |

As with OpenAI, the response is MP3 unless `response_format` says otherwise; `wav` and `pcm` are
also real. Known difference: `opus`, `aac` and `flac` are answered in WAV (with the
`X-UTTS-Format-Fallback` header), so a client that asks for one of those without looking at the
content type will not work.

## Native system voices

### Windows

The SAPI 5 engine exists and is tested through SAPI itself. **No screen reader and no
third-party application has been tried with it.**

| Target | Status | What was done, or what is known |
|---|---|---|
| SAPI 5 from a 64-bit application (`SAPI.SpVoice`) | ✅ Windows 10 and CI | The `sapi` test suite (21 test cases) drives the engine through `ISpVoice`: speech, rate, volume, silences, bookmarks, sentence and word events, format conversion, stopping. PowerShell speaks to a WAV file |
| SAPI 5 from a 32-bit application | ✅ Windows 10 and CI | The same suite built for x86, and 32-bit PowerShell |
| `System.Speech` (.NET), 64 and 32 bits | ✅ **CI only** | With the voices in the system's list: `GetInstalledVoices()` finds the 49 of them, `SelectVoice` and `Speak` produce 5 s of non-silent audio. Not run on the development machine, where the voices are not in the system's list |
| Voices in the system's list (`HKLM`) | ✅ **CI only** | `utts-sapi register` as administrator, then `unregister`, leaving nothing behind. On the development machine only the per-user registration (`--dev`) was used |
| Balabolka | ⬜ | Uses SAPI 5. Not installed, not tried |
| NVDA | ⬜ | Uses SAPI 5 and relies on bookmarks (`SPEI_TTS_BOOKMARK`), which the engine sends. Not tried |
| Narrator | ⬜ | Microsoft's documentation says it supports SAPI 5 synthesizers; user reports contradict each other. Not tried |
| Office ("Read Aloud", "Speak") | ⬜ | No official statement on which API each feature uses. Not tried |
| The Windows speech control panel, other SAPI programs | ⬜ | |
| OneCore and `Windows.Media.SpeechSynthesis` | ❌ **will not be done** | Microsoft only supports voices signed by Microsoft. Duplicating the tokens under `Speech_OneCore` is an undocumented registry modification and is ruled out |
| Edge and Chrome (Web Speech) | ❌ | They read the OneCore category; same case |

What the tests found out about SAPI, which no documentation says:

- SAPI does not list voices whose tokens are under `HKEY_CURRENT_USER`. A voice that every
  application can find has to be in `HKEY_LOCAL_MACHINE`, which takes administrator rights.
- A token anywhere in the registry can be opened by its full name, and its COM class can be
  registered for the user alone. That is what `utts-sapi register --dev` does, and it is enough
  for a program that names the voice itself, not for one that lets the user choose from a list.
- **In a process that runs as administrator the per-user registration does not work at all**:
  `ISpVoice::Speak` answers "access denied" (0x80070005) without calling the engine. The tests
  therefore try the per-user placement first and the machine-wide one when the process is
  elevated, and say which one they used.

### Linux

| Target | Status | What is known |
|---|---|---|
| Speech Dispatcher (`spd-say`, Orca) | ❌ phase 5 | The project's own module as a separate process that talks to the service; requires speechd 0.11 or later for audio through the server |
| Selection reader on X11 | ❌ phase 5 | Primary selection and global shortcut |
| Selection reader on Wayland | ❌ phase 5 | There is no universal solution: the shortcuts portal exists in GNOME 48+, Plasma and Hyprland, not in wlroots; reading the selection in the background is not possible in GNOME. Planned alternative: a compositor shortcut that runs `utts` |
| PipeWire, PulseAudio, ALSA | ⬜ | miniaudio covers them (PipeWire through `pipewire-pulse`); not tested |

### macOS

| Target | Status | What is known |
|---|---|---|
| `AVSpeechSynthesisProviderAudioUnit` (VoiceOver, Spoken Content) | ❌ phase 6 | Sandboxed extension. Apple documents IPC between a sandboxed extension and a process outside the sandbox through app groups; **no project has been found that transmits audio this way**, and it can only be validated on a Mac with a real Team ID |
| Distribution | ❌ | Requires Developer ID and notarization |

The sources for each claim are in [docs/research/](docs/research/).

## Desktop applications

### The reader (`utts-reader`)

| System | Status |
|---|---|
| Windows 10 22H2 x64, Qt 6.8.3 | ✅ the `desktop` suite (75 test cases), and the real program run by hand: started in the notification area, commands from a second copy, quit |
| Windows Server 2022 **in CI**, Qt 6.8.3 | ✅ the `desktop` suite, with the real service. In the run that was looked at, the tests that need a window in front did get it: Notepad's selection through UI Automation, the copy keystroke, and the shortcut that reads the selection. When Windows refuses the foreground they say "not checked" instead |
| Windows 11 | ⬜ |
| Linux, macOS | ❌ not implemented: the shortcuts and the capture of the selection only have Windows code |
| With a screen reader (NVDA, Narrator) | ⬜ the controls have accessible names and Tab reaches them (automated); nobody has used the windows with a screen reader |
| Playback through speakers | ⬜ every run so far used the silent device |

### Reading the selection of other applications

Measured on Windows 10 22H2 with [scripts/check-selection.ps1](scripts/check-selection.ps1),
which opens the application, selects a sentence without the mouse and asks the reader's capture
code what it sees, first with accessibility alone and then with the copy keystroke alone.

| Application | Accessibility (UI Automation) | Copy keystroke (Ctrl+Insert) |
|---|---|---|
| Notepad (the classic one) | ✅ | ✅ and the clipboard is put back |
| Console window (`cmd.exe`, conhost) | ✅ | ✅ never sent: terminals are recognized |
| Microsoft Edge 159, a local page | ✅ from the first try, after asking again | ✅ and the clipboard is put back |
| Microsoft Word | ⬜ not installed on the test machine | ⬜ |
| Windows Terminal | ⬜ recognized as a terminal by name; not tried | ⬜ |
| Chrome, Firefox, VS Code and other Electron applications | ⬜ | ⬜ |
| PDF readers, LibreOffice, Java applications | ⬜ | ⬜ |
| Programs running as administrator | ⬜ Windows does not let an ordinary program read them or type into them | ⬜ |
| Password fields | ✅ never read: tested with a Windows password box, with its content selected | — |

In normal use both ways are combined: accessibility first, and the keystroke only for an
application that exposes no text at all. An application that exposes its text and reports no
selection is not sent the keystroke.

No other third-party desktop application has been tested with this project.
