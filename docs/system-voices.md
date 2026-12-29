# System voices, SAPI 5 (Windows)

The voices for Speech Dispatcher are in [Linux](linux.md), and those of the macOS voice list in
[macOS](macos.md).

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
  is where the installer puts the program [with `/ALLUSERS`](windows-installer.md).
- The engine DLLs contain no model: they ask the service, which they start when it is not
  running. The first sentence after a while waits for the model to load.
- These voices are for SAPI 5 programs. The newer Windows speech system (OneCore), which is
  where Chrome and Edge take their voices from, only accepts voices signed by Microsoft. NVDA,
  Narrator, Balabolka and Office have not been tried yet.
- `utts-sapi register --dev` registers for the current user without administrator rights and
  outside the system's list: only for programs that open a voice by its token name, and for
  tests. The engine reports its failures to a debugger; with `UTTS_SAPI_DEBUG=1` it also writes
  them to the standard error of the program that is speaking.
