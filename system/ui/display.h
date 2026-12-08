/* Nur OS — ekran chiqishi (Linux framebuffer /dev/fb0). */
#ifndef NUR_DISPLAY_H
#define NUR_DISPLAY_H

#include "gfx.h"

typedef struct display display_t;

/* /dev/fb0 ni ochadi. Muvaffaqiyatsiz bo'lsa NULL. */
display_t *display_open(const char *dev);
int display_width(const display_t *d);
int display_height(const display_t *d);
/* Tayyor kadrni ekranga chiqaradi. */
void display_present(display_t *d, const surface_t *frame);
void display_close(display_t *d);

/* Kadrni PPM faylga yozadi (test va skrinshotlar uchun). */
int surface_write_ppm(const surface_t *s, const char *path);

#endif
