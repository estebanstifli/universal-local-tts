#!/bin/sh
# The macOS disk image, end to end, on a machine made for the test: the image is mounted, the
# application is copied out of it the way a person drags it to Applications, and the copy is
# used: the command line starts the service of the application and makes speech with it, the
# reader is started the way the Finder starts an application and the way a terminal does, and
# takes commands. Nothing is heard: the reader plays into a device that plays nowhere.
#
#   tests/macos/smoke-package.sh --dmg <file.dmg> --models-dir <folder> [--pictures <folder>] [--play]
#
# --play also has the command line play one sentence through the sound system of the machine,
# and tells how that went: for a machine nobody is listening to.
#
# Everything the programs keep goes to folders of the test, and the service is one of the test's
# own, on a socket of its own: the settings, the models and the service of the person at the
# machine are not touched. One thing of the session cannot be kept out of it: macOS learns of
# an application that is opened, and of the voice extension in it, and may ask that extension
# for its voices. The copy under test has no way to the service from there (the reader, told to
# keep its things elsewhere, gives launchd nothing), so no voices come of it, and the test
# tells macOS to forget the copy when it ends.
#
# The test asks System Events about the reader's windows, which macOS allows to a terminal
# that was given the Accessibility permission (the runners of GitHub Actions have it).
set -eu

DMG=""; MODELS=""; PICTURES=""; PLAY=0
while [ $# -gt 0 ]; do
    case "$1" in
        --dmg) DMG="$2"; shift ;;
        --models-dir) MODELS="$2"; shift ;;
        --pictures) PICTURES="$2"; shift ;;
        --play) PLAY=1 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done
[ "$(uname -s)" = Darwin ] || { echo "this test is for macOS" >&2; exit 2; }
[ -f "$DMG" ] || { echo "pass --dmg <the disk image>" >&2; exit 2; }
[ -d "$MODELS" ] || { echo "pass --models-dir <folder with the voice models>" >&2; exit 2; }
MODELS="$(cd "$MODELS" && pwd -P)"
[ -z "$PICTURES" ] || { mkdir -p "$PICTURES"; PICTURES="$(cd "$PICTURES" && pwd)"; }

APP_NAME="Universal TTS Reader"
pass() { echo "ok: $*"; }
note() { echo "note: $*"; }
fail() { echo "FAILED: $*" >&2; exit 1; }
# The real name of the folder: the programs say where they run from by it.
WORK="$(cd "$(mktemp -d)" && pwd -P)"
VOLUME="$WORK/volume"
APP="$WORK/Applications/$APP_NAME.app"
MACOS="$APP/Contents/MacOS"
mkdir -p "$WORK/Applications" "$WORK/data" "$WORK/run"
chmod 700 "$WORK/run"
MOUNTED=0

# The processes that run a program of the copy under test, which only this test starts.
running() { pgrep -f "^$MACOS/$1" || true; }
cleanup() {
    for program in utts-reader utts-service utts; do
        for pid in $(running "$program"); do kill "$pid" 2>/dev/null || true; done
    done
    [ "$MOUNTED" -eq 0 ] || hdiutil detach "$VOLUME" -force >/dev/null 2>&1 || true
    # What macOS learned of the copy when it was opened.
    pluginkit -r "$APP/Contents/PlugIns/UniversalTTSVoices.appex" >/dev/null 2>&1 || true
    /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -u "$APP" >/dev/null 2>&1 || true
    rm -rf "$WORK"
}
trap cleanup EXIT
# Everything the programs keep, and the service they talk to, are the test's, and what is
# played goes to a device that plays nowhere.
export UTTS_DATA_DIR="$WORK/data" UTTS_ENDPOINT="$WORK/run/service.sock" UTTS_AUDIO_BACKEND=null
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
# A second copy of the reader with a command for the one that runs. Never left running: were
# there no first copy, this one would become it and stay.
tell_reader() { timed 15 "$MACOS/utts-reader" "$@"; }
wait_until() {  # wait_until <tries of 0.2 s> <command...>
    limit="$1"; shift
    tries=0
    until "$@" >/dev/null 2>&1; do
        tries=$((tries + 1))
        [ "$tries" -lt "$limit" ] || return 1
        sleep 0.2
    done
}
plist() { /usr/libexec/PlistBuddy -c "Print :$1" "$APP/Contents/Info.plist"; }

