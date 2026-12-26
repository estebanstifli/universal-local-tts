# Progreso

Estado real del proyecto a 26 de diciembre de 2026. Cada tarea lleva la prueba que la respalda;
«hecho» significa que se ejecutó y se comprobó el resultado, no que el código compile. Las tareas
y sus criterios están en [PLAN.md](PLAN.md).

## Resumen

| Fase | Estado |
|---|---|
| 0 Investigación | **Hecha** |
| 1 MVP del motor: servicio, CLI, REST, SDK | **Hecha**, con dos salvedades (ver abajo) |
| 2 Lector universal en Windows (Qt) | Sin empezar |
| 3 SAPI 5 | Sin empezar |
| 4 Gestión avanzada | Empezada: parte del trabajo se adelantó en la fase 1 |
| 5 Linux | Empezada: núcleo y servicio validados en WSL2 y en CI; nada de escritorio |
| 6 macOS | Empezada: núcleo y servicio compilan y pasan las pruebas en CI (arm64); nada de la extensión |
| 7 Distribución | Empezada: CI en las tres plataformas y documentación de la API; ni instalador ni paquetes |

**Pruebas automáticas, última ejecución:**

| Suite | Qué cubre | Windows 10 | Ubuntu 24.04 (WSL2) |
|---|---|---|---|
| `unit` | Texto, audio, catálogo, configuración y el planificador con un motor de prueba | 74 casos, 1245 comprobaciones | igual |
| `api` | Servidores IPC y REST reales, reglas de acceso, SDK | 81 casos, 1019 comprobaciones | igual |
| `integration` | audio.cpp y Kokoro reales: 8 idiomas, velocidad, streaming, cancelación, descarga de memoria | 11 casos, 409 comprobaciones | igual |

Las tres suites pasan además en GitHub Actions, en `windows-2022`, `ubuntu-24.04` y `macos-15`
(arm64), con el motor compilado allí y el modelo descargado por `scripts/fetch_model.py`. Después
se ejecuta una prueba de extremo a extremo con el servicio real: `scripts/smoke.ps1` y
`scripts/smoke.sh` ([flujo](.github/workflows/ci.yml), commit `b30626e`).

## Fase 0 — Investigación

| Tarea | Estado | Dónde |
|---|---|---|
| audio.cpp en su versión actual | Hecho | [docs/research/audio-cpp.md](docs/research/audio-cpp.md) |
| Parrot | Hecho | [docs/research/parrot.md](docs/research/parrot.md) |
| VoiceGarden-SAPI y otros proveedores SAPI | Hecho | [docs/research/windows-sapi.md](docs/research/windows-sapi.md) |
| Speech Dispatcher y sus módulos neuronales | Hecho | [docs/research/speech-dispatcher.md](docs/research/speech-dispatcher.md) |
| API de Apple y proveedores existentes | Hecho, solo documental: no hay Mac | [docs/research/macos-avspeech.md](docs/research/macos-avspeech.md) |
| Licencia del proyecto | Propuesta: Apache-2.0. **Pendiente de confirmar**; no hay fichero `LICENSE` | [LICENSES.md](LICENSES.md) |
| Documentos de planificación | Hecho | Los siete documentos de la raíz |

## Fase 1 — MVP del motor

| Tarea | Estado | Prueba |
|---|---|---|
| audio.cpp como biblioteca C | Hecho | `scripts/build-audiocpp.ps1` y `.sh` producen la biblioteca con Kokoro y eSpeak-ng en Windows y en Linux |
| Núcleo: texto, audio | Hecho | Suite `unit` |
| Núcleo: planificador y gestor de modelos | Hecho | Suite `unit`: prioridad, turnos, cancelación, cola acotada, LRU, inactividad, guarda de memoria |
| `utts-service` con instancia única | Hecho | Un segundo arranque sale con código 3 en Windows, en Linux y en macOS (prueba de extremo a extremo) |
| IPC local | Hecho | Suite `api`: streaming, cancelación, límites, acceso solo para el propio usuario |
| API REST | Hecho | Suite `api` y cinco clientes reales, entre ellos la biblioteca `openai` de Python |
| SDK C y C++ | Hecho | El ejemplo en C compila como C y sintetiza; la DLL exporta solo las 23 funciones `utts_*` |
| CLI `utts` | Hecho con una salvedad | Habla, guarda WAV y gestiona el servicio. **Salvedad 1:** la reproducción por altavoz se ejecutó contra el dispositivo real pero nadie la ha escuchado |
| Audio real | Hecho | Suite `integration`: audio no silencioso y de duración plausible en los ocho idiomas |
| Modelo compartido | Hecho | Dos clientes simultáneos, una sola carga en las métricas |
| Benchmarks iniciales | Hecho | [BENCHMARKS.md](BENCHMARKS.md): carga, primer audio, RTF, parones, memoria y cancelación con 1 a 12 hilos |
| Documentación de la API | Hecho (adelantado de la fase 7) | [docs/api/](docs/api/README.md): OpenAPI y ejemplos en cinco lenguajes, todos ejecutados |

**Salvedad 2:** la calidad de la voz no la ha juzgado nadie de oído. Las pruebas miden que hay
audio, cuánto dura, su nivel y dónde están los silencios; no si suena bien ni si pronuncia bien.

Trabajo de la fase 1 que no estaba en el plan y salió de medir:

- **Kokoro rechaza los fragmentos densos en cifras o símbolos** (límite de 510 símbolos de
  fonemas). Resuelto con un presupuesto por «coste de habla» y un reintento que parte el fragmento.
- **Las arenas de grafo por defecto comprometen 4 GiB** para un modelo de 190 MB. Con cuatro
  opciones de sesión en el catálogo bajan a 1,8 GiB sin cambio de velocidad.
