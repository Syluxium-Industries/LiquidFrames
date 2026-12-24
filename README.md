# LiquidFrames™

**Smoother Linux games: frame generation, adaptive pacing and upscaling, on one GPU or two.**

LiquidFrames creates extra frames between a game's real ones, so a game running at 40 fps can fill a
100 Hz display. Its frame generation engine, [**Syluxium Motion**](https://github.com/Syluxium-Industries/Syluxium-motion),
is its own: nothing else to buy or install.

![Home](docs/screenshots/home.png)

> Free software under the GNU AGPL-3.0. Early releases: testers welcome.

## Features

- **Click to hook.** Press Start, click the game window, and frame generation switches on: no restart,
  no launch options. Steam launch options (`LIQUIDFRAMES=1 %command%`) work too.
- **Syluxium Motion.** Coarse-to-fine motion estimation on the GPU (two-channel matching,
  propagation, overlay detection) and motion-compensated interpolation at any point in time. HUDs and
  menus stay in place during fast motion. About 1.1 ms per real frame at 720p, 1.8 ms at 1080p and
  2.8 ms at 1440p on an RX 7700 XT; each extra generated frame adds about 0.2 ms at 1080p.
  Performance mode: about 1.2 ms at 1080p. Optional per game: **Best quality**, a small trained model
  that refines every generated frame (about 9% less error on recorded test clips, for about 1.1 to 1.3 ms
  more GPU time per frame at 1080p on an RX 7700 XT; non-HDR pictures).
- **Adaptive mode.** Instead of a fixed 2×/3×, it fills the display's refresh rate at any fraction
  (2.5×, 3.2×…) and times each frame to when it's shown, using the display's real timing
  (`VK_EXT_present_timing`). A 30 fps game on a 75 Hz screen shows 75 fps with under 0.1 ms of
  frame-time jitter (a fixed 2× gives 60 fps with about 6 ms). You can also set a frame rate limit
  instead of matching the display, including limits above its refresh rate (then frames are shown without
  waiting for V-Sync, in X11/XWayland windows). New settings start in adaptive mode matching the display.
  In fixed mode, **Keep the game's frame rate even** limits the game to the refresh rate divided by the
  multiplier, so every real frame gets the same number of generated frames.
- **Dual-GPU.** The game renders on one GPU while another generates the frames. Any mix of AMD, NVIDIA
  and Intel should work; tested so far with AMD cards and with NVIDIA cards generating the frames. The
  second card is found even when your desktop or launch settings show the game only one card.
- **Overlay.** A window over your game with the numbers you pick: frame rates, latency, frame pacing, how
  many frames reach the screen on time, the load, temperature and memory of each graphics card in use,
  CPU, RAM, a clock and more. You choose
  what it shows and in which order, give each line its own colour and label, pick the font and size, lay
  it out as a list, a single line or tiles, set its corners, border and background, and drag it where
  you want it. A hotkey turns it on and off. It is LiquidFrames' own window on top of the game: nothing
  is drawn into the game's picture, and clicks pass through it.
- **Upscaling.** AMD FSR 1 with sharpening (also for 10-bit and HDR pictures), integer, nearest and
  bilinear; the window goes fullscreen when hooked. The app shows how each running game is upscaled:
  by the game's own upscaler (XeSS, FSR or DLSS, when LiquidFrames can see it), by LiquidFrames, or not at
  all.
- **AMD FSR 3.1 in place of a game's XeSS** (Proton games, DirectX 12). Pick it as the game's scaler and
  LiquidFrames puts its XeSS stand-in and AMD's FSR 3.1 into the game's folder by itself; the game's XeSS
  option then runs FSR 3.1. The game's own file is kept and put back when you pick another scaler. In
  Cyberpunk 2077 (1080p, XeSS Quality) the built-in benchmark averaged 118.4 fps with FSR 3.1 against
  112.7 fps with the game's XeSS. This changes files in the game's folder: games with anti-cheat may see
  that as cheating, so don't use it in online games with anti-cheat.
- **Themes.** Settings > Appearance: the LiquidFrames colours, Light, Black, or Match system, plus eight
  accent colours. Match system uses your KDE Plasma colour scheme, or on other desktops the light or dark
  setting and accent colour the desktop reports, and follows changes while LiquidFrames is open.
- **Decky plugin (experimental).** A LiquidFrames panel in Steam's Quick Access menu for Decky Loader: set
  up, turn frame generation on or off for the running game and change its main settings. It brings its
  own copy of the layer, so the desktop app is optional. Tested on a desktop PC in Steam's Big Picture
  mode, not yet on a Steam Deck.
- **Updates.** LiquidFrames checks once a day for a new version and shows what's new; new versions can be
  installed from the app, and only files signed by Syluxium Industries are accepted.
- **Per-game profiles**, HDR and 10-bit output, Vulkan/DXVK/VKD3D-Proton games, Steam's container,
  no root needed.

## Screenshots

| Games | GPUs | Settings |
|---|---|---|
| ![Games](docs/screenshots/games.png) | ![GPUs](docs/screenshots/gpus.png) | ![Settings](docs/screenshots/settings.png) |

| Overlay settings | Overlay styles |
|---|---|
| ![Overlay settings](docs/screenshots/overlay.png) | ![Overlay styles](docs/screenshots/overlay-styles.png) |

## The overlay

Open the **Overlay** tab, tick *Show the overlay over hooked games* and pick what it shows. It appears
over a game once that game is hooked, while LiquidFrames is open (`liquidframes --overlay` shows it
without the main window).

- **Move and resize:** press *Move and resize it on screen*, drag the overlay, scroll over it or drag its
  bottom right corner to resize it, and right-click it when you're done. `liquidframes --overlay edit`
  does the same without the main window.
- **Hotkey:** Shift+F10 by default; click the hotkey button and press your own combination.
- **Graphics cards:** it shows the game's card, the frame generation card and the card your screens are
  plugged into, or the cards you tick yourself. Load, temperature and memory come from the AMD and
  NVIDIA drivers.
- **Limits:** the overlay is an X11 window, so it needs X11 or XWayland; on Wayland the hotkey works
  while a game's window has the keyboard, and it does not show inside gamescope. Latency is shown where
  the driver reports when frames reach the screen; otherwise the line reads "n/a".

## Requirements

- 64-bit Linux, glibc 2.36 or newer for the release build.
- A Vulkan 1.2 driver or newer: Mesa RADV/ANV or NVIDIA. Aimed at AMD Vega and NVIDIA GTX 600 (Kepler) and newer, testers wanted; older cards may work.
- Dual-GPU: `VK_EXT_external_memory_host` on both GPUs (RADV, ANV and NVIDIA have it).

## Building

Needs a C++20 compiler, CMake ≥ 3.22, Ninja, libxcb (+ xcb-res, xcb-xkb), libxkbcommon (+ x11), `glslc`
and the Vulkan loader. The XeSS stand-in (a Windows DLL for Proton games) needs clang, lld-link and
llvm-dlltool; `-DLIQUIDFRAMES_WINDOWS_FILES=OFF` leaves it out. Vulkan headers, toml11 and the Syluxium Motion engine are downloaded if missing
(or point `LIQUIDFRAMES_ENGINE_DIR` at a local engine checkout).

```sh
cmake -S . -B build -G Ninja
cmake --build build
build/bin/liquidframes
```

## Decky plugin

The plugin lives in `decky/`. It needs Node.js and a LiquidFrames build:

```sh
decky/package.sh build/bin
```

This makes `decky/out/LiquidFrames-<version>.zip`. In Decky's settings, turn on Developer mode, then use
Developer > Install Plugin from ZIP File.

## Release downloads

`packaging/package-release.sh <build-dir>` makes, in `build/release/`:

- `LiquidFrames-<version>-x86_64.tar.gz`: unpack and run `./install.sh` (per user, no root) or
  `sudo ./install.sh --system`; `uninstall.sh [--purge]` removes it.
- `LiquidFrames-<version>-x86_64.run`: one file; run it and the app starts (it unpacks itself once into
  `~/.cache/liquidframes`). `LiquidFrames.run --install` installs it permanently, `cli ...` runs the
  command-line tool.
- `LiquidFrames-<version>-x86_64.AppImage` (`packaging/package-appimage.sh <build-dir>`): the usual
  single-file AppImage, mounted with FUSE (`APPIMAGE_EXTRACT_AND_RUN=1` without it); `cli ...` runs the
  command-line tool. Needs the AppImage type 2 runtime in build/tools/runtime-x86_64.
- `liquidframes_<version>_amd64.deb` (`packaging/package-deb.sh <unpacked-tar.gz-folder> <out-dir>`, run
  on Debian 12 or newer): installs to `/opt/liquidframes` with the layer registered system-wide; it is
  updated through the system's software updates. Also in Syluxium Industries' apt repository:
  https://os.syluxium.com/apt/

## Layout

| Part | Path |
|---|---|
| App (Dear ImGui on Vulkan, own xcb window and D-Bus client) | `src/gui` |
| Single-file launcher | `src/run` |
| Command-line tool | `src/cli` |
| Vulkan layer: hooking, swapchains, pacing, upscaling, dual-GPU | `src/layer` |
| LiquidFrames' side of frame generation (presenter, dual-GPU bridge); the engine is the separate Syluxium Motion project | `src/framegen` |
| Config, layer install, hook IPC | `src/common` |
| Decky Loader plugin | `decky` |

## Licence

Copyright (c) 2026 Syluxium Industries. LiquidFrames is free software: you can redistribute it and/or
modify it under the terms of the **GNU Affero General Public License v3.0 or later** (see
[LICENSE](LICENSE)). It comes with no warranty. The Syluxium Motion engine is a separate project under
the MIT License; the other third-party components are listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Trademarks

LiquidFrames is a trademark of Syluxium Industries LLC. "Syluxium" and the LiquidFrames and Syluxium logos are also trademarks of Syluxium Industries LLC. The licence covers the
code, not the names: modified versions you distribute must use a different name and logo.