# ---- The image -----------------------------------------------------------------------------------
hdiutil attach -nobrowse -readonly -mountpoint "$VOLUME" "$DMG" >"$WORK/attach.log" 2>&1 || { cat "$WORK/attach.log" >&2; fail "the disk image does not mount"; }
MOUNTED=1
[ -d "$VOLUME/$APP_NAME.app" ] || fail "the image has no $APP_NAME.app: $(ls "$VOLUME")"
[ "$(readlink "$VOLUME/Applications")" = /Applications ] || fail "the image has no link to /Applications"
[ -f "$VOLUME/Licenses/README.txt" ] || fail "the link to the licenses in the image leads nowhere"
codesign --verify --deep --strict "$VOLUME/$APP_NAME.app" 2>"$WORK/codesign.log" || { cat "$WORK/codesign.log" >&2; fail "the signature of the application in the image does not verify"; }
pass "the image mounts and holds the application, signed, with links to /Applications and to the licenses"

ditto "$VOLUME/$APP_NAME.app" "$APP"
hdiutil detach "$VOLUME" >/dev/null 2>&1 || hdiutil detach "$VOLUME" -force >/dev/null 2>&1 || fail "the image does not unmount"
MOUNTED=0
codesign --verify --deep --strict "$APP" 2>"$WORK/codesign.log" || { cat "$WORK/codesign.log" >&2; fail "the signature does not verify after the application was copied out of the image"; }
# The kind of certificate and the team, not the name of its holder.
signature="$(codesign -dvv "$APP" 2>&1 | sed -n 's/^Signature=//p; s/^Authority=\([^:]*\): .*(\([A-Z0-9]*\))$/\1, team \2/p; s/^Authority=//p' | head -n 1)"
pass "copied out of the image, the application still verifies (signature: ${signature:-unknown})"
# What macOS would say of this signature had the image been downloaded: told, not judged here.
note "Gatekeeper on this signature: $(spctl --assess --type execute -v "$APP" 2>&1 | grep -v '^origin=' | tr '\n' ' ')"

# ---- What the application says of itself, and what is in it ----------------------------------------
version="$(plist CFBundleShortVersionString)"
identifier="$(plist CFBundleIdentifier)"
oldest="$(plist LSMinimumSystemVersion)"
[ "$(plist CFBundleExecutable)" = utts-reader ] || fail "the application does not start utts-reader"
[ -n "$version" ] && [ -n "$identifier" ] && [ -n "$oldest" ] || fail "the Info.plist lacks a version, an identifier or the oldest macOS"
[ -f "$APP/Contents/Resources/$(plist CFBundleIconFile).icns" ] || fail "the icon the application names is not in it"
for program in utts-reader utts-service utts utts-voices-relay; do
    [ -x "$MACOS/$program" ] || fail "$program is not in the application"
done
# The extension that gives the voices to macOS, signed into its sandbox, and the two names it
# and the reader know the relay by.
EXTENSION="$APP/Contents/PlugIns/UniversalTTSVoices.appex"
[ -x "$EXTENSION/Contents/MacOS/UniversalTTSVoices" ] || fail "the voice extension is not in the application"
extension_plist() { /usr/libexec/PlistBuddy -c "Print :$1" "$EXTENSION/Contents/Info.plist"; }
[ "$(extension_plist CFBundleIdentifier)" = "$identifier.voices" ] || fail "the extension is not named after the application: $(extension_plist CFBundleIdentifier)"
[ "$(extension_plist NSExtension:NSExtensionPointIdentifier)" = com.apple.AudioUnit ] || fail "the extension does not say it is an audio unit"
# The reader may record a voice: macOS asks the person with the words of its Info.plist, and
# lets a hardened program hear the microphone only with this entitlement.
/usr/libexec/PlistBuddy -c "Print :NSMicrophoneUsageDescription" "$APP/Contents/Info.plist" >/dev/null 2>&1 ||
    fail "the application does not say what it uses the microphone for"
codesign -d --entitlements - --xml "$APP" 2>/dev/null | grep -q "com.apple.security.device.audio-input" ||
    fail "the application is signed without the microphone entitlement"
codesign -d --entitlements - --xml "$EXTENSION" >"$WORK/entitlements.plist" 2>/dev/null || fail "the extension is not signed"
entitlement() { /usr/libexec/PlistBuddy -c "Print :$1" "$WORK/entitlements.plist" 2>/dev/null; }
[ "$(entitlement com.apple.security.app-sandbox)" = true ] || fail "the extension is not signed into a sandbox"
group="$(entitlement com.apple.security.application-groups:0)" || fail "the extension is signed without an application group"
for key in UTTSMachService UTTSMachServiceIfRunning; do
    name="$(plist "$key")"
    [ "$name" = "$(extension_plist "$key")" ] || fail "the reader and the extension do not agree on $key"
    case "$name" in "$group".?*) ;; *) fail "$key is $name, which the sandbox of the group $group does not let the extension reach" ;; esac
done
for item in catalog/models.json docs/openapi.yaml espeak-ng-data.bin audiocpp-build.json licenses/README.txt \
            licenses/espeak-ng/COPYING licenses/qt/LGPL-3.0.txt licenses/qt/README.txt licenses/audio.cpp/LICENSE; do
    [ -f "$MACOS/$item" ] || fail "$item is not where the programs look for it"
