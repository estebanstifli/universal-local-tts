# SAPI 5 on Windows

Analysis of [VoiceGarden-SAPI](https://github.com/AACTools/VoiceGarden-SAPI) (HEAD `dc04e01`; the
project now lives at `openassistive/VoiceGarden-SAPI`, v0.9.4), read from the code cloned in
`references/VoiceGarden-SAPI`, and of the ecosystem of SAPI providers with local engines. "Not
verified" means that it was not confirmed in a primary source or with a test.

## VoiceGarden-SAPI

**License.** MIT, "Copyright (c) 2024 gexgd0419", inherited from NaturalVoiceSAPIAdapter
(`LICENSE.txt`). Its SAPI code can be reused in MIT, Apache or GPL projects provided the notice is
kept. The 195 MB of the repository are not engines or models: they are prebuilt OpenSSL static
libraries (`lib/`, 138 MB) and third-party headers (`include/`).

**Architecture.** C++ with ATL and MSBuild, a configuration application in C# with Avalonia and a
WiX installer. **Synthesis happens inside the host process**: the adapter DLL loads
`rust_tts_wrapper.dll` (`VoiceGardenSAPIAdapter/RustTts/RustTtsLoader.cpp:62`) and creates the
model in `SetObjectToken` (`TTSEngine.cpp:116-131`). There is no pipe and no local server. Each
application that uses a voice loads its own copy of the model.

**Engine** (`VoiceGardenSAPIAdapter/`):

| Aspect | What it does |
|---|---|
| Interfaces | `ISpTTSEngine`, `ISpObjectWithToken`, `ISupportErrorInfo`; enumerator `IEnumSpObjectTokens` |
| Fragments | Plain text only. Concatenates `SPVA_Speak`, `SpellOut` and `Pronounce` with a position map. Discards `SPVA_Silence` and `SPVA_Bookmark` |
| Rate and pitch | Not honored: `GetRate` only appears in dead code |
| Volume | `GetVolume` once per `Speak` |
| Actions | Only `SPVES_ABORT`, polled every 50 ms at most |
| `GetOutputFormat` | Ignores the requested format; returns 16-bit mono at the sample rate of the token |
| Audio | A worker synthesizes sentences of 80 to 400 characters into a bounded queue (`SynthesisPipeline.h:49-67`) |
| Events | Estimated `SPEI_WORD_BOUNDARY`, `SPEI_VISEME`; no sentence events |

It discards word events that are outside the text or of zero length because they made
System.Speech hosts fail (`TTSEngine.cpp:1429-1466`).

**Registration.**

- COM class in `HKCR\CLSID\{…}\InprocServer32` with `ThreadingModel=Both`.
- Dynamic voices with a token enumerator, and static voices written by the elevated UI into
  `HKLM\SOFTWARE\Microsoft\Speech\Voices\Tokens\<id>`: default value with the name, `CLSID` and
  the `Attributes` subkey (Name, Gender, Age, Language as a hexadecimal LCID, Vendor).
- It uses static tokens because System.Speech cannot activate in-memory tokens
  (`docs/troubleshooting-grid3-voice-activation.md:44-52`).
- DLLs for Win32, x64 and ARM64; the MSI runs `regsvr32` and `SysWOW64\regsvr32`.
- Uninstalling leaves the promoted tokens behind.

**OneCore.** It duplicates the SAPI 5 tokens under `Speech_OneCore\Voices\Tokens` "for
Chrome/Edge support" (`SherpaModelService.cs:1408-1423`). There is no WinRT integration.

## Other SAPI providers with local engines

