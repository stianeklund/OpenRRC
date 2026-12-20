#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Download lwIP 1.2.0, check its SHA-256 and unpack it to third_party/lwip-1.2.0 (the default LWIP_DIR of the port build).
# The port links the upstream files unchanged; the port's own lwIP headers are in src/port/lpc2387/lwip_port.
# Usage: sh tools/get_lwip.sh [URL]
set -eu
URL=${1:-https://download.savannah.nongnu.org/releases/lwip/older_versions/lwip-1.2.0.zip}
SHA256=7d73b80e6d85999facd8c10f0394b33bea288fa00841439c47323abab40197e4
REPO=$(cd "$(dirname "$0")/.." && pwd)
DEST=$REPO/third_party
ZIP=$DEST/lwip-1.2.0.zip

mkdir -p "$DEST"
if [ -d "$DEST/lwip-1.2.0/src/core" ]; then
    echo "get_lwip.sh: $DEST/lwip-1.2.0 is already there"
    exit 0
fi
[ -f "$ZIP" ] || curl -fL --retry 3 -o "$ZIP" "$URL"
echo "$SHA256  $ZIP" | sha256sum -c -
(cd "$DEST" && unzip -q "$ZIP")
echo "get_lwip.sh: lwIP 1.2.0 unpacked to $DEST/lwip-1.2.0"
