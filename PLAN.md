# Plan

Phases, tasks, dependencies and acceptance criteria. Actual progress is recorded in
[PROGRESS.md](PROGRESS.md). A task is marked as done only when its acceptance criterion has been
verified by running it, not when the code compiles.

## Dependencies between phases

```mermaid
flowchart LR
    F0[0 Research] --> F1[1 Engine: service, CLI, REST]
    F1 --> F2[2 Universal reader Windows]
    F1 --> F3[3 SAPI 5]
    F1 --> F4[4 Advanced management]
    F1 --> F5[5 Linux]
    F1 --> F6[6 macOS]
    F2 & F3 & F4 --> F7[7 Distribution]
    F5 & F6 --> F7
```

Phases 2 to 6 depend only on phase 1 and can progress in parallel. Windows goes first.

## Phase 0 — Research

| Task | Acceptance criterion |
|---|---|
| Analyze audio.cpp in its current version | C API, server, model manager and licenses described with references to files. Nothing made up. |
| Analyze Parrot, VoiceGarden-SAPI, Speech Dispatcher and Apple's API | One document per reference in `docs/research/` with what is reused, what is adapted and what is new. |
| Look for other SAPI, speechd and AVSpeech providers with neural engines | List with URL, license and architecture. |
| Decide the project's license | Reasoned proposal in `LICENSES.md`. |
| Planning documents | `PLAN`, `ARCHITECTURE`, `COMPATIBILITY`, `LICENSES`, `BENCHMARKS`, `PROGRESS`, `README`. |

## Phase 1 — Engine MVP

Depends on: phase 0.

| Task | Acceptance criterion |
|---|---|
| Build audio.cpp as a C library | `scripts/build-audiocpp` produces `audiocpp.dll` with Kokoro and eSpeak-ng. |
| `core`: engine, text, audio | Unit tests for segmentation, normalization, PCM and WAV pass. |
| `core`: scheduler and model manager | Tests for priority, cancellation, bounded queue, LRU and inactivity pass with a test engine. |
| `utts-service` with single instance | A second start detects the first one and exits. |
| Local IPC | A client receives streaming audio and can cancel. Access limited to the user. |
| REST API | `POST /v1/audio/speech` returns WAV and PCM in streaming; Host, Origin and token checks tested. |
| C and C++ SDK | C example compiles as C and synthesizes. |
| `utts` CLI | `utts speak "..."` plays in streaming and `--out` writes a WAV. |
| Real audio | Integration test with Kokoro: non-silent audio, plausible duration, in English and Spanish. |
| Shared model | Two simultaneous clients use a single copy of the model (one load in the metrics). |
| Initial benchmarks | RTF, time to first audio, load and memory measured and recorded in `BENCHMARKS.md`. |

## Phase 2 — Universal reader on Windows

Depends on: phase 1 (SDK). Requires Qt 6.

| Task | Acceptance criterion |
|---|---|
| Qt application in the system tray | Starts minimized, system tray menu, closes without stopping the service. |
| Configurable global shortcut | `RegisterHotKey`; conflict detected and reported. |
| Capture of the selected text | UI Automation `TextPattern` and, for applications that do not expose their text, a synthetic copy keystroke with clipboard restoration (all formats). The keystroke is Ctrl+Insert and not Ctrl+C, which interrupts the running program in a terminal; terminals never get it. Tested in Notepad, Edge, Word and a terminal. |
| Floating player | Window that does not steal focus (`WS_EX_NOACTIVATE`); pause, resume, stop, speed, voice. |
| Reading the clipboard and text files | Works from the system tray menu. |
| Configurable history | SQLite; configurable retention; can be disabled. |
| WAV and MP3 export | Both. The MP3 encoder is LAME (LGPL), linked under the terms described in LICENSES.md; the file is read back with another decoder in the tests. |
| Autostart, light and dark theme | `HKCU\...\Run`; follows the system theme. |
| Accessibility of the interface itself | Keyboard navigable; accessible names checked with NVDA and Narrator. |

## Phase 3 — SAPI 5

Depends on: phase 1 (SDK).

