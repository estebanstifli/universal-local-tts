#!/bin/sh
# The Debian package, end to end, on a machine made for the test: it is installed, the programs
# are used the way a person would use them (the command line speaks through the sound system,
# Speech Dispatcher speaks through the module, the reader starts and takes commands), and it is
# removed again. Nothing is heard: the sound goes to a PulseAudio sink that plays nowhere.
#
#   tests/linux/smoke-package.sh --deb <file.deb> --models-dir <folder> --user <name>
#
# Run it as root, in a container or a virtual machine: it installs and removes a package, and
# it starts and stops the sound system and the Speech Dispatcher of <name>, an ordinary user
# the programs are run as. See scripts/docker/linux-test.Dockerfile. The packages the programs
# need must be installed already (dpkg does not fetch them; apt does: apt install ./file.deb).
# In a container, root must be allowed to see which file another user's process runs, which
# is how the package finds its running programs when it is removed: docker run --cap-add SYS_PTRACE.
set -eu

DEB=""; MODELS=""; USER_NAME=""
while [ $# -gt 0 ]; do
    case "$1" in
        --deb) DEB="$2"; shift ;;
        --models-dir) MODELS="$2"; shift ;;
        --user) USER_NAME="$2"; shift ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done
[ "$(id -u)" = 0 ] || { echo "run this as root, on a machine made for the test" >&2; exit 2; }
[ -f "$DEB" ] || { echo "pass --deb <the package>" >&2; exit 2; }
[ -d "$MODELS" ] || { echo "pass --models-dir <folder with the voice models>" >&2; exit 2; }
id "$USER_NAME" >/dev/null 2>&1 || { echo "pass --user <an ordinary user>" >&2; exit 2; }
HERE="$(cd "$(dirname "$0")" && pwd)"
MODELS="$(cd "$MODELS" && pwd)"
APP=/usr/lib/universal-local-tts

pass() { echo "ok: $*"; }
fail() { echo "FAILED: $*" >&2; exit 1; }
WORK="$(mktemp -d)"
chmod 755 "$WORK"
USER_WORK="$WORK/user"
install -d -o "$USER_NAME" -m 700 "$USER_WORK" "$USER_WORK/runtime" "$USER_WORK/data" "$USER_WORK/config"
# Everything the user's programs keep goes to folders of the test.
as_user() {
    runuser -u "$USER_NAME" -- env HOME="$(getent passwd "$USER_NAME" | cut -d: -f6)" \
        XDG_RUNTIME_DIR="$USER_WORK/runtime" XDG_DATA_HOME="$USER_WORK/data" XDG_CONFIG_HOME="$USER_WORK/config" \
        UTTS_ENDPOINT="utts-package-test-$$" UTTS_AUDIO_BACKEND="${AUDIO_BACKEND:-}" DISPLAY="${DISPLAY:-}" "$@"
}
running() {  # the processes that run a program of the package
    for exe in /proc/[0-9]*/exe; do
        case "$(readlink "$exe" 2>/dev/null || true)" in "$APP/$1"*) echo "$exe" ;; esac
    done
}
cleanup() {
    [ -n "${XVFB:-}" ] && kill "$XVFB" 2>/dev/null || true
    as_user pulseaudio --kill 2>/dev/null || true
    for program in utts-reader utts-service sd_utts; do
        for exe in $(running "$program"); do pid="${exe#/proc/}"; kill "${pid%/exe}" 2>/dev/null || true; done
    done
    rm -rf "$WORK"
}
trap cleanup EXIT

# ---- Install -------------------------------------------------------------------------------------
if dpkg -s universal-local-tts >/dev/null 2>&1; then fail "the package is already installed on this machine"; fi
dpkg -i "$DEB" >"$WORK/install.log" 2>&1 || { cat "$WORK/install.log" >&2; fail "dpkg -i failed"; }
version="$(dpkg-query -W -f='${Version}' universal-local-tts)"
pass "installed universal-local-tts $version"
for path in /usr/bin/utts /usr/bin/utts-reader /usr/lib/speech-dispatcher-modules/sd_utts "$APP/licenses/README.txt" \
            "$APP/licenses/espeak-ng/COPYING" /usr/share/applications/utts-reader.desktop \
            /usr/share/icons/hicolor/scalable/apps/utts-reader.svg /usr/share/doc/universal-local-tts/copyright; do
    [ -e "$path" ] || fail "$path is not there after the installation"
