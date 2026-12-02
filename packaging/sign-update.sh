#!/bin/sh
# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later
set -eu

KEY=${LIQUIDFRAMES_SIGNING_KEY:-$HOME/.config/syluxium-release-keys/liquidframes-update.pem}
[ $# -ge 2 ] || { echo "usage: $0 VERSION REV [DIR]   signs DIR/LiquidFrames-VERSION-x86_64.{AppImage,run,tar.gz}" >&2; exit 2; }
VERSION=$1
REV=$2
DIR=${3:-.}
[ -r "$KEY" ] || { echo "signing key not found: $KEY" >&2; exit 1; }

sign() {
    kind=$1
    file=$2
    [ -f "$file" ] || { echo "missing $file" >&2; exit 1; }
    sha=$(sha256sum "$file" | cut -d' ' -f1)
    msg=$(mktemp)
    printf 'liquidframes-update v1 %s %s %s %s' "$VERSION" "$REV" "$kind" "$sha" > "$msg"
    sig=$(openssl pkeyutl -sign -inkey "$KEY" -rawin -in "$msg" | base64 -w0)
    rm -f "$msg"
    printf '%-9s %s\n  sha256 %s\n  sig    %s\n' "$kind" "$(basename "$file")" "$sha" "$sig"
}

sign appimage "$DIR/LiquidFrames-$VERSION-x86_64.AppImage"
sign run "$DIR/LiquidFrames-$VERSION-x86_64.run"
sign tarball "$DIR/LiquidFrames-$VERSION-x86_64.tar.gz"
