# Parrot

Análisis de [rishiskhare/parrot](https://github.com/rishiskhare/parrot) (HEAD `10efa7a`, versión
26.12.4), leído del código fuente clonado en `references/parrot`. Las rutas son relativas a
`src-tauri/src/` salvo que se indique.

## Qué es

Lector de texto seleccionado residente en la bandeja. Tauri 2.12 con backend Rust e interfaz
React. Licencia **MIT** (`LICENSE`: © 2026 Rishi Khare, © 2025 CJ Pais por el proyecto Handy del
que deriva). No tiene fichero NOTICE.

- Un proceso con dos webviews: ajustes y `speaking_overlay` (`overlay.rs:38-39`).
- Kokoro-82M en ONNX uint8 con `ort`, solo CPU (`model_families/kokoro/model.rs:263-268`).
- Phonon-31M con el crate `ptts`, GGUF q8 (`model_families/phonon.rs:94-107`).
- Fonemas con un proceso `espeak-ng` por fragmento (`kokoro/phonemizer.rs:338-401`). El binario de
  eSpeak-ng se empaqueta en CI; el repositorio no menciona su licencia GPL-3.
- Un único hueco de motor compartido, con descarga por inactividad (`managers/tts.rs:240-283`).

## Captura del texto seleccionado

En todos los sistemas simula la tecla de copiar con `enigo`. No usa UI Automation ni la API de
accesibilidad de texto.

Secuencia: atajo → empieza a cargar el modelo → espera 40 ms → copia → solo entonces muestra el
overlay (`actions.rs:8, 191-205`).

**Windows y Linux** (`input.rs:48-74`):

- Suelta sintéticamente Shift, Alt y Meta; si no, la copia se convierte en Ctrl+Shift+C.
- No suelta Ctrl: soltarlo y pulsarlo mientras el usuario lo mantiene rompe la copia.
- Pulsa Ctrl, pulsa `c`, mantiene 50 ms, suelta.

**Portapapeles en Windows y macOS** (`actions.rs:26-84`):

- Guarda el texto anterior.
- Anota `GetClipboardSequenceNumber` o `NSPasteboard.changeCount`.
- Sondea cada 10 ms hasta 300 ms a que el contador cambie y el texto no esté vacío, porque las
  aplicaciones vacían el portapapeles antes de escribir.
- Si cambió, restaura el texto anterior.
- Solo conserva texto: imágenes, ficheros y formatos enriquecidos se pierden.

**Linux X11** (`actions.rs:88-118`): escribe un centinela, envía Ctrl+C, espera 120 ms fijos, lee y
restaura. Si el centinela sigue ahí, no había selección.

**Wayland** (`actions.rs:131-169`): el Ctrl+C sintético solo llega a ventanas XWayland, así que
recurre a la selección primaria con `wayland-data-control`.

## Atajos globales

- `tauri-plugin-global-shortcut` en todos los sistemas. Por defecto `ctrl+space` en Windows y Linux
  y `option+space` en macOS (`settings.rs:255-289`).
- Una segunda pulsación detiene la lectura (`tts.rs:306-312`).
- El atajo de pausa solo se registra mientras se habla (`tts.rs:858, 1348-1351`).
- En Wayland no hay atajo: un manejador de `SIGUSR2` alterna la lectura y el usuario asigna
  `pkill -USR2 -n parrot` en su escritorio (`signal_handle.rs:17-27`, `README.md:48-64`).

## Audio

**Segmentación** (`tts.rs:1412-1450`):

- Divide en frases con `sentencex`.
- Cada fragmento mide como mucho `max(80, caracteres ya encolados)`: el primero es corto y el
  presupuesto crece.
- Una frase más larga se corta en la última marca de cláusula dentro del presupuesto: primero
  `:;`, luego `,—`. Las marcas ASCII solo cuentan si les sigue un espacio, para no partir «3,5».

**Reproducción** (`tts.rs:732-839`): cada fragmento se sintetiza y se añade a una cola de `rodio`.
El reproductor arranca en pausa y empieza tras el primer fragmento. Entre fragmentos hay un
fundido cruzado de 10 ms.

