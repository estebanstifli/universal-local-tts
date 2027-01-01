# Configuration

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
| `backend` | `cpu` | `cpu`, `cuda`, `vulkan`, `metal` or `best`. `cpu`, `cuda` and `vulkan` have been run. The packaged engine has `vulkan`, for the graphics cards of any maker: when it is chosen, every installed model is tried on the card first, and one that does not work there stays on the processor. `cuda` needs an engine library built for it, see [Build it on Windows](building-windows.md#on-an-nvidia-graphics-card-with-cuda) |
| `device` | `-1` | Which graphics card, as the speech engine counts them (`utts devices` lists them by name). `-1` leaves it to the service: the card with memory of its own that has the most of it. See [Which graphics card](#which-graphics-card) |
| `threads` | `0` | Inference threads; 0 = physical cores, 8 at most |
| `idle_unload_seconds` | `300` | Unload the model after this long without use; 0 = never |
| `max_loaded_models` | `1` | Models loaded at the same time; the least used one goes out first |
| `min_free_memory_mb` | `256` | Memory that must remain free after loading a model |
| `system_voices` | `true` | Offer the voices the operating system brings as one more model. See [The voices of the system](#the-voices-of-the-system) |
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

## Which graphics card

A laptop often has two: the graphics that are part of the processor, which share the memory of
the computer, and a card with memory of its own. The speech engine counts them in an order of
its own, which is not the order the system lists them in, and through Vulkan the graphics of
the processor have been slower than the processor itself. So the cards go by their names, and
the service chooses unless it is told:

```sh
utts devices                 # the cards as the engine counts them, and what the models run on now
utts config device 1         # that card
utts config device auto      # the service chooses again (-1)
```

With `device` at `-1`, a backend such as `vulkan` means the card with memory of its own that
has the most of it, and the first device of the backend when no card has any. `backend: best`
means such a card through whichever backend finds one, and the processor when there is none:
graphics that share the memory of the computer are used when they are named, and not
otherwise. A `config.json` written by an earlier version, with `"device": 0` in it, keeps
meaning the first card until it is changed.

The reader shows the same list under *Settings > Speech engine > Graphics card*.

## Check this computer

Which is fastest for a model, the processor or a card, and with how many threads, is measured
and not guessed:

```sh
utts check                   # with the default model; `utts check kokoro-82m -v ef_dora` with another
utts check --apply           # and set the service to the fastest
utts check --last            # what the last check found, without running it again
```

The service loads the model on the processor (with the threads of the settings, and with half
of them), on each card the engine lists and on what the settings name, each in a program of
its own so that a driver that stops on a model stops only that. It has it read a few sentences
without sound, and reports how long the first one takes and how fast the rest come: `fast`,
`keeps_up`, or `slow` when speech takes longer to make than to hear. A card has to be a fifth
faster than the processor to be preferred to it. Nothing is read aloud while a check runs, and
a text that is asked for stops it. The result is kept, and until the model has spoken with
those settings it is what its first text is planned with.

The answer ends in a report as text, with the parts of the computer and the figures and no name
of a person or folder, to paste where help is asked for. The reader has it under *Settings >
Speech engine > Speed*, with *Use the fastest* and *Copy the report*; the REST API as
`/api/check`.

When no setting makes a model keep up with its own playback, the service stops cutting its
sentences to start sooner: after a short opening it hands the model whole sentences (up to the
most the model takes at once), so the waits fall between sentences and not in the middle of
one. A lighter model, or the voices of the system, read without waits on the same computer.

## The voices of the system

On Windows the voices the system brings (SAPI 5 and OneCore: the ones Narrator and other
programs speak with, and any that were added to it) are offered as one more model,
`system-voices`, next to the downloaded ones. There is nothing to download; they speak at once
on any computer, which makes them the thing to choose where no model keeps up. They are in
every list of voices (`utts voices --model system-voices`), are asked for as
`system-voices/microsoft-zira-desktop`, can be the default model, and are spoken through the
same service as everything else, so the reader, the REST API and the saved audio work with
them. They are not used in the place of a model that is not installed: a request that names
no voice still says that no model is there.

The voices this program adds to the system ([System voices](system-voices.md)) are left out of
that list, and are not registered a second time. `"system_voices": false` in `config.json`, or
`utts-service --no-system-voices`, turns the model off. Linux and macOS have no such model yet.

## Where the models are kept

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

## The voice folder

Some models have no voice of their own, or have one and can also imitate another: they speak
with a recording of somebody talking. The program comes with six short ones, made with its own
Kokoro voices, so that such a model can be tried the moment it is installed. A recording of
your own is added in the reader, in [*Tools > Recorded voices*](reader.md#recorded-voices),
at the microphone or from a WAV file. What the reader writes is a file in the folder `voices`
next to `config.json`, and a file can be put there by hand just as well:

```
voices/
  maria.wav          a few seconds of clean speech, one speaker; WAV, 16-bit or float
  maria.json         optional: {"name": "María", "language": "es-ES", "gender": "female",
                                "consent": "2026-12-29T16:20:00Z"}
  prompt_text        one line for each recording: maria|The words said in maria.wav.
```

`consent` is written by the reader: the moment its user confirmed that the voice was their own
or that they had the permission of the person who speaks. Thirty seconds is the longest a
recording should be; the reader keeps the first thirty of a longer one.

It is the layout of audio.cpp's `--voice-dir`. Some models need the words of the recording and
do not list a recording that has none. `utts recordings` shows what is there and where the
folder is; after adding a file, `utts refresh` reads the folder again, and `maria` is then a
voice of every installed model that reads with recordings: `utts speak "Hola." -m <model> -v maria`.
A recording of yours with the name of one that came with the program takes its place.

**A recording of a person is that person's voice.** Use one only with their consent, and say
that speech made with it is artificial when you share it: see
[Artificial speech, copied voices and the European AI Act](../LICENSES.md#artificial-speech-copied-voices-and-the-european-ai-act).

## Several copies on one machine

Three things keep a copy of the program from getting in another's way, and are what the tests
and the installer use:

| | What it does |
|---|---|
| `UTTS_DATA_DIR=<full path>` | One folder for everything the programs keep for the user: `config.json`, the token, the default models folder and the reader's settings and history |
| `UTTS_ENDPOINT=<name>`, or `--endpoint` | A service of its own, next to the usual one. It still needs a REST port of its own (`rest_port`) |
| `utts --own <command>` | Talk only to a service that was started from the folder this `utts` is in; when the one that runs is another copy's, do nothing and end with exit code 3. `utts stop --own` leaves another copy's service running |
