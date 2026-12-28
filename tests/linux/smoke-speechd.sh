#!/bin/sh
# The Speech Dispatcher module, end to end: a real speech-dispatcher finds sd_utts, lists its
# voices and speaks through it with spd-say, and what comes out of the sound system is recorded
# and measured. Nothing is heard: the sound goes to a PulseAudio sink that plays nowhere.
#
#   tests/linux/smoke-speechd.sh --bin build/release/bin --models-dir /path/to/models [--installed]
#
# It needs speech-dispatcher (0.11 or later), spd-say, pulseaudio, pactl, parec and sox, and it
# changes the settings of the user who runs it: it links the module into
# ~/.local/libexec/speech-dispatcher-modules, where a recent Speech Dispatcher looks for a
# user's modules, and starts that user's PulseAudio and Speech Dispatcher. With --installed the
# module is taken to be where the system's Speech Dispatcher finds it already (a package put
# it there), and --bin is the folder of the installed programs. It is meant for a container or a machine made for the test; see
# scripts/docker/linux-test.Dockerfile. The service it speaks with is one of its own, with its
# own settings folder and endpoint.
set -eu

BIN=""
MODELS=""
INSTALLED=0
while [ $# -gt 0 ]; do
    case "$1" in
        --bin) BIN="$2"; shift ;;
        --models-dir) MODELS="$2"; shift ;;
        --installed) INSTALLED=1 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done
[ -x "$BIN/utts" ] || { echo "no utts in '$BIN': pass --bin <folder of the programs>" >&2; exit 2; }
[ "$INSTALLED" = 1 ] || [ -x "$BIN/sd_utts" ] || { echo "no sd_utts in '$BIN'" >&2; exit 2; }
[ -d "$MODELS" ] || { echo "pass --models-dir <folder with the voice models>" >&2; exit 2; }
BIN=$(cd "$BIN" && pwd)
MODELS=$(cd "$MODELS" && pwd)
for tool in speech-dispatcher spd-say pulseaudio pactl parec sox; do
    command -v "$tool" >/dev/null 2>&1 || { echo "this test needs $tool" >&2; exit 2; }
done

WORK=$(mktemp -d)
export UTTS_DATA_DIR="$WORK/data"
export UTTS_ENDPOINT="utts-speechd-test-$$"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-$WORK/runtime}"
mkdir -p "$UTTS_DATA_DIR" "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR"
printf '{"model_dirs": ["%s"], "rest_enabled": false}\n' "$MODELS" > "$UTTS_DATA_DIR/config.json"

