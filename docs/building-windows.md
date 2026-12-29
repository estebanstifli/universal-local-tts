# Build it on Windows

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

## On an NVIDIA graphics card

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
paragraph comes in 0.07 to 0.5 s ([BENCHMARKS.md](../BENCHMARKS.md#on-a-graphics-card-cuda)). The
service turns off one optimization of the engine, ggml's "CUDA graphs", because with it the
process crashed inside the driver now and then; `UTTS_CUDA_GRAPHS=1` in the service's
environment leaves it on.

## Building the installer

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

## Signing, and making a release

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
