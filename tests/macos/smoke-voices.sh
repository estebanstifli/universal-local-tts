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
    [ ! -e "$taken" ] || {
        echo "$taken is already there: somebody uses the program on this machine, and this test is not for it" >&2
        # What is in it, by name: on a machine made for tests it says which earlier step left it.
        [ ! -d "$taken" ] || ls -A "$taken" | sed 's/^/    /' >&2
        exit 2
    }
done
WORK="$(cd "$(mktemp -d)" && pwd -P)"
[ -n "$OUT" ] || OUT="$WORK/out"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"

TAB="$(printf '\t')"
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
    wait "$watchdog" 2>/dev/null || true
    return "$code"
}
wait_seconds() {  # wait_seconds <seconds> <command...>: until the command succeeds, for that long at most
    limit=$(( $(date +%s) + $1 )); shift
    until "$@" >/dev/null 2>&1; do
        [ "$(date +%s)" -lt "$limit" ] || return 1
        sleep 1
    done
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
        echo "---- what the extension and the relay said"
        log show --last 30m --info --style compact --predicate 'subsystem BEGINSWITH "utts.voices"' 2>&1 || true
    } > "$OUT/system.txt" 2>&1
    # And all that the system said of them, for when the above does not explain a failure.
    log show --last 30m --info --style compact \
        --predicate 'process == "UniversalTTSVoices" OR process == "utts-voices-relay" OR (eventMessage CONTAINS[c] "UniversalTTSVoices")' > "$OUT/system-all.txt" 2>&1 || true
}
fail() {
    echo "FAILED: $*" >&2
    diagnose
    tail -n 200 "$OUT/system.txt" >&2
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
LISTINGS=0
system_voices() {
    timed 60 say -v '?' > "$WORK/say-voices.txt" 2>/dev/null || true
    # Kept as the system gave it, the first few times that it has voices of ours.
    if [ "$LISTINGS" -lt 3 ] && grep -q '^UTTS ' "$WORK/say-voices.txt"; then
        LISTINGS=$((LISTINGS + 1))
        cp "$WORK/say-voices.txt" "$OUT/say-voices-$LISTINGS.txt"
    fi
    sed -nE "s/^(UTTS .*[^ ]) +([a-z]{2,3}([_-][A-Za-z0-9_-]+)?) +#.*$/\\1$TAB\\2/p" "$WORK/say-voices.txt"
}
# Which voice of the service each listed voice is: writes "<name in the system><tab><model>
# <tab><voice><tab><language>" for those that are one, and what does not fit, a line each.
match_voices() {  # match_voices <listed> <matched> <problems>
    python3 -I - "$WORK/expected.tsv" "$1" "$2" "$3" <<'PY'
import collections, sys
expected = [line.rstrip('\n').split('\t') for line in open(sys.argv[1], encoding='utf-8')]
shared = collections.Counter(e[0] for e in expected)
listed = [line.rstrip('\n').split('\t') for line in open(sys.argv[2], encoding='utf-8') if '\t' in line]
def same_language(tag, locale, exactly):
    a, b = tag.replace('-', '_').lower(), locale.replace('-', '_').lower()
    return a == b if exactly else a.split('_')[0] == b.split('_')[0]
found, problems, taken = [], [], set()
for name, locale in listed:
    for exactly in (True, False):
        candidates = [e for e in expected if same_language(e[3], locale, exactly) and
                      (name == e[0] if shared[e[0]] == 1 else name.startswith(e[0] + ' ('))]
        if candidates:
            break
    if len(candidates) != 1:
        problems.append('listed, and %d voices of the service could be it: %s (%s)' % (len(candidates), name, locale))
        continue
    taken.add(tuple(candidates[0]))
    found.append([name] + candidates[0][1:])
for e in expected:
    if tuple(e) not in taken:
        problems.append('not listed: %s (%s)' % (e[0], e[3]))
open(sys.argv[3], 'w', encoding='utf-8').write(''.join('\t'.join(f) + '\n' for f in found))
open(sys.argv[4], 'w', encoding='utf-8').write(''.join(line + '\n' for line in problems))
PY
}
has_system_voices() { [ -n "$(system_voices)" ]; }
# How long a sound file is, and how loud: "<seconds> <peak of 32767>"; fails for no speech,
# which is less than 1.5 s of it, or than the seconds given.
heard() {
    afconvert -f WAVE -d LEI16 "$1" "$WORK/heard.wav" >/dev/null 2>&1 || return 1
    python3 -I - "$WORK/heard.wav" "${2:-1.5}" <<'PY'
import struct, sys, wave
with wave.open(sys.argv[1]) as w:
    frames = w.getnframes()
    seconds = frames / w.getframerate()
    samples = struct.unpack('<%dh' % (frames * w.getnchannels()), w.readframes(frames))
peak = max((abs(s) for s in samples), default=0)
print('%.2f %d' % (seconds, peak))
sys.exit(0 if float(sys.argv[2]) < seconds < 40.0 and peak > 1000 else 1)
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
agent_loaded() { [ -f "$AGENT" ] && launchctl print "$DOMAIN/$LABEL" >/dev/null 2>&1; }
wait_until 150 agent_loaded || fail "the reader did not give launchd the program that connects the voices to the service ($AGENT)"
plutil -lint "$AGENT" >/dev/null || fail "the agent the reader wrote is not a valid property list"
[ "$(/usr/libexec/PlistBuddy -c 'Print :ProgramArguments:0' "$AGENT")" = "$MACOS/utts-voices-relay" ] || fail "the agent does not start the relay of the application: $(cat "$AGENT")"
pass "opened for the first time, the reader gave launchd its agent: $(/usr/libexec/PlistBuddy -c 'Print :MachServices' "$AGENT" | tr -d '\n' | tr -s ' ')"

service_runs() { [ -n "$(running utts-service)" ]; }
wait_until 150 service_runs || fail "the reader did not start the service"
models_listed() { cli models --json > "$WORK/models.json" 2>/dev/null; }
wait_until 150 models_listed || fail "the service does not answer"
cli voices --json > "$WORK/voices.json" || fail "the service does not list its voices"
# The voices of the installed models, as the service has them: "<what the name in the system
# begins with><tab><model><tab><voice><tab><language>". A name that several voices of a model
# share has the language after it in the system, which drops voices that are called the same.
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

reader_gone() { [ -z "$(running utts-reader)" ]; }

# ---- Whether macOS found the extension by itself ---------------------------------------------------
known() { pluginkit -m -A -D -i "$EXTENSION_ID" | grep -q "$EXTENSION_ID"; }
if wait_until 150 known; then
    pass "macOS found the extension when the application was opened: $(pluginkit -m -A -D -v -i "$EXTENSION_ID" | tr -s ' \t' ' ' | cut -c1-200)"
    FOUND=itself
else
    note "macOS did not find the extension by itself within 30 s"
    FOUND=no
fi
# What it takes for the voices to be in the system's list: nothing, which is what a person
# does, or else one thing after another that a person would not do, each said, so that it is
# known what was needed.
STARTED="$(date +%s)"
HOW=""
if wait_seconds 90 has_system_voices; then
    HOW="without anything else being done"
else
    note "the voices are not in the system's list 90 s after the application was opened"
    for step in "open the application again" "pluginkit -e use" "pluginkit -a" "lsregister -f -R -trusted"; do
        case "$step" in
            open*)
                timed 15 "$MACOS/utts-reader" --quit || true
                wait_until 50 reader_gone || true
                open "$APP" || true
                ;;
            "pluginkit -e use") pluginkit -e use -i "$EXTENSION_ID" || true ;;
            "pluginkit -a") pluginkit -a "$EXTENSION" || true ;;
            lsregister*) "$LSREGISTER" -f -R -trusted "$APP" || true ;;
        esac
        if wait_seconds 45 has_system_voices; then
            HOW="after: $step"
            break
        fi
        note "the voices are still not in the system's list 45 s after: $step"
    done
    note "pluginkit now says: $(pluginkit -m -A -D -v -i "$EXTENSION_ID" | tr -s ' \t' ' ' | cut -c1-200)"
