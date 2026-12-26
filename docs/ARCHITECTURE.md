# Arxitektura

```
┌──────────────────────────────────────────────────────────┐
│  apphost <ichki ilova> · /data/pkg/<id>/app (o'rnatilgan)│  system/ui/apphost.c, runtime.c
│  har biri alohida jarayon, o'z uid'i, seccomp, netns     │  system/ui/apps/, sdk/examples/
├────────────── socketpair + memfd (ipc.h) ────────────────┤
│  shell — grafik qobiq va kompozitor                      │  system/ui/main.c
│   bosh ekran · panel · ruxsat dialogi · jarayonlar       │
│   gfx · font · input · display (DRM/KMS)                 │
├──────────────────────────────────────────────────────────┤
│  init (PID 1)     netd (DHCP)     pkg (o'rnatuvchi)      │  system/init/ · system/netd/ · system/pkg/
╞══════════════════════════════════════════════════════════╡  ← kernel chegarasi
│  Android Common Kernel 6.12 (x86_64 · arm64)             │  config/kernel/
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

Klaviatura sahifalari: lotin, kirill (`Кир` / `Lot` tugmasi, tanlov `kbd_cyrillic` sozlamasida
saqlanadi) va belgilar (← → strelkalar bilan). Jismoniy klaviaturada Ctrl bosilganda hodisaga
`MOD_CTRL` qo'shiladi.

**`textedit.c`** — umumiy matn maydoni (Eslatmalar, brauzer manzil satri, Wi-Fi paroli): kursor,
uzoq bosish → so'zni belgilash va menyu (Nusxa / Kesish / Qoʻyish / Hammasi), tutqichlarni surish,
Shift+strelkalar, parol rejimi.

**Almashinuv buferi** qobiqda saqlanadi. Ilova `MSG_CLIP_SET` bilan yozadi, `MSG_CLIP_GET` bilan
so'raydi; qobiq faqat oldingi plandagi ilovaga `MSG_CLIP_DATA` + `EV_PASTE` bilan javob beradi
(fondagi ilova buferni o'qiy olmaydi). Bu xabarlar `ipc_big_t` (sarlavha + 8 KB) ko'rinishida.

## Ilovalar va jarayonlar

Ilova `app_t` tuzilmasi orqali yoziladi va `nur_app_run(&app)` (`runtime.c`) bilan ishga tushadi: `open`, `close`, `draw`, `event`, `tick`, `wants_keyboard`.
Qobiq har bir ilova uchun `apphost <id>` jarayonini ishga tushiradi va unga ikkita fayl deskriptor beradi:

| fd | Nima |
|---|---|
| 3 | `SOCK_SEQPACKET` socketpair: xabarlar (`ipc_msg_t`) |
| 4 | `memfd`: ekran o'lchamidagi umumiy bufer, ilova unga chizadi |
| 5 | `memfd`: ovoz halqasi (`audio.h`) |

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
| ilova → qobiq | `SET_PERM` | ilova ruxsatini berish/olib qo'yish (faqat Sozlamalar: `PERM_SYSTEM`) |
| ilova → qobiq | `UNINSTALL` | o'rnatilgan ilovani o'chirish (faqat Sozlamalar) |
| ilova → qobiq | `INSTALL` | paketni o'rnatish (faqat Do'kon: `PERM_INSTALL`, fayl o'z papkasida bo'lishi shart) |
| ilova → qobiq | `MEDIA` | "hozir yangramoqda": sarlavha, ijrochi, holat, jarayon |
| qobiq → ilova | `MEDIA_CMD` | panel yoki qulf ekranidagi pauza/keyingi/oldingi |
| ilova → qobiq | `ALERT` | e'tibor so'rash: ekranni yoqib ilovani oldinga chiqarish (faqat `bg` ga ega o'rnatilgan ilovalar, masalan Soat) |

**Fon ishlari**. `app_t.bg` bo'lgan ilovani qobiq yopiq bo'lsa ham fonda ishga tushirib turadi
(`background_step`, sekundiga bir marta; yiqilsa 30 soniyadan keyin qayta). `runtime.c` ilova chiza
olmasa ham `bg()` ni sekundiga chaqiradi. Soat budilnik va taymerni shu yerda tekshiradi, vaqt
kelganda bildirishnoma yuboradi va `MSG_ALERT` bilan qobiqdan oldinga chiqishni so'raydi.

Fondagi ilovalarga `FRAME_DONE` yuborilmaydi, shuning uchun ular protsessorni behuda ishlatmaydi.
Ilova jarayoni qulasa, qobiq buni `waitpid` orqali sezadi, ilovani yopadi va bildirishnoma ko'rsatadi.
Ilova keyingi safar ochilganda qayta ishga tushadi. Ilova jarayoni qobiq o'lsa avtomatik o'ladi
(`PR_SET_PDEATHSIG`). Debug uchun `NUR_INPROC=1` ilovalarni qobiq ichida ishlatadi.

## Ovoz

Yadroda faqat `CONFIG_SND_VIRTIO` (QEMU'da `virtio-sound-pci`). libasound yo'q: `audio.c` PCM
qurilmasini (`/dev/snd/pcmC0D0p`) o'zi ochadi va `SNDRV_PCM_IOCTL_HW_PARAMS` uchun parametrlar
tuzilmasini qo'lda to'ldiradi (S16_LE, stereo, 48 kHz — bo'lmasa 44.1 kHz, 20 ms davr), so'ng
`WRITEI_FRAMES` bilan yozadi; bufer bo'shab qolsa (`EPIPE`) `PREPARE` qiladi. Qurilma faqat
qobiqda ochiq — ilovalar unga tegmaydi.

Har bir ilova jarayoniga qobiq uchinchi memfd beradi (fd 5): `audio_ring_t` — 65 536 kadrlik
halqa bufer va ikki atomik hisoblagich (`wpos` — ilova, `rpos` — mikser). Ilova `app_t.audio()`
ni beradi; `runtime.c` bufer bo'sh joyini shu funksiya bilan to'ldiradi va ovoz bor paytda
`poll` ni 80 ms dan uzoq kutmaydi (bufer ~1.4 s). Ilova yopilganda ham jarayon ishlayveradi,
shuning uchun musiqa fonda davom etadi. Mikser alohida oqimda: har 20 ms da barcha halqalardan
o'qiydi, har birini chiziqli interpolyatsiya bilan qurilma chastotasiga keltiradi (`rate`
halqa sarlavhasida), oqim balandligi va umumiy balandlik (kvadratik egri chiziq) bilan
aralashtiradi va qirqadi. Bildirishnoma ovozi (ikki notali qo'ng'iroqcha) qobiqning o'zida
sintez qilinadi. Qurilma bo'lmasa mikser real vaqt bo'yicha "bo'sh" yuradi (ilovalardagi vaqt
to'g'ri qoladi); `NUR_AUDIO_WAV=fayl.wav` bilan natija faylga yoziladi — kompyuterdagi sinovlar
va QEMU'dagi tekshiruv (`NUR_AUDIODEV="wav,path=…"`) shu bilan asl fayl bilan solishtiriladi.

**Media sessiya**. Ilova `ui_media_publish()` bilan `MSG_MEDIA` (sarlavha, ijrochi, holat,
jarayon) yuboradi; qobiq tezkor panelda va qulf ekranida kartochka chizadi, tugmalar
`MSG_MEDIA_CMD` bo'lib ilovaning `app_t.media()` ga qaytadi. Qulf ekranidagi boshqaruv PIN
so'ramaydi, lekin ilovaning o'zini ochmaydi.

**Musiqa** ilovasi: minimp3 (MP3, aniq o'tkazish uchun kadr indeksi bilan), stb_vorbis (OGG;
`L`/`R` makrolari to'qnashmasligi uchun alohida `vorbis.c`) va o'zimizning WAV o'quvchisi
(8/16/24/32 bit, float, `WAVE_FORMAT_EXTENSIBLE`). Teglar: ID3v2.3/2.4 (Latin-1, UTF-16, UTF-8;
`APIC` muqova rasmi stb_image bilan ochiladi) va Vorbis izohlari. Qo'shiq tugaganda keyingisi
shu oqimda ochiladi; chastota farq qilsa eski namunalar tugashini kutib, keyin almashtiradi.
Pauza va o'tkazishda halqa tozalanadi (`audio_flush`), dekoder esa eshitilgan joyga qaytariladi.
Dekoderlar ASan/UBSan ostida minglab buzilgan MP3/OGG/WAV fayllari bilan sinalgan.

Dekoderlar `apps/media_dec.c` da (umumiy: Musiqa va brauzer); xotiradagi buferdan ochiladi, turi
kengaytmadan yoki mazmunidan (`ID3`/MPEG sinxron so'zi, `OggS`, `RIFF…WAVE`) aniqlanadi.

**Brauzer** (`apps/browser_audio.c`). `<audio>` tahlilchida rasm kabi resurs (`himg_t.audio`):
`controls` bo'lsa 300×54 CSS px o'lchamli quti (qolgan holda joy egallamaydi), ichidagi zaxira
mazmun o'rniga birinchi mos `<source src>` olinadi. `new Audio()` va `createElement('audio')`
DOM orqali xuddi shunday resurs yaratadi; har bir elementga brauzer jarayonida ovoz yozuvi mos
keladi. Fayl fon oqimida yuklab olinadi (HTTP(S), `data:`; 48 MB gacha) va ochiladi; ijro
etilayotgan barcha elementlar 48 kHz ga chiziqli qayta namunalanib, element balandligi bilan
bitta halqaga aralashtiriladi. Halqada atigi 0.3 s ovoz oldindan turadi, pauza/o'tkazish/yangi
ovozda esa navbat tashlanib, qolgan elementlar eshitilgan joyga qaytariladi — shuning uchun
o'yinlardagi qisqa ovozlar ham kechikmaydi. `currentTime` = o'qilgan kadr − halqadagi navbat;
`ended` halqadagi oxirgi namuna eshitilganda yuboriladi. Hodisalar (`loadedmetadata`,
`timeupdate` — har 250 ms, `ended`…) har kadrda bit maydonidan olinib JavaScript'ga
tarqatiladi. Sahifa yopilganda (yoki boshqa sahifaga o'tilganda) uning barcha ovozlari to'xtaydi.
Brauzer ham media sessiyani e'lon qiladi: sarlavha — fayl nomi, ijrochi — sayt nomi.

**Web Audio** (`apps/webaudio.c`, `apps/webaudio.js`). Audio grafi C'da: kontekstlar, tugunlar
(avlod raqamli identifikatorlar bilan, 2048 tagacha) va buferlar jadvali. JavaScript sinflari
(`AudioContext`, `OscillatorNode`, `AudioParam`…) `webaudio.js` da yozilgan va `tools/js2c.py`
bilan `webaudio_js.c` ga aylantirilib, sahifa prelyudiyasidan keyin bajariladi; ular C bilan
yagona `D.wa(op, …)` funksiyasi orqali gaplashadi. Grafni ovoz oqimi 128 kadrli bloklarda
manzildan (`destination`) boshlab tortadi; har tugun bir blokda bir marta hisoblanadi (aylanalar
uchun oldingi blok qaytariladi). `AudioParam` qiymati avtomatlashtirish hodisalaridan (`set`,
chiziqli/eksponensial o'tish, `setTarget`) namunama-namuna, o'zgarmas bo'lsa blokka bir marta
hisoblanadi; unga ulangan tugunlar chiqishi qo'shiladi. Kontekst vaqti — halqaga berilgan
kadrlar minus halqadagi navbat. Halqada 0.15 s oldindan hisoblangan ovoz turadi; agar
`start()`, `stop()` yoki parametr hodisasi allaqachon hisoblangan vaqtga tushsa, navbat tashlanib
manbalar (ossillyator fazasi, bufer o'rni) eshitilgan joyga qaytariladi va qayta hisoblanadi —
shuning uchun `start(ac.currentTime)` darhol eshitiladi. Alohida jarayondagi brauzerda halqani
o'z oqimi to'ldiradi (graf qulf bilan himoyalangan), shuning uchun JS yoki canvas band bo'lganda
ham ovoz uzilmaydi. JS'da tashlab yuborilgan tugunlar `FinalizationRegistry` orqali belgilanadi
(brauzer tugunlar ko'paysa GC'ni o'zi chaqiradi) va ishi tugagach (manba tugagan, kirishlari
yo'q) C tomonda o'chiriladi; ijro etilayotgan manbalar `ended` gacha JS'da ham ushlab turiladi.
`decodeAudioData` umumiy dekoderlardan foydalanadi va kontekst chastotasiga qayta namunalaydi;
`OfflineAudioContext.startRendering()` grafni darhol (qulfni bo'laklab bo'shatib) hisoblaydi.
`createMediaElementSource()` `<audio>` elementini "egallaydi": u endi halqaga to'g'ridan-to'g'ri
aralashtirilmaydi, uning dekoderidan 48 kHz dagi namunalarni grafdagi `MediaElementAudioSourceNode`
har blokda tortib oladi (vaqt, pauza, o'tkazish va hodisalar elementning o'zida qoladi).
`PannerNode` har namunada manbaning tinglovchiga nisbatan azimutini (tinglovchining joylashuvi,
oldinga va tepaga vektorlari — kontekstdagi yashirin `N_LISTENER` tugunining 9 ta parametri),
masofa kuchaytirishini (`linear`, `inverse`, `exponential`) va yo'nalish konusini hisoblab,
equalpower panorama qiladi (`HRTF` so'ralsa ham). Hisoblab bo'lingan `OfflineAudioContext` va
JS obyekti yig'ilgan, ovoz chiqarmayotgan kontekstlar bo'shatiladi (sahifada 6 tagacha).

**`position: sticky`** (`html.c`, `apps/browser.c`). Maket elementni oddiy joyida qoldiradi, lekin
uning qutilarini belgilab (`hbox_t.sticky`), joylashuv oxirida element va ota blok chegaralarini
`hdoc_t.stk` ga yozadi. Brauzer har bir qutining ekran akslantirishini (`box_xf`) hisoblaganda
sahifa aylantirilishiga qarab siljishni qo'shadi: element oyna chetidan `top`/`bottom` masofada
turadi, lekin ota blokdan chiqmaydi. Chizish, bosish va `getBoundingClientRect` bir xil
akslantirishdan foydalangani uchun hammasi mos keladi. Element aylantiriladigan ichki blokda
bo'lsa, u oddiy joyida qoladi (soddalashtirish).

## Tarmoq

- **netd** (`system/netd/netd.c`): birinchi tarmoq interfeysini ko'taradi, DHCP (DISCOVER → OFFER →
  REQUEST → ACK) bilan manzil oladi, `ioctl` orqali IP, niqob va standart marshrutni o'rnatadi,
  `/etc/resolv.conf` va `/run/net/state` ga yozadi. Ijara muddatining yarmida yangilaydi.
- **net.c**: `net_get_state()` holatni o'qiydi; `dns_resolve()` o'zimizning UDP DNS klienti;
  `http_get()` HTTP/1.1 klienti (chunked javoblar bilan). `Accept-Encoding: br, gzip, deflate`
  yuboriladi; `Content-Encoding` bo'yicha tana `compress.c` da ochiladi — gzip va deflate (zlib yoki
  xom) stb inflate bilan, Brotli Google'ning dekoderi bilan (`scripts/fetch-brotli.sh` manbani
  yuklab, xeshini tekshiradi; `libnur.a` ichiga kiradi). Ochilgan hajm ham `max_len` bilan
  cheklanadi, "siqish bombasi" xotirani to'ldira olmaydi. So'rovlar alohida oqimda (`fetch_start`)
  bajariladi, UI qotib qolmaydi.
- **DNS**: avval `/etc/hosts`, so'ng `resolv.conf` dagi server.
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

### Umumiy xotira

`/data/media` (`Yuklanmalar`, `Hujjatlar`, `Rasmlar`) — egasi root, guruhi `media` (9100),
`02770` (setgid: yangi fayllar ham shu guruhda). `PERM_STORAGE` bor ilovaga `sandbox_enter`
qo'shimcha guruh sifatida `media` ni beradi va `umask(007)` o'rnatadi; boshqalari bu papkani
ko'ra olmaydi. Yo'l `NUR_MEDIA` orqali beriladi (`media_dir()`). Brauzer yuklab olgan fayllarni
`Yuklanmalar` ga yozadi (`O_EXCL`, band bo'lsa "nom (2).ext").

**Galereya** (`apps/gallery.c`) `/data/media` ichidagi barcha rasmlarni (5 darajagacha, yashirin
papkalarsiz) sana bo'yicha yig'adi. Kichik nusxalar (`cell × cell`, markazdan kvadrat qirqib)
`tick()` da kadriga ~30 ms dan oshmay tayyorlanadi; ekrandan 12 qatordan uzoqdagilari xotiradan
chiqariladi. Ko'ruvchi uchta slot (joriy, oldingi, keyingi; 2048 px gacha) ushlaydi, qo'shnilar
oldindan yuklanadi. Chizish o'zimizning namunalovchi bilan: faqat ko'rinadigan qism hisoblanadi
(harakat paytida eng yaqin piksel, to'xtaganda bilinear), shuning uchun 8× kattalashtirish ham
qo'shimcha xotira talab qilmaydi.

**Kalendar** (`apps/calendar.c`) tadbirlarni `/data/app/calendar/events.txt` ga qatorma-qator
yozadi (`id y m d h min butun_kun eslatma takror rang oxirgi_eslatma nom`; vaqtinchalik fayl +
`rename`). Sana hisoblari kalendar kunlari soni orqali (`days_from_civil`), shuning uchun yil va
oy chegaralari, kabisa yillar to'g'ri. Takrorlanish (`occurs_on`): hafta — kunlar farqi 7 ga
karrali, oy — kun raqami, yil — oy va kun. `app_t.bg` daqiqasiga bir marta kecha/bugun/ertaga/
indinga bo'ladigan takrorlanishlarni tekshiradi; eslatma vaqti o'tgan (1 soatdan oshmagan) va
`fired` shu takrorlanishdan oldin bo'lsa — bildirishnoma, `fired` saqlanadi (qayta yuklashdan
keyin ham takrorlanmaydi).

**Bosh ekran sahifalari** (`main.c`): 0-sahifada soat va tizim kartasi ostidagi qatorlar,
keyingilarida yuqoridan to'liq to'r. `icon_rect()` ilova tartib raqamidan sahifa va katakni
hisoblaydi; `home_dx` — barmoq bilan surish siljishi, qo'yib yuborilganda sahifa almashadi va
siljish silliq nolga qaytadi.

### Ruxsat so'rash

`Internet` ruxsatini so'raydigan ilova birinchi marta ochilganda shell dialog ko'rsatadi
("Ruxsat berish" / "Rad etish"). Javob `/data/system/permissions.conf` ga yoziladi
(`<id> internet 0|1`). Rad etilgan yoki hali javob berilmagan ruxsat ilovaga berilmaydi.
Sozlamalar → Ilovalar va ruxsatlar → ilova sahifasida ruxsatni o'chirib qo'yish mumkin.
Shunda shell ilova jarayonini to'xtatadi va u keyingi ochilishda tarmoqsiz ishga tushadi.

### Wi-Fi

Kernel: `cfg80211` + `mac80211` (QEMU'da `mac80211_hwsim` virtual radiolari). Foydalanuvchi
qismida hech qanday tayyor dastur (wpa_supplicant, iw, libnl) yo'q — **wifid** hammasini o'zi qiladi:

1. `nl80211.c` — generic netlink orqali nl80211 oilasini topadi, `scan` va `mlme` hodisalariga obuna bo'ladi.
2. Qidirish: `TRIGGER_SCAN` → `NEW_SCAN_RESULTS` hodisasi → `GET_SCAN` dump. Beacon IE'laridan
   SSID va RSN (WPA2-PSK + CCMP) ajratiladi. Natija `/run/net/wifi_scan` ga yoziladi.
3. Ulanish: `CMD_CONNECT` (RSN IE, CCMP, PSK, `CONTROL_PORT`). Assotsiatsiyadan keyin EAPOL
   kadrlari `AF_PACKET` soket (ETH_P_PAE) orqali almashinadi.
4. `wpa.c` — 4 bosqichli kalit almashinuvi: PMK = PBKDF2-HMAC-SHA1(parol, SSID, 4096),
   PTK = PRF-384 (KCK/KEK/TK), MIC = HMAC-SHA1, GTK — AES Key Unwrap. Guruh kalitini yangilash ham.
   Kriptografiya mbedTLS'dan; standart test vektorlari bilan tekshirilgan.
5. `NEW_KEY` (juft va guruh kalitlari), `SET_STATION` (port avtorizatsiyasi), so'ng DHCP
   (`netlib.c`, netd bilan umumiy). Simli tarmoq ulangan bo'lsa u asosiy marshrut bo'lib qoladi.
6. Saqlangan tarmoqlar `/data/system/wifi.conf` (root, 0600) — parol emas, PMK saqlanadi.
   Holat `/run/net/wifi` da. Boshqaruv `/run/wifid.sock` (faqat root): Sozlamalar `MSG_WIFI`
   yuboradi, qobiq `PERM_SYSTEM` ni tekshirib wifid'ga uzatadi.

**WPA3-SAE** (`sae.c`): mac80211 foydalanuvchi SME rejimida — `CMD_CONNECT` o'rniga
`CMD_AUTHENTICATE` (`AUTH_TYPE_SAE`, `AUTH_DATA`) bilan Commit/Confirm kadrlari almashinadi
(guruh 19, P-256, "hunting-and-pecking" PWE), so'ng `CMD_ASSOCIATE` (AKM 8, `USE_MFP`).
SAE natijasi PMK va PMKID beradi; 4 bosqichli almashinuv AKM 8 qoidalarida: PTK — KDF-SHA256,
MIC — AES-128-CMAC, GTK bilan birga IGTK (BIP-CMAC) ham o'rnatiladi. Element tekshiruvi
(egri chiziqda yotishi, aks ettirish hujumi) bor. WPA3 tarmog'i uchun konfiguratsiyada parol
(hex) saqlanadi, chunki SAE har ulanishda parolning o'zini talab qiladi.

Kalit almashinuvi tugamay tarmoq uzsa (yoki 12 s ichida tugamasa) — "Parol notoʻgʻri".

**Yashirin tarmoqlar**: beacon'da SSID bo'sh bo'ladi, shuning uchun ro'yxatda ko'rinmaydi.
Sozlamalar `hidden\t<ssid hex>\t<parol>` buyrug'ini yuboradi; wifid `TRIGGER_SCAN` ga
`NL80211_ATTR_SCAN_SSIDS` (yo'naltirilgan probe so'rovi) qo'shadi va AP javobidan tarmoqni
topgach odatdagidek ulanadi (25 s ichida topilmasa — "Yashirin tarmoq topilmadi"). Saqlangan
yashirin tarmoqlar konfiguratsiyada `H` belgisi bilan turadi va har qidiruvda probe qilinadi.

### Brauzer

`html.c` — kichik HTML dvigateli: tokenizer (entitylar, UTF-8 / windows-1251 / latin-1),
`hidden` o'tkazib yuboriladi, `<script>` lar alohida yig'iladi (pastga qarang); bloklar, sarlavhalar,
ro'yxatlar, jadvallar (qatorma-qator), `<pre>`, iqtiboslar, rasmlar, havolalar va formalar.
Joylashtirish ekran kengligi bo'yicha so'zlarni ko'chiradi. Sahifa va rasmlar alohida oqimlarda
yuklanadi (`image.c`, stb_image), brauzer ham boshqa ilovalar kabi sandbox ichida ishlaydi.

`css.c` — CSS parser va kaskad: `<style>`, tashqi `<link rel=stylesheet>` (8 tagacha, har biri
≤1 MB) va `style=""`. Qoidalar o'ng chekkadagi selektor (id/class/teg) bo'yicha xesh-jadvalga
joylanadi, shuning uchun minglab qoidali sahifada ham hisoblash ~1 ms. Spetsifiklik, manba
tartibi, `!important`, `@media` (400px ekran deb hisoblanadi). Tungi rejimda muallif ranglari
kontrast saqlanadigan qilib moslashtiriladi (matn rangi eng yaqin fonga nisbatan tekshiriladi).
Blok modeli: `padding`, `border` (tomonlar alohida, `border-radius`), `max-width` + `margin: auto`
(markazlash); fon yoki chegara bo'lsa blok `HB_RECT` qutisi sifatida chiziladi. `html_zoom` — pinch zoom koeffitsienti
(0.5–3×), qayta joylashtirish 80 ms dan tez-tez bajarilmaydi.

**Selektorlar**. Har bir qism (`comp_t`): teg, `#id`, `.class`, atributlar (`asel_t`: `=`, `~=`,
`|=`, `^=`, `$=`, `*=`, `i` bayrog'i) va psevdo-klasslar (`pseudo_t`). Kombinatorlar: avlod, `>`,
`+`, `~`. Selektor tekshiruvi `css_elem_t` bilan ishlaydi: teg/id/sinfdan tashqari atributlar
(`"nom\x1fqiymat\x1e…"`), qo'shnilar orasidagi o'rni (`idx/cnt`, `tidx/tcnt` — `*-of-type` uchun),
holat bayroqlari (`CSS_ST_CHECKED`, `FOCUS`, `DISABLED`, `EMPTY`, `ROOT`, `LINK`) va oldingi
qo'shnini beruvchi `prev()` chaqiruvi. Jadval qaysi ma'lumotlar kerakligini biladi (`css_need`):
hech bir qoida psevdo-klass ishlatmasa, joylashtirish ularni hisoblamaydi. Joylashtirishda
qo'shnilar `sib_build()` bilan ops ketma-ketligidan bir marta hisoblanadi (avtomatik yopish
qoidalari DOM bilan bir xil); DOM'da (`querySelector`, `matches`) — tugunlardan. Atributlar tahlilda
`hop_t.xa` ga yoziladi va `dom_build` ularni `attrs` ga o'tkazadi (`getAttribute` asl qiymatni
qaytaradi, `a.href` esa to'liq manzilni). `:focus` va `:checked` o'zgarganda, agar jadval holatdan
foydalansa, uslub keshi tozalanadi (`html_restyle`). `:hover`, `:visited`, `:active` hech qachon mos
kelmaydi (sensorli ekran, tarix maxfiyligi).

