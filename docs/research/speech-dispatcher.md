# Speech Dispatcher and the Linux desktop

Analysis of [brailcom/speechd](https://github.com/brailcom/speechd) at HEAD `019abfa` (0.12.0),
read from the code cloned in `references/speechd`. None of this has been run: these are readings
of code and documentation. Features in HEAD may be missing from the versions in distributions.

## How an output module is written

There are three routes (`doc/speech-dispatcher.texi:3131-3152`):

1. **Text protocol over stdin/stdout.** The server runs `sd_<name> <config file>`.
2. **`libspeechd_module`**: `module_main.c`, `module_readline.c` and `module_process.c`, under
   BSD-2.
3. **`sd_generic`** with a `<name>-generic.conf` file that launches a shell command per sentence.
   It gives no marks and starts one process per utterance.

### Protocol

Startup sequence: `INIT`, `AUDIO`, `LOGLEVEL`, `LIST VOICES` (`src/server/module.c:533-635`).
Only LF is used. The server looks at the first digit of the response and reads with no timeout.

| Command | Response |
|---|---|
| `INIT` | `299-<message>` and `299 OK LOADED SUCCESSFULLY`; if it fails, `399-<message>` and `399 ERR CANT INIT MODULE` |
| `AUDIO`, `SET`, `LOGLEVEL` | `207`/`203` to receive; `key=value` lines; `.`; then `203 OK …` |
| `SPEAK`, `CHAR`, `KEY`, `SOUND_ICON` | `202 OK RECEIVING MESSAGE`; text; `.`; then `200 OK SPEAKING` or `301 ERROR CANT SPEAK` |
| `STOP`, `PAUSE` | No response; only events |
| `LIST VOICES [language [variant]]` | `200-name\tlanguage\tvariant` lines and `200 OK VOICE LIST SENT` |
| `QUIT` | `210 OK QUIT` and exit; SIGKILL after 1 s |

- Lines that start with `.` arrive with an extra dot that has to be removed.
- A module without a voice list is discarded (`module.c:624-635`).
- Events: `701 BEGIN`, `702 END`, `703 STOP`, `704 PAUSE`, `700-<name>` + `700 INDEX MARK`,
  `705` audio.

### Audio through the server

Available since version 0.11. The server first sends an `AUDIO` block with only
`audio_output_method=server`; answering `203` accepts it (`src/server/output.c:768-799`).

Frame (`src/modules/module_process.c:76-128`):

```
705-bits=16
705-num_channels=1
705-sample_rate=24000
705-num_samples=N
705-big_endian=0
705-AUDIO<NUL><escaped PCM>\n
705 AUDIO
```

- Bytes `0x0A` and `0x7D` are escaped as `0x7D, byte^0x20`.
- It is best to send mono: the queue copies `bits/8 × num_samples` bytes without counting channels
  (`src/common/speak_queue.c:246`).
- A single format per utterance.
- The server plays at a fixed volume, so the volume is applied by the module.
- Writes block when the server's queue is full, which gives natural backpressure.

### Settings, SSML and events

- `SET` precedes each message: `rate`, `pitch`, `volume` in −100..100; `voice` (male1…),
  `language`, `synthesis_voice`.
- The server expands symbols and forces `punctuation_mode=none`.
- The content of `SPEAK` is always SSML. The server wraps the text in `<speak>`, escapes
  `< > &` and inserts `<mark name="__spd_N"/>` after each end of sentence
  (`src/server/index_marking.c:49-120`).
- Event rules: nothing before `200 OK SPEAKING`; then `701`, audio and marks in order, and a
  single final event `702`, `703` or `704`.
- With audio through the server, the server times the marks by their position in the queue: the
  module only interleaves them between `705` frames.

### Stopping and pausing

- `STOP` and `PAUSE` arrive in the middle of an utterance: stdin has to keep being read while
  synthesizing.
- After `STOP` exactly one final event has to be emitted. The example skeletons emit `703` and
  then `702`; the server discards the extra one. It should not be copied.
- The asynchronous skeleton calls `module_readline` from two threads over static buffers without a
  lock. It should not be copied either.

### Installation

- Binary `sd_<name>` in `~/.local/libexec/speech-dispatcher-modules/` or in
  `${libexecdir}/speech-dispatcher-modules/`.
- Configuration `<name>.conf` in `~/.config/speech-dispatcher/modules/` or
  `/etc/speech-dispatcher/modules/`.
- Autodetection only works if there is no `AddModule` line at all. Adding one disables it for
  the other modules.
- Tests: `spd-say -O`, `spd-say -o utts -L`, `spd-say -w -o utts -l es "hola"`.

**Measured on 28 December 2026, with the module written:** the Speech Dispatcher that Ubuntu
24.04 ships (0.12.0-rc2) does not list a module placed in
`~/.local/libexec/speech-dispatcher-modules/`; it lists it when it is in
`/usr/lib/speech-dispatcher-modules/`, which is where the Debian package puts a link to it.
With no `AddModule` line and no configuration file of its own, the module was detected and
spoke. See [tests/linux/smoke-speechd.sh](../../tests/linux/smoke-speechd.sh).

### License

- `libspeechd_module` and the skeletons: BSD-2, they expressly allow proprietary modules.
- `module_utils*.c`: LGPL-2.1+, requires GLib and dotconf.
- The server: GPL-2+. The pipe boundary avoids propagation (`README.md:189-191`).
- A custom implementation of the protocol has no restriction and does not need GLib.

### Orca

It uses SSML mode with one mark per word, subscribes to BEGIN, END, CANCEL and INDEX_MARK and
advances continuous reading with END. The module needs a fast STOP, low latency to first audio,
a correct END, support for `CHAR` and to tolerate arbitrary mark names.

## Existing neural modules

| Project | Engine | Architecture | License |
|---|---|---|---|
| `src/modules/piper.cpp` (in the tree) | libpiper | Native, synchronous, audio through the server, no marks | LGPL-2.1+ |
| `src/modules/kitten_*.c` (in the tree) | KittenTTS on ONNX Runtime | Native with threads and marks | MIT |
| [gtubolcev/linux-tts](https://github.com/gtubolcev/linux-tts) `sd_audiocpp` | **audio.cpp** (Piper, Kokoro, Pocket, Supertonic) | In-process, in C | GPL-3.0-or-later |
| [AACTools/VoiceGarden-SPD](https://github.com/AACTools/VoiceGarden-SPD) | sherpa-onnx | Rust, audio through the server and marks | MIT |
| [churst90/sd-piper](https://github.com/churst90/sd-piper) | Piper | One Python file, raw protocol | GPL-3 |

`sd_audiocpp` is the most direct precedent. It loads the model inside the module, exactly what
our design avoids so as not to duplicate models between clients.

## Desktop constraints

| Feature | Universal? | Alternative |
|---|---|---|
| Global shortcut | No: wlroots and niri do not implement the portal | Compositor shortcut that runs the CLI |
| Reading the selection in the background | Not on GNOME | Primary selection of X11 or XWayland, AT-SPI, clipboard |
| Synthetic copy | No | Ask the user to copy; RemoteDesktop portal with libei on GNOME and KDE |
| Floating window without focus | Not on GNOME or Weston | Normal window or notification |
| System tray icon | Not on GNOME without an extension | Window or CLI |
| Autostart | Yes, XDG autostart | systemd user unit |
| Audio playback | Yes, PulseAudio and ALSA through PipeWire | — |

Details:

- **`GlobalShortcuts` portal**: GNOME 48+, Plasma 5.27+, Hyprland. Not in `xdg-desktop-portal-wlr`
  ([issue 240](https://github.com/emersion/xdg-desktop-portal-wlr/issues/240)).
- **Primary selection on Wayland**: `zwp_primary_selection_v1` only delivers to the client with
  the keyboard focus. Reading in the background requires `ext-data-control-v1` or
  `wlr-data-control`, which Mutter does not implement.
- **Windows**: `layer-shell` exists in KWin, Sway, Hyprland and others; not in Mutter.
- **Audio**: miniaudio has no native PipeWire backend and works through `pipewire-pulse`.

## Minimal correct design for our module

- Custom implementation of the text protocol in C++, without GLib or dotconf. Binary `sd_utts`.
- Two threads: a stdin reader, which is the only one that reads, and a worker that owns the
  socket to the service. A stdout lock with whole-frame writes.
- `INIT`: connect to the service without loading models; answer `399` if it is not available.
- `AUDIO`: accept only `audio_output_method=server` (speechd ≥ 0.11).
- `SPEAK`: split at the `<mark>` marks, strip the rest of the tags, decode entities, synthesize
  per sentence, send `701` with the first PCM, mono `705` frames of about 10 kB, each `700` after
  the audio that precedes it, and `702` at the end.
- `STOP`: cancel in the service and emit exactly one `703`. `PAUSE` likewise with `704`.
- Tests from Windows: stdin/stdout transcripts against a test service. The real test with
  `spd-say` needs a Linux machine.

The real test with `spd-say` was made in a container: see [PROGRESS.md](../../PROGRESS.md#phase-5--linux).
