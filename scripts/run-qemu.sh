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
DATA_IMG="${DATA_IMG:-$ROOT/out/data.img}"

# Foydalanuvchi ma'lumotlari uchun disk (/data). Bir marta yaratiladi va saqlanib qoladi.
# Tozalash uchun: make reset-data
if [ ! -f "$DATA_IMG" ]; then
  echo ">> /data diski yaratilmoqda: $DATA_IMG (512 MB, ext4)"
  truncate -s 512M "$DATA_IMG"
  mkfs.ext4 -q -F -L nurdata "$DATA_IMG"
fi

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
  -drive file="$DATA_IMG",if=virtio,format=raw \
  -device virtio-gpu-pci,xres="$WIDTH",yres="$HEIGHT" \
  -netdev user,id=net0 -device virtio-net-pci,netdev=net0 \
  -device virtio-tablet-pci \
  -device virtio-keyboard-pci \
  -serial "${QEMU_SERIAL:-mon:stdio}" \
  -no-reboot \
  "${DISPLAY_ARGS[@]}" \
  ${QEMU_EXTRA:-}
