#!/bin/sh
# Builds the Debian package of Universal Local TTS from a finished build.
#
#   scripts/package-linux.sh --build-dir build/release [--out DIR] [--allow-native-engine]
#
# The build must have the service and the reader (scripts/build.sh --desktop) and an engine
# library that runs on other people's processors: scripts/build-audiocpp.sh --cpu-arch avx2.
# --allow-native-engine makes a package from an engine built for this machine only, marked as
# such in its version, to try the package and nothing else.
#
# What the package installs:
#
#   /usr/lib/universal-local-tts/        the programs, the engine library and what they read
#   /usr/bin/utts, /usr/bin/utts-reader  links to the two programs a person starts
#   /usr/lib/speech-dispatcher-modules/sd_utts
#                                        a link to the Speech Dispatcher module, where the
#                                        Speech Dispatcher of the system looks for modules
#   /usr/share/applications, /usr/share/icons
#                                        the reader's entry in the desktop's menus
#   /usr/lib/universal-local-tts/licenses  the licenses of everything in the package, and the
#                                        source of eSpeak NG; /usr/share/doc/universal-local-tts
#                                        has the copyright file and a link to them
#
# It needs dpkg-deb and dpkg-shlibdeps (the dpkg-dev package), and it works out the packages
# the programs need from the libraries they are linked with on this system: build on the oldest
# system the package is meant for.
set -eu

REPO="$(cd "$(dirname "$0")/.." && pwd)"
BUILD=""
OUT=""
ALLOW_NATIVE=0
while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir) BUILD="$2"; shift ;;
        --out) OUT="$2"; shift ;;
        --allow-native-engine) ALLOW_NATIVE=1 ;;
        -h|--help) sed -n '2,26p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
    shift
done
die() { echo "package-linux: $*" >&2; exit 1; }
[ -n "$BUILD" ] && [ -d "$BUILD/bin" ] || die "pass --build-dir <a finished build>"
BUILD="$(cd "$BUILD" && pwd)"
BIN="$BUILD/bin"
[ -n "$OUT" ] || OUT="$BUILD/package"
for tool in dpkg-deb dpkg-shlibdeps dpkg-architecture strip; do
    command -v "$tool" >/dev/null 2>&1 || die "this needs $tool (the dpkg-dev and binutils packages)"
done
for program in utts utts-service utts-reader sd_utts; do
    [ -x "$BIN/$program" ] || die "$program is not in $BIN: build with scripts/build.sh --desktop"
done

VERSION="$(sed -n 's/^CMAKE_PROJECT_VERSION:[A-Z]*=//p' "$BUILD/CMakeCache.txt")"
[ -n "$VERSION" ] || die "cannot read the version from $BUILD/CMakeCache.txt"
ARCH="$(dpkg-architecture -qDEB_HOST_ARCH)"

# The engine: one that other processors can run, and the license notices of the commit it is.
json_value() { sed -n "s/.*\"$1\": *\"\{0,1\}\([^\",}]*\)\"\{0,1\}.*/\1/p" "$BIN/audiocpp-build.json" | head -n 1; }
[ -f "$BIN/audiocpp-build.json" ] || die "audiocpp-build.json is not in $BIN: the engine was not built by scripts/build-audiocpp.sh"
ENGINE_ARCH="$(json_value cpu_arch)"
ENGINE_COMMIT="$(json_value commit)"
if [ "$ENGINE_ARCH" = native ]; then
    [ "$ALLOW_NATIVE" -eq 1 ] || die "the engine was built with --cpu-arch native, for this machine only. Build it with --cpu-arch portable, or pass --allow-native-engine for a package that is only for trying."
    VERSION="$VERSION~native"
fi
NOTICES_COMMIT="$(tr -d ' \r\n' < "$REPO/packaging/licenses/audio.cpp/COMMIT")"
[ "$ENGINE_COMMIT" = "$NOTICES_COMMIT" ] || die "the engine was built from audio.cpp $ENGINE_COMMIT, and the license notices in packaging/licenses/audio.cpp are those of $NOTICES_COMMIT. Bring the notices and their COMMIT file up to date."

