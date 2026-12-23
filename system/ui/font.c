/* Nur OS — matn chizish. */
#include "font.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* stb_truetype ichidagi tekshiruvlar buzuq (veb) shriftda jarayonni to'xtatmasin: belgi qo'yiladi,
 * keyin shu shrift o'chiriladi (Inter bilan chiziladi). Yozuvlar oldidan stb o'zi chegarani tekshiradi. */
static __thread int stb_bad;
#define STBTT_assert(x) ((x) ? (void)0 : (void)(stb_bad = 1))
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

static const char *font_files[FONT_COUNT] = {
    "Inter-Light.otf", "Inter-Regular.otf", "Inter-Medium.otf", "Inter-SemiBold.otf",
};

static stbtt_fontinfo fonts[FONT_MAX];
static int font_ok[FONT_MAX];
/* Dinamik shriftlar (FONT_COUNT..FONT_MAX-1): veb-shriftlar. */
static unsigned char *dyn_data[FONT_MAX];
static uint32_t dyn_key[FONT_MAX];
static unsigned dyn_use[FONT_MAX], dyn_clock;
/* Glif keshi va dinamik jadval umumiy: matn turli oqimlardan (SVG rasm oqimi) ham chiziladi. */
static pthread_mutex_t fmu = PTHREAD_MUTEX_INITIALIZER;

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

/* Yaroqsiz (o'chirilgan) dinamik shrift — oddiy Inter bilan almashtiriladi. */
static int fix_font(int f) {
    if (f < 0 || f >= FONT_MAX || !font_ok[f]) return FONT_REGULAR;
    return f;
}

/* ---------- veb-shriftlarni tekshirish ----------
 * stb_truetype ma'lumot chegaralarini tekshirmaydi, shuning uchun ishonchsiz faylni oldindan
 * tekshiramiz: jadvallar fayl ichida, loca/glyf mos, cmap qism-jadvallari chegarada, murakkab
 * gliflar halqasiz va chuqurligi cheklangan. Glif ichidagi nuqtalar uchun bufer oxiriga nol
 * to'ldirma qo'shiladi (ortiqcha o'qish ajratilgan xotiradan chiqmaydi). */
#define FONT_PAD (512u << 10)
static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static unsigned be16(const unsigned char *p) { return (unsigned)p[0] << 8 | p[1]; }

static int find_tab(const unsigned char *d, size_t len, const char *tag, uint32_t *off, uint32_t *tl) {
    unsigned n = be16(d + 4);
    for (unsigned i = 0; i < n; i++) {
        const unsigned char *e = d + 12 + 16 * i;
        if (!memcmp(e, tag, 4)) {
            *off = be32(e + 8);
            *tl = be32(e + 12);
            return *off <= len && *tl <= len - *off;
        }
    }
    return 0;
}

static int glyph_range(const unsigned char *d, uint32_t loca, int lfmt, uint32_t g, uint32_t *a, uint32_t *b) {
    if (lfmt == 0) { *a = be16(d + loca + 2 * g) * 2u; *b = be16(d + loca + 2 * g + 2) * 2u; }
    else { *a = be32(d + loca + 4 * g); *b = be32(d + loca + 4 * g + 4); }
    return 1;
}

/* murakkab glif chuqurligi (0 — oddiy), -1 — xato. memo: 0 — noma'lum, 255 — tekshirilmoqda */
static int comp_depth(const unsigned char *d, uint32_t glyf, uint32_t loca, int lfmt, unsigned ng, uint32_t g,
                      unsigned char *memo, int lvl) {
    if (g >= ng || lvl > 8) return -1;
    if (memo[g] == 255) return -1;
    if (memo[g]) return memo[g] - 1;
    uint32_t a, b;
    glyph_range(d, loca, lfmt, g, &a, &b);
    int depth = 0;
    if (b > a && b - a >= 10) {
        const unsigned char *p = d + glyf + a, *e = d + glyf + b;
        if ((int16_t)be16(p) < 0) {
            memo[g] = 255;
            p += 10;
            for (int k = 0; k < 64; k++) {
                if (p + 4 > e) return -1;
                unsigned fl = be16(p), gi = be16(p + 2);
                p += 4 + ((fl & 1) ? 4 : 2);
                if (fl & 8) p += 2; else if (fl & 0x40) p += 4; else if (fl & 0x80) p += 8;
                if (p > e) return -1;
                int dd = comp_depth(d, glyf, loca, lfmt, ng, gi, memo, lvl + 1);
                if (dd < 0) return -1;
                if (dd + 1 > depth) depth = dd + 1;
                if (!(fl & 0x20)) break;
                if (k == 63) return -1;
            }
        }
    }
    memo[g] = (unsigned char)(depth + 1);
    return depth;
}

