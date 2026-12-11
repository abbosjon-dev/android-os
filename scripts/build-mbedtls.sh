#!/usr/bin/env bash
# mbedTLS (TLS/HTTPS kutubxonasi) ni yuklab olib, statik yig'adi.
# Natija: work/mbedtls-$VER/library/lib{mbedtls,mbedx509,mbedcrypto}.a
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VER="${MBEDTLS_VER:-3.6.5}"
SHA256="4a11f1777bb95bf4ad96721cac945a26e04bf19f57d905f241fe77ebeddf46d8"
URL="https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$VER/mbedtls-$VER.tar.bz2"
SRC="$ROOT/work/mbedtls-$VER"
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
  tar -C "$ROOT/work" -xjf "$TAR"
fi

echo ">> mbedTLS yig'ilmoqda..."
make -C "$SRC" -j"${JOBS:-$(nproc)}" lib >/dev/null
echo ">> Tayyor: $SRC/library/libmbedtls.a"
