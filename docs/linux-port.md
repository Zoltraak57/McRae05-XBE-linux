# Linux port: SDL3 host and Vulkan renderer

Colin McRae Rally 2005 (US Xbox) statically recompiled, running natively on Linux: no Wine, no Proton, no D3D12.
The Windows build is not used any more; the Linux build is the one this port maintains.

## What runs where

| console call | Linux |
|---|---|
| Win32 window, messages, display modes | SDL3 (`sdk/runtime/app/linux/`) |
| Direct3D 8 on Direct3D 12 | Direct3D 8 on **Vulkan** (`sdk/runtime/gpu/vulkan.cpp`) |
| XAudio2 output | SDL3 audio stream (`sdk/runtime/audio/sdl_audio.cpp`) |
| DXC (DXIL, `dxcompiler.dll`) | DXC to SPIR-V (`libdxcompiler.so`, `sdk/runtime/gpu/spirv.cpp`) |
| Win32 shims for portable runtime files | `sdk/runtime/platform/linux/` |
| game code as a `.dll` compiled on first start | `CMR2005.so`, rebuilt from the player's game files by `app/linux/game_code_linux.cpp` |
| settings menu over the game (F1, Back+Start) | same ImGui code, SDL3 events (`src/common/menu.cpp`) |

The kernel, disc and file systems, DSP audio, input (SDL3 controllers), the recompiler and the generated code were
already portable; the headless harness (`sdk/harness`) had proven that before this port started.

## Renderer

The Vulkan backend is adapted from upstream XboxXBE-Recomp's `runtime/gpu/vulkan.cpp`, which is written against the
same `gpu::State` and `gpu::Backend` this repository has. The changes made here:

