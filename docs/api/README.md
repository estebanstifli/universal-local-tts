# API REST

El servicio escucha en `http://127.0.0.1:7701` (solo en la interfaz de bucle local). La descripción
formal está en [openapi.yaml](openapi.yaml); el servicio en marcha la sirve también en
`GET /api/openapi.yaml`.

Para una aplicación nativa en la misma máquina suele convenir más el [SDK](../../sdk/) sobre IPC:
no necesita biblioteca HTTP, arranca el servicio si hace falta e informa de las fronteras de frase.
REST existe para lo que ya habla HTTP: clientes de OpenAI, scripts y otros lenguajes.

## Qué es compatible con qué

| Ruta | Método | Origen del diseño | Token |
|---|---|---|---|
| `/v1/audio/speech` | POST | **OpenAI** | no |
| `/v1/models` | GET | **OpenAI** | no |
| `/health` | GET | servidor de audio.cpp | no |
| `/v1/audio/voices` | GET | servidor de audio.cpp | no |
| `/v1/models/load`, `/v1/models/unload` | POST | servidor de audio.cpp | sí |
| `/api/status` | GET | extensión | no |
| `/api/models` | GET | extensión | no |
| `/api/voices` | GET | extensión | no |
| `/api/languages` | GET | extensión | no |
| `/api/devices` | GET | extensión | no |
| `/api/memory` | GET | extensión | no |
| `/api/metrics` | GET | extensión | no |
| `/api/models/load`, `/api/models/unload` | POST | extensión | sí |
| `/api/models/refresh` | POST | extensión | sí |
| `/api/cancel` | POST | extensión | sí |
| `/api/shutdown` | POST | extensión | sí |
| `/api/openapi.yaml` | GET | extensión | no |

Todavía no existe ninguna ruta de **descarga de modelos**: llegará con la fase 4 (ver
[PLAN.md](../../PLAN.md)). Hoy los modelos se instalan copiándolos al directorio de modelos y
llamando a `/api/models/refresh`.

### `POST /v1/audio/speech` frente a OpenAI

| Campo | Comportamiento |
|---|---|
| `input` | Igual. Sin el límite de 4096 caracteres: el servicio trocea el texto (máximo configurable, 500 000 por defecto). |
| `model` | Opcional. Acepta el identificador del catálogo (`kokoro-82m`), el alias `kokoro` y, para no tener que tocar clientes existentes, `tts-1`, `tts-1-hd` y `gpt-4o-mini-tts`, que eligen el modelo por defecto. |
| `voice` | Opcional. Identificador de voz (`ef_dora`), `modelo/voz`, o un nombre de voz de OpenAI (`alloy`, `ash`, `ballad`, `coral`, `echo`, `fable`, `nova`, `onyx`, `sage`, `shimmer`, `verse`), que se traduce a una voz del modelo. También `{"id": "..."}`. |
| `speed` | Igual, de 0,25 a 4. |
| `response_format` | `wav` y `pcm` se producen de verdad. **`mp3`, `opus`, `aac` y `flac` se responden en WAV** con la cabecera `X-UTTS-Format-Fallback: wav`, porque el servicio aún no incluye ningún codificador. El valor por defecto es `wav`, no `mp3`. |
| `stream_format` | `audio` (por defecto) o `sse`, con los mismos eventos `speech.audio.delta` y `speech.audio.done`. |
| `instructions` | Se ignora: Kokoro no admite instrucciones de estilo. |
| `stream` | Extensión: envía el audio según se sintetiza. `pcm` y `sse` siempre lo hacen. |
| `language`, `volume`, `priority`, `input_format`, `seed`, `options` | Extensiones, descritas en [openapi.yaml](openapi.yaml). |

Los errores usan el sobre de OpenAI, `{"error": {"message", "type", "code", "param"}}`, de modo que
las bibliotecas cliente muestran el mensaje.

Cerrar la conexión cancela la síntesis. Con respuestas en streaming, la cabecera
`X-UTTS-Request-Id` permite además cancelarla desde otra conexión con `POST /api/cancel`.

## Seguridad

El servicio no es alcanzable desde otra máquina, pero sí desde cualquier página web abierta en el
navegador del usuario, que puede hacer peticiones a `127.0.0.1`. Por eso cada petición pasa, antes
de leerse su cuerpo, por estos controles (implementados en
[api/rest/src/security.cpp](../../api/rest/src/security.cpp) y probados en
[tests/api/test_security.cpp](../../tests/api/test_security.cpp) y
[tests/api/test_rest.cpp](../../tests/api/test_rest.cpp)):

1. **`Host`** debe ser una dirección de bucle local con el puerto del servicio. Corta el
   *DNS rebinding*.
2. **`Origin`**: si la petición lo trae, debe estar en `rest_allowed_origins`. Por defecto la
   lista está vacía, así que ninguna página web puede llamar a la API.
3. **`Sec-Fetch-Site`**: se rechazan las peticiones que el navegador marca como de otro sitio
   (imágenes, `<audio>`, navegaciones).
4. **`Content-Type`**: un cuerpo debe declararse `application/json`, lo que impide los envíos de
   formulario que el navegador hace sin preguntar.
5. **Token**: todo lo que no sea GET necesita `Authorization: Bearer <token>`, salvo
   `POST /v1/audio/speech`. Con `rest_require_token` lo necesitan todas las llamadas.
6. **Puerto en exclusiva**: ningún otro proceso puede enlazarse al mismo puerto para suplantar al
   servicio.

El token se genera en el primer arranque (64 caracteres hexadecimales) en el fichero `api-token`
del directorio de configuración del usuario, legible solo por ese usuario. `utts status` muestra su
ruta.

Lo que estos controles **no** impiden: que otro programa que se ejecute con la cuenta del mismo
usuario pida síntesis de voz. Leer el token también está a su alcance. El límite de confianza es
la cuenta de usuario, igual que en el canal IPC.

Escuchar fuera de `127.0.0.1` exige poner `rest_allow_remote` a `true` en la configuración; sin
ello el servicio se niega a arrancar la API REST en esa dirección. Con ello, todas las llamadas
exigen el token. El tráfico no va cifrado: para uso en red hace falta un proxy con TLS delante.

## Ejemplos

Todos suponen el servicio en marcha (`utts start`) y un modelo instalado.

| Lenguaje | Fichero | Qué muestra |
|---|---|---|
| curl | [examples/curl.sh](examples/curl.sh) | WAV completo, PCM en streaming, llamada con token |
| Python | [examples/speak.py](examples/speak.py) | Solo biblioteca estándar; WAV o PCM en streaming con tiempo hasta el primer audio; uso con el cliente `openai` |
| JavaScript | [examples/speak.mjs](examples/speak.mjs) | Node 18+, `fetch`, WAV en streaming |
| PowerShell | [examples/speak.ps1](examples/speak.ps1) | Síntesis, reproducción y descarga del modelo con token |
| C++ | [examples/rest_client.cpp](examples/rest_client.cpp) | cpp-httplib, PCM en streaming; se compila con el proyecto como `utts_example_rest` |

Con el cliente oficial de OpenAI para Python:

```python
from openai import OpenAI

client = OpenAI(base_url="http://127.0.0.1:7701/v1", api_key="unused")
with client.audio.speech.with_streaming_response.create(
    model="kokoro", voice="af_heart", input="Hello!", response_format="wav"
) as response:
    response.stream_to_file("hello.wav")
```
