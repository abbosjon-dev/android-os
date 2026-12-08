#!/usr/bin/env bash
# Android Common Kernel'ni yuklab olib, QEMU x86_64 uchun yig'adi.
# Natija: out/kernel/bzImage
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ACK_BRANCH="${ACK_BRANCH:-android16-6.12}"
ACK_URL="${ACK_URL:-https://android.googlesource.com/kernel/common}"
KSRC="${KSRC:-$ROOT/work/kernel-$ACK_BRANCH}"
KOUT="$ROOT/out/kernel"
FRAGMENT="$ROOT/config/kernel/qemu-x86_64.fragment"
JOBS="${JOBS:-$(nproc)}"

if [ ! -f "$KSRC/Makefile" ]; then
  echo ">> Android Common Kernel ($ACK_BRANCH) yuklab olinmoqda..."
  mkdir -p "$(dirname "$KSRC")"
  git clone --depth 1 -b "$ACK_BRANCH" "$ACK_URL" "$KSRC"
fi

mkdir -p "$KOUT/build"
echo ">> Konfiguratsiya: x86_64_defconfig + $(basename "$FRAGMENT")"
make -C "$KSRC" O="$KOUT/build" x86_64_defconfig >/dev/null
"$KSRC/scripts/kconfig/merge_config.sh" -m -O "$KOUT/build" \
  "$KOUT/build/.config" "$FRAGMENT" >/dev/null
make -C "$KSRC" O="$KOUT/build" olddefconfig >/dev/null

echo ">> Yig'ilmoqda ($JOBS ta oqim)..."
make -C "$KSRC" O="$KOUT/build" -j"$JOBS" bzImage
cp "$KOUT/build/arch/x86/boot/bzImage" "$KOUT/bzImage"
echo ">> Tayyor: out/kernel/bzImage"