- **Vulkan 1.2 instead of 1.3.** Intel Gen8 (Haswell/Braswell, `intel_hasvk` on Mesa, and this project's test machine)
  reports 1.2 with `VK_KHR_dynamic_rendering`, `VK_KHR_synchronization2` and `VK_KHR_timeline_semaphore`. The API
  version asked for is 1.2; the two promoted feature structs are chained through their extensions, and the loader
  falls back to the `KHR`/`EXT` names of commands a 1.2 driver does not expose under their core names
  (`vkQueueSubmit2`, `vkCmdBeginRendering`, `vkCmdBindVertexBuffers2`, ...). Vulkan 1.3 drivers expose the same
  extensions, so there is one code path.
- **SDL3 surface.** `SDL_Vulkan_LoadLibrary`, `SDL_Vulkan_GetInstanceExtensions` and `SDL_Vulkan_CreateSurface`
  replace `CreateWindowEx`, `VkWin32SurfaceCreateSurface` and `HWND`.
- **No HDR path.** HDR output was a Windows/DXGI feature; on Linux the compositor handles SDR, so `DetectHdr` and the
  DXGI factory are gone.
- **SPIR-V through `libdxcompiler.so`**, loaded from beside the executable with `dlopen`; the shader arguments are
  upstream's (`-spirv -HV 2018 -fvk-use-dx-position-w -fvk-b/t/s-shift`). Compiled modules are kept in
  `shadercache/` beside the executable, and the driver's `VkPipelineCache` is saved there too, so a shader or
  pipeline a level shows is built once and later runs load it instead of stalling a frame (the same store the
  black-linux port keeps, where building pipelines on a phone was what stuttered).
- **Fork API kept.** The backend keeps this repository's `Copy(src, dst, count, rects, points)` signature (upstream
  added `src_kx`/`src_ky` for its multi-renderer refactor; the fork's d3d8 computes the same scaling internally) and
  has no `Lost()`/`CreateRenderer`; Vulkan is the only renderer.

Depth follows the console: a 24 bit depth target, 0 at the near plane and 1 at the far one, fixed function polygon
offset in the buffer's units and normal compare operators. Upstream's Vulkan backend reversed depth (float target,
mirrored compares, bias in the vertex shader); that is removed here, as this title and its shader fixes were written
for the normal mapping and the D3D12 backend uses it.

Not ported yet, stubbed or absent:

- texture packs and texture dumps (`gpu/texturedumper_linux.cpp` stub, the Windows version is WIC based);
- the SMAA/FXAA pass and sharp 2D (they live in `d3d12.cpp`); brightness and gamma are applied in the final blit,
  so those two overlay settings do change the picture;
- system link (`kernel::xnet` compiles against the POSIX shims but was not tested).

## Game code: first start

The release carries no game code. `compiler/` beside the executable holds `xbe_recomp`, the title's config, and the
headers and XDK layouts the generated code includes. On the first start `PrepareGameCode`:

1. reads the xbe from `assets/` (extracted files or the mounted `.iso`) and translates it into
   `compiler/work/CMR2005/` with `xbe_recomp`;
2. compiles every partition with `clang++` (`-O2 -fPIC`, one job per CPU while memory allows), keeping finished
   objects so a closed window loses only the file in progress;
3. links `CMR2005.so` with `clang++ -shared` and stamps it with the executable's size and the xbe's SHA-1;
4. loads it with `dlopen`; `dispatch` takes the exported tables. The executable exports (`-rdynamic`) its hooks over
   guest functions, and the dynamic linker resolves the shared object's calls to those names to the executable's
   bodies before its own weak ones, exactly as a static link would.

Later starts skip all of it unless the executable or the game files changed. The executable exports its runtime
(`-rdynamic`) for the shared object's calls, and carries a small forwarding stub for each runtime wrapper that calls a
game function's original body (`GUEST_ORIG`).

## Build

```
./build-linux.sh                 # out/linux/cmr2005 and out/linux/CMR2005.so
./build-linux.sh --clean
./release-linux.sh               # CMR2005-linux-x86_64.zip: exe, compiler/, licences, no game code
```

`build-linux.sh` builds `xbe_recomp` once, fills `out/linux/compiler/` (what a release ships), generates
`generated/game/` from `assets/default.xbe`, fetches ImGui 1.91, compiles the runtime with the Linux shims, links the
executable and links the game's code into `CMR2005.so`; the runtime rebuilds that `.so` from the player's own files
when it is missing or stale (`rm out/linux/CMR2005.so` to exercise the first-start path). Dependencies: clang, CMake,
Ninja, SDL3 (`pkg-config sdl3`), toml++, Vulkan loader and headers, `libdxcompiler.so` from the DirectXShaderCompiler
Linux release (`DXC_LIB` or beside the executable), and `clang++` on the PATH for the player's first-start compile.
`assets/` holds the game files and is never committed.

## Status

- Recompiler runs on Linux, game boots headless to the frontend and renders real frames (verified with the harness:
  legal screen, fire intro).
- SDL3 window + Vulkan 1.2 + Wayland swap chain verified on Intel HD 400 / Mesa 26.
- DXC to SPIR-V verified on Linux.
- `out/linux/cmr2005` boots, presents real frames on the Intel HD 400 (Dolby Digital and intro captured from the
  Vulkan renderer), plays audio and runs the game at ~50 fps at 1366x768.
- The settings overlay builds against SDL3 and is compiled in; its keys are F1 and Esc, Alt+Enter for the display mode.
  The main thread takes `app::UiLock()` around SDL's events, as the Windows window procedure does, so ImGui is not
  touched from two threads at once.
- The game's code builds on first start into `CMR2005.so` and the game boots from it: with no `.so` the first start
  translated the xbe, compiled the 65 files two at a time (16 minutes on the 2-core Atom), linked, loaded and ran the
  game with the hooks and the overlay. The stamp makes the next start immediate, and an interrupted compile keeps its
  finished objects.
- The headless harness still builds with `-DXBE_STATIC_GAME_CODE` and the Vulkan-only sources left out.
