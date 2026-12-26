# Speech Dispatcher y el escritorio Linux

Análisis de [brailcom/speechd](https://github.com/brailcom/speechd) en HEAD `019abfa` (0.12.0),
leído del código clonado en `references/speechd`. Nada de esto se ha ejecutado: son lecturas de
código y documentación. Las funciones de HEAD pueden faltar en las versiones de las distribuciones.

## Cómo se escribe un módulo de salida

Hay tres vías (`doc/speech-dispatcher.texi:3131-3152`):

1. **Protocolo de texto por stdin/stdout.** El servidor ejecuta `sd_<nombre> <fichero de config>`.
2. **`libspeechd_module`**: `module_main.c`, `module_readline.c` y `module_process.c`, bajo BSD-2.
3. **`sd_generic`** con un fichero `<nombre>-generic.conf` que lanza una orden de shell por frase.
   No da marcas y arranca un proceso por enunciado.

### Protocolo

Secuencia de arranque: `INIT`, `AUDIO`, `LOGLEVEL`, `LIST VOICES` (`src/server/module.c:533-635`).
Solo se usa LF. El servidor mira el primer dígito de la respuesta y lee sin tiempo de espera.

| Orden | Respuesta |
|---|---|
| `INIT` | `299-<mensaje>` y `299 OK LOADED SUCCESSFULLY`; si falla, `399-<mensaje>` y `399 ERR CANT INIT MODULE` |
| `AUDIO`, `SET`, `LOGLEVEL` | `207`/`203` para recibir; líneas `clave=valor`; `.`; luego `203 OK …` |
| `SPEAK`, `CHAR`, `KEY`, `SOUND_ICON` | `202 OK RECEIVING MESSAGE`; texto; `.`; luego `200 OK SPEAKING` o `301 ERROR CANT SPEAK` |
| `STOP`, `PAUSE` | Sin respuesta; solo eventos |
| `LIST VOICES [idioma [variante]]` | Líneas `200-nombre\tidioma\tvariante` y `200 OK VOICE LIST SENT` |
| `QUIT` | `210 OK QUIT` y salir; SIGKILL al cabo de 1 s |

- Las líneas que empiezan por `.` llegan con un punto extra que hay que quitar.
- Un módulo sin lista de voces se descarta (`module.c:624-635`).
- Eventos: `701 BEGIN`, `702 END`, `703 STOP`, `704 PAUSE`, `700-<nombre>` + `700 INDEX MARK`,
  `705` audio.

### Audio por el servidor

Disponible desde la versión 0.11. El servidor envía primero un bloque `AUDIO` con solo
`audio_output_method=server`; responder `203` lo acepta (`src/server/output.c:768-799`).

Trama (`src/modules/module_process.c:76-128`):

```
705-bits=16
705-num_channels=1
705-sample_rate=24000
705-num_samples=N
705-big_endian=0
705-AUDIO<NUL><PCM escapado>\n
705 AUDIO
```

- Los bytes `0x0A` y `0x7D` se escapan como `0x7D, byte^0x20`.
- Conviene enviar mono: la cola copia `bits/8 × num_samples` bytes sin contar canales
  (`src/common/speak_queue.c:246`).
- Un único formato por enunciado.
- El servidor reproduce a volumen fijo, así que el volumen lo aplica el módulo.
- Las escrituras bloquean cuando la cola del servidor está llena, lo que da contrapresión natural.

### Ajustes, SSML y eventos

- `SET` precede a cada mensaje: `rate`, `pitch`, `volume` en −100..100; `voice` (male1…),
  `language`, `synthesis_voice`.
- El servidor expande los símbolos y fuerza `punctuation_mode=none`.
- El contenido de `SPEAK` es siempre SSML. El servidor envuelve el texto en `<speak>`, escapa
  `< > &` e inserta `<mark name="__spd_N"/>` tras cada final de frase
  (`src/server/index_marking.c:49-120`).
- Reglas de eventos: nada antes de `200 OK SPEAKING`; luego `701`, audio y marcas en orden, y un
  único evento final `702`, `703` o `704`.
- Con audio por el servidor, este cronometra las marcas por su posición en la cola: el módulo solo
  las intercala entre tramas `705`.

### Detener y pausar

- `STOP` y `PAUSE` llegan a mitad de enunciado: hay que seguir leyendo stdin mientras se sintetiza.
- Tras `STOP` hay que emitir exactamente un evento final. Los esqueletos de ejemplo emiten `703` y
  luego `702`; el servidor descarta el sobrante. No conviene copiarlo.
- El esqueleto asíncrono llama a `module_readline` desde dos hilos sobre búferes estáticos sin
  cerrojo. Tampoco conviene copiarlo.

### Instalación

- Binario `sd_<nombre>` en `~/.local/libexec/speech-dispatcher-modules/` o en
  `${libexecdir}/speech-dispatcher-modules/`.
- Configuración `<nombre>.conf` en `~/.config/speech-dispatcher/modules/` o
  `/etc/speech-dispatcher/modules/`.
- La autodetección solo funciona si no hay ninguna línea `AddModule`. Añadir una la desactiva para
  los demás módulos.
- Pruebas: `spd-say -O`, `spd-say -o utts -L`, `spd-say -w -o utts -l es "hola"`.

### Licencia

- `libspeechd_module` y los esqueletos: BSD-2, permiten expresamente módulos propietarios.
- `module_utils*.c`: LGPL-2.1+, requiere GLib y dotconf.
- El servidor: GPL-2+. La frontera de la tubería evita la propagación (`README.md:189-191`).
- Una implementación propia del protocolo no tiene ninguna restricción ni necesita GLib.

### Orca

Usa modo SSML con una marca por palabra, se suscribe a BEGIN, END, CANCEL e INDEX_MARK y avanza la
lectura continua con END. El módulo necesita un STOP rápido, poca latencia hasta el primer audio,
un END correcto, soporte de `CHAR` y tolerar nombres de marca arbitrarios.

## Módulos neuronales existentes

| Proyecto | Motor | Arquitectura | Licencia |
|---|---|---|---|
| `src/modules/piper.cpp` (en el árbol) | libpiper | Nativo, síncrono, audio por servidor, sin marcas | LGPL-2.1+ |
| `src/modules/kitten_*.c` (en el árbol) | KittenTTS sobre ONNX Runtime | Nativo con hilos y marcas | MIT |
| [gtubolcev/linux-tts](https://github.com/gtubolcev/linux-tts) `sd_audiocpp` | **audio.cpp** (Piper, Kokoro, Pocket, Supertonic) | En proceso, en C | GPL-3.0-or-later |
| [AACTools/VoiceGarden-SPD](https://github.com/AACTools/VoiceGarden-SPD) | sherpa-onnx | Rust, audio por servidor y marcas | MIT |
| [churst90/sd-piper](https://github.com/churst90/sd-piper) | Piper | Un fichero Python, protocolo en crudo | GPL-3 |

`sd_audiocpp` es el antecedente más directo. Carga el modelo dentro del módulo, justo lo que
nuestro diseño evita para no duplicar modelos entre clientes.

## Restricciones del escritorio

| Función | ¿Universal? | Alternativa |
|---|---|---|
| Atajo global | No: wlroots y niri no implementan el portal | Atajo del compositor que ejecute la CLI |
| Leer la selección en segundo plano | No en GNOME | Selección primaria de X11 o XWayland, AT-SPI, portapapeles |
| Copia sintética | No | Pedir al usuario que copie; portal RemoteDesktop con libei en GNOME y KDE |
| Ventana flotante sin foco | No en GNOME ni Weston | Ventana normal o notificación |
| Icono de bandeja | No en GNOME sin extensión | Ventana o CLI |
| Arranque automático | Sí, autostart de XDG | Unidad de usuario de systemd |
| Reproducción de audio | Sí, PulseAudio y ALSA a través de PipeWire | — |

Detalles:

- **Portal `GlobalShortcuts`**: GNOME 48+, Plasma 5.27+, Hyprland. No en `xdg-desktop-portal-wlr`
  ([incidencia 240](https://github.com/emersion/xdg-desktop-portal-wlr/issues/240)).
- **Selección primaria en Wayland**: `zwp_primary_selection_v1` solo entrega al cliente con el foco
  del teclado. Leer en segundo plano exige `ext-data-control-v1` o `wlr-data-control`, que Mutter
  no implementa.
- **Ventanas**: `layer-shell` existe en KWin, Sway, Hyprland y otros; no en Mutter.
- **Audio**: miniaudio no tiene backend nativo de PipeWire y funciona a través de `pipewire-pulse`.

## Diseño mínimo correcto para nuestro módulo

- Implementación propia del protocolo de texto en C++, sin GLib ni dotconf. Binario `sd_utts`.
- Dos hilos: un lector de stdin, que es el único que lee, y un trabajador dueño del socket con el
  servicio. Un cerrojo de stdout con escrituras de trama completa.
- `INIT`: conectar con el servicio sin cargar modelos; responder `399` si no está disponible.
- `AUDIO`: aceptar solo `audio_output_method=server` (speechd ≥ 0.11).
- `SPEAK`: partir en las marcas `<mark>`, quitar el resto de etiquetas, decodificar entidades,
  sintetizar por frase, enviar `701` con el primer PCM, tramas `705` mono de unos 10 kB, cada `700`
  tras el audio que lo precede, y `702` al final.
- `STOP`: cancelar en el servicio y emitir exactamente un `703`. `PAUSE` igual con `704`.
- Pruebas desde Windows: transcripciones de stdin/stdout contra un servicio de prueba. La prueba
  real con `spd-say` necesita una máquina Linux.
