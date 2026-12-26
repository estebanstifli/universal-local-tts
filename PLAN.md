# Plan

Fases, tareas, dependencias y criterios de aceptación. El avance real se anota en
[PROGRESS.md](PROGRESS.md). Una tarea solo se marca como hecha cuando su criterio de aceptación se
ha comprobado ejecutándolo, no cuando el código compila.

## Dependencias entre fases

```mermaid
flowchart LR
    F0[0 Investigación] --> F1[1 Motor: servicio, CLI, REST]
    F1 --> F2[2 Lector universal Windows]
    F1 --> F3[3 SAPI 5]
    F1 --> F4[4 Gestión avanzada]
    F1 --> F5[5 Linux]
    F1 --> F6[6 macOS]
    F2 & F3 & F4 --> F7[7 Distribución]
    F5 & F6 --> F7
```

Las fases 2 a 6 dependen solo de la 1 y pueden avanzar en paralelo. Windows va primero.

## Fase 0 — Investigación

| Tarea | Criterio de aceptación |
|---|---|
| Analizar audio.cpp en su versión actual | API C, servidor, gestor de modelos y licencias descritos con referencias a ficheros. Nada inventado. |
| Analizar Parrot, VoiceGarden-SAPI, Speech Dispatcher y la API de Apple | Un documento por referencia en `docs/research/` con qué se reutiliza, qué se adapta y qué es nuevo. |
| Buscar otros proveedores SAPI, speechd y AVSpeech con motores neuronales | Lista con URL, licencia y arquitectura. |
| Decidir licencia del proyecto | Propuesta razonada en `LICENSES.md`. |
| Documentos de planificación | `PLAN`, `ARCHITECTURE`, `COMPATIBILITY`, `LICENSES`, `BENCHMARKS`, `PROGRESS`, `README`. |

## Fase 1 — MVP del motor

Depende de: fase 0.

| Tarea | Criterio de aceptación |
|---|---|
| Compilar audio.cpp como biblioteca C | `scripts/build-audiocpp` produce `audiocpp.dll` con Kokoro y eSpeak-ng. |
| `core`: motor, texto, audio | Tests unitarios de segmentación, normalización, PCM y WAV en verde. |
| `core`: planificador y gestor de modelos | Tests de prioridad, cancelación, cola acotada, LRU e inactividad en verde con un motor de prueba. |
| `utts-service` con instancia única | Un segundo arranque detecta al primero y sale. |
| IPC local | Un cliente recibe audio en streaming y puede cancelar. Acceso limitado al usuario. |
| API REST | `POST /v1/audio/speech` devuelve WAV y PCM en streaming; controles de Host, Origin y token probados. |
| SDK C y C++ | Ejemplo en C compila como C y sintetiza. |
| CLI `utts` | `utts speak "..."` reproduce en streaming y `--out` escribe un WAV. |
| Audio real | Test de integración con Kokoro: audio no silencioso, duración plausible, en inglés y español. |
| Modelo compartido | Dos clientes simultáneos usan una sola copia del modelo (una carga en las métricas). |
| Benchmarks iniciales | RTF, tiempo hasta el primer audio, carga y memoria medidos y anotados en `BENCHMARKS.md`. |

## Fase 2 — Lector universal en Windows

Depende de: fase 1 (SDK). Requiere Qt 6.

| Tarea | Criterio de aceptación |
|---|---|
| Aplicación Qt en la bandeja | Arranca minimizada, menú de bandeja, cierra sin detener el servicio. |
| Atajo global configurable | `RegisterHotKey`; conflicto detectado y avisado. |
| Captura del texto seleccionado | UI Automation `TextPattern` y, si falla, Ctrl+C sintético con restauración del portapapeles (todos los formatos). Probado en Bloc de notas, Edge, Word y una terminal. |
| Reproductor flotante | Ventana que no roba el foco (`WS_EX_NOACTIVATE`); pausar, continuar, detener, velocidad, voz. |
| Lectura de portapapeles y de ficheros de texto | Funciona desde el menú de bandeja. |
| Historial configurable | SQLite; retención configurable; se puede desactivar. |
| Exportación WAV y MP3 | WAV siempre. MP3 solo si la licencia del codificador lo permite; si no, documentado. |
| Inicio automático, tema claro y oscuro | `HKCU\...\Run`; sigue el tema del sistema. |
| Accesibilidad de la propia interfaz | Navegable por teclado; nombres accesibles comprobados con NVDA y Narrador. |

## Fase 3 — SAPI 5

Depende de: fase 1 (SDK).