| Task | Acceptance criterion |
|---|---|
| COM DLL with `ISpTTSEngine` and `ISpObjectWithToken` | Builds for x64 and x86. |
| Registering and unregistering voices | `utts-sapi register` and `unregister` create and remove the class and the tokens; one voice per installed catalog voice. Not `regsvr32`: the voices depend on which models are installed, which a DLL being registered cannot ask the service, and one elevation has to cover the 64-bit and the 32-bit registry views. |
| Streaming synthesis, speed, volume, cancellation | `SPVES_ABORT` stops the synthesis; `GetRateAdjust` and `GetVolume` honored. |
| Events | Sentence boundary always. Word boundary only if it is reliable; if not, documented. |
| Tests | PowerShell `System.Speech`, C++ test application, Balabolka. |
| Research | OneCore, `Windows.Media.SpeechSynthesis`, Narrator, NVDA and Office documented without promising what has not been tested. |

## Phase 4 — Advanced management

Depends on: phase 1.

| Task | Acceptance criterion |
|---|---|
| Full catalog | Lightweight families first; each entry with license, languages, voices, size, quantizations and verified backends. |
| Downloads | Resumable, verified with SHA-256, atomic installation, deletion. |
| Devices | Enumeration of GPUs and memory; backend and device selection. |
| Memory | Low-power CPU and high-performance GPU profiles; memory guard tested. |
| Speed in models without native support | Time stretching in the service. |
| Metrics | Endpoint and command with RTF, latencies, loads and memory. |
| Proposal for weights in RAM with upload to VRAM | Technical document and isolated test before touching audio.cpp. |

## Phase 5 — Linux

Depends on: phase 1. The core, the service and their tests are validated in WSL2 (Ubuntu 24.04)
and in CI. There is no local Linux desktop: everything that depends on one (Speech Dispatcher,
selection, shortcuts, audio) stays pending until it is run on real hardware.

| Task | Acceptance criterion |
|---|---|
| Core and service on Linux | Builds and passes the tests, including the real-audio ones, in WSL2 and on GitHub Actions. |
| Speech Dispatcher module | Builds in CI; `spd-say -o utts` tested on a real machine before declaring it compatible. |
| Universal reader | X11: primary selection and shortcut. Wayland: global shortcuts portal where it exists and the `utts speak-selection` command as a documented alternative. |
| Audio | PipeWire, PulseAudio and ALSA through miniaudio. |

## Phase 6 — macOS

Depends on: phase 1. There is no local Mac: same criterion as on Linux.

| Task | Acceptance criterion |
|---|---|
| Core and service on macOS | Builds and passes the tests on GitHub Actions (arm64). |
| Universal reader | Added to the plan when it was done: shortcut, selected text and floating player, with their tests passing on the desktop of the runner. |
| `AVSpeechSynthesisProviderAudioUnit` extension | Builds in CI. IPC with the service from the sandbox designed and documented. Went further: the voices are listed by the system and speak through `say` on the runner. |
| Application bundle and disk image | Added to the plan when it was done: built and tested on the runner. |
| Signing and notarization | Requirements documented; not declared compatible without testing on a Mac. |

Status on 28 December 2026: all of it done on the runner except signing and notarization, and
none of it on a Mac; see [PROGRESS.md](PROGRESS.md#phase-6--macos).

## Phase 7 — Distribution

Depends on: phases 2, 3 and 4 for Windows; 5 and 6 for the others.

| Task | Acceptance criterion |
|---|---|
| Windows installer | Installs service, CLI, application and SAPI voices; lets the user choose the model; clean uninstall. No heavy models inside. |
| Linux and macOS packages | AppImage or native packages; signed `.dmg`. |
| CI/CD | Build and tests on the three platforms; releases from tags. |
| Documentation | OpenAPI, examples in Python, JavaScript, C++, PowerShell and curl. |

## Acceptance criteria for the Windows MVP

| Criterion | Phase | How it is checked |
|---|---|---|
| C++ application built and working | 1 | `utts-service` and `utts` start. |
| Real audio through audio.cpp | 1 | Integration test with Kokoro. |
| Streaming playback | 1 | `utts speak` starts playing before the synthesis finishes. |
| Reading text selected in another application | 2 | Documented manual test. |
| OpenAI-compatible REST API | 1 | Integration test and the Python `openai` client. |
| One voice registered in SAPI 5 | 3 | It appears in `GetInstalledVoices()`. |
| Audio from PowerShell with that voice | 3 | Script in `tests/compatibility/`. |
| One shared instance of the model | 1 | Load metric with two clients. |
| Cancellation | 1 | Integration test. |
| Unloading and releasing models | 1, 4 | `utts unload` lowers the memory of the process. |
| Offline operation | 1 | No network request during synthesis. |
| Automated tests | 1 | `ctest`. |
| Reproducible documentation | 1, 7 | README followed from scratch. |
