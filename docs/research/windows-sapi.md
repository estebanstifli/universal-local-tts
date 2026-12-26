# SAPI 5 en Windows

Análisis de [VoiceGarden-SAPI](https://github.com/AACTools/VoiceGarden-SAPI) (HEAD `dc04e01`; el
proyecto vive ahora en `openassistive/VoiceGarden-SAPI`, v0.9.4), leído del código clonado en
`references/VoiceGarden-SAPI`, y del ecosistema de proveedores SAPI con motores locales. «Sin
verificar» significa que no se confirmó en una fuente primaria ni con una prueba.

## VoiceGarden-SAPI

**Licencia.** MIT, «Copyright (c) 2024 gexgd0419», heredada de NaturalVoiceSAPIAdapter
(`LICENSE.txt`). Su código SAPI puede reutilizarse en proyectos MIT, Apache o GPL conservando el
aviso. Los 195 MB del repositorio no son motores ni modelos: son bibliotecas estáticas de OpenSSL
precompiladas (`lib/`, 138 MB) y cabeceras de terceros (`include/`).

**Arquitectura.** C++ con ATL y MSBuild, una aplicación de configuración en C# con Avalonia y un
instalador WiX. **La síntesis ocurre dentro del proceso anfitrión**: la DLL del adaptador carga
`rust_tts_wrapper.dll` (`VoiceGardenSAPIAdapter/RustTts/RustTtsLoader.cpp:62`) y crea el modelo en
`SetObjectToken` (`TTSEngine.cpp:116-131`). No hay tubería ni servidor local. Cada aplicación que
use una voz carga su propia copia del modelo.

**Motor** (`VoiceGardenSAPIAdapter/`):

| Aspecto | Qué hace |
|---|---|
| Interfaces | `ISpTTSEngine`, `ISpObjectWithToken`, `ISupportErrorInfo`; enumerador `IEnumSpObjectTokens` |
| Fragmentos | Solo texto plano. Concatena `SPVA_Speak`, `SpellOut` y `Pronounce` con un mapa de posiciones. Descarta `SPVA_Silence` y `SPVA_Bookmark` |
| Velocidad y tono | No se respetan: `GetRate` solo aparece en código muerto |
| Volumen | `GetVolume` una vez por `Speak` |
| Acciones | Solo `SPVES_ABORT`, sondeado cada 50 ms como máximo |
| `GetOutputFormat` | Ignora el formato pedido; devuelve 16 bits mono a la frecuencia del token |
| Audio | Un trabajador sintetiza frases de 80 a 400 caracteres en una cola acotada (`SynthesisPipeline.h:49-67`) |
| Eventos | `SPEI_WORD_BOUNDARY` estimado, `SPEI_VISEME`; sin eventos de frase |

Descarta los eventos de palabra fuera del texto o de longitud cero porque hacían fallar a los
anfitriones de System.Speech (`TTSEngine.cpp:1429-1466`).

**Registro.**

- Clase COM en `HKCR\CLSID\{…}\InprocServer32` con `ThreadingModel=Both`.
- Voces dinámicas con un enumerador de tokens, y voces estáticas escritas por la interfaz elevada
  en `HKLM\SOFTWARE\Microsoft\Speech\Voices\Tokens\<id>`: valor por defecto con el nombre, `CLSID`
  y la subclave `Attributes` (Name, Gender, Age, Language en LCID hexadecimal, Vendor).
- Usa tokens estáticos porque System.Speech no puede activar los tokens en memoria
  (`docs/troubleshooting-grid3-voice-activation.md:44-52`).
- DLL para Win32, x64 y ARM64; el MSI ejecuta `regsvr32` y `SysWOW64\regsvr32`.
- La desinstalación deja los tokens promovidos.

**OneCore.** Duplica los tokens SAPI 5 bajo `Speech_OneCore\Voices\Tokens` «para Chrome y Edge»
(`SherpaModelService.cs:1408-1423`). No hay integración WinRT.

## Otros proveedores SAPI con motores locales

