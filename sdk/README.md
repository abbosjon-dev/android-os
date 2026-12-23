# Nur OS SDK

Nur OS uchun ilovalar C tilida yoziladi va `libnur.a` statik kutubxonasi bilan yig'iladi.
Tayyor ilova imzolangan `.nurpkg` paketiga aylantiriladi va Do'kon orqali (yoki `pkg install` bilan)
o'rnatiladi.

## SDK'ni yig'ish

```bash
make sdk               # x86_64: out/sdk/{include/nur,lib/libnur.a}
make ARCH=arm64 sdk    # arm64:  out/arm64/sdk/...
```

`libnur.a` ichida grafika (`gfx.h`), shriftlar (`font.h`), UI elementlari (`ui.h`), kiritish (`input.h`),
tarmoq/HTTP(S) (`net.h`), sozlamalar (`prefs.h`), bildirishnomalar (`notify.h`) va ilova ish sikli
(`runtime.h`) bor. HTTPS uchun mbedTLS kutubxonalari ham bog'lanadi.

## Eng kichik ilova

```c
#include "runtime.h"

static void draw(surface_t *s, rect_t r) {
    rect_t c = ui_header(s, r, "Salom");
    text_draw(s, FONT_REGULAR, DP(30), c.x + DP(32), c.y + DP(20), theme.text, "Salom, dunyo!");
}

static const app_t app = {
    .id = "uz.misol.salom", .title = "Salom",
    .c1 = RGB(80, 140, 255), .c2 = RGB(40, 90, 220),
    .draw = draw,
};

int main(void) { return nur_app_run(&app); }
```

Yig'ish (arm64 uchun `aarch64-linux-gnu-gcc` va `out/arm64/sdk`):

```bash
S=out/sdk
gcc -O2 -I$S/include/nur -static -o app app.c \
    $S/lib/libnur.a $S/lib/libmbedtls.a $S/lib/libmbedx509.a $S/lib/libmbedcrypto.a -lm -lpthread
```

`app_t` maydonlari:

| Maydon | Vazifasi |
|---|---|
| `open` / `close` | ilova oldinga chiqdi / bosh ekranga qaytildi |
| `draw(s, r)` | `r` sohasiga chizish (kerak bo'lganda chaqiriladi) |
| `event(ev, r)` | sensor va klaviatura hodisalari (`EV_POINTER_DOWN/MOVE/UP`, `EV_KEY_PRESS`, `EV_TEXT`) |
| `tick()` | har kadrda; `1` qaytarsa qayta chiziladi (animatsiya, tarmoq javobi) |
| `wants_keyboard()` | ekran klaviaturasi kerakmi |
| `perms` | so'raladigan ruxsatlar (`PERM_INTERNET`); manifestdagi bilan bir xil bo'lsin |

`nur_app_run()` qobiq bilan bog'lanishni (IPC, umumiy ekran buferi, kadrlar) o'zi bajaradi.
Ilova to'g'ridan-to'g'ri ishga tushirilmaydi: uni faqat qobiq ochadi.

Tarmoq so'rovlari UI'ni to'xtatmasligi uchun alohida oqimda bajariladi:

```c
static fetch_t req;
static void open_app(void) { fetch_start(&req, "https://example.com/data.json"); }
static int tick(void) {
    if (fetch_poll(&req)) { /* req.status, req.body, req.err */ return 1; }
    return req.busy;
}
```

Ilovaning shaxsiy papkasi: `app_data_path(id, buf, size, "fayl")` (`/data/app/<id>/fayl`).
Boshqa joyga yozish mumkin emas.

To'liq namuna: [`examples/valyuta/app.c`](examples/valyuta/app.c). U Markaziy bank kurslarini HTTPS orqali olib, ro'yxat ko'rinishida ko'rsatadi.

## Manifest

```ini
id=uz.misol.salom          # teskari domen, kamida bitta nuqta
name=Salom
version=1.0
version_code=1             # yangilanishda kamaymasligi kerak
permissions=internet       # bo'sh yoki: internet
color1=#508cff             # ikonka gradienti
color2=#285adc
icon_text=S                # ikonkadagi harf/belgi
description=Qisqa tavsif
```

`arch=` ni `nurpkg build` o'zi qo'shadi. `system` va `install` ruxsatlarini o'rnatiladigan ilovalarga
berib bo'lmaydi.

## Paket (`.nurpkg`)

```
"NURPKG02" | u32 manifest | u32 ilova ELF | u32 resurslar | u32 imzo | u32 ochiq kalit   (little-endian)
```

Imzo: ECDSA P-256, imzodan oldingi hamma narsa (magic, manifest, ilova, resurslar) ustidan SHA-256. O'rnatuvchi (`/system/bin/pkg`)
quyidagilarni tekshiradi:

- imzo to'g'ri;
- arxitektura va ELF turi qurilmaga mos;
- yangilanish avvalgi versiya bilan bir xil kalit bilan imzolangan;
- `version_code` kamaymagan.

```bash
out/host/nurpkg keygen  kalit.pem                 # bir marta; kalitni saqlang!
out/host/nurpkg build   manifest app kalit.pem salom.nurpkg [arm64] [res/]
out/host/nurpkg info    salom.nurpkg
out/host/nurpkg index   papka/                    # Do'kon uchun index.txt
```

Kalit yo'qolsa, ilovani yangilab bo'lmaydi: faqat o'chirib, qaytadan o'rnatish mumkin.

## Resurslar (rasmlar va boshqa fayllar)

Ilova papkasidagi `res/` paketga qo'shiladi (`make repo` buni o'zi qiladi). Fayl nomlari kichik
lotin harflari, raqamlar va `_ . - /` dan iborat bo'lishi kerak. `res/icon.png` — bosh ekrandagi
ikonka (kvadrat, 192×192 tavsiya etiladi; burchaklari qobiq tomonidan yumaloqlanadi).

