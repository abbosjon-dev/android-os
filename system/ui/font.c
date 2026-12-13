/* Nur OS — matn chizish. */
#include "font.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

static const char *font_files[FONT_COUNT] = {
    "Inter-Light.otf", "Inter-Regular.otf", "Inter-Medium.otf", "Inter-SemiBold.otf",
};

static stbtt_fontinfo fonts[FONT_COUNT];
static int font_ok[FONT_COUNT];

typedef struct glyph {
    struct glyph *next;
    int font, size;
    uint32_t cp;
    int w, h, xoff, yoff;
    float advance;
    uint8_t *bitmap;
} glyph_t;

#define CACHE_BUCKETS 4096
static glyph_t *cache[CACHE_BUCKETS];

static unsigned char *read_file(const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) < 0) { close(fd); return NULL; }
    unsigned char *buf = malloc((size_t)st.st_size);
    size_t off = 0;
    while (buf && off < (size_t)st.st_size) {
        ssize_t n = read(fd, buf + off, (size_t)st.st_size - off);
        if (n <= 0) { free(buf); buf = NULL; break; }
        off += (size_t)n;
    }
    close(fd);
    return buf;
}

int font_init(const char *dir) {
    int any = 0;
    for (int i = 0; i < FONT_COUNT; i++) {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dir, font_files[i]);
        unsigned char *data = read_file(path);
        if (!data) { fprintf(stderr, "shell: shrift topilmadi: %s\n", path); continue; }
        if (stbtt_InitFont(&fonts[i], data, stbtt_GetFontOffsetForIndex(data, 0))) {
            font_ok[i] = 1;
            any = 1;
        }
    }
    /* Yetishmagan og'irliklarni mavjud bitta bilan almashtiramiz. */
    for (int i = 0; i < FONT_COUNT && any; i++) {
        if (font_ok[i]) continue;
        for (int j = 0; j < FONT_COUNT; j++)
            if (font_ok[j]) { fonts[i] = fonts[j]; font_ok[i] = 1; break; }
    }
    return any ? 0 : -1;
}

static uint32_t utf8_next(const char **ps) {
    const unsigned char *s = (const unsigned char *)*ps;
    uint32_t cp;
    int n;
    if (s[0] < 0x80) { cp = s[0]; n = 1; }
    else if ((s[0] & 0xE0) == 0xC0 && s[1]) { cp = ((s[0] & 0x1Fu) << 6) | (s[1] & 0x3Fu); n = 2; }
    else if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = ((s[0] & 0x0Fu) << 12) | ((s[1] & 0x3Fu) << 6) | (s[2] & 0x3Fu); n = 3;
    } else if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = ((s[0] & 0x07u) << 18) | ((s[1] & 0x3Fu) << 12) | ((s[2] & 0x3Fu) << 6) | (s[3] & 0x3Fu); n = 4;
    } else { cp = 0xFFFD; n = 1; }
    *ps += n;
    return cp;
}

static float font_scale(int f, int size) { return stbtt_ScaleForPixelHeight(&fonts[f], (float)size); }

static glyph_t *glyph_get(int f, int size, uint32_t cp) {
    unsigned h = ((unsigned)f * 2654435761u) ^ ((unsigned)size * 40503u) ^ (cp * 2246822519u);
    h %= CACHE_BUCKETS;
    for (glyph_t *g = cache[h]; g; g = g->next)
        if (g->font == f && g->size == size && g->cp == cp) return g;

    glyph_t *g = calloc(1, sizeof(*g));
    if (!g) return NULL;
    g->font = f; g->size = size; g->cp = cp;
    float sc = font_scale(f, size);
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&fonts[f], (int)cp, &adv, &lsb);
    g->advance = adv * sc;
    int x0, y0, x1, y1;
    stbtt_GetCodepointBitmapBox(&fonts[f], (int)cp, sc, sc, &x0, &y0, &x1, &y1);
    g->w = x1 - x0; g->h = y1 - y0; g->xoff = x0; g->yoff = y0;
    if (g->w > 0 && g->h > 0) {
        g->bitmap = malloc((size_t)g->w * g->h);
        if (g->bitmap) stbtt_MakeCodepointBitmap(&fonts[f], g->bitmap, g->w, g->h, g->w, sc, sc, (int)cp);
    }
    g->next = cache[h];
    cache[h] = g;
    return g;
}

int text_width_n(font_weight_t f, int size, const char *s, int len) {
    if (!font_ok[f] || !s) return 0;
    const char *end = s + len;
    float x = 0, sc = font_scale(f, size);
    uint32_t prev = 0;
    while (s < end && *s) {
        uint32_t cp = utf8_next(&s);
        if (prev) x += stbtt_GetCodepointKernAdvance(&fonts[f], (int)prev, (int)cp) * sc;
        glyph_t *g = glyph_get(f, size, cp);
        if (g) x += g->advance;
        prev = cp;
    }
    return (int)(x + 0.5f);
}

