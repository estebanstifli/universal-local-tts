#!/bin/sh
# Downloads the Qt 6 libraries that the desktop application is built and packaged with on macOS.
#
#   scripts/install-qt.sh [--version 6.8.3] [--out DIR]
#
# Qt comes from the Qt Project's own download servers through aqtinstall, which checks every
# archive against the checksum those servers publish. aqtinstall is installed at a fixed
# version into a Python environment of its own, so nothing is added to the system's Python.
# Only the qtbase archive is fetched: Core, Gui, Widgets, Sql, Network and the tools the build
# needs. These are the libraries of the Qt Project for macOS 12 and later, for Intel and Apple
# processors alike, which is what an application meant for other people's Macs is made with.
# (Qt from Homebrew also builds the reader, for the Mac it is installed on.)
#
# The result goes to build/tools/qt/<version>/macos; give that folder to CMake:
#
#   CMAKE_PREFIX_PATH="$PWD/build/tools/qt/6.8.3/macos" sh scripts/build.sh --desktop
set -eu

REPO="$(cd "$(dirname "$0")/.." && pwd)"
VERSION=6.8.3
AQT_VERSION=3.3.0
OUT="$REPO/build/tools/qt"
while [ $# -gt 0 ]; do
    case "$1" in
        --version) VERSION="$2"; shift ;;
        --out) OUT="$2"; shift ;;
        -h|--help) sed -n '2,17p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
    shift
done
[ "$(uname -s)" = Darwin ] || { echo "install-qt.sh is for macOS; Linux uses the Qt of the system, Windows has install-qt.ps1" >&2; exit 1; }
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
QT="$OUT/$VERSION/macos"

if [ -d "$QT/lib/QtWidgets.framework" ]; then
    echo "Qt $VERSION is already in $QT"
    exit 0
fi
command -v python3 >/dev/null 2>&1 || { echo "Python 3 is needed to download Qt (python3 was not found)." >&2; exit 1; }

VENV="$REPO/build/tools/aqt-venv"
[ -x "$VENV/bin/python" ] || python3 -m venv "$VENV"
"$VENV/bin/python" -m pip install --quiet --disable-pip-version-check "aqtinstall==$AQT_VERSION"

# aqtinstall writes its log into the directory it is run from: keep that out of the sources.
(cd "$VENV" && "$VENV/bin/python" -m aqt install-qt mac desktop "$VERSION" clang_64 --outputdir "$OUT" --archives qtbase)
[ -d "$QT/lib/QtWidgets.framework" ] || { echo "Qt was downloaded, but $QT is not where it was expected." >&2; exit 1; }
echo "Qt $VERSION is in $QT"
