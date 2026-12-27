# Progress

Actual state of the project as of 27 December 2026. Each task carries the evidence that backs it;
"done" means that it was run and the result was checked, not that the code compiles. The tasks
and their criteria are in [PLAN.md](PLAN.md).

## Summary

| Phase | Status |
|---|---|
| 0 Research | **Done** |
| 1 Engine MVP: service, CLI, REST, SDK | **Done**, with two caveats (see below) |
| 2 Universal reader on Windows (Qt) | **Done** on Windows 10, with caveats (see below) |
| 3 SAPI 5 | **Done**, with caveats (see below) |
| 4 Advanced management | Started: part of the work was done ahead of schedule in phase 1 |
| 5 Linux | Started: core and service validated in WSL2 and in CI; nothing on the desktop side |
| 6 macOS | Started: core and service build and pass the tests in CI (arm64); nothing of the extension |
| 7 Distribution | Started: CI on the three platforms and API documentation; no installer and no packages |

**Automated tests, latest run:**

| Suite | What it covers | Windows 10 | Ubuntu 24.04 (WSL2) |
|---|---|---|---|
| `unit` | Text, audio, catalog, configuration and the scheduler with a test engine | 74 test cases, 1245 assertions | same |
| `api` | Real IPC and REST servers, access rules, SDK | 81 test cases, 1019 assertions | same |
| `integration` | Real audio.cpp and Kokoro: 8 languages, speed, streaming, cancellation, unloading from memory | 11 test cases, 409 assertions | same |
| `desktop` | The reader application: settings, history, shortcuts, clipboard, capture of the selection, and reading and exporting with the real service | 75 test cases, 901 assertions | — (Windows only) |
| `sapi` | The SAPI 5 engine driven through the system's own voice object, built for 64 and for 32 bits | 21 test cases, 169 assertions, each build | — (Windows only) |

The first three suites also pass on GitHub Actions, on `windows-2022`, `ubuntu-24.04` and
`macos-15` (arm64), with the engine built there and the model downloaded by
`scripts/fetch_model.py`; `desktop` and `sapi` run there on `windows-2022`. After that an
end-to-end test is run with the real service: `scripts/smoke.ps1` and `scripts/smoke.sh`, and on
Windows `scripts/smoke-sapi.ps1`, which registers the voices in the system's list and speaks
through them ([workflow](.github/workflows/ci.yml)).

## Phase 0 — Research

| Task | Status | Where |
|---|---|---|
| audio.cpp in its current version | Done | [docs/research/audio-cpp.md](docs/research/audio-cpp.md) |
| Parrot | Done | [docs/research/parrot.md](docs/research/parrot.md) |
| VoiceGarden-SAPI and other SAPI providers | Done | [docs/research/windows-sapi.md](docs/research/windows-sapi.md) |
| Speech Dispatcher and its neural modules | Done | [docs/research/speech-dispatcher.md](docs/research/speech-dispatcher.md) |
| Apple's API and existing providers | Done, from documentation only: there is no Mac | [docs/research/macos-avspeech.md](docs/research/macos-avspeech.md) |
| Project license | Proposal: Apache-2.0. **Pending confirmation**; there is no `LICENSE` file | [LICENSES.md](LICENSES.md) |
| Planning documents | Done | The seven documents in the root |

## Phase 1 — Engine MVP

| Task | Status | Evidence |
|---|---|---|
| audio.cpp as a C library | Done | `scripts/build-audiocpp.ps1` and `.sh` produce the library with Kokoro and eSpeak-ng on Windows and on Linux |
| Core: text, audio | Done | `unit` suite |
| Core: scheduler and model manager | Done | `unit` suite: priority, round-robin, cancellation, bounded queue, LRU, inactivity, memory guard |
| `utts-service` with single instance | Done | A second start exits with code 3 on Windows, on Linux and on macOS (end-to-end test) |
| Local IPC | Done | `api` suite: streaming, cancellation, limits, access for the owning user only |
| REST API | Done | `api` suite and five real clients, among them the Python `openai` library |
| C and C++ SDK | Done | The C example compiles as C and synthesizes; the DLL exports only the 23 `utts_*` functions |
| `utts` CLI | Done with one caveat | It speaks, saves WAV and manages the service. **Caveat 1:** playback through speakers was run against the real device but nobody has listened to it |
| Real audio | Done | `integration` suite: non-silent audio of plausible duration in the eight languages |
| Shared model | Done | Two simultaneous clients, a single load in the metrics |
| Initial benchmarks | Done | [BENCHMARKS.md](BENCHMARKS.md): load, first audio, RTF, stalls, memory and cancellation with 1 to 12 threads |
| API documentation | Done ahead of schedule (from phase 7) | [docs/api/](docs/api/README.md): OpenAPI and examples in five programming languages, all of them run |

