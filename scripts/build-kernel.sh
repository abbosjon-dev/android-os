#!/usr/bin/env bash
# Android Common Kernel'ni yuklab olib, QEMU uchun yig'adi.
#
#   NUR_ARCH=x86_64 (standart) → out/kernel/bzImage
#   NUR_ARCH=arm64             → out/arm64/kernel/Image  (cross-kompilyator: aarch64-linux-gnu-gcc)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/scripts/arch.sh"

ACK_BRANCH="${ACK_BRANCH:-android16-6.12}"
ACK_URL="${ACK_URL:-https://android.googlesource.com/kernel/common}"
KSRC="${KSRC:-$ROOT/work/kernel-$ACK_BRANCH}"
KOUT="$NUR_OUT/kernel"
JOBS="${JOBS:-$(nproc)}"

if [ ! -f "$KSRC/Makefile" ]; then
  echo ">> Android Common Kernel ($ACK_BRANCH) yuklab olinmoqda..."
  mkdir -p "$(dirname "$KSRC")"
  git clone --depth 1 -b "$ACK_BRANCH" "$ACK_URL" "$KSRC"
fi

case "$NUR_ARCH" in
  x86_64) KARCH=x86_64; DEFCONFIGS="x86_64_defconfig"; IMAGE=arch/x86/boot/bzImage; TARGET=bzImage ;;
  arm64)  KARCH=arm64;  DEFCONFIGS="defconfig virt.config"; IMAGE=arch/arm64/boot/Image; TARGET=Image ;;
esac
KMAKE=(make -C "$KSRC" O="$KOUT/build" ARCH="$KARCH")
[ -n "$CROSS" ] && KMAKE+=(CROSS_COMPILE="$CROSS")

mkdir -p "$KOUT/build"
echo ">> Konfiguratsiya ($NUR_ARCH): $DEFCONFIGS + common.fragment + qemu-$NUR_ARCH.fragment"
"${KMAKE[@]}" $DEFCONFIGS >/dev/null
ARCH="$KARCH" "$KSRC/scripts/kconfig/merge_config.sh" -m -O "$KOUT/build" "$KOUT/build/.config" \
  "$ROOT/config/kernel/common.fragment" "$ROOT/config/kernel/qemu-$NUR_ARCH.fragment" >/dev/null
"${KMAKE[@]}" olddefconfig >/dev/null

echo ">> Yig'ilmoqda ($JOBS ta oqim)..."
"${KMAKE[@]}" -j"$JOBS" "$TARGET"
cp "$KOUT/build/$IMAGE" "$KOUT/$TARGET"
echo ">> Tayyor: ${KOUT#$ROOT/}/$TARGET"
