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

### `core/` — bibliotecas `utts_core` y `utts_engine_audiocpp`

Independiente de la interfaz gráfica y del sistema operativo. `utts_core` no enlaza audio.cpp:
llega al motor solo a través de la interfaz `IEngine`. La única pieza que enlaza la biblioteca del
motor es `utts_engine_audiocpp` (un fichero), de modo que todo lo demás, incluidos los servidores
y sus pruebas, se compila y se prueba sin el motor (`-DUTTS_BUILD_SERVICE=OFF`).

| Módulo | Responsabilidad |
|---|---|
| `inference/` | `IEngine`, `IEngineModel`, `IEngineSession`. `AudioCppEngine`, en `utts_engine_audiocpp`, es la implementación real sobre la API C. |
| `text/` | Normalización (espacios, caracteres de control, Markdown) y segmentación en frases y fragmentos con presupuesto de «coste de habla». |
| `audio/` | Conversión float→PCM16, ganancia, mezcla a mono, WAV, recorte del silencio de relleno y cambio de velocidad sin alterar el tono (WSOLA) para los modelos que no lo hacen de forma nativa. |
| `models/` | Catálogo de modelos y voces, alias, detección de modelos instalados. Las descargas con verificación SHA-256 llegan en la fase 4. |
| `service/` | `TtsService`: planificador y gestor de residencia en una sola pieza. Cola con prioridades, cancelación, colas de salida acotadas, carga bajo demanda, LRU, descarga por inactividad, guarda de memoria y métricas. Es la fachada única que usan IPC y REST. |
| `platform/` | Rutas por usuario, memoria del sistema y del proceso, GPU visibles, instancia única. |

En los diagramas que siguen, «Scheduler» y «ModelManager» son los dos papeles de `TtsService`, no
clases separadas: qué fragmento se sintetiza y qué modelo está residente se deciden bajo el mismo
cerrojo.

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
   lento no bloquea a los demás. Un trabajo aparcado que nadie lee se cancela pasado un tiempo.
4. Cambiar de modelo cuesta una carga, así que a igual prioridad se prefiere seguir con el modelo
   residente; un trabajo que espera a otro modelo no aguarda más de 10 s.

**Cancelación.** audio.cpp no permite interrumpir una inferencia en curso, de modo que la
cancelación actúa en dos niveles: el consumidor queda libre al instante (medido: menos de 0,01 ms)
y el audio pendiente se descarta; el fragmento que el motor ya está calculando termina y se tira, y
no se empieza ninguno más. Por eso los fragmentos son cortos. Una retrollamada de aborto en el
motor es una de las [propuestas](docs/proposals/) para audio.cpp.

### Troceado del texto

El motor entrega el audio de un fragmento de una vez, así que el tamaño de los fragmentos decide
dos cosas que tiran en sentidos opuestos: cuánto tarda el primer audio y cuántas veces se paga el
coste fijo de una inferencia. El plan de cada petición se calcula al recibirla:

1. **Primer fragmento.** Termina en la primera frontera de frase a partir de `quick_start_chars`
   (20), con un máximo de `first_chunk_chars` (80, la cifra de Parrot). Una primera frase corta
   suena sin esperar a las siguientes.
2. **Fragmentos siguientes.** El fragmento *n* tiene que estar sintetizado antes de que acabe de
   sonar lo anterior. Con un motor que tarda `rtf` segundos por segundo de audio y un coste fijo
   por llamada equivalente a `q` caracteres, eso se cumple mientras
   `coste(n) ≤ coste(1) + (1/rtf − 1) · coste(1..n−1) − (n−1) · q`. Ese es el presupuesto, acotado
   por arriba por el máximo del modelo (240 para Kokoro) y por abajo por la mitad del primero.
   `rtf` y `q` se **miden** por modelo en cada síntesis; antes de la primera se supone `rtf = 0,5`.
   En una GPU rápida el presupuesto salta al máximo tras el primer fragmento; en una CPU lenta
   crece despacio.
