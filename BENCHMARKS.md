# Benchmarks

Every figure in this document was measured; none is an estimate. What has not been measured is
at the end, in its own list. Date of the measurements: 26 December 2026; the section about the
graphics card, 27 December 2026.

## Machine and method

| | |
|---|---|
| Machine | Ryzen 9 3900XT (12 physical cores), 32 GB, Windows 10 Home 22H2 |
| Compiler | MSVC 14.44, `Release` |
| Engine | audio.cpp at commit `def3c5f`, built for the local CPU, CPU backend |
| Model | Kokoro-82M q8_0 (190 MB), voice `af_heart`, with the session options from the catalog |

The tool is `utts_bench` ([tests/benchmarks/utts_bench.cpp](tests/benchmarks/utts_bench.cpp)).
It uses `TtsService` inside its own process, the same way `utts-service` uses it: same chunking,
same silence trimming, same engine. It does not go through IPC or REST. Each figure is the median
of three runs, except load and cold first audio, which are measured once per row.

```powershell
build\release\bin\utts_bench.exe --models-dir <models folder> --threads 1,2,4,6,8,12 --runs 3
```

Terms:

- **RTF**: inference time divided by the duration of the audio delivered. Below 1 is faster than
  real time.
- **Streaming** and **one-shot**: a streaming request is chunked so that the first audio arrives
  early; one that wants the whole audio is chunked to make as few calls to the engine as
  possible. They are different speeds and the table gives both.
- **Stalls**: a player that starts playing with the first chunk is simulated. It is the total
  silence the user would hear because the next chunk was not ready yet.
- Texts in English: a short one of 36 characters, a long one of 213 and a paragraph of 641.

## Kokoro-82M on CPU, by number of threads

| Threads | Load ms | Cold first audio ms | First audio, short ms | First audio, paragraph ms | Stalls, paragraph ms | Chunks, paragraph | Streaming RTF, paragraph | One-shot RTF, short | One-shot RTF, long | Private MiB, loaded | Private MiB, after unloading | Cancellation ms |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1352 | 5627 | 4327 | 4985 | 47391 | 21 | 2.534 | 2.447 | 1.787 | 1840 | 11 | 0.01 |
| 2 | 1338 | 3750 | 2559 | 2842 | 13918 | 21 | 1.464 | 1.422 | 0.987 | 1840 | 8 | 0.01 |
| 4 | 1340 | 2993 | 1796 | 1887 | 0 | 11 | 0.778 | 0.991 | 0.611 | 1840 | 7 | 0.01 |
| 6 | 1373 | 2701 | 1500 | 1574 | 0 | 6 | 0.549 | 0.837 | 0.486 | 1841 | 8 | 0.00 |
| 8 | 1384 | 2644 | 1414 | 1476 | 0 | 6 | 0.500 | 0.787 | 0.446 | 1846 | 9 | 0.00 |
| 12 | 1376 | 2557 | 1344 | 1411 | 0 | 6 | 0.475 | 0.740 | 0.421 | 1848 | 8 | 0.01 |

The rows for 1 and 2 threads and those for 4 to 12 come from two runs of the same binary, on the
same day. The process, before loading any model, takes up 5 MiB resident and 2 MiB private.

By default the service uses as many threads as there are physical cores, with a maximum of 8. The
`low-power` profile uses half, with a maximum of 4, and `performance` uses all of them, up to 16.
On this machine that is 8, 4 and 12 threads.

### What the figures say

- **First audio with the model loaded: 1.4 s** with 8 threads, and almost the same for a sentence
  of 36 characters (1414 ms) as for a paragraph of 641 (1476 ms). The first chunk is always the
  first sentence, so the length of the text does not delay the start.
- **Cold first audio: 2.6 s** with 8 threads, of which 1.4 s is the model load. The load was
  measured with the file already in the system cache.
- **From 4 threads up, reading is not interrupted.** The paragraph is synthesized in half the
  time it lasts (RTF 0.50 with 8 threads).
- **More than 6 threads adds little:** from 6 to 12 the first audio drops from 1500 to 1344 ms.
- **The early start costs 12%** in computation: RTF 0.500 streaming versus 0.446 one-shot, with
  8 threads.
- **Short texts are expensive:** RTF 0.787 for 36 characters versus 0.446 for 213. Each call to
  the engine has a fixed cost, and Kokoro adds to each one between 0.8 and 1 s of silence that
  also has to be computed.
