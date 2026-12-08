# Nur OS

**Android Common Kernel** ustida qurilgan, o'zimizning UI'ga ega mustaqil operatsion tizim.
Kernel'dan yuqoridagi hamma narsa — init, grafik qobiq, ilovalar — noldan yozilgan.
Android framework ham, Google xizmatlari ham yo'q.

> "Nur OS" — vaqtinchalik nom. Uni `system/ui/ui.h` (`OS_NAME`) va `system/init/init.c` ichida almashtirish mumkin.

<p>
<img src="docs/images/home.png" width="200">
<img src="docs/images/settings.png" width="200">
<img src="docs/images/calculator.png" width="200">
<img src="docs/images/monitor.png" width="200">
</p>

*(Rasmlar QEMU emulyatorida, Android Common Kernel 6.12 ustida ishlayotgan tizimdan olingan.)*

## Hozir nima bor (1-bosqich)

| Qism | Tavsif |
|---|---|
| **Kernel** | Android Common Kernel `android16-6.12`, QEMU uchun sozlangan (virtio-gpu, virtio-input, binder) |
| **init** | O'zimizning PID 1: fayl tizimlarini ulaydi, xizmatlarni ishga tushiradi va yiqilsa qayta ishga tushiradi, qayta yuklash va o'chirishni bajaradi |
| **shell** | O'zimizning grafik qobiq: 2D renderer (anti-aliasing, gradient, soya), Inter shrifti, sensorli ekran, animatsiyalar |
| **Ilovalar** | Soat (va sekundomer), Kalkulyator, Monitor (CPU, xotira, jarayonlar), Sozlamalar (tungi rejim, qurilma ma'lumoti, o'chirish), Haqida |

## Tez boshlash

Linux (Ubuntu/Debian) kerak:

```bash
sudo apt install build-essential flex bison bc libelf-dev libssl-dev cpio \
                 qemu-system-x86 busybox-static python3-pil

make          # kernel (bir marta, 5–20 daqiqa) va rootfs
make run      # QEMU oynasida ishga tushirish
```

**Boshqarish:** sichqoncha — barmoq. `Esc` yoki pastdagi chiziqqa bosish (yoki pastdan yuqoriga surish) — bosh ekranga qaytish.
Seriya konsolda (terminalda) debug uchun `busybox sh` ochiladi.

Boshqa buyruqlar:

| Buyruq | Nima qiladi |
|---|---|
| `make snapshots` | UI'ni QEMU'siz render qiladi va `out/snapshots/*.png` ga yozadi. Dizaynni tez tekshirish uchun |
| `make screenshot` | Tizimni ekransiz yuklaydi va `out/screenshot.png` ni oladi |
| `make run-serial` | Faqat seriya konsol bilan ishga tushirish |
| `tools/qemu_shot.py --tap X,Y` | Ekranga bosishni simulyatsiya qilib, rasm olish (avtomatik test) |

## Tuzilma

```
config/kernel/        kernel sozlamalari (defconfig ustiga fragment)
system/init/          init — PID 1
system/ui/            grafik qobiq
  gfx.c               2D grafika (SDF asosidagi anti-aliasing)
  font.c              matn (stb_truetype + glif keshi)
  display.c           ekran chiqishi (/dev/fb0)
  input.c             kiritish (evdev: sensor, sichqoncha, klaviatura)
  main.c              bosh ekran, oynalar, animatsiyalar, hodisalar sikli
  apps/               ichki ilovalar
scripts/              kernel, rootfs, QEMU skriptlari
tools/                test va skrinshot vositalari
assets/fonts/         Inter shrifti (SIL OFL)
third_party/stb/      stb_truetype (public domain)
docs/                 arxitektura va yo'l xaritasi
```

Batafsil: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) · [docs/ROADMAP.md](docs/ROADMAP.md)

## Litsenziyalar
- Kernel: GPL-2.0. Kernel'ga kiritilgan o'zgarishlar ochiq bo'lishi shart.
- Inter shrifti: SIL Open Font License 1.1 (`assets/fonts/OFL.txt`).
- stb_truetype: public domain / MIT.
- Loyihaning o'z kodi (init, UI): litsenziya hali tanlanmagan.
