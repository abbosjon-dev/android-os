/* Nur OS — siqilgan ma'lumotni ochish: gzip, zlib/deflate (stb) va Brotli (Google dekoderi).
 * HTTP "Content-Encoding" va WOFF/WOFF2 shriftlari uchun. Hamma funksiyalar natija hajmini
 * max_out bilan cheklaydi ("zip bomba" xotirani to'ldira olmaydi). */
#ifndef NUR_COMPRESS_H
#define NUR_COMPRESS_H

#include <stddef.h>

/* Natija: malloc'langan bufer (oxirida qo'shimcha 0 bayt), *out_len — hajmi; xato bo'lsa NULL. */
unsigned char *z_gunzip(const unsigned char *in, size_t len, size_t max_out, size_t *out_len);
unsigned char *z_inflate(const unsigned char *in, size_t len, size_t max_out, size_t *out_len); /* zlib yoki xom */
unsigned char *z_brotli(const unsigned char *in, size_t len, size_t max_out, size_t *out_len);
/* Hajmi oldindan ma'lum (WOFF2): aynan out_len bayt chiqishi kerak. 0 — muvaffaqiyat. */
int z_brotli_exact(const unsigned char *in, size_t len, unsigned char *out, size_t out_len);

#endif