PACKAGE=universal-local-tts
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
ROOT="$STAGE/root"
APP="$ROOT/usr/lib/$PACKAGE"
DOC="$ROOT/usr/share/doc/$PACKAGE"
mkdir -p "$APP" "$ROOT/usr/bin" "$ROOT/usr/lib/speech-dispatcher-modules" "$ROOT/usr/share/applications" \
         "$ROOT/usr/share/icons/hicolor/scalable/apps" "$DOC" "$ROOT/DEBIAN"

# ---- The programs and what they read, laid out as in the build -------------------------------
for program in utts utts-service utts-reader sd_utts; do
    install -m 755 "$BIN/$program" "$APP/$program"
    strip --strip-unneeded "$APP/$program"
done
# The engine library under the one name the service asks for, and the SDK's library.
ENGINE_LIB="$(readelf -d "$BIN/utts-service" | sed -n 's/.*(NEEDED).*\[\(libaudiocpp[^]]*\)\].*/\1/p')"
[ -n "$ENGINE_LIB" ] && [ -f "$BIN/$ENGINE_LIB" ] || die "the engine library the service asks for is not in $BIN"
install -m 644 "$BIN/$ENGINE_LIB" "$APP/$ENGINE_LIB"
strip --strip-unneeded "$APP/$ENGINE_LIB"
# An engine built with --cpu-arch portable keeps its processor code and its graphics backend in
# libraries of their own, which it looks for beside itself when it starts. The ones it is linked
# with are named in the list of what the package depends on; the graphics backend is not: its
# driver is recommended, and a machine without one does not load that library.
ENGINE_PARTS=""
ENGINE_BACKEND="$(json_value backend)"
if [ "$(json_value plugins)" = true ]; then
    for part in "$BIN"/libggml*.so*; do
        [ -f "$part" ] || continue
        name="$(basename "$part")"
        install -m 644 "$part" "$APP/$name"
        strip --strip-unneeded "$APP/$name"
        case "$name" in
            libggml-cpu-*|libggml.so*|libggml-base.so*) ENGINE_PARTS="$ENGINE_PARTS $APP/$name" ;;
        esac
    done
    ls "$APP"/libggml-cpu-*.so* >/dev/null 2>&1 || die "the engine was built with --cpu-arch portable and its processor libraries (libggml-cpu-*.so) are not in $BIN"
    if [ "$ENGINE_BACKEND" != cpu ]; then
        ls "$APP/libggml-$ENGINE_BACKEND".so* >/dev/null 2>&1 || die "libggml-$ENGINE_BACKEND.so, the backend the engine was built with, is not in $BIN"
    fi
elif [ "$ENGINE_BACKEND" != cpu ]; then
    die "the engine has the $ENGINE_BACKEND backend built into the library, which then needs its driver on every computer. Build it with --cpu-arch portable, where the backend is a library that is simply not loaded without one."
