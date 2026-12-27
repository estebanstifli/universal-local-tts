LAME 3.100, the MP3 encoder (https://lame.sourceforge.io/), under the GNU Library General
Public License version 2 or later: see COPYING and LICENSE.

What is here
  Taken unchanged from lame-3.100.tar.gz
  (https://downloads.sourceforge.net/project/lame/lame/3.100/lame-3.100.tar.gz,
  SHA-256 ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e):
    COPYING, LICENSE, README
    include/lame.h
    libmp3lame/*.c, libmp3lame/*.h      the encoder library
    libmp3lame/vector/lame_intrin.h     declarations the encoder includes; the routines are not built

  Written for Universal Local TTS:
    config.h          what LAME's configure script would produce, reduced to portable C
    UTTS-README.txt   this file

What is not here
  The command-line program, the MPEG decoder (mpglib), the assembly and SSE routines
  (libmp3lame/i386, libmp3lame/vector), the build system and the documentation. The complete
  sources are in the archive named above.

How it is built
  The project's CMakeLists.txt builds a static library (utts_lame) from these files, with
  HAVE_CONFIG_H defined. It is linked into the programs that write MP3: the service (REST),
  the command-line tool and the reader. The client library and the SAPI engine do not contain it.
