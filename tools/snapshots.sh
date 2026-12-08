#!/usr/bin/env bash
# UI'ni QEMU'siz render qilib, har bir ekranning PNG rasmini out/snapshots/ ga yozadi.
# Kod o'zgarganda ekranlarni tez tekshirish uchun.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/out/host/shell"
DIR="$ROOT/out/snapshots"
mkdir -p "$DIR"
export NUR_FONTS="$ROOT/assets/fonts"

shot() { # nom, argumentlar...
  local name="$1"; shift
  "$BIN" --snapshot "$DIR/$name.ppm" "$@"
  python3 -c "from PIL import Image; import sys; Image.open(sys.argv[1]).save(sys.argv[2])" "$DIR/$name.ppm" "$DIR/$name.png"
  rm -f "$DIR/$name.ppm"
  echo "  $name.png"
}

shot home
for app in clock calculator monitor settings about; do shot "$app" --open "$app"; done
shot settings-dark --open settings --dark
# Kalkulyator: 12 × 3 = ni bosish (720x1440 koordinatalarida)
shot calculator-12x3 --open calculator --tap 101,1056 --tap 268,1056 --tap 602,736 --tap 435,1056 --tap 602,1222
