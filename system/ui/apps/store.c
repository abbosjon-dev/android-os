/* Nur OS — Do'kon: ilovalar omboridan paketlarni yuklab olib o'rnatish.
 *
 * Ombor: <url>/<arch>/index.txt (nurpkg index yaratadi) va .nurpkg fayllar.
 * Manzil: /data/system/store_url, bo'lmasa /system/etc/store_url.
 * Paket do'konning o'z papkasiga yuklanadi; o'rnatishni shell (pkg) bajaradi —
 * u imzoni, arxitekturani va versiyani tekshiradi.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../../pkg/pkgfmt.h"
#include "../net.h"
#include "../notify.h"
#include "../pkgdb.h"
#include "../prefs.h"
#include "../ui.h"

#define MAX_ITEMS 32

typedef struct {
    char id[64], name[48], version[24], file[96], perms[32], icon_text[16], desc[160];
    int vcode;
    long size;
    uint32_t c1, c2;
    int state;            /* 0 — tayyor, 1 — yuklanmoqda, 2 — o'rnatilmoqda */
    time_t deadline;
    int installed_vcode;  /* -1 — o'rnatilmagan */
} item_t;

static item_t items[MAX_ITEMS];
static int nitems, loaded, loading_err;
static char base_url[256], err_msg[128];
static fetch_t idx, dl;
static int dl_item = -1;
static char dl_path[512];
static time_t loaded_at, last_check;
static scroll_t sc;

static void icon(surface_t *s, rect_t r) {
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    uint32_t w = RGB(255, 255, 255);
    /* Sumka */
    rect_t bag = rect_make((int)(cx - r.w * 0.24f), (int)(cy - r.h * 0.10f), (int)(r.w * 0.48f), (int)(r.h * 0.36f));
    gfx_fill_rrect(s, bag, (int)(r.w * 0.07f), w);
    for (int i = 0; i <= 8; i++) {
        float a0 = (float)M_PI * (1.0f + i / 8.0f), a1 = (float)M_PI * (1.0f + (i + 1) / 8.0f);
        if (i == 8) break;
        float R = r.w * 0.13f, y0 = cy - r.h * 0.10f;
        gfx_line(s, cx + cosf(a0) * R, y0 + sinf(a0) * R, cx + cosf(a1) * R, y0 + sinf(a1) * R, r.w * 0.05f, w);
    }
}

static void load_url(void) {
    char path[512];
    data_path(path, sizeof(path), "system/store_url");
    FILE *f = fopen(path, "r");
    if (!f) f = fopen("/system/etc/store_url", "r");
    base_url[0] = 0;
    if (f) {
        if (fgets(base_url, sizeof(base_url), f)) base_url[strcspn(base_url, "\r\n")] = 0;
        fclose(f);
    }
    if (!base_url[0]) snprintf(base_url, sizeof(base_url), "http://10.0.2.2:8765");
    size_t n = strlen(base_url);
    if (n && base_url[n - 1] == '/') base_url[n - 1] = 0;
}

static void request_index(void) {
    char url[384];
    load_url();
    snprintf(url, sizeof(url), "%.250s/%s/index.txt", base_url, pkg_host_arch());
    loading_err = 0;
    fetch_start(&idx, url);
}

static uint32_t color(const char *v, uint32_t def) {
    unsigned r, g, b;
    return sscanf(v, "#%02x%02x%02x", &r, &g, &b) == 3 ? (0xFF000000u | r << 16 | g << 8 | b) : def;
}

static void refresh_installed(void) {
    for (int i = 0; i < nitems; i++) {
        item_t *it = &items[i];
        it->installed_vcode = pkgdb_version(it->id);
        if (it->state == 2 && it->installed_vcode >= it->vcode) {
            it->state = 0;
            unlink(dl_path);
        }
        if (it->state == 2 && time(NULL) > it->deadline) it->state = 0; /* xato — shell bildirishnoma ko'rsatgan */
    }
}