| Tarea | Criterio de aceptación |
|---|---|
| DLL COM con `ISpTTSEngine` e `ISpObjectWithToken` | Compila para x64 y x86. |
| Registro y desregistro de voces | `regsvr32` crea y elimina los tokens; una voz por voz del catálogo instalada. |
| Síntesis en streaming, velocidad, volumen, cancelación | `SPVES_ABORT` detiene la síntesis; `GetRateAdjust` y `GetVolume` respetados. |
| Eventos | Frontera de frase siempre. Frontera de palabra solo si es fiable; si no, documentado. |
| Pruebas | PowerShell `System.Speech`, aplicación de prueba C++, Balabolka. |
| Investigación | OneCore, `Windows.Media.SpeechSynthesis`, Narrador, NVDA y Office documentados sin prometer lo no probado. |

## Fase 4 — Gestión avanzada

Depende de: fase 1.

| Tarea | Criterio de aceptación |
|---|---|
| Catálogo completo | Familias ligeras primero; cada entrada con licencia, idiomas, voces, tamaño, cuantizaciones y backends comprobados. |
| Descargas | Reanudables, verificadas con SHA-256, instalación atómica, borrado. |
| Dispositivos | Enumeración de GPU y memoria; selección de backend y dispositivo. |
| Memoria | Perfiles CPU de bajo consumo y GPU de alto rendimiento; guarda de memoria probada. |
| Velocidad en modelos sin soporte nativo | Estiramiento temporal en el servicio. |
| Métricas | Endpoint y comando con RTF, latencias, cargas y memoria. |
| Propuesta de pesos en RAM con subida a VRAM | Documento técnico y prueba aislada antes de tocar audio.cpp. |

## Fase 5 — Linux

Depende de: fase 1. El núcleo, el servicio y sus pruebas se validan en WSL2 (Ubuntu 24.04) y en
CI. No hay un escritorio Linux local: todo lo que depende de él (Speech Dispatcher, selección,
atajos, audio) queda pendiente hasta ejecutarse en hardware real.

| Tarea | Criterio de aceptación |
|---|---|
| Núcleo y servicio en Linux | Compila y pasa los tests, incluidos los de audio real, en WSL2 y en GitHub Actions. |
| Módulo de Speech Dispatcher | Compila en CI; `spd-say -o utts` probado en una máquina real antes de declararlo compatible. |
| Lector universal | X11: selección primaria y atajo. Wayland: portal de atajos globales donde exista y orden `utts speak-selection` como alternativa documentada. |
| Audio | PipeWire, PulseAudio y ALSA mediante miniaudio. |

## Fase 6 — macOS

Depende de: fase 1. No hay Mac local: mismo criterio que en Linux.

| Tarea | Criterio de aceptación |
|---|---|
| Núcleo y servicio en macOS | Compila y pasa los tests en GitHub Actions (arm64). |
| Extensión `AVSpeechSynthesisProviderAudioUnit` | Compila en CI. IPC con el servicio desde el sandbox diseñado y documentado. |
| Firma y notarización | Requisitos documentados; no se declara compatible sin probar en un Mac. |

## Fase 7 — Distribución

Depende de: fases 2, 3 y 4 para Windows; 5 y 6 para las demás.

| Tarea | Criterio de aceptación |
|---|---|
| Instalador de Windows | Instala servicio, CLI, aplicación y voces SAPI; deja elegir el modelo; desinstalación limpia. Sin modelos pesados dentro. |
| Paquetes de Linux y macOS | AppImage o paquetes nativos; `.dmg` firmado. |
| CI/CD | Compilación y tests en las tres plataformas; releases desde etiquetas. |
| Documentación | OpenAPI, ejemplos en Python, JavaScript, C++, PowerShell y curl. |

## Criterios de aceptación del MVP de Windows

| Criterio | Fase | Cómo se comprueba |
|---|---|---|
| Aplicación C++ compilada y funcional | 1 | `utts-service` y `utts` arrancan. |
| Audio real mediante audio.cpp | 1 | Test de integración con Kokoro. |
| Reproducción en streaming | 1 | `utts speak` empieza a sonar antes de terminar la síntesis. |
| Lectura de texto seleccionado en otra aplicación | 2 | Prueba manual documentada. |
| API REST compatible con OpenAI | 1 | Test de integración y cliente `openai` de Python. |
| Una voz registrada en SAPI 5 | 3 | Aparece en `GetInstalledVoices()`. |
| Audio desde PowerShell con esa voz | 3 | Script en `tests/compatibility/`. |
| Una instancia del modelo compartida | 1 | Métrica de cargas con dos clientes. |
| Cancelación | 1 | Test de integración. |
| Descarga y liberación de modelos | 1, 4 | `utts unload` baja la memoria del proceso. |
| Funcionamiento sin conexión | 1 | Ninguna petición de red durante la síntesis. |
| Tests automatizados | 1 | `ctest`. |
| Documentación reproducible | 1, 7 | README seguido desde cero. |