**`::before`/`::after`**. Selektor oxiridagi psevdo-element qoidaning `pe` maydoniga yoziladi
(jadval `CSS_NEED_PE` bayrog'ini oladi; `querySelector` bunday selektorni rad etadi). Joylashtirish
element ochilganda (bo'sh bo'lmagan teg, `display` none emas) `css_compute_pe(…, 1)` ni, yopilishdan
oldin `css_compute_pe(…, 2)` ni chaqiradi: `content` bo'lsa, soxta `span` ochilib (`force_cs` —
hisoblangan uslub, `force_op` — egasining ops indeksi, bosish va JS egaga boradi) matn
joylashtiriladi. `attr(x)` qiymati `\x01x\x01` ko'rinishida saqlanib, joylashtirishda atributdan
olinadi.

Varaqlar (`browser.c`): har varaqda o'z hujjati, tarixi va manzili; faqat faol varaq xotirada
joylashtirilgan holda turadi, boshqalari "muzlatiladi" va qaytilganda tiklanadi.

**Flexbox**: `display:flex` konteyneri bolalarini avval o'lchaydi (eng kichik va afzal kenglik),
so'ng qatorlarga bo'ladi (`flex-wrap`, sig'masa majburan), `flex-basis`/`flex-grow` bo'yicha
kengliklarni taqsimlaydi va har bolani o'z ustunida joylashtiradi; `justify-content`,
`align-items`, `gap`, `flex-direction: column`. Matn bolalar anonim elementga o'raladi.

**JavaScript** (`dom.c`, `apps/browser_js.c`). Hujjat odatda tekis teglar ro'yxati (ops) bo'lib
qoladi; sahifada `<script>` bo'lsagina undan DOM daraxti quriladi (layout bilan bir xil
avtomatik yopish qoidalari). Har sahifa uchun alohida QuickJS runtime: xotira 64 MB, stek
512 KB, skript uchun 0.5 s va hodisa/taymer uchun 0.2 s vaqt chegarasi (interrupt handler).
DOM API'ning asosiy qismi prelyudiyada JavaScript bilan yozilgan, C tomonda esa tugun
operatsiyalari (`__dom.*`). Tugun obyektini C tomon kuchli havola bilan ushlaydi, shuning uchun
`addEventListener` bilan qo'shilgan funksiyalar yo'qolmaydi; hammasi sahifa yopilganda ozod qilinadi.
Skript daraxtni o'zgartirgach `dom_sync()` uni yangi ops'ga yozadi va sahifa qayta
joylashtiriladi; yangi rasm va maydonlar brauzer massivlariga qo'shiladi. Bosish nuqtasidagi
eng ichki element qutidagi `op` indeksidan topiladi va `click` hodisasi ko'tariladi;
`preventDefault()` havola yoki forma yuborishni bekor qiladi. Navigatsiya (`location.href`)
JavaScript tugagandan keyin bajariladi. `<script src>` sahifa bilan birga fon oqimida
yuklanadi (har biri ≤4 MB).

