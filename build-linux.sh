#!/bin/bash
# build-linux.sh: the Linux player build of Colin McRae Rally 2005, SDL3 window and Vulkan renderer
#   ./build-linux.sh [--clean] [-j N]
# Game files come from assets/ (default.xbe and the rest of the disc); the recompiler and generated code are kept in
# out/linux/. The game's code becomes CMR2005.so beside the executable, as the release builds it on first start.
set -e
REPO=$(cd "$(dirname "$0")" && pwd)
OUT=$REPO/out/linux
RT=$REPO/sdk/runtime
GEN=$REPO/generated/game
DEPS=$OUT/deps
JOBS=$(nproc)
CLEAN=0
while [ $# -gt 0 ]; do
    case $1 in
        --clean) CLEAN=1 ;;
        -j) shift; JOBS=$1 ;;
        *) echo "usage: $0 [--clean] [-j N]" >&2; exit 2 ;;
    esac
    shift
done
[ "$CLEAN" = 1 ] && rm -rf "$OUT/gen" "$OUT/obj" "$OUT/cmr2005" "$OUT/CMR2005.so" "$OUT/compiler" "$OUT/work"

mkdir -p "$OUT/obj" "$OUT/gen" "$OUT/host" "$OUT/logs"
CXX=${CXX:-clang++}
CC=${CC:-clang}
XD=$REPO/sdk/third_party/xemu-dsp

# ImGui, as the Windows build fetches it
if [ ! -f "$DEPS/imgui/imgui.cpp" ]; then
    mkdir -p "$DEPS"
    git clone --depth 1 --branch v1.91.0 https://github.com/ocornut/imgui.git "$DEPS/imgui"
fi
# 1.91's SDL3 backend predates SDL 3.4's removal of SDL_TRUE/SDL_FALSE
sed -i 's/SDL_CaptureMouse((bd->MouseButtonsDown != 0) ? SDL_TRUE : SDL_FALSE)/SDL_CaptureMouse(bd->MouseButtonsDown != 0)/' \
    "$DEPS/imgui/backends/imgui_impl_sdl3.cpp"

# the recompiler, built once
if [ ! -x "$OUT/tools/xbe_recomp" ]; then
    mkdir -p "$OUT/toolsrc"
    cat > "$OUT/toolsrc/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.25)
