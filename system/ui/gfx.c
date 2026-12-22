/* Nur OS — 2D grafika: anti-aliasing'li shakllar, gradientlar, alfa aralashtirish. */
#include "gfx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline float fclamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static inline uint32_t div255(uint32_t x) { return (x + 1 + (x >> 8)) >> 8; }

/* c rangini a (0..255) qoplama bilan d piksel ustiga aralashtiradi. */
static inline void blend(uint32_t *d, uint32_t c, uint32_t a) {
    if (a == 0) return;
    if (a >= 255) { *d = c | 0xFF000000u; return; }
    uint32_t dst = *d, ia = 255 - a;
    uint32_t r = div255(((c >> 16) & 0xFF) * a + ((dst >> 16) & 0xFF) * ia);
    uint32_t g = div255(((c >> 8) & 0xFF) * a + ((dst >> 8) & 0xFF) * ia);
    uint32_t b = div255((c & 0xFF) * a + (dst & 0xFF) * ia);
    *d = 0xFF000000u | (r << 16) | (g << 8) | b;
}

uint32_t color_mix(uint32_t a, uint32_t b, int t) {
    if (t <= 0) return a;
    if (t >= 255) return b;
    uint32_t it = 255 - (uint32_t)t, out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        uint32_t ca = (a >> sh) & 0xFF, cb = (b >> sh) & 0xFF;
        out |= div255(ca * it + cb * (uint32_t)t) << sh;
    }
    return out;
}

rect_t rect_inset(rect_t r, int d) {
    rect_t o = { r.x + d, r.y + d, r.w - 2 * d, r.h - 2 * d };
    if (o.w < 0) o.w = 0;
    if (o.h < 0) o.h = 0;
    return o;
}

surface_t *surface_create(int w, int h) {
    surface_t *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->w = w; s->h = h; s->stride = w;
    s->px = calloc((size_t)w * h, sizeof(uint32_t));
    if (!s->px) { free(s); return NULL; }
    gfx_reset_clip(s);
    return s;
}

void surface_free(surface_t *s) {
    if (!s) return;
    free(s->px);
    free(s);
}

void surface_copy(surface_t *dst, const surface_t *src) {
    int h = imin(dst->h, src->h), w = imin(dst->w, src->w);
    for (int y = 0; y < h; y++)
        memcpy(dst->px + (size_t)y * dst->stride, src->px + (size_t)y * src->stride, (size_t)w * 4);
}

void gfx_reset_clip(surface_t *s) { s->clip = rect_make(0, 0, s->w, s->h); }

rect_t rect_intersect(rect_t a, rect_t b) {
    int x0 = imax(a.x, b.x), y0 = imax(a.y, b.y);
    int x1 = imin(a.x + a.w, b.x + b.w), y1 = imin(a.y + a.h, b.y + b.h);
    return rect_make(x0, y0, imax(0, x1 - x0), imax(0, y1 - y0));
}

void gfx_set_clip(surface_t *s, rect_t r) {
    int x0 = imax(r.x, 0), y0 = imax(r.y, 0);
    int x1 = imin(r.x + r.w, s->w), y1 = imin(r.y + r.h, s->h);
    s->clip = rect_make(x0, y0, imax(0, x1 - x0), imax(0, y1 - y0));
}

/* r ni joriy kesish sohasi bilan kesishtiradi; bo'sh bo'lsa 0 qaytaradi. */
static int clip_rect(const surface_t *s, int *x0, int *y0, int *x1, int *y1) {
    *x0 = imax(*x0, s->clip.x);
    *y0 = imax(*y0, s->clip.y);
    *x1 = imin(*x1, s->clip.x + s->clip.w);
    *y1 = imin(*y1, s->clip.y + s->clip.h);
    return *x0 < *x1 && *y0 < *y1;
}