/* Oddiy glif: konturlar oxirlari o'suvchi, bayroqlar va koordinatalar glif chegarasida */
static int simple_glyph_ok(const unsigned char *p, uint32_t gl) {
    int nc = (int16_t)be16(p);
    if (nc <= 0) return 1;
    uint64_t pos = 10 + 2ull * nc;
    if (pos + 2 > gl) return 0;
    int prev = -1;
    for (int i = 0; i < nc; i++) {
        int e = (int)be16(p + 10 + 2 * i);
        if (e <= prev) return 0;
        prev = e;
    }
    unsigned npts = (unsigned)prev + 1, il = be16(p + pos);
    pos += 2 + il;
    uint64_t xb = 0, yb = 0;
    for (unsigned i = 0; i < npts;) {
        if (pos >= gl) return 0;
        unsigned fl = p[pos++], rep = 1;
        if (fl & 8) {
            if (pos >= gl) return 0;
            rep += p[pos++];
        }
        if (i + rep > npts) rep = npts - i;
        xb += (uint64_t)rep * ((fl & 2) ? 1 : (fl & 16) ? 0 : 2);
        yb += (uint64_t)rep * ((fl & 4) ? 1 : (fl & 32) ? 0 : 2);
        i += rep;
    }
    return pos + xb + yb <= gl;
}

static int font_validate(const unsigned char *d, size_t len) {
    if (len < 12 || len > (32u << 20)) return 0;
    uint32_t ver = be32(d);
    if (ver != 0x00010000u && ver != 0x4F54544Fu /* OTTO */ && ver != 0x74727565u /* true */) return 0;
    unsigned nt = be16(d + 4);
    if (!nt || 12 + 16ull * nt > len) return 0;
    for (unsigned i = 0; i < nt; i++) {
        const unsigned char *e = d + 12 + 16 * i;
        uint32_t o = be32(e + 8), l = be32(e + 12);
        if (o > len || l > len - o) return 0;
    }
    uint32_t o, l, head, hl, maxp, ml, hhea, hhl, hmtx, hml, cmap, cml;
    if (!find_tab(d, len, "head", &head, &hl) || hl < 54) return 0;
    if (!find_tab(d, len, "maxp", &maxp, &ml) || ml < 6) return 0;
    if (!find_tab(d, len, "hhea", &hhea, &hhl) || hhl < 36) return 0;
    if (!find_tab(d, len, "hmtx", &hmtx, &hml)) return 0;
    if (!find_tab(d, len, "cmap", &cmap, &cml) || cml < 4) return 0;
    unsigned upem = be16(d + head + 18);
    int asc = (int16_t)be16(d + hhea + 4), desc = (int16_t)be16(d + hhea + 6);
    if (upem < 16 || upem > 16384 || asc - desc < 16 || asc - desc > 8 * (int)upem) return 0; /* masshtab cheksiz bo'lmasin */
    unsigned ng = be16(d + maxp + 4), nhm = be16(d + hhea + 34);
    if (!ng || !nhm || nhm > ng || 4ull * nhm + 2ull * (ng - nhm) > hml) return 0;
    /* cmap: stb faqat bitta qism-jadvalni (3/1, 3/10, 0/x) ishlatadi — hammasi chegarada bo'lsin */
    unsigned ns = be16(d + cmap + 2);
    if (4ull + 8ull * ns > cml) return 0;
    for (unsigned i = 0; i < ns; i++) {
        uint32_t so = be32(d + cmap + 8 + 8 * i); /* platformID, encodingID, ofset */
        if (so > cml - 4) return 0;
        const unsigned char *st = d + cmap + so;
        unsigned fmt = be16(st);
        uint32_t sl;
        if (fmt == 14) sl = cml - so >= 6 ? be32(st + 2) : 0xFFFFFFFFu;
        else if (fmt >= 8) sl = cml - so >= 8 ? be32(st + 4) : 0xFFFFFFFFu;
        else sl = be16(st + 2);
        if (fmt == 0 && cml - so < 262) return 0;
        if (fmt == 4 && sl > cml - so) sl = cml - so; /* ba'zi shriftlarda uzunlik noto'g'ri — chegaraga qisqartiramiz */
        if (sl > cml - so) return 0;
        if (fmt == 4) {
            if (sl < 14) return 0;
            unsigned segx2 = be16(st + 6);
            if (16ull + 4ull * segx2 > sl) return 0;
            /* idRangeOffset ko'rsatgichlari: glyphIdArray qism-jadval ichida */
            const unsigned char *ro = st + 16 + 3 * segx2;
            for (unsigned k = 0; k < segx2 / 2; k++) {
                unsigned r = be16(ro + 2 * k);
                if (!r) continue;
                unsigned endc = be16(st + 14 + 2 * k), startc = be16(st + 16 + segx2 + 2 * k);
                if (endc < startc) continue;
                uint64_t far = (uint64_t)(ro + 2 * k - st) + r + 2ull * (endc - startc) + 2;
                if (far > sl) return 0;
            }
        } else if (fmt == 6) {
            if (sl < 10 || 10ull + 2ull * be16(st + 8) > sl) return 0;
        } else if (fmt == 12 || fmt == 13) {
            if (sl < 16 || 16ull + 12ull * be32(st + 12) > sl) return 0;
        }
    }
    if (find_tab(d, len, "glyf", &o, &l)) {
        uint32_t loca, ll;
        int lfmt = (int16_t)be16(d + head + 50);
        if (lfmt != 0 && lfmt != 1) return 0;
        if (!find_tab(d, len, "loca", &loca, &ll) || (uint64_t)(ng + 1) * (lfmt ? 4 : 2) > ll) return 0;
        for (unsigned g = 0; g < ng; g++) {
            uint32_t a, b;
            glyph_range(d, loca, lfmt, g, &a, &b);
            if (a > b || b > l) return 0;
            if (b > a && b - a < 10) return 0;
            if (b > a && !simple_glyph_ok(d + o + a, b - a)) return 0;
        }
        unsigned char *memo = calloc(ng, 1);
        if (!memo) return 0;
        int ok = 1;
        for (unsigned g = 0; g < ng && ok; g++)
            if (comp_depth(d, o, loca, lfmt, ng, g, memo, 0) < 0) ok = 0;
        free(memo);
        if (!ok) return 0;
    } else if (!find_tab(d, len, "CFF ", &o, &l)) return 0;
    uint32_t kern, kl;
    if (find_tab(d, len, "kern", &kern, &kl)) {
        if (kl < 18 || 18ull + 6ull * be16(d + kern + 10) > kl) return 0;
    }
    return 1;
}

