# The reader

`utts-reader` reads the selected text of any application. This page describes it on Windows;
what is different elsewhere is in [Linux](linux.md) and [macOS](macos.md).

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
