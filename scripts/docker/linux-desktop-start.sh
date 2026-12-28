#!/bin/sh
# Inside the desktop container, as root: installs the package that was given, then starts the
# desktop of the ordinary user. See linux-desktop.Dockerfile.
set -eu
[ -n "${VNC_PASSWORD:-}" ] || { echo "VNC_PASSWORD is not set" >&2; exit 2; }
deb="$(ls /pkg/*.deb 2>/dev/null | head -n 1 || true)"
[ -n "$deb" ] || { echo "no package in /pkg" >&2; exit 2; }
dpkg -i "$deb" >/tmp/install.log 2>&1 || { cat /tmp/install.log >&2; exit 1; }

exec runuser -u tester -- env HOME=/home/tester VNC_PASSWORD="$VNC_PASSWORD" sh -c '
    set -eu
    export XDG_RUNTIME_DIR=/tmp/runtime-tester
    mkdir -p "$XDG_RUNTIME_DIR" && chmod 700 "$XDG_RUNTIME_DIR"
    cd "$HOME"
    # The voice models are the ones of the folder that was given: nothing is downloaded.
    mkdir -p .config/universal-tts
    [ -f .config/universal-tts/config.json ] || printf "{\"model_dirs\": [\"/models\"]}\n" > .config/universal-tts/config.json
    # Something to select text in.
    mkdir -p Documents
    printf "Universal Local TTS reads this sentence aloud. Select any part of it and press the shortcut.\n\nEsta frase est\303\241 en espa\303\261ol, para probar otra voz.\n" > Documents/sample.txt
    printf "<!doctype html><meta charset=utf-8><title>Sample page</title><p>This paragraph is on a web page. Select it and press the shortcut.</p>\n" > Documents/sample.html

    mkdir -p .vnc
    printf "%s\n" "$VNC_PASSWORD" | vncpasswd -f > .vnc/passwd
    chmod 600 .vnc/passwd
    # The X server: one that is seen through VNC. Only this machine reaches it: the port is
    # published on 127.0.0.1 by the script that starts the container.
    Xvnc :1 -geometry "${GEOMETRY:-1440x900}" -depth 24 -rfbport 5901 -rfbauth .vnc/passwd -AlwaysShared >/tmp/xvnc.log 2>&1 &
    export DISPLAY=:1
    tries=0
    until xdpyinfo >/dev/null 2>&1; do tries=$((tries + 1)); [ "$tries" -lt 100 ] || { cat /tmp/xvnc.log >&2; exit 1; }; sleep 0.1; done
    websockify --web /usr/share/novnc 6080 localhost:5901 >/tmp/novnc.log 2>&1 &
    # A sound system that plays nowhere: what is spoken can be recorded from utts_null.monitor.
    pulseaudio --start --exit-idle-time=-1 --log-target=file:/tmp/pulse.log
    pactl load-module module-null-sink sink_name=utts_null >/dev/null
    pactl set-default-sink utts_null
    exec dbus-launch --exit-with-session startxfce4
'
