#!/usr/bin/env bash
# Nur OS ildiz fayl tizimini (initramfs) yig'adi.
#
#   /init                 — bizning init (PID 1)
#   /system/bin/shell     — grafik qobiq
#   /system/fonts/        — shriftlar
#   /bin/busybox, /bin/sh — faqat debug konsol uchun (ixtiyoriy)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/out"
FS="$OUT/rootfs"

rm -rf "$FS"
mkdir -p "$FS"/{bin,sbin,dev,proc,sys,tmp,run,data,etc,system/bin,system/fonts,system/etc}

install -m 0755 "$OUT/target/init"  "$FS/init"
install -m 0755 "$OUT/target/shell" "$FS/system/bin/shell"
install -m 0755 "$OUT/target/apphost" "$FS/system/bin/apphost"
install -m 0755 "$OUT/target/netd" "$FS/system/bin/netd"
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
VERSION="0.4"
ID=nur
EOF

# Debug konsol: busybox (statik) bo'lsa qo'shiladi.
BUSYBOX="${BUSYBOX:-$(command -v busybox || true)}"
if [ -n "$BUSYBOX" ] && file -L "$BUSYBOX" | grep -q "statically linked"; then
  install -m 0755 "$BUSYBOX" "$FS/bin/busybox"
  for app in sh ls cat ps top free df mount dmesg uname poweroff reboot kill killall pidof grep ip ifconfig route ping vi sleep echo; do
    ln -sf busybox "$FS/bin/$app"
  done
else
  echo "!! statik busybox topilmadi — debug konsol bo'lmaydi (apt install busybox-static)"
fi

# Ruxsatlarni root:root qilib arxivlash
(cd "$FS" && find . -print0 | sort -z | cpio --null -o -H newc --owner 0:0 --quiet) | gzip -9 > "$OUT/initramfs.cpio.gz"
echo ">> Tayyor: out/initramfs.cpio.gz ($(du -h "$OUT/initramfs.cpio.gz" | cut -f1))"
