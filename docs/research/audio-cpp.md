# audio.cpp

Análisis de [0xShug0/audio.cpp](https://github.com/0xShug0/audio.cpp) como motor del proyecto.
Todo lo que sigue se ha comprobado en el commit `def3c5f0` del 18-12-2026 (rama `codex/chotu-tts`
de [estebanstifli/audio.cpp](https://github.com/estebanstifli/audio.cpp)), leyendo el código y la
documentación indicados, o ejecutándolo. Ese commit es el `76364fe` del repositorio original más
ocho commits que solo añaden el modelo comunitario Chotu-TTS: no tocan la API C, el servidor ni
Kokoro. Lo que no se ha podido comprobar se dice expresamente.

## Qué es

Un motor de inferencia de audio en C++ sobre [ggml](https://github.com/ggml-org/ggml): TTS, ASR,
conversión de voz, VAD, música y más, con unos 170 paquetes de modelo descritos en
`model_specs/*.json`. Licencia **Apache-2.0**. Se usa de tres formas:

| Forma | Dónde | Para qué |
|---|---|---|
| `audiocpp_cli` | `app/cli/` | Una ejecución por proceso. |
| `audiocpp_server` | `app/server/` | Servidor HTTP con modelos residentes e interfaz web. |
| API C | `include/audiocpp.h`, `src/capi/` | Embeber el motor en otro programa. |

## La API C (ABI 0.7.0)

Opción de compilación `AUDIOCPP_BUILD_C_API=ON` (`CMakeLists.txt:189`); produce `audiocpp.dll` /
`libaudiocpp.so` / `.dylib`. Documentada en `docs/c_api.md`. La cabecera declara 82 funciones con
manejadores opacos:

- `audiocpp_registry_*`: registro de familias de modelo compiladas en la biblioteca.
- `audiocpp_model_load` / `_free` / `_supports*` / `_language*` / `_option*`: carga de un paquete y
  consulta de lo que acepta (tareas, idiomas, opciones de sesión y de petición declaradas).
- `audiocpp_session_create` / `_prepare` / `_run` / `_run_batch*` / `_backend` / `_free`.
- `audiocpp_request_set_*`: texto, idioma, `voice_id`, audio de referencia, velocidad
  (`speaking_rate`), opciones con nombre.
- `audiocpp_result_*`: audio, texto, segmentos, palabras, artefactos.
- `audiocpp_stream_*` y `audiocpp_event_*`: modo de flujo para las familias que lo implementan.
- `audiocpp_last_error`, `audiocpp_status_string`, `audiocpp_log_set`, `audiocpp_abi_version`,
  `audiocpp_build_version`.

Comprobado al integrarla ([core/src/inference/audiocpp_engine.cpp](../../core/src/inference/audiocpp_engine.cpp)):

- **No hay cancelación.** `audiocpp_session_run` es síncrono y no recibe ninguna señal de aborto.
- **No enumera voces.** Las voces empaquetadas en un GGUF (las 54 de Kokoro, por ejemplo) no son
  consultables; hay que conocer sus identificadores.
- **No enumera dispositivos.** El backend se pide por nombre al crear la sesión
  (`audiocpp_session_backend` informa del que quedó).
- **Los manejadores no son seguros entre hilos** individualmente; manejadores distintos sí pueden
  usarse a la vez desde hilos distintos (`docs/c_api.md`, «Contract»). Aquí cada sesión se usa
  desde un único hilo de inferencia.
- **Las opciones de sesión llevan el prefijo de la familia** (`kokoro_tts.weight_type`) y un nombre
  desconocido **se acepta en silencio**. Un error tipográfico no da error: simplemente no hace nada.
  Por eso el catálogo propio solo lleva opciones comprobadas una a una.
- La cadena de versión de la compilación local es `dev` (`AUDIOCPP_VERSION`, `CMakeLists.txt:5`).

## El servidor `audiocpp_server`

`app/server/README.md` y `app/server/api.md`. Relevante para este proyecto:

- `POST /v1/audio/speech` con los campos `model`, `input`, `voice`, `language`, `speed`, `seed`,
  `options`, `stream`, `stream_format` (`sse` | `audio`) y `response_format`. Es el contrato que
  `utts-service` reproduce.
- `GET /v1/audio/voices`, `GET /v1/models`, `GET /health`, `POST /v1/models/load|unload`.
- **Residencia de modelos nativa en el servidor**: `lazy_load`, `max_loaded_models` (expulsa el
  modelo ocioso usado hace más tiempo) e `idle_unload_ms`, además de una guarda opcional de memoria
  libre (`app/server/README.md:507-552`). Esta lógica vive en la aplicación servidor, **no en la
  API C**.
- Escucha en `127.0.0.1:8080` por defecto y admite `--host unix:/ruta` en Linux y macOS. No tiene
  autenticación ni comprobación de `Host` u `Origin`.
- Una petición en curso no se puede cancelar: `busy_timeout_ms` limita la espera en cola, no la
  inferencia.
- El gestor de paquetes (descarga e instalación desde Hugging Face) es una opción aparte,
  `AUDIOCPP_BUILD_NATIVE_MODEL_MANAGER`, expuesta por rutas `/v1/ui/models/*` pensadas para su
  interfaz web.

La comparación que llevó a embeber la API C en lugar de envolver este servidor está en
[ARCHITECTURE.md](../../ARCHITECTURE.md#decisión-clave-embeber-la-api-c-en-lugar-de-envolver-audiocpp_server).

## Backends

Opciones de ggml en `CMakeLists.txt:138-169`: CPU (con OpenMP), CUDA, HIP/ROCm, Vulkan, WebGPU,
SYCL, Metal, y rutas específicas (RKNN, NEON, ANE). El backend se elige al compilar la biblioteca;
una biblioteca compilada con CUDA sigue pudiendo crear sesiones en CPU.

**Comprobado aquí:** solo CPU en Windows x64 (MSVC 14.44). CUDA, Vulkan y Metal no se han compilado
ni probado todavía en este proyecto; ver [COMPATIBILITY.md](../../COMPATIBILITY.md).

## Modelos TTS ligeros

Familias compiladas en la biblioteca de este proyecto ([scripts/build-audiocpp.ps1](../../scripts/build-audiocpp.ps1)):
`kokoro_tts`, `piper_tts`, `kitten_tts`, `pocket_tts`, `supertonic`, `gradium_phonon`, más los VAD
`silero_vad` y `marblenet_vad`. De ellas, **solo Kokoro está verificada y en el catálogo**; las
demás compilan pero aún no se han probado con pesos reales.

### Kokoro-82M (`kokoro_tts`)

`docs/models/kokoro_tts.md`, `model_specs/kokoro_tts.json`, `src/models/kokoro_tts/session.cpp`.

- 82 M de parámetros, 24 kHz mono. Paquete `kokoro-82m-q8_0.gguf` de 189,6 MB en
  [audio-cpp/audio.cpp-gguf](https://huggingface.co/audio-cpp/audio.cpp-gguf).
- 54 voces integradas. El catálogo ofrece 49 en 8 idiomas (inglés de EE. UU. y británico, español,
  francés, italiano, portugués de Brasil, hindi y chino mandarín); cada una se ha sintetizado en
  las pruebas de integración.
- **Japonés excluido**: necesita `libmecab` y el diccionario UniDic, que no van en el GGUF. Sus
  5 voces no se ofrecen hasta que eso esté resuelto.
- Fonemización con **eSpeak-ng** (GPL-3.0-or-later) para todos los idiomas salvo el chino. Se
  enlaza estáticamente con `AUDIOCPP_STATIC_ESPEAK=ON` y sus datos van en `espeak-ng-data.bin` junto
  al ejecutable. Consecuencias de licencia en [LICENSES.md](../../LICENSES.md).
- **Velocidad nativa**: `speaking_rate` funciona (medido: la misma frase dura 6,8 s a 0,75×, 4,9 s
  a 1,0× y 3,2 s a 1,5×).
- **El modo `streaming` de la familia emite por fragmento de texto**, no por trama de audio. Es
  equivalente a segmentar el texto fuera y ejecutar una sesión por fragmento, que es lo que hace
  `utts-service` y lo que le permite cancelar y priorizar entre fragmentos.
- Límite práctico de fragmento: 240 caracteres (100 en chino).
- Memoria: los grafos reservan arenas grandes. Con los valores por defecto el proceso compromete
  unos 4 GiB con el modelo cargado aunque residan en RAM unos 500-700 MiB. Hay opciones de sesión
  que lo reducen; ver la propuesta 4 en [docs/proposals](../proposals/audio-cpp-upstream.md).

### Hallazgo: el GGUF publicado cambió sin cambiar de tamaño

El `kokoro-82m-q8_0.gguf` del clon local (SHA-256 `575e2e8b…`) y el publicado en Hugging Face en
el commit `b0cc520b36eb…` (SHA-256 `9a4ca6176460…`) tienen el mismo tamaño, 189 550 976 bytes, y
distinto contenido. El catálogo fija la revisión del repositorio para que la suma de verificación
sea estable, y la detección de «instalado» se hace por tamaño para aceptar ambos.

## Qué se reutiliza, qué se adapta y qué es nuevo

| | |
|---|---|
| **Se reutiliza tal cual** | El motor completo a través de `audiocpp.h`, sin modificar. Los paquetes GGUF publicados. La disposición del directorio de modelos, de modo que ambos proyectos pueden compartir carpeta. |
| **Se adapta** | El contrato de `POST /v1/audio/speech` (nombres de campo, eventos SSE). Los `model_specs/*.json` como fuente del catálogo ([scripts/gen_catalog.py](../../scripts/gen_catalog.py)). La política de residencia del servidor (carga perezosa, LRU, inactividad), reimplementada sobre la API C. |
| **Es nuevo** | Servicio de instancia única por usuario, IPC local, planificador con prioridades y cancelación, catálogo de voces, controles de acceso del API REST, SDK y adaptadores del sistema operativo. |

Mejoras que convendría proponer al proyecto original: [docs/proposals/audio-cpp-upstream.md](../proposals/audio-cpp-upstream.md).
