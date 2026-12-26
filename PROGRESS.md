# Progress

Actual state of the project as of 26 December 2026. Each task carries the evidence that backs it;
"done" means that it was run and the result was checked, not that the code compiles. The tasks
and their criteria are in [PLAN.md](PLAN.md).

## Summary

| Phase | Status |
|---|---|
| 0 Research | **Done** |
| 1 Engine MVP: service, CLI, REST, SDK | **Done**, with two caveats (see below) |
| 2 Universal reader on Windows (Qt) | Not started |
| 3 SAPI 5 | Not started |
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

The three suites also pass on GitHub Actions, on `windows-2022`, `ubuntu-24.04` and `macos-15`
(arm64), with the engine built there and the model downloaded by `scripts/fetch_model.py`. After
that an end-to-end test is run with the real service: `scripts/smoke.ps1` and
`scripts/smoke.sh` ([workflow](.github/workflows/ci.yml), commit `b30626e`).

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

## Acceptance criteria for the Windows MVP

| Criterion | Status |
|---|---|
| C++ application built and working | ✅ |
| Real audio through audio.cpp | ✅ |
| Streaming playback | 🟡 the audio arrives and is delivered to the device chunk by chunk; listening to it is still pending |
| Reading text selected in another application | ❌ phase 2 |
| OpenAI-compatible REST API | ✅ with the documented differences (no MP3) |
| One voice registered in SAPI 5 | ❌ phase 3 |
| Audio from PowerShell with that voice | ❌ phase 3 (PowerShell over REST does work) |
| One shared instance of the model | ✅ |
| Cancellation | ✅ immediate for the client; the engine finishes the chunk in progress |
| Unloading and releasing models | ✅ from 1.8 GiB committed to less than 100 MiB |
| Offline operation | 🟡 the service code makes no network requests and only listens on loopback; no test has been done with the network disconnected |
| Automated tests | ✅ |
| Reproducible documentation | 🟡 the README steps were run separately; nobody has followed them from start to finish on a clean machine |

**The Windows MVP is not complete:** the selected-text reader and the SAPI 5 voice are missing.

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

1. Listen to the result: it is the only phase 1 check that a machine cannot do.
2. Phase 3, SAPI 5: it is what turns the service into system voices and it does not depend on Qt.
3. Downloads from the service and more lightweight models (phase 4).
4. Phase 2, the Qt application, which requires installing Qt 6.
5. A build with CUDA to measure the RTX 3070.

## Known limitations

- No MP3 or other compressed formats.
- The engine library is built for the local CPU by default and is not redistributable that way.
- Cancellation does not interrupt the inference in progress: audio.cpp does not allow it. With
  chunks of 240 characters the engine can stay busy for up to about 7 s on this machine.
- No word events: the engine does not give per-word timings. Only chunk boundaries.
- Kokoro's Japanese voices are excluded.
- Silence trimming is tuned with Kokoro; with another model it will have to be reviewed.
- On a machine that runs close to real time, streaming reading stutters: the scheduler keeps the
  chunks small and each one pays the fixed cost of a call to the engine.
