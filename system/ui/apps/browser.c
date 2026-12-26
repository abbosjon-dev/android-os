/* Nur OS — Brauzer: o'zimizning HTML dvijogi (system/ui/html.c) asosida.
 *
 * HTML va matnni ko'rsatadi, CSS uslublari, havolalar, rasmlar (PNG/JPEG/GIF), formalar (GET/POST),
 * orqaga qaytish, qidiruv, bir nechta varaq (tab) va chimdib kattalashtirish. JavaScript bajarilmaydi.
 * Ilova sandbox ichida, faqat Internet ruxsati bilan ishlaydi.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../woff2.h"
#include "../cookies.h"
#include "../webstore.h"
#include "../html.h"
#include "../image.h"
#include "../svg.h"
#include "../net.h"
#include "../notify.h"
#include "../prefs.h"
#include "../textedit.h"
#include "../ui.h"
#include "browser_js.h"
#include "../canvas.h"
#include "browser_audio.h"
#include "../html_int.h"

#define HOME_URL   "about:home"
#define MAX_HIST   64
#define MAX_PAGE   (16u << 20)
#define MAX_IMGS   80
#define MAX_TABS   8

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static const struct { const char *name, *url; } engines[] = {
    { "DuckDuckGo", "https://html.duckduckgo.com/html/?q=" },
    { "Bing", "https://www.bing.com/search?q=" },
    { "Vikipediya", "https://uz.m.wikipedia.org/w/index.php?search=" },
};
#define NENGINES ((int)(sizeof(engines) / sizeof(engines[0])))
static int engine(void) {
    int e = prefs_get_int("browser_search", 0);
    return e >= 0 && e < NENGINES ? e : 0;
}

/* ---------- Holat ---------- */
typedef struct { char url[2048]; float scroll; } hist_t;
static hist_t hist[MAX_HIST];
static int nhist;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;

/* Sahifa yuklovchi */
static struct {
    int busy, done, gen;
    int status;
    char err[128];
    char url[2048];
    char *post;
    hdoc_t *doc;
    char final_url[2048];
    int secure;
} pg;

/* Joriy hujjat */
static hdoc_t *doc;
static char doc_url[2048];
static int doc_secure, doc_gen;
static int lay_w = -1, lay_dark = -1;
static float zoom0, pinch_anchor; /* chimdish: boshlang'ich masshtab, langar (hujjat ulushi) */
static int pinch_cy, pinch_on;
static double pinch_relayout_t;
static scroll_t sc;
static char status_msg[160];
static double load_t0;
static rect_t last_pr;
static dnode_t *ptr_target; /* sensor hodisalari nishoni (barmoq ko'tarilguncha) */
static int ptr_block;


/* Rasmlar (joriy hujjat uchun, doc->imgs bilan parallel) */
typedef struct {
    int state;          /* 0 — kutilmoqda, 1 — yuklanmoqda, 2 — tayyor, 3 — xato */
    uint32_t *px;       /* manba (kichraytirilgan) */
    int w, h;
    uint32_t *disp;     /* ko'rsatish o'lchamida */
    int dw, dh;
    unsigned cgen;      /* canvas: disp qaysi holatdan olingan */
    uint32_t color;     /* ichki SVG: qaysi currentColor bilan chizilgan */
    uint8_t svg;        /* vektor rasm — ko'rsatish o'lchamida qayta chizilishi mumkin */
    int want_w;         /* SVG: kerakli kenglik (0 — tabiiy) */
} img_t;
static img_t *imgs;
static int nimgs, img_dirty, img_gen, img_thread_on;
static int img_maxw = 1440;

/* Formadagi maydonlar */
typedef struct { textedit_t te; char *buf; } fld_t;
static fld_t *flds;
static int nflds;
static int focus = -1;  /* -1 yo'q, -2 manzil satri, >=0 maydon */

/* Manzil satri */
static char addr_buf[2048];
static textedit_t addr;

/* Uzoq bosish (havola menyusi) */
static int lp_down, lp_moved, lp_done, lp_x, lp_y;
static double lp_t;
static int menu_link = -1, menu_x, menu_y; /* havola menyusi: doc->links indeksi */
static int menu_armed; /* uzoq bosgan barmoq ko'tarilgach menyu tanlovni qabul qiladi */

/* Varaqlar. Joriy varaqning holati yuqoridagi global o'zgaruvchilarda; qolganlari shu yerda
 * (hujjat xotirada saqlanadi, rasmlar qaytilganda qayta yuklanadi). */
typedef struct {
    hist_t hist[MAX_HIST];
    int nhist;
    hdoc_t *doc;
    char url[2048];
    int secure;
    char title[160];
    int sid; /* sessionStorage identifikatori */
} tab_t;
static tab_t tabs[MAX_TABS];
static int ntabs = 1, cur_tab, tab_view, next_sid = 1;

/* ---------- Yordamchilar ---------- */
static rect_t bar_rect(rect_t c) { return rect_make(c.x, c.y, c.w, DP(112)); }
static rect_t back_btn(rect_t c) { return rect_make(c.x + DP(16), c.y + DP(20), DP(72), DP(72)); }
static rect_t reload_btn(rect_t c) { return rect_make(c.x + c.w - DP(88), c.y + DP(20), DP(72), DP(72)); }
static rect_t tabs_btn(rect_t c) { return rect_make(c.x + c.w - DP(168), c.y + DP(20), DP(72), DP(72)); }
static rect_t addr_rect(rect_t c) { return rect_make(c.x + DP(100), c.y + DP(20), c.w - DP(280), DP(72)); }
static rect_t page_rect(rect_t c) { return rect_make(c.x, c.y + DP(112), c.w, c.h - DP(112)); }
static int margin(void) { return DP(24); }

static void url_encode(const char *s, char *out, int len) {
    static const char hex[] = "0123456789ABCDEF";
    int o = 0;
    for (; *s && o < len - 4; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') out[o++] = (char)c;
        else if (c == ' ') out[o++] = '+';
        else { out[o++] = '%'; out[o++] = hex[c >> 4]; out[o++] = hex[c & 15]; }
    }
    out[o] = 0;
}

/* <select> tanlash oynasi va range surish */
static int pick_field = -1, rng_field = -1;
static scroll_t pick_sc;

static void free_fields(void) {
    pick_field = rng_field = -1;
    for (int i = 0; i < nflds; i++) { te_free(&flds[i].te); free(flds[i].buf); }
    free(flds);
    flds = NULL;
    nflds = 0;
    if (focus >= 0) focus = -1;
}

static void free_images(void) {
    pthread_mutex_lock(&mu);
    for (int i = 0; i < nimgs; i++) { free(imgs[i].px); free(imgs[i].disp); }
    free(imgs);
    imgs = NULL;
    nimgs = 0;
    img_gen++;
    pthread_mutex_unlock(&mu);
}

/* ---------- Rasm yuklovchi oqim ---------- */
/* data: manzil mazmuni (malloc). ;base64 — base64, ;raw — o'zgarishsiz (ichki SVG), aks holda %XX. */
static unsigned char *data_url(const char *u, size_t *len) {
    const char *c = strchr(u, ',');
    if (!c) return NULL;
    int hl = (int)(c - u);
    int b64 = memmem(u, (size_t)hl, ";base64", 7) != NULL, raw = memmem(u, (size_t)hl, ";raw", 4) != NULL;
    const char *s = c + 1;
    size_t n = strlen(s);
    if (n > (8u << 20)) return NULL;
    unsigned char *out = malloc(n + 1);
    if (!out) return NULL;
    size_t o = 0;
    if (raw) { memcpy(out, s, n); o = n; }
    else if (b64) {
        unsigned acc = 0;
        int bits = 0;
        for (size_t i = 0; i < n; i++) {
            int ch = (unsigned char)s[i], v;
            if (ch >= 'A' && ch <= 'Z') v = ch - 'A';
            else if (ch >= 'a' && ch <= 'z') v = ch - 'a' + 26;
            else if (ch >= '0' && ch <= '9') v = ch - '0' + 52;
            else if (ch == '+' || ch == '-') v = 62;
            else if (ch == '/' || ch == '_') v = 63;
            else if (ch == '%' && i + 2 < n && s[i + 1] == '3' && (s[i + 2] == 'D' || s[i + 2] == 'd')) break;
            else if (ch == '=') break;
            else continue;
            acc = (acc << 6) | (unsigned)v;
            bits += 6;
            if (bits >= 8) { bits -= 8; out[o++] = (unsigned char)(acc >> bits); }
        }
    } else {
        for (size_t i = 0; i < n; i++) {
            if (s[i] == '%' && i + 2 < n && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
                char hx[3] = { s[i + 1], s[i + 2], 0 };
                out[o++] = (unsigned char)strtol(hx, NULL, 16);
                i += 2;
            } else out[o++] = (unsigned char)s[i];
        }
    }
    out[o] = 0;
    *len = o;
    if (!o) { free(out); return NULL; }
    return out;
}

/* WOFF 1.0 → oddiy TTF/OTF (malloc). Har jadval zlib bilan siqilgan yoki ochiq. */
static unsigned char *woff_decode(const unsigned char *w, size_t len, size_t *outlen) {
#define WB32(p) ((uint32_t)(p)[0] << 24 | (uint32_t)(p)[1] << 16 | (uint32_t)(p)[2] << 8 | (p)[3])
#define WB16(p) ((unsigned)(p)[0] << 8 | (p)[1])
    if (len < 44 || memcmp(w, "wOFF", 4)) return NULL;
    unsigned nt = WB16(w + 12);
    uint32_t total = WB32(w + 16);
    if (!nt || nt > 256 || 44ull + 20ull * nt > len || total > (16u << 20) || total < 12 + 16 * nt) return NULL;
    unsigned char *o = calloc(1, total);
    if (!o) return NULL;
    memcpy(o, w + 4, 4); /* flavor */
    o[4] = (unsigned char)(nt >> 8); o[5] = (unsigned char)nt;
    unsigned es = 0;
    while ((2u << es) <= nt) es++;
    unsigned sr = 16u << es;
    o[6] = (unsigned char)(sr >> 8); o[7] = (unsigned char)sr;
    o[8] = (unsigned char)(es >> 8); o[9] = (unsigned char)es;
    unsigned rs = nt * 16 - sr;
    o[10] = (unsigned char)(rs >> 8); o[11] = (unsigned char)rs;
    uint64_t pos = 12 + 16ull * nt;
    for (unsigned i = 0; i < nt; i++) {
        const unsigned char *e = w + 44 + 20 * i;
        uint32_t off = WB32(e + 4), cl = WB32(e + 8), ol = WB32(e + 12);
        if (off > len || cl > len - off || cl > ol || pos + ol > total) { free(o); return NULL; }
        unsigned char *d = o + 12 + 16 * i;
        memcpy(d, e, 4);
        memcpy(d + 4, e + 16, 4); /* checksum */
        d[8] = (unsigned char)(pos >> 24); d[9] = (unsigned char)(pos >> 16); d[10] = (unsigned char)(pos >> 8); d[11] = (unsigned char)pos;
        memcpy(d + 12, e + 12, 4);
        if (cl == ol) memcpy(o + pos, w + off, ol);
        else if (image_inflate(w + off, cl, o + pos, ol)) { free(o); return NULL; }
        pos = (pos + ol + 3) & ~3ull;
    }
    *outlen = total;
    return o;
#undef WB32
#undef WB16
}

/* @font-face shriftlarini yuklaydi: d->face_font to'ldiriladi. Bir manba bir marta (font_find). */
static void load_fonts(hdoc_t *d, const char *page_url, int gen) {
    const css_face_t *f;
    int n = css_font_faces(d->css, &f);
    if (n <= 0) return;
    d->face_font = malloc(sizeof(int) * (size_t)n);
    if (!d->face_font) return;
    d->nface_font = n;
    size_t total = 0;
    int fetched = 0;
    for (int i = 0; i < n; i++) {
        d->face_font[i] = -1;
        pthread_mutex_lock(&mu);
        int stale = gen != pg.gen;
        pthread_mutex_unlock(&mu);
        if (stale) continue;
        char abs[2048];
        if (!strncasecmp(f[i].url, "data:", 5)) snprintf(abs, sizeof(abs), "%s", "");
        else url_resolve(f[i].base ? f[i].base : page_url, f[i].url, abs, sizeof(abs));
        uint32_t key = abs[0] ? css_hash(abs, (int)strlen(abs)) : css_hash(f[i].url, (int)strlen(f[i].url));
        int id = font_find(key);
        if (id >= 0) { d->face_font[i] = id; continue; }
        if (fetched >= 12 || total > (8u << 20)) continue;
        unsigned char *data = NULL;
        size_t len = 0;
        if (!abs[0]) data = data_url(f[i].url, &len);
        else if (!strncmp(abs, "http://", 7) || !strncmp(abs, "https://", 8)) {
            char ferr[96];
            http_req_t frq = { .accept = "font/woff2,font/woff,font/ttf,font/otf,*/*;q=0.1", .cookies = 1 };
            if (http_request(abs, &frq, &data, &len, 4u << 20, 8000, ferr, sizeof(ferr), NULL) != 200) { free(data); data = NULL; }
            fetched++;
        }
        if (!data) continue;
        total += len;
        if (len >= 4 && (!memcmp(data, "wOFF", 4) || !memcmp(data, "wOF2", 4))) {
            size_t ol = 0;
            unsigned char *t = data[3] == '2' ? woff2_decode(data, len, &ol) : woff_decode(data, len, &ol);
            free(data);
            data = t;
            len = ol;
        }
        if (data) d->face_font[i] = font_add(data, len, key);
        free(data);
    }
}

static void *img_worker(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&mu);
        int idx = -1, gen = img_gen;
        char *url = NULL;
        uint32_t color = 0;
        int want = 0, is_svg = 0;
        for (int i = 0; i < nimgs && i < MAX_IMGS && doc; i++)
            if (imgs[i].state == 0 && i < doc->nimgs) {
                if (doc->imgs[i].svg_inline && !doc->imgs[i].color) continue; /* rang joylashtirishdan keyin */
                url = strdup(doc->imgs[i].url ? doc->imgs[i].url : "");
                if (!url) break;
                idx = i;
                imgs[i].state = 1;
                color = doc->imgs[i].color;
                imgs[i].color = color;
                want = imgs[i].want_w;
                break;
            }
        int maxw = img_maxw;
        float css_k = html_css_scale();
        if (idx < 0) { img_thread_on = 0; pthread_mutex_unlock(&mu); return NULL; }
        pthread_mutex_unlock(&mu);

        unsigned char *data = NULL;
        size_t len = 0;
        char err[96];
        int st = -1, w = 0, h = 0, ow = 0, oh = 0;
        uint32_t *px = NULL;
        if (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8))
        {
            http_req_t irq = { .accept = "image/*,*/*;q=0.5", .cookies = 1 };
            st = http_request(url, &irq, &data, &len, 3u << 20, 15000, err, sizeof(err), NULL);
        } else if (!strncasecmp(url, "data:", 5)) {
            data = data_url(url, &len);
            st = data ? 200 : -1;
        }
        free(url);
        if (st == 200 && data) {
            if (svg_is(data, len)) {
                uint32_t sc = color ? color : 0xFF000000u;
                is_svg = 1;
                px = svg_render((const char *)data, len, css_k, maxw, 2000000, sc, &w, &h, &ow, &oh);
                if (px && want > w * 11 / 10 && w > 0) { /* CSS bilan kattalashtirilgan — aniq chizamiz */
                    int w2, h2, ow2, oh2;
                    uint32_t *p2 = svg_render((const char *)data, len, css_k * want / w, want > maxw ? want : maxw, 2000000, sc, &w2, &h2, &ow2, &oh2);
                    if (p2) { free(px); px = p2; w = w2; h = h2; }
                }
            }
            else px = image_decode(data, len, maxw, 2000000, &w, &h, &ow, &oh);
        }
        free(data);

        pthread_mutex_lock(&mu);
        if (gen == img_gen && idx < nimgs) {
            imgs[idx].state = px ? 2 : 3;
            imgs[idx].svg = (uint8_t)is_svg;
            imgs[idx].px = px;
            imgs[idx].w = w;
            imgs[idx].h = h;
            if (px && doc && idx < doc->nimgs) { doc->imgs[idx].nat_w = ow; doc->imgs[idx].nat_h = oh; }
            img_dirty = 1;
            px = NULL;
        }
        pthread_mutex_unlock(&mu);
        free(px);
    }
}

static void start_images(void) {
    pthread_mutex_lock(&mu);
    int run = !img_thread_on && nimgs > 0;
    if (run) img_thread_on = 1;
    pthread_mutex_unlock(&mu);
    if (!run) return;
    pthread_t t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &at, img_worker, NULL) != 0) {
        pthread_mutex_lock(&mu);
        img_thread_on = 0;
        pthread_mutex_unlock(&mu);
    }
    pthread_attr_destroy(&at);
}

/* ---------- Yuklab olish ---------- */
/* Fayl nomi: Content-Disposition yoki manzilning oxirgi qismi; xavfli belgilar almashtiriladi. */
static int save_download(const char *url, const char *hint, const unsigned char *data, size_t len, char *name, int nlen) {
    char base[160] = "";
    if (hint && hint[0]) snprintf(base, sizeof(base), "%s", hint);
    else {
        const char *p = strstr(url, "://");
        p = p ? strchr(p + 3, '/') : NULL;
        if (p) {
            int e = (int)strcspn(p, "?#");
            const char *s = p + e;
            while (s > p && s[-1] != '/') s--;
            int n = (int)(p + e - s);
            /* %XX ni ochamiz */
            int o = 0;
            for (int i = 0; i < n && o < (int)sizeof(base) - 1; i++) {
                if (s[i] == '%' && i + 2 < n && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
                    char hx[3] = { s[i + 1], s[i + 2], 0 };
                    base[o++] = (char)strtol(hx, NULL, 16);
                    i += 2;
                } else base[o++] = s[i];
            }
            base[o] = 0;
        }
    }
    for (char *c = base; *c; c++)
        if (*c == '/' || *c == '\\' || (unsigned char)*c < 32) *c = '_';
    while (base[0] == '.') memmove(base, base + 1, strlen(base));
    if (!base[0]) snprintf(base, sizeof(base), "yuklanma");
    char dir[512], path[800];
    media_dir(dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/Yuklanmalar", dir);
    mkdir(path, 02770);
    const char *dot = strrchr(base, '.');
    int stem = dot && dot != base ? (int)(dot - base) : (int)strlen(base);
    for (int i = 1; i < 1000; i++) {
        if (i == 1) snprintf(name, (size_t)nlen, "%s", base);
        else snprintf(name, (size_t)nlen, "%.*s (%d)%s", stem, base, i, base + stem);
        snprintf(path, sizeof(path), "%s/Yuklanmalar/%s", dir, name);
        int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0660);
        if (fd < 0) { if (errno == EEXIST) continue; return -1; }
        size_t off = 0;
        while (off < len) {
            ssize_t w = write(fd, data + off, len - off);
            if (w <= 0) { close(fd); unlink(path); return -1; }
            off += (size_t)w;
        }
        if (close(fd) < 0) { unlink(path); return -1; }
        return 0;
    }
    return -1;
}

/* ---------- Sahifa yuklovchi oqim ---------- */
/* hujjat bilan birga uning ovozlari ham to'xtaydi */
static void doc_free(hdoc_t *d) {
    if (!d) return;
    baud_drop_owner(d);
    html_free(d);
}

static int audio_ext(const char *url) {
    const char *q = url + strcspn(url, "?#");
    int n = (int)(q - url);
    static const char *const ex[] = { ".mp3", ".ogg", ".oga", ".wav" };
    for (int i = 0; i < 4; i++)
        if (n > 4 && !strncasecmp(url + n - 4, ex[i], 4)) return 1;
    return 0;
}

/* ovoz faylini to'g'ridan-to'g'ri ochish: pleyerli sahifa */
static hdoc_t *audio_page(const char *fu) {
    char h[2600];
    const char *nm = strrchr(fu, '/');
    nm = nm && nm[1] ? nm + 1 : fu;
    snprintf(h, sizeof(h), "<title>%.200s</title><body style=\"text-align:center;padding-top:40px\">"
             "<audio controls autoplay src=\"%s\" style=\"width:100%%\"></audio></body>", nm, fu);
    return html_parse(h, (int)strlen(h), fu, NULL);
}

