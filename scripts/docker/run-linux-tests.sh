#!/bin/sh
# Builds and tests the Linux side of the project in a container, from any machine with Docker:
# the engine library, the programs, their tests (the reader's in a virtual desktop), the Debian
# package, and the package installed, used and removed. Nothing is heard and no window is seen.
#
#   scripts/docker/run-linux-tests.sh --audiocpp-source <audio.cpp checkout> --models-dir <folder>
#                                     [--cpu-arch portable|avx2|native|baseline] [--backend vulkan|cpu]
#                                     [--no-package] [--fresh]
#
# The two folders and this repository are mounted read-only; everything that is built stays in
# a Docker volume (utts-linux-work), so a second run only builds what changed. --fresh empties
# the volume first. The package is left in build/linux/ of the repository.
#
# The models folder must hold the default model of the catalog (scripts/fetch_model.py).
set -eu

REPO="$(cd "$(dirname "$0")/../.." && pwd)"
SOURCE=""; MODELS=""; CPU_ARCH=portable; BACKEND=vulkan; PACKAGE=1; FRESH=0
while [ $# -gt 0 ]; do
    case "$1" in
        --audiocpp-source) SOURCE="$2"; shift ;;
        --models-dir) MODELS="$2"; shift ;;
        --cpu-arch) CPU_ARCH="$2"; shift ;;
        --backend) BACKEND="$2"; shift ;;
        --no-package) PACKAGE=0 ;;
        --fresh) FRESH=1 ;;
        -h|--help) sed -n '2,15p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
    shift
done
[ -d "$SOURCE" ] || { echo "pass --audiocpp-source <audio.cpp checkout>" >&2; exit 2; }
[ -d "$MODELS" ] || { echo "pass --models-dir <folder with the voice models>" >&2; exit 2; }

# Docker on Windows wants Windows paths, and Git Bash must not rewrite the ones of the container.
export MSYS_NO_PATHCONV=1
host_path() { (cd "$1" && { pwd -W 2>/dev/null || pwd; }); }
REPO_H="$(host_path "$REPO")"; SOURCE_H="$(host_path "$SOURCE")"; MODELS_H="$(host_path "$MODELS")"
IMAGE=utts-linux-test
VOLUME=utts-linux-work

docker build -q -t "$IMAGE" -f "$REPO_H/scripts/docker/linux-test.Dockerfile" "$REPO_H/scripts/docker" >/dev/null
[ "$FRESH" -eq 0 ] || docker volume rm -f "$VOLUME" >/dev/null
# docker run with the folders every step needs.
in_container() {
    docker run --rm -v "$REPO_H:/src:ro" -v "$SOURCE_H:/audiocpp:ro" -v "$MODELS_H:/models:ro" -v "$VOLUME:/home/tester/work" "$@"
}

# ---- As an ordinary user: build and test ---------------------------------------------------------
in_container -e CPU_ARCH="$CPU_ARCH" -e BACKEND="$BACKEND" -e PACKAGE="$PACKAGE" "$IMAGE" sh -c '
    set -eu
    work=/home/tester/work
    # A copy of the source: the repository is read-only here, and the build folders of the host are not ours.
    mkdir -p "$work/src"
    tar -C /src --exclude=./build --exclude=./references --exclude=./.git -cf - . | tar -C "$work/src" -xf -
    cd "$work/src"
    git config --global --add safe.directory /audiocpp
    commit="$(git -C /audiocpp rev-parse HEAD)"
    engine="$work/engine-$CPU_ARCH-$BACKEND"
    families="$(python3 scripts/audiocpp_targets.py --source /audiocpp --task tts | head -n 1)"
    # Built again when the commit is another one, and when the families the build takes are.
    if ! grep -q "\"commit\": \"$commit\"" "$engine/bin/audiocpp-build.json" 2>/dev/null ||
       [ "$(cat "$engine/families" 2>/dev/null)" != "$families" ]; then
        echo "== building the engine library ($CPU_ARCH, $BACKEND) from audio.cpp $commit"
        sh scripts/build-audiocpp.sh --source /audiocpp --cpu-arch "$CPU_ARCH" --backend "$BACKEND" --out "$engine" --build-dir "$engine-build" >"$work/engine.log" 2>&1 \
            || { tail -40 "$work/engine.log"; exit 1; }
        printf "%s\n" "$families" > "$engine/families"
    fi
    echo "== building and testing"
    sh scripts/build.sh --build-dir "$work/build-$CPU_ARCH-$BACKEND" --desktop --test --audiocpp-root "$engine" --models-dir /models
    if [ "$PACKAGE" = 1 ]; then
        echo "== packaging"
        allow=""; [ "$CPU_ARCH" != native ] || allow=--allow-native-engine
        rm -rf "$work/package"
        sh scripts/package-linux.sh --build-dir "$work/build-$CPU_ARCH-$BACKEND" --out "$work/package" $allow
    fi
'
[ "$PACKAGE" -eq 1 ] || exit 0

# ---- As root, in a container that is thrown away: the package ------------------------------------
# (SYS_PTRACE: so that root may see which file another user's process runs, as it can on a real system.)
in_container -u root --cap-add SYS_PTRACE "$IMAGE" sh -c '
    set -eu
    cp /home/tester/work/package/*.deb /tmp/
    echo "== lintian (for information)"
    lintian /tmp/*.deb 2>&1 | grep -v "root privileges" || true
    echo "== the package, installed, used and removed"
    sh /src/tests/linux/smoke-package.sh --deb /tmp/*.deb --models-dir /models --user tester
'
mkdir -p "$REPO/build/linux"
in_container -u root -v "$REPO_H/build/linux:/out" "$IMAGE" sh -c 'cp /home/tester/work/package/*.deb /out/'
echo "the package is in build/linux:"
ls "$REPO/build/linux"/*.deb