- **Memory:** 1.8 GiB committed with the model loaded and less than 12 MiB after unloading it.
- **Cancellation:** the client receives the end of the request in 0.01 ms. The engine finishes
  the chunk it had in progress, because audio.cpp does not allow an inference to be aborted;
  that time is not in the table.

### Limitation found: machines close to real time

With 2 threads the engine runs just at real time if it synthesizes large chunks (RTF 0.987), but
streaming reading stays at 1.464 and accumulates 13.9 s of stalls in the paragraph. The scheduler
measures that the machine is slow and keeps the chunks small so as not to make the user wait, and
21 small chunks pay the fixed cost of each call 21 times. With 1 thread the engine does not reach
real time in any way.

It is not fixed. A machine like that cannot read a long text without waits, and the decision is
how to distribute them: many short stalls, as now, or a long one at the start and uninterrupted
reading afterwards. It is a choice that should be made by listening. A 4-core machine with the
per-core performance of this one would use 2 threads in the `low-power` profile and would fall
into this case.

## Latency through REST

Measured against the real `utts-service` with 8 threads, requesting streaming PCM and simulating
playback as the bytes arrive. The script was a working tool and is not in the repository; the
stalls column of `utts_bench` is its reproducible equivalent.

| Request | First audio ms | Stalls |
|---|---:|---:|
| English, short text | 1231 | 0 |
| English, about 920 characters (46.9 s of audio, synthesized in 22.6 s) | 2179 | 0 |
| Spanish, long text | 1669 | 0 |
| English, speed 1.5× | 1639 | 0 |

First audio depends on how long the first sentence of the text is.

## Memory

**Graph arenas.** With the default options of audio.cpp, loading Kokoro commits between 3979 and
4020 MiB. With the four session options that the catalog carries it is between 1800 and 1849
MiB, with no measurable change in speed. The tests that back the change are in
[docs/proposals/audio-cpp-upstream.md](docs/proposals/audio-cpp-upstream.md).

**Committed is not used.** The 1.8 GiB is committed memory, the memory that Windows charges
against the page file. What the model actually touches is much less: 540 MB resident on Linux
and a footprint of 445 MiB on macOS (next table).

## The other models of the catalog

Same machine, CPU, 8 threads, three runs for each text, `utts_bench --model <id>`; Kokoro again
for comparison, from the same session.

| Model | Load ms | Cold first audio ms | First audio ms, short text | First audio ms, paragraph | Stall ms, paragraph | RTF streamed, paragraph | RTF whole, short | RTF whole, long | Private MiB loaded | Private MiB after unload |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Kokoro 82M (Q8) | 1398 | 2719 | 1433 | 1490 | 0 | 0.506 | 0.789 | 0.449 | 1841 | 7 |
| Supertonic 3 (Q8), 44.1 kHz | 1633 | 2137 | 555 | 582 | 0 | 0.199 | 0.300 | 0.195 | 624 | 4 |
| KittenTTS Mini 0.8 | 770 | 1783 | 1205 | 1176 | 0 | 0.273 | 0.350 | 0.257 | 2950 | 6 |
| Phonon 31m English (Q8) | 101 | 663 | 554 | 578 | 0 | 0.238 | 0.293 | 0.240 | 2422 | 5 |

- **Supertonic is the fastest and the lightest in memory** here: first audio in a little over
  half a second with the model loaded, five times faster than real time, 624 MiB committed.
- **Phonon loads in a tenth of a second** and KittenTTS in under a second; both commit more
  memory than Kokoro (2.4 and 2.9 GiB), with audio.cpp's default sizes for their graph arenas.
  Whether those can be made smaller, as Kokoro's were, **has not been tried**.
- All four give the memory back when they are unloaded.
- These are speeds, not quality: nobody has listened to the result.

## On a graphics card (CUDA)

Same machine, the day after, with its **NVIDIA GeForce RTX 3070 (8 GB)**, driver 610.74. The
engine library is the same commit of audio.cpp built with
`scripts\build-audiocpp.ps1 -Backend cuda` against CUDA 13.3; it loads `cublas64_13.dll` from
the CUDA toolkit at run time. `utts_bench --model <id> --backend cuda`, three runs for each text.
The number of threads still counts for what the engine leaves on the processor; it was 8. ggml's
CUDA graphs were off, as the service has them; the next section says why.

