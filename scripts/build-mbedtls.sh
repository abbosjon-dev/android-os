#!/usr/bin/env bash
# mbedTLS (TLS/HTTPS kutubxonasi) ni yuklab olib, statik yig'adi.
# Natija: work/mbedtls-$VER/library/lib{mbedtls,mbedx509,mbedcrypto}.a       (x86_64 va kompyuter uchun)
#         work/arm64/mbedtls-$VER/library/...                                 (NUR_ARCH=arm64)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/scripts/arch.sh"
VER="${MBEDTLS_VER:-3.6.5}"
SHA256="4a11f1777bb95bf4ad96721cac945a26e04bf19f57d905f241fe77ebeddf46d8"
URL="https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$VER/mbedtls-$VER.tar.bz2"
if [ "$NUR_ARCH" = x86_64 ]; then SRC="$ROOT/work/mbedtls-$VER"; else SRC="$ROOT/work/$NUR_ARCH/mbedtls-$VER"; fi
TAR="$ROOT/work/mbedtls-$VER.tar.bz2"

if [ ! -f "$SRC/library/Makefile" ]; then
  mkdir -p "$ROOT/work"
  if [ ! -f "$TAR" ]; then
    echo ">> mbedTLS $VER yuklab olinmoqda..."
    curl -fSL -o "$TAR.part" "$URL"
    mv "$TAR.part" "$TAR"
  fi
  if [ "$VER" = "3.6.5" ]; then
    echo "$SHA256  $TAR" | sha256sum -c - >/dev/null || { echo "!! mbedTLS arxivi xeshi mos emas"; rm -f "$TAR"; exit 1; }
  fi
  mkdir -p "$(dirname "$SRC")"
  tar -C "$(dirname "$SRC")" -xjf "$TAR"
fi

echo ">> mbedTLS yig'ilmoqda..."
make -C "$SRC" -j"${JOBS:-$(nproc)}" CC="${CROSS}gcc" AR="${CROSS}ar" lib >/dev/null
echo ">> Tayyor: $SRC/library/libmbedtls.a"