static void parse_index(const char *body) {
    nitems = 0;
    const char *p = body;
    while (*p && nitems < MAX_ITEMS) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[640];
        snprintf(line, sizeof(line), "%.*s", (int)(len < sizeof(line) - 1 ? len : sizeof(line) - 1), p);
        p = eol ? eol + 1 : p + len;
        if (!line[0] || line[0] == '#') continue;
        char *f[11] = { 0 };
        int nf = 0;
        for (char *q = line; nf < 11; ) {
            f[nf++] = q;
            char *bar = strchr(q, '|');
            if (!bar) break;
            *bar = 0;
            q = bar + 1;
        }
        if (nf < 6) continue;
        item_t *it = &items[nitems];
        memset(it, 0, sizeof(*it));
        snprintf(it->id, sizeof(it->id), "%s", f[0]);
        snprintf(it->name, sizeof(it->name), "%s", f[1]);
        snprintf(it->version, sizeof(it->version), "%s", f[2]);
        it->vcode = atoi(f[3]);
        snprintf(it->file, sizeof(it->file), "%s", f[4]);
        it->size = atol(f[5]);
        if (nf > 6) snprintf(it->perms, sizeof(it->perms), "%s", f[6]);
        it->c1 = nf > 7 ? color(f[7], 0xFF5A8CFF) : 0xFF5A8CFF;
        it->c2 = nf > 8 ? color(f[8], 0xFF3A5CD0) : 0xFF3A5CD0;
        if (nf > 9) snprintf(it->icon_text, sizeof(it->icon_text), "%s", f[9]);
        if (nf > 10) snprintf(it->desc, sizeof(it->desc), "%s", f[10]);
        /* fayl nomi faqat oddiy nom bo'lishi kerak */
        if (strchr(it->file, '/') || it->file[0] == '.') continue;
        nitems++;
    }
    refresh_installed();
}

static void open_app(void) {
    if (!loaded || time(NULL) - loaded_at > 60) request_index();
    refresh_installed();
}

/* ---------- Chizish ---------- */
static rect_t list_area(rect_t c) { return rect_make(c.x, c.y + DP(150), c.w, c.h - DP(150)); }
#define CARD_H DP(196)

static rect_t item_button(rect_t card) {
    return rect_make(card.x + card.w - DP(24) - DP(200), card.y + card.h - DP(24) - DP(64), DP(200), DP(64));
}

static void button_state(const item_t *it, const char **label, uint32_t *bg, uint32_t *fg) {
    *fg = RGB(255, 255, 255);
    *bg = theme.accent;
    if (it->state == 1) { *label = "Yuklanmoqda..."; *bg = theme.surface2; *fg = theme.text2; }
    else if (it->state == 2) { *label = "Oʻrnatilmoqda..."; *bg = theme.surface2; *fg = theme.text2; }
    else if (it->installed_vcode < 0) *label = "Oʻrnatish";
    else if (it->installed_vcode < it->vcode) *label = "Yangilash";
    else { *label = "Oʻrnatilgan"; *bg = theme.surface2; *fg = theme.text2; }
}

static void draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    ui_header(s, c, "Doʻkon");
    char buf[200];
    const char *host = strstr(base_url, "://");
    snprintf(buf, sizeof(buf), "Ombor: %.180s", host ? host + 3 : base_url);
    text_draw(s, FONT_REGULAR, DP(23), c.x + DP(32), c.y + DP(100), theme.text2, buf);

    rect_t area = list_area(c);
    if (!loaded) {
        const char *msg = loading_err && !idx.busy ? err_msg : "Ilovalar roʻyxati yuklanmoqda...";
        text_wrap(s, FONT_REGULAR, DP(27), rect_make(c.x + DP(48), area.y + DP(200), c.w - DP(96), DP(200)), DP(38),
                  theme.text2, msg, 4, NULL, NULL);
        if (loading_err && !idx.busy)
            ui_button(s, rect_make(c.x + DP(48), area.y + DP(360), c.w - DP(96), DP(88)), "Qayta urinish", theme.accent,
                      RGB(255, 255, 255), DP(27));
        return;
    }
    if (nitems == 0) {
        text_draw_in(s, FONT_REGULAR, DP(27), rect_make(c.x, area.y + DP(200), c.w, DP(50)), ALIGN_CENTER, theme.text2,
                     "Omborda hozircha ilova yoʻq");
        return;
    }
    gfx_set_clip(s, area);
    int y = area.y - (int)sc.offset;
    for (int i = 0; i < nitems; i++, y += CARD_H + DP(16)) {
        item_t *it = &items[i];
        rect_t card = rect_make(c.x + DP(24), y, c.w - DP(48), CARD_H);
        if (card.y + card.h < area.y || card.y > area.y + area.h) continue;
        gfx_fill_rrect(s, card, DP(28), theme.surface);
        app_t tmp = { .c1 = it->c1, .c2 = it->c2, .icon_text = it->icon_text[0] ? it->icon_text : "?" };
        ui_app_icon(s, &tmp, rect_make(card.x + DP(24), card.y + DP(24), DP(96), DP(96)));
        text_draw(s, FONT_SEMIBOLD, DP(30), card.x + DP(144), card.y + DP(22), theme.text, it->name);
        snprintf(buf, sizeof(buf), "Versiya %s · %.1f MB%s", it->version, it->size / 1048576.0,
                 strstr(it->perms, "internet") ? " · Internet" : "");
        text_draw(s, FONT_REGULAR, DP(22), card.x + DP(144), card.y + DP(66), theme.text2, buf);
        rect_t btn = item_button(card);
        text_wrap(s, FONT_REGULAR, DP(23), rect_make(card.x + DP(144), card.y + DP(100), btn.x - card.x - DP(160), DP(64)),
                  DP(30), theme.text, it->desc, 2, NULL, NULL);
        const char *label;
        uint32_t bg, fg;
        button_state(it, &label, &bg, &fg);
        ui_button(s, btn, label, bg, fg, DP(24));
    }
    gfx_reset_clip(s);
}

