# Licencias

Este documento separa tres cosas que no deben mezclarse: la licencia del **código** del proyecto,
las licencias de lo que se **distribuye junto a él**, y las licencias de los **modelos**, que son
datos que el usuario descarga aparte.

No es asesoramiento jurídico. Recoge lo que dicen las licencias de cada componente y las
decisiones tomadas a partir de ellas; antes de una distribución pública conviene que lo revise
alguien con formación legal.

## Propuesta: Apache-2.0 para el código, GPL-3.0-or-later para los binarios con eSpeak-ng

**Código fuente del proyecto: Apache-2.0.** Motivos:

- Es la licencia de audio.cpp, el motor del que depende todo. Usar la misma evita fricciones al
  proponer mejoras al proyecto original.
- Concede licencia de patentes, relevante en síntesis de voz.
- Es compatible con todo lo que se enlaza: MIT (cpp-httplib, nlohmann/json, doctest, ggml), MIT-0
  (miniaudio) y Qt bajo LGPL-3.0 con enlace dinámico.
- Permite que terceros integren el SDK en aplicaciones de cualquier licencia, incluidas las
  propietarias, que es lo que se espera de un proveedor de voz del sistema.
- Es compatible en un sentido con la GPL-3.0: código Apache-2.0 puede formar parte de una obra
  GPL-3.0. Eso es exactamente lo que hace falta por el punto siguiente.