void gfx_clear(surface_t *s, uint32_t c) {
    gfx_fill_rect(s, rect_make(0, 0, s->w, s->h), c | 0xFF000000u);
}

static void span(surface_t *s, int y, int x0, int x1, uint32_t c, uint32_t a) {
    uint32_t *p = s->px + (size_t)y * s->stride;
    if (a >= 255) {
        uint32_t v = c | 0xFF000000u;
        for (int x = x0; x < x1; x++) p[x] = v;
    } else {
        for (int x = x0; x < x1; x++) blend(&p[x], c, a);
    }
}

void gfx_fill_rect(surface_t *s, rect_t r, uint32_t c) {
    int x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    uint32_t a = c >> 24;
    for (int y = y0; y < y1; y++) span(s, y, x0, x1, c, a);
}

/* Yumaloqlangan to'rtburchak uchun ishorali masofa (SDF). */
static inline float rrect_sdf(float px, float py, float cx, float cy, float hw, float hh, float rad) {
    float qx = fabsf(px - cx) - (hw - rad);
    float qy = fabsf(py - cy) - (hh - rad);
    float mx = qx > 0 ? qx : 0, my = qy > 0 ? qy : 0;
    float inside = qx > qy ? qx : qy;
    if (inside > 0) inside = 0;
    return sqrtf(mx * mx + my * my) + inside - rad;
}

void gfx_fill_rrect(surface_t *s, rect_t r, int radius, uint32_t c) {
    if (r.w <= 0 || r.h <= 0) return;
    radius = imin(radius, imin(r.w, r.h) / 2);
    if (radius <= 0) { gfx_fill_rect(s, r, c); return; }
    int x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    uint32_t ca = c >> 24;
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, hw = r.w * 0.5f, hh = r.h * 0.5f;
    for (int y = y0; y < y1; y++) {
        if (y >= r.y + radius && y < r.y + r.h - radius) {
            span(s, y, x0, x1, c, ca);
            continue;
        }
        uint32_t *p = s->px + (size_t)y * s->stride;
        /* Burchakdan tashqari markaziy qism — to'liq qoplangan. */
        int inner0 = imax(x0, r.x + radius), inner1 = imin(x1, r.x + r.w - radius);
        for (int x = x0; x < x1; x++) {
            if (x == inner0 && inner0 < inner1) {
                span(s, y, inner0, inner1, c, ca);
                x = inner1 - 1;
                continue;
            }
            float d = rrect_sdf(x + 0.5f, y + 0.5f, cx, cy, hw, hh, (float)radius);
            float cov = fclamp(0.5f - d, 0.f, 1.f);
            if (cov > 0) blend(&p[x], c, (uint32_t)(cov * ca + 0.5f));
        }
    }
}

void gfx_stroke_rrect(surface_t *s, rect_t r, int radius, int width, uint32_t c) {
    if (r.w <= 0 || r.h <= 0) return;
    radius = imin(radius, imin(r.w, r.h) / 2);
    int x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    uint32_t ca = c >> 24;
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, hw = r.w * 0.5f, hh = r.h * 0.5f;
    for (int y = y0; y < y1; y++) {
        uint32_t *p = s->px + (size_t)y * s->stride;
        for (int x = x0; x < x1; x++) {
            float d = rrect_sdf(x + 0.5f, y + 0.5f, cx, cy, hw, hh, (float)radius);
            /* Chiziq: -width..0 oralig'i */
            float cov = fclamp(0.5f - d, 0.f, 1.f) * fclamp(d + width + 0.5f, 0.f, 1.f);
            if (cov > 0) blend(&p[x], c, (uint32_t)(cov * ca + 0.5f));
        }
    }
}

