# Benchmarks

Todas las cifras de este documento se midieron; ninguna es una estimación. Lo que no se ha medido
está al final, en su propia lista. Fecha de las medidas: 26 de diciembre de 2026.

## Equipo y método

| | |
|---|---|
| Equipo | Ryzen 9 3900XT (12 núcleos físicos), 32 GB, Windows 10 Home 22H2 |
| Compilador | MSVC 14.44, `Release` |
| Motor | audio.cpp en el commit `def3c5f`, compilado para la CPU local, backend CPU |
| Modelo | Kokoro-82M q8_0 (190 MB), voz `af_heart`, con las opciones de sesión del catálogo |

La herramienta es `utts_bench` ([tests/benchmarks/utts_bench.cpp](tests/benchmarks/utts_bench.cpp)).
Usa `TtsService` dentro de su propio proceso, igual que lo usa `utts-service`: mismo troceado,
mismo recorte de silencios, mismo motor. No pasa por IPC ni por REST. Cada cifra es la mediana de
tres ejecuciones, salvo la carga y el primer audio en frío, que se miden una vez por fila.

```powershell
build\release\bin\utts_bench.exe --models-dir <carpeta de modelos> --threads 1,2,4,6,8,12 --runs 3
```

Términos:

- **RTF**: tiempo de inferencia dividido por la duración del audio entregado. Por debajo de 1 es
  más rápido que el tiempo real.
- **En streaming** y **de una vez**: una petición en streaming se trocea para que el primer audio
  llegue pronto; una que quiere el audio entero se trocea para hacer las menos llamadas posibles
  al motor. Son velocidades distintas y la tabla da las dos.
- **Parones**: se simula un reproductor que empieza a sonar con el primer fragmento. Es el
  silencio total que oiría el usuario porque el fragmento siguiente todavía no estaba listo.
- Textos en inglés: corto de 36 caracteres, largo de 213 y un párrafo de 641.

## Kokoro-82M en CPU, por número de hilos

| Hilos | Carga ms | Primer audio en frío ms | Primer audio, corto ms | Primer audio, párrafo ms | Parones, párrafo ms | Fragmentos, párrafo | RTF en streaming, párrafo | RTF de una vez, corto | RTF de una vez, largo | MiB privados, cargado | MiB privados, tras descargar | Cancelación ms |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1352 | 5627 | 4327 | 4985 | 47391 | 21 | 2,534 | 2,447 | 1,787 | 1840 | 11 | 0,01 |
| 2 | 1338 | 3750 | 2559 | 2842 | 13918 | 21 | 1,464 | 1,422 | 0,987 | 1840 | 8 | 0,01 |
| 4 | 1340 | 2993 | 1796 | 1887 | 0 | 11 | 0,778 | 0,991 | 0,611 | 1840 | 7 | 0,01 |
| 6 | 1373 | 2701 | 1500 | 1574 | 0 | 6 | 0,549 | 0,837 | 0,486 | 1841 | 8 | 0,00 |
| 8 | 1384 | 2644 | 1414 | 1476 | 0 | 6 | 0,500 | 0,787 | 0,446 | 1846 | 9 | 0,00 |
| 12 | 1376 | 2557 | 1344 | 1411 | 0 | 6 | 0,475 | 0,740 | 0,421 | 1848 | 8 | 0,01 |

Las filas de 1 y 2 hilos y las de 4 a 12 salen de dos ejecuciones del mismo binario, el mismo
día. El proceso, antes de cargar ningún modelo, ocupa 5 MiB residentes y 2 MiB privados.

El servicio usa por defecto tantos hilos como núcleos físicos, con un máximo de 8. El perfil
`low-power` usa la mitad, con un máximo de 4, y `performance` todos, hasta 16. En este equipo
son 8, 4 y 12 hilos.

### Qué dicen las cifras

