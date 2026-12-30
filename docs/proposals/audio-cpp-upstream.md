# Proposals for audio.cpp

Universal Local TTS uses audio.cpp without modifying it. These are the seven things that today have
to be worked around from outside and that it would make sense to propose to the original project.
None is implemented or submitted; the current design does not depend on their being accepted.

Each proposal states the measured problem, the minimal API change and the isolated test that
would validate it before touching anything.

## 1. Abort callback in `audiocpp_session_run`

**Problem.** An inference in progress cannot be interrupted. The service cancels between text
chunks: the listener stops receiving audio instantly, but the chunk being computed finishes and
is discarded. With Kokoro on CPU that is up to ~3 s of wasted computation per cancellation, and
with large autoregressive models (Qwen3-TTS, OmniVoice) it would be much more.

**Change.** The same pattern as `ggml_abort_callback` and `whisper_full_params.abort_callback`:

```c
typedef int (*audiocpp_abort_callback)(void * user_data);   /* nonzero: abort */
audiocpp_status audiocpp_session_set_abort_callback(audiocpp_session * session,
                                                    audiocpp_abort_callback callback, void * user_data);
/* audiocpp_session_run would return AUDIOCPP_STATUS_ABORTED */
```

The session would pass it to `ggml_backend_cpu_set_abort_callback` and would check it between
sampling steps in the autoregressive families.

**Isolated test.** A program that starts a long synthesis, sets the flag at 200 ms from another
thread and measures the time until `run` returns; it then reuses the same session to check that
it is left in a valid state. Criterion: return in less than 100 ms and a correct second
synthesis.

**Effect here.** `IEngineSession::synthesize` would receive the cancellation flag of the job and
[tts_service.cpp](../../core/src/service/tts_service.cpp) would stop waiting for the end of the
chunk.

## 2. Enumerating the voices of a package

**Problem.** The voices built into a GGUF cannot be queried through the C API. The project's own
catalog has them written by hand (49 for Kokoro) and they have to be kept in step with the
package.

**Change.**

```c
size_t          audiocpp_model_voice_count(const audiocpp_model * model);
audiocpp_status audiocpp_model_voice(const audiocpp_model * model, size_t index,
                                     const char ** id, const char ** language);
```

**Isolated test.** Load `kokoro-82m-q8_0.gguf` and compare the list with the voice tensors of the
file. Criterion: same identifiers, same order on every run.

**Effect here.** The catalog would keep only what the package does not know (display name, gender,
OpenAI aliases) and could no longer get out of sync.

## 3. Keeping the weights in RAM and uploading them to VRAM on demand

**Problem.** It does not exist. A model on GPU occupies VRAM while it is loaded, and freeing it
means unloading the model entirely: the next request reads the file again and rebuilds the graphs.
The residency that does exist (`lazy_load`, `max_loaded_models`, `idle_unload_ms`) is in the
server application, not in the C API, and is all or nothing.

**Change.** Separate the two halves of loading in the C API:

```c
audiocpp_status audiocpp_session_suspend(audiocpp_session * session);  /* frees the backend, keeps the weights in RAM */
audiocpp_status audiocpp_session_resume(audiocpp_session * session);   /* uploads them again */
```

**Isolated test.** With a GPU backend: measure VRAM and `resume` time against a full load from
disk, and check that the audio of the same seed is identical before and after. Criterion:
`resume` clearly faster than reloading and VRAM at zero after `suspend`.

**Status.** Nothing could be measured: this project has not yet built any GPU backend. It is the
least mature proposal of the five and the one that depends most on how ggml manages the buffers
of each backend.

## 4. Graph arenas proportioned to the model

**Problem, measured.** With the default options, loading Kokoro-82M q8_0 on CPU makes the process
**commit about 4 GiB** of memory (3979-4020 MiB of private bytes), even though the resident set
is much smaller. On Windows, committed memory counts against the page file: on an 8 GB machine
with a small page file the load can fail even though there is RAM to spare.

With these session options the commit drops to **1800-1840 MiB with no measurable change in
speed** (same machine, 8 threads):

```
kokoro_tts.predictor_duration_graph_arena_mb = 96
kokoro_tts.predictor_text_graph_arena_mb     = 64
kokoro_tts.predictor_tail_graph_arena_mb     = 160
kokoro_tts.weight_context_mb                 = 256
```

**Status: adopted in the catalog** (`session_options` of `kokoro-82m` in
[catalog/sources.json](../../catalog/sources.json)). The risk was that an arena that is too small
makes ggml abort the process, so before adopting them they were subjected to the worst cases the
service can ever send:

| Test | Result |
|---|---|
| 16 texts of maximum chunk size (prose, digits, symbols, URL, emoji) in the 8 languages | same number of segments and same audio duration as with the default arenas |
| The same ones at 0.25× speed (the longest output per chunk: 174.7 s in 4 segments) | correct, no abort |
| Chunks of 480 and of 1200 characters, at 1× and 0.25× (up to 665 s of audio in 6-8 segments) | correct, no abort |
| Full integration suite (11 cases, 409 checks) | passes; 1800 MiB committed with the model loaded, 8 MiB after unloading it |

The tests do not prove that no input exists that overflows an arena; they prove that none of those
that the service's chunker produces in the eight languages does. That is why the request to
audio.cpp still stands.

**Change.** Have the session size the arenas from `max_input_tokens` instead of using a fixed
maximum, or have an insufficient arena return an error instead of aborting. The second would be
enough for an integrator to be able to tune without risk.

**Isolated test.** `utts_bench --session-option key=value` allows the measurement to be repeated
with any combination.

## 5. Segmenting when the phoneme string exceeds the context

**Problem, measured.** Kokoro accepts 510 phoneme symbols per pass. audio.cpp chunks long prose on
its own, but when a single chunk expands beyond that limit the pass fails with
`Kokoro phoneme string exceeds 510 symbols; segmenting is not implemented in the
framework path yet`. It happens with text dense in digits or symbols, which are read as several
words: `"1999 "` repeated 100 times, or 230 characters of large numbers in English, Spanish or
French. The session remains usable after the error.

**What this project does in the meantime.** Two defenses in the service, both with tests:

1. The budget of each chunk is measured in "speech cost", not in characters: a digit counts 6, a
   symbol that is read as a word 8, an emoji 10. With that the 16 texts of the battery above are
   synthesized without the engine rejecting any.
2. If the engine still rejects a chunk in less than 750 ms, the service splits it in two and
   retries, up to 5 levels. Verified against the real engine by forcing chunks of 1200
   characters: `"1999 "` × 100 produced 171.2 s of audio in 6 segments after 4 retries.

**Change.** Have audio.cpp segment by phonemes on that path (the message itself announces it as
pending), or have it expose the symbol count of a text so that the integrator can chunk exactly
instead of estimating.

## 6. Saying what a package can do

**Problem.** Since version 0.1.2 the catalog lists every package of every family with the `tts`
task, generated from `model_specs/*.json` and the documentation. What those say is of a family,
and a package differs from its family in ways the C API does not tell:

- Which file loads it. A package of several GGUF files is opened through one of them, and it is
  not always the first.
- Its voices and its languages. sanoTTS lists 14 languages and the package tried speaks one;
  the engine says so only when a sentence is asked for (`this sanoTTS voice supports language
  'en' only`). This is proposal 2 again, and wider.
- Whether it speaks with a voice of its own, with a recording, or with a recording only under
  the `clon` task; and whether a request may name a language at all.
- Whether it is a model one reads with. `vocos-mel-24khz` is listed under `tts` and is a
  vocoder; Auk is one model in three packages.

**What this project does in the meantime.** It *prepares* each installed model: loads it, asks
for a sentence with each combination until one speaks, then for a sentence in every language
and with every voice the family lists, and keeps what was refused
([ARCHITECTURE.md](../../ARCHITECTURE.md#preparing-a-model)). It takes from seconds to minutes
for each model, and finds out by error message what the package could say.

**Change.** Calls on a loaded model, or a field of the package's metadata that the conversion
writes: the voices and languages this package has, whether a speaker reference is taken,
required or refused, and the task to ask for. And in the specs, the file a package is loaded
through.

**Isolated test.** For each package of the published catalog, compare what the calls answer
with what a request for one sentence does: no voice or language that is listed may be refused,
and none that is refused may be listed.

## 7. The Vulkan backend ends the process with Inflect v2

**Problem, seen once.** On Windows 10 with an RTX 3070, with the library built at commit
`def3c5f0` with `-DENGINE_ENABLE_VULKAN=ON` and the backends as separate libraries, loading
`inflect-micro-v2` on the Vulkan backend and asking it for a sentence aborts the process:

```
ggml-vulkan.cpp:6843: GGML_ASSERT(allow_misalign || misalign_bytes == 0) failed
```

The same package speaks on the processor. Of 18 packages of 16 families tried on that card, it
was the only one; Chotu reports that it does not run there and falls back by itself, which is
what an integrator can handle. An abort cannot be handled: the program that embeds the library
is gone, and here it was the service that every other program speaks through.

**What this project does in the meantime.** It tries each model on a graphics backend in a
child process first, and keeps on the processor one whose child did not come back.

**Change.** The fault itself is in ggml or in how the family lays out a buffer, and has not
been looked into here. Whatever it is, a backend that cannot run a graph should make
`audiocpp_session_run` return an error, as Chotu's path does.

**Isolated test.** The package, the Vulkan backend, one sentence: an error status or audio,
and a process that is still there.