done
pass "version $version, identifier $identifier, for macOS $oldest and later (this is macOS $(sw_vers -productVersion) on $(uname -m))"
pass "the voice extension is in it, signed into a sandbox of the group $group"
# This test must leave the session of the user as it found it: the reader under test is told to
# keep its things elsewhere, and so it gives launchd nothing.
AGENT="$HOME/Library/LaunchAgents/$identifier.voices-relay.plist"
AGENT_BEFORE=0; [ ! -e "$AGENT" ] || AGENT_BEFORE=1

# ---- Every library comes from the application or from macOS ---------------------------------------
# dyld names each library as it loads it. With the hardened runtime of a release signature it
# does not, and the check is then left to the application starting at all.
foreign() {  # the libraries of a list that are neither in the application nor a part of macOS
    sed -n 's/^dyld\[[0-9]*\]: <[^>]*> //p' "$1" | grep -v -e "^$APP/" -e '^/usr/lib/' -e '^/System/' || true
}
DYLD_PRINT_LIBRARIES=1 "$MACOS/utts-service" --version >"$WORK/service-version.txt" 2>"$WORK/service-libs.txt" || fail "utts-service --version failed: $(cat "$WORK/service-libs.txt")"
grep -q "$version" "$WORK/service-version.txt" || fail "utts-service --version does not say $version: $(cat "$WORK/service-version.txt")"
if grep -q '^dyld\[' "$WORK/service-libs.txt"; then
    [ -z "$(foreign "$WORK/service-libs.txt")" ] || fail "utts-service loads libraries from outside the application:
$(foreign "$WORK/service-libs.txt")"
    grep -q "$APP/Contents/Frameworks/libaudiocpp" "$WORK/service-libs.txt" || fail "utts-service did not load the engine library of the application"
    pass "utts-service loads the engine library of the application, and nothing from outside it but macOS"
else
    note "dyld does not say what utts-service loads (a hardened signature): not checked"
fi

# ---- The command line and the service ---------------------------------------------------------------
printf '{"model_dirs": ["%s"], "rest_enabled": false}\n' "$MODELS" > "$WORK/data/config.json"
"$MACOS/utts" --version | grep -q "$version" || fail "utts --version does not say $version"
status="$("$MACOS/utts" status --json)" || fail "utts status failed: the service did not start"
echo "$status" | grep -q "\"program_dir\": *\"$MACOS\"" || fail "the service does not run from $MACOS:
$status"
[ -n "$(running utts-service)" ] || fail "no utts-service process runs from the application"
voices="$("$MACOS/utts" voices | grep -c . || true)"
[ "$voices" -ge 3 ] || fail "utts voices lists $voices lines"
pass "utts started the service of the application, which lists $voices lines of voices"

"$MACOS/utts" speak -l en "This sentence is made by the service inside the application." --no-play -o "$WORK/cli.wav" >"$WORK/speak.txt" 2>&1 || fail "utts speak: $(cat "$WORK/speak.txt")"
python3 -I - "$WORK/cli.wav" >"$WORK/wav.txt" 2>&1 <<'PY' || fail "the WAV from utts speak: $(cat "$WORK/wav.txt")"
import struct, sys, wave
with wave.open(sys.argv[1]) as w:
    frames = w.getnframes()
    seconds = frames / w.getframerate()
    samples = struct.unpack('<%dh' % (frames * w.getnchannels()), w.readframes(frames))
peak = max(abs(s) for s in samples)
print('%.2f s at %d Hz, peak %d' % (seconds, w.getframerate(), peak))
sys.exit(0 if 1.5 < seconds < 15.0 and peak > 1000 else 1)
PY
pass "utts speak wrote speech: $(cat "$WORK/wav.txt")"

# Whether the command line plays on this machine: told, and not a reason to fail, because a
# machine without a sound device is a common test machine.
if [ "$PLAY" -eq 1 ]; then
    devices="$(system_profiler SPAudioDataType 2>/dev/null | grep -c 'Output Channels' || true)"
    if timed 90 env -u UTTS_AUDIO_BACKEND "$MACOS/utts" speak -l en "Played through the sound system." --stats >"$WORK/play.txt" 2>&1; then
        note "utts speak played through the sound system of this machine ($devices output devices): $(tr '\n' ' ' < "$WORK/play.txt" | cut -c1-200)"
    else
        note "utts speak could not play on this machine ($devices output devices): $(tr '\n' ' ' < "$WORK/play.txt" | cut -c1-300)"
    fi
fi