int font_find(uint32_t key) {
    pthread_mutex_lock(&fmu);
    int id = -1;
    for (int i = FONT_COUNT; i < FONT_MAX; i++)
        if (font_ok[i] && dyn_key[i] == key) { id = i; dyn_use[i] = ++dyn_clock; break; }
    pthread_mutex_unlock(&fmu);
    return id;
}

static void purge_font(int f) {
    for (int h = 0; h < CACHE_BUCKETS; h++) {
        glyph_t **pp = &cache[h];
        while (*pp) {
            glyph_t *g = *pp;
            if (g->font == f) { *pp = g->next; free(g->bitmap); free(g); }
            else pp = &g->next;
        }
    }
}

int font_add(const unsigned char *data, size_t len, uint32_t key) {
    if (!data || !font_validate(data, len)) return -1;
    int id = font_find(key);
    if (id >= 0) return id;
    unsigned char *copy = calloc(1, len + FONT_PAD);
    if (!copy) return -1;
    memcpy(copy, data, len);
    pthread_mutex_lock(&fmu);
    int slot = -1;
    for (int i = FONT_COUNT; i < FONT_MAX; i++)
        if (!font_ok[i]) { slot = i; break; }
    if (slot < 0) { /* eng uzoq ishlatilmaganini chiqaramiz */
        slot = FONT_COUNT;
        for (int i = FONT_COUNT; i < FONT_MAX; i++)
            if (dyn_use[i] < dyn_use[slot]) slot = i;
        font_ok[slot] = 0;
        purge_font(slot);
        free(dyn_data[slot]);
        dyn_data[slot] = NULL;
    }
    int off = stbtt_GetFontOffsetForIndex(copy, 0);
    stb_bad = 0;
    if (off < 0 || !stbtt_InitFont(&fonts[slot], copy, off) || !fonts[slot].numGlyphs || stb_bad) {
        stb_bad = 0;
        pthread_mutex_unlock(&fmu);
        free(copy);
        return -1;
    }
    dyn_data[slot] = copy;
    dyn_key[slot] = key;
    dyn_use[slot] = ++dyn_clock;
    font_ok[slot] = 1;
    pthread_mutex_unlock(&fmu);
    return slot;
}

