# Arquitectura

Universal Local TTS convierte los modelos TTS neuronales de [audio.cpp](https://github.com/0xShug0/audio.cpp)
en un servicio de síntesis de voz local y compartido: una especie de «Ollama para TTS» que además
se integra con las interfaces de voz nativas de cada sistema operativo.

Este documento describe la arquitectura objetivo y marca qué partes existen ya. El estado real de
cada pieza está en [PROGRESS.md](PROGRESS.md); la compatibilidad comprobada, en
[COMPATIBILITY.md](COMPATIBILITY.md).

## Principios

1. **Un solo proceso tiene los modelos.** `utts-service` es la única pieza que carga pesos en RAM o
   VRAM. Todo lo demás (CLI, aplicación de escritorio, DLL de SAPI, módulo de Speech Dispatcher,
   extensión de macOS, clientes REST) es un cliente ligero.
2. **El motor es una dependencia sin modificar.** audio.cpp se consume solo a través de su ABI C
   estable (`include/audiocpp.h`, ABI 0.7), como biblioteca dinámica. Cambiar de CPU a CUDA o Vulkan
   es cambiar una DLL, no recompilar el proyecto.
3. **Núcleo portable.** `core/` es C++20 estándar. El código específico de plataforma vive detrás
   de interfaces pequeñas en `platform/`.
4. **Local por defecto.** El servicio escucha en una tubería con nombre o un socket Unix del usuario
   y en `127.0.0.1`. No hay telemetría, cuentas ni red saliente salvo las descargas de modelos que
   el usuario pide.
5. **Honestidad sobre lo comprobado.** Una función no se considera hecha porque compile.

## Vista general

```mermaid
flowchart LR
    subgraph Clientes
        CLI["utts (CLI)"]
        UI["utts-desktop (Qt 6)\nlector universal, bandeja"]
        SAPI["DLL SAPI 5\n(x64 y x86)"]
        SPD["módulo Speech Dispatcher"]
        AU["extensión AVSpeech\n(Audio Unit)"]
        APP["apps de terceros\nSDK C / C++"]
        HTTP["clientes OpenAI\ncurl, Python, JS"]
    end

    subgraph Servicio["utts-service (una instancia por usuario)"]
        IPC["servidor IPC\ntubería con nombre / socket Unix"]
        REST["servidor REST\n127.0.0.1"]
        SVC["TtsService\n(fachada)"]
        SCHED["Scheduler\nprioridades, cancelación"]
        MEM["ModelManager\nresidencia, LRU, idle unload"]
        CAT["Catalog\nmodelos y voces"]
        TXT["normalizador y\nsegmentador de texto"]
        ENG["IEngine\n(AudioCppEngine)"]
    end

    LIB["audiocpp.dll / .so / .dylib\nggml: CPU, CUDA, Vulkan, Metal"]

    CLI & UI & SAPI & SPD & AU & APP --> IPC
    HTTP --> REST
    IPC & REST --> SVC
    SVC --> SCHED --> ENG --> LIB
    SVC --> CAT
    SCHED --> MEM --> ENG
    SCHED --> TXT
```

## Decisión clave: embeber la API C en lugar de envolver `audiocpp_server`

audio.cpp ofrece tres formas de uso: `audiocpp_cli`, `audiocpp_server` y la API C. Se estudió
reutilizar el servidor HTTP existente como servicio central. Se descartó como base, y se reutiliza
como **contrato**:

| Necesidad | `audiocpp_server` | API C embebida |
|---|---|---|
| Sesión caliente compartida entre clientes | Sí | Sí |
| Lazy load, idle unload, límite de modelos residentes | Sí (`lazy_load`, `idle_unload_ms`, `max_loaded_models`) | Se implementa en `ModelManager` |
| Cancelar una síntesis en curso | No: `busy_timeout_ms` no cancela la inferencia | Sí, entre fragmentos |
| IPC local sin puerto TCP en Windows | No (sockets Unix solo en Linux/macOS) | Sí |
| Prioridades (lector de pantalla antes que exportación) | No (FIFO por modelo) | Sí |
| Streaming con cualquier familia | Solo familias con `mode: streaming` | Sí, por fragmentos de texto |
| Instancia única por usuario, modo servicio | No | Sí |
| Controles contra peticiones desde el navegador | CORS desactivado, sin autenticación | Host, Origin y token |

Lo que **sí** se reutiliza de audio.cpp:

- El motor completo, a través de `audiocpp.h`.
- El formato de petición de `POST /v1/audio/speech` (mismos nombres de campo y eventos SSE), para
  que un cliente escrito contra `audiocpp_server` funcione contra `utts-service`.
- El catálogo `model_specs/*.json` como fuente de paquetes, ficheros, repositorios e idiomas. El
  catálogo propio se genera a partir de él y añade lo que falta (licencia, voces, tamaños, medidas).
- La disposición del directorio de modelos y los ficheros `.audiocpp-package-<id>.json`, de modo
  que ambos proyectos pueden compartir la misma carpeta de modelos.

Limitaciones reales de la API C que condicionan el diseño (comprobadas en `audiocpp.h` y
`src/capi/audiocpp.cpp`):

- **No hay cancelación.** `audiocpp_session_run` es síncrono y no acepta ninguna señal de aborto.
  Por eso el servicio segmenta el texto y sintetiza fragmento a fragmento: la cancelación surte
  efecto en la siguiente frontera de fragmento. El audio deja de entregarse de inmediato; el
  fragmento en curso termina en segundo plano y se descarta.
- **No enumera voces ni dispositivos.** Las voces integradas en un GGUF no son consultables, así
  que salen del catálogo. Los dispositivos se detectan con APIs del sistema.
- **No expone el gestor de paquetes** de audio.cpp. Las descargas se implementan en el servicio.
- **Los manejadores no son seguros entre hilos** individualmente. Cada sesión se usa desde un único
  hilo de inferencia.

## Componentes

### `core/` — biblioteca `utts_core`

Independiente de la interfaz gráfica y del sistema operativo.

| Módulo | Responsabilidad |
|---|---|
| `inference/` | `IEngine`, `IEngineModel`, `IEngineSession`. `AudioCppEngine` es la implementación real sobre la API C. |
| `text/` | Normalización (espacios, caracteres de control, Markdown) y segmentación en frases y fragmentos con presupuesto de longitud. |
| `audio/` | Conversión float→PCM16, ganancia, WAV, remuestreo. |
| `models/` | Catálogo de modelos y voces, detección de modelos instalados, descargas con verificación SHA-256. |
| `memory/` | `ModelManager`: carga bajo demanda, LRU, límite de modelos residentes, descarga por inactividad, guarda de memoria libre. |
| `scheduler/` | Cola de trabajos con prioridades, cancelación, colas de salida acotadas y métricas. |
| `service/` | `TtsService`: fachada única que usan IPC y REST. |
| `platform/` | Rutas por usuario, memoria del sistema, instancia única. |

### Flujo de una síntesis

```mermaid
sequenceDiagram
    participant C as Cliente
    participant T as Transporte (IPC o REST)
    participant S as Scheduler
    participant M as ModelManager
    participant E as Sesión audio.cpp

    C->>T: synthesize(texto, voz, velocidad)
    T->>S: submit(petición) → trabajo
    S->>S: normalizar y segmentar texto
    S->>M: acquire(modelo)
    M-->>S: sesión (carga si hace falta)
    loop por cada fragmento
        S->>E: audiocpp_session_run(fragmento)
        E-->>S: PCM float
        S-->>T: formato, segmento, PCM16
        T-->>C: audio en streaming
        Note over S: frontera de fragmento:<br/>¿cancelado? ¿trabajo más prioritario?<br/>¿cola de salida llena?
    end
    S-->>T: fin + estadísticas
    T-->>C: fin
```

### Planificación

Un único hilo de inferencia elige, en cada frontera de fragmento, el siguiente fragmento a
sintetizar:

1. Entre los trabajos ejecutables, el de mayor prioridad: `interactive` (lectores de pantalla,
   SAPI, Speech Dispatcher) > `normal` (lector universal, REST) > `batch` (exportación de ficheros).
2. A igual prioridad, turno rotatorio.
3. Un trabajo cuyo consumidor no ha leído más de `output_high_water_ms` de audio queda aparcado
   hasta que baje de `output_low_water_ms`. Así la memoria por petición está acotada y un cliente
   lento no bloquea a los demás.

El primer fragmento es deliberadamente corto (la misma idea que usa Parrot: 80 caracteres) para
reducir el tiempo hasta el primer audio; los siguientes crecen hasta el límite del modelo.

No hay sondeo activo: el hilo de inferencia duerme en una variable de condición cuando no hay
trabajo, y los consumidores bloquean en la cola de su trabajo.

### Residencia de modelos y memoria

`ModelManager` mantiene los modelos cargados:

- **Carga perezosa**: un modelo se carga en la primera petición que lo usa, o por adelantado con
  `load`.
- **Límite de residentes** (`max_loaded_models`): al superarlo se expulsa el modelo ocioso usado
  hace más tiempo. Un modelo en uso no se expulsa.
- **Descarga por inactividad** (`idle_unload_seconds`): un temporizador libera los modelos sin uso.
- **Guarda de memoria** (`min_free_memory_mb`): antes de cargar se estima el coste a partir del
  tamaño del paquete y se compara con la memoria libre del sistema.
- **Perfiles**: `low-power` (CPU, pocos hilos, un modelo residente, descarga rápida) y
  `performance` (mejor backend disponible, más hilos, modelos residentes).

Mantener pesos en RAM y subirlos a VRAM bajo demanda no existe en audio.cpp. Queda como propuesta
técnica en [docs/proposals/](docs/proposals/) y no se asume en el diseño.

### `api/ipc/` — protocolo local

Transporte: tubería con nombre `\\.\pipe\utts-<SID del usuario>` en Windows; socket Unix en
`$XDG_RUNTIME_DIR/utts/utts.sock` en Linux y en el contenedor del grupo de aplicaciones en macOS.
El acceso se limita al usuario propietario mediante la DACL de la tubería o los permisos del socket.

Trama (little-endian):

| Campo | Tamaño | Descripción |
|---|---|---|
| `length` | 4 | Bytes de carga útil |
| `type` | 1 | `HELLO`, `REQUEST`, `RESPONSE`, `AUDIO`, `EVENT`, `END`, `ERROR`, `CANCEL` |
| `flags` | 1 | Reservado |
| `reserved` | 2 | Cero |
| `request_id` | 4 | Correlación elegida por el cliente |

Los mensajes de control llevan JSON; `AUDIO` lleva PCM16 crudo. Una conexión multiplexa peticiones
por `request_id`, y `CANCEL` puede enviarse mientras llega audio. El protocolo tiene versión
(`HELLO`) para que adaptadores antiguos sigan funcionando con servicios nuevos.

### `api/rest/` — API HTTP

Servidor [cpp-httplib](https://github.com/yhirose/cpp-httplib) enlazado solo a `127.0.0.1`.
`POST /v1/audio/speech` es compatible con OpenAI; el resto son extensiones bajo `/v1/` documentadas
en [docs/api/openapi.yaml](docs/api/openapi.yaml).

Controles de seguridad:

- Enlace exclusivo a loopback salvo `--listen` explícito.
- Validación de la cabecera `Host` (bloquea DNS rebinding).
- Rechazo de peticiones con cabecera `Origin` que no esté en la lista de permitidos (bloquea
  páginas web que intentan usar el servicio). Sin CORS por defecto.
- `Content-Type: application/json` obligatorio en `POST`.
- Los endpoints que cambian estado (descargar, borrar, cargar, descargar de memoria, apagar)
  exigen un token guardado en un fichero legible solo por el usuario.
- Límite de tamaño de cuerpo y de longitud de texto.

### `sdk/` — SDK nativo

`sdk/c/utts.h` es una ABI C estable con manejadores opacos: conectar, enumerar modelos y voces,
sintetizar con callbacks, cancelar, consultar errores y liberar. `sdk/cpp/utts.hpp` es un envoltorio
C++ solo de cabeceras con RAII. El SDK habla IPC con el servicio y lo arranca si no está en marcha.

### Adaptadores de plataforma

Todos son clientes del SDK y no cargan modelos.

```mermaid
flowchart TB
    subgraph Windows
        A1["Aplicación SAPI 5\n(Balabolka, NVDA, System.Speech)"] --> A2["utts_sapi.dll\nISpTTSEngine"]
    end
    subgraph Linux
        B1["spd-say, Orca"] --> B2["speech-dispatcher"] --> B3["sd_utts\n(módulo de salida)"]
    end
    subgraph macOS
        C1["AVSpeechSynthesizer,\nVoiceOver"] --> C2["extensión Audio Unit\nAVSpeechSynthesisProviderAudioUnit"]
    end
    A2 & B3 & C2 --> S["utts-service"]
```

Los detalles y limitaciones de cada integración están en [COMPATIBILITY.md](COMPATIBILITY.md) y en
[docs/research/](docs/research/).

### `apps/desktop/` — aplicación Qt

Aplicación Qt 6 Widgets residente en la bandeja: lector universal de texto seleccionado, gestor de
modelos y voces, ajustes. Es un cliente más del servicio y puede cerrarse sin detenerlo.

**Por qué Qt Widgets.** Se comparó con alternativas C++ ligeras:

| Opción | Accesibilidad | Memoria en reposo | Distribución | Veredicto |
|---|---|---|---|---|
| Qt 6 Widgets | UIA, AT-SPI y NSAccessibility integrados | Decenas de MB | LGPLv3, enlace dinámico | **Elegida** |
| Qt Quick/QML | Buena, menos madura en lectores | Mayor (motor QML, escena GPU) | LGPLv3 | Descartada: más memoria sin beneficio aquí |
| wxWidgets | Controles nativos, buena | Baja | Licencia permisiva | Alternativa razonable; menos soporte de Wayland y de bandeja |
| Dear ImGui | Ninguna para lectores de pantalla | Muy baja, pero redibuja | MIT | Descartada: inaccesible |
| FLTK | Sin UIA ni AT-SPI | Muy baja | LGPL con excepción | Descartada: inaccesible |
| Win32 + GTK + AppKit nativos | Excelente | Mínima | Tres interfaces distintas | Descartada: triplica el trabajo |

Un proyecto de accesibilidad necesita que su propia interfaz funcione con lectores de pantalla, lo
que deja a Qt Widgets y wxWidgets como únicas opciones realistas. Qt aporta además atajos, bandeja,
multimedia y red en una sola dependencia. El coste de memoria se mitiga manteniendo la aplicación
gráfica separada del servicio: quien solo use SAPI o REST no la necesita abierta.

## Estructura del repositorio

```
apps/        service/ (utts-service), cli/ (utts), desktop/ (utts-desktop)
core/        biblioteca utts_core: inference, text, audio, models, memory, scheduler, service, platform
api/         ipc/ (protocolo y transporte), rest/ (rutas HTTP y OpenAPI)
sdk/         c/ (utts.h, biblioteca cliente), cpp/ (envoltorio C++)
adapters/    windows-sapi/, linux-speechd/, macos-avspeech/
tests/       unit/, integration/, compatibility/, benchmarks/
packaging/   windows/, linux/, macos/
catalog/     catálogo de modelos y voces
scripts/     compilación del motor y utilidades
docs/        investigación, API, propuestas
third_party/ dependencias de una sola cabecera, con sus licencias
```

Cambios respecto a la estructura propuesta inicialmente:

- `core/voices` se funde en `core/models`: en audio.cpp una voz es un atributo de un paquete de
  modelo, no una entidad independiente.
- `platform/` vive dentro de `core/` como `core/src/platform/`, porque solo el núcleo lo usa.
- Se añade `catalog/` para que los datos del catálogo sean editables sin tocar código.
- audio.cpp no se copia en `third_party/`: se compila aparte con `scripts/build-audiocpp.*` o se
  usa un paquete precompilado, y se localiza con `UTTS_AUDIOCPP_ROOT`.

## Dependencias de ejecución

| Dependencia | Uso | Licencia |
|---|---|---|
| audio.cpp (biblioteca C) | Inferencia | Apache-2.0 |
| eSpeak-ng (enlazado en la biblioteca de audio.cpp) | Fonemización de Kokoro y otras familias | GPL-3.0-or-later |
| cpp-httplib | Servidor REST | MIT |
| nlohmann/json | JSON | MIT |
| miniaudio | Reproducción en la CLI | MIT-0 o dominio público |
| Qt 6 (solo `utts-desktop`) | Interfaz gráfica | LGPL-3.0 |

No hay Electron, Tauri, Rust, Python, Node.js ni WebView en ejecución. El análisis de licencias
está en [LICENSES.md](LICENSES.md).
