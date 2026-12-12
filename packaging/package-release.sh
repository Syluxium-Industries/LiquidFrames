#!/usr/bin/env bash
# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=$(realpath "${1:-$ROOT/build/pgo}")
VERSION=$(grep -oP '^\s+VERSION \K[0-9]+(\.[0-9]+){2,3}' "$ROOT/CMakeLists.txt" | head -1)
NAME="LiquidFrames-$VERSION-x86_64"
OUT="$ROOT/build/release"
STAGE="$OUT/$NAME"
rm -rf "$STAGE" "$OUT/$NAME.tar.gz" "$OUT/$NAME.run"
mkdir -p "$STAGE/bin" "$STAGE/lib" "$STAGE/share"

cp "$B/bin/liquidframes" "$B/bin/liquidframes-cli" "$STAGE/bin/"
cp "$B/bin/libVkLayer_liquidframes.so" "$STAGE/lib/"
strip --strip-unneeded "$STAGE/bin/"* "$STAGE/lib/"*.so
if [ -d "$B/bin/windows" ]; then
    mkdir -p "$STAGE/lib/liquidframes/windows"
    cp "$B/bin/windows/"* "$STAGE/lib/liquidframes/windows/"
fi
cp "$ROOT/data/liquidframes.desktop" "$ROOT/data/liquidframes.png" "$STAGE/share/"
cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY_NOTICES.md" "$STAGE/"
cp "$ROOT/packaging/release/install.sh" "$ROOT/packaging/release/uninstall.sh" "$ROOT/packaging/release/README.txt" "$STAGE/"
echo "$VERSION" > "$STAGE/VERSION"
chmod 755 "$STAGE/install.sh" "$STAGE/uninstall.sh" "$STAGE/bin/"*

tar -C "$OUT" --owner=0 --group=0 --numeric-owner -czf "$OUT/$NAME.tar.gz" "$NAME"

if [ -x "$B/bin/liquidframes-run" ]; then
    cp "$B/bin/liquidframes-run" "$OUT/launcher"
    strip --strip-unneeded "$OUT/launcher"
    "$OUT/launcher" --pack "$STAGE" "$OUT/$NAME.run"
    rm -f "$OUT/launcher"
fi

ls -la "$OUT"/*.tar.gz "$OUT"/*.run 2>/dev/null
echo "needs glibc >= $(find "$STAGE" -type f \( -name '*.so*' -o -perm -u+x \) -exec objdump -T {} + 2>/dev/null \
    | grep -oE 'GLIBC_[0-9.]+' | sort -Vu | tail -1 | cut -d_ -f2)"