project(xbetools LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
include(FetchContent)
set(ZYDIS_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_DOXYGEN OFF CACHE BOOL "" FORCE)
FetchContent_Declare(zydis GIT_REPOSITORY https://github.com/zyantific/zydis.git GIT_TAG v4.1.1 GIT_SHALLOW TRUE)
FetchContent_Declare(tomlplusplus GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git GIT_TAG v3.4.0 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(zydis tomlplusplus)
set(SDK ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk)
file(GLOB RECOMP ${SDK}/tools/recomp/*.cpp)
add_executable(xbe_recomp ${RECOMP})
target_include_directories(xbe_recomp PRIVATE ${SDK}/runtime ${SDK}/tools/recomp)
target_compile_definitions(xbe_recomp PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(xbe_recomp PRIVATE Zydis tomlplusplus::tomlplusplus)
EOF
    cmake -S "$OUT/toolsrc" -B "$OUT/toolsrc/build" -G Ninja -DCMAKE_BUILD_TYPE=Release > "$OUT/tools-build.log" 2>&1
    cmake --build "$OUT/toolsrc/build" -j "$JOBS" >> "$OUT/tools-build.log" 2>&1
    mkdir -p "$OUT/tools" && cp "$OUT/toolsrc/build/xbe_recomp" "$OUT/tools/"
fi

# what a release ships beside the executable: the recompiler, the game's config, the headers and XDK layouts the
# generated code is compiled against. The first start builds CMR2005.so from the player's own game files.
COMP=$OUT/compiler
mkdir -p "$COMP/config" "$COMP/include/cpu" "$COMP/xdk"
# only when it differs: a copied header would look newer than the objects the player's last build made from it
sync() {
    cmp -s "$1" "$2" 2>/dev/null || cp -f "$1" "$2"
}
sync "$OUT/tools/xbe_recomp" "$COMP/xbe_recomp"
sync "$REPO/config/game.toml" "$COMP/config/game.toml"
for header in x86_ops.h x86_context.h; do
    sync "$RT/cpu/$header" "$COMP/include/cpu/$header"
done
for layout in "$REPO"/sdk/xdk/*/layout.toml; do
    build=$(basename "$(dirname "$layout")")
    mkdir -p "$COMP/xdk/$build"
    sync "$layout" "$COMP/xdk/$build/layout.toml"
done

# the game's code from assets/default.xbe, when the config or the xbe changed
if [ ! -f "$GEN/x86_recomp.0.cpp" ] || [ "$REPO/config/game.toml" -nt "$GEN/x86_recomp.0.cpp" ] ||
    [ "$REPO/assets/default.xbe" -nt "$GEN/x86_recomp.0.cpp" ]; then
    (cd "$REPO" && "$OUT/tools/xbe_recomp" config/game.toml --xdk sdk/xdk > "$OUT/recomp.log" 2>&1)
fi

# DXC's shared library, which compiles the renderer's HLSL to SPIR-V: beside the exe at run time
if [ ! -f "$OUT/libdxcompiler.so" ]; then
    for lib in ${DXC_LIB:-} "$REPO/sdk/third_party/dxc/libdxcompiler.so" /usr/lib/libdxcompiler.so \
        /usr/lib/x86_64-linux-gnu/libdxcompiler.so /usr/local/lib/libdxcompiler.so; do
        [ -f "$lib" ] && cp -f "$lib" "$OUT/" && break
    done
fi
[ -f "$OUT/libdxcompiler.so" ] || echo "warning: libdxcompiler.so not found, set DXC_LIB to the DirectX Shader Compiler's" >&2

# the commit this build came from, logged at start and shown in the overlay
BUILD_ID=$(cd "$REPO" && git describe --always --dirty --abbrev=7 2>/dev/null || echo no-git)
mkdir -p "$OUT/host/build_id"
printf '#pragma once\n#define CMR_BUILD_ID "%s"\n' "$BUILD_ID" > "$OUT/host/build_id/build_id.h.tmp"
if ! cmp -s "$OUT/host/build_id/build_id.h.tmp" "$OUT/host/build_id/build_id.h" 2>/dev/null; then
    mv "$OUT/host/build_id/build_id.h.tmp" "$OUT/host/build_id/build_id.h"
else
    rm -f "$OUT/host/build_id/build_id.h.tmp"
fi

# the xbe's SHA-1, which the executable checks the game files against: this build's own release
XBE_SHA=$(sha1sum "$REPO/assets/default.xbe" | cut -d' ' -f1)
printf 'extern const char kImageSha1[] = "%s";\n' "$XBE_SHA" > "$OUT/host/image_sha1.cpp"

BASE="-std=c++20 -march=x86-64-v2 -fno-strict-aliasing -w"
INC="-I$REPO/src -I$RT -I$RT/platform/linux -I$GEN -I$OUT/host/build_id -I$DEPS/imgui -I$REPO/sdk/third_party -I$XD/shim -I$XD -I$XD/interp"
DEFS="-DXBE_RAW_VERTICES=0 -DXBE_RENDER_THREAD=0"
SDL_CFLAGS=$(pkg-config --cflags sdl3)
HOST="$BASE -O2 -g $INC $DEFS $SDL_CFLAGS --embed-dir=$REPO/sdk/third_party/fonts"

# the runtime sources the Linux host replaces: window, settings, splash, game code, disc search, the D3D12 and
# XAudio2 back ends, and the texture pack's Windows imaging
EXCLUDE='/(runtime/app/(main|settings|splash|handover|game_files|game_code|system_info)\.cpp|runtime/audio/xaudio2\.cpp|runtime/gpu/d3d12\.cpp|runtime/gpu/texturedumper\.cpp)$'
SRC=$(ls "$RT"/*/*.cpp | grep -Ev "$EXCLUDE")
SRC="$SRC $(ls "$RT"/app/linux/*.cpp | grep -v menu_stub.cpp) $OUT/host/image_sha1.cpp"
# the hooks over the game's functions replace their bodies: a strong definition in the executable, which the loaded
# code's weak aliases bind to
SRC="$SRC $REPO/src/common/game_info.cpp $REPO/src/common/menu.cpp $REPO/src/game/hooks.cpp"
SRC="$SRC $(ls "$DEPS"/imgui/*.cpp)"
SRC="$SRC $DEPS/imgui/backends/imgui_impl_sdl3.cpp $DEPS/imgui/backends/imgui_impl_vulkan.cpp"
# the game's code becomes CMR2005.so, which the executable loads and whose weak bodies the executable's hooks replace
GEN_SRC=$(ls "$GEN"/x86_recomp.*.cpp "$GEN"/x86_func_mapping.cpp)

cd "$OUT"
for f in $GEN_SRC; do
    o=$OUT/gen/$(basename "${f%.cpp}").o
    [ "$o" -nt "$f" ] && continue
    echo "compile $(basename "$f")"
    $CXX $BASE -O1 -g0 -w -fPIC -I"$RT" -I"$GEN" -c "$f" -o "$o" &
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
done
wait

objs=()
for f in $SRC; do
    o=$OUT/obj/$(echo "${f#/}" | tr / _ | sed 's/\.cpp$/.o/')
    objs+=("$o")
    [ "$o" -nt "$f" ] && [ "$o" -nt "$RT/gpu/vulkan.cpp" ] && [ "$o" -nt "$OUT/host/build_id/build_id.h" ] && continue
    echo "compile ${f#$REPO/}"
    extra=
    case $f in
        *imgui_impl_vulkan.cpp) extra="-DIMGUI_IMPL_VULKAN_NO_PROTOTYPES" ;;
    esac
    $CXX $HOST $extra -c "$f" -o "$o" &
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
done
wait

# the runtime's wrappers call the game's original bodies, which live in CMR2005.so: the executable carries a
# forwarding stub for each such reference and resolves it through the loaded code on first call
STUBS=$OUT/host/import_stubs.cpp
{
    echo '#include <cstdint>'
    echo '#include "cpu/dispatch.h"'
    echo '#include "cpu/x86_ops.h"'
    for s in $(nm -u "$OUT"/obj/*.o | awk '{print $NF}' | grep -E '^__imp__sub_[0-9A-Fa-f]+$' | sort -u); do
        echo "extern \"C\" __attribute__((visibility(\"hidden\"))) void $s(X86Context& ctx, uint8_t* base) {"
        echo "    static X86Func* f = dispatch::Original(\"$s\");"
        echo "    if (!f) x86_trap(ctx, 0, \"$s is not in the game's code\");"
        echo "    f(ctx, base);"
        echo "}"
    done
} > "$STUBS"
$CXX $HOST -c "$STUBS" -o "$OUT/host/import_stubs.o"

echo "link"
# xemu's DSP56300 interpreter and DMA unit, C
XD_OBJS=()
for f in "$XD/interp/dsp_cpu.c" "$XD/dsp_dma.c"; do
    o=$OUT/host/xemu_$(basename "$f" .c).o
    [ "$o" -nt "$f" ] || $CC -O2 -g0 -w -I"$XD/shim" -I"$XD" -I"$XD/interp" -c "$f" -o "$o"
    XD_OBJS+=("$o")
done
# what the shared object imports from the executable, which exports its runtime
$CXX -rdynamic -o "$OUT/cmr2005" "${objs[@]}" "$OUT/host/import_stubs.o" "${XD_OBJS[@]}" $(pkg-config --libs sdl3) -ldl -lpthread

# the game's code, and the stamp that tells the executable it is current
echo "link CMR2005.so"
$CXX -shared -o "$OUT/CMR2005.so" "$OUT/gen"/*.o
mkdir -p "$COMP/work/CMR2005"
printf '%s %s\n' "$(stat -c %s "$OUT/cmr2005")" "$XBE_SHA" > "$COMP/work/CMR2005/built.txt"
echo "built $OUT/cmr2005 and $OUT/CMR2005.so"