void gfx_shadow(surface_t *s, rect_t r, int radius, int blur, uint32_t c) {
    if (blur < 1) blur = 1;
    int x0 = r.x - blur, y0 = r.y - blur, x1 = r.x + r.w + blur, y1 = r.y + r.h + blur;
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    uint32_t ca = c >> 24;
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, hw = r.w * 0.5f, hh = r.h * 0.5f;
    float rad = (float)imin(radius, imin(r.w, r.h) / 2);
    for (int y = y0; y < y1; y++) {
        uint32_t *p = s->px + (size_t)y * s->stride;
        for (int x = x0; x < x1; x++) {
            float d = rrect_sdf(x + 0.5f, y + 0.5f, cx, cy, hw, hh, rad);
            float t = fclamp((d + blur * 0.5f) / blur, 0.f, 1.f);
            float cov = 1.f - t * t * (3.f - 2.f * t);
            if (cov > 0.004f) blend(&p[x], c, (uint32_t)(cov * ca + 0.5f));
        }
    }
}

/* Gradient bilan to'ldirilgan yumaloq to'rtburchak. lut — 256 rang (oddiy alfa).
 * Chiziqli: t = ((p - a)·(b - a)) / |b - a|²; radial: t = |p - a| / bx (ay — markaz y). */
void gfx_gradient_rrect(surface_t *s, rect_t r, int radius, const uint32_t lut[256], int radial, float ax, float ay,
                        float bx, float by, float alpha) {
    int x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, hw = r.w * 0.5f, hh = r.h * 0.5f;
    float rad = (float)imin(radius, imin(r.w, r.h) / 2);
    float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
    if (!radial && !(l2 > 1e-6f)) l2 = 1e-6f;
    if (radial && !(bx > 1e-3f)) bx = 1e-3f;
    for (int y = y0; y < y1; y++) {
        uint32_t *p = s->px + (size_t)y * s->stride;
        float py = y + 0.5f;
        int in_band = rad > 0 && (py < r.y + rad || py > r.y + r.h - rad);
        for (int x = x0; x < x1; x++) {
            float px = x + 0.5f, t;
            if (radial) t = sqrtf((px - ax) * (px - ax) + (py - ay) * (py - ay)) / bx;
            else t = ((px - ax) * dx + (py - ay) * dy) / l2;
            int i = (int)(t * 255 + 0.5f);
            i = i < 0 ? 0 : i > 255 ? 255 : i;
            uint32_t c = lut[i];
            float cov = alpha;
            if (in_band) cov *= fclamp(0.5f - rrect_sdf(px, py, cx, cy, hw, hh, rad), 0.f, 1.f);
            uint32_t a = (uint32_t)((c >> 24) * cov + 0.5f);
            if (a) blend(&p[x], c, a);
        }
    }
}

void gfx_fill_circle(surface_t *s, float cx, float cy, float radius, uint32_t c) {
    int x0 = (int)floorf(cx - radius - 1), y0 = (int)floorf(cy - radius - 1);
    int x1 = (int)ceilf(cx + radius + 1), y1 = (int)ceilf(cy + radius + 1);
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    uint32_t ca = c >> 24;
    for (int y = y0; y < y1; y++) {
        uint32_t *p = s->px + (size_t)y * s->stride;
        float dy = y + 0.5f - cy;
        for (int x = x0; x < x1; x++) {
            float dx = x + 0.5f - cx;
            float cov = fclamp(radius + 0.5f - sqrtf(dx * dx + dy * dy), 0.f, 1.f);
            if (cov > 0) blend(&p[x], c, (uint32_t)(cov * ca + 0.5f));
        }
    }
}

