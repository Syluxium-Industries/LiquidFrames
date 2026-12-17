#!/bin/sh
# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later
set -eu
cd "$(dirname "$0")"
ROOT=$(cd .. && pwd)
BIN=${1:?usage: package.sh BIN_DIR (folder with liquidframes-cli and libVkLayer_liquidframes.so)}
VERSION=$(sed -n "s/^ *VERSION \([0-9.]*\)$/\1/p" "$ROOT/CMakeLists.txt" | head -1)
[ -x "$BIN/liquidframes-cli" ] && [ -f "$BIN/libVkLayer_liquidframes.so" ] || { echo "no liquidframes-cli and layer in $BIN" >&2; exit 1; }
[ -d node_modules ] || npm ci --no-audit --no-fund
npm run build
rm -rf out/LiquidFrames out/LiquidFrames-*.zip
mkdir -p out/LiquidFrames/dist out/LiquidFrames/bin out/LiquidFrames/lib
cp dist/index.js out/LiquidFrames/dist/
cp main.py plugin.json out/LiquidFrames/
sed "s/\"version\": \"[^\"]*\"/\"version\": \"$VERSION\"/" package.json > out/LiquidFrames/package.json
cp "$BIN/liquidframes-cli" out/LiquidFrames/bin/
cp "$BIN/libVkLayer_liquidframes.so" out/LiquidFrames/lib/
chmod 755 out/LiquidFrames/bin/liquidframes-cli
cp "$ROOT/LICENSE" out/LiquidFrames/LICENSE
cp "$ROOT/THIRD_PARTY_NOTICES.md" out/LiquidFrames/
(cd out && python3 -m zipfile -c "LiquidFrames-$VERSION.zip" LiquidFrames)
echo "out/LiquidFrames-$VERSION.zip"
