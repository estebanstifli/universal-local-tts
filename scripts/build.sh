#!/bin/sh
# Configures, builds and optionally tests Universal Local TTS on Linux and macOS.
#
#   scripts/build.sh [--test] [--no-service] [--desktop] [--build-dir DIR] [--config Release|Debug]
#                    [--audiocpp-root DIR] [--models-dir DIR] [--clean]
#
# --desktop also builds the reader, which needs Qt 6 and, on Linux, the xcb development files.
# --no-service builds everything that does not need the audio.cpp engine library: the core, the
# IPC and REST servers, the SDK, the CLI and the unit and transport tests.
set -eu

REPO="$(cd "$(dirname "$0")/.." && pwd)"
CONFIG=Release
BUILD_DIR=""
AUDIOCPP_ROOT=""
MODELS_DIR=""
SERVICE=ON
DESKTOP=OFF
TEST=0
CLEAN=0

while [ $# -gt 0 ]; do
    case "$1" in
        --test) TEST=1 ;;
        --no-service) SERVICE=OFF ;;
        --desktop) DESKTOP=ON ;;
        --clean) CLEAN=1 ;;
        --build-dir) BUILD_DIR="$2"; shift ;;
        --config) CONFIG="$2"; shift ;;
        --audiocpp-root) AUDIOCPP_ROOT="$2"; shift ;;
        --models-dir) MODELS_DIR="$2"; shift ;;
        -h|--help) sed -n '2,10p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
    shift
done

[ -n "$BUILD_DIR" ] || BUILD_DIR="$REPO/build/$(echo "$CONFIG" | tr '[:upper:]' '[:lower:]')"
[ "$CLEAN" -eq 0 ] || rm -rf "$BUILD_DIR"

set -- -S "$REPO" -B "$BUILD_DIR" "-DCMAKE_BUILD_TYPE=$CONFIG" "-DUTTS_BUILD_SERVICE=$SERVICE" \
    "-DUTTS_BUILD_DESKTOP=$DESKTOP"
if command -v ninja >/dev/null 2>&1; then set -- "$@" -G Ninja; fi
# Absolute paths: CMake would read a relative one against its own directories.
absolute() { if [ -d "$1" ]; then (cd "$1" && pwd); else echo "$1"; fi; }
[ -z "$AUDIOCPP_ROOT" ] || set -- "$@" "-DUTTS_AUDIOCPP_ROOT=$(absolute "$AUDIOCPP_ROOT")"
[ -z "$MODELS_DIR" ] || set -- "$@" "-DUTTS_TEST_MODELS_DIR=$(absolute "$MODELS_DIR")"

JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
cmake "$@"
cmake --build "$BUILD_DIR" --parallel "$JOBS"
if [ "$TEST" -eq 1 ]; then
    ctest --test-dir "$BUILD_DIR" --output-on-failure
fi
