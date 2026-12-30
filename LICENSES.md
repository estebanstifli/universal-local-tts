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
| [ggml](https://github.com/ggml-org/ggml) | Tensors and backends, inside audio.cpp | MIT | On Windows and Linux, libraries of their own beside the engine library (`ggml*.dll`, `libggml*.so`): one for each generation of processor and one for Vulkan, built from the same audio.cpp commit. Inside the engine library on macOS |
| [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) (with Vulkan-Hpp) and [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers), of the Khronos Group | Header files the Vulkan backend is compiled with | Apache-2.0 OR MIT, used as MIT; MIT | Parts of them are inside `ggml-vulkan`. On Windows they come from the LunarG Vulkan SDK 1.4.370.0, downloaded at build time by [scripts/install-vulkan-sdk.ps1](scripts/install-vulkan-sdk.ps1) and checked against a pinned SHA-256 and its signature; on Linux from the system's packages. The SDK's shader compiler, `glslc`, is used at build time and not distributed |
| The Vulkan loader (`vulkan-1.dll`, `libvulkan.so.1`) | What the Vulkan backend asks the system for | Apache-2.0 | **Not included.** On Windows it comes with the graphics driver; the Debian package recommends `libvulkan1`. Without it the engine runs on the processor |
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
| The recordings in [voices/](voices/) | What a model that clones a voice speaks with until the user adds a recording | This project's license | Six short recordings synthesized with Kokoro-82M (weights under Apache-2.0) by [scripts/make-reference-voices.py](scripts/make-reference-voices.py). **Nobody was recorded** |
| NVIDIA CUDA libraries (cuBLAS) | Only with an engine library built for CUDA | NVIDIA's license for the CUDA toolkit | **Not included.** Loaded from the user's own installation of the toolkit. Whether they may go into an installer has not been looked into |

The license texts of what is in `third_party/` are next to each header, and the build copies
them, with this project's own `LICENSE` and `NOTICE`, into a `licenses/` folder next to the
programs. audio.cpp brings in other dependencies of its own (cJSON, ggml, libyaml, lz4,
sentencepiece, utf8proc): their licenses are kept in
[packaging/licenses/audio.cpp/](packaging/licenses/audio.cpp/README.txt), copied from the
audio.cpp commit that its `COMMIT` file names, and the packaging script refuses an engine
library built from any other commit. The notice of the Khronos headers is in the folder
`vulkan-headers` there. The engine is built with every family of audio.cpp that synthesizes
speech, 68 at that commit; a look at what their code includes found no library beyond those
named here, and nobody has audited it family by family.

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
sentencepiece, utf8proc), with ggml in libraries of its own beside it, as there. The package
recommends `libvulkan1`, which the Vulkan backend needs, and does not depend on it.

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

