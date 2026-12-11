# Colin McRae Rally 2005 - Native Linux Port

An unofficial native Linux port of the original Xbox version of Colin McRae Rally 2005, with extended graphics options
and other enhancements. It renders through Vulkan with an SDL3 window and input, so no Wine or Proton is involved. A PC
version of the game already exists, however it does not feature modern controller support or 64bit support. This port
aims to provide an easily accessible way to enjoy a classic arcade rally game.

It is the Linux fork of [McRae05-XBE-Recomp](https://github.com/projectedan/McRae05-XBE-Recomp), the Windows port, and
was created using the [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp) tool.

> [!NOTE]
> This project does not include any game assets or game code. You must provide the files from your own legally
> acquired copy of the game to install or build. The release carries only the tools; the game's code is compiled for
> your PC from your own files on the first start.

> [!IMPORTANT]
> Only the **US (NTSC) Xbox version** of the game is supported. The European and other releases have a different
> `default.xbe` and will most likely crash; the port warns at start if it finds one. The supported `default.xbe` has
> the SHA-1 `fea919b18610e640aa0a40e41c566a4a453eaccb`. The PC version of the game will not work.

## Installation

- Install the runtime dependencies: the SDL3 library, and clang, which compiles the game for your PC on the first
  start. On Debian and Ubuntu: `sudo apt install libsdl3-0 clang`.
- Put your game files in the `assets` folder beside the executable. This can be an ISO, or the extracted data files
  (`default.xbe` with the game's folders beside it).
- Run `./cmr2005`. The first start recompiles the game from your `default.xbe` and builds it for your PC, with progress
  on the terminal. This takes a while and only happens once; later starts are immediate.
- Recomp settings can be adjusted in `settings.toml` beside the executable.

A release zip carries the executable, `libdxcompiler.so` (the HLSL to SPIR-V compiler), the `compiler` folder and the
licences, but no game code: `CMR2005.so` is built from your own files on the first start.

Compiled shaders and GPU pipelines are kept in `shadercache/` beside the executable. The first time a level shows a
shader that has not been seen yet it is built, which is a short hitch; later runs load it instead.

## Features

### Settings Overlay
Press **F1**, or **Back + Start** on a controller, to open the overlay menu over the game. Changes apply at once and
are saved to `settings.toml`. Esc closes it; Alt+Enter switches windowed and borderless. (The blurred backdrop of the
Windows build is not in the Vulkan renderer yet.)

### Display
- **Display mode** - Fullscreen, borderless or windowed, at any resolution.
- **Frame pacing** - V-Sync (`vsync` in `settings.toml`), or a fixed cap (`fps_cap`). With V-Sync on the display
  paces the picture and a matching cap is left out, so a frame is not shown twice; the game steps its physics once per
  frame.
- **Brightness and gamma** - Adjust the picture from 50% to 150%.
- **Frame counter** - Optional on-screen FPS.

### Graphics
- **Render resolution** - Renders well above the console's 640x480, scaled to your output resolution.
- **Anisotropic filtering** - Up to 16x.
- **Anti-aliasing** - FXAA or SMAA (not in the Vulkan renderer yet).
- **Shader cache** - Compiled shaders and the driver's pipelines are kept in `shadercache/` beside the executable, so
  stutter from compiles only happens the first time each one is seen.
- **Fixes** - Corrected road and track rendering, brightness and gamma, depth of field, the loading screen logo and the
  speedometer's warning lamps.

### Audio
- The game's own audio effects (reverb, engine filtering) run as on the console, on an emulated Xbox audio DSP.
- Output through SDL3; surround folded down to stereo, and the mix levels can be adjusted in `settings.toml`
  (`mix_` keys).

### Controller
Supports Xbox, PlayStation and Switch controllers, with hot plugging and rumble.

### Mods
- **Texture packs** - (not in the Linux build yet.) PNG images in `textures/replacement` beside the executable
  replace the game's textures, at any resolution, and update while the game runs. Dumping the game's own textures is
  also not ported yet.
- **File overrides** - Files in a `mods` folder beside the executable replace the game's files of the same path.

### Miscellaneous
- **Skipped logo** - The "Codemasters presents" screen at start is skipped (the Dolby and Codemasters videos still play).
- **Boot splash** - Not in the Linux build yet.

## Gameplay settings (`settings.toml`)

`settings.toml` lives beside the executable (`out/linux/settings.toml` when building, or next to `cmr2005` in a
release). The overlay (F1) writes it, but it can also be edited by hand; missing keys keep their defaults, so a short
file is enough. Changes apply at the next start.

The overlay's **DISPLAY** and **GRAPHICS** tabs, which is where these settings are changed in the game:

![The settings overlay, DISPLAY tab](docs/images/settings-display.png)

![The settings overlay, GRAPHICS tab](docs/images/settings-graphics.png)

An example for a low-end laptop or an integrated GPU (what the test machine uses):

```toml
display_mode = 'windowed'    # 'fullscreen', 'borderless' or 'windowed'
width = 0                    # 0: the desktop's size
height = 0
vsync = true                 # the display paces the picture
fps_cap = 60                 # 0 unlimited, 1 just under the refresh rate; ignored at or above it when vsync is on
render_percent = 50          # percent of the output height: 50, 67, 75, 100, 125, 150 or 200
anisotropic_filtering = 0    # 0: as the game asks; otherwise 2, 4, 8 or 16
brightness = 100             # 50 to 150
gamma = 100                  # 50 to 150
show_fps = 1                 # 0 off, 1 frames a second, 2 with the frame time
menu_hint = 1                # the reminder of how to open the menu after start
```

A desktop that can render at full resolution:

```toml
display_mode = 'fullscreen'
width = 1920
height = 1080
vsync = true
fps_cap = 0                  # unlimited, let v-sync pace
render_percent = 100
anisotropic_filtering = 16
brightness = 110
gamma = 105
show_fps = 2
```

The stereo mix and co-op host:

```toml
audio_effects = 1            # the game's own DSP effects; 0 uses the hand-written stand-ins
mix_dialogue = 100           # percent of the default level, one per channel
mix_front = 100
mix_centre = 100
mix_back = 100
mix_sub = 100
mix_sub_hz = 0               # where the sub channel's low pass starts, 0 keeps its whole range
join_ip = ''                 # system link: a host beyond the LAN the search also asks
```

Keys that have no effect in the Vulkan renderer yet: `anti_aliasing`, `sharp_2d`, `custom_textures`, `dump_textures`,
`dump_2d_only` and `texture_dump_format`.

## System Requirements

### Minimum
- **OS** - Linux (x86-64), Wayland or X11
- **GPU** - Vulkan 1.2 with `VK_KHR_dynamic_rendering` and `VK_KHR_synchronization2` (Intel Gen8+, AMD GCN+, NVIDIA
  Kepler+), 64-bit colour and BC texture support
- **Software** - the SDL3 library, clang and a few hundred MB of free disk space for the first-start compile

## Building

### 1. Clone the Repository
Clone this repository using [Git](https://git-scm.com/).

### 2. Add the Required Game Files
Place your extracted game data files in the `assets` folder. `default.xbe` must be there, with the game's folders
beside it. A disc's `.iso` in that folder also works: it is mounted from the running game.

### 3. Install Dependencies
clang, CMake, Ninja, SDL3 (`pkg-config sdl3`), toml++ headers, the Vulkan loader and headers, and DXC's
`libdxcompiler.so` (set `DXC_LIB` or put it in `sdk/third_party/dxc/`).

### 4. Build and Run
Run `./build-linux.sh`; the executable and the game's shared object land in `out/linux/`. `./release-linux.sh` packs a
zip with the executable, `libdxcompiler.so`, the compiler folder and the licences, but no game code.

## Credits

- [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp), the recompiler and runtime this is built on.
- [McRae05-XBE-Recomp](https://github.com/projectedan/McRae05-XBE-Recomp), the Windows port this Linux fork follows.
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) for the overridable function layout and instruction hooks.
- [Zydis](https://github.com/zyantific/zydis) for decoding x86 instructions, [toml++](https://github.com/marzer/tomlplusplus) for the configs, [Dear ImGui](https://github.com/ocornut/imgui) for the settings overlay and [SDL](https://github.com/libsdl-org/SDL) for the window, input, controllers and audio.
- [DirectXShaderCompiler](https://github.com/microsoft/DirectXShaderCompiler) for HLSL to SPIR-V (`sdk/third_party/dxc`, `libdxcompiler.so` beside the executable).
- [SMAA](https://github.com/iryoku/smaa) by Jorge Jimenez and others for the SMAA anti-aliasing option (`sdk/third_party/smaa`).
- [Lato](https://www.latofonts.com) and [Archivo Black](https://github.com/Omnibus-Type/ArchivoBlack) (SIL Open Font License) for the overlay menu on systems without Windows' own fonts, such as Proton (`sdk/third_party/fonts`).
- [xemu](https://github.com/xemu-project/xemu)'s DSP56300 interpreter and DSP DMA unit, which run the game's own audio effects (`sdk/third_party/xemu-dsp`).

## License

This port is free software under the [GNU General Public License, version 3](LICENSE). It includes xemu's DSP code
(GPL-2.0-or-later and LGPL-2.1-or-later, see `sdk/third_party/xemu-dsp`), so builds that contain it are distributed
under the GPL. The SDK in `sdk/` keeps its own MIT licence (`sdk/LICENSE`) for the parts that come from it. No game
code or data is included: you supply your own copy of the game.
