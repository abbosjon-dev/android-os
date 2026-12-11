# Arxitektura

```
┌──────────────────────────────────────────────────────────┐
│  Ilovalar: Soat · Kalkulyator · Monitor · Sozlamalar ... │  system/ui/apps/
├──────────────────────────────────────────────────────────┤
│  shell — grafik qobiq                                    │  system/ui/
│   bosh ekran · oynalar · animatsiya · ishoralar          │
│   gfx (2D renderer) · font · input · display             │
├──────────────────────────────────────────────────────────┤
│  init (PID 1) — xizmatlar, qayta ishga tushirish,        │  system/init/
│  o'chirish/qayta yuklash                                 │
╞══════════════════════════════════════════════════════════╡  ← kernel chegarasi
│  Android Common Kernel 6.12                              │  config/kernel/
│   DRM/KMS (virtio-gpu) · evdev · binder · tmpfs          │
└──────────────────────────────────────────────────────────┘
```

## Yuklanish jarayoni

1. QEMU (keyinchalik telefon bootloader'i) kernel va `initramfs.cpio.gz` ni xotiraga yuklaydi.
2. Kernel `/init` ni, ya'ni bizning init'ni PID 1 sifatida ishga tushiradi.
3. init `/proc`, `/sys`, `/dev` (devtmpfs), `/tmp` va `binderfs` ni ulaydi. `/data` birinchi virtio
   diskdan (`/dev/vda`, ext4) ulanadi; disk bo'lmasa vaqtinchalik tmpfs ishlatiladi.
4. init quyidagi xizmatlarni ishga tushiradi:
   - `shell`: grafik qobiq. Yiqilsa qayta ishga tushadi; tez-tez yiqilsa kutish vaqti oshadi.
   - `console`: seriya portda debug shell (busybox bo'lsa).
5. shell `/dev/fb0` ni ochadi, ekranni faollashtiradi, `/dev/input/event*` qurilmalarini topadi,
   logotipni ko'rsatadi va bosh ekranga o'tadi.

## Grafika

- **Renderer** (`gfx.c`) to'liq dasturiy, GPU ishlatmaydi. Shakllar SDF
  (signed distance field) orqali chiziladi, shuning uchun barcha qirralar silliq (anti-aliased).
- Har bir kadr xotiradagi bufer'ga chiziladi, keyin bitta nusxa bilan ekranga chiqariladi
  (double buffering).
- Ekran o'lchami 720 piksel kenglikka moslab chizilgan. `DP()` makrosi boshqa o'lchamlarga avtomatik masshtablaydi.
- Qayta chizish faqat kerak bo'lganda bo'ladi: kiritish, animatsiya, soniya almashishi.

## Kiritish

`input.c` evdev qurilmalarini turiga qarab ajratadi:
- **absolyut** (sensorli ekran, QEMU tablet): `ABS_X/Y` yoki `ABS_MT_POSITION_X/Y`;
- **nisbiy** (sichqoncha): kursor chiziladi;
- **klaviatura**: `KEY_*` hodisalari (`Esc` — bosh ekran, kalkulyatorda raqamlar).

## Ma'lumotlarni saqlash

| Yo'l | Nima saqlanadi |
|---|---|
| `/data/system/settings.conf` | Sozlamalar (`kalit=qiymat`): `dark_mode`, `animations` |
| `/data/notes/<id>.txt` | Eslatmalar (oddiy UTF-8 matn) |

Fayllar "atomik" yoziladi: avval vaqtinchalik faylga yoziladi, `fsync` qilinadi, keyin `rename`
bilan almashtiriladi. Shuning uchun tok o'chib qolsa ham fayl buzilmaydi. O'chirishda init
`/data` ni `umount` qiladi.

## Matn kiritish

Ekran klaviaturasi (`keyboard.c`) ham, jismoniy klaviatura ham ilovaga bir xil hodisalarni yuboradi:
- `EV_TEXT`: kiritilgan matn (UTF-8);
- `EV_KEY_PRESS`: `KEY_BACKSPACE`, `KEY_ENTER` kabi boshqaruv tugmalari.

Ilova klaviatura kerakligini `wants_keyboard()` orqali bildiradi. Shunda qobiq ilova sohasini
klaviatura balandligicha qisqartiradi.

## Ilova interfeysi

Hozircha ilovalar qobiq ichiga kompilyatsiya qilinadi (`app_t` tuzilmasi):
`open`, `close`, `draw`, `event`, `tick`, `wants_keyboard`. Keyingi bosqichda ilovalar alohida jarayonlarga
ajratiladi va qobiq bilan binder yoki o'zimizning IPC orqali gaplashadi
([ROADMAP](ROADMAP.md)).

## Nega fbdev, DRM emas?

1-bosqichda soddalik uchun DRM'ning fbdev emulyatsiyasi (`/dev/fb0`) ishlatildi.
Kompozitor yozilganda to'g'ridan-to'g'ri DRM/KMS'ga (dumb buffer, page flip, vsync)
o'tiladi. Haqiqiy telefonlarda ham aynan shu kerak bo'ladi.