- **Primer audio con el modelo cargado: 1,4 s** con 8 hilos, y casi lo mismo para una frase de
  36 caracteres (1414 ms) que para un párrafo de 641 (1476 ms). El primer fragmento es siempre la
  primera frase, así que la longitud del texto no retrasa el arranque.
- **Primer audio en frío: 2,6 s** con 8 hilos, de los que 1,4 s son la carga del modelo. La carga
  se midió con el fichero ya en la caché del sistema.
- **A partir de 4 hilos la lectura no se interrumpe.** El párrafo se sintetiza en la mitad del
  tiempo que dura (RTF 0,50 con 8 hilos).
- **Más de 6 hilos aporta poco:** de 6 a 12 el primer audio baja de 1500 a 1344 ms.
- **El arranque temprano cuesta un 12 %** de cálculo: RTF 0,500 en streaming frente a 0,446 de
  una vez, con 8 hilos.
- **Los textos cortos salen caros:** RTF 0,787 para 36 caracteres frente a 0,446 para 213. Cada
  llamada al motor tiene un coste fijo, y Kokoro añade a cada una entre 0,8 y 1 s de silencio
  que también hay que calcular.
- **Memoria:** 1,8 GiB comprometidos con el modelo cargado y menos de 12 MiB tras descargarlo.
- **Cancelación:** el cliente recibe el final de la petición en 0,01 ms. El motor termina el
  fragmento que tenía en curso, porque audio.cpp no permite abortar una inferencia; ese tiempo
  no está en la tabla.

### Limitación encontrada: equipos cerca del tiempo real

Con 2 hilos el motor va justo a tiempo real si sintetiza fragmentos grandes (RTF 0,987), pero la
lectura en streaming se queda en 1,464 y acumula 13,9 s de parones en el párrafo. El planificador
mide que el equipo es lento y mantiene los fragmentos pequeños para no hacer esperar, y 21
fragmentos pequeños pagan 21 veces el coste fijo de cada llamada. Con 1 hilo el motor no llega al
tiempo real de ninguna forma.

No está corregido. Un equipo así no puede leer un texto largo sin esperas, y la decisión es
cómo repartirlas: muchos parones cortos, como ahora, o uno largo al principio y lectura seguida
después. Es una elección que conviene hacer escuchando. Un equipo de 4 núcleos con el
rendimiento por núcleo de este usaría 2 hilos en el perfil `low-power` y caería en este caso.

## Latencia a través de REST

Medido contra `utts-service` real con 8 hilos, pidiendo PCM en streaming y simulando la
reproducción según llegan los bytes. El guion fue una herramienta de trabajo y no está en el
repositorio; la columna de parones de `utts_bench` es su equivalente reproducible.

| Petición | Primer audio ms | Parones |
|---|---:|---:|
| Inglés, texto corto | 1231 | 0 |
| Inglés, unos 920 caracteres (46,9 s de audio, sintetizados en 22,6 s) | 2179 | 0 |
| Español, texto largo | 1669 | 0 |
| Inglés, velocidad 1,5× | 1639 | 0 |

El primer audio depende de lo larga que sea la primera frase del texto.

## Memoria

**Arenas de grafo.** Con las opciones por defecto de audio.cpp, cargar Kokoro compromete entre
3979 y 4020 MiB. Con las cuatro opciones de sesión que lleva el catálogo son entre 1800 y 1849
MiB, sin cambio medible de velocidad. Las pruebas que respaldan el cambio están en
[docs/proposals/audio-cpp-upstream.md](docs/proposals/audio-cpp-upstream.md).

**Comprometida no es usada.** Los 1,8 GiB son memoria comprometida, la que Windows descuenta del
archivo de paginación. La que el modelo llega a tocar es mucho menor: 540 MB residentes en Linux
y 445 MiB de huella en macOS (tabla siguiente).

## Otras máquinas

Estas cifras no son un benchmark: salen de una sola ejecución de las pruebas de integración, que
sintetizan una frase con el modelo recién cargado. Sirven para saber que funciona y en qué orden
de magnitud.

