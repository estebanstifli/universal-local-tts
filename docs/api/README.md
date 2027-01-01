# REST API

The service listens on `http://127.0.0.1:7701` (on the loopback interface only). The formal
description is in [openapi.yaml](openapi.yaml); the running service also serves it at
`GET /api/openapi.yaml`.

For a native application on the same machine the [SDK](../../sdk/) over IPC is usually the better
fit: it needs no HTTP library, starts the service if necessary and reports sentence boundaries.
REST exists for whatever already speaks HTTP: OpenAI clients, scripts and other languages.

## What is compatible with what

| Path | Method | Origin of the design | Token |
|---|---|---|---|
| `/v1/audio/speech` | POST | **OpenAI** | no |
| `/v1/models` | GET | **OpenAI** | no |
| `/health` | GET | audio.cpp server | no |
| `/v1/audio/voices` | GET | audio.cpp server | no |
| `/v1/models/load`, `/v1/models/unload` | POST | audio.cpp server | yes |
| `/api/status` | GET | extension | no |
| `/api/models` | GET | extension | no |
| `/api/voices` | GET | extension | no |
| `/api/languages` | GET | extension | no |
| `/api/devices` | GET | extension | no |
| `/api/memory` | GET | extension | no |
| `/api/metrics` | GET | extension | no |
| `/api/models/load`, `/api/models/unload` | POST | extension | yes |
| `/api/models/refresh` | POST | extension | yes |
| `/api/models/download`, `/api/models/remove` | POST | extension | yes |
| `/api/models/prepare` | POST | extension | yes |
| `/api/check` | GET | extension | no |
| `/api/check`, `/api/check/cancel` | POST | extension | yes |
| `/api/recordings` | GET | extension | no |
| `/api/downloads` | GET | extension | no |
| `/api/downloads/cancel` | POST | extension | yes |
| `/api/config` | GET | extension | no |
| `/api/config` | POST | extension | yes |
| `/api/cancel` | POST | extension | yes |
| `/api/shutdown` | POST | extension | yes |
| `/api/openapi.yaml` | GET | extension | no |

**The catalog** (`GET /api/models`) has the four models this project tried (`verified`) and
every other model the engine can speak with, more than two hundred, as audio.cpp describes them.
One of those has no voices until it is installed and *prepared*: the service loads it and has
it say a sentence, by itself after the download, and `preparation` in `GET /api/models` then
says whether it works, where it runs, and whether it has voices of its own or speaks with the
recordings of the voice store (`GET /api/recordings`). `POST /api/models/prepare` asks for that
again.

**Downloading a model** takes the name of a model of the catalog and nothing else: the address,
the sizes and the SHA-256 checksums are those of the catalog shipped with the service, so the API
cannot be used to make the service fetch an arbitrary URL or write an arbitrary file. A file is
installed only when size and checksum match; an interrupted download is continued by the next
request. `utts pull` and `utts rm` do the same from the command line. Models can still be
installed by copying them into the models directory and calling `/api/models/refresh`.

```sh
# TOKEN: the contents of the api-token file whose path `utts status` shows
curl -X POST http://127.0.0.1:7701/api/models/download \
     -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" -d '{"model": "kokoro-82m"}'
curl http://127.0.0.1:7701/api/downloads
```

**Changing settings** without a restart is possible for the default model, the backend, the
device, the threads, the three memory limits and the folder the models are installed in, and
for nothing else: what decides who may call the API (`rest_*`) is read when the service starts
and cannot be changed through the API. A change is written into `config.json` first, next to
what the file already had, and is not made when that fails. `utts config` does the same from
the command line, and the reader from its settings.

```sh
curl http://127.0.0.1:7701/api/config
curl -X POST http://127.0.0.1:7701/api/config \
     -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" \
     -d '{"default_model": "supertonic-3", "idle_unload_seconds": 600}'
```

**The models folder** is the setting `models_dir`, a full path on any drive. Changing it moves
the installed models and the unfinished downloads there, so the request lasts as long as the
move does: no time within a drive, the time of a copy to another one. The answer lists, in
`models_moved`, the models that moved and the ones that stayed where they were, which are
still found. It is refused with 429 while something is being read or downloaded.

```sh
curl -X POST http://127.0.0.1:7701/api/config --max-time 3600 \
     -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" \
     -d '{"models_dir": "E:\\Speech\\models"}'
```

**The graphics cards** are in `GET /api/devices`: `engine.devices` lists them as the engine
counts them (`backend`, `index`, `name`, `kind` — `gpu` for a card with memory of its own,
`igpu` for graphics that share the memory of the computer — and `memory_mb`), which is what the
setting `device` means; `target` is the backend and device the settings come to on this
computer. `device: -1` leaves the choice to the service.