static void *page_worker(void *arg) {
    int gen = (int)(long)arg;
    pthread_mutex_lock(&mu);
    char url[2048];
    snprintf(url, sizeof(url), "%s", pg.url);
    char *post = pg.post ? strdup(pg.post) : NULL;
    pthread_mutex_unlock(&mu);

    unsigned char *data = NULL;
    size_t len = 0;
    char err[128] = "";
    http_info_t info;
    http_req_t rq = { .accept = "text/html,application/xhtml+xml,text/plain;q=0.9,*/*;q=0.5", .cookies = 1 };
    if (post) { rq.method = "POST"; rq.body = post; rq.body_len = strlen(post); }
    int st;
    hdoc_t *d = NULL;
    if (!post && audio_ext(url)) { /* ovoz fayli: o'zi pleyer yuklab oladi */
        memset(&info, 0, sizeof(info));
        d = audio_page(url);
        st = 200;
    } else st = http_request(url, &rq, &data, &len, MAX_PAGE, 20000, err, sizeof(err), &info);
    if (st > 0 && data) {
        const char *ct = info.content_type;
        const char *fu = info.final_url[0] ? info.final_url : url;
        if (!ct[0] || strcasestr(ct, "html") || strcasestr(ct, "xml")) d = html_parse((char *)data, (int)len, fu, ct);
        else if (strcasestr(ct, "text/")) d = html_plain((char *)data, (int)len, fu);
        else if (strcasestr(ct, "audio/") || strcasestr(ct, "application/ogg")) d = audio_page(fu);
        else if (strcasestr(ct, "image/")) {
            char h[2300];
            snprintf(h, sizeof(h), "<img src=\"%s\">", fu);
            d = html_parse(h, (int)strlen(h), fu, NULL);
        } else {
            /* boshqa turlar — umumiy xotiraga yuklab olinadi */
            char name[160];
            if (save_download(fu, info.filename, data, len, name, sizeof(name)) == 0) {
                snprintf(err, sizeof(err), "Yuklab olindi: Yuklanmalar/%.80s", name);
                char msg[200];
                snprintf(msg, sizeof(msg), "Yuklab olindi: %.120s", name);
                notify_post("Brauzer", msg);
                st = -21;
            } else {
                snprintf(err, sizeof(err), "Faylni saqlab boʻlmadi (%.60s)", ct);
                st = -20;
            }
        }
    }
    free(data);
    free(post);
    /* tashqi uslublar (<link rel=stylesheet>) — sahifa bilan birga, ko'rsatishdan oldin */
    for (int i = 0; d && i < d->ncss_urls; i++) {
        pthread_mutex_lock(&mu);
        int stale = gen != pg.gen;
        pthread_mutex_unlock(&mu);
        if (stale) break;
        unsigned char *css = NULL;
        size_t cl = 0;
        char cerr[96];
        http_req_t crq = { .accept = "text/css,*/*;q=0.1", .cookies = 1 };
        if (http_request(d->css_urls[i], &crq, &css, &cl, 1u << 20, 8000, cerr, sizeof(cerr), NULL) > 0 && css)
            html_add_css_base(d, (const char *)css, (int)cl, d->css_urls[i]);
        free(css);
    }
    /* veb-shriftlar (@font-face) — ko'rsatishdan oldin (matn bir marta joylashadi) */
    if (d) load_fonts(d, info.final_url[0] ? info.final_url : url, gen);
    /* tashqi skriptlar (<script src>) — hammasi bajarilishdan oldin yuklanadi */
    size_t js_total = 0;
    for (int i = 0; d && html_js_enabled && i < d->nscripts; i++) {
        hscript_t *sc_ = &d->scripts[i];
        if (!sc_->src || sc_->code) continue;
        pthread_mutex_lock(&mu);
        int stale = gen != pg.gen;
        pthread_mutex_unlock(&mu);
        if (stale || js_total > (8u << 20)) break;
        unsigned char *js = NULL;
        size_t jl = 0;
        char jerr[96];
        http_req_t jrq = { .cookies = 1 };
        if (http_request(sc_->src, &jrq, &js, &jl, 4u << 20, 10000, jerr, sizeof(jerr), NULL) == 200 && js) {
            sc_->code = malloc(jl + 1);
            if (sc_->code) { memcpy(sc_->code, js, jl); sc_->code[jl] = 0; js_total += jl; }
        }
        free(js);
    }
    pthread_mutex_lock(&mu);
    if (gen == pg.gen) {
        pg.status = st;
        snprintf(pg.err, sizeof(pg.err), "%s", err);
        pg.doc = d;
        snprintf(pg.final_url, sizeof(pg.final_url), "%s", info.final_url[0] ? info.final_url : url);
        pg.secure = info.secure;
        pg.done = 1;
        pg.busy = 0;
        d = NULL;
    }
    pthread_mutex_unlock(&mu);
    doc_free(d);
    return NULL;
}

static void set_addr_text(const char *url) {
    if (focus == -2) return;
    const char *u = url;
    if (!strcmp(u, HOME_URL)) u = "";
    else if (!strncmp(u, "https://", 8)) u += 8;
    else if (!strncmp(u, "http://", 7)) u += 7;
    te_set(&addr, u);
    addr.cur = addr.anchor = 0;
    addr.scroll = 0;
}

static void load(const char *url, const char *post) {
    status_msg[0] = 0;
    if (!strcmp(url, HOME_URL)) {
        pthread_mutex_lock(&mu);
        pg.gen++;
        pg.busy = 0;
        pthread_mutex_unlock(&mu);
        free_images();
        free_fields();
        doc_free(doc);
        doc = NULL;
        snprintf(doc_url, sizeof(doc_url), "%s", HOME_URL);
        set_addr_text(HOME_URL);
        return;
    }
    pthread_mutex_lock(&mu);
    pg.gen++;
    int gen = pg.gen;
    pg.busy = 1;
    pg.done = 0;
    snprintf(pg.url, sizeof(pg.url), "%s", url);
    free(pg.post);
    pg.post = post ? strdup(post) : NULL;
    pthread_mutex_unlock(&mu);
    set_addr_text(url);
    load_t0 = now_s();
    pthread_t t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &at, page_worker, (void *)(long)gen) != 0) {
        pthread_mutex_lock(&mu);
        pg.busy = 0;
        pthread_mutex_unlock(&mu);
        snprintf(status_msg, sizeof(status_msg), "Oqim yaratib boʻlmadi");
    }
    pthread_attr_destroy(&at);
}

static void navigate(const char *url, const char *post) {
    if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8) && strcmp(url, HOME_URL)) {
        notify_post("Brauzer", "Bu havola turini ochib boʻlmaydi");
        return;
    }
    if (nhist > 0) hist[nhist - 1].scroll = sc.offset;
    if (nhist == MAX_HIST) { memmove(hist, hist + 1, sizeof(hist_t) * (MAX_HIST - 1)); nhist--; }
    snprintf(hist[nhist].url, sizeof(hist[nhist].url), "%s", url);
    hist[nhist].scroll = 0;
    nhist++;
    load(url, post);
}

static void go_back(void) {
    if (nhist <= 1) return;
    nhist--;
    load(hist[nhist - 1].url, NULL);
}

/* Manzil satriga yozilgan matn: manzil yoki qidiruv. */
static void submit_address(void) {
    char *t = addr_buf;
    while (*t == ' ') t++;
    int n = (int)strlen(t);
    while (n > 0 && t[n - 1] == ' ') t[--n] = 0;
    if (!n) return;
    char url[2048];
    if (!strncmp(t, "http://", 7) || !strncmp(t, "https://", 8)) snprintf(url, sizeof(url), "%s", t);
    else if (!strchr(t, ' ') && strchr(t, '.') && t[0] != '.') snprintf(url, sizeof(url), "https://%s", t);
    else {
        char q[1500];
        url_encode(t, q, sizeof(q));
        snprintf(url, sizeof(url), "%s%s", engines[engine()].url, q);
    }
    focus = -1;
    te_focus(&addr, 0);
    navigate(url, NULL);
}

static void install_doc(hdoc_t *d, const char *fu, int secure, int st);

/* Yuklangan sahifani qabul qilish */
static void anim_reset(void);

static void adopt_page(void) {
    anim_reset();
    ptr_target = NULL;
    pthread_mutex_lock(&mu);
    hdoc_t *d = pg.doc;
    pg.doc = NULL;
    pg.done = 0;
    int st = pg.status;
    char err[128], fu[2048];
    snprintf(err, sizeof(err), "%s", pg.err);
    snprintf(fu, sizeof(fu), "%s", pg.final_url);
    int secure = pg.secure;
    pthread_mutex_unlock(&mu);
    if (!d) {
        if (st > 0) snprintf(status_msg, sizeof(status_msg), "Sahifani ochib boʻlmadi: HTTP %d", st);
        else snprintf(status_msg, sizeof(status_msg), "%s", err[0] ? err : "Sahifani ochib boʻlmadi");
        return;
    }
    install_doc(d, fu, secure, st);
}

/* ---------- JavaScript bilan bog'lanish ---------- */
static char js_nav[2048];
static int js_nav_on;

static void js_navigate(const char *url) {
    snprintf(js_nav, sizeof(js_nav), "%s", url);
    js_nav_on = 1; /* JavaScript tugagach bajariladi (js_after) */
}
static void js_alert(const char *msg) { notify_post(doc && doc->title[0] ? doc->title : "Sahifa", msg); }
static const char *js_field_get(int f) {
    if (doc && f >= 0 && f < doc->nfields) {
        int t = doc->fields[f].type;
        if (t == HF_SELECT || t == HF_RANGE || HF_IS_CHECK(t)) return doc->fields[f].value;
    }
    return f >= 0 && f < nflds ? flds[f].buf : NULL;
}
static void js_field_set(int f, const char *v) {
    if (f >= 0 && f < nflds) te_set(&flds[f].te, v);
}
static int js_width(void) {
    int w = lay_w > 0 ? lay_w : last_pr.w - 2 * margin();
    return (int)(w / html_css_scale() + 0.5f);
}
static const char *js_page_url(void) { return doc_url; }
static int js_session_id(void) { return tabs[cur_tab].sid; }

/* ---------- overflow: auto — ichki aylantirish ----------
 * Har aylantiriladigan blok (HB_CLIP, bw[0] & 12) uchun siljish elementning op'i bo'yicha saqlanadi
 * (qayta joylashtirishda saqlanib qoladi). Qutining ekrandagi joyi — zanjirdagi siljishlar yig'indisi ayirilgan. */
#define MAX_ISC 64
typedef struct { int op; float sx, sy; } isc_t;
static isc_t isc[MAX_ISC];
static int nisc;
static struct { int active, anchor, op, axis, sx0, sy0, lx, ly; float v; double lt; } idrag;
static int ifl_op = -1, ifl_axis;
static float ifl_v;

static void isc_reset(void) { nisc = 0; idrag.active = 0; ifl_op = -1; }

static isc_t *isc_find(int op, int create) {
    for (int i = 0; i < nisc; i++)
        if (isc[i].op == op) return &isc[i];
    if (!create) return NULL;
    if (nisc >= MAX_ISC) { memmove(&isc[0], &isc[1], sizeof(isc_t) * (MAX_ISC - 1)); nisc--; }
    isc[nisc] = (isc_t){ op, 0, 0 };
    return &isc[nisc++];
}

static int scroll_max_x(const hbox_t *a) { int m = a->off - a->w; return m > 0 ? m : 0; }
static int scroll_max_y(const hbox_t *a) { int m = a->len - a->h; return m > 0 ? m : 0; }

/* Aylantiriladigan blokning joriy siljishi (chegaralangan). */
static void anchor_scroll(const hbox_t *a, int *sx, int *sy) {
    *sx = *sy = 0;
    if (!(a->bw[0] & 12) || a->op < 0) return;
    isc_t *e = isc_find(a->op, 0);
    if (!e) return;
    float x = e->sx, y = e->sy, mx = (float)scroll_max_x(a), my = (float)scroll_max_y(a);
    if (x > mx) x = mx;
    if (y > my) y = my;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (a->bw[0] & 4) *sx = (int)x;
    if (a->bw[0] & 8) *sy = (int)y;
}

/* Qutining joylashuv koordinatalaridan hujjat koordinatalariga akslantirish: X = ax*x + bx.
 * Zanjir: aylantiriladigan kesuvchilar (siljish) va CSS transform (masshtab + siljitish),
 * ichkaridan tashqariga. Ikkalasi bo'lsa — qaysi biri ichkarida ekanini HB_CLIP.tf aytadi. */
/* ---------- CSS animation / transition ----------
 * doc->tfs — joylashuvdagi asosiy qiymatlar; eff — shu kadrdagi (vaqtga bog'liq) qiymatlar.
 * Holat element bo'yicha saqlanadi (DOM tuguni yoki ops indeksi), shuning uchun qayta
 * joylashtirishda animatsiya boshidan boshlanmaydi, uslub o'zgarsa transition ishga tushadi. */
typedef struct {
    float v[9]; /* sx, sy, tx, txp, ty, typ, rot, skx | opacity */
} tfv_t;

typedef struct {
    uintptr_t key;
    unsigned seen;
    uint32_t a_name;
    double a_t0;
    int tr_init, a_ended;
    double last;
    tfv_t to, from, disp;
    double ts[2];
    float tdur[2], tdelay[2];
    css_ease_t tease[2];
    int run[2];
} anst_t;

#define MAX_ANST 256
static anst_t anst[MAX_ANST];
static int nanst;
static unsigned an_gen;
static const hdoc_t *an_doc;
static htf_t *eff;
static int anim_active;
static int neff, ceff;

/* Animatsiya hodisalari (chizish paytida emas, tick'da yuboriladi) */
static const char *const an_evname[] = { "animationstart", "animationend", "transitionend" };
static struct { dnode_t *n; int type; } anq[32];
static int nanq;
static void an_queue(dnode_t *n, int type) {
    if (n && nanq < 32) { anq[nanq].n = n; anq[nanq].type = type; nanq++; }
}

static void anim_reset(void) { nanst = 0; neff = 0; an_doc = NULL; nanq = 0; }

#define TV_OP 8 /* tfv_t: shaffoflik indeksi; 0..7 — transform */
static tfv_t tfv_of(const htf_t *t) { return (tfv_t){ { t->sx, t->sy, t->tx, t->txp, t->ty, t->typ, t->rot, t->skx, t->opacity } }; }
static void tfv_put(htf_t *t, const tfv_t *v, int mask) {
    if (mask & 1) {
        t->sx = v->v[0]; t->sy = v->v[1]; t->tx = v->v[2]; t->txp = v->v[3]; t->ty = v->v[4]; t->typ = v->v[5];
        t->rot = v->v[6]; t->skx = v->v[7];
    }
    if (mask & 2) t->opacity = v->v[TV_OP];
}

static anst_t *anst_get(uintptr_t key) {
    for (int i = 0; i < nanst; i++)
        if (anst[i].key == key) return &anst[i];
    anst_t *a;
    if (nanst < MAX_ANST) a = &anst[nanst++];
    else { /* eng eskisini almashtirish */
        a = &anst[0];
        for (int i = 1; i < nanst; i++)
            if (anst[i].seen < a->seen) a = &anst[i];
    }
    memset(a, 0, sizeof(*a));
    a->key = key;
    return a;
}

/* Bosqichlar orasida interpolatsiya: prop — 1 (transform) yoki 2 (opacity) */
static int kf_sample(const htf_t *t, const tfv_t *base, float p, tfv_t *out) {
    int got = 0;
    for (int prop = 1; prop <= 2; prop <<= 1) {
        /* chap va o'ng bosqich (yo'q bo'lsa — asosiy qiymat 0% / 100% da) */
        const hkf_t *L = NULL, *R = NULL;
        for (int i = 0; i < t->nkf; i++) {
            const hkf_t *k = &doc->kfs[t->kf0 + i];
            if (!(k->has & prop)) continue;
            if (k->off <= p) L = k;
            else if (!R) R = k;
        }
        if (!L && !R) continue;
        tfv_t a = *base, b = *base;
        float ao = 0, bo = 1;
        css_ease_t ez = t->a_ease;
        if (L) { ao = L->off; a = (tfv_t){ { L->sx, L->sy, L->tx, L->txp, L->ty, L->typ, L->rot, L->skx, L->opacity } }; if (L->has & 4) ez = L->ease; }
        if (R) { bo = R->off; b = (tfv_t){ { R->sx, R->sy, R->tx, R->txp, R->ty, R->typ, R->rot, R->skx, R->opacity } }; }
        else if (L) { bo = 1; if (L->off >= 1) b = a; }
        float u = bo > ao ? (p - ao) / (bo - ao) : 1;
        u = css_ease_eval(&ez, u);
        int i0 = prop == 1 ? 0 : TV_OP, i1 = prop == 1 ? TV_OP : TV_OP + 1;
        for (int i = i0; i < i1; i++) out->v[i] = a.v[i] + (b.v[i] - a.v[i]) * u;
        got |= prop;
    }
    return got;
}

/* Shu kadr qiymatlari. 1 — animatsiya davom etmoqda (qayta chizish kerak). */
static int anim_update(void) {
    if (!doc) return 0;
    if (an_doc != doc) { nanst = 0; an_doc = doc; }
    if (doc->ntf > ceff) {
        int nc = doc->ntf * 2;
        htf_t *ne = realloc(eff, sizeof(htf_t) * (size_t)nc);
        if (!ne) { neff = 0; return 0; }
        eff = ne;
        ceff = nc;
    }
    neff = doc->ntf;
    an_gen++;
    double now = now_s();
    int live = ui_animations(), active = 0;
    for (int i = 0; i < doc->ntf; i++) {
        const htf_t *t = &doc->tfs[i];
        htf_t *e = &eff[i];
        *e = *t;
        if (!t->nkf && !t->tr_on) continue;
        dnode_t *n = doc->dom ? dom_node_at(doc, t->op) : NULL;
        uintptr_t key = n ? (uintptr_t)n : (uintptr_t)(t->op + 1);
        anst_t *st = anst_get(key);
        st->seen = an_gen;
        tfv_t base = tfv_of(t), cur = base;
        int amask = 0;
        /* @keyframes */
        if (t->nkf && live) {
            if (st->a_name != t->a_name) { st->a_name = t->a_name; st->a_t0 = now; st->a_ended = 0; an_queue(n, 0); }
            else if (t->a_paused) st->a_t0 += now - st->last; /* to'xtatilgan — vaqt o'tmaydi */
            double el = now - st->a_t0 - t->a_delay;
            float p = -1;
            if (el < 0) {
                if (t->a_fill == CSS_FILL_BACK || t->a_fill == CSS_FILL_BOTH) p = 0;
                active = 1;
            } else {
                double c = el / t->a_dur;
                int fin = t->a_iter >= 0 && c >= t->a_iter;
                if (fin) c = t->a_iter;
                double cyc = floor(c);
                double loc = c - cyc;
                if (fin && loc == 0 && c > 0) { loc = 1; cyc -= 1; }
                int rev = t->a_dir == CSS_ADIR_REVERSE || (t->a_dir == CSS_ADIR_ALT && ((long)cyc & 1)) ||
                          (t->a_dir == CSS_ADIR_ALTREV && !((long)cyc & 1));
                if (rev) loc = 1 - loc;
                if (!fin || t->a_fill == CSS_FILL_FWD || t->a_fill == CSS_FILL_BOTH) p = (float)loc;
                if (!fin) active = 1;
                else if (!st->a_ended) { st->a_ended = 1; an_queue(n, 1); }
            }
            if (p >= 0) amask = kf_sample(t, &base, p, &cur);
        } else if (t->nkf) st->a_name = 0;
        /* transition (animatsiya qilinmayotgan xususiyatlar) */
        if (!st->tr_init) {
            st->tr_init = 1;
            st->to = st->disp = cur;
        } else {
            for (int k = 0; k < 2; k++) {
                int prop = 1 << k, i0 = k ? TV_OP : 0, i1 = k ? TV_OP + 1 : TV_OP;
                int changed = 0;
                for (int q = i0; q < i1; q++)
                    if (fabsf(st->to.v[q] - cur.v[q]) > 1e-4f) changed = 1;
                if ((amask & prop) || !(t->tr_on & prop) || !live) {
                    for (int q = i0; q < i1; q++) st->to.v[q] = st->disp.v[q] = cur.v[q];
                    st->run[k] = 0;
                    continue;
                }
                if (changed) {
                    for (int q = i0; q < i1; q++) { st->from.v[q] = st->disp.v[q]; st->to.v[q] = cur.v[q]; }
                    st->ts[k] = now;
                    st->tdur[k] = t->tr_dur[k];
                    st->tdelay[k] = t->tr_delay[k];
                    st->tease[k] = t->tr_ease[k];
                    st->run[k] = 1;
                }
                if (st->run[k]) {
                    double el = now - st->ts[k] - st->tdelay[k];
                    float u = el <= 0 ? 0 : (float)(el / st->tdur[k]);
                    if (u >= 1) { u = 1; st->run[k] = 0; an_queue(n, 2); }
                    else active = 1;
                    float w = css_ease_eval(&st->tease[k], u);
                    for (int q = i0; q < i1; q++) st->disp.v[q] = st->from.v[q] + (st->to.v[q] - st->from.v[q]) * w;
                    tfv_put(e, &st->disp, prop);
                    continue;
                }
                for (int q = i0; q < i1; q++) st->disp.v[q] = cur.v[q];
            }
        }
        tfv_put(e, &cur, amask);
        st->last = now;
    }
    return active;
}

