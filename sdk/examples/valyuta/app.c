/* Valyuta — Nur OS SDK bilan yozilgan namuna ilova.
 *
 * O'zbekiston Markaziy bankining rasmiy kurslarini (cbu.uz, HTTPS) ko'rsatadi.
 * Tizimga kiritilmagan: alohida .nurpkg paket sifatida Do'kon orqali o'rnatiladi.
 * Bayroqlar va ikonka paket resurslaridan (res/, res.h) olinadi.
 *
 *   make repo          — paketni yasash (out/repo/<arch>/valyuta.nurpkg)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "net.h"
#include <net/if.h>
#include "image.h"
#include "res.h"
#include "runtime.h"

#define URL "https://cbu.uz/uz/arkhiv-kursov-valyut/json/"

static const char *wanted[] = { "USD", "EUR", "RUB", "GBP", "CNY", "KZT", "TRY", "JPY", "CHF", "AED" };
#define NWANTED ((int)(sizeof(wanted) / sizeof(wanted[0])))

typedef struct { char code[8], name[64], rate[24], diff[16]; } rate_t;

/* Bayroq rasmlari (res/flags/<kod>.png), wanted[] bilan parallel */
typedef struct { uint32_t *px; int w, h, tried; } flag_t;
static flag_t flags[NWANTED];

static const flag_t *flag_for(const char *code) {
    for (int i = 0; i < NWANTED; i++)
        if (!strcmp(wanted[i], code)) {
            flag_t *f = &flags[i];
            if (!f->tried) {
                char name[32], lc[8];
                int k = 0;
                for (; code[k] && k < 7; k++) lc[k] = (char)(code[k] | 0x20);
                lc[k] = 0;
                snprintf(name, sizeof(name), "flags/%s.png", lc);
                f->px = res_image(name, 0, &f->w, &f->h);
                f->tried = 1;
            }
            return f->px ? f : NULL;
        }
    return NULL;
}

/* Rasmni o'lchamga keltirib chizish (kesh: bir xil o'lcham qayta masshtablanmaydi) */
static void draw_flag(surface_t *s, const flag_t *f, rect_t r) {
    static uint32_t *cache[NWANTED];
    static int cw[NWANTED], ch[NWANTED];
    int i = (int)(f - flags);
    if (!cache[i] || cw[i] != r.w || ch[i] != r.h) {
        free(cache[i]);
        cache[i] = image_scale(f->px, f->w, f->h, r.w, r.h);
        cw[i] = r.w;
        ch[i] = r.h;
    }
    if (!cache[i]) return;
    gfx_blit(s, r.x, r.y, r.w, r.h, cache[i], r.w);
    gfx_stroke_rrect(s, r, DP(6), 1, RGBA(0, 0, 0, 40));
}

static rate_t rates[NWANTED];
static int nrates;
static char date[16], status[128];
static fetch_t req;
static int has_network(void);
static scroll_t sc;