**fetch / XHR** (`browser_js.c`). `fetch` va `XMLHttpRequest` prelyudiyada yozilgan, ikkalasi
ham bitta native `__w.http()` ga tayanadi: so'rov (`jreq_t`, havola sanog'i bilan) alohida oqimda
`http_request()` orqali bajariladi, `bjs_tick` tayyor javoblarni yig'ib JavaScript callback'ini
chaqiradi (bir vaqtda ≤16 so'rov). Boshqa manbaga (origin) so'rov faqat GET/POST/HEAD bo'lsa
va server `Access-Control-Allow-Origin` qaytarsa o'tadi; cookie faqat `credentials:'include'` va
`Access-Control-Allow-Credentials: true` bo'lsa yuboriladi. HTTPS sahifadan HTTP'ga so'rov
bloklanadi. Sahifadan chiqilganda tugallanmagan so'rovlar uziladi (havola tashlanadi).

**Cookie'lar** (`cookies.c`). RFC 6265 asosiy qismi: `Domain` (faqat o'z domeni va
yuqori domenlari, IP uchun faqat aniq host), `Path`, `Expires`/`Max-Age`, `Secure`, `HttpOnly`
(`document.cookie` ko'rmaydi va yoza olmaydi). Chegara: jami 400, domen uchun 60, cookie 4 KB.
Brauzer uid'i papkasida `cookies.txt` (0600) ga yoziladi; HTTP klienti (`net.c`) `Cookie:`
sarlavhasini o'zi qo'shadi va har bir `Set-Cookie` ni saqlaydi.

**position** (`html.c`). `relative` — element odatdagidek joylashadi, yopilganda uning qutilari
siljitiladi (qator hali tugamagan bo'lsa siljish `rdy` sifatida keyin qo'shiladi). `absolute` —
oqimdan chiqadi: oqim holati saqlanadi, element alohida joylashtiriladi, so'ng eng yaqin
joylashtirilgan ota blok (yoki sahifa) yopilganda `top/right/bottom/left` bo'yicha o'rni hal
qilinadi. `fixed` — ko'rinish oynasiga nisbatan; bunday qutilar aylantirishda siljimaydi.
Flex konteyner ichidagi `absolute/fixed` soddalik uchun `relative` deb olinadi. `z-index`
bo'lsa qutilar barqaror saralanadi (chizish tartibi), bosish esa eng yuqori qutiga tushadi.
`height` minimal balandlik sifatida ishlaydi; `overflow: hidden` bilan esa aniq.

**overflow** (`html.c`). `overflow: hidden`/`clip` li blok ochilganda ko'rinmas `HB_CLIP` qutisi
qo'shiladi; ichidagi har bir quti uning indeksini (`clip`) oladi, `HB_CLIP` ning o'z `clip` i esa
tashqi kesuvchini ko'rsatadi (zanjir). Kesuvchi oddiy quti bo'lgani uchun flex/position siljishlari
uni ham ko'chiradi, `z_sort` esa indekslarni qayta xaritalaydi. Brauzer chizishda va bosishda
zanjir kesishmasini (padding qutisi) qo'llaydi.

**Ichki aylantirish** (`overflow: auto/scroll`). `overflow` niqobi: 1/2 — x/y kesish, 4/8 — x/y
aylantirish. `HB_CLIP` langari mazmun o'lchamini ham saqlaydi (`off` — kenglik, `len` — balandlik),
`max-height` faqat kesuvchi bloklarda qo'llanadi. Aylantirish holati brauzerda (`isc[]`: langar
indeksi + `sx/sy`), maketda emas — qayta joylashtirish (reflow) uni buzmaydi. Chizish, bosish va
maydonlar har quti uchun zanjir bo'yicha affin akslantirishni (`box_xf`) qo'llaydi. Barmoq harakati
DP(12) dan keyin o'qni tanlaydi; ichki blok chetga yetsa harakat sahifaga o'tadi; qo'yib yuborilganda
inersiya. JS metrikalari (`scrollTop`, `getBoundingClientRect`…) `host.flush` orqali kerak bo'lsa
maketni yangilab, CSS pikselda (`html_css_scale()`) qaytariladi. Brauzer mutex'i rekursiv — JS
taymeri ichidan o'lchov so'ralganda ham.

