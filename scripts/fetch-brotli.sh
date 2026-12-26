#!/usr/bin/env bash
# Brotli dekoderi (Google, MIT litsenziya): HTTP "Content-Encoding: br" va WOFF2 shriftlari uchun.
# Faqat c/common va c/dec kerak. Manba yuklab olinadi, xeshi tekshiriladi. Natija: work/brotli-$VER/
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VER="${BROTLI_VER:-1.1.0}"
SHA256="e720a6ca29428b803f4ad165371771f5398faba397edf6778837a18599ea13ff"
URL="https://github.com/google/brotli/archive/refs/tags/v$VER.tar.gz"
SRC="$ROOT/work/brotli-$VER"
TAR="$ROOT/work/dl/brotli-$VER.tar.gz"

[ -f "$SRC/c/dec/decode.c" ] && exit 0
mkdir -p "$ROOT/work/dl"
if [ ! -f "$TAR" ]; then
  echo ">> Brotli $VER yuklab olinmoqda..."
  curl -fSL -o "$TAR.part" "$URL"
  mv "$TAR.part" "$TAR"
fi
if [ "$VER" = "1.1.0" ]; then
  echo "$SHA256  $TAR" | sha256sum -c - >/dev/null || { echo "!! Brotli arxivi xeshi mos emas"; rm -f "$TAR"; exit 1; }
fi
tar -C "$ROOT/work" -xzf "$TAR"
echo ">> Tayyor: $SRC"
