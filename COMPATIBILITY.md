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
| Ubuntu 24.04 x64 **in a Docker container** (g++ 13.3, Qt 6.4.2) | ✅ with the reader | ✅ | ✅ Kokoro only: the other three models were not in the folder given to the tests | ✅ CLI and SDK from the installed package | ⬜ nothing was heard: `utts speak` played 2.9 s of sound, peak 0.48, into a PulseAudio sink that plays nowhere, which was recorded |
| Linux on real hardware, with a desktop | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| Windows Server 2022 x64 **in CI** (MSVC 19.44) | ✅ | ✅ | ✅ | ✅ CLI and REST | — |
| Ubuntu 24.04 x64 **in CI** (GCC 13.3) | ✅ | ✅ | ✅ | ✅ CLI and REST | — |
| macOS 15.8.3 arm64 **in CI** (AppleClang 17, Qt 6.8.3) | ✅ with the reader, the voice extension and the application | ✅ | ✅ | ✅ CLI and REST, and the CLI from the application copied out of its disk image | ⬜ nobody listened: `utts speak` and `say` with one of the voices played to their end into the sound outputs of the runner |
| macOS on a Mac somebody uses | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| macOS 13 and 14 (the programs are built for 13.3 and later), macOS 26 | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| macOS on Intel processors | ❌ not built | — | — | — | — |

Notes:

- There is a single test machine: Ryzen 9 3900XT, 32 GB, Windows 10 Home. Linux was tested in
  WSL2 on that same machine, which validates the compiler, the standard library, Unix sockets
  and the engine, but **not** a Linux desktop, PipeWire or PulseAudio. The container (Docker
  Desktop on the same machine, 28 December 2026) adds the Qt of Ubuntu, an X server that draws
  nowhere, a real PulseAudio and a real Speech Dispatcher, and the installation of the package
  as root; it is still not a desktop anybody sat at. PipeWire was not run.
- "In CI" means the GitHub Actions runners, which on every change build the engine, download
  the four models, pass the three suites and run the end-to-end test (`scripts/smoke.ps1` and
  `scripts/smoke.sh`). How many tests there are in each suite is in
  [PROGRESS.md](PROGRESS.md).
