/* Nur OS — Galereya: umumiy xotiradagi rasmlar.
 *
 * Barcha rasmlar (PNG/JPEG/GIF/BMP) /data/media ichidan topiladi va eng yangisi birinchi bo'lib
 * uch ustunli to'rda ko'rsatiladi. Kichik nusxalar fonda (har kadrda bittadan) tayyorlanadi va
 * faqat ko'rinadigan qismi xotirada saqlanadi. Rasm bosilsa — to'liq ekranli ko'ruvchi:
 * chapga/o'ngga surish, ikki marta teginish yoki chimdish bilan kattalashtirish, surib ko'rish,
 * ma'lumot va o'chirish. Ilova faqat umumiy xotirani ko'radi (PERM_STORAGE).
 */
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../image.h"
#include "../prefs.h"
#include "../ui.h"

#define MAX_PICS  4000
#define COLS      3
#define VIEW_MAXW 2048
#define KEEP_ROWS 12   /* ko'rinadigan qatorlardan tashqari saqlanadigan kichik nusxalar */

typedef struct {
    char *path;          /* to'liq yo'l (malloc) */
    const char *name;    /* path ichida */
    time_t mtime;
    long long size;
    uint32_t *th;        /* kichik nusxa (cell × cell), NULL — hali yo'q */
    int ts;              /* th o'lchami */
    int bad;             /* ochilmadi */
} pic_t;

typedef struct {
    int idx;             /* -1 — bo'sh */
    uint32_t *px;
    int w, h, ow, oh;
} slot_t;

static char root[512];
static pic_t *pics;
static int npics;
static scroll_t sc;
static int press_i = -1, press_x, press_y;

/* ko'ruvchi */
static int viewing = 0, cur = 0;
static slot_t slots[3];
static float zoom = 1, pan_x, pan_y;      /* kattalashtirish (1 — ekranga sig'adi) va siljish (piksel) */
static float slide, slide_v;              /* gorizontal surish (piksel), animatsiya */
static int slide_to;                      /* 0 — joyiga, -1 — keyingi, 1 — oldingi */
static int animating;
static int drag, drag_x0, drag_y0, drag_moved;
static float pan_x0, pan_y0;
static double drag_t0, last_tap_t;
static int last_tap_x, last_tap_y;
static float pinch_z0, pinch_px0, pinch_py0;
static int pinch_cx, pinch_cy, pinching;
static int chrome = 1;                    /* sarlavha va pastki panel ko'rinadimi */
static int info_open, confirm_open;
static float zoom_anim_to = 0;            /* ikki marta teginish animatsiyasi */
static float zoom_ax, zoom_ay;

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* ---------- Ro'yxat ---------- */
static int is_image(const char *n) {
    const char *d = strrchr(n, '.');
    if (!d || d == n) return 0;
    d++;
    return !strcasecmp(d, "png") || !strcasecmp(d, "jpg") || !strcasecmp(d, "jpeg") || !strcasecmp(d, "gif") ||
           !strcasecmp(d, "bmp");
}

static void free_pics(void) {
    for (int i = 0; i < npics; i++) { free(pics[i].path); free(pics[i].th); }
    free(pics);
    pics = NULL;
    npics = 0;
}

static void scan(const char *dir, int depth) {
    if (depth > 5 || npics >= MAX_PICS) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && npics < MAX_PICS) {
        if (e->d_name[0] == '.') continue;
        char p[1024];
        if (snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) >= (int)sizeof(p)) continue;
        struct stat st;
        if (lstat(p, &st)) continue;
        if (S_ISDIR(st.st_mode)) { scan(p, depth + 1); continue; }
        if (!S_ISREG(st.st_mode) || !is_image(e->d_name) || st.st_size <= 0) continue;
        pic_t *np = realloc(pics, sizeof(pic_t) * (size_t)(npics + 1));
        if (!np) break;
        pics = np;
        pic_t *q = &pics[npics];
        memset(q, 0, sizeof(*q));
        q->path = strdup(p);
        if (!q->path) continue;
        q->name = strrchr(q->path, '/') + 1;
        q->mtime = st.st_mtime;
        q->size = st.st_size;
        npics++;
    }
    closedir(d);
}

static int by_date(const void *a, const void *b) {
    const pic_t *x = a, *y = b;
    if (x->mtime != y->mtime) return x->mtime < y->mtime ? 1 : -1;
    return strcmp(x->name, y->name);
}

static void slot_clear(slot_t *s) {
    free(s->px);
    memset(s, 0, sizeof(*s));
    s->idx = -1;
}

static void reload(void) {
    free_pics();
    for (int i = 0; i < 3; i++) slot_clear(&slots[i]);
    scan(root, 0);
    if (npics > 1) qsort(pics, (size_t)npics, sizeof(pic_t), by_date);
}

