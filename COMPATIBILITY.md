# Compatibilidad

Qué se ha probado, dónde y cómo. Una casilla solo dice «probado» si alguien lo ejecutó y miró el
resultado; «compila» significa que compila y nada más. Lo que no aparece aquí no se ha probado.

Leyenda: ✅ probado · 🟡 parcial, con la salvedad indicada · ⬜ sin probar · ❌ no funciona o no existe

## Sistemas operativos

| Sistema | Compila | Tests unitarios y de API | Audio real (Kokoro) | Servicio de extremo a extremo | Reproducción por altavoz |
|---|---|---|---|---|---|
| Windows 10 22H2 x64 (MSVC 14.44) | ✅ | ✅ 74 + 81 | ✅ 11 casos | ✅ CLI, REST, SDK | 🟡 se envió audio al dispositivo WASAPI; nadie lo ha escuchado todavía |
| Windows 11 | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| Windows x86 (32 bits) | ⬜ | ⬜ | — | — | — |
| Windows ARM64 | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| Ubuntu 24.04 x64 **en WSL2** (g++ 13.3) | ✅ | ✅ 74 + 81 | ✅ 11 casos | ✅ CLI, REST, SDK | ⬜ |
| Linux en hardware real, con escritorio | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| Windows Server 2022 x64 **en CI** (MSVC 19.44) | ✅ | ✅ | ✅ 11 casos | ✅ CLI y REST | — |
| Ubuntu 24.04 x64 **en CI** (GCC 13.3) | ✅ | ✅ | ✅ 11 casos | ✅ CLI y REST | — |
| macOS 15 arm64 **en CI** (AppleClang 17) | ✅ | ✅ | ✅ 11 casos | ✅ CLI y REST | ⬜ |
| macOS en un Mac real | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |
| macOS x86_64 | ⬜ | ⬜ | ⬜ | ⬜ | ⬜ |

Notas:

- La máquina de pruebas es una sola: Ryzen 9 3900XT, 32 GB, Windows 10 Home. Linux se probó en
  WSL2 sobre esa misma máquina, que valida el compilador, la biblioteca estándar, los sockets Unix
  y el motor, pero **no** un escritorio Linux, PipeWire ni PulseAudio.
- «En CI» son los ejecutores de GitHub Actions, que en cada cambio compilan el motor, descargan
  Kokoro, pasan las tres suites y ejecutan la prueba de extremo a extremo (`scripts/smoke.ps1` y
  `scripts/smoke.sh`).
- **macOS solo se ha ejecutado en ese ejecutor.** Nadie ha usado el servicio en un Mac de verdad
  ni ha oído audio en uno. La primera ejecución destapó que en macOS no se medía la memoria
  privada del proceso; está corregido y comprobado en las siguientes.
- «Servicio de extremo a extremo» significa: arrancar `utts-service`, sintetizar con `utts` y por
  REST, comprobar el rechazo de un `Origin` ajeno y de una llamada de gestión sin token,
  comprobar que una segunda instancia se niega a arrancar, descargar el modelo y parar el
  servicio. En las dos máquinas locales se hizo además con el ejemplo del SDK.

## Backends de inferencia

| Backend | Estado |
|---|---|
| CPU (x86-64) | ✅ en Windows y en Linux/WSL2, con la biblioteca del motor compilada para la CPU local |
| CPU (x86-64), compilación portable `avx2` | ✅ en CI, en Windows y en Linux: pasan las pruebas de audio real. Velocidad solo de una ejecución, en [BENCHMARKS.md](BENCHMARKS.md) |
| CPU (arm64), compilación `baseline` | ✅ en CI, en macOS, sin Metal ni OpenMP |
| CPU (x86-64), compilación `baseline` | ⬜ |
| CUDA | ⬜ el equipo tiene una RTX 3070 y el toolkit, pero no se ha compilado el motor con CUDA |
| Vulkan | ⬜ |
| Metal | ⬜ |
| HIP/ROCm | ⬜ |

El catálogo lista para Kokoro los backends que audio.cpp declara; **solo CPU está comprobado**.
Si se pide un backend que el motor no tiene, el servicio recurre a CPU y lo registra.

## Modelos

| Modelo | Estado |
|---|---|
| Kokoro-82M q8_0 | ✅ voces de los ocho idiomas sintetizadas y medidas (duración y nivel) en cada ejecución de las pruebas de integración |
| Kokoro, voces japonesas | ❌ excluidas: necesitan MeCab y UniDic, que el paquete no trae |
| Pocket TTS, Supertonic, KittenTTS, Piper | ⬜ el motor se compila con esas familias, pero no están en el catálogo ni se han probado |
| Phonon, Qwen3-TTS, OmniVoice, Drama 3 | ⬜ |

