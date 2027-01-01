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
them. The four models this project tried come first; the rest of the list, more than two
hundred that a box at the top searches, is every other model the engine can speak with, as its
makers describe it. One of those is tried on this computer when its download ends, which takes
from seconds to minutes: the window then says whether it works here, where it was tried, and
whether it speaks with the voice of a recording ([the voice folder](configuration.md#the-voice-folder)),
and *Try it again* repeats that. The same window says which folder the models are installed in, and *Change folder...*
moves them to another one, on any drive.

Select text in any application and press **Ctrl+Alt+R**. While a text is being read,
**Ctrl+Alt+P** pauses and resumes and **Ctrl+Alt+S** stops; those two are left to other programs
the rest of the time. The shortcuts, the voice, the speed and everything else are in *Settings*,
from the icon in the notification area or from the window. Its *Speech engine* page holds what
belongs to the service and not to the reader: the default model, what the models run on (the
graphics cards are listed by their names, and *Automatic* is the one with the most memory of
its own), the processor threads and how long a model stays in memory. *Check this computer*, on
the same page, measures the model of the reader's voice on the processor and on each card,
says which is fastest and whether it keeps up with the playback, sets the service to it with
*Use the fastest*, and gives the result as text with *Copy the report*, to paste where help is
asked for.

On Windows the voices of the system are in the list of voices too, under *Voices of Windows*:
nothing to download, and they speak at once on a computer where the models are slow.

The window has a toolbar with what is done most: open a text file, read the clipboard, read the
selection, save the text as audio, and the windows of the recorded voices, the models, the
history and the settings. The same commands are in the menus and in the menu of the icon in the
notification area.

- The selection is read through the system's accessibility interface, which changes nothing in
  the application. Only when an application exposes no text at all does the reader send it
  Ctrl+Insert and put the clipboard back, format by format; that fallback can be turned off, and
  it is never used in a terminal. Password fields are never read.
- The texts that were read are kept for 30 days in a history, in
  `%LOCALAPPDATA%\UniversalTTS\Reader\history.sqlite`, a plain SQLite file. *Settings* turns
  the history off, changes how long it keeps things and clears it.
- Closing the reader does not stop the service, and the reader starts it when it is not running.
- A copy that the Windows installer put on the computer has *Uninstall...* in *Settings*, on
  the *Reader* page: it starts the same uninstaller as Windows' list of installed programs,
  which asks before it removes anything, and whether to delete the models and the settings too.

## Recorded voices

Some models read with the voice of a recording: ten seconds of somebody talking are enough for
them to read any text in that voice. *Tools > Recorded voices* lists the recordings there are,
the six that come with the program (synthetic voices, nobody's) and the user's own, and says
which installed models read with each.

- **Record a voice...** shows a short text to read aloud and records the default microphone for
  thirty seconds at most, drawing what it hears as it comes. What was said is kept with the
  recording, because some models need the words: whoever says something else writes it in the
  box.
- **Add a recording...** takes a WAV file instead: one person speaking, without music, of ten
  minutes at most.
- The sound is then drawn as a wave, with **a box around the part that is kept**. The program
  puts the box around the voice, without the silence before and after it; its edges are dragged
  to leave out a noise, a cough or more silence, the box is moved whole by its middle, and
  dragging outside it draws another. With the keyboard, Left and Right move where it begins
  and, with Shift, where it ends, a tenth of a second at a time (a second with Ctrl). From two
  to thirty seconds are kept: of a longer file, the thirty that the box is moved over. *Trim to
  the voice* puts the box back where the program had it. **Listen** plays what is inside the
  box, as loud as it will be kept (a quiet voice is made louder), and a line shows where the
  sound is.
- A voice gets a name, a language and, optionally, a gender. It is saved only after its user
  ticks that **the voice is their own, or that the person who speaks has given permission to
  copy it**; the date of that is kept with the recording.
- **Read with it** makes that voice the reader's, through an installed model that speaks with
  recordings, and says a sentence in it. With several such models, the voice is listed once for
  each in the voice list. When no installed model speaks with recordings, the window says so
  and *Find a model...* opens the list of models on the ones that do (a search for
  "recorded voice").
- **Listen** plays the recording itself, and **Delete...** removes one of the user's with
  everything kept about it. The recordings are files in [the voice folder](configuration.md#the-voice-folder).

The microphone is used only while that window records, and the recording stays on the
computer. macOS asks for permission the first time.

Everything the reader says is artificial speech. The audio files it saves (*File > Save as
audio*) say so in a mark that other programs read, with the model that spoke; what is asked of
whoever copies a voice or shares such speech is in *Help > Artificial voices and the law* and
in [LICENSES.md](../LICENSES.md#artificial-speech-copied-voices-and-the-european-ai-act).

## Other copies and the command line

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
