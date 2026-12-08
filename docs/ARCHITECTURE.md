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
3. init `/proc`, `/sys`, `/dev` (devtmpfs), `/tmp`, `/data` va `binderfs` ni ulaydi.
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

## Ilova interfeysi

Hozircha ilovalar qobiq ichiga kompilyatsiya qilinadi (`app_t` tuzilmasi):
`open`, `draw`, `event`, `tick`. Keyingi bosqichda ilovalar alohida jarayonlarga
ajratiladi va qobiq bilan binder yoki o'zimizning IPC orqali gaplashadi
([ROADMAP](ROADMAP.md)).

## Nega fbdev, DRM emas?

1-bosqichda soddalik uchun DRM'ning fbdev emulyatsiyasi (`/dev/fb0`) ishlatildi.
Kompozitor yozilganda to'g'ridan-to'g'ri DRM/KMS'ga (dumb buffer, page flip, vsync)
o'tiladi. Haqiqiy telefonlarda ham aynan shu kerak bo'ladi.