Idiomas comprobados con Kokoro: inglés (EE. UU. y Reino Unido), español, francés, italiano,
portugués de Brasil, hindi y chino mandarín. «Comprobado» quiere decir que produce audio no
silencioso de duración plausible; **la calidad y la pronunciación no las ha evaluado nadie de
oído**.

## Clientes de la API

| Cliente | Estado |
|---|---|
| `curl` (Windows y Linux) | ✅ WAV, PCM en streaming, llamadas con token |
| Biblioteca `openai` de Python 2.41 | ✅ `models.list()`, `audio.speech.create()` con `tts-1`/`alloy`, respuesta en streaming a fichero |
| Python 3.13, biblioteca estándar | ✅ |
| Node.js 22 (`fetch`) | ✅ |
| Windows PowerShell 5.1 | ✅ incluida una petición con eñes y acentos, enviada como UTF-8 |
| PowerShell 7 | ⬜ |
| C++ con cpp-httplib | ✅ |
| SDK propio en C y C++ | ✅ en Windows y en Linux/WSL2; en macOS solo sus pruebas en CI |
| Un navegador web | 🟡 las reglas de `Origin`, `Sec-Fetch-Site` y preflight están probadas con peticiones construidas a mano, no con un navegador real |

Diferencia conocida con OpenAI: `mp3`, `opus`, `aac` y `flac` se responden en WAV (con la cabecera
`X-UTTS-Format-Fallback`), y sin `response_format` la respuesta es WAV, no MP3. Un cliente que
espere MP3 sin mirar el tipo de contenido no funcionará.

## Voces nativas del sistema

Nada de esto existe todavía. Lo que sigue es lo que la investigación permite esperar, no un
resultado.

### Windows

| Destino | Estado | Qué se sabe |
|---|---|---|
| SAPI 5 (`System.Speech`, `SAPI.SpVoice`) | ❌ fase 3 | Vía documentada: DLL COM con `ISpTTSEngine`, voces en `HKLM\…\Speech\Voices\Tokens`, en las vistas de 64 y de 32 bits |
| Balabolka | ❌ fase 3 | Usa SAPI 5; se probará con el adaptador |
| NVDA | ❌ fase 3 | Usa SAPI 5 y depende de los marcadores (`SPEI_TTS_BOOKMARK`), que habrá que implementar |
| Narrador | ❌ | La documentación de Microsoft dice que admite sintetizadores SAPI 5; los informes de usuarios se contradicen. Habrá que probarlo |
| Office («Leer en voz alta», «Hablar») | ❌ | Sin declaración oficial sobre qué API usa cada función |
| OneCore y `Windows.Media.SpeechSynthesis` | ❌ **no se hará** | Microsoft solo admite voces firmadas por Microsoft. Duplicar los tokens bajo `Speech_OneCore` es una modificación del registro no documentada y queda descartada |
| Edge y Chrome (Web Speech) | ❌ | Leen la categoría OneCore; mismo caso |

### Linux

| Destino | Estado | Qué se sabe |
|---|---|---|
| Speech Dispatcher (`spd-say`, Orca) | ❌ fase 5 | Módulo propio como proceso aparte que habla con el servicio; exige speechd 0.11 o posterior para el audio por servidor |
| Lector de selección en X11 | ❌ fase 5 | Selección primaria y atajo global |
| Lector de selección en Wayland | ❌ fase 5 | No hay solución universal: el portal de atajos existe en GNOME 48+, Plasma y Hyprland, no en wlroots; leer la selección en segundo plano no es posible en GNOME. Alternativa prevista: atajo del compositor que ejecute `utts` |
| PipeWire, PulseAudio, ALSA | ⬜ | miniaudio los cubre (PipeWire a través de `pipewire-pulse`); sin probar |

### macOS

| Destino | Estado | Qué se sabe |
|---|---|---|
| `AVSpeechSynthesisProviderAudioUnit` (VoiceOver, Contenido Leído) | ❌ fase 6 | Extensión en sandbox. Apple documenta el IPC entre una extensión en sandbox y un proceso fuera de él mediante grupos de aplicaciones; **no se ha encontrado ningún proyecto que transmita audio así**, y solo puede validarse en un Mac con un Team ID real |
| Distribución | ❌ | Exige Developer ID y notarización |

Las fuentes de cada afirmación están en [docs/research/](docs/research/).

## Aplicaciones de escritorio

La aplicación Qt y el lector de texto seleccionado (fase 2) no existen. No hay ninguna aplicación
de terceros probada con este proyecto.
