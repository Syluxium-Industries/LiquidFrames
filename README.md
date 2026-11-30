# LiquidFrames for ARM

**Frame generation for ARM Linux (aarch64). Highly experimental: for testers only.**

LiquidFrames creates extra frames between a program's real ones, using its own frame generation engine,
[**Syluxium Motion**](https://github.com/Syluxium-Industries/Syluxium-motion). This branch is the ARM line
of LiquidFrames, with its own version numbers starting at **0.1.0**. The x86_64 version lives on the
[`main`](https://github.com/Syluxium-Industries/LiquidFrames/tree/main) branch.

> **Highly experimental.** This build may not work on your device at all, and nothing here is meant for
> everyday use yet. Its purpose is to find out which ARM devices and drivers can run frame generation, and
> how fast. Reports of failures are as useful as reports of success.

> Free software under the GNU AGPL-3.0.

## What to expect

- **Speed depends entirely on the GPU.** On a Raspberry Pi 4 the engine needs 1.2 to 2.5 seconds per frame
  at 1280x720, so frame generation there only shows that it works; it's not something to play with.
  Faster ARM GPUs have not been tested yet.
- **Native ARM Vulkan programs only.** LiquidFrames is a Vulkan layer, and a layer has to match the
  program's architecture. x86 games running through an emulator such as FEX or Box64 load x86 layers, so
  they usually can't load this build. Setups that pass Vulkan straight to the native driver may work;
  this is untested.
- **No real game has been run yet.**

## Tested so far

| Device | GPU and driver | Result |
|---|---|---|
| Raspberry Pi 4 Model B | V3D 4.2, Mesa V3DV, Vulkan 1.3 | Engine output matches the x86 version within about 0.5 dB on all eight test scenes at 2x, 3x and 4x. Live frame generation ran in a small test program (1 fps in, 2 fps shown). |
| Emulated arm64 system (Debian 12 and 13) | Software renderer | Installs; the command-line tool and report work from the `.tar.gz`, `.run` and AppImage. The app window hasn't been tested. |

The Raspberry Pi runs used a development build of the same code.

## Devices we'd like reports from

None of these have been tested. They have Vulkan drivers that may be able to run LiquidFrames:

- Raspberry Pi 5 (V3DV)
- Boards with Mali GPUs, such as RK3588 (PanVK)
- Snapdragon laptops and boards running Linux (Turnip)
- Apple Silicon Macs running Asahi Linux (Honeykrisp)
- ARM workstations and servers with a PCIe graphics card (RADV or NVIDIA)

## What's different on ARM

- **Drivers with fewer features.** Shader variants with declared image formats for drivers that can't
  write images without them, 16-bit motion images where 32-bit floats can't be filtered, and support for
  Vulkan 1.1 devices in the engine.
- **Plain copies when sharing isn't possible.** On drivers that can't share images, memory or semaphores
  between devices (V3DV, for example), frames pass between the program and the engine through plain
  copies. This works, but it's slower than sharing.
- **Longer waits on slow GPUs.** `SYLUXIUM_MOTION_PATIENCE` scales the engine's wait limits (for example
  `SYLUXIUM_MOTION_PATIENCE=60` on a Raspberry Pi 4).

Everything else is the same app as on x86_64: click to hook, adaptive pacing, upscaling, per-program
profiles and dual-GPU. On ARM these are untested.

## How to test

1. Install one of the downloads (below) and run `liquidframes-cli gpus`. It lists your GPUs and whether
   each one can generate frames.
2. Start a native ARM Vulkan program with `LIQUIDFRAMES=1` set, or press Start in the app and click the
   program's window.
3. Open an issue with your device, GPU and driver, what happened, and the output of
   `liquidframes-cli report` (or **Settings → Report a problem** in the app).

## Requirements

- 64-bit ARM Linux (aarch64) with glibc 2.36 or newer: Raspberry Pi OS bookworm or newer, Debian 12+,
  Ubuntu 24.04+.
- A Vulkan 1.2 driver or newer. The engine also supports Vulkan 1.1 drivers, but that hasn't been tested
  with the whole app.

## Downloads

From the [ARM releases](https://github.com/Syluxium-Industries/LiquidFrames/releases?q=arm) (marked
Pre-release):

- `LiquidFrames-<version>-aarch64.tar.gz`: unpack and run `./install.sh` (per user, no root) or
  `sudo ./install.sh --system`; `uninstall.sh [--purge]` removes it.
- `LiquidFrames-<version>-aarch64.run`: one file; run it and the app starts (it unpacks itself once into
  `~/.cache/liquidframes`). `--install` installs it permanently, `cli ...` runs the command-line tool.
- `LiquidFrames-<version>-aarch64.AppImage`: the usual single-file AppImage, mounted with FUSE
  (`APPIMAGE_EXTRACT_AND_RUN=1` without it); `cli ...` runs the command-line tool.

## Building

On an ARM device, or in an arm64 Debian 12 system for builds that run on older distributions. Needs a
C++20 compiler, CMake ≥ 3.22, Ninja, libxcb (+ xcb-res, xcb-xkb), libxkbcommon (+ x11), `glslc` and the
Vulkan loader. Vulkan headers, toml11 and the engine are downloaded if missing; this branch uses the
engine's [`arm-experimental`](https://github.com/Syluxium-Industries/Syluxium-motion/tree/arm-experimental)
branch (or point `LIQUIDFRAMES_ENGINE_DIR` at a local checkout of it).

```sh
cmake -S . -B build -G Ninja
cmake --build build
build/bin/liquidframes
```

`packaging/package-release.sh <build-dir>` makes the `.tar.gz` and `.run` in `build/release/`, and
`packaging/package-appimage.sh <build-dir>` the AppImage (it needs the AppImage type 2 runtime in
`build/tools/runtime-aarch64`). File names follow the machine architecture; `LIQUIDFRAMES_ARCH`
overrides it.

## Layout

| Part | Path |
|---|---|
| App (Dear ImGui on Vulkan, own xcb window and D-Bus client) | `src/gui` |
| Single-file launcher | `src/run` |
| Command-line tool | `src/cli` |
| Vulkan layer: hooking, swapchains, pacing, upscaling, dual-GPU, plain-copy path | `src/layer` |
| LiquidFrames' side of frame generation (presenter, dual-GPU bridge); the engine is the separate Syluxium Motion project | `src/framegen` |
| Config, layer install, hook IPC | `src/common` |

## Licence

Copyright (c) 2026 Syluxium Industries. LiquidFrames is free software: you can redistribute it and/or
modify it under the terms of the **GNU Affero General Public License v3.0 or later** (see
[LICENSE](LICENSE)). It comes with no warranty. The Syluxium Motion engine is a separate project under
the MIT License; the other third-party components are listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Trademarks

"LiquidFrames", "Syluxium" and their logos are trademarks of Syluxium Industries. The licence covers the
code, not the names: modified versions you distribute must use a different name and logo.
