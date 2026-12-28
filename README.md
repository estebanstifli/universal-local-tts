# Universal Local TTS

[![CI](https://github.com/estebanstifli/universal-local-tts/actions/workflows/ci.yml/badge.svg)](https://github.com/estebanstifli/universal-local-tts/actions/workflows/ci.yml)

Neural text-to-speech that runs on your own computer, for every program on it. Select text in
any application, press a shortcut and hear it read with a natural voice; or use the same voices
from the command line, from an OpenAI-compatible local API, or as Windows system voices. It is
free software built on [audio.cpp](https://github.com/0xShug0/audio.cpp): no accounts, no
telemetry, nothing sent anywhere, and offline once a voice model is installed.

> **Status: the published versions, 0.1.x, are for Windows only**; the latest one is on the
> [Releases page](https://github.com/estebanstifli/universal-local-tts/releases). What exists and is tested today is the service, the
> command line, the REST API and the SDK, on Windows and on Linux; the selected-text reader on
> both; on Windows the SAPI 5 voices and the installer; and on Linux a Speech Dispatcher module
> and a Debian package, **which have only been run in a container, on a desktop that draws
> nowhere: nobody has used them on a real Linux desktop yet**, and no Linux package is
> published. On macOS there are the reader, the voices in the system's own voice list and an
> application in a disk image, **which have only been run on a CI runner: there is no Mac
> here, nobody has used them on one, and the application is not signed with a Developer ID,
> not notarized and not published**. **It has been listened to once,
> by its author, on Windows, who found that it sounds very good; nobody else has, and no screen
> reader has been tried. The installer has been installed and removed many times by test
> scripts, and by hand by its author only.** The
> details are in [PROGRESS.md](PROGRESS.md) and what has been tested on each platform and with
> each application is in [COMPATIBILITY.md](COMPATIBILITY.md).

## Install on Windows

1. **Download** `UniversalLocalTTS-<version>-windows-x64-setup.exe` (36 MB) from the
   [latest release](https://github.com/estebanstifli/universal-local-tts/releases/latest).
2. **Run it.** It does not ask for administrator rights.
3. **Press *Next*** through its pages, or change what they propose: the folder of the program,
   the folder of the voice models (they are the big part, and can go on any drive), and the
   voices to download. Kokoro is already ticked: 190 MB, 49 voices in 7 languages.
4. **Let it download the voices**, and leave *Start the reader* ticked on the last page.

Then select some text in any application and press **Ctrl+Alt+R**.

What it needs: 64-bit Windows 10, version 1809 or later; a processor with AVX2, which Intel's
Core processors have had since 2013 and AMD's Ryzen from the start; and 75 MB for the program
besides the models. No graphics card is needed. It was made and tried on Windows 10: nobody has
tried it on Windows 11 yet.

The installer and the programs of a release are signed. Windows SmartScreen may still show
*Windows protected your PC* for a program that few people have downloaded so far: *More info*
shows who signed it, and *Run anyway* starts it. Each release also gives the SHA-256 of its
installer.

To update, run a newer installer: the voices and the settings stay. To remove it, use Windows'
list of installed programs: it asks whether to delete the voices and the settings as well, and
keeps them unless you say so. [The installer in detail](#the-installer-in-detail) has the rest:
what each page does, installing without questions, and installing for all users.

## Use it

- **Read what is selected:** select text anywhere and press **Ctrl+Alt+R**. While it reads,
  **Ctrl+Alt+P** pauses and resumes and **Ctrl+Alt+S** stops.
- **The reader** lives in the notification area, next to the clock. Its window also reads the
  clipboard and text files, and saves them as MP3 or WAV.
- **More voices:** *Tools > Models* (Ctrl+M) lists the models of the catalog, with their size
  and license, and downloads or deletes them. The same window moves them to another folder.
- **Choose a voice:** the *Voice* button opens the voices grouped by language, with a search
  box (a name, a language or a model) and a *Listen* button to hear one before choosing it.
- **Speed and shortcuts:** *Settings*, from the icon in the notification area.
- **From a terminal**, in the folder of the program: `.\utts speak "Hello."`,
  `.\utts speak "To a file." --no-play -o hello.mp3`, `.\utts voices`.
- **From your own programs:** the service answers OpenAI's `POST /v1/audio/speech` on
  `http://127.0.0.1:7701`; see [From other programs](#from-other-programs).
- **As Windows voices**, for programs that use SAPI 5: see
  [System voices](#system-voices-sapi-5-windows). That step needs an administrator.

More about the reader is in [The reader](#the-reader-windows).

## What it does today

- **`utts-service`**: one instance per user. It loads the model on first use, shares it among
  all clients, unloads it after a while without use and returns the memory.
- **Streaming synthesis**: the text is chunked so that the first audio arrives early (between
  1.2 and 1.5 s depending on how long the first sentence is, on a Ryzen 9 3900XT with CPU only)
  and the rest is synthesized while the earlier part plays.
- **Immediate cancellation** for the listener, priorities (interactive, normal, batch) and
  round-robin scheduling among simultaneous requests.
- **`utts`**: a command-line tool that speaks, saves MP3 and WAV files, downloads and deletes
  models, lists voices and models and manages the service.
- **Model downloads** from the program itself: `utts pull`, or the Download button of the
  reader, fetches a model of the catalog from Hugging Face. A download can be stopped and
  continued, and every file is checked against its SHA-256 before it is installed.
- **The models go where the user wants them**, on any drive and in any folder, apart from the
  program: the installer asks, and the folder can be changed later, with the installed models
  moving to the new one. See [Where the models are kept](#where-the-models-are-kept).
- **A Windows installer** that needs no administrator rights, asks for the two folders and for
  the models to download, and removes what it installed. See
  [Install on Windows](#install-on-windows).
- **REST API** on `127.0.0.1:7701`, compatible with OpenAI's `POST /v1/audio/speech`, with
  checks against requests forged from the browser. See [docs/api/](docs/api/README.md).
- **Native SDK** in C, with a header-only C++ wrapper. See [sdk/](sdk/).
- **`utts-reader`** (Windows; Linux in a container and macOS on a CI runner so far): select text in any
  application, press a shortcut and hear it. It lives in the notification area, follows the
  reading sentence by sentence in a small floating player that never takes the keyboard, and
  also reads the clipboard and text files and saves them as MP3 or WAV. See
  [The reader](#the-reader-windows), [Linux](#linux) and [macOS](#macos).
- **SAPI 5 voices** (Windows): every installed voice of the service can be registered as a
  system voice for programs that use SAPI 5 or `System.Speech`, 64-bit and 32-bit. See
  [System voices](#system-voices-sapi-5-windows).
- **Speech Dispatcher voices** (Linux, in a container so far): a module that gives the
  installed voices to `spd-say`, Orca and the programs that speak through Speech Dispatcher,
  and a Debian package that installs it with the rest. See [Linux](#linux).
- **macOS voices** (on a CI runner so far): the installed voices appear among the voices of
  the system, for `say`, VoiceOver, Spoken Content and the applications that speak with the
  system's voices; only `say` has been tried. See [macOS](#macos).
- **Four models to choose from**, all small enough for a CPU. Kokoro is the default; the others
  are downloaded with `utts pull <model>` or from the reader.

| Model | Download | Voices and languages | License | Speed here¹ |
|---|---:|---|---|---:|
| `kokoro-82m` Kokoro 82M (default) | 190 MB | 49 voices: English (US and UK), Spanish, French, Italian, Brazilian Portuguese, Hindi, Mandarin Chinese | Apache-2.0 | 2× |
| `supertonic-3` Supertonic 3 | 193 MB | 10 voices that each speak 31 languages, at 44.1 kHz | BigScience OpenRAIL-M: free to use, also commercially, with use restrictions | 5× |
| `kitten-mini` KittenTTS Mini 0.8 | 302 MB | 8 voices, English | Apache-2.0 | 3.7× |
| `phonon-31m-en` Phonon 31m | 86 MB | 1 voice, English | Apache-2.0 | 4.2× |

¹ Times faster than real time on a Ryzen 9 3900XT, CPU only, 8 threads; the measurements are in
[BENCHMARKS.md](BENCHMARKS.md). They say how fast a model is, not how good it sounds: the models have
not been listened to one by one.

## The installer in detail

`UniversalLocalTTS-<version>-windows-x64-setup.exe` holds the programs and no voice model.

What it does:

- It installs **for the user who runs it, without administrator rights**, into
  `%LOCALAPPDATA%\Programs\Universal Local TTS` or the folder you choose, on any drive.
- It asks, on a page of its own, for **the folder of the voice models**, which is apart from
  the program and can be on any drive. See
  [Where the models are kept](#where-the-models-are-kept).
- It asks **which models to download**: Kokoro is ticked, and the other three of the catalog
  are listed with their size and license. They are downloaded once the program is in place, by
  the service itself, which checks every file against its SHA-256. The download shows how far
  it is and can be skipped; the reader continues it later. A download that fails does not undo
  the installation: the installer says so, and the reader goes on with it.
- It starts the service once, to see that it works on this computer, and stops it again:
  nothing is left running that you did not start. The last page offers to start the reader.
- A desktop shortcut and starting the reader when you sign in are offered, both unticked.

Running a newer installer updates the program: the reader and the service of that copy are
asked to end, the files are replaced, and the models stay as they are and where they are.

Removing it, from Windows' list of installed programs, asks two questions: whether to delete
the voice models, and whether to delete the settings and the reader's history. Both are kept
unless you say otherwise. Two things stay behind in any case: when the models are kept in a
folder that is not the default one, a one-line file `%LOCALAPPDATA%\UniversalTTS\models-folder.txt`
that names it, so that the next installation finds them; and the engine's own copy of the
eSpeak NG data, about 18 MB in `%LOCALAPPDATA%\audio.cpp\espeak-data`, which the engine writes
by itself and can be deleted by hand.

Without questions, for scripts:

```powershell
.\UniversalLocalTTS-0.1.0-windows-x64-setup.exe /VERYSILENT /SUPPRESSMSGBOXES `
    /DIR="D:\Programs\Universal Local TTS" /MODELSDIR="E:\Speech\models" /MODELS=kokoro-82m,phonon-31m-en
```

| Parameter | What it does |
|---|---|
| `/DIR="..."` | The folder of the program |
| `/MODELSDIR="..."` | The folder of the voice models, as a full path |
| `/MODELS=a,b` | The models to download, by their names in the catalog; `/MODELS=none` for none. Without it: Kokoro on a first installation, nothing on an update |
| `/TASKS="desktopicon,autostart"` | The desktop shortcut, and the reader started at sign-in |
| `/SILENT`, `/VERYSILENT`, `/SUPPRESSMSGBOXES`, `/LOG="file"` | Inno Setup's own: no wizard, no window at all, no message boxes, and a log |
| `/ALLUSERS` | Install for every user of the computer; see below |
| `/DELETEMODELS`, `/DELETESETTINGS` | For the uninstaller (`unins000.exe` in the program's folder): what a removal without questions deletes besides the program |

`/ALLUSERS` asks for an administrator and installs the programs under `C:\Program Files`. It
does nothing on anybody's behalf: no service is started and no model is downloaded, and each
user gets their models from the reader, into a folder of their own. With `/MODELSDIR` as well,
all users share that one folder instead, and all of them can write to it; that is for
computers whose users trust each other, because a model one of them puts there is loaded by
the others. An installation under `Program Files` is also the place from which
[registering the system voices](#system-voices-sapi-5-windows) is safe; the installer does not
register them itself.

The installer is in English only. What was checked, and where, is in
[COMPATIBILITY.md](COMPATIBILITY.md#the-windows-installer).

## Build it on Windows

From the source code. Requirements: 64-bit Windows 10 or 11, Visual Studio
2022 Build Tools with the C++ workload, CMake 3.21 or later and Git. Python 3 is needed only
for the reader, to download Qt.

```powershell
# 1. The engine. audio.cpp is built separately as a C library, without modifying it.
git clone https://github.com/0xShug0/audio.cpp ..\audio.cpp
.\scripts\build-audiocpp.ps1 -Source ..\audio.cpp

# 2. The project.
.\scripts\build.ps1

# 3. The default model: Kokoro, 190 MB from Hugging Face, checked against its SHA-256.
#    The service starts on its own. Ctrl+C stops the download and the next pull continues it.
cd build\release\bin
.\utts pull

# 4. Speak.
.\utts speak "Hola, esto es una prueba." -l es
.\utts speak "Saved to a file instead." --no-play -o prueba.mp3
.\utts voices --language es
.\utts status
.\utts stop
```

`utts models` lists the catalog with what is installed, `utts pull supertonic-3` downloads
another model, `utts rm <model>` deletes one, `utts config default_model supertonic-3` makes it
the one that speaks when no model is named, and `-o` writes MP3 or WAV depending on the name of
the file. A voice chooses its model: `.\utts speak "Hola." --voice es-F1` speaks with Supertonic
when it is installed, and the model that was loaded gives way to it.

The build in step 1 uses the instruction set of this machine's CPU by default
(`-CpuArch native`): it is the fastest one here and **is not suitable for taking to another
machine**; for that, use `-CpuArch avx2` or `baseline`.

`.\scripts\build.ps1 -Test` also runs the tests. The ones with real audio need the model; if
they do not find it they are skipped and say so. To point them at another directory:
`.\scripts\build.ps1 -Test -ModelsDir D:\modelos`.

### On an NVIDIA graphics card

The engine library is built for one backend. With the CUDA toolkit installed, a second one is
built next to the first, and the project against it:

```powershell
.\scripts\build-audiocpp.ps1 -Source ..\audio.cpp -Backend cuda    # into build\audiocpp-cuda
.\scripts\build.ps1 -BuildDir build\cuda -AudioCppRoot build\audiocpp-cuda
cd build\cuda\bin
.\utts config backend cuda
.\utts load                       # "loaded kokoro-82m on cuda in ... ms"
```

The first step took 55 minutes on the machine of the benchmarks. The service loads NVIDIA's
`cublas64_13.dll` from the toolkit, which was in `PATH` there once the toolkit was installed; it
is not copied next to the programs. A model that cannot be loaded on the card is loaded on the processor instead, and
the service's log says why; `utts load`, `utts memory` and the reader's *Speech engine* page
say what each model in memory really runs on.

This has been run on one machine: Windows 10, an RTX 3070 with 8 GB, CUDA 13.3. The four models
of the catalog are 6 to 22 times faster there than on the processor, and the first audio of a
paragraph comes in 0.07 to 0.5 s ([BENCHMARKS.md](BENCHMARKS.md#on-a-graphics-card-cuda)). The
service turns off one optimization of the engine, ggml's "CUDA graphs", because with it the
process crashed inside the driver now and then; `UTTS_CUDA_GRAPHS=1` in the service's
environment leaves it on.

### The reader (Windows)

The installer brings it. From the source code:

```powershell
.\scripts\install-qt.ps1            # Qt 6.8.3 (275 MB) into build\tools\qt, once
.\scripts\build.ps1 -Desktop -Test
.\build\release\bin\utts-reader.exe
```

The reader speaks with the models of the service. When none is installed its window says so and
offers to download the default one; *Tools > Models* (Ctrl+M) shows every model of the catalog
with its license, its size and where it comes from, and downloads, stops, continues and deletes
them. The same window says which folder the models are installed in, and *Change folder...*
moves them to another one, on any drive.

Select text in any application and press **Ctrl+Alt+R**. While a text is being read,
**Ctrl+Alt+P** pauses and resumes and **Ctrl+Alt+S** stops; those two are left to other programs
the rest of the time. The shortcuts, the voice, the speed and everything else are in *Settings*,
from the icon in the notification area or from the window. Its *Speech engine* page holds what
belongs to the service and not to the reader: the default model, the processor threads and how
long a model stays in memory.

- The selection is read through the system's accessibility interface, which changes nothing in
  the application. Only when an application exposes no text at all does the reader send it
  Ctrl+Insert and put the clipboard back, format by format; that fallback can be turned off, and
  it is never used in a terminal. Password fields are never read.
- The texts that were read are kept for 30 days in a history, in
  `%LOCALAPPDATA%\UniversalTTS\Reader\history.sqlite`, a plain SQLite file. *Settings* turns
  the history off, changes how long it keeps things and clears it.
- Closing the reader does not stop the service, and the reader starts it when it is not running.

A second `utts-reader` hands its command line to the one that is running:

| Option | What it does |
|---|---|
| `--minimized` | Start in the notification area without opening the window |
| `--show` | Open the window (also what starting it again does) |
| `--read-selection`, `--read-clipboard`, `--read-file <path>` | Read that |
| `--pause`, `--stop`, `--quit` | Pause or resume, stop, close the reader |
| `--quit --own` | Close the reader only when it is the copy in this folder; what the installer asks before it replaces the program |
| `--data-dir <dir>` | Keep the settings and the history somewhere else; a copy per folder |
| `--system-voices on`, `--system-voices off` | macOS: offer the voices to the system, or stop offering them; the check box of the settings |

### System voices, SAPI 5 (Windows)

`utts-sapi.exe` is in the folder of the program; the first line is for a build from the source
code.

```powershell
.\scripts\build.ps1 -Sapi           # utts-sapi64.dll and utts-sapi32.dll, next to the service
cd build\release\bin
.\utts-sapi register                # asks for administrator rights once
.\utts-sapi list
.\utts-sapi unregister
```

`register` adds one system voice for each installed voice of the service (`--language es,en-GB`
or `--voice af_heart,ef_dora` to add only some). They are then available to programs that use
SAPI 5:

```powershell
Add-Type -AssemblyName System.Speech
$speaker = New-Object System.Speech.Synthesis.SpeechSynthesizer
$speaker.GetInstalledVoices() | ForEach-Object { $_.VoiceInfo.Name } | Where-Object { $_ -like 'UTTS*' }
$speaker.SelectVoice('<one of those names>')
$speaker.Speak('Hello from a local neural voice.')
```

- **Where the files are when you register matters.** The registration makes a system-wide COM
  class point at the DLLs where they sit. In a folder that ordinary users can write to, such as a
  build folder, anyone who can replace those files gets to run code in every program that loads
  the voice, including programs running as administrator. `utts-sapi` warns about it before it
  asks for administrator rights. Register from a folder only administrators can write to: that
  is where the installer puts the program [with `/ALLUSERS`](#the-installer-in-detail).
- The engine DLLs contain no model: they ask the service, which they start when it is not
  running. The first sentence after a while waits for the model to load.
- These voices are for SAPI 5 programs. The newer Windows speech system (OneCore), which is
  where Chrome and Edge take their voices from, only accepts voices signed by Microsoft. NVDA,
  Narrator, Balabolka and Office have not been tried yet.
- `utts-sapi register --dev` registers for the current user without administrator rights and
  outside the system's list: only for programs that open a voice by its token name, and for
  tests. The engine reports its failures to a debugger; with `UTTS_SAPI_DEBUG=1` it also writes
  them to the standard error of the program that is speaking.

### From other programs

```powershell
Invoke-WebRequest http://127.0.0.1:7701/v1/audio/speech -Method Post -ContentType 'application/json' `
  -Body '{"model":"kokoro","input":"Hello from a local model.","voice":"af_heart"}' -OutFile hello.mp3
```

```python
from openai import OpenAI
client = OpenAI(base_url="http://127.0.0.1:7701/v1", api_key="unused")
with client.audio.speech.with_streaming_response.create(
    model="kokoro", voice="af_heart", input="Hello!"
) as response:
    response.stream_to_file("hello.mp3")
```

There are complete examples in curl, Python, JavaScript, PowerShell and C++ in
[docs/api/examples/](docs/api/examples/), and for the native SDK in [sdk/examples/](sdk/examples/).

### Building the installer

After the steps above, with the engine built for processors other than this one's, the
reader and the system voices:

```powershell
.\scripts\build-audiocpp.ps1 -Source ..\audio.cpp -CpuArch avx2
.\scripts\install-qt.ps1
.\scripts\build.ps1 -Desktop -Sapi
.\scripts\install-innosetup.ps1      # Inno Setup 6.7.4 into build\tools\innosetup, once
.\scripts\package-windows.ps1        # build\package\UniversalLocalTTS-<version>-windows-x64-setup.exe
```

`package-windows.ps1` copies into a staging folder exactly what gets installed, reads the
import tables of every program and DLL to check that each DLL they load is either in the
package or a part of Windows, puts the Visual C++ runtime next to the programs, and refuses an
engine built for this machine's processor only or for a graphics card. Inno Setup is
downloaded from its project's releases and checked against a pinned SHA-256 and its signature
before it is run.

Two tests install what was built, into folders of their own and with a service on its own port,
without touching a copy of the program that the machine already has:
`tests\packaging\install-silently.ps1` installs, speaks, moves the models, updates and removes
without questions, and `tests\packaging\drive-installer.ps1` goes through the wizard and the
uninstaller page by page on a second Windows desktop that nobody sees, and keeps a picture of
every page; with `-SkipDownload` it presses the button that skips the download, and with
`-FailDownload` it lets a download fail. Both refuse to start where the installer's own product
is installed, which they would update and then remove: `package-windows.ps1 -TestFlavor` builds
an installer with another name and identity, for a machine where the program is in use.

`install-silently.ps1 -Tasks -AllUsers` goes on to what cannot stay inside those folders: the
desktop shortcut and the start at sign-in, and an installation for all users with its voices
in the system's voice list. The first writes to the desktop and the registry of whoever runs
it and the second needs an administrator, so they are for a machine that is thrown away
afterwards; it is what CI runs.

### Signing, and making a release

```powershell
.\scripts\build-audiocpp.ps1 -Source ..\audio.cpp -CpuArch avx2 -OutDir build\audiocpp-avx2
.\scripts\build.ps1 -BuildDir build\pkg -Desktop -Sapi -AudioCppRoot build\audiocpp-avx2
.\scripts\package-windows.ps1 -BinDir build\pkg\bin -OutputDir build\pkg\package -Sign
```

`-Sign` signs with the code signing certificate of the user's certificate store
(`-SignThumbprint` chooses among several): every program and DLL of the package that does not
come signed by its own publisher, which is what was built here, the engine among it; then the
uninstaller and the installer, through Inno Setup. Qt's libraries and Microsoft's runtime keep
the signatures they come with. Each signature carries a time from an RFC 3161 server
(`-TimestampUrl`, Certum's by default), which keeps it valid after the certificate expires. The
script checks every signature it made, and `install-silently.ps1`, given a signed installer,
checks that the installed programs and the uninstaller are signed by the same certificate.

The key of such a certificate is on a token or in its issuer's cloud service, and not in a file
that could be handed to CI. So a release is not made by CI: it is built and signed on its
publisher's machine, from a commit that CI has passed, and published with the SHA-256 that the
script prints. What CI builds, tests and keeps with each run is the same installer, unsigned.

## Linux

The service, the command line, the reader and a Speech Dispatcher module build and pass their
tests on Ubuntu 24.04 (g++ 13.3, Qt 6.4.2), and a Debian package installs them. **All of it has
been run in a Docker container only**: the reader on an X server that draws nowhere, the sound
into a PulseAudio sink that plays nowhere, recorded and measured. Nobody has yet used it on a
real Linux desktop or heard it there, and no Linux package is published: it is built from the
source.

### What there is

- **`utts` and `utts-service`**, as on Windows. `utts speak` plays through PulseAudio (or
  PipeWire's PulseAudio server) or ALSA.
- **`utts-reader`**, the same program as on Windows. On **X11** its shortcuts work everywhere
  (Ctrl+Alt+R reads what is selected), and the selected text is taken from the X server's
  *primary selection*: nothing is copied and the clipboard is not touched. In a **Wayland**
  session a program cannot take a key for itself, and the reader says so: in the keyboard
  settings of the desktop, add a shortcut that runs `utts-reader --read-selection` (and
  `--pause`, `--stop` if wanted). There the selection is read with `wl-paste` when it is
  installed and the desktop allows it (KDE, Sway, Hyprland), and through XWayland otherwise;
  on GNOME under Wayland a program in the background may not get it at all. Tried once in a
  Sway session without a screen; not on GNOME or KDE. Where the desktop has no notification
  area, closing the window minimizes it; *File > Quit* ends the program.
- **System voices through Speech Dispatcher**: the module `utts` gives the installed voices to
  `spd-say`, to Orca and to every program that speaks through Speech Dispatcher. Try it with
  `spd-say -o utts -l es "Hola"`, and list the voices with `spd-say -o utts -L`. To make it the
  default, set `DefaultModule utts` in `~/.config/speech-dispatcher/speechd.conf`, or choose
  *utts* as the speech synthesizer in Orca's preferences. Tested with a real Speech Dispatcher
  0.12, with `spd-say` and with Orca 46, which spoke through it in the container; **nobody
  has worked with Orca and these voices yet**.

### Build it and make the package

On Ubuntu 24.04:

```sh
sudo apt install build-essential cmake ninja-build pkg-config git libcurl4 \
    qt6-base-dev libqt6sql6-sqlite libxcb1-dev libxcb-keysyms1-dev libxcb-xtest0-dev dpkg-dev

git clone https://github.com/0xShug0/audio.cpp ../audio.cpp
sh scripts/build-audiocpp.sh --source ../audio.cpp --cpu-arch avx2   # the engine, once
sh scripts/build.sh --desktop                                        # the programs
sh scripts/package-linux.sh --build-dir build/release                # the package
sudo apt install ./build/release/package/universal-local-tts_*_amd64.deb

utts pull            # the default voice model: Kokoro, 190 MB
utts speak "Hola desde Linux." -l es
utts-reader          # or "Universal TTS Reader" in the desktop's menu
```

The package puts the programs in `/usr/lib/universal-local-tts`, links `utts` and `utts-reader`
into `/usr/bin` and the module into `/usr/lib/speech-dispatcher-modules` (the Speech Dispatcher
of Ubuntu 24.04 does not look for modules in the user's folder), and adds the reader to the
menu. It names the packages it needs from the libraries of the system it was built on, so it is
for Ubuntu 24.04; other distributions have not been tried. `sudo apt remove universal-local-tts`
ends the programs that are running and removes it; settings, history and models stay in
`~/.config/universal-tts` and `~/.local/share/universal-tts`.

Without the reader and the package, `sh scripts/build.sh` needs only a compiler with C++20,
CMake 3.21 or later and make or Ninja; the programs are then in `build/release/bin`.
`sh scripts/build.sh --no-service --test` builds and tests everything that does not need the
engine (core, IPC and REST servers, SDK, CLI) without audio.cpp having been built. Downloading
a model uses the system's libcurl (`libcurl.so.4`).

### Test it, in a container

```sh
sh scripts/docker/run-linux-tests.sh --audiocpp-source ../audio.cpp --models-dir <folder with the models>
```

builds an Ubuntu 24.04 image ([scripts/docker/linux-test.Dockerfile](scripts/docker/linux-test.Dockerfile))
and, inside it, the engine, the programs and the package; runs the four test suites, the
reader's in a virtual desktop ([tests/linux/run-desktop-tests.sh](tests/linux/run-desktop-tests.sh):
Xvfb, openbox and a notification area, with the shortcuts typed into that X server); and then
installs the package, speaks with `utts` and with `spd-say` into a sink that plays nowhere and
measures what came out, starts the reader by its name and has it read a file, and removes the
package ([tests/linux/smoke-package.sh](tests/linux/smoke-package.sh)). It works from Windows,
with Docker Desktop and Git Bash, which is how it was run. On a Linux machine,
`sh scripts/build.sh --desktop --test` runs the same suites, the reader's inside Xvfb when it
and openbox are installed.

### Try it by hand, in a container

```sh
sh scripts/docker/run-linux-desktop.sh --deb build/linux/universal-local-tts_<version>_amd64.deb --models-dir <folder with the models>
```

starts a real desktop (Xfce) with the package installed and prints an address to open in a
browser of the same machine, with a password made for that run; the port is published on
`127.0.0.1` only. In it there are Firefox, LibreOffice Writer, a text editor, two terminals
and Orca to try the reader and the voices with. Nothing is heard: the sound of the container
goes to a sink that plays nowhere. A shortcut pressed in the browser reaches the desktop
unless a program of your own machine holds the same keys, as a reader installed on Windows
does with Ctrl+Alt+R: give the one in the container another combination in its settings.
[tests/linux/check-desktop-apps.sh](tests/linux/check-desktop-apps.sh), run inside that
desktop, presses the shortcut with text selected in each of those applications and says what
the reader took. `--stop` ends the desktop.

## macOS

**All of this has only been run on a CI runner** (GitHub's `macos-15`: macOS 15.8.3 on an Apple
processor), by scripts. There is no Mac here: nobody has used it on one, and nothing was heard.
The application is signed ad hoc, not with a Developer ID, and is not notarized, so it is not
published; it can be built.

### What there is

- **The reader**, with the same windows as on Windows. The shortcut is one of the system's hot
  keys. The selected text is asked of the application in front through the accessibility
  interface, which changes nothing; an application that does not expose its text is sent
  Command+C, and the clipboard is put back. Both need the **Accessibility** permission
  (System Settings > Privacy & Security > Accessibility), and the reader says so when it has
  not been given.
- **The voices in the system's voice list.** The application carries a speech synthesis
  extension, and the first time the reader is opened it gives the system a small program
  (`utts-voices-relay`, a launch agent that the system starts when a voice is used and at no
  other time) through which that extension reaches the service. From then on the voices of
  the installed models are voices of the Mac, also with the reader closed; speaking with one
  starts the service. They are named `UTTS <model> <voice>`, with the language after the name
  when several voices share it: `UTTS Kokoro 82M (Q8) Dora (Spanish (Spain))`.

  ```sh
  say -v '?' | grep '^UTTS'
  say -v "UTTS Kokoro 82M (Q8) Alloy" "Hello from the system's own speech."
  ```

  *Settings > Offer the voices to macOS and its applications* turns them off, and so does
  `utts-reader --system-voices off`; do that before throwing the application away, or the
  agent's file stays in `~/Library/LaunchAgents`. Only `say` has been tried: VoiceOver, Spoken
  Content and other applications have not.
- **`Universal TTS Reader.app`**, in a disk image: the reader, the service, `utts`, the engine
  library and the parts of Qt the reader uses, for Apple processors and macOS 13.3 or later.
  `utts` is inside it: `"/Applications/Universal TTS Reader.app/Contents/MacOS/utts"`.

What was run, and what was not, is in [PROGRESS.md](PROGRESS.md#phase-6--macos) and
[COMPATIBILITY.md](COMPATIBILITY.md).

### Build it and make the application

With Xcode's command line tools, CMake 3.21 or later and Python 3 for the script that
downloads Qt (`python3` has to be one that aqtinstall 3.3 has packages for: 3.12 is, the
newest may not be):

```sh
git clone https://github.com/0xShug0/audio.cpp ../audio.cpp
sh scripts/build-audiocpp.sh --source ../audio.cpp --cpu-arch baseline   # the engine, once
sh scripts/install-qt.sh                                                 # Qt 6.8.3, from the Qt Project
CMAKE_PREFIX_PATH="$PWD/build/tools/qt/6.8.3/macos" sh scripts/build.sh --desktop
sh scripts/package-macos.sh --build-dir build/release                    # the application and its .dmg

open build/release/package/UniversalLocalTTS-*.dmg    # drag the application to Applications, open it
"/Applications/Universal TTS Reader.app/Contents/MacOS/utts" pull         # Kokoro, 190 MB
```

An application built this way is signed ad hoc. On the Mac that built it, it opens; one
downloaded from somewhere else is refused by Gatekeeper until it is allowed by hand in
*System Settings > Privacy & Security*, which has not been tried here. An ad hoc signature
is a new one in each build, so macOS asks for the Accessibility permission again after each.
`package-macos.sh --identity "Developer ID Application: ..." --app-group <team id>.<name>`
signs with a certificate instead; that has never been run. The engine runs on the processor:
the Metal backend of audio.cpp is not built.

Without the reader and the application, `sh scripts/build.sh` needs no Qt, and
`sh scripts/build.sh --no-service --test` builds and tests everything that does not need the
engine. The programs are then in `build/release/bin`.

### Test it

On a Mac you use, only the first of these: it keeps its settings and models in folders of its
own, talks to a service of its own and plays nothing. It does open its copy of the reader for
a moment, asks System Events about it (macOS may ask whether the terminal may do that), and
macOS learns of the extension of that copy until the test tells it to forget it, at the end.

```sh
sh tests/macos/smoke-package.sh --dmg build/release/package/UniversalLocalTTS-*.dmg --models-dir <folder with the models>
```

[tests/macos/smoke-voices.sh](tests/macos/smoke-voices.sh) is for a machine made for tests,
which is what `--throwaway-machine` says: it puts the application in `/Applications`, uses the
real settings folder and launch agents of the user, and speaks through the system's voices
with `say`. It refuses to run where the program is already installed. CI runs both.

## Continuous integration

[.github/workflows/ci.yml](.github/workflows/ci.yml) builds and tests every change on Windows,
Linux and macOS: on one hand everything that does not need the engine, and on the other the full
service, which builds audio.cpp, downloads Kokoro, runs the real-audio tests and finishes with an
end-to-end test of the service (`scripts/smoke.ps1` and `scripts/smoke.sh`, which also work
locally). On Windows it also builds the reader and the SAPI 5 engine, runs their tests, registers
the voices in the system's list of the runner and speaks through them (`scripts/smoke-sapi.ps1`).
On Linux it builds the reader, runs its tests in a virtual desktop, builds the Debian package
and installs, uses and removes it. On macOS it builds the reader with the Qt of the Qt
Project, runs its tests on the desktop of the runner, builds the application and its disk
image, puts the application in `/Applications` and speaks through the system's voices
(`tests/macos/smoke-voices.sh`), and uses the application from its disk image
(`tests/macos/smoke-package.sh`); the disk image is kept with the run for 14 days.
On Windows it then builds the installer and, on that throwaway machine, installs it, uses it and removes
it. Without questions: with the models moved to another drive, with the desktop shortcut and
the start at sign-in, and for all users, with the voices of that copy in the system's voice
list. And through the wizard page by page: to the end, with the download skipped, and with a
download that fails. The installer, which CI cannot sign, and the pictures of the wizard's pages
are kept with the run for 14 days.

The tests of the reader open small windows, type a key combination no keyboard has
(Ctrl+Alt+F22) and borrow the clipboard for an instant, putting it back. They play into a silent
audio device: setting `UTTS_AUDIO_BACKEND=null` does the same for `utts` and `utts-reader`.
[scripts/check-selection.ps1](scripts/check-selection.ps1) checks the capture of the selection
against Notepad, the console and Edge; it opens those applications, so it is run by hand.

## Configuration

Without any configuration it works with conservative values. The file is `config.json`:

| System | Configuration and token | Models |
|---|---|---|
| Windows | `%LOCALAPPDATA%\UniversalTTS\` | `%LOCALAPPDATA%\UniversalTTS\models\` |
| Linux | `~/.config/universal-tts/` | `~/.local/share/universal-tts/models/` |
| macOS | `~/Library/Application Support/UniversalTTS/` | `…/UniversalTTS/models/` |

`utts-service --print-config` shows the effective configuration. The most useful keys:

| Key | Default | What it is for |
|---|---|---|
| `model_dirs` | the user's models directory | Where to look for models, in the audio.cpp layout |
| `backend` | `cpu` | `cpu`, `cuda`, `vulkan`, `metal` or `best`. `cpu` and `cuda` have been run; `cuda` needs an engine library built for it, see [below](#on-an-nvidia-graphics-card) |
| `threads` | `0` | Inference threads; 0 = physical cores, 8 at most |
| `idle_unload_seconds` | `300` | Unload the model after this long without use; 0 = never |
| `max_loaded_models` | `1` | Models loaded at the same time; the least used one goes out first |
| `min_free_memory_mb` | `256` | Memory that must remain free after loading a model |
| `rest_enabled`, `rest_port` | `true`, `7701` | REST API |
| `rest_allowed_origins` | `[]` | Web origins that may call the API. Empty: none |
| `rest_require_token` | `false` | Require the token for synthesis as well |
| `rest_allow_remote` | `false` | Allow listening outside `127.0.0.1` (always with the token) |

`utts-service --profile low-power` and `--profile performance` apply two presets.

The default model, `backend`, `device`, `threads` and the three memory limits can also be changed
while the service runs, and the change is written into `config.json` next to what was there:

```sh
utts config                                  # what they are now, and where they are kept
utts config default_model supertonic-3       # the model that speaks when none is named
utts config threads 4 idle_unload_seconds=600
```

The reader has the same under *Settings*, on the *Speech engine* page, and the REST API as
`/api/config`. Everything else, the keys of the REST API among them, is read when the service
starts.

### Where the models are kept

In the folder of the table above unless something says otherwise. What says otherwise, the
first that applies:

1. `--models-dir <dir>` on the command line of `utts-service`, which can be given more than once.
2. `model_dirs` in the user's `config.json`. Models are installed into the first folder of the
   list; the others are only looked into.
3. `install.json` next to the programs, which the Windows installer writes with the folder
   that was chosen in it, when that is not the default one:
   `{"models_dir": "E:\\Speech\\models"}`.

The folder can be changed while the service runs, and the models that are installed move with
it:

```sh
utts config models_dir                       # where they are now
utts config models_dir "E:\Speech\models"    # move them there; any drive, the folder is created
```

The reader does the same from *Tools > Models > Change folder...*, and the REST API with
`models_dir` in `POST /api/config`. Within a drive the files are renamed, which takes no time;
to another drive they are copied, and the originals are deleted once every file of the model
is in place, so a model that cannot be moved whole stays whole where it was. What an
interrupted download left moves as well, and goes on from where it was. Nothing that is
already in the new folder is written over: a model whose files are there stays where it was,
and is still found. The old folder is removed when nothing is left in it. The change is
refused while a model is being downloaded, and is written into `config.json` as the first
folder of `model_dirs`.

The folder may have any letters in its name (`D:\modelos niño`, `E:\音声`) on Windows 10
version 1903 and later, which is where it was tried. The engine reads the names of its files
in the code page of its process, and the service makes that UTF-8, which older versions of
Windows do not let a program do; there the service falls back on the system's code page and
on short file names, and says so when a folder cannot be used. That fallback has not been
tried on such a version.

### Several copies on one machine

Three things keep a copy of the program from getting in another's way, and are what the tests
and the installer use:

| | What it does |
|---|---|
| `UTTS_DATA_DIR=<full path>` | One folder for everything the programs keep for the user: `config.json`, the token, the default models folder and the reader's settings and history |
| `UTTS_ENDPOINT=<name>`, or `--endpoint` | A service of its own, next to the usual one. It still needs a REST port of its own (`rest_port`) |
| `utts --own <command>` | Talk only to a service that was started from the folder this `utts` is in; when the one that runs is another copy's, do nothing and end with exit code 3. `utts stop --own` leaves another copy's service running |

## Documentation

| Document | Contents |
|---|---|
| [PLAN.md](PLAN.md) | Phases, tasks and acceptance criteria |
| [PROGRESS.md](PROGRESS.md) | What is done and verified, and what is not |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Components, processes, IPC, security, decisions |
| [COMPATIBILITY.md](COMPATIBILITY.md) | What has been tested on each system and application |
| [BENCHMARKS.md](BENCHMARKS.md) | Real measurements of latency, speed and memory |
| [LICENSES.md](LICENSES.md) | Licenses of the code, the dependencies and the models |
| [docs/api/](docs/api/README.md) | REST API: OpenAPI, OpenAI compatibility, security, examples |
| [docs/research/](docs/research/) | Analysis of audio.cpp, Parrot, VoiceGarden-SAPI, Speech Dispatcher and macOS |
| [docs/proposals/](docs/proposals/audio-cpp-upstream.md) | Changes that would be worth proposing to audio.cpp |

## License

The code of this project is under the **Apache License 2.0** ([LICENSE](LICENSE); the reasons
are in [LICENSES.md](LICENSES.md)). The binaries
that include eSpeak-ng, which is required for Kokoro's phonemization, are distributed under
**GPL-3.0-or-later**. MP3 is written with the LAME encoder (LGPL). Each model has its own
license, which is shown before the model is downloaded. The license texts are staged next to the
programs, in `licenses/`; the Windows installer shows a summary of them before it installs
anything, and carries the source of eSpeak-ng. It also carries Microsoft's Visual C++ runtime,
which is not free software: many free programs do the same, and whether a GPL program may is
a question with two answers, explained in [LICENSES.md](LICENSES.md#the-visual-c-runtime-next-to-gpl-programs-an-open-question).
