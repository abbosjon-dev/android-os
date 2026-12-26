# Nur OS

**Android Common Kernel** ustida qurilgan, o'zimizning UI'ga ega mustaqil operatsion tizim.
Kernel'dan yuqoridagi hamma narsa — init, grafik qobiq, ilovalar — noldan yozilgan.
Android framework ham, Google xizmatlari ham yo'q.

> "Nur OS" — vaqtinchalik nom. Uni `system/ui/ui.h` (`OS_NAME`) va `system/init/init.c` ichida almashtirish mumkin.

<p>
<img src="docs/images/browser-webaudio.png" width="200">
<img src="docs/images/browser-sticky.png" width="200">
<img src="docs/images/browser-audio.png" width="200">
<img src="docs/images/music.png" width="200">
<img src="docs/images/music-list.png" width="200">
<img src="docs/images/lock-music.png" width="200">
<img src="docs/images/browser-fonts.png" width="200">
<img src="docs/images/browser-filter.png" width="200">
<img src="docs/images/browser-svg.png" width="200">
<img src="docs/images/browser-gradient.png" width="200">
<img src="docs/images/calendar.png" width="200">
<img src="docs/images/calendar-edit.png" width="200">
<img src="docs/images/browser-rotate.png" width="200">
<img src="docs/images/home-page2.png" width="200">
<img src="docs/images/gallery.png" width="200">
<img src="docs/images/gallery-viewer.png" width="200">
<img src="docs/images/browser-canvas.png" width="200">
<img src="docs/images/browser-pseudo.png" width="200">
<img src="docs/images/clock-ring.png" width="200">
<img src="docs/images/files.png" width="200">
<img src="docs/images/browser-select.png" width="200">
<img src="docs/images/browser-anim.png" width="200">
<img src="docs/images/browser-transform.png" width="200">
<img src="docs/images/browser-areas.png" width="200">
<img src="docs/images/browser-checkbox.png" width="200">
<img src="docs/images/browser-js.png" width="200">
<img src="docs/images/browser-flex.png" width="200">
<img src="docs/images/lock.png" width="200">
<img src="docs/images/lock-pin.png" width="200">
<img src="docs/images/settings-lock.png" width="200">
<img src="docs/images/home-icons.png" width="200">
<img src="docs/images/browser-box.png" width="200">
<img src="docs/images/browser-tabs.png" width="200">
<img src="docs/images/wifi-hidden.png" width="200">
<img src="docs/images/valyuta-flags.png" width="200">
<img src="docs/images/auto-update.png" width="200">
<img src="docs/images/home.png" width="200">
<img src="docs/images/browser.png" width="200">
<img src="docs/images/browser-css.png" width="200">
<img src="docs/images/browser-fetch.png" width="200">
<img src="docs/images/browser-position.png" width="200">
<img src="docs/images/browser-grid.png" width="200">
<img src="docs/images/browser-storage.png" width="200">
<img src="docs/images/browser-scroll.png" width="200">
<img src="docs/images/browser-websocket.png" width="200">
<img src="docs/images/pinch-zoom.png" width="200">
<img src="docs/images/wifi.png" width="200">
<img src="docs/images/wifi-password.png" width="200">
<img src="docs/images/wifi-wpa3.png" width="200">
<img src="docs/images/keyboard-cyrillic.png" width="200">
<img src="docs/images/notes-select.png" width="200">
<img src="docs/images/store.png" width="200">
<img src="docs/images/store-signed.png" width="200">
<img src="docs/images/updates.png" width="200">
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

## Hozir nima bor (v2.3)

