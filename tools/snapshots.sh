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

shot home
for app in clock calculator notes weather network monitor settings about store browser; do shot "$app" --open "$app"; done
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
shot settings-dark --open settings --tap 360,216
shot settings-apps --open settings --tap 360,420
shot settings-app-weather --open settings --tap 360,420 --tap 360,580
# Ruxsat so'rash oynasi (ruxsat hali berilmagan "disk")
NUR_DATA="$DIR/data-perm" shot perm-dialog --open weather
rm -rf "$DIR/data-perm"
shot panel --notify "Eslatma saqlandi" --panel
shot home-dark --notify "Yangi eslatma saqlandi"