fi
[ -n "$HOW" ] || fail "the system does not list the voices: $(grep -c . "$WORK/say-voices.txt" || true) voices in all, none of ours"
pass "the voices are in the system's list $(( $(date +%s) - STARTED )) s after macOS knew the extension, $HOW"
# The system makes its list a voice at a time: it is read again until every voice is in it.
all_listed() {
    system_voices > "$WORK/listed.txt"
    match_voices "$WORK/listed.txt" "$WORK/matched.tsv" "$WORK/problems.txt" && [ ! -s "$WORK/problems.txt" ]
}
wait_seconds 60 all_listed || fail "the system's list and the voices of the service are not the same ($(grep -c . "$WORK/listed.txt" || true) listed, $expected in the service):
$(head -n 12 "$WORK/problems.txt")"
listed="$(grep -c . "$WORK/listed.txt" || true)"
[ "$listed" -eq "$expected" ] || fail "say -v '?' lists $listed voices of ours, and the service has $expected"
pass "say -v '?' lists the $expected voices of the service, each under a name of its own: $(cut -f 1 "$WORK/listed.txt" | sed -n '1p;60p;200p' | tr '\n' ';')"

# ---- With nothing of ours running: looking starts nothing, speaking starts the service ------------
timed 15 "$MACOS/utts-reader" --quit || fail "the reader takes no commands"
wait_until 50 reader_gone || fail "the reader did not quit"
cli stop --own > "$WORK/stop.txt" 2>&1 || fail "utts stop: $(cat "$WORK/stop.txt")"
service_gone() { [ -z "$(running utts-service)" ]; }
wait_until 50 service_gone || fail "the service still runs after utts stop"
STOPPED="$(date +%s)"
system_voices > "$WORK/listed-again.txt"
if [ ! -s "$WORK/listed-again.txt" ]; then
    # macOS makes its list again when it is told that the voices changed, and for a moment
    # has none of ours: that is waited for, and told.
    listed_again() { system_voices > "$WORK/listed-again.txt"; [ -s "$WORK/listed-again.txt" ]; }
    wait_seconds 60 listed_again || fail "the voices left the system's list when the service stopped, and did not come back within 60 s"
    note "right after the service stopped the system listed none of the voices; they were back $(( $(date +%s) - STOPPED )) s later"
