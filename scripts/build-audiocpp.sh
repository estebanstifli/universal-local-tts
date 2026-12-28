#!/bin/sh
# Builds audio.cpp's C ABI library for Universal Local TTS on Linux and macOS.
#
#   scripts/build-audiocpp.sh --source <audio.cpp checkout> [--backend cpu|cuda|vulkan|metal]
#                             [--cpu-arch native|avx2|baseline] [--models a,b,c] [--out DIR]
#                             [--build-dir DIR] [--no-static-espeak] [--jobs N]
#
# The build is out of tree, so the audio.cpp checkout is never modified. The output directory is
# what -DUTTS_AUDIOCPP_ROOT expects:
#
#   <out>/include/audiocpp.h
#   <out>/bin/libaudiocpp.so (or .dylib), espeak-ng-data.bin, licenses/..., audiocpp-build.json
#
# --cpu-arch native is the fastest on this machine and is NOT redistributable.
# Statically linking eSpeak-ng makes the resulting library GPL-3.0-or-later; see LICENSES.md.
set -eu

REPO="$(cd "$(dirname "$0")/.." && pwd)"
SOURCE=""
BACKEND=cpu
CPU_ARCH=native
MODELS="kokoro_tts,pocket_tts,supertonic,kitten_tts,piper_tts"
OUT=""
BUILD_DIR=""
STATIC_ESPEAK=1
JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"

while [ $# -gt 0 ]; do
    case "$1" in
        --source) SOURCE="$2"; shift ;;
        --backend) BACKEND="$2"; shift ;;
        --cpu-arch) CPU_ARCH="$2"; shift ;;
        --models) MODELS="$2"; shift ;;
        --out) OUT="$2"; shift ;;
        --build-dir) BUILD_DIR="$2"; shift ;;
        --jobs) JOBS="$2"; shift ;;
        --no-static-espeak) STATIC_ESPEAK=0 ;;
        -h|--help) sed -n '2,15p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
    shift
done

if [ -z "$SOURCE" ]; then
    for candidate in "$REPO/third_party/audio.cpp" "$REPO/../audio.cpp"; do
        if [ -f "$candidate/include/audiocpp.h" ]; then SOURCE="$candidate"; break; fi
    done
fi
if [ -z "$SOURCE" ] || [ ! -f "$SOURCE/include/audiocpp.h" ]; then
    echo "audio.cpp checkout not found. Pass --source <path>." >&2
    exit 1
fi
SOURCE="$(cd "$SOURCE" && pwd)"
[ -n "$OUT" ] || OUT="$REPO/build/audiocpp-$BACKEND-$(uname -s | tr '[:upper:]' '[:lower:]')"
[ -n "$BUILD_DIR" ] || BUILD_DIR="$OUT/_build"
mkdir -p "$BUILD_DIR"

set -- -S "$SOURCE" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release -DAUDIOCPP_BUILD_C_API=ON \
    -DAUDIOCPP_MODEL_SET=custom "-DAUDIOCPP_MODELS=$MODELS" -DENGINE_BUILD_TESTS=OFF -DENGINE_BUILD_EXAMPLES=OFF
if command -v ninja >/dev/null 2>&1; then set -- "$@" -G Ninja; fi
[ "$STATIC_ESPEAK" -eq 0 ] || set -- "$@" -DAUDIOCPP_STATIC_ESPEAK=ON
case "$CPU_ARCH" in
    native) set -- "$@" -DENGINE_ENABLE_NATIVE_CPU=ON ;;
    avx2) set -- "$@" -DENGINE_ENABLE_NATIVE_CPU=OFF -DGGML_AVX=ON -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON ;;
    baseline) set -- "$@" -DENGINE_ENABLE_NATIVE_CPU=OFF ;;
    *) echo "unknown --cpu-arch: $CPU_ARCH" >&2; exit 2 ;;
esac
case "$(uname -s)" in
    Darwin)
        # Apple's compiler ships no OpenMP runtime; audio.cpp's own macOS build turns it off too.
        set -- "$@" -DENGINE_ENABLE_OPENMP=OFF -DGGML_OPENMP=OFF
        # Metal is on by default on Apple hardware; a CPU build has to say no.
        [ "$BACKEND" = metal ] || set -- "$@" -DENGINE_ENABLE_METAL=OFF
        # The oldest macOS the library runs on: the one audio.cpp's own releases are built for,
        # and the one the rest of the project is built for (see the root CMakeLists.txt).
        set -- "$@" "-DCMAKE_OSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-13.3}"
        ;;
esac
case "$BACKEND" in
    cpu) ;;
    cuda) set -- "$@" -DENGINE_ENABLE_CUDA=ON ;;
    vulkan) set -- "$@" -DENGINE_ENABLE_VULKAN=ON ;;
    metal) set -- "$@" -DENGINE_ENABLE_METAL=ON ;;
    *) echo "unknown --backend: $BACKEND" >&2; exit 2 ;;
esac

echo "> cmake $*"
cmake "$@"
cmake --build "$BUILD_DIR" --target audiocpp --parallel "$JOBS"

# Stage a self-contained prefix.
mkdir -p "$OUT/include" "$OUT/bin"
cp "$SOURCE/include/audiocpp.h" "$OUT/include/"
cp "$SOURCE/LICENSE" "$OUT/LICENSE.audio.cpp"
for dir in "$BUILD_DIR/bin" "$BUILD_DIR/lib" "$BUILD_DIR"; do
    [ -d "$dir" ] || continue
    for file in "$dir"/libaudiocpp.so* "$dir"/libaudiocpp*.dylib "$dir"/*.bin; do
        [ -e "$file" ] && cp -P "$file" "$OUT/bin/"
    done
    if [ -d "$dir/licenses" ]; then cp -R "$dir/licenses" "$OUT/bin/"; fi
done

COMMIT="$(git -C "$SOURCE" rev-parse HEAD 2>/dev/null || echo unknown)"
MODEL_LIST="$(echo "$MODELS" | sed 's/,/", "/g')"
STATIC_JSON=$([ "$STATIC_ESPEAK" -eq 1 ] && echo true || echo false)
# The manifest ships next to the library so the service can report what the engine was built
# with. It deliberately omits local paths.
cat > "$OUT/bin/audiocpp-build.json" <<EOF
{
  "commit": "$COMMIT",
  "backend": "$BACKEND",
  "models": ["$MODEL_LIST"],
  "cpu_arch": "$CPU_ARCH",
  "static_espeak": $STATIC_JSON,
  "built_at": "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
}
EOF

echo
echo "audio.cpp C API staged in: $OUT"
ls -la "$OUT/bin"