| Project | License | Engine | Architecture | 32/64 bits |
|---|---|---|---|---|
| [gexgd0419/NaturalVoiceSAPIAdapter](https://github.com/gexgd0419/NaturalVoiceSAPIAdapter) | MIT | Natural voices of Narrator, Edge, Azure | In-process C++/ATL | x86 and x64 DLLs |
| [unwarymouse/pipertts-sapi5-edition](https://github.com/unwarymouse/pipertts-sapi5-edition) | GPL-3.0 | Piper | **Thin DLL → per-user named pipe → host process**; the host starts on first use and exits after 10 min | x86 and x64 DLLs |
| [unwarymouse/kokoro-sapi5-edition](https://github.com/unwarymouse/kokoro-sapi5-edition) | GPL-3.0 | Kokoro | The same design; both DLLs talk to the same 64-bit host | x86 and x64 DLLs |
| [RvRooijen/kokoro-sapi](https://github.com/RvRooijen/kokoro-sapi) | MIT | Kokoro | Rust, in-process ONNX Runtime | x64 only |
| [willwade/SherpaOnnxAzureSAPI-installer](https://github.com/willwade/SherpaOnnxAzureSAPI-installer) | Apache-2.0 | sherpa-onnx | In-process ATL | x64 |
| RHVoice (`src/sapi`) | GPL-2.0 | RHVoice | Hand-written COM, without ATL | — |
| eSpeak NG (`src/windows/com`) | GPL-3.0 | eSpeak NG | In-process | — |

The two unwarymouse projects use the same architecture we chose, which confirms that it is
viable. They are GPL-3.0: they are studied, no code is copied.

Microsoft's sample engine is `samplettsengine/ttsengobj.cpp` in
`microsoft/Windows-classic-samples`.

## Facts about the rest of Windows

**OneCore and `Windows.Media.SpeechSynthesis`.** There is no documented route for third parties.
Microsoft Learn, on `SpeechSynthesizer.AllVoices`: "Only Microsoft-signed voices installed on the
system can be used". Chromium (`content/browser/speech/tts_win.cc`) reads the
`Speech_OneCore\Voices` category through the classic `ISpVoice`, so a duplicated token appears in
Chrome but is not a WinRT voice. We will not do that duplication: it is an undocumented
modification of the registry.

**Narrator.** Microsoft's documentation ("Chapter 7: Customizing Narrator") says that Narrator
can use SAPI 5 synthesizers and that their voices appear in the list. From which build was not
found; user reports are contradictory. It has to be tested.

**NVDA** (`source/synthDrivers/sapi5.py`):

- It only subscribes to start of stream, bookmarks and end of stream. It does not use word
  boundaries.
- It indexes with `<Bookmark Mark="N"/>`. **Bookmarks are essential for NVDA.**
- It uses its own `ISpAudio` output that accepts the sample rate of the engine and requires
  16-bit PCM.
- It cancels with `Speak(None, Async|PurgeBeforeSpeak)`.
- NVDA 2026.1 is 64-bit.

**Office.** "Read Aloud" in Word: no official statement on which API it uses. The "Speak" feature
uses the SAPI 5 voices according to Microsoft support. Not verified until it is tested.

**Tokens in HKCU.** The SAPI technical document says that `EnumTokens` enumerates the keys under
`HKLM\…\Voices\Tokens`. kokoro-sapi states that SAPI never enumerates per-user tokens; another
project suggests the opposite. Elevated processes ignore the per-user COM registration.
Conclusion: voices are registered in HKLM, which requires elevation at install time. This was
measured later with our own engine; see [What was measured](#what-was-measured).

**System.Speech.** In modern .NET it enumerates `Voices` and `Voices_OneCore` and then reopens each
token by its registry path. That is why tokens must be real keys.

**Registry views.** On this machine the token list of `WOW6432Node` differs from the 64-bit one:
the views are independent and registration is needed in both.

## What we reuse

| Piece | Decision |
|---|---|
| Layout of the tokens and attributes | Reuse as is |
| Sample rate table of `GetOutputFormat` | Reuse |
| Rule of discarding out-of-range events | Reuse |
| Queue with prebuffer of `SynthesisPipeline.h` | Not reused: the service bounds the synthesis; the DLL has only a small queue of its own between the pipe and SAPI |
| Loading the model in `SetObjectToken` | **Discard**: it is exactly what we avoid |
| COM class with ATL and MSBuild | Rewrite without ATL and with CMake |
| Pipe client, protocol and service startup | New (our own SDK) |
| Rate, SKIP, bookmarks, silences and sentence events | New: VoiceGarden does not implement them |
| Tokens in the 32-bit view and cleanup on uninstall | New |

## Rules for a correct `ISpTTSEngine`

1. Static tokens in HKLM, in both registry views, each with the DLL of its architecture.
2. Tokens are real registry keys. `Attributes\Name` is the selection key.
3. At word boundaries, `lParam` is the UTF-16 position in the original text and `wParam` the
   length. Never emit out-of-range or zero-length events.
4. Call `AddEvents` before the `Write` of the corresponding audio. Positions are bytes,
   sample-aligned and monotonic.
5. Emit bookmarks (`SPEI_TTS_BOOKMARK`) with `SPET_LPARAM_IS_STRING`, also in utterances that
   contain only bookmarks.
6. Poll `GetActions` while waiting on the pipe. On `SPVES_ABORT`, cancel the request in the
   service and return quickly. Handle `SPVES_SKIP` at least with `CompleteSkip(0)`.
7. Rate = `GetRateAdjust` + adjustment of the fragment; volume = `GetVolume` × volume of the
   fragment.
8. `GetOutputFormat` returns a single fixed PCM format and tolerates a null target. SAPI converts.
9. Cheap `SetObjectToken`: no loading models and no starting the service in a blocking way. No
   work in `DllMain`, no exception crosses COM, statically linked CRT.
10. Named pipe with a per-user DACL, 32-bit client against a 64-bit service, version negotiation.
    Unverified risk: elevated or sandboxed hosts might not connect.

## What was measured

Results of the project's own engine ([platform/windows/sapi/](../../platform/windows/sapi/)) on
Windows 10 22H2 and on the `windows-2022` machines of GitHub Actions. They settle some of the
open points above; the applications listed under "Facts about the rest of Windows" are still
untested.

**Where a voice has to be registered.**

| Class registered in | Token under | Process | Listed by `ISpObjectTokenCategory::EnumTokens` | Speaks when the token is opened by its id |
|---|---|---|---|---|
| `HKCU\Software\Classes` | `HKCU\…\Speech\Voices\Tokens` | Not elevated | **No** | Yes |
| `HKCU\Software\Classes` | `HKCU\…\Speech\Voices\Tokens` | Elevated | No | **No**: `ISpVoice::Speak` returns `E_ACCESSDENIED` and the engine is never called |
| `HKLM`, both registry views | `HKLM\…\Speech\Voices\Tokens`, both views | Elevated, 64 and 32 bits (CI) | Yes | Yes |

So kokoro-sapi is right: SAPI does not enumerate per-user tokens, and an application that
offers a list of voices only shows those in `HKLM`. The per-user placement is still useful for
tests and for programs that name the voice themselves, and it is what `utts-sapi register --dev`
writes. The machine-wide row was run only in CI, where the process is an administrator; on the
development machine nothing was written to `HKLM`.

**`System.Speech`.** With the voices in `HKLM`, Windows PowerShell 5.1 in 64 and in 32 bits
(`SysWOW64`) finds all 49 voices of Kokoro with `GetInstalledVoices()`, selects one with
`SelectVoice` and speaks, without an error, to a WAV file with about 5 s of non-silent audio. Run
in CI only.

**What the engine does, through `ISpVoice`** (the `sapi` test suite, 21 test cases, built for
x64 and for x86):

| Aspect | Result |
|---|---|
| Rate −5, 0, +5 | 5.16, 2.99 and 1.67 s for the same text (rate = 3^(n/10)) |
| Volume 100 against 25 | Peaks of 11323 against 2749 |
| Stopping a long text after 2.5 s (`Speak(nullptr, SPF_PURGEBEFORESPEAK)`) | The voice is done in under 1 ms locally, 31.6 ms in the slowest CI run, and speaks the next text normally |
| A bookmark between two sentences, and a text that is nothing but a bookmark (what NVDA sends) | Received with its name; in the first case at a position inside the audio, in the second with no audio |
| Sentence and word boundaries | Positions and lengths inside the text that was given, in increasing order |
| A format other than the engine's (SAPI converts) | Audio of the requested format |
| 32-bit application | Same results against the same 64-bit service |

**Still open.** NVDA, Narrator, Balabolka, Office and the Windows speech settings were not
tried. Nor were hosts that run elevated or in a sandbox, which might not be able to reach the
pipe of the user's service (rule 10).