typedef struct { float ax, ay, bx, by, al; } xf_t;

static const htf_t *tf_of(const hbox_t *T) {
    if (T->off < 0 || T->off >= doc->ntf) return NULL;
    return neff == doc->ntf && an_doc == doc ? &eff[T->off] : &doc->tfs[T->off];
}

/* alohida qatlamga chiziladigan transform: burilish/qiyshayish yoki CSS filter */
static int tf_rotated(const htf_t *t) { return t && (fabsf(t->rot) > 1e-4f || fabsf(t->skx) > 1e-4f || t->filter.n); }

/* Qutini o'z ichiga olgan eng tashqi burilgan (rotate/skew) transform langari, -1 — yo'q. */
static int rot_root(const hbox_t *b) {
    int r = -1, t = b->tf;
    for (int guard = 0; t >= 0 && t < doc->nbox && guard < 128; guard++) {
        if (tf_rotated(tf_of(&doc->box[t]))) r = t;
        t = doc->box[t].tf;
    }
    return r;
}

static void tf_apply(const hbox_t *T, xf_t *m) {
    const htf_t *t = tf_of(T);
    if (!t) return;
    m->al *= t->opacity;
    float ox = T->x + t->oxp * T->w + t->ox, oy = T->y + t->oyp * T->h + t->oy;
    float tx = t->tx + t->txp * T->w, ty = t->ty + t->typ * T->h;
    m->ax *= t->sx;
    m->bx = t->sx * m->bx + ox * (1 - t->sx) + tx;
    m->ay *= t->sy;
    m->by = t->sy * m->by + oy * (1 - t->sy) + ty;
}

/* stop >= 0 — shu transform langarida to'xtaydi (uning o'zi va tashqarisi qo'llanmaydi). */
/* position: sticky — elementning hozirgi vertikal siljishi (sahifa aylantirilishiga qarab) */
static int sticky_dy(int k) {
    if (!doc || k < 0 || k >= doc->nstk) return 0;
    const hsticky_t *st = &doc->stk[k];
    int off = (int)sc.offset, dy = 0;
    if (st->top != HSTK_AUTO) {
        int want = st->top - margin() + off - st->y;
        if (want > 0) {
            dy = want < st->pbot - (st->y + st->h) ? want : st->pbot - (st->y + st->h);
            if (dy < 0) dy = 0;
        }
    }
    if (st->bottom != HSTK_AUTO && dy == 0) {
        int want = html_view_h + margin() - st->bottom + off - st->y - st->h;
        if (want < 0) {
            dy = want > st->ptop - st->y ? want : st->ptop - st->y;
            if (dy > 0) dy = 0;
        }
    }
    return dy;
}

static void box_xf_stop(const hbox_t *b, xf_t *m, int stop) {
    *m = (xf_t){ 1, 1, 0, 0, 1 };
    int c = b->clip, t = b->tf, inner_scroll = 0;
    for (int guard = 0; guard < 128; guard++) {
        if (c >= doc->nbox) c = -1;
        if (t >= doc->nbox) t = -1;
        if (c < 0 && t < 0) break;
        if (stop >= 0 && t == stop && (c < 0 || doc->box[c].tf != t)) break;
        if (c >= 0 && (t < 0 || doc->box[c].tf == t)) {
            const hbox_t *a = &doc->box[c];
            int sx, sy;
            anchor_scroll(a, &sx, &sy);
            m->bx -= (float)sx;
            m->by -= (float)sy;
            if ((a->bw[0] & 12) && a->sticky != b->sticky) inner_scroll = 1; /* sticky aylantiriladigan blok ichida */
            c = a->clip;
            t = a->tf;
        } else {
            const hbox_t *a = &doc->box[t];
            tf_apply(a, m);
            c = a->clip;
            t = a->tf;
        }
    }
    if (b->sticky && stop < 0 && !inner_scroll) m->by += (float)sticky_dy(b->sticky - 1);
}

static void box_xf(const hbox_t *b, xf_t *m) { box_xf_stop(b, m, -1); }

/* Qutining ekrandagi to'rtburchagi. ox/oy — hujjat boshi, fy — fixed qutilar uchun y boshi. */
static float xf_clamp(float v) { return v > 4e7f ? 4e7f : v < -4e7f ? -4e7f : v; }

static rect_t xf_rect(const xf_t *m, const hbox_t *b, int ox, int oy, int fy) {
    float x = xf_clamp(m->ax * b->x + m->bx), y = xf_clamp(m->ay * b->y + m->by);
    float x2 = xf_clamp(x + m->ax * b->w), y2 = xf_clamp(y + m->ay * b->h);
    int X = (int)floorf(x + 0.5f), Y = (int)floorf(y + 0.5f);
    return rect_make(ox + X, (b->fixed ? fy : oy) + Y, (int)floorf(x2 + 0.5f) - X, (int)floorf(y2 + 0.5f) - Y);
}

/* Ekran nuqtasi qutining joylashuv koordinatalarida. 0 — akslantirib bo'lmaydi (masshtab 0). */
static int xf_inv(const xf_t *m, float px, float py, float *qx, float *qy) {
    if (fabsf(m->ax) < 1e-4f || fabsf(m->ay) < 1e-4f) return 0;
    *qx = (px - m->bx) / m->ax;
    *qy = (py - m->by) / m->ay;
    return 1;
}

/* Ekran (hujjat) nuqtasini qutining joylashuv koordinatalariga — burilishlar bilan birga. */
static int box_inv(const hbox_t *b, float px, float py, float *qx, float *qy) {
    xf_t m;
    int R = b->tf >= 0 ? rot_root(b) : -1;
    if (R < 0) {
        box_xf(b, &m);
        return xf_inv(&m, px, py, qx, qy);
    }
    const hbox_t *A = &doc->box[R];
    const htf_t *t = tf_of(A);
    box_xf(A, &m);
    float x, y;
    if (!t || !xf_inv(&m, px, py, &x, &y)) return 0;
    float c = cosf(t->rot), sn = sinf(t->rot), k = tanf(t->skx);
    float a11 = c * t->sx, a12 = (c * k - sn) * t->sy, a21 = sn * t->sx, a22 = (sn * k + c) * t->sy;
    float det = a11 * a22 - a12 * a21;
    if (!(fabsf(det) > 1e-6f)) return 0;
    float o_x = A->x + t->oxp * A->w + t->ox, o_y = A->y + t->oyp * A->h + t->oy;
    float dx = x - o_x - (t->tx + t->txp * A->w), dy = y - o_y - (t->ty + t->typ * A->h);
    x = o_x + (a22 * dx - a12 * dy) / det;
    y = o_y + (-a21 * dx + a11 * dy) / det;
    box_xf_stop(b, &m, R);
    return xf_inv(&m, x, y, qx, qy);
}

/* overflow — qutining kesish to'rtburchagi ekran koordinatalarida (zanjir kesishmasi).
 * ox/oy — hujjat boshlanishi (aylantirish bilan), fy — fixed qutilar uchun y boshi. */
static rect_t box_clip(const hbox_t *b, rect_t pr, int ox, int oy, int fy) {
    rect_t r = pr;
    int c = b->clip;
    for (int guard = 0; c >= 0 && c < doc->nbox && guard < 64; guard++) {
        const hbox_t *a = &doc->box[c];
        xf_t m;
        box_xf(a, &m);
        rect_t ar = xf_rect(&m, a, ox, oy, fy);
        if (!(a->bw[0] & 1)) { ar.x = pr.x; ar.w = pr.w; }
        if (!(a->bw[0] & 2)) { ar.y = pr.y; ar.h = pr.h; }
        r = rect_intersect(r, ar);
        c = a->clip;
    }
    return r;
}

/* Nuqtadagi eng ichki aylantiriladigan blok (doc->box indeksi), yo'q — -1. */
static int scroller_at(rect_t pr, int x, int y) {
    int ox = pr.x + margin(), oy = pr.y + margin() - (int)sc.offset, fy = pr.y + margin();
    int best = -1, best_depth = -1;
    for (int i = 0; i < doc->nbox; i++) {
        const hbox_t *a = &doc->box[i];
        if (a->kind != HB_CLIP || !(a->bw[0] & 12)) continue;
        if (scroll_max_x(a) == 0 && scroll_max_y(a) == 0) continue;
        xf_t m;
        box_xf(a, &m);
        rect_t r = rect_intersect(xf_rect(&m, a, ox, oy, fy), box_clip(a, pr, ox, oy, fy));
        if (!rect_contains(r, x, y)) continue;
        int depth = 0;
        for (int c = a->clip; c >= 0 && c < doc->nbox && depth < 64; c = doc->box[c].clip) depth++;
        if (depth > best_depth) { best = i; best_depth = depth; }
    }
    return best;
}

/* Ichki blokni surish. 0 — chegarada (siljimadi). */
static int iscroll_by(int anchor, int axis, float d) {
    if (anchor < 0 || anchor >= doc->nbox) return 0;
    const hbox_t *a = &doc->box[anchor];
    isc_t *e = isc_find(a->op, 1);
    float *p = axis == 1 ? &e->sx : &e->sy, mx = (float)(axis == 1 ? scroll_max_x(a) : scroll_max_y(a));
    if (*p > mx) *p = mx;
    float old = *p;
    *p += d;
    if (*p < 0) *p = 0;
    if (*p > mx) *p = mx;
    return *p != old;
}

static int js_metrics(int op, double *m) {
    if (!doc) return 0;
    double k = html_css_scale();
    rect_t pr = last_pr;
    int vw = lay_w > 0 ? lay_w : pr.w - 2 * margin();
    if (op < 0) {
        double v[10] = { 0, 0, vw / k, pr.h / k, 0, sc.offset / k, vw / k, doc->height / k, vw / k, pr.h / k };
        for (int i = 0; i < 10; i++) m[i] = round(v[i]);
        return 1;
    }
    /* hujjat koordinatalarida (aylantirishsiz), transform va ichki siljishlar qo'llangan */
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30), found = 0, anchor = -1, fixed = 0;
    for (int i = 0; i < doc->nbox; i++) {
        const hbox_t *b = &doc->box[i];
        if (b->op != op || b->kind == HB_TF) continue;
        if (b->kind == HB_CLIP) { anchor = i; continue; }
        xf_t xm;
        box_xf(b, &xm);
        rect_t r = xf_rect(&xm, b, 0, 0, 0);
        if (!found) fixed = b->fixed;
        found = 1;
        if (r.x < x0) x0 = r.x;
        if (r.y < y0) y0 = r.y;
        if (r.x + r.w > x1) x1 = r.x + r.w;
        if (r.y + r.h > y1) y1 = r.y + r.h;
    }
    if (anchor >= 0) {
        const hbox_t *a = &doc->box[anchor];
        if (!found) {
            xf_t xm;
            box_xf(a, &xm);
            rect_t r = xf_rect(&xm, a, 0, 0, 0);
            x0 = r.x; y0 = r.y; x1 = r.x + r.w; y1 = r.y + r.h;
            fixed = a->fixed;
            found = 1;
        }
        int sx, sy;
        anchor_scroll(a, &sx, &sy);
        m[4] = sx / k; m[5] = sy / k;
        m[6] = (a->off > a->w ? a->off : a->w) / k;
        m[7] = (a->len > a->h ? a->len : a->h) / k;
        m[8] = a->w / k; m[9] = a->h / k;
    }
    if (!found) return 0;
    m[0] = x0 / k;
    m[1] = (y0 - (fixed ? 0 : sc.offset)) / k;
    m[2] = (x1 - x0) / k;
    m[3] = (y1 - y0) / k;
    if (anchor < 0) { m[6] = m[8] = m[2]; m[7] = m[9] = m[3]; }
    for (int i = 0; i < 10; i++) m[i] = round(m[i]);
    return 1;
}

static void js_scroll_to(int op, double left, double top) {
    if (!doc) return;
    double k = html_css_scale();
    if (op < 0) {
        if (!isnan(top)) {
            float max = (float)(doc->height - last_pr.h);
            float v = (float)(top * k);
            if (v > max) v = max;
            sc.offset = v < 0 ? 0 : v;
            sc.velocity = 0;
        }
        return;
    }
    for (int i = 0; i < doc->nbox; i++)
        if (doc->box[i].kind == HB_CLIP && doc->box[i].op == op && (doc->box[i].bw[0] & 12)) {
            isc_t *e = isc_find(op, 1);
            /* chegara chizishda qo'llanadi: mazmun hali qayta joylashtirilmagan bo'lishi mumkin */
            if (!isnan(left)) e->sx = left > 0 ? (float)(left * k) : 0;
            if (!isnan(top)) e->sy = top > 0 ? (float)(top * k) : 0;
            return;
        }
}

static void js_flush(void);
static const uint32_t *js_img_pixels(int i, int *w, int *h, int *nw, int *nh) {
    if (!doc || i < 0 || i >= nimgs || i >= doc->nimgs || imgs[i].state != 2 || !imgs[i].px) return NULL;
    *w = imgs[i].w;
    *h = imgs[i].h;
    *nw = doc->imgs[i].nat_w > 0 ? doc->imgs[i].nat_w : imgs[i].w;
    *nh = doc->imgs[i].nat_h > 0 ? doc->imgs[i].nat_h : imgs[i].h;
    return imgs[i].px;
}

static const bjs_host_t js_host = { js_navigate, js_alert, js_field_get, js_field_set, js_width, js_page_url, js_session_id,
                                    js_metrics, js_scroll_to, js_flush, js_img_pixels };

static void init_field(int i) {
    memset(&flds[i], 0, sizeof(flds[i])); /* te_init eski ls/le ni qayta ishlatadi */
    flds[i].buf = calloc(1, 2048);
    snprintf(flds[i].buf, 2048, "%s", doc->fields[i].value ? doc->fields[i].value : "");
    te_init(&flds[i].te, flds[i].buf, 2048, doc->fields[i].type == HF_TEXTAREA);
    flds[i].te.password = doc->fields[i].type == HF_PASSWORD;
    flds[i].te.placeholder = doc->fields[i].placeholder;
    flds[i].te.size = html_base_size();
}

/* DOM'ni ops'ga yozib, brauzer massivlarini (rasmlar, maydonlar) moslaydi. */
static void js_sync_res(void) {
    if (!doc || !doc->dom) return;
    int synced = 0, grew = 0;
    pthread_mutex_lock(&mu);
    if (doc->dom->dirty) synced = dom_sync(doc);
    if (doc->nimgs > nimgs) {
        img_t *ni = realloc(imgs, sizeof(img_t) * (size_t)doc->nimgs);
        if (ni) {
            memset(ni + nimgs, 0, sizeof(img_t) * (size_t)(doc->nimgs - nimgs));
            for (int i = nimgs; i < doc->nimgs; i++)
                if (i >= MAX_IMGS || doc->imgs[i].canvas || doc->imgs[i].audio) ni[i].state = 3; /* canvas yuklanmaydi */
            imgs = ni;
            nimgs = doc->nimgs;
            grew = 1;
        }
    }
    pthread_mutex_unlock(&mu);
    if (doc->nfields > nflds) {
        fld_t *nf = realloc(flds, sizeof(fld_t) * (size_t)doc->nfields);
        if (nf) {
            flds = nf;
            for (int i = nflds; i < doc->nfields; i++) init_field(i);
            nflds = doc->nfields;
        }
    }
    doc->dom->res_changed = 0;
    if (synced) lay_w = -1;
    if (grew) start_images();
    for (int i = 0; i < nflds; i++) /* JavaScript o'zgartirgan placeholder */
        flds[i].te.placeholder = doc->fields[i].placeholder;
}

static void ensure_layout(rect_t pr);

/* JavaScript o'lcham so'radi: sahifa hozir joylashtiriladi (sinxron reflow). */
static void js_flush(void) {
    if (!doc) return;
    js_sync_res();
    /* hali chizilmagan bo'lsa (birinchi skript) — taxminiy ekran (720x1440 dp dizayn) */
    if (last_pr.w <= 0) last_pr = page_rect(rect_make(0, DP(64), DP(720), DP(1440) - DP(64) - DP(48)));
    ensure_layout(last_pr);
}

static void js_after(void) {
    if (!doc || !doc->dom) return;
    js_sync_res();
    if (js_nav_on) {
        js_nav_on = 0;
        navigate(js_nav, NULL);
    }
}

/* Hodisa yuborish. 1 — sahifa standart amalni bekor qildi yoki boshqa sahifaga o'tdi. */
static int js_event(dnode_t *n, const char *type) {
    if (!bjs_active(doc) || !n) return 0;
    js_nav_on = 0;
    pthread_mutex_lock(&mu);
    int prevented = bjs_dispatch(doc, n, type);
    int nav = js_nav_on;
    pthread_mutex_unlock(&mu);
    js_after();
    return prevented || nav;
}

static void js_field_event(int f, const char *type) {
    if (bjs_active(doc)) js_event(dom_find_res(doc, DOM_RES_FIELD, f), type);
}