- **macOS has only been run on that runner**, a virtual machine with a desktop session that
  nobody looks at, which gives the Accessibility permission to whatever the job starts. Nobody
  has used the program on a Mac or heard audio on one. The first run revealed that on macOS
  the private memory of the process was not being measured; it is fixed and verified in the
  following runs. On that runner the job also builds the reader, the voice extension and the
  application with its disk image, and runs the tests described under
  [the macOS application](#the-macos-application) and [the macOS voices](#macos).
- On Windows the CI job also builds the desktop application with Qt 6.8.3 and the SAPI 5 engine
  for 64 and for 32 bits, runs their tests, and registers the voices in the system's list to
  speak through them from PowerShell (the runner is a throwaway machine on which the job is
  already administrator).
- "End-to-end service" means: starting `utts-service`, synthesizing with `utts` and over REST,
  checking that a foreign `Origin` and a management call without a token are rejected, checking
  that a second instance refuses to start and that `utts --own` tells the service of its own
  folder from another copy's, unloading the model and stopping the service. On the two local
  machines it was also done with the SDK example.

## Installation

### The Windows installer

Built with Inno Setup 6.7.4 by `scripts/package-windows.ps1`. On the development machine it was
always an installer with another name and identity (`-TestFlavor`), installed into folders of
the test's own, with the settings there too and a service on its own endpoint and port; the
copy of the program that the machine's user runs was not touched. No administrator rights were
asked for there at any point. What an installation for one user puts outside those folders,
the shortcut in the Start menu and the entry in Windows' list of programs, was checked and was
gone after the removal. The tests refuse to start where the installer's own product is already
installed.

| What | Windows 10 22H2 (development machine) | Windows Server 2022 **in CI** |
|---|---|---|
| Signing, `package-windows.ps1 -Sign`: the programs built here, the uninstaller and the installer, each signature with a time on it | ✅ with Windows PowerShell 5.1 and with PowerShell 7.6, with a certificate issued by Certum. Windows calls every signature valid | ⬜ CI has no certificate, and builds the installer unsigned |
| A signed installer, installed: the programs and the uninstaller it leaves are signed by the same certificate, and everything else works as with an unsigned one | ✅ of the test identity, with the engine built for AVX2: the unattended test and the wizard's, both shells | ⬜ |
| The signed installer of a release, run by a person; what Windows SmartScreen says about it | ⬜ verified with `signtool verify`; not run by the tests. **By its author, on another computer** (thought to be Windows 11, not confirmed), 0.1.0 downloaded from the release: SmartScreen did not warn; the installation ended with a false "another copy" alarm and no model downloaded, a bug of 0.1.0 fixed in 0.1.1 | ⬜ |
| Building: the staging folder, the check of every imported DLL, the installer | ✅ with Windows PowerShell 5.1 and with PowerShell 7.6; the two give the same installer, byte for byte | ✅ with PowerShell 7 |
| Unattended, for one user: install into folders with spaces, ñ, é and Japanese letters; a model downloaded; the installed copy speaks; the shortcut in the Start menu starts the installed reader; nothing left running | ✅ | ✅ |
| The models moved to another folder, and to another drive (D: to C:), by the installed copy | ✅ | ✅ D: to C: |
| Update over a running service of that copy: stopped, files replaced, models as they were | ✅ | ✅ |
| Removal that keeps the models and the settings; installing again finds the models, with and without the settings | ✅ | ✅ |
| Removal with `/DELETEMODELS /DELETESETTINGS`: nothing left in the three folders, no shortcut, no entry in the list of programs | ✅ | ✅ |
| The wizard, page by page, and the uninstaller with its questions, on a hidden desktop; every page looked at in its picture | ✅ | ✅ the pictures taken there were looked at |
| The wizard with the download skipped with its button, while the service tries an address where nobody answers: the last page comes within seconds, with no model and no complaint | ✅ 1.8 s after the button | ✅ 1.3 s |
| The wizard with a download that cannot be made (the same address): the installer says that the model was not downloaded and that the reader's Models window goes on with it, and ends well | ✅ | ✅ |
| A download that stops half way; a computer with no network at all | ⬜ | ⬜ |
| The two tasks, `/TASKS="desktopicon,autostart"`: the shortcut on the desktop, and the entry that starts the reader at sign-in, which is letter for letter the one the reader's own setting writes; the removal takes both away, and leaves alone an entry that starts another copy | ⬜ never selected here: they write to the desktop and to the registry of whoever runs the test | ✅ **CI only**. Nobody signed in to see the reader start |
| `/ALLUSERS` with a shared models folder | ⬜ never run here: it needs administrator rights | ✅ **CI only**: into `Program Files`, the reader in the Start menu of all users, a models folder that the group of users can write to; no model downloaded and no service started by the installer; a user's service then downloaded a model into that folder and spoke; removed again with nothing left |
| The system voices of an installation for all users: `utts-sapi register` from the installed copy, the voices found and spoken with by a 64-bit and a 32-bit application; the program removed while they are registered takes them out of the system's list | ⬜ never run here, for the same reason | ✅ **CI only**: both spoke with the Phonon voice of the installed copy, through .NET's System.Speech |
| The wizard used by a person, with mouse and keyboard, on a visible desktop | ⬜ | — |
| The installed reader, started from its shortcut, or by Windows at sign-in | ⬜ the reader was never started from an installed copy; `utts-reader --quit --own` was | ⬜ |
| Removal with the system voices registered, by a user who is not an administrator: the uninstaller asks, and Windows then asks for an administrator | ⬜ | ⬜ |
| A computer without the Visual C++ runtime, a clean Windows, Windows 11, Windows 10 before 22H2 | ⬜ | ⬜ |
| With a screen reader | ⬜ Inno Setup's wizard is made of standard Windows controls; nobody has gone through it with NVDA or Narrator | ⬜ |

What installing and removing found, which was fixed:

- **A model in a folder with letters outside the system's code page could not be loaded.**
  audio.cpp reads the paths it is given in the code page of the process, and the service gave
  them in UTF-8. With a user name such as "Iñaki" on a system set to another language, or any
  name in Japanese, that is the default models folder. The programs that embed the engine now
  make their code page UTF-8, which Windows 10 version 1903 and later allow; the unattended
  test installs into such folders on every run.
- **The installer would have acted on whatever service answered.** With a copy of the program
  already running from another folder, the installer's `utts` would have moved, downloaded or
  deleted the models of that copy, and stopped its service. `utts --own` and
  `utts-reader --quit --own` came out of that; the end-to-end tests check them on the three
  systems, which is how the same mistake in how `utts` finds its own folder on macOS was found.
- **The packaging script and the wizard test did not run in PowerShell 7**, which is what CI
  uses, though they ran in Windows PowerShell 5.1. Both now run in both.

### The Debian package

Built by [scripts/package-linux.sh](scripts/package-linux.sh) on Ubuntu 24.04 with an engine
library for AVX2 processors; from version 0.1.2 with the `portable` one, its libraries for each
generation of processor and its Vulkan backend beside it (47 MB, 29 December 2026, in the
container, where the rows below passed again and the Vulkan backend was never loaded).
**Not published, and installed in a container only.**

| What | Status |
|---|---|
| Install with `dpkg -i` on Ubuntu 24.04 (dependencies already there), use, remove | ✅ **in a container** ([tests/linux/smoke-package.sh](tests/linux/smoke-package.sh)): the files are in place, the desktop entry is valid, every program finds its libraries, `utts` starts the service from `/usr/lib/universal-local-tts` and plays through PulseAudio, Speech Dispatcher speaks through the installed module, the reader starts by its name and reads a file; on removal the reader and the service that were running end, nothing of the package is left, and the user's settings stay |
| `apt install ./file.deb` on a machine without the dependencies | ⬜ |
| Upgrade from one version to another | ⬜ there has been one version |
| Ubuntu 24.04 on real hardware; other Ubuntu versions, Debian, other distributions | ⬜ the package names Ubuntu 24.04's libraries (`libqt6core6t64`, glibc 2.38) |
| `lintian` | One error it expects of bundled code (`embedded-library libyaml`, inside the engine library) and two warnings (no manual pages) |
| ARM64 | ⬜ |
| A repository, Flatpak, AppImage, RPM | ❌ not made |

### The macOS application

Built by [scripts/package-macos.sh](scripts/package-macos.sh): `Universal TTS Reader.app` in a
disk image, for Apple processors, macOS 13.3 and later. **Used on a CI runner only**; published
with each release since 0.1.1 as an experimental download; signed ad hoc, or with a Developer ID and notarized when a run of CI is asked to.

| What | Status |
|---|---|
| Mount the image, drag the application out, use it | ✅ **on the `macos-15` runner** ([tests/macos/smoke-package.sh](tests/macos/smoke-package.sh)), with `ditto` for the drag: the signature verifies in the image and in the copy; `utts` starts the service that is inside the application and writes speech; the reader, opened the way the Finder opens an application, is known to the system by its identifier, shows its window (one picture was looked at) and takes commands from a second copy; `dyld` shows that the service loads the engine library, and the reader Qt and its two plugins, from the application and nothing else from outside macOS; nothing wrote into the application |
| A copy downloaded with a browser | ⬜ Gatekeeper rejects the ad hoc signature and accepts the notarized image and its application (`spctl --assess` on the runner: "rejected", and "accepted, source=Notarized Developer ID"). The copies under test were never marked as downloaded, so the first opening by a person was not tried |
| Signed with a Developer ID, notarized | ✅ **on the runner**, 29 December 2026, in a run of CI started by hand: signed with the hardened runtime, the image notarized by Apple and stapled, and the tests of the package and of the voices passed on it. That image is in release 0.1.1 |
| The Accessibility permission, asked of a person | ⬜ the runner gives it without asking |
| An update over an older copy | ⬜ there has been one version. An ad hoc signature differs in each build, so macOS is expected to ask for the permission again |
| Removal | ⬜ dragging the application to the Trash leaves the user's settings and models, and the agent of the voices if they were not turned off first (see below) |
| macOS 13, 14 and 26; Intel processors | ⬜ and ❌: see the table of systems |

## Inference backends

| Backend | Status |
|---|---|
| CPU (x86-64) | ✅ on Windows and on Linux/WSL2, with the engine library built for the local CPU |
| CPU (x86-64), `avx2` build | ✅ in CI until version 0.1.1, on Windows and on Linux: the real-audio tests pass. Speed from a single run only, in [BENCHMARKS.md](BENCHMARKS.md) |
| CPU (x86-64), `portable` build: the code for each generation of processor in a library of its own, chosen when the engine starts | 🟡 on Windows 10 with a Ryzen 9 3900XT, where the engine loads its `haswell` library: the three suites, and the staged package. In a container of Ubuntu 24.04 on the same machine. A processor without AVX2, which this build is meant to run on, **has not been tried**. It is what CI builds from version 0.1.2 on, and CI has not run with it yet |
| CPU (arm64), `baseline` build | ✅ in CI, on macOS, without Metal or OpenMP |
| CPU (x86-64), `baseline` build | ⬜ |
| CUDA | 🟡 on Windows 10 with an RTX 3070 (8 GB), driver 610.74 and CUDA 13.3: the four models of the catalog, the integration tests, the real service and the benchmark ([BENCHMARKS.md](BENCHMARKS.md#on-a-graphics-card-cuda)). With ggml's CUDA graphs, which the service turns off, the process crashed inside the driver. Not in CI, which has no graphics card; not on Linux; one card only |
| Vulkan | 🟡 on Windows 10 with an RTX 3070 (8 GB), on 29 December 2026: the four models this project tried and 14 others (see [Models](#models)) were each loaded and asked for a sentence, which a speech recognizer (Canary, in audio.cpp) then transcribed word for word. 16 ran on the card; Chotu falls back to the processor by itself, and Inflect v2 ends the process inside ggml's Vulkan backend, which is why a model is [prepared](ARCHITECTURE.md#preparing-a-model) in a program of its own and then kept on the processor. First sentences take up to 14 s while the shaders are compiled. One card and one driver only; not in CI, which has no graphics card; no AMD or Intel card; not on Linux, where the backend is built and packaged and was never loaded |
| A computer with more than one graphics card (from version 0.1.3: the cards are listed by name, and the one with the most memory of its own is chosen unless another is named) | 🟡 on Windows 10 with one card, an RTX 3070, which is listed by its name and chosen. **No computer with two was at hand**: the choice between the graphics of a processor and a card was tried only with lists of devices made up for the tests |
| Metal | ⬜ |
| HIP/ROCm | ⬜ |

The catalog lists `cuda` and `vulkan` for the four models this project tried because each one
was run on both. For Kokoro it also lists `metal`, which audio.cpp declares and nobody has run
here. For the other models the catalog lists no backend: what one runs on is found when it is
prepared. If a backend is requested that the engine library does not have, or on which the
model cannot be loaded, the service loads the model on the CPU and logs it.

## Models

| Model | Status |
|---|---|
| Kokoro-82M q8_0 | ✅ voices of the eight languages synthesized and measured (duration and level) on every run of the integration tests |
| Kokoro, Japanese voices | ❌ excluded: they need MeCab and UniDic, which the package does not include |
| Supertonic 3 q8_0 | ✅ on Windows 10 and Ubuntu 24.04 (WSL2): one sentence in each of its 31 languages, its ten voices, the speed setting and a long paragraph full of numbers and symbols, on every run of the integration tests. 44.1 kHz |
| KittenTTS Mini 0.8 | ✅ on Windows 10 and Ubuntu 24.04 (WSL2): its eight voices, the speed setting and the long paragraph |
| Phonon 31m English q8_0 | ✅ on Windows 10 and Ubuntu 24.04 (WSL2): its voice, the speed setting and the long paragraph |
| The voices of Windows as a model (`system-voices`, from version 0.1.3) | 🟡 on Windows 10: 5 voices, SAPI 5 and OneCore, in English and Spanish, spoke through the service into files that were measured (duration and level) and not heard. Listed and spoken with on every run of the integration tests on Windows, where a voice of the system is installed. Not on Linux or macOS |
| The three above as Windows voices | 🟡 Supertonic (Spanish, 64-bit and 32-bit) and Phonon spoke through SAPI into a file, registered for one user. Not in the automated tests |
| Piper `en_US-lessac-medium` | 🟡 listed since 0.1.2 with the other models of audio.cpp, flagged for its license ([LICENSES.md](LICENSES.md)); see the next rows |
| Every other model of audio.cpp: 226 packages of 67 families, 856 GB in all | 🟡 **listed, and most never loaded by anybody here.** They are in the catalog as audio.cpp's documentation describes them, and what each can do is found when it is installed and [prepared](ARCHITECTURE.md#preparing-a-model). Not listed: packages that need an account at the Hub, `chatterbox-turbo-f16` (a file of it is missing there), the Auk family (one model in three packages) and a vocoder listed as a model |
| Of those, installed and prepared by the service on Windows 10, 29 December 2026 | 🟡 14 packages of 14 families, 11 of them downloaded from the Hub through the service and 3 already on the disk: Chotu, Gradium Phonon 40M multilingual, Inflect Micro v2, Kale, MOSS-TTS Nano, Piper, Pocket TTS (Spanish), Pocket TTS Small (English), sanoTTS, Soprano, tiny-voca, XTTS-v2, ZipVoice Distill, ZONOS3 Mini. All 14 were prepared on the processor and with the service set to Vulkan. With Vulkan, a speech recognizer (Canary, in audio.cpp) transcribed one sentence of each word for word; on the processor that was done with 10 of them. Known faults: **Pocket TTS Spanish stops after a fraction of a second on many sentences**, on the processor too, which preparing notes; Gradium Phonon multilingual is listed in 15 languages and reads the one tried besides English, French, badly, because its family takes no language. The largest was 1.2 GB: no model of several gigabytes was tried |
| Models that clone a voice | 🟡 XTTS-v2, ZONOS3 Mini, ZipVoice, Pocket TTS and others of the 14 spoke with the recordings that come with the program, which are themselves synthetic. The reader records one at the microphone or takes a WAV file (for version 0.1.2), tested with samples of the tests' own and with a device that hears nothing, and tried by the author on one machine. Nobody has cloned the recording of a person, and nobody has judged how like the recording a voice is |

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
| PowerShell 7 | 🟡 `scripts/smoke.ps1` asks for speech over REST with it, locally (7.6) and in CI; the documented example was not run with it |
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
| Voices in the system's list (`HKLM`) | ✅ CI, and by the author | `utts-sapi register` as administrator, then `unregister`, leaving nothing behind. On 28 December 2026 the author registered the voices on their own Windows 10 machine, tried them and reported that it works; in which programs and with which voices was not written down |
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

The Speech Dispatcher module (`sd_utts`, listed as `utts`) exists and is tested with a real
Speech Dispatcher and `spd-say`, in a container. **Orca and other programs that speak through
Speech Dispatcher have not been tried, and nobody has heard it.**

| Target | Status | What was done, or what is known |
|---|---|---|
| Speech Dispatcher 0.12.0-rc2 (Ubuntu 24.04), `spd-say` | ✅ **in a container** | [tests/linux/smoke-speechd.sh](tests/linux/smoke-speechd.sh), with the module installed by the package: the server lists the module and its 49 voices; `-l es` and `-y ef_dora` speak (1.9 and 2.0 s of sound recorded from a PulseAudio sink, peak 0.43); rate 80 shortens a sentence from 3.2 to 1.7 s; `spd-say -S` cuts a long text short, with silence afterwards; and it speaks again after a stop. The audio goes through the server (16-bit mono), as speechd 0.11 and later do |
| The module's protocol | ✅ Windows, Linux | 12 test cases in the `unit` suite drive the module through pipes with a test service: the start sequence, the list of voices, SSML and its marks, rate, volume, language and voice, the audio and its escaping, the events in order, stop and pause, characters and keys, a text that fails, and the server going away while it speaks |
| A module in the user's own folder (`~/.local/libexec/speech-dispatcher-modules`) | ❌ on Ubuntu 24.04 | Speech Dispatcher 0.12.0-rc2 did not list it there; current upstream source does look there. The package installs a link in `/usr/lib/speech-dispatcher-modules` |
| Orca 46 (Ubuntu 24.04), in an Xfce session | ✅ **in a container, not heard** | With `DefaultModule utts`, Orca was started and the keyboard moved through a text in an editor: 15 requests completed in the service and 7.8 s of sound, peak 0.45, were recorded from the sink. The first try found a fault: in a session without a language Orca asks for the language `C`, which was passed on and failed every request, in silence; the module now asks only for languages a voice speaks. Nobody has worked with Orca and these voices: what it is like to use (delay, interruption while typing) is not known |
| Firefox and Chromium (Web Speech), other speechd clients | ⬜ | |
| Older Speech Dispatcher (before 0.11) | ❌ | It expects the module to play the audio itself; the module does not |
| PulseAudio 16.1 | ✅ **in a container**, into a sink that plays nowhere | `utts speak` through miniaudio, and Speech Dispatcher's own output |
| PipeWire, ALSA alone | ⬜ | miniaudio covers them (PipeWire through `pipewire-pulse`); not tested |

### macOS

The voices of the installed models are voices of the system: the application carries a speech
synthesis provider extension, and the reader, the first time it is opened, gives launchd the
program through which that extension reaches the service. **Tested on a CI runner only
(macOS 15.8.3, Apple processor, everything signed ad hoc), and with `say` only. VoiceOver,
Spoken Content and applications that speak through `AVSpeechSynthesizer` have not been tried,
and nobody has heard it.**

| Target | Status | What was done, or what is known |
|---|---|---|
| The voices in the system's list, after the application is put in `/Applications` and opened | ✅ **on the `macos-15` runner** | [tests/macos/smoke-voices.sh](tests/macos/smoke-voices.sh), on a system that had never seen the application: nothing else was done, and 6 to 7 s later `say -v '?'` listed the 368 voices of the four models, each matched to a voice of the service by name and language |
| `say -v <voice> -o <file>` | ✅ **on the runner** | With the reader closed and the service stopped: the request started the relay and the relay the service, and the file held speech, for one voice of each model (Kokoro, KittenTTS, Phonon, and Supertonic, whose audio is converted from 44 100 Hz); each file was as long as what the service makes of the same sentence by itself |
| `say -v <voice>`, played | ✅ **on the runner, not heard** | `say -v "UTTS Supertonic 3 (Q8) F1 (English)"` with no file, on a runner with two sound output devices: the command returned 7 s later for a sentence of 4.86 s. Nobody listened |
| The rate (`say -r`) | ✅ **on the runner** | 90, 270 and 360 words a minute arrive as 40 %, 237 % and 366 % of the voice's rate, and the audio follows: 14.45 s, 1.97 s and 0.88 s for a sentence of 4.86 s. Whether that scale suits these voices at the rates people choose in the system's settings has not been judged by anybody |
| Listing the voices while the service does not run | ✅ **on the runner** | They stay listed, and listing them starts nothing |
| Turning the voices off and on in the reader | ✅ **on the runner** | With `utts-reader --system-voices off`, which does what the check box of the settings does (the check box itself was not clicked): the agent was gone and the voices left the system's list 1 to 2 s later, and stayed away after the reader was closed and opened again. `on` brought the 368 back within a second |
| A model installed or removed while the voices are on | ⬜ | The reader tells the system that the voices changed; not tried through the system's list |
| VoiceOver | ⬜ | Not tried. Nothing is known about the delay before each phrase or about speech being cut off while typing |
| Spoken Content, the voice list of System Settings, Live Speech | ⬜ | |
| Applications that speak through `AVSpeechSynthesizer` or the older `NSSpeechSynthesizer`; Safari and Chrome (Web Speech) | ⬜ | |
| Word marks (the word being spoken, highlighted) | ❌ | The engine gives no timings within a sentence; the extension reports none |
| Pitch | ❌ | Ignored. Rate, volume and pauses of the markup are followed |
| An application signed with a Developer ID, with an application group of the developer's team | ✅ **on the runner** | With the group `2FPJ5WXX2G.io.github.estebanstifli.utts`: the extension reached the relay by the names of that group, the 368 voices were listed 7 s after the application was first opened, one of each model spoke, and turning them off and on worked |
| A copy that was downloaded, not built on the machine | ⬜ | Gatekeeper accepts the notarized image on the runner; a copy marked as downloaded, and its extension, were not tried |
| macOS 13 and 14, macOS 26; Intel processors | ⬜, ❌ | The extension uses what macOS 13 has; it has run on 15.8.3 only |
| `auval -v ausp uttv UTTS` | ⬜ | Not run on the extension |

How it works, and why not the way other providers do it, is in
[ARCHITECTURE.md](ARCHITECTURE.md) and in
[docs/research/macos-avspeech.md](docs/research/macos-avspeech.md).

The sources for each claim are in [docs/research/](docs/research/).

## Desktop applications

### The reader (`utts-reader`)

| System | Status |
|---|---|
| Windows 10 22H2 x64, Qt 6.8.3 | ✅ the `desktop` suite (75 test cases), and the real program run by hand: started in the notification area, commands from a second copy, quit |
| Windows Server 2022 **in CI**, Qt 6.8.3 | ✅ the `desktop` suite, with the real service. In the run that was looked at, the tests that need a window in front did get it: Notepad's selection through UI Automation, the copy keystroke, and the shortcut that reads the selection. When Windows refuses the foreground they say "not checked" instead |
| Windows 11 | ⬜ |
| Ubuntu 24.04 **in a container**, Qt 6.4.2, X11 (Xvfb, openbox, stalonetray) | ✅ the `desktop` suite (84 test cases) with the real service; and the installed program started by its name: its window appears, a second copy makes it read a file through the service, `--quit` ends it, and a copy started after one was killed takes over |
| Ubuntu 24.04 **in a container**, a real Xfce 4.18 session seen through VNC | ✅ the installed program: its icon is in the panel's notification area, the shortcut reads the selection of real applications (below), the floating player shows up without taking the keyboard from the application. Looked at in pictures of the screen; made to be tried by hand with [scripts/docker/run-linux-desktop.sh](scripts/docker/run-linux-desktop.sh) |
| Linux on real hardware; GNOME on Xorg, KDE | ⬜ |
| Linux, Wayland | ⬜ except one check without a screen: in a Sway session (wlroots, headless) the reader, running through XWayland, read the primary selection that `wl-copy` had set when a second copy was started with `--read-selection`. The shortcuts are refused there with the instructions to bind that command in the desktop's settings. GNOME and KDE not tried |
| macOS 15.8.3 arm64 **in CI**, Qt 6.8.3 | ✅ the `desktop` suite (84 test cases, 3138 assertions) on the desktop of the runner, with the real service and the four models. Among them: a system hot key, pressed with a synthetic key, read the selection of the window in front through the accessibility interface; the Finder gave the name of a selected file through Command+C, and the clipboard was put back; the floating player is a panel that does not activate, and a click on it left another application in front. And the packaged application, opened the way the Finder opens one (see [the macOS application](#the-macos-application)) |
| macOS on a Mac somebody uses; the Accessibility permission asked of a person; Safari, Chrome, Pages, Terminal and other real applications | ⬜ |
| With a screen reader (NVDA, Narrator) | ⬜ the controls have accessible names and Tab reaches them (automated); nobody has used the windows with a screen reader |
| Playback through speakers | ⬜ every run so far used the silent device |

### Reading the selection on Linux

The reader asks the X server for the primary selection, which X11 applications offer the moment
text is selected in them; nothing is copied. Tested in the container's virtual desktop only:

| Owner of the selection | Result |
|---|---|
| A Qt window of the test program, selection typed with the reader's shortcut pressed through XTEST | ✅ read and spoken |
| `xclip`, as a separate program | ✅ |
| A selection of 3 MB (sent in pieces, INCR) | ✅ whole |
| Nothing selected; an owner that does not answer | ✅ said so; given up after the time allowed |
| Chromium, GNOME and KDE applications, Electron, PDF readers | ⬜ none tried |
| Wayland applications through `wl-paste --primary` | ⬜ only `wl-copy` under Sway, see above. On GNOME the compositor does not give the selection to a program in the background |
| Password fields | ⬜ not tried: what the reader gets is whatever the application offers as its selection |

And in a real Xfce session in a container, with [tests/linux/check-desktop-apps.sh](tests/linux/check-desktop-apps.sh),
which opens each application, selects text in it with the keyboard or the mouse, presses the
reader's shortcut (Ctrl+Alt+R) through the X server and reads back from the reader's history
what it took:

| Application | Result |
|---|---|
| Mousepad 0.6 (GTK 3), everything selected with Ctrl+A, with accented letters | ✅ |
| xterm, a line selected with three clicks | ✅ |
| Xfce Terminal (VTE), a line selected with three clicks | ✅ |
| LibreOffice Writer 24.2, everything selected with Ctrl+A | ✅ |
| Firefox 162, the text of a local page selected with Ctrl+A | ✅ |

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
