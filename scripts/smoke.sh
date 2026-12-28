#!/bin/sh
# End-to-end smoke test on Linux and macOS: starts the real utts-service, speaks through the
# command line and through the REST API, checks the access rules and the single-instance rule,
# changes a setting and starts the service again to see it kept, and stops the service. It needs
# a built tree and an installed model. The service reads and writes a configuration file of the
# test's own, never the user's.
#
#   sh scripts/smoke.sh --models-dir <dir> [--bin-dir build/release/bin] [--port 7701]
#                       [--endpoint <name>]
#
# Without --endpoint the service takes the per-user endpoint, as an installed one would, so the
# test refuses to run while another service of this user is already there. An endpoint given
# here is a socket path, and the service only accepts one in a directory private to the user.
set -u

REPO="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$REPO/build/release/bin"
MODELS=""
PORT=7701
ENDPOINT=""

while [ $# -gt 0 ]; do
    case "$1" in
        --bin-dir) BIN="$2"; shift ;;
        --models-dir) MODELS="$2"; shift ;;
        --port) PORT="$2"; shift ;;
        --endpoint) ENDPOINT="$2"; shift ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
    shift
done
[ -n "$MODELS" ] || { echo "usage: smoke.sh --models-dir <dir> [--bin-dir <dir>] [--port <n>] [--endpoint <name>]" >&2; exit 2; }
[ -x "$BIN/utts-service" ] || { echo "no utts-service in $BIN; build first" >&2; exit 2; }

WORK="$(mktemp -d)"
# What the service keeps for the user (the token of the REST API, for one) goes to a folder of
# this test, not to the folder of whoever uses the program on this machine.
export UTTS_DATA_DIR="$WORK/data"
mkdir -p "$UTTS_DATA_DIR"
URL="http://127.0.0.1:$PORT"
SERVICE_PID=""

# The command line with the options every call needs.
cli() {
    if [ -n "$ENDPOINT" ]; then
        "$BIN/utts" --endpoint "$ENDPOINT" --no-autostart "$@"
    else
        "$BIN/utts" --no-autostart "$@"
    fi
}

# Only ever run in the background: exec turns that subshell into the service, so $! is the
# service itself and not a shell waiting for it.
service() {
    if [ -n "$ENDPOINT" ]; then
        exec "$BIN/utts-service" --endpoint "$ENDPOINT" --config "$WORK/config.json" --models-dir "$MODELS" "$@"
    else
        exec "$BIN/utts-service" --config "$WORK/config.json" --models-dir "$MODELS" "$@"
    fi
}

# Starts the service in the background and waits until it answers.
start_service() {
    service --port "$PORT" --log-file "$WORK/service.log" >"$WORK/service.out" 2>&1 &
    SERVICE_PID=$!
    tries=30
    until curl -s -o /dev/null "$URL/health"; do
        tries=$((tries - 1))
        [ "$tries" -gt 0 ] || fail "the service did not answer on $URL within 30 s"
        kill -0 "$SERVICE_PID" 2>/dev/null || fail "the service exited while starting: $(cat "$WORK/service.out")"
        sleep 1
    done
}

stop_service() {
    cli stop >"$WORK/stop.txt" 2>&1 || fail "utts stop: $(cat "$WORK/stop.txt")"
    wait_for_exit "$SERVICE_PID" 20
    code=$?
    [ "$code" = 0 ] || fail "the service exited with $code after utts stop"
    SERVICE_PID=""
}

cleanup() {
    if [ -n "$SERVICE_PID" ] && kill -0 "$SERVICE_PID" 2>/dev/null; then
        kill "$SERVICE_PID" 2>/dev/null
        wait "$SERVICE_PID" 2>/dev/null
    fi
    rm -rf "$WORK"
}

fail() {
    echo "FAILED: $*" >&2
    if [ -f "$WORK/service.log" ]; then
        echo "--- last lines of the service log" >&2
        tail -n 30 "$WORK/service.log" >&2
    fi
    cleanup
    exit 1
}

ok() { echo "ok: $*"; }

# Waits for a process we started and gives its exit code; 124 if it is still running after
# the given number of seconds.
wait_for_exit() {
    pid="$1"; seconds="$2"
    while [ "$seconds" -gt 0 ] && kill -0 "$pid" 2>/dev/null; do
        sleep 1
        seconds=$((seconds - 1))
    done
    if kill -0 "$pid" 2>/dev/null; then return 124; fi
    wait "$pid"
}

trap 'cleanup; exit 130' INT TERM

if cli status >/dev/null 2>&1; then
    echo "a service is already running on this endpoint; stop it or pass --endpoint" >&2
    rm -rf "$WORK"
    exit 2
fi

echo '{}' >"$WORK/config.json"
start_service
ok "service started and answers on $URL"

cli status >"$WORK/status.txt" 2>&1 || fail "utts status: $(cat "$WORK/status.txt")"
ok "utts reaches the service over the local endpoint"

