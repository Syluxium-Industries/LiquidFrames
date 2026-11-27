#!/usr/bin/env bash
# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=$(realpath "${1:-$ROOT/build/pgo}")
VERSION=$(grep -oP '^\s+VERSION \K[0-9]+\.[0-9]+\.[0-9]+' "$ROOT/CMakeLists.txt" | head -1)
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
strip --strip-unneeded "$APPDIR/usr/bin/"* "$APPDIR/usr/lib/"*.so
cp "$ROOT/packaging/AppRun" "$APPDIR/AppRun"
chmod 755 "$APPDIR/AppRun" "$APPDIR/usr/bin/"*
cp "$ROOT/data/liquidframes.desktop" "$APPDIR/usr/share/applications/"
cp "$ROOT/data/liquidframes.desktop" "$APPDIR/liquidframes.desktop"
cp "$ROOT/data/liquidframes.png" "$APPDIR/usr/share/icons/hicolor/256x256/apps/"
cp "$ROOT/data/liquidframes.png" "$APPDIR/liquidframes.png"
ln -s liquidframes.png "$APPDIR/.DirIcon"
cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY_NOTICES.md" "$APPDIR/usr/share/doc/liquidframes/"

SQ="$OUT/appimage.squashfs"
MKSQ=(-root-owned -noappend -comp zstd -Xcompression-level 19 -b 1M -quiet)
if command -v mksquashfs >/dev/null; then
    mksquashfs "$APPDIR" "$SQ" "${MKSQ[@]}"
else
    W="${LIQUIDFRAMES_BUILD_ROOT:-$HOME/.cache/liquidframes-build}"
    [ -x "$W/sb.sh" ] || { echo "mksquashfs not found (install squashfs-tools)" >&2; exit 1; }
    "$W/sb.sh" rw "$OUT" "mksquashfs '$APPDIR' '$SQ' ${MKSQ[*]}"
fi
cat "$RUNTIME" "$SQ" > "$IMAGE"
chmod 755 "$IMAGE"
rm -f "$SQ"
ls -la "$IMAGE"
