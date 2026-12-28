#!/bin/sh
# The voices of the service as voices of macOS, end to end, the way a person gets them: the
# application is put in /Applications and opened, and from then on the system's own speech is
# what is used: `say` lists the voices and speaks with them into files, which are listened to
# by a program. Nothing is heard.
#
#   tests/macos/smoke-voices.sh --throwaway-machine --app <Universal TTS Reader.app>
#                               --models-dir <folder> [--out <folder>]
#
# UNLIKE EVERY OTHER TEST HERE, THIS ONE USES THE REAL PLACES OF THE USER: the application goes
# to /Applications, its settings to ~/Library/Application Support/UniversalTTS, its agent to
# ~/Library/LaunchAgents, and the system is told of its voice extension. That is what is being
# tested, and there is no other way: macOS runs the extension in its own sandbox and starts
# the agent itself, with no environment of ours. So the test is for a machine made for it (a
# runner of the CI), which --throwaway-machine says it is, and it refuses to run where any of
# those places is already taken. It removes what it made when it ends.
#
# --out keeps the audio that was made, and what the system's log says of the extension.
set -eu

APP_SOURCE=""; MODELS=""; OUT=""; THROWAWAY=0
while [ $# -gt 0 ]; do
    case "$1" in
        --app) APP_SOURCE="$2"; shift ;;
        --models-dir) MODELS="$2"; shift ;;
        --out) OUT="$2"; shift ;;
        --throwaway-machine) THROWAWAY=1 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done
[ "$(uname -s)" = Darwin ] || { echo "this test is for macOS" >&2; exit 2; }
[ "$THROWAWAY" -eq 1 ] || { echo "this test changes what the user of this machine has: pass --throwaway-machine on a machine made for tests" >&2; exit 2; }
[ -d "$APP_SOURCE/Contents/MacOS" ] || { echo "pass --app <the application>" >&2; exit 2; }
[ -d "$MODELS" ] || { echo "pass --models-dir <folder with the voice models>" >&2; exit 2; }
MODELS="$(cd "$MODELS" && pwd -P)"

APP_NAME="Universal TTS Reader"
APP="/Applications/$APP_NAME.app"
MACOS="$APP/Contents/MacOS"
EXTENSION="$APP/Contents/PlugIns/UniversalTTSVoices.appex"
DATA="$HOME/Library/Application Support/UniversalTTS"
IDENTIFIER="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$APP_SOURCE/Contents/Info.plist")"
EXTENSION_ID="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$APP_SOURCE/Contents/PlugIns/UniversalTTSVoices.appex/Contents/Info.plist")"
LABEL="$IDENTIFIER.voices-relay"
AGENT="$HOME/Library/LaunchAgents/$LABEL.plist"
DOMAIN="gui/$(id -u)"
LSREGISTER=/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister
TEXT="The voices of the service are voices of this computer, and this sentence is spoken by one of them."

for taken in "$APP" "$DATA" "$AGENT"; do
    [ ! -e "$taken" ] || { echo "$taken is already there: somebody uses the program on this machine, and this test is not for it" >&2; exit 2; }
done
WORK="$(cd "$(mktemp -d)" && pwd -P)"
[ -n "$OUT" ] || OUT="$WORK/out"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"