/* Nuqta qutining ko'rinadigan (kesilmagan) qismidami. */
static int clip_hit(const hbox_t *b, rect_t pr, int x, int y) {
    if (b->clip < 0) return 1;
    rect_t r = box_clip(b, pr, pr.x + margin(), pr.y + margin() - (int)sc.offset, pr.y + margin());
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/* Bosilgan nuqtadagi eng ichki element. */
static dnode_t *js_target(rect_t pr, int x, int y) {
    if (!doc || !doc->dom) return NULL;
    int px = x - (pr.x + margin()), py0 = y - (pr.y + margin() - (int)sc.offset);
    hbox_t *best = NULL;
    long best_area = 0;
    for (int i = doc->nbox - 1; i >= 0; i--) {
        hbox_t *b = &doc->box[i];
        int py = b->fixed ? y - (pr.y + margin()) : py0;
        if (b->kind == HB_CLIP || b->kind == HB_TF) continue;
        if (best && b->z < best->z) break; /* yuqori qatlamda topildi */
        float qx = (float)px, qy = (float)py;
        if (b->clip >= 0 || b->tf >= 0 || b->sticky) {
            if (!box_inv(b, (float)px, (float)py, &qx, &qy)) continue;
        }
        if (qx < b->x || qx >= b->x + b->w || qy < b->y || qy >= b->y + b->h) continue;
        if (!clip_hit(b, pr, x, y)) continue;
        if (b->kind != HB_RECT) { best = b; break; }
        long a = (long)b->w * b->h;
        if (!best || a < best_area) { best = b; best_area = a; }
    }
    if (!best) return dom_body(doc);
    if (best->field >= 0) {
        dnode_t *n = dom_find_res(doc, DOM_RES_FIELD, best->field);
        if (n) return n;
    }
    if (best->kind == HB_IMG && best->img >= 0 && doc->dom) {
        for (int i = 0; i < doc->dom->nby_op; i++) {
            dnode_t *n = doc->dom->by_op[i];
            if (n && n->type == DN_ELEM && n->a == best->img && (!strcmp(dom_tag_name(n), "IMG") || !strcmp(dom_tag_name(n), "CANVAS"))) return n;
        }
    }
    dnode_t *n = dom_node_at(doc, best->op);
    return n ? n : dom_body(doc);
}

/* Hujjatni joriy qilish: maydonlar va rasmlar shu hujjat uchun qayta tuziladi. */
static void install_doc(hdoc_t *d, const char *fu, int secure, int st) {
    free_images();
    free_fields();
    pthread_mutex_lock(&mu);
    hdoc_t *old = doc;
    doc = d;
    pthread_mutex_unlock(&mu);
    doc_free(old);
    doc_gen++;
    isc_reset();
    snprintf(doc_url, sizeof(doc_url), "%s", fu);
    if (nhist > 0) snprintf(hist[nhist - 1].url, sizeof(hist[nhist - 1].url), "%s", fu);
    doc_secure = secure;
    set_addr_text(fu);
    status_msg[0] = 0;
    if (st >= 400) snprintf(status_msg, sizeof(status_msg), "Server javobi: HTTP %d", st);
    /* maydonlar */
    nflds = doc->nfields;
    flds = calloc((size_t)(nflds ? nflds : 1), sizeof(fld_t));
    for (int i = 0; i < nflds; i++) init_field(i);
    /* rasmlar */
    pthread_mutex_lock(&mu);
    nimgs = doc->nimgs;
    imgs = calloc((size_t)(nimgs ? nimgs : 1), sizeof(img_t));
    for (int i = 0; i < nimgs; i++)
        if (i >= MAX_IMGS || doc->imgs[i].canvas || doc->imgs[i].audio) imgs[i].state = 3;
    pthread_mutex_unlock(&mu);
    lay_w = -1;
    memset(&sc, 0, sizeof(sc));
    sc.offset = nhist > 0 ? hist[nhist - 1].scroll : 0;
    if (doc->nscripts && !doc->js) { /* skriptlar bir marta (varaqqa qaytilganda qayta emas) */
        js_nav_on = 0;
        pthread_mutex_lock(&mu);
        bjs_start(doc, &js_host);
        pthread_mutex_unlock(&mu);
    }
    start_images();
    js_after();
}

/* Forma yuborish */
static void submit_form(int form, int submitter) {
    if (!doc || form < 0 || form >= doc->nforms) return;
    if (bjs_active(doc) && js_event(dom_find_res(doc, DOM_RES_FORM, form), "submit")) return;
    char q[4096] = "";
    int ql = 0;
    for (int i = 0; i < doc->nfields; i++) {
        hfield_t *f = &doc->fields[i];
        if (f->form != form || !f->name || !f->name[0]) continue;
        if ((f->type == HF_SUBMIT || f->type == HF_BUTTON) && i != submitter) continue;
        if (HF_IS_CHECK(f->type) && !f->checked) continue;
        if (f->type == HF_SELECT && f->sel < 0) continue;
        const char *v = f->type == HF_SUBMIT || f->type == HF_BUTTON || f->type == HF_HIDDEN || HF_IS_CHECK(f->type) ||
                                    f->type == HF_SELECT || f->type == HF_RANGE
                            ? f->value : flds[i].buf;
        char en[1600], ev[2400];
        url_encode(f->name, en, sizeof(en));
        url_encode(v ? v : "", ev, sizeof(ev));
        ql += snprintf(q + ql, sizeof(q) - (size_t)ql, "%s%s=%s", ql ? "&" : "", en, ev);
        if (ql >= (int)sizeof(q)) { ql = sizeof(q) - 1; break; }
    }
    hform_t *fm = &doc->forms[form];
    if (fm->post) { navigate(fm->action, q); return; }
    char url[2048];
    int al = (int)strcspn(fm->action, "?#");
    snprintf(url, sizeof(url), "%.*s?%s", al, fm->action, q);
    navigate(url, NULL);
}

static void set_focus(int f);

/* ---------- Varaqlar ---------- */
static void tab_title(int i, char *out, int n) {
    const char *t = "", *u;
    if (i == cur_tab) { t = doc ? doc->title : ""; u = doc_url; }
    else { t = tabs[i].title; u = tabs[i].url; }
    if (t[0]) { snprintf(out, (size_t)n, "%s", t); return; }
    if (!strcmp(u, HOME_URL)) { snprintf(out, (size_t)n, "Yangi varaq"); return; }
    const char *h = strstr(u, "://");
    h = h ? h + 3 : u;
    int l = (int)strlen(h);
    if (l > n - 1) l = n - 1;
    memcpy(out, h, (size_t)l);
    out[l] = 0;
}

/* Joriy varaqni tabs[cur_tab] ga saqlab, global holatni bo'shatadi. */
static void stash_tab(void) {
    tab_t *t = &tabs[cur_tab];
    if (nhist > 0) hist[nhist - 1].scroll = sc.offset;
    pthread_mutex_lock(&mu);
    pg.gen++; /* tugallanmagan yuklash bekor */
    pg.busy = 0;
    pg.done = 0;
    hdoc_t *pd = pg.doc;
    pg.doc = NULL;
    pthread_mutex_unlock(&mu);
    doc_free(pd);
    memcpy(t->hist, hist, sizeof(hist_t) * (size_t)nhist);
    t->nhist = nhist;
    snprintf(t->url, sizeof(t->url), "%s", doc ? doc_url : (nhist > 0 ? hist[nhist - 1].url : HOME_URL));
    snprintf(t->title, sizeof(t->title), "%s", doc ? doc->title : "");
    t->secure = doc_secure;
    free_images();
    free_fields();
    pthread_mutex_lock(&mu);
    t->doc = doc;
    doc = NULL;
    pthread_mutex_unlock(&mu);
    status_msg[0] = 0;
    menu_link = -1;
    set_focus(-1);
}

static void restore_tab(int i) {
    tab_t *t = &tabs[i];
    cur_tab = i;
    memcpy(hist, t->hist, sizeof(hist_t) * (size_t)t->nhist);
    nhist = t->nhist;
    if (t->doc) {
        hdoc_t *d = t->doc;
        t->doc = NULL;
        install_doc(d, t->url, t->secure, 200);
    } else {
        snprintf(doc_url, sizeof(doc_url), "%s", HOME_URL);
        load(nhist > 0 ? hist[nhist - 1].url : HOME_URL, NULL);
    }
}

static void switch_tab(int i) {
    if (i == cur_tab || i < 0 || i >= ntabs) return;
    anim_reset();
    ptr_target = NULL;
    stash_tab();
    restore_tab(i);
}

static void new_tab(const char *url) {
    if (ntabs >= MAX_TABS) { notify_post("Brauzer", "Varaqlar soni 8 tadan oshmaydi"); return; }
    stash_tab();
    tab_t *t = &tabs[ntabs];
    memset(t, 0, sizeof(*t));
    t->sid = next_sid++;
    cur_tab = ntabs++;
    nhist = 0;
    memset(&sc, 0, sizeof(sc));
    navigate(url ? url : HOME_URL, NULL);
}

static void close_tab(int i) {
    if (i < 0 || i >= ntabs) return;
    if (i == cur_tab) {
        stash_tab();
        doc_free(tabs[i].doc);
        ws_drop_session(tabs[i].sid);
        memmove(&tabs[i], &tabs[i + 1], sizeof(tab_t) * (size_t)(ntabs - i - 1));
        ntabs--;
        if (ntabs == 0) { /* oxirgisi yopildi — bo'sh varaq */
            ntabs = 1;
            memset(&tabs[0], 0, sizeof(tabs[0]));
            tabs[0].sid = next_sid++;
            cur_tab = 0;
            nhist = 0;
            navigate(HOME_URL, NULL);
            return;
        }
        restore_tab(i < ntabs ? i : ntabs - 1);
        return;
    }
    doc_free(tabs[i].doc);
    ws_drop_session(tabs[i].sid);
    memmove(&tabs[i], &tabs[i + 1], sizeof(tab_t) * (size_t)(ntabs - i - 1));
    ntabs--;
    if (cur_tab > i) cur_tab--;
}

/* ---------- Chizish ---------- */
static void icon(surface_t *s, rect_t r) {
    float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f, R = r.w * 0.30f, lw = r.w * 0.045f;
    uint32_t w = RGB(255, 255, 255);
    /* globus: aylana, meridian va parallellar (oq chiziqlar) */
    surface_t *t = s;
    for (int k = 0; k < 64; k++) {
        float a0 = k * 6.2831853f / 64, a1 = (k + 1) * 6.2831853f / 64;
        gfx_line(t, cx + R * __builtin_cosf(a0), cy + R * __builtin_sinf(a0), cx + R * __builtin_cosf(a1),
                 cy + R * __builtin_sinf(a1), lw, w);
        gfx_line(t, cx + R * 0.45f * __builtin_cosf(a0), cy + R * __builtin_sinf(a0), cx + R * 0.45f * __builtin_cosf(a1),
                 cy + R * __builtin_sinf(a1), lw, w);
    }
    gfx_line(t, cx - R, cy, cx + R, cy, lw, w);
    gfx_line(t, cx, cy - R, cx, cy + R, lw, w);
    gfx_line(t, cx - R * 0.87f, cy - R * 0.5f, cx + R * 0.87f, cy - R * 0.5f, lw, w);
    gfx_line(t, cx - R * 0.87f, cy + R * 0.5f, cx + R * 0.87f, cy + R * 0.5f, lw, w);
}

static void ensure_layout(rect_t pr) {
    if (!doc) return;
    int w = pr.w - 2 * margin();
    int dirty;
    pthread_mutex_lock(&mu);
    dirty = img_dirty;
    img_dirty = 0;
    img_maxw = w;
    pthread_mutex_unlock(&mu);
    if (w == lay_w && theme.dark == lay_dark && !dirty) return;
    pthread_mutex_lock(&mu); /* nat_w/nat_h ni oqim yozadi */
    html_view_h = pr.h - 2 * margin();
    html_view_margin = margin();
    html_layout(doc, w);
    /* ichki SVG: rang (currentColor) endi ma'lum yoki o'zgargan — qayta chiziladi */
    int restart = 0;
    for (int j = 0; j < doc->nbox; j++) { /* SVG ko'rsatish o'lchamidan kichik chizilgan — qayta */
        const hbox_t *b = &doc->box[j];
        if (b->kind != HB_IMG || b->img < 0 || b->img >= nimgs) continue;
        img_t *im = &imgs[b->img];
        if (!im->svg || im->state != 2 || !im->px || b->w > 4096) continue;
        if (b->w > im->w * 115 / 100 && b->w > im->want_w + 2) {
            im->want_w = b->w;
            free(im->px);
            free(im->disp);
            im->px = im->disp = NULL;
            im->state = 0;
            restart = 1;
        }
    }
    for (int i = 0; i < nimgs && i < doc->nimgs; i++) {
        himg_t *di = &doc->imgs[i];
        if (!di->svg_inline || !di->color) continue;
        if (imgs[i].state == 0) restart = 1;
        else if (imgs[i].state >= 2 && imgs[i].color != di->color) {
            free(imgs[i].px);
            free(imgs[i].disp);
            imgs[i].px = imgs[i].disp = NULL;
            imgs[i].state = 0;
            restart = 1;
        }
    }
    pthread_mutex_unlock(&mu);
    if (restart) start_images();
    lay_w = w;
    lay_dark = theme.dark;
}

/* Rang alfasini k ga ko'paytirish (alfa 0 — rang yo'q, o'zgarmaydi). */
static uint32_t mul_alpha(uint32_t c, float k) {
    uint32_t a = c >> 24;
    if (!a || k >= 1) return c;
    return (c & 0xFFFFFFu) | ((uint32_t)(a * k + 0.5f) << 24);
}

/* <canvas>: piksellar canvas_t da (zichlik bilan), kerak bo'lsa box o'lchamiga moslanadi */
static void draw_canvas(surface_t *s, hbox_t *b, int x, int y, float al) {
    struct canvas *cv = doc->imgs[b->img].cv;
    if (!cv || b->w <= 0 || b->h <= 0) return;
    int cw, ch;
    const uint32_t *px = canvas_pixels(cv, &cw, &ch);
    if (!px) return;
    int ia = (int)(al * 255 + 0.5f);
    if (cw == b->w && ch == b->h) { gfx_blit_alpha(s, x, y, cw, ch, px, cw, ia); return; }
    if ((long long)b->w * b->h > 4096LL * 4096) return;
    img_t *im = b->img < nimgs ? &imgs[b->img] : NULL;
    if (!im) return;
    unsigned g = canvas_gen(cv);
    if (!im->disp || im->dw != b->w || im->dh != b->h || im->cgen != g) {
        free(im->disp);
        im->disp = image_scale(px, cw, ch, b->w, b->h);
        im->dw = b->w;
        im->dh = b->h;
        im->cgen = g;
    }
    if (im->disp) gfx_blit_alpha(s, x, y, b->w, b->h, im->disp, b->w, ia);
}

static void fmt_mmss(double t, char *out, int n) {
    if (!(t == t) || t < 0) { snprintf(out, (size_t)n, "-:--"); return; }
    int s = (int)t;
    if (s >= 3600) snprintf(out, (size_t)n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(out, (size_t)n, "%d:%02d", s / 60, s % 60);
}

/* <audio controls>: tugma, vaqt va jarayon chizig'i */
static void draw_audio(surface_t *s, hbox_t *b, int x, int y, float al) {
    himg_t *im = &doc->imgs[b->img];
    if (b->w <= 0 || b->h <= 0) return;
    int st = im->aid ? baud_state(im->aid) : BA_PAUSED;
    double t = im->aid ? baud_time(im->aid) : 0, d = im->aid ? baud_duration(im->aid) : NAN;
    uint32_t bg = mul_alpha(theme.surface2, al), fg = mul_alpha(theme.text, al), mute = mul_alpha(theme.text2, al);
    int h = b->h, r = h / 2;
    gfx_fill_rrect(s, rect_make(x, y, b->w, h), r, bg);
    float cx = (float)x + r, cy = (float)y + r;
    if (st & BA_ERROR) {
        text_draw_in(s, FONT_REGULAR, h * 3 / 10, rect_make(x + h / 3, y, b->w - h * 2 / 3, h), ALIGN_LEFT, mute, "Ovozni ochib bo'lmadi");
        return;
    }
    gfx_fill_circle(s, cx, cy, h * 0.36f, mul_alpha(theme.accent, al));
    if ((st & BA_LOADING) && !(st & BA_PAUSED)) { /* yuklanmoqda: uch nuqta */
        for (int i = -1; i <= 1; i++) gfx_fill_circle(s, cx + i * h * 0.12f, cy, h * 0.04f, 0xFFFFFFFFu);
    } else ui_media_icon(s, (st & BA_PAUSED) ? 0 : 1, cx, cy, h * 0.16f, 0xFFFFFFFFu);
    char a[16], c[16], txt[40];
    fmt_mmss(t, a, sizeof(a));
    fmt_mmss(d, c, sizeof(c));
    snprintf(txt, sizeof(txt), "%s / %s", a, c);
    int fs = h * 3 / 10;
    int tx = x + h + h / 8;
    text_draw(s, FONT_MEDIUM, fs, tx, y + (h - fs * 5 / 4) / 2, fg, txt);
    int bx = tx + text_width(FONT_MEDIUM, fs, "00:00 / 00:00") + h / 4, bw = x + b->w - r / 2 - bx - h / 6;
    if (bw > h / 2) {
        int bh = h / 10 > 2 ? h / 10 : 2;
        rect_t bar = rect_make(bx, y + (h - bh) / 2, bw, bh);
        gfx_fill_rrect(s, bar, bh / 2, mul_alpha(WITH_ALPHA(theme.text, 60), al));
        double f = d > 0 ? t / d : 0;
        f = f < 0 ? 0 : f > 1 ? 1 : f;
        int fw = (int)(bw * f);
        if (fw > 0) gfx_fill_rrect(s, rect_make(bx, bar.y, fw, bh), bh / 2, fg);
        gfx_fill_circle(s, (float)(bx + fw), y + h / 2.0f, bh * 1.6f, fg);
    }
}

/* boshqaruv panelidagi jarayon chizig'i (qutiga nisbatan x oralig'i) */
static void audio_bar_span(const hbox_t *b, int *x0, int *x1) {
    int h = b->h, r = h / 2, fs = h * 3 / 10;
    int tx = h + h / 8;
    *x0 = tx + text_width(FONT_MEDIUM, fs, "00:00 / 00:00") + h / 4;
    *x1 = b->w - r / 2 - h / 6;
}

static void draw_image(surface_t *s, hbox_t *b, int x, int y, float al) {
    if (doc && b->img >= 0 && b->img < doc->nimgs && doc->imgs[b->img].audio) { draw_audio(s, b, x, y, al); return; }
    if (doc && b->img >= 0 && b->img < doc->nimgs && doc->imgs[b->img].canvas) { draw_canvas(s, b, x, y, al); return; }
    img_t *im = b->img >= 0 && b->img < nimgs ? &imgs[b->img] : NULL;
    if (!im || im->state != 2 || !im->px) {
        gfx_fill_rrect(s, rect_make(x, y, b->w, b->h), DP(8), mul_alpha(theme.surface2, al));
        return;
    }
    if ((long long)b->w * b->h > 4096LL * 4096 || b->w > 16384 || b->h > 16384) { /* masshtab juda katta */
        gfx_fill_rect(s, rect_make(x, y, b->w, b->h), theme.surface2);
        return;
    }
    if (im->dw != b->w || im->dh != b->h || !im->disp) {
        free(im->disp);
        im->disp = (im->w == b->w && im->h == b->h) ? NULL : image_scale(im->px, im->w, im->h, b->w, b->h);
        im->dw = b->w;
        im->dh = b->h;
    }
    int ia = (int)(al * 255 + 0.5f);
    if (im->disp) gfx_blit_alpha(s, x, y, b->w, b->h, im->disp, b->w, ia);
    else gfx_blit_alpha(s, x, y, im->w, im->h, im->px, im->w, ia);
}

/* CSS blok qutisi: fon, chegara (har tomoni alohida), yumaloq burchaklar. */
/* CSS gradientini 256 rangli jadvalga (oddiy alfa, rang oraliqlari chiziqli). */
static void grad_lut(const css_grad_t *g, uint32_t lut[256]) {
    if (g->n < 1 || g->n > CSS_GRAD_STOPS) { memset(lut, 0, 256 * sizeof(uint32_t)); return; }
    for (int i = 0; i < 256; i++) {
        float t = i / 255.0f;
        int k = 0;
        while (k + 1 < g->n && g->off[k + 1] < t) k++;
        uint32_t a = g->col[k], b = g->col[k + 1 < g->n ? k + 1 : k];
        float span = (k + 1 < g->n ? g->off[k + 1] : 1) - g->off[k];
        float u = t <= g->off[0] ? 0 : span > 1e-5f ? (t - g->off[k]) / span : 1;
        if (u < 0) u = 0;
        if (u > 1) u = 1;
        if (t >= g->off[g->n - 1]) { a = b = g->col[g->n - 1]; u = 0; }
        /* shaffof rang bilan aralashishda kulrang chiqmasin — rang qo'shnidan olinadi */
        uint32_t ca = a >> 24, cb = b >> 24;
        uint32_t ra = (a >> 16) & 255, ga = (a >> 8) & 255, ba = a & 255, rb = (b >> 16) & 255, gb = (b >> 8) & 255, bb2 = b & 255;
        if (!ca) { ra = rb; ga = gb; ba = bb2; }
        if (!cb) { rb = ra; gb = ga; bb2 = ba; }
        float w0 = (1 - u) * ca, w1 = u * cb, wt = w0 + w1;
        uint32_t A = (uint32_t)(ca + (cb - (float)ca) * u + 0.5f);
        uint32_t R = wt > 0 ? (uint32_t)((ra * w0 + rb * w1) / wt + 0.5f) : ra;
        uint32_t G = wt > 0 ? (uint32_t)((ga * w0 + gb * w1) / wt + 0.5f) : ga;
        uint32_t B = wt > 0 ? (uint32_t)((ba * w0 + bb2 * w1) / wt + 0.5f) : ba;
        lut[i] = A << 24 | R << 16 | G << 8 | B;
    }
}

static void draw_rect_box(surface_t *s, const hbox_t *b, int x, int y, float al) {
    if (b->w <= 0 || b->h <= 0) return;
    rect_t r = rect_make(x, y, b->w, b->h);
    int rad = b->radius;
    if (rad * 2 > b->w) rad = b->w / 2;
    if (rad * 2 > b->h) rad = b->h / 2;
    int t = b->bw[0], ri = b->bw[1], bo = b->bw[2], l = b->bw[3];
    int uniform = t && t == ri && t == bo && t == l;
    const hdeco_t *dc = b->deco > 0 && b->deco <= doc->ndeco ? &doc->decos[b->deco - 1] : NULL;
    if (dc && (dc->scolor >> 24)) { /* box-shadow */
        rect_t sr = rect_make(x + dc->sx - dc->spread, y + dc->sy - dc->spread, b->w + 2 * dc->spread, b->h + 2 * dc->spread);
        if (sr.w > 0 && sr.h > 0)
            gfx_shadow(s, sr, rad + dc->spread > 0 ? rad + dc->spread : 0, dc->blur > 0 ? dc->blur : 1, mul_alpha(dc->scolor, al));
    }
    if (dc && dc->grad.kind) { /* gradient fon: chegara ichida */
        uint32_t lut[256];
        grad_lut(&dc->grad, lut);
        rect_t in = r;
        int ir = rad;
        if (uniform && rad > 0) {
            gfx_fill_rrect(s, r, rad, b->bcolor);
            in = rect_inset(r, t);
            ir = rad - t > 0 ? rad - t : 0;
        }
        if (dc->grad.kind == 1) {
            float a = dc->grad.angle * (float)M_PI / 180, sx = sinf(a), sy = -cosf(a);
            float len = fabsf(in.w * sx) + fabsf(in.h * sy);
            float cx = in.x + in.w * 0.5f, cy = in.y + in.h * 0.5f;
            gfx_gradient_rrect(s, in, ir, lut, 0, cx - sx * len / 2, cy - sy * len / 2, cx + sx * len / 2, cy + sy * len / 2, al);
        } else {
            float R = sqrtf((float)in.w * in.w + (float)in.h * in.h) * 0.5f; /* farthest-corner */
            gfx_gradient_rrect(s, in, ir, lut, 1, in.x + in.w * 0.5f, in.y + in.h * 0.5f, R, 0, al);
        }
        if (uniform && rad > 0) return;
        if (t) gfx_fill_rect(s, rect_make(x, y, b->w, t), b->bcolor);
        if (bo) gfx_fill_rect(s, rect_make(x, y + b->h - bo, b->w, bo), b->bcolor);
        if (l) gfx_fill_rect(s, rect_make(x, y, l, b->h), b->bcolor);
        if (ri) gfx_fill_rect(s, rect_make(x + b->w - ri, y, ri, b->h), b->bcolor);
        return;
    }
    if (rad > 0 && uniform) {
        if (b->color >> 24) { /* tashqi rang, ichida fon */
            gfx_fill_rrect(s, r, rad, b->bcolor);
            gfx_fill_rrect(s, rect_inset(r, t), rad - t > 0 ? rad - t : 0, b->color);
        } else {
            gfx_stroke_rrect(s, r, rad, t, b->bcolor);
        }
        return;
    }
    if (b->color >> 24) {
        if (rad > 0) gfx_fill_rrect(s, r, rad, b->color);
        else gfx_fill_rect(s, r, b->color);
    }
    if (t) gfx_fill_rect(s, rect_make(x, y, b->w, t), b->bcolor);
    if (bo) gfx_fill_rect(s, rect_make(x, y + b->h - bo, b->w, bo), b->bcolor);
    if (l) gfx_fill_rect(s, rect_make(x, y, l, b->h), b->bcolor);
    if (ri) gfx_fill_rect(s, rect_make(x + b->w - ri, y, ri, b->h), b->bcolor);
}

static rect_t field_inner(rect_t fr) { return rect_make(fr.x + DP(14), fr.y + DP(4), fr.w - DP(28), fr.h - DP(8)); }

static void draw_text_shadow(surface_t *s, const hbox_t *b, const hdeco_t *dc, int x, int y, float al);

/* Bitta qutini chizish. m — joylashuvdan ekranga akslantirish, ident — masshtab 1. */
static void draw_one(surface_t *s, hbox_t *b, const xf_t *mp, int ident, int ox, int oy, int fy, rect_t pr, uint32_t bg) {
    xf_t m = *mp;
    if (m.al < 0.004f) return; /* opacity: 0 */
    rect_t br = xf_rect(&m, b, ox, oy, fy); /* fixed — aylantirilmaydi */
    if (!b->fixed && (br.y + br.h < pr.y || br.y > pr.y + pr.h)) return;
    if (s->clip.w <= 0 || s->clip.h <= 0) return;
    int x = br.x, y = br.y;
    hbox_t scaled;
    if (!ident) { /* transform: scale — o'lchamlar, shrift, chegara va radius */
        if (br.w <= 0 || br.h <= 0) return;
        scaled = *b;
        float k = m.ax < m.ay ? m.ax : m.ay;
        scaled.w = br.w;
        scaled.h = br.h;
        float fs = b->size * m.ay + 0.5f;
        scaled.size = fs > 600 ? 600 : (int)fs; /* juda katta glif — xotira */
        if (b->kind == HB_TEXT && scaled.size < 1) return;
        float rr = b->radius * k + 0.5f;
        scaled.radius = rr > 1e6f ? 1000000 : (int)rr;
        for (int q = 0; q < 4; q++) {
            float fv = b->bw[q] * (q & 1 ? m.ax : m.ay) + 0.5f;
            int v = fv > 255 ? 255 : (int)fv;
            scaled.bw[q] = (uint8_t)(b->bw[q] && v < 1 ? 1 : v > 255 ? 255 : v);
        }
        b = &scaled;
    }
    float al = m.al < 0.996f ? m.al : 1;
    if (al < 1) {
        if (b != &scaled) { scaled = *b; b = &scaled; }
        scaled.color = mul_alpha(scaled.color, al);
        scaled.bg = mul_alpha(scaled.bg, al);
        scaled.bcolor = mul_alpha(scaled.bcolor, al);
        if (b->kind == HB_FIELD && al < 0.4f) return; /* maydonlar shaffof chizilmaydi */
    }
    switch (b->kind) {
    case HB_TEXT:
        if (b->button) gfx_fill_rect(s, rect_make(x - DP(10), y - DP(4), b->w + DP(20), b->h + DP(8)), mul_alpha(theme.surface2, al));
        else if (b->bg >> 24) gfx_fill_rect(s, rect_make(x - DP(3), y - DP(2), b->w + DP(6), b->h + DP(4)), b->bg);
        if (b->deco > 0 && b->deco <= doc->ndeco && (doc->decos[b->deco - 1].scolor >> 24))
            draw_text_shadow(s, b, &doc->decos[b->deco - 1], x, y, al);
        text_draw_n(s, (font_weight_t)b->font, b->size, x, y, b->color, html_text(doc, b), b->len);
        if (b->underline)
            gfx_fill_rect(s, rect_make(x, y + (int)(b->size * 1.12f), b->w, DP(2) > 1 ? DP(2) : 1),
                          WITH_ALPHA(b->color, (int)(110 * al)));
        break;
    case HB_RECT:
        draw_rect_box(s, b, x, y, al);
        break;
    case HB_IMG:
        draw_image(s, b, x, y, al);
        break;
    case HB_FIELD: {
        rect_t fr = rect_make(x, y, b->w, b->h);
        hfield_t *f = &doc->fields[b->field];
        if (f->type == HF_SELECT) {
            gfx_fill_rrect(s, fr, DP(14), pick_field == b->field ? theme.accent : theme.divider);
            gfx_fill_rrect(s, rect_inset(fr, DP(2)), DP(12), ui_pressed(fr) ? theme.surface2 : bg);
            const char *lab = f->sel >= 0 && f->sel < f->nopt ? f->opt_label[f->sel] : "";
            rect_t save = s->clip;
            gfx_set_clip(s, rect_intersect(save, rect_make(fr.x, fr.y, fr.w - DP(44), fr.h)));
            text_draw_in(s, FONT_REGULAR, html_base_size(), rect_make(fr.x + DP(16), fr.y, fr.w - DP(60), fr.h), ALIGN_LEFT,
                         theme.text, lab);
            s->clip = save;
            float cx = fr.x + fr.w - DP(26), cy = fr.y + fr.h * 0.5f, k = fr.h * 0.12f;
            gfx_line(s, cx - k, cy - k * 0.5f, cx, cy + k * 0.5f, DP(3), theme.text2);
            gfx_line(s, cx, cy + k * 0.5f, cx + k, cy - k * 0.5f, DP(3), theme.text2);
            break;
        }
        if (f->type == HF_RANGE) {
            double v = atof(f->value), t = (v - f->rmin) / (f->rmax - f->rmin);
            if (!(t >= 0)) t = 0;
            if (t > 1) t = 1;
            int r = fr.h / 2, th = fr.h / 5 > 2 ? fr.h / 5 : 2;
            int x0 = fr.x + r, x1 = fr.x + fr.w - r, tx = x0 + (int)((x1 - x0) * t);
            int ty = fr.y + (fr.h - th) / 2;
            gfx_fill_rrect(s, rect_make(x0, ty, x1 - x0, th), th / 2, theme.divider);
            gfx_fill_rrect(s, rect_make(x0, ty, tx - x0, th), th / 2, theme.accent);
            gfx_fill_circle(s, tx, fr.y + fr.h / 2.0f, r * 0.95f, rng_field == b->field ? color_mix(theme.accent, RGB(0, 0, 0), 30) : theme.accent);
            gfx_fill_circle(s, tx, fr.y + fr.h / 2.0f, r * 0.45f, RGB(255, 255, 255));
            break;
        }
        if (HF_IS_CHECK(f->type)) {
            int on = f->checked, rad = f->type == HF_RADIO;
            int rr = rad ? fr.w / 2 : fr.w / 5;
            gfx_fill_rrect(s, fr, rr, on ? theme.accent : theme.divider);
            if (!on) gfx_fill_rrect(s, rect_inset(fr, DP(2)), rr - DP(2) > 0 ? rr - DP(2) : 0, bg);
            else if (rad) {
                int d = fr.w * 2 / 5;
                gfx_fill_rrect(s, rect_make(fr.x + (fr.w - d) / 2, fr.y + (fr.h - d) / 2, d, d), d / 2, RGB(255, 255, 255));
            } else {
                float u = fr.w / 22.0f, lw = 2.6f * u;
                gfx_line(s, fr.x + 5.5f * u, fr.y + 11.5f * u, fr.x + 9.5f * u, fr.y + 15.5f * u, lw, RGB(255, 255, 255));
                gfx_line(s, fr.x + 9.5f * u, fr.y + 15.5f * u, fr.x + 16.5f * u, fr.y + 7 * u, lw, RGB(255, 255, 255));
            }
        } else if (f->type == HF_SUBMIT || f->type == HF_BUTTON) {
            uint32_t c = ui_pressed(fr) ? color_mix(theme.accent, RGB(0, 0, 0), 40) : theme.accent;
            gfx_fill_rrect(s, fr, DP(14), c);
            text_draw_in(s, FONT_MEDIUM, html_base_size(), fr, ALIGN_CENTER, RGB(255, 255, 255), f->value);
        } else {
            gfx_fill_rrect(s, fr, DP(14), focus == b->field ? theme.accent : theme.divider);
            gfx_fill_rrect(s, rect_inset(fr, DP(2)), DP(12), bg);
            rect_t save = s->clip;
            te_draw(s, &flds[b->field].te, field_inner(fr));
            s->clip = save;
        }
        break;
    }
    }
}

/* ---------- xiralashtirish va filtrlar ---------- */
/* Gauss ≈ uch marta quti filtri: har birining radiusi sigma'dan (dispersiyalar yig'indisi σ²). */
static int box_r(float sigma) {
    if (!(sigma > 0.3f)) return 0;
    int r = (int)((sqrtf(4 * sigma * sigma + 1) - 1) * 0.5f + 0.5f);
    return r < 1 ? 1 : r > 200 ? 200 : r;
}

/* n kanalli (1 yoki 4 bayt) satrlar bo'yicha quti filtri: src → dst, qadam step (piksel), uzunlik len */
static void blur_line(const uint8_t *src, uint8_t *dst, int len, int step, int ch, int r) {
    int win = 2 * r + 1;
    for (int c = 0; c < ch; c++) {
        int sum = 0;
        for (int i = -r; i <= r; i++) {
            int j = i < 0 ? -1 : i >= len ? -1 : i;
            sum += j >= 0 ? src[(size_t)j * step * ch + c] : 0;
        }
        for (int i = 0; i < len; i++) {
            dst[(size_t)i * step * ch + c] = (uint8_t)((sum + win / 2) / win);
            int out = i - r, in = i + r + 1;
            if (out >= 0) sum -= src[(size_t)out * step * ch + c];
            if (in < len) sum += src[(size_t)in * step * ch + c];
        }
    }
}

/* buf: w×h, ch bayt/piksel (4 — oldindan ko'paytirilgan ARGB). 3 o'tish, ikki yo'nalish. */
static void blur_buf(uint8_t *buf, int w, int h, int ch, float sigma) {
    int r = box_r(sigma);
    if (!r || w <= 0 || h <= 0) return;
    int mx = w > h ? w : h;
    uint8_t *a = malloc((size_t)mx * ch), *b = malloc((size_t)mx * ch);
    if (!a || !b) { free(a); free(b); return; }
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++) {
            uint8_t *row = buf + (size_t)y * w * ch;
            memcpy(a, row, (size_t)w * ch);
            blur_line(a, row, w, 1, ch, r);
        }
        for (int x = 0; x < w; x++) {
            for (int y = 0; y < h; y++) memcpy(a + (size_t)y * ch, buf + ((size_t)y * w + x) * ch, (size_t)ch);
            blur_line(a, b, h, 1, ch, r);
            for (int y = 0; y < h; y++) memcpy(buf + ((size_t)y * w + x) * ch, b + (size_t)y * ch, (size_t)ch);
        }
    }
    free(a);
    free(b);
}

