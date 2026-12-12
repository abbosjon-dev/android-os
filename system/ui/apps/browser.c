/* Nur OS — Brauzer: o'zimizning HTML dvijogi (system/ui/html.c) asosida.
 *
 * HTML va matnni ko'rsatadi, havolalar, rasmlar (PNG/JPEG/GIF), formalar (GET/POST),
 * orqaga qaytish va qidiruv. JavaScript va CSS bajarilmaydi — sahifalar "o'qish rejimi"
 * ko'rinishida chiqadi. Ilova sandbox ichida, faqat Internet ruxsati bilan ishlaydi.
 */
#include <linux/input-event-codes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "../html.h"
#include "../image.h"
#include "../net.h"
#include "../notify.h"
#include "../prefs.h"
#include "../textedit.h"
#include "../ui.h"

#define HOME_URL   "about:home"
#define MAX_HIST   64
#define MAX_PAGE   (4u << 20)
#define MAX_IMGS   80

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

/* Rasmlar (joriy hujjat uchun, doc->imgs bilan parallel) */
typedef struct {
    int state;          /* 0 — kutilmoqda, 1 — yuklanmoqda, 2 — tayyor, 3 — xato */
    uint32_t *px;       /* manba (kichraytirilgan) */
    int w, h;
    uint32_t *disp;     /* ko'rsatish o'lchamida */
    int dw, dh;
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

/* Uzoq bosish (havolani nusxalash) */
static int lp_down, lp_moved, lp_done, lp_x, lp_y;
static double lp_t;

/* ---------- Yordamchilar ---------- */
static rect_t bar_rect(rect_t c) { return rect_make(c.x, c.y, c.w, DP(112)); }
static rect_t back_btn(rect_t c) { return rect_make(c.x + DP(16), c.y + DP(20), DP(72), DP(72)); }
static rect_t reload_btn(rect_t c) { return rect_make(c.x + c.w - DP(88), c.y + DP(20), DP(72), DP(72)); }
static rect_t addr_rect(rect_t c) { return rect_make(c.x + DP(100), c.y + DP(20), c.w - DP(200), DP(72)); }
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

static void free_fields(void) {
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
static void *img_worker(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&mu);
        int idx = -1, gen = img_gen;
        char url[2048] = "";
        for (int i = 0; i < nimgs && i < MAX_IMGS && doc; i++)
            if (imgs[i].state == 0 && i < doc->nimgs) {
                idx = i;
                imgs[i].state = 1;
                snprintf(url, sizeof(url), "%s", doc->imgs[i].url);
                break;
            }
        int maxw = img_maxw;
        if (idx < 0) { img_thread_on = 0; pthread_mutex_unlock(&mu); return NULL; }
        pthread_mutex_unlock(&mu);

        unsigned char *data = NULL;
        size_t len = 0;
        char err[96];
        int st = -1, w = 0, h = 0, ow = 0, oh = 0;
        uint32_t *px = NULL;
        if (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8))
            st = http_fetch(url, &data, &len, 3u << 20, 15000, err, sizeof(err), NULL);
        if (st == 200 && data) px = image_decode(data, len, maxw, 2000000, &w, &h, &ow, &oh);
        free(data);

        pthread_mutex_lock(&mu);
        if (gen == img_gen && idx < nimgs) {
            imgs[idx].state = px ? 2 : 3;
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

/* ---------- Sahifa yuklovchi oqim ---------- */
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
    http_req_t rq = { .accept = "text/html,application/xhtml+xml,text/plain;q=0.9,*/*;q=0.5" };
    if (post) { rq.method = "POST"; rq.body = post; rq.body_len = strlen(post); }
    int st = http_request(url, &rq, &data, &len, MAX_PAGE, 20000, err, sizeof(err), &info);
    hdoc_t *d = NULL;
    if (st > 0 && data) {
        const char *ct = info.content_type;
        const char *fu = info.final_url[0] ? info.final_url : url;
        if (!ct[0] || strcasestr(ct, "html") || strcasestr(ct, "xml")) d = html_parse((char *)data, (int)len, fu, ct);
        else if (strcasestr(ct, "text/")) d = html_plain((char *)data, (int)len, fu);
        else if (strcasestr(ct, "image/")) {
            char h[2300];
            snprintf(h, sizeof(h), "<img src=\"%s\">", fu);
            d = html_parse(h, (int)strlen(h), fu, NULL);
        } else {
            snprintf(err, sizeof(err), "Bu fayl turini ochib boʻlmaydi (%.60s)", ct);
            st = -20;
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
        if (http_fetch(d->css_urls[i], &css, &cl, 1u << 20, 8000, cerr, sizeof(cerr), NULL) > 0 && css)
            html_add_css(d, (const char *)css, (int)cl);
        free(css);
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
    html_free(d);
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
        html_free(doc);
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

/* Yuklangan sahifani qabul qilish */
static void adopt_page(void) {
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
    free_images();
    free_fields();
    html_free(doc);
    doc = d;
    doc_gen++;
    snprintf(doc_url, sizeof(doc_url), "%s", fu);
    if (nhist > 0) snprintf(hist[nhist - 1].url, sizeof(hist[nhist - 1].url), "%s", fu);
    doc_secure = secure;
    set_addr_text(fu);
    status_msg[0] = 0;
    if (st >= 400) snprintf(status_msg, sizeof(status_msg), "Server javobi: HTTP %d", st);
    /* maydonlar */
    nflds = doc->nfields;
    flds = calloc((size_t)(nflds ? nflds : 1), sizeof(fld_t));
    for (int i = 0; i < nflds; i++) {
        flds[i].buf = calloc(1, 2048);
        snprintf(flds[i].buf, 2048, "%s", doc->fields[i].value ? doc->fields[i].value : "");
        te_init(&flds[i].te, flds[i].buf, 2048, doc->fields[i].type == HF_TEXTAREA);
        flds[i].te.password = doc->fields[i].type == HF_PASSWORD;
        flds[i].te.placeholder = doc->fields[i].placeholder;
        flds[i].te.size = html_base_size();
    }
    /* rasmlar */
    pthread_mutex_lock(&mu);
    nimgs = doc->nimgs;
    imgs = calloc((size_t)(nimgs ? nimgs : 1), sizeof(img_t));
    for (int i = MAX_IMGS; i < nimgs; i++) imgs[i].state = 3;
    pthread_mutex_unlock(&mu);
    lay_w = -1;
    memset(&sc, 0, sizeof(sc));
    sc.offset = nhist > 0 ? hist[nhist - 1].scroll : 0;
    start_images();
}

/* Forma yuborish */
static void submit_form(int form, int submitter) {
    if (!doc || form < 0 || form >= doc->nforms) return;
    char q[4096] = "";
    int ql = 0;
    for (int i = 0; i < doc->nfields; i++) {
        hfield_t *f = &doc->fields[i];
        if (f->form != form || !f->name || !f->name[0]) continue;
        if ((f->type == HF_SUBMIT || f->type == HF_BUTTON) && i != submitter) continue;
        const char *v = f->type == HF_SUBMIT || f->type == HF_BUTTON || f->type == HF_HIDDEN ? f->value : flds[i].buf;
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
    html_layout(doc, w);
    pthread_mutex_unlock(&mu);
    lay_w = w;
    lay_dark = theme.dark;
}

static void draw_image(surface_t *s, hbox_t *b, int x, int y) {
    img_t *im = b->img >= 0 && b->img < nimgs ? &imgs[b->img] : NULL;
    if (!im || im->state != 2 || !im->px) {
        gfx_fill_rrect(s, rect_make(x, y, b->w, b->h), DP(8), theme.surface2);
        return;
    }
    if (im->dw != b->w || im->dh != b->h || !im->disp) {
        free(im->disp);
        im->disp = (im->w == b->w && im->h == b->h) ? NULL : image_scale(im->px, im->w, im->h, b->w, b->h);
        im->dw = b->w;
        im->dh = b->h;
    }
    if (im->disp) gfx_blit(s, x, y, b->w, b->h, im->disp, b->w);
    else gfx_blit(s, x, y, im->w, im->h, im->px, im->w);
}

static rect_t field_inner(rect_t fr) { return rect_make(fr.x + DP(14), fr.y + DP(4), fr.w - DP(28), fr.h - DP(8)); }

static void draw_page(surface_t *s, rect_t pr) {
    uint32_t bg = theme.dark ? RGB(22, 24, 30) : RGB(255, 255, 255);
    if (doc) ensure_layout(pr);
    if (doc && doc->bg >> 24) bg = doc->bg; /* body { background } (tungi rejimda faqat to'q ranglar) */
    gfx_fill_rect(s, pr, bg);
    if (!doc) return;
    gfx_set_clip(s, rect_intersect(s->clip, pr));
    int ox = pr.x + margin(), oy = pr.y + margin() - (int)sc.offset;
    int top_ = pr.y - oy, bot = pr.y + pr.h - oy;
    for (int i = 0; i < doc->nbox; i++) {
        hbox_t *b = &doc->box[i];
        if (b->y + b->h < top_ || b->y > bot) continue;
        int x = ox + b->x, y = oy + b->y;
        switch (b->kind) {
        case HB_TEXT:
            if (b->button) gfx_fill_rect(s, rect_make(x - DP(10), y - DP(4), b->w + DP(20), b->h + DP(8)), theme.surface2);
            else if (b->bg >> 24) gfx_fill_rect(s, rect_make(x - DP(3), y - DP(2), b->w + DP(6), b->h + DP(4)), b->bg);
            text_draw_n(s, (font_weight_t)b->font, b->size, x, y, b->color, html_text(doc, b), b->len);
            if (b->underline)
                gfx_fill_rect(s, rect_make(x, y + (int)(b->size * 1.12f), b->w, DP(2) > 1 ? DP(2) : 1),
                              WITH_ALPHA(b->color, 110));
            break;
        case HB_RECT:
            gfx_fill_rect(s, rect_make(x, y, b->w, b->h), b->color);
            break;
        case HB_IMG:
            draw_image(s, b, x, y);
            break;
        case HB_FIELD: {
            rect_t fr = rect_make(x, y, b->w, b->h);
            hfield_t *f = &doc->fields[b->field];
            if (f->type == HF_SUBMIT || f->type == HF_BUTTON) {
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

static void draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    rect_t pr = page_rect(c);
    last_pr = pr;
    if (!strcmp(doc_url, HOME_URL) && !doc) draw_home(s, pr);
    else draw_page(s, pr);
    gfx_set_clip(s, c);

    if (status_msg[0]) {
        rect_t m = rect_make(c.x + DP(32), pr.y + DP(40), c.w - DP(64), DP(200));
        gfx_fill_rrect(s, m, DP(24), theme.surface);
        text_wrap(s, FONT_REGULAR, DP(26), rect_inset(m, DP(28)), DP(36), theme.danger, status_msg, 4, NULL, NULL);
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
    text_draw_in(s, FONT_MEDIUM, DP(36), rb, ALIGN_CENTER, theme.accent, busy ? "✕" : "↻");
    if (busy) { /* noaniq jarayon chizig'i */
        double t = now_s() - load_t0;
        int w = c.w / 3, x = c.x + (int)((c.w + w) * (t * 0.8 - (long)(t * 0.8))) - w;
        gfx_fill_rect(s, rect_make(x, bar.y + bar.h - DP(4), w, DP(4)), theme.accent);
    }
}

/* ---------- Hodisalar ---------- */
static hbox_t *box_at(rect_t pr, int x, int y) {
    if (!doc) return NULL;
    int px = x - (pr.x + margin()), py = y - (pr.y + margin() - (int)sc.offset);
    int slop = DP(8);
    for (int i = doc->nbox - 1; i >= 0; i--) {
        hbox_t *b = &doc->box[i];
        if (px >= b->x - slop && px < b->x + b->w + slop && py >= b->y - slop && py < b->y + b->h + slop &&
            (b->link >= 0 || b->field >= 0))
            return b;
    }
    return NULL;
}

static rect_t field_rect(rect_t pr, int fi) {
    for (int i = 0; doc && i < doc->nbox; i++)
        if (doc->box[i].kind == HB_FIELD && doc->box[i].field == fi) {
            hbox_t *b = &doc->box[i];
            return rect_make(pr.x + margin() + b->x, pr.y + margin() - (int)sc.offset + b->y, b->w, b->h);
        }
    return rect_make(-10000, -10000, 0, 0);
}

static void set_focus(int f) {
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
    if (ev->type == EV_PINCH) { pinch_event(ev, pr); return; }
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
            int r = te_event(&flds[focus].te, ev, field_inner(fr));
            if (r & TE_SUBMIT) {
                int f = focus;
                set_focus(-1);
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
        if (te_event(&flds[focus].te, ev, field_inner(fr)) & TE_USED) return;
        if (ev->type == EV_POINTER_DOWN && !rect_contains(fr, ev->x, ev->y)) set_focus(-1);
    }
    /* Bosh sahifa */
    if (!doc && !strcmp(doc_url, HOME_URL)) {
        for (int i = 0; i < NSHORT; i++)
            if (ui_tapped(ev, shortcut_rect(pr, i))) { navigate(shortcuts[i].url, NULL); return; }
        if (ui_tapped(ev, engine_rect(pr))) ui_set_pref("browser_search", (engine() + 1) % NENGINES);
        return;
    }
    scroll_event(&sc, ev, pr);
    if (ev->type == EV_POINTER_DOWN) {
        lp_down = 1; lp_moved = 0; lp_done = 0; lp_x = ev->x; lp_y = ev->y; lp_t = now_s();
    } else if (ev->type == EV_POINTER_MOVE) {
        if (abs(ev->x - lp_x) > DP(16) || abs(ev->y - lp_y) > DP(16)) lp_moved = 1;
    } else if (ev->type == EV_POINTER_UP) {
        lp_down = 0;
        if (sc.moved || lp_moved || lp_done) return;
        hbox_t *b = box_at(pr, ev->x, ev->y);
        if (!b) return;
        if (b->kind == HB_FIELD || (b->field >= 0 && b->kind == HB_TEXT)) {
            hfield_t *f = &doc->fields[b->field];
            if (f->type == HF_SUBMIT) { set_focus(-1); submit_form(f->form, b->field); }
            else if (f->type == HF_BUTTON) {}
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

static int tick(void) {
    int r = 0;
    pthread_mutex_lock(&mu);
    int done = pg.done, busy = pg.busy, dirty = img_dirty;
    pthread_mutex_unlock(&mu);
    if (done) { adopt_page(); r = 1; }
    if (busy || dirty) r = 1;
    if (focus == -2) r |= te_tick(&addr);
    else if (focus >= 0 && focus < nflds) r |= te_tick(&flds[focus].te);
    /* havolada uzoq bosish — manzilni nusxalash */
    if (lp_down && !lp_moved && !lp_done && !sc.moved && now_s() - lp_t > 0.6 && doc) {
        lp_done = 1;
        hbox_t *b = box_at(last_pr, lp_x, lp_y);
        if (b && b->link >= 0) {
            ui_clip_set(doc->links[b->link], (int)strlen(doc->links[b->link]));
            notify_post("Brauzer", "Havola nusxalandi");
        }
        r = 1;
    }
    if (doc) r |= scroll_tick(&sc, doc->height);
    return r;
}

static int wants_keyboard(void) { return focus != -1; }

static void open_app(void) {
    static int inited;
    if (!inited) {
        inited = 1;
        te_init(&addr, addr_buf, sizeof(addr_buf), 0);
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
    .perms = PERM_INTERNET,
};
