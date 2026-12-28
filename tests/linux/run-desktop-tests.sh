#!/bin/sh
# The tests of the reader, in a desktop of their own: an X server that draws nowhere (Xvfb) with
# a window manager (openbox), so that the keys the tests type and the windows they open never
# reach the desktop of whoever is at the keyboard. Nothing is heard: the reader plays to
# miniaudio's null device.
#
#   tests/linux/run-desktop-tests.sh --build-dir build/release [arguments for the test program]
#
# It needs Xvfb and openbox. With stalonetray the desktop also has a notification area, and
# with xclip one more test of the selected text runs. The service the tests speak with is
# theirs: UTTS_TEST_SERVICE and UTTS_TEST_MODELS_DIR are taken from the build directory's
# settings when they are not given.
set -eu

BUILD=""
if [ "${1:-}" = "--build-dir" ]; then BUILD="$2"; shift 2; fi
[ -x "$BUILD/bin/utts_desktop_tests" ] || { echo "no utts_desktop_tests in '$BUILD/bin': pass --build-dir <build folder>" >&2; exit 2; }
BUILD=$(cd "$BUILD" && pwd)
for tool in Xvfb openbox; do
    command -v "$tool" >/dev/null 2>&1 || { echo "this needs $tool" >&2; exit 2; }
done

if [ -z "${UTTS_TEST_SERVICE:-}" ] && [ -x "$BUILD/bin/utts-service" ]; then
    MODELS=$(sed -n 's/^UTTS_TEST_MODELS_DIR:[A-Z]*=//p' "$BUILD/CMakeCache.txt")
    if [ -n "$MODELS" ]; then
        export UTTS_TEST_SERVICE="$BUILD/bin/utts-service"
        export UTTS_TEST_MODELS_DIR="${UTTS_TEST_MODELS_DIR:-$MODELS}"
    fi
fi

WORK=$(mktemp -d)
# Settings, autostart entries and sockets of the tests go to folders of their own.
export XDG_RUNTIME_DIR="$WORK/runtime" XDG_CONFIG_HOME="$WORK/config" XDG_DATA_HOME="$WORK/share" XDG_CACHE_HOME="$WORK/cache"
unset UTTS_DATA_DIR
mkdir -p "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME"
chmod 700 "$XDG_RUNTIME_DIR"
unset WAYLAND_DISPLAY

# Xvfb picks a free display number itself and writes it where it is told.
exec 3>"$WORK/display"
Xvfb -displayfd 3 -screen 0 1600x1000x24 -nolisten tcp >"$WORK/xvfb.log" 2>&1 &
XVFB=$!
exec 3>&-
cleanup() {
    [ -n "${TRAY:-}" ] && kill "$TRAY" 2>/dev/null || true
    [ -n "${WM:-}" ] && kill "$WM" 2>/dev/null || true
    kill "$XVFB" 2>/dev/null || true
    wait 2>/dev/null || true
    rm -rf "$WORK"
}
trap cleanup EXIT
trap 'exit 1' INT TERM
tries=0
while [ ! -s "$WORK/display" ]; do
    tries=$((tries + 1))
    [ "$tries" -lt 100 ] || { echo "Xvfb did not start:" >&2; cat "$WORK/xvfb.log" >&2; exit 1; }
    sleep 0.1
done
export DISPLAY=":$(cat "$WORK/display")"
openbox >"$WORK/openbox.log" 2>&1 &
WM=$!
sleep 1
if command -v stalonetray >/dev/null 2>&1; then
    stalonetray --geometry 4x1+0-0 >"$WORK/tray.log" 2>&1 &
    TRAY=$!
    sleep 1
fi

export QT_QPA_PLATFORM=xcb
"$BUILD/bin/utts_desktop_tests" "$@"