| Proyecto | Licencia | Motor | Arquitectura | 32/64 bits |
|---|---|---|---|---|
| [gexgd0419/NaturalVoiceSAPIAdapter](https://github.com/gexgd0419/NaturalVoiceSAPIAdapter) | MIT | Voces naturales de Narrador, Edge, Azure | C++/ATL en proceso | DLL x86 y x64 |
| [unwarymouse/pipertts-sapi5-edition](https://github.com/unwarymouse/pipertts-sapi5-edition) | GPL-3.0 | Piper | **DLL ligera → tubería con nombre por usuario → proceso anfitrión**; el anfitrión arranca al primer uso y sale tras 10 min | DLL x86 y x64 |
| [unwarymouse/kokoro-sapi5-edition](https://github.com/unwarymouse/kokoro-sapi5-edition) | GPL-3.0 | Kokoro | El mismo diseño; ambas DLL hablan con el mismo anfitrión de 64 bits | DLL x86 y x64 |
| [RvRooijen/kokoro-sapi](https://github.com/RvRooijen/kokoro-sapi) | MIT | Kokoro | Rust, ONNX Runtime en proceso | Solo x64 |
| [willwade/SherpaOnnxAzureSAPI-installer](https://github.com/willwade/SherpaOnnxAzureSAPI-installer) | Apache-2.0 | sherpa-onnx | ATL en proceso | x64 |
| RHVoice (`src/sapi`) | GPL-2.0 | RHVoice | COM escrito a mano, sin ATL | — |
| eSpeak NG (`src/windows/com`) | GPL-3.0 | eSpeak NG | En proceso | — |

Los dos proyectos de unwarymouse usan la misma arquitectura que elegimos, lo que confirma que es
viable. Son GPL-3.0: se estudian, no se copia código.

El motor de ejemplo de Microsoft es `samplettsengine/ttsengobj.cpp` en
`microsoft/Windows-classic-samples`.

## Hechos sobre el resto de Windows

**OneCore y `Windows.Media.SpeechSynthesis`.** No existe una vía documentada para terceros.
Microsoft Learn, en `SpeechSynthesizer.AllVoices`: «Only Microsoft-signed voices installed on the
system can be used». Chromium (`content/browser/speech/tts_win.cc`) lee la categoría
`Speech_OneCore\Voices` a través del `ISpVoice` clásico, así que un token duplicado aparece en
Chrome pero no es una voz WinRT. No haremos esa duplicación: es una modificación del registro no
documentada.

**Narrador.** La documentación de Microsoft («Chapter 7: Customizing Narrator») dice que Narrador
puede usar sintetizadores SAPI 5 y que sus voces aparecen en la lista. No se encontró desde qué
compilación; los informes de usuarios son contradictorios. Hay que probarlo.

**NVDA** (`source/synthDrivers/sapi5.py`):

- Solo se suscribe a inicio de flujo, marcadores y fin de flujo. No usa fronteras de palabra.
- Indexa con `<Bookmark Mark="N"/>`. **Los marcadores son imprescindibles para NVDA.**
- Usa una salida `ISpAudio` propia que acepta la frecuencia del motor y exige PCM de 16 bits.
- Cancela con `Speak(None, Async|PurgeBeforeSpeak)`.
- NVDA 2026.1 es de 64 bits.

**Office.** «Leer en voz alta» de Word: sin declaración oficial sobre qué API usa. La función
«Hablar» usa las voces SAPI 5 según el soporte de Microsoft. Sin verificar hasta probarlo.

**Tokens en HKCU.** El documento técnico de SAPI dice que `EnumTokens` enumera las claves bajo
`HKLM\…\Voices\Tokens`. kokoro-sapi afirma que SAPI nunca enumera tokens por usuario; otro proyecto
sugiere lo contrario. Los procesos elevados ignoran el registro COM por usuario. Conclusión: las
voces se registran en HKLM, lo que exige elevación al instalar.

**System.Speech.** En .NET moderno enumera `Voices` y `Voices_OneCore` y luego reabre cada token
por su ruta del registro. Por eso los tokens deben ser claves reales.

**Vistas del registro.** En esta máquina la lista de tokens de `WOW6432Node` difiere de la de 64
bits: las vistas son independientes y hay que registrar en ambas.

## Qué reutilizamos

| Pieza | Decisión |
|---|---|
| Disposición de los tokens y atributos | Reutilizar tal cual |
| Tabla de frecuencias de `GetOutputFormat` | Reutilizar |
| Regla de descartar eventos fuera de rango | Reutilizar |
| Cola con prebúfer de `SynthesisPipeline.h` | No hace falta: la cola acotada vive en el servicio |
| Carga del modelo en `SetObjectToken` | **Descartar**: es justo lo que evitamos |
| Clase COM con ATL y MSBuild | Reescribir sin ATL y con CMake |
| Cliente de tubería, protocolo y arranque del servicio | Nuevo (SDK propio) |
| Velocidad, SKIP, marcadores, silencios y eventos de frase | Nuevo: VoiceGarden no los implementa |
| Tokens en la vista de 32 bits y limpieza al desinstalar | Nuevo |

## Reglas para un `ISpTTSEngine` correcto

1. Tokens estáticos en HKLM, en las dos vistas del registro, cada una con la DLL de su arquitectura.
2. Los tokens son claves reales del registro. `Attributes\Name` es la clave de selección.
3. En las fronteras de palabra, `lParam` es la posición UTF-16 en el texto original y `wParam` la
   longitud. Nunca emitir eventos fuera de rango ni de longitud cero.
4. Llamar a `AddEvents` antes del `Write` del audio correspondiente. Las posiciones son bytes,
   alineadas a muestra y monótonas.
5. Emitir los marcadores (`SPEI_TTS_BOOKMARK`) con `SPET_LPARAM_IS_STRING`, también en enunciados
   que solo contienen marcadores.
6. Sondear `GetActions` mientras se espera en la tubería. Con `SPVES_ABORT`, cancelar la petición
   en el servicio y volver rápido. Atender `SPVES_SKIP` al menos con `CompleteSkip(0)`.
7. Velocidad = `GetRateAdjust` + ajuste del fragmento; volumen = `GetVolume` × volumen del
   fragmento.
8. `GetOutputFormat` devuelve un único formato PCM fijo y tolera un destino nulo. SAPI convierte.
9. `SetObjectToken` barato: sin cargar modelos ni arrancar el servicio de forma bloqueante. Nada de
   trabajo en `DllMain`, ninguna excepción cruza COM, CRT enlazado estáticamente.
10. Tubería con nombre y DACL por usuario, cliente de 32 bits contra servicio de 64, negociación de
    versión. Riesgo sin verificar: anfitriones elevados o en sandbox podrían no conectar.
