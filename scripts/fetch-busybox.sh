#!/usr/bin/env bash
# arm64 uchun statik busybox (faqat debug konsol uchun): Ubuntu paketidan olinadi.
# Chiqish: busybox fayli yo'li (stdout). Topilmasa — bo'sh.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEB_URL="https://ports.ubuntu.com/ubuntu-ports/pool/main/b/busybox/busybox-static_1.36.1-6ubuntu3.1_arm64.deb"
SHA256="d96535e0402c011e0ee43449799df2f4504d44b842e4f2b3a6cbc845508eaafc"
DIR="$ROOT/work/arm64/busybox"
BIN="$DIR/x/usr/bin/busybox"
if [ ! -f "$BIN" ]; then
  mkdir -p "$DIR"
  if curl -fsSL -o "$DIR/busybox.deb" "$DEB_URL" >&2 && echo "$SHA256  $DIR/busybox.deb" | sha256sum -c - >/dev/null; then
    dpkg-deb -x "$DIR/busybox.deb" "$DIR/x" >&2
  else
    echo "!! arm64 busybox yuklab olinmadi (debug konsolsiz davom etiladi)" >&2
    exit 0
  fi
fi
echo "$BIN"