static uint32_t *load_file(const char *path, int max_w, int *w, int *h, int *ow, int *oh) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > (48L << 20)) { fclose(f); return NULL; }
    unsigned char *data = malloc((size_t)sz);
    if (!data) { fclose(f); return NULL; }
    size_t n = fread(data, 1, (size_t)sz, f);
    fclose(f);
    uint32_t *px = image_decode(data, n, max_w, 24 << 20, w, h, ow, oh);
    free(data);
    return px;
}

/* ---------- To'r ---------- */
static int cell_size(rect_t c) { return (c.w - DP(8) * (COLS - 1)) / COLS; }
static rect_t grid_rect(rect_t c) { return rect_make(c.x, c.y + DP(150), c.w, c.h - DP(150)); }
static int grid_h(rect_t c) { int cs = cell_size(c) + DP(8); return (npics + COLS - 1) / COLS * cs + DP(40); }

static int pic_at(rect_t c, int x, int y) {
    rect_t a = grid_rect(c);
    if (!rect_contains(a, x, y)) return -1;
    int cs = cell_size(c), step = cs + DP(8);
    int col = (x - a.x) / step, row = (y - a.y + (int)sc.offset) / step;
    if (col < 0 || col >= COLS || (x - a.x) % step >= cs || (y - a.y + (int)sc.offset) % step >= cs) return -1;
    int i = row * COLS + col;
    return i >= 0 && i < npics ? i : -1;
}

/* Kichik nusxa: markazdan kvadrat qilib qirqib, cs × cs ga keltiriladi. */
static void make_thumb(pic_t *p, int cs) {
    int w, h, ow, oh;
    uint32_t *px = load_file(p->path, cs * 3, &w, &h, &ow, &oh);
    if (!px) { p->bad = 1; return; }
    int side = w < h ? w : h;
    uint32_t *sq = malloc(sizeof(uint32_t) * (size_t)side * (size_t)side);
    if (!sq) { free(px); p->bad = 1; return; }
    int ox = (w - side) / 2, oy = (h - side) / 2;
    for (int y = 0; y < side; y++) memcpy(sq + (size_t)y * side, px + (size_t)(y + oy) * w + ox, sizeof(uint32_t) * (size_t)side);
    free(px);
    uint32_t *t = side == cs ? sq : image_scale(sq, side, side, cs, cs);
    if (t != sq) free(sq);
    if (!t) { p->bad = 1; return; }
    for (int i = 0; i < cs * cs; i++) t[i] |= 0xFF000000u; /* shaffoflar — qora fon ustida */
    p->th = t;
    p->ts = cs;
}

static void draw_empty(surface_t *s, rect_t a) {
    float cx = a.x + a.w / 2.0f, cy = a.y + a.h * 0.32f;
    rect_t f = rect_make((int)cx - DP(90), (int)cy - DP(70), DP(180), DP(140));
    gfx_fill_rrect(s, f, DP(20), theme.surface2);
    gfx_fill_circle(s, f.x + DP(52), f.y + DP(46), DP(16), theme.text2);
    gfx_line(s, f.x + DP(24), f.y + DP(118), f.x + DP(80), f.y + DP(62), DP(10), theme.text2);
    gfx_line(s, f.x + DP(80), f.y + DP(62), f.x + DP(156), f.y + DP(118), DP(10), theme.text2);
    text_draw_in(s, FONT_SEMIBOLD, DP(36), rect_make(a.x, (int)cy + DP(110), a.w, DP(50)), ALIGN_CENTER, theme.text,
                 "Hozircha rasmlar yoʻq");
    text_draw_in(s, FONT_REGULAR, DP(26), rect_make(a.x + DP(40), (int)cy + DP(170), a.w - DP(80), DP(40)), ALIGN_CENTER,
                 theme.text2, "Brauzerda yuklangan yoki Rasmlar");
    text_draw_in(s, FONT_REGULAR, DP(26), rect_make(a.x + DP(40), (int)cy + DP(210), a.w - DP(80), DP(40)), ALIGN_CENTER,
                 theme.text2, "papkasiga qoʻyilgan rasmlar shu yerda");
}

