# Continuous integration

[.github/workflows/ci.yml](../.github/workflows/ci.yml) builds and tests every change on Windows,
Linux and macOS: on one hand everything that does not need the engine, and on the other the full
service, which builds audio.cpp with every family of models that synthesizes speech (on
Windows and Linux as the packages carry it: one library for each generation of processor and
the Vulkan backend, for which the Vulkan SDK is downloaded and checked; on macOS for the
processor alone), downloads the four models this project tried, runs the real-audio tests and
finishes with an end-to-end test of the service (`scripts/smoke.ps1` and `scripts/smoke.sh`, which also work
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
[scripts/check-selection.ps1](../scripts/check-selection.ps1) checks the capture of the selection
against Notepad, the console and Edge; it opens those applications, so it is run by hand.
