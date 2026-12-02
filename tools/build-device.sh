#!/usr/bin/env bash
# Builds the device .deb on an arm64 Linux host with Docker, reached over ssh, and copies it
# back to dist/. Build the image there once, from tools/docker:
#   docker build -t phimtho-build tools/docker
#
#   HOST=user@arm64-host tools/build-device.sh
# HOST, REMOTE and IMAGE can also live in tools/build.env, which git ignores.
set -euo pipefail

SRC="$(cd "$(dirname "$0")/.." && pwd)"
[ -f "$SRC/tools/build.env" ] && . "$SRC/tools/build.env"
HOST="${HOST:?set HOST=user@arm64-host (or put it in tools/build.env)}"
REMOTE="${REMOTE:-phimtho-src}"
IMAGE="${IMAGE:-phimtho-build}"
CONFIG="${CONFIG:-Release}"

echo "==> sync to $HOST:~/$REMOTE"
ssh "$HOST" "mkdir -p $REMOTE"
rsync -a --delete --exclude build/ --exclude .cache/ --exclude .git/ --exclude dist/ \
    --exclude dev/ --exclude .DS_Store --exclude build.env "$SRC/" "$HOST:$REMOTE/"

echo "==> build ($CONFIG) in $IMAGE"
ssh "$HOST" "cd $REMOTE && docker run --rm -u \$(id -u):\$(id -g) -e HOME=/tmp -v \$PWD:/src -w /src $IMAGE sh -ec '
    cmake --preset cp0-native -DCM0_SDK_ROOT=/ >/dev/null
    cmake --build --preset cp0-native-$( [ "$CONFIG" = Release ] && echo rel || echo dbg ) -j4
    rm -rf dist && cpack --config build/cp0-native/CPackConfig.cmake -G DEB -C $CONFIG -B dist >/dev/null
    ls dist/*.deb'"

mkdir -p "$SRC/dist"
rsync -a "$HOST:$REMOTE/dist/*.deb" "$SRC/dist/"
ls -la "$SRC"/dist/*.deb