static void draw_grid(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    rect_t a = ui_header(s, c, "Galereya");
    char buf[64];
    snprintf(buf, sizeof(buf), npics == 1 ? "1 ta rasm" : "%d ta rasm", npics);
    text_draw(s, FONT_REGULAR, DP(28), c.x + DP(34), c.y + DP(96), theme.text2, buf);
    (void)a;
    rect_t g = grid_rect(c);
    if (!npics) { draw_empty(s, g); return; }
    int cs = cell_size(c), step = cs + DP(8);
    gfx_set_clip(s, g);
    int first = (int)sc.offset / step;
    if (first < 0) first = 0;
    int rows = g.h / step + 2;
    for (int r = first; r < first + rows; r++)
        for (int k = 0; k < COLS; k++) {
            int i = r * COLS + k;
            if (i >= npics) break;
            int x = g.x + k * step, y = g.y + r * step - (int)sc.offset;
            pic_t *p = &pics[i];
            if (p->th && p->ts == cs) gfx_blit(s, x, y, cs, cs, p->th, cs);
            else {
                gfx_fill_rect(s, rect_make(x, y, cs, cs), theme.surface2);
                if (p->bad) {
                    gfx_line(s, x + cs * 0.4f, y + cs * 0.4f, x + cs * 0.6f, y + cs * 0.6f, DP(4), theme.text2);
                    gfx_line(s, x + cs * 0.6f, y + cs * 0.4f, x + cs * 0.4f, y + cs * 0.6f, DP(4), theme.text2);
                }
            }
            if (press_i == i && !sc.moved) gfx_fill_rect(s, rect_make(x, y, cs, cs), 0x40000000u);
        }
    gfx_reset_clip(s);
}

/* ---------- Ko'ruvchi ---------- */
static slot_t *slot_for(int idx, int load) {
    if (idx < 0 || idx >= npics) return NULL;
    for (int i = 0; i < 3; i++)
        if (slots[i].idx == idx) return &slots[i];
    if (!load) return NULL;
    /* eng uzoqdagi slotni bo'shatamiz */
    int far = 0, fd = -1;
    for (int i = 0; i < 3; i++) {
        int d = slots[i].idx < 0 ? 1 << 30 : abs(slots[i].idx - cur);
        if (d > fd) { fd = d; far = i; }
    }
    slot_t *s = &slots[far];
    slot_clear(s);
    s->idx = idx;
    s->px = load_file(pics[idx].path, VIEW_MAXW, &s->w, &s->h, &s->ow, &s->oh);
    if (!s->px) pics[idx].bad = 1;
    return s;
}

static rect_t view_area(rect_t c) { return c; }

/* Ekranga sig'adigan masshtab */
static float fit_k(const slot_t *s, rect_t a) {
    if (!s || !s->px || s->w <= 0 || s->h <= 0) return 1;
    return fminf((float)a.w / s->w, (float)a.h / s->h);
}

/* Rasmni a ichiga chizadi: markaz siljishi (ox, oy), masshtab k (manba → ekran). */
static void render(surface_t *s, rect_t a, const slot_t *sl, float k, float ox, float oy, int smooth) {
    if (!sl || !sl->px || k <= 0) return;
    float dw = sl->w * k, dh = sl->h * k;
    float x0 = a.x + (a.w - dw) / 2 + ox, y0 = a.y + (a.h - dh) / 2 + oy;
    int ix0 = (int)floorf(fmaxf(x0, (float)a.x)), iy0 = (int)floorf(fmaxf(y0, (float)a.y));
    int ix1 = (int)ceilf(fminf(x0 + dw, (float)(a.x + a.w))), iy1 = (int)ceilf(fminf(y0 + dh, (float)(a.y + a.h)));
    rect_t cl = rect_intersect(s->clip, rect_make(0, 0, s->w, s->h));
    if (ix0 < cl.x) ix0 = cl.x;
    if (iy0 < cl.y) iy0 = cl.y;
    if (ix1 > cl.x + cl.w) ix1 = cl.x + cl.w;
    if (iy1 > cl.y + cl.h) iy1 = cl.y + cl.h;
    if (ix1 <= ix0 || iy1 <= iy0) return;
    float inv = 1.0f / k;
    const uint32_t *src = sl->px;
    int sw = sl->w, sh = sl->h;
    for (int y = iy0; y < iy1; y++) {
        uint32_t *row = s->px + (size_t)y * s->stride;
        float sy = (y + 0.5f - y0) * inv - 0.5f;
        if (sy < 0) sy = 0;
        if (sy > sh - 1) sy = (float)(sh - 1);
        int yi = (int)sy;
        int y2 = yi + 1 < sh ? yi + 1 : yi;
        int fy = (int)((sy - yi) * 256);
        for (int x = ix0; x < ix1; x++) {
            float sx = (x + 0.5f - x0) * inv - 0.5f;
            if (sx < 0) sx = 0;
            if (sx > sw - 1) sx = (float)(sw - 1);
            int xi = (int)sx;
            uint32_t p;
            if (!smooth) p = src[(size_t)(int)(sy + 0.5f < sh ? sy + 0.5f : sy) * sw + (int)(sx + 0.5f < sw ? sx + 0.5f : sx)];
            else {
                int x2 = xi + 1 < sw ? xi + 1 : xi;
                int fx = (int)((sx - xi) * 256);
                uint32_t a00 = src[(size_t)yi * sw + xi], a01 = src[(size_t)yi * sw + x2];
                uint32_t a10 = src[(size_t)y2 * sw + xi], a11 = src[(size_t)y2 * sw + x2];
                uint32_t r = 0;
                for (int sh8 = 0; sh8 < 24; sh8 += 8) {
                    int c00 = (a00 >> sh8) & 255, c01 = (a01 >> sh8) & 255, c10 = (a10 >> sh8) & 255, c11 = (a11 >> sh8) & 255;
                    int t = c00 + (((c01 - c00) * fx) >> 8);
                    int b = c10 + (((c11 - c10) * fx) >> 8);
                    r |= (uint32_t)((t + (((b - t) * fy) >> 8)) & 255) << sh8;
                }
                p = r | 0xFF000000u;
            }
            uint32_t al = p >> 24;
            if (al == 255) row[x] = p;
            else if (al) row[x] = color_mix(row[x], p | 0xFF000000u, (int)al);
        }
    }
}