# ---- The reader, started the way the Finder starts an application ---------------------------------
open -n --env "UTTS_DATA_DIR=$UTTS_DATA_DIR" --env "UTTS_ENDPOINT=$UTTS_ENDPOINT" --env UTTS_AUDIO_BACKEND=null "$APP" ||
    fail "macOS could not open the application"
reader_runs() { [ -n "$(running utts-reader)" ]; }
wait_until 100 reader_runs || fail "the reader did not start when the application was opened"
pid="$(running utts-reader | head -n 1)"
known="$(osascript -e "tell application \"System Events\" to get {name, bundle identifier} of (first process whose unix id is $pid)" 2>&1)" ||
    fail "System Events does not know the reader: $known"
echo "$known" | grep -q "$identifier" || fail "macOS knows the reader as [$known], not by the identifier $identifier"
windows=""
has_window() {
    windows="$(osascript -e "tell application \"System Events\" to get name of windows of (first process whose unix id is $pid)" 2>/dev/null)"
    [ -n "$windows" ]
}
wait_until 100 has_window || fail "the reader that was opened shows no window"
[ -z "$PICTURES" ] || { sleep 1; screencapture -x "$PICTURES/application.png" || true; }
pass "opened as an application, macOS knows it as [$known] and it shows the window [$windows]"
# A second copy hands its command to the one that runs.
tell_reader --quit || fail "the reader that was opened takes no commands"
reader_gone() { [ -z "$(running utts-reader)" ]; }
wait_until 50 reader_gone || fail "the reader did not quit"
pass "utts-reader --quit ended the copy that was opened"

# ---- The reader, started by its file, with dyld telling what it loads ------------------------------
DYLD_PRINT_LIBRARIES=1 "$MACOS/utts-reader" >"$WORK/reader.log" 2>"$WORK/reader-libs.txt" &
wait_until 100 reader_runs || fail "the reader did not start from its file"
pid="$(running utts-reader | head -n 1)"
wait_until 100 has_window || { tail -n 5 "$WORK/reader-libs.txt" >&2; fail "the reader started from its file shows no window"; }
requests() { "$MACOS/utts" metrics --json 2>/dev/null | tr -d ' \n' | sed -n 's/.*"requests":{[^}]*"total":\([0-9]*\).*/\1/p'; }
before="$(requests)"
[ -n "$before" ] || fail "utts metrics does not say how many requests there were: $("$MACOS/utts" metrics --json 2>&1 | head -n 20)"
printf 'A short text file, read by the copy that is already running.\n' > "$WORK/text.txt"
tell_reader --read-file "$WORK/text.txt" || fail "the second copy could not hand over its command"
spoke() { [ "$(requests)" -gt "$before" ]; }
wait_until 300 spoke || fail "the reader did not ask the service to speak the file"
pass "a second copy made the running reader read a file through the service"
tell_reader --quit || fail "utts-reader --quit failed"
wait_until 50 reader_gone || fail "the reader did not quit"
if grep -q '^dyld\[' "$WORK/reader-libs.txt"; then
    [ -z "$(foreign "$WORK/reader-libs.txt")" ] || fail "utts-reader loads libraries from outside the application:
$(foreign "$WORK/reader-libs.txt")"
    for plugin in platforms/libqcocoa.dylib sqldrivers/libqsqlite.dylib; do
        grep -q "$APP/Contents/PlugIns/$plugin" "$WORK/reader-libs.txt" || fail "the reader did not load $plugin from the application"
    done
    qt="$(sed -n "s|^dyld\[[0-9]*\]: <[^>]*> $APP/Contents/Frameworks/\(Qt[A-Za-z]*\)\.framework/.*|\1|p" "$WORK/reader-libs.txt" | sort -u | tr '\n' ' ')"
    pass "utts-reader loads Qt from the application (${qt% }) with its two plugins, and nothing from outside it but macOS"
else
    note "dyld does not say what utts-reader loads (a hardened signature): not checked"
fi

# ---- The end -------------------------------------------------------------------------------------
"$MACOS/utts" stop --own >"$WORK/stop.txt" 2>&1 || fail "utts stop --own: $(cat "$WORK/stop.txt")"
service_gone() { [ -z "$(running utts-service)" ]; }
wait_until 50 service_gone || fail "the service still runs after utts stop"
[ -f "$WORK/data/config.json" ] || fail "the settings are gone"
[ "$AGENT_BEFORE" -eq 1 ] || [ ! -e "$AGENT" ] || fail "the reader under test gave launchd an agent of the user's session: $AGENT"
codesign --verify --deep --strict "$APP" 2>"$WORK/codesign.log" || { cat "$WORK/codesign.log" >&2; fail "the programs changed the application while they ran: its signature no longer verifies"; }
pass "the service stopped when asked, and the application is as it was: nothing wrote into it"
echo "the package passed"
