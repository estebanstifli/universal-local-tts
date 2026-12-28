# Licenses

This document separates three things that must not be mixed up: the license of the project's
**code**, the licenses of what is **distributed along with it**, and the licenses of the
**models**, which are data that the user downloads separately.

This is not legal advice. It records what the licenses of each component say and the decisions
taken on the basis of them; before a public distribution it should be reviewed by someone with
legal training.

## Apache-2.0 for the code, GPL-3.0-or-later for the binaries with eSpeak-ng

**Source code of the project: Apache-2.0.** Reasons:

- It is the license of audio.cpp, the engine on which everything depends. Using the same one
  avoids friction when proposing improvements to the upstream project.
- It grants a patent license, which is relevant in speech synthesis.
- It is compatible with everything that is linked: MIT (cpp-httplib, nlohmann/json, doctest,
  ggml), MIT-0 (miniaudio), LAME under the LGPL-2.0-or-later and Qt under LGPL-3.0 with dynamic
  linking.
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
over a local pipe or over HTTP. The SDK library (`utts_client`), the CLI, the reader
(`utts-reader`), the SAPI DLLs, the Speech Dispatcher module, the macOS voice extension and
its relay contain only the IPC client. An application
that links the SDK links Apache-2.0 code and communicates with a separate program, the same as
someone who talks to a GPL server over a socket. It is an intended consequence of the
architecture of a single process holding the models.

**Alternative ruled out for now.** Building the engine without eSpeak-ng would leave the binaries
under Apache-2.0, but Kokoro would keep only Chinese. It remains open for a GPL-free edition if a
permissively licensed phonemizer of equivalent quality appears.

## Components that are distributed

