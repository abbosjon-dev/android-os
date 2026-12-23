#!/usr/bin/env bash
# Nur OS'ni QEMU emulyatorida ishga tushiradi.
#
#   scripts/run-qemu.sh              — oynada (sichqoncha = barmoq)
#   scripts/run-qemu.sh --headless   — ekransiz, faqat seriya konsol
#
# Qo'shimcha QEMU argumentlarini QEMU_EXTRA orqali berish mumkin.
# Ekran o'lchami: WIDTH va HEIGHT (standart 720x1440, telefon kabi).
# Arxitektura: NUR_ARCH=arm64 — ARM64 ("virt" mashinasi) emulyatsiyasi.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/scripts/arch.sh"
KERNEL="$KERNEL_IMAGE"
INITRD="$NUR_OUT/initramfs.cpio.gz"
WIDTH="${WIDTH:-720}"
HEIGHT="${HEIGHT:-1440}"
MEM="${MEM:-1024}"
DATA_IMG="${DATA_IMG:-$NUR_OUT/data.img}"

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

case "$NUR_ARCH" in
  x86_64)
    QEMU=qemu-system-x86_64
    MACHINE=(-vga none)
    CONSOLE=ttyS0
    ACCEL=(-accel tcg)
    if [ -w /dev/kvm ] && [ "$(uname -m)" = x86_64 ]; then ACCEL=(-accel kvm -cpu host); fi
    ;;
  arm64)
    QEMU=qemu-system-aarch64
    MACHINE=(-machine virt)
    CONSOLE=ttyAMA0
    ACCEL=(-accel tcg -cpu max)
    if [ -w /dev/kvm ] && [ "$(uname -m)" = aarch64 ]; then ACCEL=(-accel kvm -cpu host); fi
    ;;
esac

# Ko'p barmoqli sensor (QEMU 8.0+)
MTOUCH=()
if "$QEMU" -device help 2>/dev/null | grep -q virtio-multitouch-pci; then MTOUCH=(-device virtio-multitouch-pci,id=mt); fi

# Ovoz (virtio-sound, QEMU 8.2+). NUR_AUDIODEV — QEMU -audiodev qiymati (id siz), masalan
# "pa", "pipewire", "coreaudio", "wav,path=out.wav" yoki "none". Standart: tizimga qarab.
AUDIO=()
if "$QEMU" -device help 2>/dev/null | grep -q virtio-sound-pci; then
  AD="${NUR_AUDIODEV:-}"
  if [ -z "$AD" ]; then
    case "$(uname -s)" in
      Darwin) AD=coreaudio ;;
      *) if [ -S "${XDG_RUNTIME_DIR:-/nonexistent}/pulse/native" ]; then AD=pa; else AD=none; fi ;;
    esac
  fi
  AUDIO=(-audiodev "${AD%%,*},id=snd0${AD#"${AD%%,*}"}" -device virtio-sound-pci,audiodev=snd0)
fi

exec "$QEMU" \
  "${ACCEL[@]}" "${MACHINE[@]}" -m "$MEM" -smp 2 \
  -kernel "$KERNEL" -initrd "$INITRD" \
  -append "console=$CONSOLE quiet loglevel=3 ${KERNEL_ARGS:-}" \
  -drive file="$DATA_IMG",if=none,id=data,format=raw -device virtio-blk-pci,drive=data \
  -device virtio-gpu-pci,xres="$WIDTH",yres="$HEIGHT" \
  -netdev user,id=net0 -device virtio-net-pci,netdev=net0 \
  -device virtio-tablet-pci,id=tablet \
  "${MTOUCH[@]}" \
  "${AUDIO[@]}" \
  -device virtio-keyboard-pci \
  -serial "${QEMU_SERIAL:-mon:stdio}" \
  "${DISPLAY_ARGS[@]}" \
  ${QEMU_EXTRA:-}
