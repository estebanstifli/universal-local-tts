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
| 4 Advanced management | **Done**, with caveats: model downloads, MP3, a catalog of four verified models, the service's settings changed from the reader, the command line and the API, and the four models on an NVIDIA graphics card, on one machine (see below) |
| 5 Linux | Started: core and service validated in WSL2 and in CI; nothing on the desktop side |
| 6 macOS | Started: core and service build and pass the tests in CI (arm64); nothing of the extension |
| 7 Distribution | Started: CI on the three platforms and API documentation; no installer and no packages |

**Automated tests, latest run:**

| Suite | What it covers | Windows 10 | Ubuntu 24.04 (WSL2) |
|---|---|---|---|
| `unit` | Text, audio (WAV and MP3), the catalog and the one that ships, configuration and settings changed while the service runs, model downloads from a test server, and the scheduler with a test engine | 105 test cases, 3125 assertions | same |
| `api` | Real IPC and REST servers, access rules, SDK, and the system's HTTP client against a server on the same machine | 95 test cases, 1294 or 1296 assertions (two are made only when a race goes one way) | same, and six runs in a row with every processor core kept busy |
| `integration` | Real audio.cpp with the four models of the catalog. Kokoro: 8 languages, speed, streaming, cancellation, unloading from memory. Supertonic: its 31 languages and ten voices. KittenTTS: its eight voices. Phonon. For each: speed, a long awkward paragraph, and changing from one model to another | 19 test cases, 1049 assertions on the processor; 1077 with the four models on the graphics card (`UTTS_TEST_BACKEND=cuda`, an engine library built with CUDA), where one more test checks that ggml's CUDA graphs stay off | same, on the processor |
| `desktop` | The reader application: settings, the service's settings, history, shortcuts, clipboard, capture of the selection, reading and exporting with the real service, and downloading a model from a server on the same machine | 82 test cases, 2937 assertions with the four models installed and the pictures of the windows drawn | — (Windows only) |
| `sapi` | The SAPI 5 engine driven through the system's own voice object, built for 64 and for 32 bits | 21 test cases, 169 assertions, each build | — (Windows only) |

The first three suites also pass on GitHub Actions, on `windows-2022`, `ubuntu-24.04` and
`macos-15` (arm64), with the engine built there and the four models downloaded by
`scripts/fetch_model.py --all`; `desktop` and `sapi` run there on `windows-2022`. After that an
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

## What is left to do

Written down on 27 December 2026, with the author of the project, so that none of it is lost.
Under way now: the Windows installer (phase 7), and a models folder that the user chooses.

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
- Vulkan and Metal have not been built. This machine has no Vulkan SDK.
- Why Kokoro keeps half a second before its first audio on the card has not been looked into.
- The CUDA libraries are not shipped: whether they may go into an installer is not established.

**Windows voices (SAPI 5).**
- `utts-sapi register` for the whole machine has not been run on the author's computer, by the
  author's decision; only the registration for one user and CI's throwaway machine.
- No third-party program has been tried: NVDA, Narrator, Balabolka, Word and the rest of Office.

**The reader.**
- Its windows have not been used with a screen reader (NVDA, Narrator).
- The capture of the selection has not been tried in Word, Windows Terminal, Chrome, Firefox,
  VS Code or a PDF reader.
- The settings window has not been seen on a small screen.

**Systems.** Windows 11 has not been tried, nor a clean machine following the README from start
to finish, nor a real Mac, nor a Linux desktop with real hardware.

**Later phases.** Linux: the Speech Dispatcher module and the reader's platform code (phase 5).
macOS: the speech synthesis extension, signing and notarization (phase 6). Packages for Linux
and macOS, and releases made from tags (phase 7).

**Models.** Pocket TTS, once the license of each of its voices is established; smaller graph
arenas for KittenTTS and Phonon, as was done for Kokoro; keeping weights in RAM and uploading
them to the card on demand, which audio.cpp does not do and remains a proposal.

## Known limitations

- The catalog has four models. Others that the engine can run are not offered until each has
  been tried here and its license is clear; Pocket TTS is the next candidate, once the license
  of each of its voices is established.
- With several models installed, `utts-sapi register` adds every voice of all of them: 368 with
  the four. `--language` and `--voice` choose.
- A client that uses OpenAI's voice names (`alloy`, `nova`...) gets Kokoro, the only model that
  has them.
- Downloads come from Hugging Face, one file at a time, and only for models of the catalog that
  ships with the program. On Linux and macOS they need the system's libcurl.
- MP3 is the only compressed format: constant bit rate, no tags. `opus`, `aac` and `flac` are
  answered as WAV.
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
