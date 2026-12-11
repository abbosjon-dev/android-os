/* Nur OS — ekran chiqishi: DRM/KMS yoki (zaxira) Linux framebuffer. */
#ifndef NUR_DISPLAY_H
#define NUR_DISPLAY_H

#include "gfx.h"

typedef struct display display_t;

/* Ekranni ochadi: avval DRM (/dev/dri/card0), bo'lmasa /dev/fb0.
 * NUR_FBDEV muhit o'zgaruvchisi bo'lsa — faqat fbdev. Muvaffaqiyatsiz bo'lsa NULL. */
display_t *display_open(void);
const char *display_backend(const display_t *d);
int display_width(const display_t *d);
int display_height(const display_t *d);
/* Tayyor kadrni ekranga chiqaradi. */
void display_present(display_t *d, const surface_t *frame);
void display_close(display_t *d);

/* Kadrni PPM faylga yozadi (test va skrinshotlar uchun). */
int surface_write_ppm(const surface_t *s, const char *path);

#endif