int text_width(font_weight_t f, int size, const char *s) {
    return s ? text_width_n(f, size, s, (int)strlen(s)) : 0;
}

static void draw_n(surface_t *s, font_weight_t f, int size, int x, int y, uint32_t color, const char *str, int len) {
    if (!font_ok[f] || !str) return;
    const char *end = str + len;
    float sc = font_scale(f, size);
    int ascent, descent, gap;
    stbtt_GetFontVMetrics(&fonts[f], &ascent, &descent, &gap);
    /* Qator balandligi size*1.2; shriftning o'z balandligi markazga joylanadi. */
    float line_h = size * 1.2f, font_h = (ascent - descent) * sc;
    int baseline = y + (int)((line_h - font_h) * 0.5f + ascent * sc + 0.5f);
    float pen = (float)x;
    uint32_t prev = 0;
    while (str < end && *str) {
        uint32_t cp = utf8_next(&str);
        if (prev) pen += stbtt_GetCodepointKernAdvance(&fonts[f], (int)prev, (int)cp) * sc;
        glyph_t *g = glyph_get(f, size, cp);
        if (g && g->bitmap)
            gfx_mask(s, (int)(pen + 0.5f) + g->xoff, baseline + g->yoff, g->w, g->h, g->bitmap, g->w, color);
        if (g) pen += g->advance;
        prev = cp;
    }
}

int text_baseline(font_weight_t f, int size, int *ascent_px, int *descent_px) {
    if (!font_ok[f]) { if (ascent_px) *ascent_px = size * 4 / 5; if (descent_px) *descent_px = size / 5; return size; }
    float sc = font_scale(f, size);
    int ascent, descent, gap;
    stbtt_GetFontVMetrics(&fonts[f], &ascent, &descent, &gap);
    float line_h = size * 1.2f, font_h = (ascent - descent) * sc;
    if (ascent_px) *ascent_px = (int)(ascent * sc + 0.5f);
    if (descent_px) *descent_px = (int)(-descent * sc + 0.5f);
    return (int)((line_h - font_h) * 0.5f + ascent * sc + 0.5f);
}

void text_draw_n(surface_t *s, font_weight_t f, int size, int x, int y, uint32_t color, const char *str, int len) {
    draw_n(s, f, size, x, y, color, str, len);
}

void text_draw(surface_t *s, font_weight_t f, int size, int x, int y, uint32_t color, const char *str) {
    if (str) draw_n(s, f, size, x, y, color, str, (int)strlen(str));
}

/* UTF-8 belgining boshimi (davomi baytlari 10xxxxxx). */
static int is_cont(char c) { return ((unsigned char)c & 0xC0) == 0x80; }

int text_wrap(surface_t *s, font_weight_t f, int size, rect_t r, int line_h, uint32_t color, const char *str,
              int max_lines, int *end_x, int *end_y) {
    int y = r.y, lines = 0, last_w = 0;
    const char *p = str ? str : "";
    for (;;) {
        if (max_lines > 0 && lines >= max_lines) break;
        /* Joriy paragraf oxiri */
        const char *nl = strchr(p, '\n');
        int plen = nl ? (int)(nl - p) : (int)strlen(p);
        /* Kenglikka sig'adigan eng uzun bo'lak */
        int fit = plen;
        if (text_width_n(f, size, p, plen) > r.w) {
            int last_space = -1, i = 0, best = 0;
            while (i < plen) {
                int j = i + 1;
                while (j < plen && is_cont(p[j])) j++;
                if (text_width_n(f, size, p, j) > r.w) break;
                if (p[i] == ' ') last_space = i;
                best = j;
                i = j;
            }
            if (best == 0) { /* bitta belgi ham sig'masa — baribir bitta belgini chiqaramiz */
                best = 1;
                while (best < plen && is_cont(p[best])) best++;
            }
            fit = last_space > 0 ? last_space : best;
        }
        int draw_len = fit;
        if (s) draw_n(s, f, size, r.x, y, color, p, draw_len);
        last_w = text_width_n(f, size, p, draw_len);
        lines++;
        if (fit < plen) {
            p += fit;
            if (*p == ' ') p++;
            y += line_h;
            continue;
        }
        if (!nl) break;
        p = nl + 1;
        y += line_h;
        last_w = 0;
        if (!*p) { lines++; break; }  /* oxirida bo'sh qator */
    }
    if (end_x) *end_x = r.x + last_w;
    if (end_y) *end_y = y;
    return lines * line_h;
}

void text_draw_in(surface_t *s, font_weight_t f, int size, rect_t r, text_align_t align, uint32_t color, const char *str) {
    int w = text_width(f, size, str);
    int x = r.x;
    if (align == ALIGN_CENTER) x = r.x + (r.w - w) / 2;
    else if (align == ALIGN_RIGHT) x = r.x + r.w - w;
    int y = r.y + (r.h - (int)(size * 1.2f)) / 2;
    text_draw(s, f, size, x, y, color, str);
}
