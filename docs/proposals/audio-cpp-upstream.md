# Propuestas para audio.cpp

Universal Local TTS usa audio.cpp sin modificarlo. Estas son las cinco cosas que hoy hay que
rodear desde fuera y que tendría sentido proponer al proyecto original. Ninguna está implementada
ni enviada; el diseño actual no depende de que se acepten.

Cada propuesta indica el problema medido, el cambio mínimo de API y la prueba aislada que lo
validaría antes de tocar nada.

## 1. Retrollamada de aborto en `audiocpp_session_run`

**Problema.** Una inferencia en curso no se puede interrumpir. El servicio cancela entre
fragmentos de texto: el oyente deja de recibir audio al instante, pero el fragmento que se está
calculando termina y se descarta. Con Kokoro en CPU eso son hasta ~3 s de cómputo desperdiciado
por cancelación, y con modelos autorregresivos grandes (Qwen3-TTS, OmniVoice) sería mucho más.

**Cambio.** El mismo patrón que `ggml_abort_callback` y que `whisper_full_params.abort_callback`:

```c
typedef int (*audiocpp_abort_callback)(void * user_data);   /* distinto de cero: abortar */
audiocpp_status audiocpp_session_set_abort_callback(audiocpp_session * session,
                                                    audiocpp_abort_callback callback, void * user_data);
/* audiocpp_session_run devolvería AUDIOCPP_STATUS_ABORTED */
```

La sesión lo pasaría a `ggml_backend_cpu_set_abort_callback` y lo consultaría entre pasos de
muestreo en las familias autorregresivas.

**Prueba aislada.** Programa que lanza una síntesis larga, activa la bandera a los 200 ms desde
otro hilo y mide el tiempo hasta que `run` vuelve; después reutiliza la misma sesión para
comprobar que queda en estado válido. Criterio: retorno en menos de 100 ms y segunda síntesis
correcta.

**Efecto aquí.** `IEngineSession::synthesize` recibiría el indicador de cancelación del trabajo y
[tts_service.cpp](../../core/src/service/tts_service.cpp) dejaría de esperar al final del fragmento.

## 2. Enumerar las voces de un paquete

**Problema.** Las voces integradas en un GGUF no se pueden consultar por la API C. El catálogo
propio las lleva escritas a mano (49 para Kokoro) y hay que mantenerlas a la par del paquete.

**Cambio.**

```c
size_t          audiocpp_model_voice_count(const audiocpp_model * model);
audiocpp_status audiocpp_model_voice(const audiocpp_model * model, size_t index,
                                     const char ** id, const char ** language);
```

**Prueba aislada.** Cargar `kokoro-82m-q8_0.gguf` y comparar la lista con los tensores de voz del
fichero. Criterio: mismos identificadores, mismo orden en cada ejecución.

**Efecto aquí.** El catálogo conservaría solo lo que el paquete no sabe (nombre visible, género,
alias de OpenAI) y dejaría de poder desincronizarse.

## 3. Mantener los pesos en RAM y subirlos a VRAM bajo demanda

**Problema.** No existe. Un modelo en GPU ocupa VRAM mientras está cargado, y liberarla significa
descargarlo entero: la siguiente petición vuelve a leer el fichero y a construir los grafos. La
residencia que sí existe (`lazy_load`, `max_loaded_models`, `idle_unload_ms`) está en la aplicación
servidor, no en la API C, y es de todo o nada.

**Cambio.** Separar las dos mitades de la carga en la API C:

```c
audiocpp_status audiocpp_session_suspend(audiocpp_session * session);  /* libera el backend, conserva los pesos en RAM */
audiocpp_status audiocpp_session_resume(audiocpp_session * session);   /* los vuelve a subir */
```

**Prueba aislada.** Con un backend de GPU: medir VRAM y tiempo de `resume` frente a una carga
completa desde disco, y comprobar que el audio de una misma semilla es idéntico antes y después.
Criterio: `resume` claramente más rápido que recargar y VRAM a cero tras `suspend`.

**Estado.** No se ha podido medir nada: este proyecto aún no ha compilado ningún backend de GPU.
Es la propuesta menos madura de las cuatro y la que más depende de cómo gestione ggml los búferes
de cada backend.

