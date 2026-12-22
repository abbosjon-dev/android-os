/* Nur OS — 2D grafika kutubxonasi (dasturiy renderer). */
#ifndef NUR_GFX_H
#define NUR_GFX_H

#include <stdint.h>

/* Rang formati: 0xAARRGGBB. Ekranga XRGB8888 ko'rinishida yoziladi. */
#define RGB(r, g, b)      (0xFF000000u | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
#define RGBA(r, g, b, a)  (((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
#define WITH_ALPHA(c, a)  (((c) & 0x00FFFFFFu) | ((uint32_t)(a) << 24))

typedef struct { int x, y, w, h; } rect_t;

typedef struct {
    int w, h, stride;      /* stride — piksellarda */
    uint32_t *px;
    rect_t clip;
} surface_t;

static inline int rect_contains(rect_t r, int x, int y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}
static inline rect_t rect_make(int x, int y, int w, int h) { rect_t r = { x, y, w, h }; return r; }
rect_t rect_inset(rect_t r, int d);
rect_t rect_intersect(rect_t a, rect_t b);

surface_t *surface_create(int w, int h);
void surface_free(surface_t *s);
void surface_copy(surface_t *dst, const surface_t *src);
void gfx_set_clip(surface_t *s, rect_t r);
void gfx_reset_clip(surface_t *s);

uint32_t color_mix(uint32_t a, uint32_t b, int t /* 0..255 */);

void gfx_clear(surface_t *s, uint32_t c);
void gfx_fill_rect(surface_t *s, rect_t r, uint32_t c);
void gfx_fill_rrect(surface_t *s, rect_t r, int radius, uint32_t c);
void gfx_stroke_rrect(surface_t *s, rect_t r, int radius, int width, uint32_t c);
void gfx_fill_circle(surface_t *s, float cx, float cy, float radius, uint32_t c);
void gfx_line(surface_t *s, float x0, float y0, float x1, float y1, float width, uint32_t c);
void gfx_vgradient(surface_t *s, rect_t r, uint32_t top, uint32_t bottom);
void gfx_rrect_vgradient(surface_t *s, rect_t r, int radius, uint32_t top, uint32_t bottom);
/* 8-bitli alfa niqob (glif) chizish. */
/* ARGB rasmni (alfa bilan) chizadi. */
void gfx_blit(surface_t *s, int x, int y, int w, int h, const uint32_t *px, int stride);
/* alpha (0..255) bilan ko'paytirilgan holda */
void gfx_blit_alpha(surface_t *s, int x, int y, int w, int h, const uint32_t *px, int stride, int alpha);
void gfx_mask(surface_t *s, int x, int y, int w, int h, const uint8_t *mask, int mstride, uint32_t c);
/* Soya: yumshoq chegarali to'rtburchak. */
void gfx_shadow(surface_t *s, rect_t r, int radius, int blur, uint32_t c);
void gfx_gradient_rrect(surface_t *s, rect_t r, int radius, const uint32_t lut[256], int radial, float ax, float ay,
                        float bx, float by, float alpha);

#endif
