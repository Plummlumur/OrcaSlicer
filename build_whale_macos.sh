#!/bin/bash
# Builds WHALE for Apple Silicon only (arm64, no universal binary) and packages it as WHALE.app.
#   ./build_whale_macos.sh          dependencies (first run only) and the app
#   ./build_whale_macos.sh -s       the app only, when the dependencies are already built
# Extra arguments go to build_release_macos.sh. The result is build/arm64/WHALE/WHALE.app.
set -e
cd "$(dirname "$0")"

if [ "$(uname -m)" != "arm64" ]; then
    echo "WHALE builds on Apple Silicon only (this Mac is $(uname -m))." >&2
    exit 1
fi

if [ "$1" == "-s" ]; then
    shift
    ./build_release_macos.sh -a arm64 -x -s "$@"
else
    if [ ! -d deps/build/arm64/OrcaSlicer_dep ]; then
        ./build_release_macos.sh -a arm64 -x -d "$@"
    fi
    ./build_release_macos.sh -a arm64 -x -s "$@"
fi

SRC_APP="build/arm64/OrcaSlicer/OrcaSlicer.app"
OUT_DIR="build/arm64/WHALE"
rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR"
cp -pR "$SRC_APP" "$OUT_DIR/WHALE.app"
# The copy keeps every file; an ad-hoc signature makes the renamed bundle launch on this Mac.
codesign --force --deep --sign - "$OUT_DIR/WHALE.app" || echo "Warning: ad-hoc signing failed; the app still runs when built on this Mac." >&2
echo "WHALE.app ($(lipo -archs "$OUT_DIR/WHALE.app/Contents/MacOS/OrcaSlicer")) is in $OUT_DIR"