pass() { echo "ok: $*"; }
note() { echo "note: $*"; }
running() { pgrep -f "^$MACOS/$1" || true; }
timed() {  # timed <seconds> <program...>: the program, ended if it takes longer
    seconds="$1"; shift
    "$@" &
    child=$!
    ( sleep "$seconds"; kill "$child" 2>/dev/null ) >/dev/null 2>&1 &
    watchdog=$!
    code=0
    wait "$child" 2>/dev/null || code=$?
    kill "$watchdog" 2>/dev/null || true
    return "$code"
}
wait_until() {  # wait_until <tries of 0.2 s> <command...>
    limit="$1"; shift
    tries=0
    until "$@" >/dev/null 2>&1; do
        tries=$((tries + 1))
        [ "$tries" -lt "$limit" ] || return 1
        sleep 0.2
    done
}
# What the system knows and says about the extension: kept, and shown when the test fails.
diagnose() {
    {
        echo "---- pluginkit"; pluginkit -m -A -D -vv -i "$EXTENSION_ID" 2>&1 || true
        echo "---- launchctl"; launchctl print "$DOMAIN/$LABEL" 2>&1 | head -n 40 || true
        echo "---- processes"; pgrep -fl "utts|UniversalTTSVoices" || true
        echo "---- log"
        log show --last 20m --info --style compact \
            --predicate 'subsystem BEGINSWITH "utts.voices" OR process == "UniversalTTSVoices" OR process == "utts-voices-relay" OR (eventMessage CONTAINS[c] "UniversalTTSVoices")' 2>&1 | tail -n 300 || true
    } > "$OUT/system.txt" 2>&1
}
fail() {
    echo "FAILED: $*" >&2
    diagnose
    cat "$OUT/system.txt" >&2
    exit 1
}
cleanup() {
    for program in utts-reader utts utts-service utts-voices-relay; do
        for pid in $(running "$program"); do kill "$pid" 2>/dev/null || true; done
    done
    launchctl bootout "$DOMAIN/$LABEL" >/dev/null 2>&1 || true
    rm -f "$AGENT"
    pluginkit -r "$EXTENSION" >/dev/null 2>&1 || true
    "$LSREGISTER" -u "$APP" >/dev/null 2>&1 || true
    rm -rf "$APP" "$DATA" "$WORK"
    # What macOS made for the sandbox of the extension. It guards that folder itself, and may
    # not let it go.
    rm -rf "$HOME/Library/Containers/$EXTENSION_ID" 2>/dev/null || true
}
trap cleanup EXIT

# The voices of ours that the system lists, one name a line.
system_voices() {
    timed 60 say -v '?' > "$WORK/say-voices.txt" 2>/dev/null || true
    sed -nE 's/^(UTTS .*[^ ]) +[a-z]{2,3}[_-][A-Za-z0-9_-]+ +#.*$/\1/p' "$WORK/say-voices.txt"
}
has_system_voices() { [ -n "$(system_voices)" ]; }
# How long a sound file is, and how loud: "<seconds> <peak of 32767>"; fails for no speech.
heard() {
    afconvert -f WAVE -d LEI16 "$1" "$WORK/heard.wav" >/dev/null 2>&1 || return 1
    python3 -I - "$WORK/heard.wav" <<'PY'
import struct, sys, wave
with wave.open(sys.argv[1]) as w:
    frames = w.getnframes()
    seconds = frames / w.getframerate()
    samples = struct.unpack('<%dh' % (frames * w.getnchannels()), w.readframes(frames))
peak = max((abs(s) for s in samples), default=0)
print('%.2f %d' % (seconds, peak))
sys.exit(0 if 1.5 < seconds < 40.0 and peak > 1000 else 1)
PY
}
cli() { "$MACOS/utts" --no-autostart "$@"; }
requests() { cli metrics --json 2>/dev/null | tr -d ' \n' | sed -n 's/.*"requests":{[^}]*"total":\([0-9]*\).*/\1/p'; }

# ---- The application, put where applications go and opened ------------------------------------------
ditto "$APP_SOURCE" "$APP"
codesign --verify --deep --strict "$APP" 2>"$WORK/codesign.log" || fail "the signature of the copy in /Applications does not verify: $(cat "$WORK/codesign.log")"
codesign -d --entitlements - --xml "$EXTENSION" 2>/dev/null | grep -q "com.apple.security.app-sandbox" || fail "the extension is not signed into a sandbox"
mkdir -p "$DATA"
printf '{"model_dirs": ["%s"], "rest_enabled": false}\n' "$MODELS" > "$DATA/config.json"
open "$APP" || fail "macOS could not open the application"
reader_runs() { [ -n "$(running utts-reader)" ]; }
wait_until 150 reader_runs || fail "the reader did not start"

# The reader makes the agent on its first start, without being asked.
agent_loaded() { [ -f "$AGENT" ] && launchctl print "$DOMAIN/$LABEL"; }
wait_until 150 agent_loaded || fail "the reader did not give launchd the program that connects the voices to the service ($AGENT)"
plutil -lint "$AGENT" >/dev/null || fail "the agent the reader wrote is not a valid property list"
[ "$(/usr/libexec/PlistBuddy -c 'Print :ProgramArguments:0' "$AGENT")" = "$MACOS/utts-voices-relay" ] || fail "the agent does not start the relay of the application: $(cat "$AGENT")"
pass "opened for the first time, the reader gave launchd its agent: $(/usr/libexec/PlistBuddy -c 'Print :MachServices' "$AGENT" | tr -d '\n' | tr -s ' ')"

