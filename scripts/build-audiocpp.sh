#!/bin/sh
# Builds audio.cpp's C ABI library for Universal Local TTS on Linux and macOS.
#
#   scripts/build-audiocpp.sh --source <audio.cpp checkout> [--backend cpu|cuda|vulkan|metal]
#                             [--cpu-arch native|avx2|baseline|portable] [--models a,b,c]
#                             [--out DIR] [--build-dir DIR] [--no-static-espeak] [--jobs N]
#
# The build is out of tree, so the audio.cpp checkout is never modified. The output directory is
# what -DUTTS_AUDIOCPP_ROOT expects:
#
#   <out>/include/audiocpp.h
#   <out>/bin/libaudiocpp.so (or .dylib), espeak-ng-data.bin, licenses/..., audiocpp-build.json
#
# Without --models, every family of the checkout that synthesizes speech is built
# (scripts/audiocpp_targets.py works that out, and needs Python).
#
# --cpu-arch native is the fastest on this machine and is NOT redistributable. portable builds
# every instruction set, each in a library of its own beside libaudiocpp (libggml-cpu-*.so), and
# the graphics backend in another (libggml-vulkan.so): the engine picks the best the processor
# has when it starts, and a machine without a usable graphics driver does not load the backend.
# --backend vulkan needs the Vulkan and SPIR-V headers and glslc (Debian: libvulkan-dev
# spirv-headers glslc).
# Statically linking eSpeak-ng makes the resulting library GPL-3.0-or-later; see LICENSES.md.
set -eu

REPO="$(cd "$(dirname "$0")/.." && pwd)"
SOURCE=""
BACKEND=cpu
CPU_ARCH=native
MODELS=""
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
        -h|--help) sed -n '2,23p' "$0"; exit 0 ;;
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

if [ -z "$MODELS" ]; then
    PYTHON="$(command -v python3 || command -v python || true)"
    if [ -z "$PYTHON" ]; then
        echo "Python is needed to list the speech families of the checkout. Install it or pass --models." >&2
        exit 1
    fi
    MODELS="$("$PYTHON" "$REPO/scripts/audiocpp_targets.py" --source "$SOURCE" --task tts | head -n 1)"
    if [ -z "$MODELS" ]; then
        echo "scripts/audiocpp_targets.py could not list the speech families of $SOURCE." >&2
        exit 1
    fi
    echo "Building every speech family of the checkout: $(echo "$MODELS" | tr ',' '\n' | wc -l | tr -d ' ') targets"
fi

set -- -S "$SOURCE" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release -DAUDIOCPP_BUILD_C_API=ON \
    -DAUDIOCPP_MODEL_SET=custom "-DAUDIOCPP_MODELS=$MODELS" -DENGINE_BUILD_TESTS=OFF -DENGINE_BUILD_EXAMPLES=OFF \
    -DAUDIOCPP_DEPLOYMENT_BUILD=ON
# AUDIOCPP_DEPLOYMENT_BUILD: the description of every family goes into the library, so a model
# file that does not carry its own is still understood, wherever the program is installed.
if command -v ninja >/dev/null 2>&1; then set -- "$@" -G Ninja; fi
[ "$STATIC_ESPEAK" -eq 0 ] || set -- "$@" -DAUDIOCPP_STATIC_ESPEAK=ON
case "$CPU_ARCH" in
    native) set -- "$@" -DENGINE_ENABLE_NATIVE_CPU=ON ;;
    avx2) set -- "$@" -DENGINE_ENABLE_NATIVE_CPU=OFF -DGGML_AVX=ON -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON ;;
    baseline) set -- "$@" -DENGINE_ENABLE_NATIVE_CPU=OFF ;;
    portable) set -- "$@" -DENGINE_ENABLE_NATIVE_CPU=OFF -DENGINE_ENABLE_CPU_ALL_VARIANTS=ON ;;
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
    vulkan)
        # Said here, where it is read: the compiler says it a quarter of an hour later, in the
        # last file. Only a warning, since they may be somewhere this does not look.
        command -v glslc >/dev/null 2>&1 || echo "warning: glslc, the shader compiler, is not on the PATH (Debian: glslc)." >&2
        for header in vulkan/vulkan.hpp spirv/unified1/spirv.hpp; do
            found=0
            for include in ${VULKAN_SDK:+"$VULKAN_SDK/include"} /usr/include /usr/local/include; do
                if [ -f "$include/$header" ]; then found=1; fi
            done
            [ "$found" -eq 1 ] || echo "warning: <$header> was not found; the Vulkan backend needs it (Debian: libvulkan-dev spirv-headers)." >&2
        done
        set -- "$@" -DENGINE_ENABLE_VULKAN=ON ;;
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
    # With --cpu-arch portable the processor code and the backends are libraries of their own.
    for file in "$dir"/libaudiocpp.so* "$dir"/libaudiocpp*.dylib "$dir"/libggml*.so* "$dir"/libggml*.dylib "$dir"/*.bin; do
        if [ -e "$file" ]; then cp -P "$file" "$OUT/bin/"; fi
    done
    if [ -d "$dir/licenses" ]; then cp -R "$dir/licenses" "$OUT/bin/"; fi
done

COMMIT="$(git -C "$SOURCE" rev-parse HEAD 2>/dev/null || echo unknown)"
MODEL_LIST="$(echo "$MODELS" | sed 's/,/", "/g')"
STATIC_JSON=$([ "$STATIC_ESPEAK" -eq 1 ] && echo true || echo false)
# `plugins`: the backends are libraries beside this one, and one that is missing is not available.
PLUGINS_JSON=$([ "$CPU_ARCH" = portable ] && echo true || echo false)
# The manifest ships next to the library so the service can report what the engine was built
# with. It deliberately omits local paths.
cat > "$OUT/bin/audiocpp-build.json" <<EOF
{
  "commit": "$COMMIT",
  "backend": "$BACKEND",
  "plugins": $PLUGINS_JSON,
  "models": ["$MODEL_LIST"],
  "cpu_arch": "$CPU_ARCH",
  "static_espeak": $STATIC_JSON,
  "built_at": "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
}
EOF

echo
echo "audio.cpp C API staged in: $OUT"
ls -la "$OUT/bin"
