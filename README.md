# Universal Local TTS

[![CI](https://github.com/estebanstifli/universal-local-tts/actions/workflows/ci.yml/badge.svg)](https://github.com/estebanstifli/universal-local-tts/actions/workflows/ci.yml)

Servicio de voz local, libre y multiplataforma construido sobre
[audio.cpp](https://github.com/0xShug0/audio.cpp): un único proceso por usuario carga los modelos
neuronales una sola vez y los ofrece a todo el equipo por IPC local, por una API REST compatible
con OpenAI y, más adelante, como voces nativas del sistema operativo. Sin telemetría, sin cuentas y
sin conexión una vez instalados los modelos.

> **Estado: fase 1 de 7 terminada.** Hoy existen y están probados el servicio, la línea de
> órdenes, la API REST y el SDK, en Windows y en Linux; en macOS compila y pasa las pruebas en
> CI, sin que nadie lo haya usado en un Mac. **Todavía no existen** la aplicación de
> escritorio, el lector de texto seleccionado, las voces SAPI 5, el módulo de Speech Dispatcher,
> la extensión de macOS ni el instalador. El detalle está en [PROGRESS.md](PROGRESS.md) y lo
> probado en cada plataforma en [COMPATIBILITY.md](COMPATIBILITY.md).

## Qué hace hoy

- **`utts-service`**: una instancia por usuario. Carga el modelo al primer uso, lo comparte entre
  todos los clientes, lo descarga tras un rato sin uso y devuelve la memoria.
- **Síntesis en streaming**: el texto se trocea para que el primer audio llegue pronto (entre
  1,2 y 1,5 s según lo larga que sea la primera frase, en un Ryzen 9 3900XT y solo con CPU) y el
  resto se sintetiza mientras suena lo anterior.
- **Cancelación inmediata** para quien escucha, prioridades (interactiva, normal, por lotes) y
  reparto por turnos entre peticiones simultáneas.
- **`utts`**: línea de órdenes que habla, guarda WAV, lista voces y modelos y gestiona el servicio.
- **API REST** en `127.0.0.1:7701`, compatible con `POST /v1/audio/speech` de OpenAI, con
  controles contra peticiones forjadas desde el navegador. Ver [docs/api/](docs/api/README.md).
- **SDK nativo** en C, con una envoltura de C++ de solo cabecera. Ver [sdk/](sdk/).
- **Modelo por defecto: Kokoro-82M** (Apache-2.0, 190 MB): 49 voces en inglés (EE. UU. y Reino
  Unido), español, francés, italiano, portugués de Brasil, hindi y chino mandarín.

## Probarlo en Windows

Requisitos: Windows 10 u 11 de 64 bits, Visual Studio 2022 Build Tools con el conjunto de C++,
CMake 3.21 o posterior, Git y Python 3 (solo para descargar el modelo).

```powershell
# 1. El motor. audio.cpp se compila aparte como biblioteca C, sin modificarlo.
git clone https://github.com/0xShug0/audio.cpp ..\audio.cpp
.\scripts\build-audiocpp.ps1 -Source ..\audio.cpp

# 2. El modelo por defecto (190 MB, se comprueba su SHA-256).
python scripts\fetch_model.py

# 3. El proyecto y sus pruebas.
.\scripts\build.ps1 -Test

# 4. Hablar. El servicio arranca solo.
cd build\release\bin
.\utts speak "Hola, esto es una prueba." -l es
.\utts speak "Saved to a file instead." --no-play -o prueba.wav
.\utts voices --language es
.\utts status
.\utts stop
```

La compilación del paso 1 usa por defecto las instrucciones de la CPU del equipo
(`-CpuArch native`): es la más rápida aquí y **no sirve para llevarla a otro equipo**; para eso,
`-CpuArch avx2` o `baseline`.

Las pruebas de integración necesitan el modelo; si no lo encuentran se saltan y lo dicen. Para
apuntarlas a otro directorio: `.\scripts\build.ps1 -Test -ModelsDir D:\modelos`.

### Desde otros programas

```powershell
Invoke-WebRequest http://127.0.0.1:7701/v1/audio/speech -Method Post -ContentType 'application/json' `
  -Body '{"model":"kokoro","input":"Hello from a local model.","voice":"af_heart"}' -OutFile hello.wav
```

```python
from openai import OpenAI
client = OpenAI(base_url="http://127.0.0.1:7701/v1", api_key="unused")
with client.audio.speech.with_streaming_response.create(
    model="kokoro", voice="af_heart", input="Hello!", response_format="wav"
) as response:
    response.stream_to_file("hello.wav")
```

Hay ejemplos completos en curl, Python, JavaScript, PowerShell y C++ en
[docs/api/examples/](docs/api/examples/), y del SDK nativo en [sdk/examples/](sdk/examples/).

## Probarlo en Linux

Probado en Ubuntu 24.04 bajo WSL2 con g++ 13.3 y CMake 3.31, sin instalar ningún paquete más.
Requisitos: un compilador con C++20, CMake 3.21 o posterior, make o Ninja, y Python 3 para
descargar el modelo.

```sh
git clone https://github.com/0xShug0/audio.cpp ../audio.cpp
sh scripts/build-audiocpp.sh --source ../audio.cpp
python3 scripts/fetch_model.py
sh scripts/build.sh --test
cd build/release/bin
./utts speak "Hola desde Linux." -l es --no-play -o prueba.wav
```

La reproducción por altavoz en Linux no se ha probado; `--no-play -o` escribe un WAV.

`sh scripts/build.sh --no-service --test` compila y prueba todo lo que no necesita el motor
(núcleo, servidores IPC y REST, SDK, CLI) sin haber compilado audio.cpp.

## macOS

Los mismos guiones de Linux compilan el motor y el proyecto en macOS. En el ejecutor `macos-15`
(arm64) de GitHub Actions pasan las tres suites de pruebas, con síntesis real de Kokoro, y
`scripts/smoke.sh` arranca el servicio y sintetiza por la línea de órdenes y por REST.
**Nadie lo ha usado en un Mac de verdad:** no se ha reproducido audio ni se ha probado nada del
escritorio. El motor se compila sin Metal.

## Integración continua

[.github/workflows/ci.yml](.github/workflows/ci.yml) compila y prueba cada cambio en Windows,
Linux y macOS: por un lado todo lo que no necesita el motor y por otro el servicio completo, que
compila audio.cpp, descarga Kokoro, ejecuta las pruebas de audio real y termina con una prueba
de extremo a extremo del servicio (`scripts/smoke.ps1` y `scripts/smoke.sh`, que también sirven
en local).

## Configuración

Sin configuración funciona con valores prudentes. El fichero es `config.json`:

| Sistema | Configuración y token | Modelos |
|---|---|---|
| Windows | `%LOCALAPPDATA%\UniversalTTS\` | `%LOCALAPPDATA%\UniversalTTS\models\` |
| Linux | `~/.config/universal-tts/` | `~/.local/share/universal-tts/models/` |
| macOS | `~/Library/Application Support/UniversalTTS/` | `…/UniversalTTS/models/` |

`utts-service --print-config` muestra la configuración efectiva. Las claves más útiles:

| Clave | Por defecto | Para qué |
|---|---|---|
| `model_dirs` | el directorio de modelos del usuario | Dónde buscar modelos, en la disposición de audio.cpp |
| `backend` | `cpu` | `cpu`, `cuda`, `vulkan`, `metal` o `best`. Solo se ha probado `cpu` |
| `threads` | `0` | Hilos de inferencia; 0 = núcleos físicos, 8 como máximo |
| `idle_unload_seconds` | `300` | Descargar el modelo tras este tiempo sin uso; 0 = nunca |
| `max_loaded_models` | `1` | Modelos cargados a la vez; el menos usado sale primero |
| `min_free_memory_mb` | `256` | Memoria que debe quedar libre tras cargar un modelo |
| `rest_enabled`, `rest_port` | `true`, `7701` | API REST |
| `rest_allowed_origins` | `[]` | Orígenes web que pueden llamar a la API. Vacío: ninguno |
| `rest_require_token` | `false` | Exigir el token también para sintetizar |
| `rest_allow_remote` | `false` | Permitir escuchar fuera de `127.0.0.1` (siempre con token) |

`utts-service --profile low-power` y `--profile performance` aplican dos ajustes de conjunto.

## Documentación

| Documento | Contenido |
|---|---|
| [PLAN.md](PLAN.md) | Fases, tareas y criterios de aceptación |
| [PROGRESS.md](PROGRESS.md) | Qué está hecho y comprobado, qué no |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Componentes, procesos, IPC, seguridad, decisiones |
| [COMPATIBILITY.md](COMPATIBILITY.md) | Qué se ha probado en cada sistema y aplicación |
| [BENCHMARKS.md](BENCHMARKS.md) | Medidas reales de latencia, velocidad y memoria |
| [LICENSES.md](LICENSES.md) | Licencias del código, de las dependencias y de los modelos |
| [docs/api/](docs/api/README.md) | API REST: OpenAPI, compatibilidad con OpenAI, seguridad, ejemplos |
| [docs/research/](docs/research/) | Análisis de audio.cpp, Parrot, VoiceGarden-SAPI, Speech Dispatcher y macOS |
| [docs/proposals/](docs/proposals/audio-cpp-upstream.md) | Cambios que convendría proponer a audio.cpp |

## Licencia

El código de este proyecto se publicará bajo **Apache-2.0** (propuesta razonada en
[LICENSES.md](LICENSES.md); el fichero `LICENSE` se añadirá al confirmarla). Los binarios que
incluyen eSpeak-ng, necesario para la fonemización de Kokoro, se distribuyen bajo
**GPL-3.0-or-later**. Cada modelo tiene su propia licencia, que el catálogo muestra antes de
descargarlo.
