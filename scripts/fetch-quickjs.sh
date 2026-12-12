#!/usr/bin/env bash
# QuickJS (brauzer uchun JavaScript dvigateli, Fabrice Bellard, MIT litsenziya) manbasini
# yuklab oladi va xeshini tekshiradi. Natija: work/quickjs-$VER/
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VER="${QJS_VER:-2025-04-26}"
SHA256="2f20074c25166ef6f781f381c50d57b502cb85d470d639abccebbef7954c83bf"
URL="https://bellard.org/quickjs/quickjs-$VER.tar.xz"
SRC="$ROOT/work/quickjs-$VER"
TAR="$ROOT/work/dl/quickjs-$VER.tar.xz"

[ -f "$SRC/quickjs.c" ] && exit 0
mkdir -p "$ROOT/work/dl"
if [ ! -f "$TAR" ]; then
  echo ">> QuickJS $VER yuklab olinmoqda..."
  curl -fSL -o "$TAR.part" "$URL"
  mv "$TAR.part" "$TAR"
fi
if [ "$VER" = "2025-04-26" ]; then
  echo "$SHA256  $TAR" | sha256sum -c - >/dev/null || { echo "!! QuickJS arxivi xeshi mos emas"; rm -f "$TAR"; exit 1; }
fi
tar -C "$ROOT/work" -xJf "$TAR"
echo ">> Tayyor: $SRC"