| Model | Load ms | Cold first audio ms | First audio ms, short text | First audio ms, paragraph | Stall ms, paragraph | RTF streamed, paragraph | RTF whole, short | RTF whole, long | Private MiB loaded | Private MiB after unload |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Kokoro 82M (Q8) | 1620 | 2304 | 494 | 512 | 0 | 0.085 | 0.288 | 0.081 | 2955 | 1072 |
| Supertonic 3 (Q8), 44.1 kHz | 1771 | 1990 | 63 | 69 | 0 | 0.009 | 0.034 | 0.008 | 1582 | 1074 |
| KittenTTS Mini 0.8 | 896 | 1187 | 292 | 295 | 0 | 0.040 | 0.083 | 0.036 | 3982 | 1053 |
| Phonon 31m English (Q8) | 297 | 518 | 86 | 91 | 0 | 0.033 | 0.044 | 0.033 | 2374 | 946 |

Against the processor with 8 threads, reading the paragraph:

| Model | RTF on the processor | RTF on the card | Times faster | First audio on the processor | First audio on the card |
|---|---:|---:|---:|---:|---:|
| Kokoro 82M (Q8) | 0.506 | 0.085 | 6.0 | 1490 ms | 512 ms |
| Supertonic 3 (Q8) | 0.199 | 0.009 | 22 | 582 ms | 69 ms |
| KittenTTS Mini 0.8 | 0.273 | 0.040 | 6.8 | 1176 ms | 295 ms |
| Phonon 31m English (Q8) | 0.238 | 0.033 | 7.2 | 578 ms | 91 ms |

- **Every model of the catalog runs on the card**, and the integration tests pass with all four
  on it: the same checks of duration, level and language as on the processor, and each model
  reporting `cuda` as the backend it ran on.
- **First audio goes from over a second to a few tenths**, and to under a tenth for Supertonic
  and Phonon. Kokoro keeps half a second before its first audio whatever the length of the text
  (494 ms for 36 characters, 512 ms for a paragraph), which is also why a short text alone is
  only 3.5 times faster than real time on the card. Why has not been looked into.
- **Loading is no faster**, and for Phonon it is slower (297 ms against 101 ms).
- **Video memory**, read four times a second with `nvidia-smi` while each model synthesized 41
  texts in a row, the paragraph of 641 characters the longest of them: at most 1.9 GiB for
  Kokoro, 1.1 GiB for KittenTTS, 0.7 GiB for Phonon and 0.4 GiB for Supertonic, over the 2.1 GiB
  the desktop already had in use. All of it was back when the process ended.
- **About 1 GiB of the process's memory is not given back on unloading** a model that ran on the
  card, where the processor-only library returns to a few MiB. The library with CUDA also starts
  larger: 170 MiB resident and 257 MiB private before any model, against 5 and 2.
- The warning about quality stands: nobody has listened to what the card produces either. Its
  output was checked the way the processor's was, by measuring the signal.

### ggml's CUDA graphs are turned off

ggml can hand a compute graph it has met twice to CUDA as a "graph" of CUDA's own, and replay
it; audio.cpp builds with that on. With it on, on this card:

- **The process crashed.** Of 13 benchmark processes that synthesized between 31 and 61 texts in
  a row, with Kokoro or with KittenTTS, 5 ended in an access violation. Two of them were traced
  and died at the same place: a null pointer read inside NVIDIA's driver (`nvcuda64.dll`),
  called from ggml's `ggml_cuda_graph_evaluate_and_capture` while Kokoro's decoder ran, in an
  ordinary request, with 5 of the card's 8 GB in use. Before that, 2 of 36 shorter processes had
  ended without printing anything, which was not understood at the time.
- **With the graphs off, 30 such processes in a row ended well**: 15 with Kokoro, 9 with
  KittenTTS and 3 with each of the other two.
- It bought little speed and cost memory, of the process and of the card: Kokoro's peak of video
  memory was 2.8 to 3.2 GiB with the graphs, against 1.9 GiB without.

| Model | RTF, paragraph: on / off | First audio ms, paragraph: on / off | Private MiB loaded: on / off | Private MiB after unload: on / off |
|---|---:|---:|---:|---:|
| Kokoro 82M (Q8) | 0.087 / 0.085 | 503 / 512 | 4774 / 2955 | 2336 / 1072 |
| Supertonic 3 (Q8) | 0.008 / 0.009 | 66 / 69 | 2129 / 1582 | 1593 / 1074 |
| KittenTTS Mini 0.8 | 0.034 / 0.040 | 187 / 295 | 6583 / 3982 | 3097 / 1053 |
| Phonon 31m English (Q8) | 0.025 / 0.033 | 71 / 91 | 2536 / 2374 | 1042 / 946 |