static void clamp_pan(rect_t a) {
    slot_t *s = slot_for(cur, 1);
    if (!s || !s->px) { pan_x = pan_y = 0; return; }
    float k = fit_k(s, a) * zoom;
    float mx = (s->w * k - a.w) / 2, my = (s->h * k - a.h) / 2;
    if (mx < 0) mx = 0;
    if (my < 0) my = 0;
    if (pan_x > mx) pan_x = mx;
    if (pan_x < -mx) pan_x = -mx;
    if (pan_y > my) pan_y = my;
    if (pan_y < -my) pan_y = -my;
}

static rect_t top_bar(rect_t c) { return rect_make(c.x, c.y, c.w, DP(120)); }
static rect_t bottom_bar(rect_t c) { return rect_make(c.x, c.y + c.h - DP(130), c.w, DP(130)); }
static rect_t back_btn(rect_t c) { return rect_make(c.x + DP(12), c.y + DP(18), DP(84), DP(84)); }
static rect_t info_btn(rect_t c) { rect_t b = bottom_bar(c); return rect_make(b.x + b.w / 4 - DP(90), b.y + DP(20), DP(180), DP(90)); }
static rect_t del_btn(rect_t c) { rect_t b = bottom_bar(c); return rect_make(b.x + b.w * 3 / 4 - DP(90), b.y + DP(20), DP(180), DP(90)); }
static rect_t dlg_rect(rect_t c) { return rect_make(c.x + DP(48), c.y + c.h / 2 - DP(150), c.w - DP(96), DP(300)); }
static rect_t dlg_cancel(rect_t c) { rect_t d = dlg_rect(c); return rect_make(d.x + DP(32), d.y + d.h - DP(120), (d.w - DP(96)) / 2, DP(88)); }
static rect_t dlg_ok(rect_t c) { rect_t d = dlg_rect(c); int w = (d.w - DP(96)) / 2; return rect_make(d.x + DP(64) + w, d.y + d.h - DP(120), w, DP(88)); }

static void fmt_size(long long n, char *b, int l) {
    if (n < 1024) snprintf(b, (size_t)l, "%lld B", n);
    else if (n < 1024 * 1024) snprintf(b, (size_t)l, "%.1f KB", n / 1024.0);
    else snprintf(b, (size_t)l, "%.1f MB", n / 1048576.0);
}