| Component | Use | License | How it is included |
|---|---|---|---|
| This project | Service, CLI, SDK, reader, SAPI engine, Speech Dispatcher module, macOS voice extension and its relay | Apache-2.0 ([LICENSE](LICENSE)) | Own code |
| [audio.cpp](https://github.com/0xShug0/audio.cpp) | Inference engine | Apache-2.0 | Dynamic library built separately, unmodified |
| [ggml](https://github.com/ggml-org/ggml) | Tensors and backends, inside audio.cpp | MIT | Inside the engine library |
| [eSpeak-ng](https://github.com/espeak-ng/espeak-ng) 1.52.0 | Phonemization | **GPL-3.0-or-later** | Statically linked into the engine library; data in `espeak-ng-data.bin` |
| [cpp-httplib](https://github.com/yhirose/cpp-httplib) 0.72.0 | REST server | MIT | One header in `third_party/` |
| [nlohmann/json](https://github.com/nlohmann/json) 3.12.0 | JSON | MIT | Header in `third_party/` |
| [miniaudio](https://miniaud.io) 0.11.26 | Audio playback | MIT-0 or public domain | One header in `third_party/` |
| [LAME](https://lame.sourceforge.io) 3.100 | MP3 encoding | **LGPL-2.0-or-later** | Encoder library in `third_party/lame`, unmodified, linked statically into the service, the CLI and the reader. See below |
| [doctest](https://github.com/doctest/doctest) 2.5.3 | Tests | MIT | Only in the test executables; not distributed |
| [Qt](https://www.qt.io) 6.8.3: Core, Gui, Widgets, Sql; on macOS also Network and DBus, which those ask for | The reader's interface and its history | LGPL-3.0 | Dynamic linking, libraries from the Qt Project's servers, in the Windows installer and in the macOS application. See below |
| SQLite, inside Qt's `qsqlite` plugin | The reader's history | Public domain | Inside the Qt plugin |
| Microsoft Visual C++ runtime and OpenMP runtime | Compiler libraries | Microsoft's terms for redistributable code; **not free software** | In the Windows installer, as DLLs next to the programs. **An open question:** see [below](#the-visual-c-runtime-next-to-gpl-programs-an-open-question) |
| [Inno Setup](https://jrsoftware.org/isinfo.php) 6.7.4 | Builds the Windows installer; the installer and the uninstaller are its code | Inno Setup License (permissive) | Downloaded at build time by [scripts/install-innosetup.ps1](scripts/install-innosetup.ps1), checked against a pinned SHA-256 and its signature |
| NVIDIA CUDA libraries (cuBLAS) | Only with an engine library built for CUDA | NVIDIA's license for the CUDA toolkit | **Not included.** Loaded from the user's own installation of the toolkit. Whether they may go into an installer has not been looked into |

The license texts of what is in `third_party/` are next to each header, and the build copies
them, with this project's own `LICENSE` and `NOTICE`, into a `licenses/` folder next to the
programs. audio.cpp brings in other dependencies of its own (cJSON, ggml, libyaml, lz4,
sentencepiece, utf8proc): their licenses are kept in
[packaging/licenses/audio.cpp/](packaging/licenses/audio.cpp/README.txt), copied from the
audio.cpp commit that its `COMMIT` file names, and the packaging script refuses an engine
library built from any other commit.

### What the Windows installer carries

[scripts/package-windows.ps1](scripts/package-windows.ps1) puts a `licenses` folder into the
package, and refuses to build an installer in which a piece of it is missing:

- This project's `LICENSE` and `NOTICE`, and the licenses of cpp-httplib, nlohmann/json,
  miniaudio and LAME, as the build leaves them.
- `licenses\espeak-ng`: the GPL-3.0, the source archive of eSpeak NG 1.52.0 that the engine
  was built from and the patch applied to it, as the engine build leaves them. The source goes
  with the binary; there is no written offer to rely on.
- `licenses\audio.cpp`: its license and those of the libraries built into it.
- `licenses\qt`: the LGPL-3.0, a note that says which libraries are Qt's, that they are
  unmodified and replaceable and where their source is, and `qtbase-6.8.3.spdx`, the Qt
  Project's own list of the third-party code inside its libraries with the copyright and the
  license of each piece, taken from the Qt installation the reader was built with.
- `licenses\msvc-runtime` and `licenses\inno-setup`: notes on Microsoft's runtime and on
  the installer itself, with Inno Setup's license.
- `licenses\README.txt`, a summary of all of it in plain words
  ([packaging/windows/license-notice.txt](packaging/windows/license-notice.txt)). The installer
  shows it on its second page, before anything is installed: it says that the package as a
  whole is under the GPL-3.0-or-later, where the source is, and that the models are not part
  of the package and have licenses of their own.

The installer does not ask anybody to accept anything: the GPL does not require acceptance to
receive or run a program, and the models' licenses are shown where a model is chosen.

**Not done:** the full texts of the licenses of the third-party code inside Qt are not
reproduced one by one; Qt's document names them by their SPDX identifiers.

### The Visual C++ runtime next to GPL programs: an open question

The programs are built with Microsoft's compiler and need its runtime libraries
(`vcruntime140.dll`, `msvcp140.dll` and their companions, and `vcomp140.dll` for OpenMP). The
installer carries them and puts them in the program's folder, taken unmodified from the
redistributable files of the Visual Studio that built the programs. That is what lets the
program be installed without administrator rights and run with the runtime it was tested with,
whatever the computer has; Microsoft's terms allow it for programs built with Visual Studio.

Those libraries are not free software, and `utts-service.exe` with `audiocpp.dll` is a work
under the GPL-3.0-or-later. Two things are true at the same time, and they pull apart:

- The GPL-3.0 leaves "System Libraries" out of the source that has to be provided, and its
  definition (section 1) covers the libraries that come with "a compiler used to produce the
  work". The text of version 3 sets no condition about whether such a library travels with
  the program. Free programs that ship these DLLs in their Windows packages are common.
- The Free Software Foundation, which wrote the license, says otherwise in its
  [FAQ](https://www.gnu.org/licenses/gpl-faq.html#WindowsRuntimeAndGPL), about exactly this
  case: linking to the Visual C++ runtime is fine, but "You may not distribute these libraries
  in compiled DLL form with the program", because by its reading they stop being System
  Libraries once they are distributed with it. (Read on 27 December 2026.)

The copyright holders whose reading matters are those of eSpeak NG. **The author of the project
decided on 28 December 2026 to keep the DLLs in the installer**, as many free programs do, and
version 0.1.0 was published that way; the question itself stays open. The alternative that
leaves no doubt is to take the DLLs out of the package and have the installer require
Microsoft's own redistributable package on the computer: the user installs it once, with
administrator rights, when it is missing or older than the compiler that built the programs.
It costs the installation without an administrator on such computers. It is not implemented.

### LAME, for MP3

MP3 output (the reader's "Save as audio", `utts speak -o file.mp3` and `response_format: mp3` in
the REST API) is encoded by [LAME](https://lame.sourceforge.io) 3.100.

- **What is included.** The encoder library only (`libmp3lame`), as plain C: no decoder, no
  assembly, no command-line program. The files are taken unchanged from `lame-3.100.tar.gz`
  (SHA-256 `ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e`);
  [third_party/lame/UTTS-README.txt](third_party/lame/UTTS-README.txt) lists them and says which
  two files were written for this project (the configuration header and that note).
- **License.** GNU Library General Public License, version 2 or later
  ([third_party/lame/COPYING](third_party/lame/COPYING)). The library is linked statically. What
  the LGPL asks for in that case is that the recipient can relink the program with a modified
  version of the library: the complete source code of this project and its build scripts are
  public, so anyone can change the files in `third_party/lame` and build again. A binary
  distribution carries the license text (`licenses/lame/`) and says where the source is.
- **Who contains it.** `utts-service`, `utts` and `utts-reader`. The client library
  (`utts_client`), the SDK and the SAPI DLLs do not: an application that links the SDK takes on
  no LGPL obligation. The encoder is in a library of its own (`utts_mp3`) for that reason.
- **Patents.** The patents on MP3 that were enforced through the Fraunhofer/Technicolor
  licensing program expired, and the program was closed in April 2017. This is the generally
  reported state of things and not a legal opinion.

### Qt in the reader

Only `utts-reader` uses Qt. The service, the CLI, the SDK and the SAPI DLLs do not.

- **What is shipped.** `Qt6Core.dll`, `Qt6Gui.dll`, `Qt6Widgets.dll`, `Qt6Sql.dll` and two
  plugins, `platforms/qwindows.dll` and `sqldrivers/qsqlite.dll`. Nothing else is deployed: no
  network, multimedia, QML or WebEngine module. The four modules are offered by the Qt Project
  under the LGPL-3.0; none of them is GPL-only.
- **How.** The libraries are linked dynamically and are used unmodified, as downloaded from the
  Qt Project's servers ([scripts/install-qt.ps1](scripts/install-qt.ps1)). Anyone can replace
  them in the installation directory with a build of their own, which is what the LGPL asks for.
- **What a binary distribution has to carry.** The texts of the LGPL-3.0 and of the GPL-3.0, a
  notice that the program uses Qt, where to get the source code of the Qt version that is
  shipped, and the notices of the third-party code inside those Qt libraries. Qt lists that code
  for each module in its documentation and in the `sbom/` directory of its installation. The
  Windows installer carries all of these; see
  [What the Windows installer carries](#what-the-windows-installer-carries) for how, and for
  what is left.
- **aqtinstall** (MIT) is the tool that downloads Qt. It is used at build time, in a Python
  environment of its own, and is not distributed.

### What the macOS application carries

[scripts/package-macos.sh](scripts/package-macos.sh) puts the same notices into
`Contents/Resources/licenses` of the application, the disk image has a link to that folder
next to the application, and the script refuses to make a package in which a piece is missing:
this project's license, those of cpp-httplib, nlohmann/json, miniaudio and LAME,
`licenses/espeak-ng` with the GPL-3.0 and the source archive of eSpeak NG as it was built,
`licenses/audio.cpp`, `licenses/qt`, and `licenses/README.txt`
([packaging/macos/license-notice.txt](packaging/macos/license-notice.txt)), which says that the
programs of the package, taken together, are under the GPL-3.0-or-later and that the models are
not part of it.

**Qt is in the application**, as on Windows and unlike on Linux: the frameworks QtCore, QtGui,
QtWidgets, QtSql, QtNetwork and QtDBus and the plugins `libqcocoa` and `libqsqlite`, from the
Qt Project's servers ([scripts/install-qt.sh](scripts/install-qt.sh)), linked dynamically.
Two things are done to them, and the notice in `licenses/qt`
([packaging/macos/qt-notice.txt](packaging/macos/qt-notice.txt)) says so: the Qt Project's
files are for Intel and Apple processors at once, and the package holds the part for the
processor it is for, taken out with `lipo` and otherwise unchanged, without the header files;
and they are signed again, as every program in an application has to be. The notice says how
to put a build of one's own in their place and sign the application again without a
certificate. `licenses/qt` also holds the LGPL-3.0 and `qtbase-6.8.3.spdx`, as in the Windows
installer, with the same thing not done: the texts of the licenses of the third-party code
inside Qt are named there, not reproduced.

Nothing of Apple's is in the application: the programs use the C++ library and the frameworks
of the system. The voice extension and its relay contain only this project's code and the IPC
client.

## Reference projects

No code has been copied from any of them so far. They are used as a design reference; if code is
adapted in later phases, the corresponding copyright notice will be kept.

### What the Debian package carries

[scripts/package-linux.sh](scripts/package-linux.sh) puts the same notices into
`/usr/lib/universal-local-tts/licenses`, with a link to them from
`/usr/share/doc/universal-local-tts`, and refuses to build a package in which a piece is
missing: this project's license, those of cpp-httplib, nlohmann/json, miniaudio and LAME,
`licenses/espeak-ng` with the GPL-3.0 and the source archive of eSpeak NG as it was built,
`licenses/audio.cpp`, and `licenses/README.txt`
([packaging/linux/license-notice.txt](packaging/linux/license-notice.txt)), which says that the
package as a whole is under the GPL-3.0-or-later and that the models are not part of it.

**Qt, the X libraries and the C and C++ runtimes are not in the package.** The programs use
the ones the system's own packages install, which the package names as dependencies; so there
is no Qt notice, and nothing like the question of Microsoft's runtime arises on Linux. The
engine library bundles the same libraries as on Windows (ggml, cJSON, libyaml, lz4,
sentencepiece, utf8proc).

| Project | License | What is taken |
|---|---|---|
| [Parrot](https://github.com/rishiskhare/parrot) | MIT (© 2026 Rishi Khare; © 2025 CJ Pais for Handy) | Ideas: short first chunk, capture of the selection with clipboard restoration, player that does not steal focus. See [docs/research/parrot.md](docs/research/parrot.md) |
| [VoiceGarden-SAPI](https://github.com/AACTools/VoiceGarden-SAPI) | MIT (© 2024 gexgd0419) | Structure of the SAPI 5 provider and of the voice registration. See [docs/research/windows-sapi.md](docs/research/windows-sapi.md) |
| [Speech Dispatcher](https://github.com/brailcom/speechd) | Server GPL-2.0-or-later; `libspeechd_module` and skeletons BSD-2 | The module protocol. The project's own module, `sd_utts`, is a separate process that talks to the server over a pipe; it is written against the protocol and contains and links none of Speech Dispatcher's code |
| Apple documentation (AVSpeechSynthesisProviderAudioUnit) and its sample speech synthesizer | The sample is under Apple's sample code license | Use of the public API, and the keys of the extension's `Info.plist`. The extension is written here, in Objective-C++; none of the sample's code is in it |
| [guidepup/voiceover](https://github.com/guidepup/voiceover), piper-app-apple, espeak-ng-ios-app, kokoro-tts-macos | MIT; GPL-3.0 | **Studied only**: how a provider extension is registered and tested in CI. See [docs/research/macos-avspeech.md](docs/research/macos-avspeech.md) |
| pipertts-sapi5-edition, kokoro-sapi5-edition, `sd_audiocpp`, eSpeak NG SAPI, RHVoice SAPI | GPL | **Studied only.** No code is copied from GPL projects into the Apache-2.0 parts |

## Models

The models are not part of the code or of the installer: they are downloaded at the user's
request and each one has its own license, which may be more restrictive than that of the
program. For each model the catalog stores the SPDX identifier, the license URL, whether it
allows commercial use and notes, and the service exposes it (`GET /api/models`, `utts models`).

Status according to
[`docs/model_licenses.md`](https://github.com/0xShug0/audio.cpp/blob/main/docs/model_licenses.md)
of audio.cpp (the verification dates are those of the upstream project), and for the models in
the catalog also according to the license each publisher states on its own page, read on
27 December 2026:

| Model | License of the weights | Commercial use | Status here |
|---|---|---|---|
| Kokoro-82M | Apache-2.0 | Yes | **In the catalog**, verified |
| Phonon 31M (English) | Apache-2.0 | Yes | **In the catalog**, verified |
| Phonon 40M (other languages and multilingual) | CC-BY-NC-4.0 | **No** | Candidate only with a non-commercial use notice |
| KittenTTS Mini 0.8 | Apache-2.0 | Yes | **In the catalog**, verified |
| KittenTTS 2 Mini | Apache-2.0 | Yes | Candidate |
| KittenTTS 2 | Stellon Labs Community License | Conditional | Pending assessment |
| Pocket TTS | CC-BY-4.0 | Yes, with attribution | Candidate; the attribution has to be shown, and the license of each voice has to be established first |
| Supertonic 3 | BigScience OpenRAIL-M | Yes, with use restrictions that are passed on | **In the catalog**, verified; flagged as conditional, with the restrictions named and the license linked before the download |
| Piper (voices) | MIT for the model; the dataset of each voice varies | Doubtful depending on the voice | Only voices with a clear data license. **Left out:** `en_US-lessac-medium`, the one voice audio.cpp packages, was trained on the Lessac recordings of the Blizzard Challenge 2013, which are [licensed for research purposes only](https://www.cstr.ed.ac.uk/projects/blizzard/2013/lessac_blizzard2013/license.html) |
| Qwen3-TTS | Apache-2.0 | Yes | Phase 4 |
| OmniVoice | CC-BY-NC | **No** | Phase 4, with notice |
| Drama 3 (Fish Audio) | Fish Audio Community License v1.0 | Conditional (revenue threshold) | Phase 4, with notice |

Catalog rules:

1. A model is marked as `verified` only when its license is identified and real audio has been
   synthesized with it in the integration tests.
2. The license and its restrictions are shown before downloading: in the reader's Models window
   and in the question it asks, and by `utts pull` and `utts models`.
3. Non-commercial or conditional licenses are flagged visibly; the program does not decide for
   the user whether their use complies with them.
4. Every file of a model is pinned in the catalog by commit, size and SHA-256, and the service
   installs nothing that does not match.
5. Voices cloned from reference audio are outside the current scope; when they are addressed,
   the consent of the person whose voice is cloned will be a requirement of the interface.
