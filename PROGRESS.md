# Progress

Actual state of the project as of 28 December 2026. Each task carries the evidence that backs it;
"done" means that it was run and the result was checked, not that the code compiles. The tasks
and their criteria are in [PLAN.md](PLAN.md).

## Summary

| Phase | Status |
|---|---|
| 0 Research | **Done** |
| 1 Engine MVP: service, CLI, REST, SDK | **Done**, with two caveats (see below) |
| 2 Universal reader on Windows (Qt) | **Done** on Windows 10, with caveats (see below) |
| 3 SAPI 5 | **Done**, with caveats (see below) |
| 4 Advanced management | **Done**, with caveats: model downloads, MP3, a catalog of four verified models, the service's settings changed from the reader, the command line and the API, a models folder that the user chooses, on any drive, and the four models on an NVIDIA graphics card, on one machine (see below). **Since version 0.1.2,** released on 30 December 2026: every other model of audio.cpp in the catalog, each prepared on the user's machine after its download, recordings for the models that clone a voice, and graphics cards through Vulkan ([below](#every-model-of-audiocpp-and-vulkan-for-version-012)) |
| 5 Linux | **Done in a container**, with caveats (see below): the reader, a Speech Dispatcher module and a Debian package, on Ubuntu 24.04 with a desktop that draws nowhere. Nobody has used any of it on a real Linux desktop, or heard it |
| 6 macOS | **Done on a CI runner**, with caveats (see below): the reader, the voices of the service in the system's own voice list, and an application in a disk image, on macOS 15 for Apple processors, signed ad hoc. There is no Mac here: nobody has used any of it, or heard it |
| 7 Distribution | **The Windows installer is done**, with caveats (see below), besides CI on the three platforms and the API documentation. The installer is signed with the author's certificate, and versions 0.1.0, 0.1.1, 0.1.2 and 0.1.3 are published. A Debian package is built and tested in a container and in CI; it is not published. A disk image for macOS is built and tested in CI; a run started by hand signs it with a Developer ID and has Apple notarize it (done on 29 December 2026), and that image is published with release 0.1.1 as an experimental download |

**Automated tests, latest run:**

| Suite | What it covers | Windows 10 | Ubuntu 24.04 (WSL2) |
|---|---|---|---|
| `unit` | Text, audio (WAV and MP3), the catalog and the one that ships, configuration and settings changed while the service runs, model downloads from a test server, moving the models to another folder and to another drive, and the scheduler with a test engine | 138 test cases, 3551 assertions on 28 December 2026, without a folder on another drive (119 and 3343 the last time one was given to the tests) | 119 test cases, 3339 assertions, with another file system given to them |
| `api` | Real IPC and REST servers, access rules, SDK, and the system's HTTP client against a server on the same machine | 97 test cases, 1339 or 1341 assertions (two are made only when a race goes one way) | same |
| `integration` | Real audio.cpp with the four models of the catalog. Kokoro: 8 languages, speed, streaming, cancellation, unloading from memory. Supertonic: its 31 languages and ten voices. KittenTTS: its eight voices. Phonon. For each: speed, a long awkward paragraph, and changing from one model to another. A model in a folder named with letters of several scripts | 20 test cases, 1059 assertions on the processor with the four models (425 on 28 December 2026, with Kokoro alone in the models folder). The run with the four models on the graphics card (`UTTS_TEST_BACKEND=cuda`, an engine library built with CUDA, where one more test checks that ggml's CUDA graphs stay off) was made before the last test case was added: 1077 assertions then | same, on the processor |
| `desktop` | The reader application: settings, the service's settings, history, shortcuts, clipboard, capture of the selection, reading and exporting with the real service, downloading a model from a server on the same machine, and changing the models folder | 85 test cases, 2384 assertions on 28 December 2026, with Kokoro alone in the models folder and no pictures drawn (84 and 3015 the last time the four models were there) | In the container, not in WSL2: 84 test cases, 2357 assertions, with Kokoro only, in a virtual desktop |
| `sapi` | The SAPI 5 engine driven through the system's own voice object, built for 64 and for 32 bits | 21 test cases, 169 assertions, each build | — (Windows only) |
| `packaging` | The Windows installer: two scripts that install it, use what was installed and remove it, one without questions and one through the wizard on a hidden desktop, also with the download skipped and with a download that fails | Both pass, in Windows PowerShell 5.1 and in PowerShell 7.6. What writes outside the test's folders (the two tasks, the installation for all users and its system voices) is run in CI only | — (Windows only) |

**With the work for version 0.1.2 in the tree** (29 December 2026; the engine built `portable`,
with the Vulkan backend and every family that synthesizes speech; see
[below](#every-model-of-audiocpp-and-vulkan-for-version-012)), on Windows 10: `unit` 156 test
cases and 9042 assertions, `api` 99 and 1387 to 1392, `integration` 20 and 1059 with the four
models on the processor, and of `packaging` the script without questions. **`desktop`, `sapi`
and the wizard test of `packaging` were not run on Windows with it**, and the figures of the
table are those of the days it names. With the recorded voices added to it, later that day:
`unit` 159 and 9139, `api` 99 and 1387, and 18 of the 98 test cases of `desktop`; see
[below](#recorded-voices-the-mark-of-artificial-speech-and-pictures).

**On Linux the latest run is in a Docker container** (Ubuntu 24.04, g++ 13.3, Qt 6.4.2, on
30 December 2026, with that same work), with one command, `scripts/docker/run-linux-tests.sh`:
`unit` 159 test cases and 9135 assertions (the 12 of the Speech Dispatcher module among them),
`api` 99 and 1390, `integration` 20 and 1059 with the four models, `desktop` 97 and 3675. Then
the Debian package is built, installed, used and removed by
[tests/linux/smoke-package.sh](tests/linux/smoke-package.sh). The container has no graphics
card: the Vulkan backend is built and packaged there, and never loaded.
The figures of the WSL2 column are older and were not taken again.

The first three suites also pass on GitHub Actions, on `windows-2022`, `ubuntu-24.04` and
`macos-15` (arm64), with the engine built there and the four models downloaded by
`scripts/fetch_model.py --all`; `desktop` and `sapi` run there on `windows-2022`. After that an
end-to-end test is run with the real service: `scripts/smoke.ps1` and `scripts/smoke.sh`, and on
Windows `scripts/smoke-sapi.ps1`, which registers the voices in the system's list and speaks
through them ([workflow](.github/workflows/ci.yml)). The workflow also builds the reader on
`ubuntu-24.04`, runs its tests in a virtual desktop, builds the Debian package and installs,
uses and removes it; those steps passed on GitHub on 28 December 2026. On `macos-15` it builds
the reader with the Qt of the Qt Project, runs its tests on the desktop of the runner (84 test
cases, 3138 assertions), builds the application and its disk image, and runs the two tests of
phase 6 below.

## Phase 0 — Research

| Task | Status | Where |
|---|---|---|
| audio.cpp in its current version | Done | [docs/research/audio-cpp.md](docs/research/audio-cpp.md) |
| Parrot | Done | [docs/research/parrot.md](docs/research/parrot.md) |
| VoiceGarden-SAPI and other SAPI providers | Done | [docs/research/windows-sapi.md](docs/research/windows-sapi.md) |
| Speech Dispatcher and its neural modules | Done | [docs/research/speech-dispatcher.md](docs/research/speech-dispatcher.md) |
| Apple's API and existing providers | Done, from documentation only: there is no Mac | [docs/research/macos-avspeech.md](docs/research/macos-avspeech.md) |
| Project license | Done: Apache-2.0 | [LICENSE](LICENSE), [LICENSES.md](LICENSES.md) |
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
| `utts` CLI | Done with one caveat | It speaks, saves MP3 and WAV, downloads and deletes models and manages the service. **Caveat 1:** playback through speakers was run against the real device but nobody has listened to it |
| Real audio | Done | `integration` suite: non-silent audio of plausible duration in the eight languages |
| Shared model | Done | Two simultaneous clients, a single load in the metrics |
| Initial benchmarks | Done | [BENCHMARKS.md](BENCHMARKS.md): load, first audio, RTF, stalls, memory and cancellation with 1 to 12 threads |
| API documentation | Done ahead of schedule (from phase 7) | [docs/api/](docs/api/README.md): OpenAPI and examples in five programming languages, all of them run |

**Caveat 2:** the tests do not judge the voice by ear. They measure that there is audio, how
long it lasts, its level and where the silences are; not whether it sounds good or whether it
pronounces correctly. On 27 December 2026 the author of the project tried it on the Windows 10
machine and reported that it sounds very good. What was tried was not written down (which
program, which models, voices and languages, on the processor or on the graphics card), so the
notes below that say that a particular thing has not been listened to still stand.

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
| Choosing a voice among many | Done, **not tried by hand** | Asked for by the author, who found the list of voices far too long with several models installed. The window and the settings show the voice on a button; it opens a window with a search box (name, language, model) and the voices under their languages, which start closed when there are more than 12 voices and say how many they hold, with the gender and, when several models are installed, the model in columns of their own, and a *Listen* button. Automated test: every voice is listed under its language, a language cannot be chosen, the search narrows the list, and a chosen voice is found selected with its language open. Pictures of it were looked at. Nobody has used it with the mouse or with a screen reader |
| Reading the clipboard and text files | Done | UTF-8, UTF-16 and the system's encoding; Markdown is read without its markup |
| History | Done | SQLite in the user's data folder, on by default with 30 days of retention, can be turned off; deleted texts are overwritten in the file (checked by reading the file) |
| MP3 and WAV export | Done | The save dialog offers both and remembers the last one. The WAV file is checked: header, duration, level. The MP3 file, written with LAME, is checked frame by frame and has the duration of the WAV: 5.14 s take 41 088 bytes instead of 243 424 |
| Autostart, light and dark appearance | Done | The `HKCU\…\Run` entry is written and removed (tested with an entry of the test's own). Light and dark are tested by setting them; following a change of the *system's* setting is left to Qt and was not tested |
| Accessibility of the interface | **Partly** | The 58 controls of the six windows have accessible names and all but the floating player's are reachable with Tab (automated test). **Not checked with NVDA or Narrator** |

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
  Since phase 4 that window has a Download button.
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
| Registering and unregistering voices | Done **in CI**, and by the author by hand | On the CI machine, as administrator: `utts-sapi register` put 49 voices in the system's list, a 64-bit and a 32-bit application found all of them through SAPI and through `System.Speech`, and `unregister` left nothing behind. On the development machine no elevation was requested: the voices were registered for the user only (`--dev`), which applications that list the system's voices do not see. On 28 December 2026 the author registered the voices on their own machine, tried them and reported that it works; in which programs and with which voices was not written down |
| Streaming, speed, volume, cancellation | Done | `sapi` suite: rate −5, 0, +5 gives 5.16, 2.99 and 1.67 s for the same text; volume 100 against 25 gives peaks of 11323 against 2749; stopping a long text returns in under 1 ms (31.6 ms in the slowest CI run) |
| Events | Done | Sentence and word boundaries and bookmarks. The positions in the text are exact; the times inside a segment are estimates, because the engine gives no per-word timing |
| Tests | Done except **Balabolka** | `System.Speech` from 64-bit and 32-bit PowerShell (CI), `SAPI.SpVoice` (CI and locally), and the C++ test program that is the `sapi` suite. Balabolka was not installed or tested |
| Research: OneCore, Narrator, NVDA, Office | Documented, **nothing tested** | [docs/research/windows-sapi.md](docs/research/windows-sapi.md), with what was measured here |

Caveats of phase 3:

- **No screen reader and no third-party application is known to have been tried**: not NVDA,
  not Narrator, not Balabolka, not Office. What is tested is SAPI itself, from PowerShell and
  from C++. The author tried the registered voices by hand on 28 December 2026 and reports that
  they work; what they were tried with was not written down.
- The automated tests never put the voices in the system's list of the development machine.
  Registering them needs administrator rights, and from a build folder it would make a
  system-wide COM class point into a folder the user can write to; `utts-sapi` warns about
  that. The safe way is an installer that puts the files under `Program Files`: the installer
  of phase 7 does with `/ALLUSERS`, and the voices were registered from such an installation
  and spoken with in CI. The author's registration by hand was made from a copy of the program
  this document does not know.
- The tests do not hear a SAPI voice: they write WAV files and measure them.

## Acceptance criteria for the Windows MVP

| Criterion | Status |
|---|---|
| C++ application built and working | ✅ |
| Real audio through audio.cpp | ✅ |
| Streaming playback | 🟡 the audio arrives and is delivered to the device chunk by chunk; listening to it is still pending |
| Reading text selected in another application | ✅ capture checked in Notepad, the console and Edge; the chain from the shortcut to the reading, with a window of the test program |
| OpenAI-compatible REST API | ✅ with the documented differences (`opus`, `aac` and `flac` are answered as WAV) |
| One voice registered in SAPI 5 | ✅ in CI, in the system's list (49 voices); on the development machine only for the user |
| Audio from PowerShell with that voice | ✅ `System.Speech` in 64 and 32 bits in CI; `SAPI.SpVoice` locally |
| One shared instance of the model | ✅ |
| Cancellation | ✅ immediate for the client; the engine finishes the chunk in progress |
| Unloading and releasing models | ✅ from 1.8 GiB committed to less than 100 MiB |
| Offline operation | 🟡 the service only listens on loopback and makes a network request only when a download is asked for; no test has been done with the network disconnected |
| Automated tests | ✅ |
| Reproducible documentation | 🟡 the README steps were run separately; nobody has followed them from start to finish on a clean machine |

**Every criterion of the Windows MVP has a passing check**, with the caveats in yellow: nobody
has listened to the result, nobody has followed the README on a clean machine, and no
third-party SAPI application has been tried.

## Phase 4 — Advanced management

| Task | Status |
|---|---|
| On-demand loading, unloading on inactivity, model limit, memory guard | Done in phase 1 |
| `low-power` and `performance` profiles | Done. `performance` asks for the best backend there is: with the engine library built with CUDA the service loaded Kokoro on the card |
| Speed change for models without native support | Done (WSOLA), tested with the test engine; Kokoro uses its native speed |
| Metrics | Done: `utts metrics`, `/api/metrics` |
| GPU enumeration | Done on Windows (DXGI); on Linux and macOS it returns an empty list |
| Downloads from the service | **Done** on Windows and on Linux; on macOS only what CI runs. See below |
| Models window in the reader | **Done**: every model of the catalog with its license, size and source; download, stop, continue, delete |
| MP3 | **Done**: the REST API (its default, as in OpenAI), `utts speak -o file.mp3` and the reader's export |
| More models in the catalog | **Done**: Supertonic 3, KittenTTS Mini 0.8 and Phonon 31m besides Kokoro, each verified with real audio. See below |
| Choosing the default model, the backend, the device, the threads and the memory limits without editing `config.json` | **Done** for the CPU: `utts config`, `/api/config` and the *Speech engine* page of the reader's settings. See below |
| A models folder that the user chooses, on any drive | **Done** on Windows and on Linux: the installer asks for it, and `utts config models_dir`, `/api/config` and *Change folder...* in the reader's Models window change it and move the installed models. See below |
| Weights in RAM with upload to VRAM | Only the proposal: [docs/proposals/](docs/proposals/audio-cpp-upstream.md) |

Downloads, as they were checked:

| Check | Result |
|---|---|
| Kokoro from Hugging Face, Windows 10 (WinHTTP) | 190 MB in 7 s with `utts pull`; SHA-256 verified; the model synthesizes afterwards; `utts rm` frees the 190 MB |
| The same on Ubuntu 24.04 under WSL2 (the system's libcurl) | Downloaded, verified, synthesizes |
| Interrupting and continuing | Windows: the service was stopped at 46 % and the next `pull` went on from there. Linux: stopped at byte 59 109 827, continued from that byte. Both verified afterwards |
| The system's HTTP client against a server on the same machine | Whole file, rest of a file, redirect, error status, a receiver that stops, and a connection that goes quiet. In CI on Windows, Linux **and macOS** |
| What can go wrong, with a test server | Wrong size, wrong SHA-256, a server that ignores ranges, no room on the disk, a path that leaves the models folder, an address that is not `https`, a server that keeps failing, cancelling in the middle (`unit` suite) |
| From the reader | A model is downloaded with the button, stopped, continued and deleted, against a server on the same machine (`desktop` suite, also in CI) |

What came out of testing downloads:

- **Stopping a download whose connection had gone quiet took 30 s**, the network timeout:
  closing the request from another thread does not wake up a blocked read in WinHTTP. The
  Windows client now works asynchronously and the libcurl one asks through its progress
  callback, so a cancellation takes effect in a fraction of a second. It has a test.
- **A download that failed at once was never reported as finished** to the reader, which only
  noticed downloads it had seen in progress. It now follows every download it asked for.

The catalog, as it was checked:

| Model | What was run | Where |
|---|---|---|
| Supertonic 3 (Q8), 193 MB | One sentence in each of its 31 languages; its ten voices in Spanish, and in German by the engine's own voice names; 0.75×, 1× and 1.5×; a paragraph full of numbers, symbols and an address | Windows 10 and Ubuntu 24.04 (WSL2), in the `integration` suite |
| KittenTTS Mini 0.8, 302 MB | Its eight voices; the three speeds; the paragraph | the same |
| Phonon 31m English (Q8), 86 MB | Its voice; the three speeds; the paragraph | the same |
| All four | Downloaded by the service itself from Hugging Face, every file against its SHA-256. One after another in the same service, twice round: each change unloads the model before | the same |
| As Windows voices | Supertonic in Spanish from 64-bit and 32-bit PowerShell, and Phonon, into a file at 44.1 kHz; `scripts/smoke-sapi.ps1` with the 368 voices of the four models registered for one user | Windows 10, by hand |

What "verified" means, and does not: every one of those requests gave audio that is not silent,
does not clip and lasts what such a sentence plausibly lasts. **Nobody has listened to it**, and
nobody who speaks them has judged Supertonic's 31 languages.

What came out of adding models:

- **A voice that speaks 31 languages does not fit a list of voices with one language each**,
  which is what the reader, SAPI and a client that can only name a voice all work with.
  Supertonic's ten voices are listed once for every language, as `es-F1` and `en-M2`; the
  engine is still asked for `F1`, in Spanish.
- **Two of the models refuse a request that names a language**, because they speak only one.
  The service no longer passes a language to a model that has none to choose from.
- **Voice ids are now unique in the whole catalog**, and checked when the catalog is generated
  and in the tests, so a voice chooses its model without the client naming it.
- **Piper's Lessac voice was left out**: its training data is licensed for research only.
- **A file the catalog gave no checksum for used to be installed unchecked.** It is now refused
  before anything is fetched, and the catalog generator pins the small files too.
- KittenTTS and Phonon commit 2.9 and 2.4 GiB with the engine's default sizes; Supertonic 0.6
  ([BENCHMARKS.md](BENCHMARKS.md)).

Settings that change while the service runs, as they were checked:

| Check | Result |
|---|---|
| The rules, with the test engine (`unit` suite) | A change of threads, backend or device unloads what was loaded with the old ones; a lower limit of resident models evicts the one used longest ago; a value out of range or an unknown model changes nothing; the configuration file keeps the keys it had, and a file that is not JSON is left alone and the change refused |
| Over IPC and REST (`api` suite) | Reading needs no token and writes nothing; changing needs the token and is refused to a web page even with it; keys that need a restart (`rest_port`, `rest_allow_remote`…) are refused by name |
| With the real service and Kokoro, Windows 10 and Ubuntu 24.04 under WSL2 (`scripts/smoke.ps1`, `scripts/smoke.sh`) | `utts config threads 3` while it runs; the model is then loaded with 3 threads; the service is stopped and started again and still has them |
| From the reader (`desktop` suite, against the real service) | The page shows what the service has; default model, threads and the three limits are changed and found again in the service and in its file; a change made from elsewhere shows up; a refusal is said on the page and what was asked for stays |
| A backend the engine was not built with | Accepted, and the model is loaded on the CPU: `utts config backend cuda`, then `utts load` says "on cpu". The reader offers only what the engine has |
| **On a graphics card**, with an engine library built with CUDA, on the one machine that has a card (RTX 3070, Windows 10) | `utts config backend cuda` while the service runs: each of the four models is then loaded "on cuda" and speaks; `best` chooses the card; back to `cpu`, and the model is loaded on the processor again; a card number that does not exist (`device 1`) ends on the processor with the reason in the log. The integration tests pass with the four models on the card. From the reader, the page moves the model to the card and says what it really runs on. Figures in [BENCHMARKS.md](BENCHMARKS.md#on-a-graphics-card-cuda). **Not run:** in CI, which has no card; on Linux; Vulkan and Metal |

What came out of it:

- **A request stopped by the program that asked for it could be reported as complete.** The SDK
  promises `cancelled` for a request whose callback said stop. With a short text and a fast
  engine the service has synthesized and sent everything before the cancellation reaches it, and
  it answers that the request ran to its end; the client had thrown the rest of the audio away
  all the same. It showed as one test of the SDK failing on Linux once in seventeen runs, and
  four times in five with every core kept busy. The client now reports what it did; a test
  forces the case, and the suite passed six times in a row under that load.
- **The settings window squeezed one of its rows** once it had two pages. A window keeps the size
  it was first given; when a page later needs more room, for a note that appears or a text that
  arrives from the service, Qt lays its rows out in less than they ask for. Seen in the pictures
  the tests draw off the screen. The single column of settings had also grown to 716 pixels,
  which is more than the two thirds of the screen that Qt gives a window on anything smaller
  than 1080 lines; that part is Qt's documented rule and was not tried on a small screen. The
  settings are now four short pages, and the window has the size its tallest page needs at all
  times: a test compares the size of the window on every page.
- **The end-to-end tests read the configuration of whoever ran them**, because they started the
  service without naming a file. Harmless until the service could write to it; they now give it
  a file of their own, and so do the reader's tests.
- **On the graphics card the process crashed now and then**, inside NVIDIA's driver, called from
  an optimization of ggml that audio.cpp turns on by default (CUDA graphs): 5 of 13 processes
  that synthesized 31 to 61 texts in a row. With it off, 30 of 30 ended well, the models are as
  fast or up to a third slower (KittenTTS starts a tenth of a second later), and the process
  holds up to 2.5 GiB less. The service now turns
  it off when it starts, with ggml's own switch; `UTTS_CUDA_GRAPHS=1` leaves it on. A test on
  the card fails if the engine starts using a graph, and was seen to fail with that variable
  set. The details are in [BENCHMARKS.md](BENCHMARKS.md#ggmls-cuda-graphs-are-turned-off). It
  has been seen on one card, one driver and one version of CUDA, and has not been reported to
  audio.cpp or ggml.
- **The first sign of it was a benchmark that printed nothing**, twice, and was taken for a
  quirk of the terminal. `utts_bench` kept its output in a buffer that a crash threw away. It
  now writes each line as it is produced, `--trace` says on the way what is being done, and on
  Windows a crash is reported with the module of every frame of the stack, which is how the
  driver and the function of ggml were found without a debugger.
- **The settings window grew the first time a page was opened**, with four models installed:
  from 460 to 489 pixels wide. Qt does not lay out a page that has never been shown, and a list
  keeps the width it had when it was empty until it is first shown; with one model the names of
  the voices are short enough for it not to show, and that is the only way the check had been
  run. Every page is now laid out whenever one of them changes, the lists follow what they
  hold, and a test opens the window on each page in turn and compares what every page asks for
  before and after it is shown. That test fails with the fix taken out.
- **The reader says what a model really runs on**, on the *Speech engine* page: "In memory:
  Kokoro 82M (Q8) on the NVIDIA graphics card". What is asked for and what happens can differ,
  because the service falls back to the processor.

The models folder, as it was checked:

| Check | Result |
|---|---|
| The rules, with files of the test's own (`unit` suite) | Within a drive the files are renamed; to another drive they are copied and the originals deleted, with a real second drive on Windows (D: to C:) and a second file system on Linux (`/dev/shm`). What an interrupted download left moves and the download goes on. A file already in the new folder is not written over and that model stays behind, still found. A folder that cannot be made, a path that is not a full one, a change while something is being read: refused, with nothing changed. A copy that is cut short leaves the model whole where it was. The old folder goes when it is left empty |
| Where the folder comes from (`unit` suite) | Command line, then the user's settings, then `install.json` next to the program, then the default; an `install.json` that cannot be used is reported and ignored |
| Over IPC and REST (`api` suite) | `models_dir` is read by any local client and changed only with the token; the answer says what became of each model |
| With the real service and a real model (the installer's unattended test) | Phonon moved from one folder to another on D:, and from D: to C:, by `utts config models_dir`; the installed copy speaks with it there, and the old folder is gone |
| From the reader (`desktop` suite, against the real service) | *Change folder...* asks before moving, moves the installed model and shows the new folder |
| A folder named in several scripts (`integration` suite, and the installer's tests) | The default model, linked into a folder named with Spanish and Japanese letters, loads and speaks; the installer's tests install the program, the models and the settings into such folders |

What came out of it:

- **A model in a folder with letters outside the system's code page could not be loaded**: the
  engine was told the path in UTF-8 and read it in the code page of the process. Found when the
  installer was first tried with a models folder named "modelos niño". It is the default folder
  of anyone whose Windows user name has such letters. Fixed with a manifest that makes the code
  page of the programs that embed the engine UTF-8, and a fallback for Windows versions before
  10 1903, which has not been tried on such a version.
- **`utts` did not know its own folder on macOS**: it asked `/proc`, which macOS does not have,
  and took the current folder instead. It showed when the end-to-end test first compared the
  folder of `utts` with that of the service (`utts --own`), on the macOS runner. Until then it
  meant that `utts` could only start the service by itself when run from the folder it is in.

### Every model of audio.cpp, and Vulkan, for version 0.1.2

Done on 29 December 2026 on the author's Windows 10 machine, and released as version 0.1.2 on
30 December 2026. CI ran with it that day, for the first time: see the end of the next section.

| What | How it was done, and what was checked |
|---|---|
| The engine with every family | `build-audiocpp` builds the 68 targets that carry a family with the `tts` task (`scripts/audiocpp_targets.py` reads them from the checkout), with `-CpuArch portable -Backend vulkan`: `audiocpp.dll` and beside it `ggml.dll`, `ggml-base.dll`, nine `ggml-cpu-*.dll` and `ggml-vulkan.dll`. Built on Windows with MSVC, also under PowerShell 7 with the trimmed SDK that `scripts/install-vulkan-sdk.ps1` is meant to leave, and on Ubuntu 24.04 in the container |
| The catalog | `scripts/gen_catalog.py` adds to the four entries written by hand one for each GGUF package of each of those families: 226 packages of 67 families, 856 GB, with sizes, SHA-256 and a pinned revision from the Hub, the license as audio.cpp states it, and no voices. `fetch_model.py --all` and the installer still take only the four |
| Preparing | After a download the service loads the model and has it say a sentence, in a program of its own, and keeps what it found: [ARCHITECTURE.md](ARCHITECTURE.md#preparing-a-model). `unit` suite: 18 test cases with a test engine whose families behave in the ways real ones were seen to. `api` suite: over IPC and REST, with the token |
| Recordings for the models that clone | A voice folder of the user and six recordings that come with the program: [ARCHITECTURE.md](ARCHITECTURE.md#the-voice-store). The reader records and adds one: see [below](#recorded-voices-the-mark-of-artificial-speech-and-pictures) |
| The reader | *Tools > Models* lists every model with a search box, says "being tried" and "does not work here" with the reason, where a model was tried, whether it speaks with a recording and whether it cut its sentence, and has *Try it again*. **Its tests were not run on Windows with these changes**; they were in the container |
| With real models, on Windows 10 | 14 packages of 14 families besides the four, 11 of them downloaded from the Hub by `utts pull`: all were prepared and spoke, on the processor and with Vulkan chosen, and a speech recognizer transcribed their sentence. Which ones, and what went wrong, is in [COMPATIBILITY.md](COMPATIBILITY.md#models) |
| Vulkan, on the RTX 3070 | A service set to `vulkan` prepares the 18 installed models again when it starts, in a minute and a half: 16 on the card, Chotu back on the processor by itself, and Inflect v2 on the processor after the engine ended the child that tried it on the card |
| The Windows package | `package-windows.ps1` stages the new engine (81 files, 156 MB installed against 73 MB of version 0.1.1) and builds an installer of 47.5 MB against 36 MB. The staged copy, run apart from the installed one, spoke with Kokoro on the card and with XTTS-v2 through a shipped recording. An installer built with `-TestFlavor` passed `tests\packaging\install-silently.ps1` under PowerShell 7: installed, a model downloaded from the Hub, the models moved, updated over a running service, removed. The test that goes through the wizard was run the day after, with the recorded voices in: see below |
| The Linux package | Built in the container with the engine's libraries and the recordings; see the figures above |

What came out of it:

- **The engine can end the process, and it took the service with it.** With the service set to
  Vulkan, loading Inflect v2 hit an assertion inside ggml's Vulkan backend
  (`ggml-vulkan.cpp:6843`, a misaligned buffer) and the service was gone, and would have gone
  again at every start. Preparing was moved to a child process for that.
- **A family lists more than a package has.** sanoTTS lists 14 languages and the one package
  tried speaks English only; the service now asks for a sentence in each language and with
  each voice, for as long as that is quick, and does not list what is refused.
- **Not everything with the `tts` task is a model one reads with**: `vocos-mel-24khz` is a
  vocoder and Auk is one model in three packages. Both are named in `left_out` of
  `catalog/sources.json`, and others like them may be in the list unnoticed.
- **A model can be prepared and still be poor.** Pocket TTS Spanish stops after a third of a
  second on many sentences, on the processor and on the card, at random; preparing notes a
  first sentence that short and the reader says so, and that is all it can tell.
- **Two models can now have a voice of the same name**, which the Speech Dispatcher module did
  not expect: it lists the second as `model/voice` and speaks with the model it listed.
- **ggml's Vulkan backend needs the SPIR-V headers**, which Ubuntu keeps in a package of their
  own: the container's first build stopped there.

### Recorded voices, the mark of artificial speech, and pictures

Done on 29 and 30 December 2026 on the same machine, and released with version 0.1.2.

| What | How it was done, and what was checked |
|---|---|
| A window for the recordings | *Tools > Recorded voices* in the reader lists the voice store with the installed models that read with each recording, plays one, reads a sentence with it and deletes it. Another window records up to thirty seconds at the microphone, or takes a WAV file, trims its silence, makes a quiet one louder, refuses one that is silent or shorter than two seconds, and saves it only with a name and with the box ticked that says the voice may be copied; the date of that goes into the recording's `.json`. `desktop` suite: 7 test cases, with a microphone of the test's own, and one of them adds, lists and deletes a recording through a real service; the three windows are in the test that asks every control for a name a screen reader can say and for a place in the round of the Tab key |
| The part that is kept | The sound of a recording is drawn as a wave with a box around the part that is kept: the program puts it around the voice, and its edges are dragged, or moved with the arrow keys, to leave out noise or silence; of a file longer than thirty seconds, the thirty that the box is moved over. *Listen* plays what is in the box, with a line where the sound is. While the microphone records, what it hears is drawn as it comes. `desktop` suite: 3 test cases more, which move the box with the pointer and the keys as the system would give them, on a window that is not shown. Asked for by the author on 30 December 2026, after trying the window with a microphone: **the box itself has been dragged by no hand yet** |
| The microphone | miniaudio, which already plays the sound: no new dependency. The author tried the window on 29 December 2026, on the machine it was written on, and reported that it works well; what was recorded, and with which microphone, was not written down. No test records from one: the tests feed the window samples of their own, and one records miniaudio's null device, which gives silence at the pace of a clock |
| With a real model | From the command line, against a service run apart: MOSS-TTS-Nano read a sentence with one of the shipped recordings, addressed as the reader addresses it (`model/voice`), with Vulkan. Which models the author read with after recording was not written down either |
| The mark in saved files | A WAV or MP3 file saved by the reader or by `utts speak -o` says in its metadata that a machine made the speech, in words and with IPTC's `trainedAlgorithmicMedia`: [ARCHITECTURE.md](ARCHITECTURE.md#the-mark-of-artificial-speech). `unit` suite: 3 test cases; the reader's export tests read it back; `ffprobe` lists the comment, the source type and the XMP packet of an MP3 file made by the command line, and Python's `wave` reads the WAV file. It is metadata: any program that writes the file again may drop it, and nothing is hidden in the sound. Audio that goes out through the API, SAPI, Speech Dispatcher or the macOS voices carries no mark |
| The law | [LICENSES.md](LICENSES.md#artificial-speech-copied-voices-and-the-european-ai-act) says what the project is under the European AI Act, what Article 50 asks and of whom, and what the program does about it; the README, the reader (*Help > Artificial voices and the law*) and the notices of the three packages say the short of it. **No lawyer has read it** |
| Pictures | 21 PNG pictures in the style of the mascot, generated with an AI image model and said to be so in LICENSES.md: a toolbar in the main window and icons on the buttons of every window. `desktop` suite: 2 test cases. Each window was drawn to a file without being shown, light and dark, and looked at |
| macOS | The application asks for the microphone (`NSMicrophoneUsageDescription`, and the `audio-input` entitlement when it is signed with a Developer ID), and the package test checks both. **Written without a Mac and never run** |

With it, on Windows 10, on 30 December 2026: `unit` 159 test cases and 9139 assertions, `api`
99 and 1387, and of `desktop` the 18 test cases that open no window on the screen (those of
the recordings, the pictures, the export and the names for screen readers), 1842 assertions.
An installer built with `-TestFlavor` from the release tree passed both tests of `packaging`
under PowerShell 7: the one without questions and the one through the wizard, on a hidden
desktop. **The other 80 of `desktop`, `integration` and `sapi` were not run on Windows with
it.**

In the container, all of it: `unit` 159 and 9135, `api` 99 and 1390, `integration` 20 and 1059,
`desktop` 97 and 3675, and the Debian package built, installed, used and removed. The first run
of `desktop` there found two things the part run on Windows had not: the buttons of the new
toolbar were outside the round of the Tab key, and a test pressed *More about this...*, which
opened the program's own window and waited for a Close button nobody was there to press.

Two things were found while the release was put together, and would have broken it: the six
recordings that come with the program were hidden from the repository by the rule that ignores
WAV files, so that a build from the repository shipped none; and a build folder that was given
another engine went on linking and packaging the first one, because CMake remembered where it
had found the library.

**Released, and CI.** The commit was pushed on 30 December 2026 and a run of CI started by
hand passed on the three platforms, with the engine built from nothing, every family and the
Vulkan backend in it: 47 minutes on `windows-2022`, 35 on `ubuntu-24.04` and 18 on `macos-15`,
where the application was signed with the Developer ID certificate, notarized and used by the
tests of the package. That is the first time any of this was built or run on macOS; **the
microphone was not asked for there by anything, and no Mac has recorded a voice**. Release
0.1.2 has the installer signed on the author's machine (48 MB) and that disk image (55 MB),
both built from the commit of its tag. The signed installer itself was installed by nobody:
the tests ran an installer of the test flavour built from the same folder, and CI its own.

MP3, as it was checked:

- LAME 3.100 is built from source with the project (its encoder library only), with MSVC, GCC
  and, in CI, Clang.
- A tone is encoded and read back **with another decoder** (miniaudio's): same duration, same
  pitch, same level; the stream is walked frame by frame to its last byte (`unit` suite).
- With Kokoro at 24 kHz the files are MPEG-2 Layer III, 64 kbit/s, mono: 4.3 s of speech take
  34 KB against 202 KB in WAV. Streaming responses are MP3 as well, encoded chunk by chunk.
- The examples of the API documentation were run again with MP3 as the default: curl, Python
  with and without the `openai` library, Node.js, PowerShell and C++.
- **Nobody has listened to an MP3 file either.**

### After the first report from a user: the card, slow computers, a check, the voices of Windows

Done on 31 December 2026 and 1 January 2027 on the author's Windows 10 machine, and released
as version 0.1.3 on 1 January 2027, with the signed installer for Windows and the notarized
disk image for macOS, both built from commit `ea00b41`, on which CI passed on the three
systems. The report came from a laptop with 8 cores, 17 GB, the graphics of an Intel
processor and an NVIDIA RTX 3050 with 4 GB: the reading came a few words at a time, with long
waits; the card that was chosen was the Intel one, the slowest of the three things the laptop
has; and the system's own voices were asked for, for a computer of that size.

| What | How it was done, and what was checked |
|---|---|
| The card by its name | audio.cpp has no call that lists devices; the service asks the ggml the engine brings, by the names of its functions, when the engine is a set of libraries (the Vulkan build is), and says nothing where it cannot. `device` is `-1` by default: the card with memory of its own that has the most of it, never the graphics of the processor unless they are named. `utts devices`, `GET /api/devices` and the reader's settings list the cards by name. On the author's machine: `vulkan 0: NVIDIA GeForce RTX 3070, 8232 MB`. **No machine with two graphics was at hand:** that the Intel graphics are told apart as such (`igpu`) rests on what ggml reports, and was tried only with a list made up for the tests |
| A model that does not keep up | When speech takes longer to make than to hear (measured, per model), the text is no longer cut small to start sooner: after the opening, whole sentences up to what the model takes at once, so the waits fall between sentences. A sentence a little over the budget is kept whole, and a cut prefers a comma or the end of the sentence within reach to a place between two words. Tried with Kokoro held to one thread (1.8 s for each second of speech): 71 characters, then sentences of 77, 174, 231 and 140 |
| A check of the computer | `utts check`, `/api/check` and *Settings > Speech engine > Check this computer*: the model on the processor (the threads of the settings, and half), on each card and on what the settings name, each in a program of its own; the fastest, whether it keeps up, a report as text without names or folders, and one step to set the service to it. On the author's machine, Kokoro: processor 2.2 and 1.7 times as fast as it is heard, RTX 3070 through Vulkan 9.2; Phonon: 4.3, 3.8 and 22.3 |
| The voices of Windows | SAPI 5 and OneCore voices as one more model, `system-voices`, spoken through SAPI into memory and then through the same service as everything else. Always installed, nothing to download, not counted among the models in memory, never used in the place of a model that is not installed. The voices this program registers with Windows are left out. On the author's machine: 5 voices (Zira and Helena of the classic kind; Helena, Laura and Pablo of OneCore), 24 kHz, some fifty times as fast as they are heard through the service. **Nobody has listened to them through the program yet**: the files were measured (duration, level), not heard |

- Suites on Windows with the Vulkan engine: `unit` 179 cases, `api` 103, `integration` 21 on the
  processor and 21 on the RTX 3070; of the reader's suite, the cases that show no window (the
  settings, the check, the voices of Windows). In the Linux container (Ubuntu 24.04, Qt 6.4, no
  graphics card): the four suites, the reader's whole one among them, and the package installed,
  used and removed. There the reader's tests found that the report of a check carried the folder
  of a model file the engine could not open; the folders the program knows of, and the user's
  own, are now taken out of the report.
- The integration tests no longer let the service try every model on the card when it starts:
  four of them counted those loads as their own and failed on a graphics card.
- The reader's settings have *Uninstall...* (page *Reader*, under *Application*) in a copy
  that the Windows installer put on the computer: it starts the uninstaller that is next to the
  programs, which closes the reader and asks its questions. A test checks when the button is
  there and that it asks for the removal; that the uninstaller then starts was not tried from
  the window. `utts rm --all`, which the uninstaller runs when the models are to be deleted,
  leaves the voices of the system alone.
- **What CI found, on 1 January 2027.** Three test cases of the check expected what a machine
  with eight cores gives, and failed on the runners, which have fewer. And on macOS the
  integration tests ended with a bus error: the engine builds the graph of a model by
  recursion, deeper the longer the text, and with whole sentences KittenTTS was given a piece
  of the awkward paragraph that overflowed the stack of the service's thread, which had the
  half megabyte macOS gives a thread by itself (Windows gives one megabyte, Linux eight). That
  thread now asks for 16 MB on every system. Found only because the failed job was made to
  print the system's crash report; the integration tests now name each case as it starts.
- What was not done: memory use of Phonon (the author found it fine on a laptop); a model of
  the system's voices on Linux and macOS; anything on macOS, which only CI builds.

## Phase 5 — Linux

Everything here was run on 28 December 2026 in a Docker container with Ubuntu 24.04 (g++ 13.3,
Qt 6.4.2, Speech Dispatcher 0.12.0-rc2, PulseAudio 16.1), on the Windows development machine.
The reader ran on an X server that draws nowhere (Xvfb) with a window manager (openbox) and a
notification area (stalonetray); the sound went into a PulseAudio sink that plays nowhere and
was recorded from it. One command does all of it: `scripts/docker/run-linux-tests.sh`.

| Task | Status | Evidence |
|---|---|---|
| Core and service | Done | The three suites and an end-to-end test, in WSL2 and in CI before; in the container now |
| Speech Dispatcher module | Done, **in a container** | [platform/linux/speechd/](platform/linux/speechd/): `sd_utts`, a program Speech Dispatcher starts, which speaks through the service and gives the audio back to the server. 12 test cases of its protocol in `unit`. With a real Speech Dispatcher ([tests/linux/smoke-speechd.sh](tests/linux/smoke-speechd.sh)): the module and its 49 voices are listed; `spd-say -l es` gave 1.9 s of sound, peak 0.43, 7.7 s after the request with the model loading; a voice chosen by name spoke; rate 80 took a sentence from 3.2 to 1.7 s; `spd-say -S` stopped a long text after 1.4 s, with silence afterwards; it spoke again after the stop |
| Universal reader: shortcuts | Done on X11, **in a container** | Keys grabbed on the root window, over a connection of the reader's own. The tests type the keys into the X server (XTEST): a shortcut arrives once per press, not with one more modifier held, and not after it was given up; a key another program holds is reported as in use; a key the keyboard does not have is said so. In a Wayland session the shortcut is refused with what to do instead: bind `utts-reader --read-selection` in the desktop's keyboard settings |
| Universal reader: the selected text | Done on X11, **in a container** | The X primary selection, asked over a connection of its own: nothing is copied, and the test checks that the clipboard is untouched. Unicode, a selection of 3 MB sent in pieces, nothing selected, an owner that does not answer, and the selection of another program (`xclip`). Typing the shortcut with text selected in a window read it aloud through the service |
| Universal reader: the rest | Done, **in a container** | The `desktop` suite, 84 test cases: what is shared with Windows (settings, history, reading, export, model downloads, the models folder, the windows and their accessible names) and, for Linux, one copy per data folder (a lock, and a socket of the user's own for the commands of a second copy), the start with the session (an XDG autostart entry), the floating player that does not take the keyboard, the notification area, and a window that is minimized instead of hidden when it is closed on a desktop without one. It builds with Qt 6.4: the dark appearance is a palette of the program's own before Qt 6.8, and the settings window does not offer the copy keystroke, which Linux does not need |
| Audio through PipeWire, PulseAudio or ALSA | **PulseAudio only, and not heard** | `utts speak`, from the installed package, played 2.9 s of sound with a peak of 0.48 into a PulseAudio sink, recorded from its monitor. PipeWire and ALSA alone were not run |
| Wayland | One check | In a Sway session without a screen, the installed reader (through XWayland) read the primary selection `wl-copy` had set, when started again with `--read-selection`: one request completed in the service, and the entry in the history says `selection`. Not automated, and not GNOME or KDE |
| A real desktop session | **In a container**, seen through VNC | [scripts/docker/run-linux-desktop.sh](scripts/docker/run-linux-desktop.sh) starts Xfce 4.18 with the package installed, reachable from the same machine only, for somebody to try the programs by hand. In it, [tests/linux/check-desktop-apps.sh](tests/linux/check-desktop-apps.sh) pressed the reader's shortcut with text selected in Mousepad (GTK 3), xterm, Xfce Terminal, LibreOffice Writer 24.2 and Firefox 162: all five were read. The reader's icon is in the panel's notification area and the floating player appears over the application without taking the keyboard (seen in pictures of the screen) |
| Orca | Speaks, **in a container, not heard** | Orca 46 with `utts` as the default module: 15 requests completed and 7.8 s of sound recorded while the keyboard moved through a text. Not used by a person |
| Debian package | Done, **in a container**; not published | [scripts/package-linux.sh](scripts/package-linux.sh) makes `universal-local-tts_0.1.1_amd64.deb` (29 MB) from an engine built for AVX2. [tests/linux/smoke-package.sh](tests/linux/smoke-package.sh) installs it as root, uses it as an ordinary user and removes it: see [COMPATIBILITY.md](COMPATIBILITY.md#the-debian-package) |

What the work found:

- **The Speech Dispatcher of Ubuntu 24.04 (0.12.0-rc2) does not list a module placed in the
  user's folder**, `~/.local/libexec/speech-dispatcher-modules`, where the current upstream
  source looks. The module has to be in `/usr/lib/speech-dispatcher-modules`, which is why the
  Linux installation is a package and not a folder the user unpacks.
- **A reader started by its name did not start the service.** The SDK looked for
  `utts-service` next to the name the program was started by: `utts-reader`, found on the
  `PATH` through a link in `/usr/bin`. The test of the package caught it; the SDK now follows
  the link to the real file.
- The keyboards of X have no F13 to F24, which the Windows tests type because no keyboard has
  them: the Linux tests use combinations with Ctrl, Alt, Shift and the Super key in a desktop
  of their own.
- **Quitting must not be refused by the window.** The window does not close when its button is
  pressed: it goes to the notification area, or is minimized where there is none. Qt asks
  every window to close when the program quits and when the session ends, and a window that
  refuses stops both; the package test caught `utts-reader --quit` doing nothing. Only the
  person's own request to close is turned into hiding now. That holds on Windows too.
- **Orca was silent at first.** In a session without a language it asks Speech Dispatcher for
  the language `C`; the module passed that on, the engine refused it, and all 42 requests of
  the first try failed without a sound. The module now asks the service for a language only
  when one of its voices speaks it, and lets the default voice read otherwise. `spd-say` never
  showed this, because the tests always named a language.
- In a container, root may not see which file another user's process runs, which is how the
  package ends its running programs before it is removed; `--cap-add SYS_PTRACE` gives the
  container what root has on a real system.

Caveats of phase 5:

- **Nobody has sat at a Linux desktop with this.** The Xfce session in the container is a real
  desktop with real applications, but what was done in it was done by scripts, and looked at
  in pictures. No GNOME or KDE, no real sound card, and nothing was heard.
- **Orca spoke, and nobody listened**: whether these voices are usable with a screen reader
  (the delay before each phrase, being cut off while typing) is not known. No other program
  that speaks through Speech Dispatcher was tried, besides `spd-say`.
- **Wayland is the weak side**, by the design of Wayland: no shortcut of the reader's own, and
  on GNOME probably no selection from the background either. **The global shortcuts portal
  that the plan names (KDE Plasma, GNOME 48 and later, Hyprland) is not implemented**: it
  cannot be tried without one of those desktops, and code for it that was never run against a
  real portal would only be code that compiles. What the plan calls the documented alternative
  is what there is: a shortcut of the desktop that runs `utts-reader --read-selection`.
- The plan asks for `spd-say -o utts` on a real machine before the module is called
  compatible. A container is not that: the module is called tested with Speech Dispatcher
  0.12 in a container, and no more.
- The package is for Ubuntu 24.04 on x86-64 with AVX2. No other distribution, no ARM, no
  repository, and it has not been published.
- CI runs all of it on `ubuntu-24.04` since 28 December 2026, in a virtual desktop like the
  container's.
- With only Kokoro in the folder the container was given, the three other models were not
  synthesized on Linux in this run; CI does that on `ubuntu-24.04` with the four.

## Phase 6 — macOS

**Everything in this phase was run on one machine, and it is not a Mac anybody uses**: the
`macos-15` runner of GitHub Actions (macOS 15.8.3 on an Apple processor, Xcode 16.4), on 28
December 2026. There is no Mac here. The runner has a desktop session, two sound outputs that
nobody listens to, and it gives the Accessibility permission to whatever the job starts, so no
permission was ever asked for. What follows was done by scripts and read in their output, in
the system's log and in one picture of the screen.

| Task | Status |
|---|---|
| Core and service | Done in CI: it builds with AppleClang 17, passes the three suites on `macos-15` (arm64) with real audio from the four models, and the service starts and synthesizes through the CLI and through REST |
| The reader | **Done in CI.** The `desktop` suite passes on the desktop of the runner: 84 test cases, 3138 assertions, with the four models and the Qt 6.8.3 of the Qt Project. Its macOS code: the system's hot keys, the selected text through the accessibility interface and through Command+C with the clipboard put back, commands from a second copy, starting with the session as a launch agent, and a floating player that does not take the keyboard |
| The application and its disk image | **Done in CI.** [scripts/package-macos.sh](scripts/package-macos.sh) makes `Universal TTS Reader.app` (the reader, the service, `utts`, the engine library, the parts of Qt the reader loads, the licenses) and a `.dmg` of 45 MB; [tests/macos/smoke-package.sh](tests/macos/smoke-package.sh) mounts the image, copies the application out and uses it |
| `AVSpeechSynthesisProviderAudioUnit` extension | **Done in CI.** The voices of the installed models are in the system's voice list and speak through the system's own speech: [tests/macos/smoke-voices.sh](tests/macos/smoke-voices.sh), below |
| Signing and notarization | **Done in CI, when a run is started by hand and asked to** (`sign_macos`). On 29 December 2026 a run of CI started by hand signed the application with a Developer ID certificate and the hardened runtime, with the application group `2FPJ5WXX2G.io.github.estebanstifli.utts`, and Apple notarized the disk image, which carries the stapled answer. Gatekeeper accepts the image and the application (`spctl`: "accepted, source=Notarized Developer ID"), and the two tests of this phase pass on the signed application: the 368 voices are listed and speak through the group of the team. Every other run signs ad hoc, which names nobody. The notarized image is published with release 0.1.1 as an experimental download. **Nobody has downloaded it with a browser and opened it on a Mac** |

**The voices in the system.** The application carries a speech synthesis provider extension
([platform/macos/voices/](platform/macos/voices/src/extension.mm)), which macOS runs in a
sandbox. The sandbox reaches no socket and starts no program, so the extension talks over XPC
to `utts-voices-relay` ([apps/voices-relay/](apps/voices-relay/main.cpp)), a small program that
launchd starts when the extension asks for it and that passes the protocol's frames on to the
service's ordinary socket, starting the service when it is not running. The reader gives
launchd that program the first time it is opened, and a check box in its settings takes it
away. The design and what it replaced are in [ARCHITECTURE.md](ARCHITECTURE.md) and in
[docs/research/macos-avspeech.md](docs/research/macos-avspeech.md).

What the test does, on the runner, with the real places of a user (`/Applications`,
`~/Library/Application Support`, `~/Library/LaunchAgents`), which on that machine are nobody's:

- The application is copied to `/Applications` and opened, on a system that has never seen it.
  Nothing else is done: the reader gives launchd its agent, macOS finds the extension, and the
  voices are in `say -v '?'` 6 to 7 seconds later (the runs of that day).
- `say -v '?'` lists **the 368 voices of the four models**, each matched to a voice of the
  service by its name and language.
- With the reader closed and the service stopped the voices stay listed, and listing them
  starts nothing. `say -v <voice> -o file` then starts the relay, which starts the service, and
  the file holds speech: one voice of each model, each file as long as what the service makes
  of the same sentence by itself (Kokoro 5.19 s against 5.21 s, KittenTTS 8.21 and 7.52,
  Phonon 4.91 and 4.93, Supertonic, whose 44 100 Hz are converted to the 24 000 Hz the
  extension hands over, 4.86 and 5.64; the figures are of the last run).
- The rate is followed: the sentence that takes 4.86 s takes 14.45 s at `say -r 90`, 1.97 s at
  270 and 0.88 s at 360.
- `say -v <voice>` without a file plays the sentence through the sound system of the runner,
  which has two output devices: the command returned 7 s later, for a sentence of 4.86 s.
  Nobody heard it.
- `utts-reader --system-voices off`, which does what the check box of the settings does, takes
  the agent away, and the voices left the system's list 1 to 2 s later. They stay away when
  the reader is closed and opened again. `--system-voices on` brought the 368 back within a
  second.

Found on the way:

- **macOS lists none of the voices that share a name.** Of the 368 voices 51 were listed at
  first: every one whose name was its own. Supertonic has the same ten voices in each of its 31
  languages, and Kokoro a Dora, an Alex and a Santa in more than one. A name that repeats now
  gets its language after it, as the system's own voices have: `UTTS Supertonic 3 (Q8) F1
  (English)`, `UTTS Kokoro 82M (Q8) Dora (Spanish (Spain))`.
- **The system asks for the voices the moment it learns of the extension**, which can be before
  the reader has given launchd the relay. The first version answered "none" then, and the
  system kept that answer. The extension now waits a few seconds for the relay the first time,
  asks the service again each time the system asks while the service runs, and gives no
  voices, without waiting, once they are turned off in the reader.
- **Opening the application anywhere makes macOS learn of its extension**, also a copy under
  test in a temporary folder. The package test tells macOS to forget its copy when it ends, and
  the voices test runs before it, on a system that has not seen the application.
- **A voice gets the rate as a percentage of its own, on a scale of macOS's**: `say -r 90`,
  `180`, `270` and `360` arrive as `<prosody rate="40.5%">`, `107.2%`, `236.8%` and `366.4%`.
  The extension applies the percentage as it comes, limited to between a quarter and four
  times the voice's rate.
- **The service is not given the application group's folder.** The first design had the service
  listen on a second socket there, where the sandbox can reach it. On macOS 15 a program that
  opens a group's folder without an entitlement of its developer's team has the user asked for
  permission, and a service started in the background has nobody to ask. The relay needs no
  folder and no entitlement, and the service is the same program on the three systems.
- **Two things wrote into the user's own folder that should not have**, found when the voices
  test, which refuses to run where that folder exists, ran after the other tests in the CI of
  the three systems. `scripts/smoke.sh` and `scripts/smoke.ps1` started a service that kept
  the token of the REST API there; they now give it a folder of the test. And on macOS the
  service kept its lock file there, also a service that a test starts with an endpoint and a
  configuration of its own; the lock is now in the user's temporary folder, where the socket
  is.
- For the reader: the system's hot keys need no permission; two programs are both given the
  same combination unless both ask for it exclusively; a typed function key is taken for a hot
  key only when its event carries the `fn` flag, which the tests set. A panel is kept from
  taking the keyboard by a method of the panel that Apple does not document, called only where
  it exists; without it a click on the floating player would bring the reader to the front.

Caveats of phase 6:

- **Nobody has used any of this on a Mac, and nobody has heard it.** The runner played
  `utts speak` and a system voice into its sound outputs to their end; that is all that is
  known about sound.
- **`say` is the only program that has spoken with the voices.** VoiceOver, Spoken Content, the
  voice list of System Settings and applications that speak through `AVSpeechSynthesizer` were
  not tried, and whether the voices are usable with a screen reader (the delay before each
  phrase, being cut off while typing) is not known.
- **One system: macOS 15.8.3 on an Apple processor.** The programs are built for macOS 13.3 and
  later and have run on nothing older or newer. There is no build for Intel processors. The
  engine runs on the processor: the Metal backend of audio.cpp is not built.
- **A downloaded copy was never opened.** Gatekeeper rejects the ad hoc signature of an ordinary
  build and accepts the notarized one (`spctl` says both on the runner), but the copies under
  test were never marked as downloaded, so what a person sees on the first opening is not
  known. An ad hoc signature is a different one in each build, so macOS will ask again for
  the Accessibility permission after an update; with the Developer ID it should not, which
  was not tried.
- **The Accessibility permission was never asked for**: the runner gives it. The reader's texts
  for a user who has not given it were not seen on a screen.
- The application group is `group.io.github.estebanstifli.utts` with an ad hoc signature and
  `2FPJ5WXX2G.io.github.estebanstifli.utts`, a group of the team, with the Developer ID
  (`package-macos.sh --app-group`). Both were run on the runner. A Mac that has had one kind of
  copy and then gets the other was not tried.
- The voices exist once the reader has been opened once, since it is the reader that gives
  launchd the relay. Throwing the application away leaves the agent's file in
  `~/Library/LaunchAgents`, pointing at a program that is gone; turning the voices off first,
  in the settings or with `utts-reader --system-voices off`, removes it.
- The markup a voice is given is followed in its rate, its volume and its pauses. Pitch is
  ignored, and there are no word marks: the engine gives no timings within a sentence.
- The wait before the first sound of a request is the service's: seconds, when the model has
  to be loaded first. It was not measured through the system's speech.
- The notarized disk image is published with release 0.1.1 as an experimental download, on 29 December 2026. It was built from a commit later
  than the tag of that release, which the notes of the release say. The one of release 0.1.2 is built from the commit of its tag.

## Phase 7 — Distribution

| Task | Status |
|---|---|
| CI | Done: build, tests and end-to-end test on the three platforms on every change, and on Windows the installer built, installed and removed. CI does not make releases: it cannot sign, see below |
| API documentation | Done in phase 1 |
| Windows installer | **Done**, with caveats: see below |
| Linux and macOS packages | A Debian package (phase 5) and a macOS disk image (phase 6) are built and tested, in a container and in CI. Neither is published; the macOS one cannot be until it is signed with a Developer ID and notarized |
| Code signing | **Done** for Windows: `package-windows.ps1 -Sign` |
| A published release, with its checksum | **Done**, for Windows, on 28 December 2026: 0.1.0, and 0.1.1 with the fix of the installer and the window to choose a voice. Its tag is the commit the installer was built from, which is before phases 5 and 6: the release has nothing of Linux, and of macOS a disk image added later. On 30 December 2026: 0.1.2, with the signed installer and the notarized disk image built from the commit of its tag. The Debian package is still not published |

The installer ([packaging/windows/](packaging/windows/installer.iss), built by
[scripts/package-windows.ps1](scripts/package-windows.ps1) with Inno Setup 6.7.4), as it was
checked. Everything below was run on Windows 10 22H2 with an installer of another name and
identity, into folders of the test's own, with no administrator rights. The same two test
scripts then passed on GitHub's `windows-2022` runner with the real installer, built there with
the portable engine; that job is already administrator, and what cannot stay inside the
test's folders was run there as well: the installation for all users, the system voices of
that copy and the installer's two tasks.

| Task | Status | Evidence |
|---|---|---|
| A package that does not depend on the build machine | Done | The script copies a fixed list of files and reads the import tables of the 20 executables and DLLs of the package: every DLL they load is in the package or is a signed part of Windows. It refuses an engine built for this processor only, or for a graphics card. 56 files, 71.5 MB; the installer is 35.9 MB |
| For one user, without administrator rights | Done | Installed, updated and removed with elevation forbidden to the process (`__COMPAT_LAYER=RunAsInvoker`) |
| The folder of the program and, apart from it, the folder of the models, on any drive | Done | Both chosen in the wizard and with `/DIR` and `/MODELSDIR`; names with spaces, ñ, é and Japanese letters; the models then moved from D: to C: by the installed copy |
| Choosing the models; Kokoro by default | Done | The page lists the four with size and license; the download is the service's own, with its checks. Kokoro and Phonon were downloaded by the installer (275 MB in 10 s), and both then spoke |
| The service tried once, and nothing left running | Done | After every installation and removal the test looks for processes of the installed copy |
| Update | Done | Over a running service of that copy: it is stopped, the files replaced, the models untouched |
| Signing | Done | `package-windows.ps1 -Sign`, with the author's code signing certificate (Certum, kept in its issuer's cloud service and reached through the certificate store) and a time from Certum's server on every signature: the 8 programs and DLLs built here, the uninstaller and the installer. Qt's libraries and Microsoft's runtime keep their publishers' signatures. With Windows PowerShell 5.1 and with PowerShell 7. A signed installer of the test identity, with the engine built for AVX2, passed the unattended test and the wizard's, which found the installed programs and the uninstaller signed by the same certificate and valid. The signed installer of the real identity was verified with `signtool verify` and **has not been run by anyone**. What SmartScreen says about it has not been seen |
| Removal | Done | Keeps models and settings unless asked; installing again finds the models, also when the settings were deleted; with `/DELETEMODELS /DELETESETTINGS` nothing is left in the three folders, in the Start menu or in Windows' list of programs |
| Other copies of the program are left alone | Done | Everything the installer asks goes through `utts --own` and `utts-reader --quit --own`; tried by hand from a second copy while the first one's service ran, and in the end-to-end tests |
| The wizard | Done, **by a script and not by a person** | Every page and message box walked on a hidden desktop, its texts checked and its picture looked at: welcome, licenses, folder, models folder, models, tasks, summary, progress of the download, end; the three questions of the uninstaller |
| A download that is skipped, or fails | Done | The wizard walked twice more, with the service given an address where nobody answers. *Skip the download* pressed while it was trying: the last page came 1.8 s later, with no model and no complaint. The download left to fail: the installer said that the model was not downloaded and that the reader's Models window goes on with it, and ended well. Both also in CI. A download that stops half way was not tried |
| The two tasks: desktop shortcut, start at sign-in | Done **in CI only** | The shortcut starts the installed reader; the entry in the registry is, letter for letter, the one the reader's own setting writes; the removal takes both away and leaves alone an entry that starts another copy. Nobody signed in to see the reader start. Never selected on the development machine: they write to the desktop and the registry of whoever runs the test |
| For all users (`/ALLUSERS`) | Done **in CI only** | On the runner: installed under `Program Files`, the reader in the Start menu of all users, with a models folder shared by all users, which the group of users can write to; no model downloaded and no service started on anybody's behalf by the installer; a user's service then downloaded a model into that folder and spoke; removed with nothing left. Never run on the development machine, where no administrator rights are asked for |
| The system voices of an installed copy | Done **in CI only** | From the installation for all users: `utts-sapi register` of the installed copy, and the end-to-end test of the voices run on the installed programs, where a 64-bit and a 32-bit application find them and speak with them. The program removed while its voices are registered takes them out of the system's list. The installer itself does not register them |
| Licenses in the package | Done, with one open question | A `licenses` folder with every notice, the source of eSpeak NG and Qt's own list of the third-party code in its libraries; a summary shown before installing. Whether Microsoft's runtime DLLs may go next to GPL programs is **not settled**: [LICENSES.md](LICENSES.md#the-visual-c-runtime-next-to-gpl-programs-an-open-question) |

Caveats of the installer:

- **One person has installed it the way a user would: its author**, on 28 December 2026, with
  the signed installer of 0.1.0 downloaded from the release, on another computer (thought to
  be Windows 11; not confirmed). SmartScreen did not warn. The installation ended with a false
  alarm, "the service that is running belongs to another copy of the program", and no model
  downloaded: see the next point. What the reader did there afterwards was not reported.
  Nobody else has installed it.
- **A bug of 0.1.0 that no test had caught, fixed in 0.1.1.** The service accepted connections
  before it had in place what `status` says of it, the folder of its program among that. A
  `utts --own` that asked in that instant, which is what the installer does right after it
  starts the service, took the service for another copy's. On the development machine and in
  CI the instant was too short to fall into; it was reproduced by starting the service at idle
  priority with every core busy (one start in four). The service now has that answer ready
  before it listens, and `utts --own` asks again when a service does not say where it is. No
  automated test catches the race itself: after the fix, eight starts under the same load gave
  no false alarm, and four of them gave no answer at all within a minute. The same message,
  without a folder, is also what an installer gets when the service of an older copy without
  `program_dir` is running, which is correct then.
- The tests on the development machine run a signed installer of another identity, built from
  the same files, and CI runs the real one unsigned.
- CI cannot make a release, because the key of the certificate is not a file that it could be
  given: versions 0.1.0 and 0.1.1 were built, signed and published from the author's machine.
- Not tried: a download that stops half way, or a computer with no network; the reader started
  by Windows at sign-in (the entry is checked, in CI, and nobody signed in); removal with the
  system voices registered by a user who is not an administrator, where the uninstaller asks
  and Windows then asks for an administrator; a computer without the Visual C++ runtime; a
  screen reader on the wizard.
- The installer does not register the system voices. An installation for all users puts the
  files where registering them is safe, and `utts-sapi register` is then run by hand. CI does
  that on every change; nobody has done it on a computer of their own.
- English only. No icon of its own: the wizard has Inno Setup's pictures.
- The engine writes its eSpeak NG data, 18 MB, into `%LOCALAPPDATA%\audio.cpp`, outside the
  folders the installer knows; removing the program leaves it.

## What is left to do

Written down on 27 December 2026, with the author of the project, so that none of it is lost.

**Before a release is published.**
- ~~Decide whether Microsoft's runtime DLLs stay in the installer.~~ Decided on 28 December
  2026: they stay, as in many free programs. The Free Software Foundation says they may not
  be distributed with a GPL program; the text of the GPL-3.0 does not say so. The alternative
  is to require Microsoft's redistributable package on the computer, which costs the
  installation without an administrator where it is missing. Both sides are in
  [LICENSES.md](LICENSES.md#the-visual-c-runtime-next-to-gpl-programs-an-open-question).
- ~~Sign the installer.~~ Done on 28 December 2026.
- Install it by hand on a clean Windows 10 and on Windows 11, start the reader from its
  shortcut, and try what the scripts did not: no network, signing in again with the autostart
  task ticked, removal with the system voices registered from an account that is not an
  administrator.
- ~~Publish the release, with the installer and its SHA-256.~~ Done: 0.1.0, 0.1.1 and 0.1.2. A release is made
  on the author's machine, where the certificate is: the steps are in [docs/building-windows.md](docs/building-windows.md), under
  *Signing, and making a release*.

**Listening.** The author has heard it once and found it good. Still to be listened to, one by
one and with a note of what was heard: each of the four models and a sample of their voices; the
languages, by people who speak them (Supertonic lists 31); an MP3 file; a SAPI voice in another
program; what the graphics card produces against what the processor does.

**Graphics cards.**
- The crash with ggml's CUDA graphs has not been reported to audio.cpp. The author will open the
  issue and may try to fix it; the trace and the figures are in
  [BENCHMARKS.md](BENCHMARKS.md#ggmls-cuda-graphs-are-turned-off).
- CUDA has been run on one card (RTX 3070), one driver, one version of CUDA, on Windows. Not on
  Linux, not on another card, and not in CI, which has none.
- Vulkan is built and packaged, and has run on the same one card: no card of AMD or Intel,
  which is what it is for, and not on Linux. The assertion of ggml's Vulkan backend with
  Inflect v2 has not been reported to audio.cpp. Metal has not been built.
- Why Kokoro keeps half a second before its first audio on the card has not been looked into.
- The CUDA libraries are not shipped: whether they may go into an installer is not established.

**Windows voices (SAPI 5).**
- ~~`utts-sapi register` for the whole machine has not been run on the author's computer.~~
  The author did it on 28 December 2026 and reports that it works. What it was tried with is
  to be written down.
- No third-party program is known to have been tried: NVDA, Narrator, Balabolka, Word and the
  rest of Office.

**The reader.**
- Its windows have not been used with a screen reader (NVDA, Narrator).
- The capture of the selection has not been tried in Word, Windows Terminal, Chrome, Firefox,
  VS Code or a PDF reader.
- The settings window has not been seen on a small screen.

**Systems.** Windows 11 has not been tried by the tests, nor a clean machine following the
README from start to finish, nor a real Mac, nor a Linux desktop with real hardware.

**Linux, by a person.** First in the container's desktop
(`scripts/docker/run-linux-desktop.sh`), which shows everything but the sound. Then on an
Ubuntu 24.04 with a screen and speakers, for what no container shows: hearing it, Wayland
(GNOME and KDE), the start with the session, working with Orca and the `utts` module,
PipeWire. Then push, see the Linux steps of CI run, and decide whether a release
carries the package.

**The installer, later.** Registering the system voices from it, for installations made for
all users. Its texts in other languages, Spanish first. An icon and pictures of its own.
Deleting the engine's eSpeak NG data on removal, once it is known that no other program of the
user shares it.

**Later phases.** macOS: a Mac to try it on, with VoiceOver and Spoken Content; signing with
a Developer ID and notarization, with an application group of the developer's team; the Metal
backend; Intel processors. Linux, later: other distributions and
ARM, a repository or a Flatpak, and the global shortcuts portal for Wayland, on a machine
with KDE Plasma or GNOME 48.

**Models.** Of the models listed since 0.1.2, the many nobody has loaded: above all the
large ones, of which none was tried (the largest that was is 1.2 GB, and the list goes to
34 GB). A way to say in the catalog what was found of a model on other machines. Smaller graph
arenas for KittenTTS and Phonon, as was done for Kokoro; keeping weights in RAM and uploading
them to the card on demand, which audio.cpp does not do and remains a proposal.

**Left for a later version, by the author's decision on 28 December 2026**, after an analysis
that changed no code. The first was done on 29 December 2026 in another way than was written
here, and of the second the part that reads with recordings
([above](#every-model-of-audiocpp-and-vulkan-for-version-012)); what is left of them: the
catalog is still a list made when the program is built, so a model published later waits for
the next version; and a window to record a voice or add one from a file, with the consent of
the person in it, and to hear it with each model.
- A second, "not verified" tier of the catalog, generated from audio.cpp's `model_specs/*.json`
  (175 families, 70 of them with a TTS task) for the families the engine library was built
  with, so that a model can be installed without the program knowing it beforehand. What the
  specs lack would be taken when a model is downloaded: sizes and SHA-256 from Hugging Face,
  with the revision pinned then, and the license from audio.cpp's table. A new family still
  needs a new engine library: that would become a component built by CI and updated apart from
  the program. Voices cannot be listed through the C API, only as the ids a spec gives.
- Voice cloning: voices of the user's own, a recording and its transcript, spoken by any
  installed model that takes a speaker reference (`audiocpp_request_set_voice_audio`, the
  `reference_text` option, `audiocpp_model_supports_speaker_reference`). VoxCPM2 (Apache-2.0,
  2.96 GB in Q8) before OmniVoice (CC-BY-NC, 1.35 GB). Neither has been run here; both are
  measured by audio.cpp on a graphics card only, so this goes with a package for CUDA.

## Known limitations

- Four models of the catalog were tried by this project. The others, more than two hundred
  since version 0.1.2, are listed as audio.cpp describes them, with a license nobody here
  reviewed: whether one works is found on the user's machine when it is installed, and how well
  it reads is not found at all.
- A family that takes no language is listed in every language its documentation names, in
  which one package may read badly: Gradium Phonon multilingual did, in French.
- A model that reads with recordings gets one voice for each recording and language: 119 for
  XTTS-v2 with the six that ship. With several models installed, `utts-sapi register` adds
  every voice of all of them: 368 with the four that were tried. `--language` and `--voice`
  choose.
- With a graphics card chosen, the first sentence of a model waits for its shaders, up to 14 s
  on the one card tried; and `engine_backends` names Vulkan wherever its library is present,
  even on a machine whose driver has none, where models then run on the processor.
- A client that uses OpenAI's voice names (`alloy`, `nova`...) gets Kokoro, the only model that
  has them.
- Downloads come from Hugging Face, one file at a time, and only for models of the catalog that
  ships with the program. On Linux and macOS they need the system's libcurl.
- MP3 is the only compressed format: constant bit rate, and no tags but the one that says a
  machine made the speech, in the files the reader and the command line save. `opus`, `aac` and
  `flac` are answered as WAV.
- That mark is metadata, which is lost when a file is converted or uploaded to most services;
  the sound itself carries no watermark. What the API, SAPI, Speech Dispatcher and the macOS
  voices deliver is not marked at all.
- A recording is added from the reader only, as a WAV file or from the microphone; no model
  checks whose voice it is, and the confirmation is a box its user ticks.
- The reader exists for Windows, for Linux and for macOS; on macOS it has only run on a CI
  runner. On Linux under Wayland it cannot
  take a system-wide shortcut: the desktop's keyboard settings run `utts-reader
  --read-selection` instead, and on GNOME the selection may not be readable from the
  background at all.
- On Linux the system voices need the package: the Speech Dispatcher of Ubuntu 24.04 only
  reads modules from a system folder.
- On macOS the system voices exist once the reader has been opened, and the application has to
  be signed: see the caveats of phase 6.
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
