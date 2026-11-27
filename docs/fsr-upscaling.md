# FSR 2, 3 and 4 with LiquidFrames

LiquidFrames' own upscaling (FSR 1, integer, nearest, bilinear) works on any game, because it only needs
the finished picture. FSR 2, 3 and 4 look better, but they need data that only the game has:
motion vectors, depth and camera jitter. So they have to run **inside the game**. LiquidFrames then
adds frame generation on top.

The best setup:

> **The game upscales with FSR 2/3/4 → LiquidFrames generates the extra frames** (on the same GPU or a second one)

## Step 1: get FSR into the game

**If the game has FSR 2, 3 or 4 in its settings,** turn it on and go to step 2.

**If the game only offers DLSS,** use [OptiScaler](https://github.com/optiscaler/OptiScaler). It
replaces the game's DLSS (or XeSS) with FSR 2, 3 or 4, and works with Proton.

1. Download the latest OptiScaler release and extract it into the game's folder, next to the
   game's `.exe`. For Unreal Engine games that's usually `<Game>/Binaries/Win64`.
2. Rename `OptiScaler.dll` to `dxgi.dll`. If the game already has a `dxgi.dll`, use one of the other
   names from OptiScaler's README (`winmm.dll`, `version.dll`, …).
3. In Steam, set the game's launch options so Proton loads it:
   ```
   WINEDLLOVERRIDES="dxgi=n,b" %command%
   ```
   Use the name you picked in step 2 instead of `dxgi` if it's different.
4. Start the game and pick **DLSS** in its graphics settings. On AMD and Intel cards, OptiScaler
   makes the DLSS option appear.
5. Press **Insert** to open OptiScaler's menu and choose the upscaler: FSR 2, FSR 3 or FSR 4.

OptiScaler changes often, so check [its wiki](https://github.com/optiscaler/OptiScaler/wiki) if a
step doesn't match. FSR 4 needs a recent Proton (e.g. Proton-GE) and works best on Radeon RX 9000
cards.

> ⚠️ **Don't use OptiScaler in online games with anti-cheat.** Swapping a game's DLLs can get you
> banned. Single-player games are fine.

## Step 2: add frame generation with LiquidFrames

In LiquidFrames, add the game under **Games**:

| Setting | Value | Why |
|---|---|---|
| Upscaling → Scaler | **Off** | the game is already upscaling |
| Multiplier | 2× or 3×, or **Adaptive** | 2× gives the best quality; Adaptive fills your refresh rate |
| Present mode | V-Sync (FIFO) | smooth, even pacing |
| Frame gen GPU | your second GPU (optional) | keeps the main GPU's power for the game |

In the game itself:
- **Turn off the game's own frame generation** (FSR 3 or DLSS frame generation), so frames aren't
  generated twice.
- **Turn off the game's V-Sync** and let LiquidFrames handle it.

Then hook the game as usual: press **Start** and click its window. Or add `LIQUIDFRAMES=1` to the launch
options, combined with OptiScaler's like this:

```
WINEDLLOVERRIDES="dxgi=n,b" LIQUIDFRAMES=1 %command%
```

## Tips

- Use FSR 2/3/4 **Quality** mode. Frame generation works best from a sharp, stable image, and
  artefacts in the upscaled image show up in the generated frames too.
- With a fixed 2×, a game at half your refresh rate (for example 50 fps on 100 Hz) fills the screen;
  Adaptive fills it from any frame rate. Aim for at least 40–50 real fps: below that, generated frames
  show more artefacts and input feels slower.
- If a game has neither FSR nor DLSS (many older games), use LiquidFrames' **FSR 1** upscaling in
  the game's settings instead.