**A check of the computer** measures a model on the processor and on each card. `POST
/api/check` (optionally `{"model": ..., "voice": ...}`) starts one and answers at once;
`GET /api/check` says how it stands (`state`: `none`, `running`, `done`, `cancelled`, `failed`)
and, when it is done, has `results` (one for each thing tried, with `rtf`, the seconds it takes
to make a second of speech, and a `verdict`: `fast`, `keeps_up` or `slow`), `fastest`,
`recommended` (what to give `POST /api/config` to use it), `in_use` and `report`, the same as
text. It is refused with 429 while a text is being read. See
[Check this computer](../configuration.md#check-this-computer).

```sh
curl -X POST http://127.0.0.1:7701/api/check -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" -d '{}'
curl http://127.0.0.1:7701/api/check
```

**The voices of the system** (Windows) are the model `system-voices`, marked `built_in` in
`GET /api/models`: always installed, with nothing to download, prepare or remove.

### `POST /v1/audio/speech` compared with OpenAI

| Field | Behavior |
|---|---|
| `input` | Same. Without the 4096-character limit: the service chunks the text (configurable maximum, 500 000 by default). |
| `model` | Optional. Accepts a catalog identifier (`kokoro-82m`, `supertonic-3`, `kitten-mini`, `phonon-31m-en`), the alias `kokoro` and, so that existing clients do not have to be touched, `tts-1`, `tts-1-hd` and `gpt-4o-mini-tts`, which select the default model. A model that is not loaded is loaded for the request, in place of the one that was. |
| `voice` | Optional. Voice identifier (`ef_dora`, `es-F1`, `Leo`), `model/voice`, or an OpenAI voice name (`alloy`, `ash`, `ballad`, `coral`, `echo`, `fable`, `nova`, `onyx`, `sage`, `shimmer`, `verse`), which is mapped to a voice of Kokoro. Also `{"id": "..."}`. A voice identifier is unique among the models this project tried, so there the voice also chooses its model without `model`. Among the other models two can have a voice of the same name, as every model that reads with recordings has one for each recording: name the model, or write `model/voice`. Supertonic's ten voices speak 31 languages each and are listed once for every language: `es-F1` is F1 speaking Spanish. |
| `speed` | Same, from 0.25 to 4. |
| `response_format` | `mp3` (the default, as with OpenAI), `wav` and `pcm` are actually produced. MP3 is encoded by LAME at the sample rate of the model: 64 kbit/s for mono audio up to 24 kHz, 96 kbit/s above. **`opus`, `aac` and `flac` are answered in WAV** with the `X-UTTS-Format-Fallback: wav` header, because the service has no encoder for them. |
| `stream_format` | `audio` (default) or `sse`, with the same `speech.audio.delta` and `speech.audio.done` events. |
| `instructions` | Ignored: no model of the catalog takes style instructions. |
| `stream` | Extension: sends the audio as it is synthesized. `pcm` and `sse` always do. |
| `language`, `volume`, `priority`, `input_format`, `seed`, `options` | Extensions, described in [openapi.yaml](openapi.yaml). |

Errors use the OpenAI envelope, `{"error": {"message", "type", "code", "param"}}`, so that client
libraries show the message.

Closing the connection cancels the synthesis. With streaming responses, the `X-UTTS-Request-Id`
header also makes it possible to cancel it from another connection with `POST /api/cancel`.

## Security

The service is not reachable from another machine, but it is reachable from any web page open in
the user's browser, which can make requests to `127.0.0.1`. That is why every request goes,
before its body is read, through these checks (implemented in
[api/rest/src/security.cpp](../../api/rest/src/security.cpp) and tested in
[tests/api/test_security.cpp](../../tests/api/test_security.cpp) and
[tests/api/test_rest.cpp](../../tests/api/test_rest.cpp)):

1. **`Host`** must be a loopback address with the port of the service. This stops
   *DNS rebinding*.
2. **`Origin`**: if the request carries one, it must be in `rest_allowed_origins`. By default the
   list is empty, so no web page can call the API.
3. **`Sec-Fetch-Site`**: requests that the browser marks as coming from another site are rejected
   (images, `<audio>`, navigations).
4. **`Content-Type`**: a body must be declared as `application/json`, which prevents the form
   submissions that the browser makes without asking.
5. **Token**: everything that is not a GET needs `Authorization: Bearer <token>`, except
   `POST /v1/audio/speech`. With `rest_require_token` all calls need it.
6. **Exclusive port**: no other process can bind to the same port to impersonate the service.

The token is generated on the first start (64 hexadecimal characters) in the `api-token` file of
the user's configuration directory, readable only by that user. `utts status` shows its path.

What these checks do **not** prevent: another program running under the same user's account
requesting speech synthesis. Reading the token is also within its reach. The trust boundary is
the user account, the same as on the IPC channel.

Listening outside `127.0.0.1` requires setting `rest_allow_remote` to `true` in the
configuration; without it the service refuses to start the REST API on that address. With it,
all calls require the token. The traffic is not encrypted: for use over a network a proxy with
TLS in front is needed.

## Examples

All of them assume the service is running (`utts start`) and a model is installed.

| Language | File | What it shows |
|---|---|---|
| curl | [examples/curl.sh](examples/curl.sh) | Complete WAV, streaming PCM, call with token |
| Python | [examples/speak.py](examples/speak.py) | Standard library only; WAV or streaming PCM with time to first audio; use with the `openai` client |
| JavaScript | [examples/speak.mjs](examples/speak.mjs) | Node 18+, `fetch`, streaming WAV |
| PowerShell | [examples/speak.ps1](examples/speak.ps1) | Synthesis, playback and unloading the model with token |
| C++ | [examples/rest_client.cpp](examples/rest_client.cpp) | cpp-httplib, streaming PCM; it is built with the project as `utts_example_rest` |

With the official OpenAI client for Python:

```python
from openai import OpenAI

client = OpenAI(base_url="http://127.0.0.1:7701/v1", api_key="unused")
with client.audio.speech.with_streaming_response.create(
    model="kokoro", voice="af_heart", input="Hello!"
) as response:
    response.stream_to_file("hello.mp3")
```