**Caveat 2:** nobody has judged the quality of the voice by ear. The tests measure that there is
audio, how long it lasts, its level and where the silences are; not whether it sounds good or
whether it pronounces correctly.

Phase 1 work that was not in the plan and came out of measuring:

- **Kokoro rejects chunks that are dense in digits or symbols** (limit of 510 phoneme symbols).
  Solved with a budget based on "speech cost" and a retry that splits the chunk.
- **The default graph arenas commit 4 GiB** for a 190 MB model. With four session options in the
  catalog they drop to 1.8 GiB with no change in speed.
- **Every join between chunks was a pause of about 850 ms** because of the model's padding
  silence. The service trims it: 335 ms between sentences, and the first audible audio arrives
  275 ms earlier.
- **First audio took 2.5 s** on a short text of three sentences; now 1.25 s, because the first
  chunk is the first sentence and the following ones are sized according to the measured speed.
- **With 2 threads, streaming reading stutters** even though the engine just reaches real time:
  13.9 s of stalls in a paragraph of 641 characters. Measured and **not fixed**; see
  [BENCHMARKS.md](BENCHMARKS.md). From 4 threads up there are no stalls.
- The Windows named pipe did not notify the other end when it closed, and the REST server shared
  its port with whoever asked for it. Both are fixed and have a test.

## Phase 2 — Universal reader on Windows

`utts-reader` ([apps/desktop/](apps/desktop/)), a Qt 6 Widgets application. Everything below was
run on Windows 10 22H2; in CI the same tests run on `windows-2022`.