```c
#include "res.h"
#include "image.h"

int w, h;
uint32_t *px = res_image("flags/usd.png", 0, &w, &h);   // 0xAARRGGBB
if (px) {
    uint32_t *s = image_scale(px, w, h, 48, 32);          // kerakli o'lchamga
    ...
    free(px); free(s);
}

size_t n;
unsigned char *data = res_load("data/shaharlar.txt", &n); // istalgan fayl
```

Resurslar faqat o'qish uchun. Kompyuterda sinashda papkani `NUR_APP_RES=sdk/examples/<nom>/res` bilan bering.
Namuna: `sdk/examples/valyuta/res/` (ikonka va valyuta bayroqlari).

## Ovoz

Ilova `app_t.audio` ni bersa, u stereo `int16` namunalarni beradi; qolganini runtime va tizim
qobig'i qiladi (aralashtirish, qayta namunalash, umumiy ovoz balandligi). Chastotani
`audio_set_rate()` bilan bering (8–192 kHz). Funksiya ilova yopiq bo'lganda ham chaqiriladi —
musiqa ekran o'chganda ham yangrayveradi. Buferdagini darhol to'xtatish uchun: `audio_flush()`.

```c
#include "audio.h"
#include <math.h>

static int pos = -1;                       // -1 — jim
static int beep(int16_t *lr, int frames) { // 440 Hz, 1 soniya
    if (pos < 0) return 0;
    int n = 0;
    for (; n < frames && pos < 48000; n++, pos++)
        lr[2 * n] = lr[2 * n + 1] = (int16_t)(8000 * sinf(pos * 2 * 3.14159f * 440 / 48000));
    if (pos >= 48000) pos = -1;
    return n;
}
// tugma bosilganda: audio_set_rate(48000); pos = 0;
static const app_t app = { ..., .audio = beep };
```

Musiqa pleyeri kabi ilovalar `ui_media_publish(sarlavha, ijrochi, MEDIA_PLAYING, 0..1000)` bilan
tezkor panel va qulf ekranidagi "hozir yangramoqda" kartochkasini ko'rsatadi; u yerdagi
tugmalar `app_t.media(MEDIA_CMD_TOGGLE / NEXT / PREV)` ga keladi.

## Omborda e'lon qilish va sinash

Namuna ilovalar `sdk/examples/<nom>/{app.c,manifest}` da turadi:

```bash
make repo              # out/repo/x86_64/*.nurpkg + index.txt (kalit: out/keys/developer.pem)
make serve-repo        # ombor http://127.0.0.1:8765 da (QEMU ichidan: http://10.0.2.2:8765)
make run               # Do'kon ilovasida paketlar ko'rinadi
```

Ombor manzili `/system/etc/store_url` da turadi (`STORE_URL=... make rootfs` bilan almashtiriladi).
Uni `/data/system/store_url` orqali ham o'zgartirish mumkin.

Qurilmada qo'lda o'rnatish (seriya konsoldan):

```sh
pkg install /data/salom.nurpkg
pkg list
pkg info uz.misol.salom
pkg remove uz.misol.salom
```

O'rnatilgan ilova `/data/pkg/<id>/` ga yoziladi va 10100 dan boshlanadigan alohida uid oladi.
Internet ruxsati ilova birinchi ochilganda so'raladi va Sozlamalar → Ilovalar va ruxsatlar bo'limida
o'chirib qo'yilishi mumkin.