| Qism | Tavsif |
|---|---|
| **Kernel** | Android Common Kernel `android16-6.12`, QEMU uchun sozlangan (virtio-gpu, virtio-input, virtio-sound, binder). **x86_64 va arm64** |
| **init** | O'zimizning PID 1: fayl tizimlarini ulaydi, xizmatlarni ishga tushiradi va yiqilsa qayta ishga tushiradi, qayta yuklash va o'chirishni bajaradi |
| **shell** | O'zimizning grafik qobiq va kompozitor: 2D renderer (anti-aliasing, gradient, soya), Inter shrifti, sensorli ekran, animatsiyalar |
| **Ekran (DRM/KMS)** | To'g'ridan-to'g'ri DRM/KMS: dumb buffer, page flip, vsync. DRM bo'lmasa `/dev/fb0` ga qaytadi |
| **Alohida jarayonlar** | Har bir ilova o'z jarayonida (`apphost`) ishlaydi. Ilova qulasa, faqat o'zi yopiladi: qobiq ishlashda davom etadi va "… kutilmaganda toʻxtadi" degan bildirishnoma chiqaradi |
| **Ovoz** | O'zimizning ALSA klienti (libasound'siz, to'g'ridan-to'g'ri `ioctl`), qobiqdagi **mikser**: ilovalar ovozni umumiy xotiradagi halqa bufer orqali beradi (qulf ham, tizim chaqiruvi ham yo'q), qobiq ularni qayta namunalab (8–192 kHz → 48 kHz) aralashtiradi. Umumiy balandlik va bildirishnoma ovozi (Sozlamalar → Ovoz), ovoz chiqayotganda holat qatorida nota belgisi. **"Hozir yangramoqda"** kartochkasi tezkor panelda va qulf ekranida (PIN so'ramasdan pauza/keyingi/oldingi) |
| **Tarmoq** | `netd`: o'zimizning DHCP klienti (IP, shlyuz, DNS). O'zimizning DNS resolver (`/etc/hosts` bilan) va HTTP/1.1 klienti (GET/POST) |
| **Wi-Fi** | `wifid`: o'zimizning nl80211 klienti (libnl'siz), tarmoqlarni qidirish, **WPA2-PSK** va **WPA3-SAE** (SAE "Dragonfly" va 4 bosqichli kalit almashinuvi o'zimizniki, PMF majburiy, mbedTLS kriptografiyasi), ochiq tarmoqlar, DHCP, saqlangan tarmoqlarga avtomatik ulanish, **yashirin tarmoqlar** (nomi bilan qo'shish, yo'naltirilgan qidiruv), noto'g'ri parolni aniqlash. Sozlamalar → Wi-Fi |
| **Brauzer** | O'zimizning HTML dvigateli: matn, sarlavhalar, ro'yxatlar, havolalar, rasmlar (PNG/JPEG/GIF), formalar (qidiruv, GET/POST), tarix, HTTPS qulfi. **CSS**: `<style>`, tashqi `<link>` jadvallar, `style=""`; selektorlar (teg, `.class`, `#id`, avlod/bola), spetsifiklik, `!important`, `@media`; rang, fon, shrift, tekislash, `display`, chekinishlar, **`padding`, `border` (har tomon alohida), `border-radius`, `max-width`, `margin: auto`**. **Varaqlar** (8 tagacha, har biri o'z tarixi bilan), havolani uzoq bosib "Yangi varaqda ochish" / "Havolani nusxalash". **Ikki barmoq bilan kattalashtirish** (pinch zoom). **Flexbox** (`display:flex`, yo'nalish, `flex-wrap`, `justify-content`, `align-items`, `gap`, `flex-grow`/`flex-basis`). **JavaScript** (QuickJS): DOM (`getElementById`, `querySelector`, `createElement`, `innerHTML`, `classList`, `style`, `dataset`…), `addEventListener`/`onclick`, `click`/`submit`/`input` hodisalari, `setTimeout`/`setInterval`, tashqi `<script src>`; har sahifa alohida muhitda, xotira (64 MB) va vaqt chegarasi bilan. **`fetch`** va **`XMLHttpRequest`** (GET/POST/PUT…, JSON, `URL`, `URLSearchParams`, `Headers`), **CORS** tekshiruvi, HTTPS sahifadan HTTP so'rov bloklanadi. **Cookie'lar** (`Set-Cookie`, `document.cookie`, `HttpOnly`, `Secure`, muddat; diskda saqlanadi, bosh sahifadan tozalash). **CSS `position`** (`relative`, `absolute`, `fixed`, **`sticky`** — `top`/`bottom` bilan aylantirishda yopishib turadi, ota blokdan chiqmaydi; `top/right/bottom/left`, `inset`) va **`z-index`**, `height`/`min-height`. **CSS grid** (`grid-template-columns`: px, %, `fr`, `auto`, `minmax()`, `repeat()`, `repeat(auto-fill, …)`; `grid-column: span N` / `1 / -1`; `gap`). **`overflow: hidden`** (ichma-ich kesish) va **`overflow: auto/scroll`** — blok ichida barmoq bilan aylantirish (inersiya bilan, chetga yetganda sahifa aylanadi), `max-height`. **`localStorage`** (diskda, har sayt uchun 1 MB) va **`sessionStorage`** (varaq uchun). JS: `scrollTop`/`scrollLeft`, `scrollHeight`, `clientHeight`, `offsetTop`…, `getBoundingClientRect()`, `scrollIntoView()`, `window.scrollTo`/`scrollY`. **WebSocket** (`ws://` va `wss://`, matn va binar xabarlar, bo'laklangan xabarlar, ping/pong, subprotokollar, cookie va `Origin`; HTTPS sahifadan `ws://` bloklanadi). **CSS `transform`** (`translate`, `scale`, `matrix`, `transform-origin`; bosish va maydonlar ham o'zgartirilgan joyda ishlaydi), blok `width` va `box-sizing`. **Grid**: `grid-row`, `grid-area`, `grid-template-areas`, `grid-template-rows`/`grid-auto-rows`, avtomatik joylashtirish (bo'sh kataklarni to'ldiradi). **Checkbox va radio** (guruhlar, `checked`, `change` hodisasi, forma yuborish). **`Blob`/`File`**, **`FormData`** (formadan yoki qo'lda; `multipart/form-data` bilan yuboriladi), **`TextEncoder`/`TextDecoder`**, `atob`/`btoa`; `fetch`/XHR binar javoblar (`arrayBuffer()`, `blob()`, `responseType`), WebSocket `binaryType = 'blob'`. **`<select>`** (pastdan chiquvchi tanlash oynasi, `selectedIndex`, `options`), **`<input type=range>`** (`min`/`max`/`step`, barmoq bilan surish, `input`/`change`), **`<label>`** bosish (`for` yoki ichidagi maydon). **CSS animatsiyalar**: `opacity` (guruh shaffofligi, avlodlarga ko'paytiriladi), **`@keyframes`** va `animation` (davomiylik, kechikish, takror, `alternate`, `fill-mode`, `paused`, `ease`/`cubic-bezier()`/`steps()`), **`transition`** (`transform` va `opacity`; JS sinf yoki uslubni o'zgartirsa silliq o'tadi), `animationstart`/`animationend`/`transitionend` hodisalari. **Yuklab olish**: HTML bo'lmagan fayllar `Yuklanmalar` papkasiga saqlanadi (`Content-Disposition` nomi bilan). **Siqilgan javoblar**: `Accept-Encoding: br, gzip, deflate` — HTML, CSS, JS, `fetch` va rasmlar kamroq trafik bilan yuklanadi (Brotli dekoderi, natija hajmi cheklangan). **`<canvas>` 2D**: yo'llar, `arc`/`bezierCurveTo`/`ellipse`/`roundRect`, anti-aliasing bilan to'ldirish (`nonzero`/`evenodd`) va chiziq (`lineJoin`, `lineCap`), chiziqli va radial gradientlar, `translate`/`rotate`/`scale`/`setTransform`, `clip`, `globalAlpha`, `globalCompositeOperation`, `fillText` (burilgan matn ham), `measureText`, `drawImage`, `getImageData`/`putImageData`, `Path2D`, `isPointInPath`; ekran zichligida chiziladi. **Sensorli hodisalar**: `touchstart`/`touchmove`/`touchend`, `pointer*`, `mouse*` (koordinatalar bilan), `preventDefault()` aylantirishni to'xtatadi. **CSS psevdo-klasslar**: `:first-child`, `:last-child`, `:nth-child(2n+1)`, `:nth-of-type`, `:only-child`, `:not()`, `:is()`, `:where()`, `:checked`, `:disabled`, `:enabled`, `:focus`, `:empty`, `:root`; **atribut selektorlari** (`[type=checkbox]`, `^=`, `$=`, `*=`, `~=`, `\|=`, `i`), **`+` va `~`** kombinatorlari — CSS'da ham, `querySelector`/`matches`/`closest` da ham. **`::before`/`::after`** psevdo-elementlari (`content`: matn, `\XXXX` belgilar, `attr()`, `open-quote`/`close-quote`). **`transform: rotate()`/`skew()`** (`rotate3d` z o'qi bo'yicha, `matrix()` burilish bilan): burilgan element alohida qatlamga chizilib, shaffofligi saqlangan holda silliq (bilinear) burib qo'yiladi; `@keyframes` va `transition` burilishni ham animatsiya qiladi, bosish burilgan joyda ishlaydi. **SVG**: sahifa ichidagi `<svg>`, `<img src="x.svg">` va `data:` manzillar (`base64`, `%XX`); yo'llar (yoylar bilan), shakllar, matn, `use`/`symbol`, `transform`, `viewBox`, chiziqli va radial gradientlar, `<style>` qoidalari, `currentColor` (ikonkalar matn rangini oladi); ekran zichligida aniq chiziladi. **Gradient fonlar** (`linear-gradient()` burchak/yo'nalish bilan, `radial-gradient()`, `transparent`) va **`box-shadow`** (xira soya, `spread`, yumaloq burchaklar bilan). **Veb-shriftlar**: `@font-face` (TTF, OTF, WOFF, **WOFF2**; og'irlik va kursiv bo'yicha tanlash), `font-family`; belgisi yo'q harflar Inter'dan olinadi; ishonchsiz shrift fayllari yuklashdan oldin to'liq tekshiriladi. **`text-shadow`** (xira yoki qattiq). **CSS `filter`**: `blur`, `grayscale`, `sepia`, `saturate`, `hue-rotate`, `invert`, `brightness`, `contrast`, `opacity`, `drop-shadow` (bir nechtasini ketma-ket, `transform` bilan birga). **Ovoz**: `<audio>` (`controls` — o'zimizning pleyer paneli, `autoplay`, `loop`, `muted`, ichidagi `<source>`), **`new Audio()`**, `play()`/`pause()`/`load()`, `currentTime` (o'tkazish), `duration`, `paused`/`ended`, `volume`, `canPlayType()`, hodisalar (`loadedmetadata`, `canplay`, `play`, `playing`, `pause`, `timeupdate`, `seeked`, `ended`, `error`); MP3/OGG/WAV, bir nechta ovoz bir vaqtda aralashtiriladi, pauza va o'tkazish darhol eshitiladi; ovoz fayli havolasi pleyerli sahifa bo'lib ochiladi; fonda ijro, tezkor panel va qulf ekranida boshqaruv. **Web Audio API**: `AudioContext` va `OfflineAudioContext`, `OscillatorNode` (sinus, kvadrat, arra, uchburchak, `PeriodicWave`), `AudioBufferSourceNode` (takror, `loopStart`/`loopEnd`, `playbackRate`, `detune`), `GainNode`, `BiquadFilterNode` (8 turi, `getFrequencyResponse`), `DelayNode` (aks-sado halqalari ham), `StereoPannerNode`, **3D `PannerNode`** va `AudioListener` (azimut, `linear`/`inverse`/`exponential` masofa modellari, yo'nalish konusi, avtomatlashtiriladigan joylashuv; `HRTF` ham equalpower bilan), `ConstantSourceNode`, `DynamicsCompressorNode`, `WaveShaperNode`, `AnalyserNode` (FFT spektr va to'lqin); `AudioParam` avtomatlashtirish (`setValueAtTime`, chiziqli/eksponensial o'tish, `setTargetAtTime`, `setValueCurveAtTime`, bekor qilish), tugunni parametrga ulash (LFO), `decodeAudioData` (MP3/OGG/WAV), **`createMediaElementSource`** (`<audio>` elementini grafga ulash — filtr, panorama, analizator), `start`/`stop` aniq vaqtda, `onended`, `suspend`/`resume`/`close`; 128 namunali bloklarda hisoblanadi, ovoz alohida oqimda to'ldiriladi (sahifa band bo'lsa ham uzilmaydi). Rasmlar CSS `width`/`height` ni hisobga oladi |
| **HTTPS** | TLS 1.3 / 1.2 (mbedTLS), sertifikatlar har doim tekshiriladi (Mozilla CA to'plami). Yo'naltirishlarga (301/302) ergashadi |
| **Ilovalar xavfsizligi** | Har bir ilova o'z uid'i bilan (10000+), faqat o'z papkasiga (`/data/app/<id>`) yoza oladi. seccomp xavfli tizim chaqiruvlarini bloklaydi. Ruxsatlar: `Internet` (yo'q bo'lsa — ilova tarmoqdan butunlay uzilgan), `Tizim` (qayta yuklash/o'chirish) |
| **Ruxsat so'rash** | Ilova birinchi ochilganda Internet ruxsati so'raladi. Sozlamalar → Ilovalar va ruxsatlar: ruxsatni o'chirib qo'yish va ilovani o'chirish |
| **Paketlar** | `.nurpkg` — ECDSA P-256 bilan imzolangan paket. `pkg` o'rnatuvchisi imzo, arxitektura, kalit mosligi, versiyani va **muallif kaliti ishonchli ro'yxatda** (`/system/etc/pkg/trusted`) ekanini tekshiradi. Boshqa mualliflar — faqat Sozlamalarda "Nomaʼlum mualliflar" yoqilsa |
| **Do'kon** | HTTPS ombordan (`index.txt`) ilovalar ro'yxatini oladi, **indeks imzosini** (ECDSA, `index.txt.sig`, muddati bilan) ishonchli ombor kalitlari (`/system/etc/pkg/repos`) bo'yicha tekshiradi, muallif nomini ko'rsatadi, yuklangan paketning SHA-256'ini tekshiradi, o'rnatadi/yangilaydi, **"Hammasini yangilash"**. Qobiq fonda yangilanishlarni tekshiradi va **avtomatik o'rnatadi** (Sozlamalar → "Avtomatik yangilash"; o'chirilsa — faqat bildirishnoma). Ochiq turgan ilova yangilanmaydi |
| **SDK** | `libnur.a` + sarlavhalar, `nurpkg` vositasi va namuna ilova **Valyuta** (Markaziy bank kurslari, bayroqlar bilan). **Ilova resurslari**: paket ichida rasmlar va boshqa fayllar (`res.h`), `icon.png` — bosh ekrandagi ikonka. Qarang: [sdk/README.md](sdk/README.md) |
| **Multi-touch** | Bir nechta barmoq (MT protokol B), ikki barmoq bilan kattalashtirish hodisasi (`EV_PINCH`) ilovalarga yetkaziladi |
| **Doimiy xotira** | `/data` alohida diskda (ext4). Sozlamalar va eslatmalar qayta yuklashdan keyin ham saqlanib qoladi |
| **Ekran klaviaturasi** | O'zbek lotin (`oʻ`, `gʻ`) va **kirill** (`ў`, `қ`, `ғ`, `ҳ`) alifbolari, katta harf, raqam/belgilar sahifasi, kursor strelkalari |
| **Matn tahrirlash** | Kursor, uzoq bosib belgilash va tutqichlar, Nusxa / Kesish / Qoʻyish menyusi, Ctrl+A/C/X/V. Almashinuv buferi ilovalar o'rtasida ishlaydi (qobiq orqali, faqat oldingi plandagi ilova o'qiy oladi) |
| **Qulf ekrani** | **PIN kod** (4–8 raqam, PBKDF2-HMAC-SHA256 bilan saqlanadi), yoqish tugmasi ekranni o'chiradi/yoqadi, harakatsizlikdan keyin avtomatik o'chish (Sozlamalar → Ekran va qulf). 5 marta noto'g'ri kiritilsa kutish vaqti har safar ikki baravar oshadi (1 soatgacha). PIN'ni faqat qobiq tekshiradi — ilovalar ko'rmaydi |
| **Tezkor panel** | Yuqoridan pastga surilganda ochiladi: tungi rejim, animatsiyalar, bildirishnomalar |
| **Bildirishnomalar** | Ekran tepasida qisqa banner va paneldagi ro'yxat |
| **Fayllar** | Umumiy xotira `/data/media` (`Yuklanmalar`, `Hujjatlar`, `Rasmlar`): ko'rish, saralash (nom/sana/hajm), papka va matn fayli yaratish, nomini o'zgartirish, nusxa olish/ko'chirish, o'chirish, matnni tahrirlash, rasmlarni ko'rish, xotira hajmi. Faqat **`Xotira`** ruxsati (`PERM_STORAGE`) bor ilovalar kira oladi (umumiy guruh `media`, setgid papkalar) |
| **Galereya** | Umumiy xotiradagi barcha rasmlar (eng yangisi birinchi) uch ustunli to'rda, kichik nusxalar fonda tayyorlanadi. To'liq ekranli ko'ruvchi: chapga/o'ngga surish, **ikki marta teginish yoki chimdish bilan kattalashtirish** (8× gacha), surib ko'rish, ma'lumot (o'lcham, hajm, sana, joyi) va o'chirish |
| **Soat** | Soat, **budilnik** (12 tagacha, hafta kunlari, takrorlash), sekundomer (aylanalar, eng tez/sekin), **taymer** (tayyor vaqtlar, progress halqasi). Ilova yopiq bo'lsa ham qobiq uni fonda ishga tushirib turadi: vaqt kelganda ekran yonadi va jiringlash oynasi ochiladi ("5 daqiqadan keyin" bilan) |
| **Musiqa** | Umumiy xotiradagi **MP3, OGG Vorbis va WAV** fayllar (fon oqimida qidiriladi), ID3v2 va Vorbis teglari (nom, ijrochi, albom, **muqova rasmi**), davomiylik. Pleyer: jarayon chizig'ini surish, oldingi/keyingi, aralash, takrorlash (hammasi / bittasi), tizim ovoz balandligi. **Fonda ijro** — ilova yopilganda va ekran qulflanganda ham davom etadi; qo'shiqlar orasida chastota o'zgarsa uzilishsiz o'tadi. Uchta namunaviy kuy (o'zimiz sintez qilganmiz, CC0) |
| **Kalendar** | Oy ko'rinishi (yonga surib yoki strelkalar bilan oy almashtirish, "Bugun"), kunlik tadbirlar ro'yxati, tadbir qo'shish/tahrirlash/o'chirish: nom, sana, vaqt yoki butun kun, **eslatma** (vaqtida, 10 daqiqa, 1 soat, 1 kun oldin), **takrorlash** (har hafta/oy/yil), rang. O'zbekistonning rasmiy bayramlari belgilangan. Eslatmalar ilova yopiq bo'lsa ham keladi (qobiq uni fonda ishga tushiradi) |
| **Bosh ekran** | Ilovalar **sahifalarga** bo'linadi: yonga surib almashtiriladi, pastda sahifa nuqtalari (o'rnatilgan paketlar ham keyingi sahifalarda chiqadi) |
| **Ilovalar** | Soat, Kalkulyator, Eslatmalar, **Ob-havo** (internetdan, 8 ta shahar), **Tarmoq** (holat va internetni tekshirish), Monitor (CPU, xotira, jarayonlar), Sozlamalar (Wi-Fi bilan), Haqida, **Do'kon**, **Brauzer**, **Fayllar**, **Galereya**, **Kalendar** |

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

**Ovoz** (QEMU 8.2+, `virtio-sound`): PulseAudio/PipeWire bo'lsa o'zi ulanadi. Boshqacha:

```bash
NUR_AUDIODEV=pipewire make run              # yoki alsa, sdl, coreaudio, none
NUR_AUDIODEV="wav,path=ovoz.wav" make run   # chiqishni faylga yozish
```

**Do'kon va ilovalar:**

```bash
make serve-repo          # namuna ilovalarni yig'ib, imzolab, HTTPS omborni ochadi (alohida terminalda)
make run                 # Do'kon ilovasida "Valyuta" paydo bo'ladi
```

Sinov ombori `https://repo.nur.test:8765` — sertifikatini `make` o'zi yaratgan sinov CA'si imzolaydi
(`out/keys/repo-ca.crt`, faqat ishlab chiqish tasvirlari unga ishonadi; `NUR_DEV_CA=0` bilan o'chiriladi).
Imzolash kaliti `out/keys/developer.pem` barmoq izi tasvirdagi ishonchli mualliflar ro'yxatiga
avtomatik yoziladi; boshqa mualliflarni `config/pkg-trusted` ga qo'shish mumkin
(`out/host/nurpkg fingerprint <kalit.pem>`).

**Wi-Fi (QEMU'da sinov):** `mac80211_hwsim` virtual radiolari bilan, kirish nuqtasi (hostapd) tizimning o'zida:

```bash
sudo apt install hostapd                       # sinov tasviriga nusxalanadi
NUR_TEST_WIFI=1 make -B out/initramfs.cpio.gz  # wlan1: "NurTest" (WPA2, parol: nurparol123), wlan2: "Ochiq Kafe",
                                               # wlan3: "Nur WPA3" (WPA3-SAE, parol: uchinchiavlod)
                                               # wlan4: yashirin "Maxfiy Nur" (WPA2, parol: yashirin123)
KERNEL_ARGS="mac80211_hwsim.radios=5" make run # Sozlamalar → Wi-Fi → "+ Yashirin tarmoq qoʻshish"
```

**Boshqarish:** sichqoncha barmoq o'rnida ishlaydi.
- Pastdagi chiziqqa bosish, pastdan yuqoriga surish yoki `Esc` — bosh ekranga qaytish.
- Ekranning eng tepasidan pastga surish — tezkor panel.
- Kompyuter klaviaturasida ham yozish mumkin (Eslatmalarda).
- Yoqish tugmasi (ekranni o'chirish/yoqish) avtomatik testda: `tools/qemu_shot.py --keys "{power}"`.

Seriya konsolda (terminalda) debug uchun `busybox sh` ochiladi.

Boshqa buyruqlar:

| Buyruq | Nima qiladi |
|---|---|
| `make snapshots` | UI'ni QEMU'siz render qiladi va `out/snapshots/*.png` ga yozadi. Dizaynni tez tekshirish uchun |
| `make screenshot` | Tizimni ekransiz yuklaydi va `out/screenshot.png` ni oladi |
| `make run-serial` | Faqat seriya konsol bilan ishga tushirish |
| `tools/qemu_shot.py --tap X,Y --swipe X0,Y0,X1,Y1` | Bosish va surishni simulyatsiya qilib, rasm olish (avtomatik test) |
| `tools/qemu_shot.py --pinch X,Y,D0,D1` | Ikki barmoq bilan kattalashtirish/kichraytirish (virtio-multitouch) |
| `tools/qemu_shot.py --keys "matn"` | Klaviaturada matn yozish (test uchun) |
| `tools/qemu_shot.py --sh "buyruq"` | Test paytida seriya konsolda buyruq bajarish (masalan, `killall -SEGV calculator`) |
| `make reset-data` | `/data` diskini (`out/data.img`) o'chirib, toza holatdan boshlash |
| `make sdk` | `out/sdk/` — ilova yozish uchun kutubxona va sarlavhalar |
| `make repo` | `sdk/examples/*` ni yig'ib, `out/repo/<arch>/` ga imzolangan paketlar, `index.txt` va uning imzosini (`index.txt.sig`, kalit `out/keys/repo-index.pem`, 90 kun amal qiladi) yozadi |
| `make serve-repo` | Omborni HTTPS orqali `127.0.0.1:8765` da ochadi (QEMU ichidan `https://repo.nur.test:8765`) |
| `wifid scan` / `wifid connect <ssid hex> <parol>` | Seriya konsolda Wi-Fi'ni boshqarish (debug) |
| `ARCH=arm64` | Har qanday buyruq bilan: arm64 uchun yig'ish/ishga tushirish |

## Tuzilma

```
config/kernel/        kernel sozlamalari: common + qemu-x86_64 / qemu-arm64 fragmentlari
system/init/          init — PID 1
system/netd/          tarmoq xizmatlari
  netd.c              simli tarmoq (DHCP klienti)
  wifid.c             Wi-Fi xizmati: qidirish, ulanish, saqlangan tarmoqlar
  nl80211.c           nl80211 (generic netlink) klienti
  wpa.c               WPA2-PSK: PMK, PTK, EAPOL-Key, GTK
  netlib.c            umumiy: interfeyslar, DHCP, resolv.conf
system/ui/            grafik qobiq va ilova xosti
  gfx.c               2D grafika (SDF asosidagi anti-aliasing)
  font.c              matn (stb_truetype + glif keshi)
  display.c           ekran chiqishi (DRM/KMS, zaxira: /dev/fb0)
  input.c             kiritish (evdev: sensor, sichqoncha, klaviatura)
  keyboard.c          ekran klaviaturasi (lotin, kirill, belgilar)
  textedit.c          matn tahrirlash maydoni (kursor, belgilash, nusxa/qo'yish)
  html.c              HTML tahlilchisi va joylashtirish (brauzer uchun)
  css.c               CSS parser, kaskad, selektorlar
  dom.c               DOM daraxti (JavaScript sahifani shu orqali o'zgartiradi)
  image.c             rasmlarni ochish va kichraytirish (stb_image)
  repo.c              ilovalar ombori indeksi (Do'kon, yangilanishlar)
  prefs.c             doimiy sozlamalar (/data/system/settings.conf)
  notify.c            bildirishnomalar
  audio.c             ovoz: ALSA klienti, mikser, ilovalar uchun halqa bufer
  net.c               tarmoq holati, DNS, HTTP/HTTPS klienti
  sandbox.c           ilovalarni cheklash: uid, ruxsatlar, seccomp
  perms.c             foydalanuvchi bergan ruxsatlar (/data/system/permissions.conf)
  pkgdb.c             o'rnatilgan ilovalar ro'yxati (/data/pkg)
  runtime.c           ilova ish sikli (nur_app_run) — SDK'ning kirish nuqtasi
  ipc.h               qobiq ↔ ilova protokoli
  apphost.c           ichki ilovani alohida jarayonda ishga tushiradi
  main.c              qobiq: bosh ekran, kompozitsiya, tezkor panel, jarayonlarni boshqarish
  shell/lock.c        qulf ekrani va PIN kod
  apps/               ichki ilovalar (apps/browser_js.c — brauzer uchun QuickJS bog'lamasi,
                      apps/browser_audio.c — sahifa ovozlari, apps/media_dec.c — MP3/OGG/WAV dekoderi)
system/pkg/           paket formati (pkgfmt.c) va o'rnatuvchi (pkg)
sdk/                  SDK qo'llanmasi va namuna ilovalar (examples/valyuta)
scripts/              kernel, rootfs, QEMU skriptlari (arch.sh — x86_64/arm64)
tools/                nurpkg (paket yasash), test va skrinshot vositalari
assets/fonts/         Inter shrifti (SIL OFL)
third_party/stb/      stb_truetype, stb_image (public domain)
docs/                 arxitektura va yo'l xaritasi
```

Batafsil: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) · [docs/ROADMAP.md](docs/ROADMAP.md)

## Litsenziyalar
- Kernel: GPL-2.0. Kernel'ga kiritilgan o'zgarishlar ochiq bo'lishi shart.
- Inter shrifti: SIL Open Font License 1.1 (`assets/fonts/OFL.txt`).
- stb_truetype, stb_image, stb_vorbis: public domain / MIT.
- minimp3: CC0.
- Namunaviy kuylar (`assets/media`): o'zimiz sintez qilganmiz, CC0.
- hostapd (faqat `NUR_TEST_WIFI=1` sinov tasviriga, kompyuterdan nusxalanadi): BSD.
- mbedTLS: Apache-2.0 (build vaqtida yuklab olinadi, `scripts/build-mbedtls.sh`).
- QuickJS: MIT (build vaqtida yuklab olinadi va SHA-256 tekshiriladi, `scripts/fetch-quickjs.sh`).
- CA sertifikatlar: Mozilla CA to'plami (MPL-2.0), kompyuterning `ca-certificates` paketidan olinadi.
- Loyihaning o'z kodi (init, UI): litsenziya hali tanlanmagan.