**WebSocket** (`net.c` → `ws_open/ws_send/ws_recv`, `browser_js.c` → `jws_t`). Har ulanish o'z
oqimida: qo'l berib ko'rishish (`Sec-WebSocket-Accept` SHA-1 tekshiruvi, subprotokol so'ralganlardan
bo'lishi shart, cookie yuboriladi va `Set-Cookie` qabul qilinadi, `Origin` har doim), keyin bitta
`poll()` sikli: socket + uyg'otish quvuri (pipe). Sahifa bilan ikki navbat orqali (`ws_mu`):
chiquvchi kadrlar va kiruvchi hodisalar (open/message/error/close); `bjs_tick` → `ws_poll`
ularni JS'ga yetkazadi. Ping'ga avtomatik pong, bo'laklangan xabarlar yig'iladi, kiruvchi xabar
4 MB gacha (oshsa 1009 bilan yopiladi), yuborish navbati 16 MB, sahifada 16 ulanish. Sahifadan
chiqilganda ochiq ulanishlar 1001 bilan yopiladi.

**Grid** (`grid_plan`). Flex mexanizmidan foydalanadi: reja har bolaga ustun (x, kenglik) va
qator raqamini beradi, joylashtirish va qatorni tekislash/cho'zish `flex_item_begin`/
`flex_end_line` da. Ustunlar: px/% → auto (bitta ustunli bolalarning tabiiy kengligi) → qolgan
joy `fr` larga (yoki `fr` bo'lmasa auto'larga); sig'masa auto ustunlar eng kichik kenglikkacha
torayadi. `repeat(auto-fill, minmax(N, 1fr))` — ustunlar soni kenglikdan. Joylashtirish qatorma-qator
(`grid-column: span N`, `a / b`, `-1`). Qatorlar ham: `grid-row`, `grid-area` (nom yoki 1–4
qism), `grid-template-areas` (to'rtburchak bo'lishi shart), `grid-template-rows`/`grid-auto-rows`.
Avtomatik joylashtirish band kataklar xaritasi (`occ[]`) bilan: avval aniq qatorli bolalar, keyin
qolganlari hujjat tartibida kursor bilan. Bolalar konteyner tepasida joylashtiriladi, so'ng
`grid_finish` qator balandliklarini hisoblaydi (px, `minmax` minimumi, mazmun; bir necha qatorga
cho'zilgan bola oxirgi auto qatorga qo'shiladi), qutilarni siljitadi va fonni katakka cho'zadi.

**transform** (`html.c` → `HB_TF`, `browser.c` → `xf_t`). Identik bo'lmagan `transform` li blok
ochilganda ko'rinmas `HB_TF` langari qo'shiladi; elementning o'z foni va ichidagi qutilar uning
indeksini (`tf`) oladi. Blok yopilganda langar to'rtburchagi aniqlanadi (`%` va
`transform-origin` uchun). Brauzer har quti uchun kesuvchi va transform langarlari zanjiridan
affin akslantirish `x' = ax·x + bx` (`box_xf`) yig'adi; chizishda quti o'lchami, shrift, radius
masshtablanadi, bosish/maydonlar/JS metrikalari uchun teskari akslantirish (`xf_inv`). Juda katta
qiymatlar chegaralanadi.