done
if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate /usr/share/applications/utts-reader.desktop || fail "the desktop entry is not valid"
    pass "the desktop entry is valid"
fi
# No program of the package asks for a library the system does not have.
for program in utts utts-service utts-reader sd_utts; do
    missing="$(ldd "$APP/$program" | grep 'not found' || true)"
    [ -z "$missing" ] || fail "$program lacks libraries: $missing"
done
pass "every program finds its libraries"

# ---- The command line and the service, as the user ------------------------------------------------
mkdir -p "$USER_WORK/config/universal-tts"
printf '{"model_dirs": ["%s"], "rest_enabled": false}\n' "$MODELS" > "$USER_WORK/config/universal-tts/config.json"
chown -R "$USER_NAME" "$USER_WORK/config"
as_user utts --version | grep -q "$(echo "$version" | sed 's/~.*//')" || fail "utts --version does not say $version"
status="$(as_user utts status --json)" || fail "utts status failed: the service did not start"
echo "$status" | grep -q "\"program_dir\": *\"$APP\"" || fail "the service does not run from $APP:
$status"
[ -n "$(running utts-service)" ] || fail "no utts-service process runs from $APP"
voices="$(as_user utts voices | grep -c . || true)"
[ "$voices" -ge 3 ] || fail "utts voices lists $voices lines"
pass "utts started the service of the package, which lists $voices lines of voices"

# The command line plays through the sound system: what comes out of it is recorded.
as_user pulseaudio --kill 2>/dev/null || true
as_user pulseaudio --start --exit-idle-time=-1 --log-target=file:"$USER_WORK/pulse.log"
as_user pactl load-module module-null-sink sink_name=utts_pkg >/dev/null
as_user pactl set-default-sink utts_pkg
as_user sh -c "parec -d utts_pkg.monitor --file-format=wav '$USER_WORK/cli.wav' & echo \$! > '$USER_WORK/recorder'; sleep 0.5"
as_user utts speak -l en "This sentence is played by the command line through the sound system." || fail "utts speak failed"
sleep 0.7
kill "$(cat "$USER_WORK/recorder")" 2>/dev/null || true
sleep 0.3
peak="$(sox "$USER_WORK/cli.wav" -n stat 2>&1 | awk '/Maximum amplitude/ {print $3}')"
sound="$(sox "$USER_WORK/cli.wav" -n silence 1 0.05 1% -1 0.05 1% stat 2>&1 | awk '/Length \(seconds\)/ {print $3}')"
awk -v p="$peak" -v s="$sound" 'BEGIN { exit !(p > 0.05 && s > 1.5) }' || fail "utts speak gave $sound s of sound with peak $peak"
pass "utts speak played through PulseAudio: ${sound} s of sound, peak $peak"
as_user utts stop >/dev/null || fail "utts stop failed"
as_user pulseaudio --kill 2>/dev/null || true

# ---- Speech Dispatcher, through the module the package installed ----------------------------------
runuser -u "$USER_NAME" -- sh "$HERE/smoke-speechd.sh" --bin "$APP" --models-dir "$MODELS" --installed \
    || fail "the Speech Dispatcher test failed with the installed module"
pass "Speech Dispatcher speaks through the installed module"

