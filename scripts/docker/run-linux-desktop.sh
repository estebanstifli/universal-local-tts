#!/bin/sh
# Starts a Linux desktop in a container, with the Debian package installed in it, to try the
# programs by hand: the reader, its shortcut in real applications, the notification area,
# Speech Dispatcher and Orca. The desktop is seen from this machine only, in a browser:
#
#   scripts/docker/run-linux-desktop.sh --deb <package.deb> --models-dir <folder> [--port 6080] [--stop]
#
# It prints the address and a password made for this run. Nothing is heard: the sound of the
# container goes to a sink that plays nowhere. --stop ends the desktop and removes the container;
# what was done in it is gone with it.
set -eu

REPO="$(cd "$(dirname "$0")/../.." && pwd)"
DEB=""; MODELS=""; PORT=6080; STOP=0
while [ $# -gt 0 ]; do
    case "$1" in
        --deb) DEB="$2"; shift ;;
        --models-dir) MODELS="$2"; shift ;;
        --port) PORT="$2"; shift ;;
        --stop) STOP=1 ;;
        -h|--help) sed -n '2,11p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
    shift
done
NAME=utts-linux-desktop
export MSYS_NO_PATHCONV=1
if [ "$STOP" -eq 1 ]; then
    docker rm -f "$NAME" >/dev/null 2>&1 || true
    echo "the desktop is stopped"
    exit 0
fi
[ -f "$DEB" ] || { echo "pass --deb <the package made by scripts/package-linux.sh>" >&2; exit 2; }
[ -d "$MODELS" ] || { echo "pass --models-dir <folder with the voice models>" >&2; exit 2; }
host_path() { (cd "$1" && { pwd -W 2>/dev/null || pwd; }); }
REPO_H="$(host_path "$REPO")"; MODELS_H="$(host_path "$MODELS")"; DEB_DIR_H="$(host_path "$(dirname "$DEB")")"

docker build -q -t utts-linux-test -f "$REPO_H/scripts/docker/linux-test.Dockerfile" "$REPO_H/scripts/docker" >/dev/null
docker build -q -t utts-linux-desktop -f "$REPO_H/scripts/docker/linux-desktop.Dockerfile" "$REPO_H/scripts/docker" >/dev/null
docker rm -f "$NAME" >/dev/null 2>&1 || true
# A password for this run only. The port is published on this machine's own address, so the
# desktop is not reachable from the network.
PASSWORD="$(od -An -N6 -tx1 /dev/urandom | tr -d ' \n' | cut -c1-8)"
docker run -d --name "$NAME" --shm-size 1g --cap-add SYS_PTRACE -p "127.0.0.1:$PORT:6080" \
    -e VNC_PASSWORD="$PASSWORD" -v "$DEB_DIR_H:/pkg:ro" -v "$MODELS_H:/models:ro" -v "$REPO_H:/src:ro" utts-linux-desktop >/dev/null
echo "the desktop is starting:"
echo "  http://localhost:$PORT/vnc.html?autoconnect=1&resize=scale"
echo "  password: $PASSWORD"
echo "stop it with: sh scripts/docker/run-linux-desktop.sh --stop"