/* JSON qatoridan "kalit":"qiymat" ni oladi (\uXXXX → UTF-8). */
static int json_str(const char *obj, const char *end, const char *key, char *out, int len) {
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(obj, pat);
    if (!p || p > end) return 0;
    p += strlen(pat);
    int o = 0;
    while (*p && *p != '"' && o < len - 4) {
        if (p[0] == '\\' && p[1] == 'u') {
            unsigned cp = (unsigned)strtoul((char[]){ p[2], p[3], p[4], p[5], 0 }, NULL, 16);
            if (cp < 0x80) out[o++] = (char)cp;
            else if (cp < 0x800) { out[o++] = (char)(0xC0 | cp >> 6); out[o++] = (char)(0x80 | (cp & 0x3F)); }
            else { out[o++] = (char)(0xE0 | cp >> 12); out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
            p += 6;
        } else if (p[0] == '\\' && p[1]) {
            out[o++] = p[1];
            p += 2;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = 0;
    return 1;
}

static void parse(const char *body) {
    nrates = 0;
    for (int w = 0; w < NWANTED; w++) {
        char pat[24];
        snprintf(pat, sizeof(pat), "\"Ccy\":\"%s\"", wanted[w]);
        const char *p = strstr(body, pat);
        if (!p) continue;
        const char *start = p, *end = strchr(p, '}');
        while (start > body && *start != '{') start--;
        if (!end) continue;
        rate_t *r = &rates[nrates];
        snprintf(r->code, sizeof(r->code), "%s", wanted[w]);
        if (!json_str(start, end, "CcyNm_UZ", r->name, sizeof(r->name))) continue;
        json_str(start, end, "Rate", r->rate, sizeof(r->rate));
        json_str(start, end, "Diff", r->diff, sizeof(r->diff));
        char nominal[8] = "1";
        json_str(start, end, "Nominal", nominal, sizeof(nominal));
        if (strcmp(nominal, "1") != 0) {
            char tmp[64];
            snprintf(tmp, sizeof(tmp), "%s %.50s", nominal, r->name);
            snprintf(r->name, sizeof(r->name), "%s", tmp);
        }
        if (!date[0]) json_str(start, end, "Date", date, sizeof(date));
        nrates++;
    }
}

/* 12147.71 → "12 147,71" */
static void format_rate(const char *in, char *out, int len) {
    char ip[24] = "", fp[8] = "";
    sscanf(in, "%23[0-9].%7[0-9]", ip, fp);
    int n = (int)strlen(ip), o = 0;
    for (int i = 0; i < n && o < len - 8; i++) {
        if (i && (n - i) % 3 == 0) out[o++] = ' ';
        out[o++] = ip[i];
    }
    if (fp[0]) o += snprintf(out + o, (size_t)(len - o), ",%s", fp);
    out[o] = 0;
}

static void refresh(void) {
    snprintf(status, sizeof(status), "Yuklanmoqda...");
    fetch_start(&req, URL);
}

static void open_app(void) {
    if (!nrates && !req.busy) refresh();
}

static rect_t refresh_rect(rect_t c) { return rect_make(c.x + c.w - DP(32) - DP(84), c.y + DP(22), DP(84), DP(84)); }
static rect_t list_area(rect_t c) { return rect_make(c.x, c.y + DP(170), c.w, c.h - DP(170)); }
#define ROW DP(112)

static void draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    ui_header(s, c, "Valyuta");
    rect_t rf = refresh_rect(c);
    gfx_fill_circle(s, rf.x + rf.w / 2.0f, rf.y + rf.h / 2.0f, rf.w / 2.0f, ui_pressed(rf) ? theme.surface2 : theme.surface);
    text_draw_in(s, FONT_SEMIBOLD, DP(40), rf, ALIGN_CENTER, theme.accent, req.busy ? "…" : "↻");
    char buf[160];
    if (nrates) snprintf(buf, sizeof(buf), "Markaziy bank kursi · %s", date);
    else snprintf(buf, sizeof(buf), "%s", status);
    text_draw(s, FONT_REGULAR, DP(24), c.x + DP(32), c.y + DP(112), theme.text2, buf);

    rect_t area = list_area(c);
    if (!nrates) return;
    gfx_set_clip(s, area);
    int x = c.x + DP(24), w = c.w - DP(48), y = area.y - (int)sc.offset;
    gfx_fill_rrect(s, rect_make(x, y, w, nrates * ROW), DP(28), theme.surface);
    for (int i = 0; i < nrates; i++) {
        rect_t r = rect_make(x, y + i * ROW, w, ROW);
        rate_t *q = &rates[i];
        const flag_t *fl = flag_for(q->code);
        if (fl) { /* bayroq va kod */
            draw_flag(s, fl, rect_make(r.x + DP(28), r.y + DP(16), DP(78), DP(52)));
            text_draw_in(s, FONT_SEMIBOLD, DP(20), rect_make(r.x + DP(28), r.y + DP(72), DP(78), DP(28)), ALIGN_CENTER,
                         theme.text2, q->code);
        } else {
            rect_t badge = rect_make(r.x + DP(24), r.y + DP(24), DP(88), DP(64));
            gfx_fill_rrect(s, badge, DP(18), RGBA(52, 195, 143, 40));
            text_draw_in(s, FONT_SEMIBOLD, DP(25), badge, ALIGN_CENTER, RGB(15, 138, 100), q->code);
        }
        text_draw(s, FONT_MEDIUM, DP(26), r.x + DP(132), r.y + DP(20), theme.text, q->name);
        double d = atof(q->diff);
        snprintf(buf, sizeof(buf), "%s %s", d > 0 ? "▲" : (d < 0 ? "▼" : "•"), q->diff[0] == '-' ? q->diff + 1 : q->diff);
        text_draw(s, FONT_REGULAR, DP(22), r.x + DP(132), r.y + DP(62),
                  d > 0 ? RGB(40, 170, 100) : (d < 0 ? theme.danger : theme.text2), buf);
        char rate[40];
        format_rate(q->rate, rate, sizeof(rate));
        snprintf(buf, sizeof(buf), "%s soʻm", rate);
        text_draw_in(s, FONT_SEMIBOLD, DP(27), rect_make(r.x, r.y, r.w - DP(28), r.h), ALIGN_RIGHT, theme.text, buf);
        if (i < nrates - 1) gfx_fill_rect(s, rect_make(r.x + DP(132), r.y + ROW - 1, r.w - DP(156), 1), theme.divider);
    }
    gfx_reset_clip(s);
}

static void event(const event_t *ev, rect_t c) {
    if (ui_tapped(ev, refresh_rect(c)) && !req.busy) refresh();
    scroll_event(&sc, ev, list_area(c));
}

static int tick(void) {
    int r = 0;
    if (fetch_poll(&req)) {
        if (req.status == 200) {
            parse(req.body);
            snprintf(status, sizeof(status), nrates ? "" : "Javobni tushunib boʻlmadi");
        } else if (req.status > 0) {
            snprintf(status, sizeof(status), "Server xatosi: HTTP %d", req.status);
        } else if (!has_network()) {
            snprintf(status, sizeof(status), "Internet ruxsati yoʻq. Sozlamalar → Ilovalar va ruxsatlar");
        } else {
            snprintf(status, sizeof(status), "Internet yoʻq: %s", req.err);
        }
        r = 1;
    }
    return r | scroll_tick(&sc, nrates * ROW) | req.busy;
}

/* Internet ruxsati bo'lmasa ilova faqat "lo" bor tarmoq nom fazosida ishlaydi. */
static int has_network(void) {
    struct if_nameindex *l = if_nameindex(), *i;
    int n = 0;
    for (i = l; i && i->if_index; i++)
        if (strcmp(i->if_name, "lo") && strncmp(i->if_name, "sit", 3)) n++;
    if (l) if_freenameindex(l);
    return n > 0;
}

static const app_t app = {
    .id = "uz.nur.valyuta", .title = "Valyuta",
    .c1 = RGB(52, 195, 143), .c2 = RGB(15, 138, 100),
    .open = open_app, .draw = draw, .event = event, .tick = tick,
    .perms = PERM_INTERNET,
};

int main(void) { return nur_app_run(&app); }
