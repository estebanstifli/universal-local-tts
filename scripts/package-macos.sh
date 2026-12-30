#!/bin/sh
# Builds the macOS application of Universal Local TTS, and the disk image it is given out in,
# from a finished build.
#
#   scripts/package-macos.sh --build-dir build/release [--out DIR] [--qt-dir DIR]
#                            [--bundle-id ID] [--app-group ID] [--identity NAME]
#                            [--allow-native-engine]
#
# The build must have the service and the reader (scripts/build.sh --desktop), made with the Qt
# of the Qt Project (scripts/install-qt.sh), and an engine library that runs on other people's
# processors: scripts/build-audiocpp.sh --cpu-arch baseline. --allow-native-engine makes a
# package from an engine built for this machine only, marked as such in its name, to try the
# package and nothing else.
#
# What is made:
#
#   Universal TTS Reader.app
#     Contents/MacOS        utts-reader (what the application starts), utts-service, utts,
#                           utts-voices-relay, and links to what they read next to themselves
#     Contents/Frameworks   the engine library and the Qt frameworks the reader uses
#     Contents/PlugIns      the two Qt plugins the reader loads (Cocoa windows, SQLite), and
#                           UniversalTTSVoices.appex, the extension that gives the voices of
#                           the service to macOS
#     Contents/Resources    the icon, the catalog, the API description, the eSpeak NG data and
#                           the licenses of everything in the package
#   UniversalLocalTTS-<version>-macos-<processor>.dmg
#                           the application, a link to /Applications to drag it to, and a link
#                           to its licenses
#
# The signature. Without --identity everything is signed ad hoc, which is what Apple processors
# ask of any program before they run it and no more than that: it names no one, so macOS warns
# about an application signed this way when it was downloaded, and forgets the permissions given
# to it when the application is replaced by a newer one. --identity takes the name of a
# "Developer ID Application" certificate in the keychain and signs with the hardened runtime
# and a time stamp, which is what Apple's notarization asks for; the notarization itself is not
# done here.
#
# --bundle-id is the identifier macOS knows the application by (permissions and settings of
# the system are kept under it): it must stay the same from one version to the next.
#
# --app-group is the application group the voice extension is signed with. The extension runs
# in a sandbox, and reaches the service through Mach services whose names begin with this
# identifier and no others. For an application signed with a Developer ID it has to begin with
# the Team ID of the certificate and a period ("ABCDE12345.utts"); the default is for the ad
# hoc signature only.
set -eu

REPO="$(cd "$(dirname "$0")/.." && pwd)"
BUILD=""
OUT=""
QT=""
BUNDLE_ID="io.github.estebanstifli.universal-local-tts.reader"
APP_GROUP="group.io.github.estebanstifli.utts"
IDENTITY="-"
ALLOW_NATIVE=0
while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir) BUILD="$2"; shift ;;
        --out) OUT="$2"; shift ;;
        --qt-dir) QT="$2"; shift ;;
        --bundle-id) BUNDLE_ID="$2"; shift ;;
        --app-group) APP_GROUP="$2"; shift ;;
        --identity) IDENTITY="$2"; shift ;;
        --allow-native-engine) ALLOW_NATIVE=1 ;;
        -h|--help) sed -n '2,46p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
    shift
done
die() { echo "package-macos: $*" >&2; exit 1; }
[ "$(uname -s)" = Darwin ] || die "this makes the macOS application, and needs macOS"
[ -n "$BUILD" ] && [ -d "$BUILD/bin" ] || die "pass --build-dir <a finished build>"
BUILD="$(cd "$BUILD" && pwd)"
BIN="$BUILD/bin"
[ -n "$OUT" ] || OUT="$BUILD/package"
for tool in otool install_name_tool lipo codesign hdiutil plutil ditto; do
    command -v "$tool" >/dev/null 2>&1 || die "this needs $tool (the command line tools of Xcode)"
done
for program in utts utts-service utts-reader utts-voices-relay UniversalTTSVoices; do
    [ -x "$BIN/$program" ] || die "$program is not in $BIN: build with scripts/build.sh --desktop"
