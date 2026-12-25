/* Nur OS — brauzer: sahifa ovozlari (<audio> va new Audio()).
 *
 * Har bir audio element — shu moduldagi yozuv (id > 0). Fayl fon oqimida yuklab olinadi va
 * media_dec bilan ochiladi; ijro etilayotgan barcha elementlar 48 kHz ga qayta namunalanib
 * ilovaning yagona ovoz halqasiga aralashtiriladi (baud_fill — app_t.audio). Hamma funksiyalar
 * asosiy oqimdan chaqiriladi; yuklash oqimlari faqat ichki qulf ostida natija qo'yadi.
 */
#ifndef NUR_BROWSER_AUDIO_H
#define NUR_BROWSER_AUDIO_H

#include <stddef.h>
#include <stdint.h>

/* Manzil mazmunini qaytaradi (malloc), NULL — xato. Yuklash oqimida chaqiriladi. */
typedef unsigned char *(*baud_fetch_fn)(const char *url, size_t *len, size_t max);
void baud_init(baud_fetch_fn fetch);

/* Holat bitlari */
enum { BA_PAUSED = 1, BA_ENDED = 2, BA_LOADING = 4, BA_READY = 8, BA_ERROR = 16, BA_LOOP = 32, BA_MUTED = 64 };
/* Hodisalar (baud_take_events) */
enum {
    BE_LOADSTART = 1, BE_META = 2, BE_CANPLAY = 4, BE_PLAY = 8, BE_PLAYING = 16, BE_PAUSE = 32,
    BE_ENDED = 64, BE_TIME = 128, BE_SEEKED = 256, BE_ERROR = 512, BE_VOLUME = 1024, BE_EMPTIED = 2048,
};
#define BE_COUNT 12
extern const char *const baud_event_names[BE_COUNT];

int    baud_new(const void *owner);                  /* 0 — joy yo'q */
void   baud_src(int id, const char *url);           /* bo'sh/NULL — manbani olib tashlash */
const char *baud_url(int id);
void   baud_play(int id);
void   baud_pause(int id);
void   baud_seek(int id, double sec);
double baud_time(int id);                           /* eshitilgan joy (soniya) */
double baud_duration(int id);                       /* NAN — hali noma'lum */
void   baud_set_volume(int id, double v);           /* 0..1 */
double baud_volume(int id);
void   baud_set_flag(int id, int flag, int on);     /* BA_LOOP, BA_MUTED */
int    baud_state(int id);
int    baud_take_events(int id);
/* Har kadrda: tugash va timeupdate hodisalarini hisoblaydi. 1 — biror element o'ynayapti. */
int    baud_poll(void);
/* Egasining (hujjat) barcha elementlarini to'xtatib o'chiradi. */
void   baud_drop_owner(const void *owner);
/* owner (NULL — hammasi) elementlari: o'ynayotgani bor bo'lsa 1. */
int    baud_playing(const void *owner);
/* Media tugmasi: o'ynayotganlarni pauza qiladi, bo'lmasa oxirgi pauza qilinganni davom ettiradi. */
void   baud_toggle(const void *owner);
/* Oxirgi o'ynagan element (media kartochka uchun), 0 — yo'q. */
int    baud_last(const void *owner);
/* <audio> elementining yozuvi: kerak bo'lsa yaratadi, src/loop/muted ni sinxronlaydi (avtomatik ijro ham). */
int    baud_for(const void *owner, void *himg);
/* app_t.audio: 48 kHz stereo */
int    baud_fill(int16_t *lr, int frames);
/* Web Audio: createMediaElementSource — element endi to'g'ridan-to'g'ri aralashtirilmaydi,
 * uni graf tuguni tortadi (baud_pull_locked faqat ovoz to'ldirish ichida, qulf ushlangan holda). */
int    baud_capture(int id);
int    baud_pull_locked(int id, int32_t *acc, int frames);

#endif