**Detener**: contadores atómicos comprobados entre fragmentos. Un fragmento a medio sintetizar no
se puede interrumpir (`tts.rs:471-473`).

**Velocidad**: los modelos generan siempre a 1.0 y se aplica WSOLA por fragmento
(`model_families/time_stretch.rs:8-28`), porque «el control de velocidad de Kokoro distorsiona la
duración de los fonemas» (`kokoro/engine.rs:35-36`). Rango 0,5–2,0.

**Latencia**: la carga del modelo empieza al pulsar el atajo, antes de copiar; se precarga al
arrancar y se hace una síntesis de calentamiento de «Hello.» tras la carga (`tts.rs:400-404`).

## Overlay, bandeja y arranque automático

- Ventana fija de 552×128 en la parte inferior del monitor bajo el cursor (`overlay.rs:150-218`).
- Windows: no enfocable, siempre encima, fuera de la barra de tareas, y
  `SetWindowPos(HWND_TOPMOST, …SWP_NOACTIVATE)` en cada aparición (`overlay.rs:122-148`). Aun así,
  mostrarla antes de copiar robaba el foco, por eso se muestra después.
- macOS: `NSPanel` no activable de nivel de estado.
- Linux: `gtk-layer-shell`; se omite en KDE Wayland y viene desactivado por defecto.
- Bandeja con copiar último texto, descargar modelo, ajustes y salir. Cerrar la ventana oculta a
  la bandeja.

## Normalización de texto

Analiza el texto como Markdown con `pulldown-cmark` (`text_normalization.rs`):

- Elimina marcas de énfasis.
- Encabezados, párrafos y elementos de lista reciben un punto final si no acaban en puntuación.
- Los bloques de código se sustituyen por «Code example omitted.».
- Los enlaces dicen su etiqueta; las imágenes, su texto alternativo.
- Las celdas de tabla se unen con comas.
- Elimina etiquetas HTML y decodifica entidades.
- No expande números, fechas ni abreviaturas: lo deja a eSpeak-ng.

## Historial y ajustes

- SQLite `history.db`; guarda el WAV completo de cada lectura terminada (`managers/history.rs`).
- Retención por defecto: las tres últimas entradas no destacadas.
- No hay exportación MP3 ni diálogo de exportación.

## Limitaciones que documenta

- macOS 13.4+ solo en Apple Silicon.
- Instalador de Windows sin firmar: Smart App Control lo bloquea.
- Wayland sin atajo global.
- Inferencia solo en CPU.

## Qué reutilizamos

Parrot es Rust y Tauri, así que no se reutiliza código. Se reutilizan soluciones, respetando su
licencia MIT con atribución en [LICENSES.md](../../LICENSES.md).

| Técnica | Decisión | API nativa equivalente |
|---|---|---|
| Ctrl+C sintético soltando Shift/Alt/Win pero no Ctrl | Adoptar como alternativa | `SendInput` |
| Espera por contador de secuencia (10 ms, tope 300 ms) | Adoptar | `GetClipboardSequenceNumber` |
| Guardar y restaurar el portapapeles | Mejorar: conservar todos los formatos | `EnumClipboardFormats`, `QMimeData` |
| Sin UI Automation | Cubrir el hueco: intentar `TextPattern.GetSelection` antes del Ctrl+C | UI Automation |
| Atajo global; pausa solo mientras se habla | Adoptar | `RegisterHotKey`, `XGrabKey` |
| Disparador por señal en Wayland | Sustituir por una orden de la CLI | `utts speak-selection` |
| Overlay no activable, mostrado tras copiar | Adoptar | `WS_EX_NOACTIVATE`, `Qt::WindowDoesNotAcceptFocus` |
| Primer fragmento de 80 caracteres y presupuesto creciente | **Adoptado** en `core/text` | — |
| Velocidad por WSOLA | Adoptar para modelos sin velocidad nativa | DSP propio |
| Cancelación por contador de generación | Adoptado como cancelación por fragmento | `std::atomic` |
| Descarga con reanudación, SHA-256 y renombrado atómico | Adoptar | WinHTTP, libcurl |
| Reglas de Markdown a voz | **Adoptadas** de forma simplificada en `core/text` | — |
