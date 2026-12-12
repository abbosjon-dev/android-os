/* Nur OS — HTTP cookie ombori (brauzer uchun, RFC 6265 ning asosiy qismi).
 *
 * Domain/Path/Secure/HttpOnly/Expires/Max-Age. Muddatli cookie'lar faylga yoziladi,
 * sessiya cookie'lari faqat xotirada. Bir nechta oqimdan chaqirish xavfsiz.
 */
#ifndef NUR_COOKIES_H
#define NUR_COOKIES_H

#include <time.h>

#define COOKIE_MAX       400   /* jami */
#define COOKIE_PER_HOST  60
#define COOKIE_MAX_LEN   4096  /* nom + qiymat */

/* Doimiy fayl (NULL — faqat xotira). Mavjud faylni o'qiydi. */
void cookie_init(const char *path);
/* Set-Cookie sarlavhasi (yoki document.cookie = ...). from_js: HttpOnly yaratib/almashtirib bo'lmaydi. */
void cookie_set(const char *url, const char *header, int from_js);
/* "a=1; b=2" — so'rov uchun (for_js: HttpOnly'siz). Uzunlik qaytariladi. */
int cookie_get(const char *url, char *out, int n, int for_js);
int cookie_count(void);
void cookie_clear(void);
/* Test uchun: hozirgi vaqtni almashtirish (0 — time()). */
extern time_t (*cookie_now)(void);

#endif