done
case "$APP_GROUP" in *[!A-Za-z0-9._-]*|""|.*) die "--app-group $APP_GROUP is not the identifier of an application group" ;; esac
MACH_SERVICE="$APP_GROUP.relay"
MACH_SERVICE_IF_RUNNING="$APP_GROUP.relay.running"
[ -f "$BIN/utts-reader.icns" ] || die "utts-reader.icns is not in $BIN: the build of the reader makes it"

VERSION="$(sed -n 's/^CMAKE_PROJECT_VERSION:[A-Z]*=//p' "$BUILD/CMakeCache.txt")"
[ -n "$VERSION" ] || die "cannot read the version from $BUILD/CMakeCache.txt"
ARCH="$(lipo -archs "$BIN/utts-reader")"
case "$ARCH" in arm64|x86_64) ;; *) die "utts-reader is built for [$ARCH]: one processor at a time is packaged" ;; esac
for program in utts utts-service utts-voices-relay UniversalTTSVoices; do
    [ "$(lipo -archs "$BIN/$program")" = "$ARCH" ] || die "$program is not built for $ARCH, as utts-reader is"
done

# The engine: one that other processors can run, and the license notices of the commit it is.
json_value() { sed -n "s/.*\"$1\": *\"\{0,1\}\([^\",}]*\)\"\{0,1\}.*/\1/p" "$BIN/audiocpp-build.json" | head -n 1; }
[ -f "$BIN/audiocpp-build.json" ] || die "audiocpp-build.json is not in $BIN: the engine was not built by scripts/build-audiocpp.sh"
ENGINE_ARCH="$(json_value cpu_arch)"
ENGINE_COMMIT="$(json_value commit)"
NAME_SUFFIX=""
if [ "$ENGINE_ARCH" = native ]; then
    [ "$ALLOW_NATIVE" -eq 1 ] || die "the engine was built with --cpu-arch native, for this machine only. Build it with --cpu-arch baseline, or pass --allow-native-engine for a package that is only for trying."
    NAME_SUFFIX="-native"
fi
NOTICES_COMMIT="$(tr -d ' \r\n' < "$REPO/packaging/licenses/audio.cpp/COMMIT")"
[ "$ENGINE_COMMIT" = "$NOTICES_COMMIT" ] || die "the engine was built from audio.cpp $ENGINE_COMMIT, and the license notices in packaging/licenses/audio.cpp are those of $NOTICES_COMMIT. Bring the notices and their COMMIT file up to date."

# The Qt the reader was built with: the one CMake found, unless another folder is named.
if [ -z "$QT" ]; then
    QT6_DIR="$(sed -n 's/^Qt6_DIR:[A-Z]*=//p' "$BUILD/CMakeCache.txt")"
    [ -n "$QT6_DIR" ] && [ -d "$QT6_DIR/../../.." ] || die "cannot tell which Qt the reader was built with: pass --qt-dir <its folder>"
    QT="$(cd "$QT6_DIR/../../.." && pwd)"
fi
[ -f "$QT/lib/QtCore.framework/Versions/A/QtCore" ] && [ -f "$QT/plugins/platforms/libqcocoa.dylib" ] ||
    die "$QT does not hold Qt as the Qt Project publishes it (lib/QtCore.framework, plugins/platforms). The package is made with those libraries: scripts/install-qt.sh downloads them."
QT_VERSION="$(otool -L "$QT/lib/QtCore.framework/Versions/A/QtCore" | sed -n 's/.*QtCore\.framework.*current version \([0-9.]*\)).*/\1/p' | head -n 1)"
[ -n "$QT_VERSION" ] || die "cannot read the version of Qt from $QT/lib/QtCore.framework"
grep -qwF "Qt $QT_VERSION" "$REPO/packaging/macos/qt-notice.txt" ||
    die "the reader was built with Qt $QT_VERSION, and the notice in packaging/macos/qt-notice.txt names another version. Bring the notice up to date."
