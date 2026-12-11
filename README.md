# Nur OS

**Android Common Kernel** ustida qurilgan, o'zimizning UI'ga ega mustaqil operatsion tizim.
Kernel'dan yuqoridagi hamma narsa — init, grafik qobiq, ilovalar — noldan yozilgan.
Android framework ham, Google xizmatlari ham yo'q.

> "Nur OS" — vaqtinchalik nom. Uni `system/ui/ui.h` (`OS_NAME`) va `system/init/init.c` ichida almashtirish mumkin.

<p>
<img src="docs/images/home.png" width="200">
<img src="docs/images/store.png" width="200">
<img src="docs/images/valyuta.png" width="200">
<img src="docs/images/perm-dialog.png" width="200">
<img src="docs/images/app-detail.png" width="200">
<img src="docs/images/weather.png" width="200">
<img src="docs/images/network.png" width="200">
<img src="docs/images/crash.png" width="200">
<img src="docs/images/permissions.png" width="200">
<img src="docs/images/notes-keyboard.png" width="200">
<img src="docs/images/panel.png" width="200">
<img src="docs/images/monitor-dark.png" width="200">
</p>

*(Rasmlar QEMU emulyatorida (x86_64 va arm64), Android Common Kernel 6.12 ustida ishlayotgan tizimdan olingan.)*

## Hozir nima bor (v0.5)

| Qism | Tavsif |
|---|---|
| **Kernel** | Android Common Kernel `android16-6.12`, QEMU uchun sozlangan (virtio-gpu, virtio-input, binder). **x86_64 va arm64** |
| **init** | O'zimizning PID 1: fayl tizimlarini ulaydi, xizmatlarni ishga tushiradi va yiqilsa qayta ishga tushiradi, qayta yuklash va o'chirishni bajaradi |
| **shell** | O'zimizning grafik qobiq va kompozitor: 2D renderer (anti-aliasing, gradient, soya), Inter shrifti, sensorli ekran, animatsiyalar |
| **Ekran (DRM/KMS)** | To'g'ridan-to'g'ri DRM/KMS: dumb buffer, page flip, vsync. DRM bo'lmasa `/dev/fb0` ga qaytadi |
| **Alohida jarayonlar** | Har bir ilova o'z jarayonida (`apphost`) ishlaydi. Ilova qulasa, faqat o'zi yopiladi: qobiq ishlashda davom etadi va "… kutilmaganda toʻxtadi" degan bildirishnoma chiqaradi |
| **Tarmoq** | `netd`: o'zimizning DHCP klienti (IP, shlyuz, DNS). O'zimizning DNS resolver va HTTP/1.1 klienti |
| **HTTPS** | TLS 1.3 / 1.2 (mbedTLS), sertifikatlar har doim tekshiriladi (Mozilla CA to'plami). Yo'naltirishlarga (301/302) ergashadi |
| **Ilovalar xavfsizligi** | Har bir ilova o'z uid'i bilan (10000+), faqat o'z papkasiga (`/data/app/<id>`) yoza oladi. seccomp xavfli tizim chaqiruvlarini bloklaydi. Ruxsatlar: `Internet` (yo'q bo'lsa — ilova tarmoqdan butunlay uzilgan), `Tizim` (qayta yuklash/o'chirish) |
| **Ruxsat so'rash** | Ilova birinchi ochilganda Internet ruxsati so'raladi. Sozlamalar → Ilovalar va ruxsatlar: ruxsatni o'chirib qo'yish va ilovani o'chirish |
| **Paketlar** | `.nurpkg` — ECDSA P-256 bilan imzolangan paket. `pkg` o'rnatuvchisi imzo, arxitektura, kalit mosligi va versiyani tekshiradi |
| **Do'kon** | Ombordan (`index.txt`) ilovalar ro'yxatini oladi, yuklab oladi va o'rnatadi/yangilaydi |
| **SDK** | `libnur.a` + sarlavhalar, `nurpkg` vositasi va namuna ilova **Valyuta** (Markaziy bank kurslari). Qarang: [sdk/README.md](sdk/README.md) |
| **Doimiy xotira** | `/data` alohida diskda (ext4). Sozlamalar va eslatmalar qayta yuklashdan keyin ham saqlanib qoladi |
| **Ekran klaviaturasi** | O'zbek lotin alifbosi (`oʻ`, `gʻ` tugmalari bilan), katta harf, raqam/belgilar sahifasi |
| **Tezkor panel** | Yuqoridan pastga surilganda ochiladi: tungi rejim, animatsiyalar, bildirishnomalar |
| **Bildirishnomalar** | Ekran tepasida qisqa banner va paneldagi ro'yxat |
| **Ilovalar** | Soat (sekundomer bilan), Kalkulyator, Eslatmalar, **Ob-havo** (internetdan, 8 ta shahar), **Tarmoq** (holat va internetni tekshirish), Monitor (CPU, xotira, jarayonlar), Sozlamalar, Haqida, **Do'kon** |

## Tez boshlash

Linux (Ubuntu/Debian) kerak:

```bash
sudo apt install build-essential flex bison bc libelf-dev libssl-dev cpio curl \
                 qemu-system-x86 busybox-static python3-pil ca-certificates

make          # kernel (bir marta, 5–20 daqiqa), mbedTLS va rootfs
make run      # QEMU oynasida ishga tushirish
```