/* 5×5 rang matritsasi: m ← n·m */
static void cm_mul(float m[20], const float n[20]) {
    float r[20];
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 5; j++) {
            float v = j == 4 ? n[i * 5 + 4] : 0;
            for (int k = 0; k < 4; k++) v += n[i * 5 + k] * m[k * 5 + j];
            r[i * 5 + j] = v;
        }
    }
    memcpy(m, r, sizeof(r));
}

static void cm_op(float m[20], int op, float v) {
    float n[20] = { 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0 };
    float a = 1 - v;
    switch (op) {
    case CSS_F_BRIGHT: n[0] = n[6] = n[12] = v; break;
    case CSS_F_CONTRAST: n[0] = n[6] = n[12] = v; n[4] = n[9] = n[14] = 0.5f - 0.5f * v; break;
    case CSS_F_INVERT: n[0] = n[6] = n[12] = 1 - 2 * v; n[4] = n[9] = n[14] = v; break;
    case CSS_F_OPACITY: n[18] = v; break;
    case CSS_F_GRAY: {
        float g[20] = { 0.2126f + 0.7874f * a, 0.7152f - 0.7152f * a, 0.0722f - 0.0722f * a, 0, 0,
                        0.2126f - 0.2126f * a, 0.7152f + 0.2848f * a, 0.0722f - 0.0722f * a, 0, 0,
                        0.2126f - 0.2126f * a, 0.7152f - 0.7152f * a, 0.0722f + 0.9278f * a, 0, 0, 0, 0, 0, 1, 0 };
        memcpy(n, g, sizeof(n));
        break;
    }
    case CSS_F_SEPIA: {
        float g[20] = { 0.393f + 0.607f * a, 0.769f - 0.769f * a, 0.189f - 0.189f * a, 0, 0,
                        0.349f - 0.349f * a, 0.686f + 0.314f * a, 0.168f - 0.168f * a, 0, 0,
                        0.272f - 0.272f * a, 0.534f - 0.534f * a, 0.131f + 0.869f * a, 0, 0, 0, 0, 0, 1, 0 };
        memcpy(n, g, sizeof(n));
        break;
    }
    case CSS_F_SATURATE: {
        float g[20] = { 0.213f + 0.787f * v, 0.715f - 0.715f * v, 0.072f - 0.072f * v, 0, 0,
                        0.213f - 0.213f * v, 0.715f + 0.285f * v, 0.072f - 0.072f * v, 0, 0,
                        0.213f - 0.213f * v, 0.715f - 0.715f * v, 0.072f + 0.928f * v, 0, 0, 0, 0, 0, 1, 0 };
        memcpy(n, g, sizeof(n));
        break;
    }
    case CSS_F_HUE: {
        float c = cosf(v * (float)M_PI / 180), sn = sinf(v * (float)M_PI / 180);
        float g[20] = { 0.213f + c * 0.787f - sn * 0.213f, 0.715f - c * 0.715f - sn * 0.715f, 0.072f - c * 0.072f + sn * 0.928f, 0, 0,
                        0.213f - c * 0.213f + sn * 0.143f, 0.715f + c * 0.285f + sn * 0.140f, 0.072f - c * 0.072f - sn * 0.283f, 0, 0,
                        0.213f - c * 0.213f - sn * 0.787f, 0.715f - c * 0.715f + sn * 0.715f, 0.072f + c * 0.928f + sn * 0.072f, 0, 0,
                        0, 0, 0, 1, 0 };
        memcpy(n, g, sizeof(n));
        break;
    }
    default: return;
    }
    cm_mul(m, n);
}

static void cm_apply(uint32_t *buf, size_t n, const float m[20]) {
    for (size_t i = 0; i < n; i++) {
        uint32_t c = buf[i];
        unsigned a = c >> 24;
        if (!a) continue;
        float ia = 255.0f / a;
        float r = ((c >> 16) & 255) * ia / 255, g = ((c >> 8) & 255) * ia / 255, b = (c & 255) * ia / 255, al = a / 255.0f;
        float o[4];
        for (int k = 0; k < 4; k++) {
            float v = m[k * 5] * r + m[k * 5 + 1] * g + m[k * 5 + 2] * b + m[k * 5 + 3] * al + m[k * 5 + 4];
            o[k] = v < 0 ? 0 : v > 1 ? 1 : v;
        }
        unsigned A = (unsigned)(o[3] * 255 + 0.5f);
        unsigned R = (unsigned)(o[0] * A + 0.5f), G = (unsigned)(o[1] * A + 0.5f), B = (unsigned)(o[2] * A + 0.5f);
        buf[i] = A << 24 | R << 16 | G << 8 | B;
    }
}

static int cm_ident(const float m[20]) {
    static const float id[20] = { 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0 };
    for (int i = 0; i < 20; i++) if (fabsf(m[i] - id[i]) > 1e-5f) return 0;
    return 1;
}

/* drop-shadow: tasvirning shaffofligi xiralashtirilib, siljitilib, rang bilan ostiga qo'yiladi */
static void drop_shadow(uint32_t *buf, int w, int h, const css_shadow_t *sh, float k) {
    uint8_t *m = calloc((size_t)w * h, 1);
    if (!m) return;
    int dx = (int)lroundf(sh->x * k), dy = (int)lroundf(sh->y * k);
    for (int y = 0; y < h; y++) {
        int sy = y - dy;
        if (sy < 0 || sy >= h) continue;
        for (int x = 0; x < w; x++) {
            int sx = x - dx;
            if (sx >= 0 && sx < w) m[(size_t)y * w + x] = (uint8_t)(buf[(size_t)sy * w + sx] >> 24);
        }
    }
    blur_buf(m, w, h, 1, sh->blur * k * 0.5f);
    unsigned ca = sh->color >> 24, cr = (sh->color >> 16) & 255, cg = (sh->color >> 8) & 255, cb = sh->color & 255;
    for (size_t i = 0; i < (size_t)w * h; i++) {
        unsigned sa = m[i] * ca / 255;
        if (!sa) continue;
        uint32_t c = buf[i];
        unsigned a = c >> 24, inv = 255 - a;
        unsigned A = a + sa * inv / 255;
        unsigned R = ((c >> 16) & 255) + cr * sa / 255 * inv / 255;
        unsigned G = ((c >> 8) & 255) + cg * sa / 255 * inv / 255;
        unsigned B = (c & 255) + cb * sa / 255 * inv / 255;
        buf[i] = (A > 255 ? 255 : A) << 24 | (R > 255 ? 255 : R) << 16 | (G > 255 ? 255 : G) << 8 | (B > 255 ? 255 : B);
    }
    free(m);
}

/* CSS filter funksiyalarini ketma-ket qo'llash (buf — oldindan ko'paytirilgan ARGB, k — CSS → piksel) */
static void apply_filter(uint32_t *buf, int w, int h, const css_filter_t *f, float k) {
    float m[20] = { 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0 };
    for (int i = 0; i <= f->n && i <= CSS_MAX_FILTER; i++) {
        int op = i < f->n && i < CSS_MAX_FILTER ? f->op[i] : 0;
        if (op && op != CSS_F_BLUR && op != CSS_F_DROP) { cm_op(m, op, f->v[i]); continue; }
        if (!cm_ident(m)) {
            cm_apply(buf, (size_t)w * h, m);
            static const float id[20] = { 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0 };
            memcpy(m, id, sizeof(m));
        }
        if (op == CSS_F_BLUR) blur_buf((uint8_t *)buf, w, h, 4, f->v[i] * k);
        else if (op == CSS_F_DROP) drop_shadow(buf, w, h, &f->drop, k);
    }
}

/* filtr chegaradan qancha chiqadi (qatlam pikselida) */
static float filter_pad(const css_filter_t *f, float k) {
    float p = 0;
    for (int i = 0; i < f->n && i < CSS_MAX_FILTER; i++) {
        if (f->op[i] == CSS_F_BLUR) p += 3 * f->v[i] * k;
        else if (f->op[i] == CSS_F_DROP)
            p += (fabsf((float)f->drop.x) + fabsf((float)f->drop.y) + 1.5f * f->drop.blur) * k;
    }
    return p > 600 ? 600 : p;
}

/* text-shadow: xira bo'lmasa — oddiy siljitilgan matn, aks holda niqob xiralashtiriladi */
static void draw_text_shadow(surface_t *s, const hbox_t *b, const hdeco_t *dc, int x, int y, float al) {
    uint32_t col = mul_alpha(dc->scolor, al);
    if (!(col >> 24)) return;
    const char *txt = html_text(doc, b);
    if (dc->blur <= 1) {
        text_draw_n(s, (font_weight_t)b->font, b->size, x + dc->sx, y + dc->sy, col, txt, b->len);
        return;
    }
    int pad = dc->blur * 2 + 2;
    int w = b->w + 2 * pad, h = b->h + 2 * pad;
    if (w <= 0 || h <= 0 || (long)w * h > 4000000L) return;
    surface_t *t = surface_create(w, h);
    if (!t) return;
    gfx_clear(t, RGB(0, 0, 0));
    text_draw_n(t, (font_weight_t)b->font, b->size, pad, pad, 0xFFFFFFFFu, txt, b->len);
    uint8_t *m = malloc((size_t)w * h);
    if (m) {
        for (int yy = 0; yy < h; yy++)
            for (int xx = 0; xx < w; xx++) m[(size_t)yy * w + xx] = (uint8_t)((t->px[(size_t)yy * t->stride + xx] >> 8) & 255);
        blur_buf(m, w, h, 1, dc->blur * 0.5f);
        gfx_mask(s, x + dc->sx - pad, y + dc->sy - pad, w, h, m, w, col);
        free(m);
    }
    surface_free(t);
}