QT_CONTENTS="$QT/sbom/qtbase-$QT_VERSION.spdx"
[ -f "$QT_CONTENTS" ] || die "Qt's list of the third-party code in its libraries, sbom/qtbase-$QT_VERSION.spdx, is not in $QT"

STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
APP_NAME="Universal TTS Reader"
ROOT="$STAGE/image"
APP="$ROOT/$APP_NAME.app"
CONTENTS="$APP/Contents"
EXTENSION="$CONTENTS/PlugIns/UniversalTTSVoices.appex"
mkdir -p "$CONTENTS/MacOS" "$CONTENTS/Frameworks" "$CONTENTS/PlugIns/platforms" "$CONTENTS/PlugIns/sqldrivers" "$CONTENTS/Resources" \
         "$EXTENSION/Contents/MacOS"

# The folders a program looks in for the libraries it names with @rpath.
rpaths() {
    otool -l "$1" | awk '$1 == "cmd" && $2 == "LC_RPATH" { wanted = 1 }
        wanted && $1 == "path" { sub(/^ *path /, ""); sub(/ \(offset [0-9]+\)$/, ""); print; wanted = 0 }'
}
# The libraries a file asks for, and for a library its own name among them. (The lines that
# name the file itself, one for each processor it is for, are not indented.)
dependencies() { otool -L "$1" | sed -n 's/^[[:space:]]\{1,\}\(.*\) (compatibility version.*$/\1/p'; }

