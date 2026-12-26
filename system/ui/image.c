/* Nur OS — rasm dekoderi (stb_image asosida). */
#include "image.h"
#include "svg.h"

#include <stdlib.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS 8192
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#include "stb_image.h"
#pragma GCC diagnostic pop

uint32_t *image_scale(const uint32_t *src, int sw, int sh, int dw, int dh) {
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return NULL;
    uint32_t *out = malloc((size_t)dw * dh * 4);
    if (!out) return NULL;
    /* kichraytirishda — o'rtacha (box), kattalashtirishda — bilinear */
    for (int y = 0; y < dh; y++) {
        float fy0 = (float)y * sh / dh, fy1 = (float)(y + 1) * sh / dh;
        for (int x = 0; x < dw; x++) {
            float fx0 = (float)x * sw / dw, fx1 = (float)(x + 1) * sw / dw;
            uint32_t acc[4] = { 0 }, n = 0;
            if (fx1 - fx0 > 1.0f || fy1 - fy0 > 1.0f) {
                int x0 = (int)fx0, x1 = (int)fx1, y0 = (int)fy0, y1 = (int)fy1;
                if (x1 <= x0) x1 = x0 + 1;
                if (y1 <= y0) y1 = y0 + 1;
                if (x1 > sw) x1 = sw;
                if (y1 > sh) y1 = sh;
                for (int yy = y0; yy < y1; yy++)
                    for (int xx = x0; xx < x1; xx++) {
                        uint32_t c = src[(size_t)yy * sw + xx];
                        acc[0] += c >> 24; acc[1] += (c >> 16) & 255; acc[2] += (c >> 8) & 255; acc[3] += c & 255;
                        n++;
                    }
                if (!n) n = 1;
                out[(size_t)y * dw + x] = ((acc[0] / n) << 24) | ((acc[1] / n) << 16) | ((acc[2] / n) << 8) | (acc[3] / n);
            } else {
                float sx = (x + 0.5f) * sw / dw - 0.5f, sy = (y + 0.5f) * sh / dh - 0.5f;
                if (sx < 0) sx = 0;
                if (sy < 0) sy = 0;
                int ix = (int)sx, iy = (int)sy;
                int ix1 = ix + 1 < sw ? ix + 1 : ix, iy1 = iy + 1 < sh ? iy + 1 : iy;
                float ax = sx - ix, ay = sy - iy;
                uint32_t c00 = src[(size_t)iy * sw + ix], c10 = src[(size_t)iy * sw + ix1];
                uint32_t c01 = src[(size_t)iy1 * sw + ix], c11 = src[(size_t)iy1 * sw + ix1];
                uint32_t r = 0;
                for (int sh_ = 0; sh_ < 32; sh_ += 8) {
                    float a = ((c00 >> sh_) & 255) * (1 - ax) + ((c10 >> sh_) & 255) * ax;
                    float b = ((c01 >> sh_) & 255) * (1 - ax) + ((c11 >> sh_) & 255) * ax;
                    r |= (uint32_t)(a * (1 - ay) + b * ay + 0.5f) << sh_;
                }
                out[(size_t)y * dw + x] = r;
            }
        }
    }
    return out;
}

uint32_t *image_decode(const unsigned char *data, size_t len, int max_w, int max_px, int *w, int *h, int *orig_w,
                       int *orig_h) {
    int iw, ih, comp;
    if (len > 0x7fffffff) return NULL;
    if (svg_is(data, len)) { /* vektor: tabiiy o'lchamdan 2 baravar zichroq */
        int ow = 0, oh = 0;
        uint32_t *px = svg_render((const char *)data, len, 2.0f, max_w, max_px, 0xFF000000u, w, h, &ow, &oh);
        if (px) { if (orig_w) *orig_w = ow; if (orig_h) *orig_h = oh; }
        return px;
    }
    if (!stbi_info_from_memory(data, (int)len, &iw, &ih, &comp)) return NULL;
    if ((long long)iw * ih > 40000000LL) return NULL; /* juda katta */
    unsigned char *rgba = stbi_load_from_memory(data, (int)len, &iw, &ih, &comp, 4);
    if (!rgba) return NULL;
    uint32_t *px = malloc((size_t)iw * ih * 4);
    if (!px) { stbi_image_free(rgba); return NULL; }
    for (size_t i = 0; i < (size_t)iw * ih; i++) {
        unsigned char *p = rgba + i * 4;
        px[i] = ((uint32_t)p[3] << 24) | ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
    }
    stbi_image_free(rgba);
    int nw = iw, nh = ih;
    if (max_w > 0 && nw > max_w) { nh = (int)((long long)nh * max_w / nw); nw = max_w; }
    if (max_px > 0 && (long long)nw * nh > max_px) {
        double k = __builtin_sqrt((double)max_px / ((double)nw * nh));
        nw = (int)(nw * k); nh = (int)(nh * k);
    }
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    if (nw != iw || nh != ih) {
        uint32_t *s = image_scale(px, iw, ih, nw, nh);
        free(px);
        px = s;
        if (!px) return NULL;
    }
    *w = nw;
    *h = nh;
    if (orig_w) *orig_w = iw;
    if (orig_h) *orig_h = ih;
    return px;
}

/* zlib oqimini aniq outlen baytga ochadi (WOFF jadvallari). 0 — muvaffaqiyat. */
int image_inflate(const unsigned char *src, size_t len, unsigned char *out, size_t outlen) {
    if (len > 0x7fffffff || outlen > 0x7fffffff) return -1;
    int n = stbi_zlib_decode_buffer((char *)out, (int)outlen, (const char *)src, (int)len);
    return n == (int)outlen ? 0 : -1;
}

int image_inflate_buf(const unsigned char *src, size_t len, unsigned char *out, size_t cap, int raw) {
    if (len > 0x7fffffff || cap > 0x7fffffff) return -1;
    return raw ? stbi_zlib_decode_noheader_buffer((char *)out, (int)cap, (const char *)src, (int)len)
               : stbi_zlib_decode_buffer((char *)out, (int)cap, (const char *)src, (int)len);
}
