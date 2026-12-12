#!/bin/sh
# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
SYSTEM=0
for a in "$@"; do
    case "$a" in
        --system) SYSTEM=1 ;;
        -h|--help)
            cat <<'USAGE'
LiquidFrames installer.
  ./install.sh                 install for this user (no root needed): ~/.local
  sudo ./install.sh --system   install for everyone: /opt/liquidframes
USAGE
            exit 0 ;;
        *) echo "unknown option: $a" >&2; exit 2 ;;
    esac
done

if [ "$SYSTEM" = 1 ]; then
    [ "$(id -u)" = 0 ] || { echo "--system needs root: sudo $0 --system" >&2; exit 1; }
    APP=/opt/liquidframes
    BIN=/usr/local/bin
    SHARE=/usr/share
else
    [ "$(id -u)" != 0 ] || { echo "Run without sudo for a per-user install, or use --system." >&2; exit 1; }
    DATA=${XDG_DATA_HOME:-$HOME/.local/share}
    APP=$DATA/liquidframes/app
    BIN=$HOME/.local/bin
    SHARE=$DATA
fi

echo "LiquidFrames $(cat "$HERE/VERSION" 2>/dev/null || echo "") installer"
echo

rm -rf "$APP.new"
mkdir -p "$APP.new/bin" "$APP.new/lib" "$APP.new/doc"
cp "$HERE/bin/liquidframes" "$HERE/bin/liquidframes-cli" "$APP.new/bin/"
cp "$HERE/lib/libVkLayer_liquidframes.so" "$APP.new/lib/"
if [ -d "$HERE/lib/liquidframes" ]; then
    cp -R "$HERE/lib/liquidframes" "$APP.new/lib/"
fi
cp "$HERE/LICENSE" "$HERE/THIRD_PARTY_NOTICES.md" "$HERE/README.txt" "$APP.new/doc/"
cp "$HERE/uninstall.sh" "$APP.new/"
[ -f "$HERE/VERSION" ] && cp "$HERE/VERSION" "$APP.new/"
chmod 755 "$APP.new/bin/liquidframes" "$APP.new/bin/liquidframes-cli" "$APP.new/uninstall.sh"
chmod 644 "$APP.new/lib/libVkLayer_liquidframes.so"
rm -rf "$APP.old"
[ -d "$APP" ] && mv "$APP" "$APP.old"
mv "$APP.new" "$APP"
rm -rf "$APP.old"

mkdir -p "$BIN"
ln -sf "$APP/bin/liquidframes" "$BIN/liquidframes"
ln -sf "$APP/bin/liquidframes-cli" "$BIN/liquidframes-cli"

mkdir -p "$SHARE/applications" "$SHARE/icons/hicolor/256x256/apps"
sed "s#^Exec=.*#Exec=$APP/bin/liquidframes#" "$HERE/share/liquidframes.desktop" > "$SHARE/applications/liquidframes.desktop"
cp "$HERE/share/liquidframes.png" "$SHARE/icons/hicolor/256x256/apps/liquidframes.png"
command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database -q "$SHARE/applications" 2>/dev/null || true
command -v gtk-update-icon-cache >/dev/null 2>&1 && gtk-update-icon-cache -q -t "$SHARE/icons/hicolor" 2>/dev/null || true

if [ "$SYSTEM" = 0 ] && [ -f "${XDG_DATA_HOME:-$HOME/.local/share}/vulkan/implicit_layer.d/VkLayer_liquidframes.json" ]; then
    "$APP/bin/liquidframes-cli" layer install >/dev/null 2>&1 || true
fi

echo
echo "Installed to $APP"
echo "Start LiquidFrames from your applications menu, or run: liquidframes"
case ":$PATH:" in
    *":$BIN:"*) ;;
    *) echo "(Add $BIN to your PATH to run liquidframes from a terminal.)" ;;
esac
echo "Uninstall: $APP/uninstall.sh"