**arm64** (telefonlar arxitekturasi) — `qemu-system-aarch64` da:

```bash
sudo apt install gcc-aarch64-linux-gnu qemu-system-arm

make ARCH=arm64          # out/arm64/: kernel Image, rootfs (busybox avtomatik yuklab olinadi)
make ARCH=arm64 run      # KVM'siz emulyatsiya — sekinroq yuklanadi
```

**Do'kon va ilovalar:**

```bash
make serve-repo          # namuna ilovalarni yig'ib, imzolab, omborni ochadi (alohida terminalda)
make run                 # Do'kon ilovasida "Valyuta" paydo bo'ladi
```

**Boshqarish:** sichqoncha barmoq o'rnida ishlaydi.
- Pastdagi chiziqqa bosish, pastdan yuqoriga surish yoki `Esc` — bosh ekranga qaytish.
- Ekranning eng tepasidan pastga surish — tezkor panel.
- Kompyuter klaviaturasida ham yozish mumkin (Eslatmalarda).

Seriya konsolda (terminalda) debug uchun `busybox sh` ochiladi.

Boshqa buyruqlar:

| Buyruq | Nima qiladi |
|---|---|
| `make snapshots` | UI'ni QEMU'siz render qiladi va `out/snapshots/*.png` ga yozadi. Dizaynni tez tekshirish uchun |
| `make screenshot` | Tizimni ekransiz yuklaydi va `out/screenshot.png` ni oladi |
| `make run-serial` | Faqat seriya konsol bilan ishga tushirish |
| `tools/qemu_shot.py --tap X,Y --swipe X0,Y0,X1,Y1` | Bosish va surishni simulyatsiya qilib, rasm olish (avtomatik test) |
| `tools/qemu_shot.py --keys "matn"` | Klaviaturada matn yozish (test uchun) |
| `tools/qemu_shot.py --sh "buyruq"` | Test paytida seriya konsolda buyruq bajarish (masalan, `killall -SEGV calculator`) |
| `make reset-data` | `/data` diskini (`out/data.img`) o'chirib, toza holatdan boshlash |
| `make sdk` | `out/sdk/` — ilova yozish uchun kutubxona va sarlavhalar |
| `make repo` | `sdk/examples/*` ni yig'ib, `out/repo/<arch>/` ga imzolangan paketlar va `index.txt` yozadi |
| `make serve-repo` | Omborni `127.0.0.1:8765` da ochadi (QEMU ichidan `10.0.2.2:8765`) |
| `ARCH=arm64` | Har qanday buyruq bilan: arm64 uchun yig'ish/ishga tushirish |

## Tuzilma

```
config/kernel/        kernel sozlamalari: common + qemu-x86_64 / qemu-arm64 fragmentlari
system/init/          init — PID 1
system/netd/          tarmoq xizmati (DHCP klienti)
system/ui/            grafik qobiq va ilova xosti
  gfx.c               2D grafika (SDF asosidagi anti-aliasing)
  font.c              matn (stb_truetype + glif keshi)
  display.c           ekran chiqishi (DRM/KMS, zaxira: /dev/fb0)
  input.c             kiritish (evdev: sensor, sichqoncha, klaviatura)
  keyboard.c          ekran klaviaturasi
  prefs.c             doimiy sozlamalar (/data/system/settings.conf)
  notify.c            bildirishnomalar
  net.c               tarmoq holati, DNS, HTTP/HTTPS klienti
  sandbox.c           ilovalarni cheklash: uid, ruxsatlar, seccomp
  perms.c             foydalanuvchi bergan ruxsatlar (/data/system/permissions.conf)
  pkgdb.c             o'rnatilgan ilovalar ro'yxati (/data/pkg)
  runtime.c           ilova ish sikli (nur_app_run) — SDK'ning kirish nuqtasi
  ipc.h               qobiq ↔ ilova protokoli
  apphost.c           ichki ilovani alohida jarayonda ishga tushiradi
  main.c              qobiq: bosh ekran, kompozitsiya, tezkor panel, jarayonlarni boshqarish
  apps/               ichki ilovalar
system/pkg/           paket formati (pkgfmt.c) va o'rnatuvchi (pkg)
sdk/                  SDK qo'llanmasi va namuna ilovalar (examples/valyuta)
scripts/              kernel, rootfs, QEMU skriptlari (arch.sh — x86_64/arm64)
tools/                nurpkg (paket yasash), test va skrinshot vositalari
assets/fonts/         Inter shrifti (SIL OFL)
third_party/stb/      stb_truetype (public domain)
docs/                 arxitektura va yo'l xaritasi
```

Batafsil: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) · [docs/ROADMAP.md](docs/ROADMAP.md)

## Litsenziyalar
- Kernel: GPL-2.0. Kernel'ga kiritilgan o'zgarishlar ochiq bo'lishi shart.
- Inter shrifti: SIL Open Font License 1.1 (`assets/fonts/OFL.txt`).
- stb_truetype: public domain / MIT.
- mbedTLS: Apache-2.0 (build vaqtida yuklab olinadi, `scripts/build-mbedtls.sh`).
- CA sertifikatlar: Mozilla CA to'plami (MPL-2.0), kompyuterning `ca-certificates` paketidan olinadi.
- Loyihaning o'z kodi (init, UI): litsenziya hali tanlanmagan.