/* Burilgan (rotate/skew) qism daraxt: avval o'z koordinatalarida ikki fonga (qora va oq) chiziladi —
 * ulardan har bir pikselning shaffofligi tiklanadi — so'ng teskari affin akslantirish va bilinear
 * namuna bilan ekranga qo'yiladi. Ichki burilishlar (R ichida) burilmasdan chiziladi. */
static void sample_pm(const uint32_t *pm, int W, int H, float u, float v, int *pr, int *pg, int *pb, int *pa) {
    u -= 0.5f; v -= 0.5f;
    int x0 = (int)floorf(u), y0 = (int)floorf(v);
    int fx = (int)((u - x0) * 256), fy = (int)((v - y0) * 256);
    int R = 0, G = 0, B = 0, A = 0;
    for (int q = 0; q < 4; q++) {
        int x = x0 + (q & 1), y = y0 + (q >> 1);
        int wt = ((q & 1) ? fx : 256 - fx) * ((q >> 1) ? fy : 256 - fy);
        if (!wt || x < 0 || y < 0 || x >= W || y >= H) continue;
        uint32_t c = pm[(size_t)y * W + x];
        R += (int)((c >> 16) & 255) * wt; G += (int)((c >> 8) & 255) * wt; B += (int)(c & 255) * wt; A += (int)(c >> 24) * wt;
    }
    *pr = R >> 16; *pg = G >> 16; *pb = B >> 16; *pa = A >> 16;
}

static void draw_rotated(surface_t *s, int Ri, int from, rect_t pr, rect_t page_clip, int ox, int oy, int fy, uint32_t bg) {
    const hbox_t *A = &doc->box[Ri];
    const htf_t *t = tf_of(A);
    if (!t) return;
    xf_t mo;
    box_xf(A, &mo);
    float gal = mo.al * t->opacity;
    if (gal < 0.004f) return;
    float fk = html_css_scale(), fpad = t->filter.n ? filter_pad(&t->filter, fk) : 0;
    /* qism daraxtning o'z (R ichidagi) chegaralari */
    float x0 = A->x - fpad, y0 = A->y - fpad, x1 = A->x + A->w + fpad, y1 = A->y + A->h + fpad;
    for (int j = from; j < doc->nbox; j++) {
        const hbox_t *b = &doc->box[j];
        if (b->kind == HB_CLIP || b->kind == HB_TF || b->tf < 0 || rot_root(b) != Ri) continue;
        xf_t m;
        box_xf_stop(b, &m, Ri);
        float bx = m.ax * b->x + m.bx, by = m.ay * b->y + m.by;
        float bx2 = bx + m.ax * b->w, by2 = by + m.ay * b->h;
        float pad = DP(10) + fpad;
        if (bx - pad < x0) x0 = bx - pad;
        if (by - pad < y0) y0 = by - pad;
        if (bx2 + pad > x1) x1 = bx2 + pad;
        if (by2 + pad > y1) y1 = by2 + pad;
    }
    if (!(x1 > x0 && y1 > y0)) return;
    int X0 = (int)floorf(x0), Y0 = (int)floorf(y0);
    float fw = ceilf(x1) - X0, fh = ceilf(y1) - Y0;
    if (fw > 2048) fw = 2048;
    if (fh > 2048) fh = 2048;
    int W = (int)fw, H = (int)fh;
    if (W < 1 || H < 1 || (long)W * H > 2400000L) return;
    /* oldinga akslantirish: ekran = F·(u, v) + g, (u, v) — sirt pikseli */
    float c = cosf(t->rot), sn = sinf(t->rot), k = tanf(t->skx);
    float a11 = c * t->sx, a12 = (c * k - sn) * t->sy, a21 = sn * t->sx, a22 = (sn * k + c) * t->sy;
    float o_x = A->x + t->oxp * A->w + t->ox, o_y = A->y + t->oyp * A->h + t->oy;
    float t_x = t->tx + t->txp * A->w, t_y = t->ty + t->typ * A->h;
    float F11 = mo.ax * a11, F12 = mo.ax * a12, F21 = mo.ay * a21, F22 = mo.ay * a22;
    /* p = (X0 + u, Y0 + v); q = o + M(p - o) + t; ekran = (ox|fy) + mo.a*q + mo.b */
    float px0 = X0 - o_x, py0 = Y0 - o_y;
    float gx = (float)ox + mo.ax * (o_x + a11 * px0 + a12 * py0 + t_x) + mo.bx;
    float gy = (float)(A->fixed ? fy : oy) + mo.ay * (o_y + a21 * px0 + a22 * py0 + t_y) + mo.by;
    float det = F11 * F22 - F12 * F21;
    if (!(fabsf(det) > 1e-6f) || !isfinite(det) || !isfinite(gx) || !isfinite(gy)) return;
    float cx[4] = { 0, (float)W, 0, (float)W }, cy[4] = { 0, 0, (float)H, (float)H };
    float sx0 = 1e30f, sy0 = 1e30f, sx1 = -1e30f, sy1 = -1e30f;
    for (int q = 0; q < 4; q++) {
        float X = F11 * cx[q] + F12 * cy[q] + gx, Y = F21 * cx[q] + F22 * cy[q] + gy;
        if (X < sx0) sx0 = X;
        if (X > sx1) sx1 = X;
        if (Y < sy0) sy0 = Y;
        if (Y > sy1) sy1 = Y;
    }
    rect_t clip = page_clip;
    if (A->clip >= 0) clip = rect_intersect(clip, box_clip(A, pr, ox, oy, fy));
    if (sx0 < -1e6f || sy0 < -1e6f || sx1 > 1e6f || sy1 > 1e6f) return;
    rect_t dr = rect_intersect(clip, rect_make((int)floorf(sx0), (int)floorf(sy0), (int)ceilf(sx1 - sx0) + 2, (int)ceilf(sy1 - sy0) + 2));
    dr = rect_intersect(dr, rect_make(0, 0, s->w, s->h));
    if (dr.w <= 0 || dr.h <= 0) return;
    surface_t *sa = surface_create(W, H), *sw = surface_create(W, H);
    if (!sa || !sw) { if (sa) surface_free(sa); if (sw) surface_free(sw); return; }
    gfx_clear(sa, RGB(0, 0, 0));
    gfx_clear(sw, RGB(255, 255, 255));
    rect_t lr = rect_make(0, 0, W, H);
    for (int j = from; j < doc->nbox; j++) {
        hbox_t *b = &doc->box[j];
        if (b->kind == HB_CLIP || b->kind == HB_TF || b->tf < 0 || rot_root(b) != Ri) continue;
        xf_t m;
        box_xf_stop(b, &m, Ri);
        int id = m.ax == 1 && m.ay == 1;
        gfx_set_clip(sa, lr);
        draw_one(sa, b, &m, id, -X0, -Y0, -Y0, lr, bg);
        gfx_set_clip(sw, lr);
        draw_one(sw, b, &m, id, -X0, -Y0, -Y0, lr, bg);
    }
    /* qora fonda chizilgan rang = oldindan ko'paytirilgan rang; shaffoflik — oq va qora farqidan */
    uint32_t *pm = malloc(sizeof(uint32_t) * (size_t)W * H);
    if (!pm) { surface_free(sa); surface_free(sw); return; }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint32_t c0 = sa->px[(size_t)y * sa->stride + x], c1 = sw->px[(size_t)y * sw->stride + x];
            int r0 = (c0 >> 16) & 255, g0 = (c0 >> 8) & 255, b0 = c0 & 255;
            int al = 255 - (((int)((c1 >> 16) & 255) - r0) + ((int)((c1 >> 8) & 255) - g0) + ((int)(c1 & 255) - b0)) / 3;
            al = al < 0 ? 0 : al > 255 ? 255 : al;
            if (r0 > al) r0 = al;
            if (g0 > al) g0 = al;
            if (b0 > al) b0 = al;
            pm[(size_t)y * W + x] = (uint32_t)al << 24 | (uint32_t)r0 << 16 | (uint32_t)g0 << 8 | (uint32_t)b0;
        }
    surface_free(sa);
    surface_free(sw);
    sa = sw = NULL;
    if (t->filter.n) apply_filter(pm, W, H, &t->filter, fk);
    float i11 = F22 / det, i12 = -F12 / det, i21 = -F21 / det, i22 = F11 / det;
    int G = (int)(gal * 256 + 0.5f);
    if (G > 256) G = 256;
    for (int y = dr.y; y < dr.y + dr.h; y++) {
        uint32_t *row = s->px + (size_t)y * s->stride;
        float qy = y + 0.5f - gy;
        for (int x = dr.x; x < dr.x + dr.w; x++) {
            float qx = x + 0.5f - gx;
            float u = i11 * qx + i12 * qy, v = i21 * qx + i22 * qy;
            if (u < -1 || v < -1 || u > W + 1 || v > H + 1) continue;
            int r, g, b2, a;
            sample_pm(pm, W, H, u, v, &r, &g, &b2, &a);
            if (!a) continue;
            int ka = a * G >> 8, inv = 255 - ka;
            uint32_t d = row[x];
            int dr_ = (((d >> 16) & 255) * inv + 127) / 255 + (r * G >> 8);
            int dg = (((d >> 8) & 255) * inv + 127) / 255 + (g * G >> 8);
            int db = ((d & 255) * inv + 127) / 255 + (b2 * G >> 8);
            if (dr_ > 255) dr_ = 255;
            if (dg > 255) dg = 255;
            if (db > 255) db = 255;
            row[x] = 0xFF000000u | (uint32_t)dr_ << 16 | (uint32_t)dg << 8 | (uint32_t)db;
        }
    }
    free(pm);
}

static void draw_page(surface_t *s, rect_t pr) {
    uint32_t bg = theme.dark ? RGB(22, 24, 30) : RGB(255, 255, 255);
    if (doc) ensure_layout(pr);
    anim_active = doc && !tab_view ? anim_update() : 0;
    if (doc && doc->bg >> 24) bg = doc->bg; /* body { background } (tungi rejimda faqat to'q ranglar) */
    gfx_fill_rect(s, pr, bg);
    if (!doc) return;
    gfx_set_clip(s, rect_intersect(s->clip, pr));
    int ox = pr.x + margin(), oy = pr.y + margin() - (int)sc.offset;
    int top_ = pr.y - oy, bot = pr.y + pr.h - oy;
    rect_t page_clip = s->clip;
    int cur_clip = -1, cur_tf = -1, cur_stk = 0, ident = 1, fy = pr.y + margin();
    xf_t m = { 1, 1, 0, 0, 1 };
    (void)top_; (void)bot;
    int any_rot = 0, rdone[64], nrdone = 0;
    for (int i = 0; i < doc->ntf && !any_rot; i++)
        any_rot = tf_rotated(neff == doc->ntf && an_doc == doc ? &eff[i] : &doc->tfs[i]);
    for (int i = 0; i < doc->nbox; i++) {
        hbox_t *b = &doc->box[i];
        if (b->kind == HB_CLIP || b->kind == HB_TF) continue;
        if (any_rot && b->tf >= 0) {
            int rr = rot_root(b);
            if (rr >= 0) {
                int seen = 0;
                for (int q = 0; q < nrdone; q++) seen |= rdone[q] == rr;
                if (!seen && nrdone < 64) {
                    rdone[nrdone++] = rr;
                    draw_rotated(s, rr, i, pr, page_clip, ox, oy, fy, bg);
                    cur_clip = cur_tf = -2;
                }
                continue;
            }
        }
        if (b->clip != cur_clip || b->tf != cur_tf || b->sticky != cur_stk) {
            cur_clip = b->clip;
            cur_tf = b->tf;
            cur_stk = b->sticky;
            gfx_set_clip(s, cur_clip < 0 ? page_clip : rect_intersect(page_clip, box_clip(b, pr, ox, oy, fy)));
            m = (xf_t){ 1, 1, 0, 0, 1 };
            if (cur_clip >= 0 || cur_tf >= 0 || cur_stk) box_xf(b, &m);
            ident = m.ax == 1 && m.ay == 1;
        }
        draw_one(s, b, &m, ident, ox, oy, fy, pr, bg);
    }
    gfx_set_clip(s, pr);
    /* aylantirish ko'rsatkichi */
    if (doc->height > pr.h && (sc.dragging || sc.velocity != 0)) {
        int th = pr.h * pr.h / doc->height;
        if (th < DP(60)) th = DP(60);
        int ty = pr.y + (int)((pr.h - th) * (sc.offset / (float)(doc->height - pr.h)));
        gfx_fill_rrect(s, rect_make(pr.x + pr.w - DP(10), ty, DP(6), th), DP(3), RGBA(120, 120, 120, 150));
    }
}

static const struct { const char *name, *url, *letter; uint32_t c1, c2; } shortcuts[] = {
    { "Vikipediya", "https://uz.m.wikipedia.org/", "W", RGB(90, 96, 110), RGB(50, 54, 64) },
    { "Qidiruv", "https://html.duckduckgo.com/html/", "Q", RGB(255, 140, 80), RGB(222, 88, 51) },
    { "Wikipedia", "https://en.m.wikipedia.org/", "W", RGB(120, 130, 150), RGB(70, 76, 90) },
    { "Example", "https://example.com/", "E", RGB(86, 160, 255), RGB(40, 110, 230) },
};
#define NSHORT ((int)(sizeof(shortcuts) / sizeof(shortcuts[0])))

static rect_t shortcut_rect(rect_t pr, int i) {
    int cols = 4, cw = (pr.w - DP(48)) / cols;
    return rect_make(pr.x + DP(24) + (i % cols) * cw, pr.y + DP(340) + (i / cols) * DP(200), cw, DP(190));
}

static rect_t engine_rect(rect_t pr) { return rect_make(pr.x + DP(120), pr.y + DP(580), pr.w - DP(240), DP(72)); }
static rect_t clear_rect(rect_t pr) { return rect_make(pr.x + DP(120), pr.y + DP(672), pr.w - DP(240), DP(72)); }

static void draw_home(surface_t *s, rect_t pr) {
    gfx_fill_rect(s, pr, theme.bg);
    float cx = pr.x + pr.w / 2.0f, cy = pr.y + DP(130);
    app_t tmp = { .c1 = RGB(60, 140, 255), .c2 = RGB(30, 90, 220), .icon = icon };
    ui_app_icon(s, &tmp, rect_make((int)cx - DP(60), (int)cy - DP(60), DP(120), DP(120)));
    text_draw_in(s, FONT_SEMIBOLD, DP(40), rect_make(pr.x, pr.y + DP(210), pr.w, DP(56)), ALIGN_CENTER, theme.text,
                 "Nur Brauzer");
    text_draw_in(s, FONT_REGULAR, DP(24), rect_make(pr.x, pr.y + DP(266), pr.w, DP(40)), ALIGN_CENTER, theme.text2,
                 "Manzil yoki qidiruv soʻzini yozing");
    char eng[96];
    snprintf(eng, sizeof(eng), "Qidiruv tizimi: %s", engines[engine()].name);
    rect_t er = engine_rect(pr);
    gfx_fill_rrect(s, er, er.h / 2, ui_pressed(er) ? theme.surface2 : theme.surface);
    text_draw_in(s, FONT_MEDIUM, DP(24), er, ALIGN_CENTER, theme.accent, eng);
    int nck = cookie_count() + ws_count_origins();
    if (nck > 0) {
        char ct[96];
        snprintf(ct, sizeof(ct), "Sayt maʼlumotlarini tozalash (%d)", nck);
        rect_t cr = clear_rect(pr);
        gfx_fill_rrect(s, cr, cr.h / 2, ui_pressed(cr) ? theme.surface2 : theme.surface);
        text_draw_in(s, FONT_MEDIUM, DP(24), cr, ALIGN_CENTER, theme.danger, ct);
    }
    for (int i = 0; i < NSHORT; i++) {
        rect_t r = shortcut_rect(pr, i);
        app_t a = { .c1 = shortcuts[i].c1, .c2 = shortcuts[i].c2, .icon_text = shortcuts[i].letter };
        int isz = DP(104);
        rect_t ir = rect_make(r.x + (r.w - isz) / 2, r.y + DP(10), isz, isz);
        ui_app_icon(s, &a, ir);
        text_draw_in(s, FONT_REGULAR, DP(23), rect_make(r.x, r.y + DP(126), r.w, DP(40)), ALIGN_CENTER, theme.text,
                     shortcuts[i].name);
    }
}

/* "✕" belgisi (shriftda yo'q) — ikki chiziq */
static void draw_x(surface_t *s, rect_t r, int half, uint32_t c) {
    float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f, lw = DP(3) > 1 ? DP(3) : 1.5f;
    gfx_line(s, cx - half, cy - half, cx + half, cy + half, lw, c);
    gfx_line(s, cx - half, cy + half, cx + half, cy - half, lw, c);
}

/* Varaqlar ro'yxati */
static rect_t tab_card(rect_t pr, int i) {
    return rect_make(pr.x + DP(24), pr.y + DP(96) + i * DP(124), pr.w - DP(48), DP(110));
}
static rect_t tab_close(rect_t card) { return rect_make(card.x + card.w - DP(96), card.y + DP(19), DP(72), DP(72)); }
static rect_t tab_new_btn(rect_t pr) {
    return rect_make(pr.x + DP(24), pr.y + DP(96) + ntabs * DP(124) + DP(12), pr.w - DP(48), DP(88));
}

static void draw_tabs(surface_t *s, rect_t pr) {
    gfx_fill_rect(s, pr, theme.bg);
    char hdr[48];
    snprintf(hdr, sizeof(hdr), "Varaqlar (%d)", ntabs);
    text_draw_in(s, FONT_SEMIBOLD, DP(34), rect_make(pr.x + DP(32), pr.y + DP(20), pr.w, DP(60)), ALIGN_LEFT, theme.text, hdr);
    for (int i = 0; i < ntabs; i++) {
        rect_t r = tab_card(pr, i);
        gfx_fill_rrect(s, r, DP(22), ui_pressed(r) ? theme.surface2 : theme.surface);
        if (i == cur_tab) gfx_stroke_rrect(s, r, DP(22), DP(3), theme.accent);
        char t[160];
        tab_title(i, t, sizeof(t));
        const char *u = i == cur_tab ? doc_url : tabs[i].url;
        if (!strcmp(u, HOME_URL)) u = "";
        const char *h = strstr(u, "://");
        rect_t tr = rect_make(r.x + DP(28), r.y + DP(14), r.w - DP(140), DP(44));
        gfx_set_clip(s, rect_intersect(pr, tr));
        text_draw_in(s, FONT_MEDIUM, DP(27), tr, ALIGN_LEFT, theme.text, t);
        rect_t ur = rect_make(r.x + DP(28), r.y + DP(58), r.w - DP(140), DP(38));
        gfx_set_clip(s, rect_intersect(pr, ur));
        text_draw_in(s, FONT_REGULAR, DP(22), ur, ALIGN_LEFT, theme.text2, h ? h + 3 : u);
        gfx_set_clip(s, pr);
        rect_t cb = tab_close(r);
        if (ui_pressed(cb)) gfx_fill_circle(s, cb.x + cb.w / 2.0f, cb.y + cb.h / 2.0f, cb.w / 2.0f, theme.surface2);
        draw_x(s, cb, DP(14), theme.text2);
    }
    if (ntabs < MAX_TABS) {
        rect_t nb = tab_new_btn(pr);
        gfx_fill_rrect(s, nb, nb.h / 2, ui_pressed(nb) ? color_mix(theme.accent, RGB(0, 0, 0), 40) : theme.accent);
        text_draw_in(s, FONT_MEDIUM, DP(28), nb, ALIGN_CENTER, RGB(255, 255, 255), "+  Yangi varaq");
    }
}

/* Havola menyusi (uzoq bosilganda) */
static rect_t menu_rect(rect_t c) {
    int w = DP(440), h = DP(176);
    int x = menu_x - w / 2, y = menu_y + DP(24);
    if (x < c.x + DP(16)) x = c.x + DP(16);
    if (x + w > c.x + c.w - DP(16)) x = c.x + c.w - DP(16) - w;
    if (y + h > c.y + c.h - DP(16)) y = menu_y - DP(24) - h;
    return rect_make(x, y, w, h);
}
static rect_t menu_item(rect_t m, int i) { return rect_make(m.x, m.y + DP(8) + i * DP(80), m.w, DP(80)); }