static void draw_viewer(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, RGB(0, 0, 0));
    rect_t a = view_area(c);
    int smooth = !drag && !animating && !pinching;
    for (int d = -1; d <= 1; d++) {
        int idx = cur + d;
        slot_t *sl = slot_for(idx, d == 0);
        if (!sl) continue;
        float gap = a.w + DP(24);
        float ox = slide + d * gap;
        if (ox <= -gap || ox >= gap) continue;
        if (d == 0) render(s, a, sl, fit_k(sl, a) * zoom, ox + pan_x, pan_y, smooth);
        else render(s, a, sl, fit_k(sl, a), ox, 0, smooth);
        if (!sl->px && pics[idx].bad)
            text_draw_in(s, FONT_MEDIUM, DP(30), rect_make(a.x + (int)ox, a.y + a.h / 2 - DP(20), a.w, DP(40)), ALIGN_CENTER,
                         RGB(200, 200, 200), "Rasmni ochib boʻlmadi");
    }
    if (!chrome) return;
    pic_t *p = &pics[cur];
    rect_t tb = top_bar(c), bb = bottom_bar(c);
    gfx_vgradient(s, tb, 0xC0000000u, 0x00000000u);
    gfx_vgradient(s, bb, 0x00000000u, 0xC0000000u);
    rect_t b = back_btn(c);
    float cx = b.x + b.w * 0.46f, cy = b.y + b.h * 0.5f;
    gfx_line(s, cx + DP(10), cy - DP(18), cx - DP(8), cy, DP(6), RGB(255, 255, 255));
    gfx_line(s, cx - DP(8), cy, cx + DP(10), cy + DP(18), DP(6), RGB(255, 255, 255));
    char buf[300];
    snprintf(buf, sizeof(buf), "%d / %d", cur + 1, npics);
    int nw = text_width(FONT_MEDIUM, DP(28), buf);
    text_draw(s, FONT_MEDIUM, DP(28), c.x + c.w - DP(32) - nw, c.y + DP(42), RGB(220, 220, 224), buf);
    int maxw = c.w - DP(170) - nw;
    snprintf(buf, sizeof(buf), "%s", p->name);
    while ((int)strlen(buf) > 4 && text_width(FONT_SEMIBOLD, DP(30), buf) > maxw) {
        int l = (int)strlen(buf);
        while (l > 0 && ((unsigned char)buf[l - 1] & 0xC0) == 0x80) l--;
        buf[l > 4 ? l - 4 : 0] = 0;
        strcat(buf, "…");
    }
    text_draw(s, FONT_SEMIBOLD, DP(30), c.x + DP(104), c.y + DP(40), RGB(255, 255, 255), buf);
    /* pastki tugmalar */
    rect_t ib = info_btn(c), db = del_btn(c);
    if (ui_pressed(ib)) gfx_fill_rrect(s, ib, DP(20), 0x40FFFFFFu);
    if (ui_pressed(db)) gfx_fill_rrect(s, db, DP(20), 0x40FFFFFFu);
    float icx = ib.x + ib.w / 2.0f, icy = ib.y + DP(30);
    gfx_fill_circle(s, icx, icy, DP(17), RGB(255, 255, 255));
    gfx_fill_circle(s, icx, icy, DP(14), RGB(30, 30, 30));
    gfx_fill_rect(s, rect_make((int)icx - DP(2), (int)icy - DP(4), DP(4) + 1, DP(12)), RGB(255, 255, 255));
    gfx_fill_rect(s, rect_make((int)icx - DP(2), (int)icy - DP(10), DP(4) + 1, DP(4)), RGB(255, 255, 255));
    text_draw_in(s, FONT_MEDIUM, DP(24), rect_make(ib.x, ib.y + DP(52), ib.w, DP(32)), ALIGN_CENTER, RGB(255, 255, 255), "Maʼlumot");
    float dcx = db.x + db.w / 2.0f, dcy = db.y + DP(30);
    gfx_fill_rrect(s, rect_make((int)dcx - DP(13), (int)dcy - DP(10), DP(26), DP(28)), DP(4), RGB(255, 255, 255));
    gfx_fill_rect(s, rect_make((int)dcx - DP(17), (int)dcy - DP(16), DP(34), DP(4)), RGB(255, 255, 255));
    gfx_fill_rect(s, rect_make((int)dcx - DP(5), (int)dcy - DP(20), DP(10), DP(4)), RGB(255, 255, 255));
    text_draw_in(s, FONT_MEDIUM, DP(24), rect_make(db.x, db.y + DP(52), db.w, DP(32)), ALIGN_CENTER, RGB(255, 255, 255), "Oʻchirish");

    if (info_open) {
        rect_t r = rect_make(c.x + DP(24), bb.y - DP(330), c.w - DP(48), DP(310));
        gfx_fill_rrect(s, r, DP(28), 0xE6202024u);
        slot_t *sl = slot_for(cur, 0);
        char v[160], sz[32];
        struct tm tm;
        localtime_r(&p->mtime, &tm);
        fmt_size(p->size, sz, sizeof(sz));
        const char *rel = p->path + strlen(root);
        if (*rel == '/') rel++;
        const char *lines[4][2];
        char dim[64], date[64], path[300];
        if (sl && sl->px) snprintf(dim, sizeof(dim), "%d × %d", sl->ow, sl->oh);
        else snprintf(dim, sizeof(dim), "—");
        strftime(date, sizeof(date), "%d.%m.%Y  %H:%M", &tm);
        snprintf(path, sizeof(path), "Xotira / %s", rel);
        lines[0][0] = "Oʻlcham"; lines[0][1] = dim;
        lines[1][0] = "Hajm"; lines[1][1] = sz;
        lines[2][0] = "Sana"; lines[2][1] = date;
        lines[3][0] = "Joyi"; lines[3][1] = path;
        for (int i = 0; i < 4; i++) {
            int y = r.y + DP(30) + i * DP(68);
            text_draw(s, FONT_REGULAR, DP(24), r.x + DP(32), y, RGB(170, 170, 178), lines[i][0]);
            snprintf(v, sizeof(v), "%s", lines[i][1]);
            while ((int)strlen(v) > 4 && text_width(FONT_MEDIUM, DP(26), v) > r.w - DP(64)) {
                int l = (int)strlen(v);
                while (l > 0 && ((unsigned char)v[l - 1] & 0xC0) == 0x80) l--;
                v[l > 4 ? l - 4 : 0] = 0;
                strcat(v, "…");
            }
            text_draw(s, FONT_MEDIUM, DP(26), r.x + DP(32), y + DP(28), RGB(245, 245, 248), v);
        }
    }
    if (confirm_open) {
        gfx_fill_rect(s, c, 0x80000000u);
        rect_t d = dlg_rect(c);
        gfx_fill_rrect(s, d, DP(32), theme.surface);
        text_draw_in(s, FONT_SEMIBOLD, DP(34), rect_make(d.x, d.y + DP(36), d.w, DP(50)), ALIGN_CENTER, theme.text,
                     "Rasm oʻchirilsinmi?");
        text_draw_in(s, FONT_REGULAR, DP(26), rect_make(d.x + DP(24), d.y + DP(96), d.w - DP(48), DP(40)), ALIGN_CENTER,
                     theme.text2, "Uni qayta tiklab boʻlmaydi");
        ui_button(s, dlg_cancel(c), "Bekor", theme.surface2, theme.text, DP(30));
        ui_button(s, dlg_ok(c), "Oʻchirish", RGB(230, 70, 70), RGB(255, 255, 255), DP(30));
    }
}