static int width_locked(int f, int size, const char *s, int len);
static int baseline_locked(int f, int size, int *ascent_px, int *descent_px);
static glyph_t *glyph_get(int f, int size, uint32_t cp) {
    unsigned h = ((unsigned)f * 2654435761u) ^ ((unsigned)size * 40503u) ^ (cp * 2246822519u);
    h %= CACHE_BUCKETS;
    for (glyph_t *g = cache[h]; g; g = g->next)
        if (g->font == f && g->size == size && g->cp == cp) return g;

    glyph_t *g = calloc(1, sizeof(*g));
    if (!g) return NULL;
    g->font = f; g->size = size; g->cp = cp;
    /* veb-shriftda belgi bo'lmasa — Inter'dan (kirill, o'zbek belgilari) */
    int src = f;
    int gi = stbtt_FindGlyphIndex(&fonts[f], (int)cp);
    if (f >= FONT_COUNT && (gi <= 0 || gi >= fonts[f].numGlyphs) && cp > 32) src = FONT_REGULAR;
    if (src != f) gi = stbtt_FindGlyphIndex(&fonts[src], (int)cp);
    if (gi < 0 || gi >= fonts[src].numGlyphs) gi = 0; /* cmap glif sonidan katta indeks berishi mumkin */
    const stbtt_fontinfo *fi = &fonts[src];
    float sc = font_scale(src, size);
    int adv, lsb;
    stbtt_GetGlyphHMetrics(fi, gi, &adv, &lsb);
    g->advance = adv * sc;
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBox(fi, gi, sc, sc, &x0, &y0, &x1, &y1);
    if (x1 - x0 > 4 * size + 64 || y1 - y0 > 4 * size + 64) x1 = x0 = y1 = y0 = 0; /* buzuq glif */
    g->w = x1 - x0; g->h = y1 - y0; g->xoff = x0; g->yoff = y0;
    if (g->w > 0 && g->h > 0) {
        g->bitmap = malloc((size_t)g->w * g->h);
        if (g->bitmap) stbtt_MakeGlyphBitmap(fi, g->bitmap, g->w, g->h, g->w, sc, sc, gi);
    }
    if (stb_bad && src >= FONT_COUNT) { /* buzuq glif: bo'sh qoldiramiz, shriftni chiqaramiz */
        free(g->bitmap);
        g->bitmap = NULL;
        g->w = g->h = 0;
        font_ok[src] = 0;
    }
    stb_bad = 0;
    g->next = cache[h];
    cache[h] = g;
    return g;
}

int text_width_n(font_weight_t f, int size, const char *s, int len) {
    if (!s) return 0;
    pthread_mutex_lock(&fmu);
    int r = width_locked(fix_font(f), size, s, len);
    pthread_mutex_unlock(&fmu);
    return r;
}

static int width_locked(int f, int size, const char *s, int len) {
    if (!font_ok[f]) return 0;
    const char *end = s + len;
    float x = 0, sc = font_scale(f, size);
    uint32_t prev = 0;
    while (s < end && *s) {
        uint32_t cp = utf8_next(&s);
        if (prev && f < FONT_COUNT) x += stbtt_GetCodepointKernAdvance(&fonts[f], (int)prev, (int)cp) * sc;
        glyph_t *g = glyph_get(f, size, cp);
        if (g) x += g->advance;
        prev = cp;
    }
    return (int)(x + 0.5f);
}

int text_width(font_weight_t f, int size, const char *s) {
    return s ? text_width_n(f, size, s, (int)strlen(s)) : 0;
}

static void draw_locked(surface_t *s, int f, int size, int x, int y, uint32_t color, const char *str, int len);
static void draw_n(surface_t *s, font_weight_t f, int size, int x, int y, uint32_t color, const char *str, int len) {
    if (!str) return;
    pthread_mutex_lock(&fmu);
    draw_locked(s, fix_font(f), size, x, y, color, str, len);
    pthread_mutex_unlock(&fmu);
}

static void draw_locked(surface_t *s, int f, int size, int x, int y, uint32_t color, const char *str, int len) {
    if (!font_ok[f]) return;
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
        if (prev && f < FONT_COUNT) pen += stbtt_GetCodepointKernAdvance(&fonts[f], (int)prev, (int)cp) * sc;
        glyph_t *g = glyph_get(f, size, cp);
        if (g && g->bitmap)
            gfx_mask(s, (int)(pen + 0.5f) + g->xoff, baseline + g->yoff, g->w, g->h, g->bitmap, g->w, color);
        if (g) pen += g->advance;
        prev = cp;
    }
}

int text_baseline(font_weight_t f0, int size, int *ascent_px, int *descent_px) {
    pthread_mutex_lock(&fmu);
    int r = baseline_locked(fix_font(f0), size, ascent_px, descent_px);
    pthread_mutex_unlock(&fmu);
    return r;
}

static int baseline_locked(int f, int size, int *ascent_px, int *descent_px) {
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
