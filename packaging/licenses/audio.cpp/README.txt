audio.cpp and what it is built from
===================================

The speech engine of Universal Local TTS is audio.cpp (https://github.com/0xShug0/audio.cpp),
built unmodified as the audiocpp library (audiocpp.dll on Windows, libaudiocpp.so on Linux,
libaudiocpp.dylib on macOS). Its license is in LICENSE, next to this file.

On Windows and on Linux the part of it that computes, ggml, is in libraries of its own beside
the audiocpp library: ggml and ggml-base, one ggml-cpu-<name> for each generation of processor,
of which the engine loads the best one the machine has, and ggml-vulkan for graphics cards.
They are built from the same audio.cpp commit and are part of the engine.

audio.cpp carries the source of other projects in its "external" folder. The licenses of the
ones that are compiled into the engine library are in the folders next to this file, copied
from the audio.cpp commit named in COMMIT:

  cJSON           MIT
  ggml            MIT
  libyaml         MIT
  lz4             BSD 2-Clause (the library in its "lib" folder, which is what is compiled)
  sentencepiece   Apache-2.0
  utf8proc        MIT, with data under the Unicode license; both are in its LICENSE.md

The Vulkan backend is also compiled with the Vulkan and SPIR-V headers of the Khronos Group,
which are not in audio.cpp: their notice is in the folder vulkan-headers.

The tokenizer in "external/llama_tokenizer" comes from llama.cpp, by the authors of ggml and
under the same MIT license; audio.cpp carries no separate license file for it.

eSpeak NG, which audio.cpp links for phonemization, has a folder of its own, licenses/espeak-ng,
with its license (GPL-3.0-or-later), the source archive it was built from and the patch applied.

When the project moves to another audio.cpp commit, these files are copied again from it and
COMMIT is updated; the packaging scripts refuse to package an engine library built from
a commit other than the one named there.