So the service turns them off when it starts, with ggml's own switch, the environment variable
`GGML_CUDA_DISABLE_GRAPHS`. `UTTS_CUDA_GRAPHS=1` in the service's environment leaves them as the
engine library has them. An integration test asks for the same sentence three times on the card
and fails if the engine says it has started using a graph.

Whether the fault is in ggml, in the way audio.cpp uses it or in this version of the driver is
not known. It has been seen on one card, with one driver and one version of CUDA.

## Other machines

These figures are not a benchmark: they come from a single run of the integration tests, which
synthesize one sentence with the model freshly loaded. They are useful for knowing that it works
and in what order of magnitude.

The first three are the GitHub Actions runners (run of commit `26ea67d`), small shared virtual
machines: according to GitHub's documentation, 4 virtual CPUs on Windows and Linux and 3 on
macOS.

| Where | Engine built for | Load ms | Cold first audio ms | RTF of one sentence | Private MiB: before / loaded / after unloading |
|---|---|---:|---:|---:|---|
| `windows-2022`, x64, MSVC 19.44 | `avx2` | 906 | 5084 | 1.17 | 8 / 1769 / 8 |
| `ubuntu-24.04`, x64, GCC 13.3 | `avx2` | 1019 | 4148 | 0.88 | 339 / 2022 / 321 |
| `macos-15`, arm64, AppleClang 17 | `baseline`, without Metal or OpenMP | 1877 | 5699 | 1.07 | 7 / 445 / 5 |
| Ubuntu 24.04 in WSL2, on the machine of the first table | local CPU | — | — | 0.51 | — / 2301 / 601 (resident: 540 MB loaded, 34 MB after unloading) |

- "Private" does not mean the same thing on the three systems: on Windows it is committed
  memory, on Linux the size of the data segment (it counts reserved memory even if it is not
  used) and on macOS the physical footprint (only the pages touched). That is why macOS gives
  445 MiB where Windows gives 1769.
- In WSL2 the memory figure is for the whole service, measured through its API: 2301 MB with the
  model loaded and 601 MB after unloading it. The RTF is that of `utts speak` with a sentence of
  4.0 s.
- The table is one run. In three runs of the macOS runner the RTF of the sentence was 0.93, 1.07
  and 1.56, and the load 1.7, 1.9 and 6.1 s; in two of the Linux one, 0.88 and 1.05. These
  machines vary a lot from one run to the next.
- With an RTF close to 1, streaming reading would have stalls on those virtual machines.

## What changed by measuring

Before and after figures on the machine of the first table, with 8 threads.

| Change | Before | After |
|---|---|---|
| First audio of a text of three sentences (78 characters), over REST | 2543 ms | between 1245 and 1287 ms |
| Pause at the join of two chunks, between sentences | about 850 ms | 335 ms |
| Pause at the join within a sentence | about 850 ms | 143 ms |
| Silence before the first word | about 290 ms | 15 ms |
| Duration of the audio of that text, in three chunks | 6.70 s | 4.77 s |
| Committed memory with Kokoro loaded | 3979-4020 MiB | 1800-1849 MiB |

Speech speed uses Kokoro's native parameter: the same text lasts 6.05 s at 0.75×, 4.28 s at 1.0×
and 2.78 s at 1.5×.

## What has not been measured

- **Other graphics backends and cards:** Vulkan and Metal have not been built. CUDA was run on
  one card, on Windows; not on Linux, and not with two cards.
- **Other models:** the four of the catalog, in one quantization each.
- **Cold load from disk:** every load found the file in the system cache.
- **Audio device latency:** the time between delivering the samples and their being heard.
- **Quality:** nobody has listened to the result. Silence trimming was tuned by measuring the
  signal, not by ear.
- **CPU usage and power consumption.**
- **Several clients at once:** the tests check that they share one model, not how long each one
  takes.
- **Truly slow machines:** limiting the threads on a Ryzen 9 is not equivalent to a low-end CPU.
- **The cost of the transport** (IPC or REST) on its own.
