/* Nur OS — ovoz.
 *
 * Qurilmani faqat shell ochadi (/dev/snd/pcmC0D0p, ALSA ioctl'lari, libasound'siz) va
 * barcha oqimlarni bitta mikserda aralashtiradi. Har bir ilovaga shell umumiy xotirada
 * halqa bufer beradi (fd 5): ilova unga PCM yozadi, mikser o'qiydi. Qulf ham, tizim
 * chaqiruvi ham yo'q — faqat ikki atomik hisoblagich (wpos/rpos).
 *
 * Ilova tomonida buni runtime.c o'zi boshqaradi: app_t.audio() chaqiriladi va natija
 * buferga yoziladi. Ilova faqat namunalarni beradi (stereo, int16, audio_set_rate() chastotasida).
 */
#ifndef NUR_AUDIO_H
#define NUR_AUDIO_H

#include <stdint.h>

#define IPC_AUDIO_FD 5

#define AUDIO_RATE      48000          /* mikser chastotasi */
#define AUDIO_RING_FRAMES (1 << 16)    /* ~1.4 s @ 48 kHz (2 ning darajasi bo'lishi shart) */

typedef struct {
    volatile uint32_t wpos, rpos;   /* kadrlarda (o'sib boradi, halqa indeksi = pos & (N-1)) */
    volatile uint32_t rate;         /* ilova namunalarining chastotasi (8000..192000) */
    volatile uint32_t volume;       /* oqim balandligi 0..1000 */
    volatile uint32_t played;       /* mikser chiqargan kadrlar (ilova vaqtni bilishi uchun) */
    uint32_t pad[11];
    int16_t data[AUDIO_RING_FRAMES * 2];
} audio_ring_t;

#define AUDIO_RING_SIZE sizeof(audio_ring_t)

/* ---- Ilova tomoni ---- */
void audio_attach(audio_ring_t *r);  /* runtime yoki shell (ichki rejim) chaqiradi */
void audio_set_rate(int rate);
void audio_set_volume(int v);        /* 0..1000 */
int  audio_space(void);              /* yozish mumkin bo'lgan kadrlar */
int  audio_queued(void);             /* buferda kutayotgan kadrlar */
int  audio_write(const int16_t *lr, int frames);
void audio_flush(void);              /* buferdagini tashlab yuborish (pauza, o'tkazish) */
int  audio_available(void);

/* ---- Shell tomoni (mikser) ---- */
int  mixer_start(void);                       /* qurilmani ochadi va oqimni ishga tushiradi */
void mixer_add(audio_ring_t *r);
void mixer_remove(audio_ring_t *r);
void mixer_set_master(int percent);           /* 0..100 */
int  mixer_active(void);                      /* hozir biror oqim ovoz chiqaryaptimi */
void mixer_chime(int kind);                   /* tizim ovozi: 0 — bildirishnoma, 1 — bosish */
const char *mixer_device(void);               /* "virtio" / "wav" / "yo'q" */

#endif
