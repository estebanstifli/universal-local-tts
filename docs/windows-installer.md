# The Windows installer

How to install it in four steps is in the [README](../README.md#install-on-windows). This page has the rest:
what each page does, installing without questions, and installing for all users.

`UniversalLocalTTS-<version>-windows-x64-setup.exe` holds the programs and no voice model. From
version 0.1.2 the speech engine in it speaks with every model of its project, not only with the
four of earlier versions, chooses its code for the processor it finds, and can use a graphics
card through Vulkan where the driver has it; that makes the installer some 12 MB larger, and
the installed program about 160 MB instead of 75.

What it does:

- It installs **for the user who runs it, without administrator rights**, into
  `%LOCALAPPDATA%\Programs\Universal Local TTS` or the folder you choose, on any drive.
- It asks, on a page of its own, for **the folder of the voice models**, which is apart from
  the program and can be on any drive. See
  [Where the models are kept](configuration.md#where-the-models-are-kept).
- It asks **which models to download**: Kokoro is ticked, and the other three models this
  project has tried are listed with their size and license. The rest of the catalog is in the
  reader, under *Tools > Models*. They are downloaded once the program is in place, by
  the service itself, which checks every file against its SHA-256. The download shows how far
  it is and can be skipped; the reader continues it later. A download that fails does not undo
  the installation: the installer says so, and the reader goes on with it.
- It starts the service once, to see that it works on this computer, and stops it again:
  nothing is left running that you did not start. The last page offers to start the reader.
- A desktop shortcut and starting the reader when you sign in are offered, both unticked.

Running a newer installer updates the program: the reader and the service of that copy are
asked to end, the files are replaced, and the models stay as they are and where they are.

Removing it, from Windows' list of installed programs or with *Uninstall...* in the reader's
settings (*Reader > Application*, from version 0.1.3), asks two questions: whether to delete
the voice models, and whether to delete the settings and the reader's history. Both are kept
unless you say otherwise. Two things stay behind in any case: when the models are kept in a
folder that is not the default one, a one-line file `%LOCALAPPDATA%\UniversalTTS\models-folder.txt`
that names it, so that the next installation finds them; and the engine's own copy of the
eSpeak NG data, about 18 MB in `%LOCALAPPDATA%\audio.cpp\espeak-data`, which the engine writes
by itself and can be deleted by hand.

Without questions, for scripts:

```powershell
.\UniversalLocalTTS-0.1.3-windows-x64-setup.exe /VERYSILENT /SUPPRESSMSGBOXES `
    /DIR="D:\Programs\Universal Local TTS" /MODELSDIR="E:\Speech\models" /MODELS=kokoro-82m,phonon-31m-en
```

| Parameter | What it does |
|---|---|
| `/DIR="..."` | The folder of the program |
| `/MODELSDIR="..."` | The folder of the voice models, as a full path |
| `/MODELS=a,b` | The models to download, by their names in the catalog, among the four the installer lists; `/MODELS=none` for none. Without it: Kokoro on a first installation, nothing on an update |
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
[registering the system voices](system-voices.md) is safe; the installer does not
register them itself.

The installer is in English only. What was checked, and where, is in
[COMPATIBILITY.md](../COMPATIBILITY.md#the-windows-installer).