The catalog has two kinds of entry. Four models were tried by this project, and their licenses
were read on each publisher's own page on 27 December 2026. The other 226 packages, of 67
families, are every model audio.cpp can speak with, listed since version 0.1.2 so that any of
them can be downloaded: their license is the one
[`docs/model_licenses.md`](https://github.com/0xShug0/audio.cpp/blob/main/docs/model_licenses.md)
of audio.cpp states (the verification dates are those of the upstream project), **which nobody
at this project has reviewed**, and the catalog says so in the notes of each. By that document,
149 of the 230 entries allow commercial use, 33 set conditions, 33 forbid it and 15 are unclear.

Status of the ones that were looked at here:

| Model | License of the weights | Commercial use | Status here |
|---|---|---|---|
| Kokoro-82M | Apache-2.0 | Yes | **In the catalog**, verified |
| Phonon 31M (English) | Apache-2.0 | Yes | **In the catalog**, verified |
| Phonon 40M (other languages and multilingual) | CC-BY-NC-4.0 | **No** | Listed, not tried; flagged as non-commercial |
| KittenTTS Mini 0.8 | Apache-2.0 | Yes | **In the catalog**, verified |
| KittenTTS 2 Mini | Apache-2.0 | Yes | Listed, not tried |
| KittenTTS 2 | Stellon Labs Community License | Conditional | Listed, not tried; not assessed |
| Pocket TTS | CC-BY-4.0 | Yes, with attribution | Listed, not tried; the license of each of its voices was not established |
| Supertonic 3 | BigScience OpenRAIL-M | Yes, with use restrictions that are passed on | **In the catalog**, verified; flagged as conditional, with the restrictions named and the license linked before the download |
| Piper (voices) | MIT for the model; the dataset of each voice varies | Doubtful depending on the voice | Listed, not tried, **flagged as unclear**: `en_US-lessac-medium`, the one voice audio.cpp packages, was trained on the Lessac recordings of the Blizzard Challenge 2013, which are [licensed for research purposes only](https://www.cstr.ed.ac.uk/projects/blizzard/2013/lessac_blizzard2013/license.html), and the catalog's notes say so. Until 0.1.1 it was left out for that reason |
| Qwen3-TTS | Apache-2.0 | Yes | Listed, not tried |
| OmniVoice | CC-BY-NC | **No** | Listed, not tried; flagged as non-commercial |
| Drama 3 (Fish Audio) | Fish Audio Community License v1.0 | Conditional (revenue threshold) | Listed, not tried; flagged as conditional |

Catalog rules:

1. A model is marked as `verified` only when its license is identified and real audio has been
   synthesized with it in the integration tests. Every other entry says, in its notes, that its
   license is as audio.cpp lists it and was not reviewed here, and the reader says that nobody
   at this project has tried the model.
2. The license and its restrictions are shown before downloading: in the reader's Models window
   and in the question it asks, and by `utts pull` and `utts models`.
3. Non-commercial or conditional licenses are flagged visibly; the program does not decide for
   the user whether their use complies with them.
4. Every file of a model is pinned in the catalog by commit, size and SHA-256, and the service
   installs nothing that does not match.
5. A model that clones a voice reads with a recording of the voice store. The recordings that
   come with the program were synthesized, and nobody was recorded. A recording of a person is
   added in the reader's *Recorded voices* window, at the microphone or from a file, and only
   after the person who adds it confirms that the voice is their own or that they have the
   permission of who speaks; the date of that confirmation is kept with the recording. See
   [the next section](#artificial-speech-copied-voices-and-the-european-ai-act).

## Artificial speech, copied voices and the European AI Act

This section says what the project understands of the rules on speech generated by a machine,
and what the programs do about them. Like the rest of this document it is not legal advice, and
it does not decide for anybody whether their use of the program is lawful.

### What this project is, and what it is not

Universal Local TTS runs text-to-speech models on the user's own computer. It **trains no model
and publishes none**: the models are made by others, listed in a catalog and downloaded by the
user from their publishers' repositories, each under its own license (see [Models](#models)).
The project runs no online service: the text that is read, the recordings of a voice and the
audio that is made stay on the computer, and nobody at the project sees them.

The models are artificial intelligence, and so is a program that generates speech with them,
whoever made the models. The project therefore treats the transparency rules of the European
AI Act ([Regulation (EU) 2024/1689](https://eur-lex.europa.eu/eli/reg/2024/1689/oj)) as rules
for the program too, and does not rely on being free software to stay out of them: Article 2(12)
leaves systems released under free licenses out of the Regulation, but not out of its
Article 50. Those rules have applied since 2 August 2026, and since 2 December 2026 also to
systems that were available before that date (the
[Commission's questions and answers on Article 50](https://digital-strategy.ec.europa.eu/en/faqs/transparency-obligations-under-article-50-ai-act)).

### What Article 50 asks, and what the programs do

| What the Regulation asks | Of whom | What is done here |
|---|---|---|
| Synthetic audio is **marked in a machine-readable format** and detectable as artificially generated (Article 50(2)) | Whoever provides the system | From version 0.1.2, every audio file the programs save is marked: the reader's *Save as audio* and `utts speak --out`, in WAV and in MP3. See [the mark](#the-mark-in-saved-audio-files) for what it is and where it ends |
| People are told that what they deal with is an AI system (Article 50(1)) | Whoever provides the system | The program holds no conversation: it reads aloud the text its user gives it. The reader says that its speech is artificial in *About* and in *Help > Artificial voices and the law*, and this document and the README say it of every program |
| A **deep fake** (audio that resembles an existing person and would falsely appear authentic) is disclosed as artificially generated (Article 50(4)) | Whoever uses the system, except for a purely personal, non-professional activity | This is the user's duty, and the program cannot do it for them. It tells them so where a voice is copied: in the *Recorded voices* window, in the window that records or adds a voice, and in *Help*. The project asks everybody to say so, whatever their use |

The models themselves are general-purpose or speech models of their publishers, and the duties
the Regulation puts on those who make models are theirs.

### The mark in saved audio files

A file saved by the programs says, in its own data, that the speech in it was generated by AI.
The mark has two forms, written by `core/src/audio/provenance.cpp`:

- an **XMP packet** whose `Iptc4xmpExt:DigitalSourceType` is
  `http://cv.iptc.org/newscodes/digitalsourcetype/trainedAlgorithmicMedia`, the term of the
  [IPTC vocabulary](https://cv.iptc.org/newscodes/digitalsourcetype/) for media made by a trained
  model, with the name and version of the program in `xmp:CreatorTool`. In a WAV file it is the
  chunk `_PMX`; in an MP3 file, a `PRIV` frame of the ID3 tag owned by `XMP`, which is where the
  XMP specification puts it;
- a **comment** that players and file managers show, "AI-generated: synthetic speech made by a
  text-to-speech model (*model*)": the `ICMT` entry of the WAV file's `INFO` list, and the `COMM`
  frame of the MP3 file's ID3 tag, which also carries the source type in a `TXXX` frame.

What the mark is not, said plainly:

- It is **metadata, not a watermark in the sound**. Converting the file to another format,
  editing it, or recording what a loudspeaker plays loses it. The Commission's
  [code of practice on the transparency of AI-generated content](https://digital-strategy.ec.europa.eu/en/policies/code-practice-ai-generated-content)
  describes marking in several layers; this is one of them, and the project has not signed the
  code. An imperceptible watermark is not implemented.
- **Speech that is only played carries no mark**: it is sound in a loudspeaker.
- **Audio handed to another program carries no mark**: the REST API, the IPC protocol and the
  SDK, the Windows system voices (SAPI), Speech Dispatcher and the macOS system voices deliver
  raw sound, and the program that receives it is the one that makes a file or a broadcast of
  it. Whoever builds on these interfaces is the provider of what they build, and marks its
  output; `utts/core/audio/provenance.h` is there to be used.
- Versions up to 0.1.1 saved files without the mark.

### Copying a voice

A model that clones voices can speak like the person in a recording. The rule of this project
is the one the law has everywhere in one form or another: **a voice is copied only with the
permission of the person it belongs to.**

- The six recordings that come with the program were synthesized with Kokoro: they are nobody's
  voice (`scripts/make-reference-voices.py`).
- The reader adds a recording only after its user ticks, each time and never ticked for them,
  "This is my own voice, or the person who speaks has given me permission to copy theirs". The
  moment of that confirmation is kept next to the recording, as `consent` in `<name>.json`.
- The program cannot check that the confirmation is true, or whose voice a file holds: the
  responsibility for a recording is that of the person who adds it. A file can also be put in
  the voice folder by hand (see [the voice folder](docs/configuration.md#the-voice-folder));
  the same rule holds for it.
- A recording is kept only in the user's folder on their computer. A person's voice is personal
  data, and a recording of somebody else is theirs to have deleted: *Recorded voices > Delete*
  removes it with everything kept about it.
- Besides the AI Act, imitating a person can breach their right to their own voice and image,
  data protection law, and criminal law when it is used to deceive. The licenses of some models
  forbid it as well.

**What the programs are not for:** making anybody believe that a real person said what they did
not say, or that a recording is authentic. Do not use them for that.

### The pictures of the reader

The icons of the reader's menus, toolbar and buttons (`apps/desktop/assets/icons`) were
generated with an AI image model on 29 December 2026, in the manner of the project's mascot,
and cropped and scaled for the program. They show objects and the mascot, and no person. They
are distributed with the code, under its license.