static void draw_menu(surface_t *s, rect_t c) {
    if (menu_link < 0 || !doc || menu_link >= doc->nlinks) return;
    rect_t m = menu_rect(c);
    gfx_shadow(s, m, DP(20), DP(24), RGBA(0, 0, 0, 90));
    gfx_fill_rrect(s, m, DP(20), theme.surface);
    static const char *items[2] = { "Yangi varaqda ochish", "Havolani nusxalash" };
    for (int i = 0; i < 2; i++) {
        rect_t it = menu_item(m, i);
        if (ui_pressed(it)) gfx_fill_rect(s, it, theme.surface2);
        text_draw_in(s, FONT_REGULAR, DP(27), rect_make(it.x + DP(28), it.y, it.w - DP(40), it.h), ALIGN_LEFT,
                     theme.text, items[i]);
    }
}

static hbox_t *box_at(rect_t pr, int x, int y);
static rect_t field_rect(rect_t pr, int fi);
static void js_field_event(int f, const char *type);

/* ---------- <select> tanlash oynasi ---------- */
#define PICK_ROW DP(96)
static rect_t pick_rect(rect_t c, int n) {
    int h = DP(130) + n * PICK_ROW, maxh = c.h * 7 / 10;
    if (h > maxh) h = maxh;
    return rect_make(c.x, c.y + c.h - h, c.w, h);
}
static rect_t pick_list(rect_t c, int n) { rect_t r = pick_rect(c, n); return rect_make(r.x, r.y + DP(100), r.w, r.h - DP(110)); }

static void draw_picker(surface_t *s, rect_t c) {
    if (pick_field < 0 || !doc || pick_field >= doc->nfields) return;
    hfield_t *f = &doc->fields[pick_field];
    gfx_fill_rect(s, c, RGBA(0, 0, 0, 110));
    rect_t r = pick_rect(c, f->nopt);
    gfx_fill_rrect(s, rect_make(r.x, r.y, r.w, r.h + DP(40)), DP(36), theme.bg);
    gfx_fill_rrect(s, rect_make(r.x + r.w / 2 - DP(36), r.y + DP(14), DP(72), DP(8)), DP(4), theme.divider);
    text_draw(s, FONT_SEMIBOLD, DP(30), r.x + DP(32), r.y + DP(40), theme.text, f->name && f->name[0] ? f->name : "Tanlang");
    rect_t l = pick_list(c, f->nopt);
    rect_t save = s->clip;
    gfx_set_clip(s, rect_intersect(save, l));
    for (int i = 0; i < f->nopt; i++) {
        rect_t row = rect_make(l.x + DP(16), l.y + i * PICK_ROW - (int)pick_sc.offset, l.w - DP(32), PICK_ROW - DP(6));
        if (row.y + row.h < l.y || row.y > l.y + l.h) continue;
        int on = i == f->sel;
        if (on) gfx_fill_rrect(s, row, DP(20), color_mix(theme.accent, theme.bg, 200));
        else if (ui_pressed(row) && !pick_sc.moved) gfx_fill_rrect(s, row, DP(20), theme.surface2);
        text_draw_in(s, on ? FONT_MEDIUM : FONT_REGULAR, DP(29), rect_make(row.x + DP(24), row.y, row.w - DP(90), row.h),
                     ALIGN_LEFT, on ? theme.accent : theme.text, f->opt_label[i]);
        if (on) {
            float cx = row.x + row.w - DP(44), cy = row.y + row.h * 0.5f;
            gfx_line(s, cx - DP(12), cy, cx - DP(3), cy + DP(9), DP(4), theme.accent);
            gfx_line(s, cx - DP(3), cy + DP(9), cx + DP(14), cy - DP(10), DP(4), theme.accent);
        }
    }
    s->clip = save;
}

static void select_choose(int fi, int i) {
    if (!doc || fi < 0 || fi >= doc->nfields) return;
    hfield_t *f = &doc->fields[fi];
    if (i == f->sel) return;
    html_select_set(f, i);
    if (fi < nflds) te_set(&flds[fi].te, f->value);
    if (doc->dom) doc->dom->dirty = 1;
    int gen = doc_gen;
    js_field_event(fi, "input");
    if (gen != doc_gen || !doc) return;
    js_field_event(fi, "change");
}

static void picker_event(const event_t *ev, rect_t c) {
    if (!doc || pick_field >= doc->nfields) { pick_field = -1; return; }
    hfield_t *f = &doc->fields[pick_field];
    rect_t l = pick_list(c, f->nopt);
    scroll_event(&pick_sc, ev, l);
    if (ev->type != EV_POINTER_UP || pick_sc.moved) return;
    if (!rect_contains(pick_rect(c, f->nopt), ev->x, ev->y)) { pick_field = -1; return; }
    if (!rect_contains(l, ev->x, ev->y)) return;
    int i = (ev->y - l.y + (int)pick_sc.offset) / PICK_ROW;
    if (i < 0 || i >= f->nopt) return;
    int fi = pick_field;
    pick_field = -1;
    select_choose(fi, i);
}

static void open_picker(int fi, rect_t c) {
    if (!doc || fi < 0 || fi >= doc->nfields || doc->fields[fi].nopt <= 0) return;
    pick_field = fi;
    memset(&pick_sc, 0, sizeof(pick_sc));
    hfield_t *f = &doc->fields[fi];
    rect_t l = pick_list(c, f->nopt);
    /* tanlangan variant ko'rinsin */
    if (f->sel >= 0 && (f->sel + 1) * PICK_ROW > l.h) pick_sc.offset = (float)((f->sel + 1) * PICK_ROW - l.h);
}

/* range: x bo'yicha qiymat */
static void range_set_x(rect_t pr, int fi, int x) {
    if (!doc || fi < 0 || fi >= doc->nfields) return;
    hfield_t *f = &doc->fields[fi];
    rect_t fr = field_rect(pr, fi);
    int r = fr.h / 2;
    double t = fr.w - 2 * r > 0 ? (double)(x - fr.x - r) / (fr.w - 2 * r) : 0;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    char *nv = html_range_fmt(f, f->rmin + t * (f->rmax - f->rmin));
    if (!nv) return;
    if (strcmp(nv, f->value)) {
        free(f->value);
        f->value = nv;
        if (fi < nflds) te_set(&flds[fi].te, f->value);
        js_field_event(fi, "input");
    } else free(nv);
}

static void draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    rect_t pr = page_rect(c);
    last_pr = pr;
    if (tab_view) draw_tabs(s, pr);
    else if (!strcmp(doc_url, HOME_URL) && !doc) draw_home(s, pr);
    else draw_page(s, pr);
    gfx_set_clip(s, c);

    if (status_msg[0] && !tab_view) {
        if (!strncmp(status_msg, "Yuklab olindi", 13)) {
            /* yuklab olindi: yashil belgi bilan ixcham karta */
            rect_t m = rect_make(c.x + DP(32), pr.y + DP(40), c.w - DP(64), DP(116));
            gfx_shadow(s, m, DP(24), DP(14), RGBA(0, 0, 0, 40));
            gfx_fill_rrect(s, m, DP(24), theme.surface);
            float cx = m.x + DP(58), cy = m.y + m.h / 2.0f;
            gfx_fill_circle(s, cx, cy, DP(28), RGB(40, 170, 90));
            gfx_line(s, cx, cy - DP(13), cx, cy + DP(9), DP(5), RGB(255, 255, 255));
            gfx_line(s, cx - DP(10), cy, cx, cy + DP(10), DP(5), RGB(255, 255, 255));
            gfx_line(s, cx + DP(10), cy, cx, cy + DP(10), DP(5), RGB(255, 255, 255));
            text_draw(s, FONT_MEDIUM, DP(27), m.x + DP(108), m.y + DP(18), theme.text, "Yuklab olindi");
            text_wrap(s, FONT_REGULAR, DP(24), rect_make(m.x + DP(108), m.y + DP(60), m.w - DP(130), DP(40)), DP(32),
                      theme.text2, status_msg + 15, 1, NULL, NULL);
        } else {
            rect_t m = rect_make(c.x + DP(32), pr.y + DP(40), c.w - DP(64), DP(200));
            gfx_fill_rrect(s, m, DP(24), theme.surface);
            text_wrap(s, FONT_REGULAR, DP(26), rect_inset(m, DP(28)), DP(36), theme.danger, status_msg, 4, NULL, NULL);
        }
    }

    /* Yuqori panel */
    rect_t bar = bar_rect(c);
    gfx_fill_rect(s, bar, theme.bg);
    gfx_fill_rect(s, rect_make(bar.x, bar.y + bar.h - 1, bar.w, 1), theme.divider);
    rect_t bb = back_btn(c);
    int can_back = nhist > 1;
    if (ui_pressed(bb) && can_back) gfx_fill_circle(s, bb.x + bb.w / 2.0f, bb.y + bb.h / 2.0f, bb.w / 2.0f, theme.surface2);
    text_draw_in(s, FONT_MEDIUM, DP(48), rect_make(bb.x, bb.y - DP(4), bb.w, bb.h), ALIGN_CENTER,
                 can_back ? theme.accent : theme.divider, "‹");
    rect_t ar = addr_rect(c);
    gfx_fill_rrect(s, ar, ar.h / 2, theme.surface2);
    rect_t ai = rect_make(ar.x + DP(26), ar.y, ar.w - DP(52), ar.h);
    if (focus != -2 && doc_secure && doc) { /* qulf belgisi */
        int lx = ar.x + DP(22), ly = ar.y + ar.h / 2;
        gfx_fill_rrect(s, rect_make(lx, ly - DP(4), DP(18), DP(14)), DP(3), theme.text2);
        gfx_stroke_rrect(s, rect_make(lx + DP(3), ly - DP(13), DP(12), DP(14)), DP(6), DP(3), theme.text2);
        ai = rect_make(ar.x + DP(52), ar.y, ar.w - DP(74), ar.h);
    }
    addr.size = DP(26);
    te_draw(s, &addr, ai);
    if (!addr.len && focus != -2)
        text_draw_in(s, FONT_REGULAR, DP(26), ai, ALIGN_LEFT, theme.text2, "Qidirish yoki manzil");
    rect_t rb = reload_btn(c);
    pthread_mutex_lock(&mu);
    int busy = pg.busy;
    pthread_mutex_unlock(&mu);
    if (ui_pressed(rb)) gfx_fill_circle(s, rb.x + rb.w / 2.0f, rb.y + rb.h / 2.0f, rb.w / 2.0f, theme.surface2);
    if (busy) draw_x(s, rb, DP(13), theme.accent);
    else text_draw_in(s, FONT_MEDIUM, DP(36), rb, ALIGN_CENTER, theme.accent, "↻");
    rect_t tb = tabs_btn(c); /* varaqlar soni ramkada */
    if (ui_pressed(tb) || tab_view) gfx_fill_circle(s, tb.x + tb.w / 2.0f, tb.y + tb.h / 2.0f, tb.w / 2.0f, theme.surface2);
    rect_t tf = rect_make(tb.x + DP(18), tb.y + DP(18), DP(36), DP(36));
    gfx_stroke_rrect(s, tf, DP(8), DP(3), theme.accent);
    char nt[8];
    snprintf(nt, sizeof(nt), "%d", ntabs);
    text_draw_in(s, FONT_SEMIBOLD, DP(20), tf, ALIGN_CENTER, theme.accent, nt);
    if (busy) { /* noaniq jarayon chizig'i */
        double t = now_s() - load_t0;
        int w = c.w / 3, x = c.x + (int)((c.w + w) * (t * 0.8 - (long)(t * 0.8))) - w;
        gfx_fill_rect(s, rect_make(x, bar.y + bar.h - DP(4), w, DP(4)), theme.accent);
    }
    draw_menu(s, c);
    draw_picker(s, c);
}

/* ---------- Hodisalar ---------- */
static hbox_t *box_at(rect_t pr, int x, int y) {
    if (!doc) return NULL;
    int px = x - (pr.x + margin()), py0 = y - (pr.y + margin() - (int)sc.offset);
    int slop = DP(8);
    for (int i = doc->nbox - 1; i >= 0; i--) {
        hbox_t *b = &doc->box[i];
        if (b->link < 0 && b->field < 0) continue;
        int py = b->fixed ? y - (pr.y + margin()) : py0;
        float fx = (float)px, fy = (float)py;
        if (b->clip >= 0 || b->tf >= 0 || b->sticky) {
            if (!box_inv(b, (float)px, (float)py, &fx, &fy)) continue;
        }
        int qx = (int)floorf(fx), qy = (int)floorf(fy);
        if (qx >= b->x - slop && qx < b->x + b->w + slop && qy >= b->y - slop && qy < b->y + b->h + slop &&
            (b->link >= 0 || b->field >= 0) && clip_hit(b, pr, x, y))
            return b;
    }
    return NULL;
}

/* <audio controls> ustiga bosish: tugma — ijro/pauza, chiziq — o'tkazish */
static int audio_tap(rect_t pr, int x, int y) {
    if (!doc) return 0;
    int px = x - (pr.x + margin()), py0 = y - (pr.y + margin() - (int)sc.offset);
    for (int i = doc->nbox - 1; i >= 0; i--) {
        hbox_t *b = &doc->box[i];
        if (b->kind != HB_IMG || b->img < 0 || b->img >= doc->nimgs || !(doc->imgs[b->img].audio & HA_CONTROLS)) continue;
        int py = b->fixed ? y - (pr.y + margin()) : py0;
        float fx = (float)px, fy = (float)py;
        if ((b->clip >= 0 || b->tf >= 0 || b->sticky) && !box_inv(b, (float)px, (float)py, &fx, &fy)) continue;
        float lx = fx - b->x, ly = fy - b->y;
        if (lx < 0 || lx >= b->w || ly < 0 || ly >= b->h || !clip_hit(b, pr, x, y)) continue;
        himg_t *im = &doc->imgs[b->img];
        int id = baud_for(doc, im);
        if (!id) return 1;
        int x0, x1;
        audio_bar_span(b, &x0, &x1);
        double d = baud_duration(id);
        if (lx >= x0 - b->h / 4 && x1 > x0 && d > 0) {
            double f = (lx - x0) / (double)(x1 - x0);
            baud_seek(id, (f < 0 ? 0 : f > 1 ? 1 : f) * d);
        } else if (baud_state(id) & BA_PAUSED) baud_play(id);
        else baud_pause(id);
        return 1;
    }
    return 0;
}

static rect_t field_rect(rect_t pr, int fi) {
    for (int i = 0; doc && i < doc->nbox; i++)
        if (doc->box[i].kind == HB_FIELD && doc->box[i].field == fi) {
            hbox_t *b = &doc->box[i];
            xf_t m;
            box_xf(b, &m);
            return xf_rect(&m, b, pr.x + margin(), pr.y + margin() - (int)sc.offset, pr.y + margin());
        }
    return rect_make(-10000, -10000, 0, 0);
}

/* :focus / :checked ishlatilgan bo'lsa — uslublar qayta hisoblanadi */
static void state_restyle(void) {
    if (doc && (css_need(doc->css) & CSS_NEED_STATE)) {
        html_restyle(doc);
        lay_w = -1;
    }
}

static void set_focus(int f) {
    if (doc) {
        int ff = f >= 0 && f < nflds ? f : -1;
        if (doc->focus_field != ff) { doc->focus_field = ff; state_restyle(); }
    }
    if (focus == -2 && f != -2) { te_focus(&addr, 0); set_addr_text(doc_url); }
    if (focus >= 0 && focus < nflds && f != focus) te_focus(&flds[focus].te, 0);
    focus = f;
    if (f == -2) {
        te_set(&addr, !strcmp(doc_url, HOME_URL) ? "" : doc_url);
        te_focus(&addr, 1);
        te_select_all(&addr);
    } else if (f >= 0 && f < nflds) {
        te_focus(&flds[f].te, 1);
    }
}

static void apply_zoom(rect_t pr) {
    for (int i = 0; i < nflds; i++) flds[i].te.size = html_base_size();
    lay_w = -1;
    ensure_layout(pr);
    if (doc && doc->height > 0) {
        sc.offset = pinch_anchor * (float)doc->height - (float)(pinch_cy - pr.y);
        if (sc.offset < 0) sc.offset = 0;
    }
}

static void pinch_event(const event_t *ev, rect_t pr) {
    if (!doc) return;
    if (ev->key == PINCH_BEGIN) {
        pinch_on = 1;
        zoom0 = html_zoom;
        pinch_cy = ev->y;
        pinch_anchor = doc->height > 0 ? (sc.offset + (float)(ev->y - pr.y)) / (float)doc->height : 0;
        sc.velocity = 0;
        sc.dragging = 0;
        lp_down = 0;
        return;
    }
    if (!pinch_on) return;
    if (ev->key == PINCH_UPDATE) { /* END masshtab olib kelmaydi — oxirgisi qoladi */
        float z = zoom0 * PINCH_SCALE(ev);
        if (z < 0.5f) z = 0.5f;
        if (z > 3.0f) z = 3.0f;
        html_zoom = z;
    }
    double t = now_s();
    if (ev->key == PINCH_END) {
        pinch_on = 0;
        apply_zoom(pr);
        ui_set_pref("browser_zoom", (int)(html_zoom * 100.0f + 0.5f));
    } else if (t - pinch_relayout_t > 0.08) { /* tez-tez qayta joylamaslik */
        pinch_relayout_t = t;
        apply_zoom(pr);
    }
}

