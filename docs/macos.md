# macOS

**All of this has only been run on a CI runner** (GitHub's `macos-15`: macOS 15.8.3 on an Apple
processor), by scripts. There is no Mac here: nobody has used it on one, and nothing was heard.
An application signed with a Developer ID and notarized by Apple has been made and tested in
CI, on 29 December 2026, and is in each release since 0.1.1 as an experimental download. It can also be
built, signed ad hoc.

## What there is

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

What was run, and what was not, is in [PROGRESS.md](../PROGRESS.md#phase-6--macos) and
[COMPATIBILITY.md](../COMPATIBILITY.md).

## Build it and make the application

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
signs with a certificate instead; CI does that, and has Apple notarize the disk image, when a
run is started by hand with `sign_macos`. The engine runs on the processor:
the Metal backend of audio.cpp is not built.

Without the reader and the application, `sh scripts/build.sh` needs no Qt, and
`sh scripts/build.sh --no-service --test` builds and tests everything that does not need the
engine. The programs are then in `build/release/bin`.

## Test it

On a Mac you use, only the first of these: it keeps its settings and models in folders of its
own, talks to a service of its own and plays nothing. It does open its copy of the reader for
a moment, asks System Events about it (macOS may ask whether the terminal may do that), and
macOS learns of the extension of that copy until the test tells it to forget it, at the end.

```sh
sh tests/macos/smoke-package.sh --dmg build/release/package/UniversalLocalTTS-*.dmg --models-dir <folder with the models>
```

[tests/macos/smoke-voices.sh](../tests/macos/smoke-voices.sh) is for a machine made for tests,
which is what `--throwaway-machine` says: it puts the application in `/Applications`, uses the
real settings folder and launch agents of the user, and speaks through the system's voices
with `say`. It refuses to run where the program is already installed. CI runs both.