## 4. Arenas de grafo proporcionadas al modelo

**Problema, medido.** Con las opciones por defecto, cargar Kokoro-82M q8_0 en CPU hace que el
proceso **comprometa unos 4 GiB** de memoria (3979-4020 MiB de bytes privados), aunque el conjunto
residente sea mucho menor. En Windows la memoria comprometida cuenta contra el archivo de
paginación: en un equipo de 8 GB con poca paginación la carga puede fallar aunque sobre RAM.

Con estas opciones de sesión el compromiso baja a **1800-1840 MiB sin cambio medible de
velocidad** (mismo equipo, 8 hilos):

```
kokoro_tts.predictor_duration_graph_arena_mb = 96
kokoro_tts.predictor_text_graph_arena_mb     = 64
kokoro_tts.predictor_tail_graph_arena_mb     = 160
kokoro_tts.weight_context_mb                 = 256
```

**Estado: adoptadas en el catálogo** (`session_options` de `kokoro-82m` en
[catalog/sources.json](../../catalog/sources.json)). El riesgo era que una arena corta hace que
ggml aborte el proceso, así que antes de adoptarlas se sometieron a los peores casos que el
servicio puede llegar a enviar:

| Prueba | Resultado |
|---|---|
| 16 textos de fragmento máximo (prosa, cifras, símbolos, URL, emoji) en los 8 idiomas | mismo número de segmentos y misma duración de audio que con las arenas por defecto |
| Los mismos a velocidad 0,25× (la salida más larga por fragmento: 174,7 s en 4 segmentos) | correcto, sin aborto |
| Fragmentos de 480 y de 1200 caracteres, a 1× y 0,25× (hasta 665 s de audio en 6-8 segmentos) | correcto, sin aborto |
| Suite de integración completa (11 casos, 409 comprobaciones) | pasa; 1800 MiB comprometidos con el modelo cargado, 8 MiB tras descargarlo |

Las pruebas no demuestran que no exista ninguna entrada que desborde una arena; demuestran que no
lo hace ninguna de las que el troceador del servicio produce en los ocho idiomas. Por eso la
petición a audio.cpp sigue en pie.

**Cambio.** Que la sesión dimensione las arenas a partir de `max_input_tokens` en lugar de usar
un máximo fijo, o que una arena insuficiente devuelva un error en vez de abortar. Lo segundo
bastaría para que un integrador pueda ajustar sin riesgo.

**Prueba aislada.** `utts_bench --session-option clave=valor` permite repetir la medida con
cualquier combinación.

## 5. Segmentar cuando la cadena de fonemas supera el contexto

**Problema, medido.** Kokoro admite 510 símbolos de fonemas por pasada. audio.cpp trocea la prosa
larga por su cuenta, pero cuando un único fragmento se expande más allá de ese límite la pasada
falla con `Kokoro phoneme string exceeds 510 symbols; segmenting is not implemented in the
framework path yet`. Ocurre con texto denso en cifras o símbolos, que se leen como varias palabras:
`"1999 "` repetido 100 veces, o 230 caracteres de números grandes en inglés, español o francés.
La sesión queda utilizable después del error.

**Lo que hace este proyecto mientras tanto.** Dos defensas en el servicio, ambas con pruebas:

1. El presupuesto de cada fragmento se mide en «coste de habla», no en caracteres: una cifra
   cuenta 6, un símbolo que se lee como palabra 8, un emoji 10. Con eso los 16 textos de la
   batería anterior se sintetizan sin que el motor rechace ninguno.
2. Si aun así el motor rechaza un fragmento en menos de 750 ms, el servicio lo parte en dos y
   reintenta, hasta 5 niveles. Verificado contra el motor real forzando fragmentos de 1200
   caracteres: `"1999 "` × 100 produjo 171,2 s de audio en 6 segmentos tras 4 reintentos.

**Cambio.** Que audio.cpp segmente por fonemas en ese camino (el propio mensaje lo anuncia como
pendiente), o que exponga el recuento de símbolos de un texto para que el integrador pueda trocear
con exactitud en lugar de estimar.