Burish (`rotate`, `skew`, burilishli `matrix()`) o'qlarga parallel `xf_t` ga sig'maydi. Shuning uchun
eng tashqi burilgan langar R (`rot_root`) ning butun qism daraxti alohida chiziladi (`draw_rotated`):
qutilar R ichidagi akslantirish bilan (`box_xf_stop`) ikki sirtga — qora va oq fonga — chiziladi;
ikkisining farqidan har pikselning shaffofligi tiklanadi (`α = 255 − (oq − qora)`, rang esa qora
fondagi qiymat — oldindan ko'paytirilgan). So'ng ekran piksellari teskari affin
(`F = tashqi · T(o) · R(θ) · K(skx) · S · T(−o)`) bilan sirtga akslantirilib, bilinear namuna
olinadi. R ichidagi ichki burilishlar burilmasdan chiziladi. Bosish uchun `box_inv` xuddi shu
teskari akslantirishni qo'llaydi. `skewY(a)` taxminan `rotate(a)·skewX(−a)` sifatida beriladi.

**Forma boshqaruvlari**. `hfield_t` matn maydonlari, tugmalar, `hidden`, checkbox va radio'ni
saqlaydi (`checked`, asl `type`). Checkbox/radio bosilganda holat `click` hodisasidan oldin
o'zgaradi; `preventDefault()` bo'lsa qaytariladi, aks holda `input`/`change`. Radio yoqilsa shu
formadagi shu nomli boshqalari o'chadi. JS'da `checked` va `type` maydon holatiga bog'langan.

**`<select>` va `range`**. Variantlar `hfield_t.opt_label/opt_value` da, `sel` — tanlangan indeks.
Bosilganda pastdan tanlash oynasi ochiladi; tanlansa `input` va `change`. `range` — `rmin/rmax/rstep`,
qiymat qadamga yaxlitlanadi (`html_range_fmt`), surish paytida `input`, qo'yib yuborilganda `change`.
`<label>` matni bosilsa `for` dagi yoki ichidagi birinchi maydon bosilgan hisoblanadi.

**Animatsiyalar**. `css.c` `@keyframes` (va `@-webkit-keyframes`) bosqichlarini jadvalga yig'adi
(`css_keyframes`), `animation*`, `transition*`, `opacity` e'lonlarini o'qiydi (alohida yozilgan
qismlar ham kaskadda birlashadi). Joylashtirishda `transform`, `opacity < 1`, animatsiya yoki
transition bo'lgan blok `HB_TF` langariga ega bo'ladi: `htf_t` da asosiy qiymatlar, bosqichlar
(`doc->kfs`), vaqt funksiyalari. Brauzer har kadrda `anim_update()` bilan joriy qiymatlarni
hisoblaydi (`eff`): holat element bo'yicha (DOM tuguni) saqlanadi, shuning uchun qayta
joylashtirish animatsiyani boshidan boshlamaydi, maqsad qiymat o'zgarsa esa transition joriy
ko'rinadigan qiymatdan yangisiga o'tadi. Faqat kompozitsiya xususiyatlari (`transform`, `opacity`)
animatsiya qilinadi — joylashuv qayta hisoblanmaydi. Shaffoflik `xf_t.al` orqali zanjir bo'ylab
ko'paytiriladi va rang, chegara, matn va rasmlarga qo'llanadi. Animatsiya ketayotganda `tick()`
qayta chizishni so'raydi; tizimda animatsiyalar o'chirilgan bo'lsa yakuniy qiymatlar ko'rsatiladi.
Hodisalar chizish paytida navbatga qo'yilib, `tick()` da yuboriladi.

**`<canvas>`** (`canvas.c`). Har bir `<canvas>` `himg_t` sifatida saqlanadi (`canvas = 1`), piksellar
`cw·k × ch·k` o'lchamda (`k` — ekran zichligi, tomoni 4096 gacha): CSS piksel o'lchami saqlanadi,
lekin chizish ekran aniqligida. Yo'llar qurilma koordinatalarida (joriy matritsa qo'llangan holda)
saqlanadi; to'ldirish — skanlash chiziqlari (har piksel qatoriga 5 ta qator, `nonzero` va
`evenodd`, anti-aliasing), chiziq — har kesma to'rtburchak + birikmalar (`miter`/`round`/`bevel`) va
uchlar (`butt`/`round`/`square`), hammasi `nonzero` bilan to'ldiriladi. Bo'yoq: rang, chiziqli va
radial gradient (teskari matritsa bilan). Kompozitsiya: `source-over`, `destination-out`, `copy`,
`destination-over`, `lighter`; kesish (`clip`) — baytli niqob, `save()` bilan nusxalanadi. Matn
shrift niqobi orqali (`blit_affine` — burilgan matn ham). `drawImage` (rasm yoki boshqa canvas)
bilinear. `getImageData`/`putImageData` CSS piksel to'rida. JS tomonida (`D.cv(node, op, …)`)
`CanvasRenderingContext2D`, `Path2D` (buyruqlarni yozib, qayta ijro etadi), `CanvasGradient`,
`ImageData`. Brauzer canvasni `gen` hisoblagichi o'zgarganda qayta chizadi.