static void install(int i) {
    item_t *it = &items[i];
    if (it->state || dl.busy) return;
    char url[400], rel[160];
    snprintf(url, sizeof(url), "%.250s/%s/%s", base_url, pkg_host_arch(), it->file);
    snprintf(rel, sizeof(rel), "%s", it->file);
    app_data_path("store", dl_path, sizeof(dl_path), rel);
    it->state = 1;
    dl_item = i;
    fetch_download(&dl, url, dl_path);
}

static void event(const event_t *ev, rect_t c) {
    rect_t area = list_area(c);
    if (!loaded) {
        if (loading_err && !idx.busy && ui_tapped(ev, rect_make(c.x + DP(48), area.y + DP(360), c.w - DP(96), DP(88))))
            request_index();
        return;
    }
    scroll_event(&sc, ev, area);
    if (ev->type != EV_POINTER_UP || sc.moved) return;
    int y = area.y - (int)sc.offset;
    for (int i = 0; i < nitems; i++, y += CARD_H + DP(16)) {
        rect_t card = rect_make(c.x + DP(24), y, c.w - DP(48), CARD_H);
        item_t *it = &items[i];
        if (ui_tapped(ev, item_button(card)) && it->state == 0 && it->installed_vcode < it->vcode) install(i);
    }
}

static int tick(void) {
    int r = 0;
    if (fetch_poll(&idx)) {
        if (idx.status == 200) {
            parse_index(idx.body);
            loaded = 1;
            loaded_at = time(NULL);
            sc.offset = 0;
        } else {
            loading_err = 1;
            if (idx.status > 0) snprintf(err_msg, sizeof(err_msg), "Ombor javob bermadi (HTTP %d)", idx.status);
            else snprintf(err_msg, sizeof(err_msg), "Omborga ulanib boʻlmadi: %s", idx.err);
        }
        r = 1;
    }
    if (fetch_poll(&dl) && dl_item >= 0) {
        item_t *it = &items[dl_item];
        if (dl.status == 200) {
            it->state = 2;
            it->deadline = time(NULL) + 30;
            ui_request_install(dl_path);
        } else {
            it->state = 0;
            char msg[160];
            snprintf(msg, sizeof(msg), "Yuklab boʻlmadi: %s", dl.err);
            notify_post("Doʻkon", msg);
        }
        dl_item = -1;
        r = 1;
    }
    time_t t = time(NULL);
    if (t != last_check) {
        last_check = t;
        int before = 0, after = 0;
        for (int i = 0; i < nitems; i++) before += items[i].state * 100 + items[i].installed_vcode;
        refresh_installed();
        for (int i = 0; i < nitems; i++) after += items[i].state * 100 + items[i].installed_vcode;
        if (before != after) r = 1;
    }
    r |= scroll_tick(&sc, nitems * (CARD_H + DP(16)));
    return r || idx.busy || dl.busy;
}

const app_t app_store = {
    .id = "store", .title = "Doʻkon",
    .c1 = RGB(255, 120, 90), .c2 = RGB(230, 60, 110),
    .icon = icon, .open = open_app, .draw = draw, .event = event, .tick = tick,
    .perms = PERM_INTERNET | PERM_INSTALL,
};