static void event(const event_t *ev, rect_t c) {
    rect_t pr = page_rect(c);
    last_pr = pr;
    if (doc && (lay_w < 0 || !doc->nbox) && !tab_view) ensure_layout(pr); /* JavaScript o'zgartirgan sahifa: qutilar yangilanadi */
    if (ev->type == EV_PINCH) { if (!tab_view && menu_link < 0) pinch_event(ev, pr); return; }
    /* ikkinchi barmoq tushganda bekor qilingan bosish — havola emas */
    if (ev->type == EV_POINTER_UP && ev->key == PTR_CANCEL) {
        lp_down = 0;
        sc.moved = 0;
        sc.dragging = 0;
        return;
    }
    /* Klaviatura: fokusdagi maydonga */
    if (ev->type == EV_TEXT || ev->type == EV_KEY_PRESS || ev->type == EV_PASTE) {
        if (focus == -2) {
            int r = te_event(&addr, ev, addr_rect(c));
            if (r & TE_SUBMIT) submit_address();
        } else if (focus >= 0 && focus < nflds) {
            rect_t fr = field_rect(pr, focus);
            int f = focus;
            int r = te_event(&flds[focus].te, ev, field_inner(fr));
            if (r & TE_CHANGED) js_field_event(f, "input");
            if ((r & TE_SUBMIT) && doc && f < doc->nfields) {
                set_focus(-1);
                js_field_event(f, "change");
                submit_form(doc->fields[f].form, -1);
            }
        } else if (ev->type == EV_KEY_PRESS && doc) {
            /* sahifani klaviatura bilan aylantirish */
            int step = 0;
            if (ev->key == KEY_DOWN) step = DP(80);
            else if (ev->key == KEY_UP) step = -DP(80);
            else if (ev->key == KEY_PAGEDOWN || ev->key == KEY_SPACE) step = pr.h - DP(80);
            else if (ev->key == KEY_PAGEUP) step = -(pr.h - DP(80));
            else if (ev->key == KEY_BACKSPACE) go_back();
            sc.offset += (float)step;
        }
        return;
    }
    /* Havola menyusi */
    if (menu_link >= 0) {
        if (ev->type == EV_POINTER_UP && !menu_armed) { menu_armed = 1; return; }
        if (ev->type == EV_POINTER_UP) {
            rect_t m = menu_rect(c);
            int l = menu_link;
            if (doc && l < doc->nlinks && ui_tapped(ev, menu_item(m, 0))) {
                char u[2048];
                snprintf(u, sizeof(u), "%s", doc->links[l]);
                menu_link = -1;
                new_tab(u);
                notify_post("Brauzer", "Havola yangi varaqda ochildi");
            } else if (doc && l < doc->nlinks && ui_tapped(ev, menu_item(m, 1))) {
                ui_clip_set(doc->links[l], (int)strlen(doc->links[l]));
                notify_post("Brauzer", "Havola nusxalandi");
                menu_link = -1;
            } else if (!rect_contains(m, ev->x, ev->y)) {
                menu_link = -1;
            }
        }
        return;
    }
    if (pick_field >= 0) { picker_event(ev, c); return; }
    if (ui_tapped(ev, tabs_btn(c))) { set_focus(-1); tab_view = !tab_view; return; }
    if (tab_view) {
        if (ev->type != EV_POINTER_UP) return;
        if (ui_tapped(ev, back_btn(c))) { tab_view = 0; return; }
        for (int i = 0; i < ntabs; i++) {
            rect_t r = tab_card(pr, i);
            if (ui_tapped(ev, tab_close(r))) { close_tab(i); return; }
            if (ui_tapped(ev, r)) { switch_tab(i); tab_view = 0; return; }
        }
        if (ntabs < MAX_TABS && ui_tapped(ev, tab_new_btn(pr))) { tab_view = 0; new_tab(NULL); set_focus(-2); }
        return;
    }
    /* Manzil satri */
    if (focus == -2) {
        if (te_event(&addr, ev, addr_rect(c)) & TE_USED) return;
        if (ev->type == EV_POINTER_DOWN && !rect_contains(addr_rect(c), ev->x, ev->y)) set_focus(-1);
    } else if (ev->type == EV_POINTER_UP && ui_tapped(ev, addr_rect(c))) {
        set_focus(-2);
        return;
    }
    if (ui_tapped(ev, back_btn(c))) { set_focus(-1); go_back(); return; }
    if (ui_tapped(ev, reload_btn(c))) {
        pthread_mutex_lock(&mu);
        int busy = pg.busy;
        if (busy) { pg.gen++; pg.busy = 0; }
        pthread_mutex_unlock(&mu);
        if (!busy && strcmp(doc_url, HOME_URL)) {
            if (nhist > 0) hist[nhist - 1].scroll = sc.offset;
            load(doc_url, NULL);
        }
        return;
    }
    if (ev->type != EV_POINTER_UP && rect_contains(bar_rect(c), ptr.start_x, ptr.start_y)) return;
    if (rect_contains(bar_rect(c), ptr.start_x, ptr.start_y)) return;

    /* Fokusdagi maydon (kursor va belgilash) */
    if (focus >= 0 && focus < nflds) {
        rect_t fr = field_rect(pr, focus);
        int f = focus;
        int r = te_event(&flds[focus].te, ev, field_inner(fr));
        if (r & TE_CHANGED) js_field_event(f, "input");
        if (r & TE_USED) return;
        if (ev->type == EV_POINTER_DOWN && !rect_contains(fr, ev->x, ev->y)) set_focus(-1);
    }
    /* Bosh sahifa */
    if (!doc && !strcmp(doc_url, HOME_URL)) {
        for (int i = 0; i < NSHORT; i++)
            if (ui_tapped(ev, shortcut_rect(pr, i))) { navigate(shortcuts[i].url, NULL); return; }
        if (ui_tapped(ev, engine_rect(pr))) ui_set_pref("browser_search", (engine() + 1) % NENGINES);
        else if (cookie_count() + ws_count_origins() > 0 && ui_tapped(ev, clear_rect(pr))) {
            cookie_clear();
            ws_clear_all();
            notify_post("Brauzer", "Cookie va sayt xotirasi oʻchirildi");
        }
        return;
    }
    /* range: barmoq bilan surish (sahifa aylanmaydi) */
    if (rng_field >= 0) {
        if (ev->type == EV_POINTER_MOVE) { range_set_x(pr, rng_field, ev->x); return; }
        if (ev->type == EV_POINTER_UP) {
            int fi = rng_field;
            range_set_x(pr, fi, ev->x);
            rng_field = -1;
            if (doc && fi < doc->nfields) js_field_event(fi, "change");
            sc.moved = 0;
            return;
        }
    }
    if (ev->type == EV_POINTER_DOWN && doc) {
        hbox_t *rb = box_at(pr, ev->x, ev->y);
        if (rb && rb->kind == HB_FIELD && rb->field >= 0 && rb->field < doc->nfields && doc->fields[rb->field].type == HF_RANGE) {
            set_focus(-1);
            rng_field = rb->field;
            range_set_x(pr, rng_field, ev->x);
            return;
        }
    }
    /* JavaScript: pointer/touch/mouse hodisalari. touchstart/touchmove da preventDefault() —
     * sahifa aylanmaydi va click bo'lmaydi (canvas'da chizish uchun). */
    if (doc && bjs_active(doc) && (ev->type == EV_POINTER_DOWN || (ptr_target && (ev->type == EV_POINTER_MOVE || ev->type == EV_POINTER_UP)))) {
        static const char *const nm[3][3] = { { "pointerdown", "touchstart", "mousedown" },
                                              { "pointermove", "touchmove", "mousemove" },
                                              { "pointerup", "touchend", "mouseup" } };
        int kind = ev->type == EV_POINTER_DOWN ? 0 : ev->type == EV_POINTER_MOVE ? 1 : 2;
        if (kind == 0) { ptr_target = js_target(pr, ev->x, ev->y); ptr_block = 0; }
        if (ptr_target) {
            double k = html_css_scale();
            double cx = (ev->x - pr.x - margin()) / k, cy = (ev->y - pr.y - margin()) / k, py = cy + sc.offset / k;
            int gen = doc_gen, block = 0;
            for (int i = 0; i < 3; i++) {
                js_nav_on = 0;
                pthread_mutex_lock(&mu);
                int pv = bjs_dispatch_pt(doc, ptr_target, nm[kind][i], cx, cy, cx, py, kind == 2);
                pthread_mutex_unlock(&mu);
                if (pv && i == 1) block = 1;
                if (gen != doc_gen || !doc) { ptr_target = NULL; return; }
            }
            js_after();
            if (gen != doc_gen || !doc) { ptr_target = NULL; return; }
            if (block && kind < 2) ptr_block = 1;
            if (kind == 2) ptr_target = NULL;
            if (ptr_block) {
                if (kind == 2) { ptr_block = 0; sc.dragging = 0; sc.velocity = 0; sc.moved = 0; lp_down = 0; }
                return;
            }
        }
    }
    /* ichki aylantiriladigan blok (overflow: auto) barmoqni birinchi bo'lib oladi */
    if (ev->type == EV_POINTER_DOWN) {
        idrag.active = 0;
        int a = scroller_at(pr, ev->x, ev->y);
        if (a >= 0) {
            memset(&idrag, 0, sizeof(idrag));
            idrag.active = 1;
            idrag.anchor = a;
            idrag.op = doc->box[a].op;
            idrag.sx0 = idrag.lx = ev->x;
            idrag.sy0 = idrag.ly = ev->y;
            idrag.lt = now_s();
            ifl_op = -1;
        }
    } else if (ev->type == EV_POINTER_MOVE && idrag.active && idrag.axis >= 0 && idrag.anchor < doc->nbox) {
        if (idrag.axis == 0) {
            int ddx = ev->x - idrag.sx0, ddy = ev->y - idrag.sy0;
            if (abs(ddx) > DP(12) || abs(ddy) > DP(12)) {
                const hbox_t *a = &doc->box[idrag.anchor];
                int ay = abs(ddy) >= abs(ddx);
                int can = ay ? (a->bw[0] & 8) && scroll_max_y(a) > 0 : (a->bw[0] & 4) && scroll_max_x(a) > 0;
                int sx, sy;
                anchor_scroll(a, &sx, &sy);
                /* chegarada bo'lsa sahifa aylanadi (zanjir) */
                if (can && ay) can = ddy < 0 ? sy < scroll_max_y(a) : sy > 0;
                if (can && !ay) can = ddx < 0 ? sx < scroll_max_x(a) : sx > 0;
                idrag.axis = can ? (ay ? 2 : 1) : -1;
                idrag.lx = idrag.sx0;
                idrag.ly = idrag.sy0;
            }
        }
        if (idrag.axis > 0) {
            float d = idrag.axis == 1 ? (float)(idrag.lx - ev->x) : (float)(idrag.ly - ev->y);
            iscroll_by(idrag.anchor, idrag.axis, d);
            double t = now_s(), dt = t - idrag.lt;
            if (dt > 0) idrag.v = 0.6f * idrag.v + 0.4f * (float)(d / dt);
            idrag.lt = t;
            idrag.lx = ev->x;
            idrag.ly = ev->y;
            lp_moved = 1;
            return;
        }
    } else if (ev->type == EV_POINTER_UP && idrag.active) {
        if (idrag.axis > 0 && now_s() - idrag.lt < 0.1) { ifl_op = idrag.op; ifl_axis = idrag.axis; ifl_v = idrag.v; }
        if (idrag.axis > 0) lp_moved = 1;
        idrag.active = 0;
    }
    scroll_event(&sc, ev, pr);
    if (ev->type == EV_POINTER_DOWN) {
        lp_down = 1; lp_moved = 0; lp_done = 0; lp_x = ev->x; lp_y = ev->y; lp_t = now_s();
    } else if (ev->type == EV_POINTER_MOVE) {
        if (abs(ev->x - lp_x) > DP(16) || abs(ev->y - lp_y) > DP(16)) lp_moved = 1;
    } else if (ev->type == EV_POINTER_UP) {
        lp_down = 0;
        if (sc.moved || lp_moved || lp_done) return;
        if (audio_tap(pr, ev->x, ev->y)) return;
        hbox_t *b = box_at(pr, ev->x, ev->y);
        /* checkbox/radio: holat click'dan oldin o'zgaradi, preventDefault bo'lsa qaytariladi */
        int ck = b && (b->kind == HB_FIELD || b->kind == HB_TEXT) && b->field >= 0 && b->field < doc->nfields &&
                 HF_IS_CHECK(doc->fields[b->field].type) ? b->field : -1;
        int ck_prev = 0, ck_other = -1;
        if (ck >= 0) {
            hfield_t *f = &doc->fields[ck];
            ck_prev = f->checked;
            if (f->type == HF_RADIO) {
                if (f->name)
                    for (int i = 0; i < doc->nfields; i++) {
                        hfield_t *g = &doc->fields[i];
                        if (i != ck && g->type == HF_RADIO && g->checked && g->form == f->form && g->name && !strcmp(g->name, f->name)) {
                            ck_other = i;
                            g->checked = 0;
                        }
                    }
                f->checked = 1;
            } else f->checked = !f->checked;
            if (doc->dom) doc->dom->dirty = 1;
            state_restyle();
        }
        if (bjs_active(doc)) {
            /* JavaScript: click hodisasi; qutilar sinxronlashdan keyin eskiradi — qayta topiladi */
            int gen = doc_gen;
            if (js_event(js_target(pr, ev->x, ev->y), "click")) {
                if (ck >= 0 && gen == doc_gen && doc && ck < doc->nfields) {
                    doc->fields[ck].checked = ck_prev;
                    if (ck_other >= 0 && ck_other < doc->nfields) doc->fields[ck_other].checked = 1;
                    if (doc->dom) doc->dom->dirty = 1;
                    state_restyle();
                }
                return;
            }
            if (gen != doc_gen || !doc) return;
            if (ck >= 0 && ck < doc->nfields && doc->fields[ck].checked != ck_prev) {
                js_event(dom_find_res(doc, DOM_RES_FIELD, ck), "input");
                if (gen != doc_gen || !doc) return;
                js_event(dom_find_res(doc, DOM_RES_FIELD, ck), "change");
                if (gen != doc_gen || !doc) return;
            }
            if (doc->nbox == 0) ensure_layout(pr);
            b = box_at(pr, ev->x, ev->y);
        }
        if (!b) return;
        if (b->kind == HB_FIELD || (b->field >= 0 && b->kind == HB_TEXT)) {
            hfield_t *f = &doc->fields[b->field];
            if (f->type == HF_SUBMIT) { set_focus(-1); submit_form(f->form, b->field); }
            else if (f->type == HF_BUTTON || HF_IS_CHECK(f->type) || f->type == HF_RANGE) { set_focus(-1); }
            else if (f->type == HF_SELECT) { set_focus(-1); open_picker(b->field, c); }
            else {
                set_focus(b->field);
                rect_t fr = field_rect(pr, b->field);
                event_t d = *ev;
                d.type = EV_POINTER_DOWN;
                te_event(&flds[b->field].te, &d, field_inner(fr));
                te_event(&flds[b->field].te, ev, field_inner(fr));
            }
            return;
        }
        if (b->link >= 0) {
            set_focus(-1);
            navigate(doc->links[b->link], NULL);
        }
    }
}

/* ---------- Sahifa ovozlari: hodisalar va media kartochka ---------- */
static unsigned char *audio_fetch(const char *url, size_t *len, size_t max) {
    if (!strncasecmp(url, "data:", 5)) return data_url(url, len);
    if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) return NULL;
    http_req_t rq = { .accept = "audio/*,*/*;q=0.5", .cookies = 1 };
    unsigned char *data = NULL;
    char err[96];
    int st = http_request(url, &rq, &data, len, max, 30000, err, sizeof(err), NULL);
    if (st == 200 && data) return data;
    free(data);
    return NULL;
}

static void audio_media(void) {
    static int last_state = -1, last_id = -1;
    static double last_pub;
    int id = baud_last(NULL);
    int bs = id ? baud_state(id) : 0;
    int st = !id ? MEDIA_NONE : (bs & BA_PAUSED) ? MEDIA_PAUSED : MEDIA_PLAYING;
    double t = now_s();
    if (st == last_state && id == last_id && !(st == MEDIA_PLAYING && t - last_pub > 1.0)) return;
    last_state = st;
    last_id = id;
    last_pub = t;
    if (st == MEDIA_NONE) { ui_media_publish("", "", MEDIA_NONE, 0); return; }
    char title[96], artist[96];
    const char *u = baud_url(id);
    if (!strncasecmp(u, "data:", 5)) snprintf(title, sizeof(title), "%.90s", doc && doc->title[0] ? doc->title : "Sahifa ovozi");
    else {
        const char *q = u + strcspn(u, "?#"), *nm = q;
        while (nm > u && nm[-1] != '/') nm--;
        int n = (int)(q - nm);
        if (n <= 0) snprintf(title, sizeof(title), "%.90s", doc && doc->title[0] ? doc->title : "Sahifa ovozi");
        else { /* %20 kabi kodlar ochiladi */
            int k = 0;
            for (int i = 0; i < n && k < (int)sizeof(title) - 1; i++) {
                if (nm[i] == '%' && i + 2 < n && isxdigit((unsigned char)nm[i + 1]) && isxdigit((unsigned char)nm[i + 2])) {
                    char hx[3] = { nm[i + 1], nm[i + 2], 0 };
                    title[k++] = (char)strtol(hx, NULL, 16);
                    i += 2;
                } else title[k++] = nm[i];
            }
            title[k] = 0;
            char *dot = strrchr(title, '.');
            if (dot && dot > title && strlen(dot) <= 5) *dot = 0; /* "Tong.mp3" → "Tong" */
        }
    }
    const char *h = strstr(doc_url, "://");
    h = h ? h + 3 : doc_url;
    snprintf(artist, sizeof(artist), "%.*s", (int)strcspn(h, "/:?#"), h);
    double d = baud_duration(id), tm = baud_time(id);
    int pm = d > 0 ? (int)(tm / d * 1000) : 0;
    ui_media_publish(title, artist[0] ? artist : "Brauzer", st, pm < 0 ? 0 : pm > 1000 ? 1000 : pm);
}

static void audio_media_cmd(int cmd) {
    int id = baud_last(NULL);
    if (cmd == MEDIA_CMD_TOGGLE) baud_toggle(NULL);
    else if (id && cmd == MEDIA_CMD_NEXT) baud_seek(id, baud_time(id) + 15);
    else if (id && cmd == MEDIA_CMD_PREV) baud_seek(id, baud_time(id) > 3 ? 0 : baud_time(id) - 15);
    audio_media();
}

static int dispatch_audio_events(dnode_t *n, int id) {
    int ev = baud_take_events(id);
    if (!ev) return 0;
    if (n && bjs_active(doc)) {
        int gen = doc_gen;
        for (int k = 0; k < BE_COUNT; k++)
            if (ev & (1 << k)) {
                js_event(n, baud_event_names[k]);
                if (gen != doc_gen || !doc) return -1; /* sahifa almashdi */
            }
    }
    return 1;
}

static int audio_tick(void) {
    int r = 0;
    if (doc) {
        for (int i = 0; i < doc->nimgs; i++)
            if (doc->imgs[i].audio) baud_for(doc, &doc->imgs[i]);
    }
    baud_poll();
    if (doc && doc->dom) {
        for (dnode_t *n = doc->dom->all; n; n = n->all_next) {
            if (n->type != DN_ELEM || n->tag != T_AUDIO || n->a < 0 || n->a >= doc->nimgs || !doc->imgs[n->a].aid) continue;
            int k = dispatch_audio_events(n, doc->imgs[n->a].aid);
            if (k < 0) return 1;
            r |= k;
        }
    } else if (doc) {
        for (int i = 0; i < doc->nimgs; i++)
            if (doc->imgs[i].aid) r |= dispatch_audio_events(NULL, doc->imgs[i].aid);
    }
    audio_media();
    return r;
}

static int tick(void) {
    int r = 0;
    r |= audio_tick();
    if (pick_field >= 0 && doc && pick_field < doc->nfields) r |= scroll_tick(&pick_sc, doc->fields[pick_field].nopt * PICK_ROW + DP(20));
    pthread_mutex_lock(&mu);
    int done = pg.done, busy = pg.busy, dirty = img_dirty;
    pthread_mutex_unlock(&mu);
    if (done) { adopt_page(); r = 1; }
    if (bjs_active(doc) && !tab_view) {
        pthread_mutex_lock(&mu);
        int ran = bjs_tick(doc);
        pthread_mutex_unlock(&mu);
        if (ran) { js_after(); r = 1; }
    }
    if (busy || dirty || anim_active) r = 1;
    if (nanq && !tab_view) {
        int k = nanq;
        __typeof__(anq[0]) q[32];
        memcpy(q, anq, sizeof(q[0]) * (size_t)k);
        nanq = 0;
        for (int i = 0; i < k; i++) js_event(q[i].n, an_evname[q[i].type]);
        r = 1;
    }
    if (focus == -2) r |= te_tick(&addr);
    else if (focus >= 0 && focus < nflds) r |= te_tick(&flds[focus].te);
    /* havolada uzoq bosish — manzilni nusxalash */
    if (lp_down && !lp_moved && !lp_done && !sc.moved && now_s() - lp_t > 0.6 && doc) {
        lp_done = 1;
        hbox_t *b = box_at(last_pr, lp_x, lp_y);
        if (b && b->link >= 0 && !tab_view) {
            menu_link = b->link;
            menu_armed = 0;
            menu_x = lp_x;
            menu_y = lp_y;
        }
        r = 1;
    }
    if (doc) r |= scroll_tick(&sc, doc->height);
    if (doc && ifl_op >= 0) { /* ichki blok inertsiyasi */
        static double lt;
        double t = now_s(), dt = t - lt;
        if (dt > 0.05) dt = 0.016;
        lt = t;
        int a = -1;
        for (int i = 0; i < doc->nbox; i++)
            if (doc->box[i].kind == HB_CLIP && doc->box[i].op == ifl_op) { a = i; break; }
        if (a < 0 || !iscroll_by(a, ifl_axis, ifl_v * (float)dt)) ifl_op = -1;
        ifl_v *= 0.94f;
        if (ifl_v > -20 && ifl_v < 20) ifl_op = -1;
        r = 1;
    }
    return r;
}

static int wants_keyboard(void) { return focus != -1; }

static void open_app(void) {
    static int inited;
    if (!inited) {
        inited = 1;
        /* rekursiv: JavaScript (mu ostida) o'lcham so'rasa, sinxron joylashtirish ham mu'ni oladi */
        pthread_mutexattr_t ma;
        pthread_mutexattr_init(&ma);
        pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&mu, &ma);
        pthread_mutexattr_destroy(&ma);
        te_init(&addr, addr_buf, sizeof(addr_buf), 0);
        baud_init(audio_fetch);
        char ck[512];
        app_data_path("browser", ck, sizeof(ck), "cookies.txt");
        cookie_init(ck);
        app_data_path("browser", ck, sizeof(ck), "storage");
        ws_init(ck);
        tabs[0].sid = next_sid++;
        addr.size = DP(26);
        snprintf(doc_url, sizeof(doc_url), "%s", HOME_URL);
        nhist = 1;
        int zp = prefs_get_int("browser_zoom", 100);
        if (zp >= 50 && zp <= 300) html_zoom = (float)zp / 100.0f;
        snprintf(hist[0].url, sizeof(hist[0].url), "%s", HOME_URL);
        const char *start = getenv("NUR_BROWSER_URL"); /* test uchun */
        if (start && *start) navigate(start, NULL);
    }
}

const app_t app_browser = {
    .id = "browser", .title = "Brauzer",
    .c1 = RGB(60, 140, 255), .c2 = RGB(30, 90, 220),
    .icon = icon, .open = open_app, .draw = draw, .event = event, .tick = tick,
    .wants_keyboard = wants_keyboard,
    .perms = PERM_INTERNET | PERM_STORAGE,
    .audio = baud_fill, .media = audio_media_cmd,
};
