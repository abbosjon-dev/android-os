#!/usr/bin/env bash
# UI'ni QEMU'siz render qilib, har bir ekranning PNG rasmini out/snapshots/ ga yozadi.
# Kod o'zgarganda ekranlarni tez tekshirish uchun.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/out/host/shell"
DIR="$ROOT/out/snapshots"
mkdir -p "$DIR"
export NUR_FONTS="$ROOT/assets/fonts"
# Har safar toza "disk" (/data o'rniga)
export NUR_DATA="$DIR/data"
rm -rf "$NUR_DATA"
# Internet ruxsatlari oldindan berilgan (ruxsat oynasi alohida rasmda)
mkdir -p "$NUR_DATA/system"
printf 'weather internet 1\nnetwork internet 1\nstore internet 1\nbrowser internet 1\n' > "$NUR_DATA/system/permissions.conf"

shot() { # nom, argumentlar...
  local name="$1"; shift
  "$BIN" --snapshot "$DIR/$name.ppm" "$@"
  python3 -c "from PIL import Image; import sys; Image.open(sys.argv[1]).save(sys.argv[2])" "$DIR/$name.ppm" "$DIR/$name.png"
  rm -f "$DIR/$name.ppm"
  echo "  $name.png"
}

# Wi-Fi: wifid holat fayllari namunasi (haqiqiy ulanish QEMU'da sinaladi)
export NUR_WIFI_DIR="$DIR/wifi"
mkdir -p "$NUR_WIFI_DIR"
printf 'enabled=1\nstate=connected\niface=wlan0\nssid=4e757254657374\nbssid=02:00:00:00:01:00\nsignal=-52\nip=192.168.77.126\nerror=\n' > "$NUR_WIFI_DIR/wifi"
printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
  4e757254657374 02:00:00:00:01:00 -52 1 2437 1 1 \
  4f63686971204b616665 02:00:00:00:02:00 -64 0 2462 0 0 \
  55796461676920576946692d3547 02:00:00:00:03:00 -71 1 5180 0 0 \
  4d616b746162 02:00:00:00:04:00 -83 2 2412 0 0 > "$NUR_WIFI_DIR/wifi_scan"

shot home
for app in clock calculator notes weather network monitor settings about store browser calendar; do shot "$app" --open "$app"; done
shot home-page2 --swipe 600,900,100,900 --wait 1
# Musiqa: namunaviy qo'shiqlar (assets/media), ijro va "hozir yangramoqda" (ovoz faylga yoziladi)
export NUR_MUSIC_DIR="$ROOT/assets/media" NUR_AUDIO_WAV="$DIR/audio.wav"
shot music --open music --wait 2
NUR_MUSIC_PLAY=1 shot music-playing --open music --wait 3
NUR_MUSIC_PLAY=1 NUR_MUSIC_VIEW=0 shot music-list-playing --open music --wait 3
NUR_MUSIC_PLAY=1 shot music-panel --open music --wait 3 --panel
NUR_MUSIC_PLAY=1 shot lock-music --open music --wait 3 --lock
shot settings-sound --open settings --tap 360,730
# Brauzer: <audio> va Web Audio (vaqtinchalik mahalliy HTTP server)
WEB="$(mktemp -d)"
cp "$ROOT/tools/web/audio-demo.html" "$ROOT/tools/web/webaudio-demo.html" "$ROOT/tools/web/sticky-demo.html" "$ROOT"/assets/media/*.mp3 "$ROOT"/assets/media/*.ogg "$ROOT"/assets/media/*.wav "$WEB/"
python3 -m http.server 8799 --bind 127.0.0.1 --directory "$WEB" >/dev/null 2>&1 &
WEBPID=$!
sleep 1
NUR_BROWSER_URL=http://127.0.0.1:8799/audio-demo.html shot browser-audio --open browser --wait 3
NUR_BROWSER_URL=http://127.0.0.1:8799/audio-demo.html shot browser-audio-panel --open browser --wait 3 --panel
NUR_BROWSER_URL="http://127.0.0.1:8799/webaudio-demo.html#demo" shot browser-webaudio --open browser --wait 1.2
NUR_BROWSER_URL=http://127.0.0.1:8799/sticky-demo.html shot browser-sticky --open browser --wait 1 --swipe 360,1200,360,900 --wait 1.5
kill $WEBPID 2>/dev/null || true
rm -rf "$WEB"
unset NUR_MUSIC_DIR NUR_AUDIO_WAV
rm -f "$DIR/audio.wav"
# Kalkulyator: 12 × 3 = ni bosish (720x1440 koordinatalarida)
shot calculator-12x3 --open calculator --tap 101,1056 --tap 268,1056 --tap 602,736 --tap 435,1056 --tap 602,1222
# Eslatma: + tugmasi, matn yozish (klaviatura ochiq)
shot notes-edit --open notes --tap 646,120 --text $'Xarid roʻyxati\nNon, sut, tuxum va olma. Ertaga ertalab bozorga borish kerak.'
# Matnni belgilash (uzoq bosish) va menyu; kirill klaviaturasi
shot notes-select --open notes --tap 646,120 --text $'Xarid roʻyxati\nNon, sut, tuxum va olma.' --hold 300,236
shot keyboard-cyrillic --open notes --tap 646,120 --tap 138,1316 --text 'Салом, дунё!'
"$BIN" --snapshot /dev/null --open notes --tap 646,120 --tap 138,1316 >/dev/null  # lotinga qaytarish
# Yozib, "‹ Eslatmalar" bilan saqlash; so'ng ro'yxat (diskdan o'qiladi)
"$BIN" --snapshot /dev/null --open notes --tap 646,120 --text $'Xarid roʻyxati\nNon, sut, tuxum va olma.' --tap 142,104 >/dev/null
"$BIN" --snapshot /dev/null --open notes --tap 646,120 --text $'Gʻoyalar\nOS uchun yangi ilovalar: ob-havo, kalendar.' --tap 142,104 >/dev/null
shot notes-list --open notes
shot settings-dark --open settings --tap 360,324
shot settings-apps --open settings --tap 360,536
shot settings-app-weather --open settings --tap 360,536 --tap 360,760
shot settings-wifi --open settings --tap 360,208
shot settings-wifi-password --open settings --tap 360,208 --tap 360,912 --text nurparol1
# Ruxsat so'rash oynasi (ruxsat hali berilmagan "disk")
NUR_DATA="$DIR/data-perm" shot perm-dialog --open weather
rm -rf "$DIR/data-perm"
shot panel --notify "Eslatma saqlandi" --panel
shot home-dark --notify "Yangi eslatma saqlandi"
# Qulf ekrani (alohida "disk": PIN faqat shu yerda o'rnatiladi)
NUR_DATA="$DIR/data-lock" shot lock --lock
NUR_DATA="$DIR/data-lock" shot lock-pin --pin 2580 --lock --swipe 360,1300,360,700 --text 25
NUR_DATA="$DIR/data-lock" shot lock-wrong --lock --swipe 360,1300,360,700 --text 1111 --key 28
NUR_DATA="$DIR/data-lock" shot settings-lock --lock --swipe 360,1300,360,700 --text 2580 --key 28 --open settings --tap 360,600
rm -rf "$DIR/data-lock"
