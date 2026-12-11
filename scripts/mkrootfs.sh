#!/usr/bin/env bash
# Nur OS ildiz fayl tizimini (initramfs) yig'adi.
#
#   /init                 — bizning init (PID 1)
#   /system/bin/shell     — grafik qobiq
#   /system/fonts/        — shriftlar
#   /bin/busybox, /bin/sh — faqat debug konsol uchun (ixtiyoriy)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/scripts/arch.sh"
OUT="$NUR_OUT"
FS="$OUT/rootfs"

rm -rf "$FS"
mkdir -p "$FS"/{bin,sbin,dev,proc,sys,tmp,run,data,etc,system/bin,system/fonts,system/etc}

install -m 0755 "$OUT/target/init"  "$FS/init"
install -m 0755 "$OUT/target/shell" "$FS/system/bin/shell"
install -m 0755 "$OUT/target/apphost" "$FS/system/bin/apphost"
install -m 0755 "$OUT/target/netd" "$FS/system/bin/netd"
install -m 0755 "$OUT/target/pkg" "$FS/system/bin/pkg"
install -m 0644 "$ROOT"/assets/fonts/*.otf "$FS/system/fonts/"
install -m 0644 "$ROOT/assets/fonts/OFL.txt" "$FS/system/fonts/"

# HTTPS uchun ildiz sertifikatlar (Mozilla CA to'plami, kompyuterning ca-certificates paketidan).
CACERTS="${CACERTS:-/etc/ssl/certs/ca-certificates.crt}"
if [ -f "$CACERTS" ]; then
  mkdir -p "$FS/system/etc/security"
  install -m 0644 "$CACERTS" "$FS/system/etc/security/cacerts.pem"
else
  echo "!! $CACERTS topilmadi — HTTPS ishlamaydi (apt install ca-certificates)"
fi

cat > "$FS/system/etc/os-release" <<EOF
NAME="Nur OS"
VERSION="0.5"
ID=nur
EOF

# Do'kon uchun ilovalar ombori. Standart: QEMU'dan kompyuterdagi `make serve-repo`.
echo "${STORE_URL:-http://10.0.2.2:8765}" > "$FS/system/etc/store_url"

# Debug konsol: busybox (statik) bo'lsa qo'shiladi.
if [ "$NUR_ARCH" = x86_64 ]; then
  BUSYBOX="${BUSYBOX:-$(command -v busybox || true)}"
else
  BUSYBOX="${BUSYBOX:-$("$ROOT/scripts/fetch-busybox.sh")}"
fi
if [ -n "$BUSYBOX" ] && [ -f "$BUSYBOX" ] && file -L "$BUSYBOX" | grep -q "statically linked"; then
  install -m 0755 "$BUSYBOX" "$FS/bin/busybox"
  for app in sh ls cat ps top free df mount dmesg uname poweroff reboot kill killall pidof grep ip ifconfig route ping vi sleep echo wget tail head; do
    ln -sf busybox "$FS/bin/$app"
  done
else
  echo "!! statik busybox topilmadi — debug konsol bo'lmaydi (apt install busybox-static)"
fi

# Ruxsatlarni root:root qilib arxivlash
(cd "$FS" && find . -print0 | sort -z | cpio --null -o -H newc --owner 0:0 --quiet) | gzip -9 > "$OUT/initramfs.cpio.gz"
echo ">> Tayyor: ${OUT#$ROOT/}/initramfs.cpio.gz ($(du -h "$OUT/initramfs.cpio.gz" | cut -f1))"
