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