fi
CLIENT_LIB="$(basename "$(readlink -f "$BIN/libutts_client.so")")"
CLIENT_SONAME="$(readelf -d "$BIN/$CLIENT_LIB" | sed -n 's/.*(SONAME).*\[\(.*\)\].*/\1/p')"
install -m 644 "$BIN/$CLIENT_LIB" "$APP/$CLIENT_SONAME"
strip --strip-unneeded "$APP/$CLIENT_SONAME"
readelf -d "$APP/utts-service" | grep -q 'RUNPATH.*\[\$ORIGIN\]' || die "utts-service does not look for the engine library next to itself"
install -m 644 "$BIN/espeak-ng-data.bin" "$BIN/audiocpp-build.json" "$APP/"
mkdir -p "$APP/catalog" "$APP/docs"
install -m 644 "$BIN/catalog/models.json" "$APP/catalog/"
# The recordings that the models which clone a voice speak with until the user adds their own.
[ -f "$BIN/voices/prompt_text" ] || die "the voices folder, with its recordings and their words, is not in $BIN"
mkdir -p "$APP/voices"
for file in "$BIN"/voices/*.wav "$BIN"/voices/*.json "$BIN/voices/prompt_text"; do
    install -m 644 "$file" "$APP/voices/"
done
install -m 644 "$BIN/docs/openapi.yaml" "$APP/docs/"

ln -s "../lib/$PACKAGE/utts" "$ROOT/usr/bin/utts"
ln -s "../lib/$PACKAGE/utts-reader" "$ROOT/usr/bin/utts-reader"
# The module finds the service next to the file this link points to.
ln -s "../$PACKAGE/sd_utts" "$ROOT/usr/lib/speech-dispatcher-modules/sd_utts"

install -m 644 "$REPO/packaging/linux/utts-reader.desktop" "$ROOT/usr/share/applications/utts-reader.desktop"
install -m 644 "$REPO/packaging/linux/utts-reader.svg" "$ROOT/usr/share/icons/hicolor/scalable/apps/utts-reader.svg"

# ---- The licenses ----------------------------------------------------------------------------
# What the build left for the libraries it compiled in, and the ones kept in the repository for
# what the engine library bundles. Qt is the system's here, and is not redistributed.
cp -R "$BIN/licenses" "$APP/licenses"
cp -R "$REPO/packaging/licenses/audio.cpp" "$APP/licenses/"
install -m 644 "$REPO/packaging/linux/license-notice.txt" "$APP/licenses/README.txt"
for needed in universal-local-tts/LICENSE espeak-ng/COPYING audio.cpp/LICENSE lame/COPYING miniaudio/LICENSE \
              cpp-httplib/LICENSE nlohmann-json/LICENSE.MIT; do
    [ -f "$APP/licenses/$needed" ] || die "the license notice licenses/$needed is missing from the package"
done
ls "$APP/licenses/espeak-ng"/*.tar.gz >/dev/null 2>&1 || die "the source of eSpeak NG is missing from licenses/espeak-ng: the GPL asks for it to go with the program"
find "$APP/licenses" -type d -exec chmod 755 {} +
find "$APP/licenses" -type f -exec chmod 644 {} +
# They are next to the programs, which is where the programs say they are, and not under
# /usr/share/doc, which some systems are set up not to install. A link there leads to them.
ln -s "../../../lib/$PACKAGE/licenses" "$DOC/licenses"

cat > "$DOC/copyright" <<COPYRIGHT
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: Universal Local TTS
Source: https://github.com/estebanstifli/universal-local-tts
Comment:
 The programs of this package, taken together, are distributed under the GNU General Public
 License, version 3 or later, because the engine library contains eSpeak NG. The source code of
 Universal Local TTS itself is under the Apache License 2.0. Every component, its license and
 where its source is are in /usr/lib/$PACKAGE/licenses, starting with README.txt.

Files: *
Copyright: 2026 the Universal Local TTS authors
License: Apache-2.0
 On Debian systems the full text of the Apache License 2.0 is in
 /usr/share/common-licenses/Apache-2.0, and it is also in
 /usr/lib/$PACKAGE/licenses/universal-local-tts/LICENSE.
COPYRIGHT
printf '%s (%s) unstable; urgency=low\n\n  * See https://github.com/estebanstifli/universal-local-tts/releases\n\n -- Universal Local TTS <noreply@users.noreply.github.com>  %s\n' \
    "$PACKAGE" "$VERSION" "$(date -R)" | gzip -9n > "$DOC/changelog.gz"

# ---- The packages the programs need ------------------------------------------------------------
# dpkg-shlibdeps reads the libraries each program is linked with and names their packages.
mkdir -p "$STAGE/work/debian"
printf 'Source: %s\n\nPackage: %s\nArchitecture: %s\n' "$PACKAGE" "$PACKAGE" "$ARCH" > "$STAGE/work/debian/control"
DEPENDS="$(cd "$STAGE/work" && dpkg-shlibdeps -O --ignore-missing-info -l"$APP" \
    "$APP/utts" "$APP/utts-service" "$APP/utts-reader" "$APP/sd_utts" "$APP/$ENGINE_LIB" "$APP/$CLIENT_SONAME" $ENGINE_PARTS 2>"$STAGE/shlibdeps.log" \
    | sed -n 's/^shlibs:Depends=//p')" || { cat "$STAGE/shlibdeps.log" >&2; die "dpkg-shlibdeps failed"; }
[ -n "$DEPENDS" ] || { cat "$STAGE/shlibdeps.log" >&2; die "dpkg-shlibdeps named no package"; }
# What no library names: the plugins Qt loads at run time, for X11 windows and for the history.
DEPENDS="$DEPENDS, qt6-qpa-plugins, libqt6sql6-sqlite"
RECOMMENDS="speech-dispatcher, wl-clipboard"
# The Vulkan loader, which the driver of a graphics card plugs into.
if [ -n "$(ls "$APP"/libggml-vulkan.so* 2>/dev/null)" ]; then RECOMMENDS="$RECOMMENDS, libvulkan1"; fi

SIZE="$(du -sk "$ROOT" | cut -f1)"
cat > "$ROOT/DEBIAN/control" <<CONTROL
Package: $PACKAGE
Version: $VERSION
Architecture: $ARCH
Maintainer: Universal Local TTS <noreply@users.noreply.github.com>
Installed-Size: $SIZE
Depends: $DEPENDS
Recommends: $RECOMMENDS
Section: sound
Priority: optional
Homepage: https://github.com/estebanstifli/universal-local-tts
Description: Local neural text to speech for the whole desktop
 Turns neural speech models into a speech service of this computer: nothing is
 sent to any server, and there are no accounts, advertising or usage data.
 .
  * utts-reader reads the selected text, the clipboard and text files aloud,
    from a keyboard shortcut or its window.
  * A Speech Dispatcher module (utts) gives the same voices to screen readers
    and to every program that speaks through Speech Dispatcher.
  * utts is the command line, and the service has a local REST API that is
    compatible with OpenAI's speech endpoint.
 .
 The voice models are not in the package: the one you choose is downloaded
 the first time, from its publisher's repository.
CONTROL
# dpkg does not stop programs: before the files are replaced or removed, the copies that are
# running from this package are ended. They run as the users who started them, so they are found
# by the file each process runs, never by name, and ended by a signal. Nothing they keep is lost
# by that: settings and history are written when they change, and the lock and the socket of a
# reader that ended this way are taken over by the next one.
cat > "$ROOT/DEBIAN/prerm" <<'PRERM'
#!/bin/sh
set -e
# Ends the processes that run one program of the package; says whether there was any.
end_running() {
    found=1
    for exe in /proc/[0-9]*/exe; do
        target="$(readlink "$exe" 2>/dev/null)" || continue
        if [ "$target" = "/usr/lib/universal-local-tts/$1" ]; then
            pid="${exe#/proc/}"
            kill -TERM "${pid%/exe}" 2>/dev/null || true
            found=0
        fi
    done
    return $found
}
# First the programs that use the service, which would start it again; then the service.
clients=1
end_running utts-reader && clients=0
end_running sd_utts && clients=0
[ "$clients" -eq 1 ] || sleep 1
end_running utts-service && sleep 1
exit 0
PRERM
chmod 755 "$ROOT/DEBIAN/prerm"
(cd "$ROOT" && find usr -type f -exec md5sum {} + | sort -k2) > "$ROOT/DEBIAN/md5sums"

mkdir -p "$OUT"
DEB="$OUT/${PACKAGE}_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "$ROOT" "$DEB" >/dev/null
echo "package: $DEB"
echo "depends: $DEPENDS"
sha256sum "$DEB"
