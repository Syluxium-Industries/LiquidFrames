LiquidFrames™
Smoother Linux games: frame generation, adaptive pacing and upscaling, on one GPU or two.
Copyright (c) 2026 Syluxium Industries

INSTALL
  ./install.sh                 for this user (no root needed)
  sudo ./install.sh --system   for every user (/opt/liquidframes)

Then start LiquidFrames from your applications menu (or run "liquidframes").

FIRST STEPS
  1. Home -> "Set up click to hook" (one time).
  2. Start your game (Vulkan, DXVK or VKD3D-Proton: most Steam and Proton games).
  3. Press Start in LiquidFrames and click the game's window.

OVERLAY
  The Overlay tab puts the numbers you pick on top of your game: frame rates, latency, graphics card
  load and more. Tick "Show the overlay over hooked games", choose what it shows, and press
  "Move and resize it on screen" to drag it where you want it. Shift+F10 turns it on and off.

AMD FSR 3.1 IN PLACE OF A GAME'S XESS
  On the Games page, choose "AMD FSR 3.1 (in place of the game's XeSS)" as a game's scaler and start the
  game. LiquidFrames puts the files in while it runs; from the next start, the game's XeSS option runs
  FSR 3.1. The game's own file is kept and comes back when you pick another scaler.
  Games with anti-cheat may see changed files as cheating: don't use it in online games with anti-cheat.

UPDATES
  LiquidFrames checks once a day for a new version and shows what's new. In Settings choose "Ask me
  first" or "Install automatically"; only files signed by Syluxium Industries are installed.

REQUIREMENTS
  64-bit Linux with glibc 2.36 or newer and a Vulkan 1.2 driver or newer (Mesa RADV/ANV or NVIDIA).

UNINSTALL
  ~/.local/share/liquidframes/app/uninstall.sh            (per-user install)
  sudo /opt/liquidframes/uninstall.sh                     (system install)
  Add --purge to also remove your settings.

LICENSE
  LiquidFrames is free software under the GNU Affero General Public License v3.0 or later (LICENSE).
  Source code: https://github.com/Syluxium-Industries/LiquidFrames
  Third-party components and their licenses are listed in THIRD_PARTY_NOTICES.md.

TRADEMARKS
  LiquidFrames is a trademark of Syluxium Industries LLC.