static void open_viewer(int i) {
    if (i < 0 || i >= npics) return;
    viewing = 1;
    cur = i;
    zoom = 1;
    pan_x = pan_y = slide = slide_v = 0;
    slide_to = 0;
    animating = 0;
    chrome = 1;
    info_open = confirm_open = 0;
    zoom_anim_to = 0;
}

static void delete_current(void) {
    if (cur < 0 || cur >= npics) return;
    unlink(pics[cur].path);
    free(pics[cur].path);
    free(pics[cur].th);
    memmove(&pics[cur], &pics[cur + 1], sizeof(pic_t) * (size_t)(npics - cur - 1));
    npics--;
    for (int i = 0; i < 3; i++) {
        if (slots[i].idx == cur) slot_clear(&slots[i]);
        else if (slots[i].idx > cur) slots[i].idx--;
    }
    if (!npics) { viewing = 0; return; }
    if (cur >= npics) cur = npics - 1;
    zoom = 1;
    pan_x = pan_y = 0;
}

/* Nuqta (ax, ay) joyida qolgan holda masshtabni o'zgartirish */
static void zoom_at(rect_t a, float nz, float ax, float ay) {
    if (nz < 1) nz = 1;
    if (nz > 8) nz = 8;
    float cx = a.x + a.w / 2.0f + pan_x, cy = a.y + a.h / 2.0f + pan_y; /* rasm markazi */
    float r = nz / zoom;
    pan_x += (ax - cx) * (1 - r);
    pan_y += (ay - cy) * (1 - r);
    zoom = nz;
    clamp_pan(a);
}