- **Cada unión entre fragmentos era una pausa de unos 850 ms** por el silencio de relleno del
  modelo. El servicio lo recorta: 335 ms entre frases, y el primer audio audible llega 275 ms
  antes.
- **El primer audio tardaba 2,5 s** en un texto corto de tres frases; ahora 1,25 s, porque el
  primer fragmento es la primera frase y los siguientes se dimensionan según la velocidad medida.
- **Con 2 hilos la lectura en streaming se entrecorta** aunque el motor llegue justo al tiempo
  real: 13,9 s de parones en un párrafo de 641 caracteres. Medido y **sin corregir**; ver
  [BENCHMARKS.md](BENCHMARKS.md). A partir de 4 hilos no hay parones.
- La tubería con nombre de Windows no notificaba el cierre al otro extremo, y el servidor REST
  compartía su puerto con quien lo pidiera. Ambos corregidos y con prueba.

## Criterios de aceptación del MVP de Windows

| Criterio | Estado |
|---|---|
| Aplicación C++ compilada y funcional | ✅ |
| Audio real mediante audio.cpp | ✅ |
| Reproducción en streaming | 🟡 el audio llega y se entrega al dispositivo por fragmentos; falta la escucha |
| Lectura de texto seleccionado en otra aplicación | ❌ fase 2 |
| API REST compatible con OpenAI | ✅ con las diferencias documentadas (sin MP3) |
| Una voz registrada en SAPI 5 | ❌ fase 3 |
| Audio desde PowerShell con esa voz | ❌ fase 3 (PowerShell por REST sí funciona) |
| Una instancia del modelo compartida | ✅ |
| Cancelación | ✅ inmediata para el cliente; el motor termina el fragmento en curso |
| Descarga y liberación de modelos | ✅ de 1,8 GiB comprometidos a menos de 100 MiB |
| Funcionamiento sin conexión | 🟡 el código del servicio no hace peticiones de red y solo escucha en bucle local; no se ha hecho una prueba con la red desconectada |
| Tests automatizados | ✅ |
| Documentación reproducible | 🟡 los pasos del README se ejecutaron por separado; nadie los ha seguido de principio a fin en una máquina limpia |

**El MVP de Windows no está completo:** faltan el lector de texto seleccionado y la voz SAPI 5.

## Fase 4 — Gestión avanzada (adelantado)

| Tarea | Estado |
|---|---|
| Carga bajo demanda, descarga por inactividad, límite de modelos, guarda de memoria | Hecho en la fase 1 |
| Perfiles `low-power` y `performance` | Hecho; el de GPU sin probar, no hay motor con GPU compilado |
| Cambio de velocidad para modelos sin soporte nativo | Hecho (WSOLA), probado con el motor de prueba; Kokoro usa su velocidad nativa |
| Métricas | Hecho: `utts metrics`, `/api/metrics` |
| Enumeración de GPU | Hecho en Windows (DXGI); en Linux y macOS devuelve una lista vacía |
| Descargas desde el servicio | **No.** Hay un guion de desarrollo, `scripts/fetch_model.py`, que descarga y verifica el modelo del catálogo |
| Más modelos en el catálogo | **No.** Solo Kokoro |
| Pesos en RAM con subida a VRAM | Solo la propuesta: [docs/proposals/](docs/proposals/audio-cpp-upstream.md) |

## Fase 5 — Linux (adelantado)

| Tarea | Estado |
|---|---|
| Núcleo y servicio | Hecho en WSL2: las tres suites y una prueba de extremo a extremo |
| Módulo de Speech Dispatcher | Sin empezar |
| Lector universal | Sin empezar |
| Audio por PipeWire, PulseAudio o ALSA | Sin probar |

## Fase 6 — macOS (adelantado)

| Tarea | Estado |
|---|---|
| Núcleo y servicio | Hecho en CI: compila con AppleClang 17, pasa las tres suites en `macos-15` (arm64) con audio real, y el servicio arranca y sintetiza por CLI y por REST. Sin probar en un Mac de verdad: nadie ha oído audio |
| Extensión `AVSpeechSynthesisProviderAudioUnit` | Sin empezar |
| Firma y notarización | Sin empezar |

## Fase 7 — Distribución (adelantado)

| Tarea | Estado |
|---|---|
| CI | Hecho: compilación, pruebas y prueba de extremo a extremo en las tres plataformas en cada cambio. Sin releases desde etiquetas |
| Documentación de la API | Hecho en la fase 1 |
| Instalador de Windows, paquetes de Linux y macOS | Sin empezar |

## Lo siguiente

1. Escuchar el resultado: es la única comprobación de la fase 1 que una máquina no puede hacer.
2. Fase 3, SAPI 5: es lo que convierte el servicio en voces del sistema y no depende de Qt.
3. Descargas desde el servicio y más modelos ligeros (fase 4).
4. Fase 2, la aplicación Qt, que necesita instalar Qt 6.
5. Compilación con CUDA para medir la RTX 3070.

## Limitaciones conocidas

- Sin MP3 ni otros formatos comprimidos.
- La biblioteca del motor se compila por defecto para la CPU local y no es redistribuible así.
- La cancelación no interrumpe la inferencia en curso: audio.cpp no lo permite. Con fragmentos de
  240 caracteres el motor puede seguir ocupado hasta unos 7 s en esta máquina.
- Sin eventos de palabra: el motor no da tiempos por palabra. Solo fronteras de fragmento.
- Las voces japonesas de Kokoro están excluidas.
- El recorte de silencios está ajustado con Kokoro; con otro modelo habrá que revisarlo.
- En un equipo que vaya cerca del tiempo real la lectura en streaming se entrecorta: el
  planificador mantiene los fragmentos pequeños y cada uno paga el coste fijo de una llamada al
  motor.
