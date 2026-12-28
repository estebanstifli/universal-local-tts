#!/bin/sh
# The reader's shortcut against real applications, in a real desktop session: each application
# is opened, some text is selected in it with the keyboard or the mouse (typed and clicked
# through the X server, as a person's are), the shortcut is pressed, and what the reader took
# is read back from its history.
#
#   tests/linux/check-desktop-apps.sh [--shortcut ctrl+alt+r] [application...]
#
# Run it inside a desktop session where the package is installed, as the user of the session:
# the one scripts/docker/run-linux-desktop.sh starts is made for it. It starts the reader when
# it is not running, opens windows, types and clicks: not for a desktop somebody is working
# in. Applications: mousepad, xterm, xfce4-terminal, libreoffice, firefox; all of the ones that
# are installed when none is named. It needs xdotool and sqlite3.
set -eu

SHORTCUT=ctrl+alt+r
if [ "${1:-}" = "--shortcut" ]; then SHORTCUT="$2"; shift 2; fi
for tool in xdotool sqlite3 utts-reader; do
    command -v "$tool" >/dev/null 2>&1 || { echo "this needs $tool" >&2; exit 2; }
done
[ -n "${DISPLAY:-}" ] || { echo "there is no DISPLAY: run this inside the desktop session" >&2; exit 2; }
[ $# -gt 0 ] || set -- mousepad xterm xfce4-terminal libreoffice firefox

HISTORY="${XDG_DATA_HOME:-$HOME/.local/share}/universal-tts/reader/history.sqlite"
WORK="$(mktemp -d)"
FAILED=0
PIDS=""
cleanup() {
    for pid in $PIDS; do kill "$pid" 2>/dev/null || true; done
    utts-reader --stop >/dev/null 2>&1 || true
    rm -rf "$WORK"
}
trap cleanup EXIT

rows() { if [ -f "$HISTORY" ]; then sqlite3 "$HISTORY" 'select count(*) from entries' 2>/dev/null || echo 0; else echo 0; fi; }
last() { sqlite3 "$HISTORY" "select text from entries where source = 'selection' order by id desc limit 1"; }
# The window of an application, once it is on the screen: the last one whose title matches.
# The titles are read one by one, because xdotool's own search by name does not find a title
# with characters outside Latin-1 in it (Firefox puts a long dash in its titles).
window_of() {
    tries=0
    while :; do
        found=""
        for candidate in $(xdotool search --onlyvisible --name '.' 2>/dev/null || true); do
            if xdotool getwindowname "$candidate" 2>/dev/null | grep -Eq "$1"; then found="$candidate"; fi
        done
        [ -z "$found" ] || { echo "$found"; return 0; }
        tries=$((tries + 1)); [ "$tries" -lt "${2:-100}" ] || return 1
        sleep 0.3
    done
}
# Presses the shortcut and compares what the reader took with what was selected.
check() {  # name, expected text
    before="$(rows)"
    xdotool key "$SHORTCUT"
    tries=0
    until [ "$(rows)" -gt "$before" ]; do
        tries=$((tries + 1))
        if [ "$tries" -ge 50 ]; then
            echo "FAILED: $1: the reader took nothing (the selection the X server has: '$(xclip -o -selection primary 2>/dev/null | head -c 60)')"
            FAILED=1
            return 0
        fi
        sleep 0.2
    done
    got="$(last | tr -s '[:space:]' ' ' | sed 's/^ //; s/ $//')"
    want="$(printf '%s' "$2" | tr -s '[:space:]' ' ' | sed 's/^ //; s/ $//')"
    if [ "$got" = "$want" ]; then echo "ok: $1: the shortcut read the selection ($(printf '%s' "$got" | wc -m) characters)"
    else echo "FAILED: $1: selected '$want', the reader took '$got'"; FAILED=1; fi
    utts-reader --stop >/dev/null 2>&1 || true
    sleep 0.5
}

if ! pgrep -u "$(id -u)" -x utts-reader >/dev/null 2>&1; then
    (utts-reader --minimized >"$WORK/reader.log" 2>&1 &)
    sleep 4
fi
pgrep -u "$(id -u)" -x utts-reader >/dev/null 2>&1 || { echo "the reader does not run" >&2; exit 1; }

SPANISH="Esta frase está en español: señor, año, camión."
STAMP="$(date +%H%M%S)"

for app in "$@"; do
    # A text of its own for each application and each run: a text that is the newest entry of
    # the history already is not added to it again, and would prove nothing.
    TEXT="Universal Local TTS reads this sentence aloud, taken from $app at $STAMP."
    printf '%s\n\n%s\n' "$TEXT" "$SPANISH" > "$WORK/sample.txt"
    case "$app" in
        mousepad|xterm|xfce4-terminal|firefox) command -v "$app" >/dev/null 2>&1 || { echo "note: $app is not installed"; continue; } ;;
        libreoffice) command -v soffice >/dev/null 2>&1 || { echo "note: LibreOffice is not installed"; continue; } ;;
    esac
    case "$app" in
        mousepad)  # GTK 3: everything selected with the keyboard
            mousepad "$WORK/sample.txt" >/dev/null 2>&1 & PIDS="$PIDS $!"
            w="$(window_of 'sample.txt.*Mousepad')" || { echo "FAILED: mousepad: no window"; FAILED=1; continue; }
            xdotool windowactivate --sync "$w"; sleep 0.5
            xdotool key ctrl+a; sleep 0.5
            check "Mousepad (GTK 3)" "$TEXT $SPANISH"
            xdotool windowclose "$w" 2>/dev/null || true ;;
        xterm|xfce4-terminal)  # a terminal: a line selected with three clicks of the mouse
            title="utts-check-$app"
            if [ "$app" = xterm ]; then
                xterm -T "$title" -geometry 100x10+60+420 -e sh -c "printf '%s\n' '$TEXT'; sleep 600" >/dev/null 2>&1 & PIDS="$PIDS $!"
            else
                xfce4-terminal --disable-server --title="$title" --hide-menubar --hide-toolbar --hide-scrollbar --geometry=100x10+60+420 \
                    -x sh -c "printf '%s\n' '$TEXT'; sleep 600" >/dev/null 2>&1 & PIDS="$PIDS $!"
            fi
            w="$(window_of "$title")" || { echo "FAILED: $app: no window"; FAILED=1; continue; }
            xdotool windowactivate --sync "$w"; sleep 0.7
            xdotool mousemove --window "$w" 60 12 click --repeat 3 --delay 80 1; sleep 0.5
            check "$app" "$TEXT"
            xdotool windowclose "$w" 2>/dev/null || true ;;
        libreoffice)  # its own toolkit: a text document, everything selected
            cp "$WORK/sample.txt" "$WORK/letter.txt"
            (cd "$WORK" && soffice --headless --convert-to odt letter.txt >/dev/null 2>&1) || true
            [ -f "$WORK/letter.odt" ] || { echo "FAILED: libreoffice: could not make a document"; FAILED=1; continue; }
            soffice --writer --norestore --nologo --nofirststartwizard "$WORK/letter.odt" >/dev/null 2>&1 & PIDS="$PIDS $!"
            w="$(window_of 'letter.odt.*LibreOffice' 200)" || { echo "FAILED: libreoffice: no window"; FAILED=1; continue; }
            sleep 3
            xdotool key Escape; sleep 0.5      # the tip of the day, when it shows
            w="$(window_of 'letter.odt.*LibreOffice')"
            xdotool windowactivate --sync "$w"; sleep 0.5
            xdotool key ctrl+a; sleep 0.7
            check "LibreOffice Writer" "$TEXT $SPANISH"
            xdotool windowclose "$w" 2>/dev/null || true ;;
        firefox)  # a web page: its text selected
            printf '<!doctype html><meta charset=utf-8><title>utts check page</title><p>%s</p>\n' "$TEXT" > "$WORK/page.html"
            # A profile of its own, without the pages and questions of a first start, which would
            # be in front of the page.
            mkdir -p "$WORK/firefox"
            printf 'user_pref("%s", %s);\n' browser.preonboarding.enabled false termsofuse.bypassNotification true \
                browser.aboutwelcome.enabled false datareporting.policy.dataSubmissionPolicyBypassNotification true \
                browser.shell.checkDefaultBrowser false > "$WORK/firefox/user.js"
            firefox --no-remote --profile "$WORK/firefox" --new-instance "file://$WORK/page.html" >/dev/null 2>&1 & PIDS="$PIDS $!"
            w="$(window_of 'utts check page' 200)" || { echo "FAILED: firefox: no window"; FAILED=1; continue; }
            sleep 3
            xdotool windowactivate --sync "$w"; sleep 0.5
            # A click in the page, so that the keyboard is in it, and everything selected.
            eval "$(xdotool getwindowgeometry --shell "$w")"
            xdotool mousemove $((X + WIDTH / 2)) $((Y + HEIGHT * 3 / 4)) click 1; sleep 0.5
            xdotool key ctrl+a; sleep 0.7
            check "Firefox $(firefox --version 2>/dev/null | sed 's/[^0-9.]*//')" "$TEXT"
            xdotool windowclose "$w" 2>/dev/null || true ;;
        *) echo "unknown application: $app" >&2; exit 2 ;;
    esac
    sleep 1
done
[ "$FAILED" -eq 0 ] && echo "every application that was tried gave its selection" || { echo "some applications failed"; exit 1; }
