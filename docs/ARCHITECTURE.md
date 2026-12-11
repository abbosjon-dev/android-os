# Arxitektura

```
┌──────────────────────────────────────────────────────────┐
│  apphost <ilova> · apphost <ilova> · ... (har biri alohida│  system/ui/apphost.c
│  jarayon: Soat · Ob-havo · Tarmoq · Eslatmalar ...)      │  system/ui/apps/
├────────────── socketpair + memfd (ipc.h) ────────────────┤
│  shell — grafik qobiq va kompozitor                      │  system/ui/main.c
│   bosh ekran · panel · animatsiya · jarayonlar nazorati  │
│   gfx · font · input · display (DRM/KMS)                 │
├──────────────────────────────────────────────────────────┤
│  init (PID 1)            netd (DHCP)                     │  system/init/ · system/netd/
╞══════════════════════════════════════════════════════════╡  ← kernel chegarasi
│  Android Common Kernel 6.12                              │  config/kernel/
│   DRM/KMS (virtio-gpu) · evdev · virtio-net · ext4       │
└──────────────────────────────────────────────────────────┘
```

## Yuklanish jarayoni

1. QEMU (keyinchalik telefon bootloader'i) kernel va `initramfs.cpio.gz` ni xotiraga yuklaydi.
2. Kernel `/init` ni, ya'ni bizning init'ni PID 1 sifatida ishga tushiradi.
3. init `/proc`, `/sys`, `/dev` (devtmpfs), `/tmp` va `binderfs` ni ulaydi. `/data` birinchi virtio
   diskdan (`/dev/vda`, ext4) ulanadi; disk bo'lmasa vaqtinchalik tmpfs ishlatiladi.
4. init quyidagi xizmatlarni ishga tushiradi:
   - `netd`: tarmoq xizmati (DHCP orqali IP oladi).
   - `shell`: grafik qobiq. Yiqilsa qayta ishga tushadi; tez-tez yiqilsa kutish vaqti oshadi.
   - `console`: seriya portda debug shell (busybox bo'lsa).
5. shell `/dev/dri/card0` ni (DRM/KMS) ochadi, `/dev/input/event*` qurilmalarini topadi,
   logotipni ko'rsatadi va bosh ekranga o'tadi.

## Grafika

- **Renderer** (`gfx.c`) to'liq dasturiy, GPU ishlatmaydi. Shakllar SDF
  (signed distance field) orqali chiziladi, shuning uchun barcha qirralar silliq (anti-aliased).
- Har bir kadr xotiradagi bufer'ga chiziladi, keyin ikki DRM dumb buffer'dan biriga ko'chiriladi va
  `PAGE_FLIP` bilan ko'rsatiladi. Keyingi kadr vsync hodisasidan keyin chiziladi (yirtilish yo'q).
- DRM ishlamasa (yoki `NUR_FBDEV=1` bo'lsa) `/dev/fb0` ishlatiladi.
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
| `/data/system/settings.conf` | Sozlamalar (`kalit=qiymat`): `dark_mode`, `animations`, `weather_city` |
| `/data/app/<ilova>/` | Ilovaning shaxsiy ma'lumotlari (faqat o'sha ilova o'qiy/yoza oladi) |
| `/data/app/notes/<id>.txt` | Eslatmalar (oddiy UTF-8 matn) |

Fayllar "atomik" yoziladi: avval vaqtinchalik faylga yoziladi, `fsync` qilinadi, keyin `rename`
bilan almashtiriladi. Shuning uchun tok o'chib qolsa ham fayl buzilmaydi. O'chirishda init
`/data` ni `umount` qiladi.

## Matn kiritish

Ekran klaviaturasi (`keyboard.c`) ham, jismoniy klaviatura ham ilovaga bir xil hodisalarni yuboradi:
- `EV_TEXT`: kiritilgan matn (UTF-8);
- `EV_KEY_PRESS`: `KEY_BACKSPACE`, `KEY_ENTER` kabi boshqaruv tugmalari.

Ilova klaviatura kerakligini `wants_keyboard()` orqali bildiradi. Shunda qobiq ilova sohasini
klaviatura balandligicha qisqartiradi.

## Ilovalar va jarayonlar

Ilova `app_t` tuzilmasi orqali yoziladi: `open`, `close`, `draw`, `event`, `tick`, `wants_keyboard`.
Qobiq har bir ilova uchun `apphost <id>` jarayonini ishga tushiradi va unga ikkita fayl deskriptor beradi:

| fd | Nima |
|---|---|
| 3 | `SOCK_SEQPACKET` socketpair: xabarlar (`ipc_msg_t`) |
| 4 | `memfd`: ekran o'lchamidagi umumiy bufer, ilova unga chizadi |

Xabarlar (`system/ui/ipc.h`):

| Yo'nalish | Xabar | Ma'nosi |
|---|---|---|
| qobiq → ilova | `CONFIGURE` | ekran o'lchami, ilova sohasi, tema, animatsiyalar |
| qobiq → ilova | `OPEN` / `CLOSE` | ilova oldinga chiqdi / yopildi |
| qobiq → ilova | `EVENT` | sensor yoki klaviatura hodisasi |
| qobiq → ilova | `FRAME_DONE` | kadr ko'rsatildi, keyingisini chizish mumkin |
| ilova → qobiq | `COMMIT` | yangi kadr tayyor (+ klaviatura kerakmi) |
| ilova → qobiq | `NOTIFY` | bildirishnoma yuborish |
| ilova → qobiq | `SET_PREF` | sozlamani saqlash (faqat qobiq `/data/system` ga yozadi) |
| ilova → qobiq | `SYSTEM` | qayta yuklash / o'chirish so'rovi (`PERM_SYSTEM` kerak) |

Fondagi ilovalarga `FRAME_DONE` yuborilmaydi, shuning uchun ular protsessorni behuda ishlatmaydi.
Ilova jarayoni qulasa, qobiq buni `waitpid` orqali sezadi, ilovani yopadi va bildirishnoma ko'rsatadi.
Ilova keyingi safar ochilganda qayta ishga tushadi. Ilova jarayoni qobiq o'lsa avtomatik o'ladi
(`PR_SET_PDEATHSIG`). Debug uchun `NUR_INPROC=1` ilovalarni qobiq ichida ishlatadi.

## Tarmoq

- **netd** (`system/netd/netd.c`): birinchi tarmoq interfeysini ko'taradi, DHCP (DISCOVER → OFFER →
  REQUEST → ACK) bilan manzil oladi, `ioctl` orqali IP, niqob va standart marshrutni o'rnatadi,
  `/etc/resolv.conf` va `/run/net/state` ga yozadi. Ijara muddatining yarmida yangilaydi.
- **net.c**: `net_get_state()` holatni o'qiydi; `dns_resolve()` o'zimizning UDP DNS klienti;
  `http_get()` HTTP/1.1 klienti (chunked javoblar bilan). So'rovlar alohida oqimda (`fetch_start`)
  bajariladi, UI qotib qolmaydi.
- **HTTPS**: mbedTLS 3.6 (TLS 1.3 va 1.2). Sertifikat zanjiri har doim tekshiriladi
  (`/system/etc/security/cacerts.pem`); xato bo'lsa sababi o'zbekcha ko'rsatiladi (muddati o'tgan,
  boshqa sayt uchun, ishonchsiz). Tasdiqlash uchun to'g'ri soat kerak — kernel uni RTC'dan oladi.