3. **Coste de habla, no caracteres.** Una cifra cuenta 6, un símbolo que se lee como palabra 8 y
   un emoji 10, porque Kokoro rechaza un fragmento cuya cadena de fonemas pase de 510 símbolos y
   «1999» ocupa mucho más que cuatro letras. Si aun así el motor rechaza un fragmento, el servicio
   lo parte en dos y reintenta, hasta cinco niveles.
4. **Cortes.** En frontera de frase si cabe; si no, en la última marca de cláusula dentro del
   presupuesto; si no, entre palabras.
5. **Uniones.** Kokoro añade unos 300 ms de silencio antes y 500-650 ms después de cada fragmento.
   El servicio los recorta y deja la pausa que corresponde al corte: 320 ms tras una frase, 130 ms
   tras una cláusula, 25 ms entre palabras, 150 ms al final. Sin recortar, cada unión era una pausa
   de unos 850 ms. `trim_segment_silence` lo desactiva.

Las peticiones cuyo audio nadie escucha mientras se produce (REST sin `stream`,
`utts speak --no-play`, prioridad `batch`) se saltan los puntos 1 y 2 y usan desde el principio los
fragmentos más largos que admite el modelo: menos inferencias y menos uniones.

No hay sondeo activo: el hilo de inferencia duerme en una variable de condición cuando no hay
trabajo, y los consumidores bloquean en la cola de su trabajo.

### Residencia de modelos y memoria

El servicio mantiene los modelos cargados:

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
`$XDG_RUNTIME_DIR/universal-tts/service.sock` en Linux y en `$TMPDIR/universal-tts-<uid>/service.sock`
en macOS (pasará al contenedor del grupo de aplicaciones cuando exista la extensión, fase 6). La
variable `UTTS_ENDPOINT` lo sustituye, que es como las pruebas levantan instancias aisladas.

El acceso se limita al usuario propietario:

- **Windows.** La tubería se crea con un descriptor de seguridad cuyo dueño y única entrada de
  acceso es el SID del usuario, con `PIPE_REJECT_REMOTE_CLIENTS` y `FILE_FLAG_FIRST_PIPE_INSTANCE`
  (un segundo proceso no puede servir el mismo nombre). El cliente abre con
  `SECURITY_IDENTIFICATION` (el servidor no puede suplantarlo) y comprueba que el dueño de la
  tubería es su propio usuario antes de hablar.
- **Linux y macOS.** El socket vive en un directorio `0700` del usuario, se crea con permisos
  `0600` y ambos extremos comprueban el uid del otro (`SO_PEERCRED` / `getpeereid`).

Cerrar una conexión se ve de inmediato en el otro extremo: así el servicio detecta que un cliente
se ha ido y deja de sintetizar para él. Los límites (64 conexiones, 8 síntesis simultáneas por
conexión, 16 MiB por mensaje de control, 5 s para completar el saludo) evitan que un cliente
defectuoso agote el servicio.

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