service_runs() { [ -n "$(running utts-service)" ]; }
wait_until 150 service_runs || fail "the reader did not start the service"
models_listed() { cli models --json > "$WORK/models.json" 2>/dev/null; }
wait_until 150 models_listed || fail "the service does not answer"
cli voices --json > "$WORK/voices.json" || fail "the service does not list its voices"
# What each voice of an installed model should be called in the system, with what it is in the
# service: "<name in the system><tab><model><tab><voice><tab><language>".
python3 -I - "$WORK/models.json" "$WORK/voices.json" > "$WORK/expected.tsv" <<'PY' || fail "what the service lists could not be read"
import json, sys
models = {m['id']: m for m in json.load(open(sys.argv[1], encoding='utf-8'))['models']}
for v in json.load(open(sys.argv[2], encoding='utf-8'))['voices']:
    model = models.get(v.get('model'), {})
    if not model.get('installed') or not v.get('language'):
        continue
    print('UTTS %s %s\t%s\t%s\t%s' % (model.get('name', v['model']), v.get('name', ''), v['model'], v['id'], v['language']))
PY
expected="$(grep -c . "$WORK/expected.tsv" || true)"
[ "$expected" -ge 1 ] || fail "the service has no installed voices: $(head -c 600 "$WORK/models.json")"

# ---- Whether macOS found the extension by itself ---------------------------------------------------
known() { pluginkit -m -A -D -i "$EXTENSION_ID" | grep -q "$EXTENSION_ID"; }
if wait_until 150 known; then
    pass "macOS found the extension when the application was opened: $(pluginkit -m -A -D -v -i "$EXTENSION_ID" | tr -s ' \t' ' ' | cut -c1-200)"
    FOUND=itself
else
    note "macOS did not find the extension by itself within 30 s"
    FOUND=no
fi
if [ "$FOUND" = itself ] && wait_until 60 has_system_voices; then
    pass "the voices are in the system's list without anything else being done"
else
    # What a person would not do: said, so that it is known that it was needed.
    note "the voices did not come into the system's list by themselves: telling macOS of the extension by hand"
    "$LSREGISTER" -f -R -trusted "$APP" || true
    pluginkit -a "$EXTENSION" || true
    pluginkit -e use -i "$EXTENSION_ID" || true
    note "pluginkit now says: $(pluginkit -m -A -D -v -i "$EXTENSION_ID" | tr -s ' \t' ' ' | cut -c1-200)"
    wait_until 60 has_system_voices || fail "the system does not list the voices: $(grep -c . "$WORK/say-voices.txt" || true) voices in all, none of ours"
    pass "the voices are in the system's list, after macOS was told of the extension by hand (lsregister, pluginkit -a, pluginkit -e use)"
fi
system_voices > "$WORK/listed.txt"
listed="$(grep -c . "$WORK/listed.txt" || true)"
missing="$(cut -f 1 "$WORK/expected.tsv" | grep -vxF -f "$WORK/listed.txt" | grep -c . || true)"
[ "$missing" -eq 0 ] || note "$missing of the $expected voices of the service are not in the system's list; the first: $(cut -f 1 "$WORK/expected.tsv" | grep -vxF -f "$WORK/listed.txt" | head -n 3 | tr '\n' ';')"
[ "$listed" -ge 1 ] || fail "no voice is listed"
pass "say -v '?' lists $listed voices of the service, which has $expected: $(head -n 3 "$WORK/listed.txt" | tr '\n' ';') ..."

# ---- With nothing of ours running: looking starts nothing, speaking starts the service ------------
timed 15 "$MACOS/utts-reader" --quit || fail "the reader takes no commands"
reader_gone() { [ -z "$(running utts-reader)" ]; }
wait_until 50 reader_gone || fail "the reader did not quit"
cli stop --own > "$WORK/stop.txt" 2>&1 || fail "utts stop: $(cat "$WORK/stop.txt")"
service_gone() { [ -z "$(running utts-service)" ]; }
wait_until 50 service_gone || fail "the service still runs after utts stop"
system_voices > "$WORK/listed-again.txt"
sleep 8
[ -s "$WORK/listed-again.txt" ] || fail "the voices left the system's list when the service stopped"
service_gone || fail "listing the system's voices started the service"
pass "with the service stopped the voices are still listed ($(grep -c . "$WORK/listed-again.txt")), and listing them starts nothing"