## Ilovalar xavfsizligi (sandbox)

shell ilovani `fork()` qilgandan keyin, `exec`dan oldin `sandbox_enter()` chaqiriladi (`system/ui/sandbox.c`):

1. **Shaxsiy papka** `/data/app/<id>` — egasi ilovaning o'zi, `0700`. `/data/app` — `0711`
   (boshqa ilovalarning papkalarini ko'rib bo'lmaydi). Yo'l ilovaga `NUR_APP_DATA` orqali beriladi.
2. **Internet ruxsati** (`PERM_INTERNET`) bo'lmasa, ilova yangi, bo'sh tarmoq nom fazosiga
   (`CLONE_NEWNET`) tushadi: unda faqat `lo` bor, tashqariga chiqishning iloji yo'q.
3. **Resurslar**: `RLIMIT_NPROC`, core fayllar o'chirilgan.
4. **uid/gid** = 10000 + ilova tartib raqami. Root'ga qaytib bo'lmaydi, init'ga signal yuborib bo'lmaydi.
5. **no_new_privs + seccomp**: `mount`, `reboot`, `ptrace`, modul yuklash, `kexec`, `bpf`, `unshare`,
   soatni o'zgartirish kabi chaqiruvlar `EPERM` bilan rad etiladi; boshqa arxitektura ABI'si
   (masalan x32) orqali urinish jarayonni o'ldiradi.

Ilova tizim amalini (qayta yuklash, o'chirish) to'g'ridan-to'g'ri bajara olmaydi: u `MSG_SYSTEM`
so'rovini yuboradi va shell ilovada `PERM_SYSTEM` ruxsati borligini tekshiradi. Sozlamalar faqat
shell orqali yoziladi (`MSG_SET_PREF`). Ruxsatlar ro'yxati: Sozlamalar → Ilovalar va ruxsatlar.
