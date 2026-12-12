/* Nur OS — brauzer uchun Web Storage (localStorage / sessionStorage).
 *
 * Har bir manba (origin, masalan "https://misol.uz") o'z ombori. localStorage (sid = 0)
 * diskda saqlanadi: har manba uchun alohida fayl, yozuv atomar (vaqtinchalik fayl + rename).
 * sessionStorage (sid > 0) faqat xotirada, varaq (sid) yopilganda o'chadi.
 * Chegara: manba uchun WS_QUOTA bayt (kalit + qiymat), jami WS_MAX_STORES ombor.
 * "null" manba (about:, file:) hech qachon diskka yozilmaydi.
 */
#ifndef NUR_WEBSTORE_H
#define NUR_WEBSTORE_H

#include <stddef.h>

#define WS_QUOTA      (1024 * 1024)
#define WS_MAX_STORES 256

/* dir — localStorage fayllari papkasi (yo'q bo'lsa yaratiladi). NULL — faqat xotirada. */
void ws_init(const char *dir);

int ws_length(const char *origin, int sid);
/* i-kalit (NULL — yo'q). Ko'rsatkich keyingi o'zgarishgacha amal qiladi. */
const char *ws_key(const char *origin, int sid, int i, size_t *klen);
/* Qiymat (NULL — yo'q). vlen — uzunligi (qiymatda 0 bayt bo'lishi mumkin). */
const char *ws_get(const char *origin, int sid, const char *key, size_t klen, size_t *vlen);
/* 0 — saqlandi, -1 — sig'im tugadi yoki xato. */
int ws_set(const char *origin, int sid, const char *key, size_t klen, const char *val, size_t vlen);
void ws_remove(const char *origin, int sid, const char *key, size_t klen);
void ws_clear(const char *origin, int sid);

/* Varaq yopildi — uning sessionStorage omborlari o'chiriladi. */
void ws_drop_session(int sid);
/* Diskdagi localStorage manbalari soni va hammasini o'chirish. */
int ws_count_origins(void);
void ws_clear_all(void);

#endif