static void viewer_event(const event_t *ev, rect_t c) {
    rect_t a = view_area(c);
    if (confirm_open) {
        if (ui_tapped(ev, dlg_cancel(c))) confirm_open = 0;
        else if (ui_tapped(ev, dlg_ok(c))) { confirm_open = 0; info_open = 0; delete_current(); }
        else if (ev->type == EV_POINTER_UP && !rect_contains(dlg_rect(c), ev->x, ev->y)) confirm_open = 0;
        return;
    }
    if (ev->type == EV_PINCH) {
        if (ev->key == PINCH_BEGIN) {
            pinching = 1;
            pinch_z0 = zoom;
            pinch_px0 = pan_x;
            pinch_py0 = pan_y;
            pinch_cx = ev->x;
            pinch_cy = ev->y;
            drag = 0;
            slide = 0;
        } else if (pinching) {
            float sc2 = PINCH_SCALE(ev);
            float nz = pinch_z0 * sc2;
            if (nz < 1) nz = 1;
            if (nz > 8) nz = 8;
            /* boshlang'ich holatdan: langar nuqta barmoqlar markazida */
            float cx0 = a.x + a.w / 2.0f + pinch_px0, cy0 = a.y + a.h / 2.0f + pinch_py0;
            float r = nz / pinch_z0;
            pan_x = pinch_px0 + (pinch_cx - cx0) * (1 - r) + (ev->x - pinch_cx);
            pan_y = pinch_py0 + (pinch_cy - cy0) * (1 - r) + (ev->y - pinch_cy);
            zoom = nz;
            clamp_pan(a);
            if (ev->key == PINCH_END) pinching = 0;
        }
        return;
    }
    if (chrome) {
        if (ui_tapped(ev, back_btn(c))) { viewing = 0; info_open = 0; return; }
        if (ui_tapped(ev, info_btn(c))) { info_open = !info_open; return; }
        if (ui_tapped(ev, del_btn(c))) { confirm_open = 1; return; }
        if (rect_contains(top_bar(c), ev->x, ev->y) || rect_contains(bottom_bar(c), ev->x, ev->y)) {
            if (ev->type == EV_POINTER_DOWN) return;
        }
    }
    if (ev->type == EV_POINTER_DOWN) {
        drag = 1;
        drag_moved = 0;
        drag_x0 = ev->x;
        drag_y0 = ev->y;
        drag_t0 = now_s();
        pan_x0 = pan_x;
        pan_y0 = pan_y;
        animating = 0;
        zoom_anim_to = 0;
    } else if (ev->type == EV_POINTER_MOVE && drag) {
        int dx = ev->x - drag_x0, dy = ev->y - drag_y0;
        if (abs(dx) > DP(12) || abs(dy) > DP(12)) drag_moved = 1;
        if (!drag_moved) return;
        if (zoom > 1.01f) {
            float px = pan_x0 + dx;
            pan_x = px;
            pan_y = pan_y0 + dy;
            clamp_pan(a);
            /* chetga yetganda — keyingi rasmga surish */
            float over = px - pan_x;
            slide = fabsf(over) > DP(40) ? over - (over > 0 ? DP(40) : -DP(40)) : 0;
        } else {
            slide = (float)dx;
            if ((cur == 0 && slide > 0) || (cur == npics - 1 && slide < 0)) slide *= 0.35f;
        }
    } else if (ev->type == EV_POINTER_UP && drag) {
        drag = 0;
        if (ev->key == PTR_CANCEL) { slide_to = 0; animating = 1; return; }
        if (!drag_moved) {
            double t = now_s();
            if (t - last_tap_t < 0.35 && abs(ev->x - last_tap_x) < DP(60) && abs(ev->y - last_tap_y) < DP(60)) {
                /* ikki marta teginish: kattalashtirish yoki asl holat */
                zoom_anim_to = zoom > 1.01f ? 1 : 2.5f;
                zoom_ax = (float)ev->x;
                zoom_ay = (float)ev->y;
                animating = 1;
                last_tap_t = 0;
                chrome = !chrome; /* birinchi teginish o'zgartirgan edi */
                return;
            }
            last_tap_t = t;
            last_tap_x = ev->x;
            last_tap_y = ev->y;
            chrome = !chrome;
            if (!chrome) info_open = 0;
            return;
        }
        double dt = now_s() - drag_t0;
        float vel = dt > 0 ? slide / (float)dt : 0;
        if ((slide < -a.w / 4.0f || (vel < -DP(1500) && slide < -DP(30))) && cur < npics - 1) slide_to = -1;
        else if ((slide > a.w / 4.0f || (vel > DP(1500) && slide > DP(30))) && cur > 0) slide_to = 1;
        else slide_to = 0;
        animating = 1;
    }
}

static int viewer_tick(rect_t a) {
    if (!animating) {
        /* qo'shni rasmlarni oldindan yuklash (surishda darhol ko'rinadi) */
        if (!slot_for(cur, 0)) { slot_for(cur, 1); return 1; }
        for (int d = 1; d >= -1; d -= 2)
            if (cur + d >= 0 && cur + d < npics && !slot_for(cur + d, 0) && !pics[cur + d].bad) { slot_for(cur + d, 1); return 0; }
        return 0;
    }
    if (zoom_anim_to > 0) {
        float nz = zoom + (zoom_anim_to - zoom) * 0.35f;
        if (fabsf(nz - zoom_anim_to) < 0.01f) nz = zoom_anim_to;
        zoom_at(a, nz, zoom_ax, zoom_ay);
        if (nz == zoom_anim_to) {
            zoom_anim_to = 0;
            if (zoom <= 1.001f) pan_x = pan_y = 0;
            animating = slide != 0;
        }
        return 1;
    }
    float gap = a.w + DP(24);
    float target = slide_to * gap;
    slide += (target - slide) * 0.4f;
    if (fabsf(target - slide) < 3) {
        slide = 0;
        if (slide_to) {
            cur -= slide_to;
            zoom = 1;
            pan_x = pan_y = 0;
            info_open = 0;
        }
        slide_to = 0;
        animating = 0;
    }
    return 1;
}

/* ---------- Ilova ---------- */
static rect_t last_c;

