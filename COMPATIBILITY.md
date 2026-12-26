# Compatibility

What has been tested, where and how. A cell says "tested" only if someone ran it and looked at
the result; "builds" means that it builds and nothing more. Whatever does not appear here has not
been tested.

Legend: ✅ tested · 🟡 partial, with the stated caveat · ⬜ not tested · ❌ does not work or does not exist

## Operating systems

| System | Builds | Unit and API tests | Real audio (Kokoro) | End-to-end service | Playback through speakers |
|---|---|---|---|---|---|
| Windows 10 22H2 x64 (MSVC 14.44) | ✅ | ✅ 74 + 81 | ✅ 11 test cases | ✅ CLI, REST, SDK | 🟡 audio was sent to the WASAPI device; nobody has listened to it yet |
| Windows 11 | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| Windows x86 (32-bit) | ⬜ | ⬜ | — | — | — |
| Windows ARM64 | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| Ubuntu 24.04 x64 **in WSL2** (g++ 13.3) | ✅ | ✅ 74 + 81 | ✅ 11 test cases | ✅ CLI, REST, SDK | ⬜ |
| Linux on real hardware, with a desktop | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| Windows Server 2022 x64 **in CI** (MSVC 19.44) | ✅ | ✅ | ✅ 11 test cases | ✅ CLI and REST | — |
| Ubuntu 24.04 x64 **in CI** (GCC 13.3) | ✅ | ✅ | ✅ 11 test cases | ✅ CLI and REST | — |
| macOS 15 arm64 **in CI** (AppleClang 17) | ✅ | ✅ | ✅ 11 test cases | ✅ CLI and REST | ⬜ |
| macOS on a real Mac | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| macOS x86_64 | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |

Notes:

- There is a single test machine: Ryzen 9 3900XT, 32 GB, Windows 10 Home. Linux was tested in
  WSL2 on that same machine, which validates the compiler, the standard library, Unix sockets
  and the engine, but **not** a Linux desktop, PipeWire or PulseAudio.
- "In CI" means the GitHub Actions runners, which on every change build the engine, download
  Kokoro, pass the three suites and run the end-to-end test (`scripts/smoke.ps1` and
  `scripts/smoke.sh`).
- **macOS has only been run on that runner.** Nobody has used the service on a real Mac or heard
  audio on one. The first run revealed that on macOS the private memory of the process was not
  being measured; it is fixed and verified in the following runs.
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
| CUDA | ⬜ the machine has an RTX 3070 and the toolkit, but the engine has not been built with CUDA |
| Vulkan | ⬜ |
| Metal | ⬜ |
| HIP/ROCm | ⬜ |

For Kokoro the catalog lists the backends that audio.cpp declares; **only CPU is verified**.
If a backend that the engine does not have is requested, the service falls back to CPU and logs
it.

## Models

| Model | Status |
|---|---|
| Kokoro-82M q8_0 | ✅ voices of the eight languages synthesized and measured (duration and level) on every run of the integration tests |
| Kokoro, Japanese voices | ❌ excluded: they need MeCab and UniDic, which the package does not include |
| Pocket TTS, Supertonic, KittenTTS, Piper | ⬜ the engine is built with those families, but they are not in the catalog and have not been tested |
| Phonon, Qwen3-TTS, OmniVoice, Drama 3 | ⬜ |

Languages verified with Kokoro: English (US and UK), Spanish, French, Italian, Brazilian
Portuguese, Hindi and Mandarin Chinese. "Verified" means that it produces non-silent audio of
plausible duration; **nobody has evaluated the quality or the pronunciation by ear**.

## API clients

| Client | Status |
|---|---|
| `curl` (Windows and Linux) | ✅ WAV, streaming PCM, calls with token |
| Python `openai` library 2.41 | ✅ `models.list()`, `audio.speech.create()` with `tts-1`/`alloy`, streaming response to a file |
| Python 3.13, standard library | ✅ |
| Node.js 22 (`fetch`) | ✅ |
| Windows PowerShell 5.1 | ✅ including a request with ñ characters and accents, sent as UTF-8 |
| PowerShell 7 | ⬜ |
| C++ with cpp-httplib | ✅ |
| The project's own SDK in C and C++ | ✅ on Windows and on Linux/WSL2; on macOS only its tests in CI |
| A web browser | 🟡 the `Origin`, `Sec-Fetch-Site` and preflight rules are tested with hand-built requests, not with a real browser |

Known difference from OpenAI: `mp3`, `opus`, `aac` and `flac` are answered in WAV (with the
`X-UTTS-Format-Fallback` header), and without `response_format` the response is WAV, not MP3. A
client that expects MP3 without looking at the content type will not work.

## Native system voices

None of this exists yet. What follows is what the research allows us to expect, not a result.

### Windows

| Target | Status | What is known |
|---|---|---|
| SAPI 5 (`System.Speech`, `SAPI.SpVoice`) | ❌ phase 3 | Documented route: COM DLL with `ISpTTSEngine`, voices in `HKLM\…\Speech\Voices\Tokens`, in the 64-bit and 32-bit views |
| Balabolka | ❌ phase 3 | Uses SAPI 5; it will be tested with the adapter |
| NVDA | ❌ phase 3 | Uses SAPI 5 and depends on bookmarks (`SPEI_TTS_BOOKMARK`), which will have to be implemented |
| Narrator | ❌ | Microsoft's documentation says it supports SAPI 5 synthesizers; user reports contradict each other. It will have to be tested |
| Office ("Read Aloud", "Speak") | ❌ | No official statement on which API each feature uses |
| OneCore and `Windows.Media.SpeechSynthesis` | ❌ **will not be done** | Microsoft only supports voices signed by Microsoft. Duplicating the tokens under `Speech_OneCore` is an undocumented registry modification and is ruled out |
| Edge and Chrome (Web Speech) | ❌ | They read the OneCore category; same case |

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

The Qt application and the selected-text reader (phase 2) do not exist. No third-party
application has been tested with this project.
