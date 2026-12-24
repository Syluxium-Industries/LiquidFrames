#!/bin/sh
# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later
set -eu

SRC=${1:?usage: package-deb.sh UNPACKED_TARBALL_DIR OUT_DIR}
OUT=${2:?usage: package-deb.sh UNPACKED_TARBALL_DIR OUT_DIR}
VERSION=$(cat "$SRC/VERSION")
NAME=liquidframes_${VERSION}_amd64
ROOT=$OUT/$NAME

rm -rf "$ROOT"
mkdir -p "$ROOT/DEBIAN" "$ROOT/opt/liquidframes/bin" "$ROOT/opt/liquidframes/lib" "$ROOT/usr/bin" \
    "$ROOT/usr/share/applications" "$ROOT/usr/share/icons/hicolor/256x256/apps" \
    "$ROOT/usr/share/vulkan/implicit_layer.d" "$ROOT/usr/share/doc/liquidframes"

install -m 755 "$SRC/bin/liquidframes" "$SRC/bin/liquidframes-cli" "$ROOT/opt/liquidframes/bin/"
install -m 644 "$SRC/lib/libVkLayer_liquidframes.so" "$ROOT/opt/liquidframes/lib/"
if [ -d "$SRC/lib/liquidframes" ]; then
    cp -R "$SRC/lib/liquidframes" "$ROOT/opt/liquidframes/lib/"
fi
install -m 644 "$SRC/VERSION" "$ROOT/opt/liquidframes/"
: > "$ROOT/opt/liquidframes/system-package"
chmod 644 "$ROOT/opt/liquidframes/system-package"
ln -s /opt/liquidframes/bin/liquidframes "$ROOT/usr/bin/liquidframes"
ln -s /opt/liquidframes/bin/liquidframes-cli "$ROOT/usr/bin/liquidframes-cli"

sed "s#^Exec=.*#Exec=liquidframes#" "$SRC/share/liquidframes.desktop" > "$ROOT/usr/share/applications/liquidframes.desktop"
install -m 644 "$SRC/share/liquidframes.png" "$ROOT/usr/share/icons/hicolor/256x256/apps/liquidframes.png"

cat > "$ROOT/usr/share/vulkan/implicit_layer.d/VkLayer_liquidframes.json" <<'EOF'
{
  "file_format_version": "1.0.0",
  "layer": {
    "name": "VK_LAYER_LIQUIDFRAMES_frame_generation",
    "type": "GLOBAL",
    "library_path": "/opt/liquidframes/lib/libVkLayer_liquidframes.so",
    "api_version": "1.4.0",
    "implementation_version": "1",
    "description": "LiquidFrames: frame generation and upscaling",
    "enable_environment": { "LIQUIDFRAMES": "1" },
    "disable_environment": { "DISABLE_LIQUIDFRAMES": "1" }
  }
}
EOF

install -m 644 "$SRC/LICENSE" "$SRC/THIRD_PARTY_NOTICES.md" "$SRC/README.txt" "$ROOT/usr/share/doc/liquidframes/"
cat > "$ROOT/usr/share/doc/liquidframes/copyright" <<'EOF'
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: LiquidFrames
Upstream-Contact: Syluxium Industries <caleb@syluxium.com>
Source: https://github.com/Syluxium-Industries/LiquidFrames

Files: *
Copyright: 2026 Syluxium Industries
License: AGPL-3.0-or-later
 The full text is in /usr/share/doc/liquidframes/LICENSE.

Files: Syluxium Motion engine
Copyright: 2026 Syluxium Industries
License: MIT
 The full text is in /usr/share/doc/liquidframes/THIRD_PARTY_NOTICES.md.

Files: Third-party components
Copyright: See THIRD_PARTY_NOTICES.md
License: See THIRD_PARTY_NOTICES.md
 Each component and its licence text is listed in
 /usr/share/doc/liquidframes/THIRD_PARTY_NOTICES.md.
EOF

SIZE=$(du -sk --exclude=DEBIAN "$ROOT" | cut -f1)
cat > "$ROOT/DEBIAN/control" <<EOF
Package: liquidframes
Version: $VERSION
Architecture: amd64
Maintainer: Syluxium Industries <caleb@syluxium.com>
Installed-Size: $SIZE
Depends: libc6 (>= 2.36), libvulkan1, libxcb1, libxcb-res0, libxcb-shape0, libxcb-randr0, libxkbcommon0, libxkbcommon-x11-0
Recommends: libcurl4t64 | libcurl3t64-gnutls | libcurl4 | libcurl3-gnutls, mesa-vulkan-drivers | vulkan-icd
Section: video
Priority: optional
Homepage: https://liquidframes.syluxium.com
Description: Frame generation and upscaling for Linux games
 LiquidFrames makes Linux games smoother with frame generation, adaptive
 pacing and upscaling, on one GPU or two. It works through a Vulkan layer
 that loads only in games LiquidFrames is turned on for.
EOF

find "$ROOT" -type d -exec chmod 755 {} +
dpkg-deb --root-owner-group -Zxz --build "$ROOT" "$OUT/$NAME.deb"
rm -rf "$ROOT"
(cd "$OUT" && sha256sum "$NAME.deb" > "$NAME.deb.sha256")
cat "$OUT/$NAME.deb.sha256"
