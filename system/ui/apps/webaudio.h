/* Nur OS — brauzer: Web Audio API (AudioContext grafi).
 *
 * Graf C'da turadi: tugunlar (oscillator, gain, buffer manbasi, filtr, kechikish, panorama,
 * analizator, kompressor, waveshaper), AudioParam avtomatsiyasi va AudioBuffer ma'lumotlari.
 * JavaScript sinflari (webaudio.js) D.wa(op, …) orqali shu grafni boshqaradi. Render 128 kadrlik
 * bloklarda, manzil tugunidan tortib (pull) olinadi va brauzer ovoz halqasiga aralashtiriladi.
 * Hamma funksiyalar asosiy oqimdan chaqiriladi (ovoz to'ldirish ham asosiy oqimda).
 */
#ifndef NUR_WEBAUDIO_H
#define NUR_WEBAUDIO_H

#include <stdint.h>

#include "quickjs.h"

/* D obyektiga "wa" funksiyasini qo'shadi. */
void wa_js_register(JSContext *ctx, JSValue dom_obj);
/* Hujjat (JS muhiti) yopilganda: barcha kontekst, tugun va buferlarni o'chiradi. */
void wa_drop_owner(const void *owner);
/* JS'ga yetkaziladigan hodisalar bormi (manba tugadi). */
int  wa_pending(const void *owner);

/* --- ovoz oqimi (browser_audio.c) --- */
int  wa_active(void);
int  wa_nodes(const void *owner);   /* sahifaning tirik tugunlari (GC kerakmi) */                         /* render kerakmi (ijro etilayotgan manba yoki "dum") */
void wa_render(int32_t *acc, int frames);     /* 48 kHz stereo, acc ga qo'shadi */
void wa_rewind(int frames);                   /* halqadan shuncha eshitilmagan kadr tashlandi */
void wa_poll(int queued);                     /* har kadrda: tugash hodisalari, bo'sh vaqtda soat */
/* Graf o'zgarishi o'tib ketgan (render qilingan) vaqtga tegdi — halqani qayta to'ldirish kerak. */
extern int wa_need_resync;

#endif