static void draw(surface_t *s, rect_t c) {
    last_c = c;
    if (viewing && npics) draw_viewer(s, c);
    else draw_grid(s, c);
}

static void event(const event_t *ev, rect_t c) {
    last_c = c;
    if (viewing) { viewer_event(ev, c); return; }
    if (!npics) return;
    rect_t g = grid_rect(c);
    scroll_event(&sc, ev, g);
    if (ev->type == EV_POINTER_DOWN) {
        press_i = pic_at(c, ev->x, ev->y);
        press_x = ev->x;
        press_y = ev->y;
    } else if (ev->type == EV_POINTER_MOVE) {
        if (abs(ev->x - press_x) > DP(16) || abs(ev->y - press_y) > DP(16)) press_i = -1;
    } else if (ev->type == EV_POINTER_UP) {
        int i = press_i;
        press_i = -1;
        if (ev->key == PTR_CANCEL || sc.moved || i < 0 || pic_at(c, ev->x, ev->y) != i) return;
        open_viewer(i);
    }
}

static int tick(void) {
    rect_t c = last_c;
    if (c.w <= 0) return 1; /* hali chizilmagan — o'lcham noma'lum */
    if (viewing) return viewer_tick(view_area(c));
    int r = scroll_tick(&sc, grid_h(c));
    if (!npics) return r;
    /* kichik nusxalar: ko'rinadiganlaridan bittasi; uzoqdagilari bo'shatiladi */
    int cs = cell_size(c), step = cs + DP(8);
    rect_t g = grid_rect(c);
    int first = (int)sc.offset / step;
    if (first < 0) first = 0;
    int last = first + g.h / step + 1;
    int lo = (first - KEEP_ROWS) * COLS, hi = (last + KEEP_ROWS + 1) * COLS;
    for (int i = 0; i < npics; i++)
        if ((i < lo || i >= hi) && pics[i].th) { free(pics[i].th); pics[i].th = NULL; }
    double t0 = now_s();
    for (int pass = 0; pass < 2; pass++) {
        int a = pass ? (last + 1) * COLS : first * COLS, b = pass ? (last + 3) * COLS : (last + 1) * COLS;
        for (int i = a; i < b && i < npics; i++) {
            pic_t *p = &pics[i];
            if (p->bad || (p->th && p->ts == cs)) continue;
            free(p->th);
            p->th = NULL;
            make_thumb(p, cs);
            r = 1;
            if (now_s() - t0 > 0.03) return r;
        }
    }
    return r;
}

static void open_app(void) {
    media_dir(root, sizeof(root));
    int keep = viewing && npics;
    if (!keep) {
        reload();
        sc.offset = 0;
    }
    const char *v = getenv("NUR_GALLERY_OPEN"); /* sinov uchun: N-rasmni ochish */
    if (v && !viewing) open_viewer(atoi(v));
}

static void close_app(void) {
    for (int i = 0; i < 3; i++) slot_clear(&slots[i]);
    viewing = 0;
}

static void app_icon(surface_t *s, rect_t r) {
    rect_t f = rect_make(r.x + r.w * 20 / 100, r.y + r.h * 24 / 100, r.w * 60 / 100, r.h * 52 / 100);
    gfx_fill_rrect(s, f, r.w / 14, RGB(255, 255, 255));
    rect_t in = rect_inset(f, r.w / 22);
    gfx_fill_rrect(s, in, r.w / 30, RGB(255, 214, 120));
    gfx_fill_circle(s, in.x + in.w * 0.72f, in.y + in.h * 0.3f, in.h * 0.14f, RGB(255, 250, 230));
    gfx_line(s, in.x + in.w * 0.05f, in.y + in.h * 0.95f, in.x + in.w * 0.38f, in.y + in.h * 0.45f, r.w / 18.0f, RGB(60, 170, 110));
    gfx_line(s, in.x + in.w * 0.38f, in.y + in.h * 0.45f, in.x + in.w * 0.62f, in.y + in.h * 0.8f, r.w / 18.0f, RGB(60, 170, 110));
    gfx_line(s, in.x + in.w * 0.55f, in.y + in.h * 0.7f, in.x + in.w * 0.75f, in.y + in.h * 0.55f, r.w / 22.0f, RGB(40, 140, 90));
    gfx_line(s, in.x + in.w * 0.75f, in.y + in.h * 0.55f, in.x + in.w * 0.95f, in.y + in.h * 0.9f, r.w / 22.0f, RGB(40, 140, 90));
}

const app_t app_gallery = {
    .id = "gallery", .title = "Galereya",
    .c1 = RGB(255, 150, 90), .c2 = RGB(235, 80, 120),
    .icon = app_icon, .open = open_app, .close = close_app, .draw = draw, .event = event, .tick = tick,
    .perms = PERM_STORAGE,
};