**Binarios que incluyen eSpeak-ng: GPL-3.0-or-later en su conjunto.** Kokoro (y otras familias)
fonemizan con [eSpeak-ng](https://github.com/espeak-ng/espeak-ng), que es GPL-3.0-or-later y se
enlaza dentro de la biblioteca del motor. El servicio carga esa biblioteca, así que
`utts-service` más `audiocpp` más eSpeak-ng forman una obra combinada que solo puede distribuirse
bajo los términos de la GPL-3.0-or-later. En la práctica:

- Cada distribución binaria incluye el texto de la GPL-3.0, los avisos de todos los componentes y
  el código fuente correspondiente (o una oferta escrita de entregarlo): este repositorio, el
  commit exacto de audio.cpp y las fuentes de eSpeak-ng con su parche. El script de compilación del
  motor ya deja `licenses/espeak-ng/` (licencia, tarball de fuentes y parche) junto a la biblioteca.
- No se añade ninguna restricción adicional (sin DRM, sin cláusulas de uso).
- El proyecto es gratuito y sin monetización, de modo que esto no entra en conflicto con ningún
  objetivo; es una obligación de cumplimiento, no un problema.

**Qué no arrastra la GPL.** Los clientes no enlazan el motor: hablan con el servicio por una
tubería local o por HTTP. La biblioteca del SDK (`utts_client`), la CLI, la DLL de SAPI, el módulo
de Speech Dispatcher y la extensión de macOS contienen solo el cliente IPC. Una aplicación que
enlaza el SDK enlaza código Apache-2.0 y se comunica con un programa aparte, igual que quien habla
con un servidor GPL por un socket. Es una consecuencia buscada de la arquitectura de un solo
proceso con los modelos.

**Alternativa descartada por ahora.** Compilar el motor sin eSpeak-ng dejaría los binarios bajo
Apache-2.0, pero Kokoro solo conservaría el chino. Queda abierta para una edición sin GPL si
aparece un fonemizador permisivo de calidad equivalente.

## Componentes que se distribuyen

| Componente | Uso | Licencia | Cómo se incluye |
|---|---|---|---|
| Este proyecto | Servicio, CLI, SDK, adaptadores | Apache-2.0 (propuesta) | Código propio |
| [audio.cpp](https://github.com/0xShug0/audio.cpp) | Motor de inferencia | Apache-2.0 | Biblioteca dinámica compilada aparte, sin modificar |
| [ggml](https://github.com/ggml-org/ggml) | Tensores y backends, dentro de audio.cpp | MIT | Dentro de la biblioteca del motor |
| [eSpeak-ng](https://github.com/espeak-ng/espeak-ng) 1.52.0 | Fonemización | **GPL-3.0-or-later** | Enlazado estáticamente en la biblioteca del motor; datos en `espeak-ng-data.bin` |
| [cpp-httplib](https://github.com/yhirose/cpp-httplib) 0.72.0 | Servidor REST | MIT | Una cabecera en `third_party/` |
| [nlohmann/json](https://github.com/nlohmann/json) 3.12.0 | JSON | MIT | Cabecera en `third_party/` |
| [miniaudio](https://miniaud.io) 0.11.26 | Reproducción de audio | MIT-0 o dominio público | Una cabecera en `third_party/` |
| [doctest](https://github.com/doctest/doctest) 2.5.3 | Pruebas | MIT | Solo en los ejecutables de prueba; no se distribuye |
| Qt 6 (fase 2) | Interfaz gráfica | LGPL-3.0 | Enlace dinámico, solo módulos LGPL (Core, Gui, Widgets, Network, Multimedia). Se evitarán los módulos solo GPL |
| Entorno de ejecución de MSVC y OpenMP | Bibliotecas del compilador | Redistribuibles de Microsoft | Instalador de Visual C++ Redistributable |

Los textos de licencia de lo que hay en `third_party/` están junto a cada cabecera. audio.cpp
incorpora otras dependencias propias; su lista y sus avisos se toman del proyecto original en cada
versión que se empaquete.

## Proyectos de referencia

De ninguno se ha copiado código hasta ahora. Se usan como referencia de diseño; si en fases
posteriores se adapta código, se conservará el aviso de copyright correspondiente.

| Proyecto | Licencia | Qué se toma |
|---|---|---|
| [Parrot](https://github.com/rishiskhare/parrot) | MIT (© 2026 Rishi Khare; © 2025 CJ Pais por Handy) | Ideas: primer fragmento corto, captura de la selección con restauración del portapapeles, reproductor que no roba el foco. Ver [docs/research/parrot.md](docs/research/parrot.md) |
| [VoiceGarden-SAPI](https://github.com/AACTools/VoiceGarden-SAPI) | MIT (© 2024 gexgd0419) | Estructura del proveedor SAPI 5 y del registro de voces. Ver [docs/research/windows-sapi.md](docs/research/windows-sapi.md) |
| [Speech Dispatcher](https://github.com/brailcom/speechd) | Servidor GPL-2.0-or-later; `libspeechd_module` y esqueletos BSD-2 | El protocolo de módulos. El módulo propio será un proceso aparte que habla por una tubería con el servidor |
| Documentación de Apple (AVSpeechSynthesisProviderAudioUnit) | — | Uso de la API pública |
| pipertts-sapi5-edition, kokoro-sapi5-edition, `sd_audiocpp`, eSpeak NG SAPI, RHVoice SAPI | GPL | **Solo se estudian.** No se copia código de proyectos GPL en las partes Apache-2.0 |

## Modelos

Los modelos no forman parte del código ni del instalador: se descargan a petición del usuario y
cada uno tiene su propia licencia, que puede ser más restrictiva que la del programa. El catálogo
guarda por modelo el identificador SPDX, la URL de la licencia, si permite uso comercial y notas, y
el servicio lo expone (`GET /api/models`, `utts models`).

Estado según [`docs/model_licenses.md`](https://github.com/0xShug0/audio.cpp/blob/main/docs/model_licenses.md)
de audio.cpp (fechas de comprobación del proyecto original) para el modelo incluido y los
candidatos de fases posteriores:

| Modelo | Licencia de los pesos | Uso comercial | Estado aquí |
|---|---|---|---|
| Kokoro-82M | Apache-2.0 | Sí | **En el catálogo**, verificado |
| Phonon 31M (inglés) | Apache-2.0 | Sí | Candidato |
| Phonon 40M (otros idiomas y multilingüe) | CC-BY-NC-4.0 | **No** | Candidato solo con aviso de uso no comercial |
| KittenTTS mini 0.8 y TTS2 mini | Apache-2.0 | Sí | Candidato |
| KittenTTS 2 | Stellon Labs Community License | Condicional | Pendiente de valorar |
| Pocket TTS | CC-BY-4.0 | Sí, con atribución | Candidato; hay que mostrar la atribución |
| Supertonic 3 | BigScience OpenRAIL-M | Sí, con restricciones de uso que se transmiten | Candidato; hay que mostrar las restricciones |
| Piper (voces) | MIT el modelo; el conjunto de datos de cada voz varía | Dudoso según la voz | Solo voces con licencia de datos clara |
| Qwen3-TTS | Apache-2.0 | Sí | Fase 4 |
| OmniVoice | CC-BY-NC | **No** | Fase 4, con aviso |
| Drama 3 (Fish Audio) | Fish Audio Community License v1.0 | Condicional (umbral de ingresos) | Fase 4, con aviso |

Reglas del catálogo:

1. Un modelo solo se marca como `verified` cuando su licencia está identificada y se ha
   sintetizado audio real con él en las pruebas de integración.
2. La licencia y sus restricciones se muestran antes de descargar.
3. Las licencias no comerciales o condicionales se señalan de forma visible; el programa no decide
   por el usuario si su uso las cumple.
4. Las voces clonadas a partir de audio de referencia quedan fuera del alcance actual; cuando se
   aborden, el consentimiento de la persona cuya voz se clona será un requisito de la interfaz.
