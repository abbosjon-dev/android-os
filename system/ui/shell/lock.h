/* Nur OS — qulf ekrani va PIN kod (faqat shell ichida).
 *
 * PIN hech qachon ilovalarga o'tmaydi: uni o'rnatish, o'zgartirish va o'chirish oynalarini
 * ham shell o'zi chizadi (Sozlamalar faqat MSG_LOCK bilan so'rov yuboradi).
 * /data/system/lock.conf (root, 0600): tuz + PBKDF2-HMAC-SHA256 xeshi, xato urinishlar soni
 * va bloklash muddati (qayta yuklash ham hisoblagichni nolga tushirmaydi).
 */
#ifndef NUR_LOCK_H
#define NUR_LOCK_H

#include "../gfx.h"
#include "../input.h"

enum { LOCK_OP_SET = 1, LOCK_OP_REMOVE = 2 };

#define LOCK_PIN_MIN 4
#define LOCK_PIN_MAX 8

void lock_init(int screen_w, int screen_h);
int lock_has_pin(void);
/* Qurilmani qulflaydi (PIN bo'lmasa — faqat "yuqoriga suring" ekrani). */
void lock_engage(void);
/* Qulf yoki PIN sozlash oynasi ekranda. */
int lock_active(void);
/* PIN o'rnatish/o'zgartirish (LOCK_OP_SET) yoki o'chirish (LOCK_OP_REMOVE) oynasini ochadi. */
void lock_setup(int op);
/* Ekranni chizadi (lock_active() bo'lsa). 1 — animatsiya davom etmoqda. */
int lock_draw(surface_t *s, const surface_t *wallpaper, int status_h);
/* 1 — hodisa qulf ekraniga tegishli (ilovalarga yetkazilmaydi). */
int lock_handle(const event_t *ev);
/* PIN'ni to'g'ridan-to'g'ri o'rnatadi (test rejimi). 0 — muvaffaqiyat. */
int lock_set_pin(const char *pin);
/* "Hozir yangramoqda" kartochkasi (shell to'ldiradi; PIN so'ralmasdan boshqarish mumkin). */
typedef struct { int active, playing, permille; char title[64], artist[96]; } lock_media_t;
extern lock_media_t lock_media;
extern void (*lock_media_cmd)(int cmd);
/* PIN o'rnatildi yoki o'chirildi: msg — foydalanuvchiga xabar. */
extern void (*lock_changed_hook)(const char *msg);

#endif
