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
install -m 0755 "$OUT/target/wifid" "$FS/system/bin/wifid"
install -m 0755 "$OUT/target/pkg" "$FS/system/bin/pkg"
install -m 0644 "$ROOT"/assets/fonts/*.otf "$FS/system/fonts/"
install -m 0644 "$ROOT/assets/fonts/OFL.txt" "$FS/system/fonts/"
# Namunaviy musiqa (Musiqa ilovasi /system/media ni ham ko'radi)
mkdir -p "$FS/system/media"
install -m 0644 "$ROOT"/assets/media/* "$FS/system/media/"

# HTTPS uchun ildiz sertifikatlar (Mozilla CA to'plami, kompyuterning ca-certificates paketidan).
CACERTS="${CACERTS:-/etc/ssl/certs/ca-certificates.crt}"
if [ -f "$CACERTS" ]; then
  mkdir -p "$FS/system/etc/security"
  install -m 0644 "$CACERTS" "$FS/system/etc/security/cacerts.pem"
else
  echo "!! $CACERTS topilmadi — HTTPS ishlamaydi (apt install ca-certificates)"
fi
# Sinov ombori CA'si (make serve-repo). Haqiqiy chiqarishda: NUR_DEV_CA=0.
if [ "${NUR_DEV_CA:-1}" = 1 ] && [ -n "${REPO_CA:-}" ] && [ -f "$REPO_CA" ]; then
  cat "$REPO_CA" >> "$FS/system/etc/security/cacerts.pem"
fi

# Ishonchli ilova mualliflari (pkg faqat shular imzolagan paketlarni o'rnatadi).
mkdir -p "$FS/system/etc/pkg"
{
  echo "# <ochiq kalit SHA-256> <muallif nomi>"
  if [ -n "${DEV_KEY:-}" ] && [ -f "$DEV_KEY" ] && [ -x "${NURPKG:-}" ]; then
    echo "$("$NURPKG" fingerprint "$DEV_KEY") Nur OS namunalari"
  fi
  if [ -f "$ROOT/config/pkg-trusted" ]; then grep -v '^#' "$ROOT/config/pkg-trusted" || true; fi
} > "$FS/system/etc/pkg/trusted"

# Ishonchli omborlar (do'kon index.txt.sig imzosini shu kalitlar bilan tekshiradi).
{
  echo "# <ombor kaliti SHA-256> <ombor nomi>"
  if [ -n "${REPO_KEY:-}" ] && [ -f "$REPO_KEY" ] && [ -x "${NURPKG:-}" ]; then
    echo "$("$NURPKG" fingerprint "$REPO_KEY") Nur OS sinov ombori"
  fi
  if [ -f "$ROOT/config/pkg-repos" ]; then grep -v '^#' "$ROOT/config/pkg-repos" || true; fi
} > "$FS/system/etc/pkg/repos"

# Nomlar: sinov ombori QEMU'da kompyuterning o'zida (10.0.2.2)
printf '127.0.0.1 localhost\n10.0.2.2 repo.nur.test\n' > "$FS/etc/hosts"

cat > "$FS/system/etc/os-release" <<EOF
NAME="Nur OS"
VERSION="2.1"
ID=nur
EOF

# Do'kon uchun ilovalar ombori. Standart: QEMU'dan kompyuterdagi `make serve-repo`.
echo "${STORE_URL:-https://repo.nur.test:8765}" > "$FS/system/etc/store_url"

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

# Wi-Fi sinovi (faqat QEMU x86_64): mac80211_hwsim ikkinchi radiosi (wlan1) da hostapd
# WPA2 kirish nuqtasi va udhcpd. Odatiy tasvirga kirmaydi.
if [ "${NUR_TEST_WIFI:-0}" = 1 ] && [ "$NUR_ARCH" = x86_64 ] && [ -x /usr/sbin/hostapd ] && [ -x "$FS/bin/busybox" ]; then
  mkdir -p "$FS/test/lib"
  install -m 0755 /usr/sbin/hostapd "$FS/test/hostapd"
  for lib in $(ldd /usr/sbin/hostapd | grep -o '/[^ ]*'); do cp -L "$lib" "$FS/test/lib/"; done
  cat > "$FS/test/hostapd.conf" <<'EOC'
interface=wlan1
driver=nl80211
ssid=NurTest
hw_mode=g
channel=6
wpa=2
wpa_passphrase=nurparol123
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
EOC
  cat > "$FS/test/hostapd-open.conf" <<'EOC'
interface=wlan2
driver=nl80211
ssid=Ochiq Kafe
hw_mode=g
channel=11
EOC
  cat > "$FS/test/hostapd-wpa3.conf" <<'EOC'
interface=wlan3
driver=nl80211
ssid=Nur WPA3
hw_mode=g
channel=1
wpa=2
wpa_key_mgmt=SAE
rsn_pairwise=CCMP
ieee80211w=2
sae_password=uchinchiavlod
sae_pwe=0
sae_groups=19
EOC
  cat > "$FS/test/hostapd-hidden.conf" <<'EOC'
interface=wlan4
driver=nl80211
ssid=Maxfiy Nur
ignore_broadcast_ssid=1
hw_mode=g
channel=3
wpa=2
wpa_passphrase=yashirin123
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
EOC
  cat > "$FS/test/udhcpd-hidden.conf" <<'EOC'
start 192.168.79.100
end 192.168.79.150
interface wlan4
option subnet 255.255.255.0
option router 192.168.79.1
option dns 192.168.79.1
option lease 600
lease_file /run/udhcpd/leases4
pidfile /run/udhcpd/hidden.pid
EOC
  cat > "$FS/test/udhcpd-wpa3.conf" <<'EOC'
start 192.168.78.100
end 192.168.78.150
interface wlan3
option subnet 255.255.255.0
option router 192.168.78.1
option dns 192.168.78.1
option lease 600
lease_file /run/udhcpd/leases3
pidfile /run/udhcpd/wpa3.pid
EOC
  cat > "$FS/test/udhcpd.conf" <<'EOC'
start 192.168.77.100
end 192.168.77.150
interface wlan1
option subnet 255.255.255.0
option router 192.168.77.1
option dns 192.168.77.1
option lease 600
lease_file /run/udhcpd/leases
EOC
  cat > "$FS/test/wifi-ap.sh" <<'EOC'
#!/bin/sh
# wlan0 — Nur OS (wifid), wlan1 — WPA2 AP "NurTest", wlan2 — ochiq AP "Ochiq Kafe",
# wlan3 — WPA3-SAE AP "Nur WPA3" (mac80211_hwsim.radios=4 bilan),
# wlan4 — yashirin WPA2 AP "Maxfiy Nur" (radios=5 bilan).
LD=$(ls /test/lib/ld-linux* | head -n1)
mkdir -p /run/udhcpd && touch /run/udhcpd/leases /run/udhcpd/leases3 /run/udhcpd/leases4
# AP va mijoz bitta yadroda: bir-birining manzilidan kelgan paketlarni "o'zimizniki" deb tashlamasin
for c in all default wlan0 wlan1 wlan2 wlan3 wlan4; do
  echo 1 > /proc/sys/net/ipv4/conf/$c/accept_local 2>/dev/null
  echo 0 > /proc/sys/net/ipv4/conf/$c/rp_filter 2>/dev/null
done
ip link set wlan1 up && ip addr add 192.168.77.1/24 dev wlan1
busybox udhcpd -f /test/udhcpd.conf &
[ -e /sys/class/net/wlan2 ] && "$LD" --library-path /test/lib /test/hostapd -B /test/hostapd-open.conf
if [ -e /sys/class/net/wlan3 ]; then
  ip link set wlan3 up && ip addr add 192.168.78.1/24 dev wlan3
  busybox udhcpd -f /test/udhcpd-wpa3.conf &
  "$LD" --library-path /test/lib /test/hostapd -B /test/hostapd-wpa3.conf
fi
if [ -e /sys/class/net/wlan4 ]; then
  ip link set wlan4 up && ip addr add 192.168.79.1/24 dev wlan4
  busybox udhcpd -f /test/udhcpd-hidden.conf &
  "$LD" --library-path /test/lib /test/hostapd -B /test/hostapd-hidden.conf
fi
exec "$LD" --library-path /test/lib /test/hostapd /test/hostapd.conf
EOC
  chmod 0755 "$FS/test/wifi-ap.sh"
  echo ">> Wi-Fi sinov AP'lari qo'shildi (NurTest / nurparol123, Nur WPA3 / uchinchiavlod, yashirin Maxfiy Nur / yashirin123)"
fi

# Ruxsatlarni root:root qilib arxivlash
(cd "$FS" && find . -print0 | sort -z | cpio --null -o -H newc --owner 0:0 --quiet) | gzip -9 > "$OUT/initramfs.cpio.gz"
echo ">> Tayyor: ${OUT#$ROOT/}/initramfs.cpio.gz ($(du -h "$OUT/initramfs.cpio.gz" | cut -f1))"