**Sensorli hodisalar**. Barmoq bosilganda element `pointerdown` → `touchstart` → `mousedown`
oladi, harakatda `pointermove`/`touchmove`/`mousemove`, qo'yib yuborilganda `pointerup`/`touchend`/
`mouseup` (keyin `click`). Hodisada `clientX/Y`, `pageX/Y`, `offsetX/Y`, `touches`,
`changedTouches`, `pointerType = 'touch'`. Bosilgan element (`ptr_target`) harakat oxirigacha
saqlanadi. `touchstart`/`touchmove` da `preventDefault()` bo'lsa sahifa aylantirilmaydi va
`click` yuborilmaydi — chizish ilovalari shunday ishlaydi.

**Binar ma'lumotlar** (`browser_js.c`). `fetch`/XHR javobi JS'ga `ArrayBuffer` sifatida beriladi,
so'rov tanasi ham `ArrayBuffer` bo'lishi mumkin. UTF-8 kodlash/dekodlash C'da (`utf8enc`,
`utf8dec`: BOM, noto'g'ri baytlar → U+FFFD yoki `fatal`). `Blob`, `File`, `FormData`
(`multipart/form-data` chegarasi bilan), `Response` (baytlar asosida), `TextEncoder`/`TextDecoder`
prelude'da JS bilan yozilgan.