# ---- The reader ----------------------------------------------------------------------------------
if command -v Xvfb >/dev/null 2>&1 && command -v xdotool >/dev/null 2>&1; then
    AUDIO_BACKEND=null
    exec 3>"$WORK/display"
    Xvfb -displayfd 3 -screen 0 1280x800x24 -nolisten tcp >"$WORK/xvfb.log" 2>&1 &
    XVFB=$!
    exec 3>&-
    tries=0
    while [ ! -s "$WORK/display" ]; do tries=$((tries + 1)); [ "$tries" -lt 100 ] || fail "Xvfb did not start"; sleep 0.1; done
    DISPLAY=":$(cat "$WORK/display")"
    as_user sh -c "utts-reader >'$USER_WORK/reader.log' 2>&1 &"
    tries=0
    until as_user xdotool search --name '^Universal TTS Reader' >/dev/null 2>&1; do
        tries=$((tries + 1)); [ "$tries" -lt 150 ] || { cat "$USER_WORK/reader.log" >&2; fail "the reader's window did not appear"; }
        sleep 0.2
    done
    [ -n "$(running utts-reader)" ] || fail "no utts-reader process runs from $APP"
    pass "utts-reader, started by its name, shows its window"
    # A second copy hands its command to the first: a file is read aloud (to the null device).
    printf 'A short text file, read by the copy that is already running.\n' > "$USER_WORK/text.txt"
    chown "$USER_NAME" "$USER_WORK/text.txt"
    as_user utts-reader --read-file "$USER_WORK/text.txt" || fail "the second copy could not hand over its command"
    tries=0
    until as_user utts metrics --json 2>/dev/null | tr -d ' \n' | grep -q '"requests":{[^}]*"total":[1-9]'; do
        tries=$((tries + 1)); [ "$tries" -lt 300 ] || fail "the reader did not ask the service to speak the file"
        sleep 0.2
    done
    pass "a second copy made the running reader read a file through the service"
    as_user utts-reader --quit || fail "utts-reader --quit failed"
    tries=0
    while [ -n "$(running utts-reader)" ]; do tries=$((tries + 1)); [ "$tries" -lt 100 ] || fail "the reader did not quit"; sleep 0.1; done
    pass "utts-reader --quit ended the running copy"
    # A reader that is killed leaves its lock and its socket behind: the next one takes over.
    as_user sh -c "utts-reader --minimized >'$USER_WORK/killed.log' 2>&1 &"
    tries=0
    until [ -n "$(running utts-reader)" ] && as_user utts-reader --stop 2>/dev/null; do
        tries=$((tries + 1)); [ "$tries" -lt 100 ] || fail "the reader did not start a second time"
        sleep 0.2
    done
    for exe in $(running utts-reader); do pid="${exe#/proc/}"; kill -KILL "${pid%/exe}"; done
    sleep 0.5
    [ -z "$(running utts-reader)" ] || fail "the reader survived being killed"
    # Left running for the removal: a reader and its service.
    as_user sh -c "utts-reader --minimized >'$USER_WORK/reader2.log' 2>&1 &"
    sleep 2
    [ -n "$(running utts-reader)" ] || { cat "$USER_WORK/reader2.log" >&2; fail "after a reader was killed, the next one did not stay"; }
    as_user utts-reader --stop || fail "after a reader was killed, the next one does not take commands"
    pass "a reader started after one was killed takes over its lock and its socket"
    as_user utts status >/dev/null || fail "the service is not there before the removal"
else
    echo "note: Xvfb or xdotool is not installed: the reader was not started"
    as_user utts status >/dev/null
fi

# ---- Remove --------------------------------------------------------------------------------------
dpkg -r universal-local-tts >"$WORK/remove.log" 2>&1 || { cat "$WORK/remove.log" >&2; fail "dpkg -r failed"; }
sleep 1
for program in utts-reader utts-service sd_utts; do
    [ -z "$(running "$program")" ] || fail "$program still runs after the package was removed"
done
for path in "$APP" /usr/bin/utts /usr/bin/utts-reader /usr/lib/speech-dispatcher-modules/sd_utts \
            /usr/share/applications/utts-reader.desktop /usr/share/doc/universal-local-tts; do
    [ ! -e "$path" ] && [ ! -L "$path" ] || fail "$path is still there after the removal"
done
[ -f "$USER_WORK/config/universal-tts/config.json" ] || fail "the removal took the user's settings with it"
pass "removed: the programs that were running ended, the files are gone, the user's settings stay"
echo "the package passed"