cli speak "Hello from the smoke test. This sentence went through the command line." \
    --no-play -o "$WORK/cli.wav" --stats >"$WORK/speak.txt" 2>&1 || fail "utts speak: $(cat "$WORK/speak.txt")"
python3 -I - "$WORK/cli.wav" >"$WORK/wav.txt" 2>&1 <<'PY' || fail "the WAV from utts speak: $(cat "$WORK/wav.txt")"
import struct, sys, wave
with wave.open(sys.argv[1]) as w:
    frames = w.getnframes()
    seconds = frames / w.getframerate()
    samples = struct.unpack('<%dh' % (frames * w.getnchannels()), w.readframes(frames))
peak = max(abs(s) for s in samples)
print('%.2f s at %d Hz, peak %d' % (seconds, w.getframerate(), peak))
sys.exit(0 if 2.0 < seconds < 15.0 and peak > 1000 else 1)
PY
ok "utts speak wrote speech: $(cat "$WORK/wav.txt")"

code=$(curl -s -o "$WORK/rest.pcm" -w '%{http_code}' -H 'Content-Type: application/json' \
    --data-binary '{"input":"Hello from the REST API.","response_format":"pcm"}' "$URL/v1/audio/speech")
size=$(wc -c <"$WORK/rest.pcm" | tr -d ' ')
[ "$code" = 200 ] && [ "$size" -gt 20000 ] || fail "REST synthesis answered $code with $size bytes"
ok "REST synthesis answered 200 with $size bytes of PCM"

code=$(curl -s -o /dev/null -w '%{http_code}' -H 'Origin: https://evil.example' -H 'Content-Type: application/json' \
    --data-binary '{"input":"x"}' "$URL/v1/audio/speech")
[ "$code" = 403 ] || fail "a request from a foreign web origin answered $code, not 403"
ok "a request from a foreign web origin is refused (403)"

code=$(curl -s -o /dev/null -w '%{http_code}' -X POST "$URL/api/shutdown")
[ "$code" = 401 ] || fail "a shutdown without the token answered $code, not 401"
ok "a management call without the token is refused (401)"

service --port $((PORT + 1)) >"$WORK/second.out" 2>&1 &
wait_for_exit $! 15
code=$?
[ "$code" = 3 ] || fail "a second instance exited with $code, not 3: $(cat "$WORK/second.out")"
ok "a second instance refuses to start (exit code 3)"

# What an installer relies on: with --own, a copy of the program acts on the service that was
# started from its own folder and on no other.
cli --own status >"$WORK/own.txt" 2>&1 || fail "utts --own status, from the folder of the service: $(cat "$WORK/own.txt")"
mkdir "$WORK/other"
cp "$BIN/utts" "$WORK/other/utts"
if [ -n "$ENDPOINT" ]; then
    "$WORK/other/utts" --endpoint "$ENDPOINT" --no-autostart --own status >"$WORK/own.txt" 2>&1
else
    "$WORK/other/utts" --no-autostart --own status >"$WORK/own.txt" 2>&1
fi
code=$?
[ "$code" = 3 ] || fail "utts --own from another folder ended with $code, not 3: $(cat "$WORK/own.txt")"
cli status >/dev/null 2>&1 || fail "the service was gone after a copy in another folder asked with --own"
ok "utts --own reaches the service of its own folder, and a copy in another folder leaves it alone (exit code 3)"

cli unload >"$WORK/unload.txt" 2>&1 || fail "utts unload: $(cat "$WORK/unload.txt")"
ok "the model unloads on request"

cli config threads 3 idle-unload-seconds=120 >"$WORK/config.txt" 2>&1 || fail "utts config: $(cat "$WORK/config.txt")"
grep -q '^threads  *3$' "$WORK/config.txt" || fail "utts config did not set the threads: $(cat "$WORK/config.txt")"
cli config rest_port 80 >"$WORK/config.txt" 2>&1 && fail "utts config changed a setting that needs a restart"
cli load >"$WORK/load.txt" 2>&1 || fail "utts load after the change: $(cat "$WORK/load.txt")"
cli devices --json >"$WORK/devices.json" 2>&1 || fail "utts devices: $(cat "$WORK/devices.json")"
python3 -I - "$WORK/devices.json" <<'PY' || fail "the model was not loaded with 3 threads: $(cat "$WORK/devices.json")"
import json, sys
with open(sys.argv[1]) as f:
    in_use = json.load(f)['in_use']
sys.exit(0 if len(in_use) == 1 and in_use[0]['threads'] == 3 else 1)
PY
ok "settings change while the service runs, and the next model is loaded with them"

stop_service
ok "the service stops cleanly"

start_service
cli config --json >"$WORK/config.txt" 2>&1 || fail "utts config: $(cat "$WORK/config.txt")"
grep -q '"threads": 3' "$WORK/config.txt" && grep -q '"idle_unload_seconds": 120' "$WORK/config.txt" ||
    fail "the changed settings were not there after a restart: $(cat "$WORK/config.txt")"
stop_service
ok "a service started again has the changed settings"

cleanup
echo "smoke test passed"