fi
sleep 8
service_gone || fail "listing the system's voices started the service"
pass "with the service stopped the voices are still listed ($(grep -c . "$WORK/listed-again.txt")), and listing them starts nothing"

# One voice of each installed model, in English where there is one: "<name><tab><model><tab><voice>".
python3 -I - "$WORK/matched.tsv" > "$WORK/chosen.tsv" <<'PY'
import sys
chosen = {}
for line in open(sys.argv[1], encoding='utf-8'):
    name, model, voice, language = line.rstrip('\n').split('\t')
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

# ---- Played, not written to a file --------------------------------------------------------------------
# The same sentence through the sound system of the machine, which is how a voice is used.
# Nobody listens here: what is checked is that it plays to its end, and that this takes the
# time the sentence lasts and not the instant a failure takes.
devices="$(system_profiler SPAudioDataType 2>/dev/null | grep -c 'Output Channels' || true)"
if [ "${devices:-0}" -ge 1 ]; then
    began="$(date +%s)"
    timed 180 say -v "$last_name" "$TEXT" > "$WORK/say.txt" 2>&1 || fail "say -v \"$last_name\" did not play to its end: $(cat "$WORK/say.txt")"
    took=$(( $(date +%s) - began ))
    python3 -I -c 'import sys; sys.exit(0 if float(sys.argv[1]) >= 0.8 * float(sys.argv[2]) - 1 else 1)' "$took" "$last_seconds" ||
        fail "say -v \"$last_name\" came back after $took s, and the sentence lasts $last_seconds s: it was not played"
    pass "say -v \"$last_name\" played the sentence through the sound system of this machine ($devices output devices) in $took s; it lasts $last_seconds s"
else
    note "this machine has no sound output: playing through it was not tried"
fi

