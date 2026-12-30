# Linux

The service, the command line, the reader and a Speech Dispatcher module build and pass their
tests on Ubuntu 24.04 (g++ 13.3, Qt 6.4.2), and a Debian package installs them. **All of it has
been run in a Docker container only**: the reader on an X server that draws nowhere, the sound
into a PulseAudio sink that plays nowhere, recorded and measured. Nobody has yet used it on a
real Linux desktop or heard it there, and no Linux package is published: it is built from the
source.

## What there is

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

## Build it and make the package

On Ubuntu 24.04:

```sh
sudo apt install build-essential cmake ninja-build pkg-config git python3 libcurl4 \
    qt6-base-dev libqt6sql6-sqlite libxcb1-dev libxcb-keysyms1-dev libxcb-xtest0-dev dpkg-dev \
    libvulkan-dev spirv-headers glslc

git clone https://github.com/0xShug0/audio.cpp ../audio.cpp
sh scripts/build-audiocpp.sh --source ../audio.cpp --cpu-arch portable --backend vulkan   # the engine, once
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

The engine is built with every family of models that synthesizes speech, which takes a long
while; `--models kokoro_tts,supertonic,kitten_tts,pocket_tts` builds only what the four models
this project tried need. `--cpu-arch portable` puts the code for each generation of processor, and
the Vulkan backend, in libraries of their own beside the engine's, which the package carries;
the last three packages of the list above are only for that backend, and `--backend cpu`
does without them. The package recommends `libvulkan1`, and the engine runs on the processor
where it or a graphics driver with Vulkan is missing. **The Vulkan backend has not been
loaded on Linux by anybody**: the container it was built and packaged in has no graphics card.

Without the reader and the package, `sh scripts/build.sh` needs only a compiler with C++20,
CMake 3.21 or later and make or Ninja; the programs are then in `build/release/bin`.
`sh scripts/build.sh --no-service --test` builds and tests everything that does not need the
engine (core, IPC and REST servers, SDK, CLI) without audio.cpp having been built. Downloading
a model uses the system's libcurl (`libcurl.so.4`).

## Test it, in a container

```sh
sh scripts/docker/run-linux-tests.sh --audiocpp-source ../audio.cpp --models-dir <folder with the models>
```

builds an Ubuntu 24.04 image ([scripts/docker/linux-test.Dockerfile](../scripts/docker/linux-test.Dockerfile))
and, inside it, the engine, the programs and the package; runs the four test suites, the
reader's in a virtual desktop ([tests/linux/run-desktop-tests.sh](../tests/linux/run-desktop-tests.sh):
Xvfb, openbox and a notification area, with the shortcuts typed into that X server); and then
installs the package, speaks with `utts` and with `spd-say` into a sink that plays nowhere and
measures what came out, starts the reader by its name and has it read a file, and removes the
package ([tests/linux/smoke-package.sh](../tests/linux/smoke-package.sh)). It works from Windows,
with Docker Desktop and Git Bash, which is how it was run. On a Linux machine,
`sh scripts/build.sh --desktop --test` runs the same suites, the reader's inside Xvfb when it
and openbox are installed.

## Try it by hand, in a container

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
[tests/linux/check-desktop-apps.sh](../tests/linux/check-desktop-apps.sh), run inside that
desktop, presses the shortcut with text selected in each of those applications and says what
the reader took. `--stop` ends the desktop.