pass() { echo "ok: $*"; }
fail() {
    echo "FAILED: $*" >&2
    for log in "$XDG_RUNTIME_DIR"/speech-dispatcher/log/*.log; do
        [ -f "$log" ] && { echo "--- $log" >&2; tail -30 "$log" >&2; }
    done
    exit 1
}
cleanup() {
    [ -n "${RECORDER:-}" ] && kill "$RECORDER" 2>/dev/null || true
    pkill -u "$(id -u)" -x speech-dispatcher 2>/dev/null || true
    "$BIN/utts" --no-autostart stop >/dev/null 2>&1 || true
    pulseaudio --kill 2>/dev/null || true
    [ "$INSTALLED" = 1 ] || rm -f "$LINK"
    # The programs that were just told to end may still be writing here for a moment.
    rm -rf "$WORK" 2>/dev/null || { sleep 1; rm -rf "$WORK" 2>/dev/null || true; }
}
LINK="$HOME/.local/libexec/speech-dispatcher-modules/sd_utts"
trap cleanup EXIT

# ---- A sound system that plays nowhere --------------------------------------------------------
pulseaudio --kill 2>/dev/null || true
pulseaudio --start --exit-idle-time=-1 --log-target=file:"$WORK/pulse.log"
pactl load-module module-null-sink sink_name=utts_null >/dev/null
pactl set-default-sink utts_null

# ---- The module, where Speech Dispatcher looks for a user's modules ----------------------------
# A link, not a copy: the module finds the service next to the file the link leads to.
if [ "$INSTALLED" != 1 ]; then
    mkdir -p "$(dirname "$LINK")"
    ln -sf "$BIN/sd_utts" "$LINK"
fi

modules=$(spd-say -O 2>&1) || fail "spd-say -O: $modules"
echo "$modules" | grep -qx 'utts' || fail "Speech Dispatcher does not list the module 'utts':
$modules"
pass "Speech Dispatcher $(speech-dispatcher -v | head -1 | sed 's/.* //') found the module among: $(echo "$modules" | tr '\n' ' ')"

voices=$(spd-say -o utts -L 2>&1) || fail "spd-say -o utts -L: $voices"
count=$(echo "$voices" | grep -c . || true)
[ "$count" -ge 3 ] || fail "the module lists $count lines of voices:
$voices"
spanish=$(echo "$voices" | awk '$2 ~ /^es/ {print $1; exit}')
[ -n "$spanish" ] || fail "no Spanish voice among the module's voices:
$voices"
pass "the module lists $((count - 1)) voices; a Spanish one is '$spanish'"

# What comes out of the sink while something is spoken: seconds of sound, and its peak level.
record_start() {
    parec -d utts_null.monitor --file-format=wav "$1" &
    RECORDER=$!
    sleep 0.5
}
record_stop() {
    sleep 0.7
    kill "$RECORDER" 2>/dev/null || true
    wait "$RECORDER" 2>/dev/null || true
    RECORDER=""
}
peak_of() { sox "$1" -n stat 2>&1 | awk '/Maximum amplitude/ {print $3}'; }
# Seconds in which the level is above a hundredth of full scale.
sound_of() { sox "$1" -n silence 1 0.05 1% -1 0.05 1% stat 2>&1 | awk '/Length \(seconds\)/ {print $3}'; }
more_than() { awk -v a="$1" -v b="$2" 'BEGIN { exit !(a > b) }'; }

# ---- A sentence, by language and by voice -------------------------------------------------------
record_start "$WORK/es.wav"
start=$(date +%s.%N)
spd-say -o utts -w -l es "Hola, esta es una voz neuronal local." || fail "spd-say -l es failed"
took=$(awk -v a="$start" -v b="$(date +%s.%N)" 'BEGIN { printf "%.1f", b - a }')
record_stop
peak=$(peak_of "$WORK/es.wav"); sound=$(sound_of "$WORK/es.wav")
more_than "$peak" 0.05 || fail "nothing was heard for the Spanish sentence: peak $peak"
more_than "$sound" 1.0 || fail "the Spanish sentence gave $sound s of sound"
pass "spd-say -l es spoke: ${sound} s of sound, peak $peak, in ${took} s with the model loading"

record_start "$WORK/voice.wav"
spd-say -o utts -w -y "$spanish" "Otra frase, con la voz elegida por su nombre." || fail "spd-say -y $spanish failed"
record_stop
sound=$(sound_of "$WORK/voice.wav")
more_than "$sound" 1.0 || fail "the sentence with the voice '$spanish' gave $sound s of sound"
pass "spd-say -y $spanish spoke: ${sound} s of sound"

# ---- Rate: the same sentence, faster, is shorter -------------------------------------------------
record_start "$WORK/normal.wav"
spd-say -o utts -w -l en "This sentence is spoken twice, at two different speeds, to compare them." || fail "spd-say -l en failed"
record_stop
record_start "$WORK/fast.wav"
spd-say -o utts -w -l en -r 80 "This sentence is spoken twice, at two different speeds, to compare them." || fail "spd-say -r 80 failed"
record_stop
normal=$(sound_of "$WORK/normal.wav"); fast=$(sound_of "$WORK/fast.wav")
more_than "$normal" "$(awk -v f="$fast" 'BEGIN { print f * 1.3 }')" || fail "rate 80 gave $fast s against $normal s at the normal rate"
pass "the rate is applied: ${normal} s at the normal rate, ${fast} s at rate 80"

# ---- Stop: a long text is cut short ---------------------------------------------------------------
long="This is the first sentence of a long text. It goes on with a second sentence. And then with a third one. A fourth sentence follows. The fifth sentence is here. The sixth one comes after it. Then the seventh. And the eighth, which nobody should hear. Nor the ninth. Nor the tenth and last sentence of this text."
record_start "$WORK/stop.wav"
spd-say -o utts -l en "$long"
sleep 3
start=$(date +%s.%N)
spd-say -S
sleep 1.5
record_stop
total=$(sox "$WORK/stop.wav" -n stat 2>&1 | awk '/Length \(seconds\)/ {print $3}')
# Sound in the last second of the recording, which begins after the stop.
tail_peak=$(sox "$WORK/stop.wav" -n trim "$(awk -v t="$total" 'BEGIN { print (t > 1.2) ? t - 1.0 : 0 }')" stat 2>&1 | awk '/Maximum amplitude/ {print $3}')
sound=$(sound_of "$WORK/stop.wav")
more_than "$sound" 0.5 || fail "the long text gave no sound before it was stopped ($sound s)"
more_than 0.02 "$tail_peak" || fail "the text went on after spd-say -S: peak $tail_peak in the last second"
more_than 12 "$sound" || fail "the long text was spoken for $sound s: it was not stopped"
pass "spd-say -S stopped a long text: ${sound} s of sound, and silence afterwards"

# ---- After a stop the module still speaks ----------------------------------------------------------
record_start "$WORK/after.wav"
spd-say -o utts -w -l en "And it still speaks after being stopped." || fail "spd-say after the stop failed"
record_stop
sound=$(sound_of "$WORK/after.wav")
more_than "$sound" 1.0 || fail "after the stop, a sentence gave $sound s of sound"
pass "the module speaks again after a stop: ${sound} s of sound"

echo "Speech Dispatcher test passed"
