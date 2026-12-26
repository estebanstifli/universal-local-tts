# Parrot

Analysis of [rishiskhare/parrot](https://github.com/rishiskhare/parrot) (HEAD `10efa7a`, version
26.12.4), read from the source code cloned in `references/parrot`. Paths are relative to
`src-tauri/src/` unless stated otherwise.

## What it is

A reader for selected text that lives in the system tray. Tauri 2.12 with a Rust backend and a
React interface. **MIT** license (`LICENSE`: © 2026 Rishi Khare, © 2025 CJ Pais for the Handy
project it derives from). It has no NOTICE file.

- One process with two webviews: settings and `speaking_overlay` (`overlay.rs:38-39`).
- Kokoro-82M in uint8 ONNX with `ort`, CPU only (`model_families/kokoro/model.rs:263-268`).
- Phonon-31M with the `ptts` crate, GGUF q8 (`model_families/phonon.rs:94-107`).
- Phonemes with one `espeak-ng` process per chunk (`kokoro/phonemizer.rs:338-401`). The eSpeak-ng
  binary is packaged in CI; the repository does not mention its GPL-3 license.
- A single shared engine slot, with idle unload (`managers/tts.rs:240-283`).

## Capturing the selected text

On all systems it simulates the copy key with `enigo`. It does not use UI Automation or the text
accessibility API.

Sequence: shortcut → starts loading the model → waits 40 ms → copies → only then shows the
overlay (`actions.rs:8, 191-205`).

**Windows and Linux** (`input.rs:48-74`):

- Synthetically releases Shift, Alt and Meta; otherwise the copy turns into Ctrl+Shift+C.
- Does not release Ctrl: releasing it and pressing it while the user holds it breaks the copy.
- Presses Ctrl, presses `c`, holds for 50 ms, releases.

**Clipboard on Windows and macOS** (`actions.rs:26-84`):

- Saves the previous text.
- Notes `GetClipboardSequenceNumber` or `NSPasteboard.changeCount`.
- Polls every 10 ms for up to 300 ms until the counter changes and the text is not empty, because
  applications empty the clipboard before writing.
- If it changed, restores the previous text.
- Only keeps text: images, files and rich formats are lost.

**Linux X11** (`actions.rs:88-118`): writes a sentinel, sends Ctrl+C, waits a fixed 120 ms, reads
and restores. If the sentinel is still there, there was no selection.

**Wayland** (`actions.rs:131-169`): the synthetic Ctrl+C only reaches XWayland windows, so it
falls back to the primary selection with `wayland-data-control`.

## Global shortcuts

- `tauri-plugin-global-shortcut` on all systems. By default `ctrl+space` on Windows and Linux
  and `option+space` on macOS (`settings.rs:255-289`).
- A second press stops the reading (`tts.rs:306-312`).
- The pause shortcut is only registered while speaking (`tts.rs:858, 1348-1351`).
- On Wayland there is no shortcut: a `SIGUSR2` handler toggles the reading and the user assigns
  `pkill -USR2 -n parrot` in their desktop (`signal_handle.rs:17-27`, `README.md:48-64`).

## Audio

**Segmentation** (`tts.rs:1412-1450`):

- Splits into sentences with `sentencex`.
- Each chunk is at most `max(80, characters already queued)` long: the first one is short and the
  budget grows.
- A longer sentence is cut at the last clause mark within the budget: first `:;`, then `,—`.
  ASCII marks only count if they are followed by a space, so as not to split "3,5".

**Playback** (`tts.rs:732-839`): each chunk is synthesized and appended to a `rodio` queue. The
player starts paused and begins after the first chunk. Between chunks there is a 10 ms
crossfade.

**Stopping**: atomic counters checked between chunks. A chunk that is half synthesized cannot be
interrupted (`tts.rs:471-473`).

**Speed**: the models always generate at 1.0 and WSOLA is applied per chunk
(`model_families/time_stretch.rs:8-28`), because "Kokoro's own speed control distorts phoneme
timing" (`kokoro/engine.rs:35-36`). Range 0.5–2.0.

**Latency**: loading the model starts when the shortcut is pressed, before copying; it is
preloaded at startup and a warm-up synthesis of "Hello." is done after loading (`tts.rs:400-404`).

## Overlay, system tray and autostart

- Fixed 552×128 window at the bottom of the monitor under the cursor (`overlay.rs:150-218`).
- Windows: not focusable, always on top, out of the taskbar, and
  `SetWindowPos(HWND_TOPMOST, …SWP_NOACTIVATE)` on every appearance (`overlay.rs:122-148`). Even
  so, showing it before copying stole the focus, which is why it is shown afterwards.
- macOS: non-activating `NSPanel` at status level.
- Linux: `gtk-layer-shell`; it is skipped on KDE Wayland and comes disabled by default.
- System tray with copy last text, unload model, settings and quit. Closing the window hides it
  to the system tray.

## Text normalization

It parses the text as Markdown with `pulldown-cmark` (`text_normalization.rs`):

- Removes emphasis marks.
- Headings, paragraphs and list items get a final period if they do not end in punctuation.
- Code blocks are replaced by "Code example omitted.".
- Links say their label; images, their alternative text.
- Table cells are joined with commas.
- Removes HTML tags and decodes entities.
- Does not expand numbers, dates or abbreviations: it leaves that to eSpeak-ng.

## History and settings

- SQLite `history.db`; it stores the complete WAV of each finished reading (`managers/history.rs`).
- Default retention: the last three entries that are not starred.
- There is no MP3 export and no export dialog.

## Limitations it documents

- macOS 13.4+ only on Apple Silicon.
- Unsigned Windows installer: Smart App Control blocks it.
- Wayland without a global shortcut.
- CPU-only inference.

## What we reuse

Parrot is Rust and Tauri, so no code is reused. Solutions are reused, respecting its MIT license
with attribution in [LICENSES.md](../../LICENSES.md).

| Technique | Decision | Equivalent native API |
|---|---|---|
| Synthetic Ctrl+C releasing Shift/Alt/Win but not Ctrl | Adopt as an alternative | `SendInput` |
| Wait on the sequence counter (10 ms, 300 ms cap) | Adopt | `GetClipboardSequenceNumber` |
| Saving and restoring the clipboard | Improve: preserve all formats | `EnumClipboardFormats`, `QMimeData` |
| No UI Automation | Fill the gap: try `TextPattern.GetSelection` before the Ctrl+C | UI Automation |
| Global shortcut; pause only while speaking | Adopt | `RegisterHotKey`, `XGrabKey` |
| Signal trigger on Wayland | Replace with a CLI command | `utts speak-selection` |
| Non-activating overlay, shown after copying | Adopt | `WS_EX_NOACTIVATE`, `Qt::WindowDoesNotAcceptFocus` |
| First chunk of 80 characters and growing budget | **Adopted** in `core/text` | — |
| Speed by WSOLA | Adopt for models without native speed | Our own DSP |
| Cancellation by generation counter | Adopted as per-chunk cancellation | `std::atomic` |
| Download with resume, SHA-256 and atomic rename | Adopt | WinHTTP, libcurl |
| Markdown-to-speech rules | **Adopted** in simplified form in `core/text` | — |