Los tres primeros son los ejecutores de GitHub Actions (ejecución del commit `26ea67d`), máquinas
virtuales compartidas y pequeñas: según la documentación de GitHub, 4 CPU virtuales en Windows y
Linux y 3 en macOS.

| Dónde | Motor compilado para | Carga ms | Primer audio en frío ms | RTF de una frase | MiB privados: antes / cargado / tras descargar |
|---|---|---:|---:|---:|---|
| `windows-2022`, x64, MSVC 19.44 | `avx2` | 906 | 5084 | 1,17 | 8 / 1769 / 8 |
| `ubuntu-24.04`, x64, GCC 13.3 | `avx2` | 1019 | 4148 | 0,88 | 339 / 2022 / 321 |
| `macos-15`, arm64, AppleClang 17 | `baseline`, sin Metal ni OpenMP | 1877 | 5699 | 1,07 | 7 / 445 / 5 |
| Ubuntu 24.04 en WSL2, en el equipo de la primera tabla | CPU local | — | — | 0,51 | — / 2301 / 601 (residentes: 540 MB cargado, 34 MB tras descargar) |

- «Privados» no significa lo mismo en los tres sistemas: en Windows es la memoria comprometida,
  en Linux el tamaño del segmento de datos (cuenta memoria reservada aunque no se use) y en macOS
  la huella física (solo las páginas tocadas). Por eso macOS da 445 MiB donde Windows da 1769.
- En WSL2 la cifra de memoria es del servicio completo, medida por su API: 2301 MB con el modelo
  cargado y 601 MB después de descargarlo. El RTF es el de `utts speak` con una frase de 4,0 s.
- La tabla es una ejecución. En tres ejecuciones del ejecutor de macOS el RTF de la frase fue
  0,93, 1,07 y 1,56, y la carga 1,7, 1,9 y 6,1 s; en dos del de Linux, 0,88 y 1,05. Estas
  máquinas varían mucho de una vez a otra.
- Con un RTF cercano a 1, en esas máquinas virtuales la lectura en streaming tendría parones.

## Qué cambió al medir

Cifras de antes y después en el equipo de la primera tabla, con 8 hilos.

| Cambio | Antes | Después |
|---|---|---|
| Primer audio de un texto de tres frases (78 caracteres), por REST | 2543 ms | entre 1245 y 1287 ms |
| Pausa en la unión de dos fragmentos, entre frases | unos 850 ms | 335 ms |
| Pausa en la unión dentro de una frase | unos 850 ms | 143 ms |
| Silencio antes de la primera palabra | unos 290 ms | 15 ms |
| Duración del audio de ese texto, en tres fragmentos | 6,70 s | 4,77 s |
| Memoria comprometida con Kokoro cargado | 3979-4020 MiB | 1800-1849 MiB |

La velocidad de habla usa el parámetro nativo de Kokoro: el mismo texto dura 6,05 s a 0,75×,
4,28 s a 1,0× y 2,78 s a 1,5×.

## Lo que no se ha medido

- **GPU:** ningún backend (CUDA, Vulkan, Metal). El motor solo se ha compilado para CPU.
- **Otros modelos:** solo Kokoro-82M q8_0.
- **Carga desde disco en frío:** todas las cargas encontraron el fichero en la caché del sistema.
- **Latencia del dispositivo de audio:** el tiempo entre entregar las muestras y que suenen.
- **Calidad:** nadie ha escuchado el resultado. El recorte de silencios se ajustó midiendo la
  señal, no de oído.
- **Uso de CPU y consumo.**
- **Varios clientes a la vez:** las pruebas comprueban que comparten un modelo, no cuánto tarda
  cada uno.
- **Equipos lentos de verdad:** limitar los hilos en un Ryzen 9 no equivale a una CPU de gama
  baja.
- **El coste del transporte** (IPC o REST) por separado.
