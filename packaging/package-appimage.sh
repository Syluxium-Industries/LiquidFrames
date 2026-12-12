#!/usr/bin/env bash
# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=$(realpath "${1:-$ROOT/build/pgo}")
VERSION=$(grep -oP '^\s+VERSION \K[0-9]+(\.[0-9]+){2,3}' "$ROOT/CMakeLists.txt" | head -1)
RUNTIME=${APPIMAGE_RUNTIME:-$ROOT/build/tools/runtime-x86_64}
OUT="$ROOT/build/release"
APPDIR="$OUT/AppDir"
IMAGE="$OUT/LiquidFrames-$VERSION-x86_64.AppImage"
[ -f "$RUNTIME" ] || { echo "AppImage runtime not found: $RUNTIME" >&2; exit 1; }

rm -rf "$APPDIR" "$IMAGE" "$OUT/appimage.squashfs"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/lib" "$APPDIR/usr/share/applications" \
         "$APPDIR/usr/share/icons/hicolor/256x256/apps" "$APPDIR/usr/share/doc/liquidframes"
cp "$B/bin/liquidframes" "$B/bin/liquidframes-cli" "$APPDIR/usr/bin/"
cp "$B/bin/libVkLayer_liquidframes.so" "$APPDIR/usr/lib/"
if [ -d "$B/bin/windows" ]; then
    mkdir -p "$APPDIR/usr/lib/liquidframes/windows"
    cp "$B/bin/windows/"* "$APPDIR/usr/lib/liquidframes/windows/"
fi
strip --strip-unneeded "$APPDIR/usr/bin/"* "$APPDIR/usr/lib/"*.so
cp "$ROOT/packaging/AppRun" "$APPDIR/AppRun"
chmod 755 "$APPDIR/AppRun" "$APPDIR/usr/bin/"*
cp "$ROOT/data/liquidframes.desktop" "$APPDIR/usr/share/applications/"
cp "$ROOT/data/liquidframes.desktop" "$APPDIR/liquidframes.desktop"
cp "$ROOT/data/liquidframes.png" "$APPDIR/usr/share/icons/hicolor/256x256/apps/"
cp "$ROOT/data/liquidframes.png" "$APPDIR/liquidframes.png"
ln -s liquidframes.png "$APPDIR/.DirIcon"
cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY_NOTICES.md" "$APPDIR/usr/share/doc/liquidframes/"
cp -r "$ROOT/packaging/licenses" "$APPDIR/usr/share/doc/liquidframes/"

W="${LIQUIDFRAMES_BUILD_ROOT:-$HOME/.cache/liquidframes-build}"
FALLBACK="libxkbcommon-x11.so.0 libxcb-xkb.so.1 libxcb-res.so.0 libxcb-shape.so.0"
mkdir -p "$APPDIR/usr/lib/fallback"
COPY="for l in $FALLBACK; do f=\$(ls /usr/lib/*-linux-gnu/\$l /usr/lib/\$l 2>/dev/null | head -1); [ -n \"\$f\" ] && cp -L \"\$f\" '$APPDIR/usr/lib/fallback/'; done; true"
if [ -x "$W/sb.sh" ]; then "$W/sb.sh" rw "$OUT" "$COPY"; else sh -c "$COPY"; fi
for l in $FALLBACK; do
    [ -f "$APPDIR/usr/lib/fallback/$l" ] || { echo "fallback library $l not found" >&2; exit 1; }
done
strip --strip-unneeded "$APPDIR/usr/lib/fallback/"*

SQ="$OUT/appimage.squashfs"
MKSQ=(-root-owned -noappend -comp zstd -Xcompression-level 19 -b 1M -quiet)
if command -v mksquashfs >/dev/null; then
    mksquashfs "$APPDIR" "$SQ" "${MKSQ[@]}"
else
    [ -x "$W/sb.sh" ] || { echo "mksquashfs not found (install squashfs-tools)" >&2; exit 1; }
    "$W/sb.sh" rw "$OUT" "mksquashfs '$APPDIR' '$SQ' ${MKSQ[*]}"
fi
cat "$RUNTIME" "$SQ" > "$IMAGE"
chmod 755 "$IMAGE"
rm -f "$SQ"
ls -la "$IMAGE"