# ---- The programs ------------------------------------------------------------------------------
install -m 755 "$BIN/UniversalTTSVoices" "$EXTENSION/Contents/MacOS/UniversalTTSVoices"
for program in utts-reader utts-service utts utts-voices-relay; do install -m 755 "$BIN/$program" "$CONTENTS/MacOS/$program"; done
for program in "$CONTENTS/MacOS/utts-reader" "$CONTENTS/MacOS/utts-service" "$CONTENTS/MacOS/utts" "$CONTENTS/MacOS/utts-voices-relay" \
               "$EXTENSION/Contents/MacOS/UniversalTTSVoices"; do
    # A folder of the machine that built the program is of no use on another one.
    rpaths "$program" > "$STAGE/rpaths.txt"
    while IFS= read -r path; do
        case "$path" in /*) install_name_tool -delete_rpath "$path" "$program" ;; esac
    done < "$STAGE/rpaths.txt"
done
rpaths "$CONTENTS/MacOS/utts-reader" | grep -qx '@executable_path/../Frameworks' ||
    install_name_tool -add_rpath '@executable_path/../Frameworks' "$CONTENTS/MacOS/utts-reader"
rpaths "$CONTENTS/MacOS/utts-service" | grep -qx '@executable_path/../Frameworks' ||
    die "utts-service does not look for the engine library in the Frameworks folder of an application"

# The engine library, under the name the service asks for.
ENGINE_LIB="$(dependencies "$BIN/utts-service" | sed -n 's|^@rpath/\(libaudiocpp[^/]*\)$|\1|p' | head -n 1)"
[ -n "$ENGINE_LIB" ] && [ -f "$BIN/$ENGINE_LIB" ] || die "the engine library the service asks for is not in $BIN (it is expected by an @rpath name)"
cp -L "$BIN/$ENGINE_LIB" "$CONTENTS/Frameworks/$ENGINE_LIB"
chmod 644 "$CONTENTS/Frameworks/$ENGINE_LIB"

# What the programs read. They look for it next to themselves, and the folder of the programs
# of an application is for programs only: the files are in Resources, and links lead to them.
install -m 644 "$BIN/espeak-ng-data.bin" "$BIN/audiocpp-build.json" "$BIN/utts-reader.icns" "$CONTENTS/Resources/"
mkdir -p "$CONTENTS/Resources/catalog" "$CONTENTS/Resources/docs"
install -m 644 "$BIN/catalog/models.json" "$CONTENTS/Resources/catalog/"
install -m 644 "$BIN/docs/openapi.yaml" "$CONTENTS/Resources/docs/"
# The recordings that the models which clone a voice speak with until the user adds their own.
[ -f "$BIN/voices/prompt_text" ] || die "the voices folder, with its recordings and their words, is not in $BIN"
mkdir -p "$CONTENTS/Resources/voices"
for file in "$BIN"/voices/*.wav "$BIN"/voices/*.json "$BIN/voices/prompt_text"; do
    install -m 644 "$file" "$CONTENTS/Resources/voices/"
done

# ---- Qt ----------------------------------------------------------------------------------------
# The two plugins the reader loads, and every Qt framework that the reader, the plugins or
# another of these frameworks asks for. The frameworks of the Qt Project name each other with
# @rpath, which the reader resolves to the Frameworks folder.
cp "$QT/plugins/platforms/libqcocoa.dylib" "$CONTENTS/PlugIns/platforms/"
cp "$QT/plugins/sqldrivers/libqsqlite.dylib" "$CONTENTS/PlugIns/sqldrivers/"
printf '%s\n' "$CONTENTS/MacOS/utts-reader" "$CONTENTS/PlugIns/platforms/libqcocoa.dylib" \
    "$CONTENTS/PlugIns/sqldrivers/libqsqlite.dylib" > "$STAGE/to-read.txt"
: > "$STAGE/frameworks.txt"
while [ -s "$STAGE/to-read.txt" ]; do
    file="$(head -n 1 "$STAGE/to-read.txt")"
    tail -n +2 "$STAGE/to-read.txt" > "$STAGE/to-read.next"
    mv "$STAGE/to-read.next" "$STAGE/to-read.txt"
    dependencies "$file" > "$STAGE/deps.txt"
    while IFS= read -r dependency; do
        case "$dependency" in
            @rpath/Qt*.framework/*)
                framework="${dependency#@rpath/}"
                framework="${framework%%.framework/*}"
                grep -qx "$framework" "$STAGE/frameworks.txt" && continue
                [ -d "$QT/lib/$framework.framework" ] || die "$file asks for $framework.framework, which is not in $QT/lib"
                ditto "$QT/lib/$framework.framework" "$CONTENTS/Frameworks/$framework.framework"
                # The headers are for building programs, not for running them.
                rm -rf "$CONTENTS/Frameworks/$framework.framework/Headers" "$CONTENTS/Frameworks/$framework.framework/Versions/A/Headers"
                echo "$framework" >> "$STAGE/frameworks.txt"
                echo "$CONTENTS/Frameworks/$framework.framework/Versions/A/$framework" >> "$STAGE/to-read.txt"
                ;;
            *Qt*.framework/*)
                die "$file names $dependency without @rpath: this is not Qt as the Qt Project publishes it. scripts/install-qt.sh downloads that one."
                ;;
        esac
    done < "$STAGE/deps.txt"
done
[ -s "$STAGE/frameworks.txt" ] || die "utts-reader asks for no Qt framework"
# Qt looks for its plugins in the application, and nowhere on the machine it was built on.
printf '[Paths]\nPlugins = PlugIns\n' > "$CONTENTS/Resources/qt.conf"

# Every file of the application that holds a program or a library.
{
    for program in utts-reader utts-service utts utts-voices-relay; do echo "$CONTENTS/MacOS/$program"; done
    echo "$EXTENSION/Contents/MacOS/UniversalTTSVoices"
    echo "$CONTENTS/Frameworks/$ENGINE_LIB"
    while IFS= read -r framework; do echo "$CONTENTS/Frameworks/$framework.framework/Versions/A/$framework"; done < "$STAGE/frameworks.txt"
    echo "$CONTENTS/PlugIns/platforms/libqcocoa.dylib"
    echo "$CONTENTS/PlugIns/sqldrivers/libqsqlite.dylib"
} > "$STAGE/code.txt"

# Qt's libraries are for Intel and Apple processors at once: the part for the processor the
# programs were built for is what goes in the package.
while IFS= read -r file; do
    case " $(lipo -archs "$file") " in
        " $ARCH ") ;;
        *" $ARCH "*) lipo "$file" -thin "$ARCH" -output "$file.thin" && mv "$file.thin" "$file" ;;
        *) die "$file has no part for $ARCH" ;;
    esac
done < "$STAGE/code.txt"

# Nothing asks for a library that is not in the application or a part of macOS.
problems=""
while IFS= read -r file; do
    dependencies "$file" > "$STAGE/deps.txt"
    while IFS= read -r dependency; do
        case "$dependency" in
            /usr/lib/*|/System/Library/*) continue ;;
            @rpath/*) [ -e "$CONTENTS/Frameworks/${dependency#@rpath/}" ] && continue ;;
            @executable_path/*) [ -e "$CONTENTS/MacOS/${dependency#@executable_path/}" ] && continue ;;
            @loader_path/*) [ -e "$(dirname "$file")/${dependency#@loader_path/}" ] && continue ;;
        esac
        problems="$problems
  ${file#"$CONTENTS/"} asks for $dependency"
    done < "$STAGE/deps.txt"
done < "$STAGE/code.txt"
[ -z "$problems" ] || die "the application would not find these libraries on another Mac:$problems"

# The oldest macOS all of it runs on: what the application says of itself.
MACOS_MIN="$(while IFS= read -r file; do
    otool -l "$file" | awk '$1 == "cmd" && $2 == "LC_BUILD_VERSION" { wanted = 1 } wanted && $1 == "minos" { print $2; wanted = 0 }'
done < "$STAGE/code.txt" | sort -t . -k 1,1n -k 2,2n -k 3,3n | tail -n 1)"
[ -n "$MACOS_MIN" ] || die "cannot read the oldest macOS the programs were built for"

# ---- The licenses ------------------------------------------------------------------------------
# What the build left for the libraries it compiled in, the ones kept in the repository for
# what the engine library bundles, and Qt's, whose libraries are in this package.
LICENSES="$CONTENTS/Resources/licenses"
cp -R "$BIN/licenses" "$LICENSES"
cp -R "$REPO/packaging/licenses/audio.cpp" "$LICENSES/"
mkdir -p "$LICENSES/qt"
install -m 644 "$REPO/packaging/licenses/qt/LGPL-3.0.txt" "$QT_CONTENTS" "$LICENSES/qt/"
install -m 644 "$REPO/packaging/macos/qt-notice.txt" "$LICENSES/qt/README.txt"
install -m 644 "$REPO/packaging/macos/license-notice.txt" "$LICENSES/README.txt"
for needed in universal-local-tts/LICENSE espeak-ng/COPYING audio.cpp/LICENSE qt/LGPL-3.0.txt lame/COPYING miniaudio/LICENSE \
              cpp-httplib/LICENSE nlohmann-json/LICENSE.MIT; do
    [ -f "$LICENSES/$needed" ] || die "the license notice licenses/$needed is missing from the package"
done
ls "$LICENSES/espeak-ng"/*.tar.gz >/dev/null 2>&1 || die "the source of eSpeak NG is missing from licenses/espeak-ng: the GPL asks for it to go with the program"
find "$LICENSES" -type d -exec chmod 755 {} +
find "$LICENSES" -type f -exec chmod 644 {} +

for item in espeak-ng-data.bin audiocpp-build.json catalog docs licenses voices; do
    ln -s "../Resources/$item" "$CONTENTS/MacOS/$item"
done

# ---- What the application says of itself -------------------------------------------------------
fill_in() {
    sed -e "s|@VERSION@|$VERSION|g" -e "s|@BUNDLE_ID@|$BUNDLE_ID|g" -e "s|@MACOS_MIN@|$MACOS_MIN|g" -e "s|@APP_GROUP@|$APP_GROUP|g" \
        -e "s|@MACH_SERVICE@|$MACH_SERVICE|g" -e "s|@MACH_SERVICE_IF_RUNNING@|$MACH_SERVICE_IF_RUNNING|g" "$1" > "$2"
    plutil -lint "$2" >/dev/null || die "$(basename "$2"), as it was written, is not a valid property list"
}
fill_in "$REPO/packaging/macos/Info.plist.in" "$CONTENTS/Info.plist"
printf 'APPL????' > "$CONTENTS/PkgInfo"
# The extension: a bundle of its own inside the application, with the sandbox it is signed into.
fill_in "$REPO/packaging/macos/voices-Info.plist.in" "$EXTENSION/Contents/Info.plist"
fill_in "$REPO/packaging/macos/voices.entitlements.in" "$STAGE/voices.entitlements"
# As macOS writes such a list itself, without the comments: what reads it when the extension
# is started is stricter than what reads it here.
plutil -convert xml1 "$STAGE/voices.entitlements"
# What the reader itself is signed with: the microphone, for recording a voice.
cp "$REPO/packaging/macos/reader.entitlements" "$STAGE/reader.entitlements"
plutil -lint "$STAGE/reader.entitlements" >/dev/null || die "reader.entitlements is not a valid property list"
plutil -convert xml1 "$STAGE/reader.entitlements"

# ---- The signature -----------------------------------------------------------------------------
# From the inside out: the libraries and the helper programs first, the application last,
# which is when everything in it is recorded in its signature.
sign() {
    if [ "$IDENTITY" = "-" ]; then
        codesign --force --sign - "$@"
    else
        codesign --force --sign "$IDENTITY" --options runtime --timestamp "$@"
    fi
}
sign "$CONTENTS/PlugIns/platforms/libqcocoa.dylib" "$CONTENTS/PlugIns/sqldrivers/libqsqlite.dylib" "$CONTENTS/Frameworks/$ENGINE_LIB"
while IFS= read -r framework; do sign "$CONTENTS/Frameworks/$framework.framework"; done < "$STAGE/frameworks.txt"
sign --identifier "$BUNDLE_ID.service" "$CONTENTS/MacOS/utts-service"
sign --identifier "$BUNDLE_ID.cli" "$CONTENTS/MacOS/utts"
sign --identifier "$BUNDLE_ID.voices-relay" "$CONTENTS/MacOS/utts-voices-relay"
sign --entitlements "$STAGE/voices.entitlements" "$EXTENSION"
sign --entitlements "$STAGE/reader.entitlements" "$APP"
codesign --verify --deep --strict "$APP" || die "the signature of the application does not verify"

# ---- The disk image ----------------------------------------------------------------------------
ln -s /Applications "$ROOT/Applications"
ln -s "$APP_NAME.app/Contents/Resources/licenses" "$ROOT/Licenses"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
DMG="$OUT/UniversalLocalTTS-$VERSION$NAME_SUFFIX-macos-$ARCH.dmg"
rm -f "$DMG"
# hdiutil now and then finds the image it is making busy, on machines that index new disks.
tries=0
until hdiutil create -volname "Universal Local TTS" -srcfolder "$ROOT" -fs HFS+ -format UDZO -ov "$DMG" >"$STAGE/hdiutil.log" 2>&1; do
    tries=$((tries + 1))
    [ "$tries" -lt 4 ] || { cat "$STAGE/hdiutil.log" >&2; die "hdiutil could not make the disk image"; }
    sleep 3
done
[ "$IDENTITY" = "-" ] || codesign --force --sign "$IDENTITY" --timestamp "$DMG"
# The application as it is in the image, to look at and to test without mounting anything.
rm -rf "$OUT/$APP_NAME.app"
ditto "$APP" "$OUT/$APP_NAME.app"

echo "application: $OUT/$APP_NAME.app"
echo "  version $VERSION for $ARCH, macOS $MACOS_MIN and later, Qt $QT_VERSION ($(tr '\n' ' ' < "$STAGE/frameworks.txt" | sed 's/ $//'))"
echo "  identifier $BUNDLE_ID, application group $APP_GROUP, signed $( [ "$IDENTITY" = "-" ] && echo 'ad hoc' || echo 'with a Developer ID' )"
echo "  $(du -sh "$APP" | cut -f1) on the disk"
echo "image: $DMG"
shasum -a 256 "$DMG"