**SVG** (`svg.c`). O'zimizning kichik XML tahlilchisi (20 000 tugungacha, `CDATA`, izohlar,
`&...;` belgilar) daraxt quradi, keyin `canvas.c` 2D dvigateli bilan chiziladi: `path` (barcha
buyruqlar, yoylar `A` — markaz parametrlariga o'giriladi), `rect` (`rx/ry`), `circle`, `ellipse`,
`line`, `polyline`, `polygon`, `text`/`tspan`, `g`, `use` → `symbol` (aylanma havolalar
tekshiriladi), ichma-ich `svg`. Uslublar meros bo'ladi: `fill`, `stroke`, chiziq qalinligi/uchlari,
`opacity`, `fill-rule`, `currentColor`, `display`/`visibility`, shrift. Atributlar, `style=""` va
oddiy `<style>` qoidalari (teg/`.class`/`#id`). `transform` (`matrix`, `translate`, `scale`,
`rotate(a,cx,cy)`, `skewX/Y`), `viewBox` + `preserveAspectRatio`, chiziqli/radial gradientlar
(`href` meros, `objectBoundingBox`, `gradientTransform`). SVG uch yo'l bilan keladi: `<img src=x.svg>`
(`image_decode` ichida aniqlanadi), sahifa ichidagi `<svg>` (HTML tahlilchisi uni butunligicha
`data:image/svg+xml;raw,` rasmga aylantiradi) va `data:` manzillar (`;base64`, `%XX`). Ichki SVG
`currentColor` ni joylashtirishdan keyin ota element rangidan oladi; rang o'zgarsa (tungi rejim,
`:hover`) qayta chiziladi. Vektor ekran zichligida (`html_css_scale`) chiziladi, shuning uchun aniq.

