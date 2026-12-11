#!/bin/bash
# release-linux.sh: pack the Linux release zip: the executable, the compiler folder and the licences, no game code.
#   ./release-linux.sh [--no-build]
# The player puts their own game files (default.xbe and the rest of the disc, or the .iso) in assets/ and starts
# cmr2005: the first start rebuilds the game's code from that copy into CMR2005.so beside the executable.
set -e
REPO=$(cd "$(dirname "$0")" && pwd)
OUT=$REPO/out/linux
STAGE=$OUT/release
NAME=CMR2005-linux-x86_64

BUILD=1
[ "${1:-}" = "--no-build" ] && BUILD=0
if [ "$BUILD" = 1 ]; then
    "$REPO/build-linux.sh"
fi

for f in "$OUT/cmr2005" "$OUT/libdxcompiler.so" "$OUT/compiler/xbe_recomp" "$OUT/compiler/config/game.toml"; do
    [ -f "$f" ] || { echo "missing $f: run ./build-linux.sh first (libdxcompiler.so: see docs/linux-port.md)" >&2; exit 1; }
done

rm -rf "$STAGE"
mkdir -p "$STAGE/assets"
cp -f "$OUT/cmr2005" "$STAGE/"
cp -f "$OUT/libdxcompiler.so" "$STAGE/"
# the recompiler, the config, the headers and XDK layouts: the first start builds the game's code from the player's
# own files, so none of it is in the zip; work/ holds this build's translation and objects
mkdir -p "$STAGE/compiler"
cp -a "$OUT/compiler/xbe_recomp" "$OUT/compiler/config" "$OUT/compiler/include" "$OUT/compiler/xdk" "$STAGE/compiler/"
cp -f "$REPO/README.md" "$REPO/LICENSE" "$STAGE/"
cp -f "$REPO/sdk/THIRD_PARTY.txt" "$STAGE/"
cp -f "$REPO/sdk/tools/LLVM-LICENSE.txt" "$STAGE/LLVM-LICENSE.txt" 2>/dev/null || true
cp -f "$REPO/sdk/third_party/dxc/LICENSE.txt" "$STAGE/DXC-LICENSE.txt" 2>/dev/null || true

# what the exe and the first build need from the system
cat > "$STAGE/README-linux.txt" <<'EOF'
Colin McRae Rally 2005 (Xbox), native on Linux with Vulkan.

1. Install the SDL3 runtime and clang, for example on Debian or Ubuntu:
       sudo apt install libsdl3-0 clang
2. Put your game files in assets: default.xbe and the rest of the disc, or the disc's .iso.
   Only the US (NTSC) release is supported (default.xbe SHA-1 fea919b18610e640aa0a40e41c566a4a453eaccb).
3. Start ./cmr2005. The first start compiles the game's code for your PC, which takes a while; later starts
   are immediate. Progress goes to the terminal.

F1 or Back+Start opens the settings overlay, Alt+Enter switches windowed and borderless.
Logs are in logs/ beside the executable.
EOF

cd "$OUT"
rm -f "$NAME.zip"
(cd "$STAGE" && zip -q -r "$OUT/$NAME.zip" .)
echo "built $OUT/$NAME.zip ($(du -h "$OUT/$NAME.zip" | cut -f1))"