void gfx_line(surface_t *s, float ax, float ay, float bx, float by, float width, uint32_t c) {
    float hw = width * 0.5f;
    int x0 = (int)floorf(fminf(ax, bx) - hw - 1), y0 = (int)floorf(fminf(ay, by) - hw - 1);
    int x1 = (int)ceilf(fmaxf(ax, bx) + hw + 1), y1 = (int)ceilf(fmaxf(ay, by) + hw + 1);
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    uint32_t ca = c >> 24;
    float vx = bx - ax, vy = by - ay, len2 = vx * vx + vy * vy;
    for (int y = y0; y < y1; y++) {
        uint32_t *p = s->px + (size_t)y * s->stride;
        for (int x = x0; x < x1; x++) {
            float px = x + 0.5f - ax, py = y + 0.5f - ay;
            float t = len2 > 0 ? fclamp((px * vx + py * vy) / len2, 0.f, 1.f) : 0.f;
            float dx = px - vx * t, dy = py - vy * t;
            float cov = fclamp(hw + 0.5f - sqrtf(dx * dx + dy * dy), 0.f, 1.f);
            if (cov > 0) blend(&p[x], c, (uint32_t)(cov * ca + 0.5f));
        }
    }
}

void gfx_vgradient(surface_t *s, rect_t r, uint32_t top, uint32_t bottom) {
    int x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    for (int y = y0; y < y1; y++) {
        int t = r.h > 1 ? (y - r.y) * 255 / (r.h - 1) : 0;
        uint32_t c = color_mix(top, bottom, t);
        span(s, y, x0, x1, c, c >> 24);
    }
}

void gfx_rrect_vgradient(surface_t *s, rect_t r, int radius, uint32_t top, uint32_t bottom) {
    radius = imin(radius, imin(r.w, r.h) / 2);
    int x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, hw = r.w * 0.5f, hh = r.h * 0.5f;
    for (int y = y0; y < y1; y++) {
        int t = r.h > 1 ? (y - r.y) * 255 / (r.h - 1) : 0;
        uint32_t c = color_mix(top, bottom, t), ca = c >> 24;
        uint32_t *p = s->px + (size_t)y * s->stride;
        int straight = y >= r.y + radius && y < r.y + r.h - radius;
        for (int x = x0; x < x1; x++) {
            if (straight || (x >= r.x + radius && x < r.x + r.w - radius)) {
                blend(&p[x], c, ca);
                continue;
            }
            float d = rrect_sdf(x + 0.5f, y + 0.5f, cx, cy, hw, hh, (float)radius);
            float cov = fclamp(0.5f - d, 0.f, 1.f);
            if (cov > 0) blend(&p[x], c, (uint32_t)(cov * ca + 0.5f));
        }
    }
}

void gfx_mask(surface_t *s, int x, int y, int w, int h, const uint8_t *mask, int mstride, uint32_t c) {
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    uint32_t ca = c >> 24;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *p = s->px + (size_t)yy * s->stride;
        const uint8_t *m = mask + (size_t)(yy - y) * mstride - x;
        for (int xx = x0; xx < x1; xx++) {
            uint32_t a = m[xx];
            if (a) blend(&p[xx], c, ca == 255 ? a : div255(a * ca));
        }
    }
}

void gfx_blit_alpha(surface_t *s, int x, int y, int w, int h, const uint32_t *src, int stride, int alpha) {
    if (alpha >= 255) { gfx_blit(s, x, y, w, h, src, stride); return; }
    if (alpha <= 0) return;
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *p = s->px + (size_t)yy * s->stride;
        const uint32_t *q = src + (size_t)(yy - y) * stride - x;
        for (int xx = x0; xx < x1; xx++) {
            uint32_t c = q[xx], a = div255((c >> 24) * (uint32_t)alpha);
            if (a) blend(&p[xx], c, a);
        }
    }
}

void gfx_blit(surface_t *s, int x, int y, int w, int h, const uint32_t *src, int stride) {
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (!clip_rect(s, &x0, &y0, &x1, &y1)) return;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *p = s->px + (size_t)yy * s->stride;
        const uint32_t *q = src + (size_t)(yy - y) * stride - x;
        for (int xx = x0; xx < x1; xx++) {
            uint32_t c = q[xx], a = c >> 24;
            if (a == 255) p[xx] = c;
            else if (a) blend(&p[xx], c, a);
        }
    }
}