| Task | Status | Evidence |
|---|---|---|
| Application in the notification area | Done | The real program was started with `--minimized` (a process of 27 MB with no window), given `--read-file`, `--pause`, `--stop` and `--quit` from a second copy, and ended with code 0 leaving the service running. `desktop` suite for the rest |
| Configurable system-wide shortcut | Done | `RegisterHotKey`. A test types the combination with `SendInput` and the application receives it; a combination that another program holds is reported in the settings window instead of failing silently. Pause and stop are only registered while a text is being read |
| Capture of the selected text | Done, **Word not tested** (it is not installed on the test machine) | [scripts/check-selection.ps1](scripts/check-selection.ps1) against the real applications: see the table below |
| Floating player | Done | Shown without activation (`WS_EX_NOACTIVATE`, the window in front does not change, a click is answered with "do not activate"). Pause, resume, stop, previous and next sentence, speed, voice |
| Reading the clipboard and text files | Done | UTF-8, UTF-16 and the system's encoding; Markdown is read without its markup |
| History | Done | SQLite in the user's data folder, on by default with 30 days of retention, can be turned off; deleted texts are overwritten in the file (checked by reading the file) |
| WAV export | Done | The file is checked: header, duration, level. **MP3 is not included**: it would need an encoder under another license (LAME, LGPL) |
| Autostart, light and dark appearance | Done | The `HKCU\…\Run` entry is written and removed (tested with an entry of the test's own). Light and dark are tested by setting them; following a change of the *system's* setting is left to Qt and was not tested |
| Accessibility of the interface | **Partly** | The 43 controls of the five windows have accessible names and all but the floating player's are reachable with Tab (automated test). **Not checked with NVDA or Narrator** |

Capture of the selection in real applications, Windows 10 22H2, measured with the script:

| Application | Through accessibility | Through the copy keystroke |
|---|---|---|
| Notepad | ✅ 1 to 2 ms, clipboard untouched | ✅ 50 ms, clipboard restored |
| Classic console (`cmd.exe` in conhost) | ✅ 570 to 620 ms for a whole screen buffer | ✅ refused, as designed: the keystroke is never sent to a terminal |
| Microsoft Edge 159 (a local page) | ✅ 177 ms | ✅ 64 ms, clipboard restored |
| Microsoft Word | ⬜ not installed | ⬜ |
| Windows Terminal, Chrome, Firefox, VS Code, PDF readers | ⬜ | ⬜ |

Caveats of phase 2:

- **Nobody has heard the reader.** Its tests, and the run of the real program, play into a
  silent device (`UTTS_AUDIO_BACKEND=null`) that keeps the pace of a sound card; the player
  class is the one the command line uses with the real device.
- The whole chain from the shortcut to the first sentence is tested with a window of the test
  program in front. With other applications the capture was checked on its own (table above).
- Windows that belong to programs running as administrator were not tested; Windows does not
  let an ordinary program read them or type into them.

What came out of testing and was not in the plan:

- **The classic Windows text box does not give its selection to the older UI Automation client
  object**, only its whole content; Notepad looked like an application that exposes nothing. With
  the newer object (`CUIAutomation8`) it does.
- **Edge answers the first accessibility question with no text at all**, because it builds that
  information when someone first asks. It is asked again up to four times, 150 ms apart.
- **Qt's dark palette on Windows paints empty check boxes filled** with the accent color under
  the Fusion style, and its media symbols are black on the dark player. Both are corrected in the
  application; the windows were reviewed in pictures drawn off the screen, in light and in dark.
- **The first person who tried the reader had no model installed**, and all the reader showed
  was an empty list of voices. It now says that no model is installed, which one to install and
  how, and where the service looks for models; and it finds a model that is installed while it is
  running, without restarting anything. Tested with a service started over an empty folder.
  Downloading the model from the reader itself is still missing (phase 4).
- The history refused every reading made with the default voice (an unset string was stored as
  NULL). Found by its test before the application ever ran.
- An open audio device keeps Windows from going to sleep, so the reader closes it twenty seconds
  after the last word.

## Phase 3 — SAPI 5

The engine is [platform/windows/sapi/](platform/windows/sapi/); the tool that registers the
voices is `utts-sapi` ([apps/sapi-tool/](apps/sapi-tool/)).

| Task | Status | Evidence |
|---|---|---|
| COM DLL with `ISpTTSEngine` and `ISpObjectWithToken` | Done | `utts-sapi64.dll` and `utts-sapi32.dll`, built on Windows 10 and in CI. They contain no engine and no model: they talk to the service through the SDK |
| Registering and unregistering voices | Done **in CI**; on the development machine only the per-user variant | On the CI machine, as administrator: `utts-sapi register` put 49 voices in the system's list, a 64-bit and a 32-bit application found all of them through SAPI and through `System.Speech`, and `unregister` left nothing behind. On the development machine no elevation was requested: the voices were registered for the user only (`--dev`), which applications that list the system's voices do not see |
| Streaming, speed, volume, cancellation | Done | `sapi` suite: rate −5, 0, +5 gives 5.16, 2.99 and 1.67 s for the same text; volume 100 against 25 gives peaks of 11323 against 2749; stopping a long text returns in under 1 ms (31.6 ms in the slowest CI run) |
| Events | Done | Sentence and word boundaries and bookmarks. The positions in the text are exact; the times inside a segment are estimates, because the engine gives no per-word timing |
| Tests | Done except **Balabolka** | `System.Speech` from 64-bit and 32-bit PowerShell (CI), `SAPI.SpVoice` (CI and locally), and the C++ test program that is the `sapi` suite. Balabolka was not installed or tested |
| Research: OneCore, Narrator, NVDA, Office | Documented, **nothing tested** | [docs/research/windows-sapi.md](docs/research/windows-sapi.md), with what was measured here |

Caveats of phase 3:

- **No screen reader and no third-party application has been tried**: not NVDA, not Narrator,
  not Balabolka, not Office. What is tested is SAPI itself, from PowerShell and from C++.
- The voices are not in the system's list of the development machine. Registering them needs
  administrator rights, and from a build folder it would make a system-wide COM class point into
  a folder the user can write to; `utts-sapi` warns about that. The safe way is an installer
  that puts the files under `Program Files` (phase 7).
- Nobody has heard a SAPI voice either: the tests write WAV files and measure them.

## Acceptance criteria for the Windows MVP

| Criterion | Status |
|---|---|
| C++ application built and working | ✅ |
| Real audio through audio.cpp | ✅ |
| Streaming playback | 🟡 the audio arrives and is delivered to the device chunk by chunk; listening to it is still pending |
| Reading text selected in another application | ✅ capture checked in Notepad, the console and Edge; the chain from the shortcut to the reading, with a window of the test program |
| OpenAI-compatible REST API | ✅ with the documented differences (no MP3) |
| One voice registered in SAPI 5 | ✅ in CI, in the system's list (49 voices); on the development machine only for the user |
| Audio from PowerShell with that voice | ✅ `System.Speech` in 64 and 32 bits in CI; `SAPI.SpVoice` locally |
| One shared instance of the model | ✅ |
| Cancellation | ✅ immediate for the client; the engine finishes the chunk in progress |
| Unloading and releasing models | ✅ from 1.8 GiB committed to less than 100 MiB |
| Offline operation | 🟡 the service code makes no network requests and only listens on loopback; no test has been done with the network disconnected |
| Automated tests | ✅ |
| Reproducible documentation | 🟡 the README steps were run separately; nobody has followed them from start to finish on a clean machine |

**Every criterion of the Windows MVP has a passing check**, with the caveats in yellow: nobody
has listened to the result, nobody has followed the README on a clean machine, and no
third-party SAPI application has been tried.

## Phase 4 — Advanced management (work done ahead of schedule)

| Task | Status |
|---|---|
| On-demand loading, unloading on inactivity, model limit, memory guard | Done in phase 1 |
| `low-power` and `performance` profiles | Done; the GPU one not tested, there is no engine built with GPU |
| Speed change for models without native support | Done (WSOLA), tested with the test engine; Kokoro uses its native speed |
| Metrics | Done: `utts metrics`, `/api/metrics` |
| GPU enumeration | Done on Windows (DXGI); on Linux and macOS it returns an empty list |
| Downloads from the service | **No.** There is a development script, `scripts/fetch_model.py`, that downloads and verifies the catalog model |
| More models in the catalog | **No.** Only Kokoro |
| Weights in RAM with upload to VRAM | Only the proposal: [docs/proposals/](docs/proposals/audio-cpp-upstream.md) |

## Phase 5 — Linux (work done ahead of schedule)

| Task | Status |
|---|---|
| Core and service | Done in WSL2: the three suites and an end-to-end test |
| Speech Dispatcher module | Not started |
| Universal reader | Not started |
| Audio through PipeWire, PulseAudio or ALSA | Not tested |

## Phase 6 — macOS (work done ahead of schedule)

| Task | Status |
|---|---|
| Core and service | Done in CI: it builds with AppleClang 17, passes the three suites on `macos-15` (arm64) with real audio, and the service starts and synthesizes through the CLI and through REST. Not tested on a real Mac: nobody has heard audio |
| `AVSpeechSynthesisProviderAudioUnit` extension | Not started |
| Signing and notarization | Not started |

## Phase 7 — Distribution (work done ahead of schedule)

| Task | Status |
|---|---|
| CI | Done: build, tests and end-to-end test on the three platforms on every change. No releases from tags |
| API documentation | Done in phase 1 |
| Windows installer, Linux and macOS packages | Not started |

## What comes next

1. Listen to the result: the reader, the command line and a SAPI voice. It is the one check a
   machine cannot do.
2. Downloading models from the reader (phase 4). Today the model is installed with a script
   from the source tree, which is no way to install anything for someone who only has the
   program.
3. Register the voices on a real desktop and try them in Balabolka, NVDA and Narrator; check the
   reader's windows with NVDA and Narrator, and the capture in Word.
4. A Windows installer (phase 7): it is what makes registering the voices safe, and it is where
   the user chooses the models.
5. More lightweight models in the catalog (phase 4).
6. A build with CUDA to measure the RTX 3070.
7. Linux: the Speech Dispatcher module and the reader's platform code (phase 5).

## Known limitations

- Models are not downloaded by the program: `scripts/fetch_model.py`, from the source tree,
  installs the one in the catalog. The reader says so when it finds none.
- No MP3 or other compressed formats, in the REST API or in the reader's export.
- The reader exists for Windows only: the shortcuts and the capture of the selection have no
  Linux or macOS code yet.
- The reader's history is a plain SQLite file in the user's data folder. It is on by default.
- When an application needs the copy keystroke, the text it copies passes through the clipboard
  for an instant before the old content is put back, and Windows' clipboard history, if it is
  turned on, keeps it.
- A SAPI application gets its audio at the pace of the service: a voice with a cold model takes
  seconds to start.
- The engine library is built for the local CPU by default and is not redistributable that way.
- Cancellation does not interrupt the inference in progress: audio.cpp does not allow it. With
  chunks of 240 characters the engine can stay busy for up to about 7 s on this machine.
- No word events: the engine does not give per-word timings. Only chunk boundaries.
- Kokoro's Japanese voices are excluded.
- Silence trimming is tuned with Kokoro; with another model it will have to be reviewed.
- On a machine that runs close to real time, streaming reading stutters: the scheduler keeps the
  chunks small and each one pays the fixed cost of a call to the engine.
