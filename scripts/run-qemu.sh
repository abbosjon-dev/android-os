#!/usr/bin/env bash
# Nur OS'ni QEMU emulyatorida ishga tushiradi.
#
#   scripts/run-qemu.sh              — oynada (sichqoncha = barmoq)
#   scripts/run-qemu.sh --headless   — ekransiz, faqat seriya konsol
#
# Qo'shimcha QEMU argumentlarini QEMU_EXTRA orqali berish mumkin.
# Ekran o'lchami: WIDTH va HEIGHT (standart 720x1440, telefon kabi).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
KERNEL="$ROOT/out/kernel/bzImage"
INITRD="$ROOT/out/initramfs.cpio.gz"
WIDTH="${WIDTH:-720}"
HEIGHT="${HEIGHT:-1440}"
MEM="${MEM:-1024}"

DISPLAY_ARGS=(-display "${QEMU_DISPLAY:-gtk,zoom-to-fit=on}")
if [ "${1:-}" = "--headless" ]; then
  DISPLAY_ARGS=(-display none)
fi

ACCEL=(-accel tcg)
if [ -w /dev/kvm ]; then ACCEL=(-accel kvm -cpu host); fi

exec qemu-system-x86_64 \
  "${ACCEL[@]}" -m "$MEM" -smp 2 \
  -kernel "$KERNEL" -initrd "$INITRD" \
  -append "console=ttyS0 quiet loglevel=3" \
  -vga none \
  -device virtio-gpu-pci,xres="$WIDTH",yres="$HEIGHT" \
  -device virtio-tablet-pci \
  -device virtio-keyboard-pci \
  -serial mon:stdio \
  -no-reboot \
  "${DISPLAY_ARGS[@]}" \
  ${QEMU_EXTRA:-}