**Gradient fonlar va soyalar**. `background`/`background-image` da `linear-gradient()` (burchak,
`to right bottom` kabi yo'nalishlar) va `radial-gradient()` (markazdan eng uzoq burchakkacha), 8 tagacha
rang nuqtasi (`%` pozitsiyalar, `transparent` bilan to'g'ri aralashish). Gradient tanlanmagan
joylarda (matn kontrasti) o'rtacha rang ishlatiladi. `box-shadow` — birinchi tashqi soya (`x y blur
spread rang`), `border-radius` ni kuzatadi. Ikkalasi ham `hdoc_t.decos` da saqlanadi (`HB_RECT.deco`),
chizishda `gfx_gradient_rrect` va `gfx_shadow` bilan.

**Veb-shriftlar** (`@font-face`, `font-family`). CSS tahlilchisi `@font-face` qoidalarini (oila,
og'irlik, kursiv, `src` ro'yxatidan o'qiy oladigan birinchi manba — TTF, OTF, WOFF yoki WOFF2;
EOT va SVG o'tkazib yuboriladi) jadval manzili bilan saqlaydi. Sahifa yuklanayotganda (ko'rsatishdan
oldin, matn bir marta joylashishi uchun) shriftlar yuklanadi, WOFF jadvallari zlib bilan ochiladi
(`woff_decode`), WOFF2 esa `woff2.c` da: hamma jadvallar bitta Brotli oqimidan ochiladi, "transform"
qilingan `glyf`/`loca` (konturlar, nuqtalar, bayroqlar, triplet-kodlangan koordinatalar, tarkibiy
glif va ko'rsatmalar alohida oqimlarda) qaytadan TrueType glif ko'rinishiga yig'iladi, `hmtx`
transformida yon chekinish glif `xMin` dan tiklanadi; natija oddiy sfnt (jadvallar teg bo'yicha,
nazorat yig'indilari bilan). Dekoder fontTools natijasi bilan glifma-glif solishtirilgan va
buzilgan oqimlar bilan ASan/UBSan ostida sinalgan, `font_add()` ularni dinamik shriftlar jadvaliga qo'shadi (44 tagacha, eng eskisi
chiqariladi; bir manba qayta yuklanmaydi). Joylashtirishda element `font-family` ro'yxatidagi
birinchi mos oila tanlanadi, og'irlik va kursiv bo'yicha eng yaqin yuz olinadi. Shriftda belgi
bo'lmasa (masalan, kirill yoki `oʻ`) — u Inter'dan olinadi.

stb_truetype ma'lumot chegaralarini tekshirmagani uchun ishonchsiz shrift avval `font_validate`
dan o'tadi: jadval katalogi va barcha jadvallar fayl ichida, `head`/`hhea` o'lchamlari (masshtab
cheksiz bo'lmasligi uchun), `hmtx` hajmi, `cmap` qism-jadvallari (4, 6, 12, 13, 14 formatlar ichi
bilan), `loca`/`glyf` mosligi, har bir oddiy glif (konturlar oxirlari o'suvchi, bayroqlar va
koordinatalar glif ichida), murakkab gliflar halqasiz va 8 darajadan chuqur emas, `kern`. Bufer
oxiriga 512 KB nol qo'shiladi. stb'ning o'zida: CFF buferi jadval uzunligi bilan cheklangan (asl
kodda 512 MB edi), ishorali toshishlar tuzatilgan, `assert`lar jarayonni to'xtatmaydi — buzuq glif
bo'sh qoladi va shrift o'chirilib Inter'ga qaytiladi. Veb-shriftlarda kerning o'chirilgan (GPOS
tekshirilmaydi). Glif keshi mutex bilan himoyalangan (SVG matni rasm oqimida ham chiziladi). Bularning
hammasi ASan/UBSan ostida o'n minglab buzilgan TTF/OTF/WOFF fayllari bilan sinalgan.

**`text-shadow` va `filter`**. Matn soyasi meros bo'ladi (`hdoc_t.decos`, `HB_TEXT.deco`): xira
bo'lmasa siljitilgan matn, aks holda matn niqobi uch martalik quti filtri (Gauss'ga yaqin) bilan
xiralashtiriladi. `filter` burilgan elementlar uchun yozilgan qatlam mexanizmidan foydalanadi:
element alohida qatlamga chiziladi (oldindan ko'paytirilgan ARGB), keyin funksiyalar ketma-ket
qo'llanadi — rang funksiyalari (`grayscale`, `sepia`, `saturate`, `hue-rotate`, `invert`,
`brightness`, `contrast`, `opacity`) bitta 5×5 matritsaga yig'iladi, `blur()` va `drop-shadow()`
ularning orasida bajariladi. Qatlam chegarasi filtr yoyilishi qadar kengaytiriladi. Rasmlar CSS
`width`/`height` ni hisobga oladi; SVG ko'rsatish o'lchamidan kichik chizilgan bo'lsa shu o'lchamda
qayta chiziladi.

**Web Storage** (`webstore.c`). Har manba (`https://host:port`) uchun alohida ombor, 1 MB.
`localStorage` brauzer papkasida `storage/<xesh>.ls` fayllarida (atomar yozuv, fayl boshida manba
nomi — xesh to'qnashuvini tekshirish uchun), `sessionStorage` varaq identifikatori (`sid`) bilan
xotirada, varaq yopilganda o'chadi. JavaScript tomonida `Storage` — Proxy (`localStorage.x = 1`
ham ishlaydi), API metodlari nomli kalitlarni yashirmaydi.

### Qulf ekrani

`shell/lock.c` — PIN `/data/system/lock.conf` (0600) da tuz (16 bayt) va
PBKDF2-HMAC-SHA256 (20000 iteratsiya) ko'rinishida saqlanadi; xatolar soni va kutish muddati
ham shu yerda (qayta yuklash bilan bekor bo'lmaydi). Ilova PIN'ni o'rnata olmaydi: Sozlamalar
`MSG_LOCK` yuboradi, qobiq `PERM_SYSTEM` va ichki ilova ekanini tekshirib, PIN'ni o'zi so'raydi.
Holat (`sec_lock_pin`) ilovalarga `MSG_PREF` bilan uzatiladi. `KEY_POWER` ekranni
o'chiradi/yoqadi; o'chganda qulf yoqiladi.

## Paketlar va Do'kon

**Format** (`system/pkg/pkgfmt.c`): `NURPKG02` + manifest + ilova (statik ELF) + resurslar + imzo +
ochiq kalit. Imzo ECDSA P-256 / SHA-256 (imzodan oldingi hamma narsa ustidan). Eski `NURPKG01`
(resurslarsiz) ham qabul qilinadi. Resurslar arxivi `NRES`: nomlar faqat `[a-z0-9_.-/]`, `..`,
boshidagi `/` yoki `.` va takrorlar rad etiladi, ≤512 fayl, ≤16 MB. O'rnatuvchi ularni
`/data/pkg/<id>/res/` ga `O_EXCL|O_NOFOLLOW` bilan yozadi; ilova `NUR_APP_RES` orqali topadi. Paketni kompyuterda `tools/nurpkg.c` yasaydi.

**O'rnatuvchi** `/system/bin/pkg` (root sifatida, faqat shell ishga tushiradi):

1. Imzoni, arxitekturani (manifest va ELF `e_machine`) tekshiradi.
   Muallif kaliti (SHA-256 barmoq izi) `/system/etc/pkg/trusted` da bo'lishi shart; bo'lmasa
   faqat `sec_unknown_sources` sozlamasi yoqilgan bo'lsa (Sozlamalar → Ilovalar). `sec_`
   bilan boshlanuvchi sozlamalarni faqat `PERM_SYSTEM` ilovasi o'zgartira oladi.
2. Yangilanishda: kalit avvalgisi bilan bir xilmi (`cert.der`), `version_code` kamaymaganmi.
3. `/data/pkg/.tmp-<id>` ga yozadi, `fsync` qiladi va `rename` bilan almashtiradi
   (yarim o'rnatilgan holat qolmaydi).
4. Yangi ilovaga 10100 dan boshlab bo'sh uid beradi (yangilanishda uid saqlanadi).

O'chirish `/data/pkg/<id>`, `/data/app/<id>` va ruxsatlarni o'chiradi. Ichki ilovalarni o'chirib bo'lmaydi.

**shell** `/data/pkg` o'zgarganini sezadi va bosh ekrandagi ilovalar ro'yxatini yangilaydi.
O'rnatilgan ilovaga faqat foydalanuvchi bera oladigan ruxsatlar (Internet) beriladi.

**Do'kon** (`apps/store.c`, `repo.c`) ombordan `<url>/<arch>/index.txt` ni oladi (standart:
`https://repo.nur.test:8765`), paketni o'z papkasiga (`/data/app/store/`) yuklab oladi, uning
SHA-256'ini indeksdagi bilan solishtiradi va shell'ga `MSG_INSTALL` yuboradi. Indeksda muallif
kaliti ham bor — Do'kon muallif nomini (yoki "Nomaʼlum muallif") ko'rsatadi. Asosiy tekshiruvlarni
baribir `pkg` bajaradi. Shell o'rnatishdan keyin paket faylini o'chiradi — Do'kon shundan natijani
biladi. "Hammasini yangilash" paketlarni navbat bilan yuklaydi.

**Indeks imzosi**: `index.txt` yonida `index.txt.sig` (`NURSIG1`, ombor ochiq kaliti, ECDSA
imzo). Indeks ichida `#expires=<unix vaqt>` — eskirgan indeks qabul qilinmaydi (eski versiyani
qayta yuborish hujumidan himoya). Ombor kaliti `/system/etc/pkg/repos` ro'yxatida bo'lishi
shart; imzo noto'g'ri bo'lsa Do'kon ro'yxatni ko'rsatmaydi, qobiq yangilanish bildirishnomasini
chiqarmaydi. Indeksni `nurpkg index <papka> <ombor_kaliti.pem> [kun]` imzolaydi.

**Yangilanishlar**: qobiq yuklangandan 90 s keyin va har 6 soatda indeksni tekshiradi.
"Avtomatik yangilash" (`sec_auto_update`, standart yoqilgan) bo'lsa paketlarni
`/data/system/updates/` ga birma-bir yuklaydi, SHA-256'ni tekshiradi va `pkg install` qiladi
(hozir ochiq turgan ilova keyingi safarga qoldiriladi). O'chirilgan bo'lsa faqat
"N ta ilova uchun yangilanish bor" bildirishnomasi chiqadi.

## Arxitekturalar

| | x86_64 | arm64 |
|---|---|---|
| Kernel | `x86_64_defconfig` → `bzImage` | `defconfig` + `virt.config` → `Image` |
| Fragmentlar | `common` + `qemu-x86_64` (8250, CMOS RTC) | `common` + `qemu-arm64` (PL011, PL031, virtio-mmio) |
| QEMU | `qemu-system-x86_64` (KVM) | `qemu-system-aarch64 -machine virt -cpu max` |
| Konsol | `ttyS0` | `ttyAMA0` (init `/sys/class/tty/console/active` dan aniqlaydi) |
| Natija | `out/` | `out/arm64/` |

Arxitektura `ARCH=arm64` (make) yoki `NUR_ARCH=arm64` (skriptlar) bilan tanlanadi (`scripts/arch.sh`).
Foydalanuvchi qismi `aarch64-linux-gnu-gcc` bilan statik yig'iladi; seccomp filtri joriy
arxitekturaning audit qiymatini tekshiradi.
