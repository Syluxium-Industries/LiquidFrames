#!/bin/sh
# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later
set -eu

PURGE=0
[ "${1:-}" = "--purge" ] && PURGE=1
DATA=${XDG_DATA_HOME:-$HOME/.local/share}

if [ "$(id -u)" = 0 ]; then
    APP=/opt/liquidframes; BIN=/usr/local/bin; SHARE=/usr/share
else
    APP=$DATA/liquidframes/app; BIN=$HOME/.local/bin; SHARE=$DATA
fi
if [ ! -d "$APP" ]; then
    echo "LiquidFrames is not installed in $APP."
    [ "$(id -u)" != 0 ] && [ -d /opt/liquidframes ] && echo "For the all-users install: sudo $0"
    exit 1
fi

"$APP/bin/liquidframes-cli" layer uninstall >/dev/null 2>&1 || true
rm -f "$DATA/vulkan/implicit_layer.d/VkLayer_liquidframes.json" "$DATA/liquidframes/lib/libVkLayer_liquidframes.so"

for f in "$BIN/liquidframes" "$BIN/liquidframes-cli"; do
    [ -L "$f" ] && rm -f "$f"
done
rm -f "$SHARE/applications/liquidframes.desktop" "$SHARE/icons/hicolor/256x256/apps/liquidframes.png"
command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database -q "$SHARE/applications" 2>/dev/null || true

if [ "$PURGE" = 1 ]; then
    rm -rf "${XDG_CONFIG_HOME:-$HOME/.config}/liquidframes" "${XDG_CACHE_HOME:-$HOME/.cache}/liquidframes" "$DATA/liquidframes"
fi
case "$APP" in */liquidframes/app|/opt/liquidframes) rm -rf "$APP" ;; esac
echo "LiquidFrames was removed.$([ "$PURGE" = 1 ] || echo " Your settings are kept in ~/.config/liquidframes.")"