# One voice of each installed model, in English where there is one: "<name><tab><model><tab><voice>".
python3 -I - "$WORK/expected.tsv" "$WORK/listed.txt" > "$WORK/chosen.tsv" <<'PY'
import sys
listed = set(line.rstrip('\n') for line in open(sys.argv[2], encoding='utf-8'))
chosen = {}
for line in open(sys.argv[1], encoding='utf-8'):
    name, model, voice, language = line.rstrip('\n').split('\t')
    if name not in listed:
        continue
    english = language.lower().startswith('en')
    if model not in chosen or (english and not chosen[model][3]):
        chosen[model] = (name, model, voice, english)
for name, model, voice, english in chosen.values():
    print('%s\t%s\t%s' % (name, model, voice))
PY
[ -s "$WORK/chosen.tsv" ] || fail "none of the listed voices is one the service has"

first=1
while IFS="$(printf '\t')" read -r name model voice; do
    file="$OUT/say-$model.aiff"
    timed 300 say -v "$name" -o "$file" "$TEXT" > "$WORK/say.txt" 2>&1 || fail "say -v \"$name\" failed: $(cat "$WORK/say.txt")"
    result="$(heard "$file")" || fail "say -v \"$name\" wrote no speech: ${result:-nothing that can be read} ($(ls -l "$file" 2>&1))"
    if [ "$first" -eq 1 ]; then
        first=0
        service_runs || fail "speech came out, but no service of the application is running"
        [ -n "$(running utts-voices-relay)" ] || fail "speech came out, but the relay is not running"
        made="$(requests)"
        [ "${made:-0}" -ge 1 ] || fail "speech came out, but the service counts no request"
        pass "speaking with a voice started the relay, and the relay the service, which had been stopped"
    fi
    # The same sentence straight from the service: the system's file must be as long, or the
    # audio went through at the wrong rate.
    cli speak -m "$model" -v "$voice" --no-play -o "$WORK/reference.wav" "$TEXT" < /dev/null > "$WORK/reference.txt" 2>&1 || fail "utts speak -m $model -v $voice: $(cat "$WORK/reference.txt")"
    reference="$(heard "$WORK/reference.wav")" || fail "the service itself made no speech with $model/$voice"
    python3 -I -c 'import sys; a, b = float(sys.argv[1]), float(sys.argv[2]); sys.exit(0 if abs(a - b) <= 0.35 * b + 0.5 else 1)' "${result% *}" "${reference% *}" ||
        fail "say -v \"$name\" made ${result% *} s of audio and the service ${reference% *} s for the same sentence"
    pass "say -v \"$name\": ${result% *} s of speech, peak ${result#* } (the service itself: ${reference% *} s)"
    last_name="$name"; last_seconds="${result% *}"
done < "$WORK/chosen.tsv"

# ---- The rate the person chose -----------------------------------------------------------------------
# How macOS hands the rate over is its business; what comes of it is told, not judged, until
# it has been seen on more than one version of the system.
if timed 300 say -v "$last_name" -r 320 -o "$OUT/say-fast.aiff" "$TEXT" > "$WORK/say.txt" 2>&1 && fast="$(heard "$OUT/say-fast.aiff")"; then
    note "say -r 320 with \"$last_name\": ${fast% *} s ($last_seconds s at the usual rate)"
else
    note "say -r 320 with \"$last_name\" made no speech: $(cat "$WORK/say.txt")"
fi

# ---- The end ---------------------------------------------------------------------------------------
diagnose
grep -E "a request for|the service has|voices now" "$OUT/system.txt" | tail -n 12 | cut -c1-220 || true
cli stop --own > "$WORK/stop.txt" 2>&1 || fail "utts stop: $(cat "$WORK/stop.txt")"
wait_until 50 service_gone || fail "the service still runs after utts stop"
launchctl bootout "$DOMAIN/$LABEL" || fail "launchd does not let go of the agent"
rm -f "$AGENT"
pass "the service stopped when asked, and the agent is gone"
echo "the voices passed"
