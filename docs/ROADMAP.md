# Yo'l xaritasi

## ✅ 1-bosqich: emulyatorda ishlaydigan asos
- [x] Android Common Kernel (android16-6.12), QEMU x86_64 uchun yig'ish
- [x] O'zimizning init (PID 1): xizmatlar, qayta ishga tushirish, o'chirish
- [x] 2D renderer, shrift, sensorli kiritish
- [x] Bosh ekran, animatsiyali oyna almashish, holat paneli
- [x] Ilovalar: Soat, Kalkulyator, Monitor, Sozlamalar, Haqida
- [x] Avtomatik test vositalari (snapshot, QEMU skrinshot va bosish)

## 2-bosqich: haqiqiy tizim qatlamlari
- [x] Doimiy xotira: `/data` diskda (ext4), sozlamalarni saqlash
- [x] Ekran klaviaturasi (o'zbek lotin)
- [x] Bildirishnomalar va tezkor sozlamalar paneli (yuqoridan pastga surish)
- [x] Surish (scroll) va inertsiya
- [x] Eslatmalar ilovasi (matn kiritish va saqlash namunasi)
- [x] DRM/KMS backend (vsync, page flip) — fbdev o'rniga
- [x] Ilovalarni alohida jarayonlarga ajratish va IPC (o'zimizning protokol: socketpair + memfd)
- [x] Klaviatura: kirill alifbosi, matn ichida kursorni siljitish, nusxa olish/qo'yish
- [x] Bir nechta barmoq (multi-touch), ikki barmoq bilan kattalashtirish

## 3-bosqich: tarmoq va ilovalar
- [x] Tarmoq: virtio-net, DHCP, DNS, HTTP/1.1
- [x] Ob-havo va Tarmoq ilovalari
- [x] HTTPS (TLS 1.3/1.2, sertifikat tekshiruvi)
- [x] Ilovalar uchun xavfsizlik: alohida foydalanuvchi (uid), seccomp, ruxsatlar (Internet, Tizim)
- [x] Ruxsatni foydalanuvchidan so'rash (dialog) va o'chirib qo'yish
- [x] Wi-Fi: nl80211, WPA2-PSK, DHCP, saqlangan tarmoqlar (QEMU `mac80211_hwsim` bilan sinalgan)
- [x] Wi-Fi: WPA3-SAE (PMF bilan)
- [x] Wi-Fi: yashirin tarmoqlar
- [ ] Wi-Fi: WPA2/WPA3 aralash rejim sinovi, Enterprise (802.1X)
- [x] Ilovalar formati va o'rnatuvchi (imzolangan `.nurpkg`, `pkg`), Do'kon
- [x] Ilova SDK (C, `libnur.a`) va namuna ilova (Valyuta)
- [x] SDK: ilovalar uchun o'z resurslari (rasmlar, ikonka)
- [ ] SDK: boshqa tillar (Rust yoki skript tili)
- [x] Do'kon: HTTPS ombor, ishonchli ishlab chiquvchi kalitlari ro'yxati, yangilanish bildirishnomasi va "Hammasini yangilash"
- [x] Do'kon: indeksning o'zini imzolash (muddati bilan, ishonchli ombor kalitlari)
- [x] Do'kon: fonda avtomatik o'rnatish
- [x] Brauzer: o'zimizning HTML dvigateli (matn, rasmlar, formalar, tarix)
- [x] Brauzer: CSS (kaskad, spetsifiklik, `@media`, tashqi jadvallar), pinch zoom
- [x] Brauzer: `padding`/`border`/`border-radius`/`max-width`, bir nechta varaq
- [x] Brauzer: flexbox
- [x] Brauzer: JavaScript (QuickJS, DOM, hodisalar, taymerlar)
- [x] Brauzer: `fetch`/XHR, CORS, cookie'lar
- [x] Brauzer: CSS `position`, `z-index`
- [x] Brauzer: CSS grid, `overflow: hidden`, localStorage/sessionStorage
- [x] Brauzer: `overflow: auto` (ichki aylantirish), `max-height`, JS o'lchov/aylantirish API, WebSocket
- [x] Brauzer: `grid-row`/`grid-template-areas`, `transform`, `Blob`/`FormData`/`TextEncoder`, checkbox/radio
- [x] Brauzer: `<select>`, `<label>` bosish, `range`, CSS animatsiyalar (`@keyframes`, `transition`, `opacity`), fayllarni yuklab olish
- [x] Brauzer: `<canvas>` 2D, sensorli hodisalar (`touch*`, `pointer*`), CSS psevdo-klasslar (`:nth-child`, `:not`, `:checked`, `:focus`…), atribut selektorlari, `+`/`~`
- [x] Brauzer: `transform: rotate()`/`skew()`, `::before`/`::after`
- [x] Brauzer: SVG (ichki, `<img>`, `data:`), gradient fonlar, `box-shadow`
- [x] Brauzer: veb-shriftlar (`@font-face`: TTF/OTF/WOFF), `text-shadow`, CSS `filter`
- [x] Brauzer: `<audio>` va `new Audio()` (MP3/OGG/WAV, hodisalar, media boshqaruvi)
- [x] Brauzer: Web Audio API (ossillyatorlar, filtrlar, kechikish, analizator, `decodeAudioData`, `OfflineAudioContext`)
- [x] Brauzer: `position: sticky`, `createMediaElementSource`
- [x] Brauzer: WOFF2, siqilgan HTTP javoblari (brotli/gzip), 3D `PannerNode`
- [ ] Brauzer: `<video>`, `AudioWorklet`, HTTP keep-alive
- [x] Galereya ilovasi (to'r, surish, chimdib kattalashtirish)
- [x] Kalendar ilovasi (oy ko'rinishi, takrorlanuvchi tadbirlar, fon eslatmalari)
- [x] Bosh ekran sahifalari (12 tadan ko'p ilova)
- [x] Fayllar ilovasi va umumiy xotira (`PERM_STORAGE`)
- [x] Soat: budilnik va taymer (fon rejimida ishlaydi)
- [x] Qulf ekrani: PIN kod, yoqish tugmasi, ekranni avtomatik o'chirish
- [x] Ovoz: virtio-sound, o'zimizning ALSA klienti va mikser, media boshqaruvi (panel, qulf ekrani)
- [x] Musiqa ilovasi (MP3, OGG, WAV; teglar va muqova, fonda ijro)
- [ ] Ovoz: mikrofon (yozib olish), Bluetooth

## 4-bosqich: haqiqiy telefon
- [x] arm64 yig'ish (`qemu-system-aarch64` bilan sinov: UI, tarmoq, HTTPS, sandbox, Do'kon)
- [ ] Maqsad qurilma tanlash (Pixel yoki postmarketOS qo'llab-quvvatlaydigan qurilma)
- [ ] Qurilma kernel'i va drayverlar; yopiq drayverlar uchun libhybris
- [ ] Modem (qo'ng'iroq/SMS), kamera, batareya, sensorlar
- [ ] Imzolangan yangilanishlar (A/B partition, OTA)
