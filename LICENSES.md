# Licenses

This document separates three things that must not be mixed up: the license of the project's
**code**, the licenses of what is **distributed along with it**, and the licenses of the
**models**, which are data that the user downloads separately.

This is not legal advice. It records what the licenses of each component say and the decisions
taken on the basis of them; before a public distribution it should be reviewed by someone with
legal training.

## Proposal: Apache-2.0 for the code, GPL-3.0-or-later for the binaries with eSpeak-ng

**Source code of the project: Apache-2.0.** Reasons:

- It is the license of audio.cpp, the engine on which everything depends. Using the same one
  avoids friction when proposing improvements to the upstream project.
- It grants a patent license, which is relevant in speech synthesis.
- It is compatible with everything that is linked: MIT (cpp-httplib, nlohmann/json, doctest,
  ggml), MIT-0 (miniaudio) and Qt under LGPL-3.0 with dynamic linking.
- It lets third parties integrate the SDK into applications under any license, including
  proprietary ones, which is what is expected of a system voice provider.
- It is compatible in one direction with the GPL-3.0: Apache-2.0 code can be part of a GPL-3.0
  work. That is exactly what is needed because of the next point.

**Binaries that include eSpeak-ng: GPL-3.0-or-later as a whole.** Kokoro (and other families)
phonemize with [eSpeak-ng](https://github.com/espeak-ng/espeak-ng), which is GPL-3.0-or-later and
is linked inside the engine library. The service loads that library, so `utts-service` plus
`audiocpp` plus eSpeak-ng form a combined work that can only be distributed under the terms of
the GPL-3.0-or-later. In practice:

- Every binary distribution includes the text of the GPL-3.0, the notices of all the components
  and the corresponding source code (or a written offer to provide it): this repository, the
  exact commit of audio.cpp and the eSpeak-ng sources with their patch. The engine build script
  already leaves `licenses/espeak-ng/` (license, source tarball and patch) next to the library.
- No additional restriction is added (no DRM, no usage clauses).
- The project is free of charge and has no monetization, so this does not conflict with any
  goal; it is a compliance obligation, not a problem.

**What the GPL does not pull in.** The clients do not link the engine: they talk to the service
over a local pipe or over HTTP. The SDK library (`utts_client`), the CLI, the SAPI DLL, the
Speech Dispatcher module and the macOS extension contain only the IPC client. An application
that links the SDK links Apache-2.0 code and communicates with a separate program, the same as
someone who talks to a GPL server over a socket. It is an intended consequence of the
architecture of a single process holding the models.

**Alternative ruled out for now.** Building the engine without eSpeak-ng would leave the binaries
under Apache-2.0, but Kokoro would keep only Chinese. It remains open for a GPL-free edition if a
permissively licensed phonemizer of equivalent quality appears.

## Components that are distributed

| Component | Use | License | How it is included |
|---|---|---|---|
| This project | Service, CLI, SDK, adapters | Apache-2.0 (proposal) | Own code |
| [audio.cpp](https://github.com/0xShug0/audio.cpp) | Inference engine | Apache-2.0 | Dynamic library built separately, unmodified |
| [ggml](https://github.com/ggml-org/ggml) | Tensors and backends, inside audio.cpp | MIT | Inside the engine library |
| [eSpeak-ng](https://github.com/espeak-ng/espeak-ng) 1.52.0 | Phonemization | **GPL-3.0-or-later** | Statically linked into the engine library; data in `espeak-ng-data.bin` |
| [cpp-httplib](https://github.com/yhirose/cpp-httplib) 0.72.0 | REST server | MIT | One header in `third_party/` |
| [nlohmann/json](https://github.com/nlohmann/json) 3.12.0 | JSON | MIT | Header in `third_party/` |
| [miniaudio](https://miniaud.io) 0.11.26 | Audio playback | MIT-0 or public domain | One header in `third_party/` |
| [doctest](https://github.com/doctest/doctest) 2.5.3 | Tests | MIT | Only in the test executables; not distributed |
| Qt 6 (phase 2) | Graphical interface | LGPL-3.0 | Dynamic linking, LGPL modules only (Core, Gui, Widgets, Network, Multimedia). GPL-only modules will be avoided |
| MSVC runtime and OpenMP | Compiler libraries | Microsoft redistributables | Visual C++ Redistributable installer |

The license texts of what is in `third_party/` are next to each header. audio.cpp brings in
other dependencies of its own; their list and their notices are taken from the upstream project
for each version that is packaged.

## Reference projects

No code has been copied from any of them so far. They are used as a design reference; if code is
adapted in later phases, the corresponding copyright notice will be kept.

| Project | License | What is taken |
|---|---|---|
| [Parrot](https://github.com/rishiskhare/parrot) | MIT (© 2026 Rishi Khare; © 2025 CJ Pais for Handy) | Ideas: short first chunk, capture of the selection with clipboard restoration, player that does not steal focus. See [docs/research/parrot.md](docs/research/parrot.md) |
| [VoiceGarden-SAPI](https://github.com/AACTools/VoiceGarden-SAPI) | MIT (© 2024 gexgd0419) | Structure of the SAPI 5 provider and of the voice registration. See [docs/research/windows-sapi.md](docs/research/windows-sapi.md) |
| [Speech Dispatcher](https://github.com/brailcom/speechd) | Server GPL-2.0-or-later; `libspeechd_module` and skeletons BSD-2 | The module protocol. The project's own module will be a separate process that talks to the server over a pipe |
| Apple documentation (AVSpeechSynthesisProviderAudioUnit) | — | Use of the public API |
| pipertts-sapi5-edition, kokoro-sapi5-edition, `sd_audiocpp`, eSpeak NG SAPI, RHVoice SAPI | GPL | **Studied only.** No code is copied from GPL projects into the Apache-2.0 parts |

## Models

The models are not part of the code or of the installer: they are downloaded at the user's
request and each one has its own license, which may be more restrictive than that of the
program. For each model the catalog stores the SPDX identifier, the license URL, whether it
allows commercial use and notes, and the service exposes it (`GET /api/models`, `utts models`).

Status according to
[`docs/model_licenses.md`](https://github.com/0xShug0/audio.cpp/blob/main/docs/model_licenses.md)
of audio.cpp (the verification dates are those of the upstream project) for the included model
and the candidates for later phases:

| Model | License of the weights | Commercial use | Status here |
|---|---|---|---|
| Kokoro-82M | Apache-2.0 | Yes | **In the catalog**, verified |
| Phonon 31M (English) | Apache-2.0 | Yes | Candidate |
| Phonon 40M (other languages and multilingual) | CC-BY-NC-4.0 | **No** | Candidate only with a non-commercial use notice |
| KittenTTS mini 0.8 and TTS2 mini | Apache-2.0 | Yes | Candidate |
| KittenTTS 2 | Stellon Labs Community License | Conditional | Pending assessment |
| Pocket TTS | CC-BY-4.0 | Yes, with attribution | Candidate; the attribution has to be shown |
| Supertonic 3 | BigScience OpenRAIL-M | Yes, with use restrictions that are passed on | Candidate; the restrictions have to be shown |
| Piper (voices) | MIT for the model; the dataset of each voice varies | Doubtful depending on the voice | Only voices with a clear data license |
| Qwen3-TTS | Apache-2.0 | Yes | Phase 4 |
| OmniVoice | CC-BY-NC | **No** | Phase 4, with notice |
| Drama 3 (Fish Audio) | Fish Audio Community License v1.0 | Conditional (revenue threshold) | Phase 4, with notice |

Catalog rules:

1. A model is marked as `verified` only when its license is identified and real audio has been
   synthesized with it in the integration tests.
2. The license and its restrictions are shown before downloading.
3. Non-commercial or conditional licenses are flagged visibly; the program does not decide for
   the user whether their use complies with them.
4. Voices cloned from reference audio are outside the current scope; when they are addressed,
   the consent of the person whose voice is cloned will be a requirement of the interface.