# ---- The rate the person chose -----------------------------------------------------------------------
# macOS hands the rate over as a percentage of the voice's own, by a scale of its own (measured
# on macOS 15: say -r 90, 180, 270 and 360 arrive as 40 %, 107 %, 237 % and 366 %). What must
# hold on any version is the direction, and that the audio follows what was asked.
paced() {  # paced <words a minute>: the seconds of the sentence at that rate
    timed 300 say -v "$last_name" -r "$1" -o "$OUT/say-rate-$1.aiff" "$TEXT" > "$WORK/say.txt" 2>&1 || fail "say -r $1 with \"$last_name\" failed: $(cat "$WORK/say.txt")"
    result="$(heard "$OUT/say-rate-$1.aiff" 0.3)" || fail "say -r $1 with \"$last_name\" wrote no speech"
    echo "${result% *}"
}
slow="$(paced 90)"; fast="$(paced 270)"; faster="$(paced 360)"
python3 -I -c 'import sys; usual, slow, fast, faster = map(float, sys.argv[1:]); sys.exit(0 if slow > 1.4 * usual and fast < 0.75 * usual and faster <= fast else 1)' "$last_seconds" "$slow" "$fast" "$faster" ||
    fail "the rate is not followed: $slow s at 90 words a minute, $last_seconds s without a rate, $fast s at 270, $faster s at 360"
pass "the rate is followed with \"$last_name\": $slow s at 90 words a minute, $last_seconds s without a rate, $fast s at 270, $faster s at 360"

# ---- Turned off, and on again ------------------------------------------------------------------------
# What the check box of the settings does, asked from a command line. Off: launchd no longer
# has the relay, and the voices leave the system's list. It stays off when the reader starts
# again. On: they are back.
open_reader() {
    open "$APP" || fail "macOS could not open the application"
    wait_until 150 reader_runs || fail "the reader did not start"
    reader_pid="$(running utts-reader | head -n 1)"
    has_window() { [ -n "$(osascript -e "tell application \"System Events\" to get name of windows of (first process whose unix id is $reader_pid)" 2>/dev/null)" ]; }
    wait_until 150 has_window || fail "the reader shows no window"
}
quit_reader() {
    timed 15 "$MACOS/utts-reader" --quit || fail "the reader takes no commands"
    wait_until 50 reader_gone || fail "the reader did not quit"
}
open_reader
timed 15 "$MACOS/utts-reader" --system-voices off || fail "the reader did not take --system-voices off"
agent_gone() { [ ! -e "$AGENT" ] && ! launchctl print "$DOMAIN/$LABEL" >/dev/null 2>&1; }
wait_until 100 agent_gone || fail "the voices were turned off, and launchd still has the agent"
TURNED="$(date +%s)"
no_system_voices() { [ -z "$(system_voices)" ]; }
wait_seconds 90 no_system_voices || fail "the voices are still in the system's list 90 s after they were turned off"
pass "turned off from the reader, the agent is gone and the voices left the system's list $(( $(date +%s) - TURNED )) s later"
quit_reader
open_reader
sleep 8
agent_gone || fail "the reader turned the voices on again by itself when it was started"
pass "they stay off when the reader is started again"
timed 15 "$MACOS/utts-reader" --system-voices on || fail "the reader did not take --system-voices on"
wait_until 100 agent_loaded || fail "the voices were turned on, and launchd has no agent"
TURNED="$(date +%s)"
wait_seconds 90 all_listed || fail "the voices were turned on again, and the system's list is not that of the service 90 s later ($(grep -c . "$WORK/listed.txt" || true) listed):
$(head -n 12 "$WORK/problems.txt")"
pass "turned on again, the $expected voices were back in the system's list $(( $(date +%s) - TURNED )) s later"
quit_reader

# ---- The end ---------------------------------------------------------------------------------------
diagnose
sed -n '/^---- what the extension/,$p' "$OUT/system.txt" | sed -E 's/^[0-9-]+ ([0-9:.]+) [A-Za-z]+ +([A-Za-z-]+)\[([0-9]+):[0-9a-f]+\] \[[^]]*\]/\1 \2 \3:/' | tail -n 60 | cut -c1-400 || true
cli stop --own > "$WORK/stop.txt" 2>&1 || fail "utts stop: $(cat "$WORK/stop.txt")"
wait_until 50 service_gone || fail "the service still runs after utts stop"
launchctl bootout "$DOMAIN/$LABEL" || fail "launchd does not let go of the agent"
rm -f "$AGENT"
pass "the service stopped when asked, and the agent is gone"
echo "the voices passed"
