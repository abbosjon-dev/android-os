/* Nur OS — rasmlarni dekodlash (PNG, JPEG, GIF, BMP) va o'lchamini o'zgartirish. */
#ifndef NUR_IMAGE_H
#define NUR_IMAGE_H

#include <stddef.h>
#include <stdint.h>

/* Xotiradagi faylni 0xAARRGGBB piksellarga aylantiradi (malloc). Kengligi max_w dan
 * katta bo'lsa kichraytiriladi. Xato bo'lsa NULL. */
uint32_t *image_decode(const unsigned char *data, size_t len, int max_w, int max_px, int *w, int *h, int *orig_w,
                       int *orig_h);
/* zlib oqimini aniq outlen baytga ochish (WOFF). 0 — muvaffaqiyat. */
int image_inflate(const unsigned char *src, size_t len, unsigned char *out, size_t outlen);
/* zlib (raw=0) yoki xom deflate (raw=1) oqimini cap baytli buferga ochadi: natija hajmi yoki -1. */
int image_inflate_buf(const unsigned char *src, size_t len, unsigned char *out, size_t cap, int raw);
/* Bilinear masshtablash (malloc). */
uint32_t *image_scale(const uint32_t *src, int sw, int sh, int dw, int dh);

#endif