Servidor [cpp-httplib](https://github.com/yhirose/cpp-httplib) enlazado solo a `127.0.0.1`
(puerto 7701 por defecto). `POST /v1/audio/speech` y `GET /v1/models` son compatibles con OpenAI;
`/health`, `/v1/audio/voices` y `/v1/models/load|unload` siguen al servidor de audio.cpp; el resto
son extensiones bajo `/api/`. Todo está descrito en [docs/api/openapi.yaml](docs/api/openapi.yaml)
y resumido en [docs/api/README.md](docs/api/README.md).

Las rutas REST y los métodos IPC son dos transportes sobre una misma clase (`api/common`,
`utts::api::Api`), de modo que no pueden divergir.

Controles de seguridad, aplicados en este orden antes de leer el cuerpo de la petición
([api/rest/src/security.cpp](api/rest/src/security.cpp), con pruebas exhaustivas en
[tests/api/test_security.cpp](tests/api/test_security.cpp)):

1. **Enlace solo a loopback.** El servicio se niega a escuchar en otra interfaz salvo que la
   configuración diga `rest_allow_remote: true`, y en ese caso exige el token en todas las llamadas.
   El puerto se abre en exclusiva (`SO_EXCLUSIVEADDRUSE` en Windows): otro proceso no puede
   enlazarse al mismo puerto para quedarse con las conexiones.
2. **Cabecera `Host`.** Debe nombrar la interfaz de loopback y el puerto del servicio. Bloquea el
   DNS rebinding: la página atacante resuelve su dominio a `127.0.0.1`, pero el navegador sigue
   enviando su nombre.
3. **Cabecera `Origin`.** Una petición con `Origin` solo pasa si ese origen está en
   `rest_allowed_origins`. Sin CORS por defecto: ninguna página web puede usar el servicio.
4. **`Sec-Fetch-Site`.** Cubre lo que `Origin` no: los `GET` entre sitios de `<img>`, `<audio>` o
   enlaces.
5. **`Content-Type: application/json`** obligatorio cuando hay cuerpo: un formulario o un
   `fetch` sin preflight no pueden enviarlo.
6. **Token.** Las llamadas que cambian estado (cargar, liberar, cancelar, refrescar, apagar)
   exigen `Authorization: Bearer <token>`. El token (256 bits aleatorios) se guarda en un fichero
   legible solo por el usuario. Leer el estado y sintetizar no lo exigen por defecto, para que las
   bibliotecas cliente de OpenAI funcionen sin configuración; `rest_require_token` lo extiende a
   todo.

Además: límite de tamaño de cuerpo (8 MiB) y de longitud de texto, y cancelación de la síntesis
cuando el cliente HTTP cierra la conexión.

### `sdk/` — SDK nativo

[sdk/c/include/utts.h](sdk/c/include/utts.h) es una ABI C estable con manejadores opacos: conectar,
enumerar modelos y voces, sintetizar con callbacks, cancelar, consultar errores y liberar. Ningún
tipo de C++, excepción ni memoria ajena cruza la frontera, y las estructuras llevan `struct_size`
para que un programa compilado con una cabecera más antigua o más nueva siga funcionando.
[sdk/cpp/include/utts.hpp](sdk/cpp/include/utts.hpp) es un envoltorio C++17 solo de cabeceras con
RAII y excepciones.

La biblioteca (`utts_client`, dinámica o estática) solo contiene el cliente IPC: no enlaza el motor
ni carga modelos. Arranca el servicio si no está en marcha, buscándolo junto a la propia
biblioteca; no consulta variables de entorno ni el registro para decidir qué ejecutar, porque se
carga dentro de programas ajenos (clientes SAPI, lectores de pantalla).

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
apps/        service/ (utts-service), cli/ (utts), common/ (argumentos, señales), desktop/ (fase 2)
core/        utts_common (errores, registro), utts_core (inference, text, audio, models, service, platform) y utts_engine_audiocpp
api/         common/ (API de gestión compartida), ipc/ (protocolo, transporte, cliente, servidor), rest/
sdk/         c/ (utts.h, biblioteca utts_client), cpp/ (utts.hpp), examples/
platform/    audio-out/ (reproducción con miniaudio, para la CLI y la aplicación de escritorio)
adapters/    windows-sapi/, linux-speechd/, macos-avspeech/ (fases 3, 5 y 6)
tests/       unit/, api/, integration/, benchmarks/
catalog/     catálogo de modelos y voces
scripts/     compilación del motor y utilidades
docs/        investigación, API, propuestas
third_party/ dependencias de una sola cabecera, con sus licencias
```

Cambios respecto a la estructura propuesta inicialmente:

- `core/voices` se funde en `core/models`: en audio.cpp una voz es un atributo de un paquete de
  modelo, no una entidad independiente.
- El código de plataforma del núcleo (memoria, GPU, rutas, bloqueo de instancia) vive en
  `core/src/platform/`, porque solo el núcleo lo usa. `platform/` queda para lo que comparten los
  clientes: hoy, la salida de audio.
- `core/scheduler` y `core/memory` son una sola pieza, `core/service`: decidir qué se sintetiza y
  qué modelo está residente es la misma decisión, tomada bajo el mismo cerrojo.
- Los errores y el registro forman una biblioteca aparte (`utts_common`) para que la CLI, el SDK y
  los adaptadores no arrastren el motor.
- `api/common` contiene la API de gestión que comparten IPC y REST.
- Las pruebas de los transportes y del SDK están en `tests/api/`. `tests/compatibility/` y
  `packaging/` se crearán con las fases que los llenan (3 y 7).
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
