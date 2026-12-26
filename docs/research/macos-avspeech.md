# Voces de sistema en macOS

Investigación en la web, sin Mac disponible. Cada afirmación lleva su origen: **[A]** documentación
de Apple consultada, **[D]** informado por desarrolladores (repositorios, CI, incidencias),
**[S]** sin verificar. Nada de esto se ha probado en hardware.

## Estructura que exige Apple

- **[A]** `AVSpeechSynthesisProviderAudioUnit : AUAudioUnit` existe desde macOS 13.0 e iOS 16.0. Sus
  voces llegan a `AVSpeechSynthesizer`, VoiceOver y Contenido Leído. La página dice: «Network
  access isn't allowed in speech synthesizers.»
  ([referencia](https://developer.apple.com/documentation/avfaudio/avspeechsynthesisprovideraudiounit))
- **[A]** La forma es una aplicación anfitriona más una extensión Audio Unit
  ([guía](https://developer.apple.com/documentation/avfaudio/creating-a-custom-speech-synthesizer)).
- **[A, vía una copia del ejemplo de Apple]** Info.plist de la extensión:
  `NSExtensionPointIdentifier = com.apple.AudioUnit` y un `AudioComponents` de tipo `ausp` con
  subtipo y fabricante de cuatro caracteres, `sandboxSafe` verdadero y la etiqueta
  `Speech Synthesizer`.
- **[A]** La extensión lleva `app-sandbox` y `application-groups`; la aplicación anfitriona del
  ejemplo solo `application-groups`, es decir, no está en sandbox.
- **[A]** Se sobrescriben `speechVoices`, `synthesizeSpeechRequest:`, `cancelSpeechRequest` e
  `internalRenderBlock`. El sistema es dueño de la reproducción.
- **[A]** La petición trae `ssmlRepresentation` y `voice`. La velocidad y el tono viajan en el SSML.
- Apple no documenta el formato de audio. Su ejemplo usa 22 050 Hz mono Float32. **[D]** Los
  proveedores de Kokoro usan 24 000 Hz.
- **[A]** Marcadores con `speechSynthesisOutputMetadataBlock` y `AVSpeechSynthesisMarker`.
- **[A]** Las voces se publican escribiendo la lista en los `UserDefaults` del grupo de aplicaciones
  y llamando a `AVSpeechSynthesisProviderVoice.updateSpeechVoices()`. El refresco tarda «hasta 30
  segundos».

## Sandbox e IPC con el servicio central

La pregunta decisiva es si una extensión en sandbox puede hablar con un servicio por usuario fuera
del sandbox.

- **[A]** La página del entitlement de grupos de aplicaciones dice: «In macOS, use app groups to
  enable IPC communication between two sandboxed apps, or between a sandboxed app and a
  nonsandboxed app»
  ([referencia](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.security.application-groups)).
  Reglas: el nombre del servicio Mach/XPC es `<id del grupo>.<nombre>`; los sockets Unix deben estar
  en el contenedor del grupo, con rutas de menos de 104 bytes.
- **[A]** macOS 15 añadió protección del contenedor de grupo: acceder sin aviso al usuario exige el
  entitlement y un identificador de grupo que empiece por el Team ID.

| Opción | Estado |
|---|---|
| Socket Unix en el contenedor del grupo | **[D]** guidepup/voiceover lo usa desde una extensión `ausp`, pero su servidor es la aplicación en sandbox y no devuelve audio. Con un servicio fuera del sandbox hace falta firma con Team ID real |
| Servicio XPC Mach con prefijo del grupo | **[A]** Regla documentada. **[S]** No se encontró ninguna extensión `ausp` que lo use |
| TCP en localhost | Contradice el «sin red» de Apple. No recomendado |
| Cargar el modelo dentro de la extensión | **[D]** Es lo que hacen todos los proveedores reales; uno con Kokoro informa de 1 GB de memoria residente |

**Ningún proyecto encontrado transmite audio desde un servicio externo a la extensión.** Esa parte
de nuestro diseño es nueva y solo puede validarse en un Mac.

## Firma y distribución

- **[D]** `pkd` rechaza las extensiones sin `app-sandbox`.
- **[D]** Las compilaciones firmadas ad hoc cargan en local: guidepup las registra en CI con
  `lsregister` y `pluginkit -e use`.
- **[A/D]** Distribuir a otros Mac exige Developer ID, runtime reforzado y notarización, es decir,
  el programa de desarrolladores de pago.
- **[S]** Una compilación ad hoc no tiene Team ID, así que el comportamiento del grupo con un
  servicio fuera del sandbox en macOS 15+ es desconocido.

## Dónde aparecen las voces y problemas conocidos

- **[A]** VoiceOver, Contenido Leído y aplicaciones con `AVSpeechSynthesizer`.
- **[D]** `say -v '?'` lista la voz en los ejecutores de CI de macOS 15 y 26.
- **[S]** `NSSpeechSynthesizer`, obsoleta desde macOS 14.
- **[D]** Problemas informados: voces que no aparecen hasta reiniciar la aplicación o matar
  `speechsynthesisd`; VoiceOver que vuelve a la voz por defecto con textos largos; primer audio
  entre 0,5 y 4 s sin streaming; la velocidad llega solo como `<prosody rate>` en el SSML.

## Proyectos de referencia

| Proyecto | Licencia | Notas |
|---|---|---|
| [espeak-ng/espeak-ng-ios-app](https://github.com/espeak-ng/espeak-ng-ios-app) | Extensión GPLv3, aplicación MIT | Swift, biblioteca en proceso; el más antiguo |
| [piper-tts-apps/piper-app-apple](https://github.com/piper-tts-apps/piper-app-apple) | GPL-3.0 | Swift, ONNX Runtime en proceso, streaming; el más completo |
| [guidepup/voiceover](https://github.com/guidepup/voiceover) | MIT | Único ejemplo de IPC desde la extensión, con scripts de CI |
| [vicnaum/kokoro-tts-macos](https://github.com/vicnaum/kokoro-tts-macos) | MIT | Swift con MLX, marcadores de palabra |
| [bocoup/apple-custom-speech-synthesizer](https://github.com/bocoup/apple-custom-speech-synthesizer) | Licencia de ejemplo de Apple | Copia del ejemplo de Apple |

Los plug-ins antiguos de Speech Synthesis Manager están obsoletos y no hay indicios de que carguen
en Apple Silicon. No se construye sobre ellos.

## C++, CMake y CI

- **[A]** La clase tiene interfaz Objective-C, así que una subclase en Objective-C++ es válida.
  **[S]** Todos los ejemplos encontrados son Swift.
- **[A]** El generador Xcode de CMake tiene `XCODE_EMBED_APP_EXTENSIONS` desde la versión 3.21.
  **[D]** JUCE compila extensiones AUv3 así. No se encontró un ejemplo `ausp` con CMake.
- **[D]** La CI puede hacer más que compilar: registrar la extensión, ejecutar
  `auval -v ausp <sub> <fab>` y comprobar `say`. Es inestable.

## Vehículo del servicio

- **[A]** `SMAppService.agent(plistName:)` (macOS 13+) sustituye a instalar plists en
  `~/Library/LaunchAgents` y requiere aprobación del usuario.
- Un LaunchAgent por usuario con `MachServices` es el vehículo adecuado para el servicio XPC.
- **[S]** Acceso a Metal desde el agente y disponibilidad en la ventana de inicio de sesión.

## Arquitectura recomendada

- Aplicación anfitriona fuera del sandbox, firmada con Developer ID y notarizada, que contiene la
  extensión `ausp` en sandbox (un adaptador fino en Objective-C++), el binario del servicio y el
  plist del LaunchAgent.
- Grupo de aplicaciones `<TeamID>.<nombre corto>`.
- IPC principal: servicio XPC Mach `<grupo>.svc`, lanzado bajo demanda. El transporte queda
  abstraído, con el socket Unix en el contenedor del grupo como alternativa.
- `speechVoices` lee una lista en caché de los `UserDefaults` del grupo y nunca espera al servicio.
- La extensión interpreta el SSML, escribe el PCM en un anillo sin bloqueo, entrega silencio si
  falta audio y reenvía la cancelación.
- **Alternativa si el IPC resulta inviable**: cargar un modelo ligero dentro de la extensión con la
  biblioteca de audio.cpp, aceptando la copia duplicada del modelo. Es lo que hacen todos los
  proyectos existentes.

## Solo se puede resolver en hardware real

- La búsqueda del servicio Mach con prefijo de grupo desde una extensión `ausp`.
- El aviso de contenedor de macOS 15+ para el servicio.
- La vida de la extensión y cuántas instancias crea el sistema.
- La latencia con VoiceOver y su vuelta a la voz por defecto.
- La semántica de las posiciones de los marcadores.
- Metal desde el agente.
- Gatekeeper y la notarización.

## Qué se puede afirmar sin probar

«Compila en los ejecutores de macOS» solo si la CI lo hace. «Compatible con VoiceOver» no se puede
afirmar sin un Mac.
